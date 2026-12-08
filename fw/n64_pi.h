/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>

void n64_pi(void);

void backup_rom_lookup(void);
void restore_rom_lookup(void);
bool n64_pi_rom_seen(void);
void n64_pi_reset_rom_seen(void);
