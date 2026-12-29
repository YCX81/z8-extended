/* SPDX-License-Identifier: GPL-3.0-only
 * Pure-EL1 Phase 1 + Phase 2 Capture Engine (ICM-42605 200 Hz FIFO + TM/HDMAC0_5
 * readout tracker + VrCtx metadata ring + BodyVR 5-point IBIS Hall tap +
 * 24 KiB buffered ~GY streaming writer).
 *
 * The buffers come from the 11 MiB General pool (pool=0), never from the Heap pool.
 * They exist only while the feature is on.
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

/* Rolling-shutter readout tracker: from HDMAC0_5 to the first TM, or to RDMA_1 while there is no TM */
typedef struct {
    uint64_t last_hdmac_ticks;
    uint64_t last_tm_ticks;
    uint32_t readout_us;          /* Low-passed hardware readout span (us) */
    uint32_t pending_jump_us;     /* Mode-change confirmation (2-in-a-row) */
    uint32_t jump_streak;
    uint32_t n_tm;
    uint32_t n_echo_ignored;      /* Second TM echo within 3 ms suppressed */
    uint32_t n_rejected;
    uint64_t last_rdma_ticks;
} Z8GfReadoutTracker;

/* A recorded clip whose data is not in the movie yet */
#define Z8_GF_QUEUE_CAP             16u
typedef struct {
    uint64_t open_us;             /* When the movie file opened. 0: see the ~GY file */
    uint64_t stop_us;             /* When the recording ended. 0: before this start  */
    uint32_t open_mseq;           /* Frame metadata before the movie file opened     */
    uint32_t flags;               /* Z8_GF_FLAG_* when the recording began           */
    uint32_t parked;              /* Its card is not in the camera                   */
    char     base[64];            /* "<drive>:\\<dir>\\<stem>"                       */
    char     ext[8];              /* ".MOV", ".MP4", ".NEV"                          */
} Z8GfClip;

/* Main EL1 capture runtime (allocated or statically anchored) */
typedef struct {
    uint32_t               magic;
    uint32_t               config_flags;
    const Z8GfPlatformOps *ops;
    Z8GyroIbisCalib        ibis_calib;

    /* Lazily allocated buffers from General pool (pool=0) */
    Z8GyImuRecord         *imu_ring;
    Z8GyMetaRecord        *meta_ring;
    Z8GyIbisRecord        *ibis_ring;
    uint8_t               *stage_buf;
    uint8_t               *i2c_tmp;
    uint32_t               users;          /* Hooks that use the buffers now */

    /* Lock-free SPSC ring indices (atomic release/acquire) */
    uint32_t               imu_prod;
    uint32_t               imu_cons;
    uint32_t               meta_prod;
    uint32_t               meta_cons;
    uint32_t               ibis_prod;
    uint32_t               ibis_cons;

    /* ICM-42605 driver state */
    uint8_t                icm_armed;
    uint8_t                stock_saved;
    uint8_t                stock_pwr, stock_gyro, stock_fifo, stock_fifo1;
    uint32_t               setup_check_tick;
    uint64_t               backoff_until_us;
    uint32_t               icm_overflows;
    uint32_t               icm_desyncs;
    uint32_t               icm_i2c_errs;
    int16_t                last_accel[3];
    Z8GfOlsState           ols;

    /* Readout tracker (updated in IRQ context for INTID 186 / 311 / 115 only) */
    Z8GfReadoutTracker     readout;

    /* BodyVR real inter-packet period tracking (avoids stale 5 ms dt_ms reg) */
    uint64_t               last_bvr_pkt_us;

    /* Start and stop of recordings, from the movie task to the worker. A recording runs
     * while start_gen != stop_gen. */
    uint32_t               start_gen;
    uint32_t               seen_start_gen;
    uint32_t               stop_gen;
    uint32_t               stream_open_pending;
    uint64_t               stop_req_us;

    /* Active recording / ~GY streaming file state (solely owned by VFS thread) */
    uint32_t               rec_active;
    uint32_t               mov_opened;     /* Since the last recording began */
    int32_t                gy_fd;
    uint32_t               stage_used;
    uint32_t               gy_writes;
    uint32_t               gy_write_errs;
    uint64_t               open_us;
    uint32_t               open_mseq;
    Z8GfClip               clip;           /* Being recorded */
    char                   last_base[64];  /* The one before */

    /* Clips for z8_gyro_jobs.c, the first one is in work. Worker only */
    Z8GfClip               queue[Z8_GF_QUEUE_CAP];
    uint32_t               queued;
    uint32_t               queue_lost;

    int32_t                last_err;
    uint32_t               clips_embedded_ok;
    uint32_t               clips_gcsv_ok;
    uint32_t               clips_failed;
} Z8GfStreamCtx;

/* Lifecycle. The worker calls all of these except set_flags, which any task may call. */
int  z8_gf_stream_init(Z8GfStreamCtx *ctx,
                       const Z8GfPlatformOps *ops,
                       uint32_t config_flags);
int  z8_gf_stream_prealloc(Z8GfStreamCtx *ctx);
void z8_gf_stream_service(Z8GfStreamCtx *ctx);
void z8_gf_stream_set_flags(Z8GfStreamCtx *ctx, uint32_t config_flags);
/* Free the buffers. Returns 0 while the feature is on or a hook still uses them. */
int  z8_gf_stream_release(Z8GfStreamCtx *ctx);
/* Neither a recording nor an open ~GY file */
int  z8_gf_stream_idle(const Z8GfStreamCtx *ctx);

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
