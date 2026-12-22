<div align="center">

# 3ds-SparkingComet

**Port/demake nativo para Old Nintendo 3DS del motor de combate de *Dragon Ball Z: Budokai Tenkaichi 3*, basado en `BT3-Decompiled`.**

[![CI](https://github.com/Jaludex/3ds-SparkingComet/actions/workflows/ci.yml/badge.svg)](https://github.com/Jaludex/3ds-SparkingComet/actions/workflows/ci.yml)
[![Licencia: AGPL v3](https://img.shields.io/badge/License-AGPL%20v3-blue.svg)](LICENSE)
[![Releases](https://img.shields.io/github/v/release/Jaludex/3ds-SparkingComet?include_prereleases)](https://github.com/Jaludex/3ds-SparkingComet/releases)

[English](README.md) · [Español](README.es.md) · [Arquitectura](docs/es/architecture.md)

</div>

---

## Estado actual

**Arranque inicial (aún no jugable).** Los entregables actuales compilan con cero warnings:
- Aplicación mínima PICA200/`citro3d` para Old 3DS (`.3dsx` y `.cia`) que valida pantalla superior 2D mono (`GPU_RB_DEPTH24_STENCIL8`) y consola inferior sin buffer de profundidad.
- Contrato binario versionado seguro para ARMv6K (`include/sc_formats.h`), verificado entre Python y C bajo ASan + UBSan.
- Verificador offline de ISO USA `SLUS-21678` (`tools/cooker.py verify-iso`).

Consulta [`TODO.md`](TODO.md) para la hoja de ruta por hitos y [`docs/es/architecture.md`](docs/es/architecture.md) para el diseño técnico y presupuestos de hardware.

## Objetivos

- Apuntar a **Old Nintendo 3DS / 2DS** (`64 MiB` FCRAM de aplicación, `6 MiB` VRAM, ARM11 268 MHz, `400×240` 2D mono a **30 FPS**).
- Reutilizar el motor de combate original (`src/battle/` + `src/sys/`) de `BT3-Decompiled` junto a un renderer nativo PICA200/`citro3d` y un *cooker* offline en PC (texturas `ETC1`/`ETC1A4`, mallas trianguladas `u16`, audio `PCM16`).
- Primero combate 1v1 jugable contra CPU; en una etapa posterior, multijugador local inalámbrico (`nwm:UDS` con *lockstep* determinista a 30 Hz).

## Requisitos

- **Compilación 3DS:** [devkitPro](https://devkitpro.org/) con `devkitARM`, `libctru`, `citro3d`, `picasso`, `3dsxtool` y `smdhtool`.
- **Empaquetado `.cia` (opcional):** `bannertool` y `makerom` en `PATH`.
- **Tests en host y cooker:** GCC (o Clang) con soporte ASan/UBSan y Python 3.10+ (solo biblioteca estándar).
- **Datos del juego (para cocinar assets):** Tu propia copia legal de la imagen de disco PlayStation 2 USA de *Dragon Ball Z: Budokai Tenkaichi 3* (`SLUS-21678`).

## Compilación y pruebas

```bash
# Ejecutar tests de contrato en C (ASan + UBSan) y Python cooker (no requiere devkitPro)
make test

# Compilar ejecutable Homebrew para Old 3DS (.3dsx)
make 3ds

# Empaquetar CIA instalable (requiere bannertool + makerom en PATH)
make cia

# Verificar una imagen ISO USA SLUS-21678 legal
python3 tools/cooker.py verify-iso ruta/a/bt3_usa.iso
```

Los binarios se generan en `build/3ds/` (`3ds-SparkingComet.3dsx` y `3ds-SparkingComet.cia`).

## Aviso legal y licencia

- El código original de este repositorio se distribuye bajo **GNU AGPL v3.0 only** ([`LICENSE`](LICENSE)). Los avisos de terceros se encuentran en [`THIRD_PARTY_LICENSES.md`](THIRD_PARTY_LICENSES.md).
- Este proyecto **no está afiliado ni respaldado por** Bandai Namco Entertainment, Spike Chunsoft, Bird Studio / Shueisha ni Toei Animation. **No se distribuyen assets, ROMs ni datos del disco original.**
