/* SPDX-License-Identifier: GPL-3.0-only */
/* The pages of custom settings f1 and f2, and the stock lookups of texts and pictures.
 *
 * Four pages get copies of their tables. The copies are made when the camera starts, from the tables that
 * are there at that time, so changes by other modules stay. A page has its copy while the LUT switch is on
 * and its own table otherwise. That changes when the camera looks one of the pages up. */
#include "lut_dial.h"

typedef int (*PageFunction)(void *);
typedef uint32_t Row[11];        /* 0 title, 1 help, 2 title, 5 picture, 6 item ID */
typedef uint64_t Action[4];      /* 0 key, 1 function */

typedef struct List {
    uint64_t head[2];
    const Row *rows;
    const Action *const *actions;    /* for each row, up to the key ACTION_LAST */
    uint16_t count;
    uint8_t tail[46];
} List;

_Static_assert(sizeof(List) == 80 && offsetof(List, count) == 32, "stock layout");

#define PAGE_FUNCTIONS 40u       /* pointers in a page: to five functions, the first draws and the last */
#define PAGE_LIST      80u       /* refreshes, and to the list */
#define DRAW    0
#define REFRESH 4

#define F1_GRID 0x1CFu
#define F1_LIST 0x1D0u
#define F2_GRID 0x1D1u
#define F2_LIST 0x221u

#define ROWS_F1 64u
#define ROWS_F2 136u
#define ACTIONS 24u
#define ACTION_LAST 0x3BBu
#define ITEM_NONE   0x3248u
#define SELECT_NONE 0x4052CA40u
#define TEXT_PICTURE_CONTROL 0x33Fu
#define ICON_PICTURE_CONTROL 0x1159u
#define BUTTONS 25u

typedef struct Pointer {
    volatile uintptr_t *at;
    uintptr_t stock, ours;
} Pointer;

static Pointer g_pointer[5];
static uint32_t g_ready;         /* the copies are complete */
static PageFunction g_f1[5], g_f1_list[5], g_f2[5];
static PageFunction g_f1_stock[5], g_f1_list_stock[5], g_f2_stock[5];
static List g_f1_rows_list, g_f2_rows_list;
static Row g_f1_rows[ROWS_F1], g_f2_rows[ROWS_F2];
static const Action *g_f1_actions[ROWS_F1];
static Action g_none[ACTIONS], g_select[ACTIONS];
uint32_t g_dial_pick_row;

extern void *lut_dial_page_next(uint32_t group, uint32_t id);

static volatile uintptr_t *pointer_at(uint32_t page, uint32_t offset)
{
    return (volatile uintptr_t *)((uint8_t *)lut_dial_page_next(2, page) + offset);
}

static void copy_words(void *to, const void *from, uint32_t bytes)
{
    for (uint32_t i = 0; i < bytes / 4u; i++)
        ((uint32_t *)to)[i] = ((const uint32_t *)from)[i];
}

/* ---- functions of the pages ---- */

static int f1_draw(void *page)
{
    return dial_grid_draw(page, g_f1_stock[DRAW](page));
}

static int f1_refresh(void *page)
{
    return dial_grid_draw(page, g_f1_stock[REFRESH](page));
}

static int f1_list_draw(void *page)
{
    int result = g_f1_list_stock[DRAW](page);

    dial_pick_mark(page);
    return result;
}

/* Picture Control buttons of f2 get the combined picture. The picture of the button itself stays. */
static int f2_icons(void *page, int result)
{
    uint32_t next = photo_service_enabled() ? lut_dial_icon_both : ICON_PICTURE_CONTROL;
    const List *grid = (const List *)*pointer_at(F2_GRID, PAGE_LIST);

    for (uint32_t i = 0; page && i < BUTTONS && i < grid->count; i++) {
        uint8_t *widget = CALL(0x4050A6F0, void *, void *, uint32_t, uint32_t)(page, grid->rows[i][6], 0x4BA7u);
        uint32_t icon = widget ? *(const volatile uint32_t *)(widget + 8) : 0;

        if ((icon == ICON_PICTURE_CONTROL || icon == lut_dial_icon_both) && icon != next)
            CALL(0x403F645C, void, void *, uint32_t)(widget, next);
    }
    return result;
}

static int f2_draw(void *page)
{
    return f2_icons(page, g_f2_stock[DRAW](page));
}

static int f2_refresh(void *page)
{
    return f2_icons(page, g_f2_stock[REFRESH](page));
}

/* 0x405352FC: the name of the function of the selected f2 button */
uint32_t lut_dial_key_title(uint32_t text)
{
    return text == TEXT_PICTURE_CONTROL && photo_service_enabled() ? lut_dial_text_name : text;
}

/* ---- tables ---- */

static void swap(uint32_t n, volatile uintptr_t *at, const void *ours)
{
    g_pointer[n] = (Pointer){at, *at, (uintptr_t)ours};
}

static void copy_functions(uint32_t page, uint32_t n, PageFunction stock[5], PageFunction ours[5])
{
    volatile uintptr_t *at = pointer_at(page, PAGE_FUNCTIONS);

    copy_words(stock, (const void *)*at, 5u * sizeof *stock);
    copy_words(ours, stock, 5u * sizeof *stock);
    swap(n, at, ours);
}

/* The row "Select LUT" does the same as the row None, and then sets the bit of the module. */
static int make_f1_list(void)
{
    volatile uintptr_t *at = pointer_at(F1_LIST, PAGE_LIST);
    const List *stock = (const List *)*at;
    uint32_t n = stock->count, none = 0, i, found = 0;
    const Action *a;

    if (n >= ROWS_F1)
        return 0;
    while (none < n && stock->rows[none][6] != ITEM_NONE)
        none++;
    if (none == n)
        return 0;
    a = stock->actions[none];
    for (i = 0; i < ACTIONS; i++) {
        copy_words(g_none[i], a[i], sizeof *a);
        copy_words(g_select[i], a[i], sizeof *a);
        if (a[i][1] == SELECT_NONE) {
            g_none[i][1] = (uintptr_t)dial_pick_none;
            g_select[i][1] = (uintptr_t)dial_pick_select;
            found = 1;
        }
        if (a[i][0] == ACTION_LAST)
            break;
    }
    if (i == ACTIONS || !found)
        return 0;
    copy_words(&g_f1_rows_list, stock, sizeof *stock);
    copy_words(g_f1_rows, stock->rows, n * sizeof(Row));
    copy_words(g_f1_actions, stock->actions, n * sizeof *g_f1_actions);
    copy_words(g_f1_rows[n], stock->rows[none], sizeof(Row));
    g_f1_rows[n][0] = g_f1_rows[n][2] = PHOTO_SERVICE_TEXT_TITLE;
    g_f1_rows[n][1] = PHOTO_SERVICE_TEXT_HELP;
    g_f1_rows[n][5] = lut_dial_icon_lut;
    g_f1_rows[n][6] = PICK_ITEM;
    g_f1_actions[none] = g_none;
    g_f1_actions[n] = g_select;
    g_f1_rows_list.rows = g_f1_rows;
    g_f1_rows_list.actions = g_f1_actions;
    g_f1_rows_list.count = (uint16_t)(n + 1u);
    g_dial_pick_row = n;
    swap(3, at, &g_f1_rows_list);
    return 1;
}

/* Only the name, the help and the picture of one row change. */
static int make_f2_list(void)
{
    volatile uintptr_t *at = pointer_at(F2_LIST, PAGE_LIST);
    const List *stock = (const List *)*at;
    uint32_t n = stock->count, row = 0;

    if (n > ROWS_F2)
        return 0;
    while (row < n && (stock->rows[row][0] != TEXT_PICTURE_CONTROL || stock->rows[row][5] != ICON_PICTURE_CONTROL))
        row++;
    if (row == n)
        return 0;
    copy_words(&g_f2_rows_list, stock, sizeof *stock);
    copy_words(g_f2_rows, stock->rows, n * sizeof(Row));
    g_f2_rows[row][0] = lut_dial_text_name;
    g_f2_rows[row][1] = lut_dial_text_help;
    g_f2_rows[row][5] = lut_dial_icon_both;
    g_f2_rows_list.rows = g_f2_rows;
    swap(4, at, &g_f2_rows_list);
    return 1;
}

/* Z8_EVENT_START. If a table does not look as expected, all pages stay as they are. */
void lut_dial_start(void)
{
    if (g_ready || !make_f1_list() || !make_f2_list())
        return;
    copy_functions(F1_GRID, 0, g_f1_stock, g_f1);
    copy_functions(F1_LIST, 1, g_f1_list_stock, g_f1_list);
    copy_functions(F2_GRID, 2, g_f2_stock, g_f2);
    g_f1[DRAW] = f1_draw;
    g_f1[REFRESH] = f1_refresh;
    g_f1_list[DRAW] = f1_list_draw;
    g_f2[DRAW] = f2_draw;
    g_f2[REFRESH] = f2_refresh;
    __atomic_store_n(&g_ready, 1u, __ATOMIC_RELEASE);
}

/* 0x403DB694: every use of a page by its number starts here. */
void *lut_dial_page(uint32_t group, uint32_t id)
{
    uint32_t page = id & 0xFFFFu;

    if (group == 2u && (page == F1_GRID || page == F1_LIST || page == F2_GRID || page == F2_LIST) &&
        __atomic_load_n(&g_ready, __ATOMIC_ACQUIRE)) {
        int on = photo_service_enabled();

        for (uint32_t i = 0; i < sizeof g_pointer / sizeof *g_pointer; i++) {
            const Pointer *p = &g_pointer[i];

            if (*p->at == (on ? p->stock : p->ours))
                *p->at = on ? p->ours : p->stock;
        }
    }
    return lut_dial_page_next(group, id);
}

/* ---- texts and pictures of this module ---- */

extern void lut_dial_text_next(uint32_t language, uint32_t id, const uint16_t **text, uint32_t *bytes);

/* 0x4032E130 */
void lut_dial_text(uint32_t language, uint32_t id, const uint16_t **text, uint32_t *bytes)
{
    uint32_t size;
    const uint16_t *own = z8_feature_text(language, id, &size);

    if (!own) {
        lut_dial_text_next(language, id, text, bytes);
        return;
    }
    if (text)
        *text = own;
    if (bytes)
        *bytes = size;
}

typedef struct Picture {
    uint16_t kind;
    uint32_t bytes;
    uint64_t unused;
    const uint8_t *png;
} Picture;

/* 0x4032DC80: returns 1 if the picture is ours. */
uint32_t lut_dial_picture(uint32_t id, Picture *out)
{
    uint32_t bytes;
    const uint8_t *png = z8_feature_icon(id, &bytes);

    if (!png)
        return 0;
    out->kind = 0x100;
    out->bytes = bytes;
    out->png = png;
    return 1;
}

/* 0x4032DD60 */
uint32_t lut_dial_picture_data(uint32_t id, uint32_t *bytes, const uint8_t **png)
{
    uint32_t size;
    const uint8_t *own = z8_feature_icon(id, &size);

    if (!own)
        return 0;
    *bytes = size;
    *png = own;
    return 1;
}
