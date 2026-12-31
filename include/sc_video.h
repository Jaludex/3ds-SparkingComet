#ifndef SPARKING_SC_VIDEO_H
#define SPARKING_SC_VIDEO_H

/*
 * Native Old 3DS PICA200 ETC1 + ndsp PCM16 video player (.scvid).
 * Budget: ~96 KiB linear FCRAM + 32 KiB VRAM (100% freed on exit), ~0% CPU decoding.
 * Also provides the strong Movie_PlayOpening() symbol called by BT3 Progress_Main/FirstRun_Main.
 */

/* Play a cooked .scvid file fullscreen on the top screen.
 * Returns: 1 = finished or skipped by user, 0 = file missing/invalid, -1 = HOME quit (!aptMainLoop). */
int  sc_video_play_file(const char *path, int skippable);

/* BT3 core/menu entry point for the Opening Movie (DATA/ZS3USOP.PSS -> intro.scvid). */
void Movie_PlayOpening(void);

#endif /* SPARKING_SC_VIDEO_H */
