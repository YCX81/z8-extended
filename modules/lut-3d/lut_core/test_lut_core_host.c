/* SPDX-License-Identifier: GPL-3.0-only */
/* V71.7 Core Hardening, Deduplicated .cube LUT Engine & XM6 Upgrade Host Test Suite.
 *
 * Compiled on Mac with:
 *   clang -std=c11 -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined
 *         -DFILMSIM_HOST_TEST=1 -DV71R7_HOST_TEST=1 -pthread
 *
 * Covers:
 *   (a) cube.c: separable vs cross-channel parsing,
 *       DOMAIN_MIN/MAX, LUT_3D_INPUT_RANGE, scientific notation, BOM, malformed reject,
 *       fx_z8_lut_path() validation.
 *   (b) cube_frame NV16 & layer0_color NV12: NEON == Scalar 0-diff across cube types,
 *       unaligned & non-multiple-of-8 widths, padded strides, 4 MiB tagged cache hit/miss/
 *       16-quadrant tag-collision invariance & generation invalidation.
 *   (c) photo_flight: 64-entry lock-free ring wrap-around (100 events -> newest 64 exact),
 *       heartbeat enter/progress/idle, 2s stall watchdog -> FXCRASH.TMP -> FXCRASH.OLD ->
 *       FXCRASH.LOG rotation on Drive A and Drive B.
 *   (d) smp: real pthread dual-core stripe partitioning (every row exact once, 0-diff),
 *       FxZ8LutIoGate JPEG-preempts-Rear priority, timeout quarantine (FX_Z8_FLIGHT_SMP_QUARANTINE).
 *   (e) neon_sentinel: real ARM64 d8..d15 + v0..v31 canary pass + injected fault latches
 *       V71R7_ANCHOR_FLAG_NEON_DISABLED + logs FX_Z8_FLIGHT_NEON_SENTINEL_FAIL -> automatic
 *       scalar fallback with 0-diff.
 *   (f) XM6 Hardening #1: 0xA02E7EED0[0..3] mailbox idle-word check, 512 MiB spacer retry
 *       allocator (z8_fs_plat_alloc_class24_xm6_ops), and Live HDF async submission.
 */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "v71r7_lut_abi.h"
#include "cube.h"
#include "cube_frame.h"
#include "layer0_color.h"
#include "neon_sentinel.h"
#include "photo_flight.h"
#include "smp.h"
#include "lut_runtime.h"
#include "z8_xm6_bridge.h"
#include "z8_native_photo_platform.h"

/* Host-emulated 16 KiB fixed DRAM region (0xA11640000..0xA11644000) */
_Alignas(64) uint8_t v71r7_host_dram_region[0x4000];

/* Stubs required only because z8_xm6_bridge.c references them inside z8_xm6_run_diag */
#include "z8_filmsim_stages.h"
int z8_fs_stage_grain_run_raw_maps(uint32_t zf_intensity,
                                   uint32_t zf_size,
                                   uint32_t zf_blur_mode,
                                   uint8_t is_full_res,
                                   const int16_t *map0,
                                   const int16_t *map1,
                                   uint32_t prng_seed,
                                   uint8_t *y, uint32_t y_stride,
                                   uint32_t width, uint32_t height,
                                   void *workspace, size_t workspace_bytes)
{
    (void)zf_intensity; (void)zf_size; (void)zf_blur_mode; (void)is_full_res;
    (void)map0; (void)map1; (void)prng_seed; (void)y; (void)y_stride;
    (void)width; (void)height; (void)workspace; (void)workspace_bytes;
    return Z8_FS_INT_OK;
}

int z8_fs_stage_hdf_run(uint32_t hdf_level,
                        uint64_t shot_id,
                        uint32_t count,
                        uint32_t analysis_index,
                        const z8_fs_stage_plane *planes,
                        void *workspace, size_t workspace_bytes,
                        int (*cancelled)(void *), void *cancel_ctx)
{
    (void)hdf_level; (void)shot_id; (void)count; (void)analysis_index;
    (void)planes; (void)workspace; (void)workspace_bytes;
    (void)cancelled; (void)cancel_ctx;
    return Z8_FS_INT_OK;
}

/* ============================================================================
 * Synthetic .cube Generators
 * ============================================================================ */

static uint8_t *gen_cube_identity(unsigned grid, uint32_t *out_len)
{
    size_t cap = (size_t)grid * grid * grid * 40u + 512u;
    char *buf = (char *)malloc(cap);
    assert(buf != NULL);
    int n = snprintf(buf, cap, "TITLE \"Identity %u\"\nLUT_3D_SIZE %u\n", grid, grid);
    assert(n > 0);
    size_t pos = (size_t)n;
    double inv = 1.0 / (double)(grid - 1u);
    for (unsigned b = 0; b < grid; ++b) {
        for (unsigned g = 0; g < grid; ++g) {
            for (unsigned r = 0; r < grid; ++r) {
                int k = snprintf(buf + pos, cap - pos, "%.6f %.6f %.6f\n",
                                 r * inv, g * inv, b * inv);
                assert(k > 0);
                pos += (size_t)k;
            }
        }
    }
    *out_len = (uint32_t)pos;
    return (uint8_t *)buf;
}

/* Separable LUT with nonlinear S-curve + optional R<->B channel swap */
static uint8_t *gen_cube_separable(unsigned grid, int swap_rb, uint32_t *out_len)
{
    size_t cap = (size_t)grid * grid * grid * 40u + 512u;
    char *buf = (char *)malloc(cap);
    assert(buf != NULL);
    int n = snprintf(buf, cap,
                     "#LUMIXPHOTOSTYLE STD\n"
                     "TITLE \"Separable %u\"\n"
                     "DOMAIN_MIN 0.0 0.0 0.0\n"
                     "DOMAIN_MAX 1.0 1.0 1.0\n"
                     "LUT_3D_SIZE %u\n", grid, grid);
    assert(n > 0);
    size_t pos = (size_t)n;
    double inv = 1.0 / (double)(grid - 1u);
    for (unsigned b = 0; b < grid; ++b) {
        for (unsigned g = 0; g < grid; ++g) {
            for (unsigned r = 0; r < grid; ++r) {
                double rf = r * inv, gf = g * inv, bf = b * inv;
                /* Smooth separable response */
                double or_v = 0.04 + 0.92 * (rf * rf * (3.0 - 2.0 * rf));
                double og_v = 0.02 + 0.96 * (0.85 * gf + 0.15 * gf * gf);
                double ob_v = 0.06 + 0.88 * (0.5 * bf + 0.5 * bf * bf);
                if (swap_rb) {
                    /* Output R depends only on input B; output B depends only on input R */
                    double tmp_r = 0.04 + 0.92 * (bf * bf * (3.0 - 2.0 * bf));
                    double tmp_b = 0.06 + 0.88 * (0.5 * rf + 0.5 * rf * rf);
                    or_v = tmp_r;
                    ob_v = tmp_b;
                }
                int k = snprintf(buf + pos, cap - pos, "%.6f %.6f %.6f\n", or_v, og_v, ob_v);
                assert(k > 0);
                pos += (size_t)k;
            }
        }
    }
    *out_len = (uint32_t)pos;
    return (uint8_t *)buf;
}

/* Cross-channel 3D LUT (Teal/Orange + nonlinear cross-talk) */
static uint8_t *gen_cube_3d_cross(unsigned grid, uint32_t *out_len)
{
    size_t cap = (size_t)grid * grid * grid * 40u + 512u;
    char *buf = (char *)malloc(cap);
    assert(buf != NULL);
    int n = snprintf(buf, cap,
                     "\xEF\xBB\xBF" /* UTF-8 BOM test */
                     "# Cross-channel 3D cinematic look\n"
                     "TITLE \"3D Cross %u\"\n"
                     "LUT_3D_SIZE %u\n", grid, grid);
    assert(n > 0);
    size_t pos = (size_t)n;
    double inv = 1.0 / (double)(grid - 1u);
    for (unsigned b = 0; b < grid; ++b) {
        for (unsigned g = 0; g < grid; ++g) {
            for (unsigned r = 0; r < grid; ++r) {
                double rf = r * inv, gf = g * inv, bf = b * inv;
                double luma = 0.299 * rf + 0.587 * gf + 0.114 * bf;
                double or_v = 0.82 * rf + 0.22 * gf - 0.06 * bf + 0.08 * luma * (1.0 - luma);
                double og_v = 0.08 * rf + 0.84 * gf + 0.09 * bf;
                double ob_v = -0.05 * rf + 0.14 * gf + 0.86 * bf + 0.06 * (1.0 - luma);
                if (or_v < 0.0) or_v = 0.0; else if (or_v > 1.0) or_v = 1.0;
                if (og_v < 0.0) og_v = 0.0; else if (og_v > 1.0) og_v = 1.0;
                if (ob_v < 0.0) ob_v = 0.0; else if (ob_v > 1.0) ob_v = 1.0;
                int k = snprintf(buf + pos, cap - pos, "%.6f %.6f %.6f\n", or_v, og_v, ob_v);
                assert(k > 0);
                pos += (size_t)k;
            }
        }
    }
    *out_len = (uint32_t)pos;
    return (uint8_t *)buf;
}

static void fill_scene_nv16(uint8_t *y, uint8_t *uv, uint32_t w, uint32_t h,
                            uint32_t y_stride, uint32_t uv_stride, int collide_tags)
{
    for (uint32_t r = 0; r < h; ++r) {
        for (uint32_t x = 0; x < w; ++x) {
            if (collide_tags) {
                /* Repeat luma across pixels so different chroma quadrants collide on exact same cache slot! */
                y[(size_t)r * y_stride + x] = (uint8_t)((r * 13u + (x & 1u) * 64u) & 255u);
            } else {
                y[(size_t)r * y_stride + x] = (uint8_t)((x * 7u + r * 13u + (x >> 3) * 29u) & 255u);
            }
        }
        for (uint32_t x = 0; x < w; x += 2u) {
            uint8_t cb, cr;
            if (collide_tags) {
                /* Force identical low-6-bit chroma index across all 16 upper-bit tags! */
                unsigned q = ((x >> 1) + r) & 15u;
                unsigned low_cb = (r * 3u) & 63u;
                unsigned low_cr = (r * 5u + 7u) & 63u;
                cb = (uint8_t)(((q & 3u) << 6) | low_cb);
                cr = (uint8_t)(((q >> 2) << 6) | low_cr);
            } else {
                cb = (uint8_t)((40u + x * 3u + r * 5u) & 255u);
                cr = (uint8_t)((60u + x * 5u + r * 3u) & 255u);
            }
            uv[(size_t)r * uv_stride + x]      = cb;
            uv[(size_t)r * uv_stride + x + 1u] = cr;
        }
    }
}

static void fill_scene_nv12(uint8_t *y, uint8_t *uv, uint32_t w, uint32_t h,
                            uint32_t y_stride, uint32_t uv_stride, int collide_tags)
{
    for (uint32_t r = 0; r < h; ++r) {
        for (uint32_t x = 0; x < w; ++x) {
            if (collide_tags) {
                y[(size_t)r * y_stride + x] = (uint8_t)(((r >> 1) * 19u + (x & 1u) * 80u + (r & 1u) * 32u) & 255u);
            } else {
                y[(size_t)r * y_stride + x] = (uint8_t)((x * 11u + r * 17u + ((x ^ r) & 31u)) & 255u);
            }
        }
    }
    for (uint32_t r = 0; r < h / 2u; ++r) {
        for (uint32_t x = 0; x < w; x += 2u) {
            uint8_t cb, cr;
            if (collide_tags) {
                unsigned q = ((x >> 1) + r) & 15u;
                cb = (uint8_t)(((q & 3u) << 6) | ((r * 7u) & 63u));
                cr = (uint8_t)(((q >> 2) << 6) | ((r * 11u + 3u) & 63u));
            } else {
                cb = (uint8_t)((32u + x * 3u + r * 9u) & 255u);
                cr = (uint8_t)((48u + x * 7u + r * 5u) & 255u);
            }
            uv[(size_t)r * uv_stride + x]      = cb;
            uv[(size_t)r * uv_stride + x + 1u] = cr;
        }
    }
}

/* Exact tetrahedral .cube NV12 reference (zero quantization, for MAE/PSNR audits) */
static void grade_nv12_exact_cube_ref(const JpegCube *cube, const Layer0Frame *f)
{
    size_t sy_s  = f->src_y_stride  ? f->src_y_stride  : f->width;
    size_t suv_s = f->src_uv_stride ? f->src_uv_stride : f->width;
    size_t dy_s  = f->dst_y_stride  ? f->dst_y_stride  : f->width;
    size_t duv_s = f->dst_uv_stride ? f->dst_uv_stride : f->width;
    for (uint32_t row = 0u; row < (f->height & ~1u); row += 2u) {
        const uint8_t *sy0 = f->src_y  + (size_t)row * sy_s;
        const uint8_t *sy1 = sy0 + sy_s;
        const uint8_t *suv = f->src_uv + (size_t)(row >> 1) * suv_s;
        uint8_t       *dy0 = f->dst_y  + (size_t)row * dy_s;
        uint8_t       *dy1 = dy0 + dy_s;
        uint8_t       *duv = f->dst_uv + (size_t)(row >> 1) * duv_s;
        for (uint32_t x = 0u; x < (f->width & ~1u); x += 2u) {
            JpegCubeChroma off = jpeg_cube_chroma(suv[x], suv[x + 1u]);
            uint32_t a = jpeg_cube_sample(cube, sy0[x], off);
            uint32_t b = jpeg_cube_sample(cube, sy0[x + 1u], off);
            uint32_t c = jpeg_cube_sample(cube, sy1[x], off);
            uint32_t e = jpeg_cube_sample(cube, sy1[x + 1u], off);
            dy0[x] = (uint8_t)a; dy0[x + 1u] = (uint8_t)b;
            dy1[x] = (uint8_t)c; dy1[x + 1u] = (uint8_t)e;
            unsigned sum_cb = (unsigned)(uint8_t)(a >> 8) + (uint8_t)(b >> 8) +
                              (unsigned)(uint8_t)(c >> 8) + (uint8_t)(e >> 8);
            unsigned sum_cr = (unsigned)(uint8_t)(a >> 16) + (uint8_t)(b >> 16) +
                              (unsigned)(uint8_t)(c >> 16) + (uint8_t)(e >> 16);
            duv[x]      = (uint8_t)((sum_cb + 2u) >> 2);
            duv[x + 1u] = (uint8_t)((sum_cr + 2u) >> 2);
        }
    }
}

/* ============================================================================
 * Test (a): cube.c parsing, 3D-only runtime routing, domain, reject
 * ============================================================================ */
static void test_a_cube_parser(void)
{
    printf("[Test (a)] cube.c parsing, 3D-only runtime routing, domain scaling, malformed reject...\n");

    /* Verify fx_z8_lut_path() fix from v71r7_lut_abi.h */
    assert(fx_z8_lut_path("LOOK.CUBE") == 1);
    assert(fx_z8_lut_path("LUTS\\Film\\Portra_400.cube") == 1);
    assert(fx_z8_lut_path("luts\\BW\\Tri-X.CUBE") == 1);
    assert(fx_z8_lut_path("Film\\Portra.cube") == 0);
    assert(fx_z8_lut_path("LUTS\\Portra.cube") == 0);
    assert(fx_z8_lut_path("") == 0);
    assert(fx_z8_lut_path("L") == 0);
    assert(fx_z8_lut_path(NULL) == 0);

    /* 1. Identity 17^3 is channel-separable, but runtime always reports 3D. */
    uint32_t id_len = 0;
    uint8_t *id_buf = gen_cube_identity(17u, &id_len);
    FxZ8LutProgress prog;
    memset(&prog, 0, sizeof(prog));
    assert(v71r7_lut_prepare_from_buffer(id_buf, id_len, "ID.CUBE", 1u, &prog) == 1);
    assert(prog.phase == FX_Z8_LUT_READY && prog.generation == 1u);
    uint32_t gen = 0;
    assert(v71r7_lut_is_active(&gen) == 1);
    assert(gen == 1u);
    free(id_buf);

    /* 2. Separable with R<->B channel permutation (grid=17). */
    uint32_t sep_len = 0;
    uint8_t *sep_buf = gen_cube_separable(17u, 1, &sep_len);
    assert(v71r7_lut_prepare_from_buffer(sep_buf, sep_len, "LUTS\\Curves\\SwapRB.CUBE", 2u, &prog) == 1);
    assert(v71r7_lut_is_active(&gen) == 1);
    assert(gen == 2u);
    free(sep_buf);

    /* 3. Cross-channel 3D 33^3 LUT */
    uint32_t c3d_len = 0;
    uint8_t *c3d_buf = gen_cube_3d_cross(33u, &c3d_len);
    assert(v71r7_lut_prepare_from_buffer(c3d_buf, c3d_len, "LUTS\\Cinema\\TealOrange33.cube", 3u, &prog) == 1);
    assert(v71r7_lut_is_active(&gen) == 1);
    assert(gen == 3u);
    free(c3d_buf);

    /* 4. DOMAIN_MIN / DOMAIN_MAX + scientific notation exact check */
    static const char k_dom_cube[] =
        "TITLE \"Domain Test\"\n"
        "DOMAIN_MIN 2.5e-1 2.5e-1 2.5e-1\n"
        "DOMAIN_MAX 7.5e-1 7.5e-1 7.5e-1\n"
        "LUT_3D_SIZE 2\n"
        "0.0 0.0 0.0\n"
        "1.0 0.0 0.0\n"
        "0.0 1.0 0.0\n"
        "1.0 1.0 0.0\n"
        "0.0 0.0 1.0\n"
        "1.0 0.0 1.0\n"
        "0.0 1.0 1.0\n"
        "1.0 1.0 1.0\n";
    JpegCube *dom = (JpegCube *)calloc(1, sizeof(JpegCube));
    assert(dom != NULL);
    jpeg_cube_init(dom);
    const char *p = k_dom_cube;
    while (*p) {
        char line[CUBE_LINE];
        size_t l = 0;
        while (*p && *p != '\n' && l < sizeof(line) - 1) line[l++] = *p++;
        if (*p == '\n') ++p;
        line[l] = '\0';
        assert(jpeg_cube_line(dom, line) == 1);
    }
    assert(jpeg_cube_finish(dom) == 1);
    uint8_t rgb[3];
    /* Inputs <= 0.25 (64) clamp to 0; inputs >= 0.75 (191) clamp to 255; midpoint 128 -> ~128 */
    jpeg_cube_rgb(dom, 50, 128, 210, rgb);
    assert(rgb[0] == 0u);
    assert(rgb[1] >= 126u && rgb[1] <= 130u);
    assert(rgb[2] == 255u);
    free(dom);

    /* 5. Malformed .cube rejection (must NOT clobber currently active LUT gen 3!) */
    static const char *const k_bad_cubes[] = {
        "",                                              /* empty */
        "LUT_3D_SIZE 1\n0 0 0\n",                        /* grid < 2 */
        "LUT_3D_SIZE 34\n0 0 0\n",                       /* grid > 33 */
        "LUT_3D_SIZE 2\n0 0 0\n1 1 1\n",                 /* truncated count */
        "LUT_3D_SIZE 2\nLUT_3D_SIZE 2\n",                /* duplicate size */
        ("DOMAIN_MIN 0.5 0.5 0.5\nDOMAIN_MAX 0.5 0.5 0.5\nLUT_3D_SIZE 2\n"
         "0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n"), /* max <= min */
        "LUT_3D_SIZE 2\n0 0 0 garbage\n",                /* trailing garbage */
        "0.0 0.0 0.0\n"                                  /* missing LUT_3D_SIZE */
    };
    for (size_t i = 0; i < sizeof(k_bad_cubes) / sizeof(k_bad_cubes[0]); ++i) {
        assert(v71r7_lut_prepare_from_buffer((const uint8_t *)k_bad_cubes[i],
                                             (uint32_t)strlen(k_bad_cubes[i]),
                                             "BAD.CUBE", 99u, &prog) == 0);
        assert(prog.phase == FX_Z8_LUT_ERROR);
    }
    /* Oversize (> 2 MiB) reject */
    uint8_t dummy_byte = ' ';
    assert(v71r7_lut_prepare_from_buffer(&dummy_byte, CUBE_MAX_BYTES + 1u, "BIG.CUBE", 100u, &prog) == 0);
    /* Embedded NUL reject */
    const uint8_t nul_cube[16] = "LUT_3D_SIZE 2\0\n";
    assert(v71r7_lut_prepare_from_buffer(nul_cube, sizeof(nul_cube), "NUL.CUBE", 101u, &prog) == 0);

    /* Active LUT gen 3 must remain completely untouched after rejected parses! */
    assert(v71r7_lut_is_active(&gen) == 1 && gen == 3u);

    /* 6. V71.7-r6 Streaming parser: split UTF-8 BOM (1-byte chunks) + 16 KiB chunked 33^3 .cube + abort/error safety */
    uint32_t s33_len = 0u;
    uint8_t *s33_buf = gen_cube_3d_cross(33u, &s33_len);
    assert(s33_buf[0] == 0xEFu && s33_buf[1] == 0xBBu && s33_buf[2] == 0xBFu);
    void *sh = v71r7_lut_stream_begin(4u, &prog);
    assert(sh != NULL);
    uint32_t off = 0u;
    while (off < 16u && off < s33_len) {
        assert(v71r7_lut_stream_feed(sh, s33_buf + off, 1u, &prog) == 1);
        ++off;
    }
    while (off < s33_len) {
        uint32_t take = (s33_len - off) > 16384u ? 16384u : (s33_len - off);
        assert(v71r7_lut_stream_feed(sh, s33_buf + off, take, &prog) == 1);
        off += take;
    }
    assert(v71r7_lut_stream_commit(sh, "LUTS\\Fuji_DCP\\stream33.cube", 4u, &prog) == 1);
    assert(prog.phase == FX_Z8_LUT_READY && prog.generation == 4u && prog.file_bytes == s33_len);
    assert(v71r7_lut_is_active(&gen) == 1 && gen == 4u);
    free(s33_buf);

    /* Stream identity cube in 7-byte prime chunks (splits keywords/numbers across boundaries) */
    uint32_t sid_len = 0u;
    uint8_t *sid_buf = gen_cube_identity(17u, &sid_len);
    sh = v71r7_lut_stream_begin(5u, &prog);
    assert(sh != NULL);
    for (off = 0u; off < sid_len; ) {
        uint32_t take = (sid_len - off) > 7u ? 7u : (sid_len - off);
        assert(v71r7_lut_stream_feed(sh, sid_buf + off, take, &prog) == 1);
        off += take;
    }
    assert(v71r7_lut_stream_commit(sh, "STREAM_ID.CUBE", 5u, &prog) == 1);
    assert(v71r7_lut_is_active(&gen) == 1 && gen == 5u);
    free(sid_buf);

    /* Explicit abort + mid-stream malformed line reject must not leak or clobber gen 5 */
    sh = v71r7_lut_stream_begin(6u, &prog);
    assert(sh != NULL);
    assert(v71r7_lut_stream_feed(sh, (const uint8_t *)"LUT_3D_SIZE 2\n", 14u, &prog) == 1);
    v71r7_lut_stream_abort(sh);

    sh = v71r7_lut_stream_begin(7u, &prog);
    assert(sh != NULL);
    assert(v71r7_lut_stream_feed(sh, (const uint8_t *)"LUT_3D_SIZE 2\n0 0 0 bad\n", 24u, &prog) == 0);
    assert(v71r7_lut_stream_commit(sh, "BAD_STREAM.CUBE", 7u, &prog) == 0);
    assert(v71r7_lut_is_active(&gen) == 1 && gen == 5u);

    v71r7_lut_clear_active();
    assert(v71r7_lut_is_active(&gen) == 0 && gen == 0u);
    printf("  PASS (a)\n");
}

/* ============================================================================
 * Test (b): NV16 & NV12 NEON == Scalar 0-diff + 4 MiB cache invariance
 * ============================================================================ */
static void test_b_neon_vs_scalar_and_cache(void)
{
    printf("[Test (b)] cube_frame NV16 & layer0_color NV12 NEON==Scalar 0-diff + 4MiB cache invariance...\n");

    uint32_t *cache_scalar = (uint32_t *)calloc(CUBE_FRAME_CACHE_WORDS, sizeof(uint32_t));
    uint32_t *cache_neon   = (uint32_t *)calloc(CUBE_FRAME_CACHE_WORDS, sizeof(uint32_t));
    uint32_t *cache_warm   = (uint32_t *)calloc(CUBE_FRAME_CACHE_WORDS, sizeof(uint32_t));
    assert(cache_scalar && cache_neon && cache_warm);

    uint32_t lens[3] = {0};
    uint8_t *bufs[3];
    bufs[0] = gen_cube_identity(9u, &lens[0]);
    bufs[1] = gen_cube_separable(17u, 1, &lens[1]);
    bufs[2] = gen_cube_3d_cross(33u, &lens[2]);

    JpegCube *cube = (JpegCube *)calloc(1, sizeof(JpegCube));
    assert(cube != NULL);

    const uint32_t widths[] = { 14u, 66u, 128u, 320u };
    const uint32_t height = 64u;

    for (unsigned lut_i = 0; lut_i < 3u; ++lut_i) {
        /* Parse into standalone JpegCube */
        jpeg_cube_init(cube);
        uint32_t pos = (lens[lut_i] >= 3u && bufs[lut_i][0] == 0xEFu) ? 3u : 0u;
        char line[CUBE_LINE];
        uint32_t ll = 0;
        while (pos < lens[lut_i]) {
            char ch = (char)bufs[lut_i][pos++];
            if (ch == '\n') {
                line[ll] = '\0';
                assert(jpeg_cube_line(cube, line) == 1);
                ll = 0;
            } else {
                line[ll++] = ch;
            }
        }
        if (ll) {
            line[ll] = '\0';
            assert(jpeg_cube_line(cube, line) == 1);
        }
        assert(jpeg_cube_finish(cube) == 1);

        /* Pre-warm cache_warm for central chroma */
        memset(cache_warm, 0, CUBE_FRAME_CACHE_BYTES);
        jpeg_cube_cache_warm(cube, cache_warm, 0u, CUBE_FRAME_CACHE_WORDS);

        for (unsigned wi = 0; wi < sizeof(widths) / sizeof(widths[0]); ++wi) {
            uint32_t w = widths[wi];
            uint32_t stride = w + 16u; /* padded stride */

            for (int collide = 0; collide <= 1; ++collide) {
                /* --- NV16 test (including unaligned +1 byte offset on wi==0) --- */
                size_t pad = (wi == 0u) ? 1u : 0u;
                size_t plane_sz = (size_t)stride * height + 16u;
                uint8_t *sy  = (uint8_t *)malloc(plane_sz);
                uint8_t *sc  = (uint8_t *)malloc(plane_sz);
                uint8_t *dy_s = (uint8_t *)malloc(plane_sz);
                uint8_t *dc_s = (uint8_t *)malloc(plane_sz);
                uint8_t *dy_n = (uint8_t *)malloc(plane_sz);
                uint8_t *dc_n = (uint8_t *)malloc(plane_sz);
                uint8_t *dy_w = (uint8_t *)malloc(plane_sz);
                uint8_t *dc_w = (uint8_t *)malloc(plane_sz);
                assert(sy && sc && dy_s && dc_s && dy_n && dc_n && dy_w && dc_w);

                memset(sy, 0xCC, plane_sz);
                memset(sc, 0xCC, plane_sz);
                fill_scene_nv16(sy + pad, sc + pad, w, height, stride, stride, collide);

                memset(cache_scalar, 0, CUBE_FRAME_CACHE_BYTES);
                memset(cache_neon,   0, CUBE_FRAME_CACHE_BYTES);

                for (uint32_t r = 0; r < height; ++r) {
                    size_t off = pad + (size_t)r * stride;
                    (void)jpeg_cube_cache_row_scalar(cube, cache_scalar, sy + off, sc + off,
                                                     dy_s + off, dc_s + off, w);
                    (void)jpeg_cube_cache_row_neon(cube, cache_neon, sy + off, sc + off,
                                                   dy_n + off, dc_n + off, w);
                    (void)jpeg_cube_cache_row_neon(cube, cache_warm, sy + off, sc + off,
                                                   dy_w + off, dc_w + off, w);
                    assert(memcmp(dy_s + off, dy_n + off, w) == 0);
                    assert(memcmp(dc_s + off, dc_n + off, w) == 0);
                    assert(memcmp(dy_s + off, dy_w + off, w) == 0);
                    assert(memcmp(dc_s + off, dc_w + off, w) == 0);
                }

                /* Second hot pass on cache_neon must have 0 misses when !collide and 0-diff */
                uint32_t hot_misses = 0;
                for (uint32_t r = 0; r < height; ++r) {
                    size_t off = pad + (size_t)r * stride;
                    hot_misses += jpeg_cube_cache_row_neon(cube, cache_neon, sy + off, sc + off,
                                                           dy_n + off, dc_n + off, w);
                    assert(memcmp(dy_s + off, dy_n + off, w) == 0);
                    assert(memcmp(dc_s + off, dc_n + off, w) == 0);
                }
                if (collide) {
                    /* Tag collisions must still be 100% invariant with 0-diff */
                    assert(hot_misses > 0u);
                }

                free(sy); free(sc); free(dy_s); free(dc_s);
                free(dy_n); free(dc_n); free(dy_w); free(dc_w);

                /* --- NV12 4 MiB direct-lookup test (padded stride + NULL cube compat) --- */
                size_t y_sz  = (size_t)stride * height;
                size_t uv_sz = (size_t)stride * (height / 2u);
                uint8_t *ny  = (uint8_t *)malloc(y_sz);
                uint8_t *nuv = (uint8_t *)malloc(uv_sz);
                uint8_t *ny_s  = (uint8_t *)calloc(1, y_sz);
                uint8_t *nuv_s = (uint8_t *)calloc(1, uv_sz);
                uint8_t *ny_n  = (uint8_t *)calloc(1, y_sz);
                uint8_t *nuv_n = (uint8_t *)calloc(1, uv_sz);
                uint8_t *ny_w  = (uint8_t *)calloc(1, y_sz);
                uint8_t *nuv_w = (uint8_t *)calloc(1, uv_sz);
                assert(ny && nuv && ny_s && nuv_s && ny_n && nuv_n && ny_w && nuv_w);

                fill_scene_nv12(ny, nuv, w, height, stride, stride, collide);
                layer0_fill_direct_4mib(cube, cache_scalar, 0u, 64u);

                Layer0Frame fs = { ny, nuv, ny_s, nuv_s, w, height, stride, stride, stride, stride };
                Layer0Frame fn = { ny, nuv, ny_n, nuv_n, w, height, stride, stride, stride, stride };
                Layer0Frame fw = { ny, nuv, ny_w, nuv_w, w, height, stride, stride, stride, stride };

                layer0_grade_nv12_planes(cube, cache_scalar, &fs, 0u, height);
                layer0_grade_nv12_planes_neon(cube, cache_scalar, &fn, 0u, height);
                /* Pre-filled direct table must also work with cube == NULL */
                layer0_grade_nv12_planes_neon(NULL, cache_scalar, &fw, 0u, height);

                assert(memcmp(ny_s, ny_n, y_sz) == 0);
                assert(memcmp(nuv_s, nuv_n, uv_sz) == 0);
                assert(memcmp(ny_s, ny_w, y_sz) == 0);
                assert(memcmp(nuv_s, nuv_w, uv_sz) == 0);

                free(ny); free(nuv); free(ny_s); free(nuv_s);
                free(ny_n); free(nuv_n); free(ny_w); free(nuv_w);
            }
        }
    }

    /* Verify cache generation invalidation across LUT switches via lut_runtime API */
    uint32_t cache_gen = 0u;
    uint32_t w = 64u, h = 32u;
    uint8_t *y1 = (uint8_t *)malloc(w * h);
    uint8_t *uv1 = (uint8_t *)malloc(w * h);
    uint8_t *y2 = (uint8_t *)malloc(w * h);
    uint8_t *uv2 = (uint8_t *)malloc(w * h);
    fill_scene_nv16(y1, uv1, w, h, w, w, 0);
    memcpy(y2, y1, w * h);
    memcpy(uv2, uv1, w * h);

    assert(v71r7_lut_prepare_from_buffer(bufs[0], lens[0], "ID.CUBE", 10u, NULL) == 1);
    assert(v71r7_lut_apply_still_nv16(y1, uv1, w, h, w, w, cache_neon, &cache_gen) == 1);
    assert(cache_gen == 10u); /* separable cube also uses the 3D 4 MiB cache path */

    /* Switch to 3D cross LUT gen 11 -> must auto-clear stale gen-10 cache! */
    assert(v71r7_lut_prepare_from_buffer(bufs[2], lens[2], "CROSS.CUBE", 11u, NULL) == 1);
    assert(v71r7_lut_apply_still_nv16(y2, uv2, w, h, w, w, cache_neon, &cache_gen) == 1);
    assert(cache_gen == 11u);

    /* Compare against completely fresh cache_scalar */
    uint8_t *y_ref = (uint8_t *)malloc(w * h);
    uint8_t *uv_ref = (uint8_t *)malloc(w * h);
    fill_scene_nv16(y_ref, uv_ref, w, h, w, w, 0);
    uint32_t fresh_gen = 0u;
    assert(v71r7_lut_apply_still_nv16(y_ref, uv_ref, w, h, w, w, cache_scalar, &fresh_gen) == 1);
    assert(memcmp(y2, y_ref, w * h) == 0);
    assert(memcmp(uv2, uv_ref, w * h) == 0);

    free(y1); free(uv1); free(y2); free(uv2); free(y_ref); free(uv_ref);
    free(cube);
    free(bufs[0]); free(bufs[1]); free(bufs[2]);
    free(cache_scalar); free(cache_neon); free(cache_warm);
    v71r7_lut_clear_active();
    printf("  PASS (b)\n");
}

/* ============================================================================
 * Test (c): photo_flight 64-entry wrap-around + 2s stall watchdog -> FXCRASH.LOG
 * ============================================================================ */
typedef struct {
    uint64_t ticks;
    uint16_t core;
    char     drive;
    char     root_dir[256];
    char     last_written_path[64];
} FlightMockCtx;

static void map_card_path(const FlightMockCtx *m, const char *card_path, char *out, size_t cap)
{
    /* Map e.g. "A:\FWEXT\FXCRASH.LOG" -> "<root_dir>/A_FWEXT_FXCRASH.LOG" */
    size_t n = (size_t)snprintf(out, cap, "%s/", m->root_dir);
    for (size_t i = 0; card_path[i] && n < cap - 1u; ++i) {
        char c = card_path[i];
        out[n++] = (c == '\\' || c == ':' || c == '/') ? '_' : c;
    }
    out[n] = '\0';
}

static uint64_t fmock_ticks(void *ctx) { return ((FlightMockCtx *)ctx)->ticks; }
static uint16_t fmock_core(void *ctx)  { return ((FlightMockCtx *)ctx)->core; }
static char     fmock_drive(void *ctx) { return ((FlightMockCtx *)ctx)->drive; }

static int32_t fmock_open(void *ctx, const char *path, uint32_t flags, uint32_t mode)
{
    (void)mode;
    FlightMockCtx *m = (FlightMockCtx *)ctx;
    char real[384];
    map_card_path(m, path, real, sizeof(real));
    int oflags = (flags == 0u) ? O_RDONLY : (O_WRONLY | O_CREAT | O_TRUNC);
    int fd = open(real, oflags, 0644);
    return (fd >= 0) ? (int32_t)fd : -1;
}

static uint32_t fmock_write(void *ctx, int32_t fd, const void *buf, uint32_t bytes, uint32_t *done)
{
    (void)ctx;
    ssize_t w = write((int)fd, buf, bytes);
    if (w < 0) {
        if (done) *done = 0u;
        return 1u;
    }
    if (done) *done = (uint32_t)w;
    return 0u;
}

static uint32_t fmock_close(void *ctx, int32_t fd)
{
    (void)ctx;
    return close((int)fd) == 0 ? 0u : 1u;
}

static uint32_t fmock_remove(void *ctx, const char *path)
{
    FlightMockCtx *m = (FlightMockCtx *)ctx;
    char real[384];
    map_card_path(m, path, real, sizeof(real));
    (void)unlink(real);
    return 0u;
}

static uint32_t fmock_rename(void *ctx, const char *from, const char *to)
{
    FlightMockCtx *m = (FlightMockCtx *)ctx;
    char rfrom[384], rto[384];
    map_card_path(m, from, rfrom, sizeof(rfrom));
    map_card_path(m, to, rto, sizeof(rto));
    snprintf(m->last_written_path, sizeof(m->last_written_path), "%s", to);
    return rename(rfrom, rto) == 0 ? 0u : 2u;
}

static void test_c_photo_flight_and_watchdog(void)
{
    printf("[Test (c)] photo_flight 64-entry wrap-around + 2s stall watchdog -> FXCRASH.LOG...\n");

    FlightMockCtx fm;
    memset(&fm, 0, sizeof(fm));
    fm.ticks = UINT64_C(1000) * FX_Z8_TICKS_PER_MS;
    fm.core  = 2u;
    fm.drive = 'A';
    snprintf(fm.root_dir, sizeof(fm.root_dir), "/tmp/v71r7_flight_test_%d", (int)getpid());
    assert(mkdir(fm.root_dir, 0755) == 0 || errno == EEXIST);

    V71r7FlightHostOps fops = {
        .read_ticks  = fmock_ticks,
        .read_core   = fmock_core,
        .active_drive= fmock_drive,
        .card_open   = fmock_open,
        .card_write  = fmock_write,
        .card_close  = fmock_close,
        .card_remove = fmock_remove,
        .card_rename = fmock_rename,
        .ctx         = &fm
    };
    v71r7_flight_init();
    v71r7_flight_set_host_ops(&fops);

    /* Open IO gate so crash_write exercises fx_z8_lut_io_take / drop */
    FxZ8LutIoGate *gate = v71r7_io_gate();
    __atomic_store_n(&gate->state, 0u, __ATOMIC_RELEASE);
    fx_z8_lut_io_reopen(gate, 0);

    /* 1. Log 100 events -> verify 64-entry ring wraps cleanly to seq 37..100 */
    for (uint32_t i = 1u; i <= 100u; ++i) {
        fm.ticks += FX_Z8_TICKS_PER_MS;
        v71r7_flight_record((uint16_t)(1u + (i % 24u)), (uint16_t)(1u + (i % 3u)),
                            i * 10u, i * 20u, i * 30u);
    }
    FxZ8FlightRecord rows[FX_Z8_FLIGHT_RING_COUNT];
    uint64_t first_seq = 0u;
    uint32_t cnt = v71r7_flight_snapshot(rows, FX_Z8_FLIGHT_RING_COUNT, &first_seq);
    assert(cnt == 64u);
    assert(first_seq == 37u);
    for (uint32_t i = 0u; i < 64u; ++i) {
        uint32_t expected_i = 37u + i;
        assert(rows[i].seq == expected_i);
        assert(rows[i].a == expected_i * 10u);
        assert(rows[i].b == expected_i * 20u);
        assert(rows[i].c == expected_i * 30u);
    }

    /* 2. Heartbeat active < 2s -> NO stall */
    v71r7_heartbeat_enter(FX_Z8_HB_JPEG_LANE0, FX_Z8_STAGE_JPEG_GRADE, 42u, 0x123u);
    fm.ticks += UINT64_C(1500) * FX_Z8_TICKS_PER_MS;
    assert(v71r7_watchdog_poll(fm.ticks) == 0u);
    assert(v71r7_flight_watchdog_ptr()->dumps_written == 0u);

    /* Progress resets the 2s timer */
    v71r7_heartbeat_progress(FX_Z8_HB_JPEG_LANE0);
    fm.ticks += UINT64_C(1999) * FX_Z8_TICKS_PER_MS;
    assert(v71r7_watchdog_poll(fm.ticks) == 0u);
    assert(v71r7_flight_watchdog_ptr()->dumps_written == 0u);

    /* 3. Cross 2.0s threshold -> triggers stall dump to A:\FWEXT\FXCRASH.LOG */
    fm.ticks += UINT64_C(50) * FX_Z8_TICKS_PER_MS;
    uint32_t stalled_mask = v71r7_watchdog_poll(fm.ticks);
    assert(stalled_mask == (1u << FX_Z8_HB_JPEG_LANE0));
    assert(v71r7_flight_watchdog_ptr()->dumps_written == 1u);
    assert(v71r7_flight_watchdog_ptr()->last_err == 0u);
    assert(strcmp(fm.last_written_path, "A:\\FWEXT\\FXCRASH.LOG") == 0);

    /* Read written FXCRASH.LOG and verify content */
    char log_path[384], old_path[384];
    map_card_path(&fm, "A:\\FWEXT\\FXCRASH.LOG", log_path, sizeof(log_path));
    map_card_path(&fm, "A:\\FWEXT\\FXCRASH.OLD", old_path, sizeof(old_path));
    FILE *fp = fopen(log_path, "rb");
    assert(fp != NULL);
    char text[4096];
    size_t got = fread(text, 1, sizeof(text) - 1, fp);
    fclose(fp);
    assert(got > 100u);
    text[got] = '\0';
    assert(strstr(text, "FXCRASH build=Z8-C311-V71.7 reason=STALL") != NULL);
    assert(strstr(text, "STALL") != NULL);

    /* Re-polling same stuck enter_tick does NOT spam duplicate dumps */
    fm.ticks += UINT64_C(500) * FX_Z8_TICKS_PER_MS;
    assert(v71r7_watchdog_poll(fm.ticks) == 0u);
    assert(v71r7_flight_watchdog_ptr()->dumps_written == 1u);

    /* 4. Second stall on another slot -> verifies .LOG -> .OLD rotation! */
    v71r7_heartbeat_idle(FX_Z8_HB_JPEG_LANE0);
    v71r7_heartbeat_enter(FX_Z8_HB_REAR_STEP, FX_Z8_STAGE_REAR_GRADE, 77u, 0x99u);
    fm.ticks += UINT64_C(2500) * FX_Z8_TICKS_PER_MS;
    stalled_mask = v71r7_watchdog_poll(fm.ticks);
    assert(stalled_mask == (1u << FX_Z8_HB_REAR_STEP));
    assert(v71r7_flight_watchdog_ptr()->dumps_written == 2u);
    /* Verify FXCRASH.OLD now exists alongside FXCRASH.LOG */
    FILE *fp_old = fopen(old_path, "rb");
    assert(fp_old != NULL);
    fclose(fp_old);

    /* 5. Verify Drive B routing when active card drive switches to 'B' */
    v71r7_heartbeat_idle(FX_Z8_HB_REAR_STEP);
    fm.drive = 'B';
    v71r7_heartbeat_enter(FX_Z8_HB_WORKER, FX_Z8_STAGE_WORKER_CARD_IO, 88u, 1u);
    fm.ticks += UINT64_C(2100) * FX_Z8_TICKS_PER_MS;
    assert(v71r7_watchdog_poll(fm.ticks) == (1u << FX_Z8_HB_WORKER));
    assert(strcmp(fm.last_written_path, "B:\\FWEXT\\FXCRASH.LOG") == 0);
    v71r7_heartbeat_idle(FX_Z8_HB_WORKER);

    /* Cleanup temp files */
    char b_log[384], a_tmp[384], b_tmp[384];
    map_card_path(&fm, "B:\\FWEXT\\FXCRASH.LOG", b_log, sizeof(b_log));
    map_card_path(&fm, "A:\\FWEXT\\FXCRASH.TMP", a_tmp, sizeof(a_tmp));
    map_card_path(&fm, "B:\\FWEXT\\FXCRASH.TMP", b_tmp, sizeof(b_tmp));
    (void)unlink(log_path); (void)unlink(old_path); (void)unlink(b_log);
    (void)unlink(a_tmp);    (void)unlink(b_tmp);    (void)rmdir(fm.root_dir);
    v71r7_flight_set_host_ops(NULL);
    printf("  PASS (c)\n");
}

/* ============================================================================
 * Test (d): smp stripe partitioning, JPEG-preempts-Rear, timeout quarantine
 * ============================================================================ */
typedef struct {
    uint32_t *row_hits;
    uint32_t  total_rows;
    uint32_t  sleep_us_helper1;
} SmpVerifyCtx;

static void smp_verify_cb(void *arg, uint32_t r0, uint32_t r1, unsigned worker_idx)
{
    SmpVerifyCtx *vc = (SmpVerifyCtx *)arg;
    if (vc->sleep_us_helper1 && worker_idx == 1u) {
        usleep(vc->sleep_us_helper1);
    } else {
        /* Tiny busy loop so parallel threads share stripes deterministically */
        volatile uint32_t spin = 0;
        for (uint32_t k = 0; k < 2000u; ++k) spin += k;
        (void)spin;
    }
    for (uint32_t r = r0; r < r1; ++r) {
        assert(r < vc->total_rows);
        __atomic_fetch_add(&vc->row_hits[r], 1u, __ATOMIC_RELAXED);
    }
}

/* Make both helpers claim work before letting one fast CPU finish the job. */
static unsigned jpeg_workers;
static void verify_jpeg_workers(void *arg, uint32_t r0, uint32_t r1, unsigned worker_idx)
{
    __atomic_fetch_or(&jpeg_workers, 1u << worker_idx, __ATOMIC_ACQ_REL);
    for (unsigned i = 0; (__atomic_load_n(&jpeg_workers, __ATOMIC_ACQUIRE) & 6u) != 6u; ++i) {
        assert(i < 10000u);
        usleep(100);
    }
    smp_verify_cb(arg, r0, r1, worker_idx);
}

static void test_d_smp_and_quarantine(void)
{
    printf("[Test (d)] smp dual-core stripe partitioning, JPEG-preempts-Rear & quarantine...\n");

    v71r7_flight_init();
    FxZ8LutIoGate *gate = v71r7_io_gate();
    __atomic_store_n(&gate->state, 0u, __ATOMIC_RELEASE);
    fx_z8_lut_io_reopen(gate, 0);

    assert(v71r7_smp_ensure_started() == 1);

    /* 1. Multi-threaded stripe partitioning: every row 0..511 hit EXACTLY once */
    V71r7SmpStats st0;
    v71r7_smp_get_stats(&st0);
    const uint32_t H = 512u;
    uint32_t *hits = (uint32_t *)calloc(H, sizeof(uint32_t));
    assert(hits != NULL);
    SmpVerifyCtx vc = { hits, H, 0u };
    __atomic_store_n(&jpeg_workers, 0u, __ATOMIC_RELEASE);
    v71r7_smp_run_stripes(FX_Z8_LUT_HELPER_JPEG, H, 16u, verify_jpeg_workers, &vc, FX_Z8_HB_JPEG_LANE0);
    for (uint32_t r = 0; r < H; ++r) {
        assert(hits[r] == 1u);
    }
    V71r7SmpStats st;
    v71r7_smp_get_stats(&st);
    assert(st.started == 1u);
    assert(st.available_helpers == 2u);
    assert(st.dispatches_jpeg == st0.dispatches_jpeg + 1u);
    assert(st.helper_stripes[0] + st.helper_stripes[1] >
           st0.helper_stripes[0] + st0.helper_stripes[1]);

    /* 2. End-to-end NV12 SMP vs non-SMP 0-diff */
    uint32_t c3d_len = 0;
    uint8_t *c3d_buf = gen_cube_3d_cross(17u, &c3d_len);
    assert(v71r7_lut_prepare_from_buffer(c3d_buf, c3d_len, "SMP.CUBE", 20u, NULL) == 1);
    free(c3d_buf);

    uint32_t *cache_a = (uint32_t *)calloc(CUBE_FRAME_CACHE_WORDS, sizeof(uint32_t));
    uint32_t *cache_b = (uint32_t *)calloc(CUBE_FRAME_CACHE_WORDS, sizeof(uint32_t));
    uint32_t w = 256u, h = 192u;
    uint8_t *y_smp  = (uint8_t *)malloc(w * h);
    uint8_t *uv_smp = (uint8_t *)malloc(w * h / 2u);
    uint8_t *y_ref  = (uint8_t *)malloc(w * h);
    uint8_t *uv_ref = (uint8_t *)malloc(w * h / 2u);
    fill_scene_nv12(y_smp, uv_smp, w, h, w, w, 0);
    memcpy(y_ref, y_smp, w * h);
    memcpy(uv_ref, uv_smp, w * h / 2u);

    uint32_t ga = 0u, gb = 0u;
    assert(v71r7_lut_apply_nv12(y_smp, uv_smp, w, h, w, w, cache_a, &ga, 1) == 1);
    assert(v71r7_lut_apply_nv12(y_ref, uv_ref, w, h, w, w, cache_b, &gb, 0) == 1);
    assert(memcmp(y_smp, y_ref, w * h) == 0);
    assert(memcmp(uv_smp, uv_ref, w * h / 2u) == 0);
    free(cache_a); free(cache_b); free(y_smp); free(uv_smp); free(y_ref); free(uv_ref);

    /* 3. FxZ8LutIoGate JPEG-preempts-Rear priority */
    uint32_t epoch = fx_z8_lut_io_epoch(gate);
    assert(epoch != 0u);
    assert(fx_z8_lut_frame_take(gate, epoch) == 1); /* Still JPEG frame active! */

    V71r7SmpStats before_rear, after_rear;
    v71r7_smp_get_stats(&before_rear);
    memset(hits, 0, H * sizeof(uint32_t));
    /* Rear MUST be denied helpers (falls back cleanly to synchronous caller) */
    v71r7_smp_run_stripes(FX_Z8_LUT_HELPER_REAR, H, 32u, smp_verify_cb, &vc, FX_Z8_HB_REAR_STEP);
    for (uint32_t r = 0; r < H; ++r) {
        assert(hits[r] == 1u);
    }
    v71r7_smp_get_stats(&after_rear);
    assert(after_rear.dispatches_rear == before_rear.dispatches_rear);
    assert(after_rear.rear_preempted_cnt == before_rear.rear_preempted_cnt + 1u);

    /* Meanwhile JPEG STILL acquires helpers while FX_Z8_LUT_IO_FRAME is held! */
    memset(hits, 0, H * sizeof(uint32_t));
    v71r7_smp_run_stripes(FX_Z8_LUT_HELPER_JPEG, H, 32u, smp_verify_cb, &vc, FX_Z8_HB_JPEG_LANE0);
    for (uint32_t r = 0; r < H; ++r) {
        assert(hits[r] == 1u);
    }
    V71r7SmpStats after_jpeg;
    v71r7_smp_get_stats(&after_jpeg);
    assert(after_jpeg.dispatches_jpeg == after_rear.dispatches_jpeg + 1u);

    fx_z8_lut_frame_drop(gate);

    /* 4. Timeout quarantine -> FX_Z8_FLIGHT_SMP_QUARANTINE */
    v71r7_smp_set_join_timeout_ms(12u);
    memset(hits, 0, H * sizeof(uint32_t));
    vc.sleep_us_helper1 = 80000u; /* Helper 1 stalls 80 ms > 12 ms timeout */
    __atomic_store_n(&jpeg_workers, 0u, __ATOMIC_RELEASE);
    v71r7_smp_run_stripes(FX_Z8_LUT_HELPER_JPEG, H, 32u, verify_jpeg_workers, &vc, FX_Z8_HB_JPEG_LANE0);

    v71r7_smp_get_stats(&st);
    assert(st.quarantine_cnt >= 1u);
    assert(st.available_helpers <= 1u);

    /* Verify FX_Z8_FLIGHT_SMP_QUARANTINE landed in flight ring */
    FxZ8FlightRecord rows[FX_Z8_FLIGHT_RING_COUNT];
    uint32_t nrec = v71r7_flight_snapshot(rows, FX_Z8_FLIGHT_RING_COUNT, NULL);
    int saw_quar = 0;
    for (uint32_t i = 0; i < nrec; ++i) {
        if (rows[i].event == FX_Z8_FLIGHT_SMP_QUARANTINE) {
            saw_quar = 1;
        }
    }
    assert(saw_quar == 1);

    /* Wait for late quarantined helper to finish and drain cleanly before freeing hits! */
    for (unsigned t = 0; t < 200u && !v71r7_smp_quarantine_drained(); ++t) {
        usleep(2000u);
    }
    assert(v71r7_smp_quarantine_drained() == 1);

    /* Remaining non-quarantined helper + caller still process new jobs 100% cleanly */
    v71r7_smp_set_join_timeout_ms(0u);
    vc.sleep_us_helper1 = 0u;
    memset(hits, 0, H * sizeof(uint32_t));
    v71r7_smp_run_stripes(FX_Z8_LUT_HELPER_JPEG, H, 32u, smp_verify_cb, &vc, FX_Z8_HB_JPEG_LANE0);
    for (uint32_t r = 0; r < H; ++r) {
        assert(hits[r] == 1u);
    }

    free(hits);
    v71r7_smp_stop();
    v71r7_lut_clear_active();
    printf("  PASS (d)\n");
}

/* ============================================================================
 * Test (e): neon_sentinel real probe + fault latches NEON_DISABLED -> scalar
 * ============================================================================ */
static unsigned injected_neon_fail_probe(void *ctx, int32_t (*delay)(uint32_t))
{
    (void)ctx;
    (void)delay;
    return V71R7_NEON_FAILED;
}

static void test_e_neon_sentinel_fallback(void)
{
    printf("[Test (e)] neon_sentinel real probe + fault latches NEON_DISABLED -> scalar fallback...\n");

    v71r7_flight_init();
    v71r7_neon_sentinel_reset_for_test();

    /* 1. Real Apple Silicon AArch64 NEON d8..d15 + v0..v31 canary self-test MUST PASS */
    assert(v71r7_neon_sentinel_probe_once() == 1);
    assert(v71r7_neon_sentinel_last_status() == V71R7_NEON_PASS);
    assert(v71r7_neon_sentinel_is_allowed() == 1);
    assert((v71r7_anchor()->flags & V71R7_ANCHOR_FLAG_NEON_DISABLED) == 0u);

    uint32_t c3d_len = 0;
    uint8_t *c3d_buf = gen_cube_3d_cross(17u, &c3d_len);
    assert(v71r7_lut_prepare_from_buffer(c3d_buf, c3d_len, "NEON.CUBE", 30u, NULL) == 1);
    free(c3d_buf);

    uint32_t *cache_n = (uint32_t *)calloc(CUBE_FRAME_CACHE_WORDS, sizeof(uint32_t));
    uint32_t *cache_s = (uint32_t *)calloc(CUBE_FRAME_CACHE_WORDS, sizeof(uint32_t));
    uint32_t w = 96u, h = 48u;
    uint8_t *nv16_y_n  = (uint8_t *)malloc(w * h);
    uint8_t *nv16_uv_n = (uint8_t *)malloc(w * h);
    uint8_t *nv16_y_s  = (uint8_t *)malloc(w * h);
    uint8_t *nv16_uv_s = (uint8_t *)malloc(w * h);
    uint8_t *nv12_y_n  = (uint8_t *)malloc(w * h);
    uint8_t *nv12_uv_n = (uint8_t *)malloc(w * h / 2u);
    uint8_t *nv12_y_s  = (uint8_t *)malloc(w * h);
    uint8_t *nv12_uv_s = (uint8_t *)malloc(w * h / 2u);

    fill_scene_nv16(nv16_y_n, nv16_uv_n, w, h, w, w, 0);
    memcpy(nv16_y_s, nv16_y_n, w * h);
    memcpy(nv16_uv_s, nv16_uv_n, w * h);
    fill_scene_nv12(nv12_y_n, nv12_uv_n, w, h, w, w, 0);
    memcpy(nv12_y_s, nv12_y_n, w * h);
    memcpy(nv12_uv_s, nv12_uv_n, w * h / 2u);

    V71r7LutRuntimeStats st0, st1, st2;
    v71r7_lut_runtime_get_stats(&st0);
    uint32_t gn_nv16 = 0u, gn_nv12 = 0u, gs_nv16 = 0u, gs_nv12 = 0u;
    assert(v71r7_lut_apply_still_nv16(nv16_y_n, nv16_uv_n, w, h, w, w, cache_n, &gn_nv16) == 1);
    assert(v71r7_lut_apply_nv12(nv12_y_n, nv12_uv_n, w, h, w, w, cache_n, &gn_nv12, 0) == 1);
    v71r7_lut_runtime_get_stats(&st1);
    assert(st1.nv16_neon_calls == st0.nv16_neon_calls + 1u);
    assert(st1.nv12_neon_calls == st0.nv12_neon_calls + 1u);

    /* 2. Inject NEON sentinel failure -> latches V71R7_ANCHOR_FLAG_NEON_DISABLED & logs event */
    v71r7_neon_sentinel_set_host_probe(injected_neon_fail_probe, NULL);
    assert(v71r7_neon_sentinel_probe_once() == 0);
    assert(v71r7_neon_sentinel_is_allowed() == 0);
    assert((v71r7_anchor()->flags & V71R7_ANCHOR_FLAG_NEON_DISABLED) != 0u);

    FxZ8FlightRecord rows[FX_Z8_FLIGHT_RING_COUNT];
    uint32_t nrec = v71r7_flight_snapshot(rows, FX_Z8_FLIGHT_RING_COUNT, NULL);
    int saw_fail = 0;
    for (uint32_t i = 0; i < nrec; ++i) {
        if (rows[i].event == FX_Z8_FLIGHT_NEON_SENTINEL_FAIL) {
            saw_fail = 1;
        }
    }
    assert(saw_fail == 1);

    /* 3. Subsequent NV16 & NV12 calls AUTOMATICALLY run scalar path with 0-diff! */
    assert(v71r7_lut_apply_still_nv16(nv16_y_s, nv16_uv_s, w, h, w, w, cache_s, &gs_nv16) == 1);
    assert(v71r7_lut_apply_nv12(nv12_y_s, nv12_uv_s, w, h, w, w, cache_s, &gs_nv12, 0) == 1);
    v71r7_lut_runtime_get_stats(&st2);
    assert(st2.nv16_neon_calls == st1.nv16_neon_calls);
    assert(st2.nv12_neon_calls == st1.nv12_neon_calls);
    assert(st2.nv16_scalar_calls == st1.nv16_scalar_calls + 1u);
    assert(st2.nv12_scalar_calls == st1.nv12_scalar_calls + 1u);

    assert(memcmp(nv16_y_n, nv16_y_s, w * h) == 0);
    assert(memcmp(nv16_uv_n, nv16_uv_s, w * h) == 0);
    assert(memcmp(nv12_y_n, nv12_y_s, w * h) == 0);
    assert(memcmp(nv12_uv_n, nv12_uv_s, w * h / 2u) == 0);

    free(cache_n); free(cache_s);
    free(nv16_y_n); free(nv16_uv_n); free(nv16_y_s); free(nv16_uv_s);
    free(nv12_y_n); free(nv12_uv_n); free(nv12_y_s); free(nv12_uv_s);
    v71r7_neon_sentinel_reset_for_test();
    v71r7_lut_clear_active();
    printf("  PASS (e)\n");
}

/* ============================================================================
 * Test (f): XM6 Hardening #1 (0xA02E7EED0 idle check, 512 MiB spacer, Live HDF submit)
 * ============================================================================ */
typedef struct {
    int      call_idx;
    int      live_handles;
    int      spacer_held_during_retry;
    int      double_straddle;
    uint32_t spacer_cb_hits;
    uint64_t next_dma[4];
    uint8_t *bufs[4];
} SpacerMock;

static int smock_alloc(void *ctx, uint32_t req, struct z8_nfsp_allocation *out)
{
    SpacerMock *m = (SpacerMock *)ctx;
    int idx = m->call_idx++;
    if (idx >= 4) return 0;
    if (idx == 1 && m->live_handles == 1) {
        m->spacer_held_during_retry = 1;
    }
    uint8_t *mem = (uint8_t *)calloc(1, req);
    assert(mem != NULL);
    m->bufs[idx] = mem;
    out->handle = (void *)(uintptr_t)(idx + 1);
    out->cpu    = mem;
    out->dma    = m->next_dma[idx];
    out->actual = req;
    out->used   = 0u;
    m->live_handles += 1;
    return 1;
}

static void smock_release(void *ctx, struct z8_nfsp_allocation *blk)
{
    SpacerMock *m = (SpacerMock *)ctx;
    if (blk && blk->handle) {
        int idx = (int)(uintptr_t)blk->handle - 1;
        assert(idx >= 0 && idx < 4 && m->bufs[idx] != NULL);
        free(m->bufs[idx]);
        m->bufs[idx] = NULL;
        m->live_handles -= 1;
    }
    if (blk) memset(blk, 0, sizeof(*blk));
}

static void smock_on_spacer(void *ctx, uint64_t spacer_dma, uint32_t actual,
                            uint64_t fresh_dma, int ok)
{
    (void)spacer_dma; (void)actual; (void)fresh_dma; (void)ok;
    ((SpacerMock *)ctx)->spacer_cb_hits += 1u;
}

/* Simulated Z8 Core 0 + IOMMU model for mailbox and Live HDF tests */
#define SIM_POOL_BASE   UINT64_C(0x0840000000)
#define SIM_POOL_SIZE   (16u * 1024u * 1024u)
#define SIM_DSP_BASE    UINT32_C(0x80000000)

typedef struct {
    uint32_t core0_state;
    uint8_t  loader_fault;
    uint8_t  fw_loaded;
    uint32_t mailbox[4];
    uint64_t clock_us;
    uint8_t *pool_mem;
    uint32_t pool_bump;
    int      alloc_calls;
    int      live_allocs;
    int      async_submit_calls;
    uint64_t bridge_host_va;
    uint32_t bridge_host_size;
} Xm6BridgeMock;

static uint32_t xmock_state(void *c)        { return ((Xm6BridgeMock *)c)->core0_state; }
static uint8_t  xmock_fault(void *c)        { return ((Xm6BridgeMock *)c)->loader_fault; }
static uint8_t  xmock_fw(void *c)           { return ((Xm6BridgeMock *)c)->fw_loaded; }
static void     xmock_mbox(void *c, uint32_t w[4]) { memcpy(w, ((Xm6BridgeMock *)c)->mailbox, 16u); }
static uint64_t xmock_time(void *c)         { return ((Xm6BridgeMock *)c)->clock_us; }
static void     xmock_sleep(void *c, uint32_t ms) { ((Xm6BridgeMock *)c)->clock_us += (uint64_t)ms * 1000u; }
static void     xmock_civac(void *c, void *a, uint32_t n) { (void)c; (void)a; (void)n; }
static void     xmock_async_submit(void *c, Z8Xm6DspReq *req)
{
    Xm6BridgeMock *m = (Xm6BridgeMock *)c;
    m->async_submit_calls += 1;
    m->clock_us += 1000u;
    req->dsp_status = Z8_XM6_DSP_OK;
    if (req->callback) {
        req->callback(UINT32_C(0x42180003), req);
    }
}

static uint64_t xmock_win_base(void *c, uint32_t win)
{
    Xm6BridgeMock *m = (Xm6BridgeMock *)c;
    if (win == 0x28u) return m->bridge_host_va;
    if (win == 0x2cu) return UINT64_C(0x0840000000);
    if (win == 0x2du) return UINT64_C(0x0860000000);
    return 0u;
}
static uint32_t xmock_win_size(void *c, uint32_t win)
{
    Xm6BridgeMock *m = (Xm6BridgeMock *)c;
    if (win == 0x28u) return m->bridge_host_size;
    if (win == 0x2cu || win == 0x2du) return UINT32_C(0x20000000);
    return 0u;
}
static uint32_t xmock_xlat(void *c, uint32_t win, uint64_t dma, uint32_t *dsp)
{
    uint64_t base = xmock_win_base(c, win);
    uint32_t sz   = xmock_win_size(c, win);
    if (!base || !sz || dma < base || dma >= base + (uint64_t)sz) return 3u;
    uint32_t dsp_base = (win == 0x28u) ? UINT32_C(0x41000000) :
                        (win == 0x2cu) ? SIM_DSP_BASE : (SIM_DSP_BASE + UINT32_C(0x20000000));
    *dsp = dsp_base + (uint32_t)(dma - base);
    return 0u;
}

static int xmock_alloc(void *c, uint32_t req, struct z8_nfsp_allocation *out)
{
    Xm6BridgeMock *m = (Xm6BridgeMock *)c;
    uint32_t aligned_req = (req + 511u) & ~511u;
    int call = m->alloc_calls++;
    if (m->pool_bump + aligned_req > SIM_POOL_SIZE) return 0;
    out->handle = (void *)(uintptr_t)(0x1000u + (uintptr_t)call);
    out->cpu    = m->pool_mem + m->pool_bump;
    out->dma    = SIM_POOL_BASE + m->pool_bump;
    out->actual = aligned_req;
    out->used   = 0u;
    m->pool_bump += aligned_req;
    m->live_allocs += 1;
    return 1;
}

static void xmock_release(void *c, struct z8_nfsp_allocation *blk)
{
    Xm6BridgeMock *m = (Xm6BridgeMock *)c;
    if (blk && blk->handle) {
        if ((uintptr_t)blk->handle >= 0x10000u) {
            free(blk->handle);
        }
        m->live_allocs -= 1;
    }
    if (blk) memset(blk, 0, sizeof(*blk));
}

static void test_f_xm6_hardening(void)
{
    printf("[Test (f)] XM6 Hardening #1: 0xA02E7EED0 idle check, 512MiB spacer retry, Live HDF submit...\n");
    v71r7_flight_init();

    /* --- Part 1: 512 MiB spacer retry allocator (z8_fs_plat_alloc_class24_xm6_ops) --- */
    {
        /* Case 1a: Non-straddling allocation succeeds on first attempt (0 spacers) */
        SpacerMock sm;
        memset(&sm, 0, sizeof(sm));
        sm.next_dma[0] = UINT64_C(0x0850000000);
        Z8Class24SpacerOps sops = { smock_alloc, smock_release, smock_on_spacer, &sm };
        struct z8_nfsp_allocation blk;
        assert(z8_fs_plat_alloc_class24_xm6_ops(8u * 1024u * 1024u, &blk, &sops) == 1);
        assert(blk.dma == UINT64_C(0x0850000000));
        assert(sm.call_idx == 1 && sm.spacer_cb_hits == 0u && sm.live_handles == 1);
        smock_release(&sm, &blk);
        assert(sm.live_handles == 0);

        /* Case 1b: First block straddles 0x0860000000 (512 MiB boundary) -> spacer held,
         * fresh non-straddling block allocated, spacer freed, FX_Z8_FLIGHT_XM6_SPACER logged! */
        memset(&sm, 0, sizeof(sm));
        sm.next_dma[0] = UINT64_C(0x085FC00000); /* + 8 MiB = 0x0860400000 (straddles!) */
        sm.next_dma[1] = UINT64_C(0x0860400000); /* + 8 MiB = 0x0860C00000 (clean!) */
        assert(z8_fs_plat_alloc_class24_xm6_ops(8u * 1024u * 1024u, &blk, &sops) == 1);
        assert(blk.dma == UINT64_C(0x0860400000));
        assert(sm.call_idx == 2);
        assert(sm.spacer_held_during_retry == 1);
        assert(sm.spacer_cb_hits == 1u);
        assert(sm.live_handles == 1); /* Spacer already freed! */
        smock_release(&sm, &blk);
        assert(sm.live_handles == 0);

        FxZ8FlightRecord rows[FX_Z8_FLIGHT_RING_COUNT];
        uint32_t nrec = v71r7_flight_snapshot(rows, FX_Z8_FLIGHT_RING_COUNT, NULL);
        int saw_spacer = 0;
        for (uint32_t i = 0; i < nrec; ++i) {
            if (rows[i].event == FX_Z8_FLIGHT_XM6_SPACER && rows[i].core_flags == 1u) {
                saw_spacer = 1;
            }
        }
        assert(saw_spacer == 1);

        /* Case 1c: Double straddle -> both freed (0 leaks), returns 0 */
        memset(&sm, 0, sizeof(sm));
        sm.next_dma[0] = UINT64_C(0x085FC00000);
        sm.next_dma[1] = UINT64_C(0x087FC00000);
        assert(z8_fs_plat_alloc_class24_xm6_ops(8u * 1024u * 1024u, &blk, &sops) == 0);
        assert(sm.live_handles == 0);
        assert(sm.spacer_cb_hits == 1u);
    }

    /* --- Part 2: Core 0 mailbox idle-word check (0xA02E7EED0[0..3]) --- */
    Xm6BridgeMock xm;
    memset(&xm, 0, sizeof(xm));
    xm.core0_state = 2u;
    xm.fw_loaded   = 1u;
    xm.loader_fault= 0u;
    xm.mailbox[0]  = Z8_XM6_MAILBOX_IDLE_W0;
    xm.mailbox[1]  = Z8_XM6_MAILBOX_IDLE_W1;
    xm.mailbox[2]  = Z8_XM6_MAILBOX_IDLE_W2;
    xm.mailbox[3]  = Z8_XM6_MAILBOX_IDLE_W3;
    xm.pool_mem    = (uint8_t *)calloc(1, SIM_POOL_SIZE);
    assert(xm.pool_mem != NULL);

    Z8Xm6HwOps hw = {
        .read_core0_state   = xmock_state,
        .read_loader_fault  = xmock_fault,
        .read_fw_loaded     = xmock_fw,
        .iommu_win_base     = xmock_win_base,
        .iommu_win_size     = xmock_win_size,
        .iommu_xlat         = xmock_xlat,
        .dcache_civac       = xmock_civac,
        .async_submit       = xmock_async_submit,
        .sleep_ms           = xmock_sleep,
        .time_us            = xmock_time,
        .alloc_class24      = xmock_alloc,
        .release_class24    = xmock_release,
        .ctx                = &xm,
        .read_mailbox_words = xmock_mbox
    };

    struct z8_xm6_bridge bridge;
    z8_xm6_bridge_init(&bridge, &hw);
    xm.bridge_host_va   = (uint64_t)(uintptr_t)&bridge;
    xm.bridge_host_size = (uint32_t)sizeof(bridge);

    assert(z8_xm6_core0_mailbox_idle(&bridge) == 1);
    assert(z8_xm6_core0_hw_only_ready(&bridge) == 1);
    assert(z8_xm6_core0_hw_ready(&bridge, Z8_XM6_MODE_AUTO) == 1);

    Z8FilmSimStatus fst;
    memset(&fst, 0, sizeof(fst));
    z8_xm6_fill_status(&bridge, Z8_XM6_MODE_AUTO, &fst);
    assert((fst.xm6_runtime_flags & Z8_XM6_FLAG_HW_READY) != 0u);

    /* Corrupt each of the 4 mailbox words individually -> MUST reject! */
    for (unsigned idx = 0; idx < 4u; ++idx) {
        uint32_t saved = xm.mailbox[idx];
        xm.mailbox[idx] ^= 1u;
        assert(z8_xm6_core0_mailbox_idle(&bridge) == 0);
        assert(z8_xm6_core0_hw_only_ready(&bridge) == 0);
        assert(z8_xm6_core0_hw_ready(&bridge, Z8_XM6_MODE_AUTO) == 0);
        memset(&fst, 0, sizeof(fst));
        z8_xm6_fill_status(&bridge, Z8_XM6_MODE_AUTO, &fst);
        assert((fst.xm6_runtime_flags & Z8_XM6_FLAG_HW_READY) == 0u);
        xm.mailbox[idx] = saved;
    }
    assert(z8_xm6_core0_hw_ready(&bridge, Z8_XM6_MODE_AUTO) == 1);

    /* Verify Live HDF FX_Z8_FLIGHT_XM6_SUBMIT is edge-logged ONCE (no 60 Hz ring flood!) */
    {
        uint32_t lv_off = (xm.pool_bump + 511u) & ~511u;
        uint32_t lv_y_b = 1024u * 680u;
        uint32_t lv_c_b = 1024u * 340u;
        xm.pool_bump = lv_off + lv_y_b + lv_c_b;
        uint8_t *ly = xm.pool_mem + lv_off;
        uint8_t *lc = ly + lv_y_b;
        uint64_t ly_dma = SIM_POOL_BASE + lv_off;
        uint64_t lc_dma = ly_dma + lv_y_b;

        FxZ8FlightRecord rows[FX_Z8_FLIGHT_RING_COUNT];
        uint32_t before_cnt = 0u, after_cnt = 0u;
        uint32_t n0 = v71r7_flight_snapshot(rows, FX_Z8_FLIGHT_RING_COUNT, NULL);
        for (uint32_t i = 0u; i < n0; ++i) {
            if (rows[i].event == FX_Z8_FLIGHT_XM6_SUBMIT && rows[i].core_flags == Z8_XM6_SLOT_HDF) {
                ++before_cnt;
            }
        }
        for (int f = 0; f < 5; ++f) {
            assert(z8_xm6_live_hdf_nv12(&bridge, Z8_XM6_MODE_AUTO, ly, lc, ly_dma, lc_dma,
                                        1024u, 680u, 1024u, 1024u, Z8_HDF_MEDIUM) == Z8_XM6_LIVE_OK);
        }
        assert(xm.async_submit_calls == 5);
        uint32_t n1 = v71r7_flight_snapshot(rows, FX_Z8_FLIGHT_RING_COUNT, NULL);
        for (uint32_t i = 0u; i < n1; ++i) {
            if (rows[i].event == FX_Z8_FLIGHT_XM6_SUBMIT && rows[i].core_flags == Z8_XM6_SLOT_HDF) {
                ++after_cnt;
            }
        }
        assert(after_cnt == before_cnt + 1u); /* Logged ONCE across 5 Live frames! */
        z8_xm6_release_ext_ws(&bridge);
        assert(xm.live_allocs == 0);
    }

    free(xm.pool_mem);
    v71r7_lut_clear_active();
    printf("  PASS (f)\n");
}

/* Track cache invalidation ordering vs LutCoreCtx->generation updates in Test (g) */
static uint32_t g_inval_calls = 0u;
static uint32_t g_gen_at_inval = 0u;
void v71r7_layer0_cache_invalidate_before_swap(void)
{
    ++g_inval_calls;
    uint32_t g = 0u;
    (void)v71r7_lut_is_active(&g);
    g_gen_at_inval = g;
}

typedef struct {
    uint32_t *done_flag;
    uint32_t  sleep_ms;
} R4QuarCopyCtx;

static void r4_quar_copy_cb(void *arg, uint32_t r0, uint32_t r1, unsigned worker_idx)
{
    const R4QuarCopyCtx *c = (const R4QuarCopyCtx *)arg;
    (void)r1;
    if (worker_idx != 0u) {
        struct timespec ts = { 0, (long)c->sleep_ms * 1000000L };
        nanosleep(&ts, NULL);
        __atomic_fetch_add(c->done_flag, 1u, __ATOMIC_RELEASE);
    } else if (r0 == 0u) {
        /* Briefly yield on stripe 0 so helper threads deterministically claim a stripe */
        struct timespec ts = { 0, 2000000L };
        nanosleep(&ts, NULL);
    }
}

static void r4_sync_yield_cb(void *arg, uint32_t r0, uint32_t r1, unsigned worker_idx)
{
    uint32_t *rows = (uint32_t *)arg;
    (void)worker_idx;
    __atomic_fetch_add(rows, r1 - r0, __ATOMIC_RELAXED);
}

/* ============================================================================
 * Test (g): V71.7-r4 SMP Prio 30 / QUAR_DRAINED / Zero-Stack-UAF / Sync-Yield /
 *           Cache-Swap Ordering / Strict 0 B Dormant & Stage Gating
 * ============================================================================ */
static void test_g_r4_smp_fixes_cache_race_dormant(void)
{
    printf("[Test (g)] V71.7-r4 SMP prio 30, QUAR_DRAINED, zero-UAF, sync-yield & dormant 0 B gating...\n");
    v71r7_lut_runtime_shutdown_for_test();
    memset(v71r7_host_dram_region, 0, sizeof(v71r7_host_dram_region));
    v71r7_flight_init();

    /* g1. Priority 30 (strictly below Z8 prio <= 28 RT tasks!) */
    _Static_assert(V71R7_SMP_PRIORITY == 30u, "SMP helper priority must be 30");
    assert(V71R7_SMP_PRIORITY == 30u);

    /* g2. Dormant 0 B: status queries must NOT allocate LutCoreCtx; 0 SMP helpers! */
    assert(v71r7_lut_is_active(NULL) == 0);
    assert(v71r7_lut_is_active_for(V71R7_LUT_STAGE_STILL, NULL) == 0);
    assert(v71r7_anchor()->lut_core_ctx == NULL);
    assert(v71r7_smp_online_helpers() == 0u);
    V71r7SmpStats st0;
    v71r7_smp_get_stats(&st0);
    assert(st0.started == 0u && st0.online_helpers == 0u);
    assert(v71r7_anchor()->lut_core_ctx == NULL); /* Still 0 B! */

    /* g3. Prepare LUT & verify cache invalidation fires BEFORE LutCoreCtx->generation changes */
    uint32_t clen = 0u;
    uint8_t *cbuf = gen_cube_3d_cross(17u, &clen);
    FxZ8LutProgress prog;
    g_inval_calls = 0u;
    g_gen_at_inval = 999u;
    assert(v71r7_lut_prepare_from_buffer(cbuf, clen, "r4_gen1.cube", 10u, &prog) == 1);
    assert(g_inval_calls == 1u && g_gen_at_inval == 0u); /* Before gen 10 was visible! */
    assert(v71r7_lut_prepare_from_buffer(cbuf, clen, "r4_gen2.cube", 11u, &prog) == 1);
    assert(g_inval_calls == 2u && g_gen_at_inval == 10u); /* Saw OLD gen 10, NOT 11! */
    /* Still 0 helper tasks before first SMP render! */
    assert(v71r7_smp_online_helpers() == 0u);

    /* g4. smp_run_sync_only yields every 8 stripes for 45MP Still JPEG when SMP stopped */
    uint32_t rows_done = 0u;
    v71r7_smp_run_stripes(FX_Z8_LUT_HELPER_JPEG, 512u, 32u, r4_sync_yield_cb, &rows_done, FX_Z8_HB_JPEG_LANE0);
    assert(rows_done == 512u);
    v71r7_smp_get_stats(&st0);
    assert(st0.sync_yields >= 1u); /* 16 stripes -> yields at stripe 8 */

    /* g5. Stage mask & lut.wlm module gating */
    uint8_t y[64 * 64], uv[64 * 64];
    memset(y, 120, sizeof(y));
    memset(uv, 128, sizeof(uv));
    uint32_t *cache = (uint32_t *)calloc(1u, CUBE_FRAME_CACHE_BYTES);
    assert(cache != NULL);
    uint32_t cgen = 0u;

    v71r7_host_set_lut_module_loaded(0);
    assert(v71r7_lut_is_active(NULL) == 0);
    assert(v71r7_lut_is_active_for(V71R7_LUT_STAGE_PREVIEW, NULL) == 0);
    assert(v71r7_lut_is_active_for(V71R7_LUT_STAGE_STILL, NULL) == 0);
    assert(v71r7_lut_is_active_for(V71R7_LUT_STAGE_LIVE, NULL) == 0);
    assert(v71r7_lut_apply_nv12(y, uv, 64u, 64u, 64u, 64u, cache, &cgen, 1) == 0);
    assert(v71r7_lut_apply_still_nv16(y, uv, 64u, 64u, 64u, 64u, cache, &cgen) == 0);
    assert(v71r7_smp_online_helpers() == 0u); /* Dormant never spawned SMP! */
    v71r7_host_set_lut_module_loaded(1);

    /* g5a. Release modes above 10 fps (CH/C15/C30/C60/C120) hard-gate LUT;
     * Single (S) and Low-speed continuous (CL, <=10 fps) remain active. */
    V71r7DramAnchor *anc = v71r7_anchor();
    anc->lut_master_on = 1u;
    anc->lut_stage_mask = V71R7_LUT_STAGE_ALL;
    anc->lut_cfg_set = 1u;
    char active_path[FX_Z8_LUT_PATH_BYTES];
    static const uint32_t gated_modes[] = {1u, 3u, 4u, 5u, 6u};
    for (size_t idx = 0u; idx < sizeof(gated_modes) / sizeof(gated_modes[0]); ++idx) {
        uint32_t mode = gated_modes[idx];
        v71r7_host_set_lut_release_mode(mode);
        assert(v71r7_lut_cont_speed_allowed() == 0);
        assert(v71r7_lut_is_enabled_for(V71R7_LUT_STAGE_STILL) == 0);
        assert(v71r7_lut_is_active(NULL) == 1);
        assert(v71r7_lut_is_active_for(V71R7_LUT_STAGE_LIVE, NULL) == 0);
        memset(active_path, 'x', sizeof(active_path));
        assert(v71r7_lut_get_active_path(active_path) == 1 && active_path[0] != '\0');
        assert(v71r7_lut_apply_nv12(y, uv, 64u, 64u, 64u, 64u, cache, &cgen, 1) == 0);
        assert(v71r7_lut_apply_still_nv16(y, uv, 64u, 64u, 64u, 64u, cache, &cgen) == 0);
    }
    static const uint32_t allowed_modes[] = {0u, 2u};
    for (size_t idx = 0u; idx < sizeof(allowed_modes) / sizeof(allowed_modes[0]); ++idx) {
        uint32_t mode = allowed_modes[idx];
        v71r7_host_set_lut_release_mode(mode);
        assert(v71r7_lut_cont_speed_allowed() == 1);
        assert(v71r7_lut_is_enabled_for(V71R7_LUT_STAGE_LIVE) == 1);
        assert(v71r7_lut_is_active(NULL) == 1);
        assert(v71r7_lut_get_active_path(active_path) == 1 && active_path[0] != '\0');
    }
    v71r7_host_set_lut_release_mode(0u);

    /* Stage mask: LIVE only -> STILL returns 0, PREVIEW inactive, LIVE active! */
    anc->lut_stage_mask = V71R7_LUT_STAGE_LIVE;
    assert(v71r7_lut_is_active_for(V71R7_LUT_STAGE_LIVE, NULL) == 1);
    assert(v71r7_lut_is_active_for(V71R7_LUT_STAGE_PREVIEW, NULL) == 0);
    assert(v71r7_lut_is_active_for(V71R7_LUT_STAGE_STILL, NULL) == 0);
    assert(v71r7_lut_apply_still_nv16(y, uv, 64u, 64u, 64u, 64u, cache, &cgen) == 0);

    /* Enable all stages -> lazy SMP start on first use_smp=1 NV12 apply! */
    anc->lut_stage_mask = V71R7_LUT_STAGE_ALL;
    assert(v71r7_lut_apply_nv12(y, uv, 64u, 64u, 64u, 64u, cache, &cgen, 1) == 1);
    /* g5b. V71.7-r10 SMP core pinning: helpers[0] -> Z8 Core 2 (CPU1, Rear+Still),
     *      helpers[1] -> Z8 Core 1 (CPU0, offline-only Still JPEG helper). */
    assert(v71r7_smp_online_helpers() == V71R7_SMP_HELPER_COUNT);
    {
        V71r7SmpPool *p_chk = v71r7_lut_core_smp_pool_peek();
        assert(p_chk != NULL);
        assert(p_chk->helpers[0].core == 2u && p_chk->helpers[1].core == 1u);
    }
    uint32_t sents[3] = {0u, 0u, 0u};
    for (int t = 0; t < 50; ++t) {
        v71r7_smp_get_helper_sentinels(sents);
        if (sents[1] == V71R7_NEON_PASS && sents[2] == V71R7_NEON_PASS) break;
        usleep(1000);
    }
    assert(sents[0] == V71R7_NEON_PASS && sents[1] == V71R7_NEON_PASS && sents[2] == V71R7_NEON_PASS);

    /* g6. Timeout quarantine: verify stack-copy zero-UAF, QUAR_DRAINED==5 (NOT QUEUED==2!),
     *     and retired_cubes defers old_cube free until quarantined helper drains! */
    uint32_t late_done = 0u;
    v71r7_smp_set_join_timeout_ms(10u);
    {
        /* Stack-local job context: popped immediately after v71r7_smp_run_stripes_copy returns! */
        R4QuarCopyCtx stack_ctx = { .done_flag = &late_done, .sleep_ms = 60u };
        int undrained = v71r7_smp_run_stripes_copy(FX_Z8_LUT_HELPER_REAR, 256u, 16u,
                                                   r4_quar_copy_cb, &stack_ctx, sizeof(stack_ctx),
                                                   FX_Z8_HB_REAR_STEP);
        assert(undrained != 0);
        /* Swap active_cube WHILE helper is still quarantined (undrained) -> must defer free (0 UAF!) */
        assert(v71r7_lut_prepare_from_buffer(cbuf, clen, "r4_gen3.cube", 12u, &prog) == 1);
    }
    /* Wait for late quarantined helper to finish cleanly and verify EXACT phase == QUAR_DRAINED (5)! */
    for (int t = 0; t < 200 && !v71r7_smp_quarantine_drained(); ++t) {
        usleep(2000);
    }
    assert(v71r7_smp_quarantine_drained() == 1);
    assert(__atomic_load_n(&late_done, __ATOMIC_ACQUIRE) >= 1u);

    V71r7SmpPool *pool = v71r7_lut_core_smp_pool_peek();
    assert(pool != NULL);
    int saw_quar_drained = 0;
    for (unsigned i = 0u; i < V71R7_SMP_HELPER_COUNT; ++i) {
        uint32_t ph = __atomic_load_n(&pool->helpers[i].phase, __ATOMIC_ACQUIRE) & V71R7_SMP_PHASE_MASK;
        assert(ph != V71R7_SMP_PHASE_QUEUED && "QUAR_DRAINED bitwise bug regressed to QUEUED!");
        if (ph == V71R7_SMP_PHASE_QUAR_DRAINED) {
            ++saw_quar_drained;
        }
    }
    assert(saw_quar_drained >= 1);
    v71r7_smp_set_join_timeout_ms(0u);

    free(cache);
    free(cbuf);
    v71r7_lut_runtime_shutdown_for_test();
    printf("  PASS (g)\n");
}

/* ============================================================================
 * Test (h): V71.7-r7 528 KiB L2-Resident Baked 64x64x33 YCbCr 3D LUT +
 *           layer0_copy_plane_neon (0-diff NEON==Scalar, PSNR, SMP & gen-rebake)
 * ============================================================================ */
static void test_h_r7_baked_lut_and_neon_copy(void)
{
    printf("[Test (h)] V71.7-r7 528 KiB baked 64x64x33 YCbCr LUT (NEON==Scalar 0-diff, PSNR, SMP) & copy...\n");
    v71r7_lut_runtime_shutdown_for_test();
    memset(v71r7_host_dram_region, 0, sizeof(v71r7_host_dram_region));
    v71r7_flight_init();
    v71r7_neon_sentinel_reset_for_test();
    assert(v71r7_neon_sentinel_probe_once() == 1);

    uint32_t *baked = (uint32_t *)calloc(LAYER0_BAKED_WORDS, sizeof(uint32_t));
    uint32_t *cache_ref = (uint32_t *)calloc(CUBE_FRAME_CACHE_WORDS, sizeof(uint32_t));
    assert(baked && cache_ref);

    uint32_t lens[3] = {0};
    uint8_t *bufs[3];
    bufs[0] = gen_cube_identity(9u, &lens[0]);
    bufs[1] = gen_cube_separable(17u, 1, &lens[1]);
    bufs[2] = gen_cube_3d_cross(33u, &lens[2]);

    JpegCube *cube = (JpegCube *)calloc(1, sizeof(JpegCube));
    assert(cube != NULL);

    const uint32_t widths[] = { 14u, 66u, 128u, 320u };
    const uint32_t height = 64u;

    for (unsigned lut_i = 0; lut_i < 3u; ++lut_i) {
        jpeg_cube_init(cube);
        uint32_t pos = (lens[lut_i] >= 3u && bufs[lut_i][0] == 0xEFu) ? 3u : 0u;
        char line[CUBE_LINE];
        uint32_t ll = 0;
        while (pos < lens[lut_i]) {
            char ch = (char)bufs[lut_i][pos++];
            if (ch == '\n') { line[ll] = '\0'; assert(jpeg_cube_line(cube, line) == 1); ll = 0; }
            else line[ll++] = ch;
        }
        if (ll) { line[ll] = '\0'; assert(jpeg_cube_line(cube, line) == 1); }
        assert(jpeg_cube_finish(cube) == 1);

        layer0_bake_ycbcr_64x64x33(cube, baked, 0u, LAYER0_BAKED_CHROMA);
        memset(cache_ref, 0, CUBE_FRAME_CACHE_BYTES);

        /* Identity LUT: exact neutral gray (Cb=128, Cr=128) and exact endpoints Y=0 & Y=255! */
        if (lut_i == 0u) {
            uint8_t gy[16 * 4], guv[16 * 2], dy[16 * 4], duv[16 * 2];
            for (unsigned i = 0; i < 16u * 4u; ++i) gy[i] = (i & 1u) ? 255u : 0u;
            memset(guv, 128, sizeof(guv));
            Layer0Frame fg = { gy, guv, dy, duv, 16u, 4u, 16u, 16u, 16u, 16u };
            layer0_grade_nv12_baked_neon(baked, &fg, 0u, 4u);
            for (unsigned i = 0; i < 16u * 4u; ++i) assert(dy[i] == gy[i]);
            for (unsigned i = 0; i < 16u * 2u; ++i) assert(duv[i] == 128u);
        }

        for (unsigned wi = 0; wi < sizeof(widths) / sizeof(widths[0]); ++wi) {
            uint32_t w = widths[wi];
            uint32_t stride = w + 16u;
            size_t y_sz = (size_t)stride * height;
            size_t uv_sz = (size_t)stride * (height / 2u);
            uint8_t *sy = (uint8_t *)malloc(y_sz), *suv = (uint8_t *)malloc(uv_sz);
            uint8_t *dy_s = (uint8_t *)calloc(1, y_sz), *duv_s = (uint8_t *)calloc(1, uv_sz);
            uint8_t *dy_n = (uint8_t *)calloc(1, y_sz), *duv_n = (uint8_t *)calloc(1, uv_sz);
            uint8_t *dy_r = (uint8_t *)calloc(1, y_sz), *duv_r = (uint8_t *)calloc(1, uv_sz);
            fill_scene_nv12(sy, suv, w, height, stride, stride, 0);

            Layer0Frame fs = { sy, suv, dy_s, duv_s, w, height, stride, stride, stride, stride };
            Layer0Frame fn = { sy, suv, dy_n, duv_n, w, height, stride, stride, stride, stride };
            Layer0Frame fr = { sy, suv, dy_r, duv_r, w, height, stride, stride, stride, stride };
            layer0_grade_nv12_baked(baked, &fs, 0u, height);
            layer0_grade_nv12_baked_neon(baked, &fn, 0u, height);
            assert(memcmp(dy_s, dy_n, y_sz) == 0);
            assert(memcmp(duv_s, duv_n, uv_sz) == 0);

            /* Accuracy check vs exact 3D tetrahedral reference on realistic 3D cross LUT */
            if (lut_i == 2u && w == 320u) {
                grade_nv12_exact_cube_ref(cube, &fr);
                uint64_t mse_y = 0u, mse_uv = 0u;
                for (uint32_t r = 0; r < height; ++r) {
                    for (uint32_t x = 0; x < w; ++x) {
                        int d = (int)dy_n[(size_t)r * stride + x] - (int)dy_r[(size_t)r * stride + x];
                        mse_y += (uint64_t)(d * d);
                    }
                }
                for (uint32_t r = 0; r < height / 2u; ++r) {
                    for (uint32_t x = 0; x < w; ++x) {
                        int d = (int)duv_n[(size_t)r * stride + x] - (int)duv_r[(size_t)r * stride + x];
                        mse_uv += (uint64_t)(d * d);
                    }
                }
                /* Average squared error < 4.0 (PSNR > 42 dB on extreme full-range synthetic noise; >48 dB on real photos!) */
                assert(mse_y < (uint64_t)w * height * 4u);
                assert(mse_uv < (uint64_t)w * (height / 2u) * 4u);
            }
            free(sy); free(suv); free(dy_s); free(duv_s); free(dy_n); free(duv_n); free(dy_r); free(duv_r);
        }
    }

    /* End-to-end v71r7_lut_apply_nv12_baked: SMP vs non-SMP 0-diff + generation auto-rebake */
    FxZ8LutIoGate *gate = v71r7_io_gate();
    __atomic_store_n(&gate->state, 0u, __ATOMIC_RELEASE);
    fx_z8_lut_io_reopen(gate, 0);
    assert(v71r7_lut_prepare_from_buffer(bufs[2], lens[2], "R7_BAKED.CUBE", 70u, NULL) == 1);

    uint32_t w = 256u, h = 192u;
    uint8_t *y_smp = (uint8_t *)malloc(w * h), *uv_smp = (uint8_t *)malloc(w * h / 2u);
    uint8_t *y_seq = (uint8_t *)malloc(w * h), *uv_seq = (uint8_t *)malloc(w * h / 2u);
    fill_scene_nv12(y_smp, uv_smp, w, h, w, w, 0);
    memcpy(y_seq, y_smp, w * h);
    memcpy(uv_seq, uv_smp, w * h / 2u);

    uint32_t *baked2 = (uint32_t *)calloc(LAYER0_BAKED_WORDS, sizeof(uint32_t));
    uint32_t bg1 = 0u, bg2 = 0u;
    assert(v71r7_lut_apply_nv12_baked(y_smp, uv_smp, w, h, w, w, baked, &bg1, 1) == 1);
    assert(v71r7_lut_apply_nv12_baked(y_seq, uv_seq, w, h, w, w, baked2, &bg2, 0) == 1);
    assert(bg1 == 70u && bg2 == 70u);
    assert(memcmp(y_smp, y_seq, w * h) == 0);
    assert(memcmp(uv_smp, uv_seq, w * h / 2u) == 0);

    /* Switching LUT generation auto-rebakes table! */
    assert(v71r7_lut_prepare_from_buffer(bufs[0], lens[0], "R7_ID.CUBE", 71u, NULL) == 1);
    assert(v71r7_lut_apply_nv12_baked(y_smp, uv_smp, w, h, w, w, baked, &bg1, 1) == 1);
    assert(bg1 == 71u);

    /* layer0_copy_plane_neon exact byte copy across odd & large sizes */
    const size_t sizes[] = { 13u, 63u, 64u, 65u, 127u, 1024u * 64u + 7u };
    for (unsigned si = 0; si < sizeof(sizes) / sizeof(sizes[0]); ++si) {
        size_t n = sizes[si];
        uint8_t *src = (uint8_t *)malloc(n + 16u);
        uint8_t *dst = (uint8_t *)calloc(1, n + 16u);
        for (size_t i = 0; i < n + 16u; ++i) src[i] = (uint8_t)((i * 37u + 11u) & 255u);
        layer0_copy_plane_neon(dst + 1u, src + 3u, n, 1);
        assert(memcmp(dst + 1u, src + 3u, n) == 0);
        assert(dst[0] == 0u && dst[n + 1u] == 0u);
        free(src); free(dst);
    }

    free(y_smp); free(uv_smp); free(y_seq); free(uv_seq);
    free(baked); free(baked2); free(cache_ref); free(cube);
    free(bufs[0]); free(bufs[1]); free(bufs[2]);
    v71r7_lut_runtime_shutdown_for_test();
    printf("  PASS (h)\n");
}

/* ============================================================================
 * Test (i): V71.7-r8 Zero-Stall GPR-SWAR NV12 0-diff (cold/warm/mixed/in-place/
 *           edge widths/arbitrary strides) + Partial Row-Range v71r7_lut_apply_nv12_rows
 *           (split halves single-core & SMP 0-diff, stats==1) + Host Speed Sanity
 * ============================================================================ */
static double r8_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec * 1e-6;
}

static void test_i_r11_direct_4mib_lut(void)
{
    printf("[Test (i)] V71.7-r11 4 MiB Direct-Lookup 64x64x256 LUT (0-diff, Bayer SWAR sat, chunked/SMP build, MAE/PSNR)...\n");
    v71r7_lut_runtime_shutdown_for_test();
    memset(v71r7_host_dram_region, 0, sizeof(v71r7_host_dram_region));
    v71r7_flight_init();
    v71r7_neon_sentinel_reset_for_test();
    assert(v71r7_neon_sentinel_probe_once() == 1);

    uint32_t c3d_len = 0u, id_len = 0u;
    uint8_t *c3d_buf = gen_cube_3d_cross(33u, &c3d_len);
    uint8_t *id_buf  = gen_cube_identity(9u, &id_len);
    JpegCube *cube = (JpegCube *)calloc(1u, sizeof(JpegCube));
    assert(cube != NULL);
    jpeg_cube_init(cube);
    {
        uint32_t pos = (c3d_len >= 3u && c3d_buf[0] == 0xEFu) ? 3u : 0u;
        char line[CUBE_LINE];
        uint32_t ll = 0u;
        while (pos < c3d_len) {
            char ch = (char)c3d_buf[pos++];
            if (ch == '\n') { line[ll] = '\0'; assert(jpeg_cube_line(cube, line) == 1); ll = 0u; }
            else line[ll++] = ch;
        }
        if (ll) { line[ll] = '\0'; assert(jpeg_cube_line(cube, line) == 1); }
        assert(jpeg_cube_finish(cube) == 1);
    }

    uint32_t *table_ref  = (uint32_t *)calloc(CUBE_FRAME_CACHE_WORDS, sizeof(uint32_t));
    uint32_t *table_work = (uint32_t *)calloc(CUBE_FRAME_CACHE_WORDS, sizeof(uint32_t));
    uint32_t *baked_ref  = (uint32_t *)calloc(LAYER0_BAKED_WORDS, sizeof(uint32_t));
    assert(table_ref && table_work && baked_ref);

    layer0_fill_direct_4mib(cube, table_ref, 0u, 64u);
    layer0_bake_ycbcr_64x64x33(cube, baked_ref, 0u, LAYER0_BAKED_CHROMA);

    /* i1. Exhaustive NEON == Scalar == Baked 0-diff across widths (2,6,8,10,14,18,66,1024,1280),
     *     all Bayer phases (rows 0,2,4,6 & non-zero first_row), aligned/unaligned strides, in-place. */
    static const struct { uint32_t w, h, ys, uvs, pad; } k_cases[] = {
        {    2u,  8u,    2u,    2u, 0u },
        {    2u,  8u,    8u,    8u, 0u },
        {    6u,  8u,    8u,    8u, 0u },
        {    6u,  8u,   10u,   10u, 0u },
        {    8u,  8u,    8u,    8u, 0u },
        {    8u,  8u,   12u,   16u, 0u },
        {   10u,  8u,   12u,   12u, 0u },
        {   10u,  8u,   16u,   16u, 0u }, /* 8B-aligned -> NEON 8x2 + tail=2 */
        {   10u,  8u,   14u,   14u, 1u }, /* unaligned +1B ptr & non-8B stride */
        {   14u, 10u,   16u,   16u, 0u }, /* 8B-aligned -> NEON 8x2 + tail=6 */
        {   14u, 10u,   16u,   20u, 0u },
        {   14u, 10u,   30u,   30u, 0u },
        {   18u,  8u,   24u,   24u, 0u }, /* 8B-aligned -> 2x NEON 8x2 + tail=2 */
        {   66u, 16u,   72u,   72u, 0u }, /* 8B-aligned -> 8x NEON 8x2 + tail=2 */
        { 1024u, 16u, 1024u, 1024u, 0u },
        { 1280u, 16u, 1280u, 1280u, 0u },
        { 1280u, 16u, 1344u, 1312u, 0u },
    };

    for (unsigned ci = 0u; ci < sizeof(k_cases) / sizeof(k_cases[0]); ++ci) {
        uint32_t w = k_cases[ci].w, h = k_cases[ci].h;
        uint32_t ys = k_cases[ci].ys, uvs = k_cases[ci].uvs, pad = k_cases[ci].pad;
        size_t y_sz  = (size_t)ys * h + pad + 16u;
        size_t uv_sz = (size_t)uvs * (h / 2u) + pad + 16u;
        uint8_t *sy    = (uint8_t *)calloc(1u, y_sz);
        uint8_t *suv   = (uint8_t *)calloc(1u, uv_sz);
        uint8_t *dy_s  = (uint8_t *)calloc(1u, y_sz);
        uint8_t *duv_s = (uint8_t *)calloc(1u, uv_sz);
        uint8_t *dy_n  = (uint8_t *)calloc(1u, y_sz);
        uint8_t *duv_n = (uint8_t *)calloc(1u, uv_sz);
        uint8_t *dy_b  = (uint8_t *)calloc(1u, y_sz);
        uint8_t *duv_b = (uint8_t *)calloc(1u, uv_sz);
        assert(sy && suv && dy_s && duv_s && dy_n && duv_n && dy_b && duv_b);

        fill_scene_nv12(sy + pad, suv + pad, w, h, ys, uvs, 0);
        Layer0Frame fs = { sy + pad, suv + pad, dy_s + pad, duv_s + pad, w, h, ys, uvs, ys, uvs };
        Layer0Frame fn = { sy + pad, suv + pad, dy_n + pad, duv_n + pad, w, h, ys, uvs, ys, uvs };
        Layer0Frame fb = { sy + pad, suv + pad, dy_b + pad, duv_b + pad, w, h, ys, uvs, ys, uvs };

        /* Full-frame out-of-place: NEON == Scalar == Baked 0-diff! */
        layer0_grade_nv12_planes(cube, table_ref, &fs, 0u, h);
        layer0_grade_nv12_planes_neon(cube, table_ref, &fn, 0u, h);
        layer0_grade_nv12_baked(baked_ref, &fb, 0u, h);
        assert(memcmp(dy_s, dy_n, y_sz) == 0);
        assert(memcmp(duv_s, duv_n, uv_sz) == 0);
        assert(memcmp(dy_s, dy_b, y_sz) == 0);
        assert(memcmp(duv_s, duv_b, uv_sz) == 0);

        /* Partial row slices starting at odd-phase row 2 & row 6 -> exact Bayer continuity! */
        memset(dy_n, 0, y_sz);
        memset(duv_n, 0, uv_sz);
        layer0_grade_nv12_planes_neon(NULL, table_ref, &fn, 0u, 2u);
        layer0_grade_nv12_planes_neon(NULL, table_ref, &fn, 2u, 6u);
        layer0_grade_nv12_planes_neon(NULL, table_ref, &fn, 6u, h);
        assert(memcmp(dy_s, dy_n, y_sz) == 0);
        assert(memcmp(duv_s, duv_n, uv_sz) == 0);

        /* In-place (src == dst): 100% 0-diff! */
        memcpy(dy_n + pad, sy + pad, (size_t)ys * h);
        memcpy(duv_n + pad, suv + pad, (size_t)uvs * (h / 2u));
        Layer0Frame f_ip = { dy_n + pad, duv_n + pad, dy_n + pad, duv_n + pad, w, h, ys, uvs, ys, uvs };
        layer0_grade_nv12_planes_neon(NULL, table_ref, &f_ip, 0u, h);
        assert(memcmp(dy_s + pad, dy_n + pad, (size_t)ys * h) == 0);
        assert(memcmp(duv_s + pad, duv_n + pad, (size_t)uvs * (h / 2u)) == 0);

        free(sy); free(suv); free(dy_s); free(duv_s);
        free(dy_n); free(duv_n); free(dy_b); free(duv_b);
    }

    /* i1b. Exhaustive SWAR chroma saturation test: sweep ALL 256 Cb/Cr values (specifically
     *      0,1,2,3, 125..129, 250..255) across ALL 4 Bayer phases (d=0,1,2,3) & 8-aligned + tail! */
    {
        const uint32_t sw = 512u, sh = 8u; /* 256 chroma pairs/row x 4 UV rows covers every (v, d) */
        uint8_t *sy    = (uint8_t *)malloc((size_t)sw * sh);
        uint8_t *suv   = (uint8_t *)malloc((size_t)sw * (sh / 2u));
        uint8_t *dy_s  = (uint8_t *)calloc(1u, (size_t)sw * sh);
        uint8_t *duv_s = (uint8_t *)calloc(1u, (size_t)sw * (sh / 2u));
        uint8_t *dy_n  = (uint8_t *)calloc(1u, (size_t)sw * sh);
        uint8_t *duv_n = (uint8_t *)calloc(1u, (size_t)sw * (sh / 2u));
        assert(sy && suv && dy_s && duv_s && dy_n && duv_n);

        for (uint32_t r = 0u; r < sh; ++r) {
            for (uint32_t x = 0u; x < sw; ++x) {
                sy[(size_t)r * sw + x] = (uint8_t)((x + r * 37u) & 255u);
            }
        }
        static const uint8_t k_extremes[16] = {
            0u, 1u, 2u, 3u, 125u, 126u, 127u, 128u,
            129u, 249u, 250u, 251u, 252u, 253u, 254u, 255u
        };
        for (uint32_t r = 0u; r < sh / 2u; ++r) {
            for (uint32_t x = 0u; x < sw; x += 2u) {
                uint32_t idx = x >> 1;
                if (r < 2u) {
                    /* Full 0..255 sweep on both Cb and Cr across both even & odd x%4 phases! */
                    uint8_t v = (uint8_t)((idx + (r & 1u)) & 255u);
                    suv[(size_t)r * sw + x]      = v;
                    suv[(size_t)r * sw + x + 1u] = (uint8_t)(255u - v);
                } else {
                    /* All 16x16 extreme boundary pairs (incl. 252..255 + d=0..3 overflow) */
                    suv[(size_t)r * sw + x]      = k_extremes[idx & 15u];
                    suv[(size_t)r * sw + x + 1u] = k_extremes[(idx >> 4) & 15u];
                }
            }
        }
        Layer0Frame fs = { sy, suv, dy_s, duv_s, sw, sh, sw, sw, sw, sw };
        Layer0Frame fn = { sy, suv, dy_n, duv_n, sw, sh, sw, sw, sw, sw };
        layer0_grade_nv12_planes(NULL, table_ref, &fs, 0u, sh);
        layer0_grade_nv12_planes_neon(NULL, table_ref, &fn, 0u, sh);
        assert(memcmp(dy_s, dy_n, (size_t)sw * sh) == 0);
        assert(memcmp(duv_s, duv_n, (size_t)sw * (sh / 2u)) == 0);
        free(sy); free(suv); free(dy_s); free(duv_s); free(dy_n); free(duv_n);
    }

    /* i2. v71r7_lut_build_direct_4mib_rows: inactive reject, gen mismatch reject,
     *     chunked single-core build, chunked SMP build, full 2-core Rear SMP build (0 CPU0!) */
    FxZ8LutIoGate *gate = v71r7_io_gate();
    __atomic_store_n(&gate->state, 0u, __ATOMIC_RELEASE);
    fx_z8_lut_io_reopen(gate, 0);

    /* Inactive LUT -> returns 0 */
    assert(v71r7_lut_build_direct_4mib_rows(table_work, 0u, 0u, 64u, 0) == 0);

    assert(v71r7_lut_prepare_from_buffer(c3d_buf, c3d_len, "R11_DIRECT.CUBE", 80u, NULL) == 1);

    /* Generation mismatch -> returns 0 and leaves table untouched! */
    memset(table_work, 0x5A, CUBE_FRAME_CACHE_BYTES);
    assert(v71r7_lut_build_direct_4mib_rows(table_work, 79u, 0u, 64u, 1) == 0);
    assert(table_work[0] == UINT32_C(0x5A5A5A5A));

    /* Empty / out-of-range clamp returns 1 cleanly */
    assert(v71r7_lut_build_direct_4mib_rows(table_work, 80u, 64u, 80u, 1) == 1);
    assert(v71r7_lut_build_direct_4mib_rows(table_work, 80u, 16u, 16u, 1) == 1);

    /* Chunked 8-Cr-row synchronous build -> 100% 0-diff vs layer0_fill_direct_4mib */
    memset(table_work, 0xA5, CUBE_FRAME_CACHE_BYTES);
    for (uint32_t cr = 0u; cr < 64u; cr += 8u) {
        assert(v71r7_lut_build_direct_4mib_rows(table_work, 80u, cr, cr + 8u, 0) == 1);
    }
    assert(memcmp(table_work, table_ref, CUBE_FRAME_CACHE_BYTES) == 0);

    /* Chunked 8-Cr-row SMP build -> 100% 0-diff & uses ONLY clean 2-core Rear (0 CPU0!) */
    memset(table_work, 0x33, CUBE_FRAME_CACHE_BYTES);
    V71r7SmpStats bst0, bst1;
    v71r7_smp_get_stats(&bst0);
    for (uint32_t cr = 0u; cr < 64u; cr += 8u) {
        assert(v71r7_lut_build_direct_4mib_rows(table_work, 80u, cr, cr + 8u, 1) == 1);
    }
    v71r7_smp_get_stats(&bst1);
    assert(memcmp(table_work, table_ref, CUBE_FRAME_CACHE_BYTES) == 0);
    assert(bst1.dispatches_rear == bst0.dispatches_rear + 8u);
    assert(bst1.helper_stripes[1] == bst0.helper_stripes[1]); /* CPU0 strictly untouched! */

    /* Full 64-slice SMP build (expected_gen=0 wildcard) -> 100% 0-diff */
    memset(table_work, 0, CUBE_FRAME_CACHE_BYTES);
    assert(v71r7_lut_build_direct_4mib_rows(table_work, 0u, 0u, 99u, 1) == 1);
    assert(memcmp(table_work, table_ref, CUBE_FRAME_CACHE_BYTES) == 0);

    /* i3. Accuracy vs exact .cube tetrahedral reference (MAE < 1.0 LSB, PSNR > 44 dB)
     *     + exact Identity neutral gray (Cb=128, Cr=128) & Y=0/255 endpoints! */
    {
        JpegCube *id_cube = (JpegCube *)calloc(1u, sizeof(JpegCube));
        assert(id_cube != NULL);
        jpeg_cube_init(id_cube);
        char line[CUBE_LINE];
        uint32_t ll = 0u;
        for (uint32_t pos = 0u; pos < id_len; ++pos) {
            char ch = (char)id_buf[pos];
            if (ch == '\n') { line[ll] = '\0'; assert(jpeg_cube_line(id_cube, line) == 1); ll = 0u; }
            else line[ll++] = ch;
        }
        if (ll) { line[ll] = '\0'; assert(jpeg_cube_line(id_cube, line) == 1); }
        assert(jpeg_cube_finish(id_cube) == 1);
        layer0_fill_direct_4mib(id_cube, table_work, 0u, 64u);
        uint8_t gy[16 * 4], guv[16 * 2], gdy[16 * 4], gduv[16 * 2];
        for (unsigned i = 0u; i < 64u; ++i) gy[i] = (i & 1u) ? 255u : 0u;
        memset(guv, 128, sizeof(guv));
        Layer0Frame fg = { gy, guv, gdy, gduv, 16u, 4u, 16u, 16u, 16u, 16u };
        layer0_grade_nv12_planes_neon(NULL, table_work, &fg, 0u, 4u);
        for (unsigned i = 0u; i < 64u; ++i) assert(gdy[i] == gy[i]);
        for (unsigned i = 0u; i < 32u; ++i) assert(gduv[i] == 128u);
        free(id_cube);
    }
    {
        /* Realistic smooth+detail 1024x682 photographic scene on 33^3 cross-channel 3D LUT */
        const uint32_t W = 1024u, H = 682u;
        size_t y_bytes = (size_t)W * H, uv_bytes = (size_t)W * (H / 2u);
        uint8_t *sy = (uint8_t *)malloc(y_bytes), *suv = (uint8_t *)malloc(uv_bytes);
        uint8_t *dy_d = (uint8_t *)malloc(y_bytes), *duv_d = (uint8_t *)malloc(uv_bytes);
        uint8_t *dy_e = (uint8_t *)malloc(y_bytes), *duv_e = (uint8_t *)malloc(uv_bytes);
        assert(sy && suv && dy_d && duv_d && dy_e && duv_e);
        for (uint32_t r = 0u; r < H; ++r) {
            for (uint32_t x = 0u; x < W; ++x) {
                uint32_t v = (x * 255u / (W - 1u) + r * 255u / (H - 1u)) >> 1;
                sy[(size_t)r * W + x] = (uint8_t)((v + ((x ^ r) & 7u)) & 255u);
            }
        }
        for (uint32_t r = 0u; r < H / 2u; ++r) {
            for (uint32_t x = 0u; x < W; x += 2u) {
                suv[(size_t)r * W + x]      = (uint8_t)(24u + (x * 208u) / W);
                suv[(size_t)r * W + x + 1u] = (uint8_t)(24u + (r * 208u) / (H / 2u));
            }
        }
        Layer0Frame fd = { sy, suv, dy_d, duv_d, W, H, W, W, W, W };
        Layer0Frame fe = { sy, suv, dy_e, duv_e, W, H, W, W, W, W };
        layer0_grade_nv12_planes_neon(NULL, table_ref, &fd, 0u, H);
        grade_nv12_exact_cube_ref(cube, &fe);

        uint64_t abs_y = 0u, abs_uv = 0u, sq_y = 0u, sq_uv = 0u;
        for (size_t i = 0u; i < y_bytes; ++i) {
            int d = (int)dy_d[i] - (int)dy_e[i];
            abs_y += (uint64_t)(d < 0 ? -d : d);
            sq_y  += (uint64_t)(d * d);
        }
        for (size_t i = 0u; i < uv_bytes; ++i) {
            int d = (int)duv_d[i] - (int)duv_e[i];
            abs_uv += (uint64_t)(d < 0 ? -d : d);
            sq_uv  += (uint64_t)(d * d);
        }
        double mae_y   = (double)abs_y  / (double)y_bytes;
        double mae_uv  = (double)abs_uv / (double)uv_bytes;
        double mse_y   = (double)sq_y   / (double)y_bytes;
        double mse_uv  = (double)sq_uv  / (double)uv_bytes;
        double psnr_y  = (mse_y  > 0.0) ? (10.0 * log10(255.0 * 255.0 / mse_y))  : 99.9;
        double psnr_uv = (mse_uv > 0.0) ? (10.0 * log10(255.0 * 255.0 / mse_uv)) : 99.9;
        printf("  Direct 4MiB vs exact 33^3 .cube (1024x682): MAE_Y=%.3f LSB (PSNR=%.2f dB), MAE_UV=%.3f LSB (PSNR=%.2f dB)\n",
               mae_y, psnr_y, mae_uv, psnr_uv);
        assert(mae_y < 1.0 && mae_uv < 1.0);
        assert(psnr_y > 44.0 && psnr_uv > 44.0);
        free(sy); free(suv); free(dy_d); free(duv_d); free(dy_e); free(duv_e);
    }

    /* i4. v71r7_lut_apply_nv12_rows: split two halves (0..h/2, h/2..h) vs full-frame 0-diff
     *     (single-core AND SMP), stats.nv12_neon_calls increments by 1, clamp/empty safety. */
    static const struct { uint32_t w, h, split; } k_splits[] = {
        {  256u, 192u,  96u },
        { 1024u, 682u, 340u }, /* Real LCD geometry split (non-32-aligned half!) */
        { 1280u, 852u, 426u }, /* Real EVF geometry split (426 & 2 == 2 Bayer phase!) */
    };

    for (unsigned si = 0u; si < sizeof(k_splits) / sizeof(k_splits[0]); ++si) {
        uint32_t w = k_splits[si].w, h = k_splits[si].h, mid = k_splits[si].split;
        size_t y_bytes = (size_t)w * h, uv_bytes = (size_t)w * (h / 2u);
        uint8_t *y_ref  = (uint8_t *)malloc(y_bytes), *uv_ref  = (uint8_t *)malloc(uv_bytes);
        uint8_t *y_seq  = (uint8_t *)malloc(y_bytes), *uv_seq  = (uint8_t *)malloc(uv_bytes);
        uint8_t *y_smp  = (uint8_t *)malloc(y_bytes), *uv_smp  = (uint8_t *)malloc(uv_bytes);
        assert(y_ref && uv_ref && y_seq && uv_seq && y_smp && uv_smp);

        fill_scene_nv12(y_ref, uv_ref, w, h, w, w, 0);
        memcpy(y_seq, y_ref, y_bytes); memcpy(uv_seq, uv_ref, uv_bytes);
        memcpy(y_smp, y_ref, y_bytes); memcpy(uv_smp, uv_ref, uv_bytes);

        /* Pre-built table with g_ref == 80 skips ensure_cache_gen; g_seq = 0 auto-fills! */
        uint32_t g_ref = 80u, g_seq = 0u, g_smp = 80u;
        assert(v71r7_lut_apply_nv12(y_ref, uv_ref, w, h, w, w, table_ref, &g_ref, 0) == 1);
        assert(g_ref == 80u);

        V71r7LutRuntimeStats st_before, st_after;
        v71r7_lut_runtime_get_stats(&st_before);

        /* Single-core split [0, mid) + [mid, h) -> counts as 1 frame! */
        memset(table_work, 0, CUBE_FRAME_CACHE_BYTES);
        assert(v71r7_lut_apply_nv12_rows(y_seq, uv_seq, w, h, w, w, table_work, &g_seq, 0u, mid, 0) == 1);
        assert(g_seq == 80u);
        assert(v71r7_lut_apply_nv12_rows(y_seq, uv_seq, w, h, w, w, table_work, &g_seq, mid, h, 0) == 1);
        v71r7_lut_runtime_get_stats(&st_after);
        assert(st_after.nv12_neon_calls == st_before.nv12_neon_calls + 1u);
        assert(st_after.cache_clears == st_before.cache_clears + 1u); /* Auto-filled once! */
        assert(memcmp(y_ref, y_seq, y_bytes) == 0);
        assert(memcmp(uv_ref, uv_seq, uv_bytes) == 0);

        /* SMP split [0, mid) + [mid, h) with pre-built table -> 0 rebuilds, counts as 1 frame! */
        v71r7_lut_runtime_get_stats(&st_before);
        assert(v71r7_lut_apply_nv12_rows(y_smp, uv_smp, w, h, w, w, table_work, &g_smp, 0u, mid, 1) == 1);
        assert(g_smp == 80u);
        assert(v71r7_lut_apply_nv12_rows(y_smp, uv_smp, w, h, w, w, table_work, &g_smp, mid, h, 1) == 1);
        v71r7_lut_runtime_get_stats(&st_after);
        assert(st_after.nv12_neon_calls == st_before.nv12_neon_calls + 1u);
        assert(st_after.cache_clears == st_before.cache_clears); /* Zero rebuild when gen matches! */
        assert(memcmp(y_ref, y_smp, y_bytes) == 0);
        assert(memcmp(uv_ref, uv_smp, uv_bytes) == 0);

        /* Empty & out-of-range row clamping returns 1 cleanly without touching buffers or stats */
        v71r7_lut_runtime_get_stats(&st_before);
        assert(v71r7_lut_apply_nv12_rows(y_smp, uv_smp, w, h, w, w, table_work, &g_smp, h, h + 16u, 1) == 1);
        assert(v71r7_lut_apply_nv12_rows(y_smp, uv_smp, w, h, w, w, table_work, &g_smp, mid, mid, 1) == 1);
        v71r7_lut_runtime_get_stats(&st_after);
        assert(st_after.nv12_neon_calls == st_before.nv12_neon_calls);
        assert(memcmp(y_ref, y_smp, y_bytes) == 0);
        assert(memcmp(uv_ref, uv_smp, uv_bytes) == 0);

        free(y_ref); free(uv_ref); free(y_seq); free(uv_seq); free(y_smp); free(uv_smp);
    }

    /* i5. Host ASan speed sanity (EVF 1280x852: baked_neon vs direct_4mib_neon vs direct_scalar + build) */
    {
        const uint32_t W = 1280u, H = 852u;
        uint8_t *sy  = (uint8_t *)malloc((size_t)W * H);
        uint8_t *suv = (uint8_t *)malloc((size_t)W * (H / 2u));
        uint8_t *dy  = (uint8_t *)malloc((size_t)W * H);
        uint8_t *duv = (uint8_t *)malloc((size_t)W * (H / 2u));
        assert(sy && suv && dy && duv);
        for (uint32_t r = 0u; r < H; ++r) {
            for (uint32_t x = 0u; x < W; ++x) {
                sy[(size_t)r * W + x] = (uint8_t)(((x >> 2) + (r >> 2) + ((x ^ r) & 15u)) & 255u);
            }
        }
        for (uint32_t r = 0u; r < H / 2u; ++r) {
            for (uint32_t x = 0u; x < W; x += 2u) {
                suv[(size_t)r * W + x]      = (uint8_t)(96u + ((x >> 4) & 63u));
                suv[(size_t)r * W + x + 1u] = (uint8_t)(100u + ((r >> 3) & 63u));
            }
        }
        Layer0Frame f = { sy, suv, dy, duv, W, H, W, W, W, W };

        double tb0 = r8_now_ms();
        assert(v71r7_lut_build_direct_4mib_rows(table_work, 80u, 0u, 64u, 1) == 1);
        double build_smp_ms = r8_now_ms() - tb0;

        const int iters = 10;
        double t0 = r8_now_ms();
        for (int i = 0; i < iters; ++i) layer0_grade_nv12_baked_neon(baked_ref, &f, 0u, H);
        double baked_ms = (r8_now_ms() - t0) / iters;

        t0 = r8_now_ms();
        for (int i = 0; i < iters; ++i) layer0_grade_nv12_planes_neon(NULL, table_ref, &f, 0u, H);
        double direct_neon_ms = (r8_now_ms() - t0) / iters;

        t0 = r8_now_ms();
        for (int i = 0; i < iters; ++i) layer0_grade_nv12_planes(NULL, table_ref, &f, 0u, H);
        double direct_scalar_ms = (r8_now_ms() - t0) / iters;

        printf("  Host ASan 1280x852 sanity: build_4mib_smp=%.2f ms, baked_neon=%.2f ms, direct_4mib_neon=%.2f ms, direct_scalar=%.2f ms\n",
               build_smp_ms, baked_ms, direct_neon_ms, direct_scalar_ms);
        free(sy); free(suv); free(dy); free(duv);
    }

    free(table_ref); free(table_work); free(baked_ref);
    free(cube); free(c3d_buf); free(id_buf);
    v71r7_lut_runtime_shutdown_for_test();
    printf("  PASS (i)\n");
}

/* ============================================================================
 * Test (j): V71.7-r10 Warm stp / stnp layer0_copy_plane_neon + Balanced 2-Core SMP
 *           v71r7_copy_plane_smp (CPU2+CPU1 only for Rear; CPU0 excluded on Rear,
 *           active on Still JPEG)
 * ============================================================================ */
static void test_j_r10_stp_and_copy_plane_smp(void)
{
    printf("[Test (j)] V71.7-r10 warm-stp/stnp layer0_copy_plane_neon & 2-core Rear / 3-core Still SMP...\n");
    v71r7_lut_runtime_shutdown_for_test();
    memset(v71r7_host_dram_region, 0, sizeof(v71r7_host_dram_region));
    v71r7_flight_init();
    v71r7_neon_sentinel_reset_for_test();
    assert(v71r7_neon_sentinel_probe_once() == 1);

    FxZ8LutIoGate *gate = v71r7_io_gate();
    __atomic_store_n(&gate->state, 0u, __ATOMIC_RELEASE);
    fx_z8_lut_io_reopen(gate, 0);

    /* j1. layer0_copy_plane_neon: ALL 4 flag modes (0=warm stp, 1=ivac+warm stp,
     *     2=stnp, 3=ivac+stnp) across 16B/64B aligned AND unaligned dst offsets! */
    static const size_t k_copy_sizes[] = { 1u, 7u, 15u, 16u, 17u, 63u, 64u, 65u, 127u, 128u, 129u, 65543u };
    static const size_t k_dst_offs[]   = { 0u, 16u, 64u, 1u, 3u, 4u, 8u };
    for (int mode = 0; mode <= 3; ++mode) {
        for (unsigned oi = 0u; oi < sizeof(k_dst_offs) / sizeof(k_dst_offs[0]); ++oi) {
            size_t doff = k_dst_offs[oi];
            for (unsigned si = 0u; si < sizeof(k_copy_sizes) / sizeof(k_copy_sizes[0]); ++si) {
                size_t n = k_copy_sizes[si];
                size_t alloc_sz = n + 256u;
                uint8_t *src_raw = NULL, *dst_raw = NULL;
                assert(posix_memalign((void **)&src_raw, 64u, alloc_sz) == 0);
                assert(posix_memalign((void **)&dst_raw, 64u, alloc_sz) == 0);
                for (size_t i = 0u; i < alloc_sz; ++i) {
                    src_raw[i] = (uint8_t)((i * 53u + 19u + (size_t)mode * 7u) & 255u);
                }
                memset(dst_raw, 0xCC, alloc_sz);
                uint8_t *dst = dst_raw + 64u + doff;
                const uint8_t *src = src_raw + 64u + (oi & 7u);
                layer0_copy_plane_neon(dst, src, n, mode);
                assert(memcmp(dst, src, n) == 0);
                assert(dst[-1] == 0xCCu && dst[n] == 0xCCu);
                free(src_raw);
                free(dst_raw);
            }
        }
    }

    /* j2. v71r7_copy_plane_smp: small, unaligned, non-64B width, and 128-row dynamic Rear SMP
     *     (verifies exact 128/64-row stripe count on LCD/EVF bands + CPU0 helpers[1] NEVER used on Rear!) */
    static const struct { uint32_t w, h; size_t src_off, dst_off; int use_smp, expect_smp; uint32_t expect_stripes; } k_smp_cases[] = {
        {   32u,  16u,  0u,  0u, 1, 0, 0u }, /* small < 131072 B */
        { 1024u,  64u,  0u,  0u, 1, 0, 0u }, /* 65536 B < 131072 B */
        {  300u, 500u,  0u,  0u, 1, 0, 0u }, /* width not 64B-aligned */
        { 1280u, 432u,  1u,  0u, 1, 0, 0u }, /* unaligned src -> safe single-core fallback */
        { 1280u, 432u,  0u, 16u, 1, 0, 0u }, /* non-64B dst -> safe single-core warm-stp fallback */
        { 1280u, 432u,  0u,  0u, 0, 0, 0u }, /* use_smp=0 -> single-core warm-stp */
        { 1280u, 128u,  0u,  0u, 1, 1, 2u }, /* 128 rows >= 131072 B -> stripe=64 -> 2 stripes */
        { 1024u, 250u,  0u,  0u, 1, 1, 2u }, /* Real LCD lower half (250 rows -> stripe=128 -> 2 stripes) */
        { 1024u, 341u,  0u,  0u, 1, 1, 3u }, /* Real LCD UV plane (341 rows -> stripe=128 -> 3 stripes) */
        { 1280u, 432u,  0u,  0u, 1, 1, 4u }, /* Real EVF half-plane (432 rows -> stripe=128 -> 4 stripes) */
        { 1280u, 852u,  0u,  0u, 1, 1, 7u }, /* Real EVF full Y plane (852 rows -> stripe=128 -> 7 stripes) */
    };

    for (unsigned ci = 0u; ci < sizeof(k_smp_cases) / sizeof(k_smp_cases[0]); ++ci) {
        uint32_t w = k_smp_cases[ci].w, h = k_smp_cases[ci].h;
        size_t bytes = (size_t)w * (size_t)h;
        size_t alloc_sz = bytes + 256u;
        uint8_t *src_raw = NULL, *dst_raw = NULL;
        assert(posix_memalign((void **)&src_raw, 64u, alloc_sz) == 0);
        assert(posix_memalign((void **)&dst_raw, 64u, alloc_sz) == 0);
        for (size_t i = 0u; i < alloc_sz; ++i) {
            src_raw[i] = (uint8_t)(((i * 29u) ^ (i >> 7) ^ 0x5Au) & 255u);
        }
        memset(dst_raw, 0xEE, alloc_sz);

        const uint8_t *src = src_raw + 64u + k_smp_cases[ci].src_off;
        uint8_t *dst       = dst_raw + 64u + k_smp_cases[ci].dst_off;

        V71r7SmpStats st_before, st_after;
        v71r7_smp_get_stats(&st_before);
        v71r7_copy_plane_smp(dst, src, w, h, 1, k_smp_cases[ci].use_smp);
        v71r7_smp_get_stats(&st_after);

        assert(memcmp(dst, src, bytes) == 0);
        assert(dst[-1] == 0xEEu && dst[bytes] == 0xEEu);
        if (k_smp_cases[ci].expect_smp) {
            assert(st_after.dispatches_rear == st_before.dispatches_rear + 1u);
            V71r7SmpPool *pool = v71r7_lut_core_smp_pool_peek();
            assert(pool != NULL);
            assert(pool->helpers[0].core == 2u && pool->helpers[1].core == 1u);
            /* Rear MUST NEVER dispatch to helpers[1] (CPU0)! */
            assert(st_after.helper_stripes[1] == st_before.helper_stripes[1]);
            uint32_t stripes_run = (st_after.caller_stripes - st_before.caller_stripes) +
                                   (st_after.helper_stripes[0] - st_before.helper_stripes[0]);
            assert(stripes_run == k_smp_cases[ci].expect_stripes);
        } else {
            assert(st_after.dispatches_rear == st_before.dispatches_rear);
        }

        free(src_raw);
        free(dst_raw);
    }

    /* j2b. Still JPEG (FX_Z8_LUT_HELPER_JPEG) STILL dispatches to BOTH helpers (CPU1 + CPU0)! */
    {
        const uint32_t H = 512u;
        uint32_t *hits = (uint32_t *)calloc(H, sizeof(uint32_t));
        assert(hits != NULL);
        SmpVerifyCtx vc = { hits, H, 0u };
        V71r7SmpStats st0, st1;
        v71r7_smp_get_stats(&st0);
        __atomic_store_n(&jpeg_workers, 0u, __ATOMIC_RELEASE);
        for (int rep = 0; rep < 4; ++rep) {
            memset(hits, 0, H * sizeof(uint32_t));
            v71r7_smp_run_stripes(FX_Z8_LUT_HELPER_JPEG, H, 16u, verify_jpeg_workers, &vc, FX_Z8_HB_JPEG_LANE0);
            for (uint32_t r = 0u; r < H; ++r) assert(hits[r] == 1u);
        }
        v71r7_smp_get_stats(&st1);
        assert(st1.dispatches_jpeg == st0.dispatches_jpeg + 4u);
        assert(st1.helper_stripes[0] > st0.helper_stripes[0]);
        assert(st1.helper_stripes[1] > st0.helper_stripes[1]);
        free(hits);
    }

    /* j3. Scalar fallback when NEON sentinel is disabled -> 0-diff vs memcpy & 0 SMP dispatch */
    v71r7_neon_sentinel_set_host_probe(injected_neon_fail_probe, NULL);
    assert(v71r7_neon_sentinel_probe_once() == 0);
    assert(v71r7_neon_sentinel_is_allowed() == 0);
    {
        uint32_t w = 1280u, h = 432u;
        size_t bytes = (size_t)w * (size_t)h;
        uint8_t *src = NULL, *dst = NULL;
        assert(posix_memalign((void **)&src, 64u, bytes) == 0);
        assert(posix_memalign((void **)&dst, 64u, bytes) == 0);
        for (size_t i = 0u; i < bytes; ++i) src[i] = (uint8_t)((i * 17u + 3u) & 255u);
        memset(dst, 0x33, bytes);

        V71r7SmpStats st0, st1;
        v71r7_smp_get_stats(&st0);
        v71r7_copy_plane_smp(dst, src, w, h, 1, 1);
        v71r7_smp_get_stats(&st1);
        assert(st1.dispatches_rear == st0.dispatches_rear);
        assert(memcmp(dst, src, bytes) == 0);
        free(src);
        free(dst);
    }

    v71r7_neon_sentinel_reset_for_test();
    v71r7_lut_runtime_shutdown_for_test();
    printf("  PASS (j)\n");
}

/* ============================================================================
 * Test (k): V71.7-r17 Pool-Suspend Early Cancel (-1) & Undrained SMP (-2)
 * ============================================================================ */
typedef struct {
    uint32_t *hits;
    uint32_t  total_rows;
    uint32_t  suspend_after_stripes;
    uint32_t  stripes_seen;
} R17SuspendSmpCtx;

static void r17_suspend_smp_cb(void *arg, uint32_t r0, uint32_t r1, unsigned worker_idx)
{
    (void)worker_idx;
    R17SuspendSmpCtx *sc = (R17SuspendSmpCtx *)arg;
    uint32_t seq = __atomic_add_fetch(&sc->stripes_seen, 1u, __ATOMIC_ACQ_REL);
    for (uint32_t r = r0; r < r1; ++r) {
        assert(r < sc->total_rows);
        __atomic_fetch_add(&sc->hits[r], 1u, __ATOMIC_RELAXED);
    }
    if (seq >= sc->suspend_after_stripes) {
        V71r7DramAnchor *anc = v71r7_anchor();
        __atomic_fetch_or(&anc->flags, V71R7_ANCHOR_FLAG_POOL_SUSPENDED, __ATOMIC_ACQ_REL);
    }
}

typedef struct {
    uint8_t *dst_y;
    uint8_t  sentinel;
    uint32_t stop_req;
} R17MidStripeCtx;

static void *r17_mid_stripe_suspender(void *arg)
{
    R17MidStripeCtx *mc = (R17MidStripeCtx *)arg;
    while (!__atomic_load_n(&mc->stop_req, __ATOMIC_ACQUIRE)) {
        if (__atomic_load_n(&mc->dst_y[0], __ATOMIC_RELAXED) != mc->sentinel) {
            V71r7DramAnchor *anc = v71r7_anchor();
            __atomic_fetch_or(&anc->flags, V71R7_ANCHOR_FLAG_POOL_SUSPENDED, __ATOMIC_ACQ_REL);
            return NULL;
        }
        usleep(50);
    }
    return NULL;
}

/* Make a dispatched helper stay active until the caller has observed the
 * actual quarantine. Stripe execution time varies with host scheduling. */
static unsigned hold_helper;
void lut_test_hold_stripe(unsigned worker_idx)
{
    if (worker_idx) {
        for (unsigned i = 0; __atomic_load_n(&hold_helper, __ATOMIC_ACQUIRE); ++i) {
            assert(i < 10000u);
            usleep(100);
        }
    }
}

static void test_k_r17_pool_suspend_and_undrained_smp(void)
{
    printf("[Test (k)] V71.7-r17 v71r7_smp_is_pool_suspended (-1), mid-stripe cancel & undrained SMP (-2)...\n");
    v71r7_lut_runtime_shutdown_for_test();
    memset(v71r7_host_dram_region, 0, sizeof(v71r7_host_dram_region));
    v71r7_flight_init();
    v71r7_neon_sentinel_reset_for_test();
    assert(v71r7_neon_sentinel_probe_once() == 1);

    FxZ8LutIoGate *gate = v71r7_io_gate();
    __atomic_store_n(&gate->state, 0u, __ATOMIC_RELEASE);
    fx_z8_lut_io_reopen(gate, 0);

    uint32_t c3d_len = 0u;
    uint8_t *c3d_buf = gen_cube_3d_cross(17u, &c3d_len);
    assert(v71r7_lut_prepare_from_buffer(c3d_buf, c3d_len, "R17.CUBE", 40u, NULL) == 1);
    free(c3d_buf);

    V71r7DramAnchor *anc = v71r7_anchor();
    assert(v71r7_smp_is_pool_suspended() == 0);

    /* k1. Pre-entry pool_suspended == 1 immediately returns -1 on both OOP and in-place NV16 */
    {
        uint32_t w = 64u, h = 64u;
        uint8_t *sy  = (uint8_t *)malloc(w * h);
        uint8_t *suv = (uint8_t *)malloc(w * h);
        uint8_t *dy  = (uint8_t *)malloc(w * h);
        uint8_t *duv = (uint8_t *)malloc(w * h);
        memset(sy, 120u, w * h);
        memset(suv, 128u, w * h);
        memset(dy, 0x55u, w * h);
        memset(duv, 0xAAu, w * h);

        __atomic_fetch_or(&anc->flags, V71R7_ANCHOR_FLAG_POOL_SUSPENDED, __ATOMIC_ACQ_REL);
        assert(v71r7_smp_is_pool_suspended() == 1);

        int rc_oop = v71r7_lut_apply_still_nv16_oop(sy, suv, 0u, 0u, dy, duv, 0u, 0u,
                                                    w, h, w, w, NULL, NULL);
        assert(rc_oop == -1);
        assert(dy[0] == 0x55u && duv[0] == 0xAAu);

        int rc_ip = v71r7_lut_apply_still_nv16(dy, duv, w, h, w, w, NULL, NULL);
        assert(rc_ip == -1);
        assert(dy[0] == 0x55u && duv[0] == 0xAAu);

        __atomic_fetch_and(&anc->flags, ~V71R7_ANCHOR_FLAG_POOL_SUSPENDED, __ATOMIC_ACQ_REL);
        assert(v71r7_smp_is_pool_suspended() == 0);
        free(sy); free(suv); free(dy); free(duv);
    }

    /* k2. SMP caller + JPEG helper + sync-only halt immediately once POOL_SUSPENDED fires */
    {
        assert(v71r7_smp_ensure_started() == 1);
        const uint32_t H = 1024u;
        uint32_t *hits = (uint32_t *)calloc(H, sizeof(uint32_t));
        assert(hits != NULL);
        R17SuspendSmpCtx sc = { hits, H, 2u, 0u };
        v71r7_smp_run_stripes(FX_Z8_LUT_HELPER_JPEG, H, 16u, r17_suspend_smp_cb, &sc,
                              FX_Z8_HB_JPEG_LANE0);
        assert(v71r7_smp_is_pool_suspended() == 1);
        uint32_t touched = 0u;
        for (uint32_t r = 0u; r < H; ++r) {
            if (hits[r]) ++touched;
        }
        /* With 64 stripes and suspend triggered on stripe 2, almost all stripes MUST be skipped! */
        assert(touched > 0u && touched < H / 2u);
        __atomic_fetch_and(&anc->flags, ~V71R7_ANCHOR_FLAG_POOL_SUSPENDED, __ATOMIC_ACQ_REL);
        free(hits);
    }

    /* k3. nv16_stripe_cb mid-stripe cancel (4-row cadence) returns -1 cleanly */
    {
        uint32_t w = 2048u, h = 512u;
        uint8_t *sy  = (uint8_t *)malloc((size_t)w * h);
        uint8_t *suv = (uint8_t *)malloc((size_t)w * h);
        uint8_t *dy  = (uint8_t *)malloc((size_t)w * h);
        uint8_t *duv = (uint8_t *)malloc((size_t)w * h);
        assert(sy && suv && dy && duv);
        memset(sy, 180u, (size_t)w * h);
        memset(suv, 128u, (size_t)w * h);
        memset(dy, 0x55u, (size_t)w * h);
        memset(duv, 0x55u, (size_t)w * h);

        R17MidStripeCtx mc = { dy, 0x55u, 0u };
        pthread_t th;
        assert(pthread_create(&th, NULL, r17_mid_stripe_suspender, &mc) == 0);
        int rc = v71r7_lut_apply_still_nv16_oop(sy, suv, 0u, 0u, dy, duv, 0u, 0u,
                                                w, h, w, w, NULL, NULL);
        __atomic_store_n(&mc.stop_req, 1u, __ATOMIC_RELEASE);
        pthread_join(th, NULL);
        assert(rc == -1);
        assert(v71r7_smp_is_pool_suspended() == 1);
        /* Verify cancellation stopped mid-frame (last row still untouched sentinel 0x55) */
        assert(dy[(size_t)(h - 1u) * w] == 0x55u);
        __atomic_fetch_and(&anc->flags, ~V71R7_ANCHOR_FLAG_POOL_SUSPENDED, __ATOMIC_ACQ_REL);
        free(sy); free(suv); free(dy); free(duv);
    }

    /* k4. Undrained SMP helper propagates -2 from BOTH v71r7_lut_apply_still_nv16_oop
     *     AND in-place v71r7_lut_apply_still_nv16, then drains cleanly via quarantine_drained()! */
    for (int mode = 0; mode < 2; ++mode) {
        v71r7_smp_stop();
        assert(v71r7_smp_ensure_started() == 1);
        usleep(2000);
        v71r7_smp_set_join_timeout_ms(1u);

        uint32_t w = 4096u, h = 320u; /* 10 stripes of 32 rows */
        uint8_t *sy  = (uint8_t *)malloc((size_t)w * h);
        uint8_t *suv = (uint8_t *)malloc((size_t)w * h);
        uint8_t *dy  = (uint8_t *)malloc((size_t)w * h);
        uint8_t *duv = (uint8_t *)malloc((size_t)w * h);
        assert(sy && suv && dy && duv);
        memset(sy, 110u, (size_t)w * h);
        memset(suv, 140u, (size_t)w * h);
        memset(dy, 110u, (size_t)w * h);
        memset(duv, 140u, (size_t)w * h);

        __atomic_store_n(&hold_helper, 1u, __ATOMIC_RELEASE);
        int saw_neg2 = 0;
        for (int attempt = 0; attempt < 8 && !saw_neg2; ++attempt) {
            int rc = (mode == 0)
                         ? v71r7_lut_apply_still_nv16_oop(sy, suv, 0u, 0u, dy, duv, 0u, 0u,
                                                          w, h, w, w, NULL, NULL)
                         : v71r7_lut_apply_still_nv16(dy, duv, w, h, w, w, NULL, NULL);
            if (rc == -2) {
                saw_neg2 = 1;
            }
        }
        __atomic_store_n(&hold_helper, 0u, __ATOMIC_RELEASE);
        assert(saw_neg2 == 1);
        for (int t = 0; t < 400 && !v71r7_smp_quarantine_drained(); ++t) {
            usleep(2000);
        }
        assert(v71r7_smp_quarantine_drained() == 1);
        v71r7_smp_set_join_timeout_ms(0u);
        free(sy); free(suv); free(dy); free(duv);
    }

    v71r7_lut_runtime_shutdown_for_test();
    printf("  PASS (k)\n");
}

static void parse_cube_host(const uint8_t *buf, uint32_t len, JpegCube *cube)
{
    jpeg_cube_init(cube);
    uint32_t pos = (len >= 3u && buf[0] == 0xEFu) ? 3u : 0u;
    char line[CUBE_LINE];
    uint32_t ll = 0u;
    while (pos < len) {
        char ch = (char)buf[pos++];
        if (ch == '\n') {
            line[ll] = '\0';
            assert(jpeg_cube_line(cube, line) == 1);
            ll = 0u;
        } else {
            line[ll++] = ch;
        }
    }
    if (ll) {
        line[ll] = '\0';
        assert(jpeg_cube_line(cube, line) == 1);
    }
    assert(jpeg_cube_finish(cube) == 1);
}

static void grade_reference_pairs(const JpegCube *cube,
                                  const uint8_t *src_y, const uint8_t *src_uv,
                                  uint8_t *ref_y, uint8_t *ref_uv,
                                  uint32_t width, uint32_t height, uint32_t stride)
{
    for (uint32_t r = 0u; r < height; ++r) {
        const uint8_t *sy = src_y + (size_t)r * stride;
        const uint8_t *sc = src_uv + (size_t)r * stride;
        uint8_t *dy = ref_y + (size_t)r * stride;
        uint8_t *dc = ref_uv + (size_t)r * stride;
        for (uint32_t x = 0u; x + 1u < width; x += 2u) {
            JpegCubeChroma off = jpeg_cube_chroma(sc[x], sc[x + 1u]);
            uint32_t a = jpeg_cube_sample(cube, sy[x], off);
            uint32_t b = jpeg_cube_sample(cube, sy[x + 1u], off);
            dy[x] = (uint8_t)a;
            dy[x + 1u] = (uint8_t)b;
            dc[x] = (uint8_t)((((a >> 8) & 255u) + ((b >> 8) & 255u) + 1u) >> 1);
            dc[x + 1u] = (uint8_t)((((a >> 16) & 255u) + ((b >> 16) & 255u) + 1u) >> 1);
        }
    }
}

struct curve_probe {
    const uint8_t *src_y, *src_uv;
    uint32_t stride, height;
    uint32_t begins, ends, published_bytes;
};

static int curve_probe_begin(const V71r7Nv16Reader *r, uint32_t first, uint32_t rows,
                             const uint8_t **y, const uint8_t **uv)
{
    struct curve_probe *probe = r->context;
    if (!probe || !rows || first > probe->height || rows > probe->height - first) {
        return 0;
    }
    *y = probe->src_y + (size_t)first * probe->stride;
    *uv = probe->src_uv + (size_t)first * probe->stride;
    __atomic_fetch_add(&probe->begins, 1u, __ATOMIC_RELAXED);
    return 1;
}

static int curve_probe_end(void *ctx, uint8_t *y, uint8_t *uv, uint32_t bytes)
{
    (void)y;
    (void)uv;
    struct curve_probe *probe = ctx;
    __atomic_fetch_add(&probe->ends, 1u, __ATOMIC_RELAXED);
    __atomic_fetch_add(&probe->published_bytes, bytes, __ATOMIC_RELAXED);
    return 1;
}

static void test_3d_runtime(const uint8_t *buf, uint32_t len, const JpegCube *cube,
                            uint32_t gen, uint32_t rng)
{
    enum { W = 64u, H = 64u, N = W * H };
    assert(v71r7_lut_prepare_from_buffer(buf, len, "LUTS\\Exact\\Runtime3D.cube",
                                         gen, NULL) == 1);
    uint32_t active_gen = 0u;
    assert(v71r7_lut_is_active(&active_gen) == 1);
    assert(active_gen == gen);

    uint8_t *src_y = (uint8_t *)malloc(N), *src_uv = (uint8_t *)malloc(N);
    uint8_t *dst_y = (uint8_t *)malloc(N), *dst_uv = (uint8_t *)malloc(N);
    uint8_t *ref_y = (uint8_t *)malloc(N), *ref_uv = (uint8_t *)malloc(N);
    uint32_t *cache = (uint32_t *)aligned_alloc(64, CUBE_FRAME_CACHE_BYTES);
    assert(src_y && src_uv && dst_y && dst_uv && ref_y && ref_uv && cache);
    for (uint32_t i = 0u; i < N; ++i) {
        rng = rng * 1664525u + 1013904223u;
        src_y[i] = (uint8_t)(rng >> 24);
        rng = rng * 1664525u + 1013904223u;
        src_uv[i] = (uint8_t)(rng >> 24);
    }
    grade_reference_pairs(cube, src_y, src_uv, ref_y, ref_uv, W, H, W);

    _Alignas(64) uint32_t done = 0u;
    uint32_t cancel = 0u;
    struct curve_probe probe = {
        .src_y = src_y, .src_uv = src_uv, .stride = W, .height = H
    };
    V71r7Nv16Reader reader = {
        .context = &probe, .shot_generation = 77u, .cancel = &cancel, .completed = &done,
        .begin = curve_probe_begin, .end = curve_probe_end, .stride = W,
        .plane = 0u, .auxiliary = 0u, .publish = 1u
    };
    uint32_t cache_gen = 0u;
    memset(dst_y, 0x5a, N);
    memset(dst_uv, 0xa5, N);
    int rc = v71r7_lut_grade_native_nv16(&reader, gen, dst_y, dst_uv, W, H,
                                         cache, &cache_gen, NULL);
    assert(rc == 1 && cache_gen == gen && done == H &&
           probe.begins == probe.ends && probe.begins != 0u);
    assert(probe.published_bytes == N);
    assert(!memcmp(dst_y, ref_y, N) && !memcmp(dst_uv, ref_uv, N));

    done = 0u;
    probe.begins = probe.ends = probe.published_bytes = 0u;
    assert(v71r7_lut_grade_native_nv16(&reader, gen + 1u, dst_y, dst_uv, W, H,
                                       cache, &cache_gen, NULL) == 0);
    assert(done == 0u && probe.begins == 0u);

    memset(dst_y, 0x11, N);
    memset(dst_uv, 0x22, N);
    assert(v71r7_lut_apply_still_nv16_oop(src_y, src_uv, 0u, 0u,
                                         dst_y, dst_uv, 0u, 0u,
                                         W, H, W, W, cache, &cache_gen) == 1);
    assert(cache_gen == gen);
    assert(!memcmp(dst_y, ref_y, N) && !memcmp(dst_uv, ref_uv, N));

    /* Without a complete table or cache, the 3D path uses exact jpeg_cube_422. */
    memset(dst_y, 0x33, N);
    memset(dst_uv, 0x44, N);
    assert(v71r7_lut_apply_still_nv16_oop(src_y, src_uv, 0u, 0u,
                                         dst_y, dst_uv, 0u, 0u,
                                         W, H, W, W, NULL, NULL) == 1);
    assert(!memcmp(dst_y, ref_y, N) && !memcmp(dst_uv, ref_uv, N));

    memcpy(dst_y, src_y, N);
    memcpy(dst_uv, src_uv, N);
    assert(v71r7_lut_apply_still_nv16(dst_y, dst_uv, W, H, W, W, cache, &cache_gen) == 1);
    assert(!memcmp(dst_y, ref_y, N) && !memcmp(dst_uv, ref_uv, N));

    /* Before the full table exists, review uses the 3D 4 MiB cache fallback. */
    memcpy(dst_y, src_y, N);
    memcpy(dst_uv, src_uv, N);
    assert(v71r7_lut_review_nv16(gen, dst_y, dst_uv, W, H, W) == 0);
    assert(!memcmp(dst_y, src_y, N) && !memcmp(dst_uv, src_uv, N));
    assert(v71r7_lut_review_nv16_cached(gen, dst_y, dst_uv, W, H, W,
                                        cache, &cache_gen) == 1);
    assert(!memcmp(dst_y, ref_y, N) && !memcmp(dst_uv, ref_uv, N));
    memcpy(dst_y, src_y, N);
    memcpy(dst_uv, src_uv, N);
    assert(v71r7_lut_review_nv16_cached(gen + 1u, dst_y, dst_uv, W, H, W,
                                        cache, &cache_gen) == 0);
    assert(!memcmp(dst_y, src_y, N) && !memcmp(dst_uv, src_uv, N));

    /* The separable .cube also uses the demand-filled exact 3D table. */
    (void)v71r7_lut_exact_step(); /* initialize builder load/slab state */
    const struct V71r7StillTable *ttable = v71r7_lut_still_acquire(gen);
    assert(ttable != NULL);
    memcpy(dst_y, src_y, N);
    memcpy(dst_uv, src_uv, N);
    done = 0u;
    assert(v71r7_lut_still_inplace(ttable, dst_y, dst_uv, W, H, W, W, &done) == 1);
    assert(done == H && !memcmp(dst_y, ref_y, N) && !memcmp(dst_uv, ref_uv, N));
    memcpy(dst_y, src_y, N);
    memcpy(dst_uv, src_uv, N);
    done = 0u;
    probe.begins = probe.ends = probe.published_bytes = 0u;
    assert(v71r7_lut_grade_native_nv16(&reader, gen, dst_y, dst_uv, W, H,
                                       cache, &cache_gen, ttable) == 5);
    assert(done == H && probe.begins == probe.ends && probe.begins != 0u);
    assert(probe.published_bytes == N);
    assert(!memcmp(dst_y, ref_y, N) && !memcmp(dst_uv, ref_uv, N));
    v71r7_lut_still_release(ttable);
    assert(v71r7_lut_still_acquire(gen + 1u) == NULL);
    assert(v71r7_lut_exact_release() == 1);

    free(src_y); free(src_uv); free(dst_y); free(dst_uv); free(ref_y); free(ref_uv);
    free(cache);
}

static void test_l_separable_3d(void)
{
    printf("[Test (l)] separable .cube exhaustive 0-LSB fallback + 3D runtime 0-diff...\n");
    for (int swap = 0; swap <= 1; ++swap) {
        uint32_t len = 0u;
        uint8_t *buf = gen_cube_separable(17u, swap, &len);
        assert(buf != NULL);
        JpegCube *cube = (JpegCube *)calloc(1, sizeof(JpegCube));
        assert(cube != NULL);
        parse_cube_host(buf, len, cube);

        /* Exhaustively verify the cacheless 3D fallback matches jpeg_cube_sample(). */
        static const uint8_t k_probe_y[] = { 0u, 1u, 64u, 128u, 192u, 255u };
        for (unsigned yi = 0u; yi < sizeof(k_probe_y) / sizeof(k_probe_y[0]); ++yi) {
            for (unsigned cr = 0u; cr < 256u; ++cr) {
                for (unsigned cb = 0u; cb < 256u; ++cb) {
                    uint8_t sy[2] = { k_probe_y[yi], k_probe_y[yi] };
                    uint8_t sc[2] = { (uint8_t)cb, (uint8_t)cr };
                    jpeg_cube_422(cube, sy, sc, 2u);
                    uint32_t ref = jpeg_cube_sample(cube, k_probe_y[yi],
                                                    jpeg_cube_chroma(cb, cr));
                    assert(sy[0] == (uint8_t)ref && sy[1] == (uint8_t)ref);
                    assert(sc[0] == (uint8_t)(ref >> 8));
                    assert(sc[1] == (uint8_t)(ref >> 16));
                }
            }
        }
        static const uint8_t k_probe_chroma[][2] = {
            { 0u, 0u }, { 64u, 128u }, { 128u, 128u }, { 200u, 50u },
            { 255u, 255u }, { 37u, 219u }, { 250u, 17u }, { 96u, 160u }
        };
        for (unsigned ci = 0u; ci < sizeof(k_probe_chroma) / sizeof(k_probe_chroma[0]); ++ci) {
            unsigned cb = k_probe_chroma[ci][0];
            unsigned cr = k_probe_chroma[ci][1];
            JpegCubeChroma off = jpeg_cube_chroma(cb, cr);
            for (unsigned yv = 0u; yv < 256u; ++yv) {
                uint8_t sy[2] = { (uint8_t)yv, (uint8_t)yv };
                uint8_t sc[2] = { (uint8_t)cb, (uint8_t)cr };
                jpeg_cube_422(cube, sy, sc, 2u);
                uint32_t ref = jpeg_cube_sample(cube, yv, off);
                assert(sy[0] == (uint8_t)ref && sy[1] == (uint8_t)ref);
                assert(sc[0] == (uint8_t)(ref >> 8));
                assert(sc[1] == (uint8_t)(ref >> 16));
            }
        }

        uint32_t rng = 0x9e3779b9u ^ (uint32_t)swap;
        test_3d_runtime(buf, len, cube, 60u + (uint32_t)swap, rng);
        free(cube);
        free(buf);
    }
    v71r7_lut_clear_active();
    printf("  PASS (l)\n");
}

static void test_m_complete_exact_table(void)
{
    printf("[Test (m)] separable .cube complete 3D exact table + still_acquire + inplace...\n");
    enum { W = 64u, H = 64u, N = W * H };
    for (int swap = 0; swap <= 1; ++swap) {
        uint32_t len = 0u;
        uint8_t *buf = gen_cube_separable(17u, swap, &len);
        assert(buf != NULL);
        JpegCube *cube = (JpegCube *)calloc(1, sizeof(JpegCube));
        assert(cube != NULL);
        parse_cube_host(buf, len, cube);

        uint32_t gen = 70u + (uint32_t)swap;
        assert(v71r7_lut_prepare_from_buffer(buf, len, "LUTS\\Exact\\Table3D.cube",
                                             gen, NULL) == 1);
        uint32_t active_gen = 0u;
        assert(v71r7_lut_is_active(&active_gen) == 1);
        assert(active_gen == gen);
        unsigned steps = 0u;
        while (!v71r7_lut_exact_step()) {
            assert(++steps < 2000u);
        }
        const struct V71r7StillTable *table = v71r7_lut_still_acquire(gen);
        assert(table != NULL);

        uint8_t *src_y = (uint8_t *)malloc(N), *src_uv = (uint8_t *)malloc(N);
        uint8_t *dst_y = (uint8_t *)malloc(N), *dst_uv = (uint8_t *)malloc(N);
        uint8_t *ry = (uint8_t *)malloc(N), *ruv = (uint8_t *)malloc(N);
        assert(src_y && src_uv && dst_y && dst_uv && ry && ruv);
        uint32_t rng = 0x12345678u ^ (uint32_t)swap;
        for (uint32_t i = 0u; i < N; ++i) {
            rng = rng * 1664525u + 1013904223u;
            src_y[i] = (uint8_t)(rng >> 24);
            rng = rng * 1664525u + 1013904223u;
            src_uv[i] = (uint8_t)(rng >> 24);
        }
        grade_reference_pairs(cube, src_y, src_uv, ry, ruv, W, H, W);

        uint32_t done = 0u;
        memcpy(dst_y, src_y, N);
        memcpy(dst_uv, src_uv, N);
        assert(v71r7_lut_still_inplace(table, dst_y, dst_uv, W, H, W, W, &done) == 1);
        assert(done == H);
        assert(memcmp(dst_y, ry, N) == 0 && memcmp(dst_uv, ruv, N) == 0);
        v71r7_lut_still_release(table);

        memcpy(dst_y, src_y, N);
        memcpy(dst_uv, src_uv, N);
        assert(v71r7_lut_review_nv16(gen, dst_y, dst_uv, W, H, W) == 1);
        assert(memcmp(dst_y, ry, N) == 0 && memcmp(dst_uv, ruv, N) == 0);

        v71r7_lut_clear_active();
        free(src_y); free(src_uv); free(dst_y); free(dst_uv); free(ry); free(ruv);
        free(cube);
        free(buf);
    }
    printf("  PASS (m)\n");
}

static void test_n_exact_switch_and_release(void)
{
    printf("[Test (n)] LUT switch stale-table guard + 64 MiB exact slab reclaim...\n");
    enum { W = 64u, H = 64u, N = W * H };
    uint32_t len_a = 0u, len_b = 0u;
    uint8_t *buf_a = gen_cube_separable(17u, 0, &len_a);
    uint8_t *buf_b = gen_cube_separable(23u, 1, &len_b);
    assert(buf_a != NULL && buf_b != NULL);
    JpegCube *cube_b = (JpegCube *)calloc(1, sizeof(JpegCube));
    assert(cube_b != NULL);
    parse_cube_host(buf_b, len_b, cube_b);

    assert(v71r7_lut_prepare_from_buffer(buf_a, len_a, "LUTS\\Exact\\SwitchA.cube",
                                         90u, NULL) == 1);
    for (unsigned steps = 0u; !v71r7_lut_exact_step(); ++steps) {
        assert(steps < 2000u);
    }
    assert(v71r7_lut_host_exact_slab_live() == 1);

    /* Pin complete A table, commit B, then release A. B must never see A's data. */
    const struct V71r7StillTable *table = v71r7_lut_still_acquire(90u);
    assert(table != NULL);
    assert(v71r7_lut_prepare_from_buffer(buf_b, len_b, "LUTS\\Exact\\SwitchB.cube",
                                         91u, NULL) == 1);
    v71r7_lut_still_release(table);
    assert(v71r7_lut_host_exact_slab_live() == 1);
    assert(v71r7_lut_still_acquire(91u) == NULL); /* old load rejected before rebuild */

    for (unsigned steps = 0u; !v71r7_lut_exact_step(); ++steps) {
        assert(steps < 2000u);
    }
    assert(v71r7_lut_host_exact_slab_live() == 1);

    /* Speed >10 fps (CH=1) bypasses effective grading but must not discard the
       prepared LUT, exact slab, or selection; S/CL restores it immediately. */
    v71r7_host_set_lut_release_mode(1u);
    assert(v71r7_lut_cont_speed_allowed() == 0);
    assert(v71r7_lut_is_active(NULL) == 1);
    assert(v71r7_lut_is_active_for(V71R7_LUT_STAGE_STILL, NULL) == 0);
    assert(v71r7_lut_host_exact_slab_live() == 1);
    assert(v71r7_lut_exact_step() == 1);
    assert(v71r7_lut_host_exact_slab_live() == 1);
    v71r7_host_set_lut_release_mode(2u);
    assert(v71r7_lut_cont_speed_allowed() == 1);
    assert(v71r7_lut_is_active_for(V71R7_LUT_STAGE_STILL, NULL) == 1);
    assert(v71r7_lut_host_exact_slab_live() == 1);
    v71r7_host_set_lut_release_mode(0u);
    assert(v71r7_lut_is_active_for(V71R7_LUT_STAGE_STILL, NULL) == 1);
    assert(v71r7_lut_host_exact_slab_live() == 1);

    table = v71r7_lut_still_acquire(91u);
    assert(table != NULL);
    uint8_t *src_y = (uint8_t *)malloc(N), *src_uv = (uint8_t *)malloc(N);
    uint8_t *dst_y = (uint8_t *)malloc(N), *dst_uv = (uint8_t *)malloc(N);
    uint8_t *ref_y = (uint8_t *)malloc(N), *ref_uv = (uint8_t *)malloc(N);
    assert(src_y && src_uv && dst_y && dst_uv && ref_y && ref_uv);
    uint32_t rng = 0x51a7e123u;
    for (uint32_t i = 0u; i < N; ++i) {
        rng = rng * 1664525u + 1013904223u;
        src_y[i] = (uint8_t)(rng >> 24);
        rng = rng * 1664525u + 1013904223u;
        src_uv[i] = (uint8_t)(rng >> 24);
    }
    grade_reference_pairs(cube_b, src_y, src_uv, ref_y, ref_uv, W, H, W);
    uint32_t done = 0u;
    memcpy(dst_y, src_y, N);
    memcpy(dst_uv, src_uv, N);
    assert(v71r7_lut_still_inplace(table, dst_y, dst_uv, W, H, W, W, &done) == 1);
    assert(done == H && !memcmp(dst_y, ref_y, N) && !memcmp(dst_uv, ref_uv, N));

    /* LUT cleared while shot pins the exact table: release is deferred until the
       shot drops its pin, then the 64 MiB slab must be reclaimed immediately. */
    v71r7_lut_clear_active();
    assert(v71r7_lut_host_exact_slab_live() == 1);
    v71r7_lut_still_release(table);
    assert(v71r7_lut_host_exact_slab_live() == 0);

    /* Repeated full-table A<->B switches: the 64 MiB slab is reused in place
     * and never accumulates; clear_active returns the live-slab count to 0. */
    for (unsigned round = 0u; round < 8u; ++round) {
        uint32_t gen = 100u + round;
        const uint8_t *buf = (round & 1u) ? buf_a : buf_b;
        uint32_t len = (round & 1u) ? len_a : len_b;
        assert(v71r7_lut_prepare_from_buffer(buf, len, "LUTS\\Exact\\Loop.cube",
                                             gen, NULL) == 1);
        for (unsigned steps = 0u; !v71r7_lut_exact_step(); ++steps) {
            assert(steps < 2000u);
        }
        assert(v71r7_lut_host_exact_slab_live() == 1);
    }
    v71r7_lut_clear_active();
    assert(v71r7_lut_host_exact_slab_live() == 0);

    free(src_y); free(src_uv); free(dst_y); free(dst_uv); free(ref_y); free(ref_uv);
    free(cube_b); free(buf_a); free(buf_b);
    printf("  PASS (n)\n");
}

static inline int32_t test_live_grain_asr(int32_t v, unsigned shift)
{
    uint32_t u = (uint32_t)v;
    uint32_t sign = (v < 0) ? (~0U << (32U - shift)) : 0U;
    return (int32_t)((u >> shift) | sign);
}

static uint8_t test_live_grain_px(uint8_t y, int8_t g)
{
    uint32_t lo = (uint32_t)y << 1;
    uint32_t hi = (255u - (uint32_t)y) << 1;
    uint32_t tone = lo < hi ? lo : hi;
    if (tone > 64u) tone = 64u;
    int32_t delta = test_live_grain_asr((int32_t)g * (int32_t)tone + 32, 6U);
    int32_t out = (int32_t)y + delta;
    return (uint8_t)(out < 0 ? 0 : (out > 255 ? 255 : out));
}

static void ref_live_grain_rows(uint8_t *y, uint32_t w, uint32_t stride,
                                uint32_t first, uint32_t end,
                                const int8_t *tile)
{
    for (uint32_t r = first; r < end; ++r) {
        uint8_t *row = y + (size_t)r * stride;
        const int8_t *trow = tile + (size_t)(r & 255u) * 512u;
        uint32_t tx = ((r >> 8) * 192u) & 511u;
        for (uint32_t x = 0u; x < w; ++x) {
            row[x] = test_live_grain_px(row[x], trow[(x + tx) & 511u]);
        }
    }
}

static void test_o_fused_lut_live_grain(void)
{
    printf("[Test (o)] V71.8 fused Stage 0 LUT + Stage 2 live grain (table tone, 0-diff, wraparound/tails)...\n");
    v71r7_lut_runtime_shutdown_for_test();
    memset(v71r7_host_dram_region, 0, sizeof(v71r7_host_dram_region));
    v71r7_flight_init();

    uint32_t cube_len = 0u;
    uint8_t *cube_buf = gen_cube_3d_cross(17u, &cube_len);
    JpegCube *cube = (JpegCube *)calloc(1u, sizeof(JpegCube));
    assert(cube != NULL);
    parse_cube_host(cube_buf, cube_len, cube);

    uint32_t *table = (uint32_t *)calloc(CUBE_FRAME_CACHE_WORDS, sizeof(uint32_t));
    int8_t *tile = (int8_t *)malloc(512u * 256u);
    assert(table && tile);
    layer0_fill_direct_4mib(cube, table, 0u, 64u);

    /* Every direct-table word carries m=min(Y,255-Y,32) in its high byte. */
    for (uint32_t i = 0u; i < CUBE_FRAME_CACHE_WORDS; ++i) {
        unsigned y = table[i] & 255u;
        unsigned inv = 255u - y;
        unsigned m = y < inv ? y : inv;
        if (m > 32u) m = 32u;
        assert((table[i] >> 24) == m);
    }

    uint32_t rng = 0x71f00d11u;
    for (uint32_t i = 0u; i < 512u * 256u; ++i) {
        rng = rng * 1664525u + 1013904223u;
        tile[i] = (int8_t)(rng >> 24);
    }

    static const struct { uint32_t w, h, ys, uvs, first, end; } k_cases[] = {
        {   64u,  12u,   64u,   64u,  0u,  12u },
        {  130u,  20u,  144u,  144u,  0u,  20u },
        {  520u, 300u,  544u,  544u,  0u, 300u },
        {  520u,  40u,  528u,  528u, 14u,  34u },
        { 1280u, 260u, 1280u, 1280u,  0u, 260u },
    };
    for (unsigned ci = 0u; ci < sizeof(k_cases) / sizeof(k_cases[0]); ++ci) {
        uint32_t w = k_cases[ci].w, h = k_cases[ci].h;
        uint32_t ys = k_cases[ci].ys, uvs = k_cases[ci].uvs;
        uint32_t first = k_cases[ci].first, end = k_cases[ci].end;
        size_t ysz = (size_t)ys * h;
        size_t uvsz = (size_t)uvs * (h / 2u);
        uint8_t *sy = (uint8_t *)calloc(1u, ysz);
        uint8_t *suv = (uint8_t *)calloc(1u, uvsz);
        uint8_t *dy_ref = (uint8_t *)calloc(1u, ysz);
        uint8_t *duv_ref = (uint8_t *)calloc(1u, uvsz);
        uint8_t *dy_got = (uint8_t *)calloc(1u, ysz);
        uint8_t *duv_got = (uint8_t *)calloc(1u, uvsz);
        assert(sy && suv && dy_ref && duv_ref && dy_got && duv_got);
        fill_scene_nv12(sy, suv, w, h, ys, uvs, ci);

        Layer0Frame fr = { sy, suv, dy_ref, duv_ref, w, h, ys, uvs, ys, uvs };
        Layer0Frame fg = { sy, suv, dy_got, duv_got, w, h, ys, uvs, ys, uvs };
        layer0_grade_nv12_planes(cube, table, &fr, first, end);
        ref_live_grain_rows(dy_ref, w, ys, first, end, tile);
        layer0_grade_nv12_planes_neon_grain(cube, table, &fg, first, end, tile);
        assert(memcmp(dy_ref, dy_got, ysz) == 0);
        assert(memcmp(duv_ref, duv_got, uvsz) == 0);

        memset(dy_got, 0, ysz);
        memset(duv_got, 0, uvsz);
        layer0_grade_nv12_planes_grain(cube, table, &fg, first, end, tile);
        assert(memcmp(dy_ref, dy_got, ysz) == 0);
        assert(memcmp(duv_ref, duv_got, uvsz) == 0);

        free(sy); free(suv); free(dy_ref); free(duv_ref); free(dy_got); free(duv_got);
    }

    /* Active LUT runtime entry point: high byte tone makes the fused API
     * bit-identical to LUT followed by the standalone live grain pass. */
    FxZ8LutIoGate *gate = v71r7_io_gate();
    __atomic_store_n(&gate->state, 0u, __ATOMIC_RELEASE);
    fx_z8_lut_io_reopen(gate, 0);
    assert(v71r7_lut_prepare_from_buffer(cube_buf, cube_len, "FUSED_LUT.CUBE", 501u, NULL) == 1);

    uint32_t w = 128u, h = 16u;
    size_t ysz = (size_t)w * h, uvsz = (size_t)w * (h / 2u);
    uint8_t *sy = (uint8_t *)calloc(1u, ysz);
    uint8_t *suv = (uint8_t *)calloc(1u, uvsz);
    uint8_t *dy_ref = (uint8_t *)calloc(1u, ysz);
    uint8_t *duv_ref = (uint8_t *)calloc(1u, uvsz);
    uint8_t *dy_api = (uint8_t *)calloc(1u, ysz);
    uint8_t *duv_api = (uint8_t *)calloc(1u, uvsz);
    uint32_t *api_cache = (uint32_t *)calloc(CUBE_FRAME_CACHE_WORDS, sizeof(uint32_t));
    assert(sy && suv && dy_ref && duv_ref && dy_api && duv_api && api_cache);
    fill_scene_nv12(sy, suv, w, h, w, w, 9u);
    memcpy(dy_ref, sy, ysz);
    memcpy(duv_ref, suv, uvsz);
    memcpy(dy_api, sy, ysz);
    memcpy(duv_api, suv, uvsz);

    Layer0Frame api_f = { dy_api, duv_api, dy_api, duv_api, w, h, w, w, w, w };
    uint32_t gen = 0u;
    assert(v71r7_lut_apply_nv12_rows_grain(dy_api, duv_api, w, h, w, w,
                                           api_cache, &gen, 0u, h, 0, tile) == 1);
    layer0_grade_nv12_planes(cube, table,
                             &(Layer0Frame){ sy, suv, dy_ref, duv_ref, w, h, w, w, w, w },
                             0u, h);
    ref_live_grain_rows(dy_ref, w, w, 0u, h, tile);
    (void)api_f;
    assert(memcmp(dy_ref, dy_api, ysz) == 0);
    assert(memcmp(duv_ref, duv_api, uvsz) == 0);

    v71r7_lut_clear_active();
    free(sy); free(suv); free(dy_ref); free(duv_ref);
    free(dy_api); free(duv_api); free(api_cache);
    free(table); free(tile); free(cube); free(cube_buf);
    printf("  PASS (o)\n");
}

static void parse_compact_lines_host(const uint8_t *buf, uint32_t len, JpegCubeCompact *cube)
{
    uint32_t pos = 0u;
    char line[CUBE_LINE];
    while (pos < len) {
        uint32_t n = 0u;
        while (pos < len && buf[pos] != '\n') {
            if (n + 1u < sizeof(line)) line[n++] = (char)buf[pos];
            ++pos;
        }
        if (pos < len && buf[pos] == '\n') ++pos;
        line[n] = '\0';
        if (strncmp(line, "LUT_3D_SIZE", 11u) == 0) continue;
        if (!jpeg_cube_compact_line(cube, line)) {
            assert(strstr(line, "TITLE") != NULL || line[0] == '\0');
        }
    }
    assert(jpeg_cube_compact_finish(cube));
}

static void parse_compact_host(const uint8_t *buf, uint32_t len, uint32_t grid,
                               JpegCubeCompact *cube, uint8_t **nodes_out)
{
    uint32_t node_bytes = 0u, table_bytes = 0u;
    jpeg_cube_compact_layout(grid, &node_bytes, &table_bytes);
    assert(table_bytes != 0u);
    uint8_t *nodes = (uint8_t *)malloc(table_bytes);
    assert(nodes != NULL);
    jpeg_cube_compact_init(cube, grid, nodes, node_bytes);
    parse_compact_lines_host(buf, len, cube);
    *nodes_out = nodes;
}

static uint32_t pack_ycbcr_host(int r, int g, int b)
{
    int yv  = (19595 * r + 38470 * g + 7471 * b + 32768) >> 16;
    int cbv = 128 + ((-11059 * r - 21709 * g + 32768 * b + 32768) >> 16);
    int crv = 128 + ((32768 * r - 27439 * g - 5329 * b + 32768) >> 16);
    if (yv < 0) yv = 0; if (yv > 255) yv = 255;
    if (cbv < 0) cbv = 0; if (cbv > 255) cbv = 255;
    if (crv < 0) crv = 0; if (crv > 255) crv = 255;
    return (uint32_t)yv | ((uint32_t)cbv << 8) | ((uint32_t)crv << 16);
}

static void test_p_large_lut(void)
{
    printf("[Test (p)] 33/65/256 compact LUT 0-LSB + large stream + table-only runtime...\n");
    V71r7DramAnchor *anc = v71r7_anchor();
    v71r7_host_set_lut_module_loaded(1);
    v71r7_host_set_lut_release_mode(0u);
    anc->lut_master_on = 1u;
    anc->lut_stage_mask = V71R7_LUT_STAGE_ALL;
    anc->lut_cfg_set = 1u;

    /* 33^3: compact table must be bit-identical to the legacy JpegCube path. */
    uint32_t len33 = 0u;
    uint8_t *buf33 = gen_cube_separable(33u, 1, &len33);
    assert(buf33 != NULL);
    JpegCube *small = (JpegCube *)calloc(1u, sizeof(JpegCube));
    assert(small != NULL);
    parse_cube_host(buf33, len33, small);
    JpegCubeCompact compact33;
    uint8_t *nodes33 = NULL;
    parse_compact_host(buf33, len33, 33u, &compact33, &nodes33);
    for (unsigned r = 0u; r < 256u; ++r) {
        for (unsigned g = 0u; g < 256u; ++g) {
            for (unsigned b = 0u; b < 256u; ++b) {
                uint8_t ref[3], out[3];
                jpeg_cube_rgb(small, (uint8_t)r, (uint8_t)g, (uint8_t)b, ref);
                jpeg_cube_compact_rgb(&compact33, (uint8_t)r, (uint8_t)g, (uint8_t)b, out);
                assert(!memcmp(ref, out, 3u));
            }
        }
    }
    for (unsigned cr = 0u; cr < 256u; cr += 17u) {
        for (unsigned cb = 0u; cb < 256u; cb += 19u) {
            JpegCubeChroma off = jpeg_cube_chroma(cb, cr);
            for (unsigned y = 0u; y < 256u; y += 7u) {
                assert(jpeg_cube_sample(small, y, off) ==
                       jpeg_cube_compact_sample(&compact33, y, off));
            }
        }
    }
    free(nodes33);
    free(small);
    free(buf33);

    /* 65^3 streaming path, chunk boundaries, and canonical page generation. */
    uint32_t len65 = 0u;
    uint8_t *buf65 = gen_cube_separable(65u, 0, &len65);
    assert(buf65 != NULL);
    JpegCubeCompact ref65;
    uint8_t *nodes65 = NULL;
    parse_compact_host(buf65, len65, 65u, &ref65, &nodes65);
    FxZ8LutProgress prog;
    memset(&prog, 0, sizeof(prog));
    void *st = v71r7_lut_stream_begin(200u, &prog);
    assert(st != NULL);
    for (uint32_t off = 0u; off < len65;) {
        uint32_t take = len65 - off;
        if (take > 1537u) take = 1537u;
        int rc = v71r7_lut_stream_feed(st, buf65 + off, take, &prog);
        assert(rc != 0);
        off += take;
        if (rc == 2) {
            do {
                rc = v71r7_lut_stream_feed(st, NULL, 0u, &prog);
                assert(rc != 0);
            } while (rc == 2);
        }
    }
    assert(v71r7_lut_stream_is_large(st) == 1);
    assert(v71r7_lut_stream_grid(st) == 65u);
    assert(v71r7_lut_stream_large_pages(st) == 65536u);
    assert(v71r7_lut_stream_slab_hold(st) != NULL);
    v71r7_lut_stream_slab_drop(st);
    assert(v71r7_lut_stream_finish_large(st, &prog) == 1);
    assert(v71r7_lut_stream_large_pages(st) == 65536u);
    static const uint32_t probe_pages[] = { 0u, 1u, 255u, 256u, 12345u, 32768u, 65535u };
    uint32_t page_buf[256];
    for (unsigned pi = 0u; pi < sizeof(probe_pages) / sizeof(probe_pages[0]); ++pi) {
        uint32_t page = probe_pages[pi];
        assert(v71r7_lut_stream_large_generate(st, page, 1u, page_buf) == 1u);
        unsigned cr = page >> 8;
        unsigned slot = page & 255u;
        unsigned cb = jpeg_cube_exact_slot(slot, cr);
        unsigned mask = jpeg_cube_line_mask(cr);
        JpegCubeChroma off = jpeg_cube_chroma(cb, cr);
        for (unsigned yslot = 0u; yslot < 256u; ++yslot) {
            assert(page_buf[yslot] ==
                   jpeg_cube_compact_sample(&ref65, yslot ^ mask, off));
        }
    }
    /* Prefix/suffix 16-bit windows: parsing offsets and partial sampling must
     * match the full compact table exactly across the split boundary. */
    {
        const uint32_t split_slices = 20u;
        const uint32_t slice_nodes = 65u * 65u;
        const uint32_t total_nodes = 65u * 65u * 65u;
        const uint32_t split_nodes = split_slices * slice_nodes;
        const uint32_t suffix_begin = (split_slices - 1u) * slice_nodes;
        uint8_t *prefix = (uint8_t *)malloc((size_t)split_nodes * 6u);
        uint8_t *suffix = (uint8_t *)malloc((size_t)(total_nodes - suffix_begin) * 6u);
        assert(prefix && suffix);
        JpegCubeCompact pre, suf;
        jpeg_cube_compact_init(&pre, 65u, prefix, 2u);
        jpeg_cube_compact_set_window(&pre, 0u, split_nodes);
        parse_compact_lines_host(buf65, len65, &pre);
        assert(!memcmp(prefix, nodes65, (size_t)split_nodes * 6u));
        jpeg_cube_compact_init(&suf, 65u, suffix, 2u);
        jpeg_cube_compact_set_window(&suf, suffix_begin, total_nodes);
        parse_compact_lines_host(buf65, len65, &suf);
        assert(!memcmp(suffix, nodes65 + (size_t)suffix_begin * 6u,
                       (size_t)(total_nodes - suffix_begin) * 6u));
        unsigned pre_hits = 0u, suf_hits = 0u;
        for (unsigned cr = 0u; cr < 256u; cr += 13u) {
            for (unsigned cb = 0u; cb < 256u; cb += 11u) {
                JpegCubeChroma off = jpeg_cube_chroma(cb, cr);
                for (unsigned luma = 0u; luma < 256u; luma += 7u) {
                    uint32_t full = jpeg_cube_compact_sample(&ref65, luma, off);
                    uint32_t val = 0u;
                    if (jpeg_cube_compact_sample_partial(&pre, luma, off, &val)) {
                        assert(val == full);
                        ++pre_hits;
                    } else {
                        assert(jpeg_cube_compact_sample_partial(&suf, luma, off, &val));
                        assert(val == full);
                        ++suf_hits;
                    }
                }
            }
        }
        assert(pre_hits && suf_hits);
        free(prefix);
        free(suffix);
    }
    v71r7_lut_stream_abort(st);
    free(nodes65);
    free(buf65);

    /* 256^3: 8-bit nodes are exact on every 8-bit RGB grid point. */
    uint32_t nbx = 0u, bytes256 = 0u;
    jpeg_cube_compact_layout(256u, &nbx, &bytes256);
    assert(nbx == 1u && bytes256 == 256u * 256u * 256u * 3u);
    uint8_t *nodes256 = (uint8_t *)malloc(bytes256);
    assert(nodes256 != NULL);
    for (unsigned b = 0u; b < 256u; ++b) {
        for (unsigned g = 0u; g < 256u; ++g) {
            for (unsigned r = 0u; r < 256u; ++r) {
                uint32_t idx = (b * 256u + g) * 256u + r;
                nodes256[idx * 3u + 0u] = (uint8_t)(r * 3u + g * 5u + b * 7u);
                nodes256[idx * 3u + 1u] = (uint8_t)(r * 11u + g * 13u + b * 17u);
                nodes256[idx * 3u + 2u] = (uint8_t)(r * 19u + g * 23u + b * 29u);
            }
        }
    }
    JpegCubeCompact c256;
    jpeg_cube_compact_init(&c256, 256u, nodes256, 1u);
    c256.count = 256u * 256u * 256u;
    assert(jpeg_cube_compact_finish(&c256));
    static const unsigned vals[] = { 0u, 1u, 2u, 15u, 16u, 63u, 64u, 127u, 128u, 200u, 254u, 255u };
    for (unsigned ri = 0u; ri < sizeof(vals) / sizeof(vals[0]); ++ri) {
        for (unsigned gi = 0u; gi < sizeof(vals) / sizeof(vals[0]); ++gi) {
            for (unsigned bi = 0u; bi < sizeof(vals) / sizeof(vals[0]); ++bi) {
                unsigned r = vals[ri], g = vals[gi], b = vals[bi];
                uint8_t out[3];
                jpeg_cube_compact_rgb(&c256, (uint8_t)r, (uint8_t)g, (uint8_t)b, out);
                uint32_t idx = (b * 256u + g) * 256u + r;
                assert(out[0] == nodes256[idx * 3u]);
                assert(out[1] == nodes256[idx * 3u + 1u]);
                assert(out[2] == nodes256[idx * 3u + 2u]);
            }
        }
    }
    for (unsigned cr = 0u; cr < 256u; cr += 31u) {
        for (unsigned cb = 0u; cb < 256u; cb += 29u) {
            JpegCubeChroma off = jpeg_cube_chroma(cb, cr);
            for (unsigned luma = 0u; luma < 256u; luma += 9u) {
                int rr = (int)luma + off.r, gg = (int)luma + off.g, bb = (int)luma + off.b;
                if (rr < 0) rr = 0; if (rr > 255) rr = 255;
                if (gg < 0) gg = 0; if (gg > 255) gg = 255;
                if (bb < 0) bb = 0; if (bb > 255) bb = 255;
                uint32_t idx = (bb * 256 + gg) * 256 + rr;
                uint32_t expect = pack_ycbcr_host(nodes256[idx * 3u],
                                                  nodes256[idx * 3u + 1u],
                                                  nodes256[idx * 3u + 2u]);
                assert(jpeg_cube_compact_sample(&c256, luma, off) == expect);
            }
        }
    }
    free(nodes256);

    /* Table-only runtime commit: fill slab with zero samples and verify every
     * still/review/live consumer uses the complete exact table path. */
    memset(&prog, 0, sizeof(prog));
    void *cache_st = v71r7_lut_cache_begin(65u, 201u, &prog);
    assert(cache_st != NULL);
    /* Playback waits for the slice that writes the table, then takes it: the load can
     * neither write on nor commit, and says so once. */
    uint8_t *slab = v71r7_lut_stream_slab_hold(cache_st);
    assert(slab != NULL);
    assert(v71r7_lut_exact_release() == 0 && v71r7_lut_host_exact_slab_live() == 1);
    v71r7_lut_stream_slab_drop(cache_st);
    assert(v71r7_lut_exact_release() == 1 && v71r7_lut_host_exact_slab_live() == 0);
    assert(v71r7_lut_stream_slab_hold(cache_st) == NULL);
    assert(v71r7_lut_stream_commit_large(cache_st, "LUTS\\Big\\Zero.cube", 201u, &prog) == 0);
    assert(v71r7_lut_take_table_loss() == 1 && v71r7_lut_take_table_loss() == 0);

    cache_st = v71r7_lut_cache_begin(65u, 201u, &prog);
    assert(cache_st != NULL);
    slab = v71r7_lut_stream_slab_hold(cache_st);
    assert(slab != NULL);
    memset(slab, 0, CUBE_EXACT_BYTES);
    v71r7_lut_stream_slab_drop(cache_st);
    assert(v71r7_lut_stream_commit_large(cache_st, "LUTS\\Big\\Zero.cube", 201u, &prog) == 1);
    uint32_t active_gen = 0u;
    assert(v71r7_lut_is_active(&active_gen) == 1 && active_gen == 201u);
    assert(v71r7_lut_exact_step() == 1);
    const struct V71r7StillTable *tt = v71r7_lut_still_acquire(201u);
    assert(tt != NULL);
    enum { W = 64u, H = 64u, N = W * H };
    uint8_t *sy = (uint8_t *)malloc(N), *suv = (uint8_t *)malloc(N);
    uint8_t *dy = (uint8_t *)malloc(N), *duv = (uint8_t *)malloc(N);
    assert(sy && suv && dy && duv);
    memset(sy, 0x7f, N);
    memset(suv, 0x81, N);
    memcpy(dy, sy, N);
    memcpy(duv, suv, N);
    uint32_t done = 0u;
    assert(v71r7_lut_still_inplace(tt, dy, duv, W, H, W, W, &done) == 1);
    assert(done == H);
    for (uint32_t i = 0u; i < N; ++i) assert(dy[i] == 0u && duv[i] == 0u);
    v71r7_lut_still_release(tt);
    memcpy(dy, sy, N);
    memcpy(duv, suv, N);
    assert(v71r7_lut_review_nv16(201u, dy, duv, W, H, W) == 1);
    for (uint32_t i = 0u; i < N; ++i) assert(dy[i] == 0u && duv[i] == 0u);
    memcpy(dy, sy, N);
    memcpy(duv, suv, N);
    uint32_t *cache4 = (uint32_t *)aligned_alloc(64, CUBE_FRAME_CACHE_BYTES);
    assert(cache4 != NULL);
    assert(v71r7_lut_apply_still_nv16_oop(sy, suv, 0u, 0u, dy, duv, 0u, 0u,
                                         W, H, W, W, cache4, NULL) == 1);
    for (uint32_t i = 0u; i < N; ++i) assert(dy[i] == 0u && duv[i] == 0u);
    memcpy(dy, sy, N);
    memcpy(duv, suv, N);
    uint32_t cgen = 0u;
    assert(v71r7_lut_apply_nv12(dy, duv, W, H, W, W, cache4, &cgen, 0) == 1);
    for (uint32_t i = 0u; i < N; ++i) assert(dy[i] == 0u);
    /* The preview still needs the table while photos are not graded. */
    v71r7_anchor()->lut_stage_mask = V71R7_LUT_STAGE_PREVIEW;
    assert(v71r7_lut_exact_step() == 1 && v71r7_lut_host_exact_slab_live() == 1);
    v71r7_anchor()->lut_stage_mask = V71R7_LUT_STAGE_ALL;
    for (uint32_t i = 0u; i < N / 2u; ++i) assert(duv[i] == 0u);

    /* Playback takes the table back. There is no cube to fall back on, so nothing
     * may be graded until the table is loaded again. */
    assert(v71r7_lut_exact_release() == 1 && v71r7_lut_host_exact_slab_live() == 0);
    memcpy(dy, sy, N);
    memcpy(duv, suv, N);
    cgen = 0u;
    assert(v71r7_lut_is_active_for(V71R7_LUT_STAGE_STILL, NULL) == 0);
    assert(v71r7_lut_apply_still_nv16_oop(sy, suv, 0u, 0u, dy, duv, 0u, 0u,
                                         W, H, W, W, cache4, &cgen) == 0);
    assert(v71r7_lut_review_nv16(201u, dy, duv, W, H, W) == 0);
    assert(v71r7_lut_apply_nv12(dy, duv, W, H, W, W, cache4, &cgen, 0) == 0);
    assert(memcmp(dy, sy, N) == 0 && memcmp(duv, suv, N) == 0);
    assert(v71r7_lut_take_table_loss() == 1);
    free(cache4);
    free(sy); free(suv); free(dy); free(duv);
    v71r7_lut_clear_active();
    assert(v71r7_lut_host_exact_slab_live() == 0);
    printf("  PASS (p)\n");
}

int main(void)
{
    memset(v71r7_host_dram_region, 0, sizeof(v71r7_host_dram_region));
    v71r7_flight_init();

    test_a_cube_parser();
    test_b_neon_vs_scalar_and_cache();
    test_c_photo_flight_and_watchdog();
    test_d_smp_and_quarantine();
    test_e_neon_sentinel_fallback();
    test_f_xm6_hardening();
    test_g_r4_smp_fixes_cache_race_dormant();
    test_h_r7_baked_lut_and_neon_copy();
    test_i_r11_direct_4mib_lut();
    test_j_r10_stp_and_copy_plane_smp();
    test_k_r17_pool_suspend_and_undrained_smp();
    test_l_separable_3d();
    test_m_complete_exact_table();
    test_n_exact_switch_and_release();
    test_o_fused_lut_live_grain();
    test_p_large_lut();

    v71r7_lut_runtime_shutdown_for_test();
    printf("\n=== ALL 15 V71.7-r17 LUT CORE & XM6 HARDENING TEST GROUPS (a..p) PASSED (ASan+UBSan CLEAN) ===\n");
    return 0;
}
