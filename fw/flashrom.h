#pragma once

#include <stdint.h>

#include "hardware/regs/pads_qspi.h"
#include "hardware/structs/ssi.h"
#include "hardware/structs/ioqspi.h"

inline void xxx_hw_xor_bits(io_rw_32 *addr, uint32_t mask)
{
    *(io_rw_32 *) hw_xor_alias_untyped((volatile void *)addr) = mask;
}

inline void xxx_hw_write_masked(io_rw_32 *addr, uint32_t values, uint32_t write_mask)
{
    xxx_hw_xor_bits(addr, (*addr ^ values) & write_mask);
}

void inline flash_cs_force(bool high)
{
    uint32_t field_val = high ? IO_QSPI_GPIO_QSPI_SS_CTRL_OUTOVER_VALUE_HIGH : IO_QSPI_GPIO_QSPI_SS_CTRL_OUTOVER_VALUE_LOW;
    xxx_hw_write_masked(&ioqspi_hw->io[1].ctrl, field_val << IO_QSPI_GPIO_QSPI_SS_CTRL_OUTOVER_LSB,
                        IO_QSPI_GPIO_QSPI_SS_CTRL_OUTOVER_BITS);
}

void flash_exit_xip_spi_mode(void);

void flash_read_jedec_id(uint8_t *mf, uint16_t *id);

void flash_spi_mode(void);

void flash_config(void);

void flash_wait_ready(void);

bool flash_erase_sector(uint32_t addr);

bool flash_write_page(uint32_t addr, const uint8_t * buffer);

bool flash_write_sector(uint32_t addr, uint8_t * buffer);

bool flash_read(uint32_t addr, uint8_t * buffer, uint32_t len);

uint8_t flash_read8(uint32_t addr);

uint16_t flash_read16(uint32_t addr);

uint32_t flash_read32(uint32_t addr);

#ifdef PICO_BOOT_STAGE2_CHOOSE_MX66L
#define MODE_CONTINUOS_READ 0xf0
#endif

#ifndef MODE_CONTINUOS_READ
#define MODE_CONTINUOS_READ 0xa0
#endif

#ifndef FLASH_QUAD_BURST_WORDS
#define FLASH_QUAD_BURST_WORDS 8
#endif

void flash_quad_gpio_init(void);

void flash_quad_cont_read_mode(void);

void flash_quad_read(uint32_t addr, uint8_t * buffer, uint32_t len);

static inline void flash_quad_burst_drain(void)
{
    uint32_t sr;
    do {
        sr = ssi_hw->sr;
        if (sr & SSI_SR_RFNE_BITS) {
            (void)ssi_hw->dr0;
        }
    } while (!(sr & SSI_SR_TFE_BITS) || (sr & (SSI_SR_BUSY_BITS | SSI_SR_RFNE_BITS)));
}

static inline void flash_quad_burst_start(uint32_t addr, uint32_t ndf, uint32_t *cur_ndf)
{
    while (!(ssi_hw->sr & SSI_SR_TFE_BITS) || (ssi_hw->sr & SSI_SR_BUSY_BITS)) {
    }

    if (ndf != *cur_ndf) {
        ssi_hw->ssienr = 0;
        ssi_hw->ctrlr1 = ndf;
        ssi_hw->ssienr = 1;
        *cur_ndf = ndf;
    }

#if defined(DISABLE_FLASH_ADDR_32) && (DISABLE_FLASH_ADDR_32 == 1)
    ssi_hw->dr0 = (addr << 8) | MODE_CONTINUOS_READ;
#else
    ssi_hw->dr0 = addr;
    ssi_hw->dr0 = MODE_CONTINUOS_READ;
#endif
}

static inline uint16_t flash_quad_burst_get16(void)
{
    while (!(ssi_hw->sr & SSI_SR_RFNE_BITS)) {
    }
    return ssi_hw->dr0;
}

uint16_t inline flash_quad_read16(uint32_t addr)
{
#if defined(DISABLE_FLASH_ADDR_32) && (DISABLE_FLASH_ADDR_32 == 1)
    ssi_hw->dr0 = (addr << 8) | MODE_CONTINUOS_READ;
#else
    ssi_hw->dr0 = addr;
    ssi_hw->dr0 = MODE_CONTINUOS_READ;
#endif

    while (!(ssi_hw->sr & SSI_SR_RFNE_BITS)) {
    }
    return ssi_hw->dr0;
}

static inline void flash_quad_exit_cont_read_mode(void)
{
    flash_quad_burst_drain();

#if defined(DISABLE_FLASH_ADDR_32) && (DISABLE_FLASH_ADDR_32 == 1)
    ssi_hw->dr0 = 0x0;
#else
    ssi_hw->dr0 = 0x0;
    ssi_hw->dr0 = 0x0;
#endif

    flash_quad_burst_drain();
}
