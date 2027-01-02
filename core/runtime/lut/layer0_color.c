/* SPDX-License-Identifier: GPL-3.0-only */
/* V71.7-r11 NV12 (4:2:0) 4 MiB Pre-Filled Direct-Lookup 64x64x256 YCbCr LUT Scalar Kernel.
 * Zero-miss, zero-tag, 4-phase Bayer chroma dither matching AArch64 NEON bit-for-bit.
 * Strictly scalar (-mgeneral-regs-only), zero FP, zero SIMD, zero .data/.bss.
 */
#include "layer0_color.h"

#if defined(__aarch64__) && defined(__ELF__) && !defined(V71R7_HOST_TEST)
#define LUT_FILL_SECTION \
    __attribute__((section(".filmsim.lut_fill"), noinline))
#define LUT_GRAIN_SCALAR_SECTION \
    __attribute__((section(".filmsim.lut_grain_scalar"), noinline))
#else
#define LUT_FILL_SECTION __attribute__((noinline))
#define LUT_GRAIN_SCALAR_SECTION __attribute__((noinline))
#endif

/* High byte of each direct-LUT word carries min(Y, 255-Y, 32), the Q5
 * midtone visibility factor used by the live Zf grain pass. */
static inline uint32_t direct_lut_tone_hi(unsigned y)
{
    unsigned inv = 255u - y;
    unsigned m = (y < inv) ? y : inv;
    if (m > 32u) {
        m = 32u;
    }
    return m << 24;
}

LUT_FILL_SECTION
void layer0_fill_direct_4mib(const JpegCube *cube, uint32_t *table,
                             uint32_t first_cr, uint32_t end_cr)
{
    if (!cube || !table || cube->grid < 2u || cube->grid > CUBE_MAX_GRID) {
        return;
    }
    if (end_cr > 64u) {
        end_cr = 64u;
    }
    if (first_cr >= end_cr) {
        return;
    }
    for (uint32_t cr6 = first_cr; cr6 < end_cr; ++cr6) {
        unsigned cr = cr6 << 2;
        for (uint32_t cb6 = 0u; cb6 < 64u; ++cb6) {
            JpegCubeChroma off = jpeg_cube_chroma(cb6 << 2, cr);
            uint32_t *col = table + ((cr6 << 14) | (cb6 << 8));
            uint32_t p0 = jpeg_cube_sample(cube, 0u, off);
            for (uint32_t k = 0u; k < 32u; ++k) {
                uint32_t next_y = (k < 31u) ? ((k + 1u) << 3) : 255u;
                uint32_t p1 = jpeg_cube_sample(cube, next_y, off);
                unsigned oy  = (p0 & 255u) * 8u + 4u;
                unsigned ocb = ((p0 >> 8) & 255u) * 8u + 4u;
                unsigned ocr = ((p0 >> 16) & 255u) * 8u + 4u;
                int dy  = (int)(p1 & 255u) - (int)(p0 & 255u);
                int dcb = (int)((p1 >> 8) & 255u) - (int)((p0 >> 8) & 255u);
                int dcr = (int)((p1 >> 16) & 255u) - (int)((p0 >> 16) & 255u);
                col[0] = p0 | direct_lut_tone_hi(p0 & 255u);
                for (unsigned f = 1u; f < 8u; ++f) {
                    oy  = (unsigned)((int)oy  + dy);
                    ocb = (unsigned)((int)ocb + dcb);
                    ocr = (unsigned)((int)ocr + dcr);
                    unsigned out_y = oy >> 3;
                    col[f] = out_y | ((ocb >> 3) << 8) | ((ocr >> 3) << 16) |
                             direct_lut_tone_hi(out_y);
                }
                if (k == 31u) {
                    col[7] = p1 | direct_lut_tone_hi(p1 & 255u);
                }
                col += 8u;
                p0 = p1;
            }
        }
    }
}

void layer0_grade_nv12_pair_direct(const uint32_t *table,
                                   const uint8_t *src_y, const uint8_t *src_y1,
                                   const uint8_t *src_uv,
                                   uint8_t *dst_y, uint8_t *dst_y1,
                                   uint8_t *dst_uv, unsigned width,
                                   unsigned row_phase)
{
    if (!table || !src_y || !src_y1 || !src_uv || !dst_y || !dst_y1 || !dst_uv) {
        return;
    }
    unsigned w = width & ~1u;
    unsigned d_even = row_phase ? 3u : 0u;
    unsigned d_odd  = row_phase ? 1u : 2u;

    for (unsigned x = 0u; x < w; x += 2u) {
        unsigned d = (x & 2u) ? d_odd : d_even;
        unsigned cb_d = (unsigned)src_uv[x] + d;
        unsigned cr_d = (unsigned)src_uv[x + 1u] + d;
        if (cb_d > 255u) {
            cb_d = 255u;
        }
        if (cr_d > 255u) {
            cr_d = 255u;
        }
        const uint32_t *page = table + (((cr_d >> 2) << 14) | ((cb_d >> 2) << 8));
        uint32_t a = page[src_y[x]];
        uint32_t b = page[src_y[x + 1u]];
        uint32_t c = page[src_y1[x]];
        uint32_t e = page[src_y1[x + 1u]];

        dst_y[x]       = (uint8_t)a;
        dst_y[x + 1u]  = (uint8_t)b;
        dst_y1[x]      = (uint8_t)c;
        dst_y1[x + 1u] = (uint8_t)e;

        unsigned sum_cb = (unsigned)(uint8_t)(a >> 8)  + (uint8_t)(b >> 8) +
                          (unsigned)(uint8_t)(c >> 8)  + (uint8_t)(e >> 8);
        unsigned sum_cr = (unsigned)(uint8_t)(a >> 16) + (uint8_t)(b >> 16) +
                          (unsigned)(uint8_t)(c >> 16) + (uint8_t)(e >> 16);
        dst_uv[x]      = (uint8_t)((sum_cb + 2u) >> 2);
        dst_uv[x + 1u] = (uint8_t)((sum_cr + 2u) >> 2);
    }
}

void layer0_grade_nv12_planes(const JpegCube *cube, uint32_t *cache,
                              const Layer0Frame *frame, unsigned first, unsigned end)
{
    (void)cube;
    if (!cache || !frame || !frame->src_y || !frame->src_uv ||
        !frame->dst_y || !frame->dst_uv) {
        return;
    }
    size_t sy_stride  = frame->src_y_stride  ? frame->src_y_stride  : frame->width;
    size_t suv_stride = frame->src_uv_stride ? frame->src_uv_stride : frame->width;
    size_t dy_stride  = frame->dst_y_stride  ? frame->dst_y_stride  : frame->width;
    size_t duv_stride = frame->dst_uv_stride ? frame->dst_uv_stride : frame->width;
    unsigned width = frame->width & ~1u;
    if (end > frame->height) {
        end = frame->height;
    }
    end &= ~1u;

    for (unsigned row = first & ~1u; row < end; row += 2u) {
        size_t sy_off  = (size_t)row * sy_stride;
        size_t suv_off = (size_t)(row >> 1) * suv_stride;
        size_t dy_off  = (size_t)row * dy_stride;
        size_t duv_off = (size_t)(row >> 1) * duv_stride;
        layer0_grade_nv12_pair_direct(cache,
                                      frame->src_y + sy_off, frame->src_y + sy_off + sy_stride,
                                      frame->src_uv + suv_off,
                                      frame->dst_y + dy_off, frame->dst_y + dy_off + dy_stride,
                                      frame->dst_uv + duv_off, width, row & 2u);
    }
}

int layer0_grade_nv12_rows(const JpegCube *cube, uint32_t *cache,
                           const uint8_t *src_nv12, size_t src_bytes,
                           uint8_t *dst_nv12, size_t dst_bytes,
                           unsigned first_row, unsigned end_row)
{
    if (!cache || !src_nv12 || !dst_nv12 ||
        (cube && (cube->grid < 2u || cube->grid > CUBE_MAX_GRID)) ||
        src_bytes < REAR_NV12 || dst_bytes < REAR_NV12 ||
        ((first_row | end_row) & 1u) != 0u ||
        first_row > end_row || end_row > REAR_H) {
        return 0;
    }
    const Layer0Frame frame = {
        .src_y = src_nv12, .src_uv = src_nv12 + (size_t)REAR_W * REAR_H,
        .dst_y = dst_nv12, .dst_uv = dst_nv12 + (size_t)REAR_W * REAR_H,
        .width = REAR_W,   .height = REAR_H,
        .src_y_stride = REAR_W, .src_uv_stride = REAR_W,
        .dst_y_stride = REAR_W, .dst_uv_stride = REAR_W
    };
    layer0_grade_nv12_planes(cube, cache, &frame, first_row, end_row);
    return 1;
}

int layer0_grade_nv12_rows_neon(const JpegCube *cube, uint32_t *cache,
                                const uint8_t *src_nv12, size_t src_bytes,
                                uint8_t *dst_nv12, size_t dst_bytes,
                                unsigned first_row, unsigned end_row,
                                unsigned width, unsigned height)
{
    size_t y_bytes = (size_t)width * height;
    if (!cache || !src_nv12 || !dst_nv12 ||
        (cube && (cube->grid < 2u || cube->grid > CUBE_MAX_GRID)) ||
        !width || ((width | height | first_row | end_row) & 1u) != 0u ||
        first_row > end_row || end_row > height ||
        y_bytes > src_bytes || y_bytes / 2u > src_bytes - y_bytes ||
        y_bytes > dst_bytes || y_bytes / 2u > dst_bytes - y_bytes) {
        return 0;
    }
    const Layer0Frame frame = {
        .src_y = src_nv12, .src_uv = src_nv12 + y_bytes,
        .dst_y = dst_nv12, .dst_uv = dst_nv12 + y_bytes,
        .width = width,    .height = height,
        .src_y_stride = width, .src_uv_stride = width,
        .dst_y_stride = width, .dst_uv_stride = width
    };
    layer0_grade_nv12_planes_neon(cube, cache, &frame, first_row, end_row);
    return 1;
}

static inline int32_t lut_grain_asr_s32(int32_t v, unsigned shift)
{
    uint32_t u = (uint32_t)v;
    uint32_t sign = (v < 0) ? (~0U << (32U - shift)) : 0U;
    return (int32_t)((u >> shift) | sign);
}

static inline uint8_t lut_grain_apply_u8(uint8_t y, int8_t g)
{
    uint32_t lo = (uint32_t)y << 1;
    uint32_t hi = (255u - (uint32_t)y) << 1;
    uint32_t tone = (lo < hi) ? lo : hi;
    if (tone > 64u) {
        tone = 64u;
    }
    int32_t delta = lut_grain_asr_s32((int32_t)g * (int32_t)tone + 32, 6U);
    int32_t out = (int32_t)y + delta;
    if (out < 0) return 0U;
    if (out > 255) return 255U;
    return (uint8_t)out;
}

LUT_GRAIN_SCALAR_SECTION
void layer0_lut_dcache_clean_y_rows(const uint8_t *y, uint32_t y_stride,
                                    uint32_t width,
                                    unsigned first_row, unsigned end_row)
{
#if defined(__aarch64__) && !defined(V71R7_HOST_TEST)
    /* Clean each Y row while it is still hot in L1. Completion is ordered by
     * the caller: the SMP helper executes DSB before parking, and
     * v71r7_lut_apply_nv12_rows_grain executes DSB before returning. Layer 0
     * then cleans UV and publishes with its final barrier. */
    if (!y || width == 0u || y_stride < width || first_row >= end_row) {
        return;
    }
    for (unsigned row = first_row; row < end_row; ++row) {
        const uint8_t *rp = y + (size_t)row * y_stride;
        uintptr_t cp = (uintptr_t)rp & ~(uintptr_t)63u;
        uintptr_t cend = ((uintptr_t)rp + width + 63u) & ~(uintptr_t)63u;
        while (cp + 256u <= cend) {
            __asm__ volatile(
                "dc cvac, %0\n\t"
                "dc cvac, %1\n\t"
                "dc cvac, %2\n\t"
                "dc cvac, %3"
                :: "r"(cp), "r"(cp + 64u), "r"(cp + 128u), "r"(cp + 192u)
                : "memory");
            cp += 256u;
        }
        for (; cp < cend; cp += 64u) {
            __asm__ volatile("dc cvac, %0" :: "r"(cp) : "memory");
        }
    }
#else
    (void)y;
    (void)y_stride;
    (void)width;
    (void)first_row;
    (void)end_row;
#endif
}

LUT_GRAIN_SCALAR_SECTION
void layer0_grade_nv12_planes_grain(const JpegCube *cube, uint32_t *cache,
                                    const Layer0Frame *frame,
                                    unsigned first_row, unsigned end_row,
                                    const int8_t *grain_tile512x256)
{
    if (!grain_tile512x256) {
        layer0_grade_nv12_planes(cube, cache, frame, first_row, end_row);
        return;
    }
    if (!cache || !frame || !frame->src_y || !frame->src_uv ||
        !frame->dst_y || !frame->dst_uv) {
        return;
    }
    size_t dy_stride = frame->dst_y_stride ? frame->dst_y_stride : frame->width;
    unsigned width = frame->width & ~1u;
    if (end_row > frame->height) {
        end_row = frame->height;
    }
    end_row &= ~1u;
    unsigned row0 = first_row & ~1u;
    if (row0 >= end_row || width == 0u) {
        return;
    }

    layer0_grade_nv12_planes(cube, cache, frame, row0, end_row);

    for (unsigned row = row0; row < end_row; ++row) {
        uint8_t *yp = frame->dst_y + (size_t)row * dy_stride;
        const int8_t *trow = grain_tile512x256 + (size_t)(row & 255u) * 512u;
        uint32_t tx = ((row >> 8) * 192u) & 511u;
        for (unsigned x = 0u; x < width; ++x) {
            yp[x] = lut_grain_apply_u8(yp[x], trow[(x + tx) & 511u]);
        }
    }
    layer0_lut_dcache_clean_y_rows(frame->dst_y, (uint32_t)dy_stride,
                                   width, row0, end_row);
}

/* ---- V71.7-r7 528 KiB L2-Resident 64x64x33 Pre-Baked YCbCr 3D LUT (Host Test Only in r8) ---- */
#ifdef V71R7_HOST_TEST

void layer0_bake_ycbcr_64x64x33(const JpegCube *cube, uint32_t *table,
                                uint32_t first_cr, uint32_t end_cr)
{
    if (!cube || !table || first_cr >= end_cr) {
        return;
    }
    if (end_cr > LAYER0_BAKED_CHROMA) {
        end_cr = LAYER0_BAKED_CHROMA;
    }
    for (uint32_t cr6 = first_cr; cr6 < end_cr; ++cr6) {
        unsigned cr = cr6 << 2;
        for (uint32_t cb6 = 0u; cb6 < LAYER0_BAKED_CHROMA; ++cb6) {
            unsigned cb = cb6 << 2;
            JpegCubeChroma off = jpeg_cube_chroma(cb, cr);
            uint32_t *col = table + (((cr6 << 6) | cb6) * LAYER0_BAKED_LUMA);
            for (uint32_t y5 = 0u; y5 < LAYER0_BAKED_LUMA; ++y5) {
                unsigned luma = (y5 < 32u) ? (y5 << 3) : 255u;
                col[y5] = jpeg_cube_sample(cube, luma, off);
            }
        }
    }
}

static inline uint32_t baked_lerp_pixel(const uint32_t *col, unsigned y)
{
    unsigned k = y >> 3;
    unsigned w1 = (y == 255u) ? 8u : (y & 7u);
    unsigned w0 = 8u - w1;
    uint32_t p0 = col[k];
    uint32_t p1 = col[k + 1u];
    unsigned oy  = ((p0 & 255u) * w0 + (p1 & 255u) * w1 + 4u) >> 3;
    unsigned ocb = (((p0 >> 8) & 255u) * w0 + ((p1 >> 8) & 255u) * w1 + 4u) >> 3;
    unsigned ocr = (((p0 >> 16) & 255u) * w0 + ((p1 >> 16) & 255u) * w1 + 4u) >> 3;
    return oy | (ocb << 8) | (ocr << 16);
}

void layer0_grade_nv12_baked(const uint32_t *table, const Layer0Frame *frame,
                             unsigned first, unsigned end)
{
    if (!table || !frame || !frame->src_y || !frame->src_uv ||
        !frame->dst_y || !frame->dst_uv) {
        return;
    }
    size_t sy_stride  = frame->src_y_stride  ? frame->src_y_stride  : frame->width;
    size_t suv_stride = frame->src_uv_stride ? frame->src_uv_stride : frame->width;
    size_t dy_stride  = frame->dst_y_stride  ? frame->dst_y_stride  : frame->width;
    size_t duv_stride = frame->dst_uv_stride ? frame->dst_uv_stride : frame->width;
    unsigned width = frame->width & ~1u;
    if (end > frame->height) {
        end = frame->height;
    }
    end &= ~1u;

    for (unsigned row = first & ~1u; row < end; row += 2u) {
        const uint8_t *sy0 = frame->src_y  + (size_t)row * sy_stride;
        const uint8_t *sy1 = sy0 + sy_stride;
        const uint8_t *suv = frame->src_uv + (size_t)(row >> 1) * suv_stride;
        uint8_t       *dy0 = frame->dst_y  + (size_t)row * dy_stride;
        uint8_t       *dy1 = dy0 + dy_stride;
        uint8_t       *duv = frame->dst_uv + (size_t)(row >> 1) * duv_stride;
        unsigned d_even = (row & 2u) ? 3u : 0u;
        unsigned d_odd  = (row & 2u) ? 1u : 2u;

        for (unsigned x = 0u; x < width; x += 2u) {
            unsigned d = (x & 2u) ? d_odd : d_even;
            unsigned cb_d = (unsigned)suv[x] + d;
            unsigned cr_d = (unsigned)suv[x + 1u] + d;
            if (cb_d > 255u) cb_d = 255u;
            if (cr_d > 255u) cr_d = 255u;
            const uint32_t *col = table + ((((cr_d >> 2) << 6) | (cb_d >> 2)) * LAYER0_BAKED_LUMA);

            uint32_t a = baked_lerp_pixel(col, sy0[x]);
            uint32_t b = baked_lerp_pixel(col, sy0[x + 1u]);
            uint32_t c = baked_lerp_pixel(col, sy1[x]);
            uint32_t e = baked_lerp_pixel(col, sy1[x + 1u]);

            dy0[x]      = (uint8_t)a;
            dy0[x + 1u] = (uint8_t)b;
            dy1[x]      = (uint8_t)c;
            dy1[x + 1u] = (uint8_t)e;

            unsigned sum_cb = (unsigned)(uint8_t)(a >> 8)  + (uint8_t)(b >> 8) +
                              (unsigned)(uint8_t)(c >> 8)  + (uint8_t)(e >> 8);
            unsigned sum_cr = (unsigned)(uint8_t)(a >> 16) + (uint8_t)(b >> 16) +
                              (unsigned)(uint8_t)(c >> 16) + (uint8_t)(e >> 16);
            duv[x]      = (uint8_t)((sum_cb + 2u) >> 2);
            duv[x + 1u] = (uint8_t)((sum_cr + 2u) >> 2);
        }
    }
}
#endif /* V71R7_HOST_TEST */
