/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

/*
 * Scrollable rich-text viewer dialog with lightweight markup:
 *   - "# Heading"  : highlighted section header
 *   - "---"        : horizontal divider line
 *   - Inline color tags:
 *       {w} white (default), {y} yellow/accent, {c} cyan,
 *       {g} green, {r} red, {d} dim gray
 */
void ui_textbox_show(const char *title, const char *markup_text);
