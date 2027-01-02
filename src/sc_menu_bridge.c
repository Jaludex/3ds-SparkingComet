#include "sc_menu_bridge.h"
#include "sc_formats.h"
#include "sc_input.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* ---- Minimal opaque views of BT3 global state (offsets verified against BT3-Decompiled) ---- */

extern uint8_t *gProgress;
extern uint8_t *gSaveData;

/* gProgress offsets from third_party/bt3/include/menu/overlay_common.h & ub.h */
#define SC_PROG_OFS_FLAGS      0x014u
#define SC_PROG_OFS_MODE       0x018u
#define SC_PROG_OFS_UBFLAGS    0x684u /* UB_DISC_0 (1) | UB_DISC_1 (2) */
#define SC_PROG_OFS_TRAINFLAGS 0x7D4u /* MenuProgressTrain.flags (MPTRAIN_*) */
#define SC_MPROG_FIRST_RUN  0x40
#define SC_UB_DISC_ALL      0x03   /* Unlock Disc Fusion (UBZ / Ranking) on 3DS without PS2 DVD swap. */

/* gSaveData offsets from third_party/bt3/include/sys/save.h & duel_menu.c */
#define SC_SAVE_OFS_UBBLOCK   0x0208u /* 0x5B4 bytes: ubFlags, missionPages, simRank, simCleared, mission[100], survival[5], rank, course[5] */
#define SC_SAVE_UBBLOCK_SIZE  0x05B4u
#define SC_SAVE_OFS_TOURFLAGS 0x0A08u /* s32, Tournament flags */
#define SC_SAVE_OFS_TOURHOUR  0x0A0Cu /* s32, Tournament clock 0..23 */
#define SC_SAVE_OFS_TOURLEVEL 0x0A10u /* s32, Tournament difficulty 0..2 */
#define SC_SAVE_OFS_CHARABITS 0x0C10u /* u64[3], bits 0..160 */
#define SC_SAVE_OFS_STAGEBITS 0x0C28u /* u64,    bits 0..34  */
#define SC_SAVE_OFS_BGMBITS   0x0C30u /* u32,    bits 0..19  */
#define SC_SAVE_OFS_DUELRULES 0x0C34u /* s32[6], DuelMenu rules */
#define SC_SAVE_OFS_MONEY     0x3028u /* s32,    Zeni / Z-Points */

#define SC_SAVE_MAGIC     0x56534353u /* 'SCSV' */
#define SC_SAVE_VERSION   6u
#define SC_SAVE_BODY_SIZE 0x4000u     /* Full BT3 SaveData block (16 KiB) */

typedef struct ScSaveFileV6 {
    uint32_t magic;
    uint32_t version;
    uint32_t crc32;        /* CRC32 over visuals_pref + save_data */
    uint32_t visuals_pref; /* 0 = Auto (N3DS=High, O3DS=Perf), 1 = Perf, 2 = High */
    uint8_t  save_data[SC_SAVE_BODY_SIZE];
} ScSaveFileV6;

typedef struct ScSavePayloadV5 {
    int32_t  duel_rules[6];
    uint32_t visuals_pref;
    int32_t  tour_flags;
    int32_t  tour_hour;
    int32_t  tour_level;
    int32_t  money;
    uint8_t  ub_block[SC_SAVE_UBBLOCK_SIZE];
} ScSavePayloadV5;

typedef struct ScSaveFileV5 {
    uint32_t        magic;
    uint32_t        version;
    ScSavePayloadV5 payload;
    uint32_t        crc32;
} ScSaveFileV5;

typedef struct ScSaveFileV4 {
    uint32_t magic;
    uint32_t version;
    int32_t  duel_rules[6];
    uint32_t visuals_pref;
    int32_t  tour_flags;
    int32_t  tour_hour;
    int32_t  tour_level;
    int32_t  money;
    uint32_t crc32;
} ScSaveFileV4;

typedef struct ScSaveFileV3Full {
    uint32_t magic;
    uint32_t version;
    uint32_t crc32;
    uint32_t reserved;
    uint8_t  save_data[SC_SAVE_BODY_SIZE];
} ScSaveFileV3Full;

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

static int      g_saved_crc_valid = 0;
static uint32_t g_saved_crc = 0u;
static uint32_t g_saved_visuals_pref = 0u;
static uint32_t g_visuals_pref = 0u;
static char     g_save_dir[256] = "";
static int      g_cached_unlocks_valid = 0;
static uint64_t g_cached_chara_bits[3] = { 0ull, 0ull, 0ull };
static uint64_t g_cached_stage_bits = 0ull;
static uint32_t g_cached_bgm_bits = 0x000FFFFFu;

#define SC_MAX_CHARA_ID 161u
#define SC_MAX_STAGE_ID 35u

static ScMenuBattleSelection g_sel;
static int32_t g_uds_charsel_mode = 0;

void sc_menu_bridge_set_uds_charsel_mode(int32_t mode) {
    g_uds_charsel_mode = mode;
}

int32_t Sc_UdsCharSelMode(void) {
    return g_uds_charsel_mode;
}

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
    case 33: /* World Tournament Menu (tour_menu.c) */
    case 34: /* World Tournament Entry Select (entry_select.c) */
    case 35: /* World Tournament Bracket (bracket.c) */
    case 38: /* DuelMenu (duel_menu.c) */
    case 39: /* CharSel  (char_select.c) */
    case 40: /* TeamSel  (team_select.c) */
    case 41: /* Duel_Mode41 (duel.c) */
    case 44: /* Ultimate Training Menu (training.c) */
    case 45: /* Ultimate Training CharSel (CharSel_Run(2)) */
    case 48: /* Evolution Z Top Menu (evo_top.c) */
    case 49: /* Evolution Z Customize (evo_z_*.c) */
    case 50: /* Item Shop (shop.c) */
    case 53: /* Data Center Menu (dc_menu.c) */
    case 54: /* Data Center Password (dc_password.c) */
    case 55: /* Data Center Custom Character List (dc_list.c) */
    case 56: /* Data Center Replay Menu (replay_menu.c) */
    case 60: /* Character Reference (char_reference.c / char_reference_mode.c) */
    case 62: /* Options (option.c / option_mode.c) */
    case 70: /* Shenron Wish Screen (late_a.c) */
    case 71: /* Shenron Save Screen (late_a_c.c) */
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

void sc_menu_bridge_clear_train_session(void) {
    if (gProgress == NULL) {
        return;
    }
    int32_t zero = 0;
    memcpy(gProgress + SC_PROG_OFS_TRAINFLAGS, &zero, sizeof(zero));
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
    sc_menu_bridge_apply_cached_unlocks();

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
        (g_cached_stage_bits & (1ull << (uint32_t)stage)) != 0ull) {
        return stage;
    }
    for (uint32_t sid = 0u; sid < SC_MAX_STAGE_ID; ++sid) {
        if ((g_cached_stage_bits & (1ull << sid)) != 0ull) {
            return (int32_t)sid;
        }
    }
    return 0;
}

int32_t Sc_MenuClampChara(int32_t chara) {
    if (chara >= 0 && (uint32_t)chara < SC_MAX_CHARA_ID &&
        (g_cached_chara_bits[(uint32_t)chara / 64u] & (1ull << ((uint32_t)chara % 64u))) != 0ull) {
        return chara;
    }
    for (uint32_t cid = 0u; cid < SC_MAX_CHARA_ID; ++cid) {
        if ((g_cached_chara_bits[cid / 64u] & (1ull << (cid % 64u))) != 0ull) {
            return (int32_t)cid;
        }
    }
    return 0;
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
    /* Mask authentic SaveData unlock bits against cooked SD assets so progression works
     * while fighters/stages absent from SD remain safely unselectable. */
    uint64_t save_chara[3];
    uint64_t save_stage = 0ull;
    uint32_t save_bgm = 0u;
    memcpy(save_chara, gSaveData + SC_SAVE_OFS_CHARABITS, sizeof(save_chara));
    memcpy(&save_stage, gSaveData + SC_SAVE_OFS_STAGEBITS, sizeof(save_stage));
    memcpy(&save_bgm, gSaveData + SC_SAVE_OFS_BGMBITS, sizeof(save_bgm));
    for (size_t i = 0u; i < 3u; ++i) {
        save_chara[i] &= g_cached_chara_bits[i];
    }
    save_stage &= g_cached_stage_bits;
    save_bgm &= g_cached_bgm_bits;
    memcpy(gSaveData + SC_SAVE_OFS_CHARABITS, save_chara, sizeof(save_chara));
    memcpy(gSaveData + SC_SAVE_OFS_STAGEBITS, &save_stage, sizeof(save_stage));
    memcpy(gSaveData + SC_SAVE_OFS_BGMBITS, &save_bgm, sizeof(save_bgm));
}

/* ---- Konami Code unlock-all shortcut (Up Up Down Down Left Right Left Right B A) ---- */

static const uint32_t k_konami_seq[10] = {
    SC_3DS_KEY_DUP, SC_3DS_KEY_DUP,
    SC_3DS_KEY_DDOWN, SC_3DS_KEY_DDOWN,
    SC_3DS_KEY_DLEFT, SC_3DS_KEY_DRIGHT,
    SC_3DS_KEY_DLEFT, SC_3DS_KEY_DRIGHT,
    SC_3DS_KEY_B, SC_3DS_KEY_A
};
static const uint32_t k_konami_mask =
    SC_3DS_KEY_DUP | SC_3DS_KEY_DDOWN | SC_3DS_KEY_DLEFT | SC_3DS_KEY_DRIGHT |
    SC_3DS_KEY_A | SC_3DS_KEY_B | SC_3DS_KEY_X | SC_3DS_KEY_Y |
    SC_3DS_KEY_L | SC_3DS_KEY_R | SC_3DS_KEY_START | SC_3DS_KEY_SELECT;
static size_t g_konami_pos = 0u;

void sc_menu_bridge_konami_reset(void) {
    g_konami_pos = 0u;
}

uint32_t sc_menu_bridge_konami_progress(void) {
    return (uint32_t)g_konami_pos;
}

int sc_menu_bridge_konami_step(uint32_t keys_down) {
    uint32_t relevant = keys_down & k_konami_mask;
    if (relevant == 0u) {
        return 0;
    }
    if (relevant == k_konami_seq[g_konami_pos]) {
        g_konami_pos++;
        if (g_konami_pos >= (sizeof(k_konami_seq) / sizeof(k_konami_seq[0]))) {
            g_konami_pos = 0u;
            return 1;
        }
        return 0;
    }
    /* Retry from the longest matching prefix so UP,UP,UP,DOWN,... still completes. */
    if (relevant == SC_3DS_KEY_DUP) {
        g_konami_pos = (g_konami_pos >= 2u && k_konami_seq[1] == SC_3DS_KEY_DUP) ? 2u : 1u;
    } else {
        g_konami_pos = 0u;
    }
    return 0;
}

extern void Save_UnlockAll(void *opt);

int sc_menu_bridge_trigger_unlock_all(const char *base_sd_dir) {
    if (gSaveData == NULL) {
        return 0;
    }
    Save_UnlockAll(gSaveData);
    sc_menu_bridge_apply_cached_unlocks();
    if (base_sd_dir != NULL && base_sd_dir[0] != '\0') {
        return sc_menu_bridge_force_save(base_sd_dir);
    }
    return 1;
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

static uint32_t compute_save_crc(uint32_t visuals_pref, const uint8_t *save_data) {
    uint32_t crc = sc_crc32(save_data, SC_SAVE_BODY_SIZE);
    /* Mix visuals_pref deterministically via CRC32 over (visuals_pref, body_crc). */
    uint32_t pair[2] = { visuals_pref, crc };
    return sc_crc32((const uint8_t *)pair, sizeof(pair));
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
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return 0;
    }
    long fsz = ftell(fp);
    if (fsz <= 0 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return 0;
    }
    size_t file_size = (size_t)fsz;

    if (hdr[1] == SC_SAVE_VERSION && file_size == sizeof(ScSaveFileV6)) {
        ScSaveFileV6 *sf = (ScSaveFileV6 *)malloc(sizeof(ScSaveFileV6));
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
        uint32_t expect = compute_save_crc(sf->visuals_pref, sf->save_data);
        if (sf->crc32 != expect) {
            free(sf);
            return 0;
        }
        g_visuals_pref = (sf->visuals_pref <= 2u) ? sf->visuals_pref : 0u;
        memcpy(gSaveData, sf->save_data, SC_SAVE_BODY_SIZE);
        /* Keep all cooked SD fighters/stages selectable in Duel without overwriting story progress. */
        sc_menu_bridge_apply_cached_unlocks();
        free(sf);
    } else if (hdr[1] == 5u && file_size == sizeof(ScSaveFileV5)) {
        ScSaveFileV5 *v5 = (ScSaveFileV5 *)malloc(sizeof(ScSaveFileV5));
        if (v5 == NULL) {
            fclose(fp);
            return 0;
        }
        size_t got = fread(v5, 1u, sizeof(*v5), fp);
        fclose(fp);
        if (got != sizeof(*v5) ||
            v5->crc32 != sc_crc32((const uint8_t *)&v5->payload, sizeof(v5->payload))) {
            free(v5);
            return 0;
        }
        g_visuals_pref = (v5->payload.visuals_pref <= 2u) ? v5->payload.visuals_pref : 0u;
        memcpy(gSaveData + SC_SAVE_OFS_DUELRULES, v5->payload.duel_rules, sizeof(v5->payload.duel_rules));
        memcpy(gSaveData + SC_SAVE_OFS_TOURFLAGS, &v5->payload.tour_flags, sizeof(v5->payload.tour_flags));
        memcpy(gSaveData + SC_SAVE_OFS_TOURHOUR,  &v5->payload.tour_hour,  sizeof(v5->payload.tour_hour));
        memcpy(gSaveData + SC_SAVE_OFS_TOURLEVEL, &v5->payload.tour_level, sizeof(v5->payload.tour_level));
        memcpy(gSaveData + SC_SAVE_OFS_MONEY,     &v5->payload.money,      sizeof(v5->payload.money));
        memcpy(gSaveData + SC_SAVE_OFS_UBBLOCK,   v5->payload.ub_block,    sizeof(v5->payload.ub_block));
        free(v5);
    } else if (hdr[1] == 4u && file_size == sizeof(ScSaveFileV4)) {
        ScSaveFileV4 v4;
        size_t got = fread(&v4, 1u, sizeof(v4), fp);
        fclose(fp);
        if (got != sizeof(v4)) {
            return 0;
        }
        uint32_t expect = sc_crc32((const uint8_t *)v4.duel_rules,
                                   sizeof(v4.duel_rules) + sizeof(v4.visuals_pref) + sizeof(int32_t) * 4u);
        if (v4.crc32 != expect) {
            return 0;
        }
        g_visuals_pref = (v4.visuals_pref <= 2u) ? v4.visuals_pref : 0u;
        memcpy(gSaveData + SC_SAVE_OFS_DUELRULES, v4.duel_rules, sizeof(v4.duel_rules));
        memcpy(gSaveData + SC_SAVE_OFS_TOURFLAGS, &v4.tour_flags, sizeof(v4.tour_flags));
        memcpy(gSaveData + SC_SAVE_OFS_TOURHOUR,  &v4.tour_hour,  sizeof(v4.tour_hour));
        memcpy(gSaveData + SC_SAVE_OFS_TOURLEVEL, &v4.tour_level, sizeof(v4.tour_level));
        memcpy(gSaveData + SC_SAVE_OFS_MONEY,     &v4.money,      sizeof(v4.money));
    } else if (hdr[1] == 3u && file_size == sizeof(ScSaveFileV3Full)) {
        ScSaveFileV3Full *v3f = (ScSaveFileV3Full *)malloc(sizeof(ScSaveFileV3Full));
        if (v3f == NULL) {
            fclose(fp);
            return 0;
        }
        size_t got = fread(v3f, 1u, sizeof(*v3f), fp);
        fclose(fp);
        if (got != sizeof(*v3f) ||
            v3f->crc32 != sc_crc32(v3f->save_data, sizeof(v3f->save_data))) {
            free(v3f);
            return 0;
        }
        memcpy(gSaveData, v3f->save_data, SC_SAVE_BODY_SIZE);
        sc_menu_bridge_apply_cached_unlocks();
        free(v3f);
    } else if (hdr[1] == 3u && file_size == sizeof(ScSaveFileV3)) {
        ScSaveFileV3 v3;
        size_t got = fread(&v3, 1u, sizeof(v3), fp);
        fclose(fp);
        if (got != sizeof(v3)) {
            return 0;
        }
        uint32_t expect = sc_crc32((const uint8_t *)v3.duel_rules,
                                   sizeof(v3.duel_rules) + sizeof(v3.visuals_pref));
        if (v3.crc32 != expect) {
            return 0;
        }
        g_visuals_pref = (v3.visuals_pref <= 2u) ? v3.visuals_pref : 0u;
        memcpy(gSaveData + SC_SAVE_OFS_DUELRULES, v3.duel_rules, sizeof(v3.duel_rules));
    } else if (hdr[1] == 2u && file_size == sizeof(ScSaveFileV2)) {
        ScSaveFileV2 v2;
        size_t got = fread(&v2, 1u, sizeof(v2), fp);
        fclose(fp);
        if (got != sizeof(v2) ||
            v2.crc32 != sc_crc32((const uint8_t *)v2.duel_rules, sizeof(v2.duel_rules))) {
            return 0;
        }
        memcpy(gSaveData + SC_SAVE_OFS_DUELRULES, v2.duel_rules, sizeof(v2.duel_rules));
    } else if (hdr[1] == 1u && file_size == sizeof(ScSaveFileV1)) {
        ScSaveFileV1 v1;
        size_t got = fread(&v1, 1u, sizeof(v1), fp);
        fclose(fp);
        if (got != sizeof(v1)) {
            return 0;
        }
        memcpy(gSaveData + SC_SAVE_OFS_DUELRULES, v1.duel_rules, sizeof(v1.duel_rules));
    } else {
        fclose(fp);
        return 0;
    }

    g_saved_crc = compute_save_crc(g_visuals_pref, gSaveData);
    g_saved_visuals_pref = g_visuals_pref;
    g_saved_crc_valid = 1;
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
    uint32_t cur_crc = compute_save_crc(g_visuals_pref, gSaveData);
    if (!force && g_saved_crc_valid && cur_crc == g_saved_crc && g_visuals_pref == g_saved_visuals_pref) {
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
    ScSaveFileV6 *sf = (ScSaveFileV6 *)malloc(sizeof(ScSaveFileV6));
    if (sf == NULL) {
        return 0;
    }
    sf->magic = SC_SAVE_MAGIC;
    sf->version = SC_SAVE_VERSION;
    sf->crc32 = cur_crc;
    sf->visuals_pref = g_visuals_pref;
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
    g_saved_visuals_pref = g_visuals_pref;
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

extern void *gTitle;
extern void Title_Term(void);
extern void *gDuelMenu;
extern void DuelMenu_Term(void);
extern void *gTrain;
extern void Train_Term(void);
extern void *gOption;
extern void Option_Term(void);
extern void *gCharRef;
extern void CharRef_Term(void);
extern void *gEvoZ;
extern void EvoZ_Term(void);
extern void *gScActiveEvoTop;
extern void EvoTop_Term(void *m);
extern void *gShop;
extern void Shop_Term(void);
extern void *gDcSave;
extern void DcSave_Term(void);
extern void *gScActiveDcMenu;
extern void DcMenu_Term(void *menu);
extern void *gScActiveDcList;
extern void DcList_Term(void *list);
extern void *gPassWin;
extern void PassWin_Term(void);
extern void *gReplayMenu;
extern void ReplayMenu_Term(void);
extern void *gShenScene;
extern void ShenScene_Term(void);
extern void Adx_StopAll(void);
extern void Pad_SetRepeat(int32_t delay, int32_t interval);
extern void Snd_UnloadBank(uint32_t mask);
extern void Heap_Free(void *ptr);
extern void *gMenuArc0, *gMenuArc1, *gMenuArc2, *gMenuArc3;
extern void *gMenuArc4, *gMenuArc5, *gMenuArc6, *gMenuArc7;
extern void *gMenuArc8, *gMenuArc9, *gMenuArc10, *gMenuArc11;
extern void *gMenuArc12;

void sc_menu_bridge_cleanup_progress_abort(void) {
    if (gTitle != NULL) {
        Title_Term();
    }
    if (gDuelMenu != NULL) {
        DuelMenu_Term();
    }
    if (gTrain != NULL) {
        Train_Term();
    }
    if (gOption != NULL) {
        Option_Term();
    }
    if (gCharRef != NULL) {
        CharRef_Term();
    }
    if (gScActiveEvoTop != NULL) {
        EvoTop_Term(gScActiveEvoTop);
    }
    if (gEvoZ != NULL) {
        EvoZ_Term();
    }
    if (gShop != NULL) {
        Shop_Term();
    }
    if (gScActiveDcMenu != NULL) {
        DcMenu_Term(gScActiveDcMenu);
    }
    if (gScActiveDcList != NULL) {
        DcList_Term(gScActiveDcList);
    }
    if (gDcSave != NULL) {
        DcSave_Term();
    }
    if (gPassWin != NULL) {
        PassWin_Term();
    }
    if (gReplayMenu != NULL) {
        ReplayMenu_Term();
    }
    if (gShenScene != NULL) {
        ShenScene_Term();
    }
    Adx_StopAll();
    Pad_SetRepeat(0x14, 1);
    Snd_UnloadBank(2u);
    void **arcs[13] = {
        &gMenuArc0, &gMenuArc1, &gMenuArc2, &gMenuArc3,
        &gMenuArc4, &gMenuArc5, &gMenuArc6, &gMenuArc7,
        &gMenuArc8, &gMenuArc9, &gMenuArc10, &gMenuArc11,
        &gMenuArc12,
    };
    for (size_t i = 0u; i < 13u; ++i) {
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

static void fallback_return_to_main(void) {
    if (gProgress != NULL) {
        int32_t mode = 4;
        memcpy(gProgress + SC_PROG_OFS_MODE, &mode, sizeof(mode));
    }
}

__attribute__((weak)) void FirstRun_Main(void) {}
__attribute__((weak)) void Movie_PlayOpening(void) { fallback_return_to_main(); }

/* Weak fallback stubs for McFlow_* (overridden by src/sc_mcflow.c on 3DS). */
__attribute__((weak)) void McFlow_Init(int32_t unused) { (void)unused; }
__attribute__((weak)) void McFlow_Term(void) {}
__attribute__((weak)) void McFlow_SetDoneCb(int32_t idx, void *cb, void *arg) { (void)idx; (void)cb; (void)arg; }
__attribute__((weak)) void McFlow_Start(int32_t mode) { (void)mode; }
__attribute__((weak)) int32_t McFlow_Update(void) { return 0; }
