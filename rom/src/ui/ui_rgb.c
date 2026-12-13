/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <stdio.h>

#include "core/config.h"
#include "ui/ui_core.h"
#include "ui/ui_rgb.h"
#include "ui/ui_theme.h"
#include "ui/ui_window.h"

static uint8_t step_pct(uint8_t val, int delta)
{
    int next = (int)val + delta;
    if (next < 0) {
        next = 0;
    } else if (next > 100) {
        next = 100;
    }
    return (uint8_t)next;
}

static void draw_rgb_row(display_context_t disp, int cx, int cy, int cw,
                         int idx, uint8_t val, bool active,
                         const char *name, uint32_t bar_col)
{
    int ry = cy + idx * 24;
    if (active) {
        ui_draw_box(disp, cx - 2, ry - 3, cw + 4, 20, UI_COL_SEL_BG);
    }

    char lbl[12];
    snprintf(lbl, sizeof(lbl), "%c%-5s", active ? '>' : ' ', name);
    ui_draw_text(disp, cx, ry + 3, lbl, active ? UI_COL_TEXT_ACCENT : UI_COL_TEXT);

    int bar_x = cx + 54;
    int bar_w = cw - 98;
    ui_draw_progress_color(disp, bar_x, ry + 1, bar_w, 12, (int)val, bar_col);

    char num[8];
    snprintf(num, sizeof(num), "%3u%%", (unsigned)val);
    ui_draw_text_right(disp, cx + cw - 2, ry + 3, num,
                       active ? UI_COL_TEXT_ACCENT : UI_COL_TEXT_DIM);
}

bool ui_rgb_edit(const char *title, uint8_t *r, uint8_t *g, uint8_t *b,
                 ui_rgb_preview_cb_t on_change, void *user_data)
{
    if (!r || !g || !b) {
        return false;
    }

    uint8_t orig[3] = { *r, *g, *b };
    uint8_t cur[3]  = { *r, *g, *b };
    int sel = 0;

    static const char *const names[3] = { "Red", "Green", "Blue" };
    static const uint32_t bar_cols[3] = {
        UI_RGBA(230, 64, 64, 255),
        UI_RGBA(64, 214, 96, 255),
        UI_RGBA(72, 148, 244, 255),
    };

    enum { RGB_ACT_OFF = 1, RGB_ACT_OK = 2, RGB_ACT_CANCEL = 3 };
    const ui_footer_btn_t footer_btns[] = {
        { "L/R:Adj", 0, NULL, NULL },
        { "Z:Off", RGB_ACT_OFF, NULL, NULL },
        { "A:OK", RGB_ACT_OK, NULL, NULL },
        { "B:Cancel", RGB_ACT_CANCEL, NULL, NULL },
    };

    char hex_str[12];
    ui_window_t win = {
        .x = 24,
        .y = 48,
        .w = 272,
        .h = 144,
        .title = title ? title : "LED Brightness (RGB)",
        .title_right = hex_str,
        .footer = NULL,
        .footer_btns = footer_btns,
        .footer_btn_count = 4,
    };

    int cx = ui_window_content_x(&win);
    int cy = ui_window_content_y(&win) + 6;
    int cw = ui_window_content_w(&win);
    int sw_y = cy + 76;

    ui_dirty_all();

    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            ui_dirty_all();
        }

        int fbtn = ui_window_handle_footer_click(&win, &in);
        if (fbtn == RGB_ACT_OFF) {
            in.pressed.z = 1;
        } else if (fbtn == RGB_ACT_OK) {
            in.pressed.a = 1;
        } else if (fbtn == RGB_ACT_CANCEL) {
            in.pressed.b = 1;
        }

        if (in.pressed.b || in.mouse.right_pressed) {
            if (on_change) {
                on_change(orig[0], orig[1], orig[2], user_data);
            }
            ui_dirty_all();
            return false;
        }
        if (in.pressed.a || in.pressed.start || in.mouse.middle_pressed) {
            *r = cur[0];
            *g = cur[1];
            *b = cur[2];
            ui_dirty_all();
            return true;
        }

        bool changed = false;

        /* Mouse click/drag directly on R/G/B sliders */
        if (in.mouse.left_down) {
            int bar_x = cx + 54;
            int bar_w = cw - 98;
            for (int i = 0; i < 3; i++) {
                int ry = cy + i * 24 - 3;
                if (ui_point_in_rect(in.mouse.x, in.mouse.y, cx - 2, ry, cw + 4, 20)) {
                    if (sel != i) {
                        int prev = sel;
                        sel = i;
                        ui_dirty_add(cx - 2, cy + prev * 24 - 3, cw + 4, 20);
                        ui_dirty_add(cx - 2, cy + sel * 24 - 3, cw + 4, 20);
                    }
                    if (bar_w > 1 && in.mouse.x >= bar_x - 4 && in.mouse.x <= bar_x + bar_w + 4) {
                        int rel = in.mouse.x - bar_x;
                        if (rel < 0) {
                            rel = 0;
                        } else if (rel > bar_w) {
                            rel = bar_w;
                        }
                        uint8_t nv = (uint8_t)((rel * 100 + bar_w / 2) / bar_w);
                        if (nv != cur[i]) {
                            cur[i] = nv;
                            changed = true;
                            ui_dirty_add(cx - 2, cy + i * 24 - 3, cw + 4, 20);
                            ui_dirty_add(cx + 70, sw_y, cw - 70, 16);
                            ui_dirty_add(win.x + win.w - 72, win.y + 1, 71, 16);
                        }
                    }
                    break;
                }
            }
        }
        if (in.nav_up) {
            int prev = sel;
            sel = (sel + 2) % 3;
            ui_dirty_add(cx - 2, cy + prev * 24 - 3, cw + 4, 20);
            ui_dirty_add(cx - 2, cy + sel * 24 - 3, cw + 4, 20);
        } else if (in.nav_down) {
            int prev = sel;
            sel = (sel + 1) % 3;
            ui_dirty_add(cx - 2, cy + prev * 24 - 3, cw + 4, 20);
            ui_dirty_add(cx - 2, cy + sel * 24 - 3, cw + 4, 20);
        } else if (in.nav_left || in.nav_right) {
            int dir = in.nav_right ? 1 : -1;
            int step = ui_accel_step(&in);
            uint8_t nv = step_pct(cur[sel], dir * step);
            if (nv != cur[sel]) {
                cur[sel] = nv;
                changed = true;
                ui_dirty_add(cx - 2, cy + sel * 24 - 3, cw + 4, 20);
                ui_dirty_add(cx + 70, sw_y, cw - 70, 16);
                ui_dirty_add(win.x + win.w - 72, win.y + 1, 71, 16);
            }
        } else if (in.pressed.z) {
            if (cur[0] || cur[1] || cur[2]) {
                cur[0] = 0;
                cur[1] = 0;
                cur[2] = 0;
                changed = true;
                ui_dirty_add(cx - 2, cy - 3, cw + 4, 72);
                ui_dirty_add(cx + 70, sw_y, cw - 70, 16);
                ui_dirty_add(win.x + win.w - 72, win.y + 1, 71, 16);
            }
        }

        if (changed && on_change) {
            on_change(cur[0], cur[1], cur[2], user_data);
        }

        if (ui_dirty_is_view_pending()) {
            uint8_t r8 = config_pct_to_u8(cur[0]);
            uint8_t g8 = config_pct_to_u8(cur[1]);
            uint8_t b8 = config_pct_to_u8(cur[2]);
            snprintf(hex_str, sizeof(hex_str), "#%02X%02X%02X", r8, g8, b8);

            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                if (frame.full_redraw) {
                    ui_window_draw_root(frame.disp, &win);
                    ui_draw_text(frame.disp, cx, sw_y + 4, "Preview:", UI_COL_TEXT_DIM);
                } else if (ui_render_rect_dirty(&frame, win.x + win.w - 72, win.y + 1, 71, 16)) {
                    ui_window_redraw_title_right(frame.disp, &win, 72);
                }

                for (int i = 0; i < 3; i++) {
                    int ry = cy + i * 24 - 3;
                    if (ui_render_rect_dirty(&frame, cx - 2, ry, cw + 4, 20)) {
                        if (!frame.full_redraw) {
                            ui_window_clear_rect(frame.disp, &win, cx - 2, ry, cw + 4, 20);
                        }
                        draw_rgb_row(frame.disp, cx, cy, cw, i, cur[i], i == sel,
                                     names[i], bar_cols[i]);
                    }
                }

                if (ui_render_rect_dirty(&frame, cx + 70, sw_y, cw - 70, 16)) {
                    ui_draw_frame(frame.disp, cx + 70, sw_y, cw - 70, 16,
                                  UI_RGBA(r8, g8, b8, 255), UI_COL_WIN_BORDER);
                }

                ui_render_end(&frame);
            }
        }
    }

    return false;
}
