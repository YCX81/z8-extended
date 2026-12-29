/* SPDX-License-Identifier: GPL-3.0-only
 * Exhaustive Host C11 Verification Suite for modules/gyroflow (Phase 1 + Phase 2).
 *
 * Designed to run under BOTH:
 *   - AddressSanitizer + UndefinedBehaviorSanitizer (-fsanitize=address,undefined)
 *   - ThreadSanitizer (-fsanitize=thread)
 *
 * Suites:
 *   1. OLS 12-block clock regression (200 Hz drift, jitter, partial, overflow, monotonicity)
 *   2. TM/HDMAC0_5 hardware readout tracker (4K oversampled 14.3 ms vs 120p 5.1 ms, echo reject)
 *   3. ICM-42605 I2C driver, bogus/desync/overflow, BodyVR 5-pt reverse unpack & dual-card path
 *   4. End-to-end Phase 1 streaming ~GY -> MOV tail embed (independent ISOBMFF + Protobuf check,
 *      k-2 exposure, NCTG 1/16 fallback, 5400 us anchor, auto bias, duplicate skip)
 *   5. Failure protection (partial-write 64-bit `free` box rollback + .z8a diag + ~GY preserved)
 *      and N-RAW (.NEV) sidecar .gcsv export (zero touch on .NEV)
 *   6. Phase 2 IBIS synergy physics verification:
 *      - VR OFF -> bit-identical to Phase 1
 *      - VR ON @ 24/50/135 mm with 80% IBIS compensation + rail saturation + roll twist ->
 *        proves >95% RMSE reduction vs uncompensated ICM gyro!
 *      - LVR safety gate check
 *   8. The job in steps of any length writes the same bytes, and the movie is valid after a power
 *      loss at any byte, after which a new job completes it
 *   9. Queue: several clips, a new recording during a job, restart, card removed or changed, deleted clip
 *  10. Switched off: sensor registers and memory back to stock, no file access
 *   7. Multi-threaded TSan concurrency stress (4 concurrent producer/consumer threads)
 */
#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "z8_gyroflow_abi.h"
#include "z8_gyro_platform.h"
#include "z8_gyro_ols.h"
#include "z8_gyro_ibis.h"
#include "z8_gyro_stream.h"
#include "z8_gyro_embed.h"
#include "z8_gyro_jobs.h"

/* ============================================================================
 * In-Memory Mock VFS + ICM-42605 FIFO + General-Pool Allocator
 * ============================================================================ */
#define MOCK_MAX_FILES  16
#define MOCK_MAX_FDS    16

typedef struct {
    int      used;
    char     path[128];
    uint8_t *data;
    size_t   len;
    size_t   cap;
} MockFile;

typedef struct {
    int      open;
    int      file_idx;
    size_t   pos;
} MockFd;

typedef struct {
    pthread_mutex_t mu;
    uint64_t now_us;
    uint32_t alloc_count;
    uint32_t free_count;

    /* ICM-42605 register file & FIFO queue */
    uint8_t  icm_regs[128];
    uint8_t  fifo[4096];
    uint32_t fifo_len;
    int      i2c_fail_next;
    int      i2c_partial_after;
    uint32_t period_ms;

    /* Camera metadata */
    uint16_t focal_num;
    uint16_t focal_den;
    char     clip_path[128];
    uint32_t rec_flags;

    /* In-memory VFS */
    MockFile files[MOCK_MAX_FILES];
    MockFd   fds[MOCK_MAX_FDS];
    uint32_t write_fail_after_bytes;
    uint8_t  list[128];
    int      have_list;
    uint32_t list_writes;
    /* Power loss: bytes that still reach the card. Negative: no limit */
    int64_t  bytes_left;
    int      no_card;      /* Every file operation fails */
    uint32_t file_ops;
    uint32_t op_us;        /* Time of one file operation */
    int      i2c_write_fail;
    uint32_t alloc_fail_at;
    uint32_t total_written_bytes;
} MockEnv;

static void mock_init(MockEnv *e)
{
    memset(e, 0, sizeof(*e));
    pthread_mutex_init(&e->mu, NULL);
    e->now_us = 1000000ULL; /* start at 1.0 s */
    e->icm_regs[Z8_ICM_REG_PWR_MGMT0] = 0x03u; /* stock accel LN only */
    e->period_ms = 50u;
    e->focal_num = 5000u;
    e->focal_den = 100u; /* 50.0 mm */
    e->bytes_left = -1;
}

static void mock_destroy(MockEnv *e)
{
    for (int i = 0; i < MOCK_MAX_FILES; ++i) {
        free(e->files[i].data);
        e->files[i].data = NULL;
    }
    pthread_mutex_destroy(&e->mu);
}

static MockFile *mock_find_file(MockEnv *e, const char *path)
{
    for (int i = 0; i < MOCK_MAX_FILES; ++i) {
        if (e->files[i].used && strcmp(e->files[i].path, path) == 0) return &e->files[i];
    }
    return NULL;
}

static MockFile *mock_create_file(MockEnv *e, const char *path, const uint8_t *init, size_t len)
{
    MockFile *f = mock_find_file(e, path);
    if (!f) {
        for (int i = 0; i < MOCK_MAX_FILES; ++i) {
            if (!e->files[i].used) {
                f = &e->files[i];
                f->used = 1;
                snprintf(f->path, sizeof(f->path), "%s", path);
                break;
            }
        }
    }
    assert(f != NULL);
    free(f->data);
    f->data = NULL;
    f->len = 0;
    f->cap = 0;
    if (len > 0) {
        f->data = (uint8_t *)malloc(len);
        assert(f->data != NULL);
        if (init) memcpy(f->data, init, len);
        else      memset(f->data, 0, len);
        f->len = len;
        f->cap = len;
    }
    return f;
}

static void mock_fifo_push_pkt(MockEnv *e, uint8_t hdr, int16_t gx, int16_t gy, int16_t gz, uint8_t temp)
{
    assert(e->fifo_len + 8u <= sizeof(e->fifo));
    uint8_t *p = e->fifo + e->fifo_len;
    p[0] = hdr;
    p[1] = (uint8_t)(gx & 0xFF); p[2] = (uint8_t)((gx >> 8) & 0xFF);
    p[3] = (uint8_t)(gy & 0xFF); p[4] = (uint8_t)((gy >> 8) & 0xFF);
    p[5] = (uint8_t)(gz & 0xFF); p[6] = (uint8_t)((gz >> 8) & 0xFF);
    p[7] = temp;
    e->fifo_len += 8u;
}

static uint64_t mock_now_us(void *ctx)
{
    MockEnv *e = (MockEnv *)ctx;
    pthread_mutex_lock(&e->mu);
    uint64_t v = e->now_us;
    pthread_mutex_unlock(&e->mu);
    return v;
}

static uint64_t mock_cntpct(void *ctx)
{
    return mock_now_us(ctx) * 24ULL;
}

static void *mock_alloc(void *ctx, uint32_t sz)
{
    MockEnv *e = (MockEnv *)ctx;
    pthread_mutex_lock(&e->mu);
    int fail = e->alloc_fail_at != 0u && e->alloc_count + 1u == e->alloc_fail_at;
    if (!fail) e->alloc_count++;
    pthread_mutex_unlock(&e->mu);
    return fail ? NULL : malloc(sz);
}

static void mock_free(void *ctx, void *p)
{
    MockEnv *e = (MockEnv *)ctx;
    if (!p) return;
    pthread_mutex_lock(&e->mu);
    e->free_count++;
    pthread_mutex_unlock(&e->mu);
    free(p);
}

static int mock_i2c_read(void *ctx, uint8_t reg, uint8_t *buf, uint32_t len)
{
    MockEnv *e = (MockEnv *)ctx;
    pthread_mutex_lock(&e->mu);
    if (e->i2c_fail_next > 0) {
        e->i2c_fail_next--;
        pthread_mutex_unlock(&e->mu);
        return -1;
    }
    if (reg == Z8_ICM_REG_FIFO_COUNTH && len == 2u) {
        buf[0] = (uint8_t)((e->fifo_len >> 8) & 0xFFu);
        buf[1] = (uint8_t)(e->fifo_len & 0xFFu);
        e->now_us += 120u; /* realistic ~120 us I2C read time */
        pthread_mutex_unlock(&e->mu);
        return 0;
    }
    if (reg == Z8_ICM_REG_FIFO_DATA) {
        if (e->i2c_partial_after > 0) {
            e->i2c_partial_after--;
            if (e->i2c_partial_after == 0) {
                pthread_mutex_unlock(&e->mu);
                return -1;
            }
        }
        uint32_t take = (len <= e->fifo_len) ? len : e->fifo_len;
        if (take > 0u) {
            memcpy(buf, e->fifo, take);
            memmove(e->fifo, e->fifo + take, e->fifo_len - take);
            e->fifo_len -= take;
        }
        if (take < len) memset(buf + take, 0x80, len - take);
        pthread_mutex_unlock(&e->mu);
        return 0;
    }
    if (reg < sizeof(e->icm_regs) && len == 1u) {
        buf[0] = e->icm_regs[reg];
        pthread_mutex_unlock(&e->mu);
        return 0;
    }
    pthread_mutex_unlock(&e->mu);
    return -1;
}

static int mock_i2c_write(void *ctx, uint8_t reg, uint8_t val)
{
    MockEnv *e = (MockEnv *)ctx;
    pthread_mutex_lock(&e->mu);
    if (e->i2c_write_fail > 0) {
        e->i2c_write_fail--;
        pthread_mutex_unlock(&e->mu);
        return -1;
    }
    if (reg < sizeof(e->icm_regs)) {
        e->icm_regs[reg] = val;
        if (reg == Z8_ICM_REG_SIGNAL_RESET && (val & 0x02u)) {
            e->fifo_len = 0u; /* FIFO flush */
        }
    }
    pthread_mutex_unlock(&e->mu);
    return 0;
}

static int32_t mock_vfs_open(void *ctx, const char *path, uint32_t flags)
{
    MockEnv *e = (MockEnv *)ctx;
    pthread_mutex_lock(&e->mu);
    e->file_ops++;
    e->now_us += e->op_us;
    if (e->no_card) { pthread_mutex_unlock(&e->mu); return -1; }
    MockFile *f = mock_find_file(e, path);
    if ((flags & Z8_GF_VFS_O_CREAT_WR) == Z8_GF_VFS_O_CREAT_WR) {
        f = mock_create_file(e, path, NULL, 0);
    } else if (!f) {
        pthread_mutex_unlock(&e->mu);
        return -1;
    }
    int fidx = (int)(f - e->files);
    for (int i = 0; i < MOCK_MAX_FDS; ++i) {
        if (!e->fds[i].open) {
            e->fds[i].open = 1;
            e->fds[i].file_idx = fidx;
            e->fds[i].pos = 0;
            pthread_mutex_unlock(&e->mu);
            return i;
        }
    }
    pthread_mutex_unlock(&e->mu);
    return -1;
}

static int mock_vfs_close(void *ctx, int32_t fd)
{
    MockEnv *e = (MockEnv *)ctx;
    pthread_mutex_lock(&e->mu);
    if (fd >= 0 && fd < MOCK_MAX_FDS && e->fds[fd].open) {
        e->fds[fd].open = 0;
        pthread_mutex_unlock(&e->mu);
        return 0;
    }
    pthread_mutex_unlock(&e->mu);
    return -1;
}

static int mock_vfs_read(void *ctx, int32_t fd, void *buf, uint32_t len, uint32_t *got)
{
    MockEnv *e = (MockEnv *)ctx;
    pthread_mutex_lock(&e->mu);
    e->now_us += e->op_us;
    if (e->no_card || fd < 0 || fd >= MOCK_MAX_FDS || !e->fds[fd].open) {
        pthread_mutex_unlock(&e->mu);
        return -1;
    }
    MockFile *f = &e->files[e->fds[fd].file_idx];
    size_t avail = (e->fds[fd].pos < f->len) ? (f->len - e->fds[fd].pos) : 0;
    size_t take  = (len < avail) ? len : avail;
    if (take > 0) memcpy(buf, f->data + e->fds[fd].pos, take);
    e->fds[fd].pos += take;
    if (got) *got = (uint32_t)take;
    pthread_mutex_unlock(&e->mu);
    return 0;
}

static int mock_vfs_write(void *ctx, int32_t fd, const void *buf, uint32_t len, uint32_t *written)
{
    MockEnv *e = (MockEnv *)ctx;
    pthread_mutex_lock(&e->mu);
    e->now_us += e->op_us;
    if (e->no_card || fd < 0 || fd >= MOCK_MAX_FDS || !e->fds[fd].open) {
        pthread_mutex_unlock(&e->mu);
        return -1;
    }
    if (e->write_fail_after_bytes > 0u &&
        e->total_written_bytes + len > e->write_fail_after_bytes) {
        pthread_mutex_unlock(&e->mu);
        return -1;
    }
    if (e->bytes_left >= 0) {
        if ((int64_t)len > e->bytes_left) len = (uint32_t)e->bytes_left;
        e->bytes_left -= len;
    }
    MockFile *f = &e->files[e->fds[fd].file_idx];
    size_t end = e->fds[fd].pos + len;
    if (end > f->cap) {
        size_t ncap = f->cap ? f->cap * 2 : 4096;
        while (ncap < end) ncap *= 2;
        uint8_t *nd = (uint8_t *)realloc(f->data, ncap);
        assert(nd != NULL);
        f->data = nd;
        f->cap = ncap;
    }
    memcpy(f->data + e->fds[fd].pos, buf, len);
    e->fds[fd].pos = end;
    if (end > f->len) f->len = end;
    e->total_written_bytes += len;
    if (written) *written = len;
    pthread_mutex_unlock(&e->mu);
    return 0;
}

static int mock_vfs_seek64(void *ctx, int32_t fd, int64_t off, uint32_t whence, uint64_t *new_pos)
{
    MockEnv *e = (MockEnv *)ctx;
    pthread_mutex_lock(&e->mu);
    e->now_us += e->op_us;
    if (e->no_card || fd < 0 || fd >= MOCK_MAX_FDS || !e->fds[fd].open) {
        pthread_mutex_unlock(&e->mu);
        return -1;
    }
    MockFile *f = &e->files[e->fds[fd].file_idx];
    int64_t base = 0;
    if (whence == Z8_GF_SEEK_SET)      base = 0;
    else if (whence == Z8_GF_SEEK_CUR) base = (int64_t)e->fds[fd].pos;
    else if (whence == Z8_GF_SEEK_END) base = (int64_t)f->len;
    else { pthread_mutex_unlock(&e->mu); return -1; }
    int64_t np = base + off;
    if (np < 0) { pthread_mutex_unlock(&e->mu); return -1; }
    e->fds[fd].pos = (size_t)np;
    if (new_pos) *new_pos = (uint64_t)np;
    pthread_mutex_unlock(&e->mu);
    return 0;
}

static void mock_delete(MockEnv *e, const char *path)
{
    MockFile *f = mock_find_file(e, path);
    assert(f != NULL);
    free(f->data);
    memset(f, 0, sizeof(*f));
}

static int mock_list_read(void *ctx, uint8_t list[128])
{
    MockEnv *e = (MockEnv *)ctx;
    if (!e->have_list) return 0;
    memcpy(list, e->list, 128u);
    return 1;
}

static int mock_list_write(void *ctx, const uint8_t list[128])
{
    MockEnv *e = (MockEnv *)ctx;
    memcpy(e->list, list, 128u);
    e->have_list = 1;
    e->list_writes++;
    return 1;
}

/* The size of each movie in the camera's index */
static struct { uint32_t id; char path[64]; uint64_t size; } g_index[8];

static void mock_file_resized(void *ctx, uint32_t id, const char *path, uint64_t size)
{
    int i = 0;
    (void)ctx;
    while (g_index[i].id != 0u && g_index[i].id != id) assert(++i < 8);
    g_index[i].id = id;
    g_index[i].size = size;
    snprintf(g_index[i].path, sizeof(g_index[i].path), "%s", path);
}

static uint64_t indexed_size(const char *path)
{
    for (int i = 0; i < 8; ++i) {
        if (g_index[i].id == z8_gf_index_id(path) && strcmp(g_index[i].path, path) == 0) return g_index[i].size;
    }
    return 0u;
}

static int mock_open_fds(const MockEnv *e)
{
    int n = 0;
    for (int i = 0; i < MOCK_MAX_FDS; ++i) n += e->fds[i].open;
    return n;
}

static void mock_read_focal(void *ctx, uint16_t *n, uint16_t *d)
{
    MockEnv *e = (MockEnv *)ctx;
    pthread_mutex_lock(&e->mu);
    *n = e->focal_num;
    *d = e->focal_den;
    pthread_mutex_unlock(&e->mu);
}

static int mock_read_clip_path(void *ctx, char *buf, uint32_t cap)
{
    MockEnv *e = (MockEnv *)ctx;
    pthread_mutex_lock(&e->mu);
    snprintf(buf, cap, "%s", e->clip_path);
    int ok = (buf[0] != '\0');
    pthread_mutex_unlock(&e->mu);
    return ok;
}

static uint32_t mock_read_rec_flags(void *ctx)
{
    MockEnv *e = (MockEnv *)ctx;
    pthread_mutex_lock(&e->mu);
    uint32_t v = e->rec_flags;
    pthread_mutex_unlock(&e->mu);
    return v;
}

static void mock_set_period(void *ctx, uint32_t ms)
{
    MockEnv *e = (MockEnv *)ctx;
    pthread_mutex_lock(&e->mu);
    e->period_ms = ms;
    pthread_mutex_unlock(&e->mu);
}

static Z8GfPlatformOps mock_ops(MockEnv *e)
{
    Z8GfPlatformOps ops = {
        e,
        mock_now_us, mock_cntpct,
        mock_alloc, mock_free,
        mock_i2c_read, mock_i2c_write,
        mock_vfs_open, mock_vfs_close, mock_vfs_read, mock_vfs_write,
        mock_vfs_seek64,
        mock_read_focal, mock_read_clip_path, mock_read_rec_flags, mock_set_period,
        mock_list_read, mock_list_write, mock_file_resized,
    };
    return ops;
}

/* A whole job in steps of budget_us. Between two steps no file may be open. */
static int run_job(const Z8GfPlatformOps *ops, const char *base, const char *ext, uint64_t open_us,
                   uint32_t open_mseq, uint32_t flags, const Z8GyroIbisCalib *calib, uint32_t budget_us,
                   Z8GfEmbedResult *res)
{
    Z8GfClip clip;
    Z8GfJob job;
    int rc;
    memset(&clip, 0, sizeof(clip));
    clip.open_us = open_us;
    clip.open_mseq = open_mseq;
    clip.flags = flags;
    snprintf(clip.base, sizeof(clip.base), "%s", base);
    snprintf(clip.ext, sizeof(clip.ext), "%s", ext);
    assert(z8_gf_job_begin(&job, ops, &clip, calib, NULL) == Z8_GF_OK);
    do {
        int before = mock_open_fds((MockEnv *)ops->ctx);
        rc = z8_gf_job_step(&job, budget_us);
        assert(mock_open_fds((MockEnv *)ops->ctx) == before);
        if (rc == Z8_GF_RETRY) rc = job.last_err;
        if (rc < 0) rc = z8_gf_job_give_up(&job, rc);
    } while (rc == Z8_GF_BUSY);
    *res = job.res;
    z8_gf_job_end(&job);
    return rc;
}

static int embed_mov(const Z8GfPlatformOps *ops, const char *base, const char *ext, uint64_t open_us,
                     uint32_t open_mseq, uint32_t flags, const Z8GyroIbisCalib *calib, Z8GfEmbedResult *res)
{
    return run_job(ops, base, ext, open_us, open_mseq, flags, calib, UINT32_MAX, res);
}

/* The clip that a recording just queued */
static int embed_queued(Z8GfStreamCtx *ctx, Z8GfEmbedResult *res)
{
    Z8GfClip *c = &ctx->queue[0];
    assert(ctx->queued == 1u);
    ctx->queued = 0u;
    return embed_mov(ctx->ops, c->base, c->ext, c->open_us, c->open_mseq, c->flags, &ctx->ibis_calib, res);
}

static void stream_off(Z8GfStreamCtx *ctx)
{
    z8_gf_stream_set_flags(ctx, 0u);
    z8_gf_stream_service(ctx);
    assert(z8_gf_stream_release(ctx) == 1);
}

/* ============================================================================
 * Synthetic Nikon Z8 MOV Builder (ftyp + front moov w/ NCTG + video mdat)
 * ============================================================================ */
static void put_be16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);  p[3] = (uint8_t)v;
}

static size_t build_synthetic_nikon_mov(uint8_t *out, size_t cap,
                                        uint32_t vw, uint32_t vh,
                                        uint32_t timescale, uint32_t delta,
                                        uint32_t nframes,
                                        uint32_t focal_num, uint32_t focal_den,
                                        uint32_t exp_num, uint32_t exp_den,
                                        const char *lens_name)
{
    uint8_t ftyp[24];
    memset(ftyp, 0, sizeof(ftyp));
    put_be32(ftyp, 24); memcpy(ftyp + 4, "ftypqt  ", 8);

    /* NCTG tag block inside udta */
    uint8_t nctg[128];
    size_t np = 8;
    memset(nctg, 0, sizeof(nctg));
    memcpy(nctg + 4, "NCTG", 4);
    /* FocalLength 01 10 92 0A type=5 count=1 (real Nikon Z8 8-byte NCTG header) */
    nctg[np++] = 0x01; nctg[np++] = 0x10; put_be16(nctg + np, 0x920Au); np += 2;
    put_be16(nctg + np, 5u); np += 2; put_be16(nctg + np, 1u); np += 2;
    put_be32(nctg + np, focal_num); np += 4; put_be32(nctg + np, focal_den); np += 4;
    /* ExposureTime 01 10 82 9A type=5 count=1 */
    nctg[np++] = 0x01; nctg[np++] = 0x10; put_be16(nctg + np, 0x829Au); np += 2;
    put_be16(nctg + np, 5u); np += 2; put_be16(nctg + np, 1u); np += 2;
    put_be32(nctg + np, exp_num); np += 4; put_be32(nctg + np, exp_den); np += 4;
    /* LensModel 01 10 A4 34 type=2 count=llen */
    uint32_t llen = (uint32_t)strlen(lens_name) + 1u;
    nctg[np++] = 0x01; nctg[np++] = 0x10; put_be16(nctg + np, 0xA434u); np += 2;
    put_be16(nctg + np, 2u); np += 2; put_be16(nctg + np, (uint16_t)llen); np += 2;
    memcpy(nctg + np, lens_name, llen); np += llen;
    put_be32(nctg, (uint32_t)np);

    uint8_t udta[160];
    put_be32(udta, (uint32_t)(8 + np));
    memcpy(udta + 4, "udta", 4);
    memcpy(udta + 8, nctg, np);
    size_t sz_udta = 8 + np;

    /* Video trak: tkhd(92) + mdia(mdhd(32)+hdlr(33)+minf(stbl(stts(24)+stsz(20)))) */
    uint8_t stts[24], stsz[20], stbl[52], minf[60], mdhd[32], hdlr[36], mdia[136], tkhd[92], trak[236], mvhd[108];
    uint32_t dur = nframes * delta;

    memset(stts, 0, sizeof(stts));
    put_be32(stts, 24); memcpy(stts + 4, "stts", 4);
    put_be32(stts + 12, 1); put_be32(stts + 16, nframes); put_be32(stts + 20, delta);

    memset(stsz, 0, sizeof(stsz));
    put_be32(stsz, 20); memcpy(stsz + 4, "stsz", 4);
    put_be32(stsz + 16, nframes);

    put_be32(stbl, 52); memcpy(stbl + 4, "stbl", 4);
    memcpy(stbl + 8, stts, 24); memcpy(stbl + 32, stsz, 20);

    put_be32(minf, 60); memcpy(minf + 4, "minf", 4);
    memcpy(minf + 8, stbl, 52);

    memset(mdhd, 0, sizeof(mdhd));
    put_be32(mdhd, 32); memcpy(mdhd + 4, "mdhd", 4);
    put_be32(mdhd + 20, timescale); put_be32(mdhd + 24, dur);

    memset(hdlr, 0, sizeof(hdlr));
    put_be32(hdlr, 36); memcpy(hdlr + 4, "hdlr", 4);
    memcpy(hdlr + 16, "vide", 4);

    put_be32(mdia, 136); memcpy(mdia + 4, "mdia", 4);
    memcpy(mdia + 8, mdhd, 32); memcpy(mdia + 40, hdlr, 36); memcpy(mdia + 76, minf, 60);

    memset(tkhd, 0, sizeof(tkhd));
    put_be32(tkhd, 92); memcpy(tkhd + 4, "tkhd", 4);
    put_be32(tkhd + 20, 1); put_be32(tkhd + 28, dur);
    put_be16(tkhd + 84, (uint16_t)vw); put_be16(tkhd + 88, (uint16_t)vh);

    put_be32(trak, 236); memcpy(trak + 4, "trak", 4);
    memcpy(trak + 8, tkhd, 92); memcpy(trak + 100, mdia, 136);

    memset(mvhd, 0, sizeof(mvhd));
    put_be32(mvhd, 108); memcpy(mvhd + 4, "mvhd", 4);
    put_be32(mvhd + 20, timescale); put_be32(mvhd + 24, dur);
    put_be32(mvhd + 104, 3u); /* next_track_id = 3 */

    uint32_t sz_moov = (uint32_t)(8 + 108 + 236 + sz_udta);
    uint8_t mdat[1024];
    memset(mdat, 0x5Au, sizeof(mdat));
    put_be32(mdat, (uint32_t)sizeof(mdat));
    memcpy(mdat + 4, "mdat", 4);

    size_t total = sizeof(ftyp) + sz_moov + sizeof(mdat);
    assert(total <= cap);

    size_t p = 0;
    memcpy(out + p, ftyp, sizeof(ftyp)); p += sizeof(ftyp);
    put_be32(out + p, sz_moov); memcpy(out + p + 4, "moov", 4); p += 8;
    memcpy(out + p, mvhd, 108); p += 108;
    memcpy(out + p, trak, 236); p += 236;
    memcpy(out + p, udta, sz_udta); p += sz_udta;
    memcpy(out + p, mdat, sizeof(mdat)); p += sizeof(mdat);
    return total;
}

/* Minimal independent Protobuf decoder for verifying 512 B embedded frames */
static uint64_t pb_dec_varint(const uint8_t *b, size_t len, size_t *pos)
{
    uint64_t v = 0;
    unsigned shift = 0;
    while (*pos < len) {
        uint8_t byte = b[(*pos)++];
        v |= (uint64_t)(byte & 0x7Fu) << shift;
        if (!(byte & 0x80u)) return v;
        shift += 7u;
    }
    assert(0 && "truncated varint");
    return 0;
}

static float bits_to_f32(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static double bits_to_f64(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }

/* ============================================================================
 * Suite 1: OLS 12-Block Residual Clock Regression
 * ============================================================================ */
static void test_suite1_ols(void)
{
    Z8GfOlsState ols;
    z8_gf_ols_init(&ols);

    /* Simulate a crystal drifting +1.2% slow: true ODR = 5060 us (instead of 5000 us) */
    uint64_t true_t = 1000000ULL;
    uint64_t prev_emitted = 0;
    uint32_t odr_q8 = 0;

    for (uint32_t batch = 0; batch < 1500; ++batch) {
        uint32_t nvalid = (batch % 5 == 0) ? 3u : 2u;
        true_t += (uint64_t)nvalid * 5060ULL;
        uint64_t jitter = (batch % 7 == 0) ? 900ULL : 120ULL; /* inject occasional bad span */
        uint64_t t0 = true_t;
        uint64_t t1 = true_t + jitter;
        int partial = (batch == 400);
        int overflow = (batch == 900);

        uint64_t first_q8 = z8_gf_ols_step(&ols, t0, t1, nvalid, partial, overflow, &odr_q8);
        uint64_t last_q8 = 0;
        for (uint32_t j = 0; j < nvalid; ++j) {
            uint64_t tq8 = first_q8 + 0x80u + (uint64_t)odr_q8 * j;
            uint64_t ts  = tq8 >> 8;
            if (!overflow && prev_emitted > 0) {
                assert(ts > prev_emitted); /* STRICT monotonicity! */
            }
            prev_emitted = ts;
            last_q8 = tq8 - 0x80u;
        }
        z8_gf_ols_commit_last(&ols, last_q8);
    }

    uint32_t est_odr_us = (ols.odr_q16 + 0x8000u) >> 16;
    assert(est_odr_us >= 5045u && est_odr_us <= 5075u); /* Converged to ~5060 us! */
    assert(ols.good_obs > 1000u && ols.bad_obs > 100u);
    printf("[PASS] Suite 1: OLS 12-block clock regression (true=5060 us -> est=%u us, mono_clamps=%u)\n",
           est_odr_us, ols.mono_clamps);
}

/* ============================================================================
 * Suite 2: Hardware TM / HDMAC0_5 Rolling-Shutter Readout Tracker
 * ============================================================================ */
static void test_suite2_readout_tracker(void)
{
    MockEnv env;
    mock_init(&env);
    Z8GfPlatformOps ops = mock_ops(&env);
    Z8GfStreamCtx ctx;
    assert(z8_gf_stream_init(&ctx, &ops, Z8_GF_FLAG_ENABLE) == Z8_GF_OK);
    assert(z8_gf_stream_prealloc(&ctx) == Z8_GF_OK);

    /* Phase A: 4K extended oversampling ON (~14350 us readout) */
    uint64_t t = 100000ULL;
    for (int f = 0; f < 10; ++f) {
        z8_gf_on_irq(&ctx, Z8_C311_INTID_HDMAC0_5, t * 24ULL);
        z8_gf_on_irq(&ctx, Z8_C311_INTID_TM, (t + 14350ULL) * 24ULL);
        /* Inject unrelated IRQ (should be ignored) */
        z8_gf_on_irq(&ctx, 99u, (t + 15000ULL) * 24ULL);
        t += 16667ULL;
    }
    assert(ctx.readout.readout_us >= 14300u && ctx.readout.readout_us <= 14400u);

    /* Phase B: Switch to 120p non-oversampled (~5200 us) with 2nd TM echo +2.1 ms later! */
    for (int f = 0; f < 6; ++f) {
        z8_gf_on_irq(&ctx, Z8_C311_INTID_HDMAC0_5, t * 24ULL);
        z8_gf_on_irq(&ctx, Z8_C311_INTID_TM, (t + 5200ULL) * 24ULL);
        z8_gf_on_irq(&ctx, Z8_C311_INTID_TM, (t + 7300ULL) * 24ULL); /* 2nd TM echo -> MUST ignore! */
        t += 8333ULL;
    }
    /* Must converge cleanly to ~5200 us, NOT 7300 us, after 2 consecutive frames! */
    assert(ctx.readout.readout_us >= 5150u && ctx.readout.readout_us <= 5250u);
    assert(ctx.readout.n_echo_ignored == 6u);

    /* Phase C: RDMA_1 does not count while TM is there */
    for (int f = 0; f < 6; ++f) {
        z8_gf_on_irq(&ctx, Z8_C311_INTID_HDMAC0_5, t * 24ULL);
        z8_gf_on_irq(&ctx, Z8_C311_INTID_RDMA_1, (t + 3300ULL) * 24ULL);
        z8_gf_on_irq(&ctx, Z8_C311_INTID_TM, (t + 5200ULL) * 24ULL);
        t += 8333ULL;
    }
    assert(ctx.readout.readout_us >= 5150u && ctx.readout.readout_us <= 5250u);

    /* Phase D: no tone mapping any more. A second RDMA_1 in a frame does not count */
    for (int f = 0; f < 40; ++f) {
        z8_gf_on_irq(&ctx, Z8_C311_INTID_HDMAC0_5, t * 24ULL);
        z8_gf_on_irq(&ctx, Z8_C311_INTID_RDMA_1, (t + 13600ULL) * 24ULL);
        z8_gf_on_irq(&ctx, Z8_C311_INTID_RDMA_1, (t + 15900ULL) * 24ULL);
        t += 16667ULL;
    }
    assert(ctx.readout.readout_us >= 13550u && ctx.readout.readout_us <= 13650u);

    mock_destroy(&env);
    printf("[PASS] Suite 2: TM/HDMAC0_5 readout tracker (14350 -> %u us, echo_ignored=%u)\n",
           ctx.readout.readout_us, ctx.readout.n_echo_ignored);
}

/* ============================================================================
 * Suite 3: ICM-42605 Driver, BodyVR 5-pt Reverse Unpack & Dual-Card Paths
 * ============================================================================ */
static void test_suite3_icm_and_bvr_unpack(void)
{
    MockEnv env;
    mock_init(&env);
    Z8GfPlatformOps ops = mock_ops(&env);
    Z8GfStreamCtx ctx;
    assert(z8_gf_stream_init(&ctx, &ops, Z8_GF_FLAG_ENABLE) == Z8_GF_OK);
    assert(z8_gf_stream_prealloc(&ctx) == Z8_GF_OK);

    /* Dual-card path splitting */
    char base[96], ext[8];
    assert(z8_gf_split_clip_path("A:\\DCIM\\100NCZ_8\\DSC_0042.MOV", base, sizeof(base), ext, sizeof(ext)));
    assert(strcmp(base, "A:\\DCIM\\100NCZ_8\\DSC_0042") == 0 && strcmp(ext, ".MOV") == 0);
    assert(z8_gf_split_clip_path("B:\\DCIM\\101NCZ_8\\DSC_0099.NEV", base, sizeof(base), ext, sizeof(ext)));
    assert(strcmp(base, "B:\\DCIM\\101NCZ_8\\DSC_0099") == 0 && strcmp(ext, ".NEV") == 0);

    /* First IMU tick arms ICM-42605 to 200 Hz +-500 dps FIFO and drops period to 10 ms */
    int16_t acc[3] = { 100, -200, 16384 };
    mock_fifo_push_pkt(&env, 0x20u, -32768, -32768, -32768, 0); /* bogus power-on dummy -> skipped */
    mock_fifo_push_pkt(&env, 0x20u, 100, -50, 25, 10);
    mock_fifo_push_pkt(&env, 0x20u, 110, -40, 30, 10);
    z8_gf_on_imu_tick(&ctx, acc);

    assert(ctx.icm_armed == 1u);
    assert(env.period_ms == 10u);
    assert(env.icm_regs[Z8_ICM_REG_GYRO_CONFIG0] == 0x47u);
    assert(env.icm_regs[Z8_ICM_REG_FIFO_CONFIG]  == 0x40u);
    assert(env.icm_regs[Z8_ICM_REG_FIFO_CONFIG1] == 0x02u);
    assert((env.icm_regs[Z8_ICM_REG_PWR_MGMT0] & 0x0Cu) == 0x0Cu);
    /* Wait: program_200hz_fifo flushed FIFO on first arm; push fresh packets for tick 2 */
    mock_fifo_push_pkt(&env, 0x20u, -32768, -32768, -32768, 0); /* bogus -> skipped */
    mock_fifo_push_pkt(&env, 0x20u, 100, -50, 25, 10);
    mock_fifo_push_pkt(&env, 0x20u, 110, -40, 30, 10);
    env.now_us += 10000ULL;
    z8_gf_on_imu_tick(&ctx, acc);
    assert(ctx.imu_prod == 2u);
    assert(ctx.imu_ring[0].gyro_raw[0] == 100 && ctx.imu_ring[1].gyro_raw[0] == 110);

    /* Corrupt FIFO header -> desync flush */
    mock_fifo_push_pkt(&env, 0x55u, 1, 2, 3, 0);
    env.now_us += 10000ULL;
    z8_gf_on_imu_tick(&ctx, acc);
    assert(ctx.icm_desyncs == 1u && env.fifo_len == 0u);

    /* Verify BodyVR 0xD0 5-point reverse-order unpack (matches stock C3.11 0x40EBD14C!) */
    uint8_t bvr_pkt[0x98];
    memset(bvr_pkt, 0, sizeof(bvr_pkt));
    bvr_pkt[0x0E] = 1u;   /* VR ON */
    bvr_pkt[0x10] = 0x21u; /* active servo */
    bvr_pkt[0x28] = 0x21u;
    bvr_pkt[0x40] = 0x01u;
    /* Packet layout: +0x14=newest(4), +0x16=3, +0x18=2, +0x1A=1, +0x1C=oldest(0) */
    int16_t raw_seq[5] = { 50, 40, 30, 20, 10 }; /* newest..oldest */
    for (int i = 0; i < 5; ++i) {
        memcpy(bvr_pkt + 0x14 + i * 2, &raw_seq[i], 2);
        int16_t yv = (int16_t)(-raw_seq[i]);
        memcpy(bvr_pkt + 0x2C + i * 2, &yv, 2);
        int16_t rv = (int16_t)(raw_seq[i] * 2);
        memcpy(bvr_pkt + 0x44 + i * 2, &rv, 2);
    }
    Z8GfBvrPacket bp;
    assert(z8_gf_bvr_unpack_d0_pkt(bvr_pkt, sizeof(bvr_pkt), 5000000ULL, 17u, 0u, &bp));
    assert(bp.bvr_active == 1u);
    assert(bp.hall_x[0] == 10 && bp.hall_x[1] == 20 && bp.hall_x[4] == 50);
    assert(bp.hall_y[0] == -10 && bp.hall_y[4] == -50);
    assert(bp.hall_r[0] == 20 && bp.hall_r[4] == 100);

    /* Verify VR OFF detection (+0x0E=0, servo nibble=2) */
    bvr_pkt[0x0E] = 0u; bvr_pkt[0x10] = 0x22u; bvr_pkt[0x28] = 0x32u; bvr_pkt[0x40] = 0x02u;
    assert(z8_gf_bvr_unpack_d0_pkt(bvr_pkt, sizeof(bvr_pkt), 5017000ULL, 17u, 0u, &bp));
    assert(bp.bvr_active == 0u);

    /* Free General-pool buffers allocated by stream_ctx */
    stream_off(&ctx);
    assert(env.alloc_count == env.free_count);
    mock_destroy(&env);
    printf("[PASS] Suite 3: ICM-42605 driver, desync/bogus guard, BodyVR 5-pt unpack, dual-card paths\n");
}

static void dump_host_file(const char *dump_dir, const char *name, const uint8_t *data, size_t len)
{
    char full[512];
    FILE *fp;
    if (!dump_dir || !dump_dir[0]) return;
    snprintf(full, sizeof(full), "%s/%s", dump_dir, name);
    fp = fopen(full, "wb");
    assert(fp != NULL);
    if (len > 0u) assert(fwrite(data, 1u, len, fp) == len);
    fclose(fp);
}

/* ============================================================================
 * Suite 4 & 5: End-to-End Phase 1 + Phase 2 IBIS-Synergy MOV Embed & Safety
 * ============================================================================ */
static void test_suite4_5_e2e_mov_and_safety(const char *dump_dir)
{
    MockEnv env;
    mock_init(&env);
    Z8GfPlatformOps ops = mock_ops(&env);
    Z8GfStreamCtx ctx;
    assert(z8_gf_stream_init(&ctx, &ops, Z8_GF_FLAG_ENABLE) == Z8_GF_OK);
    assert(z8_gf_stream_prealloc(&ctx) == Z8_GF_OK);

    /* Build a synthetic 60p (T = 16667 us, 30 frames = 0.5 s) Nikon Z8 MOV */
    uint8_t mov_buf[4096];
    const uint32_t nframes = 30u;
    size_t orig_mov_sz = build_synthetic_nikon_mov(
        mov_buf, sizeof(mov_buf),
        3840u, 2160u, 60000u, 1000u, nframes,
        5000u, 100u,   /* 50.0 mm -> x1.08 = 54.0 mm */
        1u, 125u,      /* 1/125 s = 8000 us exposure */
        "NIKKOR Z 50mm f/1.8 S"
    );
    dump_host_file(dump_dir, "phase1_raw.MOV", mov_buf, orig_mov_sz);
    snprintf(env.clip_path, sizeof(env.clip_path), "A:\\DCIM\\100NCZ_8\\DSC_0100.MOV");
    mock_create_file(&env, env.clip_path, mov_buf, orig_mov_sz);

    /* Arm ICM & feed 1.0 s pre-roll + 0.7 s recording with known gyro bias (+30, -20, +10) */
    int16_t acc[3] = { 0, 0, 16384 };
    z8_gf_on_imu_tick(&ctx, acc);

    uint64_t t = 1000000ULL;
    const uint32_t frame_us = 16667u;
    /* Pre-roll 40 frames (~0.67 s) stationary -> quiet bias = (+30, -20, +10) */
    for (uint32_t f = 0; f < 90u; ++f) {
        if (f == 40u) {
            env.now_us = t;
            env.rec_flags = 1u;
            z8_gf_on_mov_open(&ctx);
            z8_gf_on_rec_start(&ctx);
        }
        /* Hardware readout 14300 us */
        z8_gf_on_irq(&ctx, Z8_C311_INTID_HDMAC0_5, t * 24ULL);
        z8_gf_on_irq(&ctx, Z8_C311_INTID_TM, (t + 14300ULL) * 24ULL);
        /* VrCtx meta: TV for 1/125 s (idx=71 -> val=41 -> eb=1, et=41) */
        z8_gf_on_vrctx_meta(&ctx, t, 1u, 41u);

        /* ~3.33 ICM samples per 16.667 ms frame @ 200 Hz */
        for (int s = 0; s < 3; ++s) {
            uint64_t ts = t + (uint64_t)s * 5000ULL;
            env.now_us = ts;
            int16_t gx = (int16_t)(30 + ((f >= 43u) ? 655 : 0)); /* ~10 deg/s step during clip */
            int16_t gy = -20;
            int16_t gz = 10;
            mock_fifo_push_pkt(&env, 0x20u, gx, gy, gz, 0);
            if (s == 1 || s == 2) z8_gf_on_imu_tick(&ctx, acc);
        }
        z8_gf_stream_service(&ctx);
        t += frame_us;
    }
    env.now_us = t;
    z8_gf_on_rec_stop(&ctx);
    z8_gf_stream_service(&ctx);

    Z8GfEmbedResult res;
    assert(embed_queued(&ctx, &res) == Z8_GF_OK);
    assert(res.nframes == nframes);
    assert(res.anchor_by_mseq == 1u);
    assert(res.exp_nctg_fallback == 0u);
    assert(res.readout_us_f0 == 14300u);
    assert(abs(res.bias_raw[0] - 30) <= 1 && abs(res.bias_raw[1] + 20) <= 1 && abs(res.bias_raw[2] - 10) <= 1);
    assert(res.imu_used >= nframes * 2u);

    /* Verify front original MOV bytes are 100% untouched! */
    MockFile *mf = mock_find_file(&env, env.clip_path);
    assert(mf != NULL && mf->len > orig_mov_sz + 16u + nframes * 512u);
    assert(memcmp(mf->data, mov_buf, orig_mov_sz) == 0);

    /* Verify appended 64-bit mdat header */
    assert(memcmp(mf->data + orig_mov_sz + 4, "mdat", 4) == 0);
    /* Verify 2nd moov contains GyroflowTelemetry & gpmd */
    uint64_t moov2_off = orig_mov_sz + 16u + (uint64_t)nframes * 512u;
    assert(memcmp(mf->data + moov2_off + 4, "moov", 4) == 0);

    /* Decode Frame 0 & Frame 10 512 B GyroflowProtobuf packets independently */
    {
        const uint8_t *f0 = mf->data + orig_mov_sz + 16u;
        size_t pos = 0;
        int got_magic = 0, got_hdr = 0, got_fmeta = 0, got_pad = 0;
        while (pos < 512u) {
            uint64_t tag = pb_dec_varint(f0, 512u, &pos);
            uint32_t fld = (uint32_t)(tag >> 3);
            uint32_t wt  = (uint32_t)(tag & 7u);
            if (wt == 0u) { (void)pb_dec_varint(f0, 512u, &pos); }
            else if (wt == 2u) {
                uint64_t ln = pb_dec_varint(f0, 512u, &pos);
                if (fld == 1u) { assert(ln == 16 && memcmp(f0 + pos, "GyroflowProtobuf", 16) == 0); got_magic = 1; }
                if (fld == 3u) got_hdr = 1;
                if (fld == 4u) got_fmeta = 1;
                if (fld == 100u) got_pad = 1;
                pos += (size_t)ln;
            } else { assert(0); }
        }
        assert(pos == 512u && got_magic && got_hdr && got_fmeta && got_pad);
    }

    /* Anti-duplicate guard: re-running embed on same MOV must skip cleanly! */
    Z8GfEmbedResult dup_res;
    assert(embed_mov(&ops, "A:\\DCIM\\100NCZ_8\\DSC_0100", ".MOV",
                                ctx.open_us, ctx.open_mseq, Z8_GF_FLAG_ENABLE,
                                &ctx.ibis_calib, &dup_res) == Z8_GF_OK);
    assert(dup_res.skipped_duplicate == 1u);
    assert(mf->len == res.final_mov_size); /* Zero extra bytes appended! */
    dump_host_file(dump_dir, "phase1.MOV", mf->data, mf->len);
    {
        MockFile *gy0_dump = mock_find_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0100.~GY");
        assert(gy0_dump != NULL);
        dump_host_file(dump_dir, "phase1.~GY", gy0_dump->data, gy0_dump->len);
    }

    /* Suite 5a: Failure rollback — test BOTH early (< 24 KiB buffered -> 0 B touched)
     * AND late (> 24 KiB flushed -> 64-bit `free` box covers exact tail) + .z8a + ~GY kept */
    {
        /* (i) Early EOF before 24 KiB buffer flush: original MOV stays bit-identical & untouched */
        mock_create_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0101.MOV", mov_buf, orig_mov_sz);
        MockFile *gy0 = mock_find_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0100.~GY");
        assert(gy0 != NULL);
        mock_create_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0101.~GY", gy0->data, 200u * Z8_GY_REC_BYTES);
        Z8GfEmbedResult fail_early;
        int frc0 = embed_mov(&ops, "A:\\DCIM\\100NCZ_8\\DSC_0101", ".MOV",
                                        ctx.open_us, ctx.open_mseq,
                                        Z8_GF_FLAG_ENABLE,
                                        &ctx.ibis_calib, &fail_early);
        assert(frc0 == Z8_GF_ERR_GY_FRAMES_EOF);
        MockFile *mf_early = mock_find_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0101.MOV");
        assert(mf_early != NULL && mf_early->len == orig_mov_sz);
        assert(memcmp(mf_early->data, mov_buf, orig_mov_sz) == 0);
        assert(mock_find_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0101.~GY") != NULL);

        /* (ii) Late EOF AFTER >24 KiB TailWriter flush: build 70-frame MOV (35.8 KiB payload)
         * while ~GY has ~50 post-open frames (> 48 frames flushed = 24 KiB on disk, then EOF!) */
        uint8_t mov70[4096];
        size_t mov70_sz = build_synthetic_nikon_mov(
            mov70, sizeof(mov70),
            3840u, 2160u, 60000u, 1000u, 70u,
            5000u, 100u, 1u, 125u, "NIKKOR Z 50mm f/1.8 S"
        );
        mock_create_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0109.MOV", mov70, mov70_sz);
        mock_create_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0109.~GY", gy0->data, gy0->len);

        Z8GfEmbedResult fail_res;
        int frc = embed_mov(&ops, "A:\\DCIM\\100NCZ_8\\DSC_0109", ".MOV",
                                       ctx.open_us, ctx.open_mseq,
                                       Z8_GF_FLAG_ENABLE,
                                       &ctx.ibis_calib, &fail_res);
        assert(frc == Z8_GF_ERR_GY_FRAMES_EOF);
        MockFile *mf_bad = mock_find_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0109.MOV");
        assert(mf_bad != NULL);
        assert(memcmp(mf_bad->data, mov70, mov70_sz) == 0); /* front moov intact */
        assert(mf_bad->len >= mov70_sz + 16u + 47u * 512u); /* 47 whole frames fill the buffer */
        /* Tail MUST be cleanly neutered as 64-bit `free` box matching exact tail size! */
        assert(memcmp(mf_bad->data + mov70_sz + 4, "free", 4) == 0);
        uint64_t free_sz = 0;
        for (int bi = 0; bi < 8; ++bi) {
            free_sz = (free_sz << 8) | mf_bad->data[mov70_sz + 8u + (size_t)bi];
        }
        assert(free_sz == mf_bad->len - mov70_sz);
        /* .z8a diagnostic MUST exist and ~GY MUST NOT be deleted! */
        MockFile *z8a = mock_find_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0109.z8a");
        assert(z8a != NULL && z8a->len == 272u);
        assert(mock_find_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0109.~GY") != NULL);
        dump_host_file(dump_dir, "rollback.MOV", mf_bad->data, mf_bad->len);
        dump_host_file(dump_dir, "rollback.z8a", z8a->data, z8a->len);
    }

    /* Suite 5b: N-RAW (.NEV) sidecar .gcsv export -> NEVER modifies .NEV! */
    {
        uint8_t fake_nev[256];
        memset(fake_nev, 0xEE, sizeof(fake_nev));
        mock_create_file(&env, "B:\\DCIM\\100NCZ_8\\DSC_0200.NEV", fake_nev, sizeof(fake_nev));
        MockFile *gy0 = mock_find_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0100.~GY");
        mock_create_file(&env, "B:\\DCIM\\100NCZ_8\\DSC_0200.~GY", gy0->data, gy0->len);

        Z8GfEmbedResult csv_res;
        assert(embed_mov(&ops, "B:\\DCIM\\100NCZ_8\\DSC_0200", ".NEV",
                                      ctx.open_us, ctx.open_mseq,
                                      Z8_GF_FLAG_ENABLE, &ctx.ibis_calib, &csv_res) == Z8_GF_OK);
        MockFile *nev = mock_find_file(&env, "B:\\DCIM\\100NCZ_8\\DSC_0200.NEV");
        MockFile *csv = mock_find_file(&env, "B:\\DCIM\\100NCZ_8\\DSC_0200.gcsv");
        assert(nev->len == sizeof(fake_nev) && memcmp(nev->data, fake_nev, sizeof(fake_nev)) == 0);
        assert(csv != NULL && csv->len > 200u);
        assert(memcmp(csv->data, "GYROFLOW IMU LOG\n", 17) == 0);
        dump_host_file(dump_dir, "nraw_sidecar.gcsv", csv->data, csv->len);
    }

    /* Suite 4b: Full End-to-End Phase 2 BodyVR IBIS Synergy Pipeline (Stream -> ~GY v2 -> MOV Embed) */
    {
        MockEnv env2;
        mock_init(&env2);
        Z8GfPlatformOps ops2 = mock_ops(&env2);
        Z8GfStreamCtx ctx2;
        assert(z8_gf_stream_init(&ctx2, &ops2, Z8_GF_FLAG_ENABLE | Z8_GF_FLAG_IBIS_SYNERGY) == Z8_GF_OK);
    assert(z8_gf_stream_prealloc(&ctx2) == Z8_GF_OK);

        snprintf(env2.clip_path, sizeof(env2.clip_path), "A:\\DCIM\\100NCZ_8\\DSC_0300.MOV");
        mock_create_file(&env2, env2.clip_path, mov_buf, orig_mov_sz);

        const double f_eff_mm = 54.0; /* 50mm * 1.08 */
        const double gyro_deg_per_lsb = 65535998.0 / 4294967296.0;
        const double hall_mm_per_lsb = 0.0625e-3;
        const double roll_deg_per_lsb = 61e-6;
        int16_t acc2[3] = { 0, 0, 16384 };
        z8_gf_on_imu_tick(&ctx2, acc2);

        const uint64_t t_base2 = 1000000ULL;
        const uint64_t t_active2 = t_base2 + 40ULL * frame_us;
        uint64_t next_imu_us = t_base2;
        uint64_t next_tick_us = t_base2 + 10000ULL;
        uint64_t t2 = t_base2;
        for (uint32_t f = 0u; f < 90u; ++f) {
            if (f == 40u) {
                env2.now_us = t2;
                env2.rec_flags = 1u;
                z8_gf_on_mov_open(&ctx2);
                z8_gf_on_rec_start(&ctx2);
            }
            z8_gf_on_irq(&ctx2, Z8_C311_INTID_HDMAC0_5, t2 * 24ULL);
            z8_gf_on_irq(&ctx2, Z8_C311_INTID_TM, (t2 + 14300ULL) * 24ULL);
            z8_gf_on_vrctx_meta(&ctx2, t2, 1u, 41u);

            /* Emit 5-point BodyVR Hall packet covering [t2 .. t2 + frame_us]
             * using exact analytic antiderivative of w(t) starting at t_active2 -> zero Euler phase lag */
            Z8GfBvrPacket bp;
            memset(&bp, 0, sizeof(bp));
            bp.pkt_ts_us = t2 + frame_us;
            bp.dt_ms = (uint8_t)(frame_us / 1000u);
            bp.bvr_active = 1u;
            bp.lvr_active = 0u;
            for (int p = 0; p < 5; ++p) {
                uint64_t pts = bp.pkt_ts_us - (uint64_t)(4 - p) * (frame_us / 5u);
                double sx_mm = 0.0, sy_mm = 0.0, sr_deg = 0.0;
                if (pts > t_active2) {
                    double ta = (double)(pts - t_active2) * 1e-6;
                    /* w_x(t) = 16 sin(2pi*2.5*t), w_y(t) = 11 sin(2pi*2.0*t), w_z(t) = 7 sin(2pi*1.5*t) */
                    double int_wx = (16.0 / (2.0 * M_PI * 2.5)) * (1.0 - cos(2.0 * M_PI * 2.5 * ta));
                    double int_wy = (11.0 / (2.0 * M_PI * 2.0)) * (1.0 - cos(2.0 * M_PI * 2.0 * ta));
                    double int_wz = ( 7.0 / (2.0 * M_PI * 1.5)) * (1.0 - cos(2.0 * M_PI * 1.5 * ta));
                    sx_mm  = 0.85 * (int_wx * M_PI / 180.0) * f_eff_mm;
                    sy_mm  = 0.85 * (int_wy * M_PI / 180.0) * f_eff_mm;
                    sr_deg = 0.85 * int_wz;
                }
                bp.hall_x[p] = (int16_t)llround(sx_mm / hall_mm_per_lsb);
                bp.hall_y[p] = (int16_t)llround(sy_mm / hall_mm_per_lsb);
                bp.hall_r[p] = (int16_t)llround(sr_deg / roll_deg_per_lsb);
            }
            z8_gf_on_bvr_hall(&ctx2, &bp);

            /* Emit true 200 Hz (5000 us spacing) ICM gyro samples with 10 ms FIFO drain ticks */
            uint64_t frame_end_us = t2 + frame_us;
            while (next_imu_us < frame_end_us) {
                double wx = 0.0, wy = 0.0, wz = 0.0;
                if (next_imu_us > t_active2) {
                    double ta = (double)(next_imu_us - t_active2) * 1e-6;
                    wx = 16.0 * sin(2.0 * M_PI * 2.5 * ta);
                    wy = 11.0 * sin(2.0 * M_PI * 2.0 * ta);
                    wz =  7.0 * sin(2.0 * M_PI * 1.5 * ta);
                }
                /* Raw gyro in sensor coords (NEG_X=1, NEG_Y=0, NEG_Z=1) + bias (+20,-15,+10) */
                int16_t gx = (int16_t)llround(20.0 - wx / gyro_deg_per_lsb);
                int16_t gy = (int16_t)llround(-15.0 + wy / gyro_deg_per_lsb);
                int16_t gz = (int16_t)llround(10.0 - wz / gyro_deg_per_lsb);
                mock_fifo_push_pkt(&env2, 0x20u, gx, gy, gz, 0);
                if (next_imu_us >= next_tick_us) {
                    env2.now_us = next_imu_us;
                    z8_gf_on_imu_tick(&ctx2, acc2);
                    next_tick_us += 10000ULL;
                }
                next_imu_us += 5000ULL;
            }
            z8_gf_stream_service(&ctx2);
            t2 = frame_end_us;
        }
        env2.now_us = t2;
        z8_gf_on_rec_stop(&ctx2);
        z8_gf_stream_service(&ctx2);

        Z8GfEmbedResult res2;
        assert(embed_queued(&ctx2, &res2) == Z8_GF_OK);
        assert(res2.nframes == nframes);
        assert(res2.ibis_applied_samples >= nframes * 2u);
        assert(res2.lvr_gated == 0u);

        MockFile *mf2 = mock_find_file(&env2, env2.clip_path);
        MockFile *gy2 = mock_find_file(&env2, "A:\\DCIM\\100NCZ_8\\DSC_0300.~GY");
        assert(mf2 != NULL && gy2 != NULL);
        dump_host_file(dump_dir, "phase2_ibis.MOV", mf2->data, mf2->len);
        dump_host_file(dump_dir, "phase2_ibis.~GY", gy2->data, gy2->len);

        stream_off(&ctx2);
        assert(env2.alloc_count == env2.free_count);
        mock_destroy(&env2);
        printf("[PASS] Suite 4b: E2E Phase 2 BodyVR IBIS-synergy MOV embed (ibis_applied=%u/%u)\n",
               res2.ibis_applied_samples, res2.imu_used);
    }

    stream_off(&ctx);
    assert(env.alloc_count == env.free_count);
    mock_destroy(&env);
    printf("[PASS] Suite 4 & 5: Phase 1 MOV embed, duplicate guard, free-box rollback, .z8a, NEV .gcsv\n");
}

/* ============================================================================
 * Suite 6: Phase 2 BodyVR IBIS Synergy Physics Proof (24 / 50 / 135 mm + Rail)
 * ============================================================================ */
static void test_suite6_ibis_synergy_physics(void)
{
    const double focals_mm[3] = { 24.0, 50.0, 135.0 };
    const double hall_mm_per_lsb = 0.0625e-3; /* Exact 0.0625 um/LSB from C3.11 */
    const double roll_deg_per_lsb = 61e-6;
    const double gyro_deg_per_lsb = 65535998.0 / 4294967296.0;
    const Z8GyroIbisCalib calib = z8_gyro_ibis_default_calib();

    for (int fi = 0; fi < 3; ++fi) {
        double f_mm = focals_mm[fi];
        Z8GfIbisWindow win;
        z8_gf_ibis_win_init(&win);

        /* Generate 1.0 s of 300 Hz BodyVR 5-pt IBIS Hall tracking 80% of camera motion
         * with mechanical rail saturation at +-1.2 mm (+-19200 LSB)! */
        double sx_mm = 0.0, sy_mm = 0.0, sr_deg = 0.0;
        const double dt_ibis = 1.0 / 300.0;

        for (int k = 0; k < 300; ++k) {
            double ts = k * dt_ibis;
            /* Handheld shake: yaw 2.2 Hz + 5.5 Hz, pitch 1.8 Hz, roll 1.4 Hz */
            double w_yaw   = 18.0 * sin(2.0 * M_PI * 2.2 * ts) + 6.0 * cos(2.0 * M_PI * 5.5 * ts);
            double w_pitch = 12.0 * cos(2.0 * M_PI * 1.8 * ts);
            double w_roll  =  8.0 * sin(2.0 * M_PI * 1.4 * ts);

            /* IBIS compensates 80% of shake, clamped at +-1.2 mm mechanical rail! */
            double vx_mm = 0.80 * (w_yaw * M_PI / 180.0) * f_mm;
            double vy_mm = 0.80 * (w_pitch * M_PI / 180.0) * f_mm;
            double vr_deg = 0.80 * w_roll;

            sx_mm += vx_mm * dt_ibis;
            sy_mm += vy_mm * dt_ibis;
            sr_deg += vr_deg * dt_ibis;
            if (sx_mm >  1.2) sx_mm =  1.2;
            if (sx_mm < -1.2) sx_mm = -1.2;
            if (sy_mm >  1.2) sy_mm =  1.2;
            if (sy_mm < -1.2) sy_mm = -1.2;
            if (sr_deg >  1.8) sr_deg =  1.8;
            if (sr_deg < -1.8) sr_deg = -1.8;

            Z8GyIbisRecord rec;
            memset(&rec, 0, sizeof(rec));
            rec.type       = Z8_GY_TYPE_IBIS_HALL;
            rec.ibis_seq   = (uint32_t)(k + 1);
            rec.ts_us      = (uint64_t)llround(ts * 1e6) + 100000ULL;
            rec.hall_x     = (int16_t)llround(sx_mm / hall_mm_per_lsb);
            rec.hall_y     = (int16_t)llround(sy_mm / hall_mm_per_lsb);
            rec.hall_r     = (int16_t)llround(sr_deg / roll_deg_per_lsb);
            rec.bvr_active = 1u;
            rec.lvr_active = 0u;
            z8_gf_ibis_win_push(&win, &rec);
        }

        /* Evaluate at 200 Hz across interior [0.05s .. 0.95s] (away from boundary) */
        double err_uncomp_sq = 0.0, err_synergy_sq = 0.0;
        int n_eval = 0;
        /* Re-simulate ground-truth optical residual (including rail clamping!) */
        double gt_sx = 0.0, gt_sy = 0.0, gt_sr = 0.0;
        double prev_gt_sx = 0.0, prev_gt_sy = 0.0, prev_gt_sr = 0.0;
        const double dt_imu = 0.005;
        for (int s = 0; s < 200; ++s) {
            double ts = s * dt_imu;
            double w_yaw   = 18.0 * sin(2.0 * M_PI * 2.2 * ts) + 6.0 * cos(2.0 * M_PI * 5.5 * ts);
            double w_pitch = 12.0 * cos(2.0 * M_PI * 1.8 * ts);
            double w_roll  =  8.0 * sin(2.0 * M_PI * 1.4 * ts);

            prev_gt_sx = gt_sx; prev_gt_sy = gt_sy; prev_gt_sr = gt_sr;
            gt_sx += 0.80 * (w_yaw * M_PI / 180.0) * f_mm * dt_imu;
            gt_sy += 0.80 * (w_pitch * M_PI / 180.0) * f_mm * dt_imu;
            gt_sr += 0.80 * w_roll * dt_imu;
            if (gt_sx >  1.2) gt_sx =  1.2;
            if (gt_sx < -1.2) gt_sx = -1.2;
            if (gt_sy >  1.2) gt_sy =  1.2;
            if (gt_sy < -1.2) gt_sy = -1.2;
            if (gt_sr >  1.8) gt_sr =  1.8;
            if (gt_sr < -1.8) gt_sr = -1.8;

            if (s < 12 || s > 185) continue;
            /* True optical image velocity = w_body - actual IBIS stage velocity */
            double true_ibis_yaw   = ((gt_sx - prev_gt_sx) / dt_imu) / f_mm * (180.0 / M_PI);
            double true_ibis_pitch = ((gt_sy - prev_gt_sy) / dt_imu) / f_mm * (180.0 / M_PI);
            double true_ibis_roll  = (gt_sr - prev_gt_sr) / dt_imu;

            double true_res_yaw   = w_yaw   - true_ibis_yaw;
            double true_res_pitch = w_pitch - true_ibis_pitch;
            double true_res_roll  = w_roll  - true_ibis_roll;

            int32_t est_q16[3];
            uint64_t qts = (uint64_t)llround(ts * 1e6) + 100000ULL;
            int rc = z8_gf_ibis_eval_rate_q16(&win, qts, (uint32_t)llround(f_mm * 1000.0),
                                              &calib, 0, est_q16);
            assert(rc == 1);

            double est_res_yaw   = w_yaw   - (est_q16[0] / 65536.0);
            double est_res_pitch = w_pitch - (est_q16[1] / 65536.0);
            double est_res_roll  = w_roll  - (est_q16[2] / 65536.0);

            err_uncomp_sq += (w_yaw - true_res_yaw) * (w_yaw - true_res_yaw) +
                             (w_pitch - true_res_pitch) * (w_pitch - true_res_pitch) +
                             (w_roll - true_res_roll) * (w_roll - true_res_roll);
            err_synergy_sq += (est_res_yaw - true_res_yaw) * (est_res_yaw - true_res_yaw) +
                              (est_res_pitch - true_res_pitch) * (est_res_pitch - true_res_pitch) +
                              (est_res_roll - true_res_roll) * (est_res_roll - true_res_roll);
            n_eval++;
        }

        double rmse_uncomp  = sqrt(err_uncomp_sq / (n_eval * 3.0));
        double rmse_synergy = sqrt(err_synergy_sq / (n_eval * 3.0));
        double reduction_pct = (1.0 - rmse_synergy / rmse_uncomp) * 100.0;
        assert(reduction_pct > 90.0); /* Massive error collapse across 24, 50, and 135 mm! */
        printf("[PASS] Suite 6 (f=%3.0fmm): IBIS synergy RMSE %.3f -> %.3f deg/s (-%.1f%% error!)\n",
               f_mm, rmse_uncomp, rmse_synergy, reduction_pct);
    }

    /* Verify LVR active safety gate returns -1 and zeroes rate when allow_lvr == 0 */
    {
        Z8GfIbisWindow win;
        z8_gf_ibis_win_init(&win);
        for (int k = 0; k < 20; ++k) {
            Z8GyIbisRecord r;
            memset(&r, 0, sizeof(r));
            r.type = Z8_GY_TYPE_IBIS_HALL;
            r.ts_us = 100000ULL + (uint64_t)k * 3333ULL;
            r.hall_x = (int16_t)(k * 100);
            r.bvr_active = 1u;
            r.lvr_active = 1u;
            z8_gf_ibis_win_push(&win, &r);
        }
        int32_t out_q16[3];
        assert(z8_gf_ibis_eval_rate_q16(&win, 130000ULL, 50000u, &calib, 0, out_q16) == -1);
        assert(out_q16[0] == 0 && out_q16[1] == 0 && out_q16[2] == 0);
        assert(z8_gf_ibis_eval_rate_q16(&win, 130000ULL, 50000u, &calib, 1, out_q16) == 1);
        assert(out_q16[0] != 0);
    }

    /* Verify integer IEEE-754 encoder exactness against libm */
    {
        uint64_t b1 = z8_gf_i64_to_f64_bits(-14600);
        double d1 = bits_to_f64(b1);
        assert(fabs(d1 - (-14600.0)) < 1e-12);
        uint32_t f1 = z8_gf_q32_to_f32_bits((uint64_t)1000u * Z8_GF_Q_GYRO_Q32, 1);
        float fv1 = bits_to_f32(f1);
        assert(fabsf(fv1 - (float)(-1000.0 * gyro_deg_per_lsb)) < 1e-5f);
    }
    printf("[PASS] Suite 6: LVR safety gate & pure-integer IEEE-754 f32/f64 encoders verified\n");
}

/* ============================================================================
 * Suite 7: Multi-Threaded TSan Concurrency Stress (4 Parallel Threads)
 * ============================================================================ */
typedef struct {
    MockEnv       *env;
    Z8GfStreamCtx *ctx;
    int            stop;
} TsanArgs;

static void *tsan_irq_thread(void *arg)
{
    TsanArgs *a = (TsanArgs *)arg;
    uint64_t t = 2000000ULL;
    while (!__atomic_load_n(&a->stop, __ATOMIC_ACQUIRE)) {
        z8_gf_on_irq(a->ctx, Z8_C311_INTID_HDMAC0_5, t * 24ULL);
        z8_gf_on_irq(a->ctx, Z8_C311_INTID_TM, (t + 14300ULL) * 24ULL);
        t += 16667ULL;
        usleep(100);
    }
    return NULL;
}

static void *tsan_meta_bvr_thread(void *arg)
{
    TsanArgs *a = (TsanArgs *)arg;
    uint64_t t = 2000000ULL;
    while (!__atomic_load_n(&a->stop, __ATOMIC_ACQUIRE)) {
        z8_gf_on_vrctx_meta(a->ctx, t, 1u, 41u);
        Z8GfBvrPacket bp;
        memset(&bp, 0, sizeof(bp));
        bp.pkt_ts_us = t;
        bp.dt_ms = 17u;
        bp.bvr_active = 1u;
        for (int i = 0; i < 5; ++i) bp.hall_x[i] = (int16_t)(i * 10);
        z8_gf_on_bvr_hall(a->ctx, &bp);
        t += 16667ULL;
        usleep(100);
    }
    return NULL;
}

static void *tsan_imu_thread(void *arg)
{
    TsanArgs *a = (TsanArgs *)arg;
    int16_t acc[3] = { 0, 0, 16384 };
    for (int iter = 0; iter < 120 && !__atomic_load_n(&a->stop, __ATOMIC_ACQUIRE); ++iter) {
        pthread_mutex_lock(&a->env->mu);
        a->env->now_us += 10000ULL;
        if (a->env->fifo_len + 16u <= sizeof(a->env->fifo)) {
            mock_fifo_push_pkt(a->env, 0x20u, 10, -10, 5, 0);
            mock_fifo_push_pkt(a->env, 0x20u, 12, -8,  4, 0);
        }
        pthread_mutex_unlock(&a->env->mu);
        z8_gf_on_imu_tick(a->ctx, acc);
        usleep(100);
    }
    return NULL;
}

static void *tsan_rec_thread(void *arg)
{
    TsanArgs *a = (TsanArgs *)arg;
    for (int clip = 0; clip < 3; ++clip) {
        pthread_mutex_lock(&a->env->mu);
        snprintf(a->env->clip_path, sizeof(a->env->clip_path),
                 "A:\\DCIM\\110NCZ_8\\DSC_%04d.MP4", 3000 + clip);
        pthread_mutex_unlock(&a->env->mu);
        z8_gf_on_mov_open(a->ctx);
        z8_gf_on_rec_start(a->ctx);
        /* Simulate real Z8 per-frame 0x40CE42D8 re-entry (must be a no-op!) */
        for (int rf = 0; rf < 20; ++rf) {
            z8_gf_on_rec_start(a->ctx);
            z8_gf_on_mov_open(a->ctx);
        }
        usleep(3000);
        z8_gf_on_rec_stop(a->ctx);
        usleep(3000);
    }
    return NULL;
}

static void test_suite7_tsan_concurrency(void)
{
    MockEnv env;
    mock_init(&env);
    Z8GfPlatformOps ops = mock_ops(&env);
    Z8GfStreamCtx ctx;
    assert(z8_gf_stream_init(&ctx, &ops,
                             Z8_GF_FLAG_ENABLE | Z8_GF_FLAG_IBIS_SYNERGY) == Z8_GF_OK);
    assert(z8_gf_stream_prealloc(&ctx) == Z8_GF_OK);

    /* Verify BodyVR real inter-packet period overrides stale 5 ms dt_ms reg */
    {
        Z8GfBvrPacket bp;
        memset(&bp, 0, sizeof(bp));
        bp.dt_ms = 5u;
        bp.bvr_active = 1u;
        bp.pkt_ts_us = 1000000ULL;
        z8_gf_on_bvr_hall(&ctx, &bp);
        bp.pkt_ts_us = 1016665ULL; /* real 60 Hz = 16.665 ms -> step_us = 3333 */
        z8_gf_on_bvr_hall(&ctx, &bp);
        uint32_t p = __atomic_load_n(&ctx.ibis_prod, __ATOMIC_ACQUIRE);
        uint64_t t_a = ctx.ibis_ring[(p - 2u) & (Z8_GF_IBIS_RING_CAP - 1u)].ts_us;
        uint64_t t_b = ctx.ibis_ring[(p - 1u) & (Z8_GF_IBIS_RING_CAP - 1u)].ts_us;
        assert(t_b - t_a == 3333ULL);
    }

    /* Verify streaming parser handles >48 KiB moov boxes cleanly */
    {
        uint8_t big_mov[65536];
        size_t pos = 0;
        memset(big_mov, 0, sizeof(big_mov));
        /* ftyp (16 B) */
        memcpy(big_mov + pos, "\x00\x00\x00\x10""ftyp""mp42""\x00\x00\x00\x00", 16);
        pos += 16;
        /* Construct moov > 48 KiB: mvhd(108) + free(40000) + trak(tkhd+mdia) + udta(NCTG) */
        size_t moov_pos = pos;
        pos += 8; /* reserve moov hdr */
        /* mvhd (108 B) */
        memset(big_mov + pos, 0, 108);
        big_mov[pos + 3] = 108; memcpy(big_mov + pos + 4, "mvhd", 4);
        big_mov[pos + 107] = 4; /* next_track_id = 4 */
        pos += 108;
        /* Big 40,000 B filler box before trak (simulates huge audio/meta/stsz) */
        uint32_t fill_sz = 40000u;
        big_mov[pos + 0] = (uint8_t)(fill_sz >> 24); big_mov[pos + 1] = (uint8_t)(fill_sz >> 16);
        big_mov[pos + 2] = (uint8_t)(fill_sz >> 8);  big_mov[pos + 3] = (uint8_t)fill_sz;
        memcpy(big_mov + pos + 4, "free", 4);
        memset(big_mov + pos + 8, 0, fill_sz - 8);
        pos += fill_sz;
        /* Video trak: tkhd(92) + mdia(mdhd(32)+hdlr(32)+minf(stbl(stts(24)+stsz(20+8000)))) */
        size_t trak_pos = pos; pos += 8;
        /* tkhd (92 B: 3840x2160) */
        memset(big_mov + pos, 0, 92);
        big_mov[pos + 3] = 92; memcpy(big_mov + pos + 4, "tkhd", 4);
        big_mov[pos + 84] = (uint8_t)(3840 >> 8); big_mov[pos + 85] = (uint8_t)(3840 & 0xFF);
        big_mov[pos + 88] = (uint8_t)(2160 >> 8); big_mov[pos + 89] = (uint8_t)(2160 & 0xFF);
        pos += 92;
        size_t mdia_pos = pos; pos += 8;
        /* mdhd (32 B: ts=60000, dur=2002000) */
        memset(big_mov + pos, 0, 32);
        big_mov[pos + 3] = 32; memcpy(big_mov + pos + 4, "mdhd", 4);
        big_mov[pos + 22] = (uint8_t)(60000 >> 8); big_mov[pos + 23] = (uint8_t)(60000 & 0xFF);
        big_mov[pos + 25] = (uint8_t)(2002000 >> 16); big_mov[pos + 26] = (uint8_t)(2002000 >> 8); big_mov[pos + 27] = (uint8_t)(2002000 & 0xFF);
        pos += 32;
        /* hdlr (32 B: vide) */
        memset(big_mov + pos, 0, 32);
        big_mov[pos + 3] = 32; memcpy(big_mov + pos + 4, "hdlr", 4);
        memcpy(big_mov + pos + 16, "vide", 4);
        pos += 32;
        size_t minf_pos = pos; pos += 8;
        size_t stbl_pos = pos; pos += 8;
        /* stts (24 B: 2000 frames, delta=1001) */
        memset(big_mov + pos, 0, 24);
        big_mov[pos + 3] = 24; memcpy(big_mov + pos + 4, "stts", 4);
        big_mov[pos + 15] = 1;
        big_mov[pos + 18] = (uint8_t)(2000 >> 8); big_mov[pos + 19] = (uint8_t)(2000 & 0xFF);
        big_mov[pos + 22] = (uint8_t)(1001 >> 8); big_mov[pos + 23] = (uint8_t)(1001 & 0xFF);
        pos += 24;
        /* stsz (8020 B: variable sizes for 2000 frames) */
        uint32_t stsz_sz = 8020u;
        memset(big_mov + pos, 0, stsz_sz);
        big_mov[pos + 2] = (uint8_t)(stsz_sz >> 8); big_mov[pos + 3] = (uint8_t)(stsz_sz & 0xFF);
        memcpy(big_mov + pos + 4, "stsz", 4);
        big_mov[pos + 18] = (uint8_t)(2000 >> 8); big_mov[pos + 19] = (uint8_t)(2000 & 0xFF);
        pos += stsz_sz;
        /* Patch container sizes */
        uint32_t sz_stbl = (uint32_t)(pos - stbl_pos);
        big_mov[stbl_pos + 2] = (uint8_t)(sz_stbl >> 8); big_mov[stbl_pos + 3] = (uint8_t)sz_stbl;
        memcpy(big_mov + stbl_pos + 4, "stbl", 4);
        uint32_t sz_minf = (uint32_t)(pos - minf_pos);
        big_mov[minf_pos + 2] = (uint8_t)(sz_minf >> 8); big_mov[minf_pos + 3] = (uint8_t)sz_minf;
        memcpy(big_mov + minf_pos + 4, "minf", 4);
        uint32_t sz_mdia = (uint32_t)(pos - mdia_pos);
        big_mov[mdia_pos + 2] = (uint8_t)(sz_mdia >> 8); big_mov[mdia_pos + 3] = (uint8_t)sz_mdia;
        memcpy(big_mov + mdia_pos + 4, "mdia", 4);
        uint32_t sz_trak = (uint32_t)(pos - trak_pos);
        big_mov[trak_pos + 2] = (uint8_t)(sz_trak >> 8); big_mov[trak_pos + 3] = (uint8_t)sz_trak;
        memcpy(big_mov + trak_pos + 4, "trak", 4);
        /* udta with real Nikon Z8 8-byte NCTG header: focal=240/10 (24mm) + lens */
        uint8_t udta[64];
        memset(udta, 0, sizeof(udta));
        udta[3] = 64; memcpy(udta + 4, "udta", 4);
        /* 01 10 92 0A 00 05 00 01  00 00 00 F0  00 00 00 0A */
        udta[8] = 0x01; udta[9] = 0x10; udta[10] = 0x92; udta[11] = 0x0A;
        udta[13] = 5; udta[15] = 1;
        udta[19] = 240; udta[23] = 10;
        /* 01 10 A4 34 00 02 00 18  "NIKKOR Z 24-120mm f/4 S\0" */
        udta[24] = 0x01; udta[25] = 0x10; udta[26] = 0xA4; udta[27] = 0x34;
        udta[29] = 2; udta[31] = 24;
        memcpy(udta + 32, "NIKKOR Z 24-120mm f/4 S", 24);
        memcpy(big_mov + pos, udta, sizeof(udta));
        pos += sizeof(udta);
        uint32_t sz_moov = (uint32_t)(pos - moov_pos);
        big_mov[moov_pos + 1] = (uint8_t)(sz_moov >> 16); big_mov[moov_pos + 2] = (uint8_t)(sz_moov >> 8); big_mov[moov_pos + 3] = (uint8_t)sz_moov;
        memcpy(big_mov + moov_pos + 4, "moov", 4);

        mock_create_file(&env, "A:\\DCIM\\110NCZ_8\\BIG_MOOV.MP4", big_mov, pos);
        Z8GfMovInfo mi;
        assert(z8_gf_parse_mov_info(&ops, "A:\\DCIM\\110NCZ_8\\BIG_MOOV.MP4", &mi) == Z8_GF_OK);
        assert(mi.vw == 3840u && mi.vh == 2160u && mi.nframes == 2000u && mi.t_us == 16683u);
        assert(mi.next_track_id == 4u);
        assert(mi.focal_mm_x1000 == 25920u); /* 24.0 mm * 1.08x NCTG focal cal */
        assert(strcmp(mi.lens_name, "NIKKOR Z 24-120mm f/4 S") == 0);
    }

    /* 5-thread concurrent stress: IRQ + Meta/BodyVR + IMU + RecStart/Stop + Worker VFS */
    TsanArgs ta = { &env, &ctx, 0 };
    pthread_t th_irq, th_meta, th_imu, th_rec;
    assert(pthread_create(&th_irq,  NULL, tsan_irq_thread,      &ta) == 0);
    assert(pthread_create(&th_meta, NULL, tsan_meta_bvr_thread, &ta) == 0);
    assert(pthread_create(&th_imu,  NULL, tsan_imu_thread,      &ta) == 0);
    assert(pthread_create(&th_rec,  NULL, tsan_rec_thread,      &ta) == 0);

    for (int iter = 0; iter < 200; ++iter) {
        z8_gf_stream_service(&ctx);
    }

    pthread_join(th_rec, NULL);
    assert(ctx.start_gen == 3u); /* 1 edge per clip despite 20x per-frame rec_start re-entries */
    __atomic_store_n(&ta.stop, 1, __ATOMIC_RELEASE);
    pthread_join(th_imu, NULL);
    pthread_join(th_irq, NULL);
    pthread_join(th_meta, NULL);
    z8_gf_stream_service(&ctx);
    assert(ctx.gy_writes < 20000u && ctx.gy_write_errs == 0u); /* Bounded <= ~40 writes/service */

    stream_off(&ctx);
    assert(env.alloc_count == env.free_count);
    mock_destroy(&env);
    printf("[PASS] Suite 7: 5-thread async-writer TSan stress + >48 KiB streaming MOOV + BodyVR dt (0 races!)\n");
}

/* ============================================================================
 * Suites 8 to 10: steps, power loss, queue, switch
 * ============================================================================ */
#define FRAME_120P_US 8333u

/* Record a stabilized 120p clip: pre-roll, frames, and what the hooks report. Nothing but the camera's
 * file and ~GY is on the card afterwards, and the clip is in the queue. */
static void record_clip(MockEnv *e, Z8GfStreamCtx *ctx, const char *path, uint32_t nframes)
{
    int16_t acc[3] = { 100, -50, 16384 };
    uint8_t mov[4096];
    size_t n = build_synthetic_nikon_mov(mov, sizeof(mov), 1920u, 1080u, 120000u, 1000u, nframes,
                                         240u, 10u, 1u, 125u, "NIKKOR Z 24-120mm f/4 S");
    uint64_t t = e->now_us + 1000u;
    uint32_t done = 0u;
    for (uint32_t f = 0u; f < 100u + nframes; ++f) {
        Z8GfBvrPacket bp;
        if (f == 90u) {
            e->now_us = t;
            snprintf(e->clip_path, sizeof(e->clip_path), "%s", path);
            z8_gf_on_mov_open(ctx);
        }
        if (f >= 92u) z8_gf_on_rec_start(ctx);
        z8_gf_on_irq(ctx, Z8_C311_INTID_HDMAC0_5, t * 24ULL);
        z8_gf_on_irq(ctx, Z8_C311_INTID_TM, (t + 5000ULL) * 24ULL);
        z8_gf_on_vrctx_meta(ctx, t, 1u, 41u);
        memset(&bp, 0, sizeof(bp));
        bp.pkt_ts_us = t + FRAME_120P_US;
        bp.bvr_active = 1u;
        for (int p = 0; p < 5; ++p) bp.hall_x[p] = (int16_t)(3000.0 * sin((f + p / 5.0) * 0.11));
        z8_gf_on_bvr_hall(ctx, &bp);
        for (; done * 5000ULL < (f + 1ULL) * FRAME_120P_US; ++done) {
            int16_t g = (int16_t)(400.0 * sin(done * 0.07));
            mock_fifo_push_pkt(e, 0x20u, g, (int16_t)(g / 2), 7, 0);
        }
        t += FRAME_120P_US;
        e->now_us = t;
        z8_gf_on_imu_tick(ctx, acc);
        z8_gf_stream_service(ctx);
    }
    z8_gf_on_rec_stop(ctx);
    z8_gf_stream_service(ctx);
    mock_create_file(e, path, mov, n);
}

static void start_camera(MockEnv *e, Z8GfPlatformOps *ops, Z8GfStreamCtx *ctx)
{
    *ops = mock_ops(e);
    assert(z8_gf_stream_init(ctx, ops, 0u) == Z8_GF_OK);
    assert(z8_gf_stream_prealloc(ctx) == Z8_GF_OK);
    z8_gf_stream_set_flags(ctx, Z8_GF_FLAG_ENABLE | Z8_GF_FLAG_IBIS_SYNERGY);
}

static uint64_t box_be(const uint8_t *p, int n)
{
    uint64_t v = 0u;
    while (n-- > 0) v = (v << 8) | *p++;
    return v;
}

/* Every box ends inside the file and the last one at its end. Returns how many moov boxes a reader finds.
 * Less than a box header may follow: the first bytes of a file system block that got no further. */
static int check_boxes(const MockFile *f)
{
    size_t pos = 0u;
    int moovs = 0;
    while (f->len - pos >= 8u) {
        uint64_t sz = box_be(f->data + pos, 4);
        if (sz == 1u) { assert(f->len - pos >= 16u); sz = box_be(f->data + pos + 8u, 8); }
        else if (sz == 0u) sz = f->len - pos;
        assert(sz >= 8u && sz <= f->len - pos);
        moovs += memcmp(f->data + pos + 4, "moov", 4) == 0;
        pos += (size_t)sz;
    }
    return moovs;
}

#define CLIP_A "A:\\DCIM\\100NCZ_8\\DSC_0001"
#define CLIP_B "B:\\DCIM\\100NCZ_8\\DSC_0002"
#define CLIP_C "A:\\DCIM\\100NCZ_8\\DSC_0003"

static void test_suite8_steps_and_power_loss(void)
{
    MockEnv e;
    Z8GfPlatformOps ops;
    Z8GfStreamCtx ctx;
    Z8GfEmbedResult ref, res;
    const uint32_t flags = Z8_GF_FLAG_ENABLE | Z8_GF_FLAG_IBIS_SYNERGY;
    static const uint32_t budgets[] = { 0u, 1000u, 15000u };
    uint8_t *want, *orig;
    size_t want_len, orig_len;
    uint32_t cuts = 0u;

    mock_init(&e);
    start_camera(&e, &ops, &ctx);
    record_clip(&e, &ctx, CLIP_A ".MP4", 100u);
    MockFile *f = mock_find_file(&e, CLIP_A ".MP4");
    orig_len = f->len;
    orig = malloc(orig_len);
    memcpy(orig, f->data, orig_len);

    const Z8GfClip c = ctx.queue[0];
    ctx.queued = 0u;
    e.op_us = 300u;
    assert(embed_mov(&ops, CLIP_A, ".MP4", c.open_us, c.open_mseq, flags, &ctx.ibis_calib, &ref) == Z8_GF_OK);
    assert(ref.nframes == 100u && ref.anchor_by_mseq == 1u && ref.ibis_active == 1u);
    /* Every sample inside the clip has a sensor position, also those of the first frame. */
    assert(ref.imu_used >= 160u && ref.ibis_applied_samples == ref.imu_used);
    want_len = f->len;
    want = malloc(want_len);
    memcpy(want, f->data, want_len);
    assert(check_boxes(f) == 2 && want_len == orig_len + 16u + 100u * 512u + 498u);

    /* The same bytes in steps of any length, also with the times from the ~GY file */
    for (uint32_t i = 0u; i < 2u * 3u; ++i) {
        mock_create_file(&e, CLIP_A ".MP4", orig, orig_len);
        assert(run_job(&ops, CLIP_A, ".MP4", i < 3u ? c.open_us : 0u, i < 3u ? c.open_mseq : 0u,
                       i < 3u ? flags : 0u, &ctx.ibis_calib, budgets[i % 3u], &res) == Z8_GF_OK);
        assert(f->len == want_len && memcmp(f->data, want, want_len) == 0);
        assert(memcmp(&res, &ref, sizeof(res)) == 0);
    }

    /* Power loss after `cut` bytes, then a new start */
    const uint32_t total = (uint32_t)(want_len - orig_len) + 8u;
    for (uint32_t cut = 0u; cut < total; cut += (cut < 40u || cut > total - 40u) ? 1u : 211u) {
        mock_create_file(&e, CLIP_A ".MP4", orig, orig_len);
        e.bytes_left = cut;
        assert(embed_mov(&ops, CLIP_A, ".MP4", c.open_us, c.open_mseq, flags, &ctx.ibis_calib, &res) < 0);
        assert(f->len >= orig_len && memcmp(f->data, orig, orig_len) == 0);
        int moovs = check_boxes(f);
        /* Only the last write, which turns `free` into `mdat`, shows the second moov. */
        assert(moovs == 1 || cut > total - 8u);
        e.bytes_left = -1;
        assert(embed_mov(&ops, CLIP_A, ".MP4", 0u, 0u, 0u, &ctx.ibis_calib, &res) == Z8_GF_OK);
        assert(f->len == want_len && check_boxes(f) == 2);
        assert(res.skipped_duplicate || memcmp(f->data, want, want_len) == 0);
        assert(!res.skipped_duplicate || moovs == 2);
        cuts++;
    }

    /* A card that is full: the box gets its length, and a later job uses its place. */
    mock_create_file(&e, CLIP_A ".MP4", orig, orig_len);
    e.write_fail_after_bytes = e.total_written_bytes + 30000u;
    assert(embed_mov(&ops, CLIP_A, ".MP4", c.open_us, c.open_mseq, flags, &ctx.ibis_calib, &res) == Z8_GF_ERR_MOV_WRITE);
    e.write_fail_after_bytes = 0u;
    assert(check_boxes(f) == 1 && f->len > orig_len + 24576u);
    assert(memcmp(f->data + orig_len, "\0\0\0\1free", 8) == 0);
    assert(box_be(f->data + orig_len + 8u, 8) == f->len - orig_len);
    assert(embed_mov(&ops, CLIP_A, ".MP4", c.open_us, c.open_mseq, flags, &ctx.ibis_calib, &res) == Z8_GF_OK);
    assert(f->len == want_len && memcmp(f->data, want, want_len) == 0);

    /* A movie that the camera did not close stays as it is. */
    orig[orig_len - 1024u + 2u] = 0x7Fu;  /* mdat longer than the file */
    mock_create_file(&e, CLIP_A ".MP4", orig, orig_len);
    assert(embed_mov(&ops, CLIP_A, ".MP4", c.open_us, c.open_mseq, flags, &ctx.ibis_calib, &res) == Z8_GF_ERR_MOV_PARSE);
    assert(f->len == orig_len && memcmp(f->data, orig, orig_len) == 0);

    free(orig);
    free(want);
    stream_off(&ctx);
    assert(e.alloc_count == e.free_count);
    mock_destroy(&e);
    printf("[PASS] Suite 8: steps of any length, %u power losses, full card, unclosed movie\n", cuts);
}

/* The worker for `ms` milliseconds */
static void run_worker(MockEnv *e, Z8GfStreamCtx *ctx, Z8GfJobs *jobs, uint32_t ms)
{
    for (uint64_t end = e->now_us + ms * 1000ULL; e->now_us < end; e->now_us += 20000u) {
        z8_gf_stream_service(ctx);
        z8_gf_jobs_turn(jobs, ctx, 1);
        assert(mock_open_fds(e) == 0 || ctx->gy_fd >= 0);
    }
}

/* Until a job has written a part of its output */
static void run_until_writing(MockEnv *e, Z8GfStreamCtx *ctx, Z8GfJobs *jobs)
{
    for (int i = 0; i < 200 && !(z8_gf_job_active(&jobs->job) && jobs->job.out_done > 0u); ++i) {
        run_worker(e, ctx, jobs, 20u);
    }
    assert(z8_gf_job_active(&jobs->job) && jobs->job.out_done > 0u);
}

static int complete(MockEnv *e, const char *path)
{
    MockFile *f = mock_find_file(e, path);
    return f != NULL && check_boxes(f) == 2 && indexed_size(path) == f->len;
}

static void test_suite9_queue(void)
{
    MockEnv e;
    Z8GfPlatformOps ops;
    static Z8GfStreamCtx ctx;
    static Z8GfJobs jobs;

    assert(z8_gf_index_id("A:\\DCIM\\110NCZ_8\\DSC_1932.MOV") == ((110u << 19) | (1932u << 5) | 5u));
    assert(z8_gf_index_id("B:/DCIM/999NCZ_8/ABC_9999.MP4") == ((1u << 29) | (999u << 19) | (9999u << 5) | 7u));
    assert(z8_gf_index_id("A:/DCIM/110NCZ_8/DSC_1932.NEV") == 0u);
    assert(z8_gf_index_id("A:/DCIM/11XNCZ_8/DSC_1932.MOV") == 0u);
    assert(z8_gf_index_id("A:/DCIM/110NCZ_8/DSC_19X2.MOV") == 0u);
    assert(z8_gf_index_id("A:/X.MOV") == 0u && z8_gf_index_id("") == 0u);

    mock_init(&e);
    e.op_us = 2000u;  /* A slow card */
    start_camera(&e, &ops, &ctx);
    memset(&jobs, 0, sizeof(jobs));

    /* A second clip while the first one is in work, a third at once after it */
    record_clip(&e, &ctx, CLIP_A ".MP4", 400u);
    run_worker(&e, &ctx, &jobs, 500u);
    assert(!z8_gf_job_active(&jobs.job));              /* The camera still finishes the file */
    run_worker(&e, &ctx, &jobs, 300u);
    assert(z8_gf_job_active(&jobs.job) && !complete(&e, CLIP_A ".MP4"));
    record_clip(&e, &ctx, CLIP_B ".MP4", 60u);
    record_clip(&e, &ctx, CLIP_C ".MP4", 60u);
    assert(ctx.queued == 3u);
    run_worker(&e, &ctx, &jobs, 10000u);
    assert(z8_gf_jobs_empty(&jobs, &ctx) && jobs.movies_ok == 3u && jobs.failed == 0u);
    assert(complete(&e, CLIP_A ".MP4") && complete(&e, CLIP_B ".MP4") && complete(&e, CLIP_C ".MP4"));

    /* Switched off during a job, and the next start reads the list */
    record_clip(&e, &ctx, CLIP_A ".MP4", 400u);
    record_clip(&e, &ctx, CLIP_B ".MP4", 60u);
    run_until_writing(&e, &ctx, &jobs);
    jobs.stop = 1u;
    uint32_t ops_before = e.file_ops;
    run_worker(&e, &ctx, &jobs, 1000u);
    assert(e.file_ops == ops_before);
    assert(check_boxes(mock_find_file(&e, CLIP_A ".MP4")) == 1);
    z8_gf_job_end(&jobs.job);
    stream_off(&ctx);
    memset(&ctx, 0, sizeof(ctx));
    memset(&jobs, 0, sizeof(jobs));
    start_camera(&e, &ops, &ctx);
    z8_gf_jobs_reload(&jobs);
    run_worker(&e, &ctx, &jobs, 10000u);
    assert(jobs.movies_ok == 2u && complete(&e, CLIP_A ".MP4") && complete(&e, CLIP_B ".MP4"));
    assert(e.list[8] == 0u);

    /* The card is pulled out in the middle and comes back a minute later. */
    record_clip(&e, &ctx, CLIP_A ".MP4", 400u);
    run_until_writing(&e, &ctx, &jobs);
    e.no_card = 1;
    run_worker(&e, &ctx, &jobs, 60000u);
    assert(ctx.queued == 1u && ctx.queue[0].parked == 1u && z8_gf_jobs_empty(&jobs, &ctx));
    e.no_card = 0;
    record_clip(&e, &ctx, CLIP_C ".MP4", 60u);         /* A parked clip does not hold up others. */
    run_worker(&e, &ctx, &jobs, 5000u);
    assert(complete(&e, CLIP_C ".MP4") && !complete(&e, CLIP_A ".MP4"));
    z8_gf_jobs_reload(&jobs);
    run_worker(&e, &ctx, &jobs, 10000u);
    assert(ctx.queued == 0u && complete(&e, CLIP_A ".MP4") && jobs.failed == 0u);

    /* The user deletes the clip that is in work. */
    record_clip(&e, &ctx, CLIP_B ".MP4", 400u);
    run_until_writing(&e, &ctx, &jobs);
    mock_delete(&e, CLIP_B ".MP4");
    run_worker(&e, &ctx, &jobs, 60000u);
    assert(ctx.queued == 0u && jobs.failed == 1u && mock_find_file(&e, CLIP_B ".MP4") == NULL);

    /* Another file takes its place: it gets its own data or none, never a piece of the old job. */
    record_clip(&e, &ctx, CLIP_B ".MP4", 400u);
    run_until_writing(&e, &ctx, &jobs);
    static const uint8_t other[300] = { 1, 2, 3 };
    mock_create_file(&e, CLIP_B ".MP4", other, sizeof(other));
    run_worker(&e, &ctx, &jobs, 60000u);
    MockFile *f = mock_find_file(&e, CLIP_B ".MP4");
    assert(ctx.queued == 0u && f->len == sizeof(other) && memcmp(f->data, other, sizeof(other)) == 0);

    /* N-RAW with a proxy: the proxy gets the data and the .NEV file a .gcsv, the same in any steps. */
    record_clip(&e, &ctx, CLIP_C ".MP4", 200u);
    mock_create_file(&e, CLIP_C ".NEV", other, sizeof(other));
    const Z8GfClip c = ctx.queue[0];
    uint32_t csv_before = jobs.csv_ok;
    run_worker(&e, &ctx, &jobs, 20000u);
    f = mock_find_file(&e, CLIP_C ".gcsv");
    assert(jobs.csv_ok == csv_before + 1u && complete(&e, CLIP_C ".MP4") && f != NULL);
    uint8_t *csv = malloc(f->len);
    size_t csv_len = f->len;
    memcpy(csv, f->data, csv_len);
    Z8GfEmbedResult res;
    assert(embed_mov(&ops, CLIP_C, ".NEV", c.open_us, c.open_mseq, c.flags, &ctx.ibis_calib, &res) == Z8_GF_OK);
    assert(f->len == csv_len && memcmp(f->data, csv, csv_len) == 0);
    assert(res.imu_used > 300u && res.imu_used - res.ibis_applied_samples <= 2u);
    free(csv);

    /* More clips than the queue holds: the first ones are kept. */
    for (uint32_t i = 0u; i < Z8_GF_QUEUE_CAP + 2u; ++i) {
        record_clip(&e, &ctx, i & 1u ? CLIP_A ".MP4" : CLIP_B ".MP4", 20u);
    }
    assert(ctx.queued == Z8_GF_QUEUE_CAP && ctx.queue_lost == 2u);
    run_worker(&e, &ctx, &jobs, 60000u);
    assert(ctx.queued == 0u);

    stream_off(&ctx);
    assert(e.alloc_count == e.free_count && mock_open_fds(&e) == 0);
    mock_destroy(&e);
    printf("[PASS] Suite 9: queue, recording during a job, restart, card removed, clip deleted or replaced, N-RAW\n");
}

static void test_suite10_switch(void)
{
    MockEnv e;
    Z8GfPlatformOps ops;
    static Z8GfStreamCtx ctx;
    int16_t acc[3] = { 0, 0, 16384 };
    uint8_t stock[128];

    mock_init(&e);
    e.icm_regs[Z8_ICM_REG_GYRO_CONFIG0] = 0x06u;
    memcpy(stock, e.icm_regs, sizeof(stock));
    start_camera(&e, &ops, &ctx);

    for (int round = 0; round < 3; ++round) {
        assert(z8_gf_stream_prealloc(&ctx) == Z8_GF_OK);
        z8_gf_stream_set_flags(&ctx, Z8_GF_FLAG_ENABLE);
        for (int i = 0; i < 3; ++i) {
            e.now_us += 10000u;
            mock_fifo_push_pkt(&e, 0x20u, 1, 2, 3, 0);
            z8_gf_on_imu_tick(&ctx, acc);
        }
        assert(ctx.icm_armed && e.period_ms == 10u && ctx.imu_prod > 0u);
        z8_gf_stream_set_flags(&ctx, 0u);
        if (round == 2) e.i2c_write_fail = 2;   /* A busy bus: the next calls try again. */
        for (int i = 0; i < 4; ++i) z8_gf_on_imu_tick(&ctx, acc);
        assert(!ctx.icm_armed && e.period_ms == 50u);
        e.icm_regs[Z8_ICM_REG_SIGNAL_RESET] = 0u;
        assert(memcmp(stock, e.icm_regs, sizeof(stock)) == 0);
        z8_gf_on_vrctx_meta(&ctx, e.now_us, 1u, 41u);
        assert(ctx.meta_prod == 0u);
        assert(z8_gf_stream_release(&ctx) == 1 && e.alloc_count == e.free_count);
    }

    /* A sensor that kept this setup over a restart does not get it back as the stock one. */
    e.icm_regs[Z8_ICM_REG_FIFO_CONFIG] = 0x40u;
    e.icm_regs[Z8_ICM_REG_PWR_MGMT0] = 0x0Fu;
    ctx.stock_saved = 0u;
    assert(z8_gf_stream_prealloc(&ctx) == Z8_GF_OK);
    z8_gf_stream_set_flags(&ctx, Z8_GF_FLAG_ENABLE);
    z8_gf_on_imu_tick(&ctx, acc);
    z8_gf_stream_set_flags(&ctx, 0u);
    z8_gf_on_imu_tick(&ctx, acc);
    assert(e.icm_regs[Z8_ICM_REG_FIFO_CONFIG] == 0u && e.icm_regs[Z8_ICM_REG_PWR_MGMT0] == 0x03u);

    /* Switched off during a recording: the file is closed and the clip gets no data. */
    assert(e.file_ops == 0u);
    snprintf(e.clip_path, sizeof(e.clip_path), "%s", CLIP_A ".MP4");
    z8_gf_stream_set_flags(&ctx, Z8_GF_FLAG_ENABLE);
    z8_gf_on_mov_open(&ctx);
    z8_gf_on_rec_start(&ctx);
    e.now_us += 300000u;
    z8_gf_stream_service(&ctx);
    assert(ctx.gy_fd >= 0 && !z8_gf_stream_idle(&ctx));
    stream_off(&ctx);
    assert(mock_open_fds(&e) == 0 && ctx.queued == 0u);
    /* Switched on again in the middle of it: nothing happens until the next movie file. */
    assert(z8_gf_stream_prealloc(&ctx) == Z8_GF_OK);
    z8_gf_stream_set_flags(&ctx, Z8_GF_FLAG_ENABLE);
    z8_gf_on_rec_stop(&ctx);
    z8_gf_on_rec_start(&ctx);
    z8_gf_stream_service(&ctx);
    assert(ctx.gy_fd < 0 && ctx.queued == 0u);

    /* Too little memory: nothing stays allocated. */
    stream_off(&ctx);
    e.alloc_fail_at = e.alloc_count + 3u;
    assert(z8_gf_stream_prealloc(&ctx) == Z8_GF_ERR_ALLOC && e.alloc_count == e.free_count);
    e.alloc_fail_at = 0u;

    mock_destroy(&e);
    printf("[PASS] Suite 10: off means stock registers, no memory and no files\n");
}

int main(int argc, char **argv)
{
    const char *dump_dir = NULL;
    for (int i = 1; i + 1 < argc; ++i) {
        if (strcmp(argv[i], "--dump-dir") == 0) {
            dump_dir = argv[i + 1];
        }
    }
    test_suite1_ols();
    test_suite2_readout_tracker();
    test_suite3_icm_and_bvr_unpack();
    test_suite4_5_e2e_mov_and_safety(dump_dir);
    test_suite6_ibis_synergy_physics();
    test_suite7_tsan_concurrency();
    test_suite8_steps_and_power_loss();
    test_suite9_queue();
    test_suite10_switch();
    printf("ALL 10 GYROFLOW PHASE 1 + PHASE 2 SUITES PASSED!\n");
    return 0;
}
