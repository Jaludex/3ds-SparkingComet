# 3ds-SparkingComet — Single C11 Makefile (Old 3DS .3dsx/.cia + Linux host tests)

TARGET      := 3ds-SparkingComet
APP_TITLE   := SparkingComet
APP_DESC    := Native Old 3DS port of DBZ: Budokai Tenkaichi 3
APP_AUTHOR  := Jaludex
APP_VERSION ?= 0.3.0-DEV

BUILD_3DS   := build/3ds
BUILD_HOST  := build/host

# ---- Toolchain paths (only required for 3ds/cia targets) ----
DEVKITPRO   ?= /opt/devkitpro
DEVKITARM   ?= $(DEVKITPRO)/devkitARM
TOOLS_BIN   := $(DEVKITPRO)/tools/bin
ARM_PREFIX  := $(DEVKITARM)/bin/arm-none-eabi-

ARM_CC      := $(ARM_PREFIX)gcc
ARM_AS      := $(ARM_PREFIX)as
PICASSO     := $(TOOLS_BIN)/picasso
BIN2S       := $(TOOLS_BIN)/bin2s
SMDHTOOL    := $(TOOLS_BIN)/smdhtool
3DSXTOOL    := $(TOOLS_BIN)/3dsxtool
BANNERTOOL  ?= $(shell command -v bannertool 2>/dev/null)
MAKEROM     ?= $(shell command -v makerom 2>/dev/null)

# ---- 3DS sources & flags (C11, ARMv6K hard-float, strict 0-warning policy) ----
3DS_C_SRCS  := src/main_3ds.c src/sc_renderer.c src/sc_asset_mgr.c src/sc_scene_battle.c src/sc_scene_menu.c \
               src/sc_video.c src/sc_formats.c src/pica_assets.c src/bt3_platform.c src/sc_vfx.c \
               src/sc_input.c src/sc_hud.c src/sc_menu.c src/sc_audio.c src/sc_uds.c \
               src/sc_menu_bridge.c src/sc_mcflow.c src/sc_menu_gfx.c
3DS_SHADERS := src/fighter_skin2.v.pica src/stage.v.pica src/hud_2d.v.pica

3DS_OBJS    := $(patsubst %.c,$(BUILD_3DS)/%.o,$(3DS_C_SRCS))
SHBIN_H     := $(patsubst src/%.v.pica,$(BUILD_3DS)/%_shbin.h,$(3DS_SHADERS))
SHBIN_OBJS  := $(patsubst src/%.v.pica,$(BUILD_3DS)/%_shbin.o,$(3DS_SHADERS))
3DS_DEPS    := $(3DS_OBJS:.o=.d)

3DS_ARCH    := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
3DS_CFLAGS  := -std=c11 -O2 -g $(3DS_ARCH) -D__3DS__ -DSPARKING_3DS -DSC_APP_VERSION=\"$(APP_VERSION)\" \
               -Iinclude -Isrc -Ithird_party/bt3/data -I$(BUILD_3DS) -I$(DEVKITPRO)/libctru/include \
               -Wall -Wextra -Werror -ffunction-sections -fdata-sections -MMD -MP
3DS_LDFLAGS := -specs=3dsx.specs -g $(3DS_ARCH) -Wl,--gc-sections -Wl,-z,noexecstack -L$(DEVKITPRO)/libctru/lib
3DS_LIBS    := -lcitro3d -lctru -lm

# ---- Host test sources & flags (independent of DEVKITPRO) ----
HOST_CC     ?= gcc
HOST_ARCH   ?=
ifeq ($(HOST_ARCH),-m32)
  BUILD_HOST := build/host-i386
  HOST_ARCH_FLAGS := -m32 -malign-double -DSPARKING_ILP32
else
  BUILD_HOST := build/host
  HOST_ARCH_FLAGS :=
endif

SANITIZE    ?= auto
ifeq ($(SANITIZE),1)
  SAN_FLAGS := -fsanitize=address,undefined -fno-omit-frame-pointer
else ifeq ($(SANITIZE),0)
  SAN_FLAGS :=
else
  SAN_OK := $(shell printf 'int main(void){return 0;}\n' | $(HOST_CC) $(HOST_ARCH_FLAGS) -x c - -fsanitize=address,undefined -o /dev/null 2>/dev/null && echo 1 || echo 0)
  ifeq ($(SAN_OK),1)
    SAN_FLAGS := -fsanitize=address,undefined -fno-omit-frame-pointer
  else
    SAN_FLAGS :=
  endif
endif

HOST_CFLAGS := -std=c11 -O1 -g $(HOST_ARCH_FLAGS) -DSC_APP_VERSION=\"$(APP_VERSION)\" -Iinclude -Wall -Wextra -Werror $(SAN_FLAGS) -MMD -MP
HOST_SRCS   := tests/test_formats.c src/sc_formats.c
HOST_OBJS   := $(patsubst %.c,$(BUILD_HOST)/%.o,$(HOST_SRCS))
HOST_DEPS   := $(HOST_OBJS:.o=.d)
HOST_BIN    := $(BUILD_HOST)/test_formats

VU0_VENDOR_SRCS := third_party/bt3/port/vu0_a.c third_party/bt3/port/vu0_b.c third_party/bt3/port/mathf_pc.c
VU0_OWN_SRCS    := tests/test_vu0.c third_party/bt3/port/sc_vu0_glue.c
VU0_VENDOR_OBJS := $(patsubst %.c,$(BUILD_HOST)/%.o,$(VU0_VENDOR_SRCS))
VU0_OWN_OBJS    := $(patsubst %.c,$(BUILD_HOST)/%.o,$(VU0_OWN_SRCS))
VU0_DEPS        := $(VU0_VENDOR_OBJS:.o=.d) $(VU0_OWN_OBJS:.o=.d)
VU0_BIN         := $(BUILD_HOST)/test_vu0
VU0_COMMON_INC  := -Ithird_party/bt3/include -Ithird_party/bt3/port -Dsrand=Port_Srand -include third_party/bt3/port/vu0_names.h

BT3_DATA_ASM    := $(wildcard third_party/bt3/data/*.s)
BT3_DATA_3DS_O  := $(patsubst third_party/bt3/data/%.s,$(BUILD_3DS)/bt3/data/%.o,$(BT3_DATA_ASM))
BT3_SYS_SRCS    := $(wildcard third_party/bt3/src/sys/*.c)
BT3_BTL_SRCS    := $(wildcard third_party/bt3/src/battle/*.c)
BT3_MENU_SRCS   := $(wildcard third_party/bt3/src/menu/*.c)
BT3_CORE_SRCS   := $(BT3_SYS_SRCS) $(BT3_BTL_SRCS)
BT3_CORE_FLAGS  := -std=gnu89 -O2 -g -fno-strict-aliasing -fsigned-char -fno-delete-null-pointer-checks \
                   -fwrapv -fcommon -ffp-contract=off -w -DSPARKING_ILP32 \
                   -Ithird_party/bt3/include -Ithird_party/bt3/include/port \
                   -include include/compat/port_compat.h
BT3_MENU_FLAGS  := -std=gnu89 -O2 -g -fno-strict-aliasing -fsigned-char -fno-delete-null-pointer-checks \
                   -fwrapv -fcommon -ffp-contract=off -w -DSPARKING_ILP32 \
                   -Ithird_party/bt3/include -Ithird_party/bt3/include/port \
                   -include include/compat/menu_compat.h

BT3_ARM_OWN     := third_party/bt3/data/sc_data_manifest.c third_party/bt3/port/sc_vu0_glue.c
BT3_ARM_OWN_O   := $(patsubst %.c,$(BUILD_3DS)/bt3/%.o,$(BT3_ARM_OWN))
BT3_ARM_VEN_O   := $(patsubst %.c,$(BUILD_3DS)/bt3/%.o,$(VU0_VENDOR_SRCS))
BT3_ARM_CORE_O  := $(patsubst %.c,$(BUILD_3DS)/bt3/%.o,$(BT3_CORE_SRCS))
BT3_ARM_MENU_O  := $(patsubst %.c,$(BUILD_3DS)/bt3/%.o,$(BT3_MENU_SRCS))
BT3_ARM_LIB     := $(BUILD_3DS)/bt3/libbt3core.a
BT3_ARM_MENU_LIB := $(BUILD_3DS)/bt3/libbt3menu.a
BT3_ARM_CHECK   := $(BUILD_3DS)/bt3_core_check.elf
BT3_ARM_HEADLESS_ELF := $(BUILD_3DS)/bt3_headless.elf
BT3_ARM_HEADLESS     := $(BUILD_3DS)/bt3_headless.3dsx

BT3_HOST_DATA_O := $(patsubst third_party/bt3/data/%.s,$(BUILD_HOST)/bt3/data/%.o,$(BT3_DATA_ASM))
BT3_HOST_CORE_O := $(patsubst %.c,$(BUILD_HOST)/bt3/%.o,$(BT3_CORE_SRCS))
BT3_HOST_OWN_O  := $(patsubst %.c,$(BUILD_HOST)/bt3/%.o,$(BT3_ARM_OWN))
BT3_HOST_VEN_O  := $(patsubst %.c,$(BUILD_HOST)/bt3/%.o,$(VU0_VENDOR_SRCS))
BT3_HOST_LIB    := $(BUILD_HOST)/bt3/libbt3core.a
BT3_HOST_SHIM_O := $(BUILD_HOST)/src/bt3_platform.o $(BUILD_HOST)/src/bt3_headless_sim.o $(BUILD_HOST)/src/sc_formats.o $(BUILD_HOST)/tests/test_bt3_core.o
BT3_HOST_BIN    := $(BUILD_HOST)/test_bt3_core

.PHONY: all 3ds cia test test-i386 check-bt3-arm bt3-headless-3ds check-input-arm check-hud-arm check-uds-arm check-menu-arm check-audio-arm clean

all: 3ds

3ds: $(BUILD_3DS)/$(TARGET).3dsx

cia: $(BUILD_3DS)/$(TARGET).cia

# ---- 3DS shader pipeline (.v.pica -> .shbin -> _shbin.s/.h -> _shbin.o) ----
$(BUILD_3DS)/%_shbin.o $(BUILD_3DS)/%_shbin.h: src/%.v.pica
	@mkdir -p $(dir $@)
	$(PICASSO) -o $(BUILD_3DS)/$*.shbin $<
	$(BIN2S) -a 4 -H $(BUILD_3DS)/$*_shbin.h $(BUILD_3DS)/$*.shbin > $(BUILD_3DS)/$*_shbin.s
	@printf '\n' >> $(BUILD_3DS)/$*_shbin.s
	$(ARM_AS) -o $(BUILD_3DS)/$*_shbin.o $(BUILD_3DS)/$*_shbin.s

$(BUILD_3DS)/%.o: %.c $(SHBIN_H)
	@mkdir -p $(dir $@)
	$(ARM_CC) $(3DS_CFLAGS) -c $< -o $@

$(BUILD_3DS)/$(TARGET).elf: $(3DS_OBJS) $(SHBIN_OBJS) $(BT3_ARM_MENU_LIB) $(BT3_ARM_LIB)
	$(ARM_CC) $(3DS_LDFLAGS) $(3DS_OBJS) $(SHBIN_OBJS) -Wl,--start-group $(BT3_ARM_MENU_LIB) $(BT3_ARM_LIB) -Wl,--end-group $(3DS_LIBS) -o $@

$(BUILD_3DS)/$(TARGET).smdh: meta/icon.png
	@mkdir -p $(dir $@)
	$(SMDHTOOL) --create "$(APP_TITLE)" "$(APP_DESC)" "$(APP_AUTHOR)" meta/icon.png $@

$(BUILD_3DS)/$(TARGET).3dsx: $(BUILD_3DS)/$(TARGET).elf $(BUILD_3DS)/$(TARGET).smdh
	$(3DSXTOOL) $< $@ --smdh=$(BUILD_3DS)/$(TARGET).smdh

$(BUILD_3DS)/$(TARGET).bnr: meta/banner.png meta/banner.wav
	@if [ -z "$(BANNERTOOL)" ]; then echo "Error: bannertool not found in PATH"; exit 1; fi
	@mkdir -p $(dir $@)
	$(BANNERTOOL) makebanner -i meta/banner.png -a meta/banner.wav -o $@

$(BUILD_3DS)/$(TARGET).cia: $(BUILD_3DS)/$(TARGET).elf $(BUILD_3DS)/$(TARGET).smdh $(BUILD_3DS)/$(TARGET).bnr meta/app.rsf
	@if [ -z "$(MAKEROM)" ]; then echo "Error: makerom not found in PATH"; exit 1; fi
	$(MAKEROM) -f cia -o $@ \
		-elf $(BUILD_3DS)/$(TARGET).elf \
		-rsf meta/app.rsf \
		-banner $(BUILD_3DS)/$(TARGET).bnr \
		-icon $(BUILD_3DS)/$(TARGET).smdh \
		-desc app:4 -exefslogo -target t

# ---- Linux host tests (ASan + UBSan + Python cooker round-trip) ----
$(BUILD_HOST)/%.o: %.c
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CFLAGS) -c $< -o $@

$(BUILD_HOST)/tests/test_vu0.o: tests/test_vu0.c
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CFLAGS) $(VU0_COMMON_INC) -c $< -o $@

$(BUILD_HOST)/third_party/bt3/port/sc_vu0_glue.o: third_party/bt3/port/sc_vu0_glue.c
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CFLAGS) -c $< -o $@

$(VU0_VENDOR_OBJS): $(BUILD_HOST)/%.o: %.c
	@mkdir -p $(dir $@)
	$(HOST_CC) -std=c11 -O1 -g $(HOST_ARCH_FLAGS) $(VU0_COMMON_INC) -w $(SAN_FLAGS) -MMD -MP -c $< -o $@

$(HOST_BIN): $(HOST_OBJS)
	$(HOST_CC) $(HOST_CFLAGS) $^ -o $@

$(VU0_BIN): $(VU0_OWN_OBJS) $(VU0_VENDOR_OBJS)
	$(HOST_CC) $(HOST_CFLAGS) $^ -lm -o $@

# ---- ARMv6K ILP32 verification for imported BT3 combat core & skeleton tables ----
$(BUILD_3DS)/bt3/data/%.o: third_party/bt3/data/%.s
	@mkdir -p $(dir $@)
	$(ARM_AS) $< -o $@

$(BT3_ARM_OWN_O): $(BUILD_3DS)/bt3/%.o: %.c
	@mkdir -p $(dir $@)
	$(ARM_CC) $(3DS_CFLAGS) -DSPARKING_ILP32 -include include/compat/port_compat.h -c $< -o $@

$(BT3_ARM_VEN_O): $(BUILD_3DS)/bt3/%.o: %.c
	@mkdir -p $(dir $@)
	$(ARM_CC) -std=c11 -O2 -g $(3DS_ARCH) -D__3DS__ -DSPARKING_ILP32 -DSC_VU0_FAST_IEEE -DREF_VU0_NATIVE_FLOAT=1 -ffp-contract=off $(VU0_COMMON_INC) -w -ffunction-sections -fdata-sections -c $< -o $@

$(BT3_ARM_CORE_O): $(BUILD_3DS)/bt3/%.o: %.c
	@mkdir -p $(dir $@)
	$(ARM_CC) $(BT3_CORE_FLAGS) $(3DS_ARCH) -D__3DS__ -I$(dir $<) -ffunction-sections -fdata-sections -c $< -o $@

$(BT3_ARM_MENU_O): $(BUILD_3DS)/bt3/%.o: %.c
	@mkdir -p $(dir $@)
	$(ARM_CC) $(BT3_MENU_FLAGS) $(3DS_ARCH) -D__3DS__ -I$(dir $<) -ffunction-sections -fdata-sections -c $< -o $@

$(BT3_ARM_LIB): $(BT3_DATA_3DS_O) $(BT3_ARM_OWN_O) $(BT3_ARM_VEN_O) $(BT3_ARM_CORE_O)
	@rm -f $@
	$(ARM_PREFIX)ar rcs $@ $^

$(BT3_ARM_MENU_LIB): $(BT3_ARM_MENU_O)
	@rm -f $@
	$(ARM_PREFIX)ar rcs $@ $^

$(BUILD_3DS)/bt3_check/src/bt3_headless_sim.o: src/bt3_headless_sim.c
	@mkdir -p $(dir $@)
	$(ARM_CC) $(3DS_CFLAGS) -Ithird_party/bt3/data -c $< -o $@

$(BUILD_3DS)/bt3_check/%.o: %.c
	@mkdir -p $(dir $@)
	$(ARM_CC) $(3DS_CFLAGS) -c $< -o $@

$(BT3_ARM_CHECK): $(BUILD_3DS)/bt3_check/tests/test_bt3_core.o $(BUILD_3DS)/bt3_check/src/bt3_platform.o $(BUILD_3DS)/bt3_check/src/bt3_headless_sim.o $(BUILD_3DS)/bt3_check/src/sc_formats.o $(BT3_ARM_LIB)
	$(ARM_CC) $(3DS_LDFLAGS) -Wl,-u,Battle_Main -Wl,-u,Demo_SetupBattle -Wl,-u,BattleReplay_Load $^ -lctru -lm -o $@

$(BT3_ARM_HEADLESS_ELF): $(BUILD_3DS)/bt3_check/src/main_headless_3ds.o $(BUILD_3DS)/bt3_check/src/bt3_headless_sim.o $(BUILD_3DS)/bt3_check/src/bt3_platform.o $(BUILD_3DS)/bt3_check/src/sc_formats.o $(BT3_ARM_LIB)
	$(ARM_CC) $(3DS_LDFLAGS) $^ -lctru -lm -o $@

$(BT3_ARM_HEADLESS): $(BT3_ARM_HEADLESS_ELF) $(BUILD_3DS)/$(TARGET).smdh
	$(3DSXTOOL) $< $@ --smdh=$(BUILD_3DS)/$(TARGET).smdh

check-bt3-arm: $(BT3_ARM_CHECK)
	@echo "check-bt3-arm: OK ($(words $(BT3_CORE_SRCS)) core C files + $(words $(BT3_DATA_3DS_O)) skeleton tables linked)"

bt3-headless-3ds: $(BT3_ARM_HEADLESS)
	@echo "bt3-headless-3ds: OK ($(BT3_ARM_HEADLESS))"

# ---- Linux ILP32 (-m32 -malign-double) BT3 combat core test ----
$(BUILD_HOST)/bt3/data/%.o: third_party/bt3/data/%.s
	@mkdir -p $(dir $@)
	as --32 $< -o $@

$(BT3_HOST_OWN_O): $(BUILD_HOST)/bt3/%.o: %.c
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CFLAGS) -include include/compat/port_compat.h -c $< -o $@

$(BT3_HOST_VEN_O): $(BUILD_HOST)/bt3/%.o: %.c
	@mkdir -p $(dir $@)
	$(HOST_CC) -std=c11 -O1 -g $(HOST_ARCH_FLAGS) -msse2 -mfpmath=sse -DSC_VU0_FAST_IEEE -ffp-contract=off $(VU0_COMMON_INC) -w $(SAN_FLAGS) -ffunction-sections -fdata-sections -c $< -o $@

$(BT3_HOST_CORE_O): $(BUILD_HOST)/bt3/%.o: %.c
	@mkdir -p $(dir $@)
	$(HOST_CC) $(BT3_CORE_FLAGS) $(HOST_ARCH_FLAGS) -msse2 -mfpmath=sse -I$(dir $<) $(SAN_FLAGS) -ffunction-sections -fdata-sections -c $< -o $@

$(BT3_HOST_LIB): $(BT3_HOST_DATA_O) $(BT3_HOST_OWN_O) $(BT3_HOST_VEN_O) $(BT3_HOST_CORE_O)
	@rm -f $@
	ar rcs $@ $^

$(BUILD_HOST)/src/bt3_headless_sim.o: src/bt3_headless_sim.c
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CFLAGS) -Ithird_party/bt3/data -c $< -o $@

$(BT3_HOST_BIN): $(BT3_HOST_SHIM_O) $(BT3_HOST_LIB)
	$(HOST_CC) $(HOST_CFLAGS) -Wl,--gc-sections $^ -lm -o $@

INPUT_BIN       := $(BUILD_HOST)/test_input
INPUT_OBJS      := $(BUILD_HOST)/tests/test_input.o $(BUILD_HOST)/src/sc_input.o

$(INPUT_BIN): $(INPUT_OBJS)
	$(HOST_CC) $(HOST_CFLAGS) $^ -lm -o $@

check-input-arm: $(BUILD_3DS)/src/sc_input.o
	@echo "check-input-arm: OK (sc_input.c compiled for ARMv6K with 0 warnings)"

HUD_BIN         := $(BUILD_HOST)/test_hud
HUD_OBJS        := $(BUILD_HOST)/tests/test_hud.o $(BUILD_HOST)/src/sc_hud.o

$(HUD_BIN): $(HUD_OBJS)
	$(HOST_CC) $(HOST_CFLAGS) $^ -lm -o $@

check-hud-arm: $(BUILD_3DS)/src/sc_hud.o $(BUILD_3DS)/hud_2d_shbin.o
	@echo "check-hud-arm: OK (sc_hud.c + hud_2d.v.pica compiled for ARMv6K with 0 warnings)"

UDS_BIN         := $(BUILD_HOST)/test_uds_loopback
UDS_OBJS        := $(BUILD_HOST)/tests/test_uds_loopback.o $(BUILD_HOST)/src/sc_uds.o

$(UDS_BIN): $(UDS_OBJS)
	$(HOST_CC) $(HOST_CFLAGS) $^ -o $@

check-uds-arm: $(BUILD_3DS)/src/sc_uds.o
	@echo "check-uds-arm: OK (sc_uds.c nwm:UDS backend compiled for ARMv6K with 0 warnings)"

MENU_BIN        := $(BUILD_HOST)/test_menu
MENU_OBJS       := $(BUILD_HOST)/tests/test_menu.o $(BUILD_HOST)/src/sc_menu.o

$(MENU_BIN): $(MENU_OBJS)
	$(HOST_CC) $(HOST_CFLAGS) $^ -o $@

MENU_BRIDGE_BIN  := $(BUILD_HOST)/test_menu_bridge
MENU_BRIDGE_OBJS := $(BUILD_HOST)/tests/test_menu_bridge.o $(BUILD_HOST)/src/sc_menu_bridge.o $(BUILD_HOST)/src/sc_formats.o

$(MENU_BRIDGE_BIN): $(MENU_BRIDGE_OBJS)
	$(HOST_CC) $(HOST_CFLAGS) $^ -o $@

check-menu-arm: $(BUILD_3DS)/src/sc_menu.o
	@echo "check-menu-arm: OK (sc_menu.c compiled for ARMv6K with 0 warnings)"

AUDIO_BIN       := $(BUILD_HOST)/test_audio
AUDIO_OBJS      := $(BUILD_HOST)/tests/test_audio.o $(BUILD_HOST)/src/sc_audio.o $(BUILD_HOST)/src/sc_formats.o

$(AUDIO_BIN): $(AUDIO_OBJS)
	$(HOST_CC) $(HOST_CFLAGS) $^ -lm -o $@

check-audio-arm: $(BUILD_3DS)/src/sc_audio.o $(BUILD_3DS)/src/sc_formats.o
	@echo "check-audio-arm: OK (sc_audio.c + sc_formats.c compiled for ARMv6K with 0 warnings)"

test: $(HOST_BIN) $(VU0_BIN) $(INPUT_BIN) $(HUD_BIN) $(UDS_BIN) $(MENU_BIN) $(MENU_BRIDGE_BIN) $(AUDIO_BIN)
	./$(HOST_BIN)
	./$(VU0_BIN)
	./$(INPUT_BIN)
	./$(HUD_BIN)
	./$(UDS_BIN)
	./$(MENU_BIN)
	./$(MENU_BRIDGE_BIN)
	./$(AUDIO_BIN)
	SC_VALIDATOR_BIN=$(HOST_BIN) python3 -m unittest discover -s tests -v

test-i386:
	$(MAKE) test build/host-i386/test_bt3_core HOST_ARCH=-m32 SANITIZE=$(SANITIZE)
	./build/host-i386/test_bt3_core

clean:
	rm -rf build

-include $(3DS_DEPS) $(HOST_DEPS) $(VU0_DEPS) $(INPUT_OBJS:.o=.d) $(HUD_OBJS:.o=.d) $(UDS_OBJS:.o=.d) $(MENU_OBJS:.o=.d) $(AUDIO_OBJS:.o=.d)
