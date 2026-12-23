#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "port/vu0_a.h"
#include "port/vu0_b.h"

/* Standard sine Taylor polynomial coefficients (x^9, x^7, x^5, x^3) — zero disc data. */
float gMathfSinCoef[4] = {
    1.0f / 362880.0f,
    -1.0f / 5040.0f,
    1.0f / 120.0f,
    -1.0f / 6.0f,
};

extern float Mathf_SinFast(float angle);
extern float Mathf_Sqrt(float x);
extern void Rand_SeedFloat(float seed);
extern float Rand_Float01(void);

/* Standalone test shims so sc_vu0_glue.c stays collision-free for Slice 2 mathf/rand. */
void Rand_Init(void) { Rand_SeedFloat(0.1234141f); }
float Mathf_Sin(float x) { return sinf(x); }
float Mathf_Cos(float x) { return cosf(x); }

static int near_f(float a, float b, float eps) {
    return fabsf(a - b) <= eps;
}

static void test_vec_and_mtx(void) {
    RefVec4f a = { 3.0f, 4.0f, 0.0f, 0.0f };
    RefVec4f norm = { 0 };
    Vec3_Normalize(&norm, &a);
    assert(near_f(norm.x, 0.6f, 0.001f) && near_f(norm.y, 0.8f, 0.001f) && near_f(norm.z, 0.0f, 0.001f));

    RefVec4f ex = { 1.0f, 0.0f, 0.0f, 0.0f };
    RefVec4f ey = { 0.0f, 1.0f, 0.0f, 0.0f };
    RefVec4f ez = { 0 };
    Vec3_Cross(&ez, &ex, &ey);
    assert(near_f(ez.x, 0.0f, 0.001f) && near_f(ez.y, 0.0f, 0.001f) && near_f(ez.z, 1.0f, 0.001f));
    assert(near_f(Vec3_Dot(&ex, &ey), 0.0f, 0.0001f));
    assert(near_f(Vec3_Dot(&ex, &ex), 1.0f, 0.0001f));

    RefMtx44 m_id;
    RefMtx44 m_rot;
    RefMtx44 m_out;
    RefVec4 ang = { .f = { 0.0f, 1.5707963f, 0.0f, 0.0f } };
    Vu0_Init();
    Mtx_StoreIdentity(&m_id);
    Mtx_RotateZXY(&m_rot, &m_id, &ang);
    Mtx_Mul(&m_out, &m_id, &m_rot);

    RefMtx44f m_out_f;
    memcpy(&m_out_f, &m_out, sizeof(m_out_f));
    RefVec4f p = { 1.0f, 0.0f, 0.0f, 1.0f };
    RefVec4f rp = { 0 };
    Mtx_MulVec4(&rp, &m_out_f, &p);
    assert(near_f(rp.x, 0.0f, 0.005f) && near_f(rp.y, 0.0f, 0.005f) && near_f(rp.z, -1.0f, 0.005f));
}

static void test_mathf_and_rng_determinism(void) {
    assert(near_f(Mathf_SinFast(0.0f), 0.0f, 0.0005f));
    assert(near_f(Mathf_SinFast(1.5707963f), 1.0f, 0.003f));
    assert(near_f(Mathf_SinFast(-1.5707963f), -1.0f, 0.003f));
    assert(near_f(Mathf_Sqrt(9.0f), 3.0f, 0.001f));
    assert(near_f(Mathf_Sqrt(-16.0f), 4.0f, 0.001f)); /* VU0 vsqrt uses abs(x). */

    float seq_a[8];
    float seq_b[8];
    Rand_SeedFloat(0.1234141f);
    for (int i = 0; i < 8; ++i) {
        seq_a[i] = Rand_Float01();
        assert(seq_a[i] >= 0.0f && seq_a[i] < 1.0f);
    }
    Rand_SeedFloat(0.1234141f);
    for (int i = 0; i < 8; ++i) {
        seq_b[i] = Rand_Float01();
        assert(memcmp(&seq_a[i], &seq_b[i], sizeof(float)) == 0);
    }
}

static void test_clip_poly_five_planes(void) {
    RefClipVtx poly[16];
    memset(poly, 0, sizeof(poly));
    poly[0].pos = (RefVec4f){ -2.0f, -2.0f, 0.5f, 1.0f };
    poly[1].pos = (RefVec4f){  2.0f, -2.0f, 0.5f, 1.0f };
    poly[2].pos = (RefVec4f){  0.0f,  2.0f, 0.5f, 1.0f };
    poly[0].col = poly[1].col = poly[2].col = (RefVec4f){ 1.0f, 1.0f, 1.0f, 1.0f };

    const RefVec4f planes[5] = {
        {  1.0f,  0.0f,  0.0f, 1.0f }, /* x >= -1 */
        { -1.0f,  0.0f,  0.0f, 1.0f }, /* x <=  1 */
        {  0.0f,  1.0f,  0.0f, 1.0f }, /* y >= -1 */
        {  0.0f, -1.0f,  0.0f, 1.0f }, /* y <=  1 */
        {  0.0f,  0.0f,  1.0f, 0.0f }, /* z >=  0 */
    };

    int n = 3;
    for (int i = 0; i < 5; ++i) {
        n = ClipPoly_ClipPlane(poly, &planes[i], n);
        assert(n >= 0 && n < 15);
    }
    assert(n >= 3);
    /* Verify oversized input is safely rejected rather than overflowing scratch buffers. */
    assert(ClipPoly_ClipPlane(poly, &planes[0], 15) == 0);
    assert(ClipPoly_ClipPlane(poly, &planes[0], -1) == 0);
}

int main(void) {
    test_vec_and_mtx();
    test_mathf_and_rng_determinism();
    test_clip_poly_five_planes();
    printf("test_vu0: PASS\n");
    return 0;
}
