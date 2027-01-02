/* SPDX-License-Identifier: GPL-3.0-only
 * Pure-integer Route B (synchronous signed PDAF defocus with 3-point signed
 * median, true-derivative One-Euro adaptive low-pass filter with velocity
 * noise-floor deadzone, Schmitt hysteresis + IN_FOCUS entry debounce, dropout
 * hold, shifted-log 1x..31x compression, and dragging backlash deadband)
 * plus Route A helper. Zero FP, zero SIMD.
 */
#include "mf_signal.h"
#include "mf_confirm_abi.h"

/* Stabilization tuning constants (pure integer, aperture-normalized):
 * - DROPOUT_HOLD_MS:   hold previous valid state across brief PDAF misses (status > 1)
 * - STALE_PDAF_MS:     drop to NONE (gray) if PDAF pipeline stops firing
 * - EXIT_HOLD_MS:      Schmitt time hold between 1.0x and 1.5x thresh leaving IN_FOCUS
 * - FC_MIN_Q8:         0.70 Hz minimum One-Euro cutoff when still / fine-tuning (179 / 256)
 * - FC_MAX_Q8:         25.0 Hz maximum One-Euro cutoff during fast racks (6400 / 256)
 * - FC_DERIV_Q8:       1.00 Hz derivative low-pass cutoff (256 / 256)
 * - BETA_Q8:           0.60 speed slope per (thresh / s) in Q8 (154 / 256)
 * - VEL_FLOOR_Q8:      0.90 thresh/s velocity deadzone (230 / 256) so tripod noise stays at FC_MIN
 * - SPREAD_DRAG_Q12:   20 Q12 units (~0.25 deg) dragging backlash deadband (zero breakaway snap)
 */
#define MF_SIG_DROPOUT_HOLD_MS   150u
#define MF_SIG_STALE_PDAF_MS     350u
#define MF_SIG_EXIT_HOLD_MS      150u
#define MF_SIG_DT_MIN_MS           4u
#define MF_SIG_DT_MAX_MS         200u
#define MF_SIG_DT_DEFAULT_MS      17u

#define MF_SIG_FC_MIN_Q8         179   /*  0.70 Hz in Q8 */
#define MF_SIG_FC_MAX_Q8        6400   /* 25.00 Hz in Q8 */
#define MF_SIG_FC_DERIV_Q8       256   /*  1.00 Hz in Q8 */
#define MF_SIG_BETA_Q8           154   /*  0.60 in Q8    */
#define MF_SIG_VEL_FLOOR_Q8      230u  /*  0.90 thresh/s */
#define MF_SIG_MIN_THRESH       1024   /*  4.0 um in Q8 um */
#define MF_SIG_SPREAD_DRAG_Q12    20u  /* ~0.25 deg dragging deadband */

/* round(log2(1 + i/16) * 1024) for i = 0..16 (< 0.006 deg interpolation error). */
static const uint16_t k_log2_q10[17] = {
    0u, 90u, 174u, 254u, 330u, 402u, 470u, 536u, 599u, 659u, 717u, 773u, 827u, 879u, 929u, 977u, 1024u
};

static uint32_t iabs32(int32_t v)
{
    if (v >= 0) return (uint32_t)v;
    return (uint32_t)(-(int64_t)v);
}

static uint64_t iabs64(int64_t v)
{
    if (v >= 0) return (uint64_t)v;
    return (uint64_t)0 - (uint64_t)v;
}

/* Symmetric round-to-nearest divide by 4096 (eliminates signed >> 12 floor bias). */
static int64_t div_round_4096(int64_t num)
{
    if (num >= 0) return (num + INT64_C(2048)) / INT64_C(4096);
    uint64_t mag = (uint64_t)0 - (uint64_t)num;
    return -(int64_t)((mag + UINT64_C(2048)) / UINT64_C(4096));
}

/* Signed-wrap-safe non-negative elapsed milliseconds (guards 1-tick cross-core skew). */
static uint32_t elapsed_ms(uint32_t now_ms, uint32_t ref_ms)
{
    int32_t d = (int32_t)(now_ms - ref_ms);
    return (d > 0) ? (uint32_t)d : 0u;
}

static int32_t median3_i32(int32_t a, int32_t b, int32_t c)
{
    if (a > b) { int32_t t = a; a = b; b = t; }
    if (b > c) { int32_t t = b; b = c; c = t; }
    if (a > b) { int32_t t = a; a = b; b = t; }
    return b;
}

static mf_guide_dir_t decode_dir(uint32_t dir_raw, uint8_t in_focus)
{
    (void)in_focus;
    /* Stock MF writes 1..3 to 0x0A038FBEDC (0x40E11FB0..0x40E12028).
     * Reject NONE (0) and BLINK (4) first so a stale AF-S byte at 0x0A037DBED0
     * can never force a false green in-focus guide on dark/blank/defocused frames. */
    if (dir_raw == Z8_MF_RAW_NONE || dir_raw >= Z8_MF_RAW_BLINK) {
        return MF_GUIDE_DIR_NONE;
    }
    if (dir_raw == Z8_MF_RAW_IN_FOCUS) return MF_GUIDE_DIR_IN_FOCUS;
    if (dir_raw == Z8_MF_RAW_POS) return MF_GUIDE_DIR_NEAR;
    if (dir_raw == Z8_MF_RAW_NEG) return MF_GUIDE_DIR_FAR;
    return MF_GUIDE_DIR_NONE;
}

/* Pure-integer One-Euro alpha in Q12 (1..4096):
 *   A = 2 * pi * fc * dt
 *     = (25736 * fc_q8 * dt_ms) / 256000   [in Q12, since 2*pi*4096 ~= 25736]
 *   alpha_q12 = (4096 * A) / (4096 + A)
 */
static int64_t one_euro_alpha_q12(int64_t fc_q8, uint32_t dt_ms)
{
    int64_t a_q12 = (INT64_C(25736) * fc_q8 * (int64_t)dt_ms) / INT64_C(256000);
    if (a_q12 < 1) a_q12 = 1;
    int64_t alpha = (INT64_C(4096) * a_q12) / (INT64_C(4096) + a_q12);
    if (alpha < 1) alpha = 1;
    if (alpha > 4096) alpha = 4096;
    return alpha;
}

/* Single smooth shifted-log spread mapping in Q12 (0..4096) over 1.0x..31.0x thresh:
 *   x = (r + 1) / 2   in [1.0, 16.0]   (x_q8 in [256, 4096])
 *   spread_q12 = log2(x) * 1024        in [0, 4096]
 * Calm near-focus gain (~9.2 deg/thresh at 1.0x), zero kinks, full 31x PDAF reach. */
static uint16_t map_ratio_to_spread_q12(uint64_t abs_filt, uint64_t abs_th)
{
    uint64_t ratio_q8 = (abs_filt * 256u) / abs_th;
    if (ratio_q8 <= 256u) return 0u;
    if (ratio_q8 >= 7936u) return 4096u; /* 31.0 * 256 = 7936 */

    uint32_t x_q8 = (uint32_t)((ratio_q8 + 256u) >> 1);
    if (x_q8 <= 256u) return 0u;
    if (x_q8 >= 4096u) return 4096u;

    uint32_t k = 31u - (uint32_t)__builtin_clz(x_q8); /* 8..11 */
    uint32_t base = 1u << k;
    uint32_t frac_q12 = ((x_q8 - base) << 12) >> k;    /* 0..4095 */
    uint32_t idx = frac_q12 >> 8;                      /* 0..15 */
    uint32_t rem = frac_q12 & 0xFFu;
    uint32_t l0 = k_log2_q10[idx];
    uint32_t l1 = k_log2_q10[idx + 1u];
    uint32_t frac_log = l0 + (((l1 - l0) * rem + 128u) >> 8);
    uint32_t res = ((k - 8u) << 10) + frac_log;
    if (res > 4096u) res = 4096u;
    return (uint16_t)res;
}

static uint8_t spread_q12_to_q8(uint16_t q12)
{
    uint32_t v = ((uint32_t)q12 * 255u + 2048u) / 4096u;
    if (v > 255u) v = 255u;
    return (uint8_t)v;
}

static void emit_cached(const mf_route_b_filter_t *flt, uint32_t now_ms,
                        mf_guide_snapshot_t *out)
{
    if (flt->has_valid && flt->emitted_dir != (uint8_t)MF_GUIDE_DIR_NONE) {
        out->dir          = (mf_guide_dir_t)flt->emitted_dir;
        out->spread_q8    = flt->emitted_spread_q8;
        out->spread_q12   = flt->emitted_spread_q12;
        out->theta_q4     = 0u;
        out->source_mode  = 1u;
        out->valid        = 1u;
        out->timestamp_ms = now_ms;
    } else {
        out->dir          = MF_GUIDE_DIR_NONE;
        out->spread_q8    = 255u;
        out->spread_q12   = 4096u;
        out->theta_q4     = 0u;
        out->source_mode  = 1u;
        out->valid        = 0u;
        out->timestamp_ms = now_ms;
    }
}

void mf_signal_reset(mf_route_b_filter_t *flt)
{
    if (!flt) return;
    flt->ring[0]            = 0;
    flt->ring[1]            = 0;
    flt->ring[2]            = 0;
    flt->ring_count         = 0u;
    flt->ring_idx           = 0u;
    flt->x_hat              = 0;
    flt->d_hat              = 0;
    flt->prev_med           = 0;
    flt->has_prev_med       = 0u;
    flt->last_cycle_seq     = 0u;
    flt->last_sample_ms     = 0u;
    flt->last_valid_ms      = 0u;
    flt->exit_hold_start_ms = 0u;
    flt->exit_hold_active   = 0u;
    flt->raw_far_exit_cnt   = 0u;
    flt->in_focus_enter_cnt = 0u;
    flt->flip_cnt           = 0u;
    flt->flip_target_dir    = (uint8_t)MF_GUIDE_DIR_NONE;
    flt->emitted_dir        = (uint8_t)MF_GUIDE_DIR_NONE;
    flt->emitted_spread_q8  = 255u;
    flt->emitted_spread_q12 = 4096u;
    flt->has_emitted_spread = 0u;
    flt->initialized        = 0u;
    flt->has_valid          = 0u;
}

void mf_signal_eval_route_b_sync(mf_route_b_filter_t *flt,
                                 uint32_t cycle_seq,
                                 uint32_t dir_raw,
                                 uint8_t  in_focus,
                                 int32_t  defocus_signed,
                                 int32_t  thresh,
                                 uint32_t sample_ms,
                                 uint32_t now_ms,
                                 mf_guide_snapshot_t *out)
{
    if (!out) return;
    out->dir          = MF_GUIDE_DIR_NONE;
    out->spread_q8    = 255u;
    out->spread_q12   = 4096u;
    out->theta_q4     = 0u;
    out->source_mode  = 1u;
    out->valid        = 0u;
    out->timestamp_ms = now_ms;

    if (!flt) return;

    /* Staleness guard: if PDAF stopped updating (menu/playback/sleep), reset to gray. */
    if (elapsed_ms(now_ms, sample_ms) > MF_SIG_STALE_PDAF_MS) {
        mf_signal_reset(flt);
        return;
    }

    /* Strictly step filter ONLY on a new PDAF cycle_seq. Duplicate polls return held state. */
    if (flt->initialized && cycle_seq == flt->last_cycle_seq) {
        if (flt->has_valid && elapsed_ms(now_ms, flt->last_valid_ms) > MF_SIG_STALE_PDAF_MS) {
            mf_signal_reset(flt);
            return;
        }
        emit_cached(flt, now_ms, out);
        return;
    }

    mf_guide_dir_t raw_dir = decode_dir(dir_raw, in_focus);
    int defocus_ok = (defocus_signed != Z8_MF_DEFOCUS_INVALID);

    /* Stock 0x40E11FB0..0x40E11FC4 emits dir_raw=1 (IN_FOCUS) whenever verdict==1||3
     * without checking defocus_signed, so an IN_FOCUS hold cycle carrying 0x7FFFFFFF
     * stays green IN_FOCUS while keeping median/One-Euro state frozen. */
    if (raw_dir == MF_GUIDE_DIR_IN_FOCUS && !defocus_ok) {
        flt->exit_hold_start_ms = 0u;
        flt->exit_hold_active   = 0u;
        flt->raw_far_exit_cnt   = 0u;
        flt->in_focus_enter_cnt = 2u;
        flt->flip_cnt           = 0u;
        flt->flip_target_dir    = (uint8_t)MF_GUIDE_DIR_NONE;
        flt->emitted_dir        = (uint8_t)MF_GUIDE_DIR_IN_FOCUS;
        flt->emitted_spread_q8  = 0u;
        flt->emitted_spread_q12 = 0u;
        flt->has_emitted_spread = 0u;
        flt->last_cycle_seq     = cycle_seq;
        flt->last_sample_ms     = sample_ms;
        flt->last_valid_ms      = sample_ms;
        flt->initialized        = 1u;
        flt->has_valid          = 1u;
        emit_cached(flt, now_ms, out);
        return;
    }

    /* Dropout / invalid PDAF handling: hold previous valid state for up to 150 ms. */
    if (raw_dir == MF_GUIDE_DIR_NONE || !defocus_ok) {
        flt->last_cycle_seq = cycle_seq;
        if (flt->has_valid && elapsed_ms(now_ms, flt->last_valid_ms) <= MF_SIG_DROPOUT_HOLD_MS) {
            emit_cached(flt, now_ms, out);
            return;
        }
        mf_signal_reset(flt);
        flt->last_cycle_seq = cycle_seq;
        flt->initialized    = 1u;
        return;
    }

    /* Compute bounded dt_ms from cycle timestamps. */
    uint32_t dt_ms = MF_SIG_DT_DEFAULT_MS;
    if (flt->has_valid) {
        uint32_t raw_dt = elapsed_ms(sample_ms, flt->last_sample_ms);
        if (raw_dt < MF_SIG_DT_MIN_MS) raw_dt = MF_SIG_DT_MIN_MS;
        else if (raw_dt > MF_SIG_DT_MAX_MS) raw_dt = MF_SIG_DT_MAX_MS;
        dt_ms = raw_dt;
    }

    /* Normalize stock MF threshold in Q8 um (clamped >= 4.0 um). */
    int32_t th_i32 = (thresh > 0) ? thresh : Z8_MF_PDAF_DEFAULT_THRESH;
    if (th_i32 < MF_SIG_MIN_THRESH) th_i32 = MF_SIG_MIN_THRESH;
    uint64_t abs_th = (uint64_t)(uint32_t)th_i32;

    /* Stage 1: 3-point signed median rejects single-frame PDAF outliers cleanly. */
    flt->ring[flt->ring_idx] = defocus_signed;
    flt->ring_idx = (uint8_t)((flt->ring_idx + 1u) % 3u);
    if (flt->ring_count < 3u) flt->ring_count++;

    int32_t med = defocus_signed;
    if (flt->ring_count == 3u) {
        med = median3_i32(flt->ring[0], flt->ring[1], flt->ring[2]);
    }

    /* Stage 2: True-derivative pure-integer One-Euro filter with velocity deadzone.
     * Using (med - prev_med) / dt (not (med - x_hat) / dt) gives a true DC zero so
     * stationary tripod jitter never inflates cutoff above FC_MIN (0.70 Hz). */
    if (!flt->has_valid || !flt->has_prev_med) {
        flt->x_hat        = (int64_t)med;
        flt->d_hat        = 0;
        flt->prev_med     = med;
        flt->has_prev_med = 1u;
    } else {
        int64_t raw_dx = (((int64_t)med - (int64_t)flt->prev_med) * INT64_C(1000)) / (int64_t)dt_ms;
        flt->prev_med = med;
        int64_t alpha_d = one_euro_alpha_q12(MF_SIG_FC_DERIV_Q8, dt_ms);
        flt->d_hat = flt->d_hat + div_round_4096(alpha_d * (raw_dx - flt->d_hat));

        uint64_t abs_d_norm_q8 = (iabs64(flt->d_hat) * UINT64_C(256)) / abs_th;
        uint64_t eff_vel_q8 = (abs_d_norm_q8 > MF_SIG_VEL_FLOOR_Q8)
                              ? (abs_d_norm_q8 - MF_SIG_VEL_FLOOR_Q8) : 0u;
        uint64_t fc_u = (uint64_t)MF_SIG_FC_MIN_Q8 + ((eff_vel_q8 * (uint64_t)MF_SIG_BETA_Q8) >> 8);
        if (fc_u > (uint64_t)MF_SIG_FC_MAX_Q8) fc_u = (uint64_t)MF_SIG_FC_MAX_Q8;

        int64_t alpha_x = one_euro_alpha_q12((int64_t)fc_u, dt_ms);
        flt->x_hat = flt->x_hat + div_round_4096(alpha_x * ((int64_t)med - flt->x_hat));
    }

    flt->last_cycle_seq = cycle_seq;
    flt->last_sample_ms = sample_ms;
    flt->last_valid_ms  = sample_ms;
    flt->initialized    = 1u;
    flt->has_valid      = 1u;

    uint64_t abs_raw  = (uint64_t)iabs32(defocus_signed);
    uint64_t abs_filt = iabs64(flt->x_hat);

    /* Stage 3: Schmitt direction hysteresis + IN_FOCUS entry debounce + cross-zero protection. */
    mf_guide_dir_t cand_dir = raw_dir;

    if (raw_dir == MF_GUIDE_DIR_IN_FOCUS) {
        flt->exit_hold_start_ms = 0u;
        flt->exit_hold_active   = 0u;
        flt->raw_far_exit_cnt   = 0u;
        flt->flip_cnt           = 0u;
        flt->flip_target_dir    = (uint8_t)MF_GUIDE_DIR_NONE;

        if (flt->emitted_dir == (uint8_t)MF_GUIDE_DIR_IN_FOCUS ||
            flt->emitted_dir == (uint8_t)MF_GUIDE_DIR_NONE ||
            abs_filt * UINT64_C(100) <= abs_th * UINT64_C(110)) {
            flt->in_focus_enter_cnt = 2u;
            cand_dir = MF_GUIDE_DIR_IN_FOCUS;
        } else {
            if (flt->in_focus_enter_cnt < 2u) flt->in_focus_enter_cnt++;
            if (flt->in_focus_enter_cnt >= 2u) {
                cand_dir = MF_GUIDE_DIR_IN_FOCUS;
            } else {
                cand_dir = (mf_guide_dir_t)flt->emitted_dir;
            }
        }
    } else if (flt->emitted_dir == (uint8_t)MF_GUIDE_DIR_IN_FOCUS) {
        flt->in_focus_enter_cnt = 0u;
        flt->flip_cnt           = 0u;
        flt->flip_target_dir    = (uint8_t)MF_GUIDE_DIR_NONE;

        if (abs_raw > abs_th * UINT64_C(2)) {
            if (flt->raw_far_exit_cnt < 2u) flt->raw_far_exit_cnt++;
        } else {
            flt->raw_far_exit_cnt = 0u;
        }

        if (abs_filt * UINT64_C(2) > abs_th * UINT64_C(3) || flt->raw_far_exit_cnt >= 2u) {
            /* Fast escape: > 1.5x filtered OR 2 consecutive raw cycles > 2.0x. */
            flt->exit_hold_active   = 0u;
            flt->exit_hold_start_ms = 0u;
            flt->raw_far_exit_cnt   = 0u;
            cand_dir = raw_dir;
        } else {
            /* Soft boundary (<= 1.5x): hold IN_FOCUS for 150 ms to stop green/white chatter. */
            if (!flt->exit_hold_active) {
                flt->exit_hold_active   = 1u;
                flt->exit_hold_start_ms = sample_ms;
                cand_dir = MF_GUIDE_DIR_IN_FOCUS;
            } else if (elapsed_ms(sample_ms, flt->exit_hold_start_ms) >= MF_SIG_EXIT_HOLD_MS) {
                flt->exit_hold_active   = 0u;
                flt->exit_hold_start_ms = 0u;
                cand_dir = raw_dir;
            } else {
                cand_dir = MF_GUIDE_DIR_IN_FOCUS;
            }
        }
    } else if ((flt->emitted_dir == (uint8_t)MF_GUIDE_DIR_NEAR && raw_dir == MF_GUIDE_DIR_FAR) ||
               (flt->emitted_dir == (uint8_t)MF_GUIDE_DIR_FAR  && raw_dir == MF_GUIDE_DIR_NEAR)) {
        flt->in_focus_enter_cnt = 0u;
        flt->exit_hold_active   = 0u;
        flt->exit_hold_start_ms = 0u;
        flt->raw_far_exit_cnt   = 0u;

        /* Cross-zero protection: require 2 consecutive cycles for small (< 3.0x) flips. */
        if (abs_raw >= abs_th * UINT64_C(3)) {
            flt->flip_cnt        = 0u;
            flt->flip_target_dir = (uint8_t)MF_GUIDE_DIR_NONE;
            cand_dir = raw_dir;
        } else {
            if (flt->flip_target_dir == (uint8_t)raw_dir) {
                if (flt->flip_cnt < 2u) flt->flip_cnt++;
            } else {
                flt->flip_target_dir = (uint8_t)raw_dir;
                flt->flip_cnt        = 1u;
            }
            if (flt->flip_cnt >= 2u) {
                flt->flip_cnt        = 0u;
                flt->flip_target_dir = (uint8_t)MF_GUIDE_DIR_NONE;
                cand_dir = raw_dir;
            } else {
                cand_dir = (mf_guide_dir_t)flt->emitted_dir;
            }
        }
    } else {
        flt->in_focus_enter_cnt = 0u;
        flt->exit_hold_active   = 0u;
        flt->exit_hold_start_ms = 0u;
        flt->raw_far_exit_cnt   = 0u;
        flt->flip_cnt           = 0u;
        flt->flip_target_dir    = (uint8_t)MF_GUIDE_DIR_NONE;
        cand_dir = raw_dir;
    }

    /* On confirmed NEAR <-> FAR polarity flip, align x_hat sign to the new side so
     * abs(x_hat) never echoes the old side's lagging amplitude. */
    if ((flt->emitted_dir == (uint8_t)MF_GUIDE_DIR_NEAR && cand_dir == MF_GUIDE_DIR_FAR) ||
        (flt->emitted_dir == (uint8_t)MF_GUIDE_DIR_FAR  && cand_dir == MF_GUIDE_DIR_NEAR)) {
        int wrong_sign = (cand_dir == MF_GUIDE_DIR_NEAR && flt->x_hat < 0) ||
                         (cand_dir == MF_GUIDE_DIR_FAR  && flt->x_hat > 0);
        if (wrong_sign) {
            int64_t seed = (int64_t)med;
            if ((cand_dir == MF_GUIDE_DIR_NEAR && seed < 0) ||
                (cand_dir == MF_GUIDE_DIR_FAR  && seed > 0)) {
                seed = (cand_dir == MF_GUIDE_DIR_NEAR) ? (int64_t)abs_raw : -(int64_t)abs_raw;
            }
            flt->x_hat    = seed;
            flt->d_hat    = 0;
            flt->prev_med = (int32_t)seed;
            abs_filt      = iabs64(flt->x_hat);
        }
    }

    /* Stage 4: Shifted-log 1x..31x compression + 0.25 deg dragging backlash deadband. */
    if (cand_dir == MF_GUIDE_DIR_IN_FOCUS) {
        flt->emitted_dir        = (uint8_t)MF_GUIDE_DIR_IN_FOCUS;
        flt->emitted_spread_q12 = 0u;
        flt->emitted_spread_q8  = 0u;
        flt->has_emitted_spread = 0u;
    } else {
        uint16_t target_q12 = map_ratio_to_spread_q12(abs_filt, abs_th);
        if (!flt->has_emitted_spread || flt->emitted_dir != (uint8_t)cand_dir) {
            flt->emitted_spread_q12 = target_q12;
            flt->has_emitted_spread = 1u;
        } else {
            uint32_t cur = flt->emitted_spread_q12;
            if ((uint32_t)target_q12 > cur + MF_SIG_SPREAD_DRAG_Q12) {
                flt->emitted_spread_q12 = (uint16_t)(target_q12 - MF_SIG_SPREAD_DRAG_Q12);
            } else if (cur > (uint32_t)target_q12 + MF_SIG_SPREAD_DRAG_Q12) {
                flt->emitted_spread_q12 = (uint16_t)(target_q12 + MF_SIG_SPREAD_DRAG_Q12);
            }
        }
        flt->emitted_dir       = (uint8_t)cand_dir;
        flt->emitted_spread_q8 = spread_q12_to_q8(flt->emitted_spread_q12);
    }

    emit_cached(flt, now_ms, out);
}

#ifdef V71R7_HOST_TEST
void mf_signal_eval_route_b(mf_route_b_filter_t *flt, uint32_t dir_raw,
                            uint8_t in_focus, int32_t defocus_signed,
                            int32_t thresh, uint32_t now_ms,
                            mf_guide_snapshot_t *out)
{
    uint32_t next_seq = flt ? (flt->last_cycle_seq + 1u) : 1u;
    mf_signal_eval_route_b_sync(flt, next_seq, dir_raw, in_focus,
                                defocus_signed, thresh, now_ms, now_ms, out);
}

void mf_signal_eval_route_a(uint32_t dir_raw, uint8_t in_focus,
                            uint32_t smooth, uint32_t peak,
                            uint32_t now_ms, mf_guide_snapshot_t *out)
{
    if (!out) return;
    out->dir          = MF_GUIDE_DIR_NONE;
    out->spread_q8    = 255u;
    out->spread_q12   = 4096u;
    out->theta_q4     = 0u;
    out->source_mode  = 2u;
    out->valid        = 0u;
    out->timestamp_ms = now_ms;

    mf_guide_dir_t dir = decode_dir(dir_raw, in_focus);
    if (dir == MF_GUIDE_DIR_NONE) return;

    out->dir   = dir;
    out->valid = 1u;

    if (dir == MF_GUIDE_DIR_IN_FOCUS) {
        out->spread_q8  = 0u;
        out->spread_q12 = 0u;
        return;
    }

    if (peak < 32u) {
        out->spread_q8  = 160u;
        out->spread_q12 = 2560u;
        return;
    }

    uint32_t ratio_q12 = (smooth >= peak) ? 4096u : (uint32_t)(((uint64_t)smooth * 4096u) / peak);
    uint16_t sp_q12 = (uint16_t)(4096u - ratio_q12);
    out->spread_q12 = sp_q12;
    out->spread_q8  = spread_q12_to_q8(sp_q12);
}
#endif
