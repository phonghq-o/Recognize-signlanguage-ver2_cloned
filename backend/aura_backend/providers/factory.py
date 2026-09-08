from __future__ import annotations

from ..config import Settings
from .base import ChatProvider
from .fake import FakeProvider
from .gemini import GeminiProvider
from .openai import OpenAIProvider


def create_provider(settings: Settings) -> ChatProvider:
    if settings.provider == "fake":
        return FakeProvider()
    if settings.provider == "gemini":
        return GeminiProvider(
            settings.gemini_api_key,
            settings.gemini_model,
            settings.provider_timeout_seconds,
            live_model=settings.gemini_live_model,
        )
    if settings.provider == "openai":
        return OpenAIProvider(
            settings.openai_api_key,
            settings.openai_model,
            settings.provider_timeout_seconds,
        )
    raise RuntimeError(f"Unsupported AURA_PROVIDER: {settings.provider}")
