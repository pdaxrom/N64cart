/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <libdragon.h>

#include "core/keyboard.h"
#include "core/mouse.h"

#define UI_MAX_DIRTY_RECTS  24

typedef struct {
    int x;
    int y;
    int w;
    int h;
} ui_rect_t;

typedef struct {
    joypad_buttons_t pressed;
    joypad_buttons_t held;
    bool nav_up;
    bool nav_down;
    bool nav_left;
    bool nav_right;
    bool nav_page_up;
    bool nav_page_down;
    uint32_t nav_hold_ms;
    int nav_repeat_count;
    kbd_event_t kbd;
    mouse_state_t mouse;
} ui_input_t;

typedef struct {
    display_context_t disp;
    display_context_t raw_disp;
    surface_t cached_surf;
    ui_input_t input;
    bool romfs_reloaded;
    bool full_redraw;
    int dirty_count;
    ui_rect_t dirty_rects[UI_MAX_DIRTY_RECTS];
} ui_frame_t;

bool ui_init(bool is_hires);
bool ui_is_hires(void);
int ui_scale(void);
int ui_width(void);
int ui_height(void);

bool ui_ensure_image_arena(void);
void ui_bg_reload(void);
bool ui_bg_load_temp(const char *image_path);
bool ui_bg_is_loaded(void);
void ui_draw_bg(display_context_t disp);
void ui_blend_bg_rect(display_context_t disp, int vx, int vy, int vw, int vh, uint32_t overlay_color);
void ui_draw_bg_around_and_blend(display_context_t disp, int vx, int vy, int vw, int vh, uint32_t overlay_color);

display_context_t ui_surface_begin_cached(display_context_t raw_disp, surface_t *cached_out);
void ui_surface_show_cached(display_context_t raw_disp, const surface_t *cached_surf);

/* Nonlinear acceleration step for sliders/opacity/brightness (1 -> 3 -> 5) */
int ui_accel_step(const ui_input_t *in);
bool ui_point_in_rect(int px, int py, int rx, int ry, int rw, int rh);

/* Dirty-rect partial rendering API (double-buffer coherent) */
void ui_dirty_all(void);
void ui_dirty_add(int vx, int vy, int vw, int vh);
bool ui_dirty_is_view_pending(void);
void ui_poll_events(ui_input_t *input_out, bool *romfs_reloaded_out);
void ui_screensaver_reset(void);
bool ui_render_begin(ui_frame_t *frame);
bool ui_render_rect_dirty(const ui_frame_t *frame, int vx, int vy, int vw, int vh);
void ui_render_end(ui_frame_t *frame);

/* Legacy per-frame helpers (for simple modals) */
bool ui_frame_begin(ui_frame_t *frame);
bool ui_frame_begin_ex(ui_frame_t *frame, bool draw_bg);
void ui_frame_end(ui_frame_t *frame);
void ui_stabilize_surface(display_context_t disp);

void ui_draw_box(display_context_t disp, int vx, int vy, int vw, int vh, uint32_t color);
void ui_draw_frame(display_context_t disp, int vx, int vy, int vw, int vh, uint32_t bg, uint32_t border);
void ui_draw_text(display_context_t disp, int vx, int vy, const char *text, uint32_t fg);
void ui_draw_text_centered(display_context_t disp, int vx, int vw, int vy, const char *text, uint32_t fg);
void ui_draw_text_right(display_context_t disp, int vx_right, int vy, const char *text, uint32_t fg);
void ui_draw_text_clipped(display_context_t disp, int vx, int vy, int vw, int vh, int scroll_px,
                          const char *text, uint32_t fg);
void ui_draw_progress(display_context_t disp, int vx, int vy, int vw, int vh, int percent);
void ui_draw_progress_color(display_context_t disp, int vx, int vy, int vw, int vh, int percent,
                            uint32_t fill_color);
