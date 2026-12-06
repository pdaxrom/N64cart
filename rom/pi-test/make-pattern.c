#include <stdint.h>
#include <stdio.h>

#include "pattern.h"

int main(void)
{
    for (uint32_t i = 0; i < PI_DATA_SIZE / 4; i++) {
        uint32_t word = pattern_word(i);
        uint8_t bytes[] = {word >> 24, word >> 16, word >> 8, word};
        if (fwrite(bytes, 1, sizeof(bytes), stdout) != sizeof(bytes))
            return 1;
    }
    return fflush(stdout) != 0;
}
