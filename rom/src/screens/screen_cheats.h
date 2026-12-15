/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>

#include "core/cheats.h"

/*
 * Open the on-console GameShark cheats manager for an N64 ROM.
 * Returns true if the user chose to launch the ROM immediately, populating
 * `out_list` (when non-NULL) with the active in-memory cheat toggles.
 */
bool screen_cheats_open(const char *rom_path, cheat_list_t *out_list);
