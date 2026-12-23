/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BOOTENV_BYTES         512
#define BOOTENV_HEADER_BYTES  16
#define BOOTENV_CAPACITY      (BOOTENV_BYTES - BOOTENV_HEADER_BYTES)
#define BOOTENV_MAGIC         "IP64ENV1"
#define BOOTENV_MAGIC_LEN     8
#define BOOTENV_SRAM_SIZE     131072
#define BOOTENV_KERNNAME_MAX  99

#define BOOTENV_MAX_VARS      32
#define BOOTENV_KEY_MAX       64
#define BOOTENV_VAL_MAX       128
#define BOOTENV_DIR           "/saves"

typedef enum {
    BOOTENV_STATUS_EMPTY = 0,     /* All 512 bytes are 0x00 or 0xFF */
    BOOTENV_STATUS_OK,            /* Valid IP64ENV1 block */
    BOOTENV_STATUS_NO_MAGIC,      /* Non-zero data without IP64ENV1 magic */
    BOOTENV_STATUS_INVALID,       /* IP64ENV1 magic present, but bad length/CRC/framing */
} bootenv_status_t;

typedef struct {
    char key[BOOTENV_KEY_MAX];
    char val[BOOTENV_VAL_MAX];
} bootenv_var_t;

typedef struct {
    bootenv_var_t vars[BOOTENV_MAX_VARS];
    int count;
} bootenv_list_t;

void bootenv_init(bootenv_list_t *list);
uint32_t bootenv_crc32(const uint8_t *data, size_t len);
void bootenv_swap32(uint8_t *buf, size_t len);

bool bootenv_is_printable_ascii(const char *s);
size_t bootenv_payload_size(const bootenv_list_t *list);
int bootenv_find_key(const bootenv_list_t *list, const char *key);
int bootenv_find_kernname(const bootenv_list_t *list);

bool bootenv_validate_var(const bootenv_list_t *list, int skip_idx,
                          const char *key, const char *val,
                          char *err_buf, size_t err_size);
bool bootenv_set_var(bootenv_list_t *list, int edit_idx,
                     const char *key, const char *val,
                     char *err_buf, size_t err_size);
bool bootenv_delete_var(bootenv_list_t *list, int idx);

bool bootenv_encode_block(const bootenv_list_t *list, uint8_t out_block[BOOTENV_BYTES],
                          uint32_t *out_len, uint32_t *out_crc);
bootenv_status_t bootenv_decode_block(const uint8_t block[BOOTENV_BYTES], bootenv_list_t *out);
const char *bootenv_status_label(bootenv_status_t status);

#ifndef BOOTENV_HOST_TEST
void bootenv_default_env_path(const char *rom_path, char *out_path, size_t out_size);
bool bootenv_env_file_exists(const char *env_path);
bool bootenv_load_env_file(const char *env_path, bootenv_list_t *out, bool *file_exists_out);
bool bootenv_save_env_file(const char *env_path, const bootenv_list_t *list);
bool bootenv_delete_env_file(const char *env_path);

bool bootenv_load_sra_file(const char *sra_path, bootenv_list_t *out,
                           bootenv_status_t *status_out);
bool bootenv_save_sra_file(const char *sra_path, const bootenv_list_t *list,
                           bool create_if_missing);
bool bootenv_create_empty_sra(const char *sra_path);
#endif
