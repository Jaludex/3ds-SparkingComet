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
- [ ] Compile `third_party/bt3/` with `devkitARM` and bridge high-level battle draw seams (`obj_render`, `stg_model_draw`, `hud`, `effects`) to PICA200/`citro3d`
- [ ] Implement hybrid Old 3DS controls (Circle Pad, D-Pad, ABXY, L/R + bottom touchscreen shortcuts for Transform, Supers, Guard/Ascend-Descend)
- [ ] Build native 3DS HUD (HP bars, Ki, Blast Stock, Combo, Timer) and budgeted Old 3DS VFX (Ki blasts, beams, simple auras)
- [ ] Cook SFX/BGM/voices to `ndsp` `PCM16` (`22050 Hz`, `64 KiB` stdio buffering, `DSP_FlushDataCache`)
- [ ] Add lightweight native 3DS fighter/stage/difficulty selector and rematch flow (bypassing `DBZP.BIN`)
- [ ] **Kill gate (physical Old 3DS):** Complete 1v1 human vs CPU match from Intro to KO + Rematch at **≥ 30 FPS**, 10 min continuous audio without `ndsp` hangs, total FCRAM `< 52 MiB` / `64 MiB`

### Phase 3 — Interactive Playtest Findings & Initial Fix Proposals
- [ ] **Intro skip with `B` does not work** *(reported in Azahar 1v1 playtest)*
  - **Root cause:** `BtlPause_CheckStart()` (`third_party/bt3/src/battle/hud_e_d.c`) checks `PADG_START` (`PAD_START`), not `PADG_CROSS` (`B`), while `src/main_3ds.c` currently intercepts `KEY_START` to exit the app without forwarding `PAD_START` to BT3.
  - **Suggested initial fix:** Move app exit to a safe combo (e.g. `START + SELECT`) and forward `KEY_START` (plus `KEY_B` while `gBtlSeq->state < 2`) as `PAD_START` in `live_pad_hook()` until `src/sc_input.*` lands.
- [ ] **`L`/`R` controls do not charge Ki, fly, or trigger Supers** *(temporary pad mapping bug)*
  - **Root cause:** `live_pad_hook()` mapped `L` → `PAD_L1` (Z-Search / Blast 1) and `R` → `PAD_R2` (descend, no-op on the ground), leaving **`PAD_L2` (charge Ki / Blast 2 & Ultimate modifier)** and **`PAD_R1` (ascend / fly up)** unmapped.
  - **Suggested initial fix:** Remap temporary controls in `live_pad_hook()` to `L` → `PAD_L2` (charge Ki / Super modifier), `R` → `PAD_R1` (ascend), `D-Pad Down` → `PAD_R2` (descend), and `D-Pad Up` → `PAD_L1` (Blast 1 / lock-on) so flight, Ki charge, and Supers can be tested immediately before `src/sc_input.*` replaces it.
- [ ] **Ki blast visuals are invisible or too small; multiple combat VFX still missing**
  - **Root cause:** `src/sc_vfx.c` only reads `gEftHitList` + `gEftAuraPool` with small quads (`3.2` world units) and a faint radial falloff texture, and does not yet bridge impact flashes, explosions, ground dust, ribbons/trails, lightning, or visual projectile pools (`EftSpr`, `EftGndDust`, `EftRibbonMgr`, `EftZapMgr`, `EftOrbTail`).
  - **Suggested initial fix:** Audit live `gEftHitList` / projectile positions during Ki blasts, enlarge blast/beam scale and brighten the procedural core texture, and incrementally bridge budgeted pools (impacts, trails, explosions) into the single batched `citro3d` additive pass.
- [ ] **Post-match flow automatically starts another fight (no summary/rematch prompt)**
  - **Suggested initial fix:** On `Battle_Main()` return / `BTL_SEQ_EXIT`, pause on a lightweight bottom-screen match result view (winner, final HP, `A` Rematch / `START` Exit) until `src/sc_menu.*` is integrated.
- [ ] **Performance sits at ~20 FPS average in Azahar (goal: ≥ 30 FPS)** *(note: `HeapPk` stays safely under budget at `19.09 MiB < 20 MiB`)*
  - **Observed bottleneck:** `sim ~32.6 ms` + `cpu ~2.4 ms` (`~35 ms` total) misses the `33.3 ms` 2-VBlank window by `~1.7 ms`, causing `C3D_FRAME_SYNCDRAW` to drop to 3 VBlanks (`20 FPS`).
  - **Suggested initial fix (CPU sim):** Profile per-subsystem times inside `Battle_Loop()` (`BtlChars_*`, `BtlScene_Update`, `EftDet_Update`, `BtlObj_UpdateAll`) to trim `≥ 3–5 ms` of non-gameplay/PS2-only work without breaking determinism.
  - **Possible optimization candidate (Stages / Props):** Evaluate shrinking stage bounds/geometry and reducing props/destructibles. **Before modifying the cooker for all stages**, run an A/B benchmark on the cleanest stage in the game (**Hyperbolic Time Chamber / Room of Spirit and Time**) vs Stage 00 (`Plains`) to empirically measure whether stage/prop reduction yields real `sim ms` and `cpu/gpu ms` gains.

## Phase 4 — Content Scaling, Stress Testing & `v0.1.0` Release
- [ ] Scale cooker to a curated fighter roster (including in-battle transformations) and multiple stages
- [ ] Stress-test 10 consecutive matches + transformations on physical Old 3DS (`< 64 KiB` memory drift between match #1 and #10)
- [ ] Polish `.3dsx` / `.cia` packaging, bilingual user documentation, and GitHub Pages site for `v0.1.0`

## Phase 5 — Local Wireless Multiplayer (`nwm:UDS` 30 Hz Lockstep)
- [ ] Implement ad-hoc `nwm:UDS` host/client lobby and seed/setup handshake
- [ ] Implement deterministic 30 Hz input lockstep (`12 B/frame` into native 8-entry input ring `chr+0x8C0`, configurable 2–4 frame delay) with per-frame state checksum desync detection
- [ ] Close known netplay desync sources (fixed transform/voice timing, disable local `PadWatch`)
- [ ] **Kill gate:** 0 desyncs over 5,400 frames in Linux loopback latency test + full 1v1 match across **2 physical 3DS consoles**
