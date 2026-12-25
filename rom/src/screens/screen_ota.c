/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <errno.h>
#include <libdragon.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "main.h"
#include "n64cart.h"
#include "syslog.h"
#include "core/adapter_ota.h"
#include "core/keyboard.h"
#include "core/romfs_mgr.h"
#include "core/rtc_util.h"
#include "screens/screen_ota.h"
#include "ui/ui_core.h"
#include "ui/ui_list.h"
#include "ui/ui_msgbox.h"
#include "ui/ui_popup.h"
#include "ui/ui_theme.h"
#include "ui/ui_window.h"

#define BPICK_ROW_H         13
#define BPICK_VISIBLE_ROWS  10
#define BPICK_MAX_ITEMS     96

typedef enum {
    BPICK_PARENT = 0,
    BPICK_DIR,
    BPICK_FILE,
} bpick_kind_t;

typedef struct {
    bpick_kind_t kind;
    char name[ROMFS_MAX_NAME_LEN];
    char path[ROMFS_MGR_PATH_MAX];
    size_t size;
} bpick_item_t;

typedef struct {
    char cur_dir[ROMFS_MGR_PATH_MAX];
    bpick_item_t items[BPICK_MAX_ITEMS];
    int count;
} bpick_state_t;

static bpick_state_t g_bpick;

static int bpick_cmp(const void *a, const void *b)
{
    const bpick_item_t *ia = (const bpick_item_t *)a;
    const bpick_item_t *ib = (const bpick_item_t *)b;
    if (ia->kind != ib->kind) {
        return (int)ia->kind - (int)ib->kind;
    }
    return strcasecmp(ia->name, ib->name);
}

static void bpick_join_path(const char *dir, const char *name, char *out, size_t out_size)
{
    if (!dir || dir[0] == '\0' || strcmp(dir, "/") == 0) {
        romfs_mgr_safe_copy(out, out_size, "/");
        romfs_mgr_safe_append(out, out_size, name);
    } else {
        romfs_mgr_safe_copy(out, out_size, dir);
        romfs_mgr_safe_append(out, out_size, "/");
        romfs_mgr_safe_append(out, out_size, name);
    }
}

static void bpick_parent_dir(const char *dir, char *out, size_t out_size)
{
    if (!dir || dir[0] == '\0' || strcmp(dir, "/") == 0) {
        romfs_mgr_safe_copy(out, out_size, "/");
        return;
    }
    romfs_mgr_safe_copy(out, out_size, dir);
    size_t len = strlen(out);
    while (len > 1 && out[len - 1] == '/') {
        out[--len] = '\0';
    }
    char *slash = strrchr(out, '/');
    if (!slash || slash == out) {
        romfs_mgr_safe_copy(out, out_size, "/");
    } else {
        *slash = '\0';
    }
}

static void bpick_scan_dir(bpick_state_t *st)
{
    st->count = 0;

    if (strcmp(st->cur_dir, "/") != 0 && st->count < BPICK_MAX_ITEMS) {
        bpick_item_t *it = &st->items[st->count++];
        memset(it, 0, sizeof(*it));
        it->kind = BPICK_PARENT;
        romfs_mgr_safe_copy(it->name, sizeof(it->name), "..");
    }

    int sort_start = st->count;

    char posix_dir[ROMFS_MGR_PATH_MAX + 8];
    romfs_mgr_build_posix_path(st->cur_dir, posix_dir, sizeof(posix_dir));

    dir_t ent;
    errno = 0;
    int res = dir_findfirst(posix_dir, &ent);
    while (res == 0 && st->count < BPICK_MAX_ITEMS) {
        if (ent.d_name[0] != '\0' && strcmp(ent.d_name, ".") != 0 &&
                strcmp(ent.d_name, "..") != 0) {
            bool is_dir = (ent.d_type == DT_DIR);
            if (is_dir || romfs_mgr_has_ext(ent.d_name, "BIN")) {
                bpick_item_t *it = &st->items[st->count++];
                memset(it, 0, sizeof(*it));
                it->kind = is_dir ? BPICK_DIR : BPICK_FILE;
                romfs_mgr_safe_copy(it->name, sizeof(it->name), ent.d_name);
                bpick_join_path(st->cur_dir, ent.d_name, it->path, sizeof(it->path));
                it->size = is_dir ? 0 : (size_t)ent.d_size;
            }
        }
        res = dir_findnext(posix_dir, &ent);
    }

    if (st->count > sort_start + 1) {
        qsort(&st->items[sort_start], (size_t)(st->count - sort_start),
              sizeof(bpick_item_t), bpick_cmp);
    }
}

static void bpick_row_cb(int index, char *left_buf, size_t left_size,
                         char *right_buf, size_t right_size,
                         uint32_t *fg_color, void *user_data)
{
    const bpick_state_t *st = (const bpick_state_t *)user_data;
    if (index < 0 || index >= st->count) {
        left_buf[0] = '\0';
        right_buf[0] = '\0';
        *fg_color = UI_COL_TEXT;
        return;
    }

    const bpick_item_t *it = &st->items[index];
    right_buf[0] = '\0';
    *fg_color = UI_COL_TEXT;

    switch (it->kind) {
    case BPICK_PARENT:
        romfs_mgr_safe_copy(left_buf, left_size, "..");
        romfs_mgr_safe_copy(right_buf, right_size, "<UP>");
        *fg_color = UI_COL_TEXT_DIR;
        break;
    case BPICK_DIR:
        snprintf(left_buf, left_size, "[%s]", it->name);
        romfs_mgr_safe_copy(right_buf, right_size, "<DIR>");
        *fg_color = UI_COL_TEXT_DIR;
        break;
    case BPICK_FILE:
        romfs_mgr_safe_copy(left_buf, left_size, it->name);
        romfs_mgr_human_size((double)it->size, right_buf, right_size);
        if (it->size >= U2N64_OTA_MIN_IMAGE_SIZE && it->size <= U2N64_OTA_MAX_IMAGE_SIZE) {
            *fg_color = UI_COL_TEXT_ACCENT;
        } else {
            *fg_color = UI_COL_TEXT_DIM;
        }
        break;
    }
}

static bool pick_ota_bin_file(int port, char *out_path, size_t out_size)
{
    if (!out_path || out_size == 0) {
        return false;
    }

    memset(&g_bpick, 0, sizeof(g_bpick));
    romfs_mgr_safe_copy(g_bpick.cur_dir, sizeof(g_bpick.cur_dir), "/");
    bpick_scan_dir(&g_bpick);

    enum { BP_F_SEL = 1, BP_F_UP = 2, BP_F_CANCEL = 3 };
    const ui_footer_btn_t footer_btns[] = {
        { "A:Select", BP_F_SEL, NULL, NULL },
        { "B:Up/Back", BP_F_UP, NULL, NULL },
        { "Z:Cancel", BP_F_CANCEL, NULL, NULL },
    };

    char title[40];
    snprintf(title, sizeof(title), "Select Firmware .bin (P%d)", port + 1);

    ui_window_t win = {
        .x = 12,
        .y = 14,
        .w = 296,
        .h = 212,
        .title = title,
        .title_right = NULL,
        .footer = NULL,
        .footer_btns = footer_btns,
        .footer_btn_count = 3,
    };

    int cx = ui_window_content_x(&win);
    int cy = ui_window_content_y(&win) + 15;
    int cw = ui_window_content_w(&win);
    int hint_y = win.y + win.h - 28;

    ui_list_t list;
    ui_list_init(&list, g_bpick.count, BPICK_VISIBLE_ROWS);

    bool picked = false;
    ui_dirty_all();

    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            bpick_scan_dir(&g_bpick);
            ui_list_set_count(&list, g_bpick.count);
            ui_dirty_all();
        }

        int fbtn = ui_window_handle_footer_click(&win, &in);
        if (fbtn == BP_F_SEL) {
            in.pressed.a = 1;
        } else if (fbtn == BP_F_UP) {
            in.pressed.b = 1;
        } else if (fbtn == BP_F_CANCEL) {
            in.pressed.z = 1;
        }

        if (in.pressed.z) {
            break;
        }

        if (in.pressed.b || in.mouse.right_pressed) {
            if (strcmp(g_bpick.cur_dir, "/") != 0) {
                char parent[ROMFS_MGR_PATH_MAX];
                bpick_parent_dir(g_bpick.cur_dir, parent, sizeof(parent));
                romfs_mgr_safe_copy(g_bpick.cur_dir, sizeof(g_bpick.cur_dir), parent);
                bpick_scan_dir(&g_bpick);
                ui_list_set_count(&list, g_bpick.count);
                ui_list_select(&list, 0);
                ui_dirty_all();
                continue;
            }
            break;
        }

        if (g_bpick.count > 0) {
            if (ui_list_handle_input_dirty(&list, &in, cx, cy, cw, BPICK_ROW_H)) {
                ui_dirty_add(cx, hint_y - 1, cw, 11);
            }

            bool mouse_activate = false;
            if (in.mouse.left_pressed) {
                int hit = ui_list_hit_test(&list, cx, cy, cw, BPICK_ROW_H, in.mouse.x, in.mouse.y);
                if (hit >= 0) {
                    bool was_sel = (hit == list.selected);
                    if (ui_list_select_dirty(&list, hit, cx, cy, cw, BPICK_ROW_H)) {
                        ui_dirty_add(cx, hint_y - 1, cw, 11);
                    }
                    if (was_sel || in.mouse.left_dblclick) {
                        mouse_activate = true;
                    }
                }
            }

            ui_list_step_marquee(&list, cx, cy, cw, BPICK_ROW_H, bpick_row_cb, &g_bpick);

            if ((in.pressed.a || mouse_activate) && list.selected >= 0 && list.selected < g_bpick.count) {
                const bpick_item_t *it = &g_bpick.items[list.selected];
                if (it->kind == BPICK_PARENT) {
                    char parent[ROMFS_MGR_PATH_MAX];
                    bpick_parent_dir(g_bpick.cur_dir, parent, sizeof(parent));
                    romfs_mgr_safe_copy(g_bpick.cur_dir, sizeof(g_bpick.cur_dir), parent);
                    bpick_scan_dir(&g_bpick);
                    ui_list_set_count(&list, g_bpick.count);
                    ui_list_select(&list, 0);
                    ui_dirty_all();
                } else if (it->kind == BPICK_DIR) {
                    romfs_mgr_safe_copy(g_bpick.cur_dir, sizeof(g_bpick.cur_dir), it->path);
                    bpick_scan_dir(&g_bpick);
                    ui_list_set_count(&list, g_bpick.count);
                    ui_list_select(&list, 0);
                    ui_dirty_all();
                } else if (it->kind == BPICK_FILE) {
                    romfs_mgr_safe_copy(out_path, out_size, it->path);
                    picked = true;
                    break;
                }
            }
        }

        if (ui_dirty_is_view_pending()) {
            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                if (frame.full_redraw) {
                    ui_window_draw_root(frame.disp, &win);
                    int hdr_y = ui_window_content_y(&win);
                    char dir_line[ROMFS_MGR_PATH_MAX + 12];
                    snprintf(dir_line, sizeof(dir_line), "Dir: %s", g_bpick.cur_dir);
                    ui_draw_text_clipped(frame.disp, cx, hdr_y, cw, UI_FONT_H + 2, 0,
                                         dir_line, UI_COL_TEXT_DIM);
                    ui_draw_box(frame.disp, win.x + 1, hdr_y + 12, win.w - 2, 1, UI_COL_DIVIDER);
                    ui_draw_box(frame.disp, win.x + 6, hint_y - 4, win.w - 12, 1, UI_COL_DIVIDER);
                }

                if (g_bpick.count > 0) {
                    ui_list_draw_partial(&frame, &win, &list, cx, cy, cw, BPICK_ROW_H,
                                         bpick_row_cb, &g_bpick);
                } else if (frame.full_redraw) {
                    ui_draw_text_centered(frame.disp, cx, cw, cy + 40,
                                          "No .bin firmware files in this folder", UI_COL_TEXT_DIM);
                }

                if (ui_render_rect_dirty(&frame, cx, hint_y - 1, cw, 11)) {
                    const char *hint = "Choose usb2n64_adapter.bin (not .uf2/.elf)";
                    if (g_bpick.count > 0 && list.selected >= 0 && list.selected < g_bpick.count) {
                        if (g_bpick.items[list.selected].kind != BPICK_FILE) {
                            hint = "Open directory";
                        }
                    }
                    if (!frame.full_redraw) {
                        ui_window_clear_rect(frame.disp, &win, cx, hint_y - 1, cw, 11);
                    }
                    ui_draw_text_centered(frame.disp, cx, cw, hint_y, hint, UI_COL_TEXT_DIM);
                }

                ui_render_end(&frame);
            }
        }
    }

    ui_dirty_all();
    return picked;
}

static bool ota_progress_cb(const char *stage, const char *detail,
                            int percent, bool allow_cancel, void *user_data)
{
    (void)user_data;
    ui_msgbox_progress_show("USB2N64 OTA Update", stage, detail, percent);
    if (allow_cancel && ui_msgbox_progress_check_cancel()) {
        return false;
    }
    return true;
}

static bool run_ota_update_for_adapter(const u2n64_adapter_info_t *adapter)
{
    if (!adapter || !adapter->detected) {
        return false;
    }

    if (!(adapter->flags & U2N64_FLAG_OTA_SUPPORTED)) {
        ui_msgbox_error("OTA Unsupported", "This adapter does not support OTA.", NULL);
        return false;
    }

    char bin_path[ROMFS_MGR_PATH_MAX];
    if (!pick_ota_bin_file(adapter->port, bin_path, sizeof(bin_path))) {
        return false;
    }

    uint32_t max_bytes = (adapter->max_image_kb > 0)
                         ? ((uint32_t)adapter->max_image_kb * 1024u)
                         : U2N64_OTA_MAX_IMAGE_SIZE;

    ui_msgbox_status_show("USB2N64 OTA Update", "Validating firmware .bin...");

    u2n64_ota_image_info_t img;
    char err[64];
    if (!u2n64_ota_inspect_file(bin_path, max_bytes, &img, err, sizeof(err))) {
        ui_msgbox_error("Invalid Firmware", err, romfs_mgr_basename(bin_path));
        return false;
    }

    char old_ver[32];
    char size_str[20];
    char confirm_l1[64];
    char confirm_l2[64];
    u2n64_ota_format_version(adapter, old_ver, sizeof(old_ver));
    romfs_mgr_human_size((double)img.size, size_str, sizeof(size_str));
    snprintf(confirm_l1, sizeof(confirm_l1), "Port %d (%s) <- %s",
             adapter->port + 1, old_ver, romfs_mgr_basename(bin_path));
    snprintf(confirm_l2, sizeof(confirm_l2), "%s  CRC:%08lX  Do NOT power off!",
             size_str, (unsigned long)img.crc32);

    if (!ui_msgbox_confirm("Flash Adapter Firmware?", confirm_l1, confirm_l2)) {
        return false;
    }

    u2n64_adapter_info_t after_info;
    bool cancelled = false;
    if (!u2n64_ota_flash_file(adapter->port, bin_path, &img,
                              ota_progress_cb, NULL,
                              &after_info, &cancelled, err, sizeof(err))) {
        if (cancelled) {
            ui_msgbox_info("OTA Cancelled", "Update aborted before commit.",
                           "Adapter firmware was not changed.");
        } else {
            ui_msgbox_error("OTA Failed", err, "Active firmware left intact (if pre-commit).");
        }
        return false;
    }

    char new_ver[32];
    char done_l1[64];
    char done_l2[72];
    u2n64_ota_format_version(&after_info, new_ver, sizeof(new_ver));
    snprintf(done_l1, sizeof(done_l1), "Port %d updated successfully!", adapter->port + 1);
    snprintf(done_l2, sizeof(done_l2), "%s -> %s", old_ver, new_ver);
    ui_msgbox_info("USB2N64 OTA Complete", done_l1, done_l2);
    return true;
}

static int select_ota_adapter(const u2n64_adapter_info_t adapters[U2N64_OTA_PORT_COUNT])
{
    int ports[U2N64_OTA_PORT_COUNT];
    char labels_buf[U2N64_OTA_PORT_COUNT][48];
    const char *labels[U2N64_OTA_PORT_COUNT];
    int count = 0;

    for (int p = 0; p < U2N64_OTA_PORT_COUNT; p++) {
        if (adapters[p].detected && (adapters[p].flags & U2N64_FLAG_OTA_SUPPORTED)) {
            char ver[32];
            u2n64_ota_format_version(&adapters[p], ver, sizeof(ver));
            snprintf(labels_buf[count], sizeof(labels_buf[count]), "Port %d: %s", p + 1, ver);
            labels[count] = labels_buf[count];
            ports[count] = p;
            count++;
        }
    }

    if (count == 0) {
        return -1;
    }
    if (count == 1) {
        return ports[0];
    }

    int pick = ui_popup_run("Select USB2N64 Adapter", labels, count);
    if (pick < 0 || pick >= count) {
        return -1;
    }
    return ports[pick];
}

void screen_sysinfo_open(void)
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

    const char *sys_lines[10];
    int sys_count = 0;
    sys_lines[sys_count++] = line_mgr;
    sys_lines[sys_count++] = line_fw;
    if (line_board[0] != '\0') {
        sys_lines[sys_count++] = line_board;
    }
    if (line_uart[0] != '\0') {
        sys_lines[sys_count++] = line_uart;
    }
    sys_lines[sys_count++] = line_tv;
    sys_lines[sys_count++] = line_res;
    sys_lines[sys_count++] = line_flash;
    sys_lines[sys_count++] = line_romfs;
    sys_lines[sys_count++] = line_rtc;

    u2n64_adapter_info_t adapters[U2N64_OTA_PORT_COUNT];
    u2n64_ota_probe_all(adapters);

    enum { SI_F_OTA = 1, SI_F_REFRESH = 2, SI_F_CLOSE = 3 };
    const ui_footer_btn_t btns_with_ota[] = {
        { "A:Update OTA", SI_F_OTA, NULL, NULL },
        { "C-U:Refresh", SI_F_REFRESH, NULL, NULL },
        { "B:Close", SI_F_CLOSE, NULL, NULL },
    };
    const ui_footer_btn_t btns_no_ota[] = {
        { "C-U:Refresh", SI_F_REFRESH, NULL, NULL },
        { "B:Close", SI_F_CLOSE, NULL, NULL },
    };

    ui_window_t win = {
        .x = 12,
        .y = 14,
        .w = 296,
        .h = 212,
        .title = "System Information",
        .title_right = NULL,
        .footer = NULL,
        .footer_btns = btns_no_ota,
        .footer_btn_count = 2,
    };

    ui_dirty_all();

    while (1) {
        int ota_count = 0;
        int any_adapter = 0;
        for (int p = 0; p < U2N64_OTA_PORT_COUNT; p++) {
            if (adapters[p].detected) {
                any_adapter++;
                if (adapters[p].flags & U2N64_FLAG_OTA_SUPPORTED) {
                    ota_count++;
                }
            }
        }

        if (ota_count > 0) {
            win.footer_btns = btns_with_ota;
            win.footer_btn_count = 3;
        } else {
            win.footer_btns = btns_no_ota;
            win.footer_btn_count = 2;
        }

        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            romfs_mgr_human_size((double)romfs_mgr_free_bytes(), free_str, sizeof(free_str));
            snprintf(line_romfs, sizeof(line_romfs), "ROMFS Free: %s", free_str);
            u2n64_ota_probe_all(adapters);
            ui_dirty_all();
        }

        int fbtn = ui_window_handle_footer_click(&win, &in);
        if (fbtn == SI_F_OTA) {
            in.pressed.a = 1;
        } else if (fbtn == SI_F_REFRESH) {
            in.pressed.c_up = 1;
        } else if (fbtn == SI_F_CLOSE) {
            in.pressed.b = 1;
        }

        if (in.pressed.b || in.pressed.z || in.mouse.right_pressed) {
            break;
        }

        if (in.pressed.c_up || in.kbd.key == KBD_KEY_F5) {
            rtc_get_tm(&tm);
            rtc_format_full(&tm, rtc_buf, sizeof(rtc_buf));
            snprintf(line_rtc, sizeof(line_rtc), "RTC: %s", rtc_buf);
            u2n64_ota_probe_all(adapters);
            ui_dirty_all();
            continue;
        }

        if (in.pressed.a && ota_count > 0) {
            int target_port = select_ota_adapter(adapters);
            if (target_port >= 0 && target_port < U2N64_OTA_PORT_COUNT) {
                run_ota_update_for_adapter(&adapters[target_port]);
                u2n64_ota_probe_all(adapters);
            }
            ui_dirty_all();
            continue;
        }

        if (ui_dirty_is_view_pending()) {
            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                if (frame.full_redraw) {
                    ui_window_draw_root(frame.disp, &win);

                    int cx = ui_window_content_x(&win);
                    int cy = ui_window_content_y(&win);
                    int cw = ui_window_content_w(&win);

                    int y = cy + 1;
                    for (int i = 0; i < sys_count; i++) {
                        ui_draw_text_clipped(frame.disp, cx, y, cw, UI_FONT_H + 2, 0,
                                             sys_lines[i], UI_COL_TEXT);
                        y += 10;
                    }

                    y += 2;
                    ui_draw_box(frame.disp, win.x + 6, y, win.w - 12, 1, UI_COL_DIVIDER);
                    y += 4;

                    if (any_adapter == 0) {
                        ui_draw_text_clipped(frame.disp, cx, y, cw, UI_FONT_H + 2, 0,
                                             "USB2N64 Adapters: None detected", UI_COL_TEXT_DIM);
                    } else {
                        for (int p = 0; p < U2N64_OTA_PORT_COUNT; p++) {
                            if (!adapters[p].detected) {
                                continue;
                            }
                            char ver[32];
                            char aline[64];
                            u2n64_ota_format_version(&adapters[p], ver, sizeof(ver));
                            snprintf(aline, sizeof(aline), "Port %d: USB2N64 %s", p + 1, ver);
                            uint32_t col = (adapters[p].flags & U2N64_FLAG_OTA_SUPPORTED)
                                           ? UI_COL_TEXT_OK : UI_COL_TEXT;
                            ui_draw_text_clipped(frame.disp, cx, y, cw, UI_FONT_H + 2, 0,
                                                 aline, col);
                            y += 11;
                        }
                    }

                    int copy_y = win.y + win.h - 27;
                    ui_draw_text_centered(frame.disp, cx, cw, copy_y,
                                          "(c) sashz /pdaXrom.org/ 2022-2026", UI_COL_TEXT_DIM);
                }
                ui_render_end(&frame);
            }
        }
    }

    ui_dirty_all();
}
