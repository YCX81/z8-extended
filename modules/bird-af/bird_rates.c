/* SPDX-License-Identifier: GPL-3.0-only */

#include "bird_link.h"

enum { EVERY_PICTURE = 0, FOR_PHOTOS = 0x44, SHOWN_ON = 0x198, CAMERA_SHOWS = 3, MOST_STEPS = 0x400, PICTURE_120 = 6906 };
enum { OF_ORDER = 4, OF_RECOGNIZED = 0x358, OF_SUBJECT = 0x80C, WAITS_FOR_SUBJECT = 1 };
enum { PERIOD_120 = 8333, TO_BEGIN = 1000, GIVEN = 0x100 };

static int fits_a_picture(void)
{
    const int64_t speed = wide(SHUTTER_SPEED);
    const uint32_t steps = (uint32_t)speed;

    return steps && steps <= MOST_STEPS && (speed >> 32) * 1000 >= (int64_t)steps * PICTURE_120 && !open_by_hand();
}

uint32_t z8_bird_rate(uint32_t rate, uintptr_t rule)
{
    const int photo = word(rule + FOR_PHOTOS) == 1 && word(TAKES_PHOTOS) == 1;

    return photo && bird_allowed() && bird_switch(Z8_BIRD_FULL_RATE_ON) && word(rule + SHOWN_ON) & CAMERA_SHOWS
        && !byte(BURST_OF_ITS_OWN) && !word(SAVES_POWER) && fits_a_picture() ? EVERY_PICTURE : rate;
}

int z8_bird_ftz_rate(void) { return bird_runs(bird_mem()) && bird_switch(Z8_BIRD_FTZ_RATE_OFF); }

static uint32_t now_us(void) { return (uint32_t)(bird_ticks() / (bird_hz() / 1000000u)); }
static int takes_every(void) { return z8_bird_af_on() && bird_switch(Z8_BIRD_BURST_OFF); }

void z8_bird_next_buffer(void)
{
    volatile struct bird_waiting *w = &bird_anchor()->waiting;

    w->turned = now_us();
    w->rows = 0;
    (void)STOCK(NEXT_BUFFER, 0);
}

void z8_bird_next_row(void)
{
    volatile struct bird_waiting *w = &bird_anchor()->waiting;

    w->buffer = (uint32_t)STOCK(BUFFER_OF_NOW, 0);
    w->rows++;
    (void)STOCK(NEXT_ROW, 0);
}

uint32_t z8_bird_buffer(void)
{
    volatile struct bird_waiting *w = &bird_anchor()->waiting;
    const uint32_t given = w->given;

    w->given = 0;
    return given ? given & 0xFFu : (uint32_t)STOCK(BUFFER_OF_NOW, 0);
}

uint32_t z8_bird_cells_read(uint32_t count, const uint64_t *part)
{
    volatile struct bird_waiting *w = &bird_anchor()->waiting;
    uint32_t busy;

    if (!takes_every())
        return (uint32_t)STOCK(CELLS_ARE_READ, 0);
    count &= 0xFFFFu;
    (void)STOCK(TAKE_LOCK, READING_LOCK);
    busy = (uint32_t)word(READING_NOW);
    w->count = !busy ? 0 : count < WAITING_PARTS ? count : WAITING_PARTS;
    w->since = now_us();
    for (uint32_t i = 0; i < w->count; i++)
        w->part[i] = part[i];
    (void)STOCK(LET_GO, READING_LOCK);
    return busy;
}

static int needs_no_subject(uint64_t at)
{
    const uintptr_t record = (uintptr_t)at;

    return in_dram(record) && (!byte(record + OF_RECOGNIZED) || (uint32_t)word(record + OF_SUBJECT) - 3u < 4u || word(record + OF_ORDER) != WAITS_FOR_SUBJECT);
}

static void begin_waiting(void)
{
    volatile struct bird_waiting *w = &bird_anchor()->waiting;
    const int32_t hz = *(const volatile uint16_t *)LIVE_VIEW_HZ, period = hz ? 1000000 / hz : PERIOD_120, lasts = period - TO_BEGIN;
    uint64_t part[WAITING_PARTS];
    uint32_t count;
    int32_t age, turned;
    int own;

    if (!takes_every()) {
        w->count = w->given = 0;
        return;
    }
    (void)STOCK(TAKE_LOCK, READING_LOCK);
    count = w->count;
    age = (int32_t)(now_us() - w->since);
    turned = (int32_t)(w->turned - w->since);
    own = turned > -period / 2;
    for (uint32_t i = 0; i < count; i++)
        part[i] = w->part[i];
    if (word(READING_NOW) || age >= lasts || turned >= period / 2 || (own && age - turned >= lasts) || !count || !needs_no_subject(part[0]))
        count = 0;
    w->count = 0;
    w->given = count && own && w->rows ? w->buffer | GIVEN : 0;
    if (count)
        put_word(READING_NOW, 1);
    (void)STOCK(LET_GO, READING_LOCK);
    if (count)
        (void)STOCK(HANDS_OVER, count, (uintptr_t)part);
}

uint64_t z8_bird_next_frame(uintptr_t flag, uint32_t bits, uintptr_t got)
{
    begin_waiting();
    return STOCK(NEXT_FRAME, flag, bits, got);
}
