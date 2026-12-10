/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <string.h>

#include "ui/ui_list.h"
#include "ui/ui_theme.h"

#define MARQUEE_HOLD_START_MS  450
#define MARQUEE_HOLD_END_MS    650
#define MARQUEE_STEP_MS        28 /* ~35 virtual px/sec */

static void clamp_list(ui_list_t *list)
{
    if (list->visible_rows < 1) {
        list->visible_rows = 1;
    }
    if (list->count <= 0) {
        list->count = 0;
        list->selected = 0;
        list->top = 0;
        return;
    }
    if (list->selected < 0) {
        list->selected = 0;
    } else if (list->selected >= list->count) {
        list->selected = list->count - 1;
    }

    if (list->selected < list->top) {
        list->top = list->selected;
    } else if (list->selected >= list->top + list->visible_rows) {
        list->top = list->selected - list->visible_rows + 1;
    }

    int max_top = list->count - list->visible_rows;
    if (max_top < 0) {
        max_top = 0;
    }
    if (list->top > max_top) {
        list->top = max_top;
    }
    if (list->top < 0) {
        list->top = 0;
    }
}

static void reset_marquee(ui_list_t *list)
{
    uint32_t now = TICKS_READ();
    list->marquee_px = 0;
    list->marquee_dir = 1;
    list->marquee_last_tick = now;
    list->marquee_hold_until = now + TICKS_FROM_MS(MARQUEE_HOLD_START_MS);
    list->last_selected = list->selected;
}

void ui_list_init(ui_list_t *list, int count, int visible_rows)
{
    memset(list, 0, sizeof(*list));
    list->count = count;
    list->visible_rows = visible_rows;
    list->selected = 0;
    list->top = 0;
    clamp_list(list);
    reset_marquee(list);
}

void ui_list_set_count(ui_list_t *list, int count)
{
    list->count = count;
    clamp_list(list);
    reset_marquee(list);
}

void ui_list_select(ui_list_t *list, int index)
{
    list->selected = index;
    clamp_list(list);
    reset_marquee(list);
}

int ui_list_hit_test(const ui_list_t *list, int vx, int vy, int vw, int row_h, int mx, int my)
{
    if (!list || list->count <= 0 || row_h <= 0) {
        return -1;
    }
    bool show_scrollbar = list->count > list->visible_rows;
    int content_w = vw - (show_scrollbar ? 6 : 0);
    int rows = list->count - list->top;
    if (rows > list->visible_rows) {
        rows = list->visible_rows;
    }
    if (mx < vx || mx >= vx + content_w || my < vy || my >= vy + rows * row_h) {
        return -1;
    }
    int r = (my - vy) / row_h;
    int idx = list->top + r;
    if (idx < 0 || idx >= list->count) {
        return -1;
    }
    return idx;
}

int ui_list_hit_test_arrows(const ui_list_t *list, int idx, int vx, int vw, int mx,
                            ui_list_row_cb_t row_cb, void *user_data)
{
    if (!list || !row_cb || idx < 0 || idx >= list->count) {
        return 0;
    }

    char left_buf[96];
    char right_buf[32];
    uint32_t fg = UI_COL_TEXT;
    left_buf[0] = '\0';
    right_buf[0] = '\0';
    row_cb(idx, left_buf, sizeof(left_buf), right_buf, sizeof(right_buf), &fg, user_data);

    size_t rlen = strlen(right_buf);
    if (rlen < 5 || right_buf[0] != '<' || right_buf[1] != ' ' ||
            right_buf[rlen - 2] != ' ' || right_buf[rlen - 1] != '>') {
        return 0;
    }

    bool show_scrollbar = list->count > list->visible_rows;
    int content_w = vw - (show_scrollbar ? 6 : 0);
    int right_x1 = vx + content_w - 2;
    int right_w = (int)rlen * UI_FONT_W;
    int right_x0 = right_x1 - right_w;
    if (right_x0 < vx) {
        right_x0 = vx;
    }

    int mid = (right_x0 + right_x1) / 2;
    int left_end = right_x0 + UI_FONT_W * 2;
    if (left_end > mid) {
        left_end = mid;
    }
    int right_start = right_x1 - UI_FONT_W * 2;
    if (right_start < mid) {
        right_start = mid;
    }

    if (mx >= right_x0 - 4 && mx < left_end) {
        return -1;
    }
    if (mx >= right_start && mx <= right_x1 + 4) {
        return 1;
    }
    return 0;
}

bool ui_list_select_dirty(ui_list_t *list, int index, int vx, int vy, int vw, int row_h)
{
    if (!list || list->count <= 0) {
        return false;
    }
    int prev_sel = list->selected;
    int prev_top = list->top;
    list->selected = index;
    clamp_list(list);
    if (list->selected == prev_sel && list->top == prev_top) {
        return false;
    }
    reset_marquee(list);
    if (list->top != prev_top) {
        ui_dirty_add(vx, vy, vw, list->visible_rows * row_h);
    } else {
        int r_old = prev_sel - list->top;
        int r_new = list->selected - list->top;
        if (r_old >= 0 && r_old < list->visible_rows) {
            ui_dirty_add(vx, vy + r_old * row_h, vw, row_h);
        }
        if (r_new >= 0 && r_new < list->visible_rows) {
            ui_dirty_add(vx, vy + r_new * row_h, vw, row_h);
        }
    }
    return true;
}

bool ui_list_handle_input(ui_list_t *list, const ui_input_t *input)
{
    if (!list || !input || list->count <= 0) {
        return false;
    }

    int prev = list->selected;
    if (input->nav_up) {
        if (list->selected > 0) {
            list->selected--;
        }
    } else if (input->nav_down) {
        if (list->selected < list->count - 1) {
            list->selected++;
        }
    } else if (input->nav_page_up) {
        list->selected -= list->visible_rows;
        if (list->selected < 0) {
            list->selected = 0;
        }
    } else if (input->nav_page_down) {
        list->selected += list->visible_rows;
        if (list->selected >= list->count) {
            list->selected = list->count - 1;
        }
    }

    clamp_list(list);
    if (list->selected != prev) {
        reset_marquee(list);
        return true;
    }
    return false;
}

bool ui_list_handle_input_dirty(ui_list_t *list, const ui_input_t *input,
                                int vx, int vy, int vw, int row_h)
{
    if (!list || !input || list->count <= 0) {
        return false;
    }

    /* Scrollbar click/drag */
    if (list->count > list->visible_rows && input->mouse.left_down) {
        int bar_h = list->visible_rows * row_h;
        if (ui_point_in_rect(input->mouse.x, input->mouse.y, vx + vw - 7, vy, 9, bar_h)) {
            int max_top = list->count - list->visible_rows;
            int rel = input->mouse.y - vy;
            if (rel < 0) {
                rel = 0;
            } else if (rel >= bar_h) {
                rel = bar_h - 1;
            }
            int new_top = (bar_h > 1) ? (rel * max_top) / (bar_h - 1) : 0;
            if (new_top != list->top) {
                list->top = new_top;
                if (list->selected < list->top) {
                    list->selected = list->top;
                } else if (list->selected >= list->top + list->visible_rows) {
                    list->selected = list->top + list->visible_rows - 1;
                }
                reset_marquee(list);
                ui_dirty_add(vx, vy, vw, bar_h);
                return true;
            }
        }
    }

    int prev_sel = list->selected;
    int prev_top = list->top;
    if (!ui_list_handle_input(list, input)) {
        return false;
    }

    if (list->top != prev_top) {
        ui_dirty_add(vx, vy, vw, list->visible_rows * row_h);
    } else {
        int r_old = prev_sel - list->top;
        int r_new = list->selected - list->top;
        if (r_old >= 0 && r_old < list->visible_rows) {
            ui_dirty_add(vx, vy + r_old * row_h, vw, row_h);
        }
        if (r_new >= 0 && r_new < list->visible_rows) {
            ui_dirty_add(vx, vy + r_new * row_h, vw, row_h);
        }
    }
    return true;
}

static int calc_left_width(int content_w, const char *right_buf)
{
    int right_w = 0;
    if (right_buf[0] != '\0') {
        right_w = (int)strlen(right_buf) * UI_FONT_W + 8;
        int min_right_w = 8 * UI_FONT_W + 8;
        if (right_w < min_right_w) {
            right_w = min_right_w;
        }
    }
    int prefix_w = UI_FONT_W + 2;
    return content_w - 4 - prefix_w - right_w;
}

bool ui_list_step_marquee(ui_list_t *list, int vx, int vy, int vw, int row_h,
                          ui_list_row_cb_t row_cb, void *user_data)
{
    if (!list || !row_cb || list->count <= 0) {
        return false;
    }
    if (list->last_selected != list->selected) {
        reset_marquee(list);
    }

    char left_buf[96];
    char right_buf[32];
    uint32_t fg = UI_COL_TEXT;
    left_buf[0] = '\0';
    right_buf[0] = '\0';
    row_cb(list->selected, left_buf, sizeof(left_buf), right_buf, sizeof(right_buf), &fg, user_data);

    bool show_scrollbar = list->count > list->visible_rows;
    int content_w = vw - (show_scrollbar ? 6 : 0);
    int left_w = calc_left_width(content_w, right_buf);
    int str_w = (int)strlen(left_buf) * UI_FONT_W;
    if (left_w <= 0 || str_w <= left_w) {
        return false;
    }

    uint32_t now = TICKS_READ();
    if (TICKS_BEFORE(now, list->marquee_hold_until)) {
        list->marquee_last_tick = now;
        return false;
    }

    uint32_t elapsed = TICKS_DISTANCE(list->marquee_last_tick, now);
    uint32_t step_ticks = TICKS_FROM_MS(MARQUEE_STEP_MS);
    int steps = (int)(elapsed / step_ticks);
    if (steps <= 0) {
        return false;
    }
    if (steps > 4) {
        steps = 4;
    }

    int max_offset = str_w - left_w + 4;
    int prev_px = list->marquee_px;
    list->marquee_last_tick = now;
    list->marquee_px += list->marquee_dir * steps;
    if (list->marquee_px >= max_offset) {
        list->marquee_px = max_offset;
        list->marquee_dir = -1;
        list->marquee_hold_until = now + TICKS_FROM_MS(MARQUEE_HOLD_END_MS);
    } else if (list->marquee_px <= 0) {
        list->marquee_px = 0;
        list->marquee_dir = 1;
        list->marquee_hold_until = now + TICKS_FROM_MS(MARQUEE_HOLD_START_MS);
    }

    if (list->marquee_px != prev_px) {
        int r = list->selected - list->top;
        if (r >= 0 && r < list->visible_rows) {
            ui_dirty_add(vx, vy + r * row_h, content_w, row_h);
        }
        return true;
    }
    return false;
}

static void draw_single_row(display_context_t disp, const ui_list_t *list, int r,
                            int vx, int vy, int content_w, int row_h,
                            ui_list_row_cb_t row_cb, void *user_data)
{
    int idx = list->top + r;
    int ry = vy + r * row_h;
    bool is_sel = (idx == list->selected);

    char left_buf[96];
    char right_buf[32];
    uint32_t fg = UI_COL_TEXT;
    left_buf[0] = '\0';
    right_buf[0] = '\0';

    row_cb(idx, left_buf, sizeof(left_buf), right_buf, sizeof(right_buf), &fg, user_data);

    if (is_sel) {
        ui_draw_box(disp, vx, ry, content_w, row_h, UI_COL_SEL_BG);
        fg = UI_COL_TEXT;
    }

    int text_y = ry + (row_h - UI_FONT_H) / 2;
    int prefix_w = UI_FONT_W + 2;
    int left_x = vx + 2 + prefix_w;
    int left_w = calc_left_width(content_w, right_buf);

    if (is_sel) {
        ui_draw_text(disp, vx + 2, text_y, ">", UI_COL_TEXT_ACCENT);
    }

    if (left_w > 0 && left_buf[0] != '\0') {
        int scroll_px = 0;
        const char *draw_str = left_buf;
        char trunc_buf[96];
        int str_w = (int)strlen(left_buf) * UI_FONT_W;

        if (is_sel) {
            scroll_px = (str_w > left_w) ? -list->marquee_px : 0;
        } else if (str_w > left_w) {
            int max_chars = left_w / UI_FONT_W;
            if (max_chars > 3 && max_chars < (int)sizeof(trunc_buf)) {
                memcpy(trunc_buf, left_buf, (size_t)(max_chars - 3));
                trunc_buf[max_chars - 3] = '.';
                trunc_buf[max_chars - 2] = '.';
                trunc_buf[max_chars - 1] = '.';
                trunc_buf[max_chars] = '\0';
                draw_str = trunc_buf;
            }
        }
        ui_draw_text_clipped(disp, left_x, text_y, left_w, UI_FONT_H + 2, scroll_px, draw_str, fg);
    }

    if (right_buf[0] != '\0') {
        ui_draw_text_right(disp, vx + content_w - 2, text_y, right_buf,
                           is_sel ? UI_COL_TEXT_ACCENT : UI_COL_TEXT_DIM);
    }
}

static void draw_scrollbar(display_context_t disp, const ui_list_t *list,
                           int vx, int vy, int vw, int row_h)
{
    int bar_x = vx + vw - 4;
    int bar_h = list->visible_rows * row_h;
    ui_draw_box(disp, bar_x, vy, 3, bar_h, UI_COL_BAR_BG);

    int thumb_h = (bar_h * list->visible_rows) / list->count;
    if (thumb_h < 8) {
        thumb_h = 8;
    }
    int max_top = list->count - list->visible_rows;
    int thumb_y = vy + ((bar_h - thumb_h) * list->top) / (max_top > 0 ? max_top : 1);
    ui_draw_box(disp, bar_x, thumb_y, 3, thumb_h, UI_COL_BAR_FILL);
}

void ui_list_draw_partial(const ui_frame_t *frame, const ui_window_t *win, ui_list_t *list,
                          int vx, int vy, int vw, int row_h,
                          ui_list_row_cb_t row_cb, void *user_data)
{
    if (!frame || !frame->disp || !list || !row_cb) {
        return;
    }

    if (list->count <= 0) {
        if (ui_render_rect_dirty(frame, vx, vy, vw, list->visible_rows * row_h)) {
            if (!frame->full_redraw && win) {
                ui_window_clear_rect(frame->disp, win, vx, vy, vw, list->visible_rows * row_h);
            }
            ui_draw_text_centered(frame->disp, vx, vw, vy + (list->visible_rows * row_h) / 2 - 4,
                                  "(empty)", UI_COL_TEXT_DIM);
        }
        return;
    }

    bool show_scrollbar = list->count > list->visible_rows;
    int content_w = vw - (show_scrollbar ? 6 : 0);

    int rows = list->count - list->top;
    if (rows > list->visible_rows) {
        rows = list->visible_rows;
    }

    for (int r = 0; r < rows; r++) {
        int ry = vy + r * row_h;
        if (!ui_render_rect_dirty(frame, vx, ry, content_w, row_h)) {
            continue;
        }
        if (!frame->full_redraw && win) {
            ui_window_clear_rect(frame->disp, win, vx, ry, content_w, row_h);
        }
        draw_single_row(frame->disp, list, r, vx, vy, content_w, row_h, row_cb, user_data);
    }

    /* Clear any trailing blank rows below count when list shrunk */
    if (rows < list->visible_rows && !frame->full_redraw && win) {
        int rem_y = vy + rows * row_h;
        int rem_h = (list->visible_rows - rows) * row_h;
        if (ui_render_rect_dirty(frame, vx, rem_y, vw, rem_h)) {
            ui_window_clear_rect(frame->disp, win, vx, rem_y, vw, rem_h);
        }
    }

    if (show_scrollbar) {
        int bar_h = list->visible_rows * row_h;
        if (ui_render_rect_dirty(frame, vx + vw - 4, vy, 4, bar_h)) {
            draw_scrollbar(frame->disp, list, vx, vy, vw, row_h);
        }
    }
}

void ui_list_draw(display_context_t disp, ui_list_t *list, int vx, int vy, int vw, int row_h,
                  ui_list_row_cb_t row_cb, void *user_data)
{
    ui_frame_t full_frame;
    full_frame.disp = disp;
    full_frame.full_redraw = true;
    full_frame.dirty_count = 0;
    ui_list_draw_partial(&full_frame, NULL, list, vx, vy, vw, row_h, row_cb, user_data);
}
