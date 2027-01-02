"""Headless unit tests for tools/cook_gui.py command & progress helpers."""

from __future__ import annotations

import io
import pathlib
import subprocess
import sys
import unittest
from unittest import mock

TOOLS_DIR = pathlib.Path(__file__).resolve().parent.parent / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

try:
    import cook_gui  # noqa: E402
except ModuleNotFoundError as exc:
    raise unittest.SkipTest(f"tkinter unavailable in headless environment: {exc}") from exc


class CookGuiTests(unittest.TestCase):
    def test_resolve_output_dir_appends_sparkingcomet_once(self) -> None:
        self.assertEqual(
            cook_gui.resolve_output_dir(pathlib.Path("/home/user/Desktop")),
            pathlib.Path("/home/user/Desktop/SparkingComet"),
        )
        self.assertEqual(
            cook_gui.resolve_output_dir(pathlib.Path("/tmp/sdmc/3ds/SparkingComet")),
            pathlib.Path("/tmp/sdmc/3ds/SparkingComet"),
        )
        self.assertEqual(
            cook_gui.resolve_output_dir(pathlib.Path("/tmp/sdmc/3ds/sparkingcomet")),
            pathlib.Path("/tmp/sdmc/3ds/sparkingcomet"),
        )

    def test_build_cook_command_curated_and_full(self) -> None:
        iso = pathlib.Path("/tmp/bt3.iso")
        out = pathlib.Path("/tmp/sdmc")
        cmd_def = cook_gui.build_cook_command(iso, out, build_cia=True, force=False)
        self.assertIn("cook-all", cmd_def)
        self.assertEqual(cmd_def[cmd_def.index("--out") + 1], str(pathlib.Path("/tmp/sdmc/SparkingComet")))
        self.assertIn("--stages", cmd_def)
        self.assertIn("--fighters", cmd_def)
        self.assertNotIn("--no-cia", cmd_def)
        self.assertNotIn("--force", cmd_def)
        stages_val = cmd_def[cmd_def.index("--stages") + 1].split(",")
        fighters_val = cmd_def[cmd_def.index("--fighters") + 1].split(",")
        self.assertEqual(len(stages_val), 35)
        self.assertEqual(len(fighters_val), 161)

        cmd_nocia = cook_gui.build_cook_command(iso, out, build_cia=False, force=True, include_jp_voices=False)
        self.assertIn("--no-cia", cmd_nocia)
        self.assertIn("--no-jp-voices", cmd_nocia)
        self.assertIn("--force", cmd_nocia)
        self.assertNotIn("--no-jp-voices", cmd_def)

    def test_estimate_progress_stages_fighters_and_audio(self) -> None:
        p0, s0 = cook_gui.estimate_progress("stage_00: geo=1123 KiB")
        self.assertIsNotNone(p0)
        self.assertIn("stage_00", s0 or "")

        p1, s1 = cook_gui.estimate_progress("fighter_001: geo=237 KiB")
        self.assertIsNotNone(p1)
        self.assertIn("fighter_001", s1 or "")

        p_obj, _ = cook_gui.estimate_progress("Cooked 44 battle object(s) -> /tmp/sdmc")
        self.assertEqual(p_obj, 63.0)

        p2, _ = cook_gui.estimate_progress("  bgm.scvpk: 84 ADX tracks")
        self.assertEqual(p2, 88.0)

        p_vid, s_vid = cook_gui.estimate_progress("  ETC1 frames: 500/1000")
        self.assertAlmostEqual(p_vid or 0.0, 92.5)
        self.assertIn("500/1000", s_vid or "")

        p_cia, _ = cook_gui.estimate_progress("  CIA built with 3D BT3 ISO banner: /tmp/3ds-SparkingComet.cia")
        self.assertEqual(p_cia, 99.0)

    def test_frozen_cook_command_and_dispatch(self) -> None:
        iso = pathlib.Path("/tmp/bt3.iso")
        out = pathlib.Path("/tmp/sdmc")
        with mock.patch.object(sys, "frozen", True, create=True):
            cmd = cook_gui.build_cook_command(iso, out, build_cia=True, force=False)
        self.assertEqual(cmd[:3], [sys.executable, "--run-cooker", "cook-all"])
        self.assertFalse(any(arg.endswith("cooker.py") for arg in cmd))

        with mock.patch.object(sys, "argv", ["SparkingComet-Cooker", "--run-cooker", "verify-iso", "x.iso"]), \
             mock.patch.object(cook_gui.cooker, "main", return_value=0) as mock_main:
            rc = cook_gui.main()
        self.assertEqual(rc, 0)
        mock_main.assert_called_once_with(["verify-iso", "x.iso"])

    def test_run_cooker_catches_unhandled_exception_to_stderr(self) -> None:
        buf = io.StringIO()
        with mock.patch.object(sys, "argv", ["SparkingComet-Cooker", "--run-cooker", "cook-all", "x.iso"]), \
             mock.patch.object(sys, "stderr", buf), \
             mock.patch.object(cook_gui.cooker, "main", side_effect=RuntimeError("boom")):
            rc = cook_gui.main()
        self.assertEqual(rc, 1)
        self.assertIn("RuntimeError: boom", buf.getvalue())

    def test_subprocess_hidden_kwargs_windows_and_posix(self) -> None:
        with mock.patch.object(sys, "platform", "win32"), \
             mock.patch.object(subprocess, "CREATE_NO_WINDOW", 0x08000000, create=True):
            self.assertEqual(cook_gui.cooker.subprocess_hidden_kwargs(), {"creationflags": 0x08000000})
        with mock.patch.object(sys, "platform", "linux"):
            self.assertEqual(cook_gui.cooker.subprocess_hidden_kwargs(), {})


if __name__ == "__main__":
    unittest.main()
