#include "sc_audio.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *build_test_scad_bank(size_t *out_len) {
    // 3 entries: mono SFX (4096 samples > 8 ticks), stereo looping BGM (2048 frames), mono SFX (512 samples).
    const uint32_t s0 = 4096u;
    const uint32_t s1 = 2048u;
    const uint32_t s2 = 512u;
    const uint32_t sz0 = s0 * 1u * 2u;
    const uint32_t sz1 = s1 * 2u * 2u;
    const uint32_t sz2 = s2 * 1u * 2u;

    const uint32_t data_ofs = (uint32_t)(sizeof(ScAudioHeader) + 3u * sizeof(ScAudioEntry));
    const size_t payload_sz = (size_t)data_ofs + sz0 + sz1 + sz2;
    uint8_t *blob = (uint8_t *)calloc(1u, sizeof(ScHeader) + payload_sz);
    assert(blob != NULL);

    uint8_t *payload = blob + sizeof(ScHeader);
    ScAudioHeader ah = {
        .entry_count = 3u,
        .sample_rate = SC_AUDIO_DEFAULT_RATE,
        .data_offset = data_ofs,
        .reserved = 0u,
    };
    ScAudioEntry ents[3] = {
        { 1u, data_ofs, sz0, s0, 0u, s0, 1u, 0u, SC_AUDIO_DEFAULT_RATE },
        { 2u, data_ofs + sz0, sz1, s1, 128u, s1, 2u, SC_AUDIO_FLAG_LOOP | SC_AUDIO_FLAG_STREAM, SC_AUDIO_DEFAULT_RATE },
        { 3u, data_ofs + sz0 + sz1, sz2, s2, 0u, s2, 1u, 0u, SC_AUDIO_DEFAULT_RATE },
    };
    memcpy(payload, &ah, sizeof(ah));
    memcpy(payload + sizeof(ah), ents, sizeof(ents));

    // Fill synthetic PCM16 ramp so ASan validates every byte.
    int16_t *pcm = (int16_t *)(payload + data_ofs);
    size_t total_i16 = (sz0 + sz1 + sz2) / 2u;
    for (size_t i = 0u; i < total_i16; ++i) {
        pcm[i] = (int16_t)(((int)(i % 64u) - 32) * 256);
    }

    ScHeader hdr = {
        .magic = SC_MAGIC_SCAD,
        .version = SC_FORMAT_VERSION,
        .flags = 0u,
        .payload_size = (uint32_t)payload_sz,
        .crc32 = sc_crc32(payload, payload_sz),
    };
    memcpy(blob, &hdr, sizeof(hdr));
    *out_len = sizeof(ScHeader) + payload_sz;
    return blob;
}

static void test_mix_and_panning(void) {
    float l = 0.0f, r = 0.0f;
    sc_audio_calc_mix(127u, 64u, 1.0f, &l, &r);
    assert(l > 0.98f && r > 0.98f);

    sc_audio_calc_mix(127u, 0u, 1.0f, &l, &r);
    assert(l > 0.99f && r < 0.01f);

    sc_audio_calc_mix(127u, 127u, 1.0f, &l, &r);
    assert(l < 0.01f && r > 0.99f);

    sc_audio_calc_mix(0u, 64u, 1.0f, &l, &r);
    assert(l == 0.0f && r == 0.0f);
}

static void test_playback_voice_stealing_and_10min_stress(void) {
    size_t len = 0u;
    uint8_t *raw = build_test_scad_bank(&len);

    ScAudioBank bank;
    assert(sc_audio_bank_load_mem(raw, len, &bank) == SC_OK);
    free(raw);

    ScAudioSystem sys;
    assert(sc_audio_init(&sys) == 1);

    // Fill all 8 SFX slots and verify 9th trigger steals oldest channel cleanly.
    for (uint32_t i = 0u; i < SC_AUDIO_SFX_CHANNELS; ++i) {
        int ch = sc_audio_play_sfx(&sys, &bank, 1u, 100u, 64u);
        assert(ch == (int)i);
        sc_audio_tick(&sys, &bank);
    }
    int stolen = sc_audio_play_sfx(&sys, &bank, 3u, 127u, 32u);
    assert(stolen == 0); // Channel 0 was the oldest active voice.
    assert(sc_audio_play_sfx(&sys, &bank, 999u, 100u, 64u) == -1);

    assert(sc_audio_play_bgm(&sys, &bank, 2u, 100u) == 1);
    assert(sys.voices[SC_AUDIO_BGM_CHANNEL].active == 1u);
    assert(sys.cache_flushes >= SC_AUDIO_SFX_CHANNELS + 2u);
    sc_audio_fini(&sys);

    // 10-minute (600 s = 36,000 ticks at 60 Hz) continuous stress run under ASan+UBSan.
    ScAudioStressStats stats;
    memset(&stats, 0, sizeof(stats));
    assert(sc_audio_run_stress_test(&bank, 600u, &stats) == 1);
    assert(stats.errors == 0u);
    assert(stats.ticks_executed == 600u * 60u);
    assert(stats.sfx_triggers == (600u * 60u) / 15u);
    assert(stats.bgm_loops > 100u);
    assert(stats.cache_flushes == stats.sfx_triggers + 1u);

    sc_audio_bank_free(&bank);
}

int main(void) {
    test_mix_and_panning();
    test_playback_voice_stealing_and_10min_stress();
    printf("test_audio: PASS\n");
    return 0;
}
