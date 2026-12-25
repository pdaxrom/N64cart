/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <stdio.h>
#include <string.h>

#include "core/adapter_ota.h"

#ifndef U2N64_OTA_HOST_TEST
#include <libdragon.h>
#include "../../../fw/romfs/romfs.h"
#include "core/romfs_mgr.h"
#include "syslog.h"
#endif

static uint16_t be16_get(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static void be16_put(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFFu);
}

static uint32_t be32_get(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) |
           ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |
           (uint32_t)p[3];
}

static void be32_put(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v & 0xFFu);
}

static uint32_t le32_get(const uint8_t *p)
{
    return ((uint32_t)p[0])       |
           ((uint32_t)p[1] << 8)  |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

uint8_t u2n64_ota_crc8(const uint8_t *data, size_t len)
{
    uint8_t crc = 0x00u;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t b = 0; b < 8u; b++) {
            crc = (crc & 0x80u) ? (uint8_t)((crc << 1) ^ 0x07u) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

uint32_t u2n64_ota_crc32_update(uint32_t crc, const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint32_t)data[i];
        for (uint8_t b = 0; b < 8u; b++) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return crc;
}

uint32_t u2n64_ota_crc32(const uint8_t *data, size_t len)
{
    return u2n64_ota_crc32_update(0xFFFFFFFFu, data, len) ^ 0xFFFFFFFFu;
}

uint32_t u2n64_ota_boot2_crc32(const uint8_t *boot2_252)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < 252u; i++) {
        crc ^= ((uint32_t)boot2_252[i] << 24);
        for (uint8_t b = 0; b < 8u; b++) {
            crc = (crc & 0x80000000u) ? ((crc << 1) ^ 0x04C11DB7u) : (crc << 1);
        }
    }
    return crc;
}

bool u2n64_ota_parse_info(int port, const uint8_t rx[20], u2n64_adapter_info_t *out)
{
    if (!rx || !out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->port = port;

    if (memcmp(rx, U2N64_OTA_SIG, U2N64_OTA_SIG_LEN) != 0) {
        return false;
    }
    if (u2n64_ota_crc8(rx, 19u) != rx[19]) {
        return false;
    }

    out->detected = true;
    out->proto_ver = rx[5];
    out->fw_major = rx[6];
    out->fw_minor = rx[7];
    out->fw_patch = rx[8];
    out->git_hash = be32_get(&rx[9]);
    out->state = rx[13];
    out->max_image_kb = be16_get(&rx[14]);
    out->chunk_size = be16_get(&rx[16]);
    out->flags = rx[18];
    return true;
}

bool u2n64_ota_parse_status(const uint8_t rx[6], u2n64_ota_poll_t *out)
{
    if (!rx || !out) {
        return false;
    }
    if (u2n64_ota_crc8(rx, 5u) != rx[5]) {
        return false;
    }
    out->state = rx[0];
    out->last_error = rx[1];
    out->next_block = be16_get(&rx[2]);
    out->progress_pct = rx[4];
    return true;
}

bool u2n64_ota_parse_ack(const uint8_t rx[2], uint8_t *status_out)
{
    if (!rx || !status_out) {
        return false;
    }
    if (u2n64_ota_crc8(rx, 1u) != rx[1]) {
        return false;
    }
    *status_out = rx[0];
    return true;
}

void u2n64_ota_build_begin(uint8_t tx[14], uint32_t image_size, uint32_t image_crc32)
{
    tx[0] = U2N64_CMD_BEGIN;
    be32_put(&tx[1], U2N64_OTA_MAGIC);
    be32_put(&tx[5], image_size);
    be32_put(&tx[9], image_crc32);
    tx[13] = u2n64_ota_crc8(tx, 13u);
}

void u2n64_ota_build_write(uint8_t tx[36], uint16_t block_idx, const uint8_t *data, size_t data_len)
{
    tx[0] = U2N64_CMD_WRITE;
    be16_put(&tx[1], block_idx);
    if (data_len > U2N64_OTA_CHUNK_SIZE) {
        data_len = U2N64_OTA_CHUNK_SIZE;
    }
    if (data && data_len > 0) {
        memcpy(&tx[3], data, data_len);
    }
    if (data_len < U2N64_OTA_CHUNK_SIZE) {
        memset(&tx[3 + data_len], 0xFF, U2N64_OTA_CHUNK_SIZE - data_len);
    }
    tx[35] = u2n64_ota_crc8(tx, 35u);
}

void u2n64_ota_build_commit(uint8_t tx[10], uint32_t image_crc32)
{
    tx[0] = U2N64_CMD_COMMIT;
    be32_put(&tx[1], U2N64_OTA_MAGIC);
    be32_put(&tx[5], image_crc32);
    tx[9] = u2n64_ota_crc8(tx, 9u);
}

void u2n64_ota_build_bootsel(uint8_t tx[6])
{
    tx[0] = U2N64_CMD_BOOTSEL;
    be32_put(&tx[1], U2N64_OTA_MAGIC);
    tx[5] = u2n64_ota_crc8(tx, 5u);
}

uint8_t u2n64_ota_validate_header(const uint8_t header[512], uint32_t image_size, uint32_t max_size)
{
    if (!header) {
        return U2N64_ERR_SIZE;
    }
    if (max_size == 0 || max_size > U2N64_OTA_MAX_IMAGE_SIZE) {
        max_size = U2N64_OTA_MAX_IMAGE_SIZE;
    }
    if (image_size < U2N64_OTA_MIN_IMAGE_SIZE || image_size > max_size) {
        return U2N64_ERR_SIZE;
    }

    uint32_t stored_boot2_crc = le32_get(header + 252u);
    if (u2n64_ota_boot2_crc32(header) != stored_boot2_crc) {
        return U2N64_ERR_BAD_BOOT2;
    }

    uint32_t sp = le32_get(header + 0x100u);
    uint32_t reset = le32_get(header + 0x104u);

    bool sp_ok = ((sp & 3u) == 0u) && (sp >= 0x20000400u) && (sp <= 0x20042000u);
    bool reset_thumb = (reset & 1u) == 1u;
    bool reset_flash = (reset >= 0x10000100u) && (reset < (0x10000000u + U2N64_OTA_MAX_IMAGE_SIZE));
    bool reset_ram = (reset >= 0x20000000u) && (reset < 0x20042000u);

    if (!sp_ok || !reset_thumb || !(reset_flash || reset_ram)) {
        return U2N64_ERR_BAD_VECTOR;
    }

    return U2N64_OK;
}

const char *u2n64_ota_status_str(uint8_t status)
{
    switch (status) {
    case U2N64_OK:             return "OK";
    case U2N64_ERR_BUSY:       return "Adapter busy";
    case U2N64_ERR_CRC:        return "Packet CRC-8 mismatch";
    case U2N64_ERR_MAGIC:      return "Invalid OTA magic";
    case U2N64_ERR_SIZE:       return "Invalid image size (512B..512KB)";
    case U2N64_ERR_STATE:      return "Invalid OTA state";
    case U2N64_ERR_SEQ:        return "Block sequence mismatch";
    case U2N64_ERR_VERIFY_CRC: return "Image CRC-32 mismatch";
    case U2N64_ERR_BAD_BOOT2:  return "Invalid RP2040 boot2 CRC (not a .bin?)";
    case U2N64_ERR_BAD_VECTOR: return "Invalid Cortex-M0+ vector table";
    case U2N64_ERR_FLASH:      return "Flash verify failed after copy";
    default:                   return "Unknown OTA error";
    }
}

void u2n64_ota_format_version(const u2n64_adapter_info_t *info, char *buf, size_t size)
{
    if (!buf || size == 0) {
        return;
    }
    if (!info || !info->detected) {
        snprintf(buf, size, "Not detected");
        return;
    }
    if (info->git_hash != 0) {
        snprintf(buf, size, "v%u.%u.%u (%08lx%s)",
                 (unsigned)info->fw_major, (unsigned)info->fw_minor, (unsigned)info->fw_patch,
                 (unsigned long)info->git_hash,
                 (info->flags & U2N64_FLAG_GIT_DIRTY) ? "*" : "");
    } else {
        snprintf(buf, size, "v%u.%u.%u",
                 (unsigned)info->fw_major, (unsigned)info->fw_minor, (unsigned)info->fw_patch);
    }
}

#ifndef U2N64_OTA_HOST_TEST

static uint8_t ota_sector_buf[U2N64_OTA_SECTOR_SIZE];

static void set_err(char *err_buf, size_t err_size, const char *msg)
{
    if (!err_buf || err_size == 0) {
        return;
    }
    snprintf(err_buf, err_size, "%s", msg ? msg : "");
}

static bool ota_joybus_xfer(int port, const uint8_t *tx, uint8_t tx_len,
                            uint8_t *rx, uint8_t rx_len)
{
    if (port < 0 || port >= U2N64_OTA_PORT_COUNT || !tx || !rx || tx_len == 0 || rx_len == 0) {
        return false;
    }
    if ((size_t)port + 2u + tx_len + rx_len + 1u >= JOYBUS_BLOCK_SIZE) {
        return false;
    }

    uint8_t input[JOYBUS_BLOCK_SIZE] = { 0 };
    uint8_t output[JOYBUS_BLOCK_SIZE] = { 0 };

    size_t idx = 0;
    for (int p = 0; p < port; p++) {
        input[idx++] = 0x00;
    }
    input[idx++] = tx_len;
    size_t status_off = idx;
    input[idx++] = rx_len;
    memcpy(&input[idx], tx, tx_len);
    idx += tx_len;
    size_t rx_off = idx;
    idx += rx_len;
    input[idx] = 0xFE;
    input[JOYBUS_BLOCK_SIZE - 1] = 0x01;

    joybus_exec(input, output);

    if (output[status_off] & 0xC0u) {
        return false;
    }

    memcpy(rx, &output[rx_off], rx_len);
    return true;
}

bool u2n64_ota_probe_port(int port, u2n64_adapter_info_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->port = port;

    uint8_t tx[1] = { U2N64_CMD_GET_INFO };
    uint8_t rx[20] = { 0 };

    /* Retry once in case a previous VI Joybus poll collided */
    for (int attempt = 0; attempt < 2; attempt++) {
        if (ota_joybus_xfer(port, tx, sizeof(tx), rx, sizeof(rx))) {
            if (u2n64_ota_parse_info(port, rx, out)) {
                return true;
            }
        }
    }
    return false;
}

int u2n64_ota_probe_all(u2n64_adapter_info_t out[U2N64_OTA_PORT_COUNT])
{
    int found = 0;
    for (int p = 0; p < U2N64_OTA_PORT_COUNT; p++) {
        if (u2n64_ota_probe_port(p, &out[p])) {
            found++;
        }
    }
    return found;
}

static bool ota_poll_status(int port, u2n64_ota_poll_t *out)
{
    uint8_t tx[1] = { U2N64_CMD_STATUS };
    uint8_t rx[6] = { 0 };
    if (!ota_joybus_xfer(port, tx, sizeof(tx), rx, sizeof(rx))) {
        return false;
    }
    return u2n64_ota_parse_status(rx, out);
}

static bool ota_wait_not_busy(int port, uint32_t timeout_ms, u2n64_ota_poll_t *out,
                              char *err_buf, size_t err_size)
{
    uint32_t elapsed = 0;
    while (elapsed <= timeout_ms) {
        u2n64_ota_poll_t st;
        if (ota_poll_status(port, &st)) {
            if (st.state != U2N64_STATE_BUSY_FLUSH && st.state != U2N64_STATE_BUSY_COMMIT) {
                if (out) {
                    *out = st;
                }
                return true;
            }
        }
        /* During 4 KB flash erase/program the adapter disables IRQs for ~40-80 ms,
         * so Joybus timeouts here are expected until the sector flush finishes. */
        wait_ms(10);
        elapsed += 10;
    }
    set_err(err_buf, err_size, "Timed out waiting for adapter flash");
    return false;
}

bool u2n64_ota_inspect_file(const char *path, uint32_t max_size,
                            u2n64_ota_image_info_t *out, char *err_buf, size_t err_size)
{
    set_err(err_buf, err_size, NULL);
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!path || path[0] == '\0' || !out) {
        set_err(err_buf, err_size, "Invalid file path");
        return false;
    }

    if (max_size == 0 || max_size > U2N64_OTA_MAX_IMAGE_SIZE) {
        max_size = U2N64_OTA_MAX_IMAGE_SIZE;
    }

    romfs_file file;
    char api_path[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_api_path(path, api_path, sizeof(api_path));
    if (romfs_open_path(api_path, &file, NULL) != ROMFS_NOERR) {
        set_err(err_buf, err_size, "Cannot open firmware .bin file");
        return false;
    }

    uint32_t size = file.entry.size;
    if (size < U2N64_OTA_MIN_IMAGE_SIZE || size > max_size) {
        romfs_close_file(&file);
        snprintf(err_buf, err_size, "Bad size %lu B (512..%lu)",
                 (unsigned long)size, (unsigned long)max_size);
        return false;
    }

    uint32_t crc = 0xFFFFFFFFu;
    uint32_t total = 0;
    bool header_checked = false;

    while (total < size) {
        uint32_t chunk = size - total;
        if (chunk > sizeof(ota_sector_buf)) {
            chunk = sizeof(ota_sector_buf);
        }
        uint32_t rd = romfs_read_file(ota_sector_buf, chunk, &file);
        if (rd != chunk) {
            romfs_close_file(&file);
            set_err(err_buf, err_size, "Failed reading firmware file");
            return false;
        }
        if (!header_checked) {
            uint8_t hdr_st = u2n64_ota_validate_header(ota_sector_buf, size, max_size);
            if (hdr_st != U2N64_OK) {
                romfs_close_file(&file);
                set_err(err_buf, err_size, u2n64_ota_status_str(hdr_st));
                return false;
            }
            header_checked = true;
        }
        crc = u2n64_ota_crc32_update(crc, ota_sector_buf, rd);
        total += rd;
    }

    romfs_close_file(&file);
    out->size = size;
    out->crc32 = crc ^ 0xFFFFFFFFu;
    return true;
}

bool u2n64_ota_flash_file(int port, const char *path, const u2n64_ota_image_info_t *img,
                          u2n64_ota_progress_cb_t cb, void *user_data,
                          u2n64_adapter_info_t *after_info,
                          bool *cancelled_out, char *err_buf, size_t err_size)
{
    set_err(err_buf, err_size, NULL);
    if (cancelled_out) {
        *cancelled_out = false;
    }
    if (after_info) {
        memset(after_info, 0, sizeof(*after_info));
    }
    if (!path || !img || img->size < U2N64_OTA_MIN_IMAGE_SIZE) {
        set_err(err_buf, err_size, "Invalid OTA parameters");
        return false;
    }

    syslog(LOG_INFO, "ota: starting port=%d file=%s size=%lu crc=%08lX",
           port + 1, path, (unsigned long)img->size, (unsigned long)img->crc32);

    if (cb && !cb("Starting OTA session...", path, 0, true, user_data)) {
        if (cancelled_out) {
            *cancelled_out = true;
        }
        return false;
    }

    /* Step 1: Send 0xE1 OTA_BEGIN */
    uint8_t begin_tx[14];
    uint8_t ack_rx[2];
    u2n64_ota_build_begin(begin_tx, img->size, img->crc32);

    bool begin_ok = false;
    for (int attempt = 0; attempt < 10; attempt++) {
        uint8_t status = 0xFF;
        if (ota_joybus_xfer(port, begin_tx, sizeof(begin_tx), ack_rx, sizeof(ack_rx)) &&
                u2n64_ota_parse_ack(ack_rx, &status)) {
            if (status == U2N64_OK) {
                begin_ok = true;
                break;
            }
            if (status == U2N64_ERR_BUSY) {
                if (!ota_wait_not_busy(port, 2500, NULL, err_buf, err_size)) {
                    return false;
                }
                continue;
            }
            if (status != U2N64_ERR_CRC) {
                snprintf(err_buf, err_size, "OTA_BEGIN: %s", u2n64_ota_status_str(status));
                return false;
            }
        }
        wait_ms(10);
    }
    if (!begin_ok) {
        set_err(err_buf, err_size, "Adapter did not accept OTA_BEGIN");
        return false;
    }

    /* Step 2: Stream 32-byte chunks from ROMFS in 4 KB sector batches */
    romfs_file file;
    char api_path[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_api_path(path, api_path, sizeof(api_path));
    if (romfs_open_path(api_path, &file, NULL) != ROMFS_NOERR) {
        set_err(err_buf, err_size, "Cannot reopen firmware file");
        return false;
    }

    uint16_t total_blocks = (uint16_t)((img->size + U2N64_OTA_CHUNK_SIZE - 1u) / U2N64_OTA_CHUNK_SIZE);
    uint32_t sector_base = 0;
    uint32_t sector_len = 0;
    int last_pct = -1;

    for (uint16_t blk = 0; blk < total_blocks; blk++) {
        uint32_t byte_off = (uint32_t)blk * U2N64_OTA_CHUNK_SIZE;
        if (blk == 0 || byte_off >= sector_base + sector_len) {
            sector_base = byte_off;
            uint32_t rem = img->size - sector_base;
            sector_len = (rem > U2N64_OTA_SECTOR_SIZE) ? U2N64_OTA_SECTOR_SIZE : rem;
            uint32_t rd = romfs_read_file(ota_sector_buf, sector_len, &file);
            if (rd != sector_len) {
                romfs_close_file(&file);
                set_err(err_buf, err_size, "Short read from ROMFS");
                return false;
            }
        }

        uint32_t in_sec = byte_off - sector_base;
        uint32_t chunk_len = sector_len - in_sec;
        if (chunk_len > U2N64_OTA_CHUNK_SIZE) {
            chunk_len = U2N64_OTA_CHUNK_SIZE;
        }

        uint8_t wr_tx[36];
        u2n64_ota_build_write(wr_tx, blk, &ota_sector_buf[in_sec], chunk_len);

        bool chunk_ok = false;
        for (int attempt = 0; attempt < 12; attempt++) {
            uint8_t status = 0xFF;
            if (ota_joybus_xfer(port, wr_tx, sizeof(wr_tx), ack_rx, sizeof(ack_rx)) &&
                    u2n64_ota_parse_ack(ack_rx, &status)) {
                if (status == U2N64_OK) {
                    chunk_ok = true;
                    break;
                }
                if (status != U2N64_ERR_BUSY && status != U2N64_ERR_CRC) {
                    romfs_close_file(&file);
                    snprintf(err_buf, err_size, "Block %u: %s",
                             (unsigned)blk, u2n64_ota_status_str(status));
                    return false;
                }
            }
            wait_ms(8);
            u2n64_ota_poll_t pst;
            if (!ota_wait_not_busy(port, 2500, &pst, err_buf, err_size)) {
                romfs_close_file(&file);
                return false;
            }
            if (pst.state == U2N64_STATE_ERROR) {
                romfs_close_file(&file);
                snprintf(err_buf, err_size, "Adapter error: %s",
                         u2n64_ota_status_str(pst.last_error));
                return false;
            }
        }

        if (!chunk_ok) {
            romfs_close_file(&file);
            snprintf(err_buf, err_size, "Block %u transfer failed", (unsigned)blk);
            return false;
        }

        bool is_sector_end = (((uint32_t)blk + 1u) % (U2N64_OTA_SECTOR_SIZE / U2N64_OTA_CHUNK_SIZE)) == 0u;
        bool is_last = ((uint16_t)(blk + 1u) == total_blocks);

        if (is_sector_end || is_last) {
            u2n64_ota_poll_t pst;
            if (!ota_wait_not_busy(port, 3000, &pst, err_buf, err_size)) {
                romfs_close_file(&file);
                return false;
            }
            if (pst.state == U2N64_STATE_ERROR) {
                romfs_close_file(&file);
                snprintf(err_buf, err_size, "Validation failed: %s",
                         u2n64_ota_status_str(pst.last_error));
                return false;
            }
            if (is_last && pst.state != U2N64_STATE_READY_COMMIT) {
                romfs_close_file(&file);
                snprintf(err_buf, err_size, "Unexpected state %u after upload",
                         (unsigned)pst.state);
                return false;
            }
        }

        int pct = (int)(((uint32_t)(blk + 1u) * 95u) / total_blocks);
        if (cb && (pct != last_pct || is_sector_end || is_last)) {
            last_pct = pct;
            char detail[48];
            snprintf(detail, sizeof(detail), "Port %d: %lu / %lu KB",
                     port + 1,
                     (unsigned long)((byte_off + chunk_len + 1023u) / 1024u),
                     (unsigned long)((img->size + 1023u) / 1024u));
            if (!cb("Uploading firmware...", detail, pct, true, user_data)) {
                romfs_close_file(&file);
                if (cancelled_out) {
                    *cancelled_out = true;
                }
                syslog(LOG_INFO, "ota: cancelled by user at block %u/%u",
                       (unsigned)blk, (unsigned)total_blocks);
                return false;
            }
        }
    }

    romfs_close_file(&file);

    /* Step 3: Double-check staging ready and send 0xE4 OTA_COMMIT */
    u2n64_ota_poll_t ready_st;
    if (!ota_wait_not_busy(port, 3000, &ready_st, err_buf, err_size)) {
        return false;
    }
    if (ready_st.state != U2N64_STATE_READY_COMMIT) {
        if (ready_st.state == U2N64_STATE_ERROR) {
            snprintf(err_buf, err_size, "Staging check: %s",
                     u2n64_ota_status_str(ready_st.last_error));
        } else {
            snprintf(err_buf, err_size, "Adapter not ready (state %u)",
                     (unsigned)ready_st.state);
        }
        return false;
    }

    if (cb) {
        cb("Committing firmware...", "Do NOT power off console!", 96, false, user_data);
    }

    uint8_t commit_tx[10];
    u2n64_ota_build_commit(commit_tx, img->crc32);
    bool commit_ok = false;
    for (int attempt = 0; attempt < 6; attempt++) {
        uint8_t status = 0xFF;
        if (ota_joybus_xfer(port, commit_tx, sizeof(commit_tx), ack_rx, sizeof(ack_rx)) &&
                u2n64_ota_parse_ack(ack_rx, &status)) {
            if (status == U2N64_OK) {
                commit_ok = true;
                break;
            }
            if (status != U2N64_ERR_CRC && status != U2N64_ERR_BUSY) {
                snprintf(err_buf, err_size, "OTA_COMMIT: %s", u2n64_ota_status_str(status));
                return false;
            }
        }
        wait_ms(10);
    }
    if (!commit_ok) {
        set_err(err_buf, err_size, "Adapter did not accept OTA_COMMIT");
        return false;
    }

    /* Step 4: Wait for staging->active copy (~0.5-1.5s) and reboot, then re-probe 0xE0 */
    syslog(LOG_INFO, "ota: commit accepted on port %d, waiting for reboot...", port + 1);
    if (cb) {
        cb("Flashing & Rebooting...", "Do NOT power off console!", 98, false, user_data);
    }

    wait_ms(1800);

    u2n64_adapter_info_t new_info;
    memset(&new_info, 0, sizeof(new_info));
    bool back_online = false;
    for (int attempt = 0; attempt < 35; attempt++) {
        if (u2n64_ota_probe_port(port, &new_info)) {
            if (new_info.state != U2N64_STATE_BUSY_COMMIT) {
                back_online = true;
                break;
            }
        }
        wait_ms(100);
    }

    if (!back_online) {
        set_err(err_buf, err_size, "Adapter did not respond after reboot");
        return false;
    }

    if (new_info.state == U2N64_STATE_ERROR) {
        set_err(err_buf, err_size, "Commit failed on adapter (flash error)");
        return false;
    }

    if (cb) {
        cb("OTA Complete!", "New firmware is running.", 100, false, user_data);
    }

    if (after_info) {
        *after_info = new_info;
    }

    char ver_str[32];
    u2n64_ota_format_version(&new_info, ver_str, sizeof(ver_str));
    syslog(LOG_INFO, "ota: port %d updated -> %s", port + 1, ver_str);
    return true;
}

#endif /* !U2N64_OTA_HOST_TEST */
