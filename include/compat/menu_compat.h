#ifndef SPARKING_MENU_COMPAT_H
#define SPARKING_MENU_COMPAT_H

/*
 * Compatibility shim for menu overlay sources imported from z3xox/BT3-Decompiled (CC0-1.0)
 * against the existing third_party/bt3 core library symbols.
 */

#include "port_compat.h"

/* Symbol renames introduced in later BT3-Decompiled commits vs. our libbt3core.a snapshot. */
#define TextBox_SetNoFlush  TextBox_SetUnk80
#define TextBox_SetAlign    TextBox_SetUnk50
#define TextBox_SetClip     TextBox_SetRect
#define TextBox_SetOffset   TextBox_SetUnkC
#define MsgWin_SetSpacing   MsgWin_SetBoxParam
#define ChrTbl_GetItemSlots ChrTbl_GetLevel
#define camDistMode         unk1694
#define camShakeOff         unk1698

/* Feature gate queried by DuelMenu to keep unimplemented modes as clean no-ops. */
extern s32 Sc_MenuModeEnabled(s32 mode);

#endif /* SPARKING_MENU_COMPAT_H */
