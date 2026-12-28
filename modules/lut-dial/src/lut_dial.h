/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * lut-dial: LUTs on the front dial while the Picture Control button is held, and on an i-menu tile.
 *
 * catalog.c  the list of all LUT files of the card, read in the background
 * dial.c     the stock Picture Control dial
 * imenu.c    the i-menu tile, its picker and where it is stored
 * pages.c    changes to the f1 and f2 pages
 * hooks.S    entries in the middle of stock functions
 *
 * All of it is inactive, and the pages have their stock tables, while the LUT master switch is off.
 */
#ifndef LUT_DIAL_H
#define LUT_DIAL_H

#include <stddef.h>
#include <stdint.h>
#include "z8_features.h"
#include "../../lut-3d/lut_menu/photo_service.h"
#include "lut_dial_logic.h"

/* Stock functions and variables. The host test replaces these three. */
#ifndef CALL
#define CALL(address, result, ...) ((result (*)(__VA_ARGS__))(uintptr_t)UINT64_C(address))
#define STOCK(type, address) (*(const volatile type *)(uintptr_t)UINT64_C(address))
#define IN_RAM(p) ((p) >= UINT64_C(0xA00000000) && (p) < UINT64_C(0xA40000000) && !((p) & 7u))
#endif

#define PICK_ITEM 0x3013u        /* item ID of the new row of the f1 list. face-priority has 0x3012 */

/* Names from module.json. The builder assigns the numbers. */
extern const uint32_t lut_dial_text_name, lut_dial_text_help, lut_dial_icon_lut, lut_dial_icon_both;

/* ---- catalog.c ---- */
/* Entries including OFF, which is entry 0. 0 while the list is not complete or not of this card, while the
 * LUT switch is off and in movie mode. */
uint32_t dial_catalog_count(void);
/* The path of an entry. It stays valid, but a new card can change the text. */
const char *dial_catalog_path(uint32_t n);
/* Finds the entry of the LUT in use, which is OFF for none. Returns 0 if the list does not have it. */
int dial_catalog_active(uint32_t *n);
/* Load an entry in the background. */
int dial_catalog_select(uint32_t n);

/* ---- dial.c ---- */
extern uint32_t g_dial_index;    /* the last selected entry. Atomic */

/* ---- imenu.c ---- */
int dial_grid_draw(void *page, int result);
void dial_pick_mark(void *page);
int dial_pick_none(void *action);
int dial_pick_select(void *action);

/* ---- pages.c ---- */
extern uint32_t g_dial_pick_row; /* row of the new entry in the f1 list */

#endif /* LUT_DIAL_H */
