/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdint.h>

uint32_t dx_fx_gate;             /* 1: a DX lens may use the FX image area. Read by dx_fx_hooks.S */

void dx_fx_apply(const uint8_t *values)
{
    __atomic_store_n(&dx_fx_gate, values[0], __ATOMIC_RELEASE);
}
