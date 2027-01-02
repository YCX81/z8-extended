/* SPDX-License-Identifier: GPL-3.0-only
 * Contrast-normalized scale-space Y-luma sharpness meter with noise coring,
 * EMA smoothing, and sliding time-window peak-hold with smooth downward glide
 * (<= 24x24 samples, 64 ms cadence, pure scalar C11, zero FP/SIMD).
 */
#ifndef Z8_MF_METER_H
#define Z8_MF_METER_H

#include <stdint.h>

#define MF_METER_MAX_GRID       24u
#define MF_METER_MAX_SAMPLES    (MF_METER_MAX_GRID * MF_METER_MAX_GRID)
#define MF_METER_CADENCE_MS     64u
#define MF_METER_STALE_MS       300u
#define MF_METER_PEAK_WIN_MS    2500u /* Sliding time window for recent max peak (ms) */
#define MF_METER_WIN_CAP        48u   /* 48 * 64 ms = 3072 ms > MF_METER_PEAK_WIN_MS */
#define MF_METER_PEAK_FALL_STEP 7u    /* Max smooth downward glide per 64 ms tick (Q8) */

typedef struct {
    uint32_t score;          /* Raw contrast-normalized sharpness S_q8 (0..255) */
    uint32_t smooth;         /* Fast EMA of score (0..255) */
    uint32_t peak;           /* Peak score mirror (= peak_q8) */
    uint32_t last_sample_ms;
    uint32_t last_valid_ms;
    uint32_t win_ms[MF_METER_WIN_CAP];   /* Ring buffer timestamps for sliding window */
    uint16_t last_cx;
    uint16_t last_cy;
    uint16_t last_luma_mean; /* Mean ROI luma (0..255) for scene-change reset */
    uint16_t fill_q8;        /* Live bar fill (0..255) */
    uint16_t peak_q8;        /* Sliding-window recent max peak (0..255, >= fill_q8) */
    uint8_t  win_val[MF_METER_WIN_CAP];  /* Ring buffer smooth samples (0..255) */
    uint8_t  win_head;       /* Next ring write index (0..MF_METER_WIN_CAP-1) */
    uint8_t  win_count;      /* Valid ring entries (0..MF_METER_WIN_CAP) */
    uint8_t  valid;
    uint8_t  pad[1];
} mf_meter_state_t;

void     mf_meter_reset(mf_meter_state_t *m);
uint32_t mf_meter_measure_roi_ex(const uint8_t *y_plane, uint16_t w, uint16_t h,
                                 uint16_t stride, uint16_t roi_x, uint16_t roi_y,
                                 uint16_t roi_w, uint16_t roi_h,
                                 uint32_t *out_samples, uint16_t *out_mean_luma);
#ifdef V71R7_HOST_TEST
uint32_t mf_meter_measure_roi(const uint8_t *y_plane, uint16_t w, uint16_t h,
                              uint16_t stride, uint16_t roi_x, uint16_t roi_y,
                              uint16_t roi_w, uint16_t roi_h,
                              uint32_t *out_samples);
#endif
int      mf_meter_commit(mf_meter_state_t *m, uint32_t score, uint32_t samples,
                         uint16_t mean_luma, uint16_t cx, uint16_t cy,
                         uint32_t now_ms);
int      mf_meter_step(mf_meter_state_t *m, const uint8_t *y_plane, uint16_t w,
                       uint16_t h, uint16_t stride, uint16_t roi_x,
                       uint16_t roi_y, uint16_t roi_w, uint16_t roi_h,
                       uint32_t now_ms);

#endif /* Z8_MF_METER_H */
