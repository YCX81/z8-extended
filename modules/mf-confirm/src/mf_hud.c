/* SPDX-License-Identifier: GPL-3.0-only
 * Pure-integer Dual-Style Radial Focus Guide (Canon EOS R & Focus Ring Turn Hint),
 * and Nikon Focus-Distance-style Sharpness Peak Bar with left waveform icon
 * + RGBA8 sprite / FxScene composer.
 * Zero FP, zero SIMD, zero writable .data.
 */
#include "mf_hud.h"

/* Exact 1-degree sine LUT in Q14 (sin(deg) * 16384), 0..90 deg (182 B in .rodata). */
static const int16_t k_sin_q14[91] = {
        0,   286,   572,   857,  1143,  1428,  1713,  1997,  2280,  2563,
     2845,  3126,  3406,  3686,  3964,  4240,  4516,  4790,  5063,  5334,
     5604,  5872,  6138,  6402,  6664,  6924,  7182,  7438,  7692,  7943,
     8192,  8438,  8682,  8923,  9162,  9397,  9630,  9860, 10087, 10311,
    10531, 10749, 10963, 11174, 11381, 11585, 11786, 11982, 12176, 12365,
    12551, 12733, 12911, 13085, 13255, 13421, 13583, 13741, 13894, 14044,
    14189, 14330, 14466, 14598, 14726, 14849, 14968, 15082, 15191, 15296,
    15396, 15491, 15582, 15668, 15749, 15826, 15897, 15964, 16026, 16083,
    16135, 16182, 16225, 16262, 16294, 16322, 16344, 16362, 16374, 16382,
    16384
};

/* Pixel-symmetric Option A sharp focus-peak waveform icon bitmaps (.rodata).
 * Flat 2 px wings align pixel-for-pixel with the U-bracket bottom rail
 * (LCD y=11..12, EVF y=15..16) and leave a full 2 px margin on all sides for
 * the 2 px pure-black outer halo. */
static const uint32_t k_peak_icon_lcd[16] = {
    0x000000u, /* y= 0 */
    0x000000u, /* y= 1 */
    0x000600u, /* y= 2: .........##......... */
    0x000600u, /* y= 3: .........##......... */
    0x000f00u, /* y= 4: ........####........ */
    0x000f00u, /* y= 5: ........####........ */
    0x001980u, /* y= 6: .......##..##....... */
    0x001980u, /* y= 7: .......##..##....... */
    0x001980u, /* y= 8: .......##..##....... */
    0x0030c0u, /* y= 9: ......##....##...... */
    0x0030c0u, /* y=10: ......##....##...... */
    0x03e07cu, /* y=11: ..#####......#####.. */
    0x03e07cu, /* y=12: ..#####......#####.. */
    0x000000u, /* y=13 */
    0x000000u, /* y=14 */
    0x000000u  /* y=15 */
};

static const uint32_t k_peak_icon_evf[20] = {
    0x000000u, /* y= 0 */
    0x000000u, /* y= 1 */
    0x000000u, /* y= 2 */
    0x000c00u, /* y= 3: ..........##.......... */
    0x000c00u, /* y= 4: ..........##.......... */
    0x001e00u, /* y= 5: .........####......... */
    0x001e00u, /* y= 6: .........####......... */
    0x001e00u, /* y= 7: .........####......... */
    0x003f00u, /* y= 8: ........######........ */
    0x003300u, /* y= 9: ........##..##........ */
    0x003300u, /* y=10: ........##..##........ */
    0x003300u, /* y=11: ........##..##........ */
    0x006180u, /* y=12: .......##....##....... */
    0x006180u, /* y=13: .......##....##....... */
    0x006180u, /* y=14: .......##....##....... */
    0x0fe1fcu, /* y=15: ..#######....#######.. */
    0x0fe1fcu, /* y=16: ..#######....#######.. */
    0x000000u, /* y=17 */
    0x000000u, /* y=18 */
    0x000000u  /* y=19 */
};

/* Zero-copy sprite bitmap cache for interior focus-box moves (all zero-initialized in .bss). */
typedef struct {
    const uint8_t *buf;
    uint16_t gw;
    uint16_t gh;
    int16_t  lcx;
    int16_t  lcy;
    uint16_t theta_q2; /* Quantized to 0.25 deg (4 = 1.0 deg) */
    uint8_t  style;
    uint8_t  is_evf;
    uint8_t  dir;
    uint8_t  ring_dir;
    uint8_t  valid;
    uint8_t  pad;
} mf_guide_cache_t;

/* Zero-copy sprite bitmap cache for Sharpness Peak Indicator. */
typedef struct {
    const uint8_t *buf;
    uint16_t tw;
    uint16_t th;
    int16_t  fill_px;
    int16_t  peak_px;
    uint8_t  is_evf;
    uint8_t  valid;
    uint8_t  pad[2];
} mf_sharp_cache_t;

static mf_guide_cache_t mf_guide_cache;
static mf_sharp_cache_t mf_sharp_cache;

void mf_hud_invalidate_caches(void)
{
    mf_guide_cache.valid = 0u;
    mf_sharp_cache.valid = 0u;
}

#ifdef V71R7_HOST_TEST
void mf_hud_invalidate_guide_cache(void)
{
    mf_hud_invalidate_caches();
}
#endif

static uint16_t clamp_u16(int32_t v, int32_t lo, int32_t hi)
{
    if (hi < lo) hi = lo;
    if (v < lo) return (uint16_t)lo;
    if (v > hi) return (uint16_t)hi;
    return (uint16_t)v;
}

static uint32_t align4(uint32_t v)
{
    return (v + 3u) & ~3u;
}


static int32_t mf_sin_q14(int32_t deg)
{
    while (deg < 0) deg += 360;
    while (deg >= 360) deg -= 360;
    if (deg <= 90)  return (int32_t)k_sin_q14[deg];
    if (deg <= 180) return (int32_t)k_sin_q14[180 - deg];
    if (deg <= 270) return -(int32_t)k_sin_q14[deg - 180];
    return -(int32_t)k_sin_q14[360 - deg];
}

/* Sub-degree Q4 angle trig via linear interpolation on k_sin_q14[91] (16 = 1.0 deg).
 * Max geometric error at r = 97 px is < 0.008 px, enabling smooth 0.25 deg motion. */
static int32_t mf_sin_q14_q4(int32_t deg_q4)
{
    while (deg_q4 < 0) deg_q4 += 5760;
    while (deg_q4 >= 5760) deg_q4 -= 5760;
    int32_t d0 = deg_q4 >> 4;
    int32_t frac = deg_q4 & 15;
    int32_t s0 = mf_sin_q14(d0);
    if (frac == 0) return s0;
    int32_t s1 = mf_sin_q14(d0 + 1);
    int32_t diff = s1 - s0;
    return s0 + ((diff * frac + (diff >= 0 ? 8 : -8)) / 16);
}

static int32_t mf_cos_q14_q4(int32_t deg_q4)
{
    return mf_sin_q14_q4(deg_q4 + 1440);
}

static uint32_t isqrt_u32(uint32_t v)
{
    uint32_t r = 0u;
    uint32_t bit = 1u << 30;
    while (bit > v) bit >>= 2;
    while (bit != 0u) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return r;
}

static void clear_rgba_buf(uint8_t *pix, uint32_t bytes)
{
    if ((((uintptr_t)pix) & 3u) == 0u && (bytes & 3u) == 0u) {
        uint32_t words = bytes >> 2;
        uint32_t *p32 = (uint32_t *)(void *)pix;
        for (uint32_t i = 0u; i < words; ++i) p32[i] = 0u;
    } else {
        for (uint32_t i = 0u; i < bytes; ++i) pix[i] = 0u;
    }
}

/* Squared Euclidean Q4 distance from (px, py) to segment (ax, ay) -> (ax+ex, ay+ey).
 * Calling isqrt_u32 only on pixels inside the narrow AA border cuts SDF cost ~3x-4x. */
static uint32_t dist_seg_sq_q4(int32_t px, int32_t py,
                               int32_t ax, int32_t ay,
                               int32_t ex, int32_t ey, int32_t len2)
{
    int32_t wx = px - ax, wy = py - ay;
    int32_t dx, dy;
    if (len2 <= 0) {
        dx = wx; dy = wy;
    } else {
        int32_t dot = wx * ex + wy * ey;
        if (dot <= 0) {
            dx = wx; dy = wy;
        } else if (dot >= len2) {
            dx = wx - ex; dy = wy - ey;
        } else {
            int32_t cx = ax + (int32_t)(((int64_t)dot * (int64_t)ex) / (int64_t)len2);
            int32_t cy = ay + (int32_t)(((int64_t)dot * (int64_t)ey) / (int64_t)len2);
            dx = px - cx; dy = py - cy;
        }
    }
    return (uint32_t)(dx * dx + dy * dy);
}


static void put_rgba(uint8_t *img, uint32_t w, uint32_t h,
                     int32_t x, int32_t y, uint32_t rgb, uint8_t a)
{
    if (x < 0 || y < 0 || (uint32_t)x >= w || (uint32_t)y >= h) return;
    uint32_t idx = ((uint32_t)y * w + (uint32_t)x) * 4u;
    img[idx + 0u] = (uint8_t)((rgb >> 16) & 0xFFu);
    img[idx + 1u] = (uint8_t)((rgb >> 8) & 0xFFu);
    img[idx + 2u] = (uint8_t)(rgb & 0xFFu);
    img[idx + 3u] = a;
}

/* Straight-alpha Porter-Duff SRC_OVER composite onto RGBA8 sprite. */
static void blend_rgba(uint8_t *img, uint32_t w, uint32_t h,
                       int32_t x, int32_t y, uint32_t sr, uint32_t sg, uint32_t sb, uint32_t sa)
{
    if (sa == 0u || x < 0 || y < 0 || (uint32_t)x >= w || (uint32_t)y >= h) return;
    uint32_t idx = ((uint32_t)y * w + (uint32_t)x) * 4u;
    uint32_t da = img[idx + 3u];
    if (sa == 255u || da == 0u) {
        img[idx + 0u] = (uint8_t)sr;
        img[idx + 1u] = (uint8_t)sg;
        img[idx + 2u] = (uint8_t)sb;
        img[idx + 3u] = (uint8_t)sa;
        return;
    }
    uint32_t inv_sa = 255u - sa;
    uint32_t da_rem = (da * inv_sa + 127u) / 255u;
    uint32_t out_a = sa + da_rem;
    if (out_a == 0u) return;
    uint32_t or_c = (sr * sa + (uint32_t)img[idx + 0u] * da_rem + (out_a >> 1)) / out_a;
    uint32_t og_c = (sg * sa + (uint32_t)img[idx + 1u] * da_rem + (out_a >> 1)) / out_a;
    uint32_t ob_c = (sb * sa + (uint32_t)img[idx + 2u] * da_rem + (out_a >> 1)) / out_a;
    if (or_c > 255u) or_c = 255u;
    if (og_c > 255u) og_c = 255u;
    if (ob_c > 255u) ob_c = 255u;
    if (out_a > 255u) out_a = 255u;
    img[idx + 0u] = (uint8_t)or_c;
    img[idx + 1u] = (uint8_t)og_c;
    img[idx + 2u] = (uint8_t)ob_c;
    img[idx + 3u] = (uint8_t)out_a;
}

static void fill_rect_rgba(uint8_t *img, uint32_t w, uint32_t h,
                           int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                           uint32_t rgb, uint8_t a)
{
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int32_t)w) x1 = (int32_t)w;
    if (y1 > (int32_t)h) y1 = (int32_t)h;
    for (int32_t y = y0; y < y1; ++y) {
        for (int32_t x = x0; x < x1; ++x) {
            put_rgba(img, w, h, x, y, rgb, a);
        }
    }
}

/* Pure-integer Euclidean SDF antialiased radial triangle with 2 px rounded pure-black stroke.
 * angle_q4: Q4 degrees (16 = 1 deg; 0 = 12 o'clock, +1440 = 3 o'clock, 2880 = 6 o'clock).
 * Radii and half_w are in Q4 subpixels (16 = 1 px). */
static __attribute__((noinline)) void draw_aa_radial_tri(
    uint8_t *img, uint32_t w, uint32_t h,
    int32_t cx, int32_t cy,
    int32_t angle_q4, int32_t r_tip_q4, int32_t r_base_q4, int32_t half_w_q4,
    uint32_t fill_rgb, int32_t ow_px)
{
    int32_t ux = mf_sin_q14_q4(angle_q4);
    int32_t uy = -mf_cos_q14_q4(angle_q4);
    int32_t tx = mf_cos_q14_q4(angle_q4);
    int32_t ty = mf_sin_q14_q4(angle_q4);

    int32_t cx_q4 = cx * 16 + 8;
    int32_t cy_q4 = cy * 16 + 8;

    int32_t vx[3], vy[3];
    vx[0] = cx_q4 + (ux * r_tip_q4) / 16384;
    vy[0] = cy_q4 + (uy * r_tip_q4) / 16384;
    vx[1] = cx_q4 + (ux * r_base_q4 - tx * half_w_q4) / 16384;
    vy[1] = cy_q4 + (uy * r_base_q4 - ty * half_w_q4) / 16384;
    vx[2] = cx_q4 + (ux * r_base_q4 + tx * half_w_q4) / 16384;
    vy[2] = cy_q4 + (uy * r_base_q4 + ty * half_w_q4) / 16384;

    /* Ensure positive cross product for inside test */
    int64_t area2 = (int64_t)(vx[1] - vx[0]) * (int64_t)(vy[2] - vy[0]) -
                    (int64_t)(vy[1] - vy[0]) * (int64_t)(vx[2] - vx[0]);
    if (area2 < 0) {
        int32_t txp = vx[1]; vx[1] = vx[2]; vx[2] = txp;
        int32_t typ = vy[1]; vy[1] = vy[2]; vy[2] = typ;
    }

    int32_t e0x = vx[1] - vx[0], e0y = vy[1] - vy[0], len2_0 = e0x * e0x + e0y * e0y;
    int32_t e1x = vx[2] - vx[1], e1y = vy[2] - vy[1], len2_1 = e1x * e1x + e1y * e1y;
    int32_t e2x = vx[0] - vx[2], e2y = vy[0] - vy[2], len2_2 = e2x * e2x + e2y * e2y;

    int32_t minx = vx[0], maxx = vx[0], miny = vy[0], maxy = vy[0];
    for (int i = 1; i < 3; ++i) {
        if (vx[i] < minx) minx = vx[i];
        if (vx[i] > maxx) maxx = vx[i];
        if (vy[i] < miny) miny = vy[i];
        if (vy[i] > maxy) maxy = vy[i];
    }

    int32_t pad = ow_px + 2;
    int32_t x0 = (minx >> 4) - pad;
    int32_t y0 = (miny >> 4) - pad;
    int32_t x1 = (maxx >> 4) + pad + 1;
    int32_t y1 = (maxy >> 4) + pad + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int32_t)w) x1 = (int32_t)w;
    if (y1 > (int32_t)h) y1 = (int32_t)h;

    uint32_t fr = (fill_rgb >> 16) & 0xFFu;
    uint32_t fg = (fill_rgb >> 8) & 0xFFu;
    uint32_t fb = fill_rgb & 0xFFu;
    int32_t ow_q4 = ow_px * 16;
    uint32_t outer_lim_sq = (uint32_t)(ow_q4 + 8) * (uint32_t)(ow_q4 + 8);
    uint32_t inner_str_sq = (ow_q4 > 8) ? (uint32_t)(ow_q4 - 8) * (uint32_t)(ow_q4 - 8) : 0u;

    for (int32_t y = y0; y < y1; ++y) {
        int32_t py = y * 16 + 8;
        for (int32_t x = x0; x < x1; ++x) {
            int32_t px = x * 16 + 8;
            int64_t c0 = (int64_t)e0x * (int64_t)(py - vy[0]) - (int64_t)e0y * (int64_t)(px - vx[0]);
            int64_t c1 = (int64_t)e1x * (int64_t)(py - vy[1]) - (int64_t)e1y * (int64_t)(px - vx[1]);
            int64_t c2 = (int64_t)e2x * (int64_t)(py - vy[2]) - (int64_t)e2y * (int64_t)(px - vx[2]);
            int inside = (c0 >= 0 && c1 >= 0 && c2 >= 0);

            uint32_t d0 = dist_seg_sq_q4(px, py, vx[0], vy[0], e0x, e0y, len2_0);
            uint32_t d1 = dist_seg_sq_q4(px, py, vx[1], vy[1], e1x, e1y, len2_1);
            uint32_t d2 = dist_seg_sq_q4(px, py, vx[2], vy[2], e2x, e2y, len2_2);
            uint32_t md2 = (d0 < d1) ? d0 : d1;
            if (d2 < md2) md2 = d2;

            if (!inside && md2 >= outer_lim_sq) continue;
            if (inside && md2 >= 64u) {
                blend_rgba(img, w, h, x, y, fr, fg, fb, 255u);
                continue;
            }
            if (!inside && md2 >= 64u && md2 <= inner_str_sq) {
                blend_rgba(img, w, h, x, y, 0u, 0u, 0u, 255u);
                continue;
            }

            uint32_t md = isqrt_u32(md2);
            int32_t sd = inside ? -(int32_t)md : (int32_t)md;
            if (sd >= ow_q4 + 8) continue;

            uint32_t out_a;
            if (sd <= ow_q4 - 8) {
                out_a = 255u;
            } else {
                out_a = (uint32_t)(((ow_q4 + 8 - sd) * 255) / 16);
            }

            uint32_t fill_a;
            if (sd <= -8) {
                fill_a = 255u;
            } else if (sd >= 8) {
                fill_a = 0u;
            } else {
                fill_a = (uint32_t)(((8 - sd) * 255) / 16);
            }

            if (out_a == 0u) continue;
            uint32_t sr = (fr * fill_a + (out_a >> 1)) / out_a;
            uint32_t sg = (fg * fill_a + (out_a >> 1)) / out_a;
            uint32_t sb = (fb * fill_a + (out_a >> 1)) / out_a;
            if (sr > 255u) sr = 255u;
            if (sg > 255u) sg = 255u;
            if (sb > 255u) sb = 255u;
            blend_rgba(img, w, h, x, y, sr, sg, sb, out_a);
        }
    }
}

/* Subtle 1 px antialiased circular reference ring with soft dark backing (Mode 2). */
static __attribute__((noinline)) void draw_subtle_ring(
    uint8_t *img, uint32_t w, uint32_t h,
    int32_t cx, int32_t cy, int32_t r_px,
    uint32_t rgb, uint32_t ring_alpha)
{
    int32_t pad = 3;
    int32_t x0 = cx - r_px - pad;
    int32_t y0 = cy - r_px - pad;
    int32_t x1 = cx + r_px + pad + 1;
    int32_t y1 = cy + r_px + pad + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int32_t)w) x1 = (int32_t)w;
    if (y1 > (int32_t)h) y1 = (int32_t)h;

    int32_t r_q4 = r_px * 16;
    int32_t r_min_sq = (r_px - pad > 0) ? ((r_px - pad) * (r_px - pad)) : 0;
    int32_t r_max_sq = (r_px + pad) * (r_px + pad);
    uint32_t fr = (rgb >> 16) & 0xFFu;
    uint32_t fg = (rgb >> 8) & 0xFFu;
    uint32_t fb = rgb & 0xFFu;

    for (int32_t y = y0; y < y1; ++y) {
        int32_t dy = y - cy;
        int32_t dy2 = dy * dy;
        for (int32_t x = x0; x < x1; ++x) {
            int32_t dx = x - cx;
            int32_t d2 = dx * dx + dy2;
            if (d2 < r_min_sq || d2 > r_max_sq) continue;

            int32_t dist_q4 = (int32_t)isqrt_u32((uint32_t)d2 * 256u);
            int32_t err = dist_q4 - r_q4;
            if (err < 0) err = -err;
            if (err >= 32) continue;

            /* Soft 2 px dark shadow (alpha <= 70) + thin 1 px light ring (alpha <= ring_alpha) */
            uint32_t bg_a = (err <= 16) ? 70u : (uint32_t)(((32 - err) * 70) / 16);
            uint32_t fg_a = 0u;
            if (err <= 6) {
                fg_a = ring_alpha;
            } else if (err < 18) {
                fg_a = (uint32_t)(((18 - err) * (int32_t)ring_alpha) / 12);
            }
            uint32_t out_a = fg_a + (bg_a * (255u - fg_a) + 127u) / 255u;
            if (out_a == 0u) continue;
            uint32_t sr = (fr * fg_a + (out_a >> 1)) / out_a;
            uint32_t sg = (fg * fg_a + (out_a >> 1)) / out_a;
            uint32_t sb = (fb * fg_a + (out_a >> 1)) / out_a;
            if (sr > 255u) sr = 255u;
            if (sg > 255u) sg = 255u;
            if (sb > 255u) sb = 255u;
            blend_rgba(img, w, h, x, y, sr, sg, sb, out_a);
        }
    }
}

/* Pure-integer 2 px rounded-octagonal outlined peak waveform icon drawer. */
static void draw_peak_icon_outlined(uint8_t *img, uint32_t w, uint32_t h,
                                    uint8_t is_evf)
{
    const uint32_t *rows = is_evf ? k_peak_icon_evf : k_peak_icon_lcd;
    int32_t iw = is_evf ? 22 : 20;
    int32_t ih = is_evf ? 20 : 16;

    /* Pass 1: 2 px pure-black outer halo (dx^2 + dy^2 <= 5) */
    for (int32_t y = 0; y < ih; ++y) {
        uint32_t m = rows[y];
        if (!m) continue;
        for (int32_t x = 0; x < iw; ++x) {
            if (((m >> (uint32_t)x) & 1u) == 0u) continue;
            for (int32_t dy = -2; dy <= 2; ++dy) {
                for (int32_t dx = -2; dx <= 2; ++dx) {
                    if (dx * dx + dy * dy <= 5) {
                        put_rgba(img, w, h, x + dx, y + dy, MF_RGB_BAR_OUTLINE, 0xFFu);
                    }
                }
            }
        }
    }
    /* Pass 2: Pure-white waveform foreground */
    for (int32_t y = 0; y < ih; ++y) {
        uint32_t m = rows[y];
        if (!m) continue;
        for (int32_t x = 0; x < iw; ++x) {
            if (((m >> (uint32_t)x) & 1u) != 0u) {
                put_rgba(img, w, h, x, y, MF_RGB_BAR_FILL, 0xFFu);
            }
        }
    }
}

static uint8_t effective_evf(const mf_hud_input_t *in, uint16_t sw, uint16_t sh)
{
    return (in->is_evf || sw >= 1200u || sh >= 1200u) ? 1u : 0u;
}

void mf_hud_project_af_box(int16_t cx_q12, int16_t cy_q12, int16_t w_q12, int16_t h_q12,
                           uint16_t vw, uint16_t vh, uint8_t cam_pose,
                           uint16_t *out_x, uint16_t *out_y,
                           uint16_t *out_w, uint16_t *out_h)
{
    if (!out_x || !out_y || !out_w || !out_h) return;
    if (vw == 0u || vh == 0u) {
        *out_x = 0u; *out_y = 0u; *out_w = 0u; *out_h = 0u;
        return;
    }

    if (w_q12 <= 0 || h_q12 <= 0 || cx_q12 < 0 || cx_q12 > 4096 || cy_q12 < 0 || cy_q12 > 4096) {
        uint16_t dw = (vw >= 128u) ? 64u : (uint16_t)(vw >> 1);
        uint16_t dh = (vh >= 128u) ? 64u : (uint16_t)(vh >> 1);
        *out_x = (uint16_t)((vw - dw) >> 1);
        *out_y = (uint16_t)((vh - dh) >> 1);
        *out_w = dw;
        *out_h = dh;
        return;
    }

    int32_t pcx = cx_q12;
    int32_t pcy = cy_q12;
    int32_t pw_q = w_q12;
    int32_t ph_q = h_q12;

    if (vw < vh) {
        if (cam_pose == 1u) {
            pcx = cy_q12;
            pcy = 4096 - cx_q12;
        } else {
            pcx = 4096 - cy_q12;
            pcy = cx_q12;
        }
        pw_q = h_q12;
        ph_q = w_q12;
    }

    int32_t pw = (pw_q * (int32_t)vw) / 4096;
    int32_t ph = (ph_q * (int32_t)vh) / 4096;
    if (pw < 24) pw = 24;
    if (ph < 24) ph = 24;
    if (pw > (int32_t)vw) pw = (int32_t)vw;
    if (ph > (int32_t)vh) ph = (int32_t)vh;

    int32_t px = (pcx * (int32_t)vw) / 4096 - (pw >> 1);
    int32_t py = (pcy * (int32_t)vh) / 4096 - (ph >> 1);
    *out_x = clamp_u16(px, 0, (int32_t)vw - pw);
    *out_y = clamp_u16(py, 0, (int32_t)vh - ph);
    *out_w = (uint16_t)pw;
    *out_h = (uint16_t)ph;
}

/* Compute exact concentric Focus Guide bounds around focus-box center (clipped to screen). */
static void compute_guide_window(const mf_hud_input_t *in, uint16_t sw, uint16_t sh,
                                 uint8_t is_evf,
                                 int32_t *out_cx, int32_t *out_cy,
                                 uint16_t *out_x, uint16_t *out_y,
                                 uint16_t *out_w, uint16_t *out_h)
{
    int32_t cx = (int32_t)in->box_x + (int32_t)(in->box_w >> 1);
    int32_t cy = (int32_t)in->box_y + (int32_t)(in->box_h >> 1);
    if (in->box_w == 0u || in->box_h == 0u) {
        cx = (int32_t)(sw >> 1);
        cy = (int32_t)(sh >> 1);
    }

    int32_t rx, ry_top, ry_bot;
    if (in->guide_on == MF_GUIDE_STYLE_TURN_HINT) {
        /* Mode 2: R_tip=42/54, L=21/26, ow=2 -> outer=65/82 px */
        int32_t r_out = is_evf ? 84 : 67;
        rx = r_out;
        ry_top = r_out;
        ry_bot = r_out;
    } else {
        /* Mode 1 (Canon): R_orbit=62/78, L=15/19, ow=2 -> outer=79/99 px, upper arc only */
        int32_t r_out = is_evf ? 101 : 81;
        rx = r_out;
        ry_top = r_out;
        ry_bot = 4;
    }

    int32_t x0 = cx - rx;
    int32_t y0 = cy - ry_top;
    int32_t x1 = cx + rx;
    int32_t y1 = cy + ry_bot;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int32_t)sw) x1 = (int32_t)sw;
    if (y1 > (int32_t)sh) y1 = (int32_t)sh;
    if (x1 <= x0) { x0 = 0; x1 = (sw > 4u) ? 4 : (int32_t)sw; }
    if (y1 <= y0) { y0 = 0; y1 = (sh > 4u) ? 4 : (int32_t)sh; }

    if (out_cx) *out_cx = cx;
    if (out_cy) *out_cy = cy;
    *out_x = (uint16_t)x0;
    *out_y = (uint16_t)y0;
    *out_w = (uint16_t)(x1 - x0);
    *out_h = (uint16_t)(y1 - y0);
}

void mf_hud_compute_layout(const mf_hud_input_t *in, mf_hud_layout_t *out)
{
    if (!in || !out) return;
    uint16_t sw = in->screen_w ? in->screen_w : 1024u;
    uint16_t sh = in->screen_h ? in->screen_h : 682u;
    uint8_t is_evf = effective_evf(in, sw, sh);

    /* Unified Photo+Video Sharpness Indicator tucked directly beneath the always-visible
     * top status rows:
     *  - LCD Landscape (720x480):  182x16 @ y=188‰ (90..106),  clears Photo/Video R1-R2 (<=86) & Horizon (>=120)
     *  - LCD Portrait  (480x720):  182x16 @ y=189‰ (136..152) normally (below R1-R3 <=131);
     *                              yields to y=298‰ (214..230) when Face Priority badge (160..203, 144..187) is active
     *  - EVF Landscape (1280x960): 240x20 @ y=113‰ (108..128), clears Std EVF R1-R2 (<=100) & Horizon (>=198)
     *  - EVF Portrait  (960x1280): 240x20 @ y=122‰ (156..176), clears Std EVF R1-R3 (<=148) & Face/S&Q/Horizon */
    uint16_t bar_w    = is_evf ? 210u : 156u;
    uint16_t bar_h    = is_evf ? 18u  : 14u;
    uint16_t icon_w   = is_evf ? 22u  : 20u;
    uint16_t icon_h   = is_evf ? 20u  : 16u;
    uint16_t icon_gap = is_evf ? 8u   : 6u;

    uint16_t total_w = 0u;
    uint16_t total_h = 0u;
    if (in->sharp_on) {
        total_w = (uint16_t)(icon_w + icon_gap + bar_w);
        total_h = (icon_h > bar_h) ? icon_h : bar_h;
    }
    if (total_w > sw) total_w = sw;
    if (in->sharp_on && total_w > (uint16_t)(icon_w + icon_gap)) {
        uint16_t max_bw = (uint16_t)(total_w - icon_w - icon_gap);
        if (bar_w > max_bw) bar_w = max_bw;
    }

    int32_t sharp_x = ((int32_t)sw - (int32_t)total_w) / 2;
    int32_t max_sx = (sw > total_w) ? (int32_t)(sw - total_w) : 0;
    int32_t min_sx = (max_sx >= 4) ? 4 : 0;

    uint32_t y_permille;
    if (sw >= sh) {
        y_permille = is_evf ? 113u : 188u; /* EVF 108/960, LCD 90/480 (128/682) */
    } else if (is_evf) {
        y_permille = 122u; /* EVF Portrait 156/1280 */
    } else {
        /* LCD Portrait: 136/720 normally; yield to 214/720 when Face Priority badge is active */
        y_permille = in->face_badge_on ? 298u : 189u;
    }
    int32_t sharp_y = (int32_t)(((uint32_t)sh * y_permille) / 1000u);

    out->sharp_w        = bar_w;
    out->sharp_h        = bar_h;
    out->sharp_total_w  = total_w;
    out->sharp_total_h  = total_h;
    out->sharp_icon_w   = icon_w;
    out->sharp_icon_gap = icon_gap;
    out->sharp_x        = clamp_u16(sharp_x, min_sx, max_sx);
    out->sharp_y        = clamp_u16(sharp_y, 0, (sh > total_h) ? (int32_t)(sh - total_h) : 0);

    /* Concentric Focus Guide window locked to focus-box center (clipped at edges) */
    compute_guide_window(in, sw, sh, is_evf, 0, 0,
                         &out->guide_x, &out->guide_y, &out->guide_w, &out->guide_h);
}

/* Direct Q4 angle mapping (16 = 1.0 deg, zero double-offset):
 * - Canon Style: 9.0..60.0 deg (144..960 Q4, +1.80 px AA clearance at 9.0 deg on LCD)
 * - Turn Hint:   8.0..58.0 deg (128..928 Q4, +2.14 px AA clearance at 8.0 deg on LCD) */
uint16_t mf_hud_spread_to_theta_q4(uint8_t style, uint8_t dir, uint16_t spread_q12)
{
    if (dir == MF_GUIDE_DIR_IN_FOCUS) return 0u;
    if (spread_q12 > 4096u) spread_q12 = 4096u;
    if (style == MF_GUIDE_STYLE_TURN_HINT) {
        if (dir == MF_GUIDE_DIR_NONE) return 928u; /* 58.0 deg */
        return (uint16_t)(128u + (((uint32_t)spread_q12 * 800u + 2048u) / 4096u));
    }
    if (dir == MF_GUIDE_DIR_NONE) return 960u; /* 60.0 deg */
    return (uint16_t)(144u + (((uint32_t)spread_q12 * 816u + 2048u) / 4096u));
}

/* Resolve quantized 0.25-deg display angle (Q2: 4 = 1.0 deg). */
static uint16_t mf_guide_resolve_theta_q2(uint8_t style, uint8_t dir,
                                          const mf_guide_snapshot_t *snap)
{
    if (dir == MF_GUIDE_DIR_IN_FOCUS) return 0u;
    if (dir == MF_GUIDE_DIR_NONE) {
        return (style == MF_GUIDE_STYLE_TURN_HINT) ? (58u * 4u) : (60u * 4u);
    }
    uint16_t min_q4 = (style == MF_GUIDE_STYLE_TURN_HINT) ? 128u : 144u;
    uint16_t max_q4 = (style == MF_GUIDE_STYLE_TURN_HINT) ? 928u : 960u;
    uint16_t th_q4;
    if (snap && snap->theta_q4 > 0u) {
        th_q4 = snap->theta_q4;
    } else {
        uint16_t sp_q12 = 0u;
        if (snap) {
            sp_q12 = (snap->spread_q12 > 0u)
                     ? snap->spread_q12
                     : (uint16_t)(((uint32_t)snap->spread_q8 * 4096u + 127u) / 255u);
        }
        th_q4 = mf_hud_spread_to_theta_q4(style, dir, sp_q12);
    }
    if (th_q4 < min_q4) th_q4 = min_q4;
    if (th_q4 > max_q4) th_q4 = max_q4;
    return (uint16_t)((th_q4 + 2u) >> 2);
}

uint32_t mf_hud_dirty_hash(const mf_hud_input_t *in,
                           const mf_guide_snapshot_t *snap,
                           const mf_meter_state_t *meter)
{
    uint32_t h = 2166136261u;
    uint8_t style = in ? in->guide_on : 0u;
    if (in) {
        h = (h ^ in->screen_w) * 16777619u;
        h = (h ^ in->screen_h) * 16777619u;
        h = (h ^ in->is_evf) * 16777619u;
        h = (h ^ in->portrait_rot) * 16777619u;
        h = (h ^ in->box_x) * 16777619u;
        h = (h ^ in->box_y) * 16777619u;
        h = (h ^ in->box_w) * 16777619u;
        h = (h ^ in->box_h) * 16777619u;
        h = (h ^ in->guide_on) * 16777619u;
        h = (h ^ in->sharp_on) * 16777619u;
        h = (h ^ in->ring_dir) * 16777619u;
        h = (h ^ in->face_badge_on) * 16777619u;
    }
    if (snap) {
        uint8_t dir = snap->valid ? (uint8_t)snap->dir : (uint8_t)MF_GUIDE_DIR_NONE;
        uint16_t th_q2 = mf_guide_resolve_theta_q2(style, dir, snap->valid ? snap : 0);
        h = (h ^ snap->valid) * 16777619u;
        h = (h ^ dir) * 16777619u;
        h = (h ^ th_q2) * 16777619u;
    }
    if (meter) {
        h = (h ^ meter->valid) * 16777619u;
        h = (h ^ (meter->fill_q8 >> 1)) * 16777619u;
        h = (h ^ (meter->peak_q8 >> 1)) * 16777619u;
    }
    return h;
}

int mf_hud_compose_guide_sprite(const mf_hud_input_t *in,
                                const mf_guide_snapshot_t *snap,
                                uint8_t *buf, uint32_t cap,
                                uint16_t out_rect[4], uint32_t *out_bytes)
{
    if (!in || !buf || !out_rect || !out_bytes) return 0;
    if (in->screen_w == 0u || in->screen_h == 0u) return 0;
    if (in->guide_on != MF_GUIDE_STYLE_CANON && in->guide_on != MF_GUIDE_STYLE_TURN_HINT) {
        return 0;
    }

    uint8_t is_evf = effective_evf(in, in->screen_w, in->screen_h);
    int32_t cx = 0, cy = 0;
    uint16_t gx = 0u, gy = 0u, gw16 = 0u, gh16 = 0u;
    compute_guide_window(in, in->screen_w, in->screen_h, is_evf,
                         &cx, &cy, &gx, &gy, &gw16, &gh16);
    if (gw16 == 0u || gh16 == 0u) return 0;

    uint32_t gw = gw16;
    uint32_t gh = gh16;
    uint32_t stride = gw * 4u;
    uint32_t img_bytes = stride * gh;
    uint32_t pix_off = align4((uint32_t)sizeof(FxSceneImage));
    if (pix_off + img_bytes > cap) return 0;

    int32_t lcx = cx - (int32_t)gx;
    int32_t lcy = cy - (int32_t)gy;

    uint8_t dir = (snap && snap->valid) ? (uint8_t)snap->dir : (uint8_t)MF_GUIDE_DIR_NONE;
    uint16_t theta_q2 = mf_guide_resolve_theta_q2(in->guide_on, dir, (snap && snap->valid) ? snap : 0);
    int32_t theta_q4 = (int32_t)theta_q2 << 2;

    FxSceneImage hdr = {
        .width = gw, .height = gh, .stride = stride,
        .format = FX_SCENE_RGBA8, .pixels = pix_off, .reserved = 0u
    };
    const uint8_t *hb = (const uint8_t *)&hdr;

    /* Fast path: when only focus-box screen coordinates moved (interior move, same
     * style/direction/0.25-deg-theta/local center) and buf still carries our valid header,
     * reuse the cached RGBA8 bitmap with zero pixel re-rasterization. */
    if (mf_guide_cache.valid &&
        mf_guide_cache.buf == buf &&
        mf_guide_cache.gw == gw16 &&
        mf_guide_cache.gh == gh16 &&
        mf_guide_cache.lcx == (int16_t)lcx &&
        mf_guide_cache.lcy == (int16_t)lcy &&
        mf_guide_cache.style == in->guide_on &&
        mf_guide_cache.is_evf == is_evf &&
        mf_guide_cache.dir == dir &&
        mf_guide_cache.theta_q2 == theta_q2 &&
        (in->guide_on == MF_GUIDE_STYLE_CANON || mf_guide_cache.ring_dir == in->ring_dir)) {
        int hdr_ok = 1;
        for (uint32_t i = 0u; i < (uint32_t)sizeof(hdr); ++i) {
            if (buf[i] != hb[i]) {
                hdr_ok = 0;
                break;
            }
        }
        if (hdr_ok) {
            out_rect[0] = gx;
            out_rect[1] = gy;
            out_rect[2] = gw16;
            out_rect[3] = gh16;
            *out_bytes = pix_off + img_bytes;
            return 1;
        }
    }

    for (uint32_t i = 0u; i < (uint32_t)sizeof(hdr); ++i) buf[i] = hb[i];

    uint8_t *pix = buf + pix_off;
    clear_rgba_buf(pix, img_bytes);

    if (in->guide_on == MF_GUIDE_STYLE_CANON) {
        /* Mode 1: Authentic Canon EOS R radial-orbit 3-pointer guide (L/R = 0.242).
         * Pure optical front/back depth indication (independent of ring_dir). */
        int32_t r_orbit_q4 = (is_evf ? 78 : 62) * 16;
        int32_t len_q4     = (is_evf ? 19 : 15) * 16;
        int32_t hw_q4      = (is_evf ? 80 : 64); /* 5.0 px EVF / 4.0 px LCD half-base */
        int32_t gap_q4     = 24;                 /* 1.5 px tip clearance at orbit */

        if (dir == MF_GUIDE_DIR_IN_FOCUS) {
            /* Opposed tip-to-tip green pointers at 12 o'clock */
            draw_aa_radial_tri(pix, gw, gh, lcx, lcy, 0,
                               r_orbit_q4 + gap_q4, r_orbit_q4 + len_q4, hw_q4,
                               MF_RGB_IN_FOCUS, 2);
            draw_aa_radial_tri(pix, gw, gh, lcx, lcy, 0,
                               r_orbit_q4 - gap_q4, r_orbit_q4 - len_q4, hw_q4,
                               MF_RGB_IN_FOCUS, 2);
        } else if (dir == MF_GUIDE_DIR_FAR) {
            /* Back-focused: middle inner pointing outward, outer pair pointing inward */
            draw_aa_radial_tri(pix, gw, gh, lcx, lcy, 0,
                               r_orbit_q4 - gap_q4, r_orbit_q4 - len_q4, hw_q4,
                               MF_RGB_WHITE, 2);
            draw_aa_radial_tri(pix, gw, gh, lcx, lcy, -theta_q4,
                               r_orbit_q4 + gap_q4, r_orbit_q4 + len_q4, hw_q4,
                               MF_RGB_WHITE, 2);
            draw_aa_radial_tri(pix, gw, gh, lcx, lcy, +theta_q4,
                               r_orbit_q4 + gap_q4, r_orbit_q4 + len_q4, hw_q4,
                               MF_RGB_WHITE, 2);
        } else {
            /* Front-focused (white) OR Searching/Out-of-Range (neutral gray always visible) */
            uint32_t col = (dir == MF_GUIDE_DIR_NEAR) ? MF_RGB_WHITE : MF_RGB_SEARCH;
            int32_t ang_q4 = (dir == MF_GUIDE_DIR_NEAR) ? theta_q4 : (60 * 16);
            draw_aa_radial_tri(pix, gw, gh, lcx, lcy, 0,
                               r_orbit_q4 + gap_q4, r_orbit_q4 + len_q4, hw_q4,
                               col, 2);
            draw_aa_radial_tri(pix, gw, gh, lcx, lcy, -ang_q4,
                               r_orbit_q4 - gap_q4, r_orbit_q4 - len_q4, hw_q4,
                               col, 2);
            draw_aa_radial_tri(pix, gw, gh, lcx, lcy, +ang_q4,
                               r_orbit_q4 - gap_q4, r_orbit_q4 - len_q4, hw_q4,
                               col, 2);
        }
    } else {
        /* Mode 2: Focus Ring Turn Hint — all 3 arrows ALWAYS point radially inward toward
         * focus-box center, with a subtle 1 px translucent reference ring and orange turn hint
         * linked to ring_dir (N / R). */
        int32_t r_tip_q4  = (is_evf ? 54 : 42) * 16;
        int32_t len_q4    = (is_evf ? 26 : 21) * 16;
        int32_t hw_q4     = (is_evf ? 104 : 84); /* 6.5 px EVF / 5.25 px LCD half-base */
        int32_t r_ring_px = is_evf ? 50 : 39;

        uint32_t ring_rgb = (dir == MF_GUIDE_DIR_IN_FOCUS) ? MF_RGB_IN_FOCUS
                          : ((dir == MF_GUIDE_DIR_NONE) ? MF_RGB_SEARCH : MF_RGB_WHITE);
        uint32_t ring_a   = (dir == MF_GUIDE_DIR_IN_FOCUS) ? 135u
                          : ((dir == MF_GUIDE_DIR_NONE) ? 80u : 95u);
        draw_subtle_ring(pix, gw, gh, lcx, lcy, r_ring_px, ring_rgb, ring_a);

        /* Fixed bottom arrow at 6 o'clock pointing inward (up toward center) */
        uint32_t bot_rgb = (dir == MF_GUIDE_DIR_IN_FOCUS) ? MF_RGB_IN_FOCUS
                         : ((dir == MF_GUIDE_DIR_NONE) ? MF_RGB_SEARCH : MF_RGB_WHITE);
        draw_aa_radial_tri(pix, gw, gh, lcx, lcy, 180 * 16,
                           r_tip_q4, r_tip_q4 + len_q4, hw_q4,
                           bot_rgb, 2);

        if (dir == MF_GUIDE_DIR_IN_FOCUS) {
            /* Converged top arrow at 12 o'clock in bright green */
            draw_aa_radial_tri(pix, gw, gh, lcx, lcy, 0,
                               r_tip_q4, r_tip_q4 + len_q4, hw_q4,
                               MF_RGB_IN_FOCUS, 2);
        } else if (dir == MF_GUIDE_DIR_NONE) {
            /* Searching / out of range: symmetric neutral gray */
            draw_aa_radial_tri(pix, gw, gh, lcx, lcy, -(58 * 16),
                               r_tip_q4, r_tip_q4 + len_q4, hw_q4,
                               MF_RGB_SEARCH, 2);
            draw_aa_radial_tri(pix, gw, gh, lcx, lcy, +(58 * 16),
                               r_tip_q4, r_tip_q4 + len_q4, hw_q4,
                               MF_RGB_SEARCH, 2);
        } else {
            /* Active directional turn hint linked with effective ring_dir (0=N, 1=R).
             * Nikon native standard (N, f8 OFF): viewed from behind the camera,
             *   clockwise (top->right) = focus farther (infinity),
             *   counter-clockwise (top->left) = focus closer (MFD).
             * Highlight convention: turn_cw == 1 highlights LEFT arrow ORANGE (RIGHT stays WHITE). */
            int turn_cw = (dir == MF_GUIDE_DIR_NEAR)
                          ? ((in->ring_dir == 0u) ? 1 : 0)
                          : ((in->ring_dir == 0u) ? 0 : 1);
            uint32_t left_rgb  = turn_cw ? MF_RGB_AMBER : MF_RGB_WHITE;
            uint32_t right_rgb = turn_cw ? MF_RGB_WHITE : MF_RGB_AMBER;

            draw_aa_radial_tri(pix, gw, gh, lcx, lcy, -theta_q4,
                               r_tip_q4, r_tip_q4 + len_q4, hw_q4,
                               left_rgb, 2);
            draw_aa_radial_tri(pix, gw, gh, lcx, lcy, +theta_q4,
                               r_tip_q4, r_tip_q4 + len_q4, hw_q4,
                               right_rgb, 2);
        }
    }

    mf_guide_cache.buf      = buf;
    mf_guide_cache.gw       = gw16;
    mf_guide_cache.gh       = gh16;
    mf_guide_cache.lcx      = (int16_t)lcx;
    mf_guide_cache.lcy      = (int16_t)lcy;
    mf_guide_cache.theta_q2 = theta_q2;
    mf_guide_cache.style    = in->guide_on;
    mf_guide_cache.is_evf   = is_evf;
    mf_guide_cache.dir      = dir;
    mf_guide_cache.ring_dir = in->ring_dir;
    mf_guide_cache.valid    = 1u;

    out_rect[0] = gx;
    out_rect[1] = gy;
    out_rect[2] = gw16;
    out_rect[3] = gh16;
    *out_bytes = pix_off + img_bytes;
    return 1;
}

int mf_hud_compose_sharp_sprite(const mf_hud_input_t *in,
                                const mf_meter_state_t *meter,
                                uint8_t *buf, uint32_t cap,
                                uint16_t out_rect[4], uint32_t *out_bytes)
{
    if (!in || !buf || !out_rect || !out_bytes) return 0;
    if (in->screen_w == 0u || in->screen_h == 0u) return 0;

    if (!in->sharp_on || !meter || !meter->valid) return 0;

    mf_hud_input_t adj = *in;
    adj.sharp_on = 1u;
    mf_hud_layout_t lay;
    mf_hud_compute_layout(&adj, &lay);

    uint32_t tw = lay.sharp_total_w;
    uint32_t th = lay.sharp_total_h;
    if (tw == 0u || th == 0u) return 0;
    if ((uint32_t)lay.sharp_x + tw > in->screen_w ||
        (uint32_t)lay.sharp_y + th > in->screen_h) {
        return 0;
    }

    uint32_t stride = tw * 4u;
    uint32_t img_bytes = stride * th;
    uint32_t pix_off = align4((uint32_t)sizeof(FxSceneImage));
    if (pix_off + img_bytes > cap) return 0;

    uint8_t is_evf = effective_evf(in, in->screen_w, in->screen_h);
    int32_t bw = (int32_t)lay.sharp_w;
    int32_t max_fill = (bw > 14) ? (bw - 14) : 0;
    int32_t fill_px = (max_fill > 0)
        ? (int32_t)(((uint32_t)max_fill * (uint32_t)meter->fill_q8 + 127u) / 255u) : 0;
    if (fill_px > max_fill) fill_px = max_fill;
    uint32_t pk_q8 = (meter->peak_q8 >= meter->fill_q8)
        ? (uint32_t)meter->peak_q8 : (uint32_t)meter->fill_q8;
    if (pk_q8 > 255u) pk_q8 = 255u;
    int32_t peak_px = (max_fill > 0)
        ? (int32_t)(((uint32_t)max_fill * pk_q8 + 127u) / 255u) : 0;
    if (peak_px > max_fill) peak_px = max_fill;

    FxSceneImage hdr = {
        .width = tw, .height = th, .stride = stride,
        .format = FX_SCENE_RGBA8, .pixels = pix_off, .reserved = 0u
    };
    const uint8_t *hb = (const uint8_t *)&hdr;

    if (mf_sharp_cache.valid &&
        mf_sharp_cache.buf == buf &&
        mf_sharp_cache.tw == (uint16_t)tw &&
        mf_sharp_cache.th == (uint16_t)th &&
        mf_sharp_cache.fill_px == (int16_t)fill_px &&
        mf_sharp_cache.peak_px == (int16_t)peak_px &&
        mf_sharp_cache.is_evf == is_evf) {
        int hdr_ok = 1;
        for (uint32_t i = 0u; i < (uint32_t)sizeof(hdr); ++i) {
            if (buf[i] != hb[i]) {
                hdr_ok = 0;
                break;
            }
        }
        if (hdr_ok) {
            out_rect[0] = lay.sharp_x;
            out_rect[1] = lay.sharp_y;
            out_rect[2] = (uint16_t)tw;
            out_rect[3] = (uint16_t)th;
            *out_bytes = pix_off + img_bytes;
            return 1;
        }
    }

    for (uint32_t i = 0u; i < (uint32_t)sizeof(hdr); ++i) buf[i] = hb[i];

    uint8_t *pix = buf + pix_off;
    clear_rgba_buf(pix, img_bytes);

    /* 1. Left Option A sharp focus-peak waveform icon (2 px white + 2 px black halo) */
    draw_peak_icon_outlined(pix, tw, th, is_evf);

    /* 2. Nikon stock Focus Distance bar style (BMP[2396]/BMP[2397] + 0x40420194)
     * shifted right of the peak icon:
     * - Transparent open-top U-bracket (unbroken 2 px white bottom rail, 1 px inner black gap)
     * - Pure-white live contrast bar
     * - Bright green (#22D35E) recent-max peak-hold block (3 px LCD / 4 px EVF, 1 px taller)
     * - When white fill meets green peak block, ONLY green's single 2 px left black border
     *   separates white and green; bottom U-bracket white rail is never overwritten. */
    {
        int32_t bx = (int32_t)lay.sharp_icon_w + (int32_t)lay.sharp_icon_gap;
        int32_t bh = (int32_t)lay.sharp_h;
        int32_t by = (int32_t)((th > (uint32_t)bh) ? ((th - (uint32_t)bh) >> 1) : 0u);
        int32_t fill_bot = by + bh - 5;
        int32_t tick_w = is_evf ? 4 : 3;
        int show_tick = (peak_px > 0 && bw > 14 + tick_w) ? 1 : 0;
        int32_t tick_x = 0;
        int attached = 0;
        if (show_tick) {
            tick_x = 7 + peak_px - tick_w;
            if (tick_x < 7) tick_x = 7;
            if (tick_x > bw - 7 - tick_w) tick_x = bw - 7 - tick_w;
            if (fill_px > 0 && (7 + fill_px) >= (tick_x - 2)) {
                attached = 1;
            }
        }

        /* Layer 1: Black outer strokes of U-bracket */
        fill_rect_rgba(pix, tw, th, bx + 0, by, bx + 7, by + bh, MF_RGB_BAR_OUTLINE, 0xFFu);
        fill_rect_rgba(pix, tw, th, bx + bw - 7, by, bx + bw, by + bh, MF_RGB_BAR_OUTLINE, 0xFFu);
        fill_rect_rgba(pix, tw, th, bx + 0, by + bh - 5, bx + bw, by + bh, MF_RGB_BAR_OUTLINE, 0xFFu);

        /* Layer 2: Black stroke around white live fill (stops at fill_bot + 1) */
        if (fill_px > 0) {
            int32_t fx_end = attached ? tick_x : (7 + fill_px + 2);
            if (fx_end > bw - 5) fx_end = bw - 5;
            if (fx_end > 5) {
                fill_rect_rgba(pix, tw, th, bx + 5, by, bx + fx_end, fill_bot + 1,
                               MF_RGB_BAR_OUTLINE, 0xFFu);
            }
        }

        /* Layer 3: Black outer stroke around green peak marker (stops at fill_bot + 1) */
        if (show_tick) {
            int32_t ol_x0 = tick_x - 2;
            int32_t ol_x1 = tick_x + tick_w + 2;
            int32_t top_y = (by >= 1) ? (by - 1) : 0;
            if (ol_x0 < 5) ol_x0 = 5;
            if (ol_x1 > bw - 5) ol_x1 = bw - 5;
            fill_rect_rgba(pix, tw, th, bx + ol_x0, top_y, bx + ol_x1, fill_bot + 1,
                           MF_RGB_BAR_OUTLINE, 0xFFu);
        }

        /* Layer 4: Unbroken 2 px white U-bracket lines */
        fill_rect_rgba(pix, tw, th, bx + 2, by + 2, bx + 5, by + bh - 2, MF_RGB_BAR_FILL, 0xFFu);
        fill_rect_rgba(pix, tw, th, bx + bw - 5, by + 2, bx + bw - 2, by + bh - 2, MF_RGB_BAR_FILL, 0xFFu);
        fill_rect_rgba(pix, tw, th, bx + 2, by + bh - 4, bx + bw - 2, by + bh - 2, MF_RGB_BAR_FILL, 0xFFu);

        /* Layer 5: White live fill (stops cleanly 2 px left of green block when attached) */
        if (fill_px > 0 && fill_bot > by + 2) {
            int32_t white_x1 = 7 + fill_px;
            if (show_tick && white_x1 > tick_x - 2) {
                white_x1 = tick_x - 2;
            }
            if (white_x1 > 7) {
                fill_rect_rgba(pix, tw, th, bx + 7, by + 2, bx + white_x1, fill_bot,
                               MF_RGB_BAR_FILL, 0xFFu);
            }
        }

        /* Layer 6: Green recent-max peak marker (1 px taller than live fill, stops at fill_bot) */
        if (show_tick && fill_bot > by + 1) {
            fill_rect_rgba(pix, tw, th, bx + tick_x, by + 1, bx + tick_x + tick_w, fill_bot,
                           MF_RGB_BAR_PEAK, 0xFFu);
        }
    }

    mf_sharp_cache.buf     = buf;
    mf_sharp_cache.tw      = (uint16_t)tw;
    mf_sharp_cache.th      = (uint16_t)th;
    mf_sharp_cache.fill_px = (int16_t)fill_px;
    mf_sharp_cache.peak_px = (int16_t)peak_px;
    mf_sharp_cache.is_evf  = is_evf;
    mf_sharp_cache.valid   = 1u;

    out_rect[0] = lay.sharp_x;
    out_rect[1] = lay.sharp_y;
    out_rect[2] = (uint16_t)tw;
    out_rect[3] = (uint16_t)th;
    *out_bytes = pix_off + img_bytes;
    return 1;
}

#ifdef V71R7_HOST_TEST
int mf_hud_build_scene(const mf_hud_input_t *in,
                       const mf_guide_snapshot_t *snap,
                       const mf_meter_state_t *meter,
                       FxScene *scene,
                       FxSceneCommand *cmds, uint32_t cmd_cap,
                       uint8_t *data_buf, uint32_t data_cap)
{
    if (!in || !scene || !cmds || cmd_cap < 4u || !data_buf) return 0;
    if (in->screen_w == 0u || in->screen_h == 0u) return 0;

    uint32_t n = 0u;
    uint32_t data_pos = 0u;
    cmds[n++] = (FxSceneCommand){ FX_SCENE_CLEAR, FX_SCENE_KEEP, 0u, 0u, 0u, 0u };
    cmds[n++] = (FxSceneCommand){ FX_SCENE_RECT, 0u, 0u, 1u, 1u, MF_RGB_BAR_OUTLINE };

    uint16_t gr[4] = {0u, 0u, 0u, 0u};
    uint32_t gbytes = 0u;
    int has_guide = mf_hud_compose_guide_sprite(in, snap, data_buf, data_cap, gr, &gbytes);
    if (has_guide) {
        cmds[1] = (FxSceneCommand){ FX_SCENE_RECT, gr[0], gr[1], 1u, 1u, MF_RGB_BAR_OUTLINE };
        cmds[n++] = (FxSceneCommand){ FX_SCENE_IMAGE, gr[0], gr[1], gr[2], gr[3], 0u };
        data_pos = align4(gbytes);
    }

    uint16_t sr[4] = {0u, 0u, 0u, 0u};
    uint32_t sbytes = 0u;
    if (data_pos < data_cap && n < cmd_cap &&
        mf_hud_compose_sharp_sprite(in, meter, data_buf + data_pos, data_cap - data_pos, sr, &sbytes)) {
        FxSceneImage hdr;
        for (uint32_t i = 0u; i < (uint32_t)sizeof(hdr); ++i) {
            ((uint8_t *)&hdr)[i] = data_buf[data_pos + i];
        }
        hdr.pixels += data_pos;
        for (uint32_t i = 0u; i < (uint32_t)sizeof(hdr); ++i) {
            data_buf[data_pos + i] = ((const uint8_t *)&hdr)[i];
        }
        if (!has_guide) {
            cmds[1] = (FxSceneCommand){ FX_SCENE_RECT, sr[0], sr[1], 1u, 1u, MF_RGB_BAR_OUTLINE };
        }
        cmds[n++] = (FxSceneCommand){ FX_SCENE_IMAGE, sr[0], sr[1], sr[2], sr[3], data_pos };
        data_pos = align4(data_pos + sbytes);
    }

    if (n <= 2u) return 0;

    scene->width = in->screen_w;
    scene->height = in->screen_h;
    scene->capacity = cmd_cap;
    scene->count = n;
    scene->commands = cmds;
    scene->data = data_buf;
    scene->data_bytes = data_pos;
    scene->data_capacity = data_cap;
    return 1;
}
#endif
