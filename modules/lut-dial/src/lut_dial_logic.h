/* SPDX-License-Identifier: GPL-3.0-only */
/* Arithmetic of lut-dial without any address, so the host test uses the same code. */
#ifndef LUT_DIAL_LOGIC_H
#define LUT_DIAL_LOGIC_H

#include <stdint.h>

#define DIAL_VIEW   11u          /* the stock dial shows at most so many names, from a list of 11 pointers */
#define DIAL_LABEL  12u
#define DIAL_BANKS  4u           /* Photo shooting menu banks A to D each have their own f1 tiles */
#define DIAL_TILES  12u
#define DIAL_VALUES 8u           /* settings in the file: two per bank, six tiles in each */

/* The names that the dial shows of `count`, with the selected one near the middle. Entry 0 is OFF. */
typedef struct DialView {
    uint32_t start, length;
} DialView;

static inline DialView dial_view(uint32_t count, uint32_t selected)
{
    DialView v = {0, count < DIAL_VIEW ? count : DIAL_VIEW};

    if (selected > DIAL_VIEW / 2u)
        v.start = selected - DIAL_VIEW / 2u;
    if (v.start > count - v.length)
        v.start = count - v.length;
    return v;
}

/* Where the stock animation starts when the dial goes to `to` inside of `v`: at the entry shown before,
 * or next to `to` if that is out of view or more than four entries away. */
static inline uint32_t dial_from(DialView v, uint32_t shown, uint32_t to)
{
    uint32_t from = shown < v.start ? 0 : shown - v.start;

    if (from >= v.length)
        from = v.length - 1u;
    if (from + 4u < to)
        from = to - 1u;
    if (to + 4u < from)
        from = to + 1u;
    return from;
}

/* "OFF", "L01", "L02" ... */
static inline void dial_label(char out[DIAL_LABEL], uint32_t n)
{
    uint32_t digits = 2;

    if (!n) {
        out[0] = 'O';
        out[1] = out[2] = 'F';
        out[3] = 0;
        return;
    }
    for (uint32_t q = n / 100u; q; q /= 10u)
        digits++;
    out[0] = 'L';
    out[digits + 1u] = 0;
    for (; digits; digits--, n /= 10u)
        out[digits] = (char)('0' + n % 10u);
}

/* The dial stops at both ends. The stock code counts the other way round. */
static inline uint32_t dial_turn(uint32_t index, uint32_t count, int32_t delta)
{
    int64_t next = (int64_t)index - delta;

    return next < 0 ? 0 : next >= (int64_t)count ? count - 1u : (uint32_t)next;
}

/* OK, a tap and the dials in the i-menu go round, through OFF. */
static inline uint32_t dial_cycle(uint32_t index, uint32_t count, int32_t delta)
{
    int64_t next = ((int64_t)index + delta) % (int64_t)count;

    return (uint32_t)(next < 0 ? next + (int64_t)count : next);
}

static inline void dial_unpack(const uint8_t values[DIAL_VALUES], uint32_t tiles[DIAL_BANKS])
{
    for (uint32_t b = 0; b < DIAL_BANKS; b++)
        tiles[b] = (values[2u * b] & 63u) | (values[2u * b + 1u] & 63u) << 6;
}

static inline void dial_pack(const uint32_t tiles[DIAL_BANKS], uint8_t values[DIAL_VALUES])
{
    for (uint32_t b = 0; b < DIAL_BANKS; b++) {
        values[2u * b] = tiles[b] & 63u;
        values[2u * b + 1u] = tiles[b] >> 6 & 63u;
    }
}

/* The file name in a path */
static inline const char *dial_name(const char *path)
{
    const char *name = path;

    for (; *path; path++)
        if (*path == '\\')
            name = path + 1;
    return name;
}

#endif /* LUT_DIAL_LOGIC_H */
