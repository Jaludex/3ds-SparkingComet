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
#include "sc_audio.h"
#include "sc_uds.h"
#include "sc_data_manifest.h"
#include "sc_formats.h"
#include "sc_hud.h"
#include "sc_input.h"
#include "sc_menu.h"
#include "sc_menu_bridge.h"
#include "sc_menu_gfx.h"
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
#define TELEM_FLAG_PATH  "sdmc:/3ds/SparkingComet/telemetry.flag"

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
extern int32_t Progress_Main(int32_t arg);
extern void *gDuelMenu;
extern void DuelMenu_Term(void);

typedef struct ScBtlSeqView {
    int32_t state;
} ScBtlSeqView;

extern ScBtlSeqView *gBtlSeq;
extern void *gBtlCamView;
extern void BtlCam_SelectView(int32_t idx);
extern void *gHud;
extern void Dma_ResetBuffers(void);
extern void Hud_Draw(void);
extern void PauseMenu_Draw(void);
extern int32_t BtlMenu_IsActive(void);
extern void Font_FlushAll(void);
extern void Fade_DrawScreen(void);
extern int32_t BattleSide_GetObjId(int32_t side);
extern int32_t BtlCharApi_GetChara(int32_t obj_id);
extern int32_t BtlCharApi_GetHp(int32_t obj_id);
extern int32_t BtlCharApi_GetHpMax(int32_t obj_id);
extern int32_t BtlCharApi_GetKi(int32_t obj_id);
extern void BtlCharApi_GetPos(int32_t obj_id, float *out);
extern int32_t BtlSide_GetBlast(int32_t side);
extern int32_t BtlSide_GetBlastMax(int32_t side);
extern int32_t BtlSide_IsPoweredUp(int32_t side);
extern int32_t BtlSide_IsComboShown(int32_t side);
extern int32_t BtlSide_GetComboHits(int32_t side);
extern int32_t BtlSide_GetComboDamage(int32_t side);
extern int32_t BtlCtrl_TestFlagE6Pad1(int32_t side);
extern int32_t BtlCtrl_TestFlagE6Pad(int32_t side, int32_t *pad_status);
extern int32_t BtlSeq_GetTimeLeft(void);
extern void *BtlObj_Get(int32_t obj_id);
extern const uint8_t *BtlObj_GetNode(void *obj, int32_t node);
extern int32_t BtlObj_IsNodeShown(void *obj, int32_t node);
extern int32_t BtlObj_GetSubState(void *obj);
extern int32_t BtlCharApi_GetCostume(int32_t obj_id);
extern int32_t BtlStage_GetId(void);
extern int32_t BtlStage_IsReady(void);
extern int32_t Sc_StgObjIsBroken(uint32_t obj_idx);
extern int32_t BtlSide_GetSwitchTarget(int32_t side);
extern const void *BattleSide_GetMember(int32_t side, int32_t idx);
extern void *gBtlObjWork;
extern void BtlObjLight_GetDir(float *out);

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
static C3D_Tex g_toon_tex;
static int g_toon_tex_ok = 0;

static ScStageAsset g_stage;
static ScFighterAsset g_fighters[2];
static ScFighterAsset g_tf_cache[2];
static ScFighterAsset g_partner_fighter;
static int32_t g_partner_oid = -1;
static int32_t g_partner_chara = -1;
static int32_t g_pending_partner_oid = -1;
static int32_t g_pending_partner_chara = -1;
static int32_t g_pending_partner_costume = 0;
static int32_t g_pending_voice_chara[2] = { -1, -1 };
static uint8_t g_pending_voice_delay[2] = { 0u, 0u };
static ScTexPack g_portraits[2];
static ScTexPack g_tf_portraits[2];
static ScTexPack g_next_portraits[2];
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

extern void *FontIcon_GetRes(void);
extern int   g_sc_title_copyright_phase;

static ScTexPack g_hud_res[4];
static ScTexPack g_hud_icons;
static int g_bt3_hud_ready = 0;
static ScStageVertex *g_bt3_hud_vbo = NULL;
static C3D_Mtx g_bt3_hud_ortho;
static uint32_t g_bt3_hud_vcount = 0u;
static ScBt3HudBatch g_bt3_hud_batches[BT3_HUD_MAX_BATCHES];
static uint32_t g_bt3_hud_nbatches = 0u;
static int32_t g_portrait_chara[2] = { -1, -1 };
static int32_t g_tf_portrait_chara[2] = { -1, -1 };
static int32_t g_next_portrait_chara[2] = { -1, -1 };
static ScStageVertex *g_portrait_vbo = NULL;
static C3D_Mtx g_hud_ortho_mtx;
static int g_assets_ok = 0;
static int32_t g_stage_id = -1;
static int32_t g_tried_stage = -1;
static int32_t g_loaded_chara[2] = { -1, -1 };
static int32_t g_loaded_costume[2] = { -1, -1 };
static int32_t g_tf_chara[2] = { -1, -1 };
static int32_t g_tried_chara[2] = { -1, -1 };
static int g_hud_ok = 0;
static ScInputConfig g_input_cfg;
static uint32_t g_drawn_touch_mask = 0xFFFFFFFFu;
static int32_t g_last_hp[2] = { 40000, 40000 };
static int g_live_user_quit = 0;
static int g_menu_user_quit = 0;
static int g_uds_lobby_requested = 0;
static int g_uds_active = 0;
static int g_uds_is_host = 0;
static ScUdsContext g_uds_ctx;
static ScLockstepPeer g_uds_peer;
static ScNetInputPacket g_uds_p1_pkt;
static ScNetInputPacket g_uds_p2_pkt;
static uint32_t g_uds_last_hash = 0u;
static uint32_t g_menu_frames = 0u;
static jmp_buf g_menu_exit_jmp;
static ScAudioSystem g_audio;
static ScAudioBank g_sfx_common;
static ScAudioBank g_sfx_sys;
static ScAudioBank g_sfx_menu;
static ScAudioBank g_sfx_stage;
static ScAudioBank g_sfx_voice[2];
static ScAudioBank g_tf_voice_cache[2];
static int32_t g_sfx_stage_id = -1;
static int32_t g_sfx_voice_id[2] = { -1, -1 };
static int32_t g_tf_voice_id[2] = { -1, -1 };
static int g_audio_ok = 0;

static C3D_RenderTarget *g_top = NULL;
static C3D_Mtx g_proj_sky;
static C3D_Mtx g_proj_world;
static C3D_AttrInfo g_attr_stage;
static C3D_AttrInfo g_attr_fighter;

static uint8_t *g_cap_buf = NULL;
static int g_cap_enabled = 0;
static int g_telemetry_enabled = 0;
static u32 g_live_frames = 0u;
static u32 g_live_fight_frames = 0u;
static u64 g_live_prev_tick = 0u;
static u64 g_live_hook_exit_tick = 0u;
static float g_live_sim_ms = 0.0f;
static u32 g_live_vfx_us = 0u;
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

// ---- Coordinate conversion: PS2 Y-down row-major -> PICA200 Y-up C3D_Mtx ----

static void ps2_mtx_to_c3d(const float ps2[16], C3D_Mtx *out) {
    out->r[0] = FVec4_New( ps2[0], -ps2[4], -ps2[8],   ps2[12]);
    out->r[1] = FVec4_New(-ps2[1],  ps2[5],  ps2[9],  -ps2[13]);
    out->r[2] = FVec4_New(-ps2[2],  ps2[6],  ps2[10], -ps2[14]);
    out->r[3] = FVec4_New( ps2[3], -ps2[7], -ps2[11],  ps2[15]);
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

static u32 draw_stage_pass(const C3D_Mtx *mvp_sky, const C3D_Mtx *mvp_world,
                           const C3D_Mtx *view_world, int blend_only) {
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

    C3D_TexEnv *env1 = C3D_GetTexEnv(1);
    C3D_TexEnvInit(env1);
    if (g_toon_tex_ok) {
        C3D_TexBind(1, &g_toon_tex);
        C3D_TexEnvSrc(env1, C3D_RGB, GPU_PREVIOUS, GPU_TEXTURE1, 0);
        C3D_TexEnvFunc(env1, C3D_RGB, GPU_MODULATE);
        C3D_TexEnvSrc(env1, C3D_Alpha, GPU_PREVIOUS, 0, 0);
        C3D_TexEnvFunc(env1, C3D_Alpha, GPU_REPLACE);
    }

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
    C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_tint, 1.0f, 1.0f, 1.0f, 1.0f);
}

static void finish_fighter_draw_state(void) {
    C3D_TexEnv *env1 = C3D_GetTexEnv(1);
    C3D_TexEnvInit(env1);
    /* Do not call C3D_TexBind(1, NULL): citro3d 1.7.1 dereferences tex->param for unit > 0. */
    C3D_CullFace(GPU_CULL_NONE);
}

static u32 draw_fighter_idle(ScFighterAsset *f, const C3D_Mtx *mvp, float anim_t) {
    static C3D_Mtx bone_world[MAX_BONES];
    u32 tris = 0u;

    build_fighter_pose_idle(f, anim_t, bone_world);
    setup_fighter_draw_state(mvp);

    C3D_Tex *bound_tex = NULL;
    for (uint32_t i = 0; i < f->part_count; ++i) {
        const ScFighterPart *part = &f->parts[i];
        if (part->index_count < 3u || part->flags != 0u) {
            continue;
        }
        uint32_t bi = part->bone_index < f->bone_count && part->bone_index < MAX_BONES ? part->bone_index : 0u;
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
        const uint8_t *vptr = (const uint8_t *)f->vbo + (f->ibo_baked ? 0u : (size_t)part->vertex_base * sizeof(ScFighterVertex));
        BufInfo_Add(buf, vptr, sizeof(ScFighterVertex), 4, 0x3210);
        C3D_DrawElements(GPU_TRIANGLES, (int)part->index_count, C3D_UNSIGNED_SHORT, f->ibo + part->index_offset);
        tris += part->index_count / 3u;
    }

    finish_fighter_draw_state();
    return tris;
}

static u32 draw_fighter_live(ScFighterAsset *f, int32_t obj_id, const C3D_Mtx *mvp) {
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
    if (state_flags & 0x00400000u) { /* BTL_OBJ_FLAG_COLOR_C (vanish / fade alpha in state.unkDC) */
        float a_raw = *(const float *)(obj_bytes + 0x0B1C);
        tint_a = a_raw * (1.0f / 128.0f);
        if (tint_a <= 0.02f) {
            return 0u;
        }
        if (tint_a > 1.0f) {
            tint_a = 1.0f;
        }
    }

    setup_fighter_draw_state(mvp);
    if (tint_a < 0.98f) {
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                       GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                       GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
    }
    if (tint_rgb != 1.0f || tint_a != 1.0f) {
        C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_tint, tint_rgb, tint_rgb, tint_rgb, tint_a);
    }
    C3D_Tex *bound_tex = NULL;
    u32 tris = 0u;

    /* Live facial animation state from BT3 BtlObjFace (bobj_b.h:240, 340, gfxm_d_c.c:297, 542). */
    int32_t sub_state = BtlObj_GetSubState(obj);
    uint16_t want_mouth_v = (sub_state >= 0 && sub_state < 8 && (f->mouth_mask & (uint16_t)(1u << sub_state)))
                                ? (uint16_t)(sub_state + 1)
                                : 0u;
    int32_t face_tex_idx = -1;
    const uint8_t *mdl_hdr = *(const uint8_t *const *)(obj_bytes + 0x0040);
    if (mdl_hdr != NULL) {
        face_tex_idx = (int32_t)mdl_hdr[0x4C];
    }
    int32_t eye_frame = 0;
    const uint8_t *face_st = *(const uint8_t *const *)(obj_bytes + 0x1664);
    if (face_st != NULL) {
        eye_frame = *(const int32_t *)(face_st + 0x10);
    }

    static C3D_Mtx s_bone_a[MAX_BONES];
    static C3D_Mtx s_bone_b[MAX_BONES];
    static uint8_t s_bone_state[MAX_BONES]; /* 0=unchecked, 1=hidden, 2=valid */
    uint32_t bone_n = f->bone_count < MAX_BONES ? f->bone_count : MAX_BONES;
    memset(s_bone_state, 0, bone_n);
    uint32_t last_bi = 0xFFFFFFFFu;
    if (f->ibo_baked) {
        C3D_BufInfo *buf = C3D_GetBufInfo();
        BufInfo_Init(buf);
        BufInfo_Add(buf, f->vbo, sizeof(ScFighterVertex), 4, 0x3210);
    }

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
        if (bi < MAX_BONES) {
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
                ps2_mtx_to_c3d((const float *)(node + 0x10), &s_bone_a[bi]);
                if (b->parent_id >= 0) {
                    ps2_mtx_to_c3d((const float *)(node + 0x50), &s_bone_b[bi]);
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
            ps2_mtx_to_c3d((const float *)(node + 0x10), &tmp_a);
            if (b->parent_id >= 0) {
                ps2_mtx_to_c3d((const float *)(node + 0x50), &tmp_b);
            } else {
                tmp_b = tmp_a;
            }
            mtx_a_ptr = &tmp_a;
            mtx_b_ptr = &tmp_b;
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

        if (bi >= MAX_BONES || bi != last_bi) {
            const float *ob = (b->parent_id >= 0) ? b->ofs_b : b->ofs_a;
            C3D_FVUnifMtx3x4(GPU_VERTEX_SHADER, g_sh_fighter.u_mtx_a, mtx_a_ptr);
            C3D_FVUnifMtx3x4(GPU_VERTEX_SHADER, g_sh_fighter.u_mtx_b, mtx_b_ptr);
            C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_ofs_a, b->ofs_a[0], b->ofs_a[1], b->ofs_a[2], 1.0f);
            C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_ofs_b, ob[0], ob[1], ob[2], 1.0f);
            last_bi = (bi < MAX_BONES) ? bi : 0xFFFFFFFFu;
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

    finish_fighter_draw_state();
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

static void capture_bottom_ppm(u32 frame_idx) {
    if (!g_cap_enabled) {
        return;
    }
    uint8_t *fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    if (fb == NULL) {
        return;
    }
    GSPGPU_FramebufferFormat fmt = gfxGetScreenFormat(GFX_BOTTOM);
    char path[128];
    snprintf(path, sizeof(path), BASE_SD_DIR "/cap_bot_%04lu.ppm", (unsigned long)frame_idx);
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

static void load_voice_bank_for_side(int side, int32_t chara_id) {
    if (!g_audio_ok || chara_id < 0 || g_sfx_voice_id[side] == chara_id) {
        return;
    }
    uint32_t side_mask = (side == 0) ? 0x10u : 0x20u;
    /* Fast path: O(1) swap from preloaded transform voice cache (0 ms I/O, 0 ms CRC32). */
    if (g_tf_voice_id[side] == chara_id) {
        sc_audio_stop_bank(&g_audio, side_mask);
        ScAudioBank tmp = g_sfx_voice[side];
        int32_t prev_id = g_sfx_voice_id[side];
        g_sfx_voice[side] = g_tf_voice_cache[side];
        g_sfx_voice_id[side] = chara_id;
        g_tf_voice_cache[side] = tmp;
        g_tf_voice_id[side] = prev_id;
        return;
    }
    /* Avoid a 40 ms doomed SDMC read when Old 3DS linear FCRAM cannot fit a second 1.2+ MiB voice bank. */
    if (g_sfx_voice[side].loaded && linearSpaceFree() < (1536u << 10)) {
        return;
    }
    char path[128];
    snprintf(path, sizeof(path), BASE_SD_DIR "/sfx_voice_%03d.scaud", (int)chara_id);
    ScAudioBank next_b;
    if (sc_audio_bank_load_file(path, &next_b) == SC_OK) {
        sc_audio_stop_bank(&g_audio, side_mask);
        sc_audio_bank_free(&g_sfx_voice[side]);
        g_sfx_voice[side] = next_b;
        g_sfx_voice_id[side] = chara_id;
    }
}

static void preload_tf_voice_for_side(int side, int32_t tf_chara_id) {
    if (!g_audio_ok || tf_chara_id < 0 || g_tf_voice_id[side] == tf_chara_id ||
        g_sfx_voice_id[side] == tf_chara_id) {
        return;
    }
    /* Keep comfortable linear FCRAM headroom (> 3.5 MiB) before caching a ~1.5 MiB voice bank. */
    if (linearSpaceFree() < (3584u << 10)) {
        return;
    }
    char path[128];
    snprintf(path, sizeof(path), BASE_SD_DIR "/sfx_voice_%03d.scaud", (int)tf_chara_id);
    ScAudioBank next_b;
    if (sc_audio_bank_load_file(path, &next_b) == SC_OK) {
        sc_audio_bank_free(&g_tf_voice_cache[side]);
        g_tf_voice_cache[side] = next_b;
        g_tf_voice_id[side] = tf_chara_id;
    }
}

static void load_portrait_for_side(int side, int32_t chara_id) {
    if (chara_id < 0 || g_portrait_chara[side] == chara_id) {
        return;
    }
    if (g_tf_portrait_chara[side] == chara_id) {
        ScTexPack tmp = g_portraits[side];
        int32_t prev = g_portrait_chara[side];
        g_portraits[side] = g_tf_portraits[side];
        g_portrait_chara[side] = chara_id;
        g_tf_portraits[side] = tmp;
        g_tf_portrait_chara[side] = prev;
        return;
    }
    char path[128];
    snprintf(path, sizeof(path), BASE_SD_DIR "/portrait_%03d.sctex", (int)chara_id);
    ScTexPack next_p;
    memset(&next_p, 0, sizeof(next_p));
    if (sc_tex_pack_load(path, &next_p)) {
        sc_tex_pack_set_wrap(&next_p, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
        if (g_portrait_chara[side] >= 0) {
            sc_tex_pack_free(&g_portraits[side]);
        }
        g_portraits[side] = next_p;
        g_portrait_chara[side] = chara_id;
    }
}

static void preload_tf_portrait_for_side(int side, int32_t tf_chara_id) {
    if (tf_chara_id < 0 || g_tf_portrait_chara[side] == tf_chara_id ||
        g_portrait_chara[side] == tf_chara_id) {
        return;
    }
    char path[128];
    snprintf(path, sizeof(path), BASE_SD_DIR "/portrait_%03d.sctex", (int)tf_chara_id);
    ScTexPack next_p;
    memset(&next_p, 0, sizeof(next_p));
    if (sc_tex_pack_load(path, &next_p)) {
        sc_tex_pack_set_wrap(&next_p, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
        if (g_tf_portrait_chara[side] >= 0) {
            sc_tex_pack_free(&g_tf_portraits[side]);
        }
        g_tf_portraits[side] = next_p;
        g_tf_portrait_chara[side] = tf_chara_id;
    }
}

static void sync_next_portrait_for_side(int side) {
    int32_t tgt = BtlSide_GetSwitchTarget(side);
    if (tgt < 0) {
        return;
    }
    const int32_t *m = (const int32_t *)BattleSide_GetMember(side, tgt);
    if (m == NULL) {
        return;
    }
    int32_t cid = m[0]; /* BattleMember.chara at offset 0x00 */
    if (cid < 0 || cid == g_next_portrait_chara[side]) {
        return;
    }
    char path[128];
    snprintf(path, sizeof(path), BASE_SD_DIR "/portrait_%03d.sctex", (int)cid);
    ScTexPack next_p;
    memset(&next_p, 0, sizeof(next_p));
    if (sc_tex_pack_load(path, &next_p)) {
        sc_tex_pack_set_wrap(&next_p, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
        if (g_next_portrait_chara[side] >= 0) {
            sc_tex_pack_free(&g_next_portraits[side]);
        }
        g_next_portraits[side] = next_p;
        g_next_portrait_chara[side] = cid;
    }
}

static void draw_hud_portraits(void) {
    if (g_portrait_vbo == NULL) {
        return;
    }
    int any = 0;
    for (int s = 0; s < 2; ++s) {
        if (g_portrait_chara[s] >= 0 && sc_tex_pack_find(&g_portraits[s], (uint16_t)s) != NULL) {
            any = 1;
        }
    }
    if (!any) {
        return;
    }

    /* Fallback portrait boxes (when hud_res0.sctex is absent): 64x64 fighter PAK span[0] portraits. */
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
        if (g_portrait_chara[s] < 0) continue;
        C3D_Tex *tex = sc_tex_pack_find(&g_portraits[s], (uint16_t)s);
        if (tex != NULL) {
            C3D_TexBind(0, tex);
            C3D_DrawArrays(GPU_TRIANGLES, s * 6, 6);
        }
    }
}

#define BT3_HUD_MAX_VERTS (512u * 6u)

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

    /* Skip other untextured PS2 alpha-mask quads (e.g. HudNotice full-width wipe mask). */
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
    } else if (res != hud_res_ptrs[4]) {
        /* Fighter portrait HudRes: pick P1 (left) or P2 (right) by screen X;
         * mini-portrait below main portrait (y >= 45 in PS2 coords) shows the next 5v5 teammate. */
        int side = (v[0][0] + v[1][0]) >= 512.0f ? 1 : 0;
        int is_sub = (v[0][1] + v[2][1]) >= 90.0f;
        if (is_sub && g_next_portrait_chara[side] >= 0) {
            tex = sc_tex_pack_find(&g_next_portraits[side], (uint16_t)side);
        } else if (g_portrait_chara[side] >= 0) {
            tex = sc_tex_pack_find(&g_portraits[side], (uint16_t)side);
        }
    }
    if (tex == NULL) {
        return;
    }

    /* Translate BT3 PS2 GS mask/context state (hud_a_d.c / hud_a_b.c) to PICA200 stencil+blend mode. */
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

    /* Authentic BT3 PS2 texel UVs (no synthetic crop or tint overrides). */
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

static void draw_bt3_native_hud(void) {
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

    /* Single cache flush for the entire HUD frame (eliminates ~40 per-batch syscalls). */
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

    /* Restore default PICA200 stencil/alpha/write/blend state before ending the frame. */
    C3D_StencilTest(false, GPU_ALWAYS, 0, 0xFF, 0x00);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
}

static int load_fighter_with_costume(int32_t chara_id, int32_t costume, ScFighterAsset *out);

void Sc_OnPartnerAttach(int32_t side, int32_t chara, int32_t costume, int32_t obj_id) {
    (void)side;
    g_pending_partner_oid = obj_id;
    g_pending_partner_chara = chara;
    g_pending_partner_costume = costume;
}

static void sync_partner_fighter(void) {
    if (g_partner_oid >= 0 && BtlObj_Get(g_partner_oid) == NULL) {
        C3D_FrameSync();
        C3D_TexBind(0, NULL);
        if (g_partner_chara >= 0) {
            sc_fighter_free(&g_partner_fighter);
            g_partner_chara = -1;
        }
        g_partner_oid = -1;
    }
    if (g_pending_partner_oid >= 0 && g_pending_partner_chara >= 0) {
        int32_t want_oid = g_pending_partner_oid;
        int32_t want_c = g_pending_partner_chara;
        int32_t want_cos = g_pending_partner_costume;
        g_pending_partner_oid = -1;
        g_pending_partner_chara = -1;
        if (BtlObj_Get(want_oid) != NULL) {
            C3D_FrameSync();
            C3D_TexBind(0, NULL);
            ScFighterAsset next_p;
            memset(&next_p, 0, sizeof(next_p));
            if (load_fighter_with_costume(want_c, want_cos, &next_p)) {
                if (g_partner_chara >= 0) {
                    sc_fighter_free(&g_partner_fighter);
                }
                g_partner_fighter = next_p;
                g_partner_chara = want_c;
                g_partner_oid = want_oid;
            }
        }
    }
}

static void maybe_hotswap_fighter(int side, int32_t obj_id) {
    /* Skip fighter swaps while a stage transition (e.g. planet destruction) is loading. */
    if (BtlStage_GetId() < 0) {
        return;
    }
    int32_t want = BtlCharApi_GetChara(obj_id);
    int32_t want_costume = BtlCharApi_GetCostume(obj_id);
    if (want < 0 || (want == g_loaded_chara[side] && want_costume == g_loaded_costume[side])) {
        return;
    }
    if (want == g_tried_chara[side] && want_costume == g_loaded_costume[side]) {
        return;
    }
    g_tried_chara[side] = want;

    /* Fast path: O(1) swap from preloaded transform cache (0 ms stall, 0 VRAM churn). */
    if (g_tf_chara[side] == want && want_costume <= 0) {
        C3D_FrameSync();
        ScFighterAsset tmp = g_fighters[side];
        int32_t prev_id = g_loaded_chara[side];
        g_fighters[side] = g_tf_cache[side];
        g_loaded_chara[side] = want;
        g_loaded_costume[side] = 0;
        g_tf_cache[side] = tmp;
        g_tf_chara[side] = prev_id;
        load_portrait_for_side(side, want);
        load_voice_bank_for_side(side, want);
        return;
    }

    /* Wait for PICA200 GPU idle BEFORE freeing/allocating VRAM textures. */
    C3D_FrameSync();
    C3D_TexBind(0, NULL);
    ScFighterAsset next_f;
    memset(&next_f, 0, sizeof(next_f));
    if (load_fighter_with_costume(want, want_costume, &next_f)) {
        if (g_loaded_chara[side] >= 0) {
            sc_fighter_free(&g_fighters[side]);
        }
        g_fighters[side] = next_f;
        g_loaded_chara[side] = want;
        g_loaded_costume[side] = want_costume;
        load_portrait_for_side(side, want);
        /* Defer ~1.5 MiB voice bank load (+CRC32) by 2 frames to avoid stacking with model/tex swap. */
        g_pending_voice_chara[side] = want;
        g_pending_voice_delay[side] = 2u;
    }
}

static void maybe_hotswap_stage(void) {
    int32_t want = BtlStage_GetId();
    if (want < 0 || want == g_stage_id || want == g_tried_stage) {
        return;
    }
    g_tried_stage = want;

    char p_geo[128];
    char p_tex[128];
    snprintf(p_geo, sizeof(p_geo), BASE_SD_DIR "/stage_%02d.scstg", (int)want);
    snprintf(p_tex, sizeof(p_tex), BASE_SD_DIR "/stage_%02d.sctex", (int)want);
    C3D_FrameSync();
    C3D_TexBind(0, NULL);
    ScStageAsset next_s;
    memset(&next_s, 0, sizeof(next_s));
    if (sc_stage_load(p_geo, p_tex, &next_s)) {
        if (g_stage_id >= 0) {
            sc_stage_free(&g_stage);
        }
        g_stage = next_s;
        g_stage_id = want;
    }
    if (g_audio_ok && g_sfx_stage_id != want) {
        char p_sfx[128];
        snprintf(p_sfx, sizeof(p_sfx), BASE_SD_DIR "/sfx_stage_%02d.scaud", (int)want);
        ScAudioBank next_b;
        if (sc_audio_bank_load_file(p_sfx, &next_b) == SC_OK) {
            sc_audio_stop_bank(&g_audio, 0x08u);
            sc_audio_bank_free(&g_sfx_stage);
            g_sfx_stage = next_b;
            g_sfx_stage_id = want;
        }
    }
}

// ---- Live BT3 pad + snd + frame hooks ----

static void live_snd_hook(int32_t mask, uint32_t id, uint32_t volume, uint32_t pan,
                          int32_t handle, int32_t loop) {
    if (!g_audio_ok) {
        return;
    }
    /* Route by exact BT3 bank slot mask (snd.c:51, common.c:41, progress.c:109, battle_load.c:514):
     * 0x01 = System/UI SE (0x14B), 0x02 = Menu SE (0x14C), 0x04 = Battle Common SE (0x14A),
     * 0x08 = Stage SE, 0x10 = P1 Voice/SE, 0x20 = P2 Voice/SE. */
    const ScAudioBank *bank = NULL;
    uint32_t bank_mask = 0u;
    if ((mask & 0x01) && g_sfx_sys.loaded) {
        bank = &g_sfx_sys;
        bank_mask = 0x01u;
    } else if ((mask & 0x02) && g_sfx_menu.loaded) {
        bank = &g_sfx_menu;
        bank_mask = 0x02u;
    } else if (mask & 0x04) {
        bank = &g_sfx_common;
        bank_mask = 0x04u;
    } else if (mask & 0x08) {
        bank = &g_sfx_stage;
        bank_mask = 0x08u;
    } else if (mask & 0x10) {
        bank = &g_sfx_voice[0];
        bank_mask = 0x10u;
    } else if (mask & 0x20) {
        bank = &g_sfx_voice[1];
        bank_mask = 0x20u;
    }
    if (bank != NULL && bank->loaded) {
        (void)sc_audio_play_voice(&g_audio, bank, bank_mask, id,
                                  (uint8_t)volume, (uint8_t)pan, handle, loop);
    }
}

static void live_snd_ctrl_hook(ScSndCtrlOp op, int32_t arg0, int32_t arg1) {
    if (!g_audio_ok) {
        return;
    }
    switch (op) {
    case SC_SND_OP_STOP_HANDLE:
        sc_audio_stop_handle(&g_audio, arg0);
        break;
    case SC_SND_OP_STOP_ID:
        sc_audio_stop_id(&g_audio, (uint32_t)arg0, (uint32_t)arg1);
        break;
    case SC_SND_OP_STOP_BANK:
        sc_audio_stop_bank(&g_audio, (uint32_t)arg0);
        break;
    case SC_SND_OP_SET_PAUSE: {
        /* Battle pause calls Snd_SetPause(4, on) + Adx_PauseSeVoice(); pause all battle banks 0x3C. */
        uint32_t pmask = (arg0 == 0x04) ? 0x3Cu : (uint32_t)arg0;
        sc_audio_set_pause(&g_audio, pmask, arg1 != 0);
        break;
    }
    case SC_SND_OP_RESET:
        sc_audio_stop_all(&g_audio);
        break;
    }
}

static int32_t live_adx_hook(ScAdxOp op, uint32_t slot, uint32_t global_fid,
                             int32_t arg0, int32_t arg1) {
    (void)arg1;
    if (!g_audio_ok) {
        return 0;
    }
    switch (op) {
    case SC_ADX_OP_PLAY:       return sc_adx_play(slot, global_fid, arg0, 0, 0);
    case SC_ADX_OP_STOP:       sc_adx_stop(slot); return 1;
    case SC_ADX_OP_PAUSE:      sc_adx_pause(slot, arg0); return 1;
    case SC_ADX_OP_VOL:        sc_adx_set_vol(slot, arg0); return 1;
    case SC_ADX_OP_PAN:        sc_adx_set_pan(slot, arg0); return 1;
    case SC_ADX_OP_IS_PLAYING: return sc_adx_is_playing(slot);
    default:                   return 0;
    }
}

static int32_t default_transform_target(int32_t chara_id);

static ScClashMashState g_clash_mash;

static int is_side_in_clash(int32_t side) {
    if (gBtlSeq == NULL || gBtlSeq->state != 3) {
        return 0;
    }
    int32_t pad_st = 0;
    return (BtlCtrl_TestFlagE6Pad1(side) || BtlCtrl_TestFlagE6Pad(side, &pad_st)) ? 1 : 0;
}

static void pack_net_pkt_to_ps2(const ScNetInputPacket *pkt, uint8_t data[18]) {
    ScInputPs2 ps2;
    memset(&ps2, 0, sizeof(ps2));
    ps2.held = (uint32_t)pkt->buttons;
    ps2.lx = pkt->stick_x;
    ps2.ly = pkt->stick_y;
    ps2.rx = SC_PS2_STICK_CENTER;
    ps2.ry = SC_PS2_STICK_CENTER;
    sc_input_to_ps2_report(&ps2, data);
}

static int live_pad_hook(int32_t socket, uint8_t data[18]) {
    if (g_uds_active) {
        if (socket == 1) {
            pack_net_pkt_to_ps2(&g_uds_p2_pkt, data);
            return 1;
        }
        if (socket != 0) {
            return 0;
        }
        ScInput3dsState in3ds;
        ScInputPs2 ps2;
        sc_input_poll_3ds(&in3ds);
        sc_input_map_3ds_to_ps2(&in3ds, &g_input_cfg, &ps2);
        /* Disable unilateral local pause during lockstep netplay (START+SELECT exits cleanly). */
        ps2.held &= ~SC_PS2_START;
        if (gBtlSeq != NULL && gBtlSeq->state < 2 && (in3ds.keys_held & SC_3DS_KEY_B)) {
            ps2.held |= SC_PS2_START;
        }

        /* Keep combat pad responsive on the local console's own fighter (P1 on host, P2 on client). */
        int local_side = g_uds_is_host ? 0 : 1;
        int clash_now = is_side_in_clash(local_side);
        sc_input_apply_clash_mash(&g_clash_mash, clash_now, (in3ds.keys_held & SC_3DS_KEY_A) != 0u, &ps2);
        uint32_t ready_mask = (1u << SC_TOUCH_SWITCH) | (1u << SC_TOUCH_DESCEND) | (1u << SC_TOUCH_SEARCH);
        int max_power = 0;
        if (gBtlSeq != NULL && gBtlSeq->state == 3) {
            int32_t blast = BtlSide_GetBlast(local_side);
            int32_t stock = (blast > 0) ? (blast / 100000) : 0;
            max_power = clash_now ? 2 : (BtlSide_IsPoweredUp(local_side) != 0);
            if (stock >= 1 && default_transform_target(g_loaded_chara[local_side]) >= 0) {
                ready_mask |= (1u << SC_TOUCH_TRANSFORM);
            }
        }
        uint32_t draw_key = (ps2.touch_zones_mask & 0xFFu) |
                            ((ready_mask & 0xFFu) << 8u) |
                            ((uint32_t)(max_power & 0x3) << 16u);
        if (draw_key != g_drawn_touch_mask) {
            int full = (g_drawn_touch_mask == 0xFFFFFFFFu) ? 1 : 0;
            if (full) {
                sc_input_draw_menu_bottom(SC_MENU_BOT_NONE, 0u, 0);
            }
            sc_input_draw_touch_grid_bottom_ex(&g_input_cfg, ps2.touch_zones_mask, ready_mask, max_power, full);
            gfxFlushBuffers();
            g_drawn_touch_mask = draw_key;
        }

        sc_lockstep_submit_local(&g_uds_peer, (uint16_t)(ps2.held & 0xFFFFu),
                                 ps2.lx, ps2.ly, g_uds_last_hash);

        ScNetInputPacket local_pkt;
        ScNetInputPacket remote_pkt;
        memset(&local_pkt, 0, sizeof(local_pkt));
        memset(&remote_pkt, 0, sizeof(remote_pkt));
        local_pkt.stick_x = SC_NET_STICK_CENTER;
        local_pkt.stick_y = SC_NET_STICK_CENTER;
        remote_pkt.stick_x = SC_NET_STICK_CENTER;
        remote_pkt.stick_y = SC_NET_STICK_CENTER;

        u64 wait_start = svcGetSystemTick();
        u64 last_retx = wait_start;
        while (!sc_lockstep_try_consume(&g_uds_peer, &local_pkt, &remote_pkt)) {
            sc_lockstep_poll_remote(&g_uds_peer);
            u64 now = svcGetSystemTick();
            if ((now - last_retx) >= (u64)CPU_TICKS_PER_MSEC * 8u) {
                sc_lockstep_retransmit_pending(&g_uds_peer);
                last_retx = now;
            }
            hidScanInput();
            u32 hk = hidKeysHeld();
            if (!aptMainLoop() || (hk & (KEY_START | KEY_SELECT)) == (KEY_START | KEY_SELECT) ||
                (now - wait_start) > (u64)CPU_TICKS_PER_MSEC * 5000u) {
                g_live_user_quit = 1;
                break;
            }
            svcSleepThread(1500000LL);
        }

        if (g_uds_is_host) {
            g_uds_p1_pkt = local_pkt;
            g_uds_p2_pkt = remote_pkt;
        } else {
            g_uds_p1_pkt = remote_pkt;
            g_uds_p2_pkt = local_pkt;
        }
        pack_net_pkt_to_ps2(&g_uds_p1_pkt, data);
        return 1;
    }

    if (socket != 0) {
        return 0;
    }
    ScInput3dsState in3ds;
    ScInputPs2 ps2;
    sc_input_poll_3ds(&in3ds);

    /* When in-battle Pause Menu or Post-Battle Result Menu is open, use natural 3DS menu buttons
     * (D-Pad/Circle Pad = cursor, A = Cross confirm, B = Triangle back, START = toggle pause)
     * and show the BT3 menu-styled bottom touch buttons. */
    int32_t seq_now = (gBtlSeq != NULL) ? gBtlSeq->state : -1;
    if (BtlMenu_IsActive() || seq_now == 6) {
        memset(&ps2, 0, sizeof(ps2));
        ps2.lx = SC_PS2_STICK_CENTER;
        ps2.ly = SC_PS2_STICK_CENTER;
        ps2.rx = SC_PS2_STICK_CENTER;
        ps2.ry = SC_PS2_STICK_CENTER;
        uint32_t k = in3ds.keys_held;
        uint32_t held = 0u;
        uint32_t btn_mask = 0u;
        held |= sc_input_menu_touch_ps2_mask(SC_MENU_BOT_PAUSE,
                                             in3ds.touch_active || (k & SC_3DS_KEY_TOUCH),
                                             in3ds.touch_x, in3ds.touch_y, &btn_mask);
        sc_input_draw_menu_bottom(SC_MENU_BOT_PAUSE, btn_mask, 0);
        /* Force full combat-pad redraw once Pause closes. */
        g_drawn_touch_mask = 0xFFFFFFFFu;
        if (k & SC_3DS_KEY_DUP)    held |= SC_PS2_UP;
        if (k & SC_3DS_KEY_DDOWN)  held |= SC_PS2_DOWN;
        if (k & SC_3DS_KEY_DLEFT)  held |= SC_PS2_LEFT;
        if (k & SC_3DS_KEY_DRIGHT) held |= SC_PS2_RIGHT;
        if (k & SC_3DS_KEY_A)      held |= SC_PS2_CROSS;
        if (k & SC_3DS_KEY_B)      held |= SC_PS2_TRIANGLE;
        if (k & SC_3DS_KEY_X)      held |= SC_PS2_SQUARE;
        if (k & SC_3DS_KEY_Y)      held |= SC_PS2_CIRCLE;
        if (k & SC_3DS_KEY_L)      held |= SC_PS2_L1;
        if (k & SC_3DS_KEY_R)      held |= SC_PS2_R1;
        if (k & SC_3DS_KEY_START)  held |= SC_PS2_START;
        if (k & SC_3DS_KEY_SELECT) held |= SC_PS2_SELECT;
        if (in3ds.cpad_x < -45)      held |= SC_PS2_LEFT;
        else if (in3ds.cpad_x > 45)  held |= SC_PS2_RIGHT;
        if (in3ds.cpad_y > 45)       held |= SC_PS2_UP;
        else if (in3ds.cpad_y < -45) held |= SC_PS2_DOWN;
        ps2.held = held;
        sc_input_to_ps2_report(&ps2, data);
        return 1;
    }

    sc_input_map_3ds_to_ps2(&in3ds, &g_input_cfg, &ps2);

    /* Forward PAD_START on B during stage/character intro so B skips intro cleanly. */
    if (gBtlSeq != NULL && gBtlSeq->state < 2 &&
        ((in3ds.keys_held & SC_3DS_KEY_B) || (g_cap_enabled && (g_live_frames & 1u) != 0u))) {
        ps2.held |= SC_PS2_START;
    }
    /* In automated capture mode: on Namek (stage 2) fly up to verify ocean surface, else fire Kamehameha. */
    if (g_cap_enabled && gBtlSeq != NULL && gBtlSeq->state == 3) {
        if (g_stage_id == 2) {
            if (g_live_fight_frames >= 5u && g_live_fight_frames <= 70u) {
                ps2.held |= SC_PS2_R1;
                ps2.lx = 0u; /* Strafe left toward the ocean bay while ascending */
            }
        } else if (g_live_fight_frames >= 5u && g_live_fight_frames <= 75u) {
            ps2.held |= SC_PS2_L2;
            if (g_live_fight_frames >= 66u && g_live_fight_frames <= 72u) {
                ps2.held |= SC_PS2_TRIANGLE;
            }
        }
    }

    /* Compute reactive combat-pad readiness (Transform/Switch/MAX POWER/Clash) with dirty-rect redraws. */
    int clash_now = is_side_in_clash(0);
    sc_input_apply_clash_mash(&g_clash_mash, clash_now, (in3ds.keys_held & SC_3DS_KEY_A) != 0u, &ps2);
    uint32_t ready_mask = (1u << SC_TOUCH_SWITCH) | (1u << SC_TOUCH_DESCEND) | (1u << SC_TOUCH_SEARCH);
    int max_power = 0;
    if (gBtlSeq != NULL && gBtlSeq->state == 3) {
        int32_t blast0 = BtlSide_GetBlast(0);
        int32_t stock0 = (blast0 > 0) ? (blast0 / 100000) : 0;
        max_power = clash_now ? 2 : (BtlSide_IsPoweredUp(0) != 0);
        if (stock0 >= 1 && default_transform_target(g_loaded_chara[0]) >= 0) {
            ready_mask |= (1u << SC_TOUCH_TRANSFORM);
        }
    }
    uint32_t draw_key = (ps2.touch_zones_mask & 0xFFu) |
                        ((ready_mask & 0xFFu) << 8u) |
                        ((uint32_t)(max_power & 0x3) << 16u);
    if (draw_key != g_drawn_touch_mask) {
        int full = (g_drawn_touch_mask == 0xFFFFFFFFu) ? 1 : 0;
        if (full) {
            sc_input_draw_menu_bottom(SC_MENU_BOT_NONE, 0u, 0);
        }
        sc_input_draw_touch_grid_bottom_ex(&g_input_cfg, ps2.touch_zones_mask, ready_mask, max_power, full);
        gfxFlushBuffers();
        g_drawn_touch_mask = draw_key;
    }

    sc_input_to_ps2_report(&ps2, data);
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
        g_live_user_quit = 1;
        return 1 | 2;
    }
    hidScanInput();
    u32 held_now = hidKeysHeld();
    if ((held_now & (KEY_START | KEY_SELECT)) == (KEY_START | KEY_SELECT)) {
        g_live_user_quit = 1;
        return 1 | 2;
    }

    /* Check fighter transformations BEFORE C3D_FrameBegin so GPU is idle if VRAM swaps. */
    int32_t oid0 = BattleSide_GetObjId(0);
    int32_t oid1 = BattleSide_GetObjId(1);
    int32_t prev_c0 = g_loaded_chara[0];
    u64 hs_t0 = svcGetSystemTick();
    maybe_hotswap_stage();
    maybe_hotswap_fighter(0, oid0);
    maybe_hotswap_fighter(1, oid1);
    sync_partner_fighter();
    sync_next_portrait_for_side(0);
    sync_next_portrait_for_side(1);
    for (int s = 0; s < 2; ++s) {
        if (g_pending_voice_chara[s] >= 0) {
            if (g_pending_voice_delay[s] > 0u) {
                g_pending_voice_delay[s]--;
            } else {
                int32_t vc = g_pending_voice_chara[s];
                g_pending_voice_chara[s] = -1;
                load_voice_bank_for_side(s, vc);
                break; /* At most one deferred voice bank load per frame. */
            }
        }
    }
    if (g_cap_enabled) {
        float hs_ms = (float)(svcGetSystemTick() - hs_t0) / (float)CPU_TICKS_PER_MSEC;
        uint32_t p_ous = 0u, p_ocnt = 0u, p_rus = 0u, p_rkb = 0u;
        sc_vfs_take_prof(&p_ous, &p_ocnt, &p_rus, &p_rkb);
        if (g_live_sim_ms >= 15.0f || hs_ms >= 2.0f || g_loaded_chara[0] != prev_c0 || p_rkb > 0u) {
            FILE *tfp = fopen(BASE_SD_DIR "/live_telemetry.txt", "a");
            if (tfp != NULL) {
                fprintf(tfp, "SPIKE frm=%lu fight=%lu cid0=%d->%d sim=%.1f hs=%.1f read=%luus(%luK)\n",
                        (unsigned long)g_live_frames, (unsigned long)g_live_fight_frames,
                        (int)prev_c0, (int)g_loaded_chara[0], g_live_sim_ms, hs_ms,
                        (unsigned long)p_rus, (unsigned long)p_rkb);
                fclose(tfp);
            }
        }
    }

    int burst_active = sc_vfx_burst_active();
    int stage_ready = BtlStage_IsReady();
    if (!burst_active) {
        sc_vfx_burst_release_idle();
    }

    C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
    C3D_RenderTargetClear(g_top, C3D_CLEAR_ALL, (burst_active || !stage_ready) ? 0x000000FFu : CLEAR_COLOR, 0);
    C3D_FrameDrawOn(g_top);

    /* In 2P Local Wireless (UDS) mode, render full-screen from each console's own fighter view
     * (Host = P1 view 0, Client = P2 view 1) with zero split-screen overhead, then restore view 0. */
    int switched_p2_cam = 0;
    if (g_uds_active && !g_uds_is_host) {
        BtlCam_SelectView(1);
        switched_p2_cam = 1;
    }

    u32 tris = 0u;
    u32 vfx_tris = 0u;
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

        if (burst_active) {
            /* Planet-destruction transition (EftBurst): matches BT3 StgModel_Draw skipping stage
             * under BATTLE_FLAG_LOADING while DemoCam frames the exploding planet in space. */
            C3D_BindProgram(&g_sh_stage.prog);
            C3D_SetAttrInfo(&g_attr_stage);
            C3D_TexEnv *env = C3D_GetTexEnv(0);
            C3D_TexEnvInit(env);
            C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
            C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
            u64 vfx_t0 = svcGetSystemTick();
            vfx_tris = sc_vfx_draw_burst(&mvp_world, &view_world, g_sh_stage.u_mvp);
            g_live_vfx_us = (u32)(((svcGetSystemTick() - vfx_t0) * 1000u) / (u64)CPU_TICKS_PER_MSEC);
            tris += vfx_tris;
        } else {
            if (stage_ready) {
                tris += draw_stage_pass(&mvp_sky, &mvp_world, &view_world, 0);
            }
            tris += draw_fighter_live(&g_fighters[0], oid0, &mvp_world);
            tris += draw_fighter_live(&g_fighters[1], oid1, &mvp_world);
            if (g_partner_oid >= 0 && g_partner_chara >= 0) {
                tris += draw_fighter_live(&g_partner_fighter, g_partner_oid, &mvp_world);
            }
            /* Translucent stage pass (water/waterfalls/haze) draws after fighters so it depth-tests
             * cleanly against fighters, and before VFX so attacks are never washed out by stage blend. */
            if (stage_ready) {
                tris += draw_stage_pass(&mvp_sky, &mvp_world, &view_world, 1);
            }

            C3D_BindProgram(&g_sh_stage.prog);
            C3D_SetAttrInfo(&g_attr_stage);
            C3D_TexEnv *env = C3D_GetTexEnv(0);
            C3D_TexEnvInit(env);
            C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
            C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
            u64 vfx_t0 = svcGetSystemTick();
            vfx_tris = sc_vfx_draw(&mvp_world, &view_world, g_sh_stage.u_mvp);
            vfx_tris += sc_vfx_draw_ot(&g_bt3_hud_ortho, g_sh_stage.u_mvp);
            g_live_vfx_us = (u32)(((svcGetSystemTick() - vfx_t0) * 1000u) / (u64)CPU_TICKS_PER_MSEC);
            tris += vfx_tris;
        }
    }
    if (switched_p2_cam) {
        BtlCam_SelectView(0);
    }
    g_live_last_tris = tris;

    if (g_uds_active && g_uds_peer.next_exec_frame > 0u) {
        int32_t id0 = BattleSide_GetObjId(0);
        int32_t id1 = BattleSide_GetObjId(1);
        float p0[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        float p1[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        BtlCharApi_GetPos(id0, p0);
        BtlCharApi_GetPos(id1, p1);
        g_uds_last_hash = sc_net_hash_state(
            g_uds_peer.next_exec_frame - 1u,
            BtlCharApi_GetHp(id0), BtlCharApi_GetHp(id1),
            BtlCharApi_GetKi(id0), BtlCharApi_GetKi(id1),
            (int32_t)(p0[0] * 100.0f), (int32_t)(p0[2] * 100.0f),
            (int32_t)(p1[0] * 100.0f), (int32_t)(p1[2] * 100.0f));
        sc_lockstep_record_hash(&g_uds_peer, g_uds_peer.next_exec_frame - 1u, g_uds_last_hash);
    }

    int32_t seq_now = (gBtlSeq != NULL) ? gBtlSeq->state : -1;
    if (!burst_active && stage_ready) {
        if (g_bt3_hud_ready && gHud != NULL && seq_now >= 2) {
            draw_bt3_native_hud();
        } else if (g_hud_ok && seq_now >= 2 && seq_now <= 4) {
        ScHudState hud;
        memset(&hud, 0, sizeof(hud));
        hud.visible = 1u;
        for (int s = 0; s < 2; ++s) {
            int32_t oid = BattleSide_GetObjId(s);
            int32_t hp = BtlCharApi_GetHp(oid);
            int32_t max_hp = BtlCharApi_GetHpMax(oid);
            int32_t ki = BtlCharApi_GetKi(oid);
            int32_t blast = BtlSide_GetBlast(s);
            int32_t blast_max = BtlSide_GetBlastMax(s);
            if (max_hp <= 0) max_hp = 40000;
            if (blast < 0) blast = 0;
            g_last_hp[s] = hp;

            hud.fighters[s].hp = hp;
            hud.fighters[s].max_hp = max_hp;
            hud.fighters[s].ki = ki;
            hud.fighters[s].max_ki = 100000;
            hud.fighters[s].blast_stock = (uint8_t)(blast / 100000);
            hud.fighters[s].max_blast_stock = (uint8_t)(blast_max > 0 ? blast_max / 100000 : 5);
            hud.fighters[s].blast_gauge_pct = (uint8_t)((blast % 100000) / 1000);
            hud.fighters[s].max_power = (uint8_t)(BtlSide_IsPoweredUp(s) != 0);
            if (BtlSide_IsComboShown(s)) {
                int32_t hits = BtlSide_GetComboHits(s);
                int32_t dmg = BtlSide_GetComboDamage(s);
                hud.fighters[s].combo_hits = (uint16_t)(hits > 0 ? (hits > 999 ? 999 : hits) : 0);
                hud.fighters[s].combo_damage = (uint16_t)(dmg > 0 ? (dmg > 65535 ? 65535 : dmg) : 0);
            }
        }
        int32_t tleft = BtlSeq_GetTimeLeft();
        if (tleft < 0) {
            hud.infinite_time = 1u;
            hud.timer_seconds = 0;
        } else {
            hud.infinite_time = 0u;
            hud.timer_seconds = tleft;
        }
            sc_hud_draw(&hud);
            draw_hud_portraits();
        }
    }

    /* Authentic in-battle 2D overlay: Pause Menu, Skill List, Post-Battle Result Menu, and screen fades. */
    sc_menu_gfx_set_font_icons(g_hud_icons.count > 0u ? &g_hud_icons : NULL, 0);
    sc_menu_gfx_set_vram_cap(0u);
    sc_menu_gfx_set_fcram_cap(1536u * 1024u);
    sc_menu_gfx_set_active(1);
    sc_menu_gfx_begin_frame();
    PauseMenu_Draw();
    Font_FlushAll();
    Fade_DrawScreen();
    sc_menu_gfx_render_overlay();
    sc_menu_gfx_set_active(0);

    if (g_audio_ok) {
        sc_audio_tick(&g_audio, &g_sfx_common);
    }

    C3D_FrameEnd(0);
    g_live_frames++;
    /* Stream ADXF reads asynchronously on worker thread during active combat so transforms don't stall. */
    sc_vfs_set_async(seq_now == 3 ? 1 : 0);
    if (seq_now == 3) {
        g_live_fight_frames++;
    }

    if (g_cap_enabled) {
        static u32 s_vfx_caps = 0u;
        static u32 s_last_vfx_cap_frm = 0u;
        if (g_live_frames == 60u) {
            capture_top_ppm(g_live_frames);
            capture_bottom_ppm(g_live_frames);
        } else if (seq_now == 3 && ((g_stage_id == 2 && (g_live_fight_frames == 35u || g_live_fight_frames == 65u)) ||
                                    (g_stage_id != 2 && g_live_fight_frames >= 75u && g_live_fight_frames <= 165u &&
                                     (g_live_fight_frames % 15u) == 0u))) {
            capture_top_ppm(g_live_frames);
        } else if (seq_now == 3 && vfx_tris >= 24u && s_vfx_caps < 3u &&
                   (g_live_frames - s_last_vfx_cap_frm) >= 45u) {
            capture_top_ppm(g_live_frames);
            s_vfx_caps++;
            s_last_vfx_cap_frm = g_live_frames;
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
        g_last_hp[0] = hp0;
        g_last_hp[1] = hp1;

        if (g_telemetry_enabled && (g_live_frames % 30u) == 0u) {
            FILE *tfp = fopen(BASE_SD_DIR "/live_telemetry.txt", "a");
            if (tfp != NULL) {
                ScVfxStats vst;
                sc_vfx_get_stats(&vst);
                fprintf(tfp,
                        "stg=%d frm=%lu fight=%lu seq=%d fps=%.1f ms=%.1f sim=%.1f vfx_us=%lu ot=%lu/%lu btl_us=%lu dec_us=%lu cpu=%.1f gpu=%.1f tris=%lu hp0=%d hp1=%d ki0=%d ki1=%d ndsp=%u sfx=%lu heap_pk_kib=%lu lin_free_kib=%lu\n",
                        (int)g_stage_id, (unsigned long)g_live_frames, (unsigned long)g_live_fight_frames, (int)seq,
                        g_live_fps, g_live_ms, g_live_sim_ms, (unsigned long)g_live_vfx_us,
                        (unsigned long)vst.ot_pkts, (unsigned long)vst.ot_tris,
                        (unsigned long)vst.ot_btl_us, (unsigned long)vst.ot_dec_us,
                        (double)C3D_GetProcessingTime(), (double)C3D_GetDrawingTime(),
                        (unsigned long)g_live_last_tris, (int)hp0, (int)hp1, (int)ki0, (int)ki1,
                        (unsigned)g_audio.ndsp_available, (unsigned long)g_audio.sfx_played,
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

static int32_t default_transform_target(int32_t chara_id) {
    /* Curated 1-step transform preload (0 ms GPU/audio stall on in-battle transform). */
    switch (chara_id) {
    case 1:   return 2;   /* Goku (Mid) -> Super Saiyan */
    case 29:  return 30;  /* Vegeta (Scouter) -> Great Ape */
    case 39:  return 40;  /* Trunks (Sword) -> Super Saiyan */
    case 91:  return 92;  /* Frieza 1st -> 2nd */
    case 92:  return 93;  /* Frieza 2nd -> 3rd */
    case 93:  return 94;  /* Frieza 3rd -> Final */
    case 94:  return 95;  /* Frieza Final -> Full Power */
    case 107: return 108; /* Cell Perfect -> Super Perfect */
    default:  return -1;
    }
}

static void unload_combat_assets_for_menu(void) {
    C3D_FrameSync();
    C3D_TexBind(0, NULL);
    sc_vfx_burst_release_idle();
    if (g_stage_id >= 0) {
        sc_stage_free(&g_stage);
        g_stage_id = -1;
    }
    g_tried_stage = -1;
    if (g_partner_chara >= 0) {
        sc_fighter_free(&g_partner_fighter);
        g_partner_chara = -1;
    }
    g_partner_oid = -1;
    g_pending_partner_oid = -1;
    g_pending_partner_chara = -1;
    g_pending_voice_chara[0] = -1;
    g_pending_voice_chara[1] = -1;
    for (int s = 0; s < 2; ++s) {
        if (g_loaded_chara[s] >= 0) {
            sc_fighter_free(&g_fighters[s]);
            g_loaded_chara[s] = -1;
            g_loaded_costume[s] = -1;
        }
        if (g_tf_chara[s] >= 0) {
            sc_fighter_free(&g_tf_cache[s]);
            g_tf_chara[s] = -1;
        }
        if (g_portrait_chara[s] >= 0) {
            sc_tex_pack_free(&g_portraits[s]);
            g_portrait_chara[s] = -1;
        }
        if (g_tf_portrait_chara[s] >= 0) {
            sc_tex_pack_free(&g_tf_portraits[s]);
            g_tf_portrait_chara[s] = -1;
        }
        if (g_next_portrait_chara[s] >= 0) {
            sc_tex_pack_free(&g_next_portraits[s]);
            g_next_portrait_chara[s] = -1;
        }
    }
    /* Free combat-only PCM16 audio banks (linear FCRAM) so menus don't thrash their 2D texture cache. */
    if (g_audio_ok) {
        sc_audio_stop_all(&g_audio);
        if (g_sfx_stage_id >= 0) {
            sc_audio_bank_free(&g_sfx_stage);
            g_sfx_stage_id = -1;
        }
        for (int s = 0; s < 2; ++s) {
            if (g_sfx_voice_id[s] >= 0) {
                sc_audio_bank_free(&g_sfx_voice[s]);
                g_sfx_voice_id[s] = -1;
            }
            if (g_tf_voice_id[s] >= 0) {
                sc_audio_bank_free(&g_tf_voice_cache[s]);
                g_tf_voice_id[s] = -1;
            }
        }
        /* Reload menu SFX bank (3.7 MiB) now that combat banks are freed. */
        if (!g_sfx_menu.loaded) {
            (void)sc_audio_bank_load_file(BASE_SD_DIR "/sfx_menu.scaud", &g_sfx_menu);
        }
    }
}

static int load_fighter_with_costume(int32_t chara_id, int32_t costume, ScFighterAsset *out) {
    char p_geo[128];
    char p_tex[128];
    if (costume > 0) {
        snprintf(p_geo, sizeof(p_geo), BASE_SD_DIR "/fighter_%03d_c%d.scmdl", (int)chara_id, (int)costume);
        snprintf(p_tex, sizeof(p_tex), BASE_SD_DIR "/fighter_%03d_c%d.sctex", (int)chara_id, (int)costume);
        if (sc_fighter_load(p_geo, p_tex, out)) {
            return 1;
        }
    }
    snprintf(p_geo, sizeof(p_geo), BASE_SD_DIR "/fighter_%03d.scmdl", (int)chara_id);
    snprintf(p_tex, sizeof(p_tex), BASE_SD_DIR "/fighter_%03d.sctex", (int)chara_id);
    return sc_fighter_load(p_geo, p_tex, out);
}

static int load_match_assets(const ScMatchConfig *cfg) {
    char p_geo[128];
    char p_tex[128];

    C3D_FrameSync();
    C3D_TexBind(0, NULL);

    /* Free 3.7 MiB menu SFX bank during battle to keep generous linear FCRAM headroom. */
    if (g_audio_ok && g_sfx_menu.loaded) {
        sc_audio_stop_all(&g_audio);
        sc_audio_bank_free(&g_sfx_menu);
    }

    if (g_stage_id != (int32_t)cfg->stage_id) {
        if (g_stage_id >= 0) {
            sc_stage_free(&g_stage);
            g_stage_id = -1;
        }
        snprintf(p_geo, sizeof(p_geo), BASE_SD_DIR "/stage_%02u.scstg", (unsigned)cfg->stage_id);
        snprintf(p_tex, sizeof(p_tex), BASE_SD_DIR "/stage_%02u.sctex", (unsigned)cfg->stage_id);
        if (!sc_stage_load(p_geo, p_tex, &g_stage)) {
            return 0;
        }
        g_stage_id = (int32_t)cfg->stage_id;
    }

    for (int s = 0; s < 2; ++s) {
        int32_t want = (int32_t)cfg->chara[s];
        int32_t want_costume = (int32_t)cfg->costume[s];
        if (g_loaded_chara[s] != want || g_loaded_costume[s] != want_costume) {
            if (g_tf_chara[s] == want && want_costume == 0) {
                /* Already in transform cache: O(1) swap! */
                ScFighterAsset tmp = g_fighters[s];
                int32_t prev = g_loaded_chara[s];
                g_fighters[s] = g_tf_cache[s];
                g_loaded_chara[s] = want;
                g_loaded_costume[s] = 0;
                g_tf_cache[s] = tmp;
                g_tf_chara[s] = prev;
            } else {
                if (g_loaded_chara[s] >= 0) {
                    sc_fighter_free(&g_fighters[s]);
                    g_loaded_chara[s] = -1;
                    g_loaded_costume[s] = -1;
                }
                if (!load_fighter_with_costume(want, want_costume, &g_fighters[s])) {
                    return 0;
                }
                g_loaded_chara[s] = want;
                g_loaded_costume[s] = want_costume;
            }
        }
        int32_t tf = default_transform_target(want);
        if (tf >= 0 && g_tf_chara[s] != tf) {
            if (g_tf_chara[s] >= 0) {
                sc_fighter_free(&g_tf_cache[s]);
                g_tf_chara[s] = -1;
            }
            if (load_fighter_with_costume(tf, want_costume, &g_tf_cache[s])) {
                g_tf_chara[s] = tf;
            }
        }
        load_portrait_for_side(s, want);
        load_voice_bank_for_side(s, want);
        if (tf >= 0) {
            preload_tf_portrait_for_side(s, tf);
            preload_tf_voice_for_side(s, tf);
        }
    }

    if (g_audio_ok && g_sfx_stage_id != (int32_t)cfg->stage_id) {
        char spath[128];
        snprintf(spath, sizeof(spath), BASE_SD_DIR "/sfx_stage_%02u.scaud", (unsigned)cfg->stage_id);
        ScAudioBank next_s;
        if (sc_audio_bank_load_file(spath, &next_s) == SC_OK) {
            sc_audio_stop_all(&g_audio);
            sc_audio_bank_free(&g_sfx_stage);
            g_sfx_stage = next_s;
            g_sfx_stage_id = (int32_t)cfg->stage_id;
        }
    }
    return 1;
}

static int32_t time_limit_to_bt3_setting(uint16_t seconds) {
    /* BT3 gBattleTimeLimitTbl (battle.h:182): 0=Infinite (-1), 1=60s, 2=90s, 3=180s, 4=240s, 5=45s. */
    if (seconds == 0u) return 0;
    if (seconds <= 60u) return 1;
    if (seconds <= 120u) return 2;
    if (seconds <= 180u) return 3;
    return 4;
}

static int run_live_battle(const ScMatchConfig *cfg) {
    g_live_frames = 0u;
    g_live_fight_frames = 0u;
    g_live_hook_exit_tick = 0u;
    g_live_user_quit = 0;
    sc_input_clash_mash_reset(&g_clash_mash);
    g_last_hp[0] = 40000;
    g_last_hp[1] = 40000;
    g_tried_chara[0] = g_loaded_chara[0];
    g_tried_chara[1] = g_loaded_chara[1];

    /* Draw labeled combat touch shortcut grid onto bottom framebuffer (format-safe). */
    g_drawn_touch_mask = 0xFFFFFFFFu;
    sc_input_draw_touch_grid_bottom(&g_input_cfg, 0u);
    gfxFlushBuffers();
    g_drawn_touch_mask = 0u;

    sc_vfs_clear_missing();
    sc_vfs_set_root(SIM_SD_DIR);
    sc_vfs_set_missing_hook(live_missing_hook);
    sc_bt3_set_wide_factor(1.25f);
    sc_bt3_set_heap_size(20u * 1024u * 1024u);
    sc_bt3_set_seed(0x12345678u);
    sc_bt3_set_frame_limit(0, 1);
    sc_bt3_set_frame_hook(live_frame_hook);
    sc_bt3_set_pad_hook(live_pad_hook);
    sc_bt3_set_snd_hook(live_snd_hook);
    sc_bt3_set_snd_ctrl_hook(live_snd_ctrl_hook);
    sc_bt3_set_adx_hook(live_adx_hook);

    if (setjmp(g_live_missing_jmp) != 0) {
        if (g_telemetry_enabled) {
            FILE *tfp = fopen(BASE_SD_DIR "/live_telemetry.txt", "a");
            if (tfp != NULL) {
                fprintf(tfp, "MISSING pt=%d id=%d\n", (int)g_live_missing_pt, (int)g_live_missing_id);
                fclose(tfp);
            }
        }
        sc_vfs_set_missing_hook(NULL);
        sc_bt3_set_frame_hook(NULL);
    sc_vfs_set_async(0);
        sc_bt3_set_pad_hook(NULL);
        sc_bt3_set_snd_hook(NULL);
        sc_bt3_set_snd_ctrl_hook(NULL);
        if (g_audio_ok) {
            sc_audio_stop_all(&g_audio);
        }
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

    int32_t p1_ctrl = (cfg->mode == SC_MENU_MODE_CPU_VS_CPU) ? 2 : 0;
    int32_t p2_ctrl = 2;
    int32_t cpu_lvl = CpuLevel_FromSetting(cfg->cpu_level);
    int32_t t_set = time_limit_to_bt3_setting(cfg->time_limit);

    Battle_ClearWork();
    BattleSetup_SetRule(0, 0, 8, t_set, 4, (int32_t)cfg->stage_id, 0);
    BattleSetup_SetSide(0, p1_ctrl, 0, 1, 1, 1, 0, NULL);
    BattleSetup_SetSide(1, p2_ctrl, 1, 1, 1, 1, 0, NULL);
    BattleSetup_SetMember(0, 0, (int32_t)cfg->chara[0], (int32_t)cfg->costume[0], 0, cpu_lvl, 100.0f, NULL);
    BattleSetup_SetMember(1, 0, (int32_t)cfg->chara[1], (int32_t)cfg->costume[1], 0, cpu_lvl, 100.0f, NULL);
    BattleSetup_Finish();
    Battle_Main();

    sc_vfs_set_missing_hook(NULL);
    sc_bt3_set_frame_hook(NULL);
    sc_vfs_set_async(0);
    sc_bt3_set_pad_hook(NULL);
    sc_bt3_set_snd_hook(NULL);
    sc_bt3_set_snd_ctrl_hook(NULL);
    sc_bt3_set_adx_hook(NULL);
    if (g_audio_ok) {
        sc_audio_stop_all(&g_audio);
    }
    sc_bt3_shutdown();
    return 1;
}

static void menu_snd_hook(int32_t mask, uint32_t id, uint32_t volume, uint32_t pan,
                          int32_t handle, int32_t loop) {
    if (!g_audio_ok) {
        return;
    }
    /* Exact BT3 menu bank masks (common.c:41 Snd_LoadBank(1, 0x14B), progress.c:109 Snd_LoadBankFile(2, 0x14C)):
     * 0x01 = System UI SE (sfx_sys.scaud), 0x02 = Menu/CharSel SE (sfx_menu.scaud), 0x04 = Battle Common SE. */
    const ScAudioBank *bank = NULL;
    uint32_t bank_mask = 0u;
    if ((mask & 0x01) && g_sfx_sys.loaded) {
        bank = &g_sfx_sys;
        bank_mask = 0x01u;
    } else if ((mask & 0x02) && g_sfx_menu.loaded) {
        bank = &g_sfx_menu;
        bank_mask = 0x02u;
    } else if ((mask & 0x04) && g_sfx_common.loaded) {
        bank = &g_sfx_common;
        bank_mask = 0x04u;
    }
    if (bank != NULL && bank->loaded) {
        (void)sc_audio_play_voice(&g_audio, bank, bank_mask, id,
                                  (uint8_t)volume, (uint8_t)pan, handle, loop);
    }
}

static int menu_pad_hook(int32_t socket, uint8_t data[18]) {
    if (socket != 0) {
        return 0;
    }
    ScInput3dsState in3ds;
    ScInputPs2 ps2;
    memset(&ps2, 0, sizeof(ps2));
    ps2.lx = SC_PS2_STICK_CENTER;
    ps2.ly = SC_PS2_STICK_CENTER;
    ps2.rx = SC_PS2_STICK_CENTER;
    ps2.ry = SC_PS2_STICK_CENTER;

    sc_input_poll_3ds(&in3ds);
    uint32_t k = in3ds.keys_held;
    uint32_t held = 0u;

    /* Dual-screen BT3 menu bottom UI + touch shortcuts matching the active screen. */
    int32_t cur_mode = sc_menu_bridge_get_mode();
    ScMenuBottomScreen bot_scr = SC_MENU_BOT_DUEL;
    if (cur_mode == 1) {
        bot_scr = g_sc_title_copyright_phase ? SC_MENU_BOT_PORT_INFO : SC_MENU_BOT_TITLE;
    } else if (cur_mode == 39 || cur_mode == 40) {
        bot_scr = SC_MENU_BOT_CHARSEL;
    }
    uint32_t touch_btn = 0u;
    held |= sc_input_menu_touch_ps2_mask(bot_scr,
                                         in3ds.touch_active || (k & SC_3DS_KEY_TOUCH),
                                         in3ds.touch_x, in3ds.touch_y, &touch_btn);
    sc_input_draw_menu_bottom(bot_scr, touch_btn, 0);

    /* Natural Nintendo 3DS menu controls -> PS2 BT3 menu buttons:
     * D-Pad / Circle Pad = cursor, A = Cross (confirm), B = Triangle (back/cancel),
     * X = Square, Y = Circle, L/R = L1/R1 (page/row), START/SELECT = START/SELECT. */
    if (k & SC_3DS_KEY_DUP)    held |= SC_PS2_UP;
    if (k & SC_3DS_KEY_DDOWN)  held |= SC_PS2_DOWN;
    if (k & SC_3DS_KEY_DLEFT)  held |= SC_PS2_LEFT;
    if (k & SC_3DS_KEY_DRIGHT) held |= SC_PS2_RIGHT;
    if (k & SC_3DS_KEY_A)      held |= SC_PS2_CROSS;
    if (k & SC_3DS_KEY_B)      held |= SC_PS2_TRIANGLE;
    if (k & SC_3DS_KEY_X)      held |= SC_PS2_SQUARE;
    if (k & SC_3DS_KEY_Y)      held |= SC_PS2_CIRCLE;
    if (k & SC_3DS_KEY_L)      held |= SC_PS2_L1;
    if (k & SC_3DS_KEY_R)      held |= SC_PS2_R1;
    if (k & SC_3DS_KEY_START)  held |= SC_PS2_START;
    if (k & SC_3DS_KEY_SELECT) held |= SC_PS2_SELECT;

    if (in3ds.cpad_x < -45)      held |= SC_PS2_LEFT;
    else if (in3ds.cpad_x > 45)  held |= SC_PS2_RIGHT;
    if (in3ds.cpad_y > 45)       held |= SC_PS2_UP;
    else if (in3ds.cpad_y < -45) held |= SC_PS2_DOWN;

    if (cur_mode == 38 && ((held & SC_PS2_SELECT) != 0u || (in3ds.keys_down & SC_3DS_KEY_SELECT) != 0u)) {
        g_uds_lobby_requested = 1;
        longjmp(g_menu_exit_jmp, 1);
    }

    ps2.held = held;
    sc_input_to_ps2_report(&ps2, data);
    return 1;
}

/* DS/3DS-style Local Wireless (nwm:UDS) lobby: discover nearby 3DS rooms, confirm, exchange setup & start. */
static int run_uds_lobby(ScMatchConfig *out_cfg, ScNetHandshake *out_hs) {
    size_t nf = 0u, ns = 0u;
    const ScMenuEntry *fighters = sc_menu_fighters(&nf);
    const ScMenuEntry *stages = sc_menu_stages(&ns);
    int f_idx = 0;
    int s_idx = 0;
    int mode = 0;   /* 0=role select, 1=hosting, 2=scanning/join list, 3=client connected */
    int cursor = 0;
    int client_ready = 0;
    uint16_t peer_chara_p2 = (nf > 1u) ? fighters[1].id : 1u;
    ScUdsRoomInfo rooms[SC_UDS_MAX_ROOMS];
    uint32_t room_count = 0u;
    const char *status_line = "CHOOSE HOST OR FIND NEARBY 3DS";
    int needs_scan = 0;
    u32 frame_cnt = 0u;

    memset(&g_uds_ctx, 0, sizeof(g_uds_ctx));
    g_uds_is_host = 0;

    while (aptMainLoop()) {
        hidScanInput();
        u32 down = hidKeysDown();
        u32 held = hidKeysHeld();
        touchPosition touch;
        hidTouchRead(&touch);
        int touched = (down & KEY_TOUCH) != 0u;

        if ((held & (KEY_START | KEY_SELECT)) == (KEY_START | KEY_SELECT)) {
            sc_uds_fini(&g_uds_ctx);
            return 0;
        }

        /* Fighter & Stage quick cycling */
        if (down & KEY_L) { f_idx = (f_idx + (int)nf - 1) % (int)nf; }
        if (down & KEY_R) { f_idx = (f_idx + 1) % (int)nf; }
        if (mode == 0 || mode == 1) {
            if (down & KEY_X) { s_idx = (s_idx + (int)ns - 1) % (int)ns; }
            if (down & KEY_Y) { s_idx = (s_idx + 1) % (int)ns; }
        }

        if (mode == 0) {
            if (down & (KEY_DUP | KEY_DDOWN)) {
                cursor ^= 1;
            }
            int pick = -1;
            if (down & KEY_A) {
                pick = cursor;
            } else if (touched) {
                if (touch.px >= 24 && touch.px < 296 && touch.py >= 80 && touch.py < 122) {
                    pick = 0;
                } else if (touch.px >= 24 && touch.px < 296 && touch.py >= 130 && touch.py < 172) {
                    pick = 1;
                }
            }
            if (down & KEY_B) {
                sc_uds_fini(&g_uds_ctx);
                return 0;
            }
            if (pick == 0) {
                if (sc_uds_init_host(&g_uds_ctx, "SparkingP1", SC_UDS_PASSPHRASE)) {
                    g_uds_is_host = 1;
                    mode = 1;
                    client_ready = 0;
                    status_line = "ROOM OPEN - WAITING FOR PEER";
                } else {
                    status_line = "WIFI OFF OR UDS INIT FAILED";
                }
            } else if (pick == 1) {
                g_uds_is_host = 0;
                mode = 2;
                cursor = 0;
                needs_scan = 1;
                status_line = "SCANNING NEARBY 3DS CONSOLES...";
            }
        } else if (mode == 1) {
            /* Host waiting for a nearby client to join and send ScNetClientReady */
            if (down & KEY_B) {
                sc_uds_fini(&g_uds_ctx);
                mode = 0;
                cursor = 0;
                status_line = "ROOM CLOSED";
            } else {
                uint8_t buf[32];
                size_t got = 0u;
                while (sc_uds_recv_raw(&g_uds_ctx, buf, sizeof(buf), &got)) {
                    ScNetClientReady rd;
                    if (sc_net_unpack_ready(buf, got, &rd) && rd.ready) {
                        peer_chara_p2 = rd.chara_p2;
                        client_ready = 1;
                        status_line = "RIVAL READY! PRESS A TO FIGHT";
                    }
                }
                if (!client_ready && sc_uds_host_peer_count(&g_uds_ctx) >= 2) {
                    client_ready = 1;
                    status_line = "RIVAL CONNECTED! PRESS A TO FIGHT";
                }
                if (client_ready && (down & KEY_A)) {
                    ScNetHandshake hs;
                    memset(&hs, 0, sizeof(hs));
                    hs.magic = SC_NET_HANDSHAKE_MAGIC;
                    hs.rng_seed = (uint32_t)(svcGetSystemTick() ^ 0x53433031u);
                    if (hs.rng_seed == 0u) hs.rng_seed = 0x12345678u;
                    hs.stage_id = stages[s_idx].id;
                    hs.chara[0] = fighters[f_idx].id;
                    hs.chara[1] = peer_chara_p2;
                    hs.frame_delay = SC_NET_DEFAULT_DELAY;
                    hs.protocol_ver = SC_NET_PROTOCOL_VER;
                    uint8_t wire[16];
                    sc_net_pack_handshake(&hs, wire);
                    for (int rep = 0; rep < 6; ++rep) {
                        sc_uds_send_raw(&g_uds_ctx, wire, sizeof(wire));
                        svcSleepThread(15000000LL);
                    }
                    memset(out_cfg, 0, sizeof(*out_cfg));
                    out_cfg->stage_id = hs.stage_id;
                    out_cfg->chara[0] = hs.chara[0];
                    out_cfg->chara[1] = hs.chara[1];
                    *out_hs = hs;
                    return 1;
                }
            }
        } else if (mode == 2) {
            /* Client scanning nearby 3DS consoles */
            if (needs_scan || (down & KEY_Y)) {
                needs_scan = 0;
                room_count = 0u;
                if (sc_uds_scan_rooms(rooms, SC_UDS_MAX_ROOMS, &room_count)) {
                    status_line = (room_count > 0u) ? "SELECT A ROOM AND PRESS A" : "NO NEARBY ROOMS - Y TO RESCAN";
                } else {
                    status_line = "WIFI OFF OR UDS SCAN FAILED";
                }
                if (cursor >= (int)room_count) {
                    cursor = 0;
                }
            }
            if (down & KEY_B) {
                mode = 0;
                cursor = 1;
                status_line = "CHOOSE HOST OR FIND NEARBY 3DS";
            } else if (room_count > 0u) {
                if (down & KEY_DUP)   { cursor = (cursor + (int)room_count - 1) % (int)room_count; }
                if (down & KEY_DDOWN) { cursor = (cursor + 1) % (int)room_count; }
                if (down & KEY_A) {
                    if (sc_uds_connect_room(&g_uds_ctx, &rooms[cursor].network, "SparkingP2", SC_UDS_PASSPHRASE)) {
                        mode = 3;
                        status_line = "JOINED! WAITING FOR HOST START...";
                    } else {
                        status_line = "FAILED TO JOIN - TRY RESCAN (Y)";
                    }
                }
            }
        } else {
            /* Client connected: send ScNetClientReady periodically and wait for ScNetHandshake */
            if (down & KEY_B) {
                sc_uds_fini(&g_uds_ctx);
                mode = 2;
                needs_scan = 1;
                status_line = "DISCONNECTED";
            } else {
                if ((frame_cnt % 15u) == 0u) {
                    ScNetClientReady rd;
                    rd.magic = SC_NET_READY_MAGIC;
                    rd.chara_p2 = fighters[f_idx].id;
                    rd.ready = 1u;
                    rd.protocol_ver = SC_NET_PROTOCOL_VER;
                    uint8_t wire[8];
                    sc_net_pack_ready(&rd, wire);
                    sc_uds_send_raw(&g_uds_ctx, wire, sizeof(wire));
                }
                uint8_t buf[32];
                size_t got = 0u;
                while (sc_uds_recv_raw(&g_uds_ctx, buf, sizeof(buf), &got)) {
                    ScNetHandshake hs;
                    if (sc_net_unpack_handshake(buf, got, &hs)) {
                        memset(out_cfg, 0, sizeof(*out_cfg));
                        out_cfg->stage_id = hs.stage_id;
                        out_cfg->chara[0] = hs.chara[0];
                        out_cfg->chara[1] = hs.chara[1];
                        *out_hs = hs;
                        return 1;
                    }
                }
            }
        }

        ScUdsLobbyView v;
        memset(&v, 0, sizeof(v));
        v.mode = mode;
        v.cursor = cursor;
        v.room_count = (int)room_count;
        for (uint32_t i = 0u; i < room_count && i < SC_UDS_MAX_ROOMS; ++i) {
            v.room_names[i] = rooms[i].host_name;
        }
        v.fighter_name = fighters[f_idx].name;
        v.stage_name = stages[s_idx].name;
        v.status_line = status_line;
        v.can_start = client_ready;
        sc_input_draw_uds_lobby(&v);

        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
        C3D_RenderTargetClear(g_top, C3D_CLEAR_ALL, 0x0A1C46FFu, 0);
        C3D_FrameDrawOn(g_top);
        C3D_FrameEnd(0);
        frame_cnt++;
    }
    sc_uds_fini(&g_uds_ctx);
    return 0;
}

static int32_t menu_frame_hook(int32_t vsyncs) {
    (void)vsyncs;
    sc_menu_gfx_render(g_top);
    g_menu_frames++;

    sc_menu_gfx_begin_frame();
    Dma_ResetBuffers();
    if (g_audio_ok) {
        sc_audio_tick(&g_audio, &g_sfx_common);
    }
    hidScanInput();
    if (!aptMainLoop()) {
        g_menu_user_quit = 1;
        longjmp(g_menu_exit_jmp, 1);
    }
    return 1;
}

static int g_loading_active = 0;

static int loading_pad_hook(int32_t socket, uint8_t data[18]) {
    if (socket != 0) {
        return 0;
    }
    ScInput3dsState in3ds;
    ScInputPs2 ps2;
    memset(&ps2, 0, sizeof(ps2));
    ps2.lx = SC_PS2_STICK_CENTER;
    ps2.ly = SC_PS2_STICK_CENTER;
    ps2.rx = SC_PS2_STICK_CENTER;
    ps2.ry = SC_PS2_STICK_CENTER;

    sc_input_poll_3ds(&in3ds);
    uint32_t k = in3ds.keys_held;
    uint32_t held = 0u;
    uint32_t touch_btn = 0u;
    held |= sc_input_menu_touch_ps2_mask(SC_MENU_BOT_LOADING,
                                         in3ds.touch_active || (k & SC_3DS_KEY_TOUCH),
                                         in3ds.touch_x, in3ds.touch_y, &touch_btn);
    sc_input_draw_menu_bottom(SC_MENU_BOT_LOADING, touch_btn, 0);
    /* Any face button or touch tap mashes LOAD_BUTTON (Cross = 0x200) in the interactive loading mini-games. */
    if (k & (SC_3DS_KEY_A | SC_3DS_KEY_B | SC_3DS_KEY_X | SC_3DS_KEY_Y)) {
        held |= SC_PS2_CROSS;
    }

    ps2.held = held;
    sc_input_to_ps2_report(&ps2, data);
    return 1;
}


static int32_t loading_frame_hook(int32_t vsyncs) {
    (void)vsyncs;
    sc_menu_gfx_render(g_top);
    sc_menu_gfx_begin_frame();
    Dma_ResetBuffers();
    if (g_audio_ok) {
        sc_audio_tick(&g_audio, &g_sfx_common);
    }
    hidScanInput();
    if (!aptMainLoop()) {
        g_live_user_quit = 1;
    }
    return 1;
}

void Sc_LoadingBegin(void) {
    if (g_loading_active) {
        return;
    }
    g_loading_active = 1;
    sc_input_draw_menu_bottom(SC_MENU_BOT_LOADING, 0u, 1);
    C3D_FrameRate(30.0f);
    sc_menu_gfx_set_vram_cap(0u);
    sc_menu_gfx_set_fcram_cap(1024u * 1024u);
    sc_menu_gfx_set_active(1);
    sc_menu_gfx_begin_frame();
    sc_bt3_set_menu_frame_hook(loading_frame_hook);
    sc_bt3_set_pad_hook(loading_pad_hook);
}

void Sc_LoadingEnd(void) {
    if (!g_loading_active) {
        return;
    }
    g_loading_active = 0;
    sc_bt3_set_menu_frame_hook(NULL);
    sc_bt3_set_pad_hook(live_pad_hook);
    sc_menu_gfx_set_active(0);
    sc_menu_gfx_clear_cache();
    Dma_ResetBuffers();
    /* Reveal bottom combat pad right as the 3D battle begins. */
    sc_input_draw_menu_bottom(SC_MENU_BOT_NONE, 0u, 0);
    g_drawn_touch_mask = 0xFFFFFFFFu;
    sc_input_draw_touch_grid_bottom(&g_input_cfg, 0u);
    gfxFlushBuffers();
    g_drawn_touch_mask = 0u;
}

static void run_bt3_game_loop(void) {
    sc_vfs_clear_missing();
    sc_vfs_set_root(SIM_SD_DIR);
    sc_bt3_set_wide_factor(1.25f);
    sc_bt3_set_heap_size(20u * 1024u * 1024u);
    sc_bt3_set_seed(0x12345678u);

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

    uint32_t unlocked_fighters = 0u;
    uint32_t unlocked_stages = 0u;
    sc_menu_bridge_sync_unlocks(BASE_SD_DIR, &unlocked_fighters, &unlocked_stages);
    (void)sc_menu_bridge_load_save(BASE_SD_DIR);
    sc_menu_bridge_set_boot_mode(1); /* Boot from authentic BT3 Title Screen (mode 1 -> DuelMenu). */

    if (g_telemetry_enabled) {
        FILE *tfp = fopen(BASE_SD_DIR "/live_telemetry.txt", "a");
        if (tfp != NULL) {
            fprintf(tfp, "BOOT_MENU mode=38 fighters=%lu stages=%lu\n",
                    (unsigned long)unlocked_fighters, (unsigned long)unlocked_stages);
            fclose(tfp);
        }
    }

    g_menu_user_quit = 0;
    while (aptMainLoop() && !g_menu_user_quit) {
        /* 1. Authentic BT3 Menu phase on top screen + BT3 menu-styled touch UI on bottom screen. */
        sc_input_draw_menu_bottom(SC_MENU_BOT_NONE, 0u, 0);
        unload_combat_assets_for_menu();
        C3D_FrameRate(60.0f);

        sc_vfs_clear_missing();
        sc_vfs_set_missing_hook(live_missing_hook);
        sc_bt3_set_frame_limit(0, 0);
        sc_bt3_set_frame_hook(NULL);
        sc_vfs_set_async(1);
        sc_bt3_set_menu_frame_hook(menu_frame_hook);
        sc_bt3_set_pad_hook(menu_pad_hook);
        sc_bt3_set_snd_hook(menu_snd_hook);
        sc_bt3_set_snd_ctrl_hook(live_snd_ctrl_hook);
        sc_bt3_set_adx_hook(live_adx_hook);
        sc_menu_bridge_clear_selection();

        g_menu_frames = 0u;
        sc_menu_gfx_set_font_icons(g_hud_icons.count > 0u ? &g_hud_icons : NULL, 1);
        sc_menu_gfx_set_vram_cap(3072u * 1024u);
        sc_menu_gfx_set_fcram_cap(5120u * 1024u);
        sc_menu_gfx_set_active(1);
        sc_menu_gfx_begin_frame();

        if (setjmp(g_live_missing_jmp) != 0) {
            if (g_telemetry_enabled) {
                FILE *tfp = fopen(BASE_SD_DIR "/live_telemetry.txt", "a");
                if (tfp != NULL) {
                    fprintf(tfp, "MENU_MISSING pt=%d id=%d\n",
                            (int)g_live_missing_pt, (int)g_live_missing_id);
                    fclose(tfp);
                }
            }
            sc_menu_gfx_set_active(0);
            sc_menu_gfx_clear_cache();
            sc_bt3_set_menu_frame_hook(NULL);
            sc_vfs_set_missing_hook(NULL);
            break;
        }
        g_uds_lobby_requested = 0;
        if (setjmp(g_menu_exit_jmp) != 0) {
            if (g_uds_lobby_requested) {
                if (gDuelMenu != NULL) {
                    DuelMenu_Term();
                }
            } else {
                sc_menu_gfx_set_active(0);
                sc_menu_gfx_clear_cache();
                sc_bt3_set_menu_frame_hook(NULL);
                sc_vfs_set_missing_hook(NULL);
                break;
            }
        } else {
            Progress_Main(0);
        }

        /* Free 100% of menu VRAM/FCRAM cache before loading 3D battle assets. */
        sc_vfs_set_async(0);
        sc_menu_gfx_set_vram_cap(0u);
        sc_menu_gfx_set_active(0);
        sc_menu_gfx_clear_cache();
        sc_bt3_set_menu_frame_hook(NULL);
        sc_vfs_set_missing_hook(NULL);
        Dma_ResetBuffers();
        if (g_audio_ok) {
            sc_audio_stop_all(&g_audio);
        }

        if (!aptMainLoop() || g_menu_user_quit) {
            break;
        }

        (void)sc_menu_bridge_save_prefs(BASE_SD_DIR);
        ScMatchConfig cfg;
        memset(&cfg, 0, sizeof(cfg));
        ScNetHandshake uds_hs;
        memset(&uds_hs, 0, sizeof(uds_hs));
        g_uds_active = 0;

        if (g_uds_lobby_requested) {
            g_uds_lobby_requested = 0;
            if (!run_uds_lobby(&cfg, &uds_hs)) {
                sc_menu_bridge_set_boot_mode(38);
                continue;
            }
            if (!load_match_assets(&cfg)) {
                sc_uds_fini(&g_uds_ctx);
                sc_menu_bridge_set_boot_mode(38);
                continue;
            }
            /* Configure full-screen 2P human vs human match (no split-screen) with shared PRNG seed. */
            sc_bt3_set_seed(uds_hs.rng_seed);
            Rand_SeedFloat(0.1234141f);
            Rand_Init();
            Battle_ClearWork();
            BattleSetup_SetRule(0, 0, 8, 0, 4, (int32_t)cfg.stage_id, 0);
            BattleSetup_SetSide(0, 0, 0, 1, 1, 1, 0, NULL);
            BattleSetup_SetSide(1, 0, 1, 1, 1, 1, 0, NULL);
            BattleSetup_SetMember(0, 0, (int32_t)cfg.chara[0], 0, 0, 0, 100.0f, NULL);
            BattleSetup_SetMember(1, 0, (int32_t)cfg.chara[1], 0, 0, 0, 100.0f, NULL);
            BattleSetup_Finish();

            g_uds_last_hash = 0u;
            memset(&g_uds_p1_pkt, 0, sizeof(g_uds_p1_pkt));
            memset(&g_uds_p2_pkt, 0, sizeof(g_uds_p2_pkt));
            g_uds_p1_pkt.stick_x = SC_NET_STICK_CENTER;
            g_uds_p1_pkt.stick_y = SC_NET_STICK_CENTER;
            g_uds_p2_pkt.stick_x = SC_NET_STICK_CENTER;
            g_uds_p2_pkt.stick_y = SC_NET_STICK_CENTER;
            sc_lockstep_init(&g_uds_peer, g_uds_is_host, uds_hs.frame_delay, sc_uds_as_transport(&g_uds_ctx));
            g_uds_active = 1;
        } else {
            /* 2. Load cooked 3D models/costumes/stage for what CharSel_Run wrote to BattleSetup. */
            ScMenuBattleSelection sel;
            sc_menu_bridge_get_selection(&sel);
            cfg.stage_id   = (uint16_t)(sel.stage_id >= 0 ? sel.stage_id : 0);
            cfg.chara[0]   = (uint16_t)(sel.chara[0] >= 0 ? sel.chara[0] : 0);
            cfg.chara[1]   = (uint16_t)(sel.chara[1] >= 0 ? sel.chara[1] : 1);
            cfg.costume[0] = (uint8_t)(sel.costume[0] >= 0 ? sel.costume[0] : 0);
            cfg.costume[1] = (uint8_t)(sel.costume[1] >= 0 ? sel.costume[1] : 0);

            if (!load_match_assets(&cfg)) {
                /* Return cleanly to CharSel if a selected asset is missing on SDMC. */
                sc_menu_bridge_set_boot_mode(39);
                continue;
            }
        }

        /* 3. Battle phase: Load_RunBlocking() shows the authentic interactive loading screen
         * with a clean bottom screen, then Sc_LoadingEnd() reveals the Combat Pad as battle begins. */
        C3D_FrameRate(30.0f);
        g_live_frames = 0u;
        g_live_fight_frames = 0u;
        g_live_hook_exit_tick = 0u;
        g_live_user_quit = 0;
        g_last_hp[0] = 40000;
        g_last_hp[1] = 40000;
        g_tried_chara[0] = g_loaded_chara[0];
        g_tried_chara[1] = g_loaded_chara[1];

        sc_vfs_clear_missing();
        sc_vfs_set_missing_hook(live_missing_hook);
        sc_bt3_set_frame_limit(0, 1);
        sc_bt3_set_frame_hook(live_frame_hook);
        sc_bt3_set_pad_hook(live_pad_hook);
        sc_bt3_set_snd_hook(live_snd_hook);
        sc_bt3_set_snd_ctrl_hook(live_snd_ctrl_hook);
        sc_bt3_set_adx_hook(live_adx_hook);

        g_live_prev_tick = svcGetSystemTick();

        if (g_telemetry_enabled) {
            FILE *tfp = fopen(BASE_SD_DIR "/live_telemetry.txt", "a");
            if (tfp != NULL) {
                fprintf(tfp, "BATTLE_ENTER stage=%u c0=%u c1=%u lin_free=%luK\n",
                        (unsigned)cfg.stage_id, (unsigned)cfg.chara[0], (unsigned)cfg.chara[1],
                        (unsigned long)(linearSpaceFree() >> 10));
                fclose(tfp);
            }
        }
        if (setjmp(g_live_missing_jmp) != 0) {
            if (g_loading_active) {
                Sc_LoadingEnd();
            }
            if (g_telemetry_enabled) {
                FILE *tfp = fopen(BASE_SD_DIR "/live_telemetry.txt", "a");
                if (tfp != NULL) {
                    fprintf(tfp, "BATTLE_MISSING pt=%d id=%d\n",
                            (int)g_live_missing_pt, (int)g_live_missing_id);
                    fclose(tfp);
                }
            }
            sc_menu_bridge_set_boot_mode(39);
        } else {
            Battle_Main();
        }

        sc_vfs_set_missing_hook(NULL);
        sc_bt3_set_menu_frame_hook(NULL);
        sc_bt3_set_frame_hook(NULL);
    sc_vfs_set_async(0);
        sc_bt3_set_pad_hook(NULL);
        sc_bt3_set_snd_hook(NULL);
        sc_bt3_set_snd_ctrl_hook(NULL);
        sc_bt3_set_adx_hook(NULL);
        sc_menu_gfx_set_active(0);
        sc_menu_gfx_clear_cache();
        if (g_audio_ok) {
            sc_audio_stop_all(&g_audio);
        }
        Dma_ResetBuffers();

        if (g_uds_active) {
            sc_uds_fini(&g_uds_ctx);
            g_uds_active = 0;
            sc_menu_bridge_set_boot_mode(38);
        } else if (g_live_user_quit) {
            /* START+SELECT quick-exit returns to CharSel (mode 39) rather than quitting the app. */
            sc_menu_bridge_set_boot_mode(39);
        }
    }

    sc_bt3_set_menu_frame_hook(NULL);
    sc_bt3_set_frame_hook(NULL);
    sc_vfs_set_async(0);
    sc_bt3_set_pad_hook(NULL);
    sc_bt3_set_snd_hook(NULL);
    sc_bt3_set_snd_ctrl_hook(NULL);
    sc_bt3_set_adx_hook(NULL);
    sc_bt3_shutdown();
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

            u32 tris = draw_stage_pass(&mvp_sky, &mvp_world, &view_world, 0);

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
            tris += draw_stage_pass(&mvp_sky, &mvp_world, &view_world, 1);
            last_tris = tris;
        }

        if (g_audio_ok) {
            sc_audio_tick(&g_audio, &g_sfx_common);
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
    g_hud_ok = shaders_ok ? sc_hud_init() : 0;
    Mtx_OrthoTilt(&g_hud_ortho_mtx, 0.0f, 400.0f, 240.0f, 0.0f, -1.0f, 1.0f, false);
    Mtx_OrthoTilt(&g_bt3_hud_ortho, 0.0f, 512.0f, 448.0f, 0.0f, -1.0f, 1.0f, false);
    g_portrait_vbo = (ScStageVertex *)linearAlloc(12u * sizeof(ScStageVertex));
    g_bt3_hud_vbo = (ScStageVertex *)linearAlloc(BT3_HUD_MAX_VERTS * sizeof(ScStageVertex));
    if (shaders_ok && g_bt3_hud_vbo != NULL) {
        if (sc_tex_pack_load(BASE_SD_DIR "/hud_res0.sctex", &g_hud_res[0])) {
            sc_tex_pack_set_wrap(&g_hud_res[0], GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
            if (sc_tex_pack_load(BASE_SD_DIR "/hud_res1.sctex", &g_hud_res[1])) {
                sc_tex_pack_set_wrap(&g_hud_res[1], GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
            }
            if (sc_tex_pack_load(BASE_SD_DIR "/hud_res2.sctex", &g_hud_res[2])) {
                sc_tex_pack_set_wrap(&g_hud_res[2], GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
            }
            if (sc_tex_pack_load(BASE_SD_DIR "/hud_res3.sctex", &g_hud_res[3])) {
                sc_tex_pack_set_wrap(&g_hud_res[3], GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
            }
            if (sc_tex_pack_load(BASE_SD_DIR "/hud_icons.sctex", &g_hud_icons)) {
                sc_tex_pack_set_wrap(&g_hud_icons, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
            }
            g_bt3_hud_ready = 1;
        }
    }
    sc_input_config_default(&g_input_cfg);
    g_audio_ok = sc_audio_init(&g_audio);
    if (g_audio_ok) {
        (void)sc_audio_bank_load_file(BASE_SD_DIR "/sfx_common.scaud", &g_sfx_common);
        (void)sc_audio_bank_load_file(BASE_SD_DIR "/sfx_sys.scaud", &g_sfx_sys);
        (void)sc_audio_bank_load_file(BASE_SD_DIR "/sfx_menu.scaud", &g_sfx_menu);
        (void)sc_adx_init(BASE_SD_DIR "/voices_en.scvpk");
        (void)sc_adx_add_pack(BASE_SD_DIR "/bgm.scvpk");
    }
    int menu_gfx_ok = shaders_ok ? sc_menu_gfx_init(&g_sh_stage.prog, g_sh_stage.u_mvp, -1) : 0;
    Mtx_PerspTilt(&g_proj_sky, C3D_AngleFromDegrees(55.0f), C3D_AspectRatioTop, 10.0f, 80000.0f, false);
    Mtx_PerspTilt(&g_proj_world, C3D_AngleFromDegrees(55.0f), C3D_AspectRatioTop, 1.5f, 12000.0f, false);

    /* Pace live combat to BT3's native 30 Hz simulation rate (sim+cpu ~11.4 ms < 33.3 ms). */
    C3D_FrameRate(30.0f);
    FILE *cap_fp = fopen(CAP_FLAG_PATH, "rb");
    FILE *telem_fp = fopen(TELEM_FLAG_PATH, "rb");
    if (telem_fp != NULL) {
        fclose(telem_fp);
        g_telemetry_enabled = 1;
    }
    if (cap_fp != NULL) {
        fclose(cap_fp);
        g_telemetry_enabled = 1;
        g_cap_buf = (uint8_t *)linearAlloc(400u * 240u * 3u);
        g_cap_enabled = (g_cap_buf != NULL);
        FILE *sfp = fopen(BASE_SD_DIR "/slow_sd.txt", "r");
        if (sfp != NULL) {
            unsigned kbps = 0u, open_ms = 0u;
            if (fscanf(sfp, "%u %u", &kbps, &open_ms) == 2) {
                sc_vfs_set_slow(kbps, open_ms);
            }
            fclose(sfp);
        }
    }

    int sim_ok = shaders_ok ? hydrate_sim_scdb() : 0;
    if (sim_ok) {
        if (g_telemetry_enabled) {
            FILE *tfp = fopen(BASE_SD_DIR "/live_telemetry.txt", "w");
            if (tfp != NULL) {
                fclose(tfp);
            }
        }
        g_assets_ok = 1;
    } else if (shaders_ok) {
        ScMatchConfig init_cfg;
        memset(&init_cfg, 0, sizeof(init_cfg));
        init_cfg.stage_id = 8u;
        init_cfg.chara[0] = 0u;
        init_cfg.chara[1] = 1u;
        if (!load_match_assets(&init_cfg)) {
            init_cfg.stage_id = 0u;
            g_assets_ok = load_match_assets(&init_cfg);
        } else {
            g_assets_ok = 1;
        }
    }

    u32 total_vram_kb = (g_stage.tex_pack.vram_bytes + g_fighters[0].tex_pack.vram_bytes +
                         g_fighters[1].tex_pack.vram_bytes) >> 10;
    u32 total_spill_kb = (g_stage.tex_pack.fcram_bytes + g_fighters[0].tex_pack.fcram_bytes +
                          g_fighters[1].tex_pack.fcram_bytes) >> 10;

    printf("\x1b[2J\x1b[1;1H=== 3ds-SparkingComet ===");
    if (!g_assets_ok) {
        printf("\x1b[3;1HShaders: %s  Assets: MISSING", shaders_ok ? "OK" : "FAIL");
        printf("\x1b[5;1HCook assets with tools/cooker.py:");
        printf("\x1b[6;1H  cook-all <iso> --out sdmc:/3ds/");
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
    } else if (g_cap_enabled) {
        /* Automated battle capture mode: jump straight into 1P vs CPU (infinite time). */
        ScMenuState menu;
        ScMatchConfig cfg;
        sc_menu_init(&menu);
        sc_menu_get_config(&menu, &cfg);
        cfg.chara[0] = 1u;
        cfg.chara[1] = 29u;
        cfg.stage_id = 0u;
        FILE *cmfp = fopen(BASE_SD_DIR "/cap_match.txt", "r");
        if (cmfp != NULL) {
            unsigned st = 0u, c0 = 1u, c1 = 29u;
            if (fscanf(cmfp, "%u %u %u", &st, &c0, &c1) == 3) {
                cfg.stage_id = (uint16_t)st;
                cfg.chara[0] = (uint16_t)c0;
                cfg.chara[1] = (uint16_t)c1;
            }
            fclose(cmfp);
        }
        cfg.mode = SC_MENU_MODE_TRAINING;
        cfg.time_limit = 0u;
        if (load_match_assets(&cfg)) {
            run_live_battle(&cfg);
        }
    } else if (menu_gfx_ok) {
        /* Authentic PS2 decompilation loop: DuelMenu (38) -> CharSel (39) -> Stage -> Battle_Main. */
        run_bt3_game_loop();
    } else {
        /* Emergency fallback if menu PICA200 init failed. */
        ScMenuState menu;
        sc_menu_init(&menu);
        ScMatchConfig cfg;
        sc_menu_get_config(&menu, &cfg);
        if (load_match_assets(&cfg)) {
            run_live_battle(&cfg);
        }
    }

    if (menu_gfx_ok) {
        sc_menu_gfx_fini();
    }
    if (g_cap_buf != NULL) {
        linearFree(g_cap_buf);
    }
    if (g_hud_ok) {
        sc_hud_fini();
        g_hud_ok = 0;
    }
    if (g_audio_ok) {
        sc_bt3_set_adx_hook(NULL);
        sc_adx_fini();
        sc_audio_bank_free(&g_sfx_common);
        sc_audio_bank_free(&g_sfx_sys);
        sc_audio_bank_free(&g_sfx_menu);
        sc_audio_bank_free(&g_sfx_stage);
        sc_audio_bank_free(&g_sfx_voice[0]);
        sc_audio_bank_free(&g_sfx_voice[1]);
        sc_audio_bank_free(&g_tf_voice_cache[0]);
        sc_audio_bank_free(&g_tf_voice_cache[1]);
        sc_audio_fini(&g_audio);
        g_audio_ok = 0;
    }
    sc_vfx_free();
    sc_fighter_free(&g_fighters[0]);
    sc_fighter_free(&g_fighters[1]);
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
    if (g_portrait_chara[0] >= 0) sc_tex_pack_free(&g_portraits[0]);
    if (g_portrait_chara[1] >= 0) sc_tex_pack_free(&g_portraits[1]);
    if (g_tf_portrait_chara[0] >= 0) sc_tex_pack_free(&g_tf_portraits[0]);
    if (g_tf_portrait_chara[1] >= 0) sc_tex_pack_free(&g_tf_portraits[1]);
    if (g_next_portrait_chara[0] >= 0) sc_tex_pack_free(&g_next_portraits[0]);
    if (g_next_portrait_chara[1] >= 0) sc_tex_pack_free(&g_next_portraits[1]);
    if (g_tf_chara[0] >= 0) sc_fighter_free(&g_tf_cache[0]);
    if (g_tf_chara[1] >= 0) sc_fighter_free(&g_tf_cache[1]);
    if (g_partner_chara >= 0) sc_fighter_free(&g_partner_fighter);
    sc_stage_free(&g_stage);
    free_shaders();
    C3D_RenderTargetDelete(g_top);
    C3D_Fini();
    gfxExit();
    return 0;
}
