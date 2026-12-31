/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <stdio.h>
#include <string.h>

#include "core/keyboard.h"
#include "ui/ui_core.h"
#include "ui/ui_input.h"
#include "ui/ui_theme.h"
#include "ui/ui_window.h"

#define KB_COLS       10
#define KB_CHAR_ROWS  4
#define KB_ACT_COUNT  5

typedef enum {
    KB_PAGE_LOWER = 0,
    KB_PAGE_UPPER,
    KB_PAGE_SYM,
    KB_PAGE_COUNT,
} kb_page_t;

static const char *const kb_rows_lower_file[KB_CHAR_ROWS] = {
    "1234567890",
    "abcdefghij",
    "klmnopqrst",
    "uvwxyz_-.!"
};

static const char *const kb_rows_upper_file[KB_CHAR_ROWS] = {
    "1234567890",
    "ABCDEFGHIJ",
    "KLMNOPQRST",
    "UVWXYZ_-.!"
};

static const char *const kb_rows_lower_path[KB_CHAR_ROWS] = {
    "1234567890",
    "abcdefghij",
    "klmnopqrst",
    "uvwxyz_-./"
};

static const char *const kb_rows_upper_path[KB_CHAR_ROWS] = {
    "1234567890",
    "ABCDEFGHIJ",
    "KLMNOPQRST",
    "UVWXYZ_-./"
};

static const char *const kb_rows_sym_text[KB_CHAR_ROWS] = {
    "!@#$%^&*()",
    "-_=+[]{};:",
    "'\",.<>/?\\|",
    "~`01234567"
};

static const char *const kb_rows_sym_path[KB_CHAR_ROWS] = {
    "!@#$%^&*()",
    "-_=+[]{};:",
    "'\",.<>/?~`",
    "0123456789"
};

static const char *const kb_rows_sym_file[KB_CHAR_ROWS] = {
    "!@#$%^&*()",
    "-_=+[]{};:",
    "'\",.<>?~`_",
    "0123456789"
};

static const char *const kb_act_labels[KB_ACT_COUNT] = {
    "DEL", "SPC", "CASE", "OK", "CAN"
};

static bool is_char_allowed(ui_input_type_t type, char ch)
{
    if (ch < 0x20 || ch > 0x7E) {
        return false;
    }
    switch (type) {
    case UI_INPUT_FILENAME:
        return ch != '/' && ch != '\\' && ch != '|';
    case UI_INPUT_PATH:
        return ch != '\\' && ch != '|';
    case UI_INPUT_TEXT:
    default:
        return true;
    }
}

static const char *const *get_osk_rows(ui_input_type_t type, kb_page_t page)
{
    if (page == KB_PAGE_SYM) {
        if (type == UI_INPUT_FILENAME) {
            return kb_rows_sym_file;
        }
        if (type == UI_INPUT_PATH) {
            return kb_rows_sym_path;
        }
        return kb_rows_sym_text;
    }
    if (type == UI_INPUT_FILENAME) {
        return (page == KB_PAGE_UPPER) ? kb_rows_upper_file : kb_rows_lower_file;
    }
    return (page == KB_PAGE_UPPER) ? kb_rows_upper_path : kb_rows_lower_path;
}

static const char *get_page_btn_label(kb_page_t page)
{
    switch (page) {
    case KB_PAGE_LOWER:
        return "ABC";
    case KB_PAGE_UPPER:
        return "#+-";
    case KB_PAGE_SYM:
    default:
        return "abc";
    }
}

static bool is_word_char(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

static void draw_key_cell(display_context_t disp, const ui_window_t *win, bool clear_bg,
                          int kx, int ky, int kw, int kh,
                          const char *lbl, bool sel, uint32_t txt_col)
{
    if (clear_bg && !sel) {
        ui_window_clear_rect(disp, win, kx, ky, kw, kh);
    }
    ui_draw_box(disp, kx, ky, kw, kh, sel ? UI_COL_KEY_SEL_BG : UI_COL_KEY_BG);
    if (sel) {
        ui_draw_box(disp, kx, ky, kw, 1, UI_COL_TEXT_ACCENT);
        ui_draw_box(disp, kx, ky + kh - 1, kw, 1, UI_COL_TEXT_ACCENT);
    }
    ui_draw_text_centered(disp, kx, kw, ky + 5, lbl, txt_col);
}

static void insert_char_at(char *edit, size_t *len, size_t *cursor, size_t cap, char ch)
{
    if (*len >= cap) {
        return;
    }
    memmove(&edit[*cursor + 1], &edit[*cursor], *len - *cursor + 1);
    edit[*cursor] = ch;
    (*cursor)++;
    (*len)++;
}

static bool delete_before_cursor(char *edit, size_t *len, size_t *cursor)
{
    if (*cursor == 0) {
        return false;
    }
    memmove(&edit[*cursor - 1], &edit[*cursor], *len - *cursor + 1);
    (*cursor)--;
    (*len)--;
    return true;
}

static bool delete_at_cursor(char *edit, size_t *len, size_t cursor)
{
    if (cursor >= *len) {
        return false;
    }
    memmove(&edit[cursor], &edit[cursor + 1], *len - cursor);
    (*len)--;
    return true;
}

enum {
    INP_F_OK = 1,
    INP_F_CANCEL = 2,
    INP_F_DEL = 3,
};

static const ui_footer_btn_t inp_osk_footer_btns[] = {
    { "A:Add", 0, NULL, NULL },
    { "B:Del", INP_F_DEL, NULL, NULL },
    { "C-L/R:Cur", 0, NULL, NULL },
    { "St:OK", INP_F_OK, NULL, NULL },
};

static const ui_footer_btn_t inp_kbd_footer_btns[] = {
    { "Enter:OK", INP_F_OK, NULL, NULL },
    { "Esc:Cancel", INP_F_CANCEL, NULL, NULL },
    { "L/R:Cur", 0, NULL, NULL },
};

static void build_window_layout(bool show_osk, const char *title, const char *count_str,
                                ui_window_t *win, int *cx, int *cy, int *cw)
{
    memset(win, 0, sizeof(*win));
    win->x = 18;
    win->w = 284;
    win->title = title ? title : "Text Input";
    win->title_right = count_str;

    if (show_osk) {
        win->y = 26;
        win->h = 188;
        win->footer_btns = inp_osk_footer_btns;
        win->footer_btn_count = 4;
        *cx = ui_window_content_x(win);
        *cy = ui_window_content_y(win) + 2;
        *cw = ui_window_content_w(win);
    } else {
        win->y = 82;
        win->h = 74;
        win->footer_btns = inp_kbd_footer_btns;
        win->footer_btn_count = 3;
        *cx = ui_window_content_x(win);
        *cy = ui_window_content_y(win) + 4;
        *cw = ui_window_content_w(win);
    }
}

bool ui_input_text_typed(const char *title, char *buf, size_t max_len, ui_input_type_t type)
{
    if (!buf || max_len < 2) {
        return false;
    }

    char edit[256];
    size_t cap = max_len - 1;
    if (cap >= sizeof(edit)) {
        cap = sizeof(edit) - 1;
    }

    strncpy(edit, buf, cap);
    edit[cap] = '\0';
    size_t len = strlen(edit);
    size_t cursor = len;
    size_t view_start = 0;

    bool allow_empty = (type == UI_INPUT_TEXT);

    keyboard_poll();
    bool show_osk = !keyboard_is_connected();
    kb_page_t kb_page = KB_PAGE_LOWER;
    int row = 1;
    int col = 0;
    bool cursor_on = true;
    uint32_t last_blink_tick = TICKS_READ();

    char count_str[16];
    ui_window_t win;
    int cx = 0;
    int cy = 0;
    int cw = 0;
    build_window_layout(show_osk, title, count_str, &win, &cx, &cy, &cw);

    const int cell_w = 26;
    const int cell_h = 18;
    const int gap_x = 1;
    const int gap_y = 2;
    const int grid_w = KB_COLS * cell_w + (KB_COLS - 1) * gap_x;
    const int act_w = 53;
    const int act_gap = 1;
    const int act_total_w = KB_ACT_COUNT * act_w + (KB_ACT_COUNT - 1) * act_gap;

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

        int fbtn = ui_window_handle_footer_click(&win, &in);
        if (fbtn == INP_F_OK) {
            if (len > 0 || allow_empty) {
                strncpy(buf, edit, max_len - 1);
                buf[max_len - 1] = '\0';
                ui_dirty_all();
                return true;
            }
            continue;
        }
        if (fbtn == INP_F_CANCEL) {
            ui_dirty_all();
            return false;
        }
        if (fbtn == INP_F_DEL) {
            in.mouse.right_pressed = true;
        }

        bool pad_pressed = (in.pressed.raw != 0 && in.kbd.key == KBD_KEY_NONE);
        bool mouse_want_osk = (!show_osk &&
                               (in.mouse.middle_pressed ||
                                (in.mouse.left_pressed &&
                                 ui_point_in_rect(in.mouse.x, in.mouse.y, cx, cy + 20, cw, 16))));

        /* Adaptive OSK visibility: hide on physical keyboard input, show on gamepad or hint click */
        if (!show_osk) {
            if (!keyboard_is_connected() || pad_pressed || mouse_want_osk) {
                show_osk = true;
                build_window_layout(show_osk, title, count_str, &win, &cx, &cy, &cw);
                cursor_on = true;
                last_blink_tick = now;
                ui_dirty_all();
                continue;
            }
        } else if (in.kbd.key != KBD_KEY_NONE) {
            show_osk = false;
            build_window_layout(show_osk, title, count_str, &win, &cx, &cy, &cw);
            cursor_on = true;
            last_blink_tick = now;
            ui_dirty_all();
        }

        bool text_changed = false;
        bool cursor_moved = false;
        bool case_changed = false;

        /* Mouse click inside text box positions cursor directly (both modes) */
        if (in.mouse.left_pressed && ui_point_in_rect(in.mouse.x, in.mouse.y, cx, cy, cw, 18)) {
            int rel_x = in.mouse.x - (cx + 4);
            int char_col = (rel_x + (UI_FONT_W / 2)) / UI_FONT_W;
            if (char_col < 0) {
                char_col = 0;
            }
            size_t new_cur = view_start + (size_t)char_col;
            if (new_cur > len) {
                new_cur = len;
            }
            if (new_cur != cursor) {
                cursor = new_cur;
                cursor_moved = true;
            }
        }

        if (!show_osk) {
            /* Physical keyboard line editing mode */
            switch (in.kbd.key) {
            case KBD_KEY_ESC:
                ui_dirty_all();
                return false;

            case KBD_KEY_ENTER:
                if (len > 0 || allow_empty) {
                    strncpy(buf, edit, max_len - 1);
                    buf[max_len - 1] = '\0';
                    ui_dirty_all();
                    return true;
                }
                break;

            case KBD_KEY_LEFT:
                if (cursor > 0) {
                    if (in.kbd.ctrl) {
                        while (cursor > 0 && !is_word_char(edit[cursor - 1])) {
                            cursor--;
                        }
                        while (cursor > 0 && is_word_char(edit[cursor - 1])) {
                            cursor--;
                        }
                    } else {
                        cursor--;
                    }
                    cursor_moved = true;
                }
                break;

            case KBD_KEY_RIGHT:
                if (cursor < len) {
                    if (in.kbd.ctrl) {
                        while (cursor < len && is_word_char(edit[cursor])) {
                            cursor++;
                        }
                        while (cursor < len && !is_word_char(edit[cursor])) {
                            cursor++;
                        }
                    } else {
                        cursor++;
                    }
                    cursor_moved = true;
                }
                break;

            case KBD_KEY_HOME:
                if (cursor != 0) {
                    cursor = 0;
                    cursor_moved = true;
                }
                break;

            case KBD_KEY_END:
                if (cursor != len) {
                    cursor = len;
                    cursor_moved = true;
                }
                break;

            case KBD_KEY_BACKSPACE:
                if (in.kbd.shift) {
                    if (delete_at_cursor(edit, &len, cursor)) {
                        text_changed = true;
                    }
                } else if (delete_before_cursor(edit, &len, &cursor)) {
                    text_changed = true;
                }
                break;

            case KBD_KEY_CHAR:
                if (in.kbd.ctrl) {
                    char c = in.kbd.ch;
                    if (c >= 'A' && c <= 'Z') {
                        c = (char)(c - 'A' + 'a');
                    }
                    if (c == 'a' && cursor != 0) {
                        cursor = 0;
                        cursor_moved = true;
                    } else if (c == 'e' && cursor != len) {
                        cursor = len;
                        cursor_moved = true;
                    } else if (c == 'd' && delete_at_cursor(edit, &len, cursor)) {
                        text_changed = true;
                    } else if (c == 'u' && len > 0) {
                        edit[0] = '\0';
                        len = 0;
                        cursor = 0;
                        text_changed = true;
                    } else if (c == 'k' && cursor < len) {
                        edit[cursor] = '\0';
                        len = cursor;
                        text_changed = true;
                    }
                } else if (!in.kbd.alt) {
                    char ch = in.kbd.ch;
                    if (is_char_allowed(type, ch) && len < cap) {
                        insert_char_at(edit, &len, &cursor, cap, ch);
                        text_changed = true;
                    }
                }
                break;

            default:
                break;
            }
        } else {
            /* On-screen keyboard mode (gamepad) */
            int grid_y = cy + 26;
            int grid_x = win.x + (win.w - grid_w) / 2;
            int act_y = grid_y + KB_CHAR_ROWS * (cell_h + gap_y) + 4;
            int act_x0 = win.x + (win.w - act_total_w) / 2;

            int prev_row = row;
            int prev_col = col;
            bool mouse_click_key = false;

            if (in.mouse.right_pressed) {
                in.pressed.b = 1;
            }

            if (in.mouse.moved || in.mouse.left_pressed) {
                for (int r = 0; r < KB_CHAR_ROWS; r++) {
                    for (int c = 0; c < KB_COLS; c++) {
                        int kx = grid_x + c * (cell_w + gap_x);
                        int ky = grid_y + r * (cell_h + gap_y);
                        if (ui_point_in_rect(in.mouse.x, in.mouse.y, kx, ky, cell_w, cell_h)) {
                            row = r;
                            col = c;
                            if (in.mouse.left_pressed) {
                                mouse_click_key = true;
                            }
                            break;
                        }
                    }
                }
                for (int a = 0; a < KB_ACT_COUNT; a++) {
                    int ax = act_x0 + a * (act_w + act_gap);
                    if (ui_point_in_rect(in.mouse.x, in.mouse.y, ax, act_y, act_w, cell_h)) {
                        row = KB_CHAR_ROWS;
                        col = a;
                        if (in.mouse.left_pressed) {
                            mouse_click_key = true;
                        }
                        break;
                    }
                }
            }
            if (mouse_click_key) {
                in.pressed.a = 1;
            }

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

            if (in.pressed.c_left && cursor > 0) {
                cursor--;
                cursor_moved = true;
            } else if (in.pressed.c_right && cursor < len) {
                cursor++;
                cursor_moved = true;
            }

            if (in.pressed.z || in.pressed.c_up) {
                kb_page = (kb_page_t)((kb_page + 1) % KB_PAGE_COUNT);
                case_changed = true;
            }
            if (in.pressed.b) {
                if (delete_before_cursor(edit, &len, &cursor)) {
                    text_changed = true;
                }
            }
            if (in.pressed.l) {
                ui_dirty_all();
                return false;
            }
            if (in.pressed.start) {
                if (len > 0 || allow_empty) {
                    strncpy(buf, edit, max_len - 1);
                    buf[max_len - 1] = '\0';
                    ui_dirty_all();
                    return true;
                }
            }

            if (in.pressed.a) {
                const char *const *rows = get_osk_rows(type, kb_page);
                if (row < KB_CHAR_ROWS) {
                    char ch = rows[row][col];
                    if (is_char_allowed(type, ch) && len < cap) {
                        insert_char_at(edit, &len, &cursor, cap, ch);
                        text_changed = true;
                    }
                } else {
                    switch (col) {
                    case 0: /* DEL */
                        if (delete_before_cursor(edit, &len, &cursor)) {
                            text_changed = true;
                        }
                        break;
                    case 1: /* SPC */
                        if (is_char_allowed(type, ' ') && len < cap) {
                            insert_char_at(edit, &len, &cursor, cap, ' ');
                            text_changed = true;
                        }
                        break;
                    case 2: /* CASE */
                        kb_page = (kb_page_t)((kb_page + 1) % KB_PAGE_COUNT);
                        case_changed = true;
                        break;
                    case 3: /* OK */
                        if (len > 0 || allow_empty) {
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

            if (case_changed) {
                ui_dirty_add(grid_x, grid_y, grid_w, KB_CHAR_ROWS * (cell_h + gap_y));
                ui_dirty_add(act_x0 + 2 * (act_w + act_gap), act_y, act_w, cell_h);
            }
        }

        if (text_changed || cursor_moved) {
            cursor_on = true;
            last_blink_tick = now;
            ui_dirty_add(cx, cy, cw, 18);
            if (text_changed) {
                ui_dirty_add(win.x + win.w - 64, win.y + 1, 63, 16);
            }
        }

        if (ui_dirty_is_view_pending()) {
            snprintf(count_str, sizeof(count_str), "%u/%u", (unsigned)len, (unsigned)cap);

            int max_vis = (cw - 8) / UI_FONT_W;
            if (max_vis < 2) {
                max_vis = 2;
            }
            if (len < (size_t)max_vis) {
                view_start = 0;
            } else {
                if (cursor < view_start) {
                    view_start = cursor;
                } else if (cursor == view_start && view_start > 0) {
                    view_start = (view_start > 4) ? (view_start - 4) : 0;
                } else if (cursor >= view_start + (size_t)max_vis) {
                    view_start = cursor - (size_t)max_vis + 1;
                }
                if (view_start > len) {
                    view_start = len;
                }
            }

            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                if (frame.full_redraw) {
                    ui_window_draw_root(frame.disp, &win);
                    if (!show_osk) {
                        ui_draw_text_centered(frame.disp, cx, cw, cy + 23,
                                              "Gamepad button: on-screen keyboard", UI_COL_TEXT_DIM);
                    }
                } else if (ui_render_rect_dirty(&frame, win.x + win.w - 64, win.y + 1, 63, 16)) {
                    ui_window_redraw_title_right(frame.disp, &win, 64);
                }

                if (ui_render_rect_dirty(&frame, cx, cy, cw, 18)) {
                    ui_draw_frame(frame.disp, cx, cy, cw, 18, UI_COL_INPUT_BG, UI_COL_DIVIDER);

                    char vis_buf[64];
                    size_t avail = len - view_start;
                    size_t show_len = (avail < (size_t)max_vis) ? avail : (size_t)max_vis;
                    if (show_len >= sizeof(vis_buf)) {
                        show_len = sizeof(vis_buf) - 1;
                    }
                    memcpy(vis_buf, edit + view_start, show_len);
                    vis_buf[show_len] = '\0';

                    ui_draw_text_clipped(frame.disp, cx + 4, cy + 5, cw - 8, UI_FONT_H + 2, 0,
                                         vis_buf, UI_COL_TEXT);

                    if (cursor_on) {
                        int cur_col = (int)(cursor - view_start);
                        int cur_x = cx + 4 + cur_col * UI_FONT_W;
                        if (cur_col > 0) {
                            cur_x--;
                        }
                        if (cur_x >= cx + 2 && cur_x < cx + cw - 2) {
                            ui_draw_box(frame.disp, cur_x, cy + 3, 2, UI_FONT_H + 4, UI_COL_TEXT_ACCENT);
                        }
                    }
                }

                if (show_osk) {
                    int grid_y = cy + 26;
                    int grid_x = win.x + (win.w - grid_w) / 2;
                    int act_y = grid_y + KB_CHAR_ROWS * (cell_h + gap_y) + 4;
                    int act_x0 = win.x + (win.w - act_total_w) / 2;

                    const char *const *rows = get_osk_rows(type, kb_page);
                    for (int r = 0; r < KB_CHAR_ROWS; r++) {
                        for (int c = 0; c < KB_COLS; c++) {
                            int kx = grid_x + c * (cell_w + gap_x);
                            int ky = grid_y + r * (cell_h + gap_y);
                            if (!ui_render_rect_dirty(&frame, kx, ky, cell_w, cell_h)) {
                                continue;
                            }
                            bool sel = (row == r && col == c);
                            char ch[2] = { rows[r][c], '\0' };
                            draw_key_cell(frame.disp, &win, !frame.full_redraw,
                                          kx, ky, cell_w, cell_h, ch, sel,
                                          sel ? UI_COL_TEXT_ACCENT : UI_COL_TEXT);
                        }
                    }

                    for (int a = 0; a < KB_ACT_COUNT; a++) {
                        int ax = act_x0 + a * (act_w + act_gap);
                        if (!ui_render_rect_dirty(&frame, ax, act_y, act_w, cell_h)) {
                            continue;
                        }
                        bool sel = (row == KB_CHAR_ROWS && col == a);
                        const char *lbl = (a == 2) ? get_page_btn_label(kb_page) : kb_act_labels[a];
                        uint32_t col_txt = UI_COL_TEXT;
                        if (a == 3) {
                            col_txt = UI_COL_TEXT_OK;
                        } else if (a == 4) {
                            col_txt = UI_COL_TEXT_ERR;
                        } else if (sel) {
                            col_txt = UI_COL_TEXT_ACCENT;
                        }
                        draw_key_cell(frame.disp, &win, !frame.full_redraw,
                                      ax, act_y, act_w, cell_h, lbl, sel, col_txt);
                    }
                }

                ui_render_end(&frame);
            }
        }
    }

    return false;
}

bool ui_input_text(const char *title, char *buf, size_t max_len)
{
    return ui_input_text_typed(title, buf, max_len, UI_INPUT_TEXT);
}
