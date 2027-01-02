/* SPDX-License-Identifier: GPL-3.0-only
 * Nikon Z8 (C 3.11) clean-room AArch64 trampolines for modules/mf-confirm.
 *
 * Register audit on stock Z8 C 3.11 MAIN:
 * - Site 0x40E107BC: replaces cbnz w10, 0x40E10820 (0x3500032A).
 *   w10 = [x8 + 0x2C] (lens type: 0 = non-CPU), [x8 + 0x10] = focus mode (0 = MF).
 *   x16 and x17 are unused in 0x40E10788..0x40E10850. NZCV is untouched (only cbz/cbnz).
 *   No stack access, no BL, zero side effects when mf_confirm_enabled_flag == 0.
 * - Sites 0x40DAC0C8, 0x40DAC0D0, 0x40DAC6A4: replace bl 0x40DEFC30.
 *   Standard AAPCS64 call sites returning w0; x29/x30 preserved across calls.
 */
    .macro GOTO address
    movz x16, #(\address & 0xFFFF)
    movk x16, #(\address >> 16), lsl #16
    br   x16
    .endm

    .section .text.mf_confirm_hooks, "ax", %progbits
    .align 2

    .global mf_confirm_thresh_entry
    .type   mf_confirm_thresh_entry, %function
mf_confirm_thresh_entry:
    ldr  x16, =mf_confirm_enabled_flag
    ldr  w17, [x16]
    cbz  w17, .Lthresh_stock
    cbnz w10, .Lthresh_taken
    ldr  w17, [x8, #0x10]
    cbnz w17, .Lthresh_next
.Lthresh_taken:
    GOTO 0x40E10820
.Lthresh_stock:
    cbnz w10, .Lthresh_taken
.Lthresh_next:
    GOTO 0x40E107C0

    .global mf_confirm_admit_entry
    .type   mf_confirm_admit_entry, %function
mf_confirm_admit_entry:
    stp  x29, x30, [sp, #-16]!
    mov  x29, sp
    movz x16, #0xFC30
    movk x16, #0x40DE, lsl #16
    blr  x16
    bl   mf_confirm_admit_el1_hook
    ldp  x29, x30, [sp], #16
    ret

    .global mf_confirm_plane3_box_entry
    .type   mf_confirm_plane3_box_entry, %function
mf_confirm_plane3_box_entry:
    stp  x29, x30, [sp, #-32]!
    mov  x29, sp
    stp  x0, x1, [sp, #16]
    bl   mf_confirm_plane3_observe_c
    ldp  x0, x1, [sp, #16]
    ldp  x29, x30, [sp], #32
    b    mf_confirm_plane3_box_entry_next

    /* Site 0x40E11464: replaces bl 0x40E11F70 (sole caller in Z8 C 3.11).
     * Runs stock 0x40E11F70 first, then synchronously snapshots finalized MF PDAF
     * cycle state (verdict, defocus_signed, dir_raw, thresh, status) and applies
     * non-CPU N/R rangefinder arrow linkage to *x1. Preserves w0 return value. */
    .global mf_confirm_pdaf_entry
    .type   mf_confirm_pdaf_entry, %function
mf_confirm_pdaf_entry:
    stp  x29, x30, [sp, #-48]!
    mov  x29, sp
    stp  x0, x1, [sp, #16]
    movz x16, #0x1F70
    movk x16, #0x40E1, lsl #16
    blr  x16
    str  w0, [sp, #32]
    mov  w2, w0
    ldp  x0, x1, [sp, #16]
    bl   mf_confirm_pdaf_observe_c
    ldr  w0, [sp, #32]
    ldp  x29, x30, [sp], #48
    ret

    .ltorg
