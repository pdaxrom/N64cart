/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "core/bootenv.h"

#ifndef BOOTENV_HOST_TEST
#include "../../../fw/romfs/romfs.h"
#include "core/rom_loader.h"
#include "core/romfs_mgr.h"
#include "syslog.h"
#endif

static uint32_t read_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) |
           (uint32_t)p[3];
}

static void write_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v & 0xFFu);
}

static bool is_kernname_key(const char *key)
{
    return key && (strcmp(key, "kernname") == 0 || strcmp(key, "Kernname") == 0);
}

static void set_err(char *err_buf, size_t err_size, const char *msg)
{
    if (!err_buf || err_size == 0) {
        return;
    }
    if (!msg) {
        err_buf[0] = '\0';
        return;
    }
    snprintf(err_buf, err_size, "%s", msg);
}

void bootenv_init(bootenv_list_t *list)
{
    if (!list) {
        return;
    }
    memset(list, 0, sizeof(*list));
}

uint32_t bootenv_crc32(const uint8_t *data, size_t len)
{
    uint32_t crc = 0xFFFFFFFFu;
    while (len--) {
        crc ^= *data++;
        for (int i = 0; i < 8; i++) {
            crc = (crc >> 1) ^ ((crc & 1u) ? 0xEDB88320u : 0u);
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

void bootenv_swap32(uint8_t *buf, size_t len)
{
    if (!buf) {
        return;
    }
    for (size_t i = 0; i + 3 < len; i += 4) {
        uint8_t t = buf[i];
        buf[i] = buf[i + 3];
        buf[i + 3] = t;
        t = buf[i + 1];
        buf[i + 1] = buf[i + 2];
        buf[i + 2] = t;
    }
}

bool bootenv_is_printable_ascii(const char *s)
{
    if (!s) {
        return false;
    }
    for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; p++) {
        if (*p < 0x20 || *p > 0x7E) {
            return false;
        }
    }
    return true;
}

size_t bootenv_payload_size(const bootenv_list_t *list)
{
    if (!list || list->count <= 0) {
        return 0;
    }
    size_t total = 0;
    for (int i = 0; i < list->count; i++) {
        total += strlen(list->vars[i].key) + 1 + strlen(list->vars[i].val) + 1;
    }
    return total + 1; /* Final extra NUL */
}

int bootenv_find_key(const bootenv_list_t *list, const char *key)
{
    if (!list || !key || key[0] == '\0') {
        return -1;
    }
    for (int i = 0; i < list->count; i++) {
        if (strcmp(list->vars[i].key, key) == 0) {
            return i;
        }
    }
    return -1;
}

int bootenv_find_kernname(const bootenv_list_t *list)
{
    if (!list) {
        return -1;
    }
    for (int i = 0; i < list->count; i++) {
        if (is_kernname_key(list->vars[i].key)) {
            return i;
        }
    }
    return -1;
}

bool bootenv_validate_var(const bootenv_list_t *list, int skip_idx,
                          const char *key, const char *val,
                          char *err_buf, size_t err_size)
{
    set_err(err_buf, err_size, NULL);
    if (!list || !key || !val) {
        set_err(err_buf, err_size, "Invalid argument");
        return false;
    }

    size_t klen = strlen(key);
    size_t vlen = strlen(val);

    if (klen == 0) {
        set_err(err_buf, err_size, "Variable name cannot be empty");
        return false;
    }
    if (klen >= BOOTENV_KEY_MAX) {
        set_err(err_buf, err_size, "Variable name too long");
        return false;
    }
    if (vlen >= BOOTENV_VAL_MAX) {
        set_err(err_buf, err_size, "Variable value too long");
        return false;
    }
    if (!bootenv_is_printable_ascii(key) || strchr(key, '=') != NULL) {
        set_err(err_buf, err_size, "Name must be ASCII without '='");
        return false;
    }
    if (!bootenv_is_printable_ascii(val)) {
        set_err(err_buf, err_size, "Value must be printable ASCII");
        return false;
    }

    if (is_kernname_key(key)) {
        if (strncmp(val, "/unix", 5) != 0) {
            set_err(err_buf, err_size, "kernname must start with /unix");
            return false;
        }
        if (vlen > BOOTENV_KERNNAME_MAX) {
            set_err(err_buf, err_size, "kernname max length is 99 chars");
            return false;
        }
    }

    for (int i = 0; i < list->count; i++) {
        if (i == skip_idx) {
            continue;
        }
        if (strcmp(list->vars[i].key, key) == 0 ||
                (is_kernname_key(key) && is_kernname_key(list->vars[i].key))) {
            set_err(err_buf, err_size, "Duplicate variable name");
            return false;
        }
    }

    if (skip_idx < 0 && list->count >= BOOTENV_MAX_VARS) {
        set_err(err_buf, err_size, "Too many variables (max 32)");
        return false;
    }

    size_t total = 0;
    for (int i = 0; i < list->count; i++) {
        if (i == skip_idx) {
            continue;
        }
        total += strlen(list->vars[i].key) + 1 + strlen(list->vars[i].val) + 1;
    }
    total += klen + 1 + vlen + 1 + 1; /* record + trailing NUL + final NUL */

    if (total > BOOTENV_CAPACITY) {
        snprintf(err_buf, err_size, "Exceeds 496 B limit (%u B)", (unsigned)total);
        return false;
    }

    return true;
}

bool bootenv_set_var(bootenv_list_t *list, int edit_idx,
                     const char *key, const char *val,
                     char *err_buf, size_t err_size)
{
    if (!bootenv_validate_var(list, edit_idx, key, val, err_buf, err_size)) {
        return false;
    }

    int target = edit_idx;
    if (target < 0 || target >= list->count) {
        target = list->count++;
    }

    snprintf(list->vars[target].key, sizeof(list->vars[target].key), "%s", key);
    snprintf(list->vars[target].val, sizeof(list->vars[target].val), "%s", val);
    return true;
}

bool bootenv_delete_var(bootenv_list_t *list, int idx)
{
    if (!list || idx < 0 || idx >= list->count) {
        return false;
    }
    for (int i = idx; i + 1 < list->count; i++) {
        list->vars[i] = list->vars[i + 1];
    }
    list->count--;
    memset(&list->vars[list->count], 0, sizeof(list->vars[list->count]));
    return true;
}

bool bootenv_encode_block(const bootenv_list_t *list, uint8_t out_block[BOOTENV_BYTES],
                          uint32_t *out_len, uint32_t *out_crc)
{
    if (out_len) {
        *out_len = 0;
    }
    if (out_crc) {
        *out_crc = 0;
    }
    if (!out_block) {
        return false;
    }

    memset(out_block, 0, BOOTENV_BYTES);

    if (!list || list->count <= 0) {
        return true;
    }

    uint8_t *payload = out_block + BOOTENV_HEADER_BYTES;
    size_t pos = 0;

    for (int i = 0; i < list->count; i++) {
        const char *k = list->vars[i].key;
        const char *v = list->vars[i].val;
        size_t klen = strlen(k);
        size_t vlen = strlen(v);
        if (klen == 0 || !bootenv_is_printable_ascii(k) || strchr(k, '=') != NULL ||
                !bootenv_is_printable_ascii(v)) {
            memset(out_block, 0, BOOTENV_BYTES);
            return false;
        }
        size_t rec_len = klen + 1 + vlen + 1;
        if (pos + rec_len + 1 > BOOTENV_CAPACITY) {
            memset(out_block, 0, BOOTENV_BYTES);
            return false;
        }
        memcpy(payload + pos, k, klen);
        pos += klen;
        payload[pos++] = '=';
        memcpy(payload + pos, v, vlen);
        pos += vlen;
        payload[pos++] = '\0';
    }

    payload[pos++] = '\0'; /* Second trailing NUL */
    if (pos < 2 || pos > BOOTENV_CAPACITY) {
        memset(out_block, 0, BOOTENV_BYTES);
        return false;
    }

    uint32_t crc = bootenv_crc32(payload, pos);
    memcpy(out_block, BOOTENV_MAGIC, BOOTENV_MAGIC_LEN);
    write_be32(out_block + 8, (uint32_t)pos);
    write_be32(out_block + 12, crc);

    if (out_len) {
        *out_len = (uint32_t)pos;
    }
    if (out_crc) {
        *out_crc = crc;
    }
    return true;
}

bootenv_status_t bootenv_decode_block(const uint8_t block[BOOTENV_BYTES], bootenv_list_t *out)
{
    if (out) {
        bootenv_init(out);
    }
    if (!block) {
        return BOOTENV_STATUS_INVALID;
    }

    bool all_zero = true;
    bool all_ff = true;
    for (int i = 0; i < BOOTENV_BYTES; i++) {
        if (block[i] != 0x00) {
            all_zero = false;
        }
        if (block[i] != 0xFF) {
            all_ff = false;
        }
    }
    if (all_zero || all_ff) {
        return BOOTENV_STATUS_EMPTY;
    }

    if (memcmp(block, BOOTENV_MAGIC, BOOTENV_MAGIC_LEN) != 0) {
        return BOOTENV_STATUS_NO_MAGIC;
    }

    uint32_t n = read_be32(block + 8);
    uint32_t expected_crc = read_be32(block + 12);
    const uint8_t *p = block + BOOTENV_HEADER_BYTES;

    if (n < 2 || n > BOOTENV_CAPACITY || p[n - 1] != 0 || p[n - 2] != 0) {
        return BOOTENV_STATUS_INVALID;
    }
    if (bootenv_crc32(p, n) != expected_crc) {
        return BOOTENV_STATUS_INVALID;
    }

    bootenv_list_t parsed;
    bootenv_init(&parsed);
    bool seen_kernname = false;

    for (uint32_t i = 0; i < n - 1; i++) {
        uint32_t start = i;
        uint32_t eq = n;
        while (i < n && p[i] != 0) {
            if (p[i] < 0x20 || p[i] > 0x7E) {
                return BOOTENV_STATUS_INVALID;
            }
            if (p[i] == '=' && eq == n) {
                eq = i;
            }
            i++;
        }
        if (i >= n || eq == n || eq == start) {
            return BOOTENV_STATUS_INVALID;
        }

        size_t klen = (size_t)(eq - start);
        size_t vlen = (size_t)(i - (eq + 1));
        if (klen >= BOOTENV_KEY_MAX || vlen >= BOOTENV_VAL_MAX ||
                parsed.count >= BOOTENV_MAX_VARS) {
            return BOOTENV_STATUS_INVALID;
        }

        char key[BOOTENV_KEY_MAX];
        char val[BOOTENV_VAL_MAX];
        memcpy(key, p + start, klen);
        key[klen] = '\0';
        memcpy(val, p + eq + 1, vlen);
        val[vlen] = '\0';

        if (is_kernname_key(key)) {
            if (seen_kernname || vlen > BOOTENV_KERNNAME_MAX || strncmp(val, "/unix", 5) != 0) {
                return BOOTENV_STATUS_INVALID;
            }
            seen_kernname = true;
        }

        memcpy(parsed.vars[parsed.count].key, key, klen + 1);
        memcpy(parsed.vars[parsed.count].val, val, vlen + 1);
        parsed.count++;
    }

    if (out) {
        *out = parsed;
    }
    return BOOTENV_STATUS_OK;
}

const char *bootenv_status_label(bootenv_status_t status)
{
    switch (status) {
    case BOOTENV_STATUS_OK:       return "IP64ENV1 OK";
    case BOOTENV_STATUS_EMPTY:    return "Empty";
    case BOOTENV_STATUS_NO_MAGIC: return "Non-IP64 Data";
    default:                      return "Invalid CRC/Fmt";
    }
}

#ifndef BOOTENV_HOST_TEST

static uint8_t env_io_buf[ROMFS_FLASH_SECTOR];
static char env_text_buf[2048];

void bootenv_default_env_path(const char *rom_path, char *out_path, size_t out_size)
{
    if (!out_path || out_size == 0) {
        return;
    }
    const char *base = romfs_mgr_basename(rom_path ? rom_path : "");
    const char *dot = strrchr(base, '.');
    size_t stem_len = dot ? (size_t)(dot - base) : strlen(base);

    const char *prefix = BOOTENV_DIR "/";
    const char *suffix = ".env";
    size_t prefix_len = strlen(prefix);
    size_t suffix_len = strlen(suffix);

    if (prefix_len + suffix_len + 1 >= out_size) {
        out_path[0] = '\0';
        return;
    }

    size_t max_stem = out_size - 1 - prefix_len - suffix_len;
    if (stem_len > max_stem) {
        stem_len = max_stem;
    }

    memcpy(out_path, prefix, prefix_len);
    memcpy(out_path + prefix_len, base, stem_len);
    memcpy(out_path + prefix_len + stem_len, suffix, suffix_len + 1);
}

bool bootenv_env_file_exists(const char *env_path)
{
    if (!env_path || env_path[0] == '\0') {
        return false;
    }
    romfs_file file;
    char api_path[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_api_path(env_path, api_path, sizeof(api_path));
    if (romfs_open_path(api_path, &file, NULL) != ROMFS_NOERR) {
        return false;
    }
    romfs_close_file(&file);
    return true;
}

static void trim_line(char *s)
{
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\r' || s[len - 1] == '\n' ||
                       s[len - 1] == ' ' || s[len - 1] == '\t')) {
        s[--len] = '\0';
    }
    char *p = s;
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (p != s) {
        memmove(s, p, strlen(p) + 1);
    }
}

bool bootenv_load_env_file(const char *env_path, bootenv_list_t *out, bool *file_exists_out)
{
    if (out) {
        bootenv_init(out);
    }
    if (file_exists_out) {
        *file_exists_out = false;
    }
    if (!env_path || env_path[0] == '\0' || !out) {
        return false;
    }

    romfs_file file;
    char api_path[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_api_path(env_path, api_path, sizeof(api_path));
    if (romfs_open_path(api_path, &file, NULL) != ROMFS_NOERR) {
        return false;
    }

    if (file_exists_out) {
        *file_exists_out = true;
    }

    uint32_t sz = file.entry.size;
    if (sz >= sizeof(env_text_buf)) {
        sz = sizeof(env_text_buf) - 1;
    }
    uint32_t rd = romfs_read_file(env_text_buf, sz, &file);
    romfs_close_file(&file);
    env_text_buf[rd] = '\0';

    char *cursor = env_text_buf;
    while (*cursor) {
        char *eol = cursor;
        while (*eol && *eol != '\n' && *eol != '\r') {
            eol++;
        }
        char saved = *eol;
        *eol = '\0';

        trim_line(cursor);
        if (cursor[0] != '\0' && cursor[0] != '#' && cursor[0] != ';') {
            char *eq = strchr(cursor, '=');
            if (eq && eq > cursor) {
                *eq = '\0';
                char *key = cursor;
                char *val = eq + 1;
                char err[64];
                if (!bootenv_set_var(out, -1, key, val, err, sizeof(err))) {
                    syslog(LOG_WARNING, "bootenv: skipping invalid entry '%s' in %s (%s)",
                           key, api_path, err);
                }
            }
        }

        if (saved == '\0') {
            break;
        }
        cursor = eol + 1;
        while (*cursor == '\n' || *cursor == '\r') {
            cursor++;
        }
    }

    return true;
}

bool bootenv_save_env_file(const char *env_path, const bootenv_list_t *list)
{
    if (!env_path || env_path[0] == '\0' || !list) {
        return false;
    }

    char api_path[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_api_path(env_path, api_path, sizeof(api_path));

    int len = snprintf(env_text_buf, sizeof(env_text_buf),
                       "# IP64 boot environment variables\n");
    if (len < 0) {
        return false;
    }

    for (int i = 0; i < list->count; i++) {
        int n = snprintf(env_text_buf + len, sizeof(env_text_buf) - (size_t)len,
                         "%s=%s\n", list->vars[i].key, list->vars[i].val);
        if (n <= 0 || (size_t)(len + n) >= sizeof(env_text_buf)) {
            return false;
        }
        len += n;
    }

    if (romfs_mgr_ensure_parent_dir(api_path) != 0) {
        syslog(LOG_ERR, "bootenv: failed to ensure dir for %s", api_path);
        return false;
    }

    romfs_delete_path(api_path);

    romfs_file file;
    uint32_t err = romfs_create_path(api_path, &file, ROMFS_MODE_READWRITE,
                                     ROMFS_TYPE_MISC, env_io_buf, false);
    if (err != ROMFS_NOERR) {
        syslog(LOG_ERR, "bootenv: create %s failed (%s)", api_path, romfs_strerror(err));
        return false;
    }

    uint32_t wrote = romfs_write_file(env_text_buf, (uint32_t)len, &file);
    uint32_t werr = file.err;
    uint32_t cerr = romfs_close_file(&file);
    if (wrote != (uint32_t)len || werr != ROMFS_NOERR || cerr != ROMFS_NOERR) {
        syslog(LOG_ERR, "bootenv: write %s failed (%s/%s)",
               api_path, romfs_strerror(werr), romfs_strerror(cerr));
        romfs_delete_path(api_path);
        return false;
    }

    syslog(LOG_INFO, "bootenv: saved %s (%d vars, %d bytes)", api_path, list->count, len);
    romfs_mgr_refresh();
    return true;
}

bool bootenv_delete_env_file(const char *env_path)
{
    if (!env_path || env_path[0] == '\0') {
        return false;
    }
    char api_path[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_api_path(env_path, api_path, sizeof(api_path));
    uint32_t err = romfs_delete_path(api_path);
    if (err == ROMFS_NOERR) {
        romfs_mgr_refresh();
        return true;
    }
    return false;
}

bool bootenv_load_sra_file(const char *sra_path, bootenv_list_t *out,
                           bootenv_status_t *status_out)
{
    if (out) {
        bootenv_init(out);
    }
    if (status_out) {
        *status_out = BOOTENV_STATUS_INVALID;
    }
    if (!sra_path || sra_path[0] == '\0') {
        return false;
    }

    romfs_file file;
    char api_path[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_api_path(sra_path, api_path, sizeof(api_path));
    if (romfs_open_path(api_path, &file, NULL) != ROMFS_NOERR) {
        return false;
    }

    if (file.entry.size != BOOTENV_SRAM_SIZE) {
        syslog(LOG_WARNING, "bootenv: %s size is %lu (expected %d)",
               api_path, (unsigned long)file.entry.size, BOOTENV_SRAM_SIZE);
        romfs_close_file(&file);
        return false;
    }

    uint8_t block[BOOTENV_BYTES];
    uint32_t rd = romfs_read_file(block, sizeof(block), &file);
    romfs_close_file(&file);
    if (rd != sizeof(block)) {
        return false;
    }

    bootenv_swap32(block, sizeof(block));
    bootenv_status_t st = bootenv_decode_block(block, out);
    if (status_out) {
        *status_out = st;
    }
    return true;
}

static bool write_sra_buffer(const char *api_path, const uint8_t *buf, size_t size)
{
    if (romfs_mgr_ensure_parent_dir(api_path) != 0) {
        syslog(LOG_ERR, "bootenv: failed to ensure dir for %s", api_path);
        return false;
    }

    char posix_path[ROMFS_MGR_PATH_MAX + 8];
    romfs_mgr_build_posix_path(api_path, posix_path, sizeof(posix_path));

    remove(posix_path);

    FILE *fp = fopen(posix_path, "wb");
    if (!fp) {
        syslog(LOG_ERR, "bootenv: fopen %s for write failed", posix_path);
        return false;
    }

    size_t offset = 0;
    bool err = false;
    while (offset < size) {
        size_t chunk = size - offset;
        if (chunk > 4096) {
            chunk = 4096;
        }
        if (fwrite(buf + offset, 1, chunk, fp) != chunk) {
            err = true;
            break;
        }
        offset += chunk;
    }
    if (fflush(fp) != 0) {
        err = true;
    }
    if (fclose(fp) != 0) {
        err = true;
    }
    if (err) {
        remove(posix_path);
        return false;
    }

    romfs_mgr_refresh();
    return true;
}

bool bootenv_save_sra_file(const char *sra_path, const bootenv_list_t *list,
                           bool create_if_missing)
{
    if (!sra_path || sra_path[0] == '\0' || !list) {
        return false;
    }

    char api_path[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_api_path(sra_path, api_path, sizeof(api_path));

    uint8_t *buf = rom_loader_save_buffer();
    if (!buf) {
        return false;
    }

    romfs_file file;
    if (romfs_open_path(api_path, &file, NULL) == ROMFS_NOERR) {
        if (file.entry.size != BOOTENV_SRAM_SIZE) {
            romfs_close_file(&file);
            syslog(LOG_ERR, "bootenv: refuse to patch %s (size=%lu != %d)",
                   api_path, (unsigned long)file.entry.size, BOOTENV_SRAM_SIZE);
            return false;
        }
        uint32_t total = 0;
        while (total < BOOTENV_SRAM_SIZE) {
            uint32_t chunk = BOOTENV_SRAM_SIZE - total;
            if (chunk > 4096) {
                chunk = 4096;
            }
            uint32_t rd = romfs_read_file(buf + total, chunk, &file);
            if (rd == 0) {
                break;
            }
            total += rd;
        }
        romfs_close_file(&file);
        if (total != BOOTENV_SRAM_SIZE) {
            syslog(LOG_ERR, "bootenv: short read %lu/%d from %s",
                   (unsigned long)total, BOOTENV_SRAM_SIZE, api_path);
            return false;
        }
    } else if (create_if_missing) {
        memset(buf, 0, BOOTENV_SRAM_SIZE);
    } else {
        return false;
    }

    uint8_t block[BOOTENV_BYTES];
    uint32_t plen = 0;
    uint32_t crc = 0;
    if (!bootenv_encode_block(list, block, &plen, &crc)) {
        return false;
    }
    bootenv_swap32(block, sizeof(block));
    memcpy(buf, block, sizeof(block));

    if (!write_sra_buffer(api_path, buf, BOOTENV_SRAM_SIZE)) {
        return false;
    }

    syslog(LOG_INFO, "bootenv: updated %s (%d vars, len=%lu, crc=%08lX)",
           api_path, list->count, (unsigned long)plen, (unsigned long)crc);
    return true;
}

bool bootenv_create_empty_sra(const char *sra_path)
{
    bootenv_list_t empty;
    bootenv_init(&empty);
    return bootenv_save_sra_file(sra_path, &empty, true);
}

#endif /* !BOOTENV_HOST_TEST */
