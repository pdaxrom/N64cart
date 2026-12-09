/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "n64_rtc.h"

#include <string.h>

#include "cart_sys.h"
#include "hardware/watchdog.h"

#define RTC_DEFAULT_EPOCH 946684800u /* 2000-01-01 00:00:00 */
#define RTC_MIN_EPOCH     631152000u /* 1990-01-01 00:00:00 */
#define RTC_MAX_EPOCH     4102444799u /* 2099-12-31 23:59:59 */
#define RTC_SCRATCH_MAGIC 0x52544331u /* "RTC1" */
#define RTC_REBOOT_COMP_US 150000ull

static uint32_t rtc_base_sec = RTC_DEFAULT_EPOCH;
static uint64_t rtc_base_us = 0;
static uint8_t rtc_ctrl_lo = 0;
static uint8_t rtc_ctrl_hi = 0;
static uint8_t rtc_nvram[8];

static uint32_t rtc_cached_sec = 0xffffffffu;
static uint8_t rtc_cached_bcd[8];

static inline uint8_t to_bcd(uint32_t val)
{
    uint32_t tens = val / 10u;
    uint32_t ones = val - tens * 10u;
    return (uint8_t)((tens << 4) | ones);
}

static inline uint32_t from_bcd(uint8_t bcd)
{
    return (uint32_t)((bcd >> 4) * 10u + (bcd & 0x0fu));
}

static uint32_t current_epoch_locked(void)
{
    if (rtc_ctrl_hi & 0x04u) {
        return rtc_base_sec;
    }

    uint64_t now_us = cart_time_us_64();
    while (now_us >= rtc_base_us && (now_us - rtc_base_us) >= 1000000ull) {
        uint64_t diff = now_us - rtc_base_us;
        if (diff < 0x100000000ull) {
            uint32_t secs = (uint32_t)diff / 1000000u;
            rtc_base_sec += secs;
            rtc_base_us += (uint64_t)secs * 1000000ull;
            break;
        }
        rtc_base_sec += 4000u;
        rtc_base_us += 4000000000ull;
    }
    return rtc_base_sec;
}

static void epoch_to_bcd(uint32_t epoch, uint8_t out[8])
{
    uint32_t days = epoch / 86400u;
    uint32_t rem = epoch - days * 86400u;
    uint32_t hour = rem / 3600u;
    rem -= hour * 3600u;
    uint32_t min = rem / 60u;
    uint32_t sec = rem - min * 60u;
    uint32_t wday = (days + 4u) % 7u; /* 1970-01-01 was Thursday (4) */

    int32_t z = (int32_t)days + 719468;
    int32_t era = (z >= 0 ? z : z - 146096) / 146097;
    uint32_t doe = (uint32_t)(z - era * 146097);
    uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    int32_t y = (int32_t)yoe + era * 400;
    uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    uint32_t mp = (5u * doy + 2u) / 153u;
    uint32_t d = doy - (153u * mp + 2u) / 5u + 1u;
    uint32_t m = mp + (mp < 10u ? 3u : (uint32_t)-9);
    if (m <= 2u) {
        y++;
    }

    uint32_t century = (y >= 1900) ? (uint32_t)((y / 100) - 19) : 0u;
    uint32_t year_lo = (y >= 0) ? (uint32_t)(y % 100) : 0u;

    out[0] = to_bcd(sec);
    out[1] = to_bcd(min);
    out[2] = (uint8_t)(to_bcd(hour) | 0x80u); /* 24-hour mode */
    out[3] = to_bcd(d);
    out[4] = (uint8_t)wday;
    out[5] = to_bcd(m);
    out[6] = to_bcd(year_lo);
    out[7] = to_bcd(century);
}

static uint32_t bcd_to_epoch(const uint8_t in[8])
{
    uint32_t sec = from_bcd(in[0] & 0x7fu);
    uint32_t min = from_bcd(in[1] & 0x7fu);
    uint32_t hour = from_bcd(in[2] & 0x3fu);
    uint32_t d = from_bcd(in[3] & 0x3fu);
    uint32_t m = from_bcd(in[5] & 0x1fu);
    uint32_t year_lo = from_bcd(in[6]);
    uint32_t century = from_bcd(in[7]);
    int32_t y = 1900 + (int32_t)century * 100 + (int32_t)year_lo;

    if (sec > 59u) {
        sec = 59u;
    }
    if (min > 59u) {
        min = 59u;
    }
    if (hour > 23u) {
        hour = 23u;
    }
    if (m < 1u || m > 12u) {
        m = 1u;
    }
    if (d < 1u || d > 31u) {
        d = 1u;
    }
    if (y < 1970) {
        y = 1970;
    } else if (y > 2105) {
        y = 2105;
    }

    int32_t y2 = y - (m <= 2u ? 1 : 0);
    int32_t era = (y2 >= 0 ? y2 : y2 - 399) / 400;
    uint32_t yoe = (uint32_t)(y2 - era * 400);
    uint32_t doy = (153u * (m + (m > 2u ? (uint32_t)-3 : 9u)) + 2u) / 5u + d - 1u;
    uint32_t doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    int32_t days = era * 146097 + (int32_t)doe - 719468;
    if (days < 0) {
        days = 0;
    }

    return (uint32_t)days * 86400u + hour * 3600u + min * 60u + sec;
}

static uint32_t rtc_scratch_tag(uint32_t epoch, uint32_t nv0, uint32_t nv1, uint8_t ctrl)
{
    uint32_t h = RTC_SCRATCH_MAGIC;
    h ^= epoch;
    h *= 0x01000193u;
    h ^= nv0;
    h *= 0x01000193u;
    h ^= nv1;
    h *= 0x01000193u;
    h ^= (uint32_t)ctrl;
    h *= 0x01000193u;
    return (h & 0xffffff00u) | (uint32_t)ctrl;
}

static void rtc_save_scratch_locked(uint32_t epoch)
{
    uint32_t nv0, nv1;
    memcpy(&nv0, rtc_nvram, 4);
    memcpy(&nv1, rtc_nvram + 4, 4);
    uint8_t ctrl = (uint8_t)((rtc_ctrl_lo & 0x03u) | (rtc_ctrl_hi & 0x04u));

    watchdog_hw->scratch[0] = epoch;
    watchdog_hw->scratch[2] = nv0;
    watchdog_hw->scratch[3] = nv1;
    watchdog_hw->scratch[1] = rtc_scratch_tag(epoch, nv0, nv1, ctrl);
}

void n64_rtc_init(void)
{
    uint32_t irq_state = cart_spin_lock(CART_SPINLOCK_N64_RTC);
    rtc_base_sec = RTC_DEFAULT_EPOCH;
    rtc_base_us = cart_time_us_64();
    rtc_ctrl_lo = 0;
    rtc_ctrl_hi = 0;
    memset(rtc_nvram, 0, sizeof(rtc_nvram));
    rtc_cached_sec = 0xffffffffu;

    if (watchdog_caused_reboot()) {
        uint32_t s0 = watchdog_hw->scratch[0];
        uint32_t s1 = watchdog_hw->scratch[1];
        uint32_t s2 = watchdog_hw->scratch[2];
        uint32_t s3 = watchdog_hw->scratch[3];
        uint8_t ctrl = (uint8_t)(s1 & 0x07u);

        if (s0 >= RTC_MIN_EPOCH && s0 <= RTC_MAX_EPOCH &&
                s1 == rtc_scratch_tag(s0, s2, s3, ctrl)) {
            rtc_base_sec = s0;
            rtc_ctrl_lo = ctrl & 0x03u;
            rtc_ctrl_hi = ctrl & 0x04u;
            memcpy(rtc_nvram, &s2, 4);
            memcpy(rtc_nvram + 4, &s3, 4);
        }
    }
    cart_spin_unlock(CART_SPINLOCK_N64_RTC, irq_state);
}

void n64_rtc_prepare_reboot(void)
{
    uint32_t irq_state = cart_spin_lock(CART_SPINLOCK_N64_RTC);
    uint32_t epoch = current_epoch_locked();
    if (!(rtc_ctrl_hi & 0x04u)) {
        uint64_t now_us = cart_time_us_64();
        if (now_us >= rtc_base_us && (now_us - rtc_base_us) + RTC_REBOOT_COMP_US >= 1000000ull) {
            if (epoch < RTC_MAX_EPOCH) {
                epoch++;
            }
        }
    }
    rtc_save_scratch_locked(epoch);
    cart_spin_unlock(CART_SPINLOCK_N64_RTC, irq_state);
}

uint32_t n64_rtc_get_epoch(void)
{
    uint32_t irq_state = cart_spin_lock(CART_SPINLOCK_N64_RTC);
    uint32_t epoch = current_epoch_locked();
    cart_spin_unlock(CART_SPINLOCK_N64_RTC, irq_state);
    return epoch;
}

void n64_rtc_set_epoch(uint32_t epoch_sec)
{
    if (epoch_sec < RTC_MIN_EPOCH) {
        epoch_sec = RTC_DEFAULT_EPOCH;
    } else if (epoch_sec > RTC_MAX_EPOCH) {
        epoch_sec = RTC_MAX_EPOCH;
    }

    uint32_t irq_state = cart_spin_lock(CART_SPINLOCK_N64_RTC);
    rtc_base_sec = epoch_sec;
    rtc_base_us = cart_time_us_64();
    rtc_ctrl_lo = 0;
    rtc_ctrl_hi = 0;
    rtc_save_scratch_locked(epoch_sec);
    cart_spin_unlock(CART_SPINLOCK_N64_RTC, irq_state);
}

uint8_t n64_rtc_get_status(void)
{
    uint32_t irq_state = cart_spin_lock(CART_SPINLOCK_N64_RTC);
    uint8_t st = (rtc_ctrl_hi & 0x04u) ? 0x80u : 0x00u;
    cart_spin_unlock(CART_SPINLOCK_N64_RTC, irq_state);
    return st;
}

void n64_rtc_read_block(uint8_t block, uint8_t out[8])
{
    memset(out, 0, 8);

    if (block == 0) {
        uint32_t irq_state = cart_spin_lock(CART_SPINLOCK_N64_RTC);
        out[0] = rtc_ctrl_lo;
        out[1] = rtc_ctrl_hi;
        cart_spin_unlock(CART_SPINLOCK_N64_RTC, irq_state);
    } else if (block == 1) {
        uint32_t irq_state = cart_spin_lock(CART_SPINLOCK_N64_RTC);
        memcpy(out, rtc_nvram, 8);
        cart_spin_unlock(CART_SPINLOCK_N64_RTC, irq_state);
    } else if (block == 2) {
        uint32_t epoch = n64_rtc_get_epoch();
        if (epoch != rtc_cached_sec) {
            epoch_to_bcd(epoch, rtc_cached_bcd);
            rtc_cached_sec = epoch;
        }
        memcpy(out, rtc_cached_bcd, 8);
    }
}

void n64_rtc_write_block(uint8_t block, const uint8_t in[8])
{
    if (block == 0) {
        uint32_t irq_state = cart_spin_lock(CART_SPINLOCK_N64_RTC);
        bool was_stopped = (rtc_ctrl_hi & 0x04u) != 0;
        bool now_stopped = (in[1] & 0x04u) != 0;
        if (!was_stopped && now_stopped) {
            rtc_base_sec = current_epoch_locked();
        } else if (was_stopped && !now_stopped) {
            rtc_base_us = cart_time_us_64();
        }
        rtc_ctrl_lo = in[0] & 0x03u;
        rtc_ctrl_hi = in[1] & 0x04u;
        cart_spin_unlock(CART_SPINLOCK_N64_RTC, irq_state);
    } else if (block == 1) {
        uint32_t irq_state = cart_spin_lock(CART_SPINLOCK_N64_RTC);
        if (!(rtc_ctrl_lo & 0x01u)) {
            memcpy(rtc_nvram, in, 8);
        }
        cart_spin_unlock(CART_SPINLOCK_N64_RTC, irq_state);
    } else if (block == 2) {
        uint32_t epoch = bcd_to_epoch(in);
        uint32_t irq_state = cart_spin_lock(CART_SPINLOCK_N64_RTC);
        if (!(rtc_ctrl_lo & 0x02u)) {
            rtc_base_sec = epoch;
            rtc_base_us = cart_time_us_64();
        }
        cart_spin_unlock(CART_SPINLOCK_N64_RTC, irq_state);
    }
}
