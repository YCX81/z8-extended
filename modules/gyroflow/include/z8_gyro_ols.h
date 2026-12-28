/* SPDX-License-Identifier: GPL-3.0-only
 * Clean-room 12-block residual Ordinary Least Squares (OLS) IMU clock
 * regression for 200 Hz ICM-42605 FIFO batches.
 *
 * Pure 64-bit integer fixed-point implementation (-mgeneral-regs-only safe,
 * zero FP/NEON instructions, zero precompiled machine-code blobs).
 *
 * Estimates the true hardware ODR period (nominally 5000 us = 200 Hz) and
 * sub-microsecond sample phase while tolerating RTOS task scheduling jitter,
 * partial I2C reads, and FIFO overflows, guaranteeing strictly monotonic
 * per-sample timestamps.
 */
#ifndef Z8_GYRO_OLS_H
#define Z8_GYRO_OLS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define Z8_GF_OLS_MAX_BLOCKS       12u
#define Z8_GF_OLS_BLOCK_OBS        100u
#define Z8_GF_OLS_NOMINAL_US       5000u
#define Z8_GF_OLS_MIN_US           4000u
#define Z8_GF_OLS_MAX_US           6000u
#define Z8_GF_OLS_MAX_GAP_US       3600000000ULL /* 1 hour continuity cap */
#define Z8_GF_OLS_GOOD_SPAN_US     600u          /* Max clean I2C read jitter */

typedef struct {
    uint32_t count;      /* Observations accumulated in this block      */
    uint32_t pad;
    uint64_t sum_idx;    /* Sum of cumulative sample indices            */
    int64_t  sum_dt_us;  /* Sum of (t_mid - t_anchor) in microseconds   */
} Z8GfOlsBlock;

typedef struct {
    uint64_t     t_anchor_us;     /* Epoch anchor timestamp (us)        */
    uint64_t     cum_samples;     /* Cumulative sample count from anchor*/
    uint64_t     last_sample_q8;  /* Last emitted sample timestamp (Q8) */
    uint32_t     odr_q16;         /* Estimated ODR period (Q16 us)      */
    uint32_t     n_blocks;        /* Valid completed blocks (0..12)     */
    uint32_t     wr_block;        /* Next block ring write slot (0..11) */
    uint32_t     cur_count;       /* Observations in open block         */
    uint64_t     cur_sum_idx;     /* Open block sum of sample indices   */
    int64_t      cur_sum_dt_us;   /* Open block sum of dt_us            */
    uint32_t     good_obs;        /* Diagnostic: clean batches          */
    uint32_t     bad_obs;         /* Diagnostic: jittery/partial batches*/
    uint32_t     mono_clamps;     /* Diagnostic: monotonicity clamps    */
    uint32_t     resets;          /* Diagnostic: discontinuity resets   */
    Z8GfOlsBlock blocks[Z8_GF_OLS_MAX_BLOCKS];
} Z8GfOlsState;

void z8_gf_ols_init(Z8GfOlsState *st);

/* Advance OLS clock model for a drained batch of `nvalid` samples measured
 * between I2C start `t0_us` and completion `t1_us`.
 *
 * Returns the Q8 microsecond timestamp (`t_us << 8`) of sample 0 in this batch
 * and writes the active per-sample step (`odr_us << 8`) to `*odr_q8_out`.
 * Sample j (0 <= j < nvalid) timestamp is `(first_q8 + 0x80 + odr_q8 * j) >> 8`.
 */
uint64_t z8_gf_ols_step(Z8GfOlsState *st,
                        uint64_t t0_us,
                        uint64_t t1_us,
                        uint32_t nvalid,
                        int partial,
                        int force_reset,
                        uint32_t *odr_q8_out);

/* Commit the Q8 timestamp of the last emitted sample of the batch. */
static inline void z8_gf_ols_commit_last(Z8GfOlsState *st, uint64_t last_q8) {
    if (st) st->last_sample_q8 = last_q8;
}

#ifdef __cplusplus
}
#endif

#endif /* Z8_GYRO_OLS_H */
