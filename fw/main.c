/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "main.h"

#include <stdio.h>
#include <string.h>

#include "flashrom.h"
#include "hardware/clocks.h"
#include "hardware/flash.h"
#include "hardware/timer.h"
#include "hardware/vreg.h"
#include "hardware/structs/xip_ctrl.h"
#include "n64.h"
#include "n64_pi.h"
#include "pico/multicore.h"
#include "pico/stdio.h"
#include "pico/stdio/driver.h"
#include "pico/stdio_uart.h"
#include "pico/stdlib.h"
#include "romfs/romfs.h"
#include "romfs/romfs_flash.h"
#include "usb/usbd.h"
#include "n64_cic.h"
#include "n64_rtc.h"
#include "n64_si.h"
#if defined(PICO_DEFAULT_LED_PIN) && (PICO_LED_WS2812 == 1)
#include "rgb_led.h"
#endif

static const struct flash_chip flash_chip[] = {
    { 0xc2, 0x201b, 128, 364000, VREG_VOLTAGE_1_20, "MX66L1G45G" },
    { 0xef, 0x4020, 64, 364000, VREG_VOLTAGE_1_20, "W25Q512" },
    { 0xef, 0x4019, 32, 364000, VREG_VOLTAGE_1_20, "W25Q256" },
    { 0xef, 0x4018, 16, 364000, VREG_VOLTAGE_1_20, "W25Q128" },
    { 0xef, 0x4017, 8, 364000, VREG_VOLTAGE_1_20, "W25Q64" },
    { 0xef, 0x4016, 4, 364000, VREG_VOLTAGE_1_20, "W25Q32" },
    { 0xef, 0x4015, 2, 364000, VREG_VOLTAGE_1_20, "W25Q16" },
};

static const struct flash_chip *used_flash_chip;
static bool flash_in_quad_mode = false;

// #define DEBUG_FS 1

uint32_t get_romfs_start_offset(void)
{
    uint32_t fw_binary_size = (uintptr_t) &__flash_binary_end - XIP_BASE;

    return romfs_align_flash_start(fw_binary_size);
}

bool romfs_flash_sector_writable(uint32_t offset)
{
    return used_flash_chip && romfs_flash_sector_in_range(offset, get_romfs_start_offset(),
                                                         used_flash_chip->rom_size * ROMFS_MB);
}

bool romfs_flash_sector_erase(uint32_t offset)
{
#ifdef DEBUG_FS
    printf("%s: offset %08X\n", __func__, offset);
#endif
    return romfs_flash_sector_writable(offset) && flash_erase_sector(offset);
}

bool romfs_flash_sector_write(uint32_t offset, uint8_t *buffer)
{
#ifdef DEBUG_FS
    printf("%s: offset %08X\n", __func__, offset);
#endif
    return buffer && romfs_flash_sector_writable(offset) && flash_write_sector(offset, buffer);
}

bool romfs_flash_sector_read(uint32_t offset, uint8_t *buffer, uint32_t need)
{
#ifdef DEBUG_FS
    printf("%s: offset %08X\n", __func__, offset);
#endif
    if (flash_in_quad_mode) {
        flash_quad_read(offset, buffer, need);
    } else {
        flash_read(offset, buffer, need);
    }

    return true;
}

static void flash_ls()
{
    romfs_file file;
    printf("File list:\n");
    if (romfs_list(&file, true) == ROMFS_NOERR) {
        do {
            printf("%s\t%d\t%0X %4X\n", file.entry.name, file.entry.size, file.entry.attr.names.mode, file.entry.attr.names.type);
        } while (romfs_list(&file, false) == ROMFS_NOERR);
    }
}

static void setup_sysconfig(void)
{
    uint8_t txbuf[4];
    uint8_t rxbuf[4];

    txbuf[0] = 0x9f;

    //    printf("Detect ROM chip\n");

    flash_do_cmd(txbuf, rxbuf, 4);

    //    printf("Flash jedec id %02X %02X %02X\n", rxbuf[1], rxbuf[2], rxbuf[3]);

    uint8_t mf = rxbuf[1];
    uint16_t id = (rxbuf[2] << 8) | rxbuf[3];

    used_flash_chip = NULL;
    for (int i = 0; i < sizeof(flash_chip) / sizeof(struct flash_chip); i++) {
        if (flash_chip[i].mf == mf && flash_chip[i].id == id) {
            vreg_set_voltage(flash_chip[i].voltage);
            if (!set_sys_clock_khz(flash_chip[i].sys_freq, true)) {
                printf("Can't set sys clock %dKHz\n", flash_chip[i].sys_freq);
                vreg_set_voltage(VREG_VOLTAGE_DEFAULT);
            }
            used_flash_chip = &flash_chip[i];
            break;
        }
    }
}

static void show_sysinfo(void)
{
    printf("ROM chip           : %s\n", used_flash_chip->name);
    printf("System frequency   : %d\n", clock_get_hz(clk_sys) / 1000);
    printf("ROM size           : %d MB\n", used_flash_chip->rom_size);
}

const struct flash_chip *get_flash_info(void)
{
    return used_flash_chip;
}

void n64_pi_restart(void)
{
    multicore_reset_core1();
    multicore_launch_core1(n64_pi);
}

#ifdef PICO_DEFAULT_UART
static void n64cart_stdio_out_chars(const char *buf, int len)
{
    if (uart64_ctrl_reg & UART_CTRL_QUIET) {
        return;
    }
    if (stdio_uart.out_chars) {
        stdio_uart.out_chars(buf, len);
    }
}

static void n64cart_stdio_out_flush(void)
{
    if (uart64_ctrl_reg & UART_CTRL_QUIET) {
        return;
    }
    if (stdio_uart.out_flush) {
        stdio_uart.out_flush();
    }
}

static stdio_driver_t n64cart_stdio_uart = {
    .out_chars = n64cart_stdio_out_chars,
    .out_flush = n64cart_stdio_out_flush,
    .in_chars = NULL,
    .crlf_enabled = PICO_STDIO_DEFAULT_CRLF,
};
#endif

int main(void)
{
    for (int i = 0; i <= 27; i++) {
        gpio_init(i);
        gpio_set_dir(i, GPIO_IN);
        gpio_set_pulls(i, false, false);
    }

    gpio_init(N64_CIC_DCLK);
    gpio_init(N64_CIC_DIO);
    gpio_init(N64_COLD_RESET);

    gpio_pull_up(N64_CIC_DCLK);
    gpio_pull_up(N64_CIC_DIO);
    gpio_pull_up(N64_SI_DATA);

#ifndef N64CART_RP2040_PICO
    gpio_init(N64_SI_CLK);
    gpio_init(N64_SI_DATA);

    gpio_init(N64_NMI);

    gpio_init(N64_INT);
    gpio_pull_up(N64_INT);
    gpio_put(N64_INT, 1);
    gpio_set_dir(N64_INT, GPIO_OUT);
#endif

    n64_int_init();

    setup_sysconfig();

    stdio_init_all();

#ifdef PICO_DEFAULT_UART
    stdio_set_driver_enabled(&stdio_uart, false);
    stdio_set_driver_enabled(&n64cart_stdio_uart, true);
    n64_uart_irq_init();
#endif

#if defined(PICO_DEFAULT_LED_PIN)
#if PICO_LED_WS2812 == 1
    init_rgb_led();
#else
    gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
#endif
#endif

    if (used_flash_chip == NULL) {
        printf("Unknown ROM chip, system stopped!\n");
        while (true) {
            tight_loop_contents();
        }
    }
#ifdef DEBUG_INFO
    show_sysinfo();
#endif

    n64_rtc_init();
    usbd_start();

    // disable XIP cache SRAM
    hw_clear_bits(&xip_ctrl_hw->ctrl, XIP_CTRL_EN_BITS);

    flash_quad_gpio_init();

    flash_quad_exit_cont_read_mode();
    flash_spi_mode();
    flash_config();

    cic_init();

    flash_quad_cont_read_mode();
    flash_in_quad_mode = true;

    uint32_t flash_map_size, flash_list_size;

    romfs_get_buffers_sizes(used_flash_chip->rom_size * 1024 * 1024, &flash_map_size, &flash_list_size);

    uint16_t *romfs_flash_map = (uint16_t *) pi_sram;
    uint8_t *romfs_flash_list = &pi_sram[flash_map_size];

    if (!romfs_start(get_romfs_start_offset(), used_flash_chip->rom_size * 1024 * 1024, romfs_flash_map,
                     romfs_flash_list)) {
        printf("Cannot start romfs!\n");
        while (true) {
            tight_loop_contents();
        }
    }

    romfs_file file;
    if (romfs_open_file("n64cart-manager.z64", &file, NULL) == ROMFS_NOERR) {
        romfs_read_map_table(pi_rom_lookup, 16384, &file);
        romfs_close_file(&file);

        backup_rom_lookup();
    } else {
        printf("romfs error: %s\n", romfs_strerror(file.err));
        while (true) {
            tight_loop_contents();
        }
    }

    multicore_launch_core1(n64_pi);

    si_main();

    /* Keep boot banner <= 30 bytes so it fits in the 32-byte UART TX FIFO without stalling CIC startup */
    printf("N64cart %d.%d %s %lums\n", FIRMWARE_VERSION / 256, FIRMWARE_VERSION % 256,
           cic_is_pal() ? "PAL" : "NTSC", (unsigned long)(time_us_64() / 1000ull));

    cic_main();

    return 0;
}
