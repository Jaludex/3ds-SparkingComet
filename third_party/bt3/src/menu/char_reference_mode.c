#include "common.h"
#include "menu/char_reference.h"

/*
 * Progress_Main handler for Character Reference (mode 60), derived from
 * BT3-Decompiled src/menu/reference_training_mode.c (CC0-1.0).
 *
 * Mode 60: loads archive 9 (file baseFile + 15 = 0x1D0) and runs CharRef_Run(1);
 * returns to the main menu (mode 4) when done.
 */

#define MODE_MAIN_MENU 4
#define MODE_CHAR_REF  60

#define BGM_CHAR_REF 0x10B18

s32 CharRefMode_Main(void) {
    s32 bgm = 0;
    s32 done = 0;
    s32 result = 1;

    if (gMenuArc9 == NULL) {
        gMenuArc9 = File_LoadSync(gProgress->baseFile + 15, NULL, 0);
    }
    do {
        switch (gProgress->mode) {
        case MODE_CHAR_REF:
            if (!bgm) {
                bgm = 1;
                Bgm_Play(BGM_CHAR_REF);
            }
            if (CharRef_Run(1) == 0) {
                Adx_StopAll();
                bgm = 0;
                result = 0;
                gProgress->mode = MODE_MAIN_MENU;
                done = 1;
            }
            break;
        default:
            Adx_StopAll();
            bgm = 0;
            result = 0;
            gProgress->mode = MODE_MAIN_MENU;
            done = 1;
            break;
        }
        sceGsSyncPath(0, 0);
    } while (!done);
    if (gMenuArc9 != NULL) {
        Heap_Free(gMenuArc9);
        gMenuArc9 = NULL;
    }
    return result;
}
