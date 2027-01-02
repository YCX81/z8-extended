/* SPDX-License-Identifier: GPL-3.0-only
 * Contrast-normalized scale-space Y-luma sharpness meter:
 *  - Compares noise-cored 1-px fine detail gradient energy (g1^2) against
 *    6-px coarse contrast envelope energy (g3^2) + noise floor.
 *  - Live bar fill_q8 is strictly contrast-normalized and never climbs to 100%
 *    on a stationary blurry lens.
 *  - Independent peak_q8 tracks the 2.5 s sliding time-window maximum and
 *    glides downward at a bounded rate as older peaks age out, resetting
 *    immediately on focus-box move (>4 px) or >20% mean-luma scene shift.
 * Strictly scalar C11, <= 576 samples per frame, 64 ms cadence, zero FP/SIMD.
 */
#include "mf_meter.h"

#define MF_METER_NOISE_CORE     7
#define MF_METER_G1_CAP         96
#define MF_METER_G3_CAP         192
#define MF_METER_DEN_FLOOR_PX   256u

static uint32_t isqrt_u64(uint64_t v)
{
    uint64_t r = 0u;
    uint64_t bit = UINT64_C(1) << 62;
    while (bit > v) bit >>= 2;
    while (bit != 0u) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return (uint32_t)r;
}

static uint32_t meter_elapsed_ms(uint32_t now_ms, uint32_t ref_ms)
{
    int32_t d = (int32_t)(now_ms - ref_ms);
    return (d > 0) ? (uint32_t)d : 0u;
}

void mf_meter_reset(mf_meter_state_t *m)
{
    if (!m) return;
    m->score          = 0u;
    m->smooth         = 0u;
    m->peak           = 0u;
    m->last_sample_ms = 0u;
    m->last_valid_ms  = 0u;
    m->last_cx        = 0u;
    m->last_cy        = 0u;
    m->last_luma_mean = 0u;
    m->fill_q8        = 0u;
    m->peak_q8        = 0u;
    m->win_head       = 0u;
    m->win_count      = 0u;
    m->valid          = 0u;
    for (uint32_t i = 0u; i < MF_METER_WIN_CAP; ++i) {
        m->win_ms[i]  = 0u;
        m->win_val[i] = 0u;
    }
}

uint32_t mf_meter_measure_roi_ex(const uint8_t *y_plane, uint16_t w, uint16_t h,
                                 uint16_t stride, uint16_t roi_x, uint16_t roi_y,
                                 uint16_t roi_w, uint16_t roi_h,
                                 uint32_t *out_samples, uint16_t *out_mean_luma)
{
    if (out_samples) *out_samples = 0u;
    if (out_mean_luma) *out_mean_luma = 0u;
    if (!y_plane || w < 7u || h < 7u || stride < w || roi_w == 0u || roi_h == 0u) {
        return 0u;
    }

    uint32_t x0 = (roi_x < 3u) ? 3u : (uint32_t)roi_x;
    uint32_t y0 = (roi_y < 3u) ? 3u : (uint32_t)roi_y;
    uint32_t x1 = (uint32_t)roi_x + (uint32_t)roi_w;
    uint32_t y1 = (uint32_t)roi_y + (uint32_t)roi_h;
    if (x1 > (uint32_t)w - 3u) x1 = (uint32_t)w - 3u;
    if (y1 > (uint32_t)h - 3u) y1 = (uint32_t)h - 3u;
    if (x0 >= x1 || y0 >= y1) return 0u;

    uint32_t span_x = x1 - x0;
    uint32_t span_y = y1 - y0;
    uint32_t step_x = (span_x + MF_METER_MAX_GRID - 1u) / MF_METER_MAX_GRID;
    uint32_t step_y = (span_y + MF_METER_MAX_GRID - 1u) / MF_METER_MAX_GRID;
    if (step_x == 0u) step_x = 1u;
    if (step_y == 0u) step_y = 1u;

    uint64_t sum_g1   = 0u;
    uint64_t sum_g3   = 0u;
    uint64_t sum_luma = 0u;
    uint32_t count    = 0u;

    for (uint32_t y = y0; y < y1 && count < MF_METER_MAX_SAMPLES; y += step_y) {
        const uint8_t *row_u3 = y_plane + (y - 3u) * (uint32_t)stride;
        const uint8_t *row_u1 = y_plane + (y - 1u) * (uint32_t)stride;
        const uint8_t *row_m  = y_plane + y * (uint32_t)stride;
        const uint8_t *row_d1 = y_plane + (y + 1u) * (uint32_t)stride;
        const uint8_t *row_d3 = y_plane + (y + 3u) * (uint32_t)stride;
        uint32_t row_pts = 0u;
        for (uint32_t x = x0; x < x1 && row_pts < MF_METER_MAX_GRID && count < MF_METER_MAX_SAMPLES; x += step_x) {
            int32_t p = (int32_t)row_m[x];
            sum_luma += (uint64_t)(uint32_t)p;

            /* Symmetric 1-px fine detail gradient (eliminates even/odd parity blind spot
             * at step == 2) with per-axis noise coring and specular cap. */
            int32_t dx_r = (int32_t)row_m[x + 1u] - p;
            int32_t dx_l = p - (int32_t)row_m[x - 1u];
            if (dx_r < 0) dx_r = -dx_r;
            if (dx_l < 0) dx_l = -dx_l;
            int32_t dx1 = (dx_r > dx_l) ? dx_r : dx_l;

            int32_t dy_d = (int32_t)row_d1[x] - p;
            int32_t dy_u = p - (int32_t)row_u1[x];
            if (dy_d < 0) dy_d = -dy_d;
            if (dy_u < 0) dy_u = -dy_u;
            int32_t dy1 = (dy_d > dy_u) ? dy_d : dy_u;

            dx1 = (dx1 > MF_METER_NOISE_CORE) ? (dx1 - MF_METER_NOISE_CORE) : 0;
            dy1 = (dy1 > MF_METER_NOISE_CORE) ? (dy1 - MF_METER_NOISE_CORE) : 0;
            if (dx1 > MF_METER_G1_CAP) dx1 = MF_METER_G1_CAP;
            if (dy1 > MF_METER_G1_CAP) dy1 = MF_METER_G1_CAP;

            /* 6-px coarse contrast envelope (captures overall edge contrast even when blurred) */
            int32_t dx3 = (int32_t)row_m[x + 3u] - (int32_t)row_m[x - 3u];
            int32_t dy3 = (int32_t)row_d3[x] - (int32_t)row_u3[x];
            if (dx3 < 0) dx3 = -dx3;
            if (dy3 < 0) dy3 = -dy3;
            if (dx3 > MF_METER_G3_CAP) dx3 = MF_METER_G3_CAP;
            if (dy3 > MF_METER_G3_CAP) dy3 = MF_METER_G3_CAP;

            sum_g1 += (uint64_t)((uint32_t)(dx1 * dx1) + (uint32_t)(dy1 * dy1));
            sum_g3 += (uint64_t)((uint32_t)(dx3 * dx3) + (uint32_t)(dy3 * dy3));
            ++count;
            ++row_pts;
        }
    }

    if (out_samples) *out_samples = count;
    if (count == 0u) return 0u;
    if (out_mean_luma) *out_mean_luma = (uint16_t)(sum_luma / (uint64_t)count);

    /* Symmetric 1-px step has sum(g1^2)/sum(g3^2) == 1/3 at both step=1 and step=2 -> scale by 3.
     * S_q8 = clamp(isqrt(sum_g1 * 3 * 255^2 / (sum_g3 + count * 256)), 0, 255). */
    uint64_t num = sum_g1 * UINT64_C(195075); /* 3 * 255 * 255 */
    uint64_t den = sum_g3 + (uint64_t)count * (uint64_t)MF_METER_DEN_FLOOR_PX;
    if (den == 0u) return 0u;
    uint32_t s = isqrt_u64(num / den);
    if (s > 255u) s = 255u;
    return s;
}

#ifdef V71R7_HOST_TEST
uint32_t mf_meter_measure_roi(const uint8_t *y_plane, uint16_t w, uint16_t h,
                              uint16_t stride, uint16_t roi_x, uint16_t roi_y,
                              uint16_t roi_w, uint16_t roi_h,
                              uint32_t *out_samples)
{
    return mf_meter_measure_roi_ex(y_plane, w, h, stride, roi_x, roi_y, roi_w, roi_h,
                                   out_samples, (uint16_t *)0);
}
#endif

int mf_meter_commit(mf_meter_state_t *m, uint32_t score, uint32_t samples,
                    uint16_t mean_luma, uint16_t cx, uint16_t cy,
                    uint32_t now_ms)
{
    if (!m) return 0;
    if (samples == 0u) {
        if (m->valid && meter_elapsed_ms(now_ms, m->last_valid_ms) > MF_METER_STALE_MS) {
            mf_meter_reset(m);
        }
        return 0;
    }
    int32_t dx = (int32_t)cx - (int32_t)m->last_cx;
    int32_t dy = (int32_t)cy - (int32_t)m->last_cy;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;

    /* Reset peak-hold on focus-box move (>4 px), staleness (>300 ms), or >20% luma scene shift. */
    int32_t dluma = (int32_t)mean_luma - (int32_t)m->last_luma_mean;
    if (dluma < 0) dluma = -dluma;
    int32_t luma_ref = (m->last_luma_mean > 25u) ? (int32_t)m->last_luma_mean : 25;
    int scene_changed = (m->valid && dluma * 5 > luma_ref) ? 1 : 0;

    int need_reset = (!m->valid) ||
                     (meter_elapsed_ms(now_ms, m->last_valid_ms) > MF_METER_STALE_MS) ||
                     (dx > 4 || dy > 4) ||
                     scene_changed;

    m->score = score;
    if (need_reset) {
        m->smooth     = (score > 255u) ? 255u : score;
        m->peak_q8    = (uint16_t)m->smooth;
        m->win_val[0] = (uint8_t)m->smooth;
        m->win_ms[0]  = now_ms;
        m->win_head   = 1u;
        m->win_count  = 1u;
    } else {
        /* Fast EMA on contrast-normalized sharpness (0..255) */
        m->smooth = (m->smooth * 3u + score + 2u) >> 2;
        if (m->smooth > 255u) m->smooth = 255u;

        /* Push current smoothed value into the sliding time-window ring buffer */
        uint8_t wi = m->win_head;
        m->win_val[wi] = (uint8_t)m->smooth;
        m->win_ms[wi]  = now_ms;
        m->win_head    = (uint8_t)((wi + 1u < MF_METER_WIN_CAP) ? (wi + 1u) : 0u);
        if (m->win_count < MF_METER_WIN_CAP) {
            m->win_count = (uint8_t)(m->win_count + 1u);
        }

        /* Compute true sliding-window maximum over [now_ms - MF_METER_PEAK_WIN_MS, now_ms] */
        uint16_t win_max = (uint16_t)m->smooth;
        for (uint32_t i = 0u; i < (uint32_t)m->win_count; ++i) {
            if (meter_elapsed_ms(now_ms, m->win_ms[i]) <= MF_METER_PEAK_WIN_MS) {
                uint16_t v = (uint16_t)m->win_val[i];
                if (v > win_max) win_max = v;
            }
        }

        /* Instant upward tracking; graceful rate-limited glide downward as older peaks age out */
        if (win_max >= m->peak_q8) {
            m->peak_q8 = win_max;
        } else {
            uint32_t dt = meter_elapsed_ms(now_ms, m->last_sample_ms);
            if (dt > 250u) dt = 250u;
            uint32_t max_drop = (dt * MF_METER_PEAK_FALL_STEP + (MF_METER_CADENCE_MS >> 1))
                                / MF_METER_CADENCE_MS;
            if (max_drop < 1u) max_drop = 1u;
            if (m->peak_q8 > win_max + max_drop) {
                m->peak_q8 = (uint16_t)(m->peak_q8 - max_drop);
            } else {
                m->peak_q8 = win_max;
            }
            if (m->peak_q8 < (uint16_t)m->smooth) {
                m->peak_q8 = (uint16_t)m->smooth;
            }
        }
    }

    m->fill_q8        = (uint16_t)m->smooth;
    m->peak           = (uint32_t)m->peak_q8;
    m->last_sample_ms = now_ms;
    m->last_valid_ms  = now_ms;
    m->last_cx        = cx;
    m->last_cy        = cy;
    m->last_luma_mean = mean_luma;
    m->valid          = 1u;
    return 1;
}

int mf_meter_step(mf_meter_state_t *m, const uint8_t *y_plane, uint16_t w,
                  uint16_t h, uint16_t stride, uint16_t roi_x,
                  uint16_t roi_y, uint16_t roi_w, uint16_t roi_h,
                  uint32_t now_ms)
{
    if (!m) return 0;
    if (m->valid && meter_elapsed_ms(now_ms, m->last_sample_ms) < MF_METER_CADENCE_MS) {
        return 0;
    }

    uint32_t samples = 0u;
    uint16_t mean_luma = 0u;
    uint32_t score = mf_meter_measure_roi_ex(y_plane, w, h, stride,
                                             roi_x, roi_y, roi_w, roi_h,
                                             &samples, &mean_luma);
    uint16_t cx = (uint16_t)(roi_x + (roi_w >> 1));
    uint16_t cy = (uint16_t)(roi_y + (roi_h >> 1));
    return mf_meter_commit(m, score, samples, mean_luma, cx, cy, now_ms);
}
