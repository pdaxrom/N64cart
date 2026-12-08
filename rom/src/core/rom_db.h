/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

enum {
    ROM_SAVE_NONE       = 0,
    ROM_SAVE_SRAM_256K  = 1,
    ROM_SAVE_SRAM_1M    = 2,
    ROM_SAVE_EEPROM_4K  = 3,
    ROM_SAVE_EEPROM_16K = 4,
    ROM_SAVE_FLASH_1M   = 5,
    ROM_SAVE_SRAM_768K  = 6,
};

/*
 * Look up save type for an N64 ROM by its 3-character game ID (header 0x3B..0x3D),
 * region code (header 0x3E), and ROM revision (header 0x3F).
 *
 * Returns true if the ROM is in the commercial database (with *save_type_out set
 * to ROM_SAVE_NONE for games with no on-cart save / Controller Pak only).
 * Returns false for unknown / homebrew ROMs.
 */
bool rom_db_lookup(const char id3[3], char region, uint8_t revision, int *save_type_out);

/* Human-readable save type description. */
const char *rom_db_save_name(int save_type);
