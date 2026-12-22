"""Cross-language Python cooker <-> C loader contract tests (stdlib unittest only)."""

from __future__ import annotations

import pathlib
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
COOKER = ROOT / "tools" / "cooker.py"
C_VALIDATOR = ROOT / "build" / "host" / "test_formats"


class CookerContractTests(unittest.TestCase):
    def test_python_to_c_roundtrip(self) -> None:
        self.assertTrue(C_VALIDATOR.is_file(), f"Missing compiled C validator: {C_VALIDATOR}")
        with tempfile.TemporaryDirectory() as tmp:
            blob_path = pathlib.Path(tmp) / "synthetic.scpk"
            res_py = subprocess.run(
                ["python3", str(COOKER), "emit-test-blob", str(blob_path), "--magic", "SCPK"],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertEqual(res_py.returncode, 0, res_py.stderr)
            self.assertEqual(blob_path.stat().st_size, 32)  # 16-byte header + 16-byte payload

            res_c = subprocess.run(
                [str(C_VALIDATOR), str(blob_path), "SCPK"],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertEqual(res_c.returncode, 0, res_c.stderr)

    def test_c_validator_rejects_corrupted_blob(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            blob_path = pathlib.Path(tmp) / "corrupt.scmd"
            subprocess.run(
                ["python3", str(COOKER), "emit-test-blob", str(blob_path), "--magic", "SCMD"],
                check=True,
            )
            raw = bytearray(blob_path.read_bytes())
            raw[-1] ^= 0x01
            blob_path.write_bytes(raw)

            res_c = subprocess.run(
                [str(C_VALIDATOR), str(blob_path), "SCMD"],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(res_c.returncode, 0)

    def test_verify_iso_rejects_missing_file(self) -> None:
        res = subprocess.run(
            ["python3", str(COOKER), "verify-iso", "/nonexistent/bt3.iso"],
            check=False,
            capture_output=True,
            text=True,
        )
        self.assertNotEqual(res.returncode, 0)
        self.assertIn("not found", res.stderr.lower())


if __name__ == "__main__":
    unittest.main()
