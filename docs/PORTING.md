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
- `xsdk_gpu_open`, the custom antialiased font renderer, `xsdk_present_open(XSDK_DISPLAY_720P, ...)`, and `xsdk_present_begin/end` own the graphics lifecycle. Three DejaVu Sans atlas pages are rasterized at 3× density (36, 75 and 90 pixels) and sampled down to the 12, 25 and 30 pixel UI roles; a 2048×3024 R8 coverage atlas is linearly sampled by the Xenos GPU.
- The standard render target is 1280×720 with a native 16:9 logical layout. The board, keyboard, and panels are centred across the full width; menu information uses the additional horizontal space rather than leaving a 4:3 canvas in the middle.
- UI rectangles and keyboard keys are drawn as GPU quads from a solid R8 texture, with no CPU-side framebuffer drawing or per-frame texture creation.
- The game layout preserves the Wii board, keyboard coordinates, floaters, stats panel slide/fade, tile palette, and three original font size roles. Controller navigation replaces the Wii pointer while keeping the same keyboard grid.
- The answer and accepted-word lists are compiled into the title. There are no network or Xbox Live dependencies.
- The console's local timezone is used for the daily puzzle boundary. Save data is stored in an XAM title-specific content package mounted as `save:` and flushed/unmounted at exit, with a version and checksum. A previous `game:\\360rdle.sav` is migrated automatically. Version-1 saves preserve the earlier port's answer-index mapping for the current board; the next daily rollover switches to the original Wii answer schedule.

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
- [x] Replace Wii graphics with XSDK 720p presentation and a GPU-rendered, 3×-density antialiased proportional font atlas.
- [x] Add stats, help, result view, daily date selection, and optional rumble.
- [x] Migrate saves to a title-specific XAM package and flush it on exit.
- [x] Preserve v1 save-answer association during upgrade and use the original Wii answer indexing on the next daily puzzle.
- [x] Restore the original stats slide/fade timing and proportional keyboard/tile sizing, adapted to the full-width 16:9 layout.
- [x] Add a native XSDK Makefile build (including Xenia scan and XEX packaging), an optional CMake target, and GitHub Actions build workflow.
- [x] Confirm the revised font-atlas generation and XEX cross-build pass in GitHub Actions.
- [ ] Run the generated XEX under Xenia as an additional smoke test.
- [ ] Test on real RGH/JTAG hardware at 720p, including controls, persistence, daily rollover, and dashboard exit.

A successful compile is not the same as a fully validated console port. Verify the updated antialiased font renderer and title save package on the target console before marking the remaining runtime checks complete.
