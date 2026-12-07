/* 360rdle word validation and scoring. GPL-3.0-or-later. */
#ifndef RDL_WORDLE_LOGIC_H
#define RDL_WORDLE_LOGIC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "word_lists.h"

static inline bool rdl_is_valid_word(const char word[6])
{
    size_t low = 0;
    size_t high = RDL_VALID_WORD_COUNT;
    while (low < high) {
        const size_t middle = low + (high - low) / 2;
        const int order = memcmp(word, RDL_VALID_WORDS[middle], 5);
        if (order == 0) return true;
        if (order < 0) high = middle;
        else low = middle + 1;
    }
    return false;
}

/* States: 1 absent, 2 present elsewhere, 3 exact position. */
static inline void rdl_evaluate_guess(const char solution[6], const char guess[6], uint8_t states[5])
{
    uint8_t solution_counts[26] = { 0 };
    uint8_t used_counts[26] = { 0 };
    for (size_t i = 0; i < 5; ++i) {
        const unsigned letter = (unsigned)(solution[i] - 'A');
        if (letter < 26) ++solution_counts[letter];
    }
    for (size_t i = 0; i < 5; ++i) {
        if (guess[i] == solution[i]) {
            const unsigned letter = (unsigned)(guess[i] - 'A');
            states[i] = 3;
            if (letter < 26) ++used_counts[letter];
        } else states[i] = 0;
    }
    for (size_t i = 0; i < 5; ++i) {
        if (states[i] != 0) continue;
        const unsigned letter = (unsigned)(guess[i] - 'A');
        if (letter < 26 && used_counts[letter] < solution_counts[letter]) {
            states[i] = 2;
            ++used_counts[letter];
        } else states[i] = 1;
    }
}

#endif
