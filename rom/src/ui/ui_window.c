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
    return (rgba & 0xffffff00u) | (uint32_t)alpha;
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
        uint16_t boosted = (uint16_t)(*body_alpha) + 38u;
        *bar_alpha = boosted > 255u ? 255u : (uint8_t)boosted;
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

    if (win->footer) {
        int fy = win->y + win->h - 1 - WIN_FOOTER_H;
        ui_blend_bg_rect(disp, win->x + 1, fy, win->w - 2, WIN_FOOTER_H,
                         with_alpha(UI_COL_FOOTER_BG, bar_alpha));
        ui_draw_box(disp, win->x + 1, fy - 1, win->w - 2, 1, UI_COL_DIVIDER);
        ui_draw_text_centered(disp, win->x + 2, win->w - 4, fy + 3, win->footer, UI_COL_TEXT_DIM);
    }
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

    if (body_alpha > 0u) {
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
    if (win->footer) {
        bottom -= WIN_FOOTER_H + 1;
    }
    int h = bottom - ui_window_content_y(win);
    return h > 0 ? h : 0;
}
