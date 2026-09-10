"""The generated token-to-clip contract for the real-signer pitch pack."""

from __future__ import annotations

from .generated_real_animation_aliases import REAL_ANIMATION_ALIASES


ANIMATION_PACK_ID = "sd-jpeg-en-real-pitch-v1"
ANIMATION_ALIASES = REAL_ANIMATION_ALIASES
ANIMATION_TOKENS = tuple(token for token, _clip in ANIMATION_ALIASES)

if len(ANIMATION_TOKENS) != len(set(ANIMATION_TOKENS)):
    raise RuntimeError("duplicate token in the SD animation pack contract")
