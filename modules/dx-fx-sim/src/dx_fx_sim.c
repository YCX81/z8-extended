/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdint.h>

uint32_t dx_fx_sim_lens;         /* the simulated DX lens attribute, 0: no simulation. Read by dx_fx_sim_hooks.S */

void dx_fx_sim_apply(const uint8_t *values)
{
    __atomic_store_n(&dx_fx_sim_lens, values[0], __ATOMIC_RELEASE);
}
