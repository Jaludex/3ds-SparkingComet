#ifndef SC_BT3_HEADLESS_SIM_H
#define SC_BT3_HEADLESS_SIM_H

#include <stddef.h>
#include <stdint.h>

typedef struct ScSha256Ctx {
    uint32_t state[8];
    uint64_t bit_len;
    uint8_t buf[64];
    size_t buf_len;
} ScSha256Ctx;

void sc_sha256_init(ScSha256Ctx *ctx);
void sc_sha256_update(ScSha256Ctx *ctx, const void *data, size_t len);
void sc_sha256_final(ScSha256Ctx *ctx, uint8_t digest[32]);
void sc_sha256_hex(const uint8_t digest[32], char out_hex[65]);

typedef struct ScSimConfig {
    const char *sim_dir;
    int32_t target_frames;
    int32_t stage;
    int32_t chara[2];
    uint16_t items[2][8]; /* optional 1-based Z-Item IDs (all zero = none) */
    uint32_t seed;
    uint32_t heap_bytes;
} ScSimConfig;

typedef struct ScSimReport {
    int status;
    char error_msg[128];
    int32_t missing_ptid;
    int32_t missing_flid;
    int32_t frames_run;
    int32_t fight_frames;
    int32_t matches_completed;
    int32_t final_seq_state;
    int32_t final_clock[4];
    int32_t init_hp[2];
    int32_t min_hp[2];
    int32_t final_hp[2];
    int32_t init_ki[2];
    int32_t final_ki[2];
    float final_pos[2][4];
    float pos_delta_sum;
    uint32_t heap_total_bytes;
    uint32_t heap_peak_bytes;
    uint32_t heap_final_used;
    int32_t heap_failed_allocs;
    char sha256_hex[65];
} ScSimReport;

int sc_sim_run(const ScSimConfig *cfg, ScSimReport *out);

#endif /* SC_BT3_HEADLESS_SIM_H */
