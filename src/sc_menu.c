#include "sc_menu.h"

#include <stdio.h>
#include <string.h>

#ifdef __3DS__
#include <3ds.h>
#endif

// ---- Curated BT3 (SLUS-21678) catalogs ----

static const ScMenuEntry k_fighters[] = {
    {   0u, 4u, "Goku (Early)"     },
    {   1u, 4u, "Goku (Mid)"       },
    {  29u, 4u, "Vegeta (Scouter)" },
    {  13u, 3u, "Kid Gohan"        },
    {  22u, 2u, "Piccolo (Early)"  },
    {  25u, 2u, "Krillin"          },
    {  39u, 2u, "Trunks (Sword)"   },
    {  91u, 2u, "Frieza (1st)"     },
    { 107u, 2u, "Cell (Perfect)"   },
};

static const ScMenuEntry k_stages[] = {
    {  0u, 1u, "Wasteland"               },
    {  1u, 1u, "Rocky Area"              },
    {  2u, 1u, "Planet Namek"            },
    {  4u, 1u, "World Tournament"        },
    {  6u, 1u, "Cell Games Arena"        },
    {  7u, 1u, "Supreme Kai's World"     },
    {  8u, 1u, "Hyperbolic Time Chamber" },
};

static const uint16_t k_time_options[] = { 60u, 120u, 180u, 300u, 0u };
#define TIME_OPT_COUNT (sizeof(k_time_options) / sizeof(k_time_options[0]))
#define FIGHTER_COUNT  (sizeof(k_fighters) / sizeof(k_fighters[0]))
#define STAGE_COUNT    (sizeof(k_stages) / sizeof(k_stages[0]))

// Bottom screen touch layout constants (320x240, matching 8px console rows 5 + i * 2)
#define LIST_TOP_Y     32u
#define LIST_ROW_H     16u
#define BTN_BAR_Y      204u
#define BTN_BACK_X1    120u
#define BTN_OK_X0      200u

const ScMenuEntry *sc_menu_fighters(size_t *out_count) {
    if (out_count != NULL) {
        *out_count = FIGHTER_COUNT;
    }
    return k_fighters;
}

const ScMenuEntry *sc_menu_stages(size_t *out_count) {
    if (out_count != NULL) {
        *out_count = STAGE_COUNT;
    }
    return k_stages;
}

const char *sc_menu_fighter_name(uint16_t chara_id) {
    for (size_t i = 0u; i < FIGHTER_COUNT; ++i) {
        if (k_fighters[i].id == chara_id) {
            return k_fighters[i].name;
        }
    }
    return "Unknown";
}

const char *sc_menu_stage_name(uint16_t stage_id) {
    for (size_t i = 0u; i < STAGE_COUNT; ++i) {
        if (k_stages[i].id == stage_id) {
            return k_stages[i].name;
        }
    }
    return "Unknown";
}

const char *sc_menu_mode_name(uint8_t mode) {
    switch (mode) {
    case SC_MENU_MODE_1P_CPU:     return "1P vs CPU";
    case SC_MENU_MODE_CPU_VS_CPU: return "CPU vs CPU";
    case SC_MENU_MODE_TRAINING:   return "Training";
    default:                      return "Unknown";
    }
}

static int32_t wrap_index(int32_t idx, int32_t count) {
    if (count <= 0) {
        return 0;
    }
    int32_t m = idx % count;
    return m < 0 ? m + count : m;
}

static int32_t find_fighter_index(uint16_t id) {
    for (size_t i = 0u; i < FIGHTER_COUNT; ++i) {
        if (k_fighters[i].id == id) {
            return (int32_t)i;
        }
    }
    return 0;
}

static int32_t find_stage_index(uint16_t id) {
    for (size_t i = 0u; i < STAGE_COUNT; ++i) {
        if (k_stages[i].id == id) {
            return (int32_t)i;
        }
    }
    return 0;
}

static int32_t screen_item_count(ScMenuScreen screen) {
    switch (screen) {
    case SC_MENU_SCREEN_TITLE:      return (int32_t)SC_MENU_MODE_COUNT + 1; // Modes + Exit
    case SC_MENU_SCREEN_CHARA_P1:   return (int32_t)FIGHTER_COUNT;
    case SC_MENU_SCREEN_CHARA_P2:   return (int32_t)FIGHTER_COUNT;
    case SC_MENU_SCREEN_STAGE:      return (int32_t)STAGE_COUNT;
    case SC_MENU_SCREEN_OPTIONS:    return 3; // CPU Level, Time Limit, Start Match
    case SC_MENU_SCREEN_POST_MATCH: return (int32_t)SC_POST_COUNT;
    default:                        return 1;
    }
}

void sc_menu_init(ScMenuState *menu) {
    if (menu == NULL) {
        return;
    }
    memset(menu, 0, sizeof(*menu));
    menu->screen = SC_MENU_SCREEN_TITLE;
    menu->cursor = 0;
    menu->last_winner = -1;
    menu->time_idx = 2u; // 180 seconds
    menu->config.stage_id = k_stages[0].id;
    menu->config.chara[0] = k_fighters[0].id;
    menu->config.chara[1] = k_fighters[1].id;
    menu->config.costume[0] = 0u;
    menu->config.costume[1] = 0u;
    menu->config.cpu_level = 3u;
    menu->config.mode = (uint8_t)SC_MENU_MODE_1P_CPU;
    menu->config.time_limit = k_time_options[menu->time_idx];
}

void sc_menu_enter_post_match(ScMenuState *menu, int32_t winner) {
    if (menu == NULL) {
        return;
    }
    menu->screen = SC_MENU_SCREEN_POST_MATCH;
    menu->cursor = (int32_t)SC_POST_REMATCH;
    menu->last_winner = winner;
}

static void cycle_costume(ScMenuState *menu, int side, int delta) {
    int32_t idx = find_fighter_index(menu->config.chara[side]);
    uint16_t max_c = k_fighters[idx].max_costumes;
    if (max_c == 0u) max_c = 1u;
    if (max_c > SC_MENU_MAX_COSTUMES) max_c = SC_MENU_MAX_COSTUMES;
    int32_t next = wrap_index((int32_t)menu->config.costume[side] + delta, (int32_t)max_c);
    menu->config.costume[side] = (uint8_t)next;
}

static ScMenuAction confirm_current(ScMenuState *menu) {
    switch (menu->screen) {
    case SC_MENU_SCREEN_TITLE:
        if (menu->cursor == (int32_t)SC_MENU_MODE_COUNT) {
            return SC_MENU_ACT_QUIT;
        }
        menu->config.mode = (uint8_t)menu->cursor;
        if (menu->config.mode == SC_MENU_MODE_TRAINING) {
            menu->time_idx = (uint32_t)(TIME_OPT_COUNT - 1u);
            menu->config.time_limit = 0u;
        }
        menu->screen = SC_MENU_SCREEN_CHARA_P1;
        menu->cursor = find_fighter_index(menu->config.chara[0]);
        return SC_MENU_ACT_NONE;

    case SC_MENU_SCREEN_CHARA_P1:
        menu->config.chara[0] = k_fighters[menu->cursor].id;
        if (menu->config.costume[0] >= k_fighters[menu->cursor].max_costumes) {
            menu->config.costume[0] = 0u;
        }
        menu->screen = SC_MENU_SCREEN_CHARA_P2;
        menu->cursor = find_fighter_index(menu->config.chara[1]);
        return SC_MENU_ACT_NONE;

    case SC_MENU_SCREEN_CHARA_P2:
        menu->config.chara[1] = k_fighters[menu->cursor].id;
        if (menu->config.costume[1] >= k_fighters[menu->cursor].max_costumes) {
            menu->config.costume[1] = 0u;
        }
        menu->screen = SC_MENU_SCREEN_STAGE;
        menu->cursor = find_stage_index(menu->config.stage_id);
        return SC_MENU_ACT_NONE;

    case SC_MENU_SCREEN_STAGE:
        menu->config.stage_id = k_stages[menu->cursor].id;
        menu->screen = SC_MENU_SCREEN_OPTIONS;
        menu->cursor = 2; // Highlight "Start Match" for quick confirmation
        return SC_MENU_ACT_NONE;

    case SC_MENU_SCREEN_OPTIONS:
        if (menu->cursor == 2) {
            return SC_MENU_ACT_START_MATCH;
        }
        // Pressing A on CPU or Time row advances value.
        if (menu->cursor == 0) {
            menu->config.cpu_level = (uint8_t)((menu->config.cpu_level % SC_MENU_CPU_LEVEL_MAX) + 1u);
        } else if (menu->cursor == 1) {
            menu->time_idx = (uint32_t)((menu->time_idx + 1u) % TIME_OPT_COUNT);
            menu->config.time_limit = k_time_options[menu->time_idx];
        }
        return SC_MENU_ACT_NONE;

    case SC_MENU_SCREEN_POST_MATCH:
        if (menu->cursor == (int32_t)SC_POST_REMATCH) {
            return SC_MENU_ACT_REMATCH;
        }
        if (menu->cursor == (int32_t)SC_POST_CHANGE_FIGHTER) {
            menu->screen = SC_MENU_SCREEN_CHARA_P1;
            menu->cursor = find_fighter_index(menu->config.chara[0]);
            return SC_MENU_ACT_NONE;
        }
        if (menu->cursor == (int32_t)SC_POST_CHANGE_STAGE) {
            menu->screen = SC_MENU_SCREEN_STAGE;
            menu->cursor = find_stage_index(menu->config.stage_id);
            return SC_MENU_ACT_NONE;
        }
        menu->screen = SC_MENU_SCREEN_TITLE;
        menu->cursor = (int32_t)menu->config.mode;
        return SC_MENU_ACT_NONE;

    default:
        return SC_MENU_ACT_NONE;
    }
}

static void go_back(ScMenuState *menu) {
    switch (menu->screen) {
    case SC_MENU_SCREEN_CHARA_P1:
        menu->screen = SC_MENU_SCREEN_TITLE;
        menu->cursor = (int32_t)menu->config.mode;
        break;
    case SC_MENU_SCREEN_CHARA_P2:
        menu->screen = SC_MENU_SCREEN_CHARA_P1;
        menu->cursor = find_fighter_index(menu->config.chara[0]);
        break;
    case SC_MENU_SCREEN_STAGE:
        menu->screen = SC_MENU_SCREEN_CHARA_P2;
        menu->cursor = find_fighter_index(menu->config.chara[1]);
        break;
    case SC_MENU_SCREEN_OPTIONS:
        menu->screen = SC_MENU_SCREEN_STAGE;
        menu->cursor = find_stage_index(menu->config.stage_id);
        break;
    case SC_MENU_SCREEN_POST_MATCH:
        menu->screen = SC_MENU_SCREEN_TITLE;
        menu->cursor = (int32_t)menu->config.mode;
        break;
    case SC_MENU_SCREEN_TITLE:
    default:
        break;
    }
}

ScMenuAction sc_menu_update(ScMenuState *menu, const ScMenuInput *in) {
    if (menu == NULL || in == NULL) {
        return SC_MENU_ACT_NONE;
    }

    int32_t count = screen_item_count(menu->screen);
    uint32_t k = in->keys_down;

    // Touch input: bottom bar [BACK | OK] or list row selection (tap highlighted row to confirm).
    if (in->touch_down) {
        if (in->touch_y >= BTN_BAR_Y) {
            if (in->touch_x < BTN_BACK_X1) {
                go_back(menu);
                return SC_MENU_ACT_NONE;
            }
            if (in->touch_x >= BTN_OK_X0) {
                return confirm_current(menu);
            }
        } else if (in->touch_y >= LIST_TOP_Y) {
            int32_t row = (int32_t)((in->touch_y - LIST_TOP_Y) / LIST_ROW_H);
            if (row >= 0 && row < count) {
                if (row == menu->cursor) {
                    return confirm_current(menu);
                }
                menu->cursor = row;
                return SC_MENU_ACT_NONE;
            }
        }
    }

    // D-Pad vertical navigation
    if (k & SC_MENU_KEY_DUP) {
        menu->cursor = wrap_index(menu->cursor - 1, count);
    } else if (k & SC_MENU_KEY_DDOWN) {
        menu->cursor = wrap_index(menu->cursor + 1, count);
    }

    // Horizontal / shoulder adjustments
    int hdelta = 0;
    if (k & (SC_MENU_KEY_DRIGHT | SC_MENU_KEY_R)) hdelta = 1;
    else if (k & (SC_MENU_KEY_DLEFT | SC_MENU_KEY_L)) hdelta = -1;

    if (hdelta != 0) {
        if (menu->screen == SC_MENU_SCREEN_CHARA_P1) {
            menu->config.chara[0] = k_fighters[menu->cursor].id;
            cycle_costume(menu, 0, hdelta);
        } else if (menu->screen == SC_MENU_SCREEN_CHARA_P2) {
            menu->config.chara[1] = k_fighters[menu->cursor].id;
            cycle_costume(menu, 1, hdelta);
        } else if (menu->screen == SC_MENU_SCREEN_OPTIONS) {
            if (menu->cursor == 0) {
                int32_t next = (int32_t)menu->config.cpu_level + hdelta;
                if (next < (int32_t)SC_MENU_CPU_LEVEL_MIN) next = (int32_t)SC_MENU_CPU_LEVEL_MAX;
                if (next > (int32_t)SC_MENU_CPU_LEVEL_MAX) next = (int32_t)SC_MENU_CPU_LEVEL_MIN;
                menu->config.cpu_level = (uint8_t)next;
            } else if (menu->cursor == 1) {
                int32_t next = wrap_index((int32_t)menu->time_idx + hdelta, (int32_t)TIME_OPT_COUNT);
                menu->time_idx = (uint32_t)next;
                menu->config.time_limit = k_time_options[menu->time_idx];
            }
        }
    }

    if (k & SC_MENU_KEY_B) {
        go_back(menu);
        return SC_MENU_ACT_NONE;
    }
    if (k & (SC_MENU_KEY_A | SC_MENU_KEY_START)) {
        return confirm_current(menu);
    }

    return SC_MENU_ACT_NONE;
}

void sc_menu_get_config(const ScMenuState *menu, ScMatchConfig *out_cfg) {
    if (menu == NULL || out_cfg == NULL) {
        return;
    }
    *out_cfg = menu->config;
    if (out_cfg->cpu_level < SC_MENU_CPU_LEVEL_MIN) out_cfg->cpu_level = SC_MENU_CPU_LEVEL_MIN;
    if (out_cfg->cpu_level > SC_MENU_CPU_LEVEL_MAX) out_cfg->cpu_level = SC_MENU_CPU_LEVEL_MAX;
}

// ---- Nintendo 3DS bottom console renderer (depthless, 0 extra VRAM) ----

#ifdef __3DS__

void sc_menu_draw_bottom(const ScMenuState *menu) {
    if (menu == NULL) {
        return;
    }
    printf("\x1b[2J\x1b[1;1H=== SparkingComet 3DS ===");

    switch (menu->screen) {
    case SC_MENU_SCREEN_TITLE:
        printf("\x1b[3;1HSelect Mode:");
        for (int32_t i = 0; i < (int32_t)SC_MENU_MODE_COUNT; ++i) {
            printf("\x1b[%d;2H%s %s", (int)(5 + i * 2),
                   menu->cursor == i ? ">" : " ", sc_menu_mode_name((uint8_t)i));
        }
        printf("\x1b[%d;2H%s Exit", (int)(5 + SC_MENU_MODE_COUNT * 2),
               menu->cursor == (int32_t)SC_MENU_MODE_COUNT ? ">" : " ");
        break;

    case SC_MENU_SCREEN_CHARA_P1:
    case SC_MENU_SCREEN_CHARA_P2: {
        int side = (menu->screen == SC_MENU_SCREEN_CHARA_P2) ? 1 : 0;
        printf("\x1b[3;1HSelect %s Fighter (L/R: Cost %u):",
               side == 0 ? "P1" : "CPU/P2", (unsigned)(menu->config.costume[side] + 1u));
        for (size_t i = 0u; i < FIGHTER_COUNT; ++i) {
            printf("\x1b[%d;2H%s %s", (int)(5 + i * 2),
                   menu->cursor == (int32_t)i ? ">" : " ", k_fighters[i].name);
        }
        break;
    }

    case SC_MENU_SCREEN_STAGE:
        printf("\x1b[3;1HSelect Stage:");
        for (size_t i = 0u; i < STAGE_COUNT; ++i) {
            printf("\x1b[%d;2H%s %s", (int)(5 + i * 2),
                   menu->cursor == (int32_t)i ? ">" : " ", k_stages[i].name);
        }
        break;

    case SC_MENU_SCREEN_OPTIONS:
        printf("\x1b[3;1HMatch Options:");
        printf("\x1b[5;2H%s CPU Level : %u",
               menu->cursor == 0 ? ">" : " ", (unsigned)menu->config.cpu_level);
        if (menu->config.time_limit == 0u) {
            printf("\x1b[7;2H%s Time Limit: INF", menu->cursor == 1 ? ">" : " ");
        } else {
            printf("\x1b[7;2H%s Time Limit: %us",
                   menu->cursor == 1 ? ">" : " ", (unsigned)menu->config.time_limit);
        }
        printf("\x1b[9;2H%s [ START BATTLE ]", menu->cursor == 2 ? ">" : " ");
        printf("\x1b[13;2HP1: %s (C%u)",
               sc_menu_fighter_name(menu->config.chara[0]), (unsigned)(menu->config.costume[0] + 1u));
        printf("\x1b[14;2HP2: %s (C%u)",
               sc_menu_fighter_name(menu->config.chara[1]), (unsigned)(menu->config.costume[1] + 1u));
        printf("\x1b[15;2HStage: %s", sc_menu_stage_name(menu->config.stage_id));
        break;

    case SC_MENU_SCREEN_POST_MATCH: {
        static const char *const post_labels[SC_POST_COUNT] = {
            "Rematch", "Change Fighters", "Change Stage", "Main Menu"
        };
        const char *win_txt = (menu->last_winner == 0) ? "P1 WINS!"
                            : (menu->last_winner == 1) ? "P2/CPU WINS!" : "DRAW";
        printf("\x1b[3;1HMatch Result: %s", win_txt);
        for (int32_t i = 0; i < (int32_t)SC_POST_COUNT; ++i) {
            printf("\x1b[%d;2H%s %s", (int)(5 + i * 2),
                   menu->cursor == i ? ">" : " ", post_labels[i]);
        }
        break;
    }
    }

    printf("\x1b[27;1H[B: BACK]                [A: OK]");
}

#endif /* __3DS__ */
