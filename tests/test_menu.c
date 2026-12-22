#include "sc_menu.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static ScMenuAction press_key(ScMenuState *m, uint32_t key) {
    ScMenuInput in;
    memset(&in, 0, sizeof(in));
    in.keys_down = key;
    return sc_menu_update(m, &in);
}

static ScMenuAction tap_at(ScMenuState *m, uint16_t x, uint16_t y) {
    ScMenuInput in;
    memset(&in, 0, sizeof(in));
    in.touch_down = 1u;
    in.touch_x = x;
    in.touch_y = y;
    return sc_menu_update(m, &in);
}

static void test_full_dpad_flow_and_rematch(void) {
    ScMenuState m;
    sc_menu_init(&m);
    assert(m.screen == SC_MENU_SCREEN_TITLE);

    // Confirm 1P vs CPU
    assert(press_key(&m, SC_MENU_KEY_A) == SC_MENU_ACT_NONE);
    assert(m.screen == SC_MENU_SCREEN_CHARA_P1);

    // Pick fighter index 2 (Gohan) and cycle costume with R
    assert(press_key(&m, SC_MENU_KEY_DDOWN) == SC_MENU_ACT_NONE);
    assert(press_key(&m, SC_MENU_KEY_DDOWN) == SC_MENU_ACT_NONE);
    assert(press_key(&m, SC_MENU_KEY_R) == SC_MENU_ACT_NONE);
    assert(press_key(&m, SC_MENU_KEY_A) == SC_MENU_ACT_NONE);
    assert(m.screen == SC_MENU_SCREEN_CHARA_P2);

    // Pick fighter index 6 (Frieza)
    m.cursor = 6;
    assert(press_key(&m, SC_MENU_KEY_A) == SC_MENU_ACT_NONE);
    assert(m.screen == SC_MENU_SCREEN_STAGE);

    // Pick stage index 2 (Planet Namek)
    assert(press_key(&m, SC_MENU_KEY_DDOWN) == SC_MENU_ACT_NONE);
    assert(press_key(&m, SC_MENU_KEY_DDOWN) == SC_MENU_ACT_NONE);
    assert(press_key(&m, SC_MENU_KEY_A) == SC_MENU_ACT_NONE);
    assert(m.screen == SC_MENU_SCREEN_OPTIONS);
    assert(m.cursor == 2); // Start Battle highlighted by default

    // Adjust CPU level (row 0) from 3 -> 5
    assert(press_key(&m, SC_MENU_KEY_DUP) == SC_MENU_ACT_NONE);
    assert(press_key(&m, SC_MENU_KEY_DUP) == SC_MENU_ACT_NONE);
    assert(m.cursor == 0);
    assert(press_key(&m, SC_MENU_KEY_DRIGHT) == SC_MENU_ACT_NONE);
    assert(press_key(&m, SC_MENU_KEY_DRIGHT) == SC_MENU_ACT_NONE);

    // Adjust Time Limit (row 1) from 180 -> 300
    assert(press_key(&m, SC_MENU_KEY_DDOWN) == SC_MENU_ACT_NONE);
    assert(press_key(&m, SC_MENU_KEY_DRIGHT) == SC_MENU_ACT_NONE);

    // Move to Start Battle (row 2) and confirm
    assert(press_key(&m, SC_MENU_KEY_DDOWN) == SC_MENU_ACT_NONE);
    assert(press_key(&m, SC_MENU_KEY_A) == SC_MENU_ACT_START_MATCH);

    ScMatchConfig cfg;
    sc_menu_get_config(&m, &cfg);
    assert(cfg.mode == SC_MENU_MODE_1P_CPU);
    assert(cfg.chara[0] == 2u && cfg.costume[0] == 1u);
    assert(cfg.chara[1] == 6u && cfg.costume[1] == 0u);
    assert(cfg.stage_id == 2u);
    assert(cfg.cpu_level == 5u);
    assert(cfg.time_limit == 300u);

    // Post-match rematch keeps exact config
    sc_menu_enter_post_match(&m, 0);
    assert(m.screen == SC_MENU_SCREEN_POST_MATCH);
    assert(press_key(&m, SC_MENU_KEY_A) == SC_MENU_ACT_REMATCH);

    // Post-match -> Change Stage -> Back -> Main Menu
    sc_menu_enter_post_match(&m, 1);
    assert(press_key(&m, SC_MENU_KEY_DDOWN) == SC_MENU_ACT_NONE);
    assert(press_key(&m, SC_MENU_KEY_DDOWN) == SC_MENU_ACT_NONE);
    assert(press_key(&m, SC_MENU_KEY_A) == SC_MENU_ACT_NONE);
    assert(m.screen == SC_MENU_SCREEN_STAGE);
    assert(press_key(&m, SC_MENU_KEY_B) == SC_MENU_ACT_NONE);
    assert(m.screen == SC_MENU_SCREEN_CHARA_P2);
}

static void test_touch_navigation_and_quit(void) {
    ScMenuState m;
    sc_menu_init(&m);

    // Tap row 3 ("Exit") once to select, second tap to confirm -> QUIT.
    assert(tap_at(&m, 120u, 40u + 3u * 20u + 5u) == SC_MENU_ACT_NONE);
    assert(m.cursor == 3);
    assert(tap_at(&m, 120u, 40u + 3u * 20u + 5u) == SC_MENU_ACT_QUIT);

    // Tap row 2 ("Training") + bottom-right OK button -> infinite time.
    sc_menu_init(&m);
    assert(tap_at(&m, 120u, 40u + 2u * 20u + 5u) == SC_MENU_ACT_NONE);
    assert(tap_at(&m, 260u, 220u) == SC_MENU_ACT_NONE);
    assert(m.screen == SC_MENU_SCREEN_CHARA_P1);
    assert(m.config.mode == SC_MENU_MODE_TRAINING);
    assert(m.config.time_limit == 0u);

    // Tap bottom-left BACK button -> return to Title.
    assert(tap_at(&m, 40u, 220u) == SC_MENU_ACT_NONE);
    assert(m.screen == SC_MENU_SCREEN_TITLE);
}

static void test_catalog_lookups(void) {
    size_t nf = 0u, ns = 0u;
    const ScMenuEntry *f = sc_menu_fighters(&nf);
    const ScMenuEntry *s = sc_menu_stages(&ns);
    assert(f != NULL && nf >= 2u);
    assert(s != NULL && ns >= 2u);
    assert(strcmp(sc_menu_fighter_name(0u), "Unknown") != 0);
    assert(strcmp(sc_menu_stage_name(0u), "Unknown") != 0);
    assert(strcmp(sc_menu_fighter_name(999u), "Unknown") == 0);
}

int main(void) {
    test_full_dpad_flow_and_rematch();
    test_touch_navigation_and_quit();
    test_catalog_lookups();
    printf("test_menu: PASS\n");
    return 0;
}
