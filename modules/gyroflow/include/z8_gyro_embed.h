/* SPDX-License-Identifier: GPL-3.0-only
 * After a recording: add the data of the ~GY file to the movie, or write a .gcsv file for N-RAW.
 *
 *   1. Read the boxes and NCTG tags of the movie: size, frames, exposure, focal length, lens.
 *   2. Scan ~GY for the first frame (open_mseq + 3, otherwise open_us + 60 ms), the gyro bias
 *      (quietest half second) and whether the image sensor was stabilized.
 *   3. For each frame write 512 bytes of GyroflowProtobuf: exposure, readout, and the gyro and
 *      accelerometer samples. With stabilization, minus the movement of the sensor.
 *   4. Append a second moov with one gpmd track. The first moov does not change, so the camera
 *      plays the movie as before.
 *
 * It is a job in small steps. Between two steps no file is open, so the worker can do other
 * things, a new recording can start, and the card can be removed. The new part of the movie
 * is a `free` box that reaches to the end of the file until the last write turns it into an `mdat`
 * box. An interrupted job starts again from the beginning and writes over that part.
 *
 * On failure the part stays as a `free` box, a .z8a file tells why, and ~GY is never deleted.
 */
#ifndef Z8_GYRO_EMBED_H
#define Z8_GYRO_EMBED_H

#include <stdint.h>
#include "z8_gyroflow_abi.h"
#include "z8_gyro_platform.h"
#include "z8_gyro_stream.h"
#include "z8_gyro_ibis.h"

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
    uint64_t file_size;
    uint64_t orig_end;         /* Size without what an interrupted job left     */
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

/* Found by the scan of ~GY */
typedef struct {
    uint32_t anchor_ord;       /* Frame 0 is this frame metadata, from 1. 0: not found */
    uint32_t anchor_by_mseq;
    uint64_t best_ts;          /* Its time                                      */
    uint64_t best_dist;
    uint32_t exp_h0, exp_h1;   /* Exposure of the two frames before it          */
    uint32_t prev_e0, prev_e1;
    uint64_t prev_ts;
    uint32_t imu_total;
    uint32_t meta_total;
    uint32_t ibis_active;
    int32_t  bias_raw[3];
} Z8GfScan;

typedef struct {
    const Z8GfPlatformOps *ops;
    const Z8GyroIbisCalib *calib;
    const uint32_t *stop;      /* Not 0: return as soon as possible. May be NULL */
    Z8GfClip        clip;
    uint32_t        phase;
    uint32_t        want_mov, want_csv, csv_done;
    int             last_err;  /* Why a step returned Z8_GF_RETRY               */
    Z8GfEmbedResult res;
    Z8GfMovInfo     mov;
    Z8GfScan        scan;

    /* Buffers, 72 KiB together */
    uint8_t        *big;       /* 32 KiB: gyro samples for the bias, then output */
    uint8_t        *rbuf;
    Z8GyImuRecord  *imu_q;
    Z8GyMetaRecord *meta_q;
    Z8GfIbisWindow *ibis_win;

    /* ~GY */
    int32_t         gy_fd;     /* Open only within a step                       */
    uint32_t        eof;
    uint64_t        gy_off;
    uint32_t        rbuf_len, rbuf_off;
    uint32_t        with_meta;
    uint64_t        imu_min_ts, ibis_min_ts, prev_meta_ts;
    uint32_t        meta_ord;
    uint32_t        imu_head, imu_count, meta_head, meta_count;

    /* Output */
    uint64_t        out_base;  /* Where my part begins                          */
    uint64_t        out_done;  /* Bytes of it on the card                       */
    uint64_t        out_size;  /* The size that the file must have now          */
    uint32_t        big_used, big_sent;

    /* The next frame or line */
    uint32_t        frame;
    uint32_t        exp_h0, exp_h1, exp_from_file;
    uint32_t        have_lo_next;
    int64_t         samp_lo_next;
    uint64_t        last_line_ts;
} Z8GfJob;

#define Z8_GF_BUSY   1   /* Call z8_gf_job_step() again */
#define Z8_GF_RETRY  2   /* The same, but a file or memory was not available: wait a little */

/* Allocates the buffers. Z8_GF_ERR_ALLOC: nothing is allocated, try again later. */
int  z8_gf_job_begin(Z8GfJob *job, const Z8GfPlatformOps *ops, const Z8GfClip *clip,
                     const Z8GyroIbisCalib *calib, const uint32_t *stop);
/* Work for about budget_us. Z8_GF_BUSY, Z8_GF_RETRY, Z8_GF_OK at the end of the job, or an
 * error. After an error, either give this output up, or end the job and begin it again. */
int  z8_gf_job_step(Z8GfJob *job, uint32_t budget_us);
/* This output failed. Z8_GF_BUSY if there is another one to do, otherwise the error. */
int  z8_gf_job_give_up(Z8GfJob *job, int err);
/* Frees the buffers. The files stay valid at any time. */
void z8_gf_job_end(Z8GfJob *job);
int  z8_gf_job_active(const Z8GfJob *job);

/* Pure-integer IEEE-754 bit encoders (zero FP instructions, -mgeneral-regs-only) */
uint64_t z8_gf_i64_to_f64_bits(int64_t v);
uint64_t z8_gf_u64_to_f64_bits(uint64_t v);
uint32_t z8_gf_q32_to_f32_bits(uint64_t mag_q32, int neg);
uint32_t z8_gf_ratio_to_f32_bits(uint64_t num, uint64_t den, int neg);

#ifdef __cplusplus
}
#endif

#endif /* Z8_GYRO_EMBED_H */
