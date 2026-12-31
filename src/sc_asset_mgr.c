#include "sc_asset_mgr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sc_app_state.h"
#include "sc_vfx.h"

#define SC_MAX_AUX_OBJS 4u

typedef struct ScAuxObjSlot {
    ScFighterAsset asset;
    int32_t        oid;
    int32_t        chara;
} ScAuxObjSlot;

typedef struct ScAuxPending {
    int32_t oid;
    int32_t chara;
    int32_t costume;
} ScAuxPending;

static ScStageAsset   g_stage;
static ScFighterAsset g_fighters[2];
static ScFighterAsset g_tf_cache[2];
static ScAuxObjSlot   g_aux_slots[SC_MAX_AUX_OBJS];
static ScAuxPending   g_aux_pending[SC_MAX_AUX_OBJS];
static uint32_t       g_aux_next_evict = 0u;

static int32_t g_stage_id = -1;
static int32_t g_tried_stage = -1;
static int32_t g_loaded_chara[2] = { -1, -1 };
static int32_t g_loaded_costume[2] = { -1, -1 };
static int32_t g_tf_chara[2] = { -1, -1 };
static int32_t g_tf_costume[2] = { -1, -1 };
static int32_t g_tried_chara[2] = { -1, -1 };

static int32_t  g_pending_voice_chara[2] = { -1, -1 };
static uint8_t  g_pending_voice_delay[2] = { 0u, 0u };
static uint8_t *g_pending_voice_buf[2] = { NULL, NULL };
static size_t   g_pending_voice_len[2] = { 0u, 0u };

/* Async background transform/switch prefetch (reads SD into heap malloc buffers off main thread). */
enum {
    PF_IDLE    = 0,
    PF_PENDING = 1,
    PF_LOADING = 2,
    PF_READY   = 3
};

typedef struct ScPrefetchSlot {
    int32_t  state;
    int32_t  chara;
    int32_t  costume;
    uint32_t seq;
    uint8_t  mdl_ready;
    uint8_t  voc_ready;
    uint8_t  voc_failed;
    uint8_t  voc_only;
    uint8_t  voice_jp;
    uint8_t *mdl_buf;
    size_t   mdl_len;
    uint8_t *tex_buf;
    size_t   tex_len;
    uint8_t *por_buf;
    size_t   por_len;
    uint8_t *voc_buf;
    size_t   voc_len;
} ScPrefetchSlot;

static ScPrefetchSlot g_pf[2];
static LightLock      g_pf_lock;
static LightEvent     g_pf_evt;
static Thread         g_pf_thread = NULL;
static volatile int   g_pf_stop = 0;
static int            g_pf_sync_init = 0;

static void pf_free_slot_bufs(ScPrefetchSlot *s) {
    free(s->mdl_buf); s->mdl_buf = NULL; s->mdl_len = 0u;
    free(s->tex_buf); s->tex_buf = NULL; s->tex_len = 0u;
    free(s->por_buf); s->por_buf = NULL; s->por_len = 0u;
    free(s->voc_buf); s->voc_buf = NULL; s->voc_len = 0u;
    s->mdl_ready = 0u;
    s->voc_ready = 0u;
    s->voc_failed = 0u;
    s->voc_only = 0u;
    s->voice_jp = 0u;
}

/* BT3 SaveData.flags sits at +0x1608 (third_party/bt3/include/sys/save.h); bit 0 = SAVE_FLAG_VOICE (1=EN, 0=JP). */
extern uint8_t *gSaveData;

static int sc_voice_lang_is_jp(void) {
    if (gSaveData == NULL) {
        return 0;
    }
    int32_t flags = 0;
    memcpy(&flags, gSaveData + 0x1608u, sizeof(flags));
    return (flags & 1) == 0;
}

static uint8_t *pf_read_file_malloc(const char *path, size_t *out_len) {
    *out_len = 0u;
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return NULL;
    }
    setvbuf(fp, NULL, _IOFBF, SC_AUDIO_STDIO_BUF_BYTES);
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    long sz = ftell(fp);
    if (sz <= 0 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return NULL;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (buf == NULL) {
        fclose(fp);
        return NULL;
    }
    size_t got = fread(buf, 1u, (size_t)sz, fp);
    fclose(fp);
    if (got != (size_t)sz) {
        free(buf);
        return NULL;
    }
    *out_len = got;
    return buf;
}

static void pf_worker_main(void *arg) {
    (void)arg;
    while (!g_pf_stop) {
        int found = -1;
        int32_t chara = -1;
        int32_t costume = 0;
        uint32_t seq = 0u;
        uint8_t voc_only = 0u;
        uint8_t voice_jp = 0u;

        LightLock_Lock(&g_pf_lock);
        for (int s = 0; s < 2; ++s) {
            if (g_pf[s].state == PF_PENDING) {
                g_pf[s].state = PF_LOADING;
                chara = g_pf[s].chara;
                costume = g_pf[s].costume;
                seq = g_pf[s].seq;
                voc_only = g_pf[s].voc_only;
                voice_jp = g_pf[s].voice_jp;
                found = s;
                break;
            }
        }
        LightLock_Unlock(&g_pf_lock);

        if (found < 0) {
            LightEvent_Wait(&g_pf_evt);
            continue;
        }

        char p_geo[128], p_tex[128], p_por[128], p_voc[128];
        uint8_t *mdl_buf = NULL, *tex_buf = NULL, *por_buf = NULL, *voc_buf = NULL;
        size_t mdl_len = 0u, tex_len = 0u, por_len = 0u, voc_len = 0u;
        int mdl_ok = 0;

        if (!voc_only) {
            if (costume > 0) {
                snprintf(p_geo, sizeof(p_geo), SC_BASE_SD_DIR "/fighter_%03d_c%d.scmdl", (int)chara, (int)costume);
                snprintf(p_tex, sizeof(p_tex), SC_BASE_SD_DIR "/fighter_%03d_c%d.sctex", (int)chara, (int)costume);
                mdl_buf = pf_read_file_malloc(p_geo, &mdl_len);
                tex_buf = (mdl_buf != NULL) ? pf_read_file_malloc(p_tex, &tex_len) : NULL;
                if (mdl_buf == NULL || tex_buf == NULL) {
                    free(mdl_buf); mdl_buf = NULL; mdl_len = 0u;
                    free(tex_buf); tex_buf = NULL; tex_len = 0u;
                }
            }
            if (mdl_buf == NULL) {
                snprintf(p_geo, sizeof(p_geo), SC_BASE_SD_DIR "/fighter_%03d.scmdl", (int)chara);
                snprintf(p_tex, sizeof(p_tex), SC_BASE_SD_DIR "/fighter_%03d.sctex", (int)chara);
                mdl_buf = pf_read_file_malloc(p_geo, &mdl_len);
                tex_buf = (mdl_buf != NULL) ? pf_read_file_malloc(p_tex, &tex_len) : NULL;
            }
            if (mdl_buf != NULL && tex_buf != NULL) {
                snprintf(p_por, sizeof(p_por), SC_BASE_SD_DIR "/portrait_%03d.sctex", (int)chara);
                por_buf = pf_read_file_malloc(p_por, &por_len);
                mdl_ok = 1;

                /* Publish model/tex/portrait immediately so main thread doesn't wait on 1-2 MiB voice SD I/O. */
                LightLock_Lock(&g_pf_lock);
                if (!g_pf_stop && g_pf[found].state == PF_LOADING && g_pf[found].seq == seq) {
                    free(g_pf[found].mdl_buf);
                    free(g_pf[found].tex_buf);
                    free(g_pf[found].por_buf);
                    g_pf[found].mdl_buf = mdl_buf;
                    g_pf[found].mdl_len = mdl_len;
                    g_pf[found].tex_buf = tex_buf;
                    g_pf[found].tex_len = tex_len;
                    g_pf[found].por_buf = por_buf;
                    g_pf[found].por_len = por_len;
                    g_pf[found].mdl_ready = 1u;
                    mdl_buf = tex_buf = por_buf = NULL;
                }
                LightLock_Unlock(&g_pf_lock);
            }
        }

        if (voc_only || mdl_ok) {
            if (voice_jp) {
                snprintf(p_voc, sizeof(p_voc), SC_BASE_SD_DIR "/sfx_voice_jp_%03d.scaud", (int)chara);
                voc_buf = pf_read_file_malloc(p_voc, &voc_len);
            }
            if (voc_buf == NULL) {
                snprintf(p_voc, sizeof(p_voc), SC_BASE_SD_DIR "/sfx_voice_%03d.scaud", (int)chara);
                voc_buf = pf_read_file_malloc(p_voc, &voc_len);
            }
        }

        LightLock_Lock(&g_pf_lock);
        if (!g_pf_stop && g_pf[found].state == PF_LOADING && g_pf[found].seq == seq) {
            if (voc_buf != NULL) {
                free(g_pf[found].voc_buf);
                g_pf[found].voc_buf = voc_buf;
                g_pf[found].voc_len = voc_len;
                g_pf[found].voc_ready = 1u;
                g_pf[found].voc_failed = 0u;
                voc_buf = NULL;
            } else {
                g_pf[found].voc_failed = 1u;
            }
            g_pf[found].state = (g_pf[found].mdl_ready || g_pf[found].voc_ready) ? PF_READY : PF_IDLE;
        }
        LightLock_Unlock(&g_pf_lock);

        free(mdl_buf);
        free(tex_buf);
        free(por_buf);
        free(voc_buf);
    }
}

static void pf_ensure_worker(void) {
    if (!g_pf_sync_init) {
        LightLock_Init(&g_pf_lock);
        LightEvent_Init(&g_pf_evt, RESET_ONESHOT);
        g_pf_sync_init = 1;
    }
    if (g_pf_thread == NULL) {
        s32 prio = 0x30;
        svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
        g_pf_stop = 0;
        g_pf_thread = threadCreate(pf_worker_main, NULL, 16u * 1024u, prio + 2, -2, false);
    }
}

static void pf_request_voice_only(int32_t side, int32_t chara) {
    if (side < 0 || side > 1 || chara < 0) {
        return;
    }
    pf_ensure_worker();
    if (g_pf_thread == NULL) {
        return;
    }
    uint8_t jp = (uint8_t)sc_voice_lang_is_jp();
    LightLock_Lock(&g_pf_lock);
    ScPrefetchSlot *s = &g_pf[side];
    if (s->chara == chara && s->voice_jp == jp &&
        (s->state == PF_PENDING || s->state == PF_LOADING || s->voc_ready || s->voc_failed)) {
        LightLock_Unlock(&g_pf_lock);
        return;
    }
    pf_free_slot_bufs(s);
    s->chara = chara;
    s->costume = 0;
    s->voc_only = 1u;
    s->voice_jp = jp;
    s->seq++;
    s->state = PF_PENDING;
    LightLock_Unlock(&g_pf_lock);
    LightEvent_Signal(&g_pf_evt);
}

void Sc_OnTransformPrefetch(int32_t side, int32_t chara, int32_t costume) {
    if (side < 0 || side > 1 || chara < 0) {
        return;
    }
    if ((g_loaded_chara[side] == chara && g_loaded_costume[side] == costume) ||
        (g_tf_chara[side] == chara && g_tf_costume[side] == costume)) {
        return;
    }
    pf_ensure_worker();
    if (g_pf_thread == NULL) {
        return;
    }
    uint8_t jp = (uint8_t)sc_voice_lang_is_jp();
    LightLock_Lock(&g_pf_lock);
    ScPrefetchSlot *s = &g_pf[side];
    if ((s->state == PF_PENDING || s->state == PF_LOADING || s->state == PF_READY) &&
        s->chara == chara && s->costume == costume && s->voice_jp == jp && !s->voc_only) {
        LightLock_Unlock(&g_pf_lock);
        return;
    }
    pf_free_slot_bufs(s);
    s->chara = chara;
    s->costume = costume;
    s->voc_only = 0u;
    s->voice_jp = jp;
    s->seq++;
    s->state = PF_PENDING;
    LightLock_Unlock(&g_pf_lock);
    LightEvent_Signal(&g_pf_evt);
}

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
static int8_t        g_sfx_voice_jp[2] = { -1, -1 };
static int8_t        g_tf_voice_jp[2] = { -1, -1 };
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
        /* Optional story/training/JP voice add-on packs (auto-detected if present on SD; 0 cost if absent). */
        (void)sc_adx_add_pack(SC_BASE_SD_DIR "/voices_story_en.scvpk");
        (void)sc_adx_add_pack(SC_BASE_SD_DIR "/voices_story_btl_en.scvpk");
        (void)sc_adx_add_pack(SC_BASE_SD_DIR "/voices_train_en.scvpk");
        (void)sc_adx_add_pack(SC_BASE_SD_DIR "/voices_jp.scvpk");
        (void)sc_adx_add_pack(SC_BASE_SD_DIR "/voices_story_btl_jp.scvpk");
    }
    return g_audio_ok;
}

static int load_fighter_with_costume(int32_t chara_id, int32_t costume, ScFighterAsset *out) {
    char p_geo[128];
    char p_tex[128];
    if (chara_id >= 0x100) {
        snprintf(p_geo, sizeof(p_geo), SC_BASE_SD_DIR "/btlobj_%03x.scmdl", (unsigned)chara_id);
        snprintf(p_tex, sizeof(p_tex), SC_BASE_SD_DIR "/btlobj_%03x.sctex", (unsigned)chara_id);
        return sc_fighter_load(p_geo, p_tex, out);
    }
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
    int8_t want_jp = (int8_t)sc_voice_lang_is_jp();
    if (!g_audio_ok || chara_id < 0 ||
        (g_sfx_voice_id[side] == chara_id && g_sfx_voice_jp[side] == want_jp)) {
        return;
    }
    uint32_t side_mask = (side == 0) ? 0x10u : 0x20u;
    if (g_tf_voice_id[side] == chara_id && g_tf_voice_jp[side] == want_jp) {
        sc_audio_stop_bank(&g_audio, side_mask);
        ScAudioBank tmp = g_sfx_voice[side];
        int32_t prev_id = g_sfx_voice_id[side];
        int8_t prev_jp = g_sfx_voice_jp[side];
        g_sfx_voice[side] = g_tf_voice_cache[side];
        g_sfx_voice_id[side] = chara_id;
        g_sfx_voice_jp[side] = want_jp;
        g_tf_voice_cache[side] = tmp;
        g_tf_voice_id[side] = prev_id;
        g_tf_voice_jp[side] = prev_jp;
        return;
    }
    if (g_sfx_voice[side].loaded && linearSpaceFree() < (1536u << 10)) {
        return;
    }
    char path[128];
    ScAudioBank next_b;
    int loaded = 0;
    if (want_jp) {
        snprintf(path, sizeof(path), SC_BASE_SD_DIR "/sfx_voice_jp_%03d.scaud", (int)chara_id);
        loaded = (sc_audio_bank_load_file(path, &next_b) == SC_OK);
    }
    if (!loaded) {
        snprintf(path, sizeof(path), SC_BASE_SD_DIR "/sfx_voice_%03d.scaud", (int)chara_id);
        loaded = (sc_audio_bank_load_file(path, &next_b) == SC_OK);
    }
    if (loaded) {
        sc_audio_stop_bank(&g_audio, side_mask);
        sc_audio_bank_free(&g_sfx_voice[side]);
        g_sfx_voice[side] = next_b;
        g_sfx_voice_id[side] = chara_id;
        g_sfx_voice_jp[side] = want_jp;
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
    if (g_next_portrait_chara[side] == chara_id) {
        ScTexPack tmp = g_portraits[side];
        int32_t prev_id = g_portrait_chara[side];
        g_portraits[side] = g_next_portraits[side];
        g_portrait_chara[side] = chara_id;
        g_next_portraits[side] = tmp;
        g_next_portrait_chara[side] = prev_id;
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
    int32_t cos = (m[1] >= 0) ? m[1] : 0; /* BattleMember.costume at offset 0x04 */
    if (cid < 0) {
        return;
    }
    /* Proactively prefetch the next team switch target in the background worker (no-op if cached). */
    Sc_OnTransformPrefetch(side, cid, cos);
    if (cid == g_next_portrait_chara[side]) {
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

static void init_aux_pool_once(void) {
    static int s_aux_inited = 0;
    if (!s_aux_inited) {
        for (uint32_t i = 0u; i < SC_MAX_AUX_OBJS; ++i) {
            g_aux_slots[i].oid = -1;
            g_aux_slots[i].chara = -1;
            g_aux_pending[i].oid = -1;
            g_aux_pending[i].chara = -1;
            g_aux_pending[i].costume = 0;
        }
        s_aux_inited = 1;
    }
}

void Sc_OnPartnerAttach(int32_t side, int32_t chara, int32_t costume, int32_t obj_id) {
    (void)side;
    init_aux_pool_once();
    for (uint32_t i = 0u; i < SC_MAX_AUX_OBJS; ++i) {
        if (g_aux_pending[i].oid < 0) {
            g_aux_pending[i].oid = obj_id;
            g_aux_pending[i].chara = chara;
            g_aux_pending[i].costume = costume;
            return;
        }
    }
    g_aux_pending[0].oid = obj_id;
    g_aux_pending[0].chara = chara;
    g_aux_pending[0].costume = costume;
}

static void sync_partner_fighter(void) {
    init_aux_pool_once();
    for (uint32_t i = 0u; i < SC_MAX_AUX_OBJS; ++i) {
        if (g_aux_slots[i].oid >= 0 && BtlObj_Get(g_aux_slots[i].oid) == NULL) {
            C3D_FrameSync();
            C3D_TexBind(0, NULL);
            if (g_aux_slots[i].chara >= 0) {
                sc_fighter_free(&g_aux_slots[i].asset);
                g_aux_slots[i].chara = -1;
            }
            g_aux_slots[i].oid = -1;
        }
    }
    for (uint32_t p = 0u; p < SC_MAX_AUX_OBJS; ++p) {
        if (g_aux_pending[p].oid >= 0 && g_aux_pending[p].chara >= 0) {
            int32_t want_oid = g_aux_pending[p].oid;
            int32_t want_c = g_aux_pending[p].chara;
            int32_t want_cos = g_aux_pending[p].costume;
            g_aux_pending[p].oid = -1;
            g_aux_pending[p].chara = -1;
            if (BtlObj_Get(want_oid) == NULL) {
                continue;
            }
            int32_t dst = -1;
            for (uint32_t i = 0u; i < SC_MAX_AUX_OBJS; ++i) {
                if (g_aux_slots[i].oid == want_oid || g_aux_slots[i].oid < 0) {
                    dst = (int32_t)i;
                    break;
                }
            }
            if (dst < 0) {
                dst = (int32_t)(g_aux_next_evict % SC_MAX_AUX_OBJS);
                g_aux_next_evict++;
            }
            C3D_FrameSync();
            C3D_TexBind(0, NULL);
            ScFighterAsset next_p;
            memset(&next_p, 0, sizeof(next_p));
            if (load_fighter_with_costume(want_c, want_cos, &next_p)) {
                if (g_aux_slots[dst].chara >= 0) {
                    sc_fighter_free(&g_aux_slots[dst].asset);
                }
                g_aux_slots[dst].asset = next_p;
                g_aux_slots[dst].chara = want_c;
                g_aux_slots[dst].oid = want_oid;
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
    if (g_tf_chara[side] == want && g_tf_costume[side] == want_costume) {
        C3D_FrameSync();
        ScFighterAsset tmp = g_fighters[side];
        int32_t prev_id = g_loaded_chara[side];
        int32_t prev_cos = g_loaded_costume[side];
        g_fighters[side] = g_tf_cache[side];
        g_loaded_chara[side] = want;
        g_loaded_costume[side] = want_costume;
        g_tf_cache[side] = tmp;
        g_tf_chara[side] = prev_id;
        g_tf_costume[side] = prev_cos;
        load_portrait_for_side(side, want);
        load_voice_bank_for_side(side, want);
        return;
    }

    /* Check async background prefetch buffers before falling back to synchronous SD I/O. */
    uint8_t *pf_mdl = NULL, *pf_tex = NULL, *pf_por = NULL, *pf_voc = NULL;
    size_t pf_mdl_len = 0u, pf_tex_len = 0u, pf_por_len = 0u, pf_voc_len = 0u;
    if (g_pf_sync_init) {
        LightLock_Lock(&g_pf_lock);
        if (g_pf[side].mdl_ready && g_pf[side].chara == want && g_pf[side].costume == want_costume) {
            pf_mdl = g_pf[side].mdl_buf; pf_mdl_len = g_pf[side].mdl_len;
            pf_tex = g_pf[side].tex_buf; pf_tex_len = g_pf[side].tex_len;
            pf_por = g_pf[side].por_buf; pf_por_len = g_pf[side].por_len;
            g_pf[side].mdl_buf = g_pf[side].tex_buf = g_pf[side].por_buf = NULL;
            g_pf[side].mdl_len = g_pf[side].tex_len = g_pf[side].por_len = 0u;
            g_pf[side].mdl_ready = 0u;
        }
        if (g_pf[side].voc_ready && g_pf[side].chara == want) {
            pf_voc = g_pf[side].voc_buf; pf_voc_len = g_pf[side].voc_len;
            g_pf[side].voc_buf = NULL;
            g_pf[side].voc_len = 0u;
            g_pf[side].voc_ready = 0u;
        }
        if (!g_pf[side].mdl_ready && !g_pf[side].voc_ready && g_pf[side].state == PF_READY) {
            g_pf[side].state = PF_IDLE;
        }
        LightLock_Unlock(&g_pf_lock);
    }

    C3D_FrameSync();
    C3D_TexBind(0, NULL);
    ScFighterAsset next_f;
    memset(&next_f, 0, sizeof(next_f));
    int loaded_ok = (pf_mdl != NULL && pf_tex != NULL)
        ? sc_fighter_load_mem(pf_mdl, pf_mdl_len, pf_tex, pf_tex_len, &next_f)
        : load_fighter_with_costume(want, want_costume, &next_f);
    free(pf_mdl);
    free(pf_tex);

    if (loaded_ok) {
        if (g_loaded_chara[side] >= 0) {
            sc_fighter_free(&g_fighters[side]);
        }
        g_fighters[side] = next_f;
        g_loaded_chara[side] = want;
        g_loaded_costume[side] = want_costume;
        if (pf_por != NULL) {
            ScTexPack next_p;
            if (sc_tex_pack_load_mem(pf_por, pf_por_len, &next_p)) {
                sc_tex_pack_set_wrap(&next_p, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
                if (g_portrait_chara[side] >= 0) {
                    sc_tex_pack_free(&g_portraits[side]);
                }
                g_portraits[side] = next_p;
                g_portrait_chara[side] = want;
            }
        } else {
            load_portrait_for_side(side, want);
        }
        free(g_pending_voice_buf[side]);
        g_pending_voice_buf[side] = pf_voc;
        g_pending_voice_len[side] = pf_voc_len;
        pf_voc = NULL;
        g_pending_voice_chara[side] = want;
        g_pending_voice_delay[side] = 2u;
        if (g_pending_voice_buf[side] == NULL) {
            pf_request_voice_only(side, want);
        }
    }
    free(pf_por);
    free(pf_voc);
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

static void promote_prefetched_to_tf_cache(void) {
    if (!g_pf_sync_init) {
        return;
    }
    for (int s = 0; s < 2; ++s) {
        uint8_t *pf_mdl = NULL, *pf_tex = NULL, *pf_por = NULL, *pf_voc = NULL;
        size_t pf_mdl_len = 0u, pf_tex_len = 0u, pf_por_len = 0u, pf_voc_len = 0u;
        int32_t pf_chara = -1, pf_cos = 0;

        LightLock_Lock(&g_pf_lock);
        if (g_pf[s].mdl_ready && !g_pf[s].voc_only &&
            g_pf[s].chara >= 0 &&
            (g_pf[s].chara != g_loaded_chara[s] || g_pf[s].costume != g_loaded_costume[s]) &&
            (g_pf[s].chara != g_tf_chara[s] || g_pf[s].costume != g_tf_costume[s])) {
            pf_chara = g_pf[s].chara;
            pf_cos = g_pf[s].costume;
            pf_mdl = g_pf[s].mdl_buf; pf_mdl_len = g_pf[s].mdl_len;
            pf_tex = g_pf[s].tex_buf; pf_tex_len = g_pf[s].tex_len;
            pf_por = g_pf[s].por_buf; pf_por_len = g_pf[s].por_len;
            g_pf[s].mdl_buf = g_pf[s].tex_buf = g_pf[s].por_buf = NULL;
            g_pf[s].mdl_len = g_pf[s].tex_len = g_pf[s].por_len = 0u;
            g_pf[s].mdl_ready = 0u;
        }
        int8_t pf_voc_jp = (int8_t)sc_voice_lang_is_jp();
        if (g_pf[s].voc_ready && !g_pf[s].voc_only && g_pf[s].chara >= 0 &&
            (int8_t)g_pf[s].voice_jp == pf_voc_jp &&
            (g_pf[s].chara == pf_chara || g_pf[s].chara == g_tf_chara[s]) &&
            !(g_pf[s].chara == g_sfx_voice_id[s] && g_sfx_voice_jp[s] == pf_voc_jp) &&
            !(g_pf[s].chara == g_tf_voice_id[s] && g_tf_voice_jp[s] == pf_voc_jp)) {
            if (pf_chara < 0) {
                pf_chara = g_pf[s].chara;
            }
            pf_voc = g_pf[s].voc_buf; pf_voc_len = g_pf[s].voc_len;
            g_pf[s].voc_buf = NULL;
            g_pf[s].voc_len = 0u;
            g_pf[s].voc_ready = 0u;
        }
        if (!g_pf[s].mdl_ready && !g_pf[s].voc_ready && g_pf[s].state == PF_READY) {
            g_pf[s].state = PF_IDLE;
        }
        LightLock_Unlock(&g_pf_lock);

        int did_work = 0;
        if (pf_mdl != NULL && pf_tex != NULL) {
            C3D_FrameSync();
            C3D_TexBind(0, NULL);
            ScFighterAsset next_tf;
            memset(&next_tf, 0, sizeof(next_tf));
            if (sc_fighter_load_mem(pf_mdl, pf_mdl_len, pf_tex, pf_tex_len, &next_tf)) {
                if (g_tf_chara[s] >= 0) {
                    sc_fighter_free(&g_tf_cache[s]);
                }
                g_tf_cache[s] = next_tf;
                g_tf_chara[s] = pf_chara;
                g_tf_costume[s] = pf_cos;
            }
            free(pf_mdl);
            free(pf_tex);
            did_work = 1;
        } else {
            free(pf_mdl);
            free(pf_tex);
        }

        if (pf_por != NULL) {
            if (pf_chara >= 0 && pf_chara != g_portrait_chara[s] && pf_chara != g_tf_portrait_chara[s]) {
                ScTexPack next_p;
                memset(&next_p, 0, sizeof(next_p));
                if (sc_tex_pack_load_mem(pf_por, pf_por_len, &next_p)) {
                    sc_tex_pack_set_wrap(&next_p, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
                    if (g_tf_portrait_chara[s] >= 0) {
                        sc_tex_pack_free(&g_tf_portraits[s]);
                    }
                    g_tf_portraits[s] = next_p;
                    g_tf_portrait_chara[s] = pf_chara;
                }
            }
            free(pf_por);
        }

        if (pf_voc != NULL) {
            if (g_audio_ok && pf_chara >= 0 && pf_chara == g_tf_chara[s] &&
                !(pf_chara == g_sfx_voice_id[s] && g_sfx_voice_jp[s] == pf_voc_jp) &&
                !(pf_chara == g_tf_voice_id[s] && g_tf_voice_jp[s] == pf_voc_jp) &&
                linearSpaceFree() >= (3584u << 10)) {
                ScAudioBank next_b;
                if (sc_audio_bank_load_mem(pf_voc, pf_voc_len, &next_b) == SC_OK) {
                    sc_audio_bank_free(&g_tf_voice_cache[s]);
                    g_tf_voice_cache[s] = next_b;
                    g_tf_voice_id[s] = pf_chara;
                    g_tf_voice_jp[s] = pf_voc_jp;
                }
                did_work = 1;
            }
            free(pf_voc);
        }

        if (did_work) {
            break; /* At most one background-to-cache promotion per frame to keep 30 FPS smooth. */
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
    promote_prefetched_to_tf_cache();
    for (int s = 0; s < 2; ++s) {
        if (g_pending_voice_chara[s] >= 0) {
            if (g_pending_voice_delay[s] > 0u) {
                g_pending_voice_delay[s]--;
            } else {
                int32_t vc = g_pending_voice_chara[s];
                uint8_t *vbuf = g_pending_voice_buf[s];
                size_t vlen = g_pending_voice_len[s];
                int8_t want_jp = (int8_t)sc_voice_lang_is_jp();
                if (vbuf == NULL && g_pf_sync_init && g_pf_thread != NULL) {
                    int keep_waiting = 0;
                    int voc_failed = 0;
                    LightLock_Lock(&g_pf_lock);
                    if (g_pf[s].chara == vc && (int8_t)g_pf[s].voice_jp == want_jp && g_pf[s].voc_ready) {
                        vbuf = g_pf[s].voc_buf;
                        vlen = g_pf[s].voc_len;
                        g_pf[s].voc_buf = NULL;
                        g_pf[s].voc_len = 0u;
                        g_pf[s].voc_ready = 0u;
                        if (!g_pf[s].mdl_ready && g_pf[s].state == PF_READY) {
                            g_pf[s].state = PF_IDLE;
                        }
                    } else if (g_pf[s].chara == vc && (int8_t)g_pf[s].voice_jp == want_jp &&
                               (g_pf[s].state == PF_PENDING || g_pf[s].state == PF_LOADING)) {
                        keep_waiting = 1;
                    } else if (g_pf[s].chara == vc && (int8_t)g_pf[s].voice_jp == want_jp && g_pf[s].voc_failed) {
                        g_pf[s].voc_failed = 0u;
                        voc_failed = 1;
                    }
                    LightLock_Unlock(&g_pf_lock);
                    if (keep_waiting) {
                        continue;
                    }
                    if (voc_failed) {
                        g_pending_voice_chara[s] = -1;
                        continue;
                    }
                    if (vbuf == NULL) {
                        pf_request_voice_only(s, vc);
                        continue;
                    }
                }
                g_pending_voice_chara[s] = -1;
                g_pending_voice_buf[s] = NULL;
                g_pending_voice_len[s] = 0u;
                if (vbuf != NULL && vlen > 0u && g_audio_ok &&
                    !(g_sfx_voice_id[s] == vc && g_sfx_voice_jp[s] == want_jp)) {
                    if (!(g_sfx_voice[s].loaded && linearSpaceFree() < (1536u << 10))) {
                        uint32_t side_mask = (s == 0) ? 0x10u : 0x20u;
                        ScAudioBank next_b;
                        if (sc_audio_bank_load_mem(vbuf, vlen, &next_b) == SC_OK) {
                            sc_audio_stop_bank(&g_audio, side_mask);
                            sc_audio_bank_free(&g_sfx_voice[s]);
                            g_sfx_voice[s] = next_b;
                            g_sfx_voice_id[s] = vc;
                            g_sfx_voice_jp[s] = want_jp;
                        }
                    }
                    free(vbuf);
                } else {
                    free(vbuf);
                    if (g_pf_thread == NULL) {
                        load_voice_bank_for_side(s, vc);
                    }
                }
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
    init_aux_pool_once();
    for (uint32_t i = 0u; i < SC_MAX_AUX_OBJS; ++i) {
        if (g_aux_slots[i].chara >= 0) {
            sc_fighter_free(&g_aux_slots[i].asset);
            g_aux_slots[i].chara = -1;
        }
        g_aux_slots[i].oid = -1;
        g_aux_pending[i].oid = -1;
        g_aux_pending[i].chara = -1;
    }
    g_pending_voice_chara[0] = -1;
    g_pending_voice_chara[1] = -1;
    for (int s = 0; s < 2; ++s) {
        free(g_pending_voice_buf[s]);
        g_pending_voice_buf[s] = NULL;
        g_pending_voice_len[s] = 0u;
    }
    if (g_pf_sync_init) {
        for (int tries = 0; tries < 200; ++tries) {
            LightLock_Lock(&g_pf_lock);
            int busy = (g_pf[0].state == PF_LOADING || g_pf[1].state == PF_LOADING);
            if (!busy) {
                for (int s = 0; s < 2; ++s) {
                    pf_free_slot_bufs(&g_pf[s]);
                    g_pf[s].state = PF_IDLE;
                }
                LightLock_Unlock(&g_pf_lock);
                break;
            }
            LightLock_Unlock(&g_pf_lock);
            svcSleepThread(1000000LL);
        }
    }
    for (int s = 0; s < 2; ++s) {
        if (g_loaded_chara[s] >= 0) {
            sc_fighter_free(&g_fighters[s]);
            g_loaded_chara[s] = -1;
            g_loaded_costume[s] = -1;
        }
        if (g_tf_chara[s] >= 0) {
            sc_fighter_free(&g_tf_cache[s]);
            g_tf_chara[s] = -1;
            g_tf_costume[s] = -1;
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
                g_sfx_voice_jp[s] = -1;
            }
            if (g_tf_voice_id[s] >= 0) {
                sc_audio_bank_free(&g_tf_voice_cache[s]);
                g_tf_voice_id[s] = -1;
                g_tf_voice_jp[s] = -1;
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
            if (g_tf_chara[s] == want && g_tf_costume[s] == want_costume) {
                ScFighterAsset tmp = g_fighters[s];
                int32_t prev = g_loaded_chara[s];
                int32_t prev_cos = g_loaded_costume[s];
                g_fighters[s] = g_tf_cache[s];
                g_loaded_chara[s] = want;
                g_loaded_costume[s] = want_costume;
                g_tf_cache[s] = tmp;
                g_tf_chara[s] = prev;
                g_tf_costume[s] = prev_cos;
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
        int32_t tf = -1;
        int32_t tf_costume = want_costume;
        int32_t team_cnt = BattleSide_GetMemberCount(s);
        if (team_cnt > 1 && team_cnt <= 5) {
            for (int32_t mi = 0; mi < team_cnt; ++mi) {
                int32_t mc = BattleSide_GetMemberChara(s, mi);
                int32_t mcos = BattleSide_GetMemberCostume(s, mi);
                if (mcos < 0) mcos = 0;
                if (mc >= 0 && mc < 161 && (mc != want || mcos != want_costume)) {
                    tf = mc;
                    tf_costume = mcos;
                    break;
                }
            }
        }
        if (tf < 0) {
            tf = sc_assets_default_transform_target(want);
            tf_costume = want_costume;
        }
        load_portrait_for_side(s, want);
        load_voice_bank_for_side(s, want);
        if (tf >= 0 && (g_tf_chara[s] != tf || g_tf_costume[s] != tf_costume)) {
            /* Prefetch partner / default transformation asynchronously during Load_RunBlocking + intro
             * so match entry never blocks on extra SD I/O while keeping in-battle swaps O(1). */
            Sc_OnTransformPrefetch(s, tf, tf_costume);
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
    if (g_pf_thread != NULL) {
        g_pf_stop = 1;
        LightEvent_Signal(&g_pf_evt);
        threadJoin(g_pf_thread, U64_MAX);
        threadFree(g_pf_thread);
        g_pf_thread = NULL;
        for (int s = 0; s < 2; ++s) {
            pf_free_slot_bufs(&g_pf[s]);
            g_pf[s].state = PF_IDLE;
        }
    }
    for (int s = 0; s < 2; ++s) {
        free(g_pending_voice_buf[s]);
        g_pending_voice_buf[s] = NULL;
        g_pending_voice_len[s] = 0u;
    }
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
    init_aux_pool_once();
    for (uint32_t i = 0u; i < SC_MAX_AUX_OBJS; ++i) {
        if (g_aux_slots[i].chara >= 0) {
            sc_fighter_free(&g_aux_slots[i].asset);
            g_aux_slots[i].chara = -1;
        }
        g_aux_slots[i].oid = -1;
    }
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
    case SC_ADX_OP_MONO:       sc_adx_set_mono(arg0); return 1;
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
    init_aux_pool_once();
    for (uint32_t i = 0u; i < SC_MAX_AUX_OBJS; ++i) {
        if (g_aux_slots[i].oid >= 0 && g_aux_slots[i].chara >= 0) {
            if (out_oid != NULL) *out_oid = g_aux_slots[i].oid;
            if (out_chara != NULL) *out_chara = g_aux_slots[i].chara;
            return &g_aux_slots[i].asset;
        }
    }
    if (out_oid != NULL) *out_oid = -1;
    if (out_chara != NULL) *out_chara = -1;
    return NULL;
}

uint32_t sc_assets_aux_count(void) {
    return SC_MAX_AUX_OBJS;
}

ScFighterAsset *sc_assets_aux(uint32_t idx, int32_t *out_oid) {
    init_aux_pool_once();
    if (idx >= SC_MAX_AUX_OBJS || g_aux_slots[idx].oid < 0 || g_aux_slots[idx].chara < 0) {
        if (out_oid != NULL) *out_oid = -1;
        return NULL;
    }
    if (out_oid != NULL) *out_oid = g_aux_slots[idx].oid;
    return &g_aux_slots[idx].asset;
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
