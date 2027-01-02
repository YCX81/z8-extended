/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Rows, help and row texts of the menu, with the tables that core/pipeline/features.py generates.
 * The runner exercises empty, full and two-page menus.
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
    ExtSnapshot snap = {.af_master_on = 1};
    unsigned char used[H_COUNT] = {0};
    used[H_extensions] = !EXT_HAS_MORE;
    for (unsigned safe = 0; safe <= 2; ++safe) {
        snap.safe_bypass = !!safe;
        for (unsigned view = 0; view <= VIEW_MORE; ++view) {
            if (view == VIEW_LIVE_FORMAT || view == VIEW_OPTIONS || (view == VIEW_MORE && (safe || !EXT_HAS_MORE))) continue;
            unsigned pages = view == VIEW_FEATURE ? z8_feature_menus : 1u;
            for (unsigned feature = 0; feature < pages; ++feature) {
                for (unsigned n = 0; n <= Z8_ENROLL_MAX_UI_PERSONS; ++n) {
                    snap.fp_person_count = n;
                    snap.c64_used_slots = n;
                    unsigned count = view_row_count(view, feature, &snap);
                    if (view == VIEW_FEATURE && !z8_features[feature].row_count) continue;
                    assert(count && count <= EXT_CHILD_ROWS);
                    for (unsigned i = 0; i < count; ++i) {
                        uint32_t key = menu_key(view, i, &snap);
                        const ExtLabel4 *tip = help_for_row(view, feature, key, safe, !n);
                        int module_row = view == VIEW_BIRD || (view == VIEW_AF_OPT && key == 14u) ||
                                         view == VIEW_FEATURE || view == VIEW_MORE ||
                                         (view == VIEW_ROOT && !safe && key >= 8u && key < 8u + z8_feature_menus);
                        assert(tip != &k_help);
                        assert(tip != &help_labels[H_back]);
                        assert(is_core_help(tip) == !module_row);
                        if (!module_row) used[tip - help_labels] = 1;
                        for (unsigned l = 0; l < 4; ++l) assert(*pick4(tip, langs[l]));
                    }
                }
                if (view == VIEW_FEATURE)
                    assert(help_for_row(view, feature, 1u + view_row_count(view, feature, &snap), 0, 0) == &k_help);
            }
        }
    }
    assert(help_for_row(VIEW_AF_OPT, 0, 13, 0, 0) == &help_labels[H_bird]);
    assert(help_for_row(VIEW_AF_OPT, 0, 11, 0, 0) == &help_labels[H_follow]);
    assert(help_for_row(VIEW_AF_OPT, 0, 2, 0, 0) == &help_labels[H_scene]);
    assert(help_for_row(VIEW_AF_OPT, 0, 8, 0, 0) == &help_labels[H_style]);
    assert(help_for_row(VIEW_AF_MORE, 0, 3, 0, 0) == &help_labels[H_lock]);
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

static void test_setting_lists(void) {
    ExtSnapshot s = {.af_bird_on = 1, .af_c2_hd_mode = Z8_AF_C2_PEOPLE};
    WBuf b;
    ExtOptions options;
    ExtUiCtx u = {.view = VIEW_AF_OPT};
    for (unsigned birds = 0; birds <= 1; ++birds)
        for (unsigned master = 0; master <= 1; ++master)
            for (unsigned link = 0; link <= 1; ++link) {
                s.af_birds = birds;
                s.af_master_on = master;
                s.af_follow_subject = link;
                unsigned count = view_row_count(u.view, 0, &s);
                assert(count == (birds ? 2 : !master ? 4 : link ? 7 : 8));
                unsigned mask = 0;
                for (unsigned i = 0; i < count; ++i) {
                    unsigned id = menu_key(u.view, i, &s);
                    assert(!(mask & (1u << id)));
                    mask |= 1u << id;
                    format_row(&u, &s, id, EXT_LANG_ZH_CN, &b);
                    assert(b.len && (!!b.arrow != !!b.toggle));
                    if (!i) assert(id == 13 && b.toggle == 2);
                }
                assert(!!(mask & (1u << 2)) == (!birds && master && !link));
                assert(!!(mask & (1u << 12)) == !birds);
            }
    assert(row_options(VIEW_AF_OPT, 0, 0, 12, &s, &options));
    assert(options.count == 4 && options.selected == 2 && c2_modes[2] == Z8_AF_C2_PEOPLE);
    for (unsigned i = 0; i < options.count; i++) assert(c2_modes[i] != Z8_AF_C2_RETIRED);
    assert(view_row_count(VIEW_FILMSIM, 0, &s) == 8);
    assert(help_for_row(VIEW_FILMSIM, 0, 7, 0, 0) == &help_labels[H_flive]);
    assert(help_for_row(VIEW_FILMSIM, 0, 8, 0, 0) == &help_labels[H_preview]);
    assert(help_for_row(VIEW_DIAG, 0, 6, 0, 0) == &help_labels[H_test]);
    assert(c64_del_layout(0, 0, NULL, NULL, NULL, NULL) == 1);
    assert(c64_del_layout(110, 1, NULL, NULL, NULL, NULL) == 12);
    s.af_birds = 0;
    s.af_follow_subject = 0;
    for (unsigned view = 0; view < VIEW_OPTIONS; ++view) {
        for (unsigned i = 0; i < view_row_count(view, 0, &s); ++i) {
            unsigned id = menu_key(view, i, &s);
            if (!row_options(view, 0, 0, id, &s, &options)) continue;
            assert(options.selected < options.count && options.count >= 2);
            u.view = VIEW_OPTIONS;
            u.options = options;
            for (unsigned j = 0; j < options.count; ++j)
                for (unsigned l = 0; l < 4; ++l) {
                    format_row(&u, &s, j, langs[l], &b);
                    assert(b.len && !b.toggle && !b.arrow);
                    assert(same(b.buf, pick4(option_label(&options, j), langs[l])));
                }
        }
    }
}

static void test_row_summaries(void) {
    ExtSnapshot snap = {.live_format = 1};
    ExtUiCtx u = {.view = VIEW_LIVE};
    WBuf b;
    ExtOptions options;
    assert(row_options(VIEW_LIVE, 0, 0, 2, &snap, &options));
    assert(same(pick4(option_label(&options, 1), EXT_LANG_EN), u"Android Motion Photo"));
    for (unsigned l = 0; l < 4; ++l) {
        u.view = VIEW_LIVE;
        format_row(&u, &snap, 2, langs[l], &b);
        fit_summary(&b);
        assert(b.arrow && !b.toggle && b.split && same(b.buf + b.split + 2, u"Android"));
        u.view = VIEW_FACEPRIO;
        format_row(&u, &snap, 6, langs[l], &b);
        fit_summary(&b);
        assert(b.arrow && !b.toggle && b.split);
        u.view = VIEW_ROOT;
        format_row(&u, &snap, 7, langs[l], &b);
        assert(b.arrow && !b.toggle && !b.split);
    }
    wb_kv_a(&b, &k_lt_cur, "A long file name filling the entire available text buffer beyond the limit", EXT_LANG_EN);
    fit_summary(&b);
    assert(b.split && b.len <= 31 && same(b.buf + b.len - 3, u"..."));
    wb_kv_a(&b, &k_lt_cur, "A very long option which belongs on its own page", EXT_LANG_EN);
    b.arrow = 1;
    fit_summary(&b);
    assert(b.arrow && !b.split && same(b.buf, k_lt_cur.en));

    assert(view_row_count(VIEW_LIVE, 0, &snap) == 5);
    assert(view_row_count(VIEW_SQ, 0, &snap) == 5);
    assert(view_row_count(VIEW_AF_MORE, 0, &snap) == 5);
    assert(view_row_count(VIEW_FACEPRIO, 0, &snap) == 8);
    unsigned n = view_row_count(VIEW_DIAG, 0, &snap);
    assert(n == 11 && menu_key(VIEW_DIAG, n-1, &snap) == 5);
    assert(help_for_row(VIEW_DIAG, 0, menu_key(VIEW_DIAG, n-3, &snap), 0, 0) == &help_labels[H_log]);
    snap.safe_bypass = 1;
    assert(view_row_count(VIEW_DIAG, 0, &snap) == 4);
    for (unsigned i = 0; i < 4; ++i) assert(menu_key(VIEW_DIAG, i, &snap) == i+1);
}

static void test_main_list(void) {
    ExtSnapshot snap = {0};
    unsigned diag = 8u + z8_feature_menus;
    unsigned count = view_row_count(VIEW_ROOT, 0, &snap);
    assert(count == (EXT_HAS_MORE ? EXT_CHILD_ROWS : diag + 1u));
    assert(menu_key(VIEW_ROOT, count - 1, &snap) == diag);
    unsigned visited = 0;
    for (unsigned i = 8u; i + 1u < count; ++i) {
        unsigned key = menu_key(VIEW_ROOT, i, &snap);
        if (key == EXT_MORE_KEY) {
            assert(EXT_HAS_MORE && i == 13u);
            assert(help_for_row(VIEW_ROOT, 0, key, 0, 0) == &help_labels[H_extensions]);
            for (unsigned l = 0; l < 4; ++l)
                assert(same(shown(VIEW_ROOT, 0, key, langs[l]), pick4(&k_more, langs[l])));
            continue;
        }
        assert(key == 8u + visited && module_parent(visited) == VIEW_ROOT);
        visited++;
    }
    unsigned more = view_row_count(VIEW_MORE, 0, &snap);
    assert(more <= EXT_CHILD_ROWS && !!more == EXT_HAS_MORE);
    for (unsigned i = 0; i < more; ++i) {
        unsigned key = menu_key(VIEW_MORE, i, &snap);
        assert(key == 8u + visited && module_parent(visited) == VIEW_MORE);
        assert(help_for_row(VIEW_MORE, 0, key, 0, 0) == &z8_features[visited].root.help);
        for (unsigned l = 0; l < 4; ++l) shown(VIEW_MORE, 0, key, langs[l]);
        visited++;
    }
    assert(visited == z8_feature_menus);
    assert(EXT_ROOT_DIAG_ROW == diag);
    assert(help_for_row(VIEW_ROOT, 0, 7, 0, 0) == &help_labels[H_af]);
    assert(help_for_row(VIEW_ROOT, 0, diag, 0, 0) == &help_labels[H_diag]);
    for (unsigned l = 0; l < 4; ++l) {
        assert(same(shown(VIEW_ROOT, 0, diag, langs[l]), pick4(&k_r_diag, langs[l])));
    }
    snap.safe_bypass = 1u;                       /* no module rows */
    assert(view_row_count(VIEW_ROOT, 0, &snap) == 3u);
    assert(!view_row_count(VIEW_MORE, 0, &snap));
    for (unsigned safe = 1; safe <= 2; ++safe) {
        assert(help_for_row(VIEW_ROOT, 0, 2, safe, 0) == &help_labels[H_diag]);
    }
}

#ifdef OVERFLOW
void demo_apply(const uint8_t *values) { (void)values; }
static void test_modules(void) {
    ExtSnapshot snap = {0};
    ExtUiCtx u = {.view = VIEW_MORE};
    assert(view_title(&u) == &k_more);
    assert(z8_feature_menus == OVERFLOW);
    for (unsigned i = 5; i < z8_feature_menus; ++i) {
        unsigned key = menu_key(VIEW_MORE, i - 5, &snap);
        ExtOptions o;
        unsigned page = i % 3 == 0;
        assert(!!z8_features[i].row_count == page);
        if (page) {
            u.view = VIEW_FEATURE;
            u.feature = i;
            assert(view_title(&u) == &z8_features[i].root.title);
            assert(row_options(u.view, u.feature, 0, 1, &snap, &o));
            assert(o.module == &z8_features[i].rows[0]);
        } else if (i % 3 == 2) {
            assert(row_options(VIEW_MORE, 0, 0, key, &snap, &o));
            assert(o.module == &z8_features[i].root);
        } else {
            assert(!row_options(VIEW_MORE, 0, 0, key, &snap, &o));
            assert(z8_features[i].root.toggle);
        }
    }
}
#elif !defined(MODULES)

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

/* The order in the runner. c-burst has no menu. */
enum { HS_RATE, VIDEO_DUAL, DX_FX, DX_FX_SIM, GYROFLOW, AIRDROP, MENU_MODULES };

static uint8_t applied[MENU_MODULES][2];
void z8_hs_rate_apply(const uint8_t *values) { memcpy(applied[HS_RATE], values, 2); }
void z8_vdc_apply(const uint8_t *values) { memcpy(applied[VIDEO_DUAL], values, 2); }
void dx_fx_apply(const uint8_t *values) { memcpy(applied[DX_FX], values, 2); }
void dx_fx_sim_apply(const uint8_t *values) { memcpy(applied[DX_FX_SIM], values, 2); }
void z8_gf_apply(const uint8_t *values) { applied[GYROFLOW][0] = values[0]; }
void z8_airdrop_apply(const uint8_t *values) { applied[AIRDROP][0] = values[0]; }

static unsigned gyro_event, airdrop_event;
void z8_gf_tick(void) { gyro_event = Z8_EVENT_TICK; }
void z8_gf_shutdown(void) { gyro_event = Z8_EVENT_SHUTDOWN; }
void z8_gf_resume(void) { gyro_event = Z8_EVENT_RESUME; }
void z8_gf_card(void) { gyro_event = Z8_EVENT_CARD; }
void z8_airdrop_on_shutdown(void) { airdrop_event = Z8_EVENT_SHUTDOWN; }
void z8_airdrop_on_resume(void) { airdrop_event = Z8_EVENT_RESUME; }
void z8_airdrop_on_card(void) { airdrop_event = Z8_EVENT_CARD; }

void z8_hs_rate_show_speeds(const uint8_t *values, char out[Z8_FEATURE_TEXT]) {
    memcpy(out, "speeds 00", 10);
    out[7] = (char)('0' + values[0]);
    out[8] = (char)('0' + values[1]);
}
/* As long as it may be, and without its end. */
void z8_hs_rate_show_status(const uint8_t *values, char out[Z8_FEATURE_TEXT]) { memset(out, 'x', Z8_FEATURE_TEXT); }

static void test_last_settings(void) {
    ExtSnapshot snap = {0};
    ExtUiCtx u = {.view = VIEW_ROOT};
    WBuf b;
    ExtOptions options;
    const Z8FeatureRow *airdrop = &z8_features[AIRDROP].root;
    const unsigned gyro_row = EXT_ROOT_FEATURES + GYROFLOW;
    const unsigned ad_row = EXT_ROOT_FEATURES + AIRDROP;
    assert(ad_row + 1 == EXT_ROOT_DIAG_ROW && EXT_ROOT_DIAG_ROW == EXT_CHILD_ROWS - 1);
    assert(z8_feature_event_count == 7);
    for (unsigned ev = Z8_EVENT_SHUTDOWN; ev <= Z8_EVENT_TICK; ++ev) {
        gyro_event = airdrop_event = 0;
        z8_features_event(ev);
        assert(gyro_event == ev && airdrop_event == (ev == Z8_EVENT_TICK ? 0 : ev));
    }

    /* A valid legacy On file and an out-of-range ZAD2 file both stay off. */
    card_format();
    uint8_t cfg[64] = {'Z','A','D','1', 1,0,64,0, 8,0,0,0, 0,0,0,0, 1};
    for (unsigned i = 0; i < 2; ++i) {
        cfg[3] = (uint8_t)('1' + i);
        cfg[16] = (uint8_t)(1 + i);
        memset(cfg + 12, 0, 4);
        uint32_t crc = ext_crc32_ieee(cfg, sizeof cfg);
        memcpy(cfg + 12, &crc, sizeof crc);
        card_put(i ? "AIRDROP1.CFG" : "AIRDROP0.CFG", cfg, sizeof cfg);
    }
    z8_features_load();
    assert(card_reads == 2 * MENU_MODULES && !card_writes);
    assert(!applied[AIRDROP][0] && !applied[GYROFLOW][0]);
    assert(airdrop->toggle && airdrop->count == 2);
    assert(!row_options(VIEW_ROOT, 0, 0, ad_row, &snap, &options));
    format_row(&u, &snap, ad_row, EXT_LANG_EN, &b);
    assert(b.toggle == 1 && !b.arrow && same(b.buf, u"AirDrop: Off"));
    z8_features_select(AIRDROP, airdrop, 2);
    assert(!applied[AIRDROP][0] && z8_features_save() == 0);

    /* Gyroflow opens a three-choice list. AirDrop switches directly in the root. */
    assert(row_options(VIEW_ROOT, 0, 0, gyro_row, &snap, &options));
    assert(options.module == &z8_features[GYROFLOW].root && options.count == 3 && !options.selected);
    assert(same(pick4(option_label(&options, 2), EXT_LANG_EN), u"Raw gyro"));
    z8_features_select(GYROFLOW, options.module, 2);
    z8_features_press(AIRDROP, airdrop);
    assert(applied[GYROFLOW][0] == 2 && applied[AIRDROP][0] == 1);
    format_row(&u, &snap, gyro_row, EXT_LANG_EN, &b);
    assert(!b.toggle && b.arrow && same(b.buf, u"Gyroflow data: Raw gyro"));
    format_row(&u, &snap, ad_row, EXT_LANG_EN, &b);
    assert(b.toggle == 2 && !b.arrow && same(b.buf, u"AirDrop: On"));
    assert(z8_features_save() == 2 && card_writes == 2);
    const CardFile *ad = card_file("AIRDROP1.CFG"), *gf = card_file("GYROFLO1.CFG");
    assert(ad && ad->bytes == 64 && !memcmp(ad->data, "ZAD2", 4) && ad->data[16] == 1);
    assert(gf && gf->bytes == 64 && !memcmp(gf->data, "ZGF1", 4) && gf->data[16] == 2);
    z8_features_off();
    assert(!applied[GYROFLOW][0] && !applied[AIRDROP][0]);
    z8_features_load();
    assert(row_options(VIEW_ROOT, 0, 0, gyro_row, &snap, &options) && options.selected == 2);
    assert(applied[GYROFLOW][0] == 2 && applied[AIRDROP][0] == 1);
    z8_features_press(AIRDROP, airdrop);
    assert(z8_features_save() == 1 && !strcmp(card_last, "AIRDROP0.CFG"));
    z8_features_load();
    assert(applied[GYROFLOW][0] == 2 && !applied[AIRDROP][0]);
    z8_features_off();
}

static void test_modules(void) {
    static const unsigned rows[] = {3, 2, 0, 0, 0, 0};
    static const char *const files[] = {"HSRATE", "VIDEODU", "DXFX", "DXFXSIM", "GYROFLO", "AIRDROP"};
    ExtSnapshot snap = {0};

    assert(z8_feature_count == MENU_MODULES && z8_feature_menus == MENU_MODULES);
    assert(view_row_count(VIEW_ROOT, 0, &snap) == 15u);
    for (unsigned f = 0; f < MENU_MODULES; ++f) {
        assert(!strcmp(z8_features[f].file, files[f]));
        assert(z8_features[f].row_count == rows[f] && view_row_count(VIEW_FEATURE, f, &snap) == rows[f]);
        assert(help_for_row(VIEW_ROOT, 0, 8u + f, 0, 0) == &z8_features[f].root.help);
        for (unsigned r = 0; r < rows[f]; ++r)
            assert(help_for_row(VIEW_FEATURE, f, 1u + r, 0, 0) == &z8_features[f].rows[r].help);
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
    for (unsigned f = 0; f < MENU_MODULES; ++f) {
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

    const Z8FeatureRow *proxy = &z8_features[VIDEO_DUAL].rows[0];
    ExtOptions options;
    assert(row_options(VIEW_FEATURE, VIDEO_DUAL, 0, 1, &snap, &options));
    assert(options.module == proxy && options.count == 4);
    assert(row_options(VIEW_FEATURE, VIDEO_DUAL, 0, 2, &snap, &options));
    assert(!row_options(VIEW_ROOT, 0, 0, 8 + DX_FX, &snap, &options));
    z8_features_select(VIDEO_DUAL, proxy, 3);
    assert(applied[VIDEO_DUAL][0] == 3);
    z8_features_select(VIDEO_DUAL, proxy, 4);
    assert(applied[VIDEO_DUAL][0] == 3);
    z8_features_off();                           /* the rows show what the camera does */
    assert(same(shown(VIEW_ROOT, 0, 8, EXT_LANG_EN), u"Burst speed: speeds 00"));
    assert(same(shown(VIEW_ROOT, 0, 9, EXT_LANG_EN), u"Video Dual-Card: Stock"));
    test_last_settings();
}

#endif

#ifdef BP_SUBPAGE
static uint8_t bp_applied[13];
void bp_config_apply(const uint8_t *v) { memcpy(bp_applied, v, sizeof bp_applied); }

static void test_bp_subpage_native(void) {
    ExtSnapshot snap = {0};
    ExtUiCtx u = {0};
    ExtOptions options;
    WBuf b;
    uint32_t cnt = 0u;

    assert(z8_feature_menus == 1u);
    card_format();
    z8_features_load();

    /* Bounds defense in view_row_count() and help_for_row() / help_for_feature(). */
    assert(view_row_count(VIEW_FEATURE, 0, &snap) == 3u);
    assert(view_row_count(VIEW_FEATURE, 99, &snap) == 0u);
    assert(help_for_row(VIEW_FEATURE, 99, 1, 0, 0) == &k_help);
    assert(help_for_feature(0, 0, 0) == &help_labels[H_back]);
    assert(help_for_feature(0, 0, 4) == &k_help);
    assert(help_for_feature(99, 0, 1) == &k_help);

    /* Top feature page (feature_sub == 0): Master toggle + CH Speeds link + CL Speeds link. */
    u.view = VIEW_FEATURE;
    u.feature = 0u;
    u.feature_sub = 0u;
    assert(view_position(&u) == &u.positions[VIEW_FEATURE]);
    assert(feature_rows(0, 0, &cnt) == z8_features[0].rows && cnt == 3u);
    assert(same(pick4(view_title(&u), EXT_LANG_EN), u"CL/CH Pre-Capture"));
    assert(help_for_feature(0, 0, 1) == &z8_features[0].rows[0].help);
    assert(help_for_feature(0, 0, 2) == &z8_features[0].rows[1].help);
    assert(help_for_feature(0, 0, 3) == &z8_features[0].rows[2].help);

    format_row(&u, &snap, 1, EXT_LANG_EN, &b);
    assert(b.toggle == 1 && !b.arrow && same(b.buf, u"CL/CH Pre-Capture: Off"));
    format_row(&u, &snap, 2, EXT_LANG_EN, &b);
    assert(!b.toggle && b.arrow == 1 && same(b.buf, u"CH Speeds: Stock"));
    format_row(&u, &snap, 3, EXT_LANG_EN, &b);
    assert(!b.toggle && b.arrow == 1 && same(b.buf, u"CL Speeds: Stock"));

    /* Enter CH Speeds sub-page (feature_sub == 2): 4 CH toggle rows. */
    u.feature_sub = 2u;
    assert(view_position(&u) == &u.feature_sub_pos);
    assert(feature_rows(0, 2, &cnt) == z8_features[0].rows[1].rows && cnt == 4u);
    assert(same(pick4(view_title(&u), EXT_LANG_EN), u"CH Speeds"));
    assert(help_for_feature(0, 2, 0) == &help_labels[H_back]);
    assert(help_for_feature(0, 2, 1) == &z8_features[0].rows[1].rows[0].help);
    assert(help_for_feature(0, 2, 4) == &z8_features[0].rows[1].rows[3].help);
    assert(help_for_feature(0, 2, 5) == &k_help);
    assert(!row_options(VIEW_FEATURE, 0, 2, 1, &snap, &options));
    format_row(&u, &snap, 1, EXT_LANG_EN, &b);
    assert(b.toggle == 1 && !b.arrow && same(b.buf, u"CH 20 fps: Off"));

    /* Toggle CH 20 fps -> CH Speeds shows Custom, CL Speeds remains Stock. */
    z8_features_press(0, &z8_features[0].rows[1].rows[0]);
    assert(bp_applied[1] == 1u);
    format_row(&u, &snap, 1, EXT_LANG_EN, &b);
    assert(b.toggle == 2 && !b.arrow && same(b.buf, u"CH 20 fps: On"));

    u.feature_sub = 0u;
    format_row(&u, &snap, 2, EXT_LANG_EN, &b);
    assert(b.arrow == 1 && same(b.buf, u"CH Speeds: Custom"));
    format_row(&u, &snap, 3, EXT_LANG_EN, &b);
    assert(b.arrow == 1 && same(b.buf, u"CL Speeds: Stock"));

    /* Enter CL Speeds sub-page (feature_sub == 3): 8 CL toggle rows. */
    u.feature_sub = 3u;
    assert(feature_rows(0, 3, &cnt) == z8_features[0].rows[2].rows && cnt == 8u);
    assert(same(pick4(view_title(&u), EXT_LANG_ZH_CN), u"CL 档位"));
    assert(help_for_feature(0, 3, 1) == &z8_features[0].rows[2].rows[0].help);
    assert(help_for_feature(0, 3, 8) == &z8_features[0].rows[2].rows[7].help);
    assert(help_for_feature(0, 3, 9) == &k_help);
    format_row(&u, &snap, 1, EXT_LANG_EN, &b);
    assert(b.toggle == 1 && !b.arrow && same(b.buf, u"CL 10 fps: Off"));
    format_row(&u, &snap, 8, EXT_LANG_EN, &b);
    assert(b.toggle == 1 && !b.arrow && same(b.buf, u"CL 1 fps: Off"));
}
#endif

int main(void) {
    test_help();
    test_setting_lists();
    test_row_summaries();
    test_main_list();
#ifdef BP_SUBPAGE
    test_bp_subpage_native();
#else
    test_modules();
#endif
    printf("PASS: menu rows, help and row texts with %u modules\n", (unsigned)z8_feature_menus);
    return 0;
}
