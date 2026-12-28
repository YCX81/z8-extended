/* SPDX-License-Identifier: GPL-3.0-only
 * Clean-room 12-block residual OLS IMU clock regression (pure 64-bit integer).
 *
 * Compiles cleanly with -mgeneral-regs-only (zero FP/NEON instructions).
 */
#include "z8_gyro_ols.h"
#include <stddef.h>

#define OLS_ODR_Q16_DEFAULT  (Z8_GF_OLS_NOMINAL_US << 16) /* 327,680,000 */
#define OLS_ODR_Q16_MIN      (Z8_GF_OLS_MIN_US << 16)
#define OLS_ODR_Q16_MAX      (Z8_GF_OLS_MAX_US << 16)
#define OLS_DEV_LIMIT_Q16    (200u << 16) /* +-200 us (+-4% ODR dev clamp) */
#define OLS_PHASE_JUMP_Q8    (25000LL << 8) /* 25 ms discontinuity reset   */

void z8_gf_ols_init(Z8GfOlsState *st)
{
    uint32_t i;
    if (!st) return;
    st->t_anchor_us    = 0u;
    st->cum_samples    = 0u;
    st->last_sample_q8 = 0u;
    st->odr_q16        = OLS_ODR_Q16_DEFAULT;
    st->n_blocks       = 0u;
    st->wr_block       = 0u;
    st->cur_count      = 0u;
    st->cur_sum_idx    = 0u;
    st->cur_sum_dt_us  = 0;
    st->good_obs       = 0u;
    st->bad_obs        = 0u;
    st->mono_clamps    = 0u;
    st->resets         = 0u;
    for (i = 0u; i < Z8_GF_OLS_MAX_BLOCKS; ++i) {
        st->blocks[i].count     = 0u;
        st->blocks[i].pad       = 0u;
        st->blocks[i].sum_idx   = 0u;
        st->blocks[i].sum_dt_us = 0;
    }
}

static void ols_reset_blocks(Z8GfOlsState *st, uint64_t t_mid, uint32_t nvalid)
{
    st->t_anchor_us   = t_mid;
    st->cum_samples   = (uint64_t)nvalid;
    st->n_blocks      = 0u;
    st->wr_block      = 0u;
    st->cur_count     = 0u;
    st->cur_sum_idx   = 0u;
    st->cur_sum_dt_us = 0;
    st->resets++;
}

static void ols_refit_slope(Z8GfOlsState *st)
{
    uint32_t n = st->n_blocks;
    uint32_t i;
    int64_t bx[Z8_GF_OLS_MAX_BLOCKS];
    int64_t by[Z8_GF_OLS_MAX_BLOCKS];
    int64_t mean_x = 0;
    int64_t mean_y = 0;
    int64_t sxx = 0;
    int64_t sxy = 0;

    if (n < 2u) return;
    if (n > Z8_GF_OLS_MAX_BLOCKS) n = Z8_GF_OLS_MAX_BLOCKS;

    for (i = 0u; i < n; ++i) {
        uint32_t c = st->blocks[i].count;
        int64_t x_q8;
        int64_t y_q4;
        int64_t resid_q4;
        if (c == 0u) return;
        x_q8 = (int64_t)((st->blocks[i].sum_idx << 8) / (uint64_t)c);
        y_q4 = (st->blocks[i].sum_dt_us * 16LL) / (int64_t)c;
        /* Residual relative to nominal 5000 us ODR keeps sums small & exact */
        resid_q4 = y_q4 - ((x_q8 * (int64_t)Z8_GF_OLS_NOMINAL_US) >> 4);
        bx[i] = x_q8;
        by[i] = resid_q4;
        mean_x += x_q8;
        mean_y += resid_q4;
    }
    mean_x /= (int64_t)n;
    mean_y /= (int64_t)n;

    for (i = 0u; i < n; ++i) {
        int64_t dx = (bx[i] - mean_x) >> 2; /* Q6 samples */
        int64_t dy = (by[i] - mean_y) >> 4; /* Q0 us      */
        sxx += dx * dx;                     /* Q12        */
        sxy += dy * dx;                     /* Q6 us      */
    }

    if (sxx >= 64LL) {
        /* slope_dev_q16 = (sxy / sxx) * 2^6 * 2^16 = (sxy << 16) / (sxx >> 6) */
        int64_t denom = sxx >> 6;
        if (denom > 0) {
            int64_t dev_q16 = (sxy * 65536LL) / denom;
            if (dev_q16 >= -(int64_t)OLS_DEV_LIMIT_Q16 &&
                dev_q16 <=  (int64_t)OLS_DEV_LIMIT_Q16) {
                int64_t cand = (int64_t)OLS_ODR_Q16_DEFAULT + dev_q16;
                if (cand >= (int64_t)OLS_ODR_Q16_MIN && cand <= (int64_t)OLS_ODR_Q16_MAX) {
                    if (n < 4u) {
                        st->odr_q16 = (uint32_t)cand;
                    } else {
                        int64_t cur = (int64_t)st->odr_q16;
                        int64_t diff = cand - cur;
                        st->odr_q16 = (uint32_t)(cur + (diff / 4LL));
                    }
                }
            }
        }
    }
}

uint64_t z8_gf_ols_step(Z8GfOlsState *st,
                        uint64_t t0_us,
                        uint64_t t1_us,
                        uint32_t nvalid,
                        int partial,
                        int force_reset,
                        uint32_t *odr_q8_out)
{
    uint64_t lo, hi, span, t_mid;
    uint32_t odr_q8;
    int is_good;
    uint64_t first_q8;

    if (!st || nvalid == 0u) {
        if (odr_q8_out) *odr_q8_out = Z8_GF_OLS_NOMINAL_US << 8;
        return t1_us << 8;
    }

    if (st->odr_q16 < OLS_ODR_Q16_MIN || st->odr_q16 > OLS_ODR_Q16_MAX) {
        st->odr_q16 = OLS_ODR_Q16_DEFAULT;
    }

    lo = (t0_us != 0u) ? t0_us : t1_us;
    hi = (t1_us != 0u) ? t1_us : t0_us;
    if (hi < lo) hi = lo;
    span = hi - lo;
    t_mid = lo + (span >> 1);

    is_good = (lo != 0u && span <= Z8_GF_OLS_GOOD_SPAN_US && !partial) ? 1 : 0;
    if (is_good) st->good_obs++;
    else         st->bad_obs++;

    odr_q8 = (st->odr_q16 + 0x80u) >> 8;

    /* Initial epoch or forced reset (FIFO overflow / first batch) */
    if (force_reset || st->last_sample_q8 == 0u) {
        uint64_t back_q8 = (uint64_t)odr_q8 * (uint64_t)(nvalid - 1u) + (uint64_t)(odr_q8 >> 1);
        uint64_t mid_q8  = t_mid << 8;
        ols_reset_blocks(st, t_mid, nvalid);
        first_q8 = (mid_q8 > back_q8 + 0x100u) ? (mid_q8 - back_q8) : 0x100u;
        if (odr_q8_out) *odr_q8_out = odr_q8;
        return first_q8;
    }

    /* Partial read: simply extrapolate forward from last_sample_q8 */
    if (partial) {
        st->cum_samples += (uint64_t)nvalid;
        first_q8 = st->last_sample_q8 + (uint64_t)odr_q8;
        if (odr_q8_out) *odr_q8_out = odr_q8;
        return first_q8;
    }

    /* Discontinuity guard: clock rewind or >1 hour gap resets block history */
    if (t_mid < st->t_anchor_us || (t_mid - st->t_anchor_us) > Z8_GF_OLS_MAX_GAP_US) {
        ols_reset_blocks(st, t_mid, nvalid);
    } else {
        st->cum_samples += (uint64_t)nvalid;
    }

    /* Feed clean observations into the 12-block residual OLS estimator */
    if (is_good) {
        st->cur_count++;
        st->cur_sum_idx   += st->cum_samples;
        st->cur_sum_dt_us += (int64_t)(t_mid - st->t_anchor_us);

        if (st->cur_count >= Z8_GF_OLS_BLOCK_OBS) {
            uint32_t slot = st->wr_block;
            st->blocks[slot].count     = st->cur_count;
            st->blocks[slot].sum_idx   = st->cur_sum_idx;
            st->blocks[slot].sum_dt_us = st->cur_sum_dt_us;
            st->wr_block = (slot + 1u >= Z8_GF_OLS_MAX_BLOCKS) ? 0u : (slot + 1u);
            if (st->n_blocks < Z8_GF_OLS_MAX_BLOCKS) st->n_blocks++;
            st->cur_count     = 0u;
            st->cur_sum_idx   = 0u;
            st->cur_sum_dt_us = 0;

            ols_refit_slope(st);
            odr_q8 = (st->odr_q16 + 0x80u) >> 8;
        }
    }

    /* Compute predicted first-sample Q8 timestamp */
    first_q8 = st->last_sample_q8 + (uint64_t)odr_q8;

    {
        uint64_t lo_bound_q8 = (lo << 8);
        uint64_t hi_bound_q8 = (hi << 8);
        if (lo_bound_q8 > (uint64_t)odr_q8) lo_bound_q8 -= (uint64_t)odr_q8;
        else lo_bound_q8 = 0u;

        int64_t pred_first_q8;
        if (st->n_blocks >= 2u) {
            uint64_t tot_c = 0u;
            uint64_t tot_idx = 0u;
            int64_t  tot_dt = 0;
            uint32_t i;
            for (i = 0u; i < st->n_blocks; ++i) {
                tot_c   += (uint64_t)st->blocks[i].count;
                tot_idx += st->blocks[i].sum_idx;
                tot_dt  += st->blocks[i].sum_dt_us;
            }
            if (tot_c > 0u) {
                int64_t mean_idx_q8 = (int64_t)((tot_idx << 8) / tot_c);
                int64_t mean_dt_q8  = (tot_dt * 256LL) / (int64_t)tot_c;
                int64_t cur_idx_q8  = (int64_t)(st->cum_samples << 8);
                int64_t d_idx_q8    = cur_idx_q8 - mean_idx_q8;
                int64_t end_q8      = (int64_t)(st->t_anchor_us << 8) + mean_dt_q8 -
                                      (int64_t)(odr_q8 >> 1) +
                                      ((d_idx_q8 * (int64_t)st->odr_q16) >> 16);
                if (is_good) {
                    if (end_q8 > (int64_t)hi_bound_q8) end_q8 = (int64_t)hi_bound_q8;
                    if (end_q8 < (int64_t)lo_bound_q8) end_q8 = (int64_t)lo_bound_q8;
                }
                pred_first_q8 = end_q8 - (int64_t)((uint64_t)odr_q8 * (uint64_t)(nvalid - 1u));
            } else {
                pred_first_q8 = (int64_t)first_q8;
            }
        } else {
            uint64_t back_q8 = (uint64_t)odr_q8 * (uint64_t)(nvalid - 1u) + (uint64_t)(odr_q8 >> 1);
            pred_first_q8 = (int64_t)(t_mid << 8) - (int64_t)back_q8;
        }

        int64_t err_q8 = pred_first_q8 - (int64_t)first_q8;
        if (err_q8 < -OLS_PHASE_JUMP_Q8 || err_q8 > OLS_PHASE_JUMP_Q8) {
            /* Large discontinuity (>25 ms): re-anchor cleanly */
            ols_reset_blocks(st, t_mid, nvalid);
            first_q8 = (pred_first_q8 > 0x100LL) ? (uint64_t)pred_first_q8 : 0x100u;
        } else if (st->n_blocks >= 2u) {
            /* Smooth 1/16 phase pull towards OLS regression line */
            first_q8 = (uint64_t)((int64_t)first_q8 + (err_q8 / 16LL));
        } else if (is_good) {
            /* Warm-up 1/32 phase pull */
            first_q8 = (uint64_t)((int64_t)first_q8 + (err_q8 / 32LL));
        }

        /* Soft-clamp batch end against clean measurement bracket [lo - ODR, hi] */
        if (is_good) {
            uint64_t end_q8 = first_q8 + (uint64_t)odr_q8 * (uint64_t)(nvalid - 1u);
            if (end_q8 < lo_bound_q8) {
                first_q8 += (lo_bound_q8 - end_q8) >> 2;
            } else if (end_q8 > hi_bound_q8) {
                uint64_t delta = (end_q8 - hi_bound_q8) >> 2;
                first_q8 = (first_q8 > delta) ? (first_q8 - delta) : 0x100u;
            }
        }
    }

    /* Strict monotonicity guarantee: sample 0 must be strictly > last emitted us */
    {
        uint64_t prev_us = (st->last_sample_q8 + 0x80u) >> 8;
        uint64_t cur_us  = (first_q8 + 0x80u) >> 8;
        if (cur_us <= prev_us) {
            first_q8 = (prev_us + 1u) << 8;
            st->mono_clamps++;
        }
    }

    if (odr_q8_out) *odr_q8_out = odr_q8;
    return first_q8;
}
