/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Host C11 ASan + UBSan unit tests for the zero-overhead stub of
 * modules/hs-rate, the code linked in every build without --with-nfp.
 * The stock 30 and 120 fps must stand: every entry point says "not engaged".
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "z8_hs_rate_abi.h"

int main(void)
{
    assert(z8_hs_rate_engaged() == 0);
    assert(z8_hs_rate_frame_engaged(0u) == 0);
    assert(z8_hs_rate_frame_engaged(UINT64_C(0xA00020000)) == 0);
    assert(z8_hs_rate_meta_engaged(0u) == 0);
    assert(z8_hs_rate_meta_engaged(UINT64_C(0xA00020000)) == 0);
    assert(z8_hs_rate_c40_num(2u, 4u) == 0u);
    assert(z8_hs_rate_c40_num(0u, 0u) == 0u);
    assert(z8_hs_rate_c140_num(14u, 0u) == 0u);
    assert(z8_hs_rate_c140_num(0u, 0u) == 0u);
    assert(z8_hs_rate_post_limit(0u) == 0u);
    assert(z8_hs_rate_post_limit(3u) == 0u);
    assert(z8_hs_rate_shutter_floor_code() == (uint32_t)Z8_HS_RATE_SHUTTER_1_125);
    assert(z8_hs_rate_ae_denom(1u, 120u) == 120u);
    assert(z8_hs_rate_exp_lv_tv192(0x52E) == 0x52E);
    assert(z8_hs_rate_exp_hs_tv192(0x52E) == 0x52E);
    assert(z8_hs_rate_exp_lv_tv_clamp(0x52E) == 0x52E);
    assert(z8_hs_rate_exp_pa_floor() == Z8_HS_RATE_TV192_PA_STOCK);
    assert(z8_hs_rate_exp_pa_clamp(0x480) == Z8_HS_RATE_TV192_PA_STOCK);
    assert(z8_hs_rate_state() == NULL);

    z8_hs_rate_hw_apply(1u, 1u);
    assert(z8_hs_rate_engaged() == 0);
    assert(z8_hs_rate_frame_engaged(UINT64_C(0xA00020000)) == 0);
    assert(z8_hs_rate_meta_engaged(0u) == 0);
    assert(z8_hs_rate_meta_engaged(UINT64_C(0xA00020000)) == 0);
    assert(z8_hs_rate_c40_num(2u, 4u) == 0u);
    assert(z8_hs_rate_c140_num(14u, 0u) == 0u);
    assert(z8_hs_rate_post_limit(0u) == 0u);

    printf("ALL HS-RATE STUB HOST TESTS PASSED\n");
    return 0;
}
