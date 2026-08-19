from __future__ import annotations

import unittest

from aura_backend.models import ChatTurnRequest, GestureToken
from aura_backend.providers.fake import FakeProvider
from aura_backend.service import GestureChatService, _chunk_delta


class ServiceTests(unittest.IsolatedAsyncioTestCase):
    async def test_fake_provider_stream_contract(self) -> None:
        service = GestureChatService(FakeProvider())
        request = ChatTurnRequest(
            request_id="12345678-1234-4234-8234-123456789abc",
            gestures=[
                GestureToken(id=3, label="Hello", confidence=0.99, timestamp_ms=1)
            ],
        )
        events = [event async for event in service.stream(request)]
        self.assertEqual(events[0].type, "start")
        self.assertEqual(events[-1].type, "done")
        self.assertIn("Hello", "".join(event.text or "" for event in events))

    def test_utf8_chunks_do_not_split_characters(self) -> None:
        chunks = _chunk_delta("🙂" * 100, max_utf8_bytes=13)
        self.assertEqual("".join(chunks), "🙂" * 100)
        self.assertTrue(all(len(chunk.encode("utf-8")) <= 13 for chunk in chunks))


if __name__ == "__main__":
    unittest.main()
