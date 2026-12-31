# Third-Party Licenses & Legal Notices

`3ds-SparkingComet`'s original code (3DS backend, PICA200 renderer, offline cooker, shaders, tests, documentation, and static site) is licensed under the **GNU Affero General Public License v3.0 only (`AGPL-3.0-only`)** — see [`LICENSE`](LICENSE).

## Third-Party Components & Reference Projects

| Project / Library | License | Scope & Notes |
|---|---|---|
| [`z3xox/BT3-Decompiled`](https://github.com/z3xox/BT3-Decompiled) | **CC0 1.0 Universal** | Matching C decompilation of *Dragon Ball Z: Budokai Tenkaichi 3* (PS2 USA, `SLUS-21678`). Imported vanilla PS2 menu modules (`third_party/bt3/src/menu/{progress,title,duel,duel_menu,char_select,item_panel,item_help,dialog}.c`, `third_party/bt3/include/menu/`, `third_party/bt3/include/sys/dialog.h`) are licensed under CC0 1.0. CC0 covers the reconstruction work, symbol names, documentation, and scripts — not the underlying game IP. |
| [`z3xox/Tenkaichi3Decomp`](https://github.com/z3xox/Tenkaichi3Decomp) | **AGPL-3.0-only** | Reference native PC port (MIT up to commit `06e4671`, AGPL-3.0-only thereafter). Imported files under `third_party/bt3/src/{sys,battle}/`, `third_party/bt3/include/`, `third_party/bt3/port/` (portable VU0 softfloat math + `mathf_pc.c`), and `third_party/bt3/data/` (value-free `.space`/`.zero`/`.long` skeleton table shapes with zero copyrighted disc bytes and zero `DBZP.BIN`/menu/movie/memcard code) remain under AGPL-3.0-only. |
| [`libctru`](https://github.com/devkitPro/libctru) & [`citro3d`](https://github.com/devkitPro/citro3d) (devkitPro) | **zlib License** | Nintendo 3DS system and PICA200 graphics libraries linked into `.3dsx` / `.cia` builds. |
| `pycgfx` (`third_party/pycgfx/`) | **MIT License** | Copyright (c) 2025 Floogle. Vendored Python CGFX/BMD builder used by `tools/cook_cia.py` to generate 3D HOME Menu `.cia` banners offline and packaged by `tools/package_cooker.py`. |
| `FFmpeg` (via `imageio-ffmpeg`) | **LGPL v2.1+ / GPL v2+** | Static `ffmpeg` binary packaged into desktop `SparkingComet-Cooker` release bundles (`tools/package_cooker.py`) to decode PS2 `.PSS`/`.ADX` intro video into `intro.scvid` offline. |
| `newlib` & `libgcc` (`devkitARM`) | **Permissive (BSD / Red Hat / PD)** + **GCC Runtime Library Exception 3.1** | C standard library and compiler runtime linked into 3DS executables. |
| Python 3 Standard Library | **PSF License** | Used exclusively by the offline host asset cooker (`tools/cooker.py`). |

> **Original UI Assets:** `assets/buttons_3ds/*.png` are original Old 3DS button-prompt sprites created for this repository (commit `8f69cc8`) and distributed under `AGPL-3.0-only`.

## Intellectual Property & Zero-Assets Policy

This repository contains **no copyrighted game assets, ROMs, ISOs, audio, models, textures, or raw disc data tables**. All rights to *Dragon Ball Z: Budokai Tenkaichi 3* and its characters belong to their respective rights holders (Bandai Namco Entertainment, Spike Chunsoft, Bird Studio / Shueisha, Toei Animation). Users must supply their own legally obtained USA PlayStation 2 disc image (`SLUS-21678`) to run the offline cooker locally.
