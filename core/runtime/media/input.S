/* SPDX-License-Identifier: GPL-3.0-only */
/* Keep the original entry names for the LUT hook chain. */
#include "z8_input_regs.inc"
    .section .text.input_hooks, "ax", %progbits
    .align 2

#if !defined(Z8_NO_SQ_VIDEO) || !defined(Z8_NO_FACE_PRIORITY) || !defined(Z8_NO_FILMSIM_HDF) || defined(Z8_WITH_BIRD_AF)
/* ============================================================================
 * Hook 6: 0x41020F80 (stp w11, w8, [x21]) — Hotkey + Fn+Dial + Video i-Menu Input
 * ============================================================================ */
    .global sq_key_hook_entry
    .type sq_key_hook_entry, %function
sq_key_hook_entry:
    stp w11, w8, [x21]
    Z8_SAVE_CALLER
    mov x0, x20
    mov x1, x21
    bl  z8_input_key_decode
    Z8_RESTORE_CALLER
    b   sq_key_hook_resume
#endif

#if !defined(Z8_NO_SQ_VIDEO) || !defined(Z8_NO_FACE_PRIORITY) || defined(Z8_HAS_LUT_DIAL)
/* Forward other IDs to C64 or stock without touching the caller's buffers. */
#if defined(Z8_NO_SQ_VIDEO) && !defined(Z8_NO_FACE_PRIORITY)
#define ICON_BASE 0x810D
#define ICON_COUNT 1
#elif !defined(Z8_NO_SQ_VIDEO)
#define ICON_BASE 0x8100
#ifdef Z8_NO_FACE_PRIORITY
#define ICON_COUNT 13
#else
#define ICON_COUNT 14
#endif
#endif

/* ============================================================================
 * Hook 10: 0x4032DC80 — BMP Descriptor Provider Chain (0x8100..0x810D)
 *   Matches C64 hook_c64_bmp_desc ABI verbatim:
 *     w8 = bmp_id, x1 = output struct ([+0]=u16 type 0x0100, [+4]=u32 size, [+16]=u64 ptr)
 *     Non-matching IDs continue into the selected lookup.
 * ============================================================================ */
    .global sq_bmp_desc_entry
    .type sq_bmp_desc_entry, %function
sq_bmp_desc_entry:
#ifdef ICON_COUNT
    mov w10, #ICON_BASE
    sub w11, w8, w10
    cmp w11, #ICON_COUNT
    b.hs .Lsq_bmp_desc_chain
    stp x19, x30, [sp, #-32]!
    mov x19, x1
    mov w0, w8
    add x1, sp, #16
    bl  z8_input_bmp_lookup
    mov w8, #0x0100
    ldr w9, [sp, #16]
    strh w8, [x19]
    str  w9, [x19, #4]
    str  x0, [x19, #16]
    ldp x19, x30, [sp], #32
    ret
.Lsq_bmp_desc_chain:
#endif
#ifdef Z8_NO_C64_SLOTS
    /* Replay the stock comparison and its displaced b.lt, preserving NZCV. */
    cmp w8, w9
    b.ge 1f
    b sq_bmp_desc_taken
1:  b sq_bmp_desc_resume
#else
    b   sq_c64_bmp_desc_chain
#endif

/* ============================================================================
 * Hook 11: 0x4032DD60 — BMP Pointer Provider Chain (0x8100..0x810D)
 *   Matches C64 hook_c64_bmp_ptr ABI verbatim:
 *     w0 = bmp_id, x1 = uint32_t *size_out, x2 = const uint8_t **ptr_out
 *     Non-matching IDs continue into the selected lookup.
 * ============================================================================ */
    .global sq_bmp_ptr_entry
    .type sq_bmp_ptr_entry, %function
sq_bmp_ptr_entry:
#ifdef ICON_COUNT
    mov w11, #ICON_BASE
    sub w12, w0, w11
    cmp w12, #ICON_COUNT
    b.hs .Lsq_bmp_ptr_chain
    stp x19, x20, [sp, #-32]!
    str x30, [sp, #16]
    mov x19, x1
    mov x20, x2
    bl  z8_input_bmp_lookup
    str x0, [x20]
    ldr x30, [sp, #16]
    ldp x19, x20, [sp], #32
    ret
.Lsq_bmp_ptr_chain:
#endif
#ifdef Z8_NO_C64_SLOTS
    /* w10 = table stride. Stock csel after the displaced load consumes NZCV. */
    mov w10, #24
    cmp w8, w0
    ldr x9, [x9]
    b sq_bmp_ptr_resume
#else
    b   sq_c64_bmp_ptr_chain
#endif
#endif

/* Only link continuations for sites that the LUT dial actually intercepts.
 * The tile and banner may already be routed through the NFP adapter. */
#if defined(Z8_HAS_LUT_DIAL) && defined(Z8_NO_SQ_VIDEO)
    .global z8_input_enable_stock
z8_input_enable_stock:
    strb w9, [x8, #521]
    b    sq_imenu_enable_resume

    .global sq_imenu_tile0_default
sq_imenu_tile0_default:
    ldp  w21, w22, [x10, #4]
    b    sq_imenu_tile0_resume

    .global z8_input_banner_stock
z8_input_banner_stock:
    ldr  w21, [x8, #8]
    b    sq_imenu_banner_chain

    .global z8_input_activate_stock
z8_input_activate_stock:
    sub  sp, sp, #0x30
    b    sq_imenu_activate_resume

    .global z8_input_release_stock
z8_input_release_stock:
    ldr  w9, [sp]
    b    sq_imenu_release_resume

    .global z8_input_grid_stock
z8_input_grid_stock:
    add  x1, x19, #24
    b    sq_g1_banner_text_resume
#endif

#if defined(Z8_HAS_LUT_DIAL) && defined(Z8_NO_FACE_PRIORITY)
    .global z8_input_button_stock
z8_input_button_stock:
    mov  w1, w22
    b    fp_f2_focus_text_resume
#endif

    .section .text.z8_plane3_box_stock, "ax", %progbits
    .align 2
    .global z8_plane3_box_stock
z8_plane3_box_stock:
    movz x16, #0x171C
    movk x16, #0x4038, lsl #16
    br   x16
