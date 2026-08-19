from __future__ import annotations

import json
from collections.abc import AsyncIterator, Sequence

import httpx

from .base import ChatProvider, ProviderEvent, ProviderFailure


class OpenAIProvider(ChatProvider):
    def __init__(
        self,
        api_key: str,
        model: str,
        timeout_seconds: float,
        transport: httpx.AsyncBaseTransport | None = None,
    ) -> None:
        self._api_key = api_key
        self._model = model
        self._timeout_seconds = timeout_seconds
        self._transport = transport

    async def stream_chat(
        self,
        *,
        system_prompt: str,
        history: Sequence[tuple[str, str]],
        prompt: str,
        max_output_tokens: int,
    ) -> AsyncIterator[ProviderEvent]:
        if not self._api_key:
            raise ProviderFailure("PROVIDER_BUSY", "OpenAI is not configured")
        input_items = [
            {"role": role, "content": text}
            for role, text in history
        ]
        input_items.append({"role": "user", "content": prompt})
        body = {
            "model": self._model,
            "instructions": system_prompt,
            "input": input_items,
            "max_output_tokens": max_output_tokens,
            "reasoning": {"effort": "none"},
            "text": {"verbosity": "low"},
            "stream": True,
            "store": False,
        }
        headers = {
            "Authorization": f"Bearer {self._api_key}",
            "Content-Type": "application/json",
        }
        input_tokens = 0
        output_tokens = 0
        try:
            async with httpx.AsyncClient(
                timeout=self._timeout_seconds, transport=self._transport
            ) as client:
                async with client.stream(
                    "POST",
                    "https://api.openai.com/v1/responses",
                    headers=headers,
                    json=body,
                ) as response:
                    response.raise_for_status()
                    async for line in response.aiter_lines():
                        if not line.startswith("data: ") or line == "data: [DONE]":
                            continue
                        payload = json.loads(line[6:])
                        event_type = payload.get("type")
                        if event_type == "response.output_text.delta":
                            delta = payload.get("delta", "")
                            if delta:
                                yield ProviderEvent(kind="delta", text=delta)
                        elif event_type == "response.completed":
                            usage = payload.get("response", {}).get("usage", {})
                            input_tokens = usage.get("input_tokens", 0)
                            output_tokens = usage.get("output_tokens", 0)
                        elif event_type == "response.incomplete":
                            reason = (
                                payload.get("response", {})
                                .get("incomplete_details", {})
                                .get("reason", "")
                            )
                            if reason == "content_filter":
                                raise ProviderFailure(
                                    "UNSAFE_REQUEST",
                                    "The request could not be answered safely",
                                )
                            raise ProviderFailure(
                                "PROVIDER_BUSY", "OpenAI response was incomplete"
                            )
                        elif event_type in {"response.failed", "error"}:
                            raise ProviderFailure(
                                "PROVIDER_BUSY", "OpenAI generation failed"
                            )
        except ProviderFailure:
            raise
        except (httpx.HTTPError, json.JSONDecodeError) as exc:
            raise ProviderFailure("PROVIDER_BUSY", "OpenAI request failed") from exc
        yield ProviderEvent(
            kind="done", input_tokens=input_tokens, output_tokens=output_tokens
        )
