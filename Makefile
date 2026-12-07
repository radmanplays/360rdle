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
XSDK_LDFLAGS ?= -static -nostdlib -T $(XSDK_LINKER_SCRIPT)
ELF := $(BUILD_DIR)/360rdle.elf
XEX := $(BUILD_DIR)/360rdle.xex
OBJECT := $(BUILD_DIR)/main.o

.DEFAULT_GOAL := all
.PHONY: all xbox360 build check-xsdk test clean

all: xbox360
build: xbox360

check-xsdk:
	@test -x "$(XSDK_CC)" || { echo "Missing XSDK compiler: $(XSDK_CC)" >&2; exit 1; }
	@test -x "$(XSDK_OBJDUMP)" || { echo "Missing XSDK objdump: $(XSDK_OBJDUMP)" >&2; exit 1; }
	@test -f "$(XSDK_LIB)" || { echo "Missing XSDK library: $(XSDK_LIB)" >&2; exit 1; }
	@test -f "$(XSDK_LINKER_SCRIPT)" || { echo "Missing XSDK linker script: $(XSDK_LINKER_SCRIPT)" >&2; exit 1; }
	@test -f "$(XSDK_SDK)/tools/elf2xex.py" || { echo "Missing XEX packer in $(XSDK_SDK)" >&2; exit 1; }

xbox360: check-xsdk
	@mkdir -p $(BUILD_DIR)
	$(XSDK_CC) $(XSDK_CFLAGS) -isystem "$(XSDK_SDK)/include" -Isrc -c src/main.c -o $(OBJECT)
	$(XSDK_CC) $(XSDK_CFLAGS) $(XSDK_LDFLAGS) -o $(ELF) $(OBJECT) -Wl,--start-group $(XSDK_LIB) -lc -lm -lgcc -Wl,--end-group
	sh -c "'$(XSDK_OBJDUMP)' -d '$(ELF)' | python3 '$(XSDK_SDK)/tools/xenia_scan.py'"
	$(PYTHON) "$(XSDK_SDK)/tools/elf2xex.py" --title-id 0x36305244 --title-name "360rdle" --version 1.0.0.0 $(ELF) $(XEX)
	@test -s $(XEX) || { echo "XEX packaging failed" >&2; exit 1; }

# Alias kept for conventional make build invocations.

# Platform-independent logic tests; no Xbox SDK or cross compiler required.
test:
	$(HOST_CC) -std=c17 -Wall -Wextra -Werror -Isrc tests/test_logic.c -o /tmp/360rdle-test
	/tmp/360rdle-test
	rm -f /tmp/360rdle-test

clean:
	rm -rf $(BUILD_DIR)
