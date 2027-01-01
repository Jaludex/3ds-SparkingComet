/*
 * Native 3DS McFlow implementation driving BT3's authentic Dialog_* UI (third_party/bt3/src/menu/dialog.c).
 *
 * Replaces PS2 Memory Card (PS2) slot checks with direct SDMC save/save.bin and save/replay_<0..6>.bin
 * operations while preserving BT3's exact English prompt strings (from Dialog_GetTitleTable(), without
 * "MEMORY CARD slot 1" headers), non-blocking busy-message staging, Yes/No confirmation controls, SFX,
 * and callback contract (including per-mode callbacks for ReplayMenu modes 5..9).
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "sc_formats.h"
#include "sc_menu_bridge.h"

/* BT3 Dialog & Save symbols (compiled in libbt3core.a / libbt3menu.a). */
#define SC_DIALOG_CMD_OPEN      0
#define SC_DIALOG_CMD_CLOSE     1
#define SC_DIALOG_RESULT_FIRST  1
#define SC_DIALOG_RESULT_SECOND (-2)
#define SC_DIALOG_RESULT_CANCEL (-1)

/* Authentic English message indices inside Dialog_GetTitleTable() (0x1C2 sec 0 sub[11] part 6). */
#define SC_MSG_LOAD_LOST        4   /* "Current settings will be lost\nif you load this save data. OK?" */
#define SC_MSG_CREATED_OK       11  /* "Save file successfully created." */
#define SC_MSG_SAVE_ASK         13  /* "Save game data?" */
#define SC_MSG_OVERWRITE_ASK    14  /* "Save data already exists.\nWould you like to overwrite the data?" */
#define SC_MSG_SAVE_OK          17  /* "Save successful." */
#define SC_MSG_SAVE_FAIL        18  /* "Save failed..." */
#define SC_MSG_LOAD_OK          21  /* "Load successful." */

/* Clean 3DS-specific busy / replay messages (replaces PS2 "Do not remove memory card (PS2)" wording). */
#define SC_BUSY_CREATING        0
#define SC_BUSY_SAVING          1
#define SC_BUSY_LOADING         2
#define SC_MSG_REPLAY_SAVE_ASK  3
#define SC_MSG_REPLAY_OVERWRITE 4
#define SC_MSG_REPLAY_LOAD_ASK  5
#define SC_MSG_REPLAY_SAVING    6
#define SC_MSG_REPLAY_LOADING   7
#define SC_MSG_REPLAY_LEAVE_ASK 8
#define SC_MSG_CUSTOM_COUNT     9

#define SC_MCFLOW_MODE_SAVE        0
#define SC_MCFLOW_MODE_LOAD        1
#define SC_MCFLOW_MODE_NEW_SAVE    3
#define SC_MCFLOW_MODE_SAVE_ALT    4
#define SC_MCFLOW_MODE_REPLAY_SAVE 5
#define SC_MCFLOW_MODE_REPLAY_LOAD 6
#define SC_MCFLOW_MODE_REPLAY_SCAN 7
#define SC_MCFLOW_MODE_REPLAY_ASK  8
#define SC_MCFLOW_MODE_REPLAY_REM  9
#define SC_MCFLOW_MODE_MAX         10

#define SC_REPLAY_SLOT_COUNT    7
#define SC_REPLAY_MAGIC         0x50524353u /* 'SCRP' */
#define SC_REPLAY_VERSION       1u
#define SC_PROG_OFS_REPLAYS     0x69Cu /* ZaProgress.replay[7], each 0x2C bytes */
#define SC_REPLAY_SLOT_STRIDE   0x2Cu
#define SC_REPLAY_EMPTY_CHARA   0xA4

/* BattleSetup layout inside BtlReplay (verified against third_party/bt3/include/battle/battle.h). */
#define SC_BTL_SIDE_OFS         0x0C0u
#define SC_BTL_SIDE_STRIDE      0x270u
#define SC_BTL_MEMBER_OFS       0x004u
#define SC_BTL_MEMBER_STRIDE    0x064u

#define SC_BUSY_PRE_IO_FRAMES   10
#define SC_BUSY_POST_IO_FRAMES  22
#define SC_NOTICE_MIN_FRAMES    12
#define SC_NOTICE_AUTO_FRAMES   50

typedef void (*ScMcFlowCb)(void *arg);

typedef struct ScReplayFileHdr {
    uint32_t magic;
    uint32_t version;
    uint32_t crc32;
    uint32_t payload_size;
} ScReplayFileHdr;

extern uint8_t *gProgress;
extern uint8_t *gSaveData;
extern void Save_SetDefaults(void *opt);
extern void SndOpt_Apply(void);
extern void *BattleReplay_GetBuffer(int32_t *size);
extern int32_t BattleReplay_Load(void *buf, int32_t size);

extern void Dialog_Draw(int32_t visible);
extern void Dialog_Start(int32_t cmd);
extern int32_t Dialog_Input(int32_t allow_cancel);
extern void Dialog_SetChoices(int32_t on);
extern void Dialog_SetLayout(int32_t layout);
extern void Dialog_SetMsgTable(uint32_t *tbl);
extern void Dialog_SetMsg(int32_t idx);
extern void Dialog_SetTitle(int32_t idx);
extern void Dialog_SetCursor(int32_t choice);
extern int32_t Dialog_IsOpen(void);
extern int32_t Dialog_IsClosed(void);
extern uint32_t *Dialog_GetTitleTable(void);
extern void Snd_PlaySe(uint32_t mask, int32_t id);

/* Pad.gamePressed offset verified against third_party/bt3/include/sys/pad.h (+0x18C). */
extern uint8_t gPad[];
#define SC_PAD0_PRESSED() (*(const uint32_t *)(const void *)(gPad + 0x18Cu))

/* Small in-RAM BT3 UTF-16LE message table (same layout as Dialog_GetTitleTable()). */
static uint32_t g_busy_msg_tbl[512];
static int g_busy_msg_ready = 0;

static void mcf_build_busy_table(void) {
    if (g_busy_msg_ready) {
        return;
    }
    static const char *const k_msgs[SC_MSG_CUSTOM_COUNT] = {
        "Creating save data...\nPlease do not power off.",
        "Saving data...\nPlease do not power off.",
        "Loading data...\nPlease wait.",
        "Save replay data\nto this slot?",
        "Replay data already exists.\nOverwrite this slot?",
        "Load this replay data?",
        "Saving replay...\nPlease do not power off.",
        "Loading replay...\nPlease wait.",
        "Exit without saving\nthe replay data?"
    };
    memset(g_busy_msg_tbl, 0, sizeof(g_busy_msg_tbl));
    g_busy_msg_tbl[0] = SC_MSG_CUSTOM_COUNT;
    uint32_t byte_ofs = (1u + SC_MSG_CUSTOM_COUNT) * 4u; /* header: count + offsets */
    uint8_t *base = (uint8_t *)g_busy_msg_tbl;
    for (uint32_t i = 0u; i < SC_MSG_CUSTOM_COUNT; ++i) {
        byte_ofs = (byte_ofs + 3u) & ~3u;
        g_busy_msg_tbl[i + 1u] = byte_ofs;
        uint16_t *dst = (uint16_t *)(void *)(base + byte_ofs);
        uint32_t pos = 0u;
        dst[pos++] = 0xFEFFu;
        for (const char *s = k_msgs[i]; *s != '\0'; ++s) {
            dst[pos++] = (uint16_t)(unsigned char)(*s);
        }
        dst[pos++] = 0x0000u;
        byte_ofs += pos * 2u;
    }
    g_busy_msg_ready = 1;
}

typedef enum ScMcFlowState {
    SC_MCF_IDLE = 0,
    SC_MCF_START_DEFERRED = 1,
    SC_MCF_ASK_WAIT = 2,
    SC_MCF_ASK_DELAY = 3,
    SC_MCF_BUSY_PRE_IO = 4,
    SC_MCF_BUSY_POST_IO = 5,
    SC_MCF_NOTICE_WAIT = 6,
    SC_MCF_CLOSING = 7
} ScMcFlowState;

static struct {
    int inited;
    ScMcFlowState state;
    int32_t mode;
    int32_t slot;
    int32_t pending_cb; /* 0 = done, 1 = failed/cancelled, 2 = refused */
    int32_t done_msg;
    int32_t timer;
    ScMcFlowCb done_cb[4];
    void *done_arg[4];
    ScMcFlowCb mode_cb[SC_MCFLOW_MODE_MAX][4];
    int32_t mode_arg[SC_MCFLOW_MODE_MAX][4];
    uint8_t mode_cb_set[SC_MCFLOW_MODE_MAX][4];
} g_mcf;

static void mcf_fire_cb(int32_t mode, int32_t idx) {
    if (idx < 0 || idx >= 4) {
        return;
    }
    if (mode >= 0 && mode < SC_MCFLOW_MODE_MAX && g_mcf.mode_cb_set[mode][idx]) {
        ScMcFlowCb cb = g_mcf.mode_cb[mode][idx];
        int32_t arg = g_mcf.mode_arg[mode][idx];
        if (cb != NULL) {
            cb((void *)(uintptr_t)arg);
        }
        return;
    }
    if (g_mcf.done_cb[idx] != NULL) {
        g_mcf.done_cb[idx](g_mcf.done_arg[idx]);
    }
}

static void mcf_show_bt3_msg(int32_t msg_idx, int32_t choices, int32_t cursor) {
    Dialog_SetLayout(0); /* Centered single message without PS2 "MEMORY CARD slot 1" header */
    Dialog_SetTitle(-1);
    Dialog_SetMsgTable(Dialog_GetTitleTable());
    Dialog_SetMsg(msg_idx);
    Dialog_SetChoices(choices);
    if (choices) {
        Dialog_SetCursor(cursor);
    }
}

static void mcf_show_custom_msg(int32_t custom_idx, int32_t choices, int32_t cursor) {
    mcf_build_busy_table();
    Dialog_SetLayout(0);
    Dialog_SetTitle(-1);
    Dialog_SetMsgTable(g_busy_msg_tbl);
    Dialog_SetMsg(custom_idx);
    Dialog_SetChoices(choices);
    if (choices) {
        Dialog_SetCursor(cursor);
    }
}

static int mcf_replay_path(int32_t slot, char *out_path, size_t out_sz) {
    const char *dir = sc_menu_bridge_get_save_dir();
    if (dir == NULL || dir[0] == '\0' || slot < 0 || slot >= SC_REPLAY_SLOT_COUNT) {
        return 0;
    }
    int n = snprintf(out_path, out_sz, "%s/save/replay_%d.bin", dir, (int)slot);
    return (n > 0 && (size_t)n < out_sz);
}

static int mcf_replay_exists(int32_t slot) {
    char path[392];
    if (!mcf_replay_path(slot, path, sizeof(path))) {
        return 0;
    }
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return 0;
    }
    fclose(fp);
    return 1;
}

static void mcf_fill_replay_slot_from_buf(int32_t slot, const uint8_t *buf, uint32_t size) {
    if (gProgress == NULL || slot < 0 || slot >= SC_REPLAY_SLOT_COUNT) {
        return;
    }
    uint8_t *dst = gProgress + SC_PROG_OFS_REPLAYS + (size_t)slot * SC_REPLAY_SLOT_STRIDE;
    int32_t flags = 0;
    int32_t chara[10];
    for (int i = 0; i < 10; ++i) {
        chara[i] = SC_REPLAY_EMPTY_CHARA;
    }
    if (buf != NULL && size >= 0x5A8u) {
        flags = 1;
        for (int s = 0; s < 2; ++s) {
            const uint8_t *side = buf + SC_BTL_SIDE_OFS + (size_t)s * SC_BTL_SIDE_STRIDE;
            int32_t mcnt = 0;
            memcpy(&mcnt, side, sizeof(mcnt));
            if (mcnt < 0) mcnt = 0;
            if (mcnt > 5) mcnt = 5;
            for (int m = 0; m < mcnt; ++m) {
                int32_t cid = SC_REPLAY_EMPTY_CHARA;
                memcpy(&cid, side + SC_BTL_MEMBER_OFS + (size_t)m * SC_BTL_MEMBER_STRIDE, sizeof(cid));
                if (cid < 0 || cid >= 161) {
                    cid = SC_REPLAY_EMPTY_CHARA;
                }
                chara[s * 5 + m] = cid;
            }
        }
    }
    memcpy(dst, &flags, sizeof(flags));
    memcpy(dst + 4u, chara, sizeof(chara));
}

static void mcf_scan_replays(void) {
    int32_t expect_sz = 0;
    (void)BattleReplay_GetBuffer(&expect_sz);
    if (expect_sz <= 0) {
        return;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)expect_sz);
    if (buf == NULL) {
        return;
    }
    for (int32_t slot = 0; slot < SC_REPLAY_SLOT_COUNT; ++slot) {
        mcf_fill_replay_slot_from_buf(slot, NULL, 0u);
        char path[392];
        if (!mcf_replay_path(slot, path, sizeof(path))) {
            continue;
        }
        FILE *fp = fopen(path, "rb");
        if (fp == NULL) {
            continue;
        }
        setvbuf(fp, NULL, _IOFBF, 64u << 10);
        ScReplayFileHdr hdr;
        memset(&hdr, 0, sizeof(hdr));
        if (fread(&hdr, 1u, sizeof(hdr), fp) == sizeof(hdr) &&
            hdr.magic == SC_REPLAY_MAGIC &&
            hdr.version == SC_REPLAY_VERSION &&
            hdr.payload_size == (uint32_t)expect_sz) {
            size_t got = fread(buf, 1u, (size_t)expect_sz, fp);
            if (got == (size_t)expect_sz && sc_crc32(buf, got) == hdr.crc32) {
                mcf_fill_replay_slot_from_buf(slot, buf, (uint32_t)expect_sz);
            }
        }
        fclose(fp);
    }
    free(buf);
}

static int mcf_perform_replay_save(int32_t slot) {
    const char *dir = sc_menu_bridge_get_save_dir();
    if (dir == NULL || dir[0] == '\0' || slot < 0 || slot >= SC_REPLAY_SLOT_COUNT) {
        return 0;
    }
    int32_t sz = 0;
    const uint8_t *rep = (const uint8_t *)BattleReplay_GetBuffer(&sz);
    if (rep == NULL || sz <= 0) {
        return 0;
    }
    char dir_path[384];
    char path[392];
    char tmp_path[400];
    int n_dir = snprintf(dir_path, sizeof(dir_path), "%s/save", dir);
    int n_path = snprintf(path, sizeof(path), "%s/save/replay_%d.bin", dir, (int)slot);
    int n_tmp = snprintf(tmp_path, sizeof(tmp_path), "%s/save/replay_%d.bin.tmp", dir, (int)slot);
    if (n_dir <= 0 || (size_t)n_dir >= sizeof(dir_path) ||
        n_path <= 0 || (size_t)n_path >= sizeof(path) ||
        n_tmp <= 0 || (size_t)n_tmp >= sizeof(tmp_path)) {
        return 0;
    }
    ScReplayFileHdr hdr;
    hdr.magic = SC_REPLAY_MAGIC;
    hdr.version = SC_REPLAY_VERSION;
    hdr.crc32 = sc_crc32(rep, (size_t)sz);
    hdr.payload_size = (uint32_t)sz;

    (void)mkdir(dir_path, 0755);
    FILE *fp = fopen(tmp_path, "wb");
    if (fp == NULL) {
        return 0;
    }
    setvbuf(fp, NULL, _IOFBF, 64u << 10);
    size_t wh = fwrite(&hdr, 1u, sizeof(hdr), fp);
    size_t wb = fwrite(rep, 1u, (size_t)sz, fp);
    int fl = fflush(fp);
    int cl = fclose(fp);
    if (wh != sizeof(hdr) || wb != (size_t)sz || fl != 0 || cl != 0) {
        (void)remove(tmp_path);
        return 0;
    }
    (void)remove(path);
    if (rename(tmp_path, path) != 0) {
        (void)remove(tmp_path);
        return 0;
    }
    mcf_fill_replay_slot_from_buf(slot, rep, (uint32_t)sz);
    return 1;
}

static int mcf_perform_replay_load(int32_t slot) {
    char path[392];
    if (!mcf_replay_path(slot, path, sizeof(path))) {
        return 0;
    }
    int32_t expect_sz = 0;
    (void)BattleReplay_GetBuffer(&expect_sz);
    if (expect_sz <= 0) {
        return 0;
    }
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return 0;
    }
    setvbuf(fp, NULL, _IOFBF, 64u << 10);
    ScReplayFileHdr hdr;
    memset(&hdr, 0, sizeof(hdr));
    if (fread(&hdr, 1u, sizeof(hdr), fp) != sizeof(hdr) ||
        hdr.magic != SC_REPLAY_MAGIC ||
        hdr.version != SC_REPLAY_VERSION ||
        hdr.payload_size != (uint32_t)expect_sz) {
        fclose(fp);
        return 0;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)expect_sz);
    if (buf == NULL) {
        fclose(fp);
        return 0;
    }
    size_t got = fread(buf, 1u, (size_t)expect_sz, fp);
    fclose(fp);
    int ok = 0;
    if (got == (size_t)expect_sz && sc_crc32(buf, got) == hdr.crc32) {
        ok = (BattleReplay_Load(buf, expect_sz) != 0);
    }
    free(buf);
    return ok;
}

static int mcf_perform_new_save(void) {
    const char *dir = sc_menu_bridge_get_save_dir();
    if (gSaveData != NULL) {
        Save_SetDefaults(gSaveData);
        /* O(1) RAM copy of boot-scanned unlock mask (zero SD directory scan, zero audio stutter). */
        sc_menu_bridge_apply_cached_unlocks();
    }
    if (dir != NULL && dir[0] != '\0') {
        int ok = sc_menu_bridge_force_save(dir);
        if (ok) {
            SndOpt_Apply();
        }
        return ok;
    }
    return 0;
}

static int mcf_perform_save(void) {
    const char *dir = sc_menu_bridge_get_save_dir();
    if (dir != NULL && dir[0] != '\0') {
        return sc_menu_bridge_force_save(dir);
    }
    return 0;
}

static int mcf_perform_load(void) {
    const char *dir = sc_menu_bridge_get_save_dir();
    if (dir != NULL && dir[0] != '\0') {
        int ok = sc_menu_bridge_load_save(dir);
        if (ok) {
            SndOpt_Apply();
        }
        return ok;
    }
    return 0;
}

static int32_t mcf_busy_idx_for_mode(int32_t mode) {
    if (mode == SC_MCFLOW_MODE_NEW_SAVE)    return SC_BUSY_CREATING;
    if (mode == SC_MCFLOW_MODE_LOAD)        return SC_BUSY_LOADING;
    if (mode == SC_MCFLOW_MODE_REPLAY_SAVE) return SC_MSG_REPLAY_SAVING;
    if (mode == SC_MCFLOW_MODE_REPLAY_LOAD) return SC_MSG_REPLAY_LOADING;
    return SC_BUSY_SAVING;
}

static void mcf_begin_deferred_flow(void) {
    const char *dir = sc_menu_bridge_get_save_dir();
    int exists = sc_menu_bridge_save_exists(dir);

    switch (g_mcf.mode) {
    case SC_MCFLOW_MODE_NEW_SAVE:
        if (exists) {
            mcf_show_bt3_msg(SC_MSG_OVERWRITE_ASK, 1, 1);
            Dialog_Start(SC_DIALOG_CMD_OPEN);
            g_mcf.state = SC_MCF_ASK_WAIT;
        } else {
            mcf_show_custom_msg(SC_BUSY_CREATING, 0, 0);
            Dialog_Start(SC_DIALOG_CMD_OPEN);
            g_mcf.timer = 0;
            g_mcf.state = SC_MCF_BUSY_PRE_IO;
        }
        break;

    case SC_MCFLOW_MODE_SAVE:
    case SC_MCFLOW_MODE_SAVE_ALT:
        if (exists) {
            mcf_show_bt3_msg(SC_MSG_OVERWRITE_ASK, 1, 1);
        } else {
            mcf_show_bt3_msg(SC_MSG_SAVE_ASK, 1, 0);
        }
        Dialog_Start(SC_DIALOG_CMD_OPEN);
        g_mcf.state = SC_MCF_ASK_WAIT;
        break;

    case SC_MCFLOW_MODE_LOAD:
        if (exists) {
            mcf_show_bt3_msg(SC_MSG_LOAD_LOST, 1, 1);
            Dialog_Start(SC_DIALOG_CMD_OPEN);
            g_mcf.state = SC_MCF_ASK_WAIT;
        } else {
            g_mcf.pending_cb = 1;
            g_mcf.state = SC_MCF_IDLE;
            mcf_fire_cb(g_mcf.mode, 1);
        }
        break;

    case SC_MCFLOW_MODE_REPLAY_SCAN:
        mcf_scan_replays();
        g_mcf.pending_cb = 0;
        g_mcf.state = SC_MCF_IDLE;
        mcf_fire_cb(SC_MCFLOW_MODE_REPLAY_SCAN, 0);
        break;

    case SC_MCFLOW_MODE_REPLAY_SAVE:
        if (mcf_replay_exists(g_mcf.slot)) {
            mcf_show_custom_msg(SC_MSG_REPLAY_OVERWRITE, 1, 1);
        } else {
            mcf_show_custom_msg(SC_MSG_REPLAY_SAVE_ASK, 1, 0);
        }
        Dialog_Start(SC_DIALOG_CMD_OPEN);
        g_mcf.state = SC_MCF_ASK_WAIT;
        break;

    case SC_MCFLOW_MODE_REPLAY_LOAD:
        if (mcf_replay_exists(g_mcf.slot)) {
            mcf_show_custom_msg(SC_MSG_REPLAY_LOAD_ASK, 1, 0);
            Dialog_Start(SC_DIALOG_CMD_OPEN);
            g_mcf.state = SC_MCF_ASK_WAIT;
        } else {
            g_mcf.pending_cb = 1;
            g_mcf.state = SC_MCF_IDLE;
            mcf_fire_cb(SC_MCFLOW_MODE_REPLAY_LOAD, 1);
        }
        break;

    case SC_MCFLOW_MODE_REPLAY_ASK:
        mcf_show_custom_msg(SC_MSG_REPLAY_LEAVE_ASK, 1, 1);
        Dialog_Start(SC_DIALOG_CMD_OPEN);
        g_mcf.state = SC_MCF_ASK_WAIT;
        break;

    case SC_MCFLOW_MODE_REPLAY_REM:
        g_mcf.pending_cb = 0;
        g_mcf.state = SC_MCF_IDLE;
        mcf_fire_cb(SC_MCFLOW_MODE_REPLAY_REM, 0);
        break;

    default:
        g_mcf.pending_cb = 0;
        g_mcf.state = SC_MCF_IDLE;
        mcf_fire_cb(g_mcf.mode, 0);
        break;
    }
}

void McFlow_Init(int32_t unused) {
    (void)unused;
    memset(&g_mcf, 0, sizeof(g_mcf));
    g_mcf.inited = 1;
}

void McFlow_Term(void) {
    memset(&g_mcf, 0, sizeof(g_mcf));
}

void McFlow_SetDoneCb(int32_t idx, void *cb, void *arg) {
    if (idx >= 0 && idx < 4) {
        g_mcf.done_cb[idx] = (ScMcFlowCb)cb;
        g_mcf.done_arg[idx] = arg;
    }
}

void McFlow_SetModeCb(int32_t mode, int32_t idx, void *cb, int32_t arg) {
    if (mode >= 0 && mode < SC_MCFLOW_MODE_MAX && idx >= 0 && idx < 4) {
        g_mcf.mode_cb[mode][idx] = (ScMcFlowCb)cb;
        g_mcf.mode_arg[mode][idx] = arg;
        g_mcf.mode_cb_set[mode][idx] = 1u;
    }
}

void McFlow_SetSlot(int32_t slot) {
    if (slot < 0) slot = 0;
    if (slot >= SC_REPLAY_SLOT_COUNT) slot = SC_REPLAY_SLOT_COUNT - 1;
    g_mcf.slot = slot;
}

int32_t McFlow_PollCard(void) {
    return 0; /* 3DS SDMC is always present while running. */
}

void McFlow_Start(int32_t mode) {
    g_mcf.mode = mode;
    g_mcf.pending_cb = 1;
    g_mcf.done_msg = SC_MSG_SAVE_OK;
    g_mcf.timer = 0;
    /* Defer opening until next McFlow_Update() so callers can register McFlow_SetDoneCb() right after Start(). */
    g_mcf.state = SC_MCF_START_DEFERRED;
}

int32_t McFlow_Update(void) {
    if (!g_mcf.inited || g_mcf.state == SC_MCF_IDLE) {
        return 0;
    }

    if (g_mcf.state == SC_MCF_START_DEFERRED) {
        mcf_begin_deferred_flow();
        if (g_mcf.state == SC_MCF_IDLE) {
            return 0;
        }
    }

    switch (g_mcf.state) {
    case SC_MCF_ASK_WAIT: {
        int32_t res = Dialog_Input(1);
        if (res == SC_DIALOG_RESULT_FIRST) {
            g_mcf.pending_cb = 0;
            if (g_mcf.mode == SC_MCFLOW_MODE_REPLAY_ASK) {
                Dialog_SetChoices(0);
                Dialog_Start(SC_DIALOG_CMD_CLOSE);
                g_mcf.state = SC_MCF_CLOSING;
            } else {
                g_mcf.timer = 10;
                g_mcf.state = SC_MCF_ASK_DELAY;
            }
        } else if (res == SC_DIALOG_RESULT_SECOND || res == SC_DIALOG_RESULT_CANCEL) {
            g_mcf.pending_cb = (g_mcf.mode == SC_MCFLOW_MODE_REPLAY_SAVE ||
                                g_mcf.mode == SC_MCFLOW_MODE_REPLAY_LOAD ||
                                g_mcf.mode == SC_MCFLOW_MODE_REPLAY_ASK) ? 2 : 1;
            Dialog_SetChoices(0);
            Dialog_Start(SC_DIALOG_CMD_CLOSE);
            g_mcf.state = SC_MCF_CLOSING;
        }
        break;
    }

    case SC_MCF_ASK_DELAY:
        if (--g_mcf.timer <= 0) {
            mcf_show_custom_msg(mcf_busy_idx_for_mode(g_mcf.mode), 0, 0);
            g_mcf.timer = 0;
            g_mcf.state = SC_MCF_BUSY_PRE_IO;
        }
        break;

    case SC_MCF_BUSY_PRE_IO:
        if (Dialog_IsOpen()) {
            g_mcf.timer++;
            if (g_mcf.timer >= SC_BUSY_PRE_IO_FRAMES) {
                int ok = 0;
                if (g_mcf.mode == SC_MCFLOW_MODE_NEW_SAVE) {
                    ok = mcf_perform_new_save();
                    g_mcf.done_msg = ok ? SC_MSG_CREATED_OK : SC_MSG_SAVE_FAIL;
                } else if (g_mcf.mode == SC_MCFLOW_MODE_LOAD) {
                    ok = mcf_perform_load();
                    g_mcf.done_msg = ok ? SC_MSG_LOAD_OK : SC_MSG_SAVE_FAIL;
                } else if (g_mcf.mode == SC_MCFLOW_MODE_REPLAY_SAVE) {
                    ok = mcf_perform_replay_save(g_mcf.slot);
                    g_mcf.done_msg = ok ? SC_MSG_SAVE_OK : SC_MSG_SAVE_FAIL;
                } else if (g_mcf.mode == SC_MCFLOW_MODE_REPLAY_LOAD) {
                    ok = mcf_perform_replay_load(g_mcf.slot);
                    g_mcf.done_msg = ok ? SC_MSG_LOAD_OK : SC_MSG_SAVE_FAIL;
                } else {
                    ok = mcf_perform_save();
                    g_mcf.done_msg = ok ? SC_MSG_SAVE_OK : SC_MSG_SAVE_FAIL;
                }
                g_mcf.pending_cb = ok ? 0 : 1;
                g_mcf.timer = 0;
                g_mcf.state = SC_MCF_BUSY_POST_IO;
            }
        }
        break;

    case SC_MCF_BUSY_POST_IO:
        g_mcf.timer++;
        if (g_mcf.timer >= SC_BUSY_POST_IO_FRAMES) {
            mcf_show_bt3_msg(g_mcf.done_msg, 0, 0);
            g_mcf.timer = 0;
            g_mcf.state = SC_MCF_NOTICE_WAIT;
        }
        break;

    case SC_MCF_NOTICE_WAIT:
        if (Dialog_IsOpen()) {
            g_mcf.timer++;
            uint32_t pressed = SC_PAD0_PRESSED();
            if (g_mcf.timer >= SC_NOTICE_AUTO_FRAMES ||
                (g_mcf.timer >= SC_NOTICE_MIN_FRAMES && (pressed & (0x200u | 0x400u | 0x1000u)) != 0u)) {
                if ((pressed & (0x200u | 0x1000u)) != 0u && g_mcf.timer < SC_NOTICE_AUTO_FRAMES) {
                    Snd_PlaySe(1u, 1);
                }
                Dialog_Start(SC_DIALOG_CMD_CLOSE);
                g_mcf.state = SC_MCF_CLOSING;
            }
        }
        break;

    case SC_MCF_CLOSING:
        if (Dialog_IsClosed()) {
            int32_t cb_idx = g_mcf.pending_cb;
            int32_t mode = g_mcf.mode;
            g_mcf.state = SC_MCF_IDLE;
            mcf_fire_cb(mode, cb_idx);
            return 0;
        }
        break;

    default:
        break;
    }

    Dialog_Draw(1);
    return 1;
}
