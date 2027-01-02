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

**3ds-SparkingComet** runs *Dragon Ball Z: Budokai Tenkaichi 3* (USA) natively on the **Old Nintendo 3DS / 2DS** family. Built on `BT3-Decompiled`, it ports the original combat engine, authentic BT3 dual-screen menus & game modes, and opening movie directly to the 3DS ARM11 CPU alongside a native PICA200/`citro3d` renderer. It is **not** an emulator.

> [!NOTE]
> **Hardware status:** Single-player combat, full-roster asset streaming, all game modes, and **2-console `nwm:UDS` 1v1 Duel** are verified on **physical Old 3DS** (`29.7 FPS` avg, 0 crashes) and **New 3DS XL** (full speed). Two-console World Tournament UDS brackets are pending hardware verification.

> [!NOTE]
> **No game data is included.** You need your own legally obtained USA PlayStation 2 ISO (`SLUS-21678`). The offline PC cooker extracts and converts all 3D models, textures, simulation tables, video, and audio directly from your disc image.

> [!IMPORTANT]
> This project is **not** affiliated with or endorsed by Bandai Namco Entertainment, Spike Chunsoft, Bird Studio / Shueisha, or Toei Animation.

**`v0.3.0`** (locked **30 FPS**, `400×240` 2D mono, `< 20 MiB` game heap) supports all BT3 modes — **Dragon History (Story)**, **1v1 & 5v5 Team Duel**, **World Tournament (*Tenkaichi Budokai*)**, **Ultimate Battle (*Mission 100*, *Sim Dragon*, *Survival*, *UBZ*)**, **Ultimate Training**, **Evolution Z & Item Shop**, **Data Center & Replays**, **Character Reference (3D Viewer)**, **Options**, and **Dragon Balls / Shenron 3D** (plus authentic unlocks & Konami Code) — along with **Opening & Ending Movies (`SCVD`)**, 6-logo boot & Attract Demo, authentic BT3 dual-screen menus, destructible stage props/planet swaps, cel-shading + facial animations + translucent accessories + terrain-conforming ground shadows, **44 auxiliary 3D battle props (`BTL_FILE_OBJECT`)**, OT VFX, **Performance (O3DS) / High Visuals (N3DS)** toggle, `nwm:UDS` local wireless lockstep with authentic `CharSel`/`StageSel`, persistent `save/save.bin` & replays (`McFlow`), full roster cooking (**161 fighters, 188 costumes, 35 stages, 16,495 ADX voices, 84 BGM tracks**), and a **self-contained visual desktop cooker (`cook_gui.py`)** that also generates your personalized **3D-banner `.cia`**.

## Screenshots

<table>
  <tr>
    <td align="center"><img src="docs/screenshots/01-super-kamehameha.png" alt="Super Kamehameha on Planet Namek" width="400"></td>
    <td align="center"><img src="docs/screenshots/02-frieza-beam.png" alt="Frieza beam hitting SSJ Goku" width="400"></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/screenshots/03-dragon-fist.png" alt="SSJ3 Goku 3D Dragon Fist ultimate" width="400"></td>
    <td align="center"><img src="docs/screenshots/04-character-select.png" alt="Authentic BT3 Character Select" width="400"></td>
  </tr>
</table>

<p align="center">
  <img src="docs/screenshots/05-combat-pad-bottom.png" alt="Bottom touchscreen Combat Pad during battle" width="320">
</p>

## What You Need

| | |
|---|---|
| **Console** | Old 3DS, Old 3DS XL, 2DS, or any New 3DS/2DS model with [Luma3DS](https://github.com/LumaTeam/Luma3DS) (or **Azahar** emulator for PC testing). |
| **Game** | Your own disc image of *Dragon Ball Z: Budokai Tenkaichi 3*, USA release (`SLUS-21678`, `.iso`). |
| **Computer** | **Option A (Recommended):** Linux, Windows, or macOS running the self-contained **SparkingComet-Cooker** desktop bundle (no Python or devkitPro required). **Option B (CLI):** Python 3.10+ and `tex3ds` (included in [devkitPro](https://devkitpro.org/)) in your `PATH`. |
| **SD card** | At least **2.1 GiB** free for the full BT3 asset pack (35 stages, 161 fighters, 44 3D props, intro video, voices & BGM). |
| **Sound** | The file `sdmc:/3ds/dspfirm.cdc`. Run the homebrew app **DSP1** once on your 3DS to dump it (or place it in Azahar's `sdmc/3ds/` folder). |

## How to Install

> [!TIP]
> **Prebuilt `.cia` files are no longer published on GitHub Releases.** Use the **SparkingComet-Cooker** desktop bundle to generate a personalized `.cia` with a **10-layer 3D HOME Menu banner and title audio** built straight from your own ISO, or download the `.3dsx` for Homebrew Launcher / Azahar.

### Recommended (Desktop Cooker GUI)
1. Download the `SparkingComet-Cooker-*` bundle for your OS (plus `3ds-SparkingComet-*-o3ds.3dsx` if using Homebrew Launcher / Azahar) from [Releases](https://github.com/Jaludex/3ds-SparkingComet/releases).
2. Extract the archive and launch `SparkingComet-Cooker`.
3. Select your USA `SLUS-21678` `.iso`, point the output folder to your 3DS SD card (or Azahar's `sdmc/`), keep **Build personalized 3D-banner .cia** enabled if desired, and run the full cook.

### Manual CLI (from Source)
1. Download `3ds-SparkingComet-*-o3ds.3dsx` from [Releases](https://github.com/Jaludex/3ds-SparkingComet/releases) (or build from source with `make 3ds`).
2. Clone this repository on your PC (to use `tools/cooker.py`) and point `SDMC` to your 3DS SD card (or Azahar's `sdmc` directory):

```bash
export ISO="path/to/bt3_usa.iso"
export SDMC="path/to/sdmc/3ds/SparkingComet"

# 1. Verify your USA SLUS-21678 ISO image
python3 tools/cooker.py verify-iso "$ISO"

# 2. Cook all 35 stages, 161 fighters, 44 3D props, simulation data, intro video, SFX, voices & BGM
python3 tools/cooker.py cook-all "$ISO" --out "$SDMC" --full-roster
```

3. Verify your SD card layout looks like this:

```text
sdmc:/
└── 3ds/
    ├── dspfirm.cdc
    ├── 3ds-SparkingComet.3dsx              (if using Homebrew Launcher / Azahar)
    └── SparkingComet/
        ├── stage_*.scstg / stage_*.sctex
        ├── fighter_*.scmdl / fighter_*.sctex
        ├── btlobj_*.scmdl / btlobj_*.sctex
        ├── sfx_*.scaud / bgm.scvpk / voices_en.scvpk
        ├── save/save.bin                   (created in-game)
        └── sim/
            ├── slus_data.scdb
            └── pzs3us1/*.bin
```

4. Launch **3ds-SparkingComet** from Homebrew Launcher, HOME Menu (`.cia`), or Azahar.

## Controls (Old 3DS Hybrid)

| Input | Action |
|---|---|
| **Circle Pad** | Move *(or D-Pad 1:1 PS2 directional)* |
| **D-Pad** | Move & directional combos *(1:1 PS2 D-Pad)* |
| **Y / X / A / B** | Melee / Ki Blast & Super / Guard / Dash *(rapid `A` mash in clashes; also skips intro)* |
| **L / R** | Charge Ki & Super modifier (`L2`) / Ascend (`R1`) |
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
