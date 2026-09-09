"""Validate an AURA SD JPEG animation pack before device upload."""

from __future__ import annotations

import argparse
import csv
import hashlib
from fractions import Fraction
from pathlib import Path
import struct

from pack_clips import parse_manifest, manifest_rate, parse_rate, validate_jpeg, MAX_CONTAINER_BYTES


WIDTH = 320
HEIGHT = 220
MAX_JPEG_BYTES = 64 * 1024
AURA_HEADER = struct.Struct("<4sBBHHHHH")
AURA_INDEX_ENTRY = struct.Struct("<II")


def parse_args() -> argparse.Namespace:
    script_dir = Path(__file__).resolve().parent
    firmware_root = script_dir.parents[1]
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--pack",
        type=Path,
        default=firmware_root / "output" / "signavatars_sd_pack",
    )
    parser.add_argument("--expected-words", type=int, default=20)
    parser.add_argument("--source-label", default="WLASL")
    parser.add_argument(
        "--expected-fps",
        default=None,
        help="Optional rational rate such as 20, 24, or 24/1.",
    )
    return parser.parse_args()


def read_manifest(path: Path) -> dict[str, str]:
    return parse_manifest(path)


def align4(value: int) -> int:
    return (value + 3) & ~3


def read_container(path: Path) -> tuple[list[bytes], Fraction]:
    return parse_container(path.read_bytes(), str(path))


def parse_container(data: bytes, path: str = "container") -> tuple[list[bytes], Fraction]:
    if len(data) > MAX_CONTAINER_BYTES:
        raise ValueError(f"Container exceeds 2 MiB: {path}")
    if len(data) < AURA_HEADER.size:
        raise ValueError(f"Container is too short: {path}")
    magic, version, codec, width, height, count, fps_num, fps_den = (
        AURA_HEADER.unpack_from(data)
    )
    if (
        magic != b"AURA"
        or version != 1
        or codec != 1
        or width != WIDTH
        or height != HEIGHT
        or not 1 <= count <= 999
        or fps_num == 0
        or fps_den == 0
    ):
        raise ValueError(f"Invalid AURA header: {path}")
    expected_offset = align4(AURA_HEADER.size + count * AURA_INDEX_ENTRY.size)
    parse_rate(f"{fps_num}/{fps_den}")
    if expected_offset > len(data):
        raise ValueError(f"Truncated AURA index: {path}")
    frames: list[bytes] = []
    for index in range(count):
        offset, length = AURA_INDEX_ENTRY.unpack_from(
            data, AURA_HEADER.size + index * AURA_INDEX_ENTRY.size
        )
        if offset != expected_offset or length == 0 or length > MAX_JPEG_BYTES:
            raise ValueError(f"Invalid AURA index at frame {index}: {path}")
        if offset + length > len(data):
            raise ValueError(f"AURA frame exceeds file at frame {index}: {path}")
        frames.append(data[offset : offset + length])
        expected_offset = align4(offset + length)
        if expected_offset > len(data) or any(data[offset + length:expected_offset]):
            raise ValueError(f"Invalid AURA padding: {path}")
    if expected_offset != len(data):
        raise ValueError(f"AURA trailing data: {path}")
    return frames, Fraction(fps_num, fps_den)


def main() -> None:
    args = parse_args()
    expected_rate = Fraction(*parse_rate(args.expected_fps)) if args.expected_fps else None
    index_path = args.pack / "INDEX.CSV"
    with index_path.open("r", encoding="utf-8", newline="") as stream:
        rows = list(csv.DictReader(stream))
    if len(rows) != args.expected_words:
        raise ValueError(
            f"Expected {args.expected_words} words, found {len(rows)} in {index_path}"
        )

    asl_root = args.pack / "ASL"
    indexed_clips = {row["clip"] for row in rows}
    actual_clips = {
        path.name
        for path in asl_root.iterdir()
        if path.is_dir()
    }
    if actual_clips != indexed_clips:
        missing = sorted(indexed_clips - actual_clips)
        stale = sorted(actual_clips - indexed_clips)
        raise ValueError(f"Pack/index directory mismatch: missing={missing}, stale={stale}")

    seen_words: set[str] = set()
    seen_clips: set[str] = set()
    seen_sources: set[str] = set()
    seen_digests: set[str] = set()
    total_frames = 0
    total_bytes = 0
    largest_frame = 0

    for row in rows:
        word = row["gloss"]
        clip = row["clip"]
        source = row["video_id"]
        if word in seen_words or clip in seen_clips or source in seen_sources:
            raise ValueError(f"Duplicate word, clip, or source: {row}")
        seen_words.add(word)
        seen_clips.add(clip)
        seen_sources.add(source)

        clip_dir = args.pack / "ASL" / clip
        manifest = read_manifest(clip_dir / "CLIP.TXT")
        expected_frames = int(row["frames"])
        if not 1 <= expected_frames <= 999:
            raise ValueError("Index frame count must be 1..999")
        container_path = clip_dir / "CLIP.AUR"
        if container_path.is_file():
            if list(clip_dir.glob("F*.JPG")):
                raise ValueError(f"Conflicting loose/container formats: {clip_dir}")
            frame_data, container_rate = read_container(container_path)
            data = container_path.read_bytes()
            if int(row.get("container_bytes", "0")) != len(data) or row.get("sha256") != hashlib.sha256(data).hexdigest():
                raise ValueError(f"Container size/hash mismatch: {clip_dir}")
            actual_labels = [f"{container_path}/F{index:03d}" for index in range(len(frame_data))]
        else:
            expected = [clip_dir / f"F{index:03d}.JPG" for index in range(expected_frames)]
            actual = sorted(clip_dir.glob("F*.JPG"))
            if actual != expected:
                raise ValueError(f"Non-contiguous or stale frames in {clip_dir}")
            frame_data = [path.read_bytes() for path in actual]
            actual_labels = [str(path) for path in actual]
            container_rate = None
        actual_rate = Fraction(*manifest_rate(manifest, None))
        if "fps_num" in row or "fps_den" in row:
            row_rate = Fraction(*manifest_rate({"FRAME_MS": manifest["FRAME_MS"],
                "FPS_NUM": row.get("fps_num", "0"), "FPS_DEN": row.get("fps_den", "0")}, None))
            if row_rate != actual_rate:
                raise ValueError(f"Index rate mismatch: {clip_dir}")
        elif container_rate is not None:
            raise ValueError("Container index requires fps_num/fps_den")
        if row.get("frame_ms") and int(row["frame_ms"]) != int(manifest["FRAME_MS"]):
            raise ValueError("Index frame_ms mismatch")
        if (
            manifest.get("WORD") != word
            or manifest.get("CLIP") != clip
            or manifest.get("SOURCE") != f"{args.source_label}:{source}"
            or manifest.get("SIZE") != f"{WIDTH} {HEIGHT}"
            or int(manifest.get("FRAMES", "0")) != expected_frames
            or len(frame_data) != expected_frames
            or (container_rate is not None and container_rate != actual_rate)
            or (expected_rate is not None and actual_rate != expected_rate)
        ):
            raise ValueError(f"Manifest/index mismatch: {clip_dir / 'CLIP.TXT'}")

        clip_hash = hashlib.sha256()
        for data, label in zip(frame_data, actual_labels):
            validate_jpeg(data, label)
            clip_hash.update(data)
            total_bytes += len(data)
            largest_frame = max(largest_frame, len(data))
        digest = clip_hash.hexdigest()
        if digest in seen_digests:
            raise ValueError(f"Duplicate rendered animation content: {word}")
        seen_digests.add(digest)
        total_frames += expected_frames
        print(
            f"PASS {word:<23} {expected_frames:3d} frames  "
            f"{args.source_label}:{source}"
        )

    print(
        f"VERIFIED {len(rows)} unique words, {total_frames} frames, "
        f"{total_bytes / (1024 * 1024):.2f} MiB, largest frame {largest_frame} bytes"
    )


if __name__ == "__main__":
    main()
