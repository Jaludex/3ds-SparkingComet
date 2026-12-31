#include "sc_audio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __3DS__
#include <3ds.h>
#endif

// ---- Allocator helpers (linearAlloc on 3DS so DSP can DMA directly from FCRAM) ----

static void *audio_alloc(size_t size) {
#ifdef __3DS__
    return linearAlloc(size);
#else
    return malloc(size);
#endif
}

static void audio_free(void *ptr) {
    if (ptr == NULL) {
        return;
    }
#ifdef __3DS__
    linearFree(ptr);
#else
    free(ptr);
#endif
}

static void audio_flush_dsp(ScAudioSystem *sys, const void *ptr, size_t size) {
    if (sys != NULL) {
        sys->cache_flushes++;
    }
#ifdef __3DS__
    if (ptr != NULL && size > 0u) {
        DSP_FlushDataCache(ptr, (u32)size);
    }
#else
    (void)ptr;
    (void)size;
#endif
}

// ---- Mixing & voice allocation ----

void sc_audio_calc_mix(uint8_t volume, uint8_t pan, float bus_gain, float *out_l, float *out_r) {
    float vol = (float)volume / 127.0f;
    if (vol < 0.0f) vol = 0.0f;
    if (vol > 1.0f) vol = 1.0f;
    if (bus_gain < 0.0f) bus_gain = 0.0f;
    if (bus_gain > 1.0f) bus_gain = 1.0f;

    float gain = vol * bus_gain;
    float p = (float)pan / 127.0f; // 0 = hard left, ~0.5 = center, 1 = hard right
    if (p < 0.0f) p = 0.0f;
    if (p > 1.0f) p = 1.0f;

    float l = gain * (p <= 0.5f ? 1.0f : (1.0f - p) * 2.0f);
    float r = gain * (p >= 0.5f ? 1.0f : p * 2.0f);
    if (out_l != NULL) *out_l = l;
    if (out_r != NULL) *out_r = r;
}

static int pick_sfx_channel(const ScAudioSystem *sys) {
    // Prefer an idle channel; otherwise steal the oldest non-looping SFX channel first.
    int oldest_nonloop = -1;
    uint32_t max_age_nonloop = 0u;
    int oldest = 0;
    uint32_t max_age = 0u;
    for (uint32_t i = 0u; i < SC_AUDIO_SFX_CHANNELS; ++i) {
        if (!sys->voices[i].active) {
            return (int)i;
        }
        if (!sys->voices[i].looping && sys->voices[i].age_ticks >= max_age_nonloop) {
            max_age_nonloop = sys->voices[i].age_ticks;
            oldest_nonloop = (int)i;
        }
        if (sys->voices[i].age_ticks >= max_age) {
            max_age = sys->voices[i].age_ticks;
            oldest = (int)i;
        }
    }
    return oldest_nonloop >= 0 ? oldest_nonloop : oldest;
}

static void stop_channel(ScAudioSystem *sys, uint32_t ch) {
    if (sys == NULL || ch >= SC_AUDIO_TOTAL_CHANNELS) {
        return;
    }
    sys->voices[ch].active = 0u;
    sys->voices[ch].paused = 0u;
    sys->voices[ch].handle = -1;
#ifdef __3DS__
    if (sys->ndsp_available) {
        ndspChnSetPaused((int)ch, false);
        ndspChnWaveBufClear((int)ch);
    }
#endif
}

#ifdef __3DS__
static ndspWaveBuf g_wavebufs[SC_AUDIO_TOTAL_CHANNELS];

static void submit_ndsp_voice(ScAudioSystem *sys, int ch, const uint8_t *pcm_ptr,
                              const ScAudioEntry *ent, float gl, float gr, int loop) {
    if (!sys->ndsp_available || ch < 0 || (uint32_t)ch >= SC_AUDIO_TOTAL_CHANNELS) {
        return;
    }
    ndspChnWaveBufClear(ch);
    ndspChnReset(ch);
    ndspChnSetInterp(ch, NDSP_INTERP_LINEAR);
    ndspChnSetRate(ch, (float)ent->sample_rate);
    ndspChnSetFormat(ch, ent->channels == 2u ? NDSP_FORMAT_STEREO_PCM16 : NDSP_FORMAT_MONO_PCM16);

    float mix[12];
    memset(mix, 0, sizeof(mix));
    mix[0] = gl;
    mix[1] = gr;
    ndspChnSetMix(ch, mix);

    memset(&g_wavebufs[ch], 0, sizeof(ndspWaveBuf));
    g_wavebufs[ch].data_vaddr = pcm_ptr;
    g_wavebufs[ch].nsamples = ent->sample_count;
    g_wavebufs[ch].looping = loop ? true : false;

    audio_flush_dsp(sys, pcm_ptr, ent->pcm_size);
    ndspChnWaveBufAdd(ch, &g_wavebufs[ch]);
}
#endif

// ---- Public lifecycle ----

int sc_audio_init(ScAudioSystem *sys) {
    if (sys == NULL) {
        return 0;
    }
    memset(sys, 0, sizeof(*sys));
    for (uint32_t i = 0u; i < SC_AUDIO_TOTAL_CHANNELS; ++i) {
        sys->voices[i].handle = -1;
    }
    sys->master_volume = 1.0f;
    // Leave DSP headroom so multiple simultaneous combat SFX/voices never clip.
    sys->bgm_volume = 0.50f;
    sys->sfx_volume = 0.55f;

#ifdef __3DS__
    if (R_SUCCEEDED(ndspInit())) {
        ndspSetOutputMode(NDSP_OUTPUT_STEREO);
        sys->ndsp_available = 1u;
    } else {
        sys->ndsp_available = 0u;
    }
#else
    sys->ndsp_available = 0u;
#endif
    sys->initialized = 1u;
    return 1;
}

void sc_audio_fini(ScAudioSystem *sys) {
    if (sys == NULL || !sys->initialized) {
        return;
    }
    sc_audio_stop_all(sys);
#ifdef __3DS__
    if (sys->ndsp_available) {
        ndspExit();
        sys->ndsp_available = 0u;
    }
#endif
    sys->initialized = 0u;
}

// ---- SCAD bank loading (64 KiB stdio buffering for sdmc:) ----

ScStatus sc_audio_bank_load_mem(const uint8_t *buf, size_t len, ScAudioBank *out_bank) {
    if (buf == NULL || out_bank == NULL) {
        return SC_ERR_NULL;
    }
    memset(out_bank, 0, sizeof(*out_bank));

    ScAudioHeader hdr;
    ScStatus st = sc_scad_validate(buf, len, &hdr);
    if (st != SC_OK) {
        return st;
    }

    uint8_t *copy = (uint8_t *)audio_alloc(len);
    if (copy == NULL) {
        return SC_ERR_NULL;
    }
    memcpy(copy, buf, len);
    out_bank->blob = copy;
    out_bank->blob_size = len;
    out_bank->header = hdr;
    out_bank->loaded = 1u;
    return SC_OK;
}

ScStatus sc_audio_bank_load_file(const char *path, ScAudioBank *out_bank) {
    /* shortcut: loads whole bank into linearAlloc (fits SFX banks), upgrade to double-buffer streaming in sc_audio_tick() for full-length BGM tracks. */
    if (path == NULL || out_bank == NULL) {
        return SC_ERR_NULL;
    }
    memset(out_bank, 0, sizeof(*out_bank));

    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return SC_ERR_NOT_FOUND;
    }
    // 64 KiB stdio buffer avoids multi-second sdmc: read stalls on Old 3DS.
    setvbuf(fp, NULL, _IOFBF, SC_AUDIO_STDIO_BUF_BYTES);

    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return SC_ERR_BAD_SIZE;
    }
    long fsz = ftell(fp);
    if (fsz <= 0 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return SC_ERR_BAD_SIZE;
    }

    uint8_t *buf = (uint8_t *)audio_alloc((size_t)fsz);
    if (buf == NULL) {
        fclose(fp);
        return SC_ERR_NULL;
    }
    size_t nread = fread(buf, 1u, (size_t)fsz, fp);
    fclose(fp);
    if (nread != (size_t)fsz) {
        audio_free(buf);
        return SC_ERR_BAD_SIZE;
    }

    ScAudioHeader hdr;
    ScStatus st = sc_scad_validate(buf, nread, &hdr);
    if (st != SC_OK) {
        audio_free(buf);
        return st;
    }

    out_bank->blob = buf;
    out_bank->blob_size = nread;
    out_bank->header = hdr;
    out_bank->loaded = 1u;
    return SC_OK;
}

void sc_audio_bank_free(ScAudioBank *bank) {
    if (bank == NULL) {
        return;
    }
    audio_free(bank->blob);
    memset(bank, 0, sizeof(*bank));
}

// ---- Playback ----

// O(log N) lookup on an already-validated bank (avoids re-running full-blob CRC32 per SFX trigger).
static int scad_find_in_validated_bank(const ScAudioBank *bank, uint32_t sound_id, ScAudioEntry *out_entry) {
    const uint8_t *entries = bank->blob + sizeof(ScHeader) + sizeof(ScAudioHeader);
    uint32_t lo = 0u;
    uint32_t hi = bank->header.entry_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        ScAudioEntry ent;
        memcpy(&ent, entries + (size_t)mid * sizeof(ScAudioEntry), sizeof(ent));
        if (ent.sound_id < sound_id) {
            lo = mid + 1u;
        } else if (ent.sound_id > sound_id) {
            hi = mid;
        } else {
            *out_entry = ent;
            return 1;
        }
    }
    return 0;
}

static int play_sfx_internal(ScAudioSystem *sys, const ScAudioBank *bank,
                             uint32_t bank_mask, uint32_t sound_id,
                             uint8_t volume, uint8_t pan,
                             int32_t handle, int loop_override, int deduplicate) {
    if (sys == NULL || !sys->initialized || bank == NULL || !bank->loaded) {
        return -1;
    }
    ScAudioEntry ent;
    if (!scad_find_in_validated_bank(bank, sound_id, &ent)) {
        return -1;
    }
    if (ent.sample_count == 0u) {
        return -1;
    }

    uint8_t is_loop = (loop_override >= 0)
        ? (uint8_t)(loop_override != 0)
        : ((ent.flags & SC_AUDIO_FLAG_LOOP) ? 1u : 0u);

    float gl = 0.0f;
    float gr = 0.0f;
    sc_audio_calc_mix(volume, pan, sys->master_volume * sys->sfx_volume, &gl, &gr);

    int ch = -1;
    if (deduplicate) {
        for (uint32_t i = 0u; i < SC_AUDIO_SFX_CHANNELS; ++i) {
            ScAudioVoiceState *cur = &sys->voices[i];
            if (!cur->active || cur->bank_mask != bank_mask || cur->sound_id != sound_id) {
                continue;
            }
            if (is_loop) {
                // Keep existing looping voice running in-place (prevents Ki-charge stacking/clipping).
                cur->handle = handle;
                cur->gain_l = gl;
                cur->gain_r = gr;
                cur->paused = 0u;
#ifdef __3DS__
                if (sys->ndsp_available) {
                    float mix[12];
                    memset(mix, 0, sizeof(mix));
                    mix[0] = gl;
                    mix[1] = gr;
                    ndspChnSetMix((int)i, mix);
                    ndspChnSetPaused((int)i, false);
                }
#endif
                sys->sfx_played++;
                return (int)i;
            }
            if (cur->age_ticks <= 2u) {
                // Replace rapid identical one-shot re-trigger in the same channel.
                ch = (int)i;
                break;
            }
        }
    }

    if (ch < 0) {
        ch = pick_sfx_channel(sys);
    }

    ScAudioVoiceState *v = &sys->voices[ch];
    v->sound_id = sound_id;
    v->bank_mask = bank_mask;
    v->handle = handle;
    v->sample_pos = 0u;
    v->sample_count = ent.sample_count;
    v->loop_start = ent.loop_start;
    v->loop_end = ent.loop_end;
    v->gain_l = gl;
    v->gain_r = gr;
    v->channels = ent.channels;
    v->active = 1u;
    v->looping = is_loop;
    v->paused = 0u;
    v->age_ticks = 0u;

    const uint8_t *pcm = bank->blob + sizeof(ScHeader) + ent.pcm_offset;
#ifdef __3DS__
    submit_ndsp_voice(sys, ch, pcm, &ent, gl, gr, v->looping);
#else
    audio_flush_dsp(sys, pcm, ent.pcm_size);
#endif
    sys->sfx_played++;
    return ch;
}

int sc_audio_play_sfx(ScAudioSystem *sys, const ScAudioBank *bank,
                      uint32_t sound_id, uint8_t volume, uint8_t pan) {
    return play_sfx_internal(sys, bank, 0u, sound_id, volume, pan, -1, -1, 0);
}

int sc_audio_play_voice(ScAudioSystem *sys, const ScAudioBank *bank,
                        uint32_t bank_mask, uint32_t sound_id,
                        uint8_t volume, uint8_t pan,
                        int32_t handle, int loop_override) {
    return play_sfx_internal(sys, bank, bank_mask, sound_id, volume, pan, handle, loop_override, 1);
}

void sc_audio_stop_handle(ScAudioSystem *sys, int32_t handle) {
    if (sys == NULL || !sys->initialized || handle < 0) {
        return;
    }
    for (uint32_t i = 0u; i < SC_AUDIO_SFX_CHANNELS; ++i) {
        if (sys->voices[i].active && sys->voices[i].handle == handle) {
            stop_channel(sys, i);
        }
    }
}

void sc_audio_stop_id(ScAudioSystem *sys, uint32_t bank_mask, uint32_t sound_id) {
    if (sys == NULL || !sys->initialized) {
        return;
    }
    for (uint32_t i = 0u; i < SC_AUDIO_SFX_CHANNELS; ++i) {
        ScAudioVoiceState *v = &sys->voices[i];
        if (v->active && (v->bank_mask & bank_mask) != 0u && v->sound_id == sound_id) {
            stop_channel(sys, i);
        }
    }
}

void sc_audio_stop_bank(ScAudioSystem *sys, uint32_t bank_mask) {
    if (sys == NULL || !sys->initialized) {
        return;
    }
    for (uint32_t i = 0u; i < SC_AUDIO_SFX_CHANNELS; ++i) {
        if (sys->voices[i].active && (sys->voices[i].bank_mask & bank_mask) != 0u) {
            stop_channel(sys, i);
        }
    }
}

void sc_audio_set_pause(ScAudioSystem *sys, uint32_t bank_mask, int paused) {
    if (sys == NULL || !sys->initialized) {
        return;
    }
    uint8_t p = paused ? 1u : 0u;
    for (uint32_t i = 0u; i < SC_AUDIO_SFX_CHANNELS; ++i) {
        ScAudioVoiceState *v = &sys->voices[i];
        if (v->active && (bank_mask == 0u || (v->bank_mask & bank_mask) != 0u)) {
            v->paused = p;
#ifdef __3DS__
            if (sys->ndsp_available) {
                ndspChnSetPaused((int)i, paused != 0);
            }
#endif
        }
    }
}

int sc_audio_play_bgm(ScAudioSystem *sys, const ScAudioBank *bank,
                      uint32_t sound_id, uint8_t volume) {
    if (sys == NULL || !sys->initialized || bank == NULL || !bank->loaded) {
        return 0;
    }
    ScAudioEntry ent;
    if (!scad_find_in_validated_bank(bank, sound_id, &ent)) {
        return 0;
    }
    if (ent.sample_count == 0u) {
        return 0;
    }

    float gl = 0.0f;
    float gr = 0.0f;
    sc_audio_calc_mix(volume, 64u, sys->master_volume * sys->bgm_volume, &gl, &gr);

    ScAudioVoiceState *v = &sys->voices[SC_AUDIO_BGM_CHANNEL];
    v->sound_id = sound_id;
    v->sample_pos = 0u;
    v->sample_count = ent.sample_count;
    v->loop_start = ent.loop_start;
    v->loop_end = ent.loop_end > ent.loop_start ? ent.loop_end : ent.sample_count;
    v->gain_l = gl;
    v->gain_r = gr;
    v->channels = ent.channels;
    v->active = 1u;
    v->looping = 1u;
    v->age_ticks = 0u;

    const uint8_t *pcm = bank->blob + sizeof(ScHeader) + ent.pcm_offset;
#ifdef __3DS__
    submit_ndsp_voice(sys, (int)SC_AUDIO_BGM_CHANNEL, pcm, &ent, gl, gr, 1);
#else
    audio_flush_dsp(sys, pcm, ent.pcm_size);
#endif
    sys->bgm_refills++;
    return 1;
}

void sc_audio_stop_all(ScAudioSystem *sys) {
    if (sys == NULL) {
        return;
    }
    for (uint32_t i = 0u; i < SC_AUDIO_TOTAL_CHANNELS; ++i) {
        stop_channel(sys, i);
    }
}

void sc_audio_tick(ScAudioSystem *sys, const ScAudioBank *bank) {
    if (sys == NULL || !sys->initialized) {
        return;
    }
    (void)bank;
    sys->tick_count++;

    // Advance voice positions at 60 Hz (~367 samples/tick at 22050 Hz).
    const uint32_t step = SC_AUDIO_DEFAULT_RATE / 60u;
    for (uint32_t i = 0u; i < SC_AUDIO_TOTAL_CHANNELS; ++i) {
        ScAudioVoiceState *v = &sys->voices[i];
        if (!v->active || v->paused) {
            continue;
        }
#ifdef __3DS__
        if (sys->ndsp_available && !v->looping && v->age_ticks > 0u && !ndspChnIsPlaying((int)i)) {
            v->active = 0u;
            v->handle = -1;
            continue;
        }
#endif
        v->age_ticks++;
        v->sample_pos += step;
        if (v->looping) {
            uint32_t lend = v->loop_end > v->loop_start ? v->loop_end : v->sample_count;
            if (lend > 0u && v->sample_pos >= lend) {
                uint32_t span = lend - v->loop_start;
                v->sample_pos = v->loop_start + ((v->sample_pos - v->loop_start) % (span > 0u ? span : 1u));
                if (i == SC_AUDIO_BGM_CHANNEL) {
                    sys->bgm_refills++;
                }
            }
        } else if (v->sample_pos >= v->sample_count) {
            v->active = 0u;
            v->handle = -1;
        }
    }
}

// ---- 10-minute continuous ndsp stress test harness ----

int sc_audio_run_stress_test(const ScAudioBank *bank,
                             uint32_t duration_sec,
                             ScAudioStressStats *out_stats) {
    if (bank == NULL || !bank->loaded || bank->header.entry_count == 0u) {
        return 0;
    }

    ScAudioSystem sys;
    if (!sc_audio_init(&sys)) {
        return 0;
    }

    const uint8_t *entries = bank->blob + sizeof(ScHeader) + sizeof(ScAudioHeader);
    ScAudioEntry first_ent;
    memcpy(&first_ent, entries, sizeof(first_ent));

    uint32_t errors = 0u;
    if (!sc_audio_play_bgm(&sys, bank, first_ent.sound_id, 110u)) {
        errors++;
    }

    uint32_t total_ticks = duration_sec * 60u;
    for (uint32_t t = 0u; t < total_ticks; ++t) {
        // Trigger rotating SFX every 15 frames (4 SFX/sec -> 2,400 triggers in 10 min).
        if ((t % 15u) == 0u) {
            uint32_t idx = (t / 15u) % bank->header.entry_count;
            ScAudioEntry ent;
            memcpy(&ent, entries + (size_t)idx * sizeof(ScAudioEntry), sizeof(ent));
            uint8_t pan = (uint8_t)((t * 7u) & 0x7Fu);
            if (sc_audio_play_sfx(&sys, bank, ent.sound_id, 100u, pan) < 0) {
                errors++;
            }
        }
        sc_audio_tick(&sys, bank);
#ifdef __3DS__
        if (aptMainLoop()) {
            gspWaitForVBlank();
        } else {
            break;
        }
#endif
    }

    if (out_stats != NULL) {
        out_stats->duration_sec = duration_sec;
        out_stats->ticks_executed = sys.tick_count;
        out_stats->sfx_triggers = sys.sfx_played;
        out_stats->bgm_loops = sys.bgm_refills;
        out_stats->cache_flushes = sys.cache_flushes;
        out_stats->errors = errors;
    }

    sc_audio_fini(&sys);
    return errors == 0u ? 1 : 0;
}

/* ============================================================================
 * Async CRI ADX Voice & StreamSe Player (voices_en.scvpk -> ndsp ch 12..15)
 * ============================================================================ */

#ifdef __3DS__

#include <math.h>

#define SC_ADX_NDSP_BASE_CH   12
#define SC_ADX_MAX_PACKS      6u
#define SC_ADX_BUF_FRAMES     4096u  /* 170 ms per double-buffer half at 24 kHz */
#define SC_ADX_IO_CHUNK_BLKS  128u   /* 128 * 36 B = 4608 B -> 4096 stereo frames per SD read */
#define SC_ADX_IO_CHUNK_BYTES (SC_ADX_IO_CHUNK_BLKS * 36u)

typedef struct ScvpEntry {
    uint32_t fid;
    uint32_t offset;
    uint32_t size;
} ScvpEntry;

typedef struct ScAdxPack {
    FILE      *fp;
    uint8_t   *stdio_buf;
    ScvpEntry *index;
    uint32_t   count;
} ScAdxPack;

typedef struct ScAdxSlot {
    int16_t    *pcm[2];
    uint32_t    max_channels; /* 2 for BGM/MAP (slots 0..1), 1 for SE/VOICE (slots 2..5) */
    ndspWaveBuf wbuf[2];
    /* Command mailbox (written by main thread under lock, consumed by worker thread) */
    uint8_t     req_pack;
    uint32_t    req_ofs;
    uint32_t    req_size;
    int32_t     vol_cb;     /* 0..-960 (0.1 dB units from ADXT_SetOutVol) */
    int32_t     pan;        /* -16..15 from ADXT_SetOutPan */
    uint8_t     pending_play;
    uint8_t     pending_stop;
    uint8_t     paused;
    uint8_t     mix_dirty;
    volatile uint8_t playing;
    /* Worker-owned decoder state */
    uint8_t     pack_idx;
    uint8_t     channels;
    uint8_t     has_loop;
    uint32_t    data_start_ofs;
    uint32_t    file_ofs;
    uint32_t    file_end;
    uint32_t    cur_sample;
    uint32_t    total_samples;
    uint32_t    loop_start;
    uint32_t    loop_end;
    int32_t     coef1;
    int32_t     coef2;
    int32_t     h1[2];
    int32_t     h2[2];
    uint32_t    sample_rate;
    uint8_t     active;
    uint8_t     eof;
} ScAdxSlot;

static ScAdxPack   g_adx_packs[SC_ADX_MAX_PACKS];
static uint32_t    g_adx_pack_count = 0u;
static ScAdxSlot   g_adx_slots[SC_ADX_MAX_SLOTS];
static LightLock   g_adx_lock;
static LightEvent  g_adx_ev;
static Thread      g_adx_thread = NULL;
static volatile int g_adx_quit = 0;
static int         g_adx_inited = 0;

static uint16_t adx_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8u) | (uint16_t)p[1]);
}

static uint32_t adx_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24u) | ((uint32_t)p[1] << 16u) |
           ((uint32_t)p[2] << 8u) | (uint32_t)p[3];
}

static const ScvpEntry *adx_find_entry_exact(uint32_t fid, uint8_t *out_pack_idx) {
    for (uint32_t p = 0u; p < g_adx_pack_count; ++p) {
        const ScAdxPack *pk = &g_adx_packs[p];
        uint32_t lo = 0u;
        uint32_t hi = pk->count;
        while (lo < hi) {
            uint32_t mid = lo + ((hi - lo) >> 1u);
            uint32_t mf = pk->index[mid].fid;
            if (mf == fid) {
                if (out_pack_idx != NULL) {
                    *out_pack_idx = (uint8_t)p;
                }
                return &pk->index[mid];
            }
            if (mf < fid) lo = mid + 1u;
            else          hi = mid;
        }
    }
    return NULL;
}

static const ScvpEntry *adx_find_entry(uint32_t fid, uint8_t *out_pack_idx) {
    const ScvpEntry *ent = adx_find_entry_exact(fid, out_pack_idx);
    if (ent != NULL) {
        return ent;
    }
    /* When JP voice packs are not installed on SDMC, fall back cleanly to the matching EN fid
     * instead of going silent when the user toggles Voice Language to Japanese in Options. */
    uint32_t en_fid = 0u;
    if (fid >= 0x8278u && fid < 0x8864u) {
        en_fid = fid + 0x55Cu;        /* Menu/guide/narrator voices (VOICE_LANG2_OFFSET) */
    } else if (fid >= 0x8D4Eu && fid < 0xCC32u) {
        en_fid = fid + 0x3EE4u;       /* Fighter battle voices (VOICE_CHARA_BASE -> ALT) */
    } else if (fid >= 0x10B34u && fid < 0x10B6Cu) {
        en_fid = fid + 0x38u;         /* Announcer ("FIGHT!", "K.O.!", "YOU WIN!") */
    } else if (fid >= 0x0D48u && fid < 0x4588u) {
        en_fid = fid + 0x3A98u;       /* Dragon History in-battle dialogue voices */
    }
    if (en_fid != 0u) {
        return adx_find_entry_exact(en_fid, out_pack_idx);
    }
    return NULL;
}

static void adx_apply_mix_worker(uint32_t slot_idx, int32_t vol_cb, int32_t pan) {
    float gain = 1.0f;
    if (vol_cb <= -900) {
        gain = 0.0f;
    } else if (vol_cb < 0) {
        gain = powf(10.0f, (float)vol_cb / 200.0f);
    }
    /* Balance BGM slightly below voices/SFX so character lines stay crisp on 3DS speakers. */
    gain *= (slot_idx < 2u) ? 0.68f : 0.94f;
    if (gain > 1.0f) gain = 1.0f;
    float p = (float)pan / 16.0f;
    if (p < -1.0f) p = -1.0f;
    if (p > 1.0f) p = 1.0f;
    float gl = gain * (p <= 0.0f ? 1.0f : (1.0f - p * 0.5f));
    float gr = gain * (p >= 0.0f ? 1.0f : (1.0f + p * 0.5f));
    float mix[12];
    memset(mix, 0, sizeof(mix));
    mix[0] = gl;
    mix[1] = gr;
    ndspChnSetMix(SC_ADX_NDSP_BASE_CH + (int)slot_idx, mix);
}

static uint32_t adx_decode_blocks(ScAdxSlot *s, const uint8_t *src, uint32_t src_bytes,
                                  int16_t *dst, uint32_t max_frames) {
    uint32_t out_frames = 0u;
    uint32_t pos = 0u;
    uint32_t nch = s->channels;
    uint32_t stride = 18u * nch;
    int32_t c1 = s->coef1;
    int32_t c2 = s->coef2;
    uint32_t limit = (s->has_loop && s->loop_end > s->loop_start) ? s->loop_end : s->total_samples;

    while (pos + stride <= src_bytes && out_frames < max_frames && s->cur_sample < limit) {
        uint32_t rem_in_blk = limit - s->cur_sample;
        if (rem_in_blk > 32u) rem_in_blk = 32u;
        if (out_frames + rem_in_blk > max_frames) rem_in_blk = max_frames - out_frames;

        for (uint32_t ch = 0u; ch < nch; ++ch) {
            const uint8_t *blk = src + pos + ch * 18u;
            int32_t scale = (int32_t)(adx_be16(blk) & 0x1FFFu) + 1;
            int32_t h1 = s->h1[ch];
            int32_t h2 = s->h2[ch];
            uint32_t done = 0u;
            for (uint32_t j = 2u; j < 18u && done < rem_in_blk; ++j) {
                uint8_t bv = blk[j];
                for (int k = 0; k < 2 && done < rem_in_blk; ++k) {
                    int32_t nib = (k == 0) ? ((bv >> 4) & 0x0F) : (bv & 0x0F);
                    if (nib >= 8) nib -= 16;
                    int32_t pred = (c1 * h1 + c2 * h2) >> 12;
                    int32_t val = nib * scale + pred;
                    if (val > 32767) val = 32767;
                    else if (val < -32768) val = -32768;
                    dst[(out_frames + done) * nch + ch] = (int16_t)val;
                    h2 = h1;
                    h1 = val;
                    done++;
                }
            }
            s->h1[ch] = h1;
            s->h2[ch] = h2;
        }
        out_frames += rem_in_blk;
        s->cur_sample += rem_in_blk;
        pos += stride;
    }
    return out_frames;
}

static void adx_refill_wbuf_worker(uint32_t slot_idx, int bidx, uint8_t *io_buf) {
    ScAdxSlot *s = &g_adx_slots[slot_idx];
    if (!s->active || s->eof || s->pack_idx >= g_adx_pack_count) {
        s->eof = 1u;
        return;
    }
    FILE *fp = g_adx_packs[s->pack_idx].fp;
    if (fp == NULL) {
        s->eof = 1u;
        return;
    }
    uint32_t nch = s->channels;
    uint32_t stride = 18u * nch;
    uint32_t total_decoded = 0u;

    while (total_decoded < SC_ADX_BUF_FRAMES && !s->eof) {
        uint32_t limit = (s->has_loop && s->loop_end > s->loop_start) ? s->loop_end : s->total_samples;
        if (s->cur_sample >= limit || s->file_ofs + stride > s->file_end) {
            if (s->has_loop && s->loop_end > s->loop_start) {
                uint32_t loop_blk = s->loop_start / 32u;
                s->cur_sample = loop_blk * 32u;
                s->file_ofs = s->data_start_ofs + loop_blk * stride;
                s->h1[0] = s->h2[0] = 0;
                s->h1[1] = s->h2[1] = 0;
                continue;
            }
            s->eof = 1u;
            break;
        }
        uint32_t max_f = SC_ADX_BUF_FRAMES - total_decoded;
        uint32_t want_blks = (max_f + 31u) / 32u;
        if (want_blks > SC_ADX_IO_CHUNK_BLKS) want_blks = SC_ADX_IO_CHUNK_BLKS;
        uint32_t want = want_blks * stride;
        uint32_t avail = s->file_end - s->file_ofs;
        if (want > avail) want = (avail / stride) * stride;
        if (want < stride) {
            s->eof = 1u;
            break;
        }
        if (fseek(fp, (long)s->file_ofs, SEEK_SET) != 0) {
            s->eof = 1u;
            break;
        }
        size_t got = fread(io_buf, 1u, want, fp);
        uint32_t usable = ((uint32_t)got / stride) * stride;
        if (usable < stride) {
            s->eof = 1u;
            break;
        }
        uint32_t got_frames = adx_decode_blocks(s, io_buf, usable,
                                                s->pcm[bidx] + total_decoded * nch, max_f);
        uint32_t blks_used = (got_frames + 31u) / 32u;
        s->file_ofs += blks_used * stride;
        total_decoded += got_frames;
        if (got_frames == 0u) {
            s->eof = 1u;
            break;
        }
    }

    if (total_decoded == 0u) {
        return;
    }
    DSP_FlushDataCache(s->pcm[bidx], total_decoded * nch * sizeof(int16_t));
    memset(&s->wbuf[bidx], 0, sizeof(ndspWaveBuf));
    s->wbuf[bidx].data_vaddr = s->pcm[bidx];
    s->wbuf[bidx].nsamples = total_decoded;
    s->wbuf[bidx].looping = false;
    ndspChnWaveBufAdd(SC_ADX_NDSP_BASE_CH + (int)slot_idx, &s->wbuf[bidx]);
}

static void adx_start_slot_worker(uint32_t slot_idx, uint8_t pack_idx, uint32_t ofs, uint32_t size,
                                  int32_t vol_cb, int32_t pan, uint8_t paused, uint8_t *io_buf) {
    ScAdxSlot *s = &g_adx_slots[slot_idx];
    int ch = SC_ADX_NDSP_BASE_CH + (int)slot_idx;
    ndspChnWaveBufClear(ch);
    s->active = 0u;
    s->eof = 1u;

    if (pack_idx >= g_adx_pack_count || g_adx_packs[pack_idx].fp == NULL ||
        size < 24u || size > UINT32_MAX - ofs ||
        fseek(g_adx_packs[pack_idx].fp, (long)ofs, SEEK_SET) != 0) {
        s->playing = 0u;
        return;
    }
    uint8_t hdr[56];
    size_t hdr_read = (size < sizeof(hdr)) ? size : sizeof(hdr);
    if (fread(hdr, 1u, hdr_read, g_adx_packs[pack_idx].fp) < 24u) {
        s->playing = 0u;
        return;
    }
    uint8_t nch = hdr[7];
    if (adx_be16(hdr) != 0x8000u || hdr[4] != 3u || hdr[5] != 18u || hdr[6] != 4u ||
        (nch != 1u && nch != 2u) || nch > s->max_channels) {
        s->playing = 0u;
        return;
    }
    uint32_t data_ofs = (uint32_t)adx_be16(hdr + 2) + 4u;
    uint32_t rate = adx_be32(hdr + 8);
    uint32_t total_samples = adx_be32(hdr + 12);
    uint16_t hp = adx_be16(hdr + 16);
    uint8_t ver = hdr[18];
    if (data_ofs >= size || rate < 4000u || rate > 48000u || total_samples == 0u) {
        s->playing = 0u;
        return;
    }

    s->has_loop = 0u;
    s->loop_start = 0u;
    s->loop_end = total_samples;
    if (ver == 3u && data_ofs >= 40u && hdr_read >= 40u && adx_be32(hdr + 24) != 0u) {
        s->has_loop = 1u;
        s->loop_start = adx_be32(hdr + 28);
        s->loop_end = adx_be32(hdr + 36);
    } else if (ver == 4u && data_ofs >= 52u && hdr_read >= 52u && adx_be32(hdr + 36) != 0u) {
        s->has_loop = 1u;
        s->loop_start = adx_be32(hdr + 40);
        s->loop_end = adx_be32(hdr + 48);
    }
    if (s->loop_end > total_samples) s->loop_end = total_samples;

    double a = sqrt(2.0) - cos(2.0 * 3.14159265358979323846 * (double)hp / (double)rate);
    double b = sqrt(2.0) - 1.0;
    double c = (a - sqrt((a + b) * (a - b))) / b;
    s->coef1 = (int32_t)floor(c * 8192.0);
    s->coef2 = (int32_t)floor(-(c * c) * 4096.0);
    s->h1[0] = s->h2[0] = 0;
    s->h1[1] = s->h2[1] = 0;
    s->pack_idx = pack_idx;
    s->channels = nch;
    s->sample_rate = rate;
    s->data_start_ofs = ofs + data_ofs;
    s->file_ofs = s->data_start_ofs;
    s->file_end = ofs + size;
    s->cur_sample = 0u;
    s->total_samples = total_samples;
    s->active = 1u;
    s->eof = 0u;

    ndspChnReset(ch);
    ndspChnSetInterp(ch, NDSP_INTERP_LINEAR);
    ndspChnSetRate(ch, (float)rate);
    ndspChnSetFormat(ch, (nch == 2u) ? NDSP_FORMAT_STEREO_PCM16 : NDSP_FORMAT_MONO_PCM16);
    adx_apply_mix_worker(slot_idx, vol_cb, pan);
    ndspChnSetPaused(ch, paused != 0u);

    adx_refill_wbuf_worker(slot_idx, 0, io_buf);
    if (!s->eof) {
        adx_refill_wbuf_worker(slot_idx, 1, io_buf);
    }
}

static void adx_worker_main(void *arg) {
    (void)arg;
    uint8_t *io_buf = (uint8_t *)malloc(SC_ADX_IO_CHUNK_BYTES);
    if (io_buf == NULL) {
        return;
    }
    while (!g_adx_quit) {
        int any_active = 0;
        for (uint32_t i = 0u; i < SC_ADX_MAX_SLOTS; ++i) {
            ScAdxSlot *s = &g_adx_slots[i];
            int do_play = 0;
            int do_stop = 0;
            int do_mix = 0;
            uint8_t req_pk = 0u;
            uint32_t req_ofs = 0u, req_sz = 0u;
            int32_t vol = 0, pan = 0;
            uint8_t paused = 0u;

            LightLock_Lock(&g_adx_lock);
            if (s->pending_stop) {
                do_stop = 1;
                s->pending_stop = 0u;
                s->pending_play = 0u;
            } else if (s->pending_play) {
                do_play = 1;
                req_pk = s->req_pack;
                req_ofs = s->req_ofs;
                req_sz = s->req_size;
                vol = s->vol_cb;
                pan = s->pan;
                paused = s->paused;
                s->pending_play = 0u;
                s->mix_dirty = 0u;
            } else if (s->mix_dirty) {
                do_mix = 1;
                vol = s->vol_cb;
                pan = s->pan;
                paused = s->paused;
                s->mix_dirty = 0u;
            }
            LightLock_Unlock(&g_adx_lock);

            int ch = SC_ADX_NDSP_BASE_CH + (int)i;
            if (do_stop) {
                ndspChnWaveBufClear(ch);
                s->active = 0u;
                s->eof = 1u;
                s->playing = 0u;
            } else if (do_play) {
                adx_start_slot_worker(i, req_pk, req_ofs, req_sz, vol, pan, paused, io_buf);
            } else if (do_mix && s->active) {
                adx_apply_mix_worker(i, vol, pan);
                ndspChnSetPaused(ch, paused != 0u);
            }

            if (s->active) {
                any_active = 1;
                if (!s->eof) {
                    for (int b = 0; b < 2; ++b) {
                        if (s->wbuf[b].status == NDSP_WBUF_DONE || s->wbuf[b].status == NDSP_WBUF_FREE) {
                            adx_refill_wbuf_worker(i, b, io_buf);
                        }
                    }
                }
                int w0_busy = (s->wbuf[0].status == NDSP_WBUF_QUEUED || s->wbuf[0].status == NDSP_WBUF_PLAYING);
                int w1_busy = (s->wbuf[1].status == NDSP_WBUF_QUEUED || s->wbuf[1].status == NDSP_WBUF_PLAYING);
                if (s->eof && !w0_busy && !w1_busy && !ndspChnIsPlaying(ch)) {
                    s->active = 0u;
                    s->playing = 0u;
                }
            }
        }
        if (any_active) {
            LightEvent_WaitTimeout(&g_adx_ev, 15000000LL);
        } else {
            LightEvent_WaitTimeout(&g_adx_ev, 60000000LL);
        }
    }
    free(io_buf);
}

static int adx_load_pack_file(const char *scvpk_path) {
    if (scvpk_path == NULL || g_adx_pack_count >= SC_ADX_MAX_PACKS) {
        return 0;
    }
    FILE *fp = fopen(scvpk_path, "rb");
    if (fp == NULL) {
        return 0;
    }
    uint8_t *sbuf = (uint8_t *)malloc(32u << 10);
    if (sbuf != NULL) {
        setvbuf(fp, (char *)sbuf, _IOFBF, 32u << 10);
    }
    uint8_t hdr[16];
    if (fread(hdr, 1u, sizeof(hdr), fp) != sizeof(hdr) || memcmp(hdr, "SCVP", 4) != 0) {
        fclose(fp);
        free(sbuf);
        return 0;
    }
    uint32_t count = 0u;
    memcpy(&count, hdr + 8, sizeof(count));
    if (count == 0u || count > 65536u) {
        fclose(fp);
        free(sbuf);
        return 0;
    }
    ScvpEntry *idx = (ScvpEntry *)malloc((size_t)count * sizeof(ScvpEntry));
    if (idx == NULL || fread(idx, sizeof(ScvpEntry), count, fp) != count) {
        free(idx);
        fclose(fp);
        free(sbuf);
        return 0;
    }
    long file_len = -1;
    if (fseek(fp, 0L, SEEK_END) == 0) {
        file_len = ftell(fp);
    }
    if (file_len > 0) {
        uint64_t fsz = (uint64_t)file_len;
        for (uint32_t i = 0u; i < count; ++i) {
            if ((uint64_t)idx[i].offset > fsz || (uint64_t)idx[i].size > fsz - (uint64_t)idx[i].offset) {
                free(idx);
                fclose(fp);
                free(sbuf);
                return 0;
            }
        }
    }
    ScAdxPack *pk = &g_adx_packs[g_adx_pack_count++];
    pk->fp = fp;
    pk->stdio_buf = sbuf;
    pk->index = idx;
    pk->count = count;
    return 1;
}

int sc_adx_init(const char *scvpk_path) {
    if (g_adx_inited) {
        return 1;
    }
    memset(g_adx_packs, 0, sizeof(g_adx_packs));
    g_adx_pack_count = 0u;
    if (scvpk_path != NULL) {
        (void)adx_load_pack_file(scvpk_path);
    }

    memset(g_adx_slots, 0, sizeof(g_adx_slots));
    for (uint32_t i = 0u; i < SC_ADX_MAX_SLOTS; ++i) {
        uint32_t nch = (i < 2u) ? 2u : 1u; /* Slots 0..1 (BGM/MAP) stereo; 2..5 (SE/VOICE) mono */
        size_t bsz = (size_t)SC_ADX_BUF_FRAMES * nch * sizeof(int16_t);
        g_adx_slots[i].max_channels = nch;
        g_adx_slots[i].pcm[0] = (int16_t *)linearAlloc(bsz);
        g_adx_slots[i].pcm[1] = (int16_t *)linearAlloc(bsz);
        if (g_adx_slots[i].pcm[0] == NULL || g_adx_slots[i].pcm[1] == NULL) {
            sc_adx_fini();
            return 0;
        }
    }

    g_adx_quit = 0;
    LightLock_Init(&g_adx_lock);
    LightEvent_Init(&g_adx_ev, RESET_ONESHOT);
    int32_t prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    g_adx_thread = threadCreate(adx_worker_main, NULL, 16u << 10, prio + 2, -2, false);
    if (g_adx_thread == NULL) {
        sc_adx_fini();
        return 0;
    }
    g_adx_inited = 1;
    return 1;
}

int sc_adx_add_pack(const char *scvpk_path) {
    if (!g_adx_inited) {
        return sc_adx_init(scvpk_path);
    }
    LightLock_Lock(&g_adx_lock);
    int ok = adx_load_pack_file(scvpk_path);
    LightLock_Unlock(&g_adx_lock);
    return ok;
}

void sc_adx_fini(void) {
    if (g_adx_thread != NULL) {
        g_adx_quit = 1;
        LightEvent_Signal(&g_adx_ev);
        threadJoin(g_adx_thread, U64_MAX);
        threadFree(g_adx_thread);
        g_adx_thread = NULL;
    }
    for (uint32_t i = 0u; i < SC_ADX_MAX_SLOTS; ++i) {
        ndspChnWaveBufClear(SC_ADX_NDSP_BASE_CH + (int)i);
        if (g_adx_slots[i].pcm[0] != NULL) {
            linearFree(g_adx_slots[i].pcm[0]);
            g_adx_slots[i].pcm[0] = NULL;
        }
        if (g_adx_slots[i].pcm[1] != NULL) {
            linearFree(g_adx_slots[i].pcm[1]);
            g_adx_slots[i].pcm[1] = NULL;
        }
    }
    for (uint32_t p = 0u; p < g_adx_pack_count; ++p) {
        if (g_adx_packs[p].fp != NULL) {
            fclose(g_adx_packs[p].fp);
        }
        free(g_adx_packs[p].index);
        free(g_adx_packs[p].stdio_buf);
    }
    memset(g_adx_packs, 0, sizeof(g_adx_packs));
    g_adx_pack_count = 0u;
    g_adx_inited = 0;
}

int sc_adx_play(uint32_t slot, uint32_t global_fid, int32_t vol_cb, int32_t pan, int paused) {
    if (!g_adx_inited || slot >= SC_ADX_MAX_SLOTS) {
        return 0;
    }
    uint8_t pk_idx = 0u;
    const ScvpEntry *e = adx_find_entry(global_fid, &pk_idx);
    if (e == NULL) {
        return 0;
    }
    LightLock_Lock(&g_adx_lock);
    ScAdxSlot *s = &g_adx_slots[slot];
    s->req_pack = pk_idx;
    s->req_ofs = e->offset;
    s->req_size = e->size;
    s->vol_cb = vol_cb;
    s->pan = pan;
    s->paused = paused ? 1u : 0u;
    s->pending_stop = 0u;
    s->pending_play = 1u;
    s->playing = 1u;
    LightLock_Unlock(&g_adx_lock);
    LightEvent_Signal(&g_adx_ev);
    return 1;
}

void sc_adx_stop(uint32_t slot) {
    if (!g_adx_inited || slot >= SC_ADX_MAX_SLOTS) {
        return;
    }
    LightLock_Lock(&g_adx_lock);
    g_adx_slots[slot].pending_stop = 1u;
    g_adx_slots[slot].pending_play = 0u;
    g_adx_slots[slot].playing = 0u;
    LightLock_Unlock(&g_adx_lock);
    LightEvent_Signal(&g_adx_ev);
}

void sc_adx_pause(uint32_t slot, int paused) {
    if (!g_adx_inited || slot >= SC_ADX_MAX_SLOTS) {
        return;
    }
    LightLock_Lock(&g_adx_lock);
    g_adx_slots[slot].paused = paused ? 1u : 0u;
    g_adx_slots[slot].mix_dirty = 1u;
    LightLock_Unlock(&g_adx_lock);
    LightEvent_Signal(&g_adx_ev);
}

void sc_adx_set_vol(uint32_t slot, int32_t vol_cb) {
    if (!g_adx_inited || slot >= SC_ADX_MAX_SLOTS) {
        return;
    }
    LightLock_Lock(&g_adx_lock);
    g_adx_slots[slot].vol_cb = vol_cb;
    g_adx_slots[slot].mix_dirty = 1u;
    LightLock_Unlock(&g_adx_lock);
    LightEvent_Signal(&g_adx_ev);
}

void sc_adx_set_pan(uint32_t slot, int32_t pan) {
    if (!g_adx_inited || slot >= SC_ADX_MAX_SLOTS) {
        return;
    }
    LightLock_Lock(&g_adx_lock);
    g_adx_slots[slot].pan = pan;
    g_adx_slots[slot].mix_dirty = 1u;
    LightLock_Unlock(&g_adx_lock);
    LightEvent_Signal(&g_adx_ev);
}

int sc_adx_is_playing(uint32_t slot) {
    if (!g_adx_inited || slot >= SC_ADX_MAX_SLOTS) {
        return 0;
    }
    return __atomic_load_n(&g_adx_slots[slot].playing, __ATOMIC_RELAXED) ? 1 : 0;
}

void sc_adx_set_mono(int mono) {
    ndspSetOutputMode(mono ? NDSP_OUTPUT_MONO : NDSP_OUTPUT_STEREO);
}

#else /* Host stubs */

int sc_adx_init(const char *scvpk_path) { (void)scvpk_path; return 0; }
int sc_adx_add_pack(const char *scvpk_path) { (void)scvpk_path; return 0; }
void sc_adx_fini(void) {}
int sc_adx_play(uint32_t slot, uint32_t global_fid, int32_t vol_cb, int32_t pan, int paused) {
    (void)slot; (void)global_fid; (void)vol_cb; (void)pan; (void)paused; return 0;
}
void sc_adx_stop(uint32_t slot) { (void)slot; }
void sc_adx_pause(uint32_t slot, int paused) { (void)slot; (void)paused; }
void sc_adx_set_vol(uint32_t slot, int32_t vol_cb) { (void)slot; (void)vol_cb; }
void sc_adx_set_pan(uint32_t slot, int32_t pan) { (void)slot; (void)pan; }
int sc_adx_is_playing(uint32_t slot) { (void)slot; return 0; }
void sc_adx_set_mono(int mono) { (void)mono; }

#endif /* __3DS__ */
