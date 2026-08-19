from __future__ import annotations

import json
import unittest

import httpx

from aura_backend.providers.gemini import GeminiProvider
from aura_backend.providers.openai import OpenAIProvider
from aura_backend.speech import pcm_s16le_diagnostics


class ProviderAdapterTests(unittest.IsolatedAsyncioTestCase):
    def test_pcm_s16le_diagnostics_distinguishes_silence_and_signal(self) -> None:
        silence = pcm_s16le_diagnostics(b"\x00\x00" * 1_600, 16_000)
        self.assertEqual(silence["peak"], 0)
        self.assertEqual(silence["rms"], 0)
        self.assertEqual(silence["active_percent"], 0)

        samples = (0, 1_000, -1_000, 2_000, -2_000)
        pcm = b"".join(value.to_bytes(2, "little", signed=True) for value in samples)
        signal = pcm_s16le_diagnostics(pcm, 16_000)
        self.assertEqual(signal["peak"], 2_000)
        self.assertGreater(signal["rms"], 1_000)
        self.assertEqual(signal["active_percent"], 80)

    async def test_gemini_sse_is_normalized(self) -> None:
        async def handler(request: httpx.Request) -> httpx.Response:
            self.assertIn("streamGenerateContent", str(request.url))
            self.assertEqual(request.headers["x-goog-api-key"], "key")
            self.assertNotIn("key", request.url.params)
            request_body = json.loads(request.content)
            self.assertIn("systemInstruction", request_body)
            self.assertNotIn("system_instruction", request_body)
            self.assertNotIn("temperature", request_body["generationConfig"])
            payload = {
                "candidates": [
                    {"content": {"parts": [{"text": "Hello"}]}, "finishReason": "STOP"}
                ],
                "usageMetadata": {"promptTokenCount": 9, "candidatesTokenCount": 2},
            }
            return httpx.Response(200, text=f"data: {json.dumps(payload)}\n\n")

        provider = GeminiProvider(
            "key", "gemini-3.5-flash-lite", 2, httpx.MockTransport(handler)
        )
        events = [
            event
            async for event in provider.stream_chat(
                system_prompt="system",
                history=[],
                prompt="prompt",
                max_output_tokens=180,
            )
        ]
        self.assertEqual(events[0].text, "Hello")
        self.assertEqual(events[-1].input_tokens, 9)
        self.assertEqual(events[-1].output_tokens, 2)

    async def test_gemini_falls_back_when_stream_method_is_unavailable(self) -> None:
        async def handler(request: httpx.Request) -> httpx.Response:
            if "streamGenerateContent" in str(request.url):
                return httpx.Response(404, json={"error": {"status": "NOT_FOUND"}})
            self.assertIn("generateContent", str(request.url))
            return httpx.Response(
                200,
                json={
                    "candidates": [
                        {
                            "content": {"parts": [{"text": "Fallback response"}]},
                            "finishReason": "STOP",
                        }
                    ],
                    "usageMetadata": {
                        "promptTokenCount": 7,
                        "candidatesTokenCount": 3,
                    },
                },
            )

        provider = GeminiProvider(
            "key", "gemini-2.5-flash", 2, httpx.MockTransport(handler)
        )
        events = [
            event
            async for event in provider.stream_chat(
                system_prompt="system",
                history=[],
                prompt="prompt",
                max_output_tokens=180,
            )
        ]
        self.assertEqual(events[0].text, "Fallback response")
        self.assertEqual(events[-1].input_tokens, 7)
        self.assertEqual(events[-1].output_tokens, 3)

    async def test_gemini_normalizes_full_model_resource_name(self) -> None:
        async def handler(request: httpx.Request) -> httpx.Response:
            self.assertIn(
                "/models/gemini-3.5-flash-lite:streamGenerateContent",
                str(request.url),
            )
            self.assertNotIn("/models/models/", str(request.url))
            payload = {
                "candidates": [{"content": {"parts": [{"text": "OK"}]}}],
            }
            return httpx.Response(200, text=f"data: {json.dumps(payload)}\n\n")

        provider = GeminiProvider(
            "key", " models/gemini-3.5-flash-lite ", 2, httpx.MockTransport(handler)
        )
        events = [
            event
            async for event in provider.stream_chat(
                system_prompt="system",
                history=[],
                prompt="prompt",
                max_output_tokens=180,
            )
        ]
        self.assertEqual(events[0].text, "OK")

    async def test_gemini_404_includes_safe_google_error_detail(self) -> None:
        async def handler(request: httpx.Request) -> httpx.Response:
            return httpx.Response(
                404,
                json={
                    "error": {
                        "status": "NOT_FOUND",
                        "message": "Model is not available for this API version",
                    }
                },
            )

        provider = GeminiProvider(
            "secret-key", "gemini-missing", 2, httpx.MockTransport(handler)
        )
        with self.assertRaisesRegex(
            Exception, "NOT_FOUND: Model is not available for this API version"
        ):
            _ = [
                event
                async for event in provider.stream_chat(
                    system_prompt="system",
                    history=[],
                    prompt="prompt",
                    max_output_tokens=180,
                )
            ]

    async def test_openai_responses_sse_is_normalized(self) -> None:
        async def handler(request: httpx.Request) -> httpx.Response:
            self.assertEqual(request.url.path, "/v1/responses")
            lines = [
                {"type": "response.output_text.delta", "delta": "Hello"},
                {
                    "type": "response.completed",
                    "response": {"usage": {"input_tokens": 11, "output_tokens": 3}},
                },
            ]
            body = "".join(f"data: {json.dumps(line)}\n\n" for line in lines)
            body += "data: [DONE]\n\n"
            return httpx.Response(200, text=body)

        provider = OpenAIProvider(
            "key", "gpt-5.6-luna", 2, httpx.MockTransport(handler)
        )
        events = [
            event
            async for event in provider.stream_chat(
                system_prompt="system",
                history=[],
                prompt="prompt",
                max_output_tokens=180,
            )
        ]
        self.assertEqual(events[0].text, "Hello")
        self.assertEqual(events[-1].input_tokens, 11)
        self.assertEqual(events[-1].output_tokens, 3)

    async def test_gemini_speech_sends_wav_and_filters_animation_tokens(self) -> None:
        async def handler(request: httpx.Request) -> httpx.Response:
            self.assertIn("generateContent", str(request.url))
            body = json.loads(request.content)
            parts = body["contents"][0]["parts"]
            self.assertEqual(parts[0]["inlineData"]["mimeType"], "audio/wav")
            self.assertTrue(parts[0]["inlineData"]["data"].startswith("UklGR"))
            self.assertIn("Never answer the speaker", parts[1]["text"])
            generation_config = body["generationConfig"]
            self.assertEqual(
                generation_config["responseMimeType"], "application/json"
            )
            self.assertGreaterEqual(generation_config["maxOutputTokens"], 512)
            self.assertEqual(
                generation_config["thinkingConfig"],
                {"thinkingLevel": "minimal"},
            )
            schema = generation_config["responseSchema"]
            self.assertEqual(
                schema["properties"]["animation_tokens"]["items"]["enum"],
                ["HELLO", "HELP"],
            )
            return httpx.Response(
                200,
                json={
                    "candidates": [
                        {
                            "content": {
                                "parts": [
                                    {
                                        "text": json.dumps(
                                            {
                                                "transcript": "Hello, please wait.",
                                                "display_text": "Hello. Please wait.",
                                                "animation_tokens": [
                                                    "hello",
                                                    "WAIT",
                                                    "HELP",
                                                ],
                                                "confidence": 1.7,
                                            }
                                        )
                                    }
                                ]
                            }
                        }
                    ]
                },
            )

        provider = GeminiProvider(
            "key", "gemini-3.5-flash-lite", 2, httpx.MockTransport(handler)
        )
        result = await provider.interpret_speech(
            audio_pcm=b"\x00\x00" * 1_600,
            sample_rate=16_000,
            supported_tokens=("HELLO", "HELP"),
            language="en",
        )
        self.assertEqual(result.transcript, "Hello, please wait.")
        self.assertEqual(result.animation_tokens, ("HELLO", "HELP"))
        self.assertEqual(result.confidence, 1.0)

    async def test_gemini_speech_accepts_null_animation_tokens(self) -> None:
        async def handler(request: httpx.Request) -> httpx.Response:
            del request
            return httpx.Response(
                200,
                json={
                    "candidates": [
                        {
                            "finishReason": "STOP",
                            "content": {
                                "parts": [
                                    {
                                        "text": json.dumps(
                                            {
                                                "transcript": "Can you help me?",
                                                "display_text": "Can you help me?",
                                                "animation_tokens": None,
                                            }
                                        )
                                    }
                                ]
                            },
                        }
                    ]
                },
            )

        provider = GeminiProvider(
            "key", "gemini-3.5-flash-lite", 2, httpx.MockTransport(handler)
        )
        result = await provider.interpret_speech(
            audio_pcm=b"\x00\x00" * 1_600,
            sample_rate=16_000,
            supported_tokens=("HELLO", "HELP"),
            language="en",
        )
        self.assertEqual(result.transcript, "Can you help me?")
        self.assertEqual(result.animation_tokens, ())

    async def test_gemini_speech_ignores_thought_parts_before_json(self) -> None:
        async def handler(request: httpx.Request) -> httpx.Response:
            del request
            return httpx.Response(
                200,
                json={
                    "candidates": [
                        {
                            "finishReason": "STOP",
                            "content": {
                                "parts": [
                                    {
                                        "thought": True,
                                        "text": "I should return {structured JSON}.",
                                    },
                                    {
                                        "text": json.dumps(
                                            {
                                                "transcript": "Hello",
                                                "display_text": "Hello",
                                                "animation_tokens": ["HELLO"],
                                            }
                                        )
                                    },
                                ]
                            },
                        }
                    ]
                },
            )

        provider = GeminiProvider(
            "key", "gemini-3.5-flash-lite", 2, httpx.MockTransport(handler)
        )
        result = await provider.interpret_speech(
            audio_pcm=b"\x00\x00" * 1_600,
            sample_rate=16_000,
            supported_tokens=("HELLO",),
            language="en",
        )
        self.assertEqual(result.transcript, "Hello")
        self.assertEqual(result.animation_tokens, ("HELLO",))

    async def test_gemini_speech_retries_empty_candidate_once(self) -> None:
        request_count = 0

        async def handler(request: httpx.Request) -> httpx.Response:
            nonlocal request_count
            del request
            request_count += 1
            if request_count == 1:
                return httpx.Response(
                    200,
                    json={
                        "candidates": [
                            {"finishReason": "MAX_TOKENS", "content": {"parts": []}}
                        ]
                    },
                )
            return httpx.Response(
                200,
                json={
                    "candidates": [
                        {
                            "finishReason": "STOP",
                            "content": {
                                "parts": [
                                    {
                                        "text": json.dumps(
                                            {
                                                "transcript": "Hello",
                                                "display_text": "Hello",
                                                "animation_tokens": ["HELLO"],
                                            }
                                        )
                                    }
                                ]
                            },
                        }
                    ]
                },
            )

        provider = GeminiProvider(
            "key", "gemini-3.5-flash-lite", 2, httpx.MockTransport(handler)
        )
        result = await provider.interpret_speech(
            audio_pcm=b"\x00\x00" * 1_600,
            sample_rate=16_000,
            supported_tokens=("HELLO", "HELP"),
            language="en",
        )
        self.assertEqual(request_count, 2)
        self.assertEqual(result.transcript, "Hello")
        self.assertEqual(result.animation_tokens, ("HELLO",))

    async def test_gemini_2_speech_omits_gemini_3_thinking_level(self) -> None:
        async def handler(request: httpx.Request) -> httpx.Response:
            body = json.loads(request.content)
            self.assertNotIn("thinkingConfig", body["generationConfig"])
            return httpx.Response(
                200,
                json={
                    "candidates": [
                        {
                            "finishReason": "STOP",
                            "content": {
                                "parts": [
                                    {
                                        "text": json.dumps(
                                            {
                                                "transcript": "Hello",
                                                "display_text": "Hello",
                                                "animation_tokens": ["HELLO"],
                                            }
                                        )
                                    }
                                ]
                            },
                        }
                    ]
                },
            )

        provider = GeminiProvider(
            "key", "gemini-2.5-flash-lite", 2, httpx.MockTransport(handler)
        )
        result = await provider.interpret_speech(
            audio_pcm=b"\x00\x00" * 1_600,
            sample_rate=16_000,
            supported_tokens=("HELLO",),
            language="en",
        )
        self.assertEqual(result.transcript, "Hello")

    async def test_gemini_speech_accepts_json_wrapped_in_prose(self) -> None:
        async def handler(request: httpx.Request) -> httpx.Response:
            del request
            result = {
                "transcript": "Hello, can you help me?",
                "display_text": "Hello. Can you help me?",
                "animation_tokens": ["HELLO", "HELP"],
            }
            return httpx.Response(
                200,
                json={
                    "candidates": [
                        {
                            "content": {
                                "parts": [
                                    {
                                        "text": "Here is the transcription:\n"
                                        + json.dumps(result)
                                    }
                                ]
                            }
                        }
                    ]
                },
            )

        provider = GeminiProvider(
            "key", "gemini-3.5-flash-lite", 2, httpx.MockTransport(handler)
        )
        result = await provider.interpret_speech(
            audio_pcm=b"\x00\x00" * 1_600,
            sample_rate=16_000,
            supported_tokens=("HELLO", "HELP"),
            language="en",
        )
        self.assertEqual(result.transcript, "Hello, can you help me?")
        self.assertEqual(result.animation_tokens, ("HELLO", "HELP"))
