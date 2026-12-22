<div align="center">

# 3ds-SparkingComet

**Native Old Nintendo 3DS combat-engine port & demake of *Dragon Ball Z: Budokai Tenkaichi 3*, built on `BT3-Decompiled`.**

[![CI](https://github.com/Jaludex/3ds-SparkingComet/actions/workflows/ci.yml/badge.svg)](https://github.com/Jaludex/3ds-SparkingComet/actions/workflows/ci.yml)
[![License: AGPL v3](https://img.shields.io/badge/License-AGPL%20v3-blue.svg)](LICENSE)
[![Releases](https://img.shields.io/github/v/release/Jaludex/3ds-SparkingComet?include_prereleases)](https://github.com/Jaludex/3ds-SparkingComet/releases)

[English](README.md) · [Español](README.es.md) · [Architecture](docs/en/architecture.md)

</div>

---

## Status

**Early bring-up (not yet playable).** Current deliverables compile cleanly with zero warnings:
- Minimal Old 3DS PICA200/`citro3d` application (`.3dsx` and `.cia`) validating 2D mono top screen (`GPU_RB_DEPTH24_STENCIL8`) and depthless bottom console.
- Shared ARMv6K-safe versioned binary header (`include/sc_formats.h`) verified across Python and C under ASan + UBSan.
- Offline USA `SLUS-21678` ISO verifier (`tools/cooker.py verify-iso`).

See [`TODO.md`](TODO.md) for the milestone roadmap and [`docs/en/architecture.md`](docs/en/architecture.md) for the hardware budgets and engine design.

## Goals

- Target **Old Nintendo 3DS / 2DS** (`64 MiB` application FCRAM, `6 MiB` VRAM, ARM11 268 MHz, `400×240` 2D mono at **30 FPS**).
- Reuse the authentic combat engine (`src/battle/` + `src/sys/`) from `BT3-Decompiled` with a native PICA200/`citro3d` renderer and an offline PC asset cooker (`ETC1`/`ETC1A4` textures, `u16` triangulated meshes, `PCM16` audio).
- Playable 1v1 vs CPU first, followed by local ad-hoc multiplayer (`nwm:UDS` deterministic 30 Hz lockstep) in a later milestone.

## Requirements

- **3DS build:** [devkitPro](https://devkitpro.org/) with `devkitARM`, `libctru`, `citro3d`, `picasso`, `3dsxtool`, and `smdhtool`.
- **`.cia` packaging (optional):** `bannertool` and `makerom` in `PATH`.
- **Host tests & cooker:** GCC (or Clang) with ASan/UBSan support and Python 3.10+ (standard library only).
- **Game data (for cooking assets):** Your own legally obtained USA PlayStation 2 disc image of *Dragon Ball Z: Budokai Tenkaichi 3* (`SLUS-21678`).

## Build & Test

```bash
# Run host C (ASan + UBSan) and Python cooker contract tests (no devkitPro required)
make test

# Build Old 3DS Homebrew executable (.3dsx)
make 3ds

# Build installable CIA package (requires bannertool + makerom in PATH)
make cia

# Verify a legally dumped USA SLUS-21678 ISO image
python3 tools/cooker.py verify-iso path/to/bt3_usa.iso
```

Artifacts are generated under `build/3ds/` (`3ds-SparkingComet.3dsx` and `3ds-SparkingComet.cia`).

## Legal & License

- Original code in this repository is licensed under **GNU AGPL v3.0 only** ([`LICENSE`](LICENSE)). Third-party notices live in [`THIRD_PARTY_LICENSES.md`](THIRD_PARTY_LICENSES.md).
- This project is **not affiliated with or endorsed by** Bandai Namco Entertainment, Spike Chunsoft, Bird Studio / Shueisha, or Toei Animation. **No game assets, ROMs, or disc data are distributed here.**
