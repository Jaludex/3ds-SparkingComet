"""Unit tests for tools/cook_cia.py tool/payload resolution."""

from __future__ import annotations

import pathlib
import sys
import tempfile
import unittest

TOOLS_DIR = pathlib.Path(__file__).resolve().parent.parent / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import cook_cia  # noqa: E402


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


if __name__ == "__main__":
    unittest.main()
