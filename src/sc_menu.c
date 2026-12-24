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

/* Pause overlay button rectangles on 320x240 bottom screen. */
#define PAUSE_BTN_X        36u
#define PAUSE_BTN_W        248u
#define PAUSE_RESUME_Y     106u
#define PAUSE_EXIT_Y       154u
#define PAUSE_BTN_H        36u

int sc_menu_pause_hit_test(uint16_t tx, uint16_t ty) {
    if (tx >= PAUSE_BTN_X && tx < (PAUSE_BTN_X + PAUSE_BTN_W)) {
        if (ty >= PAUSE_RESUME_Y && ty < (PAUSE_RESUME_Y + PAUSE_BTN_H)) {
            return 1;
        }
        if (ty >= PAUSE_EXIT_Y && ty < (PAUSE_EXIT_Y + PAUSE_BTN_H)) {
            return 2;
        }
    }
    return 0;
}

// ---- Nintendo 3DS bottom graphical framebuffer renderer (depthless, 0 extra VRAM) ----

#ifdef __3DS__

#define MENU_FB_W 320u
#define MENU_FB_H 240u

static void menu_put_px(uint8_t *fb, GSPGPU_FramebufferFormat fmt,
                        uint16_t x, uint16_t y, uint8_t r, uint8_t g, uint8_t b) {
    if (x >= MENU_FB_W || y >= MENU_FB_H) {
        return;
    }
    uint32_t idx = (uint32_t)x * MENU_FB_H + (MENU_FB_H - 1u - (uint32_t)y);
    if (fmt == GSP_RGB565_OES) {
        uint16_t *fb16 = (uint16_t *)fb;
        fb16[idx] = (uint16_t)(((uint16_t)(r >> 3) << 11u) |
                               ((uint16_t)(g >> 2) << 5u) |
                               (uint16_t)(b >> 3));
    } else {
        uint32_t off = idx * 3u;
        fb[off + 0u] = b;
        fb[off + 1u] = g;
        fb[off + 2u] = r;
    }
}

static void menu_fill_rect(uint8_t *fb, GSPGPU_FramebufferFormat fmt,
                           uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint32_t rgb) {
    uint8_t r = (uint8_t)((rgb >> 16u) & 0xFFu);
    uint8_t g = (uint8_t)((rgb >> 8u) & 0xFFu);
    uint8_t b = (uint8_t)(rgb & 0xFFu);
    for (uint16_t px = x; px < (uint16_t)(x + w) && px < MENU_FB_W; ++px) {
        for (uint16_t py = y; py < (uint16_t)(y + h) && py < MENU_FB_H; ++py) {
            menu_put_px(fb, fmt, px, py, r, g, b);
        }
    }
}

static void menu_glyph_5x7(char c, uint8_t cols[5]) {
    static const struct { char ch; uint8_t c[5]; } k_font[] = {
        { '0', {0x3E,0x51,0x49,0x45,0x3E} }, { '1', {0x00,0x42,0x7F,0x40,0x00} },
        { '2', {0x42,0x61,0x51,0x49,0x46} }, { '3', {0x21,0x41,0x45,0x4B,0x31} },
        { '4', {0x18,0x14,0x12,0x7F,0x10} }, { '5', {0x27,0x45,0x45,0x45,0x39} },
        { '6', {0x3C,0x4A,0x49,0x49,0x30} }, { '7', {0x01,0x71,0x09,0x05,0x03} },
        { '8', {0x36,0x49,0x49,0x49,0x36} }, { '9', {0x06,0x49,0x49,0x29,0x1E} },
        { 'A', {0x7E,0x11,0x11,0x11,0x7E} }, { 'B', {0x7F,0x49,0x49,0x49,0x36} },
        { 'C', {0x3E,0x41,0x41,0x41,0x22} }, { 'D', {0x7F,0x41,0x41,0x22,0x1C} },
        { 'E', {0x7F,0x49,0x49,0x49,0x41} }, { 'F', {0x7F,0x09,0x09,0x09,0x01} },
        { 'G', {0x3E,0x41,0x49,0x49,0x7A} }, { 'H', {0x7F,0x08,0x08,0x08,0x7F} },
        { 'I', {0x00,0x41,0x7F,0x41,0x00} }, { 'J', {0x20,0x40,0x41,0x3F,0x01} },
        { 'K', {0x7F,0x08,0x14,0x22,0x41} }, { 'L', {0x7F,0x40,0x40,0x40,0x40} },
        { 'M', {0x7F,0x02,0x0C,0x02,0x7F} }, { 'N', {0x7F,0x04,0x08,0x10,0x7F} },
        { 'O', {0x3E,0x41,0x41,0x41,0x3E} }, { 'P', {0x7F,0x09,0x09,0x09,0x06} },
        { 'Q', {0x3E,0x41,0x51,0x21,0x5E} }, { 'R', {0x7F,0x09,0x19,0x29,0x46} },
        { 'S', {0x46,0x49,0x49,0x49,0x31} }, { 'T', {0x01,0x01,0x7F,0x01,0x01} },
        { 'U', {0x3F,0x40,0x40,0x40,0x3F} }, { 'V', {0x1F,0x20,0x40,0x20,0x1F} },
        { 'W', {0x3F,0x40,0x38,0x40,0x3F} }, { 'X', {0x63,0x14,0x08,0x14,0x63} },
        { 'Y', {0x07,0x08,0x70,0x08,0x07} }, { 'Z', {0x61,0x51,0x49,0x45,0x43} },
        { '(', {0x00,0x1C,0x22,0x41,0x00} }, { ')', {0x00,0x41,0x22,0x1C,0x00} },
        { '[', {0x00,0x7F,0x41,0x41,0x00} }, { ']', {0x00,0x41,0x41,0x7F,0x00} },
        { '/', {0x20,0x10,0x08,0x04,0x02} }, { '-', {0x08,0x08,0x08,0x08,0x08} },
        { '+', {0x08,0x08,0x3E,0x08,0x08} }, { ':', {0x00,0x36,0x36,0x00,0x00} },
        { '!', {0x00,0x00,0x5F,0x00,0x00} }, { '.', {0x00,0x60,0x60,0x00,0x00} },
        { '\'', {0x00,0x05,0x03,0x00,0x00} }, { '>', {0x00,0x41,0x22,0x14,0x08} },
        { '<', {0x08,0x14,0x22,0x41,0x00} }, { '&', {0x36,0x49,0x55,0x22,0x50} },
    };
    if (c >= 'a' && c <= 'z') {
        c = (char)(c - 'a' + 'A');
    }
    memset(cols, 0, 5u);
    for (size_t i = 0u; i < sizeof(k_font) / sizeof(k_font[0]); ++i) {
        if (k_font[i].ch == c) {
            memcpy(cols, k_font[i].c, 5u);
            return;
        }
    }
}

static void menu_draw_text(uint8_t *fb, GSPGPU_FramebufferFormat fmt,
                           uint16_t x, uint16_t y, const char *txt,
                           uint32_t rgb, uint16_t scale) {
    if (txt == NULL || scale == 0u) {
        return;
    }
    uint8_t r = (uint8_t)((rgb >> 16u) & 0xFFu);
    uint8_t g = (uint8_t)((rgb >> 8u) & 0xFFu);
    uint8_t b = (uint8_t)(rgb & 0xFFu);
    uint16_t cx = x;
    for (const char *p = txt; *p != '\0'; ++p) {
        uint8_t cols[5];
        menu_glyph_5x7(*p, cols);
        for (uint16_t col = 0u; col < 5u; ++col) {
            uint8_t bits = cols[col];
            for (uint16_t row = 0u; row < 7u; ++row) {
                if (bits & (1u << row)) {
                    for (uint16_t sx = 0u; sx < scale; ++sx) {
                        for (uint16_t sy = 0u; sy < scale; ++sy) {
                            menu_put_px(fb, fmt,
                                        (uint16_t)(cx + col * scale + sx),
                                        (uint16_t)(y + row * scale + sy), r, g, b);
                        }
                    }
                }
            }
        }
        cx = (uint16_t)(cx + 6u * scale);
    }
}

static void menu_draw_centered(uint8_t *fb, GSPGPU_FramebufferFormat fmt,
                               uint16_t bx, uint16_t bw, uint16_t y,
                               const char *txt, uint32_t rgb, uint16_t scale, int shadow) {
    if (txt == NULL) {
        return;
    }
    uint16_t len = (uint16_t)strlen(txt);
    uint16_t tw = (len > 0u) ? (uint16_t)((len * 6u - 1u) * scale) : 0u;
    uint16_t lx = (bw > tw) ? (uint16_t)(bx + (bw - tw) / 2u) : bx;
    if (shadow) {
        menu_draw_text(fb, fmt, (uint16_t)(lx + 1u), (uint16_t)(y + 1u), txt, 0x05070Du, scale);
    }
    menu_draw_text(fb, fmt, lx, y, txt, rgb, scale);
}

static void menu_draw_backdrop(uint8_t *fb, GSPGPU_FramebufferFormat fmt,
                               const char *title, const char *badge, uint32_t accent_rgb) {
    menu_fill_rect(fb, fmt, 0u, 0u, MENU_FB_W, MENU_FB_H, 0x0B0F18u);
    for (uint16_t y = 26u; y < 204u; y = (uint16_t)(y + 4u)) {
        menu_fill_rect(fb, fmt, 0u, y, MENU_FB_W, 1u, 0x0F1522u);
    }
    /* Metallic top header bar */
    menu_fill_rect(fb, fmt, 0u, 0u, MENU_FB_W, 24u, 0x161E30u);
    menu_fill_rect(fb, fmt, 0u, 23u, MENU_FB_W, 2u, accent_rgb);
    menu_fill_rect(fb, fmt, 0u, 0u, 5u, 23u, accent_rgb);
    menu_draw_text(fb, fmt, 12u, 9u, title, 0xFFFFFFu, 1u);
    if (badge != NULL && badge[0] != '\0') {
        uint16_t blen = (uint16_t)strlen(badge);
        uint16_t bw = (uint16_t)(blen * 6u + 12u);
        uint16_t bx = (MENU_FB_W > bw + 8u) ? (uint16_t)(MENU_FB_W - bw - 8u) : 8u;
        menu_fill_rect(fb, fmt, bx, 5u, bw, 14u, 0x0C1220u);
        menu_draw_centered(fb, fmt, bx, bw, 9u, badge, accent_rgb, 1u, 0);
    }
}

static void menu_draw_row(uint8_t *fb, GSPGPU_FramebufferFormat fmt,
                          int32_t row_idx, const char *label, const char *right_tag,
                          int selected, uint32_t accent_rgb) {
    uint16_t y = (uint16_t)(LIST_TOP_Y + (uint32_t)row_idx * LIST_ROW_H);
    uint16_t x = 10u;
    uint16_t w = 300u;
    uint16_t h = (uint16_t)(LIST_ROW_H - 2u);
    if (selected) {
        menu_fill_rect(fb, fmt, x, y, w, h, accent_rgb);
        menu_fill_rect(fb, fmt, (uint16_t)(x + 4u), (uint16_t)(y + 1u),
                       (uint16_t)(w - 5u), (uint16_t)(h - 2u), 0x22304Cu);
        menu_draw_text(fb, fmt, (uint16_t)(x + 9u), (uint16_t)(y + 4u), ">", accent_rgb, 1u);
        menu_draw_text(fb, fmt, (uint16_t)(x + 20u), (uint16_t)(y + 4u), label, 0xFFFFFFu, 1u);
    } else {
        uint32_t bg = (row_idx & 1) ? 0x111726u : 0x141B2Cu;
        menu_fill_rect(fb, fmt, x, y, w, h, bg);
        menu_fill_rect(fb, fmt, x, y, 2u, h, 0x28344Eu);
        menu_draw_text(fb, fmt, (uint16_t)(x + 20u), (uint16_t)(y + 4u), label, 0xB8C6E0u, 1u);
    }
    if (right_tag != NULL && right_tag[0] != '\0') {
        uint16_t rlen = (uint16_t)strlen(right_tag);
        uint16_t rw = (uint16_t)(rlen * 6u);
        uint16_t rx = (uint16_t)(x + w - rw - 8u);
        menu_draw_text(fb, fmt, rx, (uint16_t)(y + 4u), right_tag,
                       selected ? 0xFFE478u : 0x6E82A8u, 1u);
    }
}

static void menu_draw_bottom_bar(uint8_t *fb, GSPGPU_FramebufferFormat fmt,
                                 const char *back_label, const char *ok_label,
                                 const char *mid_hint, uint32_t ok_rgb) {
    menu_fill_rect(fb, fmt, 0u, 203u, MENU_FB_W, 37u, 0x101624u);
    menu_fill_rect(fb, fmt, 0u, 203u, MENU_FB_W, 1u, 0x2F3E5Cu);

    /* Left touch button [B: BACK] matching BTN_BACK_X1 (120) */
    menu_fill_rect(fb, fmt, 8u, 208u, 108u, 26u, 0x3A4864u);
    menu_fill_rect(fb, fmt, 9u, 209u, 106u, 24u, 0x192234u);
    menu_draw_centered(fb, fmt, 8u, 108u, 218u, back_label, 0xDCE6FAu, 1u, 1);

    /* Center hint / status */
    if (mid_hint != NULL && mid_hint[0] != '\0') {
        menu_draw_centered(fb, fmt, 118u, 84u, 218u, mid_hint, 0x8CA2C8u, 1u, 0);
    }

    /* Right touch button [A: OK] matching BTN_OK_X0 (200) */
    menu_fill_rect(fb, fmt, 204u, 208u, 108u, 26u, 0xFFFFFFu);
    menu_fill_rect(fb, fmt, 205u, 209u, 106u, 24u, ok_rgb);
    menu_draw_centered(fb, fmt, 204u, 108u, 218u, ok_label, 0x0B0F18u, 1u, 0);
}

void sc_menu_draw_bottom_status(const ScMenuState *menu, int dsp_ok, int sfx_ok, const char *status_msg) {
    if (menu == NULL) {
        return;
    }
    uint8_t *fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    if (fb == NULL) {
        return;
    }
    GSPGPU_FramebufferFormat fmt = gfxGetScreenFormat(GFX_BOTTOM);
    char buf[64];

    switch (menu->screen) {
    case SC_MENU_SCREEN_TITLE: {
        static const char *const mode_tags[SC_MENU_MODE_COUNT] = { "DUEL", "WATCH", "INF KI" };
        menu_draw_backdrop(fb, fmt, "SPARKING COMET 3DS", "V0.2", 0xF2A018u);
        for (int32_t i = 0; i < (int32_t)SC_MENU_MODE_COUNT; ++i) {
            menu_draw_row(fb, fmt, i, sc_menu_mode_name((uint8_t)i), mode_tags[i],
                          menu->cursor == i, 0xF2A018u);
        }
        menu_draw_row(fb, fmt, (int32_t)SC_MENU_MODE_COUNT, "Exit to Home", "QUIT",
                      menu->cursor == (int32_t)SC_MENU_MODE_COUNT, 0xE44038u);

        /* Info card with audio/roster readiness */
        menu_fill_rect(fb, fmt, 10u, 114u, 300u, 74u, 0x131B2Cu);
        menu_fill_rect(fb, fmt, 10u, 114u, 300u, 2u, 0x2884ECu);
        menu_draw_text(fb, fmt, 18u, 122u, "NATIVE BT3 COMBAT ENGINE (OLD 3DS)", 0xF2C864u, 1u);
        snprintf(buf, sizeof(buf), "AUDIO DSP: %s   SFX BANK: %s",
                 dsp_ok ? "READY" : "OFF", sfx_ok ? "OK" : "NONE");
        menu_draw_text(fb, fmt, 18u, 138u, buf, dsp_ok && sfx_ok ? 0x62E090u : 0xE09840u, 1u);
        menu_draw_text(fb, fmt, 18u, 154u, "D-PAD / TOUCH: SELECT   A: CONFIRM", 0x9CB2D4u, 1u);
        menu_draw_text(fb, fmt, 18u, 170u, "ROSTER: 7 STAGES / 17 FIGHTERS", 0x7A90B8u, 1u);
        menu_draw_bottom_bar(fb, fmt, "B: --", "A: SELECT", "30 FPS", 0xF2A018u);
        break;
    }

    case SC_MENU_SCREEN_CHARA_P1:
    case SC_MENU_SCREEN_CHARA_P2: {
        int side = (menu->screen == SC_MENU_SCREEN_CHARA_P2) ? 1 : 0;
        uint32_t accent = side == 0 ? 0x2884ECu : 0xE43C34u;
        snprintf(buf, sizeof(buf), "COST %u", (unsigned)(menu->config.costume[side] + 1u));
        menu_draw_backdrop(fb, fmt, side == 0 ? "SELECT P1 FIGHTER" : "SELECT P2 / CPU FIGHTER",
                           buf, accent);
        for (size_t i = 0u; i < FIGHTER_COUNT; ++i) {
            char tag[16];
            snprintf(tag, sizeof(tag), "C1-%u", (unsigned)k_fighters[i].max_costumes);
            menu_draw_row(fb, fmt, (int32_t)i, k_fighters[i].name, tag,
                          menu->cursor == (int32_t)i, accent);
        }
        /* Matchup footer strip above buttons */
        menu_fill_rect(fb, fmt, 10u, 180u, 300u, 18u, 0x121928u);
        if (side == 0) {
            snprintf(buf, sizeof(buf), "P1: %s (L/R: COSTUME)",
                     k_fighters[menu->cursor].name);
        } else {
            snprintf(buf, sizeof(buf), "P1: %s  VS  P2: %s",
                     sc_menu_fighter_name(menu->config.chara[0]), k_fighters[menu->cursor].name);
        }
        menu_draw_text(fb, fmt, 16u, 186u, buf, 0xD8E4F8u, 1u);
        menu_draw_bottom_bar(fb, fmt, "B: BACK", "A: PICK", "L/R: COST", accent);
        break;
    }

    case SC_MENU_SCREEN_STAGE: {
        menu_draw_backdrop(fb, fmt, "SELECT BATTLE STAGE", "STEP 3/4", 0x24A86Cu);
        for (size_t i = 0u; i < STAGE_COUNT; ++i) {
            char tag[16];
            snprintf(tag, sizeof(tag), "STG %02u", (unsigned)k_stages[i].id);
            menu_draw_row(fb, fmt, (int32_t)i, k_stages[i].name, tag,
                          menu->cursor == (int32_t)i, 0x24A86Cu);
        }
        menu_fill_rect(fb, fmt, 10u, 152u, 300u, 42u, 0x121928u);
        menu_fill_rect(fb, fmt, 10u, 152u, 3u, 42u, 0x24A86Cu);
        snprintf(buf, sizeof(buf), "P1: %s", sc_menu_fighter_name(menu->config.chara[0]));
        menu_draw_text(fb, fmt, 18u, 160u, buf, 0x70B4FFu, 1u);
        snprintf(buf, sizeof(buf), "P2: %s", sc_menu_fighter_name(menu->config.chara[1]));
        menu_draw_text(fb, fmt, 18u, 176u, buf, 0xFF887Cu, 1u);
        menu_draw_bottom_bar(fb, fmt, "B: BACK", "A: NEXT", "ARENA", 0x24A86Cu);
        break;
    }

    case SC_MENU_SCREEN_OPTIONS: {
        menu_draw_backdrop(fb, fmt, "MATCH OPTIONS", "READY", 0xF2A018u);
        snprintf(buf, sizeof(buf), "LVL %u / 5", (unsigned)menu->config.cpu_level);
        menu_draw_row(fb, fmt, 0, "CPU Difficulty", buf, menu->cursor == 0, 0x2884ECu);
        if (menu->config.time_limit == 0u) {
            snprintf(buf, sizeof(buf), "INFINITE");
        } else {
            snprintf(buf, sizeof(buf), "%u SEC", (unsigned)menu->config.time_limit);
        }
        menu_draw_row(fb, fmt, 1, "Time Limit", buf, menu->cursor == 1, 0x2884ECu);
        menu_draw_row(fb, fmt, 2, "START BATTLE!", "GO!", menu->cursor == 2, 0xF2A018u);

        /* Visual CPU difficulty meter */
        menu_fill_rect(fb, fmt, 10u, 90u, 300u, 16u, 0x121928u);
        menu_draw_text(fb, fmt, 18u, 95u, "CPU POWER:", 0x9CB2D4u, 1u);
        for (uint32_t lv = 1u; lv <= SC_MENU_CPU_LEVEL_MAX; ++lv) {
            uint32_t col = (lv <= menu->config.cpu_level)
                ? (lv >= 4u ? 0xE43C34u : 0xF2A018u) : 0x222D44u;
            menu_fill_rect(fb, fmt, (uint16_t)(92u + (lv - 1u) * 38u), 94u, 32u, 8u, col);
        }

        /* Matchup summary card */
        menu_fill_rect(fb, fmt, 10u, 114u, 300u, 74u, 0x131B2Cu);
        menu_fill_rect(fb, fmt, 10u, 114u, 300u, 2u, 0xF2A018u);
        snprintf(buf, sizeof(buf), "MODE : %s", sc_menu_mode_name(menu->config.mode));
        menu_draw_text(fb, fmt, 18u, 122u, buf, 0xF2C864u, 1u);
        snprintf(buf, sizeof(buf), "P1   : %s (C%u)",
                 sc_menu_fighter_name(menu->config.chara[0]), (unsigned)(menu->config.costume[0] + 1u));
        menu_draw_text(fb, fmt, 18u, 138u, buf, 0x70B4FFu, 1u);
        snprintf(buf, sizeof(buf), "P2   : %s (C%u)",
                 sc_menu_fighter_name(menu->config.chara[1]), (unsigned)(menu->config.costume[1] + 1u));
        menu_draw_text(fb, fmt, 18u, 154u, buf, 0xFF887Cu, 1u);
        snprintf(buf, sizeof(buf), "STAGE: %s", sc_menu_stage_name(menu->config.stage_id));
        menu_draw_text(fb, fmt, 18u, 170u, buf, 0x7CE0A0u, 1u);
        menu_draw_bottom_bar(fb, fmt, "B: BACK", "A: FIGHT!", "L/R: TUNE", 0xF2A018u);
        break;
    }

    case SC_MENU_SCREEN_POST_MATCH: {
        static const char *const post_labels[SC_POST_COUNT] = {
            "Rematch", "Change Fighters", "Change Stage", "Main Menu"
        };
        static const char *const post_tags[SC_POST_COUNT] = {
            "AGAIN", "ROSTER", "ARENA", "TITLE"
        };
        const char *win_txt = (menu->last_winner == 0) ? "P1 VICTORY!"
                            : (menu->last_winner == 1) ? "P2 / CPU WINS!" : "MATCH ENDED";
        uint32_t win_col = (menu->last_winner == 0) ? 0xF2A018u
                         : (menu->last_winner == 1) ? 0xE43C34u : 0x2884ECu;
        menu_draw_backdrop(fb, fmt, "BATTLE RESULT", "FINISH", win_col);

        for (int32_t i = 0; i < (int32_t)SC_POST_COUNT; ++i) {
            menu_draw_row(fb, fmt, i, post_labels[i], post_tags[i], menu->cursor == i, win_col);
        }

        /* Victory banner card */
        menu_fill_rect(fb, fmt, 10u, 112u, 300u, 76u, 0x141C2Eu);
        menu_fill_rect(fb, fmt, 10u, 112u, 300u, 3u, win_col);
        menu_draw_centered(fb, fmt, 10u, 300u, 126u, win_txt, win_col, 2u, 1);
        snprintf(buf, sizeof(buf), "%s VS %s",
                 sc_menu_fighter_name(menu->config.chara[0]),
                 sc_menu_fighter_name(menu->config.chara[1]));
        menu_draw_centered(fb, fmt, 10u, 300u, 156u, buf, 0xD8E4F8u, 1u, 0);
        menu_draw_centered(fb, fmt, 10u, 300u, 170u,
                           sc_menu_stage_name(menu->config.stage_id), 0x8CA4C8u, 1u, 0);
        menu_draw_bottom_bar(fb, fmt, "B: TITLE", "A: OK", "RESULT", win_col);
        break;
    }
    }

    /* Optional transient error/status toast above the bottom button bar */
    if (status_msg != NULL && status_msg[0] != '\0') {
        menu_fill_rect(fb, fmt, 10u, 184u, 300u, 16u, 0x5C1818u);
        menu_fill_rect(fb, fmt, 10u, 184u, 300u, 1u, 0xFF6060u);
        menu_draw_centered(fb, fmt, 10u, 300u, 189u, status_msg, 0xFFFFFFu, 1u, 0);
    }
}

void sc_menu_draw_bottom(const ScMenuState *menu) {
    sc_menu_draw_bottom_status(menu, 1, 1, NULL);
}

void sc_menu_draw_pause_bottom(const ScMatchConfig *cfg) {
    uint8_t *fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    if (fb == NULL) {
        return;
    }
    GSPGPU_FramebufferFormat fmt = gfxGetScreenFormat(GFX_BOTTOM);
    char buf[64];

    menu_draw_backdrop(fb, fmt, "BATTLE PAUSED", "PAUSE", 0xF2A018u);

    /* Current battle summary card */
    menu_fill_rect(fb, fmt, 16u, 36u, 288u, 56u, 0x131B2Cu);
    menu_fill_rect(fb, fmt, 16u, 36u, 288u, 2u, 0x2884ECu);
    if (cfg != NULL) {
        snprintf(buf, sizeof(buf), "%s  VS  %s",
                 sc_menu_fighter_name(cfg->chara[0]), sc_menu_fighter_name(cfg->chara[1]));
        menu_draw_centered(fb, fmt, 16u, 288u, 48u, buf, 0xFFFFFFu, 1u, 1);
        snprintf(buf, sizeof(buf), "STAGE: %s", sc_menu_stage_name(cfg->stage_id));
        menu_draw_centered(fb, fmt, 16u, 288u, 64u, buf, 0x8EB0D8u, 1u, 0);
        snprintf(buf, sizeof(buf), "MODE: %s   CPU LVL: %u",
                 sc_menu_mode_name(cfg->mode), (unsigned)cfg->cpu_level);
        menu_draw_centered(fb, fmt, 16u, 288u, 78u, buf, 0xF2C864u, 1u, 0);
    }

    /* Touch button 1: RESUME BATTLE */
    menu_fill_rect(fb, fmt, PAUSE_BTN_X, PAUSE_RESUME_Y, PAUSE_BTN_W, PAUSE_BTN_H, 0xFFFFFFu);
    menu_fill_rect(fb, fmt, (uint16_t)(PAUSE_BTN_X + 2u), (uint16_t)(PAUSE_RESUME_Y + 2u),
                   (uint16_t)(PAUSE_BTN_W - 4u), (uint16_t)(PAUSE_BTN_H - 4u), 0x24A86Cu);
    menu_draw_centered(fb, fmt, PAUSE_BTN_X, PAUSE_BTN_W, (uint16_t)(PAUSE_RESUME_Y + 14u),
                       "RESUME BATTLE (START)", 0x0B0F18u, 1u, 0);

    /* Touch button 2: EXIT TO MENU */
    menu_fill_rect(fb, fmt, PAUSE_BTN_X, PAUSE_EXIT_Y, PAUSE_BTN_W, PAUSE_BTN_H, 0xFF887Cu);
    menu_fill_rect(fb, fmt, (uint16_t)(PAUSE_BTN_X + 2u), (uint16_t)(PAUSE_EXIT_Y + 2u),
                   (uint16_t)(PAUSE_BTN_W - 4u), (uint16_t)(PAUSE_BTN_H - 4u), 0x7A1E24u);
    menu_draw_centered(fb, fmt, PAUSE_BTN_X, PAUSE_BTN_W, (uint16_t)(PAUSE_EXIT_Y + 14u),
                       "EXIT TO MENU (START+SEL)", 0xFFFFFFu, 1u, 1);

    /* Footer hint */
    menu_fill_rect(fb, fmt, 0u, 212u, MENU_FB_W, 28u, 0x101624u);
    menu_fill_rect(fb, fmt, 0u, 212u, MENU_FB_W, 1u, 0x2F3E5Cu);
    menu_draw_centered(fb, fmt, 0u, MENU_FB_W, 223u,
                       "TAP AN OPTION OR PRESS START", 0x9CB2D4u, 1u, 0);
}

#endif /* __3DS__ */
