"""PS2 DMA/VIF parser for BT3 fighter pmdl (prog0) and stage StgRelocHdr (prog4) meshes."""

from __future__ import annotations

from dataclasses import dataclass, field
import math
import pathlib
import struct

from gs_tex import DecodedTexture, TexEntryInfo, decode_tex_file, parse_tex_file, write_png


# ---- DMA source-chain & VIF1 stream decoding ----

def extract_vif_words(buf: bytes, start_ofs: int, max_tags: int = 4096) -> list[int]:
    """Flatten a PS2 TTE=1 DMA source chain into a sequential list of 32-bit VIF words."""
    words: list[int] = []
    pos = start_ofs
    for _ in range(max_tags):
        if pos + 16 > len(buf):
            break
        tag_lo, tag_addr, vif0, vif1 = struct.unpack_from("<4I", buf, pos)
        qwc = tag_lo & 0xFFFF
        dma_id = (tag_lo >> 28) & 7

        words.append(vif0)
        words.append(vif1)
        payload_ofs = pos + 16
        payload_bytes = qwc * 16
        if payload_ofs + payload_bytes > len(buf):
            raise ValueError(f"Truncated DMA payload at 0x{pos:x}: need {payload_bytes} bytes")
        if qwc > 0:
            words.extend(struct.unpack_from(f"<{qwc * 4}I", buf, payload_ofs))

        if dma_id == 1:  # CNT: continue right after payload
            pos = payload_ofs + payload_bytes
        elif dma_id in (2, 5):  # NEXT / CALL (simple linear support for NEXT only)
            pos = tag_addr
        elif dma_id in (6, 7):  # RET / END
            break
        else:
            break
    return words


def _unpack_words(cmd: int, num: int, cl: int, wl: int) -> int:
    vn = (cmd >> 2) & 3
    vl = cmd & 3
    n = num if num else 256
    bits = 16 if (vn == 3 and vl == 3) else ((32 >> vl) * (vn + 1))
    if wl > cl and wl != 0:
        n = cl * (n // wl) + min(n % wl, cl)
    return (n * bits + 31) // 32


def _decode_unpack_qwords(cmd: int, num: int, imm: int, data_words: list[int]) -> list[tuple[int, int, int, int]]:
    vn = (cmd >> 2) & 3
    vl = cmd & 3
    usn = (imm >> 14) & 1
    n = num if num else 256
    comps = vn + 1
    raw = struct.pack(f"<{len(data_words)}I", *data_words)

    out: list[tuple[int, int, int, int]] = []
    if vn == 3 and vl == 0:
        for k in range(n):
            ofs = k * 16
            if ofs + 16 <= len(raw):
                out.append(struct.unpack_from("<4I", raw, ofs))
            else:
                out.append((0, 0, 0, 0))
        return out

    bit_size = 32 >> vl if vl < 3 else 16
    byte_size = bit_size // 8
    pos = 0
    for _ in range(n):
        vec = [0, 0, 0, 0]
        if vn == 3 and vl == 3:
            if pos + 2 <= len(raw):
                w = struct.unpack_from("<H", raw, pos)[0]
                vec = [(w & 31) << 3, ((w >> 5) & 31) << 3, ((w >> 10) & 31) << 3, ((w >> 15) & 1) << 7]
            pos += 2
        else:
            for c in range(comps):
                if pos + byte_size <= len(raw):
                    if byte_size == 4:
                        val = struct.unpack_from("<I", raw, pos)[0]
                    elif byte_size == 2:
                        val = struct.unpack_from("<H" if usn else "<h", raw, pos)[0] & 0xFFFFFFFF
                    else:
                        val = struct.unpack_from("<B" if usn else "<b", raw, pos)[0] & 0xFFFFFFFF
                    vec[c] = val
                pos += byte_size
            if vn == 0:
                vec[1] = vec[2] = vec[3] = vec[0]
        out.append((vec[0], vec[1], vec[2], vec[3]))
    return out


def run_vif_batches(vif_words: list[int]) -> list[dict[int, tuple[int, int, int, int]]]:
    """Execute minimal VIF1 UNPACK/MSCNT tracking and return one qword dict per MSCNT."""
    batches: list[dict[int, tuple[int, int, int, int]]] = []
    cur: dict[int, tuple[int, int, int, int]] = {}
    cl = 1
    wl = 1
    i = 0
    total = len(vif_words)
    while i < total:
        code = vif_words[i]
        i += 1
        cmd = (code >> 24) & 0x7F
        num = (code >> 16) & 0xFF
        imm = code & 0xFFFF

        if cmd in (0x00, 0x07, 0x10, 0x11, 0x13):  # NOP, MARK, FLUSHE, FLUSH, FLUSHA
            continue
        if cmd == 0x01:  # STCYCL
            cl = imm & 0xFF
            wl = (imm >> 8) & 0xFF
        elif cmd in (0x02, 0x03, 0x04, 0x05, 0x06):  # OFFSET, BASE, ITOP, STMOD, MSKPATH3
            continue
        elif cmd == 0x17:  # MSCNT: emit completed batch and swap buffer
            batches.append(cur)
            cur = {}
        elif cmd in (0x14, 0x15):  # MSCAL, MSCALF
            if cur:
                batches.append(cur)
                cur = {}
        elif cmd == 0x20:  # STMASK
            i += 1
        elif cmd in (0x30, 0x31):  # STROW, STCOL
            i += 4
        elif cmd == 0x4A:  # MPG
            cnt = (num if num else 256) * 2
            i += cnt
        elif cmd in (0x50, 0x51):  # DIRECT, DIRECTHL
            i += (imm if imm else 65536) * 4
        elif (cmd & 0x60) == 0x60:  # UNPACK
            nwords = _unpack_words(cmd, num, cl, wl)
            data = vif_words[i : i + nwords]
            i += nwords
            qwords = _decode_unpack_qwords(cmd, num, imm, data)
            addr = imm & 0x3FF
            for k, qw in enumerate(qwords):
                cur[addr + k] = qw
    return batches


def _qw_floats(qw: tuple[int, int, int, int]) -> tuple[float, float, float, float]:
    return struct.unpack("<4f", struct.pack("<4I", *qw))


# ---- Shared mesh data structures ----

@dataclass
class MeshVertex:
    px: float
    py: float
    pz: float
    nx: float = 0.0
    ny: float = 1.0
    nz: float = 0.0
    u: float = 0.0
    v: float = 0.0
    r: int = 255
    g: int = 255
    b: int = 255
    a: int = 255
    weight_a: float = 1.0


@dataclass
class MeshChunk:
    name: str
    tex_index: int
    bone_id: int
    vertices: list[MeshVertex] = field(default_factory=list)
    indices: list[int] = field(default_factory=list)  # Triangles (len % 3 == 0), u16-safe
    variant: int = 0  # 0 = default part, 1..8 = mouthA[variant - 1] swap for node 0x30


@dataclass
class BoneInfo:
    node_id: int
    parent_id: int
    pop: int
    enabled: int
    ofs_a: tuple[float, float, float, float]
    ofs_b: tuple[float, float, float, float]


@dataclass
class ParsedModel:
    kind: str  # "fighter" or "stage"
    chunks: list[MeshChunk]
    bones: list[BoneInfo] = field(default_factory=list)
    textures: list[DecodedTexture] = field(default_factory=list)
    bbox_min: tuple[float, float, float] = (0.0, 0.0, 0.0)
    bbox_max: tuple[float, float, float] = (0.0, 0.0, 0.0)
    nan_count: int = 0
    skipped_batches: int = 0


def triangulate_strip(count: int, base_vertex: int = 0) -> list[int]:
    """Convert a triangle strip of `count` vertices to CCW-consistent triangle indices."""
    tris: list[int] = []
    for i in range(2, count):
        if (i & 1) == 0:
            tris.extend((base_vertex + i - 2, base_vertex + i - 1, base_vertex + i))
        else:
            tris.extend((base_vertex + i - 1, base_vertex + i - 2, base_vertex + i))
    return tris


def _update_bounds(chunks: list[MeshChunk]) -> tuple[tuple[float, float, float], tuple[float, float, float], int]:
    min_x = min_y = min_z = math.inf
    max_x = max_y = max_z = -math.inf
    nan_count = 0
    for ch in chunks:
        for v in ch.vertices:
            if not (math.isfinite(v.px) and math.isfinite(v.py) and math.isfinite(v.pz)):
                nan_count += 1
                continue
            if v.px < min_x:
                min_x = v.px
            if v.py < min_y:
                min_y = v.py
            if v.pz < min_z:
                min_z = v.pz
            if v.px > max_x:
                max_x = v.px
            if v.py > max_y:
                max_y = v.py
            if v.pz > max_z:
                max_z = v.pz
    if not math.isfinite(min_x):
        return (0.0, 0.0, 0.0), (0.0, 0.0, 0.0), nan_count
    return (min_x, min_y, min_z), (max_x, max_y, max_z), nan_count


def _append_strip_chunk(
    chunks_by_key: dict[tuple[int, int, str], MeshChunk],
    key: tuple[int, int, str],
    verts: list[MeshVertex],
    skip_zero_area: bool = True,
    variant: int = 0,
) -> None:
    if len(verts) < 3:
        return
    tex_idx, bone_id, name = key
    chunk = chunks_by_key.get(key)
    if chunk is None or len(chunk.vertices) + len(verts) > 65535:
        if chunk is not None:
            # Split chunk to strictly enforce PICA200 u16 index limit.
            split_idx = 1
            while (tex_idx, bone_id, f"{name}_s{split_idx}") in chunks_by_key:
                split_idx += 1
            key = (tex_idx, bone_id, f"{name}_s{split_idx}")
        chunk = MeshChunk(name=key[2], tex_index=tex_idx, bone_id=bone_id, variant=variant)
        chunks_by_key[key] = chunk

    base = len(chunk.vertices)
    chunk.vertices.extend(verts)
    raw_tris = triangulate_strip(len(verts), base)
    if not skip_zero_area:
        chunk.indices.extend(raw_tris)
        return
    cv = chunk.vertices
    for ti in range(0, len(raw_tris), 3):
        a, b, c = raw_tris[ti], raw_tris[ti + 1], raw_tris[ti + 2]
        va, vb, vc = cv[a], cv[b], cv[c]
        if (va.px, va.py, va.pz) == (vb.px, vb.py, vb.pz):
            continue
        if (vb.px, vb.py, vb.pz) == (vc.px, vc.py, vc.pz):
            continue
        if (va.px, va.py, va.pz) == (vc.px, vc.py, vc.pz):
            continue
        chunk.indices.extend((a, b, c))


# ---- Fighter pmdl (VU1 program 0) ----

def _resolve_tex_index(
    tbp_rel: int,
    cbp_rel: int,
    tex_entries: list[TexEntryInfo] | None,
    tex_first: int,
    tex_count: int,
) -> int:
    if not tex_entries:
        return 0
    end = min(len(tex_entries), tex_first + tex_count) if tex_count > 0 else len(tex_entries)
    for i in range(tex_first, end):
        e = tex_entries[i]
        if e.tbp_ofs == tbp_rel and e.cbp_ofs == cbp_rel:
            return e.index
    for i in range(tex_first, end):
        if tex_entries[i].tbp_ofs == tbp_rel:
            return tex_entries[i].index
    return tex_first if tex_first < len(tex_entries) else 0


def parse_fighter_pmdl(
    pmdl_bytes: bytes,
    tex_file_bytes: bytes | None = None,
    mouth_chains: dict[int, bytes] | None = None,
) -> ParsedModel:
    """Parse a BT3 fighter `pmdl` file (VU1 prog0 strips + optional seam section)."""
    if len(pmdl_bytes) < 0x80 or pmdl_bytes[:4] != b"pmdl":
        raise ValueError("Invalid pmdl header magic")

    tex_first, tex_count = struct.unpack_from("<BB", pmdl_bytes, 0x4E)
    mesh_ofs, seam_ofs = struct.unpack_from("<ii", pmdl_bytes, 0x6C)

    tex_entries = parse_tex_file(tex_file_bytes, 0) if tex_file_bytes is not None else None
    decoded_tex = decode_tex_file(tex_file_bytes, 0) if tex_file_bytes is not None else []

    # First pass: walk skeleton + enabled parts, gather raw prog0 batches and compute min TBP/CBP.
    bones: list[BoneInfo] = []
    part_batches: list[tuple[int, list[dict[int, tuple[int, int, int, int]]]]] = []
    bone_stack: list[int] = []
    min_tbp = 0x7FFFFFFF
    min_cbp = 0x7FFFFFFF
    skipped = 0

    pos = mesh_ofs
    while 0 <= pos and pos + 0x60 <= len(pmdl_bytes):
        nxt, pop, last, enabled, node_id, _flags, _u0e = struct.unpack_from("<i6H", pmdl_bytes, pos)
        ofs_a = struct.unpack_from("<4f", pmdl_bytes, pos + 0x10)
        ofs_b = struct.unpack_from("<4f", pmdl_bytes, pos + 0x20)
        parent_id = bone_stack[-1] if bone_stack else -1
        bones.append(BoneInfo(node_id=node_id, parent_id=parent_id, pop=pop, enabled=enabled, ofs_a=ofs_a, ofs_b=ofs_b))

        if enabled:
            vif_words = extract_vif_words(pmdl_bytes, pos + 0x60)
            batches = run_vif_batches(vif_words)
            for b in batches:
                if 1 in b and 3 in b:
                    t0_lo, t0_hi = b[1][0], b[1][1]
                    tbp = t0_lo & 0x3FFF
                    cbp = (t0_hi >> 5) & 0x3FFF
                    if tbp < min_tbp:
                        min_tbp = tbp
                    if cbp < min_cbp:
                        min_cbp = cbp
            part_batches.append((node_id, batches))

        bone_stack.append(node_id)
        for _ in range(pop):
            if bone_stack:
                bone_stack.pop()
        if last or nxt <= 0:
            break
        pos += nxt

    if min_tbp == 0x7FFFFFFF:
        min_tbp = 0
    if min_cbp == 0x7FFFFFFF:
        min_cbp = 0

    chunks_by_key: dict[tuple[int, int, str], MeshChunk] = {}

    def _emit_batches(node_id: int, batches: list[dict[int, tuple[int, int, int, int]]], variant: int) -> None:
        nonlocal skipped
        for b in batches:
            if 1 not in b or 3 not in b:
                skipped += 1
                continue
            vcount = b[3][0] & 0x7FFF
            if vcount < 3:
                skipped += 1
                continue
            t0_lo, t0_hi = b[1][0], b[1][1]
            tbp_rel = (t0_lo & 0x3FFF) - min_tbp
            cbp_rel = ((t0_hi >> 5) & 0x3FFF) - min_cbp
            tex_idx = _resolve_tex_index(tbp_rel, cbp_rel, tex_entries, tex_first, tex_count)

            verts: list[MeshVertex] = []
            valid = True
            for vi in range(vcount):
                p_qw = b.get(5 + vi * 3)
                n_qw = b.get(6 + vi * 3)
                uv_qw = b.get(7 + vi * 3)
                if p_qw is None or n_qw is None or uv_qw is None:
                    valid = False
                    break
                px, py, pz, pw = _qw_floats(p_qw)
                nx, ny, nz, _ = _qw_floats(n_qw)
                u, v, _, _ = _qw_floats(uv_qw)
                verts.append(MeshVertex(px=px, py=py, pz=pz, nx=nx, ny=ny, nz=nz, u=u, v=v, weight_a=pw))
            if not valid:
                skipped += 1
                continue
            cname = f"node_{node_id:02x}_t{tex_idx:02d}" if variant == 0 else f"node_{node_id:02x}_m{variant}_t{tex_idx:02d}"
            key = (tex_idx, node_id, cname)
            _append_strip_chunk(chunks_by_key, key, verts)
            chunks_by_key[key].variant = variant

    for node_id, batches in part_batches:
        _emit_batches(node_id, batches, 0)

    # Optional mouthA[0..7] VIF DMA chains (PAK spans 4..11) that replace node 0x30 during lip-sync.
    if mouth_chains:
        for shape_idx, chain_bytes in sorted(mouth_chains.items()):
            if not (0 <= shape_idx < 8) or len(chain_bytes) < 32:
                continue
            m_words = extract_vif_words(chain_bytes, 0)
            if not m_words:
                continue
            m_batches = run_vif_batches(m_words)
            if m_batches:
                _emit_batches(0x30, m_batches, shape_idx + 1)

    # Optional seam section (ObjSeamSec: vtx stride 0x70, tri stride 0x20).
    if seam_ofs > 0 and seam_ofs + 16 <= len(pmdl_bytes):
        vc, tc, vo, to = struct.unpack_from("<4i", pmdl_bytes, seam_ofs)
        if vc > 0 and tc > 0 and vo + vc * 0x70 <= len(pmdl_bytes) and to + tc * 0x20 <= len(pmdl_bytes):
            seam_verts: list[MeshVertex] = []
            for vi in range(vc):
                vofs = vo + vi * 0x70
                px, py, pz, pw = struct.unpack_from("<4f", pmdl_bytes, vofs)
                nx, ny, nz = struct.unpack_from("<3f", pmdl_bytes, vofs + 0x10)
                u, v = struct.unpack_from("<2f", pmdl_bytes, vofs + 0x20)
                seam_verts.append(MeshVertex(px=px, py=py, pz=pz, nx=nx, ny=ny, nz=nz, u=u, v=v, weight_a=pw))
            tex0_base = struct.unpack_from("<Q", pmdl_bytes, to + 0x10)[0]
            tbp_rel = (tex0_base & 0x3FFF) - min_tbp
            cbp_rel = ((tex0_base >> 37) & 0x3FFF) - min_cbp
            tex_idx = _resolve_tex_index(tbp_rel, cbp_rel, tex_entries, tex_first, tex_count)
            seam_chunk = MeshChunk(name=f"seam_t{tex_idx:02d}", tex_index=tex_idx, bone_id=0, vertices=seam_verts)
            for ti in range(tc):
                i0, i1, i2 = struct.unpack_from("<3i", pmdl_bytes, to + ti * 0x20)
                if 0 <= i0 < vc and 0 <= i1 < vc and 0 <= i2 < vc:
                    seam_chunk.indices.extend((i0, i1, i2))
            chunks_by_key[(tex_idx, 0, seam_chunk.name)] = seam_chunk

    chunks = list(chunks_by_key.values())
    bmin, bmax, nan_count = _update_bounds(chunks)
    return ParsedModel(
        kind="fighter",
        chunks=chunks,
        bones=bones,
        textures=decoded_tex,
        bbox_min=bmin,
        bbox_max=bmax,
        nan_count=nan_count,
        skipped_batches=skipped,
    )


# ---- Stage StgRelocHdr (VU1 program 4) ----

def parse_stage_model(stg_bytes: bytes) -> ParsedModel:
    """Parse a BT3 stage model file (StgRelocHdr groups using VU1 prog4 strips)."""
    if len(stg_bytes) < 0x60:
        raise ValueError("Stage buffer too small")

    group_count, mdl_ofs_words = struct.unpack_from("<II", stg_bytes, 0x18)
    tex_ofs_words = struct.unpack_from("<i", stg_bytes, 0x54)[0]
    mdl_base = mdl_ofs_words * 4
    if mdl_base + group_count * 8 > len(stg_bytes):
        raise ValueError("Stage group table out of bounds")

    decoded_tex: list[DecodedTexture] = []
    if tex_ofs_words > 0 and tex_ofs_words * 4 + 8 <= len(stg_bytes):
        # Stage TexFile word offsets are relative to the start of `stg_bytes`.
        decoded_tex = decode_tex_file(stg_bytes, tex_ofs_words * 4)

    # Map destructible object visIdx -> ((obj_idx + 1) << 1) | is_broken so intact and ruined
    # meshes stay in separate chunks and toggle cleanly with gBtlStage->objs[oi].state.
    dyn_vis: dict[int, int] = {}
    obj_count, obj_ofs_words = struct.unpack_from("<II", stg_bytes, 0x44)
    obj_base = obj_ofs_words * 4
    if obj_count > 0 and obj_base > 0 and obj_base + obj_count * 0x50 <= len(stg_bytes):
        for oi in range(obj_count):
            parts_ofs = struct.unpack_from("<6I", stg_bytes, obj_base + oi * 0x50 + 0x0C)
            for slot, p_words in enumerate(parts_ofs):
                p_ofs = p_words * 4
                if p_words == 0 or p_ofs + 8 > len(stg_bytes):
                    continue
                m_count, _p_flags, m_list_words = struct.unpack_from("<HHI", stg_bytes, p_ofs)
                m_list_ofs = m_list_words * 4
                if m_list_words == 0 or m_list_ofs + m_count * 4 > len(stg_bytes):
                    continue
                tag = ((oi + 1) << 1) | (slot & 1)
                for mi in range(m_count):
                    mesh_words = struct.unpack_from("<I", stg_bytes, m_list_ofs + mi * 4)[0]
                    mesh_ofs = mesh_words * 4
                    if mesh_words != 0 and mesh_ofs + 2 <= len(stg_bytes):
                        vis_idx = struct.unpack_from("<H", stg_bytes, mesh_ofs)[0]
                        dyn_vis[vis_idx] = tag

    chunks_by_key: dict[tuple[int, int, str], MeshChunk] = {}
    skipped = 0

    for gi in range(group_count):
        _u00, a1_count, a1_ofs_words = struct.unpack_from("<HHI", stg_bytes, mdl_base + gi * 8)
        a1_base = a1_ofs_words * 4
        if a1_count == 0 or a1_base + a1_count * 16 > len(stg_bytes):
            continue
        # Group 6 uses VU1 prog7 (debris with node transform); handled separately in Phase 1B.
        if gi == 6:
            skipped += a1_count
            continue

        for j in range(a1_count):
            tex_id, a2_count, a2_ofs_words, _opt, _u0c = struct.unpack_from("<HHIII", stg_bytes, a1_base + j * 16)
            a2_base = a2_ofs_words * 4
            if a2_count == 0 or a2_base + a2_count * 16 > len(stg_bytes):
                continue
            for k in range(a2_count):
                u0, _u1, chain_ofs_words, _mtx_ofs_words = struct.unpack_from("<4I", stg_bytes, a2_base + k * 16)
                vis_flag = dyn_vis.get(u0 & 0xFFFF, 0)
                chain_ofs = chain_ofs_words * 4
                if chain_ofs == 0 or chain_ofs + 16 > len(stg_bytes):
                    skipped += 1
                    continue
                vif_words = extract_vif_words(stg_bytes, chain_ofs)
                batches = run_vif_batches(vif_words)
                if len(batches) < 2:
                    skipped += 1
                    continue
                # Batch 0 is the 1-qw object fan GIF tag header; subsequent batches are prog4 strips.
                for b in batches[1:]:
                    if 2 not in b:
                        skipped += 1
                        continue
                    vcount = b[2][0] & 0x7FFF
                    if vcount < 3:
                        skipped += 1
                        continue
                    verts: list[MeshVertex] = []
                    valid = True
                    for vi in range(vcount):
                        p_qw = b.get(3 + vi * 3)
                        c_qw = b.get(4 + vi * 3)
                        uv_qw = b.get(5 + vi * 3)
                        if p_qw is None or c_qw is None or uv_qw is None:
                            valid = False
                            break
                        px, py, pz, _ = _qw_floats(p_qw)
                        cr, cg, cb, ca = _qw_floats(c_qw)
                        u, v, _, _ = _qw_floats(uv_qw)
                        verts.append(
                            MeshVertex(
                                px=px,
                                py=py,
                                pz=pz,
                                u=u,
                                v=v,
                                r=max(0, min(255, int(cr * 2.0) if cr <= 128.0 else int(cr))),
                                g=max(0, min(255, int(cg * 2.0) if cg <= 128.0 else int(cg))),
                                b=max(0, min(255, int(cb * 2.0) if cb <= 128.0 else int(cb))),
                                a=max(0, min(255, int(ca * 2.0) if ca <= 128.0 else int(ca))),
                            )
                        )
                    if not valid:
                        skipped += 1
                        continue
                    cname = f"grp{gi}_t{tex_id:02d}" if vis_flag == 0 else f"grp{gi}_t{tex_id:02d}_d{vis_flag:04x}"
                    _append_strip_chunk(chunks_by_key, (tex_id, gi, cname), verts, variant=vis_flag)

    chunks = list(chunks_by_key.values())
    bmin, bmax, nan_count = _update_bounds(chunks)
    return ParsedModel(
        kind="stage",
        chunks=chunks,
        bones=[],
        textures=decoded_tex,
        bbox_min=bmin,
        bbox_max=bmax,
        nan_count=nan_count,
        skipped_batches=skipped,
    )


# ---- Wavefront OBJ + MTL + PNG exporter ----

def export_model_to_obj(model: ParsedModel, out_dir: pathlib.Path, stem: str) -> tuple[pathlib.Path, pathlib.Path]:
    """Export a ParsedModel to Wavefront .obj, .mtl, and tex_XX.png files for PC visual checks."""
    out_dir.mkdir(parents=True, exist_ok=True)
    tex_by_idx: dict[int, str] = {}
    for tex in model.textures:
        fname = f"tex_{tex.info.index:02d}.png"
        write_png(tex.rgba, tex.width, tex.height, out_dir / fname)
        tex_by_idx[tex.info.index] = fname

    mtl_path = out_dir / f"{stem}.mtl"
    obj_path = out_dir / f"{stem}.obj"

    mtl_lines = ["# Generated by 3ds-SparkingComet cooker (visual verification export)"]
    used_tex = sorted({ch.tex_index for ch in model.chunks})
    for tid in used_tex:
        mtl_lines.append(f"\nnewmtl mat_{tid:02d}")
        mtl_lines.append("Kd 1.0 1.0 1.0")
        if tid in tex_by_idx:
            mtl_lines.append(f"map_Kd {tex_by_idx[tid]}")
    mtl_path.write_text("\n".join(mtl_lines) + "\n", encoding="utf-8")

    obj_lines = [
        "# Generated by 3ds-SparkingComet cooker (visual verification export)",
        f"mtllib {mtl_path.name}",
    ]
    v_base = 1
    for ch in model.chunks:
        if not ch.indices:
            continue
        obj_lines.append(f"\ng {ch.name}")
        obj_lines.append(f"usemtl mat_{ch.tex_index:02d}")
        for v in ch.vertices:
            obj_lines.append(f"v {v.px:.5f} {v.py:.5f} {v.pz:.5f}")
            # PS2 V runs 0=top..1=bottom; OBJ V runs 0=bottom..1=top.
            obj_lines.append(f"vt {v.u:.5f} {1.0 - v.v:.5f}")
            obj_lines.append(f"vn {v.nx:.5f} {v.ny:.5f} {v.nz:.5f}")
        for i in range(0, len(ch.indices), 3):
            a = v_base + ch.indices[i]
            b = v_base + ch.indices[i + 1]
            c = v_base + ch.indices[i + 2]
            obj_lines.append(f"f {a}/{a}/{a} {b}/{b}/{b} {c}/{c}/{c}")
        v_base += len(ch.vertices)

    obj_path.write_text("\n".join(obj_lines) + "\n", encoding="utf-8")
    return obj_path, mtl_path
