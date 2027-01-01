#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bt3_headless_sim.h"
#include "bt3_platform.h"
#include "sc_formats.h"

extern void Vu0_Init(void);
extern void Heap_Init(void);
extern void *Heap_Alloc(int32_t size, uint32_t align, int32_t from_tail, int32_t heap);
extern void Heap_Free(void *ptr);

extern void Rand_Init(void);
extern void Rand_SeedFloat(float seed);
extern uint32_t Rand_Next(void);
extern int32_t Port_Rand(void);
extern float Rand_Float01(void);

extern void *sceGsSyncVCallback(void *handler);
extern void ADXM_WaitVsync(void);
extern int32_t sceGsSyncV(int32_t mode);
extern int32_t func_002967C0(int32_t block, int32_t cmd, ...);
extern int Port_StageBufSize(void);
extern ScStatus sc_scdb_hydrate(const uint8_t *buf, size_t buf_len);

static int32_t g_test_vsync_calls = 0;
static int32_t test_vsync_cb(int32_t cause) {
    (void)cause;
    g_test_vsync_calls++;
    return 0;
}

static int run_unit_tests(void) {
    assert(sizeof(void *) == 4u && sizeof(uint64_t) == 8u);

    /* NIST FIPS 180-4 SHA-256("abc") test vector. */
    ScSha256Ctx sha;
    uint8_t dig[32];
    char hex[65];
    sc_sha256_init(&sha);
    sc_sha256_update(&sha, "abc", 3u);
    sc_sha256_final(&sha, dig);
    sc_sha256_hex(dig, hex);
    assert(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);

    /* Vsync callback dispatch and SPU DMA status / stage buffer invariants. */
    g_test_vsync_calls = 0;
    uint32_t vb0 = sc_bt3_vblanks();
    void *prev_cb = sceGsSyncVCallback((void *)(uintptr_t)test_vsync_cb);
    ADXM_WaitVsync();
    sceGsSyncV(0);
    assert(g_test_vsync_calls == 2);
    assert(sc_bt3_vblanks() == vb0 + 2u);
    (void)sceGsSyncVCallback(prev_cb);
    assert(func_002967C0(1, 0x80F0, 1, 0) == 1);
    assert(func_002967C0(1, 0x80D0, 1, 0) == 0);
    assert(Port_StageBufSize() == 0x6CB800);

    /* Corrupt/truncated SCDB rejection. */
    uint8_t bad_scdb[8] = { 0 };
    assert(sc_scdb_hydrate(NULL, 0u) != SC_OK);
    assert(sc_scdb_hydrate(bad_scdb, sizeof(bad_scdb)) != SC_OK);

    sc_bt3_set_heap_size(19u * 1024u * 1024u);
    Vu0_Init();
    Heap_Init();

    uint32_t used_before = 0u;
    uint32_t total = 0u;
    sc_bt3_heap_stats(&used_before, &total);
    assert(total > 0u && total <= 20u * 1024u * 1024u);
    assert(sc_bt3_heap_failed_allocs() == 0);

    void *blk = Heap_Alloc(4096, 64u, 0, 0);
    assert(blk != NULL && (((uintptr_t)blk & 63u) == 0u));
    memset(blk, 0x5A, 4096);
    uint32_t used_mid = 0u;
    sc_bt3_heap_stats(&used_mid, &total);
    assert(used_mid > used_before);
    uint32_t peak_mid = sc_bt3_heap_peak();
    assert(peak_mid >= used_mid);
    Heap_Free(blk);
    assert(sc_bt3_heap_peak() >= peak_mid);
    assert(sc_bt3_heap_failed_allocs() == 0);

    sc_bt3_set_seed(0x12345678u);
    Rand_SeedFloat(0.1234141f);
    Rand_Init();
    uint32_t mt_a[4];
    int32_t lcg_a[4];
    float f_a[4];
    for (int i = 0; i < 4; ++i) {
        mt_a[i] = Rand_Next();
        lcg_a[i] = Port_Rand();
        f_a[i] = Rand_Float01();
    }
    uint64_t digest_a = sc_bt3_rng_digest();

    sc_bt3_set_seed(0x12345678u);
    Rand_SeedFloat(0.1234141f);
    Rand_Init();
    for (int i = 0; i < 4; ++i) {
        assert(Rand_Next() == mt_a[i]);
        assert(Port_Rand() == lcg_a[i]);
        float fb = Rand_Float01();
        assert(memcmp(&fb, &f_a[i], sizeof(float)) == 0);
    }
    assert(sc_bt3_rng_digest() == digest_a);

    sc_bt3_shutdown();
    printf("test_bt3_core: PASS (ILP32, heap=%u KiB, peak=%u KiB, rng=0x%016llx)\n",
           (unsigned)(total >> 10), (unsigned)(peak_mid >> 10), (unsigned long long)digest_a);
    return 0;
}

static int run_evo_z_test(const char *sim_dir) {
    /* Verified 1-based Z-Item IDs from pzs3us1/00003.bin (ChrTblFile section 2):
     *   125: Health +1 (sold=1, stock=0, slots=2, ability bit 0x62 -> +10000 healthMax)
     *    51: Starting Ki Max (sold=1, stock=2, slots=1, ability bit 0x19 -> ki = kiMax = 100000)
     */
    ScSimConfig base_cfg = {
        .sim_dir = sim_dir,
        .target_frames = 180,
        .stage = 0,
        .chara = { 1, 22 },
        .seed = 0x12345678u,
        .heap_bytes = 20u * 1024u * 1024u
    };
    ScSimConfig evo_cfg = base_cfg;
    evo_cfg.items[0][0] = 125u;
    evo_cfg.items[0][1] = 51u;

    ScSimReport rep_base, rep_evo;
    int rc_base = sc_sim_run(&base_cfg, &rep_base);
    int rc_evo  = sc_sim_run(&evo_cfg, &rep_evo);

    printf("evo_z base: status=%d frames=%d fight=%d hp0=%d->%d ki0=%d->%d hp1=%d ki1=%d peak=%u/%u fails=%d sha256=%s err=%s\n",
           rc_base, (int)rep_base.frames_run, (int)rep_base.fight_frames,
           (int)rep_base.init_hp[0], (int)rep_base.final_hp[0],
           (int)rep_base.init_ki[0], (int)rep_base.final_ki[0],
           (int)rep_base.init_hp[1], (int)rep_base.init_ki[1],
           (unsigned)rep_base.heap_peak_bytes, (unsigned)rep_base.heap_total_bytes,
           (int)rep_base.heap_failed_allocs, rep_base.sha256_hex, rep_base.error_msg);
    printf("evo_z item: status=%d frames=%d fight=%d hp0=%d->%d ki0=%d->%d hp1=%d ki1=%d peak=%u/%u fails=%d sha256=%s err=%s\n",
           rc_evo, (int)rep_evo.frames_run, (int)rep_evo.fight_frames,
           (int)rep_evo.init_hp[0], (int)rep_evo.final_hp[0],
           (int)rep_evo.init_ki[0], (int)rep_evo.final_ki[0],
           (int)rep_evo.init_hp[1], (int)rep_evo.init_ki[1],
           (unsigned)rep_evo.heap_peak_bytes, (unsigned)rep_evo.heap_total_bytes,
           (int)rep_evo.heap_failed_allocs, rep_evo.sha256_hex, rep_evo.error_msg);

    assert(rc_base == 0 && rc_evo == 0);
    assert(rep_base.fight_frames > 0 && rep_evo.fight_frames > 0);
    assert(rep_base.heap_failed_allocs == 0 && rep_evo.heap_failed_allocs == 0);
    assert(rep_base.heap_peak_bytes < 20u * 1024u * 1024u);
    assert(rep_evo.heap_peak_bytes < 20u * 1024u * 1024u);
    assert(rep_evo.init_hp[0] == rep_base.init_hp[0] + 10000);
    assert(rep_evo.init_ki[0] > rep_base.init_ki[0]);
    assert(rep_evo.init_hp[1] == rep_base.init_hp[1]);
    assert(strcmp(rep_evo.sha256_hex, rep_base.sha256_hex) != 0);

    printf("test_bt3_core --test-evo-z: PASS (hp0 +%d, ki0 %d->%d)\n",
           (int)(rep_evo.init_hp[0] - rep_base.init_hp[0]),
           (int)rep_base.init_ki[0], (int)rep_evo.init_ki[0]);
    return 0;
}

int main(int argc, char **argv) {
    if (argc >= 3 && strcmp(argv[1], "--test-evo-z") == 0) {
        return run_evo_z_test(argv[2]);
    }
    if (argc >= 3 && strcmp(argv[1], "--sim") == 0) {
        int32_t frames = 1800;
        if (argc >= 5 && strcmp(argv[3], "--frames") == 0) {
            frames = (int32_t)atoi(argv[4]);
        }
        ScSimConfig cfg = {
            .sim_dir = argv[2],
            .target_frames = frames,
            .stage = 0,
            .chara = { 0, 1 },
            .seed = 0x12345678u,
            .heap_bytes = 20u * 1024u * 1024u
        };
        ScSimReport rep;
        int rc = sc_sim_run(&cfg, &rep);
        printf("status=%d frames=%d fight=%d matches=%d seq=%d hp0=%d->%d(min %d) hp1=%d->%d(min %d) pos_delta=%.3f peak=%u/%u fails=%d sha256=%s err=%s\n",
               rc, (int)rep.frames_run, (int)rep.fight_frames, (int)rep.matches_completed,
               (int)rep.final_seq_state,
               (int)rep.init_hp[0], (int)rep.final_hp[0], (int)rep.min_hp[0],
               (int)rep.init_hp[1], (int)rep.final_hp[1], (int)rep.min_hp[1],
               (double)rep.pos_delta_sum,
               (unsigned)rep.heap_peak_bytes, (unsigned)rep.heap_total_bytes,
               (int)rep.heap_failed_allocs, rep.sha256_hex, rep.error_msg);
        if (rc != 0 || rep.heap_failed_allocs != 0 || rep.heap_peak_bytes >= 20u * 1024u * 1024u) {
            return 1;
        }
        return 0;
    }
    return run_unit_tests();
}
