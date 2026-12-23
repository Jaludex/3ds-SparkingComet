#include <3ds.h>
#include <stdio.h>

#include "bt3_headless_sim.h"

/* BT3 combat call stacks exceed libctru's 32 KiB default stack size. */
u32 __stacksize__ = 128u * 1024u;

static const char *kSimDir = "sdmc:/3ds/SparkingComet/sim";
static const char *kReportPath = "sdmc:/3ds/SparkingComet/sim/headless_report.txt";
static const char *kHoldFlagPath = "sdmc:/3ds/SparkingComet/sim/hold.flag";

static void write_report(const ScSimReport *r, uint64_t elapsed_ms) {
    FILE *fp = fopen(kReportPath, "w");
    if (fp == NULL) {
        return;
    }
    double fps = (elapsed_ms > 0u) ? ((double)r->frames_run * 1000.0 / (double)elapsed_ms) : 0.0;
    fprintf(fp, "status=%d\n", r->status);
    fprintf(fp, "frames_run=%d\n", (int)r->frames_run);
    fprintf(fp, "fight_frames=%d\n", (int)r->fight_frames);
    fprintf(fp, "matches_completed=%d\n", (int)r->matches_completed);
    fprintf(fp, "elapsed_ms=%llu\n", (unsigned long long)elapsed_ms);
    fprintf(fp, "fps=%.2f\n", fps);
    fprintf(fp, "heap_peak_bytes=%u\n", (unsigned)r->heap_peak_bytes);
    fprintf(fp, "heap_peak_kib=%u\n", (unsigned)(r->heap_peak_bytes >> 10));
    fprintf(fp, "heap_total_bytes=%u\n", (unsigned)r->heap_total_bytes);
    fprintf(fp, "heap_failed_allocs=%d\n", (int)r->heap_failed_allocs);
    fprintf(fp, "init_hp0=%d\n", (int)r->init_hp[0]);
    fprintf(fp, "init_hp1=%d\n", (int)r->init_hp[1]);
    fprintf(fp, "min_hp0=%d\n", (int)r->min_hp[0]);
    fprintf(fp, "min_hp1=%d\n", (int)r->min_hp[1]);
    fprintf(fp, "final_hp0=%d\n", (int)r->final_hp[0]);
    fprintf(fp, "final_hp1=%d\n", (int)r->final_hp[1]);
    fprintf(fp, "pos_delta_sum=%.3f\n", (double)r->pos_delta_sum);
    fprintf(fp, "final_seq_state=%d\n", (int)r->final_seq_state);
    fprintf(fp, "sha256=%s\n", r->sha256_hex);
    fprintf(fp, "missing_ptid=%d\n", (int)r->missing_ptid);
    fprintf(fp, "missing_flid=%d\n", (int)r->missing_flid);
    fprintf(fp, "error_msg=%s\n", r->error_msg);
    fclose(fp);
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    gfxInitDefault();
    PrintConsole top_con, bot_con;
    consoleInit(GFX_TOP, &top_con);
    consoleInit(GFX_BOTTOM, &bot_con);

    consoleSelect(&top_con);
    printf("3ds-SparkingComet — Phase 2 Headless Sim\n");
    printf("Dir: %s\n", kSimDir);
    printf("Running 1800 frames (Stage 0, Goku vs Goku)...\n");
    gfxFlushBuffers();
    gfxSwapBuffers();

    ScSimConfig cfg;
    cfg.sim_dir = kSimDir;
    cfg.target_frames = 1800;
    cfg.stage = 0;
    cfg.chara[0] = 0;
    cfg.chara[1] = 1;
    cfg.seed = 0x12345678u;
    cfg.heap_bytes = 20u * 1024u * 1024u;

    ScSimReport rep;
    uint64_t t0 = osGetTime();
    int rc = sc_sim_run(&cfg, &rep);
    uint64_t elapsed_ms = osGetTime() - t0;

    write_report(&rep, elapsed_ms);

    double fps = (elapsed_ms > 0u) ? ((double)rep.frames_run * 1000.0 / (double)elapsed_ms) : 0.0;
    printf("\nstatus=%d  elapsed=%llu ms (%.1f FPS)\n",
           rc, (unsigned long long)elapsed_ms, fps);
    printf("frames=%d  fight=%d  matches=%d  seq=%d\n",
           (int)rep.frames_run, (int)rep.fight_frames,
           (int)rep.matches_completed, (int)rep.final_seq_state);
    printf("HP0: %d -> %d (min %d)\n",
           (int)rep.init_hp[0], (int)rep.final_hp[0], (int)rep.min_hp[0]);
    printf("HP1: %d -> %d (min %d)\n",
           (int)rep.init_hp[1], (int)rep.final_hp[1], (int)rep.min_hp[1]);
    printf("pos_delta=%.2f\n", (double)rep.pos_delta_sum);
    if (rep.error_msg[0] != '\0') {
        printf("ERROR: %s\n", rep.error_msg);
    }

    consoleSelect(&bot_con);
    printf("Heap peak: %u KiB / %u KiB\n",
           (unsigned)(rep.heap_peak_bytes >> 10),
           (unsigned)(rep.heap_total_bytes >> 10));
    printf("Heap fails: %d\n", (int)rep.heap_failed_allocs);
    printf("SHA-256:\n%.32s\n%s\n", rep.sha256_hex, rep.sha256_hex + 32);
    printf("\nReport written to SDMC.\n");

    FILE *hold_fp = fopen(kHoldFlagPath, "rb");
    int hold = (hold_fp != NULL);
    if (hold_fp != NULL) {
        fclose(hold_fp);
    }
    if (hold) {
        printf("hold.flag present: press START to exit.\n");
    }

    int vblanks = 0;
    while (aptMainLoop()) {
        hidScanInput();
        if (hidKeysDown() & KEY_START) {
            break;
        }
        gfxFlushBuffers();
        gfxSwapBuffers();
        gspWaitForVBlank();
        if (!hold && ++vblanks >= 60) {
            break;
        }
    }

    gfxExit();
    return (rc == 0) ? 0 : 1;
}
