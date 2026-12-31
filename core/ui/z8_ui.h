/* SPDX-License-Identifier: GPL-3.0-only
 * Menu pages as tables. A page is one const array of rows; the framework counts,
 * draws, greys, explains (?) and operates them. Guide: docs/ui-framework.md
 *
 * Everything here is .rodata and scalar code: no writable globals, no card I/O.
 * Callbacks run on the GUI thread and must not block. */
#ifndef Z8_UI_H
#define Z8_UI_H

#include "ext_menu.h"
#include "z8_features.h"

/* ---- text ---------------------------------------------------------------- */
typedef Z8Text Z8UiText;

#define LABEL4(en_, sc_, tc_, ja_) { u##en_, u##sc_, u##tc_, u##ja_ }

/* Text of the ? key. Kept in the language banks, away from the menu code. */
#define Z8UI_HELP(name, en_, sc_, tc_, ja_) \
    static const uint16_t name##_en[] __attribute__((section(".menu_help.en"))) = u##en_; \
    static const uint16_t name##_sc[] __attribute__((section(".menu_help.sc"))) = u##sc_; \
    static const uint16_t name##_tc[] __attribute__((section(".menu_help.tc"))) = u##tc_; \
    static const uint16_t name##_ja[] __attribute__((section(".menu_help.ja"))) = u##ja_; \
    static const Z8UiText name __attribute__((section(".menu_help.index"))) = \
        { name##_en, name##_sc, name##_tc, name##_ja }

extern const Z8UiText z8ui_on, z8ui_off, z8ui_none, z8ui_auto, z8ui_back, z8ui_back_up;

/* One row of text while it is being put together. Overlong text is cut, never written past the end. */
typedef struct {
    uint16_t buf[64];
    uint32_t len;
    uint32_t lang;
} Z8UiLine;

const uint16_t *z8ui_pick(const Z8UiText *text, uint32_t lang);
void z8ui_begin(Z8UiLine *line, uint32_t lang);
void z8ui_put_wide(Z8UiLine *line, const uint16_t *text);
void z8ui_put_ascii(Z8UiLine *line, const char *text);
void z8ui_put_u32(Z8UiLine *line, uint32_t value);
static inline void z8ui_put(Z8UiLine *line, const Z8UiText *text) { z8ui_put_wide(line, z8ui_pick(text, line->lang)); }

/* ---- rows ---------------------------------------------------------------- */
typedef struct {
    uint32_t value;
    Z8UiText text;
} Z8UiOption;

enum Z8UiKind {
    Z8UI_KIND_BACK,    /* leave the page */
    Z8UI_KIND_LINK,    /* open page .arg */
    Z8UI_KIND_INFO,    /* nothing to press */
    Z8UI_KIND_ACTION,  /* run .apply */
    Z8UI_KIND_TOGGLE,  /* 0 <-> 1 */
    Z8UI_KIND_CHOICE,  /* next of .options */
    Z8UI_KIND_NUMBER,  /* .arg .. .count, then .arg again. .options: names of the lowest and the highest value */
    Z8UI_KIND_PICK     /* store .arg and leave: one row per choice, the current one has a star */
};

enum Z8UiState { Z8UI_SHOW, Z8UI_GREY, Z8UI_HIDE };

typedef struct {
    const Z8UiText   *label;
    const Z8UiText   *help;                              /* NULL only for BACK */
    const Z8UiOption *options;                           /* NULL shows On / Off */
    /* A setting row has already stored its new value in this private copy.
     * Fix up dependent fields here, then hand the copy to the module's ext_cfg_apply_*. */
    void    (*apply)(ExtSnapshot *s);
    void    (*value)(const ExtSnapshot *s, Z8UiLine *l);  /* text after "label: "; replaces the field */
    uint8_t (*state)(const ExtSnapshot *s);              /* enum Z8UiState; NULL is always SHOW */
    uint16_t field;                                      /* offset in ExtSnapshot */
    uint8_t  size;                                       /* 1 or 4; 0 is no field */
    uint8_t  kind, arg, count;
    uint8_t  section;                                    /* on the first page: 1..5, see Z8UI_SECTIONS */
    uint8_t  lvgl_only;                                  /* the list of the stock menu leaves this row out */
} Z8UiRow;

#define Z8UI_SECTIONS 5u /* look, focus, shooting, video, system */

#define Z8UI_FIELD(member) \
    .field = offsetof(ExtSnapshot, member), .size = sizeof(((ExtSnapshot *)0)->member)
#define Z8UI_OPTIONS(array) \
    .options = (array), .count = sizeof(array) / sizeof((array)[0])

/* Trailing arguments are extra designated members, e.g. .state = only_when_on */
#define Z8UI_BACK \
    { .kind = Z8UI_KIND_BACK, .label = &z8ui_back_up }
#define Z8UI_LINK(label_, help_, page_, ...) \
    { .kind = Z8UI_KIND_LINK, .label = &(label_), .help = &(help_), .arg = VIEW_##page_, __VA_ARGS__ }
#define Z8UI_INFO(label_, help_, ...) \
    { .kind = Z8UI_KIND_INFO, .label = &(label_), .help = &(help_), __VA_ARGS__ }
#define Z8UI_ACTION(label_, help_, apply_, ...) \
    { .kind = Z8UI_KIND_ACTION, .label = &(label_), .help = &(help_), .apply = (apply_), __VA_ARGS__ }
#define Z8UI_TOGGLE(label_, help_, member_, apply_, ...) \
    { .kind = Z8UI_KIND_TOGGLE, .label = &(label_), .help = &(help_), Z8UI_FIELD(member_), .apply = (apply_), __VA_ARGS__ }
#define Z8UI_CHOICE(label_, help_, member_, apply_, options_, ...) \
    { .kind = Z8UI_KIND_CHOICE, .label = &(label_), .help = &(help_), Z8UI_FIELD(member_), .apply = (apply_), Z8UI_OPTIONS(options_), __VA_ARGS__ }
#define Z8UI_NUMBER(label_, help_, member_, apply_, min_, max_, ...) \
    { .kind = Z8UI_KIND_NUMBER, .label = &(label_), .help = &(help_), Z8UI_FIELD(member_), .apply = (apply_), .arg = (min_), .count = (max_), __VA_ARGS__ }
#define Z8UI_PICK(label_, help_, member_, apply_, value_, ...) \
    { .kind = Z8UI_KIND_PICK, .label = &(label_), .help = &(help_), Z8UI_FIELD(member_), .apply = (apply_), .arg = (value_), __VA_ARGS__ }

/* ---- pages --------------------------------------------------------------- */
enum Z8UiView {
#define Z8UI_PAGE(id, number, name, source) VIEW_##id = number,
#define Z8UI_LEGACY(id, number) VIEW_##id = number,
#include "pages.def"
#undef Z8UI_PAGE
#undef Z8UI_LEGACY
};
enum {
    Z8UI_VIEW_COUNT = 0
#define Z8UI_PAGE(id, number, name, source) + 1
#define Z8UI_LEGACY(id, number) + 1
#include "pages.def"
#undef Z8UI_PAGE
#undef Z8UI_LEGACY
};

typedef struct {
    const Z8UiRow *rows;
    uint8_t count, parent;
} Z8UiPage;

#define Z8UI_DEFINE_PAGE(name, parent_, rows_) \
    const Z8UiPage z8ui_page_##name = { (rows_), sizeof(rows_) / sizeof((rows_)[0]), VIEW_##parent_ }; \
    _Static_assert(sizeof(rows_) / sizeof((rows_)[0]) <= 32u, "page " #name " is too long: split it")

/* ---- used by the controller (ext_menu_ui.c) and the tests ----------------- */
enum { Z8UI_STAY = 0x100u, Z8UI_LEAVE = 0x101u }; /* anything smaller is a page to open */

const Z8UiPage *z8ui_page(uint32_t view);            /* NULL for a legacy view */
/* Which rows are on screen now. shown[n] is the table index of display row n. */
uint32_t z8ui_layout(const Z8UiPage *page, const ExtSnapshot *s, uint8_t shown[EXT_CHILD_ROWS]);
uint32_t z8ui_checked(const Z8UiRow *row, const ExtSnapshot *s);
uint32_t z8ui_state(const Z8UiRow *row, const ExtSnapshot *s);
void     z8ui_format(const Z8UiRow *row, const ExtSnapshot *s, Z8UiLine *line);
uint32_t z8ui_press(const Z8UiRow *row, ExtSnapshot *s);
/* The values of a CHOICE or NUMBER row as a list. Returns how many there are, 0 for any other
 * row, and which one is set (UINT32_MAX: none of them). */
uint32_t z8ui_choices(const Z8UiRow *row, const ExtSnapshot *s, uint32_t *current);
void     z8ui_put_choice(const Z8UiRow *row, uint32_t index, Z8UiLine *line);
void     z8ui_select(const Z8UiRow *row, ExtSnapshot *s, uint32_t index);

#endif /* Z8_UI_H */
