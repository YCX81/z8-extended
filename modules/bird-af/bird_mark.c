/* SPDX-License-Identifier: GPL-3.0-only */

#define POINT ((double)PATCH / OWN_PX)
#define TILE (2.5 * PATCH)
#define TILES 3
#define BOTH_SAY 3
#define AT_REST 2
#define CLEARER 2
#define SETTLES .3
enum { MARK_FIRST, MARK_LEARNT, MARK_NEXT };
enum { OFF_THE_BIRD = 1, OFF_THE_SCENE };

struct known { struct bird_point at, was; double errs; int fits, sure, head, pointed; };

static int inside(const struct bird *s, struct bird_point p) { return p.x > s->frame.x0 && p.x < s->frame.x1 && p.y > s->frame.y0 && p.y < s->frame.y1; }

static struct bird_point mark_at(const struct bird_memory *m, const struct bird_mark *k, uint32_t ms)
{
    const struct bird_point on = bird_centre(&m->rules, ms);

    return (struct bird_point){ clip(on.x + k->at.x, m->rules.frame.x0, m->rules.frame.x1), clip(on.y + k->at.y, m->rules.frame.y0, m->rules.frame.y1) };
}

static int next_to(const struct bird *s, struct bird_mark *k, struct bird_point at, double reach, struct bird_point *to)
{
    const double x = TILE * k->pitch / k->crop.w, y = TILE * k->pitch / k->crop.h;
    int i = 0, j = 0, on = 1, up = 0, legs = 0, left = 1;

    for (int turn = 1; ; turn++) {
        i += on;
        j += up;
        if (!--left) {
            const int was = on;

            on = -up;
            up = was;
            left = 1 + ++legs / 2;
        }
        if (imax(__builtin_abs(i), __builtin_abs(j)) * x > min2(reach, 1)) {
            k->turn = 0;
            return 0;
        }
        *to = (struct bird_point){ at.x + i * x, at.y + j * y };
        if (turn > k->turn && inside(s, *to)) {
            k->turn = turn;
            return 1;
        }
    }
}

static int mark_seen(struct bird_memory *m, const struct view *v, struct bird_point at)
{
    struct bird_mark *k = &bird_pics(m)->mark;

    const uint64_t since = bird_ticks();

    k->crop.ms = 0;
    if (!v->w || !counted(&m->work.copying, since, bird_take(&v->tap, &k->crop, k->grey, at, k->pitch, &k->colour)))
        return 0;
    k->crop.ms = v->ms;
    return 1;
}

static void marks(struct bird_mark *k, int which, struct bird_point at, int head)
{
    struct bird_sample *p = k->look + which;

    p->ms = k->crop.ms;
    p->at = at;
    p->on = bird_crop_cut(&p->piece, &k->crop, k->grey, at) && bird_piece_detail(&p->piece) > DETAIL * PATCH * PATCH;
    k->head[which] = head;
}

static struct witness known_as(struct bird_memory *m, int which, struct bird_point to, double reach)
{
    struct bird_mark *k = &bird_pics(m)->mark;
    struct witness w = { to, 0, 0, 0, 0 };
    const uint64_t since = bird_ticks();
    double holds = 0;

    if (!k->look[which].on)
        return w;
    w.unlike = bird_crop_find(&bird_pics(m)->patch, &k->look[which].piece, &k->crop, k->grey, to, reach, &w.at, &holds);
    (void)counted(&m->work.finding, since, 0);
    errs_by(&w, 0, holds, reach, &k->crop);
    return w;
}

static void points(struct bird_memory *m, struct view *v)
{
    struct bird_mark *k = &bird_pics(m)->mark;
    struct bird_piece at_point;

    if (m->rules.pick != BIRD_OPEN || !v->w)
        return;
    k->pitch = pitch_of(0, POINT, v->tap.field.w);
    if (bird_take(&v->tap, &k->crop, k->grey, m->rules.point, k->pitch, 0) && bird_crop_cut(&at_point, &k->crop, k->grey, m->rules.point)
        && bird_piece_detail(&at_point) > DETAIL * PATCH * PATCH)
        bird_marked(&m->rules, v->ms);
}

static struct witness resembles(struct bird_memory *m, struct bird_point to, double reach, int *both)
{
    const struct witness none = { to, 0, 0, 0, 0 }, one = bird_pics(m)->mark.off ? none : known_as(m, MARK_FIRST, to, reach), other = known_as(m, MARK_LEARNT, to, reach);

    *both = one.unlike > 0 && other.unlike > 0 && far(one.at, other.at) < SURE_REACH * __builtin_sqrt(one.errs + other.errs);
    return together(one, other);
}

static void waits_for_it(struct bird_memory *m, const struct view *v, int turned)
{
    struct bird *s = &m->rules;
    struct bird_mark *k = &bird_pics(m)->mark;
    struct witness w;

    k->off = k->off == OFF_THE_BIRD && turned && inside(&m->rules, k->left) ? OFF_THE_BIRD : OFF_THE_SCENE;
    if (k->off == OFF_THE_SCENE || !mark_seen(m, v, k->left))
        return;
    w = known_as(m, MARK_FIRST, k->left, AT_REST * (double)k->pitch / k->crop.w);
    s->claims = w.unlike > 0 && w.unlike < MOSTLY;
    s->claim = w.at;
}

static struct known recognises(struct bird_memory *m, const struct view *v, int looks)
{
    struct bird *s = &m->rules;
    struct bird_mark *k = &bird_pics(m)->mark;
    const int same = s->pick == BIRD_PICKED && k->of == bird_held(s)->serial;
    const double reach = SURE_REACH * bird_strays(s, v->ms);
    struct known is = { .was = same ? mark_at(m, k, v->ms) : s->point, .pointed = bird_pointed(s) };
    struct bird_point to = is.was;
    int both, turned;

    s->claims = 0;
    if (!looks || !same) {
        s->sighted &= same;
        return is;
    }
    turned = bird_turned(s, k->looked, v->ms, &k->left);
    k->stands &= bird_turned(s, k->looked, v->ms, &k->root);
    k->looked = v->ms;
    if (k->off)
        waits_for_it(m, v, turned);
    if (k->off && !k->look[MARK_LEARNT].on) {
        s->sighted = 0;
        return is;
    }
    if (k->stands && inside(s, k->root) && mark_seen(m, v, k->root)) {
        const struct witness here = resembles(m, k->root, AT_REST * (double)k->pitch / k->crop.w, &both);

        k->stands = here.unlike > 0 && here.unlike < MOSTLY;
        if (k->stands) {
            const struct witness there = resembles(m, k->root, reach, &both);

            k->stands = !(there.unlike > 0 && there.unlike * CLEARER < here.unlike);
        }
        if (k->stands) {
            k->root.x += SETTLES * (here.at.x - k->root.x);
            k->root.y += SETTLES * (here.at.y - k->root.y);
            is.sure = is.fits = 1;
            is.at = k->root;
            is.errs = square((double)k->pitch / k->crop.w);
            is.head = k->head[MARK_FIRST];
        }
    }
    for (int i = 0; i < TILES && !is.fits && (!i || next_to(s, k, is.was, reach, &to)) && mark_seen(m, v, to); i++) {
        const struct witness best = resembles(m, to, reach, &both);

        is.sure = best.unlike > 0 && best.unlike < MOSTLY && (!i || both || !k->look[MARK_LEARNT].on);
        is.fits = is.sure || (!i && both && best.unlike < BOTH_SAY);
        is.at = best.at;
        is.errs = best.errs;
        is.head = k->head[MARK_FIRST];
        k->stands = is.fits && far(is.at, k->root) <= SURE_REACH * best.fine;
        k->root = is.fits ? is.at : k->root;
    }
    k->turn = is.fits ? 0 : k->turn;
    s->sighted = is.fits;
    if (is.fits) {
        const struct bird_point on = bird_centre(s, v->ms);

        is.was = is.at;
        k->known = v->ms;
        bird_known(s, is.at, (struct bird_point){ is.at.x - on.x - k->at.x, is.at.y - on.y - k->at.y }, is.errs, is.head, v->ms);
        if (is.pointed && k->stands)
            bird_pics(m)->chain.on = 0;
        else
            runs_again(m, v->ms);
    }
    return is;
}

static int cut_anew(struct bird_memory *m, const struct view *v, struct bird_point at, double wide, int head)
{
    const struct bird *s = &m->rules;
    const struct bird_thing *o = bird_held(s);
    struct bird_mark *k = &bird_pics(m)->mark;
    const struct bird_point on = bird_centre(s, v->ms);

    k->pitch = pitch_of(0, wide, v->tap.field.w);
    k->at = (struct bird_point){ at.x - on.x, at.y - on.y };
    k->of = k->off = k->look[MARK_FIRST].on = k->look[MARK_LEARNT].on = k->look[MARK_NEXT].on = 0;
    if (!mark_seen(m, v, at))
        return 0;
    k->of = o->serial;
    k->part = bird_pointed(s) ? -1 : grips(s);
    k->size = wide;
    k->fine = k->pitch;
    k->known = k->looked = k->look[MARK_LEARNT].ms = v->ms;
    k->root = at;
    k->stands = 1;
    marks(k, MARK_FIRST, at, head);
    return 1;
}

static void grows(struct bird_mark *k, const struct bird *s, double size)
{
    const int part = grips(s);
    const double grown = part == k->part ? size / k->size : 1;

    if (part == k->part && grown > PITCH_LESS && grown < PITCH_MORE)
        return;
    k->part = part;
    k->size = size;
    if (grown == 1)
        return;
    k->fine = clip(k->fine * grown, 1, THINNEST);
    k->pitch = (int)(k->fine + .5);
    k->look[MARK_NEXT].on = 0;
}

static void returns(struct bird_memory *m, const struct view *v)
{
    const struct bird_box b = bird_held(&m->rules)->b;
    struct bird_mark *k = &bird_pics(m)->mark;
    const struct bird_point at = mark_at(m, k, v->ms);
    struct witness w;

    if (!mark_seen(m, v, at))
        return;
    w = known_as(m, MARK_FIRST, at, max2(b.x1 - b.x0, (b.y1 - b.y0) / 1.5) / 2);
    if (w.unlike > 0 && w.unlike < MOSTLY && has(b, w.at, 0))
        k->off = 0;
}

static void learns_anew(struct bird_memory *m, const struct view *v, uint32_t then)
{
    const struct bird *s = &m->rules;
    struct bird_mark *k = &bird_pics(m)->mark;
    struct bird_sample *p = k->look + MARK_NEXT;
    struct bird_point at, on;
    double size;

    if (p->on && (int32_t)(then - p->ms) >= 0) {
        at = gripped(s, p->ms, &size);
        on = bird_centre(s, p->ms);
        if (bird_on_course(s) && far(at, p->at) < .5 * PATCH * k->pitch / k->crop.w) {
            k->look[MARK_LEARNT] = *p;
            k->head[MARK_LEARNT] = k->head[MARK_NEXT];
            k->at = (struct bird_point){ p->at.x - on.x, p->at.y - on.y };
            k->known = v->ms;
        }
        p->on = 0;
    } else if (!p->on || v->ms - p->ms >= COVERED_MS) {
        at = gripped(s, v->ms, &size);
        p->on = 0;
        if (mark_seen(m, v, at))
            marks(k, MARK_NEXT, at, s->part[BIRD_HEAD].on);
    }
}

static void remembers(struct bird_memory *m, struct view *v, const struct known *is, int told, uint32_t then)
{
    struct bird *s = &m->rules;
    const struct bird_thing *o = bird_held(s);
    struct bird_mark *k = &bird_pics(m)->mark;
    struct bird_point on, at;
    double wide;

    if (s->pick != BIRD_PICKED || !v->w)
        return;
    on = bird_centre(s, v->ms);
    if (k->of != o->serial) {
        at = gripped(s, v->ms, &wide);
        if (!cut_anew(m, v, at, wide, s->part[BIRD_HEAD].on) || !bird_colours(&k->colour, &k->crop, k->grey, at))
            return;
        marks(k, MARK_FIRST, at, s->part[BIRD_HEAD].on);
        bird_pics(m)->crops.many = 0;
        runs_on(m, v);
        runs_again(m, v->ms);
        return;
    }
    if (is->pointed) {
        k->at = (struct bird_point){ is->was.x - on.x, is->was.y - on.y };
        if (is->fits && is->sure && v->ms - k->look[MARK_LEARNT].ms >= COVERED_MS)
            marks(k, MARK_LEARNT, is->at, is->head);
        return;
    }
    if (k->off && s->claims && told && has(o->b, s->claim, .15)) {
        k->off = k->look[MARK_LEARNT].on = k->look[MARK_NEXT].on = 0;
        k->at = (struct bird_point){ s->claim.x - on.x, s->claim.y - on.y };
        k->known = k->look[MARK_LEARNT].ms = v->ms;
        return;
    }
    if (is->fits && !s->sighted) {
        k->off = OFF_THE_BIRD;
        k->left = is->at;
        k->stands = k->look[MARK_LEARNT].on = k->look[MARK_NEXT].on = 0;
        k->known = v->ms - (uint32_t)COVERED_MS;
        return;
    }
    if (!told)
        return;
    (void)gripped(s, v->ms, &wide);
    grows(k, s, wide);
    if (k->off)
        returns(m, v);
    if (!is->fits) {
        if (bird_proven(s) && v->ms - k->known >= COVERED_MS)
            learns_anew(m, v, then);
        return;
    }
    k->look[MARK_NEXT].on = 0;
    k->at.x += SIZE_PACE * (is->at.x - on.x - k->at.x);
    k->at.y += SIZE_PACE * (is->at.y - on.y - k->at.y);
    if (is->sure && has(o->b, is->at, 0) && v->ms - k->look[MARK_LEARNT].ms >= COVERED_MS && mark_seen(m, v, is->at))
        marks(k, MARK_LEARNT, is->at, is->head);
}
