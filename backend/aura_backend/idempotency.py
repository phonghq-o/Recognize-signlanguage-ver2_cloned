from __future__ import annotations

import threading
import time
from dataclasses import dataclass, field


@dataclass(slots=True)
class RequestEntry:
    created_at: float
    complete: bool = False
    events: list[bytes] = field(default_factory=list)


class InMemoryRequestRegistry:
    """Prevents duplicate provider calls when a device retries before acknowledgement."""

    def __init__(self, ttl_seconds: int = 900) -> None:
        self._ttl_seconds = ttl_seconds
        self._entries: dict[tuple[str, str], RequestEntry] = {}
        self._lock = threading.Lock()

    def reserve(
        self, device_id: str, request_id: str, now: float | None = None
    ) -> tuple[str, list[bytes]]:
        current = time.time() if now is None else now
        key = (device_id, request_id)
        with self._lock:
            cutoff = current - self._ttl_seconds
            expired = [
                entry_key
                for entry_key, entry in self._entries.items()
                if entry.created_at < cutoff
            ]
            for entry_key in expired:
                self._entries.pop(entry_key, None)
            existing = self._entries.get(key)
            if existing is None:
                self._entries[key] = RequestEntry(created_at=current)
                return "new", []
            if existing.complete:
                return "cached", list(existing.events)
            return "in_progress", []

    def complete(self, device_id: str, request_id: str, events: list[bytes]) -> None:
        key = (device_id, request_id)
        with self._lock:
            entry = self._entries.get(key)
            if entry is None:
                entry = RequestEntry(created_at=time.time())
                self._entries[key] = entry
            entry.events = list(events)
            entry.complete = True

    def abandon(self, device_id: str, request_id: str) -> None:
        with self._lock:
            self._entries.pop((device_id, request_id), None)
