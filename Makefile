# Native Xbox 360 build using xenosworks/xsdk.
XSDK_SDK ?= $(HOME)/xsdk
XSDK_TOOLCHAIN ?= $(HOME)/xsdk-gcc
BUILD_DIR ?= build
BUILD_TYPE ?= Release
HOST_CC ?= cc

.PHONY: all configure build clean test
all: build

configure:
	cmake -S . -B $(BUILD_DIR) -G Ninja \
		-DCMAKE_TOOLCHAIN_FILE=$(XSDK_SDK)/cmake/xsdk.cmake \
		-DXSDK_TOOLCHAIN=$(XSDK_TOOLCHAIN) \
		-DCMAKE_BUILD_TYPE=$(BUILD_TYPE)

build: configure
	cmake --build $(BUILD_DIR) --parallel

# Platform-independent game logic tests; no Xbox or cross compiler needed.
test:
	$(HOST_CC) -std=c17 -Wall -Wextra -Werror -Isrc tests/test_logic.c -o /tmp/360rdle-test
	/tmp/360rdle-test
	rm -f /tmp/360rdle-test

clean:
	rm -rf $(BUILD_DIR)
