/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "mf_signal.h"
#include "mf_confirm_abi.h"

static void test_route_b_deadzone_monotonic_and_invalid(void)
{
    mf_route_b_filter_t flt;
    mf_guide_snapshot_t s;
    mf_signal_reset(&flt);

    /* Invalid sentinel 0x7FFFFFFF or dir_raw 0/4 hides arrows before any valid lock */
    mf_signal_eval_route_b(&flt, 2u, 0u, Z8_MF_DEFOCUS_INVALID, 8192, 10u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);
    mf_signal_eval_route_b(&flt, 4u, 0u, 16000, 8192, 20u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);
    mf_signal_eval_route_b(&flt, 0u, 0u, 16000, 8192, 30u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);

    /* Monotonic shifted-log compression across 31x -> 15x -> 7x -> 3x -> 1.2x -> IN_FOCUS
     * using realistic Q8-um thresholds (8192 = 32 um). */
    uint16_t prev_q12 = 4096u;
    int32_t th = 8192;
    int32_t steps[5] = { 31 * th, 15 * th, 7 * th, 3 * th, (th * 6) / 5 };
    uint32_t t = 100u;
    for (int i = 0; i < 5; ++i) {
        for (int k = 0; k < 25; ++k) {
            t += 17u;
            mf_signal_eval_route_b(&flt, 2u, 0u, steps[i], th, t, &s);
        }
        assert(s.valid == 1u && s.source_mode == 1u && s.dir == MF_GUIDE_DIR_NEAR);
        assert(s.spread_q12 <= prev_q12);
        if (i > 0) assert(s.spread_q12 < prev_q12);
        prev_q12 = s.spread_q12;
    }
    /* At 1.2x thresh, shifted-log maps cleanly near bottom without the old 24/255 double-offset */
    assert(s.spread_q12 < 300u);

    /* Ramp below 1.10x thresh, then stock IN_FOCUS enters immediately with spread == 0 */
    for (int k = 0; k < 12; ++k) {
        t += 17u;
        mf_signal_eval_route_b(&flt, 2u, 0u, th, th, t, &s);
    }
    t += 17u;
    mf_signal_eval_route_b(&flt, 1u, 1u, 2000, th, t, &s);
    assert(s.valid == 1u && s.source_mode == 1u && s.dir == MF_GUIDE_DIR_IN_FOCUS);
    assert(s.spread_q8 == 0u && s.spread_q12 == 0u);
}

static void test_route_b_median_rejects_single_spike_and_same_seq_is_noop(void)
{
    mf_route_b_filter_t flt;
    mf_guide_snapshot_t s1, s2, s3;
    mf_signal_reset(&flt);

    int32_t th = 8192;
    uint32_t seq = 1u;
    for (int k = 0; k < 6; ++k) {
        mf_signal_eval_route_b_sync(&flt, seq++, 3u, 0u, -2 * th, th,
                                    (uint32_t)(100 + k * 33), (uint32_t)(100 + k * 33), &s1);
    }
    assert(s1.valid == 1u && s1.dir == MF_GUIDE_DIR_FAR);

    /* Duplicate cycle_seq polls (e.g. during 8 ms focus-box moves) must NOT advance filter */
    mf_signal_eval_route_b_sync(&flt, seq - 1u, 3u, 0u, -20 * th, th,
                                265u, 273u, &s2);
    assert(s2.valid == 1u && s2.dir == s1.dir && s2.spread_q8 == s1.spread_q8);

    /* Single massive raw spike on a new cycle_seq is rejected by 3-point signed median */
    mf_signal_eval_route_b_sync(&flt, seq++, 3u, 0u, -100 * th, th,
                                298u, 298u, &s3);
    assert(s3.valid == 1u && s3.dir == MF_GUIDE_DIR_FAR);
    assert(s3.spread_q8 == s1.spread_q8);
}

static void test_route_b_dropout_hold_and_staleness_reset(void)
{
    mf_route_b_filter_t flt;
    mf_guide_snapshot_t s;
    mf_signal_reset(&flt);

    int32_t th = 8192;
    mf_signal_eval_route_b_sync(&flt, 1u, 2u, 0u, 3 * th, th, 1000u, 1000u, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_NEAR);
    uint8_t held_spread = s.spread_q8;

    /* Brief dropout (status > 1 -> dir_raw == 0) within 150 ms holds previous valid state */
    mf_signal_eval_route_b_sync(&flt, 2u, 0u, 0u, Z8_MF_DEFOCUS_INVALID, th, 1033u, 1033u, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_NEAR && s.spread_q8 == held_spread);

    mf_signal_eval_route_b_sync(&flt, 3u, 0u, 0u, Z8_MF_DEFOCUS_INVALID, th, 1140u, 1140u, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_NEAR && s.spread_q8 == held_spread);

    /* Beyond 150 ms continuous dropout transitions cleanly to NONE (gray) */
    mf_signal_eval_route_b_sync(&flt, 4u, 0u, 0u, Z8_MF_DEFOCUS_INVALID, th, 1160u, 1160u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE && s.spread_q12 == 4096u);

    /* Re-acquire and verify 350 ms staleness guard when PDAF stops firing */
    mf_signal_eval_route_b_sync(&flt, 5u, 2u, 0u, 3 * th, th, 2000u, 2000u, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_NEAR);
    mf_signal_eval_route_b_sync(&flt, 5u, 2u, 0u, 3 * th, th, 2000u, 2400u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE && s.spread_q12 == 4096u);
}

static void test_route_b_schmitt_hysteresis_and_one_euro_large_defocus(void)
{
    mf_route_b_filter_t flt;
    mf_guide_snapshot_t s;
    mf_signal_reset(&flt);

    int32_t th = 10000;
    uint32_t seq = 1u;
    uint32_t t = 500u;

    /* Lock IN_FOCUS */
    mf_signal_eval_route_b_sync(&flt, seq++, 1u, 1u, 2000, th, t, t, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_IN_FOCUS && s.spread_q8 == 0u);

    /* Mild boundary chatter (1.15x thresh) stays green for < 150 ms */
    t += 33u;
    mf_signal_eval_route_b_sync(&flt, seq++, 2u, 0u, 11500, th, t, t, &s);
    assert(s.dir == MF_GUIDE_DIR_IN_FOCUS);
    t += 66u;
    mf_signal_eval_route_b_sync(&flt, seq++, 2u, 0u, 11500, th, t, t, &s);
    assert(s.dir == MF_GUIDE_DIR_IN_FOCUS);
    t += 40u; /* 106 ms elapsed since exit_hold_start_ms -> still green under 150 ms hold */
    mf_signal_eval_route_b_sync(&flt, seq++, 2u, 0u, 11500, th, t, t, &s);
    assert(s.dir == MF_GUIDE_DIR_IN_FOCUS);

    /* Sustained >= 150 ms exits cleanly to NEAR */
    t += 55u; /* 161 ms elapsed */
    mf_signal_eval_route_b_sync(&flt, seq++, 2u, 0u, 11500, th, t, t, &s);
    assert(s.dir == MF_GUIDE_DIR_NEAR);

    /* Re-enter IN_FOCUS (filtered x_hat <= 1.10x enters immediately), then fast pull (> 2.0x raw for 2 cycles) */
    t += 33u;
    mf_signal_eval_route_b_sync(&flt, seq++, 1u, 1u, 1000, th, t, t, &s);
    assert(s.dir == MF_GUIDE_DIR_IN_FOCUS);
    t += 20u;
    mf_signal_eval_route_b_sync(&flt, seq++, 3u, 0u, -25000, th, t, t, &s);
    t += 20u;
    mf_signal_eval_route_b_sync(&flt, seq++, 3u, 0u, -25000, th, t, t, &s);
    assert(s.dir == MF_GUIDE_DIR_FAR);

    /* Near-focus cross-zero flip (< 3x thresh) requires 2 consecutive cycles */
    t += 33u;
    mf_signal_eval_route_b_sync(&flt, seq++, 2u, 0u, 15000, th, t, t, &s);
    assert(s.dir == MF_GUIDE_DIR_FAR); /* 1st cycle ignored */
    t += 33u;
    mf_signal_eval_route_b_sync(&flt, seq++, 2u, 0u, 15000, th, t, t, &s);
    assert(s.dir == MF_GUIDE_DIR_NEAR); /* 2nd cycle confirms flip */

    /* Huge +-2,000,000 Q8-um defocus does not overflow int64_t One-Euro intermediates */
    t += 33u;
    mf_signal_eval_route_b_sync(&flt, seq++, 3u, 0u, -2000000, th, t, t, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_FAR); /* >= 3x flips immediately */
    t += 33u;
    mf_signal_eval_route_b_sync(&flt, seq++, 2u, 0u, 2000000, th, t, t, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_NEAR);
}

static void test_route_a_fallback_and_low_peak_default(void)
{
    mf_guide_snapshot_t s;
    mf_signal_eval_route_a(2u, 0u, 10u, 10u, 50u, &s);
    assert(s.valid == 1u && s.source_mode == 2u && s.dir == MF_GUIDE_DIR_NEAR);
    assert(s.spread_q8 == 160u);

    mf_signal_eval_route_a(3u, 0u, 500u, 1000u, 100u, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_FAR);
    assert(s.spread_q8 >= 120u && s.spread_q8 <= 135u);

    mf_signal_eval_route_a(1u, 1u, 900u, 1000u, 150u, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_IN_FOCUS && s.spread_q8 == 0u);

    /* Invalid dir hides EVEN when stale AF-S in_focus byte == 1 */
    mf_signal_eval_route_a(0u, 0u, 500u, 1000u, 180u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);
    mf_signal_eval_route_a(0u, 1u, 500u, 1000u, 210u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);
    mf_signal_eval_route_a(4u, 1u, 500u, 1000u, 220u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);

    mf_route_b_filter_t flt;
    mf_signal_reset(&flt);
    mf_signal_eval_route_b(&flt, 0u, 1u, 16000, 8192, 230u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);
    mf_signal_eval_route_b(&flt, 4u, 1u, 16000, 8192, 240u, &s);
    assert(s.valid == 0u && s.dir == MF_GUIDE_DIR_NONE);
    mf_signal_eval_route_b(&flt, 2u, 1u, 16000, 8192, 250u, &s);
    assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_NEAR && s.spread_q12 > 500u);
}

static void test_shifted_log_31x_tripod_stability_dragging_db_and_cross_zero_sign(void)
{
    mf_route_b_filter_t flt;
    mf_guide_snapshot_t s;
    int32_t th = 10000;

    /* 1. Exact shifted-log checkpoints: 1x->0, 3x->1024, 7x->2048, 15x->3072, 31x->4096 */
    const int32_t ratios[5] = { 1, 3, 7, 15, 31 };
    const uint16_t exp_q12[5] = { 0u, 1024u, 2048u, 3072u, 4096u };
    for (int i = 0; i < 5; ++i) {
        mf_signal_reset(&flt);
        mf_signal_eval_route_b_sync(&flt, 1u, 2u, 0u, ratios[i] * th, th, 100u, 100u, &s);
        assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_NEAR);
        int32_t err = (int32_t)s.spread_q12 - (int32_t)exp_q12[i];
        assert(err >= -4 && err <= 4);
    }

    /* 2. Stationary tripod noise (+-0.25x thresh around 2.0x) at 60 Hz: true derivative
     *    + velocity deadzone keeps emitted spread_q12 rock steady (<= 10 Q12 = 0.12 deg)! */
    mf_signal_reset(&flt);
    uint32_t seq = 1u, t = 1000u;
    mf_signal_eval_route_b_sync(&flt, seq++, 2u, 0u, 2 * th, th, t, t, &s);
    uint16_t min_sp = 4096u, max_sp = 0u;
    for (int k = 0; k < 120; ++k) {
        t += 17u;
        int32_t d = 2 * th + ((k & 1) ? 2500 : -2500);
        mf_signal_eval_route_b_sync(&flt, seq++, 2u, 0u, d, th, t, t, &s);
        if (k >= 10) {
            if (s.spread_q12 < min_sp) min_sp = s.spread_q12;
            if (s.spread_q12 > max_sp) max_sp = s.spread_q12;
        }
    }
    assert((uint32_t)(max_sp - min_sp) <= 10u);

    /* 3. IN_FOCUS 2-cycle entry debounce when filtered defocus > 1.10x thresh */
    mf_signal_reset(&flt);
    seq = 1u; t = 2000u;
    for (int k = 0; k < 6; ++k) {
        t += 17u;
        mf_signal_eval_route_b_sync(&flt, seq++, 2u, 0u, 4 * th, th, t, t, &s);
    }
    assert(s.dir == MF_GUIDE_DIR_NEAR);
    /* Single noisy IN_FOCUS cycle while filtered x_hat is ~4x MUST NOT flash green */
    t += 17u;
    mf_signal_eval_route_b_sync(&flt, seq++, 1u, 1u, 5000, th, t, t, &s);
    assert(s.dir == MF_GUIDE_DIR_NEAR);
    /* Second consecutive IN_FOCUS cycle confirms entry */
    t += 17u;
    mf_signal_eval_route_b_sync(&flt, seq++, 1u, 1u, 5000, th, t, t, &s);
    assert(s.dir == MF_GUIDE_DIR_IN_FOCUS && s.spread_q12 == 0u);

    /* 4. Cross-zero NEAR -> FAR aligns x_hat sign immediately (no stale old-side echo) */
    mf_signal_reset(&flt);
    seq = 1u; t = 3000u;
    for (int k = 0; k < 8; ++k) {
        t += 17u;
        mf_signal_eval_route_b_sync(&flt, seq++, 2u, 0u, 10 * th, th, t, t, &s);
    }
    assert(s.dir == MF_GUIDE_DIR_NEAR && flt.x_hat > 0);
    t += 17u;
    mf_signal_eval_route_b_sync(&flt, seq++, 3u, 0u, -15000, th, t, t, &s);
    assert(s.dir == MF_GUIDE_DIR_NEAR); /* 1st small cross-zero held */
    t += 17u;
    mf_signal_eval_route_b_sync(&flt, seq++, 3u, 0u, -15000, th, t, t, &s);
    assert(s.dir == MF_GUIDE_DIR_FAR);
    assert(flt.x_hat < 0); /* Sign aligned to FAR side */
    assert(s.spread_q12 < 500u); /* Reflects ~1.5x FAR, NOT lagging 10x NEAR! */
}

static void test_in_focus_with_invalid_defocus_sentinel_and_symmetric_rounding(void)
{
    mf_route_b_filter_t flt;
    mf_guide_snapshot_t s;
    mf_signal_reset(&flt);

    /* IN_FOCUS (dir_raw == 1) carrying 0x7FFFFFFF MUST stay green IN_FOCUS > 200 ms */
    uint32_t seq = 1u;
    for (uint32_t t = 100u; t <= 400u; t += 33u) {
        mf_signal_eval_route_b_sync(&flt, seq++, 1u, 1u, Z8_MF_DEFOCUS_INVALID, 8192, t, t, &s);
        assert(s.valid == 1u && s.dir == MF_GUIDE_DIR_IN_FOCUS && s.spread_q8 == 0u);
    }

    /* Symmetric One-Euro rounding: step +20000 -> 0 and -20000 -> 0 must converge identically */
    mf_route_b_filter_t fp, fn;
    mf_signal_reset(&fp);
    mf_signal_reset(&fn);
    uint32_t sp = 1u, sn = 1u;
    mf_signal_eval_route_b_sync(&fp, sp++, 2u, 0u,  20000, 8192, 100u, 100u, &s);
    mf_signal_eval_route_b_sync(&fn, sn++, 3u, 0u, -20000, 8192, 100u, 100u, &s);
    for (uint32_t k = 1u; k <= 80u; ++k) {
        uint32_t t = 100u + k * 33u;
        mf_signal_eval_route_b_sync(&fp, sp++, 2u, 0u,  12000, 8192, t, t, &s);
        mf_signal_eval_route_b_sync(&fn, sn++, 3u, 0u, -12000, 8192, t, t, &s);
    }
    assert(fp.x_hat == -fn.x_hat);
    assert(fp.d_hat == -fn.d_hat);
    assert(fp.x_hat >= 11995 && fp.x_hat <= 12005);
    assert(fp.d_hat >= -100 && fp.d_hat <= 100);
}

int main(void)
{
    test_route_b_deadzone_monotonic_and_invalid();
    test_route_b_median_rejects_single_spike_and_same_seq_is_noop();
    test_route_b_dropout_hold_and_staleness_reset();
    test_route_b_schmitt_hysteresis_and_one_euro_large_defocus();
    test_in_focus_with_invalid_defocus_sentinel_and_symmetric_rounding();
    test_route_a_fallback_and_low_peak_default();
    test_shifted_log_31x_tripod_stability_dragging_db_and_cross_zero_sign();
    printf("PASS: test_mf_signal_host\n");
    return 0;
}
