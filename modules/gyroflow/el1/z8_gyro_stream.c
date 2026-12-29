/* SPDX-License-Identifier: GPL-3.0-only
 * Pure-EL1 Phase 1 + Phase 2 Capture Engine:
 *   - Direct C3.11 ICM-42605 200 Hz FIFO driver (zero Fenestra blob0)
 *   - Hardware TM (INTID 311) - HDMAC0_5 (INTID 186) readout_us tracker
 *   - VrCtx per-frame exposure/timestamp ring
 *   - Phase 2 BodyVR 5-point sub-frame IBIS Hall ring tap
 *   - 24 KiB buffered ~GY streaming writer (General pool=0 only)
 *
 * Compiles cleanly with -mgeneral-regs-only (zero FP/NEON instructions).
 */
#include "z8_gyro_stream.h"
#include "z8_gyro_ibis.h"
#include <stddef.h>

#define GF_READOUT_MIN_US       2000u
#define GF_READOUT_MAX_US       18000u
#define GF_TM_ECHO_GUARD_US     3000u   /* Suppress 2nd TM echo in non-oversampled modes */
#define GF_TM_GONE_US           250000u /* Without a TM for so long, use RDMA_1 */
#define GF_SETUP_CHECK_TICKS    50u     /* Verify ICM registers every ~0.5 s */
#define GF_I2C_BACKOFF_US       250000u /* 250 ms retry backoff on I2C fault */
#define GF_CNTPCT_MHZ           24u     /* Nikon Z8 generic timer = 24 MHz */

static void gf_memcpy(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    uint32_t i;
    for (i = 0u; i < n; ++i) d[i] = s[i];
}

static void gf_memset(void *dst, uint8_t v, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    uint32_t i;
    for (i = 0u; i < n; ++i) d[i] = v;
}

static uint32_t gf_strlen(const char *s)
{
    uint32_t n = 0u;
    if (!s) return 0u;
    while (s[n] != '\0') n++;
    return n;
}

int z8_gf_split_clip_path(const char *full_path,
                          char *base_out, uint32_t base_cap,
                          char *ext_out, uint32_t ext_cap)
{
    uint32_t len, dot, i;
    if (!full_path || !base_out || base_cap < 8u || !ext_out || ext_cap < 6u) return 0;

    len = gf_strlen(full_path);
    if (len < 5u) return 0;

    /* Locate last '.' after last path separator ('\\' or '/') */
    dot = len;
    for (i = len; i > 0u; --i) {
        char c = full_path[i - 1u];
        if (c == '\\' || c == '/') break;
        if (c == '.') {
            dot = i - 1u;
            break;
        }
    }
    if (dot == len || dot == 0u || dot >= base_cap) return 0;
    if ((len - dot) >= ext_cap) return 0;

    for (i = 0u; i < dot; ++i) base_out[i] = full_path[i];
    base_out[dot] = '\0';
    for (i = 0u; i < (len - dot); ++i) ext_out[i] = full_path[dot + i];
    ext_out[len - dot] = '\0';
    return 1;
}

static int gf_build_gy_path(const char *base, char *out, uint32_t cap)
{
    uint32_t n = gf_strlen(base);
    uint32_t i;
    if (n == 0u || n + 5u > cap) return 0;
    for (i = 0u; i < n; ++i) out[i] = base[i];
    out[n + 0u] = '.';
    out[n + 1u] = '~';
    out[n + 2u] = 'G';
    out[n + 3u] = 'Y';
    out[n + 4u] = '\0';
    return 1;
}

/* A hook uses the buffers only between these two. z8_gf_stream_release() frees them after
 * the flag is clear and the count is zero. */
static int gf_enter(Z8GfStreamCtx *ctx)
{
    __atomic_fetch_add(&ctx->users, 1u, __ATOMIC_SEQ_CST);
    if ((__atomic_load_n(&ctx->config_flags, __ATOMIC_SEQ_CST) & Z8_GF_FLAG_ENABLE) != 0u) return 1;
    __atomic_fetch_sub(&ctx->users, 1u, __ATOMIC_SEQ_CST);
    return 0;
}

static void gf_leave(Z8GfStreamCtx *ctx)
{
    __atomic_fetch_sub(&ctx->users, 1u, __ATOMIC_SEQ_CST);
}

static void gf_free(Z8GfStreamCtx *ctx, void *p)
{
    if (p) ctx->ops->free_general(ctx->ops->ctx, p);
}

int z8_gf_stream_release(Z8GfStreamCtx *ctx)
{
    if ((__atomic_load_n(&ctx->config_flags, __ATOMIC_SEQ_CST) & Z8_GF_FLAG_ENABLE) != 0u ||
        __atomic_load_n(&ctx->users, __ATOMIC_SEQ_CST) != 0u || ctx->gy_fd >= 0) return 0;
    gf_free(ctx, ctx->imu_ring);
    gf_free(ctx, ctx->meta_ring);
    gf_free(ctx, ctx->ibis_ring);
    gf_free(ctx, ctx->stage_buf);
    gf_free(ctx, ctx->i2c_tmp);
    ctx->imu_ring  = (Z8GyImuRecord *)0;
    ctx->meta_ring = (Z8GyMetaRecord *)0;
    ctx->ibis_ring = (Z8GyIbisRecord *)0;
    ctx->stage_buf = (uint8_t *)0;
    ctx->i2c_tmp   = (uint8_t *)0;
    /* What was in the rings is gone. */
    ctx->imu_prod = ctx->imu_cons = 0u;
    ctx->meta_prod = ctx->meta_cons = 0u;
    ctx->ibis_prod = ctx->ibis_cons = 0u;
    return 1;
}

int z8_gf_stream_idle(const Z8GfStreamCtx *ctx)
{
    return ctx->gy_fd < 0 && ctx->stream_open_pending == 0u &&
           __atomic_load_n(&ctx->start_gen, __ATOMIC_ACQUIRE) == ctx->seen_start_gen;
}

/* Call it before the flag is set: the hooks do not check the pointers. */
int z8_gf_stream_prealloc(Z8GfStreamCtx *ctx)
{
    const Z8GfPlatformOps *ops = ctx->ops;
    if (ctx->imu_ring) return Z8_GF_OK;
    ctx->imu_ring  = (Z8GyImuRecord *)ops->alloc_general(ops->ctx, Z8_GF_IMU_RING_CAP * Z8_GY_REC_BYTES);
    ctx->meta_ring = (Z8GyMetaRecord *)ops->alloc_general(ops->ctx, Z8_GF_META_RING_CAP * Z8_GY_REC_BYTES);
    ctx->ibis_ring = (Z8GyIbisRecord *)ops->alloc_general(ops->ctx, Z8_GF_IBIS_RING_CAP * Z8_GY_REC_BYTES);
    ctx->stage_buf = (uint8_t *)ops->alloc_general(ops->ctx, Z8_GF_STAGE_CAP);
    ctx->i2c_tmp   = (uint8_t *)ops->alloc_general(ops->ctx, Z8_GF_I2C_TMP_CAP);
    if (ctx->imu_ring && ctx->meta_ring && ctx->ibis_ring && ctx->stage_buf && ctx->i2c_tmp) return Z8_GF_OK;
    (void)z8_gf_stream_release(ctx);
    return Z8_GF_ERR_ALLOC;
}

int z8_gf_stream_init(Z8GfStreamCtx *ctx,
                      const Z8GfPlatformOps *ops,
                      uint32_t config_flags)
{
    if (!ctx || !ops) return Z8_GF_ERR_BAD_ARG;
    gf_memset(ctx, 0u, (uint32_t)sizeof(*ctx));
    ctx->ops          = ops;
    ctx->config_flags = config_flags;
    ctx->ibis_calib   = z8_gyro_ibis_default_calib();
    ctx->gy_fd        = -1;
    z8_gf_ols_init(&ctx->ols);
    __atomic_store_n(&ctx->magic, Z8_GF_STATE_MAGIC, __ATOMIC_RELEASE);
    return Z8_GF_OK;
}

void z8_gf_stream_set_flags(Z8GfStreamCtx *ctx, uint32_t config_flags)
{
    __atomic_store_n(&ctx->config_flags, config_flags, __ATOMIC_SEQ_CST);
}

/* ============================================================================
 * 1. Hardware Rolling-Shutter Readout Tracker
 *    From HDMAC0_5 (186) to the first tone mapper interrupt (TM, 311). Without tone mapping TM
 *    never comes. Then the readout ends at RDMA_1 (115), a little earlier than TM would.
 *    Invoked from pre-filtered IRQ trampoline (zero work for other IRQs).
 * ============================================================================ */
static void readout_span(Z8GfReadoutTracker *rt, uint64_t cntpct_ticks)
{
    if (rt->last_hdmac_ticks == 0u || cntpct_ticks <= rt->last_hdmac_ticks) return;

    {
        uint64_t span_us = (cntpct_ticks - rt->last_hdmac_ticks) / GF_CNTPCT_MHZ;
        if (span_us < GF_READOUT_MIN_US || span_us > GF_READOUT_MAX_US) {
            rt->n_rejected++;
            return;
        }
        uint32_t cur = __atomic_load_n(&rt->readout_us, __ATOMIC_RELAXED);
        uint32_t s32 = (uint32_t)span_us;
        rt->n_tm++;

        if (cur == 0u) {
            __atomic_store_n(&rt->readout_us, s32, __ATOMIC_RELEASE);
            rt->jump_streak = 0u;
        } else {
            uint32_t diff = (s32 > cur) ? (s32 - cur) : (cur - s32);
            if (diff > 1500u) {
                /* Mode transition (e.g. 5.1 ms <-> 14.3 ms): adopt after 2 consecutive spans */
                uint32_t p = rt->pending_jump_us;
                uint32_t pdiff = (s32 > p) ? (s32 - p) : (p - s32);
                if (rt->jump_streak > 0u && pdiff < 800u) {
                    __atomic_store_n(&rt->readout_us, (s32 + p) >> 1, __ATOMIC_RELEASE);
                    rt->jump_streak = 0u;
                } else {
                    rt->pending_jump_us = s32;
                    rt->jump_streak = 1u;
                }
            } else {
                /* Smooth 7/8 + 1/8 low-pass filter */
                uint32_t filt = (cur * 7u + s32 + 4u) >> 3;
                __atomic_store_n(&rt->readout_us, filt, __ATOMIC_RELEASE);
                rt->jump_streak = 0u;
            }
        }
    }
}

void z8_gf_on_irq(Z8GfStreamCtx *ctx, uint32_t intid, uint64_t cntpct_ticks)
{
    Z8GfReadoutTracker *rt;
    if (!ctx || ctx->magic != Z8_GF_STATE_MAGIC) return;
    if ((__atomic_load_n(&ctx->config_flags, __ATOMIC_RELAXED) & Z8_GF_FLAG_ENABLE) == 0u) return;

    rt = &ctx->readout;
    if (intid == Z8_C311_INTID_HDMAC0_5) {
        rt->last_hdmac_ticks = cntpct_ticks;
        return;
    }
    if (intid == Z8_C311_INTID_RDMA_1) {
        if (rt->last_tm_ticks != 0u && cntpct_ticks - rt->last_tm_ticks < GF_TM_GONE_US * GF_CNTPCT_MHZ) return;
        /* Only the first one after HDMAC0_5 */
        if (rt->last_rdma_ticks > rt->last_hdmac_ticks) return;
        rt->last_rdma_ticks = cntpct_ticks;
        readout_span(rt, cntpct_ticks);
        return;
    }
    if (intid != Z8_C311_INTID_TM) return;

    /* Ignore second TM echo firing within 3 ms of the first TM in non-oversampled modes */
    if (rt->last_tm_ticks != 0u && cntpct_ticks > rt->last_tm_ticks) {
        uint64_t tm_gap_us = (cntpct_ticks - rt->last_tm_ticks) / GF_CNTPCT_MHZ;
        if (tm_gap_us < GF_TM_ECHO_GUARD_US) {
            rt->n_echo_ignored++;
            return;
        }
    }
    rt->last_tm_ticks = cntpct_ticks;
    readout_span(rt, cntpct_ticks);
}

/* ============================================================================
 * 2. VrCtx Per-Frame Metadata Hook (0x40F795A0)
 * ============================================================================ */
void z8_gf_on_vrctx_meta(Z8GfStreamCtx *ctx,
                         uint64_t frame_ts_us,
                         uint32_t exp_base,
                         uint32_t exp_tv)
{
    uint32_t prod;
    Z8GyMetaRecord *slot;
    if (!ctx || __atomic_load_n(&ctx->magic, __ATOMIC_ACQUIRE) != Z8_GF_STATE_MAGIC || !gf_enter(ctx)) return;

    prod = __atomic_load_n(&ctx->meta_prod, __ATOMIC_RELAXED);
    slot = &ctx->meta_ring[prod & (Z8_GF_META_RING_CAP - 1u)];
    slot->type        = Z8_GY_TYPE_FRAME_META;
    slot->mseq        = prod + 1u;
    slot->frame_ts_us = frame_ts_us;
    slot->exp_base    = exp_base & 0xFFFFu;
    slot->exp_tv      = exp_tv;
    slot->readout_us  = __atomic_load_n(&ctx->readout.readout_us, __ATOMIC_ACQUIRE);
    slot->rec_flags   = (ctx->ops && ctx->ops->read_rec_flags)
                            ? ctx->ops->read_rec_flags(ctx->ops->ctx)
                            : 0u;
    __atomic_store_n(&ctx->meta_prod, prod + 1u, __ATOMIC_RELEASE);
    gf_leave(ctx);
}

/* ============================================================================
 * 3. Phase 2 BodyVR 5-Point Sub-Frame IBIS Hall Hook (0x40EBD24C)
 * ============================================================================ */
void z8_gf_on_bvr_hall(Z8GfStreamCtx *ctx, const Z8GfBvrPacket *pkt)
{
    uint32_t i;
    uint32_t step_us;
    uint32_t prod;
    uint64_t dt_us = 0u;
    if (!ctx || !pkt || __atomic_load_n(&ctx->magic, __ATOMIC_ACQUIRE) != Z8_GF_STATE_MAGIC) return;
    if (!gf_enter(ctx)) return;

    /* Prefer actual measured inter-packet interval (real Z8 silicon often reports
     * a fixed 5 ms in 0x0A03B92810+0x220 even at 60 Hz = 16.67 ms or 24 Hz = 41.7 ms).
     * Clamp to [4, 50] ms; fall back to dt_ms or 16.67 ms on packet 0 / gap. */
    if (ctx->last_bvr_pkt_us != 0u && pkt->pkt_ts_us > ctx->last_bvr_pkt_us) {
        dt_us = pkt->pkt_ts_us - ctx->last_bvr_pkt_us;
    }
    ctx->last_bvr_pkt_us = pkt->pkt_ts_us;

    if (dt_us >= 4000u && dt_us <= 50000u) {
        step_us = (uint32_t)(dt_us / 5u);
    } else if (pkt->dt_ms >= 4u && pkt->dt_ms <= 40u) {
        step_us = ((uint32_t)pkt->dt_ms * 1000u) / 5u;
    } else {
        step_us = 3333u;
    }

    prod = __atomic_load_n(&ctx->ibis_prod, __ATOMIC_RELAXED);
    for (i = 0u; i < 5u; ++i) {
        uint64_t back_us = (uint64_t)(4u - i) * (uint64_t)step_us;
        uint64_t ts = (pkt->pkt_ts_us > back_us) ? (pkt->pkt_ts_us - back_us) : 0u;
        Z8GyIbisRecord *dst = &ctx->ibis_ring[(prod + i) & (Z8_GF_IBIS_RING_CAP - 1u)];
        dst->type           = Z8_GY_TYPE_IBIS_HALL;
        dst->ibis_seq       = prod + i + 1u;
        dst->ts_us          = ts;
        dst->hall_x         = pkt->hall_x[i];
        dst->hall_y         = pkt->hall_y[i];
        dst->hall_r         = pkt->hall_r[i];
        dst->bvr_gyro_yaw   = pkt->bvr_gyro[0];
        dst->bvr_active     = pkt->bvr_active;
        dst->lvr_active     = pkt->lvr_active;
        dst->sub_idx        = (uint8_t)i;
        dst->dt_ms          = pkt->dt_ms;
        dst->bvr_gyro_pitch = pkt->bvr_gyro[1];
        dst->bvr_gyro_roll  = pkt->bvr_gyro[2];
    }
    __atomic_store_n(&ctx->ibis_prod, prod + 5u, __ATOMIC_RELEASE);
    gf_leave(ctx);
}

/* ============================================================================
 * 4. ~GY Buffered Streaming Writer (24 KiB Staging Buffer -> General Pool)
 * ============================================================================ */
static void gf_stage_flush(Z8GfStreamCtx *ctx)
{
    uint32_t off = 0u;
    if (!ctx || ctx->gy_fd < 0 || ctx->stage_used == 0u) return;

    while (off < ctx->stage_used) {
        uint32_t chunk = ctx->stage_used - off;
        uint32_t done = 0u;
        if (chunk > 4096u) chunk = 4096u;
        if (ctx->ops->vfs_write(ctx->ops->ctx, ctx->gy_fd,
                                ctx->stage_buf + off, chunk, &done) != 0 ||
            done != chunk) {
            /* The rest would not start at a multiple of 32 bytes. Card full or gone. */
            ctx->gy_write_errs++;
            ctx->last_err = Z8_GF_ERR_GY_OPEN;
            break;
        }
        ctx->gy_writes++;
        off += done;
    }
    ctx->stage_used = 0u;
}

static void gf_stage_append32(Z8GfStreamCtx *ctx, const void *rec32)
{
    if (!ctx || ctx->gy_fd < 0 || !ctx->stage_buf) return;
    if (ctx->stage_used + Z8_GY_REC_BYTES > Z8_GF_STAGE_CAP) {
        gf_stage_flush(ctx);
    }
    gf_memcpy(ctx->stage_buf + ctx->stage_used, rec32, Z8_GY_REC_BYTES);
    ctx->stage_used += Z8_GY_REC_BYTES;
    if (ctx->stage_used >= Z8_GF_STAGE_CAP) {
        gf_stage_flush(ctx);
    }
}

static void gf_drain_rings_to_gy(Z8GfStreamCtx *ctx)
{
    uint32_t mp = __atomic_load_n(&ctx->meta_prod, __ATOMIC_ACQUIRE);
    uint32_t ip = __atomic_load_n(&ctx->imu_prod, __ATOMIC_ACQUIRE);
    uint32_t bp = __atomic_load_n(&ctx->ibis_prod, __ATOMIC_ACQUIRE);
    uint32_t avail, n;

    /* Mathematically wraparound-immune bounded drain: every loop executes at
     * most RING_CAP iterations regardless of cursor lag or wraparound. */
    avail = mp - ctx->meta_cons;
    if (avail > UINT32_C(0x80000000)) {
        ctx->meta_cons = mp;
        avail = 0u;
    } else if (avail > Z8_GF_META_RING_CAP) {
        ctx->meta_cons = mp - Z8_GF_META_RING_CAP;
        avail = Z8_GF_META_RING_CAP;
    }
    for (n = 0u; n < avail; ++n) {
        const Z8GyMetaRecord *r = &ctx->meta_ring[ctx->meta_cons & (Z8_GF_META_RING_CAP - 1u)];
        gf_stage_append32(ctx, r);
        ctx->meta_cons++;
    }

    avail = ip - ctx->imu_cons;
    if (avail > UINT32_C(0x80000000)) {
        ctx->imu_cons = ip;
        avail = 0u;
    } else if (avail > Z8_GF_IMU_RING_CAP) {
        ctx->imu_cons = ip - Z8_GF_IMU_RING_CAP;
        avail = Z8_GF_IMU_RING_CAP;
    }
    for (n = 0u; n < avail; ++n) {
        const Z8GyImuRecord *r = &ctx->imu_ring[ctx->imu_cons & (Z8_GF_IMU_RING_CAP - 1u)];
        gf_stage_append32(ctx, r);
        ctx->imu_cons++;
    }

    avail = bp - ctx->ibis_cons;
    if (avail > UINT32_C(0x80000000)) {
        ctx->ibis_cons = bp;
        avail = 0u;
    } else if (avail > Z8_GF_IBIS_RING_CAP) {
        ctx->ibis_cons = bp - Z8_GF_IBIS_RING_CAP;
        avail = Z8_GF_IBIS_RING_CAP;
    }
    for (n = 0u; n < avail; ++n) {
        const Z8GyIbisRecord *r = &ctx->ibis_ring[ctx->ibis_cons & (Z8_GF_IBIS_RING_CAP - 1u)];
        gf_stage_append32(ctx, r);
        ctx->ibis_cons++;
    }
}

void z8_gf_on_mov_open(Z8GfStreamCtx *ctx)
{
    if (!ctx || __atomic_load_n(&ctx->magic, __ATOMIC_ACQUIRE) != Z8_GF_STATE_MAGIC) return;
    if ((__atomic_load_n(&ctx->config_flags, __ATOMIC_ACQUIRE) & Z8_GF_FLAG_ENABLE) == 0u) return;

    /* Ignore secondary file opens once a recording session is already active */
    if (__atomic_load_n(&ctx->rec_active, __ATOMIC_ACQUIRE) != 0u) return;

    __atomic_store_n(&ctx->open_us,   ctx->ops->now_us(ctx->ops->ctx), __ATOMIC_RELAXED);
    __atomic_store_n(&ctx->open_mseq, __atomic_load_n(&ctx->meta_prod, __ATOMIC_ACQUIRE), __ATOMIC_RELAXED);
    __atomic_store_n(&ctx->mov_opened, 1u, __ATOMIC_RELEASE);
}

static int gf_streq(const char *a, const char *b)
{
    uint32_t i = 0u;
    while (a[i] && a[i] == b[i]) i++;
    return a[i] == b[i];
}

static int gf_try_open_gy_for_clip(Z8GfStreamCtx *ctx)
{
    char full_path[128];
    char gy_path[128];
    Z8GfClip *clip = &ctx->clip;
    Z8GyClipRecord rec;
    uint32_t mp, ip, bp;

    gf_memset(clip, 0u, (uint32_t)sizeof(*clip));
    clip->open_us   = __atomic_load_n(&ctx->open_us, __ATOMIC_RELAXED);
    clip->open_mseq = __atomic_load_n(&ctx->open_mseq, __ATOMIC_RELAXED);
    clip->flags     = __atomic_load_n(&ctx->config_flags, __ATOMIC_ACQUIRE);
    if (!ctx->ops->read_clip_path(ctx->ops->ctx, full_path, (uint32_t)sizeof(full_path)) ||
        !z8_gf_split_clip_path(full_path, clip->base, (uint32_t)sizeof(clip->base),
                               clip->ext, (uint32_t)sizeof(clip->ext))) return 0;
    /* The stock code writes the new path up to 200 ms after it opened the file. */
    if (gf_streq(clip->base, ctx->last_base) &&
        ctx->ops->now_us(ctx->ops->ctx) < clip->open_us + UINT64_C(200000)) return 0;
    if (!gf_build_gy_path(clip->base, gy_path, (uint32_t)sizeof(gy_path))) return 0;

    ctx->gy_fd = ctx->ops->vfs_open(ctx->ops->ctx, gy_path, Z8_GF_VFS_O_CREAT_WR);
    if (ctx->gy_fd < 0) {
        ctx->last_err = Z8_GF_ERR_GY_OPEN;
        return 0;
    }
    gf_memcpy(ctx->last_base, clip->base, (uint32_t)sizeof(ctx->last_base));

    ctx->stage_used    = 0u;
    ctx->gy_write_errs = 0u;
    gf_memset(&rec, 0u, (uint32_t)sizeof(rec));
    rec.type         = Z8_GY_TYPE_CLIP;
    rec.open_mseq    = clip->open_mseq;
    rec.open_us      = clip->open_us;
    rec.config_flags = clip->flags;
    gf_stage_append32(ctx, &rec);

    /* Pre-roll rewind: capture up to 768 metas, 1024 IMU samples (~5.1 s),
     * and 1024 IBIS sub-samples BEFORE rec_start so frame 0 never misses
     * pre-roll samples or exposure history! */
    mp = __atomic_load_n(&ctx->meta_prod, __ATOMIC_ACQUIRE);
    ip = __atomic_load_n(&ctx->imu_prod,  __ATOMIC_ACQUIRE);
    bp = __atomic_load_n(&ctx->ibis_prod, __ATOMIC_ACQUIRE);

    ctx->meta_cons = (mp > Z8_GF_PRE_ROLL_META) ? (mp - Z8_GF_PRE_ROLL_META) : 0u;
    ctx->imu_cons  = (ip > Z8_GF_PRE_ROLL_IMU)  ? (ip - Z8_GF_PRE_ROLL_IMU)  : 0u;
    ctx->ibis_cons = (bp > Z8_GF_PRE_ROLL_IBIS) ? (bp - Z8_GF_PRE_ROLL_IBIS) : 0u;

    /* Immediately flush pre-roll snapshot */
    gf_drain_rings_to_gy(ctx);
    gf_stage_flush(ctx);
    return 1;
}

/* The recording ended: write the rest, close, and queue the clip. */
static void gf_finish_clip(Z8GfStreamCtx *ctx)
{
    ctx->stream_open_pending = 0u;
    if (ctx->gy_fd < 0) return;
    gf_drain_rings_to_gy(ctx);
    gf_stage_flush(ctx);
    if (ctx->ops->vfs_close(ctx->ops->ctx, ctx->gy_fd) != 0) ctx->gy_write_errs++;
    ctx->gy_fd = -1;
    if (ctx->gy_write_errs != 0u) return;
    if (ctx->queued >= Z8_GF_QUEUE_CAP) {
        ctx->queue_lost++;   /* The ~GY file stays for z8_gyro_tool.py. */
        return;
    }
    ctx->clip.stop_us = __atomic_load_n(&ctx->stop_req_us, __ATOMIC_RELAXED);
    gf_memcpy(&ctx->queue[ctx->queued], &ctx->clip, (uint32_t)sizeof(ctx->clip));
    ctx->queued++;
}

void z8_gf_on_rec_start(Z8GfStreamCtx *ctx)
{
    if (!ctx || __atomic_load_n(&ctx->magic, __ATOMIC_ACQUIRE) != Z8_GF_STATE_MAGIC) return;
    if ((__atomic_load_n(&ctx->config_flags, __ATOMIC_ACQUIRE) & Z8_GF_FLAG_ENABLE) == 0u) return;

    /* 0x40CE42D8 fires on EVERY written video frame (e.g. 2x per frame in N-RAW+proxy).
     * Only the first one after a movie file opened starts a clip. Without an opened file the
     * feature was switched on during the recording, and the first frame is unknown. */
    if (__atomic_load_n(&ctx->rec_active, __ATOMIC_ACQUIRE) != 0u ||
        __atomic_exchange_n(&ctx->mov_opened, 0u, __ATOMIC_ACQ_REL) == 0u) return;
    __atomic_store_n(&ctx->rec_active, 1u, __ATOMIC_RELEASE);
    __atomic_fetch_add(&ctx->start_gen, 1u, __ATOMIC_RELEASE);
}

void z8_gf_on_rec_stop(Z8GfStreamCtx *ctx)
{
    if (!ctx || __atomic_load_n(&ctx->magic, __ATOMIC_ACQUIRE) != Z8_GF_STATE_MAGIC) return;
    if (!__atomic_load_n(&ctx->rec_active, __ATOMIC_ACQUIRE)) return;
    __atomic_store_n(&ctx->stop_req_us, ctx->ops->now_us(ctx->ops->ctx), __ATOMIC_RELAXED);
    __atomic_store_n(&ctx->rec_active, 0u, __ATOMIC_RELEASE);
    __atomic_fetch_add(&ctx->stop_gen, 1u, __ATOMIC_RELEASE);
}

/* The worker owns the ~GY file. The movie task and the IMU task never touch the card. */
void z8_gf_stream_service(Z8GfStreamCtx *ctx)
{
    uint32_t sgen, egen;
    if (!ctx || __atomic_load_n(&ctx->magic, __ATOMIC_ACQUIRE) != Z8_GF_STATE_MAGIC) return;

    sgen = __atomic_load_n(&ctx->start_gen, __ATOMIC_ACQUIRE);
    egen = __atomic_load_n(&ctx->stop_gen, __ATOMIC_ACQUIRE);
    if ((__atomic_load_n(&ctx->config_flags, __ATOMIC_ACQUIRE) & Z8_GF_FLAG_ENABLE) == 0u) {
        ctx->seen_start_gen = sgen;
        if (ctx->gy_fd >= 0 && sgen != egen) {
            /* Switched off during the recording: the data ends before the movie does. */
            ctx->gy_write_errs++;
        }
        gf_finish_clip(ctx);
        return;
    }

    if (sgen != ctx->seen_start_gen) {
        gf_finish_clip(ctx);   /* The one before, if its end was not seen yet */
        ctx->seen_start_gen      = sgen;
        ctx->stream_open_pending = 1u;
    }
    if (ctx->stream_open_pending && gf_try_open_gy_for_clip(ctx)) {
        ctx->stream_open_pending = 0u;
    }
    if (ctx->gy_fd >= 0) {
        gf_drain_rings_to_gy(ctx);
    }
    if (egen == ctx->seen_start_gen) {
        gf_finish_clip(ctx);
    }
}

/* ============================================================================
 * 5. Direct C3.11 ICM-42605 200 Hz FIFO Driver (zero Fenestra blob0)
 * ============================================================================ */
static int icm_program_200hz_fifo(Z8GfStreamCtx *ctx)
{
    const Z8GfPlatformOps *ops = ctx->ops;
    uint8_t pwr;
    if (!ctx->stock_saved) {
        if (ops->i2c_read(ops->ctx, Z8_ICM_REG_PWR_MGMT0,    &ctx->stock_pwr,   1u) != 0) return 0;
        if (ops->i2c_read(ops->ctx, Z8_ICM_REG_GYRO_CONFIG0, &ctx->stock_gyro,  1u) != 0) return 0;
        if (ops->i2c_read(ops->ctx, Z8_ICM_REG_FIFO_CONFIG,  &ctx->stock_fifo,  1u) != 0) return 0;
        if (ops->i2c_read(ops->ctx, Z8_ICM_REG_FIFO_CONFIG1, &ctx->stock_fifo1, 1u) != 0) return 0;
        if (ctx->stock_fifo == 0x40u) {
            /* The sensor kept my setup over a restart. Reset values, and the gyro off. */
            ctx->stock_pwr  &= (uint8_t)~0x0Cu;
            ctx->stock_gyro  = 0x06u;
            ctx->stock_fifo  = 0x00u;
            ctx->stock_fifo1 = 0x00u;
        }
        ctx->stock_saved = 1u;
    }
    pwr = (ctx->stock_pwr & 0x03u) ? (uint8_t)(ctx->stock_pwr | 0x0Cu) : 0x0Fu;

    if (ops->i2c_write(ops->ctx, Z8_ICM_REG_GYRO_CONFIG0, 0x47u) != 0) return 0;
    if (ops->i2c_write(ops->ctx, Z8_ICM_REG_FIFO_CONFIG1, 0x02u) != 0) return 0;
    if (ops->i2c_write(ops->ctx, Z8_ICM_REG_FIFO_CONFIG,  0x40u) != 0) return 0;
    if (ops->i2c_write(ops->ctx, Z8_ICM_REG_SIGNAL_RESET, 0x02u) != 0) return 0;
    if (ops->i2c_write(ops->ctx, Z8_ICM_REG_PWR_MGMT0,    pwr)   != 0) return 0;
    ctx->ols.last_sample_q8 = 0u;
    return 1;
}

static int icm_restore_stock(Z8GfStreamCtx *ctx)
{
    const Z8GfPlatformOps *ops = ctx->ops;
    if (ops->i2c_write(ops->ctx, Z8_ICM_REG_PWR_MGMT0,    ctx->stock_pwr)   != 0) return 0;
    if (ops->i2c_write(ops->ctx, Z8_ICM_REG_FIFO_CONFIG,  ctx->stock_fifo)  != 0) return 0;
    if (ops->i2c_write(ops->ctx, Z8_ICM_REG_FIFO_CONFIG1, ctx->stock_fifo1) != 0) return 0;
    if (ops->i2c_write(ops->ctx, Z8_ICM_REG_GYRO_CONFIG0, ctx->stock_gyro)  != 0) return 0;
    if (ops->i2c_write(ops->ctx, Z8_ICM_REG_SIGNAL_RESET, 0x02u) != 0) return 0;
    return 1;
}

static int icm_verify_setup(Z8GfStreamCtx *ctx)
{
    uint8_t pwr = 0u, gcfg = 0u, fcfg = 0u, fcfg1 = 0u;
    if (ctx->ops->i2c_read(ctx->ops->ctx, Z8_ICM_REG_PWR_MGMT0,    &pwr,   1u) != 0) return 1;
    if (ctx->ops->i2c_read(ctx->ops->ctx, Z8_ICM_REG_GYRO_CONFIG0, &gcfg,  1u) != 0) return 1;
    if (ctx->ops->i2c_read(ctx->ops->ctx, Z8_ICM_REG_FIFO_CONFIG,  &fcfg,  1u) != 0) return 1;
    if (ctx->ops->i2c_read(ctx->ops->ctx, Z8_ICM_REG_FIFO_CONFIG1, &fcfg1, 1u) != 0) return 1;

    if ((pwr & 0x0Cu) == 0x0Cu && gcfg == 0x47u && fcfg == 0x40u && fcfg1 == 0x02u) {
        return 1;
    }
    (void)icm_program_200hz_fifo(ctx);
    return 0;
}

static int icm_pkt_is_bogus(const uint8_t p[8])
{
    /* ICM-42605 power-on dummy packet: -32768 (0x8000 LE) across all 3 gyro axes */
    return p[1] == 0x00u && p[2] == 0x80u &&
           p[3] == 0x00u && p[4] == 0x80u &&
           p[5] == 0x00u && p[6] == 0x80u;
}

static void icm_drain_fifo(Z8GfStreamCtx *ctx)
{
    uint8_t cnt_be[2];
    uint64_t t0, t1;
    uint32_t count, want, got = 0u, nvalid = 0u, i;
    int overflow = 0, partial = 0, desync = 0;
    uint32_t odr_q8 = Z8_GF_OLS_NOMINAL_US << 8;
    uint64_t first_q8, last_q8 = 0u;
    uint16_t fl_num = 0u, fl_den = 0u;

    t0 = ctx->ops->now_us(ctx->ops->ctx);
    if (ctx->ops->i2c_read(ctx->ops->ctx, Z8_ICM_REG_FIFO_COUNTH, cnt_be, 2u) != 0) {
        ctx->icm_i2c_errs++;
        ctx->backoff_until_us = ctx->ops->now_us(ctx->ops->ctx) + GF_I2C_BACKOFF_US;
        return;
    }
    t1 = ctx->ops->now_us(ctx->ops->ctx);

    count = ((uint32_t)cnt_be[0] << 8) | (uint32_t)cnt_be[1];
    want  = count & ~7u;
    if (want == 0u) return;

    if (want >= 2000u || want > Z8_GF_I2C_TMP_CAP) {
        overflow = 1;
        ctx->icm_overflows++;
        if (want > Z8_GF_I2C_TMP_CAP) want = Z8_GF_I2C_TMP_CAP;
    }

    while (got < want) {
        uint32_t n = want - got;
        if (n > Z8_GF_I2C_CHUNK) n = Z8_GF_I2C_CHUNK;
        if (ctx->ops->i2c_read(ctx->ops->ctx, Z8_ICM_REG_FIFO_DATA, ctx->i2c_tmp + got, n) != 0) {
            ctx->icm_i2c_errs++;
            ctx->backoff_until_us = ctx->ops->now_us(ctx->ops->ctx) + GF_I2C_BACKOFF_US;
            partial = 1;
            break;
        }
        got += n;
    }

    /* Validate 8-byte Gyro-only FIFO packet headers (0x20..0x23) */
    for (i = 0u; i + 8u <= got; i += 8u) {
        const uint8_t *p = ctx->i2c_tmp + i;
        uint8_t h = p[0];
        if (h & 0x80u) continue; /* Empty packet sentinel */
        if ((h & 0xFCu) != 0x20u) {
            ctx->icm_desyncs++;
            (void)ctx->ops->i2c_write(ctx->ops->ctx, Z8_ICM_REG_SIGNAL_RESET, 0x02u);
            ctx->ols.last_sample_q8 = 0u;
            desync = 1;
            break;
        }
        if (icm_pkt_is_bogus(p)) continue;
        nvalid++;
    }
    if (desync || nvalid == 0u) return;

    first_q8 = z8_gf_ols_step(&ctx->ols, t0, t1, nvalid, partial, overflow, &odr_q8);
    if (ctx->ops->read_focal_ratio) {
        ctx->ops->read_focal_ratio(ctx->ops->ctx, &fl_num, &fl_den);
    }

    {
        uint32_t prod = __atomic_load_n(&ctx->imu_prod, __ATOMIC_RELAXED);
        uint32_t idx = 0u;
        for (i = 0u; i + 8u <= got; i += 8u) {
            const uint8_t *p = ctx->i2c_tmp + i;
            uint64_t tq8;
            Z8GyImuRecord *dst;
            if ((p[0] & 0x80u) || (p[0] & 0xFCu) != 0x20u) continue;
            if (icm_pkt_is_bogus(p)) continue;

            tq8 = first_q8 + 0x80u + (uint64_t)odr_q8 * (uint64_t)idx;
            dst = &ctx->imu_ring[(prod + idx) & (Z8_GF_IMU_RING_CAP - 1u)];
            dst->type         = Z8_GY_TYPE_IMU_SAMPLE;
            dst->seq          = prod + idx + 1u;
            dst->ts_us        = tq8 >> 8;
            dst->gyro_raw[0]  = (int16_t)((uint16_t)p[1] | ((uint16_t)p[2] << 8));
            dst->gyro_raw[1]  = (int16_t)((uint16_t)p[3] | ((uint16_t)p[4] << 8));
            dst->gyro_raw[2]  = (int16_t)((uint16_t)p[5] | ((uint16_t)p[6] << 8));
            dst->accel_raw[0] = ctx->last_accel[0];
            dst->accel_raw[1] = ctx->last_accel[1];
            dst->accel_raw[2] = ctx->last_accel[2];
            dst->focal_num    = fl_num;
            dst->focal_den    = fl_den;
            last_q8 = tq8 - 0x80u;
            idx++;
        }
        if (idx > 0u) {
            z8_gf_ols_commit_last(&ctx->ols, last_q8);
            __atomic_store_n(&ctx->imu_prod, prod + idx, __ATOMIC_RELEASE);
        }
    }
}

void z8_gf_on_imu_tick(Z8GfStreamCtx *ctx, const int16_t stock_accel[3])
{
    uint64_t now;
    if (!ctx || __atomic_load_n(&ctx->magic, __ATOMIC_ACQUIRE) != Z8_GF_STATE_MAGIC) return;

    if (!gf_enter(ctx)) {
        /* Switched off: give the sensor back. If the bus fails, try again at the next call. */
        if (ctx->icm_armed && icm_restore_stock(ctx)) {
            ctx->icm_armed        = 0u;
            ctx->backoff_until_us = 0u;
            ctx->ops->set_imu_period_ms(ctx->ops->ctx, 50u);
        }
        return;
    }

    if (stock_accel) {
        ctx->last_accel[0] = stock_accel[0];
        ctx->last_accel[1] = stock_accel[1];
        ctx->last_accel[2] = stock_accel[2];
    }
    now = ctx->ops->now_us(ctx->ops->ctx);

    if (ctx->backoff_until_us == 0u || now >= ctx->backoff_until_us) {
        if (!ctx->icm_armed) {
            /* Even a failed attempt may have changed a register. */
            int ok = icm_program_200hz_fifo(ctx);
            ctx->icm_armed        = ctx->stock_saved;
            ctx->setup_check_tick = ok ? 0u : GF_SETUP_CHECK_TICKS;
            ctx->backoff_until_us = ok ? 0u : now + GF_I2C_BACKOFF_US;
            if (ok) icm_drain_fifo(ctx);
        } else if (++ctx->setup_check_tick < GF_SETUP_CHECK_TICKS) {
            icm_drain_fifo(ctx);
        } else {
            ctx->setup_check_tick = 0u;
            if (icm_verify_setup(ctx)) icm_drain_fifo(ctx);
        }
    }

    /* The stock task reads the sensor every 50 ms. The FIFO needs it every 10 ms. */
    if (ctx->icm_armed) ctx->ops->set_imu_period_ms(ctx->ops->ctx, 10u);
    gf_leave(ctx);
}
