#ifndef SC_VFX_H
#define SC_VFX_H

#include <3ds.h>
#include <citro3d.h>
#include <stdint.h>

/*
 * Budgeted Old 3DS VFX renderer (Ki blasts, energy beams, fighter auras & sparks).
 * Reads live simulation state from gEftHitList and gEftAuraPool and batches all
 * additive billboards into a single PICA200 draw call using a 2 KiB procedural glow texture.
 */

typedef struct ScVfxStats {
    uint32_t flames_seen;
    uint32_t flames_drawn;
    uint32_t sparks_seen;
    uint32_t sparks_drawn;
    uint32_t spd_drawn;
    uint32_t bolts_drawn;
    uint32_t hits_drawn;
    uint32_t ot_pkts;
    uint32_t ot_tris;
    uint32_t ot_btl_us;
    uint32_t ot_dec_us;
} ScVfxStats;

int sc_vfx_init(void);
void sc_vfx_free(void);
void sc_vfx_set_high_visuals(int enabled);

int sc_vfx_burst_active(void);
void sc_vfx_burst_release_idle(void);
uint32_t sc_vfx_draw_burst(const C3D_Mtx *mvp_world, const C3D_Mtx *view_world, int u_mvp_loc);
uint32_t sc_vfx_draw(const C3D_Mtx *mvp_world, const C3D_Mtx *view_world, int u_mvp_loc);
uint32_t sc_vfx_draw_ot(const C3D_Mtx *ortho, int u_mvp_loc);
void sc_vfx_get_stats(ScVfxStats *out);

#endif /* SC_VFX_H */
