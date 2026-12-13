/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <libdragon.h>

#include "ui/ui_core.h"

#define UI_WINDOW_MAX_FOOTER_BTNS 8

typedef void (*ui_footer_cb_t)(int id, void *user_data);

typedef struct {
    const char *label;
    int id;
    ui_footer_cb_t on_click;
    void *user_data;
} ui_footer_btn_t;

typedef struct {
    int x;
    int y;
    int w;
    int h;
    const char *title;
    const char *title_right;
    const char *footer;
    const ui_footer_btn_t *footer_btns;
    int footer_btn_count;
} ui_window_t;

void ui_window_draw(display_context_t disp, const ui_window_t *win);
void ui_window_draw_root(display_context_t disp, const ui_window_t *win);
void ui_window_clear_rect(display_context_t disp, const ui_window_t *win,
                          int vx, int vy, int vw, int vh);
void ui_window_redraw_title_right(display_context_t disp, const ui_window_t *win, int right_w);
void ui_window_redraw_footer(display_context_t disp, const ui_window_t *win);
int ui_window_handle_footer_click(const ui_window_t *win, ui_input_t *in);
int ui_window_content_x(const ui_window_t *win);
int ui_window_content_y(const ui_window_t *win);
int ui_window_content_w(const ui_window_t *win);
int ui_window_content_h(const ui_window_t *win);
