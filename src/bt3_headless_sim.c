#include "bt3_headless_sim.h"

#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bt3_platform.h"
#include "sc_data_manifest.h"

/* ---- Compact FIPS 180-4 SHA-256 implementation ---- */

static const uint32_t kSha256K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static uint32_t rotr32(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32u - n));
}

static void sha256_transform(ScSha256Ctx *ctx, const uint8_t block[64]) {
    uint32_t w[64];
    for (size_t i = 0; i < 16; ++i) {
        w[i] = ((uint32_t)block[i * 4u + 0u] << 24) |
               ((uint32_t)block[i * 4u + 1u] << 16) |
               ((uint32_t)block[i * 4u + 2u] << 8) |
               ((uint32_t)block[i * 4u + 3u]);
    }
    for (size_t i = 16; i < 64; ++i) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
    uint32_t e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];
    for (size_t i = 0; i < 64; ++i) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t temp1 = h + S1 + ch + kSha256K[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t temp2 = S0 + maj;
        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }
    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

void sc_sha256_init(ScSha256Ctx *ctx) {
    ctx->state[0] = 0x6a09e667u; ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u; ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu; ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu; ctx->state[7] = 0x5be0cd19u;
    ctx->bit_len = 0u;
    ctx->buf_len = 0u;
}

void sc_sha256_update(ScSha256Ctx *ctx, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    while (len > 0u) {
        size_t take = 64u - ctx->buf_len;
        if (take > len) {
            take = len;
        }
        memcpy(ctx->buf + ctx->buf_len, p, take);
        ctx->buf_len += take;
        ctx->bit_len += (uint64_t)take * 8u;
        p += take;
        len -= take;
        if (ctx->buf_len == 64u) {
            sha256_transform(ctx, ctx->buf);
            ctx->buf_len = 0u;
        }
    }
}

void sc_sha256_final(ScSha256Ctx *ctx, uint8_t digest[32]) {
    uint64_t total_bits = ctx->bit_len;
    uint8_t pad = 0x80u;
    sc_sha256_update(ctx, &pad, 1u);
    uint8_t zero = 0u;
    while (ctx->buf_len != 56u) {
        sc_sha256_update(ctx, &zero, 1u);
    }
    uint8_t len_be[8];
    for (int i = 0; i < 8; ++i) {
        len_be[i] = (uint8_t)(total_bits >> (56 - i * 8));
    }
    sc_sha256_update(ctx, len_be, 8u);
    for (size_t i = 0; i < 8; ++i) {
        digest[i * 4u + 0u] = (uint8_t)(ctx->state[i] >> 24);
        digest[i * 4u + 1u] = (uint8_t)(ctx->state[i] >> 16);
        digest[i * 4u + 2u] = (uint8_t)(ctx->state[i] >> 8);
        digest[i * 4u + 3u] = (uint8_t)(ctx->state[i]);
    }
}

void sc_sha256_hex(const uint8_t digest[32], char out_hex[65]) {
    static const char kHex[] = "0123456789abcdef";
    for (size_t i = 0; i < 32; ++i) {
        out_hex[i * 2u + 0u] = kHex[(digest[i] >> 4) & 0xFu];
        out_hex[i * 2u + 1u] = kHex[digest[i] & 0xFu];
    }
    out_hex[64] = '\0';
}

/* ---- BT3 core declarations (Game_Main init order + battle loop APIs) ---- */

extern void Heap_Init(void);
extern void Gfx_Init(void);
extern void Snd_Init(void);
extern void File_Init(void);
extern void Common_Init(void);
extern void Common_LoadBoot(void);
extern void Common_Reload(void);
extern void Progress_Init(void);
extern void Save_Init(void);
extern void Job_Init(void);
extern void Vu0_Init(void);
extern void Rand_SeedFloat(float seed);
extern void Rand_Init(void);
extern void Dma_InitBuffers(void);
extern void Dbg_Init(void);
extern void Pad_Init(void);
extern void Font_Init(int32_t unused);
extern void FontIcon_Init(void);
extern void Fade_Init(void);
extern void PadWatch_Init(void);

extern void Battle_ClearWork(void);
extern void BattleSetup_SetRule(int32_t screen_mode, int32_t mode, int32_t bgm, int32_t time_limit,
                                int32_t announcer, int32_t stage, int32_t unk10);
extern void BattleSetup_SetSide(int32_t side_no, int32_t control, int32_t pad, int32_t member_count,
                                int32_t unk1fc, int32_t unk200, int32_t lead, void *bits);
extern int32_t CpuLevel_FromSetting(uint32_t setting);
extern void BattleSetup_SetMember(int32_t side_no, int32_t idx, int32_t chara, int32_t costume,
                                  int32_t variant, int32_t cpu_level, float health, void *items);
extern void BattleSetup_Finish(void);
extern int32_t Battle_Main(void);

typedef struct ScBtlSeqView {
    int32_t state;
} ScBtlSeqView;

extern ScBtlSeqView *gBtlSeq;
extern void *BtlSeq_GetClock(void);
extern int32_t BattleSide_GetObjId(int32_t side);
extern int32_t BtlCharApi_GetHp(int32_t obj_id);
extern int32_t BtlCharApi_GetKi(int32_t obj_id);
extern void BtlCharApi_GetPos(int32_t obj_id, float *out);

/* ---- Headless run state ---- */

typedef struct ScSimFrameRecord {
    int32_t frame;
    int32_t seq_state;
    int32_t clock[4];
    int32_t hp[2];
    int32_t ki[2];
    float pos[2][4];
    uint64_t rng;
} ScSimFrameRecord;

static struct {
    ScSimReport *report;
    ScSha256Ctx sha;
    int32_t target_frames;
    int hp_inited;
    int has_prev_pos;
    float prev_pos[2][4];
    jmp_buf missing_jmp;
    char missing_rel[160];
} g_sim;

static void sim_missing_hook(int32_t ptid, int32_t flid, const char *rel) {
    g_sim.report->missing_ptid = ptid;
    g_sim.report->missing_flid = flid;
    snprintf(g_sim.missing_rel, sizeof(g_sim.missing_rel), "%s", rel != NULL ? rel : "");
    longjmp(g_sim.missing_jmp, 1);
}

static void put_le32(uint8_t *dst, uint32_t v) {
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
    dst[2] = (uint8_t)((v >> 16) & 0xFFu);
    dst[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void put_le64(uint8_t *dst, uint64_t v) {
    put_le32(dst, (uint32_t)(v & 0xFFFFFFFFu));
    put_le32(dst + 4, (uint32_t)(v >> 32));
}

static int32_t sim_frame_hook(void) {
    ScSimReport *r = g_sim.report;
    ScSimFrameRecord rec;
    memset(&rec, 0, sizeof(rec));

    rec.frame = r->frames_run;
    rec.seq_state = (gBtlSeq != NULL) ? gBtlSeq->state : -1;
    void *clk = BtlSeq_GetClock();
    if (clk != NULL) {
        memcpy(rec.clock, clk, sizeof(rec.clock));
    }

    int32_t obj0 = BattleSide_GetObjId(0);
    int32_t obj1 = BattleSide_GetObjId(1);
    rec.hp[0] = BtlCharApi_GetHp(obj0);
    rec.hp[1] = BtlCharApi_GetHp(obj1);
    rec.ki[0] = BtlCharApi_GetKi(obj0);
    rec.ki[1] = BtlCharApi_GetKi(obj1);

    _Alignas(16) float p0[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    _Alignas(16) float p1[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    BtlCharApi_GetPos(obj0, p0);
    BtlCharApi_GetPos(obj1, p1);
    memcpy(rec.pos[0], p0, sizeof(p0));
    memcpy(rec.pos[1], p1, sizeof(p1));
    rec.rng = sc_bt3_rng_digest();

    /* Serialize explicitly as little-endian bytes to keep hash layout deterministic. */
    uint8_t wire[80];
    size_t o = 0u;
    put_le32(wire + o, (uint32_t)rec.frame); o += 4u;
    put_le32(wire + o, (uint32_t)rec.seq_state); o += 4u;
    for (int i = 0; i < 4; ++i) {
        put_le32(wire + o, (uint32_t)rec.clock[i]); o += 4u;
    }
    for (int s = 0; s < 2; ++s) {
        put_le32(wire + o, (uint32_t)rec.hp[s]); o += 4u;
        put_le32(wire + o, (uint32_t)rec.ki[s]); o += 4u;
    }
    for (int s = 0; s < 2; ++s) {
        for (int k = 0; k < 4; ++k) {
            uint32_t bits = 0u;
            memcpy(&bits, &rec.pos[s][k], sizeof(bits));
            put_le32(wire + o, bits); o += 4u;
        }
    }
    put_le64(wire + o, rec.rng); o += 8u;
    sc_sha256_update(&g_sim.sha, wire, o);

    r->frames_run++;
    r->final_seq_state = rec.seq_state;
    memcpy(r->final_clock, rec.clock, sizeof(rec.clock));
    r->final_hp[0] = rec.hp[0];
    r->final_hp[1] = rec.hp[1];
    r->final_ki[0] = rec.ki[0];
    r->final_ki[1] = rec.ki[1];
    memcpy(r->final_pos[0], rec.pos[0], sizeof(rec.pos[0]));
    memcpy(r->final_pos[1], rec.pos[1], sizeof(rec.pos[1]));

    if (rec.seq_state == 3) {
        r->fight_frames++;
        if (!g_sim.hp_inited) {
            r->init_hp[0] = rec.hp[0];
            r->init_hp[1] = rec.hp[1];
            r->min_hp[0] = rec.hp[0];
            r->min_hp[1] = rec.hp[1];
            r->init_ki[0] = rec.ki[0];
            r->init_ki[1] = rec.ki[1];
            g_sim.hp_inited = 1;
        } else {
            if (rec.hp[0] < r->min_hp[0]) r->min_hp[0] = rec.hp[0];
            if (rec.hp[1] < r->min_hp[1]) r->min_hp[1] = rec.hp[1];
        }
        if (g_sim.has_prev_pos) {
            for (int s = 0; s < 2; ++s) {
                r->pos_delta_sum += fabsf(rec.pos[s][0] - g_sim.prev_pos[s][0]) +
                                    fabsf(rec.pos[s][1] - g_sim.prev_pos[s][1]) +
                                    fabsf(rec.pos[s][2] - g_sim.prev_pos[s][2]);
            }
        }
        memcpy(g_sim.prev_pos, rec.pos, sizeof(rec.pos));
        g_sim.has_prev_pos = 1;
    }

    int32_t flags = 1; /* skip Battle_Draw */
    if (r->frames_run >= g_sim.target_frames) {
        flags |= 2; /* break Battle_Loop */
    }
    return flags;
}

static int load_and_hydrate_scdb(const char *sim_dir, char *err_out, size_t err_sz) {
    char path[448];
    snprintf(path, sizeof(path), "%s/slus_data.scdb", sim_dir);
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        snprintf(err_out, err_sz, "Cannot open %.96s", path);
        return -1;
    }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > 4 * 1024 * 1024) {
        fclose(fp);
        snprintf(err_out, err_sz, "Invalid SCDB size: %ld", sz);
        return -2;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (buf == NULL) {
        fclose(fp);
        snprintf(err_out, err_sz, "Out of memory reading SCDB");
        return -3;
    }
    size_t got = fread(buf, 1u, (size_t)sz, fp);
    fclose(fp);
    if (got != (size_t)sz) {
        free(buf);
        snprintf(err_out, err_sz, "Short read on SCDB (%zu/%ld)", got, sz);
        return -4;
    }
    ScStatus st = sc_scdb_hydrate(buf, got);
    free(buf);
    if (st != SC_OK) {
        snprintf(err_out, err_sz, "sc_scdb_hydrate failed: status=%d", (int)st);
        return -5;
    }
    return 0;
}

static int has_any_item(const uint16_t items[8]) {
    for (int i = 0; i < 8; ++i) {
        if (items[i] != 0u) {
            return 1;
        }
    }
    return 0;
}

static void setup_match(const ScSimConfig *cfg) {
    Battle_ClearWork();
    /* Mode 7 (Demo_SetupBattle): READY -> FIGHT -> END with full CPU AI combat. */
    BattleSetup_SetRule(0, 7, 8, 5, 4, cfg->stage, 0);
    BattleSetup_SetSide(0, 2, 0, 1, 1, 1, 0, NULL);
    BattleSetup_SetSide(1, 2, 1, 1, 1, 1, 0, NULL);
    BattleSetup_SetMember(0, 0, cfg->chara[0], 0, 0, CpuLevel_FromSetting(3), 100.0f,
                          has_any_item(cfg->items[0]) ? (void *)cfg->items[0] : NULL);
    BattleSetup_SetMember(1, 0, cfg->chara[1], 0, 0, CpuLevel_FromSetting(3), 100.0f,
                          has_any_item(cfg->items[1]) ? (void *)cfg->items[1] : NULL);
    BattleSetup_Finish();
}

int sc_sim_run(const ScSimConfig *cfg, ScSimReport *out) {
    if (cfg == NULL || out == NULL || cfg->sim_dir == NULL) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->missing_ptid = -1;
    out->missing_flid = -1;
    out->final_seq_state = -1;

    memset(&g_sim, 0, sizeof(g_sim));
    g_sim.report = out;
    g_sim.target_frames = (cfg->target_frames > 0) ? cfg->target_frames : 1800;
    sc_sha256_init(&g_sim.sha);

    int rc = load_and_hydrate_scdb(cfg->sim_dir, out->error_msg, sizeof(out->error_msg));
    if (rc != 0) {
        out->status = rc;
        return rc;
    }

    sc_vfs_clear_missing();
    sc_vfs_set_root(cfg->sim_dir);
    sc_vfs_set_missing_hook(sim_missing_hook);
    sc_bt3_set_heap_size((cfg->heap_bytes > 0u) ? cfg->heap_bytes : (20u * 1024u * 1024u));
    sc_bt3_set_seed((cfg->seed != 0u) ? cfg->seed : 0x12345678u);
    sc_bt3_set_frame_limit(0, 1);
    sc_bt3_set_frame_hook(sim_frame_hook);

    if (setjmp(g_sim.missing_jmp) != 0) {
        snprintf(out->error_msg, sizeof(out->error_msg),
                 "Missing AFS pt=%d id=%d (%.64s)",
                 (int)out->missing_ptid, (int)out->missing_flid, g_sim.missing_rel);
        out->status = -10;
        goto cleanup;
    }

    Heap_Init();
    Gfx_Init();
    Snd_Init();
    File_Init();
    Common_Init();
    Common_LoadBoot();
    Common_Reload();
    Progress_Init();
    Save_Init();
    Job_Init();
    Vu0_Init();
    Rand_SeedFloat(0.1234141f);
    Rand_Init();
    Dma_InitBuffers();
    Dbg_Init();
    Pad_Init();
    Font_Init(1);
    FontIcon_Init();
    Fade_Init();
    PadWatch_Init();

    for (int match = 0; match < 4 && out->frames_run < g_sim.target_frames; ++match) {
        setup_match(cfg);
        Battle_Main();
        out->matches_completed++;
        g_sim.has_prev_pos = 0;
    }

    uint8_t digest[32];
    sc_sha256_final(&g_sim.sha, digest);
    sc_sha256_hex(digest, out->sha256_hex);

    uint32_t used = 0u, total = 0u;
    sc_bt3_heap_stats(&used, &total);
    out->heap_final_used = used;
    out->heap_total_bytes = total;
    out->heap_peak_bytes = sc_bt3_heap_peak();
    out->heap_failed_allocs = sc_bt3_heap_failed_allocs();
    out->status = 0;

cleanup:
    sc_vfs_set_missing_hook(NULL);
    sc_bt3_set_frame_hook(NULL);
    sc_bt3_shutdown();
    return out->status;
}
