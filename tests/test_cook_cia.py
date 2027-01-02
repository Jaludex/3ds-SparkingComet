"""Unit tests for tools/cook_cia.py and tools/cook_scdb.py."""

from __future__ import annotations

import contextlib
import io
import os
import pathlib
import sys
import tempfile
import unittest
import wave
import zlib
from unittest import mock

TOOLS_DIR = pathlib.Path(__file__).resolve().parent.parent / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import cook_audio  # noqa: E402
import cook_cia  # noqa: E402
import cook_scdb  # noqa: E402
import cooker  # noqa: E402


class CookCiaTests(unittest.TestCase):
    def test_find_payload_file_uses_dev_fallback(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            p = pathlib.Path(tmp) / "app.rsf"
            p.write_text("BasicInfo:\n")
            found = cook_cia.find_payload_file("nonexistent_payload.rsf", dev_fallback=p)
            self.assertEqual(found, p)

    def test_runtime_base_dir_points_to_repo_in_dev(self) -> None:
        base = cook_cia.runtime_base_dir()
        self.assertTrue((base / "tools" / "cook_cia.py").is_file())

    def test_extract_bt3_banner_wav_missing_iso_warns_and_returns_false(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            out_wav = pathlib.Path(tmp) / "banner.wav"
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                ok = cook_cia.extract_bt3_banner_wav(pathlib.Path(tmp) / "missing.iso", out_wav)
            self.assertFalse(ok)
            self.assertFalse(out_wav.exists())
            self.assertIn("Warning:", buf.getvalue())

    def test_extract_bt3_banner_wav_decodes_resamples_and_writes_wav(self) -> None:
        class _DummyReader:
            def __init__(self, **_kwargs) -> None:
                pass

            def __enter__(self) -> "_DummyReader":
                return self

            def __exit__(self, *_exc) -> None:
                pass

            def read_file_id(self, fid: int) -> tuple[bytes, bool]:
                assert fid == cook_cia.TITLE_VOICE_FID
                return b"FAKE_ADX", False

        fake_samples = [1000] * (24000 * 4)
        with tempfile.TemporaryDirectory() as tmp:
            out_wav = pathlib.Path(tmp) / "banner.wav"
            with mock.patch.object(cooker, "DiscReader", _DummyReader), mock.patch.object(
                cook_audio, "decode_adx", return_value=(fake_samples, 1, 24000, 0, len(fake_samples), False)
            ):
                ok = cook_cia.extract_bt3_banner_wav(pathlib.Path(tmp) / "dummy.iso", out_wav, max_seconds=3.0)
            self.assertTrue(ok)
            with wave.open(str(out_wav), "rb") as wf:
                self.assertEqual(wf.getnchannels(), 2)
                self.assertEqual(wf.getsampwidth(), 2)
                self.assertEqual(wf.getframerate(), 22050)
                self.assertEqual(wf.getnframes(), 22050 * 3)

    def test_clean_subprocess_env_restores_ld_library_path_when_frozen(self) -> None:
        with mock.patch.object(sys, "frozen", True, create=True):
            with mock.patch.dict(os.environ, {"LD_LIBRARY_PATH": "/bundle/_internal"}, clear=True):
                self.assertNotIn("LD_LIBRARY_PATH", cooker.clean_subprocess_env())
            with mock.patch.dict(
                os.environ,
                {"LD_LIBRARY_PATH": "/bundle/_internal", "LD_LIBRARY_PATH_ORIG": "/sys/lib"},
                clear=True,
            ):
                self.assertEqual(cooker.clean_subprocess_env()["LD_LIBRARY_PATH"], "/sys/lib")

    def test_build_user_cia_missing_tools_raises(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            with mock.patch.object(cook_cia, "find_bundled_tool", return_value=None):
                with self.assertRaises(RuntimeError):
                    cook_cia.build_user_cia(pathlib.Path(tmp) / "x.iso", pathlib.Path(tmp) / "out.cia")

    def test_cook_video_uses_find_bundled_tool_ffmpeg(self) -> None:
        import cook_video

        with mock.patch.object(cook_cia, "find_bundled_tool", return_value="/bundle/bin/ffmpeg") as m:
            self.assertEqual(cook_video._find_ffmpeg(), "/bundle/bin/ffmpeg")
        m.assert_called_once_with("ffmpeg")

    def test_cook_scdb_packs_header_payload_and_crc(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            td = pathlib.Path(tmp)
            data_dir = td / "data"
            data_dir.mkdir()
            (data_dir / "index.txt").write_text("tbl0 0x10\n", encoding="utf-8")
            (data_dir / "tbl0.s").write_text(".space 4\n.zero 12\n.space 4\n", encoding="utf-8")
            flat = bytearray(0x40)
            flat[0x10:0x14] = b"ABCD"
            flat[0x20:0x24] = b"WXYZ"
            out_scdb = td / "test.scdb"
            with mock.patch.object(cook_scdb, "_read_slus_flat_from_iso", return_value=bytes(flat)):
                runs, total, mhash = cook_scdb.cook_scdb(td / "dummy.iso", out_scdb, data_dir)
            self.assertEqual((runs, total), (2, 8))
            blob = out_scdb.read_bytes()
            magic, ver, _flags, psz, crc = cooker.SC_HEADER_STRUCT.unpack_from(blob, 0)
            self.assertEqual((magic, ver, psz), (b"SCDB", cooker.SC_FORMAT_VERSION, 16 + 8))
            rc, db, bh = cook_scdb.SC_DB_HEADER.unpack_from(blob, cooker.SC_HEADER_STRUCT.size)
            self.assertEqual((rc, db, bh), (2, 8, mhash))
            payload = blob[cooker.SC_HEADER_STRUCT.size :]
            self.assertEqual(payload[16:], b"ABCDWXYZ")
            self.assertEqual(crc, zlib.crc32(payload) & 0xFFFFFFFF)


if __name__ == "__main__":
    unittest.main()
