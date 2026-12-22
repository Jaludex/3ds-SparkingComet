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

    // D-Pad & system buttons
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

static void put_pixel_bottom(uint8_t *fb, uint16_t x, uint16_t y, uint8_t r, uint8_t g, uint8_t b) {
    if (x >= SC_BOTTOM_SCREEN_W || y >= SC_BOTTOM_SCREEN_H) {
        return;
    }
    // 3DS bottom framebuffer is rotated 90 deg CCW: column-major, bottom-to-top BGR8.
    uint32_t off = ((uint32_t)x * SC_BOTTOM_SCREEN_H + (SC_BOTTOM_SCREEN_H - 1u - (uint32_t)y)) * 3u;
    fb[off + 0u] = b;
    fb[off + 1u] = g;
    fb[off + 2u] = r;
}

static void fill_rect_bottom(uint8_t *fb, uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint32_t rgb) {
    uint8_t r = (uint8_t)((rgb >> 16u) & 0xFFu);
    uint8_t g = (uint8_t)((rgb >> 8u) & 0xFFu);
    uint8_t b = (uint8_t)(rgb & 0xFFu);
    for (uint16_t px = x; px < (uint16_t)(x + w) && px < SC_BOTTOM_SCREEN_W; ++px) {
        for (uint16_t py = y; py < (uint16_t)(y + h) && py < SC_BOTTOM_SCREEN_H; ++py) {
            put_pixel_bottom(fb, px, py, r, g, b);
        }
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

    // Dark slate background for crisp visual contrast.
    fill_rect_bottom(fb, 0u, 0u, SC_BOTTOM_SCREEN_W, SC_BOTTOM_SCREEN_H, 0x10141Cu);

    uint32_t count = cfg->zone_count;
    if (count > SC_TOUCH_ZONE_COUNT) {
        count = SC_TOUCH_ZONE_COUNT;
    }
    for (uint32_t i = 0u; i < count; ++i) {
        const ScTouchZone *z = &cfg->zones[i];
        int active = (active_zones_mask & (1u << i)) != 0u;
        uint32_t border_rgb = active ? 0xFFFFFFu : 0x586478u;
        uint32_t fill_rgb = active ? 0xF8E060u : z->color_rgb;

        fill_rect_bottom(fb, z->x, z->y, z->w, z->h, border_rgb);
        if (z->w > 4u && z->h > 4u) {
            fill_rect_bottom(fb, (uint16_t)(z->x + 2u), (uint16_t)(z->y + 2u),
                             (uint16_t)(z->w - 4u), (uint16_t)(z->h - 4u), fill_rgb);
        }
    }
}

#endif /* __3DS__ */
