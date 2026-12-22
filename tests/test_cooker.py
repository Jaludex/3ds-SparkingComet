"""Cross-language Python cooker <-> C loader and AFS/PAK/BPE unit tests (stdlib only)."""

from __future__ import annotations

import io
import pathlib
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
COOKER = ROOT / "tools" / "cooker.py"
C_VALIDATOR = ROOT / "build" / "host" / "test_formats"

sys.path.insert(0, str(ROOT / "tools"))
import cooker  # noqa: E402


def _make_bpe_block(pairs: list[tuple[int, int, int]], block_bytes: bytes) -> bytes:
    """Encode a single BPE block with explicit (code, left, right) substitutions."""
    dict_bytes = bytearray()
    pair_map = {code: (l, r) for code, l, r in pairs}
    c = 0
    while c < 256:
        if c not in pair_map:
            skip = 0
            while c + skip < 256 and (c + skip) not in pair_map and skip < 128:
                skip += 1
            dict_bytes.append(127 + skip)
            c += skip
            if c == 256:
                break
            # After count > 127, decoder resets count = 0 and reads one entry at c.
            if c in pair_map:
                l, r = pair_map[c]
                dict_bytes.append(l)
                if l != c:
                    dict_bytes.append(r)
            else:
                dict_bytes.append(c)
            c += 1
            continue
        run_end = c
        while run_end < 256 and run_end in pair_map and (run_end - c) < 128:
            run_end += 1
        count = run_end - c - 1
        dict_bytes.append(count)
        for sym in range(c, run_end):
            l, r = pair_map[sym]
            dict_bytes.append(l)
            if l != sym:
                dict_bytes.append(r)
        c = run_end

    dict_bytes.extend([(len(block_bytes) >> 8) & 0xFF, len(block_bytes) & 0xFF])
    dict_bytes.extend(block_bytes)
    return bytes(dict_bytes)


def _wrap_bpe(raw_size: int, payload: bytes) -> bytes:
    return struct.pack("<II", raw_size, len(payload)) + payload


def _make_synthetic_afs(entries: list[tuple[bytes, str]]) -> bytes:
    count = len(entries)
    toc_size = 8 + (count + 1) * 8
    cur_ofs = (toc_size + 0x7F) & ~0x7F
    toc = bytearray()
    blobs = bytearray(b"\x00" * (cur_ofs - toc_size))
    for data, _ in entries:
        toc.extend(struct.pack("<II", cur_ofs, len(data)))
        blobs.extend(data)
        cur_ofs += len(data)
        pad = ((cur_ofs + 0x7F) & ~0x7F) - cur_ofs
        blobs.extend(b"\x00" * pad)
        cur_ofs += pad

    dir_ofs = cur_ofs
    dir_table = bytearray()
    for _, name in entries:
        raw_name = name.encode("shift_jis")[:31].ljust(32, b"\x00")
        dir_table.extend(raw_name + b"\x00" * 16)
    toc.extend(struct.pack("<II", dir_ofs, len(dir_table)))
    return struct.pack("<4sI", b"AFS\x00", count) + bytes(toc) + bytes(blobs) + bytes(dir_table)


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

    def test_scpk_python_to_c_roundtrip(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            scpk_path = pathlib.Path(tmp) / "index.scpk"
            res_py = subprocess.run(
                ["python3", str(COOKER), "emit-test-scpk", str(scpk_path)],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertEqual(res_py.returncode, 0, res_py.stderr)
            self.assertEqual(scpk_path.stat().st_size, 16 + 16 + 4 * 16)

            hit = subprocess.run(
                [str(C_VALIDATOR), "--scpk", str(scpk_path), "0x0590"],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertEqual(hit.returncode, 0, hit.stderr)
            self.assertIn("FOUND id=0x590", hit.stdout)

            miss = subprocess.run(
                [str(C_VALIDATOR), "--scpk", str(scpk_path), "0x1234"],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(miss.returncode, 0)

            raw = bytearray(scpk_path.read_bytes())
            raw[20] ^= 0x80
            scpk_path.write_bytes(raw)
            corrupt = subprocess.run(
                [str(C_VALIDATOR), "--scpk", str(scpk_path), "0x0590"],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(corrupt.returncode, 0)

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


class ArchiveAndCompressionTests(unittest.TestCase):
    def test_map_file_id_partitions(self) -> None:
        self.assertEqual(cooker.map_file_id(0), (0, 0))
        self.assertEqual(cooker.map_file_id(1), (1, 0))
        self.assertEqual(cooker.map_file_id(0xD47), (1, 0xD46))
        self.assertEqual(cooker.map_file_id(0xD48), (2, 0))
        with self.assertRaises(ValueError):
            cooker.map_file_id(-1)

    def test_afs_archive_parses_data_and_shift_jis_names(self) -> None:
        afs_bytes = _make_synthetic_afs([(b"HELLO", "Map_00_PS"), (b"WORLD!", "モデル")])
        stream = io.BytesIO(afs_bytes)
        arc = cooker.AfsArchive(stream, 0, len(afs_bytes))
        self.assertEqual(arc.entry_count, 2)
        _, sz0, name0 = arc.entry_info(stream, 0)
        _, sz1, name1 = arc.entry_info(stream, 1)
        self.assertEqual((sz0, name0), (5, "Map_00_PS"))
        self.assertEqual((sz1, name1), (6, "モデル"))
        self.assertEqual(arc.read_entry(stream, 0), b"HELLO")
        self.assertEqual(arc.read_entry(stream, 1), b"WORLD!")

    def test_parse_pak_valid_and_invalid(self) -> None:
        # 3 slots: [data0="ABCD", empty, data2="XY"]
        header_len = 4 + 4 * 4  # 20 bytes
        offsets = [header_len, header_len + 4, header_len + 4, header_len + 6]
        pak = struct.pack("<5I", 3, *offsets) + b"ABCDXY"
        spans = cooker.parse_pak(pak)
        self.assertEqual(spans, [(20, 4), (24, 0), (24, 2)])
        self.assertEqual(pak[spans[0][0] : spans[0][0] + spans[0][1]], b"ABCD")
        self.assertEqual(pak[spans[2][0] : spans[2][0] + spans[2][1]], b"XY")

        # Non-monotonic offsets must raise ValueError.
        bad_pak = struct.pack("<4I", 2, 16, 20, 18) + b"ABCDEF"
        with self.assertRaises(ValueError):
            cooker.parse_pak(bad_pak)

    def test_bpe_decode_literal_recursive_multiblock_and_incompressible(self) -> None:
        # 1. Literal-only block (also incompressible: pack_size > raw_size).
        lit_payload = _make_bpe_block([], b"ABCDE")
        self.assertGreater(len(lit_payload), 5)
        self.assertEqual(cooker.bpe_decode(_wrap_bpe(5, lit_payload)), b"ABCDE")

        # 2. Recursive pair expansion: 0x80 -> ('A', 'B'), 0x81 -> (0x80, 'C') == "ABC".
        rec_payload = _make_bpe_block([(0x80, ord("A"), ord("B")), (0x81, 0x80, ord("C"))], bytes([0x81, 0x80]))
        self.assertEqual(cooker.bpe_decode(_wrap_bpe(3 + 2, rec_payload)), b"ABCAB")

        # 3. Multi-block stream.
        blk1 = _make_bpe_block([(0x90, ord("Z"), ord("Z"))], bytes([0x90, 0x90]))
        blk2 = _make_bpe_block([], b"!")
        self.assertEqual(cooker.bpe_decode(_wrap_bpe(5, blk1 + blk2)), b"ZZZZ!")

        # 4. Truncated stream must raise ValueError.
        with self.assertRaises(ValueError):
            cooker.bpe_decode(_wrap_bpe(5, lit_payload)[:-2])


if __name__ == "__main__":
    unittest.main()
