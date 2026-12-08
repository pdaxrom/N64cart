/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <libdragon.h>
#include <string.h>

#ifdef WITH_USB_ICON_FILE
#include WITH_USB_ICON_FILE
#endif

#include "main.h"
#include "n64cart.h"
#include "syslog.h"
#include "usb/usbd.h"
#include "core/config.h"
#include "core/romfs_mgr.h"
#include "core/usb_mgr.h"

#define USB_ROMFS_RELOAD_DELAY_FRAMES 30
#define USB_DISPLAY_ACTIVITY_HOLD_MS  1000

static volatile int usb_display_mode_request = -1;
static volatile bool usb_display_mode_session = false;
static volatile bool usb_display_activity_active = false;
static volatile uint32_t usb_display_activity_deadline = 0;
static volatile bool usb_romfs_modified = false;
static volatile bool usb_romfs_reload_request = false;
static volatile int usb_romfs_reload_delay = 0;

static bool usb_started = false;
static bool usb_display_mode_active = false;
static bool usb_display_splash_drawn = false;

#ifdef WITH_USB_ICON_FILE
static struct {
    sprite_t sprite;
    uint32_t data[USB_ICON_WIDTH * USB_ICON_HEIGHT];
} usb_icon_sprite_storage;
static bool usb_icon_sprite_ready = false;
#endif

void n64cart_set_usb_display_mode(bool active)
{
    if (active) {
        syslog(LOG_INFO, "USB display mode: SPI session begin");
        usb_display_mode_session = true;
    } else if (usb_display_mode_session) {
        usb_display_mode_session = false;
        if (usb_romfs_modified) {
            syslog(LOG_INFO, "USB display mode: SPI session end, schedule ROMFS reload");
            usb_romfs_modified = false;
            usb_romfs_reload_request = true;
            usb_romfs_reload_delay = USB_ROMFS_RELOAD_DELAY_FRAMES;
        } else {
            syslog(LOG_INFO, "USB display mode: SPI session end, no ROMFS changes");
        }
    }
    usb_display_mode_request = (active || usb_display_activity_active) ? 1 : 0;
}

void n64cart_note_usb_activity(void)
{
    usb_display_activity_active = true;
    usb_display_activity_deadline = TICKS_READ() + TICKS_FROM_MS(USB_DISPLAY_ACTIVITY_HOLD_MS);
    usb_display_mode_request = 1;
}

void n64cart_note_usb_romfs_modified(void)
{
    if (!usb_romfs_modified) {
        syslog(LOG_INFO, "USB ROMFS modified");
    }
    usb_romfs_modified = true;
}

void usb_mgr_init(void)
{
    io_write(N64CART_USBCFG, N64CART_USB_RESET);
    usb_started = false;
    usb_display_mode_active = false;
    usb_display_splash_drawn = false;
}

void usb_mgr_start(void)
{
    if (!usb_started) {
        usbd_start();
        usb_started = true;
    }
}

void usb_mgr_finish(void)
{
    if (usb_started) {
        usbd_finish();
        usb_started = false;
    }
}

void usb_mgr_poll_state(void)
{
    if (usb_display_activity_active && !usb_display_mode_session) {
        if (!TICKS_BEFORE(TICKS_READ(), usb_display_activity_deadline)) {
            usb_display_activity_active = false;
            usb_display_mode_request = 0;
        }
    }

    int request = usb_display_mode_request;
    if (request < 0) {
        return;
    }

    bool active = request != 0;
    usb_display_mode_request = -1;
    if (usb_display_mode_active == active) {
        return;
    }

    syslog(LOG_INFO, "USB display mode: active=%d", active);
    usb_display_mode_active = active;
    usb_display_splash_drawn = false;
}

bool usb_mgr_is_display_active(void)
{
    return usb_display_mode_active;
}

bool usb_mgr_splash_drawn(void)
{
    return usb_display_splash_drawn;
}

void usb_mgr_draw_splash(display_context_t disp, int scr_width, int scr_height)
{
    graphics_fill_screen(disp, 0);

#ifdef WITH_USB_ICON_FILE
    if (!usb_icon_sprite_ready) {
        usb_icon_sprite_storage.sprite.width = USB_ICON_WIDTH;
        usb_icon_sprite_storage.sprite.height = USB_ICON_HEIGHT;
        usb_icon_sprite_storage.sprite.flags = FMT_RGBA32;
        usb_icon_sprite_storage.sprite.hslices = 1;
        usb_icon_sprite_storage.sprite.vslices = 1;
        memmove(usb_icon_sprite_storage.data, n64cart_icon_rgba, sizeof(usb_icon_sprite_storage.data));
        usb_icon_sprite_ready = true;
    }

    sprite_t *icon = &usb_icon_sprite_storage.sprite;
    int x = (scr_width - icon->width) / 2;
    int y = (scr_height - icon->height) / 2;
    y &= ~1;
    graphics_draw_sprite(disp, x < 0 ? 0 : x, y < 0 ? 0 : y, icon);
#else
    (void)scr_width;
    (void)scr_height;
#endif

    usb_display_splash_drawn = true;
}

void usb_mgr_service_spi(void)
{
    usbd_complete_pending_spi_mode();
}

bool usb_mgr_reload_pending(void)
{
    return usb_romfs_reload_request && romfs_mgr_is_ready() && usb_started;
}

const char *usb_mgr_reload_step(bool *did_reload)
{
    if (did_reload) {
        *did_reload = false;
    }
    if (!usb_mgr_reload_pending()) {
        return NULL;
    }

    if (usb_romfs_reload_delay > 0) {
        usb_romfs_reload_delay--;
        return "Finishing USB...";
    }

    usb_romfs_reload_request = false;
    romfs_mgr_reload();
    config_load();
    romfs_mgr_refresh();
    if (did_reload) {
        *did_reload = true;
    }
    return "Refreshing ROMFS...";
}
