# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added
- Initial project scaffold with C11 single-`Makefile` build targeting Old 3DS (`.3dsx` and `.cia`) and Linux host tests (`ASan` + `UBSan`).
- Minimal `citro3d`/PICA200 bring-up application (2D mono `400×240` top screen with `GPU_RB_DEPTH24_STENCIL8` and depthless bottom status console).
- Versioned 16-byte ARMv6K-safe binary contract (`include/sc_formats.h`) with CRC32 validation and Python↔C round-trip unit tests.
- Offline USA `SLUS-21678` ISO verifier CLI (`tools/cooker.py verify-iso`).
- Bilingual documentation (`README.md`, `README.es.md`, `docs/en/architecture.md`, `docs/es/architecture.md`), static landing page (`site/`), `AGPL-3.0-only` licensing, and GitHub Actions workflows (`ci.yml`, `release.yml`).
