# Arquitectura — 3ds-SparkingComet

Este documento registra las decisiones técnicas, presupuestos de hardware, contratos binarios y puntos de corte para ejecutar *Dragon Ball Z: Budokai Tenkaichi 3* (`SLUS-21678`) de forma nativa en **Old Nintendo 3DS / 2DS**.

---

## 1. Estrategia principal (Enfoque A — Port híbrido nativo)

En lugar de emular el Graphics Synthesizer (GS) o las Vector Units (VU1) de PlayStation 2 en tiempo real —algo que ya exige resolución dinámica y 4 núcleos Cortex-A9 en PS Vita—, `3ds-SparkingComet` separa el motor a alto nivel:

1. **Motor y menús auténticos (`third_party/bt3/`):** Compila `src/battle/`, el núcleo de `src/sys/` (`libbt3core.a`) y pantallas selectivas de `src/menu/` (`libbt3menu.a`: Title, `DuelMenu`, `CharSel`, `TeamSel`, `Tour_Main`, `Ub_Main`, pausa/resultados) de `BT3-Decompiled`. La Memory Card de PS2 se reemplaza por guardado atómico `save/save.bin` (`McFlow`), y el video intro se reproduce de forma nativa con `SCVD` (`ETC1` + `ndsp PCM16`).
2. **Renderer PICA200 nativo (`citro3d`):** Sustituye los módulos gráficos ligados a VIF/VU1/GS (`obj_render`, `stg_model_draw`, `obj_shadow`, `gfx_ot`, `hud`) y sprites de menú (`sc_menu_gfx`) a nivel de escena.
3. **Cooker offline en PC (`tools/cooker.py`, Python 3 stdlib):** Lee la ISO legal USA `SLUS-21678` del usuario, decodifica AFS/BPE/VIF/CLUT/ADX offline y genera binarios planos alineados a 4 bytes listos para 3DS. **Cero assets ni tablas crudas del disco entran en Git.**

---

## 2. Paridad de ABI y compilador (PS2 EE vs Old 3DS ARMv6K vs Linux)

| Propiedad | PS2 `ee-gcc 2.96` | Old 3DS `devkitARM` (ARMv6K) | Linux Headless (`-m32`, ILP32) |
|---|---|---|---|
| `sizeof(void *)` | 4 bytes | **4 bytes (coincidencia 1:1)** | **4 bytes (coincidencia 1:1)** |
| `sizeof(long)` | 8 bytes | 4 bytes (corregir con `<stdint.h>`) | 4 bytes (corregir con `<stdint.h>`) |
| `char` por defecto | signed | unsigned (pasar `-fsigned-char`) | signed |
| Alineación `float` | 4 bytes | **Data Abort VFP estricto en hardware** | Tolerante (verificado con UBSan) |

### Reglas obligatorias
- **ILP32 en todo el core BT3:** `Res_RelocateOffsets` parchea offsets de 32 bits a punteros *in-place* dentro de los buffers cargados. En Old 3DS coincide de forma nativa (`sizeof(void *) == 4`); los tests headless en Linux deben compilarse en `-m32` (en Fedora: `glibc-devel.i686 libgcc.i686`).
- **Reemplazo de `types.h`:** Cambiar `typedef long s64/u64` por `<stdint.h>` (`int64_t`/`uint64_t`), sustituir `u128` (`mode(TI)`) por un `struct` portable y evitar colisiones de `typedef` con `<3ds/types.h>`.
- **Flags aislados en `Makefile`:**
  - Código propio (`src/`, `tests/`): `-std=c11 -Wall -Wextra -Werror`.
  - Código importado `third_party/bt3/`: añadir `-fno-strict-aliasing -fsigned-char -fno-delete-null-pointer-checks -fwrapv`.
- **Correcciones obligatorias de bugs originales al importar:**
  - Mover el avance de timers de combate de `EftTechEvtTask_Draw` hacia `Update`.
  - Ampliar a `[10]` los 13 arrays locales `verts[3]` pasados a `ClipPoly_ClipPlane` para evitar corrupción de pila en ARM32.
  - Hacer clamp en `Mathf_Sqrt(x <= 0) -> 0` y `Vec3_Normalize((0,0,0)) -> (0,0,0,0)` para reproducir la FPU sin `NaN` de PS2.
  - Separar el RNG de simulación del RNG visual/HUD para garantizar determinismo en replays y multijugador local.

---

## 3. Presupuestos de memoria Old 3DS y reglas PICA200

### Presupuesto contractual de 64 MiB FCRAM (`.3dsx` y `.cia`)
`libctru` limita el heap estándar (`malloc`) a `24 MiB` (`HEAP_SPLIT_SIZE_CAP`), mientras que `Heap_Create` en PS2 pide `27.24 MiB`. Para caber en **64 MiB** (y que `.3dsx` funcione rápido vía `3dslink` sin reinicios Mode-3):

- **ELF + stacks + TLS:** `~5.5 MiB`
- **Heap estándar (`24 MiB`):** Heap de BT3 recortado (`≤ 20 MiB`) + trabajo del port (`~4 MiB`), logrado al eliminar `2 MiB` de buffers DMA VIF1, `3.8 MiB` de buffers MPEG-2 y sacar la geometría VIF y texturas de `res->stage` (`6.79 MiB` en PS2 → `< 600 KiB` en `.scsim`) y de los modelos al cooker offline.
- **Heap lineal (`32 MiB`):** Framebuffers LCD (`~1.1 MiB`), command buffer `citro3d` (`1.0 MiB`), VBOs/IBOs cocinados + ring dinámico (`~8 MiB`), spillover de texturas (`~6 MiB`) y buffers `PCM16` de `ndsp` (`~4 MiB`), dejando `~11–12 MiB` de holgura.
- **Contingencia:** `SystemMode: 80MB` en `.rsf` queda reservado únicamente como plan B para `.cia` si un caso extremo tardío lo exigiera.

### Presupuesto de 6 MiB VRAM (dos bancos de 3 MiB)
- **Pantalla superior (`400×240`, 2D mono — 3D estereoscópico desactivado en combate):** `RGBA8` (`375 KiB`) + `GPU_RB_DEPTH24_STENCIL8` (`375 KiB`).
- **Pantalla inferior (`320×240`, controles táctiles / HUD / consola):** sin depth buffer (`depthFmt = -1`, `~300 KiB`).
- **`~4.9 MiB` restantes de VRAM:** Texturas activas pre-comprimidas con `tex3ds` a **`ETC1` (4 bpp)** / **`ETC1A4` (8 bpp)** (tope `256×256`), reservando `RGBA4444`/`RGBA5551` para HUD/rampas toon y con fallback automático `C3D_TexInitVRAM()` → `C3D_TexInit()` en `linearAlloc`. Los sprites de menú usan su propia caché `sc_menu_gfx` (VRAM/FCRAM), liberada al 100% antes de cargar combate.
- **High Visuals opcional en N3DS:** El outline *inverted-hull* en luchadores se desactiva en Old 3DS (`Performance`) y es activable en New 3DS (`High Visuals`), persistido en `save/save.bin`.

### Adaptaciones visuales y trampas PICA200
- **Skinning de 2 huesos cabe holgado:** `obj_render.c` transforma cada parte de luchador con solo 2 matrices (`mtxA`, `mtxB`) + offsets (`ofsA`, `ofsB`) — ~16 uniformes `fvec4` frente al techo de 96 del PICA200.
- **Sin lectura de Z-buffer como textura:** El post-procesado PS2 (outline por byte Z, depth tint, pan blur, glow multipase) se sustituye por técnicas nativas: muestreo de rampa toon en 1 pasada (`TexUnit1`), *inverted-hull* opcional solo en los 2 luchadores, tinte TEV (`C3D_TexEnvColor` en lugar de `ObjDraw_AddClutPass`) y niebla TEV.
- **Trampas de hardware (verificar cada hito en Old 3DS físico, no solo Azahar):**
  - Todo shader `.v.pica` debe escribir todos los componentes de salida declarados en cada rama.
  - Usar siempre `GPU_RB_DEPTH24_STENCIL8` (nunca W-buffer ni `DEPTH16`); mantener profundidad de clip `< 1.0`; plegar el depth bias en el vertex shader en vez de depender de `C3D_DepthMap`.
  - Índices máximos `u16` (`≤ 65535` vértices por submalla); llamar `GSPGPU_FlushDataCache` / `DSP_FlushDataCache` tras escribir en `linearAlloc`; usar `setvbuf` de `64 KiB` en archivos `sdmc:`; nunca `fwrite()` desde VRAM; nunca liberar un `shaderProgram_s` aún enlazado.

---

## 4. Contratos binarios del Cooker (`include/sc_formats.h`)

Todos los archivos cocinados son **little-endian**, con **alineación natural de 4 bytes**, **nunca `__attribute__((packed))`**, y comienzan con un `ScHeader` de 16 bytes (`magic`, `version`, `flags`, `payload_size`, `crc32`):

| Magic | Propósito |
|---|---|
| `SCPK` | Índice global por `file_id` mapeando IDs AFS (`PZS3US{0,1,2}.AFS`) a archivos cocinados |
| `SCMD` | Submallas de luchador y props `BTL_FILE_OBJECT` (skinning 2 huesos, listas `u16`, vértices de 24 B) |
| `SCST` | Geometría de escenario agrupada por `StgMModel.grp[0..6]`, ordenada `Opaque → AlphaTest → Blend` |
| `SCTX` | Paquetes de texturas PICA200 (`ETC1`/`ETC1A4`/`RGBA4444`) |
| `SCDB` | Tablas `.data`/`.rodata` relocalizadas de `SLUS_216.78` extraídas del ISO del usuario (0 bytes en Git) |
| `SCAD` | Bancos SFX y cachés de voz decodificados offline a `PCM16` (`22050 Hz`) para `ndsp` |
| `SCVP` | Packs indexados de streaming `CRI ADX` (`bgm.scvpk`, `voices_en.scvpk`) decodificados en vivo por worker `ndsp` |
| `SCVD` | Contenedor nativo de video intro `ETC1` + `PCM16` (`opening.scvd`) |

---

## 5. Multijugador local inalámbrico (`nwm:UDS`)

- **Cero coste extra de GPU:** A diferencia de la pantalla dividida en PS2, cada 3DS renderiza solo la cámara de su propio luchador.
- **Lockstep determinista a 30 Hz (sin rollback):** Intercambia 12 bytes/frame (`{buttons, stickX, stickY, frame_seq, state_hash}`) vía `nwm:UDS` asíncrono hacia el ring buffer nativo de 8 entradas (`chr+0x8C0`, delay fijo de 2–4 frames). Rollback queda descartado en el ARM11 268 MHz de Old 3DS.
