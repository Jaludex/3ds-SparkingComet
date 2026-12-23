/* Standalone glue for imported portable VU0 math (AGPL-3.0-only). */
#include <math.h>
#include <stdint.h>

float Ref_atan2f(float y, float x) {
    return atan2f(y, x);
}

/* No-op seam hook used by the PC GS renderer inside vu0_a.c. */
void Port_SeamExact(uint32_t x, uint32_t y, uint32_t z, uint32_t fx, uint32_t fy) {
    (void)x;
    (void)y;
    (void)z;
    (void)fx;
    (void)fy;
}

/* Exact PS2 newlib 64-bit LCG (rand 0x2A9C78, srand 0x2A9C60) — deterministic across hosts. */
uint64_t gPortRandNext = 1ull;

void Port_Srand(uint32_t seed) {
    gPortRandNext = (uint64_t)seed;
}

int32_t Port_Rand(void) {
    gPortRandNext = gPortRandNext * 6364136223846793005ull + 1ull;
    return (int32_t)((gPortRandNext >> 32) & 0x7FFFFFFFu);
}
