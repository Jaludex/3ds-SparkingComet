#include "sc_vfx.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "pica_assets.h"
#include "sc_formats.h"
#include "sc_menu_gfx.h"
#include "sc_renderer.h"

#define VFX_MAX_QUADS   512u
#define VFX_MAX_VERTS   (VFX_MAX_QUADS * 6u)
#define VFX_MAX_BATCHES 64u
#define VFX_TEX_SIZE    32u
#define VFX_MAX_FLAMES  64u
#define VFX_MAX_SPARKS  32u
#define VFX_AURA_PATH   "sdmc:/3ds/SparkingComet/aura_vfx.sctex"

/* Authentic BT3 ordering-table (OT) scratch + 2D screen-space VFX pass. */
#define OT_Z_SLOTS      0x1000u
#define OT_SLOT_COUNT   (OT_Z_SLOTS + 2u)
#define OT_LAYER_COUNT  2u
#define OT_ENTRY_COUNT  (OT_SLOT_COUNT * OT_LAYER_COUNT)
#define OT_PRIM_BUF_SZ         0x73000u
#define OT_COMBAT_PKT_BYTES_O3DS (40u * 1024u) /* Never starve Kamehameha/beams (~350-400 pkts) */
#define OT_STAGE_PKT_BYTES_O3DS  (18u * 1024u) /* Tight cap for ambient stage layer 0 */
#define OT_COMBAT_PKT_BYTES_N3DS (56u * 1024u) /* Generous ceiling for New 3DS High visuals */
#define OT_STAGE_PKT_BYTES_N3DS  (32u * 1024u)
#define OT_COMBAT_BUDGET_TICKS_O3DS (6500u * 268u) /* ~6.5 ms combat VFX ceiling on Old 3DS */
#define OT_STAGE_BUDGET_TICKS_O3DS  (1800u * 268u) /* ~1.8 ms stage layer 0 ceiling on Old 3DS */
#define OT_COMBAT_BUDGET_TICKS_N3DS (8000u * 268u) /* ~8.0 ms runaway guard on New 3DS */
#define OT_STAGE_BUDGET_TICKS_N3DS  (2000u * 268u) /* ~2.0 ms cumulative ceiling on New 3DS */
#define OT_MAX_TRIS_O3DS       768u
#define OT_MAX_TRIS_N3DS       1280u
#define OT_MAX_VERTS           (OT_MAX_TRIS_N3DS * 3u)
#define OT_MAX_BATCHES         128u
#define OT_TEX_CACHE_SIZE      128u
#define SURF_MAX_TRIS          1024u
#define SURF_MAX_VERTS         (SURF_MAX_TRIS * 3u)
#define SURF_MAX_BATCHES       32u
#define BURST_MAX_VERTS        12288u
#define BURST_FALLBACK_VERTS   6144u
#define BURST_MAX_BATCHES      64u
#define BURST_PTCL_MAX         350u

enum {
    OT_BLEND_ALPHA = 0,
    OT_BLEND_ADD   = 1,
    OT_BLEND_SUB   = 2,
    OT_BLEND_MUL   = 3
};

typedef struct ScOtPrim {
    uint16_t qwc;
    uint16_t tag_id;
    struct ScOtPrim *next;
    uint32_t vif[2];
} ScOtPrim;

typedef struct ScOtEntry {
    ScOtPrim *head;
    ScOtPrim *tail;
} ScOtEntry;

typedef struct ScOtSlot {
    ScOtEntry layer[OT_LAYER_COUNT];
} ScOtSlot;

typedef struct ScOtBatch {
    C3D_Tex *tex; /* NULL => untextured vertex color */
    uint16_t start;
    uint16_t count;
    uint8_t blend;
} ScOtBatch;

typedef struct ScVfxBatch {
    C3D_Tex *tex;
    uint16_t start;
    uint16_t count;
} ScVfxBatch;

/* Opaque pointers & getters into libbt3core.a (accessed by documented struct offsets). */
extern void *gEftHitList;
extern void *gEftAuraPool;
extern void *gEftAuraCfg;
extern void *gEftSpdLine;
extern void *gEftZapMgr;
extern void *gEftBoltPool;
extern void *gBtlScene;
extern void *gBtlCamView;
extern void *gEftVram;
extern void *gEftSurf;
extern void *gEftBurst;
extern uint8_t gEftBurstRes[];
extern void EftBurst_DrawQuad(void *p);
extern void EftBurst_DrawQuadRot(void *p);
extern void EftBurst_DrawSprite(void *p);
extern uint32_t *gOtCur;
extern void *gOtFirst;
extern void *gOtZ;
extern void *gOtLast;
extern void *gScOtSoftLimit;
extern char D_002C35B8[]; /* EftSurf task class (software PS2 water surface projector) */
extern void EftGfx_UpdateClipPlanes(void);
extern void BtlTaskList_Draw(void *list);
extern int32_t BtlStage_GetWaterLevel(float *out);
extern const void *BtlStage_GetList90(void);
extern float EftStage_GetTintScale(void);
extern int32_t BattleSide_GetObjId(int32_t side);
extern int32_t EftCharge_IsActive(int32_t obj_id);
extern int32_t BtlCharApi_GetAuraType(int32_t obj_id);
extern float BtlCharApi_GetHeight(int32_t obj_id);
extern void BtlCharApi_GetPos(int32_t obj_id, float *out);

static C3D_Tex g_vfx_tex;
static int g_vfx_tex_ok = 0;
static ScTexPack g_aura_tex;
static int g_aura_tex_ok = 0;
static ScVfxBatch g_vfx_batches[VFX_MAX_BATCHES];
static uint32_t g_vfx_nbatches = 0u;
static C3D_Tex *g_vfx_cur_tex = NULL;
static ScStageVertex *g_vfx_vbo = NULL;
static uint32_t g_vfx_vcount = 0u;
static uint32_t g_vfx_anim_frame = 0u;
static ScVfxStats g_vfx_stats;
static int g_vfx_high_visuals = 0;

void sc_vfx_set_high_visuals(int enabled) {
    g_vfx_high_visuals = enabled ? 1 : 0;
}

typedef struct ScOtVertex {
    float px, py, pz, pw;
    float u, v;
    uint8_t r, g, b, a;
} ScOtVertex;

static uint8_t *g_ot_pkt_buf = NULL;
static ScOtSlot *g_ot_slots = NULL;
static ScOtPrim *g_ot_heads = NULL;
static ScOtVertex *g_ot_vbo = NULL;
static C3D_AttrInfo g_attr_ot;
static int g_attr_ot_ok = 0;
static ScOtBatch g_ot_batches[OT_MAX_BATCHES];
static uint32_t g_ot_nbatches = 0u;
static uint32_t g_ot_vcount = 0u;

static ScStageVertex *g_surf_vbo = NULL;
static ScOtBatch g_surf_batches[SURF_MAX_BATCHES];
static const void *g_surf_bat_pix[SURF_MAX_BATCHES];
static const void *g_surf_bat_clut[SURF_MAX_BATCHES];
static uint32_t g_surf_nbatches = 0u;
static uint32_t g_surf_vcount = 0u;
static const void *g_surf_cached_file = NULL;
static int g_surf_has_scroll = 0;

typedef struct ScBurstBatch {
    C3D_Tex *tex;
    uint16_t start;
    uint16_t count;
    uint8_t blend;
    uint8_t zwrite;
} ScBurstBatch;

static ScStageVertex *g_burst_vbo = NULL;
static uint32_t g_burst_vbo_cap = 0u;
static ScBurstBatch g_burst_batches[BURST_MAX_BATCHES];
static uint32_t g_burst_nbatches = 0u;
static uint32_t g_burst_vcount = 0u;

static C3D_Tex *vfx_resolve_ot_tex(uint64_t tex0);
static void vfx_begin_ot_tex_cache_frame(void);

void sc_vfx_get_stats(ScVfxStats *out) {
    if (out != NULL) {
        *out = g_vfx_stats;
    }
}

/* ---- PICA200 Morton 8x8 swizzled RGBA4444 radial glow texture (2 KiB VRAM) ---- */

static void build_glow_rgba4444(uint16_t *out) {
    uint8_t morton[64];
    for (uint32_t i = 0; i < 64u; ++i) {
        uint32_t x = (i & 1u) | ((i & 4u) >> 1) | ((i & 16u) >> 2);
        uint32_t y = ((i & 2u) >> 1) | ((i & 8u) >> 2) | ((i & 32u) >> 3);
        morton[i] = (uint8_t)(y * 8u + x);
    }

    uint32_t pos = 0u;
    for (uint32_t ty = 0; ty < VFX_TEX_SIZE; ty += 8u) {
        for (uint32_t tx = 0; tx < VFX_TEX_SIZE; tx += 8u) {
            for (uint32_t m = 0; m < 64u; ++m) {
                uint32_t mx = morton[m] & 7u;
                uint32_t my = morton[m] >> 3;
                uint32_t sx = tx + mx;
                uint32_t sy = (VFX_TEX_SIZE - 1u) - (ty + my);
                float dx = ((float)sx + 0.5f) / (float)VFX_TEX_SIZE * 2.0f - 1.0f;
                float dy = ((float)sy + 0.5f) / (float)VFX_TEX_SIZE * 2.0f - 1.0f;
                float r2 = dx * dx + dy * dy;
                float glow = (r2 < 1.0f) ? expf(-r2 * 4.5f) * (1.0f - r2) : 0.0f;
                float core = (r2 < 0.06f) ? 1.0f : ((r2 < 0.18f) ? (1.0f - (r2 - 0.06f) * 8.333f) : 0.0f);
                float alpha_f = core > glow ? core : glow;
                uint32_t a = (uint32_t)(alpha_f * 15.0f + 0.5f);
                uint32_t c = (uint32_t)((0.80f + 0.20f * core) * 15.0f + 0.5f);
                if (a > 15u) a = 15u;
                if (c > 15u) c = 15u;
                out[pos++] = (uint16_t)((c << 12) | (c << 8) | (c << 4) | a);
            }
        }
    }
}

int sc_vfx_init(void) {
    g_vfx_vbo = (ScStageVertex *)linearAlloc(VFX_MAX_VERTS * sizeof(ScStageVertex));
    if (g_vfx_vbo == NULL) {
        return 0;
    }

    bool in_vram = C3D_TexInitVRAM(&g_vfx_tex, VFX_TEX_SIZE, VFX_TEX_SIZE, GPU_RGBA4);
    if (!in_vram && !C3D_TexInit(&g_vfx_tex, VFX_TEX_SIZE, VFX_TEX_SIZE, GPU_RGBA4)) {
        linearFree(g_vfx_vbo);
        g_vfx_vbo = NULL;
        return 0;
    }

    uint16_t *staging = (uint16_t *)linearAlloc(VFX_TEX_SIZE * VFX_TEX_SIZE * sizeof(uint16_t));
    if (staging == NULL) {
        C3D_TexDelete(&g_vfx_tex);
        linearFree(g_vfx_vbo);
        g_vfx_vbo = NULL;
        return 0;
    }

    build_glow_rgba4444(staging);
    GSPGPU_FlushDataCache(staging, VFX_TEX_SIZE * VFX_TEX_SIZE * sizeof(uint16_t));
    C3D_TexLoadImage(&g_vfx_tex, staging, GPU_TEXFACE_2D, 0);
    if (!in_vram) {
        C3D_TexFlush(&g_vfx_tex);
    }
    C3D_TexSetFilter(&g_vfx_tex, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&g_vfx_tex, GPU_REPEAT, GPU_REPEAT);
    linearFree(staging);
    g_vfx_tex_ok = 1;
    memset(&g_aura_tex, 0, sizeof(g_aura_tex));
    if (sc_tex_pack_load(VFX_AURA_PATH, &g_aura_tex)) {
        sc_tex_pack_set_wrap(&g_aura_tex, GPU_REPEAT, GPU_REPEAT);
        g_aura_tex_ok = 1;
    }
    g_ot_pkt_buf = (uint8_t *)malloc(OT_PRIM_BUF_SZ);
    g_ot_slots = (ScOtSlot *)malloc(OT_SLOT_COUNT * sizeof(ScOtSlot));
    g_ot_heads = (ScOtPrim *)calloc(OT_ENTRY_COUNT, sizeof(ScOtPrim));
    g_ot_vbo = (ScOtVertex *)linearAlloc(OT_MAX_VERTS * sizeof(ScOtVertex));
    if (!g_attr_ot_ok) {
        AttrInfo_Init(&g_attr_ot);
        AttrInfo_AddLoader(&g_attr_ot, 0, GPU_FLOAT, 4);         /* inpos (px, py, pz, pw) */
        AttrInfo_AddLoader(&g_attr_ot, 1, GPU_FLOAT, 2);         /* inuv */
        AttrInfo_AddLoader(&g_attr_ot, 2, GPU_UNSIGNED_BYTE, 4); /* inclr */
        g_attr_ot_ok = 1;
    }
    if (!g_ot_pkt_buf || !g_ot_slots || !g_ot_heads || !g_ot_vbo) {
        free(g_ot_pkt_buf); g_ot_pkt_buf = NULL;
        free(g_ot_slots);   g_ot_slots = NULL;
        free(g_ot_heads);   g_ot_heads = NULL;
        if (g_ot_vbo) { linearFree(g_ot_vbo); g_ot_vbo = NULL; }
    } else {
        for (uint32_t i = 0u; i < OT_SLOT_COUNT; ++i) {
            ScOtPrim *h0 = &g_ot_heads[i * 2u];
            ScOtPrim *h1 = &g_ot_heads[i * 2u + 1u];
            h0->next = NULL;
            h1->next = NULL;
            g_ot_slots[i].layer[0].head = h0;
            g_ot_slots[i].layer[0].tail = h0;
            g_ot_slots[i].layer[1].head = h1;
            g_ot_slots[i].layer[1].tail = h1;
        }
    }
    return 1;
}

void sc_vfx_free(void) {
    C3D_TexBind(0, NULL);
    free(g_ot_pkt_buf); g_ot_pkt_buf = NULL;
    free(g_ot_slots);   g_ot_slots = NULL;
    free(g_ot_heads);   g_ot_heads = NULL;
    if (g_ot_vbo != NULL) {
        linearFree(g_ot_vbo);
        g_ot_vbo = NULL;
    }
    if (g_surf_vbo != NULL) {
        linearFree(g_surf_vbo);
        g_surf_vbo = NULL;
    }
    if (g_burst_vbo != NULL) {
        linearFree(g_burst_vbo);
        g_burst_vbo = NULL;
        g_burst_vbo_cap = 0u;
    }
    g_surf_cached_file = NULL;
    g_surf_nbatches = 0u;
    g_surf_vcount = 0u;
    if (g_aura_tex_ok) {
        sc_tex_pack_free(&g_aura_tex);
        g_aura_tex_ok = 0;
    }
    if (g_vfx_tex_ok) {
        C3D_TexDelete(&g_vfx_tex);
        g_vfx_tex_ok = 0;
    }
    if (g_vfx_vbo != NULL) {
        linearFree(g_vfx_vbo);
        g_vfx_vbo = NULL;
    }
}

// ---- Geometry helpers ----

static void vfx_use_tex(C3D_Tex *tex) {
    g_vfx_cur_tex = (tex != NULL) ? tex : &g_vfx_tex;
}

static void push_quad_uv(float x0, float y0, float z0,
                         float x1, float y1, float z1,
                         float x2, float y2, float z2,
                         float x3, float y3, float z3,
                         float u0, float v0, float u1, float v1,
                         uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (g_vfx_vcount + 6u > VFX_MAX_VERTS) {
        return;
    }
    C3D_Tex *tex = (g_vfx_cur_tex != NULL) ? g_vfx_cur_tex : &g_vfx_tex;
    if (g_vfx_nbatches == 0u || g_vfx_batches[g_vfx_nbatches - 1u].tex != tex) {
        if (g_vfx_nbatches >= VFX_MAX_BATCHES) {
            return;
        }
        ScVfxBatch *bat = &g_vfx_batches[g_vfx_nbatches++];
        bat->tex = tex;
        bat->start = (uint16_t)g_vfx_vcount;
        bat->count = 0u;
    }
    ScStageVertex *v = &g_vfx_vbo[g_vfx_vcount];
    v[0] = (ScStageVertex){ x0, y0, z0, u0, v0, r, g, b, a };
    v[1] = (ScStageVertex){ x1, y1, z1, u1, v0, r, g, b, a };
    v[2] = (ScStageVertex){ x2, y2, z2, u1, v1, r, g, b, a };
    v[3] = (ScStageVertex){ x0, y0, z0, u0, v0, r, g, b, a };
    v[4] = (ScStageVertex){ x2, y2, z2, u1, v1, r, g, b, a };
    v[5] = (ScStageVertex){ x3, y3, z3, u0, v1, r, g, b, a };
    g_vfx_vcount += 6u;
    g_vfx_batches[g_vfx_nbatches - 1u].count += 6u;
}

static void push_quad(float x0, float y0, float z0,
                      float x1, float y1, float z1,
                      float x2, float y2, float z2,
                      float x3, float y3, float z3,
                      uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    push_quad_uv(x0, y0, z0, x1, y1, z1, x2, y2, z2, x3, y3, z3,
                 0.0f, 0.0f, 1.0f, 1.0f, r, g, b, a);
}

static void push_billboard(float cx, float cy, float cz, float hw, float hh,
                           const float right[3], const float up[3],
                           uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    float rx = right[0] * hw, ry = right[1] * hw, rz = right[2] * hw;
    float ux = up[0] * hh,    uy = up[1] * hh,    uz = up[2] * hh;
    push_quad(cx - rx - ux, cy - ry - uy, cz - rz - uz,
              cx + rx - ux, cy + ry - uy, cz + rz - uz,
              cx + rx + ux, cy + ry + uy, cz + rz + uz,
              cx - rx + ux, cy - ry + uy, cz - rz + uz,
              r, g, b, a);
}

static void push_beam_segment_uv(const float a[3], const float b[3], float radius,
                                 const float cam_fwd[3],
                                 float u0, float v0, float u1, float v1,
                                 uint8_t cr, uint8_t cg, uint8_t cb, uint8_t ca) {
    float dx = b[0] - a[0];
    float dy = b[1] - a[1];
    float dz = b[2] - a[2];
    /* Perpendicular side = normalize(dir x cam_fwd) * radius */
    float sx = dy * cam_fwd[2] - dz * cam_fwd[1];
    float sy = dz * cam_fwd[0] - dx * cam_fwd[2];
    float sz = dx * cam_fwd[1] - dy * cam_fwd[0];
    float len2 = sx * sx + sy * sy + sz * sz;
    if (len2 < 1e-6f) {
        return;
    }
    float inv = radius / sqrtf(len2);
    sx *= inv; sy *= inv; sz *= inv;
    push_quad_uv(a[0] - sx, a[1] - sy, a[2] - sz,
                 a[0] + sx, a[1] + sy, a[2] + sz,
                 b[0] + sx, b[1] + sy, b[2] + sz,
                 b[0] - sx, b[1] - sy, b[2] - sz,
                 u0, v0, u1, v1, cr, cg, cb, ca);
}

static void push_beam_segment(const float a[3], const float b[3], float radius,
                              const float cam_fwd[3],
                              uint8_t cr, uint8_t cg, uint8_t cb, uint8_t ca) {
    push_beam_segment_uv(a, b, radius, cam_fwd, 0.0f, 0.0f, 1.0f, 1.0f, cr, cg, cb, ca);
}

static uint8_t clamp_u8_f(float x) {
    if (x <= 0.0f) return 0u;
    if (x >= 255.0f) return 255u;
    return (uint8_t)x;
}

static void read_bt3_aura_rgb(int32_t aura_type, uint8_t *r, uint8_t *g, uint8_t *b) {
    /* Read exact per-character aura palette directly from BT3's loaded EftAuraData (eft_n.h:154-155,
     * eft_n.c:473-538): color[9][13] at +0x510, colorB[5][13] at +0xC60 (values in 0..255). */
    *r = 180u; *g = 228u; *b = 255u;
    if (gEftAuraCfg == NULL || aura_type < 0) {
        return;
    }
    const uint8_t *cfg = (const uint8_t *)gEftAuraCfg;
    const float *c = NULL;
    if (aura_type >= 8 && aura_type <= 10) {
        int32_t alt = (aura_type == 9) ? 2 : (aura_type == 10 ? 3 : 0);
        c = (const float *)(cfg + 0xC60u + (size_t)alt * 13u * 16u);
    } else if (aura_type < 9) {
        c = (const float *)(cfg + 0x510u + (size_t)aura_type * 13u * 16u);
    }
    if (c != NULL && (c[0] > 1.0f || c[1] > 1.0f || c[2] > 1.0f)) {
        *r = clamp_u8_f(c[0]);
        *g = clamp_u8_f(c[1]);
        *b = clamp_u8_f(c[2]);
    }
}

static uint8_t ps2_surf_ch(float v) {
    float scaled = v * 2.0f;
    if (scaled <= 0.0f) return 0u;
    if (scaled >= 255.0f) return 255u;
    return (uint8_t)scaled;
}

/* Hardware PICA200 renderer for BT3 EftSurf water/lake surfaces (~0.05 ms vs ~7 ms PS2 CPU loop). */
static uint32_t draw_eft_surf_3d(const C3D_Mtx *mvp_world, int u_mvp_loc) {
    if (gEftSurf == NULL) {
        g_surf_cached_file = NULL;
        return 0u;
    }
    const uint8_t *surf = (const uint8_t *)gEftSurf;
    const uint8_t *file = *(const uint8_t *const *)(surf + 0x0004u);
    if (file == NULL) {
        g_surf_cached_file = NULL;
        return 0u;
    }
    int32_t version = *(const int32_t *)(file + 0x04u);
    int32_t tex_count = *(const int32_t *)(file + 0x10u);
    const uint8_t *file_texs = *(const uint8_t *const *)(file + 0x14u);
    int32_t mesh_count = *(const int32_t *)(file + 0x18u);
    const uint8_t *meshes = *(const uint8_t *const *)(file + 0x1Cu);
    if (version != 4 || mesh_count <= 0 || meshes == NULL) {
        return 0u;
    }

    if (g_surf_vbo == NULL) {
        g_surf_vbo = (ScStageVertex *)linearAlloc(SURF_MAX_VERTS * sizeof(ScStageVertex));
        if (g_surf_vbo == NULL) {
            return 0u;
        }
    }

    int stage_changed = (g_surf_cached_file != (const void *)file);
    if (stage_changed) {
        g_surf_cached_file = (const void *)file;
        g_surf_has_scroll = 0;
    }

    int need_rebuild = stage_changed || (g_surf_has_scroll && (g_vfx_anim_frame & 1u) == 0u);
    if (need_rebuild) {
        const float *rt_color_a = (const float *)(surf + 0x12C0u);
        const float *rt_color_b = (const float *)(surf + 0x12D0u);
        float bright = EftStage_GetTintScale();
        if (bright <= 0.01f) {
            bright = 1.0f;
        }

        g_surf_vcount = 0u;
        g_surf_nbatches = 0u;
        int any_scroll = 0;

        for (int32_t mi = 0; mi < mesh_count && g_surf_vcount + 3u <= SURF_MAX_VERTS; ++mi) {
            const uint8_t *m = meshes + (size_t)mi * 0x60u;
            int32_t tex_idx = *(const int32_t *)(m + 0x00u);
            int32_t tri_count = *(const int32_t *)(m + 0x04u);
            const uint8_t *tris = *(const uint8_t *const *)(m + 0x08u);
            float du = *(const float *)(m + 0x0Cu);
            float dv = *(const float *)(m + 0x10u);
            float mu = *(const float *)(m + 0x14u);
            float mv = *(const float *)(m + 0x18u);
            int32_t flags = *(const int32_t *)(m + 0x20u);

            if ((flags & 0x60) != 0 || tri_count <= 0 || tris == NULL) {
                continue; /* EFT_SURF_HIDDEN */
            }

            int is_wave = (flags & 0x80) != 0;
            int is_reflect = (flags & 0x800) != 0;
            if (is_wave || (!is_reflect && (du != 0.0f || dv != 0.0f))) {
                any_scroll = 1;
            }

            /* Reflective ocean surfaces (EFT_SURF_REFLECT) use PS2's custom dynamic normal-map
             * CLUT packet; shade them directly with the stage's authentic colorB/colorA tint on
             * PICA200 (zero extra texture RAM, zero per-frame CLUT rebuilds). */
            const void *pix_def = NULL;
            const void *clut_def = NULL;
            if (!is_reflect && file_texs != NULL && tex_idx >= 0 && tex_idx < tex_count) {
                const void *ft = (const void *)(file_texs + (size_t)tex_idx * 0x40u);
                pix_def = ft;
                clut_def = ft;
            }

            uint8_t blend = (flags & 0x08) ? OT_BLEND_ADD : OT_BLEND_ALPHA;
            float wave_ofs = is_wave ? (sinf(mu) * 0.05f) : 0.0f;

            if (g_surf_nbatches == 0u ||
                g_surf_bat_pix[g_surf_nbatches - 1u] != pix_def ||
                g_surf_bat_clut[g_surf_nbatches - 1u] != clut_def ||
                g_surf_batches[g_surf_nbatches - 1u].blend != blend) {
                if (g_surf_nbatches >= SURF_MAX_BATCHES) {
                    break;
                }
                uint32_t bi = g_surf_nbatches++;
                g_surf_bat_pix[bi] = pix_def;
                g_surf_bat_clut[bi] = clut_def;
                g_surf_batches[bi].tex = NULL;
                g_surf_batches[bi].start = (uint16_t)g_surf_vcount;
                g_surf_batches[bi].count = 0u;
                g_surf_batches[bi].blend = blend;
            }
            ScOtBatch *cur_bat = &g_surf_batches[g_surf_nbatches - 1u];

            for (int32_t ti = 0; ti < tri_count && g_surf_vcount + 3u <= SURF_MAX_VERTS; ++ti) {
                const uint8_t *tri = tris + (size_t)ti * 0x90u;
                for (int k = 0; k < 3; ++k) {
                    const uint8_t *v = tri + (size_t)k * 0x30u;
                    const float *pos = (const float *)(v + 0x00u);
                    const float *st  = (const float *)(v + 0x10u);
                    const float *col = (const float *)(v + 0x20u);

                    float u = st[0];
                    float tv = st[1];
                    if (is_wave) {
                        u += (tv < 0.5f) ? wave_ofs : -wave_ofs;
                        tv += mv;
                    } else if (!is_reflect) {
                        u += mu;
                        tv += mv;
                    }

                    uint8_t cr, cg, cb, ca;
                    if (is_reflect) {
                        cr = clamp_u8_f((rt_color_b[0] * 0.85f + rt_color_a[0] * 0.35f) * bright);
                        cg = clamp_u8_f((rt_color_b[1] * 0.85f + rt_color_a[1] * 0.35f) * bright);
                        cb = clamp_u8_f((rt_color_b[2] * 0.85f + rt_color_a[2] * 0.35f) * bright);
                        float a_f = (rt_color_a[3] > 20.0f ? rt_color_a[3] : 80.0f);
                        if (a_f < 72.0f) a_f = 72.0f;
                        if (a_f > 112.0f) a_f = 112.0f;
                        ca = (uint8_t)a_f;
                    } else {
                        cr = ps2_surf_ch(col[0] * bright);
                        cg = ps2_surf_ch(col[1] * bright);
                        cb = ps2_surf_ch(col[2] * bright);
                        ca = ps2_surf_ch(col[3]);
                    }

                    g_surf_vbo[g_surf_vcount++] = (ScStageVertex){
                        pos[0], -pos[1], -pos[2], u, tv, cr, cg, cb, ca
                    };
                }
                cur_bat->count += 3u;
            }
        }
        g_surf_has_scroll = any_scroll;
        if (g_surf_vcount > 0u) {
            GSPGPU_FlushDataCache(g_surf_vbo, g_surf_vcount * sizeof(ScStageVertex));
        }
    }

    if (g_surf_vcount == 0u) {
        return 0u;
    }

    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_mvp_loc, mvp_world);
    C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_CullFace(GPU_CULL_NONE);

    C3D_BufInfo *buf = C3D_GetBufInfo();
    BufInfo_Init(buf);
    BufInfo_Add(buf, g_surf_vbo, sizeof(ScStageVertex), 3, 0x210);

    C3D_Tex *bound_tex = (C3D_Tex *)1;
    uint8_t cur_blend = 0xFFu;
    int cur_textured = -1;

    for (uint32_t i = 0u; i < g_surf_nbatches; ++i) {
        const ScOtBatch *bat = &g_surf_batches[i];
        if (bat->count == 0u) {
            continue;
        }
        /* Keep surface texture stamped in cache each frame (O(1) with skip_hash=1). */
        C3D_Tex *tex = (g_surf_bat_pix[i] != NULL)
                           ? sc_menu_gfx_get_vfx_tex(g_surf_bat_pix[i], g_surf_bat_clut[i], 0u, 1)
                           : NULL;
        int want_tex = (tex != NULL);
        if (want_tex != cur_textured) {
            C3D_TexEnv *env = C3D_GetTexEnv(0);
            C3D_TexEnvInit(env);
            if (want_tex) {
                C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
                C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
            } else {
                C3D_TexEnvSrc(env, C3D_Both, GPU_PRIMARY_COLOR, 0, 0);
                C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
            }
            cur_textured = want_tex;
        }
        if (want_tex && tex != bound_tex) {
            C3D_TexBind(0, tex);
            bound_tex = tex;
        }
        if (bat->blend != cur_blend) {
            if (bat->blend == OT_BLEND_ADD) {
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
            } else {
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
            }
            cur_blend = bat->blend;
        }
        C3D_DrawArrays(GPU_TRIANGLES, (int)bat->start, (int)bat->count);
    }

    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
    return g_surf_vcount / 3u;
}

/* ---- Hardware PICA200 renderer for BT3 EftBurst planet-destruction sequence ---- */

typedef void (*ScBurstDrawFn)(void *);

static inline uint8_t burst_ps2_u8(int32_t v) {
    if (v <= 0) return 0u;
    int32_t s = v * 2;
    return (s >= 255) ? 255u : (uint8_t)s;
}

static inline uint8_t burst_clamp_u8(float v) {
    if (v <= 0.0f) return 0u;
    if (v >= 255.0f) return 255u;
    return (uint8_t)v;
}

static ScBurstBatch *burst_begin_batch(C3D_Tex *tex, uint8_t blend, uint8_t zwrite) {
    if (g_burst_nbatches > 0u) {
        ScBurstBatch *prev = &g_burst_batches[g_burst_nbatches - 1u];
        if (prev->tex == tex && prev->blend == blend && prev->zwrite == zwrite) {
            return prev;
        }
    }
    if (g_burst_nbatches >= BURST_MAX_BATCHES) {
        return NULL;
    }
    ScBurstBatch *bat = &g_burst_batches[g_burst_nbatches++];
    bat->tex = tex;
    bat->start = (uint16_t)g_burst_vcount;
    bat->count = 0u;
    bat->blend = blend;
    bat->zwrite = zwrite;
    return bat;
}

static void burst_push_quad(C3D_Tex *tex, uint8_t blend,
                            const float p0[3], const float p1[3],
                            const float p2[3], const float p3[3],
                            uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (g_burst_vcount + 6u > g_burst_vbo_cap) {
        return;
    }
    ScBurstBatch *bat = burst_begin_batch(tex, blend, 0u);
    if (bat == NULL) {
        return;
    }
    ScStageVertex *v = &g_burst_vbo[g_burst_vcount];
    v[0] = (ScStageVertex){ p0[0], p0[1], p0[2], 0.0f, 0.0f, r, g, b, a };
    v[1] = (ScStageVertex){ p1[0], p1[1], p1[2], 1.0f, 0.0f, r, g, b, a };
    v[2] = (ScStageVertex){ p2[0], p2[1], p2[2], 1.0f, 1.0f, r, g, b, a };
    v[3] = (ScStageVertex){ p0[0], p0[1], p0[2], 0.0f, 0.0f, r, g, b, a };
    v[4] = (ScStageVertex){ p2[0], p2[1], p2[2], 1.0f, 1.0f, r, g, b, a };
    v[5] = (ScStageVertex){ p3[0], p3[1], p3[2], 0.0f, 1.0f, r, g, b, a };
    g_burst_vcount += 6u;
    bat->count += 6u;
}

int sc_vfx_burst_active(void) {
    if (gEftBurst == NULL) {
        return 0;
    }
    int32_t end_req = *(const int32_t *)(gEftBurstRes + 0x14u);
    const void *model = *(const void *const *)(gEftBurstRes + 0x0Cu);
    const void *tpack = *(const void *const *)(gEftBurstRes + 0x04u);
    return (end_req == 0 && model != NULL && tpack != NULL) ? 1 : 0;
}

void sc_vfx_burst_release_idle(void) {
    if (g_burst_vbo != NULL && !sc_vfx_burst_active()) {
        C3D_FrameSync();
        linearFree(g_burst_vbo);
        g_burst_vbo = NULL;
        g_burst_vbo_cap = 0u;
    }
}

uint32_t sc_vfx_draw_burst(const C3D_Mtx *mvp_world, const C3D_Mtx *view_world, int u_mvp_loc) {
    if (!sc_vfx_burst_active() || mvp_world == NULL || view_world == NULL) {
        return 0u;
    }
    if (g_burst_vbo == NULL) {
        g_burst_vbo = (ScStageVertex *)linearAlloc(BURST_MAX_VERTS * sizeof(ScStageVertex));
        if (g_burst_vbo != NULL) {
            g_burst_vbo_cap = BURST_MAX_VERTS;
        } else {
            g_burst_vbo = (ScStageVertex *)linearAlloc(BURST_FALLBACK_VERTS * sizeof(ScStageVertex));
            if (g_burst_vbo == NULL) {
                return 0u;
            }
            g_burst_vbo_cap = BURST_FALLBACK_VERTS;
        }
    }

    const uint8_t *burst = (const uint8_t *)gEftBurst;
    const uint8_t *model = *(const uint8_t *const *)(gEftBurstRes + 0x0Cu);
    const uint8_t *tpack = *(const uint8_t *const *)(gEftBurstRes + 0x04u);
    int32_t group_count = *(const int32_t *)(model + 0x04u);
    const uint8_t *groups = *(const uint8_t *const *)(model + 0x08u);
    int32_t tex_count = *(const int32_t *)(model + 0x0Cu);
    const uint8_t *mtexs = *(const uint8_t *const *)(model + 0x10u);
    int32_t relocated = *(const int32_t *)(model + 0x14u);
    const uint8_t *ptexs = *(const uint8_t *const *)(tpack + 0x10u);
    if (relocated != 1 || groups == NULL || group_count <= 0) {
        return 0u;
    }

    int32_t frame = *(const int32_t *)(burst + 0x04u);
    float fade_dist = *(const float *)(burst + 0x08u);
    float inv_dist = (fade_dist > 0.001f) ? (1.0f / fade_dist) : 0.0f;
    float fade = (float)frame * (1.0f / 60.0f);
    if (fade > 1.0f) {
        fade = 1.0f;
    }
    const float inv4096 = 1.0f / 4096.0f;

    g_burst_vcount = 0u;
    g_burst_nbatches = 0u;

    /* 1. Planet + space starfield model (EftBurst_DrawModel, eft_d_b.c:562). */
    const void *env_tex_entry = (ptexs != NULL) ? (const void *)(ptexs + 6u * 0x40u) : NULL;
    for (int32_t gi = 0; gi < group_count; ++gi) {
        const uint8_t *grp = groups + (size_t)gi * 0x18u;
        int32_t gflags = *(const int32_t *)(grp + 0x00u);
        int32_t tex_idx = *(const int32_t *)(grp + 0x04u);
        const int16_t *verts = *(const int16_t *const *)(grp + 0x08u);
        const uint8_t *tris = *(const uint8_t *const *)(grp + 0x0Cu);
        float scale = *(const float *)(grp + 0x10u);
        int32_t tri_count = (int32_t)(*(const int16_t *)(grp + 0x14u));
        if (verts == NULL || tris == NULL || tri_count <= 0) {
            continue;
        }

        C3D_Tex *mtex = NULL;
        if (mtexs != NULL && tex_idx >= 0 && tex_idx < tex_count) {
            const void *entry = (const void *)(mtexs + (size_t)tex_idx * 0x40u);
            mtex = sc_menu_gfx_get_vfx_tex_ex(entry, entry, 256u, 1);
        }
        int has_env = (gflags & 0x800) != 0;
        float pos_scale = scale * inv4096;

        ScBurstBatch *base_bat = burst_begin_batch(mtex, OT_BLEND_ALPHA, 1u);
        if (base_bat != NULL) {
            for (int32_t ti = 0; ti < tri_count && g_burst_vcount + 3u <= g_burst_vbo_cap; ++ti) {
                const uint8_t *tri = tris + (size_t)ti * 0x1Eu;
                int16_t vi[3];
                int16_t uv_raw[6];
                memcpy(vi, tri + 0x00u, sizeof(vi));
                memcpy(uv_raw, tri + 0x06u, sizeof(uv_raw));
                const uint8_t *cols = tri + 0x12u;

                for (int k = 0; k < 3; ++k) {
                    const int16_t *vp = &verts[(int32_t)vi[k] * 3];
                    float px = (float)vp[0] * pos_scale;
                    float py = (float)vp[1] * pos_scale;
                    float pz = (float)vp[2] * pos_scale;
                    float u = (float)uv_raw[k * 2 + 0] * inv4096;
                    float tv = (float)uv_raw[k * 2 + 1] * inv4096;

                    float cr = (float)cols[k * 4 + 0];
                    float cg = (float)cols[k * 4 + 1];
                    float cb = (float)cols[k * 4 + 2];
                    uint8_t ca = burst_ps2_u8((int32_t)cols[k * 4 + 3]);

                    if (has_env && frame >= 11 && inv_dist > 0.0f) {
                        float dx = -px;
                        float dy = -py;
                        float dz = -50.0f - pz;
                        float len = sqrtf(dx * dx + dy * dy + dz * dz);
                        if (len < fade_dist) {
                            float lit = 255.0f - len * inv_dist * 255.0f;
                            if (lit > 255.0f) lit = 255.0f;
                            if (lit > 0.0f) {
                                cr += lit;
                                cg -= 0.2f * lit;
                                cb -= 0.8f * lit;
                            }
                        }
                    }

                    g_burst_vbo[g_burst_vcount++] = (ScStageVertex){
                        px, -py, -pz, u, tv,
                        burst_clamp_u8(cr), burst_clamp_u8(cg), burst_clamp_u8(cb), ca
                    };
                }
                base_bat->count += 3u;
            }
        }

        /* Second pass: incandescent lava cracks (envTex = texPack->tex[6], UV * 8.0, ALPHA_2 = 0x44). */
        if (has_env && frame >= 11 && inv_dist > 0.0f && env_tex_entry != NULL) {
            C3D_Tex *env_tex = sc_menu_gfx_get_vfx_tex_ex(env_tex_entry, env_tex_entry, 256u, 0);
            ScBurstBatch *env_bat = burst_begin_batch(env_tex, OT_BLEND_ALPHA, 0u);
            if (env_bat != NULL) {
                float alpha_k = fade * 0.6f * 2.0f; /* PS2 alpha 0..128 -> 3DS 0..255 */
                for (int32_t ti = 0; ti < tri_count && g_burst_vcount + 3u <= g_burst_vbo_cap; ++ti) {
                    const uint8_t *tri = tris + (size_t)ti * 0x1Eu;
                    int16_t vi[3];
                    int16_t uv_raw[6];
                    memcpy(vi, tri + 0x00u, sizeof(vi));
                    memcpy(uv_raw, tri + 0x06u, sizeof(uv_raw));

                    float px[3], py[3], pz[3];
                    uint8_t ea[3];
                    int any_lit = 0;
                    for (int k = 0; k < 3; ++k) {
                        const int16_t *vp = &verts[(int32_t)vi[k] * 3];
                        px[k] = (float)vp[0] * pos_scale;
                        py[k] = (float)vp[1] * pos_scale;
                        pz[k] = (float)vp[2] * pos_scale;
                        float dx = -px[k];
                        float dy = -py[k];
                        float dz = -50.0f - pz[k];
                        float len = sqrtf(dx * dx + dy * dy + dz * dz);
                        float lit = 255.0f - len * inv_dist * 255.0f;
                        if (lit > 255.0f) lit = 255.0f;
                        if (lit > 0.0f) {
                            ea[k] = burst_clamp_u8(lit * alpha_k);
                            if (ea[k] > 2u) {
                                any_lit = 1;
                            }
                        } else {
                            ea[k] = 0u;
                        }
                    }
                    if (!any_lit) {
                        continue;
                    }
                    for (int k = 0; k < 3; ++k) {
                        float u = (float)uv_raw[k * 2 + 0] * inv4096 * 8.0f;
                        float tv = (float)uv_raw[k * 2 + 1] * inv4096 * 8.0f;
                        g_burst_vbo[g_burst_vcount++] = (ScStageVertex){
                            px[k], -py[k], -pz[k], u, tv, 255u, 255u, 255u, ea[k]
                        };
                    }
                    env_bat->count += 3u;
                }
            }
        }
    }

    /* 2. Explosion particles (rings, flashes, 240 streaks, glows, sparks, debris). */
    float right[3] = { view_world->r[0].x, view_world->r[0].y, view_world->r[0].z };
    float up[3]    = { view_world->r[1].x, view_world->r[1].y, view_world->r[1].z };
    const uint8_t *ptcl_base = burst + 0x240u;

    for (uint32_t i = 0u; i < BURST_PTCL_MAX; ++i) {
        const uint8_t *p = ptcl_base + (size_t)i * 0x70u;
        int32_t visible = *(const int32_t *)(p + 0x64u);
        if (visible == 0) {
            continue;
        }
        const void *ptex_entry = *(const void *const *)(p + 0x48u);
        if (ptex_entry == NULL) {
            continue;
        }
        ScBurstDrawFn draw_fn;
        memcpy(&draw_fn, p + 0x58u, sizeof(draw_fn));

        C3D_Tex *ptex = sc_menu_gfx_get_vfx_tex_ex(ptex_entry, ptex_entry, 128u, 0);
        if (ptex == NULL) {
            ptex = &g_vfx_tex;
        }

        const float *pos = (const float *)(p + 0x00u);
        const float *rot = (const float *)(p + 0x20u);
        int32_t life = *(const int32_t *)(p + 0x40u);
        int32_t life_max = *(const int32_t *)(p + 0x44u);
        if (life_max <= 0) {
            life_max = 1;
        }
        float scale = *(const float *)(p + 0x4Cu);
        int32_t flags = *(const int32_t *)(p + 0x50u);
        uint32_t color = *(const uint32_t *)(p + 0x5Cu);
        int32_t alpha = *(const int32_t *)(p + 0x60u);

        float cx = pos[0], cy = -pos[1], cz = -pos[2];

        if (draw_fn == EftBurst_DrawQuad) {
            int32_t a_ps2 = (life_max < life * 2)
                                ? ((life_max - life) * 16 / life_max)
                                : (life * 16 / life_max);
            uint8_t ca = burst_ps2_u8(a_ps2);
            if (ca > 1u) {
                float q0[3] = { cx - scale, cy + scale, cz };
                float q1[3] = { cx + scale, cy + scale, cz };
                float q2[3] = { cx + scale, cy - scale, cz };
                float q3[3] = { cx - scale, cy - scale, cz };
                burst_push_quad(ptex, OT_BLEND_ADD, q0, q1, q2, q3, 255u, 255u, 255u, ca);
            }
        } else if (draw_fn == EftBurst_DrawQuadRot) {
            float sx = (flags & 0x10) ? scale : 1.0f;
            float sy = (flags & 0x20) ? scale : 1.0f;
            float ex[3], ey[3];
            if (flags & 0x80) {
                float ay = rot[1] + rot[0];
                float az = rot[2];
                float ca_y = cosf(ay), sa_y = sinf(ay);
                float ca_z = cosf(az), sa_z = sinf(az);
                /* Exact collapse of Rz(rot.z) * Ry(rot.y) * Ry(rot.x), converted to 3DS (x, -y, -z). */
                ex[0] =  ca_y * ca_z * sx;
                ex[1] = -ca_y * sa_z * sx;
                ex[2] =  sa_y * sx;
                ey[0] = -sa_z * sy;
                ey[1] = -ca_z * sy;
                ey[2] =  0.0f;
            } else {
                ex[0] = sx; ex[1] = 0.0f; ex[2] = 0.0f;
                ey[0] = 0.0f; ey[1] = -sy; ey[2] = 0.0f;
            }
            uint8_t cr, cg, cb;
            if (flags & 0x40) {
                cr = burst_ps2_u8((int32_t)(color & 0xFFu));
                cg = burst_ps2_u8((int32_t)((color >> 8) & 0xFFu));
                cb = burst_ps2_u8((int32_t)((color >> 16) & 0xFFu));
            } else {
                cr = 255u; cg = 160u; cb = 160u;
            }
            uint8_t ca = burst_ps2_u8(alpha * life / life_max);
            /* PS2 ALPHA_1: flags & 0x08 -> 0x44 (normal alpha), else 0x48 (additive). */
            uint8_t blend = (flags & 0x08) ? OT_BLEND_ALPHA : OT_BLEND_ADD;
            if (ca > 1u) {
                float q0[3] = { cx - ex[0] - ey[0], cy - ex[1] - ey[1], cz - ex[2] - ey[2] };
                float q1[3] = { cx + ex[0] - ey[0], cy + ex[1] - ey[1], cz + ex[2] - ey[2] };
                float q2[3] = { cx + ex[0] + ey[0], cy + ex[1] + ey[1], cz + ex[2] + ey[2] };
                float q3[3] = { cx - ex[0] + ey[0], cy - ex[1] + ey[1], cz - ex[2] + ey[2] };
                burst_push_quad(ptex, blend, q0, q1, q2, q3, cr, cg, cb, ca);
            }
        } else if (draw_fn == EftBurst_DrawSprite) {
            uint8_t cr, cg, cb, ca;
            if (flags & 0x40) {
                cr = burst_ps2_u8((int32_t)(color & 0xFFu));
                cg = burst_ps2_u8((int32_t)((color >> 8) & 0xFFu));
                cb = burst_ps2_u8((int32_t)((color >> 16) & 0xFFu));
                ca = burst_ps2_u8(alpha);
            } else {
                cr = 160u; cg = 160u; cb = 160u;
                ca = burst_ps2_u8(life * 80 / life_max);
            }
            /* PS2 ALPHA_1: flags & 0x08 -> 0x44 (alpha), 0x100 -> 0x42 (sub), else 0x48 (add). */
            uint8_t blend = (flags & 0x08) ? OT_BLEND_ALPHA
                                           : ((flags & 0x100) ? OT_BLEND_SUB : OT_BLEND_ADD);
            if (ca > 1u && scale > 0.01f) {
                float rx = right[0] * scale, ry = right[1] * scale, rz = right[2] * scale;
                float ux = up[0] * scale,    uy = up[1] * scale,    uz = up[2] * scale;
                float q0[3] = { cx - rx + ux, cy - ry + uy, cz - rz + uz };
                float q1[3] = { cx + rx + ux, cy + ry + uy, cz + rz + uz };
                float q2[3] = { cx + rx - ux, cy + ry - uy, cz + rz - uz };
                float q3[3] = { cx - rx - ux, cy - ry - uy, cz - rz - uz };
                burst_push_quad(ptex, blend, q0, q1, q2, q3, cr, cg, cb, ca);
            }
        }
    }

    if (g_burst_vcount == 0u) {
        return 0u;
    }

    GSPGPU_FlushDataCache(g_burst_vbo, g_burst_vcount * sizeof(ScStageVertex));

    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_mvp_loc, mvp_world);
    C3D_AlphaTest(true, GPU_GREATER, 2);
    C3D_CullFace(GPU_CULL_NONE);

    C3D_BufInfo *buf = C3D_GetBufInfo();
    BufInfo_Init(buf);
    BufInfo_Add(buf, g_burst_vbo, sizeof(ScStageVertex), 3, 0x210);

    C3D_Tex *bound_tex = (C3D_Tex *)1;
    uint8_t cur_blend = 0xFFu;
    uint8_t cur_zwrite = 0xFFu;
    int cur_textured = -1;

    for (uint32_t i = 0u; i < g_burst_nbatches; ++i) {
        const ScBurstBatch *bat = &g_burst_batches[i];
        if (bat->count == 0u) {
            continue;
        }
        int want_tex = (bat->tex != NULL);
        if (want_tex != cur_textured) {
            C3D_TexEnv *env = C3D_GetTexEnv(0);
            C3D_TexEnvInit(env);
            if (want_tex) {
                C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
                C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
            } else {
                C3D_TexEnvSrc(env, C3D_Both, GPU_PRIMARY_COLOR, 0, 0);
                C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
            }
            cur_textured = want_tex;
        }
        if (want_tex && bat->tex != bound_tex) {
            C3D_TexBind(0, bat->tex);
            bound_tex = bat->tex;
        }
        if (bat->zwrite != cur_zwrite) {
            C3D_DepthTest(true, GPU_GEQUAL, bat->zwrite ? GPU_WRITE_ALL : GPU_WRITE_COLOR);
            cur_zwrite = bat->zwrite;
        }
        if (bat->blend != cur_blend) {
            if (bat->blend == OT_BLEND_ADD) {
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
            } else if (bat->blend == OT_BLEND_SUB) {
                C3D_AlphaBlend(GPU_BLEND_REVERSE_SUBTRACT, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_ZERO, GPU_ONE);
            } else {
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
            }
            cur_blend = bat->blend;
        }
        C3D_DrawArrays(GPU_TRIANGLES, (int)bat->start, (int)bat->count);
    }

    /* Restore default PICA200 state for subsequent passes. */
    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
    C3D_SetAttrInfo(sc_renderer_stage_attr());
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);

    return g_burst_vcount / 3u;
}

uint32_t sc_vfx_draw(const C3D_Mtx *mvp_world, const C3D_Mtx *view_world, int u_mvp_loc) {
    if (!g_vfx_tex_ok || g_vfx_vbo == NULL) {
        return 0u;
    }
    vfx_begin_ot_tex_cache_frame();
    uint32_t surf_tris = draw_eft_surf_3d(mvp_world, u_mvp_loc);

    g_vfx_vcount = 0u;
    g_vfx_nbatches = 0u;
    g_vfx_anim_frame++;
    memset(&g_vfx_stats, 0, sizeof(g_vfx_stats));
    C3D_Tex *aura_flame0 = g_aura_tex_ok ? sc_tex_pack_find(&g_aura_tex, 0u) : NULL;
    C3D_Tex *aura_flame1 = g_aura_tex_ok ? sc_tex_pack_find(&g_aura_tex, 1u) : NULL;
    C3D_Tex *aura_spark  = g_aura_tex_ok ? sc_tex_pack_find(&g_aura_tex, 2u) : NULL;
    if (aura_flame0 == NULL) aura_flame0 = &g_vfx_tex;
    if (aura_flame1 == NULL) aura_flame1 = aura_flame0;
    if (aura_spark  == NULL) aura_spark  = &g_vfx_tex;
    vfx_use_tex(&g_vfx_tex);

    float right[3]   = { view_world->r[0].x, view_world->r[0].y, view_world->r[0].z };
    float up[3]      = { view_world->r[1].x, view_world->r[1].y, view_world->r[1].z };
    float cam_fwd[3] = { -view_world->r[2].x, -view_world->r[2].y, -view_world->r[2].z };

    /* 1. Active Ki-charging aura (EftCharge_IsActive) + passive/high-Ki gEftAuraPool.
     *    Drawn in 3D with PICA200 depth testing (~0.08 ms vs ~5.4 ms for L3[1] gEftAuraMgrClass). */
    for (int32_t side = 0; side < 2; ++side) {
        int32_t oid = BattleSide_GetObjId(side);
        if (oid < 0 || !EftCharge_IsActive(oid)) {
            continue;
        }
        _Alignas(16) float p_ps2[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        BtlCharApi_GetPos(oid, p_ps2);
        float h = BtlCharApi_GetHeight(oid);
        if (h < 10.0f || h > 60.0f) {
            h = 19.35f;
        }
        float cx = p_ps2[0], cy = -p_ps2[1], cz = -p_ps2[2];
        uint8_t ar = 180u, ag = 228u, ab = 255u;
        read_bt3_aura_rgb(BtlCharApi_GetAuraType(oid), &ar, &ag, &ab);

        float t = (float)g_vfx_anim_frame;
        float pulse = 0.88f + 0.14f * sinf(t * 0.55f);

        /* Core rising envelope slightly behind fighter center along camera forward so aura frames
         * the silhouette without cutting across the fighter's torso. */
        vfx_use_tex(aura_flame0);
        float back_ofs = h * 0.25f;
        float ax = cx + cam_fwd[0] * back_ofs;
        float ay = cy + cam_fwd[1] * back_ofs;
        float az = cz + cam_fwd[2] * back_ofs;
        float body_bot[3] = { ax, ay + h * 0.05f, az };
        float body_top[3] = { ax, ay + h * 1.42f * pulse, az };
        push_beam_segment_uv(body_bot, body_top, h * 0.46f * pulse, cam_fwd, 0.0f, 0.0f, 1.0f, 1.0f, ar, ag, ab, 85u);
        push_beam_segment_uv(body_bot, body_top, h * 0.22f * pulse, cam_fwd, 1.0f, 0.0f, 0.0f, 1.0f, 255u, 255u, 255u, 50u);

        /* 6 animated rising flame tongues swirling around the fighter */
        for (int k = 0; k < 6; ++k) {
            float phase = t * 0.22f + (float)k * 1.0471975f;
            float rise = fmodf(t * 0.09f + (float)k * 0.167f, 1.0f);
            float rad_ring = h * (0.38f - 0.12f * rise);
            float ox = cosf(phase) * rad_ring;
            float oz = sinf(phase) * rad_ring;
            float y0 = cy + h * (rise * 0.65f);
            float y1 = y0 + h * (0.62f + 0.22f * pulse);
            float fa[3] = { cx + ox, y0, cz + oz };
            float fb[3] = { cx + ox * 0.58f, y1, cz + oz * 0.58f };
            uint8_t fa_a = (uint8_t)((1.0f - rise * 0.55f) * 115.0f);
            float u0 = (k & 1) ? 1.0f : 0.0f;
            float u1 = (k & 1) ? 0.0f : 1.0f;
            vfx_use_tex((k & 1) ? aura_flame1 : aura_flame0);
            push_beam_segment_uv(fa, fb, h * 0.21f, cam_fwd, u0, 0.0f, u1, 1.0f, ar, ag, ab, fa_a);
        }

        /* Ground/base energy shock ring using authentic BT3 spark texture */
        vfx_use_tex(aura_spark);
        push_billboard(cx, cy + h * 0.10f, cz, h * 0.78f * pulse, h * 0.22f * pulse, right, up, ar, ag, ab, 125u);
    }

    /* 2a. Active Ki blasts, beams, breaths, and energy projectiles from gEftHitList (universal
     *     fallback for all 161 fighters, including DMA-direct projectiles like Janemba/Hirudegarn). */
    if (gEftHitList != NULL) {
        const uint8_t *hlist = (const uint8_t *)gEftHitList;
        int32_t hcount = *(const int32_t *)(hlist + 0x6400u);
        if (hcount > 64) {
            hcount = 64;
        }
        vfx_use_tex(&g_vfx_tex);
        for (int32_t i = 0; i < hcount; ++i) {
            const uint8_t *rec = hlist + (size_t)i * 0x190u;
            int32_t oid = *(const int32_t *)(rec + 0x000u);
            int32_t htype = *(const int32_t *)(rec + 0x00Cu);
            const float *orig_p = (const float *)(rec + 0x010u);
            const float *pos_p  = (const float *)(rec + 0x020u);
            const float *prev_p = (const float *)(rec + 0x030u);
            int32_t stype = *(const int32_t *)(rec + 0x070u);
            const uint8_t *sb = *(const uint8_t *const *)(rec + 0x080u);

            float px = pos_p[0], py = -pos_p[1], pz = -pos_p[2];
            if (!isfinite(px) || !isfinite(py) || !isfinite(pz)) {
                continue;
            }
            float rad = (htype == 0) ? 2.4f : 4.2f;
            if (sb != NULL) {
                float r_raw = (stype == 0) ? *(const float *)(sb + 0x10u) : *(const float *)(sb + 0x20u);
                if (isfinite(r_raw) && r_raw > 0.5f && r_raw < 80.0f) {
                    rad = r_raw * 0.55f;
                }
            }
            if (rad < 1.8f) rad = 1.8f;
            if (rad > 9.0f) rad = 9.0f;

            uint8_t kr = 255u, kg = 220u, kb = 120u;
            read_bt3_aura_rgb(BtlCharApi_GetAuraType(oid), &kr, &kg, &kb);

            /* Subtle compact core + glow (covers DMA-direct blasts without enveloping fighters) */
            push_billboard(px, py, pz, rad, rad, right, up, kr, kg, kb, 120u);
            push_billboard(px, py, pz, rad * 0.45f, rad * 0.45f, right, up, 255u, 255u, 255u, 150u);

            /* Trail / beam segment (origin -> pos for beams, or prevPos -> pos for fast blasts) */
            float tx = prev_p[0], ty = -prev_p[1], tz = -prev_p[2];
            if (htype == 1 && isfinite(orig_p[0]) && isfinite(orig_p[1]) && isfinite(orig_p[2])) {
                float odx = px - orig_p[0], ody = py - (-orig_p[1]), odz = pz - (-orig_p[2]);
                float od2 = odx * odx + ody * ody + odz * odz;
                if (od2 > 16.0f && od2 < 250000.0f) {
                    tx = orig_p[0];
                    ty = -orig_p[1];
                    tz = -orig_p[2];
                }
            }
            if (isfinite(tx) && isfinite(ty) && isfinite(tz)) {
                float ddx = px - tx, ddy = py - ty, ddz = pz - tz;
                float d2 = ddx * ddx + ddy * ddy + ddz * ddz;
                if (d2 > 4.0f && d2 < 250000.0f) {
                    float a_pt[3] = { tx, ty, tz };
                    float b_pt[3] = { px, py, pz };
                    push_beam_segment(a_pt, b_pt, rad * 0.65f, cam_fwd, kr, kg, kb, 115u);
                    push_beam_segment(a_pt, b_pt, rad * 0.30f, cam_fwd, 255u, 255u, 255u, 140u);
                }
            }
        }
    }

    /* 2b. Passive/high-Ki fighter aura flames & sparks from gEftAuraPool (authentic BT3 textures).
     * Note: eft_n.c stores EftAuraFlame/EftAuraSpark colors normalized in [0.0, 1.0]. */
    if (gEftAuraPool != NULL) {
        const uint8_t *pool = (const uint8_t *)gEftAuraPool;
        const uint8_t *flame = *(const uint8_t *const *)(pool + 0x014);
        uint32_t f_cnt = 0u;
        while (flame != NULL && f_cnt < VFX_MAX_FLAMES) {
            g_vfx_stats.flames_seen++;
            int32_t flags = *(const int32_t *)(flame + 0x00);
            if (!(flags & 0x1000)) {
                uint8_t flip = *(const uint8_t *)(flame + 0x0A);
                float u0 = flip ? 1.0f : 0.0f;
                float u1 = flip ? 0.0f : 1.0f;
                vfx_use_tex((flags & 0x100) ? aura_flame1 : aura_flame0);
                float fscale = *(const float *)(flame + 0x18);
                float size = *(const float *)(flame + 0x1C);
                float stretch = *(const float *)(flame + 0x20);
                const float *pos = (const float *)(flame + 0x50);
                const float *col = (const float *)(flame + 0x60);
                const float *dir = (const float *)(flame + 0x80);
                float sc = (fscale > 0.1f && fscale < 10.0f) ? fscale : 1.0f;
                float hw = (size > 0.1f ? size : 1.0f) * sc * 2.4f;
                float hh = (stretch > 0.2f ? stretch : 1.2f) * sc * 3.0f;
                if (hw > 14.0f) hw = 14.0f;
                if (hh > 22.0f) hh = 22.0f;
                uint8_t cr = clamp_u8_f(col[0] * 255.0f);
                uint8_t cg = clamp_u8_f(col[1] * 255.0f);
                uint8_t cb = clamp_u8_f(col[2] * 255.0f);
                uint8_t ca = clamp_u8_f(col[3] * 240.0f);
                if (ca > 6u) {
                    float px = pos[0], py = -pos[1], pz = -pos[2];
                    float dx = dir[0], dy = -dir[1], dz = -dir[2];
                    float dlen2 = dx * dx + dy * dy + dz * dz;
                    if (dlen2 > 0.01f) {
                        float inv = hh / sqrtf(dlen2);
                        float a[3] = { px - dx * inv * 0.40f, py - dy * inv * 0.40f, pz - dz * inv * 0.40f };
                        float b[3] = { px + dx * inv * 0.95f, py + dy * inv * 0.95f, pz + dz * inv * 0.95f };
                        push_beam_segment_uv(a, b, hw * 0.90f, cam_fwd, u0, 0.0f, u1, 1.0f, cr, cg, cb, ca);
                        if (ca > 48u) {
                            push_beam_segment_uv(a, b, hw * 0.42f, cam_fwd, u0, 0.0f, u1, 1.0f, 255u, 255u, 255u, (uint8_t)((ca * 3u) >> 2));
                        }
                    } else {
                        push_billboard(px, py, pz, hw, hh, right, up, cr, cg, cb, ca);
                    }
                    f_cnt++;
                    g_vfx_stats.flames_drawn++;
                }
            }
            flame = *(const uint8_t *const *)(flame + 0xC0);
        }

        vfx_use_tex(aura_spark);
        const uint8_t *spark = *(const uint8_t *const *)(pool + 0x020);
        uint32_t s_cnt = 0u;
        while (spark != NULL && s_cnt < VFX_MAX_SPARKS) {
            g_vfx_stats.sparks_seen++;
            float size = *(const float *)(spark + 0x18);
            const float *pos = (const float *)(spark + 0x30);
            const float *dir = (const float *)(spark + 0x60);
            const float *col = (const float *)(spark + 0x70);
            float hw = (size > 0.1f ? size : 0.6f) * 3.0f;
            if (hw > 9.0f) hw = 9.0f;
            uint8_t cr = clamp_u8_f(col[0] * 255.0f);
            uint8_t cg = clamp_u8_f(col[1] * 255.0f);
            uint8_t cb = clamp_u8_f(col[2] * 255.0f);
            uint8_t ca = clamp_u8_f(col[3] * 480.0f);
            if (ca > 6u) {
                float px = pos[0], py = -pos[1], pz = -pos[2];
                float dx = dir[0], dy = -dir[1], dz = -dir[2];
                float d2 = dx * dx + dy * dy + dz * dz;
                if (d2 > 0.01f) {
                    float inv = (hw * 2.0f) / sqrtf(d2);
                    float a[3] = { px - dx * inv, py - dy * inv, pz - dz * inv };
                    float b[3] = { px + dx * inv, py + dy * inv, pz + dz * inv };
                    push_beam_segment(a, b, hw * 0.40f, cam_fwd, cr, cg, cb, ca);
                } else {
                    push_billboard(px, py, pz, hw, hw, right, up, cr, cg, cb, ca);
                }
                s_cnt++;
                g_vfx_stats.sparks_drawn++;
            }
            spark = *(const uint8_t *const *)(spark + 0xA0);
        }
    }

    if (g_vfx_vcount == 0u) {
        return surf_tris;
    }

    GSPGPU_FlushDataCache(g_vfx_vbo, g_vfx_vcount * sizeof(ScStageVertex));

    /* Reuse stage shader + stage attr layout (pos, uv, rgba) with additive blending. */
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_mvp_loc, mvp_world);
    C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
    C3D_CullFace(GPU_CULL_NONE);

    C3D_BufInfo *buf = C3D_GetBufInfo();
    BufInfo_Init(buf);
    BufInfo_Add(buf, g_vfx_vbo, sizeof(ScStageVertex), 3, 0x210);

    C3D_Tex *bound_tex = NULL;
    for (uint32_t i = 0u; i < g_vfx_nbatches; ++i) {
        const ScVfxBatch *bat = &g_vfx_batches[i];
        if (bat->tex != bound_tex) {
            C3D_TexBind(0, bat->tex);
            bound_tex = bat->tex;
        }
        C3D_DrawArrays(GPU_TRIANGLES, (int)bat->start, (int)bat->count);
    }

    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);

    return surf_tris + (g_vfx_vcount / 3u);
}

/* ---- Authentic BT3 OT (BtlTaskList_Draw) 2D screen-space GIF REGLIST decoder ---- */

static inline void ps2_rgba_to_3ds(uint32_t r, uint32_t g, uint32_t b, uint32_t a,
                                   uint32_t layer,
                                   uint8_t *or_, uint8_t *og, uint8_t *ob, uint8_t *oa) {
    /* Preserve color saturation: PS2 GS 0x80 == 1.0, but BT3 often passes 0..255 hues.
       Boost RGB gently (1.5x) only when all channels are in 0..128; otherwise keep exact hue. */
    uint32_t m = r > g ? r : g;
    if (b > m) m = b;
    if (m <= 128u) {
        r += (r >> 1);
        g += (g >> 1);
        b += (b >> 1);
    }
    /* PS2 GS alpha is 0..128 (0x80 == 1.0). Keep additive combat VFX (layer 1) at full 2x
     * brightness; keep alpha-blended dust/smoke (layer 0) at 1.25x so clouds stay translucent. */
    a = (layer == 1u) ? (a << 1) : ((a * 5u) >> 2);
    *or_ = (r > 255u) ? 255u : (uint8_t)r;
    *og  = (g > 255u) ? 255u : (uint8_t)g;
    *ob  = (b > 255u) ? 255u : (uint8_t)b;
    *oa  = (a > 255u) ? 255u : (uint8_t)a;
}

static inline float u32_bits_to_f32(uint32_t bits) {
    float f;
    memcpy(&f, &bits, sizeof(f));
    return f;
}

/* Commutative additive OT triangle bucketing (collapses 60-80 interleaved draw calls to ~6-10). */
#define OT_ADD_MAX_BUCKETS 32u
static ScOtVertex   g_ot_add_verts[OT_MAX_TRIS_N3DS * 3u];
static int16_t       g_ot_add_next[OT_MAX_TRIS_N3DS];
static int16_t       g_ot_add_head[OT_ADD_MAX_BUCKETS];
static int16_t       g_ot_add_tail[OT_ADD_MAX_BUCKETS];
static C3D_Tex      *g_ot_add_tex[OT_ADD_MAX_BUCKETS];
static uint32_t      g_ot_add_nbuckets = 0u;
static uint32_t      g_ot_add_ntris = 0u;

static inline void ot_push_tri_direct(const ScOtVertex *a, const ScOtVertex *b, const ScOtVertex *c,
                                      C3D_Tex *tex, uint8_t blend) {
    uint32_t max_verts = g_vfx_high_visuals ? (OT_MAX_TRIS_N3DS * 3u) : (OT_MAX_TRIS_O3DS * 3u);
    if (g_ot_vcount + 3u > max_verts) {
        return;
    }
    if (g_ot_nbatches == 0u ||
        g_ot_batches[g_ot_nbatches - 1u].tex != tex ||
        g_ot_batches[g_ot_nbatches - 1u].blend != blend) {
        if (g_ot_nbatches >= OT_MAX_BATCHES) {
            return;
        }
        ScOtBatch *bat = &g_ot_batches[g_ot_nbatches++];
        bat->tex = tex;
        bat->start = (uint16_t)g_ot_vcount;
        bat->count = 0u;
        bat->blend = blend;
    }
    g_ot_vbo[g_ot_vcount++] = *a;
    g_ot_vbo[g_ot_vcount++] = *b;
    g_ot_vbo[g_ot_vcount++] = *c;
    g_ot_batches[g_ot_nbatches - 1u].count += 3u;
}

static inline void ot_push_tri(const ScOtVertex *a, const ScOtVertex *b, const ScOtVertex *c,
                               C3D_Tex *tex, uint8_t blend) {
    /* Fast PS2 screen-pixel off-screen reject (640x448) to save VBO space & GPU fillrate. */
    if ((a->px < -32.0f && b->px < -32.0f && c->px < -32.0f) ||
        (a->px > 672.0f && b->px > 672.0f && c->px > 672.0f) ||
        (a->py < -32.0f && b->py < -32.0f && c->py < -32.0f) ||
        (a->py > 480.0f && b->py > 480.0f && c->py > 480.0f)) {
        return;
    }
    if (blend == OT_BLEND_ADD) {
        uint32_t max_tris = g_vfx_high_visuals ? OT_MAX_TRIS_N3DS : OT_MAX_TRIS_O3DS;
        if (g_ot_add_ntris + (g_ot_vcount / 3u) >= max_tris) {
            return;
        }
        uint32_t bi = 0u;
        for (; bi < g_ot_add_nbuckets; ++bi) {
            if (g_ot_add_tex[bi] == tex) {
                break;
            }
        }
        if (bi == g_ot_add_nbuckets) {
            if (g_ot_add_nbuckets < OT_ADD_MAX_BUCKETS) {
                g_ot_add_tex[bi] = tex;
                g_ot_add_head[bi] = -1;
                g_ot_add_tail[bi] = -1;
                g_ot_add_nbuckets++;
            } else {
                ot_push_tri_direct(a, b, c, tex, blend);
                return;
            }
        }
        int16_t ti = (int16_t)g_ot_add_ntris++;
        ScOtVertex *dst = &g_ot_add_verts[(uint32_t)ti * 3u];
        dst[0] = *a;
        dst[1] = *b;
        dst[2] = *c;
        g_ot_add_next[ti] = -1;
        if (g_ot_add_tail[bi] >= 0) {
            g_ot_add_next[g_ot_add_tail[bi]] = ti;
        } else {
            g_ot_add_head[bi] = ti;
        }
        g_ot_add_tail[bi] = ti;
        return;
    }
    ot_push_tri_direct(a, b, c, tex, blend);
}

static void ot_flush_additive_buckets(void) {
    uint32_t max_verts = g_vfx_high_visuals ? (OT_MAX_TRIS_N3DS * 3u) : (OT_MAX_TRIS_O3DS * 3u);
    for (uint32_t bi = 0u; bi < g_ot_add_nbuckets; ++bi) {
        if (g_ot_add_head[bi] < 0 || g_ot_nbatches >= OT_MAX_BATCHES) {
            continue;
        }
        ScOtBatch *bat = &g_ot_batches[g_ot_nbatches];
        bat->tex = g_ot_add_tex[bi];
        bat->start = (uint16_t)g_ot_vcount;
        bat->count = 0u;
        bat->blend = OT_BLEND_ADD;
        for (int16_t ti = g_ot_add_head[bi]; ti >= 0 && g_ot_vcount + 3u <= max_verts; ti = g_ot_add_next[ti]) {
            const ScOtVertex *src = &g_ot_add_verts[(uint32_t)ti * 3u];
            g_ot_vbo[g_ot_vcount++] = src[0];
            g_ot_vbo[g_ot_vcount++] = src[1];
            g_ot_vbo[g_ot_vcount++] = src[2];
            bat->count += 3u;
        }
        if (bat->count > 0u) {
            g_ot_nbatches++;
        }
    }
}

static float g_ot_z_scale = 0.0f;
static float g_ot_z_bias = 0.0f;
static float g_ot_z_front = 0.0f;
static float g_ot_z_far = 0.0f;
static float g_ot_z_min = -0.9995f;
static float g_ot_z_max = 0.9995f;

static void ot_init_depth_mapping(const C3D_Mtx *ortho) {
    /* Map PS2 GS 24-bit Z (zOfs + zScale / dist) -> PICA200 Mtx_PerspTilt(N=1.5, F=12000) NDC
     * (z_ndc = n/(f-n) - f*n/((f-n)*dist), where -1.0 = near and 0.0 = far) -> ortho pz so OT
     * effects depth-test accurately against 3D stage geometry and fighters. */
    float z_ofs = -48.79f;
    float z_scale = 3263114.75f;
    if (gBtlCamView != NULL) {
        const uint8_t *vb = (const uint8_t *)gBtlCamView;
        float zmin  = *(const float *)(vb + 0x248);
        float zmax  = *(const float *)(vb + 0x24C);
        float nearz = *(const float *)(vb + 0x250);
        float farz  = *(const float *)(vb + 0x254);
        float dz = farz - nearz;
        if (dz > 1.0f && zmax > zmin && nearz > 0.01f) {
            z_ofs = (-zmax * nearz + zmin * farz) / dz;
            z_scale = farz * nearz * (zmax - zmin) / dz;
        }
    }
    const float n3 = 1.5f;
    const float f3 = 12000.0f;
    const float d3 = f3 - n3;
    const float a = -(f3 * n3) / (d3 * z_scale);
    const float b = (n3 / d3) - a * z_ofs;

    float m22 = ortho->r[2].z;
    float m23 = ortho->r[2].w;
    if (m22 > -1e-6f && m22 < 1e-6f) {
        m22 = -1.0f;
    }
    float inv_m22 = 1.0f / m22;
    g_ot_z_scale = a * inv_m22;
    g_ot_z_bias = (b - m23) * inv_m22;
    g_ot_z_front = (-0.9995f - m23) * inv_m22;
    g_ot_z_far = (-0.0005f - m23) * inv_m22;
    float z0 = (-0.9995f - m23) * inv_m22;
    float z1 = (-0.0005f - m23) * inv_m22;
    g_ot_z_min = (z0 < z1) ? z0 : z1;
    g_ot_z_max = (z0 > z1) ? z0 : z1;
}

typedef struct ScOtTexCacheEntry {
    uint64_t    tex0;
    const void *pix_img;
    const void *clut_img;
    C3D_Tex    *tex;
    uint32_t    vram_gen;
    uint32_t    frame_gen;
} ScOtTexCacheEntry;

static ScOtTexCacheEntry g_ot_tex_cache[OT_TEX_CACHE_SIZE];
static uint32_t g_ot_tex_gen = 0u;
static uint32_t g_ot_vram_gen = 0u;
static const void *g_ot_last_vram_ptr = NULL;
static uint32_t g_ot_last_vram_cnt = 0u;

static void vfx_begin_ot_tex_cache_frame(void) {
    g_ot_tex_gen++;
    if (g_ot_tex_gen == 0u) {
        memset(g_ot_tex_cache, 0, sizeof(g_ot_tex_cache));
        g_ot_tex_gen = 1u;
        g_ot_vram_gen = 1u;
    }
    uint32_t cur_cnt = (gEftVram != NULL) ? *(const uint32_t *)((const uint8_t *)gEftVram + 0x800u) : 0u;
    if (gEftVram != g_ot_last_vram_ptr || cur_cnt != g_ot_last_vram_cnt) {
        g_ot_last_vram_ptr = gEftVram;
        g_ot_last_vram_cnt = cur_cnt;
        g_ot_vram_gen++;
        if (g_ot_vram_gen == 0u) {
            memset(g_ot_tex_cache, 0, sizeof(g_ot_tex_cache));
            g_ot_vram_gen = 1u;
        }
    }
}

/* Resolve a BT3 OT packet's GS TEX0_1/TEX0_2 against gEftVram into a real cached PICA200 texture. */
static C3D_Tex *vfx_resolve_ot_tex(uint64_t tex0) {
    if (gEftVram == NULL || tex0 == 0ull) {
        return NULL;
    }
    int32_t tbp = (int32_t)(tex0 & 0x3FFFu);
    int32_t cbp = (int32_t)((tex0 >> 37) & 0x3FFFu);
    uint32_t csa = (uint32_t)((tex0 >> 56) & 0x1Fu);
    uint32_t slot = ((uint32_t)tbp ^ ((uint32_t)cbp * 7u) ^ (csa * 31u)) & (OT_TEX_CACHE_SIZE - 1u);
    ScOtTexCacheEntry *ce = &g_ot_tex_cache[slot];
    if (ce->frame_gen == g_ot_tex_gen && ce->tex0 == tex0) {
        return ce->tex;
    }
    const void *pix_img = NULL;
    const void *clut_img = NULL;
    if (ce->vram_gen == g_ot_vram_gen && ce->tex0 == tex0) {
        /* Persistent gEftVram mapping hit: skip 128-entry linear scan, just refresh sc_menu_gfx LRU. */
        pix_img = ce->pix_img;
        clut_img = ce->clut_img;
    } else {
        const uint8_t *vram = (const uint8_t *)gEftVram;
        uint32_t count = *(const uint32_t *)(vram + 0x800u);
        if (count == 0u) {
            return NULL;
        }
        if (count > 128u) {
            count = 128u;
        }
        for (uint32_t i = 0u; i < count; ++i) {
            const uint8_t *ent = vram + (size_t)i * 0x10u;
            const uint8_t *eft_tex = *(const uint8_t *const *)(ent + 0x00u);
            int32_t img_blk = *(const int32_t *)(ent + 0x04u);
            int32_t clut_blk = *(const int32_t *)(ent + 0x08u);
            int32_t flags = *(const int32_t *)(ent + 0x0Cu);
            if (eft_tex == NULL) {
                continue;
            }
            const void *img = *(const void *const *)(eft_tex + 0x08u);
            if (img == NULL) {
                continue;
            }
            if ((flags & 1) && img_blk == tbp) {
                pix_img = img;
            }
            if ((flags & 2) && clut_blk == cbp) {
                clut_img = img;
            }
            if (pix_img != NULL && (clut_img != NULL || cbp == 0)) {
                break;
            }
        }
        ce->pix_img = pix_img;
        ce->clut_img = clut_img;
        ce->vram_gen = g_ot_vram_gen;
    }
    C3D_Tex *res = (pix_img != NULL)
                       ? sc_menu_gfx_get_vfx_tex(pix_img, clut_img != NULL ? clut_img : pix_img, csa, 1)
                       : NULL;
    ce->tex0 = tex0;
    ce->tex = res;
    ce->frame_gen = g_ot_tex_gen;
    return res;
}

static void ot_decode_packet(const ScOtPrim *pkt, uint32_t layer, uint32_t slot) {
    if (pkt->qwc < 2u || pkt->qwc > 64u) {
        return;
    }
    const uint64_t *qw = (const uint64_t *)(pkt + 1);
    uint64_t gif_tag = qw[0];
    uint64_t regs = qw[1];
    uint32_t flg = (uint32_t)((gif_tag >> 58) & 3u);
    if (flg != 1u) {
        return; /* Only REGLIST (flg == 1); skip A+D state packets. */
    }
    uint32_t nloop = (uint32_t)(gif_tag & 0x7FFFu);
    uint32_t nreg = (uint32_t)((gif_tag >> 60) & 0xFu);
    if (nreg == 0u) nreg = 16u;
    uint32_t total_regs = nloop * nreg;
    uint32_t max_regs = (uint32_t)(pkt->qwc - 1u) * 2u;
    if (total_regs == 0u || total_regs > max_regs) {
        return;
    }

    uint32_t prim = (gif_tag & (1ull << 46)) ? (uint32_t)((gif_tag >> 47) & 0x7FFu) : 0u;
    uint64_t cur_tex0 = 0ull;
    uint8_t cur_r = 255u, cur_g = 255u, cur_b = 255u, cur_a = 255u;
    float cur_q = 1.0f;
    float cur_inv_q = 1.0f;
    float cur_s = 0.0f, cur_t = 0.0f;
    ScOtVertex verts[16];
    uint32_t vcnt = 0u;
    const uint32_t *d32 = (const uint32_t *)(qw + 2);
    uint32_t slot_iz = (slot > 0u && slot < OT_SLOT_COUNT - 1u) ? (((slot - 1u) << 8) + 128u) : 0u;

    for (uint32_t i = 0u; i < nloop; ++i) {
        for (uint32_t r = 0u; r < nreg; ++r) {
            uint32_t reg_id = (uint32_t)((regs >> (r * 4u)) & 0xFu);
            uint32_t lo = d32[0];
            uint32_t hi = d32[1];
            d32 += 2;
            switch (reg_id) {
            case 0x0u: /* PRIM */
                prim = lo & 0x7FFu;
                break;
            case 0x6u: /* TEX0_1 */
            case 0x7u: /* TEX0_2 */
                cur_tex0 = (uint64_t)lo | ((uint64_t)hi << 32);
                break;
            case 0x1u: { /* RGBAQ */
                ps2_rgba_to_3ds(lo & 0xFFu, (lo >> 8) & 0xFFu,
                                (lo >> 16) & 0xFFu, (lo >> 24) & 0xFFu,
                                layer, &cur_r, &cur_g, &cur_b, &cur_a);
                float q = u32_bits_to_f32(hi);
                if (q != cur_q) {
                    cur_q = q;
                    cur_inv_q = (q == 1.0f) ? 1.0f
                                            : ((q > 1e-5f || q < -1e-5f) ? (1.0f / q) : 1.0f);
                }
                break;
            }
            case 0x2u: { /* ST */
                cur_s = u32_bits_to_f32(lo);
                cur_t = u32_bits_to_f32(hi);
                break;
            }
            case 0x4u: /* XYZF2 */
            case 0x5u: /* XYZ2 */
                if (vcnt < 16u) {
                    int32_t ix = (int32_t)(lo & 0xFFFFu);
                    int32_t iy = (int32_t)(lo >> 16);
                    uint32_t iz = hi & 0xFFFFFFu;
                    float px = (float)(ix - 0x7000) * 0.0625f;
                    float py = (float)(iy - 0x7200) * 0.0625f;
                    float pz;
                    if (slot >= OT_SLOT_COUNT - 1u) {
                        pz = g_ot_z_front;
                    } else if (slot == 0u) {
                        if (iz > 0u && iz < 0xFFFF00u) {
                            pz = (float)iz * g_ot_z_scale + g_ot_z_bias;
                            if (pz < g_ot_z_min) pz = g_ot_z_min;
                            if (pz > g_ot_z_max) pz = g_ot_z_max;
                        } else {
                            pz = g_ot_z_far;
                        }
                    } else {
                        /* If BT3 left iz=0 (EftSteam/EftWater) or front=1 with a real depth slot,
                         * recover 3D depth from the OT slot index so effects depth-test accurately. */
                        uint32_t eff_iz = (iz == 0u || iz >= 0xFFFF00u) ? slot_iz : iz;
                        pz = (float)eff_iz * g_ot_z_scale + g_ot_z_bias;
                        if (pz < g_ot_z_min) pz = g_ot_z_min;
                        if (pz > g_ot_z_max) pz = g_ot_z_max;
                    }
                    /* Defer ST / Q division until vertex emit so ST-before-RGBAQ REGLIST packets use this vertex's Q,
                     * and pass pw = (1/Q) - 1.0 for PICA200 perspective-correct beam UV interpolation. */
                    float u = (cur_inv_q == 1.0f) ? cur_s : (cur_s * cur_inv_q);
                    float v = (cur_inv_q == 1.0f) ? cur_t : (cur_t * cur_inv_q);
                    float pw = (cur_inv_q >= 0.05f && cur_inv_q <= 200.0f) ? (cur_inv_q - 1.0f) : 0.0f;
                    verts[vcnt++] = (ScOtVertex){ px, py, pz, pw, u, v, cur_r, cur_g, cur_b, cur_a };
                }
                break;
            default:
                break;
            }
        }
    }

    if (vcnt < 2u) {
        return;
    }
    uint32_t ptype = prim & 7u;
    uint32_t tme = (prim >> 4) & 1u;
    uint32_t ctx = (prim >> 9) & 1u;
    uint8_t blend = (layer == 1u) ? OT_BLEND_ADD : (ctx ? OT_BLEND_SUB : OT_BLEND_ALPHA);

    /* Resolve authentic BT3 effect texture from TEX0_1/gEftVram; only fall back to glow if absent.
     * Note: sc_menu_gfx already pre-flips Y during PICA200 Morton swizzle, so V needs no flip. */
    C3D_Tex *tex = NULL;
    if (tme) {
        tex = vfx_resolve_ot_tex(cur_tex0);
        if (tex != NULL) {
            /* Use PS2 ST/Q directly with sc_menu_gfx's pre-flipped PICA200 texture layout. */
        } else if (ptype == 4u && vcnt == 4u) {
            float umin = verts[0].u, umax = verts[0].u;
            float vmin = verts[0].v, vmax = verts[0].v;
            for (uint32_t k = 1u; k < 4u; ++k) {
                if (verts[k].u < umin) umin = verts[k].u;
                if (verts[k].u > umax) umax = verts[k].u;
                if (verts[k].v < vmin) vmin = verts[k].v;
                if (verts[k].v > vmax) vmax = verts[k].v;
            }
            float du = umax - umin;
            float dv = vmax - vmin;
            if (du > 1e-4f && dv > 1e-4f && (du < 0.95f || dv < 0.95f || umin > 0.05f || vmin > 0.05f)) {
                for (uint32_t k = 0u; k < 4u; ++k) {
                    verts[k].u = (verts[k].u - umin) / du;
                    verts[k].v = (verts[k].v - vmin) / dv;
                }
            }
            tex = &g_vfx_tex;
        } else {
            C3D_Tex *at = g_aura_tex_ok ? sc_tex_pack_find(&g_aura_tex, 0u) : NULL;
            tex = (at != NULL) ? at : &g_vfx_tex;
        }
    }

    if (ptype == 3u) { /* TRIANGLE */
        for (uint32_t k = 0u; k + 2u < vcnt; k += 3u) {
            ot_push_tri(&verts[k], &verts[k + 1u], &verts[k + 2u], tex, blend);
        }
    } else if (ptype == 4u) { /* TRIANGLE_STRIP */
        for (uint32_t k = 2u; k < vcnt; ++k) {
            ot_push_tri(&verts[k - 2u], &verts[k - 1u], &verts[k], tex, blend);
        }
    } else if (ptype == 5u) { /* TRIANGLE_FAN */
        for (uint32_t k = 2u; k < vcnt; ++k) {
            ot_push_tri(&verts[0], &verts[k - 1u], &verts[k], tex, blend);
        }
    } else if (ptype == 6u) { /* SPRITE (2 corners -> axis-aligned quad) */
        for (uint32_t k = 0u; k + 1u < vcnt; k += 2u) {
            ScOtVertex v0 = verts[k];
            ScOtVertex v2 = verts[k + 1u];
            ScOtVertex v1 = v2; v1.py = v0.py; v1.v = v0.v;
            ScOtVertex v3 = v2; v3.px = v0.px; v3.u = v0.u;
            ot_push_tri(&v0, &v1, &v2, tex, blend);
            ot_push_tri(&v0, &v2, &v3, tex, blend);
        }
    }
}

uint32_t sc_vfx_draw_ot(const C3D_Mtx *ortho, int u_mvp_loc) {
    g_vfx_stats.ot_pkts = 0u;
    g_vfx_stats.ot_tris = 0u;
    g_vfx_stats.ot_btl_us = 0u;
    g_vfx_stats.ot_dec_us = 0u;
    if (!g_vfx_tex_ok || !g_ot_pkt_buf || !g_ot_slots || !g_ot_heads || !g_ot_vbo) {
        return 0u;
    }
    if (gBtlScene == NULL) {
        return 0u;
    }
    void *root = *(void **)gBtlScene;
    if (root == NULL) {
        return 0u;
    }

    uint32_t combat_pkt_bytes = g_vfx_high_visuals ? OT_COMBAT_PKT_BYTES_N3DS : OT_COMBAT_PKT_BYTES_O3DS;
    uint32_t stage_pkt_bytes  = g_vfx_high_visuals ? OT_STAGE_PKT_BYTES_N3DS  : OT_STAGE_PKT_BYTES_O3DS;
    uint32_t max_verts        = g_vfx_high_visuals ? (OT_MAX_TRIS_N3DS * 3u)  : (OT_MAX_TRIS_O3DS * 3u);

    /* Arm compact OT scratch: combat layers (1..4) get full budget so beams/Kamehameha never drop;
     * ambient stage layer (0) gets only leftover headroom and skips EftSurf's software PS2 water mesh. */
    gOtFirst = &g_ot_slots[0];
    gOtZ = &g_ot_slots[1];
    gOtLast = &g_ot_slots[OT_Z_SLOTS + 1u];
    gOtCur = (uint32_t *)g_ot_pkt_buf;
    gScOtSoftLimit = (void *)(g_ot_pkt_buf + combat_pkt_bytes);

    u64 t0 = svcGetSystemTick();
    ((int32_t *)gBtlScene)[0x20 / 4] = 0; /* notFirstView = 0 */
    EftGfx_UpdateClipPlanes();
    static const uint32_t k_layer_order[5] = { 1u, 2u, 3u, 4u, 0u };
    void **layers = (void **)((uint8_t *)gBtlScene + 0x08u);
    for (uint32_t oi = 0u; oi < 5u; ++oi) {
        uint32_t li = k_layer_order[oi];
        u64 budget = (li == 0u)
            ? (g_vfx_high_visuals ? OT_STAGE_BUDGET_TICKS_N3DS  : OT_STAGE_BUDGET_TICKS_O3DS)
            : (g_vfx_high_visuals ? OT_COMBAT_BUDGET_TICKS_N3DS : OT_COMBAT_BUDGET_TICKS_O3DS);
        gScOtSoftLimit = (void *)(g_ot_pkt_buf + ((li == 0u) ? stage_pkt_bytes : combat_pkt_bytes));
        if ((void *)gOtCur >= gScOtSoftLimit || (svcGetSystemTick() - t0) >= budget) {
            if (li == 0u) {
                break;
            }
            continue;
        }
        uint8_t *t = (uint8_t *)layers[li];
        if (t == NULL) {
            continue;
        }
        uint8_t bits = t[0];
        void **cls = *(void ***)((uint8_t *)t + 0x28u);
        if (cls != NULL && cls[5] != NULL && (bits & 2u)) {
            ((void (*)(void *))cls[5])(t);
        }
        void *child = *(void **)((uint8_t *)t + 0x24u);
        if (!(bits & 1u) && child != NULL) {
            if (li == 3u || li == 0u) {
                uint8_t *sub = *(uint8_t **)((uint8_t *)child + 0x04u); /* list->head */
                uint32_t sidx = 0u;
                while (sub != NULL) {
                    uint8_t *snext = *(uint8_t **)((uint8_t *)sub + 0x30u);
                    void **scls = *(void ***)((uint8_t *)sub + 0x28u);
                    int skip = (li == 3u && sidx == 1u) ||
                               (li == 0u && scls == (void **)(void *)D_002C35B8);
                    if (!skip) {
                        if ((void *)gOtCur >= gScOtSoftLimit || (svcGetSystemTick() - t0) >= budget) {
                            break;
                        }
                        uint8_t sbits = sub[0];
                        if (scls != NULL && scls[5] != NULL && (sbits & 2u)) {
                            ((void (*)(void *))scls[5])(sub);
                        }
                        void *schild = *(void **)((uint8_t *)sub + 0x24u);
                        if (!(sbits & 1u) && schild != NULL) {
                            BtlTaskList_Draw(schild);
                        }
                    }
                    sub = snext;
                    sidx++;
                }
            } else {
                BtlTaskList_Draw(child);
            }
        }
    }
    gScOtSoftLimit = NULL;
    u64 t1 = svcGetSystemTick();
    g_vfx_stats.ot_btl_us = (uint32_t)(((t1 - t0) * 1000u) / 268112u);

    /* Fast-exit if nothing was queued into the OT this frame. */
    uint32_t pkts = 0u;
    g_ot_vcount = 0u;
    g_ot_nbatches = 0u;
    g_ot_add_nbuckets = 0u;
    g_ot_add_ntris = 0u;
    int depth_mapped = 0;
    if (gOtCur != (uint32_t *)g_ot_pkt_buf) {
        ot_init_depth_mapping(ortho);
        depth_mapped = 1;
        uint32_t s = 0u;
        while (s < OT_SLOT_COUNT) {
            if (s + 8u < OT_SLOT_COUNT) {
                __builtin_prefetch(&g_ot_slots[s + 8u], 0, 0);
            }
            /* Fast 4-slot skip: most of the 4098 Z buckets are empty every frame. */
            if (s + 4u <= OT_SLOT_COUNT) {
                const ScOtSlot *b = &g_ot_slots[s];
                uintptr_t d4 =
                    ((uintptr_t)b[0].layer[0].tail ^ (uintptr_t)b[0].layer[0].head) |
                    ((uintptr_t)b[0].layer[1].tail ^ (uintptr_t)b[0].layer[1].head) |
                    ((uintptr_t)b[1].layer[0].tail ^ (uintptr_t)b[1].layer[0].head) |
                    ((uintptr_t)b[1].layer[1].tail ^ (uintptr_t)b[1].layer[1].head) |
                    ((uintptr_t)b[2].layer[0].tail ^ (uintptr_t)b[2].layer[0].head) |
                    ((uintptr_t)b[2].layer[1].tail ^ (uintptr_t)b[2].layer[1].head) |
                    ((uintptr_t)b[3].layer[0].tail ^ (uintptr_t)b[3].layer[0].head) |
                    ((uintptr_t)b[3].layer[1].tail ^ (uintptr_t)b[3].layer[1].head);
                if (d4 == 0u) {
                    s += 4u;
                    continue;
                }
            }
            uint32_t end_s = (s + 4u <= OT_SLOT_COUNT) ? (s + 4u) : OT_SLOT_COUNT;
            for (; s < end_s; ++s) {
                ScOtSlot *slot = &g_ot_slots[s];
                uintptr_t dirty = ((uintptr_t)slot->layer[0].tail ^ (uintptr_t)slot->layer[0].head) |
                                  ((uintptr_t)slot->layer[1].tail ^ (uintptr_t)slot->layer[1].head);
                if (dirty == 0u) {
                    continue;
                }
                for (uint32_t l = 0u; l < OT_LAYER_COUNT; ++l) {
                    ScOtEntry *e = &slot->layer[l];
                    if (e->tail == e->head) {
                        continue;
                    }
                    if (g_ot_vcount + g_ot_add_ntris * 3u + 3u <= max_verts) {
                        for (const ScOtPrim *p = e->head->next; p != NULL; p = p->next) {
                            pkts++;
                            ot_decode_packet(p, l, s);
                            if (g_ot_vcount + g_ot_add_ntris * 3u + 3u > max_verts) {
                                break;
                            }
                        }
                    }
                    /* Reset only non-empty slots so next frame needs zero bulk memset. */
                    e->head->next = NULL;
                    e->tail = e->head;
                }
            }
        }
    }

    gOtFirst = NULL;
    gOtZ = NULL;
    gOtLast = NULL;
    gOtCur = NULL;

    /* Emit all commutative additive VFX grouped by texture (cuts 60-80 draw calls to ~6-10). */
    ot_flush_additive_buckets();

    /* Authentic BT3 underwater camera filter (GfxWater_Draw): multiplicative stage-colored
     * tint (dst * src) so underwater scenes deepen into emerald/blue without washing out blacks. */
    float water_y = 0.0f;
    if (gBtlCamView != NULL && BtlStage_GetWaterLevel(&water_y)) {
        float cam_y = *(const float *)((const uint8_t *)gBtlCamView + 0x224u);
        if (water_y < cam_y) {
            const uint8_t *ws = (const uint8_t *)BtlStage_GetList90();
            uint8_t wr = 110u, wg = 205u, wb = 220u;
            if (ws != NULL && (*(const uint32_t *)ws & 1u)) {
                /* PS2 tint channels use 0x80 = 1.0x; scale to 0..225 for rich multiplicative tint. */
                uint32_t r2 = ((uint32_t)ws[4] * 7u) >> 2;
                uint32_t g2 = ((uint32_t)ws[5] * 7u) >> 2;
                uint32_t b2 = ((uint32_t)ws[6] * 7u) >> 2;
                wr = (uint8_t)(r2 < 56u ? 56u : (r2 > 224u ? 224u : r2));
                wg = (uint8_t)(g2 < 56u ? 56u : (g2 > 224u ? 224u : g2));
                wb = (uint8_t)(b2 < 56u ? 56u : (b2 > 224u ? 224u : b2));
            }
            if (!depth_mapped) {
                ot_init_depth_mapping(ortho);
            }
            ScOtVertex q0 = {   0.0f,   0.0f, g_ot_z_front, 0.0f, 0.0f, 0.0f, wr, wg, wb, 255u };
            ScOtVertex q1 = { 512.0f,   0.0f, g_ot_z_front, 0.0f, 0.0f, 0.0f, wr, wg, wb, 255u };
            ScOtVertex q2 = { 512.0f, 448.0f, g_ot_z_front, 0.0f, 0.0f, 0.0f, wr, wg, wb, 255u };
            ScOtVertex q3 = {   0.0f, 448.0f, g_ot_z_front, 0.0f, 0.0f, 0.0f, wr, wg, wb, 255u };
            ot_push_tri(&q0, &q1, &q2, NULL, OT_BLEND_MUL);
            ot_push_tri(&q0, &q2, &q3, NULL, OT_BLEND_MUL);
        }
    }

    g_vfx_stats.ot_pkts = pkts;
    g_vfx_stats.ot_tris = g_ot_vcount / 3u;
    if (g_ot_vcount == 0u) {
        g_vfx_stats.ot_dec_us = (uint32_t)(((svcGetSystemTick() - t1) * 1000u) / 268112u);
        return 0u;
    }

    GSPGPU_FlushDataCache(g_ot_vbo, g_ot_vcount * sizeof(ScOtVertex));

    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_mvp_loc, ortho);
    C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_CullFace(GPU_CULL_NONE);

    C3D_SetAttrInfo(&g_attr_ot);
    C3D_BufInfo *buf = C3D_GetBufInfo();
    BufInfo_Init(buf);
    BufInfo_Add(buf, g_ot_vbo, sizeof(ScOtVertex), 3, 0x210);

    C3D_Tex *bound_tex = (C3D_Tex *)1; /* sentinel */
    uint8_t cur_blend = 0xFFu;
    int cur_textured = -1;

    for (uint32_t i = 0u; i < g_ot_nbatches; ++i) {
        const ScOtBatch *bat = &g_ot_batches[i];
        int want_tex = (bat->tex != NULL);
        if (want_tex != cur_textured) {
            C3D_TexEnv *env = C3D_GetTexEnv(0);
            C3D_TexEnvInit(env);
            if (want_tex) {
                C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
                C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
            } else {
                C3D_TexEnvSrc(env, C3D_Both, GPU_PRIMARY_COLOR, 0, 0);
                C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
            }
            cur_textured = want_tex;
        }
        if (want_tex && bat->tex != bound_tex) {
            C3D_TexBind(0, bat->tex);
            bound_tex = bat->tex;
        }
        if (bat->blend != cur_blend) {
            if (bat->blend == OT_BLEND_ADD) {
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_SRC_ALPHA, GPU_ONE);
            } else if (bat->blend == OT_BLEND_SUB) {
                C3D_AlphaBlend(GPU_BLEND_REVERSE_SUBTRACT, GPU_BLEND_ADD, GPU_SRC_ALPHA, GPU_ONE, GPU_ZERO, GPU_ONE);
            } else if (bat->blend == OT_BLEND_MUL) {
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_DST_COLOR, GPU_ZERO, GPU_ZERO, GPU_ONE);
            } else {
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
            }
            cur_blend = bat->blend;
        }
        C3D_DrawArrays(GPU_TRIANGLES, (int)bat->start, (int)bat->count);
    }

    /* Restore default TexEnv, AlphaBlend, and DepthTest for HUD/overlays. */
    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
    C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
    C3D_SetAttrInfo(sc_renderer_stage_attr());

    g_vfx_stats.ot_dec_us = (uint32_t)(((svcGetSystemTick() - t1) * 1000u) / 268112u);
    return g_ot_vcount / 3u;
}
