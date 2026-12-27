#include "sc_hud.h"

#include <string.h>

#ifdef __3DS__
#include <3ds.h>
#include <citro3d.h>
#include "hud_2d_shbin.h"
#endif

typedef struct ScHudVertex {
    float x;
    float y;
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint8_t a;
} ScHudVertex;

_Static_assert(sizeof(ScHudVertex) == 12u, "ScHudVertex must be 12 bytes, 4-byte aligned");

// ---- Color palette (BT3-inspired high-contrast HUD colors) ----

static const uint32_t k_hp_bar_colors[6] = {
    SC_HUD_RGBA(224u,  44u,  40u, 255u), // Bar 0 (last): Red
    SC_HUD_RGBA(240u, 132u,  28u, 255u), // Bar 1: Orange
    SC_HUD_RGBA(244u, 212u,  44u, 255u), // Bar 2: Yellow
    SC_HUD_RGBA( 56u, 208u,  84u, 255u), // Bar 3: Green
    SC_HUD_RGBA( 48u, 160u, 240u, 255u), // Bar 4: Blue
    SC_HUD_RGBA(168u,  88u, 240u, 255u), // Bar 5+: Violet
};

static const uint32_t k_col_bg_panel  = SC_HUD_RGBA( 10u,  14u,  28u, 232u);
static const uint32_t k_col_track     = SC_HUD_RGBA( 22u,  28u,  46u, 255u);
static const uint32_t k_col_border    = SC_HUD_RGBA(210u, 224u, 244u, 255u);
static const uint32_t k_col_gold_rim  = SC_HUD_RGBA(244u, 192u,  44u, 255u);
static const uint32_t k_col_shine     = SC_HUD_RGBA(255u, 255u, 255u,  96u);
static const uint32_t k_col_shade     = SC_HUD_RGBA(  0u,   0u,   0u,  72u);
static const uint32_t k_col_ki_normal = SC_HUD_RGBA( 36u, 184u, 255u, 255u);
static const uint32_t k_col_ki_max    = SC_HUD_RGBA(255u, 188u,  24u, 255u);
static const uint32_t k_col_blast_on  = SC_HUD_RGBA(255u, 224u,  64u, 255u);
static const uint32_t k_col_blast_off = SC_HUD_RGBA( 54u,  64u,  86u, 255u);
static const uint32_t k_col_blast_chg = SC_HUD_RGBA( 64u, 220u, 255u, 255u);
static const uint32_t k_col_timer_txt = SC_HUD_RGBA(250u, 252u, 255u, 255u);
static const uint32_t k_col_timer_low = SC_HUD_RGBA(255u,  68u,  56u, 255u);
static const uint32_t k_col_combo_txt = SC_HUD_RGBA(255u, 212u,  48u, 255u);
static const uint32_t k_col_p1_emblem = SC_HUD_RGBA(244u, 124u,  28u, 255u);
static const uint32_t k_col_p2_emblem = SC_HUD_RGBA( 56u, 140u, 244u, 255u);

// ---- Quad emitter helper ----

typedef struct QuadBuilder {
    ScHudQuad *buf;
    size_t cap;
    size_t count;
} QuadBuilder;

static void qb_push(QuadBuilder *qb, float x, float y, float w, float h, uint32_t rgba) {
    if (qb->count >= qb->cap || w <= 0.0f || h <= 0.0f) {
        return;
    }
    ScHudQuad *q = &qb->buf[qb->count++];
    q->x = x;
    q->y = y;
    q->w = w;
    q->h = h;
    q->rgba = rgba;
}

// 7-segment bitmask: bit0=top, bit1=top-right, bit2=bot-right, bit3=bot,
// bit4=bot-left, bit5=top-left, bit6=mid.
static uint8_t seven_seg_mask(char ch) {
    switch (ch) {
    case '0': return 0x3Fu;
    case '1': return 0x06u;
    case '2': return 0x5Bu;
    case '3': return 0x4Fu;
    case '4': return 0x66u;
    case '5': return 0x6Du;
    case '6': return 0x7Du;
    case '7': return 0x07u;
    case '8': return 0x7Fu;
    case '9': return 0x6Fu;
    case '-': return 0x40u;
    default:  return 0x00u;
    }
}

static void qb_push_digit(QuadBuilder *qb, float x, float y, float w, float h, float t,
                          char ch, uint32_t rgba) {
    uint8_t m = seven_seg_mask(ch);
    float mid_y = y + (h - t) * 0.5f;
    float half_h = (h - 3.0f * t) * 0.5f;
    if (half_h < 1.0f) {
        half_h = 1.0f;
    }
    if (m & 0x01u) qb_push(qb, x + t, y, w - 2.0f * t, t, rgba);
    if (m & 0x02u) qb_push(qb, x + w - t, y + t, t, half_h, rgba);
    if (m & 0x04u) qb_push(qb, x + w - t, mid_y + t, t, half_h, rgba);
    if (m & 0x08u) qb_push(qb, x + t, y + h - t, w - 2.0f * t, t, rgba);
    if (m & 0x10u) qb_push(qb, x, mid_y + t, t, half_h, rgba);
    if (m & 0x20u) qb_push(qb, x, y + t, t, half_h, rgba);
    if (m & 0x40u) qb_push(qb, x + t, mid_y, w - 2.0f * t, t, rgba);
}

static void qb_push_number(QuadBuilder *qb, float x, float y, float digit_w, float digit_h,
                           float thick, float gap, uint32_t value, int min_digits, uint32_t rgba) {
    char digits[8];
    int len = 0;
    do {
        digits[len++] = (char)('0' + (value % 10u));
        value /= 10u;
    } while (value > 0u && len < 7);
    while (len < min_digits && len < 7) {
        digits[len++] = '0';
    }
    for (int i = 0; i < len; ++i) {
        char ch = digits[len - 1 - i];
        qb_push_digit(qb, x + (float)i * (digit_w + gap), y, digit_w, digit_h, thick, ch, rgba);
    }
}

// ---- Public pure logic ----

void sc_hud_state_mock(ScHudState *out) {
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->visible = 1u;
    out->timer_seconds = 180;
    out->infinite_time = 0u;

    out->fighters[0].hp = 34500;
    out->fighters[0].max_hp = 40000;
    out->fighters[0].ki = 38000;
    out->fighters[0].max_ki = 50000;
    out->fighters[0].blast_stock = 3u;
    out->fighters[0].max_blast_stock = 5u;
    out->fighters[0].blast_gauge_pct = 65u;
    out->fighters[0].max_power = 0u;
    out->fighters[0].combo_hits = 7u;
    out->fighters[0].combo_damage = 4820u;

    out->fighters[1].hp = 17190;
    out->fighters[1].max_hp = 40000;
    out->fighters[1].ki = 50000;
    out->fighters[1].max_ki = 50000;
    out->fighters[1].blast_stock = 2u;
    out->fighters[1].max_blast_stock = 5u;
    out->fighters[1].blast_gauge_pct = 20u;
    out->fighters[1].max_power = 1u;
    out->fighters[1].combo_hits = 0u;
    out->fighters[1].combo_damage = 0u;
}

void sc_hud_eval_hp_bar(int32_t hp, int32_t max_hp, ScHudHpEval *out) {
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    if (max_hp <= 0) {
        max_hp = SC_HUD_HP_PER_BAR;
    }
    if (hp <= 0) {
        out->active_bar_index = 0u;
        out->remaining_bars = 0u;
        out->fill_ratio = 0.0f;
        out->active_color = k_hp_bar_colors[0];
        out->under_color = k_col_track;
        return;
    }
    if (hp > max_hp) {
        hp = max_hp;
    }

    // Each BT3 health bar holds 10,000 HP.
    // Example: 10,000 -> bar 0 full (ratio 1.0); 10,001 -> bar 1 (ratio 0.0001) over bar 0.
    uint32_t bar_idx = (uint32_t)((hp - 1) / SC_HUD_HP_PER_BAR);
    int32_t rem = hp - (int32_t)(bar_idx * (uint32_t)SC_HUD_HP_PER_BAR);
    float ratio = (float)rem / (float)SC_HUD_HP_PER_BAR;
    if (ratio < 0.0f) ratio = 0.0f;
    if (ratio > 1.0f) ratio = 1.0f;

    uint32_t color_idx = bar_idx < 6u ? bar_idx : 5u;
    out->active_bar_index = bar_idx;
    out->remaining_bars = bar_idx;
    out->fill_ratio = ratio;
    out->active_color = k_hp_bar_colors[color_idx];
    if (bar_idx > 0u) {
        uint32_t under_idx = (bar_idx - 1u) < 6u ? (bar_idx - 1u) : 5u;
        out->under_color = k_hp_bar_colors[under_idx];
    } else {
        out->under_color = k_col_track;
    }
}

static void emit_fighter_hud(QuadBuilder *qb, const ScHudFighterState *f, int is_right) {
    // Authentic BT3-proportioned layout on 400x240 top screen:
    // P1 Portrait: [6..52] (46x24 horizontal eye-strip), P1 Bars: [56..176] (w=120)
    // Timer badge: [180..220] (w=40)
    // P2 Bars:     [224..344] (w=120), P2 Portrait: [348..394] (46x24)
    const float port_w = 46.0f;
    const float port_h = 24.0f;
    const float port_x = is_right ? (400.0f - 6.0f - port_w) : 6.0f;
    const float port_y = 6.0f;

    const float bar_w = 120.0f;
    const float bar_x = is_right ? (port_x - 4.0f - bar_w) : (port_x + port_w + 4.0f);
    const float hp_y = 8.0f;
    const float hp_h = 9.0f;

    // 0. BT3 corner horizontal portrait frame (authentic 64x32 BT3 eye-strip drawn over this box on 3DS)
    uint32_t rim_col = f->max_power ? k_col_ki_max : k_col_gold_rim;
    uint32_t emb_col = is_right ? k_col_p2_emblem : k_col_p1_emblem;
    qb_push(qb, port_x - 2.0f, port_y - 2.0f, port_w + 4.0f, port_h + 4.0f, k_col_bg_panel);
    qb_push(qb, port_x - 1.0f, port_y - 1.0f, port_w + 2.0f, port_h + 2.0f, rim_col);
    qb_push(qb, port_x, port_y, port_w, port_h, k_col_bg_panel);
    // Subtle corner accent (covered when real BT3 portrait texture is bound)
    qb_push(qb, port_x + 2.0f, port_y + 2.0f, port_w - 4.0f, 2.0f, emb_col);

    // Compact BT3 Blast Stock counter + recharge strip tucked directly below portrait
    uint32_t max_bs = f->max_blast_stock;
    if (max_bs == 0u) max_bs = 5u;
    if (max_bs > SC_HUD_MAX_BLAST) max_bs = SC_HUD_MAX_BLAST;
    uint32_t cur_bs = f->blast_stock <= max_bs ? f->blast_stock : max_bs;

    const float bsn_y = port_y + port_h + 3.0f;
    qb_push(qb, port_x - 1.0f, bsn_y - 1.0f, port_w + 2.0f, 14.0f, rim_col);
    qb_push(qb, port_x, bsn_y, port_w, 12.0f, k_col_bg_panel);
    float num_x = is_right ? (port_x + port_w - 11.0f) : (port_x + 4.0f);
    qb_push_digit(qb, num_x, bsn_y + 2.0f, 7.0f, 8.0f, 1.5f,
                  (char)('0' + (cur_bs % 10u)),
                  cur_bs > 0u ? k_col_blast_on : k_col_blast_off);
    // Integrated Blast Stock recharge gauge inside the badge
    uint32_t pct = f->blast_gauge_pct > 100u ? 100u : (uint32_t)f->blast_gauge_pct;
    float rbar_w = 27.0f;
    float rbar_x = is_right ? (port_x + 3.0f) : (port_x + 15.0f);
    qb_push(qb, rbar_x, bsn_y + 4.0f, rbar_w, 4.0f, k_col_track);
    if (pct > 0u) {
        float fw = rbar_w * ((float)pct / 100.0f);
        float fx = is_right ? (rbar_x + rbar_w - fw) : rbar_x;
        qb_push(qb, fx, bsn_y + 4.0f, fw, 4.0f, k_col_blast_chg);
    }

    // 1. BT3 HP bar (metallic bezel + multi-bar stack + top gloss & bottom bevel)
    qb_push(qb, bar_x - 2.0f, hp_y - 2.0f, bar_w + 4.0f, hp_h + 4.0f, k_col_bg_panel);
    qb_push(qb, bar_x - 1.0f, hp_y - 1.0f, bar_w + 2.0f, hp_h + 2.0f, k_col_border);

    ScHudHpEval hp_eval;
    sc_hud_eval_hp_bar(f->hp, f->max_hp, &hp_eval);
    qb_push(qb, bar_x, hp_y, bar_w, hp_h, hp_eval.under_color);

    float hp_fill_w = bar_w * hp_eval.fill_ratio;
    if (hp_fill_w > 0.0f) {
        float fx = is_right ? (bar_x + bar_w - hp_fill_w) : bar_x;
        qb_push(qb, fx, hp_y, hp_fill_w, hp_h, hp_eval.active_color);
        qb_push(qb, fx, hp_y, hp_fill_w, 2.0f, k_col_shine);
        qb_push(qb, fx, hp_y + hp_h - 2.0f, hp_fill_w, 2.0f, k_col_shade);
    }

    // Remaining extra health bar pips right under HP bar
    uint32_t pips = hp_eval.remaining_bars < 6u ? hp_eval.remaining_bars : 6u;
    for (uint32_t i = 0u; i < pips; ++i) {
        float pw = 11.0f;
        float gap = 2.0f;
        float px = is_right
            ? (bar_x + bar_w - pw - (float)i * (pw + gap))
            : (bar_x + (float)i * (pw + gap));
        uint32_t c_idx = i < 6u ? i : 5u;
        qb_push(qb, px - 0.5f, hp_y + hp_h + 1.5f, pw + 1.0f, 3.5f, k_col_bg_panel);
        qb_push(qb, px, hp_y + hp_h + 2.0f, pw, 2.5f, k_hp_bar_colors[c_idx]);
    }

    // 2. BT3 5-segment Ki gauge directly below HP pips
    const float ki_y = 24.0f;
    const float ki_h = 6.0f;
    const float ki_w = 112.0f;
    const float ki_x = is_right ? (bar_x + bar_w - ki_w) : bar_x;

    qb_push(qb, ki_x - 2.0f, ki_y - 1.5f, ki_w + 4.0f, ki_h + 3.0f, k_col_bg_panel);
    qb_push(qb, ki_x - 1.0f, ki_y - 1.0f, ki_w + 2.0f, ki_h + 2.0f,
            f->max_power ? k_col_ki_max : k_col_border);
    qb_push(qb, ki_x, ki_y, ki_w, ki_h, k_col_track);

    float ki_ratio = 0.0f;
    if (f->max_ki > 0 && f->ki > 0) {
        ki_ratio = (float)f->ki / (float)f->max_ki;
        if (ki_ratio > 1.0f) ki_ratio = 1.0f;
    }
    float ki_fill_w = ki_w * ki_ratio;
    if (ki_fill_w > 0.0f) {
        float kx = is_right ? (ki_x + ki_w - ki_fill_w) : ki_x;
        uint32_t ki_col = f->max_power ? k_col_ki_max : k_col_ki_normal;
        qb_push(qb, kx, ki_y, ki_fill_w, ki_h, ki_col);
        qb_push(qb, kx, ki_y, ki_fill_w, 2.0f, k_col_shine);
    }
    for (int s = 1; s < 5; ++s) {
        float tx = ki_x + (ki_w * (float)s) * 0.2f;
        qb_push(qb, tx, ki_y, 1.0f, ki_h, k_col_bg_panel);
    }

    // 3. BT3 side Combo counter (hits + damage)
    if (f->combo_hits >= 2u) {
        uint32_t hits = f->combo_hits > 999u ? 999u : (uint32_t)f->combo_hits;
        float cx = is_right ? 336.0f : 12.0f;
        float cy = 68.0f;
        qb_push(qb, cx - 4.0f, cy - 4.0f, 54.0f, 26.0f, k_col_bg_panel);
        qb_push(qb, cx - 4.0f, cy - 4.0f, 54.0f, 1.5f, k_col_gold_rim);
        qb_push(qb, cx - 4.0f, cy + 20.0f, 54.0f, 2.0f, k_col_gold_rim);
        qb_push_number(qb, cx, cy, 10.0f, 18.0f, 2.0f, 3.0f, hits, 2, k_col_combo_txt);
    }
}

static void emit_timer(QuadBuilder *qb, const ScHudState *state) {
    const float tx = 180.0f;
    const float ty = 8.0f;
    const float tw = 40.0f;
    const float th = 22.0f;

    qb_push(qb, tx - 1.0f, ty - 1.0f, tw + 2.0f, th + 2.0f, k_col_gold_rim);
    qb_push(qb, tx, ty, tw, th, k_col_bg_panel);

    if (state->infinite_time) {
        qb_push_digit(qb, tx + 8.0f, ty + 3.0f, 9.0f, 16.0f, 2.0f, '-', k_col_timer_txt);
        qb_push_digit(qb, tx + 22.0f, ty + 3.0f, 9.0f, 16.0f, 2.0f, '-', k_col_timer_txt);
        return;
    }

    int32_t secs = state->timer_seconds;
    if (secs < 0) secs = 0;
    if (secs > 999) secs = 999;
    uint32_t col = secs <= 15 ? k_col_timer_low : k_col_timer_txt;

    if (secs >= 100) {
        qb_push_number(qb, tx + 4.0f, ty + 3.0f, 8.0f, 16.0f, 2.0f, 3.0f, (uint32_t)secs, 3, col);
    } else {
        qb_push_number(qb, tx + 9.0f, ty + 3.0f, 9.0f, 16.0f, 2.0f, 4.0f, (uint32_t)secs, 2, col);
    }
}

size_t sc_hud_build_quads(const ScHudState *state, ScHudQuad *out_quads, size_t max_quads) {
    if (state == NULL || out_quads == NULL || max_quads == 0u || !state->visible) {
        return 0u;
    }
    QuadBuilder qb = { out_quads, max_quads, 0u };
    emit_fighter_hud(&qb, &state->fighters[0], 0);
    emit_fighter_hud(&qb, &state->fighters[1], 1);
    emit_timer(&qb, state);
    return qb.count;
}

uint32_t sc_hud_vram_bytes(void) {
    return 0u; // Pure solid-colored quads: zero texture VRAM consumption.
}

uint32_t sc_hud_linear_vbo_bytes(void) {
    return (uint32_t)(SC_HUD_MAX_QUADS * SC_HUD_VERTS_PER_QUAD * sizeof(ScHudVertex));
}

// ---- Nintendo 3DS citro3d backend ----

#ifdef __3DS__

static DVLB_s *g_hud_dvlb = NULL;
static shaderProgram_s g_hud_prog;
static int g_hud_u_ortho = -1;
static C3D_Mtx g_hud_ortho;
static C3D_AttrInfo g_hud_attr;
static ScHudVertex *g_hud_vbo = NULL;
static int g_hud_ready = 0;

int sc_hud_init(void) {
    if (g_hud_ready) {
        return 1;
    }
    g_hud_dvlb = DVLB_ParseFile((u32 *)hud_2d_shbin, hud_2d_shbin_size);
    if (g_hud_dvlb == NULL) {
        return 0;
    }
    g_hud_vbo = (ScHudVertex *)linearAlloc(sc_hud_linear_vbo_bytes());
    if (g_hud_vbo == NULL) {
        DVLB_Free(g_hud_dvlb);
        g_hud_dvlb = NULL;
        return 0;
    }

    shaderProgramInit(&g_hud_prog);
    shaderProgramSetVsh(&g_hud_prog, &g_hud_dvlb->DVLE[0]);
    g_hud_u_ortho = shaderInstanceGetUniformLocation(g_hud_prog.vertexShader, "ortho");

    // Physical 3DS top screen is rotated 90 deg; Mtx_OrthoTilt handles screen orientation.
    Mtx_OrthoTilt(&g_hud_ortho, 0.0f, (float)SC_HUD_SCREEN_W,
                  (float)SC_HUD_SCREEN_H, 0.0f, -1.0f, 1.0f, false);

    AttrInfo_Init(&g_hud_attr);
    AttrInfo_AddLoader(&g_hud_attr, 0, GPU_FLOAT, 2);         // v0: screen xy
    AttrInfo_AddLoader(&g_hud_attr, 1, GPU_UNSIGNED_BYTE, 4); // v1: rgba

    g_hud_ready = 1;
    return 1;
}

void sc_hud_fini(void) {
    if (!g_hud_ready) {
        return;
    }
    if (g_hud_vbo != NULL) {
        linearFree(g_hud_vbo);
        g_hud_vbo = NULL;
    }
    if (g_hud_dvlb != NULL) {
        shaderProgramFree(&g_hud_prog);
        DVLB_Free(g_hud_dvlb);
        g_hud_dvlb = NULL;
    }
    g_hud_ready = 0;
}

static void write_vertex(ScHudVertex *v, float x, float y, uint32_t rgba) {
    v->x = x;
    v->y = y;
    v->r = (uint8_t)(rgba & 0xFFu);
    v->g = (uint8_t)((rgba >> 8u) & 0xFFu);
    v->b = (uint8_t)((rgba >> 16u) & 0xFFu);
    v->a = (uint8_t)((rgba >> 24u) & 0xFFu);
}

void sc_hud_draw(const ScHudState *state) {
    if (!g_hud_ready || state == NULL || !state->visible) {
        return;
    }

    ScHudQuad quads[SC_HUD_MAX_QUADS];
    size_t nquads = sc_hud_build_quads(state, quads, SC_HUD_MAX_QUADS);
    if (nquads == 0u) {
        return;
    }

    size_t nverts = nquads * SC_HUD_VERTS_PER_QUAD;
    for (size_t i = 0u; i < nquads; ++i) {
        const ScHudQuad *q = &quads[i];
        float x0 = q->x;
        float y0 = q->y;
        float x1 = q->x + q->w;
        float y1 = q->y + q->h;
        ScHudVertex *dst = &g_hud_vbo[i * SC_HUD_VERTS_PER_QUAD];

        write_vertex(&dst[0], x0, y0, q->rgba);
        write_vertex(&dst[1], x0, y1, q->rgba);
        write_vertex(&dst[2], x1, y0, q->rgba);
        write_vertex(&dst[3], x1, y0, q->rgba);
        write_vertex(&dst[4], x0, y1, q->rgba);
        write_vertex(&dst[5], x1, y1, q->rgba);
    }

    // Mandatory PICA200 cache coherency before GPU reads linearAlloc VBO.
    GSPGPU_FlushDataCache(g_hud_vbo, (u32)(nverts * sizeof(ScHudVertex)));

    C3D_BindProgram(&g_hud_prog);
    C3D_SetAttrInfo(&g_hud_attr);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_hud_u_ortho, &g_hud_ortho);

    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
    C3D_CullFace(GPU_CULL_NONE);

    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_PRIMARY_COLOR, 0, 0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);

    C3D_BufInfo *buf = C3D_GetBufInfo();
    BufInfo_Init(buf);
    BufInfo_Add(buf, g_hud_vbo, sizeof(ScHudVertex), 2, 0x10);
    C3D_DrawArrays(GPU_TRIANGLES, 0, (int)nverts);
}

#endif /* __3DS__ */
