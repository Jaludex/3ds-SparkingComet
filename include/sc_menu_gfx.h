#ifndef SPARKING_SC_MENU_GFX_H
#define SPARKING_SC_MENU_GFX_H

#include <stdint.h>

#ifdef __3DS__
#include <citro3d.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Universal PICA200 2D renderer for BT3 decompiled menus (Flash, Sprite, Font, ColorFade).
 *
 * Bridges the four 2D GS submission paths used across all DBZP.BIN menu screens:
 *   1. FlashDraw_Quad        (sys/gfxm_c.c)  — SWF-like animated clips, plates, masks
 *   2. Sprite_DrawPicture/List (sys/sprite.c) — 512x448 backdrops & sprite strips
 *   3. Font_PutSprite        (battle/col_c.c) — MsgWin, TextBox, Dialog, names
 *   4. ColorFade_Draw        (sys/color_fade.c) — screen fades
 *
 * Decodes PS2 GS TexEntry pixels + CLUT on demand into a dynamic RGBA4444 C3D_Tex LRU
 * cache, and frees 100% of cached menu VRAM/FCRAM before Battle_Main() starts.
 */

#ifdef __3DS__
int  sc_menu_gfx_init(shaderProgram_s *stage_prog, int u_mvp_loc, int u_tint_loc);
void sc_menu_gfx_fini(void);

/* Enable/disable menu capture hooks (enabled during Progress_Main, Loading, and Battle 2D overlay). */
void sc_menu_gfx_set_active(int active);
int  sc_menu_gfx_is_active(void);
void sc_menu_gfx_set_fcram_cap(uint32_t max_bytes);
void sc_menu_gfx_set_vram_cap(uint32_t max_bytes);
void sc_menu_gfx_set_vfx_max_dim(uint32_t max_dim);
C3D_Tex *sc_menu_gfx_get_vfx_tex(const void *pix_entry, const void *clut_entry,
                                 uint32_t csa_override, int use_csa_override);
C3D_Tex *sc_menu_gfx_get_vfx_tex_ex(const void *pix_entry, const void *clut_entry,
                                    uint32_t max_dim, int scale_rgb);
/* Bind cooked 3DS FontIcon pack (hud_icons.sctex). menu_mode=1 remaps icons to 3DS menu controls
 * (A=Cross, B=Triangle, X=Square, Y=Circle, L=L1); menu_mode=0 uses combat mapping for Skill List
 * and menu mapping for the bottom navigation footer (y >= 395). */
void sc_menu_gfx_set_font_icons(void *tex_pack, int menu_mode);

/* Reset per-frame draw lists at start of a menu frame, render to target (or overlay), and clear cache. */
void sc_menu_gfx_begin_frame(void);
void sc_menu_gfx_render(C3D_RenderTarget *target);
void sc_menu_gfx_render_overlay(void);
void sc_menu_gfx_clear_cache(void);
void sc_menu_gfx_get_stats(uint32_t *cache_entries, uint32_t *vram_bytes,
                           uint32_t *fcram_bytes, uint32_t *last_quads);
#endif

/* ---- Hooks invoked from third_party/bt3/src/{sys,battle} when menu mode is active ---- */

void Sc_MenuTexUploadPixelsHook(const void *tex_entry, int32_t tbp);
void Sc_MenuTexUploadClutHook(const void *tex_entry, int32_t cbp);
void Sc_MenuScissorHook(int32_t x0, int32_t y0, int32_t x1, int32_t y1);
int32_t Sc_MenuFlashQuadHook(const void *flash_tex, const void *flash_quad);
int32_t Sc_MenuSpritePictureHook(const void *sprite_res, int32_t x, int32_t y, int32_t alpha);
int32_t Sc_MenuSpriteListHook(const void *sprite_res, int32_t x, int32_t y, const void *load_list);
int32_t Sc_MenuBtlSpriteHook(const void *pix_entry, const void *clut_entry,
                             int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                             int32_t u0, int32_t v0, int32_t u1, int32_t v1,
                             uint32_t rgba);
int32_t Sc_MenuFontSpriteHook(int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                              int32_t u0, int32_t v0, int32_t u1, int32_t v1,
                              uint32_t rgba, uint64_t tex0);
int32_t Sc_MenuFontIconHook(int32_t icon_tex, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                            int32_t u0, int32_t v0, int32_t u1, int32_t v1,
                            uint32_t rgba);
int32_t Sc_MenuColorFadeHook(int32_t r, int32_t g, int32_t b, int32_t a);

#ifdef __cplusplus
}
#endif

#endif /* SPARKING_SC_MENU_GFX_H */
