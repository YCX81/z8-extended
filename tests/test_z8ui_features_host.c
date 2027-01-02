/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Host ASan+UBSan verification of Z8UI LVGL page model generation (ext_z8ui_build_model)
 * with all five module-manifest menus (hs-rate, video-dual-card, dx-fx, gyroflow, dx-fx-sim):
 *   - 32-row Z8UI root layout without 15-row native truncation
 *   - Per-module VIEW_FEATURE localized title and distinct page_id (0x100 + feature)
 *   - TOGGLE vs CHOICE vs LINK vs INFO widget kind mapping and checked state
 *   - Independent per-feature focus memory and safe-bypass hiding
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define Z8_BIRD_AF 1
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
static uint8_t g_bp_applied[13];
void bp_config_apply(const uint8_t *v) { memcpy(g_bp_applied, v, sizeof(g_bp_applied)); }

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

#ifdef TEST_Z8UI_BURST_SUBPAGE
static void test_burst_subpage_model(void) {
    assert(z8_feature_menus == 1u);
    card_format();
    z8_features_load();
    memset(&g_snap, 0, sizeof(g_snap));

    ExtUiCtx u;
    Z8UiAbiPageModel m;
    memset(&u, 0, sizeof(u));
    u.z8ui_strip_back = 1u;

    /* Root row: burst-precapture shows Link + Stock */
    u.view = VIEW_ROOT;
    g_test_lang = EXT_LANG_EN;
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(m.rows[8].kind == Z8UI_KIND_LINK);
    assert(strcmp(m.rows[8].label, "CL/CH Pre-Capture") == 0);
    assert(strcmp(m.rows[8].value, "Stock") == 0);

    /* Top feature page (feature_sub == 0): 3 rows (Master Toggle, CH Speeds Link, CL Speeds Link) */
    u.view = VIEW_FEATURE;
    u.feature = 0u;
    u.feature_sub = 0u;
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(m.page_id == 0x100u);
    assert(strcmp(m.title, "CL/CH Pre-Capture") == 0);
    assert(m.count == 3u);
    assert(m.rows[0].kind == Z8UI_KIND_TOGGLE && m.rows[0].checked == 0u);
    assert(m.rows[1].kind == Z8UI_KIND_LINK && strcmp(m.rows[1].label, "CH Speeds") == 0 && strcmp(m.rows[1].value, "Stock") == 0);
    assert(m.rows[2].kind == Z8UI_KIND_LINK && strcmp(m.rows[2].label, "CL Speeds") == 0 && strcmp(m.rows[2].value, "Stock") == 0);
    for (unsigned i = 0u; i < 3u; ++i) assert(m.rows[i].help[0] != '\0');

    /* Save parent focus (row 1 = CH Speeds), enter CH Speeds sub-page (feature_sub == 2 -> 1-based row index) */
    ext_z8ui_set_focus_mem(&u, 1u);
    u.feature_sub = 2u;
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(m.page_id == 0x202u);
    assert(strcmp(m.title, "CH Speeds") == 0);
    assert(m.count == 4u);
    assert(strcmp(m.rows[0].label, "CH 20 fps") == 0 && m.rows[0].kind == Z8UI_KIND_TOGGLE && m.rows[0].checked == 0u);
    assert(strcmp(m.rows[3].label, "CH 10 fps") == 0 && m.rows[3].kind == Z8UI_KIND_TOGGLE && m.rows[3].checked == 0u);
    /* Focus memory on sub-page starts at 0 and does not clobber parent focus memory */
    assert(ext_z8ui_get_focus_mem(&u) == 0u);
    ext_z8ui_set_focus_mem(&u, 3u);

    /* Toggle CH 20 fps -> CH Speeds shows Custom, CL Speeds remains Stock */
    z8_features_press(0u, &z8_features[0].rows[1].rows[0]);
    assert(g_bp_applied[1] == 1u);
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(m.rows[0].checked == 1u);

    /* Return to parent feature page: focus memory preserved (1), CH = Custom, CL = Stock */
    u.feature_sub = 0u;
    assert(ext_z8ui_get_focus_mem(&u) == 1u);
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(strcmp(m.rows[1].value, "Custom") == 0);
    assert(strcmp(m.rows[2].value, "Stock") == 0);

    /* Enter CL Speeds sub-page (feature_sub == 3): 8 CL toggles, localized zh-CN */
    u.feature_sub = 3u;
    g_test_lang = EXT_LANG_ZH_CN;
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(m.page_id == 0x203u);
    assert(strcmp(m.title, "CL \xe6\xa1\xa3\xe4\xbd\x8d") == 0);
    assert(m.count == 8u);
    assert(strcmp(m.rows[0].label, "CL 10 \xe5\xbc\xa0/\xe7\xa7\x92") == 0);
    assert(strcmp(m.rows[7].label, "CL 1 \xe5\xbc\xa0/\xe7\xa7\x92") == 0);
    for (unsigned i = 0u; i < 8u; ++i) {
        assert(m.rows[i].kind == Z8UI_KIND_TOGGLE && m.rows[i].checked == 0u);
        assert(m.rows[i].help[0] != '\0');
    }

    /* Toggle CL 10 fps -> CL Speeds becomes Custom independently */
    z8_features_press(0u, &z8_features[0].rows[2].rows[0]);
    assert(g_bp_applied[5] == 1u);
    u.feature_sub = 0u;
    g_test_lang = EXT_LANG_EN;
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(strcmp(m.rows[1].value, "Custom") == 0);
    assert(strcmp(m.rows[2].value, "Custom") == 0);

    printf("PASS: Z8UI nested burst-precapture sub-pages (CH/CL Speeds)\n");
}
#endif

int main(void) {
#ifdef TEST_Z8UI_BURST_SUBPAGE
    test_burst_subpage_model();
    return 0;
#endif
    assert(z8_feature_menus == TEST_Z8UI_EXPECT_MENUS);
    card_format();
    z8_features_load();
    memset(&g_snap, 0, sizeof(g_snap));

    ExtUiCtx u;
    Z8UiAbiPageModel m;
    memset(&u, 0, sizeof(u));
    memset(&m, 0, sizeof(m));

    /* 1. Root page with manifest modules -> 8 fixed + N manifest + 1 diag (Back stripped, no truncation!) */
    u.view = VIEW_ROOT;
    g_test_lang = EXT_LANG_EN;
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(m.page_id == VIEW_ROOT);
    assert(m.title[0] == '\0'); /* root falls back to Z8UI chrome title */
    assert(m.count == 8u + z8_feature_menus + 1u);
    assert(u.z8ui_shown_count == 8u + z8_feature_menus + 1u);

    /* Row 8: hs-rate (LINK with dynamic value) */
    assert(m.rows[8].kind == Z8UI_KIND_LINK);
    assert(strcmp(m.rows[8].label, "Burst speed") == 0);
    assert(strcmp(m.rows[8].value, "C30/C120 00") == 0);
    assert(m.rows[8].help[0] != '\0');

    /* Row 9: video-dual-card (LINK) */
    assert(m.rows[9].kind == Z8UI_KIND_LINK);
    assert(strcmp(m.rows[9].label, "Video Dual-Card") == 0);
    assert(strcmp(m.rows[9].value, "Stock") == 0);

    /* Row 10: dx-fx (standard Off/On -> TOGGLE switch, suppresses value string!) */
    assert(m.rows[10].kind == Z8UI_KIND_TOGGLE);
    assert(m.rows[10].checked == 0u);
    assert(strcmp(m.rows[10].label, "FX Area with DX Lens") == 0);
    assert(m.rows[10].value[0] == '\0');

    /* Toggle dx-fx on and rebuild model */
    z8_features_press(2u, &z8_features[2].root);
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(m.rows[10].kind == Z8UI_KIND_TOGGLE);
    assert(m.rows[10].checked == 1u);
    assert(g_applied[2][0] == 1u);

    /* Row 11: gyroflow (3-state CHOICE: Off -> On -> Raw gyro) */
    assert(m.rows[11].kind == Z8UI_KIND_CHOICE);
    assert(strcmp(m.rows[11].label, "Gyroflow data") == 0);
    assert(strcmp(m.rows[11].value, "Off") == 0);
    z8_features_press(3u, &z8_features[3].root);
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(strcmp(m.rows[11].value, "On") == 0);
    z8_features_press(3u, &z8_features[3].root);
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(strcmp(m.rows[11].value, "Raw gyro") == 0);

    /* Row 12: dx-fx-sim (4-state CHOICE) */
    assert(m.rows[12].kind == Z8UI_KIND_CHOICE);
    assert(strcmp(m.rows[12].label, "DX lens test") == 0);
    assert(strcmp(m.rows[12].value, "Off") == 0);

    /* Trailing rows: optional 6th manifest module + Diagnostics (index >= EXT_CHILD_ROWS, zero truncation!) */
    if (z8_feature_menus >= 6u) {
        assert(m.rows[13].kind == Z8UI_KIND_TOGGLE);
        assert(strcmp(m.rows[13].label, "Extra Toggle") == 0);
    }
    assert(m.rows[8u + z8_feature_menus].kind == Z8UI_KIND_LINK);
    assert(strcmp(m.rows[8u + z8_feature_menus].label, "Diagnostics & Reset") == 0);

    /* Native 0x5D5 fallback (strip_back == 0, safe_bypass == 0): must cap at
     * EXT_CHILD_ROWS (15) by truncating dynamic items while preserving both
     * Diagnostics and Back rows intact. */
    u.z8ui_strip_back = 0u;
    u.z8ui_active = 0u;
    uint32_t fb_hash = 0u;
    uint32_t fb_cnt = ext_layout_and_hash(&u, z8ui_page(VIEW_ROOT), &g_snap, EXT_LANG_EN, 0u, &fb_hash);
    assert(fb_cnt == EXT_CHILD_ROWS);
    assert(u.shown_count == EXT_CHILD_ROWS);
    for (uint32_t r = 0u; r < 8u; ++r) assert((u.shown[r] & 0x80u) == 0u);
    for (uint32_t r = 8u; r < EXT_CHILD_ROWS - 2u; ++r) assert(u.shown[r] == (uint8_t)(0x80u | (r - 8u)));
    assert(z8ui_page(VIEW_ROOT)->rows[u.shown[EXT_CHILD_ROWS - 2u]].kind == Z8UI_KIND_LINK);
    assert(z8ui_page(VIEW_ROOT)->rows[u.shown[EXT_CHILD_ROWS - 1u]].kind == Z8UI_KIND_BACK);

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
    g_test_lang = EXT_LANG_EN;
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(strcmp(m.rows[9].value, "Custom") == 0);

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

    /* 7. Bird AF settings submenu (VIEW_AF_OPT link + VIEW_BIRD 10 rows + gray gating + toggle/choice kinds) */
    g_snap.safe_bypass = 0u;
    g_snap.af_bird_on = 0u;
    memset(&g_snap.af_bird, 0, sizeof(g_snap.af_bird));
    g_test_lang = EXT_LANG_EN;
    u.view = VIEW_AF_OPT;
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(m.count >= 2u);
    assert(m.rows[0].kind == Z8UI_KIND_TOGGLE && m.rows[0].checked == 0u);
    assert(m.rows[1].kind == Z8UI_KIND_LINK && m.rows[1].state == 1u);
    assert(strcmp(m.rows[1].label, "Bird AF settings") == 0);
    assert(m.rows[1].help[0] != 0);

    u.view = VIEW_BIRD;
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(m.page_id == VIEW_BIRD);
    assert(strcmp(m.title, "Bird AF settings") == 0);
    assert(m.count == 10u);
    for (uint32_t bi = 0u; bi < 10u; ++bi) {
        assert(m.rows[bi].state == 1u); /* gray when Bird AF boost is off */
        assert(m.rows[bi].help[0] != 0);
    }

    g_snap.af_bird_on = 1u;
    g_test_lang = EXT_LANG_ZH_CN;
    u.view = VIEW_AF_OPT;
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(m.rows[1].kind == Z8UI_KIND_LINK && m.rows[1].state == 0u);
    assert(strcmp(m.rows[1].label, "\xe9\xb8\x9f\xe7\xb1\xbb\xe5\xaf\xb9\xe7\x84\xa6\xe8\xae\xbe\xe7\xbd\xae") == 0);

    u.view = VIEW_BIRD;
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    assert(strcmp(m.title, "\xe9\xb8\x9f\xe7\xb1\xbb\xe5\xaf\xb9\xe7\x84\xa6\xe8\xae\xbe\xe7\xbd\xae") == 0);
    assert(m.count == 10u);
    assert(m.rows[0].kind == Z8UI_KIND_CHOICE && m.rows[0].state == 0u && strcmp(m.rows[0].value, "1/1250") == 0);
    assert(m.rows[1].kind == Z8UI_KIND_CHOICE && m.rows[1].state == 0u);
    assert(m.rows[2].kind == Z8UI_KIND_CHOICE && m.rows[2].state == 0u);
    /* Single-point, Dynamic-area, 3D, FTZ at 120, FTZ limiter, screen at 120, bursts at 120: how each comes, then pressed once */
    static const uint8_t at_first[7] = { 0u, 1u, 1u, 1u, 0u, 0u, 1u };
    for (uint32_t bi = 0u; bi < 7u; ++bi)
        assert(m.rows[3u + bi].kind == Z8UI_KIND_TOGGLE && m.rows[3u + bi].checked == at_first[bi] && m.rows[3u + bi].value[0] == 0);
    for (uint32_t bi = 0u; bi < 7u; ++bi) z8_bird_menu_press(&g_snap.af_bird, 4u + bi);
    memset(&m, 0, sizeof(m));
    assert(ext_z8ui_build_model(&u, &m) == 0);
    for (uint32_t bi = 0u; bi < 7u; ++bi) assert(m.rows[3u + bi].checked == !at_first[bi]);

    /* 8. Non-first-open Z8UI failure fallback (first_open==0, relayout==0) must close
     *    the active host and reset u.bound=0 so apply_layout() still runs even when Z8UI
     *    row_count and native 15-row fallback count are both 15 (6 dynamic modules). */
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
