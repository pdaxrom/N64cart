/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#define CONFIG_FILE_PATH                 "/n64cart.cfg"
#define CONFIG_PATH_MAX                  256
#define CONFIG_PIN_LEN                   4
#define CONFIG_AUTOBOOT_DELAY_MIN_MS     500
#define CONFIG_AUTOBOOT_DELAY_MAX_MS     5000
#define CONFIG_AUTOBOOT_DELAY_STEP_MS    500
#define CONFIG_AUTOBOOT_DELAY_DEFAULT_MS 1500

#define CONFIG_OPACITY_STEP              10
#define CONFIG_OPACITY_DEFAULT           70
#define CONFIG_MOUSE_SPEED_MIN           1
#define CONFIG_MOUSE_SPEED_MAX           10
#define CONFIG_MOUSE_SPEED_DEFAULT       5
#define CONFIG_MOUSE_WHEEL_MIN           1
#define CONFIG_MOUSE_WHEEL_MAX           10
#define CONFIG_MOUSE_WHEEL_DEFAULT       5
#define CONFIG_ROM_OPTS_MAX              32

#define CONFIG_ROM_SAVE_AUTO             (-1)

typedef enum {
    CONFIG_TV_AUTO = 0,
    CONFIG_TV_NTSC = 1,
    CONFIG_TV_PAL  = 2,
    CONFIG_TV_MPAL = 3,
} config_tv_mode_t;

typedef enum {
    CONFIG_BOOTENV_OFF = 0,
    CONFIG_BOOTENV_OVERRIDE = 1,
    CONFIG_BOOTENV_CLEAR = 2,
} config_bootenv_mode_t;

typedef struct {
    char path[CONFIG_PATH_MAX];
    int8_t save_type;      /* CONFIG_ROM_SAVE_AUTO (-1) or ROM_SAVE_* (0..6) */
    uint8_t tv_mode;       /* config_tv_mode_t */
    uint8_t bootenv_mode;  /* config_bootenv_mode_t */
    char save_file[CONFIG_PATH_MAX]; /* empty = auto-derived save path */
} rom_opt_t;

typedef enum {
    CONFIG_RES_AUTO = 0,
    CONFIG_RES_640x480 = 1,
    CONFIG_RES_320x240 = 2,
} config_res_t;

typedef enum {
    CONFIG_SS_SIGNAL_OFF = 0,
    CONFIG_SS_BLACK = 1,
} config_ss_mode_t;

typedef struct {
    int default_save_idx;
    char background[CONFIG_PATH_MAX];
    char autoboot[CONFIG_PATH_MAX];
    uint32_t autoboot_delay_ms;
    config_res_t resolution;
    uint8_t ui_opacity; /* 0..100 percent */
    uint8_t led_r;      /* 0..100 percent */
    uint8_t led_g;      /* 0..100 percent */
    uint8_t led_b;      /* 0..100 percent */
    uint8_t mouse_speed;      /* 1..10 */
    uint8_t mouse_wheel_sens; /* 1..10 */
    uint16_t screensaver_min;
    config_ss_mode_t screensaver_mode;
    bool protect_files;
    char settings_pin[CONFIG_PIN_LEN + 1];
} manager_config_t;

int config_save_type_count(void);
uint8_t config_save_type_code(int idx);
const char *config_save_type_label(int idx);
const char *config_save_type_key(int idx);
int config_save_type_from_key(const char *key);
const char *config_save_code_label(int save_code);
const char *config_save_code_key(int save_code);

int config_tv_mode_count(void);
const char *config_tv_mode_label(config_tv_mode_t mode);
const char *config_tv_mode_key(config_tv_mode_t mode);
config_tv_mode_t config_tv_mode_from_key(const char *key);

const char *config_bootenv_mode_label(config_bootenv_mode_t mode);
const char *config_bootenv_mode_key(config_bootenv_mode_t mode);
config_bootenv_mode_t config_bootenv_mode_from_key(const char *key);

const char *config_res_label(config_res_t res, bool has_expansion);
bool config_effective_hires(void);

int config_screensaver_preset_count(void);
uint16_t config_screensaver_preset_min(int idx);
int config_screensaver_preset_index(uint16_t minutes);
const char *config_screensaver_label(uint16_t minutes, char *buf, size_t size);
const char *config_screensaver_mode_label(config_ss_mode_t mode);

uint8_t config_opacity_to_alpha(uint8_t opacity_pct);
uint8_t config_pct_to_u8(uint8_t pct);
void config_apply_led(uint8_t r_pct, uint8_t g_pct, uint8_t b_pct);

void config_init_defaults(void);
bool config_load(void);
bool config_save(void);
bool config_is_dirty(void);
const manager_config_t *config_get(void);
void config_restore(const manager_config_t *snapshot);

void config_set_default_save(int idx);
void config_set_background(const char *path);
void config_set_autoboot(const char *path);
void config_set_autoboot_delay_ms(uint32_t delay_ms);
void config_set_resolution(config_res_t res);
void config_set_ui_opacity(uint8_t opacity_pct);
void config_set_led_rgb(uint8_t r_pct, uint8_t g_pct, uint8_t b_pct);
void config_set_mouse_speed(uint8_t speed);
void config_set_mouse_wheel_sens(uint8_t sens);
void config_set_screensaver_min(uint16_t minutes);
void config_set_screensaver_mode(config_ss_mode_t mode);
void config_set_protect_files(bool enable);
void config_set_settings_pin(const char *pin);
bool config_has_settings_pin(void);

bool config_get_rom_opt(const char *path, rom_opt_t *out);
bool config_set_rom_opt(const char *path, int8_t save_type, config_tv_mode_t tv_mode,
                        const char *save_file, config_bootenv_mode_t bootenv_mode);
void config_rename_rom_opt(const char *old_path, const char *new_path);
void config_remove_rom_opt(const char *path);
void config_rename_path_prefix(const char *old_path, const char *new_path);
void config_remove_path_prefix(const char *path, bool *bg_affected_out);
