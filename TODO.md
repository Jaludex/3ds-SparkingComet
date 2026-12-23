# Roadmap & TODO — 3ds-SparkingComet

Milestones follow a strict **kill-gate** discipline: each phase must pass its objective verification criteria (including real Old 3DS hardware checks once rendering begins) before starting the next.

## Phase 0 — Project Scaffold, Contracts & ISO Verification
- [x] Initialize C11 single-`Makefile` build (`.3dsx`, `.cia`, host ASan/UBSan tests) with 0 warnings
- [x] Define ARMv6K-safe versioned `ScHeader` contract (`include/sc_formats.h`) + Python↔C round-trip tests
- [x] Implement USA `SLUS-21678` ISO verifier in `tools/cooker.py`
- [x] Configure GitHub Actions (`ci.yml` + `release.yml`), bilingual docs, `site/`, and `AGPL-3.0-only` licensing
- [ ] **Kill gate:** Boot `3ds-SparkingComet.3dsx` / `.cia` on Azahar and physical Old 3DS showing clean top+bottom screens and `PASS` self-check

## Phase 1 — Native PICA200 Vertical Slice (Cooker + Renderer on Real Old 3DS)
- [x] Implement ISO-9660 + `PZS3US{0,1,2}.AFS` reader + `Bpe_Decode` + `--extracted-dir` cache in `tools/cooker.py`
- [x] Reverse-engineer and parse VIF/VU1 chains (`prog0` fighters + `prog4` stages) into `u16` triangle lists + `.obj`/`.png` PC visual verification exports
- [x] Define `SCMD`, `SCST`, and `SCTX` (`ETC1`/`ETC1A4` via `tex3ds`, max 256×256) cooked formats with ASan/UBSan round-trip tests
- [x] Implement `fighter_skin2.v.pica` (2-bone linear blend skinning + 1-pass toon ramp UV + TEV tint, no Z-buffer read) and `stage.v.pica`
- [ ] **Kill gate (physical Old 3DS):** Render **1 dry stage + 2 animated fighters** at **≥ 30 FPS**, VRAM `< 5.5 MiB`, trimmed stage simulation data `< 600 KiB`, 0 GPU hangs

## Phase 2 — Deterministic Headless Combat Core (Linux `-m32`)
- [x] Selectively import `src/battle/` + `src/sys/` core from `BT3-Decompiled` / `Tenkaichi3Decomp` into `third_party/bt3/` (zero `DBZP.BIN` / menu / movie / memcard code)
- [x] Add `include/compat/port_compat.h` (`<stdint.h>` fixing `s64`/`u64` on ILP32) + portable `u128` + ILP32 (`-m32`) Linux headless target (`-fno-strict-aliasing -fsigned-char -fno-delete-null-pointer-checks -fwrapv`)
- [x] Port/adapt VU0 math routines (~115 inline asm blocks) + extract `SLUS_216.78` `.data`/`.rodata` offline into `slus_data.scdb` + value-free skeleton tables
- [x] Isolate simulation RNG from visual RNG, move `EftTechEvtTask_Draw` timer advancement into `Update`, and fix the 13 `ClipPoly_ClipPlane` stack overflows
- [ ] **Kill gate:** Run ≥ 1,800 frames (60 s) of real CPU vs CPU combat in headless Linux `-m32` with **0 ASan/UBSan errors**, **bit-identical SHA-256 state determinism** across runs, and game heap `< 20 MiB` *(verified on ARMv6K Azahar across 2 cold boots: 1,800 frames, `fight_frames=1715`, `pos_delta_sum=12280.334`, `HP1 40000->17190`, `heap_peak=19.09 MiB < 20 MiB`, bit-identical `SHA-256=71fd66b3...`; CI `-m32` ASan/UBSan synthetic tests pass; local `-m32` ASan/UBSan real-ISO run awaiting `glibc-devel.i686`/`libasan`/`libubsan`)*

## Phase 3 — Playable 1v1 vs CPU on Old 3DS
- [x] Compile `third_party/bt3/` with `devkitARM` and bridge high-level battle draw seams (`obj_render`, `stg_model_draw`, `hud`, `effects`) to PICA200/`citro3d`
- [x] Implement & wire hybrid Old 3DS controls (`src/sc_input.c` + bottom BGR8 touch shortcut grid in `src/main_3ds.c`)
- [x] Build & wire native 3DS HUD (`src/sc_hud.c` + `src/hud_2d.v.pica`) and budgeted Old 3DS VFX (`src/sc_vfx.c`: enlarged Ki blasts, beams, impact flashes, explosions, and auras)
- [x] Cook & wire `ndsp` `PCM16` audio (`tools/cook_audio.py` + `src/sc_audio.c` hooked to `Snd_QueuePlay()`; full-length BGM double-buffer streaming deferred to Phase 4)
- [x] Add & wire lightweight native 3DS fighter/stage/difficulty selector and post-match rematch flow (`src/sc_menu.c`, bypassing `DBZP.BIN`)
- [ ] **Kill gate (physical Old 3DS):** Complete 1v1 human vs CPU match from Intro to KO + Rematch at **≥ 30 FPS**, 10 min continuous audio without `ndsp` hangs, total FCRAM `< 52 MiB` / `64 MiB`

### Phase 3 — Interactive Playtest Findings & Initial Fix Proposals
- [x] **Intro skip with `B` does not work** *(fixed in `cbfa49a` and preserved in `sc_input` wiring)*
- [x] **`L`/`R` controls do not charge Ki, fly, or trigger Supers** *(fixed via `src/sc_input.c` + bottom touch grid)*
- [x] **Ki blast visuals are invisible or too small; multiple combat VFX still missing** *(polished `src/sc_vfx.c` core glow texture, 2× Ki blast scale + motion tails, beam flares, melee impact flashes, explosions, and aura scale; additional environmental dust/ribbons can be expanded post-`v0.1.0`)*
- [x] **Post-match flow automatically starts another fight (no summary/rematch prompt)** *(fixed by wiring `sc_menu_enter_post_match()` on `Battle_Main()` return)*
- [x] **Performance sits at ~20 FPS average in Azahar (goal: ≥ 30 FPS)** *(resolved: `sim` dropped from `32.4 ms` → `8.0 ms` via `SC_VU0_FAST_IEEE` + local bone stack, achieving **locked 30.0 FPS** with `> 21 ms` headroom — no stage shrinking needed!)*

## Phase 4 — Content Scaling, Stress Testing & `v0.1.0` Release
- [ ] Scale cooker to a curated fighter roster (including in-battle transformations) and multiple stages
- [ ] Stress-test 10 consecutive matches + transformations on physical Old 3DS (`< 64 KiB` memory drift between match #1 and #10)
- [ ] Polish `.3dsx` / `.cia` packaging, bilingual user documentation, and GitHub Pages site for `v0.1.0`

## Phase 5 — Local Wireless Multiplayer (`nwm:UDS` 30 Hz Lockstep)
- [x] Implement ad-hoc `nwm:UDS` host/client lobby and seed/setup handshake (`src/sc_uds.c`, PR `#5` merged; pending integration with `Battle_Loop()`)
- [x] Implement deterministic 30 Hz input lockstep transport & 5,400-frame UDP loopback harness (`tests/test_uds_loopback.c`, 0 desyncs at 12% loss + jitter; pending wiring into native input ring `chr+0x8C0`)
- [ ] Close known netplay desync sources (fixed transform/voice timing, disable local `PadWatch`)
- [ ] **Kill gate:** 0 desyncs over 5,400 frames in Linux loopback latency test + full 1v1 match across **2 physical 3DS consoles**
