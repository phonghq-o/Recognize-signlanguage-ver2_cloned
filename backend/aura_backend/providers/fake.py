from __future__ import annotations

import asyncio
from collections.abc import AsyncIterator, Sequence

from .base import (
    ChatProvider,
    ProviderEvent,
    SpeechInterpretation,
    SpeechTranscriptEvent,
)


class FakeProvider(ChatProvider):
    def __init__(self, *, delay_seconds: float = 0.0) -> None:
        self._delay_seconds = delay_seconds

    async def stream_chat(
        self,
        *,
        system_prompt: str,
        history: Sequence[tuple[str, str]],
        prompt: str,
        max_output_tokens: int,
    ) -> AsyncIterator[ProviderEvent]:
        del system_prompt, history, max_output_tokens
        recognized = prompt.partition(":")[2].strip()
        if not recognized:
            answer = "I could not identify the gesture sequence. Please try again."
        elif recognized.lower() in {"hello", "hello good bye"}:
            answer = "Hello! How can I help you today?"
        else:
            answer = (
                f"I understood the gesture tokens as: {recognized}. "
                "What would you like help with?"
            )
        for start in range(0, len(answer), 16):
            if self._delay_seconds:
                await asyncio.sleep(self._delay_seconds)
            yield ProviderEvent(kind="delta", text=answer[start : start + 16])
        yield ProviderEvent(
            kind="done",
            input_tokens=max(1, len(prompt) // 4),
            output_tokens=max(1, len(answer) // 4),
        )

    async def interpret_speech(
        self,
        *,
        audio_pcm: bytes,
        sample_rate: int,
        supported_tokens: Sequence[str],
        language: str,
    ) -> SpeechInterpretation:
        del sample_rate, language
        if not audio_pcm:
            raise ValueError("audio_pcm cannot be empty")
        allowed = set(supported_tokens)
        tokens = tuple(token for token in ("HELLO", "HELP") if token in allowed)
        return SpeechInterpretation(
            transcript="Hello. Can I help you?",
            display_text="Hello. Can I help you?",
            animation_tokens=tokens,
            confidence=1.0,
        )

    async def stream_speech_transcript(
        self,
        *,
        audio_chunks: AsyncIterator[bytes],
        sample_rate: int,
        language: str,
    ) -> AsyncIterator[SpeechTranscriptEvent]:
        del sample_rate, language
        received = 0
        partial_sent = False
        async for chunk in audio_chunks:
            received += len(chunk)
            if received and not partial_sent:
                partial_sent = True
                yield SpeechTranscriptEvent(kind="partial", text="Hello")
        if received == 0:
            raise ValueError("audio stream cannot be empty")
        yield SpeechTranscriptEvent(
            kind="final", text="Hello. Can I help you?"
        )
