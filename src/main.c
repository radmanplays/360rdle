/*
 * 360rdle - native Xbox 360 port of Wiirdle.
 * Copyright (C) 2026 radmanplays
 * Original Wiirdle Copyright (C) 2022 HTV04
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * This program is free software under the GNU General Public License v3 or later.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "wordle_logic.h"

#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "xsdk/present.h"
#include "xsdk/splash.h"
#include "xsdk/text.h"

enum {
    PRESENT_BUFFERS = 2,
    SWAP_INTERVAL = 1,
    BEGIN_TIMEOUT_MS = 5000,
    SPLASH_MS = 1000,
    RUMBLE_SPEED = 0x4000,
    RUMBLE_FRAMES = 7,
    NAV_INITIAL_REPEAT = 12,
    NAV_REPEAT_FRAMES = 7,
    ANALOG_DEADZONE = 18000
};

#define SAVE_PATH "game:\\360rdle.sav"
#define FULL_BLOCK "\xE2\x96\x88"

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t day_index;
    uint32_t played;
    uint32_t won;
    uint32_t streak;
    uint32_t max_streak;
    uint32_t guess_distribution[6];
    char attempts[6][6];
    uint8_t attempt_states[6][5];
    uint8_t key_states[26];
    uint8_t current_attempt;
    uint8_t cursor_position;
    uint8_t completed;
    uint8_t won_today;
    uint8_t rumble_enabled;
    uint8_t reserved[3];
    uint32_t checksum;
} GameSave;

typedef enum {
    SCREEN_GAME,
    SCREEN_STATS,
    SCREEN_RESULT,
    SCREEN_HELP
} Screen;

static GameSave game;
static uint32_t current_day_index;
static const char *current_solution;
static uint32_t screen_width = 1280;
static uint32_t screen_height = 720;
static bool compact_layout;
static bool running = true;
static Screen screen = SCREEN_GAME;
static uint16_t previous_buttons;
static int keyboard_row;
static int keyboard_column;
static int last_nav_x;
static int last_nav_y;
static unsigned nav_repeat_frames;
static unsigned rumble_frames;
static unsigned message_frames;
static char status_message[48];

static const char *const key_labels[3][10] = {
    { "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P" },
    { "A", "S", "D", "F", "G", "H", "J", "K", "L", NULL },
    { "ENTER", "Z", "X", "C", "V", "B", "N", "M", "DEL", NULL }
};
static const unsigned key_counts[3] = { 10, 9, 9 };

static uint32_t save_checksum(const GameSave *save)
{
    const unsigned char *bytes = (const unsigned char *)save;
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < offsetof(GameSave, checksum); ++i) {
        hash ^= bytes[i];
        hash *= 16777619u;
    }
    return hash;
}

static void set_rumble(bool enabled)
{
    const INPUT_VIBRATION vibration = {
        enabled ? RUMBLE_SPEED : 0,
        enabled ? RUMBLE_SPEED : 0
    };
    const uint32_t result = XamInputSetState(0, 0, &vibration);
    if (result != ERROR_SUCCESS)
        xsdk_log_write("360rdle: XamInputSetState failed: 0x%08X", (unsigned)result);
}

static void rumble_pulse(void)
{
    if (!game.rumble_enabled)
        return;
    set_rumble(true);
    rumble_frames = RUMBLE_FRAMES;
}

static void update_rumble(void)
{
    if (rumble_frames > 0 && --rumble_frames == 0)
        set_rumble(false);
}

static void show_message(const char *message)
{
    (void)snprintf(status_message, sizeof status_message, "%s", message);
    message_frames = 120;
}

/* Gregorian civil date converted to days since 1970-01-01. */
static int64_t civil_days(int year, unsigned month, unsigned day)
{
    year -= month <= 2;
    const int era = (year >= 0 ? year : year - 399) / 400;
    const unsigned year_of_era = (unsigned)(year - era * 400);
    const unsigned adjusted_month = month > 2 ? month - 3 : month + 9;
    const unsigned day_of_year = (153 * adjusted_month + 2) / 5 + day - 1;
    const unsigned day_of_era =
        year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    return (int64_t)era * 146097 + (int64_t)day_of_era - 719468;
}

static uint32_t get_day_index(void)
{
    const time_t now = time(NULL);
    const struct tm *local = localtime(&now);
    if (!local)
        return 0;
    const int64_t today = civil_days(local->tm_year + 1900,
                                     (unsigned)local->tm_mon + 1,
                                     (unsigned)local->tm_mday);
    const int64_t first_day = civil_days(2022, 4, 16);
    const int64_t difference = today - first_day;
    return difference > 0 ? (uint32_t)difference : 0;
}

static void reset_daily_game(uint32_t day_index)
{
    memset(game.attempts, 0, sizeof game.attempts);
    memset(game.attempt_states, 0, sizeof game.attempt_states);
    memset(game.key_states, 0, sizeof game.key_states);
    game.day_index = day_index;
    game.current_attempt = 0;
    game.cursor_position = 0;
    game.completed = 0;
    game.won_today = 0;
    current_day_index = day_index;
    current_solution = RDL_SOLUTIONS[day_index % RDL_SOLUTION_COUNT];
    screen = SCREEN_GAME;
    keyboard_row = 0;
    keyboard_column = 0;
    show_message("A NEW DAILY PUZZLE IS READY");
    xsdk_log_write("360rdle: loaded daily puzzle %u", (unsigned)(day_index + 1));
}

static bool valid_save(const GameSave *candidate)
{
    if (candidate->magic != 0x36305244u || candidate->version != 1u)
        return false;
    if (candidate->current_attempt > 5 || candidate->cursor_position > 5 ||
        candidate->completed > 1 || candidate->won_today > 1 ||
        candidate->rumble_enabled > 1)
        return false;
    if (candidate->won > candidate->played ||
        candidate->streak > candidate->played ||
        candidate->max_streak > candidate->played)
        return false;
    if (candidate->checksum != save_checksum(candidate))
        return false;
    for (size_t row = 0; row < 6; ++row) {
        for (size_t column = 0; column < 5; ++column) {
            if (candidate->attempt_states[row][column] > 3)
                return false;
            const char letter = candidate->attempts[row][column];
            if (letter != '\0' && (letter < 'A' || letter > 'Z'))
                return false;
        }
    }
    for (size_t letter = 0; letter < 26; ++letter) {
        if (candidate->key_states[letter] > 3)
            return false;
    }
    return true;
}

static void save_game(void)
{
    game.magic = 0x36305244u;
    game.version = 1u;
    game.checksum = save_checksum(&game);
    FILE *file = fopen(SAVE_PATH, "wb");
    if (!file) {
        xsdk_log_write("360rdle: could not open %s for writing", SAVE_PATH);
        return;
    }
    const size_t written = fwrite(&game, 1, sizeof game, file);
    const int close_result = fclose(file);
    if (written != sizeof game || close_result != 0)
        xsdk_log_write("360rdle: save write failed (%u/%u bytes)",
                       (unsigned)written, (unsigned)sizeof game);
}

static void load_game(void)
{
    memset(&game, 0, sizeof game);
    game.magic = 0x36305244u;
    game.version = 1u;
    game.day_index = UINT32_MAX;
    game.rumble_enabled = 1;

    FILE *file = fopen(SAVE_PATH, "rb");
    if (file) {
        GameSave candidate;
        const size_t read = fread(&candidate, 1, sizeof candidate, file);
        (void)fclose(file);
        if (read == sizeof candidate && valid_save(&candidate)) {
            game = candidate;
            xsdk_log_write("360rdle: loaded local save");
        } else {
            xsdk_log_write("360rdle: save missing, invalid, or from another version");
        }
    }

    current_day_index = get_day_index();
    if (game.day_index != current_day_index) {
        reset_daily_game(current_day_index);
    } else {
        current_solution = RDL_SOLUTIONS[current_day_index % RDL_SOLUTION_COUNT];
        /* Match the Wii version: reopening a completed daily puzzle starts at its stats screen. */
        if (game.completed)
            screen = SCREEN_STATS;
    }
}

static void update_day(void)
{
    const uint32_t day_index = get_day_index();
    if (day_index != current_day_index) {
        reset_daily_game(day_index);
        save_game();
    }
}

static void delete_letter(void)
{
    if (game.completed || game.current_attempt >= 6 || game.cursor_position == 0)
        return;
    --game.cursor_position;
    game.attempts[game.current_attempt][game.cursor_position] = '\0';
    save_game();
}

static void submit_guess(void)
{
    if (game.completed || game.current_attempt >= 6)
        return;

    char *guess = game.attempts[game.current_attempt];
    if (game.cursor_position != 5) {
        show_message("NOT ENOUGH LETTERS");
        return;
    }
    if (!rdl_is_valid_word(guess)) {
        show_message("NOT IN WORD LIST");
        rumble_pulse();
        return;
    }

    uint8_t *states = game.attempt_states[game.current_attempt];
    rdl_evaluate_guess(current_solution, guess, states);

    unsigned correct = 0;
    for (size_t i = 0; i < 5; ++i) {
        if (states[i] == 3)
            ++correct;
        const unsigned letter = (unsigned)(guess[i] - 'A');
        if (letter < 26 && game.key_states[letter] < states[i])
            game.key_states[letter] = states[i];
    }

    if (correct == 5) {
        game.completed = 1;
        game.won_today = 1;
        ++game.played;
        ++game.won;
        ++game.streak;
        if (game.streak > game.max_streak)
            game.max_streak = game.streak;
        ++game.guess_distribution[game.current_attempt];
        screen = SCREEN_STATS;
        show_message("PUZZLE SOLVED");
        rumble_pulse();
    } else if (game.current_attempt == 5) {
        game.completed = 1;
        game.won_today = 0;
        ++game.played;
        game.streak = 0;
        screen = SCREEN_STATS;
        show_message("OUT OF GUESSES");
    } else {
        ++game.current_attempt;
        game.cursor_position = 0;
        show_message("GUESS SUBMITTED");
        rumble_pulse();
    }
    save_game();
}

static void add_letter(char letter)
{
    if (game.completed || game.current_attempt >= 6 ||
        game.cursor_position >= 5 || letter < 'A' || letter > 'Z')
        return;
    game.attempts[game.current_attempt][game.cursor_position] = letter;
    ++game.cursor_position;
    save_game();
    rumble_pulse();
}

static void select_keyboard_key(void)
{
    if (keyboard_row == 2 && keyboard_column == 0) {
        submit_guess();
    } else if (keyboard_row == 2 && keyboard_column == 8) {
        delete_letter();
    } else {
        const char *label = key_labels[keyboard_row][keyboard_column];
        if (label && label[0] >= 'A' && label[0] <= 'Z')
            add_letter(label[0]);
    }
}

static void move_cursor(int dx, int dy)
{
    if (dx != 0) {
        const int count = (int)key_counts[keyboard_row];
        keyboard_column = (keyboard_column + dx + count) % count;
    }
    if (dy != 0) {
        keyboard_row += dy;
        if (keyboard_row < 0)
            keyboard_row = 0;
        if (keyboard_row > 2)
            keyboard_row = 2;
        if (keyboard_column >= (int)key_counts[keyboard_row])
            keyboard_column = (int)key_counts[keyboard_row] - 1;
    }
    rumble_pulse();
}

static void handle_navigation(const INPUT_GAMEPAD *pad)
{
    int dx = 0;
    int dy = 0;
    if (pad->buttons & INPUT_GAMEPAD_DPAD_LEFT)
        dx = -1;
    else if (pad->buttons & INPUT_GAMEPAD_DPAD_RIGHT)
        dx = 1;
    if (pad->buttons & INPUT_GAMEPAD_DPAD_UP)
        dy = -1;
    else if (pad->buttons & INPUT_GAMEPAD_DPAD_DOWN)
        dy = 1;

    if (dx == 0 && dy == 0) {
        if (pad->thumb_lx < -ANALOG_DEADZONE)
            dx = -1;
        else if (pad->thumb_lx > ANALOG_DEADZONE)
            dx = 1;
        if (pad->thumb_ly > ANALOG_DEADZONE)
            dy = -1;
        else if (pad->thumb_ly < -ANALOG_DEADZONE)
            dy = 1;
    }
    if (dx == 0 && dy == 0) {
        last_nav_x = 0;
        last_nav_y = 0;
        nav_repeat_frames = 0;
        return;
    }

    if (dx != last_nav_x || dy != last_nav_y) {
        move_cursor(dx, dy);
        nav_repeat_frames = 0;
    } else {
        ++nav_repeat_frames;
        if (nav_repeat_frames >= NAV_INITIAL_REPEAT &&
            (nav_repeat_frames - NAV_INITIAL_REPEAT) % NAV_REPEAT_FRAMES == 0)
            move_cursor(dx, dy);
    }
    last_nav_x = dx;
    last_nav_y = dy;
}

static void toggle_rumble(void)
{
    game.rumble_enabled = (uint8_t)!game.rumble_enabled;
    if (!game.rumble_enabled) {
        rumble_frames = 0;
        set_rumble(false);
    } else {
        rumble_pulse();
    }
    save_game();
    show_message(game.rumble_enabled ? "RUMBLE ENABLED" : "RUMBLE DISABLED");
}

static void process_input(const INPUT_STATE *input)
{
    const uint16_t buttons = input->gamepad.buttons;
    const uint16_t pressed = (uint16_t)(buttons & (uint16_t)~previous_buttons);
    previous_buttons = buttons;

    if (pressed & INPUT_GAMEPAD_BACK) {
        save_game();
        running = false;
        return;
    }
    if (pressed & INPUT_GAMEPAD_LEFT_SHOULDER)
        toggle_rumble();

    switch (screen) {
    case SCREEN_GAME:
        handle_navigation(&input->gamepad);
        if (pressed & INPUT_GAMEPAD_A)
            select_keyboard_key();
        if (pressed & INPUT_GAMEPAD_B)
            delete_letter();
        if (pressed & INPUT_GAMEPAD_X)
            submit_guess();
        if (pressed & INPUT_GAMEPAD_START)
            screen = SCREEN_STATS;
        if (pressed & INPUT_GAMEPAD_Y)
            screen = SCREEN_HELP;
        break;
    case SCREEN_STATS:
        if ((pressed & INPUT_GAMEPAD_A) && game.completed)
            screen = SCREEN_RESULT;
        if (pressed & INPUT_GAMEPAD_B)
            screen = SCREEN_GAME;
        break;
    case SCREEN_RESULT:
        if (pressed & (INPUT_GAMEPAD_A | INPUT_GAMEPAD_B))
            screen = SCREEN_STATS;
        break;
    case SCREEN_HELP:
        if (pressed & (INPUT_GAMEPAD_B | INPUT_GAMEPAD_Y))
            screen = SCREEN_GAME;
        break;
    }
}

static void draw_text(int x, int y, unsigned scale, uint32_t color, const char *text)
{
    xsdk_text_draw(x, y, scale, color, text);
}

static void draw_centered(int y, unsigned scale, uint32_t color, const char *text)
{
    uint32_t width = 0;
    uint32_t height = 0;
    xsdk_text_measure(text, scale, &width, &height);
    (void)height;
    int x = ((int)screen_width - (int)width) / 2;
    if (x < 0)
        x = 0;
    draw_text(x, y, scale, color, text);
}

/* XSDK's public-domain bitmap font includes U+2588 FULL BLOCK. */
static void draw_solid_rect(int x, int y, unsigned columns, unsigned rows, uint32_t color)
{
    static char buffer[12000];
    const size_t block_bytes = sizeof(FULL_BLOCK) - 1;
    if (columns == 0 || rows == 0 || columns > 120 || rows > 30)
        return;

    char *out = buffer;
    for (unsigned row = 0; row < rows; ++row) {
        for (unsigned column = 0; column < columns; ++column) {
            memcpy(out, FULL_BLOCK, block_bytes);
            out += block_bytes;
        }
        if (row + 1 < rows)
            *out++ = '\n';
    }
    *out = '\0';
    draw_text(x, y, 1, color, buffer);
}

static uint32_t tile_color(uint8_t state)
{
    switch (state) {
    case 1: return 0xFF3A3A3Cu;
    case 2: return 0xFFB59F3Bu;
    case 3: return 0xFF538D4Eu;
    default: return 0xFF565758u;
    }
}

static uint32_t keyboard_color(uint8_t state)
{
    switch (state) {
    case 1: return 0xFF3A3A3Cu;
    case 2: return 0xFFB59F3Bu;
    case 3: return 0xFF538D4Eu;
    default: return 0xFF818384u;
    }
}

static void draw_board(bool compact, int top)
{
    const int tile = compact ? 40 : 60;
    const int gap = compact ? 5 : 8;
    const unsigned glyph_columns = compact ? 4u : 6u;
    const unsigned glyph_rows = compact ? 2u : 3u;
    const int board_width = 5 * tile + 4 * gap;
    const int left = ((int)screen_width - board_width) / 2;

    for (int row = 0; row < 6; ++row) {
        for (int column = 0; column < 5; ++column) {
            const int x = left + column * (tile + gap);
            const int y = top + row * (tile + gap);
            const uint8_t state = game.attempt_states[row][column];
            draw_solid_rect(x, y, glyph_columns, glyph_rows,
                            state ? tile_color(state) : 0xFF565758u);
            if (state == 0)
                draw_solid_rect(x + 10, y + 10,
                                glyph_columns - 2, glyph_rows - 1,
                                0xFF121213u);

            const char letter = game.attempts[row][column];
            if (letter >= 'A' && letter <= 'Z') {
                char text[2] = { letter, '\0' };
                const int offset_x = compact ? 15 : 20;
                const int offset_y = 10;
                draw_text(x + offset_x, y + offset_y,
                          compact ? 1u : 2u, 0xFFFFFFFFu, text);
            }
        }
    }
}

static int keyboard_button_width(bool compact, int row, int column)
{
    if (row == 2 && (column == 0 || column == 8))
        return compact ? 50 : 70;
    return compact ? 30 : 40;
}

static void draw_keyboard(bool compact, int top)
{
    const int gap = compact ? 4 : 8;
    const unsigned normal_cells = compact ? 3u : 4u;
    const unsigned special_cells = compact ? 5u : 7u;

    for (int row = 0; row < 3; ++row) {
        int total_width = 0;
        for (unsigned column = 0; column < key_counts[row]; ++column) {
            total_width += keyboard_button_width(compact, row, (int)column);
            if (column + 1 < key_counts[row])
                total_width += gap;
        }
        int x = ((int)screen_width - total_width) / 2;
        const int y = top + row * (compact ? 38 : 47);

        for (unsigned column = 0; column < key_counts[row]; ++column) {
            const bool special = row == 2 && (column == 0 || column == 8);
            const int width = keyboard_button_width(compact, row, (int)column);
            const bool selected = row == keyboard_row && (int)column == keyboard_column;
            const char *label = key_labels[row][column];
            uint32_t color = 0xFF818384u;
            uint32_t text_color = 0xFFFFFFFFu;

            if (label && label[0] >= 'A' && label[0] <= 'Z')
                color = keyboard_color(game.key_states[label[0] - 'A']);

            if (selected) {
                color = 0xFFE5E5E5u;
                text_color = 0xFF121213u;
            }

            draw_solid_rect(x, y, special ? special_cells : normal_cells,
                            2, color);
            if (label) {
                uint32_t text_width = 0;
                uint32_t text_height = 0;
                xsdk_text_measure(label, 1, &text_width, &text_height);
                (void)text_height;
                draw_text(x + (width - (int)text_width) / 2,
                          y + 10, 1, text_color, label);
            }
            x += width + gap;
        }
    }
}

static void draw_game(void)
{
    char day_text[48];
    (void)snprintf(day_text, sizeof day_text, "DAILY PUZZLE #%u",
                   (unsigned)(current_day_index + 1));
    draw_text(40, compact_layout ? 8 : 20,
              compact_layout ? 1u : 2u, 0xFFFFFFFFu, "360RDLE");
    draw_text((int)screen_width - 230, compact_layout ? 14 : 26,
              1, 0xFFB8B8B8u, day_text);
    draw_centered(compact_layout ? 30 : 60, 1,
                  0xFFB8B8B8u, "GUESS THE FIVE-LETTER WORD");

    draw_board(compact_layout, compact_layout ? 44 : 98);
    draw_keyboard(compact_layout, compact_layout ? 320 : 520);

    if (message_frames > 0 && status_message[0] != '\0')
        draw_centered(compact_layout ? 440 : 660, 1,
                      0xFFFFD166u, status_message);

    draw_text(16, compact_layout ? 460 : 690, 1, 0xFF9A9A9Au,
              "D-PAD / LEFT STICK MOVE   A SELECT   B DELETE   X ENTER   START STATS   Y HELP   BACK QUIT");
}

static void draw_stats(void)
{
    const unsigned panel_columns = compact_layout ? 60u : 94u;
    const unsigned panel_rows = compact_layout ? 18u : 22u;
    const int panel_width = (int)panel_columns * 10;
    const int panel_height = (int)panel_rows * 20;
    const int x = ((int)screen_width - panel_width) / 2;
    const int y = ((int)screen_height - panel_height) / 2;

    draw_solid_rect(x, y, panel_columns, panel_rows, 0xFF1D1D20u);
    uint32_t title_width = 0;
    uint32_t title_height = 0;
    xsdk_text_measure("STATISTICS", 2, &title_width, &title_height);
    (void)title_height;
    draw_text(x + (panel_width - (int)title_width) / 2,
              y + 22, 2, 0xFFFFFFFFu, "STATISTICS");

    char values[128];
    const unsigned win_rate = game.played ?
        (unsigned)((uint64_t)game.won * 100u / game.played) : 0;
    (void)snprintf(values, sizeof values,
                   "PLAYED %u   WIN %% %u   STREAK %u   BEST %u",
                   (unsigned)game.played, win_rate,
                   (unsigned)game.streak, (unsigned)game.max_streak);
    draw_text(x + 35, y + 75, 1, 0xFFFFFFFFu, values);
    draw_text(x + 35, y + 120, 1, 0xFFE0E0E0u, "GUESS DISTRIBUTION");

    unsigned maximum = 1;
    for (size_t i = 0; i < 6; ++i) {
        if (game.guess_distribution[i] > maximum)
            maximum = game.guess_distribution[i];
    }
    const unsigned bar_cells = compact_layout ? 24u : 45u;
    const int chart_y = y + 150;
    for (unsigned i = 0; i < 6; ++i) {
        const int row_y = chart_y + (int)i * 25;
        char number[8];
        char count[16];
        (void)snprintf(number, sizeof number, "%u", i + 1);
        (void)snprintf(count, sizeof count, "%u",
                       (unsigned)game.guess_distribution[i]);
        draw_text(x + 40, row_y, 1, 0xFFFFFFFFu, number);
        draw_solid_rect(x + 80, row_y, bar_cells, 1, 0xFF3A3A3Cu);
        unsigned filled = (unsigned)((uint64_t)game.guess_distribution[i] *
                                     bar_cells / maximum);
        if (game.guess_distribution[i] > 0 && filled == 0)
            filled = 1;
        if (filled > bar_cells)
            filled = bar_cells;
        if (filled)
            draw_solid_rect(x + 80, row_y, filled, 1, 0xFF538D4Eu);
        draw_text(x + 90 + (int)(bar_cells * 10), row_y,
                  1, 0xFFFFFFFFu, count);
    }

    char countdown[48];
    const time_t now = time(NULL);
    const struct tm *local = localtime(&now);
    if (local) {
        struct tm tomorrow = *local;
        ++tomorrow.tm_mday;
        tomorrow.tm_hour = 0;
        tomorrow.tm_min = 0;
        tomorrow.tm_sec = 0;
        const time_t next_midnight = mktime(&tomorrow);
        long long remaining = (long long)next_midnight - (long long)now;
        if (remaining < 0)
            remaining = 0;
        (void)snprintf(countdown, sizeof countdown,
                       "NEXT PUZZLE IN %02lld:%02lld:%02lld",
                       remaining / 3600, (remaining / 60) % 60,
                       remaining % 60);
    } else {
        (void)snprintf(countdown, sizeof countdown, "NEXT PUZZLE: MIDNIGHT");
    }
    draw_text(x + 35, y + panel_height - 65, 1,
              0xFFE0E0E0u, countdown);
    draw_text(x + 35, y + panel_height - 40, 1,
              0xFFB8B8B8u, "A RESULT   B BACK TO GAME   LB RUMBLE   BACK QUIT");
}

static void draw_result(void)
{
    char heading[48];
    (void)snprintf(heading, sizeof heading, "360RDLE #%u",
                   (unsigned)(current_day_index + 1));
    draw_centered(compact_layout ? 8 : 28,
                  compact_layout ? 1u : 2u, 0xFFFFFFFFu, heading);
    draw_board(compact_layout, compact_layout ? 42 : 95);

    char answer[64];
    (void)snprintf(answer, sizeof answer, "ANSWER: %s", current_solution);
    draw_centered(compact_layout ? 320 : 520, 2, 0xFFFFFFFFu, answer);
    draw_centered(compact_layout ? 365 : 565, 1, 0xFFB8B8B8u,
                  game.won_today ? "PUZZLE SOLVED" : "OUT OF GUESSES");
    draw_centered(compact_layout ? 455 : 680, 1,
                  0xFFB8B8B8u, "A OR B: BACK TO STATISTICS   BACK: QUIT");
}

static void draw_help(void)
{
    const unsigned columns = compact_layout ? 60u : 94u;
    const unsigned rows = compact_layout ? 18u : 22u;
    const int panel_width = (int)columns * 10;
    const int panel_height = (int)rows * 20;
    const int x = ((int)screen_width - panel_width) / 2;
    const int y = ((int)screen_height - panel_height) / 2;

    draw_solid_rect(x, y, columns, rows, 0xFF1D1D20u);
    uint32_t heading_width = 0;
    uint32_t heading_height = 0;
    xsdk_text_measure("HOW TO PLAY", 2, &heading_width, &heading_height);
    (void)heading_height;
    draw_text(x + (panel_width - (int)heading_width) / 2,
              y + 22, 2, 0xFFFFFFFFu, "HOW TO PLAY");
    draw_text(x + 30, y + 90, 1, 0xFFFFFFFFu,
              "GUESS THE HIDDEN FIVE-LETTER WORD IN SIX TRIES.");
    draw_text(x + 30, y + 125, 1, 0xFFFFFFFFu,
              "GREEN: RIGHT LETTER, RIGHT PLACE.");
    draw_text(x + 30, y + 155, 1, 0xFFFFFFFFu,
              "YELLOW: RIGHT LETTER, WRONG PLACE.");
    draw_text(x + 30, y + 185, 1, 0xFFFFFFFFu,
              "GREY: NO REMAINING MATCH FOR THAT LETTER.");
    draw_text(x + 30, y + 245, 1, 0xFFE0E0E0u,
              "D-PAD / LEFT STICK: MOVE THE KEYBOARD CURSOR");
    draw_text(x + 30, y + 275, 1, 0xFFE0E0E0u,
              "A SELECT   B DELETE   X SUBMIT   START STATS");
    draw_text(x + 30, y + 305, 1, 0xFFE0E0E0u,
              "LB TOGGLES RUMBLE. BACK SAVES AND EXITS.");
    draw_text(x + 30, y + 345, 1, 0xFFB8B8B8u,
              "THE WORD LIST IS INCLUDED; NO INTERNET IS USED.");
    draw_text(x + 30, y + panel_height - 42, 1,
              0xFFB8B8B8u, "B OR Y: BACK TO GAME");
}

static void draw_frame(uint32_t address)
{
    xsdk_gpu_set_target(screen_width, screen_height);

    switch (screen) {
    case SCREEN_GAME:
        draw_game();
        break;
    case SCREEN_STATS:
        draw_stats();
        break;
    case SCREEN_RESULT:
        draw_result();
        break;
    case SCREEN_HELP:
        draw_help();
        break;
    }

    xsdk_gpu_resolve(address, screen_width, screen_height, 0xFF18181Au);
}

int main(void)
{
    xsdk_log_write("360rdle: starting native Xbox 360 Wordle port");

    const NTSTATUS splash_status = xsdk_splash_show(SPLASH_MS);
    if (!NT_SUCCESS(splash_status))
        xsdk_log_write("360rdle: splash unavailable: 0x%08X",
                       (unsigned)splash_status);

    NTSTATUS status = xsdk_gpu_open();
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("360rdle: xsdk_gpu_open failed: 0x%08X",
                       (unsigned)status);
        return 1;
    }

    status = xsdk_text_open();
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("360rdle: xsdk_text_open failed: 0x%08X",
                       (unsigned)status);
        (void)xsdk_gpu_close();
        return 1;
    }

    status = xsdk_present_open(XSDK_DISPLAY_720P, PRESENT_BUFFERS,
                               SWAP_INTERVAL, &screen_width, &screen_height);
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("360rdle: xsdk_present_open failed: 0x%08X",
                       (unsigned)status);
        xsdk_text_close();
        (void)xsdk_gpu_close();
        return 1;
    }

    compact_layout = screen_width < 1000 || screen_height < 600;
    xsdk_log_write("360rdle: display %ux%u%s",
                   (unsigned)screen_width, (unsigned)screen_height,
                   compact_layout ? " (compact layout)" : " (720p layout)");

    load_game();

    /* XSDK resolve both presents the current eDRAM and clears it for the next frame. */
    uint32_t initial_address = 0;
    status = xsdk_present_begin(&initial_address, BEGIN_TIMEOUT_MS);
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("360rdle: initial xsdk_present_begin failed: 0x%08X",
                       (unsigned)status);
        xsdk_present_close();
        xsdk_text_close();
        (void)xsdk_gpu_close();
        return 1;
    }
    xsdk_gpu_resolve(initial_address, screen_width, screen_height, 0xFF18181Au);
    xsdk_present_end();

    while (running) {
        update_day();
        update_rumble();
        if (message_frames > 0)
            --message_frames;

        INPUT_STATE input = { 0 };
        if (XamInputGetState(0, 0, &input) != ERROR_SUCCESS)
            input = (INPUT_STATE){ 0 };
        process_input(&input);
        if (!running)
            break;

        uint32_t address = 0;
        status = xsdk_present_begin(&address, BEGIN_TIMEOUT_MS);
        if (!NT_SUCCESS(status)) {
            xsdk_log_write("360rdle: xsdk_present_begin failed: 0x%08X",
                           (unsigned)status);
            break;
        }
        draw_frame(address);
        xsdk_present_end();
    }

    save_game();
    set_rumble(false);
    xsdk_present_close();
    xsdk_text_close();
    status = xsdk_gpu_close();
    if (!NT_SUCCESS(status))
        xsdk_log_write("360rdle: xsdk_gpu_close failed: 0x%08X",
                       (unsigned)status);
    xsdk_log_write("360rdle: exiting");
    return 0;
}
