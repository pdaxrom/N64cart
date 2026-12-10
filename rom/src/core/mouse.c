/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <libdragon.h>
#include <string.h>

#include "syslog.h"
#include "core/config.h"
#include "core/mouse.h"
#include "ui/ui_theme.h"

#define MOUSE_IDLE_HIDE_MS      8000
#define MOUSE_DBLCLICK_MS       400
#define MOUSE_DBLCLICK_DIST     6
#define MOUSE_VBLANK_SETTLE_MS  2
#define MOUSE_SUBPX_SHIFT       4   /* 1/16 virtual pixel fixed-point accumulator */

/* Fixed-point scale factors (in 1/16ths) for mouse_speed 1..10; level 5 = 8/16 (0.5x) */
static const int mouse_speed_mul[10] = {
    2, 3, 5, 6, 8, 10, 12, 16, 20, 24
};

/* Wheel step cooldown/repeat interval (ms) for mouse_wheel_sens 1..10; level 5 = 80 ms */
static const uint16_t mouse_wheel_interval_ms[10] = {
    260, 200, 150, 110, 80, 60, 45, 32, 22, 15
};

static volatile uint32_t mouse_vblank_seq = 0;
static volatile uint32_t mouse_vblank_tick = 0;
static bool mouse_vblank_installed = false;

static uint32_t mouse_last_seq = 0;
static uint8_t mouse_connected_mask = 0;
static bool mouse_visible = false;
static bool mouse_active_now = false;
static uint32_t mouse_last_active_tick = 0;

static int mouse_fx = (UI_VWIDTH / 2) << MOUSE_SUBPX_SHIFT;
static int mouse_fy = (UI_VHEIGHT / 2) << MOUSE_SUBPX_SHIFT;
static int mouse_prev_x = UI_VWIDTH / 2;
static int mouse_prev_y = UI_VHEIGHT / 2;

static bool mouse_prev_left = false;
static bool mouse_prev_right = false;
static bool mouse_prev_middle = false;
static int8_t mouse_last_wheel_dir = 0;
static uint32_t mouse_wheel_next_tick = 0;

static uint32_t mouse_last_click_tick = 0;
static bool mouse_last_click_valid = false;
static int mouse_last_click_x = 0;
static int mouse_last_click_y = 0;

static mouse_state_t mouse_cur;

static void mouse_vblank_cb(void *arg)
{
    (void)arg;
    mouse_vblank_seq++;
    mouse_vblank_tick = TICKS_READ();
}

void mouse_init(void)
{
    memset(&mouse_cur, 0, sizeof(mouse_cur));
    mouse_fx = (UI_VWIDTH / 2) << MOUSE_SUBPX_SHIFT;
    mouse_fy = (UI_VHEIGHT / 2) << MOUSE_SUBPX_SHIFT;
    mouse_prev_x = UI_VWIDTH / 2;
    mouse_prev_y = UI_VHEIGHT / 2;
    mouse_cur.x = mouse_prev_x;
    mouse_cur.y = mouse_prev_y;

    mouse_connected_mask = 0;
    mouse_visible = false;
    mouse_active_now = false;
    mouse_last_seq = mouse_vblank_seq;
    mouse_prev_left = false;
    mouse_prev_right = false;
    mouse_prev_middle = false;
    mouse_last_wheel_dir = 0;
    mouse_last_click_valid = false;

    if (!mouse_vblank_installed) {
        vi_install_vblank_handler(mouse_vblank_cb, NULL);
        mouse_vblank_installed = true;
    }
}

void mouse_hide(void)
{
    mouse_visible = false;
    mouse_cur.visible = false;
}

bool mouse_is_connected(void)
{
    return mouse_connected_mask != 0;
}

bool mouse_is_visible(void)
{
    return mouse_connected_mask != 0 && mouse_visible;
}

void mouse_get_pos(int *x, int *y)
{
    if (x) {
        *x = mouse_cur.x;
    }
    if (y) {
        *y = mouse_cur.y;
    }
}

bool mouse_any_activity(void)
{
    return mouse_active_now;
}

void mouse_clear_edges(void)
{
    mouse_cur.dx = 0;
    mouse_cur.dy = 0;
    mouse_cur.moved = false;
    mouse_cur.left_pressed = false;
    mouse_cur.right_pressed = false;
    mouse_cur.middle_pressed = false;
    mouse_cur.left_dblclick = false;
    mouse_cur.wheel = 0;
}

void mouse_get_state(mouse_state_t *out)
{
    if (out) {
        *out = mouse_cur;
    }
}

void mouse_poll(void)
{
    uint32_t now = TICKS_READ();

    /* Clear single-poll edge flags */
    mouse_clear_edges();
    mouse_active_now = false;

    uint8_t new_mask = 0;
    for (int p = 0; p < JOYPAD_PORT_COUNT; p++) {
        if (joypad_is_connected((joypad_port_t)p) &&
                joypad_get_style((joypad_port_t)p) == JOYPAD_STYLE_MOUSE) {
            new_mask |= (uint8_t)(1 << p);
        }
    }

    if (new_mask != mouse_connected_mask) {
        for (int p = 0; p < JOYPAD_PORT_COUNT; p++) {
            uint8_t bit = (uint8_t)(1 << p);
            bool was = (mouse_connected_mask & bit) != 0;
            bool cur = (new_mask & bit) != 0;
            if (!was && cur) {
                syslog(LOG_INFO, "mouse: N64 mouse connected on port %d", p + 1);
                mouse_visible = true;
                mouse_last_active_tick = now;
            } else if (was && !cur) {
                syslog(LOG_INFO, "mouse: N64 mouse disconnected on port %d", p + 1);
            }
        }
        mouse_connected_mask = new_mask;
        if (mouse_connected_mask == 0) {
            mouse_visible = false;
            mouse_prev_left = false;
            mouse_prev_right = false;
            mouse_prev_middle = false;
            mouse_last_wheel_dir = 0;
            mouse_last_click_valid = false;
        }
    }

    mouse_cur.connected = (mouse_connected_mask != 0);
    if (!mouse_cur.connected) {
        mouse_cur.visible = false;
        mouse_cur.left_down = false;
        mouse_cur.right_down = false;
        mouse_cur.middle_down = false;
        return;
    }

    /*
     * libdragon's joypad_read_async runs once per VBlank (~0.5 ms SI DMA).
     * Sample relative mouse deltas strictly once per VBlank after SI completes
     * so 160 Hz UI polling never double-counts a VBlank movement delta.
     */
    uint32_t seq = mouse_vblank_seq;
    bool new_vblank = (seq != mouse_last_seq) &&
                      (TICKS_DISTANCE(mouse_vblank_tick, now) >= TICKS_FROM_MS(MOUSE_VBLANK_SETTLE_MS));

    int raw_dx = 0;
    int raw_dy = 0;
    bool left = false;
    bool right = false;
    bool middle = false;
    bool wup = false;
    bool wdown = false;

    for (int p = 0; p < JOYPAD_PORT_COUNT; p++) {
        if ((mouse_connected_mask & (1 << p)) == 0) {
            continue;
        }
        joypad_inputs_t ji = joypad_get_inputs((joypad_port_t)p);
        if (new_vblank) {
            raw_dx += (int)ji.stick_x;
            raw_dy += (int)ji.stick_y;
        }
        if (ji.btn.a) {
            left = true;
        }
        if (ji.btn.b) {
            right = true;
        }
        if (ji.btn.start) {
            middle = true;
        }
        if (ji.btn.c_up) {
            wup = true;
        }
        if (ji.btn.c_down) {
            wdown = true;
        }
    }

    if (new_vblank) {
        mouse_last_seq = seq;
    }

    if (raw_dx != 0 || raw_dy != 0) {
        int spd = (int)config_get()->mouse_speed;
        if (spd < CONFIG_MOUSE_SPEED_MIN || spd > CONFIG_MOUSE_SPEED_MAX) {
            spd = CONFIG_MOUSE_SPEED_DEFAULT;
        }
        int mul = mouse_speed_mul[spd - 1];

        /* N64 mouse stick_y is +up, virtual screen Y is +down */
        mouse_fx += raw_dx * mul;
        mouse_fy -= raw_dy * mul;

        int max_fx = ((UI_VWIDTH - 1) << MOUSE_SUBPX_SHIFT);
        int max_fy = ((UI_VHEIGHT - 1) << MOUSE_SUBPX_SHIFT);
        if (mouse_fx < 0) {
            mouse_fx = 0;
        } else if (mouse_fx > max_fx) {
            mouse_fx = max_fx;
        }
        if (mouse_fy < 0) {
            mouse_fy = 0;
        } else if (mouse_fy > max_fy) {
            mouse_fy = max_fy;
        }
    }

    int nx = mouse_fx >> MOUSE_SUBPX_SHIFT;
    int ny = mouse_fy >> MOUSE_SUBPX_SHIFT;
    mouse_cur.x = nx;
    mouse_cur.y = ny;
    mouse_cur.dx = nx - mouse_prev_x;
    mouse_cur.dy = ny - mouse_prev_y;
    mouse_cur.moved = (mouse_cur.dx != 0 || mouse_cur.dy != 0);
    mouse_prev_x = nx;
    mouse_prev_y = ny;

    mouse_cur.left_down = left;
    mouse_cur.right_down = right;
    mouse_cur.middle_down = middle;
    mouse_cur.left_pressed = left && !mouse_prev_left;
    mouse_cur.right_pressed = right && !mouse_prev_right;
    mouse_cur.middle_pressed = middle && !mouse_prev_middle;
    mouse_prev_left = left;
    mouse_prev_right = right;
    mouse_prev_middle = middle;

    if (mouse_cur.left_pressed) {
        if (mouse_last_click_valid &&
                TICKS_DISTANCE(mouse_last_click_tick, now) <= TICKS_FROM_MS(MOUSE_DBLCLICK_MS)) {
            int cdx = nx - mouse_last_click_x;
            int cdy = ny - mouse_last_click_y;
            if (cdx < 0) {
                cdx = -cdx;
            }
            if (cdy < 0) {
                cdy = -cdy;
            }
            if (cdx <= MOUSE_DBLCLICK_DIST && cdy <= MOUSE_DBLCLICK_DIST) {
                mouse_cur.left_dblclick = true;
                mouse_last_click_valid = false;
            }
        }
        if (!mouse_cur.left_dblclick) {
            mouse_last_click_tick = now;
            mouse_last_click_x = nx;
            mouse_last_click_y = ny;
            mouse_last_click_valid = true;
        }
    }

    /* Scroll wheel (usb2n64 maps wheel up/down to C-Up/C-Down) */
    int8_t wheel_dir = 0;
    if (wup && !wdown) {
        wheel_dir = 1;
    } else if (wdown && !wup) {
        wheel_dir = -1;
    }
    if (wheel_dir != 0) {
        int wsens = (int)config_get()->mouse_wheel_sens;
        if (wsens < CONFIG_MOUSE_WHEEL_MIN || wsens > CONFIG_MOUSE_WHEEL_MAX) {
            wsens = CONFIG_MOUSE_WHEEL_DEFAULT;
        }
        uint32_t interval_ticks = TICKS_FROM_MS(mouse_wheel_interval_ms[wsens - 1]);
        if (wheel_dir != mouse_last_wheel_dir || !TICKS_BEFORE(now, mouse_wheel_next_tick)) {
            mouse_cur.wheel = wheel_dir;
            mouse_last_wheel_dir = wheel_dir;
            mouse_wheel_next_tick = now + interval_ticks;
        }
    } else if (mouse_last_wheel_dir != 0 && !TICKS_BEFORE(now, mouse_wheel_next_tick)) {
        mouse_last_wheel_dir = 0;
    }

    if (raw_dx != 0 || raw_dy != 0 || left || right || middle || wup || wdown) {
        mouse_active_now = true;
        mouse_visible = true;
        mouse_last_active_tick = now;
    } else if (mouse_visible &&
               TICKS_DISTANCE(mouse_last_active_tick, now) >= TICKS_FROM_MS(MOUSE_IDLE_HIDE_MS)) {
        mouse_visible = false;
    }

    mouse_cur.visible = mouse_visible;
}
