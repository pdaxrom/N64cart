#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <libdragon.h>

#include "pattern.h"

#define PI_DATA_BASE (0x10000000u + PI_DATA_OFFSET)
#define SECTOR_SIZE 4096u
#define DMA_BUF_SIZE (256u * 1024u)
#define DOM1_LAT (*(volatile uint32_t *)0xa4600014)
#define DOM1_PWD (*(volatile uint32_t *)0xa4600018)
#define DOM1_PGS (*(volatile uint32_t *)0xa460001c)
#define DOM1_RLS (*(volatile uint32_t *)0xa4600020)

static uint16_t dma_buffer[DMA_BUF_SIZE / 2] __attribute__((aligned(16)));
static uint64_t started, verified_bytes, next_update;
static uint32_t passes, min_stable_pwd, rng = 0x53c64ea1u;
static const char *current_phase = "Init";

static void show_status(const char *status)
{
    unsigned seconds = (get_ticks() - started) / TICKS_PER_SECOND;
    console_clear();
    printf("N64cart PI ROM test     %s\n\n", status);
    printf("DOM1 LAT %02" PRIX32 "   PWD %02" PRIX32
           "   PGS %02" PRIX32 "   RLS %02" PRIX32 "\n",
           DOM1_LAT, DOM1_PWD, DOM1_PGS, DOM1_RLS);
    printf("Min stable PWD: %02" PRIX32 "\n", min_stable_pwd);
    printf("Uptime %u:%02u:%02u     Full passes %" PRIu32 "\n",
           seconds / 3600, seconds / 60 % 60, seconds % 60, passes);
    printf("Verified %" PRIu64 " MiB\n", verified_bytes >> 20);
    printf("Phase: %s\n", current_phase);
}

static void maybe_render(void)
{
    uint64_t now = get_ticks();
    if (now >= next_update) {
        show_status("RUNNING");
        console_render();
        next_update = now + TICKS_PER_SECOND;
    }
}

static void halt_test(void) __attribute__((noreturn));
static void halt_test(void)
{
    console_render();
    for (;;)
        wait_ms(1000);
}

static void set_dom1(uint32_t lat, uint32_t pwd, uint32_t pgs, uint32_t rls)
{
    dma_wait();
    DOM1_LAT = lat;
    DOM1_PWD = pwd;
    DOM1_PGS = pgs;
    DOM1_RLS = rls;
    if (DOM1_LAT != lat || DOM1_PWD != pwd || DOM1_PGS != pgs || DOM1_RLS != rls) {
        show_status("TIMING ERROR");
        printf("\nRequested LAT %02" PRIX32 "  PWD %02" PRIX32
               "  PGS %02" PRIX32 "  RLS %02" PRIX32 "\n",
               lat, pwd, pgs, rls);
        halt_test();
    }
}

static void mismatch(const char *phase, uint32_t offset, uint32_t expected,
                     uint32_t actual, unsigned digits)
{
    show_status("FAIL");
    printf("\n%s\n", phase);
    printf("PI address  %08" PRIX32 "\n", PI_DATA_BASE + offset);
    printf("ROM offset  %08" PRIX32 "\n", PI_DATA_OFFSET + offset);
    printf("Expected    %0*" PRIX32 "\n", digits, expected);
    printf("Actual      %0*" PRIX32 "\n", digits, actual);
    printf("XOR         %0*" PRIX32 "\n", digits, expected ^ actual);
}

static void check_cpu(uint32_t offset, unsigned reads, const char *phase)
{
    volatile const uint32_t *rom = VirtualUncachedAddr(PI_DATA_BASE + offset);
    uint32_t expected = pattern_word(offset / 4);
    for (unsigned i = 0; i < reads; i++) {
        uint32_t actual = *rom;
        if (actual != expected) {
            verified_bytes += i * 4;
            mismatch(phase, offset, expected, actual, 8);
            printf("Read %u of %u at this address\n", i + 1, reads);
            halt_test();
        }
    }
    verified_bytes += reads * 4;
}

static bool check_dma(uint32_t offset, uint32_t length, const char *phase,
                      bool halt_on_fail)
{
    uint32_t aligned_len = (length + 15u) & ~15u;

    /* Poison buffer and flush/invalidate cache before DMA so unwritten or
       stale cache lines cannot mask a PI transfer error. */
    memset(dma_buffer, 0x5a, aligned_len);
    data_cache_hit_writeback_invalidate(dma_buffer, aligned_len);

    /* An 8-byte aligned RAM destination allows a raw DMA even for ROM+2. */
    dma_read_raw_async(dma_buffer, PI_DATA_BASE + offset, length);
    dma_wait();

    for (uint32_t i = 0; i < length; i += 2) {
        uint32_t pos = offset + i;
        uint32_t word = pattern_word(pos / 4);
        uint16_t expected = (pos & 2) ? word : word >> 16;
        uint16_t actual = dma_buffer[i / 2];
        if (actual != expected) {
            if (halt_on_fail) {
                verified_bytes += i;
                mismatch(phase, pos, expected, actual, 4);
                printf("DMA start   %08" PRIX32 "\n", PI_DATA_BASE + offset);
                printf("DMA length  %" PRIu32 " bytes\n", length);
                halt_test();
            }
            return false;
        }
    }
    verified_bytes += length;
    return true;
}

static uint32_t random_word_offset(void)
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return (rng % (PI_DATA_SIZE / 4)) * 4;
}

static void probe_min_pwd(void)
{
    static const uint32_t pwds[] = {0x12, 0x10, 0x0e, 0x0c, 0x0a, 0x08};

    current_phase = "PWD timing margin probe";
    show_status("PROBING");
    console_render();

    for (unsigned i = 0; i < sizeof(pwds) / sizeof(pwds[0]); i++) {
        uint32_t pwd = pwds[i];
        bool required = (pwd == 0x12);
        set_dom1(0x40, pwd, 7, 3);
        bool ok = check_dma(0, DMA_BUF_SIZE, "PWD probe / 256K aligned", required)
                  && check_dma(DMA_BUF_SIZE, DMA_BUF_SIZE, "PWD probe / 256K #2", required)
                  && check_dma(SECTOR_SIZE - 2, 4098, "PWD probe / 4K boundary", required);
        if (!ok) {
            break;
        }
        min_stable_pwd = pwd;
    }

    set_dom1(0x40, 0x12, 7, 3);
}

static void run_dma_bulk_phase(uint32_t pgs, const char *phase)
{
    current_phase = phase;
    set_dom1(0x40, 0x12, pgs, 3);

    for (uint32_t offset = 0; offset < PI_DATA_SIZE; offset += DMA_BUF_SIZE) {
        maybe_render();
        check_dma(offset, DMA_BUF_SIZE, phase, true);
    }

    /* Unaligned +2 bulk pass across 64K blocks. */
    for (uint32_t offset = 0; offset < PI_DATA_SIZE; offset += 65536u) {
        maybe_render();
        check_dma(offset + 2, 65532u, phase, true);
    }
}

static void run_dma_boundary_phase(void)
{
    static const uint32_t back_offsets[] = {2, 4, 6, 8, 10, 12, 14, 16};
    static const uint32_t edge_lengths[] = {
        2, 4, 6, 14, 16, 18, 32, 510, 512, 514, 1024, 4098
    };
    const unsigned back_count = sizeof(back_offsets) / sizeof(back_offsets[0]);
    const unsigned len_count = sizeof(edge_lengths) / sizeof(edge_lengths[0]);

    current_phase = "DMA 4K boundaries (PGS=7)";
    set_dom1(0x40, 0x12, 7, 3);

    for (uint32_t sector = 0; sector < PI_DATA_SIZE / SECTOR_SIZE; sector++) {
        uint32_t base = sector * SECTOR_SIZE;
        uint32_t next = base + SECTOR_SIZE;

        maybe_render();
        check_dma(base + 2, 6, "PI DMA / unaligned +2 short", true);

        if (next < PI_DATA_SIZE) {
            for (unsigned k = 0; k < 2; k++) {
                uint32_t back = back_offsets[(sector * 2 + passes + k) % back_count];
                uint32_t length = edge_lengths[(sector + passes + k) % len_count];
                uint32_t offset = next - back;
                if (offset + length > PI_DATA_SIZE) {
                    length = PI_DATA_SIZE - offset;
                }
                check_dma(offset, length, "PI DMA / 4K boundary", true);
            }
        }
    }
}

static void run_cpu_phase(void)
{
    current_phase = "CPU 32-bit seq + random";
    set_dom1(0x40, 0x12, 7, 3);

    /* Test repeated 32-bit reads right before and after every 4K boundary. */
    for (uint32_t next = SECTOR_SIZE; next < PI_DATA_SIZE; next += SECTOR_SIZE) {
        maybe_render();
        check_cpu(next - 4, 2, "CPU boundary / 32-bit compare");
        check_cpu(next, 2, "CPU boundary / 32-bit compare");
    }

    /* ReBSD-style 4x repeated aligned reads across one rotating 4K sector. */
    uint32_t base = (passes % (PI_DATA_SIZE / SECTOR_SIZE)) * SECTOR_SIZE;
    for (uint32_t i = 0; i < SECTOR_SIZE; i += 4) {
        maybe_render();
        check_cpu(base + i, 4, "CPU sequential / 32-bit compare");
    }

    /* Random 32-bit reads across the full 6 MiB payload. */
    for (unsigned i = 0; i < 4096; i++) {
        if ((i & 255u) == 0) {
            maybe_render();
        }
        check_cpu(random_word_offset(), 1, "CPU random / 32-bit compare");
    }
}

int main(void)
{
    console_init();
    console_set_debug(false);
    console_set_render_mode(RENDER_MANUAL);
    set_dom1(0x40, 0x12, 7, 3);

    started = get_ticks();
    next_update = started;

    probe_min_pwd();

    for (;;) {
        run_dma_bulk_phase(7, "DMA bulk 256K (PGS=7)");
        run_dma_boundary_phase();
        run_dma_bulk_phase(12, "DMA long burst 256K (PGS=12)");
        run_cpu_phase();
        passes++;
    }
}
