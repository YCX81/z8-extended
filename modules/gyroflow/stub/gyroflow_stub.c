/* SPDX-License-Identifier: GPL-3.0-only
 * Zero-overhead scalar stub linked when the optional `gyroflow` module is
 * disabled (guarantees zero IMU/IRQ/BodyVR ROM hooks).
 */
#include <stdint.h>
#include "z8_gyroflow_abi.h"

void z8_gf_el1_init(uint32_t config_flags)
{
    (void)config_flags;
}

int z8_gf_el1_worker_poll(void)
{
    return 0;
}

void z8_gf_el1_get_snapshot(Z8GfTelemSnapshot *out)
{
    uint32_t i;
    if (!out) return;
    for (i = 0u; i < (uint32_t)sizeof(*out); ++i) {
        ((uint8_t *)out)[i] = 0u;
    }
}
