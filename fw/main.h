/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#define PI_SRAM 1
#define PI_USBCTRL  1

#define UART_ID     uart0

#define UART_CTRL_RX_AVAIL        0x0001
#define UART_CTRL_TX_FREE         0x0002
#define UART_CTRL_QUIET           0x0100
#define UART_CTRL_IRQ_EN          0x0200
#define UART_CTRL_IRQ_PEND        0x8000

#define SRAM_256KBIT_SIZE         0x00008000
#define SRAM_768KBIT_SIZE         0x00018000
#define SRAM_1MBIT_SIZE           0x00020000

struct flash_chip {
    uint8_t mf;
    uint16_t id;
    uint8_t rom_size;
    uint32_t sys_freq;
    uint8_t voltage;
    const char *name;
};

extern uint16_t sys64_ctrl_reg;
extern volatile uint16_t usb64_ctrl_reg;
extern volatile uint16_t uart64_ctrl_reg;

extern uint8_t pi_sram[];
extern uint16_t *pi_rom_lookup;
extern uint8_t *si_eeprom;

extern char __flash_binary_end;

const struct flash_chip *get_flash_info(void);

uint32_t get_romfs_start_offset(void);

bool romfs_flash_sector_writable(uint32_t offset);

void n64_pi_restart(void);
void wait_core1_rom_ready(void);
bool cart_core1_rom_ok(void);
void cart_stop_core1_safe(void);
void cart_request_reboot(void);
void cart_request_bootloader(void);
bool cart_reboot_requested(void);
void __attribute__((noreturn)) cart_reboot(void);

uint32_t n64_int_lock(void);
void n64_int_unlock(uint32_t save);
void n64_int_update_locked(void);
void n64_uart_irq_init(void);
void n64_uart_ctrl_reset(void);
void n64_usb_irq_ipc_enable(void);
void n64_usb_irq_ipc_disable(void);
void n64_usb_irq_handle_core0(void);
