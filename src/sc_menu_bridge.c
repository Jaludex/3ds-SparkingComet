#include "sc_menu_bridge.h"
#include "sc_formats.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* ---- Minimal opaque views of BT3 global state (offsets verified against BT3-Decompiled) ---- */

extern uint8_t *gProgress;
extern uint8_t *gSaveData;

/* gProgress offsets from third_party/bt3/include/menu/overlay_common.h */
#define SC_PROG_OFS_FLAGS 0x014u
#define SC_PROG_OFS_MODE  0x018u
#define SC_MPROG_FIRST_RUN 0x40

/* gSaveData offsets from third_party/bt3/include/sys/save.h & duel_menu.c */
#define SC_SAVE_OFS_TOURFLAGS 0x0A08u /* s32, Tournament flags */
#define SC_SAVE_OFS_TOURHOUR  0x0A0Cu /* s32, Tournament clock 0..23 */
#define SC_SAVE_OFS_TOURLEVEL 0x0A10u /* s32, Tournament difficulty 0..2 */
#define SC_SAVE_OFS_CHARABITS 0x0C10u /* u64[3], bits 0..160 */
#define SC_SAVE_OFS_STAGEBITS 0x0C28u /* u64,    bits 0..34  */
#define SC_SAVE_OFS_BGMBITS   0x0C30u /* u32,    bits 0..19  */
#define SC_SAVE_OFS_DUELRULES 0x0C34u /* s32[6], DuelMenu rules */
#define SC_SAVE_OFS_MONEY     0x3028u /* s32,    Zeni balance */

#define SC_SAVE_MAGIC   0x56534353u /* 'SCSV' */
#define SC_SAVE_VERSION 4u

typedef struct ScSaveFile {
    uint32_t magic;
    uint32_t version;
    int32_t  duel_rules[6];
    uint32_t visuals_pref; /* 0 = Auto (N3DS=High, O3DS=Perf), 1 = Perf, 2 = High */
    int32_t  tour_flags;
    int32_t  tour_hour;
    int32_t  tour_level;
    int32_t  money;
    uint32_t crc32;
} ScSaveFile;

typedef struct ScSaveFileV3 {
    uint32_t magic;
    uint32_t version;
    int32_t  duel_rules[6];
    uint32_t visuals_pref;
    uint32_t crc32;
} ScSaveFileV3;

typedef struct ScSaveFileV2 {
    uint32_t magic;
    uint32_t version;
    int32_t  duel_rules[6];
    uint32_t crc32;
} ScSaveFileV2;

typedef struct ScSaveFileV1 {
    uint32_t magic;
    uint32_t version;
    int32_t  duel_rules[6];
} ScSaveFileV1;

static int      g_saved_rules_valid = 0;
static int32_t  g_saved_rules[6];
static uint32_t g_visuals_pref = 0u;
static uint32_t g_saved_visuals_pref = 0u;
static int32_t  g_saved_tour[4]; /* tour_flags, tour_hour, tour_level, money */
static char     g_save_dir[256] = "";
static int      g_cached_unlocks_valid = 0;
static uint64_t g_cached_chara_bits[3] = { 0ull, 0ull, 0ull };
static uint64_t g_cached_stage_bits = 0ull;
static uint32_t g_cached_bgm_bits = 0x000FFFFFu;

#define SC_MAX_CHARA_ID 161u
#define SC_MAX_STAGE_ID 35u

static ScMenuBattleSelection g_sel;

int32_t Sc_MenuModeEnabled(int32_t mode) {
    switch (mode) {
    case 1:  /* Title Screen (title.c) */
    case 2:  /* Opening Movie (sc_video.c) */
    case 33: /* World Tournament Menu (tour_menu.c) */
    case 34: /* World Tournament Entry Select (entry_select.c) */
    case 35: /* World Tournament Bracket (bracket.c) */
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

void sc_menu_bridge_set_first_run(int enable) {
    if (gProgress == NULL) {
        return;
    }
    int32_t flags = 0;
    memcpy(&flags, gProgress + SC_PROG_OFS_FLAGS, sizeof(flags));
    if (enable) {
        flags |= SC_MPROG_FIRST_RUN;
    } else {
        flags &= ~SC_MPROG_FIRST_RUN;
    }
    memcpy(gProgress + SC_PROG_OFS_FLAGS, &flags, sizeof(flags));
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

    /* Single directory scan is 5-10x faster than 196 sequential fopen() calls on Old 3DS SD FAT32. */
    DIR *dir = opendir(base_sd_dir);
    if (dir != NULL) {
        struct dirent *ent;
        while ((ent = readdir(dir)) != NULL) {
            const char *name = ent->d_name;
            if (strncmp(name, "fighter_", 8u) == 0 && strlen(name) == 17u &&
                strcmp(name + 11, ".scmdl") == 0 &&
                name[8] >= '0' && name[8] <= '9' &&
                name[9] >= '0' && name[9] <= '9' &&
                name[10] >= '0' && name[10] <= '9') {
                uint32_t cid = (uint32_t)((name[8] - '0') * 100 + (name[9] - '0') * 10 + (name[10] - '0'));
                if (cid < SC_MAX_CHARA_ID && (chara_bits[cid / 64u] & (1ull << (cid % 64u))) == 0ull) {
                    chara_bits[cid / 64u] |= (1ull << (cid % 64u));
                    f_count++;
                }
            } else if (strncmp(name, "stage_", 6u) == 0 && strlen(name) == 14u &&
                       strcmp(name + 8, ".scstg") == 0 &&
                       name[6] >= '0' && name[6] <= '9' &&
                       name[7] >= '0' && name[7] <= '9') {
                uint32_t sid = (uint32_t)((name[6] - '0') * 10 + (name[7] - '0'));
                if (sid < SC_MAX_STAGE_ID && (stage_bits & (1ull << sid)) == 0ull) {
                    stage_bits |= (1ull << sid);
                    s_count++;
                }
            }
        }
        closedir(dir);
    } else {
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
    }

    uint32_t bgm_bits = 0x000FFFFFu; /* All 20 disc BGM slots selectable. */

    memcpy(g_cached_chara_bits, chara_bits, sizeof(chara_bits));
    g_cached_stage_bits = stage_bits;
    g_cached_bgm_bits = bgm_bits;
    g_cached_unlocks_valid = 1;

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

uint32_t sc_menu_bridge_get_visuals_pref(void) {
    return g_visuals_pref;
}

void sc_menu_bridge_set_visuals_pref(uint32_t pref) {
    g_visuals_pref = (pref <= 2u) ? pref : 0u;
}

int sc_menu_bridge_resolve_high_visuals(int is_new_3ds) {
    if (g_visuals_pref == 1u) return 0;
    if (g_visuals_pref == 2u) return 1;
    return is_new_3ds ? 1 : 0;
}

void sc_menu_bridge_apply_cached_unlocks(void) {
    if (gSaveData == NULL || !g_cached_unlocks_valid) {
        return;
    }
    memcpy(gSaveData + SC_SAVE_OFS_CHARABITS, g_cached_chara_bits, sizeof(g_cached_chara_bits));
    memcpy(gSaveData + SC_SAVE_OFS_STAGEBITS, &g_cached_stage_bits, sizeof(g_cached_stage_bits));
    memcpy(gSaveData + SC_SAVE_OFS_BGMBITS, &g_cached_bgm_bits, sizeof(g_cached_bgm_bits));
}

void sc_menu_bridge_set_save_dir(const char *base_sd_dir) {
    if (base_sd_dir == NULL) {
        g_save_dir[0] = '\0';
        return;
    }
    snprintf(g_save_dir, sizeof(g_save_dir), "%s", base_sd_dir);
}

const char *sc_menu_bridge_get_save_dir(void) {
    return g_save_dir;
}

int sc_menu_bridge_save_exists(const char *base_sd_dir) {
    if (base_sd_dir == NULL || base_sd_dir[0] == '\0') {
        return 0;
    }
    char path[384];
    int n = snprintf(path, sizeof(path), "%s/save/save.bin", base_sd_dir);
    if (n <= 0 || (size_t)n >= sizeof(path)) {
        return 0;
    }
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return 0;
    }
    fclose(fp);
    return 1;
}

int sc_menu_bridge_load_save(const char *base_sd_dir) {
    if (gSaveData == NULL || base_sd_dir == NULL) {
        return 0;
    }
    char path[384];
    snprintf(path, sizeof(path), "%s/save/save.bin", base_sd_dir);
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return 0;
    }
    ScSaveFile sf;
    memset(&sf, 0, sizeof(sf));
    size_t got = fread(&sf, 1u, sizeof(sf), fp);
    fclose(fp);
    int has_tour = 0;
    uint32_t loaded_vis = 0u;
    if (got == sizeof(sf) && sf.magic == SC_SAVE_MAGIC && sf.version == SC_SAVE_VERSION) {
        uint32_t expect = sc_crc32((const uint8_t *)sf.duel_rules,
                                   sizeof(sf.duel_rules) + sizeof(sf.visuals_pref) + sizeof(int32_t) * 4u);
        if (sf.crc32 != expect) {
            return 0;
        }
        loaded_vis = (sf.visuals_pref <= 2u) ? sf.visuals_pref : 0u;
        has_tour = 1;
    } else if (got == sizeof(ScSaveFileV3) && sf.magic == SC_SAVE_MAGIC && sf.version == 3u) {
        ScSaveFileV3 v3;
        memcpy(&v3, &sf, sizeof(v3));
        uint32_t expect = sc_crc32((const uint8_t *)v3.duel_rules,
                                   sizeof(v3.duel_rules) + sizeof(v3.visuals_pref));
        if (v3.crc32 != expect) {
            return 0;
        }
        loaded_vis = (v3.visuals_pref <= 2u) ? v3.visuals_pref : 0u;
    } else if (got == sizeof(ScSaveFileV2) && sf.magic == SC_SAVE_MAGIC && sf.version == 2u) {
        ScSaveFileV2 v2;
        memcpy(&v2, &sf, sizeof(v2));
        uint32_t expect = sc_crc32((const uint8_t *)v2.duel_rules, sizeof(v2.duel_rules));
        if (v2.crc32 != expect) {
            return 0;
        }
    } else if (got == sizeof(ScSaveFileV1) && sf.magic == SC_SAVE_MAGIC && sf.version == 1u) {
        /* Accept legacy v1 save once; next save upgrades it atomically to v3 with CRC32. */
    } else {
        return 0;
    }
    memcpy(gSaveData + SC_SAVE_OFS_DUELRULES, sf.duel_rules, sizeof(sf.duel_rules));
    memcpy(g_saved_rules, sf.duel_rules, sizeof(g_saved_rules));
    if (has_tour) {
        memcpy(gSaveData + SC_SAVE_OFS_TOURFLAGS, &sf.tour_flags, sizeof(int32_t));
        memcpy(gSaveData + SC_SAVE_OFS_TOURHOUR,  &sf.tour_hour,  sizeof(int32_t));
        memcpy(gSaveData + SC_SAVE_OFS_TOURLEVEL, &sf.tour_level, sizeof(int32_t));
        memcpy(gSaveData + SC_SAVE_OFS_MONEY,     &sf.money,      sizeof(int32_t));
        g_saved_tour[0] = sf.tour_flags;
        g_saved_tour[1] = sf.tour_hour;
        g_saved_tour[2] = sf.tour_level;
        g_saved_tour[3] = sf.money;
    } else {
        memcpy(&g_saved_tour[0], gSaveData + SC_SAVE_OFS_TOURFLAGS, sizeof(int32_t));
        memcpy(&g_saved_tour[1], gSaveData + SC_SAVE_OFS_TOURHOUR,  sizeof(int32_t));
        memcpy(&g_saved_tour[2], gSaveData + SC_SAVE_OFS_TOURLEVEL, sizeof(int32_t));
        memcpy(&g_saved_tour[3], gSaveData + SC_SAVE_OFS_MONEY,     sizeof(int32_t));
    }
    g_visuals_pref = loaded_vis;
    g_saved_visuals_pref = loaded_vis;
    g_saved_rules_valid = 1;
    if (gProgress != NULL) {
        int32_t flags = 0;
        memcpy(&flags, gProgress + SC_PROG_OFS_FLAGS, sizeof(flags));
        flags |= 0x08; /* MPROG_SAVE_LOADED: enable Continue and default cursor to Continue */
        memcpy(gProgress + SC_PROG_OFS_FLAGS, &flags, sizeof(flags));
    }
    return 1;
}

static int save_prefs_internal(const char *base_sd_dir, int force) {
    if (gSaveData == NULL || base_sd_dir == NULL) {
        return 0;
    }
    int32_t cur_rules[6];
    int32_t cur_tour[4];
    memcpy(cur_rules, gSaveData + SC_SAVE_OFS_DUELRULES, sizeof(cur_rules));
    memcpy(&cur_tour[0], gSaveData + SC_SAVE_OFS_TOURFLAGS, sizeof(int32_t));
    memcpy(&cur_tour[1], gSaveData + SC_SAVE_OFS_TOURHOUR,  sizeof(int32_t));
    memcpy(&cur_tour[2], gSaveData + SC_SAVE_OFS_TOURLEVEL, sizeof(int32_t));
    memcpy(&cur_tour[3], gSaveData + SC_SAVE_OFS_MONEY,     sizeof(int32_t));
    if (!force && g_saved_rules_valid &&
        g_visuals_pref == g_saved_visuals_pref &&
        memcmp(cur_rules, g_saved_rules, sizeof(cur_rules)) == 0 &&
        memcmp(cur_tour, g_saved_tour, sizeof(cur_tour)) == 0) {
        return 1;
    }
    char dir_path[384];
    char path[384];
    char tmp_path[392];
    int n_dir = snprintf(dir_path, sizeof(dir_path), "%s/save", base_sd_dir);
    int n_path = snprintf(path, sizeof(path), "%s/save/save.bin", base_sd_dir);
    int n_tmp = snprintf(tmp_path, sizeof(tmp_path), "%s/save/save.bin.tmp", base_sd_dir);
    if (n_dir <= 0 || (size_t)n_dir >= sizeof(dir_path) ||
        n_path <= 0 || (size_t)n_path >= sizeof(path) ||
        n_tmp <= 0 || (size_t)n_tmp >= sizeof(tmp_path)) {
        return 0;
    }
    (void)mkdir(dir_path, 0755);
    FILE *fp = fopen(tmp_path, "wb");
    if (fp == NULL) {
        return 0;
    }
    ScSaveFile sf;
    sf.magic = SC_SAVE_MAGIC;
    sf.version = SC_SAVE_VERSION;
    memcpy(sf.duel_rules, cur_rules, sizeof(sf.duel_rules));
    sf.visuals_pref = g_visuals_pref;
    sf.tour_flags = cur_tour[0];
    sf.tour_hour  = cur_tour[1];
    sf.tour_level = cur_tour[2];
    sf.money      = cur_tour[3];
    sf.crc32 = sc_crc32((const uint8_t *)sf.duel_rules,
                        sizeof(sf.duel_rules) + sizeof(sf.visuals_pref) + sizeof(int32_t) * 4u);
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
    memcpy(g_saved_rules, cur_rules, sizeof(g_saved_rules));
    memcpy(g_saved_rules, cur_rules, sizeof(g_saved_rules));
    memcpy(g_saved_tour, cur_tour, sizeof(g_saved_tour));
    g_saved_visuals_pref = g_visuals_pref;
    g_saved_rules_valid = 1;
    if (gProgress != NULL) {
        int32_t flags = 0;
        memcpy(&flags, gProgress + SC_PROG_OFS_FLAGS, sizeof(flags));
        flags |= 0x08; /* MPROG_SAVE_LOADED */
        memcpy(gProgress + SC_PROG_OFS_FLAGS, &flags, sizeof(flags));
    }
    return 1;
}

int sc_menu_bridge_save_prefs(const char *base_sd_dir) {
    return save_prefs_internal(base_sd_dir, 0);
}

int sc_menu_bridge_force_save(const char *base_sd_dir) {
    return save_prefs_internal(base_sd_dir, 1);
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
extern void Pad_SetRepeat(int32_t delay, int32_t interval);
extern void Snd_UnloadBank(uint32_t mask);
extern void Heap_Free(void *ptr);
extern void *gMenuArc0;
extern void *gMenuArc1;
extern void *gMenuArc2;
extern void *gMenuArc3;
extern void *gMenuArc4;
extern void *gMenuArc5;
extern void *gMenuArc6;
extern void *gMenuArc7;
extern void *gMenuArc8;
extern void *gMenuArc9;
extern void *gMenuArc10;
extern void *gMenuArc11;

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
    for (size_t i = 0u; i < 12u; ++i) {
        if (*arcs[i] != NULL) {
            Heap_Free(*arcs[i]);
            *arcs[i] = NULL;
        }
    }
}

/* Default weak seam for future nwm:UDS multiplayer tournament brackets. */
__attribute__((weak)) int32_t Sc_TourOnPvpMatchSetup(int32_t tour_id, int32_t round_idx,
                                                     int32_t chara0, int32_t chara1, int32_t stage_id) {
    (void)tour_id;
    (void)round_idx;
    (void)chara0;
    (void)chara1;
    (void)stage_id;
    return 0;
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
/* Return 0 so Progress_Main transitions cleanly back to Title (mode 1) until MainMenu is ported. */
__attribute__((weak)) int32_t MainMenu_Run(int32_t section) { (void)section; return 0; }
__attribute__((weak)) int32_t Hist_Main(void) { fallback_return_to_duel(); return 0; }
__attribute__((weak)) int32_t Ub_Main(void) { fallback_return_to_duel(); return 0; }
__attribute__((weak)) int32_t TrainMode_Main(void) { fallback_return_to_duel(); return 0; }
__attribute__((weak)) void EvoMode_Main(void) { fallback_return_to_duel(); }
__attribute__((weak)) int32_t Dc_Main(void) { fallback_return_to_duel(); return 0; }
__attribute__((weak)) void CharRefMode_Main(void) { fallback_return_to_duel(); }
__attribute__((weak)) void OptMode_Main(void) { fallback_return_to_duel(); }

/* Weak fallback stubs for McFlow_* (overridden by src/sc_mcflow.c on 3DS). */
__attribute__((weak)) void McFlow_Init(int32_t unused) { (void)unused; }
__attribute__((weak)) void McFlow_Term(void) {}
__attribute__((weak)) void McFlow_SetDoneCb(int32_t idx, void *cb, void *arg) { (void)idx; (void)cb; (void)arg; }
__attribute__((weak)) void McFlow_Start(int32_t mode) { (void)mode; }
__attribute__((weak)) int32_t McFlow_Update(void) { return 0; }
