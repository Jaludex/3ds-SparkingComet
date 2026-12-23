#include "sc_vfx.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "sc_formats.h"

#define VFX_MAX_QUADS  256u
#define VFX_MAX_VERTS  (VFX_MAX_QUADS * 6u)
#define VFX_TEX_SIZE   32u
#define VFX_MAX_FLAMES 48u
#define VFX_MAX_SPARKS 24u

/* Opaque pointers into libbt3core.a (accessed by documented struct offsets). */
extern void *gEftHitList;
extern void *gEftAuraPool;
extern void BtlCharApi_GetPos(int32_t obj_id, float *out);

static C3D_Tex g_vfx_tex;
static int g_vfx_tex_ok = 0;
static ScStageVertex *g_vfx_vbo = NULL;
static uint32_t g_vfx_vcount = 0u;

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
                float glow = (r2 < 1.0f) ? expf(-r2 * 2.2f) * (1.0f - r2) : 0.0f;
                float core = (r2 < 0.20f) ? 1.0f : ((r2 < 0.45f) ? (1.0f - (r2 - 0.20f) * 4.0f) : 0.0f);
                float alpha_f = core > glow ? core : glow;
                uint32_t a = (uint32_t)(alpha_f * 15.0f + 0.5f);
                uint32_t c = (uint32_t)((0.75f + 0.25f * core) * 15.0f + 0.5f);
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
    C3D_TexSetWrap(&g_vfx_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    linearFree(staging);
    g_vfx_tex_ok = 1;
    return 1;
}

void sc_vfx_free(void) {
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

static void push_quad(float x0, float y0, float z0,
                      float x1, float y1, float z1,
                      float x2, float y2, float z2,
                      float x3, float y3, float z3,
                      uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (g_vfx_vcount + 6u > VFX_MAX_VERTS) {
        return;
    }
    ScStageVertex *v = &g_vfx_vbo[g_vfx_vcount];
    v[0] = (ScStageVertex){ x0, y0, z0, 0.0f, 0.0f, r, g, b, a };
    v[1] = (ScStageVertex){ x1, y1, z1, 1.0f, 0.0f, r, g, b, a };
    v[2] = (ScStageVertex){ x2, y2, z2, 1.0f, 1.0f, r, g, b, a };
    v[3] = (ScStageVertex){ x0, y0, z0, 0.0f, 0.0f, r, g, b, a };
    v[4] = (ScStageVertex){ x2, y2, z2, 1.0f, 1.0f, r, g, b, a };
    v[5] = (ScStageVertex){ x3, y3, z3, 0.0f, 1.0f, r, g, b, a };
    g_vfx_vcount += 6u;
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

static void push_beam_segment(const float a[3], const float b[3], float radius,
                              const float cam_fwd[3],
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
    push_quad(a[0] - sx, a[1] - sy, a[2] - sz,
              a[0] + sx, a[1] + sy, a[2] + sz,
              b[0] + sx, b[1] + sy, b[2] + sz,
              b[0] - sx, b[1] - sy, b[2] - sz,
              cr, cg, cb, ca);
}

static uint8_t clamp_u8_f(float x) {
    if (x <= 0.0f) return 0u;
    if (x >= 255.0f) return 255u;
    return (uint8_t)x;
}

uint32_t sc_vfx_draw(const C3D_Mtx *mvp_world, const C3D_Mtx *view_world, int u_mvp_loc) {
    if (!g_vfx_tex_ok || g_vfx_vbo == NULL) {
        return 0u;
    }
    g_vfx_vcount = 0u;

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
                            /* 3-layer Kamehameha cylinder (outer sheath + plasma + white-hot core) */
                            push_beam_segment(muzzle, head, rad * 2.10f, cam_fwd, br, bg, bb, 190u);
                            push_beam_segment(muzzle, head, rad * 1.30f, cam_fwd, 150u, 225u, 255u, 235u);
                            push_beam_segment(muzzle, head, rad * 0.60f, cam_fwd, 255u, 255u, 255u, 255u);

                            /* Energy surge nodes spaced along the beam shaft */
                            int rings = (int)(len / 26.0f);
                            if (rings > 10) rings = 10;
                            for (int k = 1; k < rings; ++k) {
                                float t = (float)k / (float)rings;
                                float rx = muzzle[0] + dx * t;
                                float ry = muzzle[1] + dy * t;
                                float rz = muzzle[2] + dz * t;
                                push_billboard(rx, ry, rz, rad * 1.75f, rad * 1.75f, right, up, br, bg, bb, 180u);
                            }

                            /* Muzzle charge sphere + massive beam head flare */
                            push_billboard(muzzle[0], muzzle[1], muzzle[2], rad * 2.0f, rad * 2.0f, right, up, br, bg, bb, 240u);
                            push_billboard(muzzle[0], muzzle[1], muzzle[2], rad * 0.95f, rad * 0.95f, right, up, 255u, 255u, 255u, 255u);
                            push_billboard(head[0], head[1], head[2], rad * 2.6f, rad * 2.6f, right, up, br, bg, bb, 255u);
                            push_billboard(head[0], head[1], head[2], rad * 1.25f, rad * 1.25f, right, up, 255u, 255u, 255u, 255u);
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
                }
            } else {
                /* Explosion / shockwave hit record */
                push_billboard(p[0], p[1], p[2], 7.5f, 7.5f, right, up, 255u, 190u, 80u, 235u);
                push_billboard(p[0], p[1], p[2], 3.5f, 3.5f, right, up, 255u, 255u, 255u, 255u);
            }
        }
    }

    /* 2. Fighter aura flames & sparks from gEftAuraPool (budgeted cap). */
    if (gEftAuraPool != NULL) {
        const uint8_t *pool = (const uint8_t *)gEftAuraPool;
        const uint8_t *flame = *(const uint8_t *const *)(pool + 0x014);
        uint32_t f_cnt = 0u;
        while (flame != NULL && f_cnt < VFX_MAX_FLAMES) {
            int32_t flags = *(const int32_t *)(flame + 0x00);
            if (!(flags & 0x1000)) {
                float size = *(const float *)(flame + 0x1C);
                float stretch = *(const float *)(flame + 0x20);
                const float *pos = (const float *)(flame + 0x50);
                const float *col = (const float *)(flame + 0x60);
                float hw = (size > 0.2f ? size : 1.0f) * 2.8f;
                float hh = hw * (stretch > 0.5f ? stretch : 1.0f);
                uint8_t cr = clamp_u8_f(col[0] * 2.0f);
                uint8_t cg = clamp_u8_f(col[1] * 2.0f);
                uint8_t cb = clamp_u8_f(col[2] * 2.0f);
                uint8_t ca = clamp_u8_f(col[3] * 1.6f);
                if (ca > 4u) {
                    push_billboard(pos[0], -pos[1], -pos[2], hw, hh, right, up, cr, cg, cb, ca);
                    f_cnt++;
                }
            }
            flame = *(const uint8_t *const *)(flame + 0xC0);
        }

        const uint8_t *spark = *(const uint8_t *const *)(pool + 0x020);
        uint32_t s_cnt = 0u;
        while (spark != NULL && s_cnt < VFX_MAX_SPARKS) {
            float size = *(const float *)(spark + 0x18);
            const float *pos = (const float *)(spark + 0x30);
            const float *col = (const float *)(spark + 0x70);
            float hw = (size > 0.1f ? size : 0.6f) * 2.4f;
            uint8_t cr = clamp_u8_f(col[0] * 2.0f);
            uint8_t cg = clamp_u8_f(col[1] * 2.0f);
            uint8_t cb = clamp_u8_f(col[2] * 2.0f);
            uint8_t ca = clamp_u8_f(col[3] * 2.0f);
            if (ca > 4u) {
                push_billboard(pos[0], -pos[1], -pos[2], hw, hw, right, up, cr, cg, cb, ca);
                s_cnt++;
            }
            spark = *(const uint8_t *const *)(spark + 0xA0);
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
    C3D_TexBind(0, &g_vfx_tex);

    C3D_BufInfo *buf = C3D_GetBufInfo();
    BufInfo_Init(buf);
    BufInfo_Add(buf, g_vfx_vbo, sizeof(ScStageVertex), 3, 0x210);
    C3D_DrawArrays(GPU_TRIANGLES, 0, (int)g_vfx_vcount);

    return g_vfx_vcount / 3u;
}
