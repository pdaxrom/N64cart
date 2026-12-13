/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "ui/ui_core.h"
#include "ui/ui_textbox.h"
#include "ui/ui_theme.h"
#include "ui/ui_window.h"

#define TEXTBOX_MAX_LINES    512
#define TEXTBOX_LINE_BUF     96
#define TEXTBOX_ROW_H        11
#define TEXTBOX_VISIBLE_ROWS 14

typedef enum {
    TB_LINE_NORMAL = 0,
    TB_LINE_HEADING,
    TB_LINE_DIVIDER,
} tb_line_kind_t;

typedef struct {
    char text[TEXTBOX_LINE_BUF];
    tb_line_kind_t kind;
    uint32_t start_color;
} tb_line_t;

static tb_line_t tb_lines[TEXTBOX_MAX_LINES];

static bool parse_color_tag(const char *p, uint32_t *color_out)
{
    if (p[0] != '{' || p[1] == '\0' || p[2] != '}') {
        return false;
    }
    switch (p[1]) {
    case 'w': *color_out = UI_COL_TEXT;        return true;
    case 'y': *color_out = UI_COL_TEXT_ACCENT; return true;
    case 'c': *color_out = UI_COL_TEXT_DIR;    return true;
    case 'g': *color_out = UI_COL_TEXT_OK;     return true;
    case 'r': *color_out = UI_COL_TEXT_ERR;    return true;
    case 'd': *color_out = UI_COL_TEXT_DIM;    return true;
    default:  return false;
    }
}

static char sanitize_char(unsigned char ch)
{
    if (ch >= 32 && ch <= 126) {
        return (char)ch;
    }
    return '.';
}

static int layout_text(const char *src, int max_cols, bool parse_markup)
{
    int count = 0;
    if (!src || max_cols < 8) {
        return 0;
    }

    const char *p = src;
    while (*p != '\0' && count < TEXTBOX_MAX_LINES) {
        const char *eol = p;
        while (*eol && *eol != '\n' && *eol != '\r') {
            eol++;
        }

        size_t raw_len = (size_t)(eol - p);
        if (parse_markup && raw_len == 3 && p[0] == '-' && p[1] == '-' && p[2] == '-') {
            tb_lines[count].text[0] = '\0';
            tb_lines[count].kind = TB_LINE_DIVIDER;
            tb_lines[count].start_color = UI_COL_DIVIDER;
            count++;
        } else if (raw_len == 0) {
            tb_lines[count].text[0] = '\0';
            tb_lines[count].kind = TB_LINE_NORMAL;
            tb_lines[count].start_color = UI_COL_TEXT;
            count++;
        } else {
            tb_line_kind_t kind = TB_LINE_NORMAL;
            uint32_t cur_col = UI_COL_TEXT;
            const char *line_p = p;

            if (parse_markup && raw_len >= 2 && line_p[0] == '#' && line_p[1] == ' ') {
                kind = TB_LINE_HEADING;
                cur_col = UI_COL_TEXT_ACCENT;
                line_p += 2;
            }

            while (line_p < eol && count < TEXTBOX_MAX_LINES) {
                tb_line_t *dst = &tb_lines[count];
                dst->kind = kind;
                dst->start_color = cur_col;

                int vis = 0;
                size_t out_len = 0;
                const char *scan = line_p;
                const char *last_space_scan = NULL;
                size_t last_space_out = 0;
                uint32_t last_space_col = cur_col;
                uint32_t run_col = cur_col;

                while (scan < eol && out_len + 4 < TEXTBOX_LINE_BUF) {
                    uint32_t tag_col;
                    if (parse_markup && scan + 2 < eol && parse_color_tag(scan, &tag_col)) {
                        dst->text[out_len++] = scan[0];
                        dst->text[out_len++] = scan[1];
                        dst->text[out_len++] = scan[2];
                        run_col = tag_col;
                        scan += 3;
                        continue;
                    }

                    if (*scan == '\t') {
                        int spaces = 4 - (vis & 3);
                        if (vis + spaces > max_cols) {
                            if (last_space_scan && last_space_scan > line_p) {
                                out_len = last_space_out;
                                scan = last_space_scan + 1;
                                run_col = last_space_col;
                            }
                            break;
                        }
                        last_space_scan = scan;
                        last_space_out = out_len;
                        last_space_col = run_col;
                        for (int s = 0; s < spaces && out_len + 1 < TEXTBOX_LINE_BUF; s++) {
                            dst->text[out_len++] = ' ';
                            vis++;
                        }
                        scan++;
                        continue;
                    }

                    if (vis >= max_cols) {
                        if (last_space_scan && last_space_scan > line_p) {
                            out_len = last_space_out;
                            scan = last_space_scan + 1;
                            run_col = last_space_col;
                        }
                        break;
                    }

                    if (*scan == ' ') {
                        last_space_scan = scan;
                        last_space_out = out_len;
                        last_space_col = run_col;
                    }

                    dst->text[out_len++] = sanitize_char((unsigned char)*scan);
                    scan++;
                    vis++;
                }

                dst->text[out_len] = '\0';
                count++;
                cur_col = run_col;
                line_p = scan;

                if (parse_markup) {
                    while (line_p < eol && *line_p == ' ' && scan != eol) {
                        line_p++;
                    }
                }
            }
        }

        p = eol;
        if (*p == '\r') {
            p++;
        }
        if (*p == '\n') {
            p++;
        }
    }

    return count;
}

static void draw_text_line(display_context_t disp, int vx, int vy, int vw,
                           const tb_line_t *line, bool parse_markup)
{
    if (line->kind == TB_LINE_DIVIDER) {
        ui_draw_box(disp, vx, vy + 4, vw, 1, UI_COL_DIVIDER);
        return;
    }

    if (!parse_markup) {
        ui_draw_text_clipped(disp, vx, vy, vw, UI_FONT_H + 2, 0, line->text, line->start_color);
        return;
    }

    uint32_t col = line->start_color;
    int x = vx;
    const char *p = line->text;
    char seg[TEXTBOX_LINE_BUF];

    while (*p != '\0') {
        size_t slen = 0;
        uint32_t next_col = col;
        bool found_tag = false;

        while (*p != '\0' && slen + 1 < sizeof(seg)) {
            if (parse_color_tag(p, &next_col)) {
                p += 3;
                found_tag = true;
                break;
            }
            seg[slen++] = *p++;
        }

        if (slen > 0) {
            seg[slen] = '\0';
            ui_draw_text(disp, x, vy, seg, col);
            x += (int)slen * UI_FONT_W;
        }
        if (found_tag) {
            col = next_col;
        }
    }

    if (line->kind == TB_LINE_HEADING) {
        ui_draw_box(disp, vx, vy + 9, vw, 1, UI_COL_DIVIDER);
    }
}

static void textbox_run(const char *title, const char *text, bool parse_markup)
{
    if (!text) {
        return;
    }

    enum { TB_ACT_CLOSE = 1 };
    const ui_footer_btn_t footer_btns[] = {
        { "U/D:Scroll", 0, NULL, NULL },
        { "L/R:Page", 0, NULL, NULL },
        { "B:Close", TB_ACT_CLOSE, NULL, NULL },
    };

    ui_window_t win = {
        .x = 16,
        .y = 14,
        .w = 288,
        .h = 212,
        .title = title ? title : "Text",
        .title_right = NULL,
        .footer = NULL,
        .footer_btns = footer_btns,
        .footer_btn_count = 3,
    };

    int cx = ui_window_content_x(&win);
    int cy = ui_window_content_y(&win) + 2;
    int cw = ui_window_content_w(&win);

    int max_cols = (cw - 8) / UI_FONT_W;
    int total_lines = layout_text(text, max_cols, parse_markup);
    int visible = TEXTBOX_VISIBLE_ROWS;
    int max_top = total_lines - visible;
    if (max_top < 0) {
        max_top = 0;
    }
    int top = 0;
    int bar_h = visible * TEXTBOX_ROW_H;
    char pos_str[16];

    ui_dirty_all();

    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            ui_dirty_all();
        }

        if (ui_window_handle_footer_click(&win, &in) == TB_ACT_CLOSE) {
            ui_dirty_all();
            break;
        }

        if (in.pressed.b || in.pressed.start || in.mouse.right_pressed ||
                (parse_markup && (in.pressed.a || in.pressed.c_up))) {
            ui_dirty_all();
            break;
        }

        int prev_top = top;
        if (max_top > 0 && in.mouse.left_down &&
                ui_point_in_rect(in.mouse.x, in.mouse.y, cx + cw - 7, cy, 9, bar_h)) {
            int rel = in.mouse.y - cy;
            if (rel < 0) {
                rel = 0;
            } else if (rel >= bar_h) {
                rel = bar_h - 1;
            }
            top = (bar_h > 1) ? (rel * max_top) / (bar_h - 1) : 0;
        } else if (in.nav_up) {
            if (top > 0) {
                top--;
            }
        } else if (in.nav_down) {
            if (top < max_top) {
                top++;
            }
        } else if (in.nav_page_up) {
            top -= visible;
            if (top < 0) {
                top = 0;
            }
        } else if (in.nav_page_down) {
            top += visible;
            if (top > max_top) {
                top = max_top;
            }
        }

        if (top != prev_top) {
            ui_dirty_add(cx, cy, cw, bar_h);
            ui_dirty_add(win.x + win.w - 48, win.y + 1, 47, 16);
        }

        if (ui_dirty_is_view_pending()) {
            if (max_top > 0) {
                int pct = (top * 100) / max_top;
                snprintf(pos_str, sizeof(pos_str), "%d%%", pct);
                win.title_right = pos_str;
            } else {
                win.title_right = NULL;
            }

            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                if (frame.full_redraw) {
                    ui_window_draw_root(frame.disp, &win);
                } else if (ui_render_rect_dirty(&frame, win.x + win.w - 48, win.y + 1, 47, 16)) {
                    ui_window_redraw_title_right(frame.disp, &win, 48);
                }

                if (ui_render_rect_dirty(&frame, cx, cy, cw, bar_h)) {
                    if (!frame.full_redraw) {
                        ui_window_clear_rect(frame.disp, &win, cx, cy, cw, bar_h);
                    }

                    int text_w = (max_top > 0) ? (cw - 7) : cw;
                    int rows = total_lines - top;
                    if (rows > visible) {
                        rows = visible;
                    }

                    for (int r = 0; r < rows; r++) {
                        draw_text_line(frame.disp, cx, cy + r * TEXTBOX_ROW_H, text_w,
                                       &tb_lines[top + r], parse_markup);
                    }

                    if (max_top > 0) {
                        int bar_x = cx + cw - 4;
                        ui_draw_box(frame.disp, bar_x, cy, 3, bar_h, UI_COL_BAR_BG);

                        int thumb_h = (bar_h * visible) / total_lines;
                        if (thumb_h < 10) {
                            thumb_h = 10;
                        }
                        int thumb_y = cy + ((bar_h - thumb_h) * top) / max_top;
                        ui_draw_box(frame.disp, bar_x, thumb_y, 3, thumb_h, UI_COL_BAR_FILL);
                    }
                }

                ui_render_end(&frame);
            }
        }
    }
}

void ui_textbox_show(const char *title, const char *markup_text)
{
    textbox_run(title, markup_text, true);
}

void ui_textbox_show_plain(const char *title, const char *plain_text)
{
    textbox_run(title, plain_text, false);
}
