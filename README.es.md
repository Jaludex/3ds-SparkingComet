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

**3ds-SparkingComet** ejecuta *Dragon Ball Z: Budokai Tenkaichi 3* (USA) de forma nativa en la familia **Old Nintendo 3DS / 2DS**. Construido sobre `BT3-Decompiled`, porta el motor de combate original, menús y modos de juego auténticos en doble pantalla y el video intro directamente al ARM11 de la 3DS junto a un renderer nativo PICA200/`citro3d`. **No** es un emulador.

> [!NOTE]
> **Estado en hardware:** El combate individual, el streaming de roster completo, todos los modos de juego y el **Duelo 1v1 `nwm:UDS` entre 2 consolas** ya están verificados en **Old 3DS física** (`29.7 FPS` promedio, 0 crashes) y **New 3DS XL** (velocidad completa). El torneo UDS entre 2 consolas sigue pendiente de verificación en hardware.

> [!NOTE]
> **No se incluyen datos del juego.** Necesitas tu propia copia legal de la ISO de PlayStation 2 USA (`SLUS-21678`). El *cooker* offline en PC extrae y convierte todos los modelos 3D, texturas, tablas de simulación, video y audio directamente desde tu disco.

> [!IMPORTANT]
> Este proyecto **no** está afiliado ni respaldado por Bandai Namco Entertainment, Spike Chunsoft, Bird Studio / Shueisha ni Toei Animation.

**`v0.3.0`** (**30 FPS bloqueados**, `400×240` 2D mono, `< 20 MiB` de heap de juego) incluye todos los modos de BT3 — **Dragon History (Historia)**, **Duelo 1v1 y 5v5 Team Battle**, **World Tournament (*Tenkaichi Budokai*)**, **Ultimate Battle (*Mission 100*, *Sim Dragon*, *Survival*, *UBZ*)**, **Ultimate Training**, **Evolution Z y Tienda**, **Data Center y Repeticiones**, **Character Reference (Visor 3D)**, **Opciones** y **Esferas del Dragón / Shenron 3D** (con desbloqueos auténticos + Código Konami) — además de **Opening y Ending Movies (`SCVD`)**, boot de 6 logos y Attract Demo, menús auténticos BT3 en doble pantalla, destrucción de props y cambio de planeta en combate, cel-shading + animaciones faciales + accesorios translúcidos + sombras de suelo, **44 props 3D auxiliares de ataques (`BTL_FILE_OBJECT`)**, VFX OT, selector **Performance (O3DS) / High Visuals (N3DS)**, multijugador local inalámbrico `nwm:UDS` con `CharSel`/`StageSel` auténticos, guardado persistente `save/save.bin` y repeticiones (`McFlow`), roster completo (**161 luchadores, 188 trajes, 35 escenarios, 16,495 voces ADX y 84 BGM**) y un **cooker visual autocontenido (`cook_gui.py`)** que también genera tu **`.cia` personalizado con banner 3D**.

## Capturas de pantalla

<table>
  <tr>
    <td align="center"><img src="docs/screenshots/01-super-kamehameha.png" alt="Super Kamehameha en Planeta Namek" width="400"></td>
    <td align="center"><img src="docs/screenshots/02-frieza-beam.png" alt="Rayo de Freezer impactando a SSJ Goku" width="400"></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/screenshots/03-dragon-fist.png" alt="Golpe del Dragón 3D de SSJ3 Goku" width="400"></td>
    <td align="center"><img src="docs/screenshots/04-character-select.png" alt="Selección de personajes auténtica de BT3" width="400"></td>
  </tr>
</table>

<p align="center">
  <img src="docs/screenshots/05-combat-pad-bottom.png" alt="Pad táctil inferior durante combate" width="320">
</p>

## Qué necesitas

| | |
|---|---|
| **Consola** | Old 3DS, Old 3DS XL, 2DS o cualquier modelo New 3DS/2DS con [Luma3DS](https://github.com/LumaTeam/Luma3DS) (o el emulador **Azahar** para pruebas en PC). |
| **Juego** | Tu propia imagen de disco de *Dragon Ball Z: Budokai Tenkaichi 3*, versión USA (`SLUS-21678`, `.iso`). |
| **PC** | **Opción A (Recomendada):** Linux, Windows o macOS con el bundle autocontenido **SparkingComet-Cooker** (no requiere instalar Python ni devkitPro). **Opción B (CLI):** Python 3.10+ y `tex3ds` (incluido en [devkitPro](https://devkitpro.org/)) en tu `PATH`. |
| **Tarjeta SD** | Al menos **2.1 GiB** libres para el pack completo de BT3 (35 escenarios, 161 luchadores, 44 props 3D, video intro, voces y BGM). |
| **Audio** | El archivo `sdmc:/3ds/dspfirm.cdc`. Ejecuta la app homebrew **DSP1** una vez en tu 3DS para extraerlo (o cópialo en la carpeta `sdmc/3ds/` de Azahar). |

## Cómo instalar

> [!TIP]
> **Ya no se publican archivos `.cia` precompilados en GitHub Releases.** Usa el bundle **SparkingComet-Cooker** para generar un `.cia` personalizado con **banner 3D de 10 capas y audio del título** extraídos directamente de tu propia ISO, o descarga el `.3dsx` para Homebrew Launcher / Azahar.

### Recomendado (Cooker GUI de escritorio)
1. Descarga el bundle `SparkingComet-Cooker-*` de tu SO (y `3ds-SparkingComet-*-o3ds.3dsx` si usas Homebrew Launcher / Azahar) desde [Releases](https://github.com/Jaludex/3ds-SparkingComet/releases).
2. Descomprime el archivo y abre `SparkingComet-Cooker`.
3. Selecciona tu ISO USA `SLUS-21678`, elige la carpeta de destino en tu SD (o `sdmc/` de Azahar), deja marcada la opción de generar tu `.cia` con banner 3D si la deseas y ejecuta el cocinado completo.

### CLI manual (desde código fuente)
1. Descarga `3ds-SparkingComet-*-o3ds.3dsx` desde [Releases](https://github.com/Jaludex/3ds-SparkingComet/releases) (o compila desde código fuente con `make 3ds`).
2. Clona este repositorio en tu PC (para usar `tools/cooker.py`) y apunta `SDMC` a tu tarjeta SD de 3DS (o a la carpeta `sdmc` de Azahar):

```bash
export ISO="ruta/a/bt3_usa.iso"
export SDMC="ruta/a/sdmc/3ds/SparkingComet"

# 1. Verificar tu imagen ISO USA SLUS-21678
python3 tools/cooker.py verify-iso "$ISO"

# 2. Cocinar los 35 escenarios, 161 luchadores, 44 props 3D, simulación, video intro, SFX, voces y BGM
python3 tools/cooker.py cook-all "$ISO" --out "$SDMC" --full-roster
```

3. Comprueba que la estructura en tu SD quede así:

```text
sdmc:/
└── 3ds/
    ├── dspfirm.cdc
    ├── 3ds-SparkingComet.3dsx              (si usas Homebrew Launcher / Azahar)
    └── SparkingComet/
        ├── stage_*.scstg / stage_*.sctex
        ├── fighter_*.scmdl / fighter_*.sctex
        ├── btlobj_*.scmdl / btlobj_*.sctex
        ├── sfx_*.scaud / bgm.scvpk / voices_en.scvpk
        ├── save/save.bin                   (creado dentro del juego)
        └── sim/
            ├── slus_data.scdb
            └── pzs3us1/*.bin
```

4. Abre **3ds-SparkingComet** desde Homebrew Launcher, Menú HOME (`.cia`) o Azahar.

## Controles (Híbrido Old 3DS)

| Entrada | Acción |
|---|---|
| **Circle Pad** | Moverse *(o Cruceta 1:1 PS2)* |
| **Cruceta (D-Pad)** | Moverse y combos direccionales *(1:1 PS2)* |
| **Y / X / A / B** | Cuerpo a cuerpo / Ki y Súper / Guardia / Dash *(machaque rápido de `A` en choques; también salta la intro)* |
| **L / R** | Cargar Ki y modificador de Súper (`L2`) / Ascender (`R1`) |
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
