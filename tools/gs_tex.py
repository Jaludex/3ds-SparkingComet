"""PS2 Graphics Synthesizer (GS) TexFile decoder and pure-stdlib PNG writer."""

from __future__ import annotations

from dataclasses import dataclass, replace
import pathlib
import struct
import zlib

# ---- Hardware GS VRAM address swizzle tables (4 MiB local memory) ----

_K_BLOCK32 = (
    (0, 1, 4, 5, 16, 17, 20, 21),
    (2, 3, 6, 7, 18, 19, 22, 23),
    (8, 9, 12, 13, 24, 25, 28, 29),
    (10, 11, 14, 15, 26, 27, 30, 31),
)
_K_BLOCK16 = (
    (0, 2, 8, 10),
    (1, 3, 9, 11),
    (4, 6, 12, 14),
    (5, 7, 13, 15),
    (16, 18, 24, 26),
    (17, 19, 25, 27),
    (20, 22, 28, 30),
    (21, 23, 29, 31),
)
_K_BLOCK16S = (
    (0, 2, 16, 18),
    (1, 3, 17, 19),
    (8, 10, 24, 26),
    (9, 11, 25, 27),
    (4, 6, 20, 22),
    (5, 7, 21, 23),
    (12, 14, 28, 30),
    (13, 15, 29, 31),
)
_K_COL32 = (
    (0, 1, 4, 5, 8, 9, 12, 13),
    (2, 3, 6, 7, 10, 11, 14, 15),
    (16, 17, 20, 21, 24, 25, 28, 29),
    (18, 19, 22, 23, 26, 27, 30, 31),
    (32, 33, 36, 37, 40, 41, 44, 45),
    (34, 35, 38, 39, 42, 43, 46, 47),
    (48, 49, 52, 53, 56, 57, 60, 61),
    (50, 51, 54, 55, 58, 59, 62, 63),
)
_K_COL16 = (
    (0, 2, 8, 10, 16, 18, 24, 26, 1, 3, 9, 11, 17, 19, 25, 27),
    (4, 6, 12, 14, 20, 22, 28, 30, 5, 7, 13, 15, 21, 23, 29, 31),
    (32, 34, 40, 42, 48, 50, 56, 58, 33, 35, 41, 43, 49, 51, 57, 59),
    (36, 38, 44, 46, 52, 54, 60, 62, 37, 39, 45, 47, 53, 55, 61, 63),
    (64, 66, 72, 74, 80, 82, 88, 90, 65, 67, 73, 75, 81, 83, 89, 91),
    (68, 70, 76, 78, 84, 86, 92, 94, 69, 71, 77, 79, 85, 87, 93, 95),
    (96, 98, 104, 106, 112, 114, 120, 122, 97, 99, 105, 107, 113, 115, 121, 123),
    (100, 102, 108, 110, 116, 118, 124, 126, 101, 103, 109, 111, 117, 119, 125, 127),
)
_K_COL8_FIRST = (
    (0, 4, 16, 20, 32, 36, 48, 52, 2, 6, 18, 22, 34, 38, 50, 54),
    (8, 12, 24, 28, 40, 44, 56, 60, 10, 14, 26, 30, 42, 46, 58, 62),
    (33, 37, 49, 53, 1, 5, 17, 21, 35, 39, 51, 55, 3, 7, 19, 23),
    (41, 45, 57, 61, 9, 13, 25, 29, 43, 47, 59, 63, 11, 15, 27, 31),
)
_K_COL4_FIRST = (
    (
        0, 8, 32, 40, 64, 72, 96, 104, 2, 10, 34, 42, 66, 74, 98, 106,
        4, 12, 36, 44, 68, 76, 100, 108, 6, 14, 38, 46, 70, 78, 102, 110,
    ),
    (
        16, 24, 48, 56, 80, 88, 112, 120, 18, 26, 50, 58, 82, 90, 114, 122,
        20, 28, 52, 60, 84, 92, 116, 124, 22, 30, 54, 62, 86, 94, 118, 126,
    ),
    (
        65, 73, 97, 105, 1, 9, 33, 41, 67, 75, 99, 107, 3, 11, 35, 43,
        69, 77, 101, 109, 5, 13, 37, 45, 71, 79, 103, 111, 7, 15, 39, 47,
    ),
    (
        81, 89, 113, 121, 17, 25, 49, 57, 83, 91, 115, 123, 19, 27, 51, 59,
        85, 93, 117, 125, 21, 29, 53, 61, 87, 95, 119, 127, 23, 31, 55, 63,
    ),
)


def _build_indexed_col_tables() -> tuple[list[list[int]], list[list[int]]]:
    col8 = [[0] * 16 for _ in range(16)]
    col4 = [[0] * 32 for _ in range(16)]
    for y in range(16):
        col = y >> 2
        row8 = _K_COL8_FIRST[y & 3]
        row4 = _K_COL4_FIRST[y & 3]
        for x in range(16):
            sx = (x ^ 4) if (col & 1) else x
            col8[y][x] = row8[sx] + col * 64
        for x in range(32):
            sx = (x ^ 4) if (col & 1) else x
            col4[y][x] = row4[sx] + col * 128
    return col8, col4


_COL8, _COL4 = _build_indexed_col_tables()

PSM_CT32 = 0x00
PSM_CT24 = 0x01
PSM_CT16 = 0x02
PSM_CT16S = 0x0A
PSM_T8 = 0x13
PSM_T4 = 0x14


def _psm_bits(psm: int) -> int:
    if (psm & 0x30) == 0x30:
        psm &= 0x0F
    if psm == PSM_CT32:
        return 32
    if psm == PSM_CT24:
        return 24
    if psm in (PSM_CT16, PSM_CT16S):
        return 16
    if psm in (PSM_T8, 0x1B):
        return 8
    if psm in (PSM_T4, 0x24, 0x2C):
        return 4
    return 32


def _expand_color_rgba(val: int, psm: int, scale_ps2_alpha: bool = True) -> tuple[int, int, int, int]:
    if (psm & 0x30) == 0x30:
        psm &= 0x0F
    if psm == PSM_CT32:
        r = val & 0xFF
        g = (val >> 8) & 0xFF
        b = (val >> 16) & 0xFF
        a = (val >> 24) & 0xFF
    elif psm == PSM_CT24:
        r = val & 0xFF
        g = (val >> 8) & 0xFF
        b = (val >> 16) & 0xFF
        a = 0x80
    else:
        r = (val & 0x1F) << 3
        g = ((val >> 5) & 0x1F) << 3
        b = ((val >> 10) & 0x1F) << 3
        a = 0x80 if (val & 0x8000) else 0x00

    if scale_ps2_alpha:
        a = 255 if a >= 0x80 else (a * 255 + 64) // 128
    return r, g, b, a


class GsVram:
    """Software model of PS2 GS 4 MiB local memory with exact page/block/column swizzling."""

    def __init__(self) -> None:
        self.mem = bytearray(4 * 1024 * 1024)

    def read_pixel(self, bp: int, bw: int, psm: int, x: int, y: int) -> int:
        if bw == 0:
            bw = 1
        zx = 0x18 if (psm & 0x30) == 0x30 else 0
        base_psm = psm & 0x0F if zx else psm
        mem = self.mem
        if base_psm in (PSM_CT16, PSM_CT16S):
            blk_tbl = _K_BLOCK16S if base_psm == PSM_CT16S else _K_BLOCK16
            a = ((bp + ((y >> 1) & ~0x1F) * bw + ((x >> 1) & ~0x1F) + (blk_tbl[(y >> 3) & 7][(x >> 4) & 3] ^ zx)) << 7) + _K_COL16[y & 7][x & 15]
            bofs = ((a >> 1) & 0xFFFFF) * 2
            return mem[bofs] | (mem[bofs + 1] << 8)
        if base_psm == PSM_T8:
            a = ((bp + ((y >> 1) & ~0x1F) * (bw >> 1) + ((x >> 2) & ~0x1F) + _K_BLOCK32[(y >> 4) & 3][(x >> 4) & 7]) << 8) + _COL8[y & 15][x & 15]
            return mem[a & 0x3FFFFF]
        if base_psm == PSM_T4:
            a = ((bp + ((y >> 2) & ~0x1F) * (bw >> 1) + ((x >> 2) & ~0x1F) + _K_BLOCK16[(y >> 4) & 7][(x >> 5) & 3]) << 9) + _COL4[y & 15][x & 31]
            byte = mem[(a >> 1) & 0x3FFFFF]
            return (byte >> 4) if (a & 1) else (byte & 0x0F)
        a = ((bp + (y & ~0x1F) * bw + ((x >> 1) & ~0x1F) + (_K_BLOCK32[(y >> 3) & 3][(x >> 3) & 7] ^ zx)) << 6) + _K_COL32[y & 7][x & 7]
        bofs = (a & 0xFFFFF) * 4
        val = struct.unpack_from("<I", mem, bofs)[0]
        if base_psm == PSM_CT24:
            return val & 0xFFFFFF
        return val

    def write_pixel(self, bp: int, bw: int, psm: int, x: int, y: int, val: int) -> None:
        if bw == 0:
            bw = 1
        zx = 0x18 if (psm & 0x30) == 0x30 else 0
        base_psm = psm & 0x0F if zx else psm
        mem = self.mem
        if base_psm in (PSM_CT16, PSM_CT16S):
            blk_tbl = _K_BLOCK16S if base_psm == PSM_CT16S else _K_BLOCK16
            a = ((bp + ((y >> 1) & ~0x1F) * bw + ((x >> 1) & ~0x1F) + (blk_tbl[(y >> 3) & 7][(x >> 4) & 3] ^ zx)) << 7) + _K_COL16[y & 7][x & 15]
            bofs = ((a >> 1) & 0xFFFFF) * 2
            mem[bofs] = val & 0xFF
            mem[bofs + 1] = (val >> 8) & 0xFF
            return
        if base_psm == PSM_T8:
            a = ((bp + ((y >> 1) & ~0x1F) * (bw >> 1) + ((x >> 2) & ~0x1F) + _K_BLOCK32[(y >> 4) & 3][(x >> 4) & 7]) << 8) + _COL8[y & 15][x & 15]
            mem[a & 0x3FFFFF] = val & 0xFF
            return
        if base_psm == PSM_T4:
            a = ((bp + ((y >> 2) & ~0x1F) * (bw >> 1) + ((x >> 2) & ~0x1F) + _K_BLOCK16[(y >> 4) & 7][(x >> 5) & 3]) << 9) + _COL4[y & 15][x & 31]
            bofs = (a >> 1) & 0x3FFFFF
            if a & 1:
                mem[bofs] = (mem[bofs] & 0x0F) | ((val & 0x0F) << 4)
            else:
                mem[bofs] = (mem[bofs] & 0xF0) | (val & 0x0F)
            return
        a = ((bp + (y & ~0x1F) * bw + ((x >> 1) & ~0x1F) + (_K_BLOCK32[(y >> 3) & 3][(x >> 3) & 7] ^ zx)) << 6) + _K_COL32[y & 7][x & 7]
        bofs = (a & 0xFFFFF) * 4
        if base_psm == PSM_CT24:
            val = (struct.unpack_from("<I", mem, bofs)[0] & 0xFF000000) | (val & 0xFFFFFF)
        struct.pack_into("<I", mem, bofs, val & 0xFFFFFFFF)

    def upload_gif_packet(self, packet: bytes, dbp: int, dbw: int, dpsm: int) -> None:
        """Parse a BT3 TexEntry GIF transfer packet (A+D TRXPOS/TRXREG + IMAGE) into VRAM."""
        if len(packet) < 0x60:
            raise ValueError(f"GIF upload packet too small: {len(packet)}")
        dsax = 0
        dsay = 0
        rrw = 0
        rrh = 0
        pos = 0x10  # Skip 16-byte DMA tag header present in BT3 TexEntry packets.
        if len(packet) >= 0x20:
            # Handle optional leading DMA tag vs raw GIF tag.
            lo0, hi0 = struct.unpack_from("<QQ", packet, 0)
            if ((lo0 >> 58) & 3) == 0 and (hi0 & 0xFF) == 0x0E and (lo0 & 0x7FFF) > 0:
                pos = 0

        data_ofs = -1
        data_qwc = 0
        while pos + 16 <= len(packet):
            tag_lo, tag_hi = struct.unpack_from("<QQ", packet, pos)
            pos += 16
            nloop = tag_lo & 0x7FFF
            flg = (tag_lo >> 58) & 3
            if flg == 0:  # PACKED (expect A+D regs)
                nreg = (tag_lo >> 60) & 0xF
                if nreg == 0:
                    nreg = 16
                for _ in range(nloop * nreg):
                    if pos + 16 > len(packet):
                        raise ValueError("Truncated A+D register block in GIF upload packet")
                    val, reg = struct.unpack_from("<QQ", packet, pos)
                    pos += 16
                    if (reg & 0xFF) == 0x51:  # TRXPOS
                        dsax = (val >> 32) & 0x7FF
                        dsay = (val >> 48) & 0x7FF
                    elif (reg & 0xFF) == 0x52:  # TRXREG
                        rrw = val & 0xFFF
                        rrh = (val >> 32) & 0xFFF
            elif flg == 2:  # IMAGE
                data_ofs = pos
                data_qwc = nloop
                break
            else:
                raise ValueError(f"Unsupported GIF tag FLG={flg} in texture upload packet")

        if data_ofs < 0 or rrw == 0 or rrh == 0:
            raise ValueError("Missing IMAGE data or TRXREG dimensions in GIF upload packet")
        raw_end = data_ofs + data_qwc * 16
        if raw_end > len(packet):
            raise ValueError(f"Truncated GIF IMAGE payload: need {raw_end}, have {len(packet)}")

        bits = _psm_bits(dpsm)
        raw = packet[data_ofs:raw_end]
        if bits == 32:
            idx = 0
            for y in range(rrh):
                for x in range(rrw):
                    if idx + 4 <= len(raw):
                        val = struct.unpack_from("<I", raw, idx)[0]
                        self.write_pixel(dbp, dbw, dpsm, dsax + x, dsay + y, val)
                    idx += 4
        elif bits == 16:
            idx = 0
            for y in range(rrh):
                for x in range(rrw):
                    if idx + 2 <= len(raw):
                        val = struct.unpack_from("<H", raw, idx)[0]
                        self.write_pixel(dbp, dbw, dpsm, dsax + x, dsay + y, val)
                    idx += 2
        elif bits == 8:
            idx = 0
            for y in range(rrh):
                for x in range(rrw):
                    if idx < len(raw):
                        self.write_pixel(dbp, dbw, dpsm, dsax + x, dsay + y, raw[idx])
                    idx += 1
        else:  # 4-bit
            bit_idx = 0
            for y in range(rrh):
                for x in range(rrw):
                    byte_i = bit_idx >> 1
                    if byte_i < len(raw):
                        val = (raw[byte_i] >> 4) if (bit_idx & 1) else (raw[byte_i] & 0x0F)
                        self.write_pixel(dbp, dbw, dpsm, dsax + x, dsay + y, val)
                    bit_idx += 1

    def read_rgba_texture(
        self,
        tbp: int,
        tbw: int,
        psm: int,
        width: int,
        height: int,
        cbp: int = 0,
        cpsm: int = PSM_CT32,
        csa: int = 0,
        scale_ps2_alpha: bool = True,
    ) -> bytes:
        """Read a texture back from VRAM into row-major RGBA8 bytes."""
        bits = _psm_bits(psm)
        out = bytearray(width * height * 4)
        palette: list[tuple[int, int, int, int]] | None = None
        if bits == 8:
            palette = []
            for idx in range(256):
                swiz = (idx & 0xE7) | ((idx & 8) << 1) | ((idx & 0x10) >> 1)
                raw = self.read_pixel(cbp, 1, cpsm, swiz & 15, swiz >> 4)
                palette.append(_expand_color_rgba(raw, cpsm, scale_ps2_alpha))
        elif bits == 4:
            palette = []
            csa_ofs = (csa & 0x0F) * 16
            for idx in range(16):
                if csa_ofs:
                    swiz = ((idx + csa_ofs) & 0xE7) | (((idx + csa_ofs) & 8) << 1) | (((idx + csa_ofs) & 0x10) >> 1)
                    raw = self.read_pixel(cbp, 1, cpsm, swiz & 15, swiz >> 4)
                else:
                    raw = self.read_pixel(cbp, 1, cpsm, idx & 7, idx >> 3)
                palette.append(_expand_color_rgba(raw, cpsm, scale_ps2_alpha))

        pos = 0
        for y in range(height):
            for x in range(width):
                c = self.read_pixel(tbp, tbw, psm, x, y)
                if palette is not None:
                    r, g, b, a = palette[c]
                else:
                    r, g, b, a = _expand_color_rgba(c, psm, scale_ps2_alpha)
                out[pos] = r
                out[pos + 1] = g
                out[pos + 2] = b
                out[pos + 3] = a
                pos += 4
        return bytes(out)


@dataclass(frozen=True)
class TexEntryInfo:
    index: int
    pix_ofs: int
    clut_ofs: int
    pix_size: int
    clut_size: int
    tbp_step: int
    cbp_step: int
    pix_blt: int
    clut_blt: int
    tbp_ofs: int
    cbp_ofs: int
    tex0: int
    width: int
    height: int
    tbw: int
    psm: int
    cpsm: int
    csa: int


@dataclass(frozen=True)
class DecodedTexture:
    info: TexEntryInfo
    width: int
    height: int
    rgba: bytes


def parse_tex_file(base: bytes, hdr_ofs: int = 0) -> list[TexEntryInfo]:
    """Parse a BT3 TexFile header inside `base` (offsets are in 32-bit words from `base`)."""
    if hdr_ofs + 8 > len(base):
        raise ValueError("TexFile header out of bounds")
    count, ent_ofs_words = struct.unpack_from("<II", base, hdr_ofs)
    ent_base = ent_ofs_words * 4
    if ent_base + count * 0x40 > len(base):
        raise ValueError(f"TexFile entry table out of bounds: count={count}, ent_base=0x{ent_base:x}")

    entries: list[TexEntryInfo] = []
    for i in range(count):
        ofs = ent_base + i * 0x40
        pix_ofs, clut_ofs, pix_sz, clut_sz, tbp_step, cbp_step, pix_blt, clut_blt, tbp_ofs, cbp_ofs = (
            struct.unpack_from("<IIiiiiIIii", base, ofs)
        )
        tex0 = struct.unpack_from("<Q", base, ofs + 0x30)[0]
        tbw = (tex0 >> 14) & 0x3F
        psm = (tex0 >> 20) & 0x3F
        tw = 1 << ((tex0 >> 26) & 0xF)
        th = 1 << ((tex0 >> 30) & 0xF)
        cpsm = (tex0 >> 51) & 0xF
        csa = (tex0 >> 56) & 0x1F
        entries.append(
            TexEntryInfo(
                index=i,
                pix_ofs=pix_ofs * 4,
                clut_ofs=clut_ofs * 4,
                pix_size=pix_sz,
                clut_size=clut_sz,
                tbp_step=tbp_step,
                cbp_step=cbp_step,
                pix_blt=pix_blt,
                clut_blt=clut_blt,
                tbp_ofs=tbp_ofs,
                cbp_ofs=cbp_ofs,
                tex0=tex0,
                width=tw,
                height=th,
                tbw=tbw,
                psm=psm,
                cpsm=cpsm,
                csa=csa,
            )
        )
    return entries


def decode_tex_file(base: bytes, hdr_ofs: int = 0, include_palette_variants: bool = False) -> list[DecodedTexture]:
    """Decode every texture in a BT3 TexFile into linear RGBA8 images."""
    entries = parse_tex_file(base, hdr_ofs)
    decoded: list[DecodedTexture] = []
    last_img_ent: TexEntryInfo | None = None
    for ent in entries:
        img_ent = ent
        if ent.pix_ofs == 0 or ent.pix_size <= 0:
            if not include_palette_variants or last_img_ent is None or ent.clut_ofs == 0 or ent.clut_size <= 0:
                continue
            img_ent = last_img_ent
        else:
            last_img_ent = ent
        if img_ent.pix_ofs + img_ent.pix_size > len(base):
            raise ValueError(f"TexEntry[{ent.index}] pixel packet out of bounds")

        # Decode each entry in a fresh VRAM to avoid overlapping tbpOfs ranges (e.g. toon ramps).
        vram = GsVram()
        pix_dbw = img_ent.pix_blt & 0x3F
        pix_dpsm = (img_ent.pix_blt >> 8) & 0x3F
        vram.upload_gif_packet(base[img_ent.pix_ofs : img_ent.pix_ofs + img_ent.pix_size], 0, pix_dbw, pix_dpsm)

        cbp = 0x2000  # Keep CLUT clear of pixel blocks even for 1024x256 PSMT8 textures.
        clut_ent = ent if (ent.clut_ofs > 0 and ent.clut_size > 0) else img_ent
        if clut_ent.clut_ofs > 0 and clut_ent.clut_size > 0:
            if clut_ent.clut_ofs + clut_ent.clut_size > len(base):
                raise ValueError(f"TexEntry[{ent.index}] CLUT packet out of bounds")
            clut_dbw = clut_ent.clut_blt & 0x3F
            clut_dpsm = (clut_ent.clut_blt >> 8) & 0x3F
            vram.upload_gif_packet(
                base[clut_ent.clut_ofs : clut_ent.clut_ofs + clut_ent.clut_size], cbp, clut_dbw, clut_dpsm
            )

        rgba = vram.read_rgba_texture(
            tbp=0,
            tbw=img_ent.tbw,
            psm=img_ent.psm,
            width=img_ent.width,
            height=img_ent.height,
            cbp=cbp,
            cpsm=clut_ent.cpsm if clut_ent is ent and ent.cpsm != 0 else img_ent.cpsm,
            csa=img_ent.csa,
            scale_ps2_alpha=True,
        )
        out_info = img_ent if img_ent is ent else replace(img_ent, index=ent.index)
        decoded.append(DecodedTexture(info=out_info, width=img_ent.width, height=img_ent.height, rgba=rgba))
    return decoded


def _png_chunk(tag: bytes, data: bytes) -> bytes:
    crc = zlib.crc32(tag + data) & 0xFFFFFFFF
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)


def encode_png_rgba(rgba: bytes, width: int, height: int) -> bytes:
    """Encode linear RGBA8 bytes to a valid PNG image using only Python stdlib."""
    expected = width * height * 4
    if len(rgba) != expected:
        raise ValueError(f"RGBA buffer size mismatch: got {len(rgba)}, expected {expected}")
    stride = width * 4
    scanlines = bytearray()
    for y in range(height):
        scanlines.append(0)  # Filter type 0 (None)
        scanlines.extend(rgba[y * stride : (y + 1) * stride])
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    idat = zlib.compress(bytes(scanlines), level=6)
    return b"\x89PNG\r\n\x1a\n" + _png_chunk(b"IHDR", ihdr) + _png_chunk(b"IDAT", idat) + _png_chunk(b"IEND", b"")


def write_png(rgba: bytes, width: int, height: int, out_path: pathlib.Path) -> None:
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(encode_png_rgba(rgba, width, height))
