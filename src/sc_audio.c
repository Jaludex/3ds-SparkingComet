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
    // Prefer an idle channel; otherwise steal the oldest active SFX channel.
    int oldest = 0;
    uint32_t max_age = 0u;
    for (uint32_t i = 0u; i < SC_AUDIO_SFX_CHANNELS; ++i) {
        if (!sys->voices[i].active) {
            return (int)i;
        }
        if (sys->voices[i].age_ticks >= max_age) {
            max_age = sys->voices[i].age_ticks;
            oldest = (int)i;
        }
    }
    return oldest;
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
    sys->master_volume = 1.0f;
    sys->bgm_volume = 0.85f;
    sys->sfx_volume = 1.0f;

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

int sc_audio_play_sfx(ScAudioSystem *sys, const ScAudioBank *bank,
                      uint32_t sound_id, uint8_t volume, uint8_t pan) {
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

    int ch = pick_sfx_channel(sys);
    float gl = 0.0f;
    float gr = 0.0f;
    sc_audio_calc_mix(volume, pan, sys->master_volume * sys->sfx_volume, &gl, &gr);

    ScAudioVoiceState *v = &sys->voices[ch];
    v->sound_id = sound_id;
    v->sample_pos = 0u;
    v->sample_count = ent.sample_count;
    v->loop_start = ent.loop_start;
    v->loop_end = ent.loop_end;
    v->gain_l = gl;
    v->gain_r = gr;
    v->channels = ent.channels;
    v->active = 1u;
    v->looping = (ent.flags & SC_AUDIO_FLAG_LOOP) ? 1u : 0u;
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
        sys->voices[i].active = 0u;
#ifdef __3DS__
        if (sys->ndsp_available) {
            ndspChnWaveBufClear((int)i);
        }
#endif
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
        if (!v->active) {
            continue;
        }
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
