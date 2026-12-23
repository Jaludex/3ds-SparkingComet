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
} ScVfxStats;

int sc_vfx_init(void);
void sc_vfx_free(void);

uint32_t sc_vfx_draw(const C3D_Mtx *mvp_world, const C3D_Mtx *view_world, int u_mvp_loc);
void sc_vfx_get_stats(ScVfxStats *out);

#endif /* SC_VFX_H */
