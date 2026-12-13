/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>

void ui_msgbox_status_show(const char *title, const char *message);
void ui_msgbox_progress_show(const char *title, const char *line1, const char *line2, int percent);
bool ui_msgbox_progress_check_cancel(void);
void ui_msgbox_info(const char *title, const char *line1, const char *line2);
void ui_msgbox_error(const char *title, const char *line1, const char *line2);
bool ui_msgbox_confirm(const char *title, const char *line1, const char *line2);
void ui_msgbox_lines(const char *title, const char *const *lines, int line_count);
