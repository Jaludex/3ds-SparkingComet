#ifndef SPARKING_SC_RENDERER_H
#define SPARKING_SC_RENDERER_H

#include <3ds.h>
#include <citro3d.h>
#include <stdint.h>

#include "pica_assets.h"

/*
 * PICA200 3D & HUD rendering subsystem (stage passes, skinned fighters,
 * cel-shading toon ramp, native BT3 stencil HUD, fallback portraits, and PPM capture).
 */

int  sc_renderer_init(void);
void sc_renderer_fini(void);
void sc_renderer_set_high_visuals(int enabled);
int  sc_renderer_get_high_visuals(void);

shaderProgram_s *sc_renderer_stage_prog(void);
C3D_AttrInfo    *sc_renderer_stage_attr(void);
int              sc_renderer_stage_u_mvp(void);
const C3D_Mtx   *sc_renderer_bt3_hud_ortho(void);
ScTexPack       *sc_renderer_hud_icons(void);
int              sc_renderer_bt3_hud_ready(void);

u32 sc_renderer_draw_stage_pass(ScStageAsset *stage,
                                const C3D_Mtx *mvp_sky,
                                const C3D_Mtx *mvp_world,
                                const C3D_Mtx *view_world,
                                int blend_only);

u32 sc_renderer_draw_fighter_idle(ScFighterAsset *f, const C3D_Mtx *mvp, float anim_t);
u32 sc_renderer_draw_fighter_live(ScFighterAsset *f, int32_t obj_id, const C3D_Mtx *mvp);
u32 sc_renderer_draw_ground_shadows(const int32_t *obj_ids, int obj_count, const C3D_Mtx *mvp_world);

void sc_renderer_draw_bt3_native_hud(void);
void sc_renderer_draw_hud_portraits(void);

void sc_renderer_capture_top_ppm(u32 frame_idx);
void sc_renderer_capture_bottom_ppm(u32 frame_idx);

#endif /* SPARKING_SC_RENDERER_H */
