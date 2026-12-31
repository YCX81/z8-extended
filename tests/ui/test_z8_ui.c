/* SPDX-License-Identifier: GPL-3.0-only
 * The row engine on made-up pages, then a check of every real page table. */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "z8_ui.h"

static uint32_t g_applied;
static void apply(ExtSnapshot *s) { (void)s; ++g_applied; }
static uint8_t only_with_live(const ExtSnapshot *s) { return s->live_req ? Z8UI_SHOW : Z8UI_GREY; }
static uint8_t hidden_in_bypass(const ExtSnapshot *s) { return s->safe_bypass ? Z8UI_HIDE : Z8UI_SHOW; }
static void long_value(const ExtSnapshot *s, Z8UiLine *l) { (void)s; for (int i = 0; i < 100; ++i) z8ui_put_ascii(l, "x"); }

static const Z8UiText label = LABEL4("Row", "行", "列", "行");
Z8UI_HELP(help, "h", "h", "h", "h");
static const Z8UiOption options[] = {
    { 9u, LABEL4("Nine", "九", "九", "九") }, { 4u, LABEL4("Four", "四", "四", "四") }
};
static const Z8UiRow rows[] = {
    Z8UI_BACK,
    Z8UI_TOGGLE(label, help, live_mute, apply, .state = only_with_live),
    Z8UI_CHOICE(label, help, live_pb_key, apply, options, .state = hidden_in_bypass),
    Z8UI_NUMBER(label, help, fs_cfg.zf_size, apply, 1, 3),
    Z8UI_PICK(label, help, live_format, apply, 2),
    Z8UI_LINK(label, help, LUT),
    Z8UI_INFO(label, help, .value = long_value),
    Z8UI_ACTION(label, help, apply),
};
static const Z8UiPage page = { rows, sizeof(rows) / sizeof(rows[0]), VIEW_ROOT };

static const char *text(uint32_t row, const ExtSnapshot *s) {
    static char out[64];
    Z8UiLine l;
    z8ui_begin(&l, EXT_LANG_EN);
    z8ui_format(&rows[row], s, &l);
    assert(l.len < 64u && !l.buf[l.len]);
    for (uint32_t i = 0u; i <= l.len; ++i) out[i] = (char)l.buf[i];
    return out;
}

static void engine(void) {
    ExtSnapshot s, before;
    uint8_t shown[EXT_CHILD_ROWS];
    memset(&s, 0, sizeof(s));

    /* grey rows are visible but do nothing */
    before = s;
    assert(z8ui_state(&rows[1], &s) == Z8UI_GREY && z8ui_press(&rows[1], &s) == Z8UI_STAY);
    assert(!g_applied && !memcmp(&s, &before, sizeof(s)));
    s.live_req = 1u;
    assert(!strcmp(text(1, &s), "Row: Off"));
    assert(z8ui_press(&rows[1], &s) == Z8UI_STAY && s.live_mute == 1u && g_applied == 1u);
    assert(!strcmp(text(1, &s), "Row: On"));

    /* hidden rows close the gap */
    assert(z8ui_layout(&page, &s, shown) == 8u && shown[2] == 2u);
    s.safe_bypass = 1u;
    assert(z8ui_layout(&page, &s, shown) == 7u && shown[1] == 1u && shown[2] == 3u);
    s.safe_bypass = 0u;

    /* a stored value that is not an option shows, and moves to, the first one */
    s.live_pb_key = 77u;
    assert(!strcmp(text(2, &s), "Row: Nine"));
    z8ui_press(&rows[2], &s); assert(s.live_pb_key == 9u);
    z8ui_press(&rows[2], &s); assert(s.live_pb_key == 4u && !strcmp(text(2, &s), "Row: Four"));
    z8ui_press(&rows[2], &s); assert(s.live_pb_key == 9u);

    /* 0 and 200 are out of range; neighbours of a one-byte field stay untouched */
    s.fs_cfg.zf_size = 0u;
    before = s;
    for (uint32_t want = 1u; want <= 4u; ++want) {
        z8ui_press(&rows[3], &s);
        assert(s.fs_cfg.zf_size == (want == 4u ? 1u : want));
    }
    s.fs_cfg.zf_size = 200u; z8ui_press(&rows[3], &s); assert(s.fs_cfg.zf_size == 1u);
    s.fs_cfg.zf_size = before.fs_cfg.zf_size;
    assert(!memcmp(&s, &before, sizeof(s)));

    /* the same rows as a list of values */
    uint32_t current = 0u;
    s.live_pb_key = 77u;
    assert(z8ui_choices(&rows[2], &s, &current) == rows[2].count && current == UINT32_MAX);
    z8ui_select(&rows[2], &s, 1u);
    assert(s.live_pb_key == 4u && z8ui_choices(&rows[2], &s, &current) && current == 1u);
    z8ui_select(&rows[2], &s, rows[2].count);
    assert(s.live_pb_key == 4u);
    assert(z8ui_choices(&rows[3], &s, &current) == 3u && current == UINT32_MAX);
    z8ui_select(&rows[3], &s, 2u);
    assert(s.fs_cfg.zf_size == 3u && z8ui_choices(&rows[3], &s, &current) == 3u && current == 2u);
    assert(!z8ui_choices(&rows[5], &s, &current) && !z8ui_choices(&rows[6], &s, &current));

    assert(!strcmp(text(4, &s), "  Row"));
    assert(z8ui_press(&rows[4], &s) == Z8UI_LEAVE && s.live_format == 2u);
    assert(!strcmp(text(4, &s), "* Row"));
    assert(z8ui_press(&rows[5], &s) == VIEW_LUT && z8ui_press(&rows[0], &s) == Z8UI_LEAVE);
    assert(strlen(text(6, &s)) == 62u);

    g_applied = 0u;
    before = s;
    assert(z8ui_press(&rows[6], &s) == Z8UI_STAY && !g_applied);
    assert(z8ui_press(&rows[7], &s) == Z8UI_STAY && g_applied == 1u);
    assert(!memcmp(&s, &before, sizeof(s)));

    /* a long page stops at the last native row */
    static Z8UiRow many[EXT_CHILD_ROWS + 3u];
    const Z8UiPage tall = { many, EXT_CHILD_ROWS + 3u, VIEW_ROOT };
    assert(z8ui_layout(&tall, &s, shown) == EXT_CHILD_ROWS);
    assert(!z8ui_page(Z8UI_VIEW_COUNT) && !z8ui_page(~0u) && !z8ui_page(VIEW_C64));
}

static int g_bad;
#define CHECK(cond, why) do { if (!(cond)) { fprintf(stderr, "page %s row %u: %s\n", name, i, why); g_bad = 1; } } while (0)
static int text_ok(const Z8UiText *t) { return t && t->en && *t->en && t->sc && *t->sc && t->tc && *t->tc && t->ja && *t->ja; }

static void check_page(const char *name, uint32_t number) {
    const Z8UiPage *p = z8ui_page(number);
    uint32_t i = 0u, leaves = 0u;
    CHECK(p && p->count, "no rows");
    if (!p) return;
    for (; i < p->count; ++i) {
        const Z8UiRow *r = &p->rows[i];
        const int setting = r->kind == Z8UI_KIND_TOGGLE || r->kind == Z8UI_KIND_CHOICE ||
                            r->kind == Z8UI_KIND_NUMBER || r->kind == Z8UI_KIND_PICK;
        leaves += r->kind == Z8UI_KIND_BACK;
        CHECK(r->kind <= Z8UI_KIND_PICK, "unknown kind");
        CHECK(text_ok(r->label), "label missing in a language");
        CHECK(r->kind == Z8UI_KIND_BACK || text_ok(r->help), "? text missing in a language");
        CHECK(!r->size || r->size == 1u || r->size == 4u, "field must be 1 or 4 bytes");
        CHECK(!setting || r->size, "setting without a field");
        CHECK(!setting || r->apply, "setting is never handed to its module");
        CHECK(r->kind != Z8UI_KIND_ACTION || r->apply, "action does nothing");
        CHECK(r->kind != Z8UI_KIND_CHOICE || (r->options && r->count >= 2u), "choice needs two options");
        CHECK(r->kind != Z8UI_KIND_NUMBER || r->arg < r->count, "number needs min < max");
        CHECK(r->kind != Z8UI_KIND_LINK || r->arg < Z8UI_VIEW_COUNT, "link to a page that does not exist");
        const uint32_t options = r->kind == Z8UI_KIND_NUMBER ? 2u : r->count; /* a number names its ends */
        for (uint32_t k = 0u; r->options && k < options; ++k) {
            CHECK(text_ok(&r->options[k].text), "option text missing in a language");
            CHECK(r->size != 1u || r->options[k].value <= 0xffu, "option does not fit the field");
            for (uint32_t j = 0u; j < k; ++j) CHECK(r->options[j].value != r->options[k].value, "two options with one value");
        }
    }
    CHECK(leaves, "no way back: add Z8UI_BACK");
}

int main(void) {
    engine();
#define Z8UI_PAGE(id, number, name, source) check_page(#id, number);
#define Z8UI_LEGACY(id, number)
#include "pages.def"
#undef Z8UI_PAGE
#undef Z8UI_LEGACY
    if (!g_bad) puts("z8_ui: engine and page tables ok");
    return g_bad;
}
