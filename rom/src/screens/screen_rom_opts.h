/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>

/*
 * Open per-ROM options dialog (Save Type & TV Mode overrides).
 * Returns true if the user selected "Run ROM Now" (caller should launch the ROM).
 */
bool screen_rom_opts_open(const char *rom_path);
