/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <stdio.h>

#include "ui/ui_core.h"
#include "ui/ui_pin.h"
#include "ui/ui_theme.h"
#include "ui/ui_window.h"

bool ui_pin_input(const char *title, const char *prompt, char pin_out[5], bool mask_inactive)
{
    if (!pin_out) {
        return false;
    }

    int digits[4] = { 0, 0, 0, 0 };
    int pos = 0;

    enum { PIN_ACT_OK = 1, PIN_ACT_CANCEL = 2 };
    const ui_footer_btn_t footer_btns[] = {
        { "L/R:Pos", 0, NULL, NULL },
        { "U/D:Dig", 0, NULL, NULL },
        { "A:OK", PIN_ACT_OK, NULL, NULL },
        { "B:Can", PIN_ACT_CANCEL, NULL, NULL },
    };

    ui_window_t win = {
        .x = 44,
        .y = 66,
        .w = 232,
        .h = 108,
        .title = title ? title : "PIN Code",
        .title_right = NULL,
        .footer = NULL,
        .footer_btns = footer_btns,
        .footer_btn_count = 4,
    };

    int cx = ui_window_content_x(&win);
    int cy = ui_window_content_y(&win);
    int cw = ui_window_content_w(&win);

    int box_w = 28;
    int box_h = 22;
    int gap = 10;
    int total_w = 4 * box_w + 3 * gap;
    int start_x = win.x + (win.w - total_w) / 2;
    int prompt_y = cy + 4;
    int box_y = cy + 28;

    ui_dirty_all();

    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            ui_dirty_all();
        }

        int fbtn = ui_window_handle_footer_click(&win, &in);
        if (fbtn == PIN_ACT_OK) {
            in.pressed.a = 1;
        } else if (fbtn == PIN_ACT_CANCEL) {
            in.pressed.b = 1;
        }

        if (in.mouse.left_pressed) {
            for (int i = 0; i < 4; i++) {
                int bx = start_x + i * (box_w + gap);
                if (ui_point_in_rect(in.mouse.x, in.mouse.y, bx, box_y - 11, box_w, box_h + 22)) {
                    if (pos != i) {
                        pos = i;
                        ui_dirty_add(cx, box_y - 11, cw, box_h + 22);
                    } else if (in.mouse.y < box_y) {
                        in.nav_up = true;
                    } else if (in.mouse.y >= box_y + box_h) {
                        in.nav_down = true;
                    }
                    break;
                }
            }
        }
        if (in.mouse.right_pressed) {
            ui_dirty_all();
            return false;
        }
        if (in.mouse.middle_pressed) {
            in.pressed.a = 1;
        }

        if (in.kbd.key == KBD_KEY_BACKSPACE) {
            in.pressed.b = 0;
            if (pos > 0) {
                pos--;
            }
            digits[pos] = 0;
            ui_dirty_add(cx, box_y - 11, cw, box_h + 22);
        } else if (in.kbd.key == KBD_KEY_CHAR && in.kbd.ch >= '0' && in.kbd.ch <= '9') {
            digits[pos] = in.kbd.ch - '0';
            if (pos < 3) {
                pos++;
            }
            ui_dirty_add(cx, box_y - 11, cw, box_h + 22);
        }

        if (in.pressed.b) {
            ui_dirty_all();
            return false;
        }
        if (in.pressed.a || in.pressed.start) {
            for (int i = 0; i < 4; i++) {
                pin_out[i] = (char)('0' + digits[i]);
            }
            pin_out[4] = '\0';
            ui_dirty_all();
            return true;
        }

        if (in.nav_left) {
            pos = (pos + 3) % 4;
            ui_dirty_add(cx, box_y - 11, cw, box_h + 22);
        } else if (in.nav_right) {
            pos = (pos + 1) % 4;
            ui_dirty_add(cx, box_y - 11, cw, box_h + 22);
        } else if (in.nav_up) {
            digits[pos] = (digits[pos] + 1) % 10;
            ui_dirty_add(cx, box_y - 11, cw, box_h + 22);
        } else if (in.nav_down) {
            digits[pos] = (digits[pos] + 9) % 10;
            ui_dirty_add(cx, box_y - 11, cw, box_h + 22);
        }

        if (ui_dirty_is_view_pending()) {
            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                if (frame.full_redraw) {
                    ui_window_draw_root(frame.disp, &win);
                    if (prompt && prompt[0] != '\0') {
                        ui_draw_text_centered(frame.disp, cx, cw, prompt_y, prompt, UI_COL_TEXT_DIM);
                    }
                } else if (ui_render_rect_dirty(&frame, cx, box_y - 11, cw, box_h + 22)) {
                    ui_window_clear_rect(frame.disp, &win, cx, box_y - 11, cw, box_h + 22);
                }

                if (frame.full_redraw || ui_render_rect_dirty(&frame, cx, box_y - 11, cw, box_h + 22)) {
                    for (int i = 0; i < 4; i++) {
                        int bx = start_x + i * (box_w + gap);
                        bool sel = (i == pos);
                        uint32_t bg = sel ? UI_COL_SEL_BG : UI_COL_BAR_BG;
                        uint32_t border = sel ? UI_COL_TEXT_ACCENT : UI_COL_DIVIDER;

                        ui_draw_box(frame.disp, bx, box_y, box_w, box_h, bg);
                        ui_draw_box(frame.disp, bx, box_y, box_w, 1, border);
                        ui_draw_box(frame.disp, bx, box_y + box_h - 1, box_w, 1, border);
                        ui_draw_box(frame.disp, bx, box_y, 1, box_h, border);
                        ui_draw_box(frame.disp, bx + box_w - 1, box_y, 1, box_h, border);

                        if (sel) {
                            ui_draw_text_centered(frame.disp, bx, box_w, box_y - 10, "^", UI_COL_TEXT_ACCENT);
                            ui_draw_text_centered(frame.disp, bx, box_w, box_y + box_h + 2, "v", UI_COL_TEXT_ACCENT);
                        }

                        char ch[2];
                        ch[0] = (mask_inactive && !sel) ? '*' : (char)('0' + digits[i]);
                        ch[1] = '\0';
                        ui_draw_text_centered(frame.disp, bx, box_w,
                                              box_y + (box_h - UI_FONT_H) / 2,
                                              ch, sel ? UI_COL_TEXT : UI_COL_TEXT_DIM);
                    }
                }

                ui_render_end(&frame);
            }
        }
    }
}
