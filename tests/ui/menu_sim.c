/* SPDX-License-Identifier: GPL-3.0-only
 * Runs the real Page 0x5D5 controller (ext_menu_ui.c) on the host and prints what a
 * user would see and what every OK press would do.
 *
 *   menu_sim snapshot        fixed settings, every page, every language (the committed snapshot)
 *   menu_sim show PAGE       one page as text, all languages (PAGE is an ID of core/ui/pages.def)
 *   menu_sim fuzz N [SEED]   N random valid settings; only useful to compare two builds
 */
#include <stdio.h>
#include <stdlib.h>
#include "ext_menu_ui.c"

/* ---- simulated camera ---------------------------------------------------- */
Z8NfControlState z8_nf_host_ctrl;
static ExtSnapshot g_snap;
static uint32_t g_lang;
static uint16_t g_text[TITLE_SLOT + 1u][64];
static uint8_t  g_gray[EXT_CHILD_ROWS], g_off[EXT_CHILD_ROWS];
static uint8_t  g_widget[EXT_CHILD_ROWS + 2u][0x140];
static uint8_t  g_value[EXT_CHILD_ROWS][0x140], g_arrow[EXT_CHILD_ROWS][0x140];
static uint8_t  g_toggle[EXT_CHILD_ROWS], g_value_on[EXT_CHILD_ROWS];
static uint32_t g_value_slot[EXT_CHILD_ROWS];
/* Optional example modules start with no settings. A preview cannot write
 * a card, so leave writes trapped and keep edits in the settings cache. */
void demo_apply(const uint8_t *values) { (void)values; }
uint32_t z8_file_read(const char *name, void *to, uint32_t capacity) { return 0; }
int z8_files_complete(void) { return 1; }
int z8_file_write(const char *name, const void *from, uint32_t bytes) { abort(); }
static uint8_t  g_ram[0x30000], g_rom[0x400], g_lever[2][16];
static FxNativePage g_page;
static uint32_t g_slots, g_play = 1u, g_session = 1u;

static void     r_none(void) {}
static uint32_t r_play(void) { return g_play; }
static void     r_say_play(void) { printf("    exit to playback\n"); }
static void     r_say_lv(void) { printf("    exit to live view\n"); }
static void    *r_page(void) { return &g_page; }
static void    *r_widget(uint32_t item, void *at) {
    (void)at;
    if (item >= EXT_ROW_BASE_ITEM && item < EXT_ROW_BASE_ITEM + EXT_CHILD_ROWS) return g_widget[item - EXT_ROW_BASE_ITEM];
    return g_widget[item == TITLE_WIDGET ? EXT_CHILD_ROWS : EXT_CHILD_ROWS + 1u];
}
static void *r_child(void *p, uint32_t item, uint32_t kind) {
    unsigned i = item - EXT_ROW_BASE_ITEM;
    if (i >= EXT_CHILD_ROWS) return NULL;
    return kind == VALUE_CHILD ? g_value[i] : kind == ARROW_CHILD ? g_arrow[i] : NULL;
}
static void r_switch(void *child, uint32_t value) {
    for (unsigned i = 0; i < EXT_CHILD_ROWS; ++i) {
        if (child == g_value[i]) { g_toggle[i] = (uint8_t)(1u + !!value); return; }
    }
    abort();
}
static void r_dynamic(void *child, uint32_t on) {
    for (unsigned i = 0; i < EXT_CHILD_ROWS; ++i) {
        if (child == g_value[i]) { g_value_on[i] = (uint8_t)!!on; return; }
    }
}
static void     r_p(void *p) { (void)p; }
static void     r_pu(void *p, uint32_t a) { (void)p; (void)a; }
static void     r_puu(void *p, uint32_t a, uint32_t b) { (void)p; (void)a; (void)b; }
static void     r_rect(void *p, const int16_t *r) { (void)p; (void)r; }
static void     r_wide(const uint16_t *s, uint32_t slot, uint32_t font) {
    uint32_t n = 0u;
    (void)font;
    if (slot < TEXT_BASE || slot > TEXT_BASE + TITLE_SLOT) abort();
    while (n < 63u && s[n]) { g_text[slot - TEXT_BASE][n] = s[n]; ++n; }
    g_text[slot - TEXT_BASE][n] = 0u;
}
static int      r_bind(void *p, uint32_t slot, uint32_t kind) {
    (void)kind;
    for (unsigned i = 0; i < EXT_CHILD_ROWS; ++i) {
        if (p == g_value[i]) { g_value_slot[i] = slot; break; }
    }
    return 1;
}
static uint32_t r_lang(void) { return g_lang; }
static uint32_t r_font(uint32_t a, uint32_t b) { (void)a; (void)b; return 0u; }
static uint32_t r_count(void *p) {
    uint32_t n = 0u;
    (void)p;
    for (uint32_t i = 0u; i < EXT_CHILD_ROWS; ++i) n += !g_off[i];
    return n;
}
static void     r_gray(void *p, uint32_t item, uint32_t on) { (void)p; g_gray[item - EXT_ROW_BASE_ITEM] = (uint8_t)!!on; }
static void     r_disable(void *p, uint32_t row, uint32_t on) { (void)p; g_off[row] = (uint8_t)!!on; }
static uint32_t r_view(uint32_t v) { return v; }
static void     r_vset(uint32_t v, const int16_t *r) { (void)v; (void)r; }
static void     r_vget(uint32_t v, int16_t *r) { (void)v; memset(r, 0, 8u); }
static void     r_mark(void *p, uintptr_t f) { (void)p; (void)f; }
static void     r_redraw(uintptr_t f, uint32_t a, uint32_t b) { (void)f; (void)a; (void)b; }
static int      r_timer(uint32_t slot, uint32_t ms, void (*cb)(void)) { (void)slot; (void)ms; (void)cb; return 1; }
static void     r_cancel(uint32_t slot) { (void)slot; }
static void    *r_alloc(uint32_t n, uint32_t f) { (void)f; return calloc(1u, n); }
static void     r_back(void *a) { (void)a; printf("    stock back\n"); }

void *menu_sim_rom(uint64_t address) {
#define ROM(a, f) case UINT64_C(a): return (void *)(uintptr_t)(f)
    switch (address) {
    ROM(0x403f19c4, r_pu); ROM(0x405121e4, r_switch); ROM(0x403f6298, r_pu);
    ROM(0x403ac964, r_play);    ROM(0x403b1bb0, r_say_play); ROM(0x403b1c1c, r_say_lv);
    ROM(0x403dbdb4, r_page);    ROM(0x4039e810, r_widget);   ROM(0x4050a6f0, r_child);
    ROM(0x402e76d4, r_none);    ROM(0x403f62b4, r_pu);       ROM(0x403f621c, r_dynamic);
    ROM(0x403f6254, r_puu);     ROM(0x403f2a58, r_wide);     ROM(0x4031e178, r_bind);
    ROM(0x4032db54, r_lang);    ROM(0x4032e19c, r_font);     ROM(0x403b0c90, r_p);
    ROM(0x403afed4, r_count);   ROM(0x403b1a5c, r_gray);     ROM(0x403b1ed0, r_disable);
    ROM(0x403aff78, r_puu);     ROM(0x403ae874, r_p);        ROM(0x403aeb38, r_p);
    ROM(0x403aec24, r_p);       ROM(0x403aed8c, r_p);        ROM(0x403d8864, r_pu);
    ROM(0x4031e2a8, r_rect);    ROM(0x403f0db8, r_view);     ROM(0x4039ecc4, r_vset);
    ROM(0x4039ed6c, r_vget);    ROM(0x4039e848, r_mark);
    ROM(0x403efed8, r_redraw);  ROM(0x403d7084, r_timer);    ROM(0x403d7144, r_cancel);
    ROM(0x403b1ba4, r_back);    ROM(0x40d2c408, r_alloc);
    }
    fprintf(stderr, "menu_sim: no stand-in for ROM 0x%llx\n", (unsigned long long)address);
    abort();
}

uint64_t menu_sim_mem(uint64_t a) {
    if (a >= UINT64_C(0xa032a0000) && a < UINT64_C(0xa032d0000)) return (uintptr_t)(g_ram + (a - UINT64_C(0xa032a0000)));
    if (a >= UINT64_C(0x43d6c200) && a < UINT64_C(0x43d6c600)) return (uintptr_t)(g_rom + (a - UINT64_C(0x43d6c200)));
    if (a == UINT64_C(0xa03bd062c)) return (uintptr_t)g_lever[0];
    if (a == UINT64_C(0xa03d7c94c)) return (uintptr_t)g_lever[1];
    if (a >= UINT64_C(0x40160000) && a < UINT64_C(0x44f00000)) return a; /* code address, only passed on */
    fprintf(stderr, "menu_sim: no stand-in for memory 0x%llx\n", (unsigned long long)a);
    abort();
}

/* ---- settings layer: say what the menu asked for, change nothing ---------- */
void ext_cfg_snapshot(ExtSnapshot *out) { *out = g_snap; }
void ext_cfg_apply_live(uint8_t r, uint8_t m, uint8_t k) { printf("    live req=%u mute=%u key=%u\n", r, m, k); }
void ext_cfg_apply_live_storage(uint8_t v) { printf("    live storage=%u\n", v); }
void ext_cfg_apply_live_format(uint8_t v) { printf("    live format=%u\n", v); }
void ext_cfg_apply_filmsim(const Z8FilmSimConfig *c) {
    printf("    film style=%u strength=%u size=%u blur=%u hdf=%u/%u scope=%u raw=%u live=%u preview=%u xm6=%u\n",
           c->film_style, c->zf_intensity, c->zf_size, c->zf_blur_mode, c->hdf_level, c->hdf_style,
           c->apply_mode, c->raw_apply, c->live_link, c->wysiwyg_preview, c->xm6_mode);
}
void ext_cfg_apply_lut(uint8_t m, uint8_t p, uint8_t s, uint8_t l) { printf("    lut master=%u preview=%u still=%u live=%u\n", m, p, s, l); }
void ext_cfg_clear_lut(void) { printf("    lut clear\n"); }
void ext_cfg_reset_lut_preview(void) { printf("    lut reset preview\n"); }
void ext_cfg_apply_portrait(uint32_t v) { printf("    portrait=%u\n", v); }
void ext_cfg_apply_sq_master(uint32_t v) { printf("    sq master=%u\n", v); }
void ext_cfg_apply_sq_reset_mode(void) { printf("    sq reset mode\n"); }
void ext_cfg_apply_faceprio(uint32_t m, uint32_t b, uint32_t s, uint32_t p, uint32_t k) {
    printf("    face mode=%u box=%u sens=%u policy=%u key=%u\n", m, b, s, p, k);
}
void ext_cfg_apply_face_auto_learn(uint32_t v) { printf("    face learn=%u\n", v); }
void ext_cfg_apply_face_gal_op(uint32_t op, uint32_t slot) { printf("    face gallery op=%u slot=%u\n", op, slot); }
void ext_cfg_follow_subject(uint32_t v) { printf("    af follow=%u\n", v); }
void ext_cfg_bird_options(const struct z8_bird_options *o) { g_snap.af_bird = *o; }
void ext_cfg_bird_af(uint32_t v) { printf("    af bird=%u\n", v); }
void ext_cfg_apply_af_opt(uint32_t m, uint32_t p, uint32_t f, uint32_t b, uint32_t w) {
    printf("    af master=%u preset=%u pol=%#x b1=%#x wave2=%u\n", m, p, f, b, w);
}
void ext_cfg_apply_af_c2(uint32_t v) { printf("    af c2=%u\n", v); }
void ext_cfg_apply_c64_limit(uint32_t v) { printf("    c64 limit=%u\n", v); }
void ext_cfg_apply_c64_hide_c20(uint32_t v) { printf("    c64 hide c20=%u\n", v); }
void ext_cfg_apply_pref_drive(uint32_t v) { printf("    card=%u\n", v); }
int  ext_cfg_delete_c64_slot(uint32_t v) { printf("    c64 delete %u\n", v); return 0; }
uint32_t ext_cfg_list_c64_slots(ExtC64SlotSummary *out, uint32_t cap) {
    uint32_t n = g_slots < cap ? g_slots : cap;
    for (uint32_t i = 0u; i < n; ++i) {
        out[i] = (ExtC64SlotSummary){ .idx = (uint8_t)(9u + i), .bank = (uint8_t)(i & 1u), .slot_num = (uint8_t)(10u + i) };
        memcpy(out[i].name, "Portra", 7u);
    }
    return n;
}
void ext_cfg_request_action(uint32_t bit) { printf("    request %#x\n", bit); }
uint32_t ext_crc32_ieee(const uint8_t *p, uint32_t n) {
    uint32_t c = ~0u;
    while (n--) { c ^= *p++; for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u))); }
    return ~c;
}
int  sq_native_lookup_text(int32_t l, uint32_t i, const uint16_t **t, uint32_t *b) { (void)l; (void)i; (void)t; (void)b; return 0; }
int  z8_sq_is_enabled(void) { return (int)g_snap.sq_master_on; }
const Z8SqG2BtnInfo *z8_sq_g2_btn_info(uint32_t bit) {
    static const Z8SqG2BtnInfo info = { .short_name = "Fn1" };
    return bit < Z8_SQ_G2_BTN_COUNT ? &info : NULL;
}
void z8_af_preset_params(uint32_t p, uint32_t *prof, uint32_t *pol, uint32_t *b1, uint8_t *w) {
    if (prof) *prof = p;
    if (pol) *pol = 0x10u + p;
    if (b1) *b1 = p;
    if (w) *w = (uint8_t)(p & 1u);
}
void z8_face_enroll_start(int32_t slot) { printf("    enroll %d\n", slot); }
void z8_face_enroll_cancel(void) { printf("    enroll cancel\n"); }
void z8_p0_grid_open(uint8_t c) { printf("    face grid %u\n", c); }
void z8_face_insp_open(uint32_t s) { printf("    face samples %u\n", s); }
int  z8_fp_photo_session(uint32_t t, uint32_t c) { printf("    photo session %u %u\n", t, c); return (int)g_session; }
uint32_t z8_nf_ptp_status_ui(uint32_t *n) { *n = 7u; return 1u; }

/* ---- driver --------------------------------------------------------------- */
static void put(const uint16_t *s, uint32_t n) {
    /* The native right column reserves a trailing space for its icon. */
    uint32_t end = 0;
    while (end < n && s[end]) ++end;
    while (end && s[end - 1u] == ' ') --end;
    for (uint32_t i = 0u; i < end; ++i) {
        uint32_t c = s[i];
        if (c == '\n') printf(" / ");
        else if (c < 0x80u) putchar((int)c);
        else if (c < 0x800u) printf("%c%c", (int)(0xc0u | (c >> 6)), (int)(0x80u | (c & 63u)));
        else printf("%c%c%c", (int)(0xe0u | (c >> 12)), (int)(0x80u | ((c >> 6) & 63u)), (int)(0x80u | (c & 63u)));
    }
}

static void select_row(uint32_t row) { g_page.selected = (uint16_t)row; g_page.scroll = 0u; }

static void enter_key(ExtUiCtx *u, uint32_t key, uint32_t expected) {
    for (uint32_t i = 0; i < u->row_count; ++i) {
        if (u->keys[i] != key) continue;
        ExtMenuAction a = {(uint8_t *)&g_page, 0x286u, UI_STAY};
        select_row(i);
        ext_menu_activate(&a);
        if (u->active && u->view == expected && u->row_count && u->row_count <= EXT_CHILD_ROWS)
            return;
        break;
    }
    fprintf(stderr, "cannot enter view %u via key %u (now %u)\n", expected, key, u->view);
    abort();
}

/* A fresh controller standing on one page, as if the user had just opened it. */
static ExtUiCtx *open_page(uint32_t view, uint32_t lang) {
    free((void *)z8_nf_host_ctrl.ext_ui_ctx);
    memset(&z8_nf_host_ctrl, 0, sizeof(z8_nf_host_ctrl));
    memset(g_text, 0, sizeof(g_text));
    memset(g_value, 0, sizeof(g_value));
    memset(g_toggle, 0, sizeof(g_toggle));
    memset(g_value_on, 0, sizeof(g_value_on));
    memset(g_value_slot, 0, sizeof(g_value_slot));
    memset(g_off, 0, sizeof(g_off));
    memset(g_gray, 0, sizeof(g_gray));
    memset(&g_page, 0, sizeof(g_page));
    g_page.identity = (EXT_CHILD_PAGE << 16) | 2u;
    g_page.descriptor = (uintptr_t)&v71nf_ext_child_desc;
    g_lang = lang;
    ext_menu_entry(&g_page);
    ExtUiCtx *u = ui_ctx_get(0);
    /* Transient views carry state from the parent. Reproduce navigation
     * instead of drawing them over an unrelated list of keys. */
    if (view == VIEW_OPTIONS) {
        enter_key(u, 0u, VIEW_LIVE);
        enter_key(u, 2u, VIEW_OPTIONS);
    } else if (view == VIEW_FEATURE) {
        enter_key(u, EXT_ROOT_FEATURES, VIEW_FEATURE);
    } else if (view == VIEW_MORE) {
        enter_key(u, EXT_MORE_KEY, VIEW_MORE);
    } else if (view != VIEW_ROOT) {
        u->view = view;
        render_view(u, u->page, 1, 0);
    }
    return u;
}

static const struct { uint32_t id; const char *name; } k_langs[] = {
    { EXT_LANG_EN, "en" }, { EXT_LANG_ZH_CN, "zh-CN" }, { EXT_LANG_ZH_TW, "zh-TW" }, { EXT_LANG_JA, "ja" }
};

static void show(uint32_t view, uint32_t lang, int help) {
    ExtUiCtx *u = open_page(view, lang);
    const Z8UiPage *page = z8ui_page(view);
    uint32_t visible = 0u;
    for (uint32_t i = 0u; page && i < page->count; ++i) visible += z8ui_state(&page->rows[i], &g_snap) != Z8UI_HIDE;
    if (visible > EXT_CHILD_ROWS) {
        fprintf(stderr, "page %u shows %u rows, the screen page has %u: split it\n", view, visible, EXT_CHILD_ROWS);
        exit(1);
    }
    printf("  title "); put(g_text[TITLE_SLOT], 64u); printf("\n");
    for (uint32_t i = 0u; i < u->row_count; ++i) {
        const uint16_t *t = NULL;
        uint32_t bytes = 0u;
        uintptr_t draw = 0u;
        memcpy(&draw, g_value[i] + 0x48u, sizeof(draw));
        printf("  %2u %c ", i, g_gray[i] ? '-' : '|');
        put(g_text[i], 64u);
        if (g_value_on[i]) {
            if (draw == DRAW_SWITCH && g_toggle[i])
                printf(" | switch %s", g_toggle[i] == 2u ? "on" : "off");
            if (g_value_slot[i] >= TEXT_BASE && g_value_slot[i] <= TEXT_BASE + TITLE_SLOT &&
                g_text[g_value_slot[i] - TEXT_BASE][0]) {
                printf(" | ");
                put(g_text[g_value_slot[i] - TEXT_BASE], 64u);
            }
        }
        printf("\n");
        if (!help) continue;
        select_row(i);
        if (v71nf_ext_menu_lookup_text((int32_t)lang, EXT_ROW_HELP_ID, &t, &bytes)) {
            printf("       ? "); put(t, bytes / 2u); printf("\n");
        }
    }
}

static void press(uint32_t view, uint32_t rows) {
    for (uint32_t i = 0u; i < rows; ++i) {
        for (uint32_t twice = 0u; twice < 2u; ++twice) {
            ExtUiCtx *u = open_page(view, EXT_LANG_EN);
            ExtMenuAction a = { (uint8_t *)&g_page, 0x286u, UI_STAY };
            printf("  OK%s %u\n", twice ? "x2" : "", i);
            for (uint32_t k = 0u; k <= twice; ++k) {
                select_row(i);
                if (u->active) ext_menu_activate(&a);
            }
            printf("    -> view %u row %u target %#x%s\n", u->view, abs_row((uint8_t *)&g_page), a.target, u->active ? "" : " closed");
            if (u->active) { printf("    first row "); put(g_text[0], 64u); printf(" | now "); put(g_text[i], 64u); printf("\n"); }
        }
    }
    ExtUiCtx *u = open_page(view, EXT_LANG_EN);
    ExtMenuAction a = { (uint8_t *)&g_page, UI_LEFT, EXT_PARENT_PAGE };
    printf("  LEFT\n");
    ext_menu_back_action(&a);
    printf("    -> view %u target %#x\n", u->view, a.target);
}

static void settings_default(void) {
    memset(&g_snap, 0, sizeof(g_snap));
    g_snap.active_drive = 1u;
    g_snap.live_req = 1u; g_snap.live_mute = 1u; g_snap.live_pb_key = 9u; g_snap.live_phase = 3u;
    g_snap.live_tx = 12u; g_snap.live_encoded = 12u; g_snap.live_pb_frames = 90u;
    g_snap.fs_cfg.zf_size = 2u;
    g_snap.c64_limit = 64u; g_snap.c64_used_slots = g_slots = 23u;
    g_snap.sq_master_on = 1u;
    g_snap.fp_mode = Z8_FP_MODE_REID; g_snap.fp_blue_box_on = 1u; g_snap.fp_active_vip_person = -1;
    g_snap.fp_person_count = 1u;
    g_snap.fp_persons[0].valid = g_snap.fp_persons[0].enabled = 1u; g_snap.fp_persons[0].angle_count = 2u;
    g_snap.af_master_on = 1u; g_snap.af_bird_on = 1u; g_snap.af_wave2_on = 1u;
    memcpy(g_snap.lut_state.active_path, "TEAL.CUBE", 10u);
}

static uint32_t g_rand;
static uint32_t rnd(uint32_t n) { g_rand = g_rand * 1664525u + 1013904223u; return (g_rand >> 8) % n; }

/* Every value the settings layer can hand to the menu (see fs_cfg_finalize, ext_cfg_snapshot). */
static void settings_random(void) {
    ExtSnapshot *s = &g_snap;
    memset(s, 0, sizeof(*s));
    s->safe_bypass = rnd(6u) == 0u; s->bypass_reason = s->safe_bypass ? 1u + rnd(2u) : 0u;
    s->active_drive = 1u + rnd(2u); s->pref_drive = rnd(3u);
    s->live_req = (uint8_t)rnd(2u); s->live_mute = (uint8_t)rnd(2u); s->live_pb_key = rnd(2u) ? 9u : 0u;
    s->live_phase = (uint8_t)rnd(8u); s->live_storage = rnd(2u) ? 2u : 0u; s->live_format = (uint8_t)rnd(EXT_LP_FMT_COUNT);
    s->live_tx = rnd(1000u); s->live_tx_err = rnd(3u); s->live_encoded = rnd(1000u); s->live_pb_frames = rnd(100000u);
    s->fs_cfg.film_style = rnd(2u) ? Z8_STYLE_NIKON_ZF : Z8_STYLE_OFF;
    s->fs_cfg.zf_intensity = (uint8_t)rnd(Z8_ZF_INTENSITY_MAX + 1u); s->fs_cfg.zf_size = (uint8_t)(1u + rnd(3u));
    s->fs_cfg.zf_blur_mode = (uint8_t)rnd(2u); s->fs_cfg.hdf_level = (uint8_t)rnd(Z8_HDF_STRONG + 1u);
    s->fs_cfg.hdf_style = (uint8_t)rnd(Z8_HDF_STYLE_COUNT); s->fs_cfg.apply_mode = (uint8_t)rnd(2u);
    s->fs_cfg.raw_apply = (uint8_t)rnd(Z8_RAW_APPLY_COUNT); s->fs_cfg.live_link = (uint8_t)rnd(2u);
    s->fs_cfg.wysiwyg_preview = (uint8_t)rnd(2u); s->fs_cfg.xm6_mode = (uint8_t)rnd(2u);
    s->xm6_diag_state = rnd(4u);
    s->lut_state.master_on = (uint8_t)rnd(2u); s->lut_state.preview_on = (uint8_t)rnd(2u);
    s->lut_state.still_on = (uint8_t)rnd(2u); s->lut_state.live_on = (uint8_t)rnd(2u);
    if (rnd(2u)) memcpy(s->lut_state.active_path, "FILM/KODAK_2383.CUBE", 21u);
    s->portrait_on = rnd(2u);
    s->c64_limit = rnd(4u) == 0u ? 0u : rnd(3u) == 0u ? 9u : rnd(2u) ? 32u : 64u;
    s->c64_hide_c20 = rnd(2u); s->c64_used_slots = g_slots = rnd(3u) ? rnd(111u) : 0u;
    s->sq_master_on = rnd(2u); s->sq_mode = rnd(Z8_SQ_MODE_COUNT); s->sq_g2_btn_mask[0] = rnd(0x400u);
    s->fp_mode = rnd(4u); s->fp_blue_box_on = rnd(2u); s->fp_sensitivity = rnd(Z8_FP_SENS_COUNT);
    s->fp_person_count = rnd(Z8_ENROLL_MAX_UI_PERSONS + 1u); s->fp_active_vip_person = -1;
    for (uint32_t i = 0u; i < s->fp_person_count; ++i) { s->fp_persons[i].valid = 1u; s->fp_persons[i].enabled = (uint8_t)rnd(2u); }
    s->fp_enroll_state = rnd(5u) ? Z8_ENROLL_IDLE : Z8_ENROLL_IDLE + 1u;
    s->af_master_on = rnd(2u); s->af_preset = rnd(Z8_AF_PRESET_COUNT); s->af_follow_subject = rnd(2u);
    s->af_pol_feat_mask = rnd(256u); s->af_b1_feat_mask = rnd(32u) | (rnd(4u) << Z8_AF_STRATEGY_SHIFT);
    s->af_wave2_on = rnd(2u); s->af_birds = rnd(2u); s->af_bird_on = rnd(2u); s->af_c2_hd_mode = rnd(Z8_AF_C2_COUNT);
    g_lever[0][0] = (uint8_t)rnd(2u); g_play = rnd(2u); g_session = rnd(2u);
}

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "snapshot";
    settings_default();
    z8_features_load();
    if (!strcmp(mode, "show") && argc > 2) {
        uint32_t view = Z8UI_VIEW_COUNT;
#define Z8UI_PAGE(id, number, name, source) if (!strcmp(argv[2], #id)) view = number;
#define Z8UI_LEGACY(id, number) if (!strcmp(argv[2], #id)) view = number;
#include "pages.def"
#undef Z8UI_PAGE
#undef Z8UI_LEGACY
        if (view == Z8UI_VIEW_COUNT) { fprintf(stderr, "no page %s in core/ui/pages.def\n", argv[2]); return 2; }
        for (uint32_t l = 0u; l < 4u; ++l) { printf("[%s]\n", k_langs[l].name); show(view, k_langs[l].id, 1); }
        return 0;
    }
    if (!strcmp(mode, "fuzz") && argc > 2) {
        uint32_t n = (uint32_t)strtoul(argv[2], NULL, 0);
        g_rand = argc > 3 ? (uint32_t)strtoul(argv[3], NULL, 0) : 1u;
        for (uint32_t i = 0u; i < n; ++i) {
            settings_random();
            for (uint32_t v = 0u; v < Z8UI_VIEW_COUNT; ++v) {
                if (g_snap.safe_bypass && v != VIEW_ROOT && v != VIEW_DIAG) continue;
                printf("round %u view %u\n", i, v);
                show(v, k_langs[i & 3u].id, 1);
                press(v, ui_ctx_get(0)->row_count);
            }
        }
        return 0;
    }
    if (!strcmp(mode, "snapshot")) {
        for (uint32_t safe = 0u; safe < 3u; ++safe) {
            g_snap.safe_bypass = !!safe;
            g_snap.bypass_reason = safe;
            for (uint32_t v = 0u; v <= (safe ? 0u : Z8UI_VIEW_COUNT - 1u); ++v) {
                printf("== view %u%s\n", v, safe == 0u ? "" : safe == 1u ? " (no card)" : " (SAFE.FLAG)");
                for (uint32_t l = 0u; l < 4u; ++l) { printf("[%s]\n", k_langs[l].name); show(v, k_langs[l].id, 1); }
                press(v, ui_ctx_get(0)->row_count);
            }
        }
        return 0;
    }
    fprintf(stderr, "usage: menu_sim snapshot | show PAGE | fuzz N [SEED]\n");
    return 2;
}
