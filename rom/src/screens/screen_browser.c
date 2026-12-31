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
#include "core/bootenv.h"
#include "core/config.h"
#include "core/file_ops.h"
#include "core/keyboard.h"
#include "core/rom_db.h"
#include "core/romfs_mgr.h"
#include "core/rom_loader.h"
#include "core/rtc_util.h"
#include "screens/screen_bootenv.h"
#include "screens/screen_browser.h"
#include "screens/screen_cheats.h"
#include "screens/screen_cpak.h"
#include "screens/screen_editor.h"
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

typedef struct {
    uint8_t bits[(ROMFS_MGR_MAX_FILES + 7) / 8];
    int count;
} browser_sel_t;

static void sel_clear(browser_sel_t *s)
{
    memset(s, 0, sizeof(*s));
}

static bool sel_is_marked(const browser_sel_t *s, int idx)
{
    if (!s || idx < 0 || idx >= ROMFS_MGR_MAX_FILES) {
        return false;
    }
    return (s->bits[idx >> 3] & (1 << (idx & 7))) != 0;
}

static void sel_set_marked(browser_sel_t *s, int idx, bool mark)
{
    if (!s || idx < 0 || idx >= ROMFS_MGR_MAX_FILES) {
        return;
    }
    bool cur = sel_is_marked(s, idx);
    if (cur == mark) {
        return;
    }
    if (mark) {
        s->bits[idx >> 3] |= (uint8_t)(1 << (idx & 7));
        s->count++;
    } else {
        s->bits[idx >> 3] &= (uint8_t)~(1 << (idx & 7));
        if (s->count > 0) {
            s->count--;
        }
    }
}

static bool sel_toggle(browser_sel_t *s, int idx)
{
    const file_entry_t *e = romfs_mgr_file_at(idx);
    if (!e || e->is_parent) {
        return false;
    }
    sel_set_marked(s, idx, !sel_is_marked(s, idx));
    return true;
}

static int sel_selectable_count(void)
{
    int total = romfs_mgr_file_count();
    int n = 0;
    for (int i = 0; i < total; i++) {
        const file_entry_t *e = romfs_mgr_file_at(i);
        if (e && !e->is_parent) {
            n++;
        }
    }
    return n;
}

static void sel_select_all(browser_sel_t *s)
{
    sel_clear(s);
    int total = romfs_mgr_file_count();
    for (int i = 0; i < total && i < ROMFS_MGR_MAX_FILES; i++) {
        const file_entry_t *e = romfs_mgr_file_at(i);
        if (e && !e->is_parent) {
            sel_set_marked(s, i, true);
        }
    }
}

static uint64_t sel_marked_bytes(const browser_sel_t *s)
{
    uint64_t sum = 0;
    int total = romfs_mgr_file_count();
    for (int i = 0; i < total && i < ROMFS_MGR_MAX_FILES; i++) {
        if (!sel_is_marked(s, i)) {
            continue;
        }
        const file_entry_t *e = romfs_mgr_file_at(i);
        if (e && !e->is_dir && !e->is_parent) {
            sum += e->size;
        }
    }
    return sum;
}

static int sel_collect_entries(const browser_sel_t *s, const file_entry_t *fallback,
                               const file_entry_t *out[ROMFS_MGR_MAX_FILES])
{
    int n = 0;
    if (s && s->count > 0) {
        int total = romfs_mgr_file_count();
        for (int i = 0; i < total && i < ROMFS_MGR_MAX_FILES; i++) {
            if (!sel_is_marked(s, i)) {
                continue;
            }
            const file_entry_t *e = romfs_mgr_file_at(i);
            if (e && !e->is_parent) {
                out[n++] = e;
            }
        }
        return n;
    }
    if (fallback && !fallback->is_parent) {
        out[0] = fallback;
        return 1;
    }
    return 0;
}

static void loader_status_cb(const char *message, void *user_data)
{
    (void)user_data;
    ui_msgbox_status_show("Loading ROM", message);
}

static bool browser_progress_cb(const char *title, const char *line1,
                                const char *line2, int percent, void *user_data)
{
    (void)user_data;
    ui_msgbox_progress_show(title, line1, line2, percent);
    return !ui_msgbox_progress_check_cancel();
}

static file_conflict_action_t browser_conflict_cb(const char *dst_name, bool is_dir, void *user_data)
{
    (void)user_data;
    static const char *const items[] = {
        "Overwrite",
        "Skip",
        "Overwrite All",
        "Skip All",
        "Cancel",
    };

    char title[48];
    snprintf(title, sizeof(title), "%s Exists: %.28s",
             is_dir ? "Folder" : "File", dst_name ? dst_name : "");

    int pick = ui_popup_run(title, items, 5);
    switch (pick) {
    case 0: return FILE_CONFLICT_OVERWRITE;
    case 1: return FILE_CONFLICT_SKIP;
    case 2: return FILE_CONFLICT_OVERWRITE_ALL;
    case 3: return FILE_CONFLICT_SKIP_ALL;
    default: return FILE_CONFLICT_CANCEL;
    }
}

static void browser_row_cb(int index, char *left_buf, size_t left_size,
                           char *right_buf, size_t right_size,
                           uint32_t *fg_color, void *user_data)
{
    const browser_sel_t *bsel = (const browser_sel_t *)user_data;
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

    bool marked = sel_is_marked(bsel, index);

    if (e->is_dir) {
        if (marked) {
            snprintf(left_buf, left_size, "[+] %s/", e->name);
            *fg_color = UI_COL_TEXT_ACCENT;
        } else {
            snprintf(left_buf, left_size, "%s/", e->name);
            *fg_color = UI_COL_TEXT_DIR;
        }
        romfs_mgr_safe_copy(right_buf, right_size, "<DIR>");
        return;
    }

    bool is_autoboot = (cfg->autoboot[0] != '\0' && strcmp(cfg->autoboot, e->path) == 0);
    if (marked) {
        snprintf(left_buf, left_size, "[+] %s", e->name);
    } else if (is_autoboot) {
        snprintf(left_buf, left_size, "* %s", e->name);
    } else {
        romfs_mgr_safe_copy(left_buf, left_size, e->name);
    }

    romfs_mgr_human_size((double)e->size, right_buf, right_size);

    if (marked) {
        *fg_color = UI_COL_TEXT_ACCENT;
    } else if (e->kind == FILE_KIND_IMAGE) {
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
        uint64_t bytes = 0;
        int nfiles = 0;
        int ndirs = 0;
        file_ops_calc_tree(e->path, &bytes, NULL, &nfiles, &ndirs);
        if (ndirs > 0) {
            ndirs--; /* Exclude directory itself */
        }
        romfs_mgr_human_size((double)bytes, size_str, sizeof(size_str));
        snprintf(line_size, sizeof(line_size), "Size: %s (%d file%s, %d dir%s)",
                 size_str, nfiles, nfiles == 1 ? "" : "s", ndirs, ndirs == 1 ? "" : "s");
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
        if (has_opt && (ro.tv_mode != CONFIG_TV_AUTO || ro.save_file[0] != '\0' ||
                        ro.bootenv_mode != CONFIG_BOOTENV_OFF)) {
            if (ro.save_file[0] != '\0') {
                snprintf(line_extra3, sizeof(line_extra3), "Save File: %s",
                         romfs_mgr_basename(ro.save_file));
            } else if (ro.bootenv_mode != CONFIG_BOOTENV_OFF) {
                snprintf(line_extra3, sizeof(line_extra3), "IP64 BootEnv: %s",
                         config_bootenv_mode_label((config_bootenv_mode_t)ro.bootenv_mode));
            } else {
                snprintf(line_extra3, sizeof(line_extra3), "TV Mode: %s (Custom)",
                         config_tv_mode_label((config_tv_mode_t)ro.tv_mode));
            }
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
    } else if (!e->is_dir && romfs_mgr_has_ext(e->name, "SRA") && e->size == BOOTENV_SRAM_SIZE) {
        static bootenv_list_t info_env;
        bootenv_status_t st = BOOTENV_STATUS_INVALID;
        if (bootenv_load_sra_file(e->path, &info_env, &st)) {
            if (st == BOOTENV_STATUS_OK) {
                snprintf(line_extra1, sizeof(line_extra1), "IP64 BootEnv: OK (%d var%s)",
                         info_env.count, info_env.count == 1 ? "" : "s");
            } else {
                snprintf(line_extra1, sizeof(line_extra1), "IP64 BootEnv: %s",
                         bootenv_status_label(st));
            }
            lines[count++] = line_extra1;
        }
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

static void launch_selected_file(const file_entry_t *e, ui_list_t *list, browser_sel_t *bsel)
{
    if (!e) {
        return;
    }

    if (e->is_parent) {
        if (romfs_mgr_leave_dir()) {
            sel_clear(bsel);
            romfs_mgr_refresh();
            ui_list_set_count(list, romfs_mgr_file_count());
            ui_list_select(list, 0);
        }
        return;
    }

    if (e->is_dir) {
        if (romfs_mgr_enter_dir(e->name)) {
            sel_clear(bsel);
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

static void do_clip_stage(file_clip_mode_t mode, const file_entry_t *cur, browser_sel_t *bsel)
{
    const file_entry_t *items[ROMFS_MGR_MAX_FILES];
    int count = sel_collect_entries(bsel, cur, items);
    if (count <= 0) {
        return;
    }

    char cur_api[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_api_path(romfs_mgr_current_path(), cur_api, sizeof(cur_api));
    file_ops_clip_set(mode, cur_api, items, count);
    sel_clear(bsel);
}

static void do_paste_here(ui_list_t *list, browser_sel_t *bsel)
{
    if (config_get()->protect_files || file_ops_clip_mode() == FILE_CLIP_NONE) {
        return;
    }

    char dst_api[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_api_path(romfs_mgr_current_path(), dst_api, sizeof(dst_api));

    file_clip_mode_t mode = file_ops_clip_mode();
    file_ops_result_t res;
    file_ops_paste(dst_api, browser_conflict_cb, NULL, browser_progress_cb, NULL, &res);

    sel_clear(bsel);
    save_config_with_status();
    if (res.bg_affected) {
        ui_bg_reload();
    }
    ui_list_set_count(list, romfs_mgr_file_count());

    const char *op_name = (mode == FILE_CLIP_MOVE) ? "Move" : "Copy";
    if (res.error_count > 0) {
        char title[32];
        snprintf(title, sizeof(title), "%s Error", op_name);
        const char *msg = res.err_msg[0] ? res.err_msg : "Operation failed";
        ui_msgbox_error(title, msg, res.err_item[0] ? res.err_item : NULL);
    } else if (res.cancelled) {
        char info[48];
        snprintf(info, sizeof(info), "%s cancelled (%d done)", op_name, res.done_items);
        ui_msgbox_info(op_name, info, NULL);
    }
}

static void do_delete_items(const file_entry_t *cur, ui_list_t *list, browser_sel_t *bsel)
{
    if (config_get()->protect_files) {
        return;
    }

    const file_entry_t *items[ROMFS_MGR_MAX_FILES];
    int count = sel_collect_entries(bsel, cur, items);
    if (count <= 0) {
        return;
    }

    char q_line1[64];
    char q_line2[64];

    if (count == 1) {
        const file_entry_t *e = items[0];
        if (e->is_dir && !file_ops_is_dir_empty(e->path)) {
            int nfiles = 0;
            int ndirs = 0;
            file_ops_calc_tree(e->path, NULL, NULL, &nfiles, &ndirs);
            if (ndirs > 0) {
                ndirs--;
            }
            snprintf(q_line1, sizeof(q_line1), "Folder NOT empty! Delete all?");
            snprintf(q_line2, sizeof(q_line2), "%s (%df, %dd)", e->name, nfiles, ndirs);
        } else {
            snprintf(q_line1, sizeof(q_line1), e->is_dir ? "Delete this folder?" : "Delete this file?");
            romfs_mgr_safe_copy(q_line2, sizeof(q_line2), e->name);
        }
    } else {
        int total_files = 0;
        int total_dirs = 0;
        uint64_t total_bytes = 0;
        for (int i = 0; i < count; i++) {
            uint64_t b = 0;
            int nf = 0;
            int nd = 0;
            file_ops_calc_tree(items[i]->path, &b, NULL, &nf, &nd);
            total_bytes += b;
            total_files += nf;
            total_dirs += nd;
        }
        char sz_buf[24];
        romfs_mgr_human_size((double)total_bytes, sz_buf, sizeof(sz_buf));
        snprintf(q_line1, sizeof(q_line1), "Delete %d selected items?", count);
        if (total_dirs > 0) {
            snprintf(q_line2, sizeof(q_line2), "%d file%s, %d dir%s (%s)",
                     total_files, total_files == 1 ? "" : "s",
                     total_dirs, total_dirs == 1 ? "" : "s", sz_buf);
        } else {
            snprintf(q_line2, sizeof(q_line2), "%d file%s (%s)",
                     total_files, total_files == 1 ? "" : "s", sz_buf);
        }
    }

    if (!ui_msgbox_confirm("Confirm Delete", q_line1, q_line2)) {
        return;
    }

    /* Copy paths before deletion because romfs_mgr_refresh overwrites file_entry_t table */
    char (*paths)[ROMFS_MGR_PATH_MAX] = malloc((size_t)count * sizeof(*paths));
    const char *path_ptrs[ROMFS_MGR_MAX_FILES];
    if (!paths) {
        ui_msgbox_error("Delete Failed", "Out of memory", NULL);
        return;
    }
    for (int i = 0; i < count; i++) {
        romfs_mgr_safe_copy(paths[i], ROMFS_MGR_PATH_MAX, items[i]->path);
        path_ptrs[i] = paths[i];
    }

    file_ops_result_t res;
    file_ops_delete_list(path_ptrs, count, browser_progress_cb, NULL, &res);
    free(paths);

    sel_clear(bsel);
    save_config_with_status();
    if (res.bg_affected) {
        ui_bg_reload();
    }
    ui_list_set_count(list, romfs_mgr_file_count());

    if (res.error_count > 0) {
        const char *msg = res.err_msg[0] ? res.err_msg : "Delete failed";
        ui_msgbox_error("Delete Error", msg, res.err_item[0] ? res.err_item : NULL);
    } else if (res.cancelled) {
        char info[48];
        snprintf(info, sizeof(info), "Delete cancelled (%d removed)", res.done_items);
        ui_msgbox_info("Delete", info, NULL);
    }
}

enum {
    ACT_OPEN = 1,
    ACT_CHEATS,
    ACT_ROM_OPTS,
    ACT_BOOTENV_SRA,
    ACT_VIEW_TEXT,
    ACT_EDIT_TEXT,
    ACT_RESTORE_MPK,
    ACT_SET_BG,
    ACT_SET_AUTOBOOT,
    ACT_CLEAR_AUTOBOOT,
    ACT_INFO,
    ACT_MARK_TOGGLE,
    ACT_SELECT_ALL,
    ACT_CLEAR_SEL,
    ACT_COPY,
    ACT_MOVE,
    ACT_PASTE,
    ACT_CLEAR_CLIP,
    ACT_RENAME,
    ACT_DELETE,
    ACT_NEW_TEXT_FILE,
    ACT_NEW_FOLDER,
    ACT_CPAK_MGR,
};

static bool is_valid_new_filename(const char *name)
{
    if (!name || name[0] == '\0') {
        return false;
    }
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        return false;
    }
    for (size_t i = 0; name[i] != '\0'; i++) {
        if (name[i] == '/' || name[i] == '\\') {
            return false;
        }
    }
    return true;
}

static void open_context_menu(const file_entry_t *e, ui_list_t *list, browser_sel_t *bsel)
{
    const char *labels[20];
    int actions[20];
    int count = 0;

    char lbl_copy[32];
    char lbl_move[32];
    char lbl_del[32];
    char lbl_paste[32];
    char title_buf[40];

    const manager_config_t *cfg = config_get();
    bool has_entry = (e != NULL && !e->is_parent);
    bool locked = cfg->protect_files;
    bool has_kbd = keyboard_is_connected();
    int marked = bsel->count;
    int clip_cnt = file_ops_clip_count();
    file_clip_mode_t clip_mode = file_ops_clip_mode();
    int selectable = sel_selectable_count();

    if (marked > 0) {
        if (!locked) {
            snprintf(lbl_copy, sizeof(lbl_copy), "Copy (%d)", marked);
            labels[count] = lbl_copy;
            actions[count++] = ACT_COPY;

            snprintf(lbl_move, sizeof(lbl_move), "Move (%d)", marked);
            labels[count] = lbl_move;
            actions[count++] = ACT_MOVE;

            snprintf(lbl_del, sizeof(lbl_del), "Delete (%d)", marked);
            labels[count] = lbl_del;
            actions[count++] = ACT_DELETE;

            if (clip_cnt > 0 && clip_mode != FILE_CLIP_NONE) {
                snprintf(lbl_paste, sizeof(lbl_paste), "Paste %s (%d)",
                         clip_mode == FILE_CLIP_MOVE ? "Move" : "Copy", clip_cnt);
                labels[count] = lbl_paste;
                actions[count++] = ACT_PASTE;
                labels[count] = "Clear Clipboard";
                actions[count++] = ACT_CLEAR_CLIP;
            }
        }
        if (has_entry) {
            labels[count] = sel_is_marked(bsel, list->selected) ? "Unmark Item" : "Mark Item";
            actions[count++] = ACT_MARK_TOGGLE;
        }
        if (marked < selectable) {
            labels[count] = "Select All";
            actions[count++] = ACT_SELECT_ALL;
        }
        labels[count] = "Clear Selection";
        actions[count++] = ACT_CLEAR_SEL;
        if (!locked) {
            if (has_kbd) {
                labels[count] = "New Text File";
                actions[count++] = ACT_NEW_TEXT_FILE;
            }
            labels[count] = "New Folder";
            actions[count++] = ACT_NEW_FOLDER;
        }
    } else {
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
                if (!locked && has_kbd) {
                    labels[count] = "Open in Editor";
                    actions[count++] = ACT_EDIT_TEXT;
                }
            } else if (e->kind == FILE_KIND_MPK) {
                if (!locked) {
                    labels[count] = "Restore to Pak";
                    actions[count++] = ACT_RESTORE_MPK;
                }
            } else if (romfs_mgr_has_ext(e->name, "SRA") && e->size == BOOTENV_SRAM_SIZE) {
                labels[count] = "IP64 Boot Env...";
                actions[count++] = ACT_BOOTENV_SRA;
                labels[count] = "View as Text";
                actions[count++] = ACT_VIEW_TEXT;
            } else if (e->kind == FILE_KIND_N64_ROM || e->kind == FILE_KIND_EMU_ROM) {
                labels[count] = "Run ROM";
                actions[count++] = ACT_OPEN;
                if (e->kind == FILE_KIND_N64_ROM) {
                    labels[count] = "Cheats...";
                    actions[count++] = ACT_CHEATS;
                }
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
                labels[count] = "Copy";
                actions[count++] = ACT_COPY;
                labels[count] = "Move (Cut)";
                actions[count++] = ACT_MOVE;
            }
        }

        if (!locked && clip_cnt > 0 && clip_mode != FILE_CLIP_NONE) {
            snprintf(lbl_paste, sizeof(lbl_paste), "Paste %s (%d)",
                     clip_mode == FILE_CLIP_MOVE ? "Move" : "Copy", clip_cnt);
            labels[count] = lbl_paste;
            actions[count++] = ACT_PASTE;
            labels[count] = "Clear Clipboard";
            actions[count++] = ACT_CLEAR_CLIP;
        }

        if (has_entry && !locked) {
            labels[count] = "Rename";
            actions[count++] = ACT_RENAME;
            labels[count] = e->is_dir ? "Delete Folder" : "Delete File";
            actions[count++] = ACT_DELETE;
        }

        if (has_entry) {
            labels[count] = "Mark Item";
            actions[count++] = ACT_MARK_TOGGLE;
        }
        if (selectable > 1) {
            labels[count] = "Select All";
            actions[count++] = ACT_SELECT_ALL;
        }

        if (!locked) {
            if (has_kbd) {
                labels[count] = "New Text File";
                actions[count++] = ACT_NEW_TEXT_FILE;
            }
            labels[count] = "New Folder";
            actions[count++] = ACT_NEW_FOLDER;
        }

        labels[count] = "Controller Pak...";
        actions[count++] = ACT_CPAK_MGR;
    }

    if (count == 0) {
        return;
    }

    const char *menu_title = "Folder Actions";
    if (marked > 0) {
        snprintf(title_buf, sizeof(title_buf), "Selected (%d)", marked);
        menu_title = title_buf;
    } else if (has_entry) {
        menu_title = e->name;
    }

    int pick = ui_popup_run(menu_title, labels, count);
    if (pick < 0 || pick >= count) {
        return;
    }

    switch (actions[pick]) {
    case ACT_OPEN:
        launch_selected_file(e, list, bsel);
        break;

    case ACT_CHEATS: {
        static cheat_list_t launch_cheats;
        if (screen_cheats_open(e->path, &launch_cheats)) {
            ui_msgbox_status_show("Loading ROM", e->name);
            const char *err = rom_loader_launch_with_cheats(e->path, &launch_cheats,
                                                            loader_status_cb, NULL);
            if (err) {
                ui_msgbox_error("Launch Failed", err, e->name);
            }
        }
        break;
    }

    case ACT_ROM_OPTS:
        if (screen_rom_opts_open(e->path)) {
            launch_selected_file(e, list, bsel);
        }
        break;

    case ACT_BOOTENV_SRA:
        screen_bootenv_open_sra(e->path);
        break;

    case ACT_VIEW_TEXT:
        view_text_file(e);
        break;

    case ACT_EDIT_TEXT:
        if (screen_editor_open(e->path, false)) {
            sel_clear(bsel);
            ui_list_set_count(list, romfs_mgr_file_count());
        }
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

    case ACT_MARK_TOGGLE:
        sel_toggle(bsel, list->selected);
        break;

    case ACT_SELECT_ALL:
        sel_select_all(bsel);
        break;

    case ACT_CLEAR_SEL:
        sel_clear(bsel);
        break;

    case ACT_COPY:
        do_clip_stage(FILE_CLIP_COPY, e, bsel);
        break;

    case ACT_MOVE:
        do_clip_stage(FILE_CLIP_MOVE, e, bsel);
        break;

    case ACT_PASTE:
        do_paste_here(list, bsel);
        break;

    case ACT_CLEAR_CLIP:
        file_ops_clip_clear();
        break;

    case ACT_RENAME: {
        char new_name[ROMFS_MAX_NAME_LEN];
        romfs_mgr_safe_copy(new_name, sizeof(new_name), e->name);
        if (ui_input_text_typed("Rename", new_name, sizeof(new_name), UI_INPUT_FILENAME)) {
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

                config_rename_path_prefix(old_path, new_api);
                save_config_with_status();
                sel_clear(bsel);
                ui_list_set_count(list, romfs_mgr_file_count());
            }
        }
        break;
    }

    case ACT_DELETE:
        do_delete_items(e, list, bsel);
        break;

    case ACT_NEW_TEXT_FILE: {
        char fname[ROMFS_MAX_NAME_LEN];
        fname[0] = '\0';
        if (ui_input_text_typed("New Text File", fname, sizeof(fname), UI_INPUT_FILENAME)) {
            if (!is_valid_new_filename(fname)) {
                ui_msgbox_error("Invalid Name", "Filename cannot contain / or \\", NULL);
                break;
            }
            if (!strchr(fname, '.') && strlen(fname) + 4 < sizeof(fname)) {
                romfs_mgr_safe_append(fname, sizeof(fname), ".txt");
            }
            char rel[ROMFS_MGR_PATH_MAX];
            char api[ROMFS_MGR_PATH_MAX];
            romfs_mgr_build_entry_path(fname, rel, sizeof(rel));
            romfs_mgr_build_api_path(rel, api, sizeof(api));

            bool is_dir = false;
            if (romfs_mgr_exists(api, &is_dir)) {
                if (is_dir) {
                    ui_msgbox_error("New Text File", "A folder has that name!", fname);
                    break;
                }
                if (ui_msgbox_confirm("File Exists", "Open existing file in editor?", fname)) {
                    if (screen_editor_open(api, false)) {
                        sel_clear(bsel);
                        ui_list_set_count(list, romfs_mgr_file_count());
                    }
                }
                break;
            }

            if (screen_editor_open(api, true)) {
                sel_clear(bsel);
                ui_list_set_count(list, romfs_mgr_file_count());
            }
        }
        break;
    }

    case ACT_NEW_FOLDER: {
        char folder_name[ROMFS_MAX_NAME_LEN];
        folder_name[0] = '\0';
        if (ui_input_text_typed("New Folder", folder_name, sizeof(folder_name), UI_INPUT_FILENAME)) {
            uint32_t err = romfs_mgr_create_dir(folder_name);
            if (err != ROMFS_NOERR) {
                ui_msgbox_error("Create Folder Failed", romfs_strerror(err), NULL);
            } else {
                sel_clear(bsel);
                ui_list_set_count(list, romfs_mgr_file_count());
            }
        }
        break;
    }

    case ACT_CPAK_MGR:
        screen_cpak_open();
        sel_clear(bsel);
        romfs_mgr_refresh();
        ui_list_set_count(list, romfs_mgr_file_count());
        break;
    }
}

static void draw_status_header(display_context_t disp, const ui_window_t *win,
                               const browser_sel_t *bsel)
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
    char left_line[36];
    uint32_t left_col = UI_COL_TEXT_DIM;
    if (bsel && bsel->count > 0) {
        char sz_buf[20];
        romfs_mgr_human_size((double)sel_marked_bytes(bsel), sz_buf, sizeof(sz_buf));
        snprintf(left_line, sizeof(left_line), "Sel:%d (%s)", bsel->count, sz_buf);
        left_col = UI_COL_TEXT_ACCENT;
    } else {
        snprintf(left_line, sizeof(left_line), "Save:%s", config_save_type_label(cfg->default_save_idx));
    }

    char right_line[32];
    uint32_t right_col = UI_COL_TEXT_DIM;
    file_clip_mode_t cmode = file_ops_clip_mode();
    int ccnt = file_ops_clip_count();
    if (cmode != FILE_CLIP_NONE && ccnt > 0) {
        snprintf(right_line, sizeof(right_line), "Clip:%s(%d)",
                 cmode == FILE_CLIP_MOVE ? "Move" : "Copy", ccnt);
        right_col = UI_COL_TEXT_OK;
    } else if (cfg->autoboot[0] != '\0') {
        char short_name[14];
        romfs_mgr_safe_copy(short_name, sizeof(short_name), romfs_mgr_basename(cfg->autoboot));
        snprintf(right_line, sizeof(right_line), "Auto:%s", short_name);
        right_col = UI_COL_TEXT_ACCENT;
    } else {
        snprintf(right_line, sizeof(right_line), "Auto:Off");
    }

    int right_w = (int)strlen(right_line) * UI_FONT_W + 4;
    ui_draw_text_clipped(disp, cx, cy + 11, cw - right_w, UI_FONT_H + 2, 0, left_line, left_col);
    ui_draw_text_right(disp, cx + cw, cy + 11, right_line, right_col);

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
        "{y}C-Right{w}    Mark / unmark item for batch ops\n"
        "{y}Start/C-D{w}  File & folder context menu\n"
        "{y}Z{w}          Open Settings\n"
        "{y}C-Up{w}       Show this Controls Help\n"
        "{y}C-Left{w}     Hide/show UI (view wallpaper)\n"
        "\n"
        "# File Manager Operations\n"
        "{c}Multi-select:{w} Mark items with {y}C-Right{w}, {y}Space{w}, or mouse {y}Middle Click{w}.\n"
        "{c}Copy / Move:{w} Stage 1 or N items to clipboard, open target folder, then {y}Paste{w}.\n"
        "{c}Delete:{w} Supports batch delete and recursive deletion of non-empty folders.\n"
        "{c}Text Editor:{w} With keyboard attached, use {y}New Text File{w} or {y}Open in Editor{w}.\n"
        "{c}Cheats:{w} Open {y}Cheats...{w} on any N64 ROM to toggle/add/edit GameShark codes.\n"
        "{d}Cheat files live in /cheats/<rom>.cht (or /cheats/<GameID>.cht); [*Name] auto-runs.{w}\n"
        "{c}Tools:{w} Controller Pak manager (notes, backup, fsck, format).\n"
        "\n"
        "# Text Editor (Keyboard)\n"
        "{y}Arrows / Shift+Arr{w} Move cursor / Select text\n"
        "{y}Ctrl+A / C / X / V{w} Select all / Copy / Cut / Paste\n"
        "{y}Ctrl+Z / Ctrl+Y{w}    Undo / Redo\n"
        "{y}Ctrl+L,R / Up,Dn{w}   Line start,end / Page up,down\n"
        "{y}Bksp / Ctrl+D,K{w}    Delete left / right / cut line\n"
        "{y}Ctrl+S, F2 / Esc{w}   Save / Exit (prompts if unsaved)\n"
        "\n"
        "# GameShark Cheats\n"
        "{y}A / C-R / Space{w}    Toggle cheat on/off (or Left Click)\n"
        "{y}Start{w}              Launch ROM with toggled cheats\n"
        "{y}C-Dn / Tab / F2{w}    Actions (Add, View, Delete, Save, Edit)\n"
        "{y}C-Up / F1{w}          Cheats help & code format\n"
        "{y}B / Z{w}              Return (prompts to save defaults)\n"
        "{d}Lookup: /cheats/<rom>.cht, <GameID>.cht, <GameID3>.cht{w}\n"
        "{d}Codes: 80/81/A0/A1, D0-D3, 50 repeater, F0/F1/EE/FF{w}\n"
        "\n"
        "# IP64 / IRIX BootEnv & Custom Save\n"
        "In {y}ROM Options{w}, assign a specific {c}.sra{w} via {y}Save File{w} or open {y}IP64 Boot Env{w} to edit per-ROM {c}/saves/<rom>.env{w} overrides (injected into SRAM 0..511 at launch, requires SRAM 1M).\n"
        "On any 128 KiB {c}.sra{w}, open Context Menu -> {y}IP64 Boot Env...{w} to edit or clear bytes 0..511 directly.\n"
        "\n"
        "# Settings Window (Z)\n"
        "{y}D-Pad L/R{w}  Adjust value directly\n"
        "{y}A{w}          Edit / open sub-dialog (incl. System Info)\n"
        "{y}B{w}          {g}Save{w} settings & return\n"
        "{y}Z{w}          {r}Cancel{w} & exit without saving\n"
        "{d}System Info shows connected USB2N64 adapters (Ports 1-4); press A to update firmware (.bin) via Joybus OTA, C-Up/F5 to refresh.{w}\n"
        "\n"
        "# Image Viewer\n"
        "{y}A / Start{w}  Options (Set as Background)\n"
        "{y}C-L / Z{w}    Toggle bottom hint bar\n"
        "{y}B{w}          Return to browser\n"
        "\n"
        "# Autoboot\n"
        "On power-on or console Reset (after saving game data), hold/press {y}B{w} during countdown to open manager, or {y}A{w} to boot immediately.\n"
        "{d}If a Settings PIN is set, cancelling autoboot requires the same 4-digit PIN.{w}\n"
        "\n"
        "# Randnet Keyboard (any port)\n"
        "{y}Arrows / Ctrl+Up,Dn{w} Navigate / Page up, down\n"
        "{y}Enter / Esc, Bksp{w}   Open / Back (Cancel)\n"
        "{y}Space / Ctrl+A{w}      Mark item / Select all\n"
        "{y}Ctrl+C / X / V{w}      Copy / Cut / Paste\n"
        "{y}Ctrl+D, F8 / Tab,F2{w} Delete / Context menu\n"
        "{y}F1 / F10 / F5{w}       Help / Settings / Hide UI\n"
        "{y}A-Z, 0-9 / Home,End{w} Jump in list, type in dialogs\n"
        "\n"
        "# N64 Mouse (any port)\n"
        "{y}Left Click{w}        Select item, footer buttons, < > arrows\n"
        "{y}Double Click{w}      Open folder or launch ROM\n"
        "{y}Right Click{w}       Context menu / Back / Cancel\n"
        "{y}Middle Click{w}      Mark / unmark item in browser\n"
        "{y}Wheel{w}             Scroll lists and adjust values\n"
        "---\n"
        "{d}Config file: /n64cart.cfg{w}\n";

    ui_textbox_show("Controls & Help", help_text);
}

enum {
    BRW_F_OPEN = 1,
    BRW_F_MENU = 2,
    BRW_F_SETTINGS = 3,
    BRW_F_HELP = 4,
};

void screen_browser_run(void)
{
    ui_list_t list;
    ui_list_init(&list, romfs_mgr_file_count(), BROWSER_VISIBLE_ROWS);

    browser_sel_t bsel;
    sel_clear(&bsel);

    bool hide_ui = false;
    char rtc_hdr[24] = { 0 };
    char prev_rtc_hdr[24] = { 0 };

    const ui_footer_btn_t footer_btns[] = {
        { "A:Open",     BRW_F_OPEN,     NULL, NULL },
        { "St:Menu",    BRW_F_MENU,     NULL, NULL },
        { "Z:Settings", BRW_F_SETTINGS, NULL, NULL },
        { "C-U:Help",   BRW_F_HELP,     NULL, NULL },
    };

    ui_window_t win = {
        .x = 16,
        .y = 14,
        .w = 288,
        .h = 212,
        .title = "N64CART MANAGER",
        .title_right = rtc_hdr,
        .footer = NULL,
        .footer_btns = footer_btns,
        .footer_btn_count = 4,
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
            sel_clear(&bsel);
            file_ops_clip_clear();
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
                    if (frame.full_redraw) {
                        ui_draw_bg(frame.disp);
                    }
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

        /* Clickable footer bar buttons */
        int fbtn = ui_window_handle_footer_click(&win, &in);
        if (fbtn == BRW_F_OPEN) {
            in.pressed.a = 1;
        } else if (fbtn == BRW_F_MENU) {
            in.pressed.start = 1;
        } else if (fbtn == BRW_F_SETTINGS) {
            in.pressed.z = 1;
        } else if (fbtn == BRW_F_HELP) {
            in.pressed.c_up = 1;
        }

        /* Handle list navigation (marks only 2 rows dirty when not paging!) */
        ui_list_handle_input_dirty(&list, &in, list_x, list_y, list_w, BROWSER_ROW_H);

        /* Mouse click interactions in browser list */
        bool mouse_open_sel = false;
        bool mouse_open_menu = false;
        bool mouse_open_folder_menu = false;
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
            } else if (ui_point_in_rect(in.mouse.x, in.mouse.y,
                                        list_x, list_y, list_w, BROWSER_VISIBLE_ROWS * BROWSER_ROW_H)) {
                mouse_open_folder_menu = true;
            } else if (romfs_mgr_dir_depth() > 0) {
                in.pressed.b = 1;
            }
        } else if (in.mouse.middle_pressed) {
            int hit = ui_list_hit_test(&list, list_x, list_y, list_w, BROWSER_ROW_H,
                                       in.mouse.x, in.mouse.y);
            if (hit >= 0) {
                ui_list_select_dirty(&list, hit, list_x, list_y, list_w, BROWSER_ROW_H);
                if (sel_toggle(&bsel, hit)) {
                    ui_dirty_all();
                }
            }
        }

        /* Gamepad C-Right / Keyboard Space: mark/unmark current item & move down */
        bool kbd_mark = (in.kbd.key == KBD_KEY_CHAR && !in.kbd.ctrl && !in.kbd.alt &&
                         !in.kbd.repeat && in.kbd.ch == ' ');
        if ((in.pressed.c_right || kbd_mark) && list.count > 0) {
            if (sel_toggle(&bsel, list.selected)) {
                if (list.selected + 1 < list.count) {
                    ui_list_select(&list, list.selected + 1);
                }
                ui_dirty_all();
            }
        }

        /* Keyboard shortcuts for file manager operations */
        bool locked = config_get()->protect_files;
        const file_entry_t *sel = romfs_mgr_file_at(list.selected);
        if (in.kbd.key == KBD_KEY_CHAR && in.kbd.ctrl && !in.kbd.repeat) {
            char c = in.kbd.ch;
            if (c >= 'A' && c <= 'Z') {
                c = (char)(c - 'A' + 'a');
            }
            if (c == 'a') {
                if (bsel.count > 0 && bsel.count >= sel_selectable_count()) {
                    sel_clear(&bsel);
                } else {
                    sel_select_all(&bsel);
                }
                ui_dirty_all();
                continue;
            } else if (c == 'c' && !locked) {
                do_clip_stage(FILE_CLIP_COPY, sel, &bsel);
                ui_dirty_all();
                continue;
            } else if (c == 'x' && !locked) {
                do_clip_stage(FILE_CLIP_MOVE, sel, &bsel);
                ui_dirty_all();
                continue;
            } else if (c == 'v' && !locked) {
                do_paste_here(&list, &bsel);
                ui_dirty_all();
                continue;
            } else if (c == 'd' && !locked) {
                do_delete_items(sel, &list, &bsel);
                ui_dirty_all();
                continue;
            }
        } else if (in.kbd.key == KBD_KEY_F8 && !in.kbd.repeat && !locked) {
            do_delete_items(sel, &list, &bsel);
            ui_dirty_all();
            continue;
        }

        /* Keyboard quick navigation: Home, End, and jump-by-first-letter */
        if (list.count > 0) {
            if (in.kbd.key == KBD_KEY_HOME && list.selected != 0) {
                ui_list_select(&list, 0);
                ui_dirty_all();
            } else if (in.kbd.key == KBD_KEY_END && list.selected != list.count - 1) {
                ui_list_select(&list, list.count - 1);
                ui_dirty_all();
            } else if (in.kbd.key == KBD_KEY_CHAR && !in.kbd.ctrl && !in.kbd.alt && !in.kbd.repeat) {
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
        ui_list_step_marquee(&list, list_x, list_y, list_w, BROWSER_ROW_H, browser_row_cb, &bsel);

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
            sel_clear(&bsel);
            ui_list_set_count(&list, romfs_mgr_file_count());
            ui_dirty_all();
            continue;
        }

        if (in.pressed.b) {
            if (bsel.count > 0 && romfs_mgr_dir_depth() == 0) {
                sel_clear(&bsel);
                ui_dirty_all();
                continue;
            }
            if (romfs_mgr_dir_depth() > 0 && romfs_mgr_leave_dir()) {
                sel_clear(&bsel);
                romfs_mgr_refresh();
                ui_list_set_count(&list, romfs_mgr_file_count());
                ui_list_select(&list, 0);
                ui_dirty_all();
                continue;
            }
        }

        sel = romfs_mgr_file_at(list.selected);

        if (in.pressed.a || mouse_open_sel) {
            launch_selected_file(sel, &list, &bsel);
            ui_dirty_all();
            continue;
        }

        if (in.pressed.start || in.pressed.c_down || mouse_open_menu || mouse_open_folder_menu) {
            open_context_menu(mouse_open_folder_menu ? NULL : sel, &list, &bsel);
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
                    draw_status_header(frame.disp, &win, &bsel);
                } else if (ui_render_rect_dirty(&frame, win.x + win.w - 140, win.y + 1, 139, 16)) {
                    ui_window_redraw_title_right(frame.disp, &win, 140);
                }

                ui_list_draw_partial(&frame, &win, &list, list_x, list_y, list_w, BROWSER_ROW_H,
                                     browser_row_cb, &bsel);
                ui_render_end(&frame);
            }
        }
    }
}
