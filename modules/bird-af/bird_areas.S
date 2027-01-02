/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Pure Bird-AF assembly trampolines (live-view frame rate, phase-detection
 * burst readout, FTZ lens orders, shutter release, and lens buttons).
 * Generic Single-point / Dynamic-area subject-detection hooks live in
 * modules/subject-af.
 */

.equ BIRD_AREAS_VA, 0xA1171D390
.equ ON_MONITOR_BIT, 0
.equ PICTURES_60, 2
.equ PICTURES_30, 4

.macro load_areas w, x
    movz    \x, #(BIRD_AREAS_VA & 0xffff)
    movk    \x, #(BIRD_AREAS_VA >> 16 & 0xffff), lsl #16
    movk    \x, #(BIRD_AREAS_VA >> 32), lsl #32
    ldr     \w, [\x]
.endm

.macro entry name
    .section .text.\name, "ax", %progbits
    .align 2
    .global \name
    .type \name, %function
\name:
.endm

entry z8_bird_resting_rate
    tbz     w9, #ON_MONITOR_BIT, 1f
    load_areas w9, x9
    mov     w8, #PICTURES_60
    cbnz    w9, 1f
    mov     w8, #PICTURES_30
1:  b       stock_40F2A8AC

entry z8_bird_rate_at
    stp     x0, x1, [sp, #-48]!
    stp     x2, x3, [sp, #16]
    stp     x9, x30, [sp, #32]
    mov     w0, w8
    mov     x1, x19
    bl      z8_bird_rate
    str     w0, [x19, #0x1b98]
    mov     w8, w0
    ldp     x9, x30, [sp, #32]
    ldp     x2, x3, [sp, #16]
    ldp     x0, x1, [sp], #48
    ret

entry z8_bird_cells_read_at
    mov     w0, w21
    add     x1, sp, #0x120
    b       z8_bird_cells_read

entry z8_bird_lens_orders
    bl      z8_bird_ftz_rate
    cbnz    w0, 1f
    movz    x8, #0x1f08
    b       stock_40DEDC58
1:  b       stock_40DEDD08

entry z8_bird_line_goes_on
    stp     x19, x30, [sp, #-16]!
    b       stock_40FD9354

entry z8_bird_lens_buttons_at
    stp     x0, x30, [sp, #-16]!
    bl      z8_bird_lens_buttons
    ldp     x0, x30, [sp], #16
    str     x20, [sp, #-32]!
    b       stock_40D273A0
