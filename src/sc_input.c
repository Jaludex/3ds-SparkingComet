#include "sc_input.h"

#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#ifdef __3DS__
#include <3ds.h>
#endif

// ---- Default Old 3DS bottom touchscreen layout (320x240, 2x4 grid) ----

void sc_input_config_default(ScInputConfig *cfg) {
    if (cfg == NULL) {
        return;
    }
    memset(cfg, 0, sizeof(*cfg));
    cfg->cpad_deadzone = SC_CPAD_DEFAULT_DEADZONE;
    cfg->cpad_max = SC_CPAD_DEFAULT_MAX;
    cfg->cstick_deadzone = SC_CPAD_DEFAULT_DEADZONE;
    cfg->cstick_max = SC_CPAD_DEFAULT_MAX;
    cfg->zone_count = SC_TOUCH_ZONE_COUNT;

    // Clean 2x2 layout inside 320x240 for the 4 commands without dedicated Old 3DS buttons:
    // Top row (y=32, h=84): Transform (R3) & Team Switch (L3+R3, for 5v5 / Tag).
    // Bottom row (y=128, h=80): Descend (R2) & Z-Search (L1).
    static const struct {
        uint16_t x;
        uint16_t y;
        uint16_t w;
        uint16_t h;
        uint32_t mask;
        uint32_t color_rgb;
        const char *label;
    } defs[SC_TOUCH_ZONE_COUNT] = {
        {  12u,  32u, 144u, 84u, SC_PS2_R3,              0xF2A018u, "TRANSFORM" },
        { 164u,  32u, 144u, 84u, SC_PS2_L3 | SC_PS2_R3,  0x24B078u, "SWITCH"    },
        {  12u, 128u, 144u, 80u, SC_PS2_R2,              0x2890E8u, "DESCEND"   },
        { 164u, 128u, 144u, 80u, SC_PS2_L1,              0xE46C24u, "Z-SEARCH"  },
    };

    for (uint32_t i = 0u; i < SC_TOUCH_ZONE_COUNT; ++i) {
        cfg->zones[i].x = defs[i].x;
        cfg->zones[i].y = defs[i].y;
        cfg->zones[i].w = defs[i].w;
        cfg->zones[i].h = defs[i].h;
        cfg->zones[i].ps2_mask = defs[i].mask;
        cfg->zones[i].color_rgb = defs[i].color_rgb;
        cfg->zones[i].label = defs[i].label;
    }
}

// ---- Hit testing & analog stick normalization ----

int sc_input_hit_test(const ScInputConfig *cfg, uint16_t tx, uint16_t ty) {
    if (cfg == NULL) {
        return -1;
    }
    uint32_t count = cfg->zone_count;
    if (count > SC_TOUCH_ZONE_COUNT) {
        count = SC_TOUCH_ZONE_COUNT;
    }
    for (uint32_t i = 0u; i < count; ++i) {
        const ScTouchZone *z = &cfg->zones[i];
        if (z->w == 0u || z->h == 0u) {
            continue;
        }
        uint32_t x1 = (uint32_t)z->x + (uint32_t)z->w;
        uint32_t y1 = (uint32_t)z->y + (uint32_t)z->h;
        if ((uint32_t)tx >= (uint32_t)z->x && (uint32_t)tx < x1 &&
            (uint32_t)ty >= (uint32_t)z->y && (uint32_t)ty < y1) {
            return (int)i;
        }
    }
    return -1;
}

static void normalize_stick(int16_t raw_x, int16_t raw_y,
                            int16_t deadzone, int16_t max_val,
                            float *out_x, float *out_y) {
    if (max_val <= 0) {
        *out_x = 0.0f;
        *out_y = 0.0f;
        return;
    }
    if (deadzone < 0) {
        deadzone = 0;
    }
    if (deadzone >= max_val) {
        *out_x = 0.0f;
        *out_y = 0.0f;
        return;
    }

    // 3DS Circle Pad / C-Stick reports +Y upward; PS2 DualShock reports +Y downward.
    float fx = (float)raw_x;
    float fy = -(float)raw_y;
    float mag = sqrtf(fx * fx + fy * fy);

    if (mag <= (float)deadzone) {
        *out_x = 0.0f;
        *out_y = 0.0f;
        return;
    }

    float scaled = (mag - (float)deadzone) / (float)(max_val - deadzone);
    if (scaled > 1.0f) {
        scaled = 1.0f;
    }
    *out_x = (fx / mag) * scaled;
    *out_y = (fy / mag) * scaled;
}

static uint8_t stick_float_to_u8(float v) {
    if (v <= -1.0f) {
        return 0u;
    }
    if (v >= 1.0f) {
        return 255u;
    }
    if (v == 0.0f) {
        return SC_PS2_STICK_CENTER;
    }
    // Map [-1, 1] -> [0, 255] centered at 127 (0x7F), matching Pad_StickToFloat.
    float raw = 127.5f + v * 127.5f;
    if (raw < 0.0f) {
        return 0u;
    }
    if (raw > 255.0f) {
        return 255u;
    }
    return (uint8_t)(raw + 0.5f);
}

static uint32_t stick_digital_bits(float x, float y,
                                   uint32_t bit_left, uint32_t bit_right,
                                   uint32_t bit_down, uint32_t bit_up) {
    float ax = fabsf(x);
    float ay = fabsf(y);
    if (ax < 0.5f && ay < 0.5f) {
        return 0u;
    }
    // Dominant axis only, matching BT3 Pad_Update behavior.
    if (ax >= ay) {
        return x < 0.0f ? bit_left : bit_right;
    }
    return y < 0.0f ? bit_up : bit_down;
}

// ---- Core 3DS -> PS2 hybrid mapping ----

void sc_input_map_3ds_to_ps2(const ScInput3dsState *in,
                             const ScInputConfig *cfg,
                             ScInputPs2 *out) {
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->lx = SC_PS2_STICK_CENTER;
    out->ly = SC_PS2_STICK_CENTER;
    out->rx = SC_PS2_STICK_CENTER;
    out->ry = SC_PS2_STICK_CENTER;

    if (in == NULL) {
        return;
    }

    ScInputConfig default_cfg;
    if (cfg == NULL) {
        sc_input_config_default(&default_cfg);
        cfg = &default_cfg;
    }

    uint32_t held = 0u;
    uint32_t k = in->keys_held;

    // Face buttons (BT3 ergonomic layout on 3DS diamond):
    // Y -> Square (Melee), X -> Triangle (Ki Blast), A -> Circle (Guard), B -> Cross (Dash/Step)
    if (k & SC_3DS_KEY_Y)      held |= SC_PS2_SQUARE;
    if (k & SC_3DS_KEY_X)      held |= SC_PS2_TRIANGLE;
    if (k & SC_3DS_KEY_A)      held |= SC_PS2_CIRCLE;
    if (k & SC_3DS_KEY_B)      held |= SC_PS2_CROSS;

    // D-Pad (1:1 PS2 directional pad: movement, directional combos & Blast/Ultimate inputs,
    // working alongside the Circle Pad via BT3 BtlInput_MergeStick).
    // Descend (R2) and Z-Search (L1) remain accessible on the bottom Combat Pad and New 3DS ZL/ZR.
    if (k & SC_3DS_KEY_DUP)    held |= SC_PS2_UP;
    if (k & SC_3DS_KEY_DDOWN)  held |= SC_PS2_DOWN;
    if (k & SC_3DS_KEY_DLEFT)  held |= SC_PS2_LEFT;
    if (k & SC_3DS_KEY_DRIGHT) held |= SC_PS2_RIGHT;
    if (k & SC_3DS_KEY_START)  held |= SC_PS2_START;
    if (k & SC_3DS_KEY_SELECT) held |= SC_PS2_SELECT;

    // Shoulders: Old 3DS has L/R -> L2 (Ki Charge / Blast modifier) and R1 (Ascend).
    // New 3DS optional ZL/ZR map directly to L1 (Lock-On) and R2 (Descend).
    if (k & SC_3DS_KEY_L)      held |= SC_PS2_L2;
    if (k & SC_3DS_KEY_R)      held |= SC_PS2_R1;
    if (k & SC_3DS_KEY_ZL)     held |= SC_PS2_L1;
    if (k & SC_3DS_KEY_ZR)     held |= SC_PS2_R2;

    // Bottom touchscreen shortcut zones (OR'd with physical buttons).
    if (in->touch_active || (k & SC_3DS_KEY_TOUCH)) {
        int zone_idx = sc_input_hit_test(cfg, in->touch_x, in->touch_y);
        if (zone_idx >= 0 && (uint32_t)zone_idx < SC_TOUCH_ZONE_COUNT) {
            out->touch_zones_mask |= (1u << (uint32_t)zone_idx);
            held |= cfg->zones[zone_idx].ps2_mask;
        }
    }

    // Analog sticks
    normalize_stick(in->cpad_x, in->cpad_y,
                    cfg->cpad_deadzone, cfg->cpad_max,
                    &out->left_x, &out->left_y);
    normalize_stick(in->cstick_x, in->cstick_y,
                    cfg->cstick_deadzone, cfg->cstick_max,
                    &out->right_x, &out->right_y);

    out->lx = stick_float_to_u8(out->left_x);
    out->ly = stick_float_to_u8(out->left_y);
    out->rx = stick_float_to_u8(out->right_x);
    out->ry = stick_float_to_u8(out->right_y);

    held |= stick_digital_bits(out->left_x, out->left_y,
                               SC_PS2_LSTICK_LEFT, SC_PS2_LSTICK_RIGHT,
                               SC_PS2_LSTICK_DOWN, SC_PS2_LSTICK_UP);
    held |= stick_digital_bits(out->right_x, out->right_y,
                               SC_PS2_RSTICK_LEFT, SC_PS2_RSTICK_RIGHT,
                               SC_PS2_RSTICK_DOWN, SC_PS2_RSTICK_UP);

    out->held = held;
}

void sc_input_clash_mash_reset(ScClashMashState *st) {
    if (st != NULL) {
        memset(st, 0, sizeof(*st));
    }
}

void sc_input_apply_clash_mash(ScClashMashState *st,
                               int clash_active,
                               int btn_down,
                               ScInputPs2 *ps2) {
    if (st == NULL || ps2 == NULL) {
        return;
    }
    int down = (btn_down != 0) ? 1 : 0;
    if (!clash_active) {
        st->pending_steps = 0u;
        st->prev_btn_down = (uint8_t)down;
        return;
    }
    /* Each fresh rapid press of A queues 2 distinct directional edges (~half a PS2 stick rotation),
     * matching rapid DualShock 2 stick spinning (~14-16 BTLC_DIR_P/sec at 7-8 taps/sec) while
     * still requiring continuous rapid presses (holding A never auto-mashes). */
    if (down && !st->prev_btn_down) {
        st->pending_steps = 2u;
    }
    st->prev_btn_down = (uint8_t)down;

    /* Suppress Circle (Guard) during active clash so mashing A has no unintended post-clash side effects. */
    ps2->held &= ~SC_PS2_CIRCLE;

    if (st->pending_steps > 0u) {
        static const uint32_t k_dirs[4] = {
            SC_PS2_UP, SC_PS2_RIGHT, SC_PS2_DOWN, SC_PS2_LEFT
        };
        st->pending_steps--;
        st->dir_phase = (uint8_t)((st->dir_phase + 1u) & 3u);
        ps2->held &= ~(SC_PS2_UP | SC_PS2_RIGHT | SC_PS2_DOWN | SC_PS2_LEFT |
                       SC_PS2_LSTICK_UP | SC_PS2_LSTICK_RIGHT |
                       SC_PS2_LSTICK_DOWN | SC_PS2_LSTICK_LEFT);
        ps2->left_x = 0.0f;
        ps2->left_y = 0.0f;
        ps2->lx = SC_PS2_STICK_CENTER;
        ps2->ly = SC_PS2_STICK_CENTER;
        ps2->held |= k_dirs[st->dir_phase];
    }
}

// ---- DualShock 2 18-byte report encoder (compatible with sc_bt3_set_pad_hook) ----

void sc_input_to_ps2_report(const ScInputPs2 *in, uint8_t out_data[18]) {
    if (out_data == NULL) {
        return;
    }
    memset(out_data, 0, 18u);
    if (in == NULL) {
        out_data[0] = 0xFFu;
        out_data[1] = 0xFFu;
        out_data[2] = SC_PS2_STICK_CENTER;
        out_data[3] = SC_PS2_STICK_CENTER;
        out_data[4] = SC_PS2_STICK_CENTER;
        out_data[5] = SC_PS2_STICK_CENTER;
        return;
    }

    // Bytes 0..1: digital buttons, active-low (0 = pressed, 1 = released).
    out_data[0] = (uint8_t)(~(in->held & 0xFFu) & 0xFFu);
    out_data[1] = (uint8_t)(~((in->held >> 8u) & 0xFFu) & 0xFFu);

    // Bytes 2..5: RX, RY, LX, LY (matches PAD_DATA_* in sys/pad.h).
    out_data[2] = in->rx;
    out_data[3] = in->ry;
    out_data[4] = in->lx;
    out_data[5] = in->ly;

    // Bytes 6..17: DualShock 2 analog pressure bytes (Right, Left, Up, Down, Tri, Cir, Cross, Sq, L1, R1, L2, R2).
    static const uint32_t pressure_bits[12] = {
        SC_PS2_RIGHT, SC_PS2_LEFT, SC_PS2_UP, SC_PS2_DOWN,
        SC_PS2_TRIANGLE, SC_PS2_CIRCLE, SC_PS2_CROSS, SC_PS2_SQUARE,
        SC_PS2_L1, SC_PS2_R1, SC_PS2_L2, SC_PS2_R2,
    };
    for (size_t i = 0u; i < 12u; ++i) {
        out_data[6u + i] = (in->held & pressure_bits[i]) ? 0xFFu : 0x00u;
    }
}

// ---- Nintendo 3DS libctru backend ----

#ifdef __3DS__

void sc_input_poll_3ds(ScInput3dsState *out) {
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));

    u32 held = hidKeysHeld();
    u32 down = hidKeysDown();
    out->keys_held = (uint32_t)held;
    out->keys_down = (uint32_t)down;

    circlePosition cpad;
    hidCircleRead(&cpad);
    out->cpad_x = (int16_t)cpad.dx;
    out->cpad_y = (int16_t)cpad.dy;

    circlePosition cstick;
    hidCstickRead(&cstick);
    out->cstick_x = (int16_t)cstick.dx;
    out->cstick_y = (int16_t)cstick.dy;

    if (held & KEY_TOUCH) {
        touchPosition touch;
        hidTouchRead(&touch);
        out->touch_active = 1u;
        out->touch_x = (uint16_t)touch.px;
        out->touch_y = (uint16_t)touch.py;
    }
}

static void put_pixel_bottom(uint8_t *fb, GSPGPU_FramebufferFormat fmt,
                             uint16_t x, uint16_t y, uint8_t r, uint8_t g, uint8_t b) {
    if (x >= SC_BOTTOM_SCREEN_W || y >= SC_BOTTOM_SCREEN_H) {
        return;
    }
    // 3DS bottom framebuffer is rotated 90 deg CCW: column-major, bottom-to-top.
    uint32_t idx = (uint32_t)x * SC_BOTTOM_SCREEN_H + (SC_BOTTOM_SCREEN_H - 1u - (uint32_t)y);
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

static void fill_rect_bottom(uint8_t *fb, GSPGPU_FramebufferFormat fmt,
                             uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint32_t rgb) {
    uint8_t r = (uint8_t)((rgb >> 16u) & 0xFFu);
    uint8_t g = (uint8_t)((rgb >> 8u) & 0xFFu);
    uint8_t b = (uint8_t)(rgb & 0xFFu);
    for (uint16_t px = x; px < (uint16_t)(x + w) && px < SC_BOTTOM_SCREEN_W; ++px) {
        for (uint16_t py = y; py < (uint16_t)(y + h) && py < SC_BOTTOM_SCREEN_H; ++py) {
            put_pixel_bottom(fb, fmt, px, py, r, g, b);
        }
    }
}

/* Compact 5x7 bitmap font (5 columns, bit0=top..bit6=bottom) for crisp touch labels. */
static void glyph_5x7(char c, uint8_t cols[5]) {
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
        { '+', {0x08,0x08,0x3E,0x08,0x08} }, { '-', {0x08,0x08,0x08,0x08,0x08} },
        { ':', {0x00,0x36,0x36,0x00,0x00} }, { '&', {0x36,0x49,0x55,0x22,0x50} },
        { '!', {0x00,0x00,0x5F,0x00,0x00} }, { '/', {0x20,0x10,0x08,0x04,0x02} },
        { '.', {0x00,0x60,0x60,0x00,0x00} }, { '%', {0x23,0x13,0x08,0x64,0x62} },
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

static void draw_text_bottom(uint8_t *fb, GSPGPU_FramebufferFormat fmt,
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
        glyph_5x7(*p, cols);
        for (uint16_t col = 0u; col < 5u; ++col) {
            uint8_t bits = cols[col];
            for (uint16_t row = 0u; row < 7u; ++row) {
                if (bits & (1u << row)) {
                    for (uint16_t sx = 0u; sx < scale; ++sx) {
                        for (uint16_t sy = 0u; sy < scale; ++sy) {
                            put_pixel_bottom(fb, fmt,
                                             (uint16_t)(cx + col * scale + sx),
                                             (uint16_t)(y + row * scale + sy),
                                             r, g, b);
                        }
                    }
                }
            }
        }
        cx = (uint16_t)(cx + 6u * scale);
    }
}

static uint32_t mix_rgb(uint32_t a, uint32_t b, uint32_t num, uint32_t den) {
    uint32_t ar = (a >> 16u) & 0xFFu, ag = (a >> 8u) & 0xFFu, ab = a & 0xFFu;
    uint32_t br = (b >> 16u) & 0xFFu, bg = (b >> 8u) & 0xFFu, bb = b & 0xFFu;
    uint32_t r = (ar * (den - num) + br * num) / den;
    uint32_t g = (ag * (den - num) + bg * num) / den;
    uint32_t bl = (ab * (den - num) + bb * num) / den;
    return (r << 16u) | (g << 8u) | bl;
}

static void draw_centered_text(uint8_t *fb, GSPGPU_FramebufferFormat fmt,
                               uint16_t bx, uint16_t bw, uint16_t y,
                               const char *txt, uint32_t rgb, uint32_t shadow_rgb, int has_shadow) {
    if (txt == NULL) {
        return;
    }
    uint16_t len = (uint16_t)strlen(txt);
    uint16_t tw = (len > 0u) ? (uint16_t)(len * 6u - 1u) : 0u;
    uint16_t lx = (bw > tw) ? (uint16_t)(bx + (bw - tw) / 2u) : bx;
    if (has_shadow) {
        draw_text_bottom(fb, fmt, (uint16_t)(lx + 1u), (uint16_t)(y + 1u), txt, shadow_rgb, 1u);
    }
    draw_text_bottom(fb, fmt, lx, y, txt, rgb, 1u);
}

static void draw_zone_icon(uint8_t *fb, GSPGPU_FramebufferFormat fmt,
                           uint32_t zone_idx, uint16_t cx, uint16_t cy,
                           uint32_t main_rgb, uint32_t hi_rgb) {
    switch (zone_idx) {
    case SC_TOUCH_TRANSFORM: {
        /* Iconic Dragon Ball Ki aura flame (3-tongue rising flame + bright core + sparks) */
        static const char *const k_aura[21] = {
            "..........M..........",
            ".........MMM.........",
            ".........MHM.........",
            "..M.....MMHMM.....M..",
            "..MM....MHHHM....MM..",
            ".MMM...MMHHHMM...MMM.",
            ".MHM...MHHWHHM...MHM.",
            ".MHHM.MMHWWWHMM.MHHM.",
            "MMHHMMMHHWWWHHMMHHMM.",
            "MHHHHMHHWWWWWHHMHHHHM",
            "MHHWHHHHWWWWWHHHHWHHM",
            ".MHHWHHWWWWWWWHHWHHM.",
            ".MHHWWWWWWWWWWWWWHHM.",
            ".MMHHWWWWWWWWWWWHHMM.",
            "..MHHHWWWWWWWWWHHHM..",
            "..MMHHHWWWWWWWHHHMM..",
            "...MHHHHWWWWWHHHHM...",
            "...MMHHHHHHHHHHHMM...",
            "....MMHHHHHHHHHMM....",
            ".....MMMMMMMMMMM.....",
            "......MMMMMMMMM......",
        };
        uint16_t x0 = (uint16_t)(cx - 10u);
        uint16_t y0 = (uint16_t)(cy - 10u);
        uint32_t core_rgb = (main_rgb == 0x050810u) ? 0x050810u : 0xFFFFFFu;
        for (uint16_t r = 0u; r < 21u; ++r) {
            const char *row = k_aura[r];
            for (uint16_t c = 0u; c < 21u; ++c) {
                char ch = row[c];
                if (ch == '.') {
                    continue;
                }
                uint32_t col = (ch == 'W') ? core_rgb : ((ch == 'H') ? hi_rgb : main_rgb);
                put_pixel_bottom(fb, fmt, (uint16_t)(x0 + c), (uint16_t)(y0 + r),
                                 (uint8_t)((col >> 16u) & 0xFFu),
                                 (uint8_t)((col >> 8u) & 0xFFu),
                                 (uint8_t)(col & 0xFFu));
            }
        }
        break;
    }
    case SC_TOUCH_SWITCH:
        /* Opposing tag-team switch arrows (right on top, left on bottom) */
        fill_rect_bottom(fb, fmt, (uint16_t)(cx - 9u), (uint16_t)(cy - 5u), 13u, 3u, main_rgb);
        for (uint16_t k = 0u; k < 4u; ++k) {
            fill_rect_bottom(fb, fmt, (uint16_t)(cx + 4u + k), (uint16_t)(cy - 7u + k), 1u, (uint16_t)(7u - k * 2u), hi_rgb);
        }
        fill_rect_bottom(fb, fmt, (uint16_t)(cx - 4u), (uint16_t)(cy + 3u), 13u, 3u, main_rgb);
        for (uint16_t k = 0u; k < 4u; ++k) {
            fill_rect_bottom(fb, fmt, (uint16_t)(cx - 5u - k), (uint16_t)(cy + 1u + k), 1u, (uint16_t)(7u - k * 2u), hi_rgb);
        }
        break;
    case SC_TOUCH_DESCEND:
        /* Downward chevron pair */
        for (uint16_t k = 0u; k < 7u; ++k) {
            uint16_t half = (uint16_t)(6u - k);
            fill_rect_bottom(fb, fmt, (uint16_t)(cx - half), (uint16_t)(cy - 8u + k), (uint16_t)(half * 2u + 1u), 2u, hi_rgb);
            fill_rect_bottom(fb, fmt, (uint16_t)(cx - half), (uint16_t)(cy + 1u + k), (uint16_t)(half * 2u + 1u), 2u, main_rgb);
        }
        break;
    case SC_TOUCH_SEARCH:
    default:
        /* Scouter / Z-Search target reticle */
        fill_rect_bottom(fb, fmt, (uint16_t)(cx - 7u), (uint16_t)(cy - 7u), 15u, 2u, main_rgb);
        fill_rect_bottom(fb, fmt, (uint16_t)(cx - 7u), (uint16_t)(cy + 6u), 15u, 2u, main_rgb);
        fill_rect_bottom(fb, fmt, (uint16_t)(cx - 7u), (uint16_t)(cy - 7u), 2u, 15u, main_rgb);
        fill_rect_bottom(fb, fmt, (uint16_t)(cx + 6u), (uint16_t)(cy - 7u), 2u, 15u, main_rgb);
        fill_rect_bottom(fb, fmt, (uint16_t)(cx - 10u), cy, 5u, 1u, hi_rgb);
        fill_rect_bottom(fb, fmt, (uint16_t)(cx + 6u), cy, 5u, 1u, hi_rgb);
        fill_rect_bottom(fb, fmt, cx, (uint16_t)(cy - 10u), 1u, 5u, hi_rgb);
        fill_rect_bottom(fb, fmt, cx, (uint16_t)(cy + 6u), 1u, 5u, hi_rgb);
        fill_rect_bottom(fb, fmt, (uint16_t)(cx - 1u), (uint16_t)(cy - 1u), 3u, 3u, hi_rgb);
        break;
    }
}

/* Draw a BT3-style 45-degree chamfered metallic plate with vertical gradient, gloss, and bevel. */
static void draw_bt3_plate(uint8_t *fb, GSPGPU_FramebufferFormat fmt,
                           uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                           uint16_t chamfer,
                           uint32_t top_col, uint32_t bot_col,
                           uint32_t rim_hi, uint32_t rim_lo,
                           uint32_t accent_rgb, int has_top_bar, int pressed) {
    if (w < 8u || h < 8u) {
        return;
    }
    /* Drop shadow underneath unpressed cards for tactile depth */
    if (!pressed) {
        for (uint16_t row = 2u; row < (uint16_t)(h + 2u); ++row) {
            uint16_t py = (uint16_t)(y + row);
            uint16_t lx = (row < chamfer) ? (uint16_t)(chamfer - row) : 0u;
            uint16_t rx = (row + chamfer >= h + 2u) ? (uint16_t)((row + chamfer) - (h + 2u) + 1u) : 0u;
            if (lx + rx < w) {
                fill_rect_bottom(fb, fmt, (uint16_t)(x + 2u + lx), py,
                                 (uint16_t)(w - lx - rx), 1u, 0x04060Cu);
            }
        }
    }

    uint16_t gloss_h = (uint16_t)(h * 2u / 5u);
    for (uint16_t row = 0u; row < h; ++row) {
        uint16_t py = (uint16_t)(y + row);
        uint16_t lx = (row < chamfer) ? (uint16_t)(chamfer - row) : 0u;
        uint16_t rx = (row + chamfer >= h) ? (uint16_t)((row + chamfer) - h + 1u) : 0u;
        if (lx + rx + 2u >= w) {
            continue;
        }
        uint16_t x0 = (uint16_t)(x + lx);
        uint16_t rw = (uint16_t)(w - lx - rx);

        /* Outer metallic bevel border (top/left highlight, bottom/right shadow) */
        if (row == 0u) {
            fill_rect_bottom(fb, fmt, x0, py, rw, 1u, rim_hi);
            continue;
        }
        if (row == (uint16_t)(h - 1u)) {
            fill_rect_bottom(fb, fmt, x0, py, rw, 1u, rim_lo);
            continue;
        }

        uint32_t body = mix_rgb(top_col, bot_col, row, h - 1u);
        /* Anime glass gloss on upper portion of the plate */
        if (row < gloss_h) {
            uint32_t g_str = (uint32_t)(gloss_h - row);
            body = mix_rgb(body, 0xFFFFFFu, g_str, gloss_h * 4u);
        }
        if (has_top_bar && row >= 2u && row <= 6u) {
            body = mix_rgb(accent_rgb, 0xFFFFFFu, (row == 2u) ? 2u : 0u, 5u);
        }

        fill_rect_bottom(fb, fmt, x0, py, 1u, 1u, rim_hi);
        fill_rect_bottom(fb, fmt, (uint16_t)(x0 + 1u), py, (uint16_t)(rw - 2u), 1u, body);
        fill_rect_bottom(fb, fmt, (uint16_t)(x0 + rw - 1u), py, 1u, 1u, rim_lo);

        /* Inner hairline sheen right under top border */
        if (row == 1u && rw > 4u) {
            fill_rect_bottom(fb, fmt, (uint16_t)(x0 + 1u), py, (uint16_t)(rw - 2u), 1u,
                             mix_rgb(body, 0xFFFFFFu, 2u, 5u));
        }
        /* Diagonal side accent bar for tactical cards */
        if (!has_top_bar && row >= 2u && row < (uint16_t)(h - 2u) && rw > 6u) {
            fill_rect_bottom(fb, fmt, (uint16_t)(x0 + 2u), py, 3u, 1u, accent_rgb);
        }
    }
}

/* Draw a crisp Old 3DS mini button badge (dark cylinder/pill + 1px white outline + white glyph). */
static uint16_t draw_mini_3ds_btn(uint8_t *fb, GSPGPU_FramebufferFormat fmt,
                                  uint16_t x, uint16_t y, const char *label) {
    uint16_t len = (uint16_t)strlen(label);
    uint16_t bw = (uint16_t)(len * 6u + 5u);
    uint16_t bh = 11u;
    /* White outline (1px) with rounded corners */
    fill_rect_bottom(fb, fmt, (uint16_t)(x + 1u), y, (uint16_t)(bw - 2u), 1u, 0xF0F4FAu);
    fill_rect_bottom(fb, fmt, (uint16_t)(x + 1u), (uint16_t)(y + bh - 1u), (uint16_t)(bw - 2u), 1u, 0xDCE2ECu);
    fill_rect_bottom(fb, fmt, x, (uint16_t)(y + 1u), 1u, (uint16_t)(bh - 2u), 0xF0F4FAu);
    fill_rect_bottom(fb, fmt, (uint16_t)(x + bw - 1u), (uint16_t)(y + 1u), 1u, (uint16_t)(bh - 2u), 0xDCE2ECu);
    /* Dark metallic interior */
    fill_rect_bottom(fb, fmt, (uint16_t)(x + 1u), (uint16_t)(y + 1u), (uint16_t)(bw - 2u), 2u, 0x4A5060u);
    fill_rect_bottom(fb, fmt, (uint16_t)(x + 1u), (uint16_t)(y + 3u), (uint16_t)(bw - 2u), (uint16_t)(bh - 4u), 0x1E222Cu);
    draw_text_bottom(fb, fmt, (uint16_t)(x + 3u), (uint16_t)(y + 2u), label, 0xFFFFFFu, 1u);
    return (uint16_t)(x + bw);
}

static void draw_header_bar(uint8_t *fb, GSPGPU_FramebufferFormat fmt, int max_power) {
    for (uint16_t y = 0u; y < 18u; ++y) {
        uint32_t hc = mix_rgb(0x283858u, 0x0F1626u, y, 17u);
        fill_rect_bottom(fb, fmt, 0u, y, SC_BOTTOM_SCREEN_W, 1u, hc);
    }
    fill_rect_bottom(fb, fmt, 0u, 0u, SC_BOTTOM_SCREEN_W, 1u, 0x5A76A4u);
    fill_rect_bottom(fb, fmt, 0u, 17u, SC_BOTTOM_SCREEN_W, 2u, max_power ? 0xFFD040u : 0xE8961Cu);
    fill_rect_bottom(fb, fmt, 0u, 19u, SC_BOTTOM_SCREEN_W, 1u, 0x04060Cu);
    fill_rect_bottom(fb, fmt, 0u, 0u, 5u, 17u, 0xF2A018u);
    fill_rect_bottom(fb, fmt, 315u, 0u, 5u, 17u, 0x2884ECu);
    draw_text_bottom(fb, fmt, 11u, 6u, "SPARKING COMET", 0x050810u, 1u);
    draw_text_bottom(fb, fmt, 10u, 5u, "SPARKING COMET", 0xF6F9FFu, 1u);
    if (max_power == 4) {
        draw_text_bottom(fb, fmt, 211u, 6u, "TAP STORY EVENT!", 0x1A0600u, 1u);
        draw_text_bottom(fb, fmt, 210u, 5u, "TAP STORY EVENT!", 0xFFE840u, 1u);
    } else if (max_power == 3) {
        draw_text_bottom(fb, fmt, 241u, 6u, "STORY EVENT", 0x1A0C00u, 1u);
        draw_text_bottom(fb, fmt, 240u, 5u, "STORY EVENT", 0xFFB848u, 1u);
    } else if (max_power == 2) {
        draw_text_bottom(fb, fmt, 251u, 6u, "CLASH: A!", 0x1A0600u, 1u);
        draw_text_bottom(fb, fmt, 250u, 5u, "CLASH: A!", 0xFFE840u, 1u);
    } else if (max_power) {
        draw_text_bottom(fb, fmt, 241u, 6u, "MAX POWER!", 0x1A0C00u, 1u);
        draw_text_bottom(fb, fmt, 240u, 5u, "MAX POWER!", 0xFFE250u, 1u);
    } else {
        draw_text_bottom(fb, fmt, 248u, 5u, "COMBAT PAD", 0x9BB8E4u, 1u);
    }
}

static void draw_story_tap_icon(uint8_t *fb, GSPGPU_FramebufferFormat fmt,
                                uint16_t cx, uint16_t cy,
                                uint32_t main_rgb, uint32_t hi_rgb) {
    /* Dragon Ball story event "TAP / R3" concentric ripple + 4-point spark star */
    static const char *const k_tap[21] = {
        "........HHHHH........",
        ".....HHH.....HHH.....",
        "...HH...........HH...",
        "..H.......W.......H..",
        ".H........W........H.",
        ".H.......WWW.......H.",
        "H.......WWWWW.......H",
        "H......WMMMMMW......H",
        "H....WWMMMWMMMWW....H",
        "H..WWWMMWWWWMMMWWW..H",
        "H..WWWWWWWWWWWWWWW..H",
        "H..WWWMMWWWWMMMWWW..H",
        "H....WWMMMWMMMWW....H",
        "H......WMMMMMW......H",
        "H.......WWWWW.......H",
        ".H.......WWW.......H.",
        ".H........W........H.",
        "..H.......W.......H..",
        "...HH...........HH...",
        ".....HHH.....HHH.....",
        "........HHHHH........",
    };
    uint16_t x0 = (uint16_t)(cx - 10u);
    uint16_t y0 = (uint16_t)(cy - 10u);
    uint32_t core_rgb = (main_rgb == 0x050810u) ? 0x050810u : 0xFFFFFFu;
    for (uint16_t r = 0u; r < 21u; ++r) {
        const char *row = k_tap[r];
        for (uint16_t c = 0u; c < 21u; ++c) {
            char ch = row[c];
            if (ch == '.') {
                continue;
            }
            uint32_t col = (ch == 'W') ? core_rgb : ((ch == 'H') ? hi_rgb : main_rgb);
            put_pixel_bottom(fb, fmt, (uint16_t)(x0 + c), (uint16_t)(y0 + r),
                             (uint8_t)((col >> 16u) & 0xFFu),
                             (uint8_t)((col >> 8u) & 0xFFu),
                             (uint8_t)(col & 0xFFu));
        }
    }
}

static void draw_touch_card(uint8_t *fb, GSPGPU_FramebufferFormat fmt,
                            uint32_t i, const ScTouchZone *z,
                            int active, int ready, int max_power) {
    static const char *const k_sublabels[SC_TOUCH_ZONE_COUNT] = {
        "FORM / FUSE", "5V5 TAG", "DIVE / ZR", "LOCK / ZL"
    };
    int is_top = (i < 2u);
    int is_story_cue = (i == SC_TOUCH_TRANSFORM && (max_power == 3 || max_power == 4));
    int is_story_ready = (i == SC_TOUCH_TRANSFORM && max_power == 4);
    uint16_t press = active ? 1u : 0u;

    /* Clear dirty rect (card + 2px shadow margin) with fast solid backdrop match before redraw. */
    uint32_t bg_clear = is_top ? 0x0D1424u : 0x090E1Au;
    fill_rect_bottom(fb, fmt, z->x, z->y, (uint16_t)(z->w + 3u), (uint16_t)(z->h + 3u), bg_clear);

    uint32_t base = is_story_ready ? 0xFF4418u : (is_story_cue ? 0xE89018u : z->color_rgb);
    uint32_t top_col, bot_col, rim_hi, rim_lo, accent;
    if (active) {
        top_col = mix_rgb(base, 0xFFF4B0u, 3u, 5u);
        bot_col = mix_rgb(base, 0xFFFFFFu, 1u, 5u);
        rim_hi  = 0xFFFFFFu;
        rim_lo  = 0xFFF0A0u;
        accent  = 0xFFFFFFu;
    } else if (is_story_ready) {
        /* High-contrast glowing orange/gold card when Dragon History asks to tap R3 now! */
        top_col = 0xD83810u;
        bot_col = 0x681404u;
        rim_hi  = 0xFFF078u;
        rim_lo  = 0xFF8820u;
        accent  = 0xFFE848u;
    } else if (ready) {
        top_col = mix_rgb(0x1C263Cu, base, 2u, 5u);
        bot_col = mix_rgb(0x0B101Cu, base, 1u, 7u);
        rim_hi  = mix_rgb(base, 0xFFFFFFu, 3u, 5u);
        rim_lo  = mix_rgb(base, 0x080C14u, 3u, 5u);
        accent  = base;
    } else {
        top_col = mix_rgb(0x161D2Cu, base, 1u, 8u);
        bot_col = 0x0A0E18u;
        rim_hi  = 0x4A5872u;
        rim_lo  = 0x101622u;
        accent  = mix_rgb(base, 0x222A3Au, 3u, 5u);
    }

    draw_bt3_plate(fb, fmt,
                   (uint16_t)(z->x + press), (uint16_t)(z->y + press),
                   z->w, z->h, 6u,
                   top_col, bot_col, rim_hi, rim_lo,
                   accent, is_top, active);

    /* Left icon medallion + right-aligned label & sub-badge (horizontal BT3 card layout) */
    uint16_t icon_cx = (uint16_t)(z->x + 28u + press);
    uint16_t icon_cy = (uint16_t)(z->y + z->h / 2u + (is_top ? 2u : 0u) + press);
    uint32_t icon_main = active ? 0x141824u : (is_story_ready ? 0xFFE848u : (ready ? base : mix_rgb(base, 0x3A4458u, 3u, 5u)));
    uint32_t icon_hi = active ? 0xFFFFFFu : mix_rgb(icon_main, 0xFFFFFFu, 3u, 5u);
    if (is_story_cue) {
        if (!active) {
            draw_story_tap_icon(fb, fmt, (uint16_t)(icon_cx + 1u), (uint16_t)(icon_cy + 1u), 0x050810u, 0x080C16u);
        }
        draw_story_tap_icon(fb, fmt, icon_cx, icon_cy, icon_main, icon_hi);
    } else {
        if (!active) {
            draw_zone_icon(fb, fmt, i, (uint16_t)(icon_cx + 1u), (uint16_t)(icon_cy + 1u), 0x050810u, 0x080C16u);
        }
        draw_zone_icon(fb, fmt, i, icon_cx, icon_cy, icon_main, icon_hi);
    }

    const char *card_label = is_story_cue ? "STORY EVENT" : z->label;
    const char *card_sub = is_story_ready ? "TAP NOW (R3)!" : (is_story_cue ? "WAIT (R3)..." : k_sublabels[i]);

    uint16_t text_x = (uint16_t)(z->x + 50u + press);
    uint16_t text_w = (uint16_t)(z->w - 56u);
    uint16_t label_y = (uint16_t)(z->y + (is_top ? 28u : 24u) + press);
    uint32_t text_rgb = active ? 0x0B0F18u : (is_story_ready ? 0xFFF480u : (ready ? 0xFFFFFFu : 0x8E9AB0u));
    draw_centered_text(fb, fmt, text_x, text_w, label_y, card_label, text_rgb, 0x050810u, !active);

    uint16_t pill_x = (uint16_t)(text_x + 4u);
    uint16_t pill_w = (uint16_t)(text_w - 8u);
    uint16_t pill_y = (uint16_t)(label_y + 18u);
    uint32_t pill_bg = active ? 0x10141Eu : (is_story_ready ? 0x260802u : 0x080C14u);
    uint32_t pill_fg = active ? 0xFFE878u : (is_story_ready ? 0xFFFFFFu : mix_rgb(accent, 0xDCE8FFu, 1u, 2u));
    fill_rect_bottom(fb, fmt, (uint16_t)(pill_x + 1u), pill_y, (uint16_t)(pill_w - 2u), 13u, pill_bg);
    fill_rect_bottom(fb, fmt, pill_x, (uint16_t)(pill_y + 1u), pill_w, 11u, pill_bg);
    draw_centered_text(fb, fmt, pill_x, pill_w, (uint16_t)(pill_y + 3u), card_sub, pill_fg, 0u, 0);
}

static uint32_t g_prev_active_mask = 0xFFFFFFFFu;
static uint32_t g_prev_ready_mask = 0xFFFFFFFFu;
static int      g_prev_max_power = -1;

void sc_input_draw_touch_grid_bottom_ex(const ScInputConfig *cfg,
                                        uint32_t active_zones_mask,
                                        uint32_t ready_zones_mask,
                                        int max_power,
                                        int full_redraw) {
    if (cfg == NULL) {
        return;
    }
    uint8_t *fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    if (fb == NULL) {
        return;
    }
    GSPGPU_FramebufferFormat fmt = gfxGetScreenFormat(GFX_BOTTOM);

    if (full_redraw || g_prev_max_power < 0) {
        /* 1. Metallic BT3 gradient backdrop (drawn only once on battle enter, never per-tap) */
        for (uint16_t y = 0u; y < SC_BOTTOM_SCREEN_H; ++y) {
            uint32_t bg = mix_rgb(0x111A2Cu, 0x060912u, y, SC_BOTTOM_SCREEN_H - 1u);
            fill_rect_bottom(fb, fmt, 0u, y, SC_BOTTOM_SCREEN_W, 1u, bg);
        }
        draw_header_bar(fb, fmt, max_power);

        /* Section headers */
        draw_text_bottom(fb, fmt, 13u, 23u, "TEAM & FORMS", 0x05070Du, 1u);
        draw_text_bottom(fb, fmt, 12u, 22u, "TEAM & FORMS", 0xF8CC58u, 1u);
        fill_rect_bottom(fb, fmt, 90u, 25u, 218u, 1u, 0x526486u);
        fill_rect_bottom(fb, fmt, 90u, 26u, 218u, 1u, 0x090D16u);

        draw_text_bottom(fb, fmt, 13u, 120u, "FLIGHT & SEARCH", 0x05070Du, 1u);
        draw_text_bottom(fb, fmt, 12u, 119u, "FLIGHT & SEARCH", 0x94B8E4u, 1u);
        fill_rect_bottom(fb, fmt, 108u, 122u, 200u, 1u, 0x3E5274u);
        fill_rect_bottom(fb, fmt, 108u, 123u, 200u, 1u, 0x090D16u);

        /* Physical controls footer using Old 3DS mini button badges */
        for (uint16_t y = 219u; y < SC_BOTTOM_SCREEN_H; ++y) {
            uint32_t fc = mix_rgb(0x1A2438u, 0x0A0E18u, (uint32_t)(y - 219u), 20u);
            fill_rect_bottom(fb, fmt, 0u, y, SC_BOTTOM_SCREEN_W, 1u, fc);
        }
        fill_rect_bottom(fb, fmt, 0u, 219u, SC_BOTTOM_SCREEN_W, 1u, 0x465C82u);

        static const struct { const char *btn; const char *act; } k_hints[] = {
            { "Y", "ATK" },
            { "X", "KI" },
            { "B", "DSH" },
            { "A", "GRD" },
            { "L", "CHG" },
            { "R", "UP" },
        };
        uint16_t hx = 8u;
        for (uint32_t i = 0u; i < 6u; ++i) {
            hx = draw_mini_3ds_btn(fb, fmt, hx, 224u, k_hints[i].btn);
            hx = (uint16_t)(hx + 3u);
            draw_text_bottom(fb, fmt, hx, 226u, k_hints[i].act, 0xB8CCE8u, 1u);
            hx = (uint16_t)(hx + (uint16_t)strlen(k_hints[i].act) * 6u + 6u);
        }
    } else if (max_power != g_prev_max_power) {
        draw_header_bar(fb, fmt, max_power);
    }

    /* Dirty-rect card updates: only redraw cards whose active or ready bit changed! */
    uint32_t count = cfg->zone_count;
    if (count > SC_TOUCH_ZONE_COUNT) {
        count = SC_TOUCH_ZONE_COUNT;
    }
    uint32_t changed = full_redraw
        ? 0xFFFFFFFFu
        : ((active_zones_mask ^ g_prev_active_mask) | (ready_zones_mask ^ g_prev_ready_mask));
    if (max_power != g_prev_max_power && (max_power >= 3 || g_prev_max_power >= 3)) {
        changed |= (1u << SC_TOUCH_TRANSFORM);
    }
    for (uint32_t i = 0u; i < count; ++i) {
        if ((changed & (1u << i)) == 0u) {
            continue;
        }
        int active = (active_zones_mask & (1u << i)) != 0u;
        int ready = (ready_zones_mask & (1u << i)) != 0u;
        draw_touch_card(fb, fmt, i, &cfg->zones[i], active, ready, max_power);
    }

    g_prev_active_mask = active_zones_mask;
    g_prev_ready_mask = ready_zones_mask;
    g_prev_max_power = max_power;
}

void sc_input_draw_touch_grid_bottom(const ScInputConfig *cfg, uint32_t active_zones_mask) {
    sc_input_draw_touch_grid_bottom_ex(cfg, active_zones_mask, 0xFFu, 0, 1);
}

/* ---- BT3 Menu-styled Dual-Screen Bottom UI (bright DBZ sky/energy + orange/blue glossy option plates) ---- */

typedef struct ScMenuBotBtn {
    uint16_t x, y, w, h;
    uint32_t ps2_mask;
    const char *label;
    const char *badge;
    int primary; /* 1 = bright BT3 orange/gold selected plate, 0 = bright BT3 sky-blue/white plate */
} ScMenuBotBtn;

static int g_menu_visuals_high = 0;

void sc_input_set_visuals_mode_label(int high_visuals) {
    g_menu_visuals_high = high_visuals ? 1 : 0;
}

static uint32_t get_menu_bottom_buttons(ScMenuBottomScreen screen, const ScMenuBotBtn **out_btns) {
    static const ScMenuBotBtn k_title[1] = {
        { 40u, 96u, 240u, 58u, SC_PS2_START, "PRESS START / TOUCH", "START", 1 },
    };
    static ScMenuBotBtn k_duel[4] = {
        {  20u,  38u, 134u, 48u, SC_PS2_CROSS,    "CONFIRM",        "A",      1 },
        { 166u,  38u, 134u, 48u, SC_PS2_TRIANGLE, "BACK",           "B",      0 },
        {  30u,  98u, 260u, 46u, SC_PS2_SELECT,   "LOCAL WIRELESS", "SELECT", 1 },
        {  30u, 156u, 260u, 44u, 0u,              "FX: PERF (O3DS)","TAP",    0 },
    };
    k_duel[3].label = g_menu_visuals_high ? "FX: HIGH (N3DS)" : "FX: PERF (O3DS)";
    k_duel[3].primary = g_menu_visuals_high ? 1 : 0;
    static const ScMenuBotBtn k_charsel[2] = {
        {  20u, 88u, 134u, 62u, SC_PS2_CROSS,    "CONFIRM", "A", 1 },
        { 166u, 88u, 134u, 62u, SC_PS2_TRIANGLE, "BACK",    "B", 0 },
    };
    static const ScMenuBotBtn k_ub[2] = {
        {  20u, 88u, 134u, 62u, SC_PS2_CROSS,    "CONFIRM", "A", 1 },
        { 166u, 88u, 134u, 62u, SC_PS2_TRIANGLE, "BACK",    "B", 0 },
    };
    static const ScMenuBotBtn k_loading[1] = {
        { 46u, 76u, 228u, 68u, SC_PS2_CROSS, "TAP FAST!", "A / TOUCH", 1 },
    };
    static const ScMenuBotBtn k_pause[3] = {
        {  20u,  66u, 134u, 56u, SC_PS2_CROSS,    "CONFIRM", "A", 1 },
        { 166u,  66u, 134u, 56u, SC_PS2_TRIANGLE, "BACK",    "B", 0 },
        {  60u, 134u, 200u, 50u, SC_PS2_START,    "RESUME BATTLE", "START", 1 },
    };
    static const ScMenuBotBtn k_main[2] = {
        {  20u, 88u, 134u, 62u, SC_PS2_CROSS,    "CONFIRM", "A", 1 },
        { 166u, 88u, 134u, 62u, SC_PS2_TRIANGLE, "BACK",    "B", 0 },
    };
    static const ScMenuBotBtn k_demo[1] = {
        { 36u, 86u, 248u, 64u, SC_PS2_START, "RETURN TO TITLE", "ANY BUTTON", 1 },
    };
    static const ScMenuBotBtn k_chrview[1] = {
        { 56u, 86u, 208u, 64u, SC_PS2_TRIANGLE, "BACK TO LIST", "B", 0 },
    };

    switch (screen) {
    case SC_MENU_BOT_TITLE:   *out_btns = k_title;   return 1u;
    case SC_MENU_BOT_MAIN:     *out_btns = k_main;    return 2u;
    case SC_MENU_BOT_HISTORY:  *out_btns = k_main;    return 2u;
    case SC_MENU_BOT_TRAINING: *out_btns = k_main;    return 2u;
    case SC_MENU_BOT_OPTIONS:  *out_btns = k_main;    return 2u;
    case SC_MENU_BOT_CHARREF:  *out_btns = k_main;    return 2u;
    case SC_MENU_BOT_CHRVIEW:  *out_btns = k_chrview; return 1u;
    case SC_MENU_BOT_EVO:      *out_btns = k_main;    return 2u;
    case SC_MENU_BOT_DC:       *out_btns = k_main;    return 2u;
    case SC_MENU_BOT_SHENRON:  *out_btns = k_main;    return 2u;
    case SC_MENU_BOT_DUEL:     *out_btns = k_duel;    return 4u;
    case SC_MENU_BOT_CHARSEL: *out_btns = k_charsel; return 2u;
    case SC_MENU_BOT_TOUR:    *out_btns = k_charsel; return 2u;
    case SC_MENU_BOT_UB:      *out_btns = k_ub;      return 2u;
    case SC_MENU_BOT_LOADING: *out_btns = k_loading; return 1u;
    case SC_MENU_BOT_PAUSE:   *out_btns = k_pause;   return 3u;
    case SC_MENU_BOT_DEMO:    *out_btns = k_demo;    return 1u;
    default:                  *out_btns = NULL;      return 0u;
    }
}

uint32_t sc_input_menu_touch_ps2_mask(ScMenuBottomScreen screen,
                                      int touch_active, uint16_t tx, uint16_t ty,
                                      uint32_t *out_btn_mask) {
    if (out_btn_mask != NULL) {
        *out_btn_mask = 0u;
    }
    if (!touch_active || screen == SC_MENU_BOT_NONE) {
        return 0u;
    }
    /* On Title, Port Splash, and Demo, tapping anywhere activates the main prompt/skip. */
    if (screen == SC_MENU_BOT_TITLE || screen == SC_MENU_BOT_PORT_INFO || screen == SC_MENU_BOT_DEMO) {
        if (out_btn_mask != NULL) *out_btn_mask = 1u;
        return SC_PS2_START;
    }
    if (screen == SC_MENU_BOT_LOADING) {
        if (out_btn_mask != NULL) *out_btn_mask = 1u;
        return SC_PS2_CROSS;
    }
    const ScMenuBotBtn *btns = NULL;
    uint32_t count = get_menu_bottom_buttons(screen, &btns);
    for (uint32_t i = 0u; i < count; ++i) {
        if (tx >= btns[i].x && tx < (uint16_t)(btns[i].x + btns[i].w) &&
            ty >= btns[i].y && ty < (uint16_t)(btns[i].y + btns[i].h)) {
            if (out_btn_mask != NULL) {
                *out_btn_mask = (1u << i);
            }
            return btns[i].ps2_mask;
        }
    }
    /* On Title Screen, tapping outside explicit temporary mode buttons still activates START. */
    if (screen == SC_MENU_BOT_TITLE) {
        if (out_btn_mask != NULL) *out_btn_mask = 1u;
        return SC_PS2_START;
    }
    return 0u;
}

/* Draw a BT3 menu-style glossy pill plate (orange/gold for primary, sky-blue/white for secondary). */
static void draw_bt3_menu_pill(uint8_t *fb, GSPGPU_FramebufferFormat fmt,
                               const ScMenuBotBtn *b, int pressed) {
    uint16_t x = (uint16_t)(b->x + (pressed ? 1u : 0u));
    uint16_t y = (uint16_t)(b->y + (pressed ? 1u : 0u));
    uint16_t w = b->w;
    uint16_t h = b->h;
    uint16_t r = 8u;

    /* Warm drop shadow (navy) */
    if (!pressed) {
        for (uint16_t row = 2u; row < (uint16_t)(h + 2u); ++row) {
            uint16_t inset = (row < r) ? (uint16_t)(r - row) :
                             (row + r >= h + 2u ? (uint16_t)((row + r) - (h + 2u) + 1u) : 0u);
            if (inset * 2u < w) {
                fill_rect_bottom(fb, fmt, (uint16_t)(b->x + 2u + inset), (uint16_t)(b->y + row),
                                 (uint16_t)(w - inset * 2u), 1u, 0x0A1C44u);
            }
        }
    }

    uint32_t border_out = pressed ? 0xFFFFFFu : 0x0E2458u;
    uint32_t border_in  = b->primary ? (pressed ? 0xFFF4A8u : 0xFFE878u) : 0xD8EEFFu;
    uint32_t top_c = b->primary
        ? (pressed ? 0xFFF090u : 0xFFB828u)
        : (pressed ? 0xD8F2FFu : 0x52B0F8u);
    uint32_t bot_c = b->primary
        ? (pressed ? 0xFF9810u : 0xE65E08u)
        : (pressed ? 0x6EC8FFu : 0x1E62C4u);

    uint16_t gloss_h = (uint16_t)(h * 2u / 5u);
    for (uint16_t row = 0u; row < h; ++row) {
        uint16_t py = (uint16_t)(y + row);
        uint16_t inset = (row < r) ? (uint16_t)(r - row) :
                         (row + r >= h ? (uint16_t)((row + r) - h + 1u) : 0u);
        if (inset * 2u + 4u >= w) {
            continue;
        }
        uint16_t x0 = (uint16_t)(x + inset);
        uint16_t rw = (uint16_t)(w - inset * 2u);

        if (row <= 1u || row >= (uint16_t)(h - 2u)) {
            fill_rect_bottom(fb, fmt, x0, py, rw, 1u, border_out);
            continue;
        }
        if (row == 2u || row == (uint16_t)(h - 3u)) {
            fill_rect_bottom(fb, fmt, x0, py, 2u, 1u, border_out);
            fill_rect_bottom(fb, fmt, (uint16_t)(x0 + 2u), py, (uint16_t)(rw - 4u), 1u, border_in);
            fill_rect_bottom(fb, fmt, (uint16_t)(x0 + rw - 2u), py, 2u, 1u, border_out);
            continue;
        }

        uint32_t body = mix_rgb(top_c, bot_c, row, h - 1u);
        if (row < gloss_h) {
            body = mix_rgb(body, 0xFFFFFFu, (uint32_t)(gloss_h - row), gloss_h * 2u);
        }
        fill_rect_bottom(fb, fmt, x0, py, 2u, 1u, border_out);
        fill_rect_bottom(fb, fmt, (uint16_t)(x0 + 2u), py, 1u, 1u, border_in);
        fill_rect_bottom(fb, fmt, (uint16_t)(x0 + 3u), py, (uint16_t)(rw - 6u), 1u, body);
        fill_rect_bottom(fb, fmt, (uint16_t)(x0 + rw - 3u), py, 1u, 1u, border_in);
        fill_rect_bottom(fb, fmt, (uint16_t)(x0 + rw - 2u), py, 2u, 1u, border_out);
    }

    uint16_t label_y = (uint16_t)(y + h / 2u - 9u);
    uint32_t text_c = (pressed && b->primary) ? 0x1A1000u : 0xFFFFFFu;
    draw_centered_text(fb, fmt, x, w, label_y, b->label, text_c, 0x102048u, !pressed);

    /* Crisp white-bordered 3DS badge below label */
    if (b->badge != NULL) {
        uint16_t blen = (uint16_t)strlen(b->badge);
        uint16_t bw = (uint16_t)(blen * 6u + 5u);
        uint16_t bx = (uint16_t)(x + (w > bw ? (w - bw) / 2u : 0u));
        (void)draw_mini_3ds_btn(fb, fmt, bx, (uint16_t)(label_y + 13u), b->badge);
    }
}

static ScMenuBottomScreen g_prev_menu_screen = SC_MENU_BOT_NONE;
static uint32_t           g_prev_menu_btns = 0xFFFFFFFFu;
static uint8_t           *g_menu_bot_cache = NULL;
static size_t             g_menu_bot_cache_sz = 0u;
static uint32_t           g_prev_fade_key = 0u;
static int                g_boot_load_bg_ready = 0;

static void present_menu_bottom_with_fade(uint8_t fr, uint8_t fg, uint8_t fb_col, uint8_t fa) {
    if (g_prev_menu_screen == SC_MENU_BOT_NONE || g_menu_bot_cache == NULL) {
        return;
    }
    uint8_t *dst = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    if (dst == NULL) {
        return;
    }
    GSPGPU_FramebufferFormat fmt = gfxGetScreenFormat(GFX_BOTTOM);
    size_t pixels = (size_t)SC_BOTTOM_SCREEN_W * (size_t)SC_BOTTOM_SCREEN_H;

    if (fa == 0u) {
        memcpy(dst, g_menu_bot_cache, g_menu_bot_cache_sz);
    } else if (fmt == GSP_RGB565_OES) {
        const uint16_t *src16 = (const uint16_t *)g_menu_bot_cache;
        uint16_t *dst16 = (uint16_t *)dst;
        uint32_t inv = 255u - (uint32_t)fa;
        uint32_t fr_a = (uint32_t)fr * (uint32_t)fa;
        uint32_t fg_a = (uint32_t)fg * (uint32_t)fa;
        uint32_t fb_a = (uint32_t)fb_col * (uint32_t)fa;
        for (size_t i = 0u; i < pixels; ++i) {
            uint16_t p = src16[i];
            uint32_t r = (((uint32_t)(p >> 11u) << 3u) * inv + fr_a) >> 8u;
            uint32_t g = (((uint32_t)((p >> 5u) & 0x3Fu) << 2u) * inv + fg_a) >> 8u;
            uint32_t b = (((uint32_t)(p & 0x1Fu) << 3u) * inv + fb_a) >> 8u;
            dst16[i] = (uint16_t)(((r >> 3u) << 11u) | ((g >> 2u) << 5u) | (b >> 3u));
        }
    } else {
        const uint8_t *src = g_menu_bot_cache;
        uint32_t inv = 255u - (uint32_t)fa;
        uint32_t fr_a = (uint32_t)fr * (uint32_t)fa;
        uint32_t fg_a = (uint32_t)fg * (uint32_t)fa;
        uint32_t fb_a = (uint32_t)fb_col * (uint32_t)fa;
        for (size_t i = 0u; i < pixels * 3u; i += 3u) {
            dst[i + 0u] = (uint8_t)(((uint32_t)src[i + 0u] * inv + fb_a) >> 8u);
            dst[i + 1u] = (uint8_t)(((uint32_t)src[i + 1u] * inv + fg_a) >> 8u);
            dst[i + 2u] = (uint8_t)(((uint32_t)src[i + 2u] * inv + fr_a) >> 8u);
        }
    }
    gfxFlushBuffers();
}

void sc_input_apply_menu_bottom_fade(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (g_prev_menu_screen == SC_MENU_BOT_NONE || g_menu_bot_cache == NULL) {
        return;
    }
    /* Never fade the Sparking Comet port splash across boot logos, copyright, or opening intro. */
    if (g_prev_menu_screen == SC_MENU_BOT_PORT_INFO) {
        if (g_prev_fade_key != 0u) {
            g_prev_fade_key = 0u;
            present_menu_bottom_with_fade(0u, 0u, 0u, 0u);
        }
        return;
    }
    uint32_t key = ((uint32_t)r << 24u) | ((uint32_t)g << 16u) | ((uint32_t)b << 8u) | (uint32_t)a;
    if (key == g_prev_fade_key) {
        return;
    }
    g_prev_fade_key = key;
    present_menu_bottom_with_fade(r, g, b, a);
}

#include "sc_logo_orb.h"

/* Draw the 56x56 Sparking Comet 3-Star Blue Orb emblem with alpha blending over the splash gradient. */
static void draw_sparking_comet_logo(uint8_t *fb, GSPGPU_FramebufferFormat fmt, uint16_t cx, uint16_t cy) {
    int x0 = (int)cx - (int)(SC_LOGO_ORB_W / 2u);
    int y0 = (int)cy - (int)(SC_LOGO_ORB_H / 2u);
    for (uint16_t sy = 0u; sy < SC_LOGO_ORB_H; ++sy) {
        int dy = y0 + (int)sy;
        if (dy < 0 || dy >= (int)SC_BOTTOM_SCREEN_H) {
            continue;
        }
        uint32_t bg = mix_rgb(0x0B1630u, 0x050914u, (uint32_t)dy, SC_BOTTOM_SCREEN_H - 1u);
        uint32_t br = (bg >> 16u) & 0xFFu;
        uint32_t bg_g = (bg >> 8u) & 0xFFu;
        uint32_t bb = bg & 0xFFu;
        for (uint16_t sx = 0u; sx < SC_LOGO_ORB_W; ++sx) {
            int dx = x0 + (int)sx;
            if (dx < 0 || dx >= (int)SC_BOTTOM_SCREEN_W) {
                continue;
            }
            uint16_t p = k_sc_logo_orb_rgba4444[sy * SC_LOGO_ORB_W + sx];
            uint32_t a4 = (uint32_t)(p & 0x0Fu);
            if (a4 == 0u) {
                continue;
            }
            uint32_t r = ((uint32_t)((p >> 12u) & 0x0Fu) * 255u) / 15u;
            uint32_t g = ((uint32_t)((p >> 8u) & 0x0Fu) * 255u) / 15u;
            uint32_t b = ((uint32_t)((p >> 4u) & 0x0Fu) * 255u) / 15u;
            if (a4 < 15u) {
                uint32_t inv = 15u - a4;
                r = (r * a4 + br * inv) / 15u;
                g = (g * a4 + bg_g * inv) / 15u;
                b = (b * a4 + bb * inv) / 15u;
            }
            put_pixel_bottom(fb, fmt, (uint16_t)dx, (uint16_t)dy, (uint8_t)r, (uint8_t)g, (uint8_t)b);
        }
    }
}

static void draw_centered_text_scaled(uint8_t *fb, GSPGPU_FramebufferFormat fmt,
                                      uint16_t bx, uint16_t bw, uint16_t y,
                                      const char *txt, uint32_t rgb, uint32_t shadow_rgb, uint16_t scale) {
    if (txt == NULL) {
        return;
    }
    uint16_t len = (uint16_t)strlen(txt);
    uint16_t tw = (len > 0u) ? (uint16_t)((len * 6u - 1u) * scale) : 0u;
    uint16_t lx = (bw > tw) ? (uint16_t)(bx + (bw - tw) / 2u) : bx;
    draw_text_bottom(fb, fmt, (uint16_t)(lx + 2u), (uint16_t)(y + 2u), txt, shadow_rgb, scale);
    draw_text_bottom(fb, fmt, lx, y, txt, rgb, scale);
}

void sc_input_draw_menu_bottom(ScMenuBottomScreen screen, uint32_t pressed_btn_mask, int force_redraw) {
    if (screen == SC_MENU_BOT_NONE) {
        g_prev_menu_screen = SC_MENU_BOT_NONE;
        g_prev_menu_btns = 0xFFFFFFFFu;
        g_prev_fade_key = 0u;
        return;
    }
    if (!force_redraw && screen == g_prev_menu_screen && pressed_btn_mask == g_prev_menu_btns) {
        return;
    }
    GSPGPU_FramebufferFormat fmt = gfxGetScreenFormat(GFX_BOTTOM);
    size_t bpp = (fmt == GSP_RGB565_OES) ? 2u : 3u;
    size_t need_sz = (size_t)SC_BOTTOM_SCREEN_W * (size_t)SC_BOTTOM_SCREEN_H * bpp;
    if (g_menu_bot_cache == NULL || g_menu_bot_cache_sz != need_sz) {
        free(g_menu_bot_cache);
        g_menu_bot_cache = (uint8_t *)malloc(need_sz);
        g_menu_bot_cache_sz = (g_menu_bot_cache != NULL) ? need_sz : 0u;
    }
    uint8_t *fb = (g_menu_bot_cache != NULL) ? g_menu_bot_cache : gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    if (fb == NULL) {
        return;
    }

    int full = force_redraw || (screen != g_prev_menu_screen);
    if (full) {
        if (screen == SC_MENU_BOT_PORT_INFO) {
            /* Clean dark-navy & gold port credits splash (shown alongside top-screen copyright) */
            for (uint16_t y = 0u; y < SC_BOTTOM_SCREEN_H; ++y) {
                uint32_t bg = mix_rgb(0x0B1630u, 0x050914u, y, SC_BOTTOM_SCREEN_H - 1u);
                fill_rect_bottom(fb, fmt, 0u, y, SC_BOTTOM_SCREEN_W, 1u, bg);
            }
            fill_rect_bottom(fb, fmt, 0u, 0u, 320u, 3u, 0x32B4FFu);
            fill_rect_bottom(fb, fmt, 0u, 237u, 320u, 3u, 0xF2A018u);

            draw_sparking_comet_logo(fb, fmt, 160u, 52u);
            draw_centered_text_scaled(fb, fmt, 0u, 320u, 88u, "SPARKING COMET", 0xFFE058u, 0x1A0C00u, 2u);
            draw_centered_text(fb, fmt, 0u, 320u, 110u, "NATIVE OLD 3DS / 2DS PORT", 0x8CD4FFu, 0x050C20u, 1);

            /* Subtle divider */
            fill_rect_bottom(fb, fmt, 56u, 126u, 208u, 1u, 0x2A4878u);

#ifndef SC_APP_VERSION
#define SC_APP_VERSION "0.3.0-DEV"
#endif
            draw_centered_text(fb, fmt, 0u, 320u, 134u, "VERSION  V" SC_APP_VERSION, 0xFFFFFFu, 0x050C20u, 1);
            draw_centered_text(fb, fmt, 0u, 320u, 150u, "AUTHORS: JALUDEX & KIWIEZZZ", 0xFFD470u, 0x050C20u, 1);
            draw_centered_text(fb, fmt, 0u, 320u, 168u, "BASED ON BT3-DECOMPILED", 0x9CB4D8u, 0x050C20u, 1);
            draw_centered_text(fb, fmt, 0u, 320u, 180u, "& TENKAICHI3DECOMP", 0x9CB4D8u, 0x050C20u, 1);
            draw_centered_text(fb, fmt, 0u, 320u, 214u, "NON-COMMERCIAL HOMEBREW PORT", 0x627A9Eu, 0x040812u, 1);
        } else if (screen == SC_MENU_BOT_TITLE) {
            /* Bright Dragon Ball Z sky gradient (matching Title Screen clouds above) */
            for (uint16_t y = 0u; y < SC_BOTTOM_SCREEN_H; ++y) {
                uint32_t bg = (y < 155u)
                    ? mix_rgb(0x1664D4u, 0x62C4FCu, y, 154u)
                    : mix_rgb(0x62C4FCu, 0xF8D278u, (uint32_t)(y - 155u), 84u);
                fill_rect_bottom(fb, fmt, 0u, y, SC_BOTTOM_SCREEN_W, 1u, bg);
            }
            /* Soft anime cloud wisps along lower horizon */
            fill_rect_bottom(fb, fmt, 0u, 178u, 320u, 10u, 0xE8F6FFu);
            fill_rect_bottom(fb, fmt, 20u, 172u, 110u, 8u, 0xF4FAFFu);
            fill_rect_bottom(fb, fmt, 170u, 170u, 130u, 9u, 0xF4FAFFu);
            fill_rect_bottom(fb, fmt, 0u, 214u, 320u, 26u, 0x0E2454u);
            fill_rect_bottom(fb, fmt, 0u, 214u, 320u, 2u, 0xFFD040u);
            draw_centered_text(fb, fmt, 0u, 320u, 223u, "SPARKING COMET   NINTENDO 3DS", 0xFFF4D0u, 0x061028u, 1);
            draw_centered_text(fb, fmt, 0u, 320u, 42u, "DRAGON BALL Z", 0xFFF6D4u, 0x102860u, 1);
            draw_centered_text(fb, fmt, 0u, 320u, 56u, "BUDOKAI TENKAICHI 3", 0xFFE058u, 0x102860u, 1);
        } else {
            /* Bright BT3 menu energy gradient (blue/cyan/gold, matching DuelMenu & CharSel) */
            for (uint16_t y = 0u; y < SC_BOTTOM_SCREEN_H; ++y) {
                uint32_t bg = mix_rgb(0x165AC0u, 0x0A245Cu, y, SC_BOTTOM_SCREEN_H - 1u);
                fill_rect_bottom(fb, fmt, 0u, y, SC_BOTTOM_SCREEN_W, 1u, bg);
            }
            /* Bright diagonal light bands like BT3 menu backdrops */
            for (uint16_t y = 26u; y < 210u; y = (uint16_t)(y + 18u)) {
                fill_rect_bottom(fb, fmt, 0u, y, SC_BOTTOM_SCREEN_W, 4u, 0x1C68D4u);
            }

            /* Bright orange/gold BT3 ribbon header */
            for (uint16_t y = 0u; y < 24u; ++y) {
                uint32_t hc = mix_rgb(0xFFB424u, 0xDC5E08u, y, 23u);
                fill_rect_bottom(fb, fmt, 0u, y, SC_BOTTOM_SCREEN_W, 1u, hc);
            }
            fill_rect_bottom(fb, fmt, 0u, 24u, SC_BOTTOM_SCREEN_W, 2u, 0x0A1C44u);
            fill_rect_bottom(fb, fmt, 0u, 0u, SC_BOTTOM_SCREEN_W, 1u, 0xFFF0A0u);

            const char *title = "DUEL MENU";
            if (screen == SC_MENU_BOT_MAIN)          title = "MAIN MENU";
            else if (screen == SC_MENU_BOT_HISTORY)  title = "DRAGON HISTORY";
            else if (screen == SC_MENU_BOT_TRAINING) title = "ULTIMATE TRAINING";
            else if (screen == SC_MENU_BOT_OPTIONS)  title = "OPTIONS";
            else if (screen == SC_MENU_BOT_CHARREF)  title = "CHARACTER REFERENCE";
            else if (screen == SC_MENU_BOT_CHRVIEW)  title = "3D MODEL VIEWER";
            else if (screen == SC_MENU_BOT_EVO)      title = "EVOLUTION Z";
            else if (screen == SC_MENU_BOT_DC)       title = "DATA CENTER";
            else if (screen == SC_MENU_BOT_SHENRON)  title = "SHENRON";
            else if (screen == SC_MENU_BOT_CHARSEL)  title = "FIGHTER & STAGE SELECT";
            else if (screen == SC_MENU_BOT_TOUR)    title = "WORLD TOURNAMENT";
            else if (screen == SC_MENU_BOT_UB)      title = "ULTIMATE BATTLE";
            else if (screen == SC_MENU_BOT_LOADING) title = "NOW LOADING...";
            else if (screen == SC_MENU_BOT_PAUSE)   title = "BATTLE MENU";
            else if (screen == SC_MENU_BOT_DEMO)    title = "ATTRACT DEMO";
            draw_centered_text(fb, fmt, 0u, 320u, 9u, title, 0xFFFFFFu, 0x4A1C00u, 1);

            /* Clean bottom guidance ribbon */
            fill_rect_bottom(fb, fmt, 0u, 214u, SC_BOTTOM_SCREEN_W, 26u, 0x0A1E4Cu);
            fill_rect_bottom(fb, fmt, 0u, 214u, SC_BOTTOM_SCREEN_W, 2u, 0x62B8FCu);
            const char *hint = "D-PAD / C-PAD: MOVE   A: OK   B: BACK";
            if (screen == SC_MENU_BOT_MAIN) {
                hint = "D-PAD / C-PAD: SELECT   A: ENTER   B: TITLE";
            } else if (screen == SC_MENU_BOT_HISTORY || screen == SC_MENU_BOT_TRAINING ||
                       screen == SC_MENU_BOT_OPTIONS || screen == SC_MENU_BOT_CHARREF ||
                       screen == SC_MENU_BOT_DC || screen == SC_MENU_BOT_SHENRON) {
                hint = "D-PAD / C-PAD: SELECT   A: OK   B: BACK";
            } else if (screen == SC_MENU_BOT_EVO) {
                hint = "D-PAD: SELECT  L/R: PAGE  A: OK  B: BACK";
            } else if (screen == SC_MENU_BOT_CHRVIEW) {
                hint = "C-PAD / D-PAD: ROTATE   B: BACK";
            } else if (screen == SC_MENU_BOT_LOADING) {
                hint = "Y:ATK  X:KI  B:DSH  A:GRD  L:CHG  R:UP";
            } else if (screen == SC_MENU_BOT_PAUSE) {
                hint = "D-PAD: MOVE   A: OK   B: BACK   START: RESUME";
            } else if (screen == SC_MENU_BOT_DEMO) {
                hint = "PRESS START OR ANY BUTTON TO RETURN TO TITLE";
            }
            draw_centered_text(fb, fmt, 0u, 320u, 224u, hint, 0xDCEEFFu, 0x050C20u, 1);
        }
    }

    const ScMenuBotBtn *btns = NULL;
    uint32_t count = get_menu_bottom_buttons(screen, &btns);
    uint32_t changed = full ? 0xFFFFFFFFu : (pressed_btn_mask ^ g_prev_menu_btns);
    for (uint32_t i = 0u; i < count; ++i) {
        if ((changed & (1u << i)) == 0u) {
            continue;
        }
        /* Clear dirty rect behind button before redraw */
        if (!full) {
            uint32_t clear_c = (screen == SC_MENU_BOT_TITLE) ? 0x46A2ECu : 0x114498u;
            fill_rect_bottom(fb, fmt, btns[i].x, btns[i].y,
                             (uint16_t)(btns[i].w + 3u), (uint16_t)(btns[i].h + 3u), clear_c);
        }
        draw_bt3_menu_pill(fb, fmt, &btns[i], (pressed_btn_mask & (1u << i)) != 0u);
    }

    g_prev_menu_screen = screen;
    g_prev_menu_btns = pressed_btn_mask;
    g_boot_load_bg_ready = 0;
    if (screen == SC_MENU_BOT_PORT_INFO) {
        g_prev_fade_key = 0u;
    }
    if (g_menu_bot_cache != NULL) {
        if (screen == SC_MENU_BOT_PORT_INFO) {
            present_menu_bottom_with_fade(0u, 0u, 0u, 0u);
        } else {
            present_menu_bottom_with_fade((uint8_t)((g_prev_fade_key >> 24u) & 0xFFu),
                                          (uint8_t)((g_prev_fade_key >> 16u) & 0xFFu),
                                          (uint8_t)((g_prev_fade_key >> 8u) & 0xFFu),
                                          (uint8_t)(g_prev_fade_key & 0xFFu));
        }
    } else {
        gfxFlushBuffers();
    }
}

void sc_input_draw_boot_loading(uint32_t percent, const char *stage_label) {
    if (percent > 100u) {
        percent = 100u;
    }
    uint8_t *fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    if (fb == NULL) {
        return;
    }
    GSPGPU_FramebufferFormat fmt = gfxGetScreenFormat(GFX_BOTTOM);
    g_prev_menu_screen = SC_MENU_BOT_NONE;
    g_prev_menu_btns = 0xFFFFFFFFu;
    g_prev_fade_key = 0u;

    if (!g_boot_load_bg_ready) {
        /* Same dark-navy & gold palette as SC_MENU_BOT_PORT_INFO for a seamless boot transition. */
        for (uint16_t y = 0u; y < SC_BOTTOM_SCREEN_H; ++y) {
            uint32_t bg = mix_rgb(0x0B1630u, 0x050914u, y, SC_BOTTOM_SCREEN_H - 1u);
            fill_rect_bottom(fb, fmt, 0u, y, SC_BOTTOM_SCREEN_W, 1u, bg);
        }
        fill_rect_bottom(fb, fmt, 0u, 0u, 320u, 3u, 0x32B4FFu);
        fill_rect_bottom(fb, fmt, 0u, 237u, 320u, 3u, 0xF2A018u);

        draw_sparking_comet_logo(fb, fmt, 160u, 50u);
        draw_centered_text_scaled(fb, fmt, 0u, 320u, 86u, "SPARKING COMET", 0xFFE058u, 0x1A0C00u, 2u);
        draw_centered_text(fb, fmt, 0u, 320u, 108u, "DRAGON BALL Z - TENKAICHI 3", 0x8CD4FFu, 0x050C20u, 1);
        fill_rect_bottom(fb, fmt, 56u, 124u, 208u, 1u, 0x2A4878u);
        draw_centered_text(fb, fmt, 0u, 320u, 214u, "LOADING ASSETS - PLEASE WAIT", 0x627A9Eu, 0x040812u, 1);
        g_boot_load_bg_ready = 1;
    } else {
        /* Fast dirty-rect repaint of only the progress bar & status text band (y = 134..198). */
        for (uint16_t y = 134u; y < 198u; ++y) {
            uint32_t bg = mix_rgb(0x0B1630u, 0x050914u, y, SC_BOTTOM_SCREEN_H - 1u);
            fill_rect_bottom(fb, fmt, 20u, y, 280u, 1u, bg);
        }
    }

    /* Stylized BT3 gold/orange progress bar */
    const uint16_t bar_x = 36u;
    const uint16_t bar_y = 144u;
    const uint16_t bar_w = 248u;
    const uint16_t bar_h = 18u;
    fill_rect_bottom(fb, fmt, bar_x, bar_y, bar_w, bar_h, 0x040A18u);
    fill_rect_bottom(fb, fmt, (uint16_t)(bar_x + 1u), (uint16_t)(bar_y + 1u),
                     (uint16_t)(bar_w - 2u), (uint16_t)(bar_h - 2u), 0x3E7CC8u);
    fill_rect_bottom(fb, fmt, (uint16_t)(bar_x + 2u), (uint16_t)(bar_y + 2u),
                     (uint16_t)(bar_w - 4u), (uint16_t)(bar_h - 4u), 0x0A1836u);

    uint16_t inner_w = (uint16_t)(bar_w - 6u);
    uint16_t inner_h = (uint16_t)(bar_h - 6u);
    uint16_t fill_w = (uint16_t)((inner_w * percent) / 100u);
    if (fill_w > 0u) {
        for (uint16_t row = 0u; row < inner_h; ++row) {
            uint32_t col = mix_rgb(0xFFE460u, 0xE65E08u, row, inner_h > 1u ? (uint32_t)(inner_h - 1u) : 1u);
            if (row < 3u) {
                col = mix_rgb(col, 0xFFFFFFu, (uint32_t)(3u - row), 6u);
            }
            fill_rect_bottom(fb, fmt, (uint16_t)(bar_x + 3u), (uint16_t)(bar_y + 3u + row), fill_w, 1u, col);
        }
    }

    char pct_buf[16];
    snprintf(pct_buf, sizeof(pct_buf), "%lu%%", (unsigned long)percent);
    draw_centered_text(fb, fmt, bar_x, bar_w, (uint16_t)(bar_y + 5u), pct_buf, 0xFFFFFFu, 0x081020u, 1);

    if (stage_label != NULL && stage_label[0] != '\0') {
        draw_centered_text(fb, fmt, 16u, 288u, 174u, stage_label, 0xD8EEFFu, 0x050C20u, 1);
    }

    gfxFlushBuffers();
}

void sc_input_draw_uds_lobby(const ScUdsLobbyView *view) {
    if (view == NULL) {
        return;
    }
    uint16_t fb_w = 0u, fb_h = 0u;
    uint8_t *fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, &fb_w, &fb_h);
    if (fb == NULL) {
        return;
    }
    GSPGPU_FramebufferFormat fmt = gfxGetScreenFormat(GFX_BOTTOM);
    g_prev_menu_screen = SC_MENU_BOT_NONE;

    /* BT3 blue energy backdrop */
    for (uint16_t y = 0u; y < SC_BOTTOM_SCREEN_H; ++y) {
        uint32_t bg = mix_rgb(0x165AC0u, 0x091F52u, y, SC_BOTTOM_SCREEN_H - 1u);
        fill_rect_bottom(fb, fmt, 0u, y, SC_BOTTOM_SCREEN_W, 1u, bg);
    }
    for (uint16_t y = 26u; y < 214u; y = (uint16_t)(y + 18u)) {
        fill_rect_bottom(fb, fmt, 0u, y, SC_BOTTOM_SCREEN_W, 4u, 0x1C68D4u);
    }
    /* BT3 orange/gold header ribbon */
    for (uint16_t y = 0u; y < 24u; ++y) {
        uint32_t hc = mix_rgb(0xFFB424u, 0xDC5E08u, y, 23u);
        fill_rect_bottom(fb, fmt, 0u, y, SC_BOTTOM_SCREEN_W, 1u, hc);
    }
    fill_rect_bottom(fb, fmt, 0u, 24u, SC_BOTTOM_SCREEN_W, 2u, 0x0A1C44u);
    draw_centered_text(fb, fmt, 0u, 320u, 8u, "LOCAL WIRELESS (NWM:UDS 2P)", 0xFFFFFFu, 0x4A1C00u, 1);

    /* Sub-banner explaining authentic BT3 CharSel flow */
    fill_rect_bottom(fb, fmt, 12u, 32u, 296u, 32u, 0x0C2458u);
    fill_rect_bottom(fb, fmt, 12u, 32u, 296u, 1u, 0x7AC8FFu);
    fill_rect_bottom(fb, fmt, 12u, 63u, 296u, 1u, 0x7AC8FFu);
    draw_centered_text(fb, fmt, 12u, 296u, 38u,
                       view->mode == 3 ? "SYNCING AUTHENTIC CHARSEL PICKS" : "CONNECT 3DS THEN PICK IN CHARSEL",
                       0xFFE870u, 0x051028u, 1);
    draw_centered_text(fb, fmt, 12u, 296u, 51u,
                       "HOST: P1 + STAGE   CLIENT: P2",
                       0xC8E8FFu, 0x051028u, 1);

    char line_buf[64];
    if (view->mode == 0) {
        /* Role selection: Host vs Find Nearby */
        ScMenuBotBtn b_host = { 24u,  78u, 272u, 44u, 0u, "HOST ROOM (P1)",  "A / TOUCH", view->cursor == 0 ? 1 : 0 };
        ScMenuBotBtn b_join = { 24u, 130u, 272u, 44u, 0u, "FIND NEARBY 3DS", "A / TOUCH", view->cursor == 1 ? 1 : 0 };
        draw_bt3_menu_pill(fb, fmt, &b_host, 0);
        draw_bt3_menu_pill(fb, fmt, &b_join, 0);
    } else if (view->mode == 1) {
        /* Hosting room, waiting for peer to connect before entering authentic CharSel */
        fill_rect_bottom(fb, fmt, 20u, 76u, 280u, 94u, 0x0B204Eu);
        fill_rect_bottom(fb, fmt, 20u, 76u, 280u, 2u, 0x58B4FFu);
        draw_centered_text(fb, fmt, 20u, 280u, 94u, "WAITING FOR NEARBY 3DS...", 0xFFE870u, 0x051028u, 1);
        draw_centered_text(fb, fmt, 20u, 280u, 114u, "OPEN LOCAL WIRELESS ON 2ND 3DS", 0xFFFFFFu, 0x051028u, 1);
        draw_centered_text(fb, fmt, 20u, 280u, 136u, "CHARSEL OPENS ON CONNECTION", 0x9AD4FFu, 0x051028u, 1);
    } else if (view->mode == 2) {
        /* Scanning / Room list */
        fill_rect_bottom(fb, fmt, 20u, 74u, 280u, 98u, 0x0B204Eu);
        fill_rect_bottom(fb, fmt, 20u, 74u, 280u, 2u, 0x58B4FFu);
        if (view->room_count <= 0) {
            draw_centered_text(fb, fmt, 20u, 280u, 106u, "NO NEARBY ROOMS FOUND", 0xFFE070u, 0x051028u, 1);
            draw_centered_text(fb, fmt, 20u, 280u, 126u, "PRESS Y TO RESCAN  /  B: BACK", 0xC8E4FFu, 0x051028u, 1);
        } else {
            for (int i = 0; i < view->room_count && i < 4; ++i) {
                uint16_t ry = (uint16_t)(82u + (uint16_t)i * 21u);
                int sel = (i == view->cursor);
                fill_rect_bottom(fb, fmt, 28u, ry, 264u, 18u, sel ? 0xE89C18u : 0x163A7Eu);
                snprintf(line_buf, sizeof(line_buf), "%d. %s  [1/2]", i + 1,
                         view->room_names[i] ? view->room_names[i] : "3DS HOST");
                draw_text_bottom(fb, fmt, 36u, (uint16_t)(ry + 5u), line_buf,
                                 sel ? 0xFFFFFFu : 0xD8EEFFu, 1u);
            }
        }
    } else {
        /* Post-CharSel sync screen: waiting for rival pick / handshake */
        fill_rect_bottom(fb, fmt, 20u, 76u, 280u, 94u, 0x0B204Eu);
        fill_rect_bottom(fb, fmt, 20u, 76u, 280u, 2u, view->peer_ready ? 0x80FF98u : 0xFFE058u);
        draw_centered_text(fb, fmt, 20u, 280u, 94u,
                           view->peer_ready ? "BOTH PLAYERS READY!" : "YOUR FIGHTER IS LOCKED IN!",
                           0x80FF98u, 0x051028u, 1);
        draw_centered_text(fb, fmt, 20u, 280u, 116u,
                           view->is_host ? "WAITING FOR RIVAL FIGHTER PICK..." : "WAITING FOR HOST STAGE & START...",
                           0xFFFFFFu, 0x051028u, 1);
        draw_centered_text(fb, fmt, 20u, 280u, 138u, "FULL-SCREEN VIEW PER CONSOLE", 0x9AD4FFu, 0x051028u, 1);
    }

    /* Status line + bottom footer bar */
    if (view->status_line != NULL && view->status_line[0] != '\0') {
        draw_centered_text(fb, fmt, 10u, 300u, 184u, view->status_line, 0xFFF2B0u, 0x051028u, 1);
    }
    fill_rect_bottom(fb, fmt, 0u, 214u, 320u, 26u, 0x0A1C46u);
    fill_rect_bottom(fb, fmt, 0u, 214u, 320u, 2u, 0xFFD040u);
    draw_centered_text(fb, fmt, 0u, 320u, 223u, "A: CONFIRM   B: BACK   Y: RESCAN", 0xD8ECFFu, 0x040C20u, 1);
    gfxFlushBuffers();
}

#endif /* __3DS__ */
