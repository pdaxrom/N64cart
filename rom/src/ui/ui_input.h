/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    UI_INPUT_TEXT = 0,      /* Free-form printable ASCII text (0x20..0x7E) */
    UI_INPUT_PATH,          /* Path string (allows '/', disallows '\' and '|') */
    UI_INPUT_FILENAME,      /* Single file/folder name (disallows '/', '\', and '|') */
} ui_input_type_t;

bool ui_input_text_typed(const char *title, char *buf, size_t max_len, ui_input_type_t type);
bool ui_input_text(const char *title, char *buf, size_t max_len);
