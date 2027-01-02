/* SPDX-License-Identifier: GPL-3.0-only */

#include "bird_inside.h"
#include "bird_vector.h"

enum { BY = PATCH / SMALL, NEAR = 3, EDGE = 16, NOWHERE = 9 };
#define TWICE 1.4f
#define CHANCE .22f
#define FAINT 100
#define FULLY .999

struct model { signed char v[PATCH * PATCH]; long all, square; int n; };
struct sums { long all, square, both; };

static int nearest(double v) { return (int)(v + (v < 0 ? -.5 : .5)); }

static inline uint16x8_t pairs(uint16x8_t a, uint16x8_t b) { return vpaddq_u16(a, b); }

PIXELS static void rows_of(const struct bird_plane *v, int x0, int y0, int k, int from, int to, unsigned short *sum)
{
    const unsigned char *in[COARSEST];

    const int left = iclip(x0 + from, 0, v->w - 1);
    int x = from;

    for (int i = 0; i < k; i++)
        in[i] = v->y + (long)iclip(y0 + i, 0, v->h - 1) * v->stride + left;
    for (; x + 16 <= to; x += 16) {
        uint16x8_t a = vdupq_n_u16(0), b = a;

        for (int i = 0; i < k; i++) {
            const uint8x16_t q = u8x16(in[i] + (x - from));

            a = vaddw_u8(a, vget_low_u8(q));
            b = vaddw_high_u8(b, q);
        }
        u16x8_to(sum + x, a);
        u16x8_to(sum + x + 8, b);
    }
    /* The final row may end exactly at the buffer boundary. */
    for (; x < to; x++) {
        unsigned t = 0;
        for (int i = 0; i < k; i++)
            t += in[i][x - from];
        sum[x] = (unsigned short)t;
    }
}

PIXELS static void sample(const struct bird_plane *v, int x0, int y0, int k, int n, unsigned char *out)
{
    static const unsigned short ones[24] = { 65535, 65535, 65535, 65535, 65535, 65535, 65535, 65535 };
    const uint16x8_t low = u16x8(ones + 8 - imin(k, 8)), high = u16x8(ones + 16 - imax(k, 8));
    const int wide = n * k, from = iclip(-x0, 0, wide - 1), to = iclip(v->w - x0, from + 1, wide), order = k > 1 ? 32 - __builtin_clz((unsigned)(k * k - 1)) : 0;
    const uint16x8_t share = vdupq_n_u16((unsigned short)(((2ul << (15 + order)) / (unsigned long)(k * k) + 1) / 2));
    const int32x4_t down = vdupq_n_s32(-15 - order);
    unsigned short sum[PLANE_MOST + 2 * EDGE];

    /* Masked lanes in the final reduction must have defined input too. */
    for (int i = 0; i < EDGE; i++)
        sum[wide + i] = 0;
    for (int row = 0; row < n; row++, out += n) {
        if (k <= 2 && !(n % 8) && to - from == wide) {
            const unsigned char *a = v->y + (long)iclip(y0 + row * k, 0, v->h - 1) * v->stride + x0, *b = v->y + (long)iclip(y0 + row * k + 1, 0, v->h - 1) * v->stride + x0;

            for (int i = 0; i < n; i += 8)
                u8x8_to(out + i, k == 1 ? u8x8(a + i) : vrshrn_n_u16(vpadalq_u8(vpaddlq_u8(u8x16(a + 2 * i)), u8x16(b + 2 * i)), 2));
            continue;
        }
        rows_of(v, x0, y0 + row * k, k, from, to, sum);
        for (int x = 0; x < from; x++)
            sum[x] = sum[from];
        for (int x = to; x < wide; x++)
            sum[x] = sum[to - 1];
        int i = 0;
        for (; i + 8 <= n; i += 8) {
            const unsigned short *q = sum + i * k;
            uint16x8_t all[8], t;

            for (int j = 0; j < 8; j++) {
                all[j] = vandq_u16(u16x8(q + j * k), low);
                if (k > 8)
                    all[j] = vaddq_u16(all[j], vandq_u16(u16x8(q + j * k + 8), high));
            }
            t = pairs(pairs(pairs(all[0], all[1]), pairs(all[2], all[3])), pairs(pairs(all[4], all[5]), pairs(all[6], all[7])));
            u8x8_to(out + i, vmovn_u16(vuzp1q_u16(vreinterpretq_u16_u32(vrshlq_u32(vmull_u16(vget_low_u16(t), vget_low_u16(share)), down)), vreinterpretq_u16_u32(vrshlq_u32(vmull_high_u16(t, share), down)))));
        }
        for (; i < n; i++) {
            unsigned t = 0;
            for (int j = 0; j < k; j++)
                t += sum[i*k + j];
            out[i] = (unsigned char)((t * share[0] + (1u << (14 + order))) >> (15 + order));
        }
    }
}

static inline int8x16_t two_ends(const unsigned char *p, int row) { return vreinterpretq_s8_u8(vcombine_u8(u8x8(p), u8x8(p + row))); }

PIXELS static struct sums compare(const struct model *m, const unsigned char *in, int row)
{
    const int8x16_t middle = vdupq_n_s8(-128);
    const signed char *t = m->v;
    int16x8_t all = vdupq_n_s16(0);
    uint32x4_t square = vdupq_n_u32(0);
    int32x4_t both = vdupq_n_s32(0);

    for (int y = 0; y < PATCH; y += 2, in += 2 * row, t += 48) {
        const int8x16_t of[3] = { vreinterpretq_s8_u8(u8x16(in)), vreinterpretq_s8_u8(u8x16(in + row)), two_ends(in + 16, row) };

#if defined(__clang__)
#pragma clang loop unroll(full)
#endif
        for (int i = 0; i < 3; i++) {
            const int8x16_t u = s8x16(t + 16 * i), w = veorq_s8(of[i], middle);

            all = vpadalq_s8(all, w);
            both = vpadalq_s16(both, vmlal_high_s8(vmull_s8(vget_low_s8(u), vget_low_s8(w)), u, w));
            square = vpadalq_u16(square, vreinterpretq_u16_s16(vmlal_high_s8(vmull_s8(vget_low_s8(w), vget_low_s8(w)), w, w)));
        }
    }
    return (struct sums){ vaddlvq_s16(all), vaddlvq_u32(square), vaddlvq_s32(both) };
}

PIXELS static void model_of(struct model *m, const unsigned char *in, int n)
{
    signed char *t = m->v;
    int16x8_t all = vdupq_n_s16(0);
    uint32x4_t square = vdupq_n_u32(0);

    for (int y = 0; y < n; y += 2, in += 2 * n)
        for (int x = 0; x < n; x += 16)
            for (int i = 0; i < (n - x < 16 ? 1 : 2); i++, t += 16) {
                const int8x16_t u = vmaxq_s8(veorq_s8(n - x < 16 ? two_ends(in + x, n) : vreinterpretq_s8_u8(u8x16(in + i * n + x)), vdupq_n_s8(-128)), vdupq_n_s8(-127));

                s8x16_to(t, u);
                all = vpadalq_s8(all, u);
                square = vpadalq_u16(square, vreinterpretq_u16_s16(vmlal_high_s8(vmull_s8(vget_low_s8(u), vget_low_s8(u)), u, u)));
            }
    m->n = n;
    m->all = vaddlvq_s16(all);
    m->square = vaddlvq_u32(square);
}

static float spread(long square, long all, int n)
{
    const long d = n * n * square - all * all, least = (long)n * n * n * n;

    return (float)(d < least ? least : d);
}

static float like(const struct model *m, const unsigned char *in, int row)
{
    const struct sums s = compare(m, in, row);

    return (float)(m->n * m->n * s.both - m->all * s.all) / __builtin_sqrtf(spread(m->square, m->all, m->n) * spread(s.square, s.all, m->n));
}

int bird_piece_pitch(double size) { return iclip(nearest(size * OWN_PX / PATCH), 1, WIDEST); }
static int bird_piece_steps(const struct bird_piece *q, double reach) { return iclip((int)((reach * OWN_PX / q->pitch + 1) / BY) + 1, 1, WIDE); }

static struct bird_area area_of(struct bird_point at, double wide, double high)
{
    const double x = clip(at.x, 0, 1) * OWN_PX, y = clip(at.y, 0, 1) * OWN_ROWS;

    return (struct bird_area){ imax((int)(x - wide), 0), imax((int)(y - high), 0), imin((int)(x + wide) + 1, OWN_PX), imin((int)(y + high) + 1, OWN_ROWS), 1 };
}

static struct bird_area area_round(struct bird_point at, double half) { return area_of(at, half, half); }
struct bird_area bird_look_area(const struct bird_look *l) { return area_round(l->at, l->about / 2 * OWN_PX + PATCH / 2 + 1); }

struct bird_area bird_piece_area(const struct bird_piece *q, struct bird_point at, double reach) { return area_round(at, (PATCH / 2 + BY * bird_piece_steps(q, reach) + NEAR + 1) * q->pitch); }
struct bird_area bird_cut_area(struct bird_point at, double size) { return area_round(at, (PATCH / 2 + 1) * bird_piece_pitch(size)); }
static int bird_rest_pitch(double size) { return iclip(nearest(size * OWN_PX / PATCH), 1, COARSEST); }
struct bird_area bird_rest_area(struct bird_point at, double size) { return area_round(at, (PATCH / 2 + SHAKES + 1) * bird_rest_pitch(size)); }

static struct bird_point inside(struct bird_point p) { return (struct bird_point){ clip(p.x, 0, 1), clip(p.y, 0, 1) }; }

static struct bird_origin origin(const struct bird_plane *v, struct bird_point at, int pitch, int n)
{
    return (struct bird_origin){ nearest(at.x * v->w - n * pitch / 2.), nearest(at.y * v->h - n * pitch / 2.) };
}

void bird_piece_cut(struct bird_piece *q, const struct bird_plane *v, struct bird_point at, double size)
{
    q->at = inside(at);
    q->pitch = bird_piece_pitch(size);
    q->from = origin(v, q->at, q->pitch, PATCH);
    sample(v, q->from.x, q->from.y, q->pitch, PATCH, q->t);
}

PIXELS static int differs(const unsigned char *t, int by)
{
    enum { ALL = PATCH * PATCH };
    uint16x8_t sum = vdupq_n_u16(0);
    int i = by, rest = 0;

    for (; i + 16 <= ALL; i += 16)
        sum = vpadalq_u8(sum, vabdq_u8(u8x16(t + i), u8x16(t + i - by)));
    for (; i < ALL; i++)
        rest += __builtin_abs(t[i] - t[i - by]);
    return (int)vaddlvq_u16(sum) + rest;
}

PIXELS static void thin(const struct bird_plane *v, struct bird_origin from, int k, unsigned char *out)
{
    enum { TAPS = 4, WINDOW = 64, GROUPS = CROP / TAPS };
    unsigned char of[GROUPS][TAPS * TAPS];
    int at[GROUPS];

    _Static_assert((TAPS * THINNEST) == WINDOW, "the taps of a group lie in one window");
    for (int i = 0; i < GROUPS; i++) {
        const int x = from.x + i * TAPS * k;

        at[i] = iclip(x, 0, v->w - WINDOW);
        for (int t = 0; t < TAPS * TAPS; t++)
            of[i][t] = (unsigned char)(iclip(x + (2 * t + 1) * k / (2 * TAPS), 0, v->w - 1) - at[i]);
    }
    for (int y = 0; y < CROP; y++) {
        const unsigned char *in[TAPS];

        for (int t = 0; t < TAPS; t++)
            in[t] = v->y + (long)iclip(from.y + y * k + (2 * t + 1) * k / (2 * TAPS), 0, v->h - 1) * v->stride;
        for (int i = 0; i < GROUPS; i += 2, out += 2 * TAPS) {
            const uint8x16_t a = u8x16(of[i]), b = u8x16(of[i + 1]);
            uint16x8_t one = vdupq_n_u16(0), two = one;

#if defined(__clang__)
#pragma clang loop unroll(full)
#endif
            for (int t = 0; t < TAPS; t++) {
                one = vpadalq_u8(one, vqtbl4q_u8(vld1q_u8_x4(in[t] + at[i]), a));
                two = vpadalq_u8(two, vqtbl4q_u8(vld1q_u8_x4(in[t] + at[i + 1]), b));
            }
            u8x8_to(out, vrshrn_n_u16(vpaddq_u16(one, two), 4));
        }
    }
}

void bird_crop_take(struct bird_crop *c, unsigned char *to, const struct bird_plane *v, struct bird_point at, int pitch)
{
    c->pitch = pitch;
    c->w = v->w;
    c->h = v->h;
    c->from = origin(v, inside(at), pitch, CROP);
    if (pitch > DENSE)
        thin(v, c->from, pitch, to);
    else
        sample(v, c->from.x, c->from.y, pitch, CROP, to);
}

static struct bird_point in_crop(const struct bird_crop *c, struct bird_point at) { return (struct bird_point){ (at.x * c->w - c->from.x) / (c->pitch * CROP), (at.y * c->h - c->from.y) / (c->pitch * CROP) }; }

static int crop_holds(struct bird_point at) { return mag(at.x - .5) <= .5 - PATCH / 2. / CROP && mag(at.y - .5) <= .5 - PATCH / 2. / CROP; }

int bird_crop_cut(struct bird_piece *q, const struct bird_crop *c, const unsigned char *in, struct bird_point at)
{
    const struct bird_plane v = { in, CROP, CROP, CROP };
    const struct bird_point here = in_crop(c, at);

    if (!crop_holds(here))
        return 0;
    q->at = here;
    q->pitch = 1;
    q->from = origin(&v, here, 1, PATCH);
    sample(&v, q->from.x, q->from.y, 1, PATCH, q->t);
    return 1;
}

int bird_piece_detail(const struct bird_piece *q)
{
    int across = differs(q->t, 1);

    for (int i = PATCH; i < PATCH * PATCH; i += PATCH)
        across -= __builtin_abs(q->t[i] - q->t[i - 1]);
    return imin(across, differs(q->t, PATCH));
}

int bird_rests(unsigned char *t, unsigned char *room, const struct bird_plane *v, struct bird_point at, double size, int again)
{
    enum { SIZE = PATCH + 2 * SHAKES, ALL = PATCH * PATCH };
    const int pitch = bird_rest_pitch(size);
    const struct bird_origin from = origin(v, inside(at), pitch, PATCH);
    const double grain = GRAIN_GREY * GRAIN_GREY * ALL * ALL;
    struct model m;
    double best = 0, own;

    if (!again) {
        sample(v, from.x, from.y, pitch, PATCH, t);
        return 0;
    }
    sample(v, from.x - SHAKES * pitch, from.y - SHAKES * pitch, pitch, SIZE, room);
    model_of(&m, t, PATCH);
    own = (double)(ALL * m.square - m.all * m.all) + grain;
    for (int k = 0; k < (2 * SHAKES + 1) * (2 * SHAKES + 1); k++) {
        const struct sums s = compare(&m, room + k / (2 * SHAKES + 1) * SIZE + k % (2 * SHAKES + 1), SIZE);

        best = max2(best, ((double)(ALL * s.both - m.all * s.all) + grain) / root(own * ((double)(ALL * s.square - s.all * s.all) + grain)));
    }
    return best * best > SCENE;
}

static float peak(float low, float top, float high)
{
    const float d = 2 * top - low - high, at = d > 1e-9f ? (high - low) / (2 * d) : 0;

    return at < -.5f ? -.5f : at > .5f ? .5f : at;
}

static float rises(float low, float top, float high) { return peak(low, top, high) * (high - low) / 4; }

static float doubt(float like, float far)
{
    const float r = like > 0 ? like : 0, missing = 1 - r * r, away = 1 + far;

    return missing * missing * missing * missing * away * away * away;
}

#define BELL(x, y) ((x) * (y) >> 3)
#define BELLS(y) BELL(2, y), BELL(2, y), BELL(3, y), BELL(4, y), BELL(5, y), BELL(6, y), BELL(7, y), BELL(8, y), BELL(9, y), BELL(10, y), BELL(11, y), BELL(11, y), BELL(11, y), BELL(11, y), BELL(10, y), BELL(9, y), BELL(8, y), BELL(7, y), BELL(6, y), BELL(5, y), BELL(4, y), BELL(3, y), BELL(2, y), BELL(2, y)

static const unsigned char bell[PATCH * PATCH] = { BELLS(2), BELLS(2), BELLS(3), BELLS(4), BELLS(5), BELLS(6), BELLS(7), BELLS(8), BELLS(9), BELLS(10), BELLS(11), BELLS(11), BELLS(11), BELLS(11), BELLS(10), BELLS(9), BELLS(8), BELLS(7), BELLS(6), BELLS(5), BELLS(4), BELLS(3), BELLS(2), BELLS(2) };

struct middle { short v[PATCH * PATCH]; int weight, all; float own; };

static float varies(int weight, int square, int all) { return (float)weight * (float)square - (float)all * (float)all; }

PIXELS static void middle_of(struct middle *m, const unsigned char *in)
{
    uint32x4_t weight = vdupq_n_u32(0);
    int32x4_t all = vdupq_n_s32(0), square = all;

    for (int i = 0; i < PATCH * PATCH; i += 8) {
        const uint8x8_t by = u8x8(bell + i);
        const int16x8_t is = vreinterpretq_s16_u16(vsubl_u8(u8x8(in + i), vdup_n_u8(128))), own = vmulq_s16(vreinterpretq_s16_u16(vmovl_u8(by)), is);

        s16x8_to(m->v + i, own);
        weight = vpadalq_u16(weight, vmovl_u8(by));
        all = vpadalq_s16(all, own);
        square = vmlal_high_s16(vmlal_s16(square, vget_low_s16(own), vget_low_s16(is)), own, is);
    }
    m->weight = (int)vaddvq_u32(weight);
    m->all = vaddvq_s32(all);
    m->own = varies(m->weight, vaddvq_s32(square), m->all);
}

PIXELS static float like_middle(const struct middle *m, const unsigned char *in, int row)
{
    const float weight = (float)m->weight, least = weight * weight;
    uint32x4_t sum = vdupq_n_u32(0), squares = sum;
    int32x4_t both = vdupq_n_s32(0);
    int all, square;
    float d;

#if defined(__clang__)
#pragma clang loop unroll_count(2)
#endif
    for (int y = 0; y < PATCH; y++, in += row) {
        const uint8x8x3_t of = vld1_u8_x3(bell + y * PATCH), at = vld1_u8_x3(in);
        const int16x8x3_t own = vld1q_s16_x3(m->v + y * PATCH);

#if defined(__clang__)
#pragma clang loop unroll(full)
#endif
        for (int i = 0; i < 3; i++) {
            const uint16x8_t low = vmull_u8(of.val[i], at.val[i]), is = vmovl_u8(at.val[i]);

            sum = vpadalq_u16(sum, low);
            squares = vmlal_high_u16(vmlal_u16(squares, vget_low_u16(low), vget_low_u16(is)), low, is);
            both = vmlal_high_s16(vmlal_s16(both, vget_low_s16(own.val[i]), vreinterpret_s16_u16(vget_low_u16(is))), own.val[i], vreinterpretq_s16_u16(is));
        }
    }
    all = (int)vaddvq_u32(sum);
    square = (int)vaddvq_u32(squares) - 256 * all + 128 * 128 * m->weight;
    all -= 128 * m->weight;
    d = varies(m->weight, square, all);
    return (weight * (float)(vaddvq_s32(both) - 128 * m->all) - (float)m->all * (float)all) / __builtin_sqrtf((d < least ? least : d) * (m->own < least ? least : m->own));
}

/* Each SIMD store initializes four adjacent scores, including the padded tail. */
enum { NEAR_SIDE = 2 * NEAR + 1, NEAR_CAPACITY = (NEAR_SIDE * NEAR_SIDE + 3) & ~3 };

struct near { struct model of; const struct middle *by; const unsigned char *in; struct bird_origin at; int row; float r[NEAR_CAPACITY]; };

static float near_at(struct near *q, int x, int y)
{
    float *r = &q->r[(y + NEAR) * NEAR_SIDE + (x + NEAR)];

    if (*r < -8)
        *r = q->by ? like_middle(q->by, q->in + y * q->row + x, q->row) : like(&q->of, q->in + y * q->row + x, q->row);
    return *r;
}

static struct bird_origin climb(struct near *q, struct bird_origin at)
{
    for (int moved = 1; moved;) {
        struct bird_origin to = at;

        for (int k = 1; k < 9; k += 2) {
            const int x = at.x + k % 3 - 1, y = at.y + k / 3 - 1;

            if (__builtin_abs(x) <= NEAR && __builtin_abs(y) <= NEAR && near_at(q, x, y) > near_at(q, to.x, to.y))
                to = (struct bird_origin){ x, y };
        }
        moved = to.x != at.x || to.y != at.y;
        at = to;
    }
    return at;
}

static float refine(struct near *q, struct bird_origin from, struct bird_point *by)
{
    struct bird_origin at;
    float top;

    for (int i = 0; i < NEAR_CAPACITY; i += 4)
        f32x4_to(q->r + i, vdupq_n_f32(-9));
    at = q->at = climb(q, from);
    top = near_at(q, at.x, at.y);
    *by = (struct bird_point){ at.x + (__builtin_abs(at.x) < NEAR ? peak(near_at(q, at.x - 1, at.y), top, near_at(q, at.x + 1, at.y)) : 0), at.y + (__builtin_abs(at.y) < NEAR ? peak(near_at(q, at.x, at.y - 1), top, near_at(q, at.x, at.y + 1)) : 0) };
    return top;
}

static double lasts(struct near *q)
{
    const int x = q->at.x, y = q->at.y;
    double top, right, down, both, least;

    if (imax(__builtin_abs(x), __builtin_abs(y)) == NEAR)
        return 2 * NEAR;
    top = near_at(q, x, y);
    right = 2 * top - near_at(q, x - 1, y) - near_at(q, x + 1, y);
    down = 2 * top - near_at(q, x, y - 1) - near_at(q, x, y + 1);
    both = (2 * top - near_at(q, x - 1, y - 1) - near_at(q, x + 1, y + 1) - right - down) / 2;
    least = (right + down) / 2 - hyp((right - down) / 2, both);
    return 1 / root(max2(least, 1. / (PATCH * PATCH)));
}

PIXELS static void smaller(const unsigned char *in, int row, int n, unsigned char *out)
{
    for (int y = 0; y < n; y++, out += n) {
        const unsigned char *src = in + y * BY * row;
        int x = 0;

        for (; x + 8 <= n; x += 8) {
            uint16x8_t sum = vdupq_n_u16(BY * BY / 2);

            for (int i = 0; i < BY; i++) {
                const uint8x8x3_t q = vld3_u8(src + i * row + BY * x);

                sum = vaddw_u8(vaddw_u8(vaddw_u8(sum, q.val[0]), q.val[1]), q.val[2]);
            }
            u8x8_to(out + x, vmovn_u16(vuzp2q_u16(vreinterpretq_u16_u32(vmull_n_u16(vget_low_u16(sum), 7282)), vreinterpretq_u16_u32(vmull_high_n_u16(sum, 7282)))));
        }
        for (; x < n; x++) {
            unsigned sum = BY * BY / 2;
            for (int i = 0; i < BY; i++)
                for (int j = 0; j < BY; j++)
                    sum += src[i * row + x * BY + j];
            out[x] = (unsigned char)(sum / (BY * BY));
        }
    }
}

struct windows { int all[SMALL + 2 * WIDE + 8], square[SMALL + 2 * WIDE + 8]; };

PIXELS static void slides(struct windows *w, const signed char *in, int row, int n, int first)
{
    for (int x = 0; x < n; x += 8) {
        int16x8_t all = vdupq_n_s16(0);
        int32x4_t low = vdupq_n_s32(0), high = low;

        for (int y = first ? 0 : SMALL - 1; y < SMALL; y++) {
            const int8x8_t is = s8x8(in + y * row + x);
            const int16x8_t of = vmull_s8(is, is);

            all = vaddw_s8(all, is);
            low = vaddw_s16(low, vget_low_s16(of));
            high = vaddw_high_s16(high, of);
        }
        if (!first) {
            const int8x8_t was = s8x8(in - row + x);
            const int16x8_t of = vmull_s8(was, was);

            all = vsubw_s8(all, was);
            low = vaddq_s32(s32x4(w->square + x), vsubw_s16(low, vget_low_s16(of)));
            high = vaddq_s32(s32x4(w->square + x + 4), vsubw_high_s16(high, of));
        }
        s32x4_to(w->all + x, first ? vmovl_s16(vget_low_s16(all)) : vaddw_s16(s32x4(w->all + x), vget_low_s16(all)));
        s32x4_to(w->all + x + 4, first ? vmovl_high_s16(all) : vaddw_high_s16(s32x4(w->all + x + 4), all));
        s32x4_to(w->square + x, low);
        s32x4_to(w->square + x + 4, high);
    }
}

PIXELS static int32x4_t across(const int *v)
{
    const int32x4_t a = s32x4(v), b = s32x4(v + 4), c = s32x4(v + 8);
    const int32x4_t two = vaddq_s32(a, vextq_s32(a, b, 1)), next = vaddq_s32(b, vextq_s32(b, c, 1)), last = vaddq_s32(c, vextq_s32(c, c, 1));
    const int32x4_t four = vaddq_s32(two, vextq_s32(two, next, 2)), more = vaddq_s32(next, vextq_s32(next, last, 2));

    return vaddq_s32(four, more);
}

PIXELS static int32x4_t both_of(const int8x8_t *m, const signed char *in, int row)
{
    int32x4_t is[4] = { vdupq_n_s32(0), vdupq_n_s32(0), vdupq_n_s32(0), vdupq_n_s32(0) };

#if defined(__clang__)
#pragma clang loop unroll(full)
#endif
    for (int y = 0; y < SMALL; y += 2, in += 2 * row) {
        const int8x16_t a = s8x16(in), b = s8x16(in + row);

        is[0] = vpadalq_s16(is[0], vmlal_s8(vmull_s8(m[y], vget_low_s8(a)), m[y + 1], vget_low_s8(b)));
        is[1] = vpadalq_s16(is[1], vmlal_s8(vmull_s8(m[y], vget_low_s8(vextq_s8(a, a, 1))), m[y + 1], vget_low_s8(vextq_s8(b, b, 1))));
        is[2] = vpadalq_s16(is[2], vmlal_s8(vmull_s8(m[y], vget_low_s8(vextq_s8(a, a, 2))), m[y + 1], vget_low_s8(vextq_s8(b, b, 2))));
        is[3] = vpadalq_s16(is[3], vmlal_s8(vmull_s8(m[y], vget_low_s8(vextq_s8(a, a, 3))), m[y + 1], vget_low_s8(vextq_s8(b, b, 3))));
    }
    return vpaddq_s32(vpaddq_s32(is[0], is[1]), vpaddq_s32(is[2], is[3]));
}

PIXELS static float32x4_t spreads(int32x4_t square, int32x4_t all)
{
    return vcvtq_f32_s32(vmaxq_s32(vmlsq_s32(vshlq_n_s32(square, 6), all, all), vdupq_n_s32(SMALL * SMALL * SMALL * SMALL)));
}

PIXELS static void seeks(struct bird_patch *p, const struct model *m, int steps, float coarse, float *least)
{
    static const int count[4] = { 0, 1, 2, 3 };
    const int wide = 2 * steps + 1, small = SMALL + 2 * steps;
    const float32x4_t one = vdupq_n_f32(1), own = vdupq_n_f32(spread(m->square, m->all, SMALL));
    signed char *all_of = (signed char *)p->coarse;
    int8x8_t of[SMALL];
    struct windows w = { 0 };

    /* Rounded-up lanes are ignored by the mask but still read their values. */
    for (int i = 0; i < EDGE; i++)
        all_of[small * small + i] = 0;
    for (int i = 0; i < small * small; i += 16)
        s8x16_to(all_of + i, veorq_s8(s8x16(all_of + i), vdupq_n_s8(-128)));
    for (int y = 0; y < SMALL; y++)
        of[y] = s8x8(m->v + y * SMALL);
    for (int y = 0; y < wide; y++) {
        const int v = BY * (y - steps);
        const signed char *in = all_of + y * small;
        float32x4_t low = vdupq_n_f32(NOWHERE);

        slides(&w, in, small, small, !y);
        for (int x = 0; x < wide; x += 4) {
            const int32x4_t u = vmulq_n_s32(vaddq_s32(vdupq_n_s32(x - steps), s32x4(count)), BY);
            const float32x4_t far = vmulq_n_f32(vcvtq_f32_s32(vmlaq_s32(vdupq_n_s32(v * v), u, u)), coarse);
            const uint32x4_t out = vorrq_u32(vcgtq_f32(far, one), vcgeq_s32(vaddq_s32(vdupq_n_s32(x), s32x4(count)), vdupq_n_s32(wide)));
            float32x4_t like = vdupq_n_f32(0), doubts = vdupq_n_f32(NOWHERE);

            if (vminvq_u32(out) == 0) {
                const int32x4_t all = across(w.all + x);
                const float32x4_t r = vdivq_f32(vcvtq_f32_s32(vmlsq_n_s32(vshlq_n_s32(both_of(of, in + x, small), 6), all, (int)m->all)), vsqrtq_f32(vmulq_f32(own, spreads(across(w.square + x), all))));
                const float32x4_t up = vmaxq_f32(r, vdupq_n_f32(0)), missing = vfmsq_f32(one, up, up), away = vaddq_f32(one, far);
                const float32x4_t q = vmulq_f32(vmulq_f32(vmulq_f32(vmulq_f32(vmulq_f32(vmulq_f32(missing, missing), missing), missing), away), away), away);

                like = vbslq_f32(out, like, r);
                doubts = vbslq_f32(out, doubts, q);
            }
            f32x4_to(p->like[y] + x, like);
            f32x4_to(p->doubts[y] + x, doubts);
            low = vminq_f32(low, doubts);
        }
        least[y] = vminvq_f32(low);
    }
}

PIXELS static float least_of(const float *v, int n)
{
    float32x4_t low = vdupq_n_f32(NOWHERE);

    for (int i = 0; i < n; i += 4)
        low = vminq_f32(low, f32x4(v + i));
    return vminvq_f32(low);
}

PIXELS static void copy_out(const struct bird_plane *v, int x0, int y0, int n, unsigned char *out)
{
    const int from = iclip(-x0, 0, n - 1), to = iclip(v->w - x0, from + 1, n);
    const int left = iclip(x0 + from, 0, v->w - 1);

    for (int row = 0; row < n; row++, out += n) {
        const unsigned char *in = v->y + (long)iclip(y0 + row, 0, v->h - 1) * v->stride + left;
        int x = 0;

        for (; x < from; x++)
            out[x] = in[0];
        for (; x + 16 <= to; x += 16)
            u8x16_to(out + x, u8x16(in + (x - from)));
        for (; x < to; x++)
            out[x] = in[x - from];
        for (; x < n; x++)
            out[x] = in[to - from - 1];
    }
}

PIXELS static float find(struct bird_patch *p, const struct bird_piece *t, const struct bird_plane *v, struct bird_point at, double reach, struct bird_point *to, double *holds)
{
    enum { TOPS = 3, APART = PATCH / BY };
    const struct bird_origin from = origin(v, inside(at), t->pitch, PATCH);
    const int steps = bird_piece_steps(t, reach), wide = 2 * steps + 1, edge = BY * steps + NEAR, wide_of = PATCH + 2 * edge, small = SMALL + 2 * steps, left = from.x - edge * t->pitch, above = from.y - edge * t->pitch;
    const int within_it = t->pitch == 1 && left >= 0 && above >= 0 && left + wide_of <= v->w && above + wide_of < v->h, row = within_it ? v->stride : wide_of;
    const unsigned char *area = within_it ? v->y + (long)above * v->stride + left : p->area;
    const float within = (float)(reach * OWN_PX / t->pitch + 1), coarse = 1 / ((within + BY) * (within + BY)), fine = 1 / (within * within);
    struct bird_point place[TOPS];
    float least[2 * WIDE + 1], doubts[TOPS], alike[TOPS], most = NOWHERE, rest = 1, next = 0, r;
    struct near q;
    struct middle m;
    struct model whole;
    int is = 0, n = 0;

    if (!within_it && t->pitch == 1)
        copy_out(v, left, above, wide_of, p->area);
    else if (!within_it)
        sample(v, left, above, t->pitch, wide_of, p->area);
    smaller(t->t, PATCH, SMALL, p->small);
    smaller(area + (long)NEAR * row + NEAR, row, small, p->coarse);
    model_of(&whole, p->small, SMALL);
    q.by = holds ? &m : 0;
    if (holds)
        middle_of(&m, t->t);
    else
        model_of(&q.of, t->t, PATCH);
    q.row = row;
    seeks(p, &whole, steps, coarse, least);
    for (int tries = 0; tries < TOPS; tries++) {
        int bx = 0, by = 0;
        struct bird_origin start = { 0, 0 };
        struct bird_point near;
        float like, said;

        for (int y = 1; y < wide; y++)
            by = least[y] < least[by] ? y : by;
        if (least[by] >= NOWHERE)
            break;
        while (p->doubts[by][bx] > least[by])
            bx++;
        q.in = area + (long)(NEAR + BY * by) * row + NEAR + BY * bx;
        like = p->like[by][bx];
        said = least[by] / doubt(like, 0);
        if (bx && bx < wide - 1) {
            start.x = nearest(BY * peak(p->like[by][bx - 1], p->like[by][bx], p->like[by][bx + 1]));
            like += rises(p->like[by][bx - 1], p->like[by][bx], p->like[by][bx + 1]);
        }
        if (by && by < wide - 1) {
            start.y = nearest(BY * peak(p->like[by - 1][bx], p->like[by][bx], p->like[by + 1][bx]));
            like += rises(p->like[by - 1][bx], p->like[by][bx], p->like[by + 1][bx]);
        }
        said *= doubt((float)min2(like, FULLY), 0);
        most = n ? most : (float)min2(FAINT * max2(said, 1e-9), NOWHERE);
        if (said < most || !n) {
            r = refine(&q, start, &near);
            place[n] = (struct bird_point){ BY * (bx - steps) + near.x, BY * (by - steps) + near.y };
            doubts[n] = doubt(r, (float)(place[n].x * place[n].x + place[n].y * place[n].y) * fine);
            alike[n] = r;
            if (doubts[n] < doubts[is])
                is = n;
            if (holds && is == n)
                *holds = lasts(&q);
            n++;
        }
        for (int y = imax(by - 2, 0); y <= imin(by + 2, wide - 1); y++) {
            for (int x = imax(bx - 2, 0); x <= imin(bx + 2, wide - 1); x++)
                p->doubts[y][x] = NOWHERE;
            least[y] = least_of(p->doubts[y], wide);
        }
    }
    if (!n)
        return 0;
    *to = (struct bird_point){ t->at.x + (from.x - t->from.x + place[is].x * t->pitch) / v->w, t->at.y + (from.y - t->from.y + place[is].y * t->pitch) / v->h };
    for (int i = 0; i < n; i++)
        if (hyp(place[i].x - place[is].x, place[i].y - place[is].y) >= APART) {
            rest += 1 / (float)max2(doubts[i], 1e-9);
            next = (float)max2(next, alike[i]);
        }
    r = alike[is];
    rest *= (float)max2(doubts[is], 1e-9);
    if (rest >= 1 || (holds ? r <= CHANCE : (1 + r) * (1 - next) <= TWICE * (1 - r) * (1 + next)))
        return 0;
    return (float)max2((1 - r * r) / (r * r), 1e-3) / (holds ? 1 - rest : 1);
}

float bird_piece_find(struct bird_patch *p, const struct bird_piece *t, const struct bird_plane *v, struct bird_point at, double reach, struct bird_point *to) { return find(p, t, v, at, reach, to, 0); }

PIXELS void bird_scene_cut(struct bird_scene *p, const struct bird_plane *v)
{
    enum { HIGH = DOWN / FLOORS, STEP = 2 * ACROSS / LANES };

    _Static_assert(STEP == 64, "a lane is one load");
    for (int i = 0; i < FLOORS; i++)
        for (int k = 0; k < LANES; k++) {
            const unsigned char *in = v->y + (long)(SCENE_ROWS * i * HIGH) * v->stride + k * STEP;
            unsigned short *down = p->down[k] + i * HIGH;
            uint16x8x4_t sum = { { vdupq_n_u16(0), vdupq_n_u16(0), vdupq_n_u16(0), vdupq_n_u16(0) } };

            for (int j = 0; j < HIGH; j++, in += SCENE_ROWS * v->stride) {
                const uint8x16x4_t q = vld1q_u8_x4(in);
                uint16x8_t all = vpaddlq_u8(q.val[0]);

                sum.val[0] = vaddq_u16(sum.val[0], all);
                sum.val[1] = vpadalq_u8(sum.val[1], q.val[1]);
                sum.val[2] = vpadalq_u8(sum.val[2], q.val[2]);
                sum.val[3] = vpadalq_u8(sum.val[3], q.val[3]);
                *down++ = vaddvq_u16(vpadalq_u8(vpadalq_u8(vpadalq_u8(all, q.val[1]), q.val[2]), q.val[3]));
            }
            vst1q_u16_x4(p->across[i] + k * STEP / 2, sum);
        }
}

enum { GRAIN = 5, LOBE = 4, STEPS_OF = 16, POOL = 4 };
#define TWICE_ACROSS 1.72f
#define TWICE_DOWN 2.7f

struct profile { short v[ACROSS + 16]; uint64_t energy[ACROSS + 1]; };

static inline uint64x2_t adds_up(uint64x2_t v, uint64x2_t before) { return vaddq_u64(vaddq_u64(v, vextq_u64(vdupq_n_u64(0), v, 1)), vdupq_laneq_u64(before, 1)); }

PIXELS static void energy_of(struct profile *p, int n)
{
    const uint64x2_t least = vdupq_n_u64((unsigned long)(GREY * STEPS_OF * STEPS_OF + .5f));
    uint64x2x2_t sum = { { vdupq_n_u64(0), vdupq_n_u64(0) } };

    p->energy[0] = 0;
    for (int x = 0; x < n; x += 4) {
        const uint32x4_t v = vreinterpretq_u32_s32(vmull_s16(s16x4(p->v + x), s16x4(p->v + x)));

        sum.val[0] = adds_up(vaddw_u32(least, vget_low_u32(v)), sum.val[1]);
        sum.val[1] = adds_up(vaddw_high_u32(least, v), sum.val[0]);
        vst1q_u64_x2(p->energy + 1 + x, sum);
    }
    for (int x = n; x < n + 16; x += 8)
        s16x8_to(p->v + x, vdupq_n_s16(0));
}

PIXELS static void profile(int n, const unsigned short in[][n], unsigned int keep, float share, struct profile *out)
{
    unsigned int pad[ACROSS + 2 * GRAIN + 8], up[ACROSS + 2 * GRAIN + 8], *all = pad + GRAIN;
    const unsigned short *band[LANES];
    uint32x4_t sum = vdupq_n_u32(0);
    int kept = 0;

    for (; keep; keep &= keep - 1)
        band[kept++] = in[__builtin_ctz(keep)];
    for (int x = 0; x < n; x += 8) {
        uint32x4_t a = vdupq_n_u32(0), b = a;

        for (int i = 0; i < kept; i++) {
            const uint16x8_t v = u16x8(band[i] + x);

            a = vaddw_u16(a, vget_low_u16(v));
            b = vaddw_high_u16(b, v);
        }
        u32x4_to(all + x, a);
        u32x4_to(all + x + 4, b);
    }
    for (int i = 1; i <= GRAIN; i++) {
        all[-i] = all[0];
        all[n - 1 + i] = all[n - 1];
    }
    /* The final prefix sum reads up to three padded lanes. */
    for (int i = 0; i < 3; i++)
        pad[n + 2 * GRAIN + i] = 0;
    up[0] = 0;
    for (int x = 0; x < n + 2 * GRAIN; x += 4) {
        const uint32x4_t v = u32x4(pad + x), two = vaddq_u32(v, vextq_u32(vdupq_n_u32(0), v, 3));

        sum = vaddq_u32(vaddq_u32(two, vextq_u32(vdupq_n_u32(0), two, 2)), vdupq_laneq_u32(sum, 3));
        u32x4_to(up + 1 + x, sum);
    }
    for (int x = 0; x < n; x += 4) {
        const uint32x4_t box = vsubq_u32(u32x4(up + x + 2 * GRAIN + 1), u32x4(up + x));
        const int32x4_t v = vreinterpretq_s32_u32(vsubq_u32(vmulq_n_u32(u32x4(all + x), 2 * GRAIN + 1), box));

        s16x4_to(out->v + x, vqmovn_s32(vcvtnq_s32_f32(vmulq_n_f32(vcvtq_f32_s32(v), share * STEPS_OF / (2 * GRAIN + 1)))));
    }
    energy_of(out, n);
}

static void pooled(const struct profile *p, int n, struct profile *out)
{
    for (int x = 0; x < n / POOL; x++)
        out->v[x] = (short)((p->v[POOL * x] + p->v[POOL * x + 1] + p->v[POOL * x + 2] + p->v[POOL * x + 3]) / 2);
    energy_of(out, n / POOL);
}

PIXELS static float same(const struct profile *a, const struct profile *b, int n, int u)
{
    const int from = imax(-u, 0), to = imax(u, 0), m = n - from - to;
    int32x4_t sum = vdupq_n_s32(0);

    for (int x = 0; x < m; x += 16) {
        const int16x8x2_t p = vld1q_s16_x2(a->v + from + x), q = vld1q_s16_x2(b->v + to + x);

#if defined(__clang__)
#pragma clang loop unroll(full)
#endif
        for (int i = 0; i < 2; i++)
            sum = vmlal_high_s16(vmlal_s16(sum, vget_low_s16(p.val[i]), vget_low_s16(q.val[i])), p.val[i], q.val[i]);
    }
    return (float)vaddlvq_s32(sum) / __builtin_sqrtf((float)(a->energy[from + m] - a->energy[from]) * (float)(b->energy[to + m] - b->energy[to]));
}

static int slide(int n, const unsigned short was[][n], const unsigned short is[][n], int bands, unsigned int free, int gone, int pixels, double *by)
{
    enum { ASKED = 3, UNREAD = -9 };
    const unsigned int all = (1u << bands) - 1, keep = gone < 0 ? free & free >> -gone : free & free << gone & all, from_was = gone < 0 ? keep << -gone : keep >> gone;
    const int most = 3 * n / 8, left = __builtin_popcount(keep), low = most / POOL;
    struct profile a, b, c, d;
    float r[3 * ACROSS / 4 + 2 * POOL + 1], rough[2 * (3 * ACROSS / 8 / POOL) + 1], next = 0;
    int top = -1, asked[ASKED] = { iclip(nearest(*by * n), -most, most) };

    if (left < 2)
        return 0;
    profile(n, was, from_was, 1.f / (float)(left * pixels), &a);
    profile(n, is, keep, 1.f / (float)(left * pixels), &b);
    pooled(&a, n, &c);
    pooled(&b, n, &d);
    for (int u = -low; u <= low; u++)
        rough[u + low] = same(&c, &d, n / POOL, u);
    for (int k = 1; k < ASKED; k++) {
        int best = 0;

        for (int i = 1; i <= 2 * low; i++)
            if (rough[i] > rough[best])
                best = i;
        asked[k] = (best - low) * POOL;
        for (int i = imax(best - 1, 0); i <= imin(best + 1, 2 * low); i++)
            rough[i] = UNREAD;
    }
    for (int i = 0; i <= 2 * most; i++)
        r[i] = UNREAD;
    for (int k = 0; k < ASKED; k++)
        for (int at = asked[k] + most, best = -1; at != best;) {
            best = at;
            for (int u = imax(best - 1, 0); u <= imin(best + 1, 2 * most); u++) {
                if (r[u] == UNREAD)
                    r[u] = same(&a, &b, n, u - most);
                at = r[u] > r[at] ? u : at;
            }
            top = top < 0 || r[at] > r[top] ? at : top;
        }
    for (int i = 0; i <= 2 * most; i++)
        if ((i < top - LOBE || i > top + LOBE) && r[i] > next)
            next = r[i];
    if (!top || top == 2 * most || r[top - 1] == UNREAD || r[top + 1] == UNREAD || (1 + r[top]) * (1 - next) < (n == ACROSS ? TWICE_ACROSS : TWICE_DOWN) * (1 - r[top]) * (1 + next))
        return 0;
    *by = (top - most + peak(r[top - 1], r[top], r[top + 1])) / n;
    return 1;
}

static int bands_gone(double by, int bands) { return nearest(by * bands); }

int bird_scene_find(const struct bird_scene *was, const struct bird_scene *is, struct bird_box bird, struct bird_box frame, struct bird_point *by)
{
    const struct bird_box b = wider(bird, MARGIN);
    unsigned int floors = 0, lanes = 0;
    int across, down;

    for (int i = 0; i < FLOORS; i++)
        floors |= (unsigned int)((b.y0 * FLOORS >= i + 1 || b.y1 * FLOORS <= i) && frame.y0 * FLOORS < i + .5 && frame.y1 * FLOORS > i + .5) << i;
    for (int i = 0; i < LANES; i++)
        lanes |= (unsigned int)((b.x0 * LANES >= i + 1 || b.x1 * LANES <= i) && frame.x0 * LANES < i + .5 && frame.x1 * LANES > i + .5) << i;
    across = slide(ACROSS, was->across, is->across, FLOORS, floors, 0, 2 * (DOWN / FLOORS), &by->x);
    down = slide(DOWN, was->down, is->down, LANES, lanes, across ? bands_gone(by->x, LANES) : 0, 2 * ACROSS / LANES, &by->y);
    if (down && !across)
        across = slide(ACROSS, was->across, is->across, FLOORS, floors, bands_gone(by->y, FLOORS), 2 * (DOWN / FLOORS), &by->x);
    *by = (struct bird_point){ across ? by->x : 0, down ? by->y : 0 };
    return across | down << 1;
}

float bird_crop_find(struct bird_patch *p, const struct bird_piece *t, const struct bird_crop *c, const unsigned char *in, struct bird_point at, double reach, struct bird_point *to, double *holds)
{
    const struct bird_plane v = { in, CROP, CROP, CROP };
    const struct bird_point here = in_crop(c, at);
    struct bird_point seen;
    const float unlike = crop_holds(here) ? find(p, t, &v, here, reach * c->w / (c->pitch * OWN_PX), &seen, holds) : 0;

    if (unlike > 0)
        *to = (struct bird_point){ (c->from.x + seen.x * CROP * c->pitch) / c->w, (c->from.y + seen.y * CROP * c->pitch) / c->h };
    return unlike;
}
