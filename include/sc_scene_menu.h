#ifndef SPARKING_SC_SCENE_MENU_H
#define SPARKING_SC_SCENE_MENU_H

#include "sc_menu.h"
#include "sc_uds.h"

/*
 * Top-level game scenes: authentic BT3 Menu <-> Battle state machine,
 * Local Wireless (nwm:UDS) 2P lobby, and Phase 1 showcase fallback.
 */

int  sc_scene_uds_lobby_run(ScMatchConfig *out_cfg, ScNetHandshake *out_hs);
void sc_scene_game_loop_run(void);
void sc_scene_showcase_run(void);

#endif /* SPARKING_SC_SCENE_MENU_H */
