/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>
#include <libdragon.h>

void usb_mgr_init(void);
void usb_mgr_start(void);
void usb_mgr_finish(void);

void usb_mgr_poll_state(void);
bool usb_mgr_is_display_active(void);
bool usb_mgr_splash_drawn(void);
void usb_mgr_draw_splash(display_context_t disp, int scr_width, int scr_height);
void usb_mgr_service_spi(void);

bool usb_mgr_reload_pending(void);
const char *usb_mgr_reload_step(bool *did_reload);
