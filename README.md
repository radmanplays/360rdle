# 360rdle

**360rdle** is a native Xbox 360 homebrew port of [Wiirdle](https://github.com/htv04/wiilove-wiirdle), the Wii Wordle clone by HTV04. It is written in C and built with [xenosworks/xsdk](https://github.com/xenosworks/xsdk); it does not run WiiLÖVE and does not need a Wii Remote.

## Features

- Native Xbox 360 `.xex` executable.
- 1280×720 widescreen rendering through XSDK's 720p presentation path. The interface uses the dimensions returned by XSDK and switches to a compact layout for its 640×480 interlaced fallback.
- Six guesses per daily five-letter puzzle, duplicate-letter scoring, and the original word data: **6,479 source guess words** and **1,037 scheduled answers**. The port adds the 29 answer words missing from the source guess list, for 6,508 accepted guesses total, so every scheduled puzzle can be solved.
- Fully offline daily puzzles. The word lists are compiled into the executable; the game makes no network requests and does not use Xbox Live. After the bundled answer schedule is exhausted, it deterministically wraps to the start of that schedule.
- Local save data for the current puzzle, rumble preference, games played, wins, streaks, and guess distribution.
- Controller-driven QWERTY keyboard, statistics, instructions, and result screen.
- GPU-backed bitmap text via XSDK; no Wii-specific drawing code, pointer input, or Wii binaries remain in the native game.

## Xbox 360 controls

| Controller | Action |
|---|---|
| D-pad / left stick | Move the on-screen keyboard selection |
| A | Select highlighted letter, Enter, or Delete key |
| B | Delete the last letter; close a menu |
| X | Submit the current five-letter guess |
| Y | Open instructions / close instructions |
| Start | Open statistics |
| Left bumper (LB) | Toggle controller vibration |
| Back | Save and return to the dashboard |

The on-screen keyboard also contains selectable **ENTER** and **DEL** keys. Holding a direction repeats movement after a short delay.

## Build requirements

360rdle uses the XSDK PowerPC toolchain and the SDK's XEX packer. Follow the [XSDK getting-started guide](https://github.com/xenosworks/xsdk/blob/main/docs/GETTING_STARTED.md) to build/install the SDK and toolchain on Linux or Debian under WSL 2. Running the resulting unsigned XEX requires an RGH/JTAG Xbox 360 or another setup that can launch unsigned homebrew; a retail console cannot load it.

Set the SDK paths and build:

```sh
export XSDK_TOOLCHAIN="$HOME/xsdk-gcc"
export XSDK_SDK="$HOME/xsdk"
make xbox360
```

The Makefile compiles with the XSDK PowerPC compiler, links against `libxsdk.a`, runs XSDK's Xenia compatibility scan, and packages the executable with `elf2xex.py`. The output is **`build/360rdle.xex`**. A CMake target is also provided for developers using a full current XSDK checkout with its `cmake/xsdk.cmake` integration.

Copy the XEX to the console using FTP or USB and launch it from a homebrew dashboard or file manager.

## Automated builds and tests

GitHub Actions builds the XEX in the public `ghcr.io/classicube/minimal-xsdk:latest` XSDK build container, runs host-side regression tests, and uploads `360rdle.xex` as an Actions artifact. The workflow runs on pushes, pull requests, and manual dispatch.

Run the platform-independent game-logic tests on a normal Linux host:

```sh
make test
```

The tests cover exact matches, duplicate-letter allocation, dictionary lookup, dictionary ordering, and membership of every scheduled answer in the accepted-word list. The XEX build is checked by CI. Testing on an actual RGH/JTAG console is still required to certify controller behavior, display presentation, save-path behavior, and runtime stability; Xenia is useful as an extra smoke test but is not a substitute for console testing.

## Data and licence

The original Wiirdle gameplay and word data are by HTV04 and are licensed under **GPL-3.0-or-later**. 360rdle remains under the same licence; see [LICENSE](LICENSE). The XSDK SDK is a separate MIT-licensed project and is not vendored into this repository.

Wordle was originally created by Josh Wardle. 360rdle is an unofficial homebrew project and is not affiliated with or endorsed by the New York Times or Microsoft.
