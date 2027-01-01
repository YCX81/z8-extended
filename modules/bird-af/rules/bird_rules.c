/* SPDX-License-Identifier: GPL-3.0-only */

#include "bird_inside.h"

enum { NO_LOOK, AT_THING, AT_PICTURE };
enum { TOO_SMALL = 1, ANOTHERS = 2 };

static int body(int cls) { return cls == 0 || cls >= 4; }
static int eye(int cls) { return cls == 2 || cls == 3; }
static struct bird_thing *held(struct bird *s) { return s->obj < 0 ? 0 : s->pool + s->obj; }
static struct bird_thing *cand(struct bird *s, int i) { return s->pool + s->cand[i]; }
static double long_of(const struct bird_thing *o) { return max2(o->w, o->h / 1.5); }
static int proven(const struct bird_thing *o) { return o->yes >= SURE_LOOKS; }
static int out_of_sight(const struct bird *s, const struct bird_thing *o, double ms) { return s->ms - o->seen >= ms; }
static int since(unsigned int ms, unsigned int then) { return (int)(ms - then); }
static void paces(struct bird_pace *p, unsigned int ms)
{
    const int gone = since(ms, p->last);

    if (p->last && gone > 0 && gone < COVERED_MS)
        p->each += (gone - p->each) / KEPT;
    p->last = ms;
}

static struct bird_box ahead(const struct bird *s, const struct bird_thing *q, unsigned int ms)
{
    const double n = clip(since(ms, q->taken), -LOOKS * s->finder.each, LOOKS * s->finder.each);

    return shifted(q->b, q->v.x * n, q->v.y * n);
}

static double spreads_from(const struct bird *s, const struct bird_thing *q, double xx, double xv, double ms)
{
    const double push = q->stir * square(s->swift / 2) * GUST_MS;

    return root(max2(xx + ((q->vv + push * ms / 3) * ms + 2 * xv) * ms, 0));
}

static double strays(const struct bird *s, const struct bird_thing *q, double ms) { return spreads_from(s, q, q->xx, q->xv, ms); }

static double reach(const struct bird *s, const struct bird_thing *q, unsigned int then, unsigned int ms)
{
    return s->swift * square(max2(since(ms, then), 0)) / 2 + 2 * strays(s, q, max2(since(ms, q->known), 0));
}

static void unsure(const struct bird *s, struct bird_thing *q, double errs)
{
    q->v = (struct bird_point){ 0, 0 };
    q->xx = errs * errs;
    q->xv = 0;
    q->vv = square(s->swift * UNKNOWN_MS);
    q->stir = root(STILL);
}

static void learns(const struct bird *s, struct bird_thing *q, struct bird_point off, double ms, double errs)
{
    const double push = q->stir * square(s->swift / 2) * GUST_MS, far = square(off.x) + square(off.y / 1.5);
    double all, g;

    q->xx = square(strays(s, q, ms));
    q->xv += (q->vv + push * ms / 2) * ms;
    q->vv += push * ms;
    all = q->xx + errs * errs;
    q->stir = clip(q->stir * ex(STIRS * (min2(far / (2 * all), 10) - 1)), STILL, 1);
    if (far > 2 * BEYOND * all) {
        const double more = min2((far / 2 - all) / (ms * ms), square(s->swift * ms));

        q->xv += more * ms;
        q->vv += more;
        all = far / 2;
    }
    g = q->xv / all;
    q->v.x += g * off.x;
    q->v.y += g * off.y;
    q->vv -= g * q->xv;
    q->xv = g * errs * errs;
    q->xx = errs * errs;
}

static double covers(const struct bird *s, const struct bird_thing *q, unsigned int ms)
{
    const struct bird_thing *o = bird_held(s);
    double most = 0;

    for (int i = 0; o && i < s->ncand; i++) {
        const struct bird_thing *c = s->pool + s->cand[i];
        const struct bird_box a = ahead(s, c, ms), b = o->b;
        const double over = min2(min2(a.x1, b.x1) - max2(a.x0, b.x0), (min2(a.y1, b.y1) - max2(a.y0, b.y0)) / 1.5);

        if (c->beside && (q == o || q == c) && over > 0)
            most = max2(most, min2(same_place(a, b) ? max2(ext(a), ext(b)) : over / 2, far(o->v, c->v) * LASTS));
    }
    return square(most) / 3;
}

static void sees(const struct bird *s, struct bird_thing *q, struct bird_point from, struct bird_box b)
{
    const struct bird_point m = mid(b);
    const double wide = b.x1 - b.x0 - (q->b.x1 - q->b.x0), high = (b.y1 - b.y0 - (q->b.y1 - q->b.y0)) / 1.5;
    const double errs = root(square(SCATTER * max2(ext(b), ext(q->b))) + (square(wide) + square(high)) / 12 + covers(s, q, s->taken));
    const int ms = since(s->taken, q->known);

    if (ms > 0) {
        learns(s, q, (struct bird_point){ m.x - from.x, m.y - from.y }, ms, errs);
        q->known = s->taken;
    } else
        q->xx = errs * errs;
}

static void settle(const struct bird *s, struct bird_thing *q, struct bird_box b)
{
    sees(s, q, mid(ahead(s, q, s->taken)), b);
    q->b = b;
    q->taken = s->taken;
}

int bird_flies(const struct bird *s) { return s->fast; }

static int on_its_way(const struct bird *s) { return bird_flies(s) && s->obj >= 0 && s->way.of == s->pool[s->obj].serial; }

static struct bird_point plus(struct bird_point a, struct bird_point b) { return (struct bird_point){ a.x + b.x, a.y + b.y }; }
static struct bird_point minus(struct bird_point a, struct bird_point b) { return (struct bird_point){ a.x - b.x, a.y - b.y }; }

static double leaps_of(const struct bird *s, const struct bird_thing *o) { return s->leaps > 0 ? s->leaps : OWN_LEAPS * max2(long_of(o), 1e-3); }

static int gets_away(const struct bird *s, const struct bird_thing *o)
{
    return far(o->v, s->turn.v) > leaps_of(s, o) * WALKS_MS + 2 * root(o->vv);
}

static void can_do(struct bird *s, const struct bird_thing *o)
{
    const double own = leaps_of(s, o);

    s->way.push = square((s->turn.n && s->turn.known[s->turn.n - 1] == 3 ? own : max2(s->swift, own)) / 2);
    s->way.fast = square(own * SPEEDS_UP_MS);
}

static void now_so(const struct bird *s, struct bird_thing *o)
{
    const struct bird_state *a = &s->way.is;

    o->v = plus(a->v, s->turn.v);
    o->xx = a->xx;
    o->xv = a->xv;
    o->vv = a->vv;
    o->stir = s->way.push / square(s->swift / 2);
    o->known = a->ms;
    for (int i = 0; i < s->way.n; i++)
        o->taken = s->way.seen[i].from || since(s->way.seen[i].ms, o->taken) < 0 ? o->taken : s->way.seen[i].ms;
}

double bird_strays(const struct bird *s, unsigned int ms) { return s->obj < 0 ? 0 : strays(s, s->pool + s->obj, max2(since(ms, s->pool[s->obj].known), 0)); }

double bird_slips(const struct bird *s, unsigned int from, unsigned int ms) { return s->obj < 0 ? 0 : spreads_from(s, s->pool + s->obj, 0, 0, max2(since(ms, from), 0)); }

void bird_tracked(struct bird *s, unsigned int from, unsigned int ms, struct bird_point by, double errs)
{
    struct bird_thing *o = held(s);

    if (!on_its_way(s))
        return;
    sees_way(&s->way, &s->turn, &(struct bird_seen){ ms, from, by, errs + covers(s, o, ms) });
    now_so(s, o);
}

static void moves_on(struct bird *s, struct bird_thing *o, double errs)
{
    struct bird_course *w = &s->way;
    const struct bird_camera_way *c = &s->turn;
    const double l = max2(long_of(o), 1e-3);
    const int headed = o->says > 0;
    int odd_one;
    const struct bird_point skull = { headed * o->skull.x * l, headed * o->skull.y * 1.5 * l };
    const struct bird_seen q = { s->taken, 0, !headed ? mid(o->b) : o->headed == s->ms ? mid(o->head) : plus(mid(o->b), skull), o->plain ? errs : square(SCATTER * l) * (headed && o->headed != s->ms ? 2 : 1) + errs + covers(s, o, s->taken) };
    struct bird_point to, by;

    if (w->of != o->serial) {
        clear(w, sizeof *w);
        w->of = o->serial;
    }
    if (w->headed != headed || o->turned == s->ms) {
        by = minus(skull, w->skull);
        for (int i = 0; i < w->n; i++)
            w->seen[i].at = w->seen[i].from ? w->seen[i].at : plus(w->seen[i].at, by);
    }
    w->headed = headed;
    w->skull = skull;
    can_do(s, o);
    odd_one = w->n && far(minus(on_way(w, c, q.ms), q.at), (struct bird_point){ 0, 0 }) > OVERRULED * root(w->is.xx + q.errs);
    if (odd_one && !s->sighted)
        forgets(w, s->ms, 1);
    if (!odd_one || !s->sighted)
        sees_way(w, c, &q);
    to = on_way(w, c, s->taken);
    by = minus(to, headed ? mid(o->head) : mid(o->b));
    if (headed) {
        o->head = shifted(o->head, by.x, by.y);
        o->eye_box = shifted(o->eye_box, by.x, by.y);
        by = minus(to, plus(mid(o->b), skull));
        if (far(by, (struct bird_point){ 0, 0 }) > 2 * SIDE_NEAR * l)
            o->b = shifted(o->b, by.x, by.y);
    } else
        o->b = shifted(o->b, by.x, by.y);
    w->placed = to;
    now_so(s, o);
}

int bird_on_course(const struct bird *s) { return on_its_way(s); }

int bird_placed(const struct bird *s, unsigned int ms)
{
    const struct bird_thing *o = s->pool + imax(s->obj, 0);

    return on_its_way(s) && strays(s, o, max2(since(ms, o->known), 0)) < SURE_WAY * long_of(o);
}

struct bird_point bird_on(const struct bird *s, unsigned int ms)
{
    struct bird_point to;

    if (!on_its_way(s))
        return (struct bird_point){ 0, 0 };
    to = on_way(&s->way, &s->turn, ms);
    return (struct bird_point){ to.x - s->way.placed.x, to.y - s->way.placed.y };
}

struct bird_point bird_centre(const struct bird *s, unsigned int ms)
{
    const struct bird_thing *o = s->pool + imax(s->obj, 0);

    return !on_its_way(s) ? mid(o->b) : minus(on_way(&s->way, &s->turn, ms), s->way.headed ? s->way.skull : (struct bird_point){ 0, 0 });
}

int bird_turned(const struct bird *s, unsigned int from, unsigned int to, struct bird_point *at)
{
    const struct bird_camera_way *c = &s->turn;

    *at = minus(plus(*at, turned(c, to)), turned(c, from));
    return c->n && since(from, c->ms[0]) >= -LASTS;
}

static void drop(struct bird *s, int q)
{
    int n = 0;

    for (int i = 0; i < s->ncand; i++)
        if (s->cand[i] != q)
            s->cand[n++] = s->cand[i];
    s->ncand = n;
}

static void list(struct bird *s, int q)
{
    if (s->ncand < BIRD_POOL)
        s->cand[s->ncand++] = q;
}

static struct bird_thing *new_thing(struct bird *s, const struct bird_hit *h, double score, double width)
{
    struct bird_thing *q = 0;

    for (int i = 0; i < BIRD_POOL && (!q || q->live); i++) {
        struct bird_thing *c = s->pool + i;

        if (!c->live || (c->live == 1 && c->mark < s->t && i != s->obj && (!q || c->mark < q->mark)))
            q = c;
    }
    if (!q)
        return 0;
    drop(s, q - s->pool);
    clear(q, sizeof *q);
    q->b = h->b;
    q->score = q->top = score;
    q->cls = h->cls;
    q->w = h->b.x1 - h->b.x0;
    q->h = h->b.y1 - h->b.y0;
    q->live = q->hits = 1;
    q->zoom = 1 / width;
    q->taken = q->born = q->known = s->taken;
    unsure(s, q, SCATTER * ext(h->b));
    q->seen = s->ms;
    q->mark = s->t;
    q->serial = ++s->made;
    list(s, q - s->pool);
    return q;
}

static void sweep(struct bird *s)
{
    for (int i = 0; i < BIRD_POOL; i++)
        s->pool[i].live = i == s->obj;
    for (int i = 0; i < s->ncand; i++)
        cand(s, i)->live = 1;
}

static int name(struct bird *s, struct bird_thing *o)
{
    if (!o->id)
        o->id = ++s->ids;
    return o->id;
}

static void again(struct bird *s, struct bird_thing *q, const struct bird_hit *h)
{
    if (h->cls != 1 || q->cls == 1)
        settle(s, q, h->b);
    q->score = h->score;
    q->top = max2(q->top, h->score);
    q->hits++;
    q->miss = 0;
    q->mark = s->t;
    q->seen = s->ms;
}

static double together(double a, double b) { return a * b <= 0 ? 0 : min2(mag(a), mag(b)); }

static double odd_at(const struct bird_thing *o, struct bird_box at, struct bird_box b, double far)
{
    const double l = max2(max2(ext(at), long_of(o)), .01), way = hyp(together(b.x0 - at.x0, b.x1 - at.x1), together(b.y0 - at.y0, b.y1 - at.y1) / 1.5);

    return max2(way - far, 0) / l + fold(ext(b), l);
}

static double odd(const struct bird_thing *o, struct bird_box b, double far) { return odd_at(o, o->b, b, far); }

static int another(struct bird *s, unsigned int then, struct bird_box b)
{
    for (int i = 0; i < s->ncand; i++)
        if (since(then, cand(s, i)->born) >= 0 && same_place(ahead(s, cand(s, i), s->taken), b))
            return 1;
    return 0;
}

static int still_there(const struct bird_thing *o, const struct bird_hit *d, int n)
{
    while (n--)
        if (!d[n].out && body(d[n].cls) && d[n].score >= ASIDE && within(o->b, mid(d[n].b)))
            return 1;
    return 0;
}

static const struct bird_hit *body_on(const struct bird *s, const struct bird_thing *o, struct bird_point at, const struct bird_hit *d, int n)
{
    const struct bird_hit *best = 0;
    double key = 0;

    for (int i = 0; i < n; i++) {
        const struct bird_hit *h = d + i;
        const double off = dist(h->b, o->b) / max2(ext(h->b), 1e-4);

        if (h->out || !body(h->cls) || h->score < s->first[h->cls] || !within(h->b, at) || (best && off >= key))
            continue;
        best = h;
        key = off;
    }
    return best;
}

static int two_in_one(struct bird *s, const struct bird_thing *o, struct bird_box b)
{
    for (int i = 0; i < s->ncand; i++) {
        const struct bird_point at = mid(ahead(s, cand(s, i), s->taken));

        if (within(b, at) && !within(o->b, at))
            return 1;
    }
    return 0;
}

static double fits(struct bird *s, const struct bird_thing *o, const struct bird_hit *h, const double *keep, unsigned int then, int gone)
{
    const int sure = since(s->taken, then) <= 2 * s->finder.each;
    const double far = !gone ? 0 : min2(reach(s, o, then, s->taken), s->pick ? long_of(o) : 1), e = odd(o, h->b, far), r = ext(h->b) / max2(long_of(o), 1e-3);

    if (h->out || !body(h->cls) || (s->sighted && !has(h->b, s->sight, .15)) || e >= (gone || s->sighted || (sure && o->followed) ? TIE : FITS))
        return -1;
    if (r <= 1 / (sure ? ALIKE : SPREADS) || (sure && r >= ALIKE && (!bird_flies(s) || r >= SPREADS || two_in_one(s, o, h->b))) || (gone ? h->score < ASIDE || another(s, then, h->b) : keep && h->score < keep[h->cls] && iou(h->b, o->b) < .4))
        return -1;
    return e;
}

static int apart_from(struct bird_box a, struct bird_box b) { return !within(a, mid(b)) && !within(b, mid(a)); }

static const struct bird_hit *best_of(struct bird *s, const struct bird_thing *o, const struct bird_hit *d, int n, const double *keep, unsigned int then)
{
    const int lost = out_of_sight(s, o, s->waits) && !(on_its_way(s) && strays(s, o, max2(since(s->taken, o->known), 0)) < long_of(o));
    const int ways = (bird_flies(s) && still_there(o, d, n)) || (s->pick && (s->sighted || lost)) ? 1 : 2;
    const struct bird_hit *best = 0;
    double key = 0, own = 0;

    for (int gone = 0; gone < ways && !best; gone++) {
        for (int i = 0; i < n; i++) {
            const double e = fits(s, o, d + i, keep, then, gone), v = e - .0005 * d[i].score;

            if (e < 0 || (best && v >= key))
                continue;
            best = d + i;
            key = v;
            own = e;
        }
        for (int i = 0; i < n && best && s->pick && !s->sighted; i++) {
            const double e = fits(s, o, d + i, keep, then, gone);

            if (e >= 0 && apart_from(d[i].b, best->b) && e - own < SIGMAS * 1.4142135623730951 * SCATTER) {
                s->crowd = s->taken;
                return 0;
            }
        }
    }
    return best;
}

static int on_patch(const struct bird *s, const struct bird_hit *d, int n)
{
    while (n--)
        if (!d[n].out && body(d[n].cls) && d[n].score >= ASIDE && has(d[n].b, s->sight, .15))
            return 1;
    return 0;
}

static int crowded(const struct bird_thing *o, const struct bird_hit *its, const struct bird_hit *d, int n)
{
    while (n--)
        if (d[n].out != TOO_SMALL && body(d[n].cls) && d[n].score >= ASIDE && apart_from(d[n].b, its->b) && odd(o, d[n].b, 0) < FITS)
            return 1;
    return 0;
}

static const struct bird_hit *body_of(struct bird *s, const struct bird_thing *o, const struct bird_hit *d, int n, const double *keep)
{
    const struct bird_view *w = keep ? &s->win : &s->look.win;
    const struct bird_box all = { w->x, w->y, w->x + w->across, w->y + w->down };
    const struct bird_hit *best = 0;

    if (o->plain)
        return body_on(s, o, s->sighted ? s->sight : mid(o->b), d, n);
    if (s->claims && (best = body_on(s, o, s->claim, d, n)) && fold(ext(best->b), max2(long_of(o), 1e-3)) < fold(SPREADS, 1)) {
        s->manned = s->taken;
        return best;
    }
    best = best_of(s, o, d, n, keep, o->taken);
    s->crowd = best && s->pick && crowded(o, best, d, n) ? s->taken : s->crowd;
    if (best || !s->manned || (s->sighted && on_patch(s, d, n)))
        s->manned = s->taken;
    if (best || !s->sighted || s->manned == s->taken)
        return best;
    if (!within(all, s->sight) || (s->crowd && since(s->taken, s->crowd) < COVERED_MS && since(s->taken, s->manned) < COVERED_MS))
        return 0;
    s->sighted = 0;
    best = best_of(s, o, d, n, keep, s->manned);
    s->sighted = !best || another(s, s->manned, best->b);
    return s->sighted ? 0 : best;
}

static int near_bird(const struct bird_thing *o, const struct bird_hit *d, double least)
{
    return odd(o, d->b, 0) < least || (d->cls == 1 && within(o->b, mid(d->b)));
}

static int on_place(struct bird_box b, struct bird_box x) { return dist(x, b) / max2(max2(ext(x), ext(b)), 1e-4) + fold(ext(b), max2(ext(x), 1e-4)) < SAME; }

static struct bird_thing *first_same(struct bird *s, struct bird_box b)
{
    for (int i = 0; i < s->ncand; i++)
        if (same_place(cand(s, i)->b, b))
            return cand(s, i);
    return 0;
}

static int in_a_body(const struct bird_hit *h, const struct bird_hit *d, int n)
{
    while (n--)
        if (!d[n].out && body(d[n].cls) && has(d[n].b, mid(h->b), .1))
            return 1;
    return 0;
}

static int hidden(const struct bird_thing *q, struct bird_box at, const struct bird_thing *by, struct bird_box there) { return q->miss && since(by->seen, q->seen) > 0 && iou(at, there) > 0; }

static int goes_along(const struct bird_thing *o, const struct bird_thing *c, struct bird_box to, const struct bird_hit *its, const struct bird_hit *h)
{
    return body(h->cls) && same_place(its->b, h->b) && odd_at(c, to, h->b, 0) - odd(o, h->b, 0) <= max2(odd_at(c, to, its->b, 0) - odd(o, its->b, 0), 0);
}

static double left_for(const struct bird_thing *o, const struct bird_hit *its, const struct bird_hit *d, int n, double none)
{
    for (int i = 0; i < n; i++)
        if (!d[i].out && body(d[i].cls) && !(its && same_place(its->b, d[i].b)))
            none = min2(none, odd(o, d[i].b, 0));
    return none;
}

static void shares(struct bird *s, struct bird_hit *d, int n)
{
    const struct bird_thing *o = held(s);
    const double errs = 1.4142135623730951 * SCATTER;

    for (int i = 0; o && !o->plain && i < s->ncand; i++) {
        struct bird_thing *c = cand(s, i);
        const struct bird_box to = ahead(s, c, s->taken);
        const int behind = hidden(o, o->b, c, to), before = hidden(c, to, o, o->b);
        const struct bird_hit *its = 0;
        double own = left_for(o, 0, d, n, TIE), least = own + (before && own < SIGMAS * errs ? 0 : TIE);

        for (int j = 0; c->beside && j < n; j++) {
            const double fits = d[j].out || !body(d[j].cls) ? TIE : odd_at(c, to, d[j].b, 0), all = fits < TIE ? fits + left_for(o, d + j, d, n, behind && fits - odd(o, d[j].b, 0) < errs ? 0 : TIE) : least;

            if (all < least) {
                its = d + j;
                least = all;
            }
        }
        if (!its || !near_bird(o, its, FITS))
            continue;
        again(s, c, its);
        for (int j = 0; j < n; j++)
            if (goes_along(o, c, to, its, d + j))
                d[j].out = ANOTHERS;
        for (int j = 0; j < n; j++)
            if (!body(d[j].cls) && has(its->b, mid(d[j].b), .1) && !in_a_body(d + j, d, n))
                d[j].out = ANOTHERS;
    }
}

int bird_covered(const struct bird *s, unsigned int ms)
{
    const struct bird_thing *o = bird_held(s);

    for (int i = 0; o && i < s->ncand; i++)
        if (s->pool[s->cand[i]].beside && hidden(o, o->b, s->pool + s->cand[i], ahead(s, s->pool + s->cand[i], ms)))
            return 1;
    return 0;
}

static void waits_behind(struct bird *s)
{
    const struct bird_thing *o = held(s);

    s->way.more = bird_covered(s, s->taken) ? (int)s->waits : o && o->miss ? s->way.more : 0;
}

static int cut_off(const struct bird *s, struct bird_box b, struct bird_view w)
{
    const double e = SCATTER * ext(b), right = w.x + w.across, low = w.y + w.down;
    const struct bird_box f = s->frame;

    return (b.x0 < w.x + e && w.x > f.x0 + .01) || (b.x1 > right - e && right < f.x1 - .01)
        || (b.y0 < w.y + e && w.y > f.y0 + .01) || (b.y1 > low - e && low < f.y1 - .01);
}

static int on_a_body(const struct bird *s, const struct bird_hit *h, const struct bird_hit *d, int n)
{
    while (n--)
        if (!d[n].out && body(d[n].cls) && d[n].score >= s->first[d[n].cls] && iou(h->b, d[n].b) > 0)
            return 1;
    return 0;
}

static const struct bird_hit *starter(const struct bird *s, const struct bird_hit *d, int n, int i)
{
    const struct bird_hit *h = d + i % n;

    return h->out || (i < n ? !body(h->cls) : h->cls != 1 || on_a_body(s, h, d, n)) ? 0 : h;
}

static double sum(const struct bird *s, const struct bird_thing *q)
{
    const double *w = s->finder_says;

    return q->looks + FINDER_SHARE * (w[0] + w[1] * (q->top / 1000) + w[2] * (max2(q->top - 850, 0) / 100) + w[3] * (q->cls == 1));
}

static void takes(struct bird *s, struct bird_thing *o, struct bird_box b, int whole)
{
    const int gone = odd(o, b, 0) > TIE;

    if (o->plain || (since(s->taken, o->taken) > 0 && odd(o, b, reach(s, o, o->taken, s->taken)) >= TIE))
        s->way.of = 0;
    if (gone) {
        o->was |= proven(o);
        o->looks = max2(o->looks, 0);
        o->rates = o->yes = o->certain = o->followed = 0;
        s->leapt = s->ms;
    }
    sees(s, o, mid(o->b), b);
    o->b = b;
    o->taken = s->taken;
    for (int i = s->ncand; i--;)
        if ((gone || !cand(s, i)->beside) && same_place(ahead(s, cand(s, i), s->taken), b))
            drop(s, s->cand[i]);
    if (whole || o->plain) {
        const double pace = o->plain ? 1 : SIZE_PACE;

        o->w += pace * (b.x1 - b.x0 - o->w);
        o->h += pace * (b.y1 - b.y0 - o->h);
    }
    o->plain = 0;
}

static int on_point(const struct bird *s, struct bird_box b) { return has(b, s->point, .2); }

static int may_lock(struct bird *s, const struct bird_thing *q)
{
    const struct bird_thing *o = held(s);

    if (sum(s, q) < YES || !bird_in_area(s, q->b) || s->pick == BIRD_PICKED || (s->pick && !on_point(s, q->b)))
        return 0;
    return !o || (!o->certain && o->rates && q->rates >= imin(o->rates, SURE_LOOKS) && q->rate > o->rate + VIE_AHEAD);
}

static void let_go(struct bird *s)
{
    struct bird_thing *o = held(s);

    if (!o)
        return;
    o->looks = min2(o->looks, 0);
    o->miss = 0;
    o->hits = 1;
    o->mark = s->t;
    list(s, s->obj);
    s->obj = -1;
}

static void lock(struct bird *s, struct bird_thing *q)
{
    let_go(s);
    s->obj = q - s->pool;
    drop(s, s->obj);
    q->w = q->b.x1 - q->b.x0;
    q->h = q->b.y1 - q->b.y0;
    if (q->cls == 1) {
        q->w *= 3;
        q->h *= 3;
    }
    q->miss = q->yes = q->dark = 0;
    q->has_head = q->eye = q->was = 0;
    s->untold = s->manned = s->crowd = 0;
    s->claims = 0;
    q->looks = max2(q->looks, 0) + TRUST;
    q->seen = s->ms;
    s->flies = (struct bird_point){ 0, 0 };
    s->pick = s->pick ? BIRD_PICKED : BIRD_ANY;
}

static struct bird_point on_bird(struct bird_box b, struct bird_box bird, double l)
{
    struct bird_point m = mid(b), a = mid(bird);

    l = max2(l, 1e-3);
    return (struct bird_point){ (m.x - a.x) / l, (m.y - a.y) / 1.5 / l };
}

static double apart(struct bird_point a, struct bird_point b) { return hyp(a.x - b.x, a.y - b.y); }

static int fresh(const struct bird *s, unsigned int then) { return then && s->ms - then <= TURNS_MS / 2; }

static const struct bird_hit *eye_in(const struct bird_hit *h, const struct bird_hit *d, int n)
{
    const struct bird_hit *e = 0;

    for (int i = 0; i < n; i++)
        if (eye(d[i].cls) && has(h->b, mid(d[i].b), 0) && (!e || d[i].score > e->score))
            e = d + i;
    return e;
}

static double eye_says(const struct bird_hit *e, int by)
{
    return clip(((e ? e->score : 0) - EYE_EVEN[by]) / EYE_STEP, -EYE_NONE[by], EYE_MOST);
}

static double eye_visible(const struct bird_thing *o, const struct bird_hit *h, double width)
{
    const double size = 1 + log_2(max2(ext(h->b) / width * LOOK_PX / EYE_PX, .25)), sharp = 1 - o->blur / EYE_BLUR;

    return max2(clip(size, 0, 1) * clip(sharp, 0, 1), EYE_LEAST);
}

static double eye_proves(double says, double visible) { return says > 0 ? says : ln(1 - visible + visible * ex(says)); }

static double speaks(const struct bird_hit *h, const struct bird_hit *d, int n, int by)
{
    return min2(HEAD_SAYS * (h->score - HEAD_LEAST) + HEAD_SURE_SAYS * max2(h->score - HEAD_SURE, 0), SPEAKS_MOST) + clip(eye_says(eye_in(h, d, n), by), 0, 1);
}

static double behind(const struct bird *s, struct bird_point a, double l)
{
    const double x = s->flies.x / l, y = s->flies.y / 1.5 / l, fast = max2(hyp(x, y), 1e-9);

    return SPEAKS_MOST * clip(fast / WAFTS - 1, 0, 1) * clip(-(a.x * x + a.y * y) / fast / SIDE_NEAR, 0, 1);
}

static void find_head(struct bird *s, struct bird_thing *o, const struct bird_hit *d, int n, int by, double width, double news)
{
    const double l = max2(long_of(o), 1e-3);
    const struct bird_point carried = fresh(s, o->headed) ? on_bird(o->head, o->b, l) : o->skull;
    const struct bird_hit *is = 0, *rival = 0, *e = 0;
    struct bird_point at = o->skull, to = at;
    const double near = SIDE_NEAR + (on_its_way(s) ? 2 * bird_strays(s, s->taken) / l : 0);
    double one = 0, other = 0, key = 0;
    int heads = 0;

    for (int i = 0; i < n; i++) {
        const struct bird_hit *h = d + i;
        const struct bird_point a = on_bird(h->b, o->b, l);
        const double r = ext(h->b) / l, off = min2(apart(a, o->skull), apart(a, carried));
        double w;

        if (h->cls != 1 || h->out == ANOTHERS || h->score < HEAD_LEAST || r > .75 || !has(o->b, mid(h->b), .15))
            continue;
        w = speaks(h, d, n, by) - behind(s, a, l);
        if (w < 0)
            continue;
        heads++;
        if (o->says > 0 && off < near) {
            const double v = w - 2 * square(off / near);

            if (!is || v > key) {
                is = h;
                key = v;
                one = w;
                at = a;
            }
        } else if (!rival || w > other) {
            rival = h;
            other = w;
            to = a;
        }
    }
    if (heads == 1 && (is ? is : rival)->score >= HEAD_LONE) {
        one = is ? max2(one, ALONE) : 0;
        other = rival ? max2(other, ALONE) : 0;
    }
    o->says = min2(o->says * (1 - SIDE_GONE * news) + news * one, SIDE_TOP) - news * (other + (o->says > 0 ? behind(s, o->skull, l) : 0));
    if (is) {
        const double r = SIDE_GOES * news * min2(one / SPEAKS_LOW, 1);

        o->skull.x += r * (at.x - o->skull.x);
        o->skull.y += r * (at.y - o->skull.y);
    }
    if (rival && o->says <= 0) {
        o->says = min2(max2(-o->says, .5 * other), other);
        o->skull = to;
        o->eye_sum = o->eye_on = 0;
        o->turned = s->ms;
        is = rival;
    }
    if (!is)
        return;
    o->head = is->b;
    o->headed = s->ms;
    if (o->says < LEADS)
        return;
    o->has_head = 1;
    e = eye_in(is, d, n);
    one = eye_proves(eye_says(e, by), eye_visible(o, is, width));
    o->eye_sum = clip(o->eye_sum + (o->eye_sum ? min2(EYE_SHARE * news, 1) : 1) * one, -EYE_SURE, EYE_SURE);
    if (mag(o->eye_sum) >= EYE_SURE)
        o->eye_on = o->eye_sum > 0;
    if (o->eye_on && one > 0) {
        o->eye = e->cls;
        o->eye_box = e->b;
        o->eye_score = e->score;
    }
}

static double zoom_for(const struct bird *s, double w, double h)
{
    const struct bird_box f = s->frame;

    return 1 / max2((w + 48) / (384 * (f.x1 - f.x0)), (h + 48) / (256 * (f.y1 - f.y0)));
}

static double limit(const struct bird *s, double z, const struct bird_thing *o) { return min2(z, max2(zoom_for(s, o->w * 384, o->h * 256), 1)); }

struct bird_window bird_window(struct bird *s)
{
    struct bird_thing *o = held(s), *q = 0;
    struct bird_point p = { .5, .5 };
    double z = 1;

    s->how = s->held;
    if (o) {
        p = mid(o->b);
        z = limit(s, clip(1 / (FOLLOW_FILL * max2(ext(o->b), 1e-3)), 1, FOLLOW_ZOOM), o);
    } else {
        for (int i = 0; i < s->ncand; i++) {
            struct bird_thing *c = cand(s, i);

            if (c->cls != 1 && (!q || c->score > q->score) && (!c->asks || sum(s, c) >= VISIT))
                q = c;
        }
        if (q) {
            q->asks++;
            p = mid(q->b);
        } else {
            int turn = s->area == BIRD_AUTO ? s->t & 3 : s->area == BIRD_3D && s->t % 3 == 2;

            z = turn & 1 ? 1 : 1.5;
            if (s->area == BIRD_AUTO) {
                if (turn == 2) {
                    int i = s->corner++ & 3;

                    p = (struct bird_point){ mix(s->frame.x0, s->frame.x1, i & 1 ? .72 : .28), mix(s->frame.y0, s->frame.y1, i > 1 ? .72 : .28) };
                }
            } else if (!turn)
                p = s->point;
        }
    }
    for (int i = 0; i < 2; i++) {
        double w = i ? 256 : 384, a = 0;

        if (o)
            a = max2(w * (i ? o->h : o->w), 3 * w * (i ? o->h : o->w) - 48);
        else if (q)
            a = 2 * w * (i ? q->b.y1 - q->b.y0 : q->b.x1 - q->b.x0);
        else if (z > 1)
            a = 24;
        s->ask[i] = (s->ask[i] + a) / 2;
    }
    if (q)
        z = min2(VISIT_ZOOM, max2(1, zoom_for(s, s->ask[0], s->ask[1])));
    if (o && o->miss > 1 && o->miss % 3 == 0) {
        p = (struct bird_point){ .5, .5 };
        z = 1;
    } else if (o && o->miss & 1)
        z = limit(s, o->zoom, o);
    return (struct bird_window){ p, z };
}

static int asks_first(struct bird *s, const struct bird_thing *o, struct bird_box b)
{
    if (bird_flies(s) || !o->followed || !s->answered || since(s->ms, s->answered) > SIGMAS * s->examiner.each || odd(o, b, 0) <= TIE)
        return 0;
    if (s->untold && since(s->ms, s->untold) <= SIGMAS * s->examiner.each && dist(b, s->leap) < SAME * long_of(o) + s->swift * square(since(s->taken, s->leap_at)) / 2)
        return 0;
    s->leap = b;
    s->leap_at = s->taken;
    s->doubted = s->ms;
    return 1;
}

static int gives_up(const struct bird *s, const struct bird_thing *o) { return !s->pick && out_of_sight(s, o, s->waits); }

static int shows_bird(const struct bird *s, struct bird_thing *o, const struct bird_hit *h)
{
    o->top = h ? max2(o->top, h->score) : o->top;
    return h && sum(s, o) >= YES;
}

static int find_bird(struct bird *s, struct bird_thing *o, const struct bird_hit *d, int n)
{
    const double *keep = s->keep[s->how];
    const struct bird_box from = fresh(s, o->headed) ? o->head : o->b;
    const struct bird_hit *best = body_of(s, o, d, n, keep);
    double key = 0;

    if (o->plain && !shows_bird(s, o, best))
        return 0;
    if (best && asks_first(s, o, best->b))
        best = 0;
    if (best) {
        o->cut = cut_off(s, best->b, s->win);
        takes(s, o, best->b, !o->cut);
        o->score = best->score;
        o->top = max2(o->top, best->score);
        o->mark = s->t;
        o->zoom = 1 / s->win.width;
        return 1;
    }
    for (int i = 0; i < n; i++)
        if (d[i].cls == 1 && !d[i].out && d[i].score >= keep[1] && (!best || dist(d[i].b, from) < key)) {
            best = d + i;
            key = dist(d[i].b, from);
        }
    if (!best)
        return 0;
    if (!within(o->b, mid(best->b))) {
        const struct bird_point a = mid(best->b), b = mid(from);
        const struct bird_box to = shifted(o->b, a.x - b.x, a.y - b.y);

        if (!fresh(s, o->headed) || key > NOD * long_of(o) + reach(s, o, o->taken, s->taken) || another(s, o->taken, best->b) || asks_first(s, o, to))
            return 0;
        takes(s, o, to, 0);
    }
    o->taken = s->taken;
    return 1;
}

static void find_others(struct bird *s, struct bird_hit *d, int n)
{
    struct bird_thing *o = held(s);
    const double agrees = SIGMAS * 1.4142135623730951 * SCATTER;
    signed char last[BIRD_POOL];
    int m = s->ncand;

    for (int i = 0; i < m; i++)
        last[i] = s->cand[i];
    s->ncand = 0;
    for (int i = 0; i < m; i++)
        if (s->pool[last[i]].mark == s->t)
            list(s, last[i]);
    for (int i = 0; i < 2 * n; i++) {
        const struct bird_hit *h = starter(s, d, n, i);
        struct bird_thing *q = 0;
        double key = 0;

        if (!h || h->score < s->first[h->cls] || (o && near_bird(o, h, SAME)))
            continue;
        for (int j = 0; j < m; j++) {
            struct bird_thing *c = s->pool + last[j];
            const struct bird_box to = ahead(s, c, s->taken);
            const double l = max2(ext(to), ext(h->b)), way = dist(to, h->b) / l;

            if (c->mark != s->t && (same_place(to, h->b) || (way - reach(s, c, c->taken, s->taken) / l < agrees && fold(ext(h->b), max2(ext(to), 1e-4)) < agrees)) && (!q || way < key)) {
                q = c;
                key = way;
            }
        }
        if (q) {
            again(s, q, h);
            q->zoom = 1 / s->win.width;
            list(s, q - s->pool);
        } else
            q = new_thing(s, h, h->score, s->win.width);
        if (q) {
            q->cut = cut_off(s, h->b, s->win);
            q->gaze = eye_says(eye_in(h, d, n), 0) > 0;
            q->beside |= o && o->taken == s->taken && body(h->cls) && iou(h->b, o->b) <= 0 && fold(ext(h->b), max2(ext(o->b), 1e-4)) < fold(ALIKE, 1);
        }
    }
    for (int i = 0; i < m; i++) {
        struct bird_thing *q = s->pool + last[i];

        if (q->mark != s->t && s->ms - q->seen < SLACK_MS) {
            q->miss++;
            list(s, last[i]);
        }
    }
}

static void weigh(struct bird *s)
{
    const double left = s->before ? ex(-(double)(s->ms - s->before) / FORGETS_MS) : 1;
    struct bird_thing *first = 0;

    s->before = s->ms;
    if (held(s))
        held(s)->looks *= left;
    for (int i = 0; i < s->ncand; i++) {
        struct bird_thing *q = cand(s, i);

        q->looks *= left;
    }
    for (int i = 0; i < s->ncand; i++) {
        struct bird_thing *q = cand(s, i);

        if (q->mark == s->t && may_lock(s, q) && (!first || (!held(s) && q->gaze > first->gaze)))
            first = q;
    }
    if (first)
        lock(s, first);
}

int bird_in_area(const struct bird *s, struct bird_box b)
{
    struct bird_point m = mid(b);
    int n = s->main != 0;

    return !s->cells.x || (mag(m.x - (int)(s->point.x * 383) / 384.) < (s->cells.x / 2 + n) * s->cell.x + (b.x1 - b.x0) / 2
        && mag(m.y - (int)(s->point.y * 255) / 256.) < (s->cells.y / 2 + n) * s->cell.y + (b.y1 - b.y0) / 2);
}

static struct bird_part part_of(struct bird_box b, double score)
{
    return (struct bird_part){ (b.x0 + b.x1) * 192, (b.y0 + b.y1) * 128, (b.x1 - b.x0) * 384, (b.y1 - b.y0) * 256, (int)score, 1 };
}

static const struct bird_box MARKED = { -.5 * PATCH / OWN_PX, -.75 * PATCH / OWN_PX, .5 * PATCH / OWN_PX, .75 * PATCH / OWN_PX };

int bird_pointed(const struct bird *s) { return s->obj >= 0 && s->pool[s->obj].plain; }

static void show(struct bird *s)
{
    struct bird_thing *o = held(s);

    s->main = o ? name(s, o) : 0;
    for (int i = 0; i < BIRD_PARTS; i++)
        s->part[i].on = 0;
    if (!o)
        return;
    if (bird_pointed(s)) {
        s->part[BIRD_BODY] = part_of(shifted(MARKED, s->sight.x, s->sight.y), o->score);
        return;
    }
    s->part[BIRD_BODY] = part_of(o->b, o->score);
    if (o->has_head)
        s->part[BIRD_HEAD] = part_of(o->head, 900);
    if (o->has_head && o->eye)
        s->part[o->eye == 2 ? BIRD_EYE_L : BIRD_EYE_R] = part_of(o->eye_box, o->eye_score);
}

int bird_step(struct bird *s, struct bird_view win, struct bird_hit *d, int n, unsigned int ms, unsigned int taken)
{
    struct bird_thing *o = held(s);
    const struct bird_thing *was = o;
    int all = n, saw = 0;

    n = 0;
    for (int i = 0; i < all; i++)
        if (bird_in_area(s, d[i].b)) {
            d[n] = d[i];
            d[n].out = max2((d[i].b.x1 - d[i].b.x0) * 384, (d[i].b.y1 - d[i].b.y0) * 256) < SMALLEST[d[i].cls] ? TOO_SMALL : 0;
            n++;
        }
    s->win = win;
    s->ms = ms;
    s->taken = taken;
    s->t++;
    paces(&s->finder, ms);
    shares(s, d, n);
    if (o) {
        const int seen = saw = find_bird(s, o, d, n);

        o->has_head = o->eye = 0;
        o->miss = seen ? 0 : o->miss + 1;
        if (seen)
            o->seen = ms;
    }
    find_others(s, d, n);
    weigh(s);
    if (o == held(s) && o && gives_up(s, o))
        let_go(s);
    o = held(s);
    saw = o && (saw || o != was);
    if (o && !o->miss)
        find_head(s, o, d, n, 0, s->win.width, 1);
    if (o && saw && bird_flies(s))
        moves_on(s, o, 0);
    waits_behind(s);
    show(s);
    sweep(s);
    return saw;
}

struct bird_point bird_speed(const struct bird *s) { return s->obj < 0 ? (struct bird_point){ 0, 0 } : s->pool[s->obj].v; }

struct bird_point bird_ahead(const struct bird *s, unsigned int from, unsigned int to)
{
    const struct bird_point v = bird_speed(s);
    const struct bird_thing *q = s->pool + imax(s->obj, 0);
    if (on_its_way(s)) {
        const struct bird_point a = on_way(&s->way, &s->turn, from), b = on_way(&s->way, &s->turn, to);

        return (struct bird_point){ b.x - a.x, b.y - a.y };
    }
    const unsigned int last = since(q->taken, q->known) > 0 ? q->taken : q->known;
    const int most = LASTS + s->way.more, ms = imin(since(to, last), most) - imin(since(from, last), most);

    return (struct bird_point){ v.x * ms, v.y * ms };
}

void bird_moves(struct bird *s, struct bird_point off, double errs, double way_ms, unsigned int ms)
{
    struct bird_thing *o = held(s);

    if (o) {
        const double place = o->xx;

        errs = root(errs * errs + covers(s, o, ms));
        o->xx = o->xv = 0;
        learns(s, o, off, way_ms, errs);
        o->xx = place + errs * errs;
        o->xv = 0;
        if (since(ms, o->known) > 0)
            o->known = ms;
    }
}

void bird_pans(struct bird *s, struct bird_point by, unsigned int known, double ms, unsigned int now)
{
    const unsigned int went = known & s->panned;
    const struct bird_point pans = { by.x / ms, by.y / ms };

    for (int i = 0; i < BIRD_POOL; i++) {
        const struct bird_point new = { went & 1 ? pans.x - s->pans.x : 0, went & 2 ? pans.y - s->pans.y : 0 };

        s->pool[i].v.x += new.x;
        s->pool[i].v.y += new.y;
        s->pool[i].vv += square(FOLLOWS) * (square(new.x) + square(new.y / 1.5));
    }
    s->pans = pans;
    s->panned = known;
    if (ms > LASTS) {
        clear(&s->turn, sizeof s->turn);
        s->way.of = 0;
    }
    if (s->turn.n == BIRD_CAMERA_WAY)
        forgets(&s->way, s->turn.ms[1], 0);
    turns(&s->turn, by, known, now, ms);
    s->way.of = s->way.n ? s->way.of : 0;
    if (on_its_way(s))
        held(s)->v = (struct bird_point){ s->way.is.v.x + s->turn.v.x, s->way.is.v.y + s->turn.v.y };
}

double bird_reach(const struct bird *s, double way_ms)
{
    const struct bird_thing *q = s->pool + s->obj;

    return s->obj < 0 ? 0 : s->swift * square(way_ms) / 2 + 2 * (strays(s, q, way_ms) - strays(s, q, 0));
}

void bird_goes(struct bird *s, int followed, struct bird_point way)
{
    struct bird_thing *o = held(s);

    if (!o)
        return;
    o->followed = (signed char)followed;
    o->b = shifted(o->b, way.x, way.y);
    o->head = shifted(o->head, way.x, way.y);
    o->eye_box = shifted(o->eye_box, way.x, way.y);
    s->sight = (struct bird_point){ s->sight.x + way.x, s->sight.y + way.y };
    s->way.placed = (struct bird_point){ s->way.placed.x + way.x, s->way.placed.y + way.y };
    for (int i = 0; i < BIRD_PARTS; i++) {
        s->part[i].x += way.x * 384;
        s->part[i].y += way.y * 256;
    }
}

static double about(const struct bird *s, const struct bird_thing *q, double l)
{
    return l * (1 + 2 * MARGIN) + 2 * strays(s, q, max2(since(s->ms, q->known), 0));
}

static double window(const struct bird *s, const struct bird_thing *q, double l, int n)
{
    double least = LOOK_PX / (PAST * SOURCE_PX), a;

    if (n >= 0 && q->seen_at)
        return clip(l * q->seen_at * AGAIN[n & 3], max2(least, l * (1 + 2 * MARGIN)), 1);
    a = clip(max2(LOOK_PX * l / BIRD_PX, about(s, q, l)), least, 1);
    return min2(a, max2(max2(1 / q->zoom, 1.5 * ext(q->b)), least));
}

static struct bird_point tile(const struct bird *s, int k)
{
    const struct bird_box f = s->frame;
    int n = IDLE_TILES, q = (n * n / 2 + k * (n + 1)) % (n * n);
    double e = .5 / IDLE_ZOOM;

    return (struct bird_point){ f.x0 + e + q % n * ((f.x1 - f.x0 - 2 * e) / (n - 1)), f.y0 + e + q / n * ((f.y1 - f.y0 - 2 * e) / (n - 1)) };
}

static double begins(double middle, double a, double low, double high) { return a < high - low ? clip(middle - a / 2, low, high - a) : (low + high - a) / 2; }

static int look_at(struct bird *s, struct bird_point p, double a, double round, struct bird_thing *q)
{
    struct bird_look *l = &s->look;

    l->win = (struct bird_view){ begins(p.x, a, s->frame.x0, s->frame.x1), begins(p.y, a, s->frame.y0, s->frame.y1), a, a, a };
    l->at = p;
    l->about = round;
    l->kind = q ? AT_THING : AT_PICTURE;
    if (q) {
        l->target = q - s->pool;
        l->serial = q->serial;
    }
    return 1;
}

static int doubts(const struct bird *s) { return s->doubted && since(s->ms, s->doubted) <= SIGMAS * s->examiner.each; }

static int look_at_bird(struct bird *s, struct bird_thing *o)
{
    double wide;

    if (doubts(s)) {
        const struct bird_box a = o->b, b = s->leap, all = { min2(a.x0, b.x0), min2(a.y0, b.y0), max2(a.x1, b.x1), max2(a.y1, b.y1) };

        s->doubted = 0;
        s->tells = 1;
        return look_at(s, mid(all), clip(max2(all.x1 - all.x0, all.y1 - all.y0) + 2 * MARGIN * max2(long_of(o), ext(b)), LOOK_PX / (PAST * SOURCE_PX), 1), 1, o);
    }
    wide = o->plain ? 1 << o->dark % 3 : o->dark ? 1 + WIDEN * imin(o->miss, 4) : 1;
    return look_at(s, mid(o->b), min2(1, window(s, o, long_of(o), o->dark - 1) * wide), about(s, o, long_of(o)) * wide, o);
}

int bird_aim(struct bird *s)
{
    struct bird_thing *o = held(s), *q = 0;
    double key = 0;
    int seen = 0, n;

    s->look.kind = NO_LOOK;
    for (int i = 0; i < s->ncand; i++)
        seen |= cand(s, i)->mark == s->t;
    for (int i = 0; i < s->ncand; i++) {
        struct bird_thing *c = cand(s, i);
        double v = c->score / 1000 + .5 * c->looks + !c->rates - .1 * (c->visits - 1) - .1 * c->miss + (!o && c->gaze);

        if (!o && s->t & 1 && s->tried.on && s->tried.there && s->tried.serial == c->serial) {
            q = c;
            seen = 1;
            break;
        }
        if ((!seen || c->mark == s->t) && (!q || v > key)) {
            q = c;
            key = v;
        }
    }
    if (o && (doubts(s) || s->pick || (s->fast && proven(o)) || !(q && seen && s->t & 1 && (!o->certain || sum(s, q) >= GUEST))))
        return (!proven(o) || doubts(s)) && look_at_bird(s, o);
    if (!q || (!seen && key < 0 && s->area != BIRD_WIDE)) {
        if (s->area == BIRD_WIDE)
            return 0;
        if (s->area == BIRD_AUTO)
            return look_at(s, tile(s, ++s->tile), 1 / IDLE_ZOOM, 0, 0);
        return s->idle++ & 1 ? look_at(s, s->point, 1 / 1.5, 0, 0) : look_at(s, (struct bird_point){ .5, .5 }, 1, 0, 0);
    }
    n = q->visits++;
    key = window(s, q, ext(q->b) * (q->cls == 1 ? 3 : 1), q->dark ? q->dark : n);
    if (!q->seen_at)
        key = min2(key * VIEWS[n & 1] * (1 + .2 * clip(since(s->ms, q->taken) / s->finder.each, 0, LOOKS)), 1);
    return look_at(s, mid(ahead(s, q, s->ms)), key, about(s, q, ext(q->b) * (q->cls == 1 ? 3 : 1)), q);
}

enum { BIRD_NEW, BIRD_HIDES, BIRD_ASTRAY, BIRD_CHANGES, BIRD_AWAY, BIRD_SETTLED, BIRD_RESTING };

static int does(const struct bird *s, const struct bird_thing *o)
{
    if (!proven(o))
        return BIRD_NEW;
    if (o->miss)
        return BIRD_HIDES;
    if (doubts(s) || !o->followed)
        return BIRD_ASTRAY;
    if (s->strange)
        return BIRD_CHANGES;
    if (on_its_way(s) && gets_away(s, o))
        return BIRD_AWAY;
    return !o->dark && mag(o->eye_sum) >= EYE_SURE ? BIRD_SETTLED : BIRD_RESTING;
}

int bird_between(struct bird *s, unsigned int ms)
{
    static const int rests[] = { [BIRD_NEW] = 0, [BIRD_HIDES] = 0, [BIRD_ASTRAY] = 0, [BIRD_CHANGES] = 0, [BIRD_AWAY] = 0, [BIRD_SETTLED] = SETTLED_MS, [BIRD_RESTING] = APART_MS };
    struct bird_thing *o = held(s);

    s->look.kind = NO_LOOK;
    return o && since(ms, o->told) >= rests[does(s, o)] && look_at_bird(s, o);
}

struct said { double body, head, blur; const struct bird_box *box, *skull; };

static struct said read_look(struct bird *s, const struct bird_hit *d, int n, const struct bird_thing *q)
{
    const struct bird_hit *own = q == held(s) ? body_of(s, q, d, n, 0) : 0;
    struct said a = { own ? own->score : 0, 0, own ? own->blur : 0, own ? &own->b : 0, 0 };
    struct bird_box b = q == held(s) ? q->b : ahead(s, q, s->taken), in = b;
    double l = max2(ext(b), 1e-4);
    const int skull = q->cls == 1 && q != held(s);
    const double go = q == held(s) ? 0 : reach(s, q, q->taken, s->taken);
    const struct bird_thing *o = held(s);

    for (int i = 0; i < n && q != held(s); i++) {
        struct bird_box x = d[i].b;
        double r = ext(x) / l;

        if (body(d[i].cls) && (!a.box || d[i].score > a.body) && (!o || skull || odd(o, x, 0) >= odd_at(q, b, x, 0)) && (skull ? has(x, mid(b), 0) : (dist(x, b) < SAME * max2(l, ext(x)) + go && r > 1 / SPREADS && r < SPREADS))) {
            a.box = &d[i].b;
            a.body = d[i].score;
            a.blur = d[i].blur;
        }
    }
    if (a.box && !skull)
        in = *a.box;
    for (int i = 0; i < n; i++)
        if (d[i].cls == 1 && !(q == o && d[i].out == ANOTHERS) && (!a.skull || d[i].score > a.head) && has(in, mid(d[i].b), skull ? .5 : .1)) {
            a.skull = &d[i].b;
            a.head = d[i].score;
        }
    return a;
}

static double gain(struct bird *s, struct bird_thing *q, const struct said *a)
{
    const double alike = ex(-max2(since(s->taken, q->told), 0) / ALIKE_MS), news = q->told ? (1 - alike) / (1 + alike) / NEWS_APART : 1;
    const double *w = s->examiner_says;
    const double one = max2(w[0] + w[1] * (a->body / 1000) + w[2] * (a->head / 1000) + w[3] * (max2(min2(a->body, a->head) - 750, 0) / 250), LEAST);

    if (a->box && a->body >= LIVES) {
        q->blur += (q->rates ? BLUR_PACE : 1) * (a->blur - q->blur);
        q->clear = q->blur < BLURRED ? s->taken : q->clear;
        q->disk = a->blur;
        q->looked = s->taken;
    }
    q->rates++;
    q->rate += max2(.3, 1.0 / q->rates) * (one - q->rate);
    q->certain |= q->rates >= SURE_LOOKS && q->rate >= SURELY;
    q->looks = clip(q->looks + min2(LOOK_SHARE * news, 1) * one, q == held(s) ? -TOP : LOW[s->how], TOP);
    q->told = s->taken;
    return news;
}

static void found(struct bird *s, struct bird_hit *d, int n, double least)
{
    const struct bird_thing *o = held(s);

    for (int i = 0; i < n; i++)
        d[i].out = d[i].score < max2(s->first[d[i].cls], least) || (d[i].cls != 1 && ext(d[i].b) * LOOK_PX < 8);
    for (int i = 0; i < 2 * n; i++) {
        const struct bird_hit *h = starter(s, d, n, i);
        struct bird_thing *q;
        struct said a;

        if (!h || !bird_in_area(s, h->b) || (o && near_bird(o, h, FITS)) || first_same(s, h->b))
            continue;
        q = new_thing(s, h, PLAIN, s->look.win.width);
        if (!q)
            return;
        q->hits = 0;
        a = read_look(s, d, n, q);
        (void)gain(s, q, &a);
    }
}

static int follow(struct bird *s, struct bird_thing *o, const struct said *a, const struct bird_hit *d, int n)
{
    const double score = max2(a->body, a->head);
    double news;

    o->has_head = o->eye = 0;
    news = gain(s, o, a);
    o->yes += score >= LIVES_SURE;
    if (score < LIVES) {
        if (gives_up(s, o) || (!s->pick && !proven(o) && !o->was && o->dark >= BLIND_LOOKS && sum(s, o) <= OFF))
            let_go(s);
        return 0;
    }
    if (o->plain && (a->body < LIVES || sum(s, o) < YES))
        return 0;
    if (a->body >= LIVES)
        takes(s, o, *a->box, !cut_off(s, *a->box, s->look.win));
    else if (o->miss && !has(o->b, mid(*a->skull), 0)) {
        const struct bird_point x = mid(*a->skull), y = mid(o->headed ? o->head : o->b);

        o->b = shifted(o->b, x.x - y.x, x.y - y.y);
    }
    o->seen = bird_in_area(s, o->b) ? s->ms : o->seen;
    o->taken = s->taken;
    o->miss = 0;
    find_head(s, o, d, n, 1, s->look.win.width, news);
    return 1;
}

static int judge(struct bird *s, struct bird_thing *q, const struct said *a)
{
    (void)gain(s, q, a);
    if (max2(a->body, a->head) < LIVES)
        return 0;
    if (a->box && a->body >= LIVES) {
        struct bird_box b = *a->box;
        int n = 0;

        settle(s, q, b);
        q->miss = 0;
        q->seen = s->ms;
        for (int i = 0; i < s->ncand; i++) {
            struct bird_thing *c = cand(s, i);

            if (c != q && (c->cls == 1 ? has(b, mid(c->b), 0) : same_place(c->b, b))) {
                q->looks = max2(q->looks, c->looks);
                q->top = max2(q->top, c->top);
            } else
                s->cand[n++] = s->cand[i];
        }
        s->ncand = n;
        if (q->cls == 1)
            q->cls = 4;
    }
    if (!may_lock(s, q))
        return 0;
    if (a->box)
        settle(s, q, *a->box);
    lock(s, q);
    q->yes = max2(a->body, a->head) >= LIVES_SURE;
    return 1;
}

int bird_answer(struct bird *s, struct bird_hit *d, int n, unsigned int ms, unsigned int taken)
{
    struct bird_look *l = &s->look;
    struct bird_thing *q = s->pool + l->target;
    const int kind = l->kind;
    int saw = 0;

    l->kind = NO_LOOK;
    s->ms = ms;
    s->taken = taken;
    for (int i = 0; i < n; i++)
        d[i].out = 0;
    if (kind == NO_LOOK)
        return 0;
    s->answered = ms;
    paces(&s->examiner, ms);
    if (kind == AT_THING && q->live && q->serial == l->serial) {
        struct said a;

        shares(s, d, n);
        a = read_look(s, d, n, q);
        if (max2(a.body, a.head) >= LIVES) {
            q->dark = 0;
            q->seen_at = l->win.width / max2(ext(q->b), 1e-4);
        } else {
            q->dark++;
            s->untold = s->tells ? ms : s->untold;
        }
        s->tells = 0;
        saw = q == held(s) ? follow(s, q, &a, d, n) : judge(s, q, &a);
        if (saw && q == held(s) && bird_flies(s))
            moves_on(s, q, 0);
        q->live = 2;
        found(s, d, n, ASIDE);
        waits_behind(s);
        show(s);
    } else
        found(s, d, n, kind == AT_PICTURE ? 0 : ASIDE);
    sweep(s);
    return saw;
}

static int worth_a_try(struct bird *s, const struct bird_thing *q)
{
    return bird_in_area(s, q->b) && since(s->ms, q->taken) <= 4 * s->finder.each && q->hits + (q->looks > 0) >= TRY_LOOKS && sum(s, q) >= TRY_LEAST;
}

static void bars(struct bird *s, const struct bird_box b, double sum)
{
    for (int i = 0; i < s->nrest; i++)
        if (on_place(b, s->rest[i].b)) {
            s->rest[i].sum = sum;
            return;
        }
    s->rest[s->nrest < BIRD_RESTS ? s->nrest++ : (s->rested++ & 0x7FFF) % BIRD_RESTS] = (struct bird_rest){ b, sum };
}

static int barred(const struct bird *s, const struct bird_thing *c)
{
    for (int i = 0; i < s->nrest; i++)
        if (on_place(c->b, s->rest[i].b) && sum(s, c) <= s->rest[i].sum + VIE_AHEAD)
            return 1;
    return 0;
}

const struct bird_try *bird_trial(struct bird *s, int there, int barren)
{
    struct bird_try *t = &s->tried;
    struct bird_thing *q = 0, *next = 0;

    if (s->obj >= 0) {
        t->on = s->nrest = 0;
        return 0;
    }
    for (int i = 0; i < s->ncand && t->on && !q; i++)
        if (cand(s, i)->serial == t->serial || on_place(cand(s, i)->b, t->b))
            q = cand(s, i);
    t->there = t->on && there == t->id;
    if (t->on && (q ? barren == t->id : t->there))
        bars(s, t->b, q ? sum(s, q) : t->sum);
    if (q && (barren == t->id || !bird_in_area(s, q->b)))
        q = 0;
    for (int i = 0; i < s->ncand; i++) {
        struct bird_thing *c = cand(s, i);

        if (c != q && worth_a_try(s, c) && !barred(s, c) && (!next || sum(s, c) > sum(s, next)))
            next = c;
    }
    if (next && (!q || (t->there && sum(s, next) > sum(s, q) + VIE_AHEAD))) {
        if (q)
            bars(s, q->b, sum(s, q));
        q = next;
        t->id = name(s, q);
        t->there = 0;
    }
    t->on = q != 0;
    if (!q)
        return 0;
    q->id = q->id ? q->id : t->id;
    t->serial = q->serial;
    t->b = q->b;
    t->sum = sum(s, q);
    return t;
}

static double by_itself(const struct bird *s, struct bird_point own, double errs)
{
    const double fast = far((struct bird_point){ s->panned & 1 ? own.x : 0, s->panned & 2 ? own.y : 0 }, (struct bird_point){ 0, 0 });

    return fast > leaps_of(s, s->pool + s->obj) * WALKS_MS + 2 * errs ? fast : 0;
}

static void drifts(struct bird *s, struct bird_point own, double errs, double ms)
{
    const struct bird_point way = { s->panned & 1 ? own.x : s->flies.x, s->panned & 2 ? own.y : s->flies.y };
    const double fast = square(way.x) + square(way.y / 1.5), new = s->panned ? (1 - ex(-ms / FLIES_MS)) * fast / (fast + 2 * errs * errs + 1e-18) : 0;

    s->flies.x += new * (way.x - s->flies.x);
    s->flies.y += new * (way.y - s->flies.y);
}

double bird_across(struct bird *s, unsigned int ms)
{
    const struct bird_thing *o = held(s);
    const struct bird_camera_way *c = &s->turn;
    struct bird_stand *w = &s->stood;

    if (!o)
        return 0;
    if (c->n && c->ms[c->n - 1] == ms && w->ms != ms && (o->followed || on_its_way(s))) {
        struct bird_stand is = { .at = mid(o->b), .errs = strays(s, o, max2(since(ms, o->known), 0)), .across = w->of == o->serial ? w->across : 0, .ms = ms, .of = o->serial };

        if (w->of == is.of && c->n > 1 && w->ms == c->ms[c->n - 2]) {
            const double gone = since(ms, w->ms), errs = on_its_way(s) ? root(o->vv) : hyp(is.errs, w->errs) / gone;
            const struct bird_point own = on_its_way(s) ? s->way.is.v : (struct bird_point){ (is.at.x - w->at.x) / gone - s->pans.x, (is.at.y - w->at.y) / gone - s->pans.y };

            drifts(s, own, errs, gone);
            is.across = by_itself(s, own, errs);
        }
        *w = is;
    }
    return w->of == o->serial && since(ms, w->ms) <= COVERED_MS ? w->across : 0;
}

int bird_sets_off(const struct bird *s)
{
    const struct bird_thing *o = bird_held(s);

    return o && !(s->stood.of == o->serial && s->stood.across > 0) && by_itself(s, minus(o->v, s->pans), root(o->vv)) > 0;
}

double bird_blur(const struct bird *s) { return s->obj >= 0 ? s->pool[s->obj].blur : 0; }

double bird_lasts(const struct bird *s)
{
    const struct bird_thing *o = bird_held(s);
    double low = 0, high = COVERED_MS;

    for (int i = 0; i < 6 && o; i++) {
        const double ms = (low + high) / 2;

        if (strays(s, o, ms) < SURE_WAY * long_of(o))
            low = ms;
        else
            high = ms;
    }
    return low;
}

const struct bird_thing *bird_held(const struct bird *s) { return s->obj < 0 ? 0 : s->pool + s->obj; }

int bird_in_sight(const struct bird *s) { return s->obj >= 0 && !out_of_sight(s, s->pool + s->obj, COVERED_MS); }

int bird_proven(const struct bird *s) { return s->obj >= 0 && proven(s->pool + s->obj); }

int bird_stays(const struct bird *s)
{
    const struct bird_thing *o;

    if (!bird_proven(s))
        return 0;
    o = s->pool + s->obj;
    return bird_in_sight(s) && o->rate >= SURELY && bird_in_area(s, o->b) && (s->area != BIRD_3D || on_point(s, o->b));
}

int bird_picks(struct bird *s, int held, unsigned int ms)
{
    const int stays = bird_stays(s);
    struct bird_thing *q = 0;

    s->ms = ms;
    for (int i = 0; i < s->ncand && held && !stays; i++) {
        struct bird_thing *c = cand(s, i);

        if (on_point(s, ahead(s, c, ms)) && !out_of_sight(s, c, COVERED_MS) && sum(s, c) >= YES && (!q || sum(s, c) > sum(s, q)))
            q = c;
    }
    if (!q && !stays)
        bird_again(s);
    s->pick = !held ? BIRD_ANY : stays ? BIRD_PICKED : BIRD_OPEN;
    s->sight = s->point;
    s->sighted = 0;
    if (q) {
        lock(s, q);
        show(s);
    }
    return stays;
}

void bird_marked(struct bird *s, unsigned int ms)
{
    const struct bird_hit h = { .b = shifted(MARKED, s->point.x, s->point.y) };
    struct bird_thing *q;

    s->ms = s->taken = ms;
    if (!(q = new_thing(s, &h, 0, 1)))
        return;
    q->plain = 1;
    lock(s, q);
    q->looks = 0;
    moves_on(s, q, square(1. / OWN_PX));
    show(s);
    sweep(s);
}

void bird_known(struct bird *s, struct bird_point at, struct bird_point by, double errs, int head, unsigned int ms)
{
    struct bird_thing *o = held(s);

    s->ms = s->taken = o->seen = o->taken = ms;
    o->has_head = (signed char)head;
    if (!o->plain)
        errs += square(SCATTER * long_of(o)) * SIZE_PACE / (2 - SIZE_PACE);
    if (on_its_way(s) && far(by, (struct bird_point){ 0, 0 }) > OVERRULED * root(s->way.is.xx + errs))
        s->way.of = 0;
    if (on_its_way(s)) {
        const struct bird_point at = plus(on_way(&s->way, &s->turn, ms), by);

        sees_way(&s->way, &s->turn, &(struct bird_seen){ ms, 0, at, errs });
        by = bird_on(s, ms);
        now_so(s, o);
    }
    bird_goes(s, 1, by);
    if (!on_its_way(s))
        moves_on(s, o, errs);
    s->sight = at;
    show(s);
}

void bird_again(struct bird *s)
{
    clear(s, __builtin_offsetof(struct bird, swift));
    s->obj = -1;
    s->tile = 1;
}

void bird_start(struct bird *s, const struct bird_net *net, int area)
{
    const int ids = s->ids, made = s->made;

    clear(s, sizeof *s);
    bird_again(s);
    s->ids = ids;
    s->made = made;
    s->area = area;
    s->frame = (struct bird_box){ 0, 0, 1, 1 };
    s->cell = CELL_PLAIN;
    s->finder.each = s->examiner.each = LOOK_MS;
    for (int i = 0; i < 6; i++) {
        s->keep[0][i] = net->keep[0][i];
        s->keep[1][i] = net->keep[1][i];
        s->first[i] = net->first[i];
    }
    for (int i = 0; i < 4; i++) {
        s->finder_says[i] = net->finder_says[i] / 100.0;
        s->examiner_says[i] = net->examiner_says[i] / 100.0;
    }
}
