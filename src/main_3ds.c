#include <3ds.h>
#include <citro3d.h>
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bt3_platform.h"
#include "fighter_skin2_shbin.h"
#include "pica_assets.h"
#include "sc_data_manifest.h"
#include "sc_formats.h"
#include "sc_vfx.h"
#include "stage_shbin.h"

/* BT3 combat stacks exceed 32 KiB; keep linear heap at 16 MiB so malloc() gets 40+ MiB on Old 3DS. */
u32 __stacksize__ = 128u * 1024u;
u32 __ctru_linear_heap_size = 16u * 1024u * 1024u;

// ---- Constants ----

#define CLEAR_COLOR      0x3C78C8FFu
#define C3D_CMDBUF_BYTES (0x100000u)
#define MAX_BONES        128u
#define BASE_SD_DIR      "sdmc:/3ds/SparkingComet"
#define SIM_SD_DIR       "sdmc:/3ds/SparkingComet/sim"
#define CAP_FLAG_PATH    "sdmc:/3ds/SparkingComet/capture_frames.flag"

#define DISPLAY_TRANSFER_FLAGS \
    (GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) | \
     GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) | \
     GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO))

// ---- BT3 core external APIs (kept opaque to preserve strict C11 in 3DS frontend) ----

extern void Heap_Init(void);
extern void Gfx_Init(void);
extern void Snd_Init(void);
extern void File_Init(void);
extern void Common_Init(void);
extern void Common_LoadBoot(void);
extern void Common_Reload(void);
extern void Progress_Init(void);
extern void Save_Init(void);
extern void Job_Init(void);
extern void Vu0_Init(void);
extern void Rand_SeedFloat(float seed);
extern void Rand_Init(void);
extern void Dma_InitBuffers(void);
extern void Dbg_Init(void);
extern void Pad_Init(void);
extern void Font_Init(int32_t unused);
extern void FontIcon_Init(void);
extern void Fade_Init(void);
extern void PadWatch_Init(void);

extern void Battle_ClearWork(void);
extern void BattleSetup_SetRule(int32_t screen_mode, int32_t mode, int32_t bgm, int32_t time_limit,
                                int32_t announcer, int32_t stage, int32_t unk10);
extern void BattleSetup_SetSide(int32_t side_no, int32_t control, int32_t pad, int32_t member_count,
                                int32_t unk1fc, int32_t unk200, int32_t lead, void *bits);
extern int32_t CpuLevel_FromSetting(uint32_t setting);
extern void BattleSetup_SetMember(int32_t side_no, int32_t idx, int32_t chara, int32_t costume,
                                  int32_t variant, int32_t cpu_level, float health, void *items);
extern void BattleSetup_Finish(void);
extern int32_t Battle_Main(void);

typedef struct ScBtlSeqView {
    int32_t state;
} ScBtlSeqView;

extern ScBtlSeqView *gBtlSeq;
extern void *gBtlCamView;
extern int32_t BattleSide_GetObjId(int32_t side);
extern int32_t BtlCharApi_GetHp(int32_t obj_id);
extern int32_t BtlCharApi_GetKi(int32_t obj_id);
extern void BtlCharApi_GetPos(int32_t obj_id, float *out);
extern void *BtlObj_Get(int32_t obj_id);
extern const uint8_t *BtlObj_GetNode(void *obj, int32_t node);
extern int32_t BtlObj_IsNodeShown(void *obj, int32_t node);

// ---- Shader handles & assets ----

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
} ScShaderPair;

static ScShaderPair g_sh_stage;
static ScShaderPair g_sh_fighter;

static ScStageAsset g_stage;
static ScFighterAsset g_fighters[2];
static int g_assets_ok = 0;
static int32_t g_stage_id = 0;

static C3D_RenderTarget *g_top = NULL;
static C3D_Mtx g_proj_sky;
static C3D_Mtx g_proj_world;
static C3D_AttrInfo g_attr_stage;
static C3D_AttrInfo g_attr_fighter;

static uint8_t *g_cap_buf = NULL;
static int g_cap_enabled = 0;
static u32 g_live_frames = 0u;
static u32 g_live_fight_frames = 0u;
static u64 g_live_prev_tick = 0u;
static u64 g_live_hook_exit_tick = 0u;
static float g_live_sim_ms = 0.0f;
static u32 g_live_last_tris = 0u;
static float g_live_fps = 0.0f;
static float g_live_ms = 0.0f;
static jmp_buf g_live_missing_jmp;
static int32_t g_live_missing_pt = -1;
static int32_t g_live_missing_id = -1;

// ---- Shader init / cleanup ----

static int init_shaders(void) {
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

    AttrInfo_Init(&g_attr_stage);
    AttrInfo_AddLoader(&g_attr_stage, 0, GPU_FLOAT, 3);         // v0: position
    AttrInfo_AddLoader(&g_attr_stage, 1, GPU_FLOAT, 2);         // v1: uv
    AttrInfo_AddLoader(&g_attr_stage, 2, GPU_UNSIGNED_BYTE, 4); // v2: rgba

    AttrInfo_Init(&g_attr_fighter);
    AttrInfo_AddLoader(&g_attr_fighter, 0, GPU_FLOAT, 3);         // v0: position
    AttrInfo_AddLoader(&g_attr_fighter, 1, GPU_FLOAT, 2);         // v1: uv
    AttrInfo_AddLoader(&g_attr_fighter, 2, GPU_BYTE, 3);          // v2: normal
    AttrInfo_AddLoader(&g_attr_fighter, 3, GPU_UNSIGNED_BYTE, 1); // v3: weight_a
    return 1;
}

static void free_shaders(void) {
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

// ---- Coordinate conversion: PS2 Y-down row-major -> PICA200 Y-up C3D_Mtx ----

static void ps2_mtx_to_c3d(const float ps2[16], C3D_Mtx *out) {
    static const float kSign[4] = { 1.0f, -1.0f, -1.0f, 1.0f };
    for (int row = 0; row < 4; ++row) {
        float c0 = ps2[0 * 4 + row] * kSign[0] * kSign[row];
        float c1 = ps2[1 * 4 + row] * kSign[1] * kSign[row];
        float c2 = ps2[2 * 4 + row] * kSign[2] * kSign[row];
        float c3 = ps2[3 * 4 + row] * kSign[3] * kSign[row];
        out->r[row] = FVec4_New(c0, c1, c2, c3);
    }
}

// ---- Hierarchical idle pose (fallback when sim assets are absent) ----

static void build_fighter_pose_idle(const ScFighterAsset *f, float anim_t, C3D_Mtx *out_world) {
    uint32_t count = f->bone_count < MAX_BONES ? f->bone_count : MAX_BONES;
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

// ---- Drawing passes ----

static u32 draw_stage_pass(const C3D_Mtx *mvp_sky, const C3D_Mtx *mvp_world, const C3D_Mtx *view_world) {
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

    for (uint32_t i = 0; i < g_stage.mesh_count; ++i) {
        const ScStageMesh *m = &g_stage.meshes[i];
        if (m->index_count < 3u) {
            continue;
        }
        if (view_world != NULL && m->layer != SC_LAYER_SKY && g_stage.bounds != NULL) {
            const ScStageBounds *b = &g_stage.bounds[i];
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

        C3D_Tex *tex = sc_tex_pack_find(&g_stage.tex_pack, m->tex_index);
        if (tex != NULL && tex != bound_tex) {
            C3D_TexBind(0, tex);
            bound_tex = tex;
        }

        C3D_BufInfo *buf = C3D_GetBufInfo();
        BufInfo_Init(buf);
        const uint8_t *vptr = (const uint8_t *)g_stage.vbo + (size_t)m->vertex_base * sizeof(ScStageVertex);
        BufInfo_Add(buf, vptr, sizeof(ScStageVertex), 3, 0x210);
        C3D_DrawElements(GPU_TRIANGLES, (int)m->index_count, C3D_UNSIGNED_SHORT, g_stage.ibo + m->index_offset);
        tris += m->index_count / 3u;
    }

    return tris;
}

static void setup_fighter_draw_state(const C3D_Mtx *mvp) {
    C3D_BindProgram(&g_sh_fighter.prog);
    C3D_SetAttrInfo(&g_attr_fighter);
    C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    C3D_CullFace(GPU_CULL_NONE);

    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);

    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_sh_fighter.u_mvp, mvp);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_light_dir, 0.35f, 0.72f, 0.60f, 0.0f);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_tint, 1.0f, 1.0f, 1.0f, 1.0f);
}

static u32 draw_fighter_idle(ScFighterAsset *f, const C3D_Mtx *mvp, float anim_t) {
    static C3D_Mtx bone_world[MAX_BONES];
    u32 tris = 0u;

    build_fighter_pose_idle(f, anim_t, bone_world);
    setup_fighter_draw_state(mvp);

    C3D_Tex *bound_tex = NULL;
    for (uint32_t i = 0; i < f->part_count; ++i) {
        const ScFighterPart *part = &f->parts[i];
        if (part->index_count < 3u) {
            continue;
        }
        uint32_t bi = part->bone_index < f->bone_count && part->bone_index < MAX_BONES ? part->bone_index : 0u;
        const ScFighterBone *b = &f->bones[bi];

        C3D_Tex *tex = sc_tex_pack_find(&f->tex_pack, part->tex_index);
        if (tex != NULL && tex != bound_tex) {
            C3D_TexBind(0, tex);
            bound_tex = tex;
        }

        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_sh_fighter.u_mtx_a, &bone_world[bi]);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_sh_fighter.u_mtx_b, &bone_world[bi]);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_ofs_a, b->ofs_a[0], b->ofs_a[1], b->ofs_a[2], 1.0f);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_ofs_b, b->ofs_a[0], b->ofs_a[1], b->ofs_a[2], 1.0f);

        C3D_BufInfo *buf = C3D_GetBufInfo();
        BufInfo_Init(buf);
        const uint8_t *vptr = (const uint8_t *)f->vbo + (size_t)part->vertex_base * sizeof(ScFighterVertex);
        BufInfo_Add(buf, vptr, sizeof(ScFighterVertex), 4, 0x3210);
        C3D_DrawElements(GPU_TRIANGLES, (int)part->index_count, C3D_UNSIGNED_SHORT, f->ibo + part->index_offset);
        tris += part->index_count / 3u;
    }

    return tris;
}

static u32 draw_fighter_live(ScFighterAsset *f, int32_t obj_id, const C3D_Mtx *mvp) {
    void *obj = (obj_id >= 0) ? BtlObj_Get(obj_id) : NULL;
    if (obj == NULL) {
        return 0u;
    }

    setup_fighter_draw_state(mvp);
    C3D_Tex *bound_tex = NULL;
    u32 tris = 0u;

    for (uint32_t i = 0; i < f->part_count; ++i) {
        const ScFighterPart *part = &f->parts[i];
        if (part->index_count < 3u) {
            continue;
        }
        uint32_t bi = (part->bone_index < f->bone_count) ? part->bone_index : 0u;
        const ScFighterBone *b = &f->bones[bi];
        int32_t node_id = (int32_t)b->node_id;

        if (!BtlObj_IsNodeShown(obj, node_id)) {
            continue;
        }
        const uint8_t *node = BtlObj_GetNode(obj, node_id);
        if (node == NULL || node[0x0C] == 0u) {
            continue;
        }

        C3D_Tex *tex = sc_tex_pack_find(&f->tex_pack, part->tex_index);
        if (tex != NULL && tex != bound_tex) {
            C3D_TexBind(0, tex);
            bound_tex = tex;
        }

        C3D_Mtx mtx_a;
        C3D_Mtx mtx_b;
        ps2_mtx_to_c3d((const float *)(node + 0x10), &mtx_a);
        if (b->parent_id >= 0) {
            ps2_mtx_to_c3d((const float *)(node + 0x50), &mtx_b);
            C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_ofs_b, b->ofs_b[0], b->ofs_b[1], b->ofs_b[2], 1.0f);
        } else {
            mtx_b = mtx_a;
            C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_ofs_b, b->ofs_a[0], b->ofs_a[1], b->ofs_a[2], 1.0f);
        }
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_sh_fighter.u_mtx_a, &mtx_a);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_sh_fighter.u_mtx_b, &mtx_b);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_ofs_a, b->ofs_a[0], b->ofs_a[1], b->ofs_a[2], 1.0f);

        C3D_BufInfo *buf = C3D_GetBufInfo();
        BufInfo_Init(buf);
        const uint8_t *vptr = (const uint8_t *)f->vbo + (size_t)part->vertex_base * sizeof(ScFighterVertex);
        BufInfo_Add(buf, vptr, sizeof(ScFighterVertex), 4, 0x3210);
        C3D_DrawElements(GPU_TRIANGLES, (int)part->index_count, C3D_UNSIGNED_SHORT, f->ibo + part->index_offset);
        tris += part->index_count / 3u;
    }

    return tris;
}

// ---- Frame capture (only active when capture_frames.flag exists on SDMC) ----

static void capture_top_ppm(u32 frame_idx) {
    if (!g_cap_enabled || g_cap_buf == NULL || g_top == NULL) {
        return;
    }
    C3D_SyncDisplayTransfer(
        (u32 *)g_top->frameBuf.colorBuf, GX_BUFFER_DIM(240, 400),
        (u32 *)g_cap_buf, GX_BUFFER_DIM(240, 400),
        DISPLAY_TRANSFER_FLAGS);
    GSPGPU_InvalidateDataCache(g_cap_buf, 400u * 240u * 3u);

    char path[128];
    snprintf(path, sizeof(path), BASE_SD_DIR "/cap_%04lu.ppm", (unsigned long)frame_idx);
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
            const uint8_t *px = g_cap_buf + (size_t)(x * 240 + src_col) * 3u;
            row_rgb[x * 3 + 0] = px[2];
            row_rgb[x * 3 + 1] = px[1];
            row_rgb[x * 3 + 2] = px[0];
        }
        fwrite(row_rgb, 1u, sizeof(row_rgb), fp);
    }
    fclose(fp);
}

// ---- Live BT3 pad + frame hooks ----

static int live_pad_hook(int32_t socket, uint8_t data[18]) {
    if (socket != 0) {
        return 0;
    }
    memset(data, 0, 18u);
    uint8_t lo = 0xFFu;
    uint8_t hi = 0xFFu;
    u32 held = hidKeysHeld();

    if (held & KEY_SELECT) lo &= (uint8_t)~0x01u;
    if (held & KEY_START)  lo &= (uint8_t)~0x08u; /* Pause / skip intro */
    if (held & KEY_DRIGHT) lo &= (uint8_t)~0x20u;
    if (held & KEY_DLEFT)  lo &= (uint8_t)~0x80u;

    /* Remapped temporary Old 3DS layout so Charge Ki, Ascend/Descend, and Supers work:
     * L -> PAD_L2 (Charge Ki / Blast 2 & Ultimate modifier)
     * R -> PAD_R1 (Ascend / fly up)
     * D-Pad Down -> PAD_R2 (Descend / fly down)
     * D-Pad Up   -> PAD_L1 (Z-Search / Blast 1 modifier)
     */
    if (held & KEY_L)     hi &= (uint8_t)~0x01u; /* PAD_L2 */
    if (held & KEY_DDOWN) hi &= (uint8_t)~0x02u; /* PAD_R2 */
    if (held & KEY_DUP)   hi &= (uint8_t)~0x04u; /* PAD_L1 */
    if (held & KEY_R)     hi &= (uint8_t)~0x08u; /* PAD_R1 */
    if (held & KEY_X)     hi &= (uint8_t)~0x10u; /* Triangle: Ki blast / Super */
    if (held & KEY_A)     hi &= (uint8_t)~0x20u; /* Circle: Guard / perception */
    if (held & KEY_B) {
        hi &= (uint8_t)~0x40u;                   /* Cross: Dash / step */
        if (gBtlSeq != NULL && gBtlSeq->state < 2) {
            lo &= (uint8_t)~0x08u;               /* Also forward PAD_START to skip intro */
        }
    }
    if (held & KEY_Y)     hi &= (uint8_t)~0x80u; /* Square: Melee */

    circlePosition cpad;
    hidCircleRead(&cpad);
    int lx = 128 + (cpad.dx * 127) / 156;
    int ly = 128 - (cpad.dy * 127) / 156;
    if (lx < 0) lx = 0; else if (lx > 255) lx = 255;
    if (ly < 0) ly = 0; else if (ly > 255) ly = 255;

    data[0] = lo;
    data[1] = hi;
    data[2] = 0x80u;
    data[3] = 0x80u;
    data[4] = (uint8_t)lx;
    data[5] = (uint8_t)ly;
    return 1;
}

static void live_missing_hook(int32_t ptid, int32_t flid, const char *rel) {
    (void)rel;
    g_live_missing_pt = ptid;
    g_live_missing_id = flid;
    longjmp(g_live_missing_jmp, 1);
}

static int32_t live_frame_hook(void) {
    u64 enter_tick = svcGetSystemTick();
    if (g_live_hook_exit_tick != 0u) {
        g_live_sim_ms = (float)(enter_tick - g_live_hook_exit_tick) / (float)CPU_TICKS_PER_MSEC;
    }
    if (!aptMainLoop()) {
        return 1 | 2;
    }
    hidScanInput();
    u32 held_now = hidKeysHeld();
    if ((held_now & (KEY_START | KEY_SELECT)) == (KEY_START | KEY_SELECT)) {
        return 1 | 2;
    }

    C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
    C3D_RenderTargetClear(g_top, C3D_CLEAR_ALL, CLEAR_COLOR, 0);
    C3D_FrameDrawOn(g_top);

    u32 tris = 0u;
    if (gBtlCamView != NULL) {
        const uint8_t *view_bytes = (const uint8_t *)gBtlCamView;
        const float *world2view = (const float *)(view_bytes + 0x040);
        float screen_dist = *(const float *)(view_bytes + 0x234);
        float aspect_y = *(const float *)(view_bytes + 0x23C);
        float fovy = 2.0f * atanf(224.0f / ((screen_dist > 1.0f ? screen_dist : 433.0f) *
                                            (aspect_y > 0.1f ? aspect_y : 1.166667f)));
        if (fovy < 0.45f) fovy = 0.45f;
        if (fovy > 1.40f) fovy = 1.40f;

        C3D_Mtx proj_sky;
        C3D_Mtx proj_world;
        Mtx_PerspTilt(&proj_sky, fovy, C3D_AspectRatioTop, 10.0f, 80000.0f, false);
        Mtx_PerspTilt(&proj_world, fovy, C3D_AspectRatioTop, 1.5f, 12000.0f, false);

        C3D_Mtx view_world;
        ps2_mtx_to_c3d(world2view, &view_world);
        C3D_Mtx view_sky = view_world;
        view_sky.r[0].w = 0.0f;
        view_sky.r[1].w = 0.0f;
        view_sky.r[2].w = 0.0f;

        C3D_Mtx mvp_sky;
        C3D_Mtx mvp_world;
        Mtx_Multiply(&mvp_sky, &proj_sky, &view_sky);
        Mtx_Multiply(&mvp_world, &proj_world, &view_world);

        tris += draw_stage_pass(&mvp_sky, &mvp_world, &view_world);
        tris += draw_fighter_live(&g_fighters[0], BattleSide_GetObjId(0), &mvp_world);
        tris += draw_fighter_live(&g_fighters[1], BattleSide_GetObjId(1), &mvp_world);

        C3D_BindProgram(&g_sh_stage.prog);
        C3D_SetAttrInfo(&g_attr_stage);
        C3D_TexEnv *env = C3D_GetTexEnv(0);
        C3D_TexEnvInit(env);
        C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
        C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
        tris += sc_vfx_draw(&mvp_world, &view_world, g_sh_stage.u_mvp);
    }
    g_live_last_tris = tris;

    C3D_FrameEnd(0);
    g_live_frames++;
    int32_t seq_now = (gBtlSeq != NULL) ? gBtlSeq->state : -1;
    if (seq_now == 3) {
        g_live_fight_frames++;
    }

    if (g_cap_enabled) {
        if (g_live_frames == 60u ||
            (seq_now == 2 && g_live_frames == 460u) ||
            (seq_now == 3 && (g_live_fight_frames == 15u || g_live_fight_frames == 90u || g_live_fight_frames == 180u))) {
            capture_top_ppm(g_live_frames);
        }
    }

    if ((g_live_frames % 15u) == 0u) {
        u64 now = svcGetSystemTick();
        float elapsed_ms = (float)(now - g_live_prev_tick) / (float)CPU_TICKS_PER_MSEC;
        g_live_ms = elapsed_ms / 15.0f;
        g_live_fps = g_live_ms > 0.01f ? 1000.0f / g_live_ms : 0.0f;
        g_live_prev_tick = now;

        int32_t id0 = BattleSide_GetObjId(0);
        int32_t id1 = BattleSide_GetObjId(1);
        int32_t hp0 = BtlCharApi_GetHp(id0);
        int32_t hp1 = BtlCharApi_GetHp(id1);
        int32_t ki0 = BtlCharApi_GetKi(id0);
        int32_t ki1 = BtlCharApi_GetKi(id1);
        int32_t seq = seq_now;

        printf("\x1b[7;1HFPS: %5.1f (%5.1f ms)  Tris: %5lu",
               g_live_fps, g_live_ms, (unsigned long)g_live_last_tris);
        printf("\x1b[8;1HSeq: %2d  Frm: %5lu", (int)seq, (unsigned long)g_live_frames);
        printf("\x1b[9;1HP1 HP: %6d  Ki: %6d", (int)hp0, (int)ki0);
        printf("\x1b[10;1HP2 HP: %6d  Ki: %6d", (int)hp1, (int)ki1);
        printf("\x1b[11;1HHeapPk: %5lu KiB  LinFr: %5lu KiB",
               (unsigned long)(sc_bt3_heap_peak() >> 10),
               (unsigned long)(linearSpaceFree() >> 10));

        if ((g_live_frames % 30u) == 0u) {
            FILE *tfp = fopen(BASE_SD_DIR "/live_telemetry.txt", "a");
            if (tfp != NULL) {
                fprintf(tfp,
                        "stg=%d frm=%lu fight=%lu seq=%d fps=%.1f ms=%.1f sim=%.1f cpu=%.1f gpu=%.1f tris=%lu hp0=%d hp1=%d ki0=%d ki1=%d heap_pk_kib=%lu lin_free_kib=%lu\n",
                        (int)g_stage_id, (unsigned long)g_live_frames, (unsigned long)g_live_fight_frames, (int)seq,
                        g_live_fps, g_live_ms, g_live_sim_ms, (double)C3D_GetProcessingTime(), (double)C3D_GetDrawingTime(),
                        (unsigned long)g_live_last_tris, (int)hp0, (int)hp1, (int)ki0, (int)ki1,
                        (unsigned long)(sc_bt3_heap_peak() >> 10), (unsigned long)(linearSpaceFree() >> 10));
                fclose(tfp);
            }
        }
    }
    g_live_hook_exit_tick = svcGetSystemTick();
    return 1;
}

static int hydrate_sim_scdb(void) {
    FILE *fp = fopen(SIM_SD_DIR "/slus_data.scdb", "rb");
    if (fp == NULL) {
        return 0;
    }
    setvbuf(fp, NULL, _IOFBF, 64u << 10);
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > 4 * 1024 * 1024) {
        fclose(fp);
        return 0;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (buf == NULL) {
        fclose(fp);
        return 0;
    }
    size_t got = fread(buf, 1u, (size_t)sz, fp);
    fclose(fp);
    ScStatus st = (got == (size_t)sz) ? sc_scdb_hydrate(buf, got) : SC_ERR_BAD_SIZE;
    free(buf);
    return st == SC_OK;
}

static int run_live_battle(void) {
    sc_vfs_clear_missing();
    sc_vfs_set_root(SIM_SD_DIR);
    sc_vfs_set_missing_hook(live_missing_hook);
    sc_bt3_set_heap_size(20u * 1024u * 1024u);
    sc_bt3_set_seed(0x12345678u);
    sc_bt3_set_frame_limit(0, 1);
    sc_bt3_set_frame_hook(live_frame_hook);
    sc_bt3_set_pad_hook(live_pad_hook);

    if (setjmp(g_live_missing_jmp) != 0) {
        printf("\x1b[13;1HMissing AFS pt=%d id=%d", (int)g_live_missing_pt, (int)g_live_missing_id);
        FILE *tfp = fopen(BASE_SD_DIR "/live_telemetry.txt", "a");
        if (tfp != NULL) {
            fprintf(tfp, "MISSING pt=%d id=%d\n", (int)g_live_missing_pt, (int)g_live_missing_id);
            fclose(tfp);
        }
        sc_vfs_set_missing_hook(NULL);
        sc_bt3_set_frame_hook(NULL);
        sc_bt3_set_pad_hook(NULL);
        sc_bt3_shutdown();
        return 0;
    }

    Heap_Init();
    Gfx_Init();
    Snd_Init();
    File_Init();
    Common_Init();
    Common_LoadBoot();
    Common_Reload();
    Progress_Init();
    Save_Init();
    Job_Init();
    Vu0_Init();
    Rand_SeedFloat(0.1234141f);
    Rand_Init();
    Dma_InitBuffers();
    Dbg_Init();
    Pad_Init();
    Font_Init(1);
    FontIcon_Init();
    Fade_Init();
    PadWatch_Init();

    g_live_prev_tick = svcGetSystemTick();

    Battle_ClearWork();
    /* Mode 0 (1v1 Duel): Human P1 (side 0, control 0) vs Hard CPU (side 1, control 2). */
    BattleSetup_SetRule(0, 0, 8, 5, 4, g_stage_id, 0);
    BattleSetup_SetSide(0, 0, 0, 1, 1, 1, 0, NULL);
    BattleSetup_SetSide(1, 2, 1, 1, 1, 1, 0, NULL);
    BattleSetup_SetMember(0, 0, 0, 0, 0, CpuLevel_FromSetting(3), 100.0f, NULL);
    BattleSetup_SetMember(1, 0, 1, 0, 0, CpuLevel_FromSetting(3), 100.0f, NULL);
    BattleSetup_Finish();
    Battle_Main();

    sc_vfs_set_missing_hook(NULL);
    sc_bt3_set_frame_hook(NULL);
    sc_bt3_set_pad_hook(NULL);
    sc_bt3_shutdown();
    return 1;
}

// ---- Fallback showcase (Phase 1 / missing sim) ----

static void run_showcase_loop(void) {
    float yaw = 0.0f;
    float pitch = 0.14f;
    float dist = 54.0f;
    float anim_t = 0.0f;
    int paused = 0;

    u64 prev_tick = svcGetSystemTick();
    u32 frames = 0u;
    u32 last_tris = 0u;

    while (aptMainLoop()) {
        hidScanInput();
        u32 k_down = hidKeysDown();
        u32 k_held = hidKeysHeld();
        if (k_down & KEY_START) {
            break;
        }
        if (k_down & KEY_A) {
            paused = !paused;
        }

        circlePosition cpad;
        hidCircleRead(&cpad);
        if (abs(cpad.dx) > 15) {
            yaw += (float)cpad.dx * 0.00028f;
        }
        if (abs(cpad.dy) > 15) {
            pitch += (float)cpad.dy * 0.00018f;
            if (pitch < -0.25f) pitch = -0.25f;
            if (pitch > 0.85f) pitch = 0.85f;
        }
        if (k_held & KEY_L) {
            dist -= 0.8f;
            if (dist < 18.0f) dist = 18.0f;
        }
        if (k_held & KEY_R) {
            dist += 0.8f;
            if (dist > 140.0f) dist = 140.0f;
        }

        if (!paused) {
            anim_t += 1.0f / 60.0f;
        }

        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
        C3D_RenderTargetClear(g_top, C3D_CLEAR_ALL, CLEAR_COLOR, 0);
        C3D_FrameDrawOn(g_top);

        if (g_assets_ok) {
            float target_y = 12.0f;
            float cam_x = dist * cosf(pitch) * sinf(yaw);
            float cam_y = target_y + dist * sinf(pitch);
            float cam_z = dist * cosf(pitch) * cosf(yaw);

            C3D_Mtx view_sky;
            C3D_Mtx view_world;
            C3D_FVec eye_sky = FVec3_New(0.0f, 0.0f, 0.0f);
            C3D_FVec look_sky = FVec3_New(-cam_x, -cam_y + target_y, -cam_z);
            C3D_FVec up = FVec3_New(0.0f, 1.0f, 0.0f);
            Mtx_LookAt(&view_sky, eye_sky, look_sky, up, false);

            C3D_FVec eye = FVec3_New(cam_x, cam_y, cam_z);
            C3D_FVec target = FVec3_New(0.0f, target_y, 0.0f);
            Mtx_LookAt(&view_world, eye, target, up, false);

            C3D_Mtx mvp_sky;
            C3D_Mtx mvp_world;
            Mtx_Multiply(&mvp_sky, &g_proj_sky, &view_sky);
            Mtx_Multiply(&mvp_world, &g_proj_world, &view_world);

            u32 tris = draw_stage_pass(&mvp_sky, &mvp_world, &view_world);

            C3D_Mtx m0, m1, mvp0, mvp1;
            Mtx_Identity(&m0);
            Mtx_Translate(&m0, -14.0f, 0.0f, 0.0f, true);
            Mtx_RotateY(&m0, C3D_AngleFromDegrees(90.0f), true);
            Mtx_Multiply(&mvp0, &mvp_world, &m0);
            tris += draw_fighter_idle(&g_fighters[0], &mvp0, anim_t);

            Mtx_Identity(&m1);
            Mtx_Translate(&m1, 14.0f, 0.0f, 0.0f, true);
            Mtx_RotateY(&m1, C3D_AngleFromDegrees(-90.0f), true);
            Mtx_Multiply(&mvp1, &mvp_world, &m1);
            tris += draw_fighter_idle(&g_fighters[1], &mvp1, anim_t + 1.5f);
            last_tris = tris;
        }

        C3D_FrameEnd(0);
        frames++;
        if (g_assets_ok && (frames % 15u) == 0u) {
            u64 now = svcGetSystemTick();
            float elapsed_ms = (float)(now - prev_tick) / (float)CPU_TICKS_PER_MSEC;
            float avg_ms = elapsed_ms / 15.0f;
            float fps = avg_ms > 0.01f ? 1000.0f / avg_ms : 0.0f;
            prev_tick = now;
            printf("\x1b[7;1HFPS: %5.1f (%5.1f ms)  Tris: %5lu",
                   fps, avg_ms, (unsigned long)last_tris);
        }
    }
}

// ---- Entry point ----

int main(void) {
    gfxInitDefault();
    gfxSet3D(false); // Old 3DS target: 2D mono top screen only.
    consoleInit(GFX_BOTTOM, NULL); // Depthless bottom console.

    C3D_Init(C3D_CMDBUF_BYTES);

    // Mandatory hardware rule: GPU_RB_DEPTH24_STENCIL8 (never W-buffer or DEPTH16).
    g_top = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    if (g_top == NULL) {
        printf("3ds-SparkingComet: render target alloc failed\n");
        C3D_Fini();
        gfxExit();
        return 1;
    }
    C3D_RenderTargetSetOutput(g_top, GFX_TOP, GFX_LEFT, DISPLAY_TRANSFER_FLAGS);

    printf("\x1b[1;1H=== 3ds-SparkingComet (Phase 3) ===");
    printf("\x1b[3;1HLoading stage & fighters...");
    gfxFlushBuffers();
    gfxSwapBuffers();

    int shaders_ok = init_shaders();
    int vfx_ok = shaders_ok ? sc_vfx_init() : 0;
    (void)vfx_ok;
    Mtx_PerspTilt(&g_proj_sky, C3D_AngleFromDegrees(55.0f), C3D_AspectRatioTop, 10.0f, 80000.0f, false);
    Mtx_PerspTilt(&g_proj_world, C3D_AngleFromDegrees(55.0f), C3D_AspectRatioTop, 1.5f, 12000.0f, false);

    /* Pace live combat to BT3's native 30 Hz simulation rate (sim+cpu ~11.4 ms < 33.3 ms). */
    C3D_FrameRate(30.0f);
    if (shaders_ok) {
        int ok_s = sc_stage_load(BASE_SD_DIR "/stage_08.scstg", BASE_SD_DIR "/stage_08.sctex", &g_stage);
        if (ok_s) {
            g_stage_id = 8;
        } else {
            ok_s = sc_stage_load(BASE_SD_DIR "/stage_00.scstg", BASE_SD_DIR "/stage_00.sctex", &g_stage);
            g_stage_id = 0;
        }
        int ok_f0 = sc_fighter_load(BASE_SD_DIR "/fighter_000.scmdl", BASE_SD_DIR "/fighter_000.sctex", &g_fighters[0]);
        int ok_f1 = sc_fighter_load(BASE_SD_DIR "/fighter_001.scmdl", BASE_SD_DIR "/fighter_001.sctex", &g_fighters[1]);
        g_assets_ok = ok_s && ok_f0 && ok_f1;
    }

    int sim_ok = g_assets_ok ? hydrate_sim_scdb() : 0;
    if (sim_ok) {
        FILE *tfp = fopen(BASE_SD_DIR "/live_telemetry.txt", "w");
        if (tfp != NULL) {
            fclose(tfp);
        }
    }

    FILE *cap_fp = fopen(CAP_FLAG_PATH, "rb");
    if (cap_fp != NULL) {
        fclose(cap_fp);
        g_cap_buf = (uint8_t *)linearAlloc(400u * 240u * 3u);
        g_cap_enabled = (g_cap_buf != NULL);
    }

    u32 total_vram_kb = (g_stage.tex_pack.vram_bytes + g_fighters[0].tex_pack.vram_bytes +
                         g_fighters[1].tex_pack.vram_bytes) >> 10;
    u32 total_spill_kb = (g_stage.tex_pack.fcram_bytes + g_fighters[0].tex_pack.fcram_bytes +
                          g_fighters[1].tex_pack.fcram_bytes) >> 10;

    printf("\x1b[2J\x1b[1;1H=== 3ds-SparkingComet (Phase 3) ===");
    if (!g_assets_ok) {
        printf("\x1b[3;1HShaders: %s  Assets: MISSING", shaders_ok ? "OK" : "FAIL");
        printf("\x1b[5;1HCook assets with tools/cooker.py:");
        printf("\x1b[6;1H  cook-slice <iso> --out sdmc:/3ds/");
        printf("\x1b[7;1H  SparkingComet");
        printf("\x1b[10;1HPress START to exit.");
        run_showcase_loop();
    } else if (!sim_ok) {
        printf("\x1b[3;1HShowcase Mode (no sim/slus_data.scdb)");
        printf("\x1b[4;1HTex VRAM : %4lu KiB  Spill: %3lu KiB",
               (unsigned long)total_vram_kb, (unsigned long)total_spill_kb);
        printf("\x1b[5;1HLinearFr : %5lu KiB", (unsigned long)(linearSpaceFree() >> 10));
        printf("\x1b[10;1HC-Pad: Orbit  L/R: Zoom");
        printf("\x1b[11;1HA: Pause Anim  START: Exit");
        run_showcase_loop();
    } else {
        printf("\x1b[3;1HLive 1v1 (Stage %02d: Goku vs Goku)", (int)g_stage_id);
        printf("\x1b[4;1HTex VRAM : %4lu KiB  Spill: %3lu KiB",
               (unsigned long)total_vram_kb, (unsigned long)total_spill_kb);
        printf("\x1b[5;1HLinearFr : %5lu KiB", (unsigned long)(linearSpaceFree() >> 10));
        printf("\x1b[13;1HC-Pad:Move Y:Melee X:Ki B:Dash A:Guard");
        printf("\x1b[14;1HL:Charge/Sup R:Up Dn:Desc Up:B1");
        printf("\x1b[15;1HB/START:SkipIntro START+SEL:Exit");
        run_live_battle();
    }

    if (g_cap_buf != NULL) {
        linearFree(g_cap_buf);
    }
    C3D_RenderTargetDelete(g_top);
    C3D_Fini();
    sc_vfx_free();
    sc_fighter_free(&g_fighters[0]);
    sc_fighter_free(&g_fighters[1]);
    sc_stage_free(&g_stage);
    free_shaders();
    gfxExit();
    return 0;
}
