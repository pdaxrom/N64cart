/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <libdragon.h>

#include "ui/ui_core.h"
#include "ui/ui_window.h"

typedef struct {
    int count;
    int selected;
    int top;
    int visible_rows;
    int marquee_px;
    int marquee_dir;
    uint32_t marquee_last_tick;
    uint32_t marquee_hold_until;
    int last_selected;
} ui_list_t;

typedef void (*ui_list_row_cb_t)(int index, char *left_buf, size_t left_size,
                                 char *right_buf, size_t right_size,
                                 uint32_t *fg_color, void *user_data);

void ui_list_init(ui_list_t *list, int count, int visible_rows);
void ui_list_set_count(ui_list_t *list, int count);
void ui_list_select(ui_list_t *list, int index);
int ui_list_hit_test(const ui_list_t *list, int vx, int vy, int vw, int row_h, int mx, int my);
int ui_list_hit_test_arrows(const ui_list_t *list, int idx, int vx, int vw, int mx,
                            ui_list_row_cb_t row_cb, void *user_data);
bool ui_list_select_dirty(ui_list_t *list, int index, int vx, int vy, int vw, int row_h);
bool ui_list_handle_input(ui_list_t *list, const ui_input_t *input);
bool ui_list_handle_input_dirty(ui_list_t *list, const ui_input_t *input,
                                int vx, int vy, int vw, int row_h);
bool ui_list_step_marquee(ui_list_t *list, int vx, int vy, int vw, int row_h,
                          ui_list_row_cb_t row_cb, void *user_data);
void ui_list_draw(display_context_t disp, ui_list_t *list, int vx, int vy, int vw, int row_h,
                  ui_list_row_cb_t row_cb, void *user_data);
void ui_list_draw_partial(const ui_frame_t *frame, const ui_window_t *win, ui_list_t *list,
                          int vx, int vy, int vw, int row_h,
                          ui_list_row_cb_t row_cb, void *user_data);
