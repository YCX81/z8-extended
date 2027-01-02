/* SPDX-License-Identifier: GPL-3.0-only */

#include "bird_link.h"

enum { MODE_KEPT = 0x80, CH = MODE_KEPT | 1 << 3 | 1, C120 = MODE_KEPT | 4 << 3 | 1, KIND_AND_MODE = 0x3F, KIND_C30 = 3, MODES = 4, KINDS = 1 << 0 | 1 << 1 | 1 << 3 | 1 << 4 | 1 << 5 | 1 << 6 };
enum { MODE = 0x06000108, KIND = 0x0600010A, HIGH_SPEED = 0x06000109, C_MODES_CLOSED = 0x070006A5, PIXEL_SHIFT = 0x06006200, PRE_RELEASE = 0x02001C11 };
enum { FOCUS_BUTTONS = 0x3E3, ASKS_FOR = 1000, MODE_LANDS = 1000, LINE_RESTS = 100, MODE_OF_C120 = 4 };
enum { HALF_PIN = 0x3B, FULL_PIN = 0x3C, EDGE_KEPT = 1, EDGE_OF_FULL = 2, EDGE_DOWN = 4 };
#define STEPS_TO_COME 0xFFFFFFFF00
static const uint32_t mode_ids[3] = { MODE, KIND, HIGH_SPEED };

static uint32_t read(uint32_t id) { return (uint32_t)STOCK(READ_SETTING, id); }
static int kind_of(uint32_t mode) { return mode >> 3 & 7; }
static int is_c120(uint32_t mode) { return (mode & KIND_AND_MODE) == (C120 & KIND_AND_MODE); }
static int of_the_camera(uint32_t mode) { return mode & MODE_KEPT && !is_c120(mode) && (mode & 7) < MODES && KINDS >> kind_of(mode) & 1; }

static int releases(void) { return (word(RELEASE_KEY) & 1) || byte(BURST_OF_ITS_OWN); }
static int pressed(void) { return releases() || (word(HALF_KEY) & 1); }
static int focuses(void) { return pressed() || (word(FOCUS_KEYS) & FOCUS_BUTTONS); }

static uint32_t mode_of_now(void)
{
    uint32_t v[3] = { 0, 0, 0 };

    return STOCK(READ_SETTINGS, (uintptr_t)mode_ids, (uintptr_t)v, 3) & 1 ? MODE_KEPT | (v[2] & 1) << 6 | (v[1] & 7) << 3 | (v[0] & 7) : 0;
}

static int capture_rests(uint32_t mode)
{
    const int ahead = (mode & 7) == 1 && read(PRE_RELEASE);

    return !(!ahead ? releases() : kind_of(mode) < KIND_C30 ? pressed() : focuses())
        && !word(C120_RUNS) && !word(C120_STEP) && !(wide(C120_NEXT) & STEPS_TO_COME) && word(MODE_AT_WORK) == word(RELEASE_MODE);
}

static int camera_lets(int to_c120)
{
    return (STOCK(BUTTON_PASSES, 0) & 1) && !(to_c120 && (read(C_MODES_CLOSED) == 1 || read(PIXEL_SHIFT)));
}

static int on_a_button(void)
{
    for (int i = 0; i < Z8_BIRD_BUTTONS; i++)
        if (bird_anchor()->key[i] == Z8_BIRD_KEY_C120)
            return 1;
    return 0;
}

static int asks_until(uint32_t asked, uint32_t then)
{
    return __atomic_compare_exchange_n(&bird_anchor()->c120_asked, &asked, then, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
}

static int edges_wait(const volatile struct bird_shutter *l) { return __atomic_load_n(&l->in, __ATOMIC_SEQ_CST) != __atomic_load_n(&l->out, __ATOMIC_SEQ_CST); }

static void keep_edge(volatile struct bird_shutter *l, uint32_t edge)
{
    uint32_t in = __atomic_load_n(&l->in, __ATOMIC_SEQ_CST);

    do {
        if (in - __atomic_load_n(&l->out, __ATOMIC_SEQ_CST) >= BIRD_EDGES)
            return;
    } while (!__atomic_compare_exchange_n(&l->in, &in, in + 1u, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST));
    __atomic_store_n(&l->edge[in % BIRD_EDGES], (uint8_t)(edge | EDGE_KEPT), __ATOMIC_RELEASE);
}

void z8_bird_line(uint64_t pin, uint64_t level)
{
    volatile struct bird_shutter *l = &bird_anchor()->shutter;
    const uint32_t which = (uint32_t)pin;

    __atomic_fetch_add(&l->moves, 1u, __ATOMIC_SEQ_CST);
    if ((which == HALF_PIN || which == FULL_PIN) && (__atomic_load_n(&l->waits, __ATOMIC_SEQ_CST) || edges_wait(l)))
        keep_edge(l, (which == FULL_PIN ? EDGE_OF_FULL : 0) | (level ? EDGE_DOWN : 0));
    else
        z8_bird_line_goes_on(pin, level);
    __atomic_fetch_sub(&l->moves, 1u, __ATOMIC_RELEASE);
}

uint32_t z8_bird_captures_ahead(uint32_t setting, uintptr_t file, uint32_t line)
{
    return __atomic_load_n(&bird_anchor()->shutter.waits, __ATOMIC_SEQ_CST) ? 0 : (uint32_t)STOCK(READ_FOR_RULES, setting, file, line);
}

static int line_waits(volatile struct bird_shutter *l, uint32_t waits)
{
    const uint32_t since = bird_ms();

    __atomic_store_n(&l->waits, waits, __ATOMIC_SEQ_CST);
    while (__atomic_load_n(&l->moves, __ATOMIC_SEQ_CST)) {
        if (bird_ms() - since >= LINE_RESTS)
            return 0;
        rest_task(1);
    }
    return 1;
}

static void line_goes_on(volatile struct bird_shutter *l)
{
    (void)line_waits(l, 0);
    while (edges_wait(l)) {
        const uint32_t edge = __atomic_exchange_n(&l->edge[l->out % BIRD_EDGES], 0, __ATOMIC_ACQ_REL), full = edge & EDGE_OF_FULL, down = (edge & EDGE_DOWN) != 0;

        if (!edge)
            return;
        if (((uint32_t)word(full ? RELEASE_KEY : HALF_KEY) & 1) != down) {
            z8_bird_line_goes_on(full ? FULL_PIN : HALF_PIN, down);
            rest_task(1);
        }
        __atomic_fetch_add(&l->out, 1u, __ATOMIC_SEQ_CST);
    }
}

static int change_mode(uint32_t to)
{
    const uint32_t v[3] = { to & 7, (uint32_t)kind_of(to), to >> 6 & 1 }, since = bird_ms();

    if (!(STOCK(SET_SETTINGS, (uintptr_t)mode_ids, (uintptr_t)v, 3) & 1))
        return 0;
    while ((word(MODE_AT_WORK) != word(RELEASE_MODE) || (word(RELEASE_MODE) == MODE_OF_C120) != is_c120(to)) && bird_ms() - since < MODE_LANDS)
        rest_task(1);
    return 1;
}

void bird_obey_c120(void)
{
    volatile struct bird_shutter *const line = &bird_anchor()->shutter;
    const uint32_t asked = __atomic_load_n(&bird_anchor()->c120_asked, __ATOMIC_ACQUIRE);
    uint32_t now;
    int changed = 0;
    struct z8_bird_options o;

    if (__atomic_load_n(&line->waits, __ATOMIC_SEQ_CST) || edges_wait(line))
        line_goes_on(line);
    if (!asked || edges_wait(line))
        return;
    if (!on_a_button()) {
        (void)asks_until(asked, 0);
        return;
    }
    now = mode_of_now();
    if (!now)
        return;
    if (!capture_rests(now) || (focuses() && !camera_lets(!is_c120(now)))) {
        (void)asks_until(asked, bird_ms() | 1u);
        return;
    }
    if (!camera_lets(!is_c120(now))) {
        if ((int32_t)(bird_ms() - asked) >= ASKS_FOR)
            (void)asks_until(asked, 0);
        return;
    }
    ext_cfg_bird_get(&o);
    if (line_waits(line, 1) && mode_of_now() == now && capture_rests(now) && asks_until(asked, 0))
        changed = change_mode(!is_c120(now) ? C120 : of_the_camera(o.mode) ? o.mode : CH);
    line_goes_on(line);
    if (!changed || is_c120(now))
        return;
    ext_cfg_bird_get(&o);
    if (now != o.mode) {
        o.mode = (uint8_t)now;
        ext_cfg_bird_options(&o);
    }
}
