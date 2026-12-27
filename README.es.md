<p align="center">
  <img src="site/assets/logo-orb.png" alt="Logo de 3ds-SparkingComet" width="112" height="112">
</p>

<h1 align="center">3ds-SparkingComet</h1>

<p align="center"><i>Port y demake nativo de Dragon Ball Z: Budokai Tenkaichi 3 para Old Nintendo 3DS / 2DS.</i></p>

<p align="center">
  <a href="https://github.com/Jaludex/3ds-SparkingComet/actions/workflows/ci.yml"><img src="https://img.shields.io/github/actions/workflow/status/Jaludex/3ds-SparkingComet/ci.yml?branch=develop&style=for-the-badge&label=CI" alt="CI"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/Licencia-AGPL%20v3-blue?style=for-the-badge" alt="Licencia: AGPL v3"></a>
  <a href="https://github.com/Jaludex/3ds-SparkingComet/releases"><img src="https://img.shields.io/github/v/release/Jaludex/3ds-SparkingComet?include_prereleases&style=for-the-badge" alt="Releases"></a>
</p>

<p align="center">
  <a href="README.md">English</a> · <a href="README.es.md">Español</a> · <a href="CHANGELOG.md">Changelog</a> · <a href="docs/es/architecture.md">Arquitectura</a>
</p>

---

**3ds-SparkingComet** ejecuta *Dragon Ball Z: Budokai Tenkaichi 3* (USA) de forma nativa en la familia **Old Nintendo 3DS / 2DS**. Está construido sobre `BT3-Decompiled`, por lo que el motor de combate original corre directamente en el ARM11 de la 3DS junto a un renderer nativo PICA200/`citro3d`. **No** es un emulador.

> [!WARNING]
> **Falta testing en consola física.** Hasta ahora todo se ha desarrollado y verificado en el emulador **Azahar**; aún no se ha completado la validación en una Old Nintendo 3DS / 2DS real (ni las partidas `nwm:UDS` entre 2 consolas). Se agradecen mucho los reportes de quienes prueben en hardware físico.

> [!NOTE]
> **No se incluyen datos del juego.** Necesitas tu propia copia legal de la ISO de PlayStation 2 USA (`SLUS-21678`). El *cooker* offline en PC extrae y convierte todos los modelos 3D, texturas, tablas de simulación y audio directamente desde tu disco.

> [!IMPORTANT]
> Este proyecto **no** está afiliado ni respaldado por Bandai Namco Entertainment, Spike Chunsoft, Bird Studio / Shueisha ni Toei Animation.

Esta versión (`v0.2.2`) apunta a **30 FPS bloqueados** (`400×240` 2D mono) dentro del presupuesto de memoria de Old 3DS (`< 20 MiB` de heap de juego), con soporte para **1v1 y 5v5 Team Battle**, menús auténticos BT3 en doble pantalla, destrucción de props y cambio de planeta en combate, cel-shading + animaciones faciales, VFX OT, multijugador local inalámbrico `nwm:UDS`, reglas persistentes (`save.bin`), roster completo (**161 luchadores + 35 escenarios**, voces y BGM) y un **cooker visual autocontenido (`cook_gui.py`)** que también genera tu **`.cia` personalizado con banner 3D**.

## Qué necesitas

| | |
|---|---|
| **Consola** | Old 3DS, Old 3DS XL, 2DS o cualquier modelo New 3DS/2DS con [Luma3DS](https://github.com/LumaTeam/Luma3DS) (o el emulador **Azahar** para pruebas en PC). |
| **Juego** | Tu propia imagen de disco de *Dragon Ball Z: Budokai Tenkaichi 3*, versión USA (`SLUS-21678`, `.iso`). |
| **PC** | **Opción A (Recomendada):** Linux, Windows o macOS con el bundle autocontenido **SparkingComet-Cooker** (no requiere instalar Python ni devkitPro). **Opción B (CLI):** Python 3.10+ y `tex3ds` (incluido en [devkitPro](https://devkitpro.org/)) en tu `PATH`. |
| **Tarjeta SD** | Al menos **100 MB** libres para el slice curado (más para el roster completo de 161 luchadores / 35 escenarios y BGM). |
| **Audio** | El archivo `sdmc:/3ds/dspfirm.cdc`. Ejecuta la app homebrew **DSP1** una vez en tu 3DS para extraerlo (o cópialo en la carpeta `sdmc/3ds/` de Azahar). |

## Cómo instalar

> [!TIP]
> **Ya no se publican archivos `.cia` precompilados en GitHub Releases.** Usa el bundle **SparkingComet-Cooker** para generar un `.cia` personalizado con **banner 3D de 10 capas y audio del título** extraídos directamente de tu propia ISO, o descarga el `.3dsx` para Homebrew Launcher / Azahar.

### Recomendado (Cooker GUI de escritorio)
1. Descarga el bundle `SparkingComet-Cooker-0.2.2-*` de tu SO (y `3ds-SparkingComet-0.2.2-o3ds.3dsx` si usas Homebrew Launcher / Azahar) desde [Releases](https://github.com/Jaludex/3ds-SparkingComet/releases).
2. Descomprime el archivo y abre `SparkingComet-Cooker`.
3. Selecciona tu ISO USA `SLUS-21678`, elige la carpeta de destino en tu SD (o `sdmc/` de Azahar), selecciona **Curated** o **Full Roster** y ejecuta el cocinado (también genera tu `.cia` con banner 3D para instalar con FBI).

### CLI manual (desde código fuente)
1. Descarga `3ds-SparkingComet-0.2.2-o3ds.3dsx` desde [Releases](https://github.com/Jaludex/3ds-SparkingComet/releases).
2. Clona este repositorio en tu PC (para usar `tools/cooker.py`) y apunta `SDMC` a tu tarjeta SD de 3DS (o a la carpeta `sdmc` de Azahar):

```bash
export ISO="ruta/a/bt3_usa.iso"
export SDMC="ruta/a/sdmc/3ds/SparkingComet"

# 1. Verificar tu imagen ISO USA SLUS-21678
python3 tools/cooker.py verify-iso "$ISO"

# 2. Cocinar escenarios y luchadores 3D (7 escenarios + 17 luchadores con presupuesto VRAM de Old 3DS)
python3 tools/cooker.py cook-roster "$ISO" --out "$SDMC"

# 3. Cocinar datos de simulación de combate (slus_data.scdb + archivos AFS necesarios)
python3 tools/cooker.py cook-sim-slice --iso "$ISO" --out "$SDMC/sim" --stage 0 --chara0 0 --chara1 1

# 4. Cocinar bancos reales de SFX de combate y escenario a PCM16 (.scaud)
python3 tools/cooker.py cook-audio "$SDMC/sim/pzs3us1/00329.bin" --out "$SDMC/sfx_common.scaud" --highpass-hz 120
python3 tools/cooker.py cook-audio "$SDMC/sim/pzs3us1/00333.bin" --out "$SDMC/sfx_stage_00.scaud" --highpass-hz 120
```

> [!TIP]
> Para una prueba rápida de un solo escenario, reemplaza el paso 2 por `python3 tools/cooker.py cook-slice "$ISO" --out "$SDMC" --stage 0 --fighters 0,1,2`. Pasa `--stage 8` en el paso 3 para añadir la simulación de la **Habitación del Tiempo**, y cocina los bancos de voz `003033.bin`..`003035.bin` como `sfx_voice_000.scaud`..`sfx_voice_002.scaud`.

3. Comprueba que la estructura en tu SD quede así:

```text
sdmc:/
└── 3ds/
    ├── dspfirm.cdc
    ├── 3ds-SparkingComet-0.2.2-o3ds.3dsx   (si usas Homebrew Launcher / Azahar)
    └── SparkingComet/
        ├── stage_00.scstg  / stage_00.sctex
        ├── fighter_000.scmdl / fighter_000.sctex   (y 001, 002)
        ├── sfx_common.scaud / sfx_stage_00.scaud
        └── sim/
            ├── slus_data.scdb
            └── pzs3us1/*.bin
```

4. Abre **3ds-SparkingComet** desde Homebrew Launcher, Menú HOME (`.cia`) o Azahar. La pantalla inferior abrirá el selector nativo (`DSP: OK  SFX: OK` confirma que el audio está activo).

## Controles (Híbrido Old 3DS)

| Entrada | Acción |
|---|---|
| **Circle Pad** | Moverse |
| **Y / X / A / B** | Cuerpo a cuerpo / Ki y Súper / Guardia / Dash *(también salta la intro)* |
| **L / R** | Cargar Ki y modificador de Súper (`L2`) / Ascender (`R1`) |
| **Cruceta Arriba / Abajo / Izq-Der** | Fijar objetivo (`L1`) / Descender (`R2`) / Transformar (`R3`) |
| **Pad táctil inferior** | `TRANSFORM`, `SWITCH (5v5)`, `DESCEND`, `Z-SEARCH` |
| **START + SELECT** | Volver a revancha / menú |

## Compilación desde código fuente

Requiere [devkitPro](https://devkitpro.org/) (`devkitARM`, `libctru`, `citro3d`, `picasso`, `3dsxtool`, `smdhtool`) para compilar para 3DS, y opcionalmente `bannertool` + `makerom` para empaquetar `.cia`.

```bash
# Ejecutar tests de contrato en C (ASan + UBSan) y Python cooker (no requiere devkitPro)
make test

# Compilar ejecutable Homebrew para Old 3DS (.3dsx)
make 3ds

# Empaquetar CIA instalable
make cia
```

## Contribuir

Se agradecen contribuciones, pruebas en hardware físico Old 3DS y reportes de bugs. Lee [`CONTRIBUTING.md`](CONTRIBUTING.md) y [`TODO.md`](TODO.md) para ver las prioridades actuales, la política estricta de 0 warnings y el flujo GitFlow.

## Créditos y licencia

- El código original de este repositorio se distribuye bajo **GNU AGPL v3.0 only** ([`LICENSE`](LICENSE)).
- Los avisos de terceros (`BT3-Decompiled`, `devkitPro` / `libctru` / `citro3d`) figuran en [`THIRD_PARTY_LICENSES.md`](THIRD_PARTY_LICENSES.md).
- *Dragon Ball Z: Budokai Tenkaichi 3* es marca registrada de sus respectivos titulares. Este proyecto no está afiliado con ellos.
