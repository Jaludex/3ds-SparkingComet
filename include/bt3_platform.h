#ifndef SC_BT3_PLATFORM_H
#define SC_BT3_PLATFORM_H

#include <stddef.h>
#include <stdint.h>

typedef enum ScSndCtrlOp {
    SC_SND_OP_STOP_HANDLE = 0,
    SC_SND_OP_STOP_ID     = 1,
    SC_SND_OP_STOP_BANK   = 2,
    SC_SND_OP_SET_PAUSE   = 3,
    SC_SND_OP_RESET       = 4
} ScSndCtrlOp;

typedef int32_t (*ScFrameHookFn)(void);
typedef int32_t (*ScMenuFrameHookFn)(int32_t vsyncs);
typedef void (*ScVfsMissingFn)(int32_t ptid, int32_t flid, const char *rel);
typedef int (*ScPadReadFn)(int32_t socket, uint8_t data[18]);
typedef void (*ScSndPlayFn)(int32_t mask, uint32_t id, uint32_t volume, uint32_t pan,
                            int32_t handle, int32_t loop);
typedef void (*ScSndCtrlFn)(ScSndCtrlOp op, int32_t arg0, int32_t arg1);
typedef enum ScAdxOp {
    SC_ADX_OP_PLAY = 0,
    SC_ADX_OP_STOP = 1,
    SC_ADX_OP_PAUSE = 2,
    SC_ADX_OP_VOL = 3,
    SC_ADX_OP_PAN = 4,
    SC_ADX_OP_IS_PLAYING = 5,
    SC_ADX_OP_MONO = 6
} ScAdxOp;

typedef int32_t (*ScAdxHookFn)(ScAdxOp op, uint32_t slot, uint32_t global_fid,
                               int32_t arg0, int32_t arg1);

typedef void (*ScHudQuadFn)(const void *res, int32_t tex_idx, int32_t tex_w, int32_t tex_h,
                            int32_t additive, const float v[4][4], const int32_t uv[4][2],
                            uint32_t col_l, uint32_t col_r);

void sc_bt3_set_heap_size(uint32_t bytes);
void sc_bt3_heap_stats(uint32_t *used_bytes, uint32_t *total_bytes);
uint32_t sc_bt3_heap_peak(void);
int32_t sc_bt3_heap_failed_allocs(void);
uint32_t sc_bt3_vblanks(void);
void sc_bt3_shutdown(void);

void sc_vfs_set_root(const char *dir);
void sc_vfs_set_async(int enable);
void sc_vfs_set_slow(uint32_t kbps, uint32_t open_ms); /* dev-only slow-SD simulation */
void sc_vfs_take_prof(uint32_t *open_us, uint32_t *open_cnt, uint32_t *read_us, uint32_t *read_kb);
void sc_vfs_set_missing_hook(ScVfsMissingFn fn);
int sc_vfs_last_missing(int32_t *ptid_out, int32_t *flid_out);
void sc_vfs_clear_missing(void);

void sc_bt3_set_seed(uint32_t seed);
uint64_t sc_bt3_rng_digest(void);

void sc_bt3_set_frame_hook(ScFrameHookFn fn);
void sc_bt3_set_menu_frame_hook(ScMenuFrameHookFn fn);
void sc_bt3_set_frame_limit(int32_t max_frames, int skip_draw);
void sc_bt3_set_wide_factor(float factor);
int32_t sc_bt3_frames_run(void);
void sc_bt3_set_pad_hook(ScPadReadFn fn);
void sc_bt3_set_snd_hook(ScSndPlayFn fn);
void sc_bt3_set_snd_ctrl_hook(ScSndCtrlFn fn);
void sc_bt3_set_adx_hook(ScAdxHookFn fn);
void sc_bt3_set_hud_quad_hook(ScHudQuadFn fn);
int32_t sc_bt3_get_hud_mask_mode(void);
void Sc_HudSetMaskMode(int32_t mode);

/* Platform hooks called directly by third_party/bt3/ sources. */
uint32_t Port_GetHeapSize(void);
void *Port_GameMalloc(uint32_t size);
int Port_GameBigFree(unsigned int addr);
volatile uint32_t *Port_DmaChcr(int channel);
int32_t Sc_BattleFrameHook(void);
int Sc_IsDrawSkipped(void);

#endif /* SC_BT3_PLATFORM_H */
