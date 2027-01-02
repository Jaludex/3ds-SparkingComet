# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.3.0] - 2027-01-01

### Added
- **Complete BT3 Game Modes & Main Menu (`MainMenu_Run`):**
  - **Dragon History (Story Mode):** full saga/episode selection, story battles, R3 in-battle story prompt on the bottom screen, and saga outros/saves.
  - **World Tournament (*Tenkaichi Budokai*):** full bracket progression with announcer voices and `nwm:UDS` multiplayer bracket wiring (`Sc_TourOnPvpMatchSetup`).
  - **Ultimate Battle:** *Mission 100*, *Sim Dragon*, *Survival*, and *UBZ*.
  - **Ultimate Training:** practice mode reusing authentic `CharSel` / `StageSel`.
  - **Evolution Z & Item Shop:** Z-Item shop, Potara fusion, and custom character equipping (`evo_mode.c`, `evo_top.c`, `evo_z_1..3.c`, `shop.c`).
  - **Data Center & Replays:** custom character passwords (`dc_password.c`) and persistent battle replay save/view/playback (`save/replay_<0..6>.bin` via `McFlow` modes `5–9`).
  - **Character Reference & 3D Viewer:** encyclopedia showcase (`char_reference.c`) with native PICA200 3D `ChrView` model viewer.
  - **Options:** persistent audio/control settings (`save.bin`).
  - **Dragon Balls / Shenron (`Shen_Main`):** native PICA200 3D summoning scenes for Shenron, Porunga, and Red Shenron (`stage_shen_{0,1,2}` + `btlobj_120/121/129/12a/12b` + 2D Flash overlay).
  - **Authentic Unlock Progression + Konami Code:** masks `gSaveData` against cooked SD assets for authentic unlock progression by default, plus the Konami Code (`↑ ↑ ↓ ↓ ← → ← → B A`) on Title/Main Menu to unlock everything (`Save_UnlockAll`).
- **Boot Sequence, Movies & Attract Demo:**
  - Opening Movie (`intro.scvid`) & Ending Movie (`ending.scvid`) playback (`SCVD` ETC1 + PCM16 streaming), 6-logo boot sequence, and Title Screen Attract Demo.
- **3D Battle Visuals & Performance:**
  - All 44 auxiliary `BTL_FILE_OBJECT` 3D battle props (`0x0D1C..0x0D47`, e.g., SSJ3 Goku's Dragon Fist dragon, Majin Buu candy).
  - Terrain-conforming fighter ground shadows (`ObjShadow_Update` / `StgShadow_Collect`) in a single batched draw call (`< 0.2 ms/frame`, `2 KiB` VRAM).
  - Two-pass opaque→translucent fighter rendering for `ETC1A4` accessories (fixing Vegeta Scouter's translucent lens and 43 fighter costumes with zero asset re-cooking).
  - **Performance (O3DS) / High Visuals (N3DS)** toggle (`g_high_visuals`) and physical Old 3DS performance pass (`29.7 FPS` average across 5,010 frames, 0 crashes).
- **Local Wireless (`nwm:UDS`) Improvements:**
  - Authentic BT3 `CharSel` / `StageSel` inside the UDS lobby and verified 2-console physical 3DS 1v1 Duel matches with 0 desyncs, synchronized pause, and broadcast loopback filtering.
- **Cooker & Website:**
  - Bundled static `ffmpeg` (`imageio-ffmpeg`) in desktop Cooker releases so `intro.scvid` and `ending.scvid` cook out of the box without system dependencies; GUI defaults to full cook with an optional 3D-banner `.cia` toggle.
  - BT3-inspired redesign of `site/` and real 3DS screenshot gallery in `README.md`, `README.es.md`, and `site/`.

### Changed
- **Default Cooker workflow:** `cook-all` and `SparkingComet-Cooker` now cook the complete BT3 asset pack (including `intro.scvid`, `ending.scvid`, Shenron stages, and all 44 `BTL_FILE_OBJECT` props) by default.
- **Controls & Combat Feel:** 1:1 D-Pad movement/combo mapping and rapid `A` button clash mashing (`BT3` clash accessibility on 3DS).
- **Telemetry & Async Streaming:** RAM-buffered `live_telemetry.txt` flushed on battle exit, 2-stage async transform/voice prefetch, fast T8/T4 Morton swizzle, and batched additive OT VFX.

### Fixed
- **Laser/Beam OT perspective zigzag:** fixed perspective-correct UV interpolation (`w = 1/Q`, deferred `ST * inv_q` to `XYZ2`/`XYZF2`) on straight OT beam `TRIANGLE_STRIP` effects.
- **Post-battle Replay menu:** removed obsolete `#ifdef __3DS__` stubs on Save Replay (`0x17`) and View Replay (`0x18`) and cleared `BattleReplay_SetActive(0)` on non-replay exit.
- **Shenron 3D pacing, clipping & real-hardware crashes:** dynamic `C3D_FrameRate(30.0f / 60.0f)` in `menu_frame_hook`, `near = 0.2f` projection + outline suppression for Black Star Dragon Balls, and guards against `gEftCharSlot == NULL` / `gEftVram == NULL` / mid-load `shen_render_frame()` Data Aborts after battles or on re-entry.
- **UDS multiplayer crashes & mirror-input bug:** cleaned up `Progress_Main(0)` `SpuHeap` allocations before launching UDS (`far = 0x4`), fixed `scePad2CreateSocket` P1/P2 port mapping, and dropped self-looped UDS broadcast packets.
- **3D banner layout, menu framerate & planet destruction animation:** fixed 3D CGFX banner plane layout, menu 60 FPS pacing, and planet-destruction transition frames.

## [0.2.3] - 2026-12-27

### Fixed
- **Frozen Windows Cooker (`CREATE_NO_WINDOW`):** added `cooker.subprocess_hidden_kwargs()` and passed `stdin=subprocess.DEVNULL` + `CREATE_NO_WINDOW` on Windows when invoking `tex3ds.exe`, `bannertool.exe`, `makerom.exe`, and `--run-cooker`, preventing console window flashes per texture and `0xC000013A` (`STATUS_CONTROL_C_EXIT`) crashes in `--windowed` PyInstaller bundles.
- **Frozen GUI error reporting (`--run-cooker`):** caught unhandled exceptions inside `cook_gui.py`'s `--run-cooker` child path so tracebacks stream to the GUI log via `stderr` instead of triggering PyInstaller's modal unhandled-exception dialog.

## [0.2.2] - 2026-12-27

### Fixed
- **Frozen Linux Cooker (`LD_LIBRARY_PATH`):** restored the host `LD_LIBRARY_PATH_ORIG` (or cleared `LD_LIBRARY_PATH`) via `cooker.clean_subprocess_env()` when invoking native tools (`bannertool`, `makerom`, `tex3ds`) from a PyInstaller-frozen bundle, preventing the bundled older `libstdc++.so.6` from breaking `bannertool` (`GLIBCXX_3.4.32 not found`).
- **BT3 banner audio extraction (`0x8C55`):** fixed `cook_cia.extract_bt3_banner_wav()` to unpack all 6 values from `cook_audio.decode_adx()`, pass `channels` to `cook_audio.resample_pcm16()`, and encode PCM16 samples via `cook_audio._pcm_to_bytes()`, restoring the authentic English BT3 title callout in generated `.cia` banners.

## [0.2.1] - 2026-12-27

### Fixed
- **Frozen desktop Cooker GUI (`SparkingComet-Cooker`):** fixed cooking spawning a second GUI window instead of running the cooker by dispatching `--run-cooker` directly to `cooker.main()` when frozen by PyInstaller (with line-buffered stdout/stderr).
- **Frozen desktop Cooker resource paths:** resolved default `--data-dir` to `<bundle>/data` for `cook-all`/`cook-scdb`/`cook-sim-slice`, and bundled `assets/buttons_3ds/` into desktop packages (resolved via `cook_cia.runtime_base_dir()`) so custom Old 3DS button prompts are included when cooking from the GUI bundle.

## [0.2.0] - 2026-12-27

### Added
- **Authentic BT3 Dual-Screen Menus & 5v5 Team Battle:**
  - Imported decompiled BT3 Title Screen, `DuelMenu`, `CharSel`, `TeamSel` (5v5 Team Battle with D-Pad teammate cycling and next-teammate portrait), battle pause/result menus, and loading minigames adapted to the 3DS dual-screen layout.
  - Original Old 3DS button prompt sprites (`assets/buttons_3ds/`) and redesigned bottom touchscreen combat pad (`TRANSFORM`, `SWITCH (5v5)`, `DESCEND`, `Z-SEARCH`).
  - Persistent `DuelMenu` rule preferences in `save.bin` (atomic temp-file write + CRC32 validation, backward-compatible with v1).
- **Full BT3 Battle Content & Streaming CRI ADX Audio:**
  - `--full-roster` / `cook-all` support for all **35 stages**, **161 fighters** (+ 188 alternate costumes), **199 audio banks**, **16,233 English CRI ADX voices/announcer cues**, and **84 stereo looping BGM tracks** within Old 3DS budgets.
- **Visual Desktop Cooker & Personalized 3D-Banner `.cia` Builder:**
  - New Tkinter GUI (`tools/cook_gui.py`) with ROM picker, USA `SLUS-21678` SHA-1 verifier, curated vs full roster toggle, and SDMC/output selector.
  - Self-contained desktop cooker bundles (`tools/package_cooker.py`) for Linux, Windows, and macOS embedding `tex3ds`, `bannertool`, `makerom`, and stripped 3DS payloads to cook assets and generate a **personalized `.cia` with a 10-layer 3D CGFX BT3 banner + title audio** directly from the user's ISO.
- **Visuals, Cel-Shading & Combat VFX:**
  - Per-pixel 1D toon ramp cel-shading with stage lighting (`BtlObjLight_GetDir`), PICA200 anime ink outline, lip-sync/eye-blinking facial animations, and vanish/teleport fade transparency.
  - Authentic BT3 Ordering Table (`sc_vfx_draw_ot`) VFX decoding with 3D Z-buffer depth testing, real `EftAura`/`EftCharge`/`EftEmit` textures, and `HudPrompt` button sprites.
  - Mid-battle destructible stage props and planet-destruction stage/costume hot-swap at 30 FPS.
- **Local Wireless Multiplayer (`nwm:UDS`):**
  - Wired DS/3DS-style nearby-room host/join lobby into `DuelMenu`, full-screen per-console P1/P2 camera, shared `rng_seed` handshake, disabled unilateral pause, and 30 Hz input lockstep (`chr+0x8C0`) with deterministic state hash checks.
- **Branding & Website:**
  - Custom 3-star blue orb logo/icon/splash, BT3-styled static site (`site/`), and GitHub Pages deploy workflow (`pages.yml`).

### Changed
- **Release packaging:** GitHub Releases now ship `3ds-SparkingComet-0.2.0-o3ds.3dsx` and self-contained `SparkingComet-Cooker-0.2.0-*` desktop bundles instead of a generic prebuilt `.cia` (use the Cooker to build the 3D-banner `.cia` from your ISO).
- **Bundle size:** `package_cooker.py` strips debug symbols from the embedded ELF (`12 MiB → 1.9 MiB`), drops unused `smdhtool`, includes `Pillow`, and appends `--version` to release archives.
- **Performance & Memory:** async background SDMC I/O worker thread eliminates transformation stalls (`~250 ms → < 12 ms`); menu SFX bank (`sfx_menu.scaud`) is freed during combat; OT VFX textures are capped at `256×256` independently of CSA/color scaling; `live_telemetry.txt` is now off by default (enabled only via `telemetry.flag` or `capture_frames.flag`).
- **Diagnostics & Licensing:** added `third_party/pycgfx/` MIT attribution and `assets/buttons_3ds/` provenance note to `THIRD_PARTY_LICENSES.md`, portable paths in `tools/slow_sd_study.sh`, and pinned SHA-256 checksums for all downloaded native tools in `.github/workflows/release.yml`.

### Fixed
- `ndsp` audio saturation/stacking during Ki charge, pause/resume handling, menu SFX bank routing (`mask 0x01`/`0x02`), and infinite battle timer (`time_limit == 0`).
- Post-battle/CharSel texture cache thrashing, GPU-safe LRU eviction (`C3D_FrameSync`), and missing fusion partner rendering / deferred voice bank swap.
- Missing Ki attack VFX (`gEftHitList` fallback) and OT depth/priority ordering.
- Destructible stage prop state tagging (`SC_STG_FLAG_DESTRUCT_TAGS` header flag + `parse_stage_model` regression test).
- `Port_GameMalloc` 32-bit alignment overflow guard, `.scvpk` `offset + size` overflow/truncation validation, `LightEvent_Signal` wakeups in `sc_adx_set_vol`/`sc_adx_set_pan`, atomic `save.bin` writes, and graceful subprocess shutdown in `cook_gui.py`.

## [0.1.0] - 2026-12-22

### Added
- **Playable 1v1 vs CPU combat on Old Nintendo 3DS / 2DS (locked 30 FPS):**
  - Native PICA200/`citro3d` 3D renderer for stages (`stage.v.pica` with per-mesh frustum culling) and 2-bone skinned fighters (`fighter_skin2.v.pica` with toon lighting) bridged directly to the `BT3-Decompiled` combat engine (`libbt3core.a`).
  - IEEE-754 VFPv2 matrix fast paths (`SC_VU0_FAST_IEEE`, `-ffp-contract=off`) cutting simulation time from `32.4 ms` to `~8.0 ms` per frame (`29.9–30.0 FPS` locked at BT3's native 30 Hz cadence with `< 20 MiB` game heap).
  - **Native BT3-style combat HUD (`sc_hud`):** multi-layer HP bars with remaining-bar pips, 5-segment Ki gauge with MAX Power highlight, portrait frames with numeric Blast Stock counter and recharge strip, combo counter, and 7-segment match timer (0 bytes extra texture VRAM).
  - **Hybrid Old 3DS controls & labeled bottom touch pad (`sc_input`):** Circle Pad movement, ABXY/L/R/D-Pad combat mapping, `B`/`START` intro skip, and an 8-button color-coded touchscreen grid (`TRANSF`, `BLAST1`, `BLAST2`, `ULTIM`, `ASCEND`, `DESCEN`, `GUARD`, `LOCKON`).
  - **Native 3DS match selector & post-match rematch flow (`sc_menu`):** mode selection (`1P vs CPU`, `CPU vs CPU`, `Training`), curated `SLUS-21678` fighter/stage catalogs, CPU difficulty, time limit, and post-match rematch without `DBZP.BIN`.
  - **Real 4-slot `ndsp` PCM16 audio (`sc_audio`):** `22050 Hz` `PCM16` playback routed by BT3 bank slot (`0x04` Battle Common SE, `0x08` Stage SE, `0x10`/`0x20` P1/P2 fighter voices) with `DSP_FlushDataCache` and `64 KiB` stdio buffering.
  - **Budgeted PICA200 combat VFX (`sc_vfx`):** single batched additive pass for Ki blasts with motion tails, continuous multi-layer `muzzle → head` Kamehameha/beam Supers with surge nodes, melee impact bursts, explosions, and fighter auras.
  - **Zero-lag in-battle transformation hot-swap:** GPU-safe O(1) swap for preloaded transformation forms (e.g., `Goku (Mid)` → `Goku (Mid) Super Saiyan`).
- **Offline PC Asset & Audio Cooker (`tools/cooker.py`, `tools/cook_3ds.py`, `tools/cook_audio.py`):**
  - ISO-9660 + CRI `AFS` + `Bpe_Decode` extractor and USA `SLUS-21678` SHA-1 verifier.
  - `SCMD`, `SCST`, `SCTX` (`ETC1`/`ETC1A4` via `tex3ds`), `SCDB` (`SLUS_216.78` data hydration), and `SCAD` (`VAG`/`ADX` → `PCM16`) binary formats with CRC32 validation and Python↔C ASan/UBSan round-trip tests.
  - Curated multi-stage & multi-fighter `cook-roster` pipeline (7 stages + 17 fighters including in-battle transformations) with unused-texture pruning, automatic u16 mesh-chunk splitting, power-of-two normalization, and adaptive Old 3DS VRAM budget enforcement (`2.81 MiB / 5.50 MiB` worst-case match).
- **Local Wireless Multiplayer Foundation (`sc_uds`):**
  - `nwm:UDS` ad-hoc host/client transport module and 5,400-frame deterministic UDP loopback harness (`0` desyncs under 12% packet loss + jitter), ready for Phase 5 integration.
- **Project Infrastructure:**
  - Single-`Makefile` C11 build (`.3dsx`, `.cia`, ARMv6K checks, Linux 64-bit & ILP32 `-m32` ASan/UBSan tests with 0 warnings), bilingual documentation (`README.md`, `README.es.md`, `docs/`), `site/`, `AGPL-3.0-only` licensing, and GitHub Actions CI/Release workflows.

[Unreleased]: https://github.com/Jaludex/3ds-SparkingComet/compare/v0.3.0...develop
[0.3.0]: https://github.com/Jaludex/3ds-SparkingComet/compare/v0.2.3...v0.3.0
[0.2.3]: https://github.com/Jaludex/3ds-SparkingComet/compare/v0.2.2...v0.2.3
[0.2.2]: https://github.com/Jaludex/3ds-SparkingComet/compare/v0.2.1...v0.2.2
[0.2.1]: https://github.com/Jaludex/3ds-SparkingComet/compare/v0.2.0...v0.2.1
[0.2.0]: https://github.com/Jaludex/3ds-SparkingComet/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/Jaludex/3ds-SparkingComet/releases/tag/v0.1.0
