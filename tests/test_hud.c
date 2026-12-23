#include "sc_hud.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static void test_hp_multibar_eval(void) {
    ScHudHpEval ev;

    // 0 HP -> empty bar 0
    sc_hud_eval_hp_bar(0, 40000, &ev);
    assert(ev.active_bar_index == 0u && ev.remaining_bars == 0u && ev.fill_ratio == 0.0f);

    // Negative HP clamped to 0
    sc_hud_eval_hp_bar(-500, 40000, &ev);
    assert(ev.fill_ratio == 0.0f && ev.active_bar_index == 0u);

    // 5,000 HP -> bar 0 half full
    sc_hud_eval_hp_bar(5000, 40000, &ev);
    assert(ev.active_bar_index == 0u && ev.remaining_bars == 0u);
    assert(fabsf(ev.fill_ratio - 0.5f) < 0.001f);

    // Exact 10,000 HP -> bar 0 completely full
    sc_hud_eval_hp_bar(10000, 40000, &ev);
    assert(ev.active_bar_index == 0u && ev.remaining_bars == 0u);
    assert(fabsf(ev.fill_ratio - 1.0f) < 0.001f);

    // 10,001 HP -> bar 1 started over bar 0
    sc_hud_eval_hp_bar(10001, 40000, &ev);
    assert(ev.active_bar_index == 1u && ev.remaining_bars == 1u);
    assert(ev.fill_ratio > 0.0f && ev.fill_ratio < 0.01f);
    assert(ev.active_color != ev.under_color);

    // 40,000 HP -> bar 3 (green) full with 3 bars underneath
    sc_hud_eval_hp_bar(40000, 40000, &ev);
    assert(ev.active_bar_index == 3u && ev.remaining_bars == 3u);
    assert(fabsf(ev.fill_ratio - 1.0f) < 0.001f);

    // Clamping above max_hp
    sc_hud_eval_hp_bar(99999, 40000, &ev);
    assert(ev.active_bar_index == 3u && fabsf(ev.fill_ratio - 1.0f) < 0.001f);
}

static void test_hud_quad_layout_and_budgets(void) {
    assert(sc_hud_vram_bytes() == 0u);
    assert(sc_hud_linear_vbo_bytes() <= 32768u); // Well under 32 KiB linear FCRAM.

    ScHudState st;
    sc_hud_state_mock(&st);

    ScHudQuad quads[SC_HUD_MAX_QUADS];
    size_t count = sc_hud_build_quads(&st, quads, SC_HUD_MAX_QUADS);
    assert(count > 20u && count < SC_HUD_MAX_QUADS);

    // Every emitted quad must stay strictly within 400x240 top screen bounds.
    for (size_t i = 0u; i < count; ++i) {
        assert(quads[i].w > 0.0f && quads[i].h > 0.0f);
        assert(quads[i].x >= 0.0f && quads[i].x + quads[i].w <= (float)SC_HUD_SCREEN_W);
        assert(quads[i].y >= 0.0f && quads[i].y + quads[i].h <= (float)SC_HUD_SCREEN_H);
    }

    // Hidden HUD emits 0 quads.
    st.visible = 0u;
    assert(sc_hud_build_quads(&st, quads, SC_HUD_MAX_QUADS) == 0u);

    // Infinite timer & max combo edge cases must not overflow or clip outside screen.
    st.visible = 1u;
    st.infinite_time = 1u;
    st.fighters[0].combo_hits = 999u;
    st.fighters[1].combo_hits = 999u;
    st.fighters[0].blast_stock = 7u;
    st.fighters[0].max_blast_stock = 7u;
    st.fighters[1].hp = 70000;
    st.fighters[1].max_hp = 70000;
    size_t count2 = sc_hud_build_quads(&st, quads, SC_HUD_MAX_QUADS);
    assert(count2 > count && count2 <= SC_HUD_MAX_QUADS);
    for (size_t i = 0u; i < count2; ++i) {
        assert(quads[i].x >= 0.0f && quads[i].x + quads[i].w <= (float)SC_HUD_SCREEN_W);
        assert(quads[i].y >= 0.0f && quads[i].y + quads[i].h <= (float)SC_HUD_SCREEN_H);
    }

    // Determinism: calling twice produces bit-identical quads without mutating state.
    ScHudState snap = st;
    ScHudQuad quads_b[SC_HUD_MAX_QUADS];
    size_t count3 = sc_hud_build_quads(&st, quads_b, SC_HUD_MAX_QUADS);
    assert(count3 == count2);
    assert(memcmp(quads, quads_b, count2 * sizeof(ScHudQuad)) == 0);
    assert(memcmp(&st, &snap, sizeof(st)) == 0);
}

int main(void) {
    test_hp_multibar_eval();
    test_hud_quad_layout_and_budgets();
    printf("test_hud: PASS\n");
    return 0;
}
