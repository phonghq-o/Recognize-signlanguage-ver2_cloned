from __future__ import annotations

import math
import re
from collections.abc import AsyncIterator

from .animation_pack import ANIMATION_TOKENS
from .generated_daily_animation_tokens import DAILY_PHRASE_TO_ANIMATION
from .models import MAX_ANIMATION_TOKENS, SpeechInterpretResponse
from .providers.base import ChatProvider, SpeechTranscriptEvent


# This is the exact vocabulary represented by the current SD JPEG pack.  Do
# not add an aspirational word here unless its clip is added to the pack.
SUPPORTED_ANIMATION_TOKENS = ANIMATION_TOKENS
_SUPPORTED_ANIMATION_TOKEN_SET = frozenset(SUPPORTED_ANIMATION_TOKENS)

_WORD_TO_ANIMATION = {
    "hello": "HELLO", "hi": "HELLO", "hey": "HELLO",
    "yes": "YES", "yeah": "YES", "yep": "YES",
    "no": "NO", "nope": "NO",
    "help": "HELP", "assist": "HELP", "assistance": "HELP",
    "thank": "THANKS", "thanks": "THANKS",
    "please": "PLEASE", "sorry": "SORRY", "stop": "STOP",
    "more": "MORE", "me": "ME", "my": "ME", "myself": "ME",
    "you": "YOU", "your": "YOU",
    "want": "WANT", "need": "NEED",
    "eat": "EAT", "food": "EAT", "hungry": "HUNGRY",
    "drink": "DRINK", "water": "WATER",
    "goodbye": "GOODBYE", "bye": "GOODBYE",
    "good": "GOOD", "bad": "BAD",
    "friend": "FRIEND", "friends": "FRIEND",
    "family": "FAMILY", "name": "NAME", "meet": "MEET", "nice": "NICE",
    "wait": "WAIT", "where": "WHERE", "when": "WHEN", "who": "WHO",
    "what": "WHAT", "why": "WHY", "how": "HOW",
    "bathroom": "BATHROOM", "restroom": "BATHROOM", "toilet": "BATHROOM",
    "doctor": "DOCTOR", "doctors": "DOCTOR", "physician": "DOCTOR",
    "emergency": "EMERGENCY", "police": "POLICE", "cop": "POLICE",
    "hospital": "HOSPITAL", "clinic": "HOSPITAL",
    "school": "SCHOOL", "work": "WORK", "working": "WORK",
    "home": "HOME", "house": "HOME",
    "money": "MONEY", "cash": "MONEY",
    "phone": "PHONE", "telephone": "PHONE",
    "computer": "COMPUTER", "pc": "COMPUTER", "laptop": "COMPUTER",
    "chat": "CHAT", "question": "QUESTION", "questions": "QUESTION",
    "answer": "ANSWER", "answers": "ANSWER",
    "understand": "UNDERSTAND", "repeat": "REPEAT",
    "slow": "SLOW", "fast": "FAST", "quick": "FAST",
    "today": "TODAY", "tomorrow": "TOMORROW", "now": "NOW", "later": "LATER",
    "love": "LOVE", "welcome": "WELCOME", "again": "AGAIN",
    "finish": "FINISH", "done": "FINISH",
    "start": "START", "begin": "START",
    "go": "GO", "going": "GO", "come": "COME", "coming": "COME",
    "see": "SEE", "saw": "SEE", "look": "SEE",
    "know": "KNOW", "think": "THINK",
    "learn": "LEARN", "teach": "TEACH",
    "read": "READ", "reading": "READ",
    "write": "WRITE", "writing": "WRITE",
    "play": "PLAY", "playing": "PLAY",
    "sleep": "SLEEP", "sleeping": "SLEEP",
    "tired": "TIRED", "exhausted": "TIRED",
    "happy": "HAPPY", "glad": "HAPPY",
    "sad": "SAD", "unhappy": "SAD",
    "afraid": "AFRAID", "scared": "AFRAID",
    "angry": "ANGRY", "mad": "ANGRY",
    "right": "RIGHT", "correct": "RIGHT",
    "wrong": "WRONG", "incorrect": "WRONG",
    "different": "DIFFERENT", "same": "SAME",
    "important": "IMPORTANT", "ready": "READY",
    "busy": "BUSY", "free": "FREE",
    "open": "OPEN", "close": "CLOSE", "closed": "CLOSE",
    "clean": "CLEAN", "dirty": "DIRTY",
    "hot": "HOT", "cold": "COLD",
    "big": "BIG", "large": "BIG",
    "small": "SMALL", "little": "SMALL",
    "call": "CALL",
    "can": "CAN",
    "change": "CHANGE", "day": "DAY", "drive": "DRIVE",
    "easy": "EASY", "give": "GIVE",
    "hear": "HEAR", "here": "HERE",
    "live": "LIVE",
    "mother": "MOTHER", "mom": "MOTHER", "mama": "MOTHER",
    "about": "ABOUT", "after": "AFTER", "agree": "AGREE",
    "airplane": "AIRPLANE", "all": "ALL", "allow": "ALLOW",
    "almost": "ALMOST", "alone": "ALONE", "already": "ALREADY",
    "always": "ALWAYS", "amazing": "AMAZING", "animal": "ANIMAL",
    "another": "ANOTHER", "apartment": "APARTMENT", "apple": "APPLE",
    "appointment": "APPOINTMENT", "arrive": "ARRIVE",
}

# The generated real-signer contract is the source of truth for direct
# one-word mappings.  This deliberately overwrites stale aliases above (for
# example FOOD previously pointed at EAT) without changing the tokenizer.
_WORD_TO_ANIMATION.update(
    {
        token.lower(): token
        for token in SUPPORTED_ANIMATION_TOKENS
        if "_" not in token
    }
)
_WORD_TO_ANIMATION.update(
    {
        "hi": "HELLO",
        "hey": "HELLO",
        "yeah": "YES",
        "yep": "YES",
        "nope": "NO",
        "thank": "THANK_YOU",
        "thanks": "THANK_YOU",
        "me": "I",
        "my": "I",
        "myself": "I",
        "assist": "HELP",
        "assistance": "HELP",
        "restroom": "BATHROOM",
        "toilet": "BATHROOM",
        "physician": "DOCTOR",
        "clinic": "HOSPITAL",
        "telephone": "PHONE",
        "done": "FINISH",
        "begin": "START",
        "scared": "AFRAID",
        "exhausted": "TIRED",
    }
)

_TRANSCRIPT_WORD_RE = re.compile(r"[a-zA-Z0-9]+")


def _normalized_words(value: str) -> tuple[str, ...]:
    return tuple(_TRANSCRIPT_WORD_RE.findall(value.lower()))


def _daily_phrases_by_first_word() -> dict[
    str, tuple[tuple[tuple[str, ...], str], ...]
]:
    allowed = set(SUPPORTED_ANIMATION_TOKENS)
    grouped: dict[str, list[tuple[tuple[str, ...], str]]] = {}
    for phrase, raw_token in DAILY_PHRASE_TO_ANIMATION.items():
        words = _normalized_words(phrase)
        token = raw_token.upper()
        if not words or token not in allowed:
            continue
        grouped.setdefault(words[0], []).append((words, token))
    return {
        first: tuple(sorted(entries, key=lambda entry: len(entry[0]), reverse=True))
        for first, entries in grouped.items()
    }


_DAILY_PHRASES_BY_FIRST_WORD = _daily_phrases_by_first_word()


def _append_animation_token(result: list[str], token: str | None) -> None:
    if (
        token is not None
        and token in _SUPPORTED_ANIMATION_TOKEN_SET
        and (not result or result[-1] != token)
    ):
        result.append(token)


def animation_tokens_for_transcript(transcript: str) -> list[str]:
    """Greedily map transcript phrases, then words, to local animations."""
    words = _normalized_words(transcript)
    result: list[str] = []
    index = 0
    while index < len(words) and len(result) < MAX_ANIMATION_TOKENS:
        matched = False
        for phrase_words, token in _DAILY_PHRASES_BY_FIRST_WORD.get(
            words[index], ()
        ):
            phrase_end = index + len(phrase_words)
            if words[index:phrase_end] == phrase_words:
                _append_animation_token(result, token)
                index = phrase_end
                matched = True
                break
        if not matched:
            _append_animation_token(result, _WORD_TO_ANIMATION.get(words[index]))
            index += 1
    return result


def pcm_s16le_diagnostics(audio_pcm: bytes, sample_rate: int) -> dict[str, float | int]:
    """Return aggregate signal metrics without retaining or logging speech content."""
    total_samples = len(audio_pcm) // 2
    if total_samples == 0 or sample_rate <= 0:
        return {
            "duration_seconds": 0.0,
            "peak": 0,
            "rms": 0.0,
            "active_percent": 0.0,
            "dc_offset": 0.0,
        }

    # Limit diagnostic CPU cost for long clips while preserving the signal shape.
    stride = max(1, total_samples // 32_000)
    peak = 0
    sum_samples = 0
    sum_squares = 0
    active_samples = 0
    inspected = 0
    for sample_index in range(0, total_samples, stride):
        offset = sample_index * 2
        sample = int.from_bytes(
            audio_pcm[offset : offset + 2], "little", signed=True
        )
        absolute = abs(sample)
        peak = max(peak, absolute)
        sum_samples += sample
        sum_squares += sample * sample
        active_samples += int(absolute >= 128)
        inspected += 1

    return {
        "duration_seconds": total_samples / sample_rate,
        "peak": peak,
        "rms": math.sqrt(sum_squares / inspected),
        "active_percent": active_samples * 100.0 / inspected,
        "dc_offset": sum_samples / inspected,
    }


class SpeechInterpretService:
    def __init__(self, provider: ChatProvider) -> None:
        self._provider = provider

    async def interpret(
        self,
        *,
        request_id: str,
        audio_pcm: bytes,
        sample_rate: int,
        language: str = "en",
    ) -> SpeechInterpretResponse:
        result = await self._provider.interpret_speech(
            audio_pcm=audio_pcm,
            sample_rate=sample_rate,
            supported_tokens=SUPPORTED_ANIMATION_TOKENS,
            language=language,
        )
        deterministic_tokens = animation_tokens_for_transcript(result.transcript)
        if deterministic_tokens:
            # The transcript is the source of truth for exact phrases. This
            # prevents a partial provider suggestion such as YOU from
            # suppressing the reviewed THANK_YOU clip.
            tokens = deterministic_tokens[:MAX_ANIMATION_TOKENS]
        else:
            tokens = []
            for value in result.animation_tokens:
                token = value.upper()
                if token in _SUPPORTED_ANIMATION_TOKEN_SET and (
                    not tokens or tokens[-1] != token
                ):
                    tokens.append(token)
                if len(tokens) == MAX_ANIMATION_TOKENS:
                    break
        return SpeechInterpretResponse(
            request_id=request_id,
            transcript=result.transcript[:600],
            display_text=result.display_text[:600],
            animation_tokens=tokens,
            confidence=result.confidence,
        )

    async def stream_transcript(
        self,
        *,
        audio_chunks: AsyncIterator[bytes],
        sample_rate: int,
        language: str = "en",
    ) -> AsyncIterator[SpeechTranscriptEvent]:
        async for event in self._provider.stream_speech_transcript(
            audio_chunks=audio_chunks,
            sample_rate=sample_rate,
            language=language,
        ):
            yield event

    def from_transcript(
        self,
        *,
        request_id: str,
        transcript: str,
    ) -> SpeechInterpretResponse:
        normalized = " ".join(transcript.split())[:600]
        if not normalized:
            raise ValueError("transcript cannot be empty")
        return SpeechInterpretResponse(
            request_id=request_id,
            transcript=normalized,
            display_text=normalized,
            animation_tokens=animation_tokens_for_transcript(normalized),
        )
