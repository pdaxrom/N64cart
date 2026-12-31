/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <dir.h>
#include <errno.h>
#include <libdragon.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "../../../fw/romfs/romfs.h"

#include "syslog.h"
#include "core/config.h"
#include "core/romfs_mgr.h"
#include "core/rtc_util.h"
#include "screens/screen_cpak.h"
#include "ui/ui_core.h"
#include "ui/ui_input.h"
#include "ui/ui_list.h"
#include "ui/ui_msgbox.h"
#include "ui/ui_popup.h"
#include "ui/ui_textbox.h"
#include "ui/ui_theme.h"
#include "ui/ui_window.h"

#define CPAK_BANK_SIZE     32768
#define CPAK_CHUNK_SIZE    1024
#define CPAK_MAX_BANKS     16
#define CPAK_ROW_H         16
#define CPAK_MOUNT_PREFIX  "cpak:/"

enum {
    CPAK_ACT_PORT = 0,
    CPAK_ACT_REFRESH,
    CPAK_ACT_NOTES,
    CPAK_ACT_BACKUP,
    CPAK_ACT_FSCK,
    CPAK_ACT_FORMAT,
    CPAK_ACT_COUNT,
};

typedef struct {
    joypad_port_t port;
    bool connected;
    joypad_accessory_type_t acc_type;
    int banks;
    bool fs_valid;
    int mount_errno;
    cpakfs_stats_t stats;
} cpak_state_t;

typedef struct {
    char *buf;
    size_t cap;
    size_t len;
    int total_issues;
    int warn_err_issues;
} fsck_ctx_t;

static const char *accessory_name(bool connected, joypad_accessory_type_t type)
{
    if (!connected) {
        return "No Controller";
    }
    switch (type) {
    case JOYPAD_ACCESSORY_TYPE_CONTROLLER_PAK: return "Controller Pak";
    case JOYPAD_ACCESSORY_TYPE_RUMBLE_PAK:     return "Rumble Pak";
    case JOYPAD_ACCESSORY_TYPE_TRANSFER_PAK:   return "Transfer Pak";
    case JOYPAD_ACCESSORY_TYPE_BIO_SENSOR:     return "Bio Sensor";
    case JOYPAD_ACCESSORY_TYPE_SNAP_STATION:   return "Snap Station";
    case JOYPAD_ACCESSORY_TYPE_UNKNOWN:        return "Unknown Pak";
    default:                                   return "None";
    }
}

static bool cpak_read_bank(joypad_port_t port, uint8_t bank, uint8_t *buf)
{
    for (uint32_t off = 0; off < CPAK_BANK_SIZE; off += CPAK_CHUNK_SIZE) {
        int res = cpak_read(port, bank, (uint16_t)off, buf + off, CPAK_CHUNK_SIZE);
        if (res != (int)CPAK_CHUNK_SIZE) {
            syslog(LOG_ERR, "cpak_read failed port=%d bank=%u off=0x%04lX res=%d errno=%d",
                   (int)port, (unsigned)bank, (unsigned long)off, res, errno);
            return false;
        }
    }
    return true;
}

static bool cpak_write_bank(joypad_port_t port, uint8_t bank, const uint8_t *buf)
{
    for (uint32_t off = 0; off < CPAK_BANK_SIZE; off += CPAK_CHUNK_SIZE) {
        int res = cpak_write(port, bank, (uint16_t)off, buf + off, CPAK_CHUNK_SIZE);
        if (res != (int)CPAK_CHUNK_SIZE) {
            syslog(LOG_ERR, "cpak_write failed port=%d bank=%u off=0x%04lX res=%d errno=%d",
                   (int)port, (unsigned)bank, (unsigned long)off, res, errno);
            return false;
        }
    }
    return true;
}

static void cpak_probe_state(cpak_state_t *st, joypad_port_t port)
{
    memset(st, 0, sizeof(*st));
    st->port = port;
    st->connected = joypad_is_connected(port);
    st->acc_type = st->connected ? joypad_get_accessory_type(port) : JOYPAD_ACCESSORY_TYPE_NONE;

    if (!st->connected || st->acc_type != JOYPAD_ACCESSORY_TYPE_CONTROLLER_PAK) {
        return;
    }

    int banks = cpak_probe_banks(port);
    if (banks < 1) {
        banks = 1;
    } else if (banks > CPAK_MAX_BANKS) {
        banks = CPAK_MAX_BANKS;
    }
    st->banks = banks;

    errno = 0;
    if (cpakfs_mount(port, CPAK_MOUNT_PREFIX) == 0) {
        if (cpakfs_get_stats(port, &st->stats) == 0) {
            st->fs_valid = true;
            if (st->stats.num_banks > st->banks && st->stats.num_banks <= CPAK_MAX_BANKS) {
                st->banks = st->stats.num_banks;
            }
        } else {
            st->mount_errno = errno;
        }
        cpakfs_unmount(port);
    } else {
        st->mount_errno = errno;
    }
}

static void cpak_view_notes(const cpak_state_t *st)
{
    if (!st->connected || st->acc_type != JOYPAD_ACCESSORY_TYPE_CONTROLLER_PAK) {
        ui_msgbox_error("Controller Pak", "No Controller Pak on this port", NULL);
        return;
    }

    errno = 0;
    if (cpakfs_mount(st->port, CPAK_MOUNT_PREFIX) != 0) {
        ui_msgbox_error("Controller Pak", "Unformatted or corrupted pak",
                        "Try Check/Repair or Format");
        return;
    }

    cpakfs_stats_t stats;
    memset(&stats, 0, sizeof(stats));
    cpakfs_get_stats(st->port, &stats);

    const size_t cap = 4096;
    char *text = malloc(cap);
    if (!text) {
        cpakfs_unmount(st->port);
        ui_msgbox_error("Controller Pak", "Out of memory", NULL);
        return;
    }

    size_t pos = 0;
    pos += (size_t)snprintf(text + pos, cap - pos,
                            "# Port P%d (%d KB)\n"
                            "{d}Notes: %d/%d   Pages: %d/%d{w}\n"
                            "---\n",
                            (int)st->port + 1,
                            st->banks * 32,
                            stats.notes.used, stats.notes.total,
                            stats.pages.used, stats.pages.total);

    dir_t entry;
    int note_count = 0;
    int res = dir_findfirst(CPAK_MOUNT_PREFIX, &entry);
    while (res == 0) {
        if (entry.d_name[0] != '\0' && strcmp(entry.d_name, ".") != 0 &&
                strcmp(entry.d_name, "..") != 0) {
            int pages = (entry.d_size > 0) ? ((entry.d_size + 255) / 256) : 0;
            if (pos + 128 < cap) {
                pos += (size_t)snprintf(text + pos, cap - pos,
                                        "{c}%s{w}\n  {d}%d pages (%ld B){w}\n",
                                        entry.d_name, pages, (long)entry.d_size);
            }
            note_count++;
        }
        res = dir_findnext(CPAK_MOUNT_PREFIX, &entry);
    }

    cpakfs_unmount(st->port);

    if (note_count == 0 && pos + 64 < cap) {
        snprintf(text + pos, cap - pos, "{d}(No save notes found){w}\n");
    }

    ui_textbox_show("Controller Pak Notes", text);
    free(text);
}

static bool is_valid_mpk_filename(const char *name)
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

static void cpak_backup_to_flash(cpak_state_t *st)
{
    if (config_get()->protect_files) {
        ui_msgbox_error("Protected", "Protect Files is enabled", "Disable in Settings first");
        return;
    }

    if (!st->connected || st->acc_type != JOYPAD_ACCESSORY_TYPE_CONTROLLER_PAK) {
        ui_msgbox_error("Controller Pak", "No Controller Pak on this port", NULL);
        return;
    }

    int banks = st->banks > 0 ? st->banks : 1;
    uint32_t total_bytes = (uint32_t)banks * CPAK_BANK_SIZE;

    char filename[ROMFS_MAX_NAME_LEN];
    rtc_tm_t tm;
    rtc_get_tm(&tm);
    if (tm.year >= 2020 && tm.year <= 2099) {
        snprintf(filename, sizeof(filename), "cpak_%04d%02d%02d_%02d%02d.mpk",
                 tm.year, tm.month, tm.day, tm.hour, tm.min);
    } else {
        snprintf(filename, sizeof(filename), "cpak_p%d.mpk", (int)st->port + 1);
    }

    if (!ui_input_text_typed("Backup Filename (.mpk)", filename, sizeof(filename) - 4,
                             UI_INPUT_FILENAME)) {
        return;
    }

    if (!is_valid_mpk_filename(filename)) {
        ui_msgbox_error("Invalid Name", "Filename cannot contain / or \\", NULL);
        return;
    }

    if (!romfs_mgr_has_ext(filename, "MPK")) {
        romfs_mgr_safe_append(filename, sizeof(filename), ".mpk");
    }

    char api_path[ROMFS_MGR_PATH_MAX];
    snprintf(api_path, sizeof(api_path), "/saves/%s", filename);

    bool is_dir = false;
    if (romfs_mgr_exists(api_path, &is_dir)) {
        if (is_dir) {
            ui_msgbox_error("Backup Failed", "A folder has that name!", filename);
            return;
        }
        if (!ui_msgbox_confirm("Overwrite File?", "Replace existing backup?", filename)) {
            return;
        }
    }

    if (romfs_mgr_free_bytes() < total_bytes + 4096) {
        ui_msgbox_error("Backup Failed", "Not enough free flash space!", NULL);
        return;
    }

    uint8_t *buf = malloc(CPAK_BANK_SIZE);
    if (!buf) {
        ui_msgbox_error("Backup Failed", "Out of memory!", NULL);
        return;
    }

    if (romfs_mgr_ensure_parent_dir(api_path) != 0) {
        free(buf);
        ui_msgbox_error("Backup Failed", "Cannot create /saves folder!", NULL);
        return;
    }

    char posix_path[ROMFS_MGR_PATH_MAX + 8];
    romfs_mgr_build_posix_path(api_path, posix_path, sizeof(posix_path));
    remove(posix_path);

    FILE *fp = fopen(posix_path, "wb");
    if (!fp) {
        free(buf);
        syslog(LOG_ERR, "cpak backup: fopen(%s) failed errno=%d", posix_path, errno);
        ui_msgbox_error("Backup Failed", "Cannot create backup file!", filename);
        return;
    }

    bool ok = true;
    for (int b = 0; b < banks; b++) {
        char status_msg[ROMFS_MAX_NAME_LEN + 32];
        if (banks > 1) {
            snprintf(status_msg, sizeof(status_msg), "Reading bank %d/%d...", b + 1, banks);
        } else {
            snprintf(status_msg, sizeof(status_msg), "Reading Controller Pak...");
        }
        ui_msgbox_status_show("Backup Controller Pak", status_msg);

        if (!cpak_read_bank(st->port, (uint8_t)b, buf)) {
            ok = false;
            break;
        }

        if (banks > 1) {
            snprintf(status_msg, sizeof(status_msg), "Writing bank %d/%d...", b + 1, banks);
        } else {
            snprintf(status_msg, sizeof(status_msg), "Writing backup to flash...");
        }
        ui_msgbox_status_show("Backup Controller Pak", status_msg);

        size_t off = 0;
        while (off < CPAK_BANK_SIZE) {
            size_t chunk = CPAK_BANK_SIZE - off;
            if (chunk > 4096) {
                chunk = 4096;
            }
            if (fwrite(buf + off, 1, chunk, fp) != chunk) {
                ok = false;
                break;
            }
            off += chunk;
        }
        if (!ok) {
            break;
        }
    }

    if (fflush(fp) != 0) {
        ok = false;
    }
    if (fclose(fp) != 0) {
        ok = false;
    }
    free(buf);

    if (!ok) {
        remove(posix_path);
        romfs_mgr_refresh();
        ui_msgbox_error("Backup Failed", "Read/write error during backup", NULL);
        return;
    }

    romfs_mgr_refresh();
    char size_info[48];
    snprintf(size_info, sizeof(size_info), "Saved %lu KB (%d bank%s)",
             (unsigned long)(total_bytes / 1024), banks, banks == 1 ? "" : "s");
    ui_msgbox_info("Backup Complete", api_path, size_info);
}

static void fsck_report_cb(void *ctx, cpakfs_issue_t issue, cpakfs_issue_level_t level,
                           const char *fmt, ...)
{
    (void)issue;
    fsck_ctx_t *fc = (fsck_ctx_t *)ctx;
    if (!fc) {
        return;
    }

    fc->total_issues++;
    if (level >= CPAKFS_LEVEL_WARNING) {
        fc->warn_err_issues++;
    }

    if (!fc->buf || fc->len + 96 >= fc->cap) {
        return;
    }

    const char *tag = "{d}[INFO]{w} ";
    if (level == CPAKFS_LEVEL_WARNING) {
        tag = "{y}[WARN]{w} ";
    } else if (level == CPAKFS_LEVEL_ERROR) {
        tag = "{r}[ERR]{w} ";
    }

    fc->len += (size_t)snprintf(fc->buf + fc->len, fc->cap - fc->len, "%s", tag);

    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(fc->buf + fc->len, fc->cap - fc->len, fmt, args);
    va_end(args);
    if (n > 0) {
        size_t adv = (size_t)n;
        if (fc->len + adv >= fc->cap) {
            fc->len = fc->cap - 1;
        } else {
            fc->len += adv;
        }
    }
    if (fc->len + 2 < fc->cap) {
        fc->buf[fc->len++] = '\n';
        fc->buf[fc->len] = '\0';
    }
}

static void cpak_run_fsck(cpak_state_t *st)
{
    if (!st->connected || st->acc_type != JOYPAD_ACCESSORY_TYPE_CONTROLLER_PAK) {
        ui_msgbox_error("Controller Pak", "No Controller Pak on this port", NULL);
        return;
    }

    bool fix = !config_get()->protect_files;
    if (fix) {
        char port_line[48];
        snprintf(port_line, sizeof(port_line), "Port P%d Controller Pak", (int)st->port + 1);
        if (!ui_msgbox_confirm("Check & Repair", "Scan and repair filesystem?", port_line)) {
            return;
        }
    }

    ui_msgbox_status_show("Controller Pak", fix ? "Checking & repairing..." : "Checking (read-only)...");

    const size_t cap = 4096;
    char *report = malloc(cap);
    fsck_ctx_t fc = {
        .buf = report,
        .cap = report ? cap : 0,
        .len = 0,
        .total_issues = 0,
        .warn_err_issues = 0,
    };
    if (report) {
        fc.len = (size_t)snprintf(report, cap, "# Port P%d Filesystem Check (%s)\n---\n",
                                  (int)st->port + 1, fix ? "Repair" : "Read-Only");
    }

    int res = cpakfs_fsck(st->port, fix, fsck_report_cb, &fc);
    if (res < 0) {
        free(report);
        ui_msgbox_error("Check Failed", "I/O error reading Controller Pak", NULL);
        return;
    }

    cpak_probe_state(st, st->port);

    if (fc.total_issues == 0) {
        free(report);
        ui_msgbox_info("Controller Pak Check", "Filesystem OK (no issues)", NULL);
        return;
    }

    if (report) {
        if (fc.len + 96 < fc.cap) {
            snprintf(report + fc.len, fc.cap - fc.len,
                     "---\n{g}Total reported: %d (%d warning/error){w}\n",
                     fc.total_issues, fc.warn_err_issues);
        }
        ui_textbox_show("Controller Pak Check", report);
        free(report);
    } else {
        char summary[48];
        snprintf(summary, sizeof(summary), "Found %d issue(s)", fc.total_issues);
        ui_msgbox_info("Controller Pak Check", summary, NULL);
    }
}

static void cpak_format_pak(cpak_state_t *st)
{
    if (config_get()->protect_files) {
        ui_msgbox_error("Protected", "Protect Files is enabled", "Disable in Settings first");
        return;
    }

    if (!st->connected || st->acc_type != JOYPAD_ACCESSORY_TYPE_CONTROLLER_PAK) {
        ui_msgbox_error("Controller Pak", "No Controller Pak on this port", NULL);
        return;
    }

    char port_line[40];
    snprintf(port_line, sizeof(port_line), "Port P%d - Cannot be undone!", (int)st->port + 1);
    if (!ui_msgbox_confirm("Format Controller Pak", "Erase ALL notes on pak?", port_line)) {
        return;
    }

    ui_msgbox_status_show("Controller Pak", "Formatting Controller Pak...");
    int res = cpakfs_format(st->port, false);
    cpak_probe_state(st, st->port);

    if (res != 0) {
        ui_msgbox_error("Format Failed", "I/O error formatting pak", NULL);
    } else {
        ui_msgbox_info("Format Complete", "Controller Pak formatted!", NULL);
    }
}

void screen_cpak_restore_file(const char *mpk_path)
{
    if (!mpk_path || mpk_path[0] == '\0') {
        return;
    }

    if (config_get()->protect_files) {
        ui_msgbox_error("Protected", "Protect Files is enabled", "Disable in Settings first");
        return;
    }

    romfs_file file;
    char api_path[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_api_path(mpk_path, api_path, sizeof(api_path));
    if (romfs_open_path(api_path, &file, NULL) != ROMFS_NOERR) {
        ui_msgbox_error("Restore Failed", "Cannot open .mpk file!", romfs_mgr_basename(api_path));
        return;
    }

    uint32_t file_size = file.entry.size;
    if (file_size < CPAK_BANK_SIZE || (file_size % CPAK_BANK_SIZE) != 0 ||
            file_size > (uint32_t)CPAK_MAX_BANKS * CPAK_BANK_SIZE) {
        romfs_close_file(&file);
        ui_msgbox_error("Invalid .mpk File", "Size must be N x 32 KB!", romfs_mgr_basename(api_path));
        return;
    }

    int file_banks = (int)(file_size / CPAK_BANK_SIZE);

    joypad_port_t found_ports[JOYPAD_PORT_COUNT];
    const char *port_labels[JOYPAD_PORT_COUNT];
    static const char *const port_names[JOYPAD_PORT_COUNT] = {
        "Port 1 (Controller Pak)",
        "Port 2 (Controller Pak)",
        "Port 3 (Controller Pak)",
        "Port 4 (Controller Pak)",
    };
    int found_count = 0;

    joypad_poll();
    JOYPAD_PORT_FOREACH(p) {
        if (joypad_is_connected(p) &&
                joypad_get_accessory_type(p) == JOYPAD_ACCESSORY_TYPE_CONTROLLER_PAK) {
            found_ports[found_count] = p;
            port_labels[found_count] = port_names[p];
            found_count++;
        }
    }

    if (found_count == 0) {
        romfs_close_file(&file);
        ui_msgbox_error("No Controller Pak", "No Controller Pak detected!",
                        "Insert pak into controller");
        return;
    }

    joypad_port_t target_port = found_ports[0];
    if (found_count > 1) {
        int pick = ui_popup_run("Select Target Port", port_labels, found_count);
        if (pick < 0 || pick >= found_count) {
            romfs_close_file(&file);
            return;
        }
        target_port = found_ports[pick];
    }

    int pak_banks = cpak_probe_banks(target_port);
    if (pak_banks < 1) {
        pak_banks = 1;
    }
    if (pak_banks < file_banks) {
        romfs_close_file(&file);
        char detail[48];
        snprintf(detail, sizeof(detail), "Pak: %d KB, File: %d KB", pak_banks * 32, file_banks * 32);
        ui_msgbox_error("Controller Pak Too Small", detail, romfs_mgr_basename(api_path));
        return;
    }

    char q_line[48];
    snprintf(q_line, sizeof(q_line), "Overwrite Controller Pak (P%d)?", (int)target_port + 1);
    if (!ui_msgbox_confirm("Restore .mpk", q_line, romfs_mgr_basename(api_path))) {
        romfs_close_file(&file);
        return;
    }

    uint8_t *write_buf = malloc(CPAK_BANK_SIZE);
    uint8_t *verify_buf = malloc(CPAK_BANK_SIZE);
    if (!write_buf || !verify_buf) {
        free(write_buf);
        free(verify_buf);
        romfs_close_file(&file);
        ui_msgbox_error("Restore Failed", "Out of memory!", NULL);
        return;
    }

    const char *err_msg = NULL;
    for (int b = 0; b < file_banks; b++) {
        char status_msg[48];
        if (file_banks > 1) {
            snprintf(status_msg, sizeof(status_msg), "Writing bank %d/%d...", b + 1, file_banks);
        } else {
            snprintf(status_msg, sizeof(status_msg), "Writing Controller Pak...");
        }
        ui_msgbox_status_show("Restore .mpk", status_msg);

        if (romfs_read_file(write_buf, CPAK_BANK_SIZE, &file) != CPAK_BANK_SIZE) {
            err_msg = "Failed to read .mpk file!";
            break;
        }

        if (!cpak_write_bank(target_port, (uint8_t)b, write_buf)) {
            err_msg = "Write error on Controller Pak!";
            break;
        }

        if (file_banks > 1) {
            snprintf(status_msg, sizeof(status_msg), "Verifying bank %d/%d...", b + 1, file_banks);
        } else {
            snprintf(status_msg, sizeof(status_msg), "Verifying Controller Pak...");
        }
        ui_msgbox_status_show("Restore .mpk", status_msg);

        if (!cpak_read_bank(target_port, (uint8_t)b, verify_buf)) {
            err_msg = "Verify read error on Pak!";
            break;
        }

        if (memcmp(write_buf, verify_buf, CPAK_BANK_SIZE) != 0) {
            err_msg = "Verification mismatch!";
            break;
        }
    }

    free(write_buf);
    free(verify_buf);
    romfs_close_file(&file);

    if (err_msg) {
        ui_msgbox_error("Restore Failed", err_msg, romfs_mgr_basename(api_path));
    } else {
        char ok_line[48];
        snprintf(ok_line, sizeof(ok_line), "Port P%d: %d KB verified OK!",
                 (int)target_port + 1, file_banks * 32);
        ui_msgbox_info("Restore Complete", ok_line, romfs_mgr_basename(api_path));
    }
}

static void cpak_row_cb(int index, char *left_buf, size_t left_size,
                        char *right_buf, size_t right_size,
                        uint32_t *fg_color, void *user_data)
{
    const cpak_state_t *st = (const cpak_state_t *)user_data;
    bool has_pak = st->connected && (st->acc_type == JOYPAD_ACCESSORY_TYPE_CONTROLLER_PAK);
    bool locked = config_get()->protect_files;
    *fg_color = UI_COL_TEXT;

    switch (index) {
    case CPAK_ACT_PORT:
        romfs_mgr_safe_copy(left_buf, left_size, "Controller Port");
        snprintf(right_buf, right_size, "< P%d >", (int)st->port + 1);
        break;
    case CPAK_ACT_REFRESH:
        romfs_mgr_safe_copy(left_buf, left_size, "Refresh / Detect");
        romfs_mgr_safe_copy(right_buf, right_size, "Scan");
        break;
    case CPAK_ACT_NOTES:
        romfs_mgr_safe_copy(left_buf, left_size, "View Save Notes");
        romfs_mgr_safe_copy(right_buf, right_size, "View >");
        if (!has_pak || !st->fs_valid) {
            *fg_color = UI_COL_TEXT_DIM;
        }
        break;
    case CPAK_ACT_BACKUP:
        romfs_mgr_safe_copy(left_buf, left_size, "Backup to Flash (.mpk)");
        romfs_mgr_safe_copy(right_buf, right_size, locked ? "Locked" : "Save >");
        if (!has_pak || locked) {
            *fg_color = UI_COL_TEXT_DIM;
        }
        break;
    case CPAK_ACT_FSCK:
        romfs_mgr_safe_copy(left_buf, left_size, locked ? "Check Filesystem" : "Check / Repair (fsck)");
        romfs_mgr_safe_copy(right_buf, right_size, "Run >");
        if (!has_pak) {
            *fg_color = UI_COL_TEXT_DIM;
        }
        break;
    case CPAK_ACT_FORMAT:
        romfs_mgr_safe_copy(left_buf, left_size, "Format Controller Pak");
        romfs_mgr_safe_copy(right_buf, right_size, locked ? "Locked" : "Erase >");
        if (!has_pak || locked) {
            *fg_color = UI_COL_TEXT_DIM;
        } else {
            *fg_color = UI_COL_TEXT_ERR;
        }
        break;
    }
}

static void draw_cpak_header(display_context_t disp, const ui_window_t *win, const cpak_state_t *st)
{
    int cx = ui_window_content_x(win);
    int cy = ui_window_content_y(win);
    int cw = ui_window_content_w(win);

    bool has_pak = st->connected && (st->acc_type == JOYPAD_ACCESSORY_TYPE_CONTROLLER_PAK);

    char line1[48];
    snprintf(line1, sizeof(line1), "Port P%d: %s",
             (int)st->port + 1, accessory_name(st->connected, st->acc_type));
    ui_draw_text_clipped(disp, cx, cy, cw, UI_FONT_H + 2, 0, line1,
                         has_pak ? UI_COL_TEXT_OK : UI_COL_TEXT_ACCENT);

    char line2[64];
    uint32_t col2 = UI_COL_TEXT_DIM;
    if (!has_pak) {
        snprintf(line2, sizeof(line2), "Insert Controller Pak or switch port");
    } else if (st->fs_valid) {
        snprintf(line2, sizeof(line2), "%d KB (%d bk)  %d/%d notes  %d/%d pg",
                 st->banks * 32, st->banks,
                 st->stats.notes.used, st->stats.notes.total,
                 st->stats.pages.used, st->stats.pages.total);
        col2 = UI_COL_TEXT;
    } else {
        snprintf(line2, sizeof(line2), "%d KB (%d bk)  FS unformatted/corrupt",
                 st->banks * 32, st->banks);
        col2 = UI_COL_TEXT_ERR;
    }
    ui_draw_text_clipped(disp, cx, cy + 12, cw, UI_FONT_H + 2, 0, line2, col2);

    ui_draw_box(disp, win->x + 1, cy + 24, win->w - 2, 1, UI_COL_DIVIDER);
}

void screen_cpak_open(void)
{
    joypad_port_t initial_port = JOYPAD_PORT_1;
    joypad_poll();
    JOYPAD_PORT_FOREACH(p) {
        if (joypad_is_connected(p) &&
                joypad_get_accessory_type(p) == JOYPAD_ACCESSORY_TYPE_CONTROLLER_PAK) {
            initial_port = p;
            break;
        }
    }

    cpak_state_t st;
    cpak_probe_state(&st, initial_port);

    enum { CPAK_F_RUN = 1, CPAK_F_BACK = 2 };
    const ui_footer_btn_t footer_btns[] = {
        { "L/R:Port", 0, NULL, NULL },
        { "A:Run", CPAK_F_RUN, NULL, NULL },
        { "B:Back", CPAK_F_BACK, NULL, NULL },
    };

    ui_window_t win = {
        .x = 16,
        .y = 14,
        .w = 288,
        .h = 212,
        .title = "Controller Pak",
        .title_right = NULL,
        .footer = NULL,
        .footer_btns = footer_btns,
        .footer_btn_count = 3,
    };

    int cx = ui_window_content_x(&win);
    int cy = ui_window_content_y(&win) + 28;
    int cw = ui_window_content_w(&win);
    int hint_y = win.y + win.h - 29;

    ui_list_t list;
    ui_list_init(&list, CPAK_ACT_COUNT, 7);

    ui_dirty_all();

    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);
        if (reloaded) {
            ui_dirty_all();
        }

        /* Auto-detect hotplug of Controller Pak on selected port */
        bool now_conn = joypad_is_connected(st.port);
        joypad_accessory_type_t now_acc = now_conn ? joypad_get_accessory_type(st.port)
                                                   : JOYPAD_ACCESSORY_TYPE_NONE;
        if (now_conn != st.connected || now_acc != st.acc_type) {
            cpak_probe_state(&st, st.port);
            ui_dirty_all();
        }

        int fbtn = ui_window_handle_footer_click(&win, &in);
        if (fbtn == CPAK_F_RUN) {
            in.pressed.a = 1;
        } else if (fbtn == CPAK_F_BACK) {
            in.pressed.b = 1;
        }

        if (in.pressed.b || in.pressed.z || in.mouse.right_pressed) {
            break;
        }

        ui_list_handle_input_dirty(&list, &in, cx, cy, cw, CPAK_ROW_H);

        int mouse_arrow = 0;
        bool mouse_activate = false;
        if (in.mouse.left_pressed) {
            int hit = ui_list_hit_test(&list, cx, cy, cw, CPAK_ROW_H, in.mouse.x, in.mouse.y);
            if (hit >= 0) {
                bool was_sel = (hit == list.selected);
                ui_list_select_dirty(&list, hit, cx, cy, cw, CPAK_ROW_H);
                mouse_arrow = ui_list_hit_test_arrows(&list, hit, cx, cw, in.mouse.x,
                                                      cpak_row_cb, &st);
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

        if (list.selected == CPAK_ACT_PORT && dir != 0) {
            joypad_port_t next_port = (joypad_port_t)(((int)st.port + dir + JOYPAD_PORT_COUNT) %
                                                      JOYPAD_PORT_COUNT);
            cpak_probe_state(&st, next_port);
            ui_dirty_all();
            continue;
        }

        if (in.pressed.a || mouse_activate) {
            switch (list.selected) {
            case CPAK_ACT_PORT: {
                joypad_port_t next_port = (joypad_port_t)(((int)st.port + 1) % JOYPAD_PORT_COUNT);
                cpak_probe_state(&st, next_port);
                break;
            }
            case CPAK_ACT_REFRESH:
                ui_msgbox_status_show("Controller Pak", "Scanning Controller Pak...");
                joypad_poll();
                cpak_probe_state(&st, st.port);
                break;
            case CPAK_ACT_NOTES:
                cpak_view_notes(&st);
                break;
            case CPAK_ACT_BACKUP:
                cpak_backup_to_flash(&st);
                break;
            case CPAK_ACT_FSCK:
                cpak_run_fsck(&st);
                break;
            case CPAK_ACT_FORMAT:
                cpak_format_pak(&st);
                break;
            }
            ui_dirty_all();
        }

        if (ui_dirty_is_view_pending()) {
            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                if (frame.full_redraw) {
                    ui_window_draw_root(frame.disp, &win);
                    draw_cpak_header(frame.disp, &win, &st);
                    ui_draw_box(frame.disp, win.x + 6, hint_y - 4, win.w - 12, 1, UI_COL_DIVIDER);
                    ui_draw_text_centered(frame.disp, cx, cw, hint_y,
                                          "Open any .mpk in browser to restore", UI_COL_TEXT_DIM);
                }

                ui_list_draw_partial(&frame, &win, &list, cx, cy, cw, CPAK_ROW_H,
                                     cpak_row_cb, &st);
                ui_render_end(&frame);
            }
        }
    }

    ui_dirty_all();
}
