/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * The two stock-site trampolines of the C30 40 fps option.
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
