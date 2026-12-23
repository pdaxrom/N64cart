/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <ctype.h>
#include <dir.h>
#include <errno.h>
#include <libdragon.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "../../../fw/romfs/romfs.h"
#include "../../../fw/romfs/romfs_flash.h"
#include "../../../fw/romfs/newlib-romfs.h"
#include "md5.h"
#include "n64cart.h"
#include "syslog.h"
#include "usb/usbd.h"
#include "core/config.h"
#include "core/romfs_mgr.h"

#define ROMFS_POSIX_PREFIX "romfs:/"

static const struct flash_chip flash_chips[] = {
    { 0xc2, 0x201b, 128, "MX66L1G45G" },
    { 0xef, 0x4020, 64,  "W25Q512"    },
    { 0xef, 0x4019, 32,  "W25Q256"    },
    { 0xef, 0x4018, 16,  "W25Q128"    },
    { 0xef, 0x4017, 8,   "W25Q64"     },
    { 0xef, 0x4016, 4,   "W25Q32"     },
    { 0xef, 0x4015, 2,   "W25Q16"     },
};

static const struct flash_chip *used_flash_chip = NULL;

static uint16_t *romfs_flash_map = NULL;
static uint8_t *romfs_flash_list = NULL;
static uint32_t romfs_flash_map_size = 0;
static uint32_t romfs_flash_list_size = 0;
static bool romfs_ready = false;

static file_entry_t files[ROMFS_MGR_MAX_FILES];
static int num_files = 0;
static int dir_depth = 0;
static char current_path[ROMFS_MGR_PATH_MAX];

static int flash_access_lock_depth = 0;
static bool flash_access_restore_cart = false;
static bool flash_access_restore_usb_irq = false;

void romfs_mgr_safe_copy(char *dst, size_t dst_size, const char *src)
{
    if (!dst || dst_size == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t len = strlen(src);
    if (len >= dst_size) {
        len = dst_size - 1;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

void romfs_mgr_safe_append(char *dst, size_t dst_size, const char *suffix)
{
    if (!dst || dst_size == 0 || !suffix) {
        return;
    }

    size_t dst_len = strlen(dst);
    if (dst_len >= dst_size - 1) {
        return;
    }

    size_t avail = dst_size - dst_len - 1;
    size_t suf_len = strlen(suffix);
    if (suf_len > avail) {
        suf_len = avail;
    }
    memcpy(dst + dst_len, suffix, suf_len);
    dst[dst_len + suf_len] = '\0';
}

void romfs_mgr_flash_lock(void)
{
    if (flash_access_lock_depth++ == 0) {
        disable_interrupts();
        flash_access_restore_cart = (C0_STATUS() & C0_INTERRUPT_CART) != 0;
        flash_access_restore_usb_irq = usbd_can_mask_irq();
        if (flash_access_restore_usb_irq) {
            pi_io_write(N64CART_USBCFG, 0);
        }
        set_CART_interrupt(0);
        enable_interrupts();
    }
}

void romfs_mgr_flash_unlock(void)
{
    if (flash_access_lock_depth <= 0) {
        flash_access_lock_depth = 0;
        return;
    }

    if (--flash_access_lock_depth == 0) {
        disable_interrupts();
        set_CART_interrupt(flash_access_restore_cart);
        if (flash_access_restore_usb_irq) {
            flash_access_restore_usb_irq = false;
            pi_io_write(N64CART_USBCFG, N64CART_USB_IRQ_ENABLE);
        }
        enable_interrupts();
    }
}

const struct flash_chip *get_flash_info(void)
{
    return used_flash_chip;
}

uint32_t get_romfs_start_offset(void)
{
    return romfs_align_flash_start(n64cart_fw_size());
}

bool romfs_flash_sector_writable(uint32_t offset)
{
    return used_flash_chip && romfs_flash_sector_in_range(offset, get_romfs_start_offset(),
                                                         used_flash_chip->rom_size * ROMFS_MB);
}

bool romfs_flash_sector_erase(uint32_t offset)
{
#ifdef DEBUG_FS
    syslog(LOG_DEBUG, "%s: offset %08X", __func__, offset);
#endif
    if (!romfs_flash_sector_writable(offset)) {
        return false;
    }
    romfs_mgr_flash_lock();
    flash_mode(0);
    bool result = flash_erase_sector(offset);
    flash_mode(1);
    romfs_mgr_flash_unlock();

    return result;
}

bool romfs_flash_sector_write(uint32_t offset, uint8_t *buffer)
{
#ifdef DEBUG_FS
    syslog(LOG_DEBUG, "%s: offset %08X", __func__, offset);
#endif
    if (!buffer || !romfs_flash_sector_writable(offset)) {
        return false;
    }
    romfs_mgr_flash_lock();
    flash_mode(0);
    bool result = flash_write_sector(offset, buffer);
    flash_mode(1);
    romfs_mgr_flash_unlock();

    return result;
}

bool romfs_flash_sector_read(uint32_t offset, uint8_t *buffer, uint32_t need)
{
#ifdef DEBUG_FS
    syslog(LOG_DEBUG, "%s: offset %08lX, need %ld", __func__, offset, need);
#endif
    romfs_mgr_flash_lock();
    flash_mode(0);
    flash_read(offset, buffer, need);
    flash_mode(1);
    romfs_mgr_flash_unlock();

    return true;
}

void romfs_mgr_detect_flash(void)
{
    uint8_t rxbuf[4];

    romfs_mgr_flash_lock();
    flash_mode(0);
    flash_do_cmd(0x9f, NULL, rxbuf, 4);
    flash_mode(1);
    romfs_mgr_flash_unlock();

    syslog(LOG_INFO, "Flash jedec id %02X %02X %02X", rxbuf[0], rxbuf[1], rxbuf[2]);

    uint8_t mf = rxbuf[0];
    uint16_t id = (uint16_t)((rxbuf[1] << 8) | rxbuf[2]);

    used_flash_chip = NULL;
    for (size_t i = 0; i < sizeof(flash_chips) / sizeof(flash_chips[0]); i++) {
        if (flash_chips[i].mf == mf && flash_chips[i].id == id) {
            used_flash_chip = &flash_chips[i];
            break;
        }
    }
}

bool romfs_mgr_alloc_buffers(void)
{
    if (!used_flash_chip) {
        return false;
    }

    romfs_get_buffers_sizes(used_flash_chip->rom_size * 1024 * 1024,
                            &romfs_flash_map_size, &romfs_flash_list_size);

    romfs_flash_map = malloc(romfs_flash_map_size);
    romfs_flash_list = malloc(romfs_flash_list_size);

    if (!romfs_flash_map || !romfs_flash_list) {
        syslog(LOG_ERR, "Cannot allocate ROMFS buffers");
        return false;
    }

    return true;
}

static void log_map_md5(const uint8_t *buf, size_t size)
{
    md5_context ctx;
    uint8_t digest[16] = { 0 };
    char hex[33] = { 0 };

    md5_init(&ctx);
    md5_digest(&ctx, (uint8_t *)buf, size);
    md5_output(&ctx, digest);

    for (int i = 0; i < 16; i++) {
        snprintf(&hex[i * 2], 3, "%02X", digest[i]);
    }
    syslog(LOG_INFO, "file map md5: %s", hex);
}

bool romfs_mgr_mount(void)
{
    uint32_t fw_size = n64cart_fw_size();
    syslog(LOG_INFO, "flash_map: %lu, flash_list: %lu, fw_size: %lu",
           (unsigned long)romfs_flash_map_size, (unsigned long)romfs_flash_list_size,
           (unsigned long)fw_size);

    if (!used_flash_chip || !romfs_flash_map || !romfs_flash_list ||
            !romfs_start(fw_size, used_flash_chip->rom_size * 1024 * 1024,
                         romfs_flash_map, romfs_flash_list)) {
        syslog(LOG_ERR, "Cannot start romfs!");
        romfs_ready = false;
        return false;
    }

    if (!newlib_romfs_init()) {
        syslog(LOG_ERR, "Can't init newlib filesystem support!");
        romfs_ready = false;
        return false;
    }

    romfs_ready = true;
    romfs_mgr_reset_dir();
    romfs_mgr_refresh();
    log_map_md5((uint8_t *)romfs_flash_map, romfs_flash_map_size);
    return true;
}

static bool current_directory_exists(void)
{
    if (current_path[0] == '\0') {
        return true;
    }

    bool is_dir = false;
    return romfs_mgr_exists(current_path, &is_dir) && is_dir;
}

bool romfs_mgr_reload(void)
{
    if (!used_flash_chip || !romfs_flash_map || !romfs_flash_list) {
        syslog(LOG_ERR, "Cannot reload romfs: buffers are not ready");
        return false;
    }

    uint32_t flash_map_size;
    uint32_t flash_list_size;
    romfs_get_buffers_sizes(used_flash_chip->rom_size * 1024 * 1024, &flash_map_size, &flash_list_size);

    if (flash_map_size != romfs_flash_map_size || flash_list_size != romfs_flash_list_size) {
        syslog(LOG_ERR, "Cannot reload romfs: buffer size changed");
        return false;
    }

    uint32_t fw_size = n64cart_fw_size();
    if (!romfs_start(fw_size, used_flash_chip->rom_size * 1024 * 1024,
                     romfs_flash_map, romfs_flash_list)) {
        syslog(LOG_ERR, "Cannot reload romfs!");
        romfs_ready = false;
        return false;
    }

    syslog(LOG_INFO, "ROMFS reload: ok fw_size=%lu flash_size=%lu", (unsigned long)fw_size,
           (unsigned long)used_flash_chip->rom_size * 1024 * 1024);

    romfs_ready = true;
    if (!current_directory_exists()) {
        syslog(LOG_INFO, "ROMFS reload: current path '%s' disappeared, reset to root", current_path);
        romfs_mgr_reset_dir();
    }
    romfs_mgr_refresh();
    log_map_md5((uint8_t *)romfs_flash_map, romfs_flash_map_size);
    return true;
}

bool romfs_mgr_is_ready(void)
{
    return romfs_ready;
}

uint32_t romfs_mgr_free_bytes(void)
{
    return romfs_ready ? romfs_free() : 0;
}

const char *romfs_mgr_current_path(void)
{
    return current_path;
}

int romfs_mgr_dir_depth(void)
{
    return dir_depth;
}

void romfs_mgr_reset_dir(void)
{
    dir_depth = 0;
    current_path[0] = '\0';
}

bool romfs_mgr_enter_dir(const char *name)
{
    if (!name || name[0] == '\0') {
        return false;
    }
    if (dir_depth + 1 >= ROMFS_MAX_DIRS) {
        syslog(LOG_ERR, "Too many directory levels, cannot enter %s", name);
        return false;
    }

    if (current_path[0] != '\0') {
        romfs_mgr_safe_append(current_path, sizeof(current_path), "/");
    }
    romfs_mgr_safe_append(current_path, sizeof(current_path), name);
    dir_depth++;
    return true;
}

bool romfs_mgr_leave_dir(void)
{
    if (dir_depth == 0) {
        return false;
    }
    dir_depth--;
    char *slash = strrchr(current_path, '/');
    if (slash) {
        *slash = '\0';
    } else {
        current_path[0] = '\0';
    }
    return true;
}

void romfs_mgr_build_entry_path(const char *name, char *out, size_t out_size)
{
    if (!name || !out_size) {
        if (out_size) {
            out[0] = '\0';
        }
        return;
    }
    if (current_path[0] == '\0') {
        romfs_mgr_safe_copy(out, out_size, name);
    } else if (name[0] == '\0') {
        romfs_mgr_safe_copy(out, out_size, current_path);
    } else {
        romfs_mgr_safe_copy(out, out_size, current_path);
        romfs_mgr_safe_append(out, out_size, "/");
        romfs_mgr_safe_append(out, out_size, name);
    }
}

void romfs_mgr_build_api_path(const char *path, char *out, size_t out_size)
{
    if (!out || out_size == 0) {
        return;
    }

    if (!path || path[0] == '\0') {
        romfs_mgr_safe_copy(out, out_size, "/");
    } else if (path[0] == '/') {
        romfs_mgr_safe_copy(out, out_size, path);
    } else {
        romfs_mgr_safe_copy(out, out_size, "/");
        romfs_mgr_safe_append(out, out_size, path);
    }
}

void romfs_mgr_build_posix_path(const char *path, char *out, size_t out_size)
{
    if (!out || out_size == 0) {
        return;
    }

    if (!path || path[0] == '\0') {
        romfs_mgr_safe_copy(out, out_size, ROMFS_POSIX_PREFIX);
        return;
    }

    if (path[0] == '/') {
        snprintf(out, out_size, "romfs:%s", path);
    } else {
        snprintf(out, out_size, ROMFS_POSIX_PREFIX "%s", path);
    }
}

int romfs_mgr_ensure_parent_dir(const char *path)
{
    if (!path) {
        return -1;
    }

    char api_path[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_api_path(path, api_path, sizeof(api_path));

    char *last_sep = strrchr(api_path, '/');
    if (!last_sep || last_sep == api_path) {
        return 0;
    }

    *last_sep = '\0';
    if (api_path[0] == '\0') {
        return 0;
    }

    uint32_t err = romfs_mkdir_path(api_path, true, NULL);
    if (err != ROMFS_NOERR && err != ROMFS_ERR_FILE_EXISTS) {
        return -1;
    }

    return 0;
}

bool romfs_mgr_has_ext(const char *filename, const char *ext)
{
    if (!filename || !ext || ext[0] == '\0') {
        return false;
    }

    size_t file_len = strlen(filename);
    size_t ext_len = strlen(ext);
    if (file_len < ext_len + 2) {
        return false;
    }

    if (filename[file_len - ext_len - 1] != '.') {
        return false;
    }

    return strcasecmp(&filename[file_len - ext_len], ext) == 0;
}

file_kind_t romfs_mgr_classify(const char *name, bool is_dir)
{
    if (is_dir) {
        return FILE_KIND_DIR;
    }
    if (!name || name[0] == '\0') {
        return FILE_KIND_OTHER;
    }

    if (romfs_mgr_has_ext(name, "Z64") || romfs_mgr_has_ext(name, "V64") ||
            romfs_mgr_has_ext(name, "N64")) {
        return FILE_KIND_N64_ROM;
    }

    if (romfs_mgr_has_ext(name, "NES") || romfs_mgr_has_ext(name, "SFC") ||
            romfs_mgr_has_ext(name, "SMC") || romfs_mgr_has_ext(name, "GB") ||
            romfs_mgr_has_ext(name, "GBC") || romfs_mgr_has_ext(name, "SMS") ||
            romfs_mgr_has_ext(name, "GG") || romfs_mgr_has_ext(name, "SG")) {
        return FILE_KIND_EMU_ROM;
    }

    if (romfs_mgr_has_ext(name, "MPK")) {
        return FILE_KIND_MPK;
    }

    if (romfs_mgr_has_ext(name, "JPG") || romfs_mgr_has_ext(name, "JPEG") ||
            romfs_mgr_has_ext(name, "PNG") || romfs_mgr_has_ext(name, "TGA") ||
            romfs_mgr_has_ext(name, "BMP") || romfs_mgr_has_ext(name, "GIF") ||
            romfs_mgr_has_ext(name, "PIC") || romfs_mgr_has_ext(name, "PNM") ||
            romfs_mgr_has_ext(name, "PPM") || romfs_mgr_has_ext(name, "PGM")) {
        return FILE_KIND_IMAGE;
    }

    if (romfs_mgr_has_ext(name, "TXT") || romfs_mgr_has_ext(name, "CFG") ||
            romfs_mgr_has_ext(name, "CHT") || romfs_mgr_has_ext(name, "ENV") ||
            romfs_mgr_has_ext(name, "INI") ||
            romfs_mgr_has_ext(name, "MD") || romfs_mgr_has_ext(name, "LOG") || romfs_mgr_has_ext(name, "NFO") ||
            romfs_mgr_has_ext(name, "JSON") || romfs_mgr_has_ext(name, "CSV") ||
            romfs_mgr_has_ext(name, "XML") || romfs_mgr_has_ext(name, "YML") ||
            romfs_mgr_has_ext(name, "YAML") || romfs_mgr_has_ext(name, "C") ||
            romfs_mgr_has_ext(name, "H") || romfs_mgr_has_ext(name, "SH") ||
            romfs_mgr_has_ext(name, "LST")) {
        return FILE_KIND_TEXT;
    }

    return FILE_KIND_OTHER;
}

const char *romfs_mgr_human_size(double bytes, char *buf, size_t bufsize)
{
    static const char *const units[] = { "B", "KB", "MB", "GB" };
    int unit_index = 0;

    while (bytes >= 1024.0 && unit_index < 3) {
        bytes /= 1024.0;
        unit_index++;
    }

    if (unit_index == 0) {
        snprintf(buf, bufsize, "%.0f %s", bytes, units[unit_index]);
    } else {
        snprintf(buf, bufsize, "%.1f %s", bytes, units[unit_index]);
    }
    return buf;
}

const char *romfs_mgr_basename(const char *path)
{
    if (!path) {
        return "";
    }
    const char *slash = strrchr(path, '/');
    return slash ? (slash + 1) : path;
}

static int file_entry_cmp(const void *lhs, const void *rhs)
{
    const file_entry_t *a = (const file_entry_t *)lhs;
    const file_entry_t *b = (const file_entry_t *)rhs;

    if (a->is_dir != b->is_dir) {
        return a->is_dir ? -1 : 1;
    }

    return strcasecmp(a->name, b->name);
}

void romfs_mgr_refresh(void)
{
    num_files = 0;

    if (!romfs_ready) {
        return;
    }

    if (dir_depth > 0) {
        romfs_mgr_safe_copy(files[0].name, sizeof(files[0].name), "..");
        files[0].path[0] = '\0';
        files[0].size = 0;
        files[0].is_dir = true;
        files[0].is_parent = true;
        files[0].kind = FILE_KIND_DIR;
        num_files = 1;
    }

    char dir_path[ROMFS_MGR_PATH_MAX + 8];
    romfs_mgr_build_posix_path(current_path, dir_path, sizeof(dir_path));

    dir_t dir_entry;
    errno = 0;
    int res = dir_findfirst(dir_path, &dir_entry);
    if (res < 0) {
        if (errno && errno != ENOENT) {
            syslog(LOG_ERR, "dir_findfirst failed for %s (errno %d)", dir_path, errno);
        }
        return;
    }

    bool stopped_early = false;
    while (res == 0) {
        const char *base_name = dir_entry.d_name;
        if (base_name && base_name[0] != '\0' && strcmp(base_name, ".") != 0 && strcmp(base_name, "..") != 0) {
            if (num_files >= ROMFS_MGR_MAX_FILES) {
                stopped_early = true;
                break;
            }

            char path_buf[ROMFS_MGR_PATH_MAX];
            romfs_mgr_build_entry_path(base_name, path_buf, sizeof(path_buf));

            char api_path[ROMFS_MGR_PATH_MAX];
            romfs_mgr_build_api_path(path_buf, api_path, sizeof(api_path));

            romfs_entry entry_info;
            bool have_entry = (romfs_get_entry_path(api_path, &entry_info) == ROMFS_NOERR);

            bool is_dir = (dir_entry.d_type == DT_DIR);
            bool is_system = false;
            size_t file_size = (dir_entry.d_size >= 0) ? (size_t)dir_entry.d_size : 0;

            if (have_entry) {
                is_dir = (entry_info.attr.names.type == ROMFS_TYPE_DIR);
                is_system = (entry_info.attr.names.mode & ROMFS_MODE_SYSTEM) != 0;
                if (!is_dir && entry_info.attr.names.type <= ROMFS_TYPE_FLASHMAP) {
                    is_system = true;
                }
                file_size = entry_info.size;
            }

            if (!is_dir && config_has_settings_pin() &&
                    strcasecmp(api_path, CONFIG_FILE_PATH) == 0) {
                is_system = true;
            }

            if (!is_system) {
                romfs_mgr_safe_copy(files[num_files].name, sizeof(files[num_files].name), base_name);
                romfs_mgr_safe_copy(files[num_files].path, sizeof(files[num_files].path), api_path);
                files[num_files].size = file_size;
                files[num_files].is_dir = is_dir;
                files[num_files].is_parent = false;
                files[num_files].kind = romfs_mgr_classify(base_name, is_dir);
                num_files++;
            }
        }

        res = dir_findnext(dir_path, &dir_entry);
    }

    if (res == 0 && stopped_early) {
        do {
            res = dir_findnext(dir_path, &dir_entry);
        } while (res == 0);
    }

    int sort_start = (dir_depth > 0) ? 1 : 0;
    if (num_files - sort_start > 1) {
        qsort(&files[sort_start], (size_t)(num_files - sort_start), sizeof(files[0]), file_entry_cmp);
    }
}

int romfs_mgr_file_count(void)
{
    return num_files;
}

const file_entry_t *romfs_mgr_file_at(int index)
{
    if (index < 0 || index >= num_files) {
        return NULL;
    }
    return &files[index];
}

bool romfs_mgr_exists(const char *path, bool *is_dir)
{
    if (!romfs_ready || !path || path[0] == '\0') {
        return false;
    }

    char api_path[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_api_path(path, api_path, sizeof(api_path));

    romfs_entry entry;
    if (romfs_get_entry_path(api_path, &entry) != ROMFS_NOERR) {
        return false;
    }

    if (is_dir) {
        *is_dir = (entry.attr.names.type == ROMFS_TYPE_DIR);
    }
    return true;
}

static bool is_valid_entry_name(const char *name)
{
    if (!name || name[0] == '\0') {
        return false;
    }
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        return false;
    }
    size_t len = strlen(name);
    if (len >= ROMFS_MAX_NAME_LEN) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        if (name[i] == '/' || name[i] == '\\') {
            return false;
        }
    }
    return true;
}

uint32_t romfs_mgr_delete_entry(const file_entry_t *entry)
{
    if (!romfs_ready || !entry || entry->is_parent) {
        return ROMFS_ERR_OPERATION;
    }

    char api_path[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_api_path(entry->path, api_path, sizeof(api_path));

    uint32_t err;
    if (entry->is_dir) {
        err = romfs_rmdir_path(api_path);
    } else {
        err = romfs_delete_path(api_path);
    }

    if (err == ROMFS_NOERR) {
        romfs_mgr_refresh();
    }
    return err;
}

uint32_t romfs_mgr_rename_entry(const file_entry_t *entry, const char *new_name)
{
    if (!romfs_ready || !entry || entry->is_parent || !is_valid_entry_name(new_name)) {
        return ROMFS_ERR_OPERATION;
    }

    char src_api[ROMFS_MGR_PATH_MAX];
    char dst_rel[ROMFS_MGR_PATH_MAX];
    char dst_api[ROMFS_MGR_PATH_MAX];

    romfs_mgr_build_api_path(entry->path, src_api, sizeof(src_api));
    romfs_mgr_build_entry_path(new_name, dst_rel, sizeof(dst_rel));
    romfs_mgr_build_api_path(dst_rel, dst_api, sizeof(dst_api));

    if (strcmp(src_api, dst_api) == 0) {
        return ROMFS_NOERR;
    }

    uint32_t err = romfs_rename_path(src_api, dst_api, false);
    if (err == ROMFS_NOERR) {
        romfs_mgr_refresh();
    }
    return err;
}

uint32_t romfs_mgr_create_dir(const char *name)
{
    if (!romfs_ready || !is_valid_entry_name(name)) {
        return ROMFS_ERR_OPERATION;
    }

    char rel[ROMFS_MGR_PATH_MAX];
    char api[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_entry_path(name, rel, sizeof(rel));
    romfs_mgr_build_api_path(rel, api, sizeof(api));

    uint32_t err = romfs_mkdir_path(api, false, NULL);
    if (err == ROMFS_NOERR) {
        romfs_mgr_refresh();
    }
    return err;
}
