#ifndef SC_AUDIO_H
#define SC_AUDIO_H

#include <stddef.h>
#include <stdint.h>

#include "sc_formats.h"

/*
 * Native Old 3DS ndsp PCM16 audio subsystem (22050 Hz, 0 ADPCM).
 * Design rules from 3ds-wii-port-patterns:
 * - Always stream/play PCM16 via ndsp (avoids random ADPCM hardware hangs).
 * - Use 64 KiB stdio buffering (setvbuf _IOFBF) for sdmc: reads.
 * - Call DSP_FlushDataCache() after writing PCM buffers in linearAlloc.
 * - Keep audio state strictly isolated from combat simulation RNG.
 */

#define SC_AUDIO_SFX_CHANNELS      8u
#define SC_AUDIO_BGM_CHANNEL       8u
#define SC_AUDIO_TOTAL_CHANNELS    9u
#define SC_AUDIO_STDIO_BUF_BYTES   (64u << 10)  /* 64 KiB sdmc: read buffer */
#define SC_AUDIO_STREAM_BUF_FRAMES 4096u        /* ~185 ms per double-buffer half at 22050 Hz */

typedef struct ScAudioVoiceState {
    uint32_t sound_id;
    uint32_t bank_mask;
    int32_t handle;
    uint32_t sample_pos;
    uint32_t sample_count;
    uint32_t loop_start;
    uint32_t loop_end;
    float gain_l;
    float gain_r;
    uint16_t channels;
    uint8_t active;
    uint8_t looping;
    uint8_t paused;
    uint8_t _pad[3];
    uint32_t age_ticks;
} ScAudioVoiceState;

typedef struct ScAudioBank {
    uint8_t *blob;          /* Owned PCM16+header buffer (linearAlloc on 3DS, malloc on host) */
    size_t blob_size;
    ScAudioHeader header;
    uint8_t loaded;
    uint8_t _pad[3];
} ScAudioBank;

typedef struct ScAudioSystem {
    ScAudioVoiceState voices[SC_AUDIO_TOTAL_CHANNELS];
    float master_volume;    /* 0.0f .. 1.0f */
    float bgm_volume;       /* 0.0f .. 1.0f */
    float sfx_volume;       /* 0.0f .. 1.0f */
    uint32_t tick_count;
    uint32_t cache_flushes; /* Diagnostic counter of DSP_FlushDataCache calls */
    uint32_t sfx_played;
    uint32_t bgm_refills;
    uint8_t initialized;
    uint8_t ndsp_available;
    uint8_t _pad[2];
} ScAudioSystem;

typedef struct ScAudioStressStats {
    uint32_t duration_sec;
    uint32_t ticks_executed;
    uint32_t sfx_triggers;
    uint32_t bgm_loops;
    uint32_t cache_flushes;
    uint32_t errors;
} ScAudioStressStats;

/* Compute stereo channel gains from BT3 volume (0..127) and pan (0..127, 64=center). */
void sc_audio_calc_mix(uint8_t volume, uint8_t pan, float bus_gain, float *out_l, float *out_r);

/* Initialize / shutdown the audio subsystem (ndspInit/ndspExit on 3DS, portable mixer on host). */
int sc_audio_init(ScAudioSystem *sys);
void sc_audio_fini(ScAudioSystem *sys);

/* Load and validate a cooked .scaud bank from disk using 64 KiB stdio buffering. */
ScStatus sc_audio_bank_load_file(const char *path, ScAudioBank *out_bank);

/* Load and validate a cooked SCAD bank from an existing memory buffer (copies into owned buffer). */
ScStatus sc_audio_bank_load_mem(const uint8_t *buf, size_t len, ScAudioBank *out_bank);

/* Free bank memory (linearFree on 3DS, free on host). */
void sc_audio_bank_free(ScAudioBank *bank);

/* Play an SFX entry by sound_id (returns channel index 0..7, or -1 on error). */
int sc_audio_play_sfx(ScAudioSystem *sys, const ScAudioBank *bank,
                      uint32_t sound_id, uint8_t volume, uint8_t pan);

/*
 * Play a BT3-tracked voice with bank_mask, handle, and explicit loop control
 * (loop_override < 0 uses bank entry flag). Deduplicates active loops and rapid
 * identical re-triggers on the same channel to prevent clipping/stacking.
 */
int sc_audio_play_voice(ScAudioSystem *sys, const ScAudioBank *bank,
                        uint32_t bank_mask, uint32_t sound_id,
                        uint8_t volume, uint8_t pan,
                        int32_t handle, int loop_override);

/* Stop/pause helpers matching BT3 Snd_StopHandle / Snd_StopSe / Snd_StopBank / Snd_SetPause. */
void sc_audio_stop_handle(ScAudioSystem *sys, int32_t handle);
void sc_audio_stop_id(ScAudioSystem *sys, uint32_t bank_mask, uint32_t sound_id);
void sc_audio_stop_bank(ScAudioSystem *sys, uint32_t bank_mask);
void sc_audio_set_pause(ScAudioSystem *sys, uint32_t bank_mask, int paused);

/* Start looping BGM playback on the dedicated BGM channel (returns 1 on success, 0 on failure). */
int sc_audio_play_bgm(ScAudioSystem *sys, const ScAudioBank *bank,
                      uint32_t sound_id, uint8_t volume);

/* Stop all active voices cleanly. */
void sc_audio_stop_all(ScAudioSystem *sys);

/* Advance audio streaming/voice state by one 60 Hz frame. */
void sc_audio_tick(ScAudioSystem *sys, const ScAudioBank *bank);

/*
 * Run a continuous stress test (e.g., 600s = 10 min for Phase 3 kill-gate) cycling
 * looping BGM and periodic SFX triggers without ndsp hangs or memory leaks.
 * Returns 1 if errors == 0, 0 otherwise.
 */
int sc_audio_run_stress_test(const ScAudioBank *bank,
                             uint32_t duration_sec,
                             ScAudioStressStats *out_stats);

/*
 * Async CRI ADX BGM, voice & StreamSe player backed by indexed .scvpk packs (voices_en.scvpk + bgm.scvpk).
 * Uses 6 dedicated ndsp channels (12..17: BGM, MAP, SE0, SE1, VOICE0, VOICE1) with 128 KiB total
 * linear FCRAM double-buffers, stereo+loop support, and a background libctru thread.
 */
#define SC_ADX_MAX_SLOTS 6u

int  sc_adx_init(const char *scvpk_path);
int  sc_adx_add_pack(const char *scvpk_path);
void sc_adx_fini(void);
int  sc_adx_play(uint32_t slot, uint32_t global_fid, int32_t vol_cb, int32_t pan, int paused);
void sc_adx_stop(uint32_t slot);
void sc_adx_pause(uint32_t slot, int paused);
void sc_adx_set_vol(uint32_t slot, int32_t vol_cb);
void sc_adx_set_pan(uint32_t slot, int32_t pan);
int  sc_adx_is_playing(uint32_t slot);
void sc_adx_set_mono(int mono);

#endif /* SC_AUDIO_H */
