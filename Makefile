# 3ds-SparkingComet — Single C11 Makefile (Old 3DS .3dsx/.cia + Linux host tests)

TARGET      := 3ds-SparkingComet
APP_TITLE   := SparkingComet
APP_DESC    := Native Old 3DS combat engine port/demake
APP_AUTHOR  := Jaludex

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
3DS_C_SRCS  := src/main_3ds.c src/sc_formats.c src/pica_assets.c
3DS_SHADERS := src/fighter_skin2.v.pica src/stage.v.pica

3DS_OBJS    := $(patsubst %.c,$(BUILD_3DS)/%.o,$(3DS_C_SRCS))
SHBIN_H     := $(patsubst src/%.v.pica,$(BUILD_3DS)/%_shbin.h,$(3DS_SHADERS))
SHBIN_OBJS  := $(patsubst src/%.v.pica,$(BUILD_3DS)/%_shbin.o,$(3DS_SHADERS))
3DS_DEPS    := $(3DS_OBJS:.o=.d)

3DS_ARCH    := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
3DS_CFLAGS  := -std=c11 -O2 -g $(3DS_ARCH) -D__3DS__ -DSPARKING_3DS \
               -Iinclude -I$(BUILD_3DS) -I$(DEVKITPRO)/libctru/include \
               -Wall -Wextra -Werror -ffunction-sections -fdata-sections -MMD -MP
3DS_LDFLAGS := -specs=3dsx.specs -g $(3DS_ARCH) -Wl,--gc-sections -Wl,-z,noexecstack -L$(DEVKITPRO)/libctru/lib
3DS_LIBS    := -lcitro3d -lctru -lm

# ---- Host test sources & flags (independent of DEVKITPRO) ----
HOST_CC     ?= gcc
SANITIZE    ?= auto
ifeq ($(SANITIZE),1)
  SAN_FLAGS := -fsanitize=address,undefined -fno-omit-frame-pointer
else ifeq ($(SANITIZE),0)
  SAN_FLAGS :=
else
  SAN_OK := $(shell printf 'int main(void){return 0;}\n' | $(HOST_CC) -x c - -fsanitize=address,undefined -o /dev/null 2>/dev/null && echo 1 || echo 0)
  ifeq ($(SAN_OK),1)
    SAN_FLAGS := -fsanitize=address,undefined -fno-omit-frame-pointer
  else
    SAN_FLAGS :=
  endif
endif

HOST_CFLAGS := -std=c11 -O1 -g -Iinclude -Wall -Wextra -Werror $(SAN_FLAGS) -MMD -MP
HOST_SRCS   := tests/test_formats.c src/sc_formats.c
HOST_OBJS   := $(patsubst %.c,$(BUILD_HOST)/%.o,$(HOST_SRCS))
HOST_DEPS   := $(HOST_OBJS:.o=.d)
HOST_BIN    := $(BUILD_HOST)/test_formats

.PHONY: all 3ds cia test clean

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

$(BUILD_3DS)/$(TARGET).elf: $(3DS_OBJS) $(SHBIN_OBJS)
	$(ARM_CC) $(3DS_LDFLAGS) $^ $(3DS_LIBS) -o $@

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

$(HOST_BIN): $(HOST_OBJS)
	$(HOST_CC) $(HOST_CFLAGS) $^ -o $@

test: $(HOST_BIN)
	./$(HOST_BIN)
	python3 -m unittest discover -s tests -v

clean:
	rm -rf build

-include $(3DS_DEPS) $(HOST_DEPS)
