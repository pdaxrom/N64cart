/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <stdio.h>
#include <string.h>

#include "ui/ui_core.h"
#include "ui/ui_input.h"
#include "ui/ui_theme.h"
#include "ui/ui_window.h"

#define KB_COLS       10
#define KB_CHAR_ROWS  4
#define KB_ACT_COUNT  5

static const char *const kb_rows_lower[KB_CHAR_ROWS] = {
    "1234567890",
    "abcdefghij",
    "klmnopqrst",
    "uvwxyz_-.!"
};

static const char *const kb_rows_upper[KB_CHAR_ROWS] = {
    "1234567890",
    "ABCDEFGHIJ",
    "KLMNOPQRST",
    "UVWXYZ_-.!"
};

static const char *const kb_act_labels[KB_ACT_COUNT] = {
    "DEL", "SPC", "CASE", "OK", "CAN"
};

static void draw_key_cell(display_context_t disp, int kx, int ky, int kw, int kh,
                          const char *lbl, bool sel, uint32_t txt_col)
{
    ui_draw_box(disp, kx, ky, kw, kh, sel ? UI_COL_KEY_SEL_BG : UI_COL_KEY_BG);
    if (sel) {
        ui_draw_box(disp, kx, ky, kw, 1, UI_COL_TEXT_ACCENT);
        ui_draw_box(disp, kx, ky + kh - 1, kw, 1, UI_COL_TEXT_ACCENT);
    }
    ui_draw_text_centered(disp, kx, kw, ky + 5, lbl, txt_col);
}

bool ui_input_text(const char *title, char *buf, size_t max_len)
{
    if (!buf || max_len < 2) {
        return false;
    }

    char edit[64];
    size_t cap = max_len - 1;
    if (cap >= sizeof(edit)) {
        cap = sizeof(edit) - 1;
    }

    strncpy(edit, buf, cap);
    edit[cap] = '\0';
    size_t len = strlen(edit);

    bool upper = false;
    int row = 1;
    int col = 0;
    bool cursor_on = true;
    uint32_t last_blink_tick = TICKS_READ();

    char count_str[16];
    ui_window_t win = {
        .x = 18,
        .y = 26,
        .w = 284,
        .h = 188,
        .title = title ? title : "Text Input",
        .title_right = count_str,
        .footer = "A:Add B:Del Z:Case Start:OK",
    };

    int cx = ui_window_content_x(&win);
    int cy = ui_window_content_y(&win) + 2;
    int cw = ui_window_content_w(&win);

    int grid_y = cy + 26;
    int cell_w = 26;
    int cell_h = 18;
    int gap_x = 1;
    int gap_y = 2;
    int grid_w = KB_COLS * cell_w + (KB_COLS - 1) * gap_x;
    int grid_x = win.x + (win.w - grid_w) / 2;

    int act_y = grid_y + KB_CHAR_ROWS * (cell_h + gap_y) + 4;
    int act_w = 53;
    int act_gap = 1;
    int act_total_w = KB_ACT_COUNT * act_w + (KB_ACT_COUNT - 1) * act_gap;
    int act_x0 = win.x + (win.w - act_total_w) / 2;

    ui_dirty_all();

    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            ui_dirty_all();
            return false;
        }

        uint32_t now = TICKS_READ();
        if (TICKS_DISTANCE(last_blink_tick, now) >= TICKS_FROM_MS(450)) {
            last_blink_tick = now;
            cursor_on = !cursor_on;
            ui_dirty_add(cx, cy, cw, 18);
        }

        int prev_row = row;
        int prev_col = col;
        bool text_changed = false;
        bool case_changed = false;

        if (in.nav_up) {
            if (row == KB_CHAR_ROWS) {
                row = KB_CHAR_ROWS - 1;
                col = col * 2;
            } else if (row > 0) {
                row--;
            } else {
                row = KB_CHAR_ROWS;
                col = col / 2;
            }
        } else if (in.nav_down) {
            if (row < KB_CHAR_ROWS - 1) {
                row++;
            } else if (row == KB_CHAR_ROWS - 1) {
                row = KB_CHAR_ROWS;
                col = col / 2;
            } else {
                row = 0;
                col = col * 2;
            }
        } else if (in.nav_left) {
            int cols = (row == KB_CHAR_ROWS) ? KB_ACT_COUNT : KB_COLS;
            col = (col + cols - 1) % cols;
        } else if (in.nav_right) {
            int cols = (row == KB_CHAR_ROWS) ? KB_ACT_COUNT : KB_COLS;
            col = (col + 1) % cols;
        }

        if (row != prev_row || col != prev_col) {
            if (prev_row < KB_CHAR_ROWS) {
                ui_dirty_add(grid_x + prev_col * (cell_w + gap_x),
                             grid_y + prev_row * (cell_h + gap_y), cell_w, cell_h);
            } else {
                ui_dirty_add(act_x0 + prev_col * (act_w + act_gap), act_y, act_w, cell_h);
            }
            if (row < KB_CHAR_ROWS) {
                ui_dirty_add(grid_x + col * (cell_w + gap_x),
                             grid_y + row * (cell_h + gap_y), cell_w, cell_h);
            } else {
                ui_dirty_add(act_x0 + col * (act_w + act_gap), act_y, act_w, cell_h);
            }
        }

        if (in.pressed.z || in.pressed.c_up) {
            upper = !upper;
            case_changed = true;
        }
        if (in.pressed.b) {
            if (len > 0) {
                edit[--len] = '\0';
                text_changed = true;
            }
        }
        if (in.pressed.l) {
            ui_dirty_all();
            return false;
        }
        if (in.pressed.start) {
            if (len > 0) {
                strncpy(buf, edit, max_len - 1);
                buf[max_len - 1] = '\0';
                ui_dirty_all();
                return true;
            }
        }

        if (in.pressed.a) {
            const char *const *rows = upper ? kb_rows_upper : kb_rows_lower;
            if (row < KB_CHAR_ROWS) {
                if (len < cap) {
                    edit[len++] = rows[row][col];
                    edit[len] = '\0';
                    text_changed = true;
                }
            } else {
                switch (col) {
                case 0: /* DEL */
                    if (len > 0) {
                        edit[--len] = '\0';
                        text_changed = true;
                    }
                    break;
                case 1: /* SPC */
                    if (len < cap) {
                        edit[len++] = ' ';
                        edit[len] = '\0';
                        text_changed = true;
                    }
                    break;
                case 2: /* CASE */
                    upper = !upper;
                    case_changed = true;
                    break;
                case 3: /* OK */
                    if (len > 0) {
                        strncpy(buf, edit, max_len - 1);
                        buf[max_len - 1] = '\0';
                        ui_dirty_all();
                        return true;
                    }
                    break;
                case 4: /* CAN */
                    ui_dirty_all();
                    return false;
                }
            }
        }

        if (text_changed) {
            cursor_on = true;
            last_blink_tick = now;
            ui_dirty_add(cx, cy, cw, 18);
            ui_dirty_add(win.x + win.w - 64, win.y + 1, 63, 16);
        }
        if (case_changed) {
            ui_dirty_add(grid_x, grid_y, grid_w, KB_CHAR_ROWS * (cell_h + gap_y));
            ui_dirty_add(act_x0 + 2 * (act_w + act_gap), act_y, act_w, cell_h);
        }

        if (ui_dirty_is_view_pending()) {
            snprintf(count_str, sizeof(count_str), "%u/%u", (unsigned)len, (unsigned)cap);

            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                if (frame.full_redraw) {
                    ui_window_draw_root(frame.disp, &win);
                } else if (ui_render_rect_dirty(&frame, win.x + win.w - 64, win.y + 1, 63, 16)) {
                    ui_window_redraw_title_right(frame.disp, &win, 64);
                }

                if (ui_render_rect_dirty(&frame, cx, cy, cw, 18)) {
                    ui_draw_frame(frame.disp, cx, cy, cw, 18, UI_COL_INPUT_BG, UI_COL_DIVIDER);
                    char display_text[68];
                    snprintf(display_text, sizeof(display_text), "%s%s", edit, cursor_on ? "_" : " ");
                    int max_vis = (cw - 8) / UI_FONT_W;
                    int dlen = (int)strlen(display_text);
                    const char *shown = display_text;
                    if (dlen > max_vis && max_vis > 0) {
                        shown = display_text + (dlen - max_vis);
                    }
                    ui_draw_text_clipped(frame.disp, cx + 4, cy + 5, cw - 8, UI_FONT_H + 2, 0,
                                         shown, UI_COL_TEXT);
                }

                const char *const *rows = upper ? kb_rows_upper : kb_rows_lower;
                for (int r = 0; r < KB_CHAR_ROWS; r++) {
                    for (int c = 0; c < KB_COLS; c++) {
                        int kx = grid_x + c * (cell_w + gap_x);
                        int ky = grid_y + r * (cell_h + gap_y);
                        if (!ui_render_rect_dirty(&frame, kx, ky, cell_w, cell_h)) {
                            continue;
                        }
                        bool sel = (row == r && col == c);
                        char ch[2] = { rows[r][c], '\0' };
                        draw_key_cell(frame.disp, kx, ky, cell_w, cell_h, ch, sel,
                                      sel ? UI_COL_TEXT_ACCENT : UI_COL_TEXT);
                    }
                }

                for (int a = 0; a < KB_ACT_COUNT; a++) {
                    int ax = act_x0 + a * (act_w + act_gap);
                    if (!ui_render_rect_dirty(&frame, ax, act_y, act_w, cell_h)) {
                        continue;
                    }
                    bool sel = (row == KB_CHAR_ROWS && col == a);
                    const char *lbl = (a == 2) ? (upper ? "abc" : "ABC") : kb_act_labels[a];
                    uint32_t col_txt = UI_COL_TEXT;
                    if (a == 3) {
                        col_txt = UI_COL_TEXT_OK;
                    } else if (a == 4) {
                        col_txt = UI_COL_TEXT_ERR;
                    } else if (sel) {
                        col_txt = UI_COL_TEXT_ACCENT;
                    }
                    draw_key_cell(frame.disp, ax, act_y, act_w, cell_h, lbl, sel, col_txt);
                }

                ui_render_end(&frame);
            }
        }
    }

    return false;
}
