/*
 * GameShark boot patcher and runtime code engine for N64cart.
 *
 * Copied into high RDRAM (patcher_base) by simulate_boot() with a 16-byte
 * header placed immediately before gs_patcher_start:
 *   -16(base): engine_offset    (gs_code_engine_start - gs_patcher_start)
 *   -12(base): engine_len       (gs_code_engine_end   - gs_code_engine_start)
 *    -8(base): perm_engine_addr (default permanent code engine address)
 *    -4(base): code_lists_ptr   (boot_codes[] followed by ingame_codes[])
 *
 * Each code list is a sequence of (uint32_t addr, uint32_t val) pairs
 * terminated by (0, 0).
 */

    .section .text
    .set noreorder
    .set noat

    .globl gs_patcher_start
    .globl gs_code_engine_start
    .globl gs_code_engine_end

    .align 4
gs_patcher_start:
    /* Compute our relocated base address into $t5 without clobbering $t1 */
    bal     1f
    nop
1:
    addiu   $t5, $ra, -(1b - gs_patcher_start)

    lui     $t6, 0x8000                 /* KSEG0 cached base */
    li      $t7, 0x007FFFFF             /* 8 MB RAM offset mask */
    lw      $t8, -8($t5)                /* Default permanent code engine addr */
    lw      $t9, -4($t5)                /* Temporary code lists pointer */

boot_code_loop:
    lw      $v0, 0($t9)                 /* addr */
    lw      $v1, 4($t9)                 /* val */
    bnez    $v0, boot_code_exec
    nop
    beqz    $v1, boot_code_done
    nop

boot_code_exec:
    addiu   $t9, $t9, 8
    srl     $t2, $v0, 24

    /* 0xEE: Disable Expansion Pak (force osMemSize = 4 MB) */
    li      $at, 0xEE
    beq     $t2, $at, boot_code_ee
    nop

    /* 0xF0: 8-bit boot write */
    li      $at, 0xF0
    beq     $t2, $at, boot_code_f0
    nop

    /* 0xF1: 16-bit boot write */
    li      $at, 0xF1
    beq     $t2, $at, boot_code_f1
    nop

    /* 0xFF: Override permanent code engine location (8-byte aligned for sd/ld) */
    li      $at, 0xFF
    bne     $t2, $at, boot_code_loop
    nop
    and     $v0, $v0, $t7
    or      $v0, $v0, $t6
    li      $at, 0xFFFFFFF8
    b       boot_code_loop
    and     $t8, $v0, $at

boot_code_f0:
    and     $v0, $v0, $t7
    or      $v0, $v0, $t6
    sb      $v1, 0($v0)
    cache   0x19, 0($v0)                /* D-cache hit writeback */
    b       boot_code_loop
    cache   0x10, 0($v0)                /* I-cache hit invalidate */

boot_code_f1:
    and     $v0, $v0, $t7
    or      $v0, $v0, $t6
    li      $at, 0xFFFFFFFE
    and     $v0, $v0, $at
    sh      $v1, 0($v0)
    cache   0x19, 0($v0)                /* D-cache hit writeback */
    b       boot_code_loop
    cache   0x10, 0($v0)                /* I-cache hit invalidate */

boot_code_ee:
    lui     $v0, 0x0040                 /* 4 MB */
    sw      $v0, 0x0318($t6)
    sw      $v0, 0x03F0($t6)
    cache   0x19, 0x0318($t6)
    b       boot_code_loop
    cache   0x19, 0x03F0($t6)

boot_code_done:
    /* Advance past boot_codes[] (0, 0) terminator to ingame_codes[] */
    addiu   $t9, $t9, 8

    /* If there are no in-game cheats, skip installing GEH hook and start game */
    lw      $v0, 0($t9)
    lw      $v1, 4($t9)
    or      $at, $v0, $v1
    beqz    $at, start_game
    nop

    /* Install jump to permanent code engine at General Exception Vector 0x80000180 */
    srl     $at, $t8, 2
    and     $v0, $at, $t7
    lui     $at, 0x0800                 /* j opcode */
    or      $v0, $v0, $at
    sw      $v0, 0x0180($t6)
    sw      $zero, 0x0184($t6)
    sw      $t8, 0x0188($t6)            /* Save permanent code engine address */
    sw      $zero, -0x34($t8)           /* Clear redirected-GEH cache flush flag */

    /* Copy runtime code engine to permanent location ($t8) */
    lw      $at, -16($t5)               /* engine_offset */
    lw      $v1, -12($t5)               /* engine_len */
    addu    $v0, $t5, $at
copy_engine_loop:
    lw      $at, 0($v0)
    addiu   $v1, $v1, -4
    sw      $at, 0($t8)
    addiu   $v0, $v0, 4
    bgtz    $v1, copy_engine_loop
    addiu   $t8, $t8, 4

    /* Align code list to 8 bytes and record pointer at 0x8000018C */
    addiu   $t8, $t8, 7
    li      $at, 0xFFFFFFF8
    and     $t8, $t8, $at
    sw      $t8, 0x018C($t6)

copy_codes_loop:
    lw      $v0, 0($t9)
    lw      $v1, 4($t9)
    addiu   $t9, $t9, 8
    sw      $v0, 0($t8)
    sw      $v1, 4($t8)
    or      $at, $v0, $v1
    bnez    $at, copy_codes_loop
    addiu   $t8, $t8, 8

    /* Flush D-cache and invalidate I-cache for 0x80000180..0x8000018F */
    ori     $t0, $t6, 0x0180
    li      $at, 0x0010
flush_geh_loop:
    cache   0x19, 0($t0)
    cache   0x10, 0($t0)
    addiu   $at, $at, -4
    bnez    $at, flush_geh_loop
    addiu   $t0, $t0, 4

    /* Flush D-cache and invalidate I-cache for code engine + code list */
    lw      $t0, 0x0188($t6)
    subu    $at, $t8, $t0
flush_engine_loop:
    cache   0x19, 0($t0)
    cache   0x10, 0($t0)
    addiu   $at, $at, -4
    bgtz    $at, flush_engine_loop
    addiu   $t0, $t0, 4

    /* Protect 0x80000180..0x80000187 against writes using CP0 WatchLo/WatchHi */
    li      $t0, 0x0181                 /* Physical 0x180, W=1 */
    mtc0    $t0, $18                    /* WatchLo */
    nop
    mtc0    $zero, $19                  /* WatchHi */
    nop

start_game:
    jr      $t1
    nop


    .align 4
gs_code_engine_start:
    b       gs_code_engine_entry
    nop
gs_smc_slot:
    nop                                 /* Replaced with addiu $<base>, $<base>, -0x60 */
    nop
    eret

gs_code_engine_entry:
    mfc0    $k0, $13                    /* CP0 Cause */
    andi    $k1, $k0, 0x1000            /* Pre-NMI (IP4) */
    bnezl   $k1, 1f
    mtc0    $zero, $18                  /* Disable WatchLo on Pre-NMI */
1:
    andi    $k0, $k0, 0x7C              /* ExcCode */
    li      $k1, 0x5C                   /* Watch exception (23 << 2) */
    bne     $k0, $k1, run_cheats
    nop

    /*
     * Watch exception: the game is writing its own General Exception Handler
     * to 0x80000180 (or uncached 0xA0000180). Extract the store's base register
     * and shift it by -0x60 (0x180 -> 0x120) via self-modifying code, preserving
     * KSEG0/KSEG1 segment and any post-increment offset (e.g. sw t0, -4(a1)).
     * Handle BD (Cause bit 31) in case the store sits in a branch delay slot.
     */
    mfc0    $k0, $13                    /* Reload CP0 Cause for BD bit 31 */
    mfc0    $k1, $14                    /* CP0 EPC */
    bltzl   $k0, 2f
    addiu   $k1, $k1, 4                 /* Faulting store is in delay slot */
2:
    lw      $k1, 0($k1)                 /* Faulting store instruction */
    lui     $k0, 0x03E0                 /* Base register mask (bits 25..21) */
    and     $k1, $k1, $k0
    srl     $k0, $k1, 5                 /* Duplicate base -> rt (bits 20..16) */
    or      $k1, $k1, $k0
    lui     $k0, 0x2400                 /* addiu opcode */
    or      $k1, $k1, $k0
    ori     $k1, $k1, 0xFFA0            /* addiu $<base>, $<base>, -0x60 */
    lui     $k0, 0x8000
    lw      $k0, 0x0188($k0)            /* Permanent code engine base */
    sw      $k1, -0x34($k0)             /* Mark 0x80000120 for cache sync */
    sw      $k1, (gs_smc_slot - gs_code_engine_start)($k0)
    cache   0x19, (gs_smc_slot - gs_code_engine_start)($k0)
    cache   0x10, (gs_smc_slot - gs_code_engine_start)($k0)
    b       gs_smc_slot
    nop

run_cheats:
    /* Save working registers below permanent code engine (48-byte frame) */
    lui     $k0, 0x8000
    lw      $k0, 0x0188($k0)
    lw      $k1, -0x34($k0)             /* Sync 0x80000120 cache once after Watch */
    beqz    $k1, 3f
    nop
    sw      $zero, -0x34($k0)
    lui     $k1, 0x8000
    cache   0x19, 0x0120($k1)
    cache   0x19, 0x0130($k1)
    cache   0x10, 0x0120($k1)
3:
    addiu   $k0, $k0, -0x30
    sd      $v1, 0x00($k0)
    sd      $v0, 0x08($k0)
    sd      $t9, 0x10($k0)
    sd      $t8, 0x18($k0)
    sd      $t7, 0x20($k0)
    sd      $at, 0x28($k0)

    lui     $t9, 0x8000
    lw      $t9, 0x018C($t9)            /* Permanent in-game code list */

cheat_loop:
    lw      $v0, 0($t9)                 /* addr */
    lw      $v1, 4($t9)                 /* val */
    or      $at, $v0, $v1
    beqz    $at, cheat_done
    addiu   $t9, $t9, 8

    srl     $t7, $v0, 24                /* Code type byte */

    /* 0x50: Repeater / Patch (5000CCII VVVV + 80/81/A0/A1AAAAAA DDDD) */
    li      $t8, 0x50
    beq     $t7, $t8, cheat_repeater
    nop

    /* 0xD0..0xD3: Conditionals */
    sltiu   $k1, $t7, 0xD0
    sltiu   $t8, $t7, 0xD4
    xor     $k1, $k1, $t8               /* $k1 = 1 iff 0xD0 <= type <= 0xD3 */
    bnez    $k1, cheat_conditional
    nop

    /* 0x80/0x81/0xA0/0xA1: Constant 8-bit or 16-bit RAM write */
    li      $t8, 0xA07FFFFF
    and     $v0, $v0, $t8
    lui     $t8, 0x8000
    or      $v0, $v0, $t8
    andi    $at, $t7, 1                 /* Bit 0: 0 = 8-bit, 1 = 16-bit */
    bnez    $at, cheat_write16
    nop
    b       cheat_loop
    sb      $v1, 0($v0)

cheat_write16:
    li      $at, 0xFFFFFFFE
    and     $v0, $v0, $at
    b       cheat_loop
    sh      $v1, 0($v0)

cheat_conditional:
    li      $t8, 0x007FFFFF
    and     $v0, $v0, $t8
    lui     $t8, 0x8000
    or      $v0, $v0, $t8
    andi    $at, $t7, 1                 /* 0 = 8-bit (D0/D2), 1 = 16-bit (D1/D3) */
    bnez    $at, cond_read16
    nop
    lbu     $t8, 0($v0)
    b       cond_compare
    andi    $v1, $v1, 0xFF
cond_read16:
    li      $at, 0xFFFFFFFE
    and     $v0, $v0, $at
    lhu     $t8, 0($v0)
    andi    $v1, $v1, 0xFFFF

cond_compare:
    andi    $at, $t7, 2                 /* 0 = equal (D0/D1), 2 = not-equal (D2/D3) */
    bnez    $at, cond_ne
    nop
    beq     $t8, $v1, cheat_loop        /* Equal -> execute next code */
    nop
    b       cond_skip
    nop
cond_ne:
    bne     $t8, $v1, cheat_loop        /* Not-equal -> execute next code */
    nop

cond_skip:
    /* Condition failed: skip next code (16 bytes if next code is a 0x50 repeater) */
    lw      $v0, 0($t9)
    lw      $v1, 4($t9)
    or      $at, $v0, $v1
    beqz    $at, cheat_done
    nop
    addiu   $t9, $t9, 8
    srl     $t7, $v0, 24
    li      $t8, 0x50
    bne     $t7, $t8, cheat_loop
    nop
    /* Skip the repeater's second 8-byte payload line too */
    lw      $v0, 0($t9)
    lw      $v1, 4($t9)
    or      $at, $v0, $v1
    beqz    $at, cheat_done
    nop
    b       cheat_loop
    addiu   $t9, $t9, 8

cheat_repeater:
    srl     $t8, $v0, 8
    andi    $t8, $t8, 0x00FF            /* count */
    andi    $t7, $v0, 0x00FF            /* addr increment */
    /* Load target write pair (80/81/A0/A1AAAAAA DDDD) */
    lw      $v0, 0($t9)
    lw      $k1, 4($t9)
    or      $at, $v0, $k1
    beqz    $at, cheat_done
    addiu   $t9, $t9, 8
    beqz    $t8, cheat_loop
    srl     $at, $v0, 24
    andi    $at, $at, 1                 /* 0 = 8-bit, 1 = 16-bit */
    li      $k0, 0xA07FFFFF
    and     $v0, $v0, $k0
    lui     $k0, 0x8000
    or      $v0, $v0, $k0
    bnez    $at, rep16_prep
    nop

rep8_loop:
    sb      $k1, 0($v0)
    addiu   $t8, $t8, -1
    addu    $v0, $v0, $t7
    bnez    $t8, rep8_loop
    addu    $k1, $k1, $v1
    b       cheat_loop
    nop

rep16_prep:
    li      $k0, 0xFFFFFFFE
    and     $v0, $v0, $k0
rep16_loop:
    sh      $k1, 0($v0)
    addiu   $t8, $t8, -1
    addu    $v0, $v0, $t7
    bnez    $t8, rep16_loop
    addu    $k1, $k1, $v1
    b       cheat_loop
    nop

cheat_done:
    lui     $k0, 0x8000
    lw      $k0, 0x0188($k0)
    addiu   $k0, $k0, -0x30
    ld      $at, 0x28($k0)
    ld      $t7, 0x20($k0)
    ld      $t8, 0x18($k0)
    ld      $t9, 0x10($k0)
    ld      $v0, 0x08($k0)
    j       0x80000120
    ld      $v1, 0x00($k0)

    .align 4
gs_code_engine_end:
