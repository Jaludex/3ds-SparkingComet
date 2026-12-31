#ifndef MENU_LOGO_H
#define MENU_LOGO_H

#include "menu/overlay_common.h"

/*
 * Boot logo & FirstRun declarations extracted from BT3-Decompiled (include/menu/training.h).
 */

extern s32 File_LoadPartitionNw(s32 pt);
extern s32 File_IsPartitionLoaded(s32 pt);
extern void File_WaitPartitionTimeout(s32 pt);
extern void Load_InitScreen(void);
extern void Load_UpdateScreen(void);
extern void Load_DrawScreen(void);
extern void Load_ReadInput(void);
extern s32 BootCard_Run(s32 section);

typedef struct Logo {
    /* 0x00 */ void *pic;    /* the picture (relocated texture list) */
    /* 0x04 */ s32 unk4;
    /* 0x08 */ s32 flags;    /* LOGO_ */
    /* 0x0C */ s32 frames;   /* frames the picture stays */
    /* 0x10 */ s32 timer;    /* frames since the fade in ended */
    /* 0x14 */ s32 unk14[4];
} Logo; /* 0x24 */

#define LOGO_FADED_IN 1

/* Logo_Show skip modes */
#define LOGO_SKIP_NONE 0
#define LOGO_SKIP_ANY 1      /* confirm / start ends the picture at once, fading twice as fast */
#define LOGO_SKIP_AFTER_60 2 /* the same, but only after 60 frames */

extern Logo *gLogo; /* 0x3B590C */

void Logo_Init(u32 *pack, s32 section, s32 frames);
void Logo_Term(void);
void Logo_Show(u32 *pack, s32 section, s32 frames, s32 fade, s32 skip, s32 inBlack, s32 outBlack, s32 fadeFirst);
void Logo_ShowAll(u32 *pack);
void FirstRun_WaitPartition(s32 pt);
s32 FirstRun_Main(void);
s32 FirstRun_WaitPad(void);

#endif /* MENU_LOGO_H */
