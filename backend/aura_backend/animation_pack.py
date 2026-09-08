"""The token-to-clip contract for the current SD JPEG animation pack.

The daily aliases are generated in target order by
``prepare_how2sign_daily.py``.  The selected WLASL aliases are the 20 clips
listed in ``tools/signavatars_pipeline/selected_words.json``.  Keeping the
backend vocabulary derived from the same two sources prevents it from
advertising the old procedural vocabulary to the SD-only firmware.
"""

from __future__ import annotations

from .generated_daily_animation_tokens import DAILY_ANIMATION_TOKENS


ANIMATION_PACK_ID = "sd-jpeg-en-v1"

SELECTED_WLASL_ALIASES = (
    ("ABOUT", "ABOUT"),
    ("AFTER", "AFTER"),
    ("AGAIN", "AGAIN"),
    ("AGREE", "AGREE"),
    ("AIRPLANE", "AIRPLANE"),
    ("ALL", "ALL"),
    ("ALLOW", "ALLOW"),
    ("ALMOST", "ALMOST"),
    ("ALONE", "ALONE"),
    ("ALREADY", "ALREADY"),
    ("ALWAYS", "ALWAYS"),
    ("AMAZING", "AMAZING"),
    ("ANGRY", "ANGRY"),
    ("ANIMAL", "ANIMAL"),
    ("ANOTHER", "ANOTHER"),
    ("ANSWER", "ANSWER"),
    ("APARTMENT", "APT"),
    ("APPLE", "APPLE"),
    ("APPOINTMENT", "APPT"),
    ("ARRIVE", "ARRIVE"),
)

DAILY_ALIASES = tuple(
    (token, f"D{index:03d}")
    for index, token in enumerate(DAILY_ANIMATION_TOKENS, start=1)
)

ANIMATION_ALIASES = SELECTED_WLASL_ALIASES + DAILY_ALIASES
ANIMATION_TOKENS = tuple(token for token, _clip in ANIMATION_ALIASES)

if len(ANIMATION_TOKENS) != len(set(ANIMATION_TOKENS)):
    raise RuntimeError("duplicate token in the SD animation pack contract")
