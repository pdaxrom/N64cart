/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "core/config.h"

/* Pick a save file (.sra/.fla/.eep) or Auto/New 128KB .sra.
 * Returns true if user confirmed a selection (out_path="" means Auto). */
bool screen_save_picker_open(const char *current_save_path, char *out_path, size_t out_size);

/* Edit IP64ENV1 boot environment directly in bytes 0..511 of a 128 KiB .sra file.
 * Returns true if file was modified on flash. */
bool screen_bootenv_open_sra(const char *sra_path);

/* Edit per-ROM IP64 boot environment override (/saves/<rom>.env) and mode.
 * Returns true if mode or .env file changed. */
bool screen_bootenv_open_rom(const char *rom_path, const char *assigned_sra_path,
                             config_bootenv_mode_t *mode_inout);
