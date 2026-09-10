"""Convert complete WLASL word videos into the existing AURA JPEG container.

The source video is never temporally trimmed: frame zero through the final
decodable frame are sampled.  The only spatial transform is a centered crop
to the display aspect ratio followed by a 320 x 220 resize.

WLASL assets are research/demo-only.  Videos and generated packs must remain
gitignored and must not be redistributed or used commercially.
"""

from __future__ import annotations

import argparse
import csv
import hashlib
import io
import json
import math
import shutil
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from PIL import Image

from pack_clips import build_container, validate_jpeg
from pipeline_common import reject_output_overlap, sample_frame_indexes


WIDTH = 320
HEIGHT = 220
PLAYBACK_FPS = 20
JPEG_QUALITY = 80
MAX_JPEG_BYTES = 16 * 1024


@dataclass(frozen=True)
class WordSpec:
    token: str
    source_gloss: str
    clip: str
    video_id: str


def parse_args() -> argparse.Namespace:
    script_dir = Path(__file__).resolve().parent
    repo_root = script_dir.parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--selection",
        type=Path,
        default=script_dir / "selected_real_video_words.json",
    )
    parser.add_argument(
        "--metadata",
        type=Path,
        default=repo_root / "data" / "wlasl_source" / "start_kit" / "WLASL_v0.3.json",
    )
    parser.add_argument(
        "--videos",
        type=Path,
        default=repo_root / "data" / "wlasl_videos",
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=repo_root / "output" / "wlasl_real_signer_poc",
    )
    parser.add_argument(
        "--firmware-include",
        type=Path,
        help="Write a generated token-to-clip C include after a successful pack build.",
    )
    parser.add_argument(
        "--backend-module",
        type=Path,
        help="Write the matching generated Python alias module.",
    )
    parser.add_argument("--download-missing", action="store_true")
    parser.add_argument("--clean", action="store_true")
    return parser.parse_args()


def load_selection(path: Path) -> list[WordSpec]:
    payload = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(payload, list) or not payload:
        raise ValueError("Selection must be a non-empty JSON list")
    words: list[WordSpec] = []
    seen_glosses: set[str] = set()
    seen_clips: set[str] = set()
    for item in payload:
        if not isinstance(item, dict):
            raise ValueError("Every selection entry must be an object")
        token = str(item.get("token", item.get("gloss", "")))
        source_gloss = str(item.get("source_gloss", token.replace("_", " ")))
        clip = str(item.get("clip", ""))
        video_id = str(item.get("video_id", ""))
        if not token or token != token.upper() or not token.replace("_", "").isalnum():
            raise ValueError(f"Invalid uppercase token: {token!r}")
        if (
            not source_gloss
            or source_gloss != source_gloss.upper()
            or not source_gloss.replace(" ", "").replace("-", "").isalnum()
        ):
            raise ValueError(f"Invalid WLASL source gloss: {source_gloss!r}")
        if not 1 <= len(clip) <= 8 or clip != clip.upper() or not clip.isalnum():
            raise ValueError(f"Invalid FAT 8.3 clip ID: {clip!r}")
        if not video_id or not video_id.replace("-", "").replace("_", "").isalnum():
            raise ValueError(f"Invalid WLASL video ID: {video_id!r}")
        if token in seen_glosses or clip in seen_clips:
            raise ValueError(f"Duplicate token or clip: {token}/{clip}")
        seen_glosses.add(token)
        seen_clips.add(clip)
        words.append(WordSpec(token, source_gloss, clip, video_id))
    return words


def load_instances(path: Path) -> dict[tuple[str, str], dict[str, Any]]:
    entries = json.loads(path.read_text(encoding="utf-8"))
    result: dict[tuple[str, str], dict[str, Any]] = {}
    for entry in entries:
        gloss = str(entry.get("gloss", "")).upper()
        for instance in entry.get("instances", []):
            result[(gloss, str(instance.get("video_id", "")))] = instance
    return result


def validate_source(path: Path) -> None:
    import cv2

    capture = cv2.VideoCapture(str(path))
    try:
        count = int(capture.get(cv2.CAP_PROP_FRAME_COUNT))
        fps = float(capture.get(cv2.CAP_PROP_FPS))
        ok, frame = capture.read()
    finally:
        capture.release()
    if not ok or frame is None or count <= 0 or not math.isfinite(fps) or fps <= 0:
        raise ValueError(f"Video is not decodable: {path}")


def download_source(target: Path, instance: dict[str, Any]) -> None:
    import yt_dlp

    url = str(instance.get("url", ""))
    if not url or url.lower().endswith(".swf"):
        raise ValueError(f"WLASL source is not downloadable: {url!r}")
    target.parent.mkdir(parents=True, exist_ok=True)
    temporary = target.with_name(target.stem + ".download.mp4")
    temporary.unlink(missing_ok=True)
    options = {
        "outtmpl": str(temporary),
        "format": "best[ext=mp4]/best",
        "quiet": True,
        "noplaylist": True,
        "retries": 3,
        "overwrites": True,
        "http_headers": {"User-Agent": "Mozilla/5.0"},
    }
    try:
        with yt_dlp.YoutubeDL(options) as client:
            client.download([url])
        validate_source(temporary)
        temporary.replace(target)
    except Exception:
        temporary.unlink(missing_ok=True)
        raise


def full_video_frame_indexes(frame_count: int, source_fps: float) -> list[int]:
    # Video timestamps run from zero to (N-1)/fps.  Passing that span keeps the
    # first and last frames without inventing a trailing source-frame period.
    duration = max(1.0 / source_fps, (frame_count - 1) / source_fps)
    return sample_frame_indexes(
        frame_count,
        source_fps,
        PLAYBACK_FPS,
        source_duration_seconds=duration,
    )


def center_crop_resize(frame: Any) -> Any:
    import cv2

    height, width = frame.shape[:2]
    if width * HEIGHT > height * WIDTH:
        crop_width = max(1, height * WIDTH // HEIGHT)
        left = (width - crop_width) // 2
        frame = frame[:, left : left + crop_width]
    elif width * HEIGHT < height * WIDTH:
        crop_height = max(1, width * HEIGHT // WIDTH)
        top = (height - crop_height) // 2
        frame = frame[top : top + crop_height, :]
    return cv2.resize(frame, (WIDTH, HEIGHT), interpolation=cv2.INTER_AREA)


def encode_frame(frame: Any) -> bytes:
    import cv2

    rgb = cv2.cvtColor(frame, cv2.COLOR_BGR2RGB)
    stream = io.BytesIO()
    Image.fromarray(rgb).save(
        stream,
        format="JPEG",
        quality=JPEG_QUALITY,
        optimize=True,
        progressive=False,
        subsampling=2,
    )
    data = stream.getvalue()
    validate_jpeg(data, "generated WLASL frame", MAX_JPEG_BYTES)
    return data


def render_complete_video(path: Path) -> tuple[list[bytes], float, int]:
    import cv2

    capture = cv2.VideoCapture(str(path))
    source_fps = float(capture.get(cv2.CAP_PROP_FPS))
    source_count = int(capture.get(cv2.CAP_PROP_FRAME_COUNT))
    if source_count <= 0 or not math.isfinite(source_fps) or source_fps <= 0:
        capture.release()
        raise ValueError(f"Invalid source timing: {path}")
    wanted = full_video_frame_indexes(source_count, source_fps)
    wanted_set = set(wanted)
    decoded: dict[int, Any] = {}
    try:
        for index in range(source_count):
            ok, frame = capture.read()
            if not ok:
                raise ValueError(f"Decode stopped at frame {index}/{source_count}: {path}")
            if index in wanted_set:
                decoded[index] = frame
    finally:
        capture.release()
    if any(index not in decoded for index in wanted):
        raise ValueError(f"Could not decode every sampled frame: {path}")
    frames = [encode_frame(center_crop_resize(decoded[index])) for index in wanted]
    return frames, source_fps, source_count


def write_text(path: Path, text: str) -> None:
    path.write_text(text, encoding="ascii", newline="\n")


def render_firmware_aliases(words: list[WordSpec]) -> str:
    lines = [
        "/* Generated by prepare_wlasl_real_video.py; WLASL research/demo assets. */"
    ]
    lines.extend(
        f'    {{"{word.token.lower()}", "{word.clip}"}},' for word in words
    )
    return "\n".join(lines) + "\n"


def render_backend_aliases(words: list[WordSpec]) -> str:
    lines = [
        '"""Generated real-signer pitch animation vocabulary."""',
        "",
        "# Generated by tools/signavatars_pipeline/prepare_wlasl_real_video.py.",
        "# WLASL assets are restricted to research/computational use.",
        "REAL_ANIMATION_ALIASES = (",
    ]
    lines.extend(f'    ("{word.token}", "{word.clip}"),' for word in words)
    lines.extend((")", ""))
    return "\n".join(lines)


def write_generated_contract(
    words: list[WordSpec], firmware_include: Path, backend_module: Path
) -> None:
    firmware_include.parent.mkdir(parents=True, exist_ok=True)
    backend_module.parent.mkdir(parents=True, exist_ok=True)
    write_text(firmware_include, render_firmware_aliases(words))
    write_text(backend_module, render_backend_aliases(words))


def main() -> None:
    args = parse_args()
    if (args.firmware_include is None) != (args.backend_module is None):
        raise ValueError(
            "--firmware-include and --backend-module must be provided together"
        )
    selection = args.selection.resolve()
    metadata = args.metadata.resolve()
    videos = args.videos.resolve()
    output = args.output.resolve()
    reject_output_overlap(output, selection, metadata, videos)
    words = load_selection(selection)
    instances = load_instances(metadata)
    if output.exists() and not args.clean:
        raise FileExistsError(f"Output exists; pass --clean to replace it: {output}")
    staging = output.with_name(output.name + ".staging")
    if staging.exists():
        if not args.clean:
            raise FileExistsError(f"Staging output exists: {staging}")
        shutil.rmtree(staging)
    asl_root = staging / "ASL"
    asl_root.mkdir(parents=True)

    rows: list[dict[str, object]] = []
    total_frames = 0
    total_bytes = 0
    try:
        for number, word in enumerate(words, 1):
            instance = instances.get((word.source_gloss, word.video_id))
            if instance is None:
                raise ValueError(
                    f"WLASL metadata has no {word.source_gloss}/{word.video_id}"
                )
            source = videos / f"{word.token.lower()}__{word.video_id}.mp4"
            if not source.is_file():
                if not args.download_missing:
                    raise FileNotFoundError(
                        f"Missing {source}; rerun with --download-missing"
                    )
                print(f"[{number:02d}/{len(words):02d}] download {word.token}")
                download_source(source, instance)
            validate_source(source)
            frames, source_fps, source_count = render_complete_video(source)
            container = build_container(frames, PLAYBACK_FPS, 1)
            clip_dir = asl_root / word.clip
            clip_dir.mkdir()
            container_path = clip_dir / "CLIP.AUR"
            container_path.write_bytes(container)
            write_text(
                clip_dir / "CLIP.TXT",
                "\n".join(
                    (
                        "AURA-JPG-1",
                        f"WORD {word.token}",
                        f"CLIP {word.clip}",
                        f"SOURCE WLASL:{word.video_id}",
                        f"SIZE {WIDTH} {HEIGHT}",
                        f"FRAMES {len(frames)}",
                        f"FRAME_MS {1000 // PLAYBACK_FPS}",
                        f"FPS_NUM {PLAYBACK_FPS}",
                        "FPS_DEN 1",
                        "",
                    )
                ),
            )
            digest = hashlib.sha256(container).hexdigest()
            rows.append(
                {
                    "gloss": word.token,
                    "source_gloss": word.source_gloss,
                    "clip": word.clip,
                    "video_id": word.video_id,
                    "frames": len(frames),
                    "fps_num": PLAYBACK_FPS,
                    "fps_den": 1,
                    "container_bytes": len(container),
                    "sha256": digest,
                    "source_frames": source_count,
                    "source_fps": f"{source_fps:.6f}",
                    "temporal_trim": "none",
                }
            )
            total_frames += len(frames)
            total_bytes += len(container)
            print(
                f"[{number:02d}/{len(words):02d}] {word.token:<12} "
                f"{source_count:3d} source -> {len(frames):3d} JPEG frames, "
                f"{len(container) / 1024:6.1f} KiB"
            )

        with (staging / "INDEX.CSV").open("w", encoding="utf-8", newline="") as stream:
            writer = csv.DictWriter(stream, fieldnames=list(rows[0]))
            writer.writeheader()
            writer.writerows(rows)
        write_text(
            staging / "README.TXT",
            "AURA real-signer proof of concept\n"
            "Source: WLASL (research/demo use only; no redistribution/commercial use)\n"
            "Transform: complete source video, no temporal trim; centered spatial crop; "
            "320x220 baseline JPEG 4:2:0 at 20 fps\n",
        )
        if output.exists():
            shutil.rmtree(output)
        staging.replace(output)
    except Exception:
        print(f"Incomplete staging output retained for diagnosis: {staging}")
        raise
    if args.firmware_include is not None:
        write_generated_contract(
            words, args.firmware_include.resolve(), args.backend_module.resolve()
        )
        print(f"Firmware aliases: {args.firmware_include.resolve()}")
        print(f"Backend aliases: {args.backend_module.resolve()}")
    print(
        f"READY {len(rows)} clips, {total_frames} frames, "
        f"{total_bytes / (1024 * 1024):.2f} MiB -> {output}"
    )


if __name__ == "__main__":
    main()
