/* SPDX-License-Identifier: GPL-3.0-only */
#include "z8_gyro_jobs.h"

/* The list: magic, checksum, then the paths of the first clips, 30 bytes each with their zero.
 * "A:\DCIM\100NCZ_8\DSC_0001.MOV" has 29. Times and settings are in the ~GY files. */
#define LIST_MAGIC   UINT32_C(0x4C4A5947) /* "GYJL" */
#define LIST_PATH    30u

_Static_assert(8u + Z8_GF_LIST_CLIPS * LIST_PATH == 128u, "the list fills one file write");

static void put32(uint8_t *p, uint32_t v)
{
    uint32_t i;
    for (i = 0u; i < 4u; ++i) p[i] = (uint8_t)(v >> (8u * i));
}

static uint32_t checksum(const uint8_t *p, uint32_t n)
{
    uint32_t h = UINT32_C(0x811C9DC5), i;
    for (i = 0u; i < n; ++i) h = (h ^ p[i]) * UINT32_C(0x01000193);
    return h;
}

static uint32_t length(const char *s)
{
    uint32_t n = 0u;
    while (s[n] != '\0') n++;
    return n;
}

static int same(const char *a, const char *b)
{
    uint32_t i = 0u;
    while (a[i] != '\0' && a[i] == b[i]) i++;
    return a[i] == b[i];
}

static void copy_clip(Z8GfClip *to, const Z8GfClip *from)
{
    uint32_t i;
    for (i = 0u; i < (uint32_t)sizeof(*to); ++i) ((uint8_t *)to)[i] = ((const uint8_t *)from)[i];
}

static void list_save(Z8GfJobs *jobs, const Z8GfStreamCtx *ctx)
{
    uint8_t list[128];
    uint32_t i, k, n = 0u, differs = 0u;

    for (i = 0u; i < 128u; ++i) list[i] = 0u;
    for (i = 0u; i < ctx->queued && n < Z8_GF_LIST_CLIPS; ++i) {
        const Z8GfClip *c = &ctx->queue[i];
        uint32_t nb = length(c->base), ne = length(c->ext);
        uint8_t *p = list + 8u + n * LIST_PATH;
        if (nb + ne >= LIST_PATH) continue;
        for (k = 0u; k < nb; ++k) p[k] = (uint8_t)c->base[k];
        for (k = 0u; k < ne; ++k) p[nb + k] = (uint8_t)c->ext[k];
        n++;
    }
    put32(list, LIST_MAGIC);
    put32(list + 4u, checksum(list + 8u, 120u));
    for (i = 0u; i < 128u; ++i) differs |= (uint32_t)(list[i] ^ jobs->list[i]);
    /* No file until there is a first clip. A failed write is not repeated: the clips are still in
     * the queue, and only a restart would miss them. */
    if (differs == 0u || (n == 0u && jobs->list[8] == 0u)) return;
    for (i = 0u; i < 128u; ++i) jobs->list[i] = list[i];
    (void)ctx->ops->list_write(ctx->ops->ctx, list);
}

static void list_load(Z8GfJobs *jobs, Z8GfStreamCtx *ctx)
{
    uint8_t want[8];
    uint32_t i, k, bad = 0u;

    for (i = 0u; i < 128u; ++i) jobs->list[i] = 0u;
    if (!ctx->ops->list_read(ctx->ops->ctx, jobs->list)) return;
    put32(want, LIST_MAGIC);
    put32(want + 4u, checksum(jobs->list + 8u, 120u));
    for (i = 0u; i < 8u; ++i) bad |= (uint32_t)(want[i] ^ jobs->list[i]);
    if (bad != 0u) return;

    for (i = 0u; i < Z8_GF_LIST_CLIPS && ctx->queued < Z8_GF_QUEUE_CAP; ++i) {
        const char *path = (const char *)jobs->list + 8u + i * LIST_PATH;
        Z8GfClip *c = &ctx->queue[ctx->queued];
        if (path[LIST_PATH - 1u] != '\0' || (path[0] != 'A' && path[0] != 'B') || path[1] != ':') continue;
        for (k = 0u; k < (uint32_t)sizeof(*c); ++k) ((uint8_t *)c)[k] = 0u;
        if (!z8_gf_split_clip_path(path, c->base, (uint32_t)sizeof(c->base), c->ext, (uint32_t)sizeof(c->ext))) {
            continue;
        }
        for (k = 0u; k < ctx->queued && !same(ctx->queue[k].base, c->base); ++k) {}
        if (k == ctx->queued) ctx->queued++;
    }
}

/* End the job on the first clip and take the clip out. */
static void remove_first(Z8GfJobs *jobs, Z8GfStreamCtx *ctx)
{
    uint32_t i;
    z8_gf_job_end(&jobs->job);
    jobs->tries    = 0u;
    jobs->restarts = 0u;
    for (i = 1u; i < ctx->queued; ++i) copy_clip(&ctx->queue[i - 1u], &ctx->queue[i]);
    ctx->queued--;
}

/* Move the first clip whose card is there to the front. Returns 0 if there is none. */
static int find_next(Z8GfStreamCtx *ctx)
{
    Z8GfClip c;
    uint32_t i;
    for (i = 0u; i < ctx->queued && ctx->queue[i].parked != 0u; ++i) {}
    if (i == ctx->queued) return 0;
    if (i == 0u) return 1;
    copy_clip(&c, &ctx->queue[i]);
    for (; i > 0u; --i) copy_clip(&ctx->queue[i], &ctx->queue[i - 1u]);
    copy_clip(&ctx->queue[0], &c);
    return 1;
}

static int gy_exists(const Z8GfStreamCtx *ctx, const char *base)
{
    char path[80];
    uint32_t n = length(base), i;
    int32_t fd;
    for (i = 0u; i < n; ++i) path[i] = base[i];
    for (i = 0u; i < 5u; ++i) path[n + i] = ".~GY"[i];
    fd = ctx->ops->vfs_open(ctx->ops->ctx, path, Z8_GF_VFS_O_RDONLY);
    if (fd < 0) return 0;
    (void)ctx->ops->vfs_close(ctx->ops->ctx, fd);
    return 1;
}

static uint32_t digits(const char *s, uint32_t n)
{
    uint32_t v = 0u, i;
    for (i = 0u; i < n; ++i) {
        if (s[i] < '0' || s[i] > '9') return 0u;
        v = v * 10u + (uint32_t)(s[i] - '0');
    }
    return v;
}

uint32_t z8_gf_index_id(const char *path)
{
    uint32_t n = length(path), dir, num, type;
    if (n < 20u || (path[0] != 'A' && path[0] != 'B') || path[n - 4u] != '.') return 0u;
    if (same(path + n - 3u, "MOV")) type = 5u;
    else if (same(path + n - 3u, "MP4")) type = 7u;
    else return 0u;
    dir = digits(path + 8u, 3u);            /* After "A:/DCIM/" */
    num = digits(path + n - 8u, 4u);
    if (dir < 100u || num == 0u) return 0u;
    return ((uint32_t)(path[0] - 'A') << 29) | (dir << 19) | (num << 5) | type;
}

/* The camera noted the size of the movie when it closed the file. Playback and USB use that
 * number, so tell it the new one. */
static void update_index(const Z8GfStreamCtx *ctx, const Z8GfClip *c)
{
    const Z8GfPlatformOps *ops = ctx->ops;
    char path[80];
    uint32_t nb = length(c->base), ne = length(c->ext), i, id;
    uint64_t size = 0u;
    int32_t fd;

    if (nb + ne >= (uint32_t)sizeof(path)) return;
    for (i = 0u; i < nb; ++i) path[i] = c->base[i];
    for (i = 0u; i <= ne; ++i) path[nb + i] = c->ext[i];
    id = z8_gf_index_id(path);
    if (id == 0u) return;
    fd = ops->vfs_open(ops->ctx, path, Z8_GF_VFS_O_RDONLY);
    if (fd < 0) return;
    if (ops->vfs_seek64(ops->ctx, fd, 0, Z8_GF_SEEK_END, &size) != 0) size = 0u;
    (void)ops->vfs_close(ops->ctx, fd);
    if (size != 0u) ops->file_resized(ops->ctx, id, path, size);
}

int z8_gf_jobs_empty(const Z8GfJobs *jobs, const Z8GfStreamCtx *ctx)
{
    uint32_t i;
    for (i = 0u; i < ctx->queued; ++i) {
        if (ctx->queue[i].parked == 0u) return 0;
    }
    return !z8_gf_job_active(&jobs->job);
}

void z8_gf_jobs_reload(Z8GfJobs *jobs)
{
    __atomic_store_n(&jobs->card, 1u, __ATOMIC_RELEASE);
}

void z8_gf_jobs_turn(Z8GfJobs *jobs, Z8GfStreamCtx *ctx, int may_work)
{
    uint64_t now;
    uint32_t i;
    int rc;

    if (__atomic_load_n(&jobs->stop, __ATOMIC_ACQUIRE) != 0u || !may_work || !z8_gf_stream_idle(ctx)) return;
    now = ctx->ops->now_us(ctx->ops->ctx);

    if (__atomic_exchange_n(&jobs->card, 0u, __ATOMIC_ACQ_REL) != 0u) {
        /* The files may be gone, or others with the same names. Start the clip again. */
        z8_gf_job_end(&jobs->job);
        jobs->tries      = 0u;
        jobs->restarts   = 0u;
        jobs->wait_until = now + Z8_GF_RETRY_US;
        for (i = 0u; i < ctx->queued; ++i) ctx->queue[i].parked = 0u;
        list_load(jobs, ctx);
    }
    if (now < jobs->wait_until) return;
    if (!z8_gf_job_active(&jobs->job)) {
        int any = find_next(ctx);
        list_save(jobs, ctx);
        if (!any || now < ctx->queue[0].stop_us + Z8_GF_SETTLE_US) return;
        rc = z8_gf_job_begin(&jobs->job, ctx->ops, &ctx->queue[0], &ctx->ibis_calib, &jobs->stop);
        if (rc != Z8_GF_OK) {
            /* Memory is short. A later turn will find some. */
            jobs->wait_until = now + Z8_GF_RETRY_US;
            return;
        }
    }

    rc = z8_gf_job_step(&jobs->job, Z8_GF_SLICE_US);
    if (rc == Z8_GF_BUSY) {
        jobs->tries = 0u;
        return;
    }
    if (rc == Z8_GF_RETRY) {
        jobs->wait_until = now + Z8_GF_RETRY_US;
        if (++jobs->tries <= Z8_GF_RETRIES) return;
        if (!gy_exists(ctx, ctx->queue[0].base)) {
            /* The card is not there. The clip stays in the list until it comes back. */
            z8_gf_job_end(&jobs->job);
            jobs->tries = 0u;
            ctx->queue[0].parked = 1u;
            return;
        }
        rc = z8_gf_job_give_up(&jobs->job, jobs->job.last_err);
    } else if (rc < 0) {
        /* A card that was pulled out looks the same as a damaged file. */
        jobs->wait_until = now + Z8_GF_RETRY_US;
        if (jobs->restarts++ < Z8_GF_RESTARTS) {
            z8_gf_job_end(&jobs->job);
            return;
        }
        rc = z8_gf_job_give_up(&jobs->job, rc);
    }
    if (rc == Z8_GF_BUSY) return;

    if (rc == Z8_GF_OK) {
        if (jobs->job.res.nframes != 0u) jobs->movies_ok++;
        jobs->csv_ok += jobs->job.csv_done;
    } else {
        ctx->last_err = rc;
        jobs->failed++;
    }
    z8_gf_job_end(&jobs->job);
    update_index(ctx, &ctx->queue[0]);
    remove_first(jobs, ctx);
    list_save(jobs, ctx);
}
