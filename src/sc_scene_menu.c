#include "sc_scene_menu.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sc_app_state.h"
#include "sc_asset_mgr.h"
#include "sc_input.h"
#include "sc_menu_bridge.h"
#include "sc_menu_gfx.h"
#include "sc_renderer.h"
#include "sc_scene_battle.h"
#include "sc_vfx.h"

static void apply_visuals_profile(void) {
    int high = sc_menu_bridge_resolve_high_visuals(g_sc_app.is_new_3ds);
    g_sc_app.high_visuals = high;
    sc_renderer_set_high_visuals(high);
    sc_vfx_set_high_visuals(high);
    sc_menu_gfx_set_vfx_max_dim(high ? 256u : 128u);
    sc_input_set_visuals_mode_label(high);
}

static uint32_t g_prev_duel_fx_touch = 0u;

/* ---- Character Reference 3D Model Viewer (ChrView, mode 60) ---- */
extern void *gChrView;
extern void *gBtlCamView;
extern int32_t ChrView_IsVisible(void);

static ScFighterAsset g_cv_fighter;
static int32_t        g_cv_chara = -1;
static int32_t        g_cv_costume = -1;
static ScStageAsset   g_cv_stage;
static int            g_cv_stage_loaded = 0;
static int            g_cv_stage_tried = 0;

static int chrview_is_active(void) {
    return (gChrView != NULL && ChrView_IsVisible() != 0);
}

static void chrview_release_fighter(void) {
    if (g_cv_chara >= 0) {
        if (!aptShouldClose()) {
            C3D_FrameSync();
        }
        C3D_TexBind(0, NULL);
        sc_fighter_free(&g_cv_fighter);
        memset(&g_cv_fighter, 0, sizeof(g_cv_fighter));
        g_cv_chara = -1;
        g_cv_costume = -1;
    }
}

static void chrview_release_all(void) {
    chrview_release_fighter();
    if (g_cv_stage_loaded) {
        if (!aptShouldClose()) {
            C3D_FrameSync();
        }
        C3D_TexBind(0, NULL);
        sc_stage_free(&g_cv_stage);
        memset(&g_cv_stage, 0, sizeof(g_cv_stage));
        g_cv_stage_loaded = 0;
    }
    g_cv_stage_tried = 0;
}

/* ---- Shenron / Porunga / Red Shenron 3D Summoning Scene (ShenScene, modes 70-71) ---- */
extern void *gShenScene;
extern void *gBtlScene;
extern void Sc_MainMenuUnlockShenron(void);
extern void Snd_PlaySe(uint32_t mask, int32_t id);

static ScFighterAsset g_shen_dragon;
static ScFighterAsset g_shen_balls;
static ScStageAsset   g_shen_stage;
static int32_t        g_shen_loaded_id = -1;
static int            g_shen_stage_loaded = 0;
static int            g_shen_dragon_loaded = 0;
static int            g_shen_balls_loaded = 0;

static void shen_release_all(void) {
    if (g_shen_loaded_id >= 0 || g_shen_stage_loaded || g_shen_dragon_loaded || g_shen_balls_loaded) {
        if (!aptShouldClose()) {
            C3D_FrameSync();
        }
        C3D_TexBind(0, NULL);
        if (g_shen_dragon_loaded) {
            sc_fighter_free(&g_shen_dragon);
            memset(&g_shen_dragon, 0, sizeof(g_shen_dragon));
            g_shen_dragon_loaded = 0;
        }
        if (g_shen_balls_loaded) {
            sc_fighter_free(&g_shen_balls);
            memset(&g_shen_balls, 0, sizeof(g_shen_balls));
            g_shen_balls_loaded = 0;
        }
        if (g_shen_stage_loaded) {
            sc_stage_free(&g_shen_stage);
            memset(&g_shen_stage, 0, sizeof(g_shen_stage));
            g_shen_stage_loaded = 0;
        }
        g_shen_loaded_id = -1;
        sc_menu_gfx_set_vram_cap(3072u * 1024u);
    }
}

static int shen_render_frame(void) {
    if (gShenScene == NULL) {
        if (g_shen_loaded_id >= 0 || g_shen_stage_loaded || g_shen_dragon_loaded || g_shen_balls_loaded) {
            shen_release_all();
        }
        return 0;
    }
    /* Do not render 3D ShenScene while Load_RunBlocking() is still running inside ShenScene_Init()
     * (before DemoCam_Init / Ot_Init / BtlScene_Init(8) have initialized gBtlCamView, gBtlScene, gEftVram). */
    if (g_sc_app.menu_loading_active || gBtlCamView == NULL || gBtlScene == NULL) {
        return 0;
    }

    const uint8_t *ss = (const uint8_t *)gShenScene;
    int32_t dragon = 0;
    int32_t oid_dragon = -1;
    int32_t oid_balls = -1;
    /* Offsets verified against third_party/bt3/include/battle/view_b.h (ShenScene). */
    memcpy(&oid_dragon, ss + 0x14u, sizeof(oid_dragon));
    memcpy(&oid_balls,  ss + 0x3Cu, sizeof(oid_balls));
    memcpy(&dragon,     ss + 0x7Cu, sizeof(dragon));
    if (dragon < 0 || dragon > 2) {
        dragon = 0;
    }

    if (g_shen_loaded_id != dragon) {
        shen_release_all();
        sc_menu_gfx_set_vram_cap(1536u * 1024u);
        sc_menu_gfx_clear_cache();

        static const unsigned k_dragon_obj[3] = { 0x120u, 0x121u, 0x129u };
        static const unsigned k_balls_obj[3]  = { 0x12Au, 0x12Au, 0x12Bu };
        char p_geo[128], p_tex[128];

        snprintf(p_geo, sizeof(p_geo), SC_BASE_SD_DIR "/stage_shen_%d.scstg", (int)dragon);
        snprintf(p_tex, sizeof(p_tex), SC_BASE_SD_DIR "/stage_shen_%d.sctex", (int)dragon);
        if (sc_stage_load(p_geo, p_tex, &g_shen_stage)) {
            g_shen_stage_loaded = 1;
        }
        snprintf(p_geo, sizeof(p_geo), SC_BASE_SD_DIR "/btlobj_%03x.scmdl", k_dragon_obj[dragon]);
        snprintf(p_tex, sizeof(p_tex), SC_BASE_SD_DIR "/btlobj_%03x.sctex", k_dragon_obj[dragon]);
        if (sc_fighter_load(p_geo, p_tex, &g_shen_dragon)) {
            g_shen_dragon_loaded = 1;
        }
        snprintf(p_geo, sizeof(p_geo), SC_BASE_SD_DIR "/btlobj_%03x.scmdl", k_balls_obj[dragon]);
        snprintf(p_tex, sizeof(p_tex), SC_BASE_SD_DIR "/btlobj_%03x.sctex", k_balls_obj[dragon]);
        if (sc_fighter_load(p_geo, p_tex, &g_shen_balls)) {
            g_shen_balls_loaded = 1;
        }
        g_shen_loaded_id = dragon;
    }

    C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
    C3D_RenderTargetClear(g_sc_app.top_target, C3D_CLEAR_ALL, 0x061028FFu, 0);
    C3D_FrameDrawOn(g_sc_app.top_target);

    const uint8_t *view_bytes = (const uint8_t *)gBtlCamView;
    const float *world2view = (const float *)(view_bytes + 0x040);
    float screen_dist = *(const float *)(view_bytes + 0x234);
    float aspect_y = *(const float *)(view_bytes + 0x23C);
    float fovy = 2.0f * atanf(224.0f / ((screen_dist > 1.0f ? screen_dist : 433.0f) *
                                        (aspect_y > 0.1f ? aspect_y : 1.166667f)));
    if (fovy < 0.45f) fovy = 0.45f;
    if (fovy > 1.40f) fovy = 1.40f;

    C3D_Mtx proj_sky, proj_world, view_world, view_sky, mvp_sky, mvp_world;
    Mtx_PerspTilt(&proj_sky, fovy, C3D_AspectRatioTop, 10.0f, 80000.0f, false);
    Mtx_PerspTilt(&proj_world, fovy, C3D_AspectRatioTop, 0.2f, 25000.0f, false);
    sc_ps2_mtx_to_c3d(world2view, &view_world);
    view_sky = view_world;
    view_sky.r[0].w = 0.0f;
    view_sky.r[1].w = 0.0f;
    view_sky.r[2].w = 0.0f;
    Mtx_Multiply(&mvp_sky, &proj_sky, &view_sky);
    Mtx_Multiply(&mvp_world, &proj_world, &view_world);

    if (g_shen_stage_loaded) {
        (void)sc_renderer_draw_stage_pass(&g_shen_stage, &mvp_sky, &mvp_world, &view_world, 0);
    }
    /* Disable fighter inverted-hull outline on Shenron & Dragon Balls (0.06f hull swallows 0.04-radius balls). */
    int prev_hi = sc_renderer_get_high_visuals();
    sc_renderer_set_high_visuals(0);
    if (g_shen_dragon_loaded && oid_dragon >= 0) {
        (void)sc_renderer_draw_fighter_live(&g_shen_dragon, oid_dragon, &mvp_world);
    }
    if (g_shen_balls_loaded && oid_balls >= 0) {
        (void)sc_renderer_draw_fighter_live(&g_shen_balls, oid_balls, &mvp_world);
    }
    sc_renderer_set_high_visuals(prev_hi);
    if (g_shen_stage_loaded) {
        (void)sc_renderer_draw_stage_pass(&g_shen_stage, &mvp_sky, &mvp_world, &view_world, 1);
    }

    /* Render ShenScene's BT3 BtlScene / OT VFX (view_b_d.c: BtlScene_Draw + Ot_Draw only;
     * never call sc_vfx_draw() here because ShenScene uses BtlScene_Init(8) without gEftCharSlot). */
    C3D_BindProgram(sc_renderer_stage_prog());
    C3D_SetAttrInfo(sc_renderer_stage_attr());
    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
    int u_mvp = sc_renderer_stage_u_mvp();
    (void)sc_vfx_draw_ot(sc_renderer_bt3_hud_ortho(), u_mvp);
    {
        extern void EftVram_Reset(void);
        EftVram_Reset();
    }

    sc_menu_gfx_render_overlay();

    C3D_FrameEnd(0);
    return 1;
}

/* Strong override of Sc_TourOnPvpMatchSetup for nwm:UDS multiplayer World Tournament brackets. */
int32_t Sc_TourOnPvpMatchSetup(int32_t tour_id, int32_t round_idx,
                               int32_t chara0, int32_t chara1, int32_t stage_id) {
    g_sc_app.uds_tour_pending = 1;
    g_sc_app.uds_tour_id = tour_id;
    g_sc_app.uds_tour_round = round_idx;
    g_sc_app.uds_tour_chara[0] = chara0;
    g_sc_app.uds_tour_chara[1] = chara1;
    g_sc_app.uds_tour_stage = stage_id;
    return 1; /* Force single full-screen camera (no split-screen) on 3DS. */
}

static uint8_t clamp_stick_u8(int val) {
    if (val < 0) return 0u;
    if (val > 255) return 255u;
    return (uint8_t)val;
}

static int chrview_render_frame(void) {
    if (!chrview_is_active()) {
        if (g_cv_chara >= 0) {
            chrview_release_fighter();
        }
        if (gChrView == NULL && (g_cv_stage_loaded || g_cv_stage_tried)) {
            chrview_release_all();
        }
        return 0;
    }
    if (g_sc_app.menu_loading_active || gBtlCamView == NULL) {
        return 0;
    }

    const uint8_t *cv = (const uint8_t *)gChrView;
    int32_t chara = -1;
    int32_t costume = 0;
    const uint8_t *cur_slot = NULL;
    memcpy(&chara, cv + 0x10u, sizeof(chara));
    memcpy(&costume, cv + 0x14u, sizeof(costume));
    memcpy(&cur_slot, cv + 0x3Cu, sizeof(cur_slot));
    int32_t oid = -1;
    if (cur_slot != NULL) {
        memcpy(&oid, cur_slot + 0x04u, sizeof(oid));
    }

    if (chara >= 0 && (g_cv_chara != chara || g_cv_costume != costume)) {
        chrview_release_fighter();
        /* Free transient 2D menu texture cache so ChrView 3D model + backdrop stay comfortably inside VRAM. */
        sc_menu_gfx_clear_cache();
        char p_geo[128], p_tex[128];
        int ok = 0;
        if (costume > 0) {
            snprintf(p_geo, sizeof(p_geo), SC_BASE_SD_DIR "/fighter_%03d_c%d.scmdl", (int)chara, (int)costume);
            snprintf(p_tex, sizeof(p_tex), SC_BASE_SD_DIR "/fighter_%03d_c%d.sctex", (int)chara, (int)costume);
            ok = sc_fighter_load(p_geo, p_tex, &g_cv_fighter);
        }
        if (!ok) {
            snprintf(p_geo, sizeof(p_geo), SC_BASE_SD_DIR "/fighter_%03d.scmdl", (int)chara);
            snprintf(p_tex, sizeof(p_tex), SC_BASE_SD_DIR "/fighter_%03d.sctex", (int)chara);
            ok = sc_fighter_load(p_geo, p_tex, &g_cv_fighter);
        }
        if (ok) {
            g_cv_chara = chara;
            g_cv_costume = costume;
        }
    }

    if (!g_cv_stage_tried) {
        g_cv_stage_tried = 1;
        if (sc_stage_load(SC_BASE_SD_DIR "/stage_chrview.scstg",
                          SC_BASE_SD_DIR "/stage_chrview.sctex",
                          &g_cv_stage)) {
            g_cv_stage_loaded = 1;
        }
    }

    C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
    C3D_RenderTargetClear(g_sc_app.top_target, C3D_CLEAR_ALL, 0x3884DCFFu, 0);
    C3D_FrameDrawOn(g_sc_app.top_target);

    const uint8_t *view_bytes = (const uint8_t *)gBtlCamView;
    const float *world2view = (const float *)(view_bytes + 0x040);
    float screen_dist = *(const float *)(view_bytes + 0x234);
    float aspect_y = *(const float *)(view_bytes + 0x23C);
    float fovy = 2.0f * atanf(224.0f / ((screen_dist > 1.0f ? screen_dist : 433.0f) *
                                        (aspect_y > 0.1f ? aspect_y : 1.166667f)));
    if (fovy < 0.45f) fovy = 0.45f;
    if (fovy > 1.40f) fovy = 1.40f;

    C3D_Mtx proj_sky, proj_world, view_world, view_sky, mvp_sky, mvp_world;
    Mtx_PerspTilt(&proj_sky, fovy, C3D_AspectRatioTop, 10.0f, 80000.0f, false);
    Mtx_PerspTilt(&proj_world, fovy, C3D_AspectRatioTop, 1.5f, 12000.0f, false);
    sc_ps2_mtx_to_c3d(world2view, &view_world);
    view_sky = view_world;
    view_sky.r[0].w = 0.0f;
    view_sky.r[1].w = 0.0f;
    view_sky.r[2].w = 0.0f;
    Mtx_Multiply(&mvp_sky, &proj_sky, &view_sky);
    Mtx_Multiply(&mvp_world, &proj_world, &view_world);

    if (g_cv_stage_loaded) {
        (void)sc_renderer_draw_stage_pass(&g_cv_stage, &mvp_sky, &mvp_world, &view_world, 0);
    }
    if (g_cv_chara >= 0 && oid >= 0) {
        (void)sc_renderer_draw_fighter_live(&g_cv_fighter, oid, &mvp_world);
    }
    if (g_cv_stage_loaded) {
        (void)sc_renderer_draw_stage_pass(&g_cv_stage, &mvp_sky, &mvp_world, &view_world, 1);
    }

    C3D_FrameEnd(0);
    return 1;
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
    if (g_sc_app.menu_loading_active) {
        bot_scr = SC_MENU_BOT_LOADING;
    } else if (gLogo != NULL || cur_mode == 0 || cur_mode == 2 || cur_mode == 3) {
        bot_scr = SC_MENU_BOT_PORT_INFO;
    } else if (cur_mode == 1) {
        bot_scr = g_sc_title_copyright_phase ? SC_MENU_BOT_PORT_INFO : SC_MENU_BOT_TITLE;
    } else if (cur_mode == 4) {
        bot_scr = SC_MENU_BOT_MAIN;
    } else if (cur_mode >= 6 && cur_mode <= 10) {
        bot_scr = SC_MENU_BOT_HISTORY;
    } else if (cur_mode == 44) {
        bot_scr = SC_MENU_BOT_TRAINING;
    } else if (cur_mode == 60) {
        bot_scr = chrview_is_active() ? SC_MENU_BOT_CHRVIEW : SC_MENU_BOT_CHARREF;
    } else if (cur_mode == 62) {
        bot_scr = SC_MENU_BOT_OPTIONS;
    } else if (cur_mode >= 48 && cur_mode <= 50) {
        bot_scr = SC_MENU_BOT_EVO;
    } else if (cur_mode >= 53 && cur_mode <= 56) {
        bot_scr = SC_MENU_BOT_DC;
    } else if (cur_mode == 70 || cur_mode == 71) {
        bot_scr = SC_MENU_BOT_SHENRON;
    } else if (cur_mode == 33 || cur_mode == 35) {
        bot_scr = SC_MENU_BOT_TOUR;
    } else if (cur_mode == 34 || cur_mode == 39 || cur_mode == 40 || cur_mode == 45 ||
               cur_mode == 15 || cur_mode == 18 || cur_mode == 21 ||
               cur_mode == 25 || cur_mode == 29) {
        bot_scr = SC_MENU_BOT_CHARSEL;
    } else if (cur_mode >= 13 && cur_mode <= 30) {
        bot_scr = SC_MENU_BOT_UB;
    }
    uint32_t touch_btn = 0u;
    held |= sc_input_menu_touch_ps2_mask(bot_scr,
                                         in3ds.touch_active || (k & SC_3DS_KEY_TOUCH),
                                         in3ds.touch_x, in3ds.touch_y, &touch_btn);
    if (g_sc_app.high_visuals != sc_menu_bridge_resolve_high_visuals(g_sc_app.is_new_3ds)) {
        apply_visuals_profile();
    }
    int force_bot_redraw = 0;
    if (bot_scr == SC_MENU_BOT_DUEL) {
        uint32_t fx_hit = (touch_btn & (1u << 3)) ? 1u : 0u;
        if (fx_hit && !g_prev_duel_fx_touch) {
            int next_high = g_sc_app.high_visuals ? 0 : 1;
            sc_menu_bridge_set_visuals_pref(next_high ? 2u : 1u);
            apply_visuals_profile();
            (void)sc_menu_bridge_save_prefs(SC_BASE_SD_DIR);
            force_bot_redraw = 1;
        }
        g_prev_duel_fx_touch = fx_hit;
    } else {
        g_prev_duel_fx_touch = 0u;
    }
    sc_input_draw_menu_bottom(bot_scr, touch_btn, force_bot_redraw);

    /* Natural Nintendo 3DS menu controls -> PS2 BT3 menu buttons:
     * D-Pad / Circle Pad = cursor, A = Cross (confirm), B = Triangle (back/cancel),
     * X = Square, Y = Circle, L/R = L1/R1 (page/row), START/SELECT = START/SELECT. */
    static uint32_t g_konami_suppress_keys = 0u;
    g_konami_suppress_keys &= k;
    if ((cur_mode == 1 && !g_sc_title_copyright_phase) || cur_mode == 4) {
        uint32_t prev_pos = sc_menu_bridge_konami_progress();
        int triggered = sc_menu_bridge_konami_step(in3ds.keys_down);
        if (prev_pos == 8u && sc_menu_bridge_konami_progress() == 9u) {
            /* Swallow B (TRIANGLE) after U,U,D,D,L,R,L,R so MainMenu does not cancel back to Title. */
            g_konami_suppress_keys |= SC_3DS_KEY_B;
        }
        if (triggered) {
            /* Swallow the final A (CROSS) so Title/MainMenu does not immediately activate the highlighted item. */
            g_konami_suppress_keys |= SC_3DS_KEY_A;
            (void)sc_menu_bridge_trigger_unlock_all(SC_BASE_SD_DIR);
            if (cur_mode == 4) {
                Sc_MainMenuUnlockShenron();
            }
            Snd_PlaySe(1u, 1);
        }
    } else {
        sc_menu_bridge_konami_reset();
    }

    if (k & SC_3DS_KEY_DUP)    held |= SC_PS2_UP;
    if (k & SC_3DS_KEY_DDOWN)  held |= SC_PS2_DOWN;
    if (k & SC_3DS_KEY_DLEFT)  held |= SC_PS2_LEFT;
    if (k & SC_3DS_KEY_DRIGHT) held |= SC_PS2_RIGHT;
    if ((k & SC_3DS_KEY_A) && !(g_konami_suppress_keys & SC_3DS_KEY_A)) held |= SC_PS2_CROSS;
    if (g_sc_app.menu_loading_active && (k & (SC_3DS_KEY_B | SC_3DS_KEY_X | SC_3DS_KEY_Y))) {
        held |= SC_PS2_CROSS;
    }
    if ((k & SC_3DS_KEY_B) && !(g_konami_suppress_keys & SC_3DS_KEY_B)) held |= SC_PS2_TRIANGLE;
    if (k & SC_3DS_KEY_X)      held |= SC_PS2_SQUARE;
    if (k & SC_3DS_KEY_Y)      held |= SC_PS2_CIRCLE;
    if (k & SC_3DS_KEY_L)      held |= SC_PS2_L1;
    if (k & SC_3DS_KEY_R)      held |= SC_PS2_R1;
    if (k & SC_3DS_KEY_START)  held |= SC_PS2_START;
    if (k & SC_3DS_KEY_SELECT) held |= SC_PS2_SELECT;

    if (chrview_is_active()) {
        /* 3D Model Viewer: analog Circle Pad (or D-Pad) orbits yaw/pitch (authentic PS2: no camera zoom). */
        int lx = (int)SC_PS2_STICK_CENTER;
        int ly = (int)SC_PS2_STICK_CENTER;
        if (in3ds.cpad_x < -16 || in3ds.cpad_x > 16 || in3ds.cpad_y < -16 || in3ds.cpad_y > 16) {
            lx = 128 + ((int)in3ds.cpad_x * 127) / 156;
            ly = 128 - ((int)in3ds.cpad_y * 127) / 156;
        } else {
            if (k & SC_3DS_KEY_DLEFT)  lx = 28;
            if (k & SC_3DS_KEY_DRIGHT) lx = 228;
            if (k & SC_3DS_KEY_DUP)    ly = 28;
            if (k & SC_3DS_KEY_DDOWN)  ly = 228;
        }
        ps2.lx = clamp_stick_u8(lx);
        ps2.ly = clamp_stick_u8(ly);
    } else {
        if (in3ds.cpad_x < -45)      held |= SC_PS2_LEFT;
        else if (in3ds.cpad_x > 45)  held |= SC_PS2_RIGHT;
        if (in3ds.cpad_y > 45)       held |= SC_PS2_UP;
        else if (in3ds.cpad_y < -45) held |= SC_PS2_DOWN;
    }

    if (cur_mode == 38 && ((held & SC_PS2_SELECT) != 0u || (in3ds.keys_down & SC_3DS_KEY_SELECT) != 0u)) {
        g_sc_app.uds_lobby_requested = 1;
        longjmp(g_sc_app.menu_exit_jmp, 1);
    }

    ps2.held = held;
    sc_input_to_ps2_report(&ps2, data);
    return 1;
}

static int      g_uds_bg_peer_ready = 0;
static uint16_t g_uds_bg_peer_chara = 1u;
static uint8_t  g_uds_bg_peer_costume = 0u;

static void uds_poll_peer_ready_bg(void) {
    uint8_t buf[32];
    size_t got = 0u;
    while (sc_uds_recv_raw(&g_sc_app.uds_ctx, buf, sizeof(buf), &got)) {
        ScNetClientReady rd;
        if (sc_net_unpack_ready(buf, got, &rd) && rd.ready) {
            g_uds_bg_peer_chara = rd.chara_p2;
            g_uds_bg_peer_costume = rd.costume_p2;
            g_uds_bg_peer_ready = 1;
        }
    }
}

static int32_t g_menu_cur_vsyncs = 1;

static int32_t menu_frame_hook(int32_t vsyncs) {
    int32_t want_v = (vsyncs >= 2) ? 2 : 1;
    if (want_v != g_menu_cur_vsyncs) {
        C3D_FrameRate(want_v >= 2 ? 30.0f : 60.0f);
        g_menu_cur_vsyncs = want_v;
    }
    if (!chrview_render_frame() && !shen_render_frame()) {
        sc_menu_gfx_render(g_sc_app.top_target);
    }
    g_sc_app.menu_frames++;

    sc_menu_gfx_begin_frame();
    Dma_ResetBuffers();
    sc_assets_audio_tick();
    /* Keep draining Client ready packets while Host is picking fighter & stage in CharSel. */
    if (Sc_UdsCharSelMode() == 1 && g_sc_app.uds_ctx.connected) {
        uds_poll_peer_ready_bg();
    }
    hidScanInput();
    if (!aptMainLoop()) {
        g_sc_app.menu_user_quit = 1;
        longjmp(g_sc_app.menu_exit_jmp, 1);
    }
    return 1;
}

/* Run authentic BT3 CharSel (mode 39) for UDS Host (P1+Stage) or Client (P2 only). Returns 1 on confirm, 0 on cancel. */
static int uds_run_authentic_charsel(int is_host, ScMenuBattleSelection *out_sel) {
    if (out_sel != NULL) {
        memset(out_sel, 0, sizeof(*out_sel));
    }
    sc_input_draw_menu_bottom(SC_MENU_BOT_NONE, 0u, 0);
    C3D_FrameRate(60.0f);
    g_menu_cur_vsyncs = 1;

    sc_vfs_clear_missing();
    sc_vfs_set_missing_hook(sc_scene_battle_missing_hook);
    sc_bt3_set_frame_limit(0, 0);
    sc_bt3_set_frame_hook(NULL);
    sc_vfs_set_async(1);
    sc_bt3_set_menu_frame_hook(menu_frame_hook);
    sc_bt3_set_pad_hook(menu_pad_hook);
    sc_bt3_set_snd_hook(sc_assets_menu_snd_hook);
    sc_bt3_set_snd_ctrl_hook(sc_assets_snd_ctrl_hook);
    sc_bt3_set_adx_hook(sc_assets_adx_hook);
    sc_menu_bridge_clear_selection();
    sc_menu_bridge_set_uds_charsel_mode(is_host ? 1 : 2);
    sc_menu_bridge_set_boot_mode(39);

    ScTexPack *icons = sc_renderer_hud_icons();
    sc_menu_gfx_set_font_icons((icons != NULL && icons->count > 0u) ? icons : NULL, 1);
    sc_menu_gfx_set_vram_cap(3072u * 1024u);
    sc_menu_gfx_set_fcram_cap(5120u * 1024u);
    sc_menu_gfx_set_active(1);
    sc_menu_gfx_begin_frame();

    int aborted = 0;
    if (setjmp(g_sc_app.live_missing_jmp) != 0 || setjmp(g_sc_app.menu_exit_jmp) != 0) {
        sc_menu_bridge_cleanup_progress_abort();
        aborted = 1;
    } else {
        Progress_Main(0);
    }

    sc_menu_bridge_set_uds_charsel_mode(0);
    sc_vfs_set_async(0);
    sc_menu_gfx_set_vram_cap(0u);
    sc_menu_gfx_set_active(0);
    sc_menu_gfx_clear_cache();
    sc_bt3_set_menu_frame_hook(NULL);
    sc_vfs_set_missing_hook(NULL);
    Dma_ResetBuffers();
    sc_assets_audio_stop_all();

    if (aborted || !aptMainLoop() || g_sc_app.menu_user_quit) {
        return 0;
    }
    ScMenuBattleSelection sel;
    sc_menu_bridge_get_selection(&sel);
    if (!sel.valid) {
        return 0;
    }
    if (out_sel != NULL) {
        *out_sel = sel;
    }
    return 1;
}

/* DS/3DS-style Local Wireless (nwm:UDS) lobby -> authentic BT3 CharSel/StageSel -> UDS handshake. */
int sc_scene_uds_lobby_run(ScMatchConfig *out_cfg, ScNetHandshake *out_hs) {
    int mode = 0;   /* 0=role select, 1=hosting/waiting, 2=scanning/join list, 3=post-CharSel sync */
    int cursor = 0;
    int connected_for_charsel = 0;
    ScMenuBattleSelection local_sel;
    memset(&local_sel, 0, sizeof(local_sel));
    ScUdsRoomInfo rooms[SC_UDS_MAX_ROOMS];
    uint32_t room_count = 0u;
    const char *status_line = "CHOOSE HOST OR FIND NEARBY 3DS";
    int needs_scan = 0;
    u32 frame_cnt = 0u;

    memset(&g_sc_app.uds_ctx, 0, sizeof(g_sc_app.uds_ctx));
    g_sc_app.uds_is_host = 0;
    g_uds_bg_peer_ready = 0;
    g_uds_bg_peer_chara = 1u;
    g_uds_bg_peer_costume = 0u;

    /* Phase 1: Room discovery & UDS link establishment. */
    while (aptMainLoop() && !connected_for_charsel) {
        hidScanInput();
        u32 down = hidKeysDown();
        u32 held = hidKeysHeld();
        touchPosition touch;
        hidTouchRead(&touch);
        int touched = (down & KEY_TOUCH) != 0u;

        if ((held & (KEY_START | KEY_SELECT)) == (KEY_START | KEY_SELECT)) {
            sc_uds_fini(&g_sc_app.uds_ctx);
            return 0;
        }

        if (mode == 0) {
            if (down & (KEY_DUP | KEY_DDOWN)) {
                cursor ^= 1;
            }
            int pick = -1;
            if (down & KEY_A) {
                pick = cursor;
            } else if (touched) {
                if (touch.px >= 24 && touch.px < 296 && touch.py >= 78 && touch.py < 122) {
                    pick = 0;
                } else if (touch.px >= 24 && touch.px < 296 && touch.py >= 130 && touch.py < 174) {
                    pick = 1;
                }
            }
            if (down & KEY_B) {
                sc_uds_fini(&g_sc_app.uds_ctx);
                return 0;
            }
            if (pick == 0) {
                if (sc_uds_init_host(&g_sc_app.uds_ctx, "SparkingP1", SC_UDS_PASSPHRASE)) {
                    g_sc_app.uds_is_host = 1;
                    mode = 1;
                    status_line = "ROOM OPEN - WAITING FOR PEER";
                } else {
                    status_line = "WIFI OFF OR UDS INIT FAILED";
                }
            } else if (pick == 1) {
                g_sc_app.uds_is_host = 0;
                mode = 2;
                cursor = 0;
                needs_scan = 1;
                status_line = "SCANNING NEARBY 3DS CONSOLES...";
            }
        } else if (mode == 1) {
            /* Host waiting for a nearby 3DS client to join before launching authentic CharSel */
            if (down & KEY_B) {
                sc_uds_fini(&g_sc_app.uds_ctx);
                mode = 0;
                cursor = 0;
                status_line = "ROOM CLOSED";
            } else {
                uint8_t buf[32];
                size_t got = 0u;
                while (sc_uds_recv_raw(&g_sc_app.uds_ctx, buf, sizeof(buf), &got)) {
                    ScNetClientReady rd;
                    if (sc_net_unpack_ready(buf, got, &rd)) {
                        if (rd.ready) {
                            g_uds_bg_peer_chara = rd.chara_p2;
                            g_uds_bg_peer_costume = rd.costume_p2;
                            g_uds_bg_peer_ready = 1;
                        }
                        connected_for_charsel = 1;
                    }
                }
                if (sc_uds_host_peer_count(&g_sc_app.uds_ctx) >= 2) {
                    connected_for_charsel = 1;
                }
            }
        } else {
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
                    if (sc_uds_connect_room(&g_sc_app.uds_ctx, &rooms[cursor].network, "SparkingP2", SC_UDS_PASSPHRASE)) {
                        /* Notify host we joined so both consoles enter authentic CharSel together. */
                        ScNetClientReady ping;
                        memset(&ping, 0, sizeof(ping));
                        ping.magic = SC_NET_READY_MAGIC;
                        ping.ready = 0u;
                        ping.protocol_ver = SC_NET_PROTOCOL_VER;
                        uint8_t wire[16];
                        sc_net_pack_ready(&ping, wire);
                        for (int rep = 0; rep < 3; ++rep) {
                            sc_uds_send_raw(&g_sc_app.uds_ctx, wire, sizeof(wire));
                            svcSleepThread(10000000LL);
                        }
                        connected_for_charsel = 1;
                    } else {
                        status_line = "FAILED TO JOIN - TRY RESCAN (Y)";
                    }
                }
            }
        }

        if (connected_for_charsel) {
            break;
        }

        ScUdsLobbyView v;
        memset(&v, 0, sizeof(v));
        v.mode = mode;
        v.cursor = cursor;
        v.room_count = (int)room_count;
        for (uint32_t i = 0u; i < room_count && i < SC_UDS_MAX_ROOMS; ++i) {
            v.room_names[i] = rooms[i].host_name;
        }
        v.status_line = status_line;
        v.is_host = g_sc_app.uds_is_host;
        sc_input_draw_uds_lobby(&v);

        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
        C3D_RenderTargetClear(g_sc_app.top_target, C3D_CLEAR_ALL, 0x0A1C46FFu, 0);
        C3D_FrameDrawOn(g_sc_app.top_target);
        C3D_FrameEnd(0);
    }

    if (!connected_for_charsel || !aptMainLoop()) {
        sc_uds_fini(&g_sc_app.uds_ctx);
        return 0;
    }

    /* Phase 2: Authentic BT3 CharSel (Host picks P1 + Stage + BGM; Client picks P2). */
    if (!uds_run_authentic_charsel(g_sc_app.uds_is_host, &local_sel)) {
        sc_uds_fini(&g_sc_app.uds_ctx);
        return 0;
    }

    /* Phase 3: Exchange authentic CharSel picks & RNG seed over UDS before launching battle. */
    status_line = g_sc_app.uds_is_host ? "WAITING FOR RIVAL FIGHTER..." : "SENDING PICK TO HOST...";
    frame_cnt = 0u;
    while (aptMainLoop()) {
        hidScanInput();
        u32 down = hidKeysDown();
        u32 held = hidKeysHeld();

        if ((down & KEY_B) || (held & (KEY_START | KEY_SELECT)) == (KEY_START | KEY_SELECT)) {
            sc_uds_fini(&g_sc_app.uds_ctx);
            return 0;
        }

        if (g_sc_app.uds_is_host) {
            uds_poll_peer_ready_bg();
            if (g_uds_bg_peer_ready) {
                ScNetHandshake hs;
                memset(&hs, 0, sizeof(hs));
                hs.magic = SC_NET_HANDSHAKE_MAGIC;
                hs.rng_seed = (uint32_t)(svcGetSystemTick() ^ 0x53433031u);
                if (hs.rng_seed == 0u) hs.rng_seed = 0x12345678u;
                hs.stage_id = (uint16_t)(local_sel.stage_id >= 0 ? local_sel.stage_id : 0);
                hs.chara[0] = (uint16_t)(local_sel.chara[0] >= 0 ? local_sel.chara[0] : 0);
                hs.chara[1] = g_uds_bg_peer_chara;
                hs.costume[0] = (uint8_t)(local_sel.costume[0] >= 0 ? local_sel.costume[0] : 0);
                hs.costume[1] = g_uds_bg_peer_costume;
                hs.bgm_id = (uint8_t)(local_sel.bgm_id >= 0 ? local_sel.bgm_id : 8);
                hs.frame_delay = SC_NET_DEFAULT_DELAY;
                hs.protocol_ver = SC_NET_PROTOCOL_VER;
                uint8_t wire[20];
                sc_net_pack_handshake(&hs, wire);
                for (int rep = 0; rep < 6; ++rep) {
                    sc_uds_send_raw(&g_sc_app.uds_ctx, wire, sizeof(wire));
                    svcSleepThread(15000000LL);
                }
                memset(out_cfg, 0, sizeof(*out_cfg));
                out_cfg->stage_id = hs.stage_id;
                out_cfg->chara[0] = hs.chara[0];
                out_cfg->chara[1] = hs.chara[1];
                out_cfg->costume[0] = hs.costume[0];
                out_cfg->costume[1] = hs.costume[1];
                *out_hs = hs;
                return 1;
            }
        } else {
            if ((frame_cnt % 15u) == 0u) {
                ScNetClientReady rd;
                memset(&rd, 0, sizeof(rd));
                rd.magic = SC_NET_READY_MAGIC;
                rd.chara_p2 = (uint16_t)(local_sel.chara[0] >= 0 ? local_sel.chara[0] : 1);
                rd.costume_p2 = (uint8_t)(local_sel.costume[0] >= 0 ? local_sel.costume[0] : 0);
                rd.ready = 1u;
                rd.protocol_ver = SC_NET_PROTOCOL_VER;
                uint8_t wire[16];
                sc_net_pack_ready(&rd, wire);
                sc_uds_send_raw(&g_sc_app.uds_ctx, wire, sizeof(wire));
            }
            uint8_t buf[32];
            size_t got = 0u;
            while (sc_uds_recv_raw(&g_sc_app.uds_ctx, buf, sizeof(buf), &got)) {
                ScNetHandshake hs;
                if (sc_net_unpack_handshake(buf, got, &hs)) {
                    memset(out_cfg, 0, sizeof(*out_cfg));
                    out_cfg->stage_id = hs.stage_id;
                    out_cfg->chara[0] = hs.chara[0];
                    out_cfg->chara[1] = hs.chara[1];
                    out_cfg->costume[0] = hs.costume[0];
                    out_cfg->costume[1] = hs.costume[1];
                    *out_hs = hs;
                    return 1;
                }
            }
        }

        ScUdsLobbyView v;
        memset(&v, 0, sizeof(v));
        v.mode = 3;
        v.status_line = status_line;
        v.is_host = g_sc_app.uds_is_host;
        v.peer_ready = g_uds_bg_peer_ready;
        sc_input_draw_uds_lobby(&v);

        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
        C3D_RenderTargetClear(g_sc_app.top_target, C3D_CLEAR_ALL, 0x0A1C46FFu, 0);
        C3D_FrameDrawOn(g_sc_app.top_target);
        C3D_FrameEnd(0);
        frame_cnt++;
    }
    sc_uds_fini(&g_sc_app.uds_ctx);
    return 0;
}

/* Streamlined UDS lobby for World Tournament PvP brackets (skips CharSel, keeps bracket rules). */
static int sc_scene_uds_tour_lobby_run(ScMatchConfig *io_cfg, const ScMenuBattleSelection *sel, ScNetHandshake *out_hs) {
    int mode = 0; /* 0=role select, 1=hosting, 2=scanning, 3=handshake */
    int cursor = 0;
    int connected = 0;
    ScUdsRoomInfo rooms[SC_UDS_MAX_ROOMS];
    uint32_t room_count = 0u;
    const char *status_line = "TOURNAMENT MATCH (UDS)";
    int needs_scan = 0;
    u32 frame_cnt = 0u;

    memset(&g_sc_app.uds_ctx, 0, sizeof(g_sc_app.uds_ctx));
    g_sc_app.uds_is_host = 0;

    while (aptMainLoop() && !connected) {
        hidScanInput();
        u32 down = hidKeysDown();
        u32 held = hidKeysHeld();
        touchPosition touch;
        hidTouchRead(&touch);
        int touched = (down & KEY_TOUCH) != 0u;

        if ((held & (KEY_START | KEY_SELECT)) == (KEY_START | KEY_SELECT)) {
            sc_uds_fini(&g_sc_app.uds_ctx);
            return 0;
        }
        if (mode == 0) {
            if (down & (KEY_DUP | KEY_DDOWN)) cursor ^= 1;
            int pick = -1;
            if (down & KEY_A) pick = cursor;
            else if (touched) {
                if (touch.px >= 24 && touch.px < 296 && touch.py >= 78 && touch.py < 122) pick = 0;
                else if (touch.px >= 24 && touch.px < 296 && touch.py >= 130 && touch.py < 174) pick = 1;
            }
            if (down & KEY_B) {
                sc_uds_fini(&g_sc_app.uds_ctx);
                return 0;
            }
            if (pick == 0) {
                if (sc_uds_init_host(&g_sc_app.uds_ctx, "TourP1", SC_UDS_PASSPHRASE)) {
                    g_sc_app.uds_is_host = 1;
                    mode = 1;
                    status_line = "TOUR ROOM OPEN - WAITING";
                } else {
                    status_line = "WIFI OFF OR UDS INIT FAILED";
                }
            } else if (pick == 1) {
                g_sc_app.uds_is_host = 0;
                mode = 2;
                cursor = 0;
                needs_scan = 1;
                status_line = "SCANNING FOR TOURNAMENT ROOM...";
            }
        } else if (mode == 1) {
            if (down & KEY_B) {
                sc_uds_fini(&g_sc_app.uds_ctx);
                mode = 0;
                cursor = 0;
                status_line = "TOURNAMENT MATCH (UDS)";
            } else {
                uint8_t buf[32];
                size_t got = 0u;
                while (sc_uds_recv_raw(&g_sc_app.uds_ctx, buf, sizeof(buf), &got)) {
                    ScNetClientReady rd;
                    if (sc_net_unpack_ready(buf, got, &rd)) {
                        connected = 1;
                    }
                }
                if (sc_uds_host_peer_count(&g_sc_app.uds_ctx) >= 2) {
                    connected = 1;
                }
            }
        } else {
            if (needs_scan || (down & KEY_Y)) {
                needs_scan = 0;
                room_count = 0u;
                if (sc_uds_scan_rooms(rooms, SC_UDS_MAX_ROOMS, &room_count)) {
                    status_line = (room_count > 0u) ? "SELECT ROOM AND PRESS A" : "NO ROOMS - Y TO RESCAN";
                } else {
                    status_line = "WIFI OFF OR UDS SCAN FAILED";
                }
                if (cursor >= (int)room_count) cursor = 0;
            }
            if (down & KEY_B) {
                mode = 0;
                cursor = 1;
                status_line = "TOURNAMENT MATCH (UDS)";
            } else if (room_count > 0u) {
                if (down & KEY_DUP)   cursor = (cursor + (int)room_count - 1) % (int)room_count;
                if (down & KEY_DDOWN) cursor = (cursor + 1) % (int)room_count;
                if (down & KEY_A) {
                    if (sc_uds_connect_room(&g_sc_app.uds_ctx, &rooms[cursor].network, "TourP2", SC_UDS_PASSPHRASE)) {
                        connected = 1;
                    } else {
                        status_line = "FAILED TO JOIN - Y TO RESCAN";
                    }
                }
            }
        }

        if (connected) break;

        ScUdsLobbyView v;
        memset(&v, 0, sizeof(v));
        v.mode = mode;
        v.cursor = cursor;
        v.room_count = (int)room_count;
        for (uint32_t i = 0u; i < room_count && i < SC_UDS_MAX_ROOMS; ++i) {
            v.room_names[i] = rooms[i].host_name;
        }
        v.status_line = status_line;
        v.is_host = g_sc_app.uds_is_host;
        sc_input_draw_uds_lobby(&v);

        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
        C3D_RenderTargetClear(g_sc_app.top_target, C3D_CLEAR_ALL, 0x0A1C46FFu, 0);
        C3D_FrameDrawOn(g_sc_app.top_target);
        C3D_FrameEnd(0);
    }

    if (!connected || !aptMainLoop()) {
        sc_uds_fini(&g_sc_app.uds_ctx);
        return 0;
    }

    /* Broadcast Host's bracket match setup + shared RNG seed directly (no CharSel). */
    status_line = g_sc_app.uds_is_host ? "SYNCING TOURNAMENT MATCH..." : "WAITING FOR HOST BRACKET...";
    while (aptMainLoop()) {
        hidScanInput();
        u32 down = hidKeysDown();
        u32 held = hidKeysHeld();
        if ((down & KEY_B) || (held & (KEY_START | KEY_SELECT)) == (KEY_START | KEY_SELECT)) {
            sc_uds_fini(&g_sc_app.uds_ctx);
            return 0;
        }
        if (g_sc_app.uds_is_host) {
            ScNetHandshake hs;
            memset(&hs, 0, sizeof(hs));
            hs.magic = SC_NET_HANDSHAKE_MAGIC;
            hs.rng_seed = (uint32_t)(svcGetSystemTick() ^ 0x544F5552u);
            if (hs.rng_seed == 0u) hs.rng_seed = 0x12345678u;
            hs.stage_id = io_cfg->stage_id;
            hs.chara[0] = io_cfg->chara[0];
            hs.chara[1] = io_cfg->chara[1];
            hs.costume[0] = io_cfg->costume[0];
            hs.costume[1] = io_cfg->costume[1];
            hs.bgm_id = (uint8_t)(sel->bgm_id >= 0 ? sel->bgm_id : 0x12);
            hs.frame_delay = SC_NET_DEFAULT_DELAY;
            hs.protocol_ver = SC_NET_PROTOCOL_VER;
            uint8_t wire[20];
            sc_net_pack_handshake(&hs, wire);
            for (int rep = 0; rep < 6; ++rep) {
                sc_uds_send_raw(&g_sc_app.uds_ctx, wire, sizeof(wire));
                svcSleepThread(15000000LL);
            }
            *out_hs = hs;
            return 1;
        } else {
            if ((frame_cnt % 15u) == 0u) {
                ScNetClientReady rd;
                memset(&rd, 0, sizeof(rd));
                rd.magic = SC_NET_READY_MAGIC;
                rd.ready = 1u;
                rd.protocol_ver = SC_NET_PROTOCOL_VER;
                uint8_t wire[16];
                sc_net_pack_ready(&rd, wire);
                sc_uds_send_raw(&g_sc_app.uds_ctx, wire, sizeof(wire));
            }
            uint8_t buf[32];
            size_t got = 0u;
            while (sc_uds_recv_raw(&g_sc_app.uds_ctx, buf, sizeof(buf), &got)) {
                ScNetHandshake hs;
                if (sc_net_unpack_handshake(buf, got, &hs)) {
                    io_cfg->stage_id = hs.stage_id;
                    io_cfg->chara[0] = hs.chara[0];
                    io_cfg->chara[1] = hs.chara[1];
                    io_cfg->costume[0] = hs.costume[0];
                    io_cfg->costume[1] = hs.costume[1];
                    *out_hs = hs;
                    return 1;
                }
            }
        }
        ScUdsLobbyView v;
        memset(&v, 0, sizeof(v));
        v.mode = 3;
        v.status_line = status_line;
        v.is_host = g_sc_app.uds_is_host;
        v.peer_ready = g_sc_app.uds_is_host ? 1 : 0;
        sc_input_draw_uds_lobby(&v);

        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
        C3D_RenderTargetClear(g_sc_app.top_target, C3D_CLEAR_ALL, 0x0A1C46FFu, 0);
        C3D_FrameDrawOn(g_sc_app.top_target);
        C3D_FrameEnd(0);
        frame_cnt++;
    }
    sc_uds_fini(&g_sc_app.uds_ctx);
    return 0;
}

void sc_scene_game_loop_run(void) {
    sc_input_draw_boot_loading(72u, "INITIALIZING BT3 ENGINE...");
    sc_vfs_clear_missing();
    sc_vfs_set_root(SC_SIM_SD_DIR);
    sc_bt3_set_wide_factor(1.25f);
    sc_bt3_set_heap_size(20u * 1024u * 1024u);
    /* Use live 3DS hardware clock entropy for single-player menus/battles (matching PS2 Rand_Init). */
    sc_bt3_set_seed(0u);

    Heap_Init();
    Gfx_Init();
    Snd_Init();
    File_Init();
    Common_Init();
    sc_input_draw_boot_loading(80u, "LOADING BOOT ARCHIVES...");
    Common_LoadBoot();
    Common_Reload();
    Progress_Init();
    Save_Init();
    Job_Init();
    Vu0_Init();
    /* Seed both the VU0 float RNG (randf.c) and MT19937 (rand.c) from live 3DS hardware clock. */
    {
        uint64_t tk = (uint64_t)svcGetSystemTick() ^ (uint64_t)osGetTime();
        uint32_t frac = (uint32_t)((tk ^ (tk >> 17)) & 0xFFFFFu);
        float fseed = 0.05f + ((float)frac / (float)0x100000u) * 0.90f;
        Rand_SeedFloat(fseed);
    }
    Rand_Init();
    Dma_InitBuffers();
    Dbg_Init();
    Pad_Init();
    Font_Init(1);
    FontIcon_Init();
    Fade_Init();
    PadWatch_Init();

    sc_input_draw_boot_loading(90u, "SCANNING ROSTER & STAGES...");
    sc_menu_bridge_set_save_dir(SC_BASE_SD_DIR);
    uint32_t unlocked_fighters = 0u;
    uint32_t unlocked_stages = 0u;
    sc_menu_bridge_sync_unlocks(SC_BASE_SD_DIR, &unlocked_fighters, &unlocked_stages);
    (void)sc_menu_bridge_load_save(SC_BASE_SD_DIR);
    apply_visuals_profile();
    sc_menu_bridge_set_boot_mode(1); /* Boot: FirstRun (6 logos + Opening Movie) -> Title Screen (mode 1). */
    int has_boot_sequence = 0;
    {
        FILE *lfp = fopen(SC_SIM_SD_DIR "/pzs3us1/00473.bin", "rb");
        if (lfp != NULL) {
            fclose(lfp);
            sc_menu_bridge_set_first_run(1);
            has_boot_sequence = 1;
        } else {
            FILE *vfp = fopen(SC_BASE_SD_DIR "/intro.scvid", "rb");
            if (vfp != NULL) {
                fclose(vfp);
                sc_menu_bridge_set_boot_mode(2); /* No 0x1DA logos: play Opening Movie -> Title Screen. */
                has_boot_sequence = 1;
            }
        }
    }
    sc_input_draw_boot_loading(100u, "STARTING GAME...");

    if (g_sc_app.telemetry_enabled) {
        FILE *tfp = fopen(SC_BASE_SD_DIR "/live_telemetry.txt", "a");
        if (tfp != NULL) {
            fprintf(tfp, "BOOT_MENU mode=38 fighters=%lu stages=%lu\n",
                    (unsigned long)unlocked_fighters, (unsigned long)unlocked_stages);
            fclose(tfp);
        }
    }

    g_sc_app.menu_user_quit = 0;
    int first_menu_entry = 1;
    while (aptMainLoop() && !g_sc_app.menu_user_quit) {
        /* 1. Authentic BT3 Menu phase on top screen + BT3 menu-styled touch UI on bottom screen. */
        if (first_menu_entry && has_boot_sequence) {
            sc_input_draw_menu_bottom(SC_MENU_BOT_PORT_INFO, 0u, 1);
        } else {
            sc_input_draw_menu_bottom(SC_MENU_BOT_NONE, 0u, 0);
        }
        first_menu_entry = 0;
        sc_assets_unload_combat_for_menu();
        C3D_FrameRate(60.0f);
        g_menu_cur_vsyncs = 1;

        sc_vfs_clear_missing();
        sc_vfs_set_missing_hook(sc_scene_battle_missing_hook);
        sc_bt3_set_frame_limit(0, 0);
        sc_bt3_set_frame_hook(NULL);
        sc_vfs_set_async(1);
        sc_bt3_set_menu_frame_hook(menu_frame_hook);
        sc_bt3_set_pad_hook(menu_pad_hook);
        sc_bt3_set_snd_hook(sc_assets_menu_snd_hook);
        sc_bt3_set_snd_ctrl_hook(sc_assets_snd_ctrl_hook);
        sc_bt3_set_adx_hook(sc_assets_adx_hook);
        {
            extern void SndOpt_Apply(void);
            SndOpt_Apply();
        }
        sc_menu_bridge_clear_selection();

        g_sc_app.menu_frames = 0u;
        ScTexPack *icons = sc_renderer_hud_icons();
        sc_menu_gfx_set_font_icons((icons != NULL && icons->count > 0u) ? icons : NULL, 1);
        sc_menu_gfx_set_vram_cap(3072u * 1024u);
        sc_menu_gfx_set_fcram_cap(5120u * 1024u);
        sc_menu_gfx_set_active(1);
        sc_menu_gfx_begin_frame();
        g_sc_app.in_menu_loop = 1;
        g_sc_app.menu_loading_active = 0;

        if (setjmp(g_sc_app.live_missing_jmp) != 0) {
            g_sc_app.in_menu_loop = 0;
            g_sc_app.menu_loading_active = 0;
            sc_menu_bridge_cleanup_progress_abort();
            if (g_sc_app.telemetry_enabled) {
                FILE *tfp = fopen(SC_BASE_SD_DIR "/live_telemetry.txt", "a");
                if (tfp != NULL) {
                    fprintf(tfp, "MENU_MISSING pt=%d id=%d\n",
                            (int)g_sc_app.live_missing_pt, (int)g_sc_app.live_missing_id);
                    fclose(tfp);
                }
            }
            sc_menu_gfx_set_active(0);
            chrview_release_all();
            shen_release_all();
            sc_menu_gfx_clear_cache();
            sc_bt3_set_menu_frame_hook(NULL);
            sc_vfs_set_missing_hook(NULL);
            break;
        }
        g_sc_app.uds_lobby_requested = 0;
        if (setjmp(g_sc_app.menu_exit_jmp) != 0) {
            g_sc_app.in_menu_loop = 0;
            g_sc_app.menu_loading_active = 0;
            /* Mirror Progress_Main epilogue (Snd_UnloadBank(2) + gMenuArc0..11 free) before UDS or exit. */
            sc_menu_bridge_cleanup_progress_abort();
            if (!g_sc_app.uds_lobby_requested) {
                sc_menu_gfx_set_active(0);
                chrview_release_all();
                shen_release_all();
                sc_menu_gfx_clear_cache();
                sc_bt3_set_menu_frame_hook(NULL);
                sc_vfs_set_missing_hook(NULL);
                break;
            }
        } else {
            Progress_Main(0);
        }
        g_sc_app.in_menu_loop = 0;
        g_sc_app.menu_loading_active = 0;

        /* Free 100% of menu VRAM/FCRAM cache before loading 3D battle assets or switching modes. */
        sc_vfs_set_async(0);
        sc_menu_gfx_set_vram_cap(0u);
        sc_menu_gfx_set_active(0);
        chrview_release_all();
        shen_release_all();
        sc_menu_gfx_clear_cache();
        sc_bt3_set_menu_frame_hook(NULL);
        sc_vfs_set_missing_hook(NULL);
        Dma_ResetBuffers();
        sc_assets_audio_stop_all();

        if (!aptMainLoop() || g_sc_app.menu_user_quit) {
            break;
        }

        (void)sc_menu_bridge_save_prefs(SC_BASE_SD_DIR);
        ScMatchConfig cfg;
        memset(&cfg, 0, sizeof(cfg));
        ScNetHandshake uds_hs;
        memset(&uds_hs, 0, sizeof(uds_hs));
        g_sc_app.uds_active = 0;

        volatile int was_demo = 0;
        volatile int was_story = 0;
        volatile int was_replay = 0;
        volatile int was_tour_uds = 0;
        if (g_sc_app.uds_lobby_requested) {
            g_sc_app.uds_lobby_requested = 0;
            if (!sc_scene_uds_lobby_run(&cfg, &uds_hs)) {
                sc_menu_bridge_set_boot_mode(38);
                continue;
            }
            if (!sc_assets_load_match(&cfg)) {
                sc_uds_fini(&g_sc_app.uds_ctx);
                sc_menu_bridge_set_boot_mode(38);
                continue;
            }
            /* Configure full-screen 2P human vs human match (no split-screen) with shared PRNG seed. */
            g_sc_app.uds_rng_seed = uds_hs.rng_seed;
            sc_bt3_set_seed(uds_hs.rng_seed);
            Rand_SeedFloat(0.1234141f);
            Rand_Init();
            Battle_ClearWork();
            BattleSetup_SetRule(0, 0, (int32_t)uds_hs.bgm_id, 0, 4, (int32_t)cfg.stage_id, 0);
            BattleSetup_SetSide(0, 0, 0, 1, 1, 1, 0, NULL);
            BattleSetup_SetSide(1, 0, 1, 1, 1, 1, 0, NULL);
            BattleSetup_SetMember(0, 0, (int32_t)cfg.chara[0], (int32_t)cfg.costume[0], 0, 0, 100.0f, NULL);
            BattleSetup_SetMember(1, 0, (int32_t)cfg.chara[1], (int32_t)cfg.costume[1], 0, 0, 100.0f, NULL);
            BattleSetup_Finish();

            g_sc_app.uds_last_hash = 0u;
            memset(&g_sc_app.uds_p1_pkt, 0, sizeof(g_sc_app.uds_p1_pkt));
            memset(&g_sc_app.uds_p2_pkt, 0, sizeof(g_sc_app.uds_p2_pkt));
            g_sc_app.uds_p1_pkt.stick_x = SC_NET_STICK_CENTER;
            g_sc_app.uds_p1_pkt.stick_y = SC_NET_STICK_CENTER;
            g_sc_app.uds_p2_pkt.stick_x = SC_NET_STICK_CENTER;
            g_sc_app.uds_p2_pkt.stick_y = SC_NET_STICK_CENTER;
            sc_lockstep_init(&g_sc_app.uds_peer, g_sc_app.uds_is_host, uds_hs.frame_delay,
                             sc_uds_as_transport(&g_sc_app.uds_ctx));
            g_sc_app.uds_active = 1;
        } else if (g_sc_app.uds_tour_pending) {
            g_sc_app.uds_tour_pending = 0;
            ScMenuBattleSelection sel;
            sc_menu_bridge_get_selection(&sel);
            cfg.stage_id   = (uint16_t)(sel.stage_id >= 0 ? sel.stage_id : g_sc_app.uds_tour_stage);
            cfg.chara[0]   = (uint16_t)(sel.chara[0] >= 0 ? sel.chara[0] : g_sc_app.uds_tour_chara[0]);
            cfg.chara[1]   = (uint16_t)(sel.chara[1] >= 0 ? sel.chara[1] : g_sc_app.uds_tour_chara[1]);
            cfg.costume[0] = (uint8_t)(sel.costume[0] >= 0 ? sel.costume[0] : 0);
            cfg.costume[1] = (uint8_t)(sel.costume[1] >= 0 ? sel.costume[1] : 0);
            if (!sc_scene_uds_tour_lobby_run(&cfg, &sel, &uds_hs)) {
                sc_menu_bridge_set_boot_mode(33);
                continue;
            }
            if (!sc_assets_load_match(&cfg)) {
                sc_uds_fini(&g_sc_app.uds_ctx);
                sc_menu_bridge_set_boot_mode(33);
                continue;
            }
            g_sc_app.uds_rng_seed = uds_hs.rng_seed;
            sc_bt3_set_seed(uds_hs.rng_seed);
            Rand_SeedFloat(0.1234141f);
            Rand_Init();
            /* Mirror Host's bracket match setup on Client while preserving Tournament rules (mode=4). */
            if (!g_sc_app.uds_is_host) {
                Battle_ClearWork();
                BattleSetup_SetRule(0, 4, (int32_t)uds_hs.bgm_id, 0, sel.announcer > 0 ? sel.announcer : 4,
                                    (int32_t)cfg.stage_id, 1);
                BattleSetup_SetSide(0, 0, 0, 1, 1, 1, 0, NULL);
                BattleSetup_SetSide(1, 0, 1, 1, 1, 1, 0, NULL);
                BattleSetup_SetMember(0, 0, (int32_t)cfg.chara[0], (int32_t)cfg.costume[0], 0, 0, 100.0f, NULL);
                BattleSetup_SetMember(1, 0, (int32_t)cfg.chara[1], (int32_t)cfg.costume[1], 0, 0, 100.0f, NULL);
                BattleSetup_Finish();
            }
            g_sc_app.uds_last_hash = 0u;
            memset(&g_sc_app.uds_p1_pkt, 0, sizeof(g_sc_app.uds_p1_pkt));
            memset(&g_sc_app.uds_p2_pkt, 0, sizeof(g_sc_app.uds_p2_pkt));
            g_sc_app.uds_p1_pkt.stick_x = SC_NET_STICK_CENTER;
            g_sc_app.uds_p1_pkt.stick_y = SC_NET_STICK_CENTER;
            g_sc_app.uds_p2_pkt.stick_x = SC_NET_STICK_CENTER;
            g_sc_app.uds_p2_pkt.stick_y = SC_NET_STICK_CENTER;
            sc_lockstep_init(&g_sc_app.uds_peer, g_sc_app.uds_is_host, uds_hs.frame_delay,
                             sc_uds_as_transport(&g_sc_app.uds_ctx));
            g_sc_app.uds_active = 1;
            was_tour_uds = 1;
        } else if (BattleReplay_IsActive()) {
            was_replay = 1;
            int32_t r_stage = Battle_GetStage();
            int32_t r_c0 = BattleSide_GetMemberChara(0, 0);
            int32_t r_c1 = BattleSide_GetMemberChara(1, 0);
            int32_t r_cos0 = BattleSide_GetMemberCostume(0, 0);
            int32_t r_cos1 = BattleSide_GetMemberCostume(1, 0);
            cfg.stage_id   = (uint16_t)(r_stage >= 0 ? r_stage : 0);
            cfg.chara[0]   = (uint16_t)(r_c0 >= 0 ? r_c0 : 0);
            cfg.chara[1]   = (uint16_t)(r_c1 >= 0 ? r_c1 : 1);
            cfg.costume[0] = (uint8_t)(r_cos0 >= 0 ? r_cos0 : 0);
            cfg.costume[1] = (uint8_t)(r_cos1 >= 0 ? r_cos1 : 0);
            if (!sc_assets_load_match(&cfg)) {
                BattleReplay_SetActive(0);
                sc_menu_bridge_set_boot_mode(56);
                continue;
            }
        } else if (Battle_GetScript() >= 0) {
            /* Dragon History battle: the .gsc script runs action 1000 inside Load_RunBlocking()
             * and invokes Sc_OnStoryScriptLoaded() with the exact stage & lead fighters. */
            was_story = 1;
        } else {
            /* 2. Load cooked 3D models/costumes/stage for what CharSel_Run or Demo_SetupBattle wrote. */
            ScMenuBattleSelection sel;
            sc_menu_bridge_get_selection(&sel);
            was_demo = (sel.mode == 7);
            cfg.stage_id   = (uint16_t)(sel.stage_id >= 0 ? sel.stage_id : 0);
            cfg.chara[0]   = (uint16_t)(sel.chara[0] >= 0 ? sel.chara[0] : 0);
            cfg.chara[1]   = (uint16_t)(sel.chara[1] >= 0 ? sel.chara[1] : 1);
            cfg.costume[0] = (uint8_t)(sel.costume[0] >= 0 ? sel.costume[0] : 0);
            cfg.costume[1] = (uint8_t)(sel.costume[1] >= 0 ? sel.costume[1] : 0);

            if (!sc_assets_load_match(&cfg)) {
                if (was_demo) {
                    /* Curated SD fallback when an iconic Demo_SetupBattle pairing isn't cooked locally. */
                    cfg.stage_id = 0u;
                    cfg.chara[0] = 1u;
                    cfg.chara[1] = 29u;
                    cfg.costume[0] = 0u;
                    cfg.costume[1] = 0u;
                    if (!sc_assets_load_match(&cfg)) {
                        sc_menu_bridge_set_boot_mode(1);
                        continue;
                    }
                    Battle_ClearWork();
                    BattleSetup_SetRule(0, 7, 8, 5, 4, 0, 0);
                    BattleSetup_SetSide(0, 2, 0, 1, 1, 1, 0, NULL);
                    BattleSetup_SetSide(1, 2, 1, 1, 1, 1, 0, NULL);
                    BattleSetup_SetMember(0, 0, 1, 0, 0, CpuLevel_FromSetting(2), 100.0f, NULL);
                    BattleSetup_SetMember(1, 0, 29, 0, 0, CpuLevel_FromSetting(2), 100.0f, NULL);
                    BattleSetup_Finish();
                } else {
                    /* Return cleanly to UB, Tournament, Training, or CharSel if a selected asset is missing on SDMC. */
                    int32_t cur_m = sc_menu_bridge_get_mode();
                    int32_t back_m = 39;
                    if (cur_m >= 13 && cur_m <= 30) back_m = 13;
                    else if (cur_m >= 33 && cur_m <= 35) back_m = 33;
                    else if (cur_m == 44 || cur_m == 45) {
                        sc_menu_bridge_clear_train_session();
                        back_m = 44;
                    }
                    sc_menu_bridge_set_boot_mode(back_m);
                    continue;
                }
            }
        }

        /* 3. Battle phase: Load_RunBlocking() shows the authentic interactive loading screen
         * with a clean bottom screen, then Sc_LoadingEnd() reveals the Combat Pad as battle begins. */
        C3D_FrameRate(30.0f);
        sc_scene_battle_attach_hooks();

        if (g_sc_app.telemetry_enabled) {
            FILE *tfp = fopen(SC_BASE_SD_DIR "/live_telemetry.txt", "a");
            if (tfp != NULL) {
                fprintf(tfp, "BATTLE_ENTER stage=%u c0=%u c1=%u lin_free=%luK\n",
                        (unsigned)cfg.stage_id, (unsigned)cfg.chara[0], (unsigned)cfg.chara[1],
                        (unsigned long)(linearSpaceFree() >> 10));
                fclose(tfp);
            }
        }
        if (setjmp(g_sc_app.live_missing_jmp) != 0) {
            extern void Adx_StopAll(void);
            extern void Snd_UnloadBank(uint32_t mask);
            extern void SpuHeap_Init(void);
            if (sc_scene_battle_is_loading_active()) {
                Sc_LoadingEnd();
            }
            /* longjmp skips Battle_Term(), so release battle SPU banks before Progress_Main loads bank 2. */
            Adx_StopAll();
            Snd_UnloadBank(0xFFu);
            SpuHeap_Init();
            if (g_sc_app.telemetry_enabled) {
                FILE *tfp = fopen(SC_BASE_SD_DIR "/live_telemetry.txt", "a");
                if (tfp != NULL) {
                    fprintf(tfp, "BATTLE_MISSING pt=%d id=%d\n",
                            (int)g_sc_app.live_missing_pt, (int)g_sc_app.live_missing_id);
                    fclose(tfp);
                }
            }
            int32_t cur_m = sc_menu_bridge_get_mode();
            int32_t back_m = was_replay ? 56 : (was_demo ? 1 : (was_story ? 7 : 39));
            if (was_replay) {
                BattleReplay_SetActive(0);
            } else if (!was_demo && !was_story) {
                if (cur_m >= 13 && cur_m <= 30) back_m = 13;
                else if (cur_m >= 33 && cur_m <= 35) back_m = 33;
                else if (cur_m == 44 || cur_m == 45) {
                    sc_menu_bridge_clear_train_session();
                    back_m = 44;
                }
            }
            sc_menu_bridge_set_boot_mode(back_m);
        } else {
            Battle_Main();
        }

        sc_scene_battle_detach_hooks();
        sc_menu_gfx_set_active(0);
        sc_menu_gfx_clear_cache();
        Dma_ResetBuffers();
        (void)sc_menu_bridge_save_prefs(SC_BASE_SD_DIR);

        if (g_sc_app.uds_active) {
            sc_uds_fini(&g_sc_app.uds_ctx);
            g_sc_app.uds_active = 0;
            /* Restore live hardware clock RNG when leaving deterministic UDS 2P lockstep. */
            sc_bt3_set_seed(0u);
            Rand_Init();
            /* Keep mode=35 for World Tournament brackets so the bracket advances naturally. */
            if (!was_tour_uds) {
                sc_menu_bridge_set_boot_mode(38);
            }
        } else if (was_replay) {
            BattleReplay_SetActive(0);
            sc_menu_bridge_set_boot_mode(56);
        } else {
            /* Clear active flag when leaving a match after previewing a replay via result id 0x18,
             * preserving gBattleReplay.setup/data so ReplayMenu can still save it. */
            if (BattleReplay_IsActive()) {
                BattleReplay_SetActive(0);
            }
            if (was_demo) {
                /* Attract Demo always returns to Title Screen (mode 1). */
                sc_menu_bridge_set_boot_mode(1);
            } else if (g_sc_app.live_user_quit) {
                /* START+SELECT quick-exit returns to the active mode's select screen rather than quitting the app. */
                int32_t cur_m = sc_menu_bridge_get_mode();
                int32_t back_m = was_story ? 7 : 39;
                if (!was_story) {
                    if (cur_m == 16) back_m = 14;       /* Mission 100 list */
                    else if (cur_m == 19) back_m = 17;  /* Survival select */
                    else if (cur_m == 23) back_m = 20;  /* Sim Dragon top */
                    else if (cur_m == 27) back_m = 26;  /* Ranking ladder */
                    else if (cur_m == 30) back_m = 28;  /* Ultimate Battle Z courses */
                    else if (cur_m >= 13 && cur_m <= 30) back_m = 13;
                    else if (cur_m >= 33 && cur_m <= 35) back_m = 33;
                    else if (cur_m == 44 || cur_m == 45) {
                        sc_menu_bridge_clear_train_session();
                        back_m = 44;
                    }
                }
                sc_menu_bridge_set_boot_mode(back_m);
            }
        }
    }

    sc_scene_battle_detach_hooks();
    sc_bt3_shutdown();
}

/* Fallback showcase (Phase 1 / missing sim) */
void sc_scene_showcase_run(void) {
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
        C3D_RenderTargetClear(g_sc_app.top_target, C3D_CLEAR_ALL, SC_CLEAR_COLOR, 0);
        C3D_FrameDrawOn(g_sc_app.top_target);

        if (g_sc_app.assets_ok) {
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
            Mtx_Multiply(&mvp_sky, &g_sc_app.proj_sky, &view_sky);
            Mtx_Multiply(&mvp_world, &g_sc_app.proj_world, &view_world);

            ScStageAsset *stage = sc_assets_stage();
            u32 tris = sc_renderer_draw_stage_pass(stage, &mvp_sky, &mvp_world, &view_world, 0);

            C3D_Mtx m0, m1, mvp0, mvp1;
            Mtx_Identity(&m0);
            Mtx_Translate(&m0, -14.0f, 0.0f, 0.0f, true);
            Mtx_RotateY(&m0, C3D_AngleFromDegrees(90.0f), true);
            Mtx_Multiply(&mvp0, &mvp_world, &m0);
            tris += sc_renderer_draw_fighter_idle(sc_assets_fighter(0), &mvp0, anim_t);

            Mtx_Identity(&m1);
            Mtx_Translate(&m1, 14.0f, 0.0f, 0.0f, true);
            Mtx_RotateY(&m1, C3D_AngleFromDegrees(-90.0f), true);
            Mtx_Multiply(&mvp1, &mvp_world, &m1);
            tris += sc_renderer_draw_fighter_idle(sc_assets_fighter(1), &mvp1, anim_t + 1.5f);
            tris += sc_renderer_draw_stage_pass(stage, &mvp_sky, &mvp_world, &view_world, 1);
            last_tris = tris;
        }

        sc_assets_audio_tick();

        C3D_FrameEnd(0);
        frames++;
        if (g_sc_app.assets_ok && (frames % 15u) == 0u) {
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
