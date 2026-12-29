#include "sc_menu_bridge.h"
#include "sc_formats.h"

#include <stdio.h>
#include <string.h>

/* ---- Minimal opaque views of BT3 global state (offsets verified against BT3-Decompiled) ---- */

extern uint8_t *gProgress;
extern uint8_t *gSaveData;

/* gProgress offsets from third_party/bt3/include/menu/overlay_common.h & ub.h */
#define SC_PROG_OFS_FLAGS   0x014u
#define SC_PROG_OFS_MODE    0x018u
#define SC_PROG_OFS_UBFLAGS 0x684u /* UB_DISC_0 (1) | UB_DISC_1 (2) */
#define SC_MPROG_FIRST_RUN  0x40
#define SC_UB_DISC_ALL      0x03   /* Unlock Disc Fusion (UBZ / Ranking) on 3DS without PS2 DVD swap. */

/* gSaveData offsets from third_party/bt3/include/sys/save.h & duel_menu.c */
#define SC_SAVE_OFS_UBBLOCK   0x0208u /* 0x5B4 bytes: ubFlags, missionPages, simRank, simCleared, mission[100], survival[5], rank, course[5] */
#define SC_SAVE_UBBLOCK_SIZE  0x05B4u
#define SC_SAVE_OFS_CHARABITS 0x0C10u /* u64[3], bits 0..160 */
#define SC_SAVE_OFS_STAGEBITS 0x0C28u /* u64,    bits 0..34  */
#define SC_SAVE_OFS_BGMBITS   0x0C30u /* u32,    bits 0..19  */
#define SC_SAVE_OFS_DUELRULES 0x0C34u /* s32[6], DuelMenu rules */
#define SC_SAVE_OFS_MONEY     0x3028u /* s32, Z-Points */

#define SC_SAVE_MAGIC   0x56534353u /* 'SCSV' */
#define SC_SAVE_VERSION 3u

typedef struct ScSavePayloadV3 {
    int32_t duel_rules[6];
    int32_t money;
    uint8_t ub_block[SC_SAVE_UBBLOCK_SIZE];
} ScSavePayloadV3;

typedef struct ScSaveFile {
    uint32_t magic;
    uint32_t version;
    ScSavePayloadV3 payload;
    uint32_t crc32;
} ScSaveFile;

typedef struct ScSaveFileV2 {
    uint32_t magic;
    uint32_t version;
    int32_t duel_rules[6];
    uint32_t crc32;
} ScSaveFileV2;

typedef struct ScSaveFileV1 {
    uint32_t magic;
    uint32_t version;
    int32_t duel_rules[6];
} ScSaveFileV1;

static int g_saved_valid = 0;
static ScSavePayloadV3 g_saved_payload;
static uint64_t g_unlocked_chara_bits[3] = { 0ull, 0ull, 0ull };
static uint64_t g_unlocked_stage_bits = 0ull;

#define SC_MAX_CHARA_ID 161u
#define SC_MAX_STAGE_ID 35u

static ScMenuBattleSelection g_sel;

int32_t Sc_MenuModeEnabled(int32_t mode) {
    switch (mode) {
    case 1:  /* Title Screen (title.c) */
    case 13: /* UbMenu (ub_menu.c) */
    case 14: /* MisSel (mission_select.c) */
    case 15: /* Mission SoloSel / UbTeamSel */
    case 16: /* MisResult (mission_result.c) */
    case 17: /* SurvSel (survival_select.c) */
    case 18: /* Survival SoloSel */
    case 19: /* SurvResult (survival_result.c) */
    case 20: /* SimTop (sim_top.c) */
    case 21: /* Sim Dragon SoloSel */
    case 22: /* SimDay (sim_day.c) */
    case 23: /* SimResult (sim_result.c) */
    case 24: /* DiscFusion (disc_fusion.c) */
    case 25: /* Ranking SoloSel */
    case 26: /* UbRank (ub_rank.c) */
    case 27: /* UbResult (ub_result.c) */
    case 28: /* UbzSel (ubz_select.c) */
    case 29: /* UBZ SoloSel */
    case 30: /* UBZ UbResult */
    case 38: /* DuelMenu (duel_menu.c) */
    case 39: /* CharSel  (char_select.c) */
    case 40: /* TeamSel  (team_select.c) */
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

    memcpy(g_unlocked_chara_bits, chara_bits, sizeof(chara_bits));
    g_unlocked_stage_bits = stage_bits;
    memcpy(gSaveData + SC_SAVE_OFS_CHARABITS, chara_bits, sizeof(chara_bits));
    memcpy(gSaveData + SC_SAVE_OFS_STAGEBITS, &stage_bits, sizeof(stage_bits));
    memcpy(gSaveData + SC_SAVE_OFS_BGMBITS, &bgm_bits, sizeof(bgm_bits));

    if (gProgress != NULL) {
        int32_t ub_flags = 0;
        memcpy(&ub_flags, gProgress + SC_PROG_OFS_UBFLAGS, sizeof(ub_flags));
        ub_flags |= SC_UB_DISC_ALL;
        memcpy(gProgress + SC_PROG_OFS_UBFLAGS, &ub_flags, sizeof(ub_flags));
    }

    if (out_fighters != NULL) {
        *out_fighters = f_count;
    }
    if (out_stages != NULL) {
        *out_stages = s_count;
    }
}

int32_t Sc_MenuClampStage(int32_t stage) {
    if (stage >= 0 && (uint32_t)stage < SC_MAX_STAGE_ID &&
        (g_unlocked_stage_bits & (1ull << (uint32_t)stage)) != 0ull) {
        return stage;
    }
    for (uint32_t sid = 0u; sid < SC_MAX_STAGE_ID; ++sid) {
        if ((g_unlocked_stage_bits & (1ull << sid)) != 0ull) {
            return (int32_t)sid;
        }
    }
    return 0;
}

int32_t Sc_MenuClampChara(int32_t chara) {
    if (chara >= 0 && (uint32_t)chara < SC_MAX_CHARA_ID &&
        (g_unlocked_chara_bits[(uint32_t)chara / 64u] & (1ull << ((uint32_t)chara % 64u))) != 0ull) {
        return chara;
    }
    for (uint32_t cid = 0u; cid < SC_MAX_CHARA_ID; ++cid) {
        if ((g_unlocked_chara_bits[cid / 64u] & (1ull << (cid % 64u))) != 0ull) {
            return (int32_t)cid;
        }
    }
    return 0;
}

static void capture_save_payload(ScSavePayloadV3 *out) {
    memcpy(out->duel_rules, gSaveData + SC_SAVE_OFS_DUELRULES, sizeof(out->duel_rules));
    memcpy(&out->money, gSaveData + SC_SAVE_OFS_MONEY, sizeof(out->money));
    memcpy(out->ub_block, gSaveData + SC_SAVE_OFS_UBBLOCK, sizeof(out->ub_block));
}

int sc_menu_bridge_load_save(const char *base_sd_dir) {
    if (gSaveData == NULL || base_sd_dir == NULL) {
        return 0;
    }
    char path[384];
    snprintf(path, sizeof(path), "%s/save.bin", base_sd_dir);
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return 0;
    }
    ScSaveFile sf;
    size_t got = fread(&sf, 1u, sizeof(sf), fp);
    fclose(fp);
    if (got == sizeof(sf) && sf.magic == SC_SAVE_MAGIC && sf.version == SC_SAVE_VERSION) {
        uint32_t expect = sc_crc32((const uint8_t *)&sf.payload, sizeof(sf.payload));
        if (sf.crc32 != expect) {
            return 0;
        }
        memcpy(gSaveData + SC_SAVE_OFS_DUELRULES, sf.payload.duel_rules, sizeof(sf.payload.duel_rules));
        memcpy(gSaveData + SC_SAVE_OFS_MONEY, &sf.payload.money, sizeof(sf.payload.money));
        memcpy(gSaveData + SC_SAVE_OFS_UBBLOCK, sf.payload.ub_block, sizeof(sf.payload.ub_block));
        g_saved_payload = sf.payload;
        g_saved_valid = 1;
        return 1;
    }
    if (got == sizeof(ScSaveFileV2)) {
        ScSaveFileV2 v2;
        memcpy(&v2, &sf, sizeof(v2));
        if (v2.magic == SC_SAVE_MAGIC && v2.version == 2u) {
            uint32_t expect = sc_crc32((const uint8_t *)v2.duel_rules, sizeof(v2.duel_rules));
            if (v2.crc32 != expect) {
                return 0;
            }
            memcpy(gSaveData + SC_SAVE_OFS_DUELRULES, v2.duel_rules, sizeof(v2.duel_rules));
            capture_save_payload(&g_saved_payload);
            g_saved_valid = 1;
            return 1;
        }
    }
    if (got == sizeof(ScSaveFileV1)) {
        ScSaveFileV1 v1;
        memcpy(&v1, &sf, sizeof(v1));
        if (v1.magic == SC_SAVE_MAGIC && v1.version == 1u) {
            memcpy(gSaveData + SC_SAVE_OFS_DUELRULES, v1.duel_rules, sizeof(v1.duel_rules));
            capture_save_payload(&g_saved_payload);
            g_saved_valid = 1;
            return 1;
        }
    }
    return 0;
}

int sc_menu_bridge_save_prefs(const char *base_sd_dir) {
    if (gSaveData == NULL || base_sd_dir == NULL) {
        return 0;
    }
    ScSavePayloadV3 cur;
    capture_save_payload(&cur);
    if (g_saved_valid && memcmp(&cur, &g_saved_payload, sizeof(cur)) == 0) {
        return 1;
    }
    char path[384];
    char tmp_path[392];
    int n_path = snprintf(path, sizeof(path), "%s/save.bin", base_sd_dir);
    int n_tmp = snprintf(tmp_path, sizeof(tmp_path), "%s/save.bin.tmp", base_sd_dir);
    if (n_path <= 0 || (size_t)n_path >= sizeof(path) ||
        n_tmp <= 0 || (size_t)n_tmp >= sizeof(tmp_path)) {
        return 0;
    }
    FILE *fp = fopen(tmp_path, "wb");
    if (fp == NULL) {
        return 0;
    }
    ScSaveFile sf;
    sf.magic = SC_SAVE_MAGIC;
    sf.version = SC_SAVE_VERSION;
    sf.payload = cur;
    sf.crc32 = sc_crc32((const uint8_t *)&sf.payload, sizeof(sf.payload));
    size_t wrote = fwrite(&sf, 1u, sizeof(sf), fp);
    int flush_rc = fflush(fp);
    int close_rc = fclose(fp);
    if (wrote != sizeof(sf) || flush_rc != 0 || close_rc != 0) {
        (void)remove(tmp_path);
        return 0;
    }
    (void)remove(path); /* libctru/FAT rename fails on some SD drivers if target already exists. */
    if (rename(tmp_path, path) != 0) {
        (void)remove(tmp_path);
        return 0;
    }
    g_saved_payload = cur;
    g_saved_valid = 1;
    return 1;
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

extern void *gTitle;
extern void Title_Term(void);
extern void *gDuelMenu;
extern void DuelMenu_Term(void);
extern void Adx_StopAll(void);
extern void Pad_SetRepeat(int32_t delay, int32_t rate);
extern void Snd_UnloadBank(uint32_t bank);
extern void Heap_Free(void *ptr);
extern void *gMenuArc0, *gMenuArc1, *gMenuArc2, *gMenuArc3;
extern void *gMenuArc4, *gMenuArc5, *gMenuArc6, *gMenuArc7;
extern void *gMenuArc8, *gMenuArc9, *gMenuArc10, *gMenuArc11;

void sc_menu_bridge_cleanup_progress_abort(void) {
    if (gTitle != NULL) {
        Title_Term();
    }
    if (gDuelMenu != NULL) {
        DuelMenu_Term();
    }
    Adx_StopAll();
    Pad_SetRepeat(0x14, 1);
    Snd_UnloadBank(2u);
    void **arcs[12] = {
        &gMenuArc0, &gMenuArc1, &gMenuArc2, &gMenuArc3,
        &gMenuArc4, &gMenuArc5, &gMenuArc6, &gMenuArc7,
        &gMenuArc8, &gMenuArc9, &gMenuArc10, &gMenuArc11,
    };
    for (int i = 0; i < 12; ++i) {
        if (*arcs[i] != NULL) {
            Heap_Free(*arcs[i]);
            *arcs[i] = NULL;
        }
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
/* Return 0 when MainMenu is not yet linked so backing out of Ub_Main returns cleanly to Title (mode 1). */
__attribute__((weak)) int32_t MainMenu_Run(int32_t section) { (void)section; return 0; }
__attribute__((weak)) int32_t Hist_Main(void) { fallback_return_to_duel(); return 0; }
__attribute__((weak)) int32_t Tour_Main(void) { fallback_return_to_duel(); return 0; }
__attribute__((weak)) int32_t TrainMode_Main(void) { fallback_return_to_duel(); return 0; }
__attribute__((weak)) void EvoMode_Main(void) { fallback_return_to_duel(); }
__attribute__((weak)) int32_t Dc_Main(void) { fallback_return_to_duel(); return 0; }
__attribute__((weak)) void CharRefMode_Main(void) { fallback_return_to_duel(); }
__attribute__((weak)) void OptMode_Main(void) { fallback_return_to_duel(); }

/* 3DS SDMC-backed Memory Card flow stubs: McFlow_Update() returns 0 (idle) and dispatches done cb on start. */
typedef void (*ScMcFlowDoneCb)(void *arg);
static ScMcFlowDoneCb g_mc_done_cb = NULL;
static void *g_mc_done_arg = NULL;
static int g_mc_pending = 0;

__attribute__((weak)) void McFlow_Init(void) {
    g_mc_done_cb = NULL;
    g_mc_done_arg = NULL;
    g_mc_pending = 0;
}
__attribute__((weak)) void McFlow_Term(void) {
    g_mc_done_cb = NULL;
    g_mc_done_arg = NULL;
    g_mc_pending = 0;
}
__attribute__((weak)) void McFlow_SetDoneCb(int32_t kind, void *cb, void *arg) {
    (void)kind;
    g_mc_done_cb = (ScMcFlowDoneCb)cb;
    g_mc_done_arg = arg;
}
__attribute__((weak)) void McFlow_Start(int32_t kind) {
    (void)kind;
    g_mc_pending = 1;
}
__attribute__((weak)) int32_t McFlow_Update(void) {
    if (g_mc_pending) {
        g_mc_pending = 0;
        if (g_mc_done_cb != NULL) {
            g_mc_done_cb(g_mc_done_arg);
        }
    }
    return 0;
}
