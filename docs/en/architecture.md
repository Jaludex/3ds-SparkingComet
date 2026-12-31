# Architecture — 3ds-SparkingComet

This document records the core technical decisions, hardware budgets, binary contracts, and porting seams for running *Dragon Ball Z: Budokai Tenkaichi 3* (`SLUS-21678`) natively on **Old Nintendo 3DS / 2DS**.

---

## 1. Core Strategy (Approach A — Native Hybrid Port)

Instead of emulating the PlayStation 2 Graphics Synthesizer (GS) or Vector Units (VU1) at runtime—which already stresses a 4-core ARM Cortex-A9 PS Vita—`3ds-SparkingComet` splits the engine at a high-level seam:

1. **Authentic Engine & Menus (`third_party/bt3/`):** Compiles `src/battle/`, core `src/sys/` (`libbt3core.a`), and selective `src/menu/` screens (`libbt3menu.a`: Title, `DuelMenu`, `CharSel`, `TeamSel`, `Tour_Main`, `Ub_Main`, pause/results) from `BT3-Decompiled`. PS2 memory card flows are replaced by native atomic `save/save.bin` (`McFlow`), and the opening movie plays natively via `SCVD` (`ETC1` + `ndsp PCM16`).
2. **Native PICA200 Renderer (`citro3d`):** Replaces the PS2 VIF/VU1/GS draw modules (`obj_render`, `stg_model_draw`, `obj_shadow`, `gfx_ot`, `hud`) and menu GS sprites (`sc_menu_gfx`) at the scene level.
3. **Offline PC Asset Cooker (`tools/cooker.py`, Python 3 stdlib):** Reads the user's legally obtained USA `SLUS-21678` ISO, decodes AFS/BPE/VIF/CLUT/ADX data offline, and emits flat, 4-byte-aligned 3DS-ready binaries. **Zero copyrighted game assets or raw disc tables are stored in Git.**

---

## 2. ABI & Compiler Parity (PS2 EE vs Old 3DS ARMv6K vs Linux Host)

| Property | PS2 `ee-gcc 2.96` | Old 3DS `devkitARM` (ARMv6K) | Linux Headless (`-m32`, ILP32) |
|---|---|---|---|
| `sizeof(void *)` | 4 bytes | **4 bytes (1:1 match)** | **4 bytes (1:1 match)** |
| `sizeof(long)` | 8 bytes | 4 bytes (fix via `<stdint.h>`) | 4 bytes (fix via `<stdint.h>`) |
| Default `char` | signed | unsigned (pass `-fsigned-char`) | signed |
| Float alignment | 4 bytes | **Strict hardware VFP Data Abort** | Tolerant (checked via UBSan) |

### Mandatory Rules
- **ILP32 everywhere for BT3 core:** `Res_RelocateOffsets` patches 32-bit offsets into pointers in-place inside loaded buffers. Old 3DS matches naturally (`sizeof(void *) == 4`); Linux headless simulation tests MUST compile with `-m32` (on Fedora, install `glibc-devel.i686 libgcc.i686`).
- **Override `types.h`:** Replace PS2 `typedef long s64/u64` with `<stdint.h>` (`int64_t`/`uint64_t`), replace `u128` (`mode(TI)`) with a portable struct, and guard against `<3ds/types.h>` typedef collisions.
- **Isolated compiler flags in `Makefile`:**
  - Original code (`src/`, `tests/`): `-std=c11 -Wall -Wextra -Werror`.
  - Imported `third_party/bt3/`: add `-fno-strict-aliasing -fsigned-char -fno-delete-null-pointer-checks -fwrapv`.
- **Known original-game fixes required on import:**
  - Advance `EftTechEvtTask_Draw` combat timers in `Update` (not `Draw`).
  - Widen the 13 local `verts[3]` buffers passed to `ClipPoly_ClipPlane` to `[10]` to prevent ARM32 stack corruption.
  - Clamp `Mathf_Sqrt(x <= 0) -> 0` and `Vec3_Normalize((0,0,0)) -> (0,0,0,0)` to match PS2 FPU non-NaN behavior.
  - Separate simulation RNG from visual/HUD RNG to guarantee deterministic replays and lockstep netplay.

---

## 3. Old 3DS Memory & PICA200 Hardware Budgets

### 64 MiB FCRAM Contractual Budget (`.3dsx` and `.cia`)
`libctru` caps the default `malloc` heap at `24 MiB` (`HEAP_SPLIT_SIZE_CAP`), while PS2 `Heap_Create` allocates `27.24 MiB`. To stay inside **64 MiB** (so `.3dsx` works via `3dslink` without requiring Mode-3 reboots):

- **ELF + stacks + TLS:** `~5.5 MiB`
- **Standard heap (`24 MiB`):** Trimmed BT3 game heap (`≤ 20 MiB`) + port scratch (`~4 MiB`). Achieved by removing the `2 MiB` PS2 VIF DMA buffers, `3.8 MiB` MPEG-2 buffers, and moving raw VIF geometry + textures out of `res->stage` (`6.79 MiB` on PS2 → `< 600 KiB` simulation `.scsim`) and fighter models into offline cooked files.
- **Linear heap (`32 MiB`):** LCD framebuffers (`~1.1 MiB`), `citro3d` command buffer (`1.0 MiB`), cooked VBOs/IBOs + dynamic ring (`~8 MiB`), texture FCRAM spillover (`~6 MiB`), `ndsp` `PCM16` audio buffers (`~4 MiB`), leaving `~11–12 MiB` headroom.
- **Contingency:** `SystemMode: 80MB` in `.rsf` is reserved strictly as a `.cia`-only fallback if late-stage extremes demand it.

### 6 MiB VRAM Budget (Two 3 MiB Banks)
- **Top screen (`400×240`, 2D mono — stereoscopic 3D disabled in combat):** `RGBA8` (`375 KiB`) + `GPU_RB_DEPTH24_STENCIL8` (`375 KiB`).
- **Bottom screen (`320×240`, touch controls / HUD / console):** depthless (`depthFmt = -1`, `~300 KiB`).
- **Remaining `~4.9 MiB` VRAM:** Hot textures compressed offline via `tex3ds` to **`ETC1` (4 bpp)** / **`ETC1A4` (8 bpp)** (capped at `256×256`), with `RGBA4444`/`RGBA5551` reserved for crisp HUD/toon ramps and automatic fallback from `C3D_TexInitVRAM()` to `C3D_TexInit()` in `linearAlloc`. Menu sprites use a dedicated `sc_menu_gfx` VRAM/FCRAM cache that is freed 100% before loading combat assets.
- **Optional N3DS High Visuals:** Inverted-hull anime ink outlines on fighters are disabled on Old 3DS (`Performance` mode) and toggleable on New 3DS (`High Visuals` mode), persisted in `save/save.bin`.

### PICA200 Constraints & BT3 Visual Adaptations
- **2-bone fighter skinning fits easily:** `obj_render.c` transforms each fighter part with only 2 bone matrices (`mtxA`, `mtxB`) + offsets (`ofsA`, `ofsB`) — ~16 `fvec4` uniforms out of PICA200's 96-register limit.
- **No Z-buffer texture reads:** BT3's PS2 post-processing (Z-byte outline, depth tint, pan blur, multi-pass glow) is replaced with PICA200-native techniques: 1-pass toon ramp sampling (`TexUnit1`), optional inverted-hull backface outlines on the 2 fighters only, TEV tinting (`C3D_TexEnvColor` replacing `ObjDraw_AddClutPass`), and TEV distance fog.
- **Hardware traps (always verify milestones on physical Old 3DS, not only Azahar):**
  - Every `.v.pica` shader must write all declared output components on every path.
  - Always use `GPU_RB_DEPTH24_STENCIL8` (never W-buffer or `DEPTH16`); keep clip depth `< 1.0`; fold depth bias into the vertex shader instead of `C3D_DepthMap`.
  - Max `u16` indices (`≤ 65535` vertices per submesh); call `GSPGPU_FlushDataCache` / `DSP_FlushDataCache` after CPU writes to `linearAlloc`; use `64 KiB` `setvbuf` on `sdmc:` files; never `fwrite()` from VRAM; never free a bound `shaderProgram_s`.

---

## 4. Offline Cooker Binary Contracts (`include/sc_formats.h`)

All cooked files are **little-endian**, **naturally 4-byte aligned**, **never `__attribute__((packed))`**, and begin with a 16-byte `ScHeader` (`magic`, `version`, `flags`, `payload_size`, `crc32`):

| Magic | Purpose |
|---|---|
| `SCPK` | Global `file_id` index mapping BT3 AFS IDs (`PZS3US{0,1,2}.AFS`) to cooked files |
| `SCMD` | Fighter & auxiliary `BTL_FILE_OBJECT` 2-bone skinned submeshes + seams (`u16` triangle lists, 24 B vertices) |
| `SCST` | Stage geometry grouped by `StgMModel.grp[0..6]`, sorted `Opaque → AlphaTest → Blend` |
| `SCTX` | PICA200 swizzled `ETC1`/`ETC1A4`/`RGBA4444` texture packs |
| `SCDB` | Relocated `SLUS_216.78` `.data`/`.rodata` tables extracted from user ISO (0 bytes in Git) |
| `SCAD` | Offline-decoded `PCM16` (`22050 Hz`) SFX banks & voice caches for `ndsp` |
| `SCVP` | Indexed streaming `CRI ADX` packs (`bgm.scvpk`, `voices_en.scvpk`) decoded live on `ndsp` worker |
| `SCVD` | Native `ETC1` + `PCM16` intro video container (`opening.scvd`) |

---

## 5. Local Wireless Multiplayer (`nwm:UDS`)

- **Zero extra GPU cost:** Unlike PS2 split-screen, each 3DS renders only its own fighter's camera.
- **30 Hz delay-based lockstep (not rollback):** Exchanges 12 bytes/frame (`{buttons, stickX, stickY, frame_seq, state_hash}`) over asynchronous `nwm:UDS` into BT3's native 8-entry fighter input ring (`chr+0x8C0`, 2–4 frame fixed buffer). Rollback is explicitly out of scope for Old 3DS ARM11 268 MHz.
