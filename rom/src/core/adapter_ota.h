/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define U2N64_OTA_MAGIC            0x55324E36u /* "U2N64" prefix / "U2N6" */
#define U2N64_OTA_SIG              "U2N64"
#define U2N64_OTA_SIG_LEN          5
#define U2N64_OTA_MIN_IMAGE_SIZE   512u
#define U2N64_OTA_MAX_IMAGE_SIZE   (512u * 1024u)
#define U2N64_OTA_SECTOR_SIZE      4096u
#define U2N64_OTA_CHUNK_SIZE       32u
#define U2N64_OTA_PORT_COUNT       4

/* Joybus OTA command opcodes */
#define U2N64_CMD_GET_INFO         0xE0u /* TX 1,  RX 20 */
#define U2N64_CMD_BEGIN            0xE1u /* TX 14, RX 2  */
#define U2N64_CMD_WRITE            0xE2u /* TX 36, RX 2  */
#define U2N64_CMD_STATUS           0xE3u /* TX 1,  RX 6  */
#define U2N64_CMD_COMMIT           0xE4u /* TX 10, RX 2  */
#define U2N64_CMD_BOOTSEL          0xE5u /* TX 6,  RX 2  */

/* GET_INFO flags */
#define U2N64_FLAG_OTA_SUPPORTED   0x01u
#define U2N64_FLAG_BOOTSEL_SUPP    0x02u
#define U2N64_FLAG_MEMPACK_DIRTY   0x04u
#define U2N64_FLAG_GIT_DIRTY       0x08u

typedef enum {
    U2N64_STATE_IDLE         = 0,
    U2N64_STATE_RECEIVING    = 1,
    U2N64_STATE_BUSY_FLUSH   = 2,
    U2N64_STATE_READY_COMMIT = 3,
    U2N64_STATE_BUSY_COMMIT  = 4,
    U2N64_STATE_ERROR        = 5,
} u2n64_ota_state_t;

typedef enum {
    U2N64_OK             = 0x00,
    U2N64_ERR_BUSY       = 0x01,
    U2N64_ERR_CRC        = 0x02,
    U2N64_ERR_MAGIC      = 0x03,
    U2N64_ERR_SIZE       = 0x04,
    U2N64_ERR_STATE      = 0x05,
    U2N64_ERR_SEQ        = 0x06,
    U2N64_ERR_VERIFY_CRC = 0x07,
    U2N64_ERR_BAD_BOOT2  = 0x08,
    U2N64_ERR_BAD_VECTOR = 0x09,
    U2N64_ERR_FLASH      = 0x0A,
} u2n64_ota_status_t;

typedef struct {
    bool detected;
    int port;
    uint8_t proto_ver;
    uint8_t fw_major;
    uint8_t fw_minor;
    uint8_t fw_patch;
    uint32_t git_hash;
    uint8_t state;
    uint16_t max_image_kb;
    uint16_t chunk_size;
    uint8_t flags;
} u2n64_adapter_info_t;

typedef struct {
    uint8_t state;
    uint8_t last_error;
    uint16_t next_block;
    uint8_t progress_pct;
} u2n64_ota_poll_t;

typedef struct {
    uint32_t size;
    uint32_t crc32;
} u2n64_ota_image_info_t;

/* Progress callback during OTA upload/commit.
 * Return false to request cancellation (honored only when allow_cancel is true). */
typedef bool (*u2n64_ota_progress_cb_t)(const char *stage, const char *detail,
                                        int percent, bool allow_cancel, void *user_data);

uint8_t u2n64_ota_crc8(const uint8_t *data, size_t len);
uint32_t u2n64_ota_crc32_update(uint32_t crc, const uint8_t *data, size_t len);
uint32_t u2n64_ota_crc32(const uint8_t *data, size_t len);
uint32_t u2n64_ota_boot2_crc32(const uint8_t *boot2_252);

bool u2n64_ota_parse_info(int port, const uint8_t rx[20], u2n64_adapter_info_t *out);
bool u2n64_ota_parse_status(const uint8_t rx[6], u2n64_ota_poll_t *out);
bool u2n64_ota_parse_ack(const uint8_t rx[2], uint8_t *status_out);

void u2n64_ota_build_begin(uint8_t tx[14], uint32_t image_size, uint32_t image_crc32);
void u2n64_ota_build_write(uint8_t tx[36], uint16_t block_idx, const uint8_t *data, size_t data_len);
void u2n64_ota_build_commit(uint8_t tx[10], uint32_t image_crc32);
void u2n64_ota_build_bootsel(uint8_t tx[6]);

uint8_t u2n64_ota_validate_header(const uint8_t header[512], uint32_t image_size, uint32_t max_size);
const char *u2n64_ota_status_str(uint8_t status);
void u2n64_ota_format_version(const u2n64_adapter_info_t *info, char *buf, size_t size);

#ifndef U2N64_OTA_HOST_TEST
bool u2n64_ota_probe_port(int port, u2n64_adapter_info_t *out);
int u2n64_ota_probe_all(u2n64_adapter_info_t out[U2N64_OTA_PORT_COUNT]);
bool u2n64_ota_inspect_file(const char *path, uint32_t max_size,
                            u2n64_ota_image_info_t *out, char *err_buf, size_t err_size);
bool u2n64_ota_flash_file(int port, const char *path, const u2n64_ota_image_info_t *img,
                          u2n64_ota_progress_cb_t cb, void *user_data,
                          u2n64_adapter_info_t *after_info,
                          bool *cancelled_out, char *err_buf, size_t err_size);
#endif
