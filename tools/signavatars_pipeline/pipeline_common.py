"""Shared helpers for turning SignAvatars research motions into AURA assets."""

from __future__ import annotations

import io
import math
import pickle
from pathlib import Path

def reject_output_overlap(output: Path, *inputs: Path) -> None:
    output = output.resolve()
    for source in inputs:
        source = source.resolve()
        if output == source or output in source.parents or source in output.parents:
            raise ValueError(f"Output overlaps protected input: {output} / {source}")


def sample_frame_indexes(source_frame_count: int, source_fps: float = 25,
                         playback_fps: int = 20,
                         source_duration_seconds: float | None = None) -> list[int]:
    if source_frame_count <= 0 or not math.isfinite(source_fps) or source_fps <= 0:
        raise ValueError("Invalid source timing/count")
    if not math.isfinite(playback_fps) or not 0.5 <= playback_fps <= 50:
        raise ValueError("Invalid playback rate")
    duration = source_duration_seconds
    if duration is None:
        duration = source_frame_count / source_fps
    if not math.isfinite(duration) or duration <= 0:
        raise ValueError("Invalid source duration")
    count = max(1, math.ceil(duration * playback_fps - 1e-9))
    if count > 999:
        raise ValueError("Output exceeds 999 frames")
    rate = source_frame_count / duration
    indexes = [min(source_frame_count - 1, math.floor(i * rate / playback_fps))
               for i in range(count)]
    indexes[-1] = source_frame_count - 1
    return indexes


def _axis_angle_to_quaternion(axis_angle):
    import numpy as np

    angle = np.linalg.norm(axis_angle, axis=-1, keepdims=True)
    half = angle * 0.5
    safe_angle = np.where(angle > 1e-8, angle, 1.0)
    scale = np.where(
        angle > 1e-8,
        np.sin(half) / safe_angle,
        0.5 - (angle * angle) / 48.0,
    )
    xyz = axis_angle * scale
    return np.concatenate((np.cos(half), xyz), axis=-1)


def _quaternion_to_axis_angle(quaternion):
    import numpy as np

    quaternion = quaternion / np.maximum(
        np.linalg.norm(quaternion, axis=-1, keepdims=True), 1e-12
    )
    w = np.clip(quaternion[..., :1], -1.0, 1.0)
    xyz = quaternion[..., 1:]
    sin_half = np.linalg.norm(xyz, axis=-1, keepdims=True)
    angle = 2.0 * np.arctan2(sin_half, w)
    safe_sin_half = np.where(sin_half > 1e-8, sin_half, 1.0)
    scale = np.where(
        sin_half > 1e-8,
        angle / safe_sin_half,
        2.0 + (angle * angle) / 12.0,
    )
    return xyz * scale


def _slerp_axis_angle(first, second, amount):
    import numpy as np

    q0 = _axis_angle_to_quaternion(first)
    q1 = _axis_angle_to_quaternion(second)
    dot = np.sum(q0 * q1, axis=-1, keepdims=True)
    q1 = np.where(dot < 0.0, -q1, q1)
    dot = np.abs(dot)
    linear = dot > 0.9995
    theta = np.arccos(np.clip(dot, -1.0, 1.0))
    sin_theta = np.sin(theta)
    safe_sin = np.where(sin_theta > 1e-8, sin_theta, 1.0)
    weight0 = np.sin((1.0 - amount) * theta) / safe_sin
    weight1 = np.sin(amount * theta) / safe_sin
    spherical = weight0 * q0 + weight1 * q1
    linear_quaternion = q0 + amount * (q1 - q0)
    result = np.where(linear, linear_quaternion, spherical)
    return _quaternion_to_axis_angle(result)


def resample_smplx_pose(
    pose,
    playback_fps: int,
    duration_seconds: float,
    hand_pose_mean=None,
):
    """Temporally resample [T,182] SMPL-X poses before mesh generation.

    Rotational blocks use quaternion SLERP; facial expression and camera
    translation use linear interpolation; shape coefficients remain fixed.
    """
    import numpy as np

    source = np.asarray(pose, dtype=np.float32)
    if source.ndim != 2 or source.shape[1] != 182 or source.shape[0] < 2:
        raise ValueError(f"Expected SMPL-X pose shape [T,182], got {source.shape}")
    if not math.isfinite(duration_seconds) or duration_seconds <= 0:
        raise ValueError("Invalid motion duration")
    if not 0.5 <= playback_fps <= 50:
        raise ValueError("Invalid playback FPS")
    output_count = max(1, math.ceil(duration_seconds * playback_fps - 1e-9))
    if output_count > 999:
        raise ValueError(f"Output motion exceeds 999 frames: {output_count}")
    positions = np.linspace(0.0, source.shape[0] - 1.0, output_count)
    lower = np.floor(positions).astype(np.int32)
    upper = np.minimum(lower + 1, source.shape[0] - 1)
    amount = (positions - lower).astype(np.float32)[:, None]
    result = source[lower] + (source[upper] - source[lower]) * amount

    for start, length in ((0, 3), (3, 63), (156, 3)):
        first = source[lower, start:start + length].reshape(output_count, -1, 3)
        second = source[upper, start:start + length].reshape(output_count, -1, 3)
        interpolated = _slerp_axis_angle(first, second, amount[:, None, :])
        result[:, start:start + length] = interpolated.reshape(output_count, length)

    hand_mean = np.zeros(90, dtype=np.float32)
    if hand_pose_mean is not None:
        hand_mean = np.asarray(hand_pose_mean, dtype=np.float32).reshape(-1)
        if hand_mean.size != 90:
            raise ValueError(f"Expected 90 hand-mean values, got {hand_mean.size}")
    for start, mean_start in ((66, 0), (111, 45)):
        mean = hand_mean[mean_start:mean_start + 45]
        first = source[lower, start:start + 45].reshape(output_count, -1, 3)
        second = source[upper, start:start + 45].reshape(output_count, -1, 3)
        effective_first = first + mean.reshape(1, -1, 3)
        effective_second = second + mean.reshape(1, -1, 3)
        interpolated = _slerp_axis_angle(
            effective_first,
            effective_second,
            amount[:, None, :],
        ) - mean.reshape(1, -1, 3)
        result[:, start:start + 45] = interpolated.reshape(output_count, 45)

    # Betas describe the avatar, not motion. Keeping them fixed prevents shape
    # flicker when source fitting contains frame-to-frame numerical noise.
    result[:, 159:169] = source[0, 159:169]
    return result.astype(np.float32, copy=False)


class CompatibleUnpickler(pickle.Unpickler):
    """Read annotations produced with older NumPy module paths."""

    def find_class(self, module: str, name: str) -> object:
        if module.startswith("numpy._core"):
            module = module.replace("numpy._core", "numpy.core", 1)
        return super().find_class(module, name)


def load_cpu_pickle(path: Path) -> object:
    """Load a research pickle while remapping any CUDA tensor storage to CPU."""

    return load_cpu_pickle_bytes(path.read_bytes())


def load_cpu_pickle_bytes(data: bytes) -> object:
    """Load research pickle bytes while remapping CUDA tensor storage to CPU."""

    import torch

    original_loader = torch.storage._load_from_bytes
    torch.storage._load_from_bytes = lambda data: torch.load(  # type: ignore[attr-defined]
        io.BytesIO(data), map_location="cpu", weights_only=False
    )
    try:
        return CompatibleUnpickler(io.BytesIO(data), encoding="latin1").load()
    finally:
        torch.storage._load_from_bytes = original_loader
