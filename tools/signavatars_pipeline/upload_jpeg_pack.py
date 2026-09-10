"""Resume-capable serial uploader for an AURA ASL JPEG SD pack."""

from __future__ import annotations

import argparse
import base64
import re
import sys
import time
from dataclasses import dataclass
from pathlib import Path

from pack_clips import parse_manifest, manifest_rate, validate_jpeg
from verify_jpeg_pack import read_container
from fractions import Fraction


ANSI_RE = re.compile(rb"\x1b\[[0-9;]*[A-Za-z]")


@dataclass(frozen=True)
class UploadFile:
    clip: str
    path: Path

    @property
    def leaf(self) -> str:
        return self.path.name.upper()


def fnv1a(data: bytes) -> int:
    value = 2166136261
    for byte in data:
        value ^= byte
        value = (value * 16777619) & 0xFFFFFFFF
    return value


def parse_args() -> argparse.Namespace:
    script_dir = Path(__file__).resolve().parent
    firmware_root = script_dir.parents[1]
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", default="COM9")
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument(
        "--pack",
        type=Path,
        default=firmware_root / "output" / "signavatars_sd_pack",
    )
    parser.add_argument(
        "--no-resume",
        action="store_true",
        help="Upload every file without asking the ESP32 to hash existing files.",
    )
    parser.add_argument(
        "--only",
        nargs="*",
        help="Upload only these clip folder names (for example ABOUT APPLE).",
    )
    parser.add_argument(
        "--test-word",
        default=None,
        help="Queue this word with the normal animation path after upload.",
    )
    parser.add_argument(
        "--playback-timeout",
        type=float,
        default=20.0,
        help="Seconds to wait for device-side JPEG playback verification.",
    )
    parser.add_argument(
        "--transport-retries",
        type=int,
        default=12,
        help="Reconnect and resume this many times after a serial timeout.",
    )
    parser.add_argument(
        "--ack-timeout",
        type=float,
        default=0.75,
        help=(
            "Seconds to wait for each cumulative ACK. If an ACK line is "
            "corrupted by concurrent device logs, continue streaming; the "
            "final size/hash verification remains authoritative."
        ),
    )
    return parser.parse_args()


def collect_files(pack: Path, only: list[str] | None) -> list[UploadFile]:
    asl_root = pack / "ASL"
    if not asl_root.is_dir():
        raise FileNotFoundError(f"Missing ASL directory: {asl_root}")
    wanted = {item.upper() for item in only} if only else None
    result: list[UploadFile] = []
    for clip_dir in sorted(path for path in asl_root.iterdir() if path.is_dir()):
        clip = clip_dir.name.upper()
        if not re.fullmatch(r"[A-Z0-9]{1,8}", clip):
            raise ValueError(f"Invalid clip ID: {clip}")
        if wanted is not None and clip not in wanted:
            continue
        manifest = clip_dir / "CLIP.TXT"
        container = clip_dir / "CLIP.AUR"
        if container.is_file():
            if list(clip_dir.glob("F*.JPG")):
                raise ValueError(f"Conflicting loose/container formats: {clip_dir}; choose a fresh packed output")
            frames, rate = read_container(container)
            for data in frames:
                validate_jpeg(data, str(container))
            if manifest.exists():
                fields = parse_manifest(manifest)
                if int(fields["FRAMES"]) != len(frames) or Fraction(*manifest_rate(fields, None)) != rate:
                    raise ValueError(f"Stale manifest: {manifest}")
            # A container is self-describing. Upload it before the optional
            # text manifest. Firmware installs the complete file with a
            # recoverable backup; FAT replacement is not power-loss atomic.
            result.append(UploadFile(clip, container))
            if manifest.is_file():
                result.append(UploadFile(clip, manifest))
        else:
            raise ValueError(
                f"Loose upload is unsafe for {clip}: device CLIP.AUR absence cannot be checked. "
                "Use pack_clips.py and upload containers, or copy loose files manually "
                "after removing the device's old CLIP.AUR."
            )
    if not result:
        raise ValueError("No clip files selected")
    return result


class DeviceConsole:
    def __init__(self, port: str, baud: int) -> None:
        import serial
        self.serial = serial.Serial(
            port=port,
            baudrate=baud,
            timeout=0.25,
            write_timeout=5.0,
            dsrdtr=False,
            rtscts=False,
        )
        # Native USB serial may reset on open. Keep both control lines inactive
        # and give app_main/SD initialization time to finish.
        self.serial.dtr = False
        self.serial.rts = False
        time.sleep(2.0)
        self.serial.reset_input_buffer()

    def close(self) -> None:
        self.serial.close()

    def send_line(self, text: str) -> None:
        self.serial.write(text.encode("ascii") + b"\n")
        self.serial.flush()

    def wait_line(self, markers: tuple[bytes, ...], timeout: float) -> bytes:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            raw = self.serial.readline()
            if not raw:
                continue
            clean = ANSI_RE.sub(b"", raw).strip()
            if clean:
                decoded = clean.decode("utf-8", errors="replace")
                if any(marker in clean for marker in markers):
                    return clean
                if "ERROR" in decoded or "failed" in decoded.lower():
                    print(f"  device: {decoded}", flush=True)
        expected = ", ".join(marker.decode("ascii") for marker in markers)
        raise TimeoutError(f"Timed out waiting for device response: {expected}")

    def wait_ack(self, expected: int, timeout: float) -> bool:
        """Wait for a cumulative ACK, tolerating a log-corrupted ACK line.

        USB delivery is ordered and ``flush`` has already handed the complete
        Base64 line to the driver.  A missing textual ACK must not leave the
        ESP and host waiting on each other until the device's 5-second idle
        timeout.  The device still validates total bytes and FNV before it
        atomically installs the file.
        """
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            raw = self.serial.readline()
            if not raw:
                continue
            clean = ANSI_RE.sub(b"", raw).strip()
            if b"ERROR " in clean:
                raise RuntimeError(clean.decode("utf-8", errors="replace"))
            match = re.search(rb"ACK\s+(\d+)", clean)
            if match is not None and int(match.group(1)) >= expected:
                return True
        return False

    def matches(self, item: UploadFile, data: bytes, hash_value: int) -> bool:
        self.send_line(
            f"sd check {item.clip} {item.leaf} {len(data)} {hash_value:08x}"
        )
        reply = self.wait_line((b"MATCH ", b"MISS "), timeout=8.0)
        return b"MATCH " in reply

    def upload(
        self,
        item: UploadFile,
        data: bytes,
        hash_value: int,
        ack_timeout: float,
    ) -> None:
        self.send_line(
            f"sd put {item.clip} {item.leaf} {len(data)} {hash_value:08x}"
        )
        ready = self.wait_line((b"READY ", b"ERROR "), timeout=10.0)
        if b"ERROR " in ready:
            raise RuntimeError(ready.decode("utf-8", errors="replace"))
        match = re.search(rb"READY\s+(\d+)\s+(\d+)", ready)
        if match is None or int(match.group(1)) != len(data):
            raise RuntimeError(f"Unexpected READY response: {ready!r}")
        chunk_size = int(match.group(2))
        sent = 0
        while sent < len(data):
            chunk = data[sent : sent + chunk_size]
            encoded = base64.b64encode(chunk)
            self.serial.write(encoded + b"\n")
            self.serial.flush()
            sent += len(chunk)
            self.wait_ack(sent, ack_timeout)
        stored = self.wait_line((b"STORED ", b"ERROR "), timeout=10.0)
        if b"ERROR " in stored:
            raise RuntimeError(stored.decode("utf-8", errors="replace"))

    def verify_playback(self, timeout: float) -> None:
        deadline = time.monotonic() + timeout
        saw_first_frame = False
        while time.monotonic() < deadline:
            raw = self.serial.readline()
            if not raw:
                continue
            clean = ANSI_RE.sub(b"", raw).strip()
            if not clean:
                continue
            if any(
                marker in clean
                for marker in (
                    b"animation queued",
                    b"Using SD JPEG sign",
                    b"JPEG playback buffers ready",
                    b"JPEG first frame",
                    b"JPEG clip",
                    b"Animation sequence complete",
                )
            ):
                print(
                    "  device: " + clean.decode("utf-8", errors="replace"),
                    flush=True,
                )
            if b"JPEG first frame" in clean:
                saw_first_frame = True
            if b"JPEG" in clean and (
                b"failed" in clean.lower() or b"unavailable" in clean.lower()
            ):
                raise RuntimeError(clean.decode("utf-8", errors="replace"))
            if b"Animation sequence complete" in clean:
                if not saw_first_frame:
                    raise RuntimeError(
                        "Animation completed without decoding a JPEG frame"
                    )
                return
        raise TimeoutError(
            f"Timed out after {timeout:.1f}s waiting for JPEG playback completion"
        )


def run_upload(args: argparse.Namespace) -> None:
    files = collect_files(args.pack, args.only)
    total_bytes = sum(item.path.stat().st_size for item in files)
    print(
        f"AURA SD upload: {len(files)} files, {total_bytes / (1024 * 1024):.2f} MiB "
        f"via {args.port} @ {args.baud}",
        flush=True,
    )

    console = DeviceConsole(args.port, args.baud)
    uploaded_files = 0
    uploaded_bytes = 0
    skipped_files = 0
    started = time.monotonic()
    try:
        for index, item in enumerate(files, start=1):
            data = item.path.read_bytes()
            hash_value = fnv1a(data)
            if not args.no_resume and console.matches(item, data, hash_value):
                skipped_files += 1
                action = "skip"
            else:
                console.upload(item, data, hash_value, args.ack_timeout)
                uploaded_files += 1
                uploaded_bytes += len(data)
                action = "sent"
            print(
                f"[{index:03d}/{len(files):03d}] {action:4s} "
                f"{item.clip}/{item.leaf} ({len(data)} B)",
                flush=True,
            )
        if args.test_word:
            console.send_line(f"animate {args.test_word}")
            print(f"Queued device test: {args.test_word}", flush=True)
            console.verify_playback(args.playback_timeout)
            print("Device JPEG playback verified", flush=True)
    finally:
        console.close()

    elapsed = time.monotonic() - started
    print(
        f"Complete: uploaded {uploaded_files} files / "
        f"{uploaded_bytes / (1024 * 1024):.2f} MiB, skipped {skipped_files}, "
        f"elapsed {elapsed:.1f}s",
        flush=True,
    )


def main() -> None:
    args = parse_args()
    import serial
    for attempt in range(args.transport_retries + 1):
        try:
            run_upload(args)
            return
        except (TimeoutError, serial.SerialException) as error:
            if attempt >= args.transport_retries:
                raise
            print(
                f"Transport interrupted ({error}); reconnecting and resuming "
                f"[{attempt + 1}/{args.transport_retries}] ...",
                file=sys.stderr,
                flush=True,
            )
            time.sleep(2.0)


if __name__ == "__main__":
    try:
        main()
    except Exception as error:
        print(f"ERROR: {error}", file=sys.stderr, flush=True)
        raise
