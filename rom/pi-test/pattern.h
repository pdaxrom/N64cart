#ifndef PI_TEST_PATTERN_H
#define PI_TEST_PATTERN_H

#include <stdint.h>

#define PI_DATA_SIZE (6u * 1024u * 1024u)

/* Odd multipliers and XOR shifts give each word index a distinct value. */
static inline uint32_t pattern_word(uint32_t index)
{
    uint32_t x = index + 0x91e10da5u;
    x ^= x >> 16;
    x *= 0x85ebca6bu;
    x ^= x >> 13;
    x *= 0xc2b2ae35u;
    return x ^ (x >> 16);
}

#endif
