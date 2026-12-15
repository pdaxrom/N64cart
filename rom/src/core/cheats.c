/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "../../../fw/romfs/romfs.h"
#include "core/cheats.h"
#include "syslog.h"

static bool cheat_file_exists_romfs(const char *path)
{
    romfs_file file;
    char api_path[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_api_path(path, api_path, sizeof(api_path));
    if (romfs_open_path(api_path, &file, NULL) != ROMFS_NOERR) {
        return false;
    }
    romfs_close_file(&file);
    return true;
}

static int hex_digit_val(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    return -1;
}

static const char *skip_ws(const char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') {
        s++;
    }
    return s;
}

static void trim_inplace(char *s)
{
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
                       s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = '\0';
    }
    const char *p = skip_ws(s);
    if (p != s) {
        memmove(s, p, strlen(p) + 1);
    }
}

void cheats_default_path(const char *rom_path, char *out_path, size_t out_size)
{
    if (!out_path || out_size == 0) {
        return;
    }
    const char *base = romfs_mgr_basename(rom_path ? rom_path : "");
    const char *dot = strrchr(base, '.');
    size_t stem_len = dot ? (size_t)(dot - base) : strlen(base);

    const char *prefix = CHEATS_DIR "/";
    const char *suffix = ".cht";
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

bool cheats_find_file(const char *rom_path, const char *game_id, char *out_path, size_t out_size)
{
    if (!out_path || out_size == 0) {
        return false;
    }

    cheats_default_path(rom_path, out_path, out_size);
    if (out_path[0] != '\0' && cheat_file_exists_romfs(out_path)) {
        return true;
    }

    if (game_id && game_id[0] != '\0') {
        char id_path[ROMFS_MGR_PATH_MAX];
        snprintf(id_path, sizeof(id_path), CHEATS_DIR "/%s.cht", game_id);
        if (cheat_file_exists_romfs(id_path)) {
            romfs_mgr_safe_copy(out_path, out_size, id_path);
            return true;
        }
        if (strlen(game_id) >= 3) {
            snprintf(id_path, sizeof(id_path), CHEATS_DIR "/%.3s.cht", game_id);
            if (cheat_file_exists_romfs(id_path)) {
                romfs_mgr_safe_copy(out_path, out_size, id_path);
                return true;
            }
        }
    }

    return false;
}

bool cheats_parse_code_line(const char *text, uint32_t *out_addr, uint16_t *out_val)
{
    if (!text) {
        return false;
    }

    const char *p = skip_ws(text);
    uint32_t addr = 0;
    for (int i = 0; i < 8; i++) {
        int d = hex_digit_val(p[i]);
        if (d < 0) {
            return false;
        }
        addr = (addr << 4) | (uint32_t)d;
    }
    p += 8;

    while (*p == ' ' || *p == '\t' || *p == ':' || *p == ',' || *p == '-') {
        p++;
    }

    uint16_t val = 0;
    for (int i = 0; i < 4; i++) {
        int d = hex_digit_val(p[i]);
        if (d < 0) {
            return false;
        }
        val = (uint16_t)((val << 4) | (uint16_t)d);
    }
    p += 4;

    p = skip_ws(p);
    if (*p != '\0' && *p != '#' && *p != ';' && !(p[0] == '/' && p[1] == '/')) {
        return false;
    }

    if (out_addr) {
        *out_addr = addr;
    }
    if (out_val) {
        *out_val = val;
    }
    return true;
}

static bool is_comment_line(const char *s)
{
    return s[0] == '\0' || s[0] == '#' || s[0] == ';' || (s[0] == '/' && s[1] == '/');
}

static int start_new_entry(cheat_list_t *list, const char *raw_name, bool enabled)
{
    if (list->entry_count >= CHEATS_MAX_ENTRIES) {
        return -1;
    }

    /* Drop previous entry if it ended up with zero valid code lines */
    if (list->entry_count > 0 && list->entries[list->entry_count - 1].line_count == 0) {
        list->entry_count--;
    }

    cheat_entry_t *e = &list->entries[list->entry_count++];
    memset(e, 0, sizeof(*e));
    romfs_mgr_safe_copy(e->name, sizeof(e->name), raw_name);
    trim_inplace(e->name);
    if (e->name[0] == '\0') {
        snprintf(e->name, sizeof(e->name), "Cheat %d", list->entry_count);
    }
    e->first_line = (uint16_t)list->line_count;
    e->line_count = 0;
    e->enabled = enabled;
    return list->entry_count - 1;
}

bool cheats_load_for_rom(const char *rom_path, const char *game_id, cheat_list_t *list)
{
    if (!list) {
        return false;
    }

    memset(list, 0, sizeof(*list));
    romfs_mgr_safe_copy(list->rom_path, sizeof(list->rom_path), rom_path ? rom_path : "");
    list->file_exists = cheats_find_file(rom_path, game_id, list->cheat_path, sizeof(list->cheat_path));
    if (!list->file_exists) {
        return false;
    }

    char posix_path[ROMFS_MGR_PATH_MAX + 8];
    romfs_mgr_build_posix_path(list->cheat_path, posix_path, sizeof(posix_path));
    FILE *fp = fopen(posix_path, "rb");
    if (!fp) {
        list->file_exists = false;
        return false;
    }

    char line_buf[256];
    bool first_line = true;
    int cur_entry = -1;

    while (fgets(line_buf, sizeof(line_buf), fp)) {
        char *s = line_buf;
        if (first_line) {
            first_line = false;
            if ((uint8_t)s[0] == 0xEF && (uint8_t)s[1] == 0xBB && (uint8_t)s[2] == 0xBF) {
                s += 3;
            }
        }
        trim_inplace(s);
        if (is_comment_line(s)) {
            continue;
        }

        uint32_t addr = 0;
        uint16_t val = 0;
        if (cheats_parse_code_line(s, &addr, &val)) {
            if (cur_entry < 0) {
                cur_entry = start_new_entry(list, "Cheat 1", false);
                if (cur_entry < 0) {
                    break;
                }
            }
            if (list->line_count < CHEATS_MAX_LINES) {
                list->lines[list->line_count].addr = addr;
                list->lines[list->line_count].val = val;
                list->line_count++;
                list->entries[cur_entry].line_count++;
            }
            continue;
        }

        /* Header line: [Name], [*Name], [+Name], or plain EverDrive-style Name */
        bool enabled = false;
        size_t len = strlen(s);
        if (s[0] == '[' && len >= 2 && s[len - 1] == ']') {
            s[len - 1] = '\0';
            s++;
            trim_inplace(s);
        }
        if (s[0] == '*' || s[0] == '+') {
            enabled = true;
            s++;
            trim_inplace(s);
        }
        cur_entry = start_new_entry(list, s, enabled);
    }

    fclose(fp);

    /* Drop trailing header with no codes */
    if (list->entry_count > 0 && list->entries[list->entry_count - 1].line_count == 0) {
        list->entry_count--;
    }

    return true;
}

bool cheats_add_entry(cheat_list_t *list, const char *name,
                      const cheat_code_line_t *codes, int count, bool enabled)
{
    if (!list || !codes || count <= 0) {
        return false;
    }
    if (list->entry_count >= CHEATS_MAX_ENTRIES || list->line_count + count > CHEATS_MAX_LINES) {
        return false;
    }

    cheat_entry_t *e = &list->entries[list->entry_count];
    memset(e, 0, sizeof(*e));
    romfs_mgr_safe_copy(e->name, sizeof(e->name), (name && name[0] != '\0') ? name : "Custom Cheat");
    trim_inplace(e->name);
    if (e->name[0] == '\0') {
        snprintf(e->name, sizeof(e->name), "Cheat %d", list->entry_count + 1);
    }
    e->first_line = (uint16_t)list->line_count;
    e->line_count = (uint16_t)count;
    e->enabled = enabled;

    for (int i = 0; i < count; i++) {
        list->lines[list->line_count++] = codes[i];
    }
    list->entry_count++;
    return true;
}

bool cheats_delete_entry(cheat_list_t *list, int index)
{
    if (!list || index < 0 || index >= list->entry_count) {
        return false;
    }

    uint16_t del_start = list->entries[index].first_line;
    uint16_t del_count = list->entries[index].line_count;

    if (del_count > 0) {
        int tail_lines = list->line_count - (int)(del_start + del_count);
        if (tail_lines > 0) {
            memmove(&list->lines[del_start], &list->lines[del_start + del_count],
                    (size_t)tail_lines * sizeof(cheat_code_line_t));
        }
        list->line_count -= (int)del_count;
    }

    for (int i = index + 1; i < list->entry_count; i++) {
        list->entries[i - 1] = list->entries[i];
        if (list->entries[i - 1].first_line >= del_start) {
            list->entries[i - 1].first_line = (uint16_t)(list->entries[i - 1].first_line - del_count);
        }
    }
    list->entry_count--;
    return true;
}

bool cheats_save(cheat_list_t *list)
{
    if (!list || list->cheat_path[0] == '\0') {
        return false;
    }

    char posix_path[ROMFS_MGR_PATH_MAX + 8];
    romfs_mgr_build_posix_path(list->cheat_path, posix_path, sizeof(posix_path));

    if (list->entry_count == 0) {
        if (list->file_exists) {
            remove(posix_path);
            list->file_exists = false;
        }
        return true;
    }

    if (romfs_mgr_ensure_parent_dir(list->cheat_path) != 0) {
        syslog(LOG_ERR, "cheats: cannot create parent dir for %s", list->cheat_path);
        return false;
    }

    remove(posix_path);
    FILE *fp = fopen(posix_path, "wb");
    if (!fp) {
        syslog(LOG_ERR, "cheats: cannot open %s for writing", list->cheat_path);
        return false;
    }

    bool ok = true;
    for (int i = 0; i < list->entry_count && ok; i++) {
        const cheat_entry_t *e = &list->entries[i];
        if (fprintf(fp, "%s[%s%s]\n", i > 0 ? "\n" : "", e->enabled ? "*" : "", e->name) < 0) {
            ok = false;
            break;
        }
        for (int j = 0; j < (int)e->line_count; j++) {
            const cheat_code_line_t *c = &list->lines[e->first_line + j];
            if (fprintf(fp, "%08lX %04X\n", (unsigned long)c->addr, (unsigned)c->val) < 0) {
                ok = false;
                break;
            }
        }
    }

    if (fclose(fp) != 0) {
        ok = false;
    }

    if (ok) {
        list->file_exists = true;
    }
    return ok;
}

int cheats_count_enabled(const cheat_list_t *list)
{
    if (!list) {
        return 0;
    }
    int count = 0;
    for (int i = 0; i < list->entry_count; i++) {
        if (list->entries[i].enabled) {
            count++;
        }
    }
    return count;
}

int cheats_build_boot_lists(const cheat_list_t *list,
                            uint32_t *boot_codes, int max_boot_pairs,
                            uint32_t *ingame_codes, int max_ingame_pairs,
                            int *out_boot_count, int *out_ingame_count)
{
    int boot_n = 0;
    int ingame_n = 0;
    int active_entries = 0;

    if (out_boot_count) {
        *out_boot_count = 0;
    }
    if (out_ingame_count) {
        *out_ingame_count = 0;
    }

    if (!list || !boot_codes || !ingame_codes || max_boot_pairs < 1 || max_ingame_pairs < 1) {
        return 0;
    }

    for (int i = 0; i < list->entry_count; i++) {
        const cheat_entry_t *e = &list->entries[i];
        if (!e->enabled || e->line_count == 0) {
            continue;
        }

        int added_for_entry = 0;
        for (int j = 0; j < (int)e->line_count; j++) {
            const cheat_code_line_t *c = &list->lines[e->first_line + j];
            uint8_t type = (uint8_t)(c->addr >> 24);

            if (type == 0xEE || type == 0xFF || type == 0xF0 || type == 0xF1) {
                if (boot_n + 1 < max_boot_pairs) {
                    boot_codes[boot_n * 2] = c->addr;
                    boot_codes[boot_n * 2 + 1] = c->val;
                    boot_n++;
                    added_for_entry++;
                }
            } else if (type == 0x50) {
                /* Repeater requires a following 80/81/A0/A1 line */
                if (j + 1 < (int)e->line_count) {
                    const cheat_code_line_t *next = &list->lines[e->first_line + j + 1];
                    uint8_t next_type = (uint8_t)(next->addr >> 24);
                    if ((next_type == 0x80 || next_type == 0x81 ||
                         next_type == 0xA0 || next_type == 0xA1) &&
                        ingame_n + 2 < max_ingame_pairs) {
                        ingame_codes[ingame_n * 2] = c->addr;
                        ingame_codes[ingame_n * 2 + 1] = c->val;
                        ingame_n++;
                        ingame_codes[ingame_n * 2] = next->addr;
                        ingame_codes[ingame_n * 2 + 1] = next->val;
                        ingame_n++;
                        added_for_entry += 2;
                    }
                    j++;
                }
            } else if (type == 0x80 || type == 0x81 || type == 0xA0 || type == 0xA1 ||
                       type == 0xD0 || type == 0xD1 || type == 0xD2 || type == 0xD3) {
                if (ingame_n + 1 < max_ingame_pairs) {
                    ingame_codes[ingame_n * 2] = c->addr;
                    ingame_codes[ingame_n * 2 + 1] = c->val;
                    ingame_n++;
                    added_for_entry++;
                }
            } else if (type == 0xDE || type == 0x88 || type == 0x89) {
                /* DE master code is handled by IPL3 hook; 88/89 GS button unsupported */
                continue;
            }
        }

        if (added_for_entry > 0) {
            active_entries++;
        }
    }

    boot_codes[boot_n * 2] = 0;
    boot_codes[boot_n * 2 + 1] = 0;
    ingame_codes[ingame_n * 2] = 0;
    ingame_codes[ingame_n * 2 + 1] = 0;

    if (out_boot_count) {
        *out_boot_count = boot_n;
    }
    if (out_ingame_count) {
        *out_ingame_count = ingame_n;
    }
    return active_entries;
}
