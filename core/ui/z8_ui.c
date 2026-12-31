/* SPDX-License-Identifier: GPL-3.0-only
 * Row engine for table-described menu pages. No ROM calls and no state: the
 * controller in ext_menu_ui.c owns the screen, tests run this file as is. */
#include "z8_ui.h"

const Z8UiText z8ui_on      = LABEL4("On", "开启", "開啟", "ON");
const Z8UiText z8ui_off     = LABEL4("Off", "关闭", "關閉", "OFF");
const Z8UiText z8ui_none    = LABEL4("None", "无", "無", "なし");
const Z8UiText z8ui_auto    = LABEL4("Auto", "自动", "自動", "オート");
const Z8UiText z8ui_back    = LABEL4("Back", "返回", "返回", "戻る");
const Z8UiText z8ui_back_up = LABEL4("< Back", "< 返回上一级", "< 返回上一層", "< 戻る");

#define Z8UI_PAGE(id, number, name, source) extern const Z8UiPage z8ui_page_##name;
#define Z8UI_LEGACY(id, number)
#include "pages.def"
#undef Z8UI_PAGE
#undef Z8UI_LEGACY

const Z8UiPage *z8ui_page(uint32_t view) {
    static const Z8UiPage *const pages[] = {
#define Z8UI_PAGE(id, number, name, source) [number] = &z8ui_page_##name,
#define Z8UI_LEGACY(id, number) [number] = NULL,
#include "pages.def"
#undef Z8UI_PAGE
#undef Z8UI_LEGACY
    };
    return view < sizeof(pages) / sizeof(pages[0]) ? pages[view] : NULL;
}

/* ---- text ---------------------------------------------------------------- */
const uint16_t *z8ui_pick(const Z8UiText *text, uint32_t lang) {
    if (lang == EXT_LANG_ZH_CN) return text->sc;
    if (lang == EXT_LANG_ZH_TW) return text->tc;
    if (lang == EXT_LANG_JA)    return text->ja;
    return text->en;
}

void z8ui_begin(Z8UiLine *line, uint32_t lang) {
    line->len = 0u;
    line->buf[0] = 0u;
    line->lang = lang;
}

static void put_char(Z8UiLine *line, uint32_t c) {
    if (line->len >= 62u) return;
    line->buf[line->len++] = (uint16_t)c;
    line->buf[line->len] = 0u;
}

void z8ui_put_wide(Z8UiLine *line, const uint16_t *text) {
    if (text) while (*text) put_char(line, *text++);
}

void z8ui_put_ascii(Z8UiLine *line, const char *text) {
    if (text) while (*text) put_char(line, (uint8_t)*text++);
}

void z8ui_put_u32(Z8UiLine *line, uint32_t value) {
    char digits[10];
    uint32_t n = 0u;
    do { digits[n++] = (char)('0' + value % 10u); value /= 10u; } while (value);
    while (n) put_char(line, (uint8_t)digits[--n]);
}

/* ---- rows ---------------------------------------------------------------- */
static uint32_t field_get(const Z8UiRow *row, const ExtSnapshot *s) {
    const uint8_t *at = (const uint8_t *)s + row->field;
    return row->size == 1u ? *at : *(const uint32_t *)(const void *)at;
}

static void field_set(const Z8UiRow *row, ExtSnapshot *s, uint32_t value) {
    uint8_t *at = (uint8_t *)s + row->field;
    if (row->size == 1u) *at = (uint8_t)value;
    else *(uint32_t *)(void *)at = value;
}

/* Index of the current option. An unknown value counts as "before the first": it is
 * shown as the first option and one press stores that option. */
static uint32_t option_index(const Z8UiRow *row, uint32_t value) {
    uint32_t i = 0u;
    while (i < row->count && row->options[i].value != value) ++i;
    return i < row->count ? i : UINT32_MAX;
}

uint32_t z8ui_checked(const Z8UiRow *row, const ExtSnapshot *s) {
    if (!row->size) return 0;
    if (row->kind == Z8UI_KIND_PICK) return field_get(row, s) == row->arg;
    return row->kind == Z8UI_KIND_TOGGLE && field_get(row, s) != 0;
}

uint32_t z8ui_state(const Z8UiRow *row, const ExtSnapshot *s) {
    return row->state ? row->state(s) : Z8UI_SHOW;
}

uint32_t z8ui_layout(const Z8UiPage *page, const ExtSnapshot *s, uint8_t shown[EXT_CHILD_ROWS]) {
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < page->count && n < EXT_CHILD_ROWS; ++i)
        if (!page->rows[i].lvgl_only && z8ui_state(&page->rows[i], s) != Z8UI_HIDE) shown[n++] = (uint8_t)i;
    return n;
}

void z8ui_format(const Z8UiRow *row, const ExtSnapshot *s, Z8UiLine *line) {
    uint32_t v = row->size ? field_get(row, s) : 0u;
    if (row->kind == Z8UI_KIND_PICK) {
        z8ui_put_ascii(line, v == row->arg ? "* " : "  ");
        z8ui_put(line, row->label);
        return;
    }
    z8ui_put(line, row->label);
    if (!row->value && !row->size) return;
    z8ui_put_ascii(line, ": ");
    if (row->value) row->value(s, line);
    else if (row->kind == Z8UI_KIND_NUMBER) z8ui_put_u32(line, v);
    else if (row->options) {
        uint32_t i = option_index(row, row->kind == Z8UI_KIND_TOGGLE ? !!v : v);
        z8ui_put(line, &row->options[i == UINT32_MAX ? 0u : i].text);
    } else z8ui_put(line, v ? &z8ui_on : &z8ui_off);
}

uint32_t z8ui_press(const Z8UiRow *row, ExtSnapshot *s) {
    if (z8ui_state(row, s) != Z8UI_SHOW) return Z8UI_STAY;
    uint32_t v = row->size ? field_get(row, s) : 0u;
    switch (row->kind) {
    case Z8UI_KIND_BACK:   return Z8UI_LEAVE;
    case Z8UI_KIND_LINK:   return row->arg;
    case Z8UI_KIND_INFO:   return Z8UI_STAY;
    case Z8UI_KIND_TOGGLE: v = !v; break;
    case Z8UI_KIND_NUMBER: v = v >= row->arg && v < row->count ? v + 1u : row->arg; break;
    case Z8UI_KIND_PICK:   v = row->arg; break;
    case Z8UI_KIND_CHOICE: {
        uint32_t next = option_index(row, v) + 1u; /* unknown wraps to 0 */
        v = row->options[next < row->count ? next : 0u].value;
        break;
    }
    default: break; /* ACTION */
    }
    if (row->kind != Z8UI_KIND_ACTION) field_set(row, s, v);
    if (row->apply) row->apply(s);
    return row->kind == Z8UI_KIND_PICK ? Z8UI_LEAVE : Z8UI_STAY;
}

uint32_t z8ui_choices(const Z8UiRow *row, const ExtSnapshot *s, uint32_t *current) {
    uint32_t v = row->size ? field_get(row, s) : 0u;
    if (row->kind == Z8UI_KIND_CHOICE) {
        *current = option_index(row, v);
        return row->count;
    }
    if (row->kind != Z8UI_KIND_NUMBER) return 0u;
    *current = v >= row->arg && v <= row->count ? v - row->arg : UINT32_MAX;
    return row->count - row->arg + 1u;
}

void z8ui_put_choice(const Z8UiRow *row, uint32_t index, Z8UiLine *line) {
    if (row->kind == Z8UI_KIND_NUMBER) z8ui_put_u32(line, row->arg + index);
    else if (index < row->count) z8ui_put(line, &row->options[index].text);
}

void z8ui_select(const Z8UiRow *row, ExtSnapshot *s, uint32_t index) {
    uint32_t current;
    if (z8ui_state(row, s) != Z8UI_SHOW || index >= z8ui_choices(row, s, &current)) return;
    field_set(row, s, row->kind == Z8UI_KIND_NUMBER ? row->arg + index : row->options[index].value);
    if (row->apply) row->apply(s);
}
