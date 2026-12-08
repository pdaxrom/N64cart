/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

void n64_rtc_init(void);
void n64_rtc_prepare_reboot(void);
uint32_t n64_rtc_get_epoch(void);
void n64_rtc_set_epoch(uint32_t epoch_sec);
uint8_t n64_rtc_get_status(void);
void n64_rtc_read_block(uint8_t block, uint8_t out[8]);
void n64_rtc_write_block(uint8_t block, const uint8_t in[8]);
