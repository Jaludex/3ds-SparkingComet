"""Offline 3DS PICA200 asset packer emitting SCTX, SCMD, and SCST binaries."""

from __future__ import annotations

from dataclasses import replace
import pathlib
import shutil
import struct
import subprocess
import tempfile

import cooker
import gs_tex
import vif_mesh

SC_TEX_ETC1 = 0
SC_TEX_ETC1A4 = 1
SC_TEX_RGBA4444 = 2
SC_TEX_RGBA5551 = 3
SC_TEX_RGBA8 = 4

SC_LAYER_SKY = 0
SC_LAYER_OPAQUE = 1
SC_LAYER_ALPHATEST = 2
SC_LAYER_BLEND = 3

SC_TEX_HEADER = struct.Struct("<4I")          # 16 B
SC_TEX_ENTRY = struct.Struct("<HHHHIIII")     # 24 B
SC_FIGHTER_HEADER = struct.Struct("<8I")      # 32 B
SC_FIGHTER_BONE = struct.Struct("<hhHH4f4fII")  # 48 B
SC_FIGHTER_PART = struct.Struct("<HHHHIIII")  # 24 B
SC_FIGHTER_VERTEX = struct.Struct("<3f2f3bB") # 24 B
SC_STAGE_HEADER = struct.Struct("<8I")        # 32 B
SC_STAGE_MESH = struct.Struct("<HHHHIIII")    # 24 B
SC_STAGE_VERTEX = struct.Struct("<3f2f4B")    # 24 B


def _align_up(val: int, align: int) -> int:
    return (val + (align - 1)) & ~(align - 1)


def _clamp_s8(val: float) -> int:
    q = int(round(val * 127.0))
    return -127 if q < -127 else (127 if q > 127 else q)


def _clamp_u8(val: float) -> int:
    q = int(round(val * 255.0))
    return 0 if q < 0 else (255 if q > 255 else q)


def _ps2_to_pica_vec(x: float, y: float, z: float) -> tuple[float, float, float]:
    # 180-deg rotation around X: det=+1 (preserves CCW winding), flips PS2 Y-down to Y-up.
    return (x, -y, -z)


def _find_tex3ds() -> str | None:
    import sys

    bases = [pathlib.Path(sys.executable).resolve().parent, pathlib.Path(__file__).resolve().parent.parent]
    if hasattr(sys, "_MEIPASS"):
        bases.insert(0, pathlib.Path(sys._MEIPASS))  # type: ignore[attr-defined]
    exe_names = ["tex3ds.exe", "tex3ds"] if sys.platform == "win32" else ["tex3ds"]
    for b in bases:
        for sub in ("bin", "_internal/bin"):
            for exe in exe_names:
                cand = b / sub / exe
                if cand.is_file():
                    return str(cand)
    found = shutil.which("tex3ds")
    if found:
        return found
    default = pathlib.Path("/opt/devkitpro/tools/bin/tex3ds")
    return str(default) if default.is_file() else None


def _downsample_rgba(rgba: bytes, w: int, h: int, max_w: int = 256, max_h: int = 256) -> tuple[bytes, int, int]:
    cur = rgba
    while w > max_w and w > 8:
        nw = w // 2
        nxt = bytearray(nw * h * 4)
        for y in range(h):
            row_in = y * w * 4
            row_out = y * nw * 4
            for x in range(nw):
                i0 = row_in + (x * 2) * 4
                i1 = i0 + 4
                o = row_out + x * 4
                for c in range(4):
                    nxt[o + c] = (cur[i0 + c] + cur[i1 + c]) >> 1
        cur = bytes(nxt)
        w = nw
    while h > max_h and h > 8:
        nh = h // 2
        nxt = bytearray(w * nh * 4)
        for y in range(nh):
            r0 = (y * 2) * w * 4
            r1 = (y * 2 + 1) * w * 4
            ro = y * w * 4
            for x in range(w * 4):
                nxt[ro + x] = (cur[r0 + x] + cur[r1 + x]) >> 1
        cur = bytes(nxt)
        h = nh
    return cur, w, h


def _nearest_pow2(dim: int, min_dim: int = 8, max_dim: int = 256) -> int:
    val = min_dim
    while val < dim and val < max_dim:
        val <<= 1
    if val > max_dim:
        val = max_dim
    return val


def _resize_rgba_nearest(rgba: bytes, src_w: int, src_h: int, dst_w: int, dst_h: int) -> bytes:
    out = bytearray(dst_w * dst_h * 4)
    for y in range(dst_h):
        sy = (y * src_h) // dst_h
        row_src = sy * src_w * 4
        row_dst = y * dst_w * 4
        for x in range(dst_w):
            sx = (x * src_w) // dst_w
            si = row_src + sx * 4
            di = row_dst + x * 4
            out[di : di + 4] = rgba[si : si + 4]
    return bytes(out)


def _normalize_pow2_rgba(rgba: bytes, w: int, h: int, max_w: int = 256, max_h: int = 256) -> tuple[bytes, int, int]:
    """Ensure RGBA texture dimensions are powers of two in [8, max_w] x [8, max_h] for PICA200."""
    is_pow2_w = w >= 8 and (w & (w - 1)) == 0
    is_pow2_h = h >= 8 and (h & (h - 1)) == 0
    if is_pow2_w and is_pow2_h:
        return _downsample_rgba(rgba, w, h, max_w=max_w, max_h=max_h)
    tw = _nearest_pow2(max(1, w), min_dim=8, max_dim=max_w)
    th = _nearest_pow2(max(1, h), min_dim=8, max_dim=max_h)
    return _resize_rgba_nearest(rgba, max(1, w), max(1, h), tw, th), tw, th


def _estimate_pica_tex_bytes(w: int, h: int, has_alpha: bool, use_tex3ds: bool) -> int:
    if not use_tex3ds or w < 32 or h < 32:
        return w * h * 2  # RGBA4444
    return w * h if has_alpha else (w * h) // 2  # ETC1A4 vs ETC1


def prune_unused_textures(
    textures: list[gs_tex.DecodedTexture],
    chunks: list[vif_mesh.MeshChunk],
) -> list[gs_tex.DecodedTexture]:
    """Keep only textures referenced by active (non-empty) mesh chunks."""
    used_indices = {ch.tex_index for ch in chunks if ch.indices}
    if not used_indices:
        return list(textures)
    return [t for t in textures if t.info.index in used_indices]


def split_chunk_u16(chunk: vif_mesh.MeshChunk, max_verts: int = 65535) -> list[vif_mesh.MeshChunk]:
    """Split a triangle mesh chunk exceeding PICA200's u16 index limit into u16-safe subchunks."""
    if not chunk.indices or len(chunk.vertices) <= max_verts:
        return [chunk]
    if max_verts < 3:
        raise ValueError(f"max_verts must be >= 3, got {max_verts}")

    out: list[vif_mesh.MeshChunk] = []
    cur_verts: list[vif_mesh.MeshVertex] = []
    cur_indices: list[int] = []
    remap: dict[int, int] = {}

    def flush() -> None:
        if cur_indices:
            part_idx = len(out)
            out.append(
                vif_mesh.MeshChunk(
                    name=f"{chunk.name}_p{part_idx}",
                    tex_index=chunk.tex_index,
                    bone_id=chunk.bone_id,
                    vertices=list(cur_verts),
                    indices=list(cur_indices),
                    variant=chunk.variant,
                )
            )
            cur_verts.clear()
            cur_indices.clear()
            remap.clear()

    tri_count = len(chunk.indices) // 3
    for t in range(tri_count):
        i0, i1, i2 = chunk.indices[t * 3 : t * 3 + 3]
        needed = sum(1 for idx in {i0, i1, i2} if idx not in remap)
        if len(cur_verts) + needed > max_verts:
            flush()
        for idx in (i0, i1, i2):
            mapped = remap.get(idx)
            if mapped is None:
                mapped = len(cur_verts)
                remap[idx] = mapped
                cur_verts.append(chunk.vertices[idx])
            cur_indices.append(mapped)

    flush()
    return out


def _encode_rgba4_raw(rgba: bytes, w: int, h: int) -> bytes:
    """Fallback pure-Python RGBA4444 encoder (for CI host tests without tex3ds)."""
    out = bytearray(w * h * 2)
    # Minimal 8x8 tile layout matching PICA200 RGBA4444 ordering (flipped V for OpenGL convention).
    morton_lut = [0] * 64
    for i in range(64):
        x = (i & 1) | ((i & 4) >> 1) | ((i & 16) >> 2)
        y = ((i & 2) >> 1) | ((i & 8) >> 2) | ((i & 32) >> 3)
        morton_lut[i] = y * 8 + x
    pos = 0
    for ty in range(0, h, 8):
        for tx in range(0, w, 8):
            for m in morton_lut:
                mx = m & 7
                my = m >> 3
                sy = h - 1 - (ty + my)
                sx = tx + mx
                idx = (sy * w + sx) * 4
                r = rgba[idx] >> 4
                g = rgba[idx + 1] >> 4
                b = rgba[idx + 2] >> 4
                a = rgba[idx + 3] >> 4
                val = (r << 12) | (g << 8) | (b << 4) | a
                struct.pack_into("<H", out, pos, val)
                pos += 2
    return bytes(out)


def _encode_with_tex3ds(tex3ds_exe: str, rgba: bytes, w: int, h: int, fmt_name: str, expected_bytes: int) -> bytes:
    with tempfile.TemporaryDirectory() as tmp:
        td = pathlib.Path(tmp)
        png_path = td / "in.png"
        out_path = td / "out.bin"
        gs_tex.write_png(rgba, w, h, png_path)
        cmd = [tex3ds_exe, "-r", "-z", "none", "-f", fmt_name]
        if fmt_name in ("etc1", "etc1a4"):
            cmd.extend(["-q", "medium"])
        cmd.extend(["-o", str(out_path), str(png_path)])
        subprocess.run(
            cmd,
            check=True,
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.PIPE,
            env=cooker.clean_subprocess_env(),
            **cooker.subprocess_hidden_kwargs(),
        )
        raw = out_path.read_bytes()
    # tex3ds -r -z none prepends a 4-byte fake compression header (type 0x00 + 24-bit LE size).
    if len(raw) == expected_bytes + 4 and raw[0] == 0x00:
        return raw[4:]
    if len(raw) != expected_bytes:
        raise ValueError(f"Unexpected tex3ds {fmt_name} size for {w}x{h}: got {len(raw)}, expected {expected_bytes}")
    return raw


def cook_sctx(
    textures: list[gs_tex.DecodedTexture],
    max_w: int = 256,
    max_h: int = 256,
    use_tex3ds: bool = True,
    vram_budget_bytes: int | None = None,
) -> tuple[bytes, list[tuple[int, int, int, int]]]:
    """Pack decoded textures into an SCTX binary. Returns (blob, [(src_idx, w, h, size), ...]).

    When `vram_budget_bytes` is set and estimated texture data exceeds the budget,
    progressively halves the largest textures (down to 32x32) to stay inside Old 3DS VRAM limits.
    """
    tex3ds_exe = _find_tex3ds() if use_tex3ds else None
    has_tex3ds = tex3ds_exe is not None
    count = len(textures)
    table_end = _align_up(SC_TEX_HEADER.size + count * SC_TEX_ENTRY.size, 16)

    prepared: list[list[object]] = []
    for tex in textures:
        rgba, w, h = _normalize_pow2_rgba(tex.rgba, tex.width, tex.height, max_w=max_w, max_h=max_h)
        has_alpha = any(rgba[i + 3] < 250 for i in range(0, len(rgba), 4))
        prepared.append([tex.info.index, rgba, w, h, has_alpha])

    # Adaptive VRAM budget enforcement: shrink largest textures first until within budget.
    if vram_budget_bytes is not None and vram_budget_bytes > 0 and prepared:
        min_shrink_dim = 32 if has_tex3ds else 16
        while True:
            est_total = sum(
                _estimate_pica_tex_bytes(int(item[2]), int(item[3]), bool(item[4]), has_tex3ds)
                for item in prepared
            )
            if est_total <= vram_budget_bytes:
                break
            # Find largest texture that can still be halved cleanly without falling below min_shrink_dim.
            best_idx = -1
            best_bytes = 0
            for idx, item in enumerate(prepared):
                w = int(item[2])
                h = int(item[3])
                if w <= min_shrink_dim and h <= min_shrink_dim:
                    continue
                sz = _estimate_pica_tex_bytes(w, h, bool(item[4]), has_tex3ds)
                if sz > best_bytes:
                    best_bytes = sz
                    best_idx = idx
            if best_idx < 0:
                break
            item = prepared[best_idx]
            w = int(item[2])
            h = int(item[3])
            target_w = w // 2 if (w >= h and w > min_shrink_dim) else w
            target_h = h // 2 if (h > w and h > min_shrink_dim) else (h // 2 if target_w == w and h > min_shrink_dim else h)
            new_rgba, nw, nh = _downsample_rgba(bytes(item[1]), w, h, max_w=target_w, max_h=target_h)
            item[1] = new_rgba
            item[2] = nw
            item[3] = nh
            item[4] = any(new_rgba[i + 3] < 250 for i in range(0, len(new_rgba), 4))

    entry_blobs: list[bytes] = []
    data_chunks = bytearray()
    meta: list[tuple[int, int, int, int]] = []
    cur_ofs = table_end

    for item in prepared:
        src_index = int(item[0])
        rgba = bytes(item[1])
        w = int(item[2])
        h = int(item[3])
        has_alpha = bool(item[4])
        flags = 1 if has_alpha else 0

        if tex3ds_exe is not None:
            if w < 32 or h < 32:
                sc_fmt = SC_TEX_RGBA4444
                raw = _encode_with_tex3ds(tex3ds_exe, rgba, w, h, "rgba4", w * h * 2)
            elif has_alpha:
                sc_fmt = SC_TEX_ETC1A4
                raw = _encode_with_tex3ds(tex3ds_exe, rgba, w, h, "etc1a4", w * h)
            else:
                sc_fmt = SC_TEX_ETC1
                raw = _encode_with_tex3ds(tex3ds_exe, rgba, w, h, "etc1", (w * h) // 2)
        else:
            sc_fmt = SC_TEX_RGBA4444
            raw = _encode_rgba4_raw(rgba, w, h)

        pad = _align_up(cur_ofs, 16) - cur_ofs
        if pad:
            data_chunks.extend(b"\x00" * pad)
            cur_ofs += pad
        entry_blobs.append(
            SC_TEX_ENTRY.pack(src_index, w, h, sc_fmt, cur_ofs, len(raw), flags, 0)
        )
        data_chunks.extend(raw)
        cur_ofs += len(raw)
        meta.append((src_index, w, h, len(raw)))

    header_pad = b"\x00" * (table_end - (SC_TEX_HEADER.size + count * SC_TEX_ENTRY.size))
    payload = SC_TEX_HEADER.pack(count, 0, 0, 0) + b"".join(entry_blobs) + header_pad + bytes(data_chunks)
    return cooker.pack_sc_blob(b"SCTX", payload), meta


def cook_scmd(model: vif_mesh.ParsedModel) -> bytes:
    """Pack a parsed fighter model into an ARMv6K-safe SCMD binary."""
    bone_map: dict[int, int] = {}
    bone_bytes = bytearray()
    for idx, b in enumerate(model.bones):
        bone_map[b.node_id] = idx
        ax, ay, az = _ps2_to_pica_vec(b.ofs_a[0], b.ofs_a[1], b.ofs_a[2])
        bx, by, bz = _ps2_to_pica_vec(b.ofs_b[0], b.ofs_b[1], b.ofs_b[2])
        bone_bytes.extend(
            SC_FIGHTER_BONE.pack(
                b.node_id,
                b.parent_id,
                b.pop,
                1 if b.enabled else 0,
                ax, ay, az, b.ofs_a[3],
                bx, by, bz, b.ofs_b[3],
                0, 0,
            )
        )

    part_bytes = bytearray()
    vert_bytes = bytearray()
    idx_bytes = bytearray()
    vert_count = 0
    idx_count = 0
    part_count = 0

    for raw_ch in model.chunks:
        if not raw_ch.indices:
            continue
        for ch in split_chunk_u16(raw_ch):
            vbase = vert_count
            iofs = idx_count
            bidx = bone_map.get(ch.bone_id, 0)
            for v in ch.vertices:
                px, py, pz = _ps2_to_pica_vec(v.px, v.py, v.pz)
                nx, ny, nz = _ps2_to_pica_vec(v.nx, v.ny, v.nz)
                vert_bytes.extend(
                    SC_FIGHTER_VERTEX.pack(
                        px, py, pz,
                        v.u, -v.v,
                        _clamp_s8(nx), _clamp_s8(ny), _clamp_s8(nz),
                        _clamp_u8(v.weight_a),
                    )
                )
            vert_count += len(ch.vertices)
            idx_bytes.extend(struct.pack(f"<{len(ch.indices)}H", *ch.indices))
            idx_count += len(ch.indices)
            part_bytes.extend(SC_FIGHTER_PART.pack(bidx, ch.tex_index, ch.variant, 0, iofs, len(ch.indices), vbase, 0))
            part_count += 1

    bones_ofs = SC_FIGHTER_HEADER.size
    parts_ofs = bones_ofs + len(bone_bytes)
    verts_ofs = parts_ofs + len(part_bytes)
    indices_ofs = verts_ofs + len(vert_bytes)
    idx_pad = b"\x00" * (_align_up(len(idx_bytes), 4) - len(idx_bytes))

    hdr = SC_FIGHTER_HEADER.pack(
        len(model.bones), part_count, vert_count, idx_count,
        bones_ofs, parts_ofs, verts_ofs, indices_ofs,
    )
    payload = hdr + bytes(bone_bytes) + bytes(part_bytes) + bytes(vert_bytes) + bytes(idx_bytes) + idx_pad
    return cooker.pack_sc_blob(b"SCMD", payload)


def _stage_group_to_layer(group_id: int, tex_has_alpha: bool = False) -> int:
    if group_id in (0, 1):
        return SC_LAYER_SKY
    if group_id in (3, 4, 5):
        return SC_LAYER_BLEND
    if group_id == 2 and tex_has_alpha:
        return SC_LAYER_ALPHATEST
    return SC_LAYER_OPAQUE


SC_STG_FLAG_DESTRUCT_TAGS = 1 << 0  # ScHeader.flags: ScStageMesh.flags carries destructible obj tags


def cook_scst(model: vif_mesh.ParsedModel) -> bytes:
    """Pack a parsed stage model into an ARMv6K-safe SCST binary sorted by (layer, group_id, tex_index)."""
    alpha_tex_ids = {
        t.info.index
        for t in model.textures
        if any(t.rgba[i + 3] < 250 for i in range(0, len(t.rgba), 4))
    }
    active: list[vif_mesh.MeshChunk] = []
    for raw_ch in model.chunks:
        if raw_ch.indices:
            active.extend(split_chunk_u16(raw_ch))
    active.sort(
        key=lambda ch: (
            _stage_group_to_layer(ch.bone_id, ch.tex_index in alpha_tex_ids),
            ch.bone_id,
            ch.tex_index,
            ch.name,
        )
    )

    mesh_bytes = bytearray()
    vert_bytes = bytearray()
    idx_bytes = bytearray()
    vert_count = 0
    idx_count = 0
    groups_seen = set()

    for ch in active:
        gid = ch.bone_id
        groups_seen.add(gid)
        layer = _stage_group_to_layer(gid, ch.tex_index in alpha_tex_ids)
        vbase = vert_count
        iofs = idx_count
        for v in ch.vertices:
            px, py, pz = _ps2_to_pica_vec(v.px, v.py, v.pz)
            vert_bytes.extend(
                SC_STAGE_VERTEX.pack(px, py, pz, v.u, -v.v, v.r, v.g, v.b, v.a)
            )
        vert_count += len(ch.vertices)
        idx_bytes.extend(struct.pack(f"<{len(ch.indices)}H", *ch.indices))
        idx_count += len(ch.indices)
        mesh_bytes.extend(SC_STAGE_MESH.pack(gid, ch.tex_index, layer, ch.variant, iofs, len(ch.indices), vbase, 0))

    meshes_ofs = SC_STAGE_HEADER.size
    verts_ofs = meshes_ofs + len(mesh_bytes)
    indices_ofs = verts_ofs + len(vert_bytes)
    idx_pad = b"\x00" * (_align_up(len(idx_bytes), 4) - len(idx_bytes))

    hdr = SC_STAGE_HEADER.pack(
        len(groups_seen), len(active), vert_count, idx_count,
        meshes_ofs, verts_ofs, indices_ofs, 0,
    )
    payload = hdr + bytes(mesh_bytes) + bytes(vert_bytes) + bytes(idx_bytes) + idx_pad
    return cooker.pack_sc_blob(b"SCST", payload, flags=SC_STG_FLAG_DESTRUCT_TAGS)


# Curated v0.1.0 roster (matching src/sc_menu.c base fighters + in-battle transformations) and stages.
CURATED_STAGES: tuple[int, ...] = (0, 1, 2, 4, 6, 7, 8)
FULL_STAGES: tuple[int, ...] = tuple(range(35))
CURATED_FIGHTERS: tuple[int, ...] = (
    0, 1, 2,           # Goku (Early), Goku (Mid), SSJ Goku (Mid)
    13,                # Kid Gohan
    22,                # Piccolo (Early)
    25,                # Krillin
    29, 30,            # Vegeta (Scouter), Great Ape Vegeta
    39, 40,            # Trunks (Sword), SSJ Trunks (Sword)
    91, 92, 93, 94, 95, # Frieza 1st / 2nd / 3rd / Final / Full Power
    107, 108,          # Cell (Perfect), Super Perfect Cell
)
FULL_FIGHTERS: tuple[int, ...] = tuple(range(161))

# Old 3DS VRAM safety budgets: top RGBA8+D24S8 + bottom RGBA8 ~= 1050 KiB; 6 MiB total (two 3 MiB banks).
DEFAULT_STAGE_TEX_BUDGET_KB = 1536
DEFAULT_FIGHTER_TEX_BUDGET_KB = 256
OLD_3DS_FRAMEBUFFER_VRAM_KB = 1050
OLD_3DS_VRAM_KILL_GATE_KB = 5632  # 5.5 MiB


def cook_roster(
    iso_path: pathlib.Path,
    out_dir: pathlib.Path,
    stage_ids: list[int],
    fighter_ids: list[int],
    extracted_dir: pathlib.Path | None = None,
    force: bool = False,
    prune_unused: bool = True,
    stage_tex_budget_kb: int = DEFAULT_STAGE_TEX_BUDGET_KB,
    fighter_tex_budget_kb: int = DEFAULT_FIGHTER_TEX_BUDGET_KB,
) -> dict[str, int]:
    """Cook multiple stages and fighters with texture pruning and Old 3DS VRAM budget enforcement."""
    out_dir.mkdir(parents=True, exist_ok=True)
    stats: dict[str, int] = {
        "total_tex_bytes": 0,
        "total_geo_bytes": 0,
        "worst_stage_tex_bytes": 0,
        "worst_fighter_tex_bytes": 0,
        "pruned_textures": 0,
    }
    stage_budget = stage_tex_budget_kb * 1024 if stage_tex_budget_kb > 0 else None
    fighter_budget = fighter_tex_budget_kb * 1024 if fighter_tex_budget_kb > 0 else None

    with cooker.DiscReader(iso_path, extracted_dir=extracted_dir, force=force) as reader:
        for stage_id in stage_ids:
            s_fid = 0x0171 + stage_id
            s_pak, _ = reader.read_file_id(s_fid)
            s_spans = cooker.parse_pak(s_pak)
            stg_bytes = s_pak[s_spans[0][0] : s_spans[0][0] + s_spans[0][1]]
            stg_model = vif_mesh.parse_stage_model(stg_bytes)
            stg_blob = cook_scst(stg_model)
            tex_list = prune_unused_textures(stg_model.textures, stg_model.chunks) if prune_unused else stg_model.textures
            pruned = len(stg_model.textures) - len(tex_list)
            stats["pruned_textures"] += pruned
            stg_tex_blob, stg_tmeta = cook_sctx(
                tex_list, max_w=256, max_h=256, vram_budget_bytes=stage_budget
            )
            stg_stem = f"stage_{stage_id:02d}"
            (out_dir / f"{stg_stem}.scstg").write_bytes(stg_blob)
            (out_dir / f"{stg_stem}.sctex").write_bytes(stg_tex_blob)
            stg_tex_bytes = sum(sz for _, _, _, sz in stg_tmeta)
            stats["total_tex_bytes"] += stg_tex_bytes
            stats["total_geo_bytes"] += len(stg_blob)
            if stg_tex_bytes > stats["worst_stage_tex_bytes"]:
                stats["worst_stage_tex_bytes"] = stg_tex_bytes
            print(
                f"{stg_stem}: geo={len(stg_blob) // 1024} KiB, tex={stg_tex_bytes // 1024} KiB "
                f"({len(stg_tmeta)} tex, pruned={pruned}, raw stage subfile={len(stg_bytes) // 1024} KiB -> "
                f"non-geo est={(len(s_pak) - len(stg_bytes)) // 1024} KiB)"
            )

        # Also cook Character Reference 3D viewer backdrop stage (file_id 0x197 -> stage_chrview.scstg/.sctex).
        for aux_fid, aux_name in (
            (0x0197, "stage_chrview"),
            (0x0194, "stage_shen_0"),
            (0x0195, "stage_shen_1"),
            (0x0196, "stage_shen_2"),
        ):
            try:
                cv_pak, _ = reader.read_file_id(aux_fid)
                cv_spans = cooker.parse_pak(cv_pak)
                cv_bytes = cv_pak[cv_spans[0][0] : cv_spans[0][0] + cv_spans[0][1]]
                cv_model = vif_mesh.parse_stage_model(cv_bytes)
                cv_blob = cook_scst(cv_model)
                cv_tex_list = prune_unused_textures(cv_model.textures, cv_model.chunks) if prune_unused else cv_model.textures
                cv_tex_blob, cv_tmeta = cook_sctx(
                    cv_tex_list, max_w=256, max_h=256, vram_budget_bytes=stage_budget
                )
                (out_dir / f"{aux_name}.scstg").write_bytes(cv_blob)
                (out_dir / f"{aux_name}.sctex").write_bytes(cv_tex_blob)
                print(f"{aux_name}: geo={len(cv_blob) // 1024} KiB, tex={sum(sz for _, _, _, sz in cv_tmeta) // 1024} KiB ({len(cv_tmeta)} tex)")
            except Exception as exc:
                print(f"Warning: skipped {aux_name} (0x{aux_fid:X}): {exc}")

        def _extract_face_extras(pak_data: bytes, spans: list[tuple[int, int]]) -> tuple[dict[int, bytes], list[gs_tex.DecodedTexture]]:
            # BObjFile_GetEntry is 1-based (btl_obj_anim.c:2307-2317); parse_pak() returns 0-based spans:
            #   mouthA[0..7] -> entries 4..11 (spans 3..10)
            #   eyes         -> entry 0xD     (span 12)
            #   mouthB[4..7] -> entries 0xE..0x11 (spans 13..16)
            m_chains: dict[int, bytes] = {}
            for mi in range(8):
                if 3 + mi < len(spans):
                    m_ofs, m_sz = spans[3 + mi]
                    if m_sz >= 32:
                        m_chains[mi] = pak_data[m_ofs : m_ofs + m_sz]
            extra_texs: list[gs_tex.DecodedTexture] = []
            # Eye blink / expression textures (PAK span 12 -> src_index 0xF000 + ei)
            if 12 < len(spans) and spans[12][1] >= 16:
                try:
                    e_ofs, e_sz = spans[12]
                    for ei, et in enumerate(gs_tex.decode_tex_file(pak_data[e_ofs : e_ofs + e_sz])):
                        extra_texs.append(replace(et, info=replace(et.info, index=0xF000 + ei)))
                except Exception as exc:
                    print(f"Warning: failed decoding eye textures (span 12): {exc}")
            # Alternate face textures mouthB[4..7] (PAK spans 13..16 -> src_index 0xF100 + shape)
            for bi in range(4):
                sidx = 13 + bi
                if sidx < len(spans) and spans[sidx][1] >= 16:
                    try:
                        b_ofs, b_sz = spans[sidx]
                        b_texs = gs_tex.decode_tex_file(pak_data[b_ofs : b_ofs + b_sz])
                        if b_texs:
                            bt = b_texs[0]
                            extra_texs.append(replace(bt, info=replace(bt.info, index=0xF100 + (4 + bi))))
                    except Exception as exc:
                        print(f"Warning: failed decoding mouthB[{4 + bi}] (span {sidx}): {exc}")
            return m_chains, extra_texs

        for cid in fighter_ids:
            f_fid = 0x0590 + cid * 10
            f_pak, _ = reader.read_file_id(f_fid)
            f_spans = cooker.parse_pak(f_pak)
            pmdl = f_pak[f_spans[2][0] : f_spans[2][0] + f_spans[2][1]]
            tex_bytes = f_pak[f_spans[11][0] : f_spans[11][0] + f_spans[11][1]]
            f_mouths, f_face_texs = _extract_face_extras(f_pak, f_spans)
            f_model = vif_mesh.parse_fighter_pmdl(pmdl, tex_bytes, mouth_chains=f_mouths)
            f_blob = cook_scmd(f_model)
            tex_list = prune_unused_textures(f_model.textures, f_model.chunks) if prune_unused else list(f_model.textures)
            pruned = len(f_model.textures) - len(tex_list)
            tex_list.extend(f_face_texs)
            stats["pruned_textures"] += pruned
            f_tex_blob, f_tmeta = cook_sctx(
                tex_list, max_w=256, max_h=256, vram_budget_bytes=fighter_budget
            )
            f_stem = f"fighter_{cid:03d}"
            (out_dir / f"{f_stem}.scmdl").write_bytes(f_blob)
            (out_dir / f"{f_stem}.sctex").write_bytes(f_tex_blob)
            # Also cook authentic BT3 battle HUD portraits from fighter PAK span[0]
            # (2 textures, 64x64 each: index 0 = P1 left-side, index 1 = P2 right-side, RGBA4444 = 16 KiB).
            try:
                face_ofs, face_sz = f_spans[0]
                face_texs = gs_tex.decode_tex_file(f_pak[face_ofs : face_ofs + face_sz])
                if len(face_texs) >= 2:
                    port_blob, _ = cook_sctx(face_texs[:2], max_w=64, max_h=64, use_tex3ds=False)
                    (out_dir / f"portrait_{cid:03d}.sctex").write_bytes(port_blob)
            except Exception as exc:
                print(f"Warning: could not cook portrait_{cid:03d}.sctex ({exc})")
            f_tex_bytes = sum(sz for _, _, _, sz in f_tmeta)
            stats["total_tex_bytes"] += f_tex_bytes
            stats["total_geo_bytes"] += len(f_blob)
            if f_tex_bytes > stats["worst_fighter_tex_bytes"]:
                stats["worst_fighter_tex_bytes"] = f_tex_bytes
            print(
                f"{f_stem}: geo={len(f_blob) // 1024} KiB, tex={f_tex_bytes // 1024} KiB "
                f"({len(f_tmeta)} tex, pruned={pruned})"
            )
            # Cook alternate costumes (costume 1..3) when present in the disc AFS so CharSel's Costume picker works.
            for costume in (1, 2, 3):
                c_fid = 0x0590 + cid * 10 + costume
                try:
                    c_pak, _ = reader.read_file_id(c_fid)
                    if len(c_pak) < 64:
                        continue
                    c_spans = cooker.parse_pak(c_pak)
                    if len(c_spans) <= 11 or c_spans[2][1] == 0 or c_spans[11][1] == 0:
                        continue
                    c_pmdl = c_pak[c_spans[2][0] : c_spans[2][0] + c_spans[2][1]]
                    c_tex_bytes = c_pak[c_spans[11][0] : c_spans[11][0] + c_spans[11][1]]
                    c_mouths, c_face_texs = _extract_face_extras(c_pak, c_spans)
                    c_model = vif_mesh.parse_fighter_pmdl(c_pmdl, c_tex_bytes, mouth_chains=c_mouths)
                    if not c_model.chunks:
                        continue
                    c_blob = cook_scmd(c_model)
                    c_tex_list = prune_unused_textures(c_model.textures, c_model.chunks) if prune_unused else list(c_model.textures)
                    c_tex_list.extend(c_face_texs)
                    c_tex_blob, c_tmeta = cook_sctx(
                        c_tex_list, max_w=256, max_h=256, vram_budget_bytes=fighter_budget
                    )
                    c_stem = f"fighter_{cid:03d}_c{costume}"
                    (out_dir / f"{c_stem}.scmdl").write_bytes(c_blob)
                    (out_dir / f"{c_stem}.sctex").write_bytes(c_tex_blob)
                    c_tex_sz = sum(sz for _, _, _, sz in c_tmeta)
                    if c_tex_sz > stats["worst_fighter_tex_bytes"]:
                        stats["worst_fighter_tex_bytes"] = c_tex_sz
                except (ValueError, OSError, struct.error, IndexError) as exc:
                    print(f"Warning: skipping fighter_{cid:03d}_c{costume}: {exc}")
                    continue

    worst_match_vram_kb = (
        OLD_3DS_FRAMEBUFFER_VRAM_KB
        + (stats["worst_stage_tex_bytes"] // 1024)
        + 2 * (stats["worst_fighter_tex_bytes"] // 1024)
    )
    stats["worst_match_vram_kb"] = worst_match_vram_kb
    print(
        f"Total cooked footprint: geo={stats['total_geo_bytes'] // 1024} KiB, "
        f"tex={stats['total_tex_bytes'] // 1024} KiB (pruned {stats['pruned_textures']} unused textures)"
    )
    print(
        f"Old 3DS worst-case match VRAM: {worst_match_vram_kb} KiB "
        f"({worst_match_vram_kb / 1024.0:.2f} MiB / 5.50 MiB budget) -> "
        f"{'PASS' if worst_match_vram_kb < OLD_3DS_VRAM_KILL_GATE_KB else 'EXCEEDS'}"
    )
    return stats


def cook_hud_sheets(
    iso_path: pathlib.Path | None,
    out_dir: pathlib.Path,
    extracted_dir: pathlib.Path | None = None,
    force: bool = False,
) -> dict[str, int]:
    """Cook original BT3 HUD sprite sheets (0x0006 -> hud_res{0..3}.sctex + 0x0005 FontIcon -> hud_icons.sctex) in crisp RGBA4444."""
    out_dir.mkdir(parents=True, exist_ok=True)
    # Mapping from hud_a.c:324-340: res[0]=sub[0] (Gauge/Timer/Team), res[1]=sub[3] (Notice),
    # res[2]=sub[4] (Combo), res[3]=sub[1] (HudPrompt rings/arrows/glows).
    sheet_specs = (
        (0, 0, "hud_res0.sctex", 256, 256),
        (1, 3, "hud_res1.sctex", 256, 64),
        (2, 4, "hud_res2.sctex", 256, 256),
        (3, 1, "hud_res3.sctex", 64, 64),
    )
    stats: dict[str, int] = {"total_bytes": 0, "sheet_count": 0}
    with cooker.DiscReader(iso_path, extracted_dir=extracted_dir, force=force) as reader:
        hud_pak, _ = reader.read_file_id(0x0006)
        spans = cooker.parse_pak(hud_pak)
        for res_idx, sub_idx, fname, max_w, max_h in sheet_specs:
            ofs, sz = spans[sub_idx]
            texs = gs_tex.decode_tex_file(hud_pak[ofs : ofs + sz], include_palette_variants=True)
            blob, meta = cook_sctx(texs, max_w=max_w, max_h=max_h, use_tex3ds=False)
            (out_dir / fname).write_bytes(blob)
            tex_bytes = sum(s for _, _, _, s in meta)
            stats["total_bytes"] += tex_bytes
            stats["sheet_count"] += 1
            print(f"{fname} (res[{res_idx}]): {len(meta)} tex, {tex_bytes // 1024} KiB RGBA4444")
        # FontIcon button sheet used by HudPrompt & menus (col_c_b.c:471: boot[8] -> fid=5 span[7]).
        # Keep universal symbols #00..#07 (+, /, (, ), arrows) from ISO and overlay custom Old 3DS button PNGs (#08..#27).
        boot_pak, _ = reader.read_file_id(0x0005)
        boot_spans = cooker.parse_pak(boot_pak)
        if len(boot_spans) > 7 and boot_spans[7][1] > 0:
            import dataclasses
            from PIL import Image

            i_ofs, i_sz = boot_spans[7]
            icon_texs = gs_tex.decode_tex_file(boot_pak[i_ofs : i_ofs + i_sz], include_palette_variants=True)
            import cook_cia

            btn_dir = cook_cia.runtime_base_dir() / "assets" / "buttons_3ds"
            replaced = 0
            if btn_dir.is_dir():
                for idx, tex in enumerate(icon_texs):
                    matches = sorted(btn_dir.glob(f"fonticon_{idx:02d}_*.png"))
                    if not matches:
                        continue
                    im = Image.open(matches[0]).convert("RGBA")
                    if im.size != (tex.width, tex.height):
                        raise ValueError(
                            f"3DS button icon {matches[0].name} has size {im.size}, expected {(tex.width, tex.height)}"
                        )
                    icon_texs[idx] = dataclasses.replace(tex, rgba=im.tobytes())
                    replaced += 1
            i_blob, i_meta = cook_sctx(icon_texs, max_w=64, max_h=64, use_tex3ds=False)
            (out_dir / "hud_icons.sctex").write_bytes(i_blob)
            i_bytes = sum(s for _, _, _, s in i_meta)
            stats["total_bytes"] += i_bytes
            stats["sheet_count"] += 1
            print(f"hud_icons.sctex (FontIcon): {len(i_meta)} tex ({replaced} 3DS buttons), {i_bytes // 1024} KiB RGBA4444")
    print(f"Total BT3 HUD VRAM footprint: {stats['total_bytes'] // 1024} KiB")
    return stats


def cook_vfx_assets(
    iso_path: pathlib.Path | None,
    out_dir: pathlib.Path,
    extracted_dir: pathlib.Path | None = None,
    force: bool = False,
) -> dict[str, int]:
    """Cook authentic BT3 aura flame & spark textures (0x0003 / 00002.bin -> aura_vfx.sctex)."""
    import dataclasses

    out_dir.mkdir(parents=True, exist_ok=True)
    aura_texs = []
    with cooker.DiscReader(iso_path, extracted_dir=extracted_dir, force=force) as reader:
        common_pak, _ = reader.read_file_id(3)
        spans = cooker.parse_pak(common_pak)
        if len(spans) <= 2:
            raise ValueError(f"Expected >= 3 spans in common effect pack (fid=3), got {len(spans)}")
        # BtlScene_GetCommonEntry(3) -> span[2] (aura flame sheets, re-indexed 0..1)
        f_ofs, f_sz = spans[2]
        flame_texs = gs_tex.decode_tex_file(common_pak[f_ofs : f_ofs + f_sz])
        for i, tex in enumerate(flame_texs[:2]):
            aura_texs.append(dataclasses.replace(tex, info=dataclasses.replace(tex.info, index=i)))
        # BtlScene_GetCommonEntry(2) -> span[1] (aura spark sheet, re-indexed 2)
        s_ofs, s_sz = spans[1]
        spark_texs = gs_tex.decode_tex_file(common_pak[s_ofs : s_ofs + s_sz])
        if spark_texs:
            aura_texs.append(dataclasses.replace(spark_texs[0], info=dataclasses.replace(spark_texs[0].info, index=2)))
    blob, meta = cook_sctx(aura_texs, max_w=64, max_h=64, use_tex3ds=False)
    (out_dir / "aura_vfx.sctex").write_bytes(blob)
    total_bytes = sum(s for _, _, _, s in meta)
    print(f"aura_vfx.sctex: {len(meta)} tex, {total_bytes // 1024} KiB RGBA4444")
    return {"total_bytes": total_bytes, "tex_count": len(meta)}


def cook_btl_objects(
    iso_path: pathlib.Path | None,
    out_dir: pathlib.Path,
    extracted_dir: pathlib.Path | None = None,
    force: bool = False,
    obj_ids: list[int] | tuple[int, ...] | range = range(0x100, 0x12C),
    vram_budget_bytes: int = 256 * 1024,
) -> dict[str, int]:
    """Cook auxiliary BTL_FILE_OBJECT 3D props (0x0D1C..0x0D47) to btlobj_XXX.scmdl/.sctex."""
    out_dir.mkdir(parents=True, exist_ok=True)
    cooked_count = 0
    total_geo_bytes = 0
    total_tex_bytes = 0
    worst_tex_bytes = 0
    with cooker.DiscReader(iso_path, extracted_dir=extracted_dir, force=force) as reader:
        for obj_id in obj_ids:
            fid = 0xC1C + int(obj_id)
            try:
                pak_data, _ = reader.read_file_id(fid)
                if len(pak_data) < 64:
                    continue
                spans = cooker.parse_pak(pak_data)
                if len(spans) <= 11 or spans[2][1] == 0 or spans[11][1] == 0:
                    continue
                pmdl = pak_data[spans[2][0] : spans[2][0] + spans[2][1]]
                tex_bytes = pak_data[spans[11][0] : spans[11][0] + spans[11][1]]
                model = vif_mesh.parse_fighter_pmdl(pmdl, tex_bytes)
                if not model.chunks:
                    continue
            except Exception:
                continue
            geo_blob = cook_scmd(model)
            tex_list = prune_unused_textures(model.textures, model.chunks)
            tex_blob, tmeta = cook_sctx(
                tex_list, max_w=128, max_h=128, vram_budget_bytes=vram_budget_bytes
            )
            stem = f"btlobj_{int(obj_id):03x}"
            (out_dir / f"{stem}.scmdl").write_bytes(geo_blob)
            (out_dir / f"{stem}.sctex").write_bytes(tex_blob)
            t_bytes = sum(sz for _, _, _, sz in tmeta)
            cooked_count += 1
            total_geo_bytes += len(geo_blob)
            total_tex_bytes += t_bytes
            if t_bytes > worst_tex_bytes:
                worst_tex_bytes = t_bytes
    print(
        f"Cooked {cooked_count} auxiliary BtlObj props: "
        f"geo={total_geo_bytes // 1024} KiB, tex={total_tex_bytes // 1024} KiB, "
        f"worst_vram={worst_tex_bytes // 1024} KiB"
    )
    return {
        "cooked_count": cooked_count,
        "total_geo_bytes": total_geo_bytes,
        "total_tex_bytes": total_tex_bytes,
        "worst_tex_bytes": worst_tex_bytes,
    }


def cook_vertical_slice(
    iso_path: pathlib.Path,
    out_dir: pathlib.Path,
    stage_id: int,
    fighter_ids: list[int],
    extracted_dir: pathlib.Path | None = None,
    force: bool = False,
    prune_unused: bool = True,
    stage_tex_budget_kb: int = DEFAULT_STAGE_TEX_BUDGET_KB,
    fighter_tex_budget_kb: int = DEFAULT_FIGHTER_TEX_BUDGET_KB,
) -> dict[str, int]:
    """Cook one stage and selected fighters into 3DS-ready .scstg/.scmdl/.sctex files."""
    return cook_roster(
        iso_path=iso_path,
        out_dir=out_dir,
        stage_ids=[stage_id],
        fighter_ids=fighter_ids,
        extracted_dir=extracted_dir,
        force=force,
        prune_unused=prune_unused,
        stage_tex_budget_kb=stage_tex_budget_kb,
        fighter_tex_budget_kb=fighter_tex_budget_kb,
    )
