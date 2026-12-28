/* SPDX-License-Identifier: GPL-3.0-only
 * Pure-EL1 Phase 1 + Phase 2 Capture Engine (ICM-42605 200 Hz FIFO + TM/HDMAC0_5
 * readout tracker + VrCtx metadata ring + BodyVR 5-point IBIS Hall tap +
 * 24 KiB buffered ~GY streaming writer).
 *
 * All large buffers are allocated lazily from the 11 MiB General pool (pool=0)
 * or supplied statically by a host harness; zero allocations from Heap pool=1.
 */
#ifndef Z8_GYRO_STREAM_H
#define Z8_GYRO_STREAM_H

#include <stdint.h>
#include "z8_gyroflow_abi.h"
#include "z8_gyro_platform.h"
#include "z8_gyro_ols.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ICM-42605 Bank 0 register addresses */
#define Z8_ICM_REG_FIFO_CONFIG      0x16u /* 0x40 = Stream-to-FIFO mode           */
#define Z8_ICM_REG_FIFO_COUNTH      0x2Eu /* 2 B big-endian byte count            */
#define Z8_ICM_REG_FIFO_DATA        0x30u /* FIFO burst read port                 */
#define Z8_ICM_REG_SIGNAL_RESET     0x4Bu /* 0x02 = FIFO flush                    */
#define Z8_ICM_REG_PWR_MGMT0        0x4Eu /* 0x0F = Gyro LN + Accel LN            */
#define Z8_ICM_REG_GYRO_CONFIG0     0x4Fu /* 0x47 = +-500 dps (FS=2), 200 Hz (7)  */
#define Z8_ICM_REG_FIFO_CONFIG1     0x5Fu /* 0x02 = Gyro-only 8 B FIFO packets    */

/* Ring capacities (all powers of two for lock-free SPSC masking) */
#define Z8_GF_IMU_RING_CAP          2048u /* 2048 x 32 B = 64 KiB (~10.2 s @200Hz)*/
#define Z8_GF_META_RING_CAP         1024u /* 1024 x 32 B = 32 KiB (~17 s @60fps)  */
#define Z8_GF_IBIS_RING_CAP         2048u /* 2048 x 32 B = 64 KiB (~6.8 s @300Hz) */
#define Z8_GF_PRE_ROLL_IMU          1024u /* Max pre-roll ICM samples written     */
#define Z8_GF_PRE_ROLL_META         768u  /* Max pre-roll meta records written    */
#define Z8_GF_PRE_ROLL_IBIS         1024u /* Max pre-roll IBIS sub-samples        */
#define Z8_GF_STAGE_CAP             24576u/* 24 KiB ~GY write staging buffer      */
#define Z8_GF_I2C_TMP_CAP           2048u /* 2 KiB ICM FIFO drain scratch         */
#define Z8_GF_I2C_CHUNK             16u   /* Max 16 B (2 pkts) per Z8 I2C burst   */

/* Hardware TM - HDMAC0_5 rolling-shutter readout tracker state */
typedef struct {
    uint64_t last_hdmac_ticks;
    uint64_t last_tm_ticks;
    uint32_t readout_us;          /* Low-passed hardware readout span (us) */
    uint32_t pending_jump_us;     /* Mode-change confirmation (2-in-a-row) */
    uint32_t jump_streak;
    uint32_t n_tm;
    uint32_t n_echo_ignored;      /* Second TM echo within 3 ms suppressed */
    uint32_t n_rejected;
} Z8GfReadoutTracker;

/* Clip completion handoff record (latched at rec_stop for background embedder) */
typedef struct {
    uint32_t ready;               /* 1 when a newly closed clip awaits embed */
    uint32_t open_mseq;           /* VrCtx meta_seq snapshot at MOV open     */
    uint64_t open_us;             /* Monotonic timestamp at MOV open         */
    uint64_t stop_us;             /* Monotonic timestamp at rec_stop         */
    uint32_t gy_records;          /* Total 32 B records flushed to ~GY       */
    uint32_t gy_imu_count;        /* Type 1 samples in ~GY                   */
    uint32_t gy_meta_count;       /* Type 2 metas in ~GY                     */
    uint32_t gy_ibis_count;       /* Type 3 IBIS samples in ~GY              */
    uint8_t  bvr_seen_active;     /* 1 if IBIS was active during clip        */
    uint8_t  lvr_seen_active;     /* 1 if lens optical VR was active         */
    uint8_t  is_nev;              /* 1 if clip path ends with .NEV/.nev      */
    uint8_t  pad;
    char     clip_base[64];       /* Canonical "<drive>:\<dir>\<stem>"       */
    char     clip_ext[8];         /* Original extension (".MOV", ".NEV",...) */
} Z8GfPendingClip;

/* Main EL1 capture runtime (allocated or statically anchored) */
typedef struct {
    uint32_t               magic;
    uint32_t               config_flags;
    uint32_t               status_flags;
    const Z8GfPlatformOps *ops;
    Z8GyroIbisCalib        ibis_calib;

    /* Lazily allocated buffers from General pool (pool=0) */
    Z8GyImuRecord         *imu_ring;
    Z8GyMetaRecord        *meta_ring;
    Z8GyIbisRecord        *ibis_ring;
    uint8_t               *stage_buf;
    uint8_t               *i2c_tmp;

    /* Lock-free SPSC ring indices (atomic release/acquire) */
    uint32_t               imu_prod;
    uint32_t               imu_cons;
    uint32_t               meta_prod;
    uint32_t               meta_cons;
    uint32_t               ibis_prod;
    uint32_t               ibis_cons;

    /* ICM-42605 driver state */
    uint8_t                icm_armed;
    uint8_t                stock_pwr_saved;
    uint8_t                stock_pwr_val;
    uint8_t                pad0;
    uint32_t               setup_check_tick;
    uint64_t               backoff_until_us;
    uint32_t               icm_overflows;
    uint32_t               icm_desyncs;
    uint32_t               icm_i2c_errs;
    int16_t                last_accel[3];
    Z8GfOlsState           ols;

    /* Readout tracker (updated in IRQ context for INTID 186 / 311 only) */
    Z8GfReadoutTracker     readout;

    /* BodyVR real inter-packet period tracking (avoids stale 5 ms dt_ms reg) */
    uint64_t               last_bvr_pkt_us;

    /* Lock-free async start/stop handoff (movie task -> single VFS worker) */
    uint32_t               start_gen;
    uint32_t               seen_start_gen;
    uint32_t               stop_gen;
    uint32_t               seen_stop_gen;
    uint32_t               stream_open_pending;
    uint32_t               io_lock;
    uint64_t               stop_req_us;

    /* Active recording / ~GY streaming file state (solely owned by VFS thread) */
    uint32_t               rec_active;
    int32_t                gy_fd;
    uint32_t               stage_used;
    uint32_t               gy_writes;
    uint32_t               gy_write_errs;
    uint32_t               clip_imu_written;
    uint32_t               clip_meta_written;
    uint32_t               clip_ibis_written;
    uint8_t                clip_bvr_active;
    uint8_t                clip_lvr_active;
    uint8_t                clip_is_nev;
    uint8_t                pad1;
    uint64_t               open_us;
    uint32_t               open_mseq;
    uint32_t               open_count;
    char                   clip_base[64];
    char                   clip_ext[8];

    /* Latched handoff for post-record embedder */
    Z8GfPendingClip        pending;

    /* Telemetry counters */
    int32_t                last_err;
    uint32_t               clips_embedded_ok;
    uint32_t               clips_gcsv_ok;
    uint32_t               clips_failed;
} Z8GfStreamCtx;

/* Lifecycle */
int  z8_gf_stream_init(Z8GfStreamCtx *ctx,
                       const Z8GfPlatformOps *ops,
                       uint32_t config_flags);
int  z8_gf_stream_prealloc(Z8GfStreamCtx *ctx);
void z8_gf_stream_service(Z8GfStreamCtx *ctx);
void z8_gf_stream_set_flags(Z8GfStreamCtx *ctx, uint32_t config_flags);
void z8_gf_stream_set_ibis_calib(Z8GfStreamCtx *ctx, const Z8GyroIbisCalib *calib);
void z8_gf_stream_snapshot(const Z8GfStreamCtx *ctx, Z8GfTelemSnapshot *out);

/* Hook callbacks (invoked by z8_gyro_trampolines.S on EL1 or directly in host tests) */
void z8_gf_on_irq(Z8GfStreamCtx *ctx, uint32_t intid, uint64_t cntpct_ticks);
void z8_gf_on_vrctx_meta(Z8GfStreamCtx *ctx,
                         uint64_t frame_ts_us,
                         uint32_t exp_base,
                         uint32_t exp_tv);
void z8_gf_on_bvr_hall(Z8GfStreamCtx *ctx, const Z8GfBvrPacket *pkt);
void z8_gf_on_mov_open(Z8GfStreamCtx *ctx);
void z8_gf_on_rec_start(Z8GfStreamCtx *ctx);
void z8_gf_on_rec_stop(Z8GfStreamCtx *ctx);
void z8_gf_on_imu_tick(Z8GfStreamCtx *ctx, const int16_t stock_accel[3]);

/* Helper: canonicalize dual-card clip path ("A:\DCIM\100NCZ_8\DSC_0001.MOV")
 * into base ("A:\DCIM\100NCZ_8\DSC_0001") + ext (".MOV"). */
int z8_gf_split_clip_path(const char *full_path,
                          char *base_out, uint32_t base_cap,
                          char *ext_out, uint32_t ext_cap);

#ifdef __cplusplus
}
#endif

#endif /* Z8_GYRO_STREAM_H */
