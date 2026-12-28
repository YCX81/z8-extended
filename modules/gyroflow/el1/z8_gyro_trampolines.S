/* SPDX-License-Identifier: GPL-3.0-only
 * Pure-EL1 AArch64 Hook Trampolines for Official Nikon Z8 C 3.11.
 *
 * Designed for NAND-relocatable placement: all C targets are reached via
 * relocatable `bl`, and all stock ROM continuations use absolute 64-bit
 * register jumps (`movz/movk + br x16`) so the trampolines work from ANY
 * virtual address (ROM bank or NAND-loaded high DRAM/RAM code region)
 * without 128 MiB PC-relative branch range limits!
 *
 * Strict EL1 discipline:
 *   - Zero FP/NEON register access (all C callees compiled -mgeneral-regs-only)
 *   - IRQ hook (0x40C00A54) pre-filters INTID == 186 / 311 with ZERO stack
 *     spills on all other hardware interrupts
 *   - Every trampoline replays the exact displaced stock C3.11 instruction
 */

.section .text.gyroflow_tramp, "ax", %progbits
.balign 4

.macro SAVE_CALLER_REGS
    sub sp, sp, #160
    stp x0,  x1,  [sp, #0]
    stp x2,  x3,  [sp, #16]
    stp x4,  x5,  [sp, #32]
    stp x6,  x7,  [sp, #48]
    stp x8,  x9,  [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x16, x17, [sp, #128]
    stp x18, x30, [sp, #144]
.endm

.macro RESTORE_CALLER_REGS
    ldp x18, x30, [sp, #144]
    ldp x16, x17, [sp, #128]
    ldp x14, x15, [sp, #112]
    ldp x12, x13, [sp, #96]
    ldp x10, x11, [sp, #80]
    ldp x8,  x9,  [sp, #64]
    ldp x6,  x7,  [sp, #48]
    ldp x4,  x5,  [sp, #32]
    ldp x2,  x3,  [sp, #16]
    ldp x0,  x1,  [sp, #0]
    add sp, sp, #160
.endm

.macro JUMP_ABS64 addr
    movz x16, #(\addr & 0xFFFF)
    movk x16, #((\addr >> 16) & 0xFFFF), lsl #16
    movk x16, #((\addr >> 32) & 0xFFFF), lsl #32
    br   x16
.endm

/* ============================================================================
 * 1. Stock IMU periodic task hook @ 0x40C8AC64
 *    Displaced insn: ldrsh w17, [x26, #0x28] (0x79C05351)
 *    Continuation:   0x40C8AC68
 * ============================================================================ */
.global z8_gf_tramp_imu_tick
.type z8_gf_tramp_imu_tick, %function
z8_gf_tramp_imu_tick:
    SAVE_CALLER_REGS
    mov x0, x26
    bl  z8_gf_el1_imu_tick_entry
    RESTORE_CALLER_REGS
    ldrsh w17, [x26, #0x28]
    JUMP_ABS64 0x40C8AC68

/* ============================================================================
 * 2. Stock SPI IRQ wrapper @ 0x40C00A54
 *    Displaced insn: mov x19, x0 (0xAA0003F3)
 *    Continuation:   0x40C00A58
 *    Fast path: reads intid = [x0 + 0x10] into w19 (overwritten by replay);
 *    if intid != 186 (HDMAC0_5) and intid != 311 (TM), returns immediately
 *    with ZERO stack spills!
 * ============================================================================ */
.global z8_gf_tramp_irq
.type z8_gf_tramp_irq, %function
z8_gf_tramp_irq:
    ldr w19, [x0, #0x10]
    cmp w19, #186
    b.eq 1f
    cmp w19, #311
    b.eq 1f
    mov x19, x0
    JUMP_ABS64 0x40C00A58
1:
    SAVE_CALLER_REGS
    mov w0, w19
    mrs x1, cntpct_el0
    bl  z8_gf_el1_irq_entry
    RESTORE_CALLER_REGS
    mov x19, x0
    JUMP_ABS64 0x40C00A58

/* ============================================================================
 * 3. Stock VrCtx frame metadata write @ 0x40F795A0
 *    Displaced insn: str x8, [x19, #0xC78] (0xF9063E68)
 *    Continuation:   0x40F795A4
 * ============================================================================ */
.global z8_gf_tramp_vrctx_meta
.type z8_gf_tramp_vrctx_meta, %function
z8_gf_tramp_vrctx_meta:
    str x8, [x19, #0xC78]
    SAVE_CALLER_REGS
    mov x0, x8
    mov x1, x19
    bl  z8_gf_el1_vrctx_meta_entry
    RESTORE_CALLER_REGS
    JUMP_ABS64 0x40F795A4

/* ============================================================================
 * 4. Stock MOV file open completion @ 0x40CF2968
 *    Displaced insn: str x8, [x19] (0xF9000268)
 *    Continuation:   0x40CF296C
 * ============================================================================ */
.global z8_gf_tramp_mov_open
.type z8_gf_tramp_mov_open, %function
z8_gf_tramp_mov_open:
    str x8, [x19]
    SAVE_CALLER_REGS
    bl  z8_gf_el1_mov_open_entry
    RESTORE_CALLER_REGS
    JUMP_ABS64 0x40CF296C

/* ============================================================================
 * 5. Stock Movie writer session start @ 0x40CE42D8
 *    Displaced insn: str wzr, [x19] (0xB900027F)
 *    Continuation:   0x40CE42DC
 * ============================================================================ */
.global z8_gf_tramp_rec_start
.type z8_gf_tramp_rec_start, %function
z8_gf_tramp_rec_start:
    str wzr, [x19]
    SAVE_CALLER_REGS
    bl  z8_gf_el1_rec_start_entry
    RESTORE_CALLER_REGS
    JUMP_ABS64 0x40CE42DC

/* ============================================================================
 * 6. Stock Movie writer session close @ 0x40CEEFE0
 *    Displaced insn: mov w0, wzr (0x2A1F03E0)
 *    Continuation:   0x40CEEFE4
 * ============================================================================ */
.global z8_gf_tramp_rec_stop
.type z8_gf_tramp_rec_stop, %function
z8_gf_tramp_rec_stop:
    SAVE_CALLER_REGS
    bl  z8_gf_el1_rec_stop_entry
    RESTORE_CALLER_REGS
    mov w0, wzr
    JUMP_ABS64 0x40CEEFE4

/* ============================================================================
 * 7. Phase 2 BodyVR 5-pt IBIS Hall unpack tail @ 0x40EBD24C
 *    Displaced insn: ret (0xD65F03C0)
 *    x0 still holds the BodyVR 0xD0 152 B RX packet pointer untouched by
 *    0x40EBD14C..0x40EBD248. Returns directly to caller via preserved x30.
 * ============================================================================ */
.global z8_gf_tramp_bvr_hall
.type z8_gf_tramp_bvr_hall, %function
z8_gf_tramp_bvr_hall:
    SAVE_CALLER_REGS
    bl  z8_gf_el1_bvr_hall_entry
    RESTORE_CALLER_REGS
    ret
