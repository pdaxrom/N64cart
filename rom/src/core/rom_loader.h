/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "core/cheats.h"

typedef enum {
    ROM_FORMAT_Z64 = 0,
    ROM_FORMAT_V64,
    ROM_FORMAT_N64,
    ROM_FORMAT_INVALID,
} rom_format_t;

typedef struct {
    rom_format_t format;
    char game_id[5];     /* 4-char cart ID + NUL, or empty if non-alphanumeric */
    uint8_t revision;
    bool detected;       /* true if matched save DB or EverDrive header */
    bool is_ed_header;
    int save_type;       /* ROM_SAVE_* from core/rom_db.h */
} rom_info_t;

typedef void (*rom_loader_status_cb_t)(const char *message, void *user_data);

uint8_t *rom_loader_save_buffer(void);
int rom_loader_infer_save_type_from_file(const char *path);
void rom_loader_flush_warm_save(rom_loader_status_cb_t on_status, void *user_data);
bool rom_loader_consume_skip_autoboot(void);
bool rom_loader_can_launch(const char *path);
bool rom_loader_inspect(const char *path, rom_info_t *info);
const char *rom_loader_launch(const char *path, rom_loader_status_cb_t on_status, void *user_data);
const char *rom_loader_launch_with_cheats(const char *path, const cheat_list_t *cheats,
                                          rom_loader_status_cb_t on_status, void *user_data);
bool rom_loader_reboot_manager(void);
