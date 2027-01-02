/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Pure-scalar AArch64 EL1 trampolines for modules/subject-af (Nikon Z8 C 3.11).
 *
 * Hard safety invariants:
 * - No C function calls from any mid-function trampoline.
 * - No PROVIDE symbols; stock targets use movz/movk + br/blr.
 * - No literal pools in .text (Pure-EL1 audit clean; zero FP/SIMD).
 * - When z8_subject_af_state == 0 (boot / Off / Safe Bypass), every site
 *   replays exact stock behaviour without touching NZCV on flag-live sites.
 * - 0x40DB588C has live x17: subject_areas_dyn touches only w1 and x16.
 * - 0x40F2CB34 and 0x40F2CB70 have live NZCV: no flag-setting instructions on
 *   the passthrough paths.
 */

.equ SAF_LEVER_VA,         0xA03D7C94C /* u32: 0=Photo, non-zero=Video */
.equ SAF_DYN_SIZE_VA,      0xA03D48524 /* u32: 0=Dyn-S, 1=Dyn-M, 2=Dyn-L */
.equ SAF_FOCUS_STATE_VA,   0xA0282B610 /* u32: stock AF focus state (0..12; 3/8=in-focus) */
.equ SAF_STYLE_TABLE_VA,   0x42AC0508  /* stock 2D style table (0x40386398..0x403863B8) */
.equ SAF_FOCUS_STATES,     13
.equ SAF_STYLE_STRIDE,     0xA8
.equ SAF_STYLE_SUBJ_OFF,   0x88

.equ SAF_ACTIVE_BIT,       31
.equ SAF_PHOTO_SINGLE_BIT, 12
.equ SAF_PHOTO_DYN_BIT,    13
.equ SAF_VIDEO_SINGLE_BIT, 14

.equ R_STATE,              4
.equ R_STYLE,              0x14
.equ R_SUBJECTS,           0x324
.equ GROUP_STATE,          0x244
.equ SUBJECT_STYLE,        5
.equ SUBJECT_KIND,         7
.equ STYLE_DYNAMIC_S,      2
.equ DYNAMIC_STYLES,       3
.equ STYLE_TRUE_SIZE,      0x11

.macro ENTRY name
    .section .text.\name, "ax", %progbits
    .balign 4
    .global \name
    .type \name, %function
\name:
.endm

.macro END name
    .size \name, . - \name
.endm

.macro GOTO address
    movz    x16, #(\address & 0xFFFF)
    movk    x16, #((\address >> 16) & 0xFFFF), lsl #16
    br      x16
.endm

.macro CALL_STOCK address
    movz    x16, #(\address & 0xFFFF)
    movk    x16, #((\address >> 16) & 0xFFFF), lsl #16
    blr     x16
.endm

.macro DEFINE_STOCK_CALL name, address
ENTRY \name
    movz    x16, #(\address & 0xFFFF)
    movk    x16, #((\address >> 16) & 0xFFFF), lsl #16
    br      x16
END \name
.endm

/* Checks live Photo Dynamic S/M/L size (0..2) against photo_mask bits [3:1].
 * Preserves \wsize for callers that branch on 0=S / 1=M / 2=L. Clobbers NZCV. */
.macro TEST_LIVE_DYN_BIT wstate, wsize, xsize, fail
    LOAD_DRAM32 \wsize, \xsize, SAF_DYN_SIZE_VA
    cmp     \wsize, #2
    b.hi    \fail
    lsr     \wstate, \wstate, #1
    lsr     \wstate, \wstate, \wsize
    tbz     \wstate, #0, \fail
.endm

.macro LOAD_STATE wreg, xtmp
    movz    \xtmp, #:abs_g0_nc:z8_subject_af_state
    movk    \xtmp, #:abs_g1_nc:z8_subject_af_state
    movk    \xtmp, #:abs_g2_nc:z8_subject_af_state
    movk    \xtmp, #:abs_g3:z8_subject_af_state
    ldar    \wreg, [\xtmp]
.endm

.macro LOAD_DRAM32 wreg, xtmp, address
    movz    \xtmp, #(\address & 0xFFFF)
    movk    \xtmp, #((\address >> 16) & 0xFFFF), lsl #16
    movk    \xtmp, #((\address >> 32) & 0xFFFF), lsl #32
    ldr     \wreg, [\xtmp]
.endm

/* AAPCS64 stock helpers called only from C worker context (z8_subject_af_tick / Safe Bypass). */
    DEFINE_STOCK_CALL z8_saf_stock_effective_changed, 0x40EC4E08
    DEFINE_STOCK_CALL z8_saf_stock_settings_changed,  0x40EC4E64

/* --------------------------------------------------------------------------
 * 1-11. Shared Single + Dynamic subject-area mask sites.
 * Touches only w\n (destination of replaced mov) and x16. Zero NZCV impact.
 * Bits [29:28] of z8_subject_af_state hold (ANY_DYN_ON << 1) | ANY_SINGLE_ON.
 * -------------------------------------------------------------------------- */
.macro SUBJECT_AREAS_BOTH at, back, n, stock
ENTRY z8_saf_areas_\at
    LOAD_STATE w\n, x16
    ubfx    w\n, w\n, #28, #2
    lsl     w\n, w\n, #1
    add     w\n, w\n, #(\stock & 0xfff)
    add     w\n, w\n, #(\stock >> 12), lsl #12
    GOTO    \back
END z8_saf_areas_\at
.endm

    SUBJECT_AREAS_BOTH 4042C044, 0x4042C048, 10, 0x3878
    SUBJECT_AREAS_BOTH 40DB64B4, 0x40DB64B8, 13, 0x3878
    SUBJECT_AREAS_BOTH 40DFC6B8, 0x40DFC6BC, 10, 0x3018
    SUBJECT_AREAS_BOTH 40E2CC14, 0x40E2CC18, 10, 0x3018
    SUBJECT_AREAS_BOTH 40E3E698, 0x40E3E69C, 11, 0x3058
    SUBJECT_AREAS_BOTH 40F2CC68, 0x40F2CC6C, 10, 0x3878
    SUBJECT_AREAS_BOTH 40F2D450, 0x40F2D454, 10, 0x3858
    SUBJECT_AREAS_BOTH 40F2D7CC, 0x40F2D7D0, 11, 0x3838
    SUBJECT_AREAS_BOTH 40F2ED7C, 0x40F2ED80, 10, 0x3018
    SUBJECT_AREAS_BOTH 40FDBC7C, 0x40FDBC80,  9, 0x3878
    SUBJECT_AREAS_BOTH 4102FEE4, 0x4102FEE8,  9, 0x3ff8

/* --------------------------------------------------------------------------
 * 12-14. Dynamic-only subject-area mask sites (bit 1 already set in stock).
 * 0x40DB588C has live x17; touches ONLY w\n and x16. Zero NZCV impact.
 * -------------------------------------------------------------------------- */
.macro SUBJECT_AREAS_DYN at, back, n, stock
ENTRY z8_saf_areas_\at
    LOAD_STATE w\n, x16
    ubfx    w\n, w\n, #29, #1
    lsl     w\n, w\n, #2
    add     w\n, w\n, #(\stock & 0xfff)
    add     w\n, w\n, #(\stock >> 12), lsl #12
    GOTO    \back
END z8_saf_areas_\at
.endm

    SUBJECT_AREAS_DYN  40DB588C, 0x40DB5890,  1, 0x387a
    SUBJECT_AREAS_DYN  40DB58D0, 0x40DB58D4,  9, 0x385a
    SUBJECT_AREAS_DYN  40DB5C28, 0x40DB5C2C,  9, 0x301a

/* --------------------------------------------------------------------------
 * 15. 0x40F18DDC: Master effective subject-type gate (replaces cmp w0, #0xd).
 * Live inputs: w0 (AF area 0..13), w10 (user subject type), w24 (0=Photo, 1=Video),
 *              x20 (0xA03B98570), x26 (0xA03B9915C), [sp, #0xa4], w13.
 * Scratch:     w8, w9, w11, w12, x16. Output: w11 -> 0x40F18DFC.
 * Fixes Dynamic custom-button size boundary check (cmp w12, #4 -> cmp w12, #3).
 * Pinpoint (w0 == 0) always outputs w11 = 0.
 * -------------------------------------------------------------------------- */
ENTRY z8_saf_effective_gate
    LOAD_STATE w11, x16
    tbz     w11, #SAF_ACTIVE_BIT, .Leff_stock

    cbz     w24, .Leff_photo
    sub     w8, w24, #1
    cbnz    w8, .Leff_zero
    ubfx    w11, w11, #16, #11
    b       .Leff_map
.Leff_photo:
    ubfx    w11, w11, #0, #11

.Leff_map:
    cmp     w0, #1
    b.eq    .Leff_single
    cmp     w0, #2
    b.eq    .Leff_dyn
    cmp     w0, #3
    b.eq    .Leff_wide_s
    cmp     w0, #4
    b.eq    .Leff_wide_l
    cmp     w0, #5
    b.eq    .Leff_3d
    cmp     w0, #6
    b.eq    .Leff_auto
    cmp     w0, #11
    b.eq    .Leff_track
    cmp     w0, #12
    b.eq    .Leff_c1
    cmp     w0, #13
    b.eq    .Leff_c2
    b       .Leff_zero

.Leff_single:
    mov     w8, #0x001
    b       .Leff_test

.Leff_dyn:
    cbnz    w24, .Leff_zero
    ldr     w9, [x20, #0xac4]
    ldr     w12, [sp, #0xa4]
    cmp     w12, #1
    b.ne    .Leff_dyn_chk2
    ldr     w9, [x26, #0xd8]
    b       .Leff_dyn_shift
.Leff_dyn_chk2:
    cmp     w12, #2
    b.ne    .Leff_dyn_shift
    ldr     w12, [x20, #0x424]
    sub     w12, w12, #1
    cmp     w12, #3
    csel    w9, w12, w9, lo
.Leff_dyn_shift:
    cmp     w9, #2
    b.hi    .Leff_zero
    mov     w8, #2
    lsl     w8, w8, w9
    b       .Leff_test

.Leff_wide_s:
    mov     w8, #0x010
    b       .Leff_test
.Leff_wide_l:
    mov     w8, #0x020
    b       .Leff_test
.Leff_3d:
    cbnz    w24, .Leff_zero
    mov     w8, #0x100
    b       .Leff_test
.Leff_auto:
    mov     w8, #0x400
    b       .Leff_test
.Leff_track:
    cbz     w24, .Leff_zero
    mov     w8, #0x200
    b       .Leff_test
.Leff_c1:
    mov     w8, #0x040
    b       .Leff_test
.Leff_c2:
    mov     w8, #0x080

.Leff_test:
    tst     w11, w8
    csel    w11, w10, wzr, ne
    GOTO    0x40F18DFC

.Leff_zero:
    mov     w11, wzr
    GOTO    0x40F18DFC

.Leff_stock:
    cmp     w0, #0xd
    GOTO    0x40F18DE0
END z8_saf_effective_gate

/* --------------------------------------------------------------------------
 * 16. 0x40E23930: Native Z8 producer gate (replaces cbz w8, #0x40e23a54).
 * Allows enabled Single (w8 == 0, domain-checked) and enabled Photo Dynamic
 * (w8 == 1, size-checked) into 0x40E23A5C. Preserves w8/w9/w10 on passthrough.
 * Note: 0x40E23934 executes `cmp w8, #1` immediately, so NZCV is dead on the
 * w8 != 0 fallback path.
 * -------------------------------------------------------------------------- */
ENTRY z8_saf_producer_gate
    cbnz    w8, .Lprod_chk_dyn
    LOAD_STATE w16, x16
    tbz     w16, #SAF_ACTIVE_BIT, .Lprod_stock_zero
    LOAD_DRAM32 w17, x17, SAF_LEVER_VA
    cbnz    w17, .Lprod_vid_single
    tbz     w16, #SAF_PHOTO_SINGLE_BIT, .Lprod_stock_zero
    GOTO    0x40E23A5C
.Lprod_vid_single:
    tbz     w16, #SAF_VIDEO_SINGLE_BIT, .Lprod_stock_zero
    GOTO    0x40E23A5C

.Lprod_chk_dyn:
    sub     w17, w8, #1
    cbnz    w17, .Lprod_stock_nz
    LOAD_STATE w16, x16
    tbz     w16, #SAF_PHOTO_DYN_BIT, .Lprod_stock_nz
    TEST_LIVE_DYN_BIT w16, w17, x17, .Lprod_stock_nz
    GOTO    0x40E23A5C

.Lprod_stock_zero:
    GOTO    0x40E23A54
.Lprod_stock_nz:
    GOTO    0x40E23934
END z8_saf_producer_gate

/* --------------------------------------------------------------------------
 * 17. 0x40E24A58: Native Z8 F02 box size (replaces cmp w1, #2).
 * Single (w1 == 0) passes through to 0x40E24AE4 (native 1x1 box + hysteresis).
 * Dynamic (w1 == 1) when enabled for live size (0xA03D48524):
 *   0=S -> 3x3 (0x40E24AB0), 1=M -> 5x5, 2=L -> 11x9 (0x40E24ACC).
 * Note: matches stock Wide-L (0x40E24A78) without pre-clamping because
 * 0x40E038E8 computes 16-bit modular coordinates and 0x40E24B80..0x40E24BC0
 * loads signed ldrsh and clamps against the subject rectangle.
 * -------------------------------------------------------------------------- */
ENTRY z8_saf_f02_box_size
    sub     w17, w1, #1
    cbnz    w17, .Lf02_stock
    LOAD_STATE w16, x16
    tbz     w16, #SAF_PHOTO_DYN_BIT, .Lf02_stock
    TEST_LIVE_DYN_BIT w16, w17, x17, .Lf02_stock

    cbz     w17, .Lf02_dyn_s
    and     w10, w9, #0xffff
    and     w11, w8, #0xffff
    sub     w16, w17, #1
    cbnz    w16, .Lf02_dyn_l
    /* Dynamic-M: 5x5 [x-2, x+3) x [y-2, y+3) */
    sub     w8, w10, #2
    sub     w9, w11, #2
    add     w10, w10, #3
    add     w11, w11, #3
    GOTO    0x40E24ACC

.Lf02_dyn_l:
    /* Dynamic-L: 11x9 [x-5, x+6) x [y-4, y+5) */
    sub     w8, w10, #5
    sub     w9, w11, #4
    add     w10, w10, #6
    add     w11, w11, #5
    GOTO    0x40E24ACC

.Lf02_dyn_s:
    /* Dynamic-S: 3x3 (same as Wide-S) */
    GOTO    0x40E24AB0

.Lf02_stock:
    cmp     w1, #2
    GOTO    0x40E24A5C
END z8_saf_f02_box_size

/* --------------------------------------------------------------------------
 * 18. 0xA029EB918 (RAM init PTR64): Single-point result reporting (case 0).
 * -------------------------------------------------------------------------- */
ENTRY z8_saf_report_single
    LOAD_STATE w16, x16
    tbz     w16, #SAF_ACTIVE_BIT, 1f
    LOAD_DRAM32 w8, x8, SAF_LEVER_VA
    cbnz    w8, 2f
    tbz     w16, #SAF_PHOTO_SINGLE_BIT, 1f
    GOTO    0x40E2F7D0
2:  tbz     w16, #SAF_VIDEO_SINGLE_BIT, 1f
    GOTO    0x40E2F7D0
1:  GOTO    0x40E2F7E4
END z8_saf_report_single

/* --------------------------------------------------------------------------
 * 19. 0xA029EB920 (RAM init PTR64): Dynamic result reporting (case 1).
 * -------------------------------------------------------------------------- */
ENTRY z8_saf_report_dynamic
    LOAD_STATE w16, x16
    tbz     w16, #SAF_PHOTO_DYN_BIT, 1f
    TEST_LIVE_DYN_BIT w16, w8, x8, 1f
    GOTO    0x40E2F7D0
1:  GOTO    0x40E2F7E4
END z8_saf_report_dynamic

/* --------------------------------------------------------------------------
 * 20. 0x40F2CB34: OSD shown flags for Dynamic (replaces and w10, w3, #2).
 * NZCV IS LIVE! Zero flag-setting instructions allowed.
 * Scratch w11 is dead (0x40F2CB38 immediately executes and w11, w3, #-2).
 * Checks exact live Dynamic S/M/L bit (0xA03D48524) without touching NZCV.
 * -------------------------------------------------------------------------- */
ENTRY z8_saf_shown_dynamic
    LOAD_STATE w10, x16
    tbz     w10, #SAF_PHOTO_DYN_BIT, .Lsdyn_off
    LOAD_DRAM32 w11, x16, SAF_DYN_SIZE_VA
    cbz     w11, .Lsdyn_ok
    sub     w16, w11, #1
    cbz     w16, .Lsdyn_ok
    sub     w16, w11, #2
    cbnz    w16, .Lsdyn_off
.Lsdyn_ok:
    lsr     w10, w10, #1
    lsr     w10, w10, w11
    and     w10, w10, #1
    lsl     w10, w10, #2
    orr     w10, w10, #2
    and     w10, w3, w10
    GOTO    0x40F2CB38
.Lsdyn_off:
    and     w10, w3, #2
    GOTO    0x40F2CB38
END z8_saf_shown_dynamic

/* --------------------------------------------------------------------------
 * 21. 0x40F2CB70: OSD shown flags for Single (replaces b.hi #0x40f2cbd0).
 * NZCV IS LIVE AT ENTRY! First instruction is b.hi; passthrough touches zero flags.
 * -------------------------------------------------------------------------- */
ENTRY z8_saf_shown_single
    b.hi    2f
    sub     w11, w27, #1
    cbnz    w11, 1f
    LOAD_STATE w16, x16
    tbz     w16, #SAF_ACTIVE_BIT, 1f
    LOAD_DRAM32 w11, x11, SAF_LEVER_VA
    cbnz    w11, 3f
    tbz     w16, #SAF_PHOTO_SINGLE_BIT, 1f
    b       4f
3:  tbz     w16, #SAF_VIDEO_SINGLE_BIT, 1f
4:  and     w11, w3, #6
    cmp     w28, #2
    cset    w28, ne
    orr     w28, w28, w11
    GOTO    0x40F2CC40
1:  GOTO    0x40F2CB74
2:  GOTO    0x40F2CBD0
END z8_saf_shown_single

/* --------------------------------------------------------------------------
 * 22. 0x42AC0410 (Flash PTR64): Single-point OSD frame draw (stock 0x4038519C).
 * -------------------------------------------------------------------------- */
ENTRY z8_saf_frame_single
    LOAD_STATE w16, x16
    tbz     w16, #SAF_ACTIVE_BIT, 1f
    LOAD_DRAM32 w8, x8, SAF_LEVER_VA
    cbnz    w8, 2f
    tbz     w16, #SAF_PHOTO_SINGLE_BIT, 1f
    b       3f
2:  tbz     w16, #SAF_VIDEO_SINGLE_BIT, 1f
3:  ldrb    w8, [x23, #0x98]
    tbz     w8, #0, 1f
    tbz     w8, #2, 1f
    GOTO    0x403851C0
1:  GOTO    0x4038519C
END z8_saf_frame_single

/* --------------------------------------------------------------------------
 * 23. 0x40380470: Dynamic OSD frame draw (replaces ldr w8, [x20, #4]).
 * -------------------------------------------------------------------------- */
ENTRY z8_saf_frame_dynamic
    LOAD_STATE w16, x16
    tbz     w16, #SAF_PHOTO_DYN_BIT, 1f
    ldr     w8, [x20, #R_SUBJECTS]
    cbz     w8, 1f
    TEST_LIVE_DYN_BIT w16, w8, x8, 1f
    ldr     w23, [x20, #R_STYLE]
    /* Match stock Wide/Single primary subject-box color (0x40386398..0x403863B8):
     * style = *(u32 *)(0x42AC0508 + fs * 0xA8 + 0x88) where fs = *(u32 *)0xA0282B610.
     * Turns green on focus lock (fs=3/8 -> style=2) and falls back to 5 if OOB. */
    LOAD_DRAM32 w8, x8, SAF_FOCUS_STATE_VA
    cmp     w8, #SAF_FOCUS_STATES
    b.hs    2f
    movz    x9, #(SAF_STYLE_TABLE_VA & 0xFFFF)
    movk    x9, #((SAF_STYLE_TABLE_VA >> 16) & 0xFFFF), lsl #16
    mov     w16, #SAF_STYLE_STRIDE
    madd    x8, x8, x16, x9
    ldr     w8, [x8, #SAF_STYLE_SUBJ_OFF]
    b       3f
2:  mov     w8, #SUBJECT_STYLE
3:  str     w8, [x20, #R_STYLE]
    mov     x0, x20
    mov     w1, w22
    mov     w2, #SUBJECT_KIND
    mov     x3, x19
    CALL_STOCK 0x403805BC
    str     w23, [x20, #R_STYLE]
    mov     w22, w0
    mov     w8, #SUBJECT_KIND
    str     w8, [x21]
    ldr     w8, [x20, #R_STATE]
    sub     w8, w8, #1
    str     w8, [x21, #GROUP_STATE]
    GOTO    0x40380574
1:  ldr     w8, [x20, #R_STATE]
    GOTO    0x40380474
END z8_saf_frame_dynamic

/* --------------------------------------------------------------------------
 * 24. 0x40387848: Dynamic OSD frame true size (replaces sub w8, w23, #6).
 * -------------------------------------------------------------------------- */
ENTRY z8_saf_frame_size
    sub     w8, w23, #STYLE_DYNAMIC_S
    cmp     w8, #DYNAMIC_STYLES
    b.hs    1f
    LOAD_STATE w16, x16
    tbz     w16, #SAF_PHOTO_DYN_BIT, 1f
    lsr     w16, w16, #1
    lsr     w16, w16, w8
    tbz     w16, #0, 1f
    mov     w0, #STYLE_TRUE_SIZE
    GOTO    0x4038786C
1:  sub     w8, w23, #6
    GOTO    0x4038784C
END z8_saf_frame_size
