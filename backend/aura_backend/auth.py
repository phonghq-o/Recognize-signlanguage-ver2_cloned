from __future__ import annotations

import hashlib
import hmac
import threading
import time
from dataclasses import dataclass


@dataclass(slots=True)
class AuthFailure(Exception):
    message: str
    code: str = "AUTH_FAILED"


class NonceStore:
    def __init__(self, ttl_seconds: int = 600) -> None:
        self._ttl_seconds = ttl_seconds
        self._values: dict[tuple[str, str], float] = {}
        self._lock = threading.Lock()

    def check_and_store(self, device_id: str, nonce: str, now: float) -> bool:
        with self._lock:
            cutoff = now - self._ttl_seconds
            expired = [key for key, seen_at in self._values.items() if seen_at < cutoff]
            for key in expired:
                self._values.pop(key, None)
            key = (device_id, nonce)
            if key in self._values:
                return False
            self._values[key] = now
            return True


class DeviceAuthenticator:
    def __init__(
        self,
        device_secrets: dict[str, str],
        *,
        clock_skew_seconds: int = 300,
        nonce_store: NonceStore | None = None,
    ) -> None:
        self._device_secrets = device_secrets
        self._clock_skew_seconds = clock_skew_seconds
        self._nonce_store = nonce_store or NonceStore()

    def authenticate(
        self,
        authorization: str | None,
        body: bytes,
        *,
        method: str,
        path: str,
        now: float | None = None,
    ) -> str:
        if not authorization or not authorization.startswith("AURA-HMAC "):
            raise AuthFailure("Missing device authorization")
        fields = authorization.removeprefix("AURA-HMAC ").split(":")
        if len(fields) != 4:
            raise AuthFailure("Malformed device authorization")
        device_id, timestamp_text, nonce, supplied_signature = fields
        secret = self._device_secrets.get(device_id)
        if secret is None:
            raise AuthFailure("Unknown device")
        if not timestamp_text.isdigit() or len(nonce) != 32 or len(supplied_signature) != 64:
            raise AuthFailure("Malformed authorization fields")

        current = time.time() if now is None else now
        timestamp = int(timestamp_text)
        if abs(current - timestamp) > self._clock_skew_seconds:
            raise AuthFailure("Device clock is outside the allowed window")

        body_hash = hashlib.sha256(body).hexdigest()
        canonical = f"{method.upper()}\n{path}\n{timestamp_text}\n{nonce}\n{body_hash}"
        expected = hmac.new(
            secret.encode("utf-8"),
            canonical.encode("utf-8"),
            hashlib.sha256,
        ).hexdigest()
        if not hmac.compare_digest(expected, supplied_signature):
            raise AuthFailure("Invalid signature")
        if not self._nonce_store.check_and_store(device_id, nonce, current):
            raise AuthFailure("Replayed request")
        return device_id


def make_authorization(
    device_id: str,
    secret: str,
    body: bytes,
    *,
    timestamp: int,
    nonce: str,
    method: str = "POST",
    path: str = "/v1/chat/turn",
) -> str:
    body_hash = hashlib.sha256(body).hexdigest()
    canonical = f"{method}\n{path}\n{timestamp}\n{nonce}\n{body_hash}"
    signature = hmac.new(
        secret.encode("utf-8"), canonical.encode("utf-8"), hashlib.sha256
    ).hexdigest()
    return f"AURA-HMAC {device_id}:{timestamp}:{nonce}:{signature}"
