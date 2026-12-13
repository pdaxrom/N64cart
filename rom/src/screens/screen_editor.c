/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <libdragon.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "../../../fw/romfs/romfs.h"

#include "syslog.h"
#include "core/config.h"
#include "core/keyboard.h"
#include "core/romfs_mgr.h"
#include "screens/screen_editor.h"
#include "ui/ui_core.h"
#include "ui/ui_msgbox.h"
#include "ui/ui_popup.h"
#include "ui/ui_textbox.h"
#include "ui/ui_theme.h"
#include "ui/ui_window.h"

#define EDITOR_MAX_BYTES        65536
#define EDITOR_GROW_STEP        4096
#define EDITOR_ROW_H            10
#define EDITOR_VISIBLE_ROWS     17
#define EDITOR_TAB_WIDTH        2
#define EDITOR_BLINK_MS         450
#define EDITOR_COL_CUR_LINE     UI_RGBA(28, 42, 66, 160)
#define EDITOR_COL_SEL_HL       UI_RGBA(56, 140, 232, 255)
#define EDITOR_UNDO_MAX_OPS     64
#define EDITOR_UNDO_MAX_BYTES   32768
#define EDITOR_UNDO_COALESCE_MAX 64

enum {
    ED_GROUP_NONE = 0,
    ED_GROUP_TYPE = 1,
};

typedef struct {
    size_t pos;
    size_t cursor_before;
    size_t cursor_after;
    size_t del_len;
    size_t ins_len;
    char *del_data;
    char *ins_data;
    uint8_t group_kind;
} ed_undo_op_t;

static char *editor_clip_buf = NULL;
static size_t editor_clip_len = 0;

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
    size_t cursor;
    int desired_col;

    bool has_sel;
    size_t sel_anchor;
    bool mouse_dragging;

    size_t *line_starts;
    int line_count;
    int line_cap;

    ed_undo_op_t undo_ops[EDITOR_UNDO_MAX_OPS];
    int undo_top;
    int undo_count;
    int saved_undo_pos;
    size_t undo_bytes;

    int top_line;
    int left_col;
    int visible_cols;

    bool modified;
    bool is_new;
    bool saved_once;
    char path[ROMFS_MGR_PATH_MAX];
} editor_t;

static void editor_clear_sel(editor_t *ed)
{
    ed->has_sel = false;
}

static void editor_begin_sel(editor_t *ed)
{
    if (!ed->has_sel) {
        ed->has_sel = true;
        ed->sel_anchor = ed->cursor;
    }
}

static bool editor_get_sel_range(const editor_t *ed, size_t *out_start, size_t *out_end)
{
    if (!ed->has_sel || ed->sel_anchor == ed->cursor) {
        return false;
    }
    if (ed->sel_anchor < ed->cursor) {
        if (out_start) {
            *out_start = ed->sel_anchor;
        }
        if (out_end) {
            *out_end = ed->cursor;
        }
    } else {
        if (out_start) {
            *out_start = ed->cursor;
        }
        if (out_end) {
            *out_end = ed->sel_anchor;
        }
    }
    return true;
}

static bool editor_clip_set(const char *data, size_t n)
{
    if (!data || n == 0) {
        return false;
    }
    char *nb = realloc(editor_clip_buf, n + 1);
    if (!nb) {
        return false;
    }
    memcpy(nb, data, n);
    nb[n] = '\0';
    editor_clip_buf = nb;
    editor_clip_len = n;
    return true;
}

static bool editor_ensure_cap(editor_t *ed, size_t need)
{
    if (need + 1 <= ed->cap) {
        return true;
    }
    if (need > EDITOR_MAX_BYTES) {
        return false;
    }
    size_t new_cap = ed->cap ? ed->cap : EDITOR_GROW_STEP;
    while (new_cap < need + 1) {
        new_cap += EDITOR_GROW_STEP;
    }
    if (new_cap > EDITOR_MAX_BYTES + 1) {
        new_cap = EDITOR_MAX_BYTES + 1;
    }
    char *nb = realloc(ed->buf, new_cap);
    if (!nb) {
        return false;
    }
    ed->buf = nb;
    ed->cap = new_cap;
    return true;
}

static bool editor_rebuild_lines(editor_t *ed)
{
    int count = 1;
    for (size_t i = 0; i < ed->len; i++) {
        if (ed->buf[i] == '\n') {
            count++;
        }
    }

    if (count > ed->line_cap) {
        int new_cap = count + 64;
        size_t *nl = realloc(ed->line_starts, (size_t)new_cap * sizeof(size_t));
        if (!nl) {
            return false;
        }
        ed->line_starts = nl;
        ed->line_cap = new_cap;
    }

    int idx = 0;
    ed->line_starts[idx++] = 0;
    for (size_t i = 0; i < ed->len; i++) {
        if (ed->buf[i] == '\n') {
            ed->line_starts[idx++] = i + 1;
        }
    }
    ed->line_count = idx;
    return true;
}

static size_t editor_line_len(const editor_t *ed, int line)
{
    if (line < 0 || line >= ed->line_count) {
        return 0;
    }
    size_t start = ed->line_starts[line];
    size_t end = (line + 1 < ed->line_count) ? (ed->line_starts[line + 1] - 1) : ed->len;
    return (end >= start) ? (end - start) : 0;
}

static void editor_cursor_to_lc(const editor_t *ed, int *out_line, int *out_col)
{
    int lo = 0;
    int hi = ed->line_count - 1;
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        if (ed->line_starts[mid] <= ed->cursor) {
            lo = mid;
        } else {
            hi = mid - 1;
        }
    }
    if (out_line) {
        *out_line = lo;
    }
    if (out_col) {
        *out_col = (int)(ed->cursor - ed->line_starts[lo]);
    }
}

static void editor_clamp_viewport(editor_t *ed)
{
    int line = 0;
    int col = 0;
    editor_cursor_to_lc(ed, &line, &col);

    if (line < ed->top_line) {
        ed->top_line = line;
    } else if (line >= ed->top_line + EDITOR_VISIBLE_ROWS) {
        ed->top_line = line - EDITOR_VISIBLE_ROWS + 1;
    }

    int max_top = ed->line_count - EDITOR_VISIBLE_ROWS;
    if (max_top < 0) {
        max_top = 0;
    }
    if (ed->top_line > max_top) {
        ed->top_line = max_top;
    }
    if (ed->top_line < 0) {
        ed->top_line = 0;
    }

    if (col < ed->left_col) {
        ed->left_col = col;
    } else if (col >= ed->left_col + ed->visible_cols) {
        ed->left_col = col - ed->visible_cols + 1;
    }
    if (ed->left_col < 0) {
        ed->left_col = 0;
    }
}

static void editor_undo_op_free(ed_undo_op_t *op, size_t *bytes_counter)
{
    if (bytes_counter) {
        size_t sz = op->del_len + op->ins_len;
        *bytes_counter = (*bytes_counter >= sz) ? (*bytes_counter - sz) : 0;
    }
    free(op->del_data);
    free(op->ins_data);
    memset(op, 0, sizeof(*op));
}

static void editor_undo_free_all(editor_t *ed)
{
    for (int i = 0; i < ed->undo_count; i++) {
        editor_undo_op_free(&ed->undo_ops[i], &ed->undo_bytes);
    }
    ed->undo_top = 0;
    ed->undo_count = 0;
    ed->undo_bytes = 0;
}

static void editor_undo_break_group(editor_t *ed)
{
    if (ed->undo_top > 0) {
        ed->undo_ops[ed->undo_top - 1].group_kind = ED_GROUP_NONE;
    }
}

static void editor_undo_push(editor_t *ed, size_t pos, size_t cursor_before, size_t cursor_after,
                             const char *del_src, size_t del_len,
                             const char *ins_src, size_t ins_len, uint8_t group_kind)
{
    /* Discard any redo tail beyond undo_top */
    for (int i = ed->undo_top; i < ed->undo_count; i++) {
        editor_undo_op_free(&ed->undo_ops[i], &ed->undo_bytes);
    }
    ed->undo_count = ed->undo_top;
    if (ed->saved_undo_pos > ed->undo_top) {
        ed->saved_undo_pos = -1;
    }

    /* Coalesce consecutive single-char typing within a word */
    if (group_kind == ED_GROUP_TYPE && del_len == 0 && ins_len == 1 && ed->undo_top > 0) {
        ed_undo_op_t *prev = &ed->undo_ops[ed->undo_top - 1];
        if (prev->group_kind == ED_GROUP_TYPE && prev->del_len == 0 &&
                prev->pos + prev->ins_len == pos &&
                prev->ins_len < EDITOR_UNDO_COALESCE_MAX &&
                ed->undo_bytes + 1 <= EDITOR_UNDO_MAX_BYTES) {
            char *nb = realloc(prev->ins_data, prev->ins_len + 1);
            if (nb) {
                nb[prev->ins_len] = ins_src[0];
                prev->ins_data = nb;
                prev->ins_len++;
                prev->cursor_after = cursor_after;
                ed->undo_bytes++;
                return;
            }
        }
    }

    size_t op_bytes = del_len + ins_len;
    if (op_bytes > EDITOR_UNDO_MAX_BYTES) {
        /* Single edit too huge for undo history: clear history so undo never corrupts state */
        editor_undo_free_all(ed);
        ed->saved_undo_pos = -1;
        return;
    }

    /* Evict oldest entries while full or over memory budget */
    while (ed->undo_top >= EDITOR_UNDO_MAX_OPS ||
           (ed->undo_top > 0 && ed->undo_bytes + op_bytes > EDITOR_UNDO_MAX_BYTES)) {
        editor_undo_op_free(&ed->undo_ops[0], &ed->undo_bytes);
        memmove(&ed->undo_ops[0], &ed->undo_ops[1],
                (size_t)(ed->undo_top - 1) * sizeof(ed_undo_op_t));
        memset(&ed->undo_ops[ed->undo_top - 1], 0, sizeof(ed_undo_op_t));
        ed->undo_top--;
        ed->undo_count = ed->undo_top;
        if (ed->saved_undo_pos > 0) {
            ed->saved_undo_pos--;
        } else if (ed->saved_undo_pos == 0) {
            ed->saved_undo_pos = -1;
        }
    }

    char *del_copy = NULL;
    char *ins_copy = NULL;
    if (del_len > 0) {
        del_copy = malloc(del_len);
        if (!del_copy) {
            editor_undo_free_all(ed);
            ed->saved_undo_pos = -1;
            return;
        }
        memcpy(del_copy, del_src, del_len);
    }
    if (ins_len > 0) {
        ins_copy = malloc(ins_len);
        if (!ins_copy) {
            free(del_copy);
            editor_undo_free_all(ed);
            ed->saved_undo_pos = -1;
            return;
        }
        memcpy(ins_copy, ins_src, ins_len);
    }

    ed_undo_op_t *op = &ed->undo_ops[ed->undo_top++];
    op->pos = pos;
    op->cursor_before = cursor_before;
    op->cursor_after = cursor_after;
    op->del_len = del_len;
    op->ins_len = ins_len;
    op->del_data = del_copy;
    op->ins_data = ins_copy;
    op->group_kind = group_kind;
    ed->undo_count = ed->undo_top;
    ed->undo_bytes += op_bytes;
}

static bool editor_apply_edit(editor_t *ed, size_t pos, size_t del_len,
                              const char *ins_data, size_t ins_len,
                              uint8_t group_kind, bool record_undo)
{
    if (pos > ed->len) {
        return false;
    }
    if (del_len > ed->len - pos) {
        del_len = ed->len - pos;
    }
    if (del_len == 0 && ins_len == 0) {
        return false;
    }

    size_t new_len = ed->len - del_len + ins_len;
    if (!editor_ensure_cap(ed, new_len)) {
        return false;
    }

    size_t cursor_before = ed->cursor;
    size_t cursor_after = pos + ins_len;
    if (record_undo) {
        editor_undo_push(ed, pos, cursor_before, cursor_after,
                         ed->buf + pos, del_len, ins_data, ins_len, group_kind);
    }

    if (ins_len != del_len) {
        memmove(ed->buf + pos + ins_len, ed->buf + pos + del_len,
                ed->len - (pos + del_len) + 1);
    }
    if (ins_len > 0 && ins_data) {
        memcpy(ed->buf + pos, ins_data, ins_len);
    }
    ed->len = new_len;
    ed->buf[ed->len] = '\0';
    ed->cursor = cursor_after;
    ed->has_sel = false;
    ed->modified = ed->is_new || (ed->undo_top != ed->saved_undo_pos);
    editor_rebuild_lines(ed);
    editor_cursor_to_lc(ed, NULL, &ed->desired_col);
    editor_clamp_viewport(ed);
    return true;
}

static bool editor_undo(editor_t *ed)
{
    if (ed->undo_top <= 0) {
        return false;
    }
    ed_undo_op_t *op = &ed->undo_ops[--ed->undo_top];
    if (!editor_apply_edit(ed, op->pos, op->ins_len, op->del_data, op->del_len,
                           ED_GROUP_NONE, false)) {
        ed->undo_top++;
        return false;
    }
    ed->cursor = (op->cursor_before <= ed->len) ? op->cursor_before : ed->len;
    ed->modified = ed->is_new || (ed->undo_top != ed->saved_undo_pos);
    editor_cursor_to_lc(ed, NULL, &ed->desired_col);
    editor_clamp_viewport(ed);
    return true;
}

static bool editor_redo(editor_t *ed)
{
    if (ed->undo_top >= ed->undo_count) {
        return false;
    }
    ed_undo_op_t *op = &ed->undo_ops[ed->undo_top++];
    if (!editor_apply_edit(ed, op->pos, op->del_len, op->ins_data, op->ins_len,
                           ED_GROUP_NONE, false)) {
        ed->undo_top--;
        return false;
    }
    ed->cursor = (op->cursor_after <= ed->len) ? op->cursor_after : ed->len;
    ed->modified = ed->is_new || (ed->undo_top != ed->saved_undo_pos);
    editor_cursor_to_lc(ed, NULL, &ed->desired_col);
    editor_clamp_viewport(ed);
    return true;
}

static bool editor_delete_selection(editor_t *ed)
{
    size_t s = 0;
    size_t e = 0;
    if (!editor_get_sel_range(ed, &s, &e)) {
        ed->has_sel = false;
        return false;
    }
    return editor_apply_edit(ed, s, e - s, NULL, 0, ED_GROUP_NONE, true);
}

static bool editor_copy_action(editor_t *ed, bool do_cut)
{
    size_t s = 0;
    size_t e = 0;
    if (editor_get_sel_range(ed, &s, &e)) {
        if (!editor_clip_set(ed->buf + s, e - s)) {
            return false;
        }
        if (do_cut) {
            return editor_delete_selection(ed);
        }
        return true;
    }

    /* No selection: copy (or cut) the entire current line */
    int line = 0;
    editor_cursor_to_lc(ed, &line, NULL);
    s = ed->line_starts[line];
    e = (line + 1 < ed->line_count) ? ed->line_starts[line + 1] : ed->len;
    if (e <= s) {
        return false;
    }
    if (!editor_clip_set(ed->buf + s, e - s)) {
        return false;
    }
    if (do_cut) {
        return editor_apply_edit(ed, s, e - s, NULL, 0, ED_GROUP_NONE, true);
    }
    return true;
}

static bool editor_insert_bytes(editor_t *ed, const char *data, size_t n, uint8_t group_kind)
{
    if (!data || n == 0) {
        return false;
    }
    size_t s = 0;
    size_t e = 0;
    if (editor_get_sel_range(ed, &s, &e)) {
        return editor_apply_edit(ed, s, e - s, data, n, ED_GROUP_NONE, true);
    }
    return editor_apply_edit(ed, ed->cursor, 0, data, n, group_kind, true);
}

static bool editor_paste_action(editor_t *ed)
{
    if (!editor_clip_buf || editor_clip_len == 0) {
        return false;
    }
    if (!editor_insert_bytes(ed, editor_clip_buf, editor_clip_len, ED_GROUP_NONE)) {
        ui_msgbox_error("Paste Failed", "File size limit reached (64 KB)", NULL);
        return false;
    }
    return true;
}

static bool editor_backspace(editor_t *ed)
{
    if (editor_delete_selection(ed)) {
        return true;
    }
    if (ed->cursor == 0) {
        return false;
    }
    return editor_apply_edit(ed, ed->cursor - 1, 1, NULL, 0, ED_GROUP_NONE, true);
}

static bool editor_delete_forward(editor_t *ed)
{
    if (editor_delete_selection(ed)) {
        return true;
    }
    if (ed->cursor >= ed->len) {
        return false;
    }
    return editor_apply_edit(ed, ed->cursor, 1, NULL, 0, ED_GROUP_NONE, true);
}

static bool editor_delete_line(editor_t *ed)
{
    int line = 0;
    editor_cursor_to_lc(ed, &line, NULL);

    size_t start = ed->line_starts[line];
    size_t end = (line + 1 < ed->line_count) ? ed->line_starts[line + 1] : ed->len;
    if (end > start) {
        editor_clip_set(ed->buf + start, end - start);
    }
    if (end == start && line > 0) {
        /* Empty trailing line: remove preceding newline */
        start--;
    }
    if (end <= start) {
        return false;
    }

    return editor_apply_edit(ed, start, end - start, NULL, 0, ED_GROUP_NONE, true);
}

static void editor_move_vertical(editor_t *ed, int delta, bool extend_sel)
{
    editor_undo_break_group(ed);
    if (extend_sel) {
        editor_begin_sel(ed);
    } else {
        editor_clear_sel(ed);
    }
    int line = 0;
    editor_cursor_to_lc(ed, &line, NULL);
    int target = line + delta;
    if (target < 0) {
        target = 0;
    } else if (target >= ed->line_count) {
        target = ed->line_count - 1;
    }
    size_t llen = editor_line_len(ed, target);
    int col = ed->desired_col;
    if (col > (int)llen) {
        col = (int)llen;
    }
    if (col < 0) {
        col = 0;
    }
    ed->cursor = ed->line_starts[target] + (size_t)col;
    if (extend_sel && ed->cursor == ed->sel_anchor) {
        ed->has_sel = false;
    }
    editor_clamp_viewport(ed);
}

static void editor_move_horizontal(editor_t *ed, int delta, bool extend_sel)
{
    editor_undo_break_group(ed);
    if (extend_sel) {
        editor_begin_sel(ed);
    } else {
        size_t s = 0;
        size_t e = 0;
        if (editor_get_sel_range(ed, &s, &e)) {
            ed->cursor = (delta < 0) ? s : e;
            ed->has_sel = false;
            editor_cursor_to_lc(ed, NULL, &ed->desired_col);
            editor_clamp_viewport(ed);
            return;
        }
        editor_clear_sel(ed);
    }
    if (delta < 0) {
        if (ed->cursor > 0) {
            ed->cursor--;
        }
    } else if (delta > 0) {
        if (ed->cursor < ed->len) {
            ed->cursor++;
        }
    }
    if (extend_sel && ed->cursor == ed->sel_anchor) {
        ed->has_sel = false;
    }
    editor_cursor_to_lc(ed, NULL, &ed->desired_col);
    editor_clamp_viewport(ed);
}

static void editor_move_line_edge(editor_t *ed, bool to_end, bool extend_sel)
{
    editor_undo_break_group(ed);
    if (extend_sel) {
        editor_begin_sel(ed);
    } else {
        editor_clear_sel(ed);
    }
    int line = 0;
    editor_cursor_to_lc(ed, &line, NULL);
    if (to_end) {
        ed->cursor = ed->line_starts[line] + editor_line_len(ed, line);
    } else {
        ed->cursor = ed->line_starts[line];
    }
    if (extend_sel && ed->cursor == ed->sel_anchor) {
        ed->has_sel = false;
    }
    editor_cursor_to_lc(ed, NULL, &ed->desired_col);
    editor_clamp_viewport(ed);
}

static bool editor_load_file(editor_t *ed, const char *api_path)
{
    romfs_file file;
    memset(&file, 0, sizeof(file));
    uint32_t err = romfs_open_path(api_path, &file, NULL);
    if (err != ROMFS_NOERR) {
        ui_msgbox_error("Open Failed", romfs_strerror(err), romfs_mgr_basename(api_path));
        return false;
    }

    uint32_t raw_size = file.entry.size;
    if (raw_size > EDITOR_MAX_BYTES) {
        romfs_close_file(&file);
        char msg[48];
        snprintf(msg, sizeof(msg), "File too large (max %u KB)",
                 (unsigned)(EDITOR_MAX_BYTES / 1024));
        ui_msgbox_error("Text Editor", msg, romfs_mgr_basename(api_path));
        return false;
    }

    if (!editor_ensure_cap(ed, raw_size)) {
        romfs_close_file(&file);
        ui_msgbox_error("Text Editor", "Out of memory", romfs_mgr_basename(api_path));
        return false;
    }

    uint32_t got = 0;
    if (raw_size > 0) {
        got = romfs_read_file(ed->buf, raw_size, &file);
    }
    romfs_close_file(&file);

    /* Normalize CRLF/CR to LF and sanitize embedded NUL bytes */
    size_t dst = 0;
    for (uint32_t i = 0; i < got; i++) {
        char c = ed->buf[i];
        if (c == '\r') {
            if (i + 1 < got && ed->buf[i + 1] == '\n') {
                i++;
            }
            ed->buf[dst++] = '\n';
        } else if (c == '\0') {
            ed->buf[dst++] = ' ';
        } else {
            ed->buf[dst++] = c;
        }
    }
    ed->buf[dst] = '\0';
    ed->len = dst;
    ed->cursor = 0;
    ed->desired_col = 0;
    ed->modified = false;
    return editor_rebuild_lines(ed);
}

static bool editor_save_file(editor_t *ed)
{
    if (config_get()->protect_files) {
        ui_msgbox_error("Protected", "Protect Files is enabled", "Disable in Settings first");
        return false;
    }

    uint32_t old_sector_bytes = 0;
    romfs_entry old_entry;
    if (romfs_get_entry_path(ed->path, &old_entry) == ROMFS_NOERR) {
        if (old_entry.attr.names.type == ROMFS_TYPE_DIR) {
            ui_msgbox_error("Save Failed", "Target path is a directory", romfs_mgr_basename(ed->path));
            return false;
        }
        old_sector_bytes = (old_entry.size > 0)
            ? ((old_entry.size + ROMFS_FLASH_SECTOR - 1) & ~(uint32_t)(ROMFS_FLASH_SECTOR - 1))
            : ROMFS_FLASH_SECTOR;
    }

    uint32_t new_sector_bytes = (ed->len > 0)
        ? (((uint32_t)ed->len + ROMFS_FLASH_SECTOR - 1) & ~(uint32_t)(ROMFS_FLASH_SECTOR - 1))
        : ROMFS_FLASH_SECTOR;

    uint64_t avail = (uint64_t)romfs_mgr_free_bytes() + old_sector_bytes;
    if (new_sector_bytes > avail) {
        ui_msgbox_error("Save Failed", "Not enough free flash space", NULL);
        return false;
    }

    uint8_t *io_buf = malloc(ROMFS_FLASH_SECTOR);
    if (!io_buf) {
        ui_msgbox_error("Save Failed", "Out of memory", NULL);
        return false;
    }

    ui_msgbox_status_show("Text Editor", "Saving file...");

    romfs_delete_path(ed->path);

    romfs_file file;
    memset(&file, 0, sizeof(file));
    uint32_t err = romfs_create_path(ed->path, &file, ROMFS_MODE_READWRITE,
                                     ROMFS_TYPE_MISC, io_buf, false);
    if (err != ROMFS_NOERR) {
        free(io_buf);
        romfs_mgr_refresh();
        ui_msgbox_error("Save Failed", romfs_strerror(err), romfs_mgr_basename(ed->path));
        return false;
    }

    uint32_t wrote = 0;
    if (ed->len > 0) {
        wrote = romfs_write_file(ed->buf, (uint32_t)ed->len, &file);
    }
    uint32_t write_err = file.err;
    uint32_t close_err = romfs_close_file(&file);
    free(io_buf);

    if (wrote != (uint32_t)ed->len || write_err != ROMFS_NOERR || close_err != ROMFS_NOERR) {
        romfs_delete_path(ed->path);
        romfs_mgr_refresh();
        uint32_t show_err = (write_err != ROMFS_NOERR) ? write_err :
                            (close_err != ROMFS_NOERR ? close_err : ROMFS_ERR_IO);
        ui_msgbox_error("Save Failed", romfs_strerror(show_err), romfs_mgr_basename(ed->path));
        return false;
    }

    ed->modified = false;
    ed->is_new = false;
    ed->saved_once = true;
    ed->saved_undo_pos = ed->undo_top;
    editor_undo_break_group(ed);
    romfs_mgr_refresh();

    if (strcasecmp(ed->path, CONFIG_FILE_PATH) == 0) {
        char prev_bg[CONFIG_PATH_MAX];
        romfs_mgr_safe_copy(prev_bg, sizeof(prev_bg), config_get()->background);
        config_load();
        const manager_config_t *cfg = config_get();
        config_apply_led(cfg->led_r, cfg->led_g, cfg->led_b);
        if (strcmp(prev_bg, cfg->background) != 0) {
            ui_bg_reload();
        }
    }

    return true;
}

static void show_editor_help(void)
{
    static const char help_text[] =
        "# Text Editor Shortcuts\n"
        "{y}Arrows{w}             Move cursor\n"
        "{y}Shift+Arrows{w}       Select text\n"
        "{y}Ctrl+A{w}             Select all text\n"
        "{y}Ctrl+C / X / V{w}     Copy / Cut / Paste\n"
        "{y}Ctrl+Z / Ctrl+Y{w}    Undo / Redo\n"
        "{y}Ctrl+Up / Down{w}     Page up / down\n"
        "{y}Ctrl+Left / Right{w}  Start / end of line\n"
        "{y}Home / End{w}         Start / end of line\n"
        "{y}Enter / Tab{w}        New line / Insert spaces\n"
        "{y}Backspace / Ctrl+D{w} Delete left / right\n"
        "{y}Ctrl+K{w}             Cut current line\n"
        "{y}Ctrl+S / F2{w}        Save file\n"
        "{y}Esc / Ctrl+Q{w}       Exit editor\n"
        "{y}F1{w}                 Show this help\n"
        "\n"
        "# Mouse & Gamepad\n"
        "{y}Left Click / Drag{w}  Position cursor / Select text\n"
        "{y}Wheel / Scrollbar{w}  Scroll document\n"
        "{y}D-Pad / L, R{w}       Move cursor / Page up, down\n"
        "{y}B / Right Click{w}    Exit editor\n";

    ui_textbox_show("Editor Help", help_text);
}

static void draw_editor_status(display_context_t disp, const ui_window_t *win,
                               const editor_t *ed, int status_y)
{
    int cx = ui_window_content_x(win);
    int cw = ui_window_content_w(win);

    int line = 0;
    int col = 0;
    editor_cursor_to_lc(ed, &line, &col);

    size_t sel_s = 0;
    size_t sel_e = 0;
    char left_str[44];
    if (editor_get_sel_range(ed, &sel_s, &sel_e)) {
        snprintf(left_str, sizeof(left_str), "Ln %d/%d C%d Sel:%lu",
                 line + 1, ed->line_count, col + 1, (unsigned long)(sel_e - sel_s));
    } else {
        snprintf(left_str, sizeof(left_str), "Ln %d/%d  Col %d",
                 line + 1, ed->line_count, col + 1);
    }

    char sz_buf[16];
    romfs_mgr_human_size((double)ed->len, sz_buf, sizeof(sz_buf));

    char right_str[32];
    if (ed->modified) {
        snprintf(right_str, sizeof(right_str), "*Modified %s", sz_buf);
    } else {
        snprintf(right_str, sizeof(right_str), "%s", sz_buf);
    }

    ui_draw_text(disp, cx, status_y, left_str, UI_COL_TEXT_DIM);
    ui_draw_text_right(disp, cx + cw, status_y, right_str,
                       ed->modified ? UI_COL_TEXT_ACCENT : UI_COL_TEXT_DIM);
    ui_draw_box(disp, win->x + 1, status_y + 10, win->w - 2, 1, UI_COL_DIVIDER);
}

static void draw_editor_line(display_context_t disp, const editor_t *ed,
                             int text_x, int text_y, int text_w, int vis_row,
                             int cur_line, int cur_col, bool cursor_on)
{
    int line_idx = ed->top_line + vis_row;
    int ry = text_y + vis_row * EDITOR_ROW_H;

    if (line_idx == cur_line) {
        ui_draw_box(disp, text_x, ry, text_w, EDITOR_ROW_H, EDITOR_COL_CUR_LINE);
    }

    if (line_idx >= 0 && line_idx < ed->line_count) {
        size_t start = ed->line_starts[line_idx];
        size_t llen = editor_line_len(ed, line_idx);
        size_t line_end = start + llen;

        /* Draw selection highlight on this line if active */
        size_t sel_s = 0;
        size_t sel_e = 0;
        if (editor_get_sel_range(ed, &sel_s, &sel_e)) {
            size_t line_next = (line_idx + 1 < ed->line_count) ? ed->line_starts[line_idx + 1] : line_end;
            if (sel_s < line_next && sel_e > start) {
                int c0 = (sel_s > start) ? (int)(sel_s - start) : 0;
                int c1 = (sel_e < line_end) ? (int)(sel_e - start) : (int)llen;
                if (sel_e > line_end) {
                    /* Highlight 1 extra column to indicate selected newline */
                    c1++;
                }
                int vc0 = c0 - ed->left_col;
                int vc1 = c1 - ed->left_col;
                if (vc0 < 0) {
                    vc0 = 0;
                }
                if (vc1 > ed->visible_cols) {
                    vc1 = ed->visible_cols;
                }
                if (vc1 > vc0) {
                    int hx = text_x + 2 + vc0 * UI_FONT_W;
                    int hw = (vc1 - vc0) * UI_FONT_W;
                    if (hx + hw > text_x + text_w) {
                        hw = text_x + text_w - hx;
                    }
                    if (hw > 0) {
                        ui_draw_box(disp, hx, ry, hw, EDITOR_ROW_H, EDITOR_COL_SEL_HL);
                    }
                }
            }
        }

        if ((size_t)ed->left_col < llen) {
            size_t copy_len = llen - (size_t)ed->left_col;
            if ((int)copy_len > ed->visible_cols) {
                copy_len = (size_t)ed->visible_cols;
            }
            char seg[64];
            if (copy_len >= sizeof(seg)) {
                copy_len = sizeof(seg) - 1;
            }
            for (size_t i = 0; i < copy_len; i++) {
                char c = ed->buf[start + (size_t)ed->left_col + i];
                seg[i] = (c >= 32 && c <= 126) ? c : ' ';
            }
            seg[copy_len] = '\0';
            ui_draw_text(disp, text_x + 2, ry + 1, seg, UI_COL_TEXT);
        }

        if (line_idx == cur_line && cursor_on) {
            int rel_col = cur_col - ed->left_col;
            if (rel_col >= 0 && rel_col <= ed->visible_cols) {
                int cur_x = text_x + 2 + rel_col * UI_FONT_W;
                if (cur_x > text_x + text_w - 2) {
                    cur_x = text_x + text_w - 2;
                }
                ui_draw_box(disp, cur_x, ry + 1, 2, UI_FONT_H, UI_COL_TEXT_ACCENT);
            }
        }
    }
}

static void draw_editor_scrollbar(display_context_t disp, const editor_t *ed,
                                  int bar_x, int text_y, int bar_h)
{
    if (ed->line_count <= EDITOR_VISIBLE_ROWS) {
        return;
    }
    ui_draw_box(disp, bar_x, text_y, 3, bar_h, UI_COL_BAR_BG);

    int thumb_h = (bar_h * EDITOR_VISIBLE_ROWS) / ed->line_count;
    if (thumb_h < 8) {
        thumb_h = 8;
    }
    int max_top = ed->line_count - EDITOR_VISIBLE_ROWS;
    int thumb_y = text_y + ((bar_h - thumb_h) * ed->top_line) / (max_top > 0 ? max_top : 1);
    ui_draw_box(disp, bar_x, thumb_y, 3, thumb_h, UI_COL_BAR_FILL);
}

enum {
    ED_F_SAVE = 1,
    ED_F_DEL_LINE = 2,
    ED_F_HELP = 3,
    ED_F_EXIT = 4,
};

bool screen_editor_open(const char *api_path, bool is_new)
{
    if (!api_path || api_path[0] == '\0') {
        return false;
    }

    editor_t ed;
    memset(&ed, 0, sizeof(ed));
    romfs_mgr_build_api_path(api_path, ed.path, sizeof(ed.path));
    ed.is_new = is_new;

    if (is_new) {
        if (!editor_ensure_cap(&ed, 0)) {
            ui_msgbox_error("Text Editor", "Out of memory", NULL);
            return false;
        }
        ed.buf[0] = '\0';
        ed.len = 0;
        ed.modified = true;
        ed.saved_undo_pos = -1;
        if (!editor_rebuild_lines(&ed)) {
            free(ed.buf);
            ui_msgbox_error("Text Editor", "Out of memory", NULL);
            return false;
        }
    } else {
        ed.saved_undo_pos = 0;
        if (!editor_load_file(&ed, ed.path)) {
            free(ed.buf);
            free(ed.line_starts);
            return false;
        }
    }

    const ui_footer_btn_t footer_btns[] = {
        { "^S:Save",  ED_F_SAVE,     NULL, NULL },
        { "^K:DelLn", ED_F_DEL_LINE, NULL, NULL },
        { "F1:Help",  ED_F_HELP,     NULL, NULL },
        { "Esc:Exit", ED_F_EXIT,     NULL, NULL },
    };

    char title_buf[64];
    snprintf(title_buf, sizeof(title_buf), "Edit: %s", romfs_mgr_basename(ed.path));

    ui_window_t win = {
        .x = 8,
        .y = 8,
        .w = 304,
        .h = 224,
        .title = title_buf,
        .title_right = NULL,
        .footer = NULL,
        .footer_btns = footer_btns,
        .footer_btn_count = 4,
    };

    int cx = ui_window_content_x(&win);
    int cy = ui_window_content_y(&win);
    int cw = ui_window_content_w(&win);

    int status_y = cy;
    int text_x = cx;
    int text_y = cy + 13;
    int text_w = cw - 6;
    int text_h = EDITOR_VISIBLE_ROWS * EDITOR_ROW_H;
    int bar_x = cx + cw - 4;
    ed.visible_cols = (text_w - 4) / UI_FONT_W;
    if (ed.visible_cols < 1) {
        ed.visible_cols = 1;
    }

    bool cursor_on = true;
    uint32_t last_blink_tick = TICKS_READ();
    bool need_exit = false;

    ui_dirty_all();

    while (!need_exit) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            ui_dirty_all();
        }

        uint32_t now = TICKS_READ();
        if (TICKS_DISTANCE(last_blink_tick, now) >= TICKS_FROM_MS(EDITOR_BLINK_MS)) {
            last_blink_tick = now;
            cursor_on = !cursor_on;
            int cur_line = 0;
            editor_cursor_to_lc(&ed, &cur_line, NULL);
            int vis_r = cur_line - ed.top_line;
            if (vis_r >= 0 && vis_r < EDITOR_VISIBLE_ROWS) {
                ui_dirty_add(text_x, text_y + vis_r * EDITOR_ROW_H, text_w, EDITOR_ROW_H);
            }
        }

        bool want_save = false;
        bool want_exit = false;
        bool want_help = false;
        bool want_del_line = false;
        bool changed = false;

        int fbtn = ui_window_handle_footer_click(&win, &in);
        if (fbtn == ED_F_SAVE) {
            want_save = true;
        } else if (fbtn == ED_F_DEL_LINE) {
            want_del_line = true;
        } else if (fbtn == ED_F_HELP) {
            want_help = true;
        } else if (fbtn == ED_F_EXIT) {
            want_exit = true;
        }

        /* Mouse scrollbar drag & click/drag-to-select cursor */
        if (!in.mouse.left_down) {
            ed.mouse_dragging = false;
        }
        if (ed.line_count > EDITOR_VISIBLE_ROWS && in.mouse.left_down && !ed.mouse_dragging &&
                ui_point_in_rect(in.mouse.x, in.mouse.y, bar_x - 3, text_y, 9, text_h)) {
            int max_top = ed.line_count - EDITOR_VISIBLE_ROWS;
            int rel = in.mouse.y - text_y;
            if (rel < 0) {
                rel = 0;
            } else if (rel >= text_h) {
                rel = text_h - 1;
            }
            int new_top = (text_h > 1) ? (rel * max_top) / (text_h - 1) : 0;
            if (new_top != ed.top_line) {
                ed.top_line = new_top;
                changed = true;
            }
        } else if (in.mouse.left_pressed &&
                   ui_point_in_rect(in.mouse.x, in.mouse.y, text_x, text_y, text_w, text_h)) {
            int click_row = (in.mouse.y - text_y) / EDITOR_ROW_H;
            int target_line = ed.top_line + click_row;
            if (target_line >= ed.line_count) {
                target_line = ed.line_count - 1;
            }
            int click_col = (in.mouse.x - (text_x + 2) + UI_FONT_W / 2) / UI_FONT_W;
            if (click_col < 0) {
                click_col = 0;
            }
            int target_col = ed.left_col + click_col;
            size_t llen = editor_line_len(&ed, target_line);
            if (target_col > (int)llen) {
                target_col = (int)llen;
            }
            ed.cursor = ed.line_starts[target_line] + (size_t)target_col;
            ed.desired_col = target_col;
            ed.sel_anchor = ed.cursor;
            ed.has_sel = false;
            ed.mouse_dragging = true;
            editor_undo_break_group(&ed);
            editor_clamp_viewport(&ed);
            changed = true;
        } else if (ed.mouse_dragging && in.mouse.left_down && in.mouse.moved) {
            int click_row = (in.mouse.y - text_y) / EDITOR_ROW_H;
            if (click_row < 0) {
                click_row = 0;
            } else if (click_row >= EDITOR_VISIBLE_ROWS) {
                click_row = EDITOR_VISIBLE_ROWS - 1;
            }
            int target_line = ed.top_line + click_row;
            if (target_line >= ed.line_count) {
                target_line = ed.line_count - 1;
            }
            int click_col = (in.mouse.x - (text_x + 2) + UI_FONT_W / 2) / UI_FONT_W;
            if (click_col < 0) {
                click_col = 0;
            }
            int target_col = ed.left_col + click_col;
            size_t llen = editor_line_len(&ed, target_line);
            if (target_col > (int)llen) {
                target_col = (int)llen;
            }
            size_t new_cursor = ed.line_starts[target_line] + (size_t)target_col;
            if (new_cursor != ed.cursor) {
                ed.cursor = new_cursor;
                ed.desired_col = target_col;
                ed.has_sel = (ed.cursor != ed.sel_anchor);
                editor_clamp_viewport(&ed);
                changed = true;
            }
        } else if (in.mouse.wheel != 0) {
            int max_top = ed.line_count - EDITOR_VISIBLE_ROWS;
            if (max_top < 0) {
                max_top = 0;
            }
            int next_top = ed.top_line - in.mouse.wheel * 2;
            if (next_top < 0) {
                next_top = 0;
            } else if (next_top > max_top) {
                next_top = max_top;
            }
            if (next_top != ed.top_line) {
                ed.top_line = next_top;
                changed = true;
            }
        }

        if (in.mouse.right_pressed) {
            want_exit = true;
        }

        /* Keyboard events (handled directly before gamepad fallbacks) */
        bool is_kbd = (in.kbd.key != KBD_KEY_NONE);
        if (is_kbd) {
            switch (in.kbd.key) {
            case KBD_KEY_CHAR:
                if (in.kbd.ctrl) {
                    char c = in.kbd.ch;
                    if (c >= 'A' && c <= 'Z') {
                        c = (char)(c - 'A' + 'a');
                    }
                    if (c == 's' && !in.kbd.repeat) {
                        want_save = true;
                    } else if (c == 'q' && !in.kbd.repeat) {
                        want_exit = true;
                    } else if (c == 'a' && !in.kbd.repeat) {
                        ed.sel_anchor = 0;
                        ed.cursor = ed.len;
                        ed.has_sel = (ed.len > 0);
                        editor_cursor_to_lc(&ed, NULL, &ed.desired_col);
                        editor_clamp_viewport(&ed);
                        changed = true;
                    } else if (c == 'c' && !in.kbd.repeat) {
                        editor_copy_action(&ed, false);
                    } else if (c == 'x' && !in.kbd.repeat) {
                        if (editor_copy_action(&ed, true)) {
                            changed = true;
                        }
                    } else if (c == 'v' && !in.kbd.repeat) {
                        if (editor_paste_action(&ed)) {
                            changed = true;
                        } else {
                            ui_dirty_all();
                        }
                    } else if (c == 'z') {
                        if (in.kbd.shift) {
                            if (editor_redo(&ed)) {
                                changed = true;
                            }
                        } else if (editor_undo(&ed)) {
                            changed = true;
                        }
                    } else if (c == 'y') {
                        if (editor_redo(&ed)) {
                            changed = true;
                        }
                    } else if (c == 'd') {
                        if (editor_delete_forward(&ed)) {
                            changed = true;
                        }
                    } else if (c == 'k') {
                        want_del_line = true;
                    } else if (c == 'e') {
                        editor_undo_break_group(&ed);
                        editor_move_line_edge(&ed, true, in.kbd.shift);
                        changed = true;
                    }
                } else if (!in.kbd.alt && in.kbd.ch >= 32 && in.kbd.ch <= 126) {
                    uint8_t grp = (in.kbd.ch == ' ') ? ED_GROUP_NONE : ED_GROUP_TYPE;
                    if (editor_insert_bytes(&ed, &in.kbd.ch, 1, grp)) {
                        changed = true;
                    }
                }
                break;
            case KBD_KEY_ENTER:
                if (editor_insert_bytes(&ed, "\n", 1, ED_GROUP_NONE)) {
                    changed = true;
                }
                break;
            case KBD_KEY_TAB: {
                static const char spaces[EDITOR_TAB_WIDTH] = { ' ', ' ' };
                if (editor_insert_bytes(&ed, spaces, EDITOR_TAB_WIDTH, ED_GROUP_NONE)) {
                    changed = true;
                }
                break;
            }
            case KBD_KEY_BACKSPACE:
                if (editor_backspace(&ed)) {
                    changed = true;
                }
                break;
            case KBD_KEY_ESC:
                want_exit = true;
                break;
            case KBD_KEY_F1:
                want_help = true;
                break;
            case KBD_KEY_F2:
                want_save = true;
                break;
            case KBD_KEY_HOME:
                editor_move_line_edge(&ed, false, in.kbd.shift);
                changed = true;
                break;
            case KBD_KEY_END:
                editor_move_line_edge(&ed, true, in.kbd.shift);
                changed = true;
                break;
            case KBD_KEY_LEFT:
                if (in.kbd.ctrl) {
                    editor_move_line_edge(&ed, false, in.kbd.shift);
                } else {
                    editor_move_horizontal(&ed, -1, in.kbd.shift);
                }
                changed = true;
                break;
            case KBD_KEY_RIGHT:
                if (in.kbd.ctrl) {
                    editor_move_line_edge(&ed, true, in.kbd.shift);
                } else {
                    editor_move_horizontal(&ed, 1, in.kbd.shift);
                }
                changed = true;
                break;
            case KBD_KEY_UP:
                editor_move_vertical(&ed, -1, in.kbd.shift);
                changed = true;
                break;
            case KBD_KEY_DOWN:
                editor_move_vertical(&ed, 1, in.kbd.shift);
                changed = true;
                break;
            case KBD_KEY_PGUP:
                editor_move_vertical(&ed, -EDITOR_VISIBLE_ROWS, in.kbd.shift);
                changed = true;
                break;
            case KBD_KEY_PGDN:
                editor_move_vertical(&ed, EDITOR_VISIBLE_ROWS, in.kbd.shift);
                changed = true;
                break;
            default:
                break;
            }
        } else if (in.mouse.wheel == 0) {
            /* Gamepad controls when no keyboard event occurred */
            if (in.nav_up) {
                editor_move_vertical(&ed, -1, false);
                changed = true;
            } else if (in.nav_down) {
                editor_move_vertical(&ed, 1, false);
                changed = true;
            } else if (in.nav_left) {
                editor_move_horizontal(&ed, -1, false);
                changed = true;
            } else if (in.nav_right) {
                editor_move_horizontal(&ed, 1, false);
                changed = true;
            } else if (in.nav_page_up) {
                editor_move_vertical(&ed, -EDITOR_VISIBLE_ROWS, false);
                changed = true;
            } else if (in.nav_page_down) {
                editor_move_vertical(&ed, EDITOR_VISIBLE_ROWS, false);
                changed = true;
            }
            if (in.pressed.b) {
                want_exit = true;
            } else if (in.pressed.start) {
                want_save = true;
            } else if (in.pressed.c_up) {
                want_help = true;
            }
        }

        if (want_del_line) {
            if (editor_delete_line(&ed)) {
                changed = true;
            }
        }

        if (want_help) {
            show_editor_help();
            ui_dirty_all();
            continue;
        }

        if (want_save) {
            if (editor_save_file(&ed)) {
                ui_msgbox_info("Text Editor", "File saved!", romfs_mgr_basename(ed.path));
            }
            ui_dirty_all();
            continue;
        }

        if (want_exit) {
            if (ed.modified) {
                static const char *const items[] = {
                    "Save & Exit",
                    "Discard Changes",
                    "Continue Editing",
                };
                int pick = ui_popup_run("Unsaved Changes", items, 3);
                if (pick == 0) {
                    if (editor_save_file(&ed)) {
                        need_exit = true;
                    }
                } else if (pick == 1) {
                    need_exit = true;
                }
                ui_dirty_all();
                continue;
            }
            need_exit = true;
            continue;
        }

        if (changed) {
            cursor_on = true;
            last_blink_tick = now;
            ui_dirty_add(cx, status_y, cw, 10);
            ui_dirty_add(text_x, text_y, cw, text_h);
        }

        if (ui_dirty_is_view_pending()) {
            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                int cur_line = 0;
                int cur_col = 0;
                editor_cursor_to_lc(&ed, &cur_line, &cur_col);

                if (frame.full_redraw) {
                    ui_window_draw_root(frame.disp, &win);
                    draw_editor_status(frame.disp, &win, &ed, status_y);
                } else if (ui_render_rect_dirty(&frame, cx, status_y, cw, 10)) {
                    ui_window_clear_rect(frame.disp, &win, cx, status_y, cw, 10);
                    draw_editor_status(frame.disp, &win, &ed, status_y);
                }

                for (int r = 0; r < EDITOR_VISIBLE_ROWS; r++) {
                    int ry = text_y + r * EDITOR_ROW_H;
                    if (!ui_render_rect_dirty(&frame, text_x, ry, text_w, EDITOR_ROW_H)) {
                        continue;
                    }
                    if (!frame.full_redraw) {
                        ui_window_clear_rect(frame.disp, &win, text_x, ry, text_w, EDITOR_ROW_H);
                    }
                    draw_editor_line(frame.disp, &ed, text_x, text_y, text_w, r,
                                     cur_line, cur_col, cursor_on);
                }

                if (ui_render_rect_dirty(&frame, bar_x, text_y, 4, text_h)) {
                    if (!frame.full_redraw) {
                        ui_window_clear_rect(frame.disp, &win, bar_x, text_y, 4, text_h);
                    }
                    draw_editor_scrollbar(frame.disp, &ed, bar_x, text_y, text_h);
                }

                ui_render_end(&frame);
            }
        }
    }

    bool saved = ed.saved_once;
    editor_undo_free_all(&ed);
    free(ed.buf);
    free(ed.line_starts);
    ui_dirty_all();
    return saved;
}
