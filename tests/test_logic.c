#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "wordle_logic.h"

int main(void)
{
    uint8_t states[5] = { 0 };
    rdl_evaluate_guess("CRANE", "CRANE", states);
    for (size_t i = 0; i < 5; ++i) assert(states[i] == 3);
    rdl_evaluate_guess("APPLE", "PAPAL", states);
    const uint8_t expected[5] = { 2, 2, 3, 1, 2 };
    assert(memcmp(states, expected, sizeof expected) == 0);
    rdl_evaluate_guess("LEVEL", "LELEE", states);
    const uint8_t duplicate_expected[5] = { 3, 3, 2, 3, 1 };
    assert(memcmp(states, duplicate_expected, sizeof duplicate_expected) == 0);
    assert(rdl_is_valid_word("CRANE"));
    assert(rdl_is_valid_word("AWARE"));
    assert(rdl_is_valid_word("ZULUS"));
    assert(RDL_VALID_WORD_COUNT == 6508u);
    assert(RDL_SOURCE_WORD_COUNT == 6479u);
    assert(!rdl_is_valid_word("ZZZZZ"));
    for (size_t i = 0; i < RDL_VALID_WORD_COUNT; ++i) {
        assert(strlen(RDL_VALID_WORDS[i]) == 5);
        if (i) assert(strcmp(RDL_VALID_WORDS[i - 1], RDL_VALID_WORDS[i]) < 0);
    }
    for (size_t i = 0; i < RDL_SOLUTION_COUNT; ++i) {
        assert(strlen(RDL_SOLUTIONS[i]) == 5);
        assert(rdl_is_valid_word(RDL_SOLUTIONS[i]));
    }
    printf("360rdle logic: %u words, %u answers; all tests passed\n",
           (unsigned)RDL_VALID_WORD_COUNT, (unsigned)RDL_SOLUTION_COUNT);
    return 0;
}
