/* SPDX-License-Identifier: GPL-3.0-only
 * Pure-EL1 Synchronous Post-Record MOV Embedder & N-RAW .gcsv Sidecar Exporter.
 *
 * Replaces the legacy 20 KiB Fenestra EL0 async RPC state machine with a clean,
 * deterministic, single-pass/two-pass synchronous C11 function that runs in a
 * background EL1 I/O worker after recording closes:
 *
 *   1. Parses original MOV top-level boxes & NCTG tags (width, height, fps,
 *      nframes, timescale, first-frame exposure, focal length, lens name).
 *   2. Scans ~GY (type 1 IMU, type 2 VrCtx meta, type 3 BodyVR IBIS Hall) to
 *      locate frame-0 anchor (`open_mseq + 3`, fallback `open_us + 60 ms`),
 *      auto-estimate gyro zero bias from the quietest 0.5 s window, and verify
 *      exposure with k-2 lead correction + NCTG cross-check.
 *   3. For each video frame k = 0..nframes-1:
 *      - Computes exposure center with calibrated ANCHOR_C_US = 5400 us and
 *        hardware-tracked readout_us (fallback table if absent).
 *      - Maps ICM-42605 200 Hz 6-axis samples to Gyroflow deg/s & m/s^2.
 *      - If Phase 2 IBIS synergy is enabled & BVR was active (and LVR gated),
 *        subtracts focal-length-scaled IBIS Hall angular velocity w_ibis(t)
 *        from w_body(t) before encoding into 512 B GyroflowProtobuf!
 *   4. Appends 64-bit mdat (16 + N*512 B) + 2nd moov (~390 B, gpmd track) to
 *      MOV tail WITHOUT modifying original front moov or NCTG (in-camera
 *      playback remains 100% intact).
 *   5. Crash/failure safety:
 *      - Anti-duplicate check (detects existing GyroflowTelemetry trailer).
 *      - On any failure after writing to MOV, rewrites appended tail header as
 *        an exact-length 64-bit `free` box, writes 272 B `.z8a` diagnostic,
 *        and NEVER deletes `~GY`.
 *      - For N-RAW (`.NEV`) clips, exports a Gyroflow-native `.gcsv` sidecar
 *        without touching the `.NEV` file at all.
 */
#ifndef Z8_GYRO_EMBED_H
#define Z8_GYRO_EMBED_H

#include <stdint.h>
#include "z8_gyroflow_abi.h"
#include "z8_gyro_platform.h"
#include "z8_gyro_stream.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Calibrated constants (verified on real Nikon Z8 clips) */
#define Z8_GF_ANCHOR_C_US           5400   /* Gyroflow right-endpoint Ts/2 compensation */
#define Z8_GF_PROTO_SAMPLE_BYTES    512u   /* Fixed per-frame GyroflowProtobuf payload  */
#define Z8_GF_Q_GYRO_Q32            UINT32_C(65535998) /* 0.0152587886 deg/s per LSB    */
#define Z8_GF_Q_ACC_Q32             UINT32_C(2570756)  /* 0.0005985508 m/s^2 per LSB    */
#define Z8_GF_DEFAULT_FOCAL_X1000   54000u /* 54.0 mm fallback                          */
#define Z8_GF_FOCAL_CAL_NUM         108u   /* 1.08x NCTG focal calibration factor       */
#define Z8_GF_FOCAL_CAL_DEN         100u

/* Parsed video clip parameters from MOV front moov / NCTG */
typedef struct {
    uint32_t vw;               /* Video width (px)                              */
    uint32_t vh;               /* Video height (px)                             */
    uint32_t vid_ts;           /* Video track timescale                         */
    uint32_t vid_delta;        /* Frame duration in timescale units             */
    uint32_t nframes;          /* Total video frame count                       */
    uint32_t t_us;             /* Frame period in microseconds                  */
    uint32_t next_track_id;    /* mvhd next_track_id (>= 3)                     */
    uint32_t exp_us;           /* NCTG first-frame exposure (us, 0 if absent)   */
    uint32_t focal_mm_x1000;   /* Calibrated focal length in milli-mm           */
    uint64_t vid_dur;          /* Video track duration in timescale units       */
    uint64_t orig_end;         /* Clean original MOV EOF before any trailer     */
    int      already_embedded; /* 1 if GyroflowTelemetry 2nd moov already exists*/
    char     lens_name[64];    /* NCTG ASCII lens name (default "NIKKOR Z")     */
} Z8GfMovInfo;

/* Result summary returned by embedder / sidecar exporter */
typedef struct {
    int32_t  err;
    uint32_t nframes;
    uint32_t t_us;
    uint32_t imu_used;
    uint32_t ibis_applied_samples;
    uint32_t readout_us_f0;
    uint32_t exp_nctg_fallback;
    uint32_t anchor_by_mseq;
    uint32_t ibis_active;
    uint32_t lvr_gated;
    uint32_t skipped_duplicate;
    uint64_t orig_mov_size;
    uint64_t final_mov_size;
    int32_t  bias_raw[3];
} Z8GfEmbedResult;

/* Parse MOV header/moov/NCTG and detect existing GyroflowTelemetry trailer. */
int z8_gf_parse_mov_info(const Z8GfPlatformOps *ops,
                         const char *mov_path,
                         Z8GfMovInfo *info_out);

/* Synchronously embed ~GY telemetry into MOV tail (Phase 1 + optional Phase 2
 * IBIS synergy). Safe on failure: neuters partial tail with a 64-bit `free`
 * box and writes 272 B `.z8a` diagnostic. */
int z8_gf_embed_mov_sync(const Z8GfPlatformOps *ops,
                         const char *clip_base,
                         const char *clip_ext,
                         uint64_t open_us,
                         uint32_t open_mseq,
                         uint32_t config_flags,
                         const Z8GyroIbisCalib *ibis_calib,
                         Z8GfEmbedResult *res_out);

/* Export Gyroflow-native `.gcsv` sidecar from `~GY` (used automatically for
 * N-RAW `.NEV` clips or on-demand without modifying the video container). */
int z8_gf_export_gcsv_sync(const Z8GfPlatformOps *ops,
                           const char *clip_base,
                           uint64_t open_us,
                           uint32_t open_mseq,
                           uint32_t focal_mm_x1000,
                           uint32_t config_flags,
                           const Z8GyroIbisCalib *ibis_calib,
                           Z8GfEmbedResult *res_out);

/* Process pending clip latched by z8_gf_on_rec_stop() (called from background
 * CPU2 card I/O worker). Dispatches MOV embed vs NEV .gcsv automatically. */
int z8_gf_process_pending_clip(Z8GfStreamCtx *ctx, Z8GfEmbedResult *res_out);

/* Pure-integer IEEE-754 bit encoders (zero FP instructions, -mgeneral-regs-only) */
uint64_t z8_gf_i64_to_f64_bits(int64_t v);
uint64_t z8_gf_u64_to_f64_bits(uint64_t v);
uint32_t z8_gf_q32_to_f32_bits(uint64_t mag_q32, int neg);
uint32_t z8_gf_ratio_to_f32_bits(uint64_t num, uint64_t den, int neg);

#ifdef __cplusplus
}
#endif

#endif /* Z8_GYRO_EMBED_H */
