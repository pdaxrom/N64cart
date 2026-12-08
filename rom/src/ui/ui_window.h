/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <libdragon.h>

typedef struct {
    int x;
    int y;
    int w;
    int h;
    const char *title;
    const char *title_right;
    const char *footer;
} ui_window_t;

void ui_window_draw(display_context_t disp, const ui_window_t *win);
void ui_window_draw_root(display_context_t disp, const ui_window_t *win);
void ui_window_clear_rect(display_context_t disp, const ui_window_t *win,
                          int vx, int vy, int vw, int vh);
void ui_window_redraw_title_right(display_context_t disp, const ui_window_t *win, int right_w);
int ui_window_content_x(const ui_window_t *win);
int ui_window_content_y(const ui_window_t *win);
int ui_window_content_w(const ui_window_t *win);
int ui_window_content_h(const ui_window_t *win);
