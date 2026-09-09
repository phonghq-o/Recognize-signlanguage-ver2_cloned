from __future__ import annotations

import json
import os
from dataclasses import dataclass, field


@dataclass(frozen=True, slots=True)
class Settings:
    provider: str = "fake"
    device_secrets: dict[str, str] = field(default_factory=dict)
    monthly_turn_limit: int = 1_000
    auth_clock_skew_seconds: int = 300
    nonce_ttl_seconds: int = 600
    provider_timeout_seconds: float = 30.0
    gemini_api_key: str = ""
    gemini_model: str = "gemini-2.5-flash-lite"
    gemini_live_model: str = "gemini-3.1-flash-live-preview"
    openai_api_key: str = ""
    openai_model: str = "gpt-5.6-luna"

    @classmethod
    def from_env(cls) -> "Settings":
        raw_secrets = os.getenv("AURA_DEVICE_SECRETS", "{}")
        try:
            secrets = json.loads(raw_secrets)
        except json.JSONDecodeError as exc:
            raise RuntimeError("AURA_DEVICE_SECRETS must be a JSON object") from exc
        if not isinstance(secrets, dict) or not all(
            isinstance(key, str) and isinstance(value, str)
            for key, value in secrets.items()
        ):
            raise RuntimeError("AURA_DEVICE_SECRETS must map device IDs to secrets")

        return cls(
            provider=os.getenv("AURA_PROVIDER", "fake").strip().lower(),
            device_secrets=secrets,
            monthly_turn_limit=int(os.getenv("AURA_MONTHLY_TURN_LIMIT", "1000")),
            auth_clock_skew_seconds=int(os.getenv("AURA_AUTH_CLOCK_SKEW_SECONDS", "300")),
            nonce_ttl_seconds=int(os.getenv("AURA_NONCE_TTL_SECONDS", "600")),
            provider_timeout_seconds=float(os.getenv("AURA_PROVIDER_TIMEOUT_SECONDS", "30")),
            gemini_api_key=os.getenv("AURA_GEMINI_API_KEY", "").strip(),
            gemini_model=os.getenv(
                "AURA_GEMINI_MODEL", "gemini-2.5-flash-lite"
            ).strip(),
            gemini_live_model=os.getenv(
                "AURA_GEMINI_LIVE_MODEL", "gemini-3.1-flash-live-preview"
            ).strip(),
            openai_api_key=os.getenv("AURA_OPENAI_API_KEY", ""),
            openai_model=os.getenv("AURA_OPENAI_MODEL", "gpt-5.6-luna"),
        )
