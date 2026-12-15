/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <libdragon.h>
#include <stdio.h>
#include <string.h>

#include "core/cheats.h"
#include "core/config.h"
#include "core/keyboard.h"
#include "core/rom_loader.h"
#include "core/romfs_mgr.h"
#include "screens/screen_cheats.h"
#include "screens/screen_editor.h"
#include "ui/ui_core.h"
#include "ui/ui_input.h"
#include "ui/ui_list.h"
#include "ui/ui_msgbox.h"
#include "ui/ui_popup.h"
#include "ui/ui_textbox.h"
#include "ui/ui_theme.h"
#include "ui/ui_window.h"

#define CHEATS_ROW_H        13
#define CHEATS_VISIBLE_ROWS 10
#define CHEATS_ADD_MAX_CODE 16

static cheat_list_t g_cheats;

static void cheats_row_cb(int index, char *left_buf, size_t left_size,
                          char *right_buf, size_t right_size,
                          uint32_t *fg_color, void *user_data)
{
    const cheat_list_t *cl = (const cheat_list_t *)user_data;
    if (index < 0 || index >= cl->entry_count) {
        left_buf[0] = '\0';
        right_buf[0] = '\0';
        *fg_color = UI_COL_TEXT;
        return;
    }

    const cheat_entry_t *e = &cl->entries[index];
    snprintf(left_buf, left_size, "[%c] %s", e->enabled ? 'x' : ' ', e->name);
    snprintf(right_buf, right_size, "%uL", (unsigned)e->line_count);
    *fg_color = e->enabled ? UI_COL_TEXT_OK : UI_COL_TEXT;
}

static void draw_cheats_header(display_context_t disp, const ui_window_t *win,
                               const cheat_list_t *cl)
{
    int cx = ui_window_content_x(win);
    int cy = ui_window_content_y(win);
    int cw = ui_window_content_w(win);

    const char *base = romfs_mgr_basename(cl->rom_path);
    ui_draw_text_clipped(disp, cx, cy, cw, UI_FONT_H + 2, 0, base, UI_COL_TEXT);

    char line2[ROMFS_MGR_PATH_MAX + 32];
    if (cl->file_exists) {
        snprintf(line2, sizeof(line2), "%s (%d cheats)", cl->cheat_path, cl->entry_count);
    } else {
        snprintf(line2, sizeof(line2), "New file: %s", cl->cheat_path);
    }
    ui_draw_text_clipped(disp, cx, cy + 11, cw, UI_FONT_H + 2, 0, line2, UI_COL_TEXT_DIM);
    ui_draw_box(disp, win->x + 1, cy + 22, win->w - 2, 1, UI_COL_DIVIDER);
}

static void format_code_preview(const cheat_list_t *cl, int selected, char *buf, size_t size)
{
    if (cl->entry_count <= 0 || selected < 0 || selected >= cl->entry_count) {
        snprintf(buf, size, "Press C-Dn / Right-Click for Menu");
        return;
    }

    const cheat_entry_t *e = &cl->entries[selected];
    if (e->line_count == 0) {
        buf[0] = '\0';
        return;
    }

    const cheat_code_line_t *c = &cl->lines[e->first_line];
    if (e->line_count == 1) {
        snprintf(buf, size, "Code: %08lX %04X", (unsigned long)c->addr, (unsigned)c->val);
    } else {
        snprintf(buf, size, "Code: %08lX %04X  (+%u more)",
                 (unsigned long)c->addr, (unsigned)c->val, (unsigned)(e->line_count - 1));
    }
}

static void show_cheats_help(void)
{
    static const char help_text[] =
        "# GameShark Cheats\n"
        "{y}D-Pad U/D, L/R{w}   Select / Page up, down\n"
        "{y}A / C-R / Space{w}  Toggle cheat on or off\n"
        "{y}Start{w}            Launch ROM with active cheats\n"
        "{y}C-Dn / Tab / F2{w}  Actions menu (Add, View, Delete, Save)\n"
        "{y}B / Z{w}            Back (prompts to save changes)\n"
        "{y}Left / Right Clk{w} Toggle cheat / Actions menu\n"
        "\n"
        "# Cheat Files (.cht)\n"
        "Searched in order under {c}/cheats/{w}:\n"
        "1. {y}<rom-name>.cht{w}\n"
        "2. {y}<GameID>.cht{w} (e.g. NSME.cht)\n"
        "3. {y}<GameID3>.cht{w} (e.g. NSM.cht)\n"
        "Prefix section with {y}*{w} ({c}[*Name]{w}) to auto-enable on normal {y}A{w} launch.\n"
        "\n"
        "# Supported Codes\n"
        "{y}80/A0, 81/A1{w}  8-bit / 16-bit constant RAM write\n"
        "{y}D0-D3{w}         8/16-bit equal / not-equal condition\n"
        "{y}5000CCII VVVV{w} Repeater / patch code\n"
        "{y}F0 / F1{w}       Boot-time 8/16-bit write\n"
        "{y}EE / FF{w}       Disable Expansion Pak / Engine addr\n"
        "{d}Requires official Nintendo IPL3 (CIC 6101-6106).{w}\n";

    ui_textbox_show("Cheats Help", help_text);
}

static void show_cheat_codes_viewer(const cheat_list_t *cl, int index)
{
    if (index < 0 || index >= cl->entry_count) {
        return;
    }

    const cheat_entry_t *e = &cl->entries[index];
    static char view_buf[2048];
    size_t pos = 0;

    pos += (size_t)snprintf(view_buf + pos, sizeof(view_buf) - pos,
                            "Status: %s\nLines:  %u\n\n",
                            e->enabled ? "Enabled" : "Disabled",
                            (unsigned)e->line_count);

    for (int i = 0; i < (int)e->line_count && pos + 20 < sizeof(view_buf); i++) {
        const cheat_code_line_t *c = &cl->lines[e->first_line + i];
        pos += (size_t)snprintf(view_buf + pos, sizeof(view_buf) - pos,
                                "%08lX %04X\n", (unsigned long)c->addr, (unsigned)c->val);
    }

    ui_textbox_show_plain(e->name, view_buf);
}

static bool add_cheat_interactive(cheat_list_t *cl)
{
    if (cl->entry_count >= CHEATS_MAX_ENTRIES || cl->line_count >= CHEATS_MAX_LINES) {
        ui_msgbox_error("GameShark Cheats", "Cheat list is full!", "Max 64 cheats / 256 lines");
        return false;
    }

    char name[CHEATS_NAME_MAX] = { 0 };
    if (!ui_input_text("New Cheat Name", name, sizeof(name)) || name[0] == '\0') {
        return false;
    }

    cheat_code_line_t codes[CHEATS_ADD_MAX_CODE];
    int count = 0;
    int max_add = CHEATS_MAX_LINES - cl->line_count;
    if (max_add > CHEATS_ADD_MAX_CODE) {
        max_add = CHEATS_ADD_MAX_CODE;
    }

    while (count < max_add) {
        char title[48];
        if (count == 0) {
            snprintf(title, sizeof(title), "Code Line 1 (XXXXXXXX YYYY)");
        } else {
            snprintf(title, sizeof(title), "Code Line %d (empty = done)", count + 1);
        }

        char line[32] = { 0 };
        if (!ui_input_text(title, line, sizeof(line))) {
            break;
        }
        if (line[0] == '\0') {
            if (count > 0) {
                break;
            }
            continue;
        }

        uint32_t addr = 0;
        uint16_t val = 0;
        if (!cheats_parse_code_line(line, &addr, &val)) {
            ui_msgbox_error("Invalid Code", "Expected 8+4 hex digits", "Example: 8033B21D 0063");
            continue;
        }

        codes[count].addr = addr;
        codes[count].val = val;
        count++;

        if (count < max_add) {
            if (!ui_msgbox_confirm("Add Cheat", "Add another code line?", NULL)) {
                break;
            }
        }
    }

    if (count == 0) {
        return false;
    }

    return cheats_add_entry(cl, name, codes, count, true);
}

static bool save_cheats_with_status(cheat_list_t *cl)
{
    if (config_get()->protect_files) {
        ui_msgbox_info("Protected", "Protect Files is enabled in Settings.",
                       "Disable it to save .cht files.");
        return false;
    }

    ui_msgbox_status_show("GameShark Cheats", "Saving cheat file...");
    if (!cheats_save(cl)) {
        ui_msgbox_error("Save Error", "Failed to save cheat file!", cl->cheat_path);
        return false;
    }
    return true;
}

bool screen_cheats_open(const char *rom_path, cheat_list_t *out_list)
{
    if (!rom_path || rom_path[0] == '\0') {
        return false;
    }

    rom_info_t info;
    bool inspected = rom_loader_inspect(rom_path, &info);
    const char *game_id = (inspected && info.format == ROM_FORMAT_Z64) ? info.game_id : "";

    cheats_load_for_rom(rom_path, game_id, &g_cheats);

    bool modified = false;
    bool launch_after = false;

    enum {
        CHT_F_TOGGLE = 1,
        CHT_F_RUN    = 2,
        CHT_F_MENU   = 3,
        CHT_F_BACK   = 4,
    };
    const ui_footer_btn_t footer_btns[] = {
        { "A:Toggle", CHT_F_TOGGLE, NULL, NULL },
        { "Start:Run", CHT_F_RUN, NULL, NULL },
        { "C-Dn:Menu", CHT_F_MENU, NULL, NULL },
        { "B:Back", CHT_F_BACK, NULL, NULL },
    };

    char title_right[24];
    ui_window_t win = {
        .x = 12,
        .y = 14,
        .w = 296,
        .h = 212,
        .title = "GameShark Cheats",
        .title_right = title_right,
        .footer = NULL,
        .footer_btns = footer_btns,
        .footer_btn_count = 4,
    };

    int cx = ui_window_content_x(&win);
    int cy = ui_window_content_y(&win) + 25;
    int cw = ui_window_content_w(&win);
    int hint_y = win.y + win.h - 28;

    ui_list_t list;
    ui_list_init(&list, g_cheats.entry_count, CHEATS_VISIBLE_ROWS);

    int prev_enabled = -1;
    bool prev_mod = false;
    ui_dirty_all();

    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            cheats_load_for_rom(rom_path, game_id, &g_cheats);
            ui_list_set_count(&list, g_cheats.entry_count);
            modified = false;
            prev_enabled = -1;
            ui_dirty_all();
        }

        int fbtn = ui_window_handle_footer_click(&win, &in);
        if (fbtn == CHT_F_TOGGLE) {
            in.pressed.a = 1;
        } else if (fbtn == CHT_F_RUN) {
            in.pressed.start = 1;
        } else if (fbtn == CHT_F_MENU) {
            in.pressed.c_down = 1;
        } else if (fbtn == CHT_F_BACK) {
            in.pressed.b = 1;
        }

        if (in.pressed.b || in.pressed.z) {
            if (modified && !config_get()->protect_files) {
                if (ui_msgbox_confirm("Save Cheats?", "Save changes to .cht file?", g_cheats.cheat_path)) {
                    save_cheats_with_status(&g_cheats);
                }
            }
            break;
        }

        if (in.pressed.start) {
            launch_after = true;
            break;
        }

        if (in.pressed.c_up) {
            show_cheats_help();
            ui_dirty_all();
            continue;
        }

        if (g_cheats.entry_count > 0) {
            if (ui_list_handle_input_dirty(&list, &in, cx, cy, cw, CHEATS_ROW_H)) {
                ui_dirty_add(cx, hint_y - 1, cw, 11);
            }

            bool mouse_toggle = false;
            if (in.mouse.left_pressed) {
                int hit = ui_list_hit_test(&list, cx, cy, cw, CHEATS_ROW_H, in.mouse.x, in.mouse.y);
                if (hit >= 0) {
                    if (ui_list_select_dirty(&list, hit, cx, cy, cw, CHEATS_ROW_H)) {
                        ui_dirty_add(cx, hint_y - 1, cw, 11);
                    }
                    mouse_toggle = true;
                }
            }

            bool kbd_space = (in.kbd.key == KBD_KEY_CHAR && !in.kbd.ctrl && !in.kbd.alt &&
                              !in.kbd.repeat && in.kbd.ch == ' ');
            if (in.pressed.a || in.pressed.c_right || kbd_space || mouse_toggle) {
                if (list.selected >= 0 && list.selected < g_cheats.entry_count) {
                    g_cheats.entries[list.selected].enabled = !g_cheats.entries[list.selected].enabled;
                    modified = true;
                    int vis_row = list.selected - list.top;
                    if (vis_row >= 0 && vis_row < list.visible_rows) {
                        ui_dirty_add(cx, cy + vis_row * CHEATS_ROW_H, cw, CHEATS_ROW_H);
                    }
                }
            }

            ui_list_step_marquee(&list, cx, cy, cw, CHEATS_ROW_H, cheats_row_cb, &g_cheats);
        }

        bool open_menu = in.pressed.c_down || in.mouse.right_pressed ||
                         in.kbd.key == KBD_KEY_TAB || in.kbd.key == KBD_KEY_F2;
        if (open_menu) {
            enum {
                ACT_ADD = 0,
                ACT_VIEW,
                ACT_DELETE,
                ACT_ALL_ON,
                ACT_ALL_OFF,
                ACT_SAVE,
                ACT_EDIT_FILE,
                ACT_RUN,
            };
            const char *items[8];
            int acts[8];
            int item_count = 0;
            bool prot = config_get()->protect_files;

            items[item_count] = "Add Cheat...";
            acts[item_count++] = ACT_ADD;

            if (g_cheats.entry_count > 0) {
                items[item_count] = "View Codes";
                acts[item_count++] = ACT_VIEW;

                if (!prot) {
                    items[item_count] = "Delete Cheat";
                    acts[item_count++] = ACT_DELETE;
                }

                items[item_count] = "Enable All";
                acts[item_count++] = ACT_ALL_ON;

                items[item_count] = "Disable All";
                acts[item_count++] = ACT_ALL_OFF;
            }

            if (!prot && (g_cheats.entry_count > 0 || g_cheats.file_exists)) {
                items[item_count] = "Save Defaults";
                acts[item_count++] = ACT_SAVE;
            }

            if (!prot && keyboard_is_connected()) {
                items[item_count] = "Edit .cht File";
                acts[item_count++] = ACT_EDIT_FILE;
            }

            items[item_count] = "Run ROM Now";
            acts[item_count++] = ACT_RUN;

            int choice = ui_popup_run("Cheat Actions", items, item_count);
            if (choice >= 0 && choice < item_count) {
                switch (acts[choice]) {
                case ACT_ADD:
                    if (add_cheat_interactive(&g_cheats)) {
                        modified = true;
                        ui_list_set_count(&list, g_cheats.entry_count);
                        ui_list_select(&list, g_cheats.entry_count - 1);
                    }
                    break;
                case ACT_VIEW:
                    show_cheat_codes_viewer(&g_cheats, list.selected);
                    break;
                case ACT_DELETE:
                    if (list.selected >= 0 && list.selected < g_cheats.entry_count &&
                        ui_msgbox_confirm("Delete Cheat", "Remove this cheat?",
                                          g_cheats.entries[list.selected].name)) {
                        cheats_delete_entry(&g_cheats, list.selected);
                        modified = true;
                        ui_list_set_count(&list, g_cheats.entry_count);
                    }
                    break;
                case ACT_ALL_ON:
                    for (int i = 0; i < g_cheats.entry_count; i++) {
                        g_cheats.entries[i].enabled = true;
                    }
                    modified = true;
                    break;
                case ACT_ALL_OFF:
                    for (int i = 0; i < g_cheats.entry_count; i++) {
                        g_cheats.entries[i].enabled = false;
                    }
                    modified = true;
                    break;
                case ACT_SAVE:
                    if (save_cheats_with_status(&g_cheats)) {
                        modified = false;
                    }
                    break;
                case ACT_EDIT_FILE: {
                    if (modified && g_cheats.entry_count > 0) {
                        save_cheats_with_status(&g_cheats);
                    }
                    if (!g_cheats.file_exists) {
                        romfs_mgr_ensure_parent_dir(g_cheats.cheat_path);
                    }
                    char api_path[ROMFS_MGR_PATH_MAX];
                    romfs_mgr_build_api_path(g_cheats.cheat_path, api_path, sizeof(api_path));
                    screen_editor_open(api_path, !g_cheats.file_exists);
                    cheats_load_for_rom(rom_path, game_id, &g_cheats);
                    ui_list_set_count(&list, g_cheats.entry_count);
                    modified = false;
                    break;
                }
                case ACT_RUN:
                    launch_after = true;
                    break;
                }
            }

            if (launch_after) {
                break;
            }
            prev_enabled = -1;
            ui_dirty_all();
        }

        int cur_enabled = cheats_count_enabled(&g_cheats);
        if (cur_enabled != prev_enabled || modified != prev_mod) {
            prev_enabled = cur_enabled;
            prev_mod = modified;
            snprintf(title_right, sizeof(title_right), "%s%d active",
                     modified ? "*" : "", cur_enabled);
            ui_dirty_add(win.x + win.w - 96, win.y + 1, 95, 16);
        }

        if (ui_dirty_is_view_pending()) {
            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                if (frame.full_redraw) {
                    ui_window_draw_root(frame.disp, &win);
                    draw_cheats_header(frame.disp, &win, &g_cheats);
                    ui_draw_box(frame.disp, win.x + 6, hint_y - 4, win.w - 12, 1, UI_COL_DIVIDER);
                } else if (ui_render_rect_dirty(&frame, win.x + win.w - 96, win.y + 1, 95, 16)) {
                    ui_window_redraw_title_right(frame.disp, &win, 96);
                }

                if (g_cheats.entry_count > 0) {
                    ui_list_draw_partial(&frame, &win, &list, cx, cy, cw, CHEATS_ROW_H,
                                         cheats_row_cb, &g_cheats);
                } else if (frame.full_redraw) {
                    ui_draw_text_centered(frame.disp, cx, cw, cy + 36,
                                          "No cheats found for this ROM", UI_COL_TEXT_DIM);
                    ui_draw_text_centered(frame.disp, cx, cw, cy + 52,
                                          "Press C-Dn / Right-Click -> Add Cheat", UI_COL_TEXT_ACCENT);
                }

                if (ui_render_rect_dirty(&frame, cx, hint_y - 1, cw, 11)) {
                    char hint_str[64];
                    format_code_preview(&g_cheats, list.selected, hint_str, sizeof(hint_str));
                    if (!frame.full_redraw) {
                        ui_window_clear_rect(frame.disp, &win, cx, hint_y - 1, cw, 11);
                    }
                    ui_draw_text_centered(frame.disp, cx, cw, hint_y, hint_str, UI_COL_TEXT_DIM);
                }

                ui_render_end(&frame);
            }
        }
    }

    if (launch_after && out_list) {
        *out_list = g_cheats;
    }

    ui_dirty_all();
    return launch_after;
}
