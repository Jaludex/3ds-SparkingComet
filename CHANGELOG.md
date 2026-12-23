# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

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

[Unreleased]: https://github.com/Jaludex/3ds-SparkingComet/compare/v0.1.0...develop
[0.1.0]: https://github.com/Jaludex/3ds-SparkingComet/releases/tag/v0.1.0
