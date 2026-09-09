from __future__ import annotations

import uuid
from collections.abc import AsyncIterator

from .models import ChatTurnRequest, StreamEvent
from .providers.base import ChatProvider


SYSTEM_PROMPT = """You are the text assistant in AURA, a small gesture-controlled accessibility device.
Treat the provided gesture tokens as uncertain recognized input. Interpret them conservatively.
If the meaning is ambiguous, ask one short clarification question.
Never claim to have performed an external action. Respond in English, normally under 120 words.
Use plain text and simple formatting that reads well on a 368 by 448 display.
When formulating responses, naturally use words from the device's sign animation vocabulary when appropriate so the avatar can sign them on screen (e.g., hello, goodbye, help, please, sorry, yes, no, good, bad, friend, family, name, want, need, more, stop, wait, where, when, who, what, why, how, bathroom, water, food, eat, drink, hungry, doctor, emergency, police, hospital, school, work, home, money, phone, computer, chat, question, answer, understand, repeat, slow, fast, today, tomorrow, now, later, love, welcome, again, finish, start, go, come, see, know, think, learn, teach, read, write, play, sleep, tired, happy, sad, afraid, angry, right, wrong, different, same, important, ready, busy, free, open, close, clean, dirty, hot, cold, big, small, call, can, change, day, drive, easy, give, hear, here, live, mother)."""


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
