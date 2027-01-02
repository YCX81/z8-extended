/* SPDX-License-Identifier: GPL-3.0-only */

#include "bird_link.h"
#include "rules/bird_inside.h"
#include "rules/bird_vector.h"

enum { LOOK = 58, WAIT = 2, IDLE = 100, SCENES = 50, SCENES_FLYING = 16, TRIES_OF_COPY = 3 };

#include "bird_net.c"
#include "bird_sight.c"
#include "bird_mark.c"
#include "bird_show.c"

static struct bird_memory *bird_ensure_mem(void)
{
    struct bird_memory *m = bird_mem();
#ifndef Z8_BIRD_AF_HOST_TEST
    volatile struct bird_anchor *a = bird_anchor();
    uintptr_t base = 0;

    if (m || !(base = from_heap(BIRD_HEAP_TOTAL_BYTES)))
        return m;
    base = cached(base);
    m = (struct bird_memory *)(base + BIRD_HEAP_MEM_OFF);
    clear(m, BIRD_HEAP_STACK_OFF - BIRD_HEAP_MEM_OFF);
    m->work.planes = BIRD_PLANES;
    m->perf.magic = BIRD_PERF_MAGIC;
    m->perf.version = BIRD_PERF_VERSION;
    m->perf.freq = bird_hz();
    __atomic_store_n(&a->mem_ptr, (uint64_t)(uintptr_t)m, __ATOMIC_RELEASE);
    __atomic_store_n(&a->magic, BIRD_ANCHOR_MAGIC, __ATOMIC_RELEASE);
#endif
    return m;
}

static int custom(int area) { return area == AREA_C1 || area == AREA_C2; }

static int search_of(int area) { return area == AREA_AUTO ? BIRD_AUTO : area == AREA_3D || area == AREA_TRACKING ? BIRD_3D : BIRD_WIDE; }

static int unlocked(int area)
{
    if (area == AREA_SINGLE)
        return bird_subject_af_area_on(Z8_SUBJECT_AF_AREA_SINGLE);
    if (area == AREA_DYNAMIC)
        return bird_subject_af_area_on(Z8_SUBJECT_AF_AREA_DYNAMIC);
    if (bird_subject_af_area_blocked((uint32_t)area))
        return 0;
    return search_of(area) != BIRD_3D || bird_switch(Z8_BIRD_3D_OFF);
}

static struct bird_point cells_of(const struct bird_asked *a, struct bird_point cell)
{
    if (custom(a->area))
        return (struct bird_point){ a->w / (FIELD_W * cell.x), a->h / (FIELD_H * cell.y) };
    if (a->area == AREA_DYNAMIC)
        return bird_dynamic_cells();
    return a->area == AREA_SINGLE ? (struct bird_point){ 1, 1 } : a->area == AREA_WIDE_S ? (struct bird_point){ 3, 3 } : a->area == AREA_WIDE_L ? (struct bird_point){ 9, 5 } : (struct bird_point){ 0, 0 };
}

static int ours_in(const struct bird_asked *a)
{
    const struct bird_point cells = cells_of(a, CELL_PLAIN);

    return a->area > 0 && unlocked(a->area) && bird_led_area() && (search_of(a->area) != BIRD_WIDE || (cells.x > 0 && cells.y > 0));
}

static void start(struct bird_memory *m, const struct bird_asked *a)
{
    struct bird_work *t = &m->work;
    const struct bird_frame f = a->frame;

    t->area = (uint32_t)a->area;
    t->frame = f;
    t->run = t->run + 1u ? t->run + 1u : 1u;
    t->number = m->looks.number;
    t->used = t->seq = t->scene = 0;
    t->k = t->due = 0;
    lets_go(m);
    t->path.of = t->path.n = t->shown_of = 0;
    t->side = BIRD_EYE_R;
    bird_start(&m->rules, &t->net, search_of(a->area));
    m->rules.frame = (struct bird_box){ bird_left(f) / (double)FIELD_W, bird_top(f) / (double)FIELD_H, (bird_left(f) + f.w) / (double)FIELD_W, (bird_top(f) + f.h) / (double)FIELD_H };
}

static int hits_of(const struct bird_looks *l, struct bird_hit *hit)
{
    int n = 0;

    for (unsigned i = 0; i < l->n; i++) {
        const struct bird_look_hit *q = l->hit + i;

        if (!bird_too_small(q->cls, imax(q->w, q->h) * 1024. / (double)l->scale))
            hit[n++] = bird_hit(q->cls, q->score, q->x / 384., q->y / 256., q->w / 384., q->h / 256.);
    }
    return n;
}

static struct bird_view window_of(const struct bird_looks *l)
{
    const double part = l->scale / 1024.;

    return (struct bird_view){ l->x / (1024. * FIELD_W), l->y / (1024. * FIELD_H), part, part * l->frame.w / FIELD_W, part * l->frame.h / FIELD_H };
}

static int hear(struct bird_memory *m, const struct bird_looks *l, const struct view *v, int followed, uint32_t *then, struct bird_point *by)
{
    struct bird *s = &m->rules;
    struct bird_hit hit[BIRD_HITS];
    const uint32_t seq = l ? l->picture : m->exam.picture;
    const int n = l ? hits_of(l, hit) : net_answer(m, hit), was = s->main;
    int saw;

    if (n < 0)
        return 0;
    *then = taken_at(&m->work, v, seq);
    *by = since(&m->work.path, *then, bird_speed(s));
    bird_goes(s, followed, (struct bird_point){ -by->x, -by->y });
    saw = l ? bird_step(s, window_of(l), hit, n, v->ms, *then) : bird_answer(s, hit, n, v->ms, *then);
    if (!saw && s->main == was)
        bird_goes(s, followed, *by);
    return saw;
}

static void clocks(struct bird_work *t, const struct view *v)
{
    if (v->w && t->seq && v->seq != t->seq && v->ms - t->took_last < BIRD_NONE_MS)
        t->each += (t->each ? .1 : 1) * ((double)(v->ms - t->took_last) / (int32_t)(v->seq - t->seq) - t->each);
    if (v->w)
        t->took_last = v->ms;
    t->seq = v->seq;
}

static void presses(struct bird_memory *m, int held, uint32_t ms)
{
    struct bird_work *t = &m->work;
    struct bird *s = &m->rules;

    if (held == s->held)
        return;
    if ((s->held || t->used || s->area == BIRD_3D) && !bird_picks(s, held && s->area == BIRD_3D, ms)) {
        t->run++;
        lets_go(m);
    }
    t->used = 1;
    t->pressed = ms;
    s->held = held;
}

static int moves(struct bird_memory *m, struct view *v, struct bird_point *way)
{
    struct bird *s = &m->rules;
    int followed = 0;

    if (bird_flies(s)) {
        *way = bird_on_course(s) ? bird_on(s, v->ms) : goes_on(m, v->ms);
        followed = bird_placed(s, v->ms);
    } else if (s->main)
        followed = follow(m, v, way);

    bird_goes(s, followed, *way);
    went(&m->work.path, s->main, v, *way);
    return followed;
}

static int hears_both(struct bird_memory *m, const struct bird_looks *l, struct view *v, int followed, struct bird_point way)
{
    struct bird *s = &m->rules;
    struct bird_part said[BIRD_PARTS];
    const int first = !s->main;
    const struct known is = recognises(m, v, l != 0);
    int was = s->main, along, looked = 0, spoke = 0;
    uint32_t then = 0, saw = 0;

    along = followed = is.fits ? bird_placed(s, v->ms) : followed;
    for (int i = 0; i < 2; i++) {
        const int by_examiner = i != first;
        struct bird_point by;

        if ((!by_examiner && !l) || !hear(m, by_examiner ? 0 : l, v, followed, &then, &by))
            continue;
        if (along && !bird_flies(s) && s->main == was && s->leapt != v->ms)
            looked |= by_examiner;
        else {
            const int same = s->main == was && s->leapt != v->ms;

            followed &= same;
            was = s->main;
            s->leapt = 0;
            if (bird_flies(s)) {
                runs_again(m, then);
                (void)goes_again(&m->work.path, s, then, by);
                by = bird_on(s, v->ms);
                along = followed = bird_placed(s, v->ms);
            } else
                along = catch_up(m, v, then, &by);
        }
        bird_goes(s, along, by);
        spoke = 1;
        saw = then;
        for (int j = 0; j < BIRD_PARTS; j++)
            said[j] = s->part[j];
    }
    remembers(m, v, &is, spoke, saw);
    if (is.fits && !spoke) {
        spoke = 1;
        for (int j = 0; j < BIRD_PARTS; j++)
            said[j] = s->part[j];
    } else if (!spoke && l && s->pick && !bird_in_sight(s))
        bird_pics(m)->chain.on = 0;
    steady(&m->work, s, spoke ? said : 0, bird_flies(s) ? PLACED : followed, way, v->ms);
    if (looked && !bird_flies(s) && s->main && s->main == was)
        cut_out(m, v, (struct bird_point){ 0, 0 });
    return followed;
}

static void ask_finder(struct bird_memory *m)
{
    const struct bird_window w = bird_window(&m->rules);
    const struct bird_wanted q = { .x = (int)(w.at.x * 384 + .5), .y = (int)(w.at.y * 256 + .5), .scale = (int)(1024 / w.zoom + .5) };

    bird_put(&m->wanted, &q, sizeof q);
}

static void asks(struct bird_memory *m, struct view *v)
{
    const struct bird_look *l = &m->rules.look;

    if (net_ask(m, &v->tap, l->win) && l->about > 0 && !bird_flies(&m->rules))
        keeps(m, v, bird_look_area(l));
}

static void turn(struct bird_memory *m, const struct bird_looks *l, struct view *v)
{
    struct bird_work *t = &m->work;
    struct bird *s = &m->rules;
    const double swift = m->from_lens.swift;
    const int next = v->w && v->seq != t->seq;
    struct bird_point way = { 0, 0 };
    int followed;

    s->swift = swift > 0 ? swift : SWIFT;
    s->leaps = m->from_lens.leaps;
    s->waits = max2(m->from_lens.waits, COVERED_MS);
    rooms(m);
    if (l)
        presses(m, (int)l->held, v->ms);
    if (!s->held || v->ms - t->pressed < NEW_PRESS)
        s->fast = s->area == BIRD_3D || bird_flight_speed();
    s->strange &= s->fast;
    points(m, v);
    if (v->w && (l || s->main || s->ncand) && v->ms - t->scene >= (bird_flies(s) || bird_sets_off(s) ? SCENES_FLYING : SCENES)) {
        t->scene = v->ms;
        if (s->main || s->ncand)
            pan(m, v);
        watches(m, v);
    }
    if (next && bird_flies(s))
        runs_on(m, v);
    clocks(t, v);
    followed = hears_both(m, l, v, moves(m, v, &way), way);
    tell(m, ++t->k, followed, v->ms);
    if (l) {
        ask_finder(m);
        t->due = 1;
    }
    if (__atomic_load_n(&m->exam.state, __ATOMIC_ACQUIRE) == EXAM_FREE && v->w && v->seq != m->exam.picture) {
        if ((t->due && bird_aim(s)) || bird_between(s, v->ms))
            asks(m, v);
        t->due = 0;
    }
}

static double in_field(int at, int from, int n) { return from + (at - from + .25) * n / (n - 1); }

static int takes_area(struct bird_memory *m, uint32_t ms)
{
    struct bird_work *t = &m->work;
    struct bird_asked a;
    const int told = bird_get(&a, &m->asked, sizeof a);
    int here;

    if (!told && t->area) {
        m->target.beat = ms;
        return 1;
    }
    here = told && ours_in(&a);
    if (!here || a.area != (int)t->area || !bird_same_frame(a.frame, t->frame)) {
        if (here)
            start(m, &a);
        else
            t->area = 0;
        m->rules.main = 0;
        tell(m, 1, 0, ms);
        if (!here)
            return 0;
        ask_finder(m);
    }
    m->rules.point = a.area == AREA_AUTO ? (struct bird_point){ .5, .5 } : (struct bird_point){ in_field(a.x, bird_left(a.frame), a.frame.w) / FIELD_W, in_field(a.y, bird_top(a.frame), a.frame.h) / FIELD_H };
    if (m->from_lens.cell.x > 0)
        m->rules.cell = m->from_lens.cell;
    m->rules.cells = cells_of(&a, m->rules.cell);
    m->target.beat = ms;
    return 1;
}

static int begins(struct bird_memory *m, uint32_t now)
{
    struct bird_work *t = &m->work;
    const uint32_t epoch = (uint32_t)word(Z8_NF_STANDBY_EPOCH_VA);

    if (t->on && t->epoch == epoch && bird_engine_finder())
        return 1;
    t->on = 0;
    m->target.beat = now - BIRD_NONE_MS;
    if (net_busy(m) || !net_ready(m) || !net_start(m))
        return 0;
    t->on = 1;
    t->epoch = epoch;
    t->area = 0;
    return 1;
}

static int next_picture(const struct bird_memory *m, const struct view *v)
{
    return v->seq != m->work.seq;
}

static void counts(struct bird_memory *m, uint64_t all)
{
    const struct bird_work *t = &m->work;

    bird_count(&m->perf.took, t->copying);
    bird_count(&m->perf.found, t->finding);
    bird_count(&m->perf.rules, all - t->copying - t->finding);
    bird_count(&m->perf.turn, all);
}

uint32_t z8_bird_af_turn(void)
{
    struct bird_memory *m = bird_mem();
    struct bird_work *t;
    const uint32_t now = bird_ms();
    struct bird_looks l;
    struct view v = { .ms = now };
    int look, heard;

    if (!z8_bird_af_on()) {
        if (m)
            m->work.on = 0;
        if (m && net_busy(m))
            return WAIT;
        bird_engine_close();
        return 0;
    }
    if ((!m && (!bird_engine_finder() || !(m = bird_ensure_mem()))) || !begins(m, now) || !takes_area(m, now))
        return IDLE;
    t = &m->work;
    heard = __atomic_load_n(&m->exam.state, __ATOMIC_ACQUIRE) == EXAM_DONE;
    look = *(const volatile uint32_t *)&m->looks.number != t->number && bird_get(&l, &m->looks, sizeof l) && l.number != t->number && bird_same_frame(l.frame, t->frame);
    (void)look_up(m, &v);
    if (look || heard || next_picture(m, &v) || now - t->done >= LOOK) {
        const uint64_t since = bird_ticks();

        t->copying = t->finding = 0;
        turn(m, look ? &l : 0, &v);
        counts(m, bird_ticks() - since);
        t->number = look ? l.number : t->number;
        t->done = bird_ms();
    }
    return WAIT;
}
