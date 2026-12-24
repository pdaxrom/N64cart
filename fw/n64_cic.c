/*

This file is part of ECPKart64.

Copyright (c) 2019 Jan Goldacker
Copyright (c) 2021-2022 Konrad Beckmann <konrad.beckmann@gmail.com>
Copyright (c) 2023-2024 sashz /pdaXrom.org/

This is a port of:
https://github.com/jago85/UltraCIC_C/blob/master/cic_c.c

SPDX-License-Identifier: MIT License

Generic CIC implementation for N64
----------------------------------------------------------
This should run on every MCU which is fast enough to
handle the IO operations.
You just have to implement the low level gpio functions:
    - ReadBit() and
    - WriteBit().

Hardware connections
Data Clock Input (DCLK): CIC Pin 14
Data Line, Bidir (DIO):  CIC Pin 15


*/

#include "n64_cic.h"

#include <string.h>

#include "cart_sys.h"
#include "flashrom.h"
#include "hardware/gpio.h"
#include "main.h"
#include "n64.h"
#include "n64_pi.h"
#include "n64_rtc.h"
#include "pico/multicore.h"
#include "romfs/romfs.h"
#if defined(PICO_DEFAULT_LED_PIN) && (PICO_LED_WS2812 == 1)
#include "rgb_led.h"
#endif

// #define DEBUG

//#define DEBUG_INFO

#define REGION_NTSC (0)
#define REGION_PAL  (1)

#ifndef CONFIG_REGION_PAL
#define CONFIG_REGION_PAL (0)
#endif

#ifndef CONFIG_CIC_AUTO_REGION
#define CONFIG_CIC_AUTO_REGION (1)
#endif

#define CIC_NV_MAGIC            0x43494331 /* "CIC1" */
#define CIC_MISMATCH_TIMEOUT_US 800000ull  /* 800 ms of DCLK silence without PI/Compare auth */
#define CIC_MISMATCH_MIN_EDGES  2          /* Region bit is sent on DCLK edge #2 of hello */
#define CIC_RESET_DEBOUNCE_US   10000      /* Confirm N64_COLD_RESET stays high before flash write */

typedef struct {
    uint32_t magic;
    uint32_t region;
    uint32_t region_inv;
} cic_nv_cfg_t;

static volatile uint8_t cic_region_pal = CONFIG_REGION_PAL ? REGION_PAL : REGION_NTSC;
static uint32_t cic_nv_offset = 0;
static bool cic_nv_available = false;

static uint32_t cic_dclk_edges = 0;
static uint64_t cic_last_dclk_us = 0;
static bool cic_authenticated = false;
static bool cic_region_mismatch = false;
static bool cic_nmi_active = false;

static void cic_set_mismatch_led(bool on)
{
#if defined(PICO_DEFAULT_LED_PIN)
#if defined(PICO_LED_WS2812) && (PICO_LED_WS2812 == 1)
    set_rgb_led(on ? 0x401800 : 0);
#else
    gpio_put(PICO_DEFAULT_LED_PIN, on ? 1 : 0);
#endif
#else
    (void)on;
#endif
}

void cic_init(void)
{
    cic_region_pal = CONFIG_REGION_PAL ? REGION_PAL : REGION_NTSC;
    cic_nv_available = false;

#if CONFIG_CIC_AUTO_REGION
    uint32_t fw_size = (uint32_t)((uintptr_t)&__flash_binary_end - XIP_BASE);
    uint32_t fw_end = (fw_size + ROMFS_FLASH_SECTOR - 1) & ~(uint32_t)(ROMFS_FLASH_SECTOR - 1);
    uint32_t romfs_start = get_romfs_start_offset();

    if (romfs_start >= fw_end + ROMFS_FLASH_SECTOR) {
        cic_nv_offset = romfs_start - ROMFS_FLASH_SECTOR;
        cic_nv_available = true;

        cic_nv_cfg_t nv;
        memset(&nv, 0, sizeof(nv));
        flash_read(cic_nv_offset, (uint8_t *)&nv, sizeof(nv));
        if (nv.magic == CIC_NV_MAGIC && nv.region <= 1 && nv.region_inv == ~nv.region) {
            cic_region_pal = (uint8_t)nv.region;
#ifdef DEBUG_INFO
            cart_printf("CIC region: %s (saved @ 0x%06lX)\n",
                        cic_region_pal ? "PAL" : "NTSC", (unsigned long)cic_nv_offset);
#endif
            return;
        }
    }
#ifdef DEBUG_INFO
    cart_printf("CIC region: %s (default, auto-switch %s)\n",
                cic_region_pal ? "PAL" : "NTSC", cic_nv_available ? "NV" : "RAM");
#endif
#else
#ifdef DEBUG_INFO
    cart_printf("CIC region: %s (fixed)\n", cic_region_pal ? "PAL" : "NTSC");
#endif
#endif
}

bool cic_is_pal(void)
{
    return cic_region_pal != 0;
}

#if CONFIG_CIC_AUTO_REGION
static void cic_save_region(uint8_t is_pal)
{
    if (!cic_nv_available) {
        return;
    }

    uint8_t page[256];
    memset(page, 0xff, sizeof(page));
    cic_nv_cfg_t nv = {
        .magic = CIC_NV_MAGIC,
        .region = is_pal ? 1 : 0,
        .region_inv = ~(uint32_t)(is_pal ? 1 : 0),
    };
    memcpy(page, &nv, sizeof(nv));

    cart_stop_core1_safe();
    flash_quad_exit_cont_read_mode();
    flash_spi_mode();
    flash_erase_sector(cic_nv_offset);
    flash_write_page(cic_nv_offset, page);
    flash_quad_cont_read_mode();
    multicore_launch_core1(n64_pi);
    n64_usb_irq_ipc_enable();
}
#endif

/* SEEDs */

// 6102/7101
#define CIC6102_SEED 0x3F

// 6101
#define CIC6101_SEED 0x3F

// 6103/7103
#define CIC6103_SEED 0x78

// 6105/7105
#define CIC6105_SEED 0x91

// 6106/7106
#define CIC6106_SEED 0x85

// 7102
#define CIC7102_SEED 0x3F

/* CHECKSUMs */

// 6102/7101
#define CIC6102_CHECKSUM 0xa, 0x5, 0x3, 0x6, 0xc, 0x0, 0xf, 0x1, 0xd, 0x8, 0x5, 0x9

// 6101
#define CIC6101_CHECKSUM 0x4, 0x5, 0xC, 0xC, 0x7, 0x3, 0xE, 0xE, 0x3, 0x1, 0x7, 0xA

// 6103/7103
#define CIC6103_CHECKSUM 0x5, 0x8, 0x6, 0xf, 0xd, 0x4, 0x7, 0x0, 0x9, 0x8, 0x6, 0x7

// 6105/7105
#define CIC6105_CHECKSUM 0x8, 0x6, 0x1, 0x8, 0xA, 0x4, 0x5, 0xB, 0xC, 0x2, 0xD, 0x3

// 6106/7106
#define CIC6106_CHECKSUM 0x2, 0xB, 0xB, 0xA, 0xD, 0x4, 0xE, 0x6, 0xE, 0xB, 0x7, 0x4

// 7102
#define CIC7102_CHECKSUM 0x4, 0x4, 0x1, 0x6, 0x0, 0xE, 0xC, 0x5, 0xD, 0x9, 0xA, 0xF

static void EncodeRound(unsigned char index);
static void CicRound(unsigned char *);
static void Cic6105Algo(void);

typedef struct {
    unsigned char CicSeed;
    unsigned char CicChecksum[12];
} CIC_DATA;

static const CIC_DATA cic_data[] = {
    { CIC6102_SEED, { CIC6102_CHECKSUM} },
    { CIC6101_SEED, { CIC6101_CHECKSUM} },
    { CIC6103_SEED, { CIC6103_CHECKSUM} },
    { CIC6105_SEED, { CIC6105_CHECKSUM} },
    { CIC7102_SEED, { CIC7102_CHECKSUM} },
};

/* Select SEED and CHECKSUM here */
static unsigned char _CicSeed;
static const unsigned char *_CicChecksum;

/* NTSC initial RAM */
static const unsigned char _CicRamInitNtsc[] = {
    0xE, 0x0, 0x9, 0xA, 0x1, 0x8, 0x5, 0xA, 0x1, 0x3, 0xE,
    0x1, 0x0, 0xD, 0xE, 0xC, 0x0, 0xB, 0x1, 0x4, 0xF, 0x8,
    0xB, 0x5, 0x7, 0xC, 0xD, 0x6, 0x1, 0xE, 0x9, 0x8
};

/* PAL initial RAM */
static const unsigned char _CicRamInitPal[] = {
    0xE, 0x0, 0x4, 0xF, 0x5, 0x1, 0x2, 0x1, 0x7, 0x1, 0x9,
    0x8, 0x5, 0x7, 0x5, 0xA, 0x0, 0xB, 0x1, 0x2, 0x3, 0xF,
    0x8, 0x2, 0x7, 0x1, 0x9, 0x8, 0x1, 0x1, 0x5, 0xC
};

/* Memory for the CIC algorithm */
static unsigned char _CicMem[32];

/* Memory for the 6105 algorithm */
static unsigned char _6105Mem[32];

/* YOU HAVE TO IMPLEMENT THE LOW LEVEL GPIO FUNCTIONS ReadBit() and WriteBit() */

static unsigned char cic_in_bits;
static int cic_in_count;
static unsigned char cic_out_bits;
static int cic_out_count;

static bool check_running(void)
{
#ifndef N64CART_RP2040_PICO
    if (gpio_get(N64_NMI) == 0) {
        if (!cic_nmi_active) {
            cic_nmi_active = true;
#ifdef DEBUG_INFO
            cart_printf("N64 NMI\n");
#endif
            n64_uart_ctrl_reset();
            restore_rom_lookup();
        }
    } else {
        cic_nmi_active = false;
    }
#endif

    if (gpio_get(N64_COLD_RESET) == 0 || cart_reboot_requested()) {
        n64_uart_ctrl_reset();
#ifdef DEBUG_INFO
        cart_printf("Reset the CIC\n");
#endif
        return false;
    }

#if CONFIG_CIC_AUTO_REGION
    if (!cic_authenticated) {
        if (n64_pi_rom_seen()) {
            cic_authenticated = true;
        } else if (cart_core1_rom_ok() &&
                   cic_dclk_edges >= CIC_MISMATCH_MIN_EDGES &&
                   (cart_time_us_64() - cic_last_dclk_us) >= CIC_MISMATCH_TIMEOUT_US) {
            cic_region_mismatch = true;
            return false;
        }
    }
#endif

    return true;
}

static unsigned char ReadBits(int n)
{
    cic_in_bits = 0;
    cic_in_count = n;
    while (cic_in_count--) {
        while (gpio_get(N64_CIC_DCLK) && check_running()) ;
        if (cic_region_mismatch || gpio_get(N64_COLD_RESET) == 0 || cart_reboot_requested()) {
            return cic_in_bits;
        }
        cic_in_bits <<= 1;
        cic_in_bits |= gpio_get(N64_CIC_DIO) ? 1 : 0;
        while (!gpio_get(N64_CIC_DCLK) && check_running()) ;
        if (cic_region_mismatch || gpio_get(N64_COLD_RESET) == 0 || cart_reboot_requested()) {
            return cic_in_bits;
        }
        cic_dclk_edges++;
        cic_last_dclk_us = cart_time_us_64();
    }
    return cic_in_bits;
}

static void WriteBits(unsigned char b, int n)
{
    cic_out_bits = b << (4 - n);
    cic_out_count = n;
    while (cic_out_count--) {
        while (gpio_get(N64_CIC_DCLK) && check_running()) ;
        if (cic_region_mismatch || gpio_get(N64_COLD_RESET) == 0 || cart_reboot_requested()) {
            gpio_set_dir(N64_CIC_DIO, GPIO_IN);
            return;
        }
        if (!(cic_out_bits & 0x08)) {
            gpio_set_dir(N64_CIC_DIO, GPIO_OUT);
            gpio_put(N64_CIC_DIO, 0);
        }
        cic_out_bits <<= 1;
        while (!gpio_get(N64_CIC_DCLK) && check_running()) ;
        gpio_set_dir(N64_CIC_DIO, GPIO_IN);
        if (cic_region_mismatch || gpio_get(N64_COLD_RESET) == 0 || cart_reboot_requested()) {
            return;
        }
        cic_dclk_edges++;
        cic_last_dclk_us = cart_time_us_64();
    }
}

static inline unsigned char ReadBit(void)
{
    return ReadBits(1);
}

static inline void WriteBit(unsigned char b)
{
    WriteBits(b, 1);
}

/* Writes the lowes 4 bits of the byte */
static void WriteNibble(unsigned char n)
{
    WriteBits(n, 4);
}

// Write RAM nibbles until index hits a 16 Byte border
static void WriteRamNibbles(unsigned char index)
{
    do {
        WriteNibble(_CicMem[index]);
        index++;
    } while ((index & 0x0f) != 0);
}

/* Reads 4 bits and returns them in the lowes 4 bits of a byte */
static unsigned char ReadNibble(void)
{
    return ReadBits(4);
}

/* Encrypt and output the seed */
static void WriteSeed(void)
{
    _CicMem[0x0a] = 0xb;
    _CicMem[0x0b] = 0x5;
    _CicMem[0x0c] = _CicSeed >> 4;
    _CicMem[0x0d] = _CicSeed;
    _CicMem[0x0e] = _CicSeed >> 4;
    _CicMem[0x0f] = _CicSeed;

    EncodeRound(0x0a);
    EncodeRound(0x0a);

#ifdef DEBUG

    unsigned char index = 0x0a;
    cart_printf("Seed: ");
    do {
        cart_printf("%X ", (_CicMem[index]));
        index++;
    } while ((index & 0x0f) != 0);
    cart_printf("\n");

#endif

    WriteRamNibbles(0x0a);
}

/* Encrypt and output the checksum */
static void WriteChecksum(void)
{
    unsigned char i;
    for (i = 0; i < 12; i++) {
        _CicMem[i + 4] = _CicChecksum[i];
    }

    // wait for DCLK to go low
    // (doesn't seem to be necessary)
    // int vin;
    // do {
    //     vin = gpio_get(N64_CIC_DCLK);
    // } while ((vin & 1) && check_running());

    // "encrytion" key
    // initial value doesn't matter
    //_CicMem[0x00] = 0;
    //_CicMem[0x01] = 0xd;
    //_CicMem[0x02] = 0;
    //_CicMem[0x03] = 0;

    EncodeRound(0x00);
    EncodeRound(0x00);
    EncodeRound(0x00);
    EncodeRound(0x00);

#ifdef DEBUG

    unsigned char index = 0;
    cart_printf("Checksum: ");
    do {
        cart_printf("%X ", (_CicMem[index]));
        index++;
    } while ((index & 0x0f) != 0);
    cart_printf("\n");

#endif

    // signal that we are done to the pif
    // (test with WriteBit(1) also worked)
    WriteBit(0);

    // Write 16 nibbles
    WriteRamNibbles(0);
}

/* seed and checksum encryption algorithm */
static void EncodeRound(unsigned char index)
{
    unsigned char a;

    a = _CicMem[index];
    index++;

    do {
        a = (a + 1) & 0x0f;
        a = (a + _CicMem[index]) & 0x0f;
        _CicMem[index] = a;
        index++;
    } while ((index & 0x0f) != 0);
}

/* Exchange value of a and b */
static void Exchange(unsigned char *a, unsigned char *b)
{
    unsigned char tmp;
    tmp = *a;
    *a = *b;
    *b = tmp;
}

// translated from PIC asm code (thx to Mike Ryan for the PIC implementation)
// this implementation saves program memory in LM8

/* CIC compare mode memory alternation algorithm */
static void CicRound(unsigned char *m)
{
    unsigned char a;
    unsigned char b, x;

    x = m[15];
    a = x;

    do {
        b = 1;
        a += m[b] + 1;
        m[b] = a;
        b++;
        a += m[b] + 1;
        Exchange(&a, &m[b]);
        m[b] = ~m[b];
        b++;
        a &= 0xf;
        a += (m[b] & 0xf) + 1;
        if (a < 16) {
            Exchange(&a, &m[b]);
            b++;
        }
        a += m[b];
        m[b] = a;
        b++;
        a += m[b];
        Exchange(&a, &m[b]);
        b++;
        a &= 0xf;
        a += 8;
        if (a < 16) {
            a += m[b];
        }
        Exchange(&a, &m[b]);
        b++;
        do {
            a += m[b] + 1;
            m[b] = a;
            b++;
            b &= 0xf;
        } while (b != 0);
        a = x + 0xf;
        x = a & 0xf;
    } while (x != 15);
}

// Big Thx to Mike Ryan, John McMaster, marshallh for publishing their work

/* CIC 6105 algorithm */
static void Cic6105Algo(void)
{
    unsigned char A = 5;
    unsigned char carry = 1;
    unsigned char i;
    for (i = 0; i < 30; ++i) {
        if (!(_6105Mem[i] & 1)) {
            A += 8;
        }
        if (!(A & 2)) {
            A += 4;
        }
        A = (A + _6105Mem[i]) & 0xf;
        _6105Mem[i] = A;
        if (!carry) {
            A += 7;
        }
        A = (A + _6105Mem[i]) & 0xF;
        A = A + _6105Mem[i] + carry;
        if (A >= 0x10) {
            carry = 1;
            A -= 0x10;
        } else {
            carry = 0;
        }
        A = (~A) & 0xf;
        _6105Mem[i] = A;
    }
}

/* CIC compare mode */
static void CompareMode(unsigned char isPal)
{
    unsigned char ramPtr;
    // don't care about the low ram as we don't check this
    //  CicRound(&_CicMem[0x00]);
    //  CicRound(&_CicMem[0x00]);
    //  CicRound(&_CicMem[0x00]);

    // only need to calculate the high ram
    CicRound(&_CicMem[0x10]);
    CicRound(&_CicMem[0x10]);
    CicRound(&_CicMem[0x10]);

    // 0x17 determines the start index (but never 0)
    ramPtr = _CicMem[0x17] & 0xf;
    if (ramPtr == 0) {
        ramPtr = 1;
    }
    ramPtr |= 0x10;

    do {
        // read the bit from PIF (don't care about the value)
        ReadBit();

        // send out the lowest bit of the currently indexed ram
        WriteBit(_CicMem[ramPtr] & 0x01);

        // PAL or NTSC?
        if (!isPal) {
            // NTSC
            ramPtr++;
        } else {
            // PAL
            ramPtr--;
        }

        // repeat until the end is reached
    } while (ramPtr & 0xf);
}

/* CIC 6105 mode */
static void Cic6105Mode(void)
{
    unsigned char ramPtr;

    // write 0xa 0xa
    WriteNibble(0xa);
    WriteNibble(0xa);

    // receive 30 nibbles
    for (ramPtr = 0; ramPtr < 30; ramPtr++) {
        _6105Mem[ramPtr] = ReadNibble();
    }

    // execute the algorithm
    Cic6105Algo();

    // send bit 0
    WriteBit(0);

    // send 30 nibbles
    for (ramPtr = 0; ramPtr < 30; ramPtr++) {
        WriteNibble(_6105Mem[ramPtr]);
    }
}

/* Load initial ram depending on region */
static void InitRam(unsigned char isPal)
{
    unsigned char i;

    if (!isPal) {
        for (i = 0; i < 32; i++) {
            _CicMem[i] = _CicRamInitNtsc[i];
        }
    } else {
        for (i = 0; i < 32; i++) {
            _CicMem[i] = _CicRamInitPal[i];
        }
    }
}

static void cic_run(void)
{
    unsigned char isPal;

    cic_in_count = 0;
    cic_out_count = 0;

    // Reset the state
    memset(_CicMem, 0, sizeof(_CicMem));
    memset(_6105Mem, 0, sizeof(_6105Mem));

#ifdef DEBUG_INFO
    cart_printf("CIC Emulator core running!\n");

#ifndef N64CART_RP2040_PICO
    if (gpio_get(N64_NMI) == 0) {
        cart_printf("N64 NMI low\n");
    }
#endif
#endif

    // Wait for reset to be released
    while (gpio_get(N64_COLD_RESET) == 0) {
        if (cart_reboot_requested()) {
            cart_reboot();
        }
        tight_loop_contents();
    }
#ifdef DEBUG_INFO
    cart_printf("N64 COLD RESET\n");
#endif

    cic_dclk_edges = 0;
    cic_last_dclk_us = 0;
    cic_authenticated = false;
    cic_region_mismatch = false;
    cic_nmi_active = false;
    n64_pi_reset_rom_seen();

    // read the region setting
    isPal = cic_region_pal;

    // send out the corresponding id
    unsigned char hello = 0x1;
    if (isPal) {
        hello |= 0x4;
    }

    // printf("W: %02X\n", hello);
    WriteNibble(hello);
    if (cic_region_mismatch || !check_running()) {
        goto cic_exit;
    }

    // encode and send the seed
    WriteSeed();
    if (cic_region_mismatch || !check_running()) {
        goto cic_exit;
    }

    // encode and send the checksum
    WriteChecksum();
    if (cic_region_mismatch || !check_running()) {
        goto cic_exit;
    }

    // init the ram corresponding to the region
    InitRam(isPal);

    // read the initial values from the PIF
    _CicMem[0x01] = ReadNibble();
    if (cic_region_mismatch || !check_running()) {
        goto cic_exit;
    }
    _CicMem[0x11] = ReadNibble();
    if (cic_region_mismatch || !check_running()) {
        goto cic_exit;
    }

    uint32_t compare_count = 0;
    while (check_running()) {
        // read mode (2 bit)
        unsigned char cmd = 0;
        cmd |= (ReadBit() << 1);
        cmd |= ReadBit();
        if (cic_region_mismatch || !check_running()) {
            break;
        }
        switch (cmd) {
        case 0:
            // 00 (compare)
            CompareMode(isPal);
            if (!cic_region_mismatch && check_running()) {
                compare_count++;
                if (compare_count >= 2) {
                    cic_authenticated = true;
                }
            }
            break;

        case 2:
            // 10 (6105)
            Cic6105Mode();
            break;

        case 3:
            // 11 (reset)
            WriteBit(0);
            break;

        case 1:
        // 01 (die)
        default:
#if CONFIG_CIC_AUTO_REGION
            if (!cic_authenticated && !n64_pi_rom_seen() && cart_core1_rom_ok() &&
                    cic_dclk_edges >= CIC_MISMATCH_MIN_EDGES &&
                    gpio_get(N64_COLD_RESET) != 0 && !cart_reboot_requested()) {
                cic_region_mismatch = true;
                goto cic_exit;
            }
#endif
            return;
        }
    }

cic_exit:
#if CONFIG_CIC_AUTO_REGION
    if (cic_region_mismatch) {
        /* Confirm console is still powered on (not collapsing during power-off) */
        bool stable = true;
        uint32_t t0 = cart_time_us_32();
        while ((uint32_t)(cart_time_us_32() - t0) < CIC_RESET_DEBOUNCE_US) {
            if (gpio_get(N64_COLD_RESET) == 0 || cart_reboot_requested()) {
                stable = false;
                break;
            }
        }
        if (stable) {
            uint8_t next_region = isPal ? REGION_NTSC : REGION_PAL;
            cart_printf("CIC region mismatch (%s), switching to %s (power-cycle console)\n",
                        isPal ? "PAL" : "NTSC", next_region ? "PAL" : "NTSC");
            cic_region_pal = next_region;
            cic_save_region(next_region);

            bool led_on = true;
            uint64_t blink_us = cart_time_us_64();
            cic_set_mismatch_led(led_on);

            while (gpio_get(N64_COLD_RESET) != 0 && !cart_reboot_requested()) {
                if (gpio_get(N64_CIC_DCLK) == 0) {
                    cic_set_mismatch_led(false);
                    return;
                }
                uint64_t now = cart_time_us_64();
                if (now - blink_us >= 250000ull) {
                    blink_us = now;
                    led_on = !led_on;
                    cic_set_mismatch_led(led_on);
                }
            }
            cic_set_mismatch_led(false);
        }
    }
#endif

#ifdef DEBUG_INFO
    cart_printf("CIC Emulator core finished!\n");
#endif

    cart_reboot();
}

void cic_main(void)
{
    while (1) {
        int cic_cfg = 0;
        _CicSeed = cic_data[cic_cfg].CicSeed;
        _CicChecksum = cic_data[cic_cfg].CicChecksum;

        cic_run();
    }
}
