"""Pack loose AURA JPEG clip frames into indexed CLIP.AUR containers.

The container is intentionally small and device-oriented:

    <16-byte header><8-byte index per frame><4-byte aligned JPEG payloads>

All integer fields are little-endian. The firmware validates the complete
index before it publishes a frame to LVGL.
"""

from __future__ import annotations

import argparse
import csv
import hashlib
import os
import shutil
import struct
import tempfile
import io
import re
import warnings
from fractions import Fraction
from pathlib import Path

from PIL import Image
from PIL.JpegImagePlugin import get_sampling
from pipeline_common import reject_output_overlap


WIDTH = 320
HEIGHT = 220
MAX_FRAMES = 999
MAX_JPEG_BYTES = 16 * 1024
FIRMWARE_MAX_JPEG_BYTES = 64 * 1024
MAX_CONTAINER_BYTES = 2 * 1024 * 1024
MAGIC = b"AURA"
VERSION = 1
CODEC_BASELINE_JPEG = 1
HEADER = struct.Struct("<4sBBHHHHH")
INDEX_ENTRY = struct.Struct("<II")


def parse_args() -> argparse.Namespace:
    script_dir = Path(__file__).resolve().parent
    firmware_root = script_dir.parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--input",
        type=Path,
        default=firmware_root / "output" / "signavatars_sd_pack",
        help="Loose JPEG pack containing ASL/<clip>/Fxxx.JPG files.",
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=None,
        help="Output pack. Defaults to <input>-aur when omitted.",
    )
    parser.add_argument(
        "--fps",
        default=None,
        help="Retime existing frames only; does not resample or improve smoothness.",
    )
    parser.add_argument(
        "--max-jpeg-bytes",
        type=int,
        default=MAX_JPEG_BYTES,
        help="Maximum compressed frame size for the initial device profile.",
    )
    parser.add_argument("--only", nargs="*", default=None)
    parser.add_argument("--clean", action="store_true")
    parser.add_argument("--allow-retime", action="store_true",
                        help="Allow --fps to change speed/duration without adding frames.")
    return parser.parse_args()


def parse_rate(value: str) -> tuple[int, int]:
    try:
        rate = Fraction(value)
    except (ValueError, ZeroDivisionError) as error:
        raise ValueError(f"Invalid FPS value: {value!r}") from error
    if not Fraction(1, 2) <= rate <= 50 or rate.numerator > 0xFFFF or rate.denominator > 0xFFFF:
        raise ValueError(f"FPS must fit uint16 numerator/denominator: {value!r}")
    return rate.numerator, rate.denominator


def parse_manifest(path: Path) -> dict[str, str]:
    fields: dict[str, str] = {}
    lines = path.read_text(encoding="ascii").splitlines()
    if not lines or lines[0] != "AURA-JPG-1":
        raise ValueError(f"Invalid manifest magic: {path}")
    for line in lines[1:]:
        if " " in line:
            key, value = line.split(" ", 1)
            if key in fields or not value:
                raise ValueError(f"Duplicate/empty manifest field: {path}")
            fields[key] = value
        elif line:
            raise ValueError(f"Malformed manifest line: {path}")
    if not {"WORD", "CLIP", "SIZE", "FRAMES", "FRAME_MS"} <= fields.keys():
        raise ValueError(f"Incomplete manifest: {path}")
    if not re.fullmatch(r"[A-Z0-9]{1,8}", fields["CLIP"]) or fields["CLIP"] != path.parent.name:
        raise ValueError(f"Invalid clip name: {path}")
    if not re.fullmatch(r"[A-Z0-9_]{1,23}", fields["WORD"]):
        raise ValueError(f"Invalid word: {path}")
    if not 1 <= int(fields["FRAMES"]) <= MAX_FRAMES:
        raise ValueError(f"Invalid frame count: {path}")
    manifest_rate(fields, None)
    if fields.get("SIZE") != f"{WIDTH} {HEIGHT}":
        raise ValueError(f"Wrong geometry in {path}")
    return fields


def manifest_rate(fields: dict[str, str], override: str | None) -> tuple[int, int]:
    frame_ms = int(fields.get("FRAME_MS", "0"))
    if not 20 <= frame_ms <= 2000:
        raise ValueError("Manifest needs FRAME_MS or FPS_NUM/FPS_DEN")
    if "FPS_NUM" in fields or "FPS_DEN" in fields:
        num, den = int(fields.get("FPS_NUM", "0")), int(fields.get("FPS_DEN", "0"))
        if not 1 <= num <= 65535 or not 1 <= den <= 65535:
            raise ValueError("FPS fields must be uint16 and positive")
        rate = parse_rate(f"{num}/{den}")
        if round(1000 * den / num) != frame_ms:
            raise ValueError("FRAME_MS disagrees with FPS")
    else:
        rate = parse_rate(f"1000/{frame_ms}")
    return parse_rate(override) if override is not None else rate


def align4(value: int) -> int:
    return (value + 3) & ~3


def validate_frame(path: Path, max_jpeg_bytes: int) -> bytes:
    data = path.read_bytes()
    validate_jpeg(data, str(path), max_jpeg_bytes)
    return data


def validate_jpeg(data: bytes, path: str, max_jpeg_bytes: int = FIRMWARE_MAX_JPEG_BYTES) -> None:
    if not 1 <= max_jpeg_bytes <= FIRMWARE_MAX_JPEG_BYTES:
        raise ValueError("JPEG limit must be 1..65536 bytes")
    if not data.startswith(b"\xff\xd8") or not data.endswith(b"\xff\xd9"):
        raise ValueError(f"Invalid baseline JPEG markers: {path}")
    if not 1 <= len(data) <= max_jpeg_bytes:
        raise ValueError(f"JPEG size outside limit ({len(data)}): {path}")
    # Require SOF0, not merely Pillow's absence of a progressive flag.
    position = 2
    baseline = False
    while position < len(data):
        if data[position] != 0xFF:
            raise ValueError(f"Invalid JPEG segment: {path}")
        while position < len(data) and data[position] == 0xFF:
            position += 1
        if position + 3 > len(data):
            raise ValueError(f"Truncated JPEG segment: {path}")
        marker = data[position]
        position += 1
        if marker == 0xDA:
            break
        length = int.from_bytes(data[position:position + 2], "big")
        if length < 2 or position + length > len(data):
            raise ValueError(f"Invalid JPEG segment length: {path}")
        if marker in {0xC0, 0xC1, 0xC2, 0xC3, 0xC5, 0xC6, 0xC7, 0xC9, 0xCA, 0xCB, 0xCD, 0xCE, 0xCF}:
            if marker != 0xC0:
                raise ValueError(f"Non-baseline JPEG: {path}")
            baseline = True
        position += length
    if not baseline:
        raise ValueError(f"Missing baseline JPEG header: {path}")
    with Image.open(io.BytesIO(data)) as image:
        if image.size != (WIDTH, HEIGHT) or image.mode != "RGB":
            raise ValueError(f"Wrong JPEG geometry/mode: {path}")
        if image.info.get("progressive") or image.info.get("progression"):
            raise ValueError(f"Progressive JPEG is unsupported: {path}")
        if image.format != "JPEG" or get_sampling(image) != 2 or image.bits != 8:
            raise ValueError(f"Expected baseline 4:2:0 JPEG: {path}")
        image.load()


def frame_paths(clip_dir: Path) -> list[Path]:
    frames = sorted(clip_dir.glob("F*.JPG"))
    expected = [clip_dir / f"F{index:03d}.JPG" for index in range(len(frames))]
    if frames != expected:
        raise ValueError(f"Non-contiguous frame numbering in {clip_dir}")
    if not 1 <= len(frames) <= MAX_FRAMES:
        raise ValueError(f"Invalid frame count in {clip_dir}: {len(frames)}")
    return frames


def build_container(frames: list[bytes], fps_num: int, fps_den: int) -> bytes:
    if not 1 <= len(frames) <= MAX_FRAMES or not 1 <= fps_num <= 65535 or not 1 <= fps_den <= 65535:
        raise ValueError("Invalid container count/rate")
    parse_rate(f"{fps_num}/{fps_den}")
    for frame in frames:
        validate_jpeg(frame, "container frame")
    header = HEADER.pack(
        MAGIC,
        VERSION,
        CODEC_BASELINE_JPEG,
        WIDTH,
        HEIGHT,
        len(frames),
        fps_num,
        fps_den,
    )
    payload_offset = align4(HEADER.size + INDEX_ENTRY.size * len(frames))
    index = bytearray()
    payload = bytearray()
    offset = payload_offset
    for data in frames:
        index += INDEX_ENTRY.pack(offset, len(data))
        payload += data
        offset = align4(offset + len(data))
        payload += b"\0" * (offset - (payload_offset + len(payload)))
    result = bytearray(header)
    result += index
    result += b"\0" * (payload_offset - len(result))
    result += payload
    if len(result) != offset:
        raise AssertionError(f"Container size mismatch: {len(result)} != {offset}")
    if len(result) > MAX_CONTAINER_BYTES:
        raise ValueError("Container exceeds 2 MiB")
    return bytes(result)


def verify_container(data: bytes, frames: list[bytes], fps_num: int, fps_den: int) -> None:
    from verify_jpeg_pack import parse_container
    actual_frames, rate = parse_container(data)
    if actual_frames != frames or rate != Fraction(fps_num, fps_den):
        raise ValueError("Container verification failed")


def write_atomic(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent, prefix=".AUR-", delete=False) as stream:
        temporary = Path(stream.name)
        stream.write(data)
        stream.flush()
        os.fsync(stream.fileno())
    os.replace(temporary, path)


def write_packed_manifest(
    path: Path,
    fields: dict[str, str],
    clip: str,
    frame_count: int,
    fps_num: int,
    fps_den: int,
) -> None:
    frame_ms = round(1000 * fps_den / fps_num)
    lines = [
        "AURA-JPG-1",
        f"WORD {fields.get('WORD', clip)}",
        f"CLIP {clip}",
    ]
    if fields.get("SOURCE"):
        lines.append(f"SOURCE {fields['SOURCE']}")
    lines.extend(
        (
            f"SIZE {WIDTH} {HEIGHT}",
            f"FRAMES {frame_count}",
            f"FRAME_MS {frame_ms}",
            f"FPS_NUM {fps_num}",
            f"FPS_DEN {fps_den}",
            "",
        )
    )
    path.write_text("\n".join(lines), encoding="ascii", newline="\n")


def main() -> None:
    args = parse_args()
    input_root = args.input.resolve()
    if not (input_root / "ASL").is_dir():
        raise FileNotFoundError(input_root / "ASL")
    output_root = (
        args.output.resolve()
        if args.output is not None
        else input_root.with_name(f"{input_root.name}-aur")
    )
    reject_output_overlap(output_root, input_root)
    if not 1 <= args.max_jpeg_bytes <= FIRMWARE_MAX_JPEG_BYTES:
        raise ValueError("JPEG limit must be 1..65536 bytes")
    if args.clean and output_root.exists():
        shutil.rmtree(output_root)
    output_root.mkdir(parents=True, exist_ok=True)
    output_asl = output_root / "ASL"
    output_asl.mkdir(parents=True, exist_ok=True)
    wanted = {item.upper() for item in args.only} if args.only else None

    rows: list[dict[str, object]] = []
    total_bytes = 0
    total_frames = 0
    for input_clip in sorted(path for path in (input_root / "ASL").iterdir() if path.is_dir()):
        if wanted is not None and input_clip.name.upper() not in wanted:
            continue
        manifest_path = input_clip / "CLIP.TXT"
        if not manifest_path.is_file():
            raise FileNotFoundError(manifest_path)
        fields = parse_manifest(manifest_path)
        if (input_clip / "CLIP.AUR").exists():
            raise ValueError(f"Input contains a container; select a loose-only pack: {input_clip}")
        frames = [validate_frame(path, args.max_jpeg_bytes) for path in frame_paths(input_clip)]
        if len(frames) != int(fields["FRAMES"]):
            raise ValueError(f"Manifest frame count mismatch: {input_clip}")
        fps_num, fps_den = manifest_rate(fields, args.fps)
        if Fraction(fps_num, fps_den) != Fraction(*manifest_rate(fields, None)):
            if not args.allow_retime:
                raise ValueError("Rate change requires --allow-retime; rerender for smoother motion")
            warnings.warn("Retiming only: changes speed/duration, not motion smoothness")
        container = build_container(frames, fps_num, fps_den)
        verify_container(container, frames, fps_num, fps_den)
        output_clip = output_asl / input_clip.name
        if list(output_clip.glob("F*.JPG")):
            raise ValueError(f"Output contains loose frames; use a fresh output: {output_clip}")
        output_clip.mkdir(parents=True, exist_ok=True)
        write_atomic(output_clip / "CLIP.AUR", container)
        # Keep the text manifest during migration and for human inspection.
        write_packed_manifest(
            output_clip / "CLIP.TXT",
            fields,
            input_clip.name,
            len(frames),
            fps_num,
            fps_den,
        )
        digest = hashlib.sha256(container).hexdigest()
        total_bytes += len(container)
        total_frames += len(frames)
        rows.append(
            {
                "gloss": fields.get("WORD", input_clip.name),
                "clip": input_clip.name,
                "video_id": fields.get("SOURCE", "").split(":", 1)[-1],
                "frames": len(frames),
                "fps_num": fps_num,
                "fps_den": fps_den,
                "container_bytes": len(container),
                "sha256": digest,
            }
        )
        print(
            f"PACKED {input_clip.name:<8} {len(frames):3d} frames "
            f"{fps_num}/{fps_den} FPS {len(container):8d} B {digest[:12]}",
            flush=True,
        )

    if not rows:
        raise ValueError("No clips selected")
    with (output_root / "INDEX.CSV").open("w", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)
    (output_root / "README.TXT").write_text(
        "AURA CLIP.AUR container pack\n"
        "Each clip has one indexed baseline JPEG container.\n"
        "All timing is stored as rational FPS in the container header.\n",
        encoding="ascii",
        newline="\n",
    )
    print(
        f"VERIFIED {len(rows)} clips, {total_frames} frames, "
        f"{total_bytes / (1024 * 1024):.2f} MiB -> {output_root}",
        flush=True,
    )


if __name__ == "__main__":
    main()
