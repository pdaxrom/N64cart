/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool connected;
    bool visible;
    int x;               /* Virtual screen X [0..UI_VWIDTH-1] */
    int y;               /* Virtual screen Y [0..UI_VHEIGHT-1] */
    int dx;              /* Virtual delta X since last poll */
    int dy;              /* Virtual delta Y since last poll */
    bool moved;
    bool left_down;
    bool right_down;
    bool middle_down;
    bool left_pressed;
    bool right_pressed;
    bool middle_pressed;
    bool left_dblclick;
    int wheel;           /* +1 scroll up, -1 scroll down, 0 none */
} mouse_state_t;

void mouse_init(void);
void mouse_poll(void);
void mouse_get_state(mouse_state_t *out);
bool mouse_is_connected(void);
bool mouse_is_visible(void);
void mouse_hide(void);
void mouse_get_pos(int *x, int *y);
bool mouse_any_activity(void);
void mouse_clear_edges(void);
