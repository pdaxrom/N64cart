/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <libdragon.h>
#include <stdio.h>
#include <string.h>

#include "syslog.h"
#include "core/config.h"
#include "core/keyboard.h"
#include "core/mouse.h"
#include "core/romfs_mgr.h"
#include "core/rom_loader.h"
#include "screens/screen_autoboot.h"
#include "ui/ui_core.h"
#include "ui/ui_msgbox.h"
#include "ui/ui_pin.h"
#include "ui/ui_theme.h"
#include "ui/ui_window.h"

static void autoboot_status_cb(const char *message, void *user_data)
{
    (void)user_data;
    ui_msgbox_status_show("Autoboot", message);
}

static void wait_cancel_release(void)
{
    while (1) {
        joypad_poll();
        keyboard_poll();
        mouse_poll();
        joypad_buttons_t held = joypad_get_buttons_held(JOYPAD_PORT_1);
        mouse_state_t ms;
        mouse_get_state(&ms);
        kbd_event_t kev;
        while (keyboard_poll_event(&kev)) {
        }
        if (!held.b && !ms.right_down) {
            break;
        }
        wait_ms(10);
    }
}

void screen_autoboot_run(void)
{
    bool skip_flag = rom_loader_consume_skip_autoboot();
    if (skip_flag) {
        syslog(LOG_INFO, "autoboot: skipped (manager reboot)");
        return;
    }

    const manager_config_t *cfg = config_get();
    if (!cfg || cfg->autoboot[0] == '\0') {
        return;
    }

    bool is_dir = false;
    if (!romfs_mgr_exists(cfg->autoboot, &is_dir) || is_dir || !rom_loader_can_launch(cfg->autoboot)) {
        syslog(LOG_INFO, "autoboot: target '%s' missing or invalid", cfg->autoboot);
        return;
    }

    uint32_t delay_ms = cfg->autoboot_delay_ms;
    if (delay_ms < CONFIG_AUTOBOOT_DELAY_MIN_MS) {
        delay_ms = CONFIG_AUTOBOOT_DELAY_DEFAULT_MS;
    }

    uint32_t start_ticks = TICKS_READ();
    uint32_t total_ticks = TICKS_FROM_MS(delay_ms);
    const char *rom_name = romfs_mgr_basename(cfg->autoboot);

    bool has_pin = config_has_settings_pin();
    ui_window_t win = {
        .x = 24,
        .y = 68,
        .w = 272,
        .h = 104,
        .title = "Autoboot",
        .title_right = NULL,
        .footer = has_pin ? "Hold [B] Manager (PIN)  [A] Boot" : "Hold [B] Cancel  [A] Boot Now",
    };

    while (1) {
        uint32_t elapsed = TICKS_DISTANCE(start_ticks, TICKS_READ());
        int pct = (total_ticks > 0) ? (int)((uint64_t)elapsed * 100 / total_ticks) : 100;
        if (pct > 100) {
            pct = 100;
        }

        uint32_t rem_ms = (elapsed < total_ticks) ?
                          (uint32_t)(((uint64_t)(total_ticks - elapsed) * delay_ms) / total_ticks) : 0;
        char timer_str[16];
        snprintf(timer_str, sizeof(timer_str), "%lu.%lus",
                 (unsigned long)(rem_ms / 1000),
                 (unsigned long)((rem_ms % 1000) / 100));
        win.title_right = timer_str;

        display_context_t raw_disp = display_get();
        surface_t cached;
        display_context_t disp = ui_surface_begin_cached(raw_disp, &cached);
        ui_draw_bg(disp);
        ui_window_draw(disp, &win);

        int cx = ui_window_content_x(&win);
        int cw = ui_window_content_w(&win);
        int cy = ui_window_content_y(&win);

        ui_draw_text_centered(disp, cx, cw, cy + 4, "Starting ROM:", UI_COL_TEXT_DIM);
        ui_draw_text_clipped(disp, cx + 4, cy + 18, cw - 8, UI_FONT_H + 2, 0, rom_name, UI_COL_TEXT_ACCENT);
        ui_draw_progress(disp, cx + 4, cy + 38, cw - 8, 12, pct);

        ui_surface_show_cached(raw_disp, &cached);

        joypad_poll();
        keyboard_poll();
        mouse_poll();
        joypad_buttons_t pressed = joypad_get_buttons_pressed(JOYPAD_PORT_1);
        joypad_buttons_t held = joypad_get_buttons_held(JOYPAD_PORT_1);
        mouse_state_t ms;
        mouse_get_state(&ms);
        kbd_event_t kev;
        bool kbd_cancel = false;
        bool kbd_boot = false;
        if (keyboard_poll_event(&kev)) {
            if (kev.key == KBD_KEY_ESC || kev.key == KBD_KEY_BACKSPACE) {
                kbd_cancel = true;
            } else if (kev.key == KBD_KEY_ENTER) {
                kbd_boot = true;
            }
        }

        if (pressed.b || held.b || kbd_cancel || ms.right_pressed || ms.right_down) {
            if (!has_pin) {
                syslog(LOG_INFO, "autoboot: cancelled by user");
                return;
            }
            wait_cancel_release();
            char entered[5] = { 0 };
            if (ui_pin_input("Manager Locked", "Enter 4-digit PIN", entered, true)) {
                if (strcmp(entered, cfg->settings_pin) == 0) {
                    syslog(LOG_INFO, "autoboot: cancelled by user (PIN verified)");
                    return;
                }
                ui_msgbox_error("Manager Locked", "Wrong PIN!", NULL);
            }
            wait_cancel_release();
            start_ticks = TICKS_READ();
            continue;
        }

        if (pressed.a || pressed.start || kbd_boot || ms.left_pressed || elapsed >= total_ticks) {
            break;
        }
    }

    ui_msgbox_status_show("Autoboot", "Loading ROM...");
    const char *err = rom_loader_launch(cfg->autoboot, autoboot_status_cb, NULL);
    if (err) {
        ui_msgbox_error("Autoboot Failed", err, rom_name);
    }
}
