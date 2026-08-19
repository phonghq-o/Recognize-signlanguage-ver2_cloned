from __future__ import annotations

import json
import time
import unittest

from aura_backend.auth import AuthFailure, DeviceAuthenticator, NonceStore, make_authorization


class DeviceAuthenticatorTests(unittest.TestCase):
    def setUp(self) -> None:
        self.device_id = "AURA-001122334455"
        self.secret = "test-device-secret"
        self.body = json.dumps({"hello": "world"}, separators=(",", ":")).encode()
        self.now = int(time.time())
        self.nonce = "0123456789abcdef0123456789abcdef"
        self.authenticator = DeviceAuthenticator(
            {self.device_id: self.secret},
            nonce_store=NonceStore(ttl_seconds=600),
        )

    def authorization(self) -> str:
        return make_authorization(
            self.device_id,
            self.secret,
            self.body,
            timestamp=self.now,
            nonce=self.nonce,
        )

    def test_accepts_matching_signature(self) -> None:
        result = self.authenticator.authenticate(
            self.authorization(),
            self.body,
            method="POST",
            path="/v1/chat/turn",
            now=self.now,
        )
        self.assertEqual(result, self.device_id)

    def test_rejects_replayed_nonce(self) -> None:
        authorization = self.authorization()
        self.authenticator.authenticate(
            authorization,
            self.body,
            method="POST",
            path="/v1/chat/turn",
            now=self.now,
        )
        with self.assertRaises(AuthFailure):
            self.authenticator.authenticate(
                authorization,
                self.body,
                method="POST",
                path="/v1/chat/turn",
                now=self.now,
            )

    def test_rejects_modified_body(self) -> None:
        with self.assertRaises(AuthFailure):
            self.authenticator.authenticate(
                self.authorization(),
                b"{}",
                method="POST",
                path="/v1/chat/turn",
                now=self.now,
            )
