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
    def test_build_cook_command_curated_and_full(self) -> None:
        iso = pathlib.Path("/tmp/bt3.iso")
        out = pathlib.Path("/tmp/sdmc")
        cmd_cur = cook_gui.build_cook_command(iso, out, full_roster=False, force=False)
        self.assertIn("cook-all", cmd_cur)
        self.assertNotIn("--stages", cmd_cur)
        self.assertNotIn("--force", cmd_cur)

        cmd_full = cook_gui.build_cook_command(iso, out, full_roster=True, force=True)
        self.assertIn("--stages", cmd_full)
        self.assertIn("--fighters", cmd_full)
        self.assertIn("--force", cmd_full)
        stages_val = cmd_full[cmd_full.index("--stages") + 1].split(",")
        fighters_val = cmd_full[cmd_full.index("--fighters") + 1].split(",")
        self.assertEqual(len(stages_val), 35)
        self.assertEqual(len(fighters_val), 161)

    def test_estimate_progress_stages_fighters_and_audio(self) -> None:
        p0, s0 = cook_gui.estimate_progress("stage_00: geo=1123 KiB", full_roster=False)
        self.assertIsNotNone(p0)
        self.assertIn("stage_00", s0 or "")

        p1, s1 = cook_gui.estimate_progress("fighter_001: geo=237 KiB", full_roster=True)
        self.assertIsNotNone(p1)
        self.assertIn("fighter_001", s1 or "")

        p2, _ = cook_gui.estimate_progress("  bgm.scvpk: 84 ADX tracks", full_roster=True)
        self.assertEqual(p2, 99.0)

    def test_frozen_cook_command_and_dispatch(self) -> None:
        iso = pathlib.Path("/tmp/bt3.iso")
        out = pathlib.Path("/tmp/sdmc")
        with mock.patch.object(sys, "frozen", True, create=True):
            cmd = cook_gui.build_cook_command(iso, out, full_roster=False, force=False)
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
