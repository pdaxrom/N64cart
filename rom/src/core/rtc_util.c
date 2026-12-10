/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <stdio.h>

#include "n64cart.h"
#include "core/rtc_util.h"

int rtc_days_in_month(int year, int month)
{
    static const int days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

    if (month < 1 || month > 12) {
        return 31;
    }
    if (month == 2 && ((year % 4 == 0 && year % 100 != 0) || (year % 400 == 0))) {
        return 29;
    }
    return days[month - 1];
}

void rtc_epoch_to_tm(uint32_t epoch, rtc_tm_t *tm)
{
    uint32_t days = epoch / 86400;
    uint32_t rem = epoch - days * 86400;
    tm->hour = (int)(rem / 3600);
    rem -= (uint32_t)tm->hour * 3600;
    tm->min = (int)(rem / 60);
    tm->sec = (int)(rem - (uint32_t)tm->min * 60);

    int32_t z = (int32_t)days + 719468;
    int32_t era = (z >= 0 ? z : z - 146096) / 146097;
    uint32_t doe = (uint32_t)(z - era * 146097);
    uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int32_t y = (int32_t)yoe + era * 400;
    uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    uint32_t mp = (5 * doy + 2) / 153;
    uint32_t d = doy - (153 * mp + 2) / 5 + 1;
    uint32_t m = mp + (mp < 10 ? 3 : (uint32_t)-9);
    if (m <= 2) {
        y++;
    }

    tm->year = (int)y;
    tm->month = (int)m;
    tm->day = (int)d;
}

uint32_t rtc_tm_to_epoch(const rtc_tm_t *tm)
{
    int32_t y = tm->year - (tm->month <= 2 ? 1 : 0);
    int32_t era = (y >= 0 ? y : y - 399) / 400;
    uint32_t yoe = (uint32_t)(y - era * 400);
    uint32_t doy = (153 * (uint32_t)(tm->month + (tm->month > 2 ? -3 : 9)) + 2) / 5 + (uint32_t)tm->day - 1;
    uint32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int32_t days = era * 146097 + (int32_t)doe - 719468;
    if (days < 0) {
        days = 0;
    }
    return (uint32_t)days * 86400 + (uint32_t)tm->hour * 3600 + (uint32_t)tm->min * 60 + (uint32_t)tm->sec;
}

void rtc_get_tm(rtc_tm_t *tm)
{
    rtc_epoch_to_tm(n64cart_rtc_get(), tm);
}

void rtc_set_tm(const rtc_tm_t *tm)
{
    n64cart_rtc_set(rtc_tm_to_epoch(tm));
}

void rtc_format_short(const rtc_tm_t *tm, char *buf, size_t size)
{
    snprintf(buf, size, "%04d-%02d-%02d %02d:%02d",
             tm->year, tm->month, tm->day, tm->hour, tm->min);
}

void rtc_format_full(const rtc_tm_t *tm, char *buf, size_t size)
{
    snprintf(buf, size, "%04d-%02d-%02d %02d:%02d:%02d",
             tm->year, tm->month, tm->day, tm->hour, tm->min, tm->sec);
}
