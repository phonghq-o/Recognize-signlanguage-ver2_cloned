from __future__ import annotations

import json
import os
import time
import unittest

os.environ["AURA_PROVIDER"] = "fake"
os.environ["AURA_DEVICE_SECRETS"] = json.dumps(
    {"AURA-001122334455": "test-device-secret"}
)

from fastapi.testclient import TestClient

from aura_backend.auth import make_authorization
from aura_backend.main import app


class ApiContractTests(unittest.TestCase):
    def setUp(self) -> None:
        self.client = TestClient(app)
        self.device_id = "AURA-001122334455"
        self.secret = "test-device-secret"
        self.body = json.dumps(
            {
                "request_id": "12345678-1234-4234-8234-123456789abc",
                "language": "en",
                "gestures": [
                    {
                        "id": 3,
                        "label": "Hello",
                        "confidence": 0.99,
                        "timestamp_ms": 48120,
                    }
                ],
                "history": [],
                "max_output_tokens": 180,
            },
            separators=(",", ":"),
        ).encode("utf-8")

    def authorization(self, nonce: str) -> str:
        return make_authorization(
            self.device_id,
            self.secret,
            self.body,
            timestamp=int(time.time()),
            nonce=nonce,
        )

    def test_signed_turn_streams_ndjson_and_replays_by_request_id(self) -> None:
        first = self.client.post(
            "/v1/chat/turn",
            content=self.body,
            headers={
                "Authorization": self.authorization(
                    "11111111111111111111111111111111"
                ),
                "Content-Type": "application/json",
            },
        )
        self.assertEqual(first.status_code, 200)
        first_events = [json.loads(line) for line in first.text.splitlines()]
        self.assertEqual(first_events[0]["type"], "start")
        self.assertEqual(first_events[-1]["type"], "done")
        self.assertTrue(any(event["type"] == "delta" for event in first_events))

        replay = self.client.post(
            "/v1/chat/turn",
            content=self.body,
            headers={
                "Authorization": self.authorization(
                    "22222222222222222222222222222222"
                ),
                "Content-Type": "application/json",
            },
        )
        self.assertEqual(replay.status_code, 200)
        self.assertEqual(replay.content, first.content)

    def test_unsigned_turn_is_rejected_with_stable_code(self) -> None:
        response = self.client.post(
            "/v1/chat/turn",
            content=self.body,
            headers={"Content-Type": "application/json"},
        )
        self.assertEqual(response.status_code, 401)
        self.assertEqual(response.json()["code"], "AUTH_FAILED")

    def test_signed_speech_returns_transcript_and_supported_animations(self) -> None:
        audio = b"\x00\x00" * 1_600
        request_id = "87654321-4321-4234-8234-cba987654321"
        authorization = make_authorization(
            self.device_id,
            self.secret,
            audio,
            timestamp=int(time.time()),
            nonce="33333333333333333333333333333333",
            path="/v1/speech/interpret",
        )
        response = self.client.post(
            "/v1/speech/interpret",
            content=audio,
            headers={
                "Authorization": authorization,
                "Content-Type": "application/octet-stream",
                "X-Request-ID": request_id,
                "X-Audio-Format": "pcm-s16le",
                "X-Sample-Rate": "16000",
                "X-Animation-Pack": "core-en-v1",
            },
        )
        self.assertEqual(response.status_code, 200)
        payload = response.json()
        self.assertEqual(payload["request_id"], request_id)
        self.assertEqual(payload["transcript"], "Hello. Can I help you?")
        self.assertEqual(payload["animation_tokens"], ["HELLO", "HELP"])

    def test_speech_rejects_invalid_audio_contract(self) -> None:
        audio = b"\x00\x00" * 1_600
        authorization = make_authorization(
            self.device_id,
            self.secret,
            audio,
            timestamp=int(time.time()),
            nonce="44444444444444444444444444444444",
            path="/v1/speech/interpret",
        )
        response = self.client.post(
            "/v1/speech/interpret",
            content=audio,
            headers={
                "Authorization": authorization,
                "Content-Type": "application/octet-stream",
                "X-Request-ID": "87654321-4321-4234-8234-cba987654322",
                "X-Audio-Format": "wav",
                "X-Sample-Rate": "16000",
            },
        )
        self.assertEqual(response.status_code, 400)
        self.assertEqual(response.json()["code"], "INVALID_AUDIO")
