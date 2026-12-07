# Native Xbox 360 build using the prebuilt xenosworks/xsdk toolchain.
XSDK_SDK ?= $(HOME)/xsdk
XSDK_TOOLCHAIN ?= $(HOME)/xsdk-gcc
BUILD_DIR ?= build
HOST_CC ?= cc
PYTHON ?= python3

XSDK_CC := $(XSDK_TOOLCHAIN)/bin/powerpc-xsdk-elf-gcc
XSDK_OBJDUMP := $(XSDK_TOOLCHAIN)/bin/powerpc-xsdk-elf-objdump
XSDK_LIB := $(XSDK_SDK)/build/libxsdk.a
XSDK_LINKER_SCRIPT := $(XSDK_SDK)/src/xsdk.ld
XSDK_CFLAGS ?= -mcpu=cell -fno-pic -O2 -g -std=gnu17 -Wall -Wextra -Werror
XSDK_CPPFLAGS := -isystem "$(XSDK_SDK)/include" -I"$(XSDK_SDK)/src" -Isrc -I$(BUILD_DIR)
XSDK_LDFLAGS ?= -static -nostdlib -T $(XSDK_LINKER_SCRIPT)
ELF := $(BUILD_DIR)/360rdle.elf
XEX := $(BUILD_DIR)/360rdle.xex
FONT_ATLAS := $(BUILD_DIR)/font_atlas.h
OBJECTS := $(BUILD_DIR)/main.o $(BUILD_DIR)/smooth_font.o

.DEFAULT_GOAL := all
.PHONY: all build xbox360 check-xsdk test clean

all: xbox360
build: xbox360

check-xsdk:
	@test -x "$(XSDK_CC)" || { echo "Missing XSDK compiler: $(XSDK_CC)" >&2; exit 1; }
	@test -x "$(XSDK_OBJDUMP)" || { echo "Missing XSDK objdump: $(XSDK_OBJDUMP)" >&2; exit 1; }
	@test -f "$(XSDK_LIB)" || { echo "Missing XSDK library: $(XSDK_LIB)" >&2; exit 1; }
	@test -f "$(XSDK_LINKER_SCRIPT)" || { echo "Missing XSDK linker script: $(XSDK_LINKER_SCRIPT)" >&2; exit 1; }
	@test -f "$(XSDK_SDK)/src/text_shaders.h" || { echo "Missing XSDK text shader header" >&2; exit 1; }

$(FONT_ATLAS): tools/gen_font_atlas.py
	@mkdir -p $(BUILD_DIR)
	$(PYTHON) tools/gen_font_atlas.py --output $@

$(BUILD_DIR)/main.o: src/main.c src/wordle_logic.h src/word_lists.h
	@mkdir -p $(BUILD_DIR)
	$(XSDK_CC) $(XSDK_CFLAGS) $(XSDK_CPPFLAGS) -c $< -o $@

$(BUILD_DIR)/smooth_font.o: src/smooth_font.c src/smooth_font.h $(FONT_ATLAS)
	@mkdir -p $(BUILD_DIR)
	$(XSDK_CC) $(XSDK_CFLAGS) $(XSDK_CPPFLAGS) -c $< -o $@

xbox360: check-xsdk $(OBJECTS)
	$(XSDK_CC) $(XSDK_CFLAGS) $(XSDK_LDFLAGS) -o $(ELF) $(OBJECTS) -Wl,--start-group $(XSDK_LIB) -lc -lm -lgcc -Wl,--end-group
	sh -c "'$(XSDK_OBJDUMP)' -d '$(ELF)' | python3 '$(XSDK_SDK)/tools/xenia_scan.py'"
	$(PYTHON) "$(XSDK_SDK)/tools/elf2xex.py" --title-id 0x36305244 --title-name "360rdle" --version 1.0.0.0 $(ELF) $(XEX)
	@test -s $(XEX) || { echo "XEX packaging failed" >&2; exit 1; }

test:
	$(HOST_CC) -std=c17 -Wall -Wextra -Werror -Isrc tests/test_logic.c -o /tmp/360rdle-test
	/tmp/360rdle-test
	rm -f /tmp/360rdle-test

clean:
	rm -rf $(BUILD_DIR)
