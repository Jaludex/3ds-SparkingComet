#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bt3_platform.h"

extern void Vu0_Init(void);
extern void Heap_Init(void);
extern void *Heap_Alloc(int32_t size, uint32_t align, int32_t from_tail, int32_t heap);
extern void Heap_Free(void *ptr);

extern void Rand_Init(void);
extern void Rand_SeedFloat(float seed);
extern uint32_t Rand_Next(void);
extern int32_t Port_Rand(void);
extern float Rand_Float01(void);

int main(void) {
    assert(sizeof(void *) == 4u && sizeof(uint64_t) == 8u);

    sc_bt3_set_heap_size(19u * 1024u * 1024u);
    Vu0_Init();
    Heap_Init();

    uint32_t used_before = 0u;
    uint32_t total = 0u;
    sc_bt3_heap_stats(&used_before, &total);
    assert(total > 0u && total <= 20u * 1024u * 1024u);

    void *blk = Heap_Alloc(4096, 64u, 0, 0);
    assert(blk != NULL && (((uintptr_t)blk & 63u) == 0u));
    memset(blk, 0x5A, 4096);
    uint32_t used_mid = 0u;
    sc_bt3_heap_stats(&used_mid, &total);
    assert(used_mid > used_before);
    Heap_Free(blk);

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
    printf("test_bt3_core: PASS (ILP32, heap=%u KiB, rng=0x%016llx)\n",
           (unsigned)(total >> 10), (unsigned long long)digest_a);
    return 0;
}
