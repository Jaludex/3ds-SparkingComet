#include "sc_vfx.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "pica_assets.h"
#include "sc_formats.h"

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
#define OT_PRIM_BUF_SZ  0x73000u
#define OT_MAX_TRIS     1024u
#define OT_MAX_VERTS    (OT_MAX_TRIS * 3u)
#define OT_MAX_BATCHES  128u

enum {
    OT_BLEND_ALPHA = 0,
    OT_BLEND_ADD   = 1,
    OT_BLEND_SUB   = 2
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
extern uint32_t *gOtCur;
extern void *gOtFirst;
extern void *gOtZ;
extern void *gOtLast;
extern void EftGfx_UpdateClipPlanes(void);
extern void BtlTaskList_Draw(void *list);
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

static uint8_t *g_ot_pkt_buf = NULL;
static ScOtSlot *g_ot_slots = NULL;
static ScOtPrim *g_ot_heads = NULL;
static ScStageVertex *g_ot_vbo = NULL;
static ScOtBatch g_ot_batches[OT_MAX_BATCHES];
static uint32_t g_ot_nbatches = 0u;
static uint32_t g_ot_vcount = 0u;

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
    g_ot_vbo = (ScStageVertex *)linearAlloc(OT_MAX_VERTS * sizeof(ScStageVertex));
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

uint32_t sc_vfx_draw(const C3D_Mtx *mvp_world, const C3D_Mtx *view_world, int u_mvp_loc) {
    if (!g_vfx_tex_ok || g_vfx_vbo == NULL) {
        return 0u;
    }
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

    /* 1. Active Ki blasts & technique beams/spheres from gEftHitList. */
    if (gEftHitList != NULL) {
        const uint8_t *hl = (const uint8_t *)gEftHitList;
        int32_t count = *(const int32_t *)(hl + 0x6400);
        if (count < 0) count = 0;
        if (count > 64) count = 64;

        for (int32_t i = 0; i < count; ++i) {
            const uint8_t *rec = hl + (size_t)i * 0x190u;
            int32_t obj_id = *(const int32_t *)(rec + 0x000);
            int32_t type   = *(const int32_t *)(rec + 0x00C);
            const float *pos_ps2  = (const float *)(rec + 0x020);
            const float *prev_ps2 = (const float *)(rec + 0x030);
            float p[3]    = { pos_ps2[0], -pos_ps2[1], -pos_ps2[2] };
            float prev[3] = { prev_ps2[0], -prev_ps2[1], -prev_ps2[2] };

            uint8_t cr = (obj_id == 0) ? 255u : 255u;
            uint8_t cg = (obj_id == 0) ? 225u : 150u;
            uint8_t cb = (obj_id == 0) ? 95u  : 75u;

            if (type == 0) {
                /* Ki blast: vivid outer glow + white-hot core + elongated motion trail */
                push_billboard(p[0], p[1], p[2], 6.5f, 6.5f, right, up, cr, cg, cb, 255u);
                push_billboard(p[0], p[1], p[2], 3.2f, 3.2f, right, up, 255u, 255u, 255u, 255u);
                float dx = p[0] - prev[0], dy = p[1] - prev[1], dz = p[2] - prev[2];
                float d2 = dx * dx + dy * dy + dz * dz;
                if (d2 > 0.04f) {
                    float tail[3] = { p[0] - dx * 2.2f, p[1] - dy * 2.2f, p[2] - dz * 2.2f };
                    push_beam_segment(tail, p, 3.2f, cam_fwd, cr, cg, cb, 220u);
                    push_beam_segment(prev, p, 1.5f, cam_fwd, 255u, 255u, 255u, 240u);
                }
            } else if (type == 1) {
                int32_t shape_type = *(const int32_t *)(rec + 0x070);
                const uint8_t *sa = *(const uint8_t *const *)(rec + 0x07C);
                const uint8_t *sb = *(const uint8_t *const *)(rec + 0x080);
                if (sa != NULL && sb != NULL && (shape_type == 0 || shape_type == 1)) {
                    if (shape_type == 1) {
                        /* Exact decomp layout (eft_j.c:785 ColCapsule_Set(a, &w->muzzle, &w->head, r)):
                         * sa+0x00 = beam muzzle, sa+0x10 = beam head, sa+0x20 = radius. */
                        const float *m_ps2 = (const float *)(sa + 0x00u);
                        const float *h_ps2 = (const float *)(sa + 0x10u);
                        float rad = *(const float *)(sa + 0x20u);
                        if (rad < 2.2f) rad = 2.2f;
                        if (rad > 22.0f) rad = 22.0f;
                        float muzzle[3] = { m_ps2[0], -m_ps2[1], -m_ps2[2] };
                        float head[3]   = { h_ps2[0], -h_ps2[1], -h_ps2[2] };

                        float dx = head[0] - muzzle[0];
                        float dy = head[1] - muzzle[1];
                        float dz = head[2] - muzzle[2];
                        float len = sqrtf(dx * dx + dy * dy + dz * dz);

                        uint8_t br = (obj_id == 0) ? 60u  : 255u;
                        uint8_t bg = (obj_id == 0) ? 185u : 155u;
                        uint8_t bb = (obj_id == 0) ? 255u : 55u;

                        if (len > 3.0f) {
                            /* Layered energy beam: animated BT3 flame sheath + luminous core + surge rings */
                            float pulse = 0.90f + 0.12f * sinf((float)g_vfx_anim_frame * 0.7f);
                            float scroll = fmodf((float)g_vfx_anim_frame * 0.14f, 1.0f);
                            vfx_use_tex(aura_flame0);
                            push_beam_segment_uv(muzzle, head, rad * 2.20f * pulse, cam_fwd,
                                                 0.0f, scroll, 1.0f, scroll + 1.0f, br, bg, bb, 155u);
                            vfx_use_tex(aura_flame1);
                            push_beam_segment_uv(muzzle, head, rad * 1.45f * pulse, cam_fwd,
                                                 1.0f, 1.0f - scroll, 0.0f, 2.0f - scroll, 165u, 232u, 255u, 195u);
                            vfx_use_tex(&g_vfx_tex);
                            push_beam_segment(muzzle, head, rad * 0.65f, cam_fwd, 255u, 255u, 255u, 235u);

                            /* Energy surge nodes spaced along the beam shaft */
                            int rings = (int)(len / 24.0f);
                            if (rings > 10) rings = 10;
                            vfx_use_tex(aura_spark);
                            for (int k = 1; k < rings; ++k) {
                                float t = (float)k / (float)rings;
                                float rx = muzzle[0] + dx * t;
                                float ry = muzzle[1] + dy * t;
                                float rz = muzzle[2] + dz * t;
                                push_billboard(rx, ry, rz, rad * 1.85f * pulse, rad * 1.85f * pulse, right, up, br, bg, bb, 165u);
                            }

                            /* Muzzle charge flare + beam head impact flare */
                            vfx_use_tex(&g_vfx_tex);
                            push_billboard(muzzle[0], muzzle[1], muzzle[2], rad * 2.2f * pulse, rad * 2.2f * pulse, right, up, br, bg, bb, 225u);
                            push_billboard(muzzle[0], muzzle[1], muzzle[2], rad * 1.0f, rad * 1.0f, right, up, 255u, 255u, 255u, 245u);
                            push_billboard(head[0], head[1], head[2], rad * 2.8f * pulse, rad * 2.8f * pulse, right, up, br, bg, bb, 240u);
                            push_billboard(head[0], head[1], head[2], rad * 1.3f, rad * 1.3f, right, up, 255u, 255u, 255u, 255u);
                        } else {
                            push_billboard(head[0], head[1], head[2], rad * 1.8f, rad * 1.8f, right, up, br, bg, bb, 240u);
                            push_billboard(head[0], head[1], head[2], rad * 0.8f, rad * 0.8f, right, up, 255u, 255u, 255u, 255u);
                        }
                    } else {
                        /* shape_type == 0: Sphere Super (Spirit Bomb / Energy Ball) or melee impact */
                        const float *h_ps2 = (const float *)(sa + 0x00u);
                        const float *t_ps2 = (const float *)(sb + 0x00u);
                        float rad = *(const float *)(sa + 0x10u);
                        if (rad < 1.8f) rad = 1.8f;
                        if (rad > 22.0f) rad = 22.0f;
                        float h[3] = { h_ps2[0], -h_ps2[1], -h_ps2[2] };
                        float t[3] = { t_ps2[0], -t_ps2[1], -t_ps2[2] };
                        float dx = h[0] - t[0], dy = h[1] - t[1], dz = h[2] - t[2];
                        if (dx * dx + dy * dy + dz * dz > 1.0f) {
                            push_beam_segment(t, h, rad * 1.25f, cam_fwd, cr, cg, cb, 210u);
                        }
                        push_billboard(h[0], h[1], h[2], rad * 1.7f, rad * 1.7f, right, up, cr, cg, cb, 240u);
                        push_billboard(h[0], h[1], h[2], rad * 0.8f, rad * 0.8f, right, up, 255u, 255u, 255u, 255u);
                    }
                } else {
                    /* Other technique shapes (shockwaves, area blasts, rushes): render scaled energy burst. */
                    float scale = *(const float *)(rec + 0x074);
                    float rad = (scale > 0.2f ? scale : 1.0f) * 6.0f;
                    if (rad > 26.0f) rad = 26.0f;
                    push_billboard(p[0], p[1], p[2], rad * 1.5f, rad * 1.5f, right, up, cr, cg, cb, 225u);
                    push_billboard(p[0], p[1], p[2], rad * 0.65f, rad * 0.65f, right, up, 255u, 255u, 255u, 245u);
                }
            } else {
                /* Explosion / shockwave hit record */
                push_billboard(p[0], p[1], p[2], 8.5f, 8.5f, right, up, 255u, 185u, 75u, 235u);
                push_billboard(p[0], p[1], p[2], 4.0f, 4.0f, right, up, 255u, 255u, 255u, 255u);
            }
        }
    }

    /* 2a. Active Ki-charging aura (EftCharge_IsActive: fires immediately on L2 even at <50% Ki). */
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

        /* Core rising envelope around fighter body using authentic BT3 flame texture */
        vfx_use_tex(aura_flame0);
        float body_bot[3] = { cx, cy + h * 0.05f, cz };
        float body_top[3] = { cx, cy + h * 1.42f * pulse, cz };
        push_beam_segment_uv(body_bot, body_top, h * 0.48f * pulse, cam_fwd, 0.0f, 0.0f, 1.0f, 1.0f, ar, ag, ab, 105u);
        push_beam_segment_uv(body_bot, body_top, h * 0.24f * pulse, cam_fwd, 1.0f, 0.0f, 0.0f, 1.0f, 255u, 255u, 255u, 65u);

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

    /* 3. Speed lines & dash streaks from gEftSpdLine (subtle translucent lines). */
    vfx_use_tex(&g_vfx_tex);
    if (gEftSpdLine != NULL) {
        const uint8_t *sl = (const uint8_t *)gEftSpdLine;
        /* trails[30] at +0x0000, stride 0x50 */
        for (uint32_t i = 0u; i < 30u; ++i) {
            const uint8_t *t = sl + i * 0x50u;
            int32_t flags = *(const int32_t *)(t + 0x40);
            if (!(flags & 1)) {
                continue;
            }
            const float *p0 = (const float *)(t + 0x00);
            const float *p1 = (const float *)(t + 0x10);
            float w = *(const float *)(t + 0x34);
            float alpha = *(const float *)(t + 0x38);
            uint8_t ca = clamp_u8_f(alpha * 0.85f);
            if (ca > 6u) {
                float a[3] = { p0[0], -p0[1], -p0[2] };
                float b[3] = { p1[0], -p1[1], -p1[2] };
                float rad = (w > 0.1f && w < 8.0f) ? (w * 0.40f) : 0.45f;
                push_beam_segment(b, a, rad, cam_fwd, 210u, 235u, 255u, ca);
            }
        }
        /* streaks[40] at +0x0960, stride 0x60 */
        for (uint32_t i = 0u; i < 40u; ++i) {
            const uint8_t *s = sl + 0x0960u + i * 0x60u;
            int32_t flags = *(const int32_t *)(s + 0x44);
            if (!(flags & 1)) {
                continue;
            }
            const float *p0 = (const float *)(s + 0x00);
            const float *p1 = (const float *)(s + 0x10);
            float w = *(const float *)(s + 0x38);
            float alpha = *(const float *)(s + 0x3C);
            uint8_t ca = clamp_u8_f(alpha * 0.85f);
            if (ca > 6u) {
                float a[3] = { p0[0], -p0[1], -p0[2] };
                float b[3] = { p1[0], -p1[1], -p1[2] };
                float rad = (w > 0.1f && w < 6.0f) ? (w * 0.35f) : 0.45f;
                push_beam_segment(b, a, rad, cam_fwd, 235u, 248u, 255u, ca);
            }
        }
    }

    /* 4. Fighter body lightning bolts from gEftBoltPool (SSJ2 / Cell / aura electricity). */
    if (gEftBoltPool != NULL) {
        const uint8_t *bp = (const uint8_t *)gEftBoltPool;
        const uint8_t *const *tasks = *(const uint8_t *const *const *)(bp + 0x470);
        if (tasks != NULL) {
            for (uint32_t side = 0u; side < 2u; ++side) {
                const uint8_t *task = tasks[side];
                if (task == NULL) {
                    continue;
                }
                const uint8_t *work = *(const uint8_t *const *)(task + 0x38);
                if (work == NULL) {
                    continue;
                }
                /* bolt[10] at +0x010, stride 0x90 */
                for (uint32_t b = 0u; b < 10u; ++b) {
                    const uint8_t *bolt = work + 0x010u + b * 0x90u;
                    int32_t bflags = *(const int32_t *)(bolt + 0x0C);
                    if (!(bflags & 1)) {
                        continue;
                    }
                    const float *org = (const float *)(bolt + 0x30);
                    const uint8_t *seg = *(const uint8_t *const *)(bolt + 0x00);
                    uint32_t guard = 0u;
                    while (seg != NULL && guard < 16u) {
                        const uint8_t *nxt = *(const uint8_t *const *)(seg + 0x30);
                        int32_t sflags = *(const int32_t *)(seg + 0x00);
                        if (nxt != NULL && (sflags & 2)) {
                            const float *sp0 = (const float *)(seg + 0x10);
                            const float *sp1 = (const float *)(nxt + 0x10);
                            float alpha = *(const float *)(seg + 0x2C);
                            uint8_t ca = clamp_u8_f(alpha * 255.0f);
                            if (ca > 8u) {
                                uint8_t cr = clamp_u8_f(*(const float *)(seg + 0x20) * 255.0f);
                                uint8_t cg = clamp_u8_f(*(const float *)(seg + 0x24) * 255.0f);
                                uint8_t cb = clamp_u8_f(*(const float *)(seg + 0x28) * 255.0f);
                                float p0[3] = { org[0] + sp0[0], -(org[1] + sp0[1]), -(org[2] + sp0[2]) };
                                float p1[3] = { org[0] + sp1[0], -(org[1] + sp1[1]), -(org[2] + sp1[2]) };
                                push_beam_segment(p0, p1, 1.3f, cam_fwd, cr, cg, cb, ca);
                                push_beam_segment(p0, p1, 0.45f, cam_fwd, 255u, 255u, 255u, ca);
                            }
                        }
                        seg = nxt;
                        guard++;
                    }
                }
            }
        }
    }

    /* 5. Electric zap arcs from gEftZapMgr (35-node pool). */
    if (gEftZapMgr != NULL) {
        const uint8_t *znodes = (const uint8_t *)gEftZapMgr + 0x17D0u;
        for (uint32_t i = 0u; i < 35u; ++i) {
            const uint8_t *n = znodes + i * 0x30u;
            int32_t flags = *(const int32_t *)(n + 0x20);
            if (!(flags & 1)) {
                continue;
            }
            const uint8_t *nxt = *(const uint8_t *const *)(n + 0x24);
            if (nxt == NULL || !(*(const int32_t *)(nxt + 0x20) & 1)) {
                continue;
            }
            const float *p0 = (const float *)(n + 0x00);
            const float *p1 = (const float *)(nxt + 0x00);
            float a[3] = { p0[0], -p0[1], -p0[2] };
            float b[3] = { p1[0], -p1[1], -p1[2] };
            float dx = b[0] - a[0], dy = b[1] - a[1], dz = b[2] - a[2];
            float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 > 0.01f && d2 < 10000.0f) {
                push_beam_segment(a, b, 1.6f, cam_fwd, 100u, 195u, 255u, 210u);
                push_beam_segment(a, b, 0.55f, cam_fwd, 255u, 255u, 255u, 255u);
            }
        }
    }

    if (g_vfx_vcount == 0u) {
        return 0u;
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

    return g_vfx_vcount / 3u;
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
    /* PS2 GS alpha is 0..128 (0x80 == 1.0). Keep additive slightly softer to avoid blowout. */
    a = (layer == 1u) ? ((a * 5u) >> 2) : (a << 1);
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

static void ot_push_tri(const ScStageVertex *a, const ScStageVertex *b, const ScStageVertex *c,
                        C3D_Tex *tex, uint8_t blend) {
    if (g_ot_vcount + 3u > OT_MAX_VERTS) {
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

static void ot_decode_packet(const ScOtPrim *pkt, uint32_t layer) {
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
    uint8_t cur_r = 255u, cur_g = 255u, cur_b = 255u, cur_a = 255u;
    float cur_q = 1.0f;
    float cur_u = 0.0f, cur_v = 0.0f;
    ScStageVertex verts[16];
    uint32_t vcnt = 0u;
    const uint64_t *data = qw + 2;

    for (uint32_t i = 0u; i < nloop; ++i) {
        for (uint32_t r = 0u; r < nreg; ++r) {
            uint32_t reg_id = (uint32_t)((regs >> (r * 4u)) & 0xFu);
            uint64_t val = data[i * nreg + r];
            switch (reg_id) {
            case 0x0u: /* PRIM */
                prim = (uint32_t)(val & 0x7FFu);
                break;
            case 0x1u: /* RGBAQ */
                ps2_rgba_to_3ds((uint32_t)(val & 0xFFu),
                                (uint32_t)((val >> 8) & 0xFFu),
                                (uint32_t)((val >> 16) & 0xFFu),
                                (uint32_t)((val >> 24) & 0xFFu),
                                layer, &cur_r, &cur_g, &cur_b, &cur_a);
                cur_q = u32_bits_to_f32((uint32_t)(val >> 32));
                break;
            case 0x2u: { /* ST */
                float s = u32_bits_to_f32((uint32_t)(val & 0xFFFFFFFFu));
                float t = u32_bits_to_f32((uint32_t)(val >> 32));
                if (cur_q > 1e-5f || cur_q < -1e-5f) {
                    cur_u = s / cur_q;
                    cur_v = t / cur_q;
                } else {
                    cur_u = s;
                    cur_v = t;
                }
                break;
            }
            case 0x4u: /* XYZF2 */
            case 0x5u: /* XYZ2 */
                if (vcnt < 16u) {
                    int32_t ix = (int32_t)(val & 0xFFFFu);
                    int32_t iy = (int32_t)((val >> 16) & 0xFFFFu);
                    float px = (float)(ix - 0x7000) * 0.0625f;
                    float py = (float)(iy - 0x7200) * 0.0625f;
                    /* Port_WideFactor()==1.25 aligns PS2 projection directly to 5:3 [0..512]x[0..448]. */
                    verts[vcnt++] = (ScStageVertex){ px, py, 0.0f, cur_u, cur_v, cur_r, cur_g, cur_b, cur_a };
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

    /* Normalize sub-atlas UVs on 4-vertex billboard strips so radial glow stays centered. */
    C3D_Tex *tex = NULL;
    if (tme) {
        if (ptype == 4u && vcnt == 4u) {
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
            ScStageVertex v0 = verts[k];
            ScStageVertex v2 = verts[k + 1u];
            ScStageVertex v1 = v2; v1.py = v0.py; v1.v = v0.v;
            ScStageVertex v3 = v2; v3.px = v0.px; v3.u = v0.u;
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

    /* Arm compact OT scratch (slots are already reset from init / previous frame). */
    gOtFirst = &g_ot_slots[0];
    gOtZ = &g_ot_slots[1];
    gOtLast = &g_ot_slots[OT_Z_SLOTS + 1u];
    gOtCur = (uint32_t *)g_ot_pkt_buf;

    u64 t0 = svcGetSystemTick();
    ((int32_t *)gBtlScene)[0x20 / 4] = 0; /* notFirstView = 0 */
    EftGfx_UpdateClipPlanes();
    BtlTaskList_Draw(root);
    u64 t1 = svcGetSystemTick();
    g_vfx_stats.ot_btl_us = (uint32_t)(((t1 - t0) * 1000u) / 268112u);

    /* Fast-exit if nothing was queued into the OT this frame. */
    uint32_t pkts = 0u;
    g_ot_vcount = 0u;
    g_ot_nbatches = 0u;
    if (gOtCur != (uint32_t *)g_ot_pkt_buf) {
        for (uint32_t s = 0u; s < OT_SLOT_COUNT; ++s) {
            for (uint32_t l = 0u; l < OT_LAYER_COUNT; ++l) {
                ScOtEntry *e = &g_ot_slots[s].layer[l];
                if (e->tail == e->head) {
                    continue;
                }
                if (g_ot_vcount + 3u <= OT_MAX_VERTS) {
                    for (const ScOtPrim *p = e->head->next; p != NULL; p = p->next) {
                        pkts++;
                        ot_decode_packet(p, l);
                        if (g_ot_vcount + 3u > OT_MAX_VERTS) {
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

    gOtFirst = NULL;
    gOtZ = NULL;
    gOtLast = NULL;
    gOtCur = NULL;

    g_vfx_stats.ot_pkts = pkts;
    g_vfx_stats.ot_tris = g_ot_vcount / 3u;
    if (g_ot_vcount == 0u) {
        g_vfx_stats.ot_dec_us = (uint32_t)(((svcGetSystemTick() - t1) * 1000u) / 268112u);
        return 0u;
    }

    GSPGPU_FlushDataCache(g_ot_vbo, g_ot_vcount * sizeof(ScStageVertex));

    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, u_mvp_loc, ortho);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_CullFace(GPU_CULL_NONE);

    C3D_BufInfo *buf = C3D_GetBufInfo();
    BufInfo_Init(buf);
    BufInfo_Add(buf, g_ot_vbo, sizeof(ScStageVertex), 3, 0x210);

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

    g_vfx_stats.ot_dec_us = (uint32_t)(((svcGetSystemTick() - t1) * 1000u) / 268112u);
    return g_ot_vcount / 3u;
}
