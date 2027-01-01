#ifndef SPARKING_SC_APP_STATE_H
#define SPARKING_SC_APP_STATE_H

#include <3ds.h>
#include <citro3d.h>
#include <setjmp.h>
#include <stdint.h>

#include "bt3_platform.h"
#include "pica_assets.h"
#include "sc_audio.h"
#include "sc_input.h"
#include "sc_uds.h"

/*
 * Shared 3DS frontend context and opaque BT3 core declarations.
 * Keeps strict C11 isolation between libbt3core.a / libbt3menu.a (gnu89)
 * and the modular 3DS frontend (renderer, asset manager, battle/menu scenes).
 */

#define SC_CLEAR_COLOR      0x3C78C8FFu
#define SC_C3D_CMDBUF_BYTES (0x100000u)
#define SC_MAX_BONES        128u
#define SC_BASE_SD_DIR      "sdmc:/3ds/SparkingComet"
#define SC_SIM_SD_DIR       "sdmc:/3ds/SparkingComet/sim"
#define SC_CAP_FLAG_PATH    "sdmc:/3ds/SparkingComet/capture_frames.flag"
#define SC_TELEM_FLAG_PATH  "sdmc:/3ds/SparkingComet/telemetry.flag"

#define SC_DISPLAY_TRANSFER_FLAGS \
    (GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) | \
     GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) | \
     GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO))

/* ---- Opaque BT3 core external APIs ---- */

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
extern int32_t Battle_GetMode(void);
extern int32_t Battle_GetStage(void);
extern int32_t Battle_GetScript(void);
extern int32_t BattleReplay_IsActive(void);
extern void    BattleReplay_SetActive(int32_t active);
extern int32_t Battle_Main(void);
extern int32_t Progress_Main(int32_t arg);
extern void *gDuelMenu;
extern void *gLogo;
extern void DuelMenu_Term(void);

typedef struct ScBtlSeqView {
    int32_t state;
} ScBtlSeqView;

extern ScBtlSeqView *gBtlSeq;
extern void *gBtlCamView;
extern void BtlCam_SelectView(int32_t idx);
extern int32_t BtlCam_GetPriorityView(void);
extern int32_t DemoCam_IsActive(void);
extern void *gHud;
extern void Dma_ResetBuffers(void);
extern void Hud_Draw(void);
extern void BtlScript_UpdateView(void);
extern void PauseMenu_Draw(void);
extern int32_t BtlMenu_IsActive(void);
extern int32_t Sc_HudMatchMainFaceRes(const void *res);
extern int32_t Sc_HudMatchTeamFaceRes(const void *res);
extern int32_t Sc_HudPromptGetCueState(void);
extern void Font_FlushAll(void);
extern void Fade_DrawScreen(void);
extern void *FontIcon_GetRes(void);
extern int g_sc_title_copyright_phase;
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
extern int32_t BtlObjFlash_GetColor(void *obj, float *color, float *alpha);
extern int32_t BtlObjFade_Get(void *obj, float *out);
extern int32_t BtlCharApi_GetCostume(int32_t obj_id);
extern int32_t BtlStage_GetId(void);
extern int32_t BtlStage_IsReady(void);
extern int32_t Sc_StgObjIsBroken(uint32_t obj_idx);
extern int32_t BtlSide_GetSwitchTarget(int32_t side);
extern const void *BattleSide_GetMember(int32_t side, int32_t idx);
extern int32_t BattleSide_GetMemberCount(int32_t side);
extern int32_t BattleSide_GetMemberChara(int32_t side, int32_t idx);
extern int32_t BattleSide_GetMemberCostume(int32_t side, int32_t idx);
extern void *gBtlObjWork;
extern void BtlObjLight_GetDir(float *out);
extern void BtlObjLight_GetColor(float *out);

/* ---- Coordinate conversion: PS2 Y-down row-major -> PICA200 Y-up C3D_Mtx ---- */

static inline void sc_ps2_mtx_to_c3d(const float ps2[16], C3D_Mtx *out) {
    out->r[0] = FVec4_New( ps2[0], -ps2[4], -ps2[8],   ps2[12]);
    out->r[1] = FVec4_New(-ps2[1],  ps2[5],  ps2[9],  -ps2[13]);
    out->r[2] = FVec4_New(-ps2[2],  ps2[6],  ps2[10], -ps2[14]);
    out->r[3] = FVec4_New( ps2[3], -ps2[7], -ps2[11],  ps2[15]);
}

/* ---- Shared frontend runtime state (single owning instance in main_3ds.c) ---- */

typedef struct ScAppState {
    /* Hardware render target & showcase projections */
    C3D_RenderTarget *top_target;
    C3D_Mtx           proj_sky;
    C3D_Mtx           proj_world;
    int               assets_ok;
    int               hud_ok;
    int               is_new_3ds;
    int               high_visuals;

    /* Input configuration & bottom combat pad state */
    ScInputConfig     input_cfg;
    uint32_t          drawn_touch_mask;

    /* UDS local wireless lockstep session */
    int               uds_lobby_requested;
    int               uds_tour_pending;
    int32_t           uds_tour_id;
    int32_t           uds_tour_round;
    int32_t           uds_tour_chara[2];
    int32_t           uds_tour_stage;
    int               uds_active;
    int               uds_is_host;
    ScUdsContext      uds_ctx;
    ScLockstepPeer    uds_peer;
    ScNetInputPacket  uds_p1_pkt;
    ScNetInputPacket  uds_p2_pkt;
    uint32_t          uds_rng_seed;
    uint32_t          uds_last_hash;

    /* Scene control & diagnostics / frame capture */
    int               live_user_quit;
    int               menu_user_quit;
    int               in_menu_loop;
    int               menu_loading_active;
    uint32_t          menu_frames;
    jmp_buf           menu_exit_jmp;

    uint8_t          *cap_buf;
    int               cap_enabled;
    int               telemetry_enabled;
    u32               live_frames;
    u32               live_fight_frames;
    u64               live_prev_tick;
    u64               live_hook_exit_tick;
    float             live_sim_ms;
    u32               live_vfx_us;
    u32               live_last_tris;
    float             live_fps;
    float             live_ms;
    int32_t           last_hp[2];

    jmp_buf           live_missing_jmp;
    int32_t           live_missing_pt;
    int32_t           live_missing_id;
} ScAppState;

extern ScAppState g_sc_app;

#endif /* SPARKING_SC_APP_STATE_H */
