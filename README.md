# 360rdle

**360rdle** is a native Xbox 360 homebrew port of [Wiirdle](https://github.com/htv04/wiilove-wiirdle), the Wii Wordle clone by HTV04. It is written in C and built with [xenosworks/xsdk](https://github.com/xenosworks/xsdk); it does not run WiiLÖVE and does not need a Wii Remote.

## Features

- Native Xbox 360 `.xex` executable.
- Native 1280×720 (16:9) widescreen rendering through XSDK's 720p presentation path. The board, keyboard, and panels are centred in the full-width layout, with menu information using the expanded left and right areas.
- Six guesses per daily five-letter puzzle, duplicate-letter scoring, and the original word data: **6,479 source guess words** and **1,037 scheduled answers**. The port adds the 29 answer words missing from the source guess list, for 6,508 accepted guesses total, so every scheduled puzzle can be solved.
- Fully offline daily puzzles. The word lists are compiled into the executable; the game makes no network requests and does not use Xbox Live. After the bundled answer schedule is exhausted, it deterministically wraps to the start of that schedule.
- Title-specific Xbox save-package data for the current puzzle, rumble preference, games played, wins, streaks, and guess distribution. Earlier launch-folder saves are migrated automatically, including completed-game and old answer-schedule state.
- Controller-driven QWERTY keyboard, statistics, instructions, and result screen.
- Proportional antialiased DejaVu Sans type rendered from a 3×-density, linearly sampled Xenos R8 atlas, with 36px, 75px and 90px source glyphs mapped cleanly to the 12px, 25px and 30px UI roles.
- Wii-style rounded keyboard keys, animated selection scaling and colour lightening, the original three-second floating-word cadence, and the matching statistics panel layout, fade/slide timing and guess-distribution bars.
- Use the full 16:9 1280×720 presentation surface, with expanded spacing for the menu/version label, statistics values and labels, guess distribution, and results heading. No legacy game branding, repository URL, or author credit is shown in-game.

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

The on-screen keyboard also contains selectable **enter** and **< (B)** keys. Holding a direction repeats movement after a short delay.

## Build requirements

360rdle uses the XSDK PowerPC toolchain and the SDK's XEX packer. Follow the [XSDK getting-started guide](https://github.com/xenosworks/xsdk/blob/main/docs/GETTING_STARTED.md) to build/install the SDK and toolchain on Linux or Debian under WSL 2. Running the resulting unsigned XEX requires an RGH/JTAG Xbox 360 or another setup that can launch unsigned homebrew; a retail console cannot load it.

Install the host-side font rasterizer and DejaVu Sans first (Debian/Ubuntu):

```sh
sudo apt-get install fonts-dejavu-core python3-pil
```

Set the SDK paths and build:

```sh
export XSDK_TOOLCHAIN="$HOME/xsdk-gcc"
export XSDK_SDK="$HOME/xsdk"
make xbox360
```

The Makefile generates a 3×-density antialiased font atlas from the installed DejaVu Sans font, compiles with the XSDK PowerPC compiler, links against `libxsdk.a`, runs XSDK's Xenia compatibility scan, and packages the executable with `elf2xex.py`. The font derives from Bitstream Vera; see [FONT-NOTICE.txt](FONT-NOTICE.txt). The output is **`build/360rdle.xex`**. A CMake target is also provided for developers using a full current XSDK checkout with its `cmake/xsdk.cmake` integration.

Copy the XEX to the console using FTP or USB and launch it from a homebrew dashboard or file manager.

## Automated builds and tests

GitHub Actions builds the XEX in the public `ghcr.io/classicube/minimal-xsdk:latest` XSDK build container, runs host-side regression tests, and uploads `360rdle.xex` as an Actions artifact. The workflow runs on pushes, pull requests, and manual dispatch.

Run the platform-independent game-logic tests on a normal Linux host:

```sh
make test
```

The tests cover exact matches, duplicate-letter allocation, dictionary lookup, dictionary ordering, and membership of every scheduled answer in the accepted-word list. CI also generates the antialiased font atlas and cross-compiles the XEX. Please test the new antialiased rendering and title-specific save package on your Xbox after installing this revision; Xenia is useful as an extra smoke test but is not a substitute for console testing.

## Data and licence

The original Wiirdle gameplay and word data are by HTV04 and are licensed under **GPL-3.0-or-later**. 360rdle remains under the same licence; see [LICENSE](LICENSE). The XSDK SDK and toolchain remain separate; the small generated text-shader header used by the renderer is included under the XSDK MIT licence in [third_party/XSDK-LICENSE](third_party/XSDK-LICENSE). The generated DejaVu atlas uses the separate font notice in [FONT-NOTICE.txt](FONT-NOTICE.txt).

Wordle was originally created by Josh Wardle. 360rdle is an unofficial homebrew project and is not affiliated with or endorsed by the New York Times or Microsoft.
