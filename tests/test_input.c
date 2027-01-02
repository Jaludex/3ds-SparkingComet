#include "sc_input.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static void test_default_layout_bounds_and_non_overlap(void) {
    ScInputConfig cfg;
    sc_input_config_default(&cfg);
    assert(cfg.zone_count == SC_TOUCH_ZONE_COUNT);

    for (uint32_t i = 0u; i < cfg.zone_count; ++i) {
        const ScTouchZone *a = &cfg.zones[i];
        assert(a->w > 0u && a->h > 0u);
        assert((uint32_t)a->x + (uint32_t)a->w <= SC_BOTTOM_SCREEN_W);
        assert((uint32_t)a->y + (uint32_t)a->h <= SC_BOTTOM_SCREEN_H);
        assert(a->ps2_mask != 0u);
        assert(a->label != NULL);

        // Center and corners inside the zone must hit zone i.
        assert(sc_input_hit_test(&cfg, a->x, a->y) == (int)i);
        assert(sc_input_hit_test(&cfg, (uint16_t)(a->x + a->w / 2u), (uint16_t)(a->y + a->h / 2u)) == (int)i);
        assert(sc_input_hit_test(&cfg, (uint16_t)(a->x + a->w - 1u), (uint16_t)(a->y + a->h - 1u)) == (int)i);

        // Pairwise non-overlap check.
        for (uint32_t j = i + 1u; j < cfg.zone_count; ++j) {
            const ScTouchZone *b = &cfg.zones[j];
            int separated =
                (a->x + a->w <= b->x) || (b->x + b->w <= a->x) ||
                (a->y + a->h <= b->y) || (b->y + b->h <= a->y);
            assert(separated);
        }
    }

    // Outside margins should return -1.
    assert(sc_input_hit_test(&cfg, 0u, 0u) == -1);
    assert(sc_input_hit_test(&cfg, 319u, 239u) == -1);
    assert(sc_input_hit_test(NULL, 100u, 100u) == -1);
}

static void test_deadzone_and_circle_pad_axes(void) {
    ScInputConfig cfg;
    sc_input_config_default(&cfg);

    ScInput3dsState in;
    ScInputPs2 out;

    // Inside deadzone -> neutral center, no stick bits.
    memset(&in, 0, sizeof(in));
    in.cpad_x = 12;
    in.cpad_y = -15;
    sc_input_map_3ds_to_ps2(&in, &cfg, &out);
    assert(out.left_x == 0.0f && out.left_y == 0.0f);
    assert(out.lx == SC_PS2_STICK_CENTER && out.ly == SC_PS2_STICK_CENTER);
    assert(out.held == 0u);

    // Full right (+X).
    in.cpad_x = 156;
    in.cpad_y = 0;
    sc_input_map_3ds_to_ps2(&in, &cfg, &out);
    assert(fabsf(out.left_x - 1.0f) < 0.001f);
    assert(fabsf(out.left_y) < 0.001f);
    assert(out.lx == 255u && out.ly == SC_PS2_STICK_CENTER);
    assert((out.held & SC_PS2_LSTICK_RIGHT) != 0u);
    assert((out.held & SC_PS2_LSTICK_LEFT) == 0u);

    // Full up on 3DS (+cpad_y) -> PS2 -left_y (ly = 0, LSTICK_UP).
    in.cpad_x = 0;
    in.cpad_y = 156;
    sc_input_map_3ds_to_ps2(&in, &cfg, &out);
    assert(fabsf(out.left_x) < 0.001f);
    assert(fabsf(out.left_y - (-1.0f)) < 0.001f);
    assert(out.ly == 0u);
    assert((out.held & SC_PS2_LSTICK_UP) != 0u);

    // Full down on 3DS (-cpad_y) -> PS2 +left_y (ly = 255, LSTICK_DOWN).
    in.cpad_x = 0;
    in.cpad_y = -200; // Clamp above max.
    sc_input_map_3ds_to_ps2(&in, &cfg, &out);
    assert(fabsf(out.left_y - 1.0f) < 0.001f);
    assert(out.ly == 255u);
    assert((out.held & SC_PS2_LSTICK_DOWN) != 0u);

    // Diagonal vector stays inside unit circle (no square overshoot).
    in.cpad_x = 156;
    in.cpad_y = 156;
    sc_input_map_3ds_to_ps2(&in, &cfg, &out);
    float norm = sqrtf(out.left_x * out.left_x + out.left_y * out.left_y);
    assert(norm <= 1.001f && norm >= 0.999f);
}

static void test_physical_and_touch_combinations(void) {
    ScInputConfig cfg;
    sc_input_config_default(&cfg);

    ScInput3dsState in;
    ScInputPs2 out;
    memset(&in, 0, sizeof(in));

    // Face buttons + shoulders + 1:1 PS2 D-Pad + Start/Select.
    in.keys_held = SC_3DS_KEY_Y | SC_3DS_KEY_X | SC_3DS_KEY_L | SC_3DS_KEY_R |
                   SC_3DS_KEY_DUP | SC_3DS_KEY_DDOWN | SC_3DS_KEY_DLEFT | SC_3DS_KEY_DRIGHT |
                   SC_3DS_KEY_ZL | SC_3DS_KEY_ZR | SC_3DS_KEY_START;
    sc_input_map_3ds_to_ps2(&in, &cfg, &out);
    assert((out.held & SC_PS2_SQUARE) != 0u);
    assert((out.held & SC_PS2_TRIANGLE) != 0u);
    assert((out.held & SC_PS2_L2) != 0u);
    assert((out.held & SC_PS2_R1) != 0u);
    assert((out.held & SC_PS2_UP) != 0u);
    assert((out.held & SC_PS2_DOWN) != 0u);
    assert((out.held & SC_PS2_LEFT) != 0u);
    assert((out.held & SC_PS2_RIGHT) != 0u);
    assert((out.held & SC_PS2_L1) != 0u);
    assert((out.held & SC_PS2_R2) != 0u);
    assert((out.held & SC_PS2_RSTICK_UP) == 0u);
    assert((out.held & SC_PS2_RSTICK_DOWN) == 0u);
    assert(out.ry == SC_PS2_STICK_CENTER);
    assert((out.held & SC_PS2_START) != 0u);
    assert(out.touch_zones_mask == 0u);

    // Ultimate Blast input via D-Pad Down + L + X (L2 + Down + Triangle) must NOT trigger Descend (R2).
    memset(&in, 0, sizeof(in));
    in.keys_held = SC_3DS_KEY_DDOWN | SC_3DS_KEY_L | SC_3DS_KEY_X;
    sc_input_map_3ds_to_ps2(&in, &cfg, &out);
    assert((out.held & (SC_PS2_DOWN | SC_PS2_L2 | SC_PS2_TRIANGLE)) ==
           (SC_PS2_DOWN | SC_PS2_L2 | SC_PS2_TRIANGLE));
    assert((out.held & SC_PS2_R2) == 0u);
    assert((out.held & SC_PS2_L1) == 0u);

    // D-Pad Up alone must map to PS2 Up (not L1 Lock-On).
    memset(&in, 0, sizeof(in));
    in.keys_held = SC_3DS_KEY_DUP;
    sc_input_map_3ds_to_ps2(&in, &cfg, &out);
    assert(out.held == SC_PS2_UP);

    // Touch Switch zone (5v5 tag L3+R3) + physical B (Cross) simultaneously.
    memset(&in, 0, sizeof(in));
    in.keys_held = SC_3DS_KEY_B | SC_3DS_KEY_TOUCH;
    in.touch_active = 1u;
    in.touch_x = (uint16_t)(cfg.zones[SC_TOUCH_SWITCH].x + 10u);
    in.touch_y = (uint16_t)(cfg.zones[SC_TOUCH_SWITCH].y + 10u);
    sc_input_map_3ds_to_ps2(&in, &cfg, &out);
    assert(out.touch_zones_mask == (1u << SC_TOUCH_SWITCH));
    assert((out.held & SC_PS2_CROSS) != 0u);
    assert((out.held & SC_PS2_L3) != 0u);
    assert((out.held & SC_PS2_R3) != 0u);

    // Touch Descend zone (critical for Old 3DS missing R2).
    memset(&in, 0, sizeof(in));
    in.touch_active = 1u;
    in.touch_x = (uint16_t)(cfg.zones[SC_TOUCH_DESCEND].x + 20u);
    in.touch_y = (uint16_t)(cfg.zones[SC_TOUCH_DESCEND].y + 20u);
    sc_input_map_3ds_to_ps2(&in, &cfg, &out);
    assert(out.touch_zones_mask == (1u << SC_TOUCH_DESCEND));
    assert(out.held == SC_PS2_R2);
}

static void test_ps2_report_encoding(void) {
    ScInputConfig cfg;
    sc_input_config_default(&cfg);

    ScInput3dsState in;
    ScInputPs2 ps2;
    uint8_t report[18];

    // Neutral state: active-low bytes 0..1 are 0xFF, sticks 0x7F, pressure 0x00.
    memset(&in, 0, sizeof(in));
    sc_input_map_3ds_to_ps2(&in, &cfg, &ps2);
    sc_input_to_ps2_report(&ps2, report);
    assert(report[0] == 0xFFu && report[1] == 0xFFu);
    assert(report[2] == 0x7Fu && report[3] == 0x7Fu);
    assert(report[4] == 0x7Fu && report[5] == 0x7Fu);
    for (size_t i = 6u; i < 18u; ++i) {
        assert(report[i] == 0x00u);
    }

    // Press START (bit 3, byte 0) and SQUARE (bit 15 -> bit 7 of byte 1) + full left stick.
    in.keys_held = SC_3DS_KEY_START | SC_3DS_KEY_Y;
    in.cpad_x = -156;
    in.cpad_y = 156;
    sc_input_map_3ds_to_ps2(&in, &cfg, &ps2);
    sc_input_to_ps2_report(&ps2, report);

    assert((report[0] & (1u << 3u)) == 0u);  // START active-low
    assert((report[1] & (1u << 7u)) == 0u);  // SQUARE active-low
    assert(report[4] < 0x40u);               // LX left
    assert(report[5] < 0x40u);               // LY up
    assert(report[13] == 0xFFu);             // SQUARE pressure byte
    assert(report[10] == 0x00u);             // TRIANGLE not pressed
}

static void test_clash_a_mash_helper(void) {
    ScClashMashState st;
    sc_input_clash_mash_reset(&st);

    ScInputPs2 ps2;
    const uint32_t dir_mask = SC_PS2_UP | SC_PS2_RIGHT | SC_PS2_DOWN | SC_PS2_LEFT;

    // Inactive clash must not modify PS2 buttons.
    memset(&ps2, 0, sizeof(ps2));
    ps2.held = SC_PS2_CIRCLE;
    ps2.lx = SC_PS2_STICK_CENTER;
    ps2.ly = SC_PS2_STICK_CENTER;
    sc_input_apply_clash_mash(&st, 0, 1, &ps2);
    assert(ps2.held == SC_PS2_CIRCLE);

    // Release A, then tap A during active clash: queues 2 frames with distinct directional bits.
    sc_input_apply_clash_mash(&st, 1, 0, &ps2);
    memset(&ps2, 0, sizeof(ps2));
    ps2.held = SC_PS2_CIRCLE;
    sc_input_apply_clash_mash(&st, 1, 1, &ps2);
    uint32_t dir1 = ps2.held & dir_mask;
    assert(dir1 != 0u);
    assert((ps2.held & SC_PS2_CIRCLE) == 0u);

    // Holding A on frame 2 emits second distinct directional bit.
    memset(&ps2, 0, sizeof(ps2));
    ps2.held = SC_PS2_CIRCLE;
    sc_input_apply_clash_mash(&st, 1, 1, &ps2);
    uint32_t dir2 = ps2.held & dir_mask;
    assert(dir2 != 0u && dir2 != dir1);

    // Continuing to hold A without releasing must NOT auto-mash on frame 3.
    memset(&ps2, 0, sizeof(ps2));
    ps2.held = SC_PS2_CIRCLE;
    sc_input_apply_clash_mash(&st, 1, 1, &ps2);
    assert((ps2.held & dir_mask) == 0u);

    // Releasing and pressing A again emits a fresh distinct direction.
    memset(&ps2, 0, sizeof(ps2));
    sc_input_apply_clash_mash(&st, 1, 0, &ps2);
    memset(&ps2, 0, sizeof(ps2));
    ps2.held = SC_PS2_CIRCLE;
    sc_input_apply_clash_mash(&st, 1, 1, &ps2);
    uint32_t dir3 = ps2.held & dir_mask;
    assert(dir3 != 0u && dir3 != dir2);
}

int main(void) {
    test_default_layout_bounds_and_non_overlap();
    test_deadzone_and_circle_pad_axes();
    test_physical_and_touch_combinations();
    test_ps2_report_encoding();
    test_clash_a_mash_helper();
    printf("test_input: PASS\n");
    return 0;
}
