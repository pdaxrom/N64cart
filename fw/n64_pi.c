/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <string.h>

#include "cart_sys.h"
#include "flashrom.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "hardware/resets.h"
#include "hardware/structs/ssi.h"
#include "hardware/uart.h"
#include "main.h"
#include "n64.h"
#include "n64_cic.h"
#include "n64_pi.pio.h"
#include "n64_rtc.h"
#include "pico/multicore.h"
#include "romfs/romfs.h"
#if defined(PICO_DEFAULT_LED_PIN) && (PICO_LED_WS2812 == 1)
#include "rgb_led.h"
#endif

//
// 0x0001 - force ssi cs
// 0x0010 - enable qspi
// 0x0100 - unlock sram access
// 0x0200 - enable flash ram mode
// 0x0400 - enable 256Kbit (32 KB) SRAM mirroring
// 0x1000 - enable 16Kbit eeprom
//
uint16_t sys64_ctrl_reg = 0x11;
static uint32_t sram_bank_masks[4] = {
    (SRAM_1MBIT_SIZE >> 1) - 1,
    (SRAM_256KBIT_SIZE >> 1) - 1,
    (SRAM_256KBIT_SIZE >> 1) - 1,
    (SRAM_256KBIT_SIZE >> 1) - 1,
};

#define N64CART_ID_MAGIC           0x4E363443 /* "N64C" */

#if defined(N64CART_RP2040_V2)
#define N64CART_BOARD_ID           1
#elif defined(N64CART_RP2040_V3)
#define N64CART_BOARD_ID           2
#elif defined(N64CART_RP2040_PICO)
#define N64CART_BOARD_ID           3
#elif defined(N64CART_RP2040_PICO_LITE)
#define N64CART_BOARD_ID           4
#else
#define N64CART_BOARD_ID           0
#endif

#if defined(CONFIG_REGION_PAL) && (CONFIG_REGION_PAL == 1)
#define N64CART_REGION_ID          0x10
#else
#define N64CART_REGION_ID          0x00
#endif

#define N64CART_CAP_LED            0x00000100
#define N64CART_CAP_RGB_LED        0x00000200
#define N64CART_CAP_UART           0x00000400
#define N64CART_CAP_USB            0x00000800
#define N64CART_CAP_FLASH_ADDR32   0x00001000
#define N64CART_CAP_SI_EEPROM_RTC  0x00002000
#define N64CART_CAP_SRAM_256K      0x00004000
#define N64CART_CAP_CIC_AUTO       0x00008000
#define N64CART_CAP_UART_QUIET     0x00010000
#define N64CART_CAP_UART_IRQ       0x00020000
#define N64CART_CAP_UART_TX_BUF    0x00040000

static uint32_t get_hw_caps(void)
{
    uint32_t caps = N64CART_BOARD_ID | (cic_is_pal() ? 0x10 : 0x00) | N64CART_CAP_SRAM_256K;
#if !defined(CONFIG_CIC_AUTO_REGION) || (CONFIG_CIC_AUTO_REGION == 1)
    caps |= N64CART_CAP_CIC_AUTO;
#endif
#ifdef PICO_DEFAULT_LED_PIN
    caps |= N64CART_CAP_LED;
#if defined(PICO_LED_WS2812) && (PICO_LED_WS2812 == 1)
    caps |= N64CART_CAP_RGB_LED;
#endif
#endif
#ifdef PICO_DEFAULT_UART
    caps |= N64CART_CAP_UART | N64CART_CAP_UART_QUIET | N64CART_CAP_UART_TX_BUF;
#ifndef N64CART_RP2040_PICO
    caps |= N64CART_CAP_UART_IRQ;
#endif
#endif
#if defined(PI_USBCTRL) && (PI_USBCTRL == 1)
    caps |= N64CART_CAP_USB;
#endif
#ifndef DISABLE_FLASH_ADDR_32
    caps |= N64CART_CAP_FLASH_ADDR32;
#endif
#ifndef N64CART_RP2040_PICO
    caps |= N64CART_CAP_SI_EEPROM_RTC;
#endif
    return caps;
}

//
// 0x0001 - reset usb block
// 0x0010 - enable usb interrupt
// 0x0080 - enable bswap32
// 0x8000 - interrupt flag
//
volatile uint16_t usb64_ctrl_reg = 0x0000;

//
// 0x0001 - RX data available (RO)
// 0x0002 - TX FIFO not full (RO)
// 0x00f0 - UART presence signature (RO)
// 0x0100 - quiet mode: suppress firmware stdio output on UART (RW)
// 0x0200 - enable RX FIFO -> N64_INT hardware interrupt (RW)
// 0x8000 - UART RX interrupt pending (RO; cleared by writing UART_CTRL)
//
volatile uint16_t uart64_ctrl_reg = 0x0000;

uint32_t n64_int_lock(void)
{
    return cart_spin_lock(CART_SPINLOCK_N64_INT);
}

void n64_int_unlock(uint32_t save)
{
    cart_spin_unlock(CART_SPINLOCK_N64_INT, save);
}

void n64_int_update_locked(void)
{
#ifndef N64CART_RP2040_PICO
    bool usb_active = ((usb64_ctrl_reg & 0x8010) == 0x8010);
    bool uart_active = ((uart64_ctrl_reg & (UART_CTRL_IRQ_EN | UART_CTRL_IRQ_PEND)) ==
                        (UART_CTRL_IRQ_EN | UART_CTRL_IRQ_PEND));
    gpio_put(N64_INT, (usb_active || uart_active) ? 0 : 1);
#endif
}

#ifdef PICO_DEFAULT_UART
void isr_uart0(void)
{
    uart_hw_t *uart = uart_get_hw(UART_ID);
    uint32_t mis = uart->mis;

#ifndef N64CART_RP2040_PICO
    if (mis & (UART_UARTMIS_RXMIS_BITS | UART_UARTMIS_RTMIS_BITS)) {
        uint32_t save = n64_int_lock();
        hw_clear_bits(&uart->imsc, UART_UARTIMSC_RXIM_BITS | UART_UARTIMSC_RTIM_BITS);
        uart->icr = UART_UARTICR_RXIC_BITS | UART_UARTICR_RTIC_BITS;
        if (uart64_ctrl_reg & UART_CTRL_IRQ_EN) {
            uart64_ctrl_reg |= UART_CTRL_IRQ_PEND;
            n64_int_update_locked();
        }
        n64_int_unlock(save);
    }
#endif

    if (mis & UART_UARTMIS_TXMIS_BITS) {
        cart_uart_tx_irq_drain();
    }
}
#endif

void n64_uart_irq_init(void)
{
#ifdef PICO_DEFAULT_UART
    uart_hw_t *uart = uart_get_hw(UART_ID);
    /* RX watermark 1/8 full (4B, RTIM catches 1-3B bursts); TX watermark 1/2 full (16B) */
    hw_write_masked(&uart->ifls,
                    (2 << UART_UARTIFLS_TXIFLSEL_LSB),
                    UART_UARTIFLS_RXIFLSEL_BITS | UART_UARTIFLS_TXIFLSEL_BITS);
    uart->imsc = 0;
    uart->icr = 0x7ff;
    cart_irq_enable(UART0_IRQ);
#endif
}

#if PI_USBCTRL
static volatile bool usb_irq_want_armed = false;
static volatile bool usb_irq_clear_pending = false;

static inline void n64_usb_irq_notify_core0(void)
{
    if (sio_hw->fifo_st & SIO_FIFO_ST_RDY_BITS) {
        sio_hw->fifo_wr = 1;
    }
}

static void n64_usb_irq_apply_core0_locked(void)
{
    if (usb_irq_want_armed && (usb64_ctrl_reg & 0x0010) && !(usb64_ctrl_reg & 0x0001)) {
        if (usb_irq_clear_pending) {
            cart_irq_clear(USBCTRL_IRQ);
            usb_irq_clear_pending = false;
        }
        nvic_hw->iser = 1u << USBCTRL_IRQ;
    } else {
        nvic_hw->icer = 1u << USBCTRL_IRQ;
        cart_irq_clear(USBCTRL_IRQ);
        usb_irq_clear_pending = false;
    }
}

void isr_sio_proc0(void)
{
    while (sio_hw->fifo_st & SIO_FIFO_ST_VLD_BITS) {
        (void)sio_hw->fifo_rd;
    }
    sio_hw->fifo_st = SIO_FIFO_ST_ROE_BITS | SIO_FIFO_ST_WOF_BITS;

    uint32_t save = n64_int_lock();
    n64_usb_irq_apply_core0_locked();
    n64_int_unlock(save);
}

void n64_usb_irq_handle_core0(void)
{
    uint32_t save = n64_int_lock();
    nvic_hw->icer = 1u << USBCTRL_IRQ;
    usb_irq_want_armed = false;
    usb64_ctrl_reg |= 0x8000;
    n64_int_update_locked();
    n64_int_unlock(save);
}

void n64_usb_irq_ipc_enable(void)
{
    while (sio_hw->fifo_st & SIO_FIFO_ST_VLD_BITS) {
        (void)sio_hw->fifo_rd;
    }
    sio_hw->fifo_st = SIO_FIFO_ST_ROE_BITS | SIO_FIFO_ST_WOF_BITS;
    cart_irq_enable(SIO_IRQ_PROC0);
}

void n64_usb_irq_ipc_disable(void)
{
    cart_irq_disable(SIO_IRQ_PROC0);
    cart_irq_clear(SIO_IRQ_PROC0);
    while (sio_hw->fifo_st & SIO_FIFO_ST_VLD_BITS) {
        (void)sio_hw->fifo_rd;
    }
    sio_hw->fifo_st = SIO_FIFO_ST_ROE_BITS | SIO_FIFO_ST_WOF_BITS;
}
#else
void n64_usb_irq_ipc_enable(void)
{
}

void n64_usb_irq_ipc_disable(void)
{
}

void n64_usb_irq_handle_core0(void)
{
}
#endif

void n64_uart_ctrl_reset(void)
{
    uint32_t save = n64_int_lock();
#if defined(PICO_DEFAULT_UART) && !defined(N64CART_RP2040_PICO)
    hw_clear_bits(&uart_get_hw(UART_ID)->imsc, UART_UARTIMSC_RXIM_BITS | UART_UARTIMSC_RTIM_BITS);
    uart_get_hw(UART_ID)->icr = UART_UARTICR_RXIC_BITS | UART_UARTICR_RTIC_BITS;
#endif
    uart64_ctrl_reg = 0;
#if PI_USBCTRL
    usb_irq_want_armed = false;
    usb_irq_clear_pending = false;
    nvic_hw->icer = 1u << USBCTRL_IRQ;
    cart_irq_clear(USBCTRL_IRQ);
#endif
    usb64_ctrl_reg &= ~0x8000;
    n64_int_update_locked();
    n64_int_unlock(save);
}

static void n64_uart_ctrl_write(uint16_t ctrl_reg)
{
#ifdef PICO_DEFAULT_UART
    uint32_t save = n64_int_lock();
    uint16_t next = ctrl_reg & UART_CTRL_QUIET;
#ifndef N64CART_RP2040_PICO
    uart_hw_t *uart = uart_get_hw(UART_ID);
    if (ctrl_reg & UART_CTRL_IRQ_EN) {
        next |= UART_CTRL_IRQ_EN;
        uart64_ctrl_reg = next;
        /* Clear stale flags and arm PL011 RX/RT IRQ before checking RXFE (zero race window) */
        uart->icr = UART_UARTICR_RXIC_BITS | UART_UARTICR_RTIC_BITS;
        hw_set_bits(&uart->imsc, UART_UARTIMSC_RXIM_BITS | UART_UARTIMSC_RTIM_BITS);
        if (!(uart->fr & UART_UARTFR_RXFE_BITS)) {
            hw_clear_bits(&uart->imsc, UART_UARTIMSC_RXIM_BITS | UART_UARTIMSC_RTIM_BITS);
            uart64_ctrl_reg |= UART_CTRL_IRQ_PEND;
        }
    } else {
        hw_clear_bits(&uart->imsc, UART_UARTIMSC_RXIM_BITS | UART_UARTIMSC_RTIM_BITS);
        uart->icr = UART_UARTICR_RXIC_BITS | UART_UARTICR_RTIC_BITS;
        uart64_ctrl_reg = next;
    }
    n64_int_update_locked();
#else
    uart64_ctrl_reg = next;
#endif
    n64_int_unlock(save);
#else
    (void)ctrl_reg;
#endif
}

uint8_t pi_sram[SRAM_1MBIT_SIZE + ROMFS_FLASH_SECTOR * 4 * 2 * 2 + 2048 + 512]
    __attribute__((section(".heap.pi_sram"), aligned(4)));
uint16_t *pi_rom_lookup = (uint16_t *) & pi_sram[SRAM_1MBIT_SIZE];
uint8_t *si_eeprom = &pi_sram[SRAM_1MBIT_SIZE + ROMFS_FLASH_SECTOR * 4 * 2 * 2];

static uint16_t *sram_16 = (uint16_t *) pi_sram;
static const uint16_t * volatile rom_lookup = (uint16_t *) & pi_sram[SRAM_1MBIT_SIZE];
static volatile bool pi_rom_seen = false;

bool n64_pi_rom_seen(void)
{
    return pi_rom_seen;
}

void n64_pi_reset_rom_seen(void)
{
    pi_rom_seen = false;
}

void backup_rom_lookup(void)
{
    memmove(&pi_rom_lookup[ROMFS_FLASH_SECTOR * 4], pi_rom_lookup, ROMFS_FLASH_SECTOR * 4 * 2);
    rom_lookup = &pi_rom_lookup[ROMFS_FLASH_SECTOR * 4];
    __dmb();
}

void restore_rom_lookup(void)
{
    rom_lookup = &pi_rom_lookup[ROMFS_FLASH_SECTOR * 4];
    __dmb();
}

static uint32_t __attribute__((noinline)) fram_erase_step(uint32_t cur)
{
    uint32_t *dst = (uint32_t *)&sram_16[cur];
    dst[0] = 0xffffffff;
    dst[1] = 0xffffffff;
    dst[2] = 0xffffffff;
    dst[3] = 0xffffffff;
    return cur + 8;
}

static void __attribute__((noinline)) fram_erase_finish(uint32_t cur, uint32_t end)
{
    memset(&sram_16[cur], 0xff, (end - cur) << 1);
}

static const uint16_t flash_id[4] = { 0x1111, 0x8001, 0x00c2, 0x001e };

static uint32_t __attribute__((noinline)) handle_ctrl_pi(PIO pio, uint32_t last_addr, bool *rom_burst_dirty,
                                                         bool *fram_reset_req)
{
    uint32_t addr = 0;
    uint32_t word = 0;
    uint32_t flags;
    uint16_t ctrl_reg;
    static const uintptr_t fw_binary_end = (uintptr_t) & __flash_binary_end;

#if PI_USBCTRL
    if (last_addr >= 0x1fe00000 && last_addr <= 0x1fefffff) {
        uint32_t sram_address = (last_addr & 0xfffff) | USBCTRL_BASE;
        do {
            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                word = *((volatile uint32_t *) sram_address);
                if (usb64_ctrl_reg & 0x80) {
                    word = __builtin_bswap32(word);
                }
                pio->txf[0] = word >> 16;
            } else if (addr & 1) {
                word = addr & 0xffff0000;
            } else {
                break;
            }

            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                pio->txf[0] = word & 0xffff;
            } else if (addr & 1) {
                word = (addr >> 16) | word;
                if (usb64_ctrl_reg & 0x80) {
                    word = __builtin_bswap32(word);
                }
                *((volatile uint32_t *) sram_address) = word;
            } else {
                break;
            }

            sram_address += 4;
        } while (true);
        return addr;
    }
#endif

    if (last_addr == 0x1fd01000) {
        do {
            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                pio->txf[0] = 0;
            } else if (addr & 1) {
                word = addr & 0xffff0000;
            } else {
                break;
            }

            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                pio->txf[0] = (cart_uart_tx_free() ? UART_CTRL_TX_FREE : 0x0000) |
                              ((uart_get_hw(UART_ID)->fr & UART_UARTFR_RXFE_BITS) ? 0x0000 : UART_CTRL_RX_AVAIL) |
                              0x00f0 |
                              (uart64_ctrl_reg & (UART_CTRL_QUIET | UART_CTRL_IRQ_EN | UART_CTRL_IRQ_PEND));
            } else if (addr & 1) {
                ctrl_reg = addr >> 16;
                n64_uart_ctrl_write(ctrl_reg);
            } else {
                break;
            }
        } while (true);
    } else if (last_addr == 0x1fd01004) {
        do {
            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                pio->txf[0] = 0;
            } else if (addr & 1) {
                word = addr & 0xffff0000;
            } else {
                break;
            }

            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                pio->txf[0] = uart_get_hw(UART_ID)->dr;
            } else if (addr & 1) {
                cart_uart_tx_push_nb((addr >> 16) & 0xff);
            } else {
                break;
            }
        } while (true);
    } else if (last_addr == 0x1fd01008) {
        static uint32_t led_reg = 0;
        do {
            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                pio->txf[0] = led_reg >> 16;
            } else if (addr & 1) {
                led_reg = addr & 0xffff0000;
            } else {
                break;
            }

            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                pio->txf[0] = led_reg & 0xffff;
            } else if (addr & 1) {
                led_reg = (addr >> 16) | led_reg;
#ifdef PICO_DEFAULT_LED_PIN
#if PICO_LED_WS2812 == 1
                set_rgb_led(led_reg);
#else
                gpio_put(PICO_DEFAULT_LED_PIN, led_reg & 0x01);
#endif
#endif
            } else {
                break;
            }
        } while (true);
    } else if (last_addr == 0x1fd0100c) {
        do {
            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                pio->txf[0] = 0;
            } else if (addr & 1) {
                word = addr & 0xffff0000;
            } else {
                break;
            }

            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                pio->txf[0] = sys64_ctrl_reg;
            } else if (addr & 1) {
                ctrl_reg = addr >> 16;

                if (ctrl_reg & 0x01) {
                    if (!(sys64_ctrl_reg & 0x01)) {
                        flash_cs_force(1);
                    }
                } else {
                    if ((sys64_ctrl_reg & 0x01)) {
                        flash_cs_force(0);
                    }
                }

                if (ctrl_reg & 0x10) {
                    if (!(sys64_ctrl_reg & 0x10)) {
                        flash_quad_cont_read_mode();
                        *rom_burst_dirty = false;
                    }
                } else {
                    if (sys64_ctrl_reg & 0x10) {
                        flash_quad_exit_cont_read_mode();
                        flash_spi_mode();
                        *rom_burst_dirty = false;
                    }
                }

                if ((ctrl_reg ^ sys64_ctrl_reg) & 0x200) {
                    *fram_reset_req = true;
                }

                sys64_ctrl_reg = ctrl_reg;
                sram_bank_masks[0] = (ctrl_reg & 0x400)
                    ? ((SRAM_256KBIT_SIZE >> 1) - 1)
                    : ((SRAM_1MBIT_SIZE >> 1) - 1);
            } else {
                break;
            }
        } while (true);
    } else if (last_addr == 0x1fd01010) {
        do {
            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                pio->txf[0] = 0;
            } else if (addr & 1) {
                word = addr & 0xffff0000;
            } else {
                break;
            }

            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                flags = ssi_hw->sr;
                pio->txf[0] = ((flags & SSI_SR_TFNF_BITS) ? 0x01 : 0x00) | ((flags & SSI_SR_RFNE_BITS) ? 0x02 : 0x00);
            } else if (addr & 1) {
                word = (addr >> 16) | word;
            } else {
                break;
            }
        } while (true);
    } else if (last_addr == 0x1fd01014) {
        do {
            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                pio->txf[0] = 0;
            } else if (addr & 1) {
                word = addr & 0xffff0000;
            } else {
                break;
            }

            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                pio->txf[0] = ssi_hw->dr0;
            } else if (addr & 1) {
                ssi_hw->dr0 = addr >> 16;
            } else {
                break;
            }
        } while (true);
    } else if (last_addr == 0x1fd01018) {
        static const uint32_t fw_size = fw_binary_end - XIP_BASE;
        do {
            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                pio->txf[0] = fw_size >> 16;
            } else if (addr & 1) {
                word = addr & 0xffff0000;
            } else {
                break;
            }

            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                pio->txf[0] = fw_size & 0xffff;
            } else if (addr & 1) {
                word = (addr >> 16) | word;
            } else {
                break;
            }
        } while (true);
    } else if (last_addr == 0x1fd01020) {
        do {
            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                pio->txf[0] = 0;
            } else if (addr & 1) {
                word = addr & 0xffff0000;
            } else {
                break;
            }

            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                pio->txf[0] = usb64_ctrl_reg;
#if PI_USBCTRL
                uint32_t save = n64_int_lock();
                usb64_ctrl_reg &= ~0x8000;
                bool notify_core0 = false;
                if ((usb64_ctrl_reg & 0x0010) && !(usb64_ctrl_reg & 0x0001)) {
                    usb_irq_want_armed = true;
                    notify_core0 = true;
                }
                n64_int_update_locked();
                n64_int_unlock(save);
                if (notify_core0) {
                    n64_usb_irq_notify_core0();
                }
#endif
            } else if (addr & 1) {
                uint16_t prev_ctrl = usb64_ctrl_reg;
                ctrl_reg = addr >> 16;

#if PI_USBCTRL
                bool want_irq = ((ctrl_reg & 0x0010) && !(ctrl_reg & 0x0001));
                uint32_t save = n64_int_lock();
                if (want_irq) {
                    /* Preserve read-only IRQ pending latch across BSWAP32 writes */
                    ctrl_reg = (ctrl_reg & ~0x8000u) | (usb64_ctrl_reg & 0x8000u);
                } else {
                    ctrl_reg &= ~0x8000u;
                    usb_irq_want_armed = false;
                    usb_irq_clear_pending = true;
                }
                usb64_ctrl_reg = ctrl_reg;
                n64_int_update_locked();
                n64_int_unlock(save);

                if (!want_irq) {
                    n64_usb_irq_notify_core0();
                }

                if (ctrl_reg & 0x0001) {
                    if (!(prev_ctrl & 0x0001)) {
                        reset_block(RESETS_RESET_USBCTRL_BITS);
                    }
                } else {
                    if (prev_ctrl & 0x0001) {
                        unreset_block_wait(RESETS_RESET_USBCTRL_BITS);
                    }
                }

                if (want_irq && (!(prev_ctrl & 0x0010) || (prev_ctrl & 0x0001))) {
                    save = n64_int_lock();
                    usb_irq_want_armed = true;
                    usb_irq_clear_pending = true;
                    n64_int_update_locked();
                    n64_int_unlock(save);
                    n64_usb_irq_notify_core0();
                }
#else
                usb64_ctrl_reg = ctrl_reg;
#endif
            } else {
                break;
            }
        } while (true);
    } else if (last_addr == 0x1fd01024) {
        uint32_t rtc_val = n64_rtc_get_epoch();
        do {
            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                pio->txf[0] = rtc_val >> 16;
            } else if (addr & 1) {
                rtc_val = addr & 0xffff0000;
            } else {
                break;
            }

            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                pio->txf[0] = rtc_val & 0xffff;
                rtc_val = n64_rtc_get_epoch();
            } else if (addr & 1) {
                rtc_val = (addr >> 16) | rtc_val;
                n64_rtc_set_epoch(rtc_val);
            } else {
                break;
            }
        } while (true);
    } else if (last_addr == 0x1fd01028 || last_addr == 0x1fd0102c ||
               last_addr == 0x1fd01030 || last_addr == 0x1fd01034) {
        uint32_t info_val;
        if (last_addr == 0x1fd01028) {
            info_val = (uint32_t)FIRMWARE_VERSION;
        } else if (last_addr == 0x1fd0102c) {
            info_val = (uint32_t)GIT_HASH_HEX;
        } else if (last_addr == 0x1fd01030) {
            info_val = N64CART_ID_MAGIC;
        } else {
            info_val = get_hw_caps();
        }
        do {
            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                pio->txf[0] = info_val >> 16;
            } else if (addr & 1) {
                word = addr & 0xffff0000;
            } else {
                break;
            }

            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                pio->txf[0] = info_val & 0xffff;
            } else if (addr & 1) {
                word = (addr >> 16) | word;
            } else {
                break;
            }
        } while (true);
    } else {
        do {
            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

            if (addr == 0) {
                pio->txf[0] = 0xdead;
            } else if (addr & 1) {
                word = addr & 0xffff0000;
            } else {
                break;
            }

            while ((pio->fstat & 0x100) != 0) {
            }
            addr = pio->rxf[0];

#ifdef DEBUG_PI
            set_rgb_led(0xff0000);
            cart_printf("%08X\n", last_addr);
#endif
            if (addr == 0) {
                pio->txf[0] = 0xbeef;
            } else if (addr & 1) {
                word = (addr >> 16) | word;
            } else {
                break;
            }
        } while (true);
    }

    return addr;
}

static uint32_t __attribute__((noinline)) pi_rom_burst_start(uint32_t pi_addr)
{
    const uint16_t *lut = rom_lookup;
    uint32_t page = (pi_addr & 0x3ffffff) >> 12;
    uint32_t page_off = pi_addr & 0xfff;
    uint32_t sector = lut[page];
    uint32_t mapped_addr = (sector << 12) | page_off;
    uint32_t burst = FLASH_QUAD_BURST_WORDS;
    uint32_t rem_words = (0x1000 - page_off) >> 1;

    if (rem_words < FLASH_QUAD_BURST_WORDS) {
        if (rem_words == 0) {
            burst = 1;
        } else {
            uint32_t next_page = (page + 1) & 0x3fff;
            if (lut[next_page] != sector + 1) {
                burst = rem_words;
            }
        }
    }

    uint32_t cur_ndf = ssi_hw->ctrlr1;
    flash_quad_burst_start(mapped_addr, burst - 1, &cur_ndf);
    return burst;
}

static uint32_t __attribute__((noinline)) handle_rom_pi(PIO pio, uint32_t last_addr, bool rom_burst_dirty)
{
    if (rom_burst_dirty) {
        flash_quad_burst_drain();
    }

    uint32_t burst_addr = last_addr;
    uint32_t burst_rem = pi_rom_burst_start(burst_addr);
    burst_addr += burst_rem << 1;

    uint32_t word = flash_quad_burst_get16();
    burst_rem--;

    uint32_t addr;
    if (__builtin_expect(burst_rem == 0, 0)) {
        while ((pio->fstat & 0x100) != 0) {
        }
        addr = pio->rxf[0];

        if (addr == 0) {
            pio->txf[0] = word;
        } else if (!(addr & 1)) {
            return addr;
        }

        burst_rem = pi_rom_burst_start(burst_addr);
        burst_addr += burst_rem << 1;
        word = flash_quad_burst_get16();
        burst_rem--;
    }

    do {
        while ((pio->fstat & 0x100) != 0) {
        }
        addr = pio->rxf[0];

        if (addr == 0) {
            pio->txf[0] = word;
        } else if (!(addr & 1)) {
            return addr;
        }

        word = flash_quad_burst_get16();
        burst_rem--;
        if (__builtin_expect(burst_rem == 0, 0)) {
            burst_rem = pi_rom_burst_start(burst_addr);
            burst_addr += burst_rem << 1;
        }
    } while (true);
}

void n64_pi(void)
{
    /* Core 1 is dedicated to the N64 PI bus: keep all IRQs masked on this core. */
    nvic_hw->icer = 0xFFFFFFFFu;
    nvic_hw->icpr = 0xFFFFFFFFu;

    PIO pio = pio0;
    pio_clear_instruction_memory(pio);
    uint offset = pio_add_program(pio, &pi_program);
    pi_program_init(pio, 0, offset);

    // Wait for reset to be released before enabling PIO so unpowered/ramping
    // PI bus lines (e.g. when RP2040 is powered via USB) cannot push garbage
    // into RX FIFO or desync SM0 before the first real ALEH.
    while (gpio_get(N64_COLD_RESET) == 0) {
        tight_loop_contents();
    }

    pio_sm_clear_fifos(pio, 0);
    pio_sm_restart(pio, 0);
    pio_sm_set_enabled(pio, 0, true);

    uint32_t last_addr = 0;

    uint32_t sram_address;

    enum {
        FLASH_CMD_NONE = 0,
        FLASH_CMD_CHIP_ERASE = 0x3c,
        FLASH_CMD_SECTOR_ERASE = 0x4b,
        FLASH_CMD_EXECUTE_ERASE = 0x78,
        FLASH_CMD_PROGRAM_PAGE = 0xa5,
        FLASH_CMD_PAGE_PROGRAM = 0xb4,
        FLASH_CMD_STATUS = 0xd2,
        FLASH_CMD_ID = 0xe1,
        FLASH_CMD_READ_ARRAY = 0xf0
    };

    uint16_t flash_buffer[64];

    uint16_t fram_mode = 0;
    uint16_t fram_mode_tmp = 0;
    uint16_t fram_page = 0;
    uint32_t fram_erase_ptr = 0;
    uint32_t fram_erase_end = 0;

    uint32_t fram_status = 0;
    uint32_t fram_word = 0;

    bool rom_burst_dirty = false;
    bool fram_reset_req = false;

    // uint32_t addr = pio_sm_get_blocking(pio, 0);
    while ((pio->fstat & 0x100) != 0) {
    }
    uint32_t addr = pio->rxf[0];

    do {
        last_addr = addr;

#if PI_SRAM
        if (__builtin_expect((last_addr >> 27) == 1, 1)) {
            if (__builtin_expect((sys64_ctrl_reg & 0x300) == 0, 1)) {
                /* Bank 0 (0x08000000..0x0803FFFF) mirrors to 32 KB when SRAM_256K (0x400)
                 * is set, and spans 128 KB otherwise. Higher banks (0x08040000+) stay in
                 * their own 32 KB slices so cartridge probes never clobber bank 0. */
                uint32_t bank = (last_addr >> 18) & 0x3;
                uint16_t *bank_sram = sram_16 + (bank << 14);
                uint32_t sram_mask = sram_bank_masks[bank];
                sram_address = (last_addr >> 1) & sram_mask;
                uint32_t next_word = bank_sram[sram_address];
                do {
                    while ((pio->fstat & 0x100) != 0) {
                    }
                    addr = pio->rxf[0];

                    if (addr == 0) {
                        pio->txf[0] = next_word;
                        sram_address = (sram_address + 1) & sram_mask;
                        next_word = bank_sram[sram_address];
                    } else if (addr & 1) {
                        bank_sram[sram_address] = addr >> 16;
                        sram_address = (sram_address + 1) & sram_mask;
                        next_word = bank_sram[sram_address];
                    } else {
                        break;
                    }
                } while (true);
            } else if (!(sys64_ctrl_reg & 0x200)) {
                const uint32_t sram_total_words = sizeof(pi_sram) >> 1;
                const uint32_t lut_start = SRAM_1MBIT_SIZE >> 1;
                const uint32_t lut_end = lut_start + (ROMFS_FLASH_SECTOR * 4);
                sram_address = (last_addr & 0x3ffff) >> 1;
                uint32_t next_word = (sram_address < sram_total_words) ? sram_16[sram_address] : 0;
                do {
                    while ((pio->fstat & 0x100) != 0) {
                    }
                    addr = pio->rxf[0];

                    if (addr == 0) {
                        pio->txf[0] = next_word;
                        sram_address++;
                        next_word = (sram_address < sram_total_words) ? sram_16[sram_address] : 0;
                    } else if (addr & 1) {
                        if (sram_address < sram_total_words) {
                            sram_16[sram_address] = addr >> 16;
                            if (sram_address >= lut_start && sram_address < lut_end) {
                                rom_lookup = pi_rom_lookup;
                            }
                        }
                        sram_address++;
                        next_word = (sram_address < sram_total_words) ? sram_16[sram_address] : 0;
                    } else {
                        break;
                    }
                } while (true);
            } else if (!(last_addr & 0x00010000)) {
                if (fram_mode == FLASH_CMD_READ_ARRAY) {
                    if (__builtin_expect(fram_erase_ptr < fram_erase_end, 0)) {
                        fram_erase_finish(fram_erase_ptr, fram_erase_end);
                        fram_erase_ptr = fram_erase_end;
                        fram_status = 0x08;
                    }
                    sram_address = last_addr & 0xffff;
                    uint32_t next_word = sram_16[sram_address];
                    do {
                        while ((pio->fstat & 0x100) != 0) {
                        }
                        addr = pio->rxf[0];

                        if (addr == 0) {
                            pio->txf[0] = next_word;
                            sram_address = (sram_address + 1) & 0xffff;
                            next_word = sram_16[sram_address];
                        } else if (addr & 1) {
                            sram_address = (sram_address + 1) & 0xffff;
                            next_word = sram_16[sram_address];
                        } else {
                            break;
                        }
                    } while (true);
                } else if (fram_mode == FLASH_CMD_PAGE_PROGRAM) {
                    sram_address = (last_addr & 0x7f) >> 1;
                    uint32_t next_word = flash_buffer[sram_address];
                    do {
                        while ((pio->fstat & 0x100) != 0) {
                            if (__builtin_expect(fram_erase_ptr < fram_erase_end, 0)) {
                                fram_erase_ptr = fram_erase_step(fram_erase_ptr);
                                if (fram_erase_ptr >= fram_erase_end) {
                                    fram_status = 0x08;
                                }
                            }
                        }
                        addr = pio->rxf[0];

                        if (addr == 0) {
                            pio->txf[0] = next_word;
                            sram_address = (sram_address + 1) & 0x3f;
                            next_word = flash_buffer[sram_address];
                        } else if (addr & 1) {
                            flash_buffer[sram_address] = addr >> 16;
                            sram_address = (sram_address + 1) & 0x3f;
                            next_word = flash_buffer[sram_address];
                        } else {
                            break;
                        }
                    } while (true);
                } else if (fram_mode == FLASH_CMD_ID) {
                    sram_address = (last_addr >> 1) & 0x3;
                    uint32_t next_word = flash_id[sram_address];
                    do {
                        while ((pio->fstat & 0x100) != 0) {
                            if (__builtin_expect(fram_erase_ptr < fram_erase_end, 0)) {
                                fram_erase_ptr = fram_erase_step(fram_erase_ptr);
                                if (fram_erase_ptr >= fram_erase_end) {
                                    fram_status = 0x08;
                                }
                            }
                        }
                        addr = pio->rxf[0];

                        if (addr == 0) {
                            pio->txf[0] = next_word;
                            sram_address = (sram_address + 1) & 0x3;
                            next_word = flash_id[sram_address];
                        } else if (addr & 1) {
                            sram_address = (sram_address + 1) & 0x3;
                            next_word = flash_id[sram_address];
                        } else {
                            break;
                        }
                    } while (true);
                } else {
                    do {
                        while ((pio->fstat & 0x100) != 0) {
                            if (__builtin_expect(fram_erase_ptr < fram_erase_end, 0)) {
                                fram_erase_ptr = fram_erase_step(fram_erase_ptr);
                                if (fram_erase_ptr >= fram_erase_end) {
                                    fram_status = 0x08;
                                }
                            }
                        }
                        addr = pio->rxf[0];

                        if (addr == 0) {
                            fram_word = fram_status;
                            pio->txf[0] = fram_word >> 16;
                        } else if (addr & 1) {
                            if (fram_mode == FLASH_CMD_STATUS) {
                                fram_status = addr & 0xffff0000;
                            }
                        } else {
                            break;
                        }

                        while ((pio->fstat & 0x100) != 0) {
                            if (__builtin_expect(fram_erase_ptr < fram_erase_end, 0)) {
                                fram_erase_ptr = fram_erase_step(fram_erase_ptr);
                                if (fram_erase_ptr >= fram_erase_end) {
                                    fram_status = 0x08;
                                }
                            }
                        }
                        addr = pio->rxf[0];

                        if (addr == 0) {
                            pio->txf[0] = fram_word & 0xffff;
                        } else if (addr & 1) {
                            if (fram_mode == FLASH_CMD_STATUS) {
                                fram_status = (addr >> 16) | fram_status;
                            }
                        } else {
                            break;
                        }
                    } while (true);
                }
            } else {
                do {
                    while ((pio->fstat & 0x100) != 0) {
                        if (__builtin_expect(fram_erase_ptr < fram_erase_end, 0)) {
                            fram_erase_ptr = fram_erase_step(fram_erase_ptr);
                            if (fram_erase_ptr >= fram_erase_end) {
                                fram_status = 0x08;
                            }
                        }
                    }
                    addr = pio->rxf[0];

                    if (addr == 0) {
                        fram_word = fram_status;
                        pio->txf[0] = fram_word >> 16;
                    } else if (addr & 1) {
                        fram_word = addr & 0xffff0000;
                    } else {
                        break;
                    }

                    while ((pio->fstat & 0x100) != 0) {
                        if (__builtin_expect(fram_erase_ptr < fram_erase_end, 0)) {
                            fram_erase_ptr = fram_erase_step(fram_erase_ptr);
                            if (fram_erase_ptr >= fram_erase_end) {
                                fram_status = 0x08;
                            }
                        }
                    }
                    addr = pio->rxf[0];

                    if (addr == 0) {
                        pio->txf[0] = fram_word & 0xffff;
                    } else if (addr & 1) {
                        fram_word = (addr >> 16) | fram_word;
                        fram_mode_tmp = fram_word >> 24;

                        if (fram_mode_tmp == FLASH_CMD_EXECUTE_ERASE) {
                            if (fram_mode == FLASH_CMD_CHIP_ERASE) {
                                fram_erase_ptr = 0;
                                fram_erase_end = SRAM_1MBIT_SIZE >> 1;
                                fram_status = 0x02;
                            } else if (fram_mode == FLASH_CMD_SECTOR_ERASE) {
                                fram_erase_ptr = (fram_page & 0x380) << 6;
                                fram_erase_end = fram_erase_ptr + 0x2000;
                                fram_status = 0x02;
                            }
                            fram_mode = fram_mode_tmp;
                            continue;
                        }

                        fram_mode = fram_mode_tmp;

                        if (fram_mode == FLASH_CMD_ID) {
                            continue;
                        } else if (fram_mode == FLASH_CMD_SECTOR_ERASE) {
                            fram_page = fram_word & 0x3ff;
                            continue;
                        } else if (fram_mode == FLASH_CMD_PROGRAM_PAGE) {
                            if (__builtin_expect(fram_erase_ptr < fram_erase_end, 0)) {
                                fram_erase_finish(fram_erase_ptr, fram_erase_end);
                                fram_erase_ptr = fram_erase_end;
                            }
                            memmove(&sram_16[(fram_word & 0x3ff) << 6], flash_buffer, 128);
                            fram_status = 0x04;
                            continue;
                        }
                        continue;
                    } else {
                        break;
                    }
                } while (true);
            }
        } else
#endif
        if (__builtin_expect(last_addr >= 0x10000000 && last_addr <= 0x1FBFFFFF, 1)) {
            if (__builtin_expect(!(sys64_ctrl_reg & 0x10), 0)) {
                /* Recover QSPI continuous read if Reset interrupted manual SPI flash I/O */
                flash_spi_mode();
                flash_wait_ready();
                flash_quad_cont_read_mode();
                sys64_ctrl_reg |= 0x11;
                rom_burst_dirty = false;
            }
            pi_rom_seen = true;
            addr = handle_rom_pi(pio, last_addr, rom_burst_dirty);
            rom_burst_dirty = true;
        } else {
            addr = handle_ctrl_pi(pio, last_addr, &rom_burst_dirty, &fram_reset_req);
            if (__builtin_expect(fram_reset_req, 0)) {
                if (fram_erase_ptr < fram_erase_end) {
                    fram_erase_finish(fram_erase_ptr, fram_erase_end);
                }
                fram_mode = FLASH_CMD_NONE;
                fram_page = 0;
                fram_erase_ptr = 0;
                fram_erase_end = 0;
                fram_status = 0;
                fram_word = 0;
                fram_reset_req = false;
            }
        }
    } while (1);
}
