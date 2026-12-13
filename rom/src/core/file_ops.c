/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "../../../fw/romfs/romfs.h"

#include "syslog.h"
#include "core/config.h"
#include "core/file_ops.h"
#include "core/romfs_mgr.h"

#define COPY_CHUNK_PRIMARY  (32 * 1024)
#define COPY_CHUNK_FALLBACK ROMFS_FLASH_SECTOR
#define COPY_PROGRESS_STEP  (64 * 1024)

typedef struct {
    file_clip_mode_t mode;
    char src_dir[ROMFS_MGR_PATH_MAX];
    int count;
    char names[ROMFS_MGR_MAX_FILES][ROMFS_MAX_NAME_LEN];
    bool is_dir[ROMFS_MGR_MAX_FILES];
} file_clipboard_t;

typedef struct {
    char name[ROMFS_MAX_NAME_LEN];
    bool is_dir;
    uint32_t size;
} child_rec_t;

typedef struct {
    file_conflict_action_t policy;
    file_conflict_cb_t conflict_cb;
    void *conflict_ud;
    file_progress_cb_t prog_cb;
    void *prog_ud;
    uint64_t total_bytes;
    uint64_t copied_bytes;
    int total_files;
    int current_file_idx;
    uint8_t *io_buf;
    uint8_t *copy_buf;
    uint32_t copy_chunk;
    file_ops_result_t *res;
} copy_ctx_t;

static file_clipboard_t clipboard;

static void join_api_path(const char *dir_api, const char *name, char *out, size_t out_size)
{
    if (!out || out_size == 0) {
        return;
    }
    if (!dir_api || dir_api[0] == '\0' || strcmp(dir_api, "/") == 0) {
        snprintf(out, out_size, "/%s", name ? name : "");
        return;
    }
    size_t dlen = strlen(dir_api);
    if (dir_api[dlen - 1] == '/') {
        snprintf(out, out_size, "%s%s", dir_api, name ? name : "");
    } else {
        snprintf(out, out_size, "%s/%s", dir_api, name ? name : "");
    }
}

static bool is_same_or_descendant(const char *parent_api, const char *target_api)
{
    if (!parent_api || !target_api) {
        return false;
    }
    size_t plen = strlen(parent_api);
    if (plen == 0) {
        return false;
    }
    if (strcmp(parent_api, "/") == 0) {
        return target_api[0] == '/';
    }
    if (strncmp(target_api, parent_api, plen) != 0) {
        return false;
    }
    return target_api[plen] == '\0' || target_api[plen] == '/';
}

static bool is_entry_protected(const char *api_path, const romfs_entry *e)
{
    if (!e) {
        return false;
    }
    bool is_dir = (e->attr.names.type == ROMFS_TYPE_DIR);
    if ((e->attr.names.mode & ROMFS_MODE_SYSTEM) != 0) {
        return true;
    }
    if (!is_dir && e->attr.names.type <= ROMFS_TYPE_FLASHMAP) {
        return true;
    }
    if (!is_dir && api_path && config_has_settings_pin() &&
            strcasecmp(api_path, CONFIG_FILE_PATH) == 0) {
        return true;
    }
    return false;
}

static void record_error(file_ops_result_t *res, uint32_t err, const char *msg, const char *item)
{
    if (!res) {
        return;
    }
    res->error_count++;
    if (res->last_err == ROMFS_NOERR && res->err_msg[0] == '\0') {
        res->last_err = err;
        if (msg && msg[0]) {
            romfs_mgr_safe_copy(res->err_msg, sizeof(res->err_msg), msg);
        } else if (err != ROMFS_NOERR) {
            romfs_mgr_safe_copy(res->err_msg, sizeof(res->err_msg), romfs_strerror(err));
        }
        if (item) {
            romfs_mgr_safe_copy(res->err_item, sizeof(res->err_item), item);
        }
    }
}

static child_rec_t *collect_dir_children(const char *dir_api, int *count_out)
{
    *count_out = 0;

    romfs_dir dir;
    if (romfs_dir_open_path(dir_api, &dir) != ROMFS_NOERR) {
        return NULL;
    }

    int count = 0;
    romfs_file f;
    memset(&f, 0, sizeof(f));
    uint32_t err = romfs_list_dir(&f, true, &dir, true);
    while (err == ROMFS_NOERR) {
        char child_api[ROMFS_MGR_PATH_MAX];
        join_api_path(dir_api, f.entry.name, child_api, sizeof(child_api));
        if (!is_entry_protected(child_api, &f.entry)) {
            count++;
        }
        err = romfs_list_dir(&f, false, &dir, true);
    }

    if (count <= 0) {
        return NULL;
    }

    child_rec_t *list = malloc((size_t)count * sizeof(child_rec_t));
    if (!list) {
        return NULL;
    }

    int idx = 0;
    memset(&f, 0, sizeof(f));
    err = romfs_list_dir(&f, true, &dir, true);
    while (err == ROMFS_NOERR && idx < count) {
        char child_api[ROMFS_MGR_PATH_MAX];
        join_api_path(dir_api, f.entry.name, child_api, sizeof(child_api));
        if (!is_entry_protected(child_api, &f.entry)) {
            romfs_mgr_safe_copy(list[idx].name, sizeof(list[idx].name), f.entry.name);
            list[idx].is_dir = (f.entry.attr.names.type == ROMFS_TYPE_DIR);
            list[idx].size = f.entry.size;
            idx++;
        }
        err = romfs_list_dir(&f, false, &dir, true);
    }

    *count_out = idx;
    return list;
}

static uint64_t round_up_sector(uint32_t size)
{
    if (size == 0) {
        return ROMFS_FLASH_SECTOR;
    }
    return ((uint64_t)size + ROMFS_FLASH_SECTOR - 1) & ~((uint64_t)ROMFS_FLASH_SECTOR - 1);
}

static void calc_tree_recursive(const char *api_path, int depth,
                                uint64_t *bytes_out, uint64_t *sector_bytes_out,
                                int *files_out, int *dirs_out)
{
    if (depth >= ROMFS_MAX_DIRS) {
        return;
    }

    romfs_entry entry;
    if (romfs_get_entry_path(api_path, &entry) != ROMFS_NOERR) {
        return;
    }
    if (is_entry_protected(api_path, &entry)) {
        return;
    }

    if (entry.attr.names.type != ROMFS_TYPE_DIR) {
        if (bytes_out) {
            *bytes_out += entry.size;
        }
        if (sector_bytes_out) {
            *sector_bytes_out += round_up_sector(entry.size);
        }
        if (files_out) {
            (*files_out)++;
        }
        return;
    }

    if (dirs_out) {
        (*dirs_out)++;
    }

    int child_count = 0;
    child_rec_t *children = collect_dir_children(api_path, &child_count);
    if (!children) {
        return;
    }

    for (int i = 0; i < child_count; i++) {
        char child_api[ROMFS_MGR_PATH_MAX];
        join_api_path(api_path, children[i].name, child_api, sizeof(child_api));
        calc_tree_recursive(child_api, depth + 1, bytes_out, sector_bytes_out, files_out, dirs_out);
    }

    free(children);
}

static void generate_unique_copy_name(const char *dst_dir_api, const char *orig_name, bool is_dir,
                                      char *out_name, size_t out_size)
{
    const char *dot = NULL;
    if (!is_dir) {
        dot = strrchr(orig_name, '.');
        if (dot == orig_name) {
            dot = NULL;
        }
    }

    size_t base_len = dot ? (size_t)(dot - orig_name) : strlen(orig_name);
    const char *ext = dot ? dot : "";
    size_t ext_len = strlen(ext);

    for (int attempt = 1; attempt < 100; attempt++) {
        char suffix[16];
        if (attempt == 1) {
            snprintf(suffix, sizeof(suffix), "_copy");
        } else {
            snprintf(suffix, sizeof(suffix), "_copy%d", attempt);
        }
        size_t suf_len = strlen(suffix);
        size_t max_name = out_size - 1;
        if (max_name >= ROMFS_MAX_NAME_LEN) {
            max_name = ROMFS_MAX_NAME_LEN - 1;
        }
        size_t keep_base = base_len;
        if (keep_base + suf_len + ext_len > max_name) {
            if (suf_len + ext_len < max_name) {
                keep_base = max_name - suf_len - ext_len;
            } else {
                keep_base = 0;
            }
        }

        memcpy(out_name, orig_name, keep_base);
        out_name[keep_base] = '\0';
        romfs_mgr_safe_append(out_name, max_name + 1, suffix);
        romfs_mgr_safe_append(out_name, max_name + 1, ext);

        char cand_api[ROMFS_MGR_PATH_MAX];
        join_api_path(dst_dir_api, out_name, cand_api, sizeof(cand_api));
        if (!romfs_mgr_exists(cand_api, NULL)) {
            return;
        }
    }

    romfs_mgr_safe_copy(out_name, out_size, orig_name);
}

static bool delete_tree_recursive(const char *api_path, int depth,
                                  file_progress_cb_t prog_cb, void *prog_ud,
                                  int total_entries, int *done_entries,
                                  file_ops_result_t *res)
{
    if (depth >= ROMFS_MAX_DIRS) {
        return true;
    }

    romfs_entry entry;
    uint32_t err = romfs_get_entry_path(api_path, &entry);
    if (err != ROMFS_NOERR) {
        record_error(res, err, NULL, romfs_mgr_basename(api_path));
        return true;
    }
    if (is_entry_protected(api_path, &entry)) {
        res->skipped_items++;
        return true;
    }

    bool is_dir = (entry.attr.names.type == ROMFS_TYPE_DIR);
    if (is_dir) {
        int child_count = 0;
        child_rec_t *children = collect_dir_children(api_path, &child_count);
        if (children) {
            for (int i = 0; i < child_count; i++) {
                char child_api[ROMFS_MGR_PATH_MAX];
                join_api_path(api_path, children[i].name, child_api, sizeof(child_api));
                if (!delete_tree_recursive(child_api, depth + 1, prog_cb, prog_ud,
                                           total_entries, done_entries, res)) {
                    free(children);
                    return false;
                }
            }
            free(children);
        }
    }

    (*done_entries)++;
    if (prog_cb) {
        char line1[48];
        int pct = (total_entries > 0) ? ((*done_entries) * 100) / total_entries : 100;
        snprintf(line1, sizeof(line1), "Deleting %d/%d...", *done_entries,
                 total_entries > 0 ? total_entries : 1);
        if (!prog_cb("Delete", line1, romfs_mgr_basename(api_path), pct, prog_ud)) {
            res->cancelled = true;
            return false;
        }
    }

    err = is_dir ? romfs_rmdir_path(api_path) : romfs_delete_path(api_path);
    if (err != ROMFS_NOERR) {
        record_error(res, err, NULL, romfs_mgr_basename(api_path));
        return true;
    }

    bool bg_hit = false;
    config_remove_path_prefix(api_path, &bg_hit);
    if (bg_hit) {
        res->bg_affected = true;
    }
    res->done_items++;
    return true;
}

static file_conflict_action_t resolve_conflict(copy_ctx_t *ctx, const char *name, bool is_dir)
{
    if (ctx->policy == FILE_CONFLICT_OVERWRITE_ALL) {
        return FILE_CONFLICT_OVERWRITE;
    }
    if (ctx->policy == FILE_CONFLICT_SKIP_ALL) {
        return FILE_CONFLICT_SKIP;
    }
    if (!ctx->conflict_cb) {
        return FILE_CONFLICT_SKIP;
    }
    file_conflict_action_t act = ctx->conflict_cb(name, is_dir, ctx->conflict_ud);
    if (act == FILE_CONFLICT_OVERWRITE_ALL) {
        ctx->policy = FILE_CONFLICT_OVERWRITE_ALL;
        return FILE_CONFLICT_OVERWRITE;
    }
    if (act == FILE_CONFLICT_SKIP_ALL) {
        ctx->policy = FILE_CONFLICT_SKIP_ALL;
        return FILE_CONFLICT_SKIP;
    }
    return act;
}

static bool copy_single_file(copy_ctx_t *ctx, const char *src_api, const char *dst_api)
{
    const char *disp_name = romfs_mgr_basename(dst_api);
    ctx->current_file_idx++;

    romfs_file src_file;
    memset(&src_file, 0, sizeof(src_file));
    uint32_t err = romfs_open_path(src_api, &src_file, NULL);
    if (err != ROMFS_NOERR) {
        record_error(ctx->res, err, NULL, disp_name);
        return true;
    }

    uint16_t ftype = src_file.entry.attr.names.type;
    uint32_t fsize = src_file.entry.size;

    romfs_file dst_file;
    memset(&dst_file, 0, sizeof(dst_file));
    err = romfs_create_path(dst_api, &dst_file, ROMFS_MODE_READWRITE, ftype, ctx->io_buf, false);
    if (err != ROMFS_NOERR) {
        romfs_close_file(&src_file);
        record_error(ctx->res, err, NULL, disp_name);
        return true;
    }

    char line1[48];
    snprintf(line1, sizeof(line1), "Copying %d/%d...",
             ctx->current_file_idx, ctx->total_files > 0 ? ctx->total_files : 1);

    uint32_t remaining = fsize;
    uint32_t since_progress = COPY_PROGRESS_STEP; /* Force initial paint */
    bool ok = true;
    bool cancelled = false;

    while (remaining > 0) {
        if (ctx->prog_cb && since_progress >= COPY_PROGRESS_STEP) {
            int pct = (ctx->total_bytes > 0)
                      ? (int)((ctx->copied_bytes * 100) / ctx->total_bytes) : 100;
            if (!ctx->prog_cb("Copy", line1, disp_name, pct, ctx->prog_ud)) {
                cancelled = true;
                ok = false;
                break;
            }
            since_progress = 0;
        }

        uint32_t chunk = remaining > ctx->copy_chunk ? ctx->copy_chunk : remaining;
        uint32_t rd = romfs_read_file(ctx->copy_buf, chunk, &src_file);
        if (rd != chunk) {
            err = (src_file.err != ROMFS_NOERR && src_file.err != ROMFS_ERR_EOF)
                  ? src_file.err : ROMFS_ERR_IO;
            record_error(ctx->res, err, NULL, disp_name);
            ok = false;
            break;
        }

        uint32_t wr = romfs_write_file(ctx->copy_buf, chunk, &dst_file);
        if (wr != chunk || dst_file.err != ROMFS_NOERR) {
            err = (dst_file.err != ROMFS_NOERR) ? dst_file.err : ROMFS_ERR_IO;
            record_error(ctx->res, err, NULL, disp_name);
            ok = false;
            break;
        }

        remaining -= chunk;
        ctx->copied_bytes += chunk;
        since_progress += chunk;
    }

    if (ok && fsize == 0 && ctx->prog_cb) {
        int pct = (ctx->total_bytes > 0)
                  ? (int)((ctx->copied_bytes * 100) / ctx->total_bytes) : 100;
        if (!ctx->prog_cb("Copy", line1, disp_name, pct, ctx->prog_ud)) {
            cancelled = true;
            ok = false;
        }
    }

    romfs_close_file(&src_file);
    uint32_t close_err = romfs_close_file(&dst_file);
    if (ok && close_err != ROMFS_NOERR) {
        record_error(ctx->res, close_err, NULL, disp_name);
        ok = false;
    }

    if (!ok) {
        romfs_delete_path(dst_api);
        if (cancelled) {
            ctx->res->cancelled = true;
            return false;
        }
        return true;
    }

    ctx->res->done_items++;
    return true;
}

static bool copy_tree_recursive(copy_ctx_t *ctx, const char *src_api,
                                const char *dst_dir_api, const char *dst_name, int depth)
{
    if (depth >= ROMFS_MAX_DIRS) {
        record_error(ctx->res, ROMFS_ERR_DIR_LIMIT, NULL, dst_name);
        return true;
    }

    romfs_entry entry;
    uint32_t err = romfs_get_entry_path(src_api, &entry);
    if (err != ROMFS_NOERR) {
        record_error(ctx->res, err, NULL, dst_name);
        return true;
    }
    if (is_entry_protected(src_api, &entry)) {
        ctx->res->skipped_items++;
        return true;
    }

    bool src_is_dir = (entry.attr.names.type == ROMFS_TYPE_DIR);
    char dst_api[ROMFS_MGR_PATH_MAX];
    join_api_path(dst_dir_api, dst_name, dst_api, sizeof(dst_api));

    if (src_is_dir && is_same_or_descendant(src_api, dst_dir_api)) {
        record_error(ctx->res, ROMFS_ERR_DIR_INVALID, "Cannot copy folder into itself", dst_name);
        return true;
    }

    bool dst_is_dir = false;
    bool dst_exists = romfs_mgr_exists(dst_api, &dst_is_dir);

    if (dst_exists) {
        if (src_is_dir && dst_is_dir) {
            /* Merge into existing destination folder; child conflicts are handled individually */
        } else {
            file_conflict_action_t act = resolve_conflict(ctx, dst_name, dst_is_dir);
            if (act == FILE_CONFLICT_CANCEL) {
                ctx->res->cancelled = true;
                return false;
            }
            if (act == FILE_CONFLICT_SKIP) {
                ctx->res->skipped_items++;
                if (!src_is_dir) {
                    ctx->copied_bytes += entry.size;
                    ctx->current_file_idx++;
                }
                return true;
            }
            /* Overwrite: remove existing destination entry first */
            int dummy_done = 0;
            if (!delete_tree_recursive(dst_api, 0, NULL, NULL, 1, &dummy_done, ctx->res)) {
                return false;
            }
            dst_exists = false;
        }
    }

    if (!src_is_dir) {
        return copy_single_file(ctx, src_api, dst_api);
    }

    if (!dst_exists) {
        err = romfs_mkdir_path(dst_api, false, NULL);
        if (err != ROMFS_NOERR && err != ROMFS_ERR_FILE_EXISTS) {
            record_error(ctx->res, err, NULL, dst_name);
            return true;
        }
        ctx->res->done_items++;
    }

    int child_count = 0;
    child_rec_t *children = collect_dir_children(src_api, &child_count);
    if (!children) {
        return true;
    }

    for (int i = 0; i < child_count; i++) {
        char child_src[ROMFS_MGR_PATH_MAX];
        join_api_path(src_api, children[i].name, child_src, sizeof(child_src));
        if (!copy_tree_recursive(ctx, child_src, dst_api, children[i].name, depth + 1)) {
            free(children);
            return false;
        }
    }

    free(children);
    return true;
}

void file_ops_clip_clear(void)
{
    memset(&clipboard, 0, sizeof(clipboard));
}

bool file_ops_clip_set(file_clip_mode_t mode, const char *src_dir_api,
                       const file_entry_t *const *entries, int count)
{
    file_ops_clip_clear();
    if (mode == FILE_CLIP_NONE || !src_dir_api || !entries || count <= 0) {
        return false;
    }

    romfs_mgr_build_api_path(src_dir_api, clipboard.src_dir, sizeof(clipboard.src_dir));
    clipboard.mode = mode;

    int added = 0;
    for (int i = 0; i < count && added < ROMFS_MGR_MAX_FILES; i++) {
        const file_entry_t *e = entries[i];
        if (!e || e->is_parent || e->name[0] == '\0') {
            continue;
        }
        romfs_mgr_safe_copy(clipboard.names[added], sizeof(clipboard.names[added]), e->name);
        clipboard.is_dir[added] = e->is_dir;
        added++;
    }

    clipboard.count = added;
    if (added == 0) {
        clipboard.mode = FILE_CLIP_NONE;
        return false;
    }
    return true;
}

file_clip_mode_t file_ops_clip_mode(void)
{
    return clipboard.mode;
}

int file_ops_clip_count(void)
{
    return clipboard.count;
}

const char *file_ops_clip_src_dir(void)
{
    return clipboard.src_dir;
}

bool file_ops_is_dir_empty(const char *api_path)
{
    romfs_dir dir;
    if (romfs_dir_open_path(api_path, &dir) != ROMFS_NOERR) {
        return true;
    }

    romfs_file f;
    memset(&f, 0, sizeof(f));
    return romfs_list_dir(&f, true, &dir, true) != ROMFS_NOERR;
}

bool file_ops_calc_tree(const char *api_path, uint64_t *bytes_out,
                        uint64_t *sector_bytes_out, int *files_out, int *dirs_out)
{
    if (bytes_out) {
        *bytes_out = 0;
    }
    if (sector_bytes_out) {
        *sector_bytes_out = 0;
    }
    if (files_out) {
        *files_out = 0;
    }
    if (dirs_out) {
        *dirs_out = 0;
    }
    if (!api_path || api_path[0] == '\0') {
        return false;
    }
    calc_tree_recursive(api_path, 0, bytes_out, sector_bytes_out, files_out, dirs_out);
    return true;
}

void file_ops_delete_list(const char *const *api_paths, int count,
                          file_progress_cb_t prog_cb, void *prog_ud,
                          file_ops_result_t *res_out)
{
    file_ops_result_t local_res;
    file_ops_result_t *res = res_out ? res_out : &local_res;
    memset(res, 0, sizeof(*res));

    if (!api_paths || count <= 0) {
        return;
    }

    int total_files = 0;
    int total_dirs = 0;
    for (int i = 0; i < count; i++) {
        if (!api_paths[i] || api_paths[i][0] == '\0') {
            continue;
        }
        calc_tree_recursive(api_paths[i], 0, NULL, NULL, &total_files, &total_dirs);
    }

    int total_entries = total_files + total_dirs;
    int done_entries = 0;
    for (int i = 0; i < count; i++) {
        if (!api_paths[i] || api_paths[i][0] == '\0') {
            continue;
        }
        if (!delete_tree_recursive(api_paths[i], 0, prog_cb, prog_ud,
                                   total_entries, &done_entries, res)) {
            break;
        }
    }

    romfs_mgr_refresh();
}

void file_ops_paste(const char *dst_dir_api,
                    file_conflict_cb_t conflict_cb, void *conflict_ud,
                    file_progress_cb_t prog_cb, void *prog_ud,
                    file_ops_result_t *res_out)
{
    file_ops_result_t local_res;
    file_ops_result_t *res = res_out ? res_out : &local_res;
    memset(res, 0, sizeof(*res));

    if (clipboard.mode == FILE_CLIP_NONE || clipboard.count <= 0 || !dst_dir_api) {
        return;
    }

    char dst_norm[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_api_path(dst_dir_api, dst_norm, sizeof(dst_norm));

    if (clipboard.mode == FILE_CLIP_MOVE) {
        copy_ctx_t ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.policy = FILE_CONFLICT_ASK;
        ctx.conflict_cb = conflict_cb;
        ctx.conflict_ud = conflict_ud;
        ctx.res = res;

        for (int i = 0; i < clipboard.count; i++) {
            char src_api[ROMFS_MGR_PATH_MAX];
            char dst_api[ROMFS_MGR_PATH_MAX];
            join_api_path(clipboard.src_dir, clipboard.names[i], src_api, sizeof(src_api));
            join_api_path(dst_norm, clipboard.names[i], dst_api, sizeof(dst_api));

            if (prog_cb) {
                char line1[48];
                int pct = ((i + 1) * 100) / clipboard.count;
                snprintf(line1, sizeof(line1), "Moving %d/%d...", i + 1, clipboard.count);
                if (!prog_cb("Move", line1, clipboard.names[i], pct, prog_ud)) {
                    res->cancelled = true;
                    break;
                }
            }

            if (strcmp(src_api, dst_api) == 0) {
                res->skipped_items++;
                continue;
            }
            if (!romfs_mgr_exists(src_api, NULL)) {
                record_error(res, ROMFS_ERR_NO_ENTRY, NULL, clipboard.names[i]);
                continue;
            }
            if (clipboard.is_dir[i] && is_same_or_descendant(src_api, dst_norm)) {
                record_error(res, ROMFS_ERR_DIR_INVALID,
                             "Cannot move folder into itself", clipboard.names[i]);
                continue;
            }

            bool dst_is_dir = false;
            if (romfs_mgr_exists(dst_api, &dst_is_dir)) {
                file_conflict_action_t act = resolve_conflict(&ctx, clipboard.names[i], dst_is_dir);
                if (act == FILE_CONFLICT_CANCEL) {
                    res->cancelled = true;
                    break;
                }
                if (act == FILE_CONFLICT_SKIP) {
                    res->skipped_items++;
                    continue;
                }
                int dummy_done = 0;
                if (!delete_tree_recursive(dst_api, 0, NULL, NULL, 1, &dummy_done, res)) {
                    break;
                }
            }

            uint32_t err = romfs_rename_path(src_api, dst_api, false);
            if (err != ROMFS_NOERR) {
                record_error(res, err, NULL, clipboard.names[i]);
                continue;
            }

            config_rename_path_prefix(src_api, dst_api);
            res->done_items++;
        }

        if (!res->cancelled && res->error_count == 0) {
            file_ops_clip_clear();
        }
        romfs_mgr_refresh();
        return;
    }

    /* CLIP_COPY: pre-calculate tree size and check free flash space */
    uint64_t total_bytes = 0;
    uint64_t total_sector_bytes = 0;
    int total_files = 0;
    int total_dirs = 0;

    for (int i = 0; i < clipboard.count; i++) {
        char src_api[ROMFS_MGR_PATH_MAX];
        join_api_path(clipboard.src_dir, clipboard.names[i], src_api, sizeof(src_api));
        calc_tree_recursive(src_api, 0, &total_bytes, &total_sector_bytes, &total_files, &total_dirs);
    }

    uint64_t free_bytes = romfs_mgr_free_bytes();
    if (total_sector_bytes > free_bytes) {
        record_error(res, ROMFS_ERR_NO_SPACE, "Not enough free flash space", NULL);
        return;
    }

    uint8_t *io_buf = malloc(ROMFS_FLASH_SECTOR);
    uint32_t chunk_sz = COPY_CHUNK_PRIMARY;
    uint8_t *copy_buf = malloc(chunk_sz);
    if (!copy_buf) {
        chunk_sz = COPY_CHUNK_FALLBACK;
        copy_buf = malloc(chunk_sz);
    }
    if (!io_buf || !copy_buf) {
        free(io_buf);
        free(copy_buf);
        record_error(res, ROMFS_ERR_NO_IO_BUFFER, "Out of memory", NULL);
        return;
    }

    copy_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.policy = FILE_CONFLICT_ASK;
    ctx.conflict_cb = conflict_cb;
    ctx.conflict_ud = conflict_ud;
    ctx.prog_cb = prog_cb;
    ctx.prog_ud = prog_ud;
    ctx.total_bytes = total_bytes;
    ctx.copied_bytes = 0;
    ctx.total_files = total_files;
    ctx.current_file_idx = 0;
    ctx.io_buf = io_buf;
    ctx.copy_buf = copy_buf;
    ctx.copy_chunk = chunk_sz;
    ctx.res = res;

    bool same_dir = (strcmp(clipboard.src_dir, dst_norm) == 0);
    for (int i = 0; i < clipboard.count; i++) {
        char src_api[ROMFS_MGR_PATH_MAX];
        join_api_path(clipboard.src_dir, clipboard.names[i], src_api, sizeof(src_api));
        if (!romfs_mgr_exists(src_api, NULL)) {
            record_error(res, ROMFS_ERR_NO_ENTRY, NULL, clipboard.names[i]);
            continue;
        }

        char dst_name[ROMFS_MAX_NAME_LEN];
        if (same_dir) {
            generate_unique_copy_name(dst_norm, clipboard.names[i], clipboard.is_dir[i],
                                      dst_name, sizeof(dst_name));
        } else {
            romfs_mgr_safe_copy(dst_name, sizeof(dst_name), clipboard.names[i]);
        }

        if (!copy_tree_recursive(&ctx, src_api, dst_norm, dst_name, 0)) {
            break;
        }
    }

    free(copy_buf);
    free(io_buf);
    romfs_mgr_refresh();
}
