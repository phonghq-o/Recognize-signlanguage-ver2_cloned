"""Inspect one SignAvatars annotation without dumping large tensor contents."""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

import torch

from pipeline_common import load_cpu_pickle


def describe(value: object) -> str:
    shape = getattr(value, "shape", None)
    dtype = getattr(value, "dtype", None)
    if shape is not None:
        return f"{type(value).__name__} shape={tuple(shape)} dtype={dtype}"
    if isinstance(value, dict):
        return f"dict keys={list(value)[:20]}"
    if isinstance(value, (list, tuple)):
        return f"{type(value).__name__} len={len(value)}"
    return f"{type(value).__name__} value={value!r}"


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("path", type=Path)
    args = parser.parse_args()

    print(f"opening={args.path}", flush=True)
    payload = load_cpu_pickle(args.path)

    print(f"file={args.path}", flush=True)
    print(describe(payload), flush=True)
    if isinstance(payload, dict):
        for key, value in payload.items():
            print(f"{key}: {describe(value)}")


if __name__ == "__main__":
    main()
