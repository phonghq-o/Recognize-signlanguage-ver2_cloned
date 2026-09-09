from __future__ import annotations

import base64
import asyncio
import io
import json
import logging
import wave
from collections.abc import AsyncIterator, Sequence

import httpx

from ..models import MAX_ANIMATION_TOKENS
from .base import (
    ChatProvider,
    ProviderEvent,
    ProviderFailure,
    SpeechInterpretation,
    SpeechTranscriptEvent,
)


logger = logging.getLogger(__name__)


class GeminiProvider(ChatProvider):
    def __init__(
        self,
        api_key: str,
        model: str,
        timeout_seconds: float,
        transport: httpx.AsyncBaseTransport | None = None,
        *,
        live_model: str = "gemini-3.1-flash-live-preview",
    ) -> None:
        self._api_key = api_key
        # The models.list API returns names such as "models/gemini-3.5-flash-lite".
        # Accept either that full resource name or the short model ID so an
        # environment value cannot accidentally produce /models/models/...
        self._model = model.strip().removeprefix("models/")
        self._live_model = live_model.strip().removeprefix("models/")
        self._timeout_seconds = timeout_seconds
        self._transport = transport

    @staticmethod
    def _merge_transcript(current: str, incoming: str) -> str:
        """Merge either cumulative or delta-style transcription events."""
        incoming = " ".join(incoming.split())
        if not incoming:
            return current
        if not current or incoming.startswith(current):
            return incoming
        if current.endswith(incoming):
            return current
        separator = "" if current.endswith((" ", "-", "'")) else " "
        return f"{current}{separator}{incoming}".strip()

    async def stream_speech_transcript(
        self,
        *,
        audio_chunks: AsyncIterator[bytes],
        sample_rate: int,
        language: str,
    ) -> AsyncIterator[SpeechTranscriptEvent]:
        """Transcribe PCM while it is still arriving through Gemini Live."""
        if not self._api_key:
            raise ProviderFailure("PROVIDER_BUSY", "Gemini is not configured")
        if sample_rate != 16_000:
            raise ProviderFailure("INVALID_AUDIO", "Gemini Live expects 16000 Hz PCM")

        # Keep this import local so chat-only installations can still start and
        # produce a clear live-speech failure if the optional SDK is absent.
        try:
            from google import genai
            from google.genai import types
        except ImportError as exc:
            raise ProviderFailure(
                "PROVIDER_BUSY", "Gemini Live support is not installed"
            ) from exc

        client = genai.Client(api_key=self._api_key)
        config = {
            "response_modalities": ["AUDIO"],
            "input_audio_transcription": {},
            "system_instruction": (
                f"Transcribe the user's {language} speech faithfully. "
                "Do not perform actions or add facts."
            ),
            # Server VAD remains enabled. The ESP32 sends audio_stream_end when
            # the user releases Stop, which finalizes the transcript promptly.
            "realtime_input_config": {
                "automatic_activity_detection": {
                    "disabled": False,
                    "prefix_padding_ms": 40,
                    # Avoid cutting a sentence at natural pauses. The ESP32's
                    # explicit audio_stream_end still finalizes immediately.
                    "silence_duration_ms": 1000,
                }
            },
        }
        sender: asyncio.Task[None] | None = None
        final_text = ""
        interim_text = ""
        try:
            async with client.aio.live.connect(
                model=self._live_model,
                config=config,
            ) as session:
                async def send_audio() -> None:
                    async for chunk in audio_chunks:
                        if not chunk:
                            continue
                        await session.send_realtime_input(
                            audio=types.Blob(
                                data=chunk,
                                mime_type=f"audio/pcm;rate={sample_rate}",
                            )
                        )
                    await session.send_realtime_input(audio_stream_end=True)

                sender = asyncio.create_task(send_audio(), name="gemini-live-audio")
                while True:
                    async for response in session.receive():
                        content = response.server_content
                        if content is None:
                            continue
                        interim = getattr(content, "interim_input_transcription", None)
                        if interim is not None and getattr(interim, "text", None):
                            interim_text = " ".join(interim.text.split())
                            if interim_text:
                                yield SpeechTranscriptEvent(
                                    kind="partial", text=interim_text[:600]
                                )
                        transcription = getattr(content, "input_transcription", None)
                        if transcription is not None and getattr(transcription, "text", None):
                            final_text = self._merge_transcript(
                                final_text, transcription.text
                            )
                            if final_text:
                                yield SpeechTranscriptEvent(
                                    kind="partial", text=final_text[:600]
                                )
                        finished = transcription is not None and getattr(
                            transcription, "finished", False
                        )
                        if (finished or getattr(content, "turn_complete", False)) and sender.done():
                            break
                    if sender.done():
                        break
                    # Server VAD may close a turn during a long natural pause.
                    # Continue receiving subsequent turns until the ESP32 has
                    # actually ended its single recording stream.
                    await asyncio.sleep(0)
                await sender
                sender = None
        except ProviderFailure:
            raise
        except Exception as exc:
            logger.warning(
                "Gemini Live transcription failed model=%s error=%s",
                self._live_model,
                type(exc).__name__,
            )
            raise ProviderFailure(
                "PROVIDER_BUSY", "Gemini Live transcription was unavailable"
            ) from exc
        finally:
            if sender is not None and not sender.done():
                sender.cancel()
                try:
                    await sender
                except asyncio.CancelledError:
                    pass
            try:
                await client.aio.aclose()
            except Exception:
                pass

        transcript = " ".join((final_text or interim_text).split())
        if not transcript:
            raise ProviderFailure(
                "PROVIDER_BUSY", "Gemini Live returned an empty transcript"
            )
        yield SpeechTranscriptEvent(kind="final", text=transcript[:600])

    def _http_error_message(self, response: httpx.Response) -> str:
        """Return useful Google error detail without exposing credentials."""
        detail = ""
        try:
            error = response.json().get("error", {})
            status = str(error.get("status", "")).strip()
            message = str(error.get("message", "")).strip()
            detail = ": ".join(part for part in (status, message) if part)
        except (ValueError, AttributeError):
            detail = ""
        detail = " ".join(detail.split()).replace(self._api_key, "[redacted]")
        return detail[:240]

    async def stream_chat(
        self,
        *,
        system_prompt: str,
        history: Sequence[tuple[str, str]],
        prompt: str,
        max_output_tokens: int,
    ) -> AsyncIterator[ProviderEvent]:
        if not self._api_key:
            raise ProviderFailure("PROVIDER_BUSY", "Gemini is not configured")
        contents = [
            {
                "role": "model" if role == "assistant" else "user",
                "parts": [{"text": text}],
            }
            for role, text in history
        ]
        contents.append({"role": "user", "parts": [{"text": prompt}]})
        body = {
            "systemInstruction": {"parts": [{"text": system_prompt}]},
            "contents": contents,
            "generationConfig": {
                "maxOutputTokens": max_output_tokens,
            },
        }
        stream_url = (
            "https://generativelanguage.googleapis.com/v1beta/models/"
            f"{self._model}:streamGenerateContent"
        )
        generate_url = (
            "https://generativelanguage.googleapis.com/v1beta/models/"
            f"{self._model}:generateContent"
        )
        input_tokens = 0
        output_tokens = 0
        try:
            async with httpx.AsyncClient(
                timeout=self._timeout_seconds, transport=self._transport
            ) as client:
                try:
                    async with client.stream(
                        "POST",
                        stream_url,
                        params={"alt": "sse"},
                        headers={"x-goog-api-key": self._api_key},
                        json=body,
                    ) as response:
                        if response.is_error:
                            # Streaming responses are not read automatically.
                            # Buffer Google's small error body before raising so
                            # diagnostics can report the real configuration issue.
                            await response.aread()
                        response.raise_for_status()
                        async for line in response.aiter_lines():
                            if not line.startswith("data: "):
                                continue
                            payload = json.loads(line[6:])
                            usage = payload.get("usageMetadata", {})
                            input_tokens = usage.get("promptTokenCount", input_tokens)
                            output_tokens = usage.get("candidatesTokenCount", output_tokens)
                            candidates = payload.get("candidates") or []
                            if not candidates:
                                continue
                            if candidates[0].get("finishReason") == "SAFETY":
                                raise ProviderFailure(
                                    "UNSAFE_REQUEST",
                                    "The request could not be answered safely",
                                )
                            parts = candidates[0].get("content", {}).get("parts", [])
                            for part in parts:
                                text = part.get("text")
                                if text:
                                    yield ProviderEvent(kind="delta", text=text)
                except httpx.HTTPStatusError as exc:
                    if exc.response.status_code != 404:
                        raise

                    # Some Gemini key/model combinations expose generateContent
                    # but return 404 for streamGenerateContent. Preserve device
                    # compatibility by emitting the complete response as one
                    # NDJSON delta in that case.
                    response = await client.post(
                        generate_url,
                        headers={"x-goog-api-key": self._api_key},
                        json=body,
                    )
                    response.raise_for_status()
                    payload = response.json()
                    usage = payload.get("usageMetadata", {})
                    input_tokens = usage.get("promptTokenCount", 0)
                    output_tokens = usage.get("candidatesTokenCount", 0)
                    candidates = payload.get("candidates") or []
                    if candidates and candidates[0].get("finishReason") == "SAFETY":
                        raise ProviderFailure(
                            "UNSAFE_REQUEST", "The request could not be answered safely"
                        )
                    if not candidates:
                        raise ProviderFailure(
                            "PROVIDER_BUSY", "Gemini returned no response"
                        )
                    for part in candidates[0].get("content", {}).get("parts", []):
                        text = part.get("text")
                        if text:
                            yield ProviderEvent(kind="delta", text=text)
        except ProviderFailure:
            raise
        except httpx.TimeoutException as exc:
            raise ProviderFailure("TIMEOUT", "Gemini chat request timed out") from exc
        except httpx.HTTPStatusError as exc:
            status = exc.response.status_code
            if status == 429:
                raise ProviderFailure(
                    "QUOTA_EXCEEDED", "Gemini quota or rate limit was exceeded"
                ) from exc
            if status == 404:
                detail = self._http_error_message(exc.response)
                suffix = f" ({detail})" if detail else ""
                raise ProviderFailure(
                    "PROVIDER_BUSY",
                    f"Gemini model '{self._model}' is unavailable (HTTP 404){suffix}",
                ) from exc
            if status in {400, 401, 403}:
                detail = self._http_error_message(exc.response)
                suffix = f" ({detail})" if detail else ""
                raise ProviderFailure(
                    "PROVIDER_BUSY",
                    f"Gemini rejected the API configuration (HTTP {status}){suffix}",
                ) from exc
            raise ProviderFailure(
                "PROVIDER_BUSY", f"Gemini request failed (HTTP {status})"
            ) from exc
        except (httpx.HTTPError, json.JSONDecodeError) as exc:
            raise ProviderFailure("PROVIDER_BUSY", "Gemini request failed") from exc
        yield ProviderEvent(
            kind="done", input_tokens=input_tokens, output_tokens=output_tokens
        )

    @staticmethod
    def _pcm_wav(audio_pcm: bytes, sample_rate: int) -> bytes:
        output = io.BytesIO()
        with wave.open(output, "wb") as wav_file:
            wav_file.setnchannels(1)
            wav_file.setsampwidth(2)
            wav_file.setframerate(sample_rate)
            wav_file.writeframes(audio_pcm)
        return output.getvalue()

    @staticmethod
    def _speech_json(response_text: str) -> dict[str, object]:
        """Decode Gemini JSON while tolerating an occasional prose/code fence wrapper."""
        text = response_text.strip()
        if text.startswith("```"):
            first_newline = text.find("\n")
            if first_newline >= 0:
                text = text[first_newline + 1 :]
            if text.endswith("```"):
                text = text[:-3]
            text = text.strip()

        try:
            value = json.loads(text)
        except json.JSONDecodeError:
            object_start = text.find("{")
            if object_start < 0:
                raise
            value, _ = json.JSONDecoder().raw_decode(text[object_start:])

        # Some models occasionally JSON-encode the complete object as a string.
        if isinstance(value, str):
            value = json.loads(value)
        if not isinstance(value, dict):
            raise ValueError("Gemini speech response must be a JSON object")
        return value

    async def interpret_speech(
        self,
        *,
        audio_pcm: bytes,
        sample_rate: int,
        supported_tokens: Sequence[str],
        language: str,
    ) -> SpeechInterpretation:
        if not self._api_key:
            raise ProviderFailure("PROVIDER_BUSY", "Gemini is not configured")

        allowed = tuple(dict.fromkeys(token.upper() for token in supported_tokens))
        instruction = (
            f"Transcribe this {language} speech faithfully. Return JSON only with: "
            '"transcript" (the exact speech), "display_text" (a short, faithful, '
            'easy-to-read version), "animation_tokens" (an array containing only '
            f"tokens from this list: {', '.join(allowed)}), and optional "
            '"confidence" from 0 to 1. Never answer the speaker and never add facts. '
            f"Return no more than {MAX_ANIMATION_TOKENS} animation tokens. "
            "Omit concepts that have no supported animation token."
        )
        response_schema = {
            "type": "object",
            "properties": {
                "transcript": {
                    "type": "string",
                    "description": "Exact words spoken in the audio, or an empty string if no speech is intelligible.",
                },
                "display_text": {
                    "type": "string",
                    "description": "Short faithful text suitable for a small display.",
                },
                "animation_tokens": {
                    "type": "array",
                    "maxItems": MAX_ANIMATION_TOKENS,
                    # Keep the provider schema small. Embedding the complete
                    # animation vocabulary here can make Gemini reject the
                    # request with HTTP 400 INVALID_ARGUMENT as the label set
                    # grows. The prompt still supplies the allowed values, and
                    # responses are filtered against allowed_set below.
                    "items": {"type": "string"},
                },
                "confidence": {
                    "type": "number",
                },
            },
            "required": ["transcript", "display_text", "animation_tokens"],
        }
        generation_config: dict[str, object] = {
            # This is a ceiling, not a request to generate 1,024 tokens. A
            # larger ceiling prevents a thinking model from exhausting the
            # response budget before it emits the small structured result.
            "maxOutputTokens": 1024,
            # generateContent uses this legacy-compatible shape. The newer
            # Interactions responseFormat object is rejected by some
            # generateContent/model rollouts with HTTP 400.
            "responseMimeType": "application/json",
            "responseSchema": response_schema,
        }
        if self._model.startswith("gemini-3") and "flash" in self._model:
            # Speech transcription plus token selection is a simple extraction
            # task. Pinning minimal thinking keeps latency predictable across
            # provider rollout/default changes.
            generation_config["thinkingConfig"] = {"thinkingLevel": "minimal"}

        body = {
            "contents": [
                {
                    "role": "user",
                    "parts": [
                        {
                            "inlineData": {
                                "mimeType": "audio/wav",
                                "data": base64.b64encode(
                                    self._pcm_wav(audio_pcm, sample_rate)
                                ).decode("ascii"),
                            }
                        },
                        {"text": instruction},
                    ],
                }
            ],
            "generationConfig": generation_config,
        }
        url = (
            "https://generativelanguage.googleapis.com/v1beta/models/"
            f"{self._model}:generateContent"
        )
        try:
            async with httpx.AsyncClient(
                timeout=self._timeout_seconds, transport=self._transport
            ) as client:
                for attempt in range(1, 3):
                    response = await client.post(
                        url,
                        headers={"x-goog-api-key": self._api_key},
                        json=body,
                    )
                    response.raise_for_status()
                    finish_reason = "UNKNOWN"
                    response_text = ""
                    candidate_tokens = 0
                    thought_tokens = 0
                    try:
                        payload = response.json()
                        if not isinstance(payload, dict):
                            raise ValueError("response body is not an object")
                        usage = payload.get("usageMetadata") or {}
                        if isinstance(usage, dict):
                            candidate_tokens = int(
                                usage.get("candidatesTokenCount") or 0
                            )
                            thought_tokens = int(usage.get("thoughtsTokenCount") or 0)
                        candidates = payload.get("candidates") or []
                        if not isinstance(candidates, list) or not candidates:
                            raise ValueError("response has no candidates")
                        candidate = candidates[0]
                        if not isinstance(candidate, dict):
                            raise ValueError("candidate is not an object")
                        finish_reason = str(
                            candidate.get("finishReason") or "UNKNOWN"
                        )
                        if finish_reason == "SAFETY":
                            raise ProviderFailure(
                                "UNSAFE_REQUEST",
                                "The audio could not be processed safely",
                            )
                        content = candidate.get("content") or {}
                        parts = (
                            content.get("parts") or []
                            if isinstance(content, dict)
                            else []
                        )
                        response_text = "".join(
                            str(part.get("text", ""))
                            for part in parts
                            if isinstance(part, dict) and not part.get("thought", False)
                        ).strip()
                        if not response_text:
                            raise ValueError("candidate contains no text")

                        result = self._speech_json(response_text)
                        raw_transcript = result.get("transcript", "")
                        if not isinstance(raw_transcript, str):
                            raise ValueError("transcript is not a string")
                        transcript = " ".join(raw_transcript.split())
                        if not transcript:
                            raise ValueError("transcript is empty")

                        raw_display_text = result.get("display_text", "")
                        display_text = (
                            " ".join(raw_display_text.split())
                            if isinstance(raw_display_text, str)
                            else ""
                        )
                        allowed_set = set(allowed)
                        raw_tokens = result.get("animation_tokens", [])
                        # Be liberal at this boundary. A null or otherwise
                        # malformed optional token list must not discard a good
                        # transcript; it simply means no animation can be shown.
                        if not isinstance(raw_tokens, (list, tuple)):
                            raw_tokens = []
                        tokens = tuple(
                            token
                            for token in (
                                str(value).strip().upper() for value in raw_tokens
                            )
                            if token in allowed_set
                        )[:MAX_ANIMATION_TOKENS]
                        raw_confidence = result.get("confidence")
                        confidence = None
                        if isinstance(raw_confidence, (int, float)) and not isinstance(
                            raw_confidence, bool
                        ):
                            confidence = max(
                                0.0, min(1.0, float(raw_confidence))
                            )
                        return SpeechInterpretation(
                            transcript=transcript,
                            display_text=display_text or transcript,
                            animation_tokens=tokens,
                            confidence=confidence,
                        )
                    except ProviderFailure:
                        raise
                    except (json.JSONDecodeError, ValueError, TypeError) as exc:
                        # Do not log response text: it can contain the user's
                        # speech. Metadata is enough to diagnose truncation and
                        # malformed structured output without retaining content.
                        logger.warning(
                            "Invalid Gemini speech result model=%s attempt=%d/2 "
                            "finish=%s chars=%d candidate_tokens=%d "
                            "thought_tokens=%d error=%s",
                            self._model,
                            attempt,
                            finish_reason,
                            len(response_text),
                            candidate_tokens,
                            thought_tokens,
                            type(exc).__name__,
                        )
                        if attempt == 2:
                            raise ProviderFailure(
                                "PROVIDER_BUSY",
                                "Gemini returned an invalid speech interpretation "
                                f"after retry (finish={finish_reason})",
                            ) from exc
        except ProviderFailure:
            raise
        except httpx.TimeoutException as exc:
            raise ProviderFailure("TIMEOUT", "Gemini speech request timed out") from exc
        except httpx.HTTPStatusError as exc:
            status = exc.response.status_code
            if status == 429:
                raise ProviderFailure(
                    "QUOTA_EXCEEDED", "Gemini quota or rate limit was exceeded"
                ) from exc
            detail = self._http_error_message(exc.response)
            suffix = f" ({detail})" if detail else ""
            raise ProviderFailure(
                "PROVIDER_BUSY", f"Gemini speech request failed (HTTP {status}){suffix}"
            ) from exc
        except (httpx.HTTPError, json.JSONDecodeError, ValueError, TypeError) as exc:
            raise ProviderFailure(
                "PROVIDER_BUSY", "Gemini returned an invalid speech interpretation"
            ) from exc
