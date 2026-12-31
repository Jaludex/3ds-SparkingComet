/*
 * Native 3DS McFlow implementation driving BT3's authentic Dialog_* UI (third_party/bt3/src/menu/dialog.c).
 *
 * Replaces PS2 Memory Card (PS2) slot checks with direct SDMC save/save.bin operations while preserving
 * BT3's exact English prompt strings (from Dialog_GetTitleTable(), without "MEMORY CARD slot 1" headers),
 * non-blocking busy-message staging, Yes/No confirmation controls, SFX, and callback contract.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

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

/* Clean 3DS-specific busy messages (replaces PS2 "Do not remove memory card (PS2)" wording). */
#define SC_BUSY_CREATING        0
#define SC_BUSY_SAVING          1
#define SC_BUSY_LOADING         2

#define SC_MCFLOW_MODE_SAVE     0
#define SC_MCFLOW_MODE_LOAD     1
#define SC_MCFLOW_MODE_NEW_SAVE 3
#define SC_MCFLOW_MODE_SAVE_ALT 4

#define SC_BUSY_PRE_IO_FRAMES   10
#define SC_BUSY_POST_IO_FRAMES  22
#define SC_NOTICE_MIN_FRAMES    12
#define SC_NOTICE_AUTO_FRAMES   50

typedef void (*ScMcFlowCb)(void *arg);

extern uint8_t *gSaveData;
extern void Save_SetDefaults(void *opt);
extern void SndOpt_Apply(void);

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
static uint32_t g_busy_msg_tbl[128];
static int g_busy_msg_ready = 0;

static void mcf_build_busy_table(void) {
    if (g_busy_msg_ready) {
        return;
    }
    static const char *const k_msgs[3] = {
        "Creating save data...\nPlease do not power off.",
        "Saving data...\nPlease do not power off.",
        "Loading data...\nPlease wait."
    };
    memset(g_busy_msg_tbl, 0, sizeof(g_busy_msg_tbl));
    g_busy_msg_tbl[0] = 3u;
    uint32_t byte_ofs = 4u * 4u; /* header: count + 3 offsets */
    uint8_t *base = (uint8_t *)g_busy_msg_tbl;
    for (uint32_t i = 0u; i < 3u; ++i) {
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
    int32_t pending_cb; /* 0 = done, 1 = cancelled */
    int32_t done_msg;
    int32_t timer;
    ScMcFlowCb done_cb[4];
    void *done_arg[4];
} g_mcf;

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

static void mcf_show_busy_msg(int32_t busy_idx) {
    mcf_build_busy_table();
    Dialog_SetLayout(0);
    Dialog_SetTitle(-1);
    Dialog_SetMsgTable(g_busy_msg_tbl);
    Dialog_SetMsg(busy_idx);
    Dialog_SetChoices(0);
}

static int mcf_perform_new_save(void) {
    const char *dir = sc_menu_bridge_get_save_dir();
    if (gSaveData != NULL) {
        Save_SetDefaults(gSaveData);
        /* O(1) RAM copy of boot-scanned unlocks (zero SD directory scan, zero audio stutter). */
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
    if (mode == SC_MCFLOW_MODE_NEW_SAVE) {
        return SC_BUSY_CREATING;
    }
    if (mode == SC_MCFLOW_MODE_LOAD) {
        return SC_BUSY_LOADING;
    }
    return SC_BUSY_SAVING;
}

static void mcf_begin_deferred_flow(void) {
    const char *dir = sc_menu_bridge_get_save_dir();
    int exists = sc_menu_bridge_save_exists(dir);

    switch (g_mcf.mode) {
    case SC_MCFLOW_MODE_NEW_SAVE:
        if (exists) {
            /* Existing save found: ask clearly before overwriting (default cursor on No). */
            mcf_show_bt3_msg(SC_MSG_OVERWRITE_ASK, 1, 1);
            Dialog_Start(SC_DIALOG_CMD_OPEN);
            g_mcf.state = SC_MCF_ASK_WAIT;
        } else {
            /* No save yet: open "Creating save data..." first, then write save without stalling music. */
            mcf_show_busy_msg(SC_BUSY_CREATING);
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
            if (g_mcf.done_cb[1] != NULL) {
                g_mcf.done_cb[1](g_mcf.done_arg[1]);
            }
        }
        break;

    default:
        g_mcf.pending_cb = 0;
        g_mcf.state = SC_MCF_IDLE;
        if (g_mcf.done_cb[0] != NULL) {
            g_mcf.done_cb[0](g_mcf.done_arg[0]);
        }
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
            g_mcf.timer = 10;
            g_mcf.state = SC_MCF_ASK_DELAY;
        } else if (res == SC_DIALOG_RESULT_SECOND || res == SC_DIALOG_RESULT_CANCEL) {
            g_mcf.pending_cb = 1;
            Dialog_SetChoices(0);
            Dialog_Start(SC_DIALOG_CMD_CLOSE);
            g_mcf.state = SC_MCF_CLOSING;
        }
        break;
    }

    case SC_MCF_ASK_DELAY:
        if (--g_mcf.timer <= 0) {
            mcf_show_busy_msg(mcf_busy_idx_for_mode(g_mcf.mode));
            g_mcf.timer = 0;
            g_mcf.state = SC_MCF_BUSY_PRE_IO;
        }
        break;

    case SC_MCF_BUSY_PRE_IO:
        /* Wait until the dialog is fully open and visible before performing the tiny 36-byte SD write. */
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
        /* Keep "Creating save data..." legible briefly while music & animations run smoothly. */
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
            ScMcFlowCb cb = (cb_idx >= 0 && cb_idx < 4) ? g_mcf.done_cb[cb_idx] : NULL;
            void *arg = (cb_idx >= 0 && cb_idx < 4) ? g_mcf.done_arg[cb_idx] : NULL;
            g_mcf.state = SC_MCF_IDLE;
            if (cb != NULL) {
                cb(arg);
            }
            return 0;
        }
        break;

    default:
        break;
    }

    Dialog_Draw(1);
    return 1;
}
