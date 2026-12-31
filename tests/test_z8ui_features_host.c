/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Host ASan+UBSan verification of Z8UI LVGL page model generation (ext_z8ui_build_model)
 * with all five module-manifest menus (hs-rate, video-dual-card, dx-fx, gyroflow, dx-fx-sim):
 *   - The sections of the first page and the modules in them
 *   - Per-module VIEW_FEATURE localized title and distinct page_id (0x100 + feature)
 *   - TOGGLE vs CHOICE vs LINK vs INFO widget kind mapping and checked state
 *   - Independent per-feature focus memory and safe-bypass hiding
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifndef Z8_BIRD_AF
#define Z8_BIRD_AF 1
#endif
#define Z8_UI_LVGL 1
#define EXT_Z8UI_HOST_MODEL_TEST 1

#define V71R7_HOST_TEST 1
#include "z8_nf_shared.h"
#undef V71R7_HOST_TEST

static uint32_t g_test_lang = 1u; /* EXT_LANG_EN */
static int g_stock_up_calls = 0;
static int g_stock_down_calls = 0;
static int mock_stock_up(void *a) { (void)a; ++g_stock_up_calls; return 11; }
static int mock_stock_down(void *a) { (void)a; ++g_stock_down_calls; return 12; }
#define ROM_LANGUAGE()          (g_test_lang)
#define ROM_STOCK_UP_ACTION     mock_stock_up
#define ROM_STOCK_DOWN_ACTION   mock_stock_down

#include "ext_menu_ui.c"
#include "features_card.h"
#undef LABEL4
#include "../modules/bird-af/bird_menu.c"

Z8NfControlState z8_nf_host_ctrl;
Z8UiSharedState z8_z8ui_host_state;
const FxNativeDisplayProfile fx_native_display_profile = { 0 };
const ExtMenuDescriptor v71nf_ext_child_desc;
const Z8UiPage z8ui_page_live = { 0 };
const Z8UiPage z8ui_page_filmsim = { 0 };
const Z8UiPage z8ui_page_lut = { 0 };
const Z8UiPage z8ui_page_live_format = { 0 };


static ExtSnapshot g_snap;
void ext_cfg_snapshot(ExtSnapshot *out) { *out = g_snap; }
void ext_cfg_apply_portrait(uint32_t on) { g_snap.portrait_on = on; }
void ext_cfg_request_action(uint32_t act) { (void)act; }
int sq_native_lookup_text(int32_t lang, uint32_t id, const uint16_t **text, uint32_t *bytes) {
    (void)lang; (void)id; (void)text; (void)bytes;
    return 0;
}
int z8_sq_is_enabled(void) { return 1; }
const Z8SqG2BtnInfo *z8_sq_g2_btn_info(uint32_t g2_bit) { (void)g2_bit; return NULL; }
uint32_t z8_nf_ptp_status_ui(uint32_t *executions_out) { (void)executions_out; return 0; }
void ext_cfg_apply_af_c2(uint32_t mode) { g_snap.af_c2_hd_mode = mode; }
void ext_cfg_apply_af_opt(uint32_t m, uint32_t p, uint32_t f, uint32_t b, uint32_t w) { (void)m; (void)p; (void)f; (void)b; (void)w; }
void ext_cfg_apply_c64_limit(uint32_t v) { g_snap.c64_limit = v; }
void ext_cfg_apply_pref_drive(uint32_t v) { g_snap.pref_drive = v; }
void ext_cfg_apply_faceprio(uint32_t m, uint32_t b, uint32_t s, uint32_t p, uint32_t k) { (void)m; (void)b; (void)s; (void)p; (void)k; }
void ext_cfg_bird_options(const struct z8_bird_options *o) { g_snap.af_bird = *o; }
void z8_af_preset_params(uint32_t p, uint32_t *a, uint32_t *b, uint32_t *c, uint8_t *d) { (void)p; (void)a; (void)b; (void)c; (void)d; }
uint32_t ext_cfg_list_c64_slots(ExtC64SlotSummary *out, uint32_t cap) { (void)out; (void)cap; return 0; }

/* Manifest module callbacks for the five test modules. */
static uint8_t g_applied[6][4];
void z8_hs_rate_apply(const uint8_t *v) { memcpy(g_applied[0], v, 2); }
void z8_vdc_apply(const uint8_t *v) { memcpy(g_applied[1], v, 2); }
void dx_fx_apply(const uint8_t *v) { memcpy(g_applied[2], v, 1); }
void z8_gf_apply(const uint8_t *v) { memcpy(g_applied[3], v, 1); }
void z8_gf_shutdown(void) {}
void z8_gf_resume(void) {}
void z8_gf_card(void) {}
void z8_gf_tick(void) {}
void dx_fx_sim_apply(const uint8_t *v) { memcpy(g_applied[4], v, 1); }
void z8_extra_demo_apply(const uint8_t *v) { memcpy(g_applied[5], v, 1); }

void z8_hs_rate_show_speeds(const uint8_t *v, char out[Z8_FEATURE_TEXT]) {
    memcpy(out, "C30/C120 ", 10);
    out[9] = (char)('0' + v[0]);
    out[10] = (char)('0' + v[1]);
    out[11] = 0;
}
void z8_hs_rate_show_status(const uint8_t *v, char out[Z8_FEATURE_TEXT]) {
    (void)v;
    strcpy(out, "READY");
}

static size_t host_utf16_to_utf8(char *dst, size_t cap, const uint16_t *src) {
    if (!dst || cap == 0u) return 0u;
    size_t n = 0u;
    if (src) {
        while (*src) {
            uint32_t cp = *src++;
            if (cp < 0x80u) {
                if (n + 1u >= cap) break;
                dst[n++] = (char)cp;
            } else if (cp < 0x800u) {
                if (n + 2u >= cap) break;
                dst[n++] = (char)(0xC0u | (cp >> 6));
                dst[n++] = (char)(0x80u | (cp & 0x3Fu));
            } else {
                if (n + 3u >= cap) break;
                dst[n++] = (char)(0xE0u | (cp >> 12));
                dst[n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
                dst[n++] = (char)(0x80u | (cp & 0x3Fu));
            }
        }
    }
    dst[n] = 0;
    return n;
}

static int mock_view_is_config(uint32_t view_id) { (void)view_id; return 1; }
static uint32_t mock_host_open(void *h, void *p, const Z8UiAbiOutput *o, uint32_t v, uint32_t l,
                               void (*cb)(void *, void *), void *ud) {
    (void)h; (void)p; (void)o; (void)v; (void)l; (void)cb; (void)ud;
    return 0u;
}
static uint32_t mock_host_sync_state(void *h, uint32_t v, uint32_t l, uint32_t f) {
    (void)h; (void)v; (void)l; (void)f;
    return 0u;
}
static int g_mock_close_calls = 0;
static uint32_t mock_host_close(void *h) { (void)h; ++g_mock_close_calls; return 0u; }
static uint32_t g_mock_focus = 0u;
static int g_mock_defer_pending = 0;
static uint32_t mock_host_get_focus(const void *h) { (void)h; return g_mock_focus; }
static int mock_host_is_defer_pending(const void *h) { (void)h; return g_mock_defer_pending; }

const Z8UiEntryTableAbi z8ui_entry_table = {
    .magic = Z8UI_ENTRY_ABI_MAGIC,
    .version = Z8UI_ENTRY_ABI_VERSION,
    .struct_size = (uint32_t)sizeof(Z8UiEntryTableAbi),
    .view_is_config = mock_view_is_config,
    .host_open = mock_host_open,
    .host_sync_state = mock_host_sync_state,
    .host_close = mock_host_close,
    .host_get_focus = mock_host_get_focus,
    .host_is_defer_pending = mock_host_is_defer_pending,
    .utf16_to_utf8 = host_utf16_to_utf8,
};

static const unsigned k_langs[4] = { EXT_LANG_EN, EXT_LANG_ZH_CN, EXT_LANG_ZH_TW, EXT_LANG_JA };

#ifndef TEST_Z8UI_EXPECT_MENUS
#define TEST_Z8UI_EXPECT_MENUS 6u
#endif

int main(void) {
    assert(z8_feature_menus == TEST_Z8UI_EXPECT_MENUS);
    card_format();
    z8_features_load();
    memset(&g_snap, 0, sizeof(g_snap));

    ExtUiCtx u;
    Z8UiAbiPageModel m;
    memset(&u, 0, sizeof(u));
    memset(&m, 0, sizeof(m));

    /* 1. The first page lists the five sections; each section has its own rows and its modules. */
    const uint8_t section_rows[Z8UI_SECTIONS] = { 3u, 3u, 4u, 4u, z8_feature_menus >= 6u ? 5u : 4u };
    u.view = VIEW_ROOT;
    for (unsigned l = 0u; l < 4u; ++l) {
        g_test_lang = k_langs[l];
        u.section = 0u;
        memset(&m, 0, sizeof(m));
        assert(ext_z8ui_build_model(&u, &m) == 0);
        assert(m.page_id == VIEW_ROOT && m.count == Z8UI_SECTIONS && !m.has_back && !m.title_tile);
        for (unsigned i = 0u; i < Z8UI_SECTIONS; ++i) {
            assert(m.rows[i].kind == Z8UI_KIND_LINK && m.rows[i].tile == i + 1u);
            assert(m.rows[i].label[0] && m.rows[i].help[0] && !m.rows[i].value[0] && !m.rows[i].code[0]);
        }
        for (unsigned sec = 1u; sec <= Z8UI_SECTIONS; ++sec) {
            u.section = (uint8_t)sec;
            memset(&m, 0, sizeof(m));
            assert(ext_z8ui_build_model(&u, &m) == 0);
            assert(m.page_id == 0x200u + sec && m.title[0] && m.has_back && m.title_tile == sec);
            assert(m.count == section_rows[sec - 1u]);
            for (unsigned i = 0u; i < m.count; ++i) {
                assert(m.rows[i].code[0] == (char)('a' + sec - 1u) && m.rows[i].code[1] == (char)('1' + i));
                assert(m.rows[i].label[0] && m.rows[i].help[0] && !m.rows[i].tile);
            }
        }
    }
    g_test_lang = EXT_LANG_EN;

    /* Shooting: Live Photo, then the modules of the section */
    u.section = 3u;
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(m.rows[1].kind == Z8UI_KIND_LINK);
    assert(strcmp(m.rows[1].label, "Burst speed") == 0);
    assert(strcmp(m.rows[1].value, "C30/C120 00") == 0);
    /* standard Off/On -> TOGGLE switch, suppresses value string */
    assert(m.rows[2].kind == Z8UI_KIND_TOGGLE && m.rows[2].checked == 0u);
    assert(strcmp(m.rows[2].label, "FX area with DX lens") == 0);
    assert(m.rows[2].value[0] == '\0');
    z8_features_press(2u, &z8_features[2].root);
    /* 4-state CHOICE */
    assert(m.rows[3].kind == Z8UI_KIND_CHOICE);
    assert(strcmp(m.rows[3].label, "DX lens test") == 0);
    assert(strcmp(m.rows[3].value, "Off") == 0);
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(m.rows[2].kind == Z8UI_KIND_TOGGLE && m.rows[2].checked == 1u);
    assert(g_applied[2][0] == 1u);

    /* Video */
    u.section = 4u;
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(m.rows[2].kind == Z8UI_KIND_LINK);
    assert(strcmp(m.rows[2].label, "Dual-card recording") == 0);
    assert(strcmp(m.rows[2].value, "Stock") == 0);
    assert(m.rows[3].kind == Z8UI_KIND_CHOICE);
    assert(strcmp(m.rows[3].label, "Gyroflow data") == 0);
    assert(strcmp(m.rows[3].value, "Off") == 0);
    z8_features_select(3u, &z8_features[3].root, 2u);
    z8_features_select(3u, &z8_features[3].root, 3u); /* there is no such value */
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(strcmp(m.rows[3].value, "Raw gyro") == 0);

    /* System: a module without a section comes last */
    u.section = 5u;
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    if (z8_feature_menus >= 6u) {
        assert(m.rows[4].kind == Z8UI_KIND_TOGGLE);
        assert(strcmp(m.rows[4].label, "Extra Toggle") == 0);
    }
    assert(strcmp(m.rows[2].label, "Diagnostics") == 0);
    assert(m.rows[3].kind == Z8UI_KIND_CHOICE && !m.rows[3].value[0]);
    u.section = 0u;

    /* Native 0x5D5 fallback (strip_back == 0, safe_bypass == 0): must cap at
     * EXT_CHILD_ROWS (14) by truncating dynamic items while preserving both
     * Diagnostics and Back rows intact. */
    u.z8ui_strip_back = 0u;
    u.z8ui_active = 0u;
    uint32_t fb_hash = 0u;
    uint32_t fb_cnt = ext_layout_and_hash(&u, z8ui_page(VIEW_ROOT), &g_snap, EXT_LANG_EN, 0u, &fb_hash);
    assert(fb_cnt == EXT_CHILD_ROWS);
    assert(u.shown_count == EXT_CHILD_ROWS);
    for (uint32_t r = 0u; r < 8u; ++r) assert((u.shown[r] & 0x80u) == 0u);
    for (uint32_t r = 8u; r < 12u; ++r) assert(u.shown[r] == (uint8_t)(0x80u | (r - 8u)));
    assert(z8ui_page(VIEW_ROOT)->rows[u.shown[12]].kind == Z8UI_KIND_LINK);
    assert(z8ui_page(VIEW_ROOT)->rows[u.shown[13]].kind == Z8UI_KIND_BACK);

    /* 2. VIEW_FEATURE for hs-rate (feature 0): unique page_id 0x100, localized title, 3 rows */
    u.view = VIEW_FEATURE;
    u.feature = 0u;
    for (unsigned l = 0u; l < 4u; ++l) {
        g_test_lang = k_langs[l];
        memset(&m, 0, sizeof(m));
        assert(ext_z8ui_build_model(&u, &m) == 0);
        assert(m.page_id == 0x100u);
        assert(m.title[0] != '\0');
        assert(m.count == 3u);
        assert(m.rows[0].kind == Z8UI_KIND_CHOICE);
        assert(m.rows[1].kind == Z8UI_KIND_CHOICE);
        assert(m.rows[2].kind == Z8UI_KIND_INFO);
        for (unsigned r = 0u; r < 3u; ++r) {
            assert(m.rows[r].label[0] != '\0');
            assert(m.rows[r].value[0] != '\0');
            assert(m.rows[r].help[0] != '\0');
        }
    }
    g_test_lang = EXT_LANG_ZH_CN;
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(strcmp(m.title, "连拍速度") == 0);
    assert(strcmp(m.rows[0].value, "30 fps") == 0);
    assert(strcmp(m.rows[2].value, "READY") == 0);

    /* Toggle C30 speed -> 40 fps */
    z8_features_press(0u, &z8_features[0].rows[0]);
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(strcmp(m.rows[0].value, "40 fps") == 0);

    /* 3. VIEW_FEATURE for video-dual-card (feature 1): distinct page_id 0x101, localized title, 2 CHOICE rows */
    u.view = VIEW_FEATURE;
    u.feature = 1u;
    g_test_lang = EXT_LANG_ZH_CN;
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(m.page_id == 0x101u);
    assert(strcmp(m.title, "视频双卡录制") == 0);
    assert(m.count == 2u);
    assert(m.rows[0].kind == Z8UI_KIND_CHOICE);
    assert(m.rows[1].kind == Z8UI_KIND_CHOICE); /* Primary/Both is custom choice, NOT Off/On toggle */
    assert(strcmp(m.rows[0].value, "主卡") == 0);
    assert(strcmp(m.rows[1].value, "主卡") == 0);

    z8_features_press(1u, &z8_features[1].rows[1]);
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(strcmp(m.rows[1].value, "双卡") == 0);

    /* Back on root: video-dual-card summary updated to Custom */
    u.view = VIEW_ROOT;
    u.section = 4u;
    g_test_lang = EXT_LANG_EN;
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(strcmp(m.rows[2].value, "Custom") == 0);
    u.section = 0u;

    /* 4. All-level menu focus memory (root + submenus + sub-submenus + per-feature)
     *    must persist across subpage navigation and across defer_pending open/close. */
    u.view = VIEW_ROOT;        ext_z8ui_set_focus_mem(&u, 7u);
    u.view = VIEW_AF_OPT;      ext_z8ui_set_focus_mem(&u, 4u);
    u.view = VIEW_AF_MORE;     ext_z8ui_set_focus_mem(&u, 2u);
    u.view = VIEW_FACEPRIO;    ext_z8ui_set_focus_mem(&u, 3u);
    u.view = VIEW_FACE_LIST;   ext_z8ui_set_focus_mem(&u, 1u);
    u.view = VIEW_FACE_DETAIL; ext_z8ui_set_focus_mem(&u, 5u);
    u.view = VIEW_FEATURE; u.feature = 0u; ext_z8ui_set_focus_mem(&u, 2u);
    u.view = VIEW_FEATURE; u.feature = 1u; ext_z8ui_set_focus_mem(&u, 1u);

    /* Guard: defer_pending must NOT clobber saved focus with uninitialized 0 */
    u.view = VIEW_ROOT;
    u.z8ui_host = (void *)&u;
    g_mock_focus = 0u;
    g_mock_defer_pending = 1;
    ext_z8ui_mirror_focus(&u, &z8ui_entry_table);
    assert(ext_z8ui_get_focus_mem(&u) == 7u);

    /* Closing from a deep submenu captures its live focus without wiping other levels */
    u.view = VIEW_AF_MORE;
    u.z8ui_active = 1u;
    g_mock_defer_pending = 0;
    g_mock_focus = 3u;
    ext_z8ui_close(&u);
    assert(u.z8ui_active == 0u);
    assert(ext_z8ui_get_focus_mem(&u) == 3u);
    u.view = VIEW_ROOT;        assert(ext_z8ui_get_focus_mem(&u) == 7u);
    u.view = VIEW_AF_OPT;      assert(ext_z8ui_get_focus_mem(&u) == 4u);
    u.view = VIEW_FACEPRIO;    assert(ext_z8ui_get_focus_mem(&u) == 3u);
    u.view = VIEW_FACE_LIST;   assert(ext_z8ui_get_focus_mem(&u) == 1u);
    u.view = VIEW_FACE_DETAIL; assert(ext_z8ui_get_focus_mem(&u) == 5u);
    u.view = VIEW_FEATURE; u.feature = 0u; assert(ext_z8ui_get_focus_mem(&u) == 2u);
    u.view = VIEW_FEATURE; u.feature = 1u; assert(ext_z8ui_get_focus_mem(&u) == 1u);
    u.z8ui_host = NULL;

    /* 5. Out-of-range VIEW_FEATURE (cnt==1 Back only) produces 0 rows instead of phantom row */
    u.view = VIEW_FEATURE;
    u.feature = z8_feature_menus;
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(m.count == 0u);

    /* 6. Safe bypass hides all dynamic manifest rows and falls back to native 0x5D5 layout + stock nav */
    g_snap.safe_bypass = 1u;
    g_snap.bypass_reason = 1u;
    u.view = VIEW_ROOT;
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(m.count == 3u); /* asleep + make_folder + diag (Back stripped) */

    /* Native fallback layout (strip_back == 0) preserves Back row at 0 + 3 safe-bypass rows = 4 */
    u.z8ui_strip_back = 0u;
    u.z8ui_active = 0u;
    uint32_t native_hash = 0u;
    uint32_t native_cnt = ext_layout_and_hash(&u, z8ui_page(VIEW_ROOT), &g_snap, EXT_LANG_EN, 0u, &native_hash);
    assert(native_cnt == 4u);
    assert(u.shown_count == 4u);
    assert(z8ui_page(VIEW_ROOT)->rows[u.shown[0]].kind == Z8UI_KIND_INFO);
    assert(z8ui_page(VIEW_ROOT)->rows[u.shown[1]].kind == Z8UI_KIND_ACTION);
    assert(z8ui_page(VIEW_ROOT)->rows[u.shown[2]].kind == Z8UI_KIND_LINK);
    assert(z8ui_page(VIEW_ROOT)->rows[u.shown[3]].kind == Z8UI_KIND_BACK);

    /* When Z8UI is inactive (Safe Bypass or open failure), Up/Down must route to Nikon stock handlers */
    memset(&z8_nf_host_ctrl, 0, sizeof(z8_nf_host_ctrl));
    u.magic = EXT_UI_CTX_MAGIC;
    u.active = 1u;
    uint8_t fake_page[0x80];
    memset(fake_page, 0, sizeof(fake_page));
    uintptr_t desc_va = (uintptr_t)&v71nf_ext_child_desc;
    memcpy(fake_page + 0x50u, &desc_va, sizeof(desc_va));
    u.page = fake_page;
    z8_nf_host_ctrl.ext_ui_ctx = (uintptr_t)&u;
    ExtMenuAction act_up = { fake_page, 0x283u, 0u };
    ExtMenuAction act_dn = { fake_page, 0x284u, 0u };
    g_stock_up_calls = 0;
    g_stock_down_calls = 0;
    assert(ext_menu_nav_action(&act_up) == 11 && g_stock_up_calls == 1);
    assert(ext_menu_nav_action(&act_dn) == 12 && g_stock_down_calls == 1);

    /* Native help action sets help_pending when Z8UI is inactive */
    ExtMenuAction act_help = { fake_page, 0x2b0u, 0u };
    u.help_pending = 0u;
    assert(ext_menu_help_action(&act_help) == 0 && u.help_pending == 1u);

    /* 7. Bird AF has its own page: the switch, then its settings, grey while it is off. AF strategy has neither. */
    g_snap.safe_bypass = 0u;
    g_snap.af_bird_on = 0u;
    memset(&g_snap.af_bird, 0, sizeof(g_snap.af_bird));
    g_test_lang = EXT_LANG_EN;
    u.view = VIEW_AF_OPT;
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(m.count && strcmp(m.rows[0].label, "AF strategy") == 0);
    for (uint32_t i = 0u; i < m.count; ++i) assert(m.rows[i].help[0] && !strstr(m.rows[i].label, "Bird AF"));

    u.view = VIEW_BIRD;
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(m.page_id == VIEW_BIRD && strcmp(m.title, "Bird AF") == 0 && m.count == 6u);
    assert(m.rows[0].kind == Z8UI_KIND_TOGGLE && !m.rows[0].checked && !m.rows[0].state && !m.rows[0].value[0]);
    assert(strcmp(m.rows[0].label, "Bird AF") == 0 && m.rows[0].help[0]);
    for (uint32_t bi = 1u; bi < 6u; ++bi) {
        assert(m.rows[bi].state == 1u);
        assert(m.rows[bi].help[0] != 0);
    }

    g_snap.af_bird_on = 1u;
    g_test_lang = EXT_LANG_ZH_CN;
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(strcmp(m.title, "鸟类对焦") == 0);
    assert(m.rows[0].checked == 1u);
    assert(m.rows[1].kind == Z8UI_KIND_CHOICE && m.rows[1].state == 0u && strcmp(m.rows[1].value, "1/1250") == 0);
    assert(m.rows[2].kind == Z8UI_KIND_CHOICE && m.rows[3].kind == Z8UI_KIND_CHOICE);
    assert(m.rows[4].kind == Z8UI_KIND_TOGGLE && m.rows[4].checked == 1u && m.rows[4].value[0] == 0);
    assert(m.rows[5].kind == Z8UI_KIND_TOGGLE && m.rows[5].checked == 0u && m.rows[5].value[0] == 0);
    z8_bird_menu_press(&g_snap.af_bird, 4u);
    z8_bird_menu_press(&g_snap.af_bird, 5u);
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(m.rows[4].checked == 0u && m.rows[5].checked == 1u);

    /* 8. Non-first-open Z8UI failure fallback (first_open==0, relayout==0) must close
     *    the active host and reset u.bound=0 so apply_layout() still runs even when Z8UI
     *    row_count and native 14-row fallback count are both 14 (5 dynamic modules). */
    u.view = VIEW_ROOT;
    u.bound = 1u;
    u.z8ui_active = 1u;
    u.z8ui_strip_back = 1u;
    u.z8ui_content_hidden = 1u;
    u.widgets_leased = 0u;
    u.z8ui_host = (void *)(uintptr_t)0x1234u;
    u.page = fake_page;
    uint32_t z8ui_h = 0u;
    uint32_t z8ui_cnt = ext_layout_and_hash(&u, z8ui_page(VIEW_ROOT), &g_snap, EXT_LANG_EN, 1u, &z8ui_h);
    u.row_count = z8ui_cnt;
    g_mock_close_calls = 0;
    ext_z8ui_fallback_on_fail(&u, fake_page);
    assert(g_mock_close_calls == 1);
    assert(u.z8ui_active == 0u);
    assert(u.z8ui_strip_back == 0u);
    assert(u.z8ui_content_hidden == 0u);
    assert(u.bound == 0u);
    uint32_t fb2_h = 0u;
    uint32_t fb2_cnt = ext_layout_and_hash(&u, z8ui_page(VIEW_ROOT), &g_snap, EXT_LANG_EN, 0u, &fb2_h);
    assert(fb2_cnt == EXT_CHILD_ROWS);
    /* Native render condition (!u.bound || relayout || fb2_cnt != u.row_count) MUST be true */
    assert(!u.bound || fb2_cnt != u.row_count);
    u.z8ui_host = NULL;

    printf("PASS: Z8UI dynamic feature model + Bird AF settings + Safe Bypass native fallback\n");
    return 0;
}
