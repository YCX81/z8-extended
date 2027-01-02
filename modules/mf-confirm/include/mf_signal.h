/* SPDX-License-Identifier: GPL-3.0-only
 * Unified Focus Guide signal snapshot ABI for stabilized Route B
 * (synchronous signed PDAF defocus with 3-point median, pure-integer
 * One-Euro adaptive low-pass filter, Schmitt state hysteresis, shifted-log
 * 1x..31x curve, and dragging backlash deadband) plus Route A helper.
 */
#ifndef Z8_MF_SIGNAL_H
#define Z8_MF_SIGNAL_H

#include <stdint.h>

typedef enum {
    MF_GUIDE_DIR_NONE     = 0,
    MF_GUIDE_DIR_IN_FOCUS = 1,
    MF_GUIDE_DIR_NEAR     = 2,
    MF_GUIDE_DIR_FAR      = 3
} mf_guide_dir_t;

typedef struct {
    mf_guide_dir_t dir;
    uint8_t        spread_q8;    /* 0..255 legacy summary */
    uint8_t        source_mode;  /* 1 = Route B (PDAF), 2 = Route A (Luma proxy) */
    uint8_t        valid;
    uint16_t       spread_q12;   /* 0..4096 shifted-log spread (0=1.0x, 4096=31.0x thresh) */
    uint16_t       theta_q4;     /* 0 when unset; >0 overrides display angle in Q4 deg (16=1 deg) */
    uint32_t       timestamp_ms;
} mf_guide_snapshot_t;

typedef struct {
    /* 3-point signed median ring (no zero-injection during IN_FOCUS) */
    int32_t  ring[3];
    uint8_t  ring_count;
    uint8_t  ring_idx;

    /* Pure-integer One-Euro filter state (Q8 um and Q8 um/s) */
    int64_t  x_hat;
    int64_t  d_hat;
    int32_t  prev_med;
    uint8_t  has_prev_med;
    uint32_t last_cycle_seq;
    uint32_t last_sample_ms;
    uint32_t last_valid_ms;

    /* Schmitt hysteresis, IN_FOCUS entry debounce & dropout hold state */
    uint32_t exit_hold_start_ms;
    uint8_t  exit_hold_active;
    uint8_t  raw_far_exit_cnt;
    uint8_t  in_focus_enter_cnt;
    uint8_t  flip_cnt;
    uint8_t  flip_target_dir;
    uint8_t  emitted_dir;
    uint8_t  emitted_spread_q8;
    uint16_t emitted_spread_q12;
    uint8_t  has_emitted_spread;
    uint8_t  initialized;
    uint8_t  has_valid;
} mf_route_b_filter_t;

void mf_signal_reset(mf_route_b_filter_t *flt);

/* Cycle-synchronized Route B evaluation:
 *   cycle_seq:      monotonic PDAF cycle counter (filter steps ONLY on new cycle_seq)
 *   dir_raw:        raw optical 0=NONE, 1=IN_FOCUS, 2=POS(front), 3=NEG(back), 4=BLINK
 *   in_focus:       stock verdict/in_focus byte (informational; dir_raw is authoritative)
 *   defocus_signed: signed PDAF defocus in Q8 um (0x7FFFFFFF = invalid)
 *   thresh:         stock MF in-focus threshold in Q8 um (<=0 falls back to 8192)
 *   sample_ms:      timestamp of the PDAF cycle snapshot
 *   now_ms:         current monotonic time in ms (for 150ms dropout hold & 350ms staleness)
 */
void mf_signal_eval_route_b_sync(mf_route_b_filter_t *flt,
                                 uint32_t cycle_seq,
                                 uint32_t dir_raw,
                                 uint8_t  in_focus,
                                 int32_t  defocus_signed,
                                 int32_t  thresh,
                                 uint32_t sample_ms,
                                 uint32_t now_ms,
                                 mf_guide_snapshot_t *out);

#ifdef V71R7_HOST_TEST
/* Convenience wrappers for host unit tests only (excluded from firmware ELF). */
void mf_signal_eval_route_b(mf_route_b_filter_t *flt, uint32_t dir_raw,
                            uint8_t in_focus, int32_t defocus_signed,
                            int32_t thresh, uint32_t now_ms,
                            mf_guide_snapshot_t *out);

void mf_signal_eval_route_a(uint32_t dir_raw, uint8_t in_focus,
                            uint32_t smooth, uint32_t peak,
                            uint32_t now_ms, mf_guide_snapshot_t *out);
#endif

#endif /* Z8_MF_SIGNAL_H */
