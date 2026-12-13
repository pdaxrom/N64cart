/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "core/romfs_mgr.h"

typedef enum {
    FILE_CLIP_NONE = 0,
    FILE_CLIP_COPY,
    FILE_CLIP_MOVE,
} file_clip_mode_t;

typedef enum {
    FILE_CONFLICT_ASK = 0,
    FILE_CONFLICT_OVERWRITE,
    FILE_CONFLICT_SKIP,
    FILE_CONFLICT_OVERWRITE_ALL,
    FILE_CONFLICT_SKIP_ALL,
    FILE_CONFLICT_CANCEL,
} file_conflict_action_t;

typedef file_conflict_action_t (*file_conflict_cb_t)(const char *dst_name, bool is_dir,
                                                     void *user_data);

/* Returns false if the user requested cancel */
typedef bool (*file_progress_cb_t)(const char *title, const char *line1,
                                   const char *line2, int percent, void *user_data);

typedef struct {
    int done_items;
    int skipped_items;
    int error_count;
    bool cancelled;
    bool bg_affected;
    uint32_t last_err;
    char err_msg[64];
    char err_item[ROMFS_MAX_NAME_LEN];
} file_ops_result_t;

/* Clipboard API */
void file_ops_clip_clear(void);
bool file_ops_clip_set(file_clip_mode_t mode, const char *src_dir_api,
                       const file_entry_t *const *entries, int count);
file_clip_mode_t file_ops_clip_mode(void);
int file_ops_clip_count(void);
const char *file_ops_clip_src_dir(void);

/* Directory & tree helpers */
bool file_ops_is_dir_empty(const char *api_path);
bool file_ops_calc_tree(const char *api_path, uint64_t *bytes_out,
                        uint64_t *sector_bytes_out, int *files_out, int *dirs_out);

/* Batch & recursive operations */
void file_ops_delete_list(const char *const *api_paths, int count,
                          file_progress_cb_t prog_cb, void *prog_ud,
                          file_ops_result_t *res_out);

void file_ops_paste(const char *dst_dir_api,
                    file_conflict_cb_t conflict_cb, void *conflict_ud,
                    file_progress_cb_t prog_cb, void *prog_ud,
                    file_ops_result_t *res_out);
