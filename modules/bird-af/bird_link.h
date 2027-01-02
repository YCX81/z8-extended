/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef BIRD_LINK_H
#define BIRD_LINK_H

#include <stddef.h>
#include <stdint.h>

#include "bird_camera.h"
#include "bird_engine.h"
#include "bird_picture.h"
#include "rules/bird.h"
#include "z8_bird_af.h"
#include "z8_subject_af.h"
#include "z8_faceprio_abi.h"
#include "z8_nf_shared.h"

#define BIRD_SUBJECT 5u
#define BIRD_HITS 16
#define BIRD_NONE_MS 500u
enum { AREA_SINGLE = 1, AREA_DYNAMIC = 2, AREA_WIDE_S = 3, AREA_WIDE_L = 4, AREA_3D = 5, AREA_AUTO = 6, AREA_TRACKING = 11, AREA_C1 = 12, AREA_C2 = 13 };

enum { FRAME_LEAST = 64 };

static inline int bird_left(struct bird_frame f) { return (FIELD_W - f.w) / 2; }
static inline int bird_top(struct bird_frame f) { return (FIELD_H - f.h) / 2; }
static inline int bird_frame_fits(struct bird_frame f) { return f.w >= FRAME_LEAST && f.w <= FIELD_W && f.h >= FRAME_LEAST && f.h <= FIELD_H; }
static inline int bird_same_frame(struct bird_frame a, struct bird_frame b) { return a.w == b.w && a.h == b.h; }

struct bird_look_hit { int32_t cls, score, x, y, w, h; };

struct bird_looks {
    uint32_t seq, number, held, n;
    uint32_t picture, result;
    struct bird_frame frame;
    int64_t x, y, scale;
    struct bird_look_hit hit[BIRD_HITS];
};

struct bird_asked { _Alignas(8) uint32_t seq; int32_t area, x, y, w, h; struct bird_frame frame; };

struct bird_wanted { _Alignas(8) uint32_t seq; int32_t x, y, scale; };

enum { BIRD_FREE, BIRD_HELD, BIRD_TRIED };
enum { BIRD_PAST = 4, BIRD_PAST_MS = 16 };
enum { MARK_SEEN = 1, MARK_LOST };
struct bird_target {
    uint32_t seq, run, beat, area;
    struct bird_frame frame;
    int32_t kind, id, k;
    uint32_t ms, shown;
    int32_t blur, by;
    uint32_t till;
    struct bird_box body, aim;
    struct { int32_t on, score; int16_t x, y, w, h; } part[BIRD_PARTS];
    struct bird_point past[BIRD_PAST], speed;
    double across;
    uint32_t sure, told, clear, looked;
    double disk;
    int32_t fast, picked, point, marked;
};

struct bird_from_lens { uint32_t run, rest, spent; int32_t there, barren; double swift, leaps, waits; struct bird_point cell; };

struct bird_answers { int32_t asked, read, from, way, last, still, n; double takes; };

enum { LIMIT_OF_FAR, LIMIT_OF_NEAR, BIRD_LIMITS };
struct bird_limit { double metres, off; int32_t at, crossed; };

struct bird_lens {
    struct bird_target target;
    uint32_t run;
    int32_t t, had, came, known, there, lost, of, kept;
    double z, v;
    double um;
    int32_t steps, focal, range, based, turned, pause, unread;
    int32_t blind, focused, ours, read, stock;
    int32_t leads, goal, exact;
    struct bird_answers answers;
    struct bird_sharp sharp;
    double at, within, whole, met_at;
    int32_t fresh, followed;
    double metres;
    int32_t metres_at;
    struct bird_limit limit[BIRD_LIMITS];
    int32_t yields, rested;
    double rests_at;
};

struct bird_cut { int32_t on; uint32_t ms, was; struct bird_point at, gone; struct bird_piece piece; };
struct bird_sample { int32_t on; uint32_t ms; struct bird_point at; double errs; struct bird_piece piece; };
struct bird_chain { int32_t on, first, last; uint32_t ms, was; struct bird_point from, at; double errs, fine; struct bird_sample of[3]; };

enum { BIRD_PATH = 32 };
struct bird_path { int32_t of, n; uint32_t seq[BIRD_PATH], ms[BIRD_PATH]; struct bird_point at[BIRD_PATH]; };

struct bird_shown {
    double x, y, w, h;
    int32_t on, score;
    int32_t in;
    uint32_t ms;
    int32_t open;
    double saw, not;
    double lean[4], apart;
};

enum { NEW_PRESS = 200 };
enum { EXAM_FREE, EXAM_ASKED, EXAM_DONE };
struct bird_exam {
    uint32_t state;
    int32_t task;
    uint32_t picture, count;
    int32_t x, y, w, h, n;
    struct bird_engine engine;
    struct bird_hit hit[BIRD_HITS];
};

enum { BIRD_PLANES = 2 };
struct bird_work {
    uint32_t on, epoch, run, area, number, used;
    struct bird_frame frame;
    uint32_t seq, done, took_last, scene;
    uint32_t kept[BIRD_PLANES], took[BIRD_PLANES];
    struct bird_area extent[BIRD_PLANES];
    int32_t planes, newest;
    int32_t k, due;
    double each;
    struct bird_path path;
    struct bird_shown shown[BIRD_PARTS];
    int32_t shown_of, side;
    uint32_t sure, moved;
    struct bird_net net;
    uint32_t pressed;
    uint64_t copying, finding;
};

enum { BIRD_PERF_MAGIC = 0x50465242, BIRD_PERF_VERSION = 3 };
struct bird_count { uint32_t n, last, max; uint64_t sum; };
struct bird_perf { uint32_t magic, version, freq, catch_ups; struct bird_count turn, took, found, rules; uint32_t line_of_read[4]; struct bird_count read; };
_Static_assert(sizeof(struct bird_perf) == 152u && offsetof(struct bird_perf, turn) == 0x10u && offsetof(struct bird_perf, took) == 0x28u && offsetof(struct bird_perf, found) == 0x40u && offsetof(struct bird_perf, rules) == 0x58u && offsetof(struct bird_perf, read) == 0x80u, "the places where z8_nf_probe.py reads");

struct bird_memory {
    struct bird_perf perf;
    struct bird_looks looks;
    struct bird_asked asked;
    struct bird_wanted wanted;
    struct bird_target target;
    struct bird_lens lens;
    struct bird_from_lens from_lens;
    uint32_t changed;
    struct bird_work work;
    struct bird rules;
    struct bird_focus focus;
    struct bird_search search;
    struct bird_exam exam;
};
enum { BIRD_CROPS = 8 };
struct bird_crops { int32_t on, n, many; struct bird_crop of[BIRD_CROPS]; };
struct bird_mark { int32_t of, pitch, turn, stands, head[3], part, off; uint32_t known, looked; double size, fine; struct bird_point at, root, left; struct bird_crop crop; struct bird_sample look[3]; struct bird_colour colour; uint8_t grey[CROP * CROP]; };
struct bird_pictures { struct bird_patch patch; struct bird_mark mark; struct bird_crops crops; struct bird_cut part; struct bird_chain chain; struct bird_scene scene[2]; uint32_t scenes, rests; unsigned char rest[PATCH * PATCH]; };

#define BIRD_ANCHOR_VA     UINT64_C(0x0A1171D380)
#define BIRD_ANCHOR_MAGIC  UINT32_C(0x31464142)

struct bird_pressed { uint32_t down, taken; };
struct bird_corners { uint16_t x0, y0, x1, y1; };
struct bird_scale { _Alignas(8) uint32_t seq; struct bird_frame frame; int32_t x, y, w, h, most_x, most_y; };
enum { WAITING_PARTS = 4 };
struct bird_waiting { uint32_t count, since, turned, rows, buffer, given; uint64_t part[WAITING_PARTS]; };
enum { BIRD_EDGES = 128 };
struct bird_shutter { uint32_t waits, moves, in, out; uint8_t edge[BIRD_EDGES]; };
enum { BIRDS_LEAD = 1 };
struct bird_anchor {
    uint32_t magic;
    uint32_t off_flag;
    uint64_t mem_ptr;
    uint32_t areas;
    uint32_t limits, near, far;
    uint32_t vr, vr_next, vr_since;
    uint32_t exposed_at;
    struct bird_pressed body, lens;
    uint8_t key[Z8_BIRD_BUTTONS];
    struct z8_bird_options options;
    uint32_t behind;
    uint32_t c120_asked;
    uint32_t turned, sign, sign_at;
    struct bird_corners photo_frame;
    struct bird_scale scale;
    struct bird_waiting waiting;
    struct bird_shutter shutter;
};
_Static_assert(sizeof(struct bird_anchor) == 424u, "bird_anchor must be 424 B");
_Static_assert(offsetof(struct bird_anchor, areas) == 16u, "bird_areas.S reads it");
_Static_assert(BIRD_ANCHOR_VA >= Z8_NF_C2_VIDEO_STATE_VA + 64u, "bird_anchor overlaps C2V1");
_Static_assert(BIRD_ANCHOR_VA + sizeof(struct bird_anchor) <= Z8_NF_CV_THRESH_STATE_VA, "bird_anchor overlaps CVT1");

#define BIRD_ALIGN64(n)       (((size_t)(n) + 63u) & ~(size_t)63u)
#define BIRD_HEAP_PLANE_OFF   ((size_t)0u)
#define BIRD_HEAP_PLANE_SIZE  BIRD_ALIGN64((size_t)BIRD_OWN_W * (size_t)BIRD_OWN_H)
#define BIRD_HEAP_MEM_OFF     (BIRD_HEAP_PLANE_OFF + BIRD_HEAP_PLANE_SIZE)
#define BIRD_HEAP_MEM_SIZE    BIRD_ALIGN64(sizeof(struct bird_memory))
#define BIRD_HEAP_PIC_OFF     (BIRD_HEAP_MEM_OFF + BIRD_HEAP_MEM_SIZE)
#define BIRD_HEAP_PIC_SIZE    BIRD_ALIGN64(sizeof(struct bird_pictures))
#define BIRD_HEAP_STACK_OFF   (BIRD_HEAP_PIC_OFF + BIRD_HEAP_PIC_SIZE)
#define BIRD_HEAP_STACK_SIZE  ((size_t)32768u)
#define BIRD_HEAP_OLDER_OFF   (BIRD_HEAP_STACK_OFF + BIRD_HEAP_STACK_SIZE)
#define BIRD_HEAP_TOTAL_BYTES ((uint32_t)(BIRD_HEAP_OLDER_OFF + BIRD_HEAP_PLANE_SIZE))

_Static_assert(sizeof(struct bird_looks) % 4u == 0u, "bird_looks size");
_Static_assert(sizeof(struct bird_asked) % 4u == 0u, "bird_asked size");
_Static_assert(sizeof(struct bird_wanted) % 4u == 0u, "bird_wanted size");
_Static_assert(sizeof(struct bird_target) % 4u == 0u, "bird_target size");

#ifdef Z8_BIRD_AF_HOST_TEST
extern struct bird_anchor z8_bird_host_anchor;
extern struct bird_memory z8_bird_host_memory;
extern struct bird_pictures z8_bird_host_pictures;
extern uint32_t z8_bird_host_ms, z8_bird_host_photo_area;

static inline volatile struct bird_anchor *bird_anchor(void) { return &z8_bird_host_anchor; }
static inline uint32_t bird_ms(void) { return z8_bird_host_ms; }
static inline uint32_t bird_photo_area(void) { return z8_bird_host_photo_area; }
static inline int bird_is_subject(void) { return 1; }
static inline uint64_t bird_ticks(void) { return (uint64_t)z8_bird_host_ms * 24000u; }
static inline uint32_t bird_hz(void) { return 24000000u; }
#else
static inline volatile struct bird_anchor *bird_anchor(void) { return (volatile struct bird_anchor *)(uintptr_t)BIRD_ANCHOR_VA; }
static inline uint32_t bird_photo_area(void) { return *(const volatile uint32_t *)(uintptr_t)Z8_DRAM_PHOTO_AF_AREA_NOW_VA; }

static inline int bird_is_subject(void)
{
    return !*(const volatile uint32_t *)Z8_NF_STANDBY_QUIESCE_VA && !*(const volatile uint32_t *)Z8_DRAM_PHOTO_VIDEO_SW_VA
        && z8_subject_in_effect() == BIRD_SUBJECT;
}

static inline uint64_t bird_ticks(void)
{
    uint64_t c;

    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(c));
    return c;
}

static inline uint32_t bird_hz(void)
{
    uint64_t f;

    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return f ? (uint32_t)f : 24000000u;
}

static inline uint32_t bird_ms(void) { return (uint32_t)(bird_ticks() / (bird_hz() / 1000u)); }
#endif

static inline void bird_count(struct bird_count *c, uint64_t span)
{
    const uint32_t ticks = span > UINT32_MAX ? UINT32_MAX : (uint32_t)span;

    c->n++;
    c->last = ticks;
    c->max = ticks > c->max ? ticks : c->max;
    c->sum += ticks;
}

static inline struct bird_memory *bird_mem(void)
{
    const volatile struct bird_anchor *a = bird_anchor();

    if (__atomic_load_n(&a->magic, __ATOMIC_ACQUIRE) != BIRD_ANCHOR_MAGIC)
        return (struct bird_memory *)0;
    return (struct bird_memory *)(uintptr_t)__atomic_load_n(&a->mem_ptr, __ATOMIC_ACQUIRE);
}

static inline struct bird_pictures *bird_pics(struct bird_memory *m)
{
#ifdef Z8_BIRD_AF_HOST_TEST
    return m ? &z8_bird_host_pictures : (struct bird_pictures *)0;
#else
    return m ? (struct bird_pictures *)((uint8_t *)m + BIRD_HEAP_MEM_SIZE) : (struct bird_pictures *)0;
#endif
}

enum { ENTRY_KIND = 4, ENTRY_D = 0x14, ENTRY_GAIN = 0x1C, ENTRY_ZERO = 0x4C, ENTRY_PLAIN = 0xC0, ENTRY_OFFSET = 0x3AC };
enum { LINE_CONTRAST = 0x108, LINE_RANK = 0x344, LINE_ERROR = 0x364, LINE_PHASE = 0x384, CURVE = 4 * LINES, LINE_NONE = 3, GAIN = 0xEC, BINS = 0x1122, TRIM = 0x11F8 };
struct bird_reading { uintptr_t entry; int32_t d; int rank, lined; };
struct bird_reading z8_bird_reading(const struct bird_cells *c, uintptr_t me, int i);
int z8_bird_grid(struct bird_cells *c, uintptr_t camera);
int z8_bird_there(struct bird_cells *c, uintptr_t camera, uintptr_t me);
int z8_bird_cells(struct bird_cells *c, struct bird_line (*lines)[LINES], uintptr_t camera, uintptr_t me, int32_t zero, const struct bird_box *near);
int z8_bird_af_exam(void);
int bird_flight_speed(void);
struct bird_pixel { int32_t x, y; };
struct bird_pixel bird_was_at(const struct bird_target *t, int part, uint32_t ms);
int bird_allowed(void);
int bird_switch(uint32_t which);
void bird_obey_c120(void);
void z8_bird_line_goes_on(uint64_t pin, uint64_t level);
void bird_obey_sign(void);

void *memcpy(void *restrict to, const void *restrict from, size_t n);
void bird_put(void *to, const void *from, unsigned bytes);
int bird_get(void *to, const void *from, unsigned bytes);

static inline struct bird_point bird_dynamic_cells(void)
{
    static const struct bird_point small = { 3, 3 }, medium = { 5, 5 }, large = { 11, 9 };
    const uint32_t size = *(const volatile uint32_t *)Z8_DRAM_PHOTO_DYN_AF_SIZE_VA;

    return size == 0 ? small : size == 1 ? medium : large;
}

static inline struct bird_hit bird_hit(int cls, int score, double x, double y, double w, double h)
{
    return (struct bird_hit){ .cls = cls, .out = -1, .score = score, .b = { x - w / 2, y - h / 2, x + w / 2, y + h / 2 } };
}

static inline int bird_too_small(int cls, double size)
{
    static const uint8_t least[6] = { 4, 6, 1, 1, 4, 4 };

    return size < least[cls];
}

static inline int bird_inside(int at, int size) { return at < 0 ? 0 : at >= size ? size - 1 : at; }

struct bird_side { int at, wide; };
static inline struct bird_side bird_fits(int at, int wide, int size)
{
    const int n = wide < 1 ? 1 : wide > size ? size : wide, from = bird_inside(at, size) - n / 2, low = from < 0 ? 0 : from, high = from + n > size ? size : from + n;

    return (struct bird_side){ low + (high - low) / 2, high - low };
}

static inline int bird_subject_af_area_on(uint32_t area_bit)
{
#ifdef Z8_BIRD_AF_HOST_TEST
    return bird_switch(area_bit == Z8_SUBJECT_AF_AREA_SINGLE ? Z8_BIRD_SINGLE_ON : Z8_BIRD_DYNAMIC_OFF);
#else
    return bird_is_subject() && (z8_subject_af_photo_areas() & area_bit) != 0u;
#endif
}

static inline int bird_subject_af_area_blocked(uint32_t area)
{
#ifdef Z8_BIRD_AF_HOST_TEST
    (void)area;
    return 0;
#else
    return z8_subject_af_area_blocked(0u, area) != 0u;
#endif
}

static inline int bird_led_area(void)
{
    const uint32_t area = bird_photo_area();
    return area == Z8_SETDB_AF_AREA_SINGLE
        ? bird_subject_af_area_on(Z8_SUBJECT_AF_AREA_SINGLE)
        : !bird_subject_af_area_blocked(area);
}

static inline int bird_of_now(const struct bird_memory *m, const struct bird_target *t)
{
    struct bird_asked a;

    return t->area && bird_led_area() && (!bird_get(&a, &m->asked, sizeof a) || ((uint32_t)a.area == t->area && bird_same_frame(a.frame, t->frame)));
}

static inline int bird_runs(const struct bird_memory *m)
{
    const volatile struct bird_target *t = m ? &m->target : 0;

    return t && t->run && z8_bird_af_on() && (int32_t)(bird_ms() - t->beat) < (int32_t)BIRD_NONE_MS;
}

#endif
