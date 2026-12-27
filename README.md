<p align="center">
  <img src="site/assets/logo-orb.png" alt="3ds-SparkingComet Logo" width="112" height="112">
</p>

<h1 align="center">3ds-SparkingComet</h1>

<p align="center"><i>A native Old Nintendo 3DS / 2DS port and demake of Dragon Ball Z: Budokai Tenkaichi 3.</i></p>

<p align="center">
  <a href="https://github.com/Jaludex/3ds-SparkingComet/actions/workflows/ci.yml"><img src="https://img.shields.io/github/actions/workflow/status/Jaludex/3ds-SparkingComet/ci.yml?branch=develop&style=for-the-badge&label=CI" alt="CI"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-AGPL%20v3-blue?style=for-the-badge" alt="License: AGPL v3"></a>
  <a href="https://github.com/Jaludex/3ds-SparkingComet/releases"><img src="https://img.shields.io/github/v/release/Jaludex/3ds-SparkingComet?include_prereleases&style=for-the-badge" alt="Releases"></a>
</p>

<p align="center">
  <a href="README.md">English</a> · <a href="README.es.md">Español</a> · <a href="CHANGELOG.md">Changelog</a> · <a href="docs/en/architecture.md">Architecture</a>
</p>

---

**3ds-SparkingComet** runs *Dragon Ball Z: Budokai Tenkaichi 3* (USA) natively on the **Old Nintendo 3DS / 2DS** family. It is built on `BT3-Decompiled`, so the original combat engine runs directly on the 3DS ARM11 CPU alongside a native PICA200/`citro3d` renderer. It is **not** an emulator.

> [!NOTE]
> **No game data is included.** You need your own legally obtained USA PlayStation 2 ISO (`SLUS-21678`). The offline PC cooker extracts and converts all 3D models, textures, simulation tables, and audio directly from your disc image.

> [!IMPORTANT]
> This project is **not** affiliated with or endorsed by Bandai Namco Entertainment, Spike Chunsoft, Bird Studio / Shueisha, or Toei Animation.

This release (`v0.1.0+`) targets a **locked 30 FPS** (`400×240` 2D mono) within Old 3DS memory budgets (`< 20 MiB` game heap), supporting **1v1 & 5v5 Team Battle**, destructible stage props/planet swaps, persistent `DuelMenu` rules (`save.bin`), full roster cooking (**161 fighters + 35 stages**, voices & BGM), and a **visual desktop cooker (`tools/cook_gui.py`)** with 10-layer 3D HOME Menu `.cia` banner generation (`tools/cook_cia.py`).

## What You Need

| | |
|---|---|
| **Console** | Old 3DS, Old 3DS XL, 2DS, or any New 3DS/2DS model with [Luma3DS](https://github.com/LumaTeam/Luma3DS) (or **Azahar** emulator for PC testing). |
| **Game** | Your own disc image of *Dragon Ball Z: Budokai Tenkaichi 3*, USA release (`SLUS-21678`, `.iso`). |
| **Computer** | Linux, macOS, or Windows with **Python 3.10+** (standard library only) and `tex3ds` (included in [devkitPro](https://devkitpro.org/)) in your `PATH`. |
| **SD card** | At least **100 MB** free for the cooked slice and simulation files. |
| **Sound** | The file `sdmc:/3ds/dspfirm.cdc`. Run the homebrew app **DSP1** once on your 3DS to dump it (or place it in Azahar's `sdmc/3ds/` folder). |

## How to Install

1. Download `3ds-SparkingComet-0.1.0-o3ds.3dsx` (Homebrew Launcher / Azahar) or `3ds-SparkingComet-0.1.0-o3ds.cia` (install with FBI) from [Releases](https://github.com/Jaludex/3ds-SparkingComet/releases).
2. Clone this repository on your PC (to use `tools/cooker.py`) and point `SDMC` to your 3DS SD card (or Azahar's `sdmc` directory):

```bash
export ISO="path/to/bt3_usa.iso"
export SDMC="path/to/sdmc/3ds/SparkingComet"

# 1. Verify your USA SLUS-21678 ISO image
python3 tools/cooker.py verify-iso "$ISO"

# 2. Cook 3D stage & fighter assets (curated 7 stages + 17 fighters with Old 3DS VRAM budgets)
python3 tools/cooker.py cook-roster "$ISO" --out "$SDMC"

# 3. Cook combat simulation data (slus_data.scdb + required AFS files)
python3 tools/cooker.py cook-sim-slice --iso "$ISO" --out "$SDMC/sim" --stage 0 --chara0 0 --chara1 1

# 4. Cook real BT3 combat & stage SFX to PCM16 (.scaud)
python3 tools/cooker.py cook-audio "$SDMC/sim/pzs3us1/00329.bin" --out "$SDMC/sfx_common.scaud" --highpass-hz 120
python3 tools/cooker.py cook-audio "$SDMC/sim/pzs3us1/00333.bin" --out "$SDMC/sfx_stage_00.scaud" --highpass-hz 120
```

> [!TIP]
> For a quick single-stage test, replace step 2 with `python3 tools/cooker.py cook-slice "$ISO" --out "$SDMC" --stage 0 --fighters 0,1,2`. Pass `--stage 8` in step 3 to also cook simulation data for the **Hyperbolic Time Chamber**, and cook fighter voice banks `003033.bin`..`003035.bin` as `sfx_voice_000.scaud`..`sfx_voice_002.scaud`.

3. Verify your SD card layout looks like this:

```text
sdmc:/
└── 3ds/
    ├── dspfirm.cdc
    ├── 3ds-SparkingComet-0.1.0-o3ds.3dsx   (if using Homebrew Launcher / Azahar)
    └── SparkingComet/
        ├── stage_00.scstg  / stage_00.sctex
        ├── fighter_000.scmdl / fighter_000.sctex   (and 001, 002)
        ├── sfx_common.scaud / sfx_stage_00.scaud
        └── sim/
            ├── slus_data.scdb
            └── pzs3us1/*.bin
```

4. Launch **3ds-SparkingComet** from Homebrew Launcher, HOME Menu (`.cia`), or Azahar. The bottom screen opens the native match selector (`DSP: OK  SFX: OK` confirms audio is active).

## Controls (Old 3DS Hybrid)

| Input | Action |
|---|---|
| **Circle Pad** | Move |
| **Y / X / A / B** | Melee / Ki Blast & Super / Guard / Dash *(also skips intro)* |
| **L / R** | Charge Ki & Super modifier (`L2`) / Ascend (`R1`) |
| **D-Pad Up / Down / Left-Right** | Lock-on (`L1`) / Descend (`R2`) / Transform (`R3`) |
| **Bottom Touch Pad** | `TRANSFORM`, `SWITCH (5v5)`, `DESCEND`, `Z-SEARCH` |
| **START + SELECT** | Return to post-match / menu |

## Building from Source

Requires [devkitPro](https://devkitpro.org/) (`devkitARM`, `libctru`, `citro3d`, `picasso`, `3dsxtool`, `smdhtool`) for 3DS builds, and optionally `bannertool` + `makerom` for `.cia` packaging.

```bash
# Run host C (ASan + UBSan) and Python cooker tests (no devkitPro required)
make test

# Build Old 3DS Homebrew executable (.3dsx)
make 3ds

# Build installable CIA package
make cia
```

## Contributing

Contributions, testing on real Old 3DS hardware, and bug reports are welcome. Read [`CONTRIBUTING.md`](CONTRIBUTING.md) and [`TODO.md`](TODO.md) for current priorities, build rules (strict 0-warning policy), and GitFlow conventions.

## Credits and License

- Original code in this repository is licensed under **GNU AGPL v3.0 only** ([`LICENSE`](LICENSE)).
- Third-party attributions (`BT3-Decompiled`, `devkitPro` / `libctru` / `citro3d`) are listed in [`THIRD_PARTY_LICENSES.md`](THIRD_PARTY_LICENSES.md).
- *Dragon Ball Z: Budokai Tenkaichi 3* is a trademark of its respective owners. This project is not affiliated with them.
