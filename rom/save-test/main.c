#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <libdragon.h>

#define PI_ROM_BASE       0x10000000u
#define PI_SAVE_BASE      0x08000000u
#define PI_FRAM_CMD       0x08010000u

#define DOM2_LAT (*(volatile uint32_t *)0xa4600024)
#define DOM2_PWD (*(volatile uint32_t *)0xa4600028)
#define DOM2_PGS (*(volatile uint32_t *)0xa460002c)
#define DOM2_RLS (*(volatile uint32_t *)0xa4600030)

#define SRAM_32K_SIZE     32768u
#define SRAM_96K_SIZE     98304u
#define SRAM_128K_SIZE    131072u

#define FRAM_SIZE         131072u
#define FRAM_PAGE_SIZE    128u
#define FRAM_PAGES        (FRAM_SIZE / FRAM_PAGE_SIZE)
#define FRAM_SECTOR_PAGES 128u
#define FRAM_SECTOR_SIZE  (FRAM_SECTOR_PAGES * FRAM_PAGE_SIZE)

#define FRAM_CMD_CHIP_ERASE    0x3c000000u
#define FRAM_CMD_SECTOR_ERASE  0x4b000000u
#define FRAM_CMD_EXEC_ERASE    0x78000000u
#define FRAM_CMD_PROGRAM_PAGE  0xa5000000u
#define FRAM_CMD_PAGE_PROGRAM  0xb4000000u
#define FRAM_CMD_STATUS        0xd2000000u
#define FRAM_CMD_ID            0xe1000000u
#define FRAM_CMD_READ_ARRAY    0xf0000000u

#define FRAM_ID_TYPE           0x11118001u
#define FRAM_ID_MX_C           0x00c2001eu

static uint8_t tx_buf[SRAM_128K_SIZE] __attribute__((aligned(16)));
static uint8_t rx_buf[SRAM_128K_SIZE] __attribute__((aligned(16)));
static uint8_t page_buf[256] __attribute__((aligned(16)));

static uint32_t pattern_word(uint32_t seed, uint32_t index)
{
    uint32_t x = (index ^ seed) + 0x9e3779b9u;
    x ^= x >> 16;
    x *= 0x85ebca6bu;
    x ^= x >> 13;
    x *= 0xc2b2ae35u;
    return x ^ (x >> 16);
}

static void fill_pattern(uint8_t *buf, uint32_t len, uint32_t magic, uint32_t seed)
{
    uint32_t *words = (uint32_t *)buf;
    uint32_t count = len / 4;
    if (count >= 2) {
        words[0] = magic;
        words[1] = seed;
    }
    for (uint32_t i = 2; i < count; i++) {
        words[i] = pattern_word(seed, i);
    }
}

static bool verify_pattern(const uint8_t *buf, uint32_t len, uint32_t magic, uint32_t seed,
                           uint32_t *bad_off, uint32_t *exp_val, uint32_t *act_val)
{
    const uint32_t *words = (const uint32_t *)buf;
    uint32_t count = len / 4;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t expected = (i == 0) ? magic : ((i == 1) ? seed : pattern_word(seed, i));
        uint32_t actual = words[i];
        if (actual != expected) {
            if (bad_off) {
                *bad_off = i * 4;
            }
            if (exp_val) {
                *exp_val = expected;
            }
            if (act_val) {
                *act_val = actual;
            }
            return false;
        }
    }
    return true;
}

static bool verify_filled(const uint8_t *buf, uint32_t len, uint8_t byte_val,
                          uint32_t *bad_off, uint8_t *act_val)
{
    for (uint32_t i = 0; i < len; i++) {
        if (buf[i] != byte_val) {
            if (bad_off) {
                *bad_off = i;
            }
            if (act_val) {
                *act_val = buf[i];
            }
            return false;
        }
    }
    return true;
}

static void set_dom2_timings(uint32_t lat, uint32_t pwd, uint32_t pgs, uint32_t rls)
{
    dma_wait();
    DOM2_LAT = lat;
    DOM2_PWD = pwd;
    DOM2_PGS = pgs;
    DOM2_RLS = rls;
}

static void pi_dma_write(uint32_t pi_addr, const void *src, uint32_t len)
{
    uint32_t aligned = (len + 15u) & ~15u;
    data_cache_hit_writeback(src, aligned);
    dma_write_raw_async(src, pi_addr, len);
    dma_wait();
}

static void pi_dma_read(void *dst, uint32_t pi_addr, uint32_t len)
{
    uint32_t aligned = (len + 15u) & ~15u;
    memset(dst, 0x5a, aligned);
    data_cache_hit_writeback_invalidate(dst, aligned);
    dma_read_raw_async(dst, pi_addr, len);
    dma_wait();
}

static bool check_rom_header_intact(void)
{
    uint32_t hdr = io_read(PI_ROM_BASE);
    if (hdr != 0x80371240u) {
        printf("  FAIL: ROM header corrupted! Got %08" PRIX32 "\n", hdr);
        return false;
    }
    return true;
}

/* ---------------- FlashRAM helpers (OLD_FLASH / MX29L1100) ---------------- */

static void fram_setup_dom2(void)
{
    set_dom2_timings(0x05, 0x0c, 0x0f, 0x02);
}

static uint8_t fram_read_status(uint32_t addr)
{
    io_write(PI_FRAM_CMD, FRAM_CMD_STATUS);
    return (uint8_t)(io_read(addr) & 0xffu);
}

static void fram_clear_status(void)
{
    io_write(PI_FRAM_CMD, FRAM_CMD_STATUS);
    io_write(PI_SAVE_BASE, 0);
}

static bool fram_wait_status(uint8_t expect, uint32_t status_addr, uint32_t timeout_ms, uint8_t *got)
{
    uint64_t deadline = get_ticks() + TICKS_FROM_MS(timeout_ms);
    uint8_t st = 0;
    do {
        st = fram_read_status(status_addr);
        if (st == expect) {
            if (got) {
                *got = st;
            }
            return true;
        }
    } while (get_ticks() < deadline);
    if (got) {
        *got = st;
    }
    return false;
}

static bool fram_read_id(uint32_t *id0_dma, uint32_t *id1_dma, uint32_t *id0_cpu, uint32_t *id1_cpu)
{
    uint32_t id_buf[4] __attribute__((aligned(16)));
    io_write(PI_FRAM_CMD, FRAM_CMD_ID);
    pi_dma_read(id_buf, PI_SAVE_BASE, 8);
    *id0_dma = id_buf[0];
    *id1_dma = id_buf[1];

    io_write(PI_FRAM_CMD, FRAM_CMD_ID);
    *id0_cpu = io_read(PI_SAVE_BASE);
    *id1_cpu = io_read(PI_SAVE_BASE + 4);
    return (*id0_dma == FRAM_ID_TYPE && *id1_dma == FRAM_ID_MX_C);
}

static void fram_read_pages(uint8_t *dst, uint32_t start_page, uint32_t page_count)
{
    io_write(PI_FRAM_CMD, FRAM_CMD_READ_ARRAY);
    for (uint32_t i = 0; i < page_count; i++) {
        /* OLD_FLASH (0x00C2001E) uses 16-bit word addressing: page * 64 */
        uint32_t pi_addr = PI_SAVE_BASE + ((start_page + i) * (FRAM_PAGE_SIZE / 2));
        pi_dma_read(dst + i * FRAM_PAGE_SIZE, pi_addr, FRAM_PAGE_SIZE);
    }
}

static bool fram_program_page(uint32_t page, const uint8_t *src, uint8_t *last_status)
{
    io_write(PI_FRAM_CMD, FRAM_CMD_PAGE_PROGRAM);
    pi_dma_write(PI_SAVE_BASE, src, FRAM_PAGE_SIZE);
    io_write(PI_FRAM_CMD, FRAM_CMD_PROGRAM_PAGE | (page & 0x3ffu));
    bool ok = fram_wait_status(0x04, PI_SAVE_BASE, 200, last_status);
    fram_clear_status();
    return ok;
}

static const char *describe_initial_state(const uint8_t *buf, uint32_t len, uint32_t magic, uint32_t seed)
{
    if (verify_pattern(buf, len, magic, seed, NULL, NULL, NULL)) {
        return "PERSISTENCE MATCH (saved OK!)";
    }
    if (verify_filled(buf, len, 0xff, NULL, NULL)) {
        return "ALL 0xFF (clean erased)";
    }
    if (verify_filled(buf, len, 0x00, NULL, NULL)) {
        return "ALL 0x00 (zeroed)";
    }
    return "OTHER DATA (non-empty)";
}

/* ---------------- Test 1: SRAM 256Kbit (32 KB) ---------------- */

static void test_sram_32k(bool verify_only)
{
    const uint32_t magic = 0x53523332u; /* "SR32" */
    const uint32_t persist_seed = 0x11223344u;
    uint32_t bad_off = 0, exp_val = 0, act_val = 0;

    set_dom2_timings(0x05, 0x0c, 0x0d, 0x02);
    pi_dma_read(rx_buf, PI_SAVE_BASE, SRAM_32K_SIZE);
    printf("Initial 32K: %s\n", describe_initial_state(rx_buf, SRAM_32K_SIZE, magic, persist_seed));
    if (verify_only) {
        if (!verify_pattern(rx_buf, SRAM_32K_SIZE, magic, persist_seed, &bad_off, &exp_val, &act_val)) {
            printf("  Mismatch @ %05" PRIX32 ": exp %08" PRIX32 " got %08" PRIX32 "\n", bad_off, exp_val, act_val);
        }
        return;
    }

    printf("1) Full 32K DMA write/read... ");
    console_render();
    fill_pattern(tx_buf, SRAM_32K_SIZE, magic, 0xa1b2c3d4u);
    pi_dma_write(PI_SAVE_BASE, tx_buf, SRAM_32K_SIZE);
    pi_dma_read(rx_buf, PI_SAVE_BASE, SRAM_32K_SIZE);
    if (!verify_pattern(rx_buf, SRAM_32K_SIZE, magic, 0xa1b2c3d4u, &bad_off, &exp_val, &act_val)) {
        printf("FAIL @ %05" PRIX32 " exp %08" PRIX32 " got %08" PRIX32 "\n", bad_off, exp_val, act_val);
        return;
    }
    printf("OK\n");

    printf("2) Unaligned +2 DMA + CPU IO... ");
    console_render();
    io_write(PI_SAVE_BASE + 0x100, 0xdeadbeefu);
    if (io_read(PI_SAVE_BASE + 0x100) != 0xdeadbeefu) {
        printf("FAIL CPU IO\n");
        return;
    }
    for (uint32_t i = 0; i < 64; i++) {
        page_buf[i] = (uint8_t)(0xc0u ^ i);
    }
    pi_dma_write(PI_SAVE_BASE + 0x202, page_buf, 64);
    pi_dma_read(rx_buf, PI_SAVE_BASE + 0x202, 64);
    if (memcmp(page_buf, rx_buf, 64) != 0) {
        printf("FAIL +2 DMA\n");
        return;
    }
    printf("OK\n");

    printf("3) Write 32K persistence pattern... ");
    console_render();
    fill_pattern(tx_buf, SRAM_32K_SIZE, magic, persist_seed);
    pi_dma_write(PI_SAVE_BASE, tx_buf, SRAM_32K_SIZE);
    pi_dma_read(rx_buf, PI_SAVE_BASE, SRAM_32K_SIZE);
    if (!verify_pattern(rx_buf, SRAM_32K_SIZE, magic, persist_seed, &bad_off, &exp_val, &act_val)) {
        printf("FAIL @ %05" PRIX32 "\n", bad_off);
        return;
    }
    if (!check_rom_header_intact()) {
        return;
    }
    printf("OK\n\nALL SRAM 256K TESTS PASSED!\nPress Reset to test save persistence.\n");
}

/* ---------------- Test 2: SRAM 768Kbit (96 KB, 3 banks) ---------------- */

static void test_sram_96k(bool verify_only)
{
    static const uint32_t bank_addrs[3] = { 0x08000000u, 0x08040000u, 0x08080000u };
    static const uint32_t bank_seeds[3] = { 0x31000001u, 0x32000002u, 0x33000003u };
    const uint32_t magic = 0x53523936u; /* "SR96" */
    uint32_t bad_off = 0, exp_val = 0, act_val = 0;

    set_dom2_timings(0x05, 0x0c, 0x0d, 0x02);
    for (int b = 0; b < 3; b++) {
        pi_dma_read(rx_buf, bank_addrs[b], SRAM_32K_SIZE);
        printf("Init Bank %d: %s\n", b, describe_initial_state(rx_buf, SRAM_32K_SIZE, magic, bank_seeds[b]));
        if (verify_only && !verify_pattern(rx_buf, SRAM_32K_SIZE, magic, bank_seeds[b], &bad_off, &exp_val, &act_val)) {
            printf("  B%d mismatch @ %05" PRIX32 ": exp %08" PRIX32 " got %08" PRIX32 "\n", b, bad_off, exp_val, act_val);
        }
    }
    if (verify_only) {
        return;
    }

    printf("1) Write/verify 3x32K banks... ");
    console_render();
    for (int b = 0; b < 3; b++) {
        fill_pattern(tx_buf, SRAM_32K_SIZE, magic, bank_seeds[b] ^ 0x55555555u);
        pi_dma_write(bank_addrs[b], tx_buf, SRAM_32K_SIZE);
    }
    for (int b = 0; b < 3; b++) {
        pi_dma_read(rx_buf, bank_addrs[b], SRAM_32K_SIZE);
        if (!verify_pattern(rx_buf, SRAM_32K_SIZE, magic, bank_seeds[b] ^ 0x55555555u, &bad_off, &exp_val, &act_val)) {
            printf("FAIL B%d @ %05" PRIX32 "\n", b, bad_off);
            return;
        }
    }
    printf("OK\n");

    printf("2) Bank wrap + ROM lookup guard... ");
    console_render();
    memset(page_buf, 0xaa, 256);
    /* Cross end of bank 1 (32K) - must wrap inside bank 1, not touch bank 2 */
    pi_dma_write(0x08047f80u, page_buf, 256);
    pi_dma_read(rx_buf, bank_addrs[2], 256);
    if (!verify_pattern(rx_buf, 256, magic, bank_seeds[2] ^ 0x55555555u, &bad_off, &exp_val, &act_val)) {
        printf("FAIL: Bank 1 overflowed into Bank 2!\n");
        return;
    }
    /* Cross end of bank 3 (128K) - must not corrupt pi_rom_lookup */
    pi_dma_write(0x080c7f80u, page_buf, 256);
    if (!check_rom_header_intact()) {
        return;
    }
    printf("OK\n");

    printf("3) Write 96K persistence pattern... ");
    console_render();
    for (int b = 0; b < 3; b++) {
        fill_pattern(tx_buf, SRAM_32K_SIZE, magic, bank_seeds[b]);
        pi_dma_write(bank_addrs[b], tx_buf, SRAM_32K_SIZE);
    }
    for (int b = 0; b < 3; b++) {
        pi_dma_read(rx_buf, bank_addrs[b], SRAM_32K_SIZE);
        if (!verify_pattern(rx_buf, SRAM_32K_SIZE, magic, bank_seeds[b], &bad_off, &exp_val, &act_val)) {
            printf("FAIL B%d @ %05" PRIX32 "\n", b, bad_off);
            return;
        }
    }
    printf("OK\n\nALL SRAM 768K TESTS PASSED!\nPress Reset to test save persistence.\n");
}

/* ---------------- Test 3: SRAM 1Mbit (128 KB) ---------------- */

static void test_sram_128k(bool verify_only)
{
    const uint32_t magic = 0x5352314du; /* "SR1M" */
    const uint32_t persist_seed = 0x88776655u;
    uint32_t bad_off = 0, exp_val = 0, act_val = 0;

    set_dom2_timings(0x05, 0x0c, 0x0d, 0x02);
    pi_dma_read(rx_buf, PI_SAVE_BASE, SRAM_128K_SIZE);
    printf("Initial 128K: %s\n", describe_initial_state(rx_buf, SRAM_128K_SIZE, magic, persist_seed));
    if (verify_only) {
        if (!verify_pattern(rx_buf, SRAM_128K_SIZE, magic, persist_seed, &bad_off, &exp_val, &act_val)) {
            printf("  Mismatch @ %05" PRIX32 ": exp %08" PRIX32 " got %08" PRIX32 "\n", bad_off, exp_val, act_val);
        }
        return;
    }

    printf("1) Full 128K DMA write/read... ");
    console_render();
    fill_pattern(tx_buf, SRAM_128K_SIZE, magic, 0x44332211u);
    pi_dma_write(PI_SAVE_BASE, tx_buf, SRAM_128K_SIZE);
    pi_dma_read(rx_buf, PI_SAVE_BASE, SRAM_128K_SIZE);
    if (!verify_pattern(rx_buf, SRAM_128K_SIZE, magic, 0x44332211u, &bad_off, &exp_val, &act_val)) {
        printf("FAIL @ %05" PRIX32 " exp %08" PRIX32 " got %08" PRIX32 "\n", bad_off, exp_val, act_val);
        return;
    }
    printf("OK\n");

    printf("2) 128K boundary wrap + ROM guard... ");
    console_render();
    memset(page_buf, 0xee, 256);
    pi_dma_write(0x0801ff80u, page_buf, 256);
    if (!check_rom_header_intact()) {
        return;
    }
    pi_dma_read(rx_buf, PI_SAVE_BASE, 128);
    uint8_t act_byte = 0;
    if (!verify_filled(rx_buf, 128, 0xee, &bad_off, &act_byte)) {
        printf("FAIL wrap @ %02" PRIX32 " got %02X\n", bad_off, act_byte);
        return;
    }
    printf("OK\n");

    printf("3) Write 128K persistence pattern... ");
    console_render();
    fill_pattern(tx_buf, SRAM_128K_SIZE, magic, persist_seed);
    pi_dma_write(PI_SAVE_BASE, tx_buf, SRAM_128K_SIZE);
    pi_dma_read(rx_buf, PI_SAVE_BASE, SRAM_128K_SIZE);
    if (!verify_pattern(rx_buf, SRAM_128K_SIZE, magic, persist_seed, &bad_off, &exp_val, &act_val)) {
        printf("FAIL @ %05" PRIX32 "\n", bad_off);
        return;
    }
    printf("OK\n\nALL SRAM 1M TESTS PASSED!\nPress Reset to test save persistence.\n");
}

/* ---------------- Test 4: FlashRAM 1Mbit (128 KB) ---------------- */

static void test_flashram(bool verify_only)
{
    const uint32_t magic = 0x4652414du; /* "FRAM" */
    const uint32_t persist_seed = 0xf1a54321u;
    uint32_t id0_dma = 0, id1_dma = 0, id0_cpu = 0, id1_cpu = 0;
    uint32_t bad_off = 0, exp_val = 0, act_val = 0;
    uint8_t st = 0, act_byte = 0;

    fram_setup_dom2();

    printf("1) Silicon ID (DMA + 2xCPU x50)... ");
    console_render();
    for (int i = 0; i < 50; i++) {
        /* Alternate ROM read before ID to stress ROM->DOM2 transition */
        if (i & 1) {
            (void)io_read(PI_ROM_BASE);
        }
        if (!fram_read_id(&id0_dma, &id1_dma, &id0_cpu, &id1_cpu)) {
            printf("FAIL #%d\n  DMA: %08" PRIX32 " %08" PRIX32 " (Is FRAM mode selected?)\n", i, id0_dma, id1_dma);
            return;
        }
        if (id0_cpu != FRAM_ID_TYPE || id1_cpu != FRAM_ID_MX_C) {
            printf("FAIL CPU ID #%d\n  CPU: %08" PRIX32 " %08" PRIX32 "\n", i, id0_cpu, id1_cpu);
            return;
        }
    }
    printf("OK (%08" PRIX32 " %08" PRIX32 ")\n", id0_dma, id1_dma);

    fram_read_pages(rx_buf, 0, FRAM_PAGES);
    printf("Initial 128K: %s\n", describe_initial_state(rx_buf, FRAM_SIZE, magic, persist_seed));
    if (verify_only) {
        if (!verify_pattern(rx_buf, FRAM_SIZE, magic, persist_seed, &bad_off, &exp_val, &act_val)) {
            printf("  Mismatch @ %05" PRIX32 ": exp %08" PRIX32 " got %08" PRIX32 "\n", bad_off, exp_val, act_val);
        }
        return;
    }

    printf("2) CHIP_ERASE + status poll... ");
    console_render();
    io_write(PI_FRAM_CMD, FRAM_CMD_CHIP_ERASE);
    io_write(PI_FRAM_CMD, FRAM_CMD_EXEC_ERASE);
    if (!fram_wait_status(0x08, PI_SAVE_BASE, 500, &st)) {
        printf("FAIL status %02X\n", st);
        return;
    }
    fram_clear_status();
    if (fram_read_status(PI_SAVE_BASE) != 0x00) {
        printf("FAIL clear status\n");
        return;
    }
    fram_read_pages(rx_buf, 0, FRAM_PAGES);
    if (!verify_filled(rx_buf, FRAM_SIZE, 0xff, &bad_off, &act_byte)) {
        printf("FAIL not 0xFF @ %05" PRIX32 " got %02X\n", bad_off, act_byte);
        return;
    }
    printf("OK\n");

    printf("3) Program + verify all 1024 pages... ");
    console_render();
    fill_pattern(tx_buf, FRAM_SIZE, magic, 0x2468ace0u);
    for (uint32_t p = 0; p < FRAM_PAGES; p++) {
        if (!fram_program_page(p, tx_buf + p * FRAM_PAGE_SIZE, &st)) {
            printf("FAIL prog p%" PRIu32 " st=%02X\n", p, st);
            return;
        }
    }
    fram_read_pages(rx_buf, 0, FRAM_PAGES);
    if (!verify_pattern(rx_buf, FRAM_SIZE, magic, 0x2468ace0u, &bad_off, &exp_val, &act_val)) {
        printf("FAIL @ %05" PRIX32 " exp %08" PRIX32 " got %08" PRIX32 "\n", bad_off, exp_val, act_val);
        return;
    }
    printf("OK\n");

    printf("4) SECTOR_ERASE 16K (sector 3)... ");
    console_render();
    /* Pass unaligned page inside sector 3 (384 + 17 = 401) to test 0x380 alignment */
    io_write(PI_FRAM_CMD, FRAM_CMD_SECTOR_ERASE | 401u);
    io_write(PI_FRAM_CMD, FRAM_CMD_EXEC_ERASE);
    /* Also verify status read via 0x08010000 */
    if (!fram_wait_status(0x08, PI_FRAM_CMD, 500, &st)) {
        printf("FAIL status@08010000=%02X\n", st);
        return;
    }
    fram_clear_status();
    fram_read_pages(rx_buf, 0, FRAM_PAGES);
    if (!verify_filled(rx_buf + 3 * FRAM_SECTOR_SIZE, FRAM_SECTOR_SIZE, 0xff, &bad_off, &act_byte)) {
        printf("FAIL sec3 not 0xFF @ +%04" PRIX32 " got %02X\n", bad_off, act_byte);
        return;
    }
    /* Neighbor sectors 2 and 4 must remain intact */
    if (memcmp(rx_buf + 2 * FRAM_SECTOR_SIZE, tx_buf + 2 * FRAM_SECTOR_SIZE, FRAM_SECTOR_SIZE) != 0 ||
            memcmp(rx_buf + 4 * FRAM_SECTOR_SIZE, tx_buf + 4 * FRAM_SECTOR_SIZE, FRAM_SECTOR_SIZE) != 0) {
        printf("FAIL neighbor sector corrupted!\n");
        return;
    }
    printf("OK\n");

    printf("5) CHIP_ERASE without status poll... ");
    console_render();
    io_write(PI_FRAM_CMD, FRAM_CMD_CHIP_ERASE);
    io_write(PI_FRAM_CMD, FRAM_CMD_EXEC_ERASE);
    wait_ms(2);
    fram_read_pages(rx_buf, 0, FRAM_PAGES);
    if (!verify_filled(rx_buf, FRAM_SIZE, 0xff, &bad_off, &act_byte)) {
        printf("FAIL @ %05" PRIX32 " got %02X\n", bad_off, act_byte);
        return;
    }
    printf("OK\n");

    printf("6) flash_buffer overflow guard... ");
    console_render();
    memset(page_buf, 0x77, sizeof(page_buf));
    io_write(PI_FRAM_CMD, FRAM_CMD_PAGE_PROGRAM);
    pi_dma_write(PI_SAVE_BASE + 0x40, page_buf, 256);
    io_write(PI_FRAM_CMD, FRAM_CMD_READ_ARRAY);
    pi_dma_write(PI_SAVE_BASE + 0x400, page_buf, 128);
    if (!fram_read_id(&id0_dma, &id1_dma, &id0_cpu, &id1_cpu) || !check_rom_header_intact()) {
        printf("FAIL Core1 state corrupted!\n");
        return;
    }
    printf("OK\n");

    printf("7) Write 128K persistence pattern... ");
    console_render();
    io_write(PI_FRAM_CMD, FRAM_CMD_CHIP_ERASE);
    io_write(PI_FRAM_CMD, FRAM_CMD_EXEC_ERASE);
    if (!fram_wait_status(0x08, PI_SAVE_BASE, 500, &st)) {
        printf("FAIL erase st=%02X\n", st);
        return;
    }
    fram_clear_status();
    fill_pattern(tx_buf, FRAM_SIZE, magic, persist_seed);
    for (uint32_t p = 0; p < FRAM_PAGES; p++) {
        if (!fram_program_page(p, tx_buf + p * FRAM_PAGE_SIZE, &st)) {
            printf("FAIL prog p%" PRIu32 "\n", p);
            return;
        }
    }
    fram_read_pages(rx_buf, 0, FRAM_PAGES);
    if (!verify_pattern(rx_buf, FRAM_SIZE, magic, persist_seed, &bad_off, &exp_val, &act_val)) {
        printf("FAIL @ %05" PRIX32 "\n", bad_off);
        return;
    }
    printf("OK\n\nALL FLASHRAM TESTS PASSED!\nPress Reset to test .fla persistence.\n");
}

/* ---------------- Test 5 & 6: EEPROM 4Kbit / 16Kbit ---------------- */

static void test_eeprom(bool is_16k, bool verify_only)
{
    const uint32_t size = is_16k ? 2048u : 512u;
    const uint32_t blocks = size / EEPROM_BLOCK_SIZE;
    const uint32_t magic = is_16k ? 0x45453136u : 0x4545344bu; /* "EE16" / "EE4K" */
    const uint32_t persist_seed = is_16k ? 0x16161616u : 0x04040404u;
    const eeprom_type_t expected_type = is_16k ? EEPROM_16K : EEPROM_4K;
    uint32_t bad_off = 0, exp_val = 0, act_val = 0;

    eeprom_type_t detected = eeprom_present();
    printf("1) Probe EEPROM... detected=%s (%u blocks)\n",
           detected == EEPROM_16K ? "16K" : (detected == EEPROM_4K ? "4K" : "NONE"),
           (unsigned)eeprom_total_blocks());
    if (detected != expected_type) {
        printf("  FAIL: expected %s (select EEP %s via C-Up in menu!)\n",
               is_16k ? "16K" : "4K", is_16k ? "16K" : "4K");
        return;
    }

    for (uint32_t b = 0; b < blocks; b++) {
        eeprom_read((uint8_t)b, rx_buf + b * EEPROM_BLOCK_SIZE);
    }
    printf("Initial %u B: %s\n", (unsigned)size, describe_initial_state(rx_buf, size, magic, persist_seed));
    if (verify_only) {
        if (!verify_pattern(rx_buf, size, magic, persist_seed, &bad_off, &exp_val, &act_val)) {
            printf("  Mismatch @ %04" PRIX32 ": exp %08" PRIX32 " got %08" PRIX32 "\n", bad_off, exp_val, act_val);
        }
        return;
    }

    printf("2) Write/read all %u blocks... ", (unsigned)blocks);
    console_render();
    fill_pattern(tx_buf, size, magic, 0x99887766u);
    for (uint32_t b = 0; b < blocks; b++) {
        eeprom_write((uint8_t)b, tx_buf + b * EEPROM_BLOCK_SIZE);
    }
    memset(rx_buf, 0x5a, size);
    for (uint32_t b = 0; b < blocks; b++) {
        eeprom_read((uint8_t)b, rx_buf + b * EEPROM_BLOCK_SIZE);
    }
    if (!verify_pattern(rx_buf, size, magic, 0x99887766u, &bad_off, &exp_val, &act_val)) {
        printf("FAIL @ %04" PRIX32 " exp %08" PRIX32 " got %08" PRIX32 "\n", bad_off, exp_val, act_val);
        return;
    }
    printf("OK\n");

    printf("3) Write persistence pattern... ");
    console_render();
    fill_pattern(tx_buf, size, magic, persist_seed);
    for (uint32_t b = 0; b < blocks; b++) {
        eeprom_write((uint8_t)b, tx_buf + b * EEPROM_BLOCK_SIZE);
    }
    memset(rx_buf, 0x5a, size);
    for (uint32_t b = 0; b < blocks; b++) {
        eeprom_read((uint8_t)b, rx_buf + b * EEPROM_BLOCK_SIZE);
    }
    if (!verify_pattern(rx_buf, size, magic, persist_seed, &bad_off, &exp_val, &act_val)) {
        printf("FAIL @ %04" PRIX32 "\n", bad_off);
        return;
    }
    printf("OK\n\nALL EEPROM %s TESTS PASSED!\nPress Reset to test .eep persistence.\n",
           is_16k ? "16K" : "4K");
}

/* ---------------- Test 7: Joybus RTC (0x06/0x07/0x08) ---------------- */

static void test_rtc(bool verify_only)
{
    rtc_source_t src = rtc_get_source();
    printf("1) Probe RTC... source=%s\n",
           src == RTC_SOURCE_JOYBUS ? "JOYBUS (OK)" : "NONE/SOFT");
    if (src != RTC_SOURCE_JOYBUS) {
        printf("  FAIL: Joybus RTC not detected!\n");
        return;
    }

    (void)rtc_set_source(RTC_SOURCE_JOYBUS);
    time_t t1 = time(NULL);
    struct tm *tm1 = gmtime(&t1);
    if (tm1) {
        printf("   Current: %04d-%02d-%02d %02d:%02d:%02d (wday=%d)\n",
               tm1->tm_year + 1900, tm1->tm_mon + 1, tm1->tm_mday,
               tm1->tm_hour, tm1->tm_min, tm1->tm_sec, tm1->tm_wday);
    }

    printf("2) Tick test (2s)... ");
    console_render();
    wait_ms(2100);
    (void)rtc_set_source(RTC_SOURCE_JOYBUS);
    time_t t2 = time(NULL);
    int delta = (int)(t2 - t1);
    if (delta < 1 || delta > 3) {
        printf("FAIL (delta=%d s)\n", delta);
        return;
    }
    printf("OK (+%d s)\n", delta);

    if (verify_only) {
        printf("\nRTC VERIFY PASSED!\n");
        return;
    }

    printf("3) Write + Feb 28->Mar 1 rollover... ");
    console_render();
    time_t orig = time(NULL);
    uint64_t t_start = get_ticks();

    /* 2026-02-28 23:59:59 UTC/local */
    const time_t test_ts = (time_t)1772323199;
    struct timeval tv = { .tv_sec = test_ts, .tv_usec = 0 };
    if (settimeofday(&tv, NULL) != 0) {
        printf("FAIL settimeofday\n");
        return;
    }

    wait_ms(1300);
    (void)rtc_set_source(RTC_SOURCE_JOYBUS);
    time_t after = time(NULL);
    struct tm *tma = gmtime(&after);
    bool rollover_ok = tma && (tma->tm_year + 1900 == 2026) && (tma->tm_mon + 1 == 3) &&
                       (tma->tm_mday == 1) && (tma->tm_hour == 0) && (tma->tm_min == 0) &&
                       (tma->tm_sec <= 2);

    /* Restore original clock before reporting */
    uint32_t elapsed_ms = (uint32_t)TICKS_TO_MS(get_ticks() - t_start);
    tv.tv_sec = orig + (time_t)((elapsed_ms + 500u) / 1000u);
    tv.tv_usec = 0;
    (void)settimeofday(&tv, NULL);

    if (!rollover_ok) {
        if (tma) {
            printf("FAIL got %04d-%02d-%02d %02d:%02d:%02d\n",
                   tma->tm_year + 1900, tma->tm_mon + 1, tma->tm_mday,
                   tma->tm_hour, tma->tm_min, tma->tm_sec);
        } else {
            printf("FAIL gmtime\n");
        }
        return;
    }
    printf("OK (2026-03-01 00:00:%02d)\n", tma->tm_sec);

    printf("4) Clock restored... ");
    (void)rtc_set_source(RTC_SOURCE_JOYBUS);
    time_t restored = time(NULL);
    struct tm *tmr = gmtime(&restored);
    if (tmr) {
        printf("OK (%04d-%02d-%02d %02d:%02d:%02d)\n",
               tmr->tm_year + 1900, tmr->tm_mon + 1, tmr->tm_mday,
               tmr->tm_hour, tmr->tm_min, tmr->tm_sec);
    } else {
        printf("OK\n");
    }
    printf("\nALL RTC TESTS PASSED!\n");
}

/* ---------------- Interactive Menu ---------------- */

static const char *const menu_items[] = {
    "1. SRAM 256Kbit (32 KB)",
    "2. SRAM 768Kbit (96 KB, 3 banks)",
    "3. SRAM 1Mbit   (128 KB)",
    "4. FlashRAM     (128 KB, MX29L1100)",
    "5. EEPROM 4Kbit (512 B)",
    "6. EEPROM 16Kbit (2048 B)",
    "7. RTC          (Joybus 0x06/0x07/0x08)",
};

#define MENU_COUNT ((int)(sizeof(menu_items) / sizeof(menu_items[0])))

static uint32_t diag_io1, diag_io2, diag_dma, diag_slow;

static void draw_menu(int sel, eeprom_type_t eep_type, bool fram_present, uint32_t id0, uint32_t id1, bool rtc_ok)
{
    console_clear();
    printf("N64cart Save Test Suite\n");
    printf("=======================\n\n");
    printf("DBG @10000: io1=%08" PRIX32 " io2=%08" PRIX32 "\n", diag_io1, diag_io2);
    printf("            dma=%08" PRIX32 " slo=%08" PRIX32 "\n", diag_dma, diag_slow);
    printf("Detected EEPROM  : %s\n",
           eep_type == EEPROM_16K ? "16Kbit (2048 B)" :
           (eep_type == EEPROM_4K ? "4Kbit (512 B)" : "NONE"));
    if (fram_present) {
        printf("Detected FlashRAM: YES (%08" PRIX32 " %08" PRIX32 ")\n", id0, id1);
    } else {
        printf("Detected FlashRAM: NO (SRAM mode)\n");
    }
    if (rtc_ok) {
        time_t now = time(NULL);
        struct tm *tm = gmtime(&now);
        if (tm) {
            printf("Detected RTC     : YES (%04d-%02d-%02d %02d:%02d:%02d)\n\n",
                   tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday,
                   tm->tm_hour, tm->tm_min, tm->tm_sec);
        } else {
            printf("Detected RTC     : YES\n\n");
        }
    } else {
        printf("Detected RTC     : NO\n\n");
    }

    for (int i = 0; i < MENU_COUNT; i++) {
        printf(" %s %s\n", (i == sel) ? ">" : " ", menu_items[i]);
    }

    printf("\n[D-UP/DOWN] Select   [A] Run full test + save\n");
    printf("[B] Verify saved persistence only\n");
    printf("Select matching default save with C-Up in manager.\n");
    console_render();
}

static void run_selected(int sel, bool verify_only)
{
    console_clear();
    printf("%s (%s)\n", menu_items[sel], verify_only ? "VERIFY ONLY" : "FULL TEST");
    printf("----------------------------------------\n\n");
    console_render();

    switch (sel) {
    case 0:
        test_sram_32k(verify_only);
        break;
    case 1:
        test_sram_96k(verify_only);
        break;
    case 2:
        test_sram_128k(verify_only);
        break;
    case 3:
        test_flashram(verify_only);
        break;
    case 4:
        test_eeprom(false, verify_only);
        break;
    case 5:
        test_eeprom(true, verify_only);
        break;
    case 6:
        test_rtc(verify_only);
        break;
    }

    printf("\nPress [A] or [B] to return to menu...\n");
    console_render();

    for (;;) {
        joypad_poll();
        joypad_buttons_t p = joypad_get_buttons_pressed(JOYPAD_PORT_1);
        if (p.a || p.b || p.start) {
            break;
        }
        wait_ms(16);
    }
}

int main(void)
{
    console_init();
    console_set_debug(false);
    console_set_render_mode(RENDER_MANUAL);
    joypad_init();

    eeprom_type_t eep_type = eeprom_present();
    bool rtc_ok = rtc_init() && (rtc_get_source() == RTC_SOURCE_JOYBUS);

    /* Read-only diagnostic of 0x08010000 before touching anything */
    fram_setup_dom2();
    diag_io1 = io_read(PI_FRAM_CMD);
    diag_io2 = io_read(PI_FRAM_CMD);
    uint32_t tmp_dma[4] __attribute__((aligned(16)));
    pi_dma_read(tmp_dma, PI_FRAM_CMD, 4);
    diag_dma = tmp_dma[0];
    set_dom2_timings(0x40, 0x20, 0x0f, 0x02);
    diag_slow = io_read(PI_FRAM_CMD);

    /* Non-destructive FlashRAM detection (does not erase/program anything) */
    fram_setup_dom2();
    uint32_t id0_dma = 0, id1_dma = 0, id0_cpu = 0, id1_cpu = 0;
    bool fram_present = fram_read_id(&id0_dma, &id1_dma, &id0_cpu, &id1_cpu);
    if (!fram_present) {
        /* Restore word at 0x08010000 in case we are in 128K/32K SRAM mode */
        io_write(PI_FRAM_CMD, diag_dma);
    }

    int sel = fram_present ? 3 : ((eep_type == EEPROM_16K) ? 5 : ((eep_type == EEPROM_4K) ? 4 : 0));
    draw_menu(sel, eep_type, fram_present, id0_dma, id1_dma, rtc_ok);

    for (;;) {
        joypad_poll();
        joypad_buttons_t p = joypad_get_buttons_pressed(JOYPAD_PORT_1);

        if (p.d_up) {
            sel = (sel + MENU_COUNT - 1) % MENU_COUNT;
            draw_menu(sel, eep_type, fram_present, id0_dma, id1_dma, rtc_ok);
        } else if (p.d_down) {
            sel = (sel + 1) % MENU_COUNT;
            draw_menu(sel, eep_type, fram_present, id0_dma, id1_dma, rtc_ok);
        } else if (p.a) {
            run_selected(sel, false);
            draw_menu(sel, eep_type, fram_present, id0_dma, id1_dma, rtc_ok);
        } else if (p.b) {
            run_selected(sel, true);
            draw_menu(sel, eep_type, fram_present, id0_dma, id1_dma, rtc_ok);
        }

        wait_ms(16);
    }
}
