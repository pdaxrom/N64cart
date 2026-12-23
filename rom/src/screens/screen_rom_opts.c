/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <libdragon.h>
#include <stdio.h>
#include <string.h>

#include "core/bootenv.h"
#include "core/cheats.h"
#include "core/config.h"
#include "core/rom_db.h"
#include "core/rom_loader.h"
#include "core/romfs_mgr.h"
#include "screens/screen_bootenv.h"
#include "screens/screen_cheats.h"
#include "screens/screen_rom_opts.h"
#include "ui/ui_core.h"
#include "ui/ui_list.h"
#include "ui/ui_msgbox.h"
#include "ui/ui_theme.h"
#include "ui/ui_window.h"

#define ROM_OPTS_ROW_H 15

enum {
    ROPT_SAVE_TYPE = 0,
    ROPT_SAVE_FILE,
    ROPT_BOOTENV,
    ROPT_TV_MODE,
    ROPT_CHEATS,
    ROPT_RESET,
    ROPT_LAUNCH,
    ROPT_COUNT,
};

/* Ordered cycle list for Save Type override: Auto first, then explicit save codes. */
static const int8_t save_choices[] = {
    CONFIG_ROM_SAVE_AUTO,
    ROM_SAVE_NONE,
    ROM_SAVE_SRAM_256K,
    ROM_SAVE_SRAM_768K,
    ROM_SAVE_SRAM_1M,
    ROM_SAVE_FLASH_1M,
    ROM_SAVE_EEPROM_4K,
    ROM_SAVE_EEPROM_16K,
};

#define SAVE_CHOICE_COUNT ((int)(sizeof(save_choices) / sizeof(save_choices[0])))

typedef struct {
    const char *rom_path;
    rom_info_t rom_info;
    bool inspected;
    int save_idx;
    config_tv_mode_t tv_mode;
    char save_file[CONFIG_PATH_MAX];
    config_bootenv_mode_t bootenv_mode;
    int bootenv_vars;
    int cheat_total;
    int cheat_enabled;
} rom_opts_state_t;

static cheat_list_t g_rom_opts_cheats;

static void refresh_bootenv_summary(rom_opts_state_t *st)
{
    char env_path[ROMFS_MGR_PATH_MAX];
    bootenv_default_env_path(st->rom_path, env_path, sizeof(env_path));
    static bootenv_list_t tmp_env;
    bool exists = false;
    bootenv_load_env_file(env_path, &tmp_env, &exists);
    st->bootenv_vars = tmp_env.count;
}

static bool rom_opts_all_default(const rom_opts_state_t *st)
{
    return st->save_idx == 0 &&
           st->tv_mode == CONFIG_TV_AUTO &&
           st->save_file[0] == '\0' &&
           st->bootenv_mode == CONFIG_BOOTENV_OFF;
}

static void refresh_cheat_summary(rom_opts_state_t *st)
{
    const char *game_id = (st->inspected && st->rom_info.format == ROM_FORMAT_Z64)
                          ? st->rom_info.game_id : NULL;
    cheats_load_for_rom(st->rom_path, game_id, &g_rom_opts_cheats);
    st->cheat_total = g_rom_opts_cheats.entry_count;
    st->cheat_enabled = cheats_count_enabled(&g_rom_opts_cheats);
}

static void rom_opts_status_cb(const char *message, void *user_data)
{
    (void)user_data;
    ui_msgbox_status_show("Loading ROM", message);
}

static int save_code_to_choice_idx(int8_t code)
{
    for (int i = 0; i < SAVE_CHOICE_COUNT; i++) {
        if (save_choices[i] == code) {
            return i;
        }
    }
    return 0;
}

static const char *console_tv_name(void)
{
    switch (get_tv_type()) {
    case TV_PAL:  return "PAL";
    case TV_NTSC: return "NTSC";
    case TV_MPAL: return "M-PAL";
    default:      return "Unknown";
    }
}

static void rom_opts_row_cb(int index, char *left_buf, size_t left_size,
                            char *right_buf, size_t right_size,
                            uint32_t *fg_color, void *user_data)
{
    const rom_opts_state_t *st = (const rom_opts_state_t *)user_data;
    *fg_color = UI_COL_TEXT;

    switch (index) {
    case ROPT_SAVE_TYPE: {
        int8_t code = save_choices[st->save_idx];
        romfs_mgr_safe_copy(left_buf, left_size, "Save Type");
        snprintf(right_buf, right_size, "< %s >", config_save_code_label(code));
        if (code != CONFIG_ROM_SAVE_AUTO) {
            *fg_color = UI_COL_TEXT_ACCENT;
        }
        break;
    }
    case ROPT_SAVE_FILE:
        romfs_mgr_safe_copy(left_buf, left_size, "Save File");
        if (st->save_file[0] != '\0') {
            snprintf(right_buf, right_size, "%s >", romfs_mgr_basename(st->save_file));
            *fg_color = UI_COL_TEXT_ACCENT;
        } else {
            romfs_mgr_safe_copy(right_buf, right_size, "Auto >");
            *fg_color = UI_COL_TEXT_DIM;
        }
        break;
    case ROPT_BOOTENV:
        romfs_mgr_safe_copy(left_buf, left_size, "IP64 Boot Env");
        if (st->bootenv_mode == CONFIG_BOOTENV_OVERRIDE) {
            snprintf(right_buf, right_size, "Env (%d) >", st->bootenv_vars);
            *fg_color = UI_COL_TEXT_OK;
        } else if (st->bootenv_mode == CONFIG_BOOTENV_CLEAR) {
            romfs_mgr_safe_copy(right_buf, right_size, "Clear >");
            *fg_color = UI_COL_TEXT_ACCENT;
        } else {
            romfs_mgr_safe_copy(right_buf, right_size, "Off (.sra) >");
            *fg_color = UI_COL_TEXT_DIM;
        }
        break;
    case ROPT_TV_MODE:
        romfs_mgr_safe_copy(left_buf, left_size, "TV Mode");
        snprintf(right_buf, right_size, "< %s >", config_tv_mode_label(st->tv_mode));
        if (st->tv_mode != CONFIG_TV_AUTO) {
            *fg_color = UI_COL_TEXT_ACCENT;
        }
        break;
    case ROPT_CHEATS:
        romfs_mgr_safe_copy(left_buf, left_size, "GameShark Cheats");
        if (st->cheat_total > 0) {
            snprintf(right_buf, right_size, "%d/%d On >", st->cheat_enabled, st->cheat_total);
            *fg_color = st->cheat_enabled > 0 ? UI_COL_TEXT_ACCENT : UI_COL_TEXT;
        } else {
            romfs_mgr_safe_copy(right_buf, right_size, "None >");
            *fg_color = UI_COL_TEXT_DIM;
        }
        break;
    case ROPT_RESET:
        romfs_mgr_safe_copy(left_buf, left_size, "Reset to Auto");
        romfs_mgr_safe_copy(right_buf, right_size, "Default");
        if (rom_opts_all_default(st)) {
            *fg_color = UI_COL_TEXT_DIM;
        }
        break;
    case ROPT_LAUNCH:
        romfs_mgr_safe_copy(left_buf, left_size, "Run ROM Now");
        romfs_mgr_safe_copy(right_buf, right_size, "Launch >");
        *fg_color = UI_COL_TEXT_OK;
        break;
    }
}

static void draw_rom_opts_header(display_context_t disp, const ui_window_t *win,
                                 const rom_opts_state_t *st)
{
    int cx = ui_window_content_x(win);
    int cy = ui_window_content_y(win);
    int cw = ui_window_content_w(win);

    const char *base = romfs_mgr_basename(st->rom_path);
    ui_draw_text_clipped(disp, cx, cy, cw, UI_FONT_H + 2, 0, base, UI_COL_TEXT);

    char line2[72];
    uint32_t col2 = UI_COL_TEXT_DIM;

    if (!st->inspected) {
        snprintf(line2, sizeof(line2), "Unable to inspect ROM header");
        col2 = UI_COL_TEXT_ERR;
    } else if (st->rom_info.format != ROM_FORMAT_Z64) {
        const char *fmt = "Invalid N64 header!";
        if (st->rom_info.format == ROM_FORMAT_V64) {
            fmt = ".v64 (Byte-Swapped!)";
        } else if (st->rom_info.format == ROM_FORMAT_N64) {
            fmt = ".n64 (Little-Endian!)";
        }
        snprintf(line2, sizeof(line2), "Format: %s", fmt);
        col2 = UI_COL_TEXT_ERR;
    } else if (st->rom_info.detected) {
        if (st->rom_info.game_id[0] != '\0') {
            snprintf(line2, sizeof(line2), "ID:%s r%u  DB: %s",
                     st->rom_info.game_id, (unsigned)st->rom_info.revision,
                     rom_db_save_name(st->rom_info.save_type));
        } else {
            snprintf(line2, sizeof(line2), "Header Save: %s",
                     rom_db_save_name(st->rom_info.save_type));
        }
    } else {
        const char *def_lbl = config_save_type_label(config_get()->default_save_idx);
        if (st->rom_info.game_id[0] != '\0') {
            snprintf(line2, sizeof(line2), "ID:%s r%u  Auto: %s",
                     st->rom_info.game_id, (unsigned)st->rom_info.revision, def_lbl);
        } else {
            snprintf(line2, sizeof(line2), "Unknown ROM  Auto: %s", def_lbl);
        }
    }

    ui_draw_text_clipped(disp, cx, cy + 12, cw, UI_FONT_H + 2, 0, line2, col2);
    ui_draw_box(disp, win->x + 1, cy + 24, win->w - 2, 1, UI_COL_DIVIDER);
}

static void format_hint(int selected, const rom_opts_state_t *st, char *buf, size_t size)
{
    switch (selected) {
    case ROPT_SAVE_TYPE:
        if (st->inspected && st->rom_info.format == ROM_FORMAT_Z64 && st->rom_info.detected) {
            snprintf(buf, size, "Auto: %s", rom_db_save_name(st->rom_info.save_type));
        } else {
            snprintf(buf, size, "Auto: Default (%s)",
                     config_save_type_label(config_get()->default_save_idx));
        }
        break;
    case ROPT_SAVE_FILE:
        if (st->save_file[0] != '\0') {
            snprintf(buf, size, "Assigned: %s", st->save_file);
        } else {
            snprintf(buf, size, "Assign a specific .sra/.fla/.eep save file");
        }
        break;
    case ROPT_BOOTENV:
        snprintf(buf, size, "Edit IP64/IRIX boot vars (L/R: mode, A: editor)");
        break;
    case ROPT_TV_MODE:
        snprintf(buf, size, "Auto: console (%s); force osTvType", console_tv_name());
        break;
    case ROPT_CHEATS:
        snprintf(buf, size, "Toggle, add or edit GameShark codes (.cht)");
        break;
    case ROPT_RESET:
        snprintf(buf, size, "Clear custom overrides for this ROM");
        break;
    case ROPT_LAUNCH:
        snprintf(buf, size, "Save options and start this ROM");
        break;
    default:
        buf[0] = '\0';
        break;
    }
}

static bool commit_rom_opts(const rom_opts_state_t *st, int orig_save_idx, config_tv_mode_t orig_tv,
                            const char *orig_save_file, config_bootenv_mode_t orig_bootenv)
{
    if (st->save_idx == orig_save_idx &&
            st->tv_mode == orig_tv &&
            st->bootenv_mode == orig_bootenv &&
            strcmp(st->save_file, orig_save_file) == 0) {
        return true;
    }

    int8_t new_save = save_choices[st->save_idx];
    if (!config_set_rom_opt(st->rom_path, new_save, st->tv_mode,
                            st->save_file, st->bootenv_mode)) {
        ui_msgbox_error("ROM Options", "Too many ROM overrides!", "Max 32 custom ROMs");
        return false;
    }

    if (config_is_dirty()) {
        ui_msgbox_status_show("ROM Options", "Saving /n64cart.cfg...");
        if (!config_save()) {
            ui_msgbox_error("Config Error", "Failed to save /n64cart.cfg", NULL);
            return false;
        }
    }
    return true;
}

bool screen_rom_opts_open(const char *rom_path)
{
    if (!rom_path || rom_path[0] == '\0') {
        return false;
    }

    rom_opt_t cur;
    config_get_rom_opt(rom_path, &cur);

    rom_opts_state_t st;
    memset(&st, 0, sizeof(st));
    st.rom_path = rom_path;
    st.inspected = rom_loader_inspect(rom_path, &st.rom_info);
    st.save_idx = save_code_to_choice_idx(cur.save_type);
    st.tv_mode = (config_tv_mode_t)cur.tv_mode;
    romfs_mgr_safe_copy(st.save_file, sizeof(st.save_file), cur.save_file);
    st.bootenv_mode = (config_bootenv_mode_t)cur.bootenv_mode;
    refresh_cheat_summary(&st);
    refresh_bootenv_summary(&st);

    int orig_save_idx = st.save_idx;
    config_tv_mode_t orig_tv = st.tv_mode;
    char orig_save_file[CONFIG_PATH_MAX];
    romfs_mgr_safe_copy(orig_save_file, sizeof(orig_save_file), st.save_file);
    config_bootenv_mode_t orig_bootenv = st.bootenv_mode;
    bool prev_mod = false;
    bool save_on_exit = true;
    bool launch_after = false;

    enum { ROPT_F_SEL = 1, ROPT_F_SAVE = 2, ROPT_F_CANCEL = 3 };
    const ui_footer_btn_t footer_btns[] = {
        { "L/R:Adj", 0, NULL, NULL },
        { "A:Sel", ROPT_F_SEL, NULL, NULL },
        { "B:Save", ROPT_F_SAVE, NULL, NULL },
        { "Z:Cancel", ROPT_F_CANCEL, NULL, NULL },
    };

    ui_window_t win = {
        .x = 16,
        .y = 14,
        .w = 288,
        .h = 212,
        .title = "ROM Options",
        .title_right = NULL,
        .footer = NULL,
        .footer_btns = footer_btns,
        .footer_btn_count = 4,
    };

    int cx = ui_window_content_x(&win);
    int cy = ui_window_content_y(&win) + 28;
    int cw = ui_window_content_w(&win);
    int hint_y = win.y + win.h - 29;

    ui_list_t list;
    ui_list_init(&list, ROPT_COUNT, ROPT_COUNT);

    ui_dirty_all();

    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            ui_dirty_all();
        }

        int fbtn = ui_window_handle_footer_click(&win, &in);
        if (fbtn == ROPT_F_SEL) {
            in.pressed.a = 1;
        } else if (fbtn == ROPT_F_SAVE) {
            in.pressed.b = 1;
        } else if (fbtn == ROPT_F_CANCEL) {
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

        if (ui_list_handle_input_dirty(&list, &in, cx, cy, cw, ROM_OPTS_ROW_H)) {
            ui_dirty_add(cx, hint_y - 1, cw, 11);
        }

        int mouse_arrow = 0;
        bool mouse_activate = false;
        if (in.mouse.left_pressed) {
            int hit = ui_list_hit_test(&list, cx, cy, cw, ROM_OPTS_ROW_H, in.mouse.x, in.mouse.y);
            if (hit >= 0) {
                bool was_sel = (hit == list.selected);
                if (ui_list_select_dirty(&list, hit, cx, cy, cw, ROM_OPTS_ROW_H)) {
                    ui_dirty_add(cx, hint_y - 1, cw, 11);
                }
                mouse_arrow = ui_list_hit_test_arrows(&list, hit, cx, cw, in.mouse.x,
                                                      rom_opts_row_cb, &st);
                if (mouse_arrow == 0 && (was_sel || in.mouse.left_dblclick)) {
                    mouse_activate = true;
                }
            }
        }

        int dir = mouse_arrow;
        if (in.nav_left) {
            dir = -1;
        } else if (in.nav_right) {
            dir = 1;
        }

        if (dir != 0) {
            if (list.selected == ROPT_SAVE_TYPE) {
                st.save_idx = (st.save_idx + dir + SAVE_CHOICE_COUNT) % SAVE_CHOICE_COUNT;
                ui_dirty_add(cx, cy + ROPT_SAVE_TYPE * ROM_OPTS_ROW_H, cw, ROM_OPTS_ROW_H);
                ui_dirty_add(cx, cy + ROPT_RESET * ROM_OPTS_ROW_H, cw, ROM_OPTS_ROW_H);
            } else if (list.selected == ROPT_BOOTENV) {
                st.bootenv_mode = (config_bootenv_mode_t)(((int)st.bootenv_mode + dir + 3) % 3);
                if (st.bootenv_mode != CONFIG_BOOTENV_OFF && st.save_idx == 0) {
                    st.save_idx = save_code_to_choice_idx(ROM_SAVE_SRAM_1M);
                    ui_dirty_add(cx, cy + ROPT_SAVE_TYPE * ROM_OPTS_ROW_H, cw, ROM_OPTS_ROW_H);
                }
                ui_dirty_add(cx, cy + ROPT_BOOTENV * ROM_OPTS_ROW_H, cw, ROM_OPTS_ROW_H);
                ui_dirty_add(cx, cy + ROPT_RESET * ROM_OPTS_ROW_H, cw, ROM_OPTS_ROW_H);
            } else if (list.selected == ROPT_TV_MODE) {
                int cnt = config_tv_mode_count();
                st.tv_mode = (config_tv_mode_t)(((int)st.tv_mode + dir + cnt) % cnt);
                ui_dirty_add(cx, cy + ROPT_TV_MODE * ROM_OPTS_ROW_H, cw, ROM_OPTS_ROW_H);
                ui_dirty_add(cx, cy + ROPT_RESET * ROM_OPTS_ROW_H, cw, ROM_OPTS_ROW_H);
            }
        }

        if (in.pressed.a || mouse_activate) {
            if (list.selected == ROPT_SAVE_TYPE) {
                st.save_idx = (st.save_idx + 1) % SAVE_CHOICE_COUNT;
                ui_dirty_add(cx, cy + ROPT_SAVE_TYPE * ROM_OPTS_ROW_H, cw, ROM_OPTS_ROW_H);
                ui_dirty_add(cx, cy + ROPT_RESET * ROM_OPTS_ROW_H, cw, ROM_OPTS_ROW_H);
            } else if (list.selected == ROPT_SAVE_FILE) {
                char picked_save[CONFIG_PATH_MAX];
                if (screen_save_picker_open(st.save_file, picked_save, sizeof(picked_save))) {
                    romfs_mgr_safe_copy(st.save_file, sizeof(st.save_file), picked_save);
                    if (st.save_file[0] != '\0' && st.save_idx == 0) {
                        int inferred = rom_loader_infer_save_type_from_file(st.save_file);
                        if (inferred != ROM_SAVE_NONE) {
                            st.save_idx = save_code_to_choice_idx((int8_t)inferred);
                        }
                    }
                }
                ui_dirty_all();
            } else if (list.selected == ROPT_BOOTENV) {
                screen_bootenv_open_rom(st.rom_path, st.save_file, &st.bootenv_mode);
                refresh_bootenv_summary(&st);
                if (st.bootenv_mode != CONFIG_BOOTENV_OFF && st.save_idx == 0) {
                    st.save_idx = save_code_to_choice_idx(ROM_SAVE_SRAM_1M);
                }
                ui_dirty_all();
            } else if (list.selected == ROPT_TV_MODE) {
                int cnt = config_tv_mode_count();
                st.tv_mode = (config_tv_mode_t)(((int)st.tv_mode + 1) % cnt);
                ui_dirty_add(cx, cy + ROPT_TV_MODE * ROM_OPTS_ROW_H, cw, ROM_OPTS_ROW_H);
                ui_dirty_add(cx, cy + ROPT_RESET * ROM_OPTS_ROW_H, cw, ROM_OPTS_ROW_H);
            } else if (list.selected == ROPT_CHEATS) {
                if (screen_cheats_open(st.rom_path, &g_rom_opts_cheats)) {
                    if (commit_rom_opts(&st, orig_save_idx, orig_tv,
                                        orig_save_file, orig_bootenv)) {
                        orig_save_idx = st.save_idx;
                        orig_tv = st.tv_mode;
                        romfs_mgr_safe_copy(orig_save_file, sizeof(orig_save_file), st.save_file);
                        orig_bootenv = st.bootenv_mode;
                        ui_msgbox_status_show("Loading ROM", romfs_mgr_basename(st.rom_path));
                        const char *err = rom_loader_launch_with_cheats(
                                              st.rom_path, &g_rom_opts_cheats,
                                              rom_opts_status_cb, NULL);
                        if (err) {
                            ui_msgbox_error("Launch Failed", err, romfs_mgr_basename(st.rom_path));
                        }
                    }
                }
                refresh_cheat_summary(&st);
                ui_dirty_all();
            } else if (list.selected == ROPT_RESET) {
                st.save_idx = 0;
                st.tv_mode = CONFIG_TV_AUTO;
                st.save_file[0] = '\0';
                st.bootenv_mode = CONFIG_BOOTENV_OFF;
                ui_dirty_add(cx, cy, cw, ROPT_COUNT * ROM_OPTS_ROW_H);
                ui_dirty_add(cx, hint_y - 1, cw, 11);
            } else if (list.selected == ROPT_LAUNCH) {
                save_on_exit = true;
                launch_after = true;
                break;
            }
        }

        bool cur_mod = (st.save_idx != orig_save_idx) ||
                       (st.tv_mode != orig_tv) ||
                       (st.bootenv_mode != orig_bootenv) ||
                       (strcmp(st.save_file, orig_save_file) != 0);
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
                    draw_rom_opts_header(frame.disp, &win, &st);
                    ui_draw_box(frame.disp, win.x + 6, hint_y - 4, win.w - 12, 1, UI_COL_DIVIDER);
                } else if (ui_render_rect_dirty(&frame, win.x + win.w - 96, win.y + 1, 95, 16)) {
                    ui_window_redraw_title_right(frame.disp, &win, 96);
                }

                ui_list_draw_partial(&frame, &win, &list, cx, cy, cw, ROM_OPTS_ROW_H,
                                     rom_opts_row_cb, &st);

                if (ui_render_rect_dirty(&frame, cx, hint_y - 1, cw, 11)) {
                    char hint_str[64];
                    format_hint(list.selected, &st, hint_str, sizeof(hint_str));
                    if (!frame.full_redraw) {
                        ui_window_clear_rect(frame.disp, &win, cx, hint_y - 1, cw, 11);
                    }
                    ui_draw_text_centered(frame.disp, cx, cw, hint_y, hint_str, UI_COL_TEXT_DIM);
                }

                ui_render_end(&frame);
            }
        }
    }

    if (save_on_exit) {
        if (!commit_rom_opts(&st, orig_save_idx, orig_tv, orig_save_file, orig_bootenv)) {
            launch_after = false;
        }
    }

    ui_dirty_all();
    return launch_after;
}
