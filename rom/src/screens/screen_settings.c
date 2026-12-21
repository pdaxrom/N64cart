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
#include "core/mouse.h"
#include "core/romfs_mgr.h"
#include "core/rom_loader.h"
#include "core/rtc_util.h"
#include "screens/screen_settings.h"
#include "ui/ui_core.h"
#include "ui/ui_datetime.h"
#include "ui/ui_list.h"
#include "ui/ui_msgbox.h"
#include "ui/ui_pin.h"
#include "ui/ui_popup.h"
#include "ui/ui_rgb.h"
#include "ui/ui_theme.h"
#include "ui/ui_window.h"

enum {
    SET_DEFAULT_SAVE = 0,
    SET_RESOLUTION,
    SET_UI_OPACITY,
    SET_BACKGROUND,
    SET_SCREENSAVER,
    SET_SCREENSAVER_MODE,
    SET_AUTOBOOT_ROM,
    SET_AUTOBOOT_DELAY,
    SET_RTC_TIME,
    SET_LED_CTRL,
    SET_MOUSE,
    SET_PROTECT_FILES,
    SET_SETTINGS_PIN,
    SET_SYSTEM_INFO,
    SET_COUNT,
};

#define SETTINGS_ROW_H          16
#define HINT_MARQUEE_HOLD_START 450
#define HINT_MARQUEE_HOLD_END   650
#define HINT_MARQUEE_STEP_MS    28

typedef struct {
    int px;
    int dir;
    uint32_t last_tick;
    uint32_t hold_until;
    int last_selected;
} hint_marquee_t;

static void hint_marquee_reset(hint_marquee_t *hm, int selected)
{
    uint32_t now = TICKS_READ();
    hm->px = 0;
    hm->dir = 1;
    hm->last_tick = now;
    hm->hold_until = now + TICKS_FROM_MS(HINT_MARQUEE_HOLD_START);
    hm->last_selected = selected;
}

static bool hint_marquee_step(hint_marquee_t *hm, int selected, const char *text,
                              int cx, int hint_y, int cw)
{
    if (hm->last_selected != selected) {
        hint_marquee_reset(hm, selected);
    }

    int str_w = text ? (int)strlen(text) * UI_FONT_W : 0;
    if (cw <= 0 || str_w <= cw) {
        return false;
    }

    uint32_t now = TICKS_READ();
    if (TICKS_BEFORE(now, hm->hold_until)) {
        hm->last_tick = now;
        return false;
    }

    uint32_t elapsed = TICKS_DISTANCE(hm->last_tick, now);
    uint32_t step_ticks = TICKS_FROM_MS(HINT_MARQUEE_STEP_MS);
    int steps = (int)(elapsed / step_ticks);
    if (steps <= 0) {
        return false;
    }
    if (steps > 4) {
        steps = 4;
    }

    int max_offset = str_w - cw + 4;
    int prev_px = hm->px;
    hm->last_tick = now;
    hm->px += hm->dir * steps;
    if (hm->px >= max_offset) {
        hm->px = max_offset;
        hm->dir = -1;
        hm->hold_until = now + TICKS_FROM_MS(HINT_MARQUEE_HOLD_END);
    } else if (hm->px <= 0) {
        hm->px = 0;
        hm->dir = 1;
        hm->hold_until = now + TICKS_FROM_MS(HINT_MARQUEE_HOLD_START);
    }

    if (hm->px != prev_px) {
        ui_dirty_add(cx, hint_y - 1, cw, 11);
        return true;
    }
    return false;
}

typedef struct {
    bool has_expansion;
    bool has_led;
    bool has_rgb_led;
    bool has_mouse;
    int items[SET_COUNT];
    int item_count;
    char rtc_str[24];
} settings_state_t;

enum {
    MSET_POINTER_SPEED = 0,
    MSET_WHEEL_SENS,
    MSET_RESET_DEFAULT,
    MSET_COUNT,
};

static void mouse_settings_row_cb(int index, char *left_buf, size_t left_size,
                                  char *right_buf, size_t right_size,
                                  uint32_t *fg_color, void *user_data)
{
    (void)user_data;
    const manager_config_t *cfg = config_get();
    *fg_color = UI_COL_TEXT;

    switch (index) {
    case MSET_POINTER_SPEED:
        romfs_mgr_safe_copy(left_buf, left_size, "Pointer Speed");
        snprintf(right_buf, right_size, "< %u >", (unsigned)cfg->mouse_speed);
        break;
    case MSET_WHEEL_SENS:
        romfs_mgr_safe_copy(left_buf, left_size, "Wheel Sensitivity");
        snprintf(right_buf, right_size, "< %u >", (unsigned)cfg->mouse_wheel_sens);
        break;
    case MSET_RESET_DEFAULT:
        romfs_mgr_safe_copy(left_buf, left_size, "Reset to Default");
        snprintf(right_buf, right_size, "%u / %u",
                 (unsigned)CONFIG_MOUSE_SPEED_DEFAULT,
                 (unsigned)CONFIG_MOUSE_WHEEL_DEFAULT);
        if (cfg->mouse_speed == CONFIG_MOUSE_SPEED_DEFAULT &&
                cfg->mouse_wheel_sens == CONFIG_MOUSE_WHEEL_DEFAULT) {
            *fg_color = UI_COL_TEXT_DIM;
        }
        break;
    }
}

static const char *mouse_settings_hint(int selected)
{
    switch (selected) {
    case MSET_POINTER_SPEED:
        return "Cursor movement speed (1=slow, 10=fast)";
    case MSET_WHEEL_SENS:
        return "Scroll wheel sensitivity (1=slow, 10=fast)";
    case MSET_RESET_DEFAULT:
        return "Restore default pointer & wheel values";
    default:
        return "";
    }
}

static void open_mouse_settings_submenu(void)
{
    manager_config_t orig_snapshot = *config_get();
    bool orig_dirty = config_is_dirty();
    uint8_t orig_speed = orig_snapshot.mouse_speed;
    uint8_t orig_wheel = orig_snapshot.mouse_wheel_sens;
    bool prev_mod = false;
    bool keep_changes = true;

    enum { MSET_F_STEP = 1, MSET_F_DONE = 2, MSET_F_CANCEL = 3 };
    const ui_footer_btn_t footer_btns[] = {
        { "L/R:Adj", 0, NULL, NULL },
        { "A:Step", MSET_F_STEP, NULL, NULL },
        { "B:Done", MSET_F_DONE, NULL, NULL },
        { "Z:Cancel", MSET_F_CANCEL, NULL, NULL },
    };

    ui_window_t win = {
        .x = 24,
        .y = 54,
        .w = 272,
        .h = 132,
        .title = "Mouse Settings",
        .title_right = NULL,
        .footer = NULL,
        .footer_btns = footer_btns,
        .footer_btn_count = 4,
    };

    int cx = ui_window_content_x(&win);
    int cy = ui_window_content_y(&win) + 6;
    int cw = ui_window_content_w(&win);
    int hint_y = win.y + win.h - 29;

    ui_list_t list;
    ui_list_init(&list, MSET_COUNT, MSET_COUNT);

    ui_dirty_all();

    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            ui_dirty_all();
        }

        int fbtn = ui_window_handle_footer_click(&win, &in);
        if (fbtn == MSET_F_STEP) {
            in.pressed.a = 1;
        } else if (fbtn == MSET_F_DONE) {
            in.pressed.b = 1;
        } else if (fbtn == MSET_F_CANCEL) {
            in.pressed.z = 1;
        }

        if (in.pressed.z) {
            keep_changes = false;
            break;
        }
        if (in.pressed.b || in.mouse.right_pressed) {
            keep_changes = true;
            break;
        }

        int mouse_arrow = 0;
        bool mouse_step = false;
        if (in.mouse.left_pressed) {
            int hit = ui_list_hit_test(&list, cx, cy, cw, SETTINGS_ROW_H, in.mouse.x, in.mouse.y);
            if (hit >= 0) {
                bool was_sel = (hit == list.selected);
                if (ui_list_select_dirty(&list, hit, cx, cy, cw, SETTINGS_ROW_H)) {
                    ui_dirty_add(cx, hint_y - 1, cw, 11);
                }
                mouse_arrow = ui_list_hit_test_arrows(&list, hit, cx, cw, in.mouse.x,
                                                      mouse_settings_row_cb, NULL);
                if (mouse_arrow == 0 && (was_sel || in.mouse.left_dblclick)) {
                    mouse_step = true;
                }
            }
        }

        if (ui_list_handle_input_dirty(&list, &in, cx, cy, cw, SETTINGS_ROW_H)) {
            ui_dirty_add(cx, hint_y - 1, cw, 11);
        }

        int dir = mouse_arrow;
        if (in.nav_left) {
            dir = -1;
        } else if (in.nav_right) {
            dir = 1;
        }

        const manager_config_t *cfg = config_get();
        if (dir != 0) {
            if (list.selected == MSET_POINTER_SPEED) {
                int next = (int)cfg->mouse_speed + dir;
                if (next < CONFIG_MOUSE_SPEED_MIN) {
                    next = CONFIG_MOUSE_SPEED_MIN;
                } else if (next > CONFIG_MOUSE_SPEED_MAX) {
                    next = CONFIG_MOUSE_SPEED_MAX;
                }
                if (next != cfg->mouse_speed) {
                    config_set_mouse_speed((uint8_t)next);
                    ui_dirty_add(cx, cy + MSET_POINTER_SPEED * SETTINGS_ROW_H, cw, SETTINGS_ROW_H);
                    ui_dirty_add(cx, cy + MSET_RESET_DEFAULT * SETTINGS_ROW_H, cw, SETTINGS_ROW_H);
                }
            } else if (list.selected == MSET_WHEEL_SENS) {
                int next = (int)cfg->mouse_wheel_sens + dir;
                if (next < CONFIG_MOUSE_WHEEL_MIN) {
                    next = CONFIG_MOUSE_WHEEL_MIN;
                } else if (next > CONFIG_MOUSE_WHEEL_MAX) {
                    next = CONFIG_MOUSE_WHEEL_MAX;
                }
                if (next != cfg->mouse_wheel_sens) {
                    config_set_mouse_wheel_sens((uint8_t)next);
                    ui_dirty_add(cx, cy + MSET_WHEEL_SENS * SETTINGS_ROW_H, cw, SETTINGS_ROW_H);
                    ui_dirty_add(cx, cy + MSET_RESET_DEFAULT * SETTINGS_ROW_H, cw, SETTINGS_ROW_H);
                }
            }
        }

        if (in.pressed.a || mouse_step) {
            cfg = config_get();
            if (list.selected == MSET_POINTER_SPEED) {
                int next = (int)cfg->mouse_speed + 1;
                if (next > CONFIG_MOUSE_SPEED_MAX) {
                    next = CONFIG_MOUSE_SPEED_MIN;
                }
                config_set_mouse_speed((uint8_t)next);
                ui_dirty_add(cx, cy + MSET_POINTER_SPEED * SETTINGS_ROW_H, cw, SETTINGS_ROW_H);
                ui_dirty_add(cx, cy + MSET_RESET_DEFAULT * SETTINGS_ROW_H, cw, SETTINGS_ROW_H);
            } else if (list.selected == MSET_WHEEL_SENS) {
                int next = (int)cfg->mouse_wheel_sens + 1;
                if (next > CONFIG_MOUSE_WHEEL_MAX) {
                    next = CONFIG_MOUSE_WHEEL_MIN;
                }
                config_set_mouse_wheel_sens((uint8_t)next);
                ui_dirty_add(cx, cy + MSET_WHEEL_SENS * SETTINGS_ROW_H, cw, SETTINGS_ROW_H);
                ui_dirty_add(cx, cy + MSET_RESET_DEFAULT * SETTINGS_ROW_H, cw, SETTINGS_ROW_H);
            } else if (list.selected == MSET_RESET_DEFAULT) {
                config_set_mouse_speed(CONFIG_MOUSE_SPEED_DEFAULT);
                config_set_mouse_wheel_sens(CONFIG_MOUSE_WHEEL_DEFAULT);
                ui_dirty_add(cx, cy, cw, MSET_COUNT * SETTINGS_ROW_H);
            }
        }

        cfg = config_get();
        bool cur_mod = (cfg->mouse_speed != orig_speed) || (cfg->mouse_wheel_sens != orig_wheel);
        win.title_right = cur_mod ? "*Modified" : NULL;
        if (cur_mod != prev_mod) {
            prev_mod = cur_mod;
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
                                     mouse_settings_row_cb, NULL);

                if (ui_render_rect_dirty(&frame, cx, hint_y - 1, cw, 11)) {
                    const char *hint_str = mouse_settings_hint(list.selected);
                    if (!frame.full_redraw) {
                        ui_window_clear_rect(frame.disp, &win, cx, hint_y - 1, cw, 11);
                    }
                    ui_draw_text_centered(frame.disp, cx, cw, hint_y, hint_str, UI_COL_TEXT_DIM);
                }

                ui_render_end(&frame);
            }
        }
    }

    if (!keep_changes) {
        if (!orig_dirty) {
            config_restore(&orig_snapshot);
        } else {
            config_set_mouse_speed(orig_speed);
            config_set_mouse_wheel_sens(orig_wheel);
        }
    }
    ui_dirty_all();
}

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
    uint32_t hw_caps = n64cart_hw_caps();

    char line_mgr[48];
    char line_fw[48];
    char line_board[48];
    char line_uart[48];
    char line_tv[48];
    char line_res[48];
    char line_flash[48];
    char line_romfs[48];
    char line_rtc[48];

    snprintf(line_mgr, sizeof(line_mgr), "Manager: v%s (%s)", MANAGER_VERSION_STR, GIT_HASH);
    if (fw_ver != 0) {
        if (fw_hash != 0) {
            snprintf(line_fw, sizeof(line_fw), "Cart FW: v%lu.%lu (%07lx)",
                     (unsigned long)(fw_ver >> 8), (unsigned long)(fw_ver & 0xff),
                     (unsigned long)fw_hash);
        } else {
            snprintf(line_fw, sizeof(line_fw), "Cart FW: v%lu.%lu",
                     (unsigned long)(fw_ver >> 8), (unsigned long)(fw_ver & 0xff));
        }
    } else {
        snprintf(line_fw, sizeof(line_fw), "Cart FW: legacy (<1.14)");
    }

    if (hw_caps != 0) {
        const char *cic_reg = ((hw_caps & N64CART_REGION_MASK) == N64CART_REGION_PAL) ? "PAL" : "NTSC";
        if (hw_caps & N64CART_CAP_CIC_AUTO) {
            snprintf(line_board, sizeof(line_board), "Board: N64cart %s (%s Auto)",
                     n64cart_board_name(hw_caps), cic_reg);
        } else {
            snprintf(line_board, sizeof(line_board), "Board: N64cart %s (%s)",
                     n64cart_board_name(hw_caps), cic_reg);
        }
        if (hw_caps & N64CART_CAP_UART) {
            snprintf(line_uart, sizeof(line_uart), "UART: %s%s%s",
                     (hw_caps & N64CART_CAP_UART_QUIET) ? "Quiet" : "Basic",
                     (hw_caps & N64CART_CAP_UART_IRQ) ? ", IRQ" : "",
                     (hw_caps & N64CART_CAP_UART_TX_BUF) ? ", TXBuf" : "");
        } else {
            snprintf(line_uart, sizeof(line_uart), "UART: None");
        }
    } else {
        line_board[0] = '\0';
        line_uart[0] = '\0';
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

    const char *lines[10];
    int line_count = 0;
    lines[line_count++] = line_mgr;
    lines[line_count++] = line_fw;
    if (line_board[0] != '\0') {
        lines[line_count++] = line_board;
    }
    if (line_uart[0] != '\0') {
        lines[line_count++] = line_uart;
    }
    lines[line_count++] = line_tv;
    lines[line_count++] = line_res;
    lines[line_count++] = line_flash;
    lines[line_count++] = line_romfs;
    lines[line_count++] = line_rtc;
    lines[line_count++] = "(c) sashz /pdaXrom.org/ 2022-2026";

    ui_msgbox_lines("System Information", lines, line_count);
}

static void settings_row_cb(int index, char *left_buf, size_t left_size,
                            char *right_buf, size_t right_size,
                            uint32_t *fg_color, void *user_data)
{
    const settings_state_t *st = (const settings_state_t *)user_data;
    const manager_config_t *cfg = config_get();
    *fg_color = UI_COL_TEXT;

    if (index < 0 || index >= st->item_count) {
        return;
    }

    switch (st->items[index]) {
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
    case SET_SCREENSAVER: {
        char ss_buf[16];
        romfs_mgr_safe_copy(left_buf, left_size, "Screensaver");
        snprintf(right_buf, right_size, "< %s >",
                 config_screensaver_label(cfg->screensaver_min, ss_buf, sizeof(ss_buf)));
        break;
    }
    case SET_SCREENSAVER_MODE:
        romfs_mgr_safe_copy(left_buf, left_size, "Saver Mode");
        snprintf(right_buf, right_size, "< %s >",
                 config_screensaver_mode_label(cfg->screensaver_mode));
        if (cfg->screensaver_min == 0) {
            *fg_color = UI_COL_TEXT_DIM;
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
                 (unsigned long)(cfg->autoboot_delay_ms / 1000),
                 (unsigned long)((cfg->autoboot_delay_ms % 1000) / 100));
        break;
    case SET_RTC_TIME:
        romfs_mgr_safe_copy(left_buf, left_size, "Date & Time");
        romfs_mgr_safe_copy(right_buf, right_size, st->rtc_str);
        break;
    case SET_LED_CTRL:
        if (!st->has_rgb_led) {
            romfs_mgr_safe_copy(left_buf, left_size, "Cartridge LED");
            snprintf(right_buf, right_size, "< %s >",
                     (cfg->led_r || cfg->led_g || cfg->led_b) ? "On" : "Off");
        } else {
            romfs_mgr_safe_copy(left_buf, left_size, "LED Brightness");
            if (cfg->led_r == 0 && cfg->led_g == 0 && cfg->led_b == 0) {
                romfs_mgr_safe_copy(right_buf, right_size, "Off");
            } else {
                snprintf(right_buf, right_size, "%u/%u/%u%%",
                         (unsigned)cfg->led_r, (unsigned)cfg->led_g, (unsigned)cfg->led_b);
            }
        }
        break;
    case SET_MOUSE:
        romfs_mgr_safe_copy(left_buf, left_size, "Mouse Settings");
        if (st->has_mouse) {
            romfs_mgr_safe_copy(right_buf, right_size, "Open >");
        } else {
            romfs_mgr_safe_copy(right_buf, right_size, "No Mouse");
            *fg_color = UI_COL_TEXT_DIM;
        }
        break;
    case SET_PROTECT_FILES:
        romfs_mgr_safe_copy(left_buf, left_size, "Protect Files");
        snprintf(right_buf, right_size, "< %s >", cfg->protect_files ? "On" : "Off");
        break;
    case SET_SETTINGS_PIN:
        romfs_mgr_safe_copy(left_buf, left_size, "Settings PIN");
        romfs_mgr_safe_copy(right_buf, right_size, config_has_settings_pin() ? "****" : "Off");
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

static const char *hint_for_item(int item_id, const settings_state_t *st)
{
    switch (item_id) {
    case SET_DEFAULT_SAVE:
        return "Default save for unknown ROMs";
    case SET_RESOLUTION:
        return st->has_expansion ? "Restarts manager on save" : "Requires Expansion Pak for 640";
    case SET_UI_OPACITY:
        return "Hold L/R to accelerate (0-100%)";
    case SET_BACKGROUND:
        return "Pick image in browser or viewer";
    case SET_SCREENSAVER:
        return "Blank display after idle timeout";
    case SET_SCREENSAVER_MODE:
        return "Signal Off sleeps TV; Black keeps sync";
    case SET_AUTOBOOT_ROM:
        return "Set ROM via Start menu in browser";
    case SET_AUTOBOOT_DELAY:
        return "Time to press B to cancel boot";
    case SET_RTC_TIME:
        return "Press A to edit cart RTC clock";
    case SET_LED_CTRL:
        return st->has_rgb_led ? "Press A to adjust R/G/B (0-100%)" : "Toggle cartridge status LED";
    case SET_MOUSE:
        return st->has_mouse ? "Pointer speed and wheel sensitivity" : "Connect N64 mouse to configure";
    case SET_PROTECT_FILES:
        return "Block rename, delete, mkdir & menu edits";
    case SET_SETTINGS_PIN:
        return "PIN lock for Settings & Autoboot cancel";
    case SET_SYSTEM_INFO:
        return "View hardware, flash & firmware";
    default:
        return "";
    }
}

static void settings_mark_item_dirty(const settings_state_t *st, const ui_list_t *list,
                                     int cx, int cy, int cw, int item_id)
{
    for (int i = 0; i < st->item_count; i++) {
        if (st->items[i] == item_id) {
            if (i >= list->top && i < list->top + list->visible_rows) {
                ui_dirty_add(cx, cy + (i - list->top) * SETTINGS_ROW_H, cw, SETTINGS_ROW_H);
            }
            break;
        }
    }
}

void screen_settings_open(void)
{
    if (config_has_settings_pin()) {
        char entered[CONFIG_PIN_LEN + 1];
        if (!ui_pin_input("Settings Locked", "Enter 4-digit PIN", entered, true)) {
            ui_dirty_all();
            return;
        }
        if (strcmp(entered, config_get()->settings_pin) != 0) {
            ui_msgbox_error("Access Denied", "Incorrect PIN!", NULL);
            ui_dirty_all();
            return;
        }
    }

    settings_state_t st;
    st.has_expansion = is_memory_expanded();
    st.has_led = n64cart_has_led();
    st.has_rgb_led = n64cart_has_rgb_led();
    st.has_mouse = mouse_is_connected();
    st.item_count = 0;
    for (int i = 0; i < SET_COUNT; i++) {
        if (i == SET_LED_CTRL && !st.has_led) {
            continue;
        }
        st.items[st.item_count++] = i;
    }
    st.rtc_str[0] = '\0';

    char prev_rtc_str[24] = { 0 };
    bool prev_dirty = config_is_dirty();

    manager_config_t orig_cfg = *config_get();
    bool orig_hires = ui_is_hires();
    bool save_on_exit = true;

    enum { SET_F_EDIT = 1, SET_F_SAVE = 2, SET_F_CANCEL = 3 };
    const ui_footer_btn_t footer_btns[] = {
        { "L/R:Adj", 0, NULL, NULL },
        { "A:Edit", SET_F_EDIT, NULL, NULL },
        { "B:Save", SET_F_SAVE, NULL, NULL },
        { "Z:Cancel", SET_F_CANCEL, NULL, NULL },
    };

    ui_window_t win = {
        .x = 16,
        .y = 14,
        .w = 288,
        .h = 212,
        .title = "Settings",
        .title_right = NULL,
        .footer = NULL,
        .footer_btns = footer_btns,
        .footer_btn_count = 4,
    };

    int cx = ui_window_content_x(&win);
    int cy = ui_window_content_y(&win) + 2;
    int cw = ui_window_content_w(&win);
    int hint_y = win.y + win.h - 29;

    ui_list_t list;
    ui_list_init(&list, st.item_count, 9);

    hint_marquee_t hint_marquee;
    hint_marquee_reset(&hint_marquee, list.selected);

    ui_dirty_all();

    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            ui_dirty_all();
        }

        int fbtn = ui_window_handle_footer_click(&win, &in);
        if (fbtn == SET_F_EDIT) {
            in.pressed.a = 1;
        } else if (fbtn == SET_F_SAVE) {
            in.pressed.b = 1;
        } else if (fbtn == SET_F_CANCEL) {
            in.pressed.z = 1;
        }

        if (in.pressed.z) {
            save_on_exit = false;
            break;
        }
        if (in.pressed.b || in.mouse.right_pressed) {
            save_on_exit = true;
            break;
        }

        int mouse_arrow = 0;
        if (in.mouse.left_pressed) {
            int hit = ui_list_hit_test(&list, cx, cy, cw, SETTINGS_ROW_H, in.mouse.x, in.mouse.y);
            if (hit >= 0) {
                bool was_sel = (hit == list.selected);
                if (ui_list_select_dirty(&list, hit, cx, cy, cw, SETTINGS_ROW_H)) {
                    hint_marquee_reset(&hint_marquee, list.selected);
                    ui_dirty_add(cx, hint_y - 1, cw, 11);
                }
                mouse_arrow = ui_list_hit_test_arrows(&list, hit, cx, cw, in.mouse.x,
                                                      settings_row_cb, &st);
                if (mouse_arrow == 0 && (was_sel || in.mouse.left_dblclick)) {
                    in.pressed.a = 1;
                }
            }
        }

        if (ui_list_handle_input_dirty(&list, &in, cx, cy, cw, SETTINGS_ROW_H)) {
            hint_marquee_reset(&hint_marquee, list.selected);
            ui_dirty_add(cx, hint_y - 1, cw, 11);
        }

        int dir = mouse_arrow;
        if (in.nav_left) {
            dir = -1;
        } else if (in.nav_right) {
            dir = 1;
        }

        int sel_item = (list.selected >= 0 && list.selected < st.item_count)
                       ? st.items[list.selected] : -1;

        const manager_config_t *cfg = config_get();
        if (dir != 0) {
            switch (sel_item) {
            case SET_DEFAULT_SAVE: {
                int cnt = config_save_type_count();
                config_set_default_save((cfg->default_save_idx + dir + cnt) % cnt);
                settings_mark_item_dirty(&st, &list, cx, cy, cw, SET_DEFAULT_SAVE);
                break;
            }
            case SET_RESOLUTION:
                config_set_resolution(cycle_resolution(cfg->resolution, dir, st.has_expansion));
                settings_mark_item_dirty(&st, &list, cx, cy, cw, SET_RESOLUTION);
                break;
            case SET_UI_OPACITY: {
                int step = (mouse_arrow != 0) ? 5 : ui_accel_step(&in);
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
            case SET_SCREENSAVER: {
                int cnt = config_screensaver_preset_count();
                int idx = config_screensaver_preset_index(cfg->screensaver_min);
                int next_idx = (idx + dir + cnt) % cnt;
                config_set_screensaver_min(config_screensaver_preset_min(next_idx));
                ui_screensaver_reset();
                settings_mark_item_dirty(&st, &list, cx, cy, cw, SET_SCREENSAVER);
                settings_mark_item_dirty(&st, &list, cx, cy, cw, SET_SCREENSAVER_MODE);
                break;
            }
            case SET_SCREENSAVER_MODE:
                config_set_screensaver_mode(cfg->screensaver_mode == CONFIG_SS_SIGNAL_OFF
                                            ? CONFIG_SS_BLACK : CONFIG_SS_SIGNAL_OFF);
                settings_mark_item_dirty(&st, &list, cx, cy, cw, SET_SCREENSAVER_MODE);
                break;
            case SET_AUTOBOOT_DELAY: {
                int next = (int)cfg->autoboot_delay_ms + dir * CONFIG_AUTOBOOT_DELAY_STEP_MS;
                if (next < CONFIG_AUTOBOOT_DELAY_MIN_MS) {
                    next = CONFIG_AUTOBOOT_DELAY_MAX_MS;
                } else if (next > CONFIG_AUTOBOOT_DELAY_MAX_MS) {
                    next = CONFIG_AUTOBOOT_DELAY_MIN_MS;
                }
                config_set_autoboot_delay_ms((uint32_t)next);
                settings_mark_item_dirty(&st, &list, cx, cy, cw, SET_AUTOBOOT_DELAY);
                break;
            }
            case SET_LED_CTRL:
                if (!st.has_rgb_led) {
                    bool on = (cfg->led_r || cfg->led_g || cfg->led_b);
                    uint8_t v = on ? 0 : 100;
                    config_set_led_rgb(v, v, v);
                    settings_mark_item_dirty(&st, &list, cx, cy, cw, SET_LED_CTRL);
                }
                break;
            case SET_PROTECT_FILES:
                config_set_protect_files(!cfg->protect_files);
                settings_mark_item_dirty(&st, &list, cx, cy, cw, SET_PROTECT_FILES);
                break;
            default:
                break;
            }
        }

        if (in.pressed.a) {
            cfg = config_get();
            switch (sel_item) {
            case SET_DEFAULT_SAVE: {
                int cnt = config_save_type_count();
                config_set_default_save((cfg->default_save_idx + 1) % cnt);
                settings_mark_item_dirty(&st, &list, cx, cy, cw, SET_DEFAULT_SAVE);
                break;
            }
            case SET_RESOLUTION:
                config_set_resolution(cycle_resolution(cfg->resolution, 1, st.has_expansion));
                settings_mark_item_dirty(&st, &list, cx, cy, cw, SET_RESOLUTION);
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
            case SET_SCREENSAVER: {
                int cnt = config_screensaver_preset_count();
                int idx = config_screensaver_preset_index(cfg->screensaver_min);
                config_set_screensaver_min(config_screensaver_preset_min((idx + 1) % cnt));
                ui_screensaver_reset();
                settings_mark_item_dirty(&st, &list, cx, cy, cw, SET_SCREENSAVER);
                settings_mark_item_dirty(&st, &list, cx, cy, cw, SET_SCREENSAVER_MODE);
                break;
            }
            case SET_SCREENSAVER_MODE:
                config_set_screensaver_mode(cfg->screensaver_mode == CONFIG_SS_SIGNAL_OFF
                                            ? CONFIG_SS_BLACK : CONFIG_SS_SIGNAL_OFF);
                settings_mark_item_dirty(&st, &list, cx, cy, cw, SET_SCREENSAVER_MODE);
                break;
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
                settings_mark_item_dirty(&st, &list, cx, cy, cw, SET_AUTOBOOT_DELAY);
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
            case SET_LED_CTRL:
                if (!st.has_rgb_led) {
                    bool on = (cfg->led_r || cfg->led_g || cfg->led_b);
                    uint8_t v = on ? 0 : 100;
                    config_set_led_rgb(v, v, v);
                    settings_mark_item_dirty(&st, &list, cx, cy, cw, SET_LED_CTRL);
                } else {
                    uint8_t r = cfg->led_r;
                    uint8_t g = cfg->led_g;
                    uint8_t b = cfg->led_b;
                    if (ui_rgb_edit("LED Brightness (RGB)", &r, &g, &b, led_preview_cb, NULL)) {
                        config_set_led_rgb(r, g, b);
                    }
                    ui_dirty_all();
                }
                break;
            case SET_MOUSE:
                if (st.has_mouse) {
                    open_mouse_settings_submenu();
                    ui_dirty_all();
                }
                break;
            case SET_PROTECT_FILES:
                config_set_protect_files(!cfg->protect_files);
                settings_mark_item_dirty(&st, &list, cx, cy, cw, SET_PROTECT_FILES);
                break;
            case SET_SETTINGS_PIN:
                if (!config_has_settings_pin()) {
                    char new_pin[CONFIG_PIN_LEN + 1];
                    if (ui_pin_input("Set Settings PIN", "Choose 4-digit PIN", new_pin, false)) {
                        config_set_settings_pin(new_pin);
                    }
                    ui_dirty_all();
                } else {
                    static const char *const items[] = {
                        "Change PIN",
                        "Disable PIN",
                        "Cancel",
                    };
                    int sel = ui_popup_run("Settings PIN", items, 3);
                    if (sel == 0) {
                        char new_pin[CONFIG_PIN_LEN + 1];
                        if (ui_pin_input("Change Settings PIN", "Choose new 4-digit PIN", new_pin, false)) {
                            config_set_settings_pin(new_pin);
                        }
                    } else if (sel == 1) {
                        config_set_settings_pin("");
                    }
                    ui_dirty_all();
                }
                break;
            case SET_SYSTEM_INFO:
                show_system_info();
                ui_dirty_all();
                break;
            }
        }

        /* Live hot-plug tracking for Mouse Settings item */
        bool now_mouse = mouse_is_connected();
        if (now_mouse != st.has_mouse) {
            st.has_mouse = now_mouse;
            settings_mark_item_dirty(&st, &list, cx, cy, cw, SET_MOUSE);
            if (sel_item == SET_MOUSE) {
                hint_marquee_reset(&hint_marquee, list.selected);
                ui_dirty_add(cx, hint_y - 1, cw, 11);
            }
        }

        /* Tick live RTC row once per second */
        rtc_tm_t now;
        rtc_get_tm(&now);
        snprintf(st.rtc_str, sizeof(st.rtc_str), "%02d:%02d:%02d", now.hour, now.min, now.sec);
        if (strcmp(st.rtc_str, prev_rtc_str) != 0) {
            romfs_mgr_safe_copy(prev_rtc_str, sizeof(prev_rtc_str), st.rtc_str);
            settings_mark_item_dirty(&st, &list, cx, cy, cw, SET_RTC_TIME);
        }

        bool cur_dirty = config_is_dirty();
        win.title_right = cur_dirty ? "*Modified" : NULL;
        if (cur_dirty != prev_dirty) {
            prev_dirty = cur_dirty;
            ui_dirty_add(win.x + win.w - 96, win.y + 1, 95, 16);
        }

        const char *hint_str = hint_for_item(sel_item, &st);
        hint_marquee_step(&hint_marquee, list.selected, hint_str, cx, hint_y, cw);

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
                    int hint_w = (int)strlen(hint_str) * UI_FONT_W;
                    if (hint_w > cw) {
                        ui_draw_text_clipped(frame.disp, cx, hint_y, cw, UI_FONT_H + 2,
                                             -hint_marquee.px, hint_str, UI_COL_TEXT_DIM);
                    } else {
                        ui_draw_text_centered(frame.disp, cx, cw, hint_y, hint_str, UI_COL_TEXT_DIM);
                    }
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
