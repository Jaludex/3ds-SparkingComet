# Roadmap & TODO — 3ds-SparkingComet

> **Current milestone:** **Preparing `v0.3.0` (`release/v0.3.0`, `2027-01-01`).** All BT3 game modes, full-roster streaming, 44 auxiliary `BTL_FILE_OBJECT` 3D props, terrain ground shadows, translucent accessories, and 2-console `nwm:UDS` 1v1 Duel are verified on physical 3DS hardware; only Tournament UDS 2-console testing and optional polish items remain.

Milestones follow a strict **kill-gate** discipline: each phase must pass its objective verification criteria (including real Old 3DS hardware checks once rendering begins) before starting the next.

## Phase 0 — Project Scaffold, Contracts & ISO Verification
- [x] Initialize C11 single-`Makefile` build (`.3dsx`, `.cia`, host ASan/UBSan tests) with 0 warnings
- [x] Define ARMv6K-safe versioned `ScHeader` contract (`include/sc_formats.h`) + Python↔C round-trip tests
- [x] Implement USA `SLUS-21678` ISO verifier in `tools/cooker.py`
- [x] Configure GitHub Actions (`ci.yml` + `release.yml`), bilingual docs, `site/`, and `AGPL-3.0-only` licensing
- [x] **Kill gate:** Boot `3ds-SparkingComet.3dsx` / `.cia` on Azahar and physical Old 3DS showing clean top+bottom screens and `PASS` self-check

## Phase 1 — Native PICA200 Vertical Slice (Cooker + Renderer on Real Old 3DS)
- [x] Implement ISO-9660 + `PZS3US{0,1,2}.AFS` reader + `Bpe_Decode` + `--extracted-dir` cache in `tools/cooker.py`
- [x] Reverse-engineer and parse VIF/VU1 chains (`prog0` fighters + `prog4` stages) into `u16` triangle lists + `.obj`/`.png` PC visual verification exports
- [x] Define `SCMD`, `SCST`, and `SCTX` (`ETC1`/`ETC1A4` via `tex3ds`, max 256×256) cooked formats with ASan/UBSan round-trip tests
- [x] Implement `fighter_skin2.v.pica` (2-bone linear blend skinning + 1-pass toon ramp UV + TEV tint, no Z-buffer read) and `stage.v.pica`
- [x] **Kill gate (physical Old 3DS):** Render **1 dry stage + 2 animated fighters** at **≥ 30 FPS**, VRAM `< 5.5 MiB`, trimmed stage simulation data `< 600 KiB`, 0 GPU hangs

## Phase 2 — Deterministic Headless Combat Core (Linux `-m32`)
- [x] Selectively import `src/battle/` + `src/sys/` core from `BT3-Decompiled` / `Tenkaichi3Decomp` into `third_party/bt3/` (zero `DBZP.BIN` / menu / movie / memcard code)
- [x] Add `include/compat/port_compat.h` (`<stdint.h>` fixing `s64`/`u64` on ILP32) + portable `u128` + ILP32 (`-m32`) Linux headless target (`-fno-strict-aliasing -fsigned-char -fno-delete-null-pointer-checks -fwrapv`)
- [x] Port/adapt VU0 math routines (~115 inline asm blocks) + extract `SLUS_216.78` `.data`/`.rodata` offline into `slus_data.scdb` + value-free skeleton tables
- [x] Isolate simulation RNG from visual RNG, move `EftTechEvtTask_Draw` timer advancement into `Update`, and fix the 13 `ClipPoly_ClipPlane` stack overflows
- [x] **Kill gate:** Run ≥ 1,800 frames (60 s) of real CPU vs CPU combat in headless Linux `-m32` with **0 ASan errors**, **bit-identical SHA-256 state determinism** across runs, and game heap `< 20 MiB` *(verified locally on Linux `-m32` ASan/UBSan across 2 runs: 1,800 frames, `fight=1715`, `pos_delta=12281.549`, `HP0 40000->34380`, `HP1 40000->17190`, `heap_peak=19.09 MiB < 20 MiB`, 0 ASan errors, bit-identical `SHA-256=6f3c4884...`; plus ARMv6K Azahar 2-boot match)*

## Phase 3 — Playable 1v1 vs CPU on Old 3DS (`v0.1.0` Milestone)
- [x] Compile `third_party/bt3/` with `devkitARM` and bridge high-level battle draw seams (`obj_render`, `stg_model_draw`, `hud`, `effects`) to PICA200/`citro3d`
- [x] Implement & wire hybrid Old 3DS controls (`src/sc_input.c` + labeled 8-button bottom touch pad in `src/main_3ds.c`)
- [x] Build & wire native BT3-style HUD (`src/sc_hud.c` + `src/hud_2d.v.pica`) and budgeted Old 3DS VFX (`src/sc_vfx.c`: Ki blasts, `muzzle → head` beams, impact bursts, auras)
- [x] Cook & wire 4-slot `ndsp` `PCM16` SFX & voice banks (`tools/cook_audio.py` + `src/sc_audio.c` routed via `Snd_QueuePlay()`)
- [x] Add & wire lightweight native 3DS fighter/stage/difficulty selector, post-match rematch flow (`src/sc_menu.c`), and O(1) GPU-safe transformation hot-swap
- [x] Unlock locked **30.0 FPS** (`~8.0 ms` sim via `SC_VU0_FAST_IEEE` + local bone stack)
- [x] **Kill gate (physical Old 3DS):** Verify 1v1 match from Intro to KO + Rematch at **≥ 30 FPS**, 10 min continuous audio without `ndsp` hangs, and total FCRAM `< 52 MiB` / `64 MiB` on real hardware *(verified in Azahar across multi-minute matches to KO + Rematch; verified on physical Old 3DS in PR `#29`)*

## Phase 4 — Bugfixes, Visual/UX Polish, Hardware Verification & `v0.2.0`
- [x] Scale 3D graphic cooker (`cook-roster`, PR `#6`) to curated 7 stages + 17 fighters (with transforms), unused-texture pruning, u16 chunk splitting, and adaptive Old 3DS VRAM budgets (`2.81 MiB / 5.50 MiB` worst-case)
- [x] Ship `v0.1.0` GitHub Release (`.3dsx`, `.cia`, `SHA256SUMS.txt`, bilingual `README.md`/`README.es.md`, `CHANGELOG.md`)
- [x] **Bugfix (P0):** Fix `ndsp` audio saturation/stacking bugs (observed during Ki charge) and properly pause/resume active SFX/looping voices when the game is paused
- [x] **Bugfix (P0):** Fix infinite battle time (`time_limit == 0`) being ignored and still counting down during matches
- [x] Extend `cook-roster` (or add `cook-all`) to also batch `sim/` (`cook-sim-slice`) and 4-slot `sfx_*.scaud` (`cook-audio`) for all curated stages & fighters in one command
- [x] Expand PICA200 combat VFX using original BT3 effect data/pools (`_refs`): fighter auras, Ki charge effects, beam/blast/ultimate variants, and hit sparks within Old 3DS budgets
- [x] Upgrade combat HUD to match authentic BT3 layout and styling (extracting/cooking original HUD textures from the USA ISO where Old 3DS VRAM budgets allow)
- [x] Polish authentic BT3 HUD details (fine-tune portrait alignment/aspect and frame color)
- [x] Redesign bottom touchscreen combat interface (layout, visual hierarchy, touch feedback)
- [x] Polish menus and UI presentation (title, fighter/stage select, pause, post-match) from demo style to full game feel, plus custom `meta/icon.png` + `meta/banner.png` + port splash logo + README logo and `site/` update for `v0.1.0+`
- [x] Complete the menus and adapt them to the 3DS dual-screen layout (boot from a title screen, then flow through DuelMenu / CharSel / stage select / pause / results using both screens)
- [x] Create and import original button/prompt assets (menus currently show the PS2 button icons)
- [x] Test importing the missing character voice banks (verify cook + in-game playback for every curated fighter and transformation)
- [x] Verify all 7 curated stages & 17 fighters in-game (including `stage_04` / `stage_08` VRAM-budgeted textures)
- [x] Stress-test 10 consecutive matches + transformations + `.cia` install (FBI) on **physical Old 3DS** (`< 64 KiB` memory drift between match #1 and #10, 10 min continuous `ndsp` audio, `< 52 MiB` FCRAM) *(verified on physical Old 3DS by user)*
- [x] Build a visual GUI for the offline cooker (`tools/cook_gui.py`: end-user ROM picker, ISO SHA-1 verifier, output/SDMC selector, Curated vs Full Roster toggle, and guided cooking flow)
- [x] *(Post-PR #12/#13/#14)* Update `.github/workflows/release.yml` to publish self-contained desktop Cooker bundles (`package_cooker.py` for Windows/Linux/macOS with 3D CGFX `.cia` builder) and update `README.md`, `README.es.md`, and `CHANGELOG.md` for `v0.2.0`
- [x] Replace procedural 32×32 glow and hand-coded Ki-charge aura in `src/sc_vfx.c` with authentic BT3 `EftAura` textures (`eft_n.c`/`eft_m.c`) and `EftCharge`/`EftEmit` character effect packs (`eft_r.c`)
- [x] Fix CharSel/menu cursor & navigation SFX mismatch (routed `mask 0x01` → `sfx_sys` `0x14B`, `mask 0x02` → `sfx_menu` `0x14C`, matching `BT3-Decompiled`)
- [x] Fix super attack boost prompt textures showing incorrect sprites during supers (`HudPrompt`: cooked `hud_res3.sctex` + `hud_icons.sctex` from `FontIcon_GetRes()`)
- [x] Render missing Ki VFX on cinematic / rush-combo supers, Ki charge spheres, and beams via authentic BT3 Ordering Table (`sc_vfx_draw_ot` + 5:3 widescreen + VFP projection + 32 KiB / 4.5 ms budget at 29.6–30.0 FPS)
- [x] Depth-test `sc_vfx_draw_ot()` OT effects against the 3D fighter Z-buffer so hit sparks behind a fighter do not render over them (plus subtle `EftWeather` opacity/size on 3DS)
- [x] Eliminate the in-battle transformation stutter (`sim=247 ms / 16 FPS` → `sim max=11.9 ms / 29.7–30.1 FPS` locked via `FSDIR_Read` size cache, lazy `ADXF_OpenAfs`, background `libctru` async I/O worker thread, and linear-FCRAM voice-load guard)
- [x] Upgrade fighter shader to authentic BT3 cel-shading (per-pixel 1D toon ramp via `GPU_TEXTURE1`, real `BtlObjLight_GetDir` stage lighting, and PICA200 anime ink outline)
- [x] Cook and wire fighter facial animations (`BtlObjFace` `face.shape` lip-sync mouth swaps + `face.eye` blinking in `tools/cook_3ds.py` and `draw_fighter_live`)
- [x] Implement short-range vanish / teleport disappearance effect on fighters (honoring native BT3 `BTL_OBJ_FLAG_VISIBLE` and `BTL_OBJ_FLAG_COLOR_C` fade alpha in `draw_fighter_live`)
- [x] **Bugfix:** Investigate and fix crash reported after leaving a menu screen open for a long time *(verified 180 s continuous idle in Azahar after `C3D_FrameSync` + 256-slot/5 MiB cache fixes with 0 crashes; physical hardware check pending)*
- [x] *(Low priority)* Skip unused PS2 `HudRes_UploadTex` / `Dma_BeginDirect` under `#ifdef __3DS__` in `third_party/bt3/src/battle/hud_c_c.c` when `Sc_HudQuadHook` handles the quad
- [x] Fix destructible stage props overlap (`stage_08` Hyperbolic Time Chamber, etc.), add `TeamSel_Run` 5v5 Team Battle, mid-battle stage/costume hotswap, and persistent `DuelMenu` rules (`save.bin`)
- [x] **Bugfix (VFX):** Ki attacks / projectiles not rendering for certain characters (observed with *Janemba* and *Hirudegarn*)
- [x] **Bugfix (VFX):** Certain stage/water OT effects still overlap and draw on top of everything (observed with *Mount Paozu* waterfalls/water)
- [x] **Bugfix (Fusion):** 2nd character is missing during fusion cutscene, and heavy stutter/lag occurs when loading the fused character (observed with *Vegito*)
- [x] **Perf:** Investigate and smooth out intermittent frame-time hitches/stutters despite 30 FPS average
- [x] **Bugfix (Stage Destruction):** When destroying certain stage props (e.g. rocks), their hitbox disables but the intact visual mesh remains visible *(verified pipeline across all 35 stages; added `SC_STG_FLAG_DESTRUCT_TAGS` header flag, `parse_stage_model` test, and refreshed stale `.scstg` assets)*

## Phase 5 — Local Wireless Multiplayer (`nwm:UDS` 30 Hz Lockstep)
- [x] Implement ad-hoc `nwm:UDS` host/client lobby and seed/setup handshake (`src/sc_uds.c`, PR `#5` merged; pending integration with `Battle_Loop()`)
- [x] Implement deterministic 30 Hz input lockstep transport & 5,400-frame UDP loopback harness (`tests/test_uds_loopback.c`, 0 desyncs at 12% loss + jitter; pending wiring into native input ring `chr+0x8C0`)
- [x] Wire `sc_uds` lobby UI into `sc_menu` and 30 Hz lockstep input exchange into `Battle_Loop()` (`chr+0x8C0`) *(DS/3DS-style nearby-room discovery/host/join lobby accessible from `DuelMenu`, full-screen P1/P2 camera per console without split-screen, and 30 Hz lockstep in `live_pad_hook`/`live_frame_hook`)*
- [x] Close known netplay desync sources (shared `rng_seed` handshake, disabled unilateral pause in UDS matches, per-frame deterministic `sc_net_hash_state` verification; 2-console physical 3DS test pending)
- [x] **Kill gate:** 0 desyncs over 5,400 frames in Linux loopback latency test + full 1v1 match across **2 physical 3DS consoles** *(1v1 Duel verified across 2 physical 3DS consoles with 0 desyncs; Tournament UDS bracket still pending 2-console test)*

## Phase 6 — Full BT3 Battle Content (All Fighters, Stages & BGM)
- [x] Scale the offline cooker and catalogs (`sc_menu` + `cook-all`) from the curated slice to the **full BT3 (`SLUS-21678`) battle roster** (all playable fighters and in-battle transformations) within Old 3DS VRAM/FCRAM budgets
- [x] Cook and validate **all BT3 battle stages** (including time-of-day variants and destructive/VRAM-budgeted textures)
- [x] Cook and stream **full BT3 battle BGM** (`PCM16` double-buffered `ndsp` streaming) with per-stage/selectable music tracks
- [x] **Kill gate:** Full-roster cooker completes cleanly from a legal USA ISO, any fighter/stage/BGM combination boots and plays at locked 30 FPS on Old 3DS within `< 5.5 MiB` VRAM and `< 52 MiB` FCRAM *(verified in Azahar across all 35 stages, 161 fighters + 188 costumes, 199 audio banks, 16,233 ADX voices, and 84 BGM tracks; worst-case VRAM `2.91 MiB / 5.50 MiB`, heaviest 8 matchups at `28.12–29.27 FPS`, `sim=3.77–8.35 ms`, `lin_free=3.77–4.47 MiB`; verified on physical Old 3DS with full roster in PR `#29`: 29.7 FPS avg over 5,010 frames, 0 crashes)*

## Phase 7 — Real-Hardware Performance, UDS UX & Pending Polish (Prioritized)
1. **Old 3DS Performance Optimization Pass** *(verified on physical Old 3DS in PR `#29`: 29.7 FPS avg in 5,010-frame test, 0 crashes, `v0.2.3` already full speed on physical New 3DS XL)*
   - [x] Capture `live_telemetry.txt` on physical Old 3DS (`telemetry.flag`) after `vu0_a`/`vu0_b` IEEE fast paths, `3×4` bone uniforms, `ibo_baked`, and outline removal *(RAM-buffered `live_telemetry.txt` flushed on battle exit in PR `#29`)*
   - [x] Optimize remaining lag spikes on Old 3DS (e.g., cold VFX texture decode spikes `dec_us` in `src/sc_menu_gfx.c` via fast T8/T4 Morton swizzle, `BtlChars_UpdateMain()` hotspots, and optional anime-outline toggle) *(PR `#29`: batched OT VFX, fast T8/T4 Morton swizzle, 2-stage async transform/voice prefetch, `0x0D1C..0x0D47` BtlObj cooker/SPU crash guard, and N3DS high-visuals/outline toggle)*
   - [x] **Visuals (Attack Props / BtlObj):** Cook and render all 44 auxiliary 3D battle models (`BTL_FILE_OBJECT` `0x0D1C..0x0D47` — e.g. Dragon Fist dragon, Majin Buu chocolate candy)
   - [ ] **Visuals (3D `EftObj`):** Hook and cook effect-embedded 3D models (`EftObj_Create` `type == 1`) if any attack still needs them
   - [x] **Visuals (Laser/Beam OT Zigzag):** Fix perspective warping on straight OT laser/beam `TRIANGLE_STRIP` effects in `src/sc_vfx.c` (pass `w = 1/Q` for PICA200 perspective-correct UV interpolation and defer `ST * inv_q` to `XYZ2`/`XYZF2`)
   - [x] **Bugfix (Visuals — Vegeta Scouter):** Investigate and fix visual glitches on Vegeta (Scouter)'s skin/model *(enabled 2-pass opaque→translucent fighter rendering for `SC_TEX_ETC1A4` `flags & 1` parts with depth-write OFF and skipped them in the inverted-hull outline pass, fixing Vegeta Scouter's lens and 43 affected fighter costumes with zero re-cooking)*
   - [x] **Visuals (Ground Shadows):** Render fighter ground shadows using the terrain triangles & height-based alpha already collected every frame by `ObjShadow_Update` / `StgShadow_Collect` (`obj->shadow->tris`) — soft projected shadow texture on O3DS / PERF (< 0.2 ms/frame, ~2 KiB VRAM) *(optional 64×64 silhouette render-target pass on N3DS / HIGH deferred)*
2. **Physical Hardware Kill Gates (Old 3DS / 2DS)** *(deferred until hardware is available)*
   - [x] 10-match stress test + transformations + `.cia` install (FBI) on physical Old 3DS (`< 64 KiB` memory drift, 10 min continuous `ndsp` audio, `< 52 MiB` FCRAM, full-roster check) *(verified on physical Old 3DS by user)*
   - [x] Verify `v0.2.3` multiplicative underwater filter (`GfxWater_Draw`) on physical Old 3DS *(confirmed looking good on physical Old 3DS)*
   - [x] 2-console physical 3DS `nwm:UDS` local wireless match (`0` desyncs) *(1v1 Duel verified across 2 physical 3DS consoles with 0 desyncs; Tournament UDS bracket pending)*
3. **Multiplayer & Cooker UX / Tooling**
   - [x] **Bugfix (UDS Crash):** Fix `SpuHeap_Alloc` (`fit == NULL`, `far = 0x4`) crash on both consoles when launching battle from `sc_scene_uds_lobby_run()` — `longjmp` out of `Progress_Main(0)` skips `Snd_UnloadBank(2)` and `MENU_ARC_FREE(gMenuArc0..11)` (`progress.c:229-241`)
   - [ ] Add automated non-hardware UDS integration test coverage (e.g. `sc_scene_menu` UDS transition + `Snd_Init`/`SpuHeap` check in host/Azahar or dual-instance loopback) while physical consoles are unavailable
   - [ ] **Bugfix (UDS Tournament Handshake Race):** In `sc_scene_uds_tour_lobby_run()` (`src/sc_scene_menu.c`), wait for at least one `ScNetClientReady` packet from the Client before broadcasting `ScNetHandshake` and returning, instead of sending 6 blind packets over 90 ms as soon as `sc_uds_host_peer_count() >= 2` (which can leave the Client stuck on `"WAITING FOR HOST BRACKET..."`)
   - [x] Replace the iterative L/R fighter & X/Y stage picker in `run_uds_lobby()` with authentic BT3 `CharSel` / `StageSel` screens once two consoles connect (Host = P1 picks stage)
   - [x] Review & integrate Windows Cooker fixes from collaborator PR *(merged in PR `#20`, `b6265da`)*
   - [x] Run local Linux `-m32` ASan/UBSan 1,800-frame real-ISO determinism check *(passed 2x 1,800 frames with 0 ASan errors and bit-identical `SHA-256=6f3c4884...`)*
4. **Additional Game Modes**
   - [x] **Story Mode (*Dragon History*):** Port story mode progression *(merged in PR `#37`)*
   - [x] **Main Menu (`MainMenu_Run`, mode `4`):** Connect Title Screen to the authentic main mode selector *(merged in PR `#35`/`#36`)*
   - [x] **World Tournament (*Tenkaichi Budokai*, modes `33–35`):** Port `Tour_Main`, opening the possibility of `nwm:UDS` multiplayer brackets *(merged in PR `#30`)*
   - [x] **Ultimate Battle (*Mission 100*, *Sim Dragon*, *Survival*, *UBZ*, modes `13–30`):** Port `Ub_Main` *(merged in PR `#31`)*
   - [x] **Training Mode (`TrainMode_Main`, modes `44–45`):** Port practice mode (`training.c`) reusing `CharSel` *(merged in PR `#38`)*
   - [x] **Options (`OptMode_Main`, mode `62`):** Port audio/control options (`option.c` / `option_mode.c`) persisted in `save.bin` *(merged in PR `#40`)*
   - [x] **Evolution Z & Item Shop (`EvoMode_Main`, modes `48–50`):** Port Z-Item shop, fusion, and custom equipping (`evo_mode.c`, `evo_top.c`, `evo_z_1..3.c`, `shop.c`)
   - [x] **Data Center & Replays (`Dc_Main`, modes `53–56`):** Port custom character passwords and battle replay menu (`dc*.c`, `replay_menu.c`) + SDMC `save/replay_<0..6>.bin` `McFlow` modes `5–9`
   - [x] **Character Reference (`CharRefMode_Main`, mode `60`):** Port character encyclopedia/showcase (`char_reference.c`) + 3D `ChrView` model viewer
   - [x] **Dragon Balls / Shenron (`Shen_Main`, modes `70–71`):** Port Shenron/Porunga/Red Shenron wish screen with native PICA200 3D summoning scene (`stage_shen_{0,1,2}` + `btlobj_120/121/129/12a/12b` + 2D Flash overlay)
   - [x] **Authentic Unlock Progression + Konami Code:** Switch `sc_menu_bridge_sync_unlocks()` / `sc_menu_bridge_apply_cached_unlocks()` to mask (`&=`) `gSaveData` against cooked SD assets so progression works authentically by default, plus Konami Code (`↑ ↑ ↓ ↓ ← → ← → B A`) on Title/Main Menu calling `Save_UnlockAll(gSaveData)`
   - [x] **World Tournament `nwm:UDS` Multiplayer Brackets:** Wire `Sc_TourOnPvpMatchSetup` to streamlined `sc_uds` tournament lobby *(2-console physical hardware verification pending)*
