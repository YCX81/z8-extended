/* SPDX-License-Identifier: GPL-3.0-only
 * Nikon Z8 (C 3.11) Pure-EL1 DX-lens simulation trampoline (module dx-fx-sim).
 *
 * Verification builds only (--enable dx-fx-sim). A release build keeps 0x4101553C stock.
 *
 * 0x4101553C is the entry of the stock property lookup (mov w8, w0). Every read of a camera
 * property passes through it: w0 is the property id and x1 the output pointer. The build replaces
 * the entry instruction with a b to dx_fx_sim_get_entry. The trampoline checks for two properties
 * before it reads the simulation word:
 *  - 0x4002D0C (DX lens attribute): when the simulation word is not 0, store the word (1, 2 or 3)
 *    through x1 and return 1.
 *  - 0x4002D13 (FX-area exemption flag, stock default 1 on an FX lens): when the simulation word
 *    is not 0, store 0 through x1 and return 1, so the stock guards behave as with a real DX lens
 *    whose exemption flag is 0.
 *  - Any other id, or simulation word 0: replay mov w8, w0 and branch to 0x41015540 (dx_fx_sim_next).
 * Bit 0 distinguishes the two matched ids (0x4002D0C is even, 0x4002D13 is odd).
 * The simulation word at dx_fx_sim_va (0xA116D348C) holds 0 or 1, 2, 3 from FWEXT/DXLENS.SIM.
 * ext_cfg.c writes it through dxfx_sim_set() and dxfx_sim_refresh().
 *
 * Register and flag audit of the stock image.
 *  - Ten stock call sites enter 0x4101553C, all with bl. No literal in the image holds its address.
 *    x16 and x17 are scratch after a bl, and none of the callers reads x16 or x17 again before ret.
 *  - The stock body (0x41015540 to 0x41015614) uses w0, x1 and x8 to x11 only, so the x16 left by
 *    the id compare does not reach it. w0 is its argument and w8 its own scratch register.
 *  - cmp sets NZCV. The entry flags of a function entered with bl are undefined, and the stock body
 *    sets the flags before it reads them: 0x41015540 str, 0x41015544 mov, 0x41015548 ubfx, then
 *    cmp at 0x4101554C and the first b.cond at 0x41015550.
 *  - The trampoline does not use the stack and contains no bl.
 */
    .section .text.dx_fx_sim_hooks, "ax", %progbits
    .align 2

    .global dx_fx_sim_get_entry
    .type   dx_fx_sim_get_entry, %function
dx_fx_sim_get_entry:
    movz x16, #0x2d0c
    movk x16, #0x400, lsl #16
    sub  w16, w0, w16
    cbz  w16, 2f
    cmp  w16, #7
    b.ne 1f
2:  ldr  x16, =dx_fx_sim_va
    ldr  w17, [x16]
    cbz  w17, 1f
    tbz  w0, #0, 3f
    mov  w17, wzr
3:  str  w17, [x1]
    mov  w0, #1
    ret
1:  mov  w8, w0
    b    dx_fx_sim_next

    .ltorg
