#include "sc_video.h"

#include <3ds.h>
#include <citro3d.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sc_app_state.h"
#include "sc_asset_mgr.h"
#include "sc_formats.h"
#include "sc_input.h"
#include "sc_menu_gfx.h"
#include "sc_renderer.h"

#define SC_VIDEO_NDSP_CH       18
#define SC_VIDEO_AUD_BUF_BYTES (16u * 1024u) /* ~371 ms per half at 22050 Hz PCM16 mono */
#define SC_VIDEO_SKIP_FADE_FRM 18u

static void video_refill_audio(FILE *fp_aud, uint32_t *aud_rem, uint32_t sample_frame,
                               uint8_t *buf_mem, ndspWaveBuf *wb) {
    if (fp_aud == NULL || *aud_rem == 0u) {
        return;
    }
    if (wb->status != NDSP_WBUF_FREE && wb->status != NDSP_WBUF_DONE) {
        return;
    }
    uint32_t want = SC_VIDEO_AUD_BUF_BYTES;
    if (want > *aud_rem) {
        want = *aud_rem;
    }
    want -= (want % sample_frame);
    if (want == 0u) {
        *aud_rem = 0u;
        return;
    }
    size_t got = fread(buf_mem, 1u, (size_t)want, fp_aud);
    got -= (got % (size_t)sample_frame);
    if (got == 0u) {
        *aud_rem = 0u;
        return;
    }
    *aud_rem -= (uint32_t)got;
    DSP_FlushDataCache(buf_mem, (u32)got);
    memset(wb, 0, sizeof(*wb));
    wb->data_vaddr = buf_mem;
    wb->nsamples = (u32)(got / (size_t)sample_frame);
    wb->looping = false;
    ndspChnWaveBufAdd(SC_VIDEO_NDSP_CH, wb);
}

int sc_video_play_file(const char *path, int skippable) {
    if (path == NULL || g_sc_app.top_target == NULL) {
        return 0;
    }

    FILE *fp_vid = fopen(path, "rb");
    if (fp_vid == NULL) {
        return 0;
    }
    setvbuf(fp_vid, NULL, _IOFBF, 64u << 10);

    if (fseek(fp_vid, 0, SEEK_END) != 0) {
        fclose(fp_vid);
        return 0;
    }
    long fsz = ftell(fp_vid);
    if (fsz <= (long)sizeof(ScScvdHeader) || fseek(fp_vid, 0, SEEK_SET) != 0) {
        fclose(fp_vid);
        return 0;
    }

    uint8_t hdr_raw[sizeof(ScScvdHeader)];
    if (fread(hdr_raw, 1u, sizeof(hdr_raw), fp_vid) != sizeof(hdr_raw)) {
        fclose(fp_vid);
        return 0;
    }

    ScScvdHeader hdr;
    if (sc_scvd_validate(hdr_raw, sizeof(hdr_raw), (uint64_t)fsz, &hdr) != SC_OK) {
        fclose(fp_vid);
        return 0;
    }

    /* Pause menu renderer & audio so video owns VRAM/ndsp cleanly. */
    sc_assets_audio_stop_all();
    sc_menu_gfx_set_active(0);
    sc_menu_gfx_clear_cache();
    C3D_FrameSync();
    C3D_TexBind(0, NULL);

    uint8_t *frame_buf = (uint8_t *)linearAlloc((size_t)hdr.frame_bytes);
    ScStageVertex *vbo = (ScStageVertex *)linearAlloc(6u * sizeof(ScStageVertex));
    C3D_Tex tex;
    memset(&tex, 0, sizeof(tex));
    int tex_ok = (frame_buf != NULL && vbo != NULL)
        ? (C3D_TexInitVRAM(&tex, hdr.tex_w, hdr.tex_h, GPU_ETC1) ? 1 : 0)
        : 0;
    if (!tex_ok) {
        if (vbo != NULL) linearFree(vbo);
        if (frame_buf != NULL) linearFree(frame_buf);
        fclose(fp_vid);
        sc_menu_gfx_set_active(1);
        sc_menu_gfx_begin_frame();
        Dma_ResetBuffers();
        return 0;
    }
    C3D_TexSetFilter(&tex, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);

    /* Optional dedicated sequential audio stream (PCM16 mono/stereo on ndsp channel 18). */
    FILE *fp_aud = NULL;
    uint8_t *aud_buf[2] = { NULL, NULL };
    ndspWaveBuf wbuf[2];
    memset(wbuf, 0, sizeof(wbuf));
    uint32_t aud_rem = 0u;
    uint32_t sample_frame = (hdr.audio_channels > 0u) ? ((uint32_t)hdr.audio_channels * 2u) : 2u;
    int audio_active = 0;

    if (hdr.audio_bytes > 0u && sc_assets_audio_ok() && sc_assets_audio_sys()->ndsp_available) {
        fp_aud = fopen(path, "rb");
        if (fp_aud != NULL) {
            setvbuf(fp_aud, NULL, _IOFBF, 64u << 10);
            aud_buf[0] = (uint8_t *)linearAlloc(SC_VIDEO_AUD_BUF_BYTES);
            aud_buf[1] = (uint8_t *)linearAlloc(SC_VIDEO_AUD_BUF_BYTES);
            if (aud_buf[0] != NULL && aud_buf[1] != NULL &&
                fseek(fp_aud, (long)hdr.audio_offset, SEEK_SET) == 0) {
                aud_rem = hdr.audio_bytes;
                ndspChnReset(SC_VIDEO_NDSP_CH);
                ndspChnSetInterp(SC_VIDEO_NDSP_CH, NDSP_INTERP_LINEAR);
                ndspChnSetRate(SC_VIDEO_NDSP_CH, (float)hdr.audio_rate);
                ndspChnSetFormat(SC_VIDEO_NDSP_CH,
                                 (hdr.audio_channels == 2u) ? NDSP_FORMAT_STEREO_PCM16 : NDSP_FORMAT_MONO_PCM16);
                float mix[12];
                memset(mix, 0, sizeof(mix));
                mix[0] = 0.85f;
                mix[1] = 0.85f;
                ndspChnSetMix(SC_VIDEO_NDSP_CH, mix);
                audio_active = 1;
            }
        }
    }

    /* Keep the Sparking Comet port info screen constant across boot logos and Opening Movie. */
    sc_input_draw_menu_bottom(SC_MENU_BOT_PORT_INFO, 0u, 0);
    gfxFlushBuffers();

    /* Load frame 0 before starting playback clock. */
    if (fseek(fp_vid, (long)hdr.video_offset, SEEK_SET) != 0 ||
        fread(frame_buf, 1u, (size_t)hdr.frame_bytes, fp_vid) != (size_t)hdr.frame_bytes) {
        goto cleanup_fail;
    }
    GSPGPU_FlushDataCache(frame_buf, (u32)hdr.frame_bytes);
    C3D_TexLoadImage(&tex, frame_buf, GPU_TEXFACE_2D, 0);

    C3D_Mtx ortho;
    Mtx_OrthoTilt(&ortho, 0.0f, 400.0f, 240.0f, 0.0f, -1.0f, 1.0f, false);

    /* tex3ds encodes PNGs top-to-bottom (row 0 in tile row 0), whereas PICA200 samples V=1 at tile
     * row 0 and V=0 at the bottom tile row (where the 16-px black padding sits). */
    float u_max = (float)hdr.active_w / (float)hdr.tex_w;
    float v_pad = 1.0f - ((float)hdr.active_h / (float)hdr.tex_h);
    float v_top = (hdr.flags & SC_SCVD_FLAG_VFLIP) ? v_pad : 1.0f;
    float v_bot = (hdr.flags & SC_SCVD_FLAG_VFLIP) ? 1.0f : v_pad;

    /* Pre-fill both audio halves and anchor wall clock to playback start. */
    if (audio_active) {
        video_refill_audio(fp_aud, &aud_rem, sample_frame, aud_buf[0], &wbuf[0]);
        video_refill_audio(fp_aud, &aud_rem, sample_frame, aud_buf[1], &wbuf[1]);
    }

    C3D_FrameRate(60.0f);
    u64 start_tick = svcGetSystemTick();
    uint32_t cur_frame = 0u;
    uint32_t next_seq_frame = 1u;
    int skipping = 0;
    uint32_t skip_frm = 0u;
    int ret = 1;

    while (1) {
        if (!aptMainLoop()) {
            g_sc_app.menu_user_quit = 1;
            ret = -1;
            break;
        }
        hidScanInput();
        u32 down = hidKeysDown();
        if (skippable && !skipping &&
            (down & (KEY_START | KEY_A | KEY_B | KEY_TOUCH)) != 0u) {
            skipping = 1;
            skip_frm = 0u;
        }

        if (audio_active) {
            video_refill_audio(fp_aud, &aud_rem, sample_frame, aud_buf[0], &wbuf[0]);
            video_refill_audio(fp_aud, &aud_rem, sample_frame, aud_buf[1], &wbuf[1]);
        }

        u64 elapsed_ticks = svcGetSystemTick() - start_tick;
        double elapsed_ms = (double)elapsed_ticks / (double)CPU_TICKS_PER_MSEC;
        uint32_t target_frame = (uint32_t)((elapsed_ms * (double)hdr.fps_num) / (1000.0 * (double)hdr.fps_den));
        if (target_frame >= hdr.frame_count) {
            break;
        }

        if (target_frame != cur_frame) {
            if (target_frame != next_seq_frame) {
                long seek_pos = (long)((uint64_t)hdr.video_offset + (uint64_t)target_frame * (uint64_t)hdr.frame_bytes);
                if (fseek(fp_vid, seek_pos, SEEK_SET) != 0) {
                    break;
                }
            }
            if (fread(frame_buf, 1u, (size_t)hdr.frame_bytes, fp_vid) != (size_t)hdr.frame_bytes) {
                break;
            }
            cur_frame = target_frame;
            next_seq_frame = target_frame + 1u;
            GSPGPU_FlushDataCache(frame_buf, (u32)hdr.frame_bytes);
            C3D_TexLoadImage(&tex, frame_buf, GPU_TEXFACE_2D, 0);
        }

        uint8_t shade = 255u;
        if (skipping) {
            skip_frm++;
            if (skip_frm >= SC_VIDEO_SKIP_FADE_FRM) {
                break;
            }
            uint32_t rem = SC_VIDEO_SKIP_FADE_FRM - skip_frm;
            shade = (uint8_t)((rem * 255u) / SC_VIDEO_SKIP_FADE_FRM);
            if (audio_active) {
                float vol = (0.85f * (float)rem) / (float)SC_VIDEO_SKIP_FADE_FRM;
                float mix[12];
                memset(mix, 0, sizeof(mix));
                mix[0] = vol;
                mix[1] = vol;
                ndspChnSetMix(SC_VIDEO_NDSP_CH, mix);
            }
        }

        vbo[0] = (ScStageVertex){   0.0f,   0.0f, 0.0f, 0.0f,  v_top, shade, shade, shade, 255u };
        vbo[1] = (ScStageVertex){   0.0f, 240.0f, 0.0f, 0.0f,  v_bot, shade, shade, shade, 255u };
        vbo[2] = (ScStageVertex){ 400.0f,   0.0f, 0.0f, u_max, v_top, shade, shade, shade, 255u };
        vbo[3] = (ScStageVertex){ 400.0f,   0.0f, 0.0f, u_max, v_top, shade, shade, shade, 255u };
        vbo[4] = (ScStageVertex){   0.0f, 240.0f, 0.0f, 0.0f,  v_bot, shade, shade, shade, 255u };
        vbo[5] = (ScStageVertex){ 400.0f, 240.0f, 0.0f, u_max, v_bot, shade, shade, shade, 255u };
        GSPGPU_FlushDataCache(vbo, 6u * sizeof(ScStageVertex));

        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
        C3D_RenderTargetClear(g_sc_app.top_target, C3D_CLEAR_ALL, 0x000000FFu, 0);
        C3D_FrameDrawOn(g_sc_app.top_target);

        C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
        C3D_AlphaTest(false, GPU_ALWAYS, 0);
        C3D_CullFace(GPU_CULL_NONE);
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);

        C3D_BindProgram(sc_renderer_stage_prog());
        C3D_SetAttrInfo(sc_renderer_stage_attr());
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, sc_renderer_stage_u_mvp(), &ortho);

        C3D_TexBind(0, &tex);
        C3D_TexEnv *env0 = C3D_GetTexEnv(0);
        C3D_TexEnvInit(env0);
        C3D_TexEnvSrc(env0, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, 0);
        C3D_TexEnvFunc(env0, C3D_Both, GPU_MODULATE);
        C3D_TexEnvInit(C3D_GetTexEnv(1));

        C3D_BufInfo buf;
        BufInfo_Init(&buf);
        BufInfo_Add(&buf, vbo, sizeof(ScStageVertex), 3, 0x210);
        C3D_SetBufInfo(&buf);
        C3D_DrawArrays(GPU_TRIANGLES, 0, 6);

        C3D_FrameEnd(0);
    }

    goto cleanup_done;

cleanup_fail:
    ret = 0;

cleanup_done:
    if (audio_active) {
        ndspChnWaveBufClear(SC_VIDEO_NDSP_CH);
        ndspChnReset(SC_VIDEO_NDSP_CH);
    }
    C3D_FrameSync();
    C3D_TexBind(0, NULL);
    C3D_TexDelete(&tex);
    if (aud_buf[0] != NULL) linearFree(aud_buf[0]);
    if (aud_buf[1] != NULL) linearFree(aud_buf[1]);
    if (fp_aud != NULL) fclose(fp_aud);
    linearFree(vbo);
    linearFree(frame_buf);
    fclose(fp_vid);

    /* Restore BT3 menu renderer cleanly for Title Screen. */
    sc_menu_gfx_set_active(1);
    sc_menu_gfx_begin_frame();
    Dma_ResetBuffers();
    return ret;
}

void Movie_PlayOpening(void) {
    int rc = sc_video_play_file(SC_BASE_SD_DIR "/intro.scvid", 1);
    if (rc < 0) {
        longjmp(g_sc_app.menu_exit_jmp, 1);
    }
}

void Movie_PlayEnding(void) {
    int rc = sc_video_play_file(SC_BASE_SD_DIR "/ending.scvid", 1);
    if (rc < 0) {
        longjmp(g_sc_app.menu_exit_jmp, 1);
    }
}
