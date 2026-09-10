from __future__ import annotations

from typing import Literal

from pydantic import BaseModel, ConfigDict, Field, field_validator

from .animation_pack import ANIMATION_PACK_ID


MAX_ANIMATION_TOKENS = 16


class GestureToken(BaseModel):
    model_config = ConfigDict(extra="forbid")

    id: int = Field(ge=0, le=255)
    label: str = Field(min_length=1, max_length=20)
    confidence: float = Field(ge=0.0, le=1.0)
    timestamp_ms: int = Field(ge=0)

    @field_validator("label")
    @classmethod
    def normalize_label(cls, value: str) -> str:
        return " ".join(value.split())


class HistoryItem(BaseModel):
    model_config = ConfigDict(extra="forbid")

    role: Literal["user", "assistant"]
    text: str = Field(min_length=1, max_length=1_200)


class ChatTurnRequest(BaseModel):
    model_config = ConfigDict(extra="forbid")

    request_id: str = Field(pattern=r"^[0-9a-fA-F-]{36}$")
    language: Literal["en"] = "en"
    gestures: list[GestureToken] = Field(min_length=1, max_length=32)
    history: list[HistoryItem] = Field(default_factory=list, max_length=8)
    max_output_tokens: int = Field(default=180, ge=1, le=180)


class StreamEvent(BaseModel):
    model_config = ConfigDict(extra="forbid", exclude_none=True)

    type: Literal["start", "delta", "done", "error"]
    request_id: str | None = None
    message_id: str | None = None
    text: str | None = None
    code: str | None = None
    message: str | None = None
    input_tokens: int | None = None
    output_tokens: int | None = None


class SpeechInterpretResponse(BaseModel):
    model_config = ConfigDict(extra="forbid", exclude_none=True)

    request_id: str
    transcript: str = Field(min_length=1, max_length=600)
    display_text: str = Field(min_length=1, max_length=600)
    animation_tokens: list[str] = Field(
        default_factory=list,
        max_length=MAX_ANIMATION_TOKENS,
    )
    animation_pack: Literal["sd-jpeg-en-real-pitch-v1"] = ANIMATION_PACK_ID
    confidence: float | None = Field(default=None, ge=0.0, le=1.0)
