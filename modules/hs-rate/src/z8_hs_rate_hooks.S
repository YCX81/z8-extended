/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * The eleven stock-site trampolines of modules/hs-rate (C30 40 fps and C120 140 fps).
 *
 * z8_hs_rate_c40_fraction replaces `ldp w8, w9, [x8]` at 0x41174B34 in the
 * stock rate function. It asks z8_hs_rate_c40_num(w0, w1) about the C30 kind
 * of query. The answer 0 keeps the stock pair. Any other answer is the rate
 * numerator: w8 takes it and w9 takes 1001. The stock code that follows is
 * `stp w8, w9, [x4]` and `ret`, which reads no flags.
 *
 * z8_hs_rate_post_limit_entry replaces the six BLs of the stock post-release
 * count at 0x40F96584. x0 goes in and the count comes back in x0. Every other
 * caller register keeps its value, also across the fallback to the stock
 * count inside z8_hs_rate_post_limit.
 *
 * Scalar instructions only, and no literal pool in the text: the static
 * audits of the image count no FP/SIMD register and no split LL/SC.
 */
.section .text.z8_hs_rate_hooks, "ax", %progbits
.balign 4

.global z8_hs_rate_c40_fraction
.type z8_hs_rate_c40_fraction, %function
z8_hs_rate_c40_fraction:
    /* The C function may change x0.. x4, x8, x16, x17 and x30. Save what the
     * stock code still needs. */
    stp     x0, x1, [sp, #-64]!
    stp     x2, x3, [sp, #16]
    stp     x4, x8, [sp, #32]
    str     x30, [sp, #48]
    bl      z8_hs_rate_c40_num
    ldr     x30, [sp, #48]
    ldp     x4, x8, [sp, #32]
    cbz     w0, 1f
    mov     w8, w0                 /* the numerator */
    mov     w9, #1001
    b       2f
1:  ldp     w8, w9, [x8]           /* the replaced instruction */
2:  ldp     x2, x3, [sp, #16]
    ldp     x0, x1, [sp], #64
    movz    x16, #0x4b38
    movk    x16, #0x4117, lsl #16  /* 0x41174B38: the instruction after the load */
    br      x16
.size z8_hs_rate_c40_fraction, . - z8_hs_rate_c40_fraction

.global z8_hs_rate_c140_fraction
.type z8_hs_rate_c140_fraction, %function
z8_hs_rate_c140_fraction:
    /* Save x0..x4, x8 and x30 across z8_hs_rate_c140_num(w0, w1). */
    stp     x0, x1, [sp, #-64]!
    stp     x2, x3, [sp, #16]
    stp     x4, x8, [sp, #32]
    str     x30, [sp, #48]
    bl      z8_hs_rate_c140_num
    ldr     x30, [sp, #48]
    ldp     x4, x8, [sp, #32]
    cbz     w0, 1f
    mov     w8, w0                 /* the numerator (e.g. 140000) */
    mov     w10, #1001             /* T[0] denominator on C 3.11 */
    b       2f
1:  ldp     w8, w10, [x8]          /* 0x41174A14 replayed in the trampoline */
2:  ldp     x2, x3, [sp, #16]
    ldp     x0, x1, [sp], #64
    ands    w9, w3, #0xff          /* 0x41174A10 replayed last: sets NZCV for 0x41174A1C */
    movz    x16, #0x4a18
    movk    x16, #0x4117, lsl #16  /* 0x41174A18: stp w8, w10, [x4]; b.eq ... */
    br      x16
.size z8_hs_rate_c140_fraction, . - z8_hs_rate_c140_fraction

.global z8_hs_rate_post_limit_entry
.type z8_hs_rate_post_limit_entry, %function
z8_hs_rate_post_limit_entry:
    stp     x1, x2, [sp, #-160]!
    stp     x3, x4, [sp, #16]
    stp     x5, x6, [sp, #32]
    stp     x7, x8, [sp, #48]
    stp     x9, x10, [sp, #64]
    stp     x11, x12, [sp, #80]
    stp     x13, x14, [sp, #96]
    stp     x15, x16, [sp, #112]
    stp     x17, x18, [sp, #128]
    str     x30, [sp, #144]
    bl      z8_hs_rate_post_limit
    ldr     x30, [sp, #144]
    ldp     x17, x18, [sp, #128]
    ldp     x15, x16, [sp, #112]
    ldp     x13, x14, [sp, #96]
    ldp     x11, x12, [sp, #80]
    ldp     x9, x10, [sp, #64]
    ldp     x7, x8, [sp, #48]
    ldp     x5, x6, [sp, #32]
    ldp     x3, x4, [sp, #16]
    ldp     x1, x2, [sp], #160
    ret
.size z8_hs_rate_post_limit_entry, . - z8_hs_rate_post_limit_entry

.global z8_hs_rate_shutter_floor
.type z8_hs_rate_shutter_floor, %function
z8_hs_rate_shutter_floor:
    /* Preserve caller-saved registers (except w13 output and dead x16) and
     * NZCV: 0x40EF024C (csel w12, w13, w12, eq) reads NZCV from 0x40EF0244. */
    stp     x0, x1, [sp, #-160]!
    stp     x2, x3, [sp, #16]
    stp     x4, x5, [sp, #32]
    stp     x6, x7, [sp, #48]
    stp     x8, x9, [sp, #64]
    stp     x10, x11, [sp, #80]
    stp     x12, x14, [sp, #96]
    stp     x15, x17, [sp, #112]
    stp     x18, x30, [sp, #128]
    mrs     x16, nzcv
    str     x16, [sp, #144]
    bl      z8_hs_rate_shutter_floor_code
    mov     w13, w0                 /* 0xB0 (1/160 s) when C140 armed, else 0xA8 */
    ldr     x16, [sp, #144]
    msr     nzcv, x16
    ldp     x18, x30, [sp, #128]
    ldp     x15, x17, [sp, #112]
    ldp     x12, x14, [sp, #96]
    ldp     x10, x11, [sp, #80]
    ldp     x8, x9, [sp, #64]
    ldp     x6, x7, [sp, #48]
    ldp     x4, x5, [sp, #32]
    ldp     x2, x3, [sp, #16]
    ldp     x0, x1, [sp], #160
    movz    x16, #0x024c
    movk    x16, #0x40ef, lsl #16   /* 0x40EF024C: csel w12, w13, w12, eq */
    br      x16
.size z8_hs_rate_shutter_floor, . - z8_hs_rate_shutter_floor

.global z8_hs_rate_ae_denom_entry
.type z8_hs_rate_ae_denom_entry, %function
z8_hs_rate_ae_denom_entry:
    /* Replay 0x40ED3108 (ldr w8, [x8, w28, sxtw #2]), then ask
     * z8_hs_rate_ae_denom(w28, w8) whether to raise C120 (w28 == 1) to 160. */
    ldr     w8, [x8, w28, sxtw #2]
    stp     x0, x1, [sp, #-144]!
    stp     x2, x3, [sp, #16]
    stp     x4, x5, [sp, #32]
    stp     x6, x7, [sp, #48]
    stp     x9, x10, [sp, #64]
    stp     x11, x12, [sp, #80]
    stp     x13, x14, [sp, #96]
    stp     x15, x17, [sp, #112]
    stp     x18, x30, [sp, #128]
    mov     w0, w28
    mov     w1, w8
    bl      z8_hs_rate_ae_denom
    mov     w8, w0
    ldp     x18, x30, [sp, #128]
    ldp     x15, x17, [sp, #112]
    ldp     x13, x14, [sp, #96]
    ldp     x11, x12, [sp, #80]
    ldp     x9, x10, [sp, #64]
    ldp     x6, x7, [sp, #48]
    ldp     x4, x5, [sp, #32]
    ldp     x2, x3, [sp, #16]
    ldp     x0, x1, [sp], #144
    movz    x16, #0x310c
    movk    x16, #0x40ed, lsl #16   /* 0x40ED310C: add x1, sp, #0x10 */
    br      x16
.size z8_hs_rate_ae_denom_entry, . - z8_hs_rate_ae_denom_entry

.global z8_hs_rate_exp_lv_floor
.type z8_hs_rate_exp_lv_floor, %function
z8_hs_rate_exp_lv_floor:
    /* Replay 0x40D8309C (csel w22, w10, w11, eq) while NZCV from 0x40D83094
     * is intact, then raise w22 to 1/160..1/250 in photo C120 while C140 is
     * armed. Preserves x0..x15, x17, x18, x30 (x8/w9 stay live for 0x40D830A0). */
    csel    w22, w10, w11, eq
    stp     x0, x1, [sp, #-160]!
    stp     x2, x3, [sp, #16]
    stp     x4, x5, [sp, #32]
    stp     x6, x7, [sp, #48]
    stp     x8, x9, [sp, #64]
    stp     x10, x11, [sp, #80]
    stp     x12, x13, [sp, #96]
    stp     x14, x15, [sp, #112]
    stp     x17, x18, [sp, #128]
    str     x30, [sp, #144]
    mov     w0, w22
    bl      z8_hs_rate_exp_lv_tv192
    mov     w22, w0
    ldr     x30, [sp, #144]
    ldp     x17, x18, [sp, #128]
    ldp     x14, x15, [sp, #112]
    ldp     x12, x13, [sp, #96]
    ldp     x10, x11, [sp, #80]
    ldp     x8, x9, [sp, #64]
    ldp     x6, x7, [sp, #48]
    ldp     x4, x5, [sp, #32]
    ldp     x2, x3, [sp, #16]
    ldp     x0, x1, [sp], #160
    movz    x16, #0x30a0
    movk    x16, #0x40d8, lsl #16   /* 0x40D830A0: str w9, [x8] */
    br      x16
.size z8_hs_rate_exp_lv_floor, . - z8_hs_rate_exp_lv_floor

.global z8_hs_rate_exp_hs_floor
.type z8_hs_rate_exp_hs_floor, %function
z8_hs_rate_exp_hs_floor:
    /* Replay 0x40D849EC (ldr w21, [x9, w8, sxtw #2]) reading 0xA029E6B10
     * ({0x46e, 0x52e, 0x46e, 0x46e}). w8 == 1 is C120; override w21 with
     * z8_hs_rate_exp_hs_tv192(w21) when C140 is armed. Resumes at 0x40D849F8. */
    ldr     w21, [x9, w8, sxtw #2]
    cmp     w8, #1
    b.ne    1f
    stp     x0, x1, [sp, #-160]!
    stp     x2, x3, [sp, #16]
    stp     x4, x5, [sp, #32]
    stp     x6, x7, [sp, #48]
    stp     x8, x9, [sp, #64]
    stp     x10, x11, [sp, #80]
    stp     x12, x13, [sp, #96]
    stp     x14, x15, [sp, #112]
    stp     x17, x18, [sp, #128]
    str     x30, [sp, #144]
    mov     w0, w21
    bl      z8_hs_rate_exp_hs_tv192
    mov     w21, w0
    ldr     x30, [sp, #144]
    ldp     x17, x18, [sp, #128]
    ldp     x14, x15, [sp, #112]
    ldp     x12, x13, [sp, #96]
    ldp     x10, x11, [sp, #80]
    ldp     x8, x9, [sp, #64]
    ldp     x6, x7, [sp, #48]
    ldp     x4, x5, [sp, #32]
    ldp     x2, x3, [sp, #16]
    ldp     x0, x1, [sp], #160
1:  movz    x16, #0x49f8
    movk    x16, #0x40d8, lsl #16   /* 0x40D849F8: ldr x8, [x23] */
    br      x16
.size z8_hs_rate_exp_hs_floor, . - z8_hs_rate_exp_hs_floor

.global z8_hs_rate_exp_lv_tv_entry
.type z8_hs_rate_exp_lv_tv_entry, %function
z8_hs_rate_exp_lv_tv_entry:
    /* Replaces 0x40D83CBC (ldrh w0, [x11, w13, sxtw #1]) at the leaf return of
     * 0x40D83A90 (P/A liveview program-line TV lookup). Clamps w0 up to the
     * C140 Tv*192 floor while C140 is armed in photo C120, then resumes at
     * 0x40D83CC0 (ret). Preserves x1..x15, x17, x18, x30. */
    ldrh    w0, [x11, w13, sxtw #1]
    stp     x1, x2, [sp, #-144]!
    stp     x3, x4, [sp, #16]
    stp     x5, x6, [sp, #32]
    stp     x7, x8, [sp, #48]
    stp     x9, x10, [sp, #64]
    stp     x11, x12, [sp, #80]
    stp     x13, x14, [sp, #96]
    stp     x15, x17, [sp, #112]
    stp     x18, x30, [sp, #128]
    bl      z8_hs_rate_exp_lv_tv_clamp
    ldp     x18, x30, [sp, #128]
    ldp     x15, x17, [sp, #112]
    ldp     x13, x14, [sp, #96]
    ldp     x11, x12, [sp, #80]
    ldp     x9, x10, [sp, #64]
    ldp     x7, x8, [sp, #48]
    ldp     x5, x6, [sp, #32]
    ldp     x3, x4, [sp, #16]
    ldp     x1, x2, [sp], #144
    movz    x16, #0x3cc0
    movk    x16, #0x40d8, lsl #16   /* 0x40D83CC0: ret */
    br      x16
.size z8_hs_rate_exp_lv_tv_entry, . - z8_hs_rate_exp_lv_tv_entry

.global z8_hs_rate_exp_pa_clamp1
.type z8_hs_rate_exp_pa_clamp1, %function
z8_hs_rate_exp_pa_clamp1:
    /* Replaces 0x40D77170..0x40D7717C (P/A C120 clamp of [x19, #0x2f0]). */
    stp     x0, x1, [sp, #-160]!
    stp     x2, x3, [sp, #16]
    stp     x4, x5, [sp, #32]
    stp     x6, x7, [sp, #48]
    stp     x8, x9, [sp, #64]
    stp     x10, x11, [sp, #80]
    stp     x12, x13, [sp, #96]
    stp     x14, x15, [sp, #112]
    stp     x17, x18, [sp, #128]
    str     x30, [sp, #144]
    mov     w0, w8
    bl      z8_hs_rate_exp_pa_clamp
    str     w0, [x19, #0x2f0]
    ldr     x30, [sp, #144]
    ldp     x17, x18, [sp, #128]
    ldp     x14, x15, [sp, #112]
    ldp     x12, x13, [sp, #96]
    ldp     x10, x11, [sp, #80]
    ldp     x8, x9, [sp, #64]
    ldp     x6, x7, [sp, #48]
    ldp     x4, x5, [sp, #32]
    ldp     x2, x3, [sp, #16]
    ldp     x0, x1, [sp], #160
    movz    x16, #0x7180
    movk    x16, #0x40d7, lsl #16   /* 0x40D77180: ldr w22, [x19, #0x344] */
    br      x16
.size z8_hs_rate_exp_pa_clamp1, . - z8_hs_rate_exp_pa_clamp1

.global z8_hs_rate_exp_pa_clamp2
.type z8_hs_rate_exp_pa_clamp2, %function
z8_hs_rate_exp_pa_clamp2:
    /* Replaces 0x40D79A18..0x40D79A24 (P/A C120 clamp of [x20, #0x244]). */
    stp     x0, x1, [sp, #-160]!
    stp     x2, x3, [sp, #16]
    stp     x4, x5, [sp, #32]
    stp     x6, x7, [sp, #48]
    stp     x8, x9, [sp, #64]
    stp     x10, x11, [sp, #80]
    stp     x12, x13, [sp, #96]
    stp     x14, x15, [sp, #112]
    stp     x17, x18, [sp, #128]
    str     x30, [sp, #144]
    mov     w0, w8
    bl      z8_hs_rate_exp_pa_clamp
    str     w0, [x20, #0x244]
    ldr     x30, [sp, #144]
    ldp     x17, x18, [sp, #128]
    ldp     x14, x15, [sp, #112]
    ldp     x12, x13, [sp, #96]
    ldp     x10, x11, [sp, #80]
    ldp     x8, x9, [sp, #64]
    ldp     x6, x7, [sp, #48]
    ldp     x4, x5, [sp, #32]
    ldp     x2, x3, [sp, #16]
    ldp     x0, x1, [sp], #160
    movz    x16, #0x9a28
    movk    x16, #0x40d7, lsl #16   /* 0x40D79A28: ldr x8, [x23] */
    br      x16
.size z8_hs_rate_exp_pa_clamp2, . - z8_hs_rate_exp_pa_clamp2

.global z8_hs_rate_exp_pa_floor_entry
.type z8_hs_rate_exp_pa_floor_entry, %function
z8_hs_rate_exp_pa_floor_entry:
    /* Replaces 0x40D78278 (ldr w23, [x9, w8, sxtw #2]) reading 0xA029E6AE0.
     * w8 == 3 is C120; override w23 with z8_hs_rate_exp_pa_floor(). */
    ldr     w23, [x9, w8, sxtw #2]
    cmp     w8, #3
    b.ne    1f
    stp     x0, x1, [sp, #-160]!
    stp     x2, x3, [sp, #16]
    stp     x4, x5, [sp, #32]
    stp     x6, x7, [sp, #48]
    stp     x8, x9, [sp, #64]
    stp     x10, x11, [sp, #80]
    stp     x12, x13, [sp, #96]
    stp     x14, x15, [sp, #112]
    stp     x17, x18, [sp, #128]
    str     x30, [sp, #144]
    bl      z8_hs_rate_exp_pa_floor
    mov     w23, w0
    ldr     x30, [sp, #144]
    ldp     x17, x18, [sp, #128]
    ldp     x14, x15, [sp, #112]
    ldp     x12, x13, [sp, #96]
    ldp     x10, x11, [sp, #80]
    ldp     x8, x9, [sp, #64]
    ldp     x6, x7, [sp, #48]
    ldp     x4, x5, [sp, #32]
    ldp     x2, x3, [sp, #16]
    ldp     x0, x1, [sp], #160
1:  movz    x16, #0x827c
    movk    x16, #0x40d7, lsl #16   /* 0x40D7827C: ldrb w8, [x19, #0x3f5] */
    br      x16
.size z8_hs_rate_exp_pa_floor_entry, . - z8_hs_rate_exp_pa_floor_entry
