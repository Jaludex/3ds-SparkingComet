#include "common.h"
#include "menu/char_reference.h"

/*
 * Progress_Main handler for Ultimate Training (modes 44..45), derived from
 * BT3-Decompiled src/menu/reference_training_mode.c (CC0-1.0).
 *
 * Mode 44: training lesson & class selector (Train_Run, archive 6 = baseFile + 13).
 * Mode 45: Free Training character/stage select (CharSel_Run(2), section 2 of gMenuArc6).
 *
 * Note: CharSel_Run(2) reads its pack directly from gMenuArc6 (NOT gMenuArc5), so
 * gMenuArc6 must stay loaded across modes 44 and 45 and is freed once TrainMode_Main exits.
 */

extern s32 Train_Run(s32 section);
extern s32 CharSel_Run(s32 kind);

#define MODE_MAIN_MENU    4
#define MODE_TRAIN_MENU   44
#define MODE_TRAIN_SELECT 45

#define BGM_TRAIN 0x10B1A

s32 TrainMode_Main(void) {
    s32 done = 0;
    s32 result = 1;
    s32 r;

    if (gMenuArc6 == NULL) {
        gMenuArc6 = File_LoadSync(gProgress->baseFile + 13, NULL, 0);
    }
    do {
        switch (gProgress->mode) {
        case MODE_TRAIN_MENU:
            Bgm_Play(BGM_TRAIN);
            r = Train_Run(1);
            if (r != 0) {
                if (r != 1) {
                    if (r == MODE_TRAIN_SELECT) {
                        gProgress->mode = r;
                    }
                } else {
                    done = 1;
                }
                Adx_StopAll();
            } else {
                Adx_StopAll();
                result = 0;
                gProgress->mode = MODE_MAIN_MENU;
                done = 1;
            }
            break;
        case MODE_TRAIN_SELECT:
            if (CharSel_Run(2)) {
                Adx_StopAll();
                done = 1;
            } else {
                Adx_StopAll();
                gProgress->mode = MODE_TRAIN_MENU;
            }
            break;
        default:
            Adx_StopAll();
            result = 0;
            gProgress->mode = MODE_MAIN_MENU;
            done = 1;
            break;
        }
        sceGsSyncPath(0, 0);
    } while (!done);
    if (gMenuArc6 != NULL) {
        Heap_Free(gMenuArc6);
        gMenuArc6 = NULL;
    }
    return result;
}
