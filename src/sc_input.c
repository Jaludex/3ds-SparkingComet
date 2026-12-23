#include "sc_input.h"

#include <math.h>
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

    // 4 columns x 2 rows inside 320x240: margins=8px, gaps=6px -> tile=71x102.
    static const uint16_t col_x[4] = { 8u, 85u, 162u, 239u };
    static const uint16_t row_y[2] = { 16u, 124u };
    const uint16_t tile_w = 73u;
    const uint16_t tile_h = 100u;

    static const struct {
        uint32_t mask;
        uint32_t color_rgb;
        const char *label;
    } defs[SC_TOUCH_ZONE_COUNT] = {
        { SC_PS2_R3,                             0xF0A820u, "TRANSF" },
        { SC_PS2_L2 | SC_PS2_CIRCLE,             0x3888E8u, "BLAST1" },
        { SC_PS2_L2 | SC_PS2_TRIANGLE,           0xE04038u, "BLAST2" },
        { SC_PS2_L2 | SC_PS2_DOWN | SC_PS2_TRIANGLE, 0xB030D8u, "ULTIM"  },
        { SC_PS2_R1,                             0x30A868u, "ASCEND" },
        { SC_PS2_R2,                             0x287860u, "DESCEN" },
        { SC_PS2_CIRCLE,                         0xD88028u, "GUARD"  },
        { SC_PS2_L1,                             0x40A0C8u, "LOCKON" },
    };

    for (uint32_t i = 0u; i < SC_TOUCH_ZONE_COUNT; ++i) {
        uint32_t col = i & 3u;
        uint32_t row = i >> 2u;
        cfg->zones[i].x = col_x[col];
        cfg->zones[i].y = row_y[row];
        cfg->zones[i].w = tile_w;
        cfg->zones[i].h = tile_h;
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

    // D-Pad (Old 3DS hybrid shortcuts; Circle Pad handles movement):
    // Up -> L1 (Lock-On / Dragon Dash), Down -> R2 (Descend), Left/Right -> R3 (Transform).
    if (k & SC_3DS_KEY_DUP)    held |= SC_PS2_L1;
    if (k & SC_3DS_KEY_DDOWN)  held |= SC_PS2_R2;
    if (k & SC_3DS_KEY_DLEFT)  held |= SC_PS2_R3;
    if (k & SC_3DS_KEY_DRIGHT) held |= SC_PS2_R3;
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
        { 'I', {0x00,0x41,0x7F,0x41,0x00} }, { 'K', {0x7F,0x08,0x14,0x22,0x41} },
        { 'L', {0x7F,0x40,0x40,0x40,0x40} }, { 'M', {0x7F,0x02,0x0C,0x02,0x7F} },
        { 'N', {0x7F,0x04,0x08,0x10,0x7F} }, { 'O', {0x3E,0x41,0x41,0x41,0x3E} },
        { 'P', {0x7F,0x09,0x09,0x09,0x06} }, { 'R', {0x7F,0x09,0x19,0x29,0x46} },
        { 'S', {0x46,0x49,0x49,0x49,0x31} }, { 'T', {0x01,0x01,0x7F,0x01,0x01} },
        { 'U', {0x3F,0x40,0x40,0x40,0x3F} }, { 'V', {0x1F,0x20,0x40,0x20,0x1F} },
        { 'W', {0x3F,0x40,0x38,0x40,0x3F} }, { 'X', {0x63,0x14,0x08,0x14,0x63} },
        { 'Y', {0x07,0x08,0x70,0x08,0x07} }, { '+', {0x08,0x08,0x3E,0x08,0x08} },
        { '-', {0x08,0x08,0x08,0x08,0x08} }, { ':', {0x00,0x36,0x36,0x00,0x00} },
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

void sc_input_draw_touch_grid_bottom(const ScInputConfig *cfg, uint32_t active_zones_mask) {
    if (cfg == NULL) {
        return;
    }
    uint8_t *fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    if (fb == NULL) {
        return;
    }
    GSPGPU_FramebufferFormat fmt = gfxGetScreenFormat(GFX_BOTTOM);

    // Dark slate background for crisp visual contrast.
    fill_rect_bottom(fb, fmt, 0u, 0u, SC_BOTTOM_SCREEN_W, SC_BOTTOM_SCREEN_H, 0x10141Cu);
    draw_text_bottom(fb, fmt, 44u, 4u, "SPARKING COMET - COMBAT PAD", 0xD8E4F8u, 1u);

    uint32_t count = cfg->zone_count;
    if (count > SC_TOUCH_ZONE_COUNT) {
        count = SC_TOUCH_ZONE_COUNT;
    }
    for (uint32_t i = 0u; i < count; ++i) {
        const ScTouchZone *z = &cfg->zones[i];
        int active = (active_zones_mask & (1u << i)) != 0u;
        uint32_t border_rgb = active ? 0xFFFFFFu : 0x6C7A92u;
        uint32_t fill_rgb = active ? 0xF8E060u : z->color_rgb;
        uint32_t text_rgb = active ? 0x10141Cu : 0xFFFFFFu;

        fill_rect_bottom(fb, fmt, z->x, z->y, z->w, z->h, border_rgb);
        if (z->w > 4u && z->h > 4u) {
            fill_rect_bottom(fb, fmt, (uint16_t)(z->x + 2u), (uint16_t)(z->y + 2u),
                             (uint16_t)(z->w - 4u), (uint16_t)(z->h - 4u), fill_rgb);
        }
        if (z->label != NULL) {
            uint16_t len = (uint16_t)strlen(z->label);
            uint16_t tw = (uint16_t)(len * 6u - (len > 0u ? 1u : 0u));
            uint16_t lx = (z->w > tw) ? (uint16_t)(z->x + (z->w - tw) / 2u) : z->x;
            uint16_t ly = (z->h > 7u) ? (uint16_t)(z->y + (z->h - 7u) / 2u) : z->y;
            if (!active) {
                draw_text_bottom(fb, fmt, (uint16_t)(lx + 1u), (uint16_t)(ly + 1u), z->label, 0x080A10u, 1u);
            }
            draw_text_bottom(fb, fmt, lx, ly, z->label, text_rgb, 1u);
        }
    }

    draw_text_bottom(fb, fmt, 14u, 229u, "START+SEL:MENU  L:KI  R:UP  Y:ATK  X:KI", 0xA8B8D0u, 1u);
}

#endif /* __3DS__ */
