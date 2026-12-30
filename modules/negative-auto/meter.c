/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from Negative Auto. The original MIT grant is in LICENSE. */
/* Fixed-point adaptation of NegPy 0.71.1's bounds and neutral metering.
 * Reference: marcinz606/NegPy, GPL-3.0, commit 95003af8.
 * See negpy_core/src/{bounds,meter}.rs and exposure/normalization.py. */
#include "film.h"
#include "negative_tables.h"

enum { ONE = METER_ONE, BINS = 256, DSTEP = 64, NSTEP = 32, MIN_SPAN = 448,
       MIN_NEUTRALS = 24, HIGHLIGHT = 0, MIDTONE, SHADOW };

static unsigned min(unsigned a, unsigned b) { return a < b ? a : b; }
static unsigned max(unsigned a, unsigned b) { return a > b ? a : b; }
static int absdiff(int a, int b) { return a > b ? a - b : b - a; }

static unsigned luma(const unsigned p[3])
{
    return (1218u * p[0] + 2570u * p[1] + 308u * p[2] + 2048u) / ONE;
}

static unsigned percentile(const uint16_t hist[BINS], unsigned n, unsigned permille, unsigned step)
{
    unsigned target = (n * permille + 999u) / 1000u, before = 0;
    for (unsigned i = 0; i < BINS; ++i) {
        unsigned count = hist[i];
        if (count && before + count >= target)
            return i * step + (target - before) * step / count;
        before += count;
    }
    return 0;
}

static void normalized(const Point *p, const unsigned span[3], unsigned v[3])
{
    for (unsigned c = 0; c < 3u; ++c) v[c] = min(2u * ONE - 1u, p->d[c] * ONE / span[c]);
}

/* Exact integer RMS in the reference's normalized density coordinates. */
static unsigned chroma(const unsigned v[3])
{
    int r = (int)v[0] - (int)v[1], b = (int)v[2] - (int)v[1], d = r - b;
    unsigned square = (unsigned)(r * r + b * b + d * d) / 3u;
    unsigned root = 0;
    for (unsigned bit = 8192u; bit; bit /= 2u) {
        unsigned candidate = root + bit;
        if (candidate * candidate <= square) root = candidate;
    }
    return root;
}

static unsigned collect(const NegPreview *image, const uint8_t base[3],
                        Point *points, uint16_t histogram[3][BINS])
{
    unsigned count = 0, w = image->width, h = image->height;
    /* Keep the center picture clear of the rebate and holder. The film-base
     * selector has its own geometry, so this meter cannot move that anchor. */
    for (unsigned y = h / 8u; y < h - h / 8u; ++y) {
        for (unsigned x = w / 8u; x < w - w / 8u; ++x) {
            const uint8_t *p = &image->rgb[3u * (y * w + x)];
            int d[3];
            bool valid = true;
            for (unsigned c = 0; c < 3u; ++c) {
                d[c] = input_density[p[c]] - input_density[base[c]];
                if (p[c] < 4u || p[c] >= 252u || d[c] < -328 || d[c] >= 3 * ONE)
                    valid = false;
            }
            if (!valid) continue;
            for (unsigned c = 0; c < 3u; ++c) {
                unsigned density = d[c] > 0 ? (unsigned)d[c] : 0u;
                points[count].d[c] = (uint16_t)density;
                ++histogram[c][density / DSTEP];
            }
            ++count;
        }
    }
    return count;
}

static bool dense_refs(const Point *points, unsigned count, const unsigned luma_span[3], const unsigned chroma_span[3],
                       unsigned lo, unsigned hi, unsigned cap, unsigned output[3])
{
    uint16_t h[BINS] = {0};
    unsigned n = 0;
    for (unsigned i = 0; i < count; ++i) {
        unsigned v[3], t[3];
        normalized(&points[i], luma_span, v);
        unsigned y = luma(v);
        if (y < lo || y > hi) continue;
        normalized(&points[i], chroma_span, t);
        ++h[min(BINS - 1u, chroma(t) / NSTEP)];
        ++n;
    }
    if (n < MIN_NEUTRALS) return false;
    unsigned threshold = min(cap, percentile(h, n, 300u, NSTEP) + NSTEP);
    uint16_t channels[3][BINS] = {{0}};
    unsigned kept = 0;
    for (unsigned i = 0; i < count; ++i) {
        unsigned v[3], t[3];
        normalized(&points[i], luma_span, v);
        unsigned y = luma(v);
        if (y < lo || y > hi) continue;
        normalized(&points[i], chroma_span, t);
        if (chroma(t) > threshold) continue;
        for (unsigned c = 0; c < 3u; ++c) ++channels[c][points[i].d[c] / DSTEP];
        ++kept;
    }
    if (kept < MIN_NEUTRALS) return false;
    for (unsigned c = 0; c < 3u; ++c) output[c] = max(MIN_SPAN, percentile(channels[c], kept, 500u, DSTEP));
    return true;
}

typedef struct {
    int16_t point[3];
    uint16_t count, chroma, width;
} GrayBand;

typedef struct { int32_t scale[3], offset[3]; } GrayFit;

static bool subject(const unsigned v[3])
{
    /* Upstream uses angle sectors on (R-G, B-G) in negative log exposure.
     * Dot/cross comparisons implement the same sectors without atan2. */
    int r = (int)v[1] - (int)v[0], b = (int)v[1] - (int)v[2];
    int x = r + b, y = b - r;
    int power = x * x + y * y;
    bool foliage = power > 246 * 246 && x > 0 &&
                   y * 1024 > -477 * x && y * 1024 < 5807 * x;
    bool sky = power > 492 * 492 && y < 0 &&
               1024 * y < 591 * x && 1024 * y < -1774 * x;
    return foliage || sky;
}

static unsigned corrected_chroma(const unsigned v[3], const GrayFit *fit)
{
    unsigned fixed[3];
    for (unsigned c = 0; c < 3u; ++c) {
        int32_t n = (int32_t)v[c] * fit->scale[c] / ONE + fit->offset[c];
        fixed[c] = (unsigned)(n < -ONE ? -ONE : n > 3 * ONE - 1 ? 3 * ONE - 1 : n) + ONE;
    }
    return chroma(fixed);
}

static void neutral_pass(NaMeterSpace *work, unsigned count, const unsigned span[3], const GrayFit *fit,
                         unsigned cap, GrayBand bands[3])
{
    static const unsigned lo[3] = {2867u, 1638u, 328u};
    static const unsigned hi[3] = {3686u, 2458u, 1147u};
    const Point *points = work->points;
    uint16_t (*chroma_hist)[BINS] = work->chroma_hist;
    uint16_t (*offset)[3][BINS] = work->offset;
    uint16_t (*selected)[BINS] = work->selected;
    for (unsigned i = 0; i < 3; ++i) {
        for (unsigned bin = 0; bin < BINS; ++bin) {
            chroma_hist[i][bin] = selected[i][bin] = 0;
            for (unsigned c = 0; c < 3; ++c) offset[i][c][bin] = 0;
        }
    }
    unsigned sizes[3] = {0}, cutoff[3] = {0}, kept[3] = {0};
    for (unsigned i = 0; i < count; ++i) {
        unsigned v[3];
        normalized(&points[i], span, v);
        if (subject(v)) continue;
        unsigned y = luma(v);
        for (unsigned k = 0; k < 3u; ++k) {
            if (y >= lo[k] && y <= hi[k]) {
                unsigned spread = corrected_chroma(v, fit);
                ++chroma_hist[k][min(BINS - 1u, spread / NSTEP)];
                ++sizes[k];
            }
        }
    }
    for (unsigned k = 0; k < 3u; ++k) {
        if (sizes[k] >= MIN_NEUTRALS)
            cutoff[k] = min(cap, percentile(chroma_hist[k], sizes[k], 300u, NSTEP) + NSTEP);
    }
    for (unsigned i = 0; i < count; ++i) {
        unsigned v[3];
        normalized(&points[i], span, v);
        if (subject(v)) continue;
        unsigned y = luma(v);
        for (unsigned k = 0; k < 3u; ++k) {
            if (!cutoff[k] || y < lo[k] || y > hi[k]) continue;
            unsigned spread = corrected_chroma(v, fit);
            if (spread > cutoff[k]) continue;
            int r = (int)v[1] - (int)v[0], b = (int)v[1] - (int)v[2];
            if (r <= -ONE || r >= ONE || b <= -ONE || b >= ONE) continue;
            ++offset[k][0][(unsigned)(r + ONE) / NSTEP];
            ++offset[k][1][v[1] / NSTEP];
            ++offset[k][2][(unsigned)(b + ONE) / NSTEP];
            ++selected[k][spread / NSTEP];
            ++kept[k];
        }
    }
    for (unsigned k = 0; k < 3u; ++k) {
        unsigned n = kept[k];
        bands[k] = (GrayBand){0};
        if (n < MIN_NEUTRALS) continue;
        int g = (int)percentile(offset[k][1], n, 500u, NSTEP);
        bands[k].point[1] = (int16_t)g;
        for (unsigned c = 0; c < 3u; c += 2u) {
            const uint16_t *hist = offset[k][c];
            bands[k].point[c] = (int16_t)(g + ONE - (int)percentile(hist, n, 500u, NSTEP));
            unsigned spread = percentile(hist, n, 900u, NSTEP) - percentile(hist, n, 100u, NSTEP);
            bands[k].width = (uint16_t)max(bands[k].width, spread);
        }
        bands[k].chroma = (uint16_t)min(cap, percentile(selected[k], n, 500u, NSTEP));
        bands[k].count = (uint16_t)n;
    }
}

static void neutral_refs(NaMeterSpace *work, unsigned count, const unsigned span[3], NegMeter *out)
{
    GrayFit fit = {.scale = {ONE, ONE, ONE}};
    GrayBand bands[3];
    neutral_pass(work, count, span, &fit, 2253u, bands);
    if (!bands[MIDTONE].count || !bands[SHADOW].count) return;
    for (unsigned c = 0; c < 3u; c += 2u) {
        int n = bands[MIDTONE].point[c] - bands[SHADOW].point[c];
        int green = bands[MIDTONE].point[1] - bands[SHADOW].point[1];
        if (n > ONE / 12 && green > ONE / 12) {
            fit.scale[c] = green * ONE / n;
            if (fit.scale[c] < ONE / 2 || fit.scale[c] > 2 * ONE) fit.scale[c] = ONE;
        }
        fit.offset[c] = bands[MIDTONE].point[1] - fit.scale[c] * bands[MIDTONE].point[c] / ONE;
    }
    neutral_pass(work, count, span, &fit, 1188u, bands);
    if (!bands[MIDTONE].count || !bands[SHADOW].count) return;
    for (unsigned k = 0; k < 3u; ++k) {
        if (!bands[k].count) continue;
        for (unsigned c = 0; c < 3u; ++c) out->neutral[k][c] = bands[k].point[c];
        out->bands |= (uint8_t)(1u << k);
    }
    unsigned n = bands[MIDTONE].count;
    unsigned tight = ONE - max(bands[MIDTONE].chroma, bands[SHADOW].chroma) * ONE / 1188u;
    unsigned agreement = 0;
    for (unsigned c = 0; c < 3u; c += 2u) {
        int mid = out->neutral[MIDTONE][c] - out->neutral[MIDTONE][1];
        int sh = out->neutral[SHADOW][c] - out->neutral[SHADOW][1];
        agreement = max(agreement, (unsigned)absdiff(mid, sh));
    }
    unsigned fit_agreement = agreement > 410u ? ONE - min(ONE, (agreement - 410u) * 5u) : ONE;
    unsigned width = max(bands[MIDTONE].width, bands[SHADOW].width);
    unsigned single = width > 614u ? ONE - min(ONE, (width - 614u) * 10u / 3u) : ONE;
    out->confidence = (uint16_t)(((tight * n / (n + 64u)) * fit_agreement / ONE) * single / ONE);
}

void na_meter(const NegPreview *image, const uint8_t base[3], NegMeter *out, NaMeterSpace *work)
{
    if (!out) return;
    *out = (NegMeter){0};
    if (!work || !base || !na_frame_valid(image)) return;
    Point *points = work->points;
    uint16_t hist[3][BINS] = {{0}};
    unsigned count = collect(image, base, points, hist);
    if (count < 96u) return;
    unsigned wide[3], first[3], spans[3];
    for (unsigned c = 0; c < 3u; ++c) {
        wide[c] = max(MIN_SPAN, percentile(hist[c], count, 995u, DSTEP));
        spans[c] = max(MIN_SPAN, percentile(hist[c], count, 990u, DSTEP));
    }
    if (luma(wide) < MIN_SPAN + 128u) return;
    uint16_t tone[BINS] = {0};
    for (unsigned i = 0; i < count; ++i) {
        unsigned v[3];
        normalized(&points[i], wide, v);
        ++tone[luma(v) / NSTEP];
    }
    unsigned low = percentile(tone, count, 950u, NSTEP), high = percentile(tone, count, 990u, NSTEP);
    if (dense_refs(points, count, wide, wide, low, high, 2253u, first))
        (void)dense_refs(points, count, wide, first, low, high, 1188u, spans);

    unsigned wide_sum = wide[0] + wide[1] + wide[2], sum = spans[0] + spans[1] + spans[2];
    for (unsigned c = 0; c < 3u; ++c) {
        spans[c] = max(MIN_SPAN, min(3u * ONE - 1u, (spans[c] * wide_sum + sum / 2u) / sum));
        out->span[c] = (uint16_t)spans[c];
    }
    uint16_t meter[BINS] = {0}, range[BINS] = {0};
    for (unsigned i = 0; i < count; ++i) {
        unsigned v[3];
        normalized(&points[i], spans, v);
        ++meter[luma(v) / NSTEP];
        for (unsigned c = 0; c < 3u; ++c) v[c] = points[i].d[c];
        ++range[min(BINS - 1u, luma(v) / DSTEP)];
    }
    unsigned p5 = percentile(meter, count, 50u, NSTEP), p95 = percentile(meter, count, 950u, NSTEP);
    unsigned inside = 0, total = 0;
    for (unsigned i = p5 / NSTEP; i <= p95 / NSTEP && i < BINS; ++i) {
        total += meter[i] * (i * NSTEP + NSTEP / 2u);
        inside += meter[i];
    }
    unsigned aim = inside ? (total / inside + (p5 + p95) / 2u) / 2u : 2212u;
    out->anchor = (uint16_t)((4u * 2212u + min(ONE, aim)) / 5u);
    out->shadow = (uint16_t)min(ONE, percentile(meter, count, 10u, NSTEP));
    out->highlight = (uint16_t)min(2u * ONE - 1u, percentile(meter, count, 980u, NSTEP));
    out->texture = (uint16_t)(percentile(range, count, 900u, DSTEP) - percentile(range, count, 100u, DSTEP));
    // Near-uniform fields are not an exposure reference. This avoids
    // exaggerating scanner noise or passing a near-zero texture to print.
    if (out->texture < 128) {
        *out = (NegMeter){0};
        return;
    }
    neutral_refs(work, count, spans, out);
}
