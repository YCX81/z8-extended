/* SPDX-License-Identifier: GPL-3.0-only */

#ifdef Z8_SPAF
.equ GATE_AREAS, 0x305a
#else
.equ GATE_AREAS, 0x3058
#endif
.equ BIRD_AREAS_VA, 0xA1171D390
.equ SINGLE, 2
.equ DYNAMIC, 4
.equ SINGLE_AND_DYNAMIC, 6
.equ SHOWS_FOCUS, 2
.equ R_STATE, 4
.equ R_STYLE, 0x14
.equ R_SUBJECTS, 0x324
.equ R_POINTS_AFTER, 0x178
.equ GROUP_STATE, 0x244
.equ SUBJECT_STYLE, 5
.equ SUBJECT_KIND, 7
.equ STYLE_DYNAMIC_S, 2
.equ DYNAMIC_STYLES, 3
.equ STYLE_TRUE_SIZE, 0x11
.equ AREA_SINGLE, 1
.equ AREA_C1, 12
.equ SHOWS_AREA_BIT, 0
.equ SHOWS_SUBJECT_BIT, 2
.equ SHOWS_FOCUS_AND_SUBJECT, 6
.equ AREA_HIDDEN, 2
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

.macro subject_areas at, back, n, stock, areas=SINGLE_AND_DYNAMIC
entry z8_bird_areas_\at
    load_areas w\n, x\n
    and     w\n, w\n, #\areas
    add     w\n, w\n, #(\stock & 0xfff)
    add     w\n, w\n, #(\stock >> 12), lsl #12
    b       stock_\back
.endm

    subject_areas 4042C044, 4042C048, 10, 0x3878
    subject_areas 40DB64B4, 40DB64B8, 13, 0x3878
    subject_areas 40DFC6B8, 40DFC6BC, 10, 0x3018
    subject_areas 40E2CC14, 40E2CC18, 10, 0x3018
    subject_areas 40E3E698, 40E3E69C, 11, GATE_AREAS
    subject_areas 40F18DE8, 40F18DEC,  9, GATE_AREAS
    subject_areas 40F2CC68, 40F2CC6C, 10, 0x3878
    subject_areas 40F2D450, 40F2D454, 10, 0x3858
    subject_areas 40F2D7CC, 40F2D7D0, 11, 0x3838
    subject_areas 40F2ED7C, 40F2ED80, 10, 0x3018
    subject_areas 40FDBC7C, 40FDBC80,  9, 0x3878
    subject_areas 4102FEE4, 4102FEE8,  9, 0x3ff8
    subject_areas 40DB588C, 40DB5890,  1, 0x387a, DYNAMIC
    subject_areas 40DB58D0, 40DB58D4,  9, 0x385a, DYNAMIC
    subject_areas 40DB5C28, 40DB5C2C,  9, 0x301a, DYNAMIC

entry z8_bird_report_dynamic
    load_areas w8, x8
    tst     w8, #DYNAMIC
    b.eq    1f
    bl      z8_bird_af_shown
    cbz     w0, 1f
    str     wzr, [x26, #R_POINTS_AFTER]
    b       stock_40E2F7DC
1:  b       stock_40E2F7E4

entry z8_bird_shown_dynamic
    load_areas w10, x10
    and     w10, w10, #DYNAMIC
    orr     w10, w10, #SHOWS_FOCUS
    and     w10, w3, w10
    b       stock_40F2CB38

entry z8_bird_frame_dynamic
    load_areas w8, x8
    tst     w8, #DYNAMIC
    b.eq    1f
    ldr     w8, [x20, #R_SUBJECTS]
    cbz     w8, 1f
    ldr     w23, [x20, #R_STYLE]
    mov     w8, #SUBJECT_STYLE
    str     w8, [x20, #R_STYLE]
    mov     x0, x20
    mov     w1, w22
    mov     w2, #SUBJECT_KIND
    mov     x3, x19
    bl      stock_403805BC
    str     w23, [x20, #R_STYLE]
    mov     w22, w0
    mov     w8, #SUBJECT_KIND
    str     w8, [x21]
    ldr     w8, [x20, #R_STATE]
    sub     w8, w8, #1
    str     w8, [x21, #GROUP_STATE]
    b       stock_40380574
1:  ldr     w8, [x20, #R_STATE]
    b       stock_40380474

entry z8_bird_frame_size
    sub     w8, w23, #STYLE_DYNAMIC_S
    cmp     w8, #DYNAMIC_STYLES
    b.hs    1f
    load_areas w8, x8
    tst     w8, #DYNAMIC
    b.eq    1f
    mov     w0, #STYLE_TRUE_SIZE
    b       stock_4038786C
1:  sub     w8, w23, #6
    b       stock_4038784C

#ifndef Z8_SPAF
entry z8_bird_focus_area
    cmp     w0, #AREA_SINGLE
    b.ne    1f
    load_areas w8, x8
    tst     w8, #SINGLE
    b.eq    1f
    mov     w0, #AREA_C1
1:  sub     w8, w0, #2
    b       stock_40E0DD64

entry z8_bird_shown_single
    b.hi    2f
    cmp     w27, #AREA_SINGLE
    b.ne    1f
    load_areas w11, x11
    tst     w11, #SINGLE
    b.eq    1f
    and     w11, w3, #SHOWS_FOCUS_AND_SUBJECT
    cmp     w28, #AREA_HIDDEN
    cset    w28, ne
    orr     w28, w28, w11
    b       stock_40F2CC40
1:  b       stock_40F2CB74
2:  b       stock_40F2CBD0

entry z8_bird_frame_single
    load_areas w8, x8
    tst     w8, #SINGLE
    b.eq    1f
    ldrb    w8, [x23, #0x98]
    tbz     w8, #SHOWS_AREA_BIT, 1f
    tbz     w8, #SHOWS_SUBJECT_BIT, 1f
    b       stock_403851C0
1:  b       stock_4038519C
#endif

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
