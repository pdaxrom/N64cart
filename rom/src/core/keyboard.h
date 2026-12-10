/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    KBD_KEY_NONE = 0,
    KBD_KEY_CHAR,      /* Printable ASCII character in kbd_event_t.ch */
    KBD_KEY_ENTER,
    KBD_KEY_ESC,
    KBD_KEY_BACKSPACE,
    KBD_KEY_TAB,
    KBD_KEY_UP,
    KBD_KEY_DOWN,
    KBD_KEY_LEFT,
    KBD_KEY_RIGHT,
    KBD_KEY_HOME,
    KBD_KEY_END,
    KBD_KEY_PGUP,
    KBD_KEY_PGDN,
    KBD_KEY_F1,
    KBD_KEY_F2,
    KBD_KEY_F3,
    KBD_KEY_F4,
    KBD_KEY_F5,
    KBD_KEY_F6,
    KBD_KEY_F7,
    KBD_KEY_F8,
    KBD_KEY_F9,
    KBD_KEY_F10,
    KBD_KEY_F11,
    KBD_KEY_F12,
} kbd_key_t;

typedef struct {
    kbd_key_t key;
    char ch;
    bool shift;
    bool ctrl;
    bool alt;
    bool repeat;
} kbd_event_t;

void keyboard_init(void);
void keyboard_poll(void);
bool keyboard_is_connected(void);
bool keyboard_any_pressed(void);
bool keyboard_poll_event(kbd_event_t *ev);
void keyboard_clear_events(void);
