#define _POSIX_C_SOURCE 200809L
#include "sc_input.h"
#include "sc_menu_bridge.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Minimal host stubs for globals referenced by src/sc_menu_bridge.c */
static uint8_t s_prog[0x1000];
static uint8_t s_save[0x4000];
uint8_t *gProgress = s_prog;
uint8_t *gSaveData = s_save;

void *gTitle = NULL;
void *gDuelMenu = NULL;
void *gTrain = NULL;
void *gOption = NULL;
void *gCharRef = NULL;
void *gEvoZ = NULL;
void *gScActiveEvoTop = NULL;
void *gShop = NULL;
void *gDcSave = NULL;
void *gScActiveDcMenu = NULL;
void *gScActiveDcList = NULL;
void *gPassWin = NULL;
void *gReplayMenu = NULL;
void *gShenScene = NULL;
void *gMenuArc0 = NULL, *gMenuArc1 = NULL, *gMenuArc2 = NULL, *gMenuArc3 = NULL;
void *gMenuArc4 = NULL, *gMenuArc5 = NULL, *gMenuArc6 = NULL, *gMenuArc7 = NULL;
void *gMenuArc8 = NULL, *gMenuArc9 = NULL, *gMenuArc10 = NULL, *gMenuArc11 = NULL;
void *gMenuArc12 = NULL;

void Title_Term(void) {}
void DuelMenu_Term(void) {}
void Train_Term(void) {}
void Option_Term(void) {}
void CharRef_Term(void) {}
void EvoZ_Term(void) {}
void EvoTop_Term(void *m) { (void)m; gScActiveEvoTop = NULL; }
void Shop_Term(void) {}
void DcSave_Term(void) {}
void DcMenu_Term(void *m) { (void)m; gScActiveDcMenu = NULL; }
void DcList_Term(void *l) { (void)l; gScActiveDcList = NULL; }
void PassWin_Term(void) {}
void ReplayMenu_Term(void) {}
void ShenScene_Term(void) {}
void Adx_StopAll(void) {}
void Pad_SetRepeat(int32_t delay, int32_t interval) { (void)delay; (void)interval; }
void Snd_UnloadBank(uint32_t mask) { (void)mask; }
void Heap_Free(void *ptr) { (void)ptr; }

static int s_unlock_all_calls = 0;
void Save_UnlockAll(void *opt) {
    uint8_t *sv = (uint8_t *)opt;
    uint64_t all_c[3] = { 0xFFFFFFFFFFFFFFFFull, 0xFFFFFFFFFFFFFFFFull, 0x00000001FFFFFFFFull };
    uint64_t all_s = 0x00000007FFFFFFFFull;
    uint32_t all_b = 0x000FFFFFu;
    memcpy(sv + 0x0C10u, all_c, sizeof(all_c));
    memcpy(sv + 0x0C28u, &all_s, sizeof(all_s));
    memcpy(sv + 0x0C30u, &all_b, sizeof(all_b));
    s_unlock_all_calls++;
}

static void touch_file(const char *path) {
    FILE *fp = fopen(path, "wb");
    assert(fp != NULL);
    fclose(fp);
}

static void test_modes_enabled(void) {
    const int32_t enabled[] = {
        1, 2, 3, 4, 6, 7, 8, 9, 10,
        13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30,
        33, 34, 35, 38, 39, 40, 41, 44, 45,
        48, 49, 50, 53, 54, 55, 56, 60, 62, 70, 71
    };
    for (size_t i = 0u; i < sizeof(enabled) / sizeof(enabled[0]); ++i) {
        assert(Sc_MenuModeEnabled(enabled[i]) == 1);
    }
    assert(Sc_MenuModeEnabled(99) == 0);
}

static void test_konami_code_sequence(void) {
    sc_menu_bridge_konami_reset();
    assert(sc_menu_bridge_konami_progress() == 0u);
    assert(sc_menu_bridge_konami_step(SC_3DS_KEY_DUP) == 0);
    assert(sc_menu_bridge_konami_progress() == 1u);
    assert(sc_menu_bridge_konami_step(SC_3DS_KEY_DUP) == 0);
    assert(sc_menu_bridge_konami_progress() == 2u);
    /* Extra UP keeps prefix valid (UP, UP) */
    assert(sc_menu_bridge_konami_step(SC_3DS_KEY_DUP) == 0);
    assert(sc_menu_bridge_konami_progress() == 2u);
    assert(sc_menu_bridge_konami_step(SC_3DS_KEY_DDOWN) == 0);
    assert(sc_menu_bridge_konami_step(SC_3DS_KEY_DDOWN) == 0);
    assert(sc_menu_bridge_konami_step(SC_3DS_KEY_DLEFT) == 0);
    assert(sc_menu_bridge_konami_step(SC_3DS_KEY_DRIGHT) == 0);
    assert(sc_menu_bridge_konami_step(SC_3DS_KEY_DLEFT) == 0);
    assert(sc_menu_bridge_konami_step(SC_3DS_KEY_DRIGHT) == 0);
    /* At progress 8, B must be suppressed from reaching MainMenu cancel */
    assert(sc_menu_bridge_konami_progress() == 8u);
    assert(sc_menu_bridge_konami_step(SC_3DS_KEY_B) == 0);
    /* At progress 9, A must be suppressed from reaching MainMenu confirm */
    assert(sc_menu_bridge_konami_progress() == 9u);
    assert(sc_menu_bridge_konami_step(SC_3DS_KEY_A) == 1);
    assert(sc_menu_bridge_konami_progress() == 0u);
    /* Resets after triggering */
    assert(sc_menu_bridge_konami_step(SC_3DS_KEY_A) == 0);
    assert(sc_menu_bridge_konami_progress() == 0u);
    /* Wrong key aborts */
    assert(sc_menu_bridge_konami_step(SC_3DS_KEY_DUP) == 0);
    assert(sc_menu_bridge_konami_step(SC_3DS_KEY_X) == 0);
    assert(sc_menu_bridge_konami_progress() == 0u);
    assert(sc_menu_bridge_konami_step(SC_3DS_KEY_DUP) == 0);
    assert(sc_menu_bridge_konami_progress() == 1u);
}

static void test_unlock_masking_and_unlock_all(void) {
    char tmp[] = "/tmp/sc_mb_XXXXXX";
    char *dir = mkdtemp(tmp);
    assert(dir != NULL);

    char p[256];
    snprintf(p, sizeof(p), "%s/fighter_000.scmdl", dir); touch_file(p);
    snprintf(p, sizeof(p), "%s/fighter_001.scmdl", dir); touch_file(p);
    snprintf(p, sizeof(p), "%s/fighter_007.scmdl", dir); touch_file(p); /* locked in SaveData initially */
    snprintf(p, sizeof(p), "%s/stage_00.scstg", dir);    touch_file(p);
    snprintf(p, sizeof(p), "%s/stage_04.scstg", dir);    touch_file(p);

    memset(s_prog, 0, sizeof(s_prog));
    memset(s_save, 0, sizeof(s_save));
    /* Simulate Save_SetDefaults: fighter 0, 1, and 2 unlocked; fighter 7 locked. Stage 0 and 1 unlocked. */
    uint64_t init_c[3] = { (1ull << 0) | (1ull << 1) | (1ull << 2), 0ull, 0ull };
    uint64_t init_s = (1ull << 0) | (1ull << 1);
    uint32_t init_b = 0x000000FFu;
    memcpy(s_save + 0x0C10u, init_c, sizeof(init_c));
    memcpy(s_save + 0x0C28u, &init_s, sizeof(init_s));
    memcpy(s_save + 0x0C30u, &init_b, sizeof(init_b));

    uint32_t nf = 0u, ns = 0u;
    sc_menu_bridge_sync_unlocks(dir, &nf, &ns);
    assert(nf == 3u && ns == 2u);

    /* Fighter 2 was absent on SD -> masked off. Fighter 7 was locked in save -> MUST stay locked! */
    uint64_t got_c[3] = { 0ull, 0ull, 0ull };
    uint64_t got_s = 0ull;
    uint32_t got_b = 0u;
    memcpy(got_c, s_save + 0x0C10u, sizeof(got_c));
    memcpy(&got_s, s_save + 0x0C28u, sizeof(got_s));
    memcpy(&got_b, s_save + 0x0C30u, sizeof(got_b));
    assert(got_c[0] == ((1ull << 0) | (1ull << 1)));
    assert(got_s == (1ull << 0));
    assert(got_b == 0x000000FFu);

    /* Trigger Konami unlock all: calls Save_UnlockAll(), then masks to cooked SD assets (0,1,7 and stage 0,4). */
    s_unlock_all_calls = 0;
    assert(sc_menu_bridge_trigger_unlock_all(dir) == 1);
    assert(s_unlock_all_calls == 1);
    memcpy(got_c, s_save + 0x0C10u, sizeof(got_c));
    memcpy(&got_s, s_save + 0x0C28u, sizeof(got_s));
    assert(got_c[0] == ((1ull << 0) | (1ull << 1) | (1ull << 7)));
    assert(got_s == ((1ull << 0) | (1ull << 4)));

    /* Cleanup temp directory */
    snprintf(p, sizeof(p), "%s/save/save.bin", dir);          (void)remove(p);
    snprintf(p, sizeof(p), "%s/save", dir);                   (void)rmdir(p);
    snprintf(p, sizeof(p), "%s/fighter_000.scmdl", dir);      (void)remove(p);
    snprintf(p, sizeof(p), "%s/fighter_001.scmdl", dir);      (void)remove(p);
    snprintf(p, sizeof(p), "%s/fighter_007.scmdl", dir);      (void)remove(p);
    snprintf(p, sizeof(p), "%s/stage_00.scstg", dir);         (void)remove(p);
    snprintf(p, sizeof(p), "%s/stage_04.scstg", dir);         (void)remove(p);
    (void)rmdir(dir);
}

int main(void) {
    test_modes_enabled();
    test_konami_code_sequence();
    test_unlock_masking_and_unlock_all();
    printf("test_menu_bridge: PASS\n");
    return 0;
}
