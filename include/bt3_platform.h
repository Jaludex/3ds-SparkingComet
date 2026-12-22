#ifndef SC_BT3_PLATFORM_H
#define SC_BT3_PLATFORM_H

#include <stddef.h>
#include <stdint.h>

typedef int32_t (*ScFrameHookFn)(void);

void sc_bt3_set_heap_size(uint32_t bytes);
void sc_bt3_heap_stats(uint32_t *used_bytes, uint32_t *total_bytes);
void sc_bt3_shutdown(void);

void sc_vfs_set_root(const char *dir);

void sc_bt3_set_seed(uint32_t seed);
uint64_t sc_bt3_rng_digest(void);

void sc_bt3_set_frame_hook(ScFrameHookFn fn);
void sc_bt3_set_frame_limit(int32_t max_frames, int skip_draw);
int32_t sc_bt3_frames_run(void);

/* Platform hooks called directly by third_party/bt3/ sources. */
uint32_t Port_GetHeapSize(void);
void *Port_GameMalloc(uint32_t size);
int Port_GameBigFree(unsigned int addr);
volatile uint32_t *Port_DmaChcr(int channel);
int32_t Sc_BattleFrameHook(void);

#endif /* SC_BT3_PLATFORM_H */
