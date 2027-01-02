#include <3ds.h>
#include <citro3d.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sc_app_state.h"
#include "sc_asset_mgr.h"
#include "sc_data_manifest.h"
#include "sc_formats.h"
#include "sc_hud.h"
#include "sc_input.h"
#include "sc_menu.h"
#include "sc_menu_gfx.h"
#include "sc_renderer.h"
#include "sc_scene_battle.h"
#include "sc_scene_menu.h"
#include "sc_vfx.h"

/* BT3 combat stacks exceed 32 KiB; keep linear heap at 16 MiB so malloc() gets 40+ MiB on Old 3DS. */
u32 __stacksize__ = 128u * 1024u;
u32 __ctru_linear_heap_size = 16u * 1024u * 1024u;

ScAppState g_sc_app = {
    .drawn_touch_mask = 0xFFFFFFFFu,
    .last_hp          = { 40000, 40000 },
    .live_missing_pt  = -1,
    .live_missing_id  = -1,
};

static int hydrate_sim_scdb(void) {
    FILE *fp = fopen(SC_SIM_SD_DIR "/slus_data.scdb", "rb");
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

int main(void) {
    gfxInitDefault();
    gfxSet3D(false); /* Old 3DS target: 2D mono top screen only. */
    consoleInit(GFX_BOTTOM, NULL); /* Depthless bottom console. */
    bool is_n3ds = false;
    APT_CheckNew3DS(&is_n3ds);
    g_sc_app.is_new_3ds = is_n3ds ? 1 : 0;
    g_sc_app.high_visuals = g_sc_app.is_new_3ds;

    C3D_Init(SC_C3D_CMDBUF_BYTES);

    /* Mandatory hardware rule: GPU_RB_DEPTH24_STENCIL8 (never W-buffer or DEPTH16). */
    g_sc_app.top_target = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    if (g_sc_app.top_target == NULL) {
        printf("3ds-SparkingComet: render target alloc failed\n");
        C3D_Fini();
        gfxExit();
        return 1;
    }
    C3D_RenderTargetSetOutput(g_sc_app.top_target, GFX_TOP, GFX_LEFT, SC_DISPLAY_TRANSFER_FLAGS);

    /* Clear top screen to solid black and show the graphical boot progress bar on the bottom screen. */
    C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
    C3D_RenderTargetClear(g_sc_app.top_target, C3D_CLEAR_ALL, 0x000000FFu, 0);
    C3D_FrameEnd(0);

    sc_input_draw_boot_loading(5u, "INITIALIZING VIDEO & SHADERS...");
    int renderer_ok = sc_renderer_init();

    sc_input_draw_boot_loading(20u, "LOADING VFX & HUD ASSETS...");
    int vfx_ok = renderer_ok ? sc_vfx_init() : 0;
    (void)vfx_ok;
    g_sc_app.hud_ok = renderer_ok ? sc_hud_init() : 0;
    sc_input_config_default(&g_sc_app.input_cfg);

    sc_input_draw_boot_loading(35u, "LOADING AUDIO & VOICE PACKS...");
    (void)sc_assets_init_audio();

    sc_input_draw_boot_loading(55u, "INITIALIZING MENU ENGINE...");
    int menu_gfx_ok = renderer_ok
        ? sc_menu_gfx_init(sc_renderer_stage_prog(), sc_renderer_stage_u_mvp(), -1)
        : 0;

    Mtx_PerspTilt(&g_sc_app.proj_sky, C3D_AngleFromDegrees(55.0f), C3D_AspectRatioTop, 10.0f, 80000.0f, false);
    Mtx_PerspTilt(&g_sc_app.proj_world, C3D_AngleFromDegrees(55.0f), C3D_AspectRatioTop, 1.5f, 12000.0f, false);

    /* Pace live combat to BT3's native 30 Hz simulation rate (sim+cpu ~11.4 ms < 33.3 ms). */
    C3D_FrameRate(30.0f);
    FILE *cap_fp = fopen(SC_CAP_FLAG_PATH, "rb");
    FILE *telem_fp = fopen(SC_TELEM_FLAG_PATH, "rb");
    if (telem_fp != NULL) {
        fclose(telem_fp);
        g_sc_app.telemetry_enabled = 1;
    }
    if (cap_fp != NULL) {
        fclose(cap_fp);
        g_sc_app.telemetry_enabled = 1;
        g_sc_app.cap_buf = (uint8_t *)linearAlloc(400u * 240u * 3u);
        g_sc_app.cap_enabled = (g_sc_app.cap_buf != NULL);
        FILE *sfp = fopen(SC_BASE_SD_DIR "/slow_sd.txt", "r");
        if (sfp != NULL) {
            unsigned kbps = 0u, open_ms = 0u;
            if (fscanf(sfp, "%u %u", &kbps, &open_ms) == 2) {
                sc_vfs_set_slow(kbps, open_ms);
            }
            fclose(sfp);
        }
    }

    sc_input_draw_boot_loading(64u, "LOADING GAME DATABASE...");
    int sim_ok = renderer_ok ? hydrate_sim_scdb() : 0;
    if (sim_ok) {
        if (g_sc_app.telemetry_enabled) {
            FILE *tfp = fopen(SC_BASE_SD_DIR "/live_telemetry.txt", "w");
            if (tfp != NULL) {
                fclose(tfp);
            }
        }
        g_sc_app.assets_ok = 1;
    } else if (renderer_ok) {
        sc_input_draw_boot_loading(80u, "LOADING SHOWCASE ASSETS...");
        ScMatchConfig init_cfg;
        memset(&init_cfg, 0, sizeof(init_cfg));
        init_cfg.stage_id = 8u;
        init_cfg.chara[0] = 0u;
        init_cfg.chara[1] = 1u;
        if (!sc_assets_load_match(&init_cfg)) {
            init_cfg.stage_id = 0u;
            g_sc_app.assets_ok = sc_assets_load_match(&init_cfg);
        } else {
            g_sc_app.assets_ok = 1;
        }
    }

    uint32_t total_vram_kb = 0u;
    uint32_t total_spill_kb = 0u;
    sc_assets_get_vram_totals(&total_vram_kb, &total_spill_kb);

    if (!g_sc_app.assets_ok) {
        printf("\x1b[2J\x1b[1;1H=== 3ds-SparkingComet ===");
        printf("\x1b[3;1HShaders: %s  Assets: MISSING", renderer_ok ? "OK" : "FAIL");
        printf("\x1b[5;1HCook assets with tools/cooker.py:");
        printf("\x1b[6;1H  cook-all <iso> --out sdmc:/3ds/");
        printf("\x1b[7;1H  SparkingComet");
        printf("\x1b[10;1HPress START to exit.");
        sc_scene_showcase_run();
    } else if (!sim_ok) {
        printf("\x1b[2J\x1b[1;1H=== 3ds-SparkingComet ===");
        printf("\x1b[3;1HShowcase Mode (no sim/slus_data.scdb)");
        printf("\x1b[4;1HTex VRAM : %4lu KiB  Spill: %3lu KiB",
               (unsigned long)total_vram_kb, (unsigned long)total_spill_kb);
        printf("\x1b[5;1HLinearFr : %5lu KiB", (unsigned long)(linearSpaceFree() >> 10));
        printf("\x1b[10;1HC-Pad: Orbit  L/R: Zoom");
        printf("\x1b[11;1HA: Pause Anim  START: Exit");
        sc_scene_showcase_run();
    } else if (g_sc_app.cap_enabled) {
        /* Automated battle capture mode: jump straight into 1P vs CPU (infinite time). */
        ScMenuState menu;
        ScMatchConfig cfg;
        sc_menu_init(&menu);
        sc_menu_get_config(&menu, &cfg);
        cfg.chara[0] = 1u;
        cfg.chara[1] = 29u;
        cfg.stage_id = 0u;
        FILE *cmfp = fopen(SC_BASE_SD_DIR "/cap_match.txt", "r");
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
        if (sc_assets_load_match(&cfg)) {
            sc_scene_battle_run_standalone(&cfg);
        }
    } else if (menu_gfx_ok) {
        /* Authentic PS2 decompilation loop: Title (1) -> DuelMenu (38) -> CharSel (39) -> Battle_Main. */
        sc_scene_game_loop_run();
    } else {
        /* Emergency fallback if menu PICA200 init failed. */
        ScMenuState menu;
        sc_menu_init(&menu);
        ScMatchConfig cfg;
        sc_menu_get_config(&menu, &cfg);
        if (sc_assets_load_match(&cfg)) {
            sc_scene_battle_run_standalone(&cfg);
        }
    }

    if (menu_gfx_ok) {
        sc_menu_gfx_fini();
    }
    if (g_sc_app.cap_buf != NULL) {
        linearFree(g_sc_app.cap_buf);
        g_sc_app.cap_buf = NULL;
    }
    if (g_sc_app.hud_ok) {
        sc_hud_fini();
        g_sc_app.hud_ok = 0;
    }
    sc_vfx_free();
    sc_assets_fini_all();
    sc_renderer_fini();
    C3D_RenderTargetDelete(g_sc_app.top_target);
    C3D_Fini();
    gfxExit();
    return 0;
}
