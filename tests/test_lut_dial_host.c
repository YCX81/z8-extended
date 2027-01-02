/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Host test of modules/lut-dial: the real C files with a small model of the camera around them.
 *
 *   clang -std=c11 -D_POSIX_C_SOURCE=200809L -O1 -g -fsanitize=address,undefined -Wall -Wextra \
 *     -include tests/test_lut_dial_host.h -Icore/include tests/test_lut_dial_host.c \
 *     core/runtime/features/z8_imenu.c modules/lut-dial/src/{catalog,dial,imenu,pages}.c -o test_lut_dial_host && ./test_lut_dial_host
 */
#include <assert.h>
#include "z8_imenu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "../modules/lut-dial/src/lut_dial.h"

/* ---- functions of the module that hooks call ---- */
void lut_dial_tick(void);
void lut_dial_start(void);
void lut_dial_apply(const uint8_t *values);
void lut_dial_install(void *window);
uint32_t lut_dial_step(uint32_t picture_control, int32_t delta);
int lut_dial_change(uint8_t *record);
void lut_dial_title(uint32_t line, const char *text);
void lut_dial_labels(void);
void lut_dial_keys(uint32_t *words);
uint32_t lut_dial_activate(void);
uint32_t lut_dial_release(uint32_t type, uint32_t tile);
uint32_t lut_dial_tile_disabled(uint32_t disabled, uint32_t mode, uint32_t tile);
uint32_t lut_dial_tile_icon(uint32_t tile, const uint32_t *row);
const uint32_t af_tile_0_0 = 0x8110;
uint32_t lut_dial_tile_title(void);
uint32_t lut_dial_grid_title(uint32_t text, const uint32_t *page);
uint32_t lut_dial_key_title(uint32_t text);
void *lut_dial_page(uint32_t group, uint32_t id);
void lut_dial_text(uint32_t language, uint32_t id, const uint16_t **text, uint32_t *bytes);
uint32_t lut_dial_picture_data(uint32_t id, uint32_t *bytes, const uint8_t **png);

/* ---- what the builder generates ---- */
const uint32_t lut_dial_text_name = 0x1F4B, lut_dial_text_help = 0x1F4C, lut_dial_icon_lut = 0x810E, lut_dial_icon_both = 0x810F;

/* ---- the card and lut-3d ---- */
enum { FOLDERS = 23, FILES = 45 };
static int g_enabled = 1, g_files = FILES, g_scan_error, g_scans, g_np3_disabled;
static uint64_t g_epoch = 1;
static uint32_t g_state;                         /* PHOTO_SERVICE_* */
static char g_active[64], g_selected[64];
static int g_selects;

int photo_service_enabled(void) { return g_enabled; }
uint32_t photo_service_state(void) { return g_state; }
int photo_service_np3_disabled(void) { return g_np3_disabled; }
uint64_t photo_gui_epoch(void) { return g_epoch; }
int photo_name_compare(const char *a, const char *b) { return strcasecmp(a, b); }

void photo_folder_path(const char *folder, const char *name, char *path)
{
    if (folder[0] == '~')
        snprintf(path, 64, "%s", name);
    else
        snprintf(path, 64, "LUTS\\%s\\%s", folder, name);
}

uint32_t photo_lut_select(const char *path, uint64_t epoch)
{
    if (epoch != g_epoch)
        return 0;
    snprintf(g_selected, sizeof g_selected, "%s", path);
    g_state = PHOTO_SERVICE_BUSY;
    g_selects++;
    return 1;
}

int v71r7_lut_get_active_path(char path[64])
{
    memcpy(path, g_active, 64);
    return g_active[0] != 0;
}

static void loaded(void)
{
    memcpy(g_active, g_selected, sizeof g_active);
    g_state = g_active[0] ? PHOTO_SERVICE_ACTIVE : PHOTO_SERVICE_NONE;
}

int photo_service_scan(const char *folder, const char *after, char names[20][32], int *more)
{
    int total = folder ? (folder[0] == 'E' ? 0 : g_files) : FOLDERS, n = 0;

    g_scans++;
    if (g_scan_error)
        return -1;
    *more = 0;
    for (int i = 0; i < total; i++) {
        char name[32] = {0};

        if (folder)
            snprintf(name, sizeof name, "F%03d.cube", i);
        else if (i == 5)
            snprintf(name, sizeof name, "E%02d", i);     /* an empty folder */
        else
            snprintf(name, sizeof name, "%c%02d", i < 5 ? 'A' : 'G', i);
        if (strcmp(name, after) <= 0)
            continue;
        if (n == 20) {
            *more = 1;
            break;
        }
        memcpy(names[n++], name, 32);
    }
    return n;
}

/* ---- settings ---- */
static uint8_t g_stored[8];
static int g_stores;

int z8_features_store(void (*apply)(const uint8_t *), const uint8_t *values)
{
    assert(apply == lut_dial_apply);
    memcpy(g_stored, values, sizeof g_stored);
    g_stores++;
    return 1;
}

const uint16_t *z8_feature_text(uint32_t language, uint32_t id, uint32_t *bytes)
{
    static const uint16_t t[] = u"name";

    (void)language;
    *bytes = 8;
    return id == lut_dial_text_name ? t : NULL;
}

const uint8_t *z8_feature_icon(uint32_t id, uint32_t *bytes)
{
    static const uint8_t png[3];

    *bytes = 3;
    return id == lut_dial_icon_lut ? png : NULL;
}

/* ---- stock variables ---- */
typedef struct Cell { uint32_t count, kind, index, wrap; const char **items; } Cell;
typedef struct List { uint32_t count, kind, index, wrap; void *opaque, *labels; Cell *cells; } List;

enum { CELLS = 45, CREATIVE = 7, MONO = 12 };
static Cell g_cells[CELLS];
static List g_list = {CELLS, 0, MONO, 0, NULL, NULL, g_cells};
static uint32_t g_dial_mode = 8, g_movie, g_record, g_imenu_mode = 79, g_imenu_tile;
static uint16_t g_grid_tile;
static uint32_t g_actions[12], g_subject;
static uint64_t g_touched = 8, g_touched2;
static uint32_t g_top_page = 0x5D80000;

void *host_variable(uint64_t address)
{
    switch (address) {
    case 0xA032E4D38: return &g_list;
    case 0xA0283B278: return &g_dial_mode;
    case 0xA03BD062C: return &g_movie;
    case 0xA03D7C94C: return &g_record;
    case 0xA032F84E0: return g_actions;
    case 0xA032F82A4: return &g_imenu_mode;
    case 0xA032F84D0: return &g_imenu_tile;
    case 0xA032FA108: return &g_grid_tile;
    case 0xA032F4EE0: return &g_touched;
    case 0xA032F8168: return &g_touched2;
    }
    abort();
}

/* ---- stock functions ---- */
static uint32_t g_bank, g_function[4][12], g_notified, g_cleared, g_widget_icon[12], g_marks[3];
static char g_title[64];
static int g_changed, g_drawn;
static struct { uint64_t head; uint32_t icon; } g_buttons[25];

static void stock_init(void *window) { (void)window; g_drawn++; }
static int stock_change(uint8_t *record) { (void)record; return g_changed; }
static void stock_title(uint32_t line, const char *text) { (void)line; snprintf(g_title, sizeof g_title, "%s", text); }
static void stock_labels(void) { }
static uint32_t is_creative(uint32_t id) { return id == CREATIVE; }
static void notify(uint32_t lane, int32_t delta) { assert(lane == 5 && delta); g_notified++; }
static uint32_t get(uint32_t id)
{
    if (id == 0x0600069A)
        return g_subject;
    if (id == 0x02001613)
        return g_bank;
    assert(id >= 0x1739 && id < 0x1739 + 12);
    return g_function[g_bank][id - 0x1739];
}
static const volatile uint32_t *top_page(void) { return &g_top_page; }
static void clear_touch(uintptr_t w) { assert(w == 8); g_cleared++; }
static void *find_widget(uint32_t id, void *parent) { (void)parent; return &g_widget_icon[id - 0xA70]; }
static void set_tile_icon(void *widget, uint32_t icon) { *(uint32_t *)widget = icon; }
static void *find_button(void *page, uint32_t item, uint32_t child) { (void)page; assert(child == 0x4BA7); return item - 100 < 25 ? &g_buttons[item - 100] : NULL; }
static void set_text(void *widget, uint32_t id) { ((uint32_t *)widget)[2] = id; }
static void disable_row(void *page, uint32_t row, uint32_t off) { (void)page; assert(row == 54); g_marks[0] = off; }
static void mark_item(void *page, uint32_t item, uint32_t on) { (void)page; g_marks[item == PICK_ITEM ? 1 : 2] = on; }
static void focus_item(void *page, uint32_t item) { (void)page; assert(item == PICK_ITEM); }
static int select_none(void *action) { (void)action; g_function[g_bank][g_grid_tile] = 38; return 5; }
static void *allocate(uint32_t bytes, uint32_t flags)
{
    static void *all[256];
    static int n;

    (void)flags;
    assert(n < 256);
    all[n] = malloc(bytes);
    memset(all[n], 0xAA, bytes);
    return all[n++];
}

void *host_function(uint64_t address)
{
    switch (address) {
    case 0x404A5488: return (void *)stock_init;
    case 0x40446724: return (void *)stock_change;
    case 0x40440618: return (void *)stock_title;
    case 0x4044152C: return (void *)stock_labels;
    case 0x410AB048: return (void *)is_creative;
    case 0x410D61D0: return (void *)notify;
    case 0x403EC398: return (void *)get;
    case 0x403DBDB4: return (void *)top_page;
    case 0x404CC284: return (void *)clear_touch;
    case 0x4039E810: return (void *)find_widget;
    case 0x403F1804: return (void *)set_tile_icon;
    case 0x4050A6F0: return (void *)find_button;
    case 0x403F645C: return (void *)set_text;
    case 0x403B1ED0: return (void *)disable_row;
    case 0x403B00B8: return (void *)mark_item;
    case 0x403B0048: return (void *)focus_item;
    case 0x4052CA40: return (void *)select_none;
    case 0x40D2C408: return (void *)allocate;
    }
    abort();
}

/* ---- stock pages ---- */
typedef struct Desc { uint64_t head[2]; const void *rows; const void *actions; uint16_t count; uint8_t tail[46]; } Desc;
typedef struct Page { uint64_t a[5]; const void *functions; uint64_t b[4]; const void *list; uint64_t c; } Page;
static Page g_page[4];
static Desc g_desc[4];
static uint32_t g_f1_rows[54][11], g_f2_buttons[25][11], g_f2_rows[120][11];
static uint64_t g_program[54][15][4];
static const void *g_programs[54];
static int g_calls[2];
static int draw(void *page) { (void)page; return g_calls[0]++, 1; }
static int refresh(void *page) { (void)page; return g_calls[1]++, 2; }
static int (*const g_functions[5])(void *) = {draw, NULL, NULL, NULL, refresh};

void *lut_dial_page_next(uint32_t group, uint32_t id)
{
    static const uint32_t ids[] = {0x1CF, 0x1D0, 0x1D1, 0x221};

    for (int i = 0; i < 4; i++)
        if (group == 2 && (id & 0xFFFF) == ids[i])
            return &g_page[i];
    return NULL;
}

void lut_dial_text_next(uint32_t language, uint32_t id, const uint16_t **text, uint32_t *bytes)
{
    (void)language;
    *text = NULL;
    *bytes = id;
}

static void make_pages(void)
{
    for (int i = 0; i < 4; i++) {
        g_page[i].functions = g_functions;
        g_page[i].list = &g_desc[i];
    }
    for (int r = 0; r < 54; r++) {
        g_f1_rows[r][6] = r == 50 ? 0x3248 : 0x3000u + (uint32_t)r;
        g_programs[r] = g_program[r];
        for (int a = 0; a < 15; a++) {
            g_program[r][a][0] = a == 14 ? 0x3BB : 0x280u + (uint32_t)a;
            g_program[r][a][1] = a % 5 == 0 ? 0x4052CA40 : 7;
        }
    }
    for (int r = 0; r < 25; r++)
        g_f2_buttons[r][6] = 100u + (uint32_t)r;
    g_f2_rows[100][0] = 0x33F;
    g_f2_rows[100][5] = 0x1159;
    g_desc[1] = (Desc){{1, 2}, g_f1_rows, g_programs, 54, {9}};
    g_desc[2] = (Desc){{0}, g_f2_buttons, NULL, 25, {0}};
    g_desc[3] = (Desc){{3, 4}, g_f2_rows, NULL, 120, {8}};
}

/* ---- tests ---- */

static void test_arithmetic(void)
{
    char s[DIAL_LABEL];
    uint32_t tiles[4] = {0xFFF, 0x801, 0, 0x7C0}, back[4];
    uint8_t values[8];

    for (uint32_t count = 1; count < 40; count++) {
        for (uint32_t to = 0; to < count; to++) {
            DialView v = dial_view(count, to);
            uint32_t at = dial_pos(v, count, to);

            assert(v.length == (count < 11 ? count : 11) && v.start < count);
            assert(at < v.length && dial_slot_item(v, count, at) == to);
            if (count > 11)
                assert(at == 5);
            for (uint32_t shown = 0; shown < count; shown++) {
                uint32_t from = dial_from(v, count, shown, to, at);

                assert(from < v.length);
                if (count > 11) {
                    assert((from > at ? from - at : at - from) <= 4);
                    assert(shown == to || from != at);
                } else {
                    assert(from == shown);
                }
            }
        }
    }
    dial_label(s, 0); assert(!strcmp(s, "OFF"));
    dial_label(s, 7); assert(!strcmp(s, "L07"));
    dial_label(s, 99); assert(!strcmp(s, "L99"));
    dial_label(s, 100); assert(!strcmp(s, "L100"));
    dial_label(s, UINT32_MAX); assert(!strcmp(s, "L4294967295"));
    assert(dial_turn(0, 5, 1) == 4 && dial_turn(4, 5, -1) == 0 && dial_turn(2, 5, 1) == 1 && dial_turn(2, 5, -9) == 1);
    assert(dial_turn(0, 5, INT32_MIN) < 5 && dial_turn(0, 5, INT32_MAX) < 5);
    assert(dial_cycle(4, 5, 1) == 0 && dial_cycle(0, 5, -1) == 4 && dial_cycle(1, 5, -12) == 4 && dial_cycle(0, 5, INT32_MIN) < 5);
    dial_pack(tiles, values);
    for (int i = 0; i < 8; i++)
        assert(values[i] < 64);
    dial_unpack(values, back);
    assert(!memcmp(tiles, back, sizeof back));
    assert(!strcmp(dial_name("LUTS\\a\\b.cube"), "b.cube") && !strcmp(dial_name("b.cube"), "b.cube"));
}

static void scan(void)
{
    for (int i = 0; i < 400; i++)
        lut_dial_tick();
}

static void test_catalog(void)
{
    uint32_t all = 1 + (FOLDERS - 1) * FILES, n;
    int before;

    assert(dial_catalog_count() == 0);
    lut_dial_tick();
    assert(g_scans == 1 && dial_catalog_count() == 0);
    scan();
    assert(dial_catalog_count() == all);
    assert(!*dial_catalog_path(0) && !strcmp(dial_catalog_path(1), "LUTS\\A00\\F000.cube"));
    assert(!strcmp(dial_catalog_path(all - 1), "LUTS\\G22\\F044.cube") && !*dial_catalog_path(all + 500));
    for (n = 2; n < all; n++)
        assert(strcmp(dial_catalog_path(n - 1), dial_catalog_path(n)) < 0);
    before = g_scans;
    scan();
    assert(g_scans == before);                   /* nothing more to do */

    g_movie = 1; assert(!dial_catalog_count()); g_movie = 0;
    g_enabled = 0; assert(!dial_catalog_count());
    scan();
    assert(g_scans == before);
    g_enabled = 1;
    g_epoch = 2;                                 /* another card with fewer files */
    g_files = 3;
    assert(!dial_catalog_count());
    lut_dial_tick();
    g_epoch = 3;                                 /* and again in the middle of the scan */
    g_state = PHOTO_SERVICE_BUSY;
    before = g_scans;
    scan();
    assert(g_scans == before);                   /* loading a LUT goes first */
    g_state = PHOTO_SERVICE_NONE;
    scan();
    assert(dial_catalog_count() == 1 + (FOLDERS - 1) * 3);
    g_epoch = 4;
    g_scan_error = 1;
    before = g_scans;
    scan();
    assert(g_scans - before < 6 && !dial_catalog_count());
    g_scan_error = 0;
    scan();
    assert(dial_catalog_count() == 1 + (FOLDERS - 1) * 3);
}

static void open_dial(void)
{
    static const char *levels[11];

    for (int i = 0; i < CELLS; i++)
        g_cells[i] = i == CREATIVE ? (Cell){11, 3, 4, 0, levels} : (Cell){0, 3, 0, 0, NULL};
    lut_dial_install(NULL);
}

static void test_dial(void)
{
    uint8_t record[64] = {0};
    Cell *mono = &g_cells[MONO];
    int selects;

    g_state = PHOTO_SERVICE_NONE;
    g_active[0] = 0;
    open_dial();
    /* Circular viewport around OFF (entry 0 at slot 5, last entries on the left). */
    assert(mono->count == 11 && mono->index == 5 && !strcmp(mono->items[5], "OFF") && !strcmp(mono->items[10], "L05"));
    assert(!strcmp(mono->items[4], "L66"));
    assert(g_cells[CREATIVE].count == 11 && g_cells[CREATIVE].index == 4 && g_cells[CREATIVE].items != mono->items);
    lut_dial_title(0, "native");
    assert(!strcmp(g_title, "LUT OFF"));
    assert(!lut_dial_change(record));

    assert(lut_dial_step(MONO, -7) == 0);        /* quick turn: one signal, one file */
    assert(!strcmp(g_selected, dial_catalog_path(7)) && g_notified == 1);
    assert(lut_dial_change(record) == 1);
    assert(*(uint32_t *)(record + 8) == 2 && record[32] == 1 && record[34] == 5 && record[36] == 11);
    assert(mono->index == record[32]);
    lut_dial_labels();
    assert(mono->index == 5 && !strcmp(mono->items[5], "L07"));
    lut_dial_title(0, "native");
    assert(!strcmp(g_title, "F000.cube"));
    assert(!lut_dial_change(record));

    selects = g_selects;                         /* wraps round across OFF <-> last */
    (void)lut_dial_step(MONO, 7);                /* back to OFF */
    assert(g_selects == selects + 1 && !*g_selected);
    assert(lut_dial_change(record) == 1 && record[32] == 9 && record[34] == 5);
    lut_dial_labels();
    (void)lut_dial_step(MONO, 1);                /* OFF -> last LUT */
    assert(g_selects == selects + 2 && !strcmp(g_selected, dial_catalog_path(dial_catalog_count() - 1)));
    assert(lut_dial_change(record) == 1 && record[32] == 6 && record[34] == 5);
    lut_dial_labels();
    (void)lut_dial_step(MONO, -1);               /* last LUT -> OFF */
    assert(g_selects == selects + 3 && !*g_selected);
    assert(lut_dial_change(record) == 1 && record[32] == 4 && record[34] == 5);
    lut_dial_labels();
    (void)lut_dial_step(MONO, -2);
    assert(lut_dial_change(record));

    open_dial();                                 /* opened again while the file is still loading */
    assert(!strcmp(mono->items[mono->index], "L02"));
    loaded();
    open_dial();
    assert(!strcmp(mono->items[mono->index], "L02"));

    selects = g_selects;                         /* creative ones stay stock */
    assert(lut_dial_step(CREATIVE, 1) == 1 && g_selects == selects);
    g_list.index = CREATIVE;
    lut_dial_title(0, "native");
    assert(!strcmp(g_title, "native") && !lut_dial_change(record) && lut_dial_step(MONO, 1) == 0 && g_selects == selects);
    g_list.index = MONO;

    strcpy(g_active, "LUTS\\gone\\x.cube");      /* a file that is not in the list */
    lut_dial_install(NULL);                      /* also removes what is there from before */
    assert(!mono->items && !mono->count && lut_dial_step(MONO, 1) == 0 && g_selects == selects);
    g_active[0] = 0;
    g_state = PHOTO_SERVICE_ERROR;               /* a bad file: no LUT is in use */
    open_dial();
    assert(mono->items && mono->index == 5 && !strcmp(mono->items[5], "OFF"));
    g_state = PHOTO_SERVICE_NONE;
    g_enabled = 0;
    lut_dial_install(NULL);
    assert(!mono->items);
    g_enabled = 1;
    g_dial_mode = 9;                             /* another dial */
    open_dial();
    assert(!mono->items);
    g_dial_mode = 8;
}

static void test_imenu(void)
{
    uint8_t none[8] = {0}, some[8] = {[0] = 1u << 3, [5] = 1u << 5};     /* bank A tile 4, bank C tile 12 */
    uint32_t words[6] = {0};

    lut_dial_apply(none);
    const uint32_t areas[] = {0x996, 0x991, 0x98F, 0x15B8, 0x15BA, 0x14C2};
    uint32_t row[] = {10, 1, 0x996};
    g_actions[4] = g_actions[7] = 108;
    for (unsigned i = 0; i < 6; i++) {
        row[2] = areas[i];
        for (g_subject = 0; g_subject < 7; g_subject++) {
            assert(lut_dial_tile_icon(4, row) == 0x8110 + 7 * i + g_subject);
            assert(lut_dial_tile_icon(7, row) == lut_dial_tile_icon(4, row));
            assert(!lut_dial_tile_icon(6, row) && !lut_dial_tile_icon(12, row));
        }
        assert(!lut_dial_tile_icon(4, row));
    }
    g_subject = 1;
    g_imenu_mode = 165;
    assert(!lut_dial_tile_icon(4, row));
    g_imenu_mode = 79;
    row[1] = 3;
    assert(!lut_dial_tile_icon(4, row));
    row[1] = 1;
    row[2] = 0x994;
    assert(!lut_dial_tile_icon(4, row));
    g_actions[4] = g_actions[7] = 0;
    g_function[0][3] = g_function[2][11] = 38;
    assert(lut_dial_tile_disabled(1, 79, 3) == 1 && !lut_dial_tile_icon(3, NULL));
    lut_dial_apply(some);
    g_imenu_tile = 3;
    z8_imenu_set_overlay(0x3Fu, 0);
    assert(lut_dial_tile_disabled(1, 79, 3) && !lut_dial_tile_icon(3, NULL) && !lut_dial_tile_title());
    assert(!lut_dial_activate() && !lut_dial_release(0, 3));
    words[1] = 1;
    lut_dial_keys(words);
    assert(words[1] == 1);
    z8_imenu_set_overlay(0xfffu, 1u << 9);
    assert(lut_dial_tile_icon(9, NULL) == lut_dial_icon_lut && !lut_dial_tile_icon(3, NULL));
    z8_imenu_set_overlay(0, 0);
    assert(lut_dial_tile_disabled(1, 79, 3) == 0 && lut_dial_tile_disabled(1, 165, 3) == 1 && lut_dial_tile_disabled(0, 79, 4) == 0);
    assert(lut_dial_tile_icon(3, NULL) == lut_dial_icon_lut && !lut_dial_tile_icon(4, NULL) && lut_dial_tile_title() == PHOTO_SERVICE_TEXT_TITLE);
    g_function[0][4] = 0x1f;                      /* Picture Control tile */
    g_np3_disabled = 1;
    assert(lut_dial_tile_disabled(0, 79, 4) == 1);
    assert(lut_dial_tile_disabled(0, 79, 5) == 0);
    assert(lut_dial_tile_disabled(0, 165, 4) == 0);
    g_np3_disabled = 0;
    assert(lut_dial_tile_disabled(0, 79, 4) == 0);
    g_function[0][4] = 0;
    g_dial_index = 0;

    words[0] = 0x8001; words[1] = 3;             /* OK counts once while it is down, and nobody else sees it */
    g_selects = 0;
    lut_dial_keys(words);
    assert(words[0] == 1 && words[1] == 2 && g_selects == 1 && !strcmp(g_selected, dial_catalog_path(1)));
    words[0] = 0x8000;
    lut_dial_keys(words);
    assert(!words[0] && g_selects == 1);
    lut_dial_keys(words);
    words[4] = (uint32_t)-1; words[5] = (uint32_t)-1;
    lut_dial_keys(words);                        /* round past OFF */
    assert(!words[4] && !words[5] && g_selects == 2 && !strcmp(g_selected, dial_catalog_path(dial_catalog_count() - 1)));
    g_state = PHOTO_SERVICE_ERROR;               /* a bad file does not stop the cycle */
    assert(lut_dial_activate() == 1 && !*g_selected && g_cleared == 1);
    assert(lut_dial_release(0, 3) == 1 && !strcmp(g_selected, dial_catalog_path(1)) && g_cleared == 2);
    assert(!lut_dial_release(1, 3) && !lut_dial_release(0, 4) && !lut_dial_release(0, 0xFFFF));
    loaded();

    g_epoch++;                                   /* no list: nothing is selected, and the keys stay on this tile */
    assert(!dial_catalog_count());
    g_selects = 0;
    words[0] = 0x8000; words[1] = 1; words[4] = 1; words[5] = 1;
    lut_dial_keys(words);
    assert(!words[0] && !words[1] && !words[4] && !words[5] && !g_selects);
    g_epoch--;
    assert(dial_catalog_count());

    words[0] = 0x8000;
    g_top_page = 0x1230000;                      /* other page, other menu, other tile */
    lut_dial_keys(words); assert(words[0] && !lut_dial_activate() && !lut_dial_release(0, 3));
    g_top_page = 0x61F0000;
    g_imenu_mode = 165;
    lut_dial_keys(words); assert(words[0] && !lut_dial_activate() && !lut_dial_tile_icon(3, NULL) && !lut_dial_tile_title());
    g_imenu_mode = 79;
    g_imenu_tile = 4;
    lut_dial_keys(words); assert(words[0] && !lut_dial_activate());
    g_enabled = 0;
    g_imenu_tile = 3;
    lut_dial_keys(words); assert(words[0] && !lut_dial_activate() && !lut_dial_tile_icon(3, NULL));
    g_enabled = 1;

    g_bank = 2;                                  /* each bank has its own tiles */
    assert(!lut_dial_tile_icon(3, NULL) && lut_dial_tile_icon(11, NULL) == lut_dial_icon_lut);
    g_bank = 0;
    g_stores = 0;
    g_function[0][3] = 5;                        /* a stock function was chosen for the tile */
    assert(!lut_dial_tile_icon(3, NULL) && g_stores == 1 && g_stored[0] == 0 && g_stored[5] == 1u << 5);
    g_function[0][3] = 38;
    assert(!lut_dial_tile_icon(3, NULL) && g_stores == 1);
}

static void test_pages(void)
{
    static const uint32_t f1 = 0x1CF0000, other = 0x1F40000;
    const Desc *list;
    const uint64_t (*const *programs)[4];
    int (*const *functions)(void *);
    const uint16_t *text;
    const uint8_t *png;
    uint32_t n;

    make_pages();
    assert(lut_dial_page(2, 0x1D0) == &g_page[1] && g_page[1].list == &g_desc[1]);   /* before the start */
    g_f2_rows[100][5] = 0;                       /* unexpected firmware: all stock */
    lut_dial_start();
    (void)lut_dial_page(2, 0x1D0);
    assert(g_page[1].list == &g_desc[1]);
    g_f2_rows[100][5] = 0x1159;
    lut_dial_start();
    assert(g_page[1].list == &g_desc[1] && lut_dial_page(3, 0x1D0) == NULL && lut_dial_page(2, 0x1D2) == NULL);
    assert(g_page[1].list == &g_desc[1]);
    assert(lut_dial_page(2, 0x101D0) == &g_page[1]);

    list = g_page[1].list;                       /* f1: one more row */
    assert(list != &g_desc[1] && list->count == 55 && list->head[1] == 2 && list->tail[0] == 9);
    assert(!memcmp(list->rows, g_f1_rows, sizeof g_f1_rows));
    {
        const uint32_t *row = (const uint32_t *)list->rows + 54 * 11;

        assert(row[0] == PHOTO_SERVICE_TEXT_TITLE && row[5] == lut_dial_icon_lut && row[6] == PICK_ITEM && row[1] == PHOTO_SERVICE_TEXT_HELP);
    }
    programs = list->actions;
    assert((const void *)programs[49] == g_program[49] && (const void *)programs[50] != g_program[50]);
    for (int a = 0; a < 15; a++) {
        assert(programs[50][a][0] == g_program[50][a][0] && programs[54][a][0] == g_program[50][a][0]);
        assert(programs[50][a][1] == (a % 5 ? 7 : (uintptr_t)dial_pick_none) && programs[54][a][1] == (a % 5 ? 7 : (uintptr_t)dial_pick_select));
    }
    assert(g_program[50][0][1] == 0x4052CA40);

    list = g_page[3].list;                       /* f2: another name for one row */
    assert(list->count == 120 && list->actions == NULL);
    for (int r = 0; r < 120; r++) {
        const uint32_t *row = (const uint32_t *)list->rows + r * 11;

        assert(row[0] == (r == 100 ? lut_dial_text_name : 0) && row[5] == (r == 100 ? lut_dial_icon_both : 0));
    }

    g_bank = 1;                                  /* choose the LUT for a tile, then None */
    g_grid_tile = 6;
    g_stores = 0;
    functions = g_page[1].functions;
    assert(functions != g_functions && functions[0](&g_page[1]) == 1 && g_marks[0] == 0 && g_marks[1] == 0 && functions[4] == refresh);
    assert(dial_pick_select(NULL) == 5 && g_stores == 1 && g_stored[3] == 1);
    g_marks[2] = 1;
    (void)functions[0](&g_page[1]);
    assert(g_marks[1] == 1 && g_marks[2] == 0);
    assert(lut_dial_grid_title(9, &f1) == PHOTO_SERVICE_TEXT_TITLE && lut_dial_grid_title(9, &other) == 9 && lut_dial_grid_title(9, NULL) == 9);
    functions = g_page[0].functions;
    assert(functions[0](&g_page[0]) == 1 && functions[4](&g_page[0]) == 2 && g_widget_icon[6] == lut_dial_icon_lut && !g_widget_icon[5]);
    assert(dial_pick_none(NULL) == 5 && g_stores == 2 && g_stored[3] == 0 && lut_dial_grid_title(9, &f1) == 9);

    g_buttons[4].icon = 0x1159;                  /* f2 pictures */
    g_buttons[5].icon = 0x1160;
    functions = g_page[2].functions;
    assert(functions[4](&g_page[2]) == 2 && g_buttons[4].icon == lut_dial_icon_both && g_buttons[5].icon == 0x1160);
    assert(lut_dial_key_title(0x33F) == lut_dial_text_name && lut_dial_key_title(0x340) == 0x340);

    g_enabled = 0;                               /* the switch goes off: stock tables on the next lookup */
    assert(functions[0](&g_page[2]) == 1 && g_buttons[4].icon == 0x1159 && lut_dial_key_title(0x33F) == 0x33F);
    (void)lut_dial_page(2, 0x1CF);
    for (int i = 0; i < 4; i++)
        assert(g_page[i].list == &g_desc[i] && g_page[i].functions == g_functions);
    assert(dial_pick_select(NULL) == 0);
    g_enabled = 1;
    g_page[3].list = NULL;                       /* somebody else replaced this table: leave it */
    (void)lut_dial_page(2, 0x221);
    assert(!g_page[3].list && g_page[1].list != &g_desc[1]);

    lut_dial_text(1, lut_dial_text_name, &text, &n);
    assert(text && n == 8);
    lut_dial_text(1, 0x1F42, &text, &n);
    assert(!text && n == 0x1F42);
    assert(lut_dial_picture_data(lut_dial_icon_lut, &n, &png) && png && !lut_dial_picture_data(0x8100, &n, &png));
}

int main(void)
{
    test_arithmetic();
    test_catalog();
    test_dial();
    test_imenu();
    test_pages();
    puts("PASS: lut-dial");
    return 0;
}
