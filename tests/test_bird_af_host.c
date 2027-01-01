/* SPDX-License-Identifier: GPL-3.0-only */
/* Unit tests of modules/bird-af. They need an AArch64 processor: run_host_c_tests.sh builds them with the sanitizers on such a
 * computer, and check_bird_arm64.py builds them for the camera's processor and runs them in an emulator on any other. */
#define Z8_BIRD_AF_HOST_TEST 1
#define V71R7_HOST_TEST 1

#include <stddef.h>
#include <stdint.h>

#include "../modules/bird-af/rules/bird_all.c"
#include "../modules/bird-af/rules/bird_focus.c"
#include "../modules/bird-af/rules/bird_motion.c"
#include "../modules/bird-af/bird_link.h"
#include "../modules/bird-af/bird_record.c"
#include "../modules/bird-af/bird_picture.c"
#include "../modules/bird-af/bird_packet.c"

#if __STDC_HOSTED__
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static _Noreturn void fails(int code)
{
    fprintf(stderr, "bird-af test failed (%d)\n", code);
    abort();
}
#else
volatile int failed;

#define assert(x) do { if (!(x)) fails(__LINE__); } while (0)

static __attribute__((noreturn, noinline)) void fails(int line)
{
    failed = line;
    for (;;)
        __asm__ volatile("brk #1");
}

void *memset(void *p, int v, size_t n)
{
    for (volatile unsigned char *q = p; n; n--)
        *q++ = (unsigned char)v;
    return p;
}

void *memcpy(void *to, const void *from, size_t n)
{
    volatile unsigned char *a = to;

    for (const unsigned char *b = from; n; n--)
        *a++ = *b++;
    return to;
}
#endif

#define isfinite(x) __builtin_isfinite(x)
#define fabs(x) __builtin_fabs(x)
#define abs(x) __builtin_abs(x)
#define NAN __builtin_nan("")
#define ROOM(type) ({ static type room; memset(&room, 0, sizeof room); &room; })

Z8NfControlState z8_nf_host_ctrl;
Z8FpF2State z8_fp_f2_host_state;
struct bird_anchor z8_bird_host_anchor;
struct bird_memory z8_bird_host_memory;
struct bird_pictures z8_bird_host_pictures;
uint32_t z8_bird_host_ms, z8_bird_host_photo_area;

int bird_switch(uint32_t which) { return z8_bird_switch(&z8_bird_host_anchor.options, which); }

static void test_math_ex_and_share(void)
{
    static const double ex_xs[] = {
        -1e9, -10000.0, -750.0, -711.0, -710.0, -700.001, -700.0, -699.9,
        -100.0, -10.0, -1.0, 0.0, 1.0, 10.0, 100.0, 699.9, 700.0,
        700.001, 710.0, 711.0, 750.0, 1000.0, 1420.0, 10000.0, 1e9
    };
    double prev = -1.0;

    for (size_t i = 0; i < sizeof(ex_xs) / sizeof(ex_xs[0]); i++) {
        double x = ex_xs[i];
        double v = ex(x);
        assert(isfinite(v));
        assert(v >= 0.0);
        assert(v >= prev);
        if (x < -700.0)
            assert(v == 0.0);
        if (x >= -700.0)
            assert(v > 0.0);
        prev = v;
    }
    assert(fabs(ex(0.0) - 1.0) < 1e-12);
    assert(fabs(ex(1.0) - 2.718281828459045) < 1e-12);
    assert(fabs(ex(-1.0) - 0.36787944117144233) < 1e-12);
    assert(ex(700.0) > 1e303 && isfinite(ex(700.0)));
    assert(ex(710.0) > ex(700.0) && isfinite(ex(710.0)));
    assert(ex(10000.0) == ex(750.0) && isfinite(ex(10000.0)));
    assert(ex(NAN) == 0.0);

    static const double sh_xs[] = {
        -1e9, -10000.0, -1420.0, -750.0, -711.0, -710.0, -709.0, -700.0,
        -699.9, -50.0, -10.0, -1.0, 0.0, 1.0, 10.0, 50.0, 699.9, 700.0,
        709.0, 710.0, 711.0, 750.0, 1420.0, 10000.0, 1e9
    };
    prev = -1.0;
    for (size_t i = 0; i < sizeof(sh_xs) / sizeof(sh_xs[0]); i++) {
        double x = sh_xs[i];
        double v = share(x);
        assert(isfinite(v));
        assert(v >= 0.0 && v <= 1.0);
        assert(v >= prev);
        if (x <= -700.0)
            assert(v == 0.0);
        if (x >= 700.0)
            assert(v == 1.0);
        prev = v;
    }
    assert(fabs(share(0.0) - 0.5) < 1e-12);
    assert(fabs(share(1.0) + share(-1.0) - 1.0) < 1e-12);
    assert(fabs(share(10.0) + share(-10.0) - 1.0) < 1e-12);
    assert(share(NAN) == 0.0);

    /* Dense sweep across [-1500, +1500] checking monotonicity and no sign-flip */
    prev = 0.0;
    for (int step = -3000; step <= 3000; step++) {
        double x = step * 0.5;
        double v = share(x);
        assert(isfinite(v));
        assert(v >= 0.0 && v <= 1.0);
        assert(v >= prev);
        prev = v;
    }
}

static void check_filter(const struct bird_focus *f, const double *out)
{
    assert(isfinite(out[0]) && isfinite(out[1]));
    assert(isfinite(f->is.x) && isfinite(f->is.v) && isfinite(f->is.xv) && isfinite(f->off));
    assert(isfinite(f->is.xx) && f->is.xx >= 0.0 && isfinite(f->is.vv) && f->is.vv >= 0.0);
}

/* One picture: `in` where a cell touches the box, `out` elsewhere */
static void cells(struct bird_cells *c, int step, int strip, const struct bird_box *b, int in, int out)
{
    c->first = step == 256 ? 0 : 7;
    c->step = step;
    c->strip = strip;
    for (int i = 0; i < CELLS; i++) {
        const double x = (416 + c->first * 256 + i % CELLS_X * step) / 8256., y = (304 + i / CELLS_X * 288 + strip * 96) / 5504.;

        c->d[i] = x < b->x1 && x + 256 / 8256. > b->x0 && y < b->y1 && y + 96 / 5504. > b->y0 ? in : out;
        c->rank[i] = 0;
    }
}

static void goes_on(struct bird_focus *f, double ms, double sent, int d, double *out)
{
    const struct bird_read r = { .d = d, .spread = f->read.spread };

    (void)bird_follow(f, ms, sent, &r, (struct bird_reach){ -1e12, 1e12 }, out);
}

static void test_focus_duplicate_timestamps_and_read(void)
{
    static struct bird_focus f;
    double out[2] = { 0.0, 0.0 };

    bird_focus_start(&f);
    bird_lens(&f, 5.6, 0.1, 0, 0);
    bird_follow_start(&f);
    assert(bird_in_focus(&f, 1000.0, 0, 0.0, 0) == 0);

    /* 1. The first reading is the order */
    goes_on(&f, 1000.0, 0.0, 0, out);
    check_filter(&f, out);
    assert(out[0] == 0.0 && out[1] == 0.0);

    /* 2. Multiple large-jump readings at identical timestamp ms = 1033.0 */
    for (int i = 0; i < 6; i++) {
        goes_on(&f, 1033.0, out[0], (5000 + i * 1000) * 256, out);
        check_filter(&f, out);
    }
    assert(bird_in_focus(&f, 1033.0, 0, out[0] / 256.0, 0) == 0);

    /* 3. Backward timestamp (ms < f.t) must not produce negative variance or NaN */
    goes_on(&f, 1020.0, out[0], 5500 * 256, out);
    check_filter(&f, out);

    /* 4. A bird that flies away steadily is followed at its speed (3 m/s on the image side).  It is in focus where the lens is with it once its place is known: not by the first readings of a single cell (72 um), but by those of a second */
    for (int four = 0; four < 2; four++) {
        bird_focus_start(&f);
        bird_lens(&f, 5.6, 0.1, 0, 0);
        f.read.spread = four ? 36.0 : 72.0;
        for (int i = 0; i <= 30; i++) {
            goes_on(&f, 2000.0 + i * 33.0, out[0] + out[1] * 33.0, (1000 + i * 99) * 256, out);
            check_filter(&f, out);
            assert(four || i > 3 || !bird_in_focus(&f, 2000.0 + i * 33.0, 0, out[0] / 256.0, 0));
        }
        assert(fabs(out[0] / 256.0 - (1000 + 30 * 99)) < 40.0);
        assert(fabs(out[1] / 256.0 - 3.0) < 0.5);
        assert(bird_in_focus(&f, 2990.0, 0, out[0] / 256.0, 0) == 1);
    }
    assert(bird_in_focus(&f, 2990.0, 0, out[0] / 256.0 + 100.0, 1) == 0);          /* 13 um for each f-number */

    /* A gap in the readings keeps the order going */
    goes_on(&f, 3023.0, out[0] + out[1] * 33.0, BIRD_INVALID, out);
    check_filter(&f, out);
    for (int i = 1; i < 30; i++)
        goes_on(&f, 3023.0 + i * 33.0, out[0] + out[1] * 33.0, BIRD_INVALID, out);
    assert(bird_in_focus(&f, 3980.0, 0, out[0] / 256.0, 1) == 0);

    /* 5. The bird stands before the ground, on ordinary and on fine columns */
    const struct bird_box body = { 0.40, 0.40, 0.60, 0.60 }, aim = { 0.46, 0.44, 0.54, 0.52 };
    for (int step = 256; step >= 128; step /= 2) {
        bird_focus_start(&f);
        cells(bird_next(&f), step, 1, &body, 1000 * 256, 4000 * 256);
        const int r1 = bird_read(&f, 1000.0, 1, BIRD_HEAD, &body, &aim, 2000 * 256).d;
        assert(r1 != BIRD_INVALID);
        assert(abs(r1 - 1000 * 256) < 100 * 256);
    }

    /* Degenerate zero-size box must not NaN/crash */
    const struct bird_box zero_box = { 0.50, 0.50, 0.50, 0.50 };
    cells(bird_next(&f), 256, 0, &body, 1000 * 256, 4000 * 256);
    (void)bird_read(&f, 1000.0, 2, BIRD_HEAD, &zero_box, &zero_box, 1000 * 256);
    assert(isfinite(f.read.spread) && isfinite(f.noise));

    /* Without any cell the first reading is that of the camera, and later there is none */
    bird_focus_start(&f);
    cells(bird_next(&f), 256, 1, &body, BIRD_INVALID, BIRD_INVALID);
    assert(bird_read(&f, 1000.0, 1, BIRD_HEAD, &body, &aim, 1234).d == 1234);
    goes_on(&f, 1000.0, 0.0, 1234, out);
    cells(bird_next(&f), 256, 1, &body, BIRD_INVALID, BIRD_INVALID);
    assert(bird_read(&f, 1000.0, 1, BIRD_HEAD, &body, &aim, 1234).d == BIRD_INVALID);

    /* The last picture shows the ground alone where those before had the bird: there is no bird, and an end to the search for it */
    const struct bird_box corner_box = { 0.0, 0.0, 0.25, 0.25 };
    bird_focus_start(&f);
    for (int k = 0; k < 5; k++) {
        cells(bird_next(&f), 256, 1, &corner_box, k < 4 ? 1000 * 256 : 4000 * 256, 4000 * 256);
        const int r = bird_read(&f, 1000.0 + k * 16.0, 1, BIRD_HEAD, &corner_box, &corner_box, 0).d;
        assert(r == BIRD_INVALID || abs(r - 1000 * 256) < 100 * 256 || k == 4);
        goes_on(&f, 1000.0 + k * 16.0, 0.0, r, out);
    }

    /* 6. A twig across the bird: lines that agree change nothing, one line on the twig pulls nothing, and once the bird is known one free line is enough */
    static const int on_twig[] = { 0, 1, 3 };
    int alone = 0;
    for (int k = 0; k < 3; k++) {
        const struct bird_box small = { 0.46, 0.47, 0.54, 0.53 };

        bird_focus_start(&f);
        for (int turn = 0; turn < 4; turn++) {
            struct bird_cells *c = bird_next(&f);

            cells(c, 256, 1, &small, 1000 * 256, 4000 * 256);
            for (int i = 0; i < CELLS; i++) {
                const int row = c->d[i] == 1000 * 256 || (i / CELLS_X == CELLS_Y / 2 && k == 2), twigs = row && (k < 2 || turn) ? on_twig[k] : 0;
                const float own = (float)(c->d[i] / 256);

                for (int l = 0; l < LINES; l++)
                    f.lines[i][l] = (struct bird_line){ l < twigs ? 400.f : own, 40.f };
                c->d[i] = (int)((twigs * 400. + (LINES - twigs) * own) / LINES * 256);
            }
            const int r = bird_read(&f, 1000.0 + turn * 16.0, 1, BIRD_HEAD, &small, &small, 0).d;
            assert(r != BIRD_INVALID && abs(r - 1000 * 256) < 40 * 256);
            if (!k && !turn)
                alone = r;
            goes_on(&f, 1000.0 + turn * 16.0, 0.0, r, out);
        }
    }
    bird_focus_start(&f);
    clear(f.lines, sizeof f.lines);
    const struct bird_box small = { 0.46, 0.47, 0.54, 0.53 };
    cells(bird_next(&f), 256, 1, &small, 1000 * 256, 4000 * 256);
    assert(bird_read(&f, 1000.0, 1, BIRD_HEAD, &small, &small, 0).d == alone);

    /* 7. Single point: a twig one cell beside the point is not read */
    const struct bird_box under = { 0.49, 0.47, 0.51, 0.53 };
    bird_focus_start(&f);
    cells(bird_next(&f), 128, 1, &under, 1000 * 256, 4000 * 256);
    const int r2 = bird_read_point(&f, 1000.0, (struct bird_point){ 0.50, 0.50 }, 4000 * 256, 0).d;
    assert(r2 != BIRD_INVALID && abs(r2 - 1000 * 256) < 100 * 256);
}

static void fill_textured_luma(uint8_t *buf, int w, int h, int shift_x, int shift_y)
{
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int sx = x - shift_x;
            int sy = y - shift_y;
            unsigned v = 128u;
            /* Multi-frequency deterministic texture (non-periodic across patch window) */
            int dx = sx - w / 2;
            int dy = sy - h / 2;
            int r2 = dx * dx + dy * dy;
            v = (unsigned)(128 + ((sx * 7 + sy * 13) & 31) - 16);
            if (((sx / 5) ^ (sy / 7)) & 1)
                v += 32;
            if (r2 < 24 * 24)
                v += 60;
            if (dx > -6 && dx < 6 && dy > -14 && dy < 2)
                v = 20;
            if (v > 255)
                v = 255;
            buf[y * w + x] = (uint8_t)v;
        }
    }
}

static struct bird_patch patch;
static struct bird_piece piece;
static uint8_t before[OWN_PX * OWN_ROWS], after[OWN_PX * OWN_ROWS];

/* The first reading after the press lay on the ground before the bird: the place starts at the bird and has no speed.  A bird that flies away from the first reading on keeps its speed */
static void test_first_reading_is_wrong(void)
{
    static struct bird_focus f;
    double out[2] = { 0.0, 0.0 };

    for (int flies = 0; flies < 2; flies++) {
        bird_focus_start(&f);
        bird_lens(&f, 5.6, 0.1, 0, 0);
        bird_follow_start(&f);
        f.read.spread = 36.0;
        goes_on(&f, 1000.0, 0.0, (flies ? 0 : 925) * 256, out);
        for (int i = 1; i <= 12; i++) {
            goes_on(&f, 1000.0 + i * 24.0, out[0] + out[1] * 24.0, (flies ? i * 72 : 0) * 256, out);
            check_filter(&f, out);
            assert(flies || fabs(out[1] / 256.0) < 0.3);
        }
        assert(fabs(out[0] / 256.0 - (flies ? 12 * 72 : 0)) < 40.0);
        assert(fabs(out[1] / 256.0 - (flies ? 3.0 : 0.0)) < 0.6);
    }
}

/* A bird that flies straight at a 400 mm lens at 15 m/s: the nearer it is, the faster the lens has to go.  The order leads to where the bird is 57 ms after the picture, not behind it */
static void test_flies_at_the_camera(void)
{
    static struct bird_focus f;
    double out[2] = { 0.0, 0.0 }, straight = 0.0;

    bird_focus_start(&f);
    for (int i = 0; i * 0.016 * 15.0 < 11.0; i++) {
        const double ms = 1000.0 + i * 16.0, from = 20.0 - i * 0.016 * 15.0, is = 160000.0 / from, then = 160000.0 / (from - 0.057 * 15.0), extends = f.started ? -f.is.x : is;

        bird_lens(&f, 4.0, extends / 400000.0, extends, 0);
        f.read.spread = 30.0;
        goes_on(&f, ms, 0.0, (int)(-is * 256.0), out);
        check_filter(&f, out);
        if (i > 20) {
            const double to = f.is.x + f.is.v * bird_bends(&f, f.is.v, 0.057) * 0.057;

            assert(fabs(to + then) < 20.0);
            straight = f.is.x + f.is.v * 0.057 + then;
        }
    }
    assert(straight > 100.0);
}

/* A bird that sits 5 m before a 600 mm lens is in focus, however near */
static void test_sits_near(void)
{
    static struct bird_focus f;
    double out[2] = { 0.0, 0.0 };

    bird_focus_start(&f);
    for (int i = 0; i < 60; i++) {
        bird_lens(&f, 4.0, 0.136, 81600.0, 0);
        f.read.spread = 30.0;
        goes_on(&f, 1000.0 + i * 16.0, out[0], (i & 1 ? 12 : -12) * 256, out);
    }
    assert(bird_in_focus(&f, 1944.0, 40.0, 0.0, 0) == 1);
    assert(bird_in_focus(&f, 1944.0, 40.0, 100.0, 1) == 0);
}

/* AF-ON again on the same bird: one stray reading does not take the lens from it */
static void test_same_bird_again(void)
{
    static struct bird_focus f;
    const struct bird_manner as = { .sure = 1, .looked = 1, .own = 1, .wait = 1000.0, .swing = 1e6 };
    double out[2] = { 0.0, 0.0 };

    bird_focus_start(&f);
    for (int i = 0; i < 40; i++) {
        bird_lens(&f, 5.6, 0.06, 36000.0, 0);
        f.read.spread = 30.0;
        bird_follow_as(&f, &as);
        if (i == 30)
            bird_follow_again(&f);
        goes_on(&f, 1000.0 + i * 16.0 + (i < 30 ? 0.0 : 300.0), out[0], (i == 30 ? -1440 : 0) * 256, out);
        assert(fabs(out[0]) < 30.0 * 256.0);
    }
}

/* The bird sat, went unread for a while, and the first reading after that lies on something else: one reading that only the grown uncertainty lets in does not move the place, two that agree do */
static void test_stray_after_a_gap(void)
{
    static struct bird_focus f;
    const struct bird_manner as = { .sure = 1, .looked = 1, .own = 1, .wait = 1000.0, .swing = 1e6 };
    double out[2] = { 0.0, 0.0 };

    for (int far = 300; far <= 1500; far += 100)
        for (int moved = 0; moved < 2; moved++) {
            bird_focus_start(&f);
            for (int i = 0; i < 46; i++) {
                bird_lens(&f, 5.6, 0.06, 36000.0, 0);
                f.read.spread = 30.0;
                bird_follow_as(&f, &as);
                goes_on(&f, 1000.0 + i * 16.0 + (i < 40 ? 0.0 : 700.0), out[0], (i == 40 || (moved && i > 40) ? far : 0) * 256, out);
                if (!moved && fabs(f.is.x) >= 40.0) fails(30000 + far);
            }
            assert(!moved || fabs(f.is.x - far) < 60.0);
        }
}

static double dice(uint32_t *seed) { return (double)((*seed = *seed * 1103515245u + 12345u) >> 8 & 0xffffu) / 65536.0; }

struct trial { double at, reads_to, wrong, blank, strays, large, tied, number, first; int fast, ends, tells; };

/* One search of a lens that stands at 0: readings until it is found, and how far off, px of blur; 0 when the search ends without */
static int searched(const struct trial *t, uint32_t *seed, double *off)
{
    static struct bird_focus f;
    static struct bird_search q;
    const struct bird_manner as = { .fast = t->fast, .sure = 1, .looked = 1, .wait = 1000.0, .swing = t->fast ? 1e7 : 5e5 };
    const double px = t->number * 4.35, each = 1000.0 / 60.0;
    const struct bird_ends ends = { -300.0 * px, 900.0 * px, t->ends, t->ends };
    double lens = 0.0, to[2] = { 0.0, 0.0 };

    memset(&q, 0, sizeof q);
    q.each = each;
    q.order = 2 * each;
    bird_focus_start(&f);
    bird_lens(&f, t->number, t->large, 0.0, 0.0);
    bird_follow_as(&f, &as);
    bird_search_begins(&q, &f, lens, ends, t->first != 0.0 ? t->first * px : ends.low, !t->fast, 0);
    for (int i = 1; i < 300 && !bird_search_over(&q); i++) {
        const double ms = 1000.0 + i * each, is = t->at * px, way = is - lens, luck = dice(seed);
        struct bird_read r = { .d = BIRD_INVALID, .spread = 3.0 * px };

        if (luck < t->strays)
            r.d = (int)((lens + (dice(seed) - .5) * 600.0 * px) * 256.0);
        else if (fabs(way) <= t->reads_to * px && dice(seed) >= t->blank)
            r.d = (int)((is + t->wrong * way + (dice(seed) - .5) * 6.0 * px) * 256.0);
        else if (t->tells && fabs(way) > t->reads_to * px)
            r.d = (int)((lens + (t->tied + (dice(seed) - .5) * 6.0) * px) * 256.0);
        bird_search_hears(&q, &f, ms, r.d != BIRD_INVALID ? BIRD_HEARD : BIRD_MISSED);
        if (r.d != BIRD_INVALID && bird_search_finds(&q, &f, lens, &r)) {
            *off = fabs(r.d / 256.0 - is) / px;
            return i;
        }
        bird_search_goes(&q, &f, each, lens, ends, to);
        lens = clip(lens + clip(to[0] - lens, -60.0 * px, 60.0 * px), ends.low, ends.high);
    }
    return 0;
}

/* Whatever a lens and the light let the cells read, a search finds it: read from near or from far only, wrong by any part of the way, at any place, with stray readings between, ends known or not, and wherever a bird of its size was expected */
static void test_search_finds(void)
{
    static const double reads_to[] = { 30.0, 60.0, 100.0, 150.0, 250.0 }, wrong[] = { 0.0, 0.12, 0.4, -0.3 }, at[] = { -200.0, 90.0, 250.0, 700.0 }, first[] = { 0.0, -150.0, 150.0, 1200.0 };
    uint32_t seed = 7;
    double off;

    for (int a = 0; a < 5; a++)
        for (int b = 0; b < 4; b++)
            for (int c = 0; c < 4; c++)
                for (int fast = 0; fast < 2; fast++)
                    for (int ends = 0; ends < 8; ends++) {
                        const struct trial t = { .first = first[ends / 2], .at = at[c], .reads_to = reads_to[a], .wrong = wrong[b], .blank = .33, .strays = .05, .large = .02, .number = c & 1 ? 2.8 : 8.0, .fast = fast, .ends = ends & 1 };
                        int found = 0;

                        for (int i = 0; i < 10; i++)
                            found += searched(&t, &seed, &off) > 0 && off <= 40.0;
                        if (found < 8) fails(100000 + a * 10000 + b * 1000 + c * 100 + fast * 10 + ends);
                    }
}

/* What is far out of focus reads as if it hung before the lens, or by most of its way too short: the search does not stop before the lens is there */
static void test_search_leaves_the_lens(void)
{
    uint32_t seed = 17;
    double off;

    for (int large = 2; large <= 10; large += 4)
        for (int kind = 0; kind < 6; kind++) {
            const struct trial t = { .at = kind < 3 ? 300.0 : 250.0, .reads_to = kind < 3 ? 60.0 : 1000.0, .wrong = kind < 3 ? 0.0 : -.3 - .2 * (kind - 3), .strays = .05, .large = large / 100.0, .number = 5.6, .tied = 15.0 + 5.0 * kind, .fast = 1, .ends = 1, .tells = kind < 3 };
            int found = 0;

            for (int i = 0; i < 20; i++)
                found += searched(&t, &seed, &off) > 0 && off <= 40.0;
            if (found < 17) fails(400000 + large * 1000 + kind * 100 + found);
        }
}

/* Stray readings alone are no bird: at most one search in twenty takes them for one */
static void test_search_strays(void)
{
    const struct trial t = { .at = 1e6, .strays = .4, .large = .02, .number = 5.6, .fast = 1, .ends = 1 };
    uint32_t seed = 11;
    double off;
    int taken = 0;

    for (int i = 0; i < 100; i++)
        taken += searched(&t, &seed, &off) > 0;
    if (taken > 5) fails(200000 + taken);
}

/* The strip on the point sees nothing.  One beside it that reads something else says so, one beside it that sees nothing either is no answer for the point */
static void test_point_between_strips(void)
{
    static struct bird_focus f;
    const struct bird_box all = { 0.0, 0.0, 1.0, 1.0 };

    for (int blank = 0; blank < 2; blank++) {
        struct bird_read r = { 0 };

        bird_focus_start(&f);
        for (int turn = 0; turn < 3; turn++) {
            struct bird_cells *c = bird_next(&f);

            cells(c, 128, turn, &all, 1000 * 256, 1000 * 256);
            for (int i = 0; blank && i < CELLS; i++)
                c->d[i] = BIRD_INVALID;
            r = bird_read_point(&f, 1000.0 + turn * 16.0, (struct bird_point){ 0.50, (304 + CELLS_Y / 2 * 288 + 48) / 5504. }, 4000 * 256, 0);
            assert(turn || blank || r.d != BIRD_INVALID);
            assert(!turn || r.d == BIRD_INVALID);
            assert(!turn || r.passed == (blank ? BIRD_BLANK_BESIDE : BIRD_BESIDE));
        }
    }
}

/* Looks that show the bird sharper at one place of the lens than at another say on which side of the middle it is */
static void test_looks_say_where(void)
{
    static struct bird_sharp q;

    bird_sharp_start(&q);
    for (int i = 0; i < 4; i++)
        bird_sharp_sees(&q, 1000u + 100u * i, 0.0, 0.05, 40.0, 1);
    assert(q.can.near <= -ANYWHERE && q.can.far >= ANYWHERE);
    assert(bird_sharp_here(&q, 0.0, 40.0) && !bird_sharp_here(&q, 600.0, 40.0));
    for (int i = 4; i < 8; i++)
        bird_sharp_sees(&q, 1000u + 100u * i, 600.0, 0.50, 40.0, 1);
    assert(q.can.near <= -ANYWHERE && fabs(q.can.far - 300.0) < 1.0);
    assert(!bird_sharp_here(&q, 600.0, 40.0));
    bird_sharp_goes(&q, 50.0);
    assert(fabs(q.can.far - 350.0) < 1.0);
    bird_sharp_sees(&q, 1000000u, 0.0, 0.50, 40.0, 1);          /* a bird does not keep its place for a quarter of an hour */
    assert(q.can.far >= ANYWHERE);
}

static void test_patch_edges(void)
{
    enum { W = 97, H = 53, MAX_N = 36, TAIL = 16 };
    unsigned char image[W * H], out[MAX_N * MAX_N + TAIL];
    const struct bird_plane v = { .y = image, .w = W, .h = H, .stride = W };

    /* No padding, even on the last row. Check clipped windows against the
     * same fixed-point quantizer applied to individual source pixels. */
    for (int i = 0; i < W * H; i++)
        image[i] = (unsigned char)(i * 131 + i / W * 13);
    for (int n = PATCH; n <= MAX_N; n += 12) {
        for (int k = 1; k <= COARSEST; k++) {
            const int width = n * k, half = width / 2;
            const int corners[][2] = {
                { -half, -half }, { W - half, -half }, { -half, H - half },
                { W - half, H - half }, { W - width, H - width },
                { -width - 1, -width - 1 }, { W + 1, H + 1 }, { 1, 1 }
            };
            int order = 0;
            while ((1 << order) < k * k)
                order++;
            const unsigned scale = (((1u << (16 + order)) / (k * k)) + 1) / 2;
            for (unsigned c = 0; c < sizeof corners / sizeof *corners; c++) {
                const int x0 = corners[c][0], y0 = corners[c][1];
                memset(out, 0xa5, sizeof out);
                sample(&v, x0, y0, k, n, out);
                for (int p = 0; p < n * n; p++) {
                    unsigned sum = 0;
                    for (int i = 0; i < k; i++)
                        for (int j = 0; j < k; j++)
                            sum += image[iclip(y0 + (p / n) * k + i, 0, H - 1) * W +
                                         iclip(x0 + (p % n) * k + j, 0, W - 1)];
                    assert(out[p] == ((sum * scale + (1u << (14 + order))) >> (15 + order)));
                }
                for (int i = 0; i < TAIL; i++)
                    assert(out[n * n + i] == 0xa5);
                if (k == 1) {
                    memset(out, 0xa5, sizeof out);
                    copy_out(&v, x0, y0, n, out);
                    for (int p = 0; p < n * n; p++)
                        assert(out[p] == image[iclip(y0 + p / n, 0, H - 1) * W + iclip(x0 + p % n, 0, W - 1)]);
                    for (int i = 0; i < TAIL; i++)
                        assert(out[n * n + i] == 0xa5);
                }
            }
        }
    }
    enum { N = 10, ROW = N * BY };
    unsigned char src[ROW * ROW];
    for (int i = 0; i < ROW * ROW; i++)
        src[i] = (unsigned char)(i * 71 + 5);
    memset(out, 0xa5, sizeof out);
    smaller(src, ROW, N, out);
    for (int p = 0; p < N * N; p++) {
        unsigned sum = BY * BY / 2;
        for (int i = 0; i < BY; i++)
            for (int j = 0; j < BY; j++)
                sum += src[(p / N * BY + i) * ROW + p % N * BY + j];
        assert(out[p] == sum / (BY * BY));
    }
    for (int i = 0; i < TAIL; i++)
        assert(out[N * N + i] == 0xa5);
}

static void test_motion_piece(void)
{
    const struct bird_plane p0 = { .y = before, .w = OWN_PX, .h = OWN_ROWS, .stride = OWN_PX }, p1 = { .y = after, .w = OWN_PX, .h = OWN_ROWS, .stride = OWN_PX };
    const struct bird_point at = { .5, .5 }, corners[4] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 } };
    struct bird_point to = { 0, 0 };

    fill_textured_luma(before, OWN_PX, OWN_ROWS, 0, 0);
    fill_textured_luma(after, OWN_PX, OWN_ROWS, 6, -4);
    bird_piece_cut(&piece, &p0, at, .12);
    assert(bird_piece_find(&patch, &piece, &p1, at, .05, &to) > 0);
    assert(fabs((to.x - at.x) * OWN_PX - 6) < 1 && fabs((to.y - at.y) * OWN_ROWS + 4) < 1);

    /* At the edge of what the bird can reach the place counts, beyond it there is none */
    assert(bird_piece_find(&patch, &piece, &p1, at, 7.5 / OWN_PX, &to) > 0);
    assert(!(bird_piece_find(&patch, &piece, &p1, (struct bird_point){ .45, .5 }, .002, &to) > 0));

    for (int i = 0; i < 4; i++) {
        bird_piece_cut(&piece, &p0, corners[i], .10);
        to = corners[i];
        (void)bird_piece_find(&patch, &piece, &p1, corners[i], .05, &to);
        assert(isfinite(to.x) && isfinite(to.y));
    }
}

static void make_test_net(struct bird_net *net)
{
    memset(net, 0, sizeof(*net));
    net->tag = BIRD_NET_TAG;
    net->version = BIRD_NET_VERSION;
    for (int c = 0; c < 6; c++) {
        net->keep[0][c] = 450;
        net->keep[1][c] = 350;
        net->first[c] = 400;
    }
    /* Finder & examiner log-odds weights (in hundredths) */
    net->finder_says[0] = -250;
    net->finder_says[1] = 300;
    net->finder_says[2] = 80;
    net->finder_says[3] = 20;
    net->examiner_says[0] = -150;
    net->examiner_says[1] = 280;
    net->examiner_says[2] = 150;
    net->examiner_says[3] = 80;
}

static void test_rules_lifecycle(void)
{
    struct bird *s = ROOM(struct bird);
    struct bird_net net;
    make_test_net(&net);

    bird_start(s, &net, BIRD_AUTO);
    s->waits = 1000;
    s->held = 1;

    struct bird_view win = { 0.0, 0.0, 1.0, 1.0, 1.0 };
    int trial_seen = 0;
    int proven_seen = 0;

    for (int k = 0; k < 24; k += 2) {
        struct bird_hit finder_hits[3] = {
            { .cls = 4, .out = 0, .score = 720.0, .b = { 0.35, 0.35, 0.55, 0.65 } },
            { .cls = 1, .out = 0, .score = 860.0, .b = { 0.42, 0.36, 0.50, 0.46 } },
            { .cls = 2, .out = 0, .score = 880.0, .b = { 0.45, 0.39, 0.47, 0.42 } },
        };

        const struct bird_window w = bird_window(s);
        assert(isfinite(w.at.x) && isfinite(w.at.y) && isfinite(w.zoom));

        bird_step(s, win, finder_hits, 3, 1000 + 50 * k, 1000 + 50 * k);

        /* Exercise bird_trial while nothing is held */
        const struct bird_try *tried = s->obj < 0 ? bird_trial(s, 0, 0) : 0;
        if (tried) {
            trial_seen = 1;
            assert(isfinite(tried->b.x0) && isfinite(tried->b.y0) && isfinite(tried->b.x1) && isfinite(tried->b.y1));
        }

        if (bird_aim(s)) {
            struct bird_hit exam_hits[3] = {
                { .cls = 4, .out = 0, .score = 920.0, .b = { 0.35, 0.35, 0.55, 0.65 } },
                { .cls = 1, .out = 0, .score = 900.0, .b = { 0.42, 0.36, 0.50, 0.46 } },
                { .cls = 2, .out = 0, .score = 910.0, .b = { 0.45, 0.39, 0.47, 0.42 } },
            };
            bird_answer(s, exam_hits, 3, 1000 + 50 * k, 1000 + 50 * k);
        }

        /* Between-turn step of the image tracker + between-turn examiner look */
        if (s->obj >= 0) {
            const struct bird_box before = s->pool[s->obj].b;

            bird_goes(s, 1, (struct bird_point){ 0.001, -0.001 });
            assert(fabs(s->pool[s->obj].b.x0 - before.x0 - 0.001) < 1e-9 && fabs(s->pool[s->obj].b.y1 - before.y1 + 0.001) < 1e-9);
        }
        if (bird_between(s, 1050 + 50 * k)) {
            struct bird_hit exam_hits[3] = {
                { .cls = 4, .out = 0, .score = 920.0, .b = { 0.35, 0.35, 0.55, 0.65 } },
                { .cls = 1, .out = 0, .score = 900.0, .b = { 0.42, 0.36, 0.50, 0.46 } },
                { .cls = 2, .out = 0, .score = 910.0, .b = { 0.45, 0.39, 0.47, 0.42 } },
            };
            bird_answer(s, exam_hits, 3, 1050 + 50 * k, 1050 + 50 * k);
        }

        if (bird_proven(s))
            proven_seen = 1;
    }

    assert(s->obj >= 0);
    assert(proven_seen == 1);
    assert(bird_proven(s) == 1);
    assert(bird_stays(s) == 1);
    assert(bird_in_area(s, s->pool[s->obj].b) == 1);
    /* The head of all looks is the one that is shown */
    assert(s->part[BIRD_BODY].on && s->part[BIRD_HEAD].on);

    /* A bird that neither network sees any more is let go, also when the examiner never answers */
    struct bird *gone = ROOM(struct bird);
    for (int answers = 0; answers < 2; answers++) {
        int n = 0;

        *gone = *s;
        while (gone->obj >= 0 && n < 90) {
            bird_step(gone, win, 0, 0, 2200 + 100 * n, 2200 + 100 * n);
            if (bird_aim(gone) && answers)
                bird_answer(gone, 0, 0, 2200 + 100 * n, 2200 + 100 * n);
            if (bird_between(gone, 2250 + 100 * n) && answers)
                bird_answer(gone, 0, 0, 2250 + 100 * n, 2250 + 100 * n);
            n++;
        }
        assert(gone->obj < 0);
    }

    /* Now test bird_again() resets lock cleanly and bird_trial() can fire on weak candidate */
    bird_again(s);
    assert(s->obj == -1);
    assert(bird_proven(s) == 0);
    for (int k = 0; k < 6; k += 2) {
        struct bird_hit weak_hits[1] = {
            { .cls = 4, .out = 0, .score = 450.0, .b = { 0.20, 0.20, 0.35, 0.40 } },
        };
        bird_step(s, win, weak_hits, 1, 3000 + 50 * k, 3000 + 50 * k);
        if (s->obj < 0 && bird_trial(s, 0, 0))
            trial_seen = 1;
    }
    assert(trial_seen == 1);

}

/* One look of the finder at a bird at x, with a head and, on request, an eye */
static int bird_at(struct bird_hit *hit, double x, double score, int eye)
{
    hit[0] = (struct bird_hit){ .cls = 4, .score = score, .b = { x, 0.35, x + 0.12, 0.53 } };
    hit[1] = (struct bird_hit){ .cls = 1, .score = 860.0, .b = { x + 0.04, 0.36, x + 0.08, 0.42 } };
    if (!eye) return 2;
    hit[2] = (struct bird_hit){ .cls = 2, .score = 960.0, .b = { x + 0.05, 0.37, x + 0.07, 0.40 } };
    return 3;
}

static void test_leap_and_first_bird(void)
{
    const struct bird_view win = { 0.0, 0.0, 1.0, 1.0, 1.0 };
    struct bird *s = ROOM(struct bird);
    struct bird_net net;
    struct bird_hit hit[6];
    make_test_net(&net);

    /* The place that leaps is shown to the examiner first while the tracker still finds the bird at the old one;
       once the tracker has lost it there it is taken at once */
    for (int followed = 0; followed < 2; followed++) {
        const int at_once = !followed;
        unsigned int ms = 1000;

        bird_start(s, &net, BIRD_AUTO);
        s->waits = 1000;
        s->held = 1;
        for (int k = 0; k < 16; k++, ms += 33) {
            s->swift = 4e-4;          /* widths per ms^2: a near bird in a long lens leaps by 0.2 between two looks */
            bird_step(s, win, hit, bird_at(hit, 0.30, 800.0, 1), ms, ms);
            if (bird_aim(s) || bird_between(s, ms + 16))
                bird_answer(s, hit, bird_at(hit, 0.30, 920.0, 1), ms + 16, ms + 16);
        }
        assert(bird_proven(s) == 1 && fabs(s->pool[s->obj].b.x0 - 0.30) < 0.02);
        ms += 16;                     /* 33 ms after the answer, the last that saw it */
        bird_goes(s, followed, (struct bird_point){ 0.0, 0.0 });
        bird_step(s, win, hit, bird_at(hit, 0.50, 800.0, 1), ms, ms);
        assert(s->obj >= 0 && (fabs(s->pool[s->obj].b.x0 - 0.50) < 0.02) == at_once);
        assert((s->doubted == 0) == at_once);
        if (!at_once) {
            assert(bird_aim(s) && s->look.kind == AT_THING);
            assert(s->look.win.x <= 0.30 && s->look.win.x + s->look.win.width >= 0.62);
            bird_answer(s, hit, bird_at(hit, 0.50, 920.0, 1), ms + 16, ms + 16);
            assert(fabs(s->pool[s->obj].b.x0 - 0.50) < 0.02);
        }
    }

    /* Of two birds that may lead in one look, the one that shows its eye does */
    bird_start(s, &net, BIRD_AUTO);
    s->waits = 1000;
    s->held = 1;
    for (int k = 0; k < 4 && s->obj < 0; k++) {
        int n = bird_at(hit, 0.20, 900.0, 0);

        n += bird_at(hit + n, 0.60, 890.0, 1);
        bird_step(s, win, hit, n, 1000 + 33 * k, 1000 + 33 * k);
    }
    assert(s->obj >= 0 && fabs(s->pool[s->obj].b.x0 - 0.60) < 0.02);
}

/* Two birds of one size that fly through each other: the held one stays the held one.  While one hides most of the other the finder gives one box */
static void test_two_birds_cross(void)
{
    const struct bird_view win = { 0.0, 0.0, 1.0, 1.0, 1.0 };
    struct bird *s = ROOM(struct bird);
    struct bird_net net;
    struct bird_hit hit[6];
    make_test_net(&net);

    for (int how = 0; how < 4; how++) {
        const int fast = how & 1, followed = how >> 1;
        double own = 0.20, other = 0.62;
        unsigned int ms = 1000;

        bird_start(s, &net, BIRD_AUTO);
        s->waits = 1000;
        s->held = 1;
        s->fast = fast;
        for (int k = 0; k < 60; k++, ms += 16) {
            const double way = k < 20 ? 0 : 0.012;
            int n = bird_at(hit, own += way, 800.0, 0);

            other -= way;
            s->swift = 1e-5;
            if (k >= 10 && fabs(own - other) > 0.03)
                n += bird_at(hit + n, other, 820.0, 0);
            if (s->obj >= 0)
                bird_goes(s, followed, followed ? (struct bird_point){ way, 0.0 } : bird_ahead(s, ms - 16, ms));   /* as the task does between two looks */
            bird_step(s, win, hit, n, ms, ms);
            if (bird_aim(s) || bird_between(s, ms + 8)) {
                n = bird_at(hit, own, 920.0, 1);
                if (k >= 10 && fabs(own - other) > 0.03)
                    n += bird_at(hit + n, other, 930.0, 1);
                bird_answer(s, hit, n, ms + 8, ms);
            }
        }
        if (s->obj < 0 || fabs(s->pool[s->obj].b.x0 - own) > 0.03)
            fails(10000 + how);
    }
}

/* Birds of one size in a row close up beside the held one, half over each other or one length apart: when the networks miss
   the held bird for a moment the lock stays where it is */
static void test_sits_beside_others(void)
{
    static const double near[] = { 0.5, 1.02 };
    const struct bird_view win = { 0.0, 0.0, 1.0, 1.0, 1.0 };
    struct bird *s = ROOM(struct bird);
    struct bird_net net;
    struct bird_hit hit[3 * 3]; /* body, head and eye for each of the three birds */
    make_test_net(&net);

    for (int k = 0; k < 4; k++) {
        const int row = k & 1;
        unsigned int ms = 1000;

        bird_start(s, &net, BIRD_AUTO);
        s->waits = 500;
        s->held = 1;
        s->fast = k >> 1;
        for (int i = 0; i < 70; i++, ms += 36) {
            const double c = i < 20 ? 0.0 : i < 40 ? (i - 20) / 20.0 : 1.0, one = 0.3 + 0.1 * (1.3 + (near[row] - 1.3) * c), two = 0.3 + 0.1 * (2.6 + (1.6 - 2.6) * c);
            const int there = i < 50 || (i > 50 && i < 60) || i > 60;
            int n = there ? bird_at(hit, 0.3, 880.0, 0) : 0;

            s->swift = 5e-5;
            s->leaps = 3e-5;
            if (i > 8)
                n += bird_at(hit + n, one, 880.0, 0);
            if (i > 8 && row)
                n += bird_at(hit + n, two, 880.0, 0);
            if (s->obj >= 0)
                bird_goes(s, 0, bird_ahead(s, ms - 36, ms));
            bird_step(s, win, hit, n, ms, ms);
            if (bird_aim(s) || bird_between(s, ms + 16)) {
                n = there ? bird_at(hit, 0.3, 920.0, 1) : 0;
                if (i > 8)
                    n += bird_at(hit + n, one, 920.0, 1);
                if (i > 8 && row)
                    n += bird_at(hit + n, two, 920.0, 1);
                bird_answer(s, hit, n, ms + 16, ms);
            }
        }
        assert(s->obj >= 0 && fabs(s->pool[s->obj].b.x0 - 0.3) < 0.02);
    }
}

/* The held bird flies behind another one of its size and is hidden for a third of a second: the lock waits for it */
static void test_goes_behind_another(void)
{
    const struct bird_view win = { 0.0, 0.0, 1.0, 1.0, 1.0 };
    struct bird *s = ROOM(struct bird);
    struct bird_net net;
    struct bird_hit hit[6];
    make_test_net(&net);

    for (int fast = 0; fast < 2; fast++) {
        double own = 0.20, other = 0.62;
        unsigned int ms = 1000;

        bird_start(s, &net, BIRD_AUTO);
        s->waits = 1000;
        s->held = 1;
        s->fast = fast;
        for (int k = 0; k < 170; k++, ms += 16) {
            const double way = 0.002;
            const int apart = fabs((own += way) - (other -= way)) > 0.045;
            int n = bird_at(hit, k < 8 || apart ? own : other, 800.0, 0);

            s->swift = 5e-5;
            s->leaps = 3e-5;
            if (k >= 8 && apart)
                n += bird_at(hit + n, other, 820.0, 0);
            if (s->obj >= 0)
                bird_goes(s, 0, bird_ahead(s, ms - 16, ms));
            bird_step(s, win, hit, n, ms, ms);
            if (bird_aim(s) || bird_between(s, ms + 8)) {
                n = bird_at(hit, k < 8 || apart ? own : other, 920.0, 1);
                if (k >= 8 && apart)
                    n += bird_at(hit + n, other, 930.0, 1);
                bird_answer(s, hit, n, ms + 8, ms);
            }
        }
        if (s->obj < 0 || fabs(s->pool[s->obj].b.x0 - own) > 0.03)
            fails(20000 + fast);
    }
}

/* The held bird leaves the AF area: the lock is let go once the time that the photographer has set is over */
static void test_leaves_the_area(void)
{
    const struct bird_view win = { 0.0, 0.0, 1.0, 1.0, 1.0 };
    struct bird *s = ROOM(struct bird);
    struct bird_net net;
    struct bird_hit hit[3];
    make_test_net(&net);

    bird_start(s, &net, BIRD_WIDE);
    s->waits = 500;
    s->swift = 5e-5;
    s->held = 1;
    s->point = (struct bird_point){ 0.26, 0.45 };
    s->cells = (struct bird_point){ 3, 3 };
    for (unsigned int ms = 1000; ms < 4000; ms += 32) {
        const double x = ms < 2000 ? 0.20 : min2(0.20 + (ms - 2000) * 0.0008, 0.70);

        bird_step(s, win, hit, bird_at(hit, x, 900.0, 1), ms, ms);
        if (bird_aim(s) || bird_between(s, ms + 8))
            bird_answer(s, hit, bird_at(hit, x, 930.0, 1), ms + 8, ms);
        assert(ms < 1500 || ms > 2100 || s->main);
    }
    assert(!s->main && s->obj < 0);
}

static void test_anchor_and_fail_closed(void)
{
    z8_nf_host_ctrl.magic = Z8_NF_CTRL_MAGIC;
    assert(sizeof(struct bird_anchor) == 424u);
    assert(BIRD_ANCHOR_VA == UINT64_C(0x0A1171D380));
    assert(BIRD_HEAP_PLANE_OFF == 0u);
    assert(BIRD_HEAP_PLANE_SIZE == (size_t)BIRD_OWN_W * (size_t)BIRD_OWN_H);
    assert((BIRD_HEAP_MEM_OFF & 63u) == 0u);
    assert((BIRD_HEAP_PIC_OFF & 63u) == 0u);
    assert(BIRD_HEAP_PIC_OFF >= BIRD_HEAP_MEM_OFF + sizeof(struct bird_memory));
    assert(BIRD_HEAP_STACK_OFF == BIRD_HEAP_PIC_OFF + BIRD_HEAP_PIC_SIZE);
    assert((BIRD_HEAP_STACK_OFF & 15u) == 0u);
    assert((BIRD_HEAP_OLDER_OFF & 63u) == 0u && BIRD_HEAP_OLDER_OFF >= BIRD_HEAP_STACK_OFF + BIRD_HEAP_STACK_SIZE);
    assert(BIRD_HEAP_TOTAL_BYTES == BIRD_HEAP_OLDER_OFF + BIRD_HEAP_PLANE_SIZE);

    /* Uninitialized anchor fails closed cleanly */
    memset(&z8_bird_host_anchor, 0, sizeof(z8_bird_host_anchor));
    assert(bird_mem() == NULL);
    assert(bird_pics(bird_mem()) == NULL);
    assert(bird_runs(bird_mem()) == 0);

    /* Publish memory pointer via release semantics */
    memset(&z8_bird_host_memory, 0, sizeof(z8_bird_host_memory));
    memset(&z8_bird_host_pictures, 0, sizeof(z8_bird_host_pictures));
    __atomic_store_n(&z8_bird_host_anchor.mem_ptr, (uint64_t)(uintptr_t)&z8_bird_host_memory, __ATOMIC_RELEASE);
    __atomic_store_n(&z8_bird_host_anchor.magic, BIRD_ANCHOR_MAGIC, __ATOMIC_RELEASE);
    assert(bird_mem() == &z8_bird_host_memory);
    assert(bird_pics(bird_mem()) == &z8_bird_host_pictures);

    /* Seqlock put/get round-trip */
    struct bird_wanted in_w = { .seq = 0, .x = 192, .y = 128, .scale = 512 };
    struct bird_wanted out_w = { 0 };
    bird_put(&z8_bird_host_memory.wanted, &in_w, sizeof(in_w));
    assert(bird_get(&out_w, &z8_bird_host_memory.wanted, sizeof(out_w)) == 1);
    assert(out_w.x == 192 && out_w.y == 128 && out_w.scale == 512 && (out_w.seq & 1u) == 0u);
}

static const struct bird_frame frames[] = { { 384, 256 }, { 384, 216 }, { 384, 160 }, { 384, 144 }, { 336, 256 }, { 256, 256 } };
enum { FRAMES = sizeof frames / sizeof *frames };

/* The recognition frame lies in the middle of the live view, as large as it fits, and the field of 384 x 256 around it has the same scale */
static void test_frame_in_the_live_view(void)
{
    static const struct { int w, h; struct bird_frame frame; } views[] = {
        { 1024, 684, { 384, 256 } }, { 1024, 576, { 384, 216 } }, { 1024, 684, { 384, 144 } }, { 684, 684, { 256, 256 } }, { 640, 428, { 384, 256 } },
    };

    for (size_t i = 0; i < sizeof views / sizeof *views; i++) {
        const struct bird_frame f = views[i].frame;
        const struct bird_field in = bird_field_of(views[i].w, views[i].h, f);
        const double across = in.w / (double)FIELD_W, down = in.h / (double)FIELD_H;

        assert(fabs(across / down - 1.0) < 0.01);
        assert(fabs(bird_left(f) * across + f.w * across / 2 - in.left - views[i].w / 2.0) < 1.5);
        assert(fabs(bird_top(f) * down + f.h * down / 2 - in.top - views[i].h / 2.0) < 1.5);
        assert(f.w * across < views[i].w + 2.5 && f.h * down < views[i].h + 2.5);
        assert(f.w * across > views[i].w - 2.5 || f.h * down > views[i].h - 2.5);
    }
}

/* A bird is found, held and shown inside the frame of every image area */
static void test_rules_in_every_frame(void)
{
    const struct bird_view win = { 0.0, 0.0, 1.0, 1.0, 1.0 };
    struct bird *s = ROOM(struct bird);
    struct bird_net net;

    make_test_net(&net);
    for (int i = 0; i < FRAMES; i++) {
        const struct bird_frame f = frames[i];
        const struct bird_box in = { bird_left(f) / 384., bird_top(f) / 256., (bird_left(f) + f.w) / 384., (bird_top(f) + f.h) / 256. };
        const double x = in.x0 + 0.5 * (in.x1 - in.x0), y = in.y0 + 0.7 * (in.y1 - in.y0);

        bird_start(s, &net, BIRD_AUTO);
        s->frame = in;
        s->waits = 1000;
        s->held = 1;
        for (unsigned int ms = 1000; ms < 1800; ms += 50) {
            struct bird_hit hit[2] = {
                { .cls = 4, .score = 900.0, .b = { x - 0.08, y - 0.08, x + 0.08, y + 0.08 } },
                { .cls = 1, .score = 900.0, .b = { x - 0.03, y - 0.07, x + 0.03, y - 0.01 } },
            };

            bird_step(s, win, hit, 2, ms, ms);
            if (bird_aim(s) || bird_between(s, ms + 16)) {
                const struct bird_view l = s->look.win;

                assert(l.width > 0.0 && l.x <= x && l.x + l.across >= x && l.y <= y && l.y + l.down >= y);
                assert(l.x >= min2(in.x0, (in.x0 + in.x1 - l.across) / 2) - 1e-9 && l.x + l.across <= max2(in.x1, (in.x0 + in.x1 + l.across) / 2) + 1e-9);
                assert(l.y >= min2(in.y0, (in.y0 + in.y1 - l.down) / 2) - 1e-9 && l.y + l.down <= max2(in.y1, (in.y0 + in.y1 + l.down) / 2) + 1e-9);
                bird_answer(s, hit, 2, ms + 16, ms + 16);
            }
        }
        assert(s->obj >= 0);
        assert(bird_proven(s));
        assert(s->part[BIRD_BODY].on);
        assert(s->part[BIRD_HEAD].on);
        assert(fabs(s->part[BIRD_BODY].x / 384. - x) < 0.01 && fabs(s->part[BIRD_BODY].y / 256. - y) < 0.01);
    }
}

/* What the worker found counts for the area and the frame that it was asked for, and for no other */
static void test_target_of_another_time(void)
{
    struct bird_memory *m = &z8_bird_host_memory;
    struct bird_asked ask = { .area = Z8_SETDB_AF_AREA_AUTO, .frame = { 384, 256 } };
    struct bird_target t = { .run = 1, .area = Z8_SETDB_AF_AREA_AUTO, .frame = { 384, 256 }, .shown = 1 };

    memset(m, 0, sizeof *m);
    z8_bird_host_photo_area = Z8_SETDB_AF_AREA_AUTO;
    bird_put(&m->asked, &ask, sizeof ask);
    assert(bird_of_now(m, &t));
    m->asked.seq |= 1u;          /* a request that is just being written says nothing yet: the bird stays */
    assert(bird_of_now(m, &t));
    bird_put(&m->asked, &ask, sizeof ask);
    z8_bird_host_photo_area = Z8_SETDB_AF_AREA_SINGLE;
    assert(!bird_of_now(m, &t));
    z8_bird_host_anchor.options.switches = Z8_BIRD_SINGLE_ON;         /* single-point AF is ours only when its switch says so */
    assert(bird_of_now(m, &t));
    z8_bird_host_anchor.options.switches = 0;
    z8_bird_host_photo_area = Z8_SETDB_AF_AREA_AUTO;
    ask.area = Z8_SETDB_AF_AREA_WIDE_S;
    bird_put(&m->asked, &ask, sizeof ask);
    assert(!bird_of_now(m, &t));
    ask.area = Z8_SETDB_AF_AREA_AUTO;
    ask.frame.h = 144;
    bird_put(&m->asked, &ask, sizeof ask);
    assert(!bird_of_now(m, &t));
    t.frame.h = 144;
    assert(bird_of_now(m, &t));
    t.area = 0;
    assert(!bird_of_now(m, &t));
}

/* The packet speaks of places in the frame of the image area, and every box lies inside it */
static void test_packet_in_every_frame(void)
{
    static const int at[] = { -50, -1, 0, 1, 71, 143, 160, 255, 383, 400 }, spans[] = { -10, 0, 1, 2, 11, 40, 256, 500 };
    struct bird_memory *m = &z8_bird_host_memory;

    for (int size = 144; size <= 384; size += 40)
        for (size_t i = 0; i < sizeof at / sizeof *at; i++)
            for (size_t k = 0; k < sizeof spans / sizeof *spans; k++) {
                const struct bird_side s = bird_fits(at[i], spans[k], size);

                assert(s.wide >= 1 && s.at - s.wide / 2 >= 0 && s.at - s.wide / 2 + s.wide <= size);
            }
    assert(bird_fits(72, 21, 144).at == 72 && bird_fits(72, 21, 144).wide == 21);

    z8_nf_host_ctrl.magic = Z8_NF_CTRL_MAGIC;
    z8_bird_host_photo_area = Z8_SETDB_AF_AREA_AUTO;
    for (int i = 0; i < FRAMES; i++) {
        const struct bird_frame f = frames[i];
        struct bird_asked ask = { .area = Z8_SETDB_AF_AREA_AUTO, .frame = f };
        struct bird_target t = { .run = 1, .beat = 4990u, .area = Z8_SETDB_AF_AREA_AUTO, .frame = f, .shown = 9 };
        z8_af_subject_packet_t *p = ROOM(z8_af_subject_packet_t);
        const z8_af_subject_entry_t *e = p->entries;

        memset(m, 0, sizeof *m);
        z8_bird_host_ms = 5000u;
        bird_put(&m->asked, &ask, sizeof ask);
        t.part[BIRD_BODY].on = t.part[BIRD_HEAD].on = t.part[BIRD_EYE_R].on = 1;
        t.part[BIRD_BODY].x = (int16_t)(bird_left(f) + f.w - 5);
        t.part[BIRD_BODY].y = (int16_t)(bird_top(f) + f.h - 2);
        t.part[BIRD_HEAD].x = 192;
        t.part[BIRD_HEAD].y = 128;
        t.part[BIRD_EYE_R].x = (int16_t)(bird_left(f) + f.w + 10);
        t.part[BIRD_EYE_R].y = (int16_t)(bird_top(f) + f.h + 15);
        for (int k = BIRD_BODY; k <= BIRD_EYE_R; k++)
            t.part[k].w = t.part[k].h = 24;
        bird_put(&m->target, &t, sizeof t);
        p->roi_w = (uint16_t)f.w;
        p->roi_h = (uint16_t)f.h;
        assert(z8_bird_af_packet(p) == 1 && p->entry_count == 1u);
        assert(e->face.cx == f.w / 2 && e->face.cy == f.h / 2);
        assert(e->head.cx + e->head.w / 2 <= f.w && e->head.cy + e->head.h / 2 <= f.h && e->head.cx > f.w - 24);
        assert(e->eye_right.cx < f.w && e->eye_right.cy < f.h && e->eye_right.w >= 1);
        p->roi_h = (uint16_t)(f.h - 8);
        assert(z8_bird_af_packet(p) == 0);
        p->roi_w = 0;
        assert(z8_bird_af_packet(p) == 0);
    }
}

static void every_test(void)
{
    test_math_ex_and_share();
    test_focus_duplicate_timestamps_and_read();
    test_first_reading_is_wrong();
    test_flies_at_the_camera();
    test_sits_near();
    test_same_bird_again();
    test_stray_after_a_gap();
    test_search_finds();
    test_search_leaves_the_lens();
    test_search_strays();
    test_point_between_strips();
    test_looks_say_where();
    test_patch_edges();
    test_motion_piece();
    test_rules_lifecycle();
    test_leap_and_first_bird();
    test_two_birds_cross();
    test_goes_behind_another();
    test_sits_beside_others();
    test_leaves_the_area();
    test_anchor_and_fail_closed();
    test_frame_in_the_live_view();
    test_rules_in_every_frame();
    test_target_of_another_time();
    test_packet_in_every_frame();
}

#if __STDC_HOSTED__
int main(void)
{
    every_test();
    return 0;
}
#else
__attribute__((noreturn)) void starts_here(void)
{
    every_test();
    failed = -1;
    for (;;)
        __asm__ volatile("brk #0");
}
#endif
