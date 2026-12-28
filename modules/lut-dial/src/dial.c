/* SPDX-License-Identifier: GPL-3.0-only */
/* While the Picture Control button is held, the stock dial shows the list of Picture Controls and, for
 * the 20 creative ones, a second list with the effect level for the front dial. For the others that
 * second list is empty, and this file puts the LUTs in there. Only lut_dial_step can run on another task
 * than the GUI. It changes nothing but the selected entry. */
#include "lut_dial.h"

/* Stock lists. A cell belongs to one Picture Control and describes its second list. */
typedef struct Cell {
    uint32_t count, kind, index, wrap;
    const char **items;
} Cell;

typedef struct List {
    uint32_t count, kind, index, wrap;
    void *opaque, *labels;
    Cell *cells;
} List;

_Static_assert(sizeof(Cell) == 24 && offsetof(List, cells) == 32, "stock layout");

#define PICTURE_CONTROLS (&STOCK(List, 0xA032E4D38))
#define DIAL_MODE STOCK(uint32_t, 0xA0283B278)
#define DIAL_PICTURE_CONTROL 8u
#define SECOND_LIST 3u
#define FRONT_LANE 5u

#define stock_init   CALL(0x404A5488, void, void *)
#define stock_change CALL(0x40446724, int, uint8_t *)
#define stock_title  CALL(0x40440618, void, uint32_t, const char *)
#define stock_labels CALL(0x4044152C, void, void)
#define is_creative  CALL(0x410AB048, uint32_t, uint32_t)
#define notify_dial  CALL(0x410D61D0, void, uint32_t, int32_t)

uint32_t g_dial_index;

static uint32_t g_shown;         /* entry that the dial shows now */
static DialView g_view;
static const char *g_items[DIAL_VIEW];
static char g_labels[DIAL_VIEW][DIAL_LABEL];

/* The cells of the open list, or NULL. Their number and place differ with C64. */
static Cell *cells(uint32_t *count)
{
    Cell *c = PICTURE_CONTROLS->cells;
    uint32_t n = PICTURE_CONTROLS->count;

    if (DIAL_MODE != DIAL_PICTURE_CONTROL || !IN_RAM((uintptr_t)c) || n > 128u || PICTURE_CONTROLS->index >= n)
        return NULL;
    *count = n;
    return c;
}

/* The selected Picture Control has the LUT list. Returns the number of LUTs. */
static uint32_t ours(void)
{
    uint32_t n;
    Cell *c = cells(&n);

    return c && c[PICTURE_CONTROLS->index].items == g_items ? dial_catalog_count() : 0;
}

/* Fill the list around an entry and return its position. */
static uint32_t show(uint32_t count, uint32_t index)
{
    g_view = dial_view(count, index);
    for (uint32_t i = 0; i < g_view.length; i++) {
        dial_label(g_labels[i], g_view.start + i);
        g_items[i] = g_labels[i];
    }
    return index - g_view.start;
}

static void set_position(uint32_t at)
{
    uint32_t n;
    Cell *c = cells(&n);

    for (uint32_t i = 0; c && i < n; i++)
        if (c[i].items == g_items)
            c[i].index = at;
}

/* 0x4043CDD8: the button is down, and the lists are ready to be drawn. */
void lut_dial_install(void *window)
{
    uint32_t n, count = dial_catalog_count(), index = 0;
    Cell *c = cells(&n);

    if (count && photo_service_state() == PHOTO_SERVICE_BUSY)
        index = __atomic_load_n(&g_dial_index, __ATOMIC_ACQUIRE);
    else if (count && !dial_catalog_active(&index))
        count = 0;               /* a LUT that is not in the list must not appear as OFF */
    if (index >= count)
        count = 0;
    if (count) {
        __atomic_store_n(&g_dial_index, index, __ATOMIC_RELEASE);
        g_shown = index;
        index = show(count, index);
    }
    for (uint32_t i = 0; c && i < n; i++) {
        if (c[i].items == g_items) {
            c[i].items = NULL;
            c[i].count = c[i].index = 0;
        }
        if (count && !c[i].count && !c[i].items && c[i].kind == SECOND_LIST) {
            c[i].items = g_items;
            c[i].index = index;
            c[i].count = g_view.length;
        }
    }
    stock_init(window);
}

/* 0x40D4A6BC, through lut_dial_step_entry: the front dial moved. The stock code asks whether this
 * Picture Control has an effect level, and changes it if the answer is yes. */
uint32_t lut_dial_step(uint32_t picture_control, int32_t delta)
{
    uint32_t creative = is_creative(picture_control), count, old, next;

    if (creative || !delta || !(count = ours()))
        return creative;
    old = __atomic_load_n(&g_dial_index, __ATOMIC_ACQUIRE);
    next = dial_turn(old, count, delta);
    if (next != old && dial_catalog_select(next)) {
        __atomic_store_n(&g_dial_index, next, __ATOMIC_RELEASE);
        notify_dial(FRONT_LANE, delta);
    }
    return 0;
}

/* Table entry 0x42AEB438: compare what the dial shows with the settings, and describe the movement. */
int lut_dial_change(uint8_t *record)
{
    int changed = stock_change(record);
    uint32_t count = changed ? 0 : ours(), next, at, from;

    if (!count)
        return changed;
    next = __atomic_load_n(&g_dial_index, __ATOMIC_ACQUIRE);
    if (next == g_shown || next >= count)
        return changed;
    at = show(count, next);
    from = dial_from(g_view, g_shown, at);
    set_position(from);
    *(uint32_t *)(record + 8) = 2;       /* the second list moves: from, to, length */
    record[32] = (uint8_t)from;
    record[34] = (uint8_t)at;
    record[36] = (uint8_t)g_view.length;
    g_shown = next;
    return 1;
}

/* 0x4043FE50: the name below the dial */
void lut_dial_title(uint32_t line, const char *text)
{
    if (ours()) {
        uint32_t index = __atomic_load_n(&g_dial_index, __ATOMIC_ACQUIRE);

        text = index ? dial_name(dial_catalog_path(index)) : "LUT OFF";
    }
    stock_title(line, text);
}

/* 0x4043FDB8: the names were drawn after a movement. */
void lut_dial_labels(void)
{
    stock_labels();
    if (dial_catalog_count() && g_shown - g_view.start < g_view.length)
        set_position(g_shown - g_view.start);
}
