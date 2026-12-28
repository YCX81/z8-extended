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
#define Z8_GF_ABI_VERSION       UINT32_C(2)

/* Enable / feature flags (config_flags) */
#define Z8_GF_FLAG_ENABLE           (1u << 0)  /* Master module enable             */
#define Z8_GF_FLAG_IBIS_SYNERGY     (1u << 1)  /* Phase 2: subtract IBIS motion    */
#define Z8_GF_FLAG_DELETE_GY_ON_OK  (1u << 2)  /* Remove ~GY after clean MOV embed */
#define Z8_GF_FLAG_ALLOW_LVR        (1u << 3)  /* Allow IBIS synergy when LVR ON   */
#define Z8_GF_FLAG_NEV_SIDECAR_GCSV (1u << 4)  /* Export .gcsv sidecar for .NEV    */
#define Z8_GF_FLAG_KEEP_RAW_GY      (1u << 5)  /* Always keep ~GY even on success  */
#define Z8_GF_FLAG_ASYNC_WRITER     (1u << 6)  /* Single-worker VFS (~GY + embed)  */

/* Runtime telemetry / warning status bits (status_flags) */
#define Z8_GF_STAT_ICM_ARMED        (1u << 0)
#define Z8_GF_STAT_RECORDING        (1u << 1)
#define Z8_GF_STAT_EMBEDDING        (1u << 2)
#define Z8_GF_STAT_BVR_ACTIVE_LAST  (1u << 3)  /* BodyVR IBIS was ON during clip   */
#define Z8_GF_STAT_LVR_ACTIVE_LAST  (1u << 4)  /* Lens optical VR was ON           */
#define Z8_GF_STAT_IBIS_APPLIED     (1u << 5)  /* Phase 2 residual math applied    */
#define Z8_GF_STAT_NEV_GCSV_WRITTEN (1u << 6)  /* Sidecar .gcsv exported for .NEV  */
#define Z8_GF_STAT_ROLLBACK_FREE    (1u << 7)  /* Failed MOV tail safely neutered  */
#define Z8_GF_STAT_DUPLICATE_SKIP   (1u << 8)  /* Already-embedded clip skipped    */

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
#define Z8_GF_ERR_GCSV_WRITE       -30

/* ============================================================================
 * Official Nikon Z8 C 3.11 Stock ROM & DRAM Addresses (disassembly-verified)
 * ============================================================================ */
#define Z8_C311_MAIN_BASE_VA        UINT64_C(0x40160000)

/* Hook target sites & verified stock AArch64 opcodes */
#define Z8_C311_HOOK_IMU_TICK_VA    UINT64_C(0x40C8AC64)
#define Z8_C311_ORIG_IMU_TICK_INSN  UINT32_C(0x79C05351) /* ldrsh w17, [x26, #0x28] */

#define Z8_C311_HOOK_IRQ_VA         UINT64_C(0x40C00A54)
#define Z8_C311_ORIG_IRQ_INSN       UINT32_C(0xAA0003F3) /* mov x19, x0             */

#define Z8_C311_HOOK_VRCTX_META_VA  UINT64_C(0x40F795A0)
#define Z8_C311_ORIG_VRCTX_INSN     UINT32_C(0xF9063E68) /* str x8, [x19, #0xC78]   */

#define Z8_C311_HOOK_MOV_OPEN_VA    UINT64_C(0x40CF2968)
#define Z8_C311_ORIG_MOV_OPEN_INSN  UINT32_C(0xF9000268) /* str x8, [x19]           */

#define Z8_C311_HOOK_REC_START_VA   UINT64_C(0x40CE42D8)
#define Z8_C311_ORIG_REC_START_INSN UINT32_C(0xB900027F) /* str wzr, [x19]          */

#define Z8_C311_HOOK_REC_STOP_VA    UINT64_C(0x40CEEFE0)
#define Z8_C311_ORIG_REC_STOP_INSN  UINT32_C(0x2A1F03E0) /* mov w0, wzr             */

#define Z8_C311_HOOK_BVR_HALL_VA    UINT64_C(0x40EBD24C)
#define Z8_C311_ORIG_BVR_HALL_INSN  UINT32_C(0xD65F03C0) /* ret                     */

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
#define Z8_C311_FN_VFS_REMOVE       UINT64_C(0x402DDA4C)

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
#define Z8_C311_INTID_TM            311u

/* ============================================================================
 * ~GY Streaming Record Format (32 B fixed little-endian records, v2)
 *   type 1: ICM-42605 200 Hz 6-axis sample (backward compatible)
 *   type 2: VrCtx per-frame exposure + readout_us metadata (backward compatible)
 *   type 3: Phase 2 BodyVR 5-point sub-frame IBIS Hall sample (extensible)
 * ============================================================================ */
#define Z8_GY_REC_BYTES             32u
#define Z8_GY_TYPE_IMU_SAMPLE       1u
#define Z8_GY_TYPE_FRAME_META       2u
#define Z8_GY_TYPE_IBIS_HALL        3u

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

/* ============================================================================
 * NAND-Relocatable Hook Descriptor Table
 * ============================================================================ */
typedef struct {
    uint64_t    site_va;         /* Official C3.11 instruction VA to patch  */
    uint32_t    expected_opcode; /* Stock opcode checked before patching    */
    uint32_t    flags;           /* Bit 0: 1=branch (b), 0=call (bl)        */
    const char *name;            /* Human-readable hook identifier          */
    uintptr_t   target_fn;       /* Relocatable trampoline symbol address   */
} Z8GfHookDesc;

#define Z8_GF_HOOK_COUNT            7u
#define Z8_GF_HOOK_FLAG_BRANCH      (1u << 0)

extern const Z8GfHookDesc g_z8_gf_nand_hooks[Z8_GF_HOOK_COUNT];

/* Top-level runtime telemetry snapshot (read-only observable over USB/UI) */
typedef struct {
    uint32_t magic;              /* +0x00: Z8_GF_STATE_MAGIC ('GYR1')      */
    uint32_t abi_version;        /* +0x04: Z8_GF_ABI_VERSION               */
    uint32_t config_flags;       /* +0x08: Z8_GF_FLAG_*                    */
    uint32_t status_flags;       /* +0x0C: Z8_GF_STAT_*                    */
    int32_t  last_err;           /* +0x10: Z8_GF_OK or Z8_GF_ERR_*         */
    uint32_t clips_embedded_ok;  /* +0x14: successful MOV embeds           */
    uint32_t clips_gcsv_ok;      /* +0x18: successful NEV .gcsv sidecars   */
    uint32_t clips_failed;       /* +0x1C: failed embeds (free-box safe)   */
    uint32_t imu_samples_total;  /* +0x20: total ICM-42605 samples read    */
    uint32_t ibis_samples_total; /* +0x24: total BodyVR Hall sub-samples   */
    uint32_t last_readout_us;    /* +0x28: latest tracked TM-HDMAC0_5 span */
    uint32_t last_odr_us;        /* +0x2C: latest OLS-estimated ODR (us)   */
    uint32_t last_nframes;       /* +0x30: video frames in last clip       */
    uint32_t last_ibis_active;   /* +0x34: 1 if IBIS was active in clip    */
    uint64_t last_open_us;       /* +0x38: timestamp of last clip open     */
    char     last_clip_base[64]; /* +0x40: last clip path without ext      */
} Z8GfTelemSnapshot;

_Static_assert(sizeof(Z8GfTelemSnapshot) == 128u, "Z8GfTelemSnapshot must be 128 B");

/* Optional fixed boot-cleared DRAM layout (strictly inside free 0x0A1171D3C0..D7FF,
 * after BIRD_ANCHOR_VA @ D380..D38F and before CVT1 @ D800; zero .data/.bss in ROM). */
#define Z8_GF_DRAM_CTX_VA           UINT64_C(0x0A1171D3C0) /* 896 B -> D73F */
#define Z8_GF_DRAM_SNAP_VA          UINT64_C(0x0A1171D740) /* 128 B -> D7BF */
#define Z8_GF_DRAM_DIAG_VA          UINT64_C(0x0A1171D7C0) /*  64 B -> D7FF */

typedef struct {
    uint32_t magic;              /* +0x00: 'GFDG' (0x47444647)              */
    int32_t  last_embed_err;     /* +0x04: last embed return code           */
    uint32_t last_nframes;       /* +0x08: frames in last embedded clip     */
    uint32_t last_t_us;          /* +0x0C: frame period (us)                */
    uint32_t last_imu_used;      /* +0x10: IMU samples embedded             */
    uint32_t last_ibis_applied;  /* +0x14: IBIS-compensated samples         */
    uint32_t last_readout_us;    /* +0x18: frame-0 readout span (us)        */
    uint32_t last_flags;         /* +0x1C: bit0=mseq bit1=nctg_fb bit2=ibis bit3=lvr bit4=dup */
    uint64_t last_orig_mov_sz;   /* +0x20: original MOV bytes               */
    uint64_t last_final_mov_sz;  /* +0x28: post-embed MOV bytes             */
    uint32_t imu_ticks;          /* +0x30: total ICM task hook invocations  */
    uint32_t bvr_pkts;           /* +0x34: total BodyVR hook invocations    */
    uint32_t meta_cnt;           /* +0x38: total VrCtx hook invocations     */
    uint32_t worker_polls;       /* +0x3C: total CPU2 worker polls          */
} Z8GfLiveDiag;

_Static_assert(sizeof(Z8GfLiveDiag) == 64u, "Z8GfLiveDiag must be 64 B");

#ifdef __cplusplus
}
#endif

#endif /* Z8_GYROFLOW_ABI_H */
