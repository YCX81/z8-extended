/* SPDX-License-Identifier: GPL-3.0-only */

#include "bird_camera.h"
#include "bird_link.h"
#include "rules/bird_inside.h"

enum { FACTORS = 0x19C, PER_MM = FACTORS + 8, ONE_TO_ONE = 256000, PER_MM_LEAST = 1000 };
enum { NUMBER = 0x4E, FOCAL = 0x58, DISTANCE = 0x60, LOWEST = 0x70, HIGHEST = 0x78, SWITCH = 0x48, SWITCHED = 0xC0, LIMIT_FAR = 0xC4, LIMIT_NEAR = 0xC8 };
enum { SET = 0x1188, SET_LIMITED = 0x2C, SET_WAIT = 0x48, SET_ERRATIC = 0x4C, SET_LIMITER = 0x128, SET_NEAR = 0x12C, SET_FAR = 0x130, SET_HAS_NEAR = 0x134, SET_HAS_FAR = 0x135 };
enum { TABLE_SHIFT = 0x20, HOLDS_FOR = 0xD0, ENDLESS = 900000000 };
static const short WAITS[5] = { 500, 700, 1000, 1400, 2000 };

static uintptr_t lens_table(void) { return STOCK(LENS_TABLE, 0); }

static double um_of(uintptr_t camera, double steps) { return steps * 256 * ONE_TO_ONE / word(camera + PER_MM); }

static double steps_of(uintptr_t camera, double um)
{
    int32_t mm = (int32_t)(um / 1000), out = 0;

    if (mm && (int)STOCK(LENS_STEPS_OF, camera + FACTORS, (uint32_t)mm, (uintptr_t)&out) == 1)
        return out * (um / 1000 / mm);
    return um * word(camera + PER_MM) / ONE_TO_ONE;
}

static int lock_on(uintptr_t camera) { return iclip(byte(camera + SET + SET_WAIT), 0, 4); }

static int stock_waits(uintptr_t camera)
{
    const uintptr_t table = lens_table();

    return in_dram(table) ? 2 * half(table + HOLDS_FOR + 2u * (unsigned)lock_on(camera)) : WAITS[lock_on(camera)];
}

static int32_t shift_of(uintptr_t me)
{
    uintptr_t table = lens_table();

    return in_dram(table) ? half(table + TABLE_SHIFT) * word(me + 0x10) / 256 : 0;
}

static double mm_of(uintptr_t camera) { return word(camera + FOCAL) / 256.; }

static int knows_ends(uintptr_t camera)
{
    const int32_t low = word(camera + LOWEST), high = word(camera + HIGHEST);

    return -ENDLESS < low && low < high && high < ENDLESS;
}

static double endless(uintptr_t camera, const struct bird_lens *l)
{
    const double f = word(camera + FOCAL), far = word(camera + DISTANCE);
    const int known = knows_ends(camera);

    if (f <= 0 || (!known && (far <= 0 || f * f / far < SHARP * half(camera + NUMBER))))
        return -ANYWHERE;
    return (known ? um_of(camera, l->steps - word(camera + LOWEST)) : f * f / far) + l->um;
}

static double magnifies(uintptr_t camera, const struct bird_lens *l, double x) { return max2((endless(camera, l) - x) / (1000. * imax(word(camera + FOCAL), 1)), 0); }

static void tells_focus(struct bird_focus *q, uintptr_t camera, const struct bird_lens *l, double x)
{
    const double m = magnifies(camera, l, x);

    bird_lens(q, *(const volatile uint16_t *)(camera + NUMBER) / 256., m, 1000 * m * mm_of(camera), um_of(camera, 1) / 256);
}

#define LEAPS 30
#define PANS 2
#define FLIES 30

static struct bird_point cell(struct bird_frame f, struct bird_point *middle)
{
    const volatile int32_t *q = (const volatile int32_t *)(STOCK(FOCUS_CELLS, 0) + 0x1CFC);
    const double w = f.w / 1048576. / FIELD_W, h = f.h / 1048576. / FIELD_H;
    const struct bird_point at = { (double)bird_left(f) / FIELD_W + q[0] * w, (double)bird_top(f) / FIELD_H + q[1] * h }, size = { (q[2] - q[0]) * w, (q[3] - q[1]) * h };
    const int known = size.x > .01 && size.x < .1 && size.y > .02 && size.y < .2;

    *middle = known ? at : (struct bird_point){ .5, .5 };
    return known ? size : CELL_PLAIN;
}

static double width(struct bird_frame f)
{
    struct bird_point middle;

    return .036 * CELL_PLAIN.x / cell(f, &middle).x;
}

static double swift_of(uintptr_t camera, const struct bird_lens *l, double x, double pans)
{
    const double f = mm_of(camera), m = magnifies(camera, l, x);

    return m > 0 ? (LEAPS * m + pans * f / 1000) / width(l->target.frame) / 1e6 : 0;
}

static double reach_of(uintptr_t camera, const struct bird_lens *l, double x, int way, int32_t ms)
{
    const double f = mm_of(camera), m = magnifies(camera, l, x), on = 1 + way * m * FLIES * imax(ms, 0) / f;

    return m > 0 && on > 0 ? x + 256000 * f * (m - m / on) : way * ANYWHERE;
}

static struct bird_box on_cells(struct bird_frame f, struct bird_box b)
{
    struct bird_point at;
    const struct bird_point size = cell(f, &at);
    const double w = CELL_PLAIN.x / size.x, h = CELL_PLAIN.y / size.y;

    return (struct bird_box){ .5 + (b.x0 - at.x) * w, .5 + (b.y0 - at.y) * h, .5 + (b.x1 - at.x) * w, .5 + (b.y1 - at.y) * h };
}

static struct bird_point gone_since(const struct bird_target *t, uint32_t ms)
{
    const double steps = clip((double)(int32_t)(t->ms - ms) / BIRD_PAST_MS, -BIRD_PAST, BIRD_PAST);
    const int i = imax((int)steps, 0);
    const struct bird_point a = i ? t->past[i - 1] : (struct bird_point){ 0, 0 }, b = i < BIRD_PAST ? t->past[i] : a;

    if (steps < 0)
        return (struct bird_point){ t->speed.x * steps * BIRD_PAST_MS, t->speed.y * steps * BIRD_PAST_MS };
    return (struct bird_point){ a.x + (steps - i) * (b.x - a.x), a.y + (steps - i) * (b.y - a.y) };
}

struct bird_pixel bird_was_at(const struct bird_target *t, int part, uint32_t ms)
{
    const struct bird_point way = gone_since(t, (int32_t)(t->ms - ms) > 0 ? ms : t->ms);

    return (struct bird_pixel){ (int32_t)(t->part[part].x - way.x * FIELD_W + .5), (int32_t)(t->part[part].y - way.y * FIELD_H + .5) };
}

struct window { int16_t x0, y0, x1, y1; };

static void boxes(struct bird_box *b, const struct bird_target *t, uint32_t ms)
{
    const struct bird_point way = gone_since(t, ms);

    b[0] = on_cells(t->frame, shifted(t->body, -way.x, -way.y));
    b[1] = on_cells(t->frame, shifted(t->aim, -way.x, -way.y));
    if (t->marked)
        b[0] = (struct bird_box){ 2 * b[1].x0 - b[1].x1, 2 * b[1].y0 - b[1].y1, 2 * b[1].x1 - b[1].x0, 2 * b[1].y1 - b[1].y0 };
}

void z8_bird_cells_wanted(uintptr_t camera, struct window *dense, struct window *outer, struct window *second, const struct window *point, const struct window *pair, uintptr_t kind, uintptr_t at)
{
    struct bird_memory *m = bird_mem();
    struct bird_cells *grid;
    struct bird_target t;
    struct bird_box b[2];
    struct bird_span is, was;
    struct window q;

    (void)STOCK(CAMERA_CHOOSES_CELLS, camera, (uintptr_t)dense, (uintptr_t)outer, (uintptr_t)second, (uintptr_t)point, (uintptr_t)pair, kind, at);
    if (!bird_runs(m) || !m->focus.started || m->lens.lost || !m->lens.ours || m->lens.blind || bird_searches(&m->search) || !bird_get(&t, &m->target, sizeof t) || t.kind != BIRD_HELD || t.id != m->lens.of || t.run != m->lens.run || !bird_of_now(m, &t))
        return;
    grid = bird_next(&m->focus);
    if (!z8_bird_grid(grid, camera))
        return;
    boxes(b, &t, bird_ms() + 500 / (uint32_t)iclip(word(LIVE_VIEW_HZ), 30, 120));
    is = bird_near(grid, b, b + 1);
    boxes(b, &t, t.ms);
    was = bird_near(grid, b, b + 1);
    q = (struct window){ (int16_t)imax(imin(is.x0, was.x0) & ~1, outer->x0), (int16_t)imax(imin(is.y0, was.y0), outer->y0), (int16_t)imin((imax(is.x1, was.x1) + 1) | 1, outer->x1), (int16_t)imin(imax(is.y1, was.y1) + 1, outer->y1) };
    if (q.x0 >= q.x1 || q.y0 >= q.y1)
        return;
    q = (struct window){ (int16_t)imin(q.x0, point->x0), (int16_t)imin(q.y0, point->y0), (int16_t)imax(q.x1, point->x1), (int16_t)imax(q.y1, point->y1) };
    *outer = q;
    *dense = (struct window){ (int16_t)imax(q.x0, dense->x0), (int16_t)imax(q.y0, dense->y0), (int16_t)imin(q.x1, dense->x1), (int16_t)imin(q.y1, dense->y1) };
    second->y0 = (int16_t)imax(second->y0, imin(q.y0, pair->y0));
    second->y1 = (int16_t)imin(second->y1, imax(q.y1, pair->y1));
}

enum { ZOOMED = 200 };
enum { RECORDS = 1000, RECORDS_TRIED = 3, RECORD_PLACE = 2, MOVED = 2, RESTS = 100, RESTS_EACH = 10, ANSWERS = 17 };

struct step {
    uintptr_t camera, me, newest;
    int32_t now, ms, steps, lens, zero, stock, low, high;
    int rough, zoomed, turns, pressed, held, rest, area, point, same;
    double since, x, moved;
    struct bird_ends ends;
};

static int stood_at(uintptr_t newest, int ago, int32_t *at)
{
    uintptr_t of = 0;

    for (int i = 0; !of && i < RECORDS_TRIED && ago + i < RECORDS; i++)
        of = STOCK(LENS_RECORD_OF, newest, ago + i);
    if (!of)
        return 0;
    of += RECORD_PLACE;
    *at = (int32_t)((uint32_t)byte(of) | (uint32_t)byte(of + 1) << 8 | (uint32_t)byte(of + 2) << 16 | (uint32_t)byte(of + 3) << 24);
    return 1;
}

enum { METRES_OLD = 8, METRES_MOST = 76, PER_DIOPTRE = 1000000 };
#define METRES_READ 1.0292

static void limits_by_metres(struct step *n, struct bird_lens *l)
{
    const double set[BIRD_LIMITS] = { bird_anchor()->far / 10., bird_anchor()->near / 10. }, f = mm_of(n->camera), here = word(n->camera + DISTANCE) / 256., was = l->metres;
    const int anew = n->pressed || l->turned == n->ms || !(was > 0), crossed = !anew && here != was;
    const int32_t before = l->metres_at;
    int32_t *const ends[BIRD_LIMITS] = { &n->low, &n->high };
    int32_t at = n->steps;

    stood_at(n->newest, METRES_OLD, &at);
    l->metres = here;
    l->metres_at = at;
    if (!(here > 0))
        return;
    const double seen = crossed ? (1 / here + 1 / was) / 2 : 1 / here;
    const double errs = crossed ? mag(um_of(n->camera, at - before)) / 512 : f * f / here * (here < METRES_MOST ? METRES_READ - 1 : 1);

    if (crossed)
        at = before + (at - before) / 2;
    for (int i = 0; i < BIRD_LIMITS; i++) {
        struct bird_limit *const q = &l->limit[i];
        if (!(set[i] > 0))
            continue;

        const double on = 1 / set[i], way = f * f * (on - seen), off = errs + mag(way) * min2(f * on / 1000, 1);

        if (anew || !q->crossed || q->metres != set[i] || (crossed && off < q->off))
            *q = (struct bird_limit){ set[i], off, at + (int32_t)steps_of(n->camera, way), crossed };
        *ends[i] = q->at + (i == LIMIT_OF_NEAR ? 1 : -1) * (int32_t)steps_of(n->camera, q->off);
    }
}

static void limits_of(struct step *n, struct bird_lens *l)
{
    const uintptr_t camera = n->camera, set = camera + SET;
    const int menu = byte(set + SET_LIMITER);
    int32_t far = BIRD_INVALID, near = BIRD_INVALID;

    n->low = word(camera + LOWEST);
    n->high = word(camera + HIGHEST);
    if (word(set + SET_LIMITED) != 1)
        limits_by_metres(n, l);
    if (word(set + SET_LIMITED) != 1 || (!menu && !half(camera + SWITCH)))
        return;
    if (word(camera + SWITCHED) == 1) {
        far = word(camera + LIMIT_FAR);
        near = word(camera + LIMIT_NEAR);
    } else if (menu) {
        if (byte(set + SET_HAS_FAR))
            far = word(set + SET_FAR);
        if (byte(set + SET_HAS_NEAR))
            near = word(set + SET_NEAR);
    }
    if (far != BIRD_INVALID)
        n->low = imax(n->low, far);
    if (near != BIRD_INVALID)
        n->high = imin(n->high, near);
}

static int looks(struct step *n, struct bird_lens *l, uintptr_t in)
{
    const uintptr_t camera = n->camera = (uintptr_t)wide(in), me = n->me = (uintptr_t)wide(in + 8);
    int32_t range;

    if (!in_dram(camera) || word(camera + PER_MM) < PER_MM_LEAST)
        return 0;
    n->ms = word(me + 0x24);
    n->now = (int32_t)bird_ms();
    n->newest = STOCK(LENS_NEWEST, 0);
    n->steps = word(me + 0x20);
    n->pressed = l->run != l->target.run || mag(n->ms - l->t) > NEW_PRESS;
    n->rough = word(me + 0x14) == 1;
    range = word(camera + HIGHEST) - word(camera + LOWEST);
    n->zoomed = mag(range - l->range) * ZOOMED > l->range;
    if (range == l->range)
        l->based = word(camera + FOCAL);
    if (l->focal != word(camera + FOCAL)) {
        l->focal = word(camera + FOCAL);
        l->pause = imin(n->ms - l->turned, (int32_t)EACH_MOST);
        l->turned = n->ms;
    }
    n->turns = n->ms - l->turned <= l->pause;
    n->moved = n->zoomed ? 0 : -um_of(camera, n->steps - l->steps) / 256;
    l->um = n->zoomed ? -um_of(camera, n->steps) : l->um + n->moved * 256;
    l->steps = n->steps;
    n->lens = (int32_t)l->um;
    n->x = n->lens / 256.;
    n->zero = n->lens + shift_of(me);
    n->stock = word(me + 0x18);
    n->stock = (word(me + 0x14) && !n->rough) || n->stock == BIRD_INVALID ? BIRD_INVALID : n->stock + n->zero + word(camera + TRIM);
    limits_of(n, l);
    n->ends = (struct bird_ends){ (n->lens - um_of(camera, n->high - n->steps)) / 256, (n->lens - um_of(camera, n->low - n->steps)) / 256, knows_ends(camera), knows_ends(camera) };
    return 1;
}

static double wide_of(const struct bird_target *t) { return max2(t->body.x1 - t->body.x0, (t->body.y1 - t->body.y0) / 1.5) * width(t->frame) * 1e6; }

static int stays(const struct bird_target *t, const struct bird_focus *f) { return !(t->across > 0) && !(f->started && f->flies); }

static void sees(const struct step *n, struct bird_memory *m)
{
    struct bird_lens *l = &m->lens;
    const struct bird_target *t = &l->target;
    const int32_t ago = n->now - (int32_t)t->looked;
    int32_t at;

    l->fresh = n->held && t->looked && t->looked != l->sharp.ms && ago >= 0 && stood_at(n->newest, ago, &at);
    if (!l->fresh)
        return;
    l->whole = wide_of(t) * *(const volatile uint16_t *)(n->camera + NUMBER) / 256;
    l->at = (n->lens - um_of(n->camera, at - n->steps)) / 256;
    l->within = (BLUR_LEAST + BLUR_SAYS * max2(t->disk, 0)) * l->whole;
    bird_sharp_sees(&l->sharp, t->looked, l->at, t->disk, max2(SPOT * l->whole, m->focus.sharp), stays(t, &m->focus));
}

static void allows(const struct step *n, struct bird_memory *m)
{
    struct bird_lens *l = &m->lens;
    struct bird_focus *f = &m->focus;
    const struct bird_spot *best = l->sharp.spot + l->sharp.best;
    const int32_t since = n->ms - (int32_t)l->sharp.ms;
    struct bird_reach *can = &f->can;

    *can = (struct bird_reach){ -ANYWHERE, ANYWHERE };
    f->bare = (struct bird_reach){ 0, 0 };
    if (n->held && l->target.marked && f->started && stays(&l->target, f))
        *can = bird_keeps(f, n->ms);
    if (!n->held || !l->sharp.ms)
        return;
    if (stays(&l->target, f)) {
        *can = l->sharp.can;
        if (!l->target.fast)
            f->bare = bird_sharp_bare(&l->sharp, l->whole);
    }
    can->near = max2(can->near, reach_of(n->camera, l, (l->at - l->within) * 256, -1, since) / 256);
    can->far = min2(can->far, reach_of(n->camera, l, (l->at + l->within) * 256, 1, since) / 256);
    if (!l->fresh || !(best->n > 0))
        return;
    if (bird_searches(&m->search) ? bird_finds_in(f, *can) : f->started && (f->is.x < can->near || f->is.x > can->far)) {
        bird_search_ends(&m->search);
        bird_follow_from(f, n->ms, best->at, max2(min2(best->at - can->near, can->far - best->at), f->sharp) / SIGMAS);
        l->followed = 0;
    } else if (bird_searches(&m->search) && (can->near > -ANYWHERE || can->far < ANYWHERE))
        m->search.back = best->at;
}

static void narrows(struct step *n, const struct bird_focus *f)
{
    const struct bird_ends lens = n->ends;

    if (!n->held || bird_finds_in(f, f->can))
        return;
    n->ends.low = clip(f->can.near, lens.low, lens.high);
    n->ends.high = clip(f->can.far, lens.low, lens.high);
    n->ends.set |= f->can.near * 256 > -ANYWHERE && f->can.far * 256 < ANYWHERE;
}

static void times(struct bird_answers *q, uintptr_t newest, int32_t now)
{
    const int32_t gone = now - q->asked;
    int32_t at;

    if (!q->way)
        return;
    for (int ago = gone < RECORDS ? now - q->read : -1; ago >= 0; ago--)
        if (stood_at(newest, ago, &at) && q->way * (at - q->from) >= MOVED) {
            while (ago < gone && stood_at(newest, ago + 1, &at) && q->way * (at - q->from) > 0)
                ago++;
            q->takes += (gone - ago - q->takes) / ++q->n;
            q->way = 0;
            return;
        }
    q->read = now;
    q->way = gone < RECORDS ? q->way : 0;
}

static void asks(struct bird_answers *q, uintptr_t newest, int32_t now, int32_t goal)
{
    int32_t is = goal, at;
    const int known = stood_at(newest, 0, &is);

    q->still = known && mag(q->last - is) < MOVED ? q->still : now;
    q->last = goal;
    if (q->way || now - q->still < RESTS || mag(goal - is) < 2 * MOVED)
        return;
    for (int ago = RESTS; ago; ago -= RESTS_EACH)
        if (!stood_at(newest, ago, &at) || mag(at - is) >= MOVED)
            return;
    q->asked = q->read = now;
    q->from = is;
    q->way = goal < is ? -1 : 1;
}

static void zooms(const struct step *n, struct bird_memory *m)
{
    struct bird_lens *l = &m->lens;
    const double by = square((double)l->focal / l->based), longer = (word(n->camera + HIGHEST) - word(n->camera + LOWEST)) / (double)l->range;
    const double way = mag(m->focus.is.x) + mag(um_of(n->camera, word(n->camera + LOWEST)) / 256);

    bird_follow_zooms(&m->focus, by, max2(mag(by - 1), mag(longer - 1)) * way / SIGMAS);
    l->z *= by;
    l->v *= by;
    l->met_at *= by;
    l->answers.way = 0;
    l->answers.still = n->now;
}

static void begins(struct step *n, struct bird_memory *m)
{
    struct bird_lens *l = &m->lens;
    const struct bird_target *t = &l->target;
    const int back = n->held && n->ends.known && m->focus.started && t->id == l->of && !n->zoomed && l->known && !l->lost && n->ms - l->had < WAITS[lock_on(n->camera)];
    const int goes_on = n->zoomed && !n->pressed && n->ends.known && l->based > 0 && l->focal > 0 && m->focus.started;

    if (!(m->search.each > 0))
        m->search.each = 1000. / iclip(word(LIVE_VIEW_HZ), 30, 120);
    if (goes_on)
        zooms(n, m);
    else if (n->pressed || n->zoomed) {
        l->z = back ? m->focus.is.x * 256 : n->lens;
        l->v = 0;
        l->t = n->ms;
        l->run = t->run;
        l->lost = 1;
        l->known &= back;
        l->came = back ? l->came : 0;
        l->blind = l->focused = l->there = l->kept = 0;
        l->answers = (struct bird_answers){ .last = n->steps, .still = n->now - RESTS, .takes = ANSWERS };
        bird_search_ends(&m->search);
        l->followed = 0;
        if (back)
            bird_follow_again(&m->focus);
        else {
            bird_focus_start(&m->focus);
            bird_sharp_start(&l->sharp);
            l->within = ANYWHERE;
        }
    }
    if (n->zoomed) {
        l->range = word(n->camera + HIGHEST) - word(n->camera + LOWEST);
        l->based = l->focal;
        bird_sharp_start(&l->sharp);
        l->sharp.ms = t->looked;
        l->within = ANYWHERE;
    }
    times(&l->answers, n->newest, n->now);
    m->search.order = n->now - n->ms + l->answers.takes;
    l->unread |= n->pressed;
    n->since = n->ms - l->t;
    n->rest = !n->held && !l->lost && l->known && (t->picked || n->ms - l->had < WAITS[lock_on(n->camera)]);
    n->area = t->kind == BIRD_FREE && t->area == AREA_DYNAMIC && !n->rest;
    n->point = n->area || (t->kind == BIRD_FREE && t->point && !n->rest);
}

static struct bird_read reads(const struct step *n, struct bird_memory *m)
{
    const struct bird_target *t = &m->lens.target;
    struct bird_box b[2];

    boxes(b, t, (uint32_t)n->ms);
    if (t->kind != BIRD_TRIED && (n->rest || t->marked == MARK_LOST))
        return bird_read_none(&m->focus);
    if (n->point || (t->marked && !(m->focus.started && stays(t, &m->focus))))
        b[0] = b[1];
    if ((t->kind == BIRD_FREE && !n->point) || !z8_bird_cells(bird_next(&m->focus), m->focus.lines, n->camera, n->me, n->zero, n->area ? 0 : b))
        return bird_read_stock(&m->focus, n->stock, n->rough);
    if (n->area)
        return bird_read_area(&m->focus, n->ms, mid(b[1]), bird_dynamic_cells());
    if (n->point)
        return bird_read_point(&m->focus, n->ms, mid(b[1]), n->stock, n->rough);
    return bird_read(&m->focus, n->ms, t->id, t->by, b, b + 1, t->kind == BIRD_TRIED ? BIRD_INVALID : n->stock);
}

static void meets(struct step *n, struct bird_memory *m)
{
    struct bird_lens *l = &m->lens;

    const int id = n->rest ? l->of : l->target.id;

    n->same = id == l->of;
    if (n->same)
        return;
    l->of = id;
    l->lost = 1;
    l->known = l->came = 0;
    bird_sharp_start(&l->sharp);
    l->followed = 0;
    bird_follow_start(&m->focus);
    m->search.once &= l->target.kind == BIRD_FREE;
    if (bird_search_over(&m->search))
        bird_search_ends(&m->search);
}

static struct bird_reach expects(const struct step *n, struct bird_memory *m)
{
    const struct bird_lens *l = &m->lens;
    const struct bird_target *t = &l->target;
    struct bird_focus *f = &m->focus;
    const int ago = n->ms - l->had, wait = n->area ? stock_waits(n->camera) : WAITS[lock_on(n->camera)], lately = n->held && l->known && t->blur < 1000 * BLURRED && ago < wait;
    const struct bird_manner as = {
        .fast = !n->held || t->fast,
        .sure = lately || ((t->kind == BIRD_TRIED || n->area) && l->kept),
        .looked = l->came && (int32_t)(t->told - (uint32_t)l->came) >= 0,
        .covered = t->by != BIRD_BODY && t->sure != t->ms,
        .own = n->held,
        .wait = wait,
        .swing = byte(n->camera + SET + SET_ERRATIC) ? SWING : STEADY,
        .across = n->held && f->large > 0 ? t->across * width(t->frame) * 1e9 / f->large : 0,
    };
    struct bird_reach reach = { -ANYWHERE, ANYWHERE };

    if (lately) {
        const int32_t unread = n->ms - (int32_t)f->met;

        reach = (struct bird_reach){ f->flies ? reach_of(n->camera, l, f->is.x * 256, -1, unread) : -ANYWHERE, reach_of(n->camera, l, f->is.x * 256, 1, unread) };
    }
    if (f->side) {
        const int32_t left = n->ms - (int32_t)f->left;

        reach.near = min2(reach.near, reach_of(n->camera, l, f->from * 256, -1, left));
        reach.far = max2(reach.far, reach_of(n->camera, l, f->from * 256, 1, left));
    }
    bird_follow_as(f, &as);
    return reach;
}

static double by_size(const struct step *n, const struct bird_lens *l)
{
    const double far = endless(n->camera, l);

    return l->target.kind == BIRD_FREE || l->target.marked || far <= -ANYWHERE ? -ANYWHERE : far / 256 - 1000 * mm_of(n->camera) * wide_of(&l->target) / (FROM_FRONT * SHORTEST);
}

static void searches(const struct step *n, struct bird_memory *m, struct bird_read *r)
{
    struct bird_lens *l = &m->lens;
    struct bird_search *w = &m->search;
    const int read = r->d != BIRD_INVALID, calm = n->rest || (!l->lost && l->target.blur < 1000 * BLURRED && bird_within_sight(&m->focus, n->x));
    const int goes = bird_on_its_way(&m->focus, n->x, n->moved);
    const int beside = r->passed == BIRD_BESIDE || (r->passed == BIRD_BLANK_BESIDE && (!l->unread || bird_searches(w)));
    const int waits = !m->focus.as.fast && l->known && l->target.blur < 1000 * BLURRED && n->ms - l->had < WAITS[lock_on(n->camera)];

    if (bird_search_over(w) && *(const volatile uint32_t *)&m->changed == (uint32_t)w->times)
        bird_search_ends(w);
    l->blind = !read && !calm && (!r->passed || l->blind);
    bird_search_hears(w, &m->focus, n->ms, read ? BIRD_HEARD : n->turns ? BIRD_ZOOMS : l->blind && !goes && !beside ? BIRD_MISSED : BIRD_PASSED);
    if (w->phase != BIRD_SEARCH_OFF && read) {
        if (bird_search_finds(w, &m->focus, n->x, r))
            bird_search_ends(w);
        else
            r->d = BIRD_INVALID;
    } else if (w->phase == BIRD_SEARCH_OFF && n->low < n->high && !waits && bird_search_due(w, &m->focus, l->unread)) {
        bird_search_begins(w, &m->focus, n->x, n->ends, by_size(n, l), m->focus.as.fast ? 0 : 1, l->target.kind == BIRD_FREE);
        bird_follow_start(&m->focus);
        l->kept = 0;
    }
    l->unread &= !read;
}

static int follows(const struct step *n, struct bird_memory *m, const struct bird_read *r, struct bird_reach reach)
{
    struct bird_lens *l = &m->lens;
    struct bird_focus *f = &m->focus;
    struct bird_search *w = &m->search;
    double to[2];
    const int turned = bird_follow(f, n->ms, l->z + l->v * n->since, r, reach, to);

    if (w->phase != BIRD_SEARCH_OFF) {
        bird_search_goes(w, f, min2(n->since, NEW_PRESS), n->x, n->ends, to);
        to[0] *= 256;
        to[1] *= 256;
    }
    l->z = to[0];
    l->v = to[1];
    l->t = n->ms;
    if (turned)
        l->known = l->came = 0;
    if (n->held && f->started && f->met == n->ms) {
        if (bird_reached(f, n->x)) {
            l->came = l->came ? l->came : n->ms;
            l->lost = 0;
        }
        l->had = l->lost ? l->had : n->ms;
        l->known |= l->came && (int32_t)(l->target.clear - (uint32_t)l->came) >= 0;
        if (l->known && (l->target.marked || bird_sharp_here(&l->sharp, f->is.x, max2(SPOT * l->whole, f->sharp))))
            f->side = 0;
    }
    if (l->fresh && !l->lost && f->started && l->target.disk < BLURRED && mag(f->is.x - l->at) <= l->within)
        l->had = imax(l->had, (int32_t)l->sharp.ms);
    if (f->started && f->met == n->ms) {
        const double way = bird_walks(f, l->followed && !turned ? mag(n->since) / 1000 : 0), goes = clip(f->is.x - l->met_at, -way, way);

        bird_sharp_goes(&l->sharp, goes);
        l->met_at = way > 0 ? l->met_at + goes : f->is.x;
        l->followed = 1;
    }
    return turned;
}

static void judges(const struct step *n, struct bird_memory *m, int turned)
{
    struct bird_lens *l = &m->lens;
    const struct bird_target *t = &l->target;
    int32_t at = n->steps;
    const int may = stood_at(n->newest, 0, &at) && (n->point || (n->held && (int32_t)(t->till - (uint32_t)n->ms) >= 0 && t->blur < 1000 * BLURRED));

    l->focused = may && !l->blind && m->search.phase == BIRD_SEARCH_OFF && bird_in_focus(&m->focus, n->ms, n->now - n->ms, n->x - um_of(n->camera, at - n->steps) / 256, (n->point || n->same) && l->focused);
    l->there = m->search.phase == BIRD_SEARCH_OFF && bird_reached(&m->focus, n->x) ? l->of : 0;
    l->kept = turned || !n->same ? 0 : l->focused || (t->kind == BIRD_TRIED && l->there) ? 1 : l->kept;
}

enum { LEAVES, HOLDS, DRIVES, NO_VERDICT = -1 };
struct move { int what, stands; int32_t ms, focused; double speed; };

enum { TO_NOBODY, TO_CONTRAST, FOUND, HAD_ITS_TURN, HAS_RESTED = 500, SAYS_SHARP = 2 };

static int is_left(int yields) { return yields == TO_CONTRAST || yields == FOUND; }

static struct move moves(const struct step *n, struct bird_memory *m)
{
    struct bird_lens *l = &m->lens;
    const struct bird_focus *f = &m->focus;
    const double off = l->z - n->lens, way = -steps_of(n->camera, off) / 256;
    const double speed = l->v * (m->search.phase == BIRD_SEARCH_OFF ? bird_bends(f, l->v * 1000 / 256, (n->now - n->ms + l->answers.takes) / 1000) : 1);
    struct move q = { DRIVES, l->focused && mag(off) <= f->still * 256, n->ms, l->focused, -steps_of(n->camera, speed) };

    l->goal = n->steps + (int32_t)(way + (way > 0 ? .5 : -.5));
    l->exact = n->steps * 256 + (int32_t)(way * 256);
    const double there = (l->exact + q.speed * (n->now - n->ms + l->answers.takes)) / 256;

    if (n->low < n->high && (there < n->low || there > n->high)) {
        l->goal = (int32_t)clip(there, n->low, n->high);
        l->exact = l->goal * 256;
        l->z = n->lens - um_of(n->camera, l->goal - n->steps);
        l->v = q.speed = 0;
    }
    if (n->low < n->high && m->search.phase == BIRD_SEARCH_OFF && l->v != 0) {
        const double sure = f->is.v * f->is.v / (f->is.v * f->is.v + f->is.vv), to = l->exact / 256. - steps_of(n->camera, speed * sure * l->answers.takes) / 256 - n->steps;

        l->goal = n->steps + (int32_t)(to + (to > 0 ? .5 : -.5));
        l->exact = n->steps * 256 + (int32_t)(to * 256);
    }
    if (is_left(l->yields)) {
        l->z = n->lens;
        l->v = 0;
    } else if (!f->started && !bird_searches(&m->search) && mag(l->z - n->lens) <= 2 * f->still * 256) {
        l->z = n->lens;
        m->search.back = n->x;
        q.what = HOLDS;
    }
    if (l->target.kind == BIRD_FREE && !n->rest && !n->point && m->search.phase == BIRD_SEARCH_OFF)
        q.focused = NO_VERDICT;
    return q;
}

static int is_back(const struct step *n, const struct bird_memory *m) { return mag(n->x - m->search.back) <= 2 * m->focus.still; }

static int yields(const struct step *n, struct bird_memory *m, int holds)
{
    struct bird_lens *l = &m->lens;
    const int was = l->yields, begins = was == TO_NOBODY && holds;

    if (n->pressed || n->rest || l->target.kind != BIRD_FREE || !bird_search_over(&m->search))
        l->yields = TO_NOBODY;
    else if (begins || (was == TO_CONTRAST && mag(n->x - l->rests_at) > 2 * m->focus.still)) {
        l->yields = begins && STOCK(HAS_LOCKED, 0) & 1 ? HAD_ITS_TURN : TO_CONTRAST;
        l->rests_at = n->x;
        l->rested = n->ms;
    } else if (was == TO_CONTRAST && n->ms - l->rested >= HAS_RESTED)
        l->yields = word(CAMERA_SAYS) == SAYS_SHARP ? FOUND : HAD_ITS_TURN;
    if (is_left(l->yields) || l->yields != was)
        (void)STOCK(KEEPS_TO_CONTRAST, (uintptr_t)is_left(l->yields));
    return is_left(was) && is_left(l->yields);
}

static void tells_turns(const struct step *n, struct bird_memory *m)
{
    volatile struct bird_from_lens *q = &m->from_lens;
    struct bird_point middle;
    const struct bird_point size = cell(m->lens.target.frame, &middle);

    q->run = m->lens.run;
    q->rest = (uint32_t)n->rest;
    q->spent = bird_search_over(&m->search) && (m->lens.target.kind != BIRD_FREE || m->lens.yields == FOUND || (m->lens.yields == HAD_ITS_TURN && is_back(n, m))) ? (uint32_t)m->search.times : 0;
    q->there = m->lens.target.kind == BIRD_FREE ? 0 : m->lens.there;
    q->barren = m->lens.target.kind == BIRD_TRIED && q->spent ? m->lens.of : 0;
    q->swift = swift_of(n->camera, &m->lens, m->focus.started ? m->focus.is.x * 256 : n->lens, PANS);
    q->waits = WAITS[lock_on(n->camera)];
    q->cell.x = size.x;
    q->cell.y = size.y;
    q->leaps = swift_of(n->camera, &m->lens, m->focus.started ? m->focus.is.x * 256 : n->lens, 0);
}

static struct move step(struct bird_memory *m, uintptr_t in)
{
    struct bird_lens *l = &m->lens;
    struct bird_focus *f = &m->focus;
    struct step n;
    struct bird_read r;
    struct bird_reach reach;
    struct bird_target t;
    uint64_t since;
    struct move q;
    int turned;

    if (bird_get(&t, &m->target, sizeof t))
        l->target = t;
    if (!bird_of_now(m, &l->target))
        return (struct move){ .what = LEAVES, .focused = NO_VERDICT };
    n.held = l->target.kind == BIRD_HELD && (l->target.shown || !l->target.picked) && l->target.marked != MARK_LOST;
    if (!looks(&n, l, in))
        return (struct move){ .what = LEAVES, .focused = NO_VERDICT };
    begins(&n, m);
    meets(&n, m);
    tells_focus(f, n.camera, l, f->started ? f->is.x * 256 : BIRD_INVALID);
    sees(&n, m);
    allows(&n, m);
    narrows(&n, f);
    since = bird_ticks();
    r = reads(&n, m);
    if (!f->started)
        tells_focus(f, n.camera, l, r.d);
    l->read = r.d;
    l->stock = n.stock;
    reach = expects(&n, m);
    searches(&n, m, &r);
    turned = follows(&n, m, &r, reach);
    if (l->target.kind != BIRD_FREE)
        bird_count(&m->perf.read, bird_ticks() - since);
    judges(&n, m, turned);
    tells_turns(&n, m);
    q = moves(&n, m);
    return yields(&n, m, q.what == HOLDS) ? (struct move){ .what = LEAVES, .focused = NO_VERDICT } : q;
}

enum { VERDICT = 0x38, VERDICT_AT = 0x10, STATE_OF = 0x18, READING = 0x78, READING_OTHER = 0x70, IN_FOCUS = 1, OUT_OF_FOCUS = 2 };
enum { READ_NOW = 0x20, WAITS_SINCE = 0x2C, DRIVE_TOLD = 0x0C, DRIVE = 0x10, WAITS_FOR_IT = 1, STAYS = 7 };
enum { READING_SAYS = 0x10, MISSES_ENOUGH = 4, PHASE_THERE = 0x1B0, BY_PHASE = 1, BY_CONTRAST = 2, STAGE_FOLLOWS = 4, STAGE_SCANS = 5 };
enum { DISTANCE_KNOWN = 0x1C, IS_KNOWN = 0, ORDER = 0xB00, SPEED = 0xB04, DRIFT = 0xB08, ORDER_SIZE = 0x38, PLACE = 0x1900, PLACE_SIZE = 0x3C, CERTAIN = 0x1978, CERTAINLY = 100, STEADY_WAY = 0x1980, NO_PLACE = 0x7FFFFFFF };

static void call_focused(uintptr_t in, int focused)
{
    const int32_t v = focused ? IN_FOCUS : OUT_OF_FOCUS;
    uintptr_t at = (uintptr_t)wide(in + VERDICT_AT);

    put_word(in + VERDICT, v);
    if (in_dram(at))
        put_word(at, v);
    put_byte(in + (byte(in + STATE_OF) ? READING_OTHER : READING), 1);
}

static void copies(uintptr_t from, int size)
{
    for (int i = 0; i < size; i += 4)
        put_word(from + (uintptr_t)(size + i), word(from + (uintptr_t)i));
}

static void place(uintptr_t state, int32_t speed, int32_t goal, int32_t ms)
{
    const int32_t v[4] = { 0, speed, goal, ms };

    for (unsigned i = 0; i < 4; i++)
        put_word(state + PLACE + 4 * i, v[i]);
}

int32_t z8_bird_lens_place(int32_t v)
{
    const struct bird_memory *m = bird_mem();

    if (!m || !m->lens.leads)
        return (int32_t)STOCK(LENS_PLACE, (uint32_t)v);
    return (v - m->lens.goal * 256 + m->lens.exact + 128) >> 8;
}

static int leads_focus(const struct bird_memory *m) { return bird_runs(m) && bird_of_now(m, &m->target); }

int z8_bird_lens_leads(void)
{
    const struct bird_memory *m = bird_mem();

    return m && m->lens.leads;
}

static void goes_out(struct bird_lens *l, int32_t drive)
{
    const uintptr_t newest = STOCK(LENS_NEWEST, 0);
    const int32_t now = (int32_t)bird_ms();

    l->ours = drive > WAITS_FOR_IT && drive != STAYS;
    if (l->ours)
        asks(&l->answers, newest, now, l->goal);
    else {
        l->answers.way = 0;
        l->answers.still = now;
    }
}

uint64_t z8_bird_by_metres(double mm, uint32_t kind, double *slope, double *at_infinity)
{
    if (!bird_anchor()->limits)
        return ((uint64_t (*)(double, uint32_t, double *, double *))(uintptr_t)STEPS_BY_METRES)(mm, kind, slope, at_infinity);
    *slope = PER_DIOPTRE;
    *at_infinity = 0;
    return 1;
}

void z8_bird_ends(int32_t *nearest, int32_t *farthest)
{
    if (!bird_anchor()->limits) {
        (void)STOCK(LENS_ENDS, (uintptr_t)nearest, (uintptr_t)farthest);
        return;
    }
    *nearest = ENDLESS;
    *farthest = -ENDLESS;
}

int32_t z8_bird_stands(void)
{
    const double here = word(CAMERA_STATE + DISTANCE) / 256.;

    if (!bird_anchor()->limits)
        return (int32_t)STOCK(LENS_STANDS, 0);
    return here > 0 ? (int32_t)(PER_DIOPTRE / here) : 0;
}

uint32_t z8_bird_subject_comes(uintptr_t flags, uint32_t bits, uintptr_t got, uint32_t ms)
{
    const struct bird_memory *m = bird_mem();

    return leads_focus(m) && *(const volatile int32_t *)&m->target.kind != BIRD_FREE ? 0 : (uint32_t)STOCK(WAITS_FOR_FLAGS, flags, bits, got, ms);
}

static int phase_there(void)
{
    uint64_t round = 0;

    return (uint32_t)STOCK(FOCUS_BY, 0x290) != BY_CONTRAST && STOCK(FOCUS_ROUND, 0, (uintptr_t)&round) && word((uintptr_t)round + PHASE_THERE);
}

uint32_t z8_bird_way_of_focus(uintptr_t of, uint32_t stage, uintptr_t stops)
{
    const struct bird_memory *m = bird_mem();
    uint32_t way;

    if (!leads_focus(m) || is_left(*(const volatile int32_t *)&m->lens.yields) || STOCK(ADDS_CONTRAST, 0) & 1 || !phase_there())
        return (uint32_t)STOCK(WAY_OF_FOCUS, of, stage, stops);
    put_word(of + READING_SAYS, OUT_OF_FOCUS);
    put_word(MISSES_IN_ROW, MISSES_ENOUGH);
    (void)STOCK(KEEPS_TO_CONTRAST, 0);
    way = (uint32_t)STOCK(WAY_OF_FOCUS, of, stage == STAGE_SCANS ? STAGE_FOLLOWS : stage, stops);
    (void)STOCK(KEEPS_TO_CONTRAST, 0);
    return way == BY_CONTRAST ? BY_PHASE : way;
}

static uint64_t leads(struct bird_lens *l, const struct move *q, uintptr_t state, uintptr_t in, uintptr_t out, OTHERS)
{
    const int32_t was = word(state + DISTANCE_KNOWN);
    uint64_t r;

    put_byte(in + READ_NOW, !q->stands);
    put_byte(state + ORDER, 1);
    put_word(state + SPEED, 0);
    put_word(state + DRIFT, (int32_t)(q->speed * 256));
    place(state, (int32_t)q->speed, l->goal, q->ms);
    put_word(state + DISTANCE_KNOWN, IS_KNOWN);
    l->leads = 1;
    r = STOCK(CAMERA_LEADS_LENS, in, out, c, d, e, f, g, h);
    l->leads = 0;
    put_word(state + DISTANCE_KNOWN, was);
    put_word(state + SPEED, (int32_t)(q->speed * 65536 / word((uintptr_t)wide(in) + PER_MM)));
    goes_out(l, word(out + DRIVE));
    return r;
}

static uint64_t holds(struct bird_lens *l, uintptr_t state, uintptr_t in, uintptr_t out, OTHERS)
{
    uint64_t r;

    put_word(in + WAITS_SINCE, (int32_t)STOCK(CAMERA_TICKS, 0));
    r = STOCK(CAMERA_LEADS_LENS, in, out, c, d, e, f, g, h);
    put_word(out + DRIVE_TOLD, STAYS);
    put_word(out + DRIVE, STAYS);
    put_byte(state + ORDER, 0);
    put_word(state + PLACE + 8, NO_PLACE);
    put_byte(state + STEADY_WAY, 0);
    goes_out(l, STAYS);
    return r;
}

uint64_t z8_bird_lens(uintptr_t in, uintptr_t out, OTHERS)
{
    struct bird_memory *m = bird_mem();
    const uintptr_t state = LENS_STATES + (uintptr_t)byte(in + STATE_OF) * 0x19F0u;
    const int shifts = byte(in + READ_NOW) == 1;
    struct move q = { .what = LEAVES, .focused = NO_VERDICT };
    uint64_t r;

    if (bird_runs(m))
        q = step(m, in);
    if (q.what == LEAVES)
        return STOCK(CAMERA_LEADS_LENS, in, out, c, d, e, f, g, h);
    r = q.what == DRIVES ? leads(&m->lens, &q, state, in, out, c, d, e, f, g, h) : holds(&m->lens, state, in, out, c, d, e, f, g, h);
    if (!shifts) {
        if (q.what == DRIVES)
            put_byte(state + CERTAIN, CERTAINLY);
        copies(state + ORDER, ORDER_SIZE);
        copies(state + PLACE, PLACE_SIZE);
    }
    if (q.focused != NO_VERDICT && bird_of_now(m, &m->lens.target))
        call_focused(in, q.focused);
    return r;
}
