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
#define SC_SAVE_OFS_CHARABITS 0x0C10u /* u64[3], bits 0..160 */
#define SC_SAVE_OFS_STAGEBITS 0x0C28u /* u64,    bits 0..34  */
#define SC_SAVE_OFS_BGMBITS   0x0C30u /* u32,    bits 0..19  */
#define SC_SAVE_OFS_DUELRULES 0x0C34u /* s32[6], DuelMenu rules */

#define SC_SAVE_MAGIC      0x56534353u /* 'SCSV' */
#define SC_SAVE_VERSION_V2 2u
#define SC_SAVE_VERSION    3u
#define SC_SAVE_BODY_SIZE  0x4000u     /* Full BT3 SaveData block (16 KiB) */

typedef struct ScSaveFileV3 {
    uint32_t magic;
    uint32_t version;
    uint32_t crc32;
    uint32_t reserved;
    uint8_t  save_data[SC_SAVE_BODY_SIZE];
} ScSaveFileV3;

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

static int g_saved_crc_valid = 0;
static uint32_t g_saved_crc = 0u;
static char g_save_dir[256] = "";
static int g_cached_unlocks_valid = 0;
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
    case 3:  /* Ending Movie (sc_video.c) */
    case 4:  /* Main Menu (main_menu.c) */
    case 6:  /* Dragon History Saga Select (history_select.c) */
    case 7:  /* Dragon History Episode List (mode_menu.c) */
    case 8:  /* Dragon History Result (history_result.c) */
    case 9:  /* Dragon History Saga Outro (history_outro.c) */
    case 10: /* Dragon History Save (history_save.c) */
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
    uint32_t hdr[2] = { 0u, 0u };
    if (fread(hdr, sizeof(uint32_t), 2u, fp) != 2u || hdr[0] != SC_SAVE_MAGIC) {
        fclose(fp);
        return 0;
    }
    rewind(fp);

    if (hdr[1] == SC_SAVE_VERSION) {
        ScSaveFileV3 *sf = (ScSaveFileV3 *)malloc(sizeof(ScSaveFileV3));
        if (sf == NULL) {
            fclose(fp);
            return 0;
        }
        size_t got = fread(sf, 1u, sizeof(*sf), fp);
        fclose(fp);
        if (got != sizeof(*sf)) {
            free(sf);
            return 0;
        }
        uint32_t expect = sc_crc32(sf->save_data, sizeof(sf->save_data));
        if (sf->crc32 != expect) {
            free(sf);
            return 0;
        }
        memcpy(gSaveData, sf->save_data, SC_SAVE_BODY_SIZE);
        /* Keep all cooked SD fighters/stages selectable in Duel without overwriting story progress. */
        sc_menu_bridge_apply_cached_unlocks();
        g_saved_crc = sc_crc32(gSaveData, SC_SAVE_BODY_SIZE);
        g_saved_crc_valid = 1;
        free(sf);
    } else if (hdr[1] == SC_SAVE_VERSION_V2 || hdr[1] == 1u) {
        ScSaveFileV2 sf;
        size_t got = fread(&sf, 1u, sizeof(sf), fp);
        fclose(fp);
        if (hdr[1] == SC_SAVE_VERSION_V2) {
            if (got != sizeof(sf)) {
                return 0;
            }
            uint32_t expect = sc_crc32((const uint8_t *)sf.duel_rules, sizeof(sf.duel_rules));
            if (sf.crc32 != expect) {
                return 0;
            }
        } else if (got != sizeof(ScSaveFileV1)) {
            return 0;
        }
        memcpy(gSaveData + SC_SAVE_OFS_DUELRULES, sf.duel_rules, sizeof(sf.duel_rules));
        g_saved_crc = sc_crc32(gSaveData, SC_SAVE_BODY_SIZE);
        g_saved_crc_valid = 1;
    } else {
        fclose(fp);
        return 0;
    }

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
    uint32_t cur_crc = sc_crc32(gSaveData, SC_SAVE_BODY_SIZE);
    if (!force && g_saved_crc_valid && cur_crc == g_saved_crc) {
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
    ScSaveFileV3 *sf = (ScSaveFileV3 *)malloc(sizeof(ScSaveFileV3));
    if (sf == NULL) {
        return 0;
    }
    sf->magic = SC_SAVE_MAGIC;
    sf->version = SC_SAVE_VERSION;
    sf->crc32 = cur_crc;
    sf->reserved = 0u;
    memcpy(sf->save_data, gSaveData, SC_SAVE_BODY_SIZE);

    (void)mkdir(dir_path, 0755);
    FILE *fp = fopen(tmp_path, "wb");
    if (fp == NULL) {
        free(sf);
        return 0;
    }
    size_t wrote = fwrite(sf, 1u, sizeof(*sf), fp);
    int flush_rc = fflush(fp);
    int close_rc = fclose(fp);
    free(sf);
    if (wrote != sizeof(*sf) || flush_rc != 0 || close_rc != 0) {
        (void)remove(tmp_path);
        return 0;
    }
    (void)remove(path); /* libctru/FAT rename fails on some SD drivers if target already exists. */
    if (rename(tmp_path, path) != 0) {
        (void)remove(tmp_path);
        return 0;
    }
    g_saved_crc = cur_crc;
    g_saved_crc_valid = 1;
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

/* ---- Weak fallback stubs for Progress_Main modes not yet imported ---- */

static void fallback_return_to_main(void) {
    if (gProgress != NULL) {
        int32_t mode = 4;
        memcpy(gProgress + SC_PROG_OFS_MODE, &mode, sizeof(mode));
    }
}

__attribute__((weak)) void FirstRun_Main(void) {}
__attribute__((weak)) void Movie_PlayOpening(void) { fallback_return_to_main(); }
__attribute__((weak)) int32_t Ub_Main(void) { fallback_return_to_main(); return 0; }
__attribute__((weak)) int32_t Tour_Main(void) { fallback_return_to_main(); return 0; }
__attribute__((weak)) int32_t TrainMode_Main(void) { fallback_return_to_main(); return 0; }
__attribute__((weak)) void EvoMode_Main(void) { fallback_return_to_main(); }
__attribute__((weak)) int32_t Dc_Main(void) { fallback_return_to_main(); return 0; }
__attribute__((weak)) void CharRefMode_Main(void) { fallback_return_to_main(); }
__attribute__((weak)) void OptMode_Main(void) { fallback_return_to_main(); }

/* Weak fallback stubs for McFlow_* (overridden by src/sc_mcflow.c on 3DS). */
__attribute__((weak)) void McFlow_Init(int32_t unused) { (void)unused; }
__attribute__((weak)) void McFlow_Term(void) {}
__attribute__((weak)) void McFlow_SetDoneCb(int32_t idx, void *cb, void *arg) { (void)idx; (void)cb; (void)arg; }
__attribute__((weak)) void McFlow_Start(int32_t mode) { (void)mode; }
__attribute__((weak)) int32_t McFlow_Update(void) { return 0; }
