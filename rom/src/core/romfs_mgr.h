/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../../../fw/romfs/romfs.h"
#include "main.h"

#define ROMFS_MGR_PATH_MAX   256
#define ROMFS_MGR_MAX_FILES  128

typedef enum {
    FILE_KIND_DIR = 0,
    FILE_KIND_N64_ROM,
    FILE_KIND_EMU_ROM,
    FILE_KIND_MPK,
    FILE_KIND_IMAGE,
    FILE_KIND_TEXT,
    FILE_KIND_OTHER,
} file_kind_t;

typedef struct {
    char name[ROMFS_MAX_NAME_LEN];
    char path[ROMFS_MGR_PATH_MAX];
    size_t size;
    bool is_dir;
    bool is_parent;
    file_kind_t kind;
} file_entry_t;

void romfs_mgr_flash_lock(void);
void romfs_mgr_flash_unlock(void);

void romfs_mgr_detect_flash(void);
bool romfs_mgr_alloc_buffers(void);
bool romfs_mgr_mount(void);
bool romfs_mgr_reload(void);
bool romfs_mgr_is_ready(void);

uint32_t romfs_mgr_free_bytes(void);
const char *romfs_mgr_current_path(void);
int romfs_mgr_dir_depth(void);
void romfs_mgr_reset_dir(void);
bool romfs_mgr_enter_dir(const char *name);
bool romfs_mgr_leave_dir(void);
void romfs_mgr_refresh(void);

int romfs_mgr_file_count(void);
const file_entry_t *romfs_mgr_file_at(int index);
bool romfs_mgr_exists(const char *path, bool *is_dir);

uint32_t romfs_mgr_delete_entry(const file_entry_t *entry);
uint32_t romfs_mgr_rename_entry(const file_entry_t *entry, const char *new_name);
uint32_t romfs_mgr_create_dir(const char *name);

void romfs_mgr_safe_copy(char *dst, size_t dst_size, const char *src);
void romfs_mgr_safe_append(char *dst, size_t dst_size, const char *suffix);
void romfs_mgr_build_entry_path(const char *name, char *out, size_t out_size);
void romfs_mgr_build_api_path(const char *path, char *out, size_t out_size);
void romfs_mgr_build_posix_path(const char *path, char *out, size_t out_size);
int romfs_mgr_ensure_parent_dir(const char *path);
bool romfs_mgr_has_ext(const char *filename, const char *ext);
file_kind_t romfs_mgr_classify(const char *name, bool is_dir);
const char *romfs_mgr_human_size(double bytes, char *buf, size_t bufsize);
const char *romfs_mgr_basename(const char *path);
