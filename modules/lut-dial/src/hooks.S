/* SPDX-License-Identifier: GPL-3.0-only
 * Entries of lut-dial in the middle of stock functions. module.json lists the sites.
 *
 * Most sites have a handler of sq-video or face-priority. Ours runs first and then goes on with that one
 * (<name>_next), which replays the replaced instruction. Where our tile is meant, the entry sets the
 * result and goes on behind the site instead.
 *
 * Register audit of the stock image (C 3.11):
 *  - All entries save x0 to x18, x29 and x30 around the call, so the next handler and the stock code find
 *    every register as before, except for the results that are named below. The C code uses no FP registers.
 *  - NZCV: the stock code sets the flags again before it reads them after 0x404CC4C8 (cmp w21), 0x404D3128,
 *    0x404D8CD4 (returns), 0x40523ED8, 0x405352FC (both call), 0x41020F80 (returns) and 0x4048BCE4. The
 *    next handlers of 0x4032DC80 and 0x4032DD60 (C64) compare again.
 *  - GOTO writes x16 only, and no code after its three targets reads x16 before a call.
 */
    .macro GOTO address
    movz x16, #(\address & 0xFFFF)
    movk x16, #(\address >> 16), lsl #16
    br   x16
    .endm

    .equ SAVED, 176

    .macro SAVE
    sub sp, sp, #SAVED
    stp x0,  x1,  [sp, #0]
    stp x2,  x3,  [sp, #16]
    stp x4,  x5,  [sp, #32]
    stp x6,  x7,  [sp, #48]
    stp x8,  x9,  [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x16, x17, [sp, #128]
    stp x18, x29, [sp, #144]
    str x30,      [sp, #160]
    .endm

    .macro RESTORE
    ldr x30,      [sp, #160]
    ldp x18, x29, [sp, #144]
    ldp x16, x17, [sp, #128]
    ldp x14, x15, [sp, #112]
    ldp x12, x13, [sp, #96]
    ldp x10, x11, [sp, #80]
    ldp x8,  x9,  [sp, #64]
    ldp x6,  x7,  [sp, #48]
    ldp x4,  x5,  [sp, #32]
    ldp x2,  x3,  [sp, #16]
    ldp x0,  x1,  [sp, #0]
    add sp, sp, #SAVED
    .endm

    .macro ENTRY name
    .section .text.\name, "ax", %progbits
    .balign 4
    .global \name
    .type \name, %function
\name:
    .endm

/* 0x40D4A6BC bl 0x40D5355C: is the Picture Control w0 a creative one? w19 has the steps of the dial. */
    ENTRY lut_dial_step_entry
    mov w1, w19
    b   lut_dial_step

/* 0x41020F80 stp w11, w8, [x21]: x21 = the decoded keys. The next handler stores w11 and w8 again, so
 * they must have the changed words. */
    ENTRY lut_dial_key_entry
    stp w11, w8, [x21]
    SAVE
    mov x0, x21
    bl  lut_dial_keys
    RESTORE
    ldp w11, w8, [x21]
    b   lut_dial_key_entry_next

/* 0x404D8CD4 strb w9, [x8, #521]: w9 = the tile is gray, [x22] = kind of i-menu, w21 = tile */
    ENTRY lut_dial_enable_entry
    SAVE
    mov w0, w9
    ldr w1, [x22]
    mov w2, w21
    bl  lut_dial_tile_disabled
    str x0, [sp, #72]                       /* x9 */
    RESTORE
    b   lut_dial_enable_entry_next

/* 0x404CC4C8 ldp w21, w22, [x10, #4]: w21 = tile. Results: w21 = 1 for a picture, w22 = its ID */
    ENTRY lut_dial_icon_entry
    SAVE
    mov w0, w21
    bl  lut_dial_tile_icon
    cbz w0, 1f
    mov w21, #1
    mov w22, w0
    RESTORE
    GOTO 0x404CC4CC
1:  RESTORE
    b   lut_dial_icon_entry_next

/* 0x404D3128 ldr w21, [x8, #8]: result w21 = text of the focused tile */
    ENTRY lut_dial_banner_entry
    SAVE
    bl  lut_dial_tile_title
    cbz w0, 1f
    mov w21, w0
    RESTORE
    GOTO 0x404D312C
1:  RESTORE
    b   lut_dial_banner_entry_next

/* 0x40523ED8 add x1, x19, #24: x19 = page, w20 = text, also the result */
    ENTRY lut_dial_grid_title_entry
    SAVE
    mov w0, w20
    mov x1, x19
    bl  lut_dial_grid_title
    mov w20, w0
    RESTORE
    b   lut_dial_grid_title_entry_next

/* 0x405352FC mov w1, w22: w22 = text, also the result. The function does not use it again. */
    ENTRY lut_dial_key_title_entry
    SAVE
    mov w0, w22
    bl  lut_dial_key_title
    mov w22, w0
    RESTORE
    b   lut_dial_key_title_entry_next

/* 0x4048B2BC, start of a function without arguments. It returns 0 after it has handled OK. */
    ENTRY lut_dial_activate_entry
    stp x29, x30, [sp, #-16]!
    bl  lut_dial_activate
    ldp x29, x30, [sp], #16
    cbz w0, 1f
    mov w0, #0
    ret
1:  b   lut_dial_activate_entry_next

/* 0x4048BCE0 ldr w9, [sp]: [sp] = type of the widget, [sp, #4] = tile. x8 is live in one stock case.
 * 0x4048BE00 is where the stock code goes after a handled touch. It sets x9 and w0. */
    ENTRY lut_dial_release_entry
    SAVE
    ldr  w0, [sp, #SAVED]
    ldrh w1, [sp, #SAVED + 4]
    bl   lut_dial_release
    cbz  w0, 1f
    RESTORE
    GOTO 0x4048BE00
1:  RESTORE
    b    lut_dial_release_entry_next

/* 0x4032DC80 b.lt: w8 = picture, x1 = result. The function has no stack frame. */
    ENTRY lut_dial_picture_entry
    SAVE
    mov w0, w8
    bl  lut_dial_picture
    cbz w0, 1f
    RESTORE
    ret
1:  RESTORE
    b   lut_dial_picture_entry_next

/* 0x4032DD60 ldr x9, [x9]: w0 = picture, x1 and x2 = results. The function has no stack frame. */
    ENTRY lut_dial_picture_data_entry
    SAVE
    bl  lut_dial_picture_data
    cbz w0, 1f
    RESTORE
    ret
1:  RESTORE
    b   lut_dial_picture_data_entry_next
