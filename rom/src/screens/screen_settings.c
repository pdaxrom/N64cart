/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <libdragon.h>
#include <stdio.h>
#include <string.h>

#include "main.h"
#include "n64cart.h"
#include "syslog.h"
#include "core/config.h"
#include "core/romfs_mgr.h"
#include "core/rom_loader.h"
#include "core/rtc_util.h"
#include "screens/screen_settings.h"
#include "ui/ui_core.h"
#include "ui/ui_datetime.h"
#include "ui/ui_list.h"
#include "ui/ui_msgbox.h"
#include "ui/ui_popup.h"
#include "ui/ui_rgb.h"
#include "ui/ui_theme.h"
#include "ui/ui_window.h"

enum {
    SET_DEFAULT_SAVE = 0,
    SET_RESOLUTION,
    SET_UI_OPACITY,
    SET_BACKGROUND,
    SET_AUTOBOOT_ROM,
    SET_AUTOBOOT_DELAY,
    SET_RTC_TIME,
    SET_LED_CTRL,
    SET_SYSTEM_INFO,
    SET_COUNT,
};

#define SETTINGS_ROW_H 16

typedef struct {
    bool has_expansion;
    char rtc_str[24];
} settings_state_t;

static void led_preview_cb(uint8_t r, uint8_t g, uint8_t b, void *user_data)
{
    (void)user_data;
    config_apply_led(r, g, b);
}

static void show_system_info(void)
{
    static const char *const tv_names[] = { "PAL", "NTSC", "M-PAL" };
    int tv = get_tv_type();
    const char *tv_str = (tv >= 0 && tv <= 2) ? tv_names[tv] : "Unknown";
    const struct flash_chip *chip = get_flash_info();

    char free_str[24];
    romfs_mgr_human_size((double)romfs_mgr_free_bytes(), free_str, sizeof(free_str));

    rtc_tm_t tm;
    char rtc_buf[24];
    rtc_get_tm(&tm);
    rtc_format_full(&tm, rtc_buf, sizeof(rtc_buf));

    uint32_t fw_ver = n64cart_fw_version();
    uint32_t fw_hash = n64cart_fw_hash();

    char line_mgr[48];
    char line_fw[48];
    char line_tv[48];
    char line_res[48];
    char line_flash[48];
    char line_romfs[48];
    char line_rtc[48];

    snprintf(line_mgr, sizeof(line_mgr), "Manager: v%s (%s)", MANAGER_VERSION_STR, GIT_HASH);
    if (fw_ver != 0) {
        if (fw_hash != 0) {
            snprintf(line_fw, sizeof(line_fw), "Cart FW: v%lu.%lu (%07lx)",
                     (unsigned long)(fw_ver >> 8), (unsigned long)(fw_ver & 0xffu),
                     (unsigned long)fw_hash);
        } else {
            snprintf(line_fw, sizeof(line_fw), "Cart FW: v%lu.%lu",
                     (unsigned long)(fw_ver >> 8), (unsigned long)(fw_ver & 0xffu));
        }
    } else {
        snprintf(line_fw, sizeof(line_fw), "Cart FW: legacy (<1.14)");
    }

    snprintf(line_tv, sizeof(line_tv), "Video: %s  RDRAM: %d MB",
             tv_str, is_memory_expanded() ? 8 : 4);
    snprintf(line_res, sizeof(line_res), "Display: %dx%d", ui_width(), ui_height());
    if (chip) {
        snprintf(line_flash, sizeof(line_flash), "Flash: %s (%d MB)", chip->name, chip->rom_size);
    } else {
        snprintf(line_flash, sizeof(line_flash), "Flash: Unknown");
    }
    snprintf(line_romfs, sizeof(line_romfs), "ROMFS Free: %s", free_str);
    snprintf(line_rtc, sizeof(line_rtc), "RTC: %s", rtc_buf);

    const char *lines[] = {
        line_mgr,
        line_fw,
        line_tv,
        line_res,
        line_flash,
        line_romfs,
        line_rtc,
        "(c) sashz /pdaXrom.org/ 2022-2026",
    };

    ui_msgbox_lines("System Information", lines, (int)(sizeof(lines) / sizeof(lines[0])));
}

static void settings_row_cb(int index, char *left_buf, size_t left_size,
                            char *right_buf, size_t right_size,
                            uint32_t *fg_color, void *user_data)
{
    const settings_state_t *st = (const settings_state_t *)user_data;
    const manager_config_t *cfg = config_get();
    *fg_color = UI_COL_TEXT;

    switch (index) {
    case SET_DEFAULT_SAVE:
        romfs_mgr_safe_copy(left_buf, left_size, "Default Save");
        snprintf(right_buf, right_size, "< %s >", config_save_type_label(cfg->default_save_idx));
        break;
    case SET_RESOLUTION:
        romfs_mgr_safe_copy(left_buf, left_size, "Resolution");
        snprintf(right_buf, right_size, "< %s >", config_res_label(cfg->resolution, st->has_expansion));
        break;
    case SET_UI_OPACITY:
        romfs_mgr_safe_copy(left_buf, left_size, "Window Opacity");
        snprintf(right_buf, right_size, "< %u%% >", (unsigned)cfg->ui_opacity);
        break;
    case SET_BACKGROUND:
        romfs_mgr_safe_copy(left_buf, left_size, "Background");
        if (strcasecmp(cfg->background, "none") == 0) {
            romfs_mgr_safe_copy(right_buf, right_size, "Off");
        } else if (cfg->background[0] == '\0') {
            romfs_mgr_safe_copy(right_buf, right_size, "Default");
        } else {
            char short_bg[16];
            romfs_mgr_safe_copy(short_bg, sizeof(short_bg), romfs_mgr_basename(cfg->background));
            romfs_mgr_safe_copy(right_buf, right_size, short_bg);
        }
        break;
    case SET_AUTOBOOT_ROM:
        romfs_mgr_safe_copy(left_buf, left_size, "Autoboot ROM");
        if (cfg->autoboot[0] != '\0') {
            char short_name[16];
            romfs_mgr_safe_copy(short_name, sizeof(short_name), romfs_mgr_basename(cfg->autoboot));
            romfs_mgr_safe_copy(right_buf, right_size, short_name);
        } else {
            romfs_mgr_safe_copy(right_buf, right_size, "Off");
        }
        break;
    case SET_AUTOBOOT_DELAY:
        romfs_mgr_safe_copy(left_buf, left_size, "Autoboot Delay");
        snprintf(right_buf, right_size, "< %lu.%lus >",
                 (unsigned long)(cfg->autoboot_delay_ms / 1000u),
                 (unsigned long)((cfg->autoboot_delay_ms % 1000u) / 100u));
        break;
    case SET_RTC_TIME:
        romfs_mgr_safe_copy(left_buf, left_size, "Date & Time");
        romfs_mgr_safe_copy(right_buf, right_size, st->rtc_str);
        break;
    case SET_LED_CTRL:
#ifdef DISABLE_RGB_LED
        romfs_mgr_safe_copy(left_buf, left_size, "Cartridge LED");
        snprintf(right_buf, right_size, "< %s >",
                 (cfg->led_r || cfg->led_g || cfg->led_b) ? "On" : "Off");
#else
        romfs_mgr_safe_copy(left_buf, left_size, "LED Brightness");
        if (cfg->led_r == 0 && cfg->led_g == 0 && cfg->led_b == 0) {
            romfs_mgr_safe_copy(right_buf, right_size, "Off");
        } else {
            snprintf(right_buf, right_size, "%u/%u/%u%%",
                     (unsigned)cfg->led_r, (unsigned)cfg->led_g, (unsigned)cfg->led_b);
        }
#endif
        break;
    case SET_SYSTEM_INFO:
        romfs_mgr_safe_copy(left_buf, left_size, "System Info");
        romfs_mgr_safe_copy(right_buf, right_size, "View >");
        break;
    }
}

static config_res_t cycle_resolution(config_res_t cur, int dir, bool has_expansion)
{
    if (!has_expansion) {
        return (cur == CONFIG_RES_AUTO) ? CONFIG_RES_320x240 : CONFIG_RES_AUTO;
    }

    static const config_res_t order[3] = {
        CONFIG_RES_AUTO,
        CONFIG_RES_640x480,
        CONFIG_RES_320x240,
    };
    int idx = 0;
    for (int i = 0; i < 3; i++) {
        if (order[i] == cur) {
            idx = i;
            break;
        }
    }
    return order[(idx + dir + 3) % 3];
}

static const char *hint_for_item(int selected, bool has_expansion)
{
    switch (selected) {
    case SET_DEFAULT_SAVE:
        return "Default save for unknown ROMs";
    case SET_RESOLUTION:
        return has_expansion ? "Restarts manager on save" : "Requires Expansion Pak for 640";
    case SET_UI_OPACITY:
        return "Hold L/R to accelerate (0-100%)";
    case SET_BACKGROUND:
        return "Pick image in browser or viewer";
    case SET_AUTOBOOT_ROM:
        return "Set ROM via Start menu in browser";
    case SET_AUTOBOOT_DELAY:
        return "Time to press B to cancel boot";
    case SET_RTC_TIME:
        return "Press A to edit cart RTC clock";
    case SET_LED_CTRL:
#ifdef DISABLE_RGB_LED
        return "Toggle cartridge status LED";
#else
        return "Press A to adjust R/G/B (0-100%)";
#endif
    case SET_SYSTEM_INFO:
        return "View hardware, flash & firmware";
    default:
        return "";
    }
}

void screen_settings_open(void)
{
    settings_state_t st;
    st.has_expansion = is_memory_expanded();
    st.rtc_str[0] = '\0';

    char prev_rtc_str[24] = { 0 };
    bool prev_dirty = config_is_dirty();

    manager_config_t orig_cfg = *config_get();
    bool orig_hires = ui_is_hires();
    bool save_on_exit = true;

    ui_window_t win = {
        .x = 16,
        .y = 14,
        .w = 288,
        .h = 212,
        .title = "Settings",
        .title_right = NULL,
        .footer = "L/R:Adj A:Edit B:Save Z:Cancel",
    };

    int cx = ui_window_content_x(&win);
    int cy = ui_window_content_y(&win) + 2;
    int cw = ui_window_content_w(&win);
    int hint_y = win.y + win.h - 29;

    ui_list_t list;
    ui_list_init(&list, SET_COUNT, 9);

    ui_dirty_all();

    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            ui_dirty_all();
        }

        if (in.pressed.z) {
            save_on_exit = false;
            break;
        }
        if (in.pressed.b) {
            save_on_exit = true;
            break;
        }

        if (ui_list_handle_input_dirty(&list, &in, cx, cy, cw, SETTINGS_ROW_H)) {
            ui_dirty_add(cx, hint_y - 1, cw, 11);
        }

        int dir = 0;
        if (in.nav_left) {
            dir = -1;
        } else if (in.nav_right) {
            dir = 1;
        }

        const manager_config_t *cfg = config_get();
        if (dir != 0) {
            switch (list.selected) {
            case SET_DEFAULT_SAVE: {
                int cnt = config_save_type_count();
                config_set_default_save((cfg->default_save_idx + dir + cnt) % cnt);
                ui_dirty_add(cx, cy + SET_DEFAULT_SAVE * SETTINGS_ROW_H, cw, SETTINGS_ROW_H);
                break;
            }
            case SET_RESOLUTION:
                config_set_resolution(cycle_resolution(cfg->resolution, dir, st.has_expansion));
                ui_dirty_add(cx, cy + SET_RESOLUTION * SETTINGS_ROW_H, cw, SETTINGS_ROW_H);
                break;
            case SET_UI_OPACITY: {
                int step = ui_accel_step(&in);
                int next = (int)cfg->ui_opacity + dir * step;
                if (next < 0) {
                    next = 0;
                } else if (next > 100) {
                    next = 100;
                }
                if (next != cfg->ui_opacity) {
                    config_set_ui_opacity((uint8_t)next);
                    ui_dirty_all();
                }
                break;
            }
            case SET_AUTOBOOT_DELAY: {
                int next = (int)cfg->autoboot_delay_ms + dir * CONFIG_AUTOBOOT_DELAY_STEP_MS;
                if (next < CONFIG_AUTOBOOT_DELAY_MIN_MS) {
                    next = CONFIG_AUTOBOOT_DELAY_MAX_MS;
                } else if (next > CONFIG_AUTOBOOT_DELAY_MAX_MS) {
                    next = CONFIG_AUTOBOOT_DELAY_MIN_MS;
                }
                config_set_autoboot_delay_ms((uint32_t)next);
                ui_dirty_add(cx, cy + SET_AUTOBOOT_DELAY * SETTINGS_ROW_H, cw, SETTINGS_ROW_H);
                break;
            }
#ifdef DISABLE_RGB_LED
            case SET_LED_CTRL: {
                bool on = (cfg->led_r || cfg->led_g || cfg->led_b);
                uint8_t v = on ? 0 : 100;
                config_set_led_rgb(v, v, v);
                ui_dirty_add(cx, cy + SET_LED_CTRL * SETTINGS_ROW_H, cw, SETTINGS_ROW_H);
                break;
            }
#endif
            default:
                break;
            }
        }

        if (in.pressed.a) {
            cfg = config_get();
            switch (list.selected) {
            case SET_DEFAULT_SAVE: {
                int cnt = config_save_type_count();
                config_set_default_save((cfg->default_save_idx + 1) % cnt);
                ui_dirty_add(cx, cy + SET_DEFAULT_SAVE * SETTINGS_ROW_H, cw, SETTINGS_ROW_H);
                break;
            }
            case SET_RESOLUTION:
                config_set_resolution(cycle_resolution(cfg->resolution, 1, st.has_expansion));
                ui_dirty_add(cx, cy + SET_RESOLUTION * SETTINGS_ROW_H, cw, SETTINGS_ROW_H);
                break;
            case SET_UI_OPACITY: {
                int next = ((int)cfg->ui_opacity / 10 + 1) * 10;
                if (next > 100) {
                    next = 0;
                }
                config_set_ui_opacity((uint8_t)next);
                ui_dirty_all();
                break;
            }
            case SET_BACKGROUND: {
                static const char *const items[] = {
                    "Default (/background.jpg)",
                    "Disable Background",
                    "Cancel",
                };
                int sel = ui_popup_run("Background Image", items, 3);
                if (sel == 0) {
                    config_set_background("");
                } else if (sel == 1) {
                    config_set_background("none");
                }
                ui_dirty_all();
                break;
            }
            case SET_AUTOBOOT_ROM:
                if (cfg->autoboot[0] != '\0') {
                    static const char *const items[] = { "Clear Autoboot", "Cancel" };
                    if (ui_popup_run("Autoboot ROM", items, 2) == 0) {
                        config_set_autoboot("");
                    }
                } else {
                    ui_msgbox_info("Autoboot ROM",
                                   "Select any ROM in the browser",
                                   "and press [Start] -> Set Autoboot");
                }
                ui_dirty_all();
                break;
            case SET_AUTOBOOT_DELAY: {
                int next = (int)cfg->autoboot_delay_ms + CONFIG_AUTOBOOT_DELAY_STEP_MS;
                if (next > CONFIG_AUTOBOOT_DELAY_MAX_MS) {
                    next = CONFIG_AUTOBOOT_DELAY_MIN_MS;
                }
                config_set_autoboot_delay_ms((uint32_t)next);
                ui_dirty_add(cx, cy + SET_AUTOBOOT_DELAY * SETTINGS_ROW_H, cw, SETTINGS_ROW_H);
                break;
            }
            case SET_RTC_TIME: {
                rtc_tm_t edit_tm;
                rtc_get_tm(&edit_tm);
                if (ui_datetime_edit(&edit_tm)) {
                    rtc_set_tm(&edit_tm);
                }
                ui_dirty_all();
                break;
            }
            case SET_LED_CTRL: {
#ifdef DISABLE_RGB_LED
                bool on = (cfg->led_r || cfg->led_g || cfg->led_b);
                uint8_t v = on ? 0 : 100;
                config_set_led_rgb(v, v, v);
                ui_dirty_add(cx, cy + SET_LED_CTRL * SETTINGS_ROW_H, cw, SETTINGS_ROW_H);
#else
                uint8_t r = cfg->led_r;
                uint8_t g = cfg->led_g;
                uint8_t b = cfg->led_b;
                if (ui_rgb_edit("LED Brightness (RGB)", &r, &g, &b, led_preview_cb, NULL)) {
                    config_set_led_rgb(r, g, b);
                }
                ui_dirty_all();
#endif
                break;
            }
            case SET_SYSTEM_INFO:
                show_system_info();
                ui_dirty_all();
                break;
            }
        }

        /* Tick live RTC row once per second */
        rtc_tm_t now;
        rtc_get_tm(&now);
        snprintf(st.rtc_str, sizeof(st.rtc_str), "%02d:%02d:%02d", now.hour, now.min, now.sec);
        if (strcmp(st.rtc_str, prev_rtc_str) != 0) {
            romfs_mgr_safe_copy(prev_rtc_str, sizeof(prev_rtc_str), st.rtc_str);
            ui_dirty_add(cx, cy + SET_RTC_TIME * SETTINGS_ROW_H, cw, SETTINGS_ROW_H);
        }

        bool cur_dirty = config_is_dirty();
        win.title_right = cur_dirty ? "*Modified" : NULL;
        if (cur_dirty != prev_dirty) {
            prev_dirty = cur_dirty;
            ui_dirty_add(win.x + win.w - 96, win.y + 1, 95, 16);
        }

        if (ui_dirty_is_view_pending()) {
            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                if (frame.full_redraw) {
                    ui_window_draw_root(frame.disp, &win);
                    ui_draw_box(frame.disp, win.x + 6, hint_y - 4, win.w - 12, 1, UI_COL_DIVIDER);
                } else if (ui_render_rect_dirty(&frame, win.x + win.w - 96, win.y + 1, 95, 16)) {
                    ui_window_redraw_title_right(frame.disp, &win, 96);
                }

                ui_list_draw_partial(&frame, &win, &list, cx, cy, cw, SETTINGS_ROW_H,
                                     settings_row_cb, &st);

                if (ui_render_rect_dirty(&frame, cx, hint_y - 1, cw, 11)) {
                    if (!frame.full_redraw) {
                        ui_window_clear_rect(frame.disp, &win, cx, hint_y - 1, cw, 11);
                    }
                    ui_draw_text_centered(frame.disp, cx, cw, hint_y,
                                          hint_for_item(list.selected, st.has_expansion),
                                          UI_COL_TEXT_DIM);
                }

                ui_render_end(&frame);
            }
        }
    }

    if (!save_on_exit) {
        config_restore(&orig_cfg);
        ui_dirty_all();
        return;
    }

    bool bg_changed = strcmp(orig_cfg.background, config_get()->background) != 0;
    bool new_hires = config_effective_hires();
    bool res_changed = (new_hires != orig_hires);

    if (config_is_dirty()) {
        ui_msgbox_status_show("Settings", "Saving /n64cart.cfg...");
        if (!config_save()) {
            ui_msgbox_error("Settings", "Failed to save /n64cart.cfg", NULL);
        }
    }

    if (res_changed) {
        ui_msgbox_status_show("Display", "Restarting manager...");
        if (!rom_loader_reboot_manager()) {
            ui_msgbox_error("Display", "Restart failed; please reboot", NULL);
        }
    } else if (bg_changed) {
        ui_msgbox_status_show("Background", "Updating wallpaper...");
        ui_bg_reload();
    }

    ui_dirty_all();
}
