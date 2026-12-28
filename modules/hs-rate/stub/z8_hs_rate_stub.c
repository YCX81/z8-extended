/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Zero-overhead stub of modules/hs-rate, linked in every build without
 * --with-nfp. The stock 30 and 120 fps stand: the rate sites and the six
 * post-release calls stay stock, and nothing reaches the state block.
 */
#include <stddef.h>

#include "z8_hs_rate_abi.h"

int z8_hs_rate_engaged(void)
{
    return 0;
}

int z8_hs_rate_frame_engaged(uint64_t step_ctx)
{
    (void)step_ctx;
    return 0;
}

int z8_hs_rate_meta_engaged(uint64_t meta_src)
{
    (void)meta_src;
    return 0;
}

uint32_t z8_hs_rate_c40_num(uint32_t kind, uint32_t idx)
{
    (void)kind;
    (void)idx;
    return 0u;
}

uint32_t z8_hs_rate_c140_num(uint32_t kind, uint32_t idx)
{
    (void)kind;
    (void)idx;
    return 0u;
}

uint32_t z8_hs_rate_post_limit(uint32_t option)
{
    (void)option;
    return 0u;
}

uint32_t z8_hs_rate_shutter_floor_code(void)
{
    return (uint32_t)Z8_HS_RATE_SHUTTER_1_125;
}

uint32_t z8_hs_rate_ae_denom(uint32_t hs_idx, uint32_t stock_denom)
{
    (void)hs_idx;
    return stock_denom;
}

int32_t z8_hs_rate_exp_lv_tv192(int32_t stock_tv192)
{
    return stock_tv192;
}

int32_t z8_hs_rate_exp_hs_tv192(int32_t stock_tv192)
{
    return stock_tv192;
}

int32_t z8_hs_rate_exp_lv_tv_clamp(int32_t stock_tv192)
{
    return stock_tv192;
}

int32_t z8_hs_rate_exp_pa_floor(void)
{
    return Z8_HS_RATE_TV192_PA_STOCK;
}

int32_t z8_hs_rate_exp_pa_clamp(int32_t tv192)
{
    return (tv192 < Z8_HS_RATE_TV192_PA_STOCK) ? Z8_HS_RATE_TV192_PA_STOCK : tv192;
}

volatile Z8HsRateState *z8_hs_rate_state(void)
{
    return NULL;
}

void z8_hs_rate_hw_apply(uint32_t c30_rate, uint32_t c120_rate)
{
    (void)c30_rate;
    (void)c120_rate;
}
