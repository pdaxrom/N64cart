/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <string.h>

#include "ui/ui_core.h"
#include "ui/ui_msgbox.h"
#include "ui/ui_theme.h"
#include "ui/ui_window.h"

static void draw_centered_msgbox(display_context_t disp, const char *title,
                                 const char *line1, const char *line2,
                                 const char *footer, uint32_t text_col)
{
    int lines = (line2 && line2[0]) ? 2 : 1;
    int h = 50 + lines * 12;
    int w = 264;
    int x = (UI_VWIDTH - w) / 2;
    int y = (UI_VHEIGHT - h) / 2;

    ui_window_t win = {
        .x = x,
        .y = y,
        .w = w,
        .h = h,
        .title = title ? title : "Notice",
        .title_right = NULL,
        .footer = footer,
    };

    ui_draw_box(disp, 0, 0, UI_VWIDTH, UI_VHEIGHT, UI_COL_DIM_OVERLAY);
    ui_window_draw(disp, &win);

    int cy = ui_window_content_y(&win) + 4;
    int cx = ui_window_content_x(&win);
    int cw = ui_window_content_w(&win);

    if (line1 && line1[0]) {
        ui_draw_text_centered(disp, cx, cw, cy, line1, text_col);
    }
    if (line2 && line2[0]) {
        ui_draw_text_centered(disp, cx, cw, cy + 12, line2, UI_COL_TEXT_DIM);
    }
}

void ui_msgbox_status_show(const char *title, const char *message)
{
    display_context_t raw_disp = display_get();
    surface_t cached;
    display_context_t disp = ui_surface_begin_cached(raw_disp, &cached);
    ui_draw_bg(disp);
    draw_centered_msgbox(disp, title ? title : "Please wait", message, NULL, NULL, UI_COL_TEXT);
    ui_surface_show_cached(raw_disp, &cached);
    ui_dirty_all();
}

static void msgbox_notice_modal(const char *title, const char *line1, const char *line2, uint32_t col)
{
    ui_dirty_all();
    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            ui_dirty_all();
        }
        if (in.pressed.a || in.pressed.b || in.pressed.start) {
            ui_dirty_all();
            break;
        }
        if (ui_dirty_is_view_pending()) {
            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                ui_draw_bg(frame.disp);
                draw_centered_msgbox(frame.disp, title, line1, line2, "[A]/[B] OK", col);
                ui_render_end(&frame);
            }
        }
    }
}

void ui_msgbox_info(const char *title, const char *line1, const char *line2)
{
    msgbox_notice_modal(title, line1, line2, UI_COL_TEXT);
}

void ui_msgbox_error(const char *title, const char *line1, const char *line2)
{
    msgbox_notice_modal(title ? title : "Error", line1, line2, UI_COL_TEXT_ERR);
}

bool ui_msgbox_confirm(const char *title, const char *line1, const char *line2)
{
    ui_dirty_all();
    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            ui_dirty_all();
            return false;
        }
        if (in.pressed.a) {
            ui_dirty_all();
            return true;
        }
        if (in.pressed.b) {
            ui_dirty_all();
            return false;
        }
        if (ui_dirty_is_view_pending()) {
            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                ui_draw_bg(frame.disp);
                draw_centered_msgbox(frame.disp, title ? title : "Confirm",
                                     line1, line2, "[A] Yes   [B] No", UI_COL_TEXT);
                ui_render_end(&frame);
            }
        }
    }
    return false;
}

void ui_msgbox_lines(const char *title, const char *const *lines, int line_count)
{
    if (!lines || line_count <= 0) {
        return;
    }

    int shown = line_count > 12 ? 12 : line_count;
    int w = 276;
    int h = 48 + shown * 11;
    int x = (UI_VWIDTH - w) / 2;
    int y = (UI_VHEIGHT - h) / 2;

    ui_window_t win = {
        .x = x,
        .y = y,
        .w = w,
        .h = h,
        .title = title ? title : "Info",
        .title_right = NULL,
        .footer = "[A]/[B] Close",
    };

    ui_dirty_all();
    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            ui_dirty_all();
        }
        if (in.pressed.a || in.pressed.b || in.pressed.start) {
            ui_dirty_all();
            break;
        }
        if (ui_dirty_is_view_pending()) {
            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                ui_window_draw_root(frame.disp, &win);

                int cx = ui_window_content_x(&win);
                int cy = ui_window_content_y(&win) + 2;
                int cw = ui_window_content_w(&win);

                for (int i = 0; i < shown; i++) {
                    if (lines[i]) {
                        ui_draw_text_clipped(frame.disp, cx, cy + i * 11, cw, UI_FONT_H + 2, 0,
                                             lines[i], UI_COL_TEXT);
                    }
                }

                ui_render_end(&frame);
            }
        }
    }
}
