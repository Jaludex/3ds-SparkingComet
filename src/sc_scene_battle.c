#include "sc_scene_battle.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "sc_app_state.h"
#include "sc_asset_mgr.h"
#include "sc_hud.h"
#include "sc_input.h"
#include "sc_menu_gfx.h"
#include "sc_renderer.h"
#include "sc_vfx.h"

static int g_loading_active = 0;
static int g_loading_in_menu = 0;
static int g_uds_desync_logged = 0;
static ScClashMashState g_clash_mash;

/* RAM-buffered fine telemetry (flushed only on battle exit so SD FAT32 I/O never stutters combat). */
#define SC_TELEM_BUF_CAP 65536u
static char   g_telem_buf[SC_TELEM_BUF_CAP];
static size_t g_telem_len = 0u;

typedef struct ScTelemWindow {
    u64      prev_enter_tick;
    float    max_frm_ms;
    float    max_sim_ms;
    float    max_hs_ms;
    float    max_cpu_ms;
    float    max_gpu_ms;
    uint32_t max_vfx_us;
    uint32_t max_dec_us;
    uint32_t max_ot_pkts;
    uint32_t sum_io_kb;
    uint32_t drop_cnt;
    uint32_t spike_logs;
} ScTelemWindow;

static ScTelemWindow g_tw;

static void telem_flush_to_sd(void) {
    if (g_telem_len == 0u) {
        return;
    }
    FILE *tfp = fopen(SC_BASE_SD_DIR "/live_telemetry.txt", "a");
    if (tfp != NULL) {
        fwrite(g_telem_buf, 1u, g_telem_len, tfp);
        fclose(tfp);
    }
    g_telem_len = 0u;
}

static void telem_append_line(const char *line, size_t len) {
    if (line == NULL || len == 0u) {
        return;
    }
    /* Keep RAM buffer strictly in-memory during combat; drop tail if a marathon match exceeds 64 KiB. */
    if (g_telem_len + len < SC_TELEM_BUF_CAP) {
        memcpy(g_telem_buf + g_telem_len, line, len);
        g_telem_len += len;
    }
}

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

static void map_pause_menu_input(const ScInput3dsState *in3ds, ScInputPs2 *out_ps2) {
    memset(out_ps2, 0, sizeof(*out_ps2));
    out_ps2->lx = SC_PS2_STICK_CENTER;
    out_ps2->ly = SC_PS2_STICK_CENTER;
    out_ps2->rx = SC_PS2_STICK_CENTER;
    out_ps2->ry = SC_PS2_STICK_CENTER;
    uint32_t k = in3ds->keys_held;
    uint32_t held = 0u;
    uint32_t btn_mask = 0u;
    held |= sc_input_menu_touch_ps2_mask(SC_MENU_BOT_PAUSE,
                                         in3ds->touch_active || (k & SC_3DS_KEY_TOUCH),
                                         in3ds->touch_x, in3ds->touch_y, &btn_mask);
    sc_input_draw_menu_bottom(SC_MENU_BOT_PAUSE, btn_mask, 0);
    /* Force full combat-pad redraw once Pause closes. */
    g_sc_app.drawn_touch_mask = 0xFFFFFFFFu;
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
    if (in3ds->cpad_x < -45)      held |= SC_PS2_LEFT;
    else if (in3ds->cpad_x > 45)  held |= SC_PS2_RIGHT;
    if (in3ds->cpad_y > 45)       held |= SC_PS2_UP;
    else if (in3ds->cpad_y < -45) held |= SC_PS2_DOWN;
    out_ps2->held = held;
}

static int live_pad_hook(int32_t socket, uint8_t data[18]) {
    if (g_sc_app.uds_active) {
        if (g_sc_app.live_user_quit) {
            if (socket != 0 && socket != 1) {
                return 0;
            }
            ScNetInputPacket neutral;
            memset(&neutral, 0, sizeof(neutral));
            neutral.stick_x = SC_NET_STICK_CENTER;
            neutral.stick_y = SC_NET_STICK_CENTER;
            pack_net_pkt_to_ps2(&neutral, data);
            return 1;
        }
        if (socket == 1) {
            pack_net_pkt_to_ps2(&g_sc_app.uds_p2_pkt, data);
            return 1;
        }
        if (socket != 0) {
            return 0;
        }
        ScInput3dsState in3ds;
        ScInputPs2 ps2;
        sc_input_poll_3ds(&in3ds);

        int32_t seq_now = (gBtlSeq != NULL) ? gBtlSeq->state : -1;
        if (BtlMenu_IsActive() || seq_now == 6) {
            /* Forward Pause/Result inputs over lockstep so both consoles pause/navigate together. */
            map_pause_menu_input(&in3ds, &ps2);
        } else {
            sc_input_map_3ds_to_ps2(&in3ds, &g_sc_app.input_cfg, &ps2);
            if (gBtlSeq != NULL && gBtlSeq->state < 2 && (in3ds.keys_held & SC_3DS_KEY_B)) {
                ps2.held |= SC_PS2_START;
            }

            /* Keep combat pad responsive on the local console's own fighter (P1 on host, P2 on client). */
            int local_side = g_sc_app.uds_is_host ? 0 : 1;
            int clash_now = is_side_in_clash(local_side);
            sc_input_apply_clash_mash(&g_clash_mash, clash_now, (in3ds.keys_held & SC_3DS_KEY_A) != 0u, &ps2);
            uint32_t ready_mask = (1u << SC_TOUCH_SWITCH) | (1u << SC_TOUCH_DESCEND) | (1u << SC_TOUCH_SEARCH);
            int max_power = 0;
            if (gBtlSeq != NULL && gBtlSeq->state == 3) {
                int32_t blast = BtlSide_GetBlast(local_side);
                int32_t stock = (blast > 0) ? (blast / 100000) : 0;
                max_power = clash_now ? 2 : (BtlSide_IsPoweredUp(local_side) != 0);
                if (stock >= 1 && sc_assets_default_transform_target(sc_assets_loaded_chara(local_side)) >= 0) {
                    ready_mask |= (1u << SC_TOUCH_TRANSFORM);
                }
            }
            uint32_t draw_key = (ps2.touch_zones_mask & 0xFFu) |
                                ((ready_mask & 0xFFu) << 8u) |
                                ((uint32_t)(max_power & 0x3) << 16u);
            if (draw_key != g_sc_app.drawn_touch_mask) {
                int full = (g_sc_app.drawn_touch_mask == 0xFFFFFFFFu) ? 1 : 0;
                if (full) {
                    sc_input_draw_menu_bottom(SC_MENU_BOT_NONE, 0u, 0);
                }
                sc_input_draw_touch_grid_bottom_ex(&g_sc_app.input_cfg, ps2.touch_zones_mask, ready_mask, max_power, full);
                gfxFlushBuffers();
                g_sc_app.drawn_touch_mask = draw_key;
            }
        }

        sc_lockstep_submit_local(&g_sc_app.uds_peer, (uint16_t)(ps2.held & 0xFFFFu),
                                 ps2.lx, ps2.ly, g_sc_app.uds_last_hash);

        ScNetInputPacket local_pkt;
        ScNetInputPacket remote_pkt;
        memset(&local_pkt, 0, sizeof(local_pkt));
        memset(&remote_pkt, 0, sizeof(remote_pkt));
        local_pkt.stick_x = SC_NET_STICK_CENTER;
        local_pkt.stick_y = SC_NET_STICK_CENTER;
        remote_pkt.stick_x = SC_NET_STICK_CENTER;
        remote_pkt.stick_y = SC_NET_STICK_CENTER;

        /* Allow extra headroom on frame 0 so faster New 3DS waits for Old 3DS Load_RunBlocking(). */
        u64 wait_limit_ms = (g_sc_app.uds_peer.next_exec_frame == 0u) ? 20000u : 5000u;
        u64 wait_start = svcGetSystemTick();
        u64 last_retx = wait_start;
        while (!sc_lockstep_try_consume(&g_sc_app.uds_peer, &local_pkt, &remote_pkt)) {
            sc_lockstep_poll_remote(&g_sc_app.uds_peer);
            u64 now = svcGetSystemTick();
            if ((now - last_retx) >= (u64)CPU_TICKS_PER_MSEC * 12u) {
                sc_lockstep_retransmit_pending(&g_sc_app.uds_peer);
                last_retx = now;
            }
            hidScanInput();
            u32 hk = hidKeysHeld();
            if (!aptMainLoop() || (hk & (KEY_START | KEY_SELECT)) == (KEY_START | KEY_SELECT) ||
                (now - wait_start) > (u64)CPU_TICKS_PER_MSEC * wait_limit_ms) {
                g_sc_app.live_user_quit = 1;
                break;
            }
            svcSleepThread(500000LL);
        }

        if (g_sc_app.uds_is_host) {
            g_sc_app.uds_p1_pkt = local_pkt;
            g_sc_app.uds_p2_pkt = remote_pkt;
        } else {
            g_sc_app.uds_p1_pkt = remote_pkt;
            g_sc_app.uds_p2_pkt = local_pkt;
        }
        pack_net_pkt_to_ps2(&g_sc_app.uds_p1_pkt, data);
        return 1;
    }

    if (socket != 0) {
        return 0;
    }
    ScInput3dsState in3ds;
    ScInputPs2 ps2;
    sc_input_poll_3ds(&in3ds);

    /* Attract Demo (mode 7): show demo banner on bottom screen and exit to Title on any face button / touch. */
    if (Battle_GetMode() == 7) {
        memset(&ps2, 0, sizeof(ps2));
        ps2.lx = SC_PS2_STICK_CENTER;
        ps2.ly = SC_PS2_STICK_CENTER;
        ps2.rx = SC_PS2_STICK_CENTER;
        ps2.ry = SC_PS2_STICK_CENTER;
        uint32_t k = in3ds.keys_held;
        uint32_t btn_mask = 0u;
        uint32_t held = sc_input_menu_touch_ps2_mask(SC_MENU_BOT_DEMO,
                                                     in3ds.touch_active || (k & SC_3DS_KEY_TOUCH),
                                                     in3ds.touch_x, in3ds.touch_y, &btn_mask);
        sc_input_draw_menu_bottom(SC_MENU_BOT_DEMO, btn_mask, 0);
        g_sc_app.drawn_touch_mask = 0xFFFFFFFFu;
        if (k & (SC_3DS_KEY_START | SC_3DS_KEY_A | SC_3DS_KEY_B | SC_3DS_KEY_X | SC_3DS_KEY_Y)) {
            held |= SC_PS2_START;
        }
        ps2.held = held;
        sc_input_to_ps2_report(&ps2, data);
        return 1;
    }

    /* When in-battle Pause Menu or Post-Battle Result Menu is open, use natural 3DS menu buttons
     * (D-Pad/Circle Pad = cursor, A = Cross confirm, B = Triangle back, START = toggle pause)
     * and show the BT3 menu-styled bottom touch buttons. */
    int32_t seq_now = (gBtlSeq != NULL) ? gBtlSeq->state : -1;
    if (BtlMenu_IsActive() || seq_now == 6) {
        map_pause_menu_input(&in3ds, &ps2);
        sc_input_to_ps2_report(&ps2, data);
        return 1;
    }

    sc_input_map_3ds_to_ps2(&in3ds, &g_sc_app.input_cfg, &ps2);

    /* Forward PAD_START on B during stage/character intro so B skips intro cleanly. */
    if (gBtlSeq != NULL && gBtlSeq->state < 2 &&
        ((in3ds.keys_held & SC_3DS_KEY_B) || (g_sc_app.cap_enabled && (g_sc_app.live_frames & 1u) != 0u))) {
        ps2.held |= SC_PS2_START;
    }
    /* In automated capture mode: on Namek (stage 2) fly up to verify ocean surface, else fire Kamehameha. */
    if (g_sc_app.cap_enabled && gBtlSeq != NULL && gBtlSeq->state == 3) {
        if (sc_assets_stage_id() == 2) {
            if (g_sc_app.live_fight_frames >= 5u && g_sc_app.live_fight_frames <= 70u) {
                ps2.held |= SC_PS2_R1;
                ps2.lx = 0u; /* Strafe left toward the ocean bay while ascending */
            }
        } else if (g_sc_app.live_fight_frames >= 5u && g_sc_app.live_fight_frames <= 75u) {
            ps2.held |= SC_PS2_L2;
            if (g_sc_app.live_fight_frames >= 66u && g_sc_app.live_fight_frames <= 72u) {
                ps2.held |= SC_PS2_TRIANGLE;
            }
        }
    }

    /* Compute reactive combat-pad readiness (Transform/Switch/MAX POWER/Clash/Story R3 Event). */
    int clash_now = is_side_in_clash(0);
    sc_input_apply_clash_mash(&g_clash_mash, clash_now, (in3ds.keys_held & SC_3DS_KEY_A) != 0u, &ps2);
    uint32_t ready_mask = (1u << SC_TOUCH_SWITCH) | (1u << SC_TOUCH_DESCEND) | (1u << SC_TOUCH_SEARCH);
    int max_power = 0;
    int story_cue = (Battle_GetMode() == 1) ? Sc_HudPromptGetCueState() : 0;
    if (gBtlSeq != NULL && gBtlSeq->state == 3) {
        int32_t blast0 = BtlSide_GetBlast(0);
        int32_t stock0 = (blast0 > 0) ? (blast0 / 100000) : 0;
        if (clash_now) {
            max_power = 2;
        } else if (story_cue == 2) {
            max_power = 4; /* Dragon History R3 event ready to tap NOW! */
            ready_mask |= (1u << SC_TOUCH_TRANSFORM);
        } else if (story_cue == 1) {
            max_power = 3; /* Dragon History R3 event pending (dimmed) */
        } else {
            max_power = (BtlSide_IsPoweredUp(0) != 0);
        }
        if (story_cue == 0 && stock0 >= 1 &&
            sc_assets_default_transform_target(sc_assets_loaded_chara(0)) >= 0) {
            ready_mask |= (1u << SC_TOUCH_TRANSFORM);
        }
    }
    uint32_t draw_key = (ps2.touch_zones_mask & 0xFFu) |
                        ((ready_mask & 0xFFu) << 8u) |
                        ((uint32_t)(max_power & 0x7) << 16u);
    if (draw_key != g_sc_app.drawn_touch_mask) {
        int full = (g_sc_app.drawn_touch_mask == 0xFFFFFFFFu) ? 1 : 0;
        if (full) {
            sc_input_draw_menu_bottom(SC_MENU_BOT_NONE, 0u, 0);
        }
        sc_input_draw_touch_grid_bottom_ex(&g_sc_app.input_cfg, ps2.touch_zones_mask, ready_mask, max_power, full);
        gfxFlushBuffers();
        g_sc_app.drawn_touch_mask = draw_key;
    }

    sc_input_to_ps2_report(&ps2, data);
    return 1;
}

void sc_scene_battle_missing_hook(int32_t ptid, int32_t flid, const char *rel) {
    (void)rel;
    g_sc_app.live_missing_pt = ptid;
    g_sc_app.live_missing_id = flid;
    longjmp(g_sc_app.live_missing_jmp, 1);
}

static int32_t live_frame_hook(void) {
    u64 enter_tick = svcGetSystemTick();
    if (g_sc_app.live_hook_exit_tick != 0u) {
        g_sc_app.live_sim_ms = (float)(enter_tick - g_sc_app.live_hook_exit_tick) / (float)CPU_TICKS_PER_MSEC;
    }
    if (g_sc_app.live_user_quit || !aptMainLoop()) {
        g_sc_app.live_user_quit = 1;
        return 1 | 2;
    }
    hidScanInput();
    u32 held_now = hidKeysHeld();
    if ((held_now & (KEY_START | KEY_SELECT)) == (KEY_START | KEY_SELECT)) {
        g_sc_app.live_user_quit = 1;
        return 1 | 2;
    }

    /* Check fighter transformations BEFORE C3D_FrameBegin so GPU is idle if VRAM swaps. */
    int32_t oid0 = BattleSide_GetObjId(0);
    int32_t oid1 = BattleSide_GetObjId(1);
    int32_t prev_c0 = sc_assets_loaded_chara(0);
    u64 hs_t0 = svcGetSystemTick();
    sc_assets_hotswap_tick(oid0, oid1);
    float hs_ms = (float)(svcGetSystemTick() - hs_t0) / (float)CPU_TICKS_PER_MSEC;
    uint32_t p_ous = 0u, p_ocnt = 0u, p_rus = 0u, p_rkb = 0u;
    sc_vfs_take_prof(&p_ous, &p_ocnt, &p_rus, &p_rkb);
    float frm_ms = (g_tw.prev_enter_tick != 0u)
        ? (float)(enter_tick - g_tw.prev_enter_tick) / (float)CPU_TICKS_PER_MSEC
        : 33.3f;
    g_tw.prev_enter_tick = enter_tick;
    if (g_sc_app.cap_enabled) {
        int32_t cur_c0 = sc_assets_loaded_chara(0);
        if (g_sc_app.live_sim_ms >= 15.0f || hs_ms >= 2.0f || cur_c0 != prev_c0 || p_rkb > 0u) {
            FILE *tfp = fopen(SC_BASE_SD_DIR "/live_telemetry.txt", "a");
            if (tfp != NULL) {
                fprintf(tfp, "SPIKE frm=%lu fight=%lu cid0=%d->%d sim=%.1f hs=%.1f read=%luus(%luK)\n",
                        (unsigned long)g_sc_app.live_frames, (unsigned long)g_sc_app.live_fight_frames,
                        (int)prev_c0, (int)cur_c0, g_sc_app.live_sim_ms, hs_ms,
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
    C3D_RenderTargetClear(g_sc_app.top_target, C3D_CLEAR_ALL,
                          (burst_active || !stage_ready) ? 0x000000FFu : SC_CLEAR_COLOR, 0);
    C3D_FrameDrawOn(g_sc_app.top_target);

    /* In 2P Local Wireless (UDS) mode, render full-screen from each console's own fighter view
     * (Host = P1 view 0, Client = P2 view 1) during gameplay, preserving DemoCam/priority cuts. */
    int switched_p2_cam = 0;
    if (g_sc_app.uds_active && !g_sc_app.uds_is_host &&
        !DemoCam_IsActive() && BtlCam_GetPriorityView() < 0) {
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
        sc_ps2_mtx_to_c3d(world2view, &view_world);
        C3D_Mtx view_sky = view_world;
        view_sky.r[0].w = 0.0f;
        view_sky.r[1].w = 0.0f;
        view_sky.r[2].w = 0.0f;

        C3D_Mtx mvp_sky;
        C3D_Mtx mvp_world;
        Mtx_Multiply(&mvp_sky, &proj_sky, &view_sky);
        Mtx_Multiply(&mvp_world, &proj_world, &view_world);

        ScStageAsset *stage = sc_assets_stage();
        if (burst_active) {
            /* Planet-destruction transition (EftBurst): matches BT3 StgModel_Draw skipping stage
             * under BATTLE_FLAG_LOADING while DemoCam frames the exploding planet in space. */
            C3D_BindProgram(sc_renderer_stage_prog());
            C3D_SetAttrInfo(sc_renderer_stage_attr());
            C3D_TexEnv *env = C3D_GetTexEnv(0);
            C3D_TexEnvInit(env);
            C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
            C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
            u64 vfx_t0 = svcGetSystemTick();
            vfx_tris = sc_vfx_draw_burst(&mvp_world, &view_world, sc_renderer_stage_u_mvp());
            g_sc_app.live_vfx_us = (u32)(((svcGetSystemTick() - vfx_t0) * 1000u) / (u64)CPU_TICKS_PER_MSEC);
            tris += vfx_tris;
        } else {
            if (stage_ready) {
                tris += sc_renderer_draw_stage_pass(stage, &mvp_sky, &mvp_world, &view_world, 0);
                int32_t sh_oids[8];
                int sh_n = 0;
                if (oid0 >= 0) sh_oids[sh_n++] = oid0;
                if (oid1 >= 0) sh_oids[sh_n++] = oid1;
                for (uint32_t ai = 0u; ai < sc_assets_aux_count() && sh_n < 8; ++ai) {
                    int32_t aux_oid = -1;
                    ScFighterAsset *aux = sc_assets_aux(ai, &aux_oid);
                    if (aux != NULL && aux_oid >= 0) {
                        sh_oids[sh_n++] = aux_oid;
                    }
                }
                tris += sc_renderer_draw_ground_shadows(sh_oids, sh_n, &mvp_world);
            }
            tris += sc_renderer_draw_fighter_live(sc_assets_fighter(0), oid0, &mvp_world);
            tris += sc_renderer_draw_fighter_live(sc_assets_fighter(1), oid1, &mvp_world);
            for (uint32_t ai = 0u; ai < sc_assets_aux_count(); ++ai) {
                int32_t aux_oid = -1;
                ScFighterAsset *aux = sc_assets_aux(ai, &aux_oid);
                if (aux != NULL && aux_oid >= 0) {
                    tris += sc_renderer_draw_fighter_live(aux, aux_oid, &mvp_world);
                }
            }
            /* Translucent stage pass (water/waterfalls/haze) draws after fighters so it depth-tests
             * cleanly against fighters, and before VFX so attacks are never washed out by stage blend. */
            if (stage_ready) {
                tris += sc_renderer_draw_stage_pass(stage, &mvp_sky, &mvp_world, &view_world, 1);
            }

            C3D_BindProgram(sc_renderer_stage_prog());
            C3D_SetAttrInfo(sc_renderer_stage_attr());
            C3D_TexEnv *env = C3D_GetTexEnv(0);
            C3D_TexEnvInit(env);
            C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
            C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
            int u_mvp = sc_renderer_stage_u_mvp();
            u64 vfx_t0 = svcGetSystemTick();
            vfx_tris = sc_vfx_draw(&mvp_world, &view_world, u_mvp);
            vfx_tris += sc_vfx_draw_ot(sc_renderer_bt3_hud_ortho(), u_mvp);
            g_sc_app.live_vfx_us = (u32)(((svcGetSystemTick() - vfx_t0) * 1000u) / (u64)CPU_TICKS_PER_MSEC);
            tris += vfx_tris;
        }
    }
    if (switched_p2_cam) {
        BtlCam_SelectView(0);
    }
    g_sc_app.live_last_tris = tris;

    if (g_sc_app.uds_active && g_sc_app.uds_peer.next_exec_frame > 0u) {
        int32_t id0 = BattleSide_GetObjId(0);
        int32_t id1 = BattleSide_GetObjId(1);
        float p0[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        float p1[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        BtlCharApi_GetPos(id0, p0);
        BtlCharApi_GetPos(id1, p1);
        g_sc_app.uds_last_hash = sc_net_hash_state(
            g_sc_app.uds_peer.next_exec_frame - 1u,
            BtlCharApi_GetHp(id0), BtlCharApi_GetHp(id1),
            BtlCharApi_GetKi(id0), BtlCharApi_GetKi(id1),
            (int32_t)(p0[0] * 100.0f), (int32_t)(p0[2] * 100.0f),
            (int32_t)(p1[0] * 100.0f), (int32_t)(p1[2] * 100.0f));
        sc_lockstep_record_hash(&g_sc_app.uds_peer, g_sc_app.uds_peer.next_exec_frame - 1u,
                                g_sc_app.uds_last_hash);
        if (g_sc_app.telemetry_enabled && g_sc_app.uds_peer.desync_detected && !g_uds_desync_logged) {
            char dline[128];
            int dn = snprintf(dline, sizeof(dline),
                              "UDS_DESYNC frm=%lu local=0x%08lx remote=0x%08lx\n",
                              (unsigned long)g_sc_app.uds_peer.desync_frame,
                              (unsigned long)g_sc_app.uds_peer.desync_local_hash,
                              (unsigned long)g_sc_app.uds_peer.desync_remote_hash);
            if (dn > 0) {
                telem_append_line(dline, (size_t)dn < sizeof(dline) ? (size_t)dn : sizeof(dline) - 1u);
            }
            g_uds_desync_logged = 1;
        }
    }

    int32_t seq_now = (gBtlSeq != NULL) ? gBtlSeq->state : -1;
    int is_demo_mode = (Battle_GetMode() == 7);
    if (!burst_active && stage_ready) {
        if (sc_renderer_bt3_hud_ready() && gHud != NULL && (seq_now >= 2 || is_demo_mode)) {
            sc_renderer_draw_bt3_native_hud();
        } else if (g_sc_app.hud_ok && seq_now >= 2 && seq_now <= 4 && !is_demo_mode) {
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
                g_sc_app.last_hp[s] = hp;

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
            sc_renderer_draw_hud_portraits();
        }
    }

    /* Authentic in-battle 2D overlay: Story subtitles/cams, Pause Menu, Skill List, Result Menu, and fades. */
    ScTexPack *icons = sc_renderer_hud_icons();
    sc_menu_gfx_set_font_icons((icons != NULL && icons->count > 0u) ? icons : NULL, 0);
    sc_menu_gfx_set_vram_cap(0u);
    sc_menu_gfx_set_fcram_cap(1536u * 1024u);
    sc_menu_gfx_set_active(1);
    sc_menu_gfx_begin_frame();
    if (Battle_GetMode() == 1 && !BtlMenu_IsActive()) {
        BtlScript_UpdateView();
    }
    PauseMenu_Draw();
    Font_FlushAll();
    Fade_DrawScreen();
    sc_menu_gfx_render_overlay();
    sc_menu_gfx_set_active(0);

    sc_assets_audio_tick();

    C3D_FrameEnd(0);
    g_sc_app.live_frames++;
    /* Stream ADXF reads asynchronously on worker thread during active combat so transforms don't stall. */
    sc_vfs_set_async(seq_now == 3 ? 1 : 0);
    if (seq_now == 3) {
        g_sc_app.live_fight_frames++;
    }

    if (g_sc_app.cap_enabled) {
        static u32 s_vfx_caps = 0u;
        static u32 s_last_vfx_cap_frm = 0u;
        int32_t stg_id = sc_assets_stage_id();
        if (g_sc_app.live_frames == 60u) {
            sc_renderer_capture_top_ppm(g_sc_app.live_frames);
            sc_renderer_capture_bottom_ppm(g_sc_app.live_frames);
        } else if (seq_now == 3 && ((stg_id == 2 && (g_sc_app.live_fight_frames == 35u || g_sc_app.live_fight_frames == 65u)) ||
                                    (stg_id != 2 && g_sc_app.live_fight_frames >= 75u && g_sc_app.live_fight_frames <= 165u &&
                                     (g_sc_app.live_fight_frames % 15u) == 0u))) {
            sc_renderer_capture_top_ppm(g_sc_app.live_frames);
        } else if (seq_now == 3 && vfx_tris >= 24u && s_vfx_caps < 3u &&
                   (g_sc_app.live_frames - s_last_vfx_cap_frm) >= 45u) {
            sc_renderer_capture_top_ppm(g_sc_app.live_frames);
            s_vfx_caps++;
            s_last_vfx_cap_frm = g_sc_app.live_frames;
        }
    }

    if (g_sc_app.telemetry_enabled) {
        ScVfxStats vst;
        sc_vfx_get_stats(&vst);
        float cpu_ms = C3D_GetProcessingTime();
        float gpu_ms = C3D_GetDrawingTime();
        if (frm_ms > g_tw.max_frm_ms) g_tw.max_frm_ms = frm_ms;
        if (g_sc_app.live_sim_ms > g_tw.max_sim_ms) g_tw.max_sim_ms = g_sc_app.live_sim_ms;
        if (hs_ms > g_tw.max_hs_ms) g_tw.max_hs_ms = hs_ms;
        if (cpu_ms > g_tw.max_cpu_ms) g_tw.max_cpu_ms = cpu_ms;
        if (gpu_ms > g_tw.max_gpu_ms) g_tw.max_gpu_ms = gpu_ms;
        if (g_sc_app.live_vfx_us > g_tw.max_vfx_us) g_tw.max_vfx_us = g_sc_app.live_vfx_us;
        if (vst.ot_dec_us > g_tw.max_dec_us) g_tw.max_dec_us = vst.ot_dec_us;
        if (vst.ot_pkts > g_tw.max_ot_pkts) g_tw.max_ot_pkts = vst.ot_pkts;
        g_tw.sum_io_kb += p_rkb;
        if (g_sc_app.live_frames > 30u && frm_ms >= 38.0f) {
            g_tw.drop_cnt++;
            if (frm_ms >= 42.0f && g_tw.spike_logs < 4u) {
                char sline[256];
                int n = snprintf(sline, sizeof(sline),
                                 "SPIKE frm=%lu seq=%d fms=%.1f sim=%.1f hs=%.1f io=%luus(%luK) vfx=%lu btl=%lu dec=%lu cpu=%.1f gpu=%.1f ot=%lu/%lu c0=%d c1=%d\n",
                                 (unsigned long)g_sc_app.live_frames, (int)seq_now, frm_ms,
                                 g_sc_app.live_sim_ms, hs_ms, (unsigned long)p_rus, (unsigned long)p_rkb,
                                 (unsigned long)g_sc_app.live_vfx_us, (unsigned long)vst.ot_btl_us,
                                 (unsigned long)vst.ot_dec_us, (double)cpu_ms, (double)gpu_ms,
                                 (unsigned long)vst.ot_pkts, (unsigned long)vst.ot_tris,
                                 (int)sc_assets_loaded_chara(0), (int)sc_assets_loaded_chara(1));
                if (n > 0) {
                    telem_append_line(sline, (size_t)n < sizeof(sline) ? (size_t)n : sizeof(sline) - 1u);
                }
                g_tw.spike_logs++;
            }
        }
    }

    if ((g_sc_app.live_frames % 15u) == 0u) {
        u64 now = svcGetSystemTick();
        float elapsed_ms = (float)(now - g_sc_app.live_prev_tick) / (float)CPU_TICKS_PER_MSEC;
        g_sc_app.live_ms = elapsed_ms / 15.0f;
        g_sc_app.live_fps = g_sc_app.live_ms > 0.01f ? 1000.0f / g_sc_app.live_ms : 0.0f;
        g_sc_app.live_prev_tick = now;

        int32_t id0 = BattleSide_GetObjId(0);
        int32_t id1 = BattleSide_GetObjId(1);
        int32_t hp0 = BtlCharApi_GetHp(id0);
        int32_t hp1 = BtlCharApi_GetHp(id1);
        int32_t ki0 = BtlCharApi_GetKi(id0);
        int32_t ki1 = BtlCharApi_GetKi(id1);
        int32_t seq = seq_now;
        g_sc_app.last_hp[0] = hp0;
        g_sc_app.last_hp[1] = hp1;

        if (g_sc_app.telemetry_enabled && (g_sc_app.live_frames % 30u) == 0u) {
            ScVfxStats vst;
            sc_vfx_get_stats(&vst);
            const ScAudioSystem *asys = sc_assets_audio_sys();
            char line[384];
            int n = snprintf(line, sizeof(line),
                             "stg=%d frm=%lu fight=%lu seq=%d fps=%.1f ms=%.1f drop=%u max_ms=%.1f sim=%.1f max_sim=%.1f vfx_us=%lu max_vfx=%lu ot=%lu/%lu btl_us=%lu dec_us=%lu max_dec=%lu cpu=%.1f max_cpu=%.1f gpu=%.1f max_gpu=%.1f max_hs=%.1f io=%luK tris=%lu hp0=%d hp1=%d ki0=%d ki1=%d ndsp=%u sfx=%lu heap_pk_kib=%lu lin_free_kib=%lu\n",
                             (int)sc_assets_stage_id(), (unsigned long)g_sc_app.live_frames,
                             (unsigned long)g_sc_app.live_fight_frames, (int)seq,
                             g_sc_app.live_fps, g_sc_app.live_ms, (unsigned)g_tw.drop_cnt, g_tw.max_frm_ms,
                             g_sc_app.live_sim_ms, g_tw.max_sim_ms,
                             (unsigned long)g_sc_app.live_vfx_us, (unsigned long)g_tw.max_vfx_us,
                             (unsigned long)vst.ot_pkts, (unsigned long)vst.ot_tris,
                             (unsigned long)vst.ot_btl_us, (unsigned long)vst.ot_dec_us, (unsigned long)g_tw.max_dec_us,
                             (double)C3D_GetProcessingTime(), (double)g_tw.max_cpu_ms,
                             (double)C3D_GetDrawingTime(), (double)g_tw.max_gpu_ms,
                             g_tw.max_hs_ms, (unsigned long)g_tw.sum_io_kb,
                             (unsigned long)g_sc_app.live_last_tris, (int)hp0, (int)hp1, (int)ki0, (int)ki1,
                             (unsigned)asys->ndsp_available, (unsigned long)asys->sfx_played,
                             (unsigned long)(sc_bt3_heap_peak() >> 10), (unsigned long)(linearSpaceFree() >> 10));
            if (n > 0) {
                telem_append_line(line, (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1u);
            }
            u64 saved_prev = g_tw.prev_enter_tick;
            memset(&g_tw, 0, sizeof(g_tw));
            g_tw.prev_enter_tick = saved_prev;
        }
    }
    g_sc_app.live_hook_exit_tick = svcGetSystemTick();
    return 1;
}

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
    sc_menu_gfx_render(g_sc_app.top_target);
    sc_menu_gfx_begin_frame();
    Dma_ResetBuffers();
    sc_assets_audio_tick();
    hidScanInput();
    if (!aptMainLoop()) {
        g_sc_app.live_user_quit = 1;
    }
    return 1;
}

void Sc_LoadingBegin(void) {
    if (g_loading_active) {
        return;
    }
    g_loading_active = 1;
    if (g_sc_app.in_menu_loop) {
        /* Called from inside Progress_Main() (e.g. ChrView_Init loading 0x197 in Character Reference):
         * keep menu hooks, 60 Hz menu cadence, and active sc_menu_gfx intact. */
        g_loading_in_menu = 1;
        g_sc_app.menu_loading_active = 1;
        sc_input_draw_menu_bottom(SC_MENU_BOT_LOADING, 0u, 1);
        return;
    }
    g_loading_in_menu = 0;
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
    if (g_loading_in_menu) {
        g_loading_in_menu = 0;
        g_sc_app.menu_loading_active = 0;
        Dma_ResetBuffers();
        return;
    }
    sc_bt3_set_menu_frame_hook(NULL);
    sc_bt3_set_pad_hook(live_pad_hook);
    sc_menu_gfx_set_active(0);
    sc_menu_gfx_clear_cache();
    Dma_ResetBuffers();
    /* Reveal bottom combat pad right as the 3D battle begins. */
    sc_input_draw_menu_bottom(SC_MENU_BOT_NONE, 0u, 0);
    g_sc_app.drawn_touch_mask = 0xFFFFFFFFu;
    sc_input_draw_touch_grid_bottom(&g_sc_app.input_cfg, 0u);
    gfxFlushBuffers();
    g_sc_app.drawn_touch_mask = 0u;
    /* Load_RunBlocking() consumes global Rand_* during the loading mini-game; re-seed deterministically. */
    if (g_sc_app.uds_active) {
        uint32_t seed = g_sc_app.uds_rng_seed ^ g_sc_app.uds_peer.next_exec_frame;
        sc_bt3_set_seed(seed != 0u ? seed : 0x12345678u);
        Rand_SeedFloat(0.1234141f);
        Rand_Init();
    }
}

void Sc_OnStoryScriptLoaded(int32_t stage, int32_t c0, int32_t cost0,
                            int32_t c1, int32_t cost1) {
    ScMatchConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.stage_id   = (uint16_t)(stage >= 0 ? stage : 0);
    cfg.chara[0]   = (uint16_t)(c0 >= 0 ? c0 : 0);
    cfg.chara[1]   = (uint16_t)(c1 >= 0 ? c1 : 1);
    cfg.costume[0] = (uint8_t)(cost0 >= 0 ? cost0 : 0);
    cfg.costume[1] = (uint8_t)(cost1 >= 0 ? cost1 : 0);
    if (!sc_assets_load_match(&cfg)) {
        g_sc_app.live_missing_pt = -1;
        g_sc_app.live_missing_id = stage;
        longjmp(g_sc_app.live_missing_jmp, 1);
    }
}

int sc_scene_battle_is_loading_active(void) {
    return g_loading_active;
}

void sc_scene_battle_attach_hooks(void) {
    g_sc_app.live_frames = 0u;
    g_sc_app.live_fight_frames = 0u;
    g_sc_app.live_hook_exit_tick = 0u;
    g_sc_app.live_user_quit = 0;
    sc_input_clash_mash_reset(&g_clash_mash);
    g_sc_app.last_hp[0] = 40000;
    g_sc_app.last_hp[1] = 40000;
    sc_assets_reset_match_tracking();

    sc_vfs_clear_missing();
    sc_vfs_set_missing_hook(sc_scene_battle_missing_hook);
    sc_bt3_set_frame_limit(0, 1);
    sc_bt3_set_frame_hook(live_frame_hook);
    sc_bt3_set_pad_hook(live_pad_hook);
    sc_bt3_set_snd_hook(sc_assets_battle_snd_hook);
    sc_bt3_set_snd_ctrl_hook(sc_assets_snd_ctrl_hook);
    sc_bt3_set_adx_hook(sc_assets_adx_hook);

    memset(&g_tw, 0, sizeof(g_tw));
    g_telem_len = 0u;
    g_uds_desync_logged = 0;
    g_sc_app.live_prev_tick = svcGetSystemTick();
}

void sc_scene_battle_detach_hooks(void) {
    telem_flush_to_sd();
    sc_vfs_set_missing_hook(NULL);
    sc_bt3_set_menu_frame_hook(NULL);
    sc_bt3_set_frame_hook(NULL);
    sc_vfs_set_async(0);
    sc_bt3_set_pad_hook(NULL);
    sc_bt3_set_snd_hook(NULL);
    sc_bt3_set_snd_ctrl_hook(NULL);
    sc_bt3_set_adx_hook(NULL);
    sc_assets_audio_stop_all();
}

static int32_t time_limit_to_bt3_setting(uint16_t seconds) {
    /* BT3 gBattleTimeLimitTbl (battle.h:182): 0=Infinite (-1), 1=60s, 2=90s, 3=180s, 4=240s, 5=45s. */
    if (seconds == 0u) return 0;
    if (seconds <= 60u) return 1;
    if (seconds <= 120u) return 2;
    if (seconds <= 180u) return 3;
    return 4;
}

int sc_scene_battle_run_standalone(const ScMatchConfig *cfg) {
    /* Draw labeled combat touch shortcut grid onto bottom framebuffer (format-safe). */
    g_sc_app.drawn_touch_mask = 0xFFFFFFFFu;
    sc_input_draw_touch_grid_bottom(&g_sc_app.input_cfg, 0u);
    gfxFlushBuffers();
    g_sc_app.drawn_touch_mask = 0u;

    sc_vfs_set_root(SC_SIM_SD_DIR);
    sc_bt3_set_wide_factor(1.25f);
    sc_bt3_set_heap_size(20u * 1024u * 1024u);
    sc_bt3_set_seed(g_sc_app.cap_enabled ? 0x12345678u : 0u);
    sc_scene_battle_attach_hooks();

    if (setjmp(g_sc_app.live_missing_jmp) != 0) {
        if (g_sc_app.telemetry_enabled) {
            FILE *tfp = fopen(SC_BASE_SD_DIR "/live_telemetry.txt", "a");
            if (tfp != NULL) {
                fprintf(tfp, "MISSING pt=%d id=%d\n",
                        (int)g_sc_app.live_missing_pt, (int)g_sc_app.live_missing_id);
                fclose(tfp);
            }
        }
        sc_scene_battle_detach_hooks();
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
    if (g_sc_app.cap_enabled) {
        Rand_SeedFloat(0.1234141f);
    } else {
        uint64_t tk = (uint64_t)svcGetSystemTick() ^ (uint64_t)osGetTime();
        uint32_t frac = (uint32_t)((tk ^ (tk >> 17)) & 0xFFFFFu);
        Rand_SeedFloat(0.05f + ((float)frac / (float)0x100000u) * 0.90f);
    }
    Rand_Init();
    Dma_InitBuffers();
    Dbg_Init();
    Pad_Init();
    Font_Init(1);
    FontIcon_Init();
    Fade_Init();
    PadWatch_Init();

    g_sc_app.live_prev_tick = svcGetSystemTick();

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

    sc_scene_battle_detach_hooks();
    sc_bt3_shutdown();
    return 1;
}
