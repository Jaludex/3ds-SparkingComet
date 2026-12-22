#include <3ds.h>
#include <citro3d.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fighter_skin2_shbin.h"
#include "pica_assets.h"
#include "sc_formats.h"
#include "stage_shbin.h"

// ---- Constants ----

#define CLEAR_COLOR      0x3C78C8FFu
#define C3D_CMDBUF_BYTES (0x100000u)
#define MAX_BONES        128u
#define BASE_SD_DIR      "sdmc:/3ds/SparkingComet"

#define DISPLAY_TRANSFER_FLAGS \
    (GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) | \
     GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) | \
     GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO))

// ---- Shader handles ----

typedef struct ScShaderPair {
    DVLB_s *dvlb;
    shaderProgram_s prog;
    int u_mvp;
    int u_mtx_a;
    int u_mtx_b;
    int u_ofs_a;
    int u_ofs_b;
    int u_light_dir;
    int u_tint;
} ScShaderPair;

static ScShaderPair g_sh_stage;
static ScShaderPair g_sh_fighter;

static ScStageAsset g_stage;
static ScFighterAsset g_fighters[2];
static int g_assets_ok = 0;

static C3D_Mtx g_proj_sky;
static C3D_Mtx g_proj_world;
static C3D_AttrInfo g_attr_stage;
static C3D_AttrInfo g_attr_fighter;

// ---- Shader init / cleanup ----

static int init_shaders(void) {
    g_sh_stage.dvlb = DVLB_ParseFile((u32 *)stage_shbin, stage_shbin_size);
    g_sh_fighter.dvlb = DVLB_ParseFile((u32 *)fighter_skin2_shbin, fighter_skin2_shbin_size);
    if (g_sh_stage.dvlb == NULL || g_sh_fighter.dvlb == NULL) {
        return 0;
    }

    shaderProgramInit(&g_sh_stage.prog);
    shaderProgramSetVsh(&g_sh_stage.prog, &g_sh_stage.dvlb->DVLE[0]);
    g_sh_stage.u_mvp = shaderInstanceGetUniformLocation(g_sh_stage.prog.vertexShader, "mvp");

    shaderProgramInit(&g_sh_fighter.prog);
    shaderProgramSetVsh(&g_sh_fighter.prog, &g_sh_fighter.dvlb->DVLE[0]);
    g_sh_fighter.u_mvp = shaderInstanceGetUniformLocation(g_sh_fighter.prog.vertexShader, "mvp");
    g_sh_fighter.u_mtx_a = shaderInstanceGetUniformLocation(g_sh_fighter.prog.vertexShader, "mtxA");
    g_sh_fighter.u_mtx_b = shaderInstanceGetUniformLocation(g_sh_fighter.prog.vertexShader, "mtxB");
    g_sh_fighter.u_ofs_a = shaderInstanceGetUniformLocation(g_sh_fighter.prog.vertexShader, "ofsA");
    g_sh_fighter.u_ofs_b = shaderInstanceGetUniformLocation(g_sh_fighter.prog.vertexShader, "ofsB");
    g_sh_fighter.u_light_dir = shaderInstanceGetUniformLocation(g_sh_fighter.prog.vertexShader, "lightDir");
    g_sh_fighter.u_tint = shaderInstanceGetUniformLocation(g_sh_fighter.prog.vertexShader, "tintColor");

    AttrInfo_Init(&g_attr_stage);
    AttrInfo_AddLoader(&g_attr_stage, 0, GPU_FLOAT, 3);         // v0: position
    AttrInfo_AddLoader(&g_attr_stage, 1, GPU_FLOAT, 2);         // v1: uv
    AttrInfo_AddLoader(&g_attr_stage, 2, GPU_UNSIGNED_BYTE, 4); // v2: rgba

    AttrInfo_Init(&g_attr_fighter);
    AttrInfo_AddLoader(&g_attr_fighter, 0, GPU_FLOAT, 3);         // v0: position
    AttrInfo_AddLoader(&g_attr_fighter, 1, GPU_FLOAT, 2);         // v1: uv
    AttrInfo_AddLoader(&g_attr_fighter, 2, GPU_BYTE, 3);          // v2: normal
    AttrInfo_AddLoader(&g_attr_fighter, 3, GPU_UNSIGNED_BYTE, 1); // v3: weight_a
    return 1;
}

static void free_shaders(void) {
    if (g_sh_stage.dvlb != NULL) {
        shaderProgramFree(&g_sh_stage.prog);
        DVLB_Free(g_sh_stage.dvlb);
        g_sh_stage.dvlb = NULL;
    }
    if (g_sh_fighter.dvlb != NULL) {
        shaderProgramFree(&g_sh_fighter.prog);
        DVLB_Free(g_sh_fighter.dvlb);
        g_sh_fighter.dvlb = NULL;
    }
}

// ---- Hierarchical bone pose evaluation (exercises live 2-bone GPU skinning) ----

static void build_fighter_pose(const ScFighterAsset *f, float anim_t, C3D_Mtx *out_world) {
    uint32_t count = f->bone_count < MAX_BONES ? f->bone_count : MAX_BONES;
    int16_t stack_idx[32];
    int sp = 0;

    for (uint32_t i = 0; i < count; ++i) {
        const ScFighterBone *b = &f->bones[i];
        int parent_idx = sp > 0 ? (int)stack_idx[sp - 1] : -1;
        float rel_x = b->ofs_a[0];
        float rel_y = b->ofs_a[1];
        float rel_z = b->ofs_a[2];
        if (parent_idx >= 0) {
            const ScFighterBone *p = &f->bones[parent_idx];
            rel_x -= p->ofs_a[0];
            rel_y -= p->ofs_a[1];
            rel_z -= p->ofs_a[2];
        }

        C3D_Mtx local;
        Mtx_Identity(&local);
        Mtx_Translate(&local, rel_x, rel_y, rel_z, true);

        // Gentle breathing / idle sway so GPU 2-bone skinning is visibly active.
        if (i == 0u) {
            Mtx_Translate(&local, 0.0f, 0.35f * sinf(anim_t * 2.0f), 0.0f, true);
        } else if (b->node_id == 0x03 || b->node_id == 0x04) {
            Mtx_RotateX(&local, 0.06f * sinf(anim_t * 2.0f), true);
        }

        if (parent_idx >= 0) {
            Mtx_Multiply(&out_world[i], &out_world[parent_idx], &local);
        } else {
            out_world[i] = local;
        }

        if (sp < 32) {
            stack_idx[sp++] = (int16_t)i;
        }
        for (uint16_t pop = 0; pop < b->pop && sp > 0; ++pop) {
            sp--;
        }
    }
}

// ---- Drawing passes ----

static u32 draw_stage_pass(const C3D_Mtx *mvp_sky, const C3D_Mtx *mvp_world) {
    u32 tris = 0u;
    C3D_BindProgram(&g_sh_stage.prog);
    C3D_SetAttrInfo(&g_attr_stage);
    C3D_CullFace(GPU_CULL_NONE);

    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);

    uint16_t cur_layer = 0xFFFFu;
    C3D_Tex *bound_tex = NULL;

    for (uint32_t i = 0; i < g_stage.mesh_count; ++i) {
        const ScStageMesh *m = &g_stage.meshes[i];
        if (m->index_count < 3u) {
            continue;
        }

        if (m->layer != cur_layer) {
            cur_layer = m->layer;
            if (cur_layer == SC_LAYER_SKY) {
                C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
                C3D_AlphaTest(true, GPU_GREATER, 4);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
                C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_sh_stage.u_mvp, mvp_sky);
            } else if (cur_layer == SC_LAYER_OPAQUE) {
                C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
                C3D_AlphaTest(false, GPU_ALWAYS, 0);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
                C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_sh_stage.u_mvp, mvp_world);
            } else if (cur_layer == SC_LAYER_ALPHATEST) {
                C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
                C3D_AlphaTest(true, GPU_GEQUAL, 160);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
                C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_sh_stage.u_mvp, mvp_world);
            } else {
                C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
                C3D_AlphaTest(true, GPU_GREATER, 4);
                C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                               GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
                C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_sh_stage.u_mvp, mvp_world);
            }
        }

        C3D_Tex *tex = sc_tex_pack_find(&g_stage.tex_pack, m->tex_index);
        if (tex != NULL && tex != bound_tex) {
            C3D_TexBind(0, tex);
            bound_tex = tex;
        }

        C3D_BufInfo *buf = C3D_GetBufInfo();
        BufInfo_Init(buf);
        const uint8_t *vptr = (const uint8_t *)g_stage.vbo + (size_t)m->vertex_base * sizeof(ScStageVertex);
        BufInfo_Add(buf, vptr, sizeof(ScStageVertex), 3, 0x210);
        C3D_DrawElements(GPU_TRIANGLES, (int)m->index_count, C3D_UNSIGNED_SHORT, g_stage.ibo + m->index_offset);
        tris += m->index_count / 3u;
    }

    return tris;
}

static u32 draw_fighter(ScFighterAsset *f, const C3D_Mtx *mvp, float anim_t) {
    static C3D_Mtx bone_world[MAX_BONES];
    u32 tris = 0u;

    build_fighter_pose(f, anim_t, bone_world);

    C3D_BindProgram(&g_sh_fighter.prog);
    C3D_SetAttrInfo(&g_attr_fighter);
    C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    C3D_CullFace(GPU_CULL_NONE);

    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
    C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);

    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_sh_fighter.u_mvp, mvp);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_light_dir, 0.35f, 0.72f, 0.60f, 0.0f);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_tint, 1.0f, 1.0f, 1.0f, 1.0f);

    C3D_Tex *bound_tex = NULL;
    for (uint32_t i = 0; i < f->part_count; ++i) {
        const ScFighterPart *part = &f->parts[i];
        if (part->index_count < 3u) {
            continue;
        }
        uint32_t bi = part->bone_index < f->bone_count && part->bone_index < MAX_BONES ? part->bone_index : 0u;
        const ScFighterBone *b = &f->bones[bi];

        C3D_Tex *tex = sc_tex_pack_find(&f->tex_pack, part->tex_index);
        if (tex != NULL && tex != bound_tex) {
            C3D_TexBind(0, tex);
            bound_tex = tex;
        }

        // For vertical-slice pose, both slots use bone world matrix centered at bone pivot.
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_sh_fighter.u_mtx_a, &bone_world[bi]);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_sh_fighter.u_mtx_b, &bone_world[bi]);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_ofs_a, b->ofs_a[0], b->ofs_a[1], b->ofs_a[2], 1.0f);
        C3D_FVUnifSet(GPU_VERTEX_SHADER, g_sh_fighter.u_ofs_b, b->ofs_a[0], b->ofs_a[1], b->ofs_a[2], 1.0f);

        C3D_BufInfo *buf = C3D_GetBufInfo();
        BufInfo_Init(buf);
        const uint8_t *vptr = (const uint8_t *)f->vbo + (size_t)part->vertex_base * sizeof(ScFighterVertex);
        BufInfo_Add(buf, vptr, sizeof(ScFighterVertex), 4, 0x3210);
        C3D_DrawElements(GPU_TRIANGLES, (int)part->index_count, C3D_UNSIGNED_SHORT, f->ibo + part->index_offset);
        tris += part->index_count / 3u;
    }

    return tris;
}

// ---- Entry point ----

int main(void) {
    gfxInitDefault();
    gfxSet3D(false); // Old 3DS target: 2D mono top screen only.
    consoleInit(GFX_BOTTOM, NULL); // Depthless bottom console.

    C3D_Init(C3D_CMDBUF_BYTES);

    // Mandatory hardware rule: GPU_RB_DEPTH24_STENCIL8 (never W-buffer or DEPTH16).
    C3D_RenderTarget *top = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    if (top == NULL) {
        printf("3ds-SparkingComet: render target alloc failed\n");
        C3D_Fini();
        gfxExit();
        return 1;
    }
    C3D_RenderTargetSetOutput(top, GFX_TOP, GFX_LEFT, DISPLAY_TRANSFER_FLAGS);

    printf("\x1b[1;1H=== 3ds-SparkingComet (Phase 1) ===");
    printf("\x1b[3;1HLoading stage & fighters...");
    gfxFlushBuffers();
    gfxSwapBuffers();

    int shaders_ok = init_shaders();
    Mtx_PerspTilt(&g_proj_sky, C3D_AngleFromDegrees(55.0f), C3D_AspectRatioTop, 10.0f, 80000.0f, false);
    Mtx_PerspTilt(&g_proj_world, C3D_AngleFromDegrees(55.0f), C3D_AspectRatioTop, 1.5f, 12000.0f, false);

    if (shaders_ok) {
        int ok_s = sc_stage_load(BASE_SD_DIR "/stage_00.scstg", BASE_SD_DIR "/stage_00.sctex", &g_stage);
        int ok_f0 = sc_fighter_load(BASE_SD_DIR "/fighter_000.scmdl", BASE_SD_DIR "/fighter_000.sctex", &g_fighters[0]);
        int ok_f1 = sc_fighter_load(BASE_SD_DIR "/fighter_001.scmdl", BASE_SD_DIR "/fighter_001.sctex", &g_fighters[1]);
        g_assets_ok = ok_s && ok_f0 && ok_f1;
    }

    u32 total_vram_kb = (g_stage.tex_pack.vram_bytes + g_fighters[0].tex_pack.vram_bytes +
                         g_fighters[1].tex_pack.vram_bytes) >> 10;
    u32 total_spill_kb = (g_stage.tex_pack.fcram_bytes + g_fighters[0].tex_pack.fcram_bytes +
                          g_fighters[1].tex_pack.fcram_bytes) >> 10;

    printf("\x1b[2J\x1b[1;1H=== 3ds-SparkingComet (Phase 1) ===");
    if (!g_assets_ok) {
        printf("\x1b[3;1HShaders: %s  Assets: MISSING", shaders_ok ? "OK" : "FAIL");
        printf("\x1b[5;1HCook assets with tools/cooker.py:");
        printf("\x1b[6;1H  cook-slice <iso> --out sdmc:/3ds/");
        printf("\x1b[7;1H  SparkingComet");
        printf("\x1b[10;1HPress START to exit.");
    } else {
        printf("\x1b[3;1HStage+2 Fighters loaded (PICA200)");
        printf("\x1b[4;1HTex VRAM : %4lu KiB  Spill: %3lu KiB",
               (unsigned long)total_vram_kb, (unsigned long)total_spill_kb);
        printf("\x1b[5;1HLinearFr : %5lu KiB", (unsigned long)(linearSpaceFree() >> 10));
        printf("\x1b[10;1HC-Pad: Orbit  L/R: Zoom");
        printf("\x1b[11;1HA: Pause Anim  START: Exit");
    }

    float yaw = 0.0f;
    float pitch = 0.14f;
    float dist = 54.0f;
    float anim_t = 0.0f;
    int paused = 0;

    u64 prev_tick = svcGetSystemTick();
    u32 frames = 0u;
    u32 last_tris = 0u;

    while (aptMainLoop()) {
        hidScanInput();
        u32 k_down = hidKeysDown();
        u32 k_held = hidKeysHeld();
        if (k_down & KEY_START) {
            break;
        }
        if (k_down & KEY_A) {
            paused = !paused;
        }

        circlePosition cpad;
        hidCircleRead(&cpad);
        if (abs(cpad.dx) > 15) {
            yaw += (float)cpad.dx * 0.00028f;
        }
        if (abs(cpad.dy) > 15) {
            pitch += (float)cpad.dy * 0.00018f;
            if (pitch < -0.25f) pitch = -0.25f;
            if (pitch > 0.85f) pitch = 0.85f;
        }
        if (k_held & KEY_L) {
            dist -= 0.8f;
            if (dist < 18.0f) dist = 18.0f;
        }
        if (k_held & KEY_R) {
            dist += 0.8f;
            if (dist > 140.0f) dist = 140.0f;
        }

        if (!paused) {
            anim_t += 1.0f / 60.0f;
        }

        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
        C3D_RenderTargetClear(top, C3D_CLEAR_ALL, CLEAR_COLOR, 0);
        C3D_FrameDrawOn(top);

        if (g_assets_ok) {
            float target_y = 12.0f;
            float cam_x = dist * cosf(pitch) * sinf(yaw);
            float cam_y = target_y + dist * sinf(pitch);
            float cam_z = dist * cosf(pitch) * cosf(yaw);

            C3D_Mtx view_sky;
            C3D_Mtx view_world;
            C3D_FVec eye_sky = FVec3_New(0.0f, 0.0f, 0.0f);
            C3D_FVec look_sky = FVec3_New(-cam_x, -cam_y + target_y, -cam_z);
            C3D_FVec up = FVec3_New(0.0f, 1.0f, 0.0f);
            Mtx_LookAt(&view_sky, eye_sky, look_sky, up, false);

            C3D_FVec eye = FVec3_New(cam_x, cam_y, cam_z);
            C3D_FVec target = FVec3_New(0.0f, target_y, 0.0f);
            Mtx_LookAt(&view_world, eye, target, up, false);

            C3D_Mtx mvp_sky;
            C3D_Mtx mvp_world;
            Mtx_Multiply(&mvp_sky, &g_proj_sky, &view_sky);
            Mtx_Multiply(&mvp_world, &g_proj_world, &view_world);

            u32 tris = draw_stage_pass(&mvp_sky, &mvp_world);

            C3D_Mtx m0, m1, mvp0, mvp1;
            Mtx_Identity(&m0);
            Mtx_Translate(&m0, -14.0f, 0.0f, 0.0f, true);
            Mtx_RotateY(&m0, C3D_AngleFromDegrees(90.0f), true);
            Mtx_Multiply(&mvp0, &mvp_world, &m0);
            tris += draw_fighter(&g_fighters[0], &mvp0, anim_t);

            Mtx_Identity(&m1);
            Mtx_Translate(&m1, 14.0f, 0.0f, 0.0f, true);
            Mtx_RotateY(&m1, C3D_AngleFromDegrees(-90.0f), true);
            Mtx_Multiply(&mvp1, &mvp_world, &m1);
            tris += draw_fighter(&g_fighters[1], &mvp1, anim_t + 1.5f);
            last_tris = tris;
        }

        C3D_FrameEnd(0);
        frames++;
        if (g_assets_ok && (frames % 15u) == 0u) {
            u64 now = svcGetSystemTick();
            float elapsed_ms = (float)(now - prev_tick) / (float)CPU_TICKS_PER_MSEC;
            float avg_ms = elapsed_ms / 15.0f;
            float fps = avg_ms > 0.01f ? 1000.0f / avg_ms : 0.0f;
            prev_tick = now;
            printf("\x1b[7;1HFPS: %5.1f (%5.1f ms)  Tris: %5lu",
                   fps, avg_ms, (unsigned long)last_tris);
        }
    }

    C3D_RenderTargetDelete(top);
    C3D_Fini();
    sc_fighter_free(&g_fighters[0]);
    sc_fighter_free(&g_fighters[1]);
    sc_stage_free(&g_stage);
    free_shaders();
    gfxExit();
    return 0;
}
