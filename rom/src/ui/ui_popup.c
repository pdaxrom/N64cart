/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <string.h>

#include "ui/ui_core.h"
#include "ui/ui_list.h"
#include "ui/ui_popup.h"
#include "ui/ui_theme.h"
#include "ui/ui_window.h"

typedef struct {
    const char *const *items;
    int count;
} popup_ctx_t;

static void popup_row_cb(int index, char *left_buf, size_t left_size,
                         char *right_buf, size_t right_size,
                         uint32_t *fg_color, void *user_data)
{
    const popup_ctx_t *ctx = (const popup_ctx_t *)user_data;
    (void)right_size;
    right_buf[0] = '\0';
    *fg_color = UI_COL_TEXT;

    if (index >= 0 && index < ctx->count && ctx->items[index]) {
        strncpy(left_buf, ctx->items[index], left_size - 1);
        left_buf[left_size - 1] = '\0';
    }
}

int ui_popup_run(const char *title, const char *const *items, int item_count)
{
    if (!items || item_count <= 0) {
        return -1;
    }

    int max_chars = title ? (int)strlen(title) : 6;
    for (int i = 0; i < item_count; i++) {
        if (items[i]) {
            int len = (int)strlen(items[i]) + 3;
            if (len > max_chars) {
                max_chars = len;
            }
        }
    }

    int w = max_chars * UI_FONT_W + 24;
    if (w < 164) {
        w = 164;
    } else if (w > 260) {
        w = 260;
    }

    int visible = item_count > 10 ? 10 : item_count;
    int row_h = 12;
    int h = 42 + visible * row_h;
    int x = (UI_VWIDTH - w) / 2;
    int y = (UI_VHEIGHT - h) / 2;

    enum { POP_ACT_OK = 1, POP_ACT_CANCEL = 2 };
    const ui_footer_btn_t footer_btns[] = {
        { "[A] Select", POP_ACT_OK, NULL, NULL },
        { "[B] Cancel", POP_ACT_CANCEL, NULL, NULL },
    };

    ui_window_t win = {
        .x = x,
        .y = y,
        .w = w,
        .h = h,
        .title = title ? title : "Actions",
        .title_right = NULL,
        .footer = NULL,
        .footer_btns = footer_btns,
        .footer_btn_count = 2,
    };

    int cx = ui_window_content_x(&win);
    int cy = ui_window_content_y(&win);
    int cw = ui_window_content_w(&win);

    ui_list_t list;
    ui_list_init(&list, item_count, visible);

    popup_ctx_t ctx = {
        .items = items,
        .count = item_count,
    };

    ui_dirty_all();

    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            ui_dirty_all();
            return -1;
        }

        int fbtn = ui_window_handle_footer_click(&win, &in);
        if (fbtn == POP_ACT_OK) {
            ui_dirty_all();
            return list.selected;
        }
        if (fbtn == POP_ACT_CANCEL) {
            ui_dirty_all();
            return -1;
        }

        if (in.mouse.right_pressed) {
            ui_dirty_all();
            return -1;
        }
        if (in.mouse.moved || in.mouse.left_pressed) {
            int hit = ui_list_hit_test(&list, cx, cy, cw, row_h, in.mouse.x, in.mouse.y);
            if (hit >= 0) {
                ui_list_select_dirty(&list, hit, cx, cy, cw, row_h);
                if (in.mouse.left_pressed) {
                    ui_dirty_all();
                    return list.selected;
                }
            } else if (in.mouse.left_pressed &&
                       !ui_point_in_rect(in.mouse.x, in.mouse.y, win.x, win.y, win.w, win.h)) {
                ui_dirty_all();
                return -1;
            }
        }

        if (in.pressed.a || in.pressed.start) {
            ui_dirty_all();
            return list.selected;
        }
        if (in.pressed.b) {
            ui_dirty_all();
            return -1;
        }

        ui_list_handle_input_dirty(&list, &in, cx, cy, cw, row_h);

        if (ui_dirty_is_view_pending()) {
            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                if (frame.full_redraw) {
                    ui_window_draw_root(frame.disp, &win);
                }
                ui_list_draw_partial(&frame, &win, &list, cx, cy, cw, row_h, popup_row_cb, &ctx);
                ui_render_end(&frame);
            }
        }
    }

    return -1;
}
