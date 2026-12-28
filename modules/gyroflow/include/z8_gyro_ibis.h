/* SPDX-License-Identifier: GPL-3.0-only
 * Phase 2: Nikon Z8 BodyVR 5-Point Sub-Frame IBIS Hall Synergy Engine.
 *
 * Pure integer fixed-point implementation (-mgeneral-regs-only safe for EL1).
 *
 * Hardware facts verified by disassembly of official Nikon Z8 C 3.11:
 *   - BodyVR 0xD0 RX buffer (0x0A03B8B040) carries 5 chronological Hall
 *     sub-samples per axis in reverse packet order ([+0x1C..+0x14],
 *     [+0x34..+0x2C], [+0x4C..+0x44]), unpacked into 0x0A03B92810 by
 *     0x40EBD14C.
 *   - Linear Hall sensitivity verified from 0x40DB8010/0x40DB8070:
 *       pos_001um -= (hall * 100) >> 4  ==>  1 LSB = 1/16 um = 0.0625 um.
 *   - Active VR state: pkt[+0x0E] != 0 and axis control low nibble == 1
 *     (parked/VR-OFF has pkt[+0x0E] == 0 and low nibble == 2).
 *
 * Physics:
 *   When IBIS is active (and lens VR is inactive), sensor translation (dx, dy)
 *   compensates camera angular motion by:
 *       w_ibis_yaw   = sign_x * (180/pi) * (dx/dt) / f_mm   [deg/s]
 *       w_ibis_pitch = sign_y * (180/pi) * (dy/dt) / f_mm   [deg/s]
 *       w_ibis_roll  = sign_r * k_roll   * (dr/dt)          [deg/s]
 *   Subtracting w_ibis(t) from the 200 Hz ICM-42605 body gyro w_body(t) yields
 *   the true residual optical-image angular velocity w_residual(t) seen by the
 *   sensor, enabling IBIS + Gyroflow synergy without over-compensation.
 */
#ifndef Z8_GYRO_IBIS_H
#define Z8_GYRO_IBIS_H

#include <stdint.h>
#include "z8_gyroflow_abi.h"
#include "z8_gyro_platform.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Fixed-point angular-rate representation: Q16 deg/s (1 deg/s = 65536). */
#define Z8_GF_DEG_S_Q16_ONE         65536

/* Sliding window capacity for IBIS Hall sub-samples during EL1 streaming embed.
 * At 60p x 5 = 300 Hz, 512 entries covers ~1.7 seconds of continuous IBIS motion. */
#define Z8_GF_IBIS_WIN_CAP          512u

typedef struct {
    uint64_t ts_us;
    int16_t  hall_x;
    int16_t  hall_y;
    int16_t  hall_r;
    uint8_t  bvr_active;
    uint8_t  lvr_active;
} Z8GfIbisPoint;

typedef struct {
    Z8GfIbisPoint pts[Z8_GF_IBIS_WIN_CAP];
    uint32_t      head;       /* Oldest valid slot index                */
    uint32_t      count;      /* Number of valid sorted entries         */
    uint32_t      bvr_on_cnt; /* Count of points with bvr_active != 0   */
    uint32_t      lvr_on_cnt; /* Count of points with lvr_active != 0   */
} Z8GfIbisWindow;

void z8_gf_ibis_win_init(Z8GfIbisWindow *win);
void z8_gf_ibis_win_push(Z8GfIbisWindow *win, const Z8GyIbisRecord *rec);
void z8_gf_ibis_win_prune_before(Z8GfIbisWindow *win, uint64_t min_ts_us);

/* Unpack raw 152-byte BodyVR 0xD0 packet + packet timestamp + dt_ms into
 * chronological Z8GfBvrPacket (reversing [+0x1C..+0x14] to [0..4] exactly as
 * C3.11 0x40EBD14C does). Returns 1 if packet looks valid, 0 otherwise. */
int z8_gf_bvr_unpack_d0_pkt(const uint8_t *pkt152,
                            uint32_t pkt_len,
                            uint64_t pkt_ts_us,
                            uint8_t dt_ms,
                            uint8_t lvr_active,
                            Z8GfBvrPacket *out);

/* Evaluate IBIS equivalent angular rate (Q16 deg/s, in Gyroflow XYZ frame:
 * [0]=yaw/X, [1]=pitch/Y, [2]=roll/Z) at query timestamp `ts_us`, given focal
 * length in milli-millimeters (`focal_um_mm = focal_mm * 1000`, e.g. 50000 for
 * 50.0 mm) and calibration `calib`.
 *
 * Returns:
 *   1 if IBIS is active at `ts_us` and valid derivative was computed;
 *   0 if IBIS is parked/inactive or out of window (out_q16 zeroed);
 *  -1 if lens VR (LVR) is active and `allow_lvr == 0` (out_q16 zeroed).
 */
int z8_gf_ibis_eval_rate_q16(const Z8GfIbisWindow *win,
                             uint64_t ts_us,
                             uint32_t focal_mm_x1000,
                             const Z8GyroIbisCalib *calib,
                             int allow_lvr,
                             int32_t out_rate_q16[3]);

#ifdef __cplusplus
}
#endif

#endif /* Z8_GYRO_IBIS_H */
