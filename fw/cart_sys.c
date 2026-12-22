/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include "cart_sys.h"

#include "hardware/gpio.h"
#include "hardware/uart.h"
#include "main.h"

#ifdef PICO_DEFAULT_UART

#define CART_UART_TX_BUF_MASK   (CART_UART_TX_BUF_SIZE - 1)

static uint8_t uart_tx_buf[CART_UART_TX_BUF_SIZE] __attribute__((section(".heap.uart_tx_buf")));
static volatile uint16_t uart_tx_head = 0;
static volatile uint16_t uart_tx_tail = 0;

static void uart_tx_pump_locked(void)
{
    uart_hw_t *uart = uart_get_hw(UART_ID);
    while (uart_tx_tail != uart_tx_head && !(uart->fr & UART_UARTFR_TXFF_BITS)) {
        uart->dr = uart_tx_buf[uart_tx_tail];
        uart_tx_tail = (uart_tx_tail + 1) & CART_UART_TX_BUF_MASK;
    }
    if (uart_tx_tail == uart_tx_head) {
        hw_clear_bits(&uart->imsc, UART_UARTIMSC_TXIM_BITS);
    } else {
        hw_set_bits(&uart->imsc, UART_UARTIMSC_TXIM_BITS);
    }
}

bool cart_uart_tx_free(void)
{
    uint16_t next = (uart_tx_head + 1) & CART_UART_TX_BUF_MASK;
    return next != uart_tx_tail;
}

void cart_uart_tx_push_nb(uint8_t ch)
{
    uint32_t save = cart_spin_lock(CART_SPINLOCK_UART_TX);
    uart_hw_t *uart = uart_get_hw(UART_ID);
    if (uart_tx_tail == uart_tx_head && !(uart->fr & UART_UARTFR_TXFF_BITS)) {
        uart->dr = ch;
    } else {
        uint16_t next = (uart_tx_head + 1) & CART_UART_TX_BUF_MASK;
        if (next != uart_tx_tail) {
            uart_tx_buf[uart_tx_head] = ch;
            uart_tx_head = next;
            uart_tx_pump_locked();
        }
    }
    cart_spin_unlock(CART_SPINLOCK_UART_TX, save);
}

void cart_uart_tx_irq_drain(void)
{
    uint32_t save = cart_spin_lock(CART_SPINLOCK_UART_TX);
    uart_tx_pump_locked();
    cart_spin_unlock(CART_SPINLOCK_UART_TX, save);
}

void cart_uart_tx_flush(void)
{
    for (;;) {
        uint32_t save = cart_spin_lock(CART_SPINLOCK_UART_TX);
        uart_tx_pump_locked();
        bool empty = (uart_tx_tail == uart_tx_head);
        cart_spin_unlock(CART_SPINLOCK_UART_TX, save);
        if (empty) {
            break;
        }
    }
    uart_hw_t *uart = uart_get_hw(UART_ID);
    while (uart->fr & UART_UARTFR_BUSY_BITS) {
    }
}

static void cart_uart_write_raw(uint8_t ch)
{
    for (;;) {
        uint32_t save = cart_spin_lock(CART_SPINLOCK_UART_TX);
        uart_hw_t *uart = uart_get_hw(UART_ID);
        if (uart_tx_tail == uart_tx_head && !(uart->fr & UART_UARTFR_TXFF_BITS)) {
            uart->dr = ch;
            cart_spin_unlock(CART_SPINLOCK_UART_TX, save);
            return;
        }
        uart_tx_pump_locked();
        uint16_t next = (uart_tx_head + 1) & CART_UART_TX_BUF_MASK;
        if (next != uart_tx_tail) {
            uart_tx_buf[uart_tx_head] = ch;
            uart_tx_head = next;
            uart_tx_pump_locked();
            cart_spin_unlock(CART_SPINLOCK_UART_TX, save);
            return;
        }
        cart_spin_unlock(CART_SPINLOCK_UART_TX, save);
    }
}

void cart_uart_init(uint32_t baudrate)
{
    uart_tx_head = 0;
    uart_tx_tail = 0;
#ifdef PICO_DEFAULT_UART_TX_PIN
    gpio_set_function(PICO_DEFAULT_UART_TX_PIN, GPIO_FUNC_UART);
#endif
#ifdef PICO_DEFAULT_UART_RX_PIN
    gpio_set_function(PICO_DEFAULT_UART_RX_PIN, GPIO_FUNC_UART);
    gpio_pull_up(PICO_DEFAULT_UART_RX_PIN);
#endif
    uart_init(UART_ID, baudrate);
    uart_set_translate_crlf(UART_ID, false);
}

void cart_putc(char c)
{
    if (uart64_ctrl_reg & UART_CTRL_QUIET) {
        return;
    }
    if (c == '\n') {
        cart_uart_write_raw('\r');
    }
    cart_uart_write_raw((uint8_t)c);
}

void cart_puts(const char *s)
{
    if ((uart64_ctrl_reg & UART_CTRL_QUIET) || !s) {
        return;
    }
    while (*s) {
        char c = *s++;
        if (c == '\n') {
            cart_uart_write_raw('\r');
        }
        cart_uart_write_raw((uint8_t)c);
    }
}

static void cart_print_uint(uint32_t val, uint32_t base, bool upper, int width, char pad)
{
    char buf[16];
    int n = 0;
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";

    do {
        uint32_t q = val / base;
        uint32_t r = val - q * base;
        buf[n++] = digits[r];
        val = q;
    } while (val != 0);

    while (n < width) {
        cart_uart_write_raw((uint8_t)pad);
        width--;
    }
    while (n > 0) {
        cart_uart_write_raw((uint8_t)buf[--n]);
    }
}

static void cart_vprintf(const char *fmt, va_list ap)
{
    if ((uart64_ctrl_reg & UART_CTRL_QUIET) || !fmt) {
        return;
    }

    while (*fmt) {
        char c = *fmt++;
        if (c != '%') {
            if (c == '\n') {
                cart_uart_write_raw('\r');
            }
            cart_uart_write_raw((uint8_t)c);
            continue;
        }

        char pad = ' ';
        int width = 0;

        if (*fmt == '0') {
            pad = '0';
            fmt++;
        }
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (*fmt - '0');
            fmt++;
        }
        while (*fmt == 'l') {
            fmt++;
        }

        char spec = *fmt++;
        if (!spec) {
            break;
        }

        switch (spec) {
        case '%':
            cart_uart_write_raw('%');
            break;
        case 'c':
            cart_putc((char)va_arg(ap, int));
            break;
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) {
                s = "(null)";
            }
            cart_puts(s);
            break;
        }
        case 'd': {
            int32_t v = va_arg(ap, int32_t);
            uint32_t uv;
            if (v < 0) {
                cart_uart_write_raw('-');
                if (width > 0) {
                    width--;
                }
                uv = (uint32_t)(-(v + 1)) + 1;
            } else {
                uv = (uint32_t)v;
            }
            cart_print_uint(uv, 10, false, width, pad);
            break;
        }
        case 'u':
            cart_print_uint(va_arg(ap, uint32_t), 10, false, width, pad);
            break;
        case 'x':
            cart_print_uint(va_arg(ap, uint32_t), 16, false, width, pad);
            break;
        case 'X':
            cart_print_uint(va_arg(ap, uint32_t), 16, true, width, pad);
            break;
        case 'p':
            cart_print_uint((uintptr_t)va_arg(ap, void *), 16, false, 8, '0');
            break;
        default:
            cart_uart_write_raw('%');
            cart_uart_write_raw((uint8_t)spec);
            break;
        }
    }
}

void cart_printf(const char *fmt, ...)
{
    if (uart64_ctrl_reg & UART_CTRL_QUIET) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    cart_vprintf(fmt, ap);
    va_end(ap);
}

void __attribute__((noreturn)) cart_panic(const char *fmt, ...)
{
    uart64_ctrl_reg &= ~UART_CTRL_QUIET;
    if (fmt) {
        va_list ap;
        va_start(ap, fmt);
        cart_vprintf(fmt, ap);
        va_end(ap);
    }
    for (;;) {
        __asm__ volatile("wfi");
    }
}

#else

void cart_uart_init(uint32_t baudrate)
{
    (void)baudrate;
}

bool cart_uart_tx_free(void)
{
    return false;
}

void cart_uart_tx_push_nb(uint8_t ch)
{
    (void)ch;
}

void cart_uart_tx_irq_drain(void)
{
}

void cart_uart_tx_flush(void)
{
}

void cart_putc(char c)
{
    (void)c;
}

void cart_puts(const char *s)
{
    (void)s;
}

void cart_printf(const char *fmt, ...)
{
    (void)fmt;
}

void __attribute__((noreturn)) cart_panic(const char *fmt, ...)
{
    (void)fmt;
    for (;;) {
        __asm__ volatile("wfi");
    }
}

#endif
