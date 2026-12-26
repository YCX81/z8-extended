/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * The pure rules of modules/hs-rate (C30 40 fps and C120 140 fps): the state
 * block, the gate, the rate numerator, shutter floor, and post-release count.
 * Nothing here reads a stock address; the EL1 runtime passes the stock inputs in.
 */
#include <stddef.h>

#include "z8_hs_rate_abi.h"

enum {
    RATE_MODE_C30  = 3u,   /* the release dial and the capture mode of C30 */
    RATE_MODE_C120 = 4u,   /* the same for C120 */
    POST_OPTIONS   = 3u    /* time options of the post-release count; Max and the rest go to stock */
};

/* The state block is words only. No libc: this file also builds freestanding
 * without the string.h shim. */
static void zero_words(uint32_t *w, size_t n)
{
    while (n-- != 0u)
        *w++ = 0u;
}

void z8_hs_rate_state_init(Z8HsRateState *st)
{
    zero_words((uint32_t *)st, sizeof(*st) / sizeof(uint32_t));
    st->magic = Z8_HS_RATE_MAGIC;
    st->version = Z8_HS_RATE_VERSION;
    st->c40_num = Z8_HS_RATE_C40_NUM_DEFAULT;
    st->c140_num = Z8_HS_RATE_C140_NUM_DEFAULT;
}

int z8_hs_rate_state_valid(const Z8HsRateState *st)
{
    return st != NULL && st->magic == Z8_HS_RATE_MAGIC && st->version == Z8_HS_RATE_VERSION;
}

/* Whole frames per second at a rate numerator. */
static uint32_t frames_per_second(uint32_t num)
{
    return (num + 500u) / 1000u;
}

/* The numerator of one option while its gate passes, else 0. */
static uint32_t gated_num(const Z8HsRateState *st, const Z8HsRateInputs *in, int is_c140)
{
    uint32_t on, num, lo, hi;

    if (!z8_hs_rate_state_valid(st) || in == NULL)
        return 0u;
    if (is_c140) {
        on = st->c140_on;
        num = st->c140_num;
        lo = Z8_HS_RATE_C140_NUM_MIN;
        hi = Z8_HS_RATE_C140_NUM_MAX;
    } else {
        on = st->c40_on;
        num = st->c40_num;
        lo = Z8_HS_RATE_C40_NUM_MIN;
        hi = Z8_HS_RATE_C40_NUM_MAX;
    }
    if (on != 1u || num < lo || num > hi)
        return 0u;
    if (in->photo != 1u || in->ds_218c != 0u)
        return 0u;
    if (in->rel_mode != in->hsfc_mode)
        return 0u;
    if (in->rel_mode != (is_c140 ? RATE_MODE_C120 : RATE_MODE_C30))
        return 0u;
    return num;
}

uint32_t z8_hs_rate_num(const Z8HsRateState *st, const Z8HsRateInputs *in, int is_c140)
{
    return gated_num(st, in, is_c140);
}

uint32_t z8_hs_rate_post_count(const Z8HsRateState *st, const Z8HsRateInputs *in,
                               int is_c140, uint32_t option)
{
    uint32_t num = gated_num(st, in, is_c140);

    if (option >= POST_OPTIONS || num == 0u)
        return 0u;
    return (option + 1u) * frames_per_second(num);
}

int z8_hs_rate_c140_armed(const Z8HsRateState *st)
{
    if (!z8_hs_rate_state_valid(st))
        return 0;
    return st->c140_on == 1u &&
           st->c140_num >= Z8_HS_RATE_C140_NUM_MIN &&
           st->c140_num <= Z8_HS_RATE_C140_NUM_MAX;
}

int32_t z8_hs_rate_slowest_code(uint32_t step_mode, int c140_on)
{
    if (c140_on != 1)
        return Z8_HS_RATE_SHUTTER_1_125;
    if (step_mode == Z8_HS_RATE_EV_STEP_1_3)
        return Z8_HS_RATE_SHUTTER_1_160;
    if (step_mode == Z8_HS_RATE_EV_STEP_1_2)
        return Z8_HS_RATE_SHUTTER_1_180;
    return Z8_HS_RATE_SHUTTER_1_250;
}

int32_t z8_hs_rate_clamp_shutter(int32_t code, int32_t slowest)
{
    return (code < slowest) ? slowest : code;
}

uint32_t z8_hs_rate_bump(uint32_t *counter)
{
    if (*counter != UINT32_MAX)
        ++*counter;
    return *counter;
}

uint32_t z8_hs_rate_state_bytes(void)
{
    return (uint32_t)sizeof(Z8HsRateState);
}
