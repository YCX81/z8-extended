/* SPDX-License-Identifier: GPL-3.0-only */

static struct bird_box box_of(const struct bird_shown *p)
{
    return bird_hit(0, 0, p->x / 384, p->y / 256, p->w / 384, p->h / 256).b;
}

#define CALM_MS 200.0
enum { TOLD = 30, PLACED = 2 };

static struct bird_point draw(struct bird_shown *q, const struct bird_part *p, int followed, uint32_t ms)
{
    const double e[4] = { p->x - q->x, p->y - q->y, (p->w - q->w) / 2, (p->h - q->h) / 2 }, pace = 1 - ex(-(double)(ms - q->ms) / CALM_MS);
    double way = 1. / (q->saw + 1), one = 0, all = 0;

    for (int i = 0; i < 4; i++) {
        all += q->lean[i] * q->lean[i];
        q->lean[i] = q->on ? q->lean[i] + pace * (e[i] - q->lean[i]) : 0;
        one += e[i] * e[i];
    }
    if (q->apart > 0)
        way = max2(way, min2(root(all) / q->apart, 1));
    if (!followed)
        way = max2(way, min2(hyp(e[0], e[1]) / (max2(q->w, q->h) / 2), 1));
    if (q->on)
        q->apart += max2(pace, 1 / q->saw) * (root(one) - q->apart);
    else {
        way = 1;
        q->open = 0;
    }
    q->x += (followed == PLACED ? 1 : way) * e[0];
    q->y += (followed == PLACED ? 1 : way) * e[1];
    q->w += way * 2 * e[2];
    q->h += way * 2 * e[3];
    q->on = 1;
    q->score = (int)p->score;
    q->in = followed == PLACED || ((1 - way) * mag(e[0]) <= q->w / 2 && (1 - way) * mag(e[1]) <= q->h / 2);
    q->ms = ms;
    q->saw++;
    q->not += q->open;
    q->open = 0;
    if (q->saw + q->not > TOLD) {
        q->saw /= 2;
        q->not /= 2;
    }
    return followed == PLACED ? (struct bird_point){ e[0], e[1] } : (struct bird_point){ way * e[0], way * e[1] };
}

static int gone(struct bird_shown *q, uint32_t ms)
{
    q->open++;
    return 10 * ex(q->open * ln((q->not + 1) / (q->saw + q->not + 2))) < (ms - q->ms) / TURNS_MS;
}

static int decides(const struct bird_work *t) { return t->shown[t->side].on ? t->side : t->shown[BIRD_HEAD].on ? BIRD_HEAD : BIRD_BODY; }

static void sure(struct bird_work *t, int followed, uint32_t ms)
{
    const struct bird_shown *q = t->shown + imin(decides(t), BIRD_HEAD);

    if (q->in && (q->ms == ms || (followed && !q->open)))
        t->sure = ms;
}

static void steady(struct bird_work *t, const struct bird *s, const struct bird_part *p, int followed, struct bird_point way, uint32_t ms)
{
    struct bird_shown *q = t->shown;

    if (s->main != t->shown_of)
        clear(q, sizeof t->shown);
    t->shown_of = s->main;
    for (int i = 0; i < BIRD_PARTS; i++) {
        q[i].x += way.x * 384;
        q[i].y += way.y * 256;
    }
    if (!s->main)
        return;
    if (!p && !q->on)
        p = s->part;
    if (p) {
        const int was = q->on, eye = p[BIRD_EYE_L].on ? BIRD_EYE_L : p[BIRD_EYE_R].on ? BIRD_EYE_R : 0;
        const struct bird_thing *o = s->pool + s->obj;
        const struct bird_point on = draw(q, p, followed, ms);

        if (eye && eye != t->side) {
            q[eye] = q[t->side];
            q[t->side].on = 0;
            t->side = eye;
        }
        for (int i = BIRD_HEAD; i < BIRD_PARTS && was && !followed; i++) {
            q[i].x += on.x;
            q[i].y += on.y;
        }
        if (o->turned == s->ms)
            q[BIRD_HEAD].on = q[t->side].on = 0;
        if (p[BIRD_HEAD].on) {
            const int had = q[BIRD_HEAD].on;
            const struct bird_point by = draw(q + BIRD_HEAD, p + BIRD_HEAD, followed, ms);

            if (had && !eye && followed == PLACED) {
                q[t->side].x += by.x;
                q[t->side].y += by.y;
            }
            if (eye)
                draw(q + eye, p + eye, followed, ms);
            else if (q[t->side].on) {
                q[t->side].open++;
                q[t->side].on = o->eye_on && has(box_of(q + BIRD_HEAD), mid(box_of(q + t->side)), 0);
            }
        } else if (q[BIRD_HEAD].on)
            q[BIRD_HEAD].on = !gone(q + BIRD_HEAD, ms) || ms - q[BIRD_HEAD].ms <= COVERED_MS;
    }
    q[BIRD_HEAD].on &= mag(q[BIRD_HEAD].x - q->x) <= .5 * (q->w + q[BIRD_HEAD].w) && mag(q[BIRD_HEAD].y - q->y) <= .5 * (q->h + q[BIRD_HEAD].h);
    for (int i = BIRD_EYE_R; i < BIRD_PARTS; i++)
        q[i].on &= q[BIRD_HEAD].on && has(box_of(q + BIRD_HEAD), mid(box_of(q + i)), 0);
}

static void remember(struct bird_target *q, const struct bird_work *t, struct bird_point speed)
{
    q->speed = speed;
    for (int i = 0; i < BIRD_PAST; i++)
        q->past[i] = since(&t->path, q->ms - (uint32_t)(i + 1) * BIRD_PAST_MS, speed);
}

static void tell_parts(struct bird_target *q, const struct bird_shown *p)
{
    for (int i = 0; i < BIRD_PARTS; i++) {
        q->part[i].on = p[i].on;
        q->part[i].score = p[i].score;
        q->part[i].x = (int16_t)(p[i].x + .5);
        q->part[i].y = (int16_t)(p[i].y + .5);
        q->part[i].w = (int16_t)max2(p[i].w + .5, 1);
        q->part[i].h = (int16_t)max2(p[i].h + .5, 1);
    }
}

static const struct bird_try *tries(struct bird_memory *m)
{
    const volatile struct bird_from_lens *q = &m->from_lens;
    const int says = q->run == m->work.run;

    return says && q->rest ? 0 : bird_trial(&m->rules, says ? q->there : 0, says ? q->barren : 0);
}

static int in_picture(struct bird_box b) { return b.x1 > 0 && b.x0 < 1 && b.y1 > 0 && b.y0 < 1; }

static void tell(struct bird_memory *m, int k, int followed, uint32_t ms)
{
    struct bird_work *t = &m->work;
    struct bird *s = &m->rules;
    const struct bird_shown *p = t->shown;
    const struct bird_box point = { s->point.x, s->point.y, s->point.x, s->point.y };
    const struct bird_try *tried;
    struct bird_target q = { .run = t->run, .beat = bird_ms(), .area = t->area, .frame = t->frame, .k = k, .ms = ms };

    if (s->main && bird_in_area(s, box_of(p + (p[BIRD_HEAD].on && !bird_in_area(s, box_of(p + BIRD_BODY)) ? BIRD_HEAD : BIRD_BODY)))) {
        q.kind = BIRD_HELD;
        q.id = s->main;
        q.shown = bird_in_sight(s) && in_picture(box_of(p + BIRD_BODY)) ? s->main : 0;
        q.marked = bird_pointed(s) ? s->sighted ? MARK_SEEN : MARK_LOST : 0;
        q.blur = q.marked ? 0 : (int32_t)(1000 * bird_blur(s));
        q.body = box_of(p + BIRD_BODY);
        q.by = imin(decides(t), BIRD_EYE_R);
        q.aim = box_of(p + decides(t));
        sure(t, followed, ms);
        q.sure = t->sure;
        q.till = t->sure + (uint32_t)bird_lasts(s);
        q.told = q.marked ? bird_held(s)->seen : bird_held(s)->told;
        q.clear = q.marked ? bird_held(s)->seen : bird_held(s)->clear;
        q.picked = s->pick == BIRD_PICKED;
        q.looked = q.marked ? 0 : bird_held(s)->looked;
        q.disk = bird_held(s)->disk;
        remember(&q, t, bird_speed(s));
        q.across = bird_across(s, ms);
        t->moved = q.across > 0 ? ms : t->moved;
        q.fast = s->area == BIRD_3D ? ms - t->moved < COVERED_MS : s->fast;
        if (q.shown)
            tell_parts(&q, p);
    } else if (t->area != AREA_SINGLE && t->area && !s->main && s->held && s->area != BIRD_3D && (tried = tries(m))) {
        q.kind = BIRD_TRIED;
        q.id = tried->id;
        q.body = q.aim = tried->b;
    } else if (t->area == AREA_SINGLE || t->area == AREA_DYNAMIC || s->pick) {
        q.body = q.aim = point;
        q.point = t->area != AREA_DYNAMIC;
    }
    bird_put(&m->target, &q, sizeof q);
}
