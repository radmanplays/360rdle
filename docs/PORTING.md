# 360rdle: porting and verification notes

## Objective

Replace the WiiLÖVE runtime with a native Xbox 360 title built as an unsigned XEX through xenosworks/xsdk. Keep the Wiirdle daily-word game and its GPL-3.0-or-later attribution while replacing Wii-specific presentation, pointer input, and rumble with Xbox 360 services.

## Original game behavior to retain

- Five-letter daily answer and six guesses.
- Accepted-word validation using the original sorted dictionary.
- Duplicate-aware Wordle scoring: mark exact positions first, then allocate remaining occurrences as misplaced letters.
- Per-letter keyboard colour precedence (green over yellow over grey).
- Daily reset while preserving lifetime play statistics.
- Played/won totals, percentage won, current and best streak, and six-bucket guess distribution.
- Result view showing the answer and completed board.
- Optional controller vibration.
- Original source word data: 6,479 guess-list entries and 1,037 scheduled answers. The port adds the 29 scheduled answer words absent from the source guess list, giving 6,508 accepted guesses so none of the bundled puzzles is unwinnable.

## Xbox 360 platform design

- `XamInputGetState` replaces Wii Remote pointer/button polling. The D-pad and left stick navigate a logical cursor over the QWERTY keyboard; A selects, B deletes, X submits, Start opens statistics, Y opens help, LB toggles rumble, and Back saves and exits.
- `XamInputSetState` drives controller vibration. Vibration pulses are time-limited and disabled when the user turns rumble off.
- `xsdk_gpu_open`, `xsdk_text_open`, `xsdk_present_open(XSDK_DISPLAY_720P, ...)`, and `xsdk_present_begin/end` own the graphics lifecycle. XSDK's bitmap-font renderer draws the board, keyboard, panels, and labels through the GPU.
- The standard render target is 1280×720. Layout uses the actual returned dimensions and has a smaller 640×480 fallback for the interlaced display mode.
- UI rectangles are emitted as runs of the bitmap font's full-block glyph. This avoids per-frame texture creation and CPU-side framebuffer drawing.
- The answer and accepted-word lists are compiled into the title. There are no network or Xbox Live dependencies.
- The console's local timezone is used for the daily puzzle boundary. Save data is stored locally in `game:\360rdle.sav` with a version and checksum.

## Build and CI plan

1. Build a C17 XEX with XSDK's CMake toolchain file and `xsdk_add_xex(360rdle)`.
2. Use the public `ghcr.io/classicube/minimal-xsdk:latest` image already used by the ClassiCube Xbox 360 workflow to provide the SDK and cross compiler in GitHub Actions.
3. Run host-side tests for scoring, duplicate letters, dictionary lookup, ordering, and solution membership.
4. Upload `build/360rdle.xex` as a GitHub Actions artifact on every push, pull request, and manual run.
5. After a successful cross-build, use Xenia for an additional smoke test where available.
6. Treat a real RGH/JTAG console as the final runtime authority for controls, 720p presentation, saving/loading, day rollover, and exit behavior.

## Verification checklist

- [x] Read the Wiirdle source and XSDK build, input, display, and text interfaces.
- [x] Import the original dictionary and solution schedule, checking their source counts.
- [x] Preserve the GPL licence and original author attribution.
- [x] Implement duplicate-aware guess evaluation and host regression tests.
- [x] Replace Wii pointer input with D-pad / left-stick keyboard navigation and mapped Xbox buttons.
- [x] Replace Wii graphics with XSDK 720p presentation and GPU-backed bitmap text.
- [x] Add local save data, stats, help, result view, daily date selection, and optional rumble.
- [x] Add a native XSDK Makefile build (including Xenia scan and XEX packaging), an optional CMake target, and GitHub Actions build workflow.
- [ ] Confirm the GitHub Actions XEX cross-build succeeds on this branch.
- [ ] Run the generated XEX under Xenia as an additional smoke test.
- [ ] Test on real RGH/JTAG hardware at 720p, including controls, persistence, daily rollover, and dashboard exit.

A successful compile is not the same as a fully validated console port. The final three checks require CI and runtime execution and should not be marked complete until actually observed.
