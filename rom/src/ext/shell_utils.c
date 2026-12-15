#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <libdragon.h>
#include <n64sys.h>
#include "rom_defs.h"
#include "syslog.h"

//static u8 __attribute__((aligned(16))) dmaBuf[128*1024];
//static volatile struct _PI_regs_s * const _PI_regs = (struct _PI_regs_s *)0xa4600000;

#define CIC_6101 1
#define CIC_6102 2
#define CIC_6103 3
#define CIC_6104 4
#define CIC_6105 5
#define CIC_6106 6

#define ROM         ((vu32 *)0xB0000000)
#define EXE_START   0xB0001000
#define EXE_SIZE    0x00100004
#define TV_TYPE     *(vu32 *)0x80000300
#define RAM_SIZE_1  *(vu32 *)0x80000318
#define RAM_SIZE_2  *(vu32 *)0x800003F0

short int force_tv = 0;
#if !defined(MIN)
#define MIN(a, b) ({ \
        __typeof__ (a) _a = (a); \
        __typeof__ (b) _b = (b); \
        _a < _b ? _a : _b; \
    })
#endif

void set_force_tv(short int tv_type)
{
    force_tv = tv_type;
}

void reset_rcp(void)
{
    uint32_t dp_before = *DP_STATUS;

    // Reset RSP to cold-boot state (N64 warm reset does not clear SP_SEMAPHORE,
    // SP_PC, or SP_STATUS signal bits, which deadlocks ROMs like sodium64 that
    // poll SP_SEMAPHORE without clearing it at startup)
    *SP_STATUS = SP_WSTATUS_SET_HALT;
    while (!(*SP_STATUS & SP_STATUS_HALTED)) {
    }
    *SP_STATUS = SP_WSTATUS_SET_HALT |
                 SP_WSTATUS_CLEAR_BROKE |
                 SP_WSTATUS_CLEAR_INTR |
                 SP_WSTATUS_CLEAR_SSTEP |
                 SP_WSTATUS_CLEAR_INTR_BREAK |
                 SP_WSTATUS_CLEAR_SIG0 |
                 SP_WSTATUS_CLEAR_SIG1 |
                 SP_WSTATUS_CLEAR_SIG2 |
                 SP_WSTATUS_CLEAR_SIG3 |
                 SP_WSTATUS_CLEAR_SIG4 |
                 SP_WSTATUS_CLEAR_SIG5 |
                 SP_WSTATUS_CLEAR_SIG6 |
                 SP_WSTATUS_CLEAR_SIG7;
    *SP_SEMAPHORE = 0;
    *SP_PC = 0;
    while (*SP_STATUS & (SP_STATUS_DMA_BUSY | SP_STATUS_DMA_FULL | SP_STATUS_IO_BUSY)) {
    }

    // Reset RDP state cleanly (never set DP_WSTATUS_SET_FLUSH). First drain
    // any active transfer while preserving XBUS_DMEM_DMA, resolve a dangling
    // DP_START (START_VALID without END_VALID) via a 0-byte transfer, switch
    // back to RDRAM mode, and finally flush DP_STATUS_BUSY/PIPE_BUSY with NOP
    // padding + SYNC_FULL so the RDP returns to true idle.
    *DP_STATUS = DP_WSTATUS_RESET_FREEZE;
    for (int spin = 0; spin < 100000 && (*DP_STATUS & (DP_STATUS_END_VALID | DP_STATUS_DMA_BUSY)); spin++) {
    }
    if ((*DP_STATUS & (DP_STATUS_START_VALID | DP_STATUS_END_VALID)) == DP_STATUS_START_VALID) {
        *DP_END = *DP_START;
        for (int spin = 0; spin < 100000 && (*DP_STATUS & (DP_STATUS_START_VALID | DP_STATUS_END_VALID | DP_STATUS_DMA_BUSY)); spin++) {
        }
    }
    *DP_STATUS = DP_WSTATUS_RESET_XBUS_DMEM_DMA |
                 DP_WSTATUS_RESET_FREEZE |
                 DP_WSTATUS_RESET_FLUSH |
                 DP_WSTATUS_RESET_TMEM_COUNTER |
                 DP_WSTATUS_RESET_PIPE_COUNTER |
                 DP_WSTATUS_RESET_CMD_COUNTER |
                 DP_WSTATUS_RESET_CLOCK_COUNTER;
    if ((*DP_STATUS & (DP_STATUS_BUSY | DP_STATUS_PIPE_BUSY | DP_STATUS_TMEM_BUSY)) &&
        !(*DP_STATUS & (DP_STATUS_START_VALID | DP_STATUS_END_VALID | DP_STATUS_DMA_BUSY))) {
        static uint64_t __attribute__((aligned(16))) dp_idle_cmds[24];
        volatile uint64_t *cmds = (volatile uint64_t *)UncachedAddr(dp_idle_cmds);
        for (int i = 0; i < 23; i++) {
            cmds[i] = 0;
        }
        cmds[23] = (uint64_t)0x29 << 56;
        uint32_t phys = PhysicalAddr(dp_idle_cmds);
        *DP_START = phys;
        *DP_END = phys + sizeof(dp_idle_cmds);
        for (int spin = 0; spin < 100000 && (*DP_STATUS & (DP_STATUS_BUSY | DP_STATUS_DMA_BUSY | DP_STATUS_PIPE_BUSY | DP_STATUS_END_VALID)); spin++) {
        }
        *DP_STATUS = DP_WSTATUS_RESET_TMEM_COUNTER |
                     DP_WSTATUS_RESET_PIPE_COUNTER |
                     DP_WSTATUS_RESET_CMD_COUNTER |
                     DP_WSTATUS_RESET_CLOCK_COUNTER;
        // Clear pending MI DP interrupt raised by SYNC_FULL
        *(volatile uint32_t *)0xA4300000 = 0x0800;
    }
    if (dp_before & (DP_STATUS_BUSY | DP_STATUS_START_VALID | DP_STATUS_END_VALID)) {
        syslog(LOG_INFO, "RDP reset: dp=%04lX -> %04lX",
               (unsigned long)dp_before, (unsigned long)*DP_STATUS);
    }
}

extern const uint8_t gs_patcher_start[];
extern const uint8_t gs_code_engine_start[];
extern const uint8_t gs_code_engine_end[];

static bool has_cheat_codes(const uint32_t *codes)
{
    return codes && (codes[0] != 0 || codes[1] != 0);
}

static bool has_ee_code(const uint32_t *boot_codes)
{
    if (!boot_codes) {
        return false;
    }
    for (int i = 0; boot_codes[i] != 0 || boot_codes[i + 1] != 0; i += 2) {
        if ((boot_codes[i] >> 24) == 0xEE) {
            return true;
        }
    }
    return false;
}

void simulate_boot_cheats(uint32_t cic_chip, uint8_t gBootCic,
                          const uint32_t *boot_codes, const uint32_t *ingame_codes)
{
    uint32_t j_patcher_instr = 0;

    reset_rcp();

    // Reset CP0 status (clear SR/IM/IE) and invalidate all 32 TLB entries
    C0_WRITE_STATUS((1 << 29) | (1 << 28) | (1 << 26));
    asm __volatile__(".set noreorder;"
                     "mtc0 $zero, $5;"
                     "mtc0 $zero, $2;"
                     "mtc0 $zero, $3;"
                     "lui  $t0, 0x8000;"
                     "li   $t1, 32;"
                     "1: addiu $t1, $t1, -1;"
                     "mtc0 $t1, $0;"
                     "mtc0 $t0, $10;"
                     "nop; nop;"
                     "tlbwi;"
                     "bnez $t1, 1b;"
                     "addiu $t0, $t0, 0x2000;"
                     : : : "$8", "$9", "memory");

    // Write back OS_INFO (0x80000300..0x800003FF) before IPL3 invalidates D-cache
    data_cache_hit_writeback((void *)0x80000300, 0x100);

    // Silence AI, wait for any in-flight SI DMA, and clear pending interrupts
    *(volatile uint32_t *)0xA4500000 = 0;
    *(volatile uint32_t *)0xA4500004 = 0;
    *(volatile uint32_t *)0xA4500008 = 0;
    *(volatile uint32_t *)0xA450000C = 0;
    for (int spin = 0; spin < 100000 && (*(volatile uint32_t *)0xA4800018 & 0x3); spin++) {
    }
    *(volatile uint32_t *)0xA4800018 = 0;
    *(volatile uint32_t *)0xA430000C = 0x0555;
    *(volatile uint32_t *)0xA4300000 = 0x0800;

    // Shut down VI completely (clears 640x480 interlaced/serrate state)
    for (int i = 0; i < 14; i++) {
        ((volatile uint32_t *)0xA4400000)[i] = 0;
    }
    IO_WRITE(VI_V_INTR, 0x3FF);
    IO_WRITE(VI_V_CURRENT, 0);

    // Reset controller and clear interrupt
    IO_WRITE(PI_STATUS_REG, 0x03);

    // Set cart latency registers with values specified in ROM
    u32 lat = ROM[0];
    IO_WRITE(PI_BSD_DOM1_LAT_REG, lat & 0xFF);
    IO_WRITE(PI_BSD_DOM1_PWD_REG, lat >> 8);
    IO_WRITE(PI_BSD_DOM1_PGS_REG, lat >> 16);
    IO_WRITE(PI_BSD_DOM1_RLS_REG, lat >> 20);

    // Fix RAM size location (State required by CIC-NUS-6105)
    vu32 *ram_size = (cic_chip == CIC_6105) ? &RAM_SIZE_2 : &RAM_SIZE_1;
    *ram_size = (gBootCic == CIC_6105) ? RAM_SIZE_2 : RAM_SIZE_1;

    if (force_tv) {
        //     /*
        //      * This magic bit-twiddling is required to retain backward compatibility
        //      * with old ini files. It converts alt64's tv mode to N64's tv mode:
        //      * alt64:
        //      *   0: Use default
        //      *   1: Force NTSC
        //      *   2: Force PAL
        //      *   3: Force M-PAL
        //      * N64:
        //      *   0: PAL
        //      *   1: NTSC
        //      *   2: M-PAL
        //      *   3: Unused
        //      */
        TV_TYPE = MIN((~force_tv - 1) & 3, 2);
    }
    if (has_cheat_codes(boot_codes) || has_cheat_codes(ingame_codes)) {
        uint32_t mem_size = get_memory_size();
        uint32_t patcher_addr = (mem_size >= 0x800000) ? 0x80700000 : 0x803E0000;
        uint32_t perm_engine_addr = (mem_size >= 0x800000 && !has_ee_code(boot_codes))
                                    ? 0x807C5C00 : 0x803F8000;

        uint32_t total_engine_bytes = (uint32_t)(gs_code_engine_end - gs_patcher_start);
        uint32_t engine_offset = (uint32_t)(gs_code_engine_start - gs_patcher_start);
        uint32_t engine_len = (uint32_t)(gs_code_engine_end - gs_code_engine_start);
        uint32_t aligned_bytes = (total_engine_bytes + 7) & ~7;

        uint32_t *hdr = (uint32_t *)(uintptr_t)(patcher_addr - 16);
        uint8_t *dst = (uint8_t *)(uintptr_t)patcher_addr;
        memcpy(dst, gs_patcher_start, total_engine_bytes);

        uint32_t *p = (uint32_t *)(dst + aligned_bytes);
        hdr[0] = engine_offset;
        hdr[1] = engine_len;
        hdr[2] = perm_engine_addr;
        hdr[3] = (uint32_t)(uintptr_t)p;

        if (boot_codes) {
            for (int i = 0; boot_codes[i] != 0 || boot_codes[i + 1] != 0; i += 2) {
                *p++ = boot_codes[i];
                *p++ = boot_codes[i + 1];
            }
        }
        *p++ = 0;
        *p++ = 0;

        if (ingame_codes) {
            for (int i = 0; ingame_codes[i] != 0 || ingame_codes[i + 1] != 0; i += 2) {
                *p++ = ingame_codes[i];
                *p++ = ingame_codes[i + 1];
            }
        }
        *p++ = 0;
        *p++ = 0;

        uint32_t flush_len = (uint32_t)((uint8_t *)p - (uint8_t *)hdr);
        data_cache_hit_writeback(hdr, flush_len);
        inst_cache_hit_invalidate(dst, total_engine_bytes);

        j_patcher_instr = 0x08000000 | ((patcher_addr & 0x0FFFFFFF) >> 2);
    }

    // Start game via CIC boot code
    asm __volatile__(".set noreorder;" "lui    $t0, 0x8000;"
                     // State required by all CICs
                     "move   $s3, $zero;"       // osRomType (0: N64, 1: 64DD)
                     "lw     $s4, 0x0300($t0);" // osTvType (0: PAL, 1: NTSC, 2: MPAL)
                     "move   $s5, $zero;"       // osResetType (0: Cold, 1: NMI)
                     "lui    $s6, %%hi(cic_ids);"       // osCicId (See cic_ids LUT)
                     "addu   $s6, $s6, %0;" "lbu    $s6, %%lo(cic_ids)($s6);" "lw     $s7, 0x0314($t0);"        // osVersion
                     // Copy PIF code to RSP IMEM (State required by CIC-NUS-6105)
                     "lui    $a0, 0xA400;"
                     "lui    $a1, %%hi(imem_start);"
                     "ori    $a2, $zero, 0x0008;"
                     "1:" "lw     $t0, %%lo(imem_start)($a1);" "addiu  $a1, $a1, 4;" "sw     $t0, 0x1000($a0);" "addiu  $a2, $a2, -1;" "bnez   $a2, 1b;" "addiu  $a0, $a0, 4;"
                     // Copy CIC boot code to RSP DMEM
                     "lui    $t3, 0xA400;" "ori    $t3, $t3, 0x0040;"   // State required by CIC-NUS-6105
                     "move   $a0, $t3;"
                     "lui    $a1, 0xB000;"
                     "ori    $a2, 0x0FC0;"
                     "1:" "lw     $t0, 0x0040($a1);" "addiu  $a1, $a1, 4;" "sw     $t0, 0x0000($a0);" "addiu  $a2, $a2, -4;" "bnez   $a2, 1b;" "addiu  $a0, $a0, 4;"
                     // Boot with or without cheats enabled?
                     "beqz   %1, 2f;"
                     "nop;"
                     // Patch CIC boot code jump with j <patcher_addr>
                     "lui    $a1, %%hi(cic_patch_offsets);" "addu   $a1, $a1, %0;" "lbu    $a1, %%lo(cic_patch_offsets)($a1);"
                     "beqz   $a1, 2f;"
                     "addu   $a0, $t3, $a1;"
                     "move   $a1, %1;"
                     "ori    $a2, $zero, 0x06;" "bne    %0, $a2, 1f;" "lui    $a2, 0x8188;" "ori    $a2, $a2, 0x764A;" "xor    $a1, $a1, $a2;"  // CIC-NUS-6106 encryption
                     "1:" "sw     $a1, 0x0700($a0);"    // Patch CIC boot code with jump
                     // Patch CIC boot code to disable checksum failure halt
                     // Required for CIC-NUS-6105
                     "ori    $a2, $zero, 0x05;" "beql   %0, $a2, 2f;" "sw     $zero, 0x06CC($a0);"
                     // Go!
                     "2:" "lui    $sp, 0xA400;" "ori    $ra, $sp, 0x1550;"      // State required by CIC-NUS-6105
                     "jr     $t3;" "ori    $sp, $sp, 0x1FF0;"   // State required by CIC-NUS-6105
                     // Table of all CIC IDs
                     "cic_ids:" ".byte  0x00;"  // Unused
                     ".byte  0x3F;"     // NUS-CIC-6101
                     ".byte  0x3F;"     // NUS-CIC-6102
                     ".byte  0x78;"     // NUS-CIC-6103
                     ".byte  0x00;"     // Unused
                     ".byte  0x91;"     // NUS-CIC-6105
                     ".byte  0x85;"     // NUS-CIC-6106
                     ".byte  0x00;"     // Unused
                     "cic_patch_offsets:" ".byte  0x00;"        // Unused
                     ".byte  0x30;"     // CIC-NUS-6101
                     ".byte  0x2C;"     // CIC-NUS-6102
                     ".byte  0x20;"     // CIC-NUS-6103
                     ".byte  0x00;"     // Unused
                     ".byte  0x8C;"     // CIC-NUS-6105
                     ".byte  0x60;"     // CIC-NUS-6106
                     ".byte  0x00;"     // Unused
                     // These instructions are copied to RSP IMEM; we don't execute them.
                     "imem_start:" "lui    $t5, 0xBFC0;" "1:" "lw     $t0, 0x07FC($t5);" "addiu  $t5, $t5, 0x07C0;" "andi   $t0, $t0, 0x0080;" "bnezl  $t0, 1b;" "lui    $t5, 0xBFC0;" "lw     $t0, 0x0024($t5);" "lui    $t3, 0xB000;":        // outputs
                     :"r"(cic_chip),    // inputs
                     "r"(j_patcher_instr)
                     :"$4", "$5", "$6", "$8",   // clobber
                     "$11", "$19", "$20", "$21", "$22", "$23", "memory");

    return;
}

void simulate_boot(uint32_t cic_chip, uint8_t gBootCic)
{
    simulate_boot_cheats(cic_chip, gBootCic, NULL, NULL);
}
