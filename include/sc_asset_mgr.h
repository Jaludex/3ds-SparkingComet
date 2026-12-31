#ifndef SPARKING_SC_ASSET_MGR_H
#define SPARKING_SC_ASSET_MGR_H

#include <stdint.h>

#include "bt3_platform.h"
#include "pica_assets.h"
#include "sc_audio.h"
#include "sc_menu.h"

/*
 * Combat & menu asset manager: owns stage/fighter/transform/partner models,
 * portrait texture packs, PCM16/ADPCM SFX & voice banks, and O(1) in-battle hotswaps.
 */

int  sc_assets_init_audio(void);
void sc_assets_fini_all(void);

int  sc_assets_load_match(const ScMatchConfig *cfg);
void sc_assets_unload_combat_for_menu(void);
void sc_assets_reset_match_tracking(void);
void sc_assets_hotswap_tick(int32_t oid0, int32_t oid1);
int32_t sc_assets_default_transform_target(int32_t chara_id);

/* Audio hooks & tick */
void    sc_assets_battle_snd_hook(int32_t mask, uint32_t id, uint32_t volume, uint32_t pan,
                                  int32_t handle, int32_t loop);
void    sc_assets_menu_snd_hook(int32_t mask, uint32_t id, uint32_t volume, uint32_t pan,
                                int32_t handle, int32_t loop);
void    sc_assets_snd_ctrl_hook(ScSndCtrlOp op, int32_t arg0, int32_t arg1);
int32_t sc_assets_adx_hook(ScAdxOp op, uint32_t slot, uint32_t global_fid,
                           int32_t arg0, int32_t arg1);
void    sc_assets_audio_tick(void);
void    sc_assets_audio_stop_all(void);
int     sc_assets_audio_ok(void);
const ScAudioSystem *sc_assets_audio_sys(void);

/* Read/write accessors for renderer and battle/showcase scenes */
ScStageAsset   *sc_assets_stage(void);
int32_t         sc_assets_stage_id(void);
ScFighterAsset *sc_assets_fighter(int side);
int32_t         sc_assets_loaded_chara(int side);
ScFighterAsset *sc_assets_partner_fighter(int32_t *out_oid, int32_t *out_chara);
uint32_t        sc_assets_aux_count(void);
ScFighterAsset *sc_assets_aux(uint32_t idx, int32_t *out_oid);
C3D_Tex        *sc_assets_find_portrait_tex(int side, int is_sub);
void            sc_assets_get_vram_totals(uint32_t *out_vram_kb, uint32_t *out_spill_kb);

/* BT3 core hook invoked when a team-switch partner object attaches mid-battle. */
void Sc_OnPartnerAttach(int32_t side, int32_t chara, int32_t costume, int32_t obj_id);

/* BT3 core hook invoked when BtlChange_RequestChara queues a transform/switch (~1s before swap). */
void Sc_OnTransformPrefetch(int32_t side, int32_t chara, int32_t costume);

#endif /* SPARKING_SC_ASSET_MGR_H */
