#include "sc_menu_bridge.h"

#include <stdio.h>
#include <string.h>

/* ---- Minimal opaque views of BT3 global state (offsets verified against BT3-Decompiled) ---- */

extern uint8_t *gProgress;
extern uint8_t *gSaveData;

/* gProgress offsets from third_party/bt3/include/menu/overlay_common.h */
#define SC_PROG_OFS_FLAGS 0x014u
#define SC_PROG_OFS_MODE  0x018u
#define SC_MPROG_FIRST_RUN 0x40

/* gSaveData offsets from third_party/bt3/include/sys/save.h */
#define SC_SAVE_OFS_CHARABITS 0x0C10u /* u64[3], bits 0..160 */
#define SC_SAVE_OFS_STAGEBITS 0x0C28u /* u64,    bits 0..34  */
#define SC_SAVE_OFS_BGMBITS   0x0C30u /* u32,    bits 0..19  */

#define SC_MAX_CHARA_ID 161u
#define SC_MAX_STAGE_ID 35u

static ScMenuBattleSelection g_sel;

int32_t Sc_MenuModeEnabled(int32_t mode) {
    switch (mode) {
    case 1:  /* Title Screen (title.c) */
    case 38: /* DuelMenu (duel_menu.c) */
    case 39: /* CharSel  (char_select.c) */
    case 41: /* Duel_Mode41 (duel.c) */
        return 1;
    default:
        return 0;
    }
}

int32_t sc_menu_bridge_get_mode(void) {
    if (gProgress == NULL) {
        return 0;
    }
    int32_t mode = 0;
    memcpy(&mode, gProgress + SC_PROG_OFS_MODE, sizeof(mode));
    return mode;
}

void sc_menu_bridge_set_boot_mode(int32_t mode) {
    if (gProgress == NULL) {
        return;
    }
    int32_t flags = 0;
    memcpy(&flags, gProgress + SC_PROG_OFS_FLAGS, sizeof(flags));
    flags &= ~SC_MPROG_FIRST_RUN;
    memcpy(gProgress + SC_PROG_OFS_FLAGS, &flags, sizeof(flags));
    memcpy(gProgress + SC_PROG_OFS_MODE, &mode, sizeof(mode));
}

void sc_menu_bridge_sync_unlocks(const char *base_sd_dir,
                                 uint32_t *out_fighters,
                                 uint32_t *out_stages) {
    if (out_fighters != NULL) {
        *out_fighters = 0u;
    }
    if (out_stages != NULL) {
        *out_stages = 0u;
    }
    if (gSaveData == NULL || base_sd_dir == NULL) {
        return;
    }

    uint64_t chara_bits[3] = { 0ull, 0ull, 0ull };
    uint64_t stage_bits = 0ull;
    uint32_t f_count = 0u;
    uint32_t s_count = 0u;
    char path[384];

    for (uint32_t cid = 0u; cid < SC_MAX_CHARA_ID; ++cid) {
        snprintf(path, sizeof(path), "%s/fighter_%03u.scmdl", base_sd_dir, (unsigned)cid);
        FILE *fp = fopen(path, "rb");
        if (fp != NULL) {
            fclose(fp);
            chara_bits[cid / 64u] |= (1ull << (cid % 64u));
            f_count++;
        }
    }

    for (uint32_t sid = 0u; sid < SC_MAX_STAGE_ID; ++sid) {
        snprintf(path, sizeof(path), "%s/stage_%02u.scstg", base_sd_dir, (unsigned)sid);
        FILE *fp = fopen(path, "rb");
        if (fp != NULL) {
            fclose(fp);
            stage_bits |= (1ull << sid);
            s_count++;
        }
    }

    uint32_t bgm_bits = 0x000FFFFFu; /* All 20 disc BGM slots selectable. */

    memcpy(gSaveData + SC_SAVE_OFS_CHARABITS, chara_bits, sizeof(chara_bits));
    memcpy(gSaveData + SC_SAVE_OFS_STAGEBITS, &stage_bits, sizeof(stage_bits));
    memcpy(gSaveData + SC_SAVE_OFS_BGMBITS, &bgm_bits, sizeof(bgm_bits));

    if (out_fighters != NULL) {
        *out_fighters = f_count;
    }
    if (out_stages != NULL) {
        *out_stages = s_count;
    }
}

void sc_menu_bridge_clear_selection(void) {
    memset(&g_sel, 0, sizeof(g_sel));
    g_sel.stage_id = 8;
    g_sel.chara[0] = 0;
    g_sel.chara[1] = 1;
}

void Sc_OnBattleSetupRule(int32_t screen_mode, int32_t mode, int32_t bgm,
                          int32_t time_limit, int32_t announcer, int32_t stage) {
    g_sel.valid = 1;
    g_sel.screen_mode = screen_mode;
    g_sel.mode = mode;
    g_sel.bgm_id = bgm;
    g_sel.time_limit = time_limit;
    g_sel.announcer = announcer;
    g_sel.stage_id = stage;
}

void Sc_OnBattleSetupSide(int32_t side_no, int32_t control) {
    if (side_no == 0 || side_no == 1) {
        g_sel.side_ctrl[side_no] = control;
    }
}

void Sc_OnBattleSetupMember(int32_t side_no, int32_t idx, int32_t chara,
                            int32_t costume, int32_t cpu_level) {
    if ((side_no == 0 || side_no == 1) && idx == 0) {
        g_sel.chara[side_no] = chara;
        g_sel.costume[side_no] = costume;
        g_sel.cpu_level[side_no] = cpu_level;
    }
}

void sc_menu_bridge_get_selection(ScMenuBattleSelection *out) {
    if (out != NULL) {
        *out = g_sel;
    }
}

/* ---- Weak fallback stubs for Progress_Main modes not yet imported ---- */

static void fallback_return_to_duel(void) {
    if (gProgress != NULL) {
        int32_t mode = 38;
        memcpy(gProgress + SC_PROG_OFS_MODE, &mode, sizeof(mode));
    }
}

__attribute__((weak)) void FirstRun_Main(void) {}
__attribute__((weak)) void Movie_PlayOpening(void) { fallback_return_to_duel(); }
__attribute__((weak)) int32_t MainMenu_Run(int32_t section) { (void)section; fallback_return_to_duel(); return 1; }
__attribute__((weak)) int32_t Hist_Main(void) { fallback_return_to_duel(); return 0; }
__attribute__((weak)) int32_t Ub_Main(void) { fallback_return_to_duel(); return 0; }
__attribute__((weak)) int32_t Tour_Main(void) { fallback_return_to_duel(); return 0; }
__attribute__((weak)) int32_t TeamSel_Run(int32_t section) { (void)section; return 0; }
__attribute__((weak)) int32_t TrainMode_Main(void) { fallback_return_to_duel(); return 0; }
__attribute__((weak)) void EvoMode_Main(void) { fallback_return_to_duel(); }
__attribute__((weak)) int32_t Dc_Main(void) { fallback_return_to_duel(); return 0; }
__attribute__((weak)) void CharRefMode_Main(void) { fallback_return_to_duel(); }
__attribute__((weak)) void OptMode_Main(void) { fallback_return_to_duel(); }

/* Weak stubs for PS2 Memory Card flow referenced by Shen_Main (mode 70). */
__attribute__((weak)) void McFlow_Init(void) {}
__attribute__((weak)) void McFlow_Term(void) {}
__attribute__((weak)) void McFlow_SetDoneCb(int32_t kind, void *cb) { (void)kind; (void)cb; }
__attribute__((weak)) void McFlow_Start(int32_t kind) { (void)kind; }
__attribute__((weak)) int32_t McFlow_Update(void) { return 1; }
