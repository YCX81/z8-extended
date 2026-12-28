/* SPDX-License-Identifier: GPL-3.0-only
 * Phase 2: BodyVR 5-Point Sub-Frame IBIS Hall Synergy Engine (pure integer).
 *
 * Compiles cleanly with -mgeneral-regs-only (zero FP/NEON instructions).
 */
#include "z8_gyro_ibis.h"
#include <stddef.h>

/* Exact dimensional constant:
 *   1 Hall LSB = 1/16 um = 0.0625 um (verified from C3.11 0x40DB8010/0x40DB8070).
 *   w_deg_s = (180 / pi) * (dH * 0.0625e-3 mm / (dt_us * 1e-6 s)) / (f_mm_x1000 * 1e-3 mm)
 *   w_q16   = w_deg_s * 65536
 *           = dH * scale_xy_q16 * ((180 / pi) * 1e6 / 16) / (dt_us * f_mm_x1000)
 *   (180 / pi) * 62500 = 3580986.219551... -> 3580986 (0.000006% error).
 */
#define IBIS_K_XY_NUM   INT64_C(3580986)

static inline int16_t rd_le16s(const uint8_t *p)
{
    uint16_t v = (uint16_t)p[0] | ((uint16_t)p[1] << 8);
    return (int16_t)v;
}

int z8_gf_bvr_unpack_d0_pkt(const uint8_t *pkt152,
                            uint32_t pkt_len,
                            uint64_t pkt_ts_us,
                            uint8_t dt_ms,
                            uint8_t lvr_active,
                            Z8GfBvrPacket *out)
{
    uint32_t i;
    uint8_t vr_flag;
    uint8_t s0, s1, s2;
    if (!pkt152 || !out || pkt_len < 0x58u) return 0;

    /* Live Z8 C3.11 BodyVR 0xD0 header check:
     *   +0x0E: 1 when IBIS VR active, 0 when VR OFF
     *   +0x10 / +0x28 / +0x40 low nibble: 1 = active servo, 2 = parked/locked */
    vr_flag = pkt152[0x0Eu];
    s0 = pkt152[0x10u] & 0x0Fu;
    s1 = pkt152[0x28u] & 0x0Fu;
    s2 = pkt152[0x40u] & 0x0Fu;

    out->pkt_ts_us  = pkt_ts_us;
    out->dt_ms      = dt_ms;
    out->bvr_active = (vr_flag != 0u && (s0 == 1u || s1 == 1u || s2 == 1u)) ? 1u : 0u;
    out->lvr_active = lvr_active ? 1u : 0u;
    out->reserved   = 0u;

    /* Exact chronological unpack matching stock C3.11 0x40EBD14C:
     *   packet stores newest at lowest offset (+0x14) and oldest at (+0x1C),
     *   so index 0..4 maps to offsets +0x1C, +0x1A, +0x18, +0x16, +0x14! */
    for (i = 0u; i < 5u; ++i) {
        uint32_t rev_off = (4u - i) * 2u;
        out->hall_x[i] = rd_le16s(pkt152 + 0x14u + rev_off);
        out->hall_y[i] = rd_le16s(pkt152 + 0x2Cu + rev_off);
        out->hall_r[i] = rd_le16s(pkt152 + 0x44u + rev_off);
    }

    /* BodyVR packet per-frame gyro cross-check (+0x22, +0x3A, +0x52) */
    out->bvr_gyro[0] = rd_le16s(pkt152 + 0x22u);
    out->bvr_gyro[1] = rd_le16s(pkt152 + 0x3Au);
    out->bvr_gyro[2] = rd_le16s(pkt152 + 0x52u);
    return 1;
}

void z8_gf_ibis_win_init(Z8GfIbisWindow *win)
{
    if (!win) return;
    win->head       = 0u;
    win->count      = 0u;
    win->bvr_on_cnt = 0u;
    win->lvr_on_cnt = 0u;
}

static inline const Z8GfIbisPoint *win_at(const Z8GfIbisWindow *win, uint32_t idx)
{
    return &win->pts[(win->head + idx) & (Z8_GF_IBIS_WIN_CAP - 1u)];
}

void z8_gf_ibis_win_push(Z8GfIbisWindow *win, const Z8GyIbisRecord *rec)
{
    uint32_t slot;
    Z8GfIbisPoint *dst;
    if (!win || !rec || rec->type != Z8_GY_TYPE_IBIS_HALL) return;

    /* Enforce non-decreasing timestamps; drop duplicate timestamps */
    if (win->count > 0u) {
        const Z8GfIbisPoint *last = win_at(win, win->count - 1u);
        if (rec->ts_us <= last->ts_us) return;
    }

    if (win->count >= Z8_GF_IBIS_WIN_CAP) {
        win->head = (win->head + 1u) & (Z8_GF_IBIS_WIN_CAP - 1u);
        win->count--;
    }

    slot = (win->head + win->count) & (Z8_GF_IBIS_WIN_CAP - 1u);
    dst = &win->pts[slot];
    dst->ts_us      = rec->ts_us;
    dst->hall_x     = rec->hall_x;
    dst->hall_y     = rec->hall_y;
    dst->hall_r     = rec->hall_r;
    dst->bvr_active = rec->bvr_active;
    dst->lvr_active = rec->lvr_active;
    win->count++;

    if (rec->bvr_active) win->bvr_on_cnt++;
    if (rec->lvr_active) win->lvr_on_cnt++;
}

void z8_gf_ibis_win_prune_before(Z8GfIbisWindow *win, uint64_t min_ts_us)
{
    if (!win) return;
    /* Keep at least 2 points straddling min_ts_us for central differentiation */
    while (win->count > 2u) {
        const Z8GfIbisPoint *p1 = win_at(win, 1u);
        if (p1->ts_us >= min_ts_us) break;
        win->head = (win->head + 1u) & (Z8_GF_IBIS_WIN_CAP - 1u);
        win->count--;
    }
}

/* Linearly interpolate Hall position (in Q8 LSBs) at query timestamp tq_us.
 * Returns 1 on success, 0 if out of range or inactive. */
static int ibis_interp_q8(const Z8GfIbisWindow *win,
                          uint64_t tq_us,
                          int32_t out_h_q8[3],
                          uint8_t *bvr_active_out,
                          uint8_t *lvr_active_out)
{
    uint32_t lo, hi;
    const Z8GfIbisPoint *a;
    const Z8GfIbisPoint *b;
    uint64_t dt, off;

    if (!win || win->count < 2u) return 0;

    a = win_at(win, 0u);
    b = win_at(win, win->count - 1u);
    if (tq_us < a->ts_us || tq_us > b->ts_us) return 0;

    /* Binary search for rightmost point <= tq_us */
    lo = 0u;
    hi = win->count - 1u;
    while (lo + 1u < hi) {
        uint32_t mid = lo + ((hi - lo) >> 1);
        if (win_at(win, mid)->ts_us <= tq_us) lo = mid;
        else hi = mid;
    }

    a = win_at(win, lo);
    b = win_at(win, hi);
    dt = b->ts_us - a->ts_us;
    /* Guard against large missing telemetry gap (> 60 ms) */
    if (dt == 0u || dt > 60000u) return 0;

    off = tq_us - a->ts_us;
    out_h_q8[0] = ((int32_t)a->hall_x * 256) +
                  (int32_t)((((int64_t)(b->hall_x - a->hall_x) * 256LL) * (int64_t)off) / (int64_t)dt);
    out_h_q8[1] = ((int32_t)a->hall_y * 256) +
                  (int32_t)((((int64_t)(b->hall_y - a->hall_y) * 256LL) * (int64_t)off) / (int64_t)dt);
    out_h_q8[2] = ((int32_t)a->hall_r * 256) +
                  (int32_t)((((int64_t)(b->hall_r - a->hall_r) * 256LL) * (int64_t)off) / (int64_t)dt);

    *bvr_active_out = (a->bvr_active && b->bvr_active) ? 1u : 0u;
    *lvr_active_out = (a->lvr_active || b->lvr_active) ? 1u : 0u;
    return 1;
}

static int32_t clamp_s32(int64_t v)
{
    if (v >  2147483647LL) return  2147483647;
    if (v < -2147483647LL) return -2147483647;
    return (int32_t)v;
}

int z8_gf_ibis_eval_rate_q16(const Z8GfIbisWindow *win,
                             uint64_t ts_us,
                             uint32_t focal_mm_x1000,
                             const Z8GyroIbisCalib *calib,
                             int allow_lvr,
                             int32_t out_rate_q16[3])
{
    Z8GyroIbisCalib c;
    int64_t tq_signed;
    uint64_t tq, t_lo, t_hi, half_us;
    int32_t h_lo[3], h_hi[3];
    uint8_t bvr_lo = 0u, lvr_lo = 0u, bvr_hi = 0u, lvr_hi = 0u;
    int64_t dt_us, den_xy;
    int64_t dhx_q8, dhy_q8, dhr_q8;

    out_rate_q16[0] = 0;
    out_rate_q16[1] = 0;
    out_rate_q16[2] = 0;

    if (!win || win->count < 2u || focal_mm_x1000 < 5000u) return 0;
    c = calib ? *calib : z8_gyro_ibis_default_calib();

    tq_signed = (int64_t)ts_us + (int64_t)c.phase_us;
    if (tq_signed < 0) return 0;
    tq = (uint64_t)tq_signed;

    half_us = (uint64_t)(c.diff_half_ms ? c.diff_half_ms : 5u) * 1000u;
    if (half_us < 1500u) half_us = 1500u;
    if (half_us > 15000u) half_us = 15000u;

    /* Clamp differentiation stencil inside available window boundaries */
    {
        uint64_t w_start = win_at(win, 0u)->ts_us;
        uint64_t w_end   = win_at(win, win->count - 1u)->ts_us;
        if (tq < w_start || tq > w_end) return 0;
        t_lo = (tq > w_start + half_us) ? (tq - half_us) : w_start;
        t_hi = (tq + half_us < w_end)   ? (tq + half_us) : w_end;
        if (t_hi <= t_lo + 500u) return 0;
    }

    if (!ibis_interp_q8(win, t_lo, h_lo, &bvr_lo, &lvr_lo)) return 0;
    if (!ibis_interp_q8(win, t_hi, h_hi, &bvr_hi, &lvr_hi)) return 0;

    if (!bvr_lo || !bvr_hi) return 0;
    if ((lvr_lo || lvr_hi) && !allow_lvr) return -1;

    dt_us  = (int64_t)(t_hi - t_lo);
    dhx_q8 = (int64_t)h_hi[0] - (int64_t)h_lo[0];
    dhy_q8 = (int64_t)h_hi[1] - (int64_t)h_lo[1];
    dhr_q8 = (int64_t)h_hi[2] - (int64_t)h_lo[2];

    /* Linear X/Y: dh_q8 is in Q8 LSB -> divide numerator by 256 (>> 8) after scale:
     *   num_x = ((dhx_q8 * scale_xy_q16) >> 8) * IBIS_K_XY_NUM
     *   den_xy = dt_us * focal_mm_x1000
     * Check max magnitude: dhx_q8 <= 65536*256 = 1.67e7; * 131072 >> 8 = 8.5e9;
     *   Wait: 8.5e9 * 3.58e6 = 3.0e16 < INT64_MAX (9.22e18). Zero overflow! */
    den_xy = dt_us * (int64_t)focal_mm_x1000;
    if (den_xy > 0) {
        int64_t sx_q0 = (dhx_q8 * (int64_t)c.scale_xy_q16) / 256LL;
        int64_t sy_q0 = (dhy_q8 * (int64_t)c.scale_xy_q16) / 256LL;
        int64_t wx_q16 = (sx_q0 * IBIS_K_XY_NUM) / den_xy;
        int64_t wy_q16 = (sy_q0 * IBIS_K_XY_NUM) / den_xy;
        out_rate_q16[0] = clamp_s32(wx_q16 * (int64_t)(c.sign_x >= 0 ? 1 : -1));
        out_rate_q16[1] = clamp_s32(wy_q16 * (int64_t)(c.sign_y >= 0 ? 1 : -1));
    }

    /* Roll axis:
     *   w_roll_q16 = (dhr_q8 * roll_udeg_per_lsb * 256) / dt_us
     *   (since dhr_q8 * 65536 / 256 == dhr_q8 * 256). */
    if (c.roll_udeg_per_lsb > 0u && dt_us > 0) {
        int64_t wr_q16 = (dhr_q8 * (int64_t)c.roll_udeg_per_lsb * 256LL) / dt_us;
        out_rate_q16[2] = clamp_s32(wr_q16 * (int64_t)(c.sign_r >= 0 ? 1 : -1));
    }

    return 1;
}
