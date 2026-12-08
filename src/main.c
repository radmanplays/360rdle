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
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "wordle_logic.h"

#include "xsdk/gpu.h"
#include "xsdk/kernel.h"
#include "xsdk/log.h"
#include "xsdk/present.h"
#include "xsdk/splash.h"
#include "xsdk/xam.h"
#include "smooth_font.h"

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

#define LEGACY_SAVE_PATH "game:\\360rdle.sav"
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
    /* reserved[0]: 1 means a v1 save uses the original port's zero-based answer mapping. */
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
static XsdkSave persistent_save;
static bool persistent_save_mounted;
static char save_path[64] = LEGACY_SAVE_PATH;
static uint32_t current_day_index;
static const char *current_solution;
static uint32_t screen_width = 1280;
static uint32_t screen_height = 720;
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
static float stats_progress;
static bool stats_closing;
static float selection_pop;

static const char *const key_labels[3][10] = {
    { "q", "w", "e", "r", "t", "y", "u", "i", "o", "p" },
    { "a", "s", "d", "f", "g", "h", "j", "k", "l", NULL },
    { "enter", "z", "x", "c", "v", "b", "n", "m", "< (B)", NULL }
};
static const unsigned key_counts[3] = { 10, 9, 9 };

static void open_stats(void)
{
    screen = SCREEN_STATS;
    stats_closing = false;
    stats_progress = 0.0f;
}

static void close_stats(void)
{
    stats_closing = true;
}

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

static const char *solution_for_day(uint32_t day_index)
{
    if (game.reserved[0])
        return RDL_SOLUTIONS[day_index % RDL_SOLUTION_COUNT];
    return RDL_SOLUTIONS[(day_index == 0 ? 0 : day_index - 1) % RDL_SOLUTION_COUNT];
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
    game.reserved[0] = 0;
    game.reserved[1] = 0;
    game.reserved[2] = 0;
    current_day_index = day_index;
    current_solution = solution_for_day(day_index);
    screen = SCREEN_GAME;
    keyboard_row = 0;
    keyboard_column = 0;
    show_message("A NEW DAILY PUZZLE IS READY");
    xsdk_log_write("360rdle: loaded daily puzzle %u", (unsigned)(day_index + 1));
}

static bool valid_save(const GameSave *candidate)
{
    if (candidate->magic != 0x36305244u ||
        (candidate->version != 1u && candidate->version != 2u))
        return false;
    if (candidate->reserved[0] > 1u)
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
    game.version = 2u;
    game.checksum = save_checksum(&game);
    FILE *file = fopen(save_path, "wb");
    if (!file) {
        xsdk_log_write("360rdle: could not open %s for writing", save_path);
        return;
    }
    const size_t written = fwrite(&game, 1, sizeof game, file);
    const int flush_result = fflush(file);
    const int sync_result = flush_result == 0 ? fsync(fileno(file)) : -1;
    const int close_result = fclose(file);
    if (written != sizeof game || flush_result != 0 || sync_result != 0 || close_result != 0)
        xsdk_log_write("360rdle: save write failed (%u/%u bytes; flush %d, sync %d, close %d)",
                       (unsigned)written, (unsigned)sizeof game, flush_result, sync_result, close_result);
}

static void mount_persistent_save(void)
{
    uint32_t user_index = XSDK_XAM_USER_NONE;
    char gamertag[XSDK_XAM_GAMERTAG_BYTES];
    const uint32_t user_result = xsdk_xam_signed_in_user(&user_index, gamertag);
    if (user_result != ERROR_SUCCESS && user_result != ERROR_NO_SUCH_USER)
        xsdk_log_write("360rdle: could not read signed-in profile: 0x%08X", (unsigned)user_result);

    uint32_t result = xsdk_save_mount(
        &persistent_save, user_index, "save", "360rdle", u"360rdle Save Data");
    while (result == ERROR_IO_PENDING || result == ERROR_IO_INCOMPLETE)
        result = xsdk_save_wait(&persistent_save, 5000);

    if (result == ERROR_SUCCESS) {
        (void)snprintf(save_path, sizeof save_path, "save:/360rdle.sav");
        persistent_save_mounted = true;
        xsdk_log_write("360rdle: mounted title save package for %s (%s)",
                       gamertag[0] ? gamertag : "no signed-in profile", save_path);
    } else {
        (void)snprintf(save_path, sizeof save_path, "%s", LEGACY_SAVE_PATH);
        xsdk_log_write("360rdle: XAM save mount failed: 0x%08X; using launch-folder fallback %s",
                       (unsigned)result, save_path);
    }
}

static void unmount_persistent_save(void)
{
    if (!persistent_save_mounted)
        return;

    uint32_t result = xsdk_save_unmount(&persistent_save);
    while (result == ERROR_IO_PENDING || result == ERROR_IO_INCOMPLETE)
        result = xsdk_save_wait(&persistent_save, 5000);

    if (result != ERROR_SUCCESS || persistent_save.flush_result != ERROR_SUCCESS)
        xsdk_log_write("360rdle: save package unmount failed: 0x%08X, flush 0x%08X",
                       (unsigned)result, (unsigned)persistent_save.flush_result);
    else
        xsdk_log_write("360rdle: save package flushed and unmounted");
    persistent_save_mounted = false;
}

static void load_game(void)
{
    memset(&game, 0, sizeof game);
    game.magic = 0x36305244u;
    game.version = 2u;
    game.day_index = UINT32_MAX;
    game.rumble_enabled = 1;

    const char *loaded_from = save_path;
    FILE *file = fopen(save_path, "rb");
    if (!file && strcmp(save_path, LEGACY_SAVE_PATH) != 0) {
        /* Migrate saves written by earlier 360rdle builds beside the XEX. */
        file = fopen(LEGACY_SAVE_PATH, "rb");
        if (file)
            loaded_from = LEGACY_SAVE_PATH;
    }
    if (file) {
        GameSave candidate;
        const size_t read = fread(&candidate, 1, sizeof candidate, file);
        (void)fclose(file);
        if (read == sizeof candidate && valid_save(&candidate)) {
            game = candidate;
            const bool old_version = candidate.version == 1u;
            if (old_version) {
                /* Keep the original answer association for an in-progress or completed v1 board. */
                game.version = 2u;
                game.reserved[0] = 1u;
            }
            xsdk_log_write("360rdle: loaded save from %s (day %u, completed %u, version %u)",
                           loaded_from, (unsigned)game.day_index, (unsigned)game.completed,
                           (unsigned)candidate.version);
            if (old_version || strcmp(loaded_from, save_path) != 0) {
                xsdk_log_write("360rdle: migrating save into current title save format");
                save_game();
            }
        } else {
            xsdk_log_write("360rdle: ignored invalid save from %s (%u bytes)",
                           loaded_from, (unsigned)read);
        }
    } else {
        xsdk_log_write("360rdle: no existing save at %s", save_path);
    }

    current_day_index = get_day_index();
    if (game.day_index != current_day_index) {
        reset_daily_game(current_day_index);
    } else {
        current_solution = solution_for_day(current_day_index);
        /* Match the Wii version: reopening a completed daily puzzle starts at its stats screen. */
        if (game.completed)
            open_stats();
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
        open_stats();
        show_message("PUZZLE SOLVED");
        rumble_pulse();
    } else if (game.current_attempt == 5) {
        game.completed = 1;
        game.won_today = 0;
        ++game.played;
        game.streak = 0;
        open_stats();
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
        if (label && label[0] >= 'a' && label[0] <= 'z')
            add_letter((char)(label[0] - 'a' + 'A'));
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
    selection_pop = 0.0f;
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
            open_stats();
        if (pressed & INPUT_GAMEPAD_Y)
            screen = SCREEN_HELP;
        break;
    case SCREEN_STATS:
        if (pressed & INPUT_GAMEPAD_B) {
            close_stats();
        } else if ((pressed & INPUT_GAMEPAD_A) && game.completed) {
            screen = SCREEN_RESULT;
            stats_closing = false;
            stats_progress = 1.0f;
        }
        break;
    case SCREEN_RESULT:
        if (pressed & (INPUT_GAMEPAD_A | INPUT_GAMEPAD_B)) {
            screen = SCREEN_STATS;
            stats_closing = false;
            stats_progress = 1.0f;
        }
        break;
    case SCREEN_HELP:
        if (pressed & (INPUT_GAMEPAD_B | INPUT_GAMEPAD_Y))
            screen = SCREEN_GAME;
        break;
    }
}

static float layout_scale(void)
{
    const float sx = (float)screen_width / 640.0f;
    const float sy = (float)screen_height / 480.0f;
    return sx < sy ? sx : sy;
}

static float layout_offset_x(void)
{
    return ((float)screen_width - 640.0f * layout_scale()) * 0.5f;
}

static float layout_offset_y(void)
{
    return ((float)screen_height - 480.0f * layout_scale()) * 0.5f;
}

static float px_x(float x)
{
    return layout_offset_x() + x * layout_scale();
}

static float px_y(float y)
{
    return layout_offset_y() + y * layout_scale();
}

static void draw_text(int x, int y, uint32_t style, uint32_t color, const char *text)
{
    rdl_font_draw((int32_t)px_x((float)x), (int32_t)px_y((float)y),
                  style, layout_scale(), color, text);
}

static void draw_centered(int y, uint32_t style, uint32_t color, const char *text)
{
    uint32_t width = 0;
    uint32_t height = 0;
    const float scale = layout_scale();
    rdl_font_measure(style, scale, text, &width, &height);
    (void)height;
    const float x = layout_offset_x() + (640.0f * scale - (float)width) * 0.5f;
    rdl_font_draw((int32_t)x, (int32_t)px_y((float)y), style, scale, color, text);
}

static void draw_shadow_text(int x, int y, uint32_t style, uint32_t color, const char *text)
{
    draw_text(x + 1, y + 1, style, 0xFF000000u, text);
    draw_text(x, y, style, color, text);
}

static void draw_rect(float x, float y, float width, float height, uint32_t color)
{
    const float scale = layout_scale();
    rdl_font_rect(px_x(x), px_y(y), width * scale, height * scale, color);
}

static void draw_outline(float x, float y, float width, float height, float thickness, uint32_t color)
{
    const float scale = layout_scale();
    rdl_font_outline(px_x(x), px_y(y), width * scale, height * scale, thickness * scale, color);
}

static void draw_round_rect(float x, float y, float width, float height, uint32_t color)
{
    const float scale = layout_scale();
    rdl_font_round_rect(px_x(x), px_y(y), width * scale, height * scale, color);
}

static uint32_t lighten_color(uint32_t color, unsigned amount)
{
    uint32_t red = (color >> 16) & 0xFFu;
    uint32_t green = (color >> 8) & 0xFFu;
    uint32_t blue = color & 0xFFu;
    red = red + amount > 255u ? 255u : red + amount;
    green = green + amount > 255u ? 255u : green + amount;
    blue = blue + amount > 255u ? 255u : blue + amount;
    return (color & 0xFF000000u) | red << 16 | green << 8 | blue;
}

static void draw_keyboard_label(
    float x, float y, float scale, const char *label, uint32_t color)
{
    const float center_x = x + 24.0f;
    const float center_y = y + 16.0f;
    const float label_x = center_x + (4.0f - 24.0f) * scale;
    const float label_y = center_y + (14.0f - 16.0f) * scale;
    const float font_scale = layout_scale() * scale;
    rdl_font_draw((int32_t)px_x(label_x + 1.0f), (int32_t)px_y(label_y + 1.0f),
                  RDL_FONT_BODY, font_scale, 0xFF000000u, label);
    rdl_font_draw((int32_t)px_x(label_x), (int32_t)px_y(label_y),
                  RDL_FONT_BODY, font_scale, color, label);
}

static void draw_text_in_rect(
    float x, float y, float width, float height, uint32_t style, uint32_t color, const char *text)
{
    uint32_t text_width = 0;
    uint32_t text_height = 0;
    const float scale = layout_scale();
    rdl_font_measure(style, scale, text, &text_width, &text_height);
    const float draw_x = px_x(x) + (width * scale - (float)text_width) * 0.5f;
    const float draw_y = px_y(y) + (height * scale - (float)text_height) * 0.5f;
    rdl_font_draw((int32_t)draw_x, (int32_t)draw_y, style, scale, color, text);
}

static uint32_t tile_color(uint8_t state)
{
    switch (state) {
    case 1: return 0xFF3A3A3Cu;
    case 2: return 0xFFB59F3Bu;
    case 3: return 0xFF538D4Eu;
    default: return 0xFF818384u;
    }
}

typedef struct {
    float x;
    float y;
    float speed;
    const char *word;
} Floater;

static Floater floaters[32];
static unsigned floater_spawn_frames;

static void spawn_floater(void)
{
    for (size_t i = 0; i < sizeof floaters / sizeof floaters[0]; ++i) {
        if (!floaters[i].word) {
            floaters[i].x = 640.0f;
            floaters[i].y = (float)(rand() % 481);
            floaters[i].speed = (float)(10 + rand() % 11) / 60.0f;
            floaters[i].word = RDL_VALID_WORDS[(unsigned)rand() % RDL_VALID_WORD_COUNT];
            return;
        }
    }
}

static void init_floaters(void)
{
    memset(floaters, 0, sizeof floaters);
    floater_spawn_frames = 0;
    spawn_floater();
}

static void update_floaters(void)
{
    if (++floater_spawn_frames >= 180u) {
        floater_spawn_frames = 0;
        spawn_floater();
    }

    for (size_t i = 0; i < sizeof floaters / sizeof floaters[0]; ++i) {
        if (!floaters[i].word)
            continue;
        floaters[i].x -= floaters[i].speed;
        if (floaters[i].x < -110.0f)
            floaters[i].word = NULL;
    }
}

static void draw_board(bool result_only)
{
    for (int row = 0; row < 6; ++row) {
        for (int column = 0; column < 5; ++column) {
            const float x = 172.0f + (float)column * 60.0f;
            const float y = (result_only ? 60.0f : 5.0f) + (float)row * 60.0f;
            const uint8_t state = game.attempt_states[row][column];

            if (state != 0 || result_only) {
                draw_rect(x, y, 55.0f, 55.0f, tile_color(state));
            } else {
                draw_rect(x, y, 55.0f, 55.0f, 0xFF181818u);
                draw_outline(x, y, 55.0f, 55.0f, 1.4f, 0xFF818384u);
            }

            if (result_only)
                continue;
            const char letter = game.attempts[row][column];
            if (letter >= 'A' && letter <= 'Z') {
                char text[2] = { letter, '\0' };
                draw_text_in_rect(x + 1.0f, y + 1.0f, 55.0f, 55.0f,
                                  RDL_FONT_TILE, 0xFF000000u, text);
                draw_text_in_rect(x, y, 55.0f, 55.0f,
                                  RDL_FONT_TILE, 0xFFFFFFFFu, text);
            }
        }
    }
}

static void draw_keyboard(void)
{
    for (int row = 0; row < 3; ++row) {
        const int start = (641 - 53 * ((int)key_counts[row] + 2)) / 2;
        const int y = 330 + (row + 1) * 37;
        for (unsigned column = 0; column < key_counts[row]; ++column) {
            const int x = start + ((int)column + 1) * 53;
            const bool selected = row == keyboard_row && (int)column == keyboard_column;
            const char *label = key_labels[row][column];
            uint32_t color = 0xFF818384u;

            if (label && label[0] >= 'a' && label[0] <= 'z')
                color = tile_color(game.key_states[label[0] - 'a']);

            float button_x = (float)x;
            float button_y = (float)y;
            float button_width = 48.0f;
            float button_height = 32.0f;
            float pulse = 1.0f;
            if (selected) {
                pulse = 1.0f + 0.25f * selection_pop;
                button_width *= pulse;
                button_height *= pulse;
                button_x -= (button_width - 48.0f) * 0.5f;
                button_y -= (button_height - 32.0f) * 0.5f;
                color = lighten_color(color, 24u);
            }

            draw_round_rect(button_x, button_y, button_width, button_height, color);
            if (label)
                draw_keyboard_label(button_x, button_y, pulse, label, 0xFFFFFFFFu);
        }
    }
}

static void draw_widescreen_margins(void)
{
    const float scale = layout_scale();
    const float margin = layout_offset_x();
    if (margin < 48.0f)
        return;

    static const char *const left_words[] = { "WORDLE", "LETTERS", "GUESS" };
    static const char *const right_words[] = { "WIIRDLE", "PUZZLE", "DAILY" };
    const int rows[] = { 142, 284, 412 };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; ++i) {
        rdl_font_draw(18, (int32_t)(layout_offset_y() + (float)rows[i] * scale),
                      RDL_FONT_BODY, 1.0f, 0xFF080808u, left_words[i]);
        uint32_t width = 0;
        uint32_t height = 0;
        rdl_font_measure(RDL_FONT_BODY, 1.0f, right_words[i], &width, &height);
        (void)height;
        rdl_font_draw((int32_t)((float)screen_width - margin +
                      (margin - (float)width) * 0.5f),
                      (int32_t)(layout_offset_y() + (float)rows[i] * scale),
                      RDL_FONT_BODY, 1.0f, 0xFF080808u, right_words[i]);
    }
}

static void draw_game(void)
{
    draw_widescreen_margins();
    for (size_t i = 0; i < sizeof floaters / sizeof floaters[0]; ++i) {
        if (floaters[i].word)
            draw_text((int)floaters[i].x, (int)floaters[i].y,
                      RDL_FONT_TILE, 0xFF000000u, floaters[i].word);
    }

    draw_text(30, 27, RDL_FONT_TITLE, 0xFFFFFFFFu, "360RDLE");
    draw_text(92, 43, RDL_FONT_BODY, 0xFFB8B8B8u, "v1.0.0");
    draw_text(10, 82, RDL_FONT_BODY, 0xFFFFFFFFu, "Press START to view stats");
    draw_text(10, 95, RDL_FONT_BODY, 0xFFFFFFFFu, "and change settings");

    draw_text(480, 17, RDL_FONT_BODY, 0xFFFFFFFFu, "==Credits==");
    draw_text(480, 43, RDL_FONT_BODY, 0xFFFFFFFFu, "By HTV04");
    draw_text(480, 56, RDL_FONT_BODY, 0xFFFFFFFFu, "Powered by XSDK");
    draw_text(480, 82, RDL_FONT_BODY, 0xFFFFFFFFu, "\"Wordle\" by Josh Wardle");
    draw_text(480, 95, RDL_FONT_BODY, 0xFFFFFFFFu, "and The New York Times");
    draw_text(480, 120, RDL_FONT_BODY, 0xFFB8B8B8u, "Xbox 360 port by radmanplays");

    draw_board(false);
    draw_keyboard();

    if (message_frames > 0 && status_message[0] != '\0')
        draw_centered(315, RDL_FONT_BODY, 0xFFFFD166u, status_message);
}

static void draw_stats(void)
{
    const float remaining = 1.0f - stats_progress;
    const float slide = -480.0f * remaining * remaining * remaining;
    const float panel_y = 80.0f + slide;
    const uint32_t fade_alpha = (uint32_t)(stats_progress * 64.0f);

    draw_rect(0.0f, 0.0f, 640.0f, 480.0f, fade_alpha << 24);
    draw_rect(106.0f, panel_y, 426.0f, 320.0f, 0xFF818384u);
    draw_outline(106.0f, panel_y, 426.0f, 320.0f, 1.0f, 0xFF626465u);
    draw_centered((int)panel_y + 20, RDL_FONT_TITLE, 0xFFFFFFFFu, "Statistics");

    const unsigned win_rate = game.played ?
        (unsigned)((uint64_t)game.won * 100u / game.played) : 0;
    const unsigned stat_values[4] = {
        (unsigned)game.played, win_rate, (unsigned)game.streak, (unsigned)game.max_streak
    };
    const int stat_x[4] = { 176, 249, 323, 396 };
    const char *const labels[4] = { "Played", "% Won", "Streak", "Max Streak" };
    char value[32];
    for (unsigned i = 0; i < 4; ++i) {
        (void)snprintf(value, sizeof value, "%u", stat_values[i]);
        draw_shadow_text(stat_x[i], (int)panel_y + 70,
                         RDL_FONT_TILE, 0xFFFFFFFFu, value);
        draw_shadow_text(stat_x[i], (int)panel_y + 90,
                         RDL_FONT_BODY, 0xFFFFFFFFu, labels[i]);
    }

    draw_shadow_text(156, (int)panel_y + 100,
                     RDL_FONT_BODY, 0xFFFFFFFFu, "Guess distribution");

    unsigned maximum = 0;
    unsigned maximum_index = 0;
    for (unsigned i = 0; i < 6; ++i) {
        const unsigned count = (unsigned)game.guess_distribution[i];
        if (count > maximum) {
            maximum = count;
            maximum_index = i;
        }
    }

    for (unsigned i = 0; i < 6; ++i) {
        const unsigned count = (unsigned)game.guess_distribution[i];
        const float fraction = maximum ? (float)count / (float)maximum : 0.0f;
        const float bar_width = 15.0f + 298.0f * fraction;
        const float bar_y = panel_y + 111.0f + (float)i * 20.0f;
        char number[8];
        char count_text[16];
        (void)snprintf(number, sizeof number, "%u", i + 1);
        (void)snprintf(count_text, sizeof count_text, "%u", count);

        draw_shadow_text(156, (int)bar_y + 9,
                         RDL_FONT_BODY, 0xFFFFFFFFu, number);
        const uint32_t bar_color = maximum && i == maximum_index ?
            0xFF538D4Eu : 0xFF3A3A3Cu;
        draw_rect(166.0f, bar_y, bar_width, 10.0f, bar_color);
        draw_shadow_text((int)(184.0f + 298.0f * fraction), (int)bar_y + 9,
                         RDL_FONT_BODY, 0xFFFFFFFFu, count_text);
    }

    const time_t now = time(NULL);
    const struct tm *local = localtime(&now);
    char countdown[24];
    if (local) {
        struct tm tomorrow = *local;
        ++tomorrow.tm_mday;
        tomorrow.tm_hour = 0;
        tomorrow.tm_min = 0;
        tomorrow.tm_sec = 0;
        const time_t midnight = mktime(&tomorrow);
        long long seconds = (long long)midnight - (long long)now;
        if (seconds < 0)
            seconds = 0;
        (void)snprintf(countdown, sizeof countdown, "%02lld:%02lld:%02lld",
                       seconds / 3600, (seconds / 60) % 60, seconds % 60);
    } else {
        (void)snprintf(countdown, sizeof countdown, "--:--:--");
    }
    draw_shadow_text(156, (int)panel_y + 250,
                     RDL_FONT_BODY, 0xFFFFFFFFu, "Next 360rdle:");
    draw_shadow_text(241, (int)panel_y + 247,
                     RDL_FONT_TITLE, 0xFFFFFFFFu, countdown);
    draw_shadow_text(156, (int)panel_y + 274,
                     RDL_FONT_BODY, 0xFFFFFFFFu, "==Controls==");
    if (game.completed)
        draw_shadow_text(156, (int)panel_y + 287,
                         RDL_FONT_BODY, 0xFFFFFFFFu, "A: Results    B: Return to game    BACK: Exit");
    else
        draw_shadow_text(156, (int)panel_y + 287,
                         RDL_FONT_BODY, 0xFFFFFFFFu, "B: Return to game    BACK: Exit");
    draw_shadow_text(156, (int)panel_y + 300,
                     RDL_FONT_BODY, 0xFFFFFFFFu,
                     game.rumble_enabled ? "LB: Toggle rumble (enabled)" : "LB: Toggle rumble (disabled)");
}

static void draw_result(void)
{
    char heading[64];
    const unsigned puzzle_number = game.reserved[0] ?
        current_day_index + 1 : (current_day_index == 0 ? 1 : current_day_index);
    (void)snprintf(heading, sizeof heading, "360rdle #%u: %s",
                   puzzle_number, current_solution);
    draw_centered(38, RDL_FONT_TITLE, 0xFFFFFFFFu, heading);
    draw_board(true);
    draw_text(115, 455, RDL_FONT_BODY, 0xFFFFFFFFu, "github.com/radmanplays/360rdle");
    draw_text(500, 455, RDL_FONT_BODY, 0xFFFFFFFFu, "A / B: Back");
}

static void draw_help(void)
{
    draw_rect(0.0f, 0.0f, 640.0f, 480.0f, 0x99000000u);
    draw_rect(106.0f, 80.0f, 428.0f, 320.0f, 0xFF242426u);
    draw_outline(106.0f, 80.0f, 428.0f, 320.0f, 2.0f, 0xFF656565u);
    draw_centered(97, RDL_FONT_TITLE, 0xFFFFFFFFu, "How to Play");
    draw_text(132, 150, RDL_FONT_BODY, 0xFFFFFFFFu, "Guess the hidden five-letter word in six tries.");
    draw_text(132, 182, RDL_FONT_BODY, 0xFF538D4Eu, "GREEN: Right letter, right place.");
    draw_text(132, 208, RDL_FONT_BODY, 0xFFB59F3Bu, "YELLOW: Right letter, wrong place.");
    draw_text(132, 234, RDL_FONT_BODY, 0xFFB8B8B8u, "GREY: No remaining match for that letter.");
    draw_text(132, 278, RDL_FONT_BODY, 0xFFE0E0E0u, "D-PAD / LEFT STICK: Move keyboard cursor");
    draw_text(132, 304, RDL_FONT_BODY, 0xFFE0E0E0u, "A: Select    B: Delete    X: Submit");
    draw_text(132, 330, RDL_FONT_BODY, 0xFFE0E0E0u, "START: Stats    LB: Toggle rumble");
    draw_centered(371, RDL_FONT_BODY, 0xFFB8B8B8u, "B or Y: Back to game");
}

static void draw_frame(uint32_t address)
{
    xsdk_gpu_set_target(screen_width, screen_height);
    switch (screen) {
    case SCREEN_GAME:
        draw_game();
        break;
    case SCREEN_STATS:
        draw_game();
        draw_stats();
        break;
    case SCREEN_RESULT:
        draw_result();
        break;
    case SCREEN_HELP:
        draw_game();
        draw_help();
        break;
    }
    xsdk_gpu_resolve(address, screen_width, screen_height, 0xFF181818u);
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

    status = xsdk_present_open(XSDK_DISPLAY_720P, PRESENT_BUFFERS,
                               SWAP_INTERVAL, &screen_width, &screen_height);
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("360rdle: xsdk_present_open failed: 0x%08X",
                       (unsigned)status);
        (void)xsdk_gpu_close();
        return 1;
    }

    status = rdl_font_open(screen_width, screen_height);
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("360rdle: antialiased font initialization failed: 0x%08X",
                       (unsigned)status);
        xsdk_present_close();
        (void)xsdk_gpu_close();
        return 1;
    }

    xsdk_log_write("360rdle: display %ux%u; UI layout scale %.2f",
                   (unsigned)screen_width, (unsigned)screen_height, layout_scale());
    srand((unsigned)time(NULL));
    init_floaters();

    mount_persistent_save();
    load_game();

    /* XSDK resolve both presents the current eDRAM and clears it for the next frame. */
    uint32_t initial_address = 0;
    status = xsdk_present_begin(&initial_address, BEGIN_TIMEOUT_MS);
    if (!NT_SUCCESS(status)) {
        xsdk_log_write("360rdle: initial xsdk_present_begin failed: 0x%08X",
                       (unsigned)status);
        unmount_persistent_save();
        xsdk_present_close();
        rdl_font_close();
        (void)xsdk_gpu_close();
        return 1;
    }
    xsdk_gpu_resolve(initial_address, screen_width, screen_height, 0xFF181818u);
    xsdk_present_end();

    while (running) {
        update_day();
        update_rumble();
        update_floaters();
        if (screen == SCREEN_STATS) {
            if (stats_closing) {
                stats_progress -= 1.0f / 15.0f;
                if (stats_progress <= 0.0f) {
                    stats_progress = 0.0f;
                    stats_closing = false;
                    screen = SCREEN_GAME;
                }
            } else if (stats_progress < 1.0f) {
                stats_progress += 1.0f / 30.0f;
                if (stats_progress > 1.0f)
                    stats_progress = 1.0f;
            }
        }
        if (selection_pop < 1.0f) {
            selection_pop += 1.0f / 6.0f;
            if (selection_pop > 1.0f)
                selection_pop = 1.0f;
        }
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
    unmount_persistent_save();
    xsdk_present_close();
    rdl_font_close();
    status = xsdk_gpu_close();
    if (!NT_SUCCESS(status))
        xsdk_log_write("360rdle: xsdk_gpu_close failed: 0x%08X",
                       (unsigned)status);
    xsdk_log_write("360rdle: exiting");
    return 0;
}
