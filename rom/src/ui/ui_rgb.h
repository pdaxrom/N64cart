/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef void (*ui_rgb_preview_cb_t)(uint8_t r, uint8_t g, uint8_t b, void *user_data);

bool ui_rgb_edit(const char *title, uint8_t *r, uint8_t *g, uint8_t *b,
                 ui_rgb_preview_cb_t on_change, void *user_data);
