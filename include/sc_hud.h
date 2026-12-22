#ifndef SC_HUD_H
#define SC_HUD_H

#include <stddef.h>
#include <stdint.h>

/*
 * Native Old 3DS combat HUD renderer (400x240 top screen, citro3d).
 * Consumes a read-only ScHudState snapshot (mockable on host or fed from
 * BtlCharApi_GetHp/GetKi in Phase 3) and emits pure solid-colored quads
 * requiring 0 bytes of texture VRAM.
 *
 * Determinism rule: draw & layout helpers never mutate simulation state or RNG.
 */

#define SC_HUD_SCREEN_W      400u
#define SC_HUD_SCREEN_H      240u
#define SC_HUD_HP_PER_BAR    10000
#define SC_HUD_MAX_BLAST     7u
#define SC_HUD_MAX_QUADS     256u
#define SC_HUD_VERTS_PER_QUAD 6u

/* Color format: 0xAABBGGRR (byte order R, G, B, A on little-endian ARMv6K/x86). */
#define SC_HUD_RGBA(r, g, b, a) \
    ((uint32_t)(r) | ((uint32_t)(g) << 8u) | ((uint32_t)(b) << 16u) | ((uint32_t)(a) << 24u))

typedef struct ScHudFighterState {
    int32_t hp;               /* Current HP (e.g., 0..70000; 10000 per BT3 bar) */
    int32_t max_hp;           /* Max HP (clamped >= 1) */
    int32_t ki;               /* Current Ki (0..max_ki) */
    int32_t max_ki;           /* Max Ki (e.g., 50000 or 100000) */
    uint8_t blast_stock;      /* Available Blast Stocks (0..max_blast_stock) */
    uint8_t max_blast_stock;  /* Max Blast Stocks (typically 5..7) */
    uint8_t blast_gauge_pct;  /* Partial charge toward next Blast Stock (0..100) */
    uint8_t max_power;        /* Non-zero while MAX Power / Sparking mode is active */
    uint16_t combo_hits;      /* Active hit counter (shown when >= 2) */
    uint16_t combo_damage;    /* Optional accumulated combo damage */
} ScHudFighterState;

typedef struct ScHudState {
    ScHudFighterState fighters[2]; /* 0 = P1 (left), 1 = P2 (right) */
    int32_t timer_seconds;         /* Remaining seconds (0..999) */
    uint8_t infinite_time;         /* Non-zero -> render "--" timer */
    uint8_t visible;               /* 0 -> emit 0 quads */
    uint8_t _pad[2];
} ScHudState;

typedef struct ScHudHpEval {
    uint32_t active_bar_index; /* 0 = last red bar, 1 = orange, 2 = yellow, 3 = green, 4+ = blue/violet */
    uint32_t remaining_bars;   /* Number of full bars still beneath the active bar */
    float fill_ratio;          /* [0.0f, 1.0f] fill of the active bar */
    uint32_t active_color;     /* SC_HUD_RGBA color of active bar */
    uint32_t under_color;      /* SC_HUD_RGBA color of underlying bar (or dark track if none) */
} ScHudHpEval;

typedef struct ScHudQuad {
    float x;
    float y;
    float w;
    float h;
    uint32_t rgba;
} ScHudQuad;

/* Populate a realistic 1v1 mock HUD snapshot (useful for standalone demos/tests). */
void sc_hud_state_mock(ScHudState *out);

/* Evaluate BT3-style multi-bar HP decomposition (10,000 HP per bar). */
void sc_hud_eval_hp_bar(int32_t hp, int32_t max_hp, ScHudHpEval *out);

/*
 * Generate the complete 2D quad list for the 400x240 top screen.
 * Pure, deterministic, read-only over `state`. Returns number of quads written.
 */
size_t sc_hud_build_quads(const ScHudState *state, ScHudQuad *out_quads, size_t max_quads);

/* Memory budget reporting for Old 3DS diagnostics. */
uint32_t sc_hud_vram_bytes(void);
uint32_t sc_hud_linear_vbo_bytes(void);

#ifdef __3DS__
/* Initialize PICA200 shader and linear VBO for HUD drawing. Returns 1 on success, 0 on failure. */
int sc_hud_init(void);

/* Release HUD VBO and shader (call after unbinding or before C3D_Fini). */
void sc_hud_fini(void);

/* Render HUD quads on top of the current top-screen citro3d render target (no Z-buffer read). */
void sc_hud_draw(const ScHudState *state);
#endif

#endif /* SC_HUD_H */
