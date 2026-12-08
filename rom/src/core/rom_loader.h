/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>

typedef void (*rom_loader_status_cb_t)(const char *message, void *user_data);

void rom_loader_flush_warm_save(rom_loader_status_cb_t on_status, void *user_data);
bool rom_loader_consume_skip_autoboot(void);
bool rom_loader_can_launch(const char *path);
const char *rom_loader_launch(const char *path, rom_loader_status_cb_t on_status, void *user_data);
bool rom_loader_reboot_manager(void);
