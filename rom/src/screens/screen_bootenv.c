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

#include "core/bootenv.h"
#include "core/config.h"
#include "core/keyboard.h"
#include "core/romfs_mgr.h"
#include "screens/screen_bootenv.h"
#include "screens/screen_editor.h"
#include "ui/ui_core.h"
#include "ui/ui_input.h"
#include "ui/ui_list.h"
#include "ui/ui_msgbox.h"
#include "ui/ui_popup.h"
#include "ui/ui_textbox.h"
#include "ui/ui_theme.h"
#include "ui/ui_window.h"

#define BENV_ROW_H          13
#define BENV_VISIBLE_ROWS   10

#define SPICK_ROW_H         13
#define SPICK_VISIBLE_ROWS  10
#define SPICK_MAX_ITEMS     96

typedef enum {
    SPICK_AUTO = 0,
    SPICK_NEW_SRA,
    SPICK_PARENT,
    SPICK_DIR,
    SPICK_FILE,
} spick_kind_t;

typedef struct {
    spick_kind_t kind;
    char name[ROMFS_MAX_NAME_LEN];
    char path[ROMFS_MGR_PATH_MAX];
    size_t size;
} spick_item_t;

typedef struct {
    char cur_dir[ROMFS_MGR_PATH_MAX];
    const char *current_save;
    spick_item_t items[SPICK_MAX_ITEMS];
    int count;
} spick_state_t;

static spick_state_t g_spick;
static bootenv_list_t g_bootenv;

static bool is_save_extension(const char *name)
{
    return romfs_mgr_has_ext(name, "SRA") ||
           romfs_mgr_has_ext(name, "FLA") ||
           romfs_mgr_has_ext(name, "EEP");
}

static bool is_valid_sra_filename(const char *name)
{
    if (!name || name[0] == '\0') {
        return false;
    }
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        return false;
    }
    for (size_t i = 0; name[i] != '\0'; i++) {
        if (name[i] == '/' || name[i] == '\\' || name[i] == '|') {
            return false;
        }
    }
    return true;
}

static int spick_cmp(const void *a, const void *b)
{
    const spick_item_t *ia = (const spick_item_t *)a;
    const spick_item_t *ib = (const spick_item_t *)b;
    if (ia->kind != ib->kind) {
        return (int)ia->kind - (int)ib->kind;
    }
    return strcasecmp(ia->name, ib->name);
}

static void spick_join_path(const char *dir, const char *name, char *out, size_t out_size)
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

static void spick_parent_dir(const char *dir, char *out, size_t out_size)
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

static void spick_scan_dir(spick_state_t *st)
{
    st->count = 0;

    /* Special top actions */
    spick_item_t *it = &st->items[st->count++];
    memset(it, 0, sizeof(*it));
    it->kind = SPICK_AUTO;
    romfs_mgr_safe_copy(it->name, sizeof(it->name), "Auto (Default Save)");

    if (!config_get()->protect_files && st->count < SPICK_MAX_ITEMS) {
        it = &st->items[st->count++];
        memset(it, 0, sizeof(*it));
        it->kind = SPICK_NEW_SRA;
        romfs_mgr_safe_copy(it->name, sizeof(it->name), "+ New 128KB .sra...");
    }

    if (strcmp(st->cur_dir, "/") != 0 && st->count < SPICK_MAX_ITEMS) {
        it = &st->items[st->count++];
        memset(it, 0, sizeof(*it));
        it->kind = SPICK_PARENT;
        romfs_mgr_safe_copy(it->name, sizeof(it->name), "..");
    }

    int sort_start = st->count;

    char posix_dir[ROMFS_MGR_PATH_MAX + 8];
    romfs_mgr_build_posix_path(st->cur_dir, posix_dir, sizeof(posix_dir));

    dir_t ent;
    errno = 0;
    int res = dir_findfirst(posix_dir, &ent);
    while (res == 0 && st->count < SPICK_MAX_ITEMS) {
        if (ent.d_name[0] != '\0' && strcmp(ent.d_name, ".") != 0 &&
                strcmp(ent.d_name, "..") != 0) {
            bool is_dir = (ent.d_type == DT_DIR);
            if (is_dir || is_save_extension(ent.d_name)) {
                it = &st->items[st->count++];
                memset(it, 0, sizeof(*it));
                it->kind = is_dir ? SPICK_DIR : SPICK_FILE;
                romfs_mgr_safe_copy(it->name, sizeof(it->name), ent.d_name);
                spick_join_path(st->cur_dir, ent.d_name, it->path, sizeof(it->path));
                it->size = is_dir ? 0 : (size_t)ent.d_size;
            }
        }
        res = dir_findnext(posix_dir, &ent);
    }

    if (st->count > sort_start + 1) {
        qsort(&st->items[sort_start], (size_t)(st->count - sort_start),
              sizeof(spick_item_t), spick_cmp);
    }
}

static void spick_row_cb(int index, char *left_buf, size_t left_size,
                         char *right_buf, size_t right_size,
                         uint32_t *fg_color, void *user_data)
{
    const spick_state_t *st = (const spick_state_t *)user_data;
    if (index < 0 || index >= st->count) {
        left_buf[0] = '\0';
        right_buf[0] = '\0';
        *fg_color = UI_COL_TEXT;
        return;
    }

    const spick_item_t *it = &st->items[index];
    right_buf[0] = '\0';
    *fg_color = UI_COL_TEXT;

    switch (it->kind) {
    case SPICK_AUTO:
        romfs_mgr_safe_copy(left_buf, left_size, it->name);
        if (!st->current_save || st->current_save[0] == '\0') {
            romfs_mgr_safe_copy(right_buf, right_size, "Current");
            *fg_color = UI_COL_TEXT_OK;
        } else {
            *fg_color = UI_COL_TEXT_DIM;
        }
        break;
    case SPICK_NEW_SRA:
        romfs_mgr_safe_copy(left_buf, left_size, it->name);
        romfs_mgr_safe_copy(right_buf, right_size, "SRAM 1M");
        *fg_color = UI_COL_TEXT_ACCENT;
        break;
    case SPICK_PARENT:
        romfs_mgr_safe_copy(left_buf, left_size, "..");
        romfs_mgr_safe_copy(right_buf, right_size, "<UP>");
        *fg_color = UI_COL_TEXT_DIR;
        break;
    case SPICK_DIR:
        snprintf(left_buf, left_size, "[%s]", it->name);
        romfs_mgr_safe_copy(right_buf, right_size, "<DIR>");
        *fg_color = UI_COL_TEXT_DIR;
        break;
    case SPICK_FILE:
        romfs_mgr_safe_copy(left_buf, left_size, it->name);
        romfs_mgr_human_size((double)it->size, right_buf, right_size);
        if (st->current_save && strcmp(st->current_save, it->path) == 0) {
            *fg_color = UI_COL_TEXT_OK;
        } else if (romfs_mgr_has_ext(it->name, "SRA") && it->size == BOOTENV_SRAM_SIZE) {
            *fg_color = UI_COL_TEXT_ACCENT;
        }
        break;
    }
}

bool screen_save_picker_open(const char *current_save_path, char *out_path, size_t out_size)
{
    if (!out_path || out_size == 0) {
        return false;
    }

    memset(&g_spick, 0, sizeof(g_spick));
    g_spick.current_save = current_save_path;

    /* Start in current save's parent directory, or /saves if present, else / */
    bool is_dir = false;
    if (current_save_path && current_save_path[0] == '/') {
        spick_parent_dir(current_save_path, g_spick.cur_dir, sizeof(g_spick.cur_dir));
        if (strcmp(g_spick.cur_dir, "/") != 0 &&
                (!romfs_mgr_exists(g_spick.cur_dir, &is_dir) || !is_dir)) {
            romfs_mgr_safe_copy(g_spick.cur_dir, sizeof(g_spick.cur_dir), "/");
        }
    } else if (romfs_mgr_exists("/saves", &is_dir) && is_dir) {
        romfs_mgr_safe_copy(g_spick.cur_dir, sizeof(g_spick.cur_dir), "/saves");
    } else {
        romfs_mgr_safe_copy(g_spick.cur_dir, sizeof(g_spick.cur_dir), "/");
    }

    spick_scan_dir(&g_spick);

    enum { SP_F_SEL = 1, SP_F_UP = 2, SP_F_CANCEL = 3 };
    const ui_footer_btn_t footer_btns[] = {
        { "A:Select", SP_F_SEL, NULL, NULL },
        { "B:Up/Back", SP_F_UP, NULL, NULL },
        { "Z:Cancel", SP_F_CANCEL, NULL, NULL },
    };

    ui_window_t win = {
        .x = 12,
        .y = 14,
        .w = 296,
        .h = 212,
        .title = "Select Save File",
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
    ui_list_init(&list, g_spick.count, SPICK_VISIBLE_ROWS);

    /* Highlight currently assigned save file if visible */
    if (current_save_path && current_save_path[0] != '\0') {
        for (int i = 0; i < g_spick.count; i++) {
            if (g_spick.items[i].kind == SPICK_FILE &&
                    strcmp(g_spick.items[i].path, current_save_path) == 0) {
                ui_list_select(&list, i);
                break;
            }
        }
    }

    bool picked = false;
    ui_dirty_all();

    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            spick_scan_dir(&g_spick);
            ui_list_set_count(&list, g_spick.count);
            ui_dirty_all();
        }

        int fbtn = ui_window_handle_footer_click(&win, &in);
        if (fbtn == SP_F_SEL) {
            in.pressed.a = 1;
        } else if (fbtn == SP_F_UP) {
            in.pressed.b = 1;
        } else if (fbtn == SP_F_CANCEL) {
            in.pressed.z = 1;
        }

        if (in.pressed.z) {
            break;
        }

        if (in.pressed.b || in.mouse.right_pressed) {
            if (strcmp(g_spick.cur_dir, "/") != 0) {
                char parent[ROMFS_MGR_PATH_MAX];
                spick_parent_dir(g_spick.cur_dir, parent, sizeof(parent));
                romfs_mgr_safe_copy(g_spick.cur_dir, sizeof(g_spick.cur_dir), parent);
                spick_scan_dir(&g_spick);
                ui_list_set_count(&list, g_spick.count);
                ui_list_select(&list, 0);
                ui_dirty_all();
                continue;
            }
            break;
        }

        if (ui_list_handle_input_dirty(&list, &in, cx, cy, cw, SPICK_ROW_H)) {
            ui_dirty_add(cx, hint_y - 1, cw, 11);
        }

        bool mouse_activate = false;
        if (in.mouse.left_pressed) {
            int hit = ui_list_hit_test(&list, cx, cy, cw, SPICK_ROW_H, in.mouse.x, in.mouse.y);
            if (hit >= 0) {
                bool was_sel = (hit == list.selected);
                if (ui_list_select_dirty(&list, hit, cx, cy, cw, SPICK_ROW_H)) {
                    ui_dirty_add(cx, hint_y - 1, cw, 11);
                }
                if (was_sel || in.mouse.left_dblclick) {
                    mouse_activate = true;
                }
            }
        }

        ui_list_step_marquee(&list, cx, cy, cw, SPICK_ROW_H, spick_row_cb, &g_spick);

        if ((in.pressed.a || mouse_activate) && list.selected >= 0 && list.selected < g_spick.count) {
            const spick_item_t *it = &g_spick.items[list.selected];
            if (it->kind == SPICK_AUTO) {
                out_path[0] = '\0';
                picked = true;
                break;
            } else if (it->kind == SPICK_NEW_SRA) {
                char name[64] = { 0 };
                if (ui_input_text_typed("New 128KB Save Name (.sra)", name, sizeof(name),
                                        UI_INPUT_FILENAME) && name[0] != '\0') {
                    if (!is_valid_sra_filename(name)) {
                        ui_msgbox_error("Invalid Name", "Filename cannot contain / \\ |", name);
                    } else {
                        if (!romfs_mgr_has_ext(name, "SRA")) {
                            romfs_mgr_safe_append(name, sizeof(name), ".sra");
                        }
                        char target_dir[ROMFS_MGR_PATH_MAX];
                        if (strcmp(g_spick.cur_dir, "/") == 0) {
                            romfs_mgr_safe_copy(target_dir, sizeof(target_dir), "/saves");
                        } else {
                            romfs_mgr_safe_copy(target_dir, sizeof(target_dir), g_spick.cur_dir);
                        }
                        char new_path[ROMFS_MGR_PATH_MAX];
                        spick_join_path(target_dir, name, new_path, sizeof(new_path));

                        bool exists_dir = false;
                        if (romfs_mgr_exists(new_path, &exists_dir)) {
                            ui_msgbox_error("Already Exists", "A file with this name exists:", new_path);
                        } else {
                            ui_msgbox_status_show("Creating Save", new_path);
                            if (bootenv_create_empty_sra(new_path)) {
                                romfs_mgr_safe_copy(out_path, out_size, new_path);
                                picked = true;
                                break;
                            } else {
                                ui_msgbox_error("Create Failed", "Failed to create 128KB .sra!", new_path);
                            }
                        }
                    }
                }
                ui_dirty_all();
            } else if (it->kind == SPICK_PARENT) {
                char parent[ROMFS_MGR_PATH_MAX];
                spick_parent_dir(g_spick.cur_dir, parent, sizeof(parent));
                romfs_mgr_safe_copy(g_spick.cur_dir, sizeof(g_spick.cur_dir), parent);
                spick_scan_dir(&g_spick);
                ui_list_set_count(&list, g_spick.count);
                ui_list_select(&list, 0);
                ui_dirty_all();
            } else if (it->kind == SPICK_DIR) {
                romfs_mgr_safe_copy(g_spick.cur_dir, sizeof(g_spick.cur_dir), it->path);
                spick_scan_dir(&g_spick);
                ui_list_set_count(&list, g_spick.count);
                ui_list_select(&list, 0);
                ui_dirty_all();
            } else if (it->kind == SPICK_FILE) {
                romfs_mgr_safe_copy(out_path, out_size, it->path);
                picked = true;
                break;
            }
        }

        if (ui_dirty_is_view_pending()) {
            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                if (frame.full_redraw) {
                    ui_window_draw_root(frame.disp, &win);
                    int hdr_y = ui_window_content_y(&win);
                    char dir_line[ROMFS_MGR_PATH_MAX + 12];
                    snprintf(dir_line, sizeof(dir_line), "Dir: %s", g_spick.cur_dir);
                    ui_draw_text_clipped(frame.disp, cx, hdr_y, cw, UI_FONT_H + 2, 0,
                                         dir_line, UI_COL_TEXT_DIM);
                    ui_draw_box(frame.disp, win.x + 1, hdr_y + 12, win.w - 2, 1, UI_COL_DIVIDER);
                    ui_draw_box(frame.disp, win.x + 6, hint_y - 4, win.w - 12, 1, UI_COL_DIVIDER);
                }

                ui_list_draw_partial(&frame, &win, &list, cx, cy, cw, SPICK_ROW_H,
                                     spick_row_cb, &g_spick);

                if (ui_render_rect_dirty(&frame, cx, hint_y - 1, cw, 11)) {
                    char hint[64] = { 0 };
                    if (list.selected >= 0 && list.selected < g_spick.count) {
                        const spick_item_t *it = &g_spick.items[list.selected];
                        if (it->kind == SPICK_AUTO) {
                            snprintf(hint, sizeof(hint), "Use automatic save path for this ROM");
                        } else if (it->kind == SPICK_NEW_SRA) {
                            snprintf(hint, sizeof(hint), "Create blank 128 KiB SRAM file for IP64/IRIX");
                        } else if (it->kind == SPICK_FILE) {
                            snprintf(hint, sizeof(hint), "Assign %s to this ROM", it->path);
                        } else {
                            snprintf(hint, sizeof(hint), "Open directory");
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

/* =========================================================================
 * IP64 Boot Environment Variable Editor
 * ========================================================================= */

typedef struct {
    bool is_sra_mode;
    const char *target_path;       /* .env path (ROM mode) or .sra path (SRA mode) */
    const char *rom_path;          /* ROM path (ROM mode only) */
    const char *assigned_sra_path; /* Optional 128KB .sra path for quick jump */
    config_bootenv_mode_t mode;    /* ROM mode: Off / Override / Clear */
    bootenv_status_t sra_status;   /* SRA mode: parsed status of bytes 0..511 */
    bool env_exists;               /* ROM mode: whether .env file exists */
    bool modified;
    bool cleared_sra;              /* SRA mode: user explicitly cleared header */
} bootenv_editor_ctx_t;

static void bootenv_row_cb(int index, char *left_buf, size_t left_size,
                           char *right_buf, size_t right_size,
                           uint32_t *fg_color, void *user_data)
{
    const bootenv_list_t *bl = (const bootenv_list_t *)user_data;
    if (index < 0 || index >= bl->count) {
        left_buf[0] = '\0';
        right_buf[0] = '\0';
        *fg_color = UI_COL_TEXT;
        return;
    }

    const bootenv_var_t *v = &bl->vars[index];
    romfs_mgr_safe_copy(left_buf, left_size, v->key);
    romfs_mgr_safe_copy(right_buf, right_size, v->val);
    if (strcmp(v->key, "kernname") == 0 || strcmp(v->key, "Kernname") == 0) {
        *fg_color = UI_COL_TEXT_OK;
    } else {
        *fg_color = UI_COL_TEXT;
    }
}

static void show_bootenv_help(bool is_sra_mode)
{
    static const char help_rom[] =
        "# IP64 Boot Environment (Per-ROM)\n"
        "{y}A / Enter / Click{w} Edit selected variable value\n"
        "{y}C-Dn / Tab / F2{w}   Actions menu (Add, Preset, Mode, Save)\n"
        "{y}Right-Click{w}       Actions menu\n"
        "{y}B / Z{w}             Back (prompts to save changes)\n"
        "\n"
        "# Override Modes (applied at launch)\n"
        "{y}Off (.sra){w}        Pass .sra bytes 0..511 untouched\n"
        "{y}Override (.env){w}   Inject /saves/<rom>.env into SRAM 0..511\n"
        "{y}Clear (0..511){w}    Zero SRAM 0..511 (suppress .sra header)\n"
        "\n"
        "# Format (IP64ENV1)\n"
        "Requires {c}SRAM 1Mbit (128 KiB){w}. Bytes 512..131071 stay untouched.\n"
        "Max payload: {y}496 bytes{w}, printable ASCII {c}name=value{w}.\n"
        "{y}kernname=/unix...{w} (max 99 chars) selects guest ELF.\n";

    static const char help_sra[] =
        "# IP64 Boot Environment (.sra Direct)\n"
        "{y}A / Enter / Click{w} Edit selected variable value\n"
        "{y}C-Dn / Tab / F2{w}   Actions menu (Add, Preset, Clear, Save)\n"
        "{y}Right-Click{w}       Actions menu\n"
        "{y}B / Z{w}             Back (prompts to save changes)\n"
        "\n"
        "# Direct .sra Editing\n"
        "Reads and writes bytes {y}0..511{w} of a 128 KiB .sra file\n"
        "(with 4-byte .sra disk byte-swap).\n"
        "Bytes {c}512..131071{w} are preserved untouched.\n"
        "Compatible with N64cart and {c}ares{w} emulator.\n"
        "\n"
        "# Format (IP64ENV1)\n"
        "Max payload: {y}496 bytes{w}, printable ASCII {c}name=value{w}.\n"
        "{y}kernname=/unix...{w} (max 99 chars) selects guest ELF.\n";

    ui_textbox_show("IP64 BootEnv Help", is_sra_mode ? help_sra : help_rom);
}

static bool add_var_interactive(bootenv_list_t *bl)
{
    char key[BOOTENV_KEY_MAX] = { 0 };
    if (!ui_input_text_typed("Variable Name (e.g. kernname)", key, sizeof(key),
                             UI_INPUT_TEXT) || key[0] == '\0') {
        return false;
    }

    char val[BOOTENV_VAL_MAX] = { 0 };
    bool is_kern = (strcmp(key, "kernname") == 0 || strcmp(key, "Kernname") == 0);
    if (is_kern) {
        romfs_mgr_safe_copy(val, sizeof(val), "/unix");
    }

    char prompt[80];
    snprintf(prompt, sizeof(prompt), "Value for %s", key);
    if (!ui_input_text_typed(prompt, val, sizeof(val),
                             is_kern ? UI_INPUT_PATH : UI_INPUT_TEXT)) {
        return false;
    }

    char err[64];
    if (!bootenv_set_var(bl, -1, key, val, err, sizeof(err))) {
        ui_msgbox_error("Invalid Variable", err, NULL);
        return false;
    }
    return true;
}

static bool preset_kernname_interactive(bootenv_list_t *bl, int *out_idx)
{
    int idx = bootenv_find_kernname(bl);
    char val[BOOTENV_VAL_MAX];
    if (idx >= 0) {
        romfs_mgr_safe_copy(val, sizeof(val), bl->vars[idx].val);
    } else {
        romfs_mgr_safe_copy(val, sizeof(val), "/unix");
    }

    if (!ui_input_text_typed("kernname (must start with /unix)", val, sizeof(val),
                             UI_INPUT_PATH)) {
        return false;
    }

    char err[64];
    if (!bootenv_set_var(bl, idx, "kernname", val, err, sizeof(err))) {
        ui_msgbox_error("Invalid kernname", err, NULL);
        return false;
    }

    if (out_idx) {
        *out_idx = (idx >= 0) ? idx : (bl->count - 1);
    }
    return true;
}

static bool edit_var_value_interactive(bootenv_list_t *bl, int idx)
{
    if (idx < 0 || idx >= bl->count) {
        return false;
    }

    char val[BOOTENV_VAL_MAX];
    romfs_mgr_safe_copy(val, sizeof(val), bl->vars[idx].val);

    char prompt[80];
    snprintf(prompt, sizeof(prompt), "Value for %s", bl->vars[idx].key);
    bool is_kern = (strcmp(bl->vars[idx].key, "kernname") == 0 ||
                    strcmp(bl->vars[idx].key, "Kernname") == 0);
    if (!ui_input_text_typed(prompt, val, sizeof(val),
                             is_kern ? UI_INPUT_PATH : UI_INPUT_TEXT)) {
        return false;
    }

    char err[64];
    if (!bootenv_set_var(bl, idx, bl->vars[idx].key, val, err, sizeof(err))) {
        ui_msgbox_error("Invalid Value", err, NULL);
        return false;
    }
    return true;
}

static bool rename_var_key_interactive(bootenv_list_t *bl, int idx)
{
    if (idx < 0 || idx >= bl->count) {
        return false;
    }

    char key[BOOTENV_KEY_MAX];
    romfs_mgr_safe_copy(key, sizeof(key), bl->vars[idx].key);

    if (!ui_input_text_typed("Rename Variable Key", key, sizeof(key),
                             UI_INPUT_TEXT) || key[0] == '\0') {
        return false;
    }

    char err[64];
    if (!bootenv_set_var(bl, idx, key, bl->vars[idx].val, err, sizeof(err))) {
        ui_msgbox_error("Invalid Key", err, NULL);
        return false;
    }
    return true;
}

static bool save_bootenv_ctx(bootenv_editor_ctx_t *ctx, const bootenv_list_t *bl)
{
    if (config_get()->protect_files) {
        ui_msgbox_info("Protected", "Protect Files is enabled in Settings.",
                       "Disable it to save changes.");
        return false;
    }

    if (ctx->is_sra_mode) {
        if (ctx->sra_status == BOOTENV_STATUS_NO_MAGIC) {
            if (!ui_msgbox_confirm("Overwrite Bytes 0..511?",
                                   "This .sra has non-IP64 data in 0..511.",
                                   "Overwrite header anyway?")) {
                return false;
            }
        }
        ui_msgbox_status_show("IP64 BootEnv", "Updating .sra header...");
        if (!bootenv_save_sra_file(ctx->target_path, bl, false)) {
            ui_msgbox_error("Save Error", "Failed to write .sra file!", ctx->target_path);
            return false;
        }
        ctx->sra_status = (bl->count > 0) ? BOOTENV_STATUS_OK : BOOTENV_STATUS_EMPTY;
        ctx->modified = false;
        return true;
    }

    ui_msgbox_status_show("IP64 BootEnv", "Saving .env file...");
    if (bl->count == 0 && ctx->mode == CONFIG_BOOTENV_OFF) {
        if (ctx->env_exists) {
            bootenv_delete_env_file(ctx->target_path);
            ctx->env_exists = false;
        }
        ctx->modified = false;
        return true;
    }

    if (!bootenv_save_env_file(ctx->target_path, bl)) {
        ui_msgbox_error("Save Error", "Failed to save .env file!", ctx->target_path);
        return false;
    }
    ctx->env_exists = true;
    ctx->modified = false;
    return true;
}

static void draw_bootenv_header(display_context_t disp, const ui_window_t *win,
                                const bootenv_editor_ctx_t *ctx, const bootenv_list_t *bl)
{
    int cx = ui_window_content_x(win);
    int cy = ui_window_content_y(win);
    int cw = ui_window_content_w(win);

    const char *line1 = ctx->is_sra_mode ? ctx->target_path : romfs_mgr_basename(ctx->rom_path);
    ui_draw_text_clipped(disp, cx, cy, cw, UI_FONT_H + 2, 0, line1, UI_COL_TEXT);

    char line2[ROMFS_MGR_PATH_MAX + 48];
    uint32_t col2 = UI_COL_TEXT_DIM;
    if (ctx->is_sra_mode) {
        snprintf(line2, sizeof(line2), "Direct .sra (0..511)  [%s]",
                 bootenv_status_label(ctx->sra_status));
        if (ctx->sra_status == BOOTENV_STATUS_NO_MAGIC ||
                ctx->sra_status == BOOTENV_STATUS_INVALID) {
            col2 = UI_COL_TEXT_ERR;
        } else if (ctx->sra_status == BOOTENV_STATUS_OK) {
            col2 = UI_COL_TEXT_OK;
        }
    } else {
        snprintf(line2, sizeof(line2), "Mode: %s  File: %s",
                 config_bootenv_mode_label(ctx->mode),
                 romfs_mgr_basename(ctx->target_path));
        if (ctx->mode == CONFIG_BOOTENV_OVERRIDE) {
            col2 = UI_COL_TEXT_OK;
        } else if (ctx->mode == CONFIG_BOOTENV_CLEAR) {
            col2 = UI_COL_TEXT_ACCENT;
        }
    }

    (void)bl;
    ui_draw_text_clipped(disp, cx, cy + 11, cw, UI_FONT_H + 2, 0, line2, col2);
    ui_draw_box(disp, win->x + 1, cy + 22, win->w - 2, 1, UI_COL_DIVIDER);
}

static void format_bootenv_preview(const bootenv_editor_ctx_t *ctx, const bootenv_list_t *bl,
                                   int selected, char *buf, size_t size)
{
    if (bl->count <= 0 || selected < 0 || selected >= bl->count) {
        if (!ctx->is_sra_mode && ctx->mode == CONFIG_BOOTENV_CLEAR) {
            snprintf(buf, size, "Header 0..511 will be zeroed on ROM launch");
        } else {
            snprintf(buf, size, "Press C-Dn / Right-Click -> Add or Set kernname");
        }
        return;
    }

    const bootenv_var_t *v = &bl->vars[selected];
    snprintf(buf, size, "%s=%s", v->key, v->val);
}

static bool bootenv_editor_run(bootenv_editor_ctx_t *ctx)
{
    bool any_saved = false;
    config_bootenv_mode_t orig_mode = ctx->mode;

    enum {
        BE_F_EDIT = 1,
        BE_F_MENU = 2,
        BE_F_HELP = 3,
        BE_F_BACK = 4,
    };
    const ui_footer_btn_t footer_btns[] = {
        { "A:Edit", BE_F_EDIT, NULL, NULL },
        { "C-Dn:Menu", BE_F_MENU, NULL, NULL },
        { "C-Up:Help", BE_F_HELP, NULL, NULL },
        { "B:Back", BE_F_BACK, NULL, NULL },
    };

    char title_right[24];
    ui_window_t win = {
        .x = 12,
        .y = 14,
        .w = 296,
        .h = 212,
        .title = ctx->is_sra_mode ? "IP64 BootEnv (.sra)" : "IP64 BootEnv",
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
    ui_list_init(&list, g_bootenv.count, BENV_VISIBLE_ROWS);

    size_t prev_bytes = (size_t)-1;
    bool prev_mod = !ctx->modified;
    ui_dirty_all();

    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            if (ctx->is_sra_mode) {
                bootenv_load_sra_file(ctx->target_path, &g_bootenv, &ctx->sra_status);
            } else {
                bootenv_load_env_file(ctx->target_path, &g_bootenv, &ctx->env_exists);
            }
            ui_list_set_count(&list, g_bootenv.count);
            ctx->modified = false;
            prev_bytes = (size_t)-1;
            ui_dirty_all();
        }

        int fbtn = ui_window_handle_footer_click(&win, &in);
        if (fbtn == BE_F_EDIT) {
            in.pressed.a = 1;
        } else if (fbtn == BE_F_MENU) {
            in.pressed.c_down = 1;
        } else if (fbtn == BE_F_HELP) {
            in.pressed.c_up = 1;
        } else if (fbtn == BE_F_BACK) {
            in.pressed.b = 1;
        }

        if (in.pressed.b || in.pressed.z) {
            if (ctx->modified && !config_get()->protect_files) {
                if (ui_msgbox_confirm("Save BootEnv?", "Save variable changes?", ctx->target_path)) {
                    if (save_bootenv_ctx(ctx, &g_bootenv)) {
                        any_saved = true;
                    }
                }
            }
            break;
        }

        if (in.pressed.c_up) {
            show_bootenv_help(ctx->is_sra_mode);
            ui_dirty_all();
            continue;
        }

        if (g_bootenv.count > 0) {
            if (ui_list_handle_input_dirty(&list, &in, cx, cy, cw, BENV_ROW_H)) {
                ui_dirty_add(cx, hint_y - 1, cw, 11);
            }

            bool mouse_edit = false;
            if (in.mouse.left_pressed) {
                int hit = ui_list_hit_test(&list, cx, cy, cw, BENV_ROW_H, in.mouse.x, in.mouse.y);
                if (hit >= 0) {
                    bool was_sel = (hit == list.selected);
                    if (ui_list_select_dirty(&list, hit, cx, cy, cw, BENV_ROW_H)) {
                        ui_dirty_add(cx, hint_y - 1, cw, 11);
                    }
                    if (was_sel || in.mouse.left_dblclick) {
                        mouse_edit = true;
                    }
                }
            }

            if (in.pressed.a || mouse_edit) {
                if (edit_var_value_interactive(&g_bootenv, list.selected)) {
                    ctx->modified = true;
                    if (!ctx->is_sra_mode && ctx->mode == CONFIG_BOOTENV_OFF) {
                        ctx->mode = CONFIG_BOOTENV_OVERRIDE;
                    }
                }
                ui_dirty_all();
            } else if ((in.kbd.key == KBD_KEY_BACKSPACE || in.kbd.key == KBD_KEY_F8) && !in.kbd.repeat) {
                if (list.selected >= 0 && list.selected < g_bootenv.count &&
                        ui_msgbox_confirm("Delete Variable", "Remove this variable?",
                                          g_bootenv.vars[list.selected].key)) {
                    bootenv_delete_var(&g_bootenv, list.selected);
                    ctx->modified = true;
                    ui_list_set_count(&list, g_bootenv.count);
                    ui_dirty_all();
                }
            }

            ui_list_step_marquee(&list, cx, cy, cw, BENV_ROW_H, bootenv_row_cb, &g_bootenv);
        } else if (in.pressed.a) {
            /* Convenient shortcut on empty list: set kernname=/unix */
            int new_idx = 0;
            if (preset_kernname_interactive(&g_bootenv, &new_idx)) {
                ctx->modified = true;
                if (!ctx->is_sra_mode && ctx->mode != CONFIG_BOOTENV_OVERRIDE) {
                    ctx->mode = CONFIG_BOOTENV_OVERRIDE;
                }
                ui_list_set_count(&list, g_bootenv.count);
                ui_list_select(&list, new_idx);
            }
            ui_dirty_all();
        }

        bool open_menu = in.pressed.c_down || in.mouse.right_pressed ||
                         in.kbd.key == KBD_KEY_TAB || in.kbd.key == KBD_KEY_F2;
        if (open_menu) {
            enum {
                ACT_ADD = 0,
                ACT_KERNNAME,
                ACT_EDIT_VAL,
                ACT_RENAME_KEY,
                ACT_DELETE,
                ACT_MODE_OVERRIDE,
                ACT_MODE_CLEAR,
                ACT_MODE_OFF,
                ACT_CLEAR_SRA,
                ACT_EDIT_SRA,
                ACT_SAVE,
                ACT_EDIT_TEXT,
                ACT_HELP,
            };
            const char *items[12];
            int acts[12];
            int item_count = 0;
            bool prot = config_get()->protect_files;

            items[item_count] = "Set kernname=/unix...";
            acts[item_count++] = ACT_KERNNAME;

            items[item_count] = "Add Variable...";
            acts[item_count++] = ACT_ADD;

            if (g_bootenv.count > 0) {
                items[item_count] = "Edit Value...";
                acts[item_count++] = ACT_EDIT_VAL;

                items[item_count] = "Rename Key...";
                acts[item_count++] = ACT_RENAME_KEY;

                items[item_count] = "Delete Variable";
                acts[item_count++] = ACT_DELETE;
            }

            if (!ctx->is_sra_mode) {
                if (ctx->mode != CONFIG_BOOTENV_OVERRIDE) {
                    items[item_count] = "Mode: Override (.env)";
                    acts[item_count++] = ACT_MODE_OVERRIDE;
                }
                if (ctx->mode != CONFIG_BOOTENV_CLEAR) {
                    items[item_count] = "Mode: Clear 0..511";
                    acts[item_count++] = ACT_MODE_CLEAR;
                }
                if (ctx->mode != CONFIG_BOOTENV_OFF) {
                    items[item_count] = "Mode: Off (Use .sra)";
                    acts[item_count++] = ACT_MODE_OFF;
                }
                if (ctx->assigned_sra_path && ctx->assigned_sra_path[0] != '\0') {
                    items[item_count] = "Edit Assigned .sra...";
                    acts[item_count++] = ACT_EDIT_SRA;
                }
            } else {
                items[item_count] = "Clear Header (0..511)";
                acts[item_count++] = ACT_CLEAR_SRA;
            }

            if (!prot) {
                items[item_count] = "Save Changes";
                acts[item_count++] = ACT_SAVE;
            }

            if (!ctx->is_sra_mode && !prot && keyboard_is_connected()) {
                items[item_count] = "Edit .env in Text Editor";
                acts[item_count++] = ACT_EDIT_TEXT;
            }

            items[item_count] = "Help";
            acts[item_count++] = ACT_HELP;

            int choice = ui_popup_run("BootEnv Actions", items, item_count);
            if (choice >= 0 && choice < item_count) {
                switch (acts[choice]) {
                case ACT_KERNNAME: {
                    int new_idx = 0;
                    if (preset_kernname_interactive(&g_bootenv, &new_idx)) {
                        ctx->modified = true;
                        if (!ctx->is_sra_mode && ctx->mode != CONFIG_BOOTENV_OVERRIDE) {
                            ctx->mode = CONFIG_BOOTENV_OVERRIDE;
                        }
                        ui_list_set_count(&list, g_bootenv.count);
                        ui_list_select(&list, new_idx);
                    }
                    break;
                }
                case ACT_ADD:
                    if (add_var_interactive(&g_bootenv)) {
                        ctx->modified = true;
                        if (!ctx->is_sra_mode && ctx->mode != CONFIG_BOOTENV_OVERRIDE) {
                            ctx->mode = CONFIG_BOOTENV_OVERRIDE;
                        }
                        ui_list_set_count(&list, g_bootenv.count);
                        ui_list_select(&list, g_bootenv.count - 1);
                    }
                    break;
                case ACT_EDIT_VAL:
                    if (edit_var_value_interactive(&g_bootenv, list.selected)) {
                        ctx->modified = true;
                    }
                    break;
                case ACT_RENAME_KEY:
                    if (rename_var_key_interactive(&g_bootenv, list.selected)) {
                        ctx->modified = true;
                    }
                    break;
                case ACT_DELETE:
                    if (list.selected >= 0 && list.selected < g_bootenv.count &&
                            ui_msgbox_confirm("Delete Variable", "Remove this variable?",
                                              g_bootenv.vars[list.selected].key)) {
                        bootenv_delete_var(&g_bootenv, list.selected);
                        ctx->modified = true;
                        ui_list_set_count(&list, g_bootenv.count);
                    }
                    break;
                case ACT_MODE_OVERRIDE:
                    ctx->mode = CONFIG_BOOTENV_OVERRIDE;
                    break;
                case ACT_MODE_CLEAR:
                    ctx->mode = CONFIG_BOOTENV_CLEAR;
                    break;
                case ACT_MODE_OFF:
                    ctx->mode = CONFIG_BOOTENV_OFF;
                    break;
                case ACT_CLEAR_SRA:
                    if (ui_msgbox_confirm("Clear BootEnv Header",
                                          "Zero bytes 0..511 of this .sra?",
                                          "Bytes 512..131071 stay intact.")) {
                        bootenv_init(&g_bootenv);
                        ctx->modified = true;
                        ctx->cleared_sra = true;
                        ui_list_set_count(&list, 0);
                    }
                    break;
                case ACT_EDIT_SRA: {
                    /* Preserve current ROM list across nested .sra editor */
                    static bootenv_list_t saved_list;
                    saved_list = g_bootenv;
                    screen_bootenv_open_sra(ctx->assigned_sra_path);
                    g_bootenv = saved_list;
                    ui_list_set_count(&list, g_bootenv.count);
                    break;
                }
                case ACT_SAVE:
                    if (save_bootenv_ctx(ctx, &g_bootenv)) {
                        any_saved = true;
                        ui_msgbox_info("Saved", "Boot environment saved!", ctx->target_path);
                    }
                    break;
                case ACT_EDIT_TEXT: {
                    if (ctx->modified && g_bootenv.count > 0) {
                        save_bootenv_ctx(ctx, &g_bootenv);
                    }
                    if (!ctx->env_exists) {
                        romfs_mgr_ensure_parent_dir(ctx->target_path);
                    }
                    char api_path[ROMFS_MGR_PATH_MAX];
                    romfs_mgr_build_api_path(ctx->target_path, api_path, sizeof(api_path));
                    screen_editor_open(api_path, !ctx->env_exists);
                    bootenv_load_env_file(ctx->target_path, &g_bootenv, &ctx->env_exists);
                    ui_list_set_count(&list, g_bootenv.count);
                    ctx->modified = false;
                    any_saved = true;
                    break;
                }
                case ACT_HELP:
                    show_bootenv_help(ctx->is_sra_mode);
                    break;
                }
            }
            prev_bytes = (size_t)-1;
            ui_dirty_all();
        }

        size_t cur_bytes = bootenv_payload_size(&g_bootenv);
        if (cur_bytes != prev_bytes || ctx->modified != prev_mod) {
            prev_bytes = cur_bytes;
            prev_mod = ctx->modified;
            snprintf(title_right, sizeof(title_right), "%s%u/%u B",
                     ctx->modified ? "*" : "",
                     (unsigned)cur_bytes, (unsigned)BOOTENV_CAPACITY);
            ui_dirty_add(win.x + win.w - 96, win.y + 1, 95, 16);
        }

        if (ui_dirty_is_view_pending()) {
            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                if (frame.full_redraw) {
                    ui_window_draw_root(frame.disp, &win);
                    draw_bootenv_header(frame.disp, &win, ctx, &g_bootenv);
                    ui_draw_box(frame.disp, win.x + 6, hint_y - 4, win.w - 12, 1, UI_COL_DIVIDER);
                } else if (ui_render_rect_dirty(&frame, win.x + win.w - 96, win.y + 1, 95, 16)) {
                    ui_window_redraw_title_right(frame.disp, &win, 96);
                }

                if (g_bootenv.count > 0) {
                    ui_list_draw_partial(&frame, &win, &list, cx, cy, cw, BENV_ROW_H,
                                         bootenv_row_cb, &g_bootenv);
                } else if (frame.full_redraw) {
                    ui_draw_text_centered(frame.disp, cx, cw, cy + 32,
                                          "No IP64 boot variables defined", UI_COL_TEXT_DIM);
                    ui_draw_text_centered(frame.disp, cx, cw, cy + 48,
                                          "Press A to set kernname=/unix", UI_COL_TEXT_ACCENT);
                    ui_draw_text_centered(frame.disp, cx, cw, cy + 62,
                                          "or C-Dn / Right-Click for Menu", UI_COL_TEXT_DIM);
                }

                if (ui_render_rect_dirty(&frame, cx, hint_y - 1, cw, 11)) {
                    char hint_str[80];
                    format_bootenv_preview(ctx, &g_bootenv, list.selected,
                                           hint_str, sizeof(hint_str));
                    if (!frame.full_redraw) {
                        ui_window_clear_rect(frame.disp, &win, cx, hint_y - 1, cw, 11);
                    }
                    ui_draw_text_centered(frame.disp, cx, cw, hint_y, hint_str, UI_COL_TEXT_DIM);
                }

                ui_render_end(&frame);
            }
        }
    }

    ui_dirty_all();
    return any_saved || (ctx->mode != orig_mode);
}

bool screen_bootenv_open_sra(const char *sra_path)
{
    if (!sra_path || sra_path[0] == '\0') {
        return false;
    }

    bootenv_status_t st = BOOTENV_STATUS_INVALID;
    if (!bootenv_load_sra_file(sra_path, &g_bootenv, &st)) {
        ui_msgbox_error("IP64 BootEnv", "File must be a 128 KiB (1 Mbit) .sra!", sra_path);
        return false;
    }

    bootenv_editor_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.is_sra_mode = true;
    ctx.target_path = sra_path;
    ctx.sra_status = st;

    return bootenv_editor_run(&ctx);
}

bool screen_bootenv_open_rom(const char *rom_path, const char *assigned_sra_path,
                             config_bootenv_mode_t *mode_inout)
{
    if (!rom_path || rom_path[0] == '\0') {
        return false;
    }

    char env_path[ROMFS_MGR_PATH_MAX];
    bootenv_default_env_path(rom_path, env_path, sizeof(env_path));

    bool env_exists = false;
    bootenv_load_env_file(env_path, &g_bootenv, &env_exists);

    /* Only pass assigned_sra_path for direct editing if it is an existing 128 KiB .sra */
    const char *editable_sra = NULL;
    if (assigned_sra_path && assigned_sra_path[0] != '\0' &&
            romfs_mgr_has_ext(romfs_mgr_basename(assigned_sra_path), "SRA")) {
        romfs_file f;
        char api_sra[ROMFS_MGR_PATH_MAX];
        romfs_mgr_build_api_path(assigned_sra_path, api_sra, sizeof(api_sra));
        if (romfs_open_path(api_sra, &f, NULL) == ROMFS_NOERR) {
            if (f.entry.size == BOOTENV_SRAM_SIZE) {
                editable_sra = assigned_sra_path;
            }
            romfs_close_file(&f);
        }
    }

    bootenv_editor_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.is_sra_mode = false;
    ctx.target_path = env_path;
    ctx.rom_path = rom_path;
    ctx.assigned_sra_path = editable_sra;
    ctx.mode = mode_inout ? *mode_inout : CONFIG_BOOTENV_OFF;
    ctx.env_exists = env_exists;

    bool changed = bootenv_editor_run(&ctx);
    if (mode_inout) {
        *mode_inout = ctx.mode;
    }
    return changed;
}
