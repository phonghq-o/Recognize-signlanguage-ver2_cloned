from __future__ import annotations

import math

from .models import SpeechInterpretResponse
from .providers.base import ChatProvider


# This must match the firmware's ASL-alpha animation pack. These are visual
# references pending fluent-signer validation, not a claim of full ASL
# translation.
SUPPORTED_ANIMATION_TOKENS = (
    "HELLO", "YES", "NO", "HELP", "THANKS", "PLEASE", "SORRY", "STOP",
    "MORE", "ME", "YOU", "WANT", "NEED", "EAT",
)


def pcm_s16le_diagnostics(audio_pcm: bytes, sample_rate: int) -> dict[str, float | int]:
    """Return aggregate signal metrics without retaining or logging speech content."""
    total_samples = len(audio_pcm) // 2
    if total_samples == 0 or sample_rate <= 0:
        return {
            "duration_seconds": 0.0,
            "peak": 0,
            "rms": 0.0,
            "active_percent": 0.0,
            "dc_offset": 0.0,
        }

    # Limit diagnostic CPU cost for long clips while preserving the signal shape.
    stride = max(1, total_samples // 32_000)
    peak = 0
    sum_samples = 0
    sum_squares = 0
    active_samples = 0
    inspected = 0
    for sample_index in range(0, total_samples, stride):
        offset = sample_index * 2
        sample = int.from_bytes(
            audio_pcm[offset : offset + 2], "little", signed=True
        )
        absolute = abs(sample)
        peak = max(peak, absolute)
        sum_samples += sample
        sum_squares += sample * sample
        active_samples += int(absolute >= 128)
        inspected += 1

    return {
        "duration_seconds": total_samples / sample_rate,
        "peak": peak,
        "rms": math.sqrt(sum_squares / inspected),
        "active_percent": active_samples * 100.0 / inspected,
        "dc_offset": sum_samples / inspected,
    }


class SpeechInterpretService:
    def __init__(self, provider: ChatProvider) -> None:
        self._provider = provider

    async def interpret(
        self,
        *,
        request_id: str,
        audio_pcm: bytes,
        sample_rate: int,
        language: str = "en",
    ) -> SpeechInterpretResponse:
        result = await self._provider.interpret_speech(
            audio_pcm=audio_pcm,
            sample_rate=sample_rate,
            supported_tokens=SUPPORTED_ANIMATION_TOKENS,
            language=language,
        )
        allowed = set(SUPPORTED_ANIMATION_TOKENS)
        tokens = [
            token
            for token in (value.upper() for value in result.animation_tokens)
            if token in allowed
        ][:32]
        return SpeechInterpretResponse(
            request_id=request_id,
            transcript=result.transcript[:600],
            display_text=result.display_text[:600],
            animation_tokens=tokens,
            confidence=result.confidence,
        )
