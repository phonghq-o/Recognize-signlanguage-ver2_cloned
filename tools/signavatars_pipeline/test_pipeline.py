"""Run: python -B -m unittest discover -s tools/signavatars_pipeline -v."""

import argparse
import csv
import hashlib
import io
import struct
import tempfile
import unittest
from fractions import Fraction
from pathlib import Path
from unittest.mock import patch
from types import SimpleNamespace

from PIL import Image
import numpy as np

import pack_clips as pack
import verify_jpeg_pack as verify
import render_signavatars_pack as render
import upload_jpeg_pack as upload
import export_mp4_pack as mp4
import prepare_how2sign_daily as prepare
import prepare_wlasl_real_video as real_video
from pipeline_common import reject_output_overlap, resample_smplx_pose, sample_frame_indexes


TEMP_ROOT = Path(r"C:\Users\Phong\AppData\Local\Temp\opencode")


def jpeg(**options):
    stream = io.BytesIO()
    Image.new("RGB", (320, 220), (32, 64, 96)).save(
        stream, format="JPEG", **{"subsampling": 2, **options})
    return stream.getvalue()


class PipelineTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(dir=TEMP_ROOT)
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.clip = self.root / "ASL" / "HELLO"
        self.clip.mkdir(parents=True)
        self.image = jpeg()
        self.manifest = self.clip / "CLIP.TXT"
        self.text = ("AURA-JPG-1\nWORD HELLO\nCLIP HELLO\nSOURCE WLASL:1\n"
                     "SIZE 320 220\nFRAMES 1\nFRAME_MS 50\nFPS_NUM 20\nFPS_DEN 1\n")
        self.manifest.write_text(self.text, encoding="ascii")

    def test_overlap_all_directions(self):
        for output, source in [(self.root, self.clip), (self.clip, self.root),
                               (self.root, self.root), (self.root / "ASL" / "..", self.clip)]:
            with self.subTest(output=output, source=source), self.assertRaises(ValueError):
                reject_output_overlap(output, source)
        reject_output_overlap(self.root / "output", self.root / "input")

    def test_manifest_valid(self):
        self.assertEqual(pack.parse_manifest(self.manifest)["FRAMES"], "1")

    def test_manifest_invalid(self):
        mutations = [self.text.replace("AURA-JPG-1", "AURA-JPG-2"),
                     self.text.replace("WORD HELLO\n", ""),
                     self.text.replace("CLIP HELLO", "CLIP OTHER"),
                     self.text.replace("WORD HELLO", "WORD ../HELLO"),
                     self.text.replace("FRAMES 1", "FRAMES 0"),
                     self.text.replace("FRAMES 1", "FRAMES 1000"),
                     self.text.replace("FRAME_MS 50", "FRAME_MS 19"),
                     self.text.replace("FRAME_MS 50", "FRAME_MS 2001"),
                     self.text.replace("FPS_NUM 20", "FPS_NUM 65536"),
                     self.text.replace("FPS_DEN 1\n", ""),
                     self.text.replace("FRAME_MS 50", "FRAME_MS 100"),
                     self.text + "FRAMES 1\n"]
        for text in mutations:
            with self.subTest(text=text), self.assertRaises(ValueError):
                self.manifest.write_text(text, encoding="ascii")
                pack.parse_manifest(self.manifest)

    def test_legacy_manifest_rate(self):
        self.assertEqual(Fraction(*pack.manifest_rate({"FRAME_MS": "100"}, None)), 10)

    def test_rate_boundaries(self):
        for rate in ["0", "nan", "inf", "1/0", "51", "0.49", "65536/65535"]:
            with self.subTest(rate=rate), self.assertRaises(ValueError):
                pack.parse_rate(rate)
        for rate in ["0.5", "10", "20", "24", "25", "50"]:
            self.assertEqual(Fraction(*pack.parse_rate(rate)), Fraction(rate))

    def test_frame_numbering(self):
        (self.clip / "F001.JPG").write_bytes(self.image)
        with self.assertRaises(ValueError):
            pack.frame_paths(self.clip)

    def test_baseline420_decode(self):
        pack.validate_jpeg(self.image, "valid")
        for data in [jpeg(progressive=True), jpeg(subsampling=0), jpeg(subsampling=1),
                     self.image.replace(b"\xff\xc0", b"\xff\xc1", 1)]:
            with self.subTest(length=len(data)), self.assertRaises((ValueError, OSError)):
                pack.validate_jpeg(data, "bad")

    def test_jpeg_really_decodes(self):
        with patch("PIL.JpegImagePlugin.JpegImageFile.load", side_effect=OSError("decode failed")) as load:
            with self.assertRaisesRegex(OSError, "decode failed"):
                pack.validate_jpeg(self.image, "corrupt entropy")
            load.assert_called_once()

    def test_clean_guards_before_mutation(self):
        pack_args = argparse.Namespace(input=self.root, output=self.root, clean=True)
        render_args = argparse.Namespace(output=self.root, annotations=self.clip,
            selection=self.manifest, signavatars_root=self.root / "models")
        prepare_args = argparse.Namespace(output=self.root, archive=self.root / "source.zip",
            metadata_dir=self.root / "metadata")
        for module, args in [(pack, pack_args), (render, render_args), (prepare, prepare_args)]:
            with self.subTest(module=module.__name__), patch.object(module, "parse_args", return_value=args), patch.object(module.shutil, "rmtree") as remove:
                with self.assertRaises(ValueError):
                    module.main()
                remove.assert_not_called()
        self.assertTrue(self.manifest.exists())

    def test_rerender_preserves_container_pack(self):
        container = self.clip / "CLIP.AUR"
        container.write_bytes(b"protected")
        frame = self.clip / "F000.JPG"
        frame.write_bytes(self.image)
        with self.assertRaises(ValueError):
            render.prepare_clip_directory(self.clip)
        self.assertEqual(container.read_bytes(), b"protected")
        self.assertTrue(self.manifest.exists())
        self.assertEqual(frame.read_bytes(), self.image)

    def test_rerender_invalidates_manifest(self):
        frame = self.clip / "F000.JPG"
        frame.write_bytes(self.image)
        render.prepare_clip_directory(self.clip)
        self.assertFalse(self.manifest.exists())
        self.assertFalse(frame.exists())

    def test_retiming_requires_opt_in(self):
        input_root = self.root / "input"
        input_root.mkdir()
        (self.root / "ASL").rename(input_root / "ASL")
        (input_root / "ASL" / "HELLO" / "F000.JPG").write_bytes(self.image)
        args = argparse.Namespace(input=input_root, output=self.root / "output", clean=False,
            only=None, fps="25", allow_retime=False, max_jpeg_bytes=16384)
        with patch.object(pack, "parse_args", return_value=args), self.assertRaisesRegex(ValueError, "allow-retime"):
            pack.main()
        args.allow_retime = True
        with patch.object(pack, "parse_args", return_value=args), self.assertWarnsRegex(UserWarning, "Retiming only"), patch("sys.stdout", new_callable=io.StringIO):
            pack.main()
        frames, rate = verify.read_container(args.output / "ASL" / "HELLO" / "CLIP.AUR")
        self.assertEqual((frames, rate), ([self.image], 25))

    def test_jpeg_limits(self):
        self.assertEqual(pack.MAX_JPEG_BYTES, 16384)
        for limit in [0, 65537, len(self.image) - 1]:
            with self.subTest(limit=limit), self.assertRaises(ValueError):
                pack.validate_jpeg(self.image, "limit", limit)

    def test_container_roundtrip(self):
        for rate in [10, 20, 24, 25, 50]:
            data = pack.build_container([self.image], rate, 1)
            frames, actual = verify.parse_container(data)
            self.assertEqual((frames, actual), ([self.image], rate))
            pack.verify_container(data, frames, rate, 1)

    def test_truncated_container_index(self):
        data = pack.build_container([self.image], 20, 1)
        for size in range(24):
            with self.subTest(size=size), self.assertRaises(ValueError):
                verify.parse_container(data[:size])
            with self.assertRaises(ValueError):
                pack.verify_container(data[:size], [self.image], 20, 1)

    def test_container_ranges(self):
        data = pack.build_container([self.image], 20, 1)
        for position, value in [(10, 0), (10, 1000), (12, 0), (12, 51), (14, 0)]:
            broken = bytearray(data)
            struct.pack_into("<H", broken, position, value)
            with self.subTest(position=position, value=value), self.assertRaises(ValueError):
                verify.parse_container(broken)

    def test_container_padding_and_offsets(self):
        frame = self.image
        # Insert a legal comment so there is guaranteed alignment padding.
        while len(frame) % 4 == 0:
            frame = frame[:2] + b"\xff\xfe\x00\x03x" + frame[2:]
        data = bytearray(pack.build_container([frame], 20, 1))
        data[-1] = 1
        with self.assertRaises(ValueError):
            verify.parse_container(data)
        data = bytearray(pack.build_container([frame], 20, 1))
        struct.pack_into("<I", data, 16, 28)
        with self.assertRaises(ValueError):
            verify.parse_container(data)

    def test_container_size_limit(self):
        with self.assertRaises(ValueError):
            verify.parse_container(b"x" * (pack.MAX_CONTAINER_BYTES + 1))
        with patch.object(pack, "MAX_CONTAINER_BYTES", 24), self.assertRaises(ValueError):
            pack.build_container([self.image], 20, 1)

    def test_build_invalid_count_and_rate(self):
        for frames, num, den in [([], 20, 1), ([self.image], 65536, 1),
                                 ([self.image], 1, 0), ([self.image], 51, 1)]:
            with self.subTest(num=num, den=den), self.assertRaises(ValueError):
                pack.build_container(frames, num, den)

    def test_pack_incomplete_not_repaired(self):
        (self.clip / "F000.JPG").write_bytes(self.image)
        self.manifest.write_text(self.text.replace("FRAMES 1", "FRAMES 2"), encoding="ascii")
        args = argparse.Namespace(input=self.root, output=self.root.parent / (self.root.name + "-output"),
            clean=False, only=None, fps=None, allow_retime=False, max_jpeg_bytes=16384)
        # Keep all generated output within this test's temporary directory.
        input_root = self.root / "input"
        (self.root / "ASL").rename(input_root)
        (input_root / "ASL").mkdir()
        (input_root / "HELLO").rename(input_root / "ASL" / "HELLO")
        args.input, args.output = input_root, self.root / "output"
        with patch.object(pack, "parse_args", return_value=args), self.assertRaises(ValueError):
            pack.main()
        self.assertFalse((args.output / "ASL" / "HELLO" / "CLIP.AUR").exists())

    def test_container_only_upload(self):
        self.manifest.unlink()
        (self.clip / "CLIP.AUR").write_bytes(pack.build_container([self.image], 20, 1))
        self.assertEqual([item.leaf for item in upload.collect_files(self.root, None)], ["CLIP.AUR"])

    def test_upload_ack_timeout_defaults_below_device_idle_timeout(self):
        with patch("sys.argv", ["upload"]):
            args = upload.parse_args()
        self.assertGreater(args.ack_timeout, 0)
        self.assertLess(args.ack_timeout, 5.0)

    def test_upload_stale_formats(self):
        (self.clip / "CLIP.AUR").write_bytes(pack.build_container([self.image], 20, 1))
        (self.clip / "F000.JPG").write_bytes(self.image)
        with self.assertRaisesRegex(ValueError, "Conflicting"):
            upload.collect_files(self.root, None)

    def test_upload_stale_manifest(self):
        (self.clip / "CLIP.AUR").write_bytes(pack.build_container([self.image], 25, 1))
        with self.assertRaisesRegex(ValueError, "Stale"):
            upload.collect_files(self.root, None)

    def test_loose_upload_rejected_before_device(self):
        (self.clip / "F000.JPG").write_bytes(self.image)
        with self.assertRaisesRegex(ValueError, "device CLIP.AUR absence"):
            upload.collect_files(self.root, None)

    def test_sampling_duration_and_rates(self):
        for rate in [10, 20, 24, 25]:
            indexes = sample_frame_indexes(61, 30.499999, rate, 2.0)
            self.assertEqual(len(indexes), rate * 2)
            self.assertEqual(indexes[-1], 60)
        self.assertEqual(len(sample_frame_indexes(25)), 20)

    def test_sampling_invalid(self):
        for args in [(0,), (2, float("nan")), (2, float("inf")),
                     (2, 25, 0), (2, 25, 20, float("nan")), (2, 25, 20, -1)]:
            with self.subTest(args=args), self.assertRaises(ValueError):
                sample_frame_indexes(*args)

    def test_real_video_selection_contract(self):
        selection = Path(__file__).with_name("selected_real_video_words.json")
        words = real_video.load_selection(selection)
        self.assertEqual(len(words), 20)
        self.assertEqual(
            words[0], real_video.WordSpec("ABOUT", "ABOUT", "ABOUT", "00416")
        )
        self.assertEqual(
            words[1], real_video.WordSpec("AFTER", "AFTER", "AFTER", "01418")
        )
        self.assertEqual(
            words[-1], real_video.WordSpec("ARRIVE", "ARRIVE", "ARRIVE", "03435")
        )

    def test_pitch_real_video_selection_contract(self):
        selection = Path(__file__).with_name("pitch_real_video_words.json")
        words = real_video.load_selection(selection)
        self.assertEqual(len(words), 100)
        self.assertEqual(len({word.token for word in words}), 100)
        self.assertEqual(len({word.clip for word in words}), 100)
        self.assertEqual(
            words[2], real_video.WordSpec("I", "ME", "I", "35545")
        )
        self.assertEqual(
            words[11],
            real_video.WordSpec("THANK_YOU", "THANK YOU", "THANKYOU", "57655"),
        )

    def test_real_video_sampling_keeps_complete_timeline(self):
        indexes = real_video.full_video_frame_indexes(69, 29.97)
        self.assertEqual(len(indexes), 46)
        self.assertEqual(indexes[0], 0)
        self.assertEqual(indexes[-1], 68)

    def test_real_video_center_crop_matches_existing_poc_geometry(self):
        frame = np.zeros((1080, 1920, 3), dtype=np.uint8)
        frame[:, 175:1745] = 127
        cropped = real_video.center_crop_resize(frame)
        self.assertEqual(cropped.shape, (220, 320, 3))
        encoded = real_video.encode_frame(cropped)
        pack.validate_jpeg(encoded, "real signer")

    def test_smplx_resampling_preserves_endpoints_and_shape(self):
        pose = np.zeros((2, 182), dtype=np.float32)
        pose[1, 0] = np.pi
        pose[:, 159:169] = 2.0
        sampled = resample_smplx_pose(pose, 20, 0.1)
        self.assertEqual(sampled.shape, (2, 182))
        np.testing.assert_allclose(sampled[0, :3], pose[0, :3], atol=1e-5)
        np.testing.assert_allclose(sampled[-1, :3], pose[-1, :3], atol=1e-5)
        np.testing.assert_allclose(sampled[:, 159:169], 2.0, atol=1e-5)

    def test_smplx_resampling_interpolates_duration(self):
        pose = np.zeros((4, 182), dtype=np.float32)
        pose[:, 169] = np.arange(4, dtype=np.float32)
        sampled = resample_smplx_pose(pose, 20, 0.2)
        self.assertEqual(sampled.shape[0], 4)
        self.assertGreater(sampled[1, 169], 0.0)
        self.assertLess(sampled[1, 169], 2.0)

    def test_smplx_resampling_accounts_for_hand_mean(self):
        pose = np.zeros((2, 182), dtype=np.float32)
        hand_mean = np.zeros(90, dtype=np.float32)
        hand_mean[0] = 0.7
        pose[1, 66] = 0.4
        sampled = resample_smplx_pose(pose, 20, 0.1, hand_mean)
        np.testing.assert_allclose(sampled[0, 66], 0.0, atol=1e-5)
        np.testing.assert_allclose(sampled[-1, 66], 0.4, atol=1e-5)

    def test_renderer_legacy_cli(self):
        with patch("sys.argv", ["render", "--playback-fps", "10"]):
            self.assertEqual(render.parse_args().playback_fps, 10)
        with patch("sys.argv", ["render"]):
            self.assertEqual(render.parse_args().playback_fps, 20)

    def test_mp4_rate_validation(self):
        self.assertEqual(mp4.validate_rates([{"frame_ms": "50"}], None), 20)
        for rows, override in [([], None), ([{"frame_ms": "50"}, {"frame_ms": "100"}], 20),
                               ([{"frame_ms": "50"}], 25), ([{"frame_ms": "0"}], None)]:
            with self.subTest(rows=rows), self.assertRaises(ValueError):
                mp4.validate_rates(rows, override)
        for rate in [0, -1, float("nan"), float("inf")]:
            with self.assertRaises(ValueError):
                mp4.row_fps({}, rate)

    def test_mp4_container_frames_without_heavy_imports(self):
        (self.clip / "CLIP.AUR").write_bytes(pack.build_container([self.image], 24, 1))
        frame = SimpleNamespace(shape=(220, 320, 3))
        cv = SimpleNamespace(IMREAD_COLOR=1, imdecode=lambda data, mode: frame)
        np = SimpleNamespace(uint8="uint8", frombuffer=lambda data, dtype: data)
        with patch.dict("sys.modules", {"cv2": cv, "numpy": np}):
            self.assertEqual(mp4.read_frames(self.clip, 1), [frame])
        with self.assertRaises(ValueError):
            mp4.read_frames(self.clip, 0)
        with self.assertRaises(ValueError):
            mp4.read_frames(self.clip, 2)
        (self.clip / "F000.JPG").write_bytes(self.image)
        with self.assertRaisesRegex(ValueError, "Conflicting"):
            mp4.read_frames(self.clip, 1)

    def test_prepare_nan_validity(self):
        self.assertEqual(prepare.validity_mean([1, 0]), 0.5)
        for values in [[], [float("nan")], [float("inf")], [-1, 1], [2, 0]]:
            with self.subTest(values=values), self.assertRaises(ValueError):
                prepare.validity_mean(values)

    def test_verifier_index_integrity(self):
        data = pack.build_container([self.image], 20, 1)
        (self.clip / "CLIP.AUR").write_bytes(data)
        row = {"gloss": "HELLO", "clip": "HELLO", "video_id": "1", "frames": "1",
               "fps_num": "20", "fps_den": "1", "container_bytes": str(len(data)),
               "sha256": hashlib.sha256(data).hexdigest()}
        args = argparse.Namespace(pack=self.root, expected_words=1, source_label="WLASL", expected_fps=None)
        for change in [{}, {"container_bytes": "1"}, {"sha256": "bad"}, {"fps_num": "25"},
                       {"fps_den": "0"}, {"frames": "1000"}]:
            with (self.root / "INDEX.CSV").open("w", newline="", encoding="utf-8") as stream:
                writer = csv.DictWriter(stream, fieldnames=list(row))
                writer.writeheader()
                writer.writerow({**row, **change})
            with patch.object(verify, "parse_args", return_value=args), patch("sys.stdout", new_callable=io.StringIO):
                if change:
                    with self.assertRaises(ValueError):
                        verify.main()
                else:
                    verify.main()


if __name__ == "__main__":
    unittest.main()
