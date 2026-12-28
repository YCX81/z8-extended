/* SPDX-License-Identifier: GPL-3.0-only
 * Nikon Z8 (C 3.11) Pure-EL1 DX-lens image-area trampolines.
 *
 * Each stock code site below becomes a b to its trampoline entry. The trampoline reads the 32-bit
 * gate word at dx_fx_gate_va (1 = a DX lens may use the FX image area, 0 = stock behavior).
 * On: sites 1, 2, 4 and 5 branch to <stem>_target. Sites 6 to 8 branch to <stem>_next. Site 3
 * sets w8 to 0 and branches to <stem>_next. The predicate returns 0. These are the stock paths
 * for a set exception flag.
 * Off: the trampoline replays the replaced instruction and returns to the stock flow.
 *
 * Site table, one line per code site (tests/test_dx_fx_hooks.py parses these lines).
 * Fields: site VA, stock instruction word, trampoline symbol, stock target when the branch is
 * taken, next instruction. The last two fields arrive as --defsym <stem>_target and <stem>_next.
# DXFX_SITE 0x40ED91C0 69000035 dx_fx_area_skip_entry 0x40ED91CC 0x40ED91C4
# DXFX_SITE 0x40ED9174 69feff35 dx_fx_area_skip_hi_entry 0x40ED9140 0x40ED9178
# DXFX_SITE 0x40ED8F9C 2801080a dx_fx_frame_fx_entry 0x40ED8FA0 0x40ED8FA0
# DXFX_SITE 0x405E0560 a0000035 dx_fx_route_ok_entry 0x405E0574 0x405E0564
# DXFX_SITE 0x4067C478 c0000034 dx_fx_route_skip_entry 0x4067C490 0x4067C47C
# DXFX_SITE 0x4081C728 00020034 dx_fx_ptp_a_entry 0x4081C768 0x4081C72C
# DXFX_SITE 0x4081CDE4 60010034 dx_fx_ptp_b_entry 0x4081CE10 0x4081CDE8
# DXFX_SITE 0x4083FFD4 20010034 dx_fx_ptp_c_entry 0x4083FFF8 0x4083FFD8
 * dx_fx_pred38_entry is the ninth entry. It replaces the predicate table pointer at 0x42DEC560
 * (stock 0x403A3AC4, passed as dx_fx_pred38_stock). The last defsym is dx_fx_gate_va.
 *
 * Off path. The linker script places the trampolines at the end of reserve_font_a (0x4094B000 to
 * 0x40951000), because .ext_menu is full. The stock addresses lie from the predicate 0x403A3AC4,
 * about 5.9 MB below the slot, to 0x40ED91CC, about 5.8 MB above it. Both distances are outside
 * the +/-1 MB range of cbz and cbnz and inside the +/-128 MB range of b. Each off path therefore
 * branches to a local label and then uses b to reach the stock target.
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
    .section .text.dx_fx_hooks, "ax", %progbits
    .align 2

/* 1: 0x40ED91C0 cbnz w9, 0x40ED91CC. On: branch to the taken target. */
    .global dx_fx_area_skip_entry
    .type   dx_fx_area_skip_entry, %function
dx_fx_area_skip_entry:
    ldr  x16, =dx_fx_gate_va
    ldr  w17, [x16]
    cbz  w17, 1f
    b    dx_fx_area_skip_target
1:  cbnz w9, 2f
    b    dx_fx_area_skip_next
2:  b    dx_fx_area_skip_target

/* 2: 0x40ED9174 cbnz w9, 0x40ED9140. On: branch to the taken target. */
    .global dx_fx_area_skip_hi_entry
    .type   dx_fx_area_skip_hi_entry, %function
dx_fx_area_skip_hi_entry:
    ldr  x16, =dx_fx_gate_va
    ldr  w17, [x16]
    cbz  w17, 1f
    b    dx_fx_area_skip_hi_target
1:  cbnz w9, 2f
    b    dx_fx_area_skip_hi_next
2:  b    dx_fx_area_skip_hi_target

/* 3: 0x40ED8F9C and w8, w9, w8. On: w8 = 0 (no DX frame-size rewrite), then the next instruction. */
    .global dx_fx_frame_fx_entry
    .type   dx_fx_frame_fx_entry, %function
dx_fx_frame_fx_entry:
    ldr  x16, =dx_fx_gate_va
    ldr  w17, [x16]
    cbz  w17, 1f
    mov  w8, wzr
    b    dx_fx_frame_fx_next
1:  and  w8, w9, w8
    b    dx_fx_frame_fx_next

/* 4: 0x405E0560 cbnz w0, 0x405E0574. On: branch to the taken target. */
    .global dx_fx_route_ok_entry
    .type   dx_fx_route_ok_entry, %function
dx_fx_route_ok_entry:
    ldr  x16, =dx_fx_gate_va
    ldr  w17, [x16]
    cbz  w17, 1f
    b    dx_fx_route_ok_target
1:  cbnz w0, 2f
    b    dx_fx_route_ok_next
2:  b    dx_fx_route_ok_target

/* 5: 0x4067C478 cbz w0, 0x4067C490. On: branch to the taken target. */
    .global dx_fx_route_skip_entry
    .type   dx_fx_route_skip_entry, %function
dx_fx_route_skip_entry:
    ldr  x16, =dx_fx_gate_va
    ldr  w17, [x16]
    cbz  w17, 1f
    b    dx_fx_route_skip_target
1:  cbz  w0, 2f
    b    dx_fx_route_skip_next
2:  b    dx_fx_route_skip_target

/* 6 to 8: USB cbz w0 sites. On: continue with the next instruction. Off: replay the cbz. */
    .global dx_fx_ptp_a_entry
    .type   dx_fx_ptp_a_entry, %function
dx_fx_ptp_a_entry:
    ldr  x16, =dx_fx_gate_va
    ldr  w17, [x16]
    cbz  w17, 1f
    b    dx_fx_ptp_a_next
1:  cbz  w0, 2f
    b    dx_fx_ptp_a_next
2:  b    dx_fx_ptp_a_target

    .global dx_fx_ptp_b_entry
    .type   dx_fx_ptp_b_entry, %function
dx_fx_ptp_b_entry:
    ldr  x16, =dx_fx_gate_va
    ldr  w17, [x16]
    cbz  w17, 1f
    b    dx_fx_ptp_b_next
1:  cbz  w0, 2f
    b    dx_fx_ptp_b_next
2:  b    dx_fx_ptp_b_target

    .global dx_fx_ptp_c_entry
    .type   dx_fx_ptp_c_entry, %function
dx_fx_ptp_c_entry:
    ldr  x16, =dx_fx_gate_va
    ldr  w17, [x16]
    cbz  w17, 1f
    b    dx_fx_ptp_c_next
1:  cbz  w0, 2f
    b    dx_fx_ptp_c_next
2:  b    dx_fx_ptp_c_target

/* 9: predicate table entry. On: return 0. Off: tail-call the stock predicate. x30 is intact. */
    .global dx_fx_pred38_entry
    .type   dx_fx_pred38_entry, %function
dx_fx_pred38_entry:
    ldr  x16, =dx_fx_gate_va
    ldr  w17, [x16]
    cbz  w17, 1f
    mov  w0, wzr
    ret
1:  b    dx_fx_pred38_stock

    .ltorg
