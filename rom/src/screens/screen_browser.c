/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <libdragon.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>

#include "../../../fw/romfs/romfs.h"

#include "syslog.h"
#include "core/config.h"
#include "core/rom_db.h"
#include "core/romfs_mgr.h"
#include "core/rom_loader.h"
#include "core/rtc_util.h"
#include "screens/screen_browser.h"
#include "screens/screen_cpak.h"
#include "screens/screen_rom_opts.h"
#include "screens/screen_settings.h"
#include "screens/screen_viewer.h"
#include "ui/ui_core.h"
#include "ui/ui_input.h"
#include "ui/ui_list.h"
#include "ui/ui_msgbox.h"
#include "ui/ui_popup.h"
#include "ui/ui_textbox.h"
#include "ui/ui_theme.h"
#include "ui/ui_window.h"

#define BROWSER_VISIBLE_ROWS  12
#define BROWSER_ROW_H         12
#define TEXT_VIEW_MAX_BYTES   16384

static void loader_status_cb(const char *message, void *user_data)
{
    (void)user_data;
    ui_msgbox_status_show("Loading ROM", message);
}

static void browser_row_cb(int index, char *left_buf, size_t left_size,
                           char *right_buf, size_t right_size,
                           uint32_t *fg_color, void *user_data)
{
    (void)user_data;
    const file_entry_t *e = romfs_mgr_file_at(index);
    if (!e) {
        return;
    }

    const manager_config_t *cfg = config_get();

    if (e->is_parent) {
        romfs_mgr_safe_copy(left_buf, left_size, "..");
        romfs_mgr_safe_copy(right_buf, right_size, "<UP>");
        *fg_color = UI_COL_TEXT_ACCENT;
        return;
    }

    if (e->is_dir) {
        snprintf(left_buf, left_size, "%s/", e->name);
        romfs_mgr_safe_copy(right_buf, right_size, "<DIR>");
        *fg_color = UI_COL_TEXT_DIR;
        return;
    }

    bool is_autoboot = (cfg->autoboot[0] != '\0' && strcmp(cfg->autoboot, e->path) == 0);
    if (is_autoboot) {
        snprintf(left_buf, left_size, "* %s", e->name);
    } else {
        romfs_mgr_safe_copy(left_buf, left_size, e->name);
    }

    romfs_mgr_human_size((double)e->size, right_buf, right_size);

    if (e->kind == FILE_KIND_IMAGE) {
        *fg_color = UI_COL_TEXT_IMG;
    } else if (e->kind == FILE_KIND_TEXT) {
        *fg_color = UI_COL_TEXT_DOC;
    } else if (e->kind == FILE_KIND_MPK) {
        *fg_color = UI_COL_TEXT_MPK;
    } else if (is_autoboot) {
        *fg_color = UI_COL_TEXT_ACCENT;
    } else if (e->kind == FILE_KIND_OTHER) {
        *fg_color = UI_COL_TEXT_DIM;
    } else {
        *fg_color = UI_COL_TEXT;
    }
}

static void show_file_info(const file_entry_t *e)
{
    if (!e || e->is_parent) {
        return;
    }

    char size_str[24];
    char line_name[ROMFS_MAX_NAME_LEN + 8];
    char line_path[ROMFS_MGR_PATH_MAX + 8];
    char line_type[48];
    char line_size[64];
    char line_extra1[64] = { 0 };
    char line_extra2[64] = { 0 };
    char line_extra3[64] = { 0 };

    const char *kind_str = "File";
    switch (e->kind) {
    case FILE_KIND_DIR:     kind_str = "Directory"; break;
    case FILE_KIND_N64_ROM: kind_str = "N64 ROM"; break;
    case FILE_KIND_EMU_ROM: kind_str = "Emulator ROM"; break;
    case FILE_KIND_MPK:     kind_str = "Controller Pak (.mpk)"; break;
    case FILE_KIND_IMAGE:   kind_str = "Image"; break;
    case FILE_KIND_TEXT:    kind_str = "Text File"; break;
    default:                kind_str = "Data File"; break;
    }

    snprintf(line_name, sizeof(line_name), "Name: %s", e->name);
    snprintf(line_path, sizeof(line_path), "Path: %s", e->path);
    snprintf(line_type, sizeof(line_type), "Type: %s", kind_str);
    if (e->is_dir) {
        snprintf(line_size, sizeof(line_size), "Size: <DIR>");
    } else {
        romfs_mgr_human_size((double)e->size, size_str, sizeof(size_str));
        snprintf(line_size, sizeof(line_size), "Size: %s (%lu B)", size_str, (unsigned long)e->size);
    }

    const char *lines[7];
    int count = 0;
    lines[count++] = line_name;
    lines[count++] = line_path;
    lines[count++] = line_type;
    lines[count++] = line_size;

    if (e->kind == FILE_KIND_N64_ROM) {
        rom_info_t ri;
        rom_opt_t ro;
        bool has_opt = config_get_rom_opt(e->path, &ro);
        if (rom_loader_inspect(e->path, &ri)) {
            const char *fmt_str = "Invalid header!";
            switch (ri.format) {
            case ROM_FORMAT_Z64: fmt_str = ".z64 (Big-Endian)"; break;
            case ROM_FORMAT_V64: fmt_str = ".v64 (Byte-Swapped!)"; break;
            case ROM_FORMAT_N64: fmt_str = ".n64 (Little-Endian!)"; break;
            default: break;
            }
            snprintf(line_extra1, sizeof(line_extra1), "Format: %s", fmt_str);
            lines[count++] = line_extra1;

            if (ri.format == ROM_FORMAT_Z64) {
                char save_desc[32];
                if (has_opt && ro.save_type != CONFIG_ROM_SAVE_AUTO) {
                    snprintf(save_desc, sizeof(save_desc), "%s (Custom)",
                             config_save_code_label(ro.save_type));
                } else {
                    romfs_mgr_safe_copy(save_desc, sizeof(save_desc),
                                        ri.detected ? rom_db_save_name(ri.save_type)
                                                    : "Unknown (Default)");
                }
                if (ri.game_id[0] != '\0') {
                    snprintf(line_extra2, sizeof(line_extra2), "ID:%s r%u  %s",
                             ri.game_id, (unsigned)ri.revision, save_desc);
                } else {
                    snprintf(line_extra2, sizeof(line_extra2), "Save: %s", save_desc);
                }
                lines[count++] = line_extra2;
            }
        }
        if (has_opt && ro.tv_mode != CONFIG_TV_AUTO) {
            snprintf(line_extra3, sizeof(line_extra3), "TV Mode: %s (Custom)",
                     config_tv_mode_label((config_tv_mode_t)ro.tv_mode));
            lines[count++] = line_extra3;
        }
    } else if (e->kind == FILE_KIND_MPK) {
        if (e->size >= 32768 && (e->size % 32768) == 0) {
            unsigned banks = (unsigned)(e->size / 32768);
            snprintf(line_extra1, sizeof(line_extra1), "Banks: %u (%u KB)", banks, banks * 32);
        } else {
            snprintf(line_extra1, sizeof(line_extra1), "Banks: Invalid size");
        }
        lines[count++] = line_extra1;
    }

    ui_msgbox_lines("File Info", lines, count);
}

static void view_text_file(const file_entry_t *e)
{
    if (!e || e->is_dir || e->is_parent) {
        return;
    }

    romfs_file file;
    uint32_t err = romfs_open_path(e->path, &file, NULL);
    if (err != ROMFS_NOERR) {
        ui_msgbox_error("Open Failed", romfs_strerror(err), e->name);
        return;
    }

    uint32_t total = file.entry.size;
    if (total == 0) {
        romfs_close_file(&file);
        ui_textbox_show_plain(e->name, "(empty file)");
        return;
    }

    bool truncated = total > TEXT_VIEW_MAX_BYTES;
    uint32_t to_read = truncated ? TEXT_VIEW_MAX_BYTES : total;
    char *buf = malloc((size_t)to_read + 64);
    if (!buf) {
        romfs_close_file(&file);
        ui_msgbox_error("Text Viewer", "Not enough memory to open file", e->name);
        return;
    }

    uint32_t got = romfs_read_file(buf, to_read, &file);
    romfs_close_file(&file);

    for (uint32_t i = 0; i < got; i++) {
        if (buf[i] == '\0') {
            buf[i] = ' ';
        }
    }
    buf[got] = '\0';

    if (truncated) {
        snprintf(buf + got, 64, "\n\n[... truncated at %u KB ...]",
                 (unsigned)(TEXT_VIEW_MAX_BYTES / 1024));
    }

    ui_textbox_show_plain(e->name, buf);
    free(buf);
}

static void launch_selected_file(const file_entry_t *e, ui_list_t *list)
{
    if (!e) {
        return;
    }

    if (e->is_parent) {
        if (romfs_mgr_leave_dir()) {
            romfs_mgr_refresh();
            ui_list_set_count(list, romfs_mgr_file_count());
            ui_list_select(list, 0);
        }
        return;
    }

    if (e->is_dir) {
        if (romfs_mgr_enter_dir(e->name)) {
            romfs_mgr_refresh();
            ui_list_set_count(list, romfs_mgr_file_count());
            ui_list_select(list, 0);
        }
        return;
    }

    if (e->kind == FILE_KIND_IMAGE) {
        screen_viewer_open(e->path);
        romfs_mgr_refresh();
        ui_list_set_count(list, romfs_mgr_file_count());
        return;
    }

    if (e->kind == FILE_KIND_TEXT) {
        view_text_file(e);
        return;
    }

    if (e->kind == FILE_KIND_MPK) {
        screen_cpak_restore_file(e->path);
        return;
    }

    if (e->kind == FILE_KIND_N64_ROM || e->kind == FILE_KIND_EMU_ROM) {
        ui_msgbox_status_show("Loading ROM", e->name);
        const char *err = rom_loader_launch(e->path, loader_status_cb, NULL);
        if (err) {
            ui_msgbox_error("Launch Failed", err, e->name);
        }
        return;
    }

    show_file_info(e);
}

static void save_config_with_status(void)
{
    if (!config_is_dirty()) {
        return;
    }
    ui_msgbox_status_show("Settings", "Saving /n64cart.cfg...");
    if (!config_save()) {
        ui_msgbox_error("Config Error", "Failed to save /n64cart.cfg", NULL);
    }
}

enum {
    ACT_OPEN = 1,
    ACT_ROM_OPTS,
    ACT_VIEW_TEXT,
    ACT_RESTORE_MPK,
    ACT_SET_BG,
    ACT_SET_AUTOBOOT,
    ACT_CLEAR_AUTOBOOT,
    ACT_INFO,
    ACT_RENAME,
    ACT_DELETE,
    ACT_NEW_FOLDER,
    ACT_CPAK_MGR,
};

static void open_context_menu(const file_entry_t *e, ui_list_t *list)
{
    const char *labels[12];
    int actions[12];
    int count = 0;

    const manager_config_t *cfg = config_get();
    bool has_entry = (e != NULL && !e->is_parent);
    bool locked = cfg->protect_files;

    if (has_entry) {
        if (e->is_dir) {
            labels[count] = "Open Folder";
            actions[count++] = ACT_OPEN;
        } else if (e->kind == FILE_KIND_IMAGE) {
            labels[count] = "View Image";
            actions[count++] = ACT_OPEN;
            if (!locked) {
                labels[count] = "Set as Background";
                actions[count++] = ACT_SET_BG;
            }
        } else if (e->kind == FILE_KIND_TEXT) {
            labels[count] = "View Text";
            actions[count++] = ACT_VIEW_TEXT;
        } else if (e->kind == FILE_KIND_MPK) {
            if (!locked) {
                labels[count] = "Restore to Pak";
                actions[count++] = ACT_RESTORE_MPK;
            }
        } else if (e->kind == FILE_KIND_N64_ROM || e->kind == FILE_KIND_EMU_ROM) {
            labels[count] = "Run ROM";
            actions[count++] = ACT_OPEN;
            if (!locked) {
                if (e->kind == FILE_KIND_N64_ROM) {
                    labels[count] = "ROM Options...";
                    actions[count++] = ACT_ROM_OPTS;
                }
                if (strcmp(cfg->autoboot, e->path) == 0) {
                    labels[count] = "Clear Autoboot";
                    actions[count++] = ACT_CLEAR_AUTOBOOT;
                } else {
                    labels[count] = "Set as Autoboot";
                    actions[count++] = ACT_SET_AUTOBOOT;
                }
            }
        } else {
            labels[count] = "View as Text";
            actions[count++] = ACT_VIEW_TEXT;
        }

        labels[count] = "File Info";
        actions[count++] = ACT_INFO;

        if (!locked) {
            labels[count] = "Rename";
            actions[count++] = ACT_RENAME;
            labels[count] = e->is_dir ? "Delete Folder" : "Delete File";
            actions[count++] = ACT_DELETE;
        }
    }

    if (!locked) {
        labels[count] = "New Folder";
        actions[count++] = ACT_NEW_FOLDER;
    }

    labels[count] = "Controller Pak...";
    actions[count++] = ACT_CPAK_MGR;

    if (count == 0) {
        return;
    }

    const char *menu_title = has_entry ? e->name : "Folder Actions";
    int pick = ui_popup_run(menu_title, labels, count);
    if (pick < 0 || pick >= count) {
        return;
    }

    switch (actions[pick]) {
    case ACT_OPEN:
        launch_selected_file(e, list);
        break;

    case ACT_ROM_OPTS:
        if (screen_rom_opts_open(e->path)) {
            launch_selected_file(e, list);
        }
        break;

    case ACT_VIEW_TEXT:
        view_text_file(e);
        break;

    case ACT_RESTORE_MPK:
        screen_cpak_restore_file(e->path);
        break;

    case ACT_SET_BG:
        config_set_background(e->path);
        save_config_with_status();
        ui_msgbox_status_show("Background", "Loading wallpaper...");
        ui_bg_reload();
        ui_msgbox_info("Background", "Background updated!", e->name);
        break;

    case ACT_SET_AUTOBOOT:
        config_set_autoboot(e->path);
        save_config_with_status();
        ui_msgbox_info("Autoboot", "Autoboot ROM set to:", e->name);
        break;

    case ACT_CLEAR_AUTOBOOT:
        config_set_autoboot("");
        save_config_with_status();
        ui_msgbox_info("Autoboot", "Autoboot disabled.", NULL);
        break;

    case ACT_INFO:
        show_file_info(e);
        break;

    case ACT_RENAME: {
        char new_name[ROMFS_MAX_NAME_LEN];
        romfs_mgr_safe_copy(new_name, sizeof(new_name), e->name);
        if (ui_input_text("Rename", new_name, sizeof(new_name))) {
            char old_path[ROMFS_MGR_PATH_MAX];
            romfs_mgr_safe_copy(old_path, sizeof(old_path), e->path);

            uint32_t err = romfs_mgr_rename_entry(e, new_name);
            if (err != ROMFS_NOERR) {
                ui_msgbox_error("Rename Failed", romfs_strerror(err), NULL);
            } else {
                char new_rel[ROMFS_MGR_PATH_MAX];
                char new_api[ROMFS_MGR_PATH_MAX];
                romfs_mgr_build_entry_path(new_name, new_rel, sizeof(new_rel));
                romfs_mgr_build_api_path(new_rel, new_api, sizeof(new_api));

                if (strcmp(cfg->autoboot, old_path) == 0) {
                    config_set_autoboot(new_api);
                }
                if (strcmp(cfg->background, old_path) == 0) {
                    config_set_background(new_api);
                }
                config_rename_rom_opt(old_path, new_api);
                save_config_with_status();
                ui_list_set_count(list, romfs_mgr_file_count());
            }
        }
        break;
    }

    case ACT_DELETE: {
        const char *q = e->is_dir ? "Delete this folder?" : "Delete this file?";
        if (ui_msgbox_confirm("Confirm Delete", q, e->name)) {
            char old_path[ROMFS_MGR_PATH_MAX];
            romfs_mgr_safe_copy(old_path, sizeof(old_path), e->path);

            uint32_t err = romfs_mgr_delete_entry(e);
            if (err == ROMFS_ERR_DIR_NOT_EMPTY) {
                ui_msgbox_error("Delete Failed", "Directory is not empty!", NULL);
            } else if (err != ROMFS_NOERR) {
                ui_msgbox_error("Delete Failed", romfs_strerror(err), NULL);
            } else {
                bool bg_affected = false;
                if (strcmp(cfg->autoboot, old_path) == 0) {
                    config_set_autoboot("");
                }
                if (strcmp(cfg->background, old_path) == 0) {
                    config_set_background("");
                    bg_affected = true;
                }
                config_remove_rom_opt(old_path);
                save_config_with_status();
                if (bg_affected) {
                    ui_bg_reload();
                }
                ui_list_set_count(list, romfs_mgr_file_count());
            }
        }
        break;
    }

    case ACT_NEW_FOLDER: {
        char folder_name[ROMFS_MAX_NAME_LEN];
        folder_name[0] = '\0';
        if (ui_input_text("New Folder", folder_name, sizeof(folder_name))) {
            uint32_t err = romfs_mgr_create_dir(folder_name);
            if (err != ROMFS_NOERR) {
                ui_msgbox_error("Create Folder Failed", romfs_strerror(err), NULL);
            } else {
                ui_list_set_count(list, romfs_mgr_file_count());
            }
        }
        break;
    }

    case ACT_CPAK_MGR:
        screen_cpak_open();
        romfs_mgr_refresh();
        ui_list_set_count(list, romfs_mgr_file_count());
        break;
    }
}

static void draw_status_header(display_context_t disp, const ui_window_t *win)
{
    int cx = ui_window_content_x(win);
    int cy = ui_window_content_y(win);
    int cw = ui_window_content_w(win);

    char free_buf[24];
    char free_line[32];
    romfs_mgr_human_size((double)romfs_mgr_free_bytes(), free_buf, sizeof(free_buf));
    snprintf(free_line, sizeof(free_line), "Free:%s", free_buf);

    char path_line[ROMFS_MGR_PATH_MAX + 8];
    const char *cur = romfs_mgr_current_path();
    if (cur[0] == '\0') {
        snprintf(path_line, sizeof(path_line), "Path: /");
    } else {
        snprintf(path_line, sizeof(path_line), "Path: /%s", cur);
    }

    int free_w = (int)strlen(free_line) * UI_FONT_W + 6;
    ui_draw_text_clipped(disp, cx, cy, cw - free_w, UI_FONT_H + 2, 0, path_line, UI_COL_TEXT);
    ui_draw_text_right(disp, cx + cw, cy, free_line, UI_COL_TEXT_DIM);

    const manager_config_t *cfg = config_get();
    char save_line[32];
    snprintf(save_line, sizeof(save_line), "Save:%s", config_save_type_label(cfg->default_save_idx));

    char auto_line[32];
    if (cfg->autoboot[0] != '\0') {
        char short_name[14];
        romfs_mgr_safe_copy(short_name, sizeof(short_name), romfs_mgr_basename(cfg->autoboot));
        snprintf(auto_line, sizeof(auto_line), "Auto:%s", short_name);
    } else {
        snprintf(auto_line, sizeof(auto_line), "Auto:Off");
    }

    ui_draw_text(disp, cx, cy + 11, save_line, UI_COL_TEXT_DIM);
    ui_draw_text_right(disp, cx + cw, cy + 11, auto_line,
                       cfg->autoboot[0] != '\0' ? UI_COL_TEXT_ACCENT : UI_COL_TEXT_DIM);

    ui_draw_box(disp, win->x + 1, cy + 22, win->w - 2, 1, UI_COL_DIVIDER);
}

static void show_controls_help(void)
{
    static const char help_text[] =
        "# File Browser\n"
        "{y}D-Pad U/D{w}  Move selection\n"
        "{y}L / R{w}      Page up / down\n"
        "{y}A{w}          Open folder, run ROM, view image/text\n"
        "{y}B{w}          Go to parent folder\n"
        "{y}Start/C-D{w}  File & folder context menu\n"
        "{y}Z{w}          Open Settings\n"
        "{y}C-Up{w}       Show this Controls Help\n"
        "{y}C-Left{w}     Hide/show UI (view wallpaper)\n"
        "\n"
        "# Context Menu (Start / C-Down)\n"
        "{c}ROM files:{w} Run, ROM Options (Save/TV), Autoboot, File Info, Rename, Delete.\n"
        "{y}MPK files:{w} Restore .mpk backup to Controller Pak.\n"
        "{g}Images:{w}    View Image, Set as Background, File Info, Rename, Delete.\n"
        "{c}Folders:{w}   Open, New Folder, Rename, Delete empty folder.\n"
        "{c}Tools:{w}     Controller Pak manager (notes, backup, fsck, format).\n"
        "\n"
        "# Settings Window (Z)\n"
        "{y}D-Pad L/R{w}  Adjust value directly\n"
        "{y}A{w}          Edit / open sub-dialog\n"
        "{y}B{w}          {g}Save{w} settings & return\n"
        "{y}Z{w}          {r}Cancel{w} & exit without saving\n"
        "\n"
        "# Image Viewer\n"
        "{y}A / Start{w}  Options (Set as Background)\n"
        "{y}C-L / Z{w}    Toggle bottom hint bar\n"
        "{y}B{w}          Return to browser\n"
        "\n"
        "# Autoboot\n"
        "On power-on, hold or press {y}B{w} during countdown to cancel autoboot, or {y}A{w} to launch immediately.\n"
        "{d}Pressing Reset on console always returns to manager after saving game data.{w}\n"
        "\n"
        "# Randnet Keyboard (any port)\n"
        "{y}Arrows / Ctrl+U,D{w} Navigate / Page up, down\n"
        "{y}Enter / Esc, Bksp{w} Open / Back (Cancel)\n"
        "{y}Tab or F2{w}         Context menu (Start)\n"
        "{y}F1 / F10 / F5{w}     Help / Settings / Hide UI\n"
        "{y}A-Z, 0-9 / Home,End{w} Jump in list, type in dialogs\n"
        "\n"
        "# N64 Mouse (any port)\n"
        "{y}Left Click{w}        Select item / drag sliders\n"
        "{y}Double Click{w}      Open folder or launch ROM\n"
        "{y}Right Click{w}       Context menu / Back / Cancel\n"
        "{y}Wheel / Middle{w}    Scroll lists / Settings\n"
        "---\n"
        "{d}Config file: /n64cart.cfg{w}\n";

    ui_textbox_show("Controls & Help", help_text);
}

void screen_browser_run(void)
{
    ui_list_t list;
    ui_list_init(&list, romfs_mgr_file_count(), BROWSER_VISIBLE_ROWS);

    bool hide_ui = false;
    char rtc_hdr[24] = { 0 };
    char prev_rtc_hdr[24] = { 0 };

    ui_window_t win = {
        .x = 16,
        .y = 14,
        .w = 288,
        .h = 212,
        .title = "N64CART MANAGER",
        .title_right = rtc_hdr,
        .footer = "A:Open St:Menu Z:Settings C-U:Help",
    };

    int list_x = ui_window_content_x(&win);
    int list_y = ui_window_content_y(&win) + 25;
    int list_w = ui_window_content_w(&win);

    ui_dirty_all();

    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);

        if (reloaded) {
            ui_list_set_count(&list, romfs_mgr_file_count());
            ui_dirty_all();
        }

        if (hide_ui) {
            if (in.pressed.c_left || in.pressed.b || in.pressed.a || in.pressed.start ||
                    in.mouse.left_pressed || in.mouse.right_pressed) {
                hide_ui = false;
                ui_dirty_all();
            } else if (ui_dirty_is_view_pending()) {
                ui_frame_t frame;
                if (ui_render_begin(&frame)) {
                    ui_draw_bg(frame.disp);
                    ui_render_end(&frame);
                }
            }
            continue;
        }

        /* Update RTC title once per minute */
        rtc_tm_t tm;
        rtc_get_tm(&tm);
        rtc_format_short(&tm, rtc_hdr, sizeof(rtc_hdr));
        if (strcmp(rtc_hdr, prev_rtc_hdr) != 0) {
            romfs_mgr_safe_copy(prev_rtc_hdr, sizeof(prev_rtc_hdr), rtc_hdr);
            ui_dirty_add(win.x + win.w - 140, win.y + 1, 139, 16);
        }

        /* Handle list navigation (marks only 2 rows dirty when not paging!) */
        ui_list_handle_input_dirty(&list, &in, list_x, list_y, list_w, BROWSER_ROW_H);

        /* Mouse click interactions in browser list */
        bool mouse_open_sel = false;
        bool mouse_open_menu = false;
        if (in.mouse.left_pressed) {
            int hit = ui_list_hit_test(&list, list_x, list_y, list_w, BROWSER_ROW_H,
                                       in.mouse.x, in.mouse.y);
            if (hit >= 0) {
                ui_list_select_dirty(&list, hit, list_x, list_y, list_w, BROWSER_ROW_H);
                if (in.mouse.left_dblclick) {
                    mouse_open_sel = true;
                }
            }
        } else if (in.mouse.right_pressed) {
            int hit = ui_list_hit_test(&list, list_x, list_y, list_w, BROWSER_ROW_H,
                                       in.mouse.x, in.mouse.y);
            if (hit >= 0) {
                ui_list_select_dirty(&list, hit, list_x, list_y, list_w, BROWSER_ROW_H);
                mouse_open_menu = true;
            } else if (romfs_mgr_dir_depth() > 0) {
                in.pressed.b = 1;
            }
        } else if (in.mouse.middle_pressed) {
            in.pressed.z = 1;
        }

        /* Keyboard quick navigation: Home, End, and jump-by-first-letter */
        if (list.count > 0) {
            if (in.kbd.key == KBD_KEY_HOME && list.selected != 0) {
                ui_list_select(&list, 0);
                ui_dirty_all();
            } else if (in.kbd.key == KBD_KEY_END && list.selected != list.count - 1) {
                ui_list_select(&list, list.count - 1);
                ui_dirty_all();
            } else if (in.kbd.key == KBD_KEY_CHAR && !in.kbd.repeat) {
                char c = in.kbd.ch;
                if (c >= 'A' && c <= 'Z') {
                    c = (char)(c - 'A' + 'a');
                }
                if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
                    for (int step = 1; step <= list.count; step++) {
                        int idx = (list.selected + step) % list.count;
                        const file_entry_t *fe = romfs_mgr_file_at(idx);
                        if (!fe || fe->name[0] == '\0') {
                            continue;
                        }
                        char f = fe->name[0];
                        if (f >= 'A' && f <= 'Z') {
                            f = (char)(f - 'A' + 'a');
                        }
                        if (f == c) {
                            if (idx != list.selected) {
                                ui_list_select(&list, idx);
                                ui_dirty_all();
                            }
                            break;
                        }
                    }
                }
            }
        }

        /* Advance marquee for selected long filename (marks only 1 row dirty when moving!) */
        ui_list_step_marquee(&list, list_x, list_y, list_w, BROWSER_ROW_H, browser_row_cb, NULL);

        /* Handle actions */
        if (in.pressed.c_left) {
            hide_ui = true;
            ui_dirty_all();
            continue;
        }

        if (in.pressed.c_up) {
            show_controls_help();
            ui_dirty_all();
            continue;
        }

        if (in.pressed.z) {
            screen_settings_open();
            romfs_mgr_refresh();
            ui_list_set_count(&list, romfs_mgr_file_count());
            ui_dirty_all();
            continue;
        }

        if (in.pressed.b && romfs_mgr_dir_depth() > 0) {
            if (romfs_mgr_leave_dir()) {
                romfs_mgr_refresh();
                ui_list_set_count(&list, romfs_mgr_file_count());
                ui_list_select(&list, 0);
                ui_dirty_all();
            }
            continue;
        }

        const file_entry_t *sel = romfs_mgr_file_at(list.selected);

        if (in.pressed.a || mouse_open_sel) {
            launch_selected_file(sel, &list);
            ui_dirty_all();
            continue;
        }

        if (in.pressed.start || in.pressed.c_down || mouse_open_menu) {
            open_context_menu(sel, &list);
            romfs_mgr_refresh();
            ui_list_set_count(&list, romfs_mgr_file_count());
            ui_dirty_all();
            continue;
        }

        /* Render ONLY if something actually changed */
        if (ui_dirty_is_view_pending()) {
            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                if (frame.full_redraw) {
                    ui_window_draw_root(frame.disp, &win);
                    draw_status_header(frame.disp, &win);
                } else if (ui_render_rect_dirty(&frame, win.x + win.w - 140, win.y + 1, 139, 16)) {
                    ui_window_redraw_title_right(frame.disp, &win, 140);
                }

                ui_list_draw_partial(&frame, &win, &list, list_x, list_y, list_w, BROWSER_ROW_H,
                                     browser_row_cb, NULL);
                ui_render_end(&frame);
            }
        }
    }
}
