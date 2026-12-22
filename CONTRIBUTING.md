# Contributing to `3ds-SparkingComet`

Thank you for helping bring *Dragon Ball Z: Budokai Tenkaichi 3* (`SLUS-21678`) combat to **Old Nintendo 3DS / 2DS**. Before opening a Pull Request, please read the rules below carefully.

---

## 1. Legal & Zero-Assets Policy (Strict)

- **Zero copyrighted disc bytes in Git:** Never commit ROMs, ISOs, `.afs`, `.pss`, `.adx`, `.irx`, cooked `.sc*` blobs (`.scdb`, `.scpk`, `.scmdl`, `.scstg`, `.sctex`, `.scaud`, `.scsim`), compiled binaries (`.3dsx`, `.cia`, `.elf`), `SLUS_216.78`, `DBZP.BIN`, or `tables.bin`.
- **1 MiB tracked-file limit:** GitHub Actions (`hygiene-check` in [`.github/workflows/ci.yml`](.github/workflows/ci.yml)) rejects forbidden filenames/extensions and any tracked file over `1 MiB`.
- **License (`AGPL-3.0-only`):** All original code in `src/`, `include/`, `tools/`, `tests/`, `docs/`, and `site/` is licensed under **GNU AGPL v3.0 only** ([`LICENSE`](LICENSE)). Imported combat-engine files under `third_party/bt3/` follow [`THIRD_PARTY_LICENSES.md`](THIRD_PARTY_LICENSES.md). By submitting a PR, you agree your contributions are licensed under `AGPL-3.0-only`.
- **Offline cooking only:** Users must supply their own legally dumped USA PS2 image (`SLUS-21678`) locally. Keep extracted/cooked files outside the repository (or under `.gitignore`d directories).

---

## 2. GitFlow & Pull Requests

- **Target branch:** Always branch from and open PRs against **`develop`**. Never commit directly or open PRs to `main` (`main` is reserved for tagged releases).
- **Branch naming:** `feature/<topic>`, `fix/<topic>`, `docs/<topic>`, or `hotfix/<topic>`.
- **Merge style:** Branches are integrated into `develop` with `git merge --no-ff`.
- **Commit format:** Use **Conventional Commits** in English (e.g., `feat(audio): add SCAD cooker and ndsp backend`, `fix(input): clamp Circle Pad deadzone`, `test(cooker): cover ETC1A4 header validation`).
- **Git hygiene:** Do not modify `CHANGELOG.md` in regular feature PRs, and keep `.agent/`, `build/`, IDE files, and cooker caches untracked.

---

## 3. Local Setup & Required Checks

Depending on the area you touch, install:
- **Cooker & tests:** Python 3.10+ (standard library only — do not add third-party PyPI dependencies), GCC/Clang with ASan + UBSan, and `gcc-multilib` (for `-m32` ILP32 tests).
- **3DS build:** [devkitPro](https://devkitpro.org/) with `devkitARM`, `libctru`, `citro3d`, `picasso`, `3dsxtool`, and `smdhtool` (plus `bannertool` + `makerom` for `.cia`).
- **Testing:** [Azahar](https://azahar-emu.org/) and/or a physical Old 3DS / 2DS console.

Run all applicable checks before pushing:

```bash
# Host C (ASan + UBSan) + VU0 + Python cooker contract tests
make test SANITIZE=1

# 32-bit ILP32 (-m32 -malign-double) BT3 combat core check
make test-i386 SANITIZE=1

# Old 3DS (.3dsx) + ARMv6K BT3 core link check (must have 0 warnings)
make -j$(nproc) 3ds check-bt3-arm bt3-headless-3ds

# Optional: verify your local USA ISO
python3 tools/cooker.py verify-iso path/to/SLUS-21678.iso
```

---

## 4. Coding Standards & Old 3DS Budgets

- **Language & warnings:** Original C code must compile as **C11** with `-Wall -Wextra -Werror` (**0 warnings**). Keep functions small, avoid duplicated logic, and document non-obvious *why* rather than *what*.
- **Engine boundary (`third_party/bt3/`):** Keep patches to imported GNU89 BT3 files minimal, gated under `#ifdef PORT`, and never import `DBZP.BIN`, PS2 menus, movies, or memory-card code.
- **ARMv6K binary contracts ([`include/sc_formats.h`](include/sc_formats.h)):** Little-endian, natural 4-byte alignment, explicit padding, **never `__attribute__((packed))`**, and always accompanied by a Python↔C round-trip test in [`tests/test_cooker.py`](tests/test_cooker.py) / [`tests/test_formats.c`](tests/test_formats.c).
- **Old 3DS hardware budgets:**
  - Application FCRAM: `64 MiB` total (game heap strictly `< 20 MiB`).
  - VRAM: `< 5.5 MiB` (cooked textures `ETC1`/`ETC1A4`, max `256×256`).
  - Display: `400×240` 2D mono top screen, **≥ 30 FPS** target.
- **Determinism (critical for Phase 5 `nwm:UDS` lockstep):** Never advance simulation state or timers inside `*_Draw` functions, and keep visual/audio RNG isolated from combat RNG.

---

## 5. Picking a Task & Avoiding Conflicts

- Pick self-contained tasks from [`TODO.md`](TODO.md) respecting the phase *kill gates*.
- Avoid editing shared core files (`Makefile`, `src/main_3ds.c`, `src/bt3_platform.c`, `third_party/bt3/`) in parallel without coordinating first on the issue/PR.
