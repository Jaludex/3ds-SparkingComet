#ifndef SC_INPUT_H
#define SC_INPUT_H

#include <stddef.h>
#include <stdint.h>

/*
 * Hybrid Old 3DS + bottom touchscreen input mapper for 3ds-SparkingComet.
 * Produces raw PS2 button masks (matching third_party/bt3/include/sys/pad.h)
 * and 18-byte DualShock 2 reports compatible with sc_bt3_set_pad_hook().
 *
 * Host-safe core: pure mapping & hit-testing functions require no libctru.
 */

/* Portable 3DS HID key bitmask (matches libctru KEY_* bit positions). */
#define SC_3DS_KEY_A       (1u << 0)
#define SC_3DS_KEY_B       (1u << 1)
#define SC_3DS_KEY_SELECT  (1u << 2)
#define SC_3DS_KEY_START   (1u << 3)
#define SC_3DS_KEY_DRIGHT  (1u << 4)
#define SC_3DS_KEY_DLEFT   (1u << 5)
#define SC_3DS_KEY_DUP     (1u << 6)
#define SC_3DS_KEY_DDOWN   (1u << 7)
#define SC_3DS_KEY_R       (1u << 8)
#define SC_3DS_KEY_L       (1u << 9)
#define SC_3DS_KEY_X       (1u << 10)
#define SC_3DS_KEY_Y       (1u << 11)
#define SC_3DS_KEY_ZL      (1u << 14)
#define SC_3DS_KEY_ZR      (1u << 15)
#define SC_3DS_KEY_TOUCH   (1u << 20)

/* PS2 raw button bits (1:1 match with PAD_* in third_party/bt3/include/sys/pad.h). */
#define SC_PS2_SELECT       0x00000001u
#define SC_PS2_L3           0x00000002u
#define SC_PS2_R3           0x00000004u
#define SC_PS2_START        0x00000008u
#define SC_PS2_UP           0x00000010u
#define SC_PS2_RIGHT        0x00000020u
#define SC_PS2_DOWN         0x00000040u
#define SC_PS2_LEFT         0x00000080u
#define SC_PS2_L2           0x00000100u
#define SC_PS2_R2           0x00000200u
#define SC_PS2_L1           0x00000400u
#define SC_PS2_R1           0x00000800u
#define SC_PS2_TRIANGLE     0x00001000u
#define SC_PS2_CIRCLE       0x00002000u
#define SC_PS2_CROSS        0x00004000u
#define SC_PS2_SQUARE       0x00008000u
#define SC_PS2_LSTICK_LEFT  0x00010000u
#define SC_PS2_LSTICK_RIGHT 0x00020000u
#define SC_PS2_LSTICK_DOWN  0x00040000u
#define SC_PS2_LSTICK_UP    0x00080000u
#define SC_PS2_RSTICK_LEFT  0x00100000u
#define SC_PS2_RSTICK_RIGHT 0x00200000u
#define SC_PS2_RSTICK_DOWN  0x00400000u
#define SC_PS2_RSTICK_UP    0x00800000u

/* Bottom screen dimensions on Nintendo 3DS. */
#define SC_BOTTOM_SCREEN_W  320u
#define SC_BOTTOM_SCREEN_H  240u

/* Default Circle Pad range and deadzone (libctru raw range is roughly -156..+156). */
#define SC_CPAD_DEFAULT_DEADZONE 24
#define SC_CPAD_DEFAULT_MAX      156
#define SC_PS2_STICK_CENTER      0x7Fu

/* 4 tactile combat shortcuts on the 320x240 bottom screen (only commands missing physical Old 3DS buttons). */
typedef enum ScTouchZoneId {
    SC_TOUCH_TRANSFORM = 0, /* R3 (Transform / Fusion) */
    SC_TOUCH_SWITCH    = 1, /* L3 + R3 (Team / 5v5 Fighter Switch) */
    SC_TOUCH_DESCEND   = 2, /* R2 (Descend — missing shoulder on Old 3DS) */
    SC_TOUCH_SEARCH    = 3, /* L1 (Z-Search / Re-lock opponent) */
    SC_TOUCH_ZONE_COUNT = 4
} ScTouchZoneId;

typedef struct ScTouchZone {
    uint16_t x;
    uint16_t y;
    uint16_t w;
    uint16_t h;
    uint32_t ps2_mask;
    uint32_t color_rgb;
    const char *label;
} ScTouchZone;

typedef struct ScInputConfig {
    int16_t cpad_deadzone;
    int16_t cpad_max;
    int16_t cstick_deadzone;
    int16_t cstick_max;
    uint32_t zone_count;
    ScTouchZone zones[SC_TOUCH_ZONE_COUNT];
} ScInputConfig;

typedef struct ScInput3dsState {
    uint32_t keys_held;
    uint32_t keys_down;
    int16_t cpad_x;    /* +right, -left */
    int16_t cpad_y;    /* +up, -down (libctru convention) */
    int16_t cstick_x;  /* optional New 3DS C-stick, 0 on Old 3DS */
    int16_t cstick_y;
    uint16_t touch_x;  /* 0..319 */
    uint16_t touch_y;  /* 0..239 */
    uint8_t touch_active;
    uint8_t _pad[3];
} ScInput3dsState;

typedef struct ScInputPs2 {
    uint32_t held;            /* SC_PS2_* active-high bitmask */
    uint32_t touch_zones_mask;/* bit i = touch zone i active */
    float left_x;             /* -1..+1 (+right) */
    float left_y;             /* -1..+1 (+down, PS2 convention) */
    float right_x;            /* -1..+1 (+right) */
    float right_y;            /* -1..+1 (+down, PS2 convention) */
    uint8_t lx;               /* 0..255, 0x7F center */
    uint8_t ly;               /* 0..255, 0x7F center */
    uint8_t rx;               /* 0..255, 0x7F center */
    uint8_t ry;               /* 0..255, 0x7F center */
} ScInputPs2;

/* Initialize default Old 3DS hybrid layout (8 non-overlapping touch zones on 320x240). */
void sc_input_config_default(ScInputConfig *cfg);

/* Returns matching zone index [0..zone_count-1], or -1 if outside all zones. */
int sc_input_hit_test(const ScInputConfig *cfg, uint16_t tx, uint16_t ty);

/* Pure mapping from 3DS HID + touch state to PS2 raw buttons and analog sticks. */
void sc_input_map_3ds_to_ps2(const ScInput3dsState *in,
                             const ScInputConfig *cfg,
                             ScInputPs2 *out);

/*
 * Pack ScInputPs2 into the 18-byte DualShock 2 report consumed by BT3 Pad_Update
 * and sc_bt3_set_pad_hook() (active-low digital bytes + RX/RY/LX/LY + pressure bytes).
 */
void sc_input_to_ps2_report(const ScInputPs2 *in, uint8_t out_data[18]);

/*
 * 3DS Circle Pad-safe Clash (Beam Struggle / Blow Clash) helper:
 * Translates rapid physical A-button taps into rotating PS2 directional edges
 * (UP -> RIGHT -> DOWN -> LEFT) that satisfy BT3's BTLC_DIR_P clash counter
 * without abusing the 3DS Circle Pad.
 */
typedef struct ScClashMashState {
    uint8_t prev_btn_down;
    uint8_t pending_steps;
    uint8_t dir_phase;
    uint8_t _pad;
} ScClashMashState;

void sc_input_clash_mash_reset(ScClashMashState *st);
void sc_input_apply_clash_mash(ScClashMashState *st,
                               int clash_active,
                               int btn_down,
                               ScInputPs2 *ps2);

#ifdef __3DS__
/* Poll libctru HID (keys, Circle Pad, C-Stick, touch screen) into ScInput3dsState. */
void sc_input_poll_3ds(ScInput3dsState *out);

/*
 * Draw the bottom touchscreen shortcut grid directly into the depthless RGB8
 * bottom framebuffer (0 extra VRAM, no citro3d render target required).
 * full_redraw=0 updates only changed cards (dirty-rect) to avoid frame drops on touch.
 */
void sc_input_draw_touch_grid_bottom_ex(const ScInputConfig *cfg,
                                        uint32_t active_zones_mask,
                                        uint32_t ready_zones_mask,
                                        int max_power,
                                        int full_redraw);
void sc_input_draw_touch_grid_bottom(const ScInputConfig *cfg, uint32_t active_zones_mask);

/* Dual-screen bottom UI modes matching BT3 menu aesthetics (bright sky/energy + orange/white pills). */
typedef enum ScMenuBottomScreen {
    SC_MENU_BOT_NONE      = 0,
    SC_MENU_BOT_PORT_INFO = 1,
    SC_MENU_BOT_TITLE     = 2,
    SC_MENU_BOT_DUEL      = 3,
    SC_MENU_BOT_CHARSEL   = 4,
    SC_MENU_BOT_LOADING   = 5,
    SC_MENU_BOT_PAUSE     = 6,
    SC_MENU_BOT_DEMO      = 7,
    SC_MENU_BOT_TOUR      = 8,
    SC_MENU_BOT_UB        = 9,
    SC_MENU_BOT_MAIN      = 10,
    SC_MENU_BOT_HISTORY   = 11,
    SC_MENU_BOT_TRAINING  = 12,
    SC_MENU_BOT_OPTIONS   = 13,
    SC_MENU_BOT_CHARREF   = 14,
    SC_MENU_BOT_CHRVIEW   = 15,
    SC_MENU_BOT_EVO       = 16,
    SC_MENU_BOT_DC        = 17,
    SC_MENU_BOT_SHENRON   = 18
} ScMenuBottomScreen;

/* Hit-test touch (tx, ty) on a menu bottom screen; returns PS2 button mask (0 if none) and optional button bitmask. */
uint32_t sc_input_menu_touch_ps2_mask(ScMenuBottomScreen screen,
                                      int touch_active, uint16_t tx, uint16_t ty,
                                      uint32_t *out_btn_mask);

/* Draw the BT3 menu-styled bottom screen (0 extra VRAM; only redraws when screen or pressed button changes). */
void sc_input_draw_menu_bottom(ScMenuBottomScreen screen, uint32_t pressed_btn_mask, int force_redraw);
void sc_input_set_visuals_mode_label(int high_visuals);

/* Draw the boot loading screen with real progress bar (0..100%) on the bottom screen (0 extra VRAM). */
void sc_input_draw_boot_loading(uint32_t percent, const char *stage_label);

/* Synchronize bottom menu screen fade (r,g,b,a in 0..255) with top-screen BT3 ColorFade_Draw. */
void sc_input_apply_menu_bottom_fade(uint8_t r, uint8_t g, uint8_t b, uint8_t a);

/* DS/3DS-style Local Wireless (nwm:UDS) lobby renderer on the bottom screen (0 extra VRAM). */
typedef struct ScUdsLobbyView {
    int mode;              /* 0=role select, 1=hosting/waiting, 2=scanning/join list, 3=syncing post-CharSel */
    int cursor;            /* selected option/room index */
    int room_count;
    const char *room_names[4];
    const char *status_line;
    int is_host;           /* 1 for host, 0 for client (used in mode 3 sync screen) */
    int peer_ready;        /* 1 when rival finished CharSel */
} ScUdsLobbyView;

void sc_input_draw_uds_lobby(const ScUdsLobbyView *view);
#endif

#endif /* SC_INPUT_H */
