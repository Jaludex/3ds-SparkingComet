#ifndef SPARKING_SC_SCENE_BATTLE_H
#define SPARKING_SC_SCENE_BATTLE_H

#include <stdint.h>

#include "sc_menu.h"

/*
 * Battle scene & interactive loading screen hooks (pad, frame, missing-asset
 * recovery, telemetry, and standalone/capture battle runner).
 */

void sc_scene_battle_missing_hook(int32_t ptid, int32_t flid, const char *rel);

void sc_scene_battle_attach_hooks(void);
void sc_scene_battle_detach_hooks(void);

int  sc_scene_battle_is_loading_active(void);
int  sc_scene_battle_run_standalone(const ScMatchConfig *cfg);

/* BT3 core hooks invoked around Load_RunBlocking(). */
void Sc_LoadingBegin(void);
void Sc_LoadingEnd(void);

#endif /* SPARKING_SC_SCENE_BATTLE_H */
