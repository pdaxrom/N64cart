/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

/*
 * Scrollable text viewer dialog:
 *   - ui_textbox_show(): supports lightweight markup:
 *       "# Heading"  : highlighted section header
 *       "---"        : horizontal divider line
 *       Inline color tags: {w} white, {y} yellow, {c} cyan, {g} green, {r} red, {d} dim
 *   - ui_textbox_show_plain(): renders plain text literally (tabs expanded, no markup parsing)
 */
void ui_textbox_show(const char *title, const char *markup_text);
void ui_textbox_show_plain(const char *title, const char *plain_text);
