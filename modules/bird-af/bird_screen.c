/* SPDX-License-Identifier: GPL-3.0-only */

#include "z8_bird_af.h"
#include "bird_link.h"

struct entry { uint32_t picture; uint8_t on, fresh, chosen, none; int32_t state, part; int16_t x, y, w, h; };
_Static_assert(sizeof(struct entry) == 0x18u, "entry of the screen message of C 3.11");
enum { MESSAGE_TIME = 0x08, MESSAGE_CHOSEN = 0x10, PART_CATEGORY = 0x2B0, FOUND = 1, PICTURE_TIME = 0x30, FRAME_AT = 0xC8 };

static uint32_t seen_at(uintptr_t time) { return (uint32_t)(wide(time) / 1000u) + bird_anchor()->behind; }

void z8_bird_af_pictured(uintptr_t picture, uint32_t ms) { bird_anchor()->behind = ms - (uint32_t)(wide(picture + PICTURE_TIME) / 1000u); }

static int target_of_now(struct bird_target *t)
{
    const struct bird_memory *m = bird_mem();

    return m && bird_runs(m) && bird_get(t, &m->target, sizeof *t) && bird_of_now(m, t);
}

static int shows(struct entry *e, const struct bird_target *t, uint32_t ms)
{
    static const struct { int32_t part, category; } names[BIRD_PARTS] = { { 4, 7 }, { 3, 6 }, { 1, 10 }, { 2, 11 } };
    struct bird_pixel at;
    int i = BIRD_PARTS;

    if (t->kind != BIRD_HELD || !t->shown)
        return 0;
    while (i-- && !t->part[i].on) { }
    if (i < 0)
        return 0;
    at = bird_was_at(t, i, ms);
    e->on = e->fresh = e->chosen = 1;
    e->state = FOUND;
    e->part = names[i].part;
    e->x = (int16_t)bird_inside(at.x - bird_left(t->frame), t->frame.w);
    e->y = (int16_t)bird_inside(at.y - bird_top(t->frame), t->frame.h);
    e->w = t->part[i].w;
    e->h = t->part[i].h;
    if (i != BIRD_BODY)
        e->w = e->h = e->w < e->h ? e->w : e->h;
    (void)STOCK(SCREEN_SIZE, (uintptr_t)e, (uintptr_t)&names[i].category - PART_CATEGORY, (uintptr_t)&e->w);
    (void)STOCK(SCREEN_INSIDE, (uintptr_t)e);
    return 1;
}

static int photo_of(uintptr_t view, int x, int y, int16_t at[2], int16_t most[2])
{
    const int16_t spot[4] = { (int16_t)x, (int16_t)y, 0, 0 };
    int16_t size[2];

    return STOCK(SCREEN_TO_PHOTO, (uintptr_t)spot, view, (uintptr_t)at, (uintptr_t)size, (uintptr_t)most) & 1u;
}

uint64_t z8_bird_draws(uintptr_t view, uintptr_t message)
{
    struct entry *e = (struct entry *)(message + MESSAGE_CHOSEN);
    struct bird_target t;
    int16_t a[2], b[2], most[2];

    if (target_of_now(&t)) {
        const struct bird_frame f = t.frame;

        if (photo_of(view, f.w / 4, f.h / 4, a, most) && photo_of(view, f.w / 4 + f.w / 2, f.h / 4 + f.h / 2, b, most))
            bird_put((void *)(uintptr_t)&bird_anchor()->scale, &(struct bird_scale){ 0, f, a[0], a[1], b[0] - a[0], b[1] - a[1], most[0], most[1] }, sizeof(struct bird_scale));
        *e = (struct entry){ .picture = e->picture };
        if (!shows(e, &t, seen_at(message + MESSAGE_TIME)))
            e[1].on = e[2].on = 0;
    }
    return STOCK(SCREEN_DRAWS, view, message);
}

static int of_photo(struct bird_corners *to, uint32_t ms)
{
    struct entry e = { .on = 0 };
    struct bird_target t;
    struct bird_scale s;
    int32_t x, y, w, h, of_w, of_h;

    if (!bird_get(&s, (const void *)(uintptr_t)&bird_anchor()->scale, sizeof s) || !target_of_now(&t) || !bird_same_frame(s.frame, t.frame)
        || (int32_t)(t.ms - ms) > BIRD_PAST * BIRD_PAST_MS || !shows(&e, &t, ms))
        return 0;
    of_w = s.frame.w / 2;
    of_h = s.frame.h / 2;
    x = s.x + (e.x - s.frame.w / 4) * s.w / of_w;
    y = s.y + (e.y - s.frame.h / 4) * s.h / of_h;
    w = e.w * s.w / of_w / 2;
    h = e.h * s.h / of_h / 2;
    *to = (struct bird_corners){ (uint16_t)bird_inside(x - w, s.most_x), (uint16_t)bird_inside(y - h, s.most_y), (uint16_t)bird_inside(x + w, s.most_x), (uint16_t)bird_inside(y + h, s.most_y) };
    return 1;
}

uint64_t z8_bird_photo_frame(uintptr_t time)
{
    const uint64_t stock = STOCK(FRAME_OF_TIME, time);
    struct bird_corners *const ours = (struct bird_corners *)(uintptr_t)&bird_anchor()->photo_frame;

    return time && of_photo(ours, seen_at(time)) ? (uintptr_t)ours - FRAME_AT : stock;
}
