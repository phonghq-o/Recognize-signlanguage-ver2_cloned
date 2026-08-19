from __future__ import annotations

import threading
from collections import defaultdict
from datetime import UTC, datetime


class QuotaExceeded(Exception):
    pass


class InMemoryMonthlyQuota:
    """Reference quota store. Replace with a transactional managed store at scale."""

    def __init__(self, turn_limit: int) -> None:
        self._turn_limit = turn_limit
        self._counts: dict[tuple[str, str], int] = defaultdict(int)
        self._lock = threading.Lock()

    def reserve(self, device_id: str, now: datetime | None = None) -> int:
        current = now or datetime.now(UTC)
        month = current.strftime("%Y-%m")
        key = (device_id, month)
        with self._lock:
            if self._counts[key] >= self._turn_limit:
                raise QuotaExceeded
            self._counts[key] += 1
            return self._counts[key]
