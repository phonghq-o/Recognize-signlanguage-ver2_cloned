from __future__ import annotations

import unittest

from aura_backend.idempotency import InMemoryRequestRegistry


class IdempotencyTests(unittest.TestCase):
    def test_replays_complete_request_and_blocks_in_progress_duplicate(self) -> None:
        registry = InMemoryRequestRegistry()
        self.assertEqual(registry.reserve("device", "request")[0], "new")
        self.assertEqual(registry.reserve("device", "request")[0], "in_progress")
        registry.complete("device", "request", [b'{"type":"done"}\n'])
        state, events = registry.reserve("device", "request")
        self.assertEqual(state, "cached")
        self.assertEqual(events, [b'{"type":"done"}\n'])
