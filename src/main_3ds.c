#include <3ds.h>
#include <citro3d.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "sc_formats.h"
#include "vshader_shbin.h"

// ---- Display & render constants ----

#define CLEAR_COLOR 0x101828FFu

#define DISPLAY_TRANSFER_FLAGS \
    (GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) | \
     GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) | \
     GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO))

typedef struct ScDemoVertex {
    float x, y, z;
    float r, g, b, a;
} ScDemoVertex;

static const ScDemoVertex k_tri_verts[3] = {
    {  0.0f,  0.65f, 0.0f,  1.00f, 0.55f, 0.12f, 1.0f },
    { -0.65f, -0.50f, 0.0f, 0.98f, 0.82f, 0.18f, 1.0f },
    {  0.65f, -0.50f, 0.0f, 0.20f, 0.65f, 1.00f, 1.0f },
};

// ---- GPU state ----

static DVLB_s *g_dvlb = NULL;
static shaderProgram_s g_program;
static int g_uloc_mvp = -1;
static C3D_Mtx g_proj;
static void *g_vbo = NULL;

// ---- Self-check of shared binary header contract ----

static int run_format_self_check(void) {
    static const uint8_t payload[4] = { 0x42u, 0x54u, 0x33u, 0x00u };
    uint8_t blob[sizeof(ScHeader) + sizeof(payload)];
    ScHeader in_hdr = {
        .magic = SC_MAGIC_SCPK,
        .version = SC_FORMAT_VERSION,
        .flags = 0u,
        .payload_size = (uint32_t)sizeof(payload),
        .crc32 = sc_crc32(payload, sizeof(payload)),
    };
    memcpy(blob, &in_hdr, sizeof(in_hdr));
    memcpy(blob + sizeof(in_hdr), payload, sizeof(payload));

    ScHeader parsed;
    return sc_header_parse(blob, sizeof(blob), SC_MAGIC_SCPK, &parsed) == SC_OK;
}

// ---- Scene lifecycle ----

static int scene_init(void) {
    g_dvlb = DVLB_ParseFile((u32 *)vshader_shbin, vshader_shbin_size);
    if (g_dvlb == NULL) {
        return 0;
    }

    shaderProgramInit(&g_program);
    shaderProgramSetVsh(&g_program, &g_dvlb->DVLE[0]);
    C3D_BindProgram(&g_program);

    g_uloc_mvp = shaderInstanceGetUniformLocation(g_program.vertexShader, "mvp");

    C3D_AttrInfo *attr = C3D_GetAttrInfo();
    AttrInfo_Init(attr);
    AttrInfo_AddLoader(attr, 0, GPU_FLOAT, 3); // v0: position
    AttrInfo_AddLoader(attr, 1, GPU_FLOAT, 4); // v1: color

    Mtx_PerspTilt(&g_proj, C3D_AngleFromDegrees(45.0f), C3D_AspectRatioTop, 0.1f, 100.0f, false);

    g_vbo = linearAlloc(sizeof(k_tri_verts));
    if (g_vbo == NULL) {
        return 0;
    }
    memcpy(g_vbo, k_tri_verts, sizeof(k_tri_verts));
    GSPGPU_FlushDataCache(g_vbo, sizeof(k_tri_verts));

    C3D_BufInfo *buf = C3D_GetBufInfo();
    BufInfo_Init(buf);
    BufInfo_Add(buf, g_vbo, sizeof(ScDemoVertex), 2, 0x10);

    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_PRIMARY_COLOR, 0, 0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);

    // Disable backface culling so both sides of the spinning triangle stay visible.
    C3D_CullFace(GPU_CULL_NONE);
    return 1;
}

static void scene_render(float angle_rad) {
    C3D_Mtx model;
    C3D_Mtx mvp;

    Mtx_Identity(&model);
    Mtx_Translate(&model, 0.0f, 0.0f, -2.5f, true);
    Mtx_RotateY(&model, angle_rad, true);
    Mtx_Multiply(&mvp, &g_proj, &model);

    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_uloc_mvp, &mvp);
    C3D_DrawArrays(GPU_TRIANGLES, 0, 3);
}

static void scene_exit(void) {
    if (g_vbo != NULL) {
        linearFree(g_vbo);
        g_vbo = NULL;
    }
    if (g_dvlb != NULL) {
        shaderProgramFree(&g_program);
        DVLB_Free(g_dvlb);
        g_dvlb = NULL;
    }
}

// ---- Entry point ----

int main(void) {
    gfxInitDefault();
    gfxSet3D(false); // Old 3DS combat target: 2D mono top screen only.
    consoleInit(GFX_BOTTOM, NULL); // Depthless bottom screen console.

    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);

    // Mandatory hardware rule: GPU_RB_DEPTH24_STENCIL8 (never W-buffer or DEPTH16).
    C3D_RenderTarget *top = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    if (top == NULL) {
        printf("3ds-SparkingComet: failed to create top render target\n");
        C3D_Fini();
        gfxExit();
        return 1;
    }
    C3D_RenderTargetSetOutput(top, GFX_TOP, GFX_LEFT, DISPLAY_TRANSFER_FLAGS);

    int format_ok = run_format_self_check();
    int scene_ok = scene_init();

    printf("\x1b[1;1H=== 3ds-SparkingComet ===");
    printf("\x1b[3;1HPhase 0: PICA200 & Contract Bring-Up");
    printf("\x1b[5;1HFormat self-check : %s", format_ok ? "PASS" : "FAIL");
    printf("\x1b[6;1HScene init        : %s", scene_ok ? "PASS" : "FAIL");
    printf("\x1b[7;1HLinear heap free  : %lu KiB", (unsigned long)(linearSpaceFree() >> 10));
    printf("\x1b[9;1HPress START to exit.");

    float angle = 0.0f;
    u32 frames = 0u;

    while (aptMainLoop()) {
        hidScanInput();
        u32 k_down = hidKeysDown();
        if (k_down & KEY_START) {
            break;
        }

        if (scene_ok) {
            C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
            C3D_RenderTargetClear(top, C3D_CLEAR_ALL, CLEAR_COLOR, 0);
            C3D_FrameDrawOn(top);
            scene_render(angle);
            C3D_FrameEnd(0);

            angle += 0.03f;
            frames++;
            if ((frames % 30u) == 0u) {
                printf("\x1b[11;1HFrames rendered   : %lu   ", (unsigned long)frames);
            }
        }
    }

    // Shutdown citro3d before freeing the shader program so nothing touches a freed bound shader.
    C3D_RenderTargetDelete(top);
    C3D_Fini();
    scene_exit();
    gfxExit();
    return 0;
}
