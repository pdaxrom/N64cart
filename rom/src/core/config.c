/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <ctype.h>
#include <libdragon.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../../fw/romfs/romfs.h"
#include "n64cart.h"
#include "syslog.h"
#include "core/config.h"
#include "core/romfs_mgr.h"

typedef struct {
    uint8_t code;
    const char *key;
    const char *label;
} save_type_desc_t;

static const save_type_desc_t save_types[] = {
    { 1, "sram256k", "SRAM 256K" },
    { 6, "sram768k", "SRAM 768K" },
    { 2, "sram1m",   "SRAM 1M"   },
    { 5, "fram1m",   "FRAM 1M"   },
    { 3, "eep4k",    "EEP 4K"    },
    { 4, "eep16k",   "EEP 16K"   },
    { 0, "none",     "NONE"      },
};

static manager_config_t cfg;
static bool cfg_dirty = false;
static rom_opt_t rom_opts[CONFIG_ROM_OPTS_MAX];
static int rom_opt_count = 0;
static uint8_t cfg_io_buffer[ROMFS_FLASH_SECTOR];
static char cfg_save_buffer[ROMFS_FLASH_SECTOR * 2];

int config_save_type_count(void)
{
    return (int)(sizeof(save_types) / sizeof(save_types[0]));
}

uint8_t config_save_type_code(int idx)
{
    if (idx < 0 || idx >= config_save_type_count()) {
        return save_types[0].code;
    }
    return save_types[idx].code;
}

const char *config_save_type_label(int idx)
{
    if (idx < 0 || idx >= config_save_type_count()) {
        return save_types[0].label;
    }
    return save_types[idx].label;
}

const char *config_save_type_key(int idx)
{
    if (idx < 0 || idx >= config_save_type_count()) {
        return save_types[0].key;
    }
    return save_types[idx].key;
}

int config_save_type_from_key(const char *key)
{
    if (!key) {
        return -1;
    }
    for (int i = 0; i < config_save_type_count(); i++) {
        if (strcasecmp(key, save_types[i].key) == 0 || strcasecmp(key, save_types[i].label) == 0) {
            return i;
        }
    }
    return -1;
}

const char *config_save_code_label(int save_code)
{
    if (save_code == CONFIG_ROM_SAVE_AUTO) {
        return "Auto";
    }
    for (int i = 0; i < config_save_type_count(); i++) {
        if ((int)save_types[i].code == save_code) {
            return save_types[i].label;
        }
    }
    return "Auto";
}

const char *config_save_code_key(int save_code)
{
    if (save_code == CONFIG_ROM_SAVE_AUTO) {
        return "auto";
    }
    for (int i = 0; i < config_save_type_count(); i++) {
        if ((int)save_types[i].code == save_code) {
            return save_types[i].key;
        }
    }
    return "auto";
}

int config_tv_mode_count(void)
{
    return 4;
}

const char *config_tv_mode_label(config_tv_mode_t mode)
{
    switch (mode) {
    case CONFIG_TV_NTSC: return "NTSC";
    case CONFIG_TV_PAL:  return "PAL";
    case CONFIG_TV_MPAL: return "M-PAL";
    default:             return "Auto";
    }
}

const char *config_tv_mode_key(config_tv_mode_t mode)
{
    switch (mode) {
    case CONFIG_TV_NTSC: return "ntsc";
    case CONFIG_TV_PAL:  return "pal";
    case CONFIG_TV_MPAL: return "mpal";
    default:             return "auto";
    }
}

config_tv_mode_t config_tv_mode_from_key(const char *key)
{
    if (!key) {
        return CONFIG_TV_AUTO;
    }
    if (strcasecmp(key, "ntsc") == 0) {
        return CONFIG_TV_NTSC;
    }
    if (strcasecmp(key, "pal") == 0) {
        return CONFIG_TV_PAL;
    }
    if (strcasecmp(key, "mpal") == 0 || strcasecmp(key, "m-pal") == 0 ||
            strcasecmp(key, "pal-m") == 0) {
        return CONFIG_TV_MPAL;
    }
    return CONFIG_TV_AUTO;
}

const char *config_bootenv_mode_label(config_bootenv_mode_t mode)
{
    switch (mode) {
    case CONFIG_BOOTENV_OVERRIDE: return "Override (.env)";
    case CONFIG_BOOTENV_CLEAR:    return "Clear (0..511)";
    default:                      return "Off (.sra)";
    }
}

const char *config_bootenv_mode_key(config_bootenv_mode_t mode)
{
    switch (mode) {
    case CONFIG_BOOTENV_OVERRIDE: return "env";
    case CONFIG_BOOTENV_CLEAR:    return "clear";
    default:                      return "off";
    }
}

config_bootenv_mode_t config_bootenv_mode_from_key(const char *key)
{
    if (!key) {
        return CONFIG_BOOTENV_OFF;
    }
    if (strcasecmp(key, "env") == 0 || strcasecmp(key, "override") == 0) {
        return CONFIG_BOOTENV_OVERRIDE;
    }
    if (strcasecmp(key, "clear") == 0) {
        return CONFIG_BOOTENV_CLEAR;
    }
    return CONFIG_BOOTENV_OFF;
}

static const char *res_to_key(config_res_t res)
{
    switch (res) {
    case CONFIG_RES_640x480: return "640x480";
    case CONFIG_RES_320x240: return "320x240";
    default:                 return "auto";
    }
}

static config_res_t res_from_key(const char *val)
{
    if (!val) {
        return CONFIG_RES_AUTO;
    }
    if (strcasecmp(val, "640x480") == 0) {
        return CONFIG_RES_640x480;
    }
    if (strcasecmp(val, "320x240") == 0) {
        return CONFIG_RES_320x240;
    }
    return CONFIG_RES_AUTO;
}

const char *config_res_label(config_res_t res, bool has_expansion)
{
    switch (res) {
    case CONFIG_RES_640x480:
        return has_expansion ? "640x480" : "320x240";
    case CONFIG_RES_320x240:
        return "320x240";
    default:
        return has_expansion ? "Auto (640)" : "Auto (320)";
    }
}

bool config_effective_hires(void)
{
    if (!is_memory_expanded()) {
        return false;
    }
    return cfg.resolution != CONFIG_RES_320x240;
}

static const uint16_t screensaver_presets[] = { 0, 1, 3, 5, 10, 15, 30 };

static const char *ss_mode_to_key(config_ss_mode_t mode)
{
    return (mode == CONFIG_SS_BLACK) ? "black" : "signal_off";
}

static config_ss_mode_t ss_mode_from_key(const char *val)
{
    if (!val) {
        return CONFIG_SS_SIGNAL_OFF;
    }
    if (strcasecmp(val, "black") == 0 ||
        strcasecmp(val, "blank") == 0 ||
        strcasecmp(val, "black_screen") == 0) {
        return CONFIG_SS_BLACK;
    }
    return CONFIG_SS_SIGNAL_OFF;
}

static uint16_t clamp_screensaver_min(long val)
{
    if (val <= 0) {
        return 0;
    }
    if (val > 30) {
        return 30;
    }
    return (uint16_t)val;
}

int config_screensaver_preset_count(void)
{
    return (int)(sizeof(screensaver_presets) / sizeof(screensaver_presets[0]));
}

uint16_t config_screensaver_preset_min(int idx)
{
    int cnt = config_screensaver_preset_count();
    if (idx < 0 || idx >= cnt) {
        return 0;
    }
    return screensaver_presets[idx];
}

int config_screensaver_preset_index(uint16_t minutes)
{
    int cnt = config_screensaver_preset_count();
    for (int i = 0; i < cnt; i++) {
        if (screensaver_presets[i] == minutes) {
            return i;
        }
    }
    int best = 0;
    int best_diff = (int)minutes;
    for (int i = 1; i < cnt; i++) {
        int diff = (int)minutes - (int)screensaver_presets[i];
        if (diff < 0) {
            diff = -diff;
        }
        if (diff < best_diff) {
            best_diff = diff;
            best = i;
        }
    }
    return best;
}

const char *config_screensaver_label(uint16_t minutes, char *buf, size_t size)
{
    if (!buf || size == 0) {
        return "";
    }
    if (minutes == 0) {
        snprintf(buf, size, "Off");
    } else {
        snprintf(buf, size, "%u min", (unsigned)minutes);
    }
    return buf;
}

const char *config_screensaver_mode_label(config_ss_mode_t mode)
{
    return (mode == CONFIG_SS_BLACK) ? "Black Screen" : "Signal Off";
}

static uint8_t clamp_pct(long val)
{
    if (val < 0) {
        return 0;
    }
    if (val > 100) {
        return 100;
    }
    return (uint8_t)val;
}

static uint8_t clamp_mouse_level(long val, uint8_t min_val, uint8_t max_val)
{
    if (val < min_val) {
        return min_val;
    }
    if (val > max_val) {
        return max_val;
    }
    return (uint8_t)val;
}

uint8_t config_pct_to_u8(uint8_t pct)
{
    if (pct >= 100) {
        return 255;
    }
    return (uint8_t)(((unsigned)pct * 255 + 50) / 100);
}

uint8_t config_opacity_to_alpha(uint8_t opacity_pct)
{
    return config_pct_to_u8(clamp_pct(opacity_pct));
}

void config_apply_led(uint8_t r_pct, uint8_t g_pct, uint8_t b_pct)
{
    if (!n64cart_has_led()) {
        return;
    }
    if (!n64cart_has_rgb_led()) {
        uint32_t on = (r_pct || g_pct || b_pct) ? 1 : 0;
        io_write(N64CART_LED_CTRL, on);
        return;
    }
    uint32_t r = config_pct_to_u8(r_pct);
    uint32_t g = config_pct_to_u8(g_pct);
    uint32_t b = config_pct_to_u8(b_pct);
    uint32_t rgb = (r << 16) | (g << 8) | b;
    io_write(N64CART_LED_CTRL, rgb);
}

static char *trim_whitespace(char *s)
{
    while (*s && isspace((unsigned char)*s)) {
        s++;
    }
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
    return s;
}

static uint32_t clamp_delay_ms(uint32_t ms)
{
    if (ms < CONFIG_AUTOBOOT_DELAY_MIN_MS) {
        return CONFIG_AUTOBOOT_DELAY_MIN_MS;
    }
    if (ms > CONFIG_AUTOBOOT_DELAY_MAX_MS) {
        return CONFIG_AUTOBOOT_DELAY_MAX_MS;
    }
    return ms;
}

static void normalize_config_path(const char *in, char *out, size_t out_size)
{
    if (!out || out_size == 0) {
        return;
    }
    if (!in || in[0] == '\0') {
        out[0] = '\0';
        return;
    }
    if (strcasecmp(in, "none") == 0) {
        romfs_mgr_safe_copy(out, out_size, "none");
        return;
    }
    romfs_mgr_build_api_path(in, out, out_size);
}

void config_init_defaults(void)
{
    memset(&cfg, 0, sizeof(cfg));
    cfg.default_save_idx = 0;
    cfg.background[0] = '\0';
    cfg.autoboot[0] = '\0';
    cfg.autoboot_delay_ms = CONFIG_AUTOBOOT_DELAY_DEFAULT_MS;
    cfg.resolution = CONFIG_RES_AUTO;
    cfg.ui_opacity = CONFIG_OPACITY_DEFAULT;
    cfg.led_r = 0;
    cfg.led_g = 0;
    cfg.led_b = 0;
    cfg.mouse_speed = CONFIG_MOUSE_SPEED_DEFAULT;
    cfg.mouse_wheel_sens = CONFIG_MOUSE_WHEEL_DEFAULT;
    cfg.screensaver_min = 0;
    cfg.screensaver_mode = CONFIG_SS_SIGNAL_OFF;
    cfg.protect_files = false;
    cfg.settings_pin[0] = '\0';
    memset(rom_opts, 0, sizeof(rom_opts));
    rom_opt_count = 0;
    cfg_dirty = false;
}

static bool parse_bool_val(const char *val)
{
    if (!val || val[0] == '\0') {
        return false;
    }
    return (strcmp(val, "1") == 0 ||
            strcasecmp(val, "true") == 0 ||
            strcasecmp(val, "yes") == 0 ||
            strcasecmp(val, "on") == 0);
}

static bool is_valid_pin(const char *pin)
{
    if (!pin) {
        return false;
    }
    for (int i = 0; i < CONFIG_PIN_LEN; i++) {
        if (pin[i] < '0' || pin[i] > '9') {
            return false;
        }
    }
    return pin[CONFIG_PIN_LEN] == '\0';
}

static void normalize_save_file_path(const char *in, char *out, size_t out_size)
{
    if (!out || out_size == 0) {
        return;
    }
    if (!in || in[0] == '\0' || strcasecmp(in, "auto") == 0 || strcasecmp(in, "none") == 0) {
        out[0] = '\0';
        return;
    }
    romfs_mgr_build_api_path(in, out, out_size);
}

static bool rom_opt_is_default(int8_t save_type, config_tv_mode_t tv_mode,
                               const char *save_file, config_bootenv_mode_t bootenv_mode)
{
    return save_type == CONFIG_ROM_SAVE_AUTO &&
           tv_mode == CONFIG_TV_AUTO &&
           (!save_file || save_file[0] == '\0') &&
           bootenv_mode == CONFIG_BOOTENV_OFF;
}

static void upsert_rom_opt_internal(const char *path, int8_t save_type, config_tv_mode_t tv_mode,
                                    const char *save_file, config_bootenv_mode_t bootenv_mode,
                                    bool mark_dirty)
{
    if (!path || path[0] == '\0') {
        return;
    }

    char norm[CONFIG_PATH_MAX];
    romfs_mgr_build_api_path(path, norm, sizeof(norm));

    char save_norm[CONFIG_PATH_MAX];
    normalize_save_file_path(save_file, save_norm, sizeof(save_norm));

    int found = -1;
    for (int i = 0; i < rom_opt_count; i++) {
        if (strcmp(rom_opts[i].path, norm) == 0) {
            found = i;
            break;
        }
    }

    if (rom_opt_is_default(save_type, tv_mode, save_norm, bootenv_mode)) {
        if (found >= 0) {
            for (int i = found; i + 1 < rom_opt_count; i++) {
                rom_opts[i] = rom_opts[i + 1];
            }
            rom_opt_count--;
            if (mark_dirty) {
                cfg_dirty = true;
            }
        }
        return;
    }

    if (found >= 0) {
        if (rom_opts[found].save_type != save_type ||
                rom_opts[found].tv_mode != (uint8_t)tv_mode ||
                rom_opts[found].bootenv_mode != (uint8_t)bootenv_mode ||
                strcmp(rom_opts[found].save_file, save_norm) != 0) {
            rom_opts[found].save_type = save_type;
            rom_opts[found].tv_mode = (uint8_t)tv_mode;
            rom_opts[found].bootenv_mode = (uint8_t)bootenv_mode;
            romfs_mgr_safe_copy(rom_opts[found].save_file, sizeof(rom_opts[found].save_file), save_norm);
            if (mark_dirty) {
                cfg_dirty = true;
            }
        }
        return;
    }

    if (rom_opt_count >= CONFIG_ROM_OPTS_MAX) {
        return;
    }

    memset(&rom_opts[rom_opt_count], 0, sizeof(rom_opts[rom_opt_count]));
    romfs_mgr_safe_copy(rom_opts[rom_opt_count].path, sizeof(rom_opts[rom_opt_count].path), norm);
    rom_opts[rom_opt_count].save_type = save_type;
    rom_opts[rom_opt_count].tv_mode = (uint8_t)tv_mode;
    rom_opts[rom_opt_count].bootenv_mode = (uint8_t)bootenv_mode;
    romfs_mgr_safe_copy(rom_opts[rom_opt_count].save_file,
                        sizeof(rom_opts[rom_opt_count].save_file), save_norm);
    rom_opt_count++;
    if (mark_dirty) {
        cfg_dirty = true;
    }
}

static void parse_rom_opt_val(char *val)
{
    char *fields[5] = { NULL, NULL, NULL, NULL, NULL };
    int nfields = 0;

    char *p = val;
    while (nfields < 5) {
        fields[nfields++] = p;
        char *bar = strchr(p, '|');
        if (!bar) {
            break;
        }
        *bar = '\0';
        p = bar + 1;
    }

    if (nfields < 3) {
        return;
    }

    char *path_str = trim_whitespace(fields[0]);
    char *save_str = trim_whitespace(fields[1]);
    char *tv_str = trim_whitespace(fields[2]);
    char *save_file_str = (nfields >= 4) ? trim_whitespace(fields[3]) : "";
    char *bootenv_str = (nfields >= 5) ? trim_whitespace(fields[4]) : "off";

    if (path_str[0] == '\0') {
        return;
    }

    int8_t save_code = CONFIG_ROM_SAVE_AUTO;
    if (strcasecmp(save_str, "auto") != 0 && save_str[0] != '\0') {
        int idx = config_save_type_from_key(save_str);
        if (idx >= 0) {
            save_code = (int8_t)config_save_type_code(idx);
        }
    }

    config_tv_mode_t tv_mode = config_tv_mode_from_key(tv_str);
    config_bootenv_mode_t bootenv_mode = config_bootenv_mode_from_key(bootenv_str);
    upsert_rom_opt_internal(path_str, save_code, tv_mode, save_file_str, bootenv_mode, false);
}

static void parse_config_line(char *line)
{
    char *s = trim_whitespace(line);
    if (*s == '\0' || *s == '#' || *s == ';') {
        return;
    }

    char *eq = strchr(s, '=');
    if (!eq) {
        return;
    }

    *eq = '\0';
    char *key = trim_whitespace(s);
    char *val = trim_whitespace(eq + 1);

    if (strcasecmp(key, "default_save") == 0) {
        int idx = config_save_type_from_key(val);
        if (idx >= 0) {
            cfg.default_save_idx = idx;
        }
    } else if (strcasecmp(key, "background") == 0) {
        normalize_config_path(val, cfg.background, sizeof(cfg.background));
    } else if (strcasecmp(key, "autoboot") == 0) {
        if (val[0] == '\0' || strcasecmp(val, "none") == 0) {
            cfg.autoboot[0] = '\0';
        } else {
            romfs_mgr_build_api_path(val, cfg.autoboot, sizeof(cfg.autoboot));
        }
    } else if (strcasecmp(key, "autoboot_delay_ms") == 0) {
        long parsed = strtol(val, NULL, 10);
        if (parsed > 0) {
            cfg.autoboot_delay_ms = clamp_delay_ms((uint32_t)parsed);
        }
    } else if (strcasecmp(key, "resolution") == 0) {
        cfg.resolution = res_from_key(val);
    } else if (strcasecmp(key, "ui_opacity") == 0) {
        cfg.ui_opacity = clamp_pct(strtol(val, NULL, 10));
    } else if (strcasecmp(key, "led_r") == 0) {
        cfg.led_r = clamp_pct(strtol(val, NULL, 10));
    } else if (strcasecmp(key, "led_g") == 0) {
        cfg.led_g = clamp_pct(strtol(val, NULL, 10));
    } else if (strcasecmp(key, "led_b") == 0) {
        cfg.led_b = clamp_pct(strtol(val, NULL, 10));
    } else if (strcasecmp(key, "mouse_speed") == 0) {
        cfg.mouse_speed = clamp_mouse_level(strtol(val, NULL, 10),
                                            CONFIG_MOUSE_SPEED_MIN, CONFIG_MOUSE_SPEED_MAX);
    } else if (strcasecmp(key, "mouse_wheel") == 0) {
        cfg.mouse_wheel_sens = clamp_mouse_level(strtol(val, NULL, 10),
                                                 CONFIG_MOUSE_WHEEL_MIN, CONFIG_MOUSE_WHEEL_MAX);
    } else if (strcasecmp(key, "screensaver_min") == 0) {
        if (strcasecmp(val, "off") == 0) {
            cfg.screensaver_min = 0;
        } else {
            cfg.screensaver_min = clamp_screensaver_min(strtol(val, NULL, 10));
        }
    } else if (strcasecmp(key, "screensaver_mode") == 0) {
        cfg.screensaver_mode = ss_mode_from_key(val);
    } else if (strcasecmp(key, "protect_files") == 0) {
        cfg.protect_files = parse_bool_val(val);
    } else if (strcasecmp(key, "settings_pin") == 0) {
        if (is_valid_pin(val)) {
            memcpy(cfg.settings_pin, val, CONFIG_PIN_LEN + 1);
        } else {
            cfg.settings_pin[0] = '\0';
        }
    } else if (strcasecmp(key, "rom_opt") == 0) {
        parse_rom_opt_val(val);
    }
}

bool config_load(void)
{
    config_init_defaults();

    if (!romfs_mgr_is_ready()) {
        return false;
    }

    romfs_file file;
    uint32_t err = romfs_open_path(CONFIG_FILE_PATH, &file, NULL);
    if (err != ROMFS_NOERR) {
        syslog(LOG_INFO, "config: %s not found, using defaults", CONFIG_FILE_PATH);
        return false;
    }

    uint32_t size = file.entry.size;
    if (size >= sizeof(cfg_save_buffer)) {
        size = sizeof(cfg_save_buffer) - 1;
    }

    uint32_t read_bytes = romfs_read_file(cfg_save_buffer, size, &file);
    romfs_close_file(&file);
    cfg_save_buffer[read_bytes] = '\0';

    char *cursor = cfg_save_buffer;
    while (*cursor) {
        char *eol = cursor;
        while (*eol && *eol != '\n' && *eol != '\r') {
            eol++;
        }
        char saved = *eol;
        *eol = '\0';
        parse_config_line(cursor);
        if (saved == '\0') {
            break;
        }
        cursor = eol + 1;
        while (*cursor == '\n' || *cursor == '\r') {
            cursor++;
        }
    }

    cfg_dirty = false;
    syslog(LOG_INFO, "config: loaded save=%s res=%s op=%u led=%u,%u,%u mouse=%u,%u ss=%u(%s) prot=%d pin=%s bg='%s' auto='%s'",
           config_save_type_key(cfg.default_save_idx), res_to_key(cfg.resolution),
           cfg.ui_opacity, cfg.led_r, cfg.led_g, cfg.led_b,
           cfg.mouse_speed, cfg.mouse_wheel_sens,
           (unsigned)cfg.screensaver_min, ss_mode_to_key(cfg.screensaver_mode),
           cfg.protect_files ? 1 : 0, cfg.settings_pin[0] ? "set" : "off",
           cfg.background, cfg.autoboot);
    return true;
}

bool config_save(void)
{
    if (!cfg_dirty) {
        return true;
    }
    if (!romfs_mgr_is_ready()) {
        return false;
    }

    int len = snprintf(cfg_save_buffer, sizeof(cfg_save_buffer),
                       "# n64cart-manager configuration\n"
                       "default_save=%s\n"
                       "background=%s\n"
                       "autoboot=%s\n"
                       "autoboot_delay_ms=%lu\n"
                       "resolution=%s\n"
                       "ui_opacity=%u\n"
                       "led_r=%u\n"
                       "led_g=%u\n"
                       "led_b=%u\n"
                       "mouse_speed=%u\n"
                       "mouse_wheel=%u\n"
                       "screensaver_min=%u\n"
                       "screensaver_mode=%s\n"
                       "protect_files=%u\n"
                       "settings_pin=%s\n",
                       config_save_type_key(cfg.default_save_idx),
                       cfg.background,
                       cfg.autoboot,
                       (unsigned long)cfg.autoboot_delay_ms,
                       res_to_key(cfg.resolution),
                       (unsigned)cfg.ui_opacity,
                       (unsigned)cfg.led_r,
                       (unsigned)cfg.led_g,
                       (unsigned)cfg.led_b,
                       (unsigned)cfg.mouse_speed,
                       (unsigned)cfg.mouse_wheel_sens,
                       (unsigned)cfg.screensaver_min,
                       ss_mode_to_key(cfg.screensaver_mode),
                       cfg.protect_files ? 1 : 0,
                       cfg.settings_pin);
    if (len <= 0 || (size_t)len >= sizeof(cfg_save_buffer)) {
        syslog(LOG_ERR, "config: formatted buffer overflow");
        return false;
    }

    for (int i = 0; i < rom_opt_count; i++) {
        int n;
        if (rom_opts[i].save_file[0] == '\0' && rom_opts[i].bootenv_mode == CONFIG_BOOTENV_OFF) {
            n = snprintf(cfg_save_buffer + len, sizeof(cfg_save_buffer) - (size_t)len,
                         "rom_opt=%s|%s|%s\n",
                         rom_opts[i].path,
                         config_save_code_key(rom_opts[i].save_type),
                         config_tv_mode_key((config_tv_mode_t)rom_opts[i].tv_mode));
        } else {
            n = snprintf(cfg_save_buffer + len, sizeof(cfg_save_buffer) - (size_t)len,
                         "rom_opt=%s|%s|%s|%s|%s\n",
                         rom_opts[i].path,
                         config_save_code_key(rom_opts[i].save_type),
                         config_tv_mode_key((config_tv_mode_t)rom_opts[i].tv_mode),
                         rom_opts[i].save_file,
                         config_bootenv_mode_key((config_bootenv_mode_t)rom_opts[i].bootenv_mode));
        }
        if (n <= 0 || (size_t)(len + n) >= sizeof(cfg_save_buffer)) {
            syslog(LOG_ERR, "config: rom_opt buffer full at entry %d", i);
            break;
        }
        len += n;
    }

    romfs_delete_path(CONFIG_FILE_PATH);

    romfs_file file;
    uint32_t err = romfs_create_path(CONFIG_FILE_PATH, &file, ROMFS_MODE_READWRITE,
                                     ROMFS_TYPE_MISC, cfg_io_buffer, false);
    if (err != ROMFS_NOERR) {
        syslog(LOG_ERR, "config: create failed (%s)", romfs_strerror(err));
        return false;
    }

    uint32_t wrote = romfs_write_file(cfg_save_buffer, (uint32_t)len, &file);
    uint32_t write_err = file.err;
    uint32_t close_err = romfs_close_file(&file);
    if (wrote != (uint32_t)len || write_err != ROMFS_NOERR || close_err != ROMFS_NOERR) {
        syslog(LOG_ERR, "config: write/close failed (wrote=%lu/%d err=%s/%s)",
               (unsigned long)wrote, len, romfs_strerror(write_err), romfs_strerror(close_err));
        romfs_delete_path(CONFIG_FILE_PATH);
        return false;
    }

    cfg_dirty = false;
    syslog(LOG_INFO, "config: saved %s (%d bytes)", CONFIG_FILE_PATH, len);
    return true;
}

bool config_is_dirty(void)
{
    return cfg_dirty;
}

const manager_config_t *config_get(void)
{
    return &cfg;
}

void config_restore(const manager_config_t *snapshot)
{
    if (!snapshot) {
        return;
    }
    cfg = *snapshot;
    cfg_dirty = false;
    config_apply_led(cfg.led_r, cfg.led_g, cfg.led_b);
}

void config_set_default_save(int idx)
{
    if (idx < 0 || idx >= config_save_type_count()) {
        return;
    }
    if (cfg.default_save_idx != idx) {
        cfg.default_save_idx = idx;
        cfg_dirty = true;
    }
}

void config_set_background(const char *path)
{
    char norm[CONFIG_PATH_MAX];
    normalize_config_path(path, norm, sizeof(norm));
    if (strcmp(cfg.background, norm) != 0) {
        romfs_mgr_safe_copy(cfg.background, sizeof(cfg.background), norm);
        cfg_dirty = true;
    }
}

void config_set_autoboot(const char *path)
{
    char norm[CONFIG_PATH_MAX];
    if (!path || path[0] == '\0' || strcasecmp(path, "none") == 0) {
        norm[0] = '\0';
    } else {
        romfs_mgr_build_api_path(path, norm, sizeof(norm));
    }
    if (strcmp(cfg.autoboot, norm) != 0) {
        romfs_mgr_safe_copy(cfg.autoboot, sizeof(cfg.autoboot), norm);
        cfg_dirty = true;
    }
}

void config_set_autoboot_delay_ms(uint32_t delay_ms)
{
    uint32_t clamped = clamp_delay_ms(delay_ms);
    if (cfg.autoboot_delay_ms != clamped) {
        cfg.autoboot_delay_ms = clamped;
        cfg_dirty = true;
    }
}

void config_set_resolution(config_res_t res)
{
    if (!is_memory_expanded() && res == CONFIG_RES_640x480) {
        res = CONFIG_RES_320x240;
    }
    if (cfg.resolution != res) {
        cfg.resolution = res;
        cfg_dirty = true;
    }
}

void config_set_ui_opacity(uint8_t opacity_pct)
{
    uint8_t clamped = clamp_pct(opacity_pct);
    if (cfg.ui_opacity != clamped) {
        cfg.ui_opacity = clamped;
        cfg_dirty = true;
    }
}

void config_set_led_rgb(uint8_t r_pct, uint8_t g_pct, uint8_t b_pct)
{
    uint8_t r = clamp_pct(r_pct);
    uint8_t g = clamp_pct(g_pct);
    uint8_t b = clamp_pct(b_pct);
    if (cfg.led_r != r || cfg.led_g != g || cfg.led_b != b) {
        cfg.led_r = r;
        cfg.led_g = g;
        cfg.led_b = b;
        cfg_dirty = true;
    }
    config_apply_led(r, g, b);
}

void config_set_mouse_speed(uint8_t speed)
{
    uint8_t clamped = clamp_mouse_level(speed, CONFIG_MOUSE_SPEED_MIN, CONFIG_MOUSE_SPEED_MAX);
    if (cfg.mouse_speed != clamped) {
        cfg.mouse_speed = clamped;
        cfg_dirty = true;
    }
}

void config_set_mouse_wheel_sens(uint8_t sens)
{
    uint8_t clamped = clamp_mouse_level(sens, CONFIG_MOUSE_WHEEL_MIN, CONFIG_MOUSE_WHEEL_MAX);
    if (cfg.mouse_wheel_sens != clamped) {
        cfg.mouse_wheel_sens = clamped;
        cfg_dirty = true;
    }
}

void config_set_screensaver_min(uint16_t minutes)
{
    uint16_t clamped = clamp_screensaver_min((long)minutes);
    if (cfg.screensaver_min != clamped) {
        cfg.screensaver_min = clamped;
        cfg_dirty = true;
    }
}

void config_set_screensaver_mode(config_ss_mode_t mode)
{
    if (mode != CONFIG_SS_BLACK) {
        mode = CONFIG_SS_SIGNAL_OFF;
    }
    if (cfg.screensaver_mode != mode) {
        cfg.screensaver_mode = mode;
        cfg_dirty = true;
    }
}

void config_set_protect_files(bool enable)
{
    if (cfg.protect_files != enable) {
        cfg.protect_files = enable;
        cfg_dirty = true;
    }
}

void config_set_settings_pin(const char *pin)
{
    char norm[CONFIG_PIN_LEN + 1];
    if (is_valid_pin(pin)) {
        memcpy(norm, pin, CONFIG_PIN_LEN + 1);
    } else {
        norm[0] = '\0';
    }
    if (strcmp(cfg.settings_pin, norm) != 0) {
        memcpy(cfg.settings_pin, norm, sizeof(cfg.settings_pin));
        cfg_dirty = true;
    }
}

bool config_has_settings_pin(void)
{
    return is_valid_pin(cfg.settings_pin);
}

bool config_get_rom_opt(const char *path, rom_opt_t *out)
{
    if (out) {
        memset(out, 0, sizeof(*out));
        out->save_type = CONFIG_ROM_SAVE_AUTO;
        out->tv_mode = CONFIG_TV_AUTO;
        out->bootenv_mode = CONFIG_BOOTENV_OFF;
    }
    if (!path || path[0] == '\0') {
        return false;
    }

    char norm[CONFIG_PATH_MAX];
    romfs_mgr_build_api_path(path, norm, sizeof(norm));

    for (int i = 0; i < rom_opt_count; i++) {
        if (strcmp(rom_opts[i].path, norm) == 0) {
            if (out) {
                *out = rom_opts[i];
            }
            return true;
        }
    }
    return false;
}

bool config_set_rom_opt(const char *path, int8_t save_type, config_tv_mode_t tv_mode,
                        const char *save_file, config_bootenv_mode_t bootenv_mode)
{
    if (!path || path[0] == '\0') {
        return false;
    }

    char norm[CONFIG_PATH_MAX];
    romfs_mgr_build_api_path(path, norm, sizeof(norm));

    char save_norm[CONFIG_PATH_MAX];
    normalize_save_file_path(save_file, save_norm, sizeof(save_norm));

    bool exists = config_get_rom_opt(norm, NULL);
    if (!exists && !rom_opt_is_default(save_type, tv_mode, save_norm, bootenv_mode) &&
            rom_opt_count >= CONFIG_ROM_OPTS_MAX) {
        return false;
    }

    upsert_rom_opt_internal(norm, save_type, tv_mode, save_norm, bootenv_mode, true);
    return true;
}

void config_rename_rom_opt(const char *old_path, const char *new_path)
{
    if (!old_path || !new_path || old_path[0] == '\0' || new_path[0] == '\0') {
        return;
    }

    char old_norm[CONFIG_PATH_MAX];
    char new_norm[CONFIG_PATH_MAX];
    romfs_mgr_build_api_path(old_path, old_norm, sizeof(old_norm));
    romfs_mgr_build_api_path(new_path, new_norm, sizeof(new_norm));

    for (int i = 0; i < rom_opt_count; i++) {
        if (strcmp(rom_opts[i].path, old_norm) == 0) {
            romfs_mgr_safe_copy(rom_opts[i].path, sizeof(rom_opts[i].path), new_norm);
            cfg_dirty = true;
            return;
        }
    }
}

void config_remove_rom_opt(const char *path)
{
    if (!path || path[0] == '\0') {
        return;
    }

    char norm[CONFIG_PATH_MAX];
    romfs_mgr_build_api_path(path, norm, sizeof(norm));

    for (int i = 0; i < rom_opt_count; i++) {
        if (strcmp(rom_opts[i].path, norm) == 0) {
            for (int j = i; j + 1 < rom_opt_count; j++) {
                rom_opts[j] = rom_opts[j + 1];
            }
            rom_opt_count--;
            cfg_dirty = true;
            return;
        }
    }
}

static bool path_matches_prefix(const char *path, const char *prefix)
{
    if (!path || !prefix || prefix[0] == '\0') {
        return false;
    }
    size_t plen = strlen(prefix);
    if (strncmp(path, prefix, plen) != 0) {
        return false;
    }
    return path[plen] == '\0' || path[plen] == '/';
}

static void rewrite_path_prefix(char *path, size_t path_size,
                                const char *old_prefix, const char *new_prefix)
{
    if (!path_matches_prefix(path, old_prefix)) {
        return;
    }
    size_t olen = strlen(old_prefix);
    char updated[CONFIG_PATH_MAX];
    romfs_mgr_safe_copy(updated, sizeof(updated), new_prefix);
    if (path[olen] != '\0') {
        romfs_mgr_safe_append(updated, sizeof(updated), path + olen);
    }
    romfs_mgr_safe_copy(path, path_size, updated);
}

void config_rename_path_prefix(const char *old_path, const char *new_path)
{
    if (!old_path || !new_path || old_path[0] == '\0' || new_path[0] == '\0') {
        return;
    }

    char old_norm[CONFIG_PATH_MAX];
    char new_norm[CONFIG_PATH_MAX];
    romfs_mgr_build_api_path(old_path, old_norm, sizeof(old_norm));
    romfs_mgr_build_api_path(new_path, new_norm, sizeof(new_norm));
    if (strcmp(old_norm, new_norm) == 0) {
        return;
    }

    if (path_matches_prefix(cfg.autoboot, old_norm)) {
        rewrite_path_prefix(cfg.autoboot, sizeof(cfg.autoboot), old_norm, new_norm);
        cfg_dirty = true;
    }
    if (path_matches_prefix(cfg.background, old_norm)) {
        rewrite_path_prefix(cfg.background, sizeof(cfg.background), old_norm, new_norm);
        cfg_dirty = true;
    }
    for (int i = 0; i < rom_opt_count; i++) {
        if (path_matches_prefix(rom_opts[i].path, old_norm)) {
            rewrite_path_prefix(rom_opts[i].path, sizeof(rom_opts[i].path), old_norm, new_norm);
            cfg_dirty = true;
        }
        if (path_matches_prefix(rom_opts[i].save_file, old_norm)) {
            rewrite_path_prefix(rom_opts[i].save_file, sizeof(rom_opts[i].save_file), old_norm, new_norm);
            cfg_dirty = true;
        }
    }
}

void config_remove_path_prefix(const char *path, bool *bg_affected_out)
{
    if (bg_affected_out) {
        *bg_affected_out = false;
    }
    if (!path || path[0] == '\0') {
        return;
    }

    char norm[CONFIG_PATH_MAX];
    romfs_mgr_build_api_path(path, norm, sizeof(norm));

    if (path_matches_prefix(cfg.autoboot, norm)) {
        cfg.autoboot[0] = '\0';
        cfg_dirty = true;
    }
    if (path_matches_prefix(cfg.background, norm)) {
        cfg.background[0] = '\0';
        cfg_dirty = true;
        if (bg_affected_out) {
            *bg_affected_out = true;
        }
    }
    for (int i = 0; i < rom_opt_count; ) {
        bool remove_entry = path_matches_prefix(rom_opts[i].path, norm);
        if (!remove_entry && path_matches_prefix(rom_opts[i].save_file, norm)) {
            rom_opts[i].save_file[0] = '\0';
            cfg_dirty = true;
            if (rom_opt_is_default(rom_opts[i].save_type,
                                   (config_tv_mode_t)rom_opts[i].tv_mode,
                                   rom_opts[i].save_file,
                                   (config_bootenv_mode_t)rom_opts[i].bootenv_mode)) {
                remove_entry = true;
            }
        }
        if (remove_entry) {
            for (int j = i; j + 1 < rom_opt_count; j++) {
                rom_opts[j] = rom_opts[j + 1];
            }
            rom_opt_count--;
            cfg_dirty = true;
        } else {
            i++;
        }
    }
}
