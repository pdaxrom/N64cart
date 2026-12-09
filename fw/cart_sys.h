/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>

#include "hardware/regs/intctrl.h"
#include "hardware/structs/nvic.h"
#include "hardware/structs/sio.h"
#include "hardware/structs/timer.h"
#include "hardware/structs/uart.h"

/*
 * Static RP2040 hardware resource map (no runtime allocators / claim tables):
 *
 *   Core 0     : boot init, CIC emulator, Core 0 IRQs (USBCTRL, IO_BANK0, UART0)
 *   Core 1     : dedicated N64 PI bus loop (no IRQs enabled)
 *   PIO0 SM0   : N64 PI bus interface
 *   DMA ch0    : WS2812 RGB LED PWM feeder
 *   UART0      : debug console + N64cart UART (0x1FD01000 / 0x1FD01004), 115200 8N1
 *   Spinlock 24: N64_INT / usb64_ctrl_reg / uart64_ctrl_reg arbitration
 *   Spinlock 25: n64_rtc state
 *   Timer      : raw 64-bit microsecond hardware counter (no alarm pool / timer IRQ)
 */

#define CART_DMA_RGB_LED        0u
#define CART_SPINLOCK_N64_INT   24u
#define CART_SPINLOCK_N64_RTC   25u

static inline uint32_t cart_spin_lock(uint32_t lock_num)
{
    uint32_t save;
    __asm__ volatile("mrs %0, primask\ncpsid i" : "=r"(save) :: "memory");
    while (!sio_hw->spinlock[lock_num]) {
        __asm__ volatile("" ::: "memory");
    }
    __asm__ volatile("dmb" ::: "memory");
    return save;
}

static inline void cart_spin_unlock(uint32_t lock_num, uint32_t save)
{
    __asm__ volatile("dmb" ::: "memory");
    sio_hw->spinlock[lock_num] = 1u;
    __asm__ volatile("msr primask, %0" :: "r"(save) : "memory");
}

static inline void cart_irq_clear(uint32_t irq)
{
    nvic_hw->icpr = 1u << irq;
}

static inline void cart_irq_enable(uint32_t irq)
{
    nvic_hw->icpr = 1u << irq;
    nvic_hw->iser = 1u << irq;
}

static inline void cart_irq_disable(uint32_t irq)
{
    nvic_hw->icer = 1u << irq;
}

static inline uint32_t cart_time_us_32(void)
{
    return timer_hw->timerawl;
}

static inline uint64_t cart_time_us_64(void)
{
    uint32_t hi = timer_hw->timerawh;
    uint32_t lo;
    for (;;) {
        lo = timer_hw->timerawl;
        uint32_t next_hi = timer_hw->timerawh;
        if (next_hi == hi) {
            return ((uint64_t)hi << 32) | lo;
        }
        hi = next_hi;
    }
}

void cart_uart_init(uint32_t baudrate);
void cart_putc(char c);
void cart_puts(const char *s);
void cart_printf(const char *fmt, ...);
void __attribute__((noreturn)) cart_panic(const char *fmt, ...);
