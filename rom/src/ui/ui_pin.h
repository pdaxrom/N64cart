/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>

/* 4-digit PIN entry modal.
 * If mask_inactive is true, non-selected digits are shown as '*'.
 * On confirm (A/Start), writes 4 ASCII digits + NUL into pin_out and returns true. */
bool ui_pin_input(const char *title, const char *prompt, char pin_out[5], bool mask_inactive);
