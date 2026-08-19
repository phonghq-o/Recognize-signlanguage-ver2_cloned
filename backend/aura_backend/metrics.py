from __future__ import annotations

import threading


class AggregateMetrics:
    """Content-free process metrics suitable for a monitoring scraper."""

    def __init__(self) -> None:
        self._lock = threading.Lock()
        self._turns = 0
        self._errors = 0
        self._input_tokens = 0
        self._output_tokens = 0
        self._latency_seconds = 0.0

    def record(
        self,
        *,
        latency_seconds: float,
        input_tokens: int,
        output_tokens: int,
        failed: bool,
    ) -> None:
        with self._lock:
            self._turns += 1
            self._errors += int(failed)
            self._input_tokens += input_tokens
            self._output_tokens += output_tokens
            self._latency_seconds += latency_seconds

    def prometheus(self) -> str:
        with self._lock:
            return (
                f"aura_chat_turns_total {self._turns}\n"
                f"aura_chat_errors_total {self._errors}\n"
                f"aura_chat_input_tokens_total {self._input_tokens}\n"
                f"aura_chat_output_tokens_total {self._output_tokens}\n"
                f"aura_chat_latency_seconds_sum {self._latency_seconds:.6f}\n"
            )
