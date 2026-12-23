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

int sc_vfx_init(void);
void sc_vfx_free(void);

uint32_t sc_vfx_draw(const C3D_Mtx *mvp_world, const C3D_Mtx *view_world, int u_mvp_loc);

#endif /* SC_VFX_H */
