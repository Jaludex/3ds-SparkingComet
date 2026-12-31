#include "sc_asset_mgr.h"

#include <stdio.h>
#include <string.h>

#include "sc_app_state.h"
#include "sc_vfx.h"

static ScStageAsset   g_stage;
static ScFighterAsset g_fighters[2];
static ScFighterAsset g_tf_cache[2];
static ScFighterAsset g_partner_fighter;

static int32_t g_stage_id = -1;
static int32_t g_tried_stage = -1;
static int32_t g_loaded_chara[2] = { -1, -1 };
static int32_t g_loaded_costume[2] = { -1, -1 };
static int32_t g_tf_chara[2] = { -1, -1 };
static int32_t g_tried_chara[2] = { -1, -1 };

static int32_t g_partner_oid = -1;
static int32_t g_partner_chara = -1;
static int32_t g_pending_partner_oid = -1;
static int32_t g_pending_partner_chara = -1;
static int32_t g_pending_partner_costume = 0;

static int32_t g_pending_voice_chara[2] = { -1, -1 };
static uint8_t g_pending_voice_delay[2] = { 0u, 0u };

static ScTexPack g_portraits[2];
static ScTexPack g_tf_portraits[2];
static ScTexPack g_next_portraits[2];
static int32_t   g_portrait_chara[2] = { -1, -1 };
static int32_t   g_tf_portrait_chara[2] = { -1, -1 };
static int32_t   g_next_portrait_chara[2] = { -1, -1 };

static ScAudioSystem g_audio;
static ScAudioBank   g_sfx_common;
static ScAudioBank   g_sfx_sys;
static ScAudioBank   g_sfx_menu;
static ScAudioBank   g_sfx_stage;
static ScAudioBank   g_sfx_voice[2];
static ScAudioBank   g_tf_voice_cache[2];
static int32_t       g_sfx_stage_id = -1;
static int32_t       g_sfx_voice_id[2] = { -1, -1 };
static int32_t       g_tf_voice_id[2] = { -1, -1 };
static int           g_audio_ok = 0;

int32_t sc_assets_default_transform_target(int32_t chara_id) {
    /* Curated 1-step transform preload (0 ms GPU/audio stall on in-battle transform). */
    switch (chara_id) {
    case 1:   return 2;   /* Goku (Mid) -> Super Saiyan */
    case 29:  return 30;  /* Vegeta (Scouter) -> Great Ape */
    case 39:  return 40;  /* Trunks (Sword) -> Super Saiyan */
    case 91:  return 92;  /* Frieza 1st -> 2nd */
    case 92:  return 93;  /* Frieza 2nd -> 3rd */
    case 93:  return 94;  /* Frieza 3rd -> Final */
    case 94:  return 95;  /* Frieza Final -> Full Power */
    case 107: return 108; /* Cell Perfect -> Super Perfect */
    default:  return -1;
    }
}

int sc_assets_init_audio(void) {
    g_audio_ok = sc_audio_init(&g_audio);
    if (g_audio_ok) {
        (void)sc_audio_bank_load_file(SC_BASE_SD_DIR "/sfx_common.scaud", &g_sfx_common);
        sc_input_draw_boot_loading(40u, "LOADING SYSTEM & MENU SFX...");
        (void)sc_audio_bank_load_file(SC_BASE_SD_DIR "/sfx_sys.scaud", &g_sfx_sys);
        (void)sc_audio_bank_load_file(SC_BASE_SD_DIR "/sfx_menu.scaud", &g_sfx_menu);
        sc_input_draw_boot_loading(46u, "INDEXING VOICE PACK...");
        (void)sc_adx_init(SC_BASE_SD_DIR "/voices_en.scvpk");
        sc_input_draw_boot_loading(51u, "INDEXING BGM PACK...");
        (void)sc_adx_add_pack(SC_BASE_SD_DIR "/bgm.scvpk");
        /* Optional story/menu voice add-on packs (if installed alongside an older voices_en.scvpk). */
        (void)sc_adx_add_pack(SC_BASE_SD_DIR "/voices_story_en.scvpk");
        (void)sc_adx_add_pack(SC_BASE_SD_DIR "/voices_story_btl_en.scvpk");
    }
    return g_audio_ok;
}

static int load_fighter_with_costume(int32_t chara_id, int32_t costume, ScFighterAsset *out) {
    char p_geo[128];
    char p_tex[128];
    if (costume > 0) {
        snprintf(p_geo, sizeof(p_geo), SC_BASE_SD_DIR "/fighter_%03d_c%d.scmdl", (int)chara_id, (int)costume);
        snprintf(p_tex, sizeof(p_tex), SC_BASE_SD_DIR "/fighter_%03d_c%d.sctex", (int)chara_id, (int)costume);
        if (sc_fighter_load(p_geo, p_tex, out)) {
            return 1;
        }
    }
    snprintf(p_geo, sizeof(p_geo), SC_BASE_SD_DIR "/fighter_%03d.scmdl", (int)chara_id);
    snprintf(p_tex, sizeof(p_tex), SC_BASE_SD_DIR "/fighter_%03d.sctex", (int)chara_id);
    return sc_fighter_load(p_geo, p_tex, out);
}

static void load_voice_bank_for_side(int side, int32_t chara_id) {
    if (!g_audio_ok || chara_id < 0 || g_sfx_voice_id[side] == chara_id) {
        return;
    }
    uint32_t side_mask = (side == 0) ? 0x10u : 0x20u;
    if (g_tf_voice_id[side] == chara_id) {
        sc_audio_stop_bank(&g_audio, side_mask);
        ScAudioBank tmp = g_sfx_voice[side];
        int32_t prev_id = g_sfx_voice_id[side];
        g_sfx_voice[side] = g_tf_voice_cache[side];
        g_sfx_voice_id[side] = chara_id;
        g_tf_voice_cache[side] = tmp;
        g_tf_voice_id[side] = prev_id;
        return;
    }
    if (g_sfx_voice[side].loaded && linearSpaceFree() < (1536u << 10)) {
        return;
    }
    char path[128];
    snprintf(path, sizeof(path), SC_BASE_SD_DIR "/sfx_voice_%03d.scaud", (int)chara_id);
    ScAudioBank next_b;
    if (sc_audio_bank_load_file(path, &next_b) == SC_OK) {
        sc_audio_stop_bank(&g_audio, side_mask);
        sc_audio_bank_free(&g_sfx_voice[side]);
        g_sfx_voice[side] = next_b;
        g_sfx_voice_id[side] = chara_id;
    }
}

static void preload_tf_voice_for_side(int side, int32_t tf_chara_id) {
    if (!g_audio_ok || tf_chara_id < 0 || g_tf_voice_id[side] == tf_chara_id ||
        g_sfx_voice_id[side] == tf_chara_id) {
        return;
    }
    if (linearSpaceFree() < (3584u << 10)) {
        return;
    }
    char path[128];
    snprintf(path, sizeof(path), SC_BASE_SD_DIR "/sfx_voice_%03d.scaud", (int)tf_chara_id);
    ScAudioBank next_b;
    if (sc_audio_bank_load_file(path, &next_b) == SC_OK) {
        sc_audio_bank_free(&g_tf_voice_cache[side]);
        g_tf_voice_cache[side] = next_b;
        g_tf_voice_id[side] = tf_chara_id;
    }
}

static void load_portrait_for_side(int side, int32_t chara_id) {
    if (chara_id < 0 || g_portrait_chara[side] == chara_id) {
        return;
    }
    if (g_tf_portrait_chara[side] == chara_id) {
        ScTexPack tmp = g_portraits[side];
        int32_t prev_id = g_portrait_chara[side];
        g_portraits[side] = g_tf_portraits[side];
        g_portrait_chara[side] = chara_id;
        g_tf_portraits[side] = tmp;
        g_tf_portrait_chara[side] = prev_id;
        return;
    }
    char path[128];
    snprintf(path, sizeof(path), SC_BASE_SD_DIR "/portrait_%03d.sctex", (int)chara_id);
    ScTexPack next_p;
    memset(&next_p, 0, sizeof(next_p));
    if (sc_tex_pack_load(path, &next_p)) {
        sc_tex_pack_set_wrap(&next_p, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
        if (g_portrait_chara[side] >= 0) {
            sc_tex_pack_free(&g_portraits[side]);
        }
        g_portraits[side] = next_p;
        g_portrait_chara[side] = chara_id;
    }
}

static void preload_tf_portrait_for_side(int side, int32_t tf_chara_id) {
    if (tf_chara_id < 0 || g_tf_portrait_chara[side] == tf_chara_id ||
        g_portrait_chara[side] == tf_chara_id) {
        return;
    }
    char path[128];
    snprintf(path, sizeof(path), SC_BASE_SD_DIR "/portrait_%03d.sctex", (int)tf_chara_id);
    ScTexPack next_p;
    memset(&next_p, 0, sizeof(next_p));
    if (sc_tex_pack_load(path, &next_p)) {
        sc_tex_pack_set_wrap(&next_p, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
        if (g_tf_portrait_chara[side] >= 0) {
            sc_tex_pack_free(&g_tf_portraits[side]);
        }
        g_tf_portraits[side] = next_p;
        g_tf_portrait_chara[side] = tf_chara_id;
    }
}

static void sync_next_portrait_for_side(int side) {
    int32_t tgt = BtlSide_GetSwitchTarget(side);
    if (tgt < 0) {
        return;
    }
    const int32_t *m = (const int32_t *)BattleSide_GetMember(side, tgt);
    if (m == NULL) {
        return;
    }
    int32_t cid = m[0]; /* BattleMember.chara at offset 0x00 */
    if (cid < 0 || cid == g_next_portrait_chara[side]) {
        return;
    }
    char path[128];
    snprintf(path, sizeof(path), SC_BASE_SD_DIR "/portrait_%03d.sctex", (int)cid);
    ScTexPack next_p;
    memset(&next_p, 0, sizeof(next_p));
    if (sc_tex_pack_load(path, &next_p)) {
        sc_tex_pack_set_wrap(&next_p, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
        if (g_next_portrait_chara[side] >= 0) {
            sc_tex_pack_free(&g_next_portraits[side]);
        }
        g_next_portraits[side] = next_p;
        g_next_portrait_chara[side] = cid;
    }
}

void Sc_OnPartnerAttach(int32_t side, int32_t chara, int32_t costume, int32_t obj_id) {
    (void)side;
    g_pending_partner_oid = obj_id;
    g_pending_partner_chara = chara;
    g_pending_partner_costume = costume;
}

static void sync_partner_fighter(void) {
    if (g_partner_oid >= 0 && BtlObj_Get(g_partner_oid) == NULL) {
        C3D_FrameSync();
        C3D_TexBind(0, NULL);
        if (g_partner_chara >= 0) {
            sc_fighter_free(&g_partner_fighter);
            g_partner_chara = -1;
        }
        g_partner_oid = -1;
    }
    if (g_pending_partner_oid >= 0 && g_pending_partner_chara >= 0) {
        int32_t want_oid = g_pending_partner_oid;
        int32_t want_c = g_pending_partner_chara;
        int32_t want_cos = g_pending_partner_costume;
        g_pending_partner_oid = -1;
        g_pending_partner_chara = -1;
        if (BtlObj_Get(want_oid) != NULL) {
            C3D_FrameSync();
            C3D_TexBind(0, NULL);
            ScFighterAsset next_p;
            memset(&next_p, 0, sizeof(next_p));
            if (load_fighter_with_costume(want_c, want_cos, &next_p)) {
                if (g_partner_chara >= 0) {
                    sc_fighter_free(&g_partner_fighter);
                }
                g_partner_fighter = next_p;
                g_partner_chara = want_c;
                g_partner_oid = want_oid;
            }
        }
    }
}

static void maybe_hotswap_fighter(int side, int32_t obj_id) {
    if (BtlStage_GetId() < 0) {
        return;
    }
    int32_t want = BtlCharApi_GetChara(obj_id);
    int32_t want_costume = BtlCharApi_GetCostume(obj_id);
    if (want < 0 || (want == g_loaded_chara[side] && want_costume == g_loaded_costume[side])) {
        return;
    }
    if (want == g_tried_chara[side] && want_costume == g_loaded_costume[side]) {
        return;
    }
    g_tried_chara[side] = want;

    /* Fast path: O(1) swap from preloaded transform cache (0 ms stall, 0 VRAM churn). */
    if (g_tf_chara[side] == want && want_costume <= 0) {
        C3D_FrameSync();
        ScFighterAsset tmp = g_fighters[side];
        int32_t prev_id = g_loaded_chara[side];
        g_fighters[side] = g_tf_cache[side];
        g_loaded_chara[side] = want;
        g_loaded_costume[side] = 0;
        g_tf_cache[side] = tmp;
        g_tf_chara[side] = prev_id;
        load_portrait_for_side(side, want);
        load_voice_bank_for_side(side, want);
        return;
    }

    C3D_FrameSync();
    C3D_TexBind(0, NULL);
    ScFighterAsset next_f;
    memset(&next_f, 0, sizeof(next_f));
    if (load_fighter_with_costume(want, want_costume, &next_f)) {
        if (g_loaded_chara[side] >= 0) {
            sc_fighter_free(&g_fighters[side]);
        }
        g_fighters[side] = next_f;
        g_loaded_chara[side] = want;
        g_loaded_costume[side] = want_costume;
        load_portrait_for_side(side, want);
        g_pending_voice_chara[side] = want;
        g_pending_voice_delay[side] = 2u;
    }
}

static void maybe_hotswap_stage(void) {
    int32_t want = BtlStage_GetId();
    if (want < 0 || want == g_stage_id || want == g_tried_stage) {
        return;
    }
    g_tried_stage = want;

    char p_geo[128];
    char p_tex[128];
    snprintf(p_geo, sizeof(p_geo), SC_BASE_SD_DIR "/stage_%02d.scstg", (int)want);
    snprintf(p_tex, sizeof(p_tex), SC_BASE_SD_DIR "/stage_%02d.sctex", (int)want);
    C3D_FrameSync();
    C3D_TexBind(0, NULL);
    ScStageAsset next_s;
    memset(&next_s, 0, sizeof(next_s));
    if (sc_stage_load(p_geo, p_tex, &next_s)) {
        if (g_stage_id >= 0) {
            sc_stage_free(&g_stage);
        }
        g_stage = next_s;
        g_stage_id = want;
    }
    if (g_audio_ok && g_sfx_stage_id != want) {
        char p_sfx[128];
        snprintf(p_sfx, sizeof(p_sfx), SC_BASE_SD_DIR "/sfx_stage_%02d.scaud", (int)want);
        ScAudioBank next_b;
        if (sc_audio_bank_load_file(p_sfx, &next_b) == SC_OK) {
            sc_audio_stop_bank(&g_audio, 0x08u);
            sc_audio_bank_free(&g_sfx_stage);
            g_sfx_stage = next_b;
            g_sfx_stage_id = want;
        }
    }
}

void sc_assets_hotswap_tick(int32_t oid0, int32_t oid1) {
    maybe_hotswap_stage();
    maybe_hotswap_fighter(0, oid0);
    maybe_hotswap_fighter(1, oid1);
    sync_partner_fighter();
    sync_next_portrait_for_side(0);
    sync_next_portrait_for_side(1);
    for (int s = 0; s < 2; ++s) {
        if (g_pending_voice_chara[s] >= 0) {
            if (g_pending_voice_delay[s] > 0u) {
                g_pending_voice_delay[s]--;
            } else {
                int32_t vc = g_pending_voice_chara[s];
                g_pending_voice_chara[s] = -1;
                load_voice_bank_for_side(s, vc);
                break; /* At most one deferred voice bank load per frame. */
            }
        }
    }
}

void sc_assets_reset_match_tracking(void) {
    g_tried_chara[0] = g_loaded_chara[0];
    g_tried_chara[1] = g_loaded_chara[1];
}

void sc_assets_unload_combat_for_menu(void) {
    C3D_FrameSync();
    C3D_TexBind(0, NULL);
    sc_vfx_burst_release_idle();
    if (g_stage_id >= 0) {
        sc_stage_free(&g_stage);
        g_stage_id = -1;
    }
    g_tried_stage = -1;
    if (g_partner_chara >= 0) {
        sc_fighter_free(&g_partner_fighter);
        g_partner_chara = -1;
    }
    g_partner_oid = -1;
    g_pending_partner_oid = -1;
    g_pending_partner_chara = -1;
    g_pending_voice_chara[0] = -1;
    g_pending_voice_chara[1] = -1;
    for (int s = 0; s < 2; ++s) {
        if (g_loaded_chara[s] >= 0) {
            sc_fighter_free(&g_fighters[s]);
            g_loaded_chara[s] = -1;
            g_loaded_costume[s] = -1;
        }
        if (g_tf_chara[s] >= 0) {
            sc_fighter_free(&g_tf_cache[s]);
            g_tf_chara[s] = -1;
        }
        if (g_portrait_chara[s] >= 0) {
            sc_tex_pack_free(&g_portraits[s]);
            g_portrait_chara[s] = -1;
        }
        if (g_tf_portrait_chara[s] >= 0) {
            sc_tex_pack_free(&g_tf_portraits[s]);
            g_tf_portrait_chara[s] = -1;
        }
        if (g_next_portrait_chara[s] >= 0) {
            sc_tex_pack_free(&g_next_portraits[s]);
            g_next_portrait_chara[s] = -1;
        }
    }
    if (g_audio_ok) {
        sc_audio_stop_all(&g_audio);
        if (g_sfx_stage_id >= 0) {
            sc_audio_bank_free(&g_sfx_stage);
            g_sfx_stage_id = -1;
        }
        for (int s = 0; s < 2; ++s) {
            if (g_sfx_voice_id[s] >= 0) {
                sc_audio_bank_free(&g_sfx_voice[s]);
                g_sfx_voice_id[s] = -1;
            }
            if (g_tf_voice_id[s] >= 0) {
                sc_audio_bank_free(&g_tf_voice_cache[s]);
                g_tf_voice_id[s] = -1;
            }
        }
        if (!g_sfx_menu.loaded) {
            (void)sc_audio_bank_load_file(SC_BASE_SD_DIR "/sfx_menu.scaud", &g_sfx_menu);
        }
    }
}

int sc_assets_load_match(const ScMatchConfig *cfg) {
    char p_geo[128];
    char p_tex[128];

    C3D_FrameSync();
    C3D_TexBind(0, NULL);

    /* Free 3.7 MiB menu SFX bank during battle to keep generous linear FCRAM headroom. */
    if (g_audio_ok && g_sfx_menu.loaded) {
        sc_audio_stop_all(&g_audio);
        sc_audio_bank_free(&g_sfx_menu);
    }

    if (g_stage_id != (int32_t)cfg->stage_id) {
        if (g_stage_id >= 0) {
            sc_stage_free(&g_stage);
            g_stage_id = -1;
        }
        snprintf(p_geo, sizeof(p_geo), SC_BASE_SD_DIR "/stage_%02u.scstg", (unsigned)cfg->stage_id);
        snprintf(p_tex, sizeof(p_tex), SC_BASE_SD_DIR "/stage_%02u.sctex", (unsigned)cfg->stage_id);
        if (!sc_stage_load(p_geo, p_tex, &g_stage)) {
            return 0;
        }
        g_stage_id = (int32_t)cfg->stage_id;
    }

    for (int s = 0; s < 2; ++s) {
        int32_t want = (int32_t)cfg->chara[s];
        int32_t want_costume = (int32_t)cfg->costume[s];
        if (g_loaded_chara[s] != want || g_loaded_costume[s] != want_costume) {
            if (g_tf_chara[s] == want && want_costume == 0) {
                ScFighterAsset tmp = g_fighters[s];
                int32_t prev = g_loaded_chara[s];
                g_fighters[s] = g_tf_cache[s];
                g_loaded_chara[s] = want;
                g_loaded_costume[s] = 0;
                g_tf_cache[s] = tmp;
                g_tf_chara[s] = prev;
            } else {
                if (g_loaded_chara[s] >= 0) {
                    sc_fighter_free(&g_fighters[s]);
                    g_loaded_chara[s] = -1;
                    g_loaded_costume[s] = -1;
                }
                if (!load_fighter_with_costume(want, want_costume, &g_fighters[s])) {
                    return 0;
                }
                g_loaded_chara[s] = want;
                g_loaded_costume[s] = want_costume;
            }
        }
        int32_t tf = sc_assets_default_transform_target(want);
        if (tf >= 0 && g_tf_chara[s] != tf) {
            if (g_tf_chara[s] >= 0) {
                sc_fighter_free(&g_tf_cache[s]);
                g_tf_chara[s] = -1;
            }
            if (load_fighter_with_costume(tf, want_costume, &g_tf_cache[s])) {
                g_tf_chara[s] = tf;
            }
        }
        load_portrait_for_side(s, want);
        load_voice_bank_for_side(s, want);
        if (tf >= 0) {
            preload_tf_portrait_for_side(s, tf);
            preload_tf_voice_for_side(s, tf);
        }
    }

    if (g_audio_ok && g_sfx_stage_id != (int32_t)cfg->stage_id) {
        char spath[128];
        snprintf(spath, sizeof(spath), SC_BASE_SD_DIR "/sfx_stage_%02u.scaud", (unsigned)cfg->stage_id);
        ScAudioBank next_s;
        if (sc_audio_bank_load_file(spath, &next_s) == SC_OK) {
            sc_audio_stop_all(&g_audio);
            sc_audio_bank_free(&g_sfx_stage);
            g_sfx_stage = next_s;
            g_sfx_stage_id = (int32_t)cfg->stage_id;
        }
    }
    return 1;
}

void sc_assets_fini_all(void) {
    if (g_audio_ok) {
        sc_bt3_set_adx_hook(NULL);
        sc_adx_fini();
        sc_audio_bank_free(&g_sfx_common);
        sc_audio_bank_free(&g_sfx_sys);
        sc_audio_bank_free(&g_sfx_menu);
        sc_audio_bank_free(&g_sfx_stage);
        sc_audio_bank_free(&g_sfx_voice[0]);
        sc_audio_bank_free(&g_sfx_voice[1]);
        sc_audio_bank_free(&g_tf_voice_cache[0]);
        sc_audio_bank_free(&g_tf_voice_cache[1]);
        sc_audio_fini(&g_audio);
        g_audio_ok = 0;
    }
    sc_fighter_free(&g_fighters[0]);
    sc_fighter_free(&g_fighters[1]);
    if (g_portrait_chara[0] >= 0) sc_tex_pack_free(&g_portraits[0]);
    if (g_portrait_chara[1] >= 0) sc_tex_pack_free(&g_portraits[1]);
    if (g_tf_portrait_chara[0] >= 0) sc_tex_pack_free(&g_tf_portraits[0]);
    if (g_tf_portrait_chara[1] >= 0) sc_tex_pack_free(&g_tf_portraits[1]);
    if (g_next_portrait_chara[0] >= 0) sc_tex_pack_free(&g_next_portraits[0]);
    if (g_next_portrait_chara[1] >= 0) sc_tex_pack_free(&g_next_portraits[1]);
    if (g_tf_chara[0] >= 0) sc_fighter_free(&g_tf_cache[0]);
    if (g_tf_chara[1] >= 0) sc_fighter_free(&g_tf_cache[1]);
    if (g_partner_chara >= 0) sc_fighter_free(&g_partner_fighter);
    sc_stage_free(&g_stage);
}

/* ---- Audio hooks ---- */

void sc_assets_battle_snd_hook(int32_t mask, uint32_t id, uint32_t volume, uint32_t pan,
                               int32_t handle, int32_t loop) {
    if (!g_audio_ok) {
        return;
    }
    const ScAudioBank *bank = NULL;
    uint32_t bank_mask = 0u;
    if ((mask & 0x01) && g_sfx_sys.loaded) {
        bank = &g_sfx_sys;
        bank_mask = 0x01u;
    } else if ((mask & 0x02) && g_sfx_menu.loaded) {
        bank = &g_sfx_menu;
        bank_mask = 0x02u;
    } else if (mask & 0x04) {
        bank = &g_sfx_common;
        bank_mask = 0x04u;
    } else if (mask & 0x08) {
        bank = &g_sfx_stage;
        bank_mask = 0x08u;
    } else if (mask & 0x10) {
        bank = &g_sfx_voice[0];
        bank_mask = 0x10u;
    } else if (mask & 0x20) {
        bank = &g_sfx_voice[1];
        bank_mask = 0x20u;
    }
    if (bank != NULL && bank->loaded) {
        (void)sc_audio_play_voice(&g_audio, bank, bank_mask, id,
                                  (uint8_t)volume, (uint8_t)pan, handle, loop);
    }
}

void sc_assets_menu_snd_hook(int32_t mask, uint32_t id, uint32_t volume, uint32_t pan,
                             int32_t handle, int32_t loop) {
    if (!g_audio_ok) {
        return;
    }
    const ScAudioBank *bank = NULL;
    uint32_t bank_mask = 0u;
    if ((mask & 0x01) && g_sfx_sys.loaded) {
        bank = &g_sfx_sys;
        bank_mask = 0x01u;
    } else if ((mask & 0x02) && g_sfx_menu.loaded) {
        bank = &g_sfx_menu;
        bank_mask = 0x02u;
    } else if ((mask & 0x04) && g_sfx_common.loaded) {
        bank = &g_sfx_common;
        bank_mask = 0x04u;
    }
    if (bank != NULL && bank->loaded) {
        (void)sc_audio_play_voice(&g_audio, bank, bank_mask, id,
                                  (uint8_t)volume, (uint8_t)pan, handle, loop);
    }
}

void sc_assets_snd_ctrl_hook(ScSndCtrlOp op, int32_t arg0, int32_t arg1) {
    if (!g_audio_ok) {
        return;
    }
    switch (op) {
    case SC_SND_OP_STOP_HANDLE:
        sc_audio_stop_handle(&g_audio, arg0);
        break;
    case SC_SND_OP_STOP_ID:
        sc_audio_stop_id(&g_audio, (uint32_t)arg0, (uint32_t)arg1);
        break;
    case SC_SND_OP_STOP_BANK:
        sc_audio_stop_bank(&g_audio, (uint32_t)arg0);
        break;
    case SC_SND_OP_SET_PAUSE: {
        uint32_t pmask = (arg0 == 0x04) ? 0x3Cu : (uint32_t)arg0;
        sc_audio_set_pause(&g_audio, pmask, arg1 != 0);
        break;
    }
    case SC_SND_OP_RESET:
        sc_audio_stop_all(&g_audio);
        break;
    }
}

int32_t sc_assets_adx_hook(ScAdxOp op, uint32_t slot, uint32_t global_fid,
                           int32_t arg0, int32_t arg1) {
    (void)arg1;
    if (!g_audio_ok) {
        return 0;
    }
    switch (op) {
    case SC_ADX_OP_PLAY:       return sc_adx_play(slot, global_fid, arg0, 0, 0);
    case SC_ADX_OP_STOP:       sc_adx_stop(slot); return 1;
    case SC_ADX_OP_PAUSE:      sc_adx_pause(slot, arg0); return 1;
    case SC_ADX_OP_VOL:        sc_adx_set_vol(slot, arg0); return 1;
    case SC_ADX_OP_PAN:        sc_adx_set_pan(slot, arg0); return 1;
    case SC_ADX_OP_IS_PLAYING: return sc_adx_is_playing(slot);
    default:                   return 0;
    }
}

void sc_assets_audio_tick(void) {
    if (g_audio_ok) {
        sc_audio_tick(&g_audio, &g_sfx_common);
    }
}

void sc_assets_audio_stop_all(void) {
    if (g_audio_ok) {
        sc_audio_stop_all(&g_audio);
    }
}

int sc_assets_audio_ok(void) {
    return g_audio_ok;
}

const ScAudioSystem *sc_assets_audio_sys(void) {
    return &g_audio;
}

/* ---- Accessors ---- */

ScStageAsset *sc_assets_stage(void) {
    return &g_stage;
}

int32_t sc_assets_stage_id(void) {
    return g_stage_id;
}

ScFighterAsset *sc_assets_fighter(int side) {
    return &g_fighters[side & 1];
}

int32_t sc_assets_loaded_chara(int side) {
    return g_loaded_chara[side & 1];
}

ScFighterAsset *sc_assets_partner_fighter(int32_t *out_oid, int32_t *out_chara) {
    if (out_oid != NULL) *out_oid = g_partner_oid;
    if (out_chara != NULL) *out_chara = g_partner_chara;
    return &g_partner_fighter;
}

C3D_Tex *sc_assets_find_portrait_tex(int side, int is_sub) {
    int s = side & 1;
    if (is_sub && g_next_portrait_chara[s] >= 0) {
        return sc_tex_pack_find(&g_next_portraits[s], (uint16_t)s);
    }
    if (g_portrait_chara[s] >= 0) {
        return sc_tex_pack_find(&g_portraits[s], (uint16_t)s);
    }
    return NULL;
}

void sc_assets_get_vram_totals(uint32_t *out_vram_kb, uint32_t *out_spill_kb) {
    if (out_vram_kb != NULL) {
        *out_vram_kb = (g_stage.tex_pack.vram_bytes + g_fighters[0].tex_pack.vram_bytes +
                        g_fighters[1].tex_pack.vram_bytes) >> 10;
    }
    if (out_spill_kb != NULL) {
        *out_spill_kb = (g_stage.tex_pack.fcram_bytes + g_fighters[0].tex_pack.fcram_bytes +
                         g_fighters[1].tex_pack.fcram_bytes) >> 10;
    }
}
