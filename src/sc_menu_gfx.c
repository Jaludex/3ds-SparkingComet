#include "sc_menu_gfx.h"

#ifdef __3DS__

#include <3ds.h>
#include <citro3d.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "pica_assets.h"
#include "sc_input.h"

/* ---- Binary layouts matching third_party/bt3/include/sys/{gfxm_b_b,gfxm_c,sprite}.h ---- */

typedef struct Bt3TexEntry {
    uint32_t pix_ofs;
    uint32_t clut_ofs;
    int32_t  pix_size;
    int32_t  clut_size;
    int32_t  tbp_step;
    int32_t  cbp_step;
    uint32_t pix_blt;
    uint32_t clut_blt;
    int32_t  tbp_ofs;
    int32_t  cbp_ofs;
    uint8_t  unk28[8];
    uint64_t tex0;
    const uint8_t *pix;
    const uint8_t *clut;
} Bt3TexEntry;

typedef struct Bt3TexFile {
    uint32_t count;
    uint32_t ent_ofs;
    uint8_t  unk08[8];
    const Bt3TexEntry *ent;
} Bt3TexFile;

typedef struct Bt3FlashQuad {
    uint32_t flags;
    float    pt[4][2];
    struct {
        int32_t u0, v0, u1, v1, tex;
    } uv;
    int32_t  rgba[4];
} Bt3FlashQuad;

typedef struct Bt3LoadSprite {
    int32_t flags;
    int32_t x0, y0, x1, y1;
    int32_t u0, v0, u1, v1;
    int32_t tex;
    int32_t r, g, b, a;
} Bt3LoadSprite;

#define BT3_FLASH_QUAD_FLIPX    0x01u
#define BT3_FLASH_QUAD_FLIPY    0x02u
#define BT3_FLASH_QUAD_REPEAT   0x04u
#define BT3_FLASH_QUAD_ADD      0x08u
#define BT3_FLASH_QUAD_SUB      0x10u
#define BT3_FLASH_QUAD_MASK     0x20u
#define BT3_FLASH_QUAD_MASK_SET 0x40u

#define BT3_LOAD_SPR_DRAW       0x01
#define BT3_LOAD_SPR_END        0x02
#define BT3_LOAD_SPR_FLAT       0x04

/* ---- PS2 GS VRAM swizzle decoder (matches tools/gs_tex.py exactly) ---- */

#define GS_PSM_CT32  0x00u
#define GS_PSM_CT24  0x01u
#define GS_PSM_CT16  0x02u
#define GS_PSM_CT16S 0x0Au
#define GS_PSM_T8    0x13u
#define GS_PSM_T4    0x14u

static const uint8_t k_blk32[4][8] = {
    {  0,  1,  4,  5, 16, 17, 20, 21 },
    {  2,  3,  6,  7, 18, 19, 22, 23 },
    {  8,  9, 12, 13, 24, 25, 28, 29 },
    { 10, 11, 14, 15, 26, 27, 30, 31 },
};
static const uint8_t k_blk16[8][4] = {
    {  0,  2,  8, 10 }, {  1,  3,  9, 11 },
    {  4,  6, 12, 14 }, {  5,  7, 13, 15 },
    { 16, 18, 24, 26 }, { 17, 19, 25, 27 },
    { 20, 22, 28, 30 }, { 21, 23, 29, 31 },
};
static const uint8_t k_blk16s[8][4] = {
    {  0,  2, 16, 18 }, {  1,  3, 17, 19 },
    {  8, 10, 24, 26 }, {  9, 11, 25, 27 },
    {  4,  6, 20, 22 }, {  5,  7, 21, 23 },
    { 12, 14, 28, 30 }, { 13, 15, 29, 31 },
};
static const uint8_t k_col32[8][8] = {
    {  0,  1,  4,  5,  8,  9, 12, 13 },
    {  2,  3,  6,  7, 10, 11, 14, 15 },
    { 16, 17, 20, 21, 24, 25, 28, 29 },
    { 18, 19, 22, 23, 26, 27, 30, 31 },
    { 32, 33, 36, 37, 40, 41, 44, 45 },
    { 34, 35, 38, 39, 42, 43, 46, 47 },
    { 48, 49, 52, 53, 56, 57, 60, 61 },
    { 50, 51, 54, 55, 58, 59, 62, 63 },
};
static const uint8_t k_col16[8][16] = {
    {  0,  2,  8, 10, 16, 18, 24, 26,  1,  3,  9, 11, 17, 19, 25, 27 },
    {  4,  6, 12, 14, 20, 22, 28, 30,  5,  7, 13, 15, 21, 23, 29, 31 },
    { 32, 34, 40, 42, 48, 50, 56, 58, 33, 35, 41, 43, 49, 51, 57, 59 },
    { 36, 38, 44, 46, 52, 54, 60, 62, 37, 39, 45, 47, 53, 55, 61, 63 },
    { 64, 66, 72, 74, 80, 82, 88, 90, 65, 67, 73, 75, 81, 83, 89, 91 },
    { 68, 70, 76, 78, 84, 86, 92, 94, 69, 71, 77, 79, 85, 87, 93, 95 },
    { 96, 98,104,106,112,114,120,122, 97, 99,105,107,113,115,121,123 },
    {100,102,108,110,116,118,124,126,101,103,109,111,117,119,125,127 },
};
static const uint8_t k_col8_first[4][16] = {
    {  0,  4, 16, 20, 32, 36, 48, 52,  2,  6, 18, 22, 34, 38, 50, 54 },
    {  8, 12, 24, 28, 40, 44, 56, 60, 10, 14, 26, 30, 42, 46, 58, 62 },
    { 33, 37, 49, 53,  1,  5, 17, 21, 35, 39, 51, 55,  3,  7, 19, 23 },
    { 41, 45, 57, 61,  9, 13, 25, 29, 43, 47, 59, 63, 11, 15, 27, 31 },
};
static const uint8_t k_col4_first[4][32] = {
    {  0,  8, 32, 40, 64, 72, 96,104,  2, 10, 34, 42, 66, 74, 98,106,
       4, 12, 36, 44, 68, 76,100,108,  6, 14, 38, 46, 70, 78,102,110 },
    { 16, 24, 48, 56, 80, 88,112,120, 18, 26, 50, 58, 82, 90,114,122,
      20, 28, 52, 60, 84, 92,116,124, 22, 30, 54, 62, 86, 94,118,126 },
    { 65, 73, 97,105,  1,  9, 33, 41, 67, 75, 99,107,  3, 11, 35, 43,
      69, 77,101,109,  5, 13, 37, 45, 71, 79,103,111,  7, 15, 39, 47 },
    { 81, 89,113,121, 17, 25, 49, 57, 83, 91,115,123, 19, 27, 51, 59,
      85, 93,117,125, 21, 29, 53, 61, 87, 95,119,127, 23, 31, 55, 63 },
};

static uint8_t  g_col8[16][16];
static uint16_t g_col4[16][32];
static uint8_t  g_morton_lut[64];
static uint8_t  g_morton_t8_1x[4][64];
static uint8_t  g_morton_t8_2x[64];
static uint16_t g_morton_t4_1x[8][64];
static uint16_t g_morton_t4_2x[2][64];
static int      g_tables_ready = 0;

static void init_lut_tables(void) {
    if (g_tables_ready) {
        return;
    }
    for (uint32_t y = 0u; y < 16u; ++y) {
        uint32_t col = y >> 2;
        for (uint32_t x = 0u; x < 16u; ++x) {
            uint32_t sx = (col & 1u) ? (x ^ 4u) : x;
            g_col8[y][x] = (uint8_t)(k_col8_first[y & 3u][sx] + col * 64u);
        }
        for (uint32_t x = 0u; x < 32u; ++x) {
            uint32_t sx = (col & 1u) ? (x ^ 4u) : x;
            g_col4[y][x] = (uint16_t)(k_col4_first[y & 3u][sx] + col * 128u);
        }
    }
    for (uint32_t i = 0u; i < 64u; ++i) {
        uint32_t x = (i & 1u) | ((i & 4u) >> 1) | ((i & 16u) >> 2);
        uint32_t y = ((i & 2u) >> 1) | ((i & 8u) >> 2) | ((i & 32u) >> 3);
        g_morton_lut[i] = (uint8_t)((y << 3) | x);
        uint32_t fy = 7u - y;
        g_morton_t8_2x[i] = g_col8[fy << 1][x << 1];
        for (uint32_t qy = 0u; qy < 2u; ++qy) {
            uint32_t ly = (qy << 3) | fy;
            for (uint32_t qx = 0u; qx < 2u; ++qx) {
                g_morton_t8_1x[(qy << 1) | qx][i] = g_col8[ly][(qx << 3) | x];
            }
            for (uint32_t qx = 0u; qx < 4u; ++qx) {
                g_morton_t4_1x[(qy << 2) | qx][i] = g_col4[ly][(qx << 3) | x];
            }
        }
        g_morton_t4_2x[0][i] = g_col4[fy << 1][x << 1];
        g_morton_t4_2x[1][i] = g_col4[fy << 1][16u | (x << 1)];
    }
    g_tables_ready = 1;
}

/* Scratch GS local buffers allocated only while menu textures are being decoded. */
#define GS_PIX_BUF_BYTES  (512u * 1024u) /* 2048 GS blocks (up to 512x512x8bit or 512x256x32bit) */
#define GS_CLUT_BUF_BYTES (16u * 1024u)  /* 64 GS blocks (enough for multi-CLUT font tables) */

static uint8_t *g_gs_pix_buf  = NULL;
static uint8_t *g_gs_clut_buf = NULL;

static uint32_t gs_psm_bits(uint32_t psm) {
    if ((psm & 0x30u) == 0x30u) {
        psm &= 0x0Fu;
    }
    if (psm == GS_PSM_CT32) return 32u;
    if (psm == GS_PSM_CT24) return 24u;
    if (psm == GS_PSM_CT16 || psm == GS_PSM_CT16S) return 16u;
    if (psm == GS_PSM_T8 || psm == 0x1Bu) return 8u;
    if (psm == GS_PSM_T4 || psm == 0x24u || psm == 0x2Cu) return 4u;
    return 32u;
}

static inline uint32_t gs_read_pixel(const uint8_t *mem, uint32_t mem_mask,
                                     uint32_t bp, uint32_t bw, uint32_t psm,
                                     uint32_t x, uint32_t y) {
    if (bw == 0u) bw = 1u;
    uint32_t zx = ((psm & 0x30u) == 0x30u) ? 0x18u : 0u;
    uint32_t base = zx ? (psm & 0x0Fu) : psm;
    if (base == GS_PSM_CT16 || base == GS_PSM_CT16S) {
        const uint8_t (*bt)[4] = (base == GS_PSM_CT16S) ? k_blk16s : k_blk16;
        uint32_t a = ((bp + ((y >> 1) & ~0x1Fu) * bw + ((x >> 1) & ~0x1Fu) +
                       (bt[(y >> 3) & 7u][(x >> 4) & 3u] ^ zx)) << 7) +
                     k_col16[y & 7u][x & 15u];
        uint32_t bofs = (a & (mem_mask >> 1)) << 1;
        return (uint32_t)mem[bofs] | ((uint32_t)mem[bofs + 1u] << 8);
    }
    if (base == GS_PSM_T8) {
        uint32_t a = ((bp + ((y >> 1) & ~0x1Fu) * (bw >> 1) + ((x >> 2) & ~0x1Fu) +
                       k_blk32[(y >> 4) & 3u][(x >> 4) & 7u]) << 8) +
                     g_col8[y & 15u][x & 15u];
        return mem[a & mem_mask];
    }
    if (base == GS_PSM_T4) {
        uint32_t a = ((bp + ((y >> 2) & ~0x1Fu) * (bw >> 1) + ((x >> 2) & ~0x1Fu) +
                       k_blk16[(y >> 4) & 7u][(x >> 5) & 3u]) << 9) +
                     g_col4[y & 15u][x & 31u];
        uint8_t byte = mem[(a >> 1) & mem_mask];
        return (a & 1u) ? (uint32_t)(byte >> 4) : (uint32_t)(byte & 0x0Fu);
    }
    uint32_t a = ((bp + (y & ~0x1Fu) * bw + ((x >> 1) & ~0x1Fu) +
                   (k_blk32[(y >> 3) & 3u][(x >> 3) & 7u] ^ zx)) << 6) +
                 k_col32[y & 7u][x & 7u];
    uint32_t bofs = (a & (mem_mask >> 2)) << 2;
    uint32_t val;
    memcpy(&val, mem + bofs, 4u);
    return (base == GS_PSM_CT24) ? (val & 0xFFFFFFu) : val;
}

static inline void gs_write_pixel(uint8_t *mem, uint32_t mem_mask,
                                  uint32_t bp, uint32_t bw, uint32_t psm,
                                  uint32_t x, uint32_t y, uint32_t val) {
    if (bw == 0u) bw = 1u;
    uint32_t zx = ((psm & 0x30u) == 0x30u) ? 0x18u : 0u;
    uint32_t base = zx ? (psm & 0x0Fu) : psm;
    if (base == GS_PSM_CT16 || base == GS_PSM_CT16S) {
        const uint8_t (*bt)[4] = (base == GS_PSM_CT16S) ? k_blk16s : k_blk16;
        uint32_t a = ((bp + ((y >> 1) & ~0x1Fu) * bw + ((x >> 1) & ~0x1Fu) +
                       (bt[(y >> 3) & 7u][(x >> 4) & 3u] ^ zx)) << 7) +
                     k_col16[y & 7u][x & 15u];
        uint32_t bofs = (a & (mem_mask >> 1)) << 1;
        mem[bofs] = (uint8_t)(val & 0xFFu);
        mem[bofs + 1u] = (uint8_t)((val >> 8) & 0xFFu);
        return;
    }
    if (base == GS_PSM_T8) {
        uint32_t a = ((bp + ((y >> 1) & ~0x1Fu) * (bw >> 1) + ((x >> 2) & ~0x1Fu) +
                       k_blk32[(y >> 4) & 3u][(x >> 4) & 7u]) << 8) +
                     g_col8[y & 15u][x & 15u];
        mem[a & mem_mask] = (uint8_t)(val & 0xFFu);
        return;
    }
    if (base == GS_PSM_T4) {
        uint32_t a = ((bp + ((y >> 2) & ~0x1Fu) * (bw >> 1) + ((x >> 2) & ~0x1Fu) +
                       k_blk16[(y >> 4) & 7u][(x >> 5) & 3u]) << 9) +
                     g_col4[y & 15u][x & 31u];
        uint32_t bofs = (a >> 1) & mem_mask;
        if (a & 1u) {
            mem[bofs] = (uint8_t)((mem[bofs] & 0x0Fu) | ((val & 0x0Fu) << 4));
        } else {
            mem[bofs] = (uint8_t)((mem[bofs] & 0xF0u) | (val & 0x0Fu));
        }
        return;
    }
    uint32_t a = ((bp + (y & ~0x1Fu) * bw + ((x >> 1) & ~0x1Fu) +
                   (k_blk32[(y >> 3) & 3u][(x >> 3) & 7u] ^ zx)) << 6) +
                 k_col32[y & 7u][x & 7u];
    uint32_t bofs = (a & (mem_mask >> 2)) << 2;
    if (base == GS_PSM_CT24) {
        uint32_t old;
        memcpy(&old, mem + bofs, 4u);
        val = (old & 0xFF000000u) | (val & 0xFFFFFFu);
    }
    memcpy(mem + bofs, &val, 4u);
}

static uint16_t expand_gs_color_rgba4(uint32_t val, uint32_t psm, int scale_rgb_ps2) {
    if ((psm & 0x30u) == 0x30u) {
        psm &= 0x0Fu;
    }
    uint32_t r, g, b, a;
    if (psm == GS_PSM_CT32) {
        r = val & 0xFFu;
        g = (val >> 8) & 0xFFu;
        b = (val >> 16) & 0xFFu;
        a = (val >> 24) & 0xFFu;
    } else if (psm == GS_PSM_CT24) {
        r = val & 0xFFu;
        g = (val >> 8) & 0xFFu;
        b = (val >> 16) & 0xFFu;
        a = 0x80u;
    } else {
        r = (val & 0x1Fu) << 3;
        g = ((val >> 5) & 0x1Fu) << 3;
        b = ((val >> 10) & 0x1Fu) << 3;
        a = (val & 0x8000u) ? 0x80u : 0x00u;
    }
    if (scale_rgb_ps2) {
        r = (r >= 0x80u) ? 255u : ((r * 255u + 64u) >> 7);
        g = (g >= 0x80u) ? 255u : ((g * 255u + 64u) >> 7);
        b = (b >= 0x80u) ? 255u : ((b * 255u + 64u) >> 7);
    }
    /* PS2 GS alpha 0x80 == 1.0 (255). */
    a = (a >= 0x80u) ? 255u : ((a * 255u + 64u) >> 7);
    return (uint16_t)(((r >> 4) << 12) | ((g >> 4) << 8) | ((b >> 4) << 4) | (a >> 4));
}

typedef struct ScGsLinearPkt {
    const uint8_t *raw;
    uint32_t       raw_bytes;
    uint32_t       dsax;
    uint32_t       dsay;
    uint32_t       rrw;
    uint32_t       rrh;
} ScGsLinearPkt;

static int gs_parse_packet_linear(const uint8_t *pkt, uint32_t pkt_len, ScGsLinearPkt *out) {
    if (pkt == NULL || pkt_len < 0x40u || out == NULL) {
        return 0;
    }
    uint32_t pos = 0x10u; /* Skip 16-byte DMA tag header present in BT3 TexEntry packets. */
    if (pkt_len >= 0x20u) {
        uint64_t lo0, hi0;
        memcpy(&lo0, pkt, 8u);
        memcpy(&hi0, pkt + 8u, 8u);
        if (((lo0 >> 58) & 3u) == 0u && (hi0 & 0xFFu) == 0x0Eu && (lo0 & 0x7FFFu) > 0u) {
            pos = 0u;
        }
    }
    uint32_t dsax = 0u, dsay = 0u, rrw = 0u, rrh = 0u;
    int32_t  data_ofs = -1;
    uint32_t data_qwc = 0u;

    while (pos + 16u <= pkt_len) {
        uint64_t tag_lo, tag_hi;
        memcpy(&tag_lo, pkt + pos, 8u);
        memcpy(&tag_hi, pkt + pos + 8u, 8u);
        pos += 16u;
        uint32_t nloop = (uint32_t)(tag_lo & 0x7FFFu);
        uint32_t flg   = (uint32_t)((tag_lo >> 58) & 3u);
        if (flg == 0u) {
            uint32_t nreg = (uint32_t)((tag_lo >> 60) & 0xFu);
            if (nreg == 0u) nreg = 16u;
            uint32_t total = nloop * nreg;
            for (uint32_t i = 0u; i < total; ++i) {
                if (pos + 16u > pkt_len) {
                    return 0;
                }
                uint64_t val, reg;
                memcpy(&val, pkt + pos, 8u);
                memcpy(&reg, pkt + pos + 8u, 8u);
                pos += 16u;
                uint32_t r = (uint32_t)(reg & 0xFFu);
                if (r == 0x51u) {
                    dsax = (uint32_t)((val >> 32) & 0x7FFu);
                    dsay = (uint32_t)((val >> 48) & 0x7FFu);
                } else if (r == 0x52u) {
                    rrw = (uint32_t)(val & 0xFFFu);
                    rrh = (uint32_t)((val >> 32) & 0xFFFu);
                }
            }
        } else if (flg == 2u) {
            data_ofs = (int32_t)pos;
            data_qwc = nloop;
            break;
        } else {
            return 0;
        }
    }

    if (data_ofs < 0 || rrw == 0u || rrh == 0u) {
        return 0;
    }
    uint32_t raw_bytes = data_qwc * 16u;
    if ((uint32_t)data_ofs + raw_bytes > pkt_len) {
        raw_bytes = pkt_len - (uint32_t)data_ofs;
    }
    out->raw = pkt + (uint32_t)data_ofs;
    out->raw_bytes = raw_bytes;
    out->dsax = dsax;
    out->dsay = dsay;
    out->rrw = rrw;
    out->rrh = rrh;
    return 1;
}

static int gs_upload_packet_to_buf(uint8_t *mem, uint32_t mem_bytes,
                                   const uint8_t *pkt, uint32_t pkt_len,
                                   uint32_t dbp, uint32_t dbw, uint32_t dpsm) {
    ScGsLinearPkt lp;
    if (!gs_parse_packet_linear(pkt, pkt_len, &lp)) {
        return 0;
    }
    const uint8_t *raw = lp.raw;
    uint32_t raw_bytes = lp.raw_bytes;
    uint32_t dsax = lp.dsax;
    uint32_t dsay = lp.dsay;
    uint32_t rrw = lp.rrw;
    uint32_t rrh = lp.rrh;
    uint32_t mem_mask = mem_bytes - 1u;
    uint32_t bw = (dbw == 0u) ? 1u : dbw;
    uint32_t zx = ((dpsm & 0x30u) == 0x30u) ? 0x18u : 0u;
    uint32_t base = zx ? (dpsm & 0x0Fu) : dpsm;

    /* Specialized per-format row-hoisted upload loops (4-6x faster than per-pixel gs_write_pixel). */
    if (base == GS_PSM_CT32) {
        uint32_t *mem32 = (uint32_t *)mem;
        uint32_t mask32 = mem_mask >> 2;
        uint32_t idx = 0u;
        for (uint32_t y = 0u; y < rrh; ++y) {
            uint32_t yy = dsay + y;
            uint32_t y_base = dbp + (yy & ~0x1Fu) * bw;
            const uint8_t *blk_row = k_blk32[(yy >> 3) & 3u];
            const uint8_t *col_row = k_col32[yy & 7u];
            for (uint32_t x = 0u; x < rrw; ++x) {
                if (idx + 4u <= raw_bytes) {
                    uint32_t xx = dsax + x;
                    uint32_t v;
                    memcpy(&v, raw + idx, 4u);
                    uint32_t a = ((y_base + ((xx >> 1) & ~0x1Fu) + (blk_row[(xx >> 3) & 7u] ^ zx)) << 6) +
                                 col_row[xx & 7u];
                    mem32[a & mask32] = v;
                }
                idx += 4u;
            }
        }
    } else if (base == GS_PSM_T8) {
        uint32_t bw_half = bw >> 1;
        uint32_t idx = 0u;
        for (uint32_t y = 0u; y < rrh; ++y) {
            uint32_t yy = dsay + y;
            uint32_t y_base = dbp + ((yy >> 1) & ~0x1Fu) * bw_half;
            const uint8_t *blk_row = k_blk32[(yy >> 4) & 3u];
            const uint8_t *col_row = g_col8[yy & 15u];
            for (uint32_t x = 0u; x < rrw; ++x) {
                if (idx < raw_bytes) {
                    uint32_t xx = dsax + x;
                    uint32_t a = ((y_base + ((xx >> 2) & ~0x1Fu) + blk_row[(xx >> 4) & 7u]) << 8) +
                                 col_row[xx & 15u];
                    mem[a & mem_mask] = raw[idx];
                }
                idx++;
            }
        }
    } else if (base == GS_PSM_T4) {
        uint32_t bw_half = bw >> 1;
        uint32_t bit_idx = 0u;
        for (uint32_t y = 0u; y < rrh; ++y) {
            uint32_t yy = dsay + y;
            uint32_t y_base = dbp + ((yy >> 2) & ~0x1Fu) * bw_half;
            const uint8_t *blk_row = k_blk16[(yy >> 4) & 7u];
            const uint16_t *col_row = g_col4[yy & 15u];
            for (uint32_t x = 0u; x < rrw; ++x) {
                uint32_t bi = bit_idx >> 1;
                if (bi < raw_bytes) {
                    uint32_t xx = dsax + x;
                    uint32_t v = (bit_idx & 1u) ? (uint32_t)(raw[bi] >> 4) : (uint32_t)(raw[bi] & 0x0Fu);
                    uint32_t a = ((y_base + ((xx >> 2) & ~0x1Fu) + blk_row[(xx >> 5) & 3u]) << 9) +
                                 col_row[xx & 31u];
                    uint32_t bofs = (a >> 1) & mem_mask;
                    if (a & 1u) {
                        mem[bofs] = (uint8_t)((mem[bofs] & 0x0Fu) | (v << 4));
                    } else {
                        mem[bofs] = (uint8_t)((mem[bofs] & 0xF0u) | v);
                    }
                }
                bit_idx++;
            }
        }
    } else if (base == GS_PSM_CT16 || base == GS_PSM_CT16S) {
        uint16_t *mem16 = (uint16_t *)mem;
        uint32_t mask16 = mem_mask >> 1;
        const uint8_t (*bt)[4] = (base == GS_PSM_CT16S) ? k_blk16s : k_blk16;
        uint32_t idx = 0u;
        for (uint32_t y = 0u; y < rrh; ++y) {
            uint32_t yy = dsay + y;
            uint32_t y_base = dbp + ((yy >> 1) & ~0x1Fu) * bw;
            const uint8_t *blk_row = bt[(yy >> 3) & 7u];
            const uint8_t *col_row = k_col16[yy & 7u];
            for (uint32_t x = 0u; x < rrw; ++x) {
                if (idx + 2u <= raw_bytes) {
                    uint32_t xx = dsax + x;
                    uint16_t v;
                    memcpy(&v, raw + idx, 2u);
                    uint32_t a = ((y_base + ((xx >> 1) & ~0x1Fu) + (blk_row[(xx >> 4) & 3u] ^ zx)) << 7) +
                                 col_row[xx & 15u];
                    mem16[a & mask16] = v;
                }
                idx += 2u;
            }
        }
    } else {
        uint32_t bits = gs_psm_bits(dpsm);
        if (bits == 32u || bits == 24u) {
            uint32_t idx = 0u;
            for (uint32_t y = 0u; y < rrh; ++y) {
                for (uint32_t x = 0u; x < rrw; ++x) {
                    if (idx + 4u <= raw_bytes) {
                        uint32_t v;
                        memcpy(&v, raw + idx, 4u);
                        gs_write_pixel(mem, mem_mask, dbp, dbw, dpsm, dsax + x, dsay + y, v);
                    }
                    idx += 4u;
                }
            }
        } else if (bits == 16u) {
            uint32_t idx = 0u;
            for (uint32_t y = 0u; y < rrh; ++y) {
                for (uint32_t x = 0u; x < rrw; ++x) {
                    if (idx + 2u <= raw_bytes) {
                        uint16_t v;
                        memcpy(&v, raw + idx, 2u);
                        gs_write_pixel(mem, mem_mask, dbp, dbw, dpsm, dsax + x, dsay + y, v);
                    }
                    idx += 2u;
                }
            }
        } else if (bits == 8u) {
            uint32_t idx = 0u;
            for (uint32_t y = 0u; y < rrh; ++y) {
                for (uint32_t x = 0u; x < rrw; ++x) {
                    if (idx < raw_bytes) {
                        gs_write_pixel(mem, mem_mask, dbp, dbw, dpsm, dsax + x, dsay + y, raw[idx]);
                    }
                    idx++;
                }
            }
        } else {
            uint32_t bit_idx = 0u;
            for (uint32_t y = 0u; y < rrh; ++y) {
                for (uint32_t x = 0u; x < rrw; ++x) {
                    uint32_t bi = bit_idx >> 1;
                    if (bi < raw_bytes) {
                        uint32_t v = (bit_idx & 1u) ? (uint32_t)(raw[bi] >> 4) : (uint32_t)(raw[bi] & 0x0Fu);
                        gs_write_pixel(mem, mem_mask, dbp, dbw, dpsm, dsax + x, dsay + y, v);
                    }
                    bit_idx++;
                }
            }
        }
    }
    return 1;
}

/* ---- Dynamic LRU texture cache (RGBA4444 PICA200 textures, VRAM-first in menus, freed before battle) ---- */

#define SC_MGFX_CACHE_SLOTS 256u
#define SC_MGFX_HT_SIZE     512u /* Power-of-two open-addressing hash table (load factor <= 0.5) */
#define SC_MGFX_STAGING_MAX (256u * 256u * 2u) /* 128 KiB reusable linear staging buffer for VRAM uploads */

typedef struct ScMenuTexSlot {
    int            used;
    const void    *pix_ptr;
    const void    *clut_ptr;
    uint64_t       tex0;
    uint32_t       cbp_csa;
    uint64_t       content_hash;
    uint32_t       last_frame;
    uint16_t       orig_w;
    uint16_t       orig_h;
    uint16_t       tex_w;
    uint16_t       tex_h;
    uint32_t       bytes;
    uint8_t        in_vram;
    C3D_Tex        tex;
} ScMenuTexSlot;

static ScMenuTexSlot  g_tex_cache[SC_MGFX_CACHE_SLOTS];
static int16_t        g_tex_ht[SC_MGFX_HT_SIZE]; /* -1 = empty, -2 = tombstone, >=0 = slot idx */
static uint16_t      *g_tex_staging       = NULL;
static ScMenuTexSlot *g_last_slot         = NULL;
static uint32_t       g_cache_vram_bytes  = 0u;
static uint32_t       g_cache_vram_cap    = 0u; /* Enabled in menus (3 MiB), 0 in battle */
static uint32_t       g_cache_fcram_bytes = 0u;
static uint32_t       g_cache_fcram_cap   = 5120u * 1024u; /* 5.0 MiB default in menus */
static uint32_t       g_vfx_max_dim       = 128u;          /* 128 on O3DS, 256 on N3DS High */
static uint32_t       g_cache_high_water  = 0u;
static uint32_t       g_frame_seq         = 1u;
static int            g_gpu_synced_frame  = 0;

static inline uint32_t tex_key_hash(const void *pix_ptr, const void *clut_ptr,
                                    uint64_t tex0, uint32_t cbp_csa) {
    uint32_t h = (uint32_t)(uintptr_t)pix_ptr ^ ((uint32_t)(uintptr_t)clut_ptr * 0x9E3779B1u);
    h ^= (uint32_t)tex0 ^ (uint32_t)(tex0 >> 32) ^ (cbp_csa * 0x85EBCA6Bu);
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    return h & (SC_MGFX_HT_SIZE - 1u);
}

static void tex_ht_reset(void) {
    for (uint32_t i = 0u; i < SC_MGFX_HT_SIZE; ++i) {
        g_tex_ht[i] = -1;
    }
}

static ScMenuTexSlot *tex_ht_find(const void *pix_ptr, const void *clut_ptr,
                                  uint64_t tex0, uint32_t cbp_csa) {
    uint32_t pos = tex_key_hash(pix_ptr, clut_ptr, tex0, cbp_csa);
    for (uint32_t step = 0u; step < SC_MGFX_HT_SIZE; ++step) {
        int16_t idx = g_tex_ht[pos];
        if (idx == -1) {
            return NULL;
        }
        if (idx >= 0) {
            ScMenuTexSlot *s = &g_tex_cache[idx];
            if (s->used && s->pix_ptr == pix_ptr && s->clut_ptr == clut_ptr &&
                s->tex0 == tex0 && s->cbp_csa == cbp_csa) {
                return s;
            }
        }
        pos = (pos + 1u) & (SC_MGFX_HT_SIZE - 1u);
    }
    return NULL;
}

static void tex_ht_insert(int16_t slot_idx) {
    const ScMenuTexSlot *s = &g_tex_cache[slot_idx];
    uint32_t pos = tex_key_hash(s->pix_ptr, s->clut_ptr, s->tex0, s->cbp_csa);
    int32_t first_tomb = -1;
    for (uint32_t step = 0u; step < SC_MGFX_HT_SIZE; ++step) {
        int16_t idx = g_tex_ht[pos];
        if (idx == slot_idx) {
            return;
        }
        if (idx == -1) {
            g_tex_ht[(first_tomb >= 0) ? (uint32_t)first_tomb : pos] = slot_idx;
            return;
        }
        if (idx == -2 && first_tomb < 0) {
            first_tomb = (int32_t)pos;
        }
        pos = (pos + 1u) & (SC_MGFX_HT_SIZE - 1u);
    }
    if (first_tomb >= 0) {
        g_tex_ht[(uint32_t)first_tomb] = slot_idx;
    }
}

static void tex_ht_remove(const ScMenuTexSlot *s, int16_t slot_idx) {
    uint32_t pos = tex_key_hash(s->pix_ptr, s->clut_ptr, s->tex0, s->cbp_csa);
    for (uint32_t step = 0u; step < SC_MGFX_HT_SIZE; ++step) {
        int16_t idx = g_tex_ht[pos];
        if (idx == -1) {
            return;
        }
        if (idx == slot_idx) {
            g_tex_ht[pos] = -2;
            return;
        }
        pos = (pos + 1u) & (SC_MGFX_HT_SIZE - 1u);
    }
}

/* Fast content fingerprint so overwritten portrait/stage buffers invalidate cache immediately. */
static uint64_t hash_tex_content(const Bt3TexEntry *pix_e, const Bt3TexEntry *clut_e,
                                 uint32_t cbp_delta, uint32_t csa) {
    uint64_t h = 0xCBF29CE484222325ull;
    h = (h ^ pix_e->tex0) * 0x100000001B3ull;
    h = (h ^ (uint64_t)pix_e->pix_size) * 0x100000001B3ull;
    h = (h ^ (uint64_t)((cbp_delta << 8) | csa)) * 0x100000001B3ull;
    if (pix_e->pix != NULL && pix_e->pix_size > 0) {
        uint32_t len = (uint32_t)pix_e->pix_size;
        uint32_t pts[4] = {
            0u,
            (len > 128u) ? 64u : 0u,
            (len > 256u) ? (len >> 1) : 0u,
            (len > 64u)  ? (len - 32u) : 0u
        };
        for (uint32_t p = 0u; p < 4u; ++p) {
            uint32_t off = pts[p];
            uint32_t n = (off + 32u <= len) ? 32u : (len - off);
            const uint8_t *s = pix_e->pix + off;
            for (uint32_t i = 0u; i < n; i += 4u) {
                uint32_t w = 0u;
                memcpy(&w, s + i, (i + 4u <= n) ? 4u : (n - i));
                h = (h ^ (uint64_t)w) * 0x100000001B3ull;
            }
        }
    }
    if (clut_e != NULL && clut_e->clut != NULL && clut_e->clut_size > 0) {
        uint32_t len = (uint32_t)clut_e->clut_size;
        uint32_t off = (len > 96u) ? 64u : 0u;
        uint32_t n = (off + 64u <= len) ? 64u : (len - off);
        const uint8_t *s = clut_e->clut + off;
        for (uint32_t i = 0u; i < n; i += 4u) {
            uint32_t w = 0u;
            memcpy(&w, s + i, (i + 4u <= n) ? 4u : (n - i));
            h = (h ^ (uint64_t)w) * 0x100000001B3ull;
        }
    }
    return h;
}

static void free_tex_slot(ScMenuTexSlot *slot) {
    if (!slot->used) {
        return;
    }
    tex_ht_remove(slot, (int16_t)(slot - g_tex_cache));
    if (g_last_slot == slot) {
        g_last_slot = NULL;
    }
    if (!g_gpu_synced_frame && !aptShouldClose()) {
        C3D_FrameSync();
        g_gpu_synced_frame = 1;
    }
    C3D_TexBind(0, NULL);
    C3D_TexDelete(&slot->tex);
    if (slot->in_vram) {
        if (g_cache_vram_bytes >= slot->bytes) g_cache_vram_bytes -= slot->bytes;
        else g_cache_vram_bytes = 0u;
    } else {
        if (g_cache_fcram_bytes >= slot->bytes) g_cache_fcram_bytes -= slot->bytes;
        else g_cache_fcram_bytes = 0u;
    }
    memset(slot, 0, sizeof(*slot));
}

static int ensure_decode_buffers(void) {
    if (g_gs_pix_buf == NULL) {
        g_gs_pix_buf = (uint8_t *)malloc(GS_PIX_BUF_BYTES);
    }
    if (g_gs_clut_buf == NULL) {
        g_gs_clut_buf = (uint8_t *)malloc(GS_CLUT_BUF_BYTES);
    }
    return (g_gs_pix_buf != NULL && g_gs_clut_buf != NULL);
}

static void free_decode_buffers(void) {
    free(g_gs_pix_buf);
    free(g_gs_clut_buf);
    g_gs_pix_buf = NULL;
    g_gs_clut_buf = NULL;
}

static uint16_t clamp_pow2_dim(uint32_t d, uint32_t max_d) {
    uint32_t v = 8u;
    while (v < d && v < max_d) {
        v <<= 1;
    }
    if (v > max_d) v = max_d;
    return (uint16_t)v;
}

static ScMenuTexSlot *cache_get_or_decode(const Bt3TexEntry *pix_e,
                                          const Bt3TexEntry *clut_e,
                                          uint32_t cbp_delta,
                                          uint32_t csa_override,
                                          int use_csa_override,
                                          uint32_t max_dim,
                                          int skip_hash,
                                          int scale_rgb_override) {
    if (pix_e == NULL || pix_e->pix == NULL || pix_e->pix_size <= 0) {
        return NULL;
    }
    if (clut_e == NULL) {
        clut_e = pix_e;
    }
    uint32_t csa = use_csa_override ? (csa_override & 0x1Fu)
                                    : (uint32_t)((pix_e->tex0 >> 56) & 0x1Fu);
    uint32_t cbp_csa = (cbp_delta << 8) | csa;

    /* O(1) same-frame fast path (e.g. consecutive font glyphs / repeated sprites). */
    if (g_last_slot != NULL && g_last_slot->used &&
        g_last_slot->last_frame == g_frame_seq &&
        g_last_slot->pix_ptr == pix_e->pix &&
        g_last_slot->clut_ptr == clut_e->clut &&
        g_last_slot->tex0 == pix_e->tex0 &&
        g_last_slot->cbp_csa == cbp_csa) {
        return g_last_slot;
    }

    /* O(1) hash-table lookup; only hash pixel/CLUT bytes once per frame per slot. */
    uint64_t hash = 0ull;
    int have_hash = 0;
    ScMenuTexSlot *hit = tex_ht_find(pix_e->pix, clut_e->clut, pix_e->tex0, cbp_csa);
    if (hit != NULL) {
        if (skip_hash || hit->last_frame == g_frame_seq) {
            hit->last_frame = g_frame_seq;
            g_last_slot = hit;
            return hit;
        }
        hash = hash_tex_content(pix_e, clut_e, cbp_delta, csa);
        have_hash = 1;
        if (hit->content_hash == hash) {
            hit->last_frame = g_frame_seq;
            g_last_slot = hit;
            return hit;
        }
        /* Same pointer/key with overwritten contents (e.g. CharSel portrait swap): replace in place. */
        free_tex_slot(hit);
    }

    ScMenuTexSlot *empty = hit;
    ScMenuTexSlot *lru = &g_tex_cache[0];
    if (empty == NULL) {
        uint32_t scan_end = g_cache_high_water < SC_MGFX_CACHE_SLOTS ? g_cache_high_water : SC_MGFX_CACHE_SLOTS;
        for (uint32_t i = 0u; i < scan_end; ++i) {
            ScMenuTexSlot *s = &g_tex_cache[i];
            if (!s->used) {
                empty = s;
                break;
            }
            if (s->last_frame < lru->last_frame) {
                lru = s;
            }
        }
        if (empty == NULL && g_cache_high_water < SC_MGFX_CACHE_SLOTS) {
            empty = &g_tex_cache[g_cache_high_water];
        }
    }
    if (!skip_hash && !have_hash) {
        hash = hash_tex_content(pix_e, clut_e, cbp_delta, csa);
    }

    init_lut_tables();
    /* Cache miss: decode GS pixels + CLUT into RGBA4444 texture. */
    if (!ensure_decode_buffers()) {
        return NULL;
    }

    uint64_t tex0 = pix_e->tex0;
    uint32_t tbw  = (uint32_t)((tex0 >> 14) & 0x3Fu);
    uint32_t psm  = (uint32_t)((tex0 >> 20) & 0x3Fu);
    uint32_t orig_w = 1u << ((tex0 >> 26) & 0xFu);
    uint32_t orig_h = 1u << ((tex0 >> 30) & 0xFu);
    uint32_t cpsm = (uint32_t)((tex0 >> 51) & 0xFu);
    if (orig_w == 0u || orig_h == 0u || orig_w > 1024u || orig_h > 1024u) {
        return NULL;
    }

    /* Direct linear fast-path: skip g_gs_pix_buf memset + GS swizzle + unswizzle for full-image same-format uploads. */
    uint32_t pix_dbw  = pix_e->pix_blt & 0x3Fu;
    uint32_t pix_dpsm = (pix_e->pix_blt >> 8) & 0x3Fu;
    uint32_t bits = gs_psm_bits(psm);
    uint32_t psm_zx = ((psm & 0x30u) == 0x30u) ? 0x18u : 0u;
    uint32_t psm_base = psm_zx ? (psm & 0x0Fu) : psm;
    ScGsLinearPkt pix_lp;
    int pix_direct = 0;
    if (psm_zx == 0u && pix_dpsm == psm &&
        (psm_base == GS_PSM_T8 || psm_base == GS_PSM_T4 || psm_base == GS_PSM_CT32) &&
        gs_parse_packet_linear(pix_e->pix, (uint32_t)pix_e->pix_size, &pix_lp) &&
        pix_lp.dsax == 0u && pix_lp.dsay == 0u &&
        pix_lp.rrw == orig_w && pix_lp.rrh == orig_h &&
        pix_lp.raw_bytes >= ((orig_w * orig_h * bits) >> 3)) {
        pix_direct = 1;
    } else {
        uint32_t clear_sz = (((tbw > 0u ? tbw : 1u) * 64u * orig_h * bits) >> 3);
        if ((uint32_t)pix_e->pix_size > clear_sz) {
            clear_sz = (uint32_t)pix_e->pix_size;
        }
        clear_sz = (clear_sz + 8191u) & ~8191u;
        if (clear_sz < 8192u) clear_sz = 8192u;
        if (clear_sz > GS_PIX_BUF_BYTES) clear_sz = GS_PIX_BUF_BYTES;
        memset(g_gs_pix_buf, 0, clear_sz);
        if (!gs_upload_packet_to_buf(g_gs_pix_buf, GS_PIX_BUF_BYTES,
                                     pix_e->pix, (uint32_t)pix_e->pix_size,
                                     0u, pix_dbw, pix_dpsm)) {
            return NULL;
        }
    }

    uint16_t pal[256];
    if (bits == 8u || bits == 4u) {
        memset(pal, 0, sizeof(pal));
        if (clut_e->clut != NULL && clut_e->clut_size > 0) {
            uint32_t clut_dbw  = clut_e->clut_blt & 0x3Fu;
            uint32_t clut_dpsm = (clut_e->clut_blt >> 8) & 0x3Fu;
            uint32_t cbp_rel = cbp_delta & 0x3Fu;
            int scale_rgb = (scale_rgb_override >= 0) ? scale_rgb_override : (use_csa_override ? 1 : 0);
            uint32_t c_bpp = (cpsm == GS_PSM_CT32) ? 4u : ((cpsm == GS_PSM_CT16 || cpsm == GS_PSM_CT16S) ? 2u : 0u);
            ScGsLinearPkt clp;
            int clut_direct = 0;
            if (c_bpp != 0u && cbp_rel == 0u && clut_dpsm == cpsm &&
                gs_parse_packet_linear(clut_e->clut, (uint32_t)clut_e->clut_size, &clp) &&
                clp.dsax == 0u && clp.dsay == 0u) {
                if (bits == 8u && clp.rrw == 16u && clp.rrh == 16u && clp.raw_bytes >= 256u * c_bpp) {
                    clut_direct = 1;
                    for (uint32_t idx = 0u; idx < 256u; ++idx) {
                        uint32_t swiz = (idx & 0xE7u) | ((idx & 8u) << 1) | ((idx & 0x10u) >> 1);
                        uint32_t raw = 0u;
                        if (c_bpp == 4u) {
                            memcpy(&raw, clp.raw + swiz * 4u, 4u);
                        } else {
                            uint16_t raw16 = 0u;
                            memcpy(&raw16, clp.raw + swiz * 2u, 2u);
                            raw = raw16;
                        }
                        pal[idx] = expand_gs_color_rgba4(raw, cpsm, scale_rgb);
                    }
                } else if (bits == 4u && (csa & 0x0Fu) == 0u &&
                           clp.rrw == 8u && clp.rrh == 2u && clp.raw_bytes >= 16u * c_bpp) {
                    clut_direct = 1;
                    for (uint32_t idx = 0u; idx < 16u; ++idx) {
                        uint32_t raw = 0u;
                        if (c_bpp == 4u) {
                            memcpy(&raw, clp.raw + idx * 4u, 4u);
                        } else {
                            uint16_t raw16 = 0u;
                            memcpy(&raw16, clp.raw + idx * 2u, 2u);
                            raw = raw16;
                        }
                        pal[idx] = expand_gs_color_rgba4(raw, cpsm, scale_rgb);
                    }
                }
            }
            if (!clut_direct) {
                memset(g_gs_clut_buf, 0, GS_CLUT_BUF_BYTES);
                (void)gs_upload_packet_to_buf(g_gs_clut_buf, GS_CLUT_BUF_BYTES,
                                              clut_e->clut, (uint32_t)clut_e->clut_size,
                                              0u, clut_dbw, clut_dpsm);
                if (bits == 8u) {
                    for (uint32_t idx = 0u; idx < 256u; ++idx) {
                        uint32_t swiz = (idx & 0xE7u) | ((idx & 8u) << 1) | ((idx & 0x10u) >> 1);
                        uint32_t raw = gs_read_pixel(g_gs_clut_buf, GS_CLUT_BUF_BYTES - 1u,
                                                     cbp_rel, 1u, cpsm, swiz & 15u, swiz >> 4);
                        pal[idx] = expand_gs_color_rgba4(raw, cpsm, scale_rgb);
                    }
                } else {
                    uint32_t csa_ofs = (csa & 0x0Fu) * 16u;
                    for (uint32_t idx = 0u; idx < 16u; ++idx) {
                        uint32_t raw;
                        if (csa_ofs != 0u) {
                            uint32_t s = idx + csa_ofs;
                            uint32_t swiz = (s & 0xE7u) | ((s & 8u) << 1) | ((s & 0x10u) >> 1);
                            raw = gs_read_pixel(g_gs_clut_buf, GS_CLUT_BUF_BYTES - 1u,
                                                cbp_rel, 1u, cpsm, swiz & 15u, swiz >> 4);
                        } else {
                            raw = gs_read_pixel(g_gs_clut_buf, GS_CLUT_BUF_BYTES - 1u,
                                                cbp_rel, 1u, cpsm, idx & 7u, idx >> 3);
                        }
                        pal[idx] = expand_gs_color_rgba4(raw, cpsm, scale_rgb);
                    }
                }
            }
        }
    }

    /* Cap non-font menu textures at 256x256 (128 KiB RGBA4) for the 400x240 3DS screen:
     * cuts linear FCRAM usage in half (~2.9 MiB instead of 5.7 MiB) so large panels like
     * Battle Settings never run out of linear heap while keeping font atlases crisp. */
    uint16_t dst_w = clamp_pow2_dim(orig_w, max_dim);
    uint16_t dst_h = clamp_pow2_dim(orig_h, max_dim);
    uint32_t sx_shift = 0u;
    uint32_t sy_shift = 0u;
    while ((orig_w >> sx_shift) > dst_w) sx_shift++;
    while ((orig_h >> sy_shift) > dst_h) sy_shift++;

    uint32_t tex_bytes = (uint32_t)dst_w * (uint32_t)dst_h * 2u;

    /* Try VRAM first during menus (when vram_cap > 0 and texture fits in 128 KiB staging buffer)
     * so high-overdraw BT3 Flash layers sample from fast on-chip VRAM instead of FCRAM. */
    int want_vram = (g_cache_vram_cap > 0u && tex_bytes <= SC_MGFX_STAGING_MAX) ? 1 : 0;
    if (want_vram) {
        while (g_cache_vram_bytes + tex_bytes > g_cache_vram_cap) {
            ScMenuTexSlot *victim = NULL;
            for (uint32_t i = 0u; i < g_cache_high_water; ++i) {
                ScMenuTexSlot *cand = &g_tex_cache[i];
                if (cand->used && cand->in_vram && cand->last_frame < g_frame_seq) {
                    if (victim == NULL || cand->last_frame < victim->last_frame) {
                        victim = cand;
                    }
                }
            }
            if (victim == NULL) {
                want_vram = 0;
                break;
            }
            free_tex_slot(victim);
            if (empty == NULL) {
                empty = victim;
            }
        }
    }

    if (!want_vram) {
        /* Proactively evict oldest non-current-frame FCRAM textures to stay within FCRAM cap
         * and guarantee headroom in linear heap (prevents Battle Settings right half drop). */
        while ((g_cache_fcram_bytes + tex_bytes > g_cache_fcram_cap) ||
               (linearSpaceFree() < tex_bytes + (256u * 1024u))) {
            ScMenuTexSlot *victim = NULL;
            for (uint32_t i = 0u; i < g_cache_high_water; ++i) {
                ScMenuTexSlot *cand = &g_tex_cache[i];
                if (cand->used && !cand->in_vram && cand->last_frame < g_frame_seq) {
                    if (victim == NULL || cand->last_frame < victim->last_frame) {
                        victim = cand;
                    }
                }
            }
            if (victim == NULL) {
                break;
            }
            free_tex_slot(victim);
            if (empty == NULL) {
                empty = victim;
            }
        }
    }

    ScMenuTexSlot *slot = (empty != NULL) ? empty : lru;
    if (slot->used) {
        if (slot->last_frame == g_frame_seq) {
            return NULL;
        }
        free_tex_slot(slot);
    }

    int in_vram = 0;
    bool ok = false;
    if (want_vram) {
        if (g_tex_staging == NULL) {
            g_tex_staging = (uint16_t *)linearAlloc(SC_MGFX_STAGING_MAX);
        }
        if (g_tex_staging != NULL) {
            ok = C3D_TexInitVRAM(&slot->tex, dst_w, dst_h, GPU_RGBA4);
            if (ok) {
                in_vram = 1;
            }
        }
    }
    if (!ok) {
        ok = C3D_TexInit(&slot->tex, dst_w, dst_h, GPU_RGBA4);
    }
    if (!ok) {
        /* Evict any remaining non-current-frame entries and retry. */
        for (uint32_t i = 0u; i < g_cache_high_water; ++i) {
            if (g_tex_cache[i].used && g_tex_cache[i].last_frame < g_frame_seq) {
                free_tex_slot(&g_tex_cache[i]);
            }
        }
        ok = C3D_TexInit(&slot->tex, dst_w, dst_h, GPU_RGBA4);
    }
    if (!ok && (dst_w > 64u || dst_h > 64u)) {
        /* Last-resort 2x downscale so large UI panels never vanish under tight linear RAM. */
        if (dst_w > 64u) { dst_w >>= 1; sx_shift++; }
        if (dst_h > 64u) { dst_h >>= 1; sy_shift++; }
        tex_bytes = (uint32_t)dst_w * (uint32_t)dst_h * 2u;
        ok = C3D_TexInit(&slot->tex, dst_w, dst_h, GPU_RGBA4);
    }
    if (!ok) {
        return NULL;
    }

    /* Decode directly into 8x8 Morton-swizzled RGBA4444 (staging buffer for VRAM, or slot->tex.data for FCRAM). */
    uint16_t *dst_px = in_vram ? g_tex_staging : (uint16_t *)slot->tex.data;
    uint32_t out_pos = 0u;
    uint32_t pix_mask = GS_PIX_BUF_BYTES - 1u;
    uint32_t eff_bw = (tbw == 0u) ? 1u : tbw;

    if (pix_direct && psm_base == GS_PSM_T8) {
        const uint8_t *src = pix_lp.raw;
        for (uint32_t ty = 0u; ty < dst_h; ty += 8u) {
            uint32_t row_ofs[8];
            for (uint32_t my = 0u; my < 8u; ++my) {
                uint32_t sy = (dst_h - 1u - (ty + my)) << sy_shift;
                if (sy >= orig_h) sy = orig_h - 1u;
                row_ofs[my] = sy * orig_w;
            }
            for (uint32_t tx = 0u; tx < dst_w; tx += 8u) {
                uint32_t col_x[8];
                for (uint32_t mx = 0u; mx < 8u; ++mx) {
                    uint32_t sx = (tx + mx) << sx_shift;
                    if (sx >= orig_w) sx = orig_w - 1u;
                    col_x[mx] = sx;
                }
                for (uint32_t m = 0u; m < 64u; ++m) {
                    uint32_t ml = g_morton_lut[m];
                    dst_px[out_pos++] = pal[src[row_ofs[ml >> 3] + col_x[ml & 7u]]];
                }
            }
        }
    } else if (pix_direct && psm_base == GS_PSM_T4) {
        const uint8_t *src = pix_lp.raw;
        for (uint32_t ty = 0u; ty < dst_h; ty += 8u) {
            uint32_t row_ofs[8];
            for (uint32_t my = 0u; my < 8u; ++my) {
                uint32_t sy = (dst_h - 1u - (ty + my)) << sy_shift;
                if (sy >= orig_h) sy = orig_h - 1u;
                row_ofs[my] = sy * orig_w;
            }
            for (uint32_t tx = 0u; tx < dst_w; tx += 8u) {
                uint32_t col_x[8];
                for (uint32_t mx = 0u; mx < 8u; ++mx) {
                    uint32_t sx = (tx + mx) << sx_shift;
                    if (sx >= orig_w) sx = orig_w - 1u;
                    col_x[mx] = sx;
                }
                for (uint32_t m = 0u; m < 64u; ++m) {
                    uint32_t ml = g_morton_lut[m];
                    uint32_t lin = row_ofs[ml >> 3] + col_x[ml & 7u];
                    uint8_t b = src[lin >> 1];
                    dst_px[out_pos++] = pal[(lin & 1u) ? (b >> 4) : (b & 0x0Fu)];
                }
            }
        }
    } else if (pix_direct && psm_base == GS_PSM_CT32) {
        const uint8_t *src = pix_lp.raw;
        for (uint32_t ty = 0u; ty < dst_h; ty += 8u) {
            uint32_t row_ofs[8];
            for (uint32_t my = 0u; my < 8u; ++my) {
                uint32_t sy = (dst_h - 1u - (ty + my)) << sy_shift;
                if (sy >= orig_h) sy = orig_h - 1u;
                row_ofs[my] = sy * orig_w;
            }
            for (uint32_t tx = 0u; tx < dst_w; tx += 8u) {
                uint32_t col_x[8];
                for (uint32_t mx = 0u; mx < 8u; ++mx) {
                    uint32_t sx = (tx + mx) << sx_shift;
                    if (sx >= orig_w) sx = orig_w - 1u;
                    col_x[mx] = sx;
                }
                for (uint32_t m = 0u; m < 64u; ++m) {
                    uint32_t ml = g_morton_lut[m];
                    uint32_t v;
                    memcpy(&v, src + ((row_ofs[ml >> 3] + col_x[ml & 7u]) << 2), 4u);
                    uint32_t r = v & 0xFFu;
                    uint32_t g = (v >> 8) & 0xFFu;
                    uint32_t b = (v >> 16) & 0xFFu;
                    uint32_t al = (v >> 24) & 0xFFu;
                    al = (al >= 0x80u) ? 255u : ((al * 255u + 64u) >> 7);
                    dst_px[out_pos++] = (uint16_t)(((r >> 4) << 12) | ((g >> 4) << 8) | ((b >> 4) << 4) | (al >> 4));
                }
            }
        }
    } else if (psm_base == GS_PSM_T8) {
        uint32_t bw_half = eff_bw >> 1;
        if (sx_shift == 0u && sy_shift == 0u && dst_w == orig_w && dst_h == orig_h &&
            dst_w >= 8u && dst_h >= 8u) {
            for (uint32_t ty = 0u; ty < dst_h; ty += 8u) {
                uint32_t sy_base = dst_h - 8u - ty;
                uint32_t qy_shift = ((sy_base >> 3) & 1u) << 1;
                uint32_t y_page = ((sy_base >> 1) & ~0x1Fu) * bw_half;
                const uint8_t *blk_row = k_blk32[(sy_base >> 4) & 3u];
                for (uint32_t tx = 0u; tx < dst_w; tx += 8u) {
                    uint32_t blk_ofs = ((y_page + ((tx >> 2) & ~0x1Fu) + blk_row[(tx >> 4) & 7u]) << 8) & pix_mask;
                    const uint8_t *blk = g_gs_pix_buf + blk_ofs;
                    const uint8_t *lut = g_morton_t8_1x[qy_shift | ((tx >> 3) & 1u)];
                    for (uint32_t m = 0u; m < 64u; ++m) {
                        dst_px[out_pos++] = pal[blk[lut[m]]];
                    }
                }
            }
        } else if (sx_shift == 1u && sy_shift == 1u && ((uint32_t)dst_w << 1) == orig_w && ((uint32_t)dst_h << 1) == orig_h &&
                   orig_w >= 16u && orig_h >= 16u) {
            for (uint32_t ty = 0u; ty < dst_h; ty += 8u) {
                uint32_t sy_base = (dst_h - 8u - ty) << 1;
                uint32_t y_page = ((sy_base >> 1) & ~0x1Fu) * bw_half;
                const uint8_t *blk_row = k_blk32[(sy_base >> 4) & 3u];
                for (uint32_t tx = 0u; tx < dst_w; tx += 8u) {
                    uint32_t sx_base = tx << 1;
                    uint32_t blk_ofs = ((y_page + ((sx_base >> 2) & ~0x1Fu) + blk_row[(sx_base >> 4) & 7u]) << 8) & pix_mask;
                    const uint8_t *blk = g_gs_pix_buf + blk_ofs;
                    for (uint32_t m = 0u; m < 64u; ++m) {
                        dst_px[out_pos++] = pal[blk[g_morton_t8_2x[m]]];
                    }
                }
            }
        } else {
            for (uint32_t ty = 0u; ty < dst_h; ty += 8u) {
                for (uint32_t tx = 0u; tx < dst_w; tx += 8u) {
                    for (uint32_t m = 0u; m < 64u; ++m) {
                        uint32_t mx = g_morton_lut[m] & 7u;
                        uint32_t my = g_morton_lut[m] >> 3;
                        uint32_t sy = (dst_h - 1u - (ty + my)) << sy_shift;
                        uint32_t sx = (tx + mx) << sx_shift;
                        if (sx >= orig_w) sx = orig_w - 1u;
                        if (sy >= orig_h) sy = orig_h - 1u;
                        uint32_t a = ((((sy >> 1) & ~0x1Fu) * bw_half + ((sx >> 2) & ~0x1Fu) +
                                       k_blk32[(sy >> 4) & 3u][(sx >> 4) & 7u]) << 8) +
                                     g_col8[sy & 15u][sx & 15u];
                        dst_px[out_pos++] = pal[g_gs_pix_buf[a & pix_mask]];
                    }
                }
            }
        }
    } else if (psm_base == GS_PSM_T4) {
        uint32_t bw_half = eff_bw >> 1;
        if (sx_shift == 0u && sy_shift == 0u && dst_w == orig_w && dst_h == orig_h &&
            dst_w >= 8u && dst_h >= 8u) {
            for (uint32_t ty = 0u; ty < dst_h; ty += 8u) {
                uint32_t sy_base = dst_h - 8u - ty;
                uint32_t qy_shift = ((sy_base >> 3) & 1u) << 2;
                uint32_t y_page = ((sy_base >> 2) & ~0x1Fu) * bw_half;
                const uint8_t *blk_row = k_blk16[(sy_base >> 4) & 7u];
                for (uint32_t tx = 0u; tx < dst_w; tx += 8u) {
                    uint32_t blk_ofs = ((y_page + ((tx >> 2) & ~0x1Fu) + blk_row[(tx >> 5) & 3u]) << 8) & pix_mask;
                    const uint8_t *blk = g_gs_pix_buf + blk_ofs;
                    const uint16_t *lut = g_morton_t4_1x[qy_shift | ((tx >> 3) & 3u)];
                    for (uint32_t m = 0u; m < 64u; ++m) {
                        uint32_t nib = lut[m];
                        uint8_t b = blk[nib >> 1];
                        dst_px[out_pos++] = pal[(nib & 1u) ? (b >> 4) : (b & 0x0Fu)];
                    }
                }
            }
        } else if (sx_shift == 1u && sy_shift == 1u && ((uint32_t)dst_w << 1) == orig_w && ((uint32_t)dst_h << 1) == orig_h &&
                   orig_w >= 16u && orig_h >= 16u) {
            for (uint32_t ty = 0u; ty < dst_h; ty += 8u) {
                uint32_t sy_base = (dst_h - 8u - ty) << 1;
                uint32_t y_page = ((sy_base >> 2) & ~0x1Fu) * bw_half;
                const uint8_t *blk_row = k_blk16[(sy_base >> 4) & 7u];
                for (uint32_t tx = 0u; tx < dst_w; tx += 8u) {
                    uint32_t sx_base = tx << 1;
                    uint32_t blk_ofs = ((y_page + ((sx_base >> 2) & ~0x1Fu) + blk_row[(sx_base >> 5) & 3u]) << 8) & pix_mask;
                    const uint8_t *blk = g_gs_pix_buf + blk_ofs;
                    const uint16_t *lut = g_morton_t4_2x[(sx_base >> 4) & 1u];
                    for (uint32_t m = 0u; m < 64u; ++m) {
                        uint32_t nib = lut[m];
                        uint8_t b = blk[nib >> 1];
                        dst_px[out_pos++] = pal[(nib & 1u) ? (b >> 4) : (b & 0x0Fu)];
                    }
                }
            }
        } else {
            for (uint32_t ty = 0u; ty < dst_h; ty += 8u) {
                for (uint32_t tx = 0u; tx < dst_w; tx += 8u) {
                    for (uint32_t m = 0u; m < 64u; ++m) {
                        uint32_t mx = g_morton_lut[m] & 7u;
                        uint32_t my = g_morton_lut[m] >> 3;
                        uint32_t sy = (dst_h - 1u - (ty + my)) << sy_shift;
                        uint32_t sx = (tx + mx) << sx_shift;
                        if (sx >= orig_w) sx = orig_w - 1u;
                        if (sy >= orig_h) sy = orig_h - 1u;
                        uint32_t a = ((((sy >> 2) & ~0x1Fu) * bw_half + ((sx >> 2) & ~0x1Fu) +
                                       k_blk16[(sy >> 4) & 7u][(sx >> 5) & 3u]) << 9) +
                                     g_col4[sy & 15u][sx & 31u];
                        uint8_t b = g_gs_pix_buf[(a >> 1) & pix_mask];
                        dst_px[out_pos++] = pal[(a & 1u) ? (b >> 4) : (b & 0x0Fu)];
                    }
                }
            }
        }
    } else if (psm_base == GS_PSM_CT32) {
        const uint32_t *pix32 = (const uint32_t *)g_gs_pix_buf;
        uint32_t mask32 = pix_mask >> 2;
        for (uint32_t ty = 0u; ty < dst_h; ty += 8u) {
            for (uint32_t tx = 0u; tx < dst_w; tx += 8u) {
                for (uint32_t m = 0u; m < 64u; ++m) {
                    uint32_t mx = g_morton_lut[m] & 7u;
                    uint32_t my = g_morton_lut[m] >> 3;
                    uint32_t sy = (dst_h - 1u - (ty + my)) << sy_shift;
                    uint32_t sx = (tx + mx) << sx_shift;
                    if (sx >= orig_w) sx = orig_w - 1u;
                    if (sy >= orig_h) sy = orig_h - 1u;
                    uint32_t a = (((sy & ~0x1Fu) * eff_bw + ((sx >> 1) & ~0x1Fu) +
                                   (k_blk32[(sy >> 3) & 3u][(sx >> 3) & 7u] ^ psm_zx)) << 6) +
                                 k_col32[sy & 7u][sx & 7u];
                    uint32_t v = pix32[a & mask32];
                    uint32_t r = v & 0xFFu;
                    uint32_t g = (v >> 8) & 0xFFu;
                    uint32_t b = (v >> 16) & 0xFFu;
                    uint32_t al = (v >> 24) & 0xFFu;
                    al = (al >= 0x80u) ? 255u : ((al * 255u + 64u) >> 7);
                    dst_px[out_pos++] = (uint16_t)(((r >> 4) << 12) | ((g >> 4) << 8) | ((b >> 4) << 4) | (al >> 4));
                }
            }
        }
    } else {
        for (uint32_t ty = 0u; ty < dst_h; ty += 8u) {
            for (uint32_t tx = 0u; tx < dst_w; tx += 8u) {
                for (uint32_t m = 0u; m < 64u; ++m) {
                    uint32_t mx = g_morton_lut[m] & 7u;
                    uint32_t my = g_morton_lut[m] >> 3;
                    uint32_t sy = (dst_h - 1u - (ty + my)) << sy_shift;
                    uint32_t sx = (tx + mx) << sx_shift;
                    if (sx >= orig_w) sx = orig_w - 1u;
                    if (sy >= orig_h) sy = orig_h - 1u;
                    uint32_t c = gs_read_pixel(g_gs_pix_buf, pix_mask,
                                               0u, tbw, psm, sx, sy);
                    uint16_t px = (bits == 8u || bits == 4u)
                                      ? pal[c & 0xFFu]
                                      : expand_gs_color_rgba4(c, psm, 0);
                    dst_px[out_pos++] = px;
                }
            }
        }
    }

    if (in_vram) {
        GSPGPU_FlushDataCache(g_tex_staging, tex_bytes);
        C3D_TexLoadImage(&slot->tex, g_tex_staging, GPU_TEXFACE_2D, 0);
    } else {
        GSPGPU_FlushDataCache(slot->tex.data, tex_bytes);
    }
    C3D_TexSetFilter(&slot->tex, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&slot->tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);

    slot->used = 1;
    slot->pix_ptr = pix_e->pix;
    slot->clut_ptr = clut_e->clut;
    slot->tex0 = pix_e->tex0;
    slot->cbp_csa = cbp_csa;
    slot->content_hash = hash;
    slot->last_frame = g_frame_seq;
    slot->orig_w = (uint16_t)orig_w;
    slot->orig_h = (uint16_t)orig_h;
    slot->tex_w = dst_w;
    slot->tex_h = dst_h;
    slot->bytes = tex_bytes;
    slot->in_vram = (uint8_t)in_vram;
    {
        uint32_t idx = (uint32_t)(slot - g_tex_cache);
        if (idx + 1u > g_cache_high_water) {
            g_cache_high_water = idx + 1u;
        }
        tex_ht_insert((int16_t)idx);
    }
    if (in_vram) {
        g_cache_vram_bytes += tex_bytes;
    } else {
        g_cache_fcram_bytes += tex_bytes;
    }
    g_last_slot = slot;
    return slot;
}

/* ---- GS TBP/CBP registry for Font_PutSprite / FontIcon ---- */

#define SC_GS_REG_SLOTS 128u

typedef struct ScGsRegBinding {
    int32_t            bp;
    const Bt3TexEntry *entry;
} ScGsRegBinding;

static ScGsRegBinding g_tbp_reg[SC_GS_REG_SLOTS];
static ScGsRegBinding g_cbp_reg[SC_GS_REG_SLOTS];
static uint32_t       g_tbp_high = 0u;
static uint32_t       g_cbp_high = 0u;

static void gs_reg_set(ScGsRegBinding *tbl, uint32_t *high, int32_t bp, const Bt3TexEntry *e, int32_t clear_span) {
    /* Clear any stale sub-block bindings overwritten by a multi-block upload (e.g. Font CLUT at 0x2A00..0x2A03
     * overwriting BtlMenu CLUTs previously uploaded at 0x2A01..0x2A03). */
    uint32_t limit = *high;
    if (clear_span > 1) {
        for (uint32_t i = 0u; i < limit; ++i) {
            if (tbl[i].entry != NULL && tbl[i].bp > bp && tbl[i].bp < bp + clear_span) {
                tbl[i].entry = NULL;
                tbl[i].bp = 0;
            }
        }
    }
    int32_t free_i = -1;
    for (uint32_t i = 0u; i < limit; ++i) {
        if (tbl[i].entry != NULL && tbl[i].bp == bp) {
            tbl[i].entry = e;
            return;
        }
        if (tbl[i].entry == NULL && free_i < 0) {
            free_i = (int32_t)i;
        }
    }
    uint32_t idx;
    if (free_i >= 0) {
        idx = (uint32_t)free_i;
    } else if (limit < SC_GS_REG_SLOTS) {
        idx = limit;
        *high = limit + 1u;
    } else {
        idx = (uint32_t)bp % SC_GS_REG_SLOTS;
    }
    tbl[idx].bp = bp;
    tbl[idx].entry = e;
}

static const Bt3TexEntry *gs_reg_find_tbp(int32_t tbp) {
    for (uint32_t i = 0u; i < g_tbp_high; ++i) {
        if (g_tbp_reg[i].entry != NULL && g_tbp_reg[i].bp == tbp) {
            return g_tbp_reg[i].entry;
        }
    }
    return NULL;
}

/* Font CLUTs occupy cbp..cbp+3 (one 4-block upload); match base <= cbp < base + 8. */
static const Bt3TexEntry *gs_reg_find_cbp(int32_t cbp, uint32_t *delta_out) {
    const Bt3TexEntry *best = NULL;
    int32_t best_delta = 1000;
    for (uint32_t i = 0u; i < g_cbp_high; ++i) {
        if (g_cbp_reg[i].entry != NULL) {
            int32_t d = cbp - g_cbp_reg[i].bp;
            if (d >= 0 && d < 8 && d < best_delta) {
                best_delta = d;
                best = g_cbp_reg[i].entry;
            }
        }
    }
    if (delta_out != NULL) {
        *delta_out = (best != NULL) ? (uint32_t)best_delta : 0u;
    }
    return best;
}

/* ---- Per-frame batched PICA200 2D command queue ---- */

#define SC_MGFX_MAX_VERTS   8192u
#define SC_MGFX_MAX_BATCHES 1024u

typedef enum ScMenuBlendMode {
    SC_MGFX_MODE_ALPHA      = 0,
    SC_MGFX_MODE_ADD        = 1,
    SC_MGFX_MODE_SUB        = 2,
    SC_MGFX_MODE_MASK_CLEAR = 3,
    SC_MGFX_MODE_MASK_SET   = 4,
    SC_MGFX_MODE_MASK_ALPHA = 5,
    SC_MGFX_MODE_MASK_ADD   = 6,
    SC_MGFX_MODE_MASK_SUB   = 7
} ScMenuBlendMode;

typedef struct ScMenuBatch {
    C3D_Tex *tex;
    uint16_t start;
    uint16_t count;
    uint8_t  mode;
    uint8_t  is_tex;
    uint8_t  repeat;
    uint8_t  has_scissor;
    int16_t  sc_x0, sc_y0, sc_x1, sc_y1;
} ScMenuBatch;

static int              g_mgfx_inited   = 0;
static int              g_mgfx_active   = 0;
static shaderProgram_s *g_mgfx_prog     = NULL;
static int              g_mgfx_u_mvp    = -1;
static int              g_mgfx_u_tint   = -1;
static C3D_Mtx          g_mgfx_ortho;
static C3D_AttrInfo     g_mgfx_attr;
static ScStageVertex   *g_mgfx_vbo[2]   = { NULL, NULL };
static uint32_t         g_mgfx_vbo_idx  = 0u;
static uint32_t         g_mgfx_vcount   = 0u;
static ScMenuBatch      g_mgfx_batches[SC_MGFX_MAX_BATCHES];
static uint32_t         g_mgfx_nbatches = 0u;
static uint32_t         g_mgfx_last_quads = 0u;

static int              g_cur_has_scissor = 0;
static int16_t          g_cur_sc[4] = { 0, 0, 512, 448 };
static uint8_t          g_frame_fade_rgba[4] = { 0u, 0u, 0u, 0u };

int sc_menu_gfx_init(shaderProgram_s *stage_prog, int u_mvp_loc, int u_tint_loc) {
    if (g_mgfx_inited) {
        return 1;
    }
    if (stage_prog == NULL) {
        return 0;
    }
    g_mgfx_vbo[0] = (ScStageVertex *)linearAlloc(SC_MGFX_MAX_VERTS * sizeof(ScStageVertex));
    g_mgfx_vbo[1] = (ScStageVertex *)linearAlloc(SC_MGFX_MAX_VERTS * sizeof(ScStageVertex));
    if (g_mgfx_vbo[0] == NULL || g_mgfx_vbo[1] == NULL) {
        if (g_mgfx_vbo[0] != NULL) { linearFree(g_mgfx_vbo[0]); g_mgfx_vbo[0] = NULL; }
        if (g_mgfx_vbo[1] != NULL) { linearFree(g_mgfx_vbo[1]); g_mgfx_vbo[1] = NULL; }
        return 0;
    }
    g_mgfx_vbo_idx = 0u;
    g_mgfx_prog = stage_prog;
    g_mgfx_u_mvp = u_mvp_loc;
    g_mgfx_u_tint = u_tint_loc;
    Mtx_OrthoTilt(&g_mgfx_ortho, 0.0f, 512.0f, 448.0f, 0.0f, -1.0f, 1.0f, false);
    AttrInfo_Init(&g_mgfx_attr);
    AttrInfo_AddLoader(&g_mgfx_attr, 0, GPU_FLOAT, 3);
    AttrInfo_AddLoader(&g_mgfx_attr, 1, GPU_FLOAT, 2);
    AttrInfo_AddLoader(&g_mgfx_attr, 2, GPU_UNSIGNED_BYTE, 4);
    memset(g_tex_cache, 0, sizeof(g_tex_cache));
    tex_ht_reset();
    memset(g_tbp_reg, 0, sizeof(g_tbp_reg));
    memset(g_cbp_reg, 0, sizeof(g_cbp_reg));
    g_tbp_high = 0u;
    g_cbp_high = 0u;
    g_mgfx_inited = 1;
    return 1;
}

void sc_menu_gfx_clear_cache(void) {
    if (!aptShouldClose()) {
        C3D_FrameSync();
    }
    g_gpu_synced_frame = 1;
    for (uint32_t i = 0u; i < SC_MGFX_CACHE_SLOTS; ++i) {
        free_tex_slot(&g_tex_cache[i]);
    }
    tex_ht_reset();
    if (g_tex_staging != NULL) {
        linearFree(g_tex_staging);
        g_tex_staging = NULL;
    }
    g_cache_vram_bytes = 0u;
    g_cache_fcram_bytes = 0u;
    g_cache_high_water = 0u;
    g_last_slot = NULL;
    free_decode_buffers();
}

void sc_menu_gfx_fini(void) {
    g_mgfx_active = 0;
    sc_menu_gfx_clear_cache();
    memset(g_tbp_reg, 0, sizeof(g_tbp_reg));
    memset(g_cbp_reg, 0, sizeof(g_cbp_reg));
    g_tbp_high = 0u;
    g_cbp_high = 0u;
    for (int i = 0; i < 2; ++i) {
        if (g_mgfx_vbo[i] != NULL) {
            linearFree(g_mgfx_vbo[i]);
            g_mgfx_vbo[i] = NULL;
        }
    }
    g_mgfx_inited = 0;
}

void sc_menu_gfx_set_active(int active) {
    g_mgfx_active = (active && g_mgfx_inited) ? 1 : 0;
    if (!g_mgfx_active) {
        g_mgfx_vcount = 0u;
        g_mgfx_nbatches = 0u;
    }
}

int sc_menu_gfx_is_active(void) {
    return g_mgfx_active;
}

extern void *FontIcon_GetRes(void);

static ScTexPack *g_font_icons_pack = NULL;
static int        g_font_icons_menu_mode = 0;

void sc_menu_gfx_set_font_icons(void *tex_pack, int menu_mode) {
    g_font_icons_pack = (ScTexPack *)tex_pack;
    g_font_icons_menu_mode = menu_mode ? 1 : 0;
}

/* Remap combat-ordered hud_icons.sctex index to 3DS menu controls (menu_pad_hook). */
static uint16_t remap_font_icon_for_menu(uint16_t idx) {
    switch (idx) {
    case 10u: return 11u; /* PS2 Circle   -> 3DS Y */
    case 11u: return 12u; /* PS2 Square   -> 3DS X */
    case 12u: return 13u; /* PS2 Triangle -> 3DS B (back/cancel) */
    case 13u: return 10u; /* PS2 Cross    -> 3DS A (confirm) */
    case 14u: return 15u; /* PS2 L1       -> 3DS L (page/tab) */
    case 20u: return 21u; /* Circle anim  -> Y anim */
    case 21u: return 22u; /* Square anim  -> X anim */
    case 22u: return 23u; /* Triangle anim-> B anim */
    case 23u: return 20u; /* Cross anim   -> A anim */
    case 24u: return 25u; /* Square hold  -> X hold */
    case 25u: return 13u; /* Triangle hold-> B */
    default:  return idx;
    }
}

void sc_menu_gfx_set_fcram_cap(uint32_t max_bytes) {
    g_cache_fcram_cap = (max_bytes >= (256u * 1024u)) ? max_bytes : (256u * 1024u);
}

void sc_menu_gfx_set_vram_cap(uint32_t max_bytes) {
    g_cache_vram_cap = max_bytes;
}

void sc_menu_gfx_set_vfx_max_dim(uint32_t max_dim) {
    if (max_dim < 64u) max_dim = 64u;
    if (max_dim > 256u) max_dim = 256u;
    g_vfx_max_dim = max_dim;
}

C3D_Tex *sc_menu_gfx_get_vfx_tex(const void *pix_entry, const void *clut_entry,
                                 uint32_t csa_override, int use_csa_override) {
    if (!g_mgfx_inited || pix_entry == NULL) {
        return NULL;
    }
    /* Cap battle VFX at g_vfx_max_dim (128x128 on O3DS, 256x256 on N3DS High) and skip per-frame
     * content hash since gEftVram textures are immutable during a match. */
    ScMenuTexSlot *slot = cache_get_or_decode((const Bt3TexEntry *)pix_entry,
                                              (const Bt3TexEntry *)clut_entry,
                                              0u, csa_override, use_csa_override, g_vfx_max_dim, 1, -1);
    if (slot == NULL) {
        return NULL;
    }
    C3D_TexSetWrap(&slot->tex, GPU_REPEAT, GPU_REPEAT);
    return &slot->tex;
}

C3D_Tex *sc_menu_gfx_get_vfx_tex_ex(const void *pix_entry, const void *clut_entry,
                                    uint32_t max_dim, int scale_rgb) {
    if (!g_mgfx_inited || pix_entry == NULL) {
        return NULL;
    }
    /* Hash once per frame (skip_hash=0) so heap-reused transition archives (Earth vs Namek) never alias. */
    ScMenuTexSlot *slot = cache_get_or_decode((const Bt3TexEntry *)pix_entry,
                                              (const Bt3TexEntry *)clut_entry,
                                              0u, 0u, 0, max_dim, 0, scale_rgb);
    if (slot == NULL) {
        return NULL;
    }
    C3D_TexSetWrap(&slot->tex, GPU_REPEAT, GPU_REPEAT);
    return &slot->tex;
}

void sc_menu_gfx_begin_frame(void) {
    g_mgfx_vbo_idx ^= 1u;
    g_mgfx_vcount = 0u;
    g_mgfx_nbatches = 0u;
    g_cur_has_scissor = 0;
    g_cur_sc[0] = 0;
    g_cur_sc[1] = 0;
    g_cur_sc[2] = 512;
    g_cur_sc[3] = 448;
    g_last_slot = NULL;
    g_frame_fade_rgba[0] = 0u;
    g_frame_fade_rgba[1] = 0u;
    g_frame_fade_rgba[2] = 0u;
    g_frame_fade_rgba[3] = 0u;
    g_frame_seq++;
}

void sc_menu_gfx_get_stats(uint32_t *cache_entries, uint32_t *vram_bytes,
                           uint32_t *fcram_bytes, uint32_t *last_quads) {
    if (cache_entries != NULL) {
        uint32_t n = 0u;
        for (uint32_t i = 0u; i < SC_MGFX_CACHE_SLOTS; ++i) {
            if (g_tex_cache[i].used) n++;
        }
        *cache_entries = n;
    }
    if (vram_bytes != NULL)  *vram_bytes  = g_cache_vram_bytes;
    if (fcram_bytes != NULL) *fcram_bytes = g_cache_fcram_bytes;
    if (last_quads != NULL)  *last_quads  = g_mgfx_last_quads;
}

static inline uint8_t ps2_ch_to_u8(int32_t c) {
    if (c <= 0) return 0u;
    if (c >= 0x80) return 255u;
    return (uint8_t)((c * 255 + 64) >> 7);
}

static void push_quad(C3D_Tex *tex, uint8_t is_tex, uint8_t mode, uint8_t repeat,
                      const float px[4], const float py[4],
                      const float tu[4], const float tv[4],
                      uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    ScStageVertex *cur_vbo = g_mgfx_vbo[g_mgfx_vbo_idx];
    if (!g_mgfx_active || cur_vbo == NULL) {
        return;
    }
    if (g_mgfx_vcount + 6u > SC_MGFX_MAX_VERTS) {
        return;
    }

    ScMenuBatch *batch = NULL;
    if (g_mgfx_nbatches > 0u) {
        ScMenuBatch *prev = &g_mgfx_batches[g_mgfx_nbatches - 1u];
        if (prev->tex == tex && prev->is_tex == is_tex && prev->mode == mode &&
            prev->repeat == repeat && prev->has_scissor == (uint8_t)g_cur_has_scissor &&
            (!g_cur_has_scissor || (prev->sc_x0 == g_cur_sc[0] && prev->sc_y0 == g_cur_sc[1] &&
                                    prev->sc_x1 == g_cur_sc[2] && prev->sc_y1 == g_cur_sc[3]))) {
            batch = prev;
        }
    }
    if (batch == NULL) {
        if (g_mgfx_nbatches >= SC_MGFX_MAX_BATCHES) {
            return;
        }
        batch = &g_mgfx_batches[g_mgfx_nbatches++];
        batch->tex = tex;
        batch->start = (uint16_t)g_mgfx_vcount;
        batch->count = 0u;
        batch->mode = mode;
        batch->is_tex = is_tex;
        batch->repeat = repeat;
        batch->has_scissor = (uint8_t)g_cur_has_scissor;
        batch->sc_x0 = g_cur_sc[0];
        batch->sc_y0 = g_cur_sc[1];
        batch->sc_x1 = g_cur_sc[2];
        batch->sc_y1 = g_cur_sc[3];
    }

    static const uint8_t k_idx[6] = { 0u, 2u, 1u, 1u, 2u, 3u };
    ScStageVertex *dst = &cur_vbo[g_mgfx_vcount];
    for (uint32_t k = 0u; k < 6u; ++k) {
        uint8_t i = k_idx[k];
        dst[k].px = px[i];
        dst[k].py = py[i];
        dst[k].pz = 0.0f;
        dst[k].u  = tu[i];
        dst[k].v  = tv[i];
        dst[k].r  = r;
        dst[k].g  = g;
        dst[k].b  = b;
        dst[k].a  = a;
    }
    g_mgfx_vcount += 6u;
    batch->count = (uint16_t)(batch->count + 6u);
}

static void push_mask_clear(void) {
    static const float px[4] = { 0.0f, 512.0f, 0.0f, 512.0f };
    static const float py[4] = { 0.0f, 0.0f, 448.0f, 448.0f };
    static const float z[4]  = { 0.0f, 0.0f, 0.0f, 0.0f };
    push_quad(NULL, 0u, (uint8_t)SC_MGFX_MODE_MASK_CLEAR, 0u, px, py, z, z, 255u, 255u, 255u, 255u);
}

/* ---- BT3 2D menu hooks ---- */

void Sc_MenuTexUploadPixelsHook(const void *tex_entry, int32_t tbp) {
    if (!g_mgfx_inited || tex_entry == NULL || tbp < 0) {
        return;
    }
    gs_reg_set(g_tbp_reg, &g_tbp_high, tbp, (const Bt3TexEntry *)tex_entry, 1);
}

void Sc_MenuTexUploadClutHook(const void *tex_entry, int32_t cbp) {
    if (!g_mgfx_inited || tex_entry == NULL || cbp < 0) {
        return;
    }
    const Bt3TexEntry *e = (const Bt3TexEntry *)tex_entry;
    int32_t span = (e->cbp_step > 1) ? e->cbp_step : ((e->clut_size >= 512) ? 4 : 1);
    gs_reg_set(g_cbp_reg, &g_cbp_high, cbp, e, span);
}

void Sc_MenuScissorHook(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    if (!g_mgfx_active) {
        return;
    }
    if (x0 <= 0 && y0 <= 0 && x1 >= 511 && y1 >= 447) {
        g_cur_has_scissor = 0;
        g_cur_sc[0] = 0;
        g_cur_sc[1] = 0;
        g_cur_sc[2] = 512;
        g_cur_sc[3] = 448;
    } else {
        g_cur_has_scissor = 1;
        g_cur_sc[0] = (int16_t)(x0 < 0 ? 0 : (x0 > 512 ? 512 : x0));
        g_cur_sc[1] = (int16_t)(y0 < 0 ? 0 : (y0 > 448 ? 448 : y0));
        g_cur_sc[2] = (int16_t)(x1 < 0 ? 0 : (x1 > 512 ? 512 : x1));
        g_cur_sc[3] = (int16_t)(y1 < 0 ? 0 : (y1 > 448 ? 448 : y1));
    }
}

int32_t Sc_MenuFlashQuadHook(const void *flash_tex, const void *flash_quad) {
    if (!g_mgfx_active || flash_quad == NULL) {
        return 0;
    }
    const Bt3FlashQuad *q = (const Bt3FlashQuad *)flash_quad;
    if (q->rgba[3] <= 0) {
        return 1;
    }

    float px[4] = { q->pt[0][0], q->pt[1][0], q->pt[2][0], q->pt[3][0] };
    float py[4] = { q->pt[0][1], q->pt[1][1], q->pt[2][1], q->pt[3][1] };
    uint8_t r = ps2_ch_to_u8(q->rgba[0]);
    uint8_t g = ps2_ch_to_u8(q->rgba[1]);
    uint8_t b = ps2_ch_to_u8(q->rgba[2]);
    uint8_t a = ps2_ch_to_u8(q->rgba[3]);

    if (flash_tex == NULL) {
        uint8_t mode = (q->flags & BT3_FLASH_QUAD_ADD) ? (uint8_t)SC_MGFX_MODE_ADD
                     : (q->flags & BT3_FLASH_QUAD_SUB) ? (uint8_t)SC_MGFX_MODE_SUB
                                                       : (uint8_t)SC_MGFX_MODE_ALPHA;
        static const float z[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        push_quad(NULL, 0u, mode, 0u, px, py, z, z, r, g, b, a);
        return 1;
    }

    const Bt3TexEntry *base_e = (const Bt3TexEntry *)flash_tex;
    const Bt3TexEntry *clut_e = base_e + (q->uv.tex >= 0 ? q->uv.tex : 0);
    const Bt3TexEntry *pix_e  = (clut_e->pix_size > 0 && clut_e->pix != NULL) ? clut_e : base_e;
    ScMenuTexSlot *slot = cache_get_or_decode(pix_e, clut_e, 0u, 0u, 0, 256u, 0, -1);
    if (slot == NULL) {
        return 1;
    }

    uint8_t repeat = (q->flags & BT3_FLASH_QUAD_REPEAT) ? 1u : 0u;
    int32_t u0_i = q->uv.u0;
    int32_t u1_i = q->uv.u1;
    int32_t v0_i = q->uv.v0;
    int32_t v1_i = q->uv.v1;
    float u0_f = (float)u0_i;
    float u1_f = (float)u1_i;
    float v0_f = (float)v0_i;
    float v1_f = (float)v1_i;
    if (!repeat) {
        if (u1_i - u0_i > 2) {
            u0_f += 0.5f;
            u1_f -= 0.5f;
        }
        if (v1_i - v0_i > 2) {
            v0_f += 0.5f;
            v1_f -= 0.5f;
        }
    }
    if (q->flags & BT3_FLASH_QUAD_FLIPX) {
        float t = u0_f; u0_f = u1_f; u1_f = t;
    }
    if (q->flags & BT3_FLASH_QUAD_FLIPY) {
        float t = v0_f; v0_f = v1_f; v1_f = t;
    }

    float inv_w = 1.0f / (float)slot->orig_w;
    float inv_h = 1.0f / (float)slot->orig_h;
    float u0 = u0_f * inv_w;
    float u1 = u1_f * inv_w;
    float v0 = v0_f * inv_h;
    float v1 = v1_f * inv_h;
    float tu[4] = { u0, u1, u0, u1 };
    float tv[4] = { v0, v0, v1, v1 };
    if (q->flags & BT3_FLASH_QUAD_MASK_SET) {
        push_mask_clear();
        push_quad(&slot->tex, 1u, (uint8_t)SC_MGFX_MODE_MASK_SET, repeat,
                  px, py, tu, tv, r, g, b, a);
        return 1;
    }

    uint8_t mode;
    if (q->flags & BT3_FLASH_QUAD_MASK) {
        mode = (q->flags & BT3_FLASH_QUAD_ADD) ? (uint8_t)SC_MGFX_MODE_MASK_ADD
             : (q->flags & BT3_FLASH_QUAD_SUB) ? (uint8_t)SC_MGFX_MODE_MASK_SUB
                                               : (uint8_t)SC_MGFX_MODE_MASK_ALPHA;
    } else {
        mode = (q->flags & BT3_FLASH_QUAD_ADD) ? (uint8_t)SC_MGFX_MODE_ADD
             : (q->flags & BT3_FLASH_QUAD_SUB) ? (uint8_t)SC_MGFX_MODE_SUB
                                               : (uint8_t)SC_MGFX_MODE_ALPHA;
    }
    push_quad(&slot->tex, 1u, mode, repeat, px, py, tu, tv, r, g, b, a);
    return 1;
}

int32_t Sc_MenuSpritePictureHook(const void *sprite_res, int32_t x, int32_t y, int32_t alpha) {
    if (!g_mgfx_active) {
        return 0;
    }
    if (sprite_res == NULL || alpha <= 0) {
        return 1;
    }
    const Bt3TexFile *tf = (const Bt3TexFile *)sprite_res;
    if (tf->ent == NULL || tf->count < 8u) {
        return 1;
    }
    uint8_t a = ps2_ch_to_u8(alpha);
    int32_t yy = y;
    for (int32_t row = 0; row < 2; ++row) {
        for (int32_t col = 0; col < 4; ++col) {
            int32_t idx = col + row * 4;
            ScMenuTexSlot *slot = cache_get_or_decode(&tf->ent[idx], &tf->ent[idx], 0u, 0u, 0, 256u, 0, -1);
            if (slot == NULL) {
                continue;
            }
            float x0 = (float)(x + col * 128);
            float x1 = x0 + 128.0f;
            float y0 = (float)(row ? (yy - 32) : yy);
            float y1 = (float)(row ? (yy + 192) : (yy + 224));
            float px[4] = { x0, x1, x0, x1 };
            float py[4] = { y0, y0, y1, y1 };
            float u1 = 128.0f / (float)slot->orig_w;
            float v1 = 256.0f / (float)slot->orig_h;
            float tu[4] = { 0.0f, u1, 0.0f, u1 };
            float tv[4] = { 0.0f, 0.0f, v1, v1 };
            push_quad(&slot->tex, 1u, (uint8_t)SC_MGFX_MODE_ALPHA, 0u,
                      px, py, tu, tv, 255u, 255u, 255u, a);
        }
        yy += 256;
    }
    return 1;
}

int32_t Sc_MenuSpriteListHook(const void *sprite_res, int32_t x, int32_t y, const void *load_list) {
    if (!g_mgfx_active) {
        return 0;
    }
    const Bt3LoadSprite *list = (const Bt3LoadSprite *)load_list;
    if (list == NULL || list->a <= 0) {
        return 1;
    }
    const Bt3TexFile *tf = (const Bt3TexFile *)sprite_res;
    for (uint32_t i = 0u; !(list[i].flags & BT3_LOAD_SPR_END); ++i) {
        const Bt3LoadSprite *spr = &list[i];
        if (!(spr->flags & BT3_LOAD_SPR_DRAW)) {
            continue;
        }
        float x0 = (float)(spr->x0 + x);
        float y0 = (float)(spr->y0 + y);
        float x1 = (float)(spr->x1 + x);
        float y1 = (float)(spr->y1 + y);
        float px[4] = { x0, x1, x0, x1 };
        float py[4] = { y0, y0, y1, y1 };
        uint8_t a = ps2_ch_to_u8(spr->a);
        if ((spr->flags & BT3_LOAD_SPR_FLAT) || tf == NULL || tf->ent == NULL ||
            spr->tex < 0 || (uint32_t)spr->tex >= tf->count) {
            /* Flat clears (e.g. loading screen backgrounds) pass 0..255 RGB directly. */
            uint8_t fr = (uint8_t)(spr->r < 0 ? 0 : (spr->r > 255 ? 255 : spr->r));
            uint8_t fg = (uint8_t)(spr->g < 0 ? 0 : (spr->g > 255 ? 255 : spr->g));
            uint8_t fb = (uint8_t)(spr->b < 0 ? 0 : (spr->b > 255 ? 255 : spr->b));
            static const float z[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            push_quad(NULL, 0u, (uint8_t)SC_MGFX_MODE_ALPHA, 0u, px, py, z, z, fr, fg, fb, a);
        } else {
            uint8_t r = ps2_ch_to_u8(spr->r);
            uint8_t g = ps2_ch_to_u8(spr->g);
            uint8_t b = ps2_ch_to_u8(spr->b);
            ScMenuTexSlot *slot = cache_get_or_decode(&tf->ent[spr->tex], &tf->ent[spr->tex], 0u, 0u, 0, 256u, 0, -1);
            if (slot != NULL) {
                float inv_w = 1.0f / (float)slot->orig_w;
                float inv_h = 1.0f / (float)slot->orig_h;
                float u0 = (float)spr->u0 * inv_w;
                float u1 = (float)spr->u1 * inv_w;
                float v0 = (float)spr->v0 * inv_h;
                float v1 = (float)spr->v1 * inv_h;
                float tu[4] = { u0, u1, u0, u1 };
                float tv[4] = { v0, v0, v1, v1 };
                push_quad(&slot->tex, 1u, (uint8_t)SC_MGFX_MODE_ALPHA, 0u,
                          px, py, tu, tv, r, g, b, a);
            }
        }
    }
    return 1;
}

int32_t Sc_MenuBtlSpriteHook(const void *pix_entry, const void *clut_entry,
                             int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                             int32_t u0, int32_t v0, int32_t u1, int32_t v1,
                             uint32_t rgba) {
    if (!g_mgfx_active || pix_entry == NULL) {
        return 0;
    }
    const Bt3TexEntry *pix_e  = (const Bt3TexEntry *)pix_entry;
    const Bt3TexEntry *clut_e = (clut_entry != NULL) ? (const Bt3TexEntry *)clut_entry : pix_e;
    ScMenuTexSlot *slot = cache_get_or_decode(pix_e, clut_e, 0u, 0u, 0, 256u, 0, -1);
    if (slot == NULL) {
        return 1;
    }
    uint8_t r = ps2_ch_to_u8((int32_t)(rgba & 0xFFu));
    uint8_t g = ps2_ch_to_u8((int32_t)((rgba >> 8) & 0xFFu));
    uint8_t b = ps2_ch_to_u8((int32_t)((rgba >> 16) & 0xFFu));
    uint8_t a = ps2_ch_to_u8((int32_t)((rgba >> 24) & 0xFFu));
    if (a == 0u) {
        return 1;
    }
    float px[4] = { (float)x0, (float)x1, (float)x0, (float)x1 };
    float py[4] = { (float)y0, (float)y0, (float)y1, (float)y1 };
    float inv_w = 1.0f / (float)slot->orig_w;
    float inv_h = 1.0f / (float)slot->orig_h;
    float fu0 = (float)u0 * inv_w;
    float fu1 = (float)u1 * inv_w;
    float fv0 = (float)v0 * inv_h;
    float fv1 = (float)v1 * inv_h;
    float tu[4] = { fu0, fu1, fu0, fu1 };
    float tv[4] = { fv0, fv0, fv1, fv1 };
    push_quad(&slot->tex, 1u, (uint8_t)SC_MGFX_MODE_ALPHA, 0u,
              px, py, tu, tv, r, g, b, a);
    return 1;
}

int32_t Sc_MenuFontSpriteHook(int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                              int32_t u0, int32_t v0, int32_t u1, int32_t v1,
                              uint32_t rgba, uint64_t tex0) {
    if (!g_mgfx_active) {
        return 0;
    }
    int32_t tbp = (int32_t)(tex0 & 0x3FFFu);
    int32_t cbp = (int32_t)((tex0 >> 37) & 0x3FFFu);
    uint32_t csa = (uint32_t)((tex0 >> 56) & 0x1Fu);

    const Bt3TexEntry *pix_e = gs_reg_find_tbp(tbp);
    if (pix_e == NULL) {
        return 1;
    }

    C3D_Tex *tex = NULL;
    float inv_w = 0.0f;
    float inv_h = 0.0f;

    /* Replace PS2 FontIcon sprites with cooked Old 3DS button prompts when available. */
    if (g_font_icons_pack != NULL) {
        const Bt3TexFile *fi = (const Bt3TexFile *)FontIcon_GetRes();
        if (fi != NULL && fi->ent != NULL &&
            pix_e >= fi->ent && pix_e < fi->ent + fi->count) {
            uint16_t icon_idx = (uint16_t)(pix_e - fi->ent);
            if (g_font_icons_menu_mode || y0 >= 395) {
                icon_idx = remap_font_icon_for_menu(icon_idx);
            }
            tex = sc_tex_pack_find(g_font_icons_pack, icon_idx);
            if (tex != NULL && tex->width > 0u && tex->height > 0u) {
                inv_w = 1.0f / (float)tex->width;
                inv_h = 1.0f / (float)tex->height;
            }
        }
    }

    if (tex == NULL) {
        uint32_t cbp_delta = 0u;
        const Bt3TexEntry *clut_e = gs_reg_find_cbp(cbp, &cbp_delta);
        ScMenuTexSlot *slot = cache_get_or_decode(pix_e, clut_e, cbp_delta, csa, 1, 512u, 0, -1);
        if (slot == NULL) {
            return 1;
        }
        tex = &slot->tex;
        inv_w = 1.0f / (float)slot->orig_w;
        inv_h = 1.0f / (float)slot->orig_h;
    }

    float px[4] = { (float)x0, (float)x1, (float)x0, (float)x1 };
    float py[4] = { (float)y0, (float)y0, (float)y1, (float)y1 };
    float fu0 = ((float)u0 + 0.5f) * inv_w;
    float fu1 = ((float)u1 + 0.5f) * inv_w;
    float fv0 = ((float)v0 + 0.5f) * inv_h;
    float fv1 = ((float)v1 + 0.5f) * inv_h;
    float tu[4] = { fu0, fu1, fu0, fu1 };
    float tv[4] = { fv0, fv0, fv1, fv1 };

    /* Font vertex RGB in BT3 is 0..255 (e.g. 0x80FFFFFF); alpha is PS2 0..0x80. */
    uint8_t r = (uint8_t)(rgba & 0xFFu);
    uint8_t g = (uint8_t)((rgba >> 8) & 0xFFu);
    uint8_t b = (uint8_t)((rgba >> 16) & 0xFFu);
    uint8_t a = ps2_ch_to_u8((int32_t)((rgba >> 24) & 0xFFu));
    push_quad(tex, 1u, (uint8_t)SC_MGFX_MODE_ALPHA, 0u,
              px, py, tu, tv, r, g, b, a);
    return 1;
}

int32_t Sc_MenuFontIconHook(int32_t icon_tex, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                            int32_t u0, int32_t v0, int32_t u1, int32_t v1,
                            uint32_t rgba) {
    if (!g_mgfx_active || g_font_icons_pack == NULL || icon_tex < 0) {
        return 0;
    }
    uint16_t mapped_idx = (uint16_t)icon_tex;
    if (g_font_icons_menu_mode || y0 >= 395) {
        mapped_idx = remap_font_icon_for_menu(mapped_idx);
    }
    C3D_Tex *tex = sc_tex_pack_find(g_font_icons_pack, mapped_idx);
    if (tex == NULL || tex->width == 0u || tex->height == 0u) {
        return 1;
    }

    float px[4] = { (float)x0, (float)x1, (float)x0, (float)x1 };
    float py[4] = { (float)y0, (float)y0, (float)y1, (float)y1 };
    float inv_w = 1.0f / (float)tex->width;
    float inv_h = 1.0f / (float)tex->height;
    float fu0 = (float)u0 * inv_w;
    float fu1 = (float)u1 * inv_w;
    float fv0 = (float)v0 * inv_h;
    float fv1 = (float)v1 * inv_h;
    float tu[4] = { fu0, fu1, fu0, fu1 };
    float tv[4] = { fv0, fv0, fv1, fv1 };

    /* FontIcon uses gFontStyle.color2 (default 0x80808080 where 0x80 = 1.0 in PS2 GS). */
    uint8_t r = ps2_ch_to_u8((int32_t)(rgba & 0xFFu));
    uint8_t g = ps2_ch_to_u8((int32_t)((rgba >> 8) & 0xFFu));
    uint8_t b = ps2_ch_to_u8((int32_t)((rgba >> 16) & 0xFFu));
    uint8_t a = ps2_ch_to_u8((int32_t)((rgba >> 24) & 0xFFu));
    push_quad(tex, 1u, (uint8_t)SC_MGFX_MODE_ALPHA, 0u,
              px, py, tu, tv, r, g, b, a);
    return 1;
}

int32_t Sc_MenuColorFadeHook(int32_t r, int32_t g, int32_t b, int32_t a) {
    if (!g_mgfx_active) {
        return 0;
    }
    if (a <= 0) {
        return 1;
    }
    /* Clear any lingering text scissor before full-screen fade quad. */
    g_cur_has_scissor = 0;
    static const float px[4] = { 0.0f, 512.0f, 0.0f, 512.0f };
    static const float py[4] = { 0.0f, 0.0f, 448.0f, 448.0f };
    static const float z[4]  = { 0.0f, 0.0f, 0.0f, 0.0f };
    uint8_t fr = ps2_ch_to_u8(r);
    uint8_t fg = ps2_ch_to_u8(g);
    uint8_t fb = ps2_ch_to_u8(b);
    uint8_t fa = ps2_ch_to_u8(a);
    g_frame_fade_rgba[0] = fr;
    g_frame_fade_rgba[1] = fg;
    g_frame_fade_rgba[2] = fb;
    g_frame_fade_rgba[3] = fa;
    push_quad(NULL, 0u, (uint8_t)SC_MGFX_MODE_ALPHA, 0u,
              px, py, z, z, fr, fg, fb, fa);
    return 1;
}

/* ---- PICA200 frame replay ---- */

static void sc_menu_gfx_flush_batches(void) {
    g_mgfx_last_quads = g_mgfx_vcount / 6u;
    if (g_mgfx_nbatches == 0u || g_mgfx_vcount == 0u) {
        return;
    }

    ScStageVertex *cur_vbo = g_mgfx_vbo[g_mgfx_vbo_idx];
    GSPGPU_FlushDataCache(cur_vbo, g_mgfx_vcount * sizeof(ScStageVertex));
    g_gpu_synced_frame = 0;

    C3D_BindProgram(g_mgfx_prog);
    C3D_SetAttrInfo(&g_mgfx_attr);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_mgfx_u_mvp, &g_mgfx_ortho);
    if (g_mgfx_u_tint >= 0) {
        C3D_FVUnifSet(GPU_VERTEX_SHADER, g_mgfx_u_tint, 1.0f, 1.0f, 1.0f, 1.0f);
    }

    C3D_CullFace(GPU_CULL_NONE);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);

    C3D_BufInfo buf_info;
    BufInfo_Init(&buf_info);
    BufInfo_Add(&buf_info, cur_vbo, sizeof(ScStageVertex), 3, 0x210);
    C3D_SetBufInfo(&buf_info);

    int prev_tex_env = -1;
    uint8_t prev_mode = 0xFFu;
    int prev_scissor = 0;
    C3D_Tex *prev_tex = NULL;
    uint8_t prev_repeat = 0xFFu;

    for (uint32_t i = 0u; i < g_mgfx_nbatches; ++i) {
        const ScMenuBatch *b = &g_mgfx_batches[i];

        if (b->has_scissor) {
            /* Scale PS2 512x448 scissor to 3DS 400x240 top screen (rotated FB: 240x400). */
            int32_t sx0 = (b->sc_x0 * 400) / 512;
            int32_t sx1 = (b->sc_x1 * 400 + 511) / 512;
            int32_t sy0 = (b->sc_y0 * 240) / 448;
            int32_t sy1 = (b->sc_y1 * 240 + 447) / 448;
            if (sx0 < 0) sx0 = 0;
            if (sx1 > 400) sx1 = 400;
            if (sy0 < 0) sy0 = 0;
            if (sy1 > 240) sy1 = 240;
            if (sx1 <= sx0 || sy1 <= sy0) {
                continue;
            }
            C3D_SetScissor(GPU_SCISSOR_NORMAL,
                           (u32)(240 - sy1), (u32)(400 - sx1),
                           (u32)(240 - sy0), (u32)(400 - sx0));
            prev_scissor = 1;
        } else if (prev_scissor) {
            C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
            prev_scissor = 0;
        }

        if (b->mode != prev_mode) {
            switch ((ScMenuBlendMode)b->mode) {
            case SC_MGFX_MODE_MASK_CLEAR:
                C3D_DepthTest(false, GPU_ALWAYS, (GPU_WRITEMASK)0);
                C3D_AlphaTest(false, GPU_ALWAYS, 0);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
                C3D_StencilTest(true, GPU_ALWAYS, 0, 0xFF, 0xFF);
                C3D_StencilOp(GPU_STENCIL_REPLACE, GPU_STENCIL_REPLACE, GPU_STENCIL_REPLACE);
                break;
            case SC_MGFX_MODE_MASK_SET:
                C3D_DepthTest(false, GPU_ALWAYS, (GPU_WRITEMASK)0);
                C3D_AlphaTest(true, GPU_GREATER, 0);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
                C3D_StencilTest(true, GPU_ALWAYS, 1, 0xFF, 0xFF);
                C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_REPLACE);
                break;
            case SC_MGFX_MODE_MASK_ALPHA:
                C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
                C3D_AlphaTest(true, GPU_GREATER, 16);
                C3D_StencilTest(true, GPU_EQUAL, 1, 0xFF, 0x00);
                C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_KEEP);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE, GPU_ZERO);
                break;
            case SC_MGFX_MODE_MASK_ADD:
                C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
                C3D_AlphaTest(true, GPU_GREATER, 16);
                C3D_StencilTest(true, GPU_EQUAL, 1, 0xFF, 0x00);
                C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_KEEP);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                               GPU_SRC_ALPHA, GPU_ONE, GPU_ONE, GPU_ZERO);
                break;
            case SC_MGFX_MODE_MASK_SUB:
                C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
                C3D_AlphaTest(true, GPU_GREATER, 16);
                C3D_StencilTest(true, GPU_EQUAL, 1, 0xFF, 0x00);
                C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_KEEP);
                C3D_AlphaBlend(GPU_BLEND_REVERSE_SUBTRACT, GPU_BLEND_ADD,
                               GPU_SRC_ALPHA, GPU_ONE, GPU_ONE, GPU_ZERO);
                break;
            case SC_MGFX_MODE_ADD:
                C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
                C3D_AlphaTest(true, GPU_GREATER, 0);
                C3D_StencilTest(false, GPU_ALWAYS, 0, 0xFF, 0x00);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                               GPU_SRC_ALPHA, GPU_ONE, GPU_ONE, GPU_ZERO);
                break;
            case SC_MGFX_MODE_SUB:
                C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
                C3D_AlphaTest(true, GPU_GREATER, 0);
                C3D_StencilTest(false, GPU_ALWAYS, 0, 0xFF, 0x00);
                C3D_AlphaBlend(GPU_BLEND_REVERSE_SUBTRACT, GPU_BLEND_ADD,
                               GPU_SRC_ALPHA, GPU_ONE, GPU_ONE, GPU_ZERO);
                break;
            case SC_MGFX_MODE_ALPHA:
            default:
                C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
                C3D_AlphaTest(true, GPU_GREATER, 0);
                C3D_StencilTest(false, GPU_ALWAYS, 0, 0xFF, 0x00);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE, GPU_ZERO);
                break;
            }
            prev_mode = b->mode;
        }

        if ((int)b->is_tex != prev_tex_env) {
            C3D_TexEnv *env = C3D_GetTexEnv(0);
            C3D_TexEnvInit(env);
            if (b->is_tex) {
                C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
                C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
            } else {
                C3D_TexEnvSrc(env, C3D_Both, GPU_PRIMARY_COLOR, 0, 0);
                C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
            }
            prev_tex_env = (int)b->is_tex;
        }

        if (b->is_tex && b->tex != NULL) {
            if (b->tex != prev_tex || b->repeat != prev_repeat) {
                GPU_TEXTURE_WRAP_PARAM wrap = b->repeat ? GPU_REPEAT : GPU_CLAMP_TO_EDGE;
                C3D_TexSetWrap(b->tex, wrap, wrap);
                prev_repeat = b->repeat;
            }
            if (b->tex != prev_tex) {
                C3D_TexBind(0, b->tex);
                prev_tex = b->tex;
            }
        }
        C3D_DrawArrays(GPU_TRIANGLES, (int)b->start, (int)b->count);
    }

    C3D_SetScissor(GPU_SCISSOR_DISABLE, 0, 0, 0, 0);
    C3D_StencilTest(false, GPU_ALWAYS, 0, 0xFF, 0x00);
    C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
}

void sc_menu_gfx_render(C3D_RenderTarget *target) {
    if (!g_mgfx_inited || target == NULL) {
        return;
    }
    C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
    C3D_RenderTargetClear(target, C3D_CLEAR_ALL, 0x000000FFu, 0);
    C3D_FrameDrawOn(target);
    sc_menu_gfx_flush_batches();
    C3D_FrameEnd(0);
    sc_input_apply_menu_bottom_fade(g_frame_fade_rgba[0], g_frame_fade_rgba[1],
                                    g_frame_fade_rgba[2], g_frame_fade_rgba[3]);
}

void sc_menu_gfx_render_overlay(void) {
    if (!g_mgfx_inited) {
        return;
    }
    sc_menu_gfx_flush_batches();
    sc_input_apply_menu_bottom_fade(g_frame_fade_rgba[0], g_frame_fade_rgba[1],
                                    g_frame_fade_rgba[2], g_frame_fade_rgba[3]);
}

#else /* Host build stubs */

void Sc_MenuTexUploadPixelsHook(const void *tex_entry, int32_t tbp) { (void)tex_entry; (void)tbp; }
void Sc_MenuTexUploadClutHook(const void *tex_entry, int32_t cbp) { (void)tex_entry; (void)cbp; }
void Sc_MenuScissorHook(int32_t x0, int32_t y0, int32_t x1, int32_t y1) { (void)x0; (void)y0; (void)x1; (void)y1; }
int32_t Sc_MenuFlashQuadHook(const void *flash_tex, const void *flash_quad) { (void)flash_tex; (void)flash_quad; return 0; }
int32_t Sc_MenuSpritePictureHook(const void *sprite_res, int32_t x, int32_t y, int32_t alpha) { (void)sprite_res; (void)x; (void)y; (void)alpha; return 0; }
int32_t Sc_MenuSpriteListHook(const void *sprite_res, int32_t x, int32_t y, const void *load_list) { (void)sprite_res; (void)x; (void)y; (void)load_list; return 0; }
int32_t Sc_MenuBtlSpriteHook(const void *pix_entry, const void *clut_entry,
                             int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                             int32_t u0, int32_t v0, int32_t u1, int32_t v1,
                             uint32_t rgba) {
    (void)pix_entry; (void)clut_entry; (void)x0; (void)y0; (void)x1; (void)y1;
    (void)u0; (void)v0; (void)u1; (void)v1; (void)rgba;
    return 0;
}
int32_t Sc_MenuFontSpriteHook(int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                              int32_t u0, int32_t v0, int32_t u1, int32_t v1,
                              uint32_t rgba, uint64_t tex0) {
    (void)x0; (void)y0; (void)x1; (void)y1; (void)u0; (void)v0; (void)u1; (void)v1; (void)rgba; (void)tex0;
    return 0;
}
int32_t Sc_MenuFontIconHook(int32_t icon_tex, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                            int32_t u0, int32_t v0, int32_t u1, int32_t v1,
                            uint32_t rgba) {
    (void)icon_tex; (void)x0; (void)y0; (void)x1; (void)y1;
    (void)u0; (void)v0; (void)u1; (void)v1; (void)rgba;
    return 0;
}
int32_t Sc_MenuColorFadeHook(int32_t r, int32_t g, int32_t b, int32_t a) { (void)r; (void)g; (void)b; (void)a; return 0; }

#endif /* __3DS__ */
