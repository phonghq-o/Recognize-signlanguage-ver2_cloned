"""Render a compact, ESP32-ready ASL JPEG pack from SignAvatars motions.

The output uses FAT 8.3-safe folders and baseline 320x220 JPEG frames:

    ASL/ABOUT/CLIP.TXT
    ASL/ABOUT/F000.JPG
    ...

The generated files are derivative research assets. Keep the WLASL and
SignAvatars licence/terms with any demonstration that uses them.
"""

from __future__ import annotations

import argparse
import csv
import json
import math
import pickle
import shutil
import sys
import types
from dataclasses import dataclass
from fractions import Fraction
from pathlib import Path
from typing import Any

from PIL import Image, ImageDraw, ImageFilter, ImageFont

from pipeline_common import (
    load_cpu_pickle,
    reject_output_overlap,
    resample_smplx_pose,
)
from pack_clips import validate_frame


WIDTH = 320
HEIGHT = 220
SOURCE_FPS = 25
DEFAULT_PLAYBACK_FPS = 20
JPEG_QUALITY = 88
MAX_JPEG_BYTES = 16 * 1024
FACE_MOTION_SCALE = 0.35


@dataclass(frozen=True)
class WordSpec:
    gloss: str
    clip: str
    video_id: str
    label: str | None = None
    source_fps: float | None = None
    source_duration_seconds: float | None = None
    timing_basis: str | None = None


def parse_args() -> argparse.Namespace:
    script_dir = Path(__file__).resolve().parent
    firmware_root = script_dir.parents[1]
    workspace = firmware_root.parent
    signavatars = workspace / "SignAvatars"

    parser = argparse.ArgumentParser()
    parser.add_argument("--signavatars-root", type=Path, default=signavatars)
    parser.add_argument(
        "--annotations",
        type=Path,
        default=signavatars
        / "datasets"
        / "word2motion"
        / "annotations"
        / "wlasl_pkls_cropFalse_defult_shape",
    )
    parser.add_argument(
        "--selection", type=Path, default=script_dir / "selected_words.json"
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=firmware_root / "output" / "signavatars_sd_pack",
    )
    parser.add_argument(
        "--device",
        choices=("auto", "cuda", "cpu"),
        default="auto",
        help="CUDA is much faster; auto uses it when available.",
    )
    parser.add_argument(
        "--source-label",
        default="WLASL",
        help="Dataset label written to manifests and INDEX.CSV.",
    )
    parser.add_argument(
        "--playback-fps",
        type=int,
        choices=(10, 20, 24, 25),
        default=DEFAULT_PLAYBACK_FPS,
        help="Output motion rate. 20 FPS is the initial device qualification target.",
    )
    parser.add_argument(
        "--only",
        nargs="*",
        default=None,
        help="Optional gloss or clip IDs to render, useful for a quick preview.",
    )
    parser.add_argument(
        "--clean",
        action="store_true",
        help="Replace the output directory before rendering.",
    )
    return parser.parse_args()


def read_selection(path: Path, only: list[str] | None) -> list[WordSpec]:
    data = json.loads(path.read_text(encoding="utf-8"))
    timing_by_clip: dict[str, tuple[float, str]] = {}
    source_index = path.parent / "SOURCE_INDEX.csv"
    if source_index.is_file():
        with source_index.open("r", encoding="utf-8", newline="") as stream:
            for row in csv.DictReader(stream):
                try:
                    duration = float(row["end_seconds"]) - float(row["start_seconds"])
                except (KeyError, TypeError, ValueError):
                    continue
                if math.isfinite(duration) and duration > 0:
                    timing_by_clip[row.get("clip", "")] = (
                        duration,
                        "alignment_duration_from_SOURCE_INDEX",
                    )
    for item in data:
        if item.get("source_duration_seconds") is None:
            timing = timing_by_clip.get(str(item.get("clip", "")))
            if timing is not None:
                item["source_duration_seconds"], item["timing_basis"] = timing
    words = [WordSpec(**item) for item in data]
    if only:
        wanted = {item.upper() for item in only}
        words = [w for w in words if w.gloss in wanted or w.clip in wanted]
    if not words:
        raise ValueError("No selected words matched --only")
    for word in words:
        for value in (word.source_fps, word.source_duration_seconds):
            if value is not None and (not math.isfinite(value) or value <= 0):
                raise ValueError(f"Invalid source timing: {word.clip}")
        if not word.clip or len(word.clip) > 8 or not word.clip.isalnum():
            raise ValueError(f"Clip ID must be FAT 8.3-safe: {word.clip!r}")
        if len(word.gloss) >= 24:
            raise ValueError(f"Manifest word must be at most 23 characters: {word.gloss!r}")
    return words


def import_smplx(signavatars_root: Path) -> Any:
    """Import the repository's pinned SMPL-X implementation.

    The upstream fork has a stale, unused ``from config import cfg`` import.
    Supplying a tiny compatibility module avoids modifying the research repo.
    """

    package_root = signavatars_root / "common" / "utils" / "smplx"
    sys.path.insert(0, str(package_root))
    if "config" not in sys.modules:
        compat = types.ModuleType("config")
        compat.cfg = types.SimpleNamespace()
        sys.modules["config"] = compat
    import smplx  # type: ignore

    return smplx


def make_model(signavatars_root: Path, device: torch.device) -> tuple[Any, np.ndarray]:
    smplx = import_smplx(signavatars_root)
    model_root = signavatars_root / "common" / "utils" / "human_model_files"
    model_file = model_root / "smplx" / "SMPLX_NEUTRAL.npz"
    if not model_file.exists():
        raise FileNotFoundError(
            f"Missing official SMPL-X neutral model: {model_file}"
        )
    model = smplx.create(
        str(model_root),
        model_type="smplx",
        gender="neutral",
        ext="npz",
        use_pca=False,
        use_face_contour=True,
        num_betas=10,
        num_expression_coeffs=10,
        create_global_orient=False,
        create_body_pose=False,
        create_left_hand_pose=False,
        create_right_hand_pose=False,
        create_jaw_pose=False,
        create_leye_pose=False,
        create_reye_pose=False,
        create_betas=False,
        create_expression=False,
        create_transl=False,
    ).to(device)
    model.eval()
    return model, np.asarray(model.faces, dtype=np.int32)


def load_skin_vertex_ids(signavatars_root: Path, model: Any) -> np.ndarray:
    model_dir = signavatars_root / "common" / "utils" / "human_model_files" / "smplx"
    with (model_dir / "MANO_SMPLX_vertex_ids.pkl").open("rb") as stream:
        mano = pickle.load(stream, encoding="latin1")
    face_ids = np.load(model_dir / "SMPL-X__FLAME_vertex_ids.npy")
    hand_ids = np.concatenate((mano["left_hand"], mano["right_hand"]))

    # Include the neck/head cap using neutral-template geometry. This avoids a
    # teal seam around the face while preserving a clear hand-vs-shirt contrast.
    template = model.v_template.detach().cpu().numpy()
    head_ids = np.flatnonzero(template[:, 1] < -0.68)
    return np.unique(np.concatenate((hand_ids, face_ids, head_ids))).astype(np.int32)


def motion_to_meshes(model: Any, payload: dict[str, Any], device: torch.device) -> tuple[np.ndarray, np.ndarray]:
    pose = torch.as_tensor(payload["smplx"], dtype=torch.float32, device=device)
    if pose.ndim != 2 or pose.shape[1] != 182:
        raise ValueError(f"Expected smplx [T,182], got {tuple(pose.shape)}")
    zero_eye = torch.zeros((pose.shape[0], 3), dtype=torch.float32, device=device)
    with torch.inference_mode():
        output = model(
            betas=pose[:, 159:169],
            body_pose=pose[:, 3:66],
            global_orient=pose[:, 0:3],
            right_hand_pose=pose[:, 111:156],
            left_hand_pose=pose[:, 66:111],
            # WLASL fitting sometimes exaggerates mouth opening. Preserve a
            # restrained non-manual cue without the uncanny wide-mouth result.
            jaw_pose=pose[:, 156:159] * FACE_MOTION_SCALE,
            leye_pose=zero_eye,
            reye_pose=zero_eye,
            expression=pose[:, 169:179] * FACE_MOTION_SCALE,
        )
    vertices = output.vertices.detach().cpu().numpy()
    joints = output.joints.detach().cpu().numpy()

    # SMPL-X uses camera-oriented Y-down here. Rotate 180 degrees around X so
    # the avatar is upright in pyrender's Y-up world.
    vertices[..., 1:] *= -1.0
    joints[..., 1:] *= -1.0
    return vertices, joints


def vertex_colours(vertex_count: int, skin_ids: np.ndarray) -> np.ndarray:
    colours = np.empty((vertex_count, 4), dtype=np.uint8)
    colours[:] = (37, 93, 116, 255)       # calm AURA teal clothing
    colours[skin_ids] = (238, 178, 142, 255)
    return colours


def make_background(gloss: str) -> Image.Image:
    y = np.linspace(0.0, 1.0, HEIGHT, dtype=np.float32)[:, None, None]
    top = np.array([7, 14, 27], dtype=np.float32)[None, None, :]
    bottom = np.array([18, 42, 55], dtype=np.float32)[None, None, :]
    rgb = np.repeat(top * (1.0 - y) + bottom * y, WIDTH, axis=1).astype(np.uint8)
    base = Image.fromarray(rgb, "RGB")

    halo = Image.new("RGBA", (WIDTH, HEIGHT), (0, 0, 0, 0))
    draw = ImageDraw.Draw(halo)
    draw.ellipse((68, 10, 252, 194), fill=(62, 205, 194, 48))
    halo = halo.filter(ImageFilter.GaussianBlur(30))
    base = Image.alpha_composite(base.convert("RGBA"), halo)

    draw = ImageDraw.Draw(base)
    try:
        font_size = 12 if len(gloss) <= 16 else 10 if len(gloss) <= 25 else 9
        font = ImageFont.truetype("arialbd.ttf", font_size)
        small = ImageFont.truetype("arial.ttf", 9)
    except OSError:
        font = ImageFont.load_default()
        small = font
    bounds = draw.textbbox((0, 0), gloss, font=font)
    pill_width = min(WIDTH - 57, max(101, bounds[2] - bounds[0] + 18))
    draw.rounded_rectangle((10, 9, 10 + pill_width, 31), radius=10, fill=(8, 18, 30, 205), outline=(65, 214, 198, 150))
    draw.text((18, 14), gloss, font=font, fill=(240, 249, 248, 255))
    draw.text((WIDTH - 38, 14), "ASL", font=small, fill=(113, 230, 216, 255))
    return base


class AvatarRenderer:
    def __init__(self, faces: np.ndarray, skin_ids: np.ndarray) -> None:
        self.faces = faces
        self.skin_ids = skin_ids
        self.renderer = pyrender.OffscreenRenderer(WIDTH, HEIGHT)
        eye_material = pyrender.MetallicRoughnessMaterial(
            metallicFactor=0.0,
            roughnessFactor=0.65,
            baseColorFactor=(0.015, 0.045, 0.055, 1.0),
        )
        eye_sphere = trimesh.creation.icosphere(subdivisions=2, radius=0.0045)
        self.eye_mesh = pyrender.Mesh.from_trimesh(
            eye_sphere, material=eye_material, smooth=True
        )

    def close(self) -> None:
        self.renderer.delete()

    def render(self, vertices: np.ndarray, joints: np.ndarray, gloss: str) -> Image.Image:
        colours = vertex_colours(vertices.shape[0], self.skin_ids)
        tri = trimesh.Trimesh(
            vertices=vertices,
            faces=self.faces,
            vertex_colors=colours,
            process=False,
        )
        mesh = pyrender.Mesh.from_trimesh(tri, smooth=True)
        scene = pyrender.Scene(
            bg_color=(0, 0, 0, 0),
            ambient_light=(0.58, 0.62, 0.67),
        )
        scene.add(mesh, name="avatar")

        # The source model is textureless. Two restrained eye points make it
        # read as a deliberate friendly avatar instead of a blank mannequin.
        for eye_joint in (23, 24):
            eye_pose = np.eye(4)
            eye_pose[:3, 3] = joints[eye_joint]
            eye_pose[2, 3] += 0.036
            scene.add(self.eye_mesh, pose=eye_pose)

        # Fixed framing across every clip: upper body, face and both hands.
        camera = pyrender.OrthographicCamera(xmag=0.83, ymag=0.57, znear=0.05, zfar=10.0)
        camera_pose = np.eye(4)
        camera_pose[1, 3] = 0.64
        camera_pose[2, 3] = 3.0
        scene.add(camera, pose=camera_pose)

        key = pyrender.DirectionalLight(color=np.ones(3), intensity=2.25)
        fill = pyrender.DirectionalLight(color=np.array([0.55, 0.9, 1.0]), intensity=1.15)
        key_pose = np.eye(4)
        key_pose[:3, 3] = (1.2, 1.8, 2.5)
        fill_pose = np.eye(4)
        fill_pose[:3, 3] = (-1.5, 0.6, 2.0)
        scene.add(key, pose=key_pose)
        scene.add(fill, pose=fill_pose)

        rgba, depth = self.renderer.render(scene, flags=pyrender.RenderFlags.RGBA)
        avatar = Image.fromarray(rgba, "RGBA")

        # A small soft shadow makes the single-colour mannequin read clearly on
        # the AMOLED without spending bytes on a detailed environment.
        mask = Image.fromarray(np.where(depth > 0, 150, 0).astype(np.uint8), "L")
        shadow = Image.new("RGBA", (WIDTH, HEIGHT), (0, 0, 0, 0))
        shadow.putalpha(mask.filter(ImageFilter.GaussianBlur(5)))
        shadow = Image.eval(shadow, lambda px: px)  # force an owned buffer

        frame = make_background(gloss)
        shifted = Image.new("RGBA", (WIDTH, HEIGHT), (0, 0, 0, 0))
        shifted.alpha_composite(shadow, (3, 4))
        frame = Image.alpha_composite(frame, shifted)
        frame = Image.alpha_composite(frame, avatar)
        return frame.convert("RGB")


def write_manifest(
    path: Path,
    word: WordSpec,
    frame_count: int,
    source_label: str,
    playback_fps: int,
) -> None:
    frame_ms = round(1000 / playback_fps)
    text = "\n".join(
        (
            "AURA-JPG-1",
            f"WORD {word.gloss}",
            f"CLIP {word.clip}",
            f"SOURCE {source_label}:{word.video_id}",
            f"SIZE {WIDTH} {HEIGHT}",
            f"FRAMES {frame_count}",
            f"FRAME_MS {frame_ms}",
            f"FPS_NUM {playback_fps}",
            "FPS_DEN 1",
            "",
        )
    )
    path.write_text(text, encoding="ascii", newline="\n")


def save_baseline_jpeg(frame: Image.Image, path: Path) -> int:
    frame.save(
        path,
        format="JPEG",
        quality=JPEG_QUALITY,
        optimize=True,
        progressive=False,
        # 4:2:0 keeps the luminance edges that define fingers while reducing
        # SD traffic and the ESP32's chroma IDCT workload substantially.
        subsampling=2,
    )
    size = path.stat().st_size
    if size > MAX_JPEG_BYTES:
        raise ValueError(f"{path.name} is {size} bytes; JPEG profile limit is {MAX_JPEG_BYTES} bytes")
    with Image.open(path) as check:
        if check.size != (WIDTH, HEIGHT) or check.mode != "RGB":
            raise ValueError(f"Bad JPEG output: {path}")
    validate_frame(path, MAX_JPEG_BYTES)
    return size


def prepare_clip_directory(clip_dir: Path) -> None:
    if (clip_dir / "CLIP.AUR").exists():
        raise ValueError(f"Refusing to rerender container clip {clip_dir}; use a fresh output directory")
    clip_dir.mkdir(parents=True, exist_ok=True)
    (clip_dir / "CLIP.TXT").unlink(missing_ok=True)
    for stale in clip_dir.glob("F*.JPG"):
        stale.unlink()


def make_contact_sheet(rows: list[tuple[WordSpec, Path]], output: Path) -> None:
    thumb_w, thumb_h = WIDTH, HEIGHT
    columns = 4
    count = len(rows)
    sheet = Image.new("RGB", (columns * thumb_w, math.ceil(count / columns) * thumb_h), (5, 10, 18))
    for index, (_, image_path) in enumerate(rows):
        with Image.open(image_path) as frame:
            sheet.paste(frame.convert("RGB"), ((index % columns) * thumb_w, (index // columns) * thumb_h))
    sheet.save(output, quality=91, optimize=True, progressive=False)


def main() -> None:
    args = parse_args()
    reject_output_overlap(args.output, args.annotations, args.selection, args.signavatars_root)
    global np, pyrender, torch, trimesh
    import numpy as np
    import pyrender
    import torch
    import trimesh
    playback_rate = Fraction(args.playback_fps, 1)
    frame_ms = round(1000 / float(playback_rate))
    words = read_selection(args.selection, args.only)
    device_name = "cuda" if args.device == "auto" and torch.cuda.is_available() else args.device
    if device_name == "auto":
        device_name = "cpu"
    if device_name == "cuda" and not torch.cuda.is_available():
        raise RuntimeError("--device cuda requested, but CUDA is unavailable")
    device = torch.device(device_name)

    if args.clean and args.output.exists():
        shutil.rmtree(args.output)
    asl_root = args.output / "ASL"
    asl_root.mkdir(parents=True, exist_ok=True)

    print(f"Loading SMPL-X on {device} ...", flush=True)
    model, faces = make_model(args.signavatars_root, device)
    skin_ids = load_skin_vertex_ids(args.signavatars_root, model)
    renderer = AvatarRenderer(faces, skin_ids)
    index_rows: list[dict[str, object]] = []
    previews: list[tuple[WordSpec, Path]] = []
    total_bytes = 0

    try:
        for word_index, word in enumerate(words, start=1):
            annotation = args.annotations / f"{word.video_id}.pkl"
            if not annotation.exists():
                raise FileNotFoundError(annotation)
            payload = load_cpu_pickle(annotation)
            if not isinstance(payload, dict):
                raise TypeError(f"Unexpected annotation payload: {annotation}")
            source_pose = np.asarray(payload["smplx"], dtype=np.float32)
            source_fps = word.source_fps if word.source_fps is not None else SOURCE_FPS
            source_duration = word.source_duration_seconds
            if source_duration is None:
                source_duration = source_pose.shape[0] / source_fps
            pose_mean = model.pose_mean.detach().cpu().numpy().reshape(-1)
            if pose_mean.size < 165:
                raise ValueError(f"Unexpected SMPL-X pose mean shape: {pose_mean.shape}")
            hand_pose_mean = np.concatenate((pose_mean[75:120], pose_mean[120:165]))
            sampled_pose = resample_smplx_pose(
                source_pose,
                args.playback_fps,
                source_duration,
                hand_pose_mean,
            )
            vertices, joints = motion_to_meshes(
                model,
                {"smplx": sampled_pose},
                device,
            )
            if len(vertices) > 999:
                raise ValueError(
                    f"{word.gloss} produces {len(vertices)} frames; maximum is 999"
                )
            clip_dir = asl_root / word.clip
            prepare_clip_directory(clip_dir)

            sizes: list[int] = []
            for frame_index in range(len(vertices)):
                label = word.label or word.gloss.replace("_", " ")
                frame = renderer.render(vertices[frame_index], joints[frame_index], label)
                frame_path = clip_dir / f"F{frame_index:03d}.JPG"
                sizes.append(save_baseline_jpeg(frame, frame_path))
            write_manifest(
                clip_dir / "CLIP.TXT",
                word,
                len(vertices),
                args.source_label,
                args.playback_fps,
            )
            preview = clip_dir / f"F{len(vertices) // 2:03d}.JPG"
            previews.append((word, preview))
            byte_count = sum(sizes)
            total_bytes += byte_count
            index_rows.append(
                {
                    "gloss": word.gloss,
                    "clip": word.clip,
                    "video_id": word.video_id,
                    "label": word.label or word.gloss.replace("_", " "),
                    "source_dataset": args.source_label,
                    "source_frames": source_pose.shape[0],
                    "source_fps": round(source_fps, 3),
                    "frames": len(vertices),
                    "frame_ms": frame_ms,
                    "fps_num": playback_rate.numerator,
                    "fps_den": playback_rate.denominator,
                    "bytes": byte_count,
                    "max_frame_bytes": max(sizes),
                }
            )
            print(
                f"[{word_index:02d}/{len(words):02d}] {word.gloss:<11} "
                f"{len(vertices):2d} frames, {byte_count / 1024:6.1f} KiB",
                flush=True,
            )
    finally:
        renderer.close()

    with (args.output / "INDEX.CSV").open("w", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=list(index_rows[0]))
        writer.writeheader()
        writer.writerows(index_rows)
    (args.output / "README.TXT").write_text(
        f"AURA SignAvatars/{args.source_label} research demo pack\n"
        "Copy the ASL directory to the microSD card root.\n"
        f"Frames are baseline 4:2:0 RGB JPEG, 320x220, {args.playback_fps} FPS.\n"
        "Research/demo use only; retain the upstream dataset terms.\n",
        encoding="ascii",
        newline="\n",
    )
    make_contact_sheet(previews, args.output / "PREVIEW.JPG")
    print(
        f"Done: {len(words)} words, {sum(int(row['frames']) for row in index_rows)} frames, "
        f"{total_bytes / (1024 * 1024):.2f} MiB -> {args.output}",
        flush=True,
    )


if __name__ == "__main__":
    main()
