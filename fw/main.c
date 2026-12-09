/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "main.h"

#include <string.h>

#include "cart_sys.h"
#include "flashrom.h"
#include "hardware/clocks.h"
#include "hardware/flash.h"
#include "hardware/gpio.h"
#include "hardware/vreg.h"
#include "hardware/structs/xip_ctrl.h"
#include "n64.h"
#include "n64_pi.h"
#include "pico/multicore.h"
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
    cart_printf("%s: offset %08X\n", __func__, offset);
#endif
    return romfs_flash_sector_writable(offset) && flash_erase_sector(offset);
}

bool romfs_flash_sector_write(uint32_t offset, uint8_t *buffer)
{
#ifdef DEBUG_FS
    cart_printf("%s: offset %08X\n", __func__, offset);
#endif
    return buffer && romfs_flash_sector_writable(offset) && flash_write_sector(offset, buffer);
}

bool romfs_flash_sector_read(uint32_t offset, uint8_t *buffer, uint32_t need)
{
#ifdef DEBUG_FS
    cart_printf("%s: offset %08X\n", __func__, offset);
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
    cart_printf("File list:\n");
    if (romfs_list(&file, true) == ROMFS_NOERR) {
        do {
            cart_printf("%s\t%d\t%0X %4X\n", file.entry.name, file.entry.size, file.entry.attr.names.mode, file.entry.attr.names.type);
        } while (romfs_list(&file, false) == ROMFS_NOERR);
    }
}

static void setup_sysconfig(void)
{
    uint8_t txbuf[4];
    uint8_t rxbuf[4];

    txbuf[0] = 0x9f;

    //    cart_printf("Detect ROM chip\n");

    flash_do_cmd(txbuf, rxbuf, 4);

    //    cart_printf("Flash jedec id %02X %02X %02X\n", rxbuf[1], rxbuf[2], rxbuf[3]);

    uint8_t mf = rxbuf[1];
    uint16_t id = (rxbuf[2] << 8) | rxbuf[3];

    used_flash_chip = NULL;
    for (int i = 0; i < sizeof(flash_chip) / sizeof(struct flash_chip); i++) {
        if (flash_chip[i].mf == mf && flash_chip[i].id == id) {
            vreg_set_voltage(flash_chip[i].voltage);
            if (!set_sys_clock_khz(flash_chip[i].sys_freq, false)) {
                vreg_set_voltage(VREG_VOLTAGE_DEFAULT);
            }
            used_flash_chip = &flash_chip[i];
            break;
        }
    }
}

static void show_sysinfo(void)
{
    cart_printf("ROM chip           : %s\n", used_flash_chip->name);
    cart_printf("System frequency   : %d\n", clock_get_hz(clk_sys) / 1000);
    cart_printf("ROM size           : %d MB\n", used_flash_chip->rom_size);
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

static bool boot_load_manager_rom(void)
{
    uint32_t rom_size = (uint32_t)used_flash_chip->rom_size * ROMFS_MB;
    uint32_t aligned_start = get_romfs_start_offset();
    uint32_t flash_map_size = 0, flash_list_size = 0;

    romfs_get_buffers_sizes(rom_size, &flash_map_size, &flash_list_size);
    uint32_t sector_limit = rom_size / ROMFS_FLASH_SECTOR;
    if (sector_limit > UINT16_MAX) {
        sector_limit = UINT16_MAX;
    }
    if (flash_map_size == 0 || flash_list_size == 0 || aligned_start > rom_size ||
            flash_list_size > rom_size - aligned_start ||
            flash_map_size > rom_size - aligned_start - flash_list_size) {
        return false;
    }

    uint32_t first_data = (aligned_start + flash_list_size + flash_map_size) / ROMFS_FLASH_SECTOR;
    if (first_data >= sector_limit) {
        return false;
    }

    /* Scan flash_list 64-byte entry at a time, stopping immediately on match */
    romfs_entry entry;
    bool found = false;
    uint32_t total_entries = flash_list_size / sizeof(romfs_entry);
    for (uint32_t i = 0; i < total_entries; i++) {
        flash_quad_read(aligned_start + i * sizeof(romfs_entry), (uint8_t *)&entry, sizeof(entry));
        if (entry.name[0] == ROMFS_EMPTY_ENTRY || entry.name[0] == ROMFS_DELETED_ENTRY) {
            continue;
        }
        if (entry.attr.names.parent != ROMFS_ROOT_DIR_ID || entry.attr.names.type == ROMFS_TYPE_DIR) {
            continue;
        }
        if (strncmp("n64cart-manager.z64", entry.name, ROMFS_MAX_NAME_LEN - 1) == 0) {
            found = true;
            break;
        }
    }

    if (!found || entry.size == 0) {
        return false;
    }

    uint32_t num_sectors = (entry.size + ROMFS_FLASH_SECTOR - 1u) / ROMFS_FLASH_SECTOR;
    if (num_sectors > 16384u) {
        return false;
    }

    memset(pi_rom_lookup, 0, 16384u * sizeof(uint16_t));

    /* Follow the file's sector chain via a 256-byte (128-entry) cached window of flash_map */
    uint32_t map_base = aligned_start + flash_list_size;
    uint16_t map_win[128] __attribute__((aligned(4)));
    uint32_t cached_win = UINT32_MAX;
    uint32_t sector = entry.start;

    for (uint32_t i = 0; i < num_sectors; i++) {
        if (sector < first_data || sector >= sector_limit) {
            return false;
        }
        pi_rom_lookup[i] = (uint16_t)sector;

        uint32_t win = sector >> 7;
        if (win != cached_win) {
            uint32_t win_off = win * sizeof(map_win);
            uint32_t win_len = sizeof(map_win);
            if (win_off >= flash_map_size) {
                return false;
            }
            if (win_len > flash_map_size - win_off) {
                win_len = flash_map_size - win_off;
            }
            flash_quad_read(map_base + win_off, (uint8_t *)map_win, win_len);
            cached_win = win;
        }

        uint32_t next = map_win[sector & 127u];
        if (i + 1u == num_sectors) {
            if (next != sector) {
                return false;
            }
        } else {
            if (next == sector || next < first_data || next >= sector_limit) {
                return false;
            }
        }
        sector = next;
    }

    backup_rom_lookup();
    return true;
}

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

    setup_sysconfig();

    cart_uart_init(115200);
    n64_uart_irq_init();

#if defined(PICO_DEFAULT_LED_PIN)
#if PICO_LED_WS2812 == 1
    init_rgb_led();
#else
    gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
#endif
#endif

    if (used_flash_chip == NULL) {
        cart_puts("Unknown ROM chip, system stopped!\n");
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

    if (!boot_load_manager_rom()) {
        cart_puts("Cannot load n64cart-manager.z64!\n");
        while (true) {
            tight_loop_contents();
        }
    }

    multicore_launch_core1(n64_pi);

    si_main();

    /* Non-blocking push into 32-byte UART TX FIFO (<= 30 bytes) */
    cart_printf("N64cart %d.%d %s %luus\n", FIRMWARE_VERSION / 256, FIRMWARE_VERSION % 256,
                cic_is_pal() ? "PAL" : "NTSC", (unsigned long)cart_time_us_32());

    cic_main();

    return 0;
}
