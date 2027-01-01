"""Cross-language Python cooker <-> C loader and AFS/PAK/BPE unit tests (stdlib only)."""

from __future__ import annotations

import io
import os
import pathlib
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
COOKER = ROOT / "tools" / "cooker.py"
C_VALIDATOR = pathlib.Path(os.environ.get("SC_VALIDATOR_BIN", str(ROOT / "build" / "host" / "test_formats")))

sys.path.insert(0, str(ROOT / "tools"))
import cook_3ds  # noqa: E402
import cook_scdb  # noqa: E402
import cooker  # noqa: E402
import gs_tex  # noqa: E402
import vif_mesh  # noqa: E402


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


def _make_gif_upload_packet(w: int, h: int, raw_bytes: bytes) -> bytes:
    pad = ((len(raw_bytes) + 15) & ~15) - len(raw_bytes)
    payload = raw_bytes + b"\x00" * pad
    qwc = len(payload) // 16
    hdr = bytearray(0x60)
    struct.pack_into("<QQ", hdr, 0x00, 0, 0x5000000000000000 | (5 + qwc))
    struct.pack_into("<QQ", hdr, 0x10, 0x1000000000008003, 0x0E)
    struct.pack_into("<QQ", hdr, 0x20, 0, 0x51)  # TRXPOS (0,0)
    struct.pack_into("<QQ", hdr, 0x30, w | (h << 32), 0x52)  # TRXREG
    struct.pack_into("<QQ", hdr, 0x40, 0, 0x53)  # TRXDIR
    struct.pack_into("<QQ", hdr, 0x50, 0x0800000000008000 | qwc, 0)  # IMAGE
    return bytes(hdr) + payload


class GsTexAndVifMeshTests(unittest.TestCase):
    def test_gs_vram_swizzle_and_csm1_clut(self) -> None:
        vram = gs_tex.GsVram()
        # PSMCT32 round-trip.
        vram.write_pixel(0, 1, gs_tex.PSM_CT32, 3, 5, 0x80336699)
        self.assertEqual(vram.read_pixel(0, 1, gs_tex.PSM_CT32, 3, 5), 0x80336699)

        # PSMT8 + CSM1 CLUT (verify index 8 reads palette slot 16 per hardware bit 3/4 swap).
        vram.write_pixel(0x100, 2, gs_tex.PSM_T8, 0, 0, 8)
        swiz = (8 & 0xE7) | ((8 & 8) << 1) | ((8 & 0x10) >> 1)  # 16 -> (0, 1)
        vram.write_pixel(0x400, 1, gs_tex.PSM_CT32, swiz & 15, swiz >> 4, 0x80112233)
        rgba = vram.read_rgba_texture(0x100, 2, gs_tex.PSM_T8, 1, 1, cbp=0x400, cpsm=gs_tex.PSM_CT32)
        self.assertEqual(tuple(rgba), (0x33, 0x22, 0x11, 255))

        # PSMT4 + 16-entry palette.
        vram.write_pixel(0x200, 1, gs_tex.PSM_T4, 1, 0, 10)
        vram.write_pixel(0x500, 1, gs_tex.PSM_CT32, 10 & 7, 10 >> 3, 0x40AA5500)
        rgba4 = vram.read_rgba_texture(0x200, 1, gs_tex.PSM_T4, 2, 1, cbp=0x500, cpsm=gs_tex.PSM_CT32)
        self.assertEqual(tuple(rgba4[4:8]), (0x00, 0x55, 0xAA, 128))

        # PNG encoding header check (stdlib only).
        png = gs_tex.encode_png_rgba(bytes([255, 0, 0, 255]) * 4, 2, 2)
        self.assertTrue(png.startswith(b"\x89PNG\r\n\x1a\n"))
        ihdr_w, ihdr_h, bit_depth, color_type = struct.unpack_from(">IIBB", png, 16)
        self.assertEqual((ihdr_w, ihdr_h, bit_depth, color_type), (2, 2, 8, 6))

    def test_decode_tex_file_ct32_entry(self) -> None:
        raw_px = struct.pack("<4I", 0x800000FF, 0x8000FF00, 0x80FF0000, 0x80FFFFFF) + b"\x00" * 48
        # 4x4 CT32 = 64 bytes -> 4 qwords.
        pkt = _make_gif_upload_packet(4, 4, raw_px)
        ent_ofs_words = 8  # 0x20
        pix_ofs_words = (0x20 + 0x40) // 4
        buf = bytearray(0x60 + len(pkt))
        struct.pack_into("<II", buf, 0, 1, ent_ofs_words)
        tex0 = (2 << 26) | (2 << 30) | (1 << 14) | (gs_tex.PSM_CT32 << 20)
        struct.pack_into("<IIiiiiIIii", buf, 0x20, pix_ofs_words, 0, len(pkt), 0, 1, 0, 1, 0, 0, 0)
        struct.pack_into("<Q", buf, 0x20 + 0x30, tex0)
        buf[0x60:] = pkt
        decoded = gs_tex.decode_tex_file(bytes(buf), 0)
        self.assertEqual(len(decoded), 1)
        self.assertEqual((decoded[0].width, decoded[0].height), (4, 4))
        self.assertEqual(tuple(decoded[0].rgba[0:4]), (255, 0, 0, 255))

    def test_vif_dma_chain_and_fighter_pmdl_export(self) -> None:
        # Build a synthetic prog0 batch inside a CNT + RET DMA chain.
        header_qws = struct.pack(
            "<20I",
            1, 0x10000000, 0x0E, 0,           # qw0: GIF A+D
            0x21410000, 0x20000006, 6, 0,     # qw1: TEX0_1
            0x21310000, 0x2000008E, 7, 0,     # qw2: TEX0_2
            4, 0x302E4000, 0x412, 0,          # qw3: strip n=4
            0x8004, 0x312E4000, 0x412, 0,     # qw4: layer 1 tag
        )
        verts_data = bytearray()
        for x, y, z, u, v in [
            (0.0, 0.0, 0.0, 0.0, 0.0),
            (1.0, 0.0, 0.0, 1.0, 0.0),
            (0.0, 1.0, 0.0, 0.0, 1.0),
            (1.0, 1.0, 0.0, 1.0, 1.0),
        ]:
            verts_data.extend(struct.pack("<4f", x, y, z, 1.0))
            verts_data.extend(struct.pack("<4f", 0.0, 0.0, 1.0, 0.0))
            verts_data.extend(struct.pack("<4f", u, v, 1.0, 0.0))

        # Tag 1 (CNT): UNPACK 5 qws at TOPS+0 (1 inline word + 19 words + 1 pad? Use exact qword stream).
        # Put VIF code in tag1.vif0, first header word in tag1.vif1, remaining 19 words + 1 NOP = 5 qwords.
        tag1_words = list(struct.unpack("<20I", header_qws))
        tag1 = struct.pack("<4I", (1 << 28) | 5, 0, 0x6C058000, tag1_words[0]) + struct.pack("<20I", *tag1_words[1:], 0)

        # Tag 2 (RET): UNPACK 12 qws at TOPS+5 + MSCNT.
        vwords = list(struct.unpack("<48I", verts_data))
        tag2 = struct.pack("<4I", (6 << 28) | 12, 0, 0x6C0C8005, vwords[0]) + struct.pack("<48I", *vwords[1:], 0x17000000)

        pmdl = bytearray(0x90 + 0x60 + len(tag1) + len(tag2))
        pmdl[0:4] = b"pmdl"
        struct.pack_into("<BB", pmdl, 0x4E, 0, 1)
        struct.pack_into("<ii", pmdl, 0x6C, 0x90, 0)
        struct.pack_into("<i6H", pmdl, 0x90, 0, 0, 1, 1, 3, 0, 0)
        pmdl[0x90 + 0x60 :] = tag1 + tag2

        model = vif_mesh.parse_fighter_pmdl(bytes(pmdl))
        self.assertEqual(len(model.bones), 1)
        self.assertEqual(model.bones[0].node_id, 3)
        self.assertEqual(len(model.chunks), 1)
        self.assertEqual(len(model.chunks[0].indices), 6)  # 4-vert strip -> 2 tris
        self.assertEqual(model.nan_count, 0)

        with tempfile.TemporaryDirectory() as tmp:
            obj_p, mtl_p = vif_mesh.export_model_to_obj(model, pathlib.Path(tmp), "unit_fighter")
            self.assertTrue(obj_p.is_file() and mtl_p.is_file())
            txt = obj_p.read_text(encoding="utf-8")
            self.assertIn("f 1/1/1 2/2/2 3/3/3", txt)

    def test_stage_prog4_parser_skips_degenerate_triangles(self) -> None:
        # Build minimal StgRelocHdr with 1 group, 1 A1, 1 A2 -> RET DMA chain (hdr MSCNT + 1 strip of 4 verts w/ 1 degenerate).
        hdr_ofs_words = 0x60 // 4
        a1_ofs_words = 0x70 // 4
        a2_ofs_words = 0x80 // 4
        ch_ofs = 0x90

        strip_qws = struct.pack(
            "<12I",
            1, 0x10000000, 0x0E, 0,       # qw0
            0, 0, 6, 0,                   # qw1
            4, 0x302E4000, 0x412, 0,      # qw2: n=4
        )
        # Vertex 1 repeats Vertex 0 -> first triangle is degenerate and must be skipped!
        vdata = bytearray()
        for x, y, z in [(0.0, 0.0, 0.0), (0.0, 0.0, 0.0), (5.0, 0.0, 0.0), (5.0, 5.0, 0.0)]:
            vdata.extend(struct.pack("<4f", x, y, z, 1.0))
            vdata.extend(struct.pack("<4f", 128.0, 128.0, 128.0, 128.0))
            vdata.extend(struct.pack("<4f", 0.0, 0.0, 1.0, 0.0))

        # First batch: 1 qw object header + MSCNT.
        b0 = struct.pack("<4I", (1 << 28) | 1, 0, 0x6C018000, 0x8005) + struct.pack("<4I", 0, 0, 0, 0x17000000)
        # Second batch: 3 qw hdr + 12 qw verts = 15 qws + MSCNT.
        bw = list(struct.unpack("<60I", strip_qws + bytes(vdata)))
        b1 = struct.pack("<4I", (6 << 28) | 15, 0, 0x6C0F8000, bw[0]) + struct.pack("<60I", *bw[1:], 0x17000000)

        stg = bytearray(ch_ofs + len(b0) + len(b1))
        struct.pack_into("<II", stg, 0x18, 1, hdr_ofs_words)
        struct.pack_into("<HHI", stg, 0x60, 0, 1, a1_ofs_words)
        struct.pack_into("<HHIII", stg, 0x70, 0, 1, a2_ofs_words, 0, 0)
        struct.pack_into("<4I", stg, 0x80, 0, 0, ch_ofs // 4, 0)
        stg[ch_ofs:] = b0 + b1

        model = vif_mesh.parse_stage_model(bytes(stg))
        self.assertEqual(len(model.chunks), 1)
        self.assertEqual(len(model.chunks[0].indices), 3)  # 2 strip tris - 1 degenerate = 1 tri
        self.assertEqual(model.nan_count, 0)

    def test_cooked_3ds_formats_python_to_c_roundtrip(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            td = pathlib.Path(tmp)
            res_py = subprocess.run(
                ["python3", str(COOKER), "emit-test-3ds", str(td)],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertEqual(res_py.returncode, 0, res_py.stderr)

            for flag, fname, expected in [
                ("--sctx", "test.sctex", "SCTX OK count=1"),
                ("--scmd", "test.scmdl", "SCMD OK bones=1 parts=1 verts=3 indices=3"),
                ("--scst", "test.scstg", "SCST OK groups=1 meshes=1 verts=3 indices=3"),
            ]:
                path = td / fname
                res_c = subprocess.run(
                    [str(C_VALIDATOR), flag, str(path)],
                    check=False,
                    capture_output=True,
                    text=True,
                )
                self.assertEqual(res_c.returncode, 0, res_c.stderr)
                self.assertIn(expected, res_c.stdout)

                # Flip one byte -> CRC rejection.
                raw = bytearray(path.read_bytes())
                raw[-1] ^= 0x04
                path.write_bytes(raw)
                bad = subprocess.run(
                    [str(C_VALIDATOR), flag, str(path)],
                    check=False,
                    capture_output=True,
                    text=True,
                )
                self.assertNotEqual(bad.returncode, 0)

    def test_stage_layer_classification_and_sort_order(self) -> None:
        self.assertEqual(cook_3ds._stage_group_to_layer(0, False), cook_3ds.SC_LAYER_SKY)
        self.assertEqual(cook_3ds._stage_group_to_layer(1, True), cook_3ds.SC_LAYER_SKY)
        self.assertEqual(cook_3ds._stage_group_to_layer(2, False), cook_3ds.SC_LAYER_OPAQUE)
        self.assertEqual(cook_3ds._stage_group_to_layer(2, True), cook_3ds.SC_LAYER_ALPHATEST)
        for gid in (3, 4, 5):
            self.assertEqual(cook_3ds._stage_group_to_layer(gid, False), cook_3ds.SC_LAYER_BLEND)
            self.assertEqual(cook_3ds._stage_group_to_layer(gid, True), cook_3ds.SC_LAYER_BLEND)

        def _mk_tex(idx: int, alpha: int) -> gs_tex.DecodedTexture:
            info = gs_tex.TexEntryInfo(idx, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, gs_tex.PSM_CT32, 0, 0)
            return gs_tex.DecodedTexture(info=info, width=1, height=1, rgba=bytes([255, 255, 255, alpha]))

        def _mk_chunk(name: str, gid: int, tid: int) -> vif_mesh.MeshChunk:
            verts = [
                vif_mesh.MeshVertex(0.0, 0.0, 0.0, 0.0, 0.0),
                vif_mesh.MeshVertex(1.0, 0.0, 0.0, 1.0, 0.0),
                vif_mesh.MeshVertex(0.0, 1.0, 0.0, 0.0, 1.0),
            ]
            return vif_mesh.MeshChunk(name=name, tex_index=tid, bone_id=gid, vertices=verts, indices=[0, 1, 2])

        model = vif_mesh.ParsedModel(
            kind="stage",
            chunks=[
                _mk_chunk("g5", 5, 0),
                _mk_chunk("g1_sky2", 1, 1),
                _mk_chunk("g2_cutout", 2, 1),
                _mk_chunk("g4", 4, 0),
                _mk_chunk("g2_opaque", 2, 0),
                _mk_chunk("g0_sky1", 0, 0),
                _mk_chunk("g3", 3, 0),
            ],
            bones=[],
            textures=[_mk_tex(0, 255), _mk_tex(1, 0)],
            bbox_min=(0.0, 0.0, 0.0),
            bbox_max=(1.0, 1.0, 1.0),
            nan_count=0,
            skipped_batches=0,
        )
        blob = cook_3ds.cook_scst(model)
        mesh_count = struct.unpack_from("<I", blob, 16 + 4)[0]
        meshes_ofs = struct.unpack_from("<I", blob, 16 + 16)[0]
        emitted = []
        for i in range(mesh_count):
            gid, tid, layer, _flags, _iofs, _icnt, _vbase, _res = cook_3ds.SC_STAGE_MESH.unpack_from(
                blob, 16 + meshes_ofs + i * cook_3ds.SC_STAGE_MESH.size
            )
            emitted.append((layer, gid, tid))
        self.assertEqual(
            emitted,
            [
                (cook_3ds.SC_LAYER_SKY, 0, 0),
                (cook_3ds.SC_LAYER_SKY, 1, 1),
                (cook_3ds.SC_LAYER_OPAQUE, 2, 0),
                (cook_3ds.SC_LAYER_ALPHATEST, 2, 1),
                (cook_3ds.SC_LAYER_BLEND, 3, 0),
                (cook_3ds.SC_LAYER_BLEND, 4, 0),
                (cook_3ds.SC_LAYER_BLEND, 5, 0),
            ],
        )

    def test_scdb_python_to_c_roundtrip(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp) / "test.scdb"
            res_py = subprocess.run(
                ["python3", str(COOKER), "emit-test-scdb", str(path)],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertEqual(res_py.returncode, 0, res_py.stderr)

            res_c = subprocess.run(
                [str(C_VALIDATOR), "--scdb", str(path)],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertEqual(res_c.returncode, 0, res_c.stderr)
            self.assertIn("SCDB OK runs=2 bytes=14", res_c.stdout)

            # Flip one byte -> CRC rejection.
            raw = bytearray(path.read_bytes())
            raw[-1] ^= 0x08
            path.write_bytes(raw)
            bad = subprocess.run(
                [str(C_VALIDATOR), "--scdb", str(path)],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(bad.returncode, 0)

    def test_skeleton_manifest_consistency(self) -> None:
        data_dir = ROOT / "third_party" / "bt3" / "data"
        runs, total_bytes, manifest_hash = cook_scdb.parse_manifest_runs(data_dir)
        hdr = (data_dir / "sc_data_manifest.h").read_text(encoding="utf-8")
        self.assertIn(f"#define SC_DATA_RUN_COUNT {len(runs)}u", hdr)
        self.assertIn(f"#define SC_DATA_TOTAL_BYTES {total_bytes}u", hdr)
        self.assertIn(f"#define SC_DATA_MANIFEST_HASH 0x{manifest_hash:016X}ull", hdr)

        # Ensure zero raw disc data directives exist in any committed skeleton .s file.
        for s_file in sorted(data_dir.glob("*.s")):
            for line in s_file.read_text(encoding="utf-8").splitlines():
                toks = line.split()
                if toks and not toks[0].startswith("#"):
                    self.assertNotIn(toks[0], cook_scdb.FORBIDDEN_DIRECTIVES, f"{s_file.name}: {line}")


    def test_sim_slice_file_ids_mapping(self) -> None:
        ids = cooker.sim_slice_file_ids(stage=0, charas=(0, 1))
        for required in (2, 3, 4, 5, 6, 8, 9, 10, 11, 0x14A, 0x14B, 0x14E, 0x171, 0x198,
                         0x1BF, 0x1C0, 0x3C1, 0x3C2, 0x3C3, 0x590, 0x598, 0x599, 0x59A, 0x5A2, 0x5A3,
                         0x5A4, 0xBDA, 0xBDB, 0xC7B, 0xC7C):
            self.assertIn(required, ids)
        self.assertEqual(ids, sorted(set(ids)))
        self.assertEqual(cooker.map_file_id(0x171), (1, 0x170))
        self.assertEqual(cooker.map_file_id(0x590), (1, 0x58F))


class AudioCookerTests(unittest.TestCase):
    def test_vag_snd_bank_and_adx_decoders(self) -> None:
        import cook_audio

        bank = cook_audio.build_synthetic_vag_bank(sample_rate=22050)
        parsed = cook_audio.parse_snd_bank_vag_entries(bank)
        self.assertEqual(len(parsed), 1)
        idx, rate, _, loop_flag, vag_bytes = parsed[0]
        self.assertEqual((idx, rate, loop_flag), (0, 22050, True))
        samples, lstart, lend, has_loop = cook_audio.decode_vag_adpcm(vag_bytes)
        self.assertEqual(len(samples), 56)
        self.assertTrue(has_loop)
        self.assertEqual((lstart, lend), (0, 56))
        self.assertTrue(any(s != 0 for s in samples))

        # Stereo CRI ADX v3 at 44100 Hz -> resampled cleanly to 22050 Hz PCM16.
        adx_raw = cook_audio.build_synthetic_adx(channels=2, sample_rate=44100, blocks=4)
        pcm_adx, ch, srate, a_ls, a_le, a_loop = cook_audio.decode_adx(adx_raw)
        self.assertEqual((ch, srate, a_loop), (2, 44100, True))
        self.assertEqual(len(pcm_adx), 4 * 32 * 2)
        self.assertEqual((a_ls, a_le), (0, 128))

        cooked = cook_audio.cook_adx_entry(7, adx_raw, dst_rate=22050, highpass_hz=120.0)
        self.assertEqual(cooked.channels, 2)
        self.assertEqual(cooked.sample_rate, 22050)
        self.assertEqual(cooked.sample_count, 64)
        self.assertEqual(len(cooked.pcm16), 64 * 2 * 2)

    def test_scad_python_to_c_roundtrip(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp) / "test.scaud"
            res_py = subprocess.run(
                ["python3", str(COOKER), "emit-test-scad", str(path)],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertEqual(res_py.returncode, 0, res_py.stderr)

            res_c = subprocess.run(
                [str(C_VALIDATOR), "--scad", str(path)],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertEqual(res_c.returncode, 0, res_c.stderr)
            self.assertIn("SCAD OK count=2 rate=22050", res_c.stdout)

            # Corrupt a PCM byte -> CRC32 rejection by C validator.
            raw = bytearray(path.read_bytes())
            raw[-1] ^= 0x40
            path.write_bytes(raw)
            bad = subprocess.run(
                [str(C_VALIDATOR), "--scad", str(path)],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(bad.returncode, 0)

    def test_scvd_python_to_c_roundtrip_and_boot_logo_id(self) -> None:
        import cook_video

        ids = cooker.sim_roster_file_ids((0,), (0, 1))
        self.assertIn(0x1DA, ids)

        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp) / "test.scvid"
            frame_sz = (256 * 256) // 2
            frames = [bytes([i + 1]) * frame_sz for i in range(3)]
            pcm = b"\x00\x01" * 2205
            cook_video.write_scvd_file(path, frames, pcm, fps_num=20, audio_rate=22050)

            res_c = subprocess.run(
                [str(C_VALIDATOR), "--scvd", str(path)],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertEqual(res_c.returncode, 0, res_c.stderr)
            self.assertIn("SCVD OK frames=3 256x240 fps=20/1 audio=4410", res_c.stdout)

            # Corrupt a header byte -> CRC32 rejection by C validator.
            raw = bytearray(path.read_bytes())
            raw[16] ^= 0x01
            path.write_bytes(raw)
            bad = subprocess.run(
                [str(C_VALIDATOR), "--scvd", str(path)],
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(bad.returncode, 0)


class RosterScalingCookerTests(unittest.TestCase):
    def _make_tex(self, index: int, w: int, h: int, alpha: int = 255) -> gs_tex.DecodedTexture:
        info = gs_tex.TexEntryInfo(index, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, w, h, 1, 0, 0, 0)
        rgba = bytes([200, 120, 60, alpha]) * (w * h)
        return gs_tex.DecodedTexture(info=info, width=w, height=h, rgba=rgba)

    def test_prune_unused_textures_and_pow2_normalization(self) -> None:
        import cook_3ds

        tex_used_tiny = self._make_tex(0, 4, 4, alpha=255)      # < 8 px -> normalized to 8x8
        tex_used_npot = self._make_tex(2, 12, 20, alpha=128)    # non-pow2 -> normalized to 16x32
        tex_unused = self._make_tex(5, 64, 64, alpha=255)       # unreferenced -> pruned

        chunks = [
            vif_mesh.MeshChunk("c0", tex_index=0, bone_id=2, vertices=[], indices=[0, 1, 2]),
            vif_mesh.MeshChunk("c1", tex_index=2, bone_id=2, vertices=[], indices=[0, 1, 2]),
            vif_mesh.MeshChunk("empty", tex_index=5, bone_id=2, vertices=[], indices=[]),
        ]
        pruned = cook_3ds.prune_unused_textures([tex_used_tiny, tex_used_npot, tex_unused], chunks)
        self.assertEqual([t.info.index for t in pruned], [0, 2])

        blob, meta = cook_3ds.cook_sctx(pruned, use_tex3ds=False)
        self.assertEqual([(m[0], m[1], m[2]) for m in meta], [(0, 8, 8), (2, 16, 32)])

        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp) / "norm.sctex"
            path.write_bytes(blob)
            res = subprocess.run([str(C_VALIDATOR), "--sctx", str(path)], check=False, capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertIn("SCTX OK count=2", res.stdout)

    def test_sctx_vram_budget_adaptive_downscale(self) -> None:
        import cook_3ds

        # 4 textures of 128x128 RGBA4444 (32 KiB each = 128 KiB total) constrained to 48 KiB budget.
        textures = [self._make_tex(i, 128, 128, alpha=255 if i % 2 == 0 else 128) for i in range(4)]
        blob, meta = cook_3ds.cook_sctx(textures, max_w=256, max_h=256, use_tex3ds=False, vram_budget_bytes=48 * 1024)
        total_bytes = sum(sz for _, _, _, sz in meta)
        self.assertLessEqual(total_bytes, 48 * 1024)
        for _, w, h, _ in meta:
            self.assertGreaterEqual(w, 16)
            self.assertGreaterEqual(h, 16)
            self.assertEqual(w & (w - 1), 0)
            self.assertEqual(h & (h - 1), 0)

        with tempfile.TemporaryDirectory() as tmp:
            path = pathlib.Path(tmp) / "budget.sctex"
            path.write_bytes(blob)
            res = subprocess.run([str(C_VALIDATOR), "--sctx", str(path)], check=False, capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertIn("SCTX OK count=4", res.stdout)

    def test_u16_chunk_splitter_preserves_triangles(self) -> None:
        import cook_3ds

        # 10 independent triangles (30 unique vertices), split with max_verts=9 -> at least 4 subchunks.
        verts = [vif_mesh.MeshVertex(float(i), float(i * 2), 0.0) for i in range(30)]
        indices = list(range(30))
        big = vif_mesh.MeshChunk("big_stage", tex_index=1, bone_id=2, vertices=verts, indices=indices)
        parts = cook_3ds.split_chunk_u16(big, max_verts=9)
        self.assertGreaterEqual(len(parts), 4)
        total_tris = 0
        for part in parts:
            self.assertLessEqual(len(part.vertices), 9)
            self.assertEqual(len(part.indices) % 3, 0)
            for idx in part.indices:
                self.assertLess(idx, len(part.vertices))
            total_tris += len(part.indices) // 3
        self.assertEqual(total_tris, 10)

    def test_cook_all_sim_ids_and_batch_audio(self) -> None:
        import cook_audio

        ids = cooker.sim_roster_file_ids([0, 8], [0, 1])
        # Common battle SE, all menu/story/training/charref archives, battle scripts, auxiliary BtlObj props,
        # stage 0 & 8 SE, and fighter 0, 1 + transform 2 EN/JP voice banks.
        for expected in (
            0x14A, 0x1C4, 0x1C5, 0x1C6, 0x1CC, 0x1CD, 0x1CE, 0x1D0, 0x194, 0x195, 0x196, 0x197,
            0x1D1, 0x1D8, 0x1D9, 0x1DB, 0x1DC, 0x1DD,
            0x1FF, 0x2F8, 0x3CE, 0x3FD, 0x3FE, 0x401,
            0x0D1C, 0x0D2E, 0x0D47, 0x14E + 0, 0x14E + 8, 0xBDA + 0, 0xBDA + 1, 0xBDA + 2,
        ):
            self.assertIn(expected, ids)

        bank_raw = cook_audio.build_synthetic_vag_bank(sample_rate=22050)
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = pathlib.Path(tmp)
            sim_p1 = tmp_path / "sim" / "pzs3us1"
            sim_p1.mkdir(parents=True)
            for fid in (0x14A, 0x14E + 0, 0xC7B + 0, 0xC7B + 1, 0xBDA + 0, 0xBDA + 1):
                _, idx = cooker.map_file_id(fid)
                (sim_p1 / f"{idx:05d}.bin").write_bytes(bank_raw)

            out_dir = tmp_path / "out"
            banks, total_bytes = cooker.cook_roster_audio(
                tmp_path / "sim", out_dir, stage_ids=[0], fighter_ids=[0, 1], dst_rate=22050, highpass_hz=120.0
            )
            self.assertEqual(banks, 6)
            self.assertGreater(total_bytes, 0)
            for fname in (
                "sfx_common.scaud", "sfx_stage_00.scaud",
                "sfx_voice_000.scaud", "sfx_voice_001.scaud",
                "sfx_voice_jp_000.scaud", "sfx_voice_jp_001.scaud",
            ):
                p = out_dir / fname
                self.assertTrue(p.is_file(), f"Missing {fname}")
                res = subprocess.run([str(C_VALIDATOR), "--scad", str(p)], check=False, capture_output=True, text=True)
                self.assertEqual(res.returncode, 0, res.stderr)

            out_en = tmp_path / "out_en_only"
            banks_en, _ = cooker.cook_roster_audio(
                tmp_path / "sim", out_en, stage_ids=[0], fighter_ids=[0, 1],
                dst_rate=22050, highpass_hz=120.0, include_jp_voices=False,
            )
            self.assertEqual(banks_en, 4)
            self.assertFalse((out_en / "sfx_voice_jp_000.scaud").exists())

    def test_stage_destructible_flags_preserved_in_scst(self) -> None:
        import cook_3ds

        verts = [
            vif_mesh.MeshVertex(0.0, 0.0, 0.0),
            vif_mesh.MeshVertex(1.0, 0.0, 0.0),
            vif_mesh.MeshVertex(0.0, 1.0, 0.0),
        ]
        # Static (variant=0), obj 0 intact ((0+1)<<1 | 0 = 2), obj 0 broken ((0+1)<<1 | 1 = 3).
        chunks = [
            vif_mesh.MeshChunk("grp2_t00", tex_index=0, bone_id=2, vertices=verts, indices=[0, 1, 2], variant=0),
            vif_mesh.MeshChunk("grp2_t00_d0002", tex_index=0, bone_id=2, vertices=verts, indices=[0, 1, 2], variant=2),
            vif_mesh.MeshChunk("grp2_t00_d0003", tex_index=0, bone_id=2, vertices=verts, indices=[0, 1, 2], variant=3),
        ]
        blob = cook_3ds.cook_scst(vif_mesh.ParsedModel(kind="stage", chunks=chunks))
        hdr_flags = struct.unpack_from("<H", blob, 6)[0]
        self.assertEqual(hdr_flags, cook_3ds.SC_STG_FLAG_DESTRUCT_TAGS)
        mesh_base = cooker.SC_HEADER_STRUCT.size + cook_3ds.SC_STAGE_HEADER.size
        flags = [struct.unpack_from("<H", blob, mesh_base + i * cook_3ds.SC_STAGE_MESH.size + 6)[0] for i in range(3)]
        self.assertEqual(sorted(flags), [0, 2, 3])

    def test_parse_stage_model_extracts_destructible_tags(self) -> None:
        strip_qws = struct.pack(
            "<12I",
            1, 0x10000000, 0x0E, 0,
            0, 0, 6, 0,
            3, 0x302E4000, 0x412, 0,
        )
        vdata = bytearray()
        for x, y, z in [(0.0, 0.0, 0.0), (5.0, 0.0, 0.0), (5.0, 5.0, 0.0)]:
            vdata.extend(struct.pack("<4f", x, y, z, 1.0))
            vdata.extend(struct.pack("<4f", 128.0, 128.0, 128.0, 128.0))
            vdata.extend(struct.pack("<4f", 0.0, 0.0, 1.0, 0.0))
        b0 = struct.pack("<4I", (1 << 28) | 1, 0, 0x6C018000, 0x8005) + struct.pack("<4I", 0, 0, 0, 0x17000000)
        bw = list(struct.unpack("<48I", strip_qws + bytes(vdata)))
        b1 = struct.pack("<4I", (6 << 28) | 12, 0, 0x6C0C8000, bw[0]) + struct.pack("<48I", *bw[1:], 0x17000000)
        chain = b0 + b1

        # Layout: grp[0] @0x60, a1[0] @0x70, a2[0..2] @0x80, obj[0] @0xB0, part0/1 @0x100/0x110, mlist0/1 @0x120/0x124, chain @0x130.
        stg = bytearray(0x130 + len(chain))
        struct.pack_into("<II", stg, 0x18, 1, 0x60 // 4)
        struct.pack_into("<II", stg, 0x44, 1, 0xB0 // 4)
        struct.pack_into("<HHI", stg, 0x60, 0, 1, 0x70 // 4)
        struct.pack_into("<HHIII", stg, 0x70, 0, 3, 0x80 // 4, 0, 0)
        for vis_idx in range(3):
            struct.pack_into("<4I", stg, 0x80 + vis_idx * 16, vis_idx, 0, 0x130 // 4, 0)
        # obj[0]: parts[0] = intact (vis_idx=1), parts[1] = broken (vis_idx=2); vis_idx=0 stays static.
        struct.pack_into("<6I", stg, 0xB0 + 0x0C, 0x100 // 4, 0x110 // 4, 0, 0, 0, 0)
        struct.pack_into("<HHI", stg, 0x100, 1, 1, 0x120 // 4)
        struct.pack_into("<HHI", stg, 0x110, 1, 0, 0x124 // 4)
        struct.pack_into("<I", stg, 0x120, (0x80 + 16) // 4)
        struct.pack_into("<I", stg, 0x124, (0x80 + 32) // 4)
        stg[0x130:] = chain

        model = vif_mesh.parse_stage_model(bytes(stg))
        self.assertEqual(sorted(c.variant for c in model.chunks), [0, 2, 3])


if __name__ == "__main__":
    unittest.main()
