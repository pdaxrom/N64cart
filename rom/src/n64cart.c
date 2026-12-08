/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <stdint.h>
#include <libdragon.h>
#include "n64cart.h"

#define FLASH_CMD_ERASE_24  0x20
#define FLASH_CMD_WRITE_24  0x02
#define FLASH_CMD_READ_24   0x0b

#define FLASH_CMD_ERASE_32  0x21
#define FLASH_CMD_WRITE_32  0x12
#define FLASH_CMD_READ_32   0x0c

static bool hw_caps_inited = false;
static bool hw_caps_present = false;
static uint32_t hw_caps_cached = 0;

static void ensure_hw_caps(void)
{
    if (hw_caps_inited) {
        return;
    }
    hw_caps_inited = true;
    if (pi_io_read(N64CART_ID) == N64CART_ID_MAGIC) {
        uint32_t c = pi_io_read(N64CART_HW_CAPS);
        if (c != 0xdeadbeefu) {
            hw_caps_cached = c;
            hw_caps_present = true;
        }
    }
}

bool n64cart_has_flash_addr32(void)
{
    ensure_hw_caps();
    if (hw_caps_present) {
        return (hw_caps_cached & N64CART_CAP_FLASH_ADDR32) != 0;
    }
#if defined(DISABLE_FLASH_ADDR_32) && (DISABLE_FLASH_ADDR_32 == 1)
    return false;
#else
    return true;
#endif
}

bool n64cart_has_uart(void)
{
    ensure_hw_caps();
    if (hw_caps_present) {
        return (hw_caps_cached & N64CART_CAP_UART) != 0;
    }
#ifdef DISABLE_UART
    return false;
#else
    return true;
#endif
}

bool n64cart_has_led(void)
{
    ensure_hw_caps();
    if (hw_caps_present) {
        return (hw_caps_cached & N64CART_CAP_LED) != 0;
    }
    return true;
}

bool n64cart_has_rgb_led(void)
{
    ensure_hw_caps();
    if (hw_caps_present) {
        return (hw_caps_cached & N64CART_CAP_RGB_LED) != 0;
    }
#ifdef DISABLE_RGB_LED
    return false;
#else
    return true;
#endif
}

bool n64cart_has_usb(void)
{
    ensure_hw_caps();
    if (hw_caps_present) {
        return (hw_caps_cached & N64CART_CAP_USB) != 0;
    }
    return true;
}

uint8_t n64cart_uart_getc(void)
{
    if (!n64cart_has_uart()) {
        return 0;
    }
    while (!(io_read(N64CART_UART_CTRL) & N64CART_UART_RX_AVAIL)) ;

    return io_read(N64CART_UART_RXTX) & 0xff;
}

void n64cart_uart_putc(uint8_t data)
{
    if (!n64cart_has_uart()) {
        return;
    }
    while (!(io_read(N64CART_UART_CTRL) & N64CART_UART_TX_FREE)) ;

    io_write(N64CART_UART_RXTX, data);
}

void n64cart_uart_puts(char *str)
{
    while (*str) {
        char c = *str++;
        n64cart_uart_putc(c);
        if (c == '\n') {
            n64cart_uart_putc('\r');
        }
    }
}

static void flash_cs_force(bool high)
{
    uint32_t ctrl = pi_io_read(N64CART_SYS_CTRL);
    if (high) {
        ctrl |= N64CART_FLASH_CS_HIGH;
    } else {
        ctrl &= ~N64CART_FLASH_CS_HIGH;
    }
    pi_io_write(N64CART_SYS_CTRL, ctrl);
}

static void flash_put_get(const uint8_t *txbuf, uint8_t *rxbuf, size_t count, size_t rxskip)
{
    size_t tx_remaining = count;
    size_t rx_remaining = count;
    // We may be interrupted -- don't want FIFO to overflow if we're distracted.
    const size_t max_in_flight = 16 - 2;
    while (tx_remaining || rx_remaining || rxskip) {
        uint32_t flags = pi_io_read(N64CART_SSI_SR);
        bool can_put = !!(flags & N64CART_SSI_SR_TFNF_BITS);
        bool can_get = !!(flags & N64CART_SSI_SR_RFNE_BITS);
        if (can_put && tx_remaining && rx_remaining - tx_remaining < max_in_flight) {
            if (txbuf) {
                pi_io_write(N64CART_SSI_DR0, *txbuf++);
            } else {
                pi_io_write(N64CART_SSI_DR0, 0);
            }
            --tx_remaining;
        }
        if (can_get && (rx_remaining || rxskip)) {
            uint8_t rxbyte = pi_io_read(N64CART_SSI_DR0) & 0xff;
            if (rxskip) {
                --rxskip;
            } else {
                if (rxbuf) {
                    *rxbuf++ = rxbyte;
                }
                --rx_remaining;
            }
        }
    }

    flash_cs_force(1);
}

void flash_do_cmd(uint8_t cmd, const uint8_t *txbuf, uint8_t *rxbuf, size_t count)
{
    flash_cs_force(0);
    pi_io_write(N64CART_SSI_DR0, cmd);
    flash_put_get(txbuf, rxbuf, count, 1);
}

void flash_mode(bool mode)
{
    uint32_t ctrl = pi_io_read(N64CART_SYS_CTRL);
    if (mode) {
        ctrl |= N64CART_FLASH_MODE_QUAD;
    } else {
        ctrl &= ~N64CART_FLASH_MODE_QUAD;
    }
    pi_io_write(N64CART_SYS_CTRL, ctrl);
}

static void flash_wait_ready(void)
{
    uint8_t stat;
    do {
        flash_do_cmd(0x05, NULL, &stat, 1);
    } while (stat & 0x1);
}

static inline void flash_put_cmd_addr(uint8_t cmd, uint32_t addr, bool addr32)
{
    flash_cs_force(0);
    pi_io_write(N64CART_SSI_DR0, cmd);
    int addr_bytes = 4;
    if (!addr32) {
        addr <<= 8;
        addr_bytes = 3;
    }
    for (int i = 0; i < addr_bytes; ++i) {
        pi_io_write(N64CART_SSI_DR0, addr >> 24);
        addr <<= 8;
    }
}

bool flash_erase_sector(uint32_t addr)
{
    bool addr32 = n64cart_has_flash_addr32();
    uint8_t cmd = addr32 ? FLASH_CMD_ERASE_32 : FLASH_CMD_ERASE_24;
    size_t cmd_len = addr32 ? 5 : 4;

    flash_do_cmd(0x06, NULL, NULL, 0);

    flash_put_cmd_addr(cmd, addr, addr32);
    flash_put_get(NULL, NULL, 0, cmd_len);

    flash_wait_ready();

    return true;
}

bool flash_write_sector(uint32_t addr, uint8_t *buffer)
{
    bool addr32 = n64cart_has_flash_addr32();
    uint8_t cmd = addr32 ? FLASH_CMD_WRITE_32 : FLASH_CMD_WRITE_24;
    size_t cmd_len = addr32 ? 5 : 4;

    for (int i = 0; i < 4096; i += 256) {
        flash_do_cmd(0x06, NULL, NULL, 0);

        flash_put_cmd_addr(cmd, addr + i, addr32);
        flash_put_get(&buffer[i], NULL, 256, cmd_len);

        flash_wait_ready();
    }

    return true;
}

bool flash_read(uint32_t addr, uint8_t *buffer, uint32_t len)
{
    bool addr32 = n64cart_has_flash_addr32();
    uint8_t cmd = addr32 ? FLASH_CMD_READ_32 : FLASH_CMD_READ_24;
    size_t cmd_len = addr32 ? 5 : 4;

    flash_put_cmd_addr(cmd, addr, addr32);
    pi_io_write(N64CART_SSI_DR0, 0);    // dummy
    flash_put_get(NULL, buffer, len, cmd_len + 1);

    return true;
}

uint8_t flash_read8(uint32_t addr)
{
    uint8_t val;
    flash_read(addr, &val, 1);
    return val;
}

uint16_t flash_read16(uint32_t addr)
{
    uint16_t val;
    uint8_t rxbuf[2];

    flash_read(addr, rxbuf, 2);
    val = *((uint16_t *) rxbuf);

    return val;
}

uint32_t flash_read32(uint32_t addr)
{
    uint32_t val;
    uint8_t rxbuf[4];

    flash_read(addr, rxbuf, 4);
    val = *((uint32_t *) rxbuf);

    return val;
}

uint32_t n64cart_fw_size(void)
{
    return io_read(N64CART_FW_SIZE);
}

uint32_t n64cart_fw_version(void)
{
    uint32_t v = pi_io_read(N64CART_FW_VER);
    if (v == 0xdeadbeefu || v == 0u || v > 0xffffu) {
        return 0;
    }
    return v;
}

uint32_t n64cart_fw_hash(void)
{
    uint32_t h = pi_io_read(N64CART_FW_HASH);
    if (h == 0xdeadbeefu) {
        return 0;
    }
    return h;
}

uint32_t n64cart_id(void)
{
    return pi_io_read(N64CART_ID);
}

bool n64cart_detect(void)
{
    ensure_hw_caps();
    return hw_caps_present;
}

uint32_t n64cart_hw_caps(void)
{
    ensure_hw_caps();
    return hw_caps_present ? hw_caps_cached : 0;
}

const char *n64cart_board_name(uint32_t hw_caps)
{
    switch (hw_caps & N64CART_BOARD_MASK) {
    case N64CART_BOARD_V2:
        return "v2";
    case N64CART_BOARD_V3:
        return "v3";
    case N64CART_BOARD_PICO:
        return "pico";
    case N64CART_BOARD_PICO_LITE:
        return "pico-lite";
    default:
        return "unknown";
    }
}

void n64cart_sram_lock(void)
{
    uint32_t ctrl = io_read(N64CART_SYS_CTRL);
    ctrl &= ~N64CART_SRAM_UNLOCK;
    io_write(N64CART_SYS_CTRL, ctrl);
}

void n64cart_sram_unlock(void)
{
    uint32_t ctrl = io_read(N64CART_SYS_CTRL);
    ctrl |= N64CART_SRAM_UNLOCK;
    io_write(N64CART_SYS_CTRL, ctrl);
}

void n64cart_sram_mode(void)
{
    uint32_t ctrl = io_read(N64CART_SYS_CTRL);
    ctrl &= ~N64CART_FRAM_MODE;
    io_write(N64CART_SYS_CTRL, ctrl);
}

void n64cart_fram_mode(void)
{
    uint32_t ctrl = io_read(N64CART_SYS_CTRL);
    ctrl |= N64CART_FRAM_MODE;
    io_write(N64CART_SYS_CTRL, ctrl);
}

void n64cart_sram_256k(bool enable)
{
    uint32_t ctrl = io_read(N64CART_SYS_CTRL);
    if (enable) {
        ctrl |= N64CART_SRAM_256K;
    } else {
        ctrl &= ~N64CART_SRAM_256K;
    }
    io_write(N64CART_SYS_CTRL, ctrl);
}

void n64cart_eeprom_16kbit(bool enable)
{
    uint32_t ctrl = io_read(N64CART_SYS_CTRL);
    if (enable) {
        ctrl |= N64CART_EEPROM_16KBIT;
    } else {
        ctrl &= ~N64CART_EEPROM_16KBIT;
    }
    io_write(N64CART_SYS_CTRL, ctrl);
}

bool n64cart_is_eeprom_16kbit(void)
{
    return io_read(N64CART_SYS_CTRL) & N64CART_EEPROM_16KBIT;
}

uint32_t n64cart_rtc_get(void)
{
    return pi_io_read(N64CART_RTC);
}

void n64cart_rtc_set(uint32_t epoch_sec)
{
    pi_io_write(N64CART_RTC, epoch_sec);
}
