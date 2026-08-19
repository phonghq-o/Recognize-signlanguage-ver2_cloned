from __future__ import annotations

from abc import ABC, abstractmethod
from collections.abc import AsyncIterator, Sequence
from dataclasses import dataclass
from typing import Literal


@dataclass(frozen=True, slots=True)
class ProviderEvent:
    kind: Literal["delta", "done"]
    text: str = ""
    input_tokens: int = 0
    output_tokens: int = 0


@dataclass(slots=True)
class ProviderFailure(Exception):
    code: str
    message: str


@dataclass(frozen=True, slots=True)
class SpeechInterpretation:
    transcript: str
    display_text: str
    animation_tokens: tuple[str, ...]
    confidence: float | None = None


class ChatProvider(ABC):
    @abstractmethod
    async def stream_chat(
        self,
        *,
        system_prompt: str,
        history: Sequence[tuple[str, str]],
        prompt: str,
        max_output_tokens: int,
    ) -> AsyncIterator[ProviderEvent]:
        raise NotImplementedError

    async def interpret_speech(
        self,
        *,
        audio_pcm: bytes,
        sample_rate: int,
        supported_tokens: Sequence[str],
        language: str,
    ) -> SpeechInterpretation:
        del audio_pcm, sample_rate, supported_tokens, language
        raise ProviderFailure(
            "PROVIDER_BUSY", "The configured provider does not support speech input"
        )
