/* SPDX-License-Identifier: GPL-3.0-only
 * Nikon Z8 (C 3.11) DX-lens image-area entries. module.json lists their stock sites.
 *
 * An entry reads the word dx_fx_gate (1 = a DX lens may use the FX image area, 0 = stock).
 * On: sites 1, 2, 4 and 5 take the branch that they replace. Sites 6 to 8 do not take it. Site 3
 * sets w8 to 0. The predicate returns 0. These are the stock paths for a set exception flag.
 * Off: the entry replays the replaced instruction and returns to the stock flow.
 *
 * Register audit of the stock image.
 *  - Sites 4 to 8 follow a bl, so x16, x17 and NZCV are already clobbered by the call. The five
 *    functions (from 0x405DFF60, 0x4067C438, 0x4081C700, 0x4081CDD4 and 0x4083FF80) do not use
 *    x16 or x17.
 *  - Sites 1 to 3 are in the leaf functions 0x40ED90D0 and 0x40ED8F74. Both have no stack frame
 *    and use only x0 to x15 (never x16 or x17). All 24 and 26 calls enter them with bl.
 *  - No site replaces a b.cond, and the code after sites 1 to 3 sets the flags again before it
 *    reads them. The trampolines do not set NZCV.
 *  - x16 and x17 hold no live value at any site. The trampolines write only x16, w17, and the
 *    result register of the replaced instruction (w8 at site 3, w0 in the predicate).
 *  - The trampolines do not use the stack, do not write memory and contain no bl.
 */
    .macro GOTO address
    movz x16, #(\address & 0xFFFF)
    movk x16, #(\address >> 16), lsl #16
    br   x16
    .endm

    .section .text.dx_fx_hooks, "ax", %progbits
    .align 2

/* 1: 0x40ED91C0 cbnz w9, 0x40ED91CC. On: the branch is taken. */
    .global dx_fx_area_skip_entry
    .type   dx_fx_area_skip_entry, %function
dx_fx_area_skip_entry:
    ldr  x16, =dx_fx_gate
    ldr  w17, [x16]
    cbz  w17, 1f
    GOTO 0x40ED91CC
1:  cbnz w9, 2f
    GOTO 0x40ED91C4
2:  GOTO 0x40ED91CC

/* 2: 0x40ED9174 cbnz w9, 0x40ED9140. On: the branch is taken. */
    .global dx_fx_area_skip_hi_entry
    .type   dx_fx_area_skip_hi_entry, %function
dx_fx_area_skip_hi_entry:
    ldr  x16, =dx_fx_gate
    ldr  w17, [x16]
    cbz  w17, 1f
    GOTO 0x40ED9140
1:  cbnz w9, 2f
    GOTO 0x40ED9178
2:  GOTO 0x40ED9140

/* 3: 0x40ED8F9C and w8, w9, w8. On: w8 = 0 (no DX frame-size rewrite), then the next instruction. */
    .global dx_fx_frame_fx_entry
    .type   dx_fx_frame_fx_entry, %function
dx_fx_frame_fx_entry:
    ldr  x16, =dx_fx_gate
    ldr  w17, [x16]
    cbz  w17, 1f
    mov  w8, wzr
    GOTO 0x40ED8FA0
1:  and  w8, w9, w8
    GOTO 0x40ED8FA0

/* 4: 0x405E0560 cbnz w0, 0x405E0574. On: the branch is taken. */
    .global dx_fx_route_ok_entry
    .type   dx_fx_route_ok_entry, %function
dx_fx_route_ok_entry:
    ldr  x16, =dx_fx_gate
    ldr  w17, [x16]
    cbz  w17, 1f
    GOTO 0x405E0574
1:  cbnz w0, 2f
    GOTO 0x405E0564
2:  GOTO 0x405E0574

/* 5: 0x4067C478 cbz w0, 0x4067C490. On: the branch is taken. */
    .global dx_fx_route_skip_entry
    .type   dx_fx_route_skip_entry, %function
dx_fx_route_skip_entry:
    ldr  x16, =dx_fx_gate
    ldr  w17, [x16]
    cbz  w17, 1f
    GOTO 0x4067C490
1:  cbz  w0, 2f
    GOTO 0x4067C47C
2:  GOTO 0x4067C490

/* 6 to 8: USB cbz w0 sites. On: continue with the next instruction. Off: replay the cbz. */
    .global dx_fx_ptp_a_entry
    .type   dx_fx_ptp_a_entry, %function
dx_fx_ptp_a_entry:
    ldr  x16, =dx_fx_gate
    ldr  w17, [x16]
    cbz  w17, 1f
    GOTO 0x4081C72C
1:  cbz  w0, 2f
    GOTO 0x4081C72C
2:  GOTO 0x4081C768

    .global dx_fx_ptp_b_entry
    .type   dx_fx_ptp_b_entry, %function
dx_fx_ptp_b_entry:
    ldr  x16, =dx_fx_gate
    ldr  w17, [x16]
    cbz  w17, 1f
    GOTO 0x4081CDE8
1:  cbz  w0, 2f
    GOTO 0x4081CDE8
2:  GOTO 0x4081CE10

    .global dx_fx_ptp_c_entry
    .type   dx_fx_ptp_c_entry, %function
dx_fx_ptp_c_entry:
    ldr  x16, =dx_fx_gate
    ldr  w17, [x16]
    cbz  w17, 1f
    GOTO 0x4083FFD8
1:  cbz  w0, 2f
    GOTO 0x4083FFD8
2:  GOTO 0x4083FFF8

/* 9: predicate table entry. On: return 0. Off: tail-call the stock predicate. x30 is intact. */
    .global dx_fx_pred38_entry
    .type   dx_fx_pred38_entry, %function
dx_fx_pred38_entry:
    ldr  x16, =dx_fx_gate
    ldr  w17, [x16]
    cbz  w17, 1f
    mov  w0, wzr
    ret
1:  GOTO 0x403A3AC4

    .ltorg
