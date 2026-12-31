/* SPDX-License-Identifier: GPL-3.0-only
 * Presses the buttons of the LVGL menu in the real controller: sections, lists of values,
 * the number page, the way back, and which setting is stored at the end.
 * With a file name, every page that comes up is appended there for a preview.
 */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static char g_log[4096];
static int logged(const char *format, ...) {
    va_list args;
    size_t at = strlen(g_log);
    va_start(args, format);
    int n = vsnprintf(g_log + at, sizeof(g_log) - at, format, args);
    va_end(args);
    return n;
}
#define printf logged
#define Z8_UI_LVGL 1
#define Z8_MENU_SIM_MODULES 1
#define main menu_sim_main
#include "menu_sim.c"
#undef main
#undef printf

#include "features_card.h"
#undef LABEL4

const FxNativeDisplayProfile fx_native_display_profile = { 0 };

/* The settings of the modules in this build are only stored. */
void z8_hs_rate_apply(const uint8_t *v) { (void)v; }
void z8_vdc_apply(const uint8_t *v) { (void)v; }
void dx_fx_apply(const uint8_t *v) { (void)v; }
void z8_gf_apply(const uint8_t *v) { (void)v; }
void z8_gf_shutdown(void) {}
void z8_gf_resume(void) {}
void z8_gf_card(void) {}
void z8_gf_tick(void) {}
void dx_fx_sim_apply(const uint8_t *v) { (void)v; }
void z8_extra_demo_apply(const uint8_t *v) { (void)v; }
void z8_hs_rate_show_speeds(const uint8_t *v, char out[Z8_FEATURE_TEXT]) { (void)v; strcpy(out, "30 / 120 fps"); }
void z8_hs_rate_show_status(const uint8_t *v, char out[Z8_FEATURE_TEXT]) { (void)v; strcpy(out, "Ready"); }

/* ---- the host of Z8UI: keeps the page and the focus, draws nothing ---- */
static Z8UiAbiPageProvider g_provider;
static Z8UiAbiPageModel g_model;
static uint32_t g_focus, g_shown = UINT32_MAX, g_alerts;
static int g_opened, g_modal;
static FILE *g_preview;

static size_t to_utf8(char *dst, size_t cap, const uint16_t *src) {
    size_t n = 0u;
    assert(dst && cap && src);
    for (; *src; ++src) {
        uint32_t c = *src, len = c < 0x80u ? 1u : c < 0x800u ? 2u : 3u;
        if (n + len >= cap) break;
        if (len == 1u) dst[n++] = (char)c;
        else {
            dst[n++] = (char)(len == 2u ? 0xc0u | c >> 6 : 0xe0u | c >> 12);
            if (len == 3u) dst[n++] = (char)(0x80u | (c >> 6 & 63u));
            dst[n++] = (char)(0x80u | (c & 63u));
        }
    }
    dst[n] = 0;
    return n;
}
static uint32_t load(uint32_t view, uint32_t focus) {
    memset(&g_model, 0, sizeof(g_model));
    assert(g_provider.build_model(g_provider.user_data, &g_model) == 0);
    assert(g_model.page_id == view && g_model.title[0] | (view == VIEW_ROOT) | (view < 0x100u));
    if (view != g_shown && focus == UINT32_MAX) focus = 0u;
    if (focus != UINT32_MAX) g_focus = focus;
    if (g_focus >= g_model.count) g_focus = g_model.count ? g_model.count - 1u : 0u;
    g_shown = view;
    if (g_preview) {
        fwrite(&g_focus, sizeof(g_focus), 1u, g_preview);
        fwrite(&g_model, sizeof(g_model), 1u, g_preview);
    }
    return 0u;
}
static int h_config(uint32_t view) { (void)view; return 1; }
static uint32_t h_open(void *h, void *p, const Z8UiAbiOutput *o, uint32_t view, uint32_t lang,
                       void (*cb)(void *, void *), void *ud) {
    (void)h; (void)p; (void)o; (void)lang; (void)cb; (void)ud;
    g_opened = 1;
    return load(view, UINT32_MAX);
}
static uint32_t h_sync(void *h, uint32_t view, uint32_t lang, uint32_t focus) {
    (void)h; (void)lang;
    return g_opened ? load(view, focus) : 1u;
}
void *z8_z8ui_shared_host_get(uint32_t lang) { (void)lang; return &g_opened; }
static uint32_t h_close(void *h) { (void)h; g_opened = 0; g_shown = UINT32_MAX; return 0u; }
static uint32_t h_focus(const void *h) { (void)h; return g_focus; }
static int h_modal(const void *h) { (void)h; return g_modal; }
static uint32_t h_provider(void *h, const Z8UiAbiPageProvider *p) { (void)h; g_provider = *p; return 0u; }
static uint32_t h_alert(void *h, const char *t, const char *b) { (void)h; (void)t; assert(b[0]); ++g_alerts; g_modal = 1; return 0u; }
static uint32_t h_input(void *h, const Z8UiAbiPageInput *in) {
    (void)h;
    if (g_modal) { g_modal = in->kind != Z8UI_ABI_IN_OK && in->kind != Z8UI_ABI_IN_BACK; return 0u; }
    int up = in->kind == Z8UI_ABI_IN_UP;
    if (g_model.mode == Z8UI_ABI_PAGE_NUMBER) up = !up;
    if (up && g_focus) --g_focus;
    else if (!up && g_focus + 1u < g_model.count) ++g_focus;
    return 0u;
}
const Z8UiEntryTableAbi z8ui_entry_table = {
    .magic = Z8UI_ENTRY_ABI_MAGIC, .version = Z8UI_ENTRY_ABI_VERSION, .struct_size = (uint32_t)sizeof(Z8UiEntryTableAbi),
    .host_bytes = 64u, .context_bytes = 64u, .backend_bytes = 64u, .controller_bytes = 64u,
    .view_is_config = h_config, .host_open = h_open, .host_sync_state = h_sync, .host_close = h_close,
    .host_get_focus = h_focus, .host_is_modal_open = h_modal, .host_set_provider = h_provider,
    .host_set_alert = h_alert, .host_view_input = h_input, .utf16_to_utf8 = to_utf8,
};

/* ---- the user ---- */
static void key(uint32_t event, uint32_t *target) {
    ExtMenuAction a = { (uint8_t *)&g_page, event, EXT_PARENT_PAGE };
    if (event == UI_LEFT) ext_menu_back_action(&a);
    else if (event == 0x283u || event == 0x284u) ext_menu_nav_action(&a);
    else { a.target = UI_STAY; ext_menu_activate(&a); }
    if (target) *target = a.target;
}
static void go(uint32_t row) {
    for (int guard = 0; g_focus != row; ++guard) {
        assert(guard < 100);
        key((g_focus < row) != (g_model.mode == Z8UI_ABI_PAGE_NUMBER) ? 0x284u : 0x283u, NULL);
    }
}
static void ok(uint32_t row) { go(row); g_log[0] = 0; key(0x286u, NULL); }
static void back(void) {
    uint32_t t, page = g_model.page_id;
    key(UI_LEFT, &t);
    if (t != UI_STAY) { fprintf(stderr, "MENU on page %#x (%s) leaves the menu\n", page, g_model.title); abort(); }
}
static void start(uint32_t lang) {
    h_close(NULL);
    g_modal = 0;
    g_focus = 0u;
    /* As in open_page(), but from the first page on. */
    free((void *)z8_nf_host_ctrl.ext_ui_ctx);
    memset(&z8_nf_host_ctrl, 0, sizeof(z8_nf_host_ctrl));
    memset(&g_page, 0, sizeof(g_page));
    g_page.identity = (EXT_CHILD_PAGE << 16) | 2u;
    g_page.descriptor = (uintptr_t)&v71nf_ext_child_desc;
    g_lang = lang;
    ext_menu_entry(&g_page);
    assert(ui_ctx_get(0)->z8ui_active);
}
static uint32_t row_named(const char *label) {
    for (uint32_t i = 0u; i < g_model.count; ++i) if (!strcmp(g_model.rows[i].label, label)) return i;
    fprintf(stderr, "no row %s on page %#x\n", label, g_model.page_id);
    abort();
}
static void open_named(uint32_t section, const char *label) {
    start(EXT_LANG_EN);
    ok(section - 1u);
    ok(row_named(label));
}
static void pick(const char *row, const char *value, const char *want) {
    uint32_t page = g_model.page_id, at = row_named(row);
    ok(at);
    assert(g_model.page_id == 0x300u + at && !strcmp(g_model.title, row) && g_model.has_back);
    for (uint32_t i = 0u; i < g_model.count; ++i) assert(g_model.rows[i].kind == Z8UI_KIND_PICK && g_model.rows[i].label[0]);
    ok(row_named(value));
    if (!strstr(g_log, want)) { fprintf(stderr, "%s = %s: wanted '%s', got '%s'\n", row, value, want, g_log); abort(); }
    assert(g_model.page_id == page && g_focus == at);
}

/* Every page and every list below a page, in all languages: the texts are there and MENU leads back.
 * A row that closes the menu, such as one that starts the camera, is followed by the same way in again. */
static unsigned g_pages;
static void walk(uint32_t lang, uint8_t *way, unsigned depth) {
    uint32_t page = g_model.page_id, count = g_model.count;
    ++g_pages;
    assert(count && depth < 8u);
    for (uint32_t i = 0u; i < count; ++i) {
        const Z8UiAbiPageRow *r = &g_model.rows[i];
        if (!r->label[0] || strchr(r->label, '>')) {
            fprintf(stderr, "page %#x (%s) row %u: '%s'\n", page, g_model.title, i, r->label);
            abort();
        }
    }
    if (page >= 0x300u) return;
    for (uint32_t i = 0u; i < count; ++i) {
        uint8_t kind = g_model.rows[i].kind;
        if (g_model.rows[i].state || (kind != Z8UI_KIND_LINK && kind != Z8UI_KIND_CHOICE && kind != Z8UI_KIND_NUMBER)) continue;
        ok(i);
        if (!ui_ctx_get(0)->active) {
            start(lang);
            for (unsigned k = 0u; k < depth; ++k) ok(way[k]);
        } else if (g_model.page_id != page) {
            way[depth] = (uint8_t)i;
            walk(lang, way, depth + 1u);
            back();
        }
        if (g_model.page_id != page || g_model.count != count) {
            fprintf(stderr, "row %u of page %#x leads back to page %#x\n", i, page, g_model.page_id);
            abort();
        }
    }
}

int main(int argc, char **argv) {
    if (argc > 1) assert((g_preview = fopen(argv[1], "wb")));
    settings_default();
    card_format();
    z8_features_load();
    g_snap.fs_cfg.film_style = Z8_STYLE_NIKON_ZF;
    g_snap.fs_cfg.zf_intensity = 3u;

    for (unsigned l = 0u; l < 4u; ++l) {
        start(k_langs[l].id);
        uint8_t way[8];
        walk(k_langs[l].id, way, 0u);
    }

    /* Choices are stored only with OK; the list opens on the value that is set. */
    open_named(1u, "Film grain and glow");
    ok(row_named("Film grain"));
    assert(g_model.rows[g_focus].checked);
    back();
    assert(!g_log[0] && g_focus == 0u);
    pick("Film grain", "Off", "film style=0 ");
    pick("Size", "Large", " size=3 ");
    assert(g_model.rows[row_named("Glow style")].state == 1u); /* glow is off */
    ok(row_named("Glow style"));
    assert(g_model.page_id == VIEW_FILMSIM && !g_log[0]);

    /* Strength is a number: up raises it, both ends hold. */
    ok(row_named("Strength"));
    assert(g_model.mode == Z8UI_ABI_PAGE_NUMBER && g_model.count == Z8_ZF_INTENSITY_MAX + 1u && g_focus == 3u && g_model.hint[0]);
    assert(!strcmp(g_model.rows[0].value, "0 Off") && !strcmp(g_model.rows[g_model.count - 1u].value, "6 Strongest"));
    for (int i = 0; i < 9; ++i) key(0x283u, NULL);
    assert(g_focus == Z8_ZF_INTENSITY_MAX);
    key(0x284u, NULL);
    g_log[0] = 0;
    key(0x28bu, NULL);
    assert(strstr(g_log, "strength=5 ") && g_model.page_id == VIEW_FILMSIM && g_focus == row_named("Strength"));

    /* Pages without a row table */
    open_named(1u, "Picture Control slots");
    pick("Number of slots", "9", "c64 limit=9\n");
    pick("Number of slots", "32", "c64 limit=32\n");
    char set[Z8UI_ABI_VALUE_MAX];
    strcpy(set, g_model.rows[row_named("Preferred card")].value);
    pick("Preferred card", set, "card=0\n");
    open_named(2u, "AF strategy");
    pick("Scene", "Sports", "preset=2 ");
    pick("High-detail detection", "Off", "af c2=0\n");
    pick("High-detail detection", "People only", "af c2=3\n");
    pick("High-detail detection", "Auto-area only", "af c2=4\n");
    ok(row_named("Advanced"));
    assert(g_model.page_id == VIEW_AF_MORE);
    back();
    assert(g_model.page_id == VIEW_AF_OPT && g_focus == row_named("Advanced"));
    open_named(2u, "Registered faces");
    pick("Priority", "Leftmost face", "face mode=1 ");
    open_named(2u, "Bird AF");
    assert(g_model.page_id == VIEW_BIRD);
    ok(0u);
    assert(strstr(g_log, "af bird=0\n") && g_model.page_id == VIEW_BIRD);
    ok(1u);
    ok(2u);
    assert(strstr(g_log, "af bird flight=2 "));
    back();
    assert(g_model.page_id == 0x202u && g_focus == row_named("Bird AF"));

    /* A row that turns grey while its list is open closes the list. */
    open_named(1u, "Film grain and glow");
    g_snap.fs_cfg.hdf_level = 1u;
    start(EXT_LANG_EN);
    ok(0u);
    ok(row_named("Film grain and glow"));
    ok(row_named("Glow style"));
    assert(g_model.page_id >= 0x300u);
    g_snap.fs_cfg.hdf_level = 0u;
    render_view(ui_ctx_get(0), (uint8_t *)&g_page, 0, 0);
    assert(g_model.page_id == VIEW_FILMSIM);

    /* Modules */
    open_named(4u, "Gyroflow data");
    assert(g_model.count == 3u && g_model.rows[0].checked);
    ok(2u);
    assert(!strcmp(g_model.rows[row_named("Gyroflow data")].value, "Raw gyro"));

    /* Reset asks first. */
    open_named(5u, "Reset extension settings");
    assert(g_model.count == 2u && g_focus == 0u);
    ok(0u);
    assert(!g_log[0] && !g_alerts && g_model.page_id == 0x205u);
    ok(row_named("Reset extension settings"));
    ok(1u);
    assert(strstr(g_log, "request ") && g_alerts == 1u && g_model.page_id == 0x205u);
    key(0x28bu, NULL);
    assert(!g_modal);

    /* From a section back to the first page, then out of the menu. */
    back();
    assert(g_model.page_id == VIEW_ROOT && g_focus == 4u);
    uint32_t target;
    key(UI_LEFT, &target);
    assert(target == EXT_PARENT_PAGE);

    /* A row of a page keeps its place when it is opened again. */
    start(EXT_LANG_EN);
    ok(3u);
    go(2u);
    back();
    ok(3u);
    assert(g_focus == 2u);

    /* Without a card nothing of the LVGL menu is used. */
    ui_ctx_get(0)->pick_on = 1u;
    g_snap.safe_bypass = g_snap.bypass_reason = 1u;
    render_view(ui_ctx_get(0), (uint8_t *)&g_page, 1, 0);
    assert(!g_opened && !ui_ctx_get(0)->z8ui_active && !ui_ctx_get(0)->section && !ui_ctx_get(0)->pick_on);

    if (g_preview) fclose(g_preview);
    printf("PASS: LVGL menu, %u pages walked in four languages\n", g_pages);
    return 0;
}
