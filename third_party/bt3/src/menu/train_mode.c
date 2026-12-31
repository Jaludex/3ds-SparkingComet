#include "common.h"
#include "menu/char_reference.h"

/*
 * Progress_Main handler for Ultimate Training (modes 44..45), derived from
 * BT3-Decompiled src/menu/reference_training_mode.c (CC0-1.0).
 *
 * Mode 44: training lesson & class selector (Train_Run, archive 6 = baseFile + 13).
 * Mode 45: Free Training character/stage select (CharSel_Run(2)).
 *
 * Old 3DS optimization: release the 3.44 MiB gMenuArc6 before entering CharSel_Run(2)
 * so both archives never sit in the 20 MiB BT3 heap simultaneously; reload on return.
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

    do {
        switch (gProgress->mode) {
        case MODE_TRAIN_MENU:
            if (gMenuArc6 == NULL) {
                gMenuArc6 = File_LoadSync(gProgress->baseFile + 13, NULL, 0);
            }
            Bgm_Play(BGM_TRAIN);
            r = Train_Run(1);
            if (r != 0) {
                if (r != 1) {
                    if (r == MODE_TRAIN_SELECT) {
                        gProgress->mode = r;
#ifdef __3DS__
                        /* Free 3.44 MiB training archive before loading CharSel (Old 3DS heap headroom). */
                        if (gMenuArc6 != NULL) {
                            Heap_Free(gMenuArc6);
                            gMenuArc6 = NULL;
                        }
#endif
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
