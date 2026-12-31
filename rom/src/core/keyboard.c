/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <libdragon.h>
#include <string.h>

#include "syslog.h"
#include "core/keyboard.h"

#define KBD_CMD_RANDNET_READ    0x13
#define KBD_FLAG_HOME           0x01
#define KBD_FLAG_ERROR          0x10

#define KBD_LED_NUM             0x01
#define KBD_LED_CAPS            0x02
#define KBD_LED_POWER           0x04

#define KBD_SC_LSHIFT           0x0E01
#define KBD_SC_RSHIFT           0x0E06
#define KBD_SC_LCTRL            0x1107
#define KBD_SC_LALT             0x1008
#define KBD_SC_LGUI             0x0F07
#define KBD_SC_CAPS             0x0F05
#define KBD_SC_NUMLOCK          0x0A05

#define KBD_POLL_INTERVAL_MS    16
#define KBD_REPEAT_INITIAL_MS   450
#define KBD_REPEAT_RATE_MS      55
#define KBD_QUEUE_SIZE          16

typedef struct {
    uint16_t sc;
    kbd_key_t key;
    char normal;
    char shifted;
} kbd_map_entry_t;

/*
 * Standard N64 Randnet Keyboard (RND-001) scancode map
 * (compatible with original Randnet keyboard and usb2n64-adapter).
 */
static const kbd_map_entry_t kbd_scancode_map[] = {
    /* Letters */
    { 0x0D07, KBD_KEY_CHAR, 'a', 'A' },
    { 0x0708, KBD_KEY_CHAR, 'b', 'B' },
    { 0x0508, KBD_KEY_CHAR, 'c', 'C' },
    { 0x0507, KBD_KEY_CHAR, 'd', 'D' },
    { 0x0601, KBD_KEY_CHAR, 'e', 'E' },
    { 0x0607, KBD_KEY_CHAR, 'f', 'F' },
    { 0x0707, KBD_KEY_CHAR, 'g', 'G' },
    { 0x0807, KBD_KEY_CHAR, 'h', 'H' },
    { 0x0804, KBD_KEY_CHAR, 'i', 'I' },
    { 0x0907, KBD_KEY_CHAR, 'j', 'J' },
    { 0x0903, KBD_KEY_CHAR, 'k', 'K' },
    { 0x0803, KBD_KEY_CHAR, 'l', 'L' },
    { 0x0908, KBD_KEY_CHAR, 'm', 'M' },
    { 0x0808, KBD_KEY_CHAR, 'n', 'N' },
    { 0x0704, KBD_KEY_CHAR, 'o', 'O' },
    { 0x0604, KBD_KEY_CHAR, 'p', 'P' },
    { 0x0C01, KBD_KEY_CHAR, 'q', 'Q' },
    { 0x0701, KBD_KEY_CHAR, 'r', 'R' },
    { 0x0C07, KBD_KEY_CHAR, 's', 'S' },
    { 0x0801, KBD_KEY_CHAR, 't', 'T' },
    { 0x0904, KBD_KEY_CHAR, 'u', 'U' },
    { 0x0608, KBD_KEY_CHAR, 'v', 'V' },
    { 0x0501, KBD_KEY_CHAR, 'w', 'W' },
    { 0x0C08, KBD_KEY_CHAR, 'x', 'X' },
    { 0x0901, KBD_KEY_CHAR, 'y', 'Y' },
    { 0x0D08, KBD_KEY_CHAR, 'z', 'Z' },

    /* Digits */
    { 0x0C05, KBD_KEY_CHAR, '1', '!' },
    { 0x0505, KBD_KEY_CHAR, '2', '@' },
    { 0x0605, KBD_KEY_CHAR, '3', '#' },
    { 0x0705, KBD_KEY_CHAR, '4', '$' },
    { 0x0805, KBD_KEY_CHAR, '5', '%' },
    { 0x0905, KBD_KEY_CHAR, '6', '^' },
    { 0x0906, KBD_KEY_CHAR, '7', '&' },
    { 0x0806, KBD_KEY_CHAR, '8', '*' },
    { 0x0706, KBD_KEY_CHAR, '9', '(' },
    { 0x0606, KBD_KEY_CHAR, '0', ')' },

    /* Punctuation & symbols */
    { 0x0602, KBD_KEY_CHAR, ' ', ' ' },
    { 0x1004, KBD_KEY_CHAR, '-', '_' },
    { 0x0703, KBD_KEY_CHAR, '=', '+' },
    { 0x0C04, KBD_KEY_CHAR, '[', '{' },
    { 0x0406, KBD_KEY_CHAR, ']', '}' },
    { 0x0503, KBD_KEY_CHAR, '\\', '|' },
    { 0x1105, KBD_KEY_CHAR, ';', ':' },
    { 0x0504, KBD_KEY_CHAR, '\'', '"' },
    { 0x0902, KBD_KEY_CHAR, ',', '<' },
    { 0x0802, KBD_KEY_CHAR, '.', '>' },
    { 0x0702, KBD_KEY_CHAR, '/', '?' },
    { 0x0D05, KBD_KEY_CHAR, '`', '~' },

    /* Keypad operators / digits */
    { 0x0603, KBD_KEY_CHAR, '*', '*' },
    { 0x0506, KBD_KEY_CHAR, '-', '-' },
    { 0x0C06, KBD_KEY_CHAR, '+', '+' },
    { 0x1002, KBD_KEY_CHAR, '1', '1' },
    { 0x0E02, KBD_KEY_CHAR, '2', '2' },
    { 0x1006, KBD_KEY_CHAR, '3', '3' },

    /* Control & navigation */
    { 0x0D04, KBD_KEY_ENTER,     0, 0 },
    { 0x0A08, KBD_KEY_ESC,       0, 0 },
    { 0x0D06, KBD_KEY_BACKSPACE, 0, 0 },
    { 0x0D01, KBD_KEY_TAB,       0, 0 },
    { 0x0204, KBD_KEY_UP,        0, 0 },
    { 0x0305, KBD_KEY_DOWN,      0, 0 },
    { 0x0205, KBD_KEY_LEFT,      0, 0 },
    { 0x0405, KBD_KEY_RIGHT,     0, 0 },
    { 0x0206, KBD_KEY_END,       0, 0 },

    /* Function keys */
    { 0x0B01, KBD_KEY_F1,  0, 0 },
    { 0x0A01, KBD_KEY_F2,  0, 0 },
    { 0x0B08, KBD_KEY_F3,  0, 0 },
    { 0x0A07, KBD_KEY_F4,  0, 0 },
    { 0x0B07, KBD_KEY_F5,  0, 0 },
    { 0x0A02, KBD_KEY_F6,  0, 0 },
    { 0x0B02, KBD_KEY_F7,  0, 0 },
    { 0x0A03, KBD_KEY_F8,  0, 0 },
    { 0x0B03, KBD_KEY_F9,  0, 0 },
    { 0x0A04, KBD_KEY_F10, 0, 0 },
    { 0x0203, KBD_KEY_F11, 0, 0 },
    { 0x0B06, KBD_KEY_F12, 0, 0 },
};

static uint8_t kbd_connected_mask = 0;
static bool kbd_any_down = false;
static bool kbd_caps_lock = false;
static bool kbd_num_lock = false;

static uint16_t kbd_prev_keys[JOYPAD_PORT_COUNT][3];
static bool kbd_prev_home[JOYPAD_PORT_COUNT];

static uint32_t kbd_last_poll_tick = 0;
static bool kbd_poll_tick_valid = false;

static uint16_t kbd_repeat_sc = 0;
static int kbd_repeat_port = -1;
static kbd_event_t kbd_repeat_ev;
static uint32_t kbd_repeat_next_tick = 0;

static kbd_event_t kbd_queue[KBD_QUEUE_SIZE];
static int kbd_q_head = 0;
static int kbd_q_tail = 0;

static bool is_modifier_scancode(uint16_t sc)
{
    return sc == KBD_SC_LSHIFT || sc == KBD_SC_RSHIFT ||
           sc == KBD_SC_LCTRL || sc == KBD_SC_LALT ||
           sc == KBD_SC_LGUI || sc == KBD_SC_CAPS ||
           sc == KBD_SC_NUMLOCK;
}

static bool is_repeatable_key(kbd_key_t key)
{
    return key == KBD_KEY_CHAR || key == KBD_KEY_BACKSPACE ||
           key == KBD_KEY_UP || key == KBD_KEY_DOWN ||
           key == KBD_KEY_LEFT || key == KBD_KEY_RIGHT ||
           key == KBD_KEY_PGUP || key == KBD_KEY_PGDN;
}

static bool array_has_sc(const uint16_t arr[3], uint16_t sc)
{
    return arr[0] == sc || arr[1] == sc || arr[2] == sc;
}

static void queue_push(const kbd_event_t *ev)
{
    int next = (kbd_q_tail + 1) % KBD_QUEUE_SIZE;
    if (next == kbd_q_head) {
        /* Drop oldest event on overflow */
        kbd_q_head = (kbd_q_head + 1) % KBD_QUEUE_SIZE;
    }
    kbd_queue[kbd_q_tail] = *ev;
    kbd_q_tail = next;
}

static bool translate_scancode(uint16_t sc, bool shift, bool ctrl, bool alt, kbd_event_t *out)
{
    for (size_t i = 0; i < sizeof(kbd_scancode_map) / sizeof(kbd_scancode_map[0]); i++) {
        const kbd_map_entry_t *m = &kbd_scancode_map[i];
        if (m->sc != sc) {
            continue;
        }
        memset(out, 0, sizeof(*out));
        out->key = m->key;
        out->shift = shift;
        out->ctrl = ctrl;
        out->alt = alt;
        out->repeat = false;

        if (m->key == KBD_KEY_UP && ctrl) {
            out->key = KBD_KEY_PGUP;
        } else if (m->key == KBD_KEY_DOWN && ctrl) {
            out->key = KBD_KEY_PGDN;
        } else if (m->key == KBD_KEY_CHAR) {
            bool is_alpha = (m->normal >= 'a' && m->normal <= 'z');
            bool use_shift = is_alpha ? (shift ^ kbd_caps_lock) : shift;
            out->ch = use_shift ? m->shifted : m->normal;
        }
        return true;
    }
    return false;
}

void keyboard_init(void)
{
    kbd_connected_mask = 0;
    kbd_any_down = false;
    kbd_caps_lock = false;
    kbd_num_lock = false;
    memset(kbd_prev_keys, 0, sizeof(kbd_prev_keys));
    memset(kbd_prev_home, 0, sizeof(kbd_prev_home));
    kbd_poll_tick_valid = false;
    kbd_repeat_sc = 0;
    kbd_repeat_port = -1;
    keyboard_clear_events();
}

void keyboard_clear_events(void)
{
    kbd_q_head = 0;
    kbd_q_tail = 0;
}

bool keyboard_is_connected(void)
{
    return kbd_connected_mask != 0;
}

bool keyboard_any_pressed(void)
{
    return kbd_any_down;
}

bool keyboard_poll_event(kbd_event_t *ev)
{
    if (!ev || kbd_q_head == kbd_q_tail) {
        return false;
    }
    *ev = kbd_queue[kbd_q_head];
    kbd_q_head = (kbd_q_head + 1) % KBD_QUEUE_SIZE;
    return true;
}

void keyboard_poll(void)
{
    uint32_t now = TICKS_READ();
    if (kbd_poll_tick_valid &&
            (uint32_t)(now - kbd_last_poll_tick) < TICKS_FROM_MS(KBD_POLL_INTERVAL_MS)) {
        return;
    }
    kbd_last_poll_tick = now;
    kbd_poll_tick_valid = true;

    uint8_t new_mask = 0;
    int last_kbd_port = -1;
    for (int p = 0; p < JOYPAD_PORT_COUNT; p++) {
        if (joybus_get_identifier(p, NULL) == JOYBUS_IDENTIFIER_N64_RANDNET_KEYBOARD) {
            new_mask |= (uint8_t)(1 << p);
            last_kbd_port = p;
        }
    }

    if (new_mask != kbd_connected_mask) {
        for (int p = 0; p < JOYPAD_PORT_COUNT; p++) {
            uint8_t bit = (uint8_t)(1 << p);
            bool was = (kbd_connected_mask & bit) != 0;
            bool cur = (new_mask & bit) != 0;
            if (!was && cur) {
                syslog(LOG_INFO, "kbd: Randnet keyboard connected on port %d", p + 1);
            } else if (was && !cur) {
                syslog(LOG_INFO, "kbd: Randnet keyboard disconnected on port %d", p + 1);
                memset(kbd_prev_keys[p], 0, sizeof(kbd_prev_keys[p]));
                kbd_prev_home[p] = false;
                if (kbd_repeat_port == p) {
                    kbd_repeat_sc = 0;
                    kbd_repeat_port = -1;
                }
            }
        }
        kbd_connected_mask = new_mask;
    }

    if (kbd_connected_mask == 0) {
        kbd_any_down = false;
        return;
    }

    /* Build a single Joybus block polling all connected Randnet keyboard ports */
    uint8_t input[JOYBUS_BLOCK_SIZE] = { 0 };
    uint8_t output[JOYBUS_BLOCK_SIZE] = { 0 };
    uint8_t rx_off[JOYPAD_PORT_COUNT] = { 0 };
    uint8_t status_off[JOYPAD_PORT_COUNT] = { 0 };

    uint8_t led_flags = (uint8_t)((kbd_num_lock ? KBD_LED_NUM : 0) |
                                  (kbd_caps_lock ? KBD_LED_CAPS : 0));

    size_t idx = 0;
    for (int p = 0; p <= last_kbd_port; p++) {
        if ((kbd_connected_mask & (1 << p)) == 0) {
            input[idx++] = 0x00;
            continue;
        }
        input[idx++] = 2; /* TX len: cmd + led_flags */
        status_off[p] = (uint8_t)idx;
        input[idx++] = 7; /* RX len: 3x uint16_t keys + flags */
        input[idx++] = KBD_CMD_RANDNET_READ;
        input[idx++] = led_flags;
        rx_off[p] = (uint8_t)idx;
        idx += 7;
    }
    input[idx] = 0xFE;
    input[JOYBUS_BLOCK_SIZE - 1] = 0x01;

    joybus_exec(input, output);

    bool any_pressed = false;
    for (int p = 0; p <= last_kbd_port; p++) {
        if ((kbd_connected_mask & (1 << p)) == 0) {
            continue;
        }
        if (output[status_off[p]] & 0xC0) {
            memset(kbd_prev_keys[p], 0, sizeof(kbd_prev_keys[p]));
            kbd_prev_home[p] = false;
            if (kbd_repeat_port == p) {
                kbd_repeat_sc = 0;
                kbd_repeat_port = -1;
            }
            continue;
        }

        const uint8_t *rx = &output[rx_off[p]];
        uint16_t keys[3];
        keys[0] = ((uint16_t)rx[0] << 8) | rx[1];
        keys[1] = ((uint16_t)rx[2] << 8) | rx[3];
        keys[2] = ((uint16_t)rx[4] << 8) | rx[5];
        uint8_t flags = rx[6];

        if (flags & KBD_FLAG_ERROR) {
            /* Rollover (>3 keys): keep previous state until error clears */
            any_pressed = true;
            continue;
        }

        bool home = (flags & KBD_FLAG_HOME) != 0;
        if (home || keys[0] || keys[1] || keys[2]) {
            any_pressed = true;
        }

        bool shift = array_has_sc(keys, KBD_SC_LSHIFT) || array_has_sc(keys, KBD_SC_RSHIFT);
        bool ctrl = array_has_sc(keys, KBD_SC_LCTRL);
        bool alt = array_has_sc(keys, KBD_SC_LALT);

        /* Handle lock key toggles on rising edge */
        if (array_has_sc(keys, KBD_SC_CAPS) && !array_has_sc(kbd_prev_keys[p], KBD_SC_CAPS)) {
            kbd_caps_lock = !kbd_caps_lock;
        }
        if (array_has_sc(keys, KBD_SC_NUMLOCK) && !array_has_sc(kbd_prev_keys[p], KBD_SC_NUMLOCK)) {
            kbd_num_lock = !kbd_num_lock;
        }

        /* Handle HOME flag rising edge */
        if (home && !kbd_prev_home[p]) {
            kbd_event_t ev;
            memset(&ev, 0, sizeof(ev));
            ev.key = KBD_KEY_HOME;
            ev.shift = shift;
            ev.ctrl = ctrl;
            ev.alt = alt;
            queue_push(&ev);
        }
        kbd_prev_home[p] = home;

        /* Emit newly pressed non-modifier keys */
        for (int k = 0; k < 3; k++) {
            uint16_t sc = keys[k];
            if (sc == 0 || is_modifier_scancode(sc)) {
                continue;
            }
            if (!array_has_sc(kbd_prev_keys[p], sc)) {
                kbd_event_t ev;
                if (translate_scancode(sc, shift, ctrl, alt, &ev)) {
                    queue_push(&ev);
                    if (is_repeatable_key(ev.key)) {
                        kbd_repeat_sc = sc;
                        kbd_repeat_port = p;
                        kbd_repeat_ev = ev;
                        kbd_repeat_ev.repeat = true;
                        kbd_repeat_next_tick = now + TICKS_FROM_MS(KBD_REPEAT_INITIAL_MS);
                    } else {
                        kbd_repeat_sc = 0;
                        kbd_repeat_port = -1;
                    }
                }
            }
        }

        /* Handle key auto-repeat while held */
        if (kbd_repeat_port == p && kbd_repeat_sc != 0) {
            if (!array_has_sc(keys, kbd_repeat_sc)) {
                kbd_repeat_sc = 0;
                kbd_repeat_port = -1;
            } else if (!TICKS_BEFORE(now, kbd_repeat_next_tick)) {
                /* Refresh modifier translation in case Shift/Ctrl changed */
                kbd_event_t ev;
                if (translate_scancode(kbd_repeat_sc, shift, ctrl, alt, &ev)) {
                    ev.repeat = true;
                    queue_push(&ev);
                }
                kbd_repeat_next_tick = now + TICKS_FROM_MS(KBD_REPEAT_RATE_MS);
            }
        }

        kbd_prev_keys[p][0] = keys[0];
        kbd_prev_keys[p][1] = keys[1];
        kbd_prev_keys[p][2] = keys[2];
    }

    kbd_any_down = any_pressed;
}
