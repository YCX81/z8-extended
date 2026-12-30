// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Native ? help uses the menu's normal view/row selection and restoration.
// Keep both text and index in the shared feature zone.
#define NA_RO __attribute__((section(".negative_help.ro")))
#define NA_HELP(id, en, sc, tc, ja) \
    static const uint16_t film_##id##_en[] NA_RO=u##en; \
    static const uint16_t film_##id##_sc[] NA_RO=u##sc; \
    static const uint16_t film_##id##_tc[] NA_RO=u##tc; \
    static const uint16_t film_##id##_ja[] NA_RO=u##ja;
#include "help.inc"
#undef NA_HELP
enum {
#define NA_HELP(id, en, sc, tc, ja) FILM_##id,
#include "help.inc"
#undef NA_HELP
    FILM_COUNT
};
static const ExtLabel4 film_help[FILM_COUNT] NA_RO={
#define NA_HELP(id, en, sc, tc, ja) [FILM_##id]={film_##id##_en,film_##id##_sc,film_##id##_tc,film_##id##_ja},
#include "help.inc"
#undef NA_HELP
};
static const uint8_t film_main[] NA_RO={
    FILM_mode,FILM_save,FILM_status,FILM_build,FILM_save,FILM_range,FILM_pick,
    FILM_auto,FILM_spot,FILM_hold,FILM_tune,FILM_exit
};
static const uint8_t film_more[] NA_RO={
    FILM_rgb,FILM_roll,FILM_tone,FILM_tone,FILM_tune,FILM_reset,FILM_undo
};
static const uint8_t film_tune[] NA_RO={
    FILM_tune,FILM_tune,FILM_tune,FILM_tune,FILM_tune,FILM_cast,
    FILM_rgb,FILM_rgb,FILM_rgb,FILM_rgb,FILM_meter,FILM_clear
};
_Static_assert(NA_MAIN_ROWS<=EXT_CHILD_ROWS && NA_MORE_ROWS<=EXT_CHILD_ROWS && NA_TUNE_ROWS<=EXT_CHILD_ROWS,"native row capacity");
_Static_assert(sizeof(film_more)==NA_MORE_ROWS-1 && sizeof(film_main)==NA_MAIN_ROWS-1 && sizeof(film_tune)==NA_TUNE_ROWS-1,
               "Negative help row count changed");
#undef NA_RO
