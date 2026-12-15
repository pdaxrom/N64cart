/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/romfs_mgr.h"

#define CHEATS_DIR         "/cheats"
#define CHEATS_MAX_ENTRIES 64
#define CHEATS_MAX_LINES   256
#define CHEATS_NAME_MAX    48

typedef struct {
    uint32_t addr;
    uint16_t val;
} cheat_code_line_t;

typedef struct {
    char name[CHEATS_NAME_MAX];
    uint16_t first_line;
    uint16_t line_count;
    bool enabled;
} cheat_entry_t;

typedef struct {
    char rom_path[ROMFS_MGR_PATH_MAX];
    char cheat_path[ROMFS_MGR_PATH_MAX];
    bool file_exists;
    cheat_entry_t entries[CHEATS_MAX_ENTRIES];
    int entry_count;
    cheat_code_line_t lines[CHEATS_MAX_LINES];
    int line_count;
} cheat_list_t;

void cheats_default_path(const char *rom_path, char *out_path, size_t out_size);
bool cheats_find_file(const char *rom_path, const char *game_id, char *out_path, size_t out_size);
bool cheats_parse_code_line(const char *text, uint32_t *out_addr, uint16_t *out_val);
bool cheats_load_for_rom(const char *rom_path, const char *game_id, cheat_list_t *list);
bool cheats_save(cheat_list_t *list);
bool cheats_add_entry(cheat_list_t *list, const char *name,
                      const cheat_code_line_t *codes, int count, bool enabled);
bool cheats_delete_entry(cheat_list_t *list, int index);
int cheats_count_enabled(const cheat_list_t *list);
int cheats_build_boot_lists(const cheat_list_t *list,
                            uint32_t *boot_codes, int max_boot_pairs,
                            uint32_t *ingame_codes, int max_ingame_pairs,
                            int *out_boot_count, int *out_ingame_count);
