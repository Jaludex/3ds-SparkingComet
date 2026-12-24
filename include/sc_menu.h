#ifndef SC_MENU_H
#define SC_MENU_H

#include <stddef.h>
#include <stdint.h>

/*
 * Lightweight native 3DS fighter/stage/difficulty selector & rematch flow.
 * Replaces DBZP.BIN menus with a zero-VRAM, libbt3core-independent state machine
 * navigable via D-Pad/A/B/L/R and bottom touchscreen (320x240).
 */

/* Portable menu input bitmask (subset matching libctru KEY_* bits). */
#define SC_MENU_KEY_A       (1u << 0)
#define SC_MENU_KEY_B       (1u << 1)
#define SC_MENU_KEY_START   (1u << 3)
#define SC_MENU_KEY_DRIGHT  (1u << 4)
#define SC_MENU_KEY_DLEFT   (1u << 5)
#define SC_MENU_KEY_DUP     (1u << 6)
#define SC_MENU_KEY_DDOWN   (1u << 7)
#define SC_MENU_KEY_R       (1u << 8)
#define SC_MENU_KEY_L       (1u << 9)
#define SC_MENU_KEY_TOUCH   (1u << 20)

#define SC_MENU_CPU_LEVEL_MIN 1u
#define SC_MENU_CPU_LEVEL_MAX 5u
#define SC_MENU_MAX_COSTUMES  4u

typedef enum ScMenuMode {
    SC_MENU_MODE_1P_CPU     = 0,
    SC_MENU_MODE_CPU_VS_CPU = 1,
    SC_MENU_MODE_TRAINING   = 2,
    SC_MENU_MODE_COUNT      = 3
} ScMenuMode;

typedef enum ScMenuScreen {
    SC_MENU_SCREEN_TITLE = 0,
    SC_MENU_SCREEN_CHARA_P1,
    SC_MENU_SCREEN_CHARA_P2,
    SC_MENU_SCREEN_STAGE,
    SC_MENU_SCREEN_OPTIONS,
    SC_MENU_SCREEN_POST_MATCH
} ScMenuScreen;

typedef enum ScMenuAction {
    SC_MENU_ACT_NONE = 0,
    SC_MENU_ACT_START_MATCH,
    SC_MENU_ACT_REMATCH,
    SC_MENU_ACT_QUIT
} ScMenuAction;

typedef enum ScPostMatchChoice {
    SC_POST_REMATCH = 0,
    SC_POST_CHANGE_FIGHTER = 1,
    SC_POST_CHANGE_STAGE = 2,
    SC_POST_MAIN_MENU = 3,
    SC_POST_COUNT = 4
} ScPostMatchChoice;

typedef struct ScMatchConfig {
    uint16_t stage_id;
    uint16_t chara[2];
    uint16_t time_limit; /* 0 = infinite, or 60 / 120 / 180 / 300 */
    uint8_t costume[2];
    uint8_t cpu_level;   /* 1..5 */
    uint8_t mode;        /* ScMenuMode */
} ScMatchConfig;

_Static_assert(sizeof(ScMatchConfig) == 12u, "ScMatchConfig must be 12 bytes, 4-byte aligned");

typedef struct ScMenuEntry {
    uint16_t id;
    uint16_t max_costumes;
    const char *name;
} ScMenuEntry;

typedef struct ScMenuInput {
    uint32_t keys_down;  /* Edge-triggered SC_MENU_KEY_* */
    uint16_t touch_x;    /* 0..319 */
    uint16_t touch_y;    /* 0..239 */
    uint8_t touch_down;  /* Rising edge of touch press */
    uint8_t _pad[3];
} ScMenuInput;

typedef struct ScMenuState {
    ScMenuScreen screen;
    int32_t cursor;
    int32_t last_winner; /* -1 = none/draw, 0 = P1, 1 = P2 */
    ScMatchConfig config;
    uint32_t time_idx;
} ScMenuState;

/* Curated fighter and stage catalogs (matching BT3 IDs for vertical slice + scaling). */
const ScMenuEntry *sc_menu_fighters(size_t *out_count);
const ScMenuEntry *sc_menu_stages(size_t *out_count);
const char *sc_menu_fighter_name(uint16_t chara_id);
const char *sc_menu_stage_name(uint16_t stage_id);
const char *sc_menu_mode_name(uint8_t mode);

/* Initialize menu state with default matchup (stage 0, chara 0 vs 1, CPU lvl 3, 180s). */
void sc_menu_init(ScMenuState *menu);

/* Enter post-match rematch flow (winner: 0=P1, 1=P2, -1=draw). */
void sc_menu_enter_post_match(ScMenuState *menu, int32_t winner);

/* Step the menu state machine. Returns SC_MENU_ACT_START_MATCH / REMATCH when ready. */
ScMenuAction sc_menu_update(ScMenuState *menu, const ScMenuInput *in);

/* Copy the validated current ScMatchConfig out of the menu. */
void sc_menu_get_config(const ScMenuState *menu, ScMatchConfig *out_cfg);

/* Hit-test the bottom-screen pause overlay: 1=Resume, 2=Exit to Menu, 0=none. */
int sc_menu_pause_hit_test(uint16_t tx, uint16_t ty);

#ifdef __3DS__
/* Render current menu screen graphically to the depthless 320x240 bottom framebuffer (0 extra VRAM). */
void sc_menu_draw_bottom(const ScMenuState *menu);
void sc_menu_draw_bottom_status(const ScMenuState *menu, int dsp_ok, int sfx_ok, const char *status_msg);

/* Render the stylized in-battle pause overlay onto the 320x240 bottom framebuffer. */
void sc_menu_draw_pause_bottom(const ScMatchConfig *cfg);
#endif

#endif /* SC_MENU_H */
