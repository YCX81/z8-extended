/* SPDX-License-Identifier: GPL-3.0-only
 * Pure-scalar AArch64 EL1 ROM Hook Trampolines for Video Dual-Card Recording
 * (Nikon Z8 C3.11).
 *
 * Linked strictly inside section .video_dual (bank 0x40BFB000..0x40C00000).
 * ZERO FP/NEON instructions, ZERO Split LL/SC, ZERO writable globals.
 *
 * Verified Stock C3.11 Hook Sites (from z8-c311-main.bin, BASE = 0x40160000):
 *   1. 0x40728304 (d1e51594: bl 0x40ca1a48)   -> BL z8_vdc_hook_reg_ops
 *      Replaces the 6 stock MovieFileOps pointers in x1..x6 with
 *      z8_vdc_bm_open..z8_vdc_bm_flush before tail-calling 0x40ca1a48.
 *   2. 0x4071f7d8 (ba250094: bl 0x40728ec0)   -> BL z8_vdc_hook_prepare
 *      Normal movie recording call to PrepareMovieFiles (x0 = prep_arg).
 *   3. 0x4072986c (ffc301d1: sub sp, sp, #0x70) -> B  z8_vdc_hook_finalize
 *      Entry of FinalizeMovieFiles; catches both 0x40722300 and 0x4071dec4.
 *      z8_vdc_stock_finalize_tramp executes the displaced prologue and
 *      resumes stock FinalizeMovieFiles at 0x40729870.
 */
    .section .video_dual, "ax", %progbits
    .align 2

/* ============================================================================
 * Hook 1: 0x40728304 (bl 0x40ca1a48) -> MovieFileOps Table Registration
 *   x0 = MovieFileOps *dst (on caller stack); x1..x6 = stock ops (replaced)
 * ============================================================================ */
    .global z8_vdc_hook_reg_ops
    .type z8_vdc_hook_reg_ops, %function
z8_vdc_hook_reg_ops:
    adrp x1, z8_vdc_bm_open
    add  x1, x1, :lo12:z8_vdc_bm_open
    adrp x2, z8_vdc_bm_close
    add  x2, x2, :lo12:z8_vdc_bm_close
    adrp x3, z8_vdc_bm_read
    add  x3, x3, :lo12:z8_vdc_bm_read
    adrp x4, z8_vdc_bm_write
    add  x4, x4, :lo12:z8_vdc_bm_write
    adrp x5, z8_vdc_bm_seek
    add  x5, x5, :lo12:z8_vdc_bm_seek
    adrp x6, z8_vdc_bm_flush
    add  x6, x6, :lo12:z8_vdc_bm_flush
    movz x16, #0x1a48
    movk x16, #0x40ca, lsl #16
    br   x16
    .size z8_vdc_hook_reg_ops, . - z8_vdc_hook_reg_ops

/* ============================================================================
 * Hook 2: 0x4071f7d8 (bl 0x40728ec0) -> PrepareMovieFiles Wrapper
 *   x0 = void *prep_arg (0xA04613200); returns w0 = 1 (ok) / 0 (fail)
 * ============================================================================ */
    .global z8_vdc_hook_prepare
    .type z8_vdc_hook_prepare, %function
z8_vdc_hook_prepare:
    b    z8_vdc_bm_prepare
    .size z8_vdc_hook_prepare, . - z8_vdc_hook_prepare

/* ============================================================================
 * Hook 3: 0x4072986c (sub sp, sp, #0x70) -> FinalizeMovieFiles Wrapper
 *   void FinalizeMovieFiles(void); patched with B z8_vdc_hook_finalize
 * ============================================================================ */
    .global z8_vdc_hook_finalize
    .type z8_vdc_hook_finalize, %function
z8_vdc_hook_finalize:
    b    z8_vdc_bm_finalize
    .size z8_vdc_hook_finalize, . - z8_vdc_hook_finalize

/* ============================================================================
 * Displaced Prologue Trampoline for Stock FinalizeMovieFiles (0x4072986c)
 *   Executes original 'sub sp, sp, #0x70' and jumps to 0x40729870.
 * ============================================================================ */
    .global z8_vdc_stock_finalize_tramp
    .type z8_vdc_stock_finalize_tramp, %function
z8_vdc_stock_finalize_tramp:
    sub  sp, sp, #0x70
    movz x16, #0x9870
    movk x16, #0x4072, lsl #16
    br   x16
    .size z8_vdc_stock_finalize_tramp, . - z8_vdc_stock_finalize_tramp
