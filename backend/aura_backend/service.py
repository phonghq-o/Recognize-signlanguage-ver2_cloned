from __future__ import annotations

import uuid
from collections.abc import AsyncIterator

from .models import ChatTurnRequest, StreamEvent
from .providers.base import ChatProvider


SYSTEM_PROMPT = """You are the text assistant in AURA, a small gesture-controlled accessibility device.
Treat the provided gesture tokens as uncertain recognized input. Interpret them conservatively.
If the meaning is ambiguous, ask one short clarification question.
Never claim to have performed an external action. Respond in English, normally under 120 words.
Use plain text and simple formatting that reads well on a 368 by 448 display."""


def _chunk_delta(text: str, max_utf8_bytes: int = 160) -> list[str]:
    chunks: list[str] = []
    current = ""
    current_bytes = 0
    for character in text:
        encoded_size = len(character.encode("utf-8"))
        if current and current_bytes + encoded_size > max_utf8_bytes:
            chunks.append(current)
            current = character
            current_bytes = encoded_size
        else:
            current += character
            current_bytes += encoded_size
    if current:
        chunks.append(current)
    return chunks


class GestureChatService:
    def __init__(self, provider: ChatProvider) -> None:
        self._provider = provider

    async def stream(self, turn: ChatTurnRequest) -> AsyncIterator[StreamEvent]:
        message_id = str(uuid.uuid4())
        yield StreamEvent(
            type="start", request_id=turn.request_id, message_id=message_id
        )
        prompt = "Recognized gesture tokens: " + " ".join(
            token.label for token in turn.gestures
        )
        history = [(item.role, item.text) for item in turn.history]
        async for event in self._provider.stream_chat(
            system_prompt=SYSTEM_PROMPT,
            history=history,
            prompt=prompt,
            max_output_tokens=turn.max_output_tokens,
        ):
            if event.kind == "delta":
                for chunk in _chunk_delta(event.text):
                    yield StreamEvent(type="delta", text=chunk)
            else:
                yield StreamEvent(
                    type="done",
                    input_tokens=event.input_tokens,
                    output_tokens=event.output_tokens,
                )
