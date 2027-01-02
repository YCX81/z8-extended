/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "mf_meter.h"

static void make_step_edge(uint8_t *buf, int w, int h, int base_luma, int amp, int blur_radius)
{
    /* Horizontal + vertical step edge, optionally box-blurred to simulate defocus. */
    static uint8_t tmp[128 * 128];
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int v = base_luma;
            if (x >= w / 2) v += amp / 2;
            if (y >= h / 2) v += amp / 2;
            if (v > 255) v = 255;
            tmp[y * w + x] = (uint8_t)v;
        }
    }
    if (blur_radius <= 0) {
        memcpy(buf, tmp, (size_t)(w * h));
        return;
    }
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int sum = 0, cnt = 0;
            for (int dy = -blur_radius; dy <= blur_radius; ++dy) {
                int yy = y + dy;
                if (yy < 0) yy = 0;
                if (yy >= h) yy = h - 1;
                for (int dx = -blur_radius; dx <= blur_radius; ++dx) {
                    int xx = x + dx;
                    if (xx < 0) xx = 0;
                    if (xx >= w) xx = w - 1;
                    sum += tmp[yy * w + xx];
                    ++cnt;
                }
            }
            buf[y * w + x] = (uint8_t)(sum / cnt);
        }
    }
}

static void test_scale_space_contrast_invariance_and_noise_rejection(void)
{
    static uint8_t flat_noisy[128 * 128];
    static uint8_t blurry_hi[128 * 128];
    static uint8_t sharp_hi[128 * 128];
    static uint8_t sharp_med[128 * 128];

    /* Pure sensor noise (+-3 luma) on flat surface MUST read 0 (coring suppresses noise) */
    for (int y = 0; y < 128; ++y) {
        for (int x = 0; x < 128; ++x) {
            int n = ((x * 37 + y * 17) & 7) - 4;
            flat_noisy[y * 128 + x] = (uint8_t)(120 + n);
        }
    }
    uint32_t samples = 0u;
    uint16_t mean_luma = 0u;
    uint32_t s_noise = mf_meter_measure_roi_ex(flat_noisy, 128u, 128u, 128u, 40u, 40u, 48u, 48u,
                                               &samples, &mean_luma);
    assert(s_noise == 0u && samples > 0u && samples <= 576u);
    assert(mean_luma >= 115u && mean_luma <= 125u);

    /* Blurry high-contrast edge MUST read low (never pinned at 100%) */
    make_step_edge(blurry_hi, 128, 128, 30, 200, 6);
    uint32_t s_blur = mf_meter_measure_roi(blurry_hi, 128u, 128u, 128u, 40u, 40u, 48u, 48u, &samples);
    assert(s_blur <= 65u && samples <= 576u);

    /* Sharp high-contrast AND medium-contrast edges BOTH read high (contrast invariance) */
    make_step_edge(sharp_hi, 128, 128, 30, 200, 0);
    make_step_edge(sharp_med, 128, 128, 60, 100, 0);
    uint32_t s_hi  = mf_meter_measure_roi(sharp_hi,  128u, 128u, 128u, 40u, 40u, 48u, 48u, &samples);
    uint32_t s_med = mf_meter_measure_roi(sharp_med, 128u, 128u, 128u, 40u, 40u, 48u, 48u, &samples);
    assert(s_hi >= 220u);
    /* Shifted odd-parity ROI (41, 41) at step=2 MUST also score >= 220 (zero parity blind spot) */
    uint32_t s_hi_odd = mf_meter_measure_roi(sharp_hi, 128u, 128u, 128u, 41u, 41u, 48u, 48u, &samples);
    assert(s_hi_odd >= 220u);
    assert(s_med >= 180u);
    assert(s_med > s_blur + 100u);

    /* Large frame still strictly caps samples <= 576 (24x24) */
    static uint8_t big[256 * 256];
    memset(big, 80, sizeof(big));
    mf_meter_measure_roi(big, 256u, 256u, 256u, 0u, 0u, 256u, 256u, &samples);
    assert(samples <= 576u && samples >= 400u);
}

static void test_meter_blurry_stay_low_peak_hold_tick_and_resets(void)
{
    static uint8_t blurry[128 * 128];
    static uint8_t sharp[128 * 128];
    static uint8_t bright_scene[128 * 128];
    make_step_edge(blurry, 128, 128, 30, 200, 6);
    make_step_edge(sharp,  128, 128, 30, 200, 0);
    memset(bright_scene, 220, sizeof(bright_scene));

    mf_meter_state_t m;
    mf_meter_reset(&m);

    /* 1. Starting out of focus + holding stationary for 5 s MUST stay low (never climb to 100%!) */
    uint32_t t = 100u;
    for (int k = 0; k < 60; ++k) {
        t += 80u;
        assert(mf_meter_step(&m, blurry, 128u, 128u, 128u, 40u, 40u, 48u, 48u, t) == 1);
        assert(m.valid == 1u && m.fill_q8 <= 70u && m.peak_q8 <= 70u);
    }

    /* 2. Cadence throttle within 64 ms */
    assert(mf_meter_step(&m, sharp, 128u, 128u, 128u, 40u, 40u, 48u, 48u, t + 30u) == 0);

    /* 3. Approach sharp focus -> fill_q8 and peak_q8 climb cleanly to >= 210 */
    for (int k = 0; k < 12; ++k) {
        t += 70u;
        assert(mf_meter_step(&m, sharp, 128u, 128u, 128u, 40u, 40u, 48u, 48u, t) == 1);
    }
    assert(m.fill_q8 >= 210u && m.peak_q8 == m.fill_q8);
    uint16_t high_peak = m.peak_q8;

    /* 4. Overshoot back into blur -> live fill_q8 drops immediately while peak_q8 holds for 2 s */
    for (int k = 0; k < 10; ++k) {
        t += 70u; /* +700 ms total (< 2000 ms hold) */
        assert(mf_meter_step(&m, blurry, 128u, 128u, 128u, 40u, 40u, 48u, 48u, t) == 1);
    }
    assert(m.fill_q8 <= 80u);
    assert(m.peak_q8 == high_peak); /* Peak-hold tick still held within 2 s! */

    /* 5. After > 2 s hold, peak_q8 decays DOWNWARD toward fill_q8 (never lifting fill_q8!) */
    for (int k = 0; k < 45; ++k) {
        t += 80u; /* +3.6 s more */
        assert(mf_meter_step(&m, blurry, 128u, 128u, 128u, 40u, 40u, 48u, 48u, t) == 1);
    }
    assert(m.fill_q8 <= 70u);
    assert(m.peak_q8 < high_peak && m.peak_q8 >= m.fill_q8);

    /* 6. Moving focus box center (> 4 px) resets peak_q8 immediately */
    for (int k = 0; k < 10; ++k) {
        t += 70u;
        assert(mf_meter_step(&m, sharp, 128u, 128u, 128u, 40u, 40u, 48u, 48u, t) == 1);
    }
    assert(m.peak_q8 >= 200u);
    t += 70u;
    assert(mf_meter_step(&m, blurry, 128u, 128u, 128u, 52u, 52u, 48u, 48u, t) == 1);
    assert(m.peak_q8 <= 70u);

    /* 7. > 20% mean luma scene change resets peak_q8 immediately */
    for (int k = 0; k < 10; ++k) {
        t += 70u;
        assert(mf_meter_step(&m, sharp, 128u, 128u, 128u, 40u, 40u, 48u, 48u, t) == 1);
    }
    assert(m.peak_q8 >= 200u);
    t += 70u;
    assert(mf_meter_step(&m, bright_scene, 128u, 128u, 128u, 40u, 40u, 48u, 48u, t) == 1);
    assert(m.peak_q8 == 0u && m.fill_q8 == 0u);
}

static void test_sliding_window_peak_and_smooth_descent(void)
{
    static uint8_t sharp[128 * 128];
    static uint8_t mid[128 * 128];
    static uint8_t blurry[128 * 128];

    make_step_edge(sharp,  128, 128, 40, 160, 0); /* very sharp (~240) */
    make_step_edge(mid,    128, 128, 40, 160, 2); /* moderate sharpness */
    make_step_edge(blurry, 128, 128, 40, 160, 8); /* very blurry (~20..50) */

    mf_meter_state_t m;
    mf_meter_reset(&m);
    uint32_t t = 5000u;

    /* 1. Hit high peak */
    for (int k = 0; k < 10; ++k) {
        t += 70u;
        assert(mf_meter_step(&m, sharp, 128u, 128u, 128u, 40u, 40u, 48u, 48u, t) == 1);
    }
    uint16_t hi_peak = m.peak_q8;
    assert(hi_peak >= 200u);

    /* 2. Drop to moderate sharpness for ~1.1 s (still inside 2.5 s window -> peak stays hi_peak) */
    for (int k = 0; k < 16; ++k) {
        t += 70u;
        assert(mf_meter_step(&m, mid, 128u, 128u, 128u, 40u, 40u, 48u, 48u, t) == 1);
    }
    uint16_t mid_level = m.fill_q8;
    assert(mid_level < hi_peak - 30u);
    assert(m.peak_q8 == hi_peak);

    /* 3. Drop to blurry and run past 2.5 s from sharp (while mid is STILL inside the 2.5 s window!):
     *    peak_q8 must NEVER snap straight down to blurry in 1 tick; it glides smoothly and
     *    pauses at >= mid_level while mid remains in the sliding window! */
    uint16_t prev_pk = m.peak_q8;
    int saw_smooth_step = 0;
    for (int k = 0; k < 24; ++k) {
        t += 70u; /* +1.68 s -> sharp aged out (>2.5 s), mid still in window */
        assert(mf_meter_step(&m, blurry, 128u, 128u, 128u, 40u, 40u, 48u, 48u, t) == 1);
        assert(m.peak_q8 <= prev_pk);
        assert((uint32_t)(prev_pk - m.peak_q8) <= 14u); /* Graceful glide, zero sudden snap! */
        if (m.peak_q8 < prev_pk) saw_smooth_step = 1;
        prev_pk = m.peak_q8;
    }
    assert(saw_smooth_step == 1);
    assert(m.peak_q8 >= mid_level - 10u); /* Mid plateau respected while inside window */

    /* 4. Continue blurry past another 2.5 s -> glides smoothly all the way down to live fill_q8 */
    for (int k = 0; k < 55; ++k) {
        t += 70u;
        assert(mf_meter_step(&m, blurry, 128u, 128u, 128u, 40u, 40u, 48u, 48u, t) == 1);
        assert((uint32_t)(prev_pk - m.peak_q8) <= 14u);
        prev_pk = m.peak_q8;
    }
    assert(m.peak_q8 >= m.fill_q8 && m.peak_q8 <= m.fill_q8 + 4u);
}

int main(void)
{
    test_scale_space_contrast_invariance_and_noise_rejection();
    test_meter_blurry_stay_low_peak_hold_tick_and_resets();
    test_sliding_window_peak_and_smooth_descent();
    printf("PASS: test_mf_meter_host\n");
    return 0;
}
