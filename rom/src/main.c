/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <libdragon.h>
#include <stdbool.h>
#include <stdint.h>

#include "n64cart.h"
#include "syslog.h"
#include "core/config.h"
#include "core/keyboard.h"
#include "core/romfs_mgr.h"
#include "core/rom_loader.h"
#include "core/usb_mgr.h"
#include "ext/shell_utils.h"
#include "screens/screen_autoboot.h"
#include "screens/screen_browser.h"
#include "ui/ui_core.h"
#include "ui/ui_msgbox.h"

static void boot_status_cb(const char *message, void *user_data)
{
    (void)user_data;
    ui_msgbox_status_show("N64CART MANAGER", message);
}

int main(void)
{
    syslog(LOG_INFO, "N64cart manager v%s (fw v%d.%d, " GIT_HASH ") by pdaXrom!",
           MANAGER_VERSION_STR, FIRMWARE_VERSION / 256, FIRMWARE_VERSION % 256);

    usb_mgr_init();
    joypad_init();
    keyboard_init();

    dma_wait();
    /* Reset Domain 2 PI timings in case a previous game left fast SRAM/FlashRAM timings across warm reset */
    *(volatile uint32_t *)0xa4600024 = 0x40;
    *(volatile uint32_t *)0xa4600028 = 0x12;
    *(volatile uint32_t *)0xa460002c = 0x07;
    *(volatile uint32_t *)0xa4600030 = 0x03;

    /* Reset RSP/RDP immediately on startup in case a previous game left RCP active across warm reset */
    reset_rcp();

    io_write(N64CART_LED_CTRL, 0);

    romfs_mgr_detect_flash();
    romfs_mgr_alloc_buffers();

    const struct flash_chip *chip = get_flash_info();
    if (chip) {
        syslog(LOG_INFO, "Flash chip: %s (%d MB)", chip->name, chip->rom_size);
    } else {
        syslog(LOG_ERR, "Unknown flash chip!");
    }
    syslog(LOG_INFO, "N64Cart fw size: %lu", (unsigned long)n64cart_fw_size());

    bool mounted = romfs_mgr_mount();

    /* Load persistent settings before initializing display so resolution & LED take effect immediately */
    config_load();
    if (mounted) {
        romfs_mgr_refresh();
    }
    const manager_config_t *cfg = config_get();
    config_apply_led(cfg->led_r, cfg->led_g, cfg->led_b);

    ui_init(config_effective_hires());

    if (!mounted) {
        ui_msgbox_error("ROMFS Error", "Cannot mount cartridge ROMFS!", NULL);
    }

    /* Flush previous game's SRAM/FlashRAM/EEPROM save before autoboot or USB init */
    rom_loader_flush_warm_save(boot_status_cb, NULL);

    /* On cold boot, run autoboot countdown if configured (before loading wallpaper) */
    screen_autoboot_run();

    /* Start USB device interface after warm-reset save flush completes */
    usb_mgr_start();

    ui_msgbox_status_show("N64CART MANAGER", "Loading background...");
    ui_bg_reload();

    screen_browser_run();
    return 0;
}
