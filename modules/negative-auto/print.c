/* SPDX-License-Identifier: GPL-3.0-only */
/* Adapted from Negative Auto. The original MIT grant is in LICENSE. */
#include "native.h"
#include "negative_tables.h"
#include "paper_tables.h"

enum {
    DEFAULT_SPAN = 5325,  /* 1.30 optical density in Q12. */
    MIN_REFERENCE_SPAN = 410,
    SCALE = 10000,
};

typedef struct {
    Negative profile;
    uint16_t density_span[3], node_log[3][NEG_GRID];
    int32_t slope, anchor, black[3], shadow, highlight;
    int32_t cast_a[3], cast_b[3], cast_m[3], cast_s[3];
} NegCube;

static int32_t grayscale_density(const int32_t density[3])
{
    /* Green has the most weight. Applying the curve afterward keeps gray neutral. */
    return (54 * density[0] + 183 * density[1] + 19 * density[2]) / 256;
}

/* NegPy 0.71.1 neutral paper path adapted to fixed point. A measured film
 * base fixes the thin edge, and we explicitly pin it to display black. */
enum { Q = METER_ONE };
static int32_t clip(int32_t x, int32_t lo, int32_t hi)
{
    return x < lo ? lo : x > hi ? hi : x;
}

static int32_t mixq(int32_t a, int32_t b, int32_t fraction)
{
    return a + (b - a) * fraction / Q;
}

static int32_t paper_line(const NegCube *c, int32_t density)
{
    return PAPER_PIVOT + c->slope * (c->anchor - density) / Q;
}

static int32_t sigmoid(int32_t x)
{
    unsigned v = (unsigned)clip(x + 8 * Q, 0, 16 * Q - 1);
    unsigned i = v / 64u, f = v % 64u;
    return (int32_t)((paper_sigmoid[i] * (64u - f) + paper_sigmoid[i + 1u] * f + 32u) / 64u);
}

static int32_t midtone(int32_t value)
{
    /* tanh(x) = 2*sigmoid(2*x)-1. 0.05 * 0.6 is 123 in Q12. */
    int32_t wave = 2 * sigmoid((value - PAPER_PIVOT) * 10 / 3) - Q;
    return value + wave * 123 / Q;
}

static int32_t reflectance(const NegCube *c, int32_t value)
{
    value = midtone(value);
    int32_t sh = sigmoid(4 * (value - 6144));
    int32_t hi = Q - sigmoid(4 * (value - 1434));
    value += (c->shadow * sh + c->highlight * hi) / Q;
    unsigned x = (unsigned)clip(value + 5 * Q, 0, 8 * Q - 1);
    unsigned i = x / 32u, f = x % 32u;
    int32_t neutral = (int32_t)((paper_neutral[i] * (32u - f) + paper_neutral[i + 1u] * f + 16u) / 32u);
    int32_t hard = (int32_t)((paper_hard[i] * (32u - f) + paper_hard[i + 1u] * f + 16u) / 32u);
    return mixq(neutral, hard, (c->slope - 2 * Q) / 8);
}

/* Fit red and blue to green at the measured shadow and midtone. Where
 * there's a highlight reference, add the quadratic through that point.
 * Coefficients are stored in factored form, with the same two base anchors. */
static void prepare_cast(NegCube *c, const NegMeter *m)
{
    for (unsigned ch = 0; ch < 3u; ++ch) {
        c->cast_a[ch] = Q;
        c->cast_b[ch] = c->cast_m[ch] = c->cast_s[ch] = 0;
    }
    if ((m->bands & 6u) != 6u || m->confidence < Q / 10) return;
    int32_t gmid = m->neutral[1][1], gsh = m->neutral[2][1], ghl = m->neutral[0][1];
    for (unsigned ch = 0; ch < 3u; ch += 2u) {
        int32_t u[3];
        for (unsigned k = 0; k < 3u; ++k) {
            int32_t g = m->neutral[k][1], delta = m->neutral[k][ch] - g;
            u[k] = g + clip(delta * (m->confidence / 2) / Q, -Q / 5, Q / 5);
        }
        int32_t dm = u[1] - u[2];
        if (dm < Q / 12) continue;
        int32_t a = clip((gmid - gsh) * Q / dm, Q / 2, 3 * Q / 2);
        c->cast_a[ch] = a;
        c->cast_m[ch] = u[1];
        c->cast_s[ch] = u[2];
        if ((m->bands & 1u) && u[0] - u[1] > Q / 12 && u[0] - u[2] > Q / 8) {
            int32_t target = ghl - gmid - a * (u[0] - u[1]) / Q;
            int32_t denom = (u[0] - u[1]) * (u[0] - u[2]) / Q;
            c->cast_b[ch] = clip(target * Q / denom, -a / 4, a / 4);
        }
    }
}

static int32_t cast_density(const NegCube *c, unsigned channel, int32_t d)
{
    d = clip(d, 0, 2 * Q);
    int32_t a = c->cast_a[channel], b = c->cast_b[channel];
    /* Remove the polynomial's constant at d=0 to keep sampled film black.
     * At the far vertex continue flat, preserving the monotone transfer. */
    int32_t linear = a - b * (c->cast_m[channel] + c->cast_s[channel]) / Q;
    if (b < 0) d = clip(d, 0, -linear * Q / (2 * b));
    return (linear * d + b * (d * d / Q)) / Q;
}

static bool begin(NegCube *cube, const Negative *profile)
{
    if (profile->mode > NEG_COLOR || profile->contrast > NEG_HARD || profile->roll >= NEG_ROLLS)
        return false;
    const NegMeter *m = &profile->meter;
    bool metered = m->span[0] && m->span[1] && m->span[2] && m->texture;
    for (unsigned c = 0; c < 3u; ++c) {
        int32_t span = metered ? m->span[c] : DEFAULT_SPAN;
        if (span < MIN_REFERENCE_SPAN) return false;
        cube->density_span[c] = (uint16_t)span;
    }
    int32_t luma_span = (1218 * cube->density_span[0] + 2570 * cube->density_span[1] +
                         308 * cube->density_span[2]) / Q;
    int32_t texture = metered ? m->texture : luma_span;
    int32_t ratio = 3686 * Q / texture;
    int32_t factor = clip((3 * Q + 2 * ratio) / 5, 0, ratio * 6 / 5);
    int32_t range = luma_span * factor / Q * 85 / 100;
    static const int32_t grade[] = {140, 115, 95};
    int32_t normal = clip(range * 290 / 115, 2 * Q, 10 * Q);
    cube->anchor = metered ? m->anchor : 2212;
    int32_t sh = metered ? m->shadow : Q / 10;
    int32_t hi = metered ? m->highlight : Q;
    int32_t reach = cube->anchor - sh;
    if (reach > Q / 12)
        normal = clip((PAPER_REACH - PAPER_PIVOT) * Q / reach, normal, 10 * Q);
    cube->slope = clip(normal * 115 / grade[profile->contrast], 2 * Q, 10 * Q);

    int32_t dark = midtone(paper_line(cube, sh)), bright = midtone(paper_line(cube, hi));
    cube->shadow = -clip((dark - midtone(PAPER_REACH) - 614) * 2 / 5, 0, 1229);
    int32_t weight = Q - sigmoid(4 * (bright - 1434));
    cube->highlight = clip((PAPER_HOLD - bright) * Q / clip(weight, 1, Q), 0, Q / 2);
    // Lighten/darken paper endpoints independently. Keep the unexposed
    // film at black even after adjusting shadows and highlights.
    cube->shadow = clip(cube->shadow - profile->shadows * 160, -1840, 640);
    cube->highlight = clip(cube->highlight - profile->highlights * 160, -640, 2688);
    for (unsigned c = 0; c < 3; ++c)
        cube->black[c] = clip(reflectance(cube, paper_line(cube, 0)), PAPER_BLACK, 65534);
    NegMeter cast = *m;
    if (profile->cast == 0) cast.confidence = 0;
    if (profile->cast == 2) cast.confidence = (uint16_t)clip(2 * cast.confidence, 0, 2 * Q);
    prepare_cast(cube, &cast);

    /* Align the final grid entries to the measured film base. */
    const unsigned divisor = NEG_GRID - 1u;
    for (unsigned c = 0; c < 3u; ++c) {
        for (unsigned n = 0; n < NEG_GRID; ++n) {
            unsigned units = n * profile->base[c];
            unsigned i = units / divisor, frac = units % divisor;
            unsigned d = input_density[i] * (divisor - frac);
            if (frac) d += input_density[i + 1u] * frac;
            cube->node_log[c][n] = (uint16_t)((d + divisor / 2u) / divisor);
        }
    }
    cube->profile = *profile;
    return true;
}

static uint16_t print_code(const NegCube *cube, unsigned ch, int32_t density)
{
    int32_t light = reflectance(cube, paper_line(cube, cast_density(cube, ch, density)));
    unsigned black = (unsigned)cube->black[ch];
    if (light <= (int32_t)black || density <= 0) return 0;
    unsigned linear = ((unsigned)light - black) * 65535u / (65535u - black);
    unsigned index = linear / 64u, frac = linear % 64u;
    return (uint16_t)((srgb_encode[index] * (64u - frac) + srgb_encode[index + 1u] * frac + 32u) / 64u);
}

static void tune(const Negative *p, uint16_t output[3])
{
    if (!(p->exposure || p->warmth || p->tint || p->saturation)) return;
    int32_t y = (2126 * output[0] + 7152 * output[1] + 722 * output[2]) / SCALE;
    int32_t mid = y * (SCALE - y) / (SCALE / 4);
    const int32_t shift[3] = {65 * p->warmth + 29 * p->tint,
        -53 * p->tint, -72 * p->warmth + 29 * p->tint};
    for (unsigned c = 0; c < 3u; ++c) {
        int32_t v = output[c] + (output[c] - y) * p->saturation / 8;
        v += mid * (250 * p->exposure + shift[c]) / SCALE;
        output[c] = (uint16_t)clip(v, 0, SCALE);
    }
}

// The color path is separable up to the luma-dependent creative controls.
// Evaluate 99 paper responses instead of evaluating 107811 responses.
// B&W mixes in log density *before* the nonlinear paper response.
int na_build(const char *name, JpegCube *out)
{
    Negative p;
    NegCube cube;
    if (!out || !na_decode(&p, name) || !begin(&cube, &p)) return 0;
    jpeg_cube_init(out);
    out->grid = NEG_GRID;
    int32_t values[3][NEG_GRID];
    for (unsigned c = 0; c < 3; ++c) {
        unsigned base = p.base[c];
        out->high[c] = ((base * SCALE + 127u) / 255u) * 100u;
        for (unsigned i = 0; i < NEG_GRID; ++i) {
            int32_t delta = cube.node_log[c][i] - input_density[base];
            int32_t d = delta * Q / cube.density_span[c];
            values[c][i] = p.mode == NEG_MONO ? d : print_code(&cube, c, d);
        }
    }
    for (unsigned b = 0; b < NEG_GRID; ++b) {
        for (unsigned g = 0; g < NEG_GRID; ++g) {
            for (unsigned r = 0; r < NEG_GRID; ++r) {
                int32_t v[3] = {values[0][r], values[1][g], values[2][b]};
                uint16_t t[3];
                if (p.mode == NEG_MONO) {
                    t[0] = t[1] = t[2] = print_code(&cube, 1, grayscale_density(v));
                } else {
                    for (unsigned c = 0; c < 3; ++c) t[c] = (uint16_t)v[c];
                }
                // A clipped red channel no longer carries density. Blend toward
                // green density at the top of the red axis, retaining measured
                // red elsewhere and black at the film base.
                if(p.clipped && r>24) {
                    unsigned w=r-24;
                    t[0]=(t[0]*(8-w)+t[1]*w+4)/8;
                }
                tune(&p, t);
                for (unsigned c = 0; c < 3; ++c)
                    out->rgb[out->count][c] = (t[c] * 65535u + 5000u) / SCALE;
                ++out->count;
            }
        }
    }
    return out->count == NEG_NODES; // common stream_commit still validates the cube
}

// Editing is neutral. The generated profile is losslessly retained in the
// selector. Rebuild its cube on demand instead of pinning 217 KiB of heap.
int na_output(const char *name,JpegCube *out) {
    Negative p;
    if(!na_decode(&p,name))return 0;
    if(p.stage!=1 && (p.source==NA_DEFAULT || !na_build(name,out)))return 0;
    if(!p.stage)return 1;
    if(p.stage==2 && !jpeg_cube_finish(out))return 0;
    jpeg_cube_init(out);
    out->grid=2;
    out->count=8;
    for(unsigned i=0;i<8;i++)for(unsigned k=0;k<3;k++)
        out->rgb[i][k]=(i>>k&1)?65535:0;
    return 1;
}
