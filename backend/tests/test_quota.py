from __future__ import annotations

import unittest

from aura_backend.quota import InMemoryMonthlyQuota, QuotaExceeded


class QuotaTests(unittest.TestCase):
    def test_enforces_turn_limit(self) -> None:
        quota = InMemoryMonthlyQuota(2)
        self.assertEqual(quota.reserve("device"), 1)
        self.assertEqual(quota.reserve("device"), 2)
        with self.assertRaises(QuotaExceeded):
            quota.reserve("device")
