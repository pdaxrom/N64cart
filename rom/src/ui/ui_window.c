/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <stddef.h>
#include <string.h>

#include "core/config.h"
#include "ui/ui_core.h"
#include "ui/ui_theme.h"
#include "ui/ui_window.h"

#define WIN_TITLE_H   16
#define WIN_FOOTER_H  14
#define WIN_PAD_X     6
#define WIN_PAD_Y     3

static uint32_t with_alpha(uint32_t rgba, uint8_t alpha)
{
    return (rgba & 0xffffff00) | (uint32_t)alpha;
}

static void get_window_alphas(uint8_t *body_alpha, uint8_t *bar_alpha)
{
    uint8_t opacity = config_get()->ui_opacity;
    *body_alpha = config_opacity_to_alpha(opacity);
    if (opacity == 0) {
        *bar_alpha = 64;
    } else if (opacity >= 90) {
        *bar_alpha = 255;
    } else {
        uint16_t boosted = (uint16_t)(*body_alpha) + 38;
        *bar_alpha = boosted > 255 ? 255 : (uint8_t)boosted;
    }
}

static bool window_has_footer(const ui_window_t *win)
{
    return (win->footer != NULL) ||
           (win->footer_btns != NULL && win->footer_btn_count > 0);
}

static int compute_footer_layout(const ui_window_t *win, int text_x[], int hit_x0[], int hit_x1[],
                                 int *out_fy)
{
    int count = win->footer_btn_count;
    if (!win->footer_btns || count <= 0) {
        return 0;
    }
    if (count > UI_WINDOW_MAX_FOOTER_BTNS) {
        count = UI_WINDOW_MAX_FOOTER_BTNS;
    }

    int widths[UI_WINDOW_MAX_FOOTER_BTNS];
    int total_text_w = 0;
    for (int i = 0; i < count; i++) {
        const char *lbl = win->footer_btns[i].label;
        widths[i] = (lbl && lbl[0]) ? ((int)strlen(lbl) * UI_FONT_W) : 0;
        total_text_w += widths[i];
    }

    int avail = win->w - 6;
    int gap = 8;
    if (count > 1) {
        if (total_text_w + (count - 1) * gap > avail) {
            gap = 5;
        }
        if (total_text_w + (count - 1) * gap > avail) {
            gap = 2;
        }
    }

    int total_w = total_text_w + (count > 1 ? (count - 1) * gap : 0);
    int cur_x = win->x + 3 + (avail - total_w) / 2;
    if (cur_x < win->x + 2) {
        cur_x = win->x + 2;
    }

    int half_gap = gap / 2;
    for (int i = 0; i < count; i++) {
        text_x[i] = cur_x;
        hit_x0[i] = cur_x - (i == 0 ? 4 : half_gap);
        hit_x1[i] = cur_x + widths[i] + (i == count - 1 ? 4 : (gap - half_gap));
        if (hit_x0[i] < win->x + 1) {
            hit_x0[i] = win->x + 1;
        }
        if (hit_x1[i] > win->x + win->w - 1) {
            hit_x1[i] = win->x + win->w - 1;
        }
        cur_x += widths[i] + gap;
    }

    if (out_fy) {
        *out_fy = win->y + win->h - 1 - WIN_FOOTER_H;
    }
    return count;
}

static void draw_footer_btn_label(display_context_t disp, int vx, int vy,
                                  const ui_footer_btn_t *btn)
{
    if (!btn || !btn->label || btn->label[0] == '\0') {
        return;
    }
    bool clickable = (btn->id != 0 || btn->on_click != NULL);
    if (!clickable) {
        ui_draw_text(disp, vx, vy, btn->label, UI_COL_TEXT_DIM);
        return;
    }

    /* Highlight key prefix ("A:", "[A]", etc.) so clickable actions stand out subtly */
    const char *sep = strchr(btn->label, ':');
    if (!sep) {
        sep = strchr(btn->label, ']');
    }
    if (sep && sep > btn->label) {
        size_t prefix_len = (size_t)(sep - btn->label) + 1;
        if (prefix_len < 16) {
            char prefix[16];
            memcpy(prefix, btn->label, prefix_len);
            prefix[prefix_len] = '\0';
            ui_draw_text(disp, vx, vy, prefix, UI_COL_TEXT);
            if (sep[1] != '\0') {
                ui_draw_text(disp, vx + (int)prefix_len * UI_FONT_W, vy,
                             sep + 1, UI_COL_TEXT_DIM);
            }
            return;
        }
    }

    ui_draw_text(disp, vx, vy, btn->label, UI_COL_TEXT);
}

static void draw_window_footer(display_context_t disp, const ui_window_t *win, uint8_t bar_alpha)
{
    if (!window_has_footer(win)) {
        return;
    }

    int fy = win->y + win->h - 1 - WIN_FOOTER_H;
    ui_blend_bg_rect(disp, win->x + 1, fy, win->w - 2, WIN_FOOTER_H,
                     with_alpha(UI_COL_FOOTER_BG, bar_alpha));
    ui_draw_box(disp, win->x + 1, fy - 1, win->w - 2, 1, UI_COL_DIVIDER);

    if (win->footer_btns && win->footer_btn_count > 0) {
        int text_x[UI_WINDOW_MAX_FOOTER_BTNS];
        int hit_x0[UI_WINDOW_MAX_FOOTER_BTNS];
        int hit_x1[UI_WINDOW_MAX_FOOTER_BTNS];
        int count = compute_footer_layout(win, text_x, hit_x0, hit_x1, NULL);
        for (int i = 0; i < count; i++) {
            draw_footer_btn_label(disp, text_x[i], fy + 3, &win->footer_btns[i]);
        }
    } else if (win->footer) {
        ui_draw_text_centered(disp, win->x + 2, win->w - 4, fy + 3, win->footer, UI_COL_TEXT_DIM);
    }
}

static void draw_window_chrome(display_context_t disp, const ui_window_t *win, uint8_t bar_alpha)
{
    ui_draw_box(disp, win->x, win->y, win->w, 1, UI_COL_WIN_BORDER);
    ui_draw_box(disp, win->x, win->y + win->h - 1, win->w, 1, UI_COL_WIN_BORDER);
    ui_draw_box(disp, win->x, win->y + 1, 1, win->h - 2, UI_COL_WIN_BORDER);
    ui_draw_box(disp, win->x + win->w - 1, win->y + 1, 1, win->h - 2, UI_COL_WIN_BORDER);

    if (win->title || win->title_right) {
        ui_blend_bg_rect(disp, win->x + 1, win->y + 1, win->w - 2, WIN_TITLE_H,
                         with_alpha(UI_COL_TITLE_BG, bar_alpha));
        ui_draw_box(disp, win->x + 1, win->y + 1 + WIN_TITLE_H, win->w - 2, 1, UI_COL_DIVIDER);
        if (win->title) {
            int title_w = win->w - WIN_PAD_X * 2;
            if (win->title_right && win->title_right[0]) {
                title_w -= (int)strlen(win->title_right) * UI_FONT_W + 8;
            }
            if (title_w > 0) {
                ui_draw_text_clipped(disp, win->x + WIN_PAD_X, win->y + 5,
                                     title_w, UI_FONT_H + 2, 0, win->title, UI_COL_TEXT);
            }
        }
        if (win->title_right) {
            ui_draw_text_right(disp, win->x + win->w - WIN_PAD_X, win->y + 5,
                               win->title_right, UI_COL_TEXT_ACCENT);
        }
    }

    draw_window_footer(disp, win, bar_alpha);
}

void ui_window_draw(display_context_t disp, const ui_window_t *win)
{
    if (!disp || !win) {
        return;
    }

    uint8_t body_alpha;
    uint8_t bar_alpha;
    get_window_alphas(&body_alpha, &bar_alpha);

    ui_draw_frame(disp, win->x, win->y, win->w, win->h,
                  with_alpha(UI_COL_WIN_BG, body_alpha), UI_COL_WIN_BORDER);
    draw_window_chrome(disp, win, bar_alpha);
}

void ui_window_draw_root(display_context_t disp, const ui_window_t *win)
{
    if (!disp || !win) {
        return;
    }

    uint8_t body_alpha;
    uint8_t bar_alpha;
    get_window_alphas(&body_alpha, &bar_alpha);

    ui_draw_bg_around_and_blend(disp, win->x, win->y, win->w, win->h,
                                with_alpha(UI_COL_WIN_BG, body_alpha));

    if (body_alpha > 0) {
        ui_draw_box(disp, win->x + win->w, win->y + 2, 2, win->h, UI_COL_WIN_SHADOW);
        ui_draw_box(disp, win->x + 2, win->y + win->h, win->w - 2, 2, UI_COL_WIN_SHADOW);
    }

    draw_window_chrome(disp, win, bar_alpha);
}

void ui_window_clear_rect(display_context_t disp, const ui_window_t *win,
                          int vx, int vy, int vw, int vh)
{
    (void)win;
    if (!disp || vw <= 0 || vh <= 0) {
        return;
    }
    uint8_t body_alpha;
    uint8_t bar_alpha;
    get_window_alphas(&body_alpha, &bar_alpha);
    ui_blend_bg_rect(disp, vx, vy, vw, vh, with_alpha(UI_COL_WIN_BG, body_alpha));
}

void ui_window_redraw_title_right(display_context_t disp, const ui_window_t *win, int right_w)
{
    if (!disp || !win || right_w <= 0) {
        return;
    }
    uint8_t body_alpha;
    uint8_t bar_alpha;
    get_window_alphas(&body_alpha, &bar_alpha);

    int rx = win->x + win->w - 1 - right_w;
    if (rx < win->x + 1) {
        rx = win->x + 1;
        right_w = win->w - 2;
    }
    ui_blend_bg_rect(disp, rx, win->y + 1, right_w, WIN_TITLE_H,
                     with_alpha(UI_COL_TITLE_BG, bar_alpha));
    if (win->title_right) {
        ui_draw_text_right(disp, win->x + win->w - WIN_PAD_X, win->y + 5,
                           win->title_right, UI_COL_TEXT_ACCENT);
    }
}

void ui_window_redraw_footer(display_context_t disp, const ui_window_t *win)
{
    if (!disp || !win || !window_has_footer(win)) {
        return;
    }
    uint8_t body_alpha;
    uint8_t bar_alpha;
    get_window_alphas(&body_alpha, &bar_alpha);
    draw_window_footer(disp, win, bar_alpha);
}

int ui_window_handle_footer_click(const ui_window_t *win, ui_input_t *in)
{
    if (!win || !in || !in->mouse.left_pressed ||
            !win->footer_btns || win->footer_btn_count <= 0) {
        return 0;
    }

    int text_x[UI_WINDOW_MAX_FOOTER_BTNS];
    int hit_x0[UI_WINDOW_MAX_FOOTER_BTNS];
    int hit_x1[UI_WINDOW_MAX_FOOTER_BTNS];
    int fy = 0;
    int count = compute_footer_layout(win, text_x, hit_x0, hit_x1, &fy);
    if (count <= 0) {
        return 0;
    }

    int mx = in->mouse.x;
    int my = in->mouse.y;
    if (my < fy - 1 || my >= fy + WIN_FOOTER_H + 1) {
        return 0;
    }

    for (int i = 0; i < count; i++) {
        const ui_footer_btn_t *btn = &win->footer_btns[i];
        if (btn->id == 0 && btn->on_click == NULL) {
            continue;
        }
        if (mx >= hit_x0[i] && mx < hit_x1[i]) {
            in->mouse.left_pressed = false;
            in->mouse.left_dblclick = false;
            if (btn->on_click) {
                btn->on_click(btn->id, btn->user_data);
            }
            return btn->id;
        }
    }

    return 0;
}

int ui_window_content_x(const ui_window_t *win)
{
    return win->x + WIN_PAD_X;
}

int ui_window_content_y(const ui_window_t *win)
{
    int top = win->y + 1 + WIN_PAD_Y;
    if (win->title || win->title_right) {
        top += WIN_TITLE_H + 1;
    }
    return top;
}

int ui_window_content_w(const ui_window_t *win)
{
    return win->w - WIN_PAD_X * 2;
}

int ui_window_content_h(const ui_window_t *win)
{
    int bottom = win->y + win->h - 1 - WIN_PAD_Y;
    if (window_has_footer(win)) {
        bottom -= WIN_FOOTER_H + 1;
    }
    int h = bottom - ui_window_content_y(win);
    return h > 0 ? h : 0;
}
