/* SPDX-License-Identifier: GPL-3.0-only */
/* Two sites of the stock boot code of C 3.11. See boot_zone.h. */
.section .text.boot_zone_hooks, "ax", %progbits
.balign 4

/* BL at 0x40D6950C instead of `and w19, w10, w8, lsr #6`, which sets w19 to 1 if DRAM kept its
 * contents. The caller has saved x30 and reloads the scratch registers it needs. */
.global z8_boot_check_entry
.type z8_boot_check_entry, %function
z8_boot_check_entry:
    str     x30, [sp, #-16]!
    and     w0, w10, w8, lsr #6
    bl      z8_boot_check
    mov     w19, w0
    ldr     x30, [sp], #16
    ret
.size z8_boot_check_entry, . - z8_boot_check_entry

/* BL at 0x41184DD0 instead of the stock copy. w0..w3 hold its arguments, w19 the segment. */
.global z8_boot_copy_entry
.type z8_boot_copy_entry, %function
z8_boot_copy_entry:
    mov     w4, w19
    b       z8_boot_copy
.size z8_boot_copy_entry, . - z8_boot_copy_entry
