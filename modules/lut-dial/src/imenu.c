/* SPDX-License-Identifier: GPL-3.0-only */
/* The photo i-menu tile "Select LUT". A tile that has it is set to None in the camera settings, and the
 * module keeps a bit for it. So the tile is empty without the module, and choosing any stock function for
 * it removes the LUT. All functions run on the GUI task except lut_dial_keys. */
#include "lut_dial.h"

#define GET(id) CALL(0x403EC398, uint32_t, uint32_t)(id)
#define SETTING_BANK   0x06001700u
#define SETTING_TILE   0x1739u   /* function of the first tile of f1, in the bank that is in use */
#define FUNCTION_NONE  38u

#define IMENU_MODE STOCK(uint32_t, 0xA032F82A4)
#define IMENU_TILE STOCK(uint32_t, 0xA032F84D0)  /* the focused one */
#define GRID_TILE  STOCK(uint16_t, 0xA032FA108)
#define IMENU_PHOTO 79u
#define PAGE_F1    0x1CFu

#define KEY_CENTER 0x8000u       /* in word 0 */
#define KEY_OK     1u            /* in word 1 */

static uint32_t g_tiles[DIAL_BANKS];             /* a bit for each tile */
static uint32_t g_bank;                          /* the one used last. lut_dial_keys must not read settings */
static uint32_t g_pressed;

/* The file was read, or there is no card. */
void lut_dial_apply(const uint8_t *values)
{
    uint32_t tiles[DIAL_BANKS];

    dial_unpack(values, tiles);
    for (uint32_t i = 0; i < DIAL_BANKS; i++)
        __atomic_store_n(&g_tiles[i], tiles[i], __ATOMIC_RELEASE);
}

static void set_tile(uint32_t bank, uint32_t tile, int on)
{
    uint32_t bit = 1u << tile, tiles[DIAL_BANKS];
    uint8_t values[DIAL_VALUES];
    uint32_t old = on ? __atomic_fetch_or(&g_tiles[bank], bit, __ATOMIC_ACQ_REL)
                      : __atomic_fetch_and(&g_tiles[bank], ~bit, __ATOMIC_ACQ_REL);

    if (!!(old & bit) == !!on)
        return;
    for (uint32_t i = 0; i < DIAL_BANKS; i++)
        tiles[i] = __atomic_load_n(&g_tiles[i], __ATOMIC_ACQUIRE);
    dial_pack(tiles, values);
    (void)z8_features_store(lut_dial_apply, values);
}

static uint32_t bank_now(void)
{
    uint32_t bank = GET(SETTING_BANK) & 3u;

    __atomic_store_n(&g_bank, bank, __ATOMIC_RELEASE);
    return bank;
}

static int is_bound(uint32_t bank, uint32_t tile)
{
    return tile < DIAL_TILES && (__atomic_load_n(&g_tiles[bank], __ATOMIC_ACQUIRE) >> tile & 1u) && photo_service_enabled();
}

/* Also notices that the tile has got a stock function. */
static int is_bound_now(uint32_t tile)
{
    uint32_t bank;

    if (tile >= DIAL_TILES || !photo_service_enabled())
        return 0;
    bank = bank_now();
    if (!is_bound(bank, tile))
        return 0;
    if (GET(SETTING_TILE + tile) == FUNCTION_NONE)
        return 1;
    set_tile(bank, tile, 0);
    return 0;
}

static uint32_t page_id(void)
{
    const volatile uint32_t *page = CALL(0x403DBDB4, const volatile uint32_t *, void)();

    return page ? *page >> 16 : 0;
}

static int imenu_open(void)
{
    uint32_t id = page_id();

    return IMENU_MODE == IMENU_PHOTO && (id == 0x5D8u || id == 0x61Fu);  /* landscape and portrait */
}

static void cycle(int32_t delta)
{
    uint32_t count = dial_catalog_count(), index = __atomic_load_n(&g_dial_index, __ATOMIC_ACQUIRE), state;

    if (!count || !delta)
        return;
    /* While a LUT loads, count from the one that was chosen, so quick steps add up. The same after an
     * error, or a bad file would stop the cycle. */
    state = photo_service_state();
    if (state == PHOTO_SERVICE_NONE || state == PHOTO_SERVICE_ACTIVE)
        (void)dial_catalog_active(&index);
    index = dial_cycle(index < count ? index : 0, count, delta);
    if (dial_catalog_select(index))
        __atomic_store_n(&g_dial_index, index, __ATOMIC_RELEASE);
}

/* The stock code draws a touched tile bright until it handles the touch. */
static void clear_touch(void)
{
    uintptr_t w = STOCK(uintptr_t, 0xA032F4EE0);

    if (!w)
        w = STOCK(uintptr_t, 0xA032F8168);
    if (IN_RAM(w))
        CALL(0x404CC284, void, uintptr_t)(w);
}

/* ---- the open i-menu ---- */

/* The camera has decoded its keys into words: 0 to 3 are bits, 4 and 5 the steps of both dials. */
void lut_dial_keys(uint32_t *words)
{
    uint32_t ok = (words[0] & KEY_CENTER) || (words[1] & KEY_OK), was = g_pressed;
    int32_t delta = (int32_t)(words[4] + words[5]);

    g_pressed = 0;
    if (!photo_service_enabled() || !imenu_open() || !is_bound(__atomic_load_n(&g_bank, __ATOMIC_ACQUIRE), IMENU_TILE))
        return;
    /* Also without a list: the stock code would give OK and the dials to the first tile. */
    g_pressed = ok;
    if (delta)
        cycle(delta);
    else if (ok && !was)
        cycle(1);
    words[0] &= ~KEY_CENTER;
    words[1] &= ~KEY_OK;
    words[4] = words[5] = 0;
}

/* OK that does not come from a key. Returns 1 if the stock code must not see it. */
uint32_t lut_dial_activate(void)
{
    if (!photo_service_enabled() || !imenu_open() || !is_bound_now(IMENU_TILE))
        return 0;
    cycle(1);
    clear_touch();
    return 1;
}

/* The finger left the widget that it had pressed. Type 0 is a tile. */
uint32_t lut_dial_release(uint32_t type, uint32_t tile)
{
    if (type || !photo_service_enabled() || !imenu_open() || !is_bound_now(tile))
        return 0;
    cycle(1);
    clear_touch();
    return 1;
}

/* The stock code shows a tile set to None in gray. */
uint32_t lut_dial_tile_disabled(uint32_t disabled, uint32_t mode, uint32_t tile)
{
    return mode == IMENU_PHOTO && is_bound_now(tile) ? 0 : disabled;
}

uint32_t lut_dial_tile_icon(uint32_t tile)
{
    return IMENU_MODE == IMENU_PHOTO && is_bound_now(tile) ? lut_dial_icon_lut : 0;
}

uint32_t lut_dial_tile_title(void)
{
    return IMENU_MODE == IMENU_PHOTO && is_bound_now(IMENU_TILE) ? PHOTO_SERVICE_TEXT_TITLE : 0;
}

/* ---- custom setting f1 ---- */

int dial_grid_draw(void *page, int result)
{
    for (uint32_t i = 0; page && i < DIAL_TILES; i++) {
        void *widget;

        if (!is_bound_now(i))
            continue;
        widget = CALL(0x4039E810, void *, uint32_t, void *)(0xA70u + i, (uint8_t *)page + 24);
        if (widget)
            CALL(0x403F1804, void, void *, uint32_t)(widget, lut_dial_icon_lut);
    }
    return result;
}

/* The line below the tiles of f1. `page` is the page on top. */
uint32_t lut_dial_grid_title(uint32_t text, const uint32_t *page)
{
    return page && *page >> 16 == PAGE_F1 && is_bound_now(GRID_TILE) ? PHOTO_SERVICE_TEXT_TITLE : text;
}

/* The list of functions for a tile has opened. Mark our row instead of None if the tile has it. */
void dial_pick_mark(void *page)
{
    uint32_t tile = GRID_TILE;
    int on = is_bound_now(tile), usable = tile < DIAL_TILES;

    if (!photo_service_enabled())
        return;
    CALL(0x403B1ED0, void, void *, uint32_t, uint32_t)(page, g_dial_pick_row, !usable);
    if (!usable)
        return;
    if (on) {
        CALL(0x403B00B8, void, void *, uint32_t, uint32_t)(page, 0x3248u, 0);    /* None */
        CALL(0x403B0048, void, void *, uint32_t)(page, PICK_ITEM);               /* focus */
    }
    CALL(0x403B00B8, void, void *, uint32_t, uint32_t)(page, PICK_ITEM, (uint32_t)on);
}

/* Stock action of the row None */
static int select_none(void *action)
{
    return CALL(0x4052CA40, int, void *)(action);
}

int dial_pick_none(void *action)
{
    uint32_t tile = GRID_TILE;

    if (tile < DIAL_TILES)
        set_tile(bank_now(), tile, 0);
    return select_none(action);
}

int dial_pick_select(void *action)
{
    uint32_t tile = GRID_TILE;
    int result;

    if (tile >= DIAL_TILES || !photo_service_enabled())
        return 0;
    result = select_none(action);
    set_tile(bank_now(), tile, 1);
    return result;
}
