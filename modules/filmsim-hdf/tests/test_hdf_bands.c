/* SPDX-License-Identifier: GPL-3.0-only
 * Verify prepared/banded still HDF is byte-identical to whole-image HDF.
 */
#include "z8_hdf.h"
#include "z8_filmsim_stages.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WS_BYTES Z8_HDF_WORKSPACE_BYTES

static uint32_t rng_state = 0x12345678U;

static uint8_t rnd8(void)
{
    uint32_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_state = x;
    return (uint8_t)(x >> 24);
}

typedef struct {
    uint8_t *y;
    uint8_t *c;
    uint32_t w, h, y_stride, c_stride, format;
    size_t y_bytes, c_bytes;
} TestPlane;

static void fill_plane(TestPlane *p, uint32_t seed)
{
    rng_state = seed ? seed : 1U;
    uint32_t ch = (p->format == Z8_HDF_YCBCR420) ? ((p->h + 1U) / 2U) : p->h;
    for (uint32_t i = 0U; i < p->y_bytes; ++i) p->y[i] = rnd8();
    for (uint32_t i = 0U; i < p->c_bytes; ++i) p->c[i] = (uint8_t)(96U + (rnd8() & 63U));
    for (uint32_t y = 0U; y < p->h; y += 3U) {
        uint8_t *row = p->y + (size_t)y * p->y_stride;
        for (uint32_t x = 0U; x < p->w; x += 5U) {
            row[x] = (uint8_t)(((x * 7U + y * 13U + seed) ^ 0xA5U) & 255U);
        }
    }
    (void)ch;
}

static int alloc_plane(TestPlane *p, uint32_t w, uint32_t h, uint32_t format)
{
    memset(p, 0, sizeof(*p));
    p->w = w;
    p->h = h;
    p->format = format;
    p->y_stride = (w + 63U) & ~63U;
    p->c_stride = (w + 63U) & ~63U;
    uint32_t ch = (format == Z8_HDF_YCBCR420) ? ((h + 1U) / 2U) : h;
    p->y_bytes = (size_t)p->y_stride * h;
    p->c_bytes = (size_t)p->c_stride * ch;
    p->y = (uint8_t *)malloc(p->y_bytes);
    p->c = (uint8_t *)malloc(p->c_bytes);
    return p->y && p->c;
}

static void free_plane(TestPlane *p)
{
    free(p->y);
    free(p->c);
    memset(p, 0, sizeof(*p));
}

static void set_job(z8_hdf_job *j, const TestPlane *p, uint32_t level, uint64_t shot_id)
{
    memset(j, 0, sizeof(*j));
    j->abi = Z8_HDF_ABI;
    j->level = level;
    j->count = 1U;
    j->analysis_index = 0U;
    j->shot_id = shot_id;
    j->white[0] = j->white[1] = j->white[2] = 255U;
    z8_hdf_plane *d = &j->planes[0];
    d->y = p->y;
    d->c = p->c;
    d->y_bytes = p->y_bytes;
    d->c_bytes = p->c_bytes;
    d->width = p->w;
    d->height = p->h;
    d->y_stride = p->y_stride;
    d->c_stride = p->c_stride;
    d->format = p->format;
    d->shot_id = shot_id;
}

typedef struct {
    uint32_t calls;
    uint64_t bytes;
} CleanCounter;

static void clean_cb(void *ctx, uint8_t *y, uint32_t y_bytes,
                     uint8_t *c, uint32_t c_bytes)
{
    CleanCounter *cc = (CleanCounter *)ctx;
    (void)y;
    (void)c;
    cc->calls += 1U;
    cc->bytes += (uint64_t)y_bytes;
    if (c) cc->bytes += (uint64_t)c_bytes;
}

static int check_one(uint32_t w, uint32_t h, uint32_t format, uint32_t level,
                     uint32_t style, uint32_t seed, int use_stage, int still_smp,
                     int multi_plane)
{
    TestPlane src, ref, band;
    if (!alloc_plane(&src, w, h, format) ||
        !alloc_plane(&ref, w, h, format) ||
        !alloc_plane(&band, w, h, format)) {
        fprintf(stderr, "alloc failed\n");
        return 1;
    }
    fill_plane(&src, seed);
    memcpy(ref.y, src.y, src.y_bytes);
    memcpy(ref.c, src.c, src.c_bytes);
    memcpy(band.y, src.y, src.y_bytes);
    memcpy(band.c, src.c, src.c_bytes);

    uint8_t *ws_ref = (uint8_t *)aligned_alloc(64U, WS_BYTES);
    uint8_t *ws_band = (uint8_t *)aligned_alloc(64U, WS_BYTES);
    if (!ws_ref || !ws_band) {
        fprintf(stderr, "workspace alloc failed\n");
        return 1;
    }

    uint64_t shot_id = UINT64_C(0x100000001) | ((uint64_t)seed << 32);
    z8_hdf_job refj, bandj;
    set_job(&refj, &ref, level, shot_id);

    TestPlane aux_ref = {0}, aux_src = {0};
    if (multi_plane) {
        if (!alloc_plane(&aux_src, 128U, 96U, Z8_HDF_YCBCR422) ||
            !alloc_plane(&aux_ref, 128U, 96U, Z8_HDF_YCBCR422)) {
            fprintf(stderr, "aux alloc failed\n");
            return 1;
        }
        fill_plane(&aux_src, seed + 77U);
        memcpy(aux_ref.y, aux_src.y, aux_src.y_bytes);
        memcpy(aux_ref.c, aux_src.c, aux_src.c_bytes);
        refj.count = 2U;
        z8_hdf_plane *d = &refj.planes[1];
        d->y = aux_ref.y;
        d->c = aux_ref.c;
        d->y_bytes = aux_ref.y_bytes;
        d->c_bytes = aux_ref.c_bytes;
        d->width = aux_ref.w;
        d->height = aux_ref.h;
        d->y_stride = aux_ref.y_stride;
        d->c_stride = aux_ref.c_stride;
        d->format = aux_ref.format;
        d->shot_id = shot_id;
    }

    int rc = z8_hdf_apply_styled_ex(&refj, style, NULL, ws_ref, WS_BYTES, 0);
    if (rc != Z8_HDF_OK) {
        fprintf(stderr, "ref HDF failed %d (%ux%u fmt=%u lvl=%u sty=%u)\n",
                rc, w, h, format, level, style);
        return 1;
    }

    set_job(&bandj, &band, level, shot_id);
    if (use_stage) {
        z8_fs_stage_plane sp;
        memset(&sp, 0, sizeof(sp));
        sp.y = band.y; sp.c = band.c;
        sp.y_bytes = band.y_bytes; sp.c_bytes = band.c_bytes;
        sp.width = band.w; sp.height = band.h;
        sp.y_stride = band.y_stride; sp.c_stride = band.c_stride;
        sp.format = (format == Z8_HDF_YCBCR420) ? Z8_FS_INT_FMT_NV12 : Z8_FS_INT_FMT_NV16;
        uint32_t packed = (style << 4U) | level;
        rc = z8_fs_stage_hdf_prepare(packed, shot_id, &sp, ws_band, WS_BYTES, NULL, NULL, still_smp);
        if (rc != Z8_FS_INT_OK) {
            fprintf(stderr, "stage prepare failed %d\n", rc);
            return 1;
        }
        static const uint32_t sizes[] = { 1U, 7U, 16U, 17U, 31U, 64U, 128U, 311U, 512U };
        uint32_t row = 0U, idx = 0U;
        CleanCounter cc = {0, 0};
        while (row < h) {
            uint32_t step = sizes[idx++ % (sizeof(sizes) / sizeof(sizes[0]))];
            uint32_t end = row + step;
            if (end > h) end = h;
            rc = z8_fs_stage_hdf_composite_rows(packed, shot_id, &sp, ws_band, WS_BYTES,
                                                row, end, NULL, NULL, still_smp,
                                                row > 0U, clean_cb, &cc);
            if (rc != Z8_FS_INT_OK) {
                fprintf(stderr, "stage composite failed %d rows %u..%u\n", rc, row, end);
                return 1;
            }
            row = end;
        }
        if (cc.calls == 0U || cc.bytes == 0U) {
            fprintf(stderr, "stage clean callback not called\n");
            return 1;
        }
    } else {
        rc = z8_hdf_prepare_styled_ex(&bandj, style, NULL, ws_band, WS_BYTES, still_smp);
        if (rc != Z8_HDF_OK) {
            fprintf(stderr, "prepare failed %d\n", rc);
            return 1;
        }
        static const uint32_t sizes[] = { 1U, 7U, 16U, 17U, 31U, 64U, 128U, 311U, 512U };
        uint32_t row = 0U, idx = 0U;
        CleanCounter cc = {0, 0};
        while (row < h) {
            uint32_t step = sizes[idx++ % (sizeof(sizes) / sizeof(sizes[0]))];
            uint32_t end = row + step;
            if (end > h) end = h;
            rc = z8_hdf_composite_rows(&bandj, ws_band, WS_BYTES, row, end,
                                       still_smp, row > 0U, clean_cb, &cc);
            if (rc != Z8_HDF_OK) {
                fprintf(stderr, "composite failed %d rows %u..%u\n", rc, row, end);
                return 1;
            }
            row = end;
        }
        if (cc.calls == 0U || cc.bytes == 0U) {
            fprintf(stderr, "clean callback not called\n");
            return 1;
        }
    }

    int diff = memcmp(ref.y, band.y, ref.y_bytes) != 0 ||
               memcmp(ref.c, band.c, ref.c_bytes) != 0;
    if (diff) {
        fprintf(stderr, "DIFF w=%u h=%u fmt=%u lvl=%u style=%u multi=%d\n",
                w, h, format, level, style, multi_plane);
        return 1;
    }
    free(ws_ref);
    free(ws_band);
    free_plane(&src);
    free_plane(&ref);
    free_plane(&band);
    if (multi_plane) {
        free_plane(&aux_src);
        free_plane(&aux_ref);
    }
    return 0;
}

int main(void)
{
    static const struct { uint32_t w, h, fmt; } sizes[] = {
        { 64U, 48U, Z8_HDF_YCBCR422 },
        { 1024U, 256U, Z8_HDF_YCBCR422 },
        { 1152U, 640U, Z8_HDF_YCBCR422 },
        { 1024U, 257U, Z8_HDF_YCBCR420 },
        { 2048U, 1024U, Z8_HDF_YCBCR422 },
        { 8256U, 512U, Z8_HDF_YCBCR422 },
    };

    for (unsigned i = 0U; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        for (uint32_t level = 1U; level <= 3U; ++level) {
            uint32_t style = (level + i) % 3U;
            if (check_one(sizes[i].w, sizes[i].h, sizes[i].fmt, level, style,
                          100U + i * 17U + level, 0, 0, 0)) return 1;
        }
    }
    /* Exhaustive level/style coverage on a mid-size image. */
    for (uint32_t style = 0U; style < 3U; ++style) {
        for (uint32_t level = 1U; level <= 3U; ++level) {
            if (check_one(1152U, 640U, Z8_HDF_YCBCR422, level, style,
                          900U + style * 4U + level, 0, 0, 0)) return 1;
        }
    }
    /* SMP-path wrapper, multi-plane grid equivalence, and NV12 odd boundary. */
    if (check_one(2048U, 1024U, Z8_HDF_YCBCR422, 3U, 0U, 1701U, 1, 1, 0)) return 1;
    if (check_one(2048U, 1024U, Z8_HDF_YCBCR422, 3U, 1U, 1702U, 1, 1, 1)) return 1;
    if (check_one(1024U, 257U, Z8_HDF_YCBCR420, 2U, 2U, 1703U, 1, 1, 0)) return 1;
    if (check_one(8256U, 512U, Z8_HDF_YCBCR422, 3U, 0U, 1704U, 1, 1, 0)) return 1;

    puts("PASS prepared/banded HDF matches whole-image HDF byte-for-byte");
    return 0;
}
