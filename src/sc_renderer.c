#include "sc_renderer.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "fighter_skin2_shbin.h"
#include "sc_app_state.h"
#include "sc_asset_mgr.h"
#include "sc_menu_gfx.h"
#include "stage_shbin.h"

typedef struct ScShaderPair {
    DVLB_s *dvlb;
    shaderProgram_s prog;
    int u_mvp;
    int u_mtx_a;
    int u_mtx_b;
    int u_ofs_a;
    int u_ofs_b;
    int u_light_dir;
    int u_tint;
    int u_outline_scale;
} ScShaderPair;

typedef enum ScBt3HudMode {
    BT3_HUD_MODE_ALPHA = 0,         /* Normal alpha blend, stencil off */
    BT3_HUD_MODE_ADD = 1,           /* Additive blend, stencil off */
    BT3_HUD_MODE_STENCIL_CLEAR = 2, /* Clear stencil to 0 (no color/depth write) */
    BT3_HUD_MODE_STENCIL_SET_NZ = 3,/* Mask1 ctx=1: alpha > 0 -> stencil = 1 (no color write) */
    BT3_HUD_MODE_STENCIL_SET_HI = 4,/* Mask2 ctx=0: alpha >= 127 -> stencil = 1 (no color write) */
    BT3_HUD_MODE_MASK_ZERO = 5,     /* Mask1 ctx=0: alpha blend where stencil == 0 */
    BT3_HUD_MODE_MASK_ONE_ADD = 6   /* Mask2 ctx=1: additive blend where stencil == 1 */
} ScBt3HudMode;

typedef struct ScBt3HudBatch {
    C3D_Tex *tex;
    uint16_t start;
    uint16_t count;
    uint8_t mode;
    uint8_t is_tex;
} ScBt3HudBatch;

#define BT3_HUD_MAX_BATCHES 256u
#define BT3_HUD_MAX_VERTS   (512u * 6u)
#define SC_SHADOW_TEX_SIZE  32u
#define SC_SHADOW_MAX_VERTS 1024u

static ScShaderPair   g_sh_stage;
static ScShaderPair   g_sh_fighter;
static C3D_AttrInfo   g_attr_stage;
static C3D_AttrInfo   g_attr_fighter;
static C3D_Tex        g_toon_tex;
static int            g_toon_tex_ok = 0;
static C3D_Tex        g_shadow_tex;
static int            g_shadow_tex_ok = 0;
static ScStageVertex *g_shadow_vbo[2] = { NULL, NULL };
static uint32_t       g_shadow_vbo_idx = 0u;
static int            g_high_visuals = 0;

static ScTexPack      g_hud_res[4];
static ScTexPack      g_hud_icons;
static int            g_bt3_hud_ready = 0;
static ScStageVertex *g_bt3_hud_vbo = NULL;
static C3D_Mtx        g_bt3_hud_ortho;
static uint32_t       g_bt3_hud_vcount = 0u;
static ScBt3HudBatch  g_bt3_hud_batches[BT3_HUD_MAX_BATCHES];
static uint32_t       g_bt3_hud_nbatches = 0u;

static ScStageVertex *g_portrait_vbo = NULL;
static C3D_Mtx        g_hud_ortho_mtx;

int sc_renderer_init(void) {
    g_sh_stage.dvlb = DVLB_ParseFile((u32 *)stage_shbin, stage_shbin_size);
    g_sh_fighter.dvlb = DVLB_ParseFile((u32 *)fighter_skin2_shbin, fighter_skin2_shbin_size);
    if (g_sh_stage.dvlb == NULL || g_sh_fighter.dvlb == NULL) {
        return 0;
    }

    shaderProgramInit(&g_sh_stage.prog);
    shaderProgramSetVsh(&g_sh_stage.prog, &g_sh_stage.dvlb->DVLE[0]);
    g_sh_stage.u_mvp = shaderInstanceGetUniformLocation(g_sh_stage.prog.vertexShader, "mvp");

    shaderProgramInit(&g_sh_fighter.prog);
    shaderProgramSetVsh(&g_sh_fighter.prog, &g_sh_fighter.dvlb->DVLE[0]);
    g_sh_fighter.u_mvp = shaderInstanceGetUniformLocation(g_sh_fighter.prog.vertexShader, "mvp");
    g_sh_fighter.u_mtx_a = shaderInstanceGetUniformLocation(g_sh_fighter.prog.vertexShader, "mtxA");
    g_sh_fighter.u_mtx_b = shaderInstanceGetUniformLocation(g_sh_fighter.prog.vertexShader, "mtxB");
    g_sh_fighter.u_ofs_a = shaderInstanceGetUniformLocation(g_sh_fighter.prog.vertexShader, "ofsA");
    g_sh_fighter.u_ofs_b = shaderInstanceGetUniformLocation(g_sh_fighter.prog.vertexShader, "ofsB");
    g_sh_fighter.u_light_dir = shaderInstanceGetUniformLocation(g_sh_fighter.prog.vertexShader, "lightDir");
    g_sh_fighter.u_tint = shaderInstanceGetUniformLocation(g_sh_fighter.prog.vertexShader, "tintColor");
    g_sh_fighter.u_outline_scale = shaderInstanceGetUniformLocation(g_sh_fighter.prog.vertexShader, "outlineScale");

    /* Build 16x8 Morton-swizzled RGBA4444 anime cel-shading ramp (256 B VRAM). */
    bool toon_vram = C3D_TexInitVRAM(&g_toon_tex, 16u, 8u, GPU_RGBA4);
    if (toon_vram || C3D_TexInit(&g_toon_tex, 16u, 8u, GPU_RGBA4)) {
        uint16_t *st = (uint16_t *)linearAlloc(16u * 8u * sizeof(uint16_t));
        if (st != NULL) {
            uint8_t morton[64];
            for (uint32_t i = 0u; i < 64u; ++i) {
                uint32_t x = (i & 1u) | ((i & 4u) >> 1) | ((i & 16u) >> 2);
                uint32_t y = ((i & 2u) >> 1) | ((i & 8u) >> 2) | ((i & 32u) >> 3);
                morton[i] = (uint8_t)(y * 8u + x);
            }
            uint32_t pos = 0u;
            for (uint32_t tx = 0u; tx < 16u; tx += 8u) {
                for (uint32_t m = 0u; m < 64u; ++m) {
                    uint32_t sx = tx + (morton[m] & 7u);
                    /* Crisp 2-band DBZ anime ramp: cool shadow (cols 0..6), 1-px AA edge (col 7), full lit (8..15). */
                    uint32_t r, g, b;
                    if (sx <= 6u) {
                        r = 10u; g = 10u; b = 11u; /* ~0.65 cool anime shadow */
                    } else if (sx == 7u) {
                        r = 13u; g = 13u; b = 14u; /* crisp anti-aliased cel step */
                    } else {
                        r = 15u; g = 15u; b = 15u; /* full vibrant anime lit tone */
                    }
                    st[pos++] = (uint16_t)((r << 12) | (g << 8) | (b << 4) | 15u);
                }
            }
            GSPGPU_FlushDataCache(st, 16u * 8u * sizeof(uint16_t));
            C3D_TexLoadImage(&g_toon_tex, st, GPU_TEXFACE_2D, 0);
            if (!toon_vram) {
                C3D_TexFlush(&g_toon_tex);
            }
            C3D_TexSetFilter(&g_toon_tex, GPU_LINEAR, GPU_LINEAR);
            C3D_TexSetWrap(&g_toon_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
            linearFree(st);
            g_toon_tex_ok = 1;
        }
    }

    /* Build 32x32 Morton-swizzled RGBA4444 soft radial ground shadow texture (2 KiB VRAM). */
    bool sh_vram = C3D_TexInitVRAM(&g_shadow_tex, SC_SHADOW_TEX_SIZE, SC_SHADOW_TEX_SIZE, GPU_RGBA4);
    if (sh_vram || C3D_TexInit(&g_shadow_tex, SC_SHADOW_TEX_SIZE, SC_SHADOW_TEX_SIZE, GPU_RGBA4)) {
        uint16_t *st = (uint16_t *)linearAlloc(SC_SHADOW_TEX_SIZE * SC_SHADOW_TEX_SIZE * sizeof(uint16_t));
        if (st != NULL) {
            uint8_t morton[64];
            for (uint32_t i = 0u; i < 64u; ++i) {
                uint32_t x = (i & 1u) | ((i & 4u) >> 1) | ((i & 16u) >> 2);
                uint32_t y = ((i & 2u) >> 1) | ((i & 8u) >> 2) | ((i & 32u) >> 3);
                morton[i] = (uint8_t)(y * 8u + x);
            }
            uint32_t pos = 0u;
            for (uint32_t ty = 0u; ty < SC_SHADOW_TEX_SIZE; ty += 8u) {
                for (uint32_t tx = 0u; tx < SC_SHADOW_TEX_SIZE; tx += 8u) {
                    for (uint32_t m = 0u; m < 64u; ++m) {
                        uint32_t sx = tx + (morton[m] & 7u);
                        uint32_t sy = (SC_SHADOW_TEX_SIZE - 1u) - (ty + (morton[m] >> 3));
                        float dx = ((float)sx + 0.5f) / (float)SC_SHADOW_TEX_SIZE * 2.0f - 1.0f;
                        float dy = ((float)sy + 0.5f) / (float)SC_SHADOW_TEX_SIZE * 2.0f - 1.0f;
                        float r = sqrtf(dx * dx + dy * dy) / 0.90f;
                        if (r > 1.0f) r = 1.0f;
                        float t = 1.0f - r;
                        float af = t * t * (3.0f - 2.0f * t);
                        uint32_t a4 = (uint32_t)(af * 15.0f + 0.5f);
                        if (a4 > 15u) a4 = 15u;
                        st[pos++] = (uint16_t)(0xFFF0u | a4);
                    }
                }
            }
            GSPGPU_FlushDataCache(st, SC_SHADOW_TEX_SIZE * SC_SHADOW_TEX_SIZE * sizeof(uint16_t));
            C3D_TexLoadImage(&g_shadow_tex, st, GPU_TEXFACE_2D, 0);
            if (!sh_vram) {
                C3D_TexFlush(&g_shadow_tex);
            }
            C3D_TexSetFilter(&g_shadow_tex, GPU_LINEAR, GPU_LINEAR);
            C3D_TexSetWrap(&g_shadow_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
            linearFree(st);
            g_shadow_tex_ok = 1;
        }
    }
    g_shadow_vbo[0] = (ScStageVertex *)linearAlloc(SC_SHADOW_MAX_VERTS * sizeof(ScStageVertex));
    g_shadow_vbo[1] = (ScStageVertex *)linearAlloc(SC_SHADOW_MAX_VERTS * sizeof(ScStageVertex));
    g_shadow_vbo_idx = 0u;

    AttrInfo_Init(&g_attr_stage);
    AttrInfo_AddLoader(&g_attr_stage, 0, GPU_FLOAT, 3);         /* v0: position */
    AttrInfo_AddLoader(&g_attr_stage, 1, GPU_FLOAT, 2);         /* v1: uv */
    AttrInfo_AddLoader(&g_attr_stage, 2, GPU_UNSIGNED_BYTE, 4); /* v2: rgba */

    AttrInfo_Init(&g_attr_fighter);
    AttrInfo_AddLoader(&g_attr_fighter, 0, GPU_FLOAT, 3);         /* v0: position */
    AttrInfo_AddLoader(&g_attr_fighter, 1, GPU_FLOAT, 2);         /* v1: uv */
    AttrInfo_AddLoader(&g_attr_fighter, 2, GPU_BYTE, 3);          /* v2: normal */
    AttrInfo_AddLoader(&g_attr_fighter, 3, GPU_UNSIGNED_BYTE, 1); /* v3: weight_a */

    Mtx_OrthoTilt(&g_hud_ortho_mtx, 0.0f, 400.0f, 240.0f, 0.0f, -1.0f, 1.0f, false);
    Mtx_OrthoTilt(&g_bt3_hud_ortho, 0.0f, 512.0f, 448.0f, 0.0f, -1.0f, 1.0f, false);
    g_portrait_vbo = (ScStageVertex *)linearAlloc(12u * sizeof(ScStageVertex));
    g_bt3_hud_vbo = (ScStageVertex *)linearAlloc(BT3_HUD_MAX_VERTS * sizeof(ScStageVertex));
    if (g_bt3_hud_vbo != NULL) {
        if (sc_tex_pack_load(SC_BASE_SD_DIR "/hud_res0.sctex", &g_hud_res[0])) {
            sc_tex_pack_set_wrap(&g_hud_res[0], GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
            if (sc_tex_pack_load(SC_BASE_SD_DIR "/hud_res1.sctex", &g_hud_res[1])) {
                sc_tex_pack_set_wrap(&g_hud_res[1], GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
            }
            if (sc_tex_pack_load(SC_BASE_SD_DIR "/hud_res2.sctex", &g_hud_res[2])) {
                sc_tex_pack_set_wrap(&g_hud_res[2], GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
            }
            if (sc_tex_pack_load(SC_BASE_SD_DIR "/hud_res3.sctex", &g_hud_res[3])) {
                sc_tex_pack_set_wrap(&g_hud_res[3], GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
            }
            if (sc_tex_pack_load(SC_BASE_SD_DIR "/hud_icons.sctex", &g_hud_icons)) {
                sc_tex_pack_set_wrap(&g_hud_icons, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
            }
            g_bt3_hud_ready = 1;
        }
    }
    return 1;
}

void sc_renderer_fini(void) {
    if (g_bt3_hud_vbo != NULL) {
        linearFree(g_bt3_hud_vbo);
        g_bt3_hud_vbo = NULL;
    }
    if (g_bt3_hud_ready) {
        sc_tex_pack_free(&g_hud_res[0]);
        sc_tex_pack_free(&g_hud_res[1]);
        sc_tex_pack_free(&g_hud_res[2]);
        sc_tex_pack_free(&g_hud_res[3]);
        sc_tex_pack_free(&g_hud_icons);
        g_bt3_hud_ready = 0;
    }
    if (g_portrait_vbo != NULL) {
        linearFree(g_portrait_vbo);
        g_portrait_vbo = NULL;
    }
    for (int i = 0; i < 2; ++i) {
        if (g_shadow_vbo[i] != NULL) {
            linearFree(g_shadow_vbo[i]);
            g_shadow_vbo[i] = NULL;
        }
    }
    if (g_shadow_tex_ok) {
        C3D_TexDelete(&g_shadow_tex);
        g_shadow_tex_ok = 0;
    }
    if (g_toon_tex_ok) {
        C3D_TexDelete(&g_toon_tex);
        g_toon_tex_ok = 0;
    }
    if (g_sh_stage.dvlb != NULL) {
        shaderProgramFree(&g_sh_stage.prog);
        DVLB_Free(g_sh_stage.dvlb);
        g_sh_stage.dvlb = NULL;
    }
    if (g_sh_fighter.dvlb != NULL) {
        shaderProgramFree(&g_sh_fighter.prog);
        DVLB_Free(g_sh_fighter.dvlb);
        g_sh_fighter.dvlb = NULL;
    }
}

shaderProgram_s *sc_renderer_stage_prog(void) { return &g_sh_stage.prog; }
C3D_AttrInfo    *sc_renderer_stage_attr(void) { return &g_attr_stage; }
int              sc_renderer_stage_u_mvp(void) { return g_sh_stage.u_mvp; }
const C3D_Mtx   *sc_renderer_bt3_hud_ortho(void) { return &g_bt3_hud_ortho; }
ScTexPack       *sc_renderer_hud_icons(void) { return &g_hud_icons; }
int              sc_renderer_bt3_hud_ready(void) { return g_bt3_hud_ready; }

/* ---- Hierarchical idle pose (fallback when sim assets are absent) ---- */

static void build_fighter_pose_idle(const ScFighterAsset *f, float anim_t, C3D_Mtx *out_world) {
    uint32_t count = f->bone_count < SC_MAX_BONES ? f->bone_count : SC_MAX_BONES;
    int16_t stack_idx[32];
    int sp = 0;

    for (uint32_t i = 0; i < count; ++i) {
        const ScFighterBone *b = &f->bones[i];
        int parent_idx = sp > 0 ? (int)stack_idx[sp - 1] : -1;
        float rel_x = b->ofs_a[0];
        float rel_y = b->ofs_a[1];
        float rel_z = b->ofs_a[2];
        if (parent_idx >= 0) {
            const ScFighterBone *p = &f->bones[parent_idx];
            rel_x -= p->ofs_a[0];
            rel_y -= p->ofs_a[1];
            rel_z -= p->ofs_a[2];
        }

        C3D_Mtx local;
        Mtx_Identity(&local);
        Mtx_Translate(&local, rel_x, rel_y, rel_z, true);

        if (i == 0u) {
            Mtx_Translate(&local, 0.0f, 0.35f * sinf(anim_t * 2.0f), 0.0f, true);
        } else if (b->node_id == 0x03 || b->node_id == 0x04) {
            Mtx_RotateX(&local, 0.06f * sinf(anim_t * 2.0f), true);
        }

        if (parent_idx >= 0) {
            Mtx_Multiply(&out_world[i], &out_world[parent_idx], &local);
        } else {
            out_world[i] = local;
        }

        if (sp < 32) {
            stack_idx[sp++] = (int16_t)i;
        }
        for (uint16_t pop = 0; pop < b->pop && sp > 0; ++pop) {
            sp--;
        }
    }
}

/* ---- 3D stage & fighter passes ---- */

u32 sc_renderer_draw_stage_pass(ScStageAsset *stage,
                                const C3D_Mtx *mvp_sky,
                                const C3D_Mtx *mvp_world,
                                const C3D_Mtx *view_world,
                                int blend_only) {
    if (stage == NULL) {
        return 0u;
    }
    u32 tris = 0u;
    C3D_BindProgram(&g_sh_stage.prog);
    C3D_SetAttrInfo(&g_attr_stage);
    C3D_CullFace(GPU_CULL_NONE);

    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);

    uint16_t cur_layer = 0xFFFFu;
    C3D_Tex *bound_tex = NULL;

    for (uint32_t i = 0; i < stage->mesh_count; ++i) {
        const ScStageMesh *m = &stage->meshes[i];
        if (m->index_count < 3u) {
            continue;
        }
        if (blend_only ? (m->layer != SC_LAYER_BLEND) : (m->layer == SC_LAYER_BLEND)) {
            continue;
        }
        if (m->flags != 0u) {
            uint32_t obj_idx = (uint32_t)(m->flags >> 1) - 1u;
            int32_t want_broken = (int32_t)(m->flags & 1u);
            if (Sc_StgObjIsBroken(obj_idx) != want_broken) {
                continue;
            }
        }
        if (view_world != NULL && m->layer != SC_LAYER_SKY && stage->bounds != NULL) {
            const ScStageBounds *b = &stage->bounds[i];
            float zv = view_world->r[2].x * b->cx + view_world->r[2].y * b->cy +
                       view_world->r[2].z * b->cz + view_world->r[2].w;
            if (zv > b->radius + 1.5f) {
                continue;
            }
        }

        if (m->layer != cur_layer) {
            cur_layer = m->layer;
            if (cur_layer == SC_LAYER_SKY) {
                C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
                C3D_AlphaTest(true, GPU_GREATER, 4);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
                C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_sh_stage.u_mvp, mvp_sky);
            } else if (cur_layer == SC_LAYER_OPAQUE) {
                C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
                C3D_AlphaTest(false, GPU_ALWAYS, 0);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
                C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_sh_stage.u_mvp, mvp_world);
            } else if (cur_layer == SC_LAYER_ALPHATEST) {
                C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
                C3D_AlphaTest(true, GPU_GEQUAL, 160);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
                C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_sh_stage.u_mvp, mvp_world);
            } else {
                C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
                C3D_AlphaTest(true, GPU_GREATER, 4);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
                C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_sh_stage.u_mvp, mvp_world);
            }
        }

        C3D_Tex *tex = sc_tex_pack_find(&stage->tex_pack, m->tex_index);
        if (tex != NULL && tex != bound_tex) {
            C3D_TexBind(0, tex);
            bound_tex = tex;
        }

        C3D_BufInfo *buf = C3D_GetBufInfo();
        BufInfo_Init(buf);
        const uint8_t *vptr = (const uint8_t *)stage->vbo + (size_t)m->vertex_base * sizeof(ScStageVertex);
        BufInfo_Add(buf, vptr, sizeof(ScStageVertex), 3, 0x210);
        C3D_DrawElements(GPU_TRIANGLES, (int)m->index_count, C3D_UNSIGNED_SHORT, stage->ibo + m->index_offset);
        tris += m->index_count / 3u;
    }

    return tris;
}

void sc_renderer_set_high_visuals(int enabled) {
    g_high_visuals = enabled ? 1 : 0;
}

int sc_renderer_get_high_visuals(void) {
    return g_high_visuals;
}

static void apply_fighter_color_env(float tint_rgb, float tint_a,
                                    int has_kaioken, float kaioken_fade,
                                    float add_r, float add_g, float add_b) {
    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);

    C3D_TexEnv *env1 = C3D_GetTexEnv(1);
    C3D_TexEnvInit(env1);
    if (g_toon_tex_ok) {
        C3D_TexBind(1, &g_toon_tex);
        C3D_TexEnvSrc(env1, C3D_RGB, GPU_PREVIOUS, GPU_TEXTURE1, 0);
        C3D_TexEnvFunc(env1, C3D_RGB, GPU_MODULATE);
        C3D_TexEnvSrc(env1, C3D_Alpha, GPU_PREVIOUS, 0, 0);
        C3D_TexEnvFunc(env1, C3D_Alpha, GPU_REPLACE);
    }

    C3D_TexEnv *env2 = C3D_GetTexEnv(2);
    C3D_TexEnvInit(env2);
    if (has_kaioken) {
        uint32_t ka = (uint32_t)(kaioken_fade * (70.0f / 128.0f) * 255.0f + 0.5f);
        if (ka > 255u) ka = 255u;
        /* PICA200 TEXENV color layout: 0xAABBGGRR; PS2 Kaioken RGB = (0xFF, 0x44, 0x66). */
        C3D_TexEnvSrc(env2, C3D_RGB, GPU_CONSTANT, GPU_PREVIOUS, GPU_CONSTANT);
        C3D_TexEnvOpRgb(env2, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_ALPHA);
        C3D_TexEnvFunc(env2, C3D_RGB, GPU_INTERPOLATE);
        C3D_TexEnvSrc(env2, C3D_Alpha, GPU_PREVIOUS, 0, 0);
        C3D_TexEnvFunc(env2, C3D_Alpha, GPU_REPLACE);
        C3D_TexEnvColor(env2, (ka << 24) | 0x006644FFu);
    }

    C3D_TexEnv *env3 = C3D_GetTexEnv(3);
    C3D_TexEnvInit(env3);
    if (add_r > 0.5f || add_g > 0.5f || add_b > 0.5f) {
        uint32_t ar = (add_r >= 255.0f) ? 255u : (uint32_t)(add_r + 0.5f);
        uint32_t ag = (add_g >= 255.0f) ? 255u : (uint32_t)(add_g + 0.5f);
        uint32_t ab = (add_b >= 255.0f) ? 255u : (uint32_t)(add_b + 0.5f);
        C3D_TexEnvSrc(env3, C3D_RGB, GPU_PREVIOUS, GPU_CONSTANT, 0);
        C3D_TexEnvFunc(env3, C3D_RGB, GPU_ADD);
        C3D_TexEnvSrc(env3, C3D_Alpha, GPU_PREVIOUS, 0, 0);
        C3D_TexEnvFunc(env3, C3D_Alpha, GPU_REPLACE);
        C3D_TexEnvColor(env3, 0xFF000000u | (ab << 16) | (ag << 8) | ar);
    }

    C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_tint, tint_rgb, tint_rgb, tint_rgb, tint_a);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_outline_scale, 0.0f, 0.0f, 0.0f, 0.0f);
}

static void setup_fighter_draw_state(const C3D_Mtx *mvp) {
    C3D_BindProgram(&g_sh_fighter.prog);
    C3D_SetAttrInfo(&g_attr_fighter);
    C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    C3D_CullFace(GPU_CULL_NONE);

    apply_fighter_color_env(1.0f, 1.0f, 0, 0.0f, 0.0f, 0.0f, 0.0f);

    float lx = 0.35f, ly = 0.72f, lz = 0.60f;
    if (gBtlObjWork != NULL) {
        _Alignas(16) float ldir[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        BtlObjLight_GetDir(ldir);
        float len2 = ldir[0] * ldir[0] + ldir[1] * ldir[1] + ldir[2] * ldir[2];
        if (len2 > 0.01f) {
            lx = ldir[0];
            ly = -ldir[1];
            lz = -ldir[2];
        }
    }

    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_sh_fighter.u_mvp, mvp);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_light_dir, lx, ly, lz, 0.0f);
}

static void finish_fighter_draw_state(void) {
    C3D_TexEnvInit(C3D_GetTexEnv(1));
    C3D_TexEnvInit(C3D_GetTexEnv(2));
    C3D_TexEnvInit(C3D_GetTexEnv(3));
    /* Do not call C3D_TexBind(1, NULL): citro3d 1.7.1 dereferences tex->param for unit > 0. */
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
    C3D_CullFace(GPU_CULL_NONE);
}

u32 sc_renderer_draw_fighter_idle(ScFighterAsset *f, const C3D_Mtx *mvp, float anim_t) {
    static C3D_Mtx bone_world[SC_MAX_BONES];
    u32 tris = 0u;
    int has_alpha_parts = 0;

    build_fighter_pose_idle(f, anim_t, bone_world);
    setup_fighter_draw_state(mvp);

    C3D_Tex *bound_tex = NULL;
    for (int pass = 0; pass < 2; ++pass) {
        if (pass == 1) {
            if (!has_alpha_parts) {
                break;
            }
            C3D_CullFace(GPU_CULL_NONE);
            C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
            C3D_AlphaTest(true, GPU_GREATER, 8);
            C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                           GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                           GPU_ONE, GPU_ZERO);
        }
        for (uint32_t i = 0; i < f->part_count; ++i) {
            const ScFighterPart *part = &f->parts[i];
            if (part->index_count < 3u || part->flags != 0u) {
                continue;
            }
            int is_alpha = sc_tex_pack_is_alpha(&f->tex_pack, part->tex_index);
            if (pass == 0 && is_alpha) {
                has_alpha_parts = 1;
                continue;
            }
            if (pass == 1 && !is_alpha) {
                continue;
            }
            uint32_t bi = part->bone_index < f->bone_count && part->bone_index < SC_MAX_BONES ? part->bone_index : 0u;
            const ScFighterBone *b = &f->bones[bi];

            C3D_Tex *tex = sc_tex_pack_find(&f->tex_pack, part->tex_index);
            if (tex != NULL && tex != bound_tex) {
                C3D_TexBind(0, tex);
                bound_tex = tex;
            }

            C3D_FVUnifMtx3x4(GPU_VERTEX_SHADER, g_sh_fighter.u_mtx_a, &bone_world[bi]);
            C3D_FVUnifMtx3x4(GPU_VERTEX_SHADER, g_sh_fighter.u_mtx_b, &bone_world[bi]);
            C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_ofs_a, b->ofs_a[0], b->ofs_a[1], b->ofs_a[2], 1.0f);
            C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_ofs_b, b->ofs_a[0], b->ofs_a[1], b->ofs_a[2], 1.0f);

            C3D_BufInfo *buf = C3D_GetBufInfo();
            BufInfo_Init(buf);
            const uint8_t *vptr = (const uint8_t *)f->vbo +
                                  (f->ibo_baked ? 0u : (size_t)part->vertex_base * sizeof(ScFighterVertex));
            BufInfo_Add(buf, vptr, sizeof(ScFighterVertex), 4, 0x3210);
            C3D_DrawElements(GPU_TRIANGLES, (int)part->index_count, C3D_UNSIGNED_SHORT, f->ibo + part->index_offset);
            tris += part->index_count / 3u;
        }
    }

    finish_fighter_draw_state();
    return tris;
}

u32 sc_renderer_draw_fighter_live(ScFighterAsset *f, int32_t obj_id, const C3D_Mtx *mvp) {
    void *obj = (obj_id >= 0) ? BtlObj_Get(obj_id) : NULL;
    if (obj == NULL) {
        return 0u;
    }

    /* Honor native BT3 BtlObj visibility & vanish/fade flags (btl_obj.h:41-49, btl_obj.c:854-856). */
    const uint8_t *obj_bytes = (const uint8_t *)obj;
    int32_t obj_unk04 = *(const int32_t *)(obj_bytes + 0x0004);
    int32_t obj_active = *(const int32_t *)(obj_bytes + 0x0008);
    uint32_t state_flags = *(const uint32_t *)(obj_bytes + 0x0A40);
    if (obj_unk04 == 0 || obj_active == 0 || (state_flags & 0x2u) == 0u) {
        return 0u;
    }

    float tint_rgb = (state_flags & 0x00080000u) ? 0.0f : 1.0f; /* BTL_OBJ_FLAG_COLOR_BLACK */
    float tint_a = 1.0f;

    /* Authentic PS2 obj_render.c CLUT color stages (hardware PICA200 TEV2 + TEV3, 0 extra draw passes):
     *   1. BtlObjFade_Get (Kaioken red LERP): RGB(255, 68, 102) with alpha = fade * (70 / 128).
     *   2. BTL_OBJ_FLAG_COLOR_C (0x400000, Max Power / Power-Up): additive state.tint.rgb * (state.tint.w / 128).
     *   3. BtlObjFlash_GetColor (Perfect Smash white / hit-parry yellow): additive flash.rgb * alpha. */
    float kaioken_fade = 0.0f;
    int has_kaioken = (BtlObjFade_Get(obj, &kaioken_fade) != 0 && kaioken_fade > 0.005f);
    if (kaioken_fade > 1.0f) {
        kaioken_fade = 1.0f;
    }

    float add_r = 0.0f, add_g = 0.0f, add_b = 0.0f;
    if (state_flags & 0x00400000u) {
        const float *preset = (const float *)(obj_bytes + 0x0B0C); /* BtlObj.state (0xA40) + tint/preset (0xCC) */
        float ps = preset[3] * (1.0f / 128.0f);
        if (ps > 0.0f) {
            if (ps > 1.0f) ps = 1.0f;
            add_r += preset[0] * ps;
            add_g += preset[1] * ps;
            add_b += preset[2] * ps;
        }
    }
    _Alignas(16) float flash_col[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    float flash_a = 0.0f;
    if (BtlObjFlash_GetColor(obj, flash_col, &flash_a) != 0 && flash_a > 0.004f) {
        if (flash_a > 1.0f) {
            flash_a = 1.0f;
        }
        add_r += flash_col[0] * flash_a;
        add_g += flash_col[1] * flash_a;
        add_b += flash_col[2] * flash_a;
    }

    setup_fighter_draw_state(mvp);
    apply_fighter_color_env(tint_rgb, tint_a, has_kaioken, kaioken_fade, add_r, add_g, add_b);
    C3D_Tex *bound_tex = NULL;
    u32 tris = 0u;
    int has_alpha_parts = 0;

    /* Live facial animation state applies only to BTL_OBJ_TYPE_CHARA (type == 0), not auxiliary BtlObj props. */
    int32_t obj_type = *(const int32_t *)(obj_bytes + 0x0000);
    int32_t sub_state = 0;
    uint16_t want_mouth_v = 0u;
    int32_t face_tex_idx = -1;
    int32_t eye_frame = 0;
    if (obj_type == 0) {
        sub_state = BtlObj_GetSubState(obj);
        want_mouth_v = (sub_state >= 0 && sub_state < 8 && (f->mouth_mask & (uint16_t)(1u << sub_state)))
                           ? (uint16_t)(sub_state + 1)
                           : 0u;
        const uint8_t *mdl_hdr = *(const uint8_t *const *)(obj_bytes + 0x0040);
        if (mdl_hdr != NULL) {
            face_tex_idx = (int32_t)mdl_hdr[0x4C];
        }
        const uint8_t *face_st = *(const uint8_t *const *)(obj_bytes + 0x1664);
        if (face_st != NULL) {
            eye_frame = *(const int32_t *)(face_st + 0x10);
        }
    }

    static C3D_Mtx s_bone_a[SC_MAX_BONES];
    static C3D_Mtx s_bone_b[SC_MAX_BONES];
    static uint8_t s_bone_state[SC_MAX_BONES]; /* 0=unchecked, 1=hidden, 2=valid */
    uint32_t bone_n = f->bone_count < SC_MAX_BONES ? f->bone_count : SC_MAX_BONES;
    memset(s_bone_state, 0, bone_n);
    uint32_t last_bi = 0xFFFFFFFFu;
    if (f->ibo_baked) {
        C3D_BufInfo *buf = C3D_GetBufInfo();
        BufInfo_Init(buf);
        BufInfo_Add(buf, f->vbo, sizeof(ScFighterVertex), 4, 0x3210);
    }

    /* Pass 1: Opaque parts (populates s_bone_a/b cache for Pass 1b outline and Pass 2 alpha parts). */
    for (uint32_t i = 0; i < f->part_count; ++i) {
        const ScFighterPart *part = &f->parts[i];
        if (part->index_count < 3u) {
            continue;
        }
        uint32_t bi = (part->bone_index < f->bone_count) ? part->bone_index : 0u;
        const ScFighterBone *b = &f->bones[bi];
        int32_t node_id = (int32_t)b->node_id;
        uint16_t expected_v = (node_id == 0x30) ? want_mouth_v : 0u;
        if (part->flags != expected_v) {
            continue;
        }

        const C3D_Mtx *mtx_a_ptr;
        const C3D_Mtx *mtx_b_ptr;
        C3D_Mtx tmp_a, tmp_b;
        if (bi < SC_MAX_BONES) {
            uint8_t st = s_bone_state[bi];
            if (st == 1u) {
                continue;
            }
            if (st == 0u) {
                if (!BtlObj_IsNodeShown(obj, node_id)) {
                    s_bone_state[bi] = 1u;
                    continue;
                }
                const uint8_t *node = BtlObj_GetNode(obj, node_id);
                if (node == NULL || node[0x0C] == 0u) {
                    s_bone_state[bi] = 1u;
                    continue;
                }
                sc_ps2_mtx_to_c3d((const float *)(node + 0x10), &s_bone_a[bi]);
                if (b->parent_id >= 0) {
                    sc_ps2_mtx_to_c3d((const float *)(node + 0x50), &s_bone_b[bi]);
                } else {
                    s_bone_b[bi] = s_bone_a[bi];
                }
                s_bone_state[bi] = 2u;
            }
            mtx_a_ptr = &s_bone_a[bi];
            mtx_b_ptr = &s_bone_b[bi];
        } else {
            if (!BtlObj_IsNodeShown(obj, node_id)) {
                continue;
            }
            const uint8_t *node = BtlObj_GetNode(obj, node_id);
            if (node == NULL || node[0x0C] == 0u) {
                continue;
            }
            sc_ps2_mtx_to_c3d((const float *)(node + 0x10), &tmp_a);
            if (b->parent_id >= 0) {
                sc_ps2_mtx_to_c3d((const float *)(node + 0x50), &tmp_b);
            } else {
                tmp_b = tmp_a;
            }
            mtx_a_ptr = &tmp_a;
            mtx_b_ptr = &tmp_b;
        }

        if (sc_tex_pack_is_alpha(&f->tex_pack, part->tex_index)) {
            has_alpha_parts = 1;
            continue;
        }

        C3D_Tex *tex = NULL;
        if (face_tex_idx >= 0 && (int32_t)part->tex_index == face_tex_idx) {
            if (sub_state >= 4 && sub_state < 8) {
                tex = sc_tex_pack_find_exact(&f->tex_pack, (uint16_t)(0xF100u + (uint32_t)sub_state));
            } else if (eye_frame > 0) {
                tex = sc_tex_pack_find_exact(&f->tex_pack, (uint16_t)(0xF000u + (uint32_t)(eye_frame - 1)));
            }
        }
        if (tex == NULL) {
            tex = sc_tex_pack_find(&f->tex_pack, part->tex_index);
        }
        if (tex != NULL && tex != bound_tex) {
            C3D_TexBind(0, tex);
            bound_tex = tex;
        }

        if (bi >= SC_MAX_BONES || bi != last_bi) {
            const float *ob = (b->parent_id >= 0) ? b->ofs_b : b->ofs_a;
            C3D_FVUnifMtx3x4(GPU_VERTEX_SHADER, g_sh_fighter.u_mtx_a, mtx_a_ptr);
            C3D_FVUnifMtx3x4(GPU_VERTEX_SHADER, g_sh_fighter.u_mtx_b, mtx_b_ptr);
            C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_ofs_a, b->ofs_a[0], b->ofs_a[1], b->ofs_a[2], 1.0f);
            C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_ofs_b, ob[0], ob[1], ob[2], 1.0f);
            last_bi = (bi < SC_MAX_BONES) ? bi : 0xFFFFFFFFu;
        }

        if (!f->ibo_baked) {
            C3D_BufInfo *buf = C3D_GetBufInfo();
            BufInfo_Init(buf);
            const uint8_t *vptr = (const uint8_t *)f->vbo + (size_t)part->vertex_base * sizeof(ScFighterVertex);
            BufInfo_Add(buf, vptr, sizeof(ScFighterVertex), 4, 0x3210);
        }
        C3D_DrawElements(GPU_TRIANGLES, (int)part->index_count, C3D_UNSIGNED_SHORT, f->ibo + part->index_offset);
        tris += part->index_count / 3u;
    }

    /* Pass 1b: Optional N3DS / High-visuals inverted-hull anime ink outline pass (opaque parts only). */
    int did_outline = 0;
    if (g_high_visuals && tint_a >= 0.98f) {
        did_outline = 1;
        C3D_CullFace(GPU_CULL_BACK_CCW);
        C3D_TexEnv *env0 = C3D_GetTexEnv(0);
        C3D_TexEnvInit(env0);
        C3D_TexEnvSrc(env0, C3D_Both, GPU_PRIMARY_COLOR, 0, 0);
        C3D_TexEnvFunc(env0, C3D_Both, GPU_REPLACE);
        C3D_TexEnvInit(C3D_GetTexEnv(1));
        C3D_TexEnvInit(C3D_GetTexEnv(2));
        C3D_TexEnvInit(C3D_GetTexEnv(3));
        C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_tint, 0.10f, 0.08f, 0.12f, 1.0f);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_outline_scale, 0.06f, 0.0f, 0.0f, 0.0f);

        last_bi = 0xFFFFFFFFu;
        for (uint32_t i = 0; i < f->part_count; ++i) {
            const ScFighterPart *part = &f->parts[i];
            if (part->index_count < 3u || sc_tex_pack_is_alpha(&f->tex_pack, part->tex_index)) {
                continue;
            }
            uint32_t bi = (part->bone_index < f->bone_count) ? part->bone_index : 0u;
            if (bi >= SC_MAX_BONES || s_bone_state[bi] != 2u) {
                continue;
            }
            const ScFighterBone *b = &f->bones[bi];
            uint16_t expected_v = ((int32_t)b->node_id == 0x30) ? want_mouth_v : 0u;
            if (part->flags != expected_v) {
                continue;
            }
            if (bi != last_bi) {
                const float *ob = (b->parent_id >= 0) ? b->ofs_b : b->ofs_a;
                C3D_FVUnifMtx3x4(GPU_VERTEX_SHADER, g_sh_fighter.u_mtx_a, &s_bone_a[bi]);
                C3D_FVUnifMtx3x4(GPU_VERTEX_SHADER, g_sh_fighter.u_mtx_b, &s_bone_b[bi]);
                C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_ofs_a, b->ofs_a[0], b->ofs_a[1], b->ofs_a[2], 1.0f);
                C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_ofs_b, ob[0], ob[1], ob[2], 1.0f);
                last_bi = bi;
            }
            if (!f->ibo_baked) {
                C3D_BufInfo *buf = C3D_GetBufInfo();
                BufInfo_Init(buf);
                const uint8_t *vptr = (const uint8_t *)f->vbo + (size_t)part->vertex_base * sizeof(ScFighterVertex);
                BufInfo_Add(buf, vptr, sizeof(ScFighterVertex), 4, 0x3210);
            }
            C3D_DrawElements(GPU_TRIANGLES, (int)part->index_count, C3D_UNSIGNED_SHORT, f->ibo + part->index_offset);
            tris += part->index_count / 3u;
        }
        C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_outline_scale, 0.0f, 0.0f, 0.0f, 0.0f);
    }

    /* Pass 2: Translucent/cutout accessories (scouters, visors, glasses, halos) with depth-write OFF. */
    if (has_alpha_parts) {
        if (did_outline) {
            apply_fighter_color_env(tint_rgb, tint_a, has_kaioken, kaioken_fade, add_r, add_g, add_b);
        }
        C3D_CullFace(GPU_CULL_NONE);
        C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
        C3D_AlphaTest(true, GPU_GREATER, 8);
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                       GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                       GPU_ONE, GPU_ZERO);

        last_bi = 0xFFFFFFFFu;
        for (uint32_t i = 0; i < f->part_count; ++i) {
            const ScFighterPart *part = &f->parts[i];
            if (part->index_count < 3u || !sc_tex_pack_is_alpha(&f->tex_pack, part->tex_index)) {
                continue;
            }
            uint32_t bi = (part->bone_index < f->bone_count) ? part->bone_index : 0u;
            const ScFighterBone *b = &f->bones[bi];
            int32_t node_id = (int32_t)b->node_id;
            uint16_t expected_v = (node_id == 0x30) ? want_mouth_v : 0u;
            if (part->flags != expected_v) {
                continue;
            }

            const C3D_Mtx *mtx_a_ptr;
            const C3D_Mtx *mtx_b_ptr;
            C3D_Mtx tmp_a, tmp_b;
            if (bi < SC_MAX_BONES) {
                if (s_bone_state[bi] != 2u) {
                    continue;
                }
                mtx_a_ptr = &s_bone_a[bi];
                mtx_b_ptr = &s_bone_b[bi];
            } else {
                if (!BtlObj_IsNodeShown(obj, node_id)) {
                    continue;
                }
                const uint8_t *node = BtlObj_GetNode(obj, node_id);
                if (node == NULL || node[0x0C] == 0u) {
                    continue;
                }
                sc_ps2_mtx_to_c3d((const float *)(node + 0x10), &tmp_a);
                if (b->parent_id >= 0) {
                    sc_ps2_mtx_to_c3d((const float *)(node + 0x50), &tmp_b);
                } else {
                    tmp_b = tmp_a;
                }
                mtx_a_ptr = &tmp_a;
                mtx_b_ptr = &tmp_b;
            }

            C3D_Tex *tex = sc_tex_pack_find(&f->tex_pack, part->tex_index);
            if (tex != NULL && tex != bound_tex) {
                C3D_TexBind(0, tex);
                bound_tex = tex;
            }

            if (bi >= SC_MAX_BONES || bi != last_bi) {
                const float *ob = (b->parent_id >= 0) ? b->ofs_b : b->ofs_a;
                C3D_FVUnifMtx3x4(GPU_VERTEX_SHADER, g_sh_fighter.u_mtx_a, mtx_a_ptr);
                C3D_FVUnifMtx3x4(GPU_VERTEX_SHADER, g_sh_fighter.u_mtx_b, mtx_b_ptr);
                C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_ofs_a, b->ofs_a[0], b->ofs_a[1], b->ofs_a[2], 1.0f);
                C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_ofs_b, ob[0], ob[1], ob[2], 1.0f);
                last_bi = (bi < SC_MAX_BONES) ? bi : 0xFFFFFFFFu;
            }

            if (!f->ibo_baked) {
                C3D_BufInfo *buf = C3D_GetBufInfo();
                BufInfo_Init(buf);
                const uint8_t *vptr = (const uint8_t *)f->vbo + (size_t)part->vertex_base * sizeof(ScFighterVertex);
                BufInfo_Add(buf, vptr, sizeof(ScFighterVertex), 4, 0x3210);
            }
            C3D_DrawElements(GPU_TRIANGLES, (int)part->index_count, C3D_UNSIGNED_SHORT, f->ibo + part->index_offset);
            tris += part->index_count / 3u;
        }
    }

    finish_fighter_draw_state();
    return tris;
}

static uint8_t clamp_u8_shadow(float v) {
    if (v <= 0.0f) return 0u;
    if (v >= 255.0f) return 255u;
    return (uint8_t)(v + 0.5f);
}

/* Batched terrain-conforming soft ground shadows from BT3 ObjShadow_Update / StgShadow_Collect triangles. */
u32 sc_renderer_draw_ground_shadows(const int32_t *obj_ids, int obj_count, const C3D_Mtx *mvp_world) {
    if (!g_shadow_tex_ok || obj_ids == NULL || obj_count <= 0 || mvp_world == NULL) {
        return 0u;
    }
    ScStageVertex *vbo = g_shadow_vbo[g_shadow_vbo_idx & 1u];
    if (vbo == NULL) {
        return 0u;
    }

    float lcol[4] = { 10.0f, 10.0f, 40.0f, 64.0f };
    if (gBtlObjWork != NULL) {
        BtlObjLight_GetColor(lcol);
    }
    uint8_t cr = clamp_u8_shadow(lcol[0] * 1.5f);
    uint8_t cg = clamp_u8_shadow(lcol[1] * 1.5f);
    uint8_t cb = clamp_u8_shadow(lcol[2] * 1.5f);
    float base_a = lcol[3] * (255.0f / 128.0f);
    if (base_a < 96.0f) base_a = 96.0f;
    if (base_a > 185.0f) base_a = 185.0f;

    uint32_t vcount = 0u;
    for (int k = 0; k < obj_count && vcount + 3u <= SC_SHADOW_MAX_VERTS; ++k) {
        void *obj = (obj_ids[k] >= 0) ? BtlObj_Get(obj_ids[k]) : NULL;
        if (obj == NULL) {
            continue;
        }
        const uint8_t *obj_bytes = (const uint8_t *)obj;
        int32_t obj_unk04 = *(const int32_t *)(obj_bytes + 0x0004);
        int32_t obj_active = *(const int32_t *)(obj_bytes + 0x0008);
        uint32_t flags = *(const uint32_t *)(obj_bytes + 0x0A40);
        if (obj_unk04 == 0 || obj_active == 0 || (flags & 0x2u) == 0u) {
            continue;
        }
        int has_ground = (flags & 0x10000000u) != 0u;
        int has_flat = (flags & 0x20000000u) != 0u;
        if (!has_ground && !has_flat) {
            continue;
        }

        const float *box = (const float *)(obj_bytes + 0x0AF4);
        const float *pos = (const float *)(obj_bytes + 0x0970);
        float cx = 0.5f * (box[0] + box[3]);
        float cz = 0.5f * (box[2] + box[5]);
        if (box[3] <= box[0] && box[5] <= box[2]) {
            cx = pos[0];
            cz = pos[2];
        }

        float body_scale = *(const float *)(obj_bytes + 0x0FF4);
        float R;
        if (body_scale <= 23.0f) {
            R = 7.0f;
        } else if (body_scale <= 50.0f) {
            R = 9.5f;
        } else if (body_scale <= 70.0f) {
            R = 19.0f;
        } else {
            R = 32.0f;
        }
        float inv_2r = 0.5f / R;

        const uint8_t *sh = *(const uint8_t *const *)(obj_bytes + 0x1668);
        if (has_ground && sh != NULL) {
            uint32_t tri_cnt = *(const uint32_t *)(sh + 0x2010);
            float sh_alpha = *(const float *)(sh + 0x2018);
            if (tri_cnt == 0u || sh_alpha <= 0.01f) {
                continue;
            }
            if (tri_cnt > 128u) tri_cnt = 128u;
            if (sh_alpha > 1.0f) sh_alpha = 1.0f;
            uint8_t ca = (uint8_t)(base_a * sh_alpha + 0.5f);
            float min_cx = cx - R, max_cx = cx + R;
            float min_cz = cz - R, max_cz = cz + R;

            for (uint32_t ti = 0u; ti < tri_cnt; ++ti) {
                const float *t = (const float *)(sh + 0x0010 + (size_t)ti * 0x40u);
                const float *v0 = t + 0;
                const float *v1 = t + 4;
                const float *v2 = t + 8;
                const float *n  = t + 12;

                float tx_min = v0[0] < v1[0] ? v0[0] : v1[0];
                if (v2[0] < tx_min) tx_min = v2[0];
                float tx_max = v0[0] > v1[0] ? v0[0] : v1[0];
                if (v2[0] > tx_max) tx_max = v2[0];
                if (tx_max < min_cx || tx_min > max_cx) {
                    continue;
                }
                float tz_min = v0[2] < v1[2] ? v0[2] : v1[2];
                if (v2[2] < tz_min) tz_min = v2[2];
                float tz_max = v0[2] > v1[2] ? v0[2] : v1[2];
                if (v2[2] > tz_max) tz_max = v2[2];
                if (tz_max < min_cz || tz_min > max_cz) {
                    continue;
                }
                if (vcount + 3u > SC_SHADOW_MAX_VERTS) {
                    break;
                }
                const float *vs[3] = { v0, v1, v2 };
                for (int vi = 0; vi < 3; ++vi) {
                    const float *v = vs[vi];
                    float px = v[0] + n[0] * 0.18f;
                    float py = v[1] + n[1] * 0.18f;
                    float pz = v[2] + n[2] * 0.18f;
                    float u = 0.5f + (v[0] - cx) * inv_2r;
                    float tv = 0.5f + (v[2] - cz) * inv_2r;
                    vbo[vcount++] = (ScStageVertex){ px, -py, -pz, u, tv, cr, cg, cb, ca };
                }
            }
        } else if (has_flat && vcount + 6u <= SC_SHADOW_MAX_VERTS) {
            float h = -pos[1];
            float sh_alpha = 1.0f;
            if (h >= 50.0f) {
                continue;
            } else if (h > 20.0f) {
                sh_alpha = 1.0f - (h - 20.0f) / 30.0f;
            }
            uint8_t ca = (uint8_t)(base_a * sh_alpha + 0.5f);
            float x0 = cx - R, x1 = cx + R;
            float z0 = -(cz + R), z1 = -(cz - R);
            float y = 0.18f;
            vbo[vcount++] = (ScStageVertex){ x0, y, z0, 0.0f, 0.0f, cr, cg, cb, ca };
            vbo[vcount++] = (ScStageVertex){ x1, y, z0, 1.0f, 0.0f, cr, cg, cb, ca };
            vbo[vcount++] = (ScStageVertex){ x0, y, z1, 0.0f, 1.0f, cr, cg, cb, ca };
            vbo[vcount++] = (ScStageVertex){ x1, y, z0, 1.0f, 0.0f, cr, cg, cb, ca };
            vbo[vcount++] = (ScStageVertex){ x1, y, z1, 1.0f, 1.0f, cr, cg, cb, ca };
            vbo[vcount++] = (ScStageVertex){ x0, y, z1, 0.0f, 1.0f, cr, cg, cb, ca };
        }
    }

    if (vcount == 0u) {
        return 0u;
    }

    g_shadow_vbo_idx ^= 1u;
    GSPGPU_FlushDataCache(vbo, vcount * sizeof(ScStageVertex));

    C3D_BindProgram(&g_sh_stage.prog);
    C3D_SetAttrInfo(&g_attr_stage);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_sh_stage.u_mvp, mvp_world);
    C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
    C3D_AlphaTest(true, GPU_GREATER, 4);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                   GPU_ZERO, GPU_ONE);
    C3D_CullFace(GPU_CULL_NONE);

    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
    C3D_TexBind(0, &g_shadow_tex);

    C3D_BufInfo *buf = C3D_GetBufInfo();
    BufInfo_Init(buf);
    BufInfo_Add(buf, vbo, sizeof(ScStageVertex), 3, 0x210);
    C3D_DrawArrays(GPU_TRIANGLES, 0, (int)vcount);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
    return vcount / 3u;
}

/* ---- Native BT3 HUD & fallback portraits ---- */

void sc_renderer_draw_hud_portraits(void) {
    if (g_portrait_vbo == NULL) {
        return;
    }
    int any = 0;
    for (int s = 0; s < 2; ++s) {
        if (sc_assets_find_portrait_tex(s, 0) != NULL) {
            any = 1;
        }
    }
    if (!any) {
        return;
    }

    const float rects[2][4] = {
        {   6.0f, 6.0f,  52.0f, 34.0f },
        { 348.0f, 6.0f, 394.0f, 34.0f },
    };
    const float u0 = 0.0f, u1 = 1.0f;
    const float v_top = 0.0f, v_bot = 0.72f;

    for (int s = 0; s < 2; ++s) {
        ScStageVertex *v = &g_portrait_vbo[s * 6];
        float x0 = rects[s][0], y0 = rects[s][1], x1 = rects[s][2], y1 = rects[s][3];
        v[0] = (ScStageVertex){ x0, y0, 0.0f, u0, v_top, 255u, 255u, 255u, 255u };
        v[1] = (ScStageVertex){ x0, y1, 0.0f, u0, v_bot, 255u, 255u, 255u, 255u };
        v[2] = (ScStageVertex){ x1, y0, 0.0f, u1, v_top, 255u, 255u, 255u, 255u };
        v[3] = (ScStageVertex){ x1, y0, 0.0f, u1, v_top, 255u, 255u, 255u, 255u };
        v[4] = (ScStageVertex){ x0, y1, 0.0f, u0, v_bot, 255u, 255u, 255u, 255u };
        v[5] = (ScStageVertex){ x1, y1, 0.0f, u1, v_bot, 255u, 255u, 255u, 255u };
    }
    GSPGPU_FlushDataCache(g_portrait_vbo, 12u * sizeof(ScStageVertex));

    C3D_BindProgram(&g_sh_stage.prog);
    C3D_SetAttrInfo(&g_attr_stage);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_sh_stage.u_mvp, &g_hud_ortho_mtx);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
    C3D_CullFace(GPU_CULL_NONE);

    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, 0, 0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);

    C3D_BufInfo *buf = C3D_GetBufInfo();
    BufInfo_Init(buf);
    BufInfo_Add(buf, g_portrait_vbo, sizeof(ScStageVertex), 3, 0x210);

    for (int s = 0; s < 2; ++s) {
        C3D_Tex *tex = sc_assets_find_portrait_tex(s, 0);
        if (tex != NULL) {
            C3D_TexBind(0, tex);
            C3D_DrawArrays(GPU_TRIANGLES, s * 6, 6);
        }
    }
}

static uint8_t ps2_hud_chan(uint32_t c) {
    uint32_t v = c * 2u;
    return (uint8_t)(v > 255u ? 255u : v);
}

static void live_hud_quad_hook(const void *res, int32_t tex_idx, int32_t tex_w, int32_t tex_h,
                               int32_t additive, const float v[4][4], const int32_t uv[4][2],
                               uint32_t col_l, uint32_t col_r) {
    if (g_bt3_hud_vbo == NULL || gHud == NULL || g_bt3_hud_vcount + 6u > BT3_HUD_MAX_VERTS) {
        return;
    }

    /* HudSprite_DrawAlphaClear (tex_idx == -2): clear stencil in the sprite rect without writing color. */
    if (tex_idx == -2) {
        uint8_t mode_u8 = (uint8_t)BT3_HUD_MODE_STENCIL_CLEAR;
        if (g_bt3_hud_nbatches == 0u ||
            g_bt3_hud_batches[g_bt3_hud_nbatches - 1u].mode != mode_u8) {
            if (g_bt3_hud_nbatches >= BT3_HUD_MAX_BATCHES) {
                return;
            }
            ScBt3HudBatch *b = &g_bt3_hud_batches[g_bt3_hud_nbatches++];
            b->tex = NULL;
            b->start = (uint16_t)g_bt3_hud_vcount;
            b->count = 0u;
            b->mode = mode_u8;
            b->is_tex = 0u;
        }
        ScStageVertex q0 = { v[0][0], v[0][1], 0.0f, 0.0f, 0.0f, 255u, 255u, 255u, 255u };
        ScStageVertex q1 = { v[1][0], v[1][1], 0.0f, 0.0f, 0.0f, 255u, 255u, 255u, 255u };
        ScStageVertex q2 = { v[2][0], v[2][1], 0.0f, 0.0f, 0.0f, 255u, 255u, 255u, 255u };
        ScStageVertex q3 = { v[3][0], v[3][1], 0.0f, 0.0f, 0.0f, 255u, 255u, 255u, 255u };
        ScStageVertex *dst = &g_bt3_hud_vbo[g_bt3_hud_vcount];
        dst[0] = q0; dst[1] = q2; dst[2] = q1;
        dst[3] = q1; dst[4] = q2; dst[5] = q3;
        g_bt3_hud_vcount += 6u;
        g_bt3_hud_batches[g_bt3_hud_nbatches - 1u].count += 6u;
        return;
    }

    if (tex_idx < 0 || tex_w <= 0 || tex_h <= 0) {
        return;
    }

    C3D_Tex *tex = NULL;
    const void *const *hud_res_ptrs = (const void *const *)((const uint8_t *)gHud + 0x1Cu);
    if (res == hud_res_ptrs[0]) {
        tex = sc_tex_pack_find(&g_hud_res[0], (uint16_t)tex_idx);
    } else if (res == hud_res_ptrs[1]) {
        tex = sc_tex_pack_find(&g_hud_res[1], (uint16_t)tex_idx);
    } else if (res == hud_res_ptrs[2]) {
        tex = sc_tex_pack_find(&g_hud_res[2], (uint16_t)tex_idx);
    } else if (res == hud_res_ptrs[3]) {
        tex = sc_tex_pack_find(&g_hud_res[3], (uint16_t)tex_idx);
    } else if (res == FontIcon_GetRes()) {
        tex = sc_tex_pack_find(&g_hud_icons, (uint16_t)tex_idx);
    } else if (res == hud_res_ptrs[4]) {
        /* 5th HUD sheet (0x0006 sub[2], HudCaption): Attract Demo top-right DBZ BT3 logo (tex 0, 256x128)
         * and pulsing bottom "Press START button" (tex 1, 512x32), decoded live from PS2 RAM. */
        const uint8_t *rf = (const uint8_t *)res;
        int32_t tex_count = 0;
        const uint8_t *ent_base = NULL;
        memcpy(&tex_count, rf + 0x00u, sizeof(tex_count));
        memcpy(&ent_base, rf + 0x10u, sizeof(ent_base));
        if (ent_base != NULL && tex_idx >= 0 && tex_idx < tex_count) {
            const void *entry = ent_base + (size_t)tex_idx * 0x40u;
            tex = sc_menu_gfx_get_vfx_tex_ex(entry, entry, 512u, 0);
            if (tex != NULL) {
                C3D_TexSetWrap(tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
            }
        }
    } else {
        int32_t main_side = Sc_HudMatchMainFaceRes(res);
        int32_t team_side = Sc_HudMatchTeamFaceRes(res);
        if (main_side >= 0 && team_side < 0) {
            tex = sc_assets_find_portrait_tex(main_side, 0);
        } else if (team_side >= 0 && main_side < 0) {
            tex = sc_assets_find_portrait_tex(team_side, 1);
        } else {
            int side = (main_side >= 0) ? main_side : ((v[0][0] + v[1][0]) >= 512.0f ? 1 : 0);
            int is_sub = (v[0][1] + v[2][1]) >= 140.0f;
            tex = sc_assets_find_portrait_tex(side, is_sub);
        }
    }
    if (tex == NULL) {
        return;
    }

    int32_t mask_mode = sc_bt3_get_hud_mask_mode();
    uint8_t mode_u8;
    if (mask_mode == 1) {
        mode_u8 = additive ? (uint8_t)BT3_HUD_MODE_STENCIL_SET_NZ : (uint8_t)BT3_HUD_MODE_MASK_ZERO;
    } else if (mask_mode == 2) {
        mode_u8 = additive ? (uint8_t)BT3_HUD_MODE_MASK_ONE_ADD : (uint8_t)BT3_HUD_MODE_STENCIL_SET_HI;
    } else {
        mode_u8 = additive ? (uint8_t)BT3_HUD_MODE_ADD : (uint8_t)BT3_HUD_MODE_ALPHA;
    }

    if (g_bt3_hud_nbatches == 0u ||
        g_bt3_hud_batches[g_bt3_hud_nbatches - 1u].tex != tex ||
        g_bt3_hud_batches[g_bt3_hud_nbatches - 1u].mode != mode_u8) {
        if (g_bt3_hud_nbatches >= BT3_HUD_MAX_BATCHES) {
            return;
        }
        ScBt3HudBatch *b = &g_bt3_hud_batches[g_bt3_hud_nbatches++];
        b->tex = tex;
        b->start = (uint16_t)g_bt3_hud_vcount;
        b->count = 0u;
        b->mode = mode_u8;
        b->is_tex = 1u;
    }

    float inv_w = 1.0f / (float)tex_w;
    float inv_h = 1.0f / (float)tex_h;

    uint8_t lr = ps2_hud_chan((col_l >> 24) & 0xFFu);
    uint8_t lg = ps2_hud_chan((col_l >> 16) & 0xFFu);
    uint8_t lb = ps2_hud_chan((col_l >>  8) & 0xFFu);
    uint8_t la = ps2_hud_chan(col_l & 0xFFu);

    uint8_t rr = ps2_hud_chan((col_r >> 24) & 0xFFu);
    uint8_t rg = ps2_hud_chan((col_r >> 16) & 0xFFu);
    uint8_t rb = ps2_hud_chan((col_r >>  8) & 0xFFu);
    uint8_t ra = ps2_hud_chan(col_r & 0xFFu);

    float u0_f = (float)uv[0][0] * inv_w, v0_f = (float)uv[0][1] * inv_h;
    float u1_f = (float)uv[1][0] * inv_w, v1_f = (float)uv[1][1] * inv_h;
    float u2_f = (float)uv[2][0] * inv_w, v2_f = (float)uv[2][1] * inv_h;
    float u3_f = (float)uv[3][0] * inv_w, v3_f = (float)uv[3][1] * inv_h;

    ScStageVertex q0 = { v[0][0], v[0][1], 0.0f, u0_f, v0_f, lr, lg, lb, la };
    ScStageVertex q1 = { v[1][0], v[1][1], 0.0f, u1_f, v1_f, rr, rg, rb, ra };
    ScStageVertex q2 = { v[2][0], v[2][1], 0.0f, u2_f, v2_f, lr, lg, lb, la };
    ScStageVertex q3 = { v[3][0], v[3][1], 0.0f, u3_f, v3_f, rr, rg, rb, ra };

    ScStageVertex *dst = &g_bt3_hud_vbo[g_bt3_hud_vcount];
    dst[0] = q0; dst[1] = q2; dst[2] = q1;
    dst[3] = q1; dst[4] = q2; dst[5] = q3;
    g_bt3_hud_vcount += 6u;
    g_bt3_hud_batches[g_bt3_hud_nbatches - 1u].count += 6u;
}

void sc_renderer_draw_bt3_native_hud(void) {
    if (!g_bt3_hud_ready || gHud == NULL || g_bt3_hud_vbo == NULL) {
        return;
    }

    g_bt3_hud_vcount = 0u;
    g_bt3_hud_nbatches = 0u;

    Dma_ResetBuffers();
    sc_bt3_set_hud_quad_hook(live_hud_quad_hook);
    Hud_Draw();
    sc_bt3_set_hud_quad_hook(NULL);

    if (g_bt3_hud_vcount == 0u || g_bt3_hud_nbatches == 0u) {
        return;
    }

    GSPGPU_FlushDataCache(g_bt3_hud_vbo, g_bt3_hud_vcount * sizeof(ScStageVertex));

    C3D_BindProgram(&g_sh_stage.prog);
    C3D_SetAttrInfo(&g_attr_stage);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_sh_stage.u_mvp, &g_bt3_hud_ortho);
    C3D_CullFace(GPU_CULL_NONE);

    C3D_BufInfo *buf = C3D_GetBufInfo();
    BufInfo_Init(buf);
    BufInfo_Add(buf, g_bt3_hud_vbo, sizeof(ScStageVertex), 3, 0x210);

    int last_mode = -1;
    int last_tex_env = -1;
    C3D_Tex *bound_tex = NULL;

    for (uint32_t i = 0u; i < g_bt3_hud_nbatches; ++i) {
        const ScBt3HudBatch *b = &g_bt3_hud_batches[i];
        int need_tex = (b->is_tex != 0u);
        if (need_tex != last_tex_env) {
            C3D_TexEnv *env = C3D_GetTexEnv(0);
            C3D_TexEnvInit(env);
            if (need_tex) {
                C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
                C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
            } else {
                C3D_TexEnvSrc(env, C3D_Both, GPU_PRIMARY_COLOR, 0, 0);
                C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
            }
            last_tex_env = need_tex;
        }

        if ((int)b->mode != last_mode) {
            switch ((ScBt3HudMode)b->mode) {
            case BT3_HUD_MODE_ALPHA:
                C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
                C3D_AlphaTest(false, GPU_ALWAYS, 0);
                C3D_StencilTest(false, GPU_ALWAYS, 0, 0xFF, 0x00);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
                break;
            case BT3_HUD_MODE_ADD:
                C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
                C3D_AlphaTest(false, GPU_ALWAYS, 0);
                C3D_StencilTest(false, GPU_ALWAYS, 0, 0xFF, 0x00);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                               GPU_SRC_ALPHA, GPU_ONE,
                               GPU_SRC_ALPHA, GPU_ONE);
                break;
            case BT3_HUD_MODE_STENCIL_CLEAR:
                C3D_DepthTest(false, GPU_ALWAYS, 0);
                C3D_AlphaTest(false, GPU_ALWAYS, 0);
                C3D_StencilTest(true, GPU_ALWAYS, 0, 0xFF, 0xFF);
                C3D_StencilOp(GPU_STENCIL_REPLACE, GPU_STENCIL_REPLACE, GPU_STENCIL_REPLACE);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
                break;
            case BT3_HUD_MODE_STENCIL_SET_NZ:
                C3D_DepthTest(false, GPU_ALWAYS, 0);
                C3D_AlphaTest(true, GPU_GREATER, 0);
                C3D_StencilTest(true, GPU_ALWAYS, 1, 0xFF, 0xFF);
                C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_REPLACE);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
                break;
            case BT3_HUD_MODE_STENCIL_SET_HI:
                C3D_DepthTest(false, GPU_ALWAYS, 0);
                C3D_AlphaTest(true, GPU_GEQUAL, 127);
                C3D_StencilTest(true, GPU_ALWAYS, 1, 0xFF, 0xFF);
                C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_REPLACE);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
                break;
            case BT3_HUD_MODE_MASK_ZERO:
                C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
                C3D_AlphaTest(false, GPU_ALWAYS, 0);
                C3D_StencilTest(true, GPU_EQUAL, 0, 0xFF, 0x00);
                C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_KEEP);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
                break;
            case BT3_HUD_MODE_MASK_ONE_ADD:
                C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
                C3D_AlphaTest(false, GPU_ALWAYS, 0);
                C3D_StencilTest(true, GPU_EQUAL, 1, 0xFF, 0x00);
                C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_KEEP);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                               GPU_SRC_ALPHA, GPU_ONE,
                               GPU_SRC_ALPHA, GPU_ONE);
                break;
            }
            last_mode = (int)b->mode;
        }

        if (need_tex && b->tex != bound_tex) {
            C3D_TexBind(0, b->tex);
            bound_tex = b->tex;
        }
        C3D_DrawArrays(GPU_TRIANGLES, (int)b->start, (int)b->count);
    }

    C3D_StencilTest(false, GPU_ALWAYS, 0, 0xFF, 0x00);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
}

/* ---- Frame capture (only active when capture_frames.flag exists on SDMC) ---- */

void sc_renderer_capture_top_ppm(u32 frame_idx) {
    if (!g_sc_app.cap_enabled || g_sc_app.cap_buf == NULL || g_sc_app.top_target == NULL) {
        return;
    }
    C3D_SyncDisplayTransfer(
        (u32 *)g_sc_app.top_target->frameBuf.colorBuf, GX_BUFFER_DIM(240, 400),
        (u32 *)g_sc_app.cap_buf, GX_BUFFER_DIM(240, 400),
        SC_DISPLAY_TRANSFER_FLAGS);
    GSPGPU_InvalidateDataCache(g_sc_app.cap_buf, 400u * 240u * 3u);

    char path[128];
    snprintf(path, sizeof(path), SC_BASE_SD_DIR "/cap_%04lu.ppm", (unsigned long)frame_idx);
    FILE *fp = fopen(path, "wb");
    if (fp == NULL) {
        return;
    }
    setvbuf(fp, NULL, _IOFBF, 64u << 10);
    fprintf(fp, "P6\n400 240\n255\n");

    uint8_t row_rgb[400 * 3];
    for (int y = 0; y < 240; ++y) {
        int src_col = 239 - y;
        for (int x = 0; x < 400; ++x) {
            const uint8_t *px = g_sc_app.cap_buf + (size_t)(x * 240 + src_col) * 3u;
            row_rgb[x * 3 + 0] = px[2];
            row_rgb[x * 3 + 1] = px[1];
            row_rgb[x * 3 + 2] = px[0];
        }
        fwrite(row_rgb, 1u, sizeof(row_rgb), fp);
    }
    fclose(fp);
}

void sc_renderer_capture_bottom_ppm(u32 frame_idx) {
    if (!g_sc_app.cap_enabled) {
        return;
    }
    uint8_t *fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    if (fb == NULL) {
        return;
    }
    GSPGPU_FramebufferFormat fmt = gfxGetScreenFormat(GFX_BOTTOM);
    char path[128];
    snprintf(path, sizeof(path), SC_BASE_SD_DIR "/cap_bot_%04lu.ppm", (unsigned long)frame_idx);
    FILE *fp = fopen(path, "wb");
    if (fp == NULL) {
        return;
    }
    setvbuf(fp, NULL, _IOFBF, 64u << 10);
    fprintf(fp, "P6\n320 240\n255\n");

    uint8_t row_rgb[320 * 3];
    for (int y = 0; y < 240; ++y) {
        int src_col = 239 - y;
        for (int x = 0; x < 320; ++x) {
            uint32_t idx = (uint32_t)(x * 240 + src_col);
            if (fmt == GSP_RGB565_OES) {
                uint16_t p = ((const uint16_t *)fb)[idx];
                row_rgb[x * 3 + 0] = (uint8_t)(((p >> 11) & 0x1Fu) * 255u / 31u);
                row_rgb[x * 3 + 1] = (uint8_t)(((p >> 5) & 0x3Fu) * 255u / 63u);
                row_rgb[x * 3 + 2] = (uint8_t)((p & 0x1Fu) * 255u / 31u);
            } else {
                const uint8_t *px = fb + (size_t)idx * 3u;
                row_rgb[x * 3 + 0] = px[2];
                row_rgb[x * 3 + 1] = px[1];
                row_rgb[x * 3 + 2] = px[0];
            }
        }
        fwrite(row_rgb, 1u, sizeof(row_rgb), fp);
    }
    fclose(fp);
}
