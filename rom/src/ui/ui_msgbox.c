/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <libdragon.h>
#include <string.h>

#include "ui/ui_core.h"
#include "ui/ui_msgbox.h"
#include "ui/ui_theme.h"
#include "ui/ui_window.h"

#define MSGBOX_W                  264
#define MSGBOX_MARQUEE_HOLD_START 500
#define MSGBOX_MARQUEE_HOLD_END   700
#define MSGBOX_MARQUEE_STEP_MS    28

typedef struct {
    int px;
    int dir;
    uint32_t last_tick;
    uint32_t hold_until;
} msgbox_marquee_t;

static void msgbox_marquee_init(msgbox_marquee_t *m)
{
    uint32_t now = TICKS_READ();
    m->px = 0;
    m->dir = 1;
    m->last_tick = now;
    m->hold_until = now + TICKS_FROM_MS(MSGBOX_MARQUEE_HOLD_START);
}

static bool msgbox_marquee_step(msgbox_marquee_t *m, const char *text, int cw)
{
    int str_w = (text && text[0]) ? (int)strlen(text) * UI_FONT_W : 0;
    if (cw <= 0 || str_w <= cw) {
        return false;
    }

    uint32_t now = TICKS_READ();
    if (TICKS_BEFORE(now, m->hold_until)) {
        m->last_tick = now;
        return false;
    }

    uint32_t elapsed = TICKS_DISTANCE(m->last_tick, now);
    uint32_t step_ticks = TICKS_FROM_MS(MSGBOX_MARQUEE_STEP_MS);
    int steps = (int)(elapsed / step_ticks);
    if (steps <= 0) {
        return false;
    }
    if (steps > 4) {
        steps = 4;
    }

    int max_off = str_w - cw + 4;
    int prev_px = m->px;
    m->last_tick = now;
    m->px += m->dir * steps;
    if (m->px >= max_off) {
        m->px = max_off;
        m->dir = -1;
        m->hold_until = now + TICKS_FROM_MS(MSGBOX_MARQUEE_HOLD_END);
    } else if (m->px <= 0) {
        m->px = 0;
        m->dir = 1;
        m->hold_until = now + TICKS_FROM_MS(MSGBOX_MARQUEE_HOLD_START);
    }

    return m->px != prev_px;
}

static void draw_centered_line(display_context_t disp, int cx, int cw, int y,
                               const char *text, int scroll_px, uint32_t col)
{
    if (!text || !text[0]) {
        return;
    }
    int str_w = (int)strlen(text) * UI_FONT_W;
    if (str_w > cw) {
        ui_draw_text_clipped(disp, cx, y, cw, UI_FONT_H + 2, -scroll_px, text, col);
    } else {
        ui_draw_text_centered(disp, cx, cw, y, text, col);
    }
}

static ui_window_t make_msgbox_window(const char *title, const char *line2, const char *footer)
{
    int lines = (line2 && line2[0]) ? 2 : 1;
    int h = 50 + lines * 12;
    int w = MSGBOX_W;
    ui_window_t win = {
        .x = (UI_VWIDTH - w) / 2,
        .y = (UI_VHEIGHT - h) / 2,
        .w = w,
        .h = h,
        .title = title ? title : "Notice",
        .title_right = NULL,
        .footer = footer,
    };
    return win;
}

static void draw_centered_msgbox(display_context_t disp, const ui_window_t *win,
                                 const char *line1, const char *line2,
                                 int scroll1, int scroll2, uint32_t text_col)
{
    ui_window_draw_root(disp, win);

    int cy = ui_window_content_y(win) + 4;
    int cx = ui_window_content_x(win);
    int cw = ui_window_content_w(win);

    draw_centered_line(disp, cx, cw, cy, line1, scroll1, text_col);
    draw_centered_line(disp, cx, cw, cy + 12, line2, scroll2, UI_COL_TEXT_DIM);
}

void ui_msgbox_status_show(const char *title, const char *message)
{
    ui_window_t win = make_msgbox_window(title ? title : "Please wait", NULL, NULL);
    display_context_t raw_disp = display_get();
    surface_t cached;
    display_context_t disp = ui_surface_begin_cached(raw_disp, &cached);
    draw_centered_msgbox(disp, &win, message, NULL, 0, 0, UI_COL_TEXT);
    ui_surface_show_cached(raw_disp, &cached);
    ui_dirty_all();
}

static void msgbox_notice_modal(const char *title, const char *line1, const char *line2, uint32_t col)
{
    ui_window_t win = make_msgbox_window(title, line2, "[A]/[B] OK");
    int cx = ui_window_content_x(&win);
    int cy = ui_window_content_y(&win) + 4;
    int cw = ui_window_content_w(&win);

    msgbox_marquee_t m1, m2;
    msgbox_marquee_init(&m1);
    msgbox_marquee_init(&m2);

    ui_dirty_all();
    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            ui_dirty_all();
        }
        if (in.pressed.a || in.pressed.b || in.pressed.start ||
                in.mouse.left_pressed || in.mouse.right_pressed) {
            ui_dirty_all();
            break;
        }
        if (msgbox_marquee_step(&m1, line1, cw)) {
            ui_dirty_add(cx, cy - 1, cw, 11);
        }
        if (msgbox_marquee_step(&m2, line2, cw)) {
            ui_dirty_add(cx, cy + 11, cw, 11);
        }
        if (ui_dirty_is_view_pending()) {
            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                if (frame.full_redraw) {
                    draw_centered_msgbox(frame.disp, &win, line1, line2, m1.px, m2.px, col);
                } else {
                    if (ui_render_rect_dirty(&frame, cx, cy - 1, cw, 11)) {
                        ui_window_clear_rect(frame.disp, &win, cx, cy - 1, cw, 11);
                        draw_centered_line(frame.disp, cx, cw, cy, line1, m1.px, col);
                    }
                    if (line2 && line2[0] && ui_render_rect_dirty(&frame, cx, cy + 11, cw, 11)) {
                        ui_window_clear_rect(frame.disp, &win, cx, cy + 11, cw, 11);
                        draw_centered_line(frame.disp, cx, cw, cy + 12, line2, m2.px, UI_COL_TEXT_DIM);
                    }
                }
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
    ui_window_t win = make_msgbox_window(title ? title : "Confirm", line2, "[A] Yes   [B] No");
    int cx = ui_window_content_x(&win);
    int cy = ui_window_content_y(&win) + 4;
    int cw = ui_window_content_w(&win);

    msgbox_marquee_t m1, m2;
    msgbox_marquee_init(&m1);
    msgbox_marquee_init(&m2);

    ui_dirty_all();
    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            ui_dirty_all();
            return false;
        }
        if (in.pressed.a || in.mouse.left_pressed) {
            ui_dirty_all();
            return true;
        }
        if (in.pressed.b || in.mouse.right_pressed) {
            ui_dirty_all();
            return false;
        }
        if (msgbox_marquee_step(&m1, line1, cw)) {
            ui_dirty_add(cx, cy - 1, cw, 11);
        }
        if (msgbox_marquee_step(&m2, line2, cw)) {
            ui_dirty_add(cx, cy + 11, cw, 11);
        }
        if (ui_dirty_is_view_pending()) {
            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                if (frame.full_redraw) {
                    draw_centered_msgbox(frame.disp, &win, line1, line2, m1.px, m2.px, UI_COL_TEXT);
                } else {
                    if (ui_render_rect_dirty(&frame, cx, cy - 1, cw, 11)) {
                        ui_window_clear_rect(frame.disp, &win, cx, cy - 1, cw, 11);
                        draw_centered_line(frame.disp, cx, cw, cy, line1, m1.px, UI_COL_TEXT);
                    }
                    if (line2 && line2[0] && ui_render_rect_dirty(&frame, cx, cy + 11, cw, 11)) {
                        ui_window_clear_rect(frame.disp, &win, cx, cy + 11, cw, 11);
                        draw_centered_line(frame.disp, cx, cw, cy + 12, line2, m2.px, UI_COL_TEXT_DIM);
                    }
                }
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
        if (in.pressed.a || in.pressed.b || in.pressed.start ||
                in.mouse.left_pressed || in.mouse.right_pressed) {
            ui_dirty_all();
            break;
        }
        if (ui_dirty_is_view_pending()) {
            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                if (frame.full_redraw) {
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
                }

                ui_render_end(&frame);
            }
        }
    }
}
