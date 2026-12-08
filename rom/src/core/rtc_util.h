/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct {
    int year;
    int month;
    int day;
    int hour;
    int min;
    int sec;
} rtc_tm_t;

int rtc_days_in_month(int year, int month);
void rtc_epoch_to_tm(uint32_t epoch, rtc_tm_t *tm);
uint32_t rtc_tm_to_epoch(const rtc_tm_t *tm);

void rtc_get_tm(rtc_tm_t *tm);
void rtc_set_tm(const rtc_tm_t *tm);

void rtc_format_short(const rtc_tm_t *tm, char *buf, size_t size);
void rtc_format_full(const rtc_tm_t *tm, char *buf, size_t size);
