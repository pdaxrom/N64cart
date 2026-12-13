/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <stdio.h>

#include "ui/ui_core.h"
#include "ui/ui_datetime.h"
#include "ui/ui_theme.h"
#include "ui/ui_window.h"

static void adjust_field(rtc_tm_t *tm, int field, int delta)
{
    switch (field) {
    case 0:
        tm->year += delta;
        if (tm->year < 2000) {
            tm->year = 2099;
        } else if (tm->year > 2099) {
            tm->year = 2000;
        }
        break;
    case 1:
        tm->month += delta;
        if (tm->month < 1) {
            tm->month = 12;
        } else if (tm->month > 12) {
            tm->month = 1;
        }
        break;
    case 2: {
        int maxd = rtc_days_in_month(tm->year, tm->month);
        tm->day += delta;
        if (tm->day < 1) {
            tm->day = maxd;
        } else if (tm->day > maxd) {
            tm->day = 1;
        }
        break;
    }
    case 3:
        tm->hour = (tm->hour + delta + 24) % 24;
        break;
    case 4:
        tm->min = (tm->min + delta + 60) % 60;
        break;
    case 5:
        tm->sec = (tm->sec + delta + 60) % 60;
        break;
    }

    int maxd = rtc_days_in_month(tm->year, tm->month);
    if (tm->day > maxd) {
        tm->day = maxd;
    }
}

bool ui_datetime_edit(rtc_tm_t *tm)
{
    if (!tm) {
        return false;
    }

    if (tm->year < 2000) {
        tm->year = 2000;
    } else if (tm->year > 2099) {
        tm->year = 2099;
    }

    int field = 0; /* 0=Y, 1=M, 2=D, 3=h, 4=m, 5=s */

    static const int field_x[6] = { 62, 106, 134, 174, 202, 230 };
    static const int field_w[6] = { 36, 20,  20,  20,  20,  20  };
    static const char *const field_lbl[6] = { "YEAR", "MO", "DY", "HR", "MN", "SC" };

    enum { DT_ACT_OK = 1, DT_ACT_CANCEL = 2 };
    const ui_footer_btn_t footer_btns[] = {
        { "L/R:Fld", 0, NULL, NULL },
        { "U/D:Val", 0, NULL, NULL },
        { "A:OK", DT_ACT_OK, NULL, NULL },
        { "B:Can", DT_ACT_CANCEL, NULL, NULL },
    };

    ui_window_t win = {
        .x = 24,
        .y = 62,
        .w = 272,
        .h = 116,
        .title = "Set RTC Date & Time",
        .title_right = NULL,
        .footer = NULL,
        .footer_btns = footer_btns,
        .footer_btn_count = 4,
    };

    int y_lbl = 94;
    int y_val = 112;
    int cx = ui_window_content_x(&win);
    int cw = ui_window_content_w(&win);

    ui_dirty_all();

    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            ui_dirty_all();
        }

        int fbtn = ui_window_handle_footer_click(&win, &in);
        if (fbtn == DT_ACT_OK) {
            in.pressed.a = 1;
        } else if (fbtn == DT_ACT_CANCEL) {
            in.pressed.b = 1;
        }

        if (in.mouse.left_pressed) {
            for (int i = 0; i < 6; i++) {
                if (ui_point_in_rect(in.mouse.x, in.mouse.y, field_x[i], y_lbl - 2, field_w[i], 32)) {
                    if (field != i) {
                        field = i;
                        ui_dirty_add(cx, y_lbl - 2, cw, 38);
                    }
                    break;
                }
            }
        }
        if (in.pressed.b || in.mouse.right_pressed) {
            ui_dirty_all();
            return false;
        }
        if (in.pressed.a || in.pressed.start || in.mouse.middle_pressed) {
            ui_dirty_all();
            return true;
        }

        if (in.nav_left) {
            field = (field + 5) % 6;
            ui_dirty_add(cx, y_lbl - 2, cw, 38);
        } else if (in.nav_right) {
            field = (field + 1) % 6;
            ui_dirty_add(cx, y_lbl - 2, cw, 38);
        } else if (in.nav_up) {
            adjust_field(tm, field, 1);
            ui_dirty_add(cx, y_lbl - 2, cw, 38);
        } else if (in.nav_down) {
            adjust_field(tm, field, -1);
            ui_dirty_add(cx, y_lbl - 2, cw, 38);
        }

        if (ui_dirty_is_view_pending()) {
            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                if (frame.full_redraw) {
                    ui_window_draw_root(frame.disp, &win);
                    ui_draw_text_centered(frame.disp, win.x, win.w, 138,
                                          "Applies immediately to RTC", UI_COL_TEXT_DIM);
                }

                if (ui_render_rect_dirty(&frame, cx, y_lbl - 2, cw, 38)) {
                    if (!frame.full_redraw) {
                        ui_window_clear_rect(frame.disp, &win, cx, y_lbl - 2, cw, 38);
                    }

                    char vals[6][8];
                    snprintf(vals[0], sizeof(vals[0]), "%04d", tm->year);
                    snprintf(vals[1], sizeof(vals[1]), "%02d", tm->month);
                    snprintf(vals[2], sizeof(vals[2]), "%02d", tm->day);
                    snprintf(vals[3], sizeof(vals[3]), "%02d", tm->hour);
                    snprintf(vals[4], sizeof(vals[4]), "%02d", tm->min);
                    snprintf(vals[5], sizeof(vals[5]), "%02d", tm->sec);

                    for (int i = 0; i < 6; i++) {
                        bool sel = (i == field);
                        ui_draw_text_centered(frame.disp, field_x[i], field_w[i], y_lbl,
                                              field_lbl[i], sel ? UI_COL_TEXT_ACCENT : UI_COL_TEXT_DIM);

                        ui_draw_box(frame.disp, field_x[i], y_val - 4, field_w[i], 16,
                                    sel ? UI_COL_SEL_BG : UI_COL_INPUT_BG);
                        if (sel) {
                            ui_draw_box(frame.disp, field_x[i], y_val - 4, field_w[i], 1, UI_COL_TEXT_ACCENT);
                            ui_draw_box(frame.disp, field_x[i], y_val + 11, field_w[i], 1, UI_COL_TEXT_ACCENT);
                        }
                        ui_draw_text_centered(frame.disp, field_x[i], field_w[i], y_val,
                                              vals[i], sel ? UI_COL_TEXT_ACCENT : UI_COL_TEXT);
                    }

                    ui_draw_text(frame.disp, 98, y_val, "-", UI_COL_TEXT_DIM);
                    ui_draw_text(frame.disp, 126, y_val, "-", UI_COL_TEXT_DIM);
                    ui_draw_text(frame.disp, 194, y_val, ":", UI_COL_TEXT_DIM);
                    ui_draw_text(frame.disp, 222, y_val, ":", UI_COL_TEXT_DIM);
                }

                ui_render_end(&frame);
            }
        }
    }

    return false;
}
