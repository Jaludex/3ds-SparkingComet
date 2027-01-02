#include "bt3_platform.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef __3DS__
#include <3ds.h>
#else
#include <time.h>
#endif

/* ---- Dummy MMIO registers (replaces raw PS2 0x1000xxxx / 0x1200xxxx accesses) ---- */

volatile uint32_t gScMmioRegs[12] = { 0u };
volatile uint64_t gScMmioDummy64 = 0u;
volatile uint32_t gScTimerCount[4] = { 0u, 0u, 0u, 0u };
volatile uint32_t gScTimerMode[4] = { 0u, 0u, 0u, 0u };
volatile uint32_t gScTimerComp[4] = { 0u, 0u, 0u, 0u };
static volatile uint32_t g_dma_chcr[3] = { 0u, 0u, 0u };

volatile uint32_t *Port_DmaChcr(int channel) {
    int idx = (channel >= 0 && channel < 3) ? channel : 0;
    /* Clear DMA start bit immediately so synchronous waits never hang. */
    g_dma_chcr[idx] &= ~0x100u;
    return &g_dma_chcr[idx];
}

/* ---- Configurable game heap (default 19 MiB, < 20 MiB kill gate) ---- */

extern void Port_HeapStats(uint32_t *used_out, uint32_t *total_out);
extern uint32_t Port_HeapPeakBytes(void);
extern int32_t Port_HeapFailedAllocs(void);

static uint32_t g_heap_req_bytes = 19u * 1024u * 1024u;
static void *g_heap_buf = NULL;
static void *g_iop_allocs[64];
static uint32_t g_vblanks = 0u;
static uint32_t g_adx_frame_seq = 0u;
static int32_t (*g_vsync_handler)(int32_t) = NULL;

void sc_bt3_set_heap_size(uint32_t bytes) {
    g_heap_req_bytes = bytes;
}

uint32_t Port_GetHeapSize(void) {
    return g_heap_req_bytes;
}

void *Port_GameMalloc(uint32_t size) {
    if (size == 0u || size > UINT32_MAX - 31u) {
        return NULL;
    }
    size_t aligned = ((size_t)size + 31u) & ~(size_t)31u;
    if (g_heap_buf != NULL) {
        free(g_heap_buf);
        g_heap_buf = NULL;
    }
    g_heap_buf = calloc(1u, aligned);
    return g_heap_buf;
}

int Port_GameBigFree(unsigned int addr) {
    (void)addr;
    return 0;
}

void sc_bt3_heap_stats(uint32_t *used_bytes, uint32_t *total_bytes) {
    Port_HeapStats(used_bytes, total_bytes);
}

uint32_t sc_bt3_heap_peak(void) {
    return Port_HeapPeakBytes();
}

int32_t sc_bt3_heap_failed_allocs(void) {
    return Port_HeapFailedAllocs();
}

uint32_t sc_bt3_vblanks(void) {
    return g_vblanks;
}

static void vfs_worker_shutdown(void);

void sc_bt3_shutdown(void) {
    vfs_worker_shutdown();
    for (size_t i = 0; i < (sizeof(g_iop_allocs) / sizeof(g_iop_allocs[0])); ++i) {
        if (g_iop_allocs[i] != NULL) {
            free(g_iop_allocs[i]);
            g_iop_allocs[i] = NULL;
        }
    }
    free(g_heap_buf);
    g_heap_buf = NULL;
}

/* ---- Deterministic RNG state & seed ---- */

extern uint64_t gPortRandNext;
extern uint32_t gPortVu0R;
extern uint32_t gRandState[624];

/* Seed 0 selects live hardware clock entropy (matching PS2 timer-based Rand_Init);
 * any non-zero seed pins deterministic execution for host tests and UDS 2P lockstep. */
static uint32_t g_boot_seed = 0x12345678u;

void sc_bt3_set_seed(uint32_t seed) {
    g_boot_seed = seed;
}

long func_002BB390(void) {
    if (g_boot_seed != 0u) {
        return (long)g_boot_seed;
    }
#ifdef __3DS__
    uint64_t ticks = (uint64_t)svcGetSystemTick();
    uint64_t now_ms = (uint64_t)osGetTime();
    uint32_t mixed = (uint32_t)(ticks ^ (ticks >> 32) ^ now_ms ^ (now_ms << 13));
    return (long)(mixed != 0u ? mixed : 0x12345678u);
#else
    uint32_t t = (uint32_t)time(NULL);
    return (long)(t != 0u ? t : 0x12345678u);
#endif
}

static uint64_t fnv1a_bytes(uint64_t h, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= 0x100000001B3ull;
    }
    return h;
}

uint64_t sc_bt3_rng_digest(void) {
    uint64_t h = 0xCBF29CE484222325ull;
    h = fnv1a_bytes(h, &gPortRandNext, sizeof(gPortRandNext));
    h = fnv1a_bytes(h, &gPortVu0R, sizeof(gPortVu0R));
    h = fnv1a_bytes(h, gRandState, sizeof(gRandState));
    return h;
}

/* ---- Frame hook for headless simulation & 3DS draw pacing ---- */

static ScFrameHookFn g_frame_hook = NULL;
static ScMenuFrameHookFn g_menu_frame_hook = NULL;
static int32_t g_frame_limit = 0;
static int g_skip_draw = 0;
static int32_t g_frames_run = 0;

void sc_bt3_set_frame_hook(ScFrameHookFn fn) {
    g_frame_hook = fn;
}

void sc_bt3_set_menu_frame_hook(ScMenuFrameHookFn fn) {
    g_menu_frame_hook = fn;
}

int32_t Sc_MenuEndFrameHook(int32_t vsyncs) {
    g_adx_frame_seq++;
    if (g_menu_frame_hook != NULL) {
        return g_menu_frame_hook(vsyncs);
    }
    return 0;
}

void sc_bt3_set_frame_limit(int32_t max_frames, int skip_draw) {
    g_frame_limit = max_frames;
    g_skip_draw = skip_draw;
    g_frames_run = 0;
}

int32_t sc_bt3_frames_run(void) {
    return g_frames_run;
}

int Sc_IsDrawSkipped(void) {
    return g_skip_draw;
}

int32_t Sc_BattleFrameHook(void) {
    g_frames_run++;
    g_adx_frame_seq++;
    if (g_frame_hook != NULL) {
        return g_frame_hook();
    }
    int32_t flags = g_skip_draw ? 1 : 0;
    if (g_frame_limit > 0 && g_frames_run >= g_frame_limit) {
        flags |= 2;
    }
    return flags;
}

/* ---- Minimal loose-file virtual AFS backend (CRI ADXF) ---- */

#define SC_ADXF_SECTOR       2048
#define SC_ADXF_STAT_STOP    1
#define SC_ADXF_STAT_READING 2
#define SC_ADXF_STAT_END     3
#define SC_VFS_SZ_CACHE_MAX  4096

typedef struct ScAdxfHandle {
    FILE *fp;
    char path[448];
    long file_size;
    int32_t size_sct;
    int32_t pos_sct;
    volatile int32_t stat;
} ScAdxfHandle;

static int g_vfs_async_enabled = 0;
static uint32_t g_vfs_read_us = 0u;
static uint32_t g_vfs_read_bytes = 0u;
static uint32_t g_vfs_slow_kbps = 0u;
static uint32_t g_vfs_slow_open_ms = 0u;
static int32_t g_vfs_pt1_sizes[SC_VFS_SZ_CACHE_MAX];
static int g_vfs_pt1_sizes_init = 0;

#ifdef __3DS__
#include <3ds.h>
static inline uint32_t vfs_ticks_to_us(uint64_t dt) { return (uint32_t)((dt * 1000u) / 268112u); }

typedef struct ScVfsAsyncJob {
    ScAdxfHandle *h;
    char path[448];
    long ofs;
    size_t want;
    int32_t nsct;
    uint8_t *dst;
} ScVfsAsyncJob;

static Thread g_vfs_thread = NULL;
static LightEvent g_vfs_ev_req;
static ScVfsAsyncJob g_vfs_job;
static volatile int g_vfs_job_active = 0;
static volatile int g_vfs_thread_quit = 0;

static void vfs_worker_main(void *arg) {
    (void)arg;
    while (!g_vfs_thread_quit) {
        LightEvent_Wait(&g_vfs_ev_req);
        if (g_vfs_thread_quit) {
            break;
        }
        if (!g_vfs_job_active || g_vfs_job.h == NULL) {
            continue;
        }
        ScAdxfHandle *h = g_vfs_job.h;
        uint64_t jt0 = svcGetSystemTick();
        if (g_vfs_slow_open_ms > 0u) {
            svcSleepThread((s64)g_vfs_slow_open_ms * 1000000LL);
        }
        FILE *fp = fopen(g_vfs_job.path, "rb");
        size_t got = 0u;
        if (fp != NULL) {
            setvbuf(fp, NULL, _IOFBF, 64u << 10);
            if (g_vfs_job.ofs > 0) {
                fseek(fp, g_vfs_job.ofs, SEEK_SET);
            }
            got = fread(g_vfs_job.dst, 1u, g_vfs_job.want, fp);
            fclose(fp);
        }
        if (got < g_vfs_job.want) {
            memset(g_vfs_job.dst + got, 0, g_vfs_job.want - got);
        }
        if (g_vfs_slow_kbps > 0u) {
            /* Dev-only slow-SD simulation: pad the job up to bytes / throughput. */
            uint64_t need_us = ((uint64_t)got * 1000u) / g_vfs_slow_kbps;
            uint64_t have_us = vfs_ticks_to_us(svcGetSystemTick() - jt0);
            if (need_us > have_us) {
                svcSleepThread((s64)(need_us - have_us) * 1000LL);
            }
        }
        g_vfs_read_us += vfs_ticks_to_us(svcGetSystemTick() - jt0);
        g_vfs_read_bytes += (uint32_t)got;
        h->pos_sct += g_vfs_job.nsct;
        __sync_synchronize();
        h->stat = SC_ADXF_STAT_END;
        g_vfs_job_active = 0;
    }
}

static void vfs_worker_ensure(void) {
    if (g_vfs_thread != NULL) {
        return;
    }
    LightEvent_Init(&g_vfs_ev_req, RESET_ONESHOT);
    g_vfs_thread_quit = 0;
    g_vfs_job_active = 0;
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    /* Run slightly lower priority than main thread; FS IPC yields CPU cleanly either way. */
    g_vfs_thread = threadCreate(vfs_worker_main, NULL, 16u << 10, prio + 1, -2, false);
}

static void vfs_worker_wait_idle(const ScAdxfHandle *h) {
    while (g_vfs_job_active && (h == NULL || g_vfs_job.h == h)) {
        svcSleepThread(500000LL);
    }
}

static void vfs_worker_shutdown(void) {
    if (g_vfs_thread == NULL) {
        return;
    }
    vfs_worker_wait_idle(NULL);
    g_vfs_thread_quit = 1;
    LightEvent_Signal(&g_vfs_ev_req);
    threadJoin(g_vfs_thread, UINT64_MAX);
    threadFree(g_vfs_thread);
    g_vfs_thread = NULL;
}

static void vfs_prefetch_pt1_sizes(const char *root, const char *part_dir) {
    for (int i = 0; i < SC_VFS_SZ_CACHE_MAX; ++i) {
        g_vfs_pt1_sizes[i] = -1;
    }
    g_vfs_pt1_sizes_init = 1;
    /* Strip "sdmc:" prefix for raw FSUSER_OpenDirectory on ARCHIVE_SDMC. */
    const char *sd_path = root;
    if (strncmp(sd_path, "sdmc:", 5) == 0) {
        sd_path += 5;
    }
    char dir_utf8[320];
    snprintf(dir_utf8, sizeof(dir_utf8), "%s/%s", sd_path, part_dir);
    FS_Archive sdmc = 0;
    if (R_FAILED(FSUSER_OpenArchive(&sdmc, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, "")))) {
        return;
    }
    Handle dir_h = 0;
    if (R_SUCCEEDED(FSUSER_OpenDirectory(&dir_h, sdmc, fsMakePath(PATH_ASCII, dir_utf8)))) {
        FS_DirectoryEntry entries[32];
        u32 nread = 0u;
        while (R_SUCCEEDED(FSDIR_Read(dir_h, &nread, 32u, entries)) && nread > 0u) {
            for (u32 i = 0u; i < nread; ++i) {
                /* Parse "NNNNN.bin" from UTF-16 name. */
                const u16 *w = entries[i].name;
                int id = 0;
                int digits = 0;
                while (digits < 6 && w[digits] >= '0' && w[digits] <= '9') {
                    id = id * 10 + (int)(w[digits] - '0');
                    digits++;
                }
                if (digits > 0 && w[digits] == '.' && id >= 0 && id < SC_VFS_SZ_CACHE_MAX) {
                    g_vfs_pt1_sizes[id] = (int32_t)entries[i].fileSize;
                }
            }
        }
        FSDIR_Close(dir_h);
    }
    FSUSER_CloseArchive(sdmc);
}
#else
static void vfs_worker_ensure(void) {}
static void vfs_worker_wait_idle(const ScAdxfHandle *h) { (void)h; }
static void vfs_worker_shutdown(void) {}
static void vfs_prefetch_pt1_sizes(const char *root, const char *part_dir) {
    (void)root; (void)part_dir;
    for (int i = 0; i < SC_VFS_SZ_CACHE_MAX; ++i) {
        g_vfs_pt1_sizes[i] = -1;
    }
    g_vfs_pt1_sizes_init = 1;
}
#endif

void sc_vfs_set_slow(uint32_t kbps, uint32_t open_ms) {
    g_vfs_slow_kbps = kbps;
    g_vfs_slow_open_ms = open_ms;
}

void sc_vfs_take_prof(uint32_t *open_us, uint32_t *open_cnt, uint32_t *read_us, uint32_t *read_kb) {
    if (open_us) *open_us = 0u;
    if (open_cnt) *open_cnt = 0u;
    if (read_us) *read_us = g_vfs_read_us;
    if (read_kb) *read_kb = g_vfs_read_bytes >> 10;
    g_vfs_read_us = 0u;
    g_vfs_read_bytes = 0u;
}

void sc_vfs_set_async(int enable) {
    g_vfs_async_enabled = (enable != 0);
    if (g_vfs_async_enabled) {
        vfs_worker_ensure();
    }
}

static char g_vfs_root[256] = "gamedata";
static char g_vfs_part_dir[8][32] = {
    "pzs3us0", "pzs3us1", "pzs3us2", "", "", "", "", ""
};
static ScVfsMissingFn g_vfs_missing_hook = NULL;
static int g_vfs_has_missing = 0;
static int32_t g_vfs_missing_ptid = -1;
static int32_t g_vfs_missing_flid = -1;

void sc_vfs_set_root(const char *dir) {
    if (dir == NULL || dir[0] == '\0') {
        return;
    }
    snprintf(g_vfs_root, sizeof(g_vfs_root), "%s", dir);
    vfs_prefetch_pt1_sizes(g_vfs_root, g_vfs_part_dir[1]);
}

void sc_vfs_set_missing_hook(ScVfsMissingFn fn) {
    g_vfs_missing_hook = fn;
}

int sc_vfs_last_missing(int32_t *ptid_out, int32_t *flid_out) {
    if (ptid_out != NULL) {
        *ptid_out = g_vfs_missing_ptid;
    }
    if (flid_out != NULL) {
        *flid_out = g_vfs_missing_flid;
    }
    return g_vfs_has_missing;
}

void sc_vfs_clear_missing(void) {
    g_vfs_has_missing = 0;
    g_vfs_missing_ptid = -1;
    g_vfs_missing_flid = -1;
}

static long vfs_stat_size(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) {
        return -1;
    }
    return (long)st.st_size;
}

static void parse_part_name(const char *afs_name, char *out, size_t out_sz) {
    const char *base = afs_name;
    for (const char *p = afs_name; *p != '\0'; ++p) {
        if (*p == '\\' || *p == '/') {
            base = p + 1;
        }
    }
    size_t n = 0u;
    while (base[n] != '\0' && base[n] != '.' && base[n] != ';' && n + 1u < out_sz) {
        out[n] = (char)tolower((unsigned char)base[n]);
        n++;
    }
    out[n] = '\0';
}

int32_t ADXF_LoadPartitionNw(int32_t ptid, const char *fname, void *dir, void *ptinfo) {
    (void)dir;
    (void)ptinfo;
    if (fname != NULL) {
        parse_part_name(fname, g_vfs_part_dir[ptid & 7], sizeof(g_vfs_part_dir[0]));
    }
    return 0;
}

int32_t ADXF_GetPtStat(int32_t ptid) {
    (void)ptid;
    return 3; /* ADXF_STAT_READEND */
}

void *ADXF_Open(const char *fname, void *atr) {
    (void)fname;
    (void)atr;
    return NULL;
}

void *ADXF_OpenAfs(int32_t ptid, int32_t flid) {
    char rel[160];
    char full_path[448];
    snprintf(rel, sizeof(rel), "%s/%05d.bin", g_vfs_part_dir[ptid & 7], (int)flid);
    snprintf(full_path, sizeof(full_path), "%s/%s", g_vfs_root, rel);

    long sz = -1;
    if (ptid == 1 && g_vfs_pt1_sizes_init && flid >= 0 && flid < SC_VFS_SZ_CACHE_MAX) {
        sz = g_vfs_pt1_sizes[flid];
    }
    if (sz < 0) {
        sz = vfs_stat_size(full_path);
        if (sz >= 0 && ptid == 1 && g_vfs_pt1_sizes_init && flid >= 0 && flid < SC_VFS_SZ_CACHE_MAX) {
            g_vfs_pt1_sizes[flid] = (int32_t)sz;
        }
    }
    if (sz < 0) {
        g_vfs_has_missing = 1;
        g_vfs_missing_ptid = ptid;
        g_vfs_missing_flid = flid;
        if (g_vfs_missing_hook != NULL) {
            g_vfs_missing_hook(ptid, flid, rel);
        }
        return NULL;
    }
    ScAdxfHandle *h = (ScAdxfHandle *)calloc(1u, sizeof(ScAdxfHandle));
    if (h == NULL) {
        return NULL;
    }
    snprintf(h->path, sizeof(h->path), "%s", full_path);
    h->fp = NULL; /* Lazy open on ADXF_ReadNw so File_GetSize/File_Request do 0 SDMC opens. */
    h->file_size = sz;
    h->size_sct = (int32_t)((sz + SC_ADXF_SECTOR - 1) / SC_ADXF_SECTOR);
    h->stat = SC_ADXF_STAT_STOP;
    return h;
}

void ADXF_Close(void *hn) {
    ScAdxfHandle *h = (ScAdxfHandle *)hn;
    if (h != NULL) {
        vfs_worker_wait_idle(h);
        if (h->fp != NULL) {
            fclose(h->fp);
        }
        free(h);
    }
}

int32_t ADXF_ReadNw(void *hn, int32_t nsct, void *buf) {
    ScAdxfHandle *h = (ScAdxfHandle *)hn;
    if (h == NULL || buf == NULL || nsct <= 0) {
        return 0;
    }
    long ofs = (long)h->pos_sct * SC_ADXF_SECTOR;
    size_t want = (size_t)nsct * SC_ADXF_SECTOR;
    if (ofs >= h->file_size) {
        h->stat = SC_ADXF_STAT_END;
        return 0;
    }
#ifdef __3DS__
    if (g_vfs_async_enabled && g_vfs_thread != NULL) {
        vfs_worker_wait_idle(NULL);
        g_vfs_job.h = h;
        snprintf(g_vfs_job.path, sizeof(g_vfs_job.path), "%s", h->path);
        g_vfs_job.ofs = ofs;
        g_vfs_job.want = want;
        g_vfs_job.nsct = nsct;
        g_vfs_job.dst = (uint8_t *)buf;
        h->stat = SC_ADXF_STAT_READING;
        __sync_synchronize();
        g_vfs_job_active = 1;
        LightEvent_Signal(&g_vfs_ev_req);
        return nsct;
    }
#endif
    if (h->fp == NULL) {
        h->fp = fopen(h->path, "rb");
        if (h->fp == NULL) {
            h->stat = SC_ADXF_STAT_END;
            return 0;
        }
        setvbuf(h->fp, NULL, _IOFBF, 64u << 10);
    }
    fseek(h->fp, ofs, SEEK_SET);
    size_t got = fread(buf, 1u, want, h->fp);
    if (got < want) {
        memset((uint8_t *)buf + got, 0, want - got);
    }
    h->pos_sct += nsct;
    h->stat = SC_ADXF_STAT_END;
    return nsct;
}

int32_t ADXF_GetStat(void *hn) {
    ScAdxfHandle *h = (ScAdxfHandle *)hn;
    if (h == NULL) {
        return SC_ADXF_STAT_END;
    }
#ifdef __3DS__
    if (h->stat == SC_ADXF_STAT_READING) {
        svcSleepThread(0); /* Cooperative yield so worker thread advances even under tight poll loops. */
    }
#endif
    return h->stat;
}

int32_t ADXF_GetFsizeSct(void *hn) {
    ScAdxfHandle *h = (ScAdxfHandle *)hn;
    return h != NULL ? h->size_sct : 0;
}

int32_t ADXF_Seek(void *hn, int32_t pos, int32_t type) {
    ScAdxfHandle *h = (ScAdxfHandle *)hn;
    if (h == NULL) {
        return 0;
    }
    if (type == 0) {
        h->pos_sct = pos;
    } else if (type == 1) {
        h->pos_sct += pos;
    } else if (type == 2) {
        h->pos_sct = h->size_sct + pos;
    }
    return h->pos_sct;
}

int32_t ADXF_Stop(void *hn) {
    ScAdxfHandle *h = (ScAdxfHandle *)hn;
    if (h != NULL) {
        vfs_worker_wait_idle(h);
        h->stat = SC_ADXF_STAT_STOP;
    }
    return 0;
}

/* ---- CRI ADXM / ADXT audio stream state machine (for menu voices & Adx_StopAll) ---- */

typedef struct ScAdxtChan {
    int32_t  stat;   /* 0 = STOP, 3 = PLAYING, 5 = PLAYEND */
    int32_t  ticks;
    int32_t  vol;
    uint32_t last_frame;
} ScAdxtChan;

static ScAdxtChan g_adxt_chans[8];
static uint32_t g_adxt_next = 0u;

void ADXM_ExecMain(void) {
#ifdef __3DS__
    if (g_vfs_job_active) {
        svcSleepThread(500000LL);
    }
#endif
}
void ADXM_WaitVsync(void) {
    g_vblanks++;
    if (g_vsync_handler != NULL) {
        g_vsync_handler(0);
    }
}
static ScAdxHookFn g_adx_hook = NULL;

void sc_bt3_set_adx_hook(ScAdxHookFn fn) {
    g_adx_hook = fn;
}

static uint32_t adxt_slot_of(const ScAdxtChan *c) {
    if (c == NULL || c < g_adxt_chans || c >= g_adxt_chans + 8) {
        return 0xFFu;
    }
    /* BT3 creates 6 players in order: 0=BGM, 1=MAP, 2=SE0, 3=SE1, 4=VOICE0, 5=VOICE1. */
    uint32_t idx = (uint32_t)(c - g_adxt_chans);
    return (idx < 6u) ? idx : 0xFFu;
}

void ADXT_Stop(void *adxt) {
    ScAdxtChan *c = (ScAdxtChan *)adxt;
    if (c != NULL) {
        uint32_t slot = adxt_slot_of(c);
        if (g_adx_hook != NULL && slot < 6u) {
            (void)g_adx_hook(SC_ADX_OP_STOP, slot, 0u, 0, 0);
        }
        c->stat = 0; /* ADXT_STAT_STOP */
        c->ticks = 0;
    }
}
int32_t ADXT_GetStat(void *adxt) {
    ScAdxtChan *c = (ScAdxtChan *)adxt;
    if (c == NULL) {
        return 0;
    }
    if (c->stat == 3) {
        uint32_t slot = adxt_slot_of(c);
        if (g_adx_hook != NULL && slot < 6u && c->ticks < 0) {
            if (!g_adx_hook(SC_ADX_OP_IS_PLAYING, slot, 0u, 0, 0)) {
                c->stat = 5; /* ADXT_STAT_PLAYEND */
            }
            return c->stat;
        }
        if (c->ticks > 0) {
            if (g_adx_frame_seq != c->last_frame) {
                c->last_frame = g_adx_frame_seq;
                c->ticks--;
            }
        } else {
            c->stat = 5; /* ADXT_STAT_PLAYEND so scripted dialogues advance naturally */
        }
    }
    return c->stat;
}
void ADXT_Pause(void *adxt, int32_t sw) {
    ScAdxtChan *c = (ScAdxtChan *)adxt;
    if (c != NULL) {
        uint32_t slot = adxt_slot_of(c);
        if (g_adx_hook != NULL && slot < 6u) {
            (void)g_adx_hook(SC_ADX_OP_PAUSE, slot, 0u, sw, 0);
        }
    }
}
void ADXT_SetOutVol(void *adxt, int32_t vol) {
    ScAdxtChan *c = (ScAdxtChan *)adxt;
    if (c != NULL) {
        c->vol = vol;
        uint32_t slot = adxt_slot_of(c);
        if (g_adx_hook != NULL && slot < 6u) {
            (void)g_adx_hook(SC_ADX_OP_VOL, slot, 0u, vol, 0);
        }
    }
}
int32_t ADXT_GetOutVol(void *adxt) {
    ScAdxtChan *c = (ScAdxtChan *)adxt;
    return c != NULL ? c->vol : 0;
}
void ADXT_SetOutPan(void *adxt, int32_t chan, int32_t pan) {
    (void)chan;
    ScAdxtChan *c = (ScAdxtChan *)adxt;
    if (c != NULL) {
        uint32_t slot = adxt_slot_of(c);
        if (g_adx_hook != NULL && slot < 6u) {
            (void)g_adx_hook(SC_ADX_OP_PAN, slot, 0u, pan, 0);
        }
    }
}
void ADXT_StartAfs(void *adxt, int32_t patid, int32_t fid) {
    ScAdxtChan *c = (ScAdxtChan *)adxt;
    if (c != NULL) {
        uint32_t global_fid = (uint32_t)((patid == 2) ? (fid + 0xD48)
                                        : ((patid == 1) ? (fid + 1) : fid));
        uint32_t slot = adxt_slot_of(c);
        if (g_adx_hook != NULL && slot < 6u &&
            g_adx_hook(SC_ADX_OP_PLAY, slot, global_fid, c->vol, 0) != 0) {
            c->stat = 3;
            c->ticks = -1; /* Real ADX stream tracks completion via SC_ADX_OP_IS_PLAYING */
            return;
        }
        c->stat = 3;
        c->last_frame = g_adx_frame_seq;
        /* When a voice ADX is absent on SDMC, hold ~3 s per line (always skippable with A)
         * instead of racing through scripted story/guide dialogues in 0.15 s. */
        c->ticks = (slot == 4u || slot == 5u) ? 180 : 30;
    }
}
void ADXT_StartFname(void *adxt, char *fname) {
    (void)fname;
    ScAdxtChan *c = (ScAdxtChan *)adxt;
    if (c != NULL) {
        c->stat = 3;
        c->last_frame = g_adx_frame_seq;
        c->ticks = 30;
    }
}
void ADXT_Init(void) {
    memset(g_adxt_chans, 0, sizeof(g_adxt_chans));
    g_adxt_next = 0u;
}
void *ADXT_Create(int32_t maxnch, void *work, int32_t worksize) {
    (void)maxnch; (void)work; (void)worksize;
    ScAdxtChan *c = &g_adxt_chans[g_adxt_next & 7u];
    g_adxt_next++;
    memset(c, 0, sizeof(*c));
    return c;
}
void ADXT_SetReloadSct(void *adxt, int32_t nsct) { (void)adxt; (void)nsct; }
void ADXT_SetSvrFreq(void *adxt, int32_t freq) { (void)adxt; (void)freq; }
void ADXT_SetOutputMono(int32_t flag) {
    if (g_adx_hook != NULL) {
        (void)g_adx_hook(SC_ADX_OP_MONO, 0u, 0u, flag, 0);
    }
}
void ADXERR_EntryErrFunc(void *func, void *obj) { (void)func; (void)obj; }
void ADXPS2_ExecVint(void) {}
void ADXPS2_LoadFcacheDvd(void) {}
void ADXPS2_SetupDvdFs(void) {}
void ADXPS2_SetupThrd(void) {}

/* ---- Sony EE/IOP/SIF/GS/Pad/Vibration stubs ---- */

uint8_t D_3BE71C[4] = { 0u, 0u, 0u, 0u };

void FlushCache(int32_t mode) { (void)mode; }
void View_ApplyScissor(void *view) { (void)view; }

void *sceSifAllocIopHeap(int32_t size) {
    if (size <= 0) {
        return NULL;
    }
    void *ptr = calloc(1u, (size_t)size);
    if (ptr != NULL) {
        for (size_t i = 0; i < (sizeof(g_iop_allocs) / sizeof(g_iop_allocs[0])); ++i) {
            if (g_iop_allocs[i] == NULL) {
                g_iop_allocs[i] = ptr;
                break;
            }
        }
    }
    return ptr;
}
int32_t sceSifFreeIopHeap(void *addr) {
    if (addr != NULL) {
        for (size_t i = 0; i < (sizeof(g_iop_allocs) / sizeof(g_iop_allocs[0])); ++i) {
            if (g_iop_allocs[i] == addr) {
                g_iop_allocs[i] = NULL;
                break;
            }
        }
    }
    free(addr);
    return 0;
}
int32_t sceSifCallRpc(void *cd, uint32_t fno, uint32_t mode, void *send, int32_t ssize,
                      void *recv, int32_t rsize, void *end_func, void *end_param) {
    (void)cd; (void)fno; (void)mode; (void)send; (void)ssize;
    (void)recv; (void)rsize; (void)end_func; (void)end_param;
    return 0;
}
uint32_t sceSifSetDma(void *data, int32_t count) { (void)data; (void)count; return 1u; }
int32_t sceSifDmaStat(uint32_t id) { (void)id; return -1; }
int32_t sceSifInitIopHeap(void) { return 0; }
void sceSifInitRpc(uint32_t mode) { (void)mode; }
int32_t sceSifBindRpc(void *client, int32_t id, int32_t mode) {
    (void)id; (void)mode;
    if (client != NULL) {
        uint32_t p = (uint32_t)(uintptr_t)client;
        memcpy((uint8_t *)client + 0x24, &p, sizeof(p));
    }
    return 0;
}
int32_t sceSifQueryTotalFreeMemSize(void) { return 0x100000; }
int32_t sceSifQueryMaxFreeMemSize(void) { return 0x100000; }
int32_t sceSdRemoteInit(void) { return 0; }
int32_t sceDbcInit(void) { return 0; }
int32_t sceCdGetDiskTypeSafe(void) { return 0; }
int32_t sceCdSearchFile(void *file, char *name) { (void)file; (void)name; return 0; }
int32_t sceCdStatus(void) { return 0; }
int32_t func_00296B48(void) { return 0; }
int32_t func_002B4AF0(void) { return 0; }

int32_t sceGsSetDefStoreImage(void *si, int32_t sbp, int32_t sbw, int32_t spsm,
                              int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)si; (void)sbp; (void)sbw; (void)spsm; (void)x; (void)y; (void)w; (void)h;
    return 0;
}
int32_t sceGsExecStoreImage(void *si, void *dst) { (void)si; (void)dst; return 0; }
int32_t sceGsSwapDBuff(void *db, int32_t id) { (void)db; (void)id; return 0; }
int32_t sceGsSyncPath(int32_t mode, uint16_t timeout) { (void)mode; (void)timeout; return 0; }
void sceGsResetGraph(void) {}
void sceGsResetPath(void) {}
void sceGsSetDefDBuff(void) {}
void sceGsPutDrawEnv(void) {}
int32_t sceGsSyncV(int32_t mode) {
    (void)mode;
    g_vblanks++;
    g_adx_frame_seq++;
    if (g_vsync_handler != NULL) {
        g_vsync_handler(0);
    }
    return 0;
}
void *sceGsSyncVCallback(void *handler) {
    void *old = (void *)(uintptr_t)g_vsync_handler;
    g_vsync_handler = (int32_t (*)(int32_t))(uintptr_t)handler;
    return old;
}

static ScPadReadFn g_pad_hook = NULL;

void sc_bt3_set_pad_hook(ScPadReadFn fn) {
    g_pad_hook = fn;
}

int32_t scePad2Init(int32_t mode) { (void)mode; return 0; }
int32_t scePad2CreateSocket(void *param, void *work) {
    (void)work;
    int32_t port = (param != NULL) ? ((const int32_t *)param)[1] : 0;
    return (port == 1) ? 1 : 0;
}

int32_t scePad2GetButtonProfile(int32_t socket, void *profile) {
    if (g_pad_hook != NULL && (socket == 0 || socket == 1) && profile != NULL) {
        static const uint8_t kDualShock2Profile[4] = { 0xFFu, 0xFFu, 0x0Fu, 0x00u };
        memcpy(profile, kDualShock2Profile, 4u);
        return 4;
    }
    (void)profile;
    return 0;
}
int32_t scePad2GetState(int32_t socket) {
    if (g_pad_hook != NULL && (socket == 0 || socket == 1)) {
        return 1; /* PAD_STATE_STABLE */
    }
    return 0;
}
int32_t scePad2Read(int32_t socket, uint8_t *data) {
    if (g_pad_hook != NULL && data != NULL && g_pad_hook(socket, data)) {
        return 18;
    }
    return 0;
}
int32_t sceVibGetProfile(int32_t socket, uint8_t *profile) { (void)socket; (void)profile; return 0; }
int32_t sceVibSetActParam(int32_t socket, int32_t psize, uint8_t *profile, int32_t dsize, void *data) {
    (void)socket; (void)psize; (void)profile; (void)dsize; (void)data;
    return 0;
}

/* ---- Optional Tenkaichi3Decomp gameplay mods & UI hooks (vanilla defaults) ---- */

int32_t gPortTboSpar = 0;

int32_t Bt3Bombardment_GetPrevForDashEnter(void *chr, int32_t enabled) {
    (void)chr; (void)enabled;
    return 0;
}
int32_t Bt3Bombardment_GetAnimationForDashDecide(void *chr, int32_t enabled) {
    (void)chr; (void)enabled;
    return 0;
}
void Bt3Bombardment_RequestContactStop(void *chr, int32_t enabled) { (void)chr; (void)enabled; }

typedef struct ScGameplayRules {
    uint32_t revision;
    uint32_t flags;
} ScGameplayRules;

ScGameplayRules Bt3Gameplay_MakeRules(int zc2, int bomb, int mode) {
    (void)zc2; (void)bomb; (void)mode;
    ScGameplayRules r = { 2u, 0u };
    return r;
}
int Bt3Gameplay_BeginMatch(const ScGameplayRules *rules, int mode) { (void)rules; (void)mode; return 1; }
void Bt3Gameplay_EndMatch(void) {}
int Bt3Gameplay_ZCounter2Enabled(void) { return 0; }
int Bt3Gameplay_BombardmentEnabled(void) { return 0; }

void Bt3ZCounter2_BeforeHit(void *attacker) { (void)attacker; }
void Bt3ZCounter2_Capture(void *fighter) { (void)fighter; }
void *Bt3ZCounter2_ModelOverride(void *fighter) { (void)fighter; return NULL; }
void Bt3ZCounter2_Reset(void) {}

void MenuText_RegisterGlyphs(int tbp, int cbp, const void *glyphs, int count, int line_h) {
    (void)tbp; (void)cbp; (void)glyphs; (void)count; (void)line_h;
}
const uint16_t *UiText_TranslateString(const uint16_t *orig) { return orig; }
const uint16_t *UiText_TranslateLine(const uint32_t *tbl, int line, const uint16_t *orig) {
    (void)tbl; (void)line; return orig;
}
int Port_MenuCapMirror(const char *name, int top) { (void)name; (void)top; return 0; }
int Port_MenuClipMoving(const char *name, int x, int top) { (void)name; (void)x; (void)top; return 0; }
int Port_MenuClipPart(const char *name, int x, int top) { (void)name; (void)x; (void)top; return 0; }
int Port_MenuClipPlace(int x0, int x1) { (void)x0; (void)x1; return 0; }
float Port_MenuClipWiden(const char *name, int top) { (void)name; (void)top; return 1.0f; }
int Port_MenuFeather(const char *name, int top, int *width) { (void)name; (void)top; (void)width; return 0; }
int Port_MenuFree(int on) { (void)on; return 0; }
int Port_MenuPageFree(int on) { (void)on; return 0; }
int Port_MenuParkedClip(const char *name, int top) { (void)name; (void)top; return 0; }
int Port_MenuReelShift(void) { return 0; }
int Port_MenuMessageX(void) { return 0; }
int Port_MenuVsHalf(int on) { (void)on; return 0; }
void PortA11y_FontText(int32_t kind, int32_t arg, int32_t flags) { (void)kind; (void)arg; (void)flags; }
void PortQuit_Draw(void) {}
uint16_t *PortSpecMenu_Text(int32_t k) { (void)k; return NULL; }
void PortTbo_SparSign(void) {}
void PortTbo_SpecDraw(void) {}

int Port_AspectMilli(void) { return 1333; }
int Port_PageAspectMilli(void) { return 1333; }
static float g_port_wide_factor = 1.0f;
void *gScOtSoftLimit = NULL;
void sc_bt3_set_wide_factor(float factor) { g_port_wide_factor = (factor > 0.5f) ? factor : 1.0f; }
float Port_WideFactor(void) { return g_port_wide_factor; }
int Port_ClashLog(void) { return 0; }
int Port_ClashSquare(void) {
#ifdef __3DS__
    return 2; /* 3DS: Circle-position (A button) rapid-mash clash prompt to protect the Circle Pad. */
#else
    return 0;
#endif
}
int Port_FxOff(int bit) { (void)bit; return 0; }
unsigned int Port_GameBigAlloc(int size) { (void)size; return 0u; }
void Port_GsMarker(int32_t effect) { (void)effect; }
void Port_HudFeed(int32_t kind, int32_t side, int32_t a, int32_t b) { (void)kind; (void)side; (void)a; (void)b; }
int Port_HudLayout(void) { return 0; }
int Port_HudSwap(void) { return 0; }
int Port_MenuPart(int part) { (void)part; return 0; }
int Port_MenuPartNow(void) { return 0; }
int Port_ModsCamCollide(int32_t side) { (void)side; return 0; }
void Port_ModsCamera(int32_t side, int32_t obj_id, int32_t pos, int32_t rot) {
    (void)side; (void)obj_id; (void)pos; (void)rot;
}
int Port_ModsCamZoom(int32_t side) { (void)side; return 0; }
int Port_NetActive(void) { return 0; }
int Port_NetLobbyOwnerSide(void) { return 0; }
int Port_NetMe(void) { return 0; }
int Port_NetSession(void) { return 0; }
int Port_NetSideOptions(int *camera, int *shake) { (void)camera; (void)shake; return 0; }
int Port_NetView(void) { return -1; }
int32_t Port_RumbleTest(void) { return 0; }
int Port_Setting(const char *name, int def) { (void)name; return def; }
int Port_StageBufSize(void) { return 0x6CB800; } /* BTL_STAGE_BUF_SIZE */
int Port_TestBgm(void) { return -1; }
int Port_TestScreen(void) { return -1; }
int Port_TestStage(void) { return -1; }
void Port_WallMesh(const void *key, int second, int culled, const float *screen, const float *cam,
                   const float *vtx, int count, int tex) {
    (void)key; (void)second; (void)culled; (void)screen; (void)cam; (void)vtx; (void)count; (void)tex;
}

static ScSndPlayFn g_snd_hook = NULL;
static ScSndCtrlFn g_snd_ctrl_hook = NULL;
static ScHudQuadFn g_hud_quad_hook = NULL;

void sc_bt3_set_snd_hook(ScSndPlayFn fn) {
    g_snd_hook = fn;
}

void sc_bt3_set_snd_ctrl_hook(ScSndCtrlFn fn) {
    g_snd_ctrl_hook = fn;
}

static int32_t g_hud_mask_mode = 0;

void sc_bt3_set_hud_quad_hook(ScHudQuadFn fn) {
    g_hud_quad_hook = fn;
    g_hud_mask_mode = 0;
}

void Sc_HudSetMaskMode(int32_t mode) {
    g_hud_mask_mode = mode;
}

int32_t sc_bt3_get_hud_mask_mode(void) {
    return g_hud_mask_mode;
}

void Sc_SndPlayHook(int32_t mask, uint32_t id, uint32_t volume, uint32_t pan,
                    int32_t handle, int32_t loop) {
    if (g_snd_hook != NULL) {
        g_snd_hook(mask, id, volume, pan, handle, loop);
    }
}

void Sc_SndCtrlHook(int32_t op, int32_t arg0, int32_t arg1) {
    if (g_snd_ctrl_hook != NULL) {
        g_snd_ctrl_hook((ScSndCtrlOp)op, arg0, arg1);
    }
}

int32_t Sc_HudQuadHook(const void *res, int32_t tex_idx, int32_t tex_w, int32_t tex_h,
                       int32_t additive, const float v[4][4], const int32_t uv[4][2],
                       uint32_t col_l, uint32_t col_r) {
    if (g_hud_quad_hook != NULL) {
        g_hud_quad_hook(res, tex_idx, tex_w, tex_h, additive, v, uv, col_l, col_r);
        return 1;
    }
    return 0;
}

/* ---- Weak default stubs for 3DS menu/loading hooks (overridden by sc_menu_* / main_3ds) ---- */

__attribute__((weak)) void Sc_OnPartnerAttach(int32_t side, int32_t chara, int32_t costume, int32_t obj_id) {
    (void)side; (void)chara; (void)costume; (void)obj_id;
}

__attribute__((weak)) void Sc_OnTransformPrefetch(int32_t side, int32_t chara, int32_t costume) {
    (void)side; (void)chara; (void)costume;
}

__attribute__((weak)) void Sc_MenuTexUploadPixelsHook(const void *tex_entry, int32_t tbp) {
    (void)tex_entry; (void)tbp;
}
__attribute__((weak)) void Sc_MenuTexUploadClutHook(const void *tex_entry, int32_t cbp) {
    (void)tex_entry; (void)cbp;
}
__attribute__((weak)) void Sc_MenuScissorHook(int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    (void)x0; (void)y0; (void)x1; (void)y1;
}
__attribute__((weak)) int32_t Sc_MenuFlashQuadHook(const void *flash_tex, const void *flash_quad) {
    (void)flash_tex; (void)flash_quad;
    return 0;
}
__attribute__((weak)) int32_t Sc_MenuSpritePictureHook(const void *sprite_res, int32_t x, int32_t y, int32_t alpha) {
    (void)sprite_res; (void)x; (void)y; (void)alpha;
    return 0;
}
__attribute__((weak)) int32_t Sc_MenuSpriteListHook(const void *sprite_res, int32_t x, int32_t y, const void *load_list) {
    (void)sprite_res; (void)x; (void)y; (void)load_list;
    return 0;
}
__attribute__((weak)) int32_t Sc_MenuBtlSpriteHook(const void *pix_entry, const void *clut_entry,
                                                   int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                                                   int32_t u0, int32_t v0, int32_t u1, int32_t v1,
                                                   uint32_t rgba) {
    (void)pix_entry; (void)clut_entry;
    (void)x0; (void)y0; (void)x1; (void)y1;
    (void)u0; (void)v0; (void)u1; (void)v1;
    (void)rgba;
    return 0;
}
__attribute__((weak)) int32_t Sc_MenuFontSpriteHook(int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                                                    int32_t u0, int32_t v0, int32_t u1, int32_t v1,
                                                    uint32_t rgba, uint64_t tex0) {
    (void)x0; (void)y0; (void)x1; (void)y1;
    (void)u0; (void)v0; (void)u1; (void)v1;
    (void)rgba; (void)tex0;
    return 0;
}
__attribute__((weak)) int32_t Sc_MenuFontIconHook(int32_t icon_tex, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                                                  int32_t u0, int32_t v0, int32_t u1, int32_t v1,
                                                  uint32_t rgba) {
    (void)icon_tex; (void)x0; (void)y0; (void)x1; (void)y1;
    (void)u0; (void)v0; (void)u1; (void)v1; (void)rgba;
    return 0;
}
__attribute__((weak)) int32_t Sc_MenuColorFadeHook(int32_t r, int32_t g, int32_t b, int32_t a) {
    (void)r; (void)g; (void)b; (void)a;
    return 0;
}
__attribute__((weak)) void Sc_OnBattleSetupRule(int32_t screen_mode, int32_t mode, int32_t bgm,
                                                int32_t time_limit, int32_t announcer, int32_t stage) {
    (void)screen_mode; (void)mode; (void)bgm;
    (void)time_limit; (void)announcer; (void)stage;
}
__attribute__((weak)) void Sc_OnBattleSetupSide(int32_t side_no, int32_t control) {
    (void)side_no; (void)control;
}
__attribute__((weak)) void Sc_OnBattleSetupMember(int32_t side_no, int32_t idx, int32_t chara,
                                                  int32_t costume, int32_t cpu_level) {
    (void)side_no; (void)idx; (void)chara; (void)costume; (void)cpu_level;
}
__attribute__((weak)) void Sc_LoadingBegin(void) {}
__attribute__((weak)) void Sc_LoadingEnd(void) {}
__attribute__((weak)) void Sc_OnStoryScriptLoaded(int32_t stage, int32_t c0, int32_t cost0,
                                                  int32_t c1, int32_t cost1) {
    (void)stage; (void)c0; (void)cost0; (void)c1; (void)cost1;
}

/* ---- Unreferenced PS2 SDK / CRI middleware table-entry placeholders ---- */

#define SC_DEAD_FN(name) void name(void) {}
SC_DEAD_FN(dvCiGetFileSize) SC_DEAD_FN(dvCiOpen) SC_DEAD_FN(dvCiReqRd)
SC_DEAD_FN(htCiOpen) SC_DEAD_FN(htCiReqRd) SC_DEAD_FN(mfCiOpen) SC_DEAD_FN(mfCiReqRd)
SC_DEAD_FN(func_00100000)
SC_DEAD_FN(func_0027BCD0) SC_DEAD_FN(func_0027BD48) SC_DEAD_FN(func_0027BDD8) SC_DEAD_FN(func_0027C0F0)
SC_DEAD_FN(func_0027C148) SC_DEAD_FN(func_0027C1E0) SC_DEAD_FN(func_0027C3C0) SC_DEAD_FN(func_0027C4A8)
SC_DEAD_FN(func_0027C4E0) SC_DEAD_FN(func_0027C4E8) SC_DEAD_FN(func_0027C680)
SC_DEAD_FN(func_0027F7A0) SC_DEAD_FN(func_0027F7F8) SC_DEAD_FN(func_0027F810) SC_DEAD_FN(func_0027F9B8)
SC_DEAD_FN(func_0027FA00) SC_DEAD_FN(func_0027FAC0) SC_DEAD_FN(func_0027FC80) SC_DEAD_FN(func_0027FCD0)
SC_DEAD_FN(func_0027FD08) SC_DEAD_FN(func_0027FD40) SC_DEAD_FN(func_0027FDC0) SC_DEAD_FN(func_0027FE80)
SC_DEAD_FN(func_002826A0) SC_DEAD_FN(func_00282758) SC_DEAD_FN(func_002827E8) SC_DEAD_FN(func_00282898)
SC_DEAD_FN(func_00282930) SC_DEAD_FN(func_00282978) SC_DEAD_FN(func_00282AB8) SC_DEAD_FN(func_00282BA8)
SC_DEAD_FN(func_00282CF8) SC_DEAD_FN(func_00283278) SC_DEAD_FN(func_00283330) SC_DEAD_FN(func_00283338)
SC_DEAD_FN(func_00283348) SC_DEAD_FN(func_002833F8) SC_DEAD_FN(func_00283448) SC_DEAD_FN(func_00283648)
SC_DEAD_FN(func_00283818) SC_DEAD_FN(func_00283A48) SC_DEAD_FN(func_00283E98) SC_DEAD_FN(func_00283F50)
SC_DEAD_FN(func_00283FE0) SC_DEAD_FN(func_00284090) SC_DEAD_FN(func_00284198) SC_DEAD_FN(func_00284298)
SC_DEAD_FN(func_00284448) SC_DEAD_FN(func_002845C0) SC_DEAD_FN(func_00284730)
SC_DEAD_FN(func_0028B7C0) SC_DEAD_FN(func_0028B838) SC_DEAD_FN(func_0028B850) SC_DEAD_FN(func_0028B8F0)
SC_DEAD_FN(func_0028BD28) SC_DEAD_FN(func_0028BDC8) SC_DEAD_FN(func_0028BE60) SC_DEAD_FN(func_0028C028)
SC_DEAD_FN(func_0028C120) SC_DEAD_FN(func_0028C158) SC_DEAD_FN(func_0028C160) SC_DEAD_FN(func_0028C288)
int32_t func_002967C0(int32_t block, int32_t cmd, ...) {
    (void)block;
    return (cmd == 0x80F0) ? 1 : 0; /* rSdVoiceTransStatus -> 1 (done) */
}
SC_DEAD_FN(func_0029F2F8) SC_DEAD_FN(func_0029F370) SC_DEAD_FN(func_0029F408) SC_DEAD_FN(func_0029F4C0)
SC_DEAD_FN(func_0029F590) SC_DEAD_FN(func_0029F640) SC_DEAD_FN(func_0029F6F8) SC_DEAD_FN(func_0029F7F0)
SC_DEAD_FN(func_0029F8F0) SC_DEAD_FN(func_0029F990) SC_DEAD_FN(func_0029FA40) SC_DEAD_FN(func_0029FB20)
SC_DEAD_FN(func_0029FC08) SC_DEAD_FN(func_0029FCE0) SC_DEAD_FN(func_0029FDB0) SC_DEAD_FN(func_0029FED0)
SC_DEAD_FN(func_002A09D8) SC_DEAD_FN(func_002A0B18) SC_DEAD_FN(func_002A0C00) SC_DEAD_FN(func_002A0C10)
SC_DEAD_FN(func_002A0C20) SC_DEAD_FN(func_002A0E08) SC_DEAD_FN(func_002A0E18) SC_DEAD_FN(func_002A11E8)
SC_DEAD_FN(func_002A1278) SC_DEAD_FN(func_002A1310)
SC_DEAD_FN(func_002BA2D0) SC_DEAD_FN(func_002BA308) SC_DEAD_FN(func_002BA518) SC_DEAD_FN(func_002BA688)
SC_DEAD_FN(func_002BA938) SC_DEAD_FN(func_002BC748)
