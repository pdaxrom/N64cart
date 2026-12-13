/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>

/*
 * Open the on-console text editor for `api_path`.
 * If `is_new` is true, starts with an empty buffer and creates the file on save.
 * Returns true if the file was saved at least once.
 */
bool screen_editor_open(const char *api_path, bool is_new);
