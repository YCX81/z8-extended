/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Rows, help and row texts of the menu, with the tables that core/pipeline/features.py generates.
 * The runner builds this twice: without modules, and with MODULES for the four that it names.
 *
 * It includes the camera's part of ext_menu_ui.c, for format_row(). The linker drops what is not called,
 * and nothing here may call a ROM function.
 */
#include <assert.h>
#include <stdio.h>
#define Z8_BIRD_AF
#include "ext_menu_ui.c"
#include "features_card.h"

const ExtMenuDescriptor v71nf_ext_child_desc;
int sq_native_lookup_text(int32_t lang, uint32_t id, const uint16_t **text, uint32_t *bytes) {
    return 0;
}
int z8_sq_is_enabled(void) { return 1; }
const Z8SqG2BtnInfo *z8_sq_g2_btn_info(uint32_t g2_bit) { return NULL; }
uint32_t z8_nf_ptp_status_ui(uint32_t *executions_out) { return 0; }

static const unsigned langs[] = {EXT_LANG_EN, EXT_LANG_ZH_CN, EXT_LANG_ZH_TW, EXT_LANG_JA};

static int is_core_help(const ExtLabel4 *tip) {
    return (uintptr_t)tip >= (uintptr_t)help_labels && (uintptr_t)tip < (uintptr_t)(help_labels + H_COUNT);
}

/* The text of a row. */
static const uint16_t *shown(unsigned view, unsigned feature, unsigned row, unsigned lang) {
    static ExtUiCtx u;
    static WBuf b;
    ExtSnapshot snap = {0};
    u.view = view;
    u.feature = feature;
    memset(&b, 0xA5, sizeof b);
    format_row(&u, &snap, row, lang, &b);
    assert(b.len && b.len <= 62u && !b.buf[b.len]);
    return b.buf;
}

static int same(const uint16_t *a, const uint16_t *b) {
    while (*a && *a == *b) ++a, ++b;
    return *a == *b;
}

static void test_help(void) {
    ExtSnapshot snap = {0};
    unsigned char used[H_COUNT] = {0};
    for (unsigned safe = 0; safe <= 2; ++safe) {
        snap.safe_bypass = !!safe;
        for (unsigned view = 0; view <= VIEW_FEATURE; ++view) {
            unsigned pages = view == VIEW_FEATURE ? z8_feature_menus : 1u;
            for (unsigned feature = 0; feature < pages; ++feature) {
                for (unsigned n = 0; n <= Z8_ENROLL_MAX_UI_PERSONS; ++n) {
                    snap.fp_person_count = n;
                    snap.c64_used_slots = n;
                    unsigned count = view_row_count(view, feature, &snap);
                    assert(count && count <= EXT_CHILD_ROWS);
                    for (unsigned i = 0; i < count; ++i) {
                        const ExtLabel4 *tip = help_for_row(view, feature, i, safe, !n);
                        int module_row = view == VIEW_FEATURE ? i > 0 :
                                         view == VIEW_ROOT && !safe && i >= 8u && i < 8u + z8_feature_menus;
                        assert(tip != &k_help);
                        assert((tip == &help_labels[H_back]) == (view == VIEW_ROOT ? i == count-1 : i == 0));
                        assert(is_core_help(tip) == !module_row);
                        if (!module_row) used[tip - help_labels] = 1;
                        for (unsigned l = 0; l < 4; ++l) assert(*pick4(tip, langs[l]));
                    }
                }
                if (view == VIEW_FEATURE)
                    assert(help_for_row(view, feature, view_row_count(view, feature, &snap), 0, 0) == &k_help);
            }
        }
    }
    assert(help_for_row(VIEW_AF_OPT, 0, 1, 0, 0) == &help_labels[H_bird]);
    assert(help_for_row(VIEW_AF_OPT, 0, 3, 0, 0) == &help_labels[H_follow]);
    assert(help_for_row(VIEW_AF_OPT, 0, 4, 0, 0) == &help_labels[H_scene]);
    assert(help_for_row(VIEW_AF_OPT, 0, 5, 0, 0) == &help_labels[H_style]);
    assert(help_for_row(VIEW_AF_MORE, 0, 1, 0, 0) == &help_labels[H_lock]);
    for (unsigned l = 0; l < 4; ++l) {
        for (unsigned id = 0x1f54; id <= 0x1f5a; ++id) {
            const uint16_t *text;
            uint32_t bytes;
            assert(v71nf_ext_menu_lookup_text(langs[l], id, &text, &bytes));
            assert(bytes && !text[bytes / 2]);
            for (unsigned j = 0; j < H_COUNT; ++j)
                if (pick4(&help_labels[j], langs[l]) == text) used[j] = 1;
        }
        for (unsigned j = 0; j < H_COUNT; ++j)
            assert(used[j] && *pick4(&help_labels[j], langs[l]));
    }
}

/* Gray: the scene with linking on; scene, style, stability and the eye row for birds */
static void test_af_gray(void) {
    ExtSnapshot snap = {0};
    for (unsigned birds = 0; birds < 2; ++birds) {
        for (unsigned link = 0; link < 2; ++link) {
            unsigned main_gray = 0, more_gray = 0;
            snap.af_birds = birds;
            snap.af_follow_subject = link;
            for (unsigned i = 0; i < view_row_count(VIEW_AF_OPT, 0, &snap); ++i)
                main_gray |= (unsigned)af_gray(&snap, af_row(VIEW_AF_OPT, i)) << i;
            for (unsigned i = 0; i < view_row_count(VIEW_AF_MORE, 0, &snap); ++i)
                more_gray |= (unsigned)af_gray(&snap, af_row(VIEW_AF_MORE, i)) << i;
            assert(main_gray == (birds ? 0xf0u : link ? 0x10u : 0u));
            assert(more_gray == (birds ? 0xeu : 0u));
        }
    }
}

/* The fixed rows of the main list stay where they are. Diagnostics and Back follow the modules. */
static void test_main_list(void) {
    ExtSnapshot snap = {0};
    unsigned diag = 8u + z8_feature_menus;
    assert(view_row_count(VIEW_ROOT, 0, &snap) == diag + 2u);
    assert(EXT_ROOT_DIAG_ROW == diag && EXT_ROOT_BACK_ROW == diag + 1u);
    assert(help_for_row(VIEW_ROOT, 0, 7, 0, 0) == &help_labels[H_af]);
    assert(help_for_row(VIEW_ROOT, 0, diag, 0, 0) == &help_labels[H_diag]);
    assert(help_for_row(VIEW_ROOT, 0, diag + 1u, 0, 0) == &help_labels[H_back]);
    for (unsigned l = 0; l < 4; ++l) {
        assert(same(shown(VIEW_ROOT, 0, diag, langs[l]), pick4(&k_r_diag, langs[l])));
        assert(same(shown(VIEW_ROOT, 0, diag + 1u, langs[l]), pick4(&k_back, langs[l])));
    }
    snap.safe_bypass = 1u;                       /* no module rows */
    assert(view_row_count(VIEW_ROOT, 0, &snap) == 4u);
    for (unsigned safe = 1; safe <= 2; ++safe) {
        assert(help_for_row(VIEW_ROOT, 0, 2, safe, 0) == &help_labels[H_diag]);
        assert(help_for_row(VIEW_ROOT, 0, 3, safe, 0) == &help_labels[H_back]);
    }
}

#ifndef MODULES

static void test_modules(void) {
    assert(!z8_feature_count && !z8_feature_menus && !z8_feature_event_count);
    card_format();
    z8_features_load();
    z8_features_reset();
    z8_features_event(Z8_EVENT_START);
    assert(z8_features_save() == 0);
    z8_features_off();
    assert(!card_reads && !card_writes);
}

#else

enum { HS_RATE, VIDEO_DUAL, DX_FX, DX_FX_SIM };  /* the order in the runner, burst-precapture has no menu */

static uint8_t applied[4][2];
void z8_hs_rate_apply(const uint8_t *values) { memcpy(applied[HS_RATE], values, 2); }
void z8_vdc_apply(const uint8_t *values) { memcpy(applied[VIDEO_DUAL], values, 2); }
void dx_fx_apply(const uint8_t *values) { memcpy(applied[DX_FX], values, 2); }
void dx_fx_sim_apply(const uint8_t *values) { memcpy(applied[DX_FX_SIM], values, 2); }

void z8_hs_rate_show_speeds(const uint8_t *values, char out[Z8_FEATURE_TEXT]) {
    memcpy(out, "speeds 00", 10);
    out[7] = (char)('0' + values[0]);
    out[8] = (char)('0' + values[1]);
}
/* As long as it may be, and without its end. */
void z8_hs_rate_show_status(const uint8_t *values, char out[Z8_FEATURE_TEXT]) { memset(out, 'x', Z8_FEATURE_TEXT); }

static void test_modules(void) {
    static const unsigned rows[] = {3, 2, 0, 0};
    static const char *const files[] = {"HSRATE", "VIDEODU", "DXFX", "DXFXSIM"};
    ExtSnapshot snap = {0};

    assert(z8_feature_count == 4u && z8_feature_menus == 4u);
    assert(view_row_count(VIEW_ROOT, 0, &snap) == EXT_CHILD_ROWS);   /* a full list */
    for (unsigned f = 0; f < 4; ++f) {
        assert(!strcmp(z8_features[f].file, files[f]));
        assert(z8_features[f].row_count == rows[f] && view_row_count(VIEW_FEATURE, f, &snap) == 1u + rows[f]);
        assert(help_for_row(VIEW_ROOT, 0, 8u + f, 0, 0) == &z8_features[f].root.help);
        assert(help_for_row(VIEW_FEATURE, f, 0, 0, 0) == &help_labels[H_back]);
        for (unsigned r = 0; r < rows[f]; ++r)
            assert(help_for_row(VIEW_FEATURE, f, 1u + r, 0, 0) == &z8_features[f].rows[r].help);
        for (unsigned l = 0; l < 4; ++l)
            assert(same(shown(VIEW_FEATURE, f, 0, langs[l]), pick4(&k_back_up, langs[l])));
    }

    /* The settings files that earlier builds left on the card. */
    card_format();
    card_put("HSRATE0.CFG", old_hsrate_41, sizeof old_hsrate_41);
    card_put("HSRATE1.CFG", old_hsrate_42, sizeof old_hsrate_42);
    card_put("DXFX0.CFG", old_dxfx_7, sizeof old_dxfx_7);
    z8_features_load();
    assert(!applied[HS_RATE][0] && applied[HS_RATE][1] == 1);
    assert(applied[DX_FX][0] == 1 && !applied[VIDEO_DUAL][0] && !applied[DX_FX_SIM][0]);

    assert(same(shown(VIEW_ROOT, 0, 8, EXT_LANG_EN), u"Burst speed: speeds 01"));
    assert(same(shown(VIEW_ROOT, 0, 9, EXT_LANG_EN), u"Video Dual-Card: Stock"));
    assert(same(shown(VIEW_ROOT, 0, 10, EXT_LANG_EN), u"FX Area with DX Lens: On"));
    assert(same(shown(VIEW_ROOT, 0, 10, EXT_LANG_ZH_CN), u"DX 镜头允许 FX 画幅: 开启"));
    assert(same(shown(VIEW_ROOT, 0, 10, EXT_LANG_ZH_TW), u"DX 鏡頭允許 FX 畫幅: 開啟"));
    assert(same(shown(VIEW_ROOT, 0, 10, EXT_LANG_JA), u"DXレンズでFXを許可: ON"));
    assert(same(shown(VIEW_ROOT, 0, 11, EXT_LANG_JA), u"DX lens test: Off"));
    assert(same(shown(VIEW_FEATURE, HS_RATE, 1, EXT_LANG_EN), u"C30 speed: 30 fps"));
    assert(same(shown(VIEW_FEATURE, HS_RATE, 2, EXT_LANG_EN), u"C120 speed: 140 fps"));
    assert(same(shown(VIEW_FEATURE, HS_RATE, 3, EXT_LANG_EN), u"Status: xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"));

    /* OK on the rows: a page with two settings, then a setting in the main list. */
    z8_features_press(VIDEO_DUAL, &z8_features[VIDEO_DUAL].rows[1]);
    assert(same(shown(VIEW_ROOT, 0, 9, EXT_LANG_EN), u"Video Dual-Card: Custom"));
    assert(same(shown(VIEW_FEATURE, VIDEO_DUAL, 1, EXT_LANG_EN), u"RAW Proxy: Primary"));
    assert(same(shown(VIEW_FEATURE, VIDEO_DUAL, 2, EXT_LANG_EN), u"Standard Video: Both"));
    for (unsigned i = 0; i < 3; ++i) z8_features_press(VIDEO_DUAL, &z8_features[VIDEO_DUAL].rows[0]);
    assert(applied[VIDEO_DUAL][0] == 3 && applied[VIDEO_DUAL][1] == 1);
    assert(same(shown(VIEW_FEATURE, VIDEO_DUAL, 1, EXT_LANG_ZH_CN), u"RAW 代理存储: 不写"));
    z8_features_press(VIDEO_DUAL, &z8_features[VIDEO_DUAL].rows[0]);
    assert(!applied[VIDEO_DUAL][0]);
    z8_features_press(DX_FX, &z8_features[DX_FX].root);
    assert(!applied[DX_FX][0] && same(shown(VIEW_ROOT, 0, 10, EXT_LANG_EN), u"FX Area with DX Lens: Off"));
    z8_features_press(HS_RATE, &z8_features[HS_RATE].root);      /* read only: they open a page or show a state */
    z8_features_press(VIDEO_DUAL, &z8_features[VIDEO_DUAL].root);
    z8_features_press(HS_RATE, &z8_features[HS_RATE].rows[2]);
    assert(applied[VIDEO_DUAL][1] == 1 && z8_features_save() == 2u);
    assert(card_file("VIDEODU1.CFG") && card_file("DXFX1.CFG") && !card_file("DXFXSIM1.CFG"));

    /* Every choice of every setting, in every language: its title, then its text. */
    for (unsigned f = 0; f < 4; ++f) {
        for (unsigned r = 0; r <= rows[f]; ++r) {
            const Z8FeatureRow *row = r ? &z8_features[f].rows[r - 1u] : &z8_features[f].root;
            unsigned view = r ? VIEW_FEATURE : VIEW_ROOT, at = r ? r : 8u + f;
            for (unsigned i = 0; i < row->count; ++i) {
                for (unsigned l = 0; l < 4; ++l) {
                    const uint16_t *text = shown(view, f, at, langs[l]), *t = pick4(&row->title, langs[l]);
                    uint8_t values[Z8_FEATURE_VALUES];
                    while (*t) assert(*text++ == *t++);
                    assert(*text++ == ':' && *text++ == ' ');
                    z8_features_get(f, values);
                    assert(same(text, pick4(&row->choices[values[row->value]], langs[l])));
                }
                z8_features_press(f, row);
            }
        }
    }

    z8_features_off();                           /* the rows show what the camera does */
    assert(same(shown(VIEW_ROOT, 0, 8, EXT_LANG_EN), u"Burst speed: speeds 00"));
    assert(same(shown(VIEW_ROOT, 0, 9, EXT_LANG_EN), u"Video Dual-Card: Stock"));
}

#endif

int main(void) {
    test_help();
    test_af_gray();
    test_main_list();
    test_modules();
    printf("PASS: menu rows, help and row texts with %u modules\n", (unsigned)z8_feature_menus);
    return 0;
}
