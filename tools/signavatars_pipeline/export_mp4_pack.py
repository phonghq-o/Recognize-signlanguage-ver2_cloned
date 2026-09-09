#!/usr/bin/env python3
"""Export the ESP JPEG sign pack as desktop-friendly MP4 previews."""

from __future__ import annotations

import argparse
import csv
import html
import json
import math
from pathlib import Path

from pack_clips import frame_paths, parse_manifest, manifest_rate, validate_jpeg
from verify_jpeg_pack import read_container
from pipeline_common import reject_output_overlap
from fractions import Fraction


REPO_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_PACK = REPO_ROOT / "output" / "signavatars_sd_pack"
DEFAULT_OUTPUT = REPO_ROOT / "output" / "signavatars_mp4_pack"
DEFAULT_WLASL_METADATA = (
    REPO_ROOT.parent
    / "SignAvatars"
    / "datasets"
    / "word2motion"
    / "WLASL_v0.3.json"
)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pack", type=Path, default=DEFAULT_PACK)
    parser.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument("--metadata", type=Path, default=DEFAULT_WLASL_METADATA)
    parser.add_argument(
        "--fps",
        type=float,
        default=None,
        help="Override preview FPS; otherwise read fps_num/fps_den or FRAME_MS from INDEX.CSV.",
    )
    parser.add_argument(
        "--gap-ms",
        type=int,
        default=700,
        help="Final-frame hold between clips in the combined reel",
    )
    return parser.parse_args()


def load_source_metadata(path: Path) -> dict[str, dict[str, object]]:
    if not path.is_file():
        return {}
    documents = json.loads(path.read_text(encoding="utf-8"))
    result: dict[str, dict[str, object]] = {}
    for document in documents:
        gloss = str(document.get("gloss", "")).upper()
        for instance in document.get("instances", []):
            video_id = str(instance.get("video_id", ""))
            result[video_id] = {"gloss": gloss, **instance}
    return result


def read_frames(folder: Path, expected_count: int) -> list[object]:
    if not 1 <= expected_count <= 999:
        raise ValueError("Expected frame count must be 1..999")
    container = folder / "CLIP.AUR"
    if container.exists():
        if list(folder.glob("F*.JPG")):
            raise ValueError(f"Conflicting loose/container formats: {folder}")
        data, _ = read_container(container)
    else:
        data = [path.read_bytes() for path in frame_paths(folder)]
    if len(data) != expected_count:
        raise ValueError(f"Frame count mismatch: {folder}")
    import cv2
    import numpy as np
    frames = []
    for blob in data:
        validate_jpeg(blob, str(folder))
        frame = cv2.imdecode(np.frombuffer(blob, dtype=np.uint8), cv2.IMREAD_COLOR)
        if frame is None:
            raise ValueError(f"Could not decode {folder}")
        if frame.shape[:2] != (220, 320):
            raise ValueError(f"Unexpected frame shape {frame.shape} in {folder}")
        frames.append(frame)
    return frames


def open_writer(path: Path, fps: float) -> cv2.VideoWriter:
    import cv2
    if not math.isfinite(fps) or fps <= 0:
        raise ValueError("MP4 FPS must be finite and positive")
    writer = cv2.VideoWriter(
        str(path), cv2.VideoWriter_fourcc(*"mp4v"), fps, (320, 220)
    )
    if not writer.isOpened():
        raise RuntimeError(f"Could not create MP4 writer for {path}")
    return writer


def row_fps(row: dict[str, str], override: float | None) -> float:
    if override is not None:
        rate = override
    elif "fps_num" in row or "fps_den" in row:
        num, den = int(row.get("fps_num") or "0"), int(row.get("fps_den") or "0")
        if num <= 0 or den <= 0:
            raise ValueError("Invalid index FPS")
        rate = num / den
    elif row.get("frame_ms"):
        ms = int(row["frame_ms"])
        if ms <= 0:
            raise ValueError("Invalid index frame_ms")
        rate = 1000.0 / ms
    else:
        raise ValueError("Index lacks timing")
    if not math.isfinite(rate) or rate <= 0:
        raise ValueError("MP4 FPS must be finite and positive")
    return rate


def validate_rates(rows: list[dict[str, str]], override: float | None) -> float:
    if not rows:
        raise ValueError("Empty animation index")
    rates = {row_fps(row, None) for row in rows}
    if len(rates) != 1:
        raise ValueError("Mixed clip rates require resampling; export separate packs")
    rate = rates.pop()
    if override is not None and row_fps({}, override) != rate:
        raise ValueError("FPS override would retime motion; rerender at the desired rate")
    return rate


def export() -> None:
    args = parse_args()
    reject_output_overlap(args.output, args.pack, args.metadata)
    index_path = args.pack / "INDEX.CSV"
    if not index_path.is_file():
        raise SystemExit(f"Missing animation index: {index_path}")

    args.output.mkdir(parents=True, exist_ok=True)
    with index_path.open(newline="", encoding="utf-8") as handle:
        rows = list(csv.DictReader(handle))
    source_by_video = load_source_metadata(args.metadata)

    fps = validate_rates(rows, args.fps)
    if args.gap_ms < 0:
        raise ValueError("Gap must be nonnegative")
    for row in rows:
        folder = args.pack / "ASL" / row["clip"]
        if (folder / "CLIP.AUR").exists():
            blobs, rate = read_container(folder / "CLIP.AUR")
            if len(blobs) != int(row["frames"]) or float(rate) != row_fps(row, None):
                raise ValueError(f"Container/index mismatch: {folder}")
        else:
            fields = parse_manifest(folder / "CLIP.TXT")
            if int(fields["FRAMES"]) != int(row["frames"]) or float(Fraction(*manifest_rate(fields, None))) != row_fps(row, None):
                raise ValueError(f"Manifest/index mismatch: {folder}")
    combined_path = args.output / f"ALL_{len(rows)}_SIGNS.mp4"
    combined = open_writer(combined_path, fps)
    gap_frames = max(0, round(args.gap_ms * fps / 1000.0))
    comparison_rows: list[dict[str, str]] = []

    try:
        for row in rows:
            gloss = row["gloss"].upper()
            clip = row["clip"].upper()
            video_id = row["video_id"]
            frame_count = int(row["frames"])
            clip_fps = row_fps(row, args.fps)
            frames = read_frames(args.pack / "ASL" / clip, frame_count)

            output_name = f"{gloss}.mp4"
            output_path = args.output / output_name
            writer = open_writer(output_path, clip_fps)
            try:
                for frame in frames:
                    writer.write(frame)
                    combined.write(frame)
            finally:
                writer.release()

            for _ in range(gap_frames):
                combined.write(frames[-1])

            source = source_by_video.get(video_id, {})
            comparison_rows.append(
                {
                    "gloss": gloss,
                    "video_id": video_id,
                    "render_mp4": output_name,
                    "source": str(source.get("source", "")),
                    "source_url": str(source.get("url", "")),
                    "source_fps": str(source.get("fps", "")),
                    "source_frame_start": str(source.get("frame_start", "")),
                    "source_frame_end": str(source.get("frame_end", "")),
                }
            )
            print(f"WROTE {output_name:<20} {frame_count:>2} frames")
    finally:
        combined.release()

    csv_path = args.output / "SOURCE_URLS.csv"
    with csv_path.open("w", newline="", encoding="utf-8") as handle:
        writer = csv.DictWriter(handle, fieldnames=list(comparison_rows[0]))
        writer.writeheader()
        writer.writerows(comparison_rows)

    cards = []
    for row in comparison_rows:
        source_link = (
            f'<a href="{html.escape(row["source_url"], quote=True)}" '
            f'target="_blank" rel="noreferrer">Open original source</a>'
            if row["source_url"]
            else "Original source URL unavailable"
        )
        cards.append(
            "<article>"
            f"<h2>{html.escape(row['gloss'])}</h2>"
            f'<video controls loop muted playsinline preload="metadata" '
            f'src="{html.escape(row["render_mp4"], quote=True)}"></video>'
            f"<p>WLASL video {html.escape(row['video_id'])} · "
            f"{html.escape(row['source'] or 'unknown source')}</p>"
            f"<p>{source_link}</p>"
            "</article>"
        )

    page = """<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>AURA ASL render comparison</title>
  <style>
    :root { color-scheme: dark; font-family: Inter, Segoe UI, sans-serif; }
    body { margin: 0; padding: 28px; background: #07131c; color: #f4fbff; }
    header { max-width: 900px; margin: 0 auto 28px; }
    h1 { margin-bottom: 8px; }
    header p, article p { color: #a8bfcc; }
    main { display: grid; grid-template-columns: repeat(auto-fit, minmax(320px, 1fr)); gap: 18px; }
    article { background: #0d202c; border: 1px solid #1e4457; border-radius: 16px; padding: 14px; }
    h2 { margin: 0 0 10px; font-size: 18px; }
    video { display: block; width: 100%; border-radius: 10px; background: #001018; }
    a { color: #62e4e4; }
  </style>
</head>
<body>
  <header>
     <h1>AURA · __COUNT__ ASL motion renders</h1>
    <p>Play the local avatar render, then open its original WLASL source for comparison. Source links may begin at a longer host video; use the frame range in SOURCE_URLS.csv when needed.</p>
  </header>
  <main>
""" + "\n".join(cards) + """
  </main>
</body>
</html>
"""
    (args.output / "WATCH_AND_COMPARE.html").write_text(
        page.replace("__COUNT__", str(len(rows))), encoding="utf-8"
    )

    print(f"WROTE {combined_path.name} ({len(rows)} clips)")
    print(f"WROTE {csv_path.name}")
    print("WROTE WATCH_AND_COMPARE.html")


if __name__ == "__main__":
    export()
