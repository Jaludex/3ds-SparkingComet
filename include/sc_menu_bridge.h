#ifndef SPARKING_SC_MENU_BRIDGE_H
#define SPARKING_SC_MENU_BRIDGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Bridge between BT3's decompiled menu overlay (libbt3menu.a) and the 3DS host shell.
 *
 * - Provides weak fallback stubs for menu modes not yet imported (MainMenu, TeamSel,
 *   Dragon History, Tournament, Training, etc.) so future modes plug in automatically.
 * - Populates gSaveData->{charaBits, stageBits, bgmBits} dynamically from cooked
 *   assets on SDMC so CharSel's ChrGrid_Build / StgGrid_ApplyUnlocks natively enable
 *   only implemented fighters/forms/stages and lock the rest without custom UI hacks.
 * - Captures the exact BattleSetup choices written by CharSel_Run before Battle_Main.
 */

typedef struct ScMenuBattleSelection {
    int32_t valid;
    int32_t stage_id;
    int32_t bgm_id;
    int32_t time_limit;
    int32_t announcer;
    int32_t screen_mode;
    int32_t mode;
    int32_t side_ctrl[2];
    int32_t chara[2];
    int32_t costume[2];
    int32_t cpu_level[2];
} ScMenuBattleSelection;

/* Returns 1 if a BT3 progress mode (1..70) is currently implemented and enabled. */
int32_t Sc_MenuModeEnabled(int32_t mode);

/* Configure gProgress so Progress_Main boots directly into the requested mode (38 = DuelMenu). */
void sc_menu_bridge_set_boot_mode(int32_t mode);
void sc_menu_bridge_set_first_run(int enable);
int32_t sc_menu_bridge_get_mode(void);
void sc_menu_bridge_clear_train_session(void);

/* Scan base_sd_dir for cooked fighter_%03d.scmdl and stage_%02d.scstg and update gSaveData bits. */
void sc_menu_bridge_sync_unlocks(const char *base_sd_dir,
                                 uint32_t *out_fighters,
                                 uint32_t *out_stages);

/* Re-apply cached SDMC unlock mask (&=) to gSaveData in O(1) RAM time (0 SD I/O, audio-safe). */
void sc_menu_bridge_apply_cached_unlocks(void);

/* Feed keys_down (SC_3DS_KEY_*) to the Konami Code detector (Up Up Down Down Left Right Left Right B A).
 * Returns 1 on completion and resets the detector. */
void sc_menu_bridge_konami_reset(void);
uint32_t sc_menu_bridge_konami_progress(void);
int  sc_menu_bridge_konami_step(uint32_t keys_down);

/* Trigger Save_UnlockAll(), mask to cooked SD assets, and persist save.bin. */
int  sc_menu_bridge_trigger_unlock_all(const char *base_sd_dir);

/* Load / persist DuelMenu rule preferences (gSaveData + 0x0C34) and 3DS visuals mode to <base_sd_dir>/save/save.bin. */
void sc_menu_bridge_set_save_dir(const char *base_sd_dir);
const char *sc_menu_bridge_get_save_dir(void);
int sc_menu_bridge_save_exists(const char *base_sd_dir);
int sc_menu_bridge_load_save(const char *base_sd_dir);
int sc_menu_bridge_save_prefs(const char *base_sd_dir);
int sc_menu_bridge_force_save(const char *base_sd_dir);

/* Visuals preference: 0 = Auto (High on New 3DS, Perf on Old 3DS), 1 = Perf (O3DS), 2 = High (N3DS). */
uint32_t sc_menu_bridge_get_visuals_pref(void);
void     sc_menu_bridge_set_visuals_pref(uint32_t pref);
int      sc_menu_bridge_resolve_high_visuals(int is_new_3ds);

/* Hooks called from BattleSetup_SetRule / SetSide / SetMember so 3DS knows which cooked assets to load. */
void Sc_OnBattleSetupRule(int32_t screen_mode, int32_t mode, int32_t bgm,
                          int32_t time_limit, int32_t announcer, int32_t stage);
void Sc_OnBattleSetupSide(int32_t side_no, int32_t control);
void Sc_OnBattleSetupMember(int32_t side_no, int32_t idx, int32_t chara,
                            int32_t costume, int32_t cpu_level);

/* Clear / read the captured selection after Progress_Main returns. */
void sc_menu_bridge_clear_selection(void);
void sc_menu_bridge_get_selection(ScMenuBattleSelection *out);

/* Clean up active BT3 menu screen (Title/DuelMenu), bank 2 (SpuHeap), and gMenuArc0..11 on longjmp abort. */
void sc_menu_bridge_cleanup_progress_abort(void);

/* UDS authentic CharSel mode: 0 = offline Duel, 1 = UDS Host (P1 + Stage), 2 = UDS Client (P2 only). */
void sc_menu_bridge_set_uds_charsel_mode(int32_t mode);
int32_t Sc_UdsCharSelMode(void);

/* Curated-pack safety helpers: return stage/chara unchanged if present on SDMC, else first unlocked entry. */
int32_t Sc_MenuClampStage(int32_t stage);
int32_t Sc_MenuClampChara(int32_t chara);

/* Seam invoked by Bracket_SetupBattle when two human entrants meet (future nwm:UDS tournament hook). */
int32_t Sc_TourOnPvpMatchSetup(int32_t tour_id, int32_t round_idx,
                               int32_t chara0, int32_t chara1, int32_t stage_id);

#ifdef __cplusplus
}
#endif

#endif /* SPARKING_SC_MENU_BRIDGE_H */
