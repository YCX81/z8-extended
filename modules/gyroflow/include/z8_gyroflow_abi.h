/* SPDX-License-Identifier: GPL-3.0-only
 * Nikon Z8 C3.11 Pure-EL1 Gyroflow Telemetry & IBIS Synergy Module ABI.
 *
 * Clean-room EL1 design with zero Fenestra/WLM dependency and zero Heap-pool
 * pressure (all large rings and I/O buffers allocate from the 11 MiB General
 * pool, pool=0, preventing CAPSVC 1.13 MiB Heap-pool starvation).
 *
 * Supports two integrated operating phases:
 *   Phase 1: ICM-42605 200 Hz 6-axis IMU capture (3-axis gyro + 3-axis accel)
 *            with 12-block residual OLS clock regression, TM/HDMAC0_5 hardware
 *            rolling-shutter readout tracking, VrCtx k-2 exposure sync, and
 *            tail-appended 64-bit mdat + 2nd moov (512 B GyroflowProtobuf),
 *            plus automatic .gcsv sidecar export for N-RAW (.NEV) clips.
 *   Phase 2: BodyVR 5-point sub-frame IBIS Hall sensor synergy (150..600 Hz,
 *            exact Q4 micrometer unit 0.0625 um/LSB verified from C3.11
 *            0x40DB8010/0x40DB8070 & 0x40EBD14C), computing focal-length-scaled
 *            w_residual(t) = w_body(t) - w_ibis(t) so users can keep IBIS ON
 *            to suppress shutter motion blur while Gyroflow smooths residual
 *            handheld shake and rail-saturation events.
 */
#ifndef Z8_GYROFLOW_ABI_H
#define Z8_GYROFLOW_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Magic identifiers */
#define Z8_GF_STATE_MAGIC       UINT32_C(0x31525947) /* 'GYR1' */
#define Z8_GF_DIAG_MAGIC        UINT64_C(0x0031444746385A47) /* "GZ8FGD1\0" */

/* Enable / feature flags (config_flags) */
#define Z8_GF_FLAG_ENABLE           (1u << 0)  /* Master module enable             */
#define Z8_GF_FLAG_IBIS_SYNERGY     (1u << 1)  /* Phase 2: subtract IBIS motion    */
#define Z8_GF_FLAG_ALLOW_LVR        (1u << 3)  /* Allow IBIS synergy when LVR ON   */

/* Error codes (0 = OK) */
#define Z8_GF_OK                    0
#define Z8_GF_ERR_DISABLED         -1
#define Z8_GF_ERR_BAD_ARG          -2
#define Z8_GF_ERR_ALLOC            -3
#define Z8_GF_ERR_GY_OPEN          -10
#define Z8_GF_ERR_GY_READ          -11
#define Z8_GF_ERR_GY_SHORT         -12
#define Z8_GF_ERR_GY_NO_ANCHOR     -13
#define Z8_GF_ERR_GY_SAMPLES_EOF   -14
#define Z8_GF_ERR_GY_FRAMES_EOF    -15
#define Z8_GF_ERR_MOV_OPEN         -20
#define Z8_GF_ERR_MOV_READ         -21
#define Z8_GF_ERR_MOV_PARSE        -22
#define Z8_GF_ERR_MOV_SEEK         -23
#define Z8_GF_ERR_MOV_WRITE        -24
#define Z8_GF_ERR_PROTO_OVERFLOW   -25
#define Z8_GF_ERR_MOV_CHANGED      -26  /* Not the size it had after the last write */
#define Z8_GF_ERR_GCSV_WRITE       -30

/* ============================================================================
 * Official Nikon Z8 C 3.11 Stock ROM & DRAM Addresses (disassembly-verified)
 * ============================================================================ */
/* Stock C3.11 callable services */
#define Z8_C311_FN_I2C_LOCK         UINT64_C(0x40CA5C90)
#define Z8_C311_FN_I2C_XFER         UINT64_C(0x40CA5E50)
#define Z8_C311_FN_I2C_UNLOCK       UINT64_C(0x40CA5D78)
#define Z8_C311_FN_STOCK_CLOCK      UINT64_C(0x40C7C778)
#define Z8_C311_FN_POOL_ALLOC       UINT64_C(0x40D2C408)
#define Z8_C311_FN_POOL_FREE        UINT64_C(0x40D2C448)
#define Z8_C311_FN_VFS_OPEN         UINT64_C(0x402DD4F8)
#define Z8_C311_FN_VFS_CLOSE        UINT64_C(0x402DD558)
#define Z8_C311_FN_VFS_READ         UINT64_C(0x402DD6C8)
#define Z8_C311_FN_VFS_WRITE        UINT64_C(0x402DD78C)
#define Z8_C311_FN_VFS_LSEEK64      UINT64_C(0x402DD8E8)
/* The camera's file index. Movie playback and USB take the size of a file from it */
#define Z8_C311_FN_DCF_GET_FILE     UINT64_C(0x4085A8E0) /* void *(uint32_t id), 0 if not there */
#define Z8_C311_FN_DCF_FILE_PATH    UINT64_C(0x4085BFE0) /* const char *(void *file) */
#define Z8_C311_FN_DCF_SET_SIZE     UINT64_C(0x4085C4BC) /* void (void *file, uint64_t size). Only while the camera still writes the file */
#define Z8_C311_FN_DCF_RELEASE      UINT64_C(0x4085AA7C) /* void (void *file) */
/* A finished file: one index per card, folders in it, a record per file number. As stock 0x4085E8BC does it */
#define Z8_C311_DCF_INDEXES         UINT64_C(0xA04822AF8) /* void *[2] */
#define Z8_C311_DCF_INDEX_LOCK      0x222138u
#define Z8_C311_FN_DCF_LOCK         UINT64_C(0x40875834) /* uint32_t (void *lock, int ms, int tries) */
#define Z8_C311_DCF_LOCK_OK         0x04320080u
#define Z8_C311_FN_DCF_UNLOCK       UINT64_C(0x408758B4) /* uint32_t (void *lock) */
#define Z8_C311_FN_DCF_FOLDER       UINT64_C(0x4085E91C) /* void *(void *index, uint32_t folder), 0 if not there */
#define Z8_C311_FN_DCF_RECORD       UINT64_C(0x4086C378) /* void *(void *folder, uint32_t id, void *copy) */
#define Z8_C311_DCF_RECORD_ID       0x00u /* uint32_t */
#define Z8_C311_DCF_RECORD_SIZE     0x18u /* uint64_t */

/* Stock C3.11 DRAM hardware globals */
#define Z8_C311_DRAM_ICM_HANDLE     UINT64_C(0x0A02E55FB0) /* uint32_t I2C handle          */
#define Z8_C311_DRAM_ICM_TYPE_FLAG  UINT64_C(0x0A02E55FC0) /* uint8_t !=0 => ICM-42605 0x68*/
#define Z8_C311_DRAM_ICM_CTX        UINT64_C(0x0A02E560C8) /* +0x28 accel[3], +0x1B8 cfgp  */
#define Z8_C311_DRAM_MSG_PATH       UINT64_C(0x0A031944B8) /* Active clip path string      */
#define Z8_C311_DRAM_REC_STATE      UINT64_C(0x0A03BC1ED8) /* Recording state word         */
#define Z8_C311_DRAM_MOVIE_STATE    UINT64_C(0x0A03BC2B80) /* Movie mode state word        */
#define Z8_C311_DRAM_FOCAL_NUM      UINT64_C(0x0A0460B9C4) /* uint32_t live focal num      */
#define Z8_C311_DRAM_FOCAL_DEN      UINT64_C(0x0A0460B9C8) /* uint32_t live focal den      */
#define Z8_C311_DRAM_BVR_PKT_RX     UINT64_C(0x0A03B8B040) /* BodyVR 0xD0 152 B RX buffer  */
#define Z8_C311_DRAM_BVR_HALL_RING  UINT64_C(0x0A03B92810) /* 8-slot x 5-pt IBIS Hall ring */
#define Z8_C311_DRAM_BVR_HALL_IDX   UINT64_C(0x0A03B92A38) /* uint8_t write_idx (0..7)     */
#define Z8_C311_DRAM_BVR_MODE_WORD  UINT64_C(0x0A03B9156C) /* uint32_t BodyVR status       */

/* Hardware interrupt IDs for sensor rolling-shutter readout tracking */
#define Z8_C311_INTID_HDMAC0_5      186u
#define Z8_C311_INTID_TM            311u /* Tone mapper. Only some tone settings use it */
#define Z8_C311_INTID_RDMA_1        115u /* Once a frame in every movie format measured */

/* ============================================================================
 * ~GY Streaming Record Format (32 B fixed little-endian records, v2)
 *   type 1: ICM-42605 200 Hz 6-axis sample (backward compatible)
 *   type 2: VrCtx per-frame exposure + readout_us metadata (backward compatible)
 *   type 3: Phase 2 BodyVR 5-point sub-frame IBIS Hall sample (extensible)
 *   type 4: the clip, first record of the file. An interrupted job needs it
 * ============================================================================ */
#define Z8_GY_REC_BYTES             32u
#define Z8_GY_TYPE_IMU_SAMPLE       1u
#define Z8_GY_TYPE_FRAME_META       2u
#define Z8_GY_TYPE_IBIS_HALL        3u
#define Z8_GY_TYPE_CLIP             4u

typedef struct {
    uint32_t type;          /* +0x00: Z8_GY_TYPE_IMU_SAMPLE (1)                    */
    uint32_t seq;           /* +0x04: monotonic sample index                       */
    uint64_t ts_us;         /* +0x08: OLS-regressed monotonic timestamp (us)       */
    int16_t  gyro_raw[3];   /* +0x10: ICM-42605 gyro X,Y,Z (raw i16, +-500 dps)    */
    int16_t  accel_raw[3];  /* +0x16: ICM-42605 accel X,Y,Z (raw i16, +-2g)        */
    uint16_t focal_num;     /* +0x1C: live focal length numerator (0 if unknown)   */
    uint16_t focal_den;     /* +0x1E: live focal length denominator                */
} Z8GyImuRecord;

typedef struct {
    uint32_t type;          /* +0x00: Z8_GY_TYPE_FRAME_META (2)                    */
    uint32_t mseq;          /* +0x04: monotonic VrCtx metadata sequence            */
    uint64_t frame_ts_us;   /* +0x08: VrCtx+0xC78 frame timestamp (us)             */
    uint32_t exp_base;      /* +0x10: VrCtx+0x1BCC exposure base (low 16-bit)      */
    uint32_t exp_tv;        /* +0x14: VrCtx+0x1BD0 exposure TV value               */
    uint32_t readout_us;    /* +0x18: low-passed TM - HDMAC0_5 readout span (us)   */
    uint32_t rec_flags;     /* +0x1C: packed rec/movie flags                       */
} Z8GyMetaRecord;

typedef struct {
    uint32_t type;          /* +0x00: Z8_GY_TYPE_IBIS_HALL (3)                     */
    uint32_t ibis_seq;      /* +0x04: monotonic sub-sample sequence (5/packet)     */
    uint64_t ts_us;         /* +0x08: chronological sub-sample timestamp (us)      */
    int16_t  hall_x;        /* +0x10: IBIS X displacement (Q4 um = 0.0625 um/LSB)  */
    int16_t  hall_y;        /* +0x12: IBIS Y displacement (Q4 um = 0.0625 um/LSB)  */
    int16_t  hall_r;        /* +0x14: IBIS Roll Hall displacement (raw LSB)        */
    int16_t  bvr_gyro_yaw;  /* +0x16: BodyVR packet +0x22 gyro yaw cross-check     */
    uint8_t  bvr_active;    /* +0x18: 1 = BodyVR IBIS servo active, 0 = parked/OFF */
    uint8_t  lvr_active;    /* +0x19: 1 = Lens optical VR active, 0 = OFF/none     */
    uint8_t  sub_idx;       /* +0x1A: chronological sub-sample index 0..4          */
    uint8_t  dt_ms;         /* +0x1B: BodyVR packet interval (ms)                  */
    int16_t  bvr_gyro_pitch;/* +0x1C: BodyVR packet +0x3A gyro pitch cross-check   */
    int16_t  bvr_gyro_roll; /* +0x1E: BodyVR packet +0x52 gyro roll cross-check    */
} Z8GyIbisRecord;

typedef struct {
    uint32_t type;          /* +0x00: Z8_GY_TYPE_CLIP (4)                          */
    uint32_t open_mseq;     /* +0x04: frame metadata before the movie file opened  */
    uint64_t open_us;       /* +0x08: time when the movie file opened (us)         */
    uint32_t config_flags;  /* +0x10: Z8_GF_FLAG_* at that time                    */
    uint32_t reserved[3];
} Z8GyClipRecord;

_Static_assert(sizeof(Z8GyClipRecord) == Z8_GY_REC_BYTES, "Z8GyClipRecord must be 32 B");
_Static_assert(sizeof(Z8GyImuRecord) == Z8_GY_REC_BYTES, "Z8GyImuRecord must be 32 B");
_Static_assert(sizeof(Z8GyMetaRecord) == Z8_GY_REC_BYTES, "Z8GyMetaRecord must be 32 B");
_Static_assert(sizeof(Z8GyIbisRecord) == Z8_GY_REC_BYTES, "Z8GyIbisRecord must be 32 B");

/* ============================================================================
 * Failure Diagnostic File (.z8a, 272 B)
 * ============================================================================ */
typedef struct {
    uint64_t magic;         /* Z8_GF_DIAG_MAGIC */
    uint64_t fields[33];    /* err, nframes, T_us, open_us, open_mseq, ibis_cnt, ... */
} Z8GfDiagFile;

_Static_assert(sizeof(Z8GfDiagFile) == 272u, "Z8GfDiagFile must be 272 B");

/* ============================================================================
 * Phase 2 IBIS Calibration Parameters (all integer / fixed-point, EL1-safe)
 * ============================================================================ */
typedef struct {
    /* Linear Hall unit: 0.0625 um/LSB (exact from C3.11 0x40DB8010/0x40DB8070).
     * scale_xy_q16 multiplies the base 0.0625 um/LSB (65536 = 1.000x). */
    uint32_t scale_xy_q16;
    /* Roll Hall sensitivity in micro-degrees per LSB (default 61 udeg/LSB,
     * i.e. ~2.0 deg over full +-32768 int16 range; 0 disables roll term). */
    uint32_t roll_udeg_per_lsb;
    /* Phase shift applied when sampling IBIS velocity at t_gyro:
     * t_ibis_query = t_gyro + phase_us (signed microseconds). */
    int32_t  phase_us;
    /* Axis polarity signs (+1 or -1) mapping IBIS (X, Y, Roll) velocity onto
     * Gyroflow (Yaw/X, Pitch/Y, Roll/Z) angular-rate subtraction. */
    int8_t   sign_x;
    int8_t   sign_y;
    int8_t   sign_r;
    /* Minimum half-window for central-difference derivative (in microseconds,
     * default 5000 us = +-5 ms -> 10 ms span, keeping quantization noise
     * < 0.008 deg/s at 50 mm). */
    uint8_t  diff_half_ms;
} Z8GyroIbisCalib;

/* Default Z8 C3.11 calibration helper */
static inline Z8GyroIbisCalib z8_gyro_ibis_default_calib(void) {
    Z8GyroIbisCalib c;
    c.scale_xy_q16      = 65536u; /* 1.0x exact 0.0625 um/LSB (Q4 um) */
    c.roll_udeg_per_lsb = 61u;    /* ~2.0 deg / 32768 LSB             */
    c.phase_us          = 0;
    c.sign_x            = 1;
    c.sign_y            = 1;
    c.sign_r            = 1;
    c.diff_half_ms      = 5u;     /* +-5 ms central difference        */
    return c;
}

#ifdef __cplusplus
}
#endif

#endif /* Z8_GYROFLOW_ABI_H */
