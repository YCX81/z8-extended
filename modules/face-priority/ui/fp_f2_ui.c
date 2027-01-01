/* SPDX-License-Identifier: GPL-3.0-only
 * Nikon Z8 C 4.71 — Native Photo f2 Custom Controls (shooting) Face Priority UI.
 *
 * Linked strictly inside Bank 29 .fp_f2_menu (0x40B6B000..0x40B70000, 20 KiB).
 * Exact architectural twin of Video g2 S&Q (sq_native_ui.c + sq_engine.c):
 *   - Page 0x1D1 (f2 Grid): overlays child function icon (0x4BA7) with 0x810D;
 *     stock NVRAM = 0 (None) automatically renders plain [Btn] on row_w!
 *   - Page 0x221 (f2 Picker): preserves stock Rows 0..118 1-to-1, wraps Row 118
 *     (None) to clear binding, appends Row 119 (0x3012) Registered Face Priority.
 *   - Hook 21 (0x405352FC): overrides bottom focus label on Page 0x1D1 to 0x1F6E.
 *
 * ZERO writable .data/.bss globals, strict scalar (-mgeneral-regs-only, 0 FP/NEON,
 * 0 Q-spills, 0 LL/SC). All LABEL4(...) strings are Stage 3 CJK font audited (0 missing).
 */
#include "fp_f2_ui.h"
#include "ext_menu.h"

#if defined(__aarch64__) && !defined(V71R7_HOST_TEST)
#define FP_F2_TEXT   __attribute__((section(".fp_f2_menu.text")))
#define FP_F2_RODATA __attribute__((section(".rodata.fp_f2")))
#else
#define FP_F2_TEXT
#define FP_F2_RODATA
#endif

/* ============================================================================
 * 1. Verified 16 Physical Body Buttons on Photo f2 (Page 0x1D1)
 * ============================================================================
 * Verified against Z8 C3.11 tables 0x42B0F258 / 0x42B0F3D8 / 0x42B0F568,
 * SettingDB table 0x42B16670, per-button left-icon tables 0x42B0F090, and
 * MCU Key Decoder 0x41020800..0x41020F80 (Hook 6 @ 0x41020F80).
 */
static const Z8FpF2BtnInfo k_fp_f2_buttons[Z8_FP_F2_BTN_COUNT] FP_F2_RODATA = {
    /* bit  0 */ {  0u, 0x3254u, UINT32_C(0x02001745), 0u, UINT32_C(0x00004000), 0x10d4u, 0u, "Fn1"   },
    /* bit  1 */ {  1u, 0x3255u, UINT32_C(0x0200174D), 2u, UINT32_C(0x00004000), 0x10d6u, 0u, "Fn2"   },
    /* bit  2 */ {  2u, 0x3260u, UINT32_C(0x020017C4), 1u, UINT32_C(0x02000000), 0x05fdu, 0u, "V-Fn"  },
    /* bit  3 */ {  4u, 0x358Bu, UINT32_C(0x020017C6), 2u, UINT32_C(0x00002000), 0x10d8u, 0u, "Fn3"   },
    /* bit  4 */ {  5u, 0x3257u, UINT32_C(0x02001755), 0u, UINT32_C(0x00200000), 0x10d3u, 0u, "AF-ON" },
    /* bit  5 */ {  6u, 0x3581u, UINT32_C(0x0200175B), 2u, UINT32_C(0x00008000), 0x05fbu, 0u, "Sub-C" },
    /* bit  6 */ {  7u, 0x3636u, UINT32_C(0x02001C25), 2u, UINT32_C(0x00100000), 0x174cu, 0u, "DISP"  },
    /* bit  7 */ {  9u, 0x36A4u, UINT32_C(0x02006300), 1u, UINT32_C(0x00000002), 0x1767u, 0u, "Play"  },
    /* bit  8 */ { 10u, 0x3262u, UINT32_C(0x02001A20), 1u, UINT32_C(0x00000100), 0x133du, 0u, "V-MS"  },
    /* bit  9 */ { 11u, 0x3261u, UINT32_C(0x020017C8), 0u, UINT32_C(0x00100000), 0x10dbu, 0u, "V-AF"  },
    /* bit 10 */ { 12u, 0x3582u, UINT32_C(0x02001761), 1u, UINT32_C(0x00002000), 0x120au, 0u, "REC"   },
    /* bit 11 */ { 13u, 0x3627u, UINT32_C(0x02001AF8), 0u, UINT32_C(0x00000400), 0x1745u, 0u, "+/-"   },
    /* bit 12 */ { 14u, 0x3628u, UINT32_C(0x02001AF9), 1u, UINT32_C(0x20000000), 0x1746u, 0u, "ISO"   },
    /* bit 13 */ { 16u, 0x36A6u, UINT32_C(0x02006302), 0u, UINT32_C(0x00800000), 0x1765u, 0u, "BKT"   },
    /* bit 14 */ { 17u, 0x36A3u, UINT32_C(0x02006301), 1u, UINT32_C(0x40000000), 0x1305u, 0u, "WB"    },
    /* bit 15 */ { 19u, 0x3711u, UINT32_C(0x02007800), 1u, UINT32_C(0x08000000), 0x184fu, 0u, "Rel"   },
};

#ifdef Z8_BIRD_AF
/* The two buttons on the lens. modules/bird-af reads them on their own way through the camera. */
static const Z8FpF2BtnInfo k_fp_f2_lens_buttons[Z8_BIRD_BUTTONS - Z8_FP_F2_BTN_COUNT] FP_F2_RODATA = {
    { 18u, 0x3258u, UINT32_C(0x02001763), 0u, UINT32_C(0x00000080), 0u, 0u, "L-Fn"  },
    { 21u, 0x3259u, UINT32_C(0x02001767), 0u, UINT32_C(0x00001000), 0u, 0u, "L-Fn2" },
};
#endif

/* ============================================================================
 * 2. Multilingual UTF-16LE Strings (0x1F6E Title & 0x1F6F Help — Stage 3 Audited)
 * ============================================================================ */
typedef struct {
    const uint16_t *en;
    const uint16_t *sc;
    const uint16_t *tc;
    const uint16_t *ja;
} FpF2Label4;

#define FP_F2_W(s) ((const uint16_t *)u##s)
#define LABEL4(en_s, sc_s, tc_s, ja_s) { FP_F2_W(en_s), FP_F2_W(sc_s), FP_F2_W(tc_s), FP_F2_W(ja_s) }

static const FpF2Label4 k_fp_f2_title FP_F2_RODATA = LABEL4(
    "Registered face priority",
    "注册人脸优先",
    "註冊人臉優先",
    "登録顔優先"
);

static const FpF2Label4 k_fp_f2_help FP_F2_RODATA = LABEL4(
    "Press to toggle Registered Face Priority; hold to open the 2x4 VIP face grid.",
    "短按切换注册人脸优先开关，长按打开 2x4 VIP 人脸列表。",
    "短按切換註冊人臉優先開關，長按開啟 2x4 VIP 人臉列表。",
    "短押しで登録顔優先を切替え、長押しで 2x4 VIP 顔一覧を開きます。"
);

#ifdef Z8_BIRD_AF
#include "z8_features.h"
_Static_assert(sizeof(Z8Text) == sizeof(FpF2Label4) && offsetof(Z8Text, en) == offsetof(FpF2Label4, en) && offsetof(Z8Text, sc) == offsetof(FpF2Label4, sc)
    && offsetof(Z8Text, tc) == offsetof(FpF2Label4, tc) && offsetof(Z8Text, ja) == offsetof(FpF2Label4, ja), "the texts of Bird AF are read as labels");
static const uint16_t k_fp_f2_bird_icons[Z8_BIRD_KEYS - 1u] FP_F2_RODATA = {
    0x1682u, 0x1681u, 0x125Fu, 0x0DF1u, 0x0D59u, 0x146Du, 0x0D4Fu, 0x0D6Cu, 0x14FEu, 0x1203u,
};
#endif

static FP_F2_TEXT const uint16_t *fp_f2_pick4(const FpF2Label4 *l, uint32_t lang) {
    if (lang == EXT_LANG_ZH_CN) return l->sc;
    if (lang == EXT_LANG_ZH_TW) return l->tc;
    if (lang == EXT_LANG_JA)    return l->ja;
    return l->en;
}

FP_F2_TEXT int fp_f2_lookup_text(uint32_t lang, uint32_t id,
                                 const uint16_t **text, uint32_t *bytes) {
    if (!text || !bytes) return 0;
    const FpF2Label4 *lbl = NULL;
    if (id == Z8_FP_F2_TITLE_TEXT_ID)      lbl = &k_fp_f2_title;
    else if (id == Z8_FP_F2_HELP_TEXT_ID)  lbl = &k_fp_f2_help;
#ifdef Z8_BIRD_AF
    else if (id - Z8_FP_F2_BIRD_TEXT < 2u * (Z8_BIRD_KEYS - 1u)) lbl = (const FpF2Label4 *)z8_bird_key_text(id - Z8_FP_F2_BIRD_TEXT);
#endif
    else return 0;
    const uint16_t *s = fp_f2_pick4(lbl, lang);
    uint32_t n = 0u;
    while (s[n]) ++n;
    *text  = s;
    *bytes = n * (uint32_t)sizeof(uint16_t);
    return 1;
}

/* ============================================================================
 * 3. Platform ROM Abstractions (Bare-Metal EL1 vs Host ASan+UBSan Unit Tests)
 * ============================================================================ */
#ifdef V71R7_HOST_TEST

__attribute__((weak)) Z8FpF2State z8_fp_f2_host_state;
__attribute__((weak)) Z8FpF2HostMocks z8_fp_f2_host_mocks;

static inline void *fp_f2_rom_current_page(void) {
    return z8_fp_f2_host_mocks.current_page ? z8_fp_f2_host_mocks.current_page() : NULL;
}
static inline void fp_f2_rom_get_parent(void **out, uint32_t depth) {
    if (z8_fp_f2_host_mocks.get_parent) z8_fp_f2_host_mocks.get_parent(out, depth);
    else if (out) *out = NULL;
}
static inline void *fp_f2_rom_find_widget(uint32_t item_id, void *parent_ctx) {
    return z8_fp_f2_host_mocks.find_widget ? z8_fp_f2_host_mocks.find_widget(item_id, parent_ctx) : NULL;
}
static inline void *fp_f2_rom_find_child(void *page, uint32_t item_id, uint32_t child_id) {
    return z8_fp_f2_host_mocks.find_child ? z8_fp_f2_host_mocks.find_child(page, item_id, child_id) : NULL;
}
static inline void *fp_f2_rom_find_child_w(void *row_w, uint32_t child_id) {
    return z8_fp_f2_host_mocks.find_child_w ? z8_fp_f2_host_mocks.find_child_w(row_w, child_id) : NULL;
}
static inline void fp_f2_rom_set_res(void *w, uint32_t res_id) {
    if (z8_fp_f2_host_mocks.set_res) z8_fp_f2_host_mocks.set_res(w, res_id);
}
static inline void fp_f2_rom_set_attr1(void *w, uint32_t a, uint32_t b) {
    if (z8_fp_f2_host_mocks.set_attr1) z8_fp_f2_host_mocks.set_attr1(w, a, b);
}
static inline void fp_f2_rom_set_attr2(void *w, uint32_t a, uint32_t b) {
    if (z8_fp_f2_host_mocks.set_attr2) z8_fp_f2_host_mocks.set_attr2(w, a, b);
}
static inline uint32_t fp_f2_rom_get_setting(uint32_t setting_id) {
    return z8_fp_f2_host_mocks.get_setting ? z8_fp_f2_host_mocks.get_setting(setting_id) : 0u;
}
static inline void fp_f2_rom_set_setting(uint32_t setting_id, uint32_t val) {
    if (z8_fp_f2_host_mocks.set_setting) z8_fp_f2_host_mocks.set_setting(setting_id, val);
}
static inline void fp_f2_rom_row_disable(void *page, uint32_t row, uint32_t dis) {
    if (z8_fp_f2_host_mocks.row_disable) z8_fp_f2_host_mocks.row_disable(page, row, dis);
}
static inline void fp_f2_rom_item_focus(void *page, uint32_t item_id) {
    if (z8_fp_f2_host_mocks.item_focus) z8_fp_f2_host_mocks.item_focus(page, item_id);
}
static inline void fp_f2_rom_item_mark(void *page, uint32_t item_id, uint32_t mark) {
    if (z8_fp_f2_host_mocks.item_mark) z8_fp_f2_host_mocks.item_mark(page, item_id, mark);
}
static inline int fp_f2_rom_grid_entry(void *page) {
    return z8_fp_f2_host_mocks.grid_entry ? z8_fp_f2_host_mocks.grid_entry(page) : 0;
}
static inline int fp_f2_rom_grid_refresh(void *page) {
    return z8_fp_f2_host_mocks.grid_refresh ? z8_fp_f2_host_mocks.grid_refresh(page) : 0;
}
static inline int fp_f2_rom_pick_entry(void *page) {
    return z8_fp_f2_host_mocks.pick_entry ? z8_fp_f2_host_mocks.pick_entry(page) : 0;
}
static inline int fp_f2_rom_pick_select(void *action) {
    return z8_fp_f2_host_mocks.pick_select ? z8_fp_f2_host_mocks.pick_select(action) : 0;
}
static inline uint32_t fp_f2_rom_get_btn_val(void *page, uint32_t btn_row) {
    return z8_fp_f2_host_mocks.get_btn_val ? z8_fp_f2_host_mocks.get_btn_val(page, btn_row) : 0u;
}
static inline uint32_t fp_f2_rom_unpair_a(uint32_t btn_row, uint32_t old_val) {
    return z8_fp_f2_host_mocks.unpair_a ? z8_fp_f2_host_mocks.unpair_a(btn_row, old_val) : 0x1D8u;
}
static inline uint32_t fp_f2_rom_unpair_b(uint32_t btn_row, uint32_t old_val) {
    return z8_fp_f2_host_mocks.unpair_b ? z8_fp_f2_host_mocks.unpair_b(btn_row, old_val) : 0x1D8u;
}

static FP_F2_TEXT void fp_f2_mark_save_dirty(void) {
    __atomic_fetch_or(&z8_nf_ctrl()->save_dirty_mask, Z8_NF_SAVE_FACEPRIO, __ATOMIC_RELEASE);
}

#else /* Bare-metal AArch64 EL1 */

#define FP_F2_FN(address, type) ((type)(uintptr_t)UINT64_C(address))
#define ROM_CURRENT_PAGE    FP_F2_FN(0x403dbdb4, void *(*)(void))
#define ROM_GET_PARENT      FP_F2_FN(0x403dbca8, void (*)(void **, uint32_t))
#define ROM_FIND_WIDGET     FP_F2_FN(0x4039e810, void *(*)(uint32_t, void *))
#define ROM_FIND_CHILD      FP_F2_FN(0x4050a6f0, void *(*)(void *, uint32_t, uint32_t))
#define ROM_FIND_CHILD_W    FP_F2_FN(0x403f19f0, void *(*)(void *, uint32_t))
#define ROM_SET_RES         FP_F2_FN(0x403f645c, void (*)(void *, uint32_t))
#define ROM_SET_ATTR1       FP_F2_FN(0x403f625c, void (*)(void *, uint32_t, uint32_t))
#define ROM_SET_ATTR2       FP_F2_FN(0x403f6254, void (*)(void *, uint32_t, uint32_t))
#define ROM_GET_SETTING     FP_F2_FN(0x403ec398, uint32_t (*)(uint32_t))
#define ROM_SET_SETTING     FP_F2_FN(0x403ec39c, void (*)(uint32_t, uint32_t))
#define ROM_ROW_DISABLE     FP_F2_FN(0x403b1ed0, void (*)(void *, uint32_t, uint32_t))
#define ROM_ITEM_FOCUS      FP_F2_FN(0x403b0048, void (*)(void *, uint32_t))
#define ROM_ITEM_MARK       FP_F2_FN(0x403b00b8, void (*)(void *, uint32_t, uint32_t))

#define ROM_F2_GRID_ENTRY   FP_F2_FN(0x40534180, int (*)(void *))
#define ROM_F2_GRID_REFRESH FP_F2_FN(0x40535428, int (*)(void *))
#define ROM_F2_PICK_ENTRY   FP_F2_FN(0x40535978, int (*)(void *))
#define ROM_F2_PICK_SELECT  FP_F2_FN(0x40537cd4, int (*)(void *))
#define ROM_F2_GET_BTN_VAL  FP_F2_FN(0x40535b28, uint32_t (*)(void *, uint32_t))
#define ROM_F2_UNPAIR_A     FP_F2_FN(0x405380b8, uint32_t (*)(uint32_t, uint32_t))
#define ROM_F2_UNPAIR_B     FP_F2_FN(0x4053810c, uint32_t (*)(uint32_t, uint32_t))

static inline void *fp_f2_rom_current_page(void) { return ROM_CURRENT_PAGE(); }
static inline void fp_f2_rom_get_parent(void **out, uint32_t depth) { ROM_GET_PARENT(out, depth); }
static inline void *fp_f2_rom_find_widget(uint32_t item_id, void *parent_ctx) { return ROM_FIND_WIDGET(item_id, parent_ctx); }
static inline void *fp_f2_rom_find_child(void *page, uint32_t item_id, uint32_t child_id) { return ROM_FIND_CHILD(page, item_id, child_id); }
static inline void *fp_f2_rom_find_child_w(void *row_w, uint32_t child_id) { return ROM_FIND_CHILD_W(row_w, child_id); }
static inline void fp_f2_rom_set_res(void *w, uint32_t res_id) { ROM_SET_RES(w, res_id); }
static inline void fp_f2_rom_set_attr1(void *w, uint32_t a, uint32_t b) { ROM_SET_ATTR1(w, a, b); }
static inline void fp_f2_rom_set_attr2(void *w, uint32_t a, uint32_t b) { ROM_SET_ATTR2(w, a, b); }
static inline uint32_t fp_f2_rom_get_setting(uint32_t setting_id) { return ROM_GET_SETTING(setting_id); }
static inline void fp_f2_rom_set_setting(uint32_t setting_id, uint32_t val) { ROM_SET_SETTING(setting_id, val); }
static inline void fp_f2_rom_row_disable(void *page, uint32_t row, uint32_t dis) { ROM_ROW_DISABLE(page, row, dis); }
static inline void fp_f2_rom_item_focus(void *page, uint32_t item_id) { ROM_ITEM_FOCUS(page, item_id); }
static inline void fp_f2_rom_item_mark(void *page, uint32_t item_id, uint32_t mark) { ROM_ITEM_MARK(page, item_id, mark); }
static inline int fp_f2_rom_grid_entry(void *page) { return ROM_F2_GRID_ENTRY(page); }
static inline int fp_f2_rom_grid_refresh(void *page) { return ROM_F2_GRID_REFRESH(page); }
static inline int fp_f2_rom_pick_entry(void *page) { return ROM_F2_PICK_ENTRY(page); }
static inline int fp_f2_rom_pick_select(void *action) { return ROM_F2_PICK_SELECT(action); }
static inline uint32_t fp_f2_rom_get_btn_val(void *page, uint32_t btn_row) { return ROM_F2_GET_BTN_VAL(page, btn_row); }
static inline uint32_t fp_f2_rom_unpair_a(uint32_t btn_row, uint32_t old_val) { return ROM_F2_UNPAIR_A(btn_row, old_val); }
static inline uint32_t fp_f2_rom_unpair_b(uint32_t btn_row, uint32_t old_val) { return ROM_F2_UNPAIR_B(btn_row, old_val); }

/* Delegates save_dirty_mask OR to ext_cfg_request_action() so fp_f2_ui.o emits 0 LL/SC! */
static FP_F2_TEXT void fp_f2_mark_save_dirty(void) {
    ext_cfg_request_action(Z8_NF_SAVE_FACEPRIO);
}

#endif /* V71R7_HOST_TEST */

/* ============================================================================
 * 4. Zero-LL/SC Button Lookup, State Control, Bank Sync & NVRAM Self-Heal
 * ============================================================================ */
FP_F2_TEXT void z8_fp_f2_ensure_init(void) {
    volatile Z8FpF2State *st = z8_fp_f2_state();
    if (__atomic_load_n(&st->magic, __ATOMIC_ACQUIRE) != Z8_FP_F2_STATE_MAGIC) {
        volatile uint32_t *w = (volatile uint32_t *)st;
        for (uint32_t i = 0u; i < (uint32_t)(sizeof(Z8FpF2State) / sizeof(uint32_t)); ++i) {
            __atomic_store_n(&w[i], 0u, __ATOMIC_RELAXED);
        }
        __atomic_store_n(&st->magic, Z8_FP_F2_STATE_MAGIC, __ATOMIC_RELEASE);
    }
}

FP_F2_TEXT void z8_fp_f2_reset_dormant(void) {
    volatile Z8FpF2State *st = z8_fp_f2_state();
    volatile uint32_t *w = (volatile uint32_t *)st;
    for (uint32_t i = 0u; i < (uint32_t)(sizeof(Z8FpF2State) / sizeof(uint32_t)); ++i) {
        __atomic_store_n(&w[i], 0u, __ATOMIC_RELEASE);
    }
}

FP_F2_TEXT int z8_fp_f2_is_enabled(void) {
    if (z8_nf_is_safe_bypass()) return 0;
    return z8_nf_mod_enabled(Z8_NF_MOD_FACEPRIO);
}

FP_F2_TEXT const Z8FpF2BtnInfo *z8_fp_f2_btn_info(uint32_t idx) {
    if (idx >= Z8_FP_F2_BTN_COUNT) return NULL;
    return &k_fp_f2_buttons[idx];
}

FP_F2_TEXT int z8_fp_f2_find_by_row(uint32_t row) {
    for (uint32_t i = 0u; i < Z8_FP_F2_BTN_COUNT; ++i) {
        if (k_fp_f2_buttons[i].row_idx == row) return (int)i;
    }
    return -1;
}

FP_F2_TEXT uint32_t z8_fp_f2_active_mask(void) {
    if (!z8_fp_f2_is_enabled()) return 0u;
    const volatile Z8FpF2State *st = z8_fp_f2_state();
    if (__atomic_load_n(&st->magic, __ATOMIC_ACQUIRE) != Z8_FP_F2_STATE_MAGIC) return 0u;
    uint32_t bank = __atomic_load_n(&st->active_bank, __ATOMIC_ACQUIRE) & 3u;
    return __atomic_load_n(&st->f2_btn_mask[bank], __ATOMIC_ACQUIRE) & Z8_FP_F2_BTN_VALID_MASK;
}

FP_F2_TEXT void z8_fp_f2_set_binding(uint32_t bank, uint32_t bit, uint32_t enable) {
    if (bit >= Z8_FP_F2_BTN_COUNT) return;
    bank &= 3u;
    z8_fp_f2_ensure_init();
    volatile Z8FpF2State *st = z8_fp_f2_state();
    uint32_t mask_bit = UINT32_C(1) << bit;
    uint32_t cur = __atomic_load_n(&st->f2_btn_mask[bank], __ATOMIC_ACQUIRE) & Z8_FP_F2_BTN_VALID_MASK;
    uint32_t nxt = enable ? (cur | mask_bit) : (cur & ~mask_bit);
    if (nxt != cur) {
        __atomic_store_n(&st->f2_btn_mask[bank], nxt, __ATOMIC_RELEASE);
        fp_f2_mark_save_dirty();
    }
}

/* GUI-thread-only periodic & on-menu-entry bank sync + NVRAM self-heal.
 * Independent of S&Q master switch! Runs cleanly whenever Face Priority module is active. */
FP_F2_TEXT void z8_fp_f2_sync_native_state(void) {
    if (!z8_fp_f2_is_enabled()) return;
    volatile Z8FpF2State *st = z8_fp_f2_state();
    if (__atomic_load_n(&st->magic, __ATOMIC_ACQUIRE) != Z8_FP_F2_STATE_MAGIC) return;

    uint32_t bank = fp_f2_rom_get_setting(Z8_FP_F2_BANK_SET_ID) & 3u;
    __atomic_store_n(&st->active_bank, bank, __ATOMIC_RELEASE);
    uint32_t sc = __atomic_load_n(&st->sync_count, __ATOMIC_RELAXED);
    __atomic_store_n(&st->sync_count, sc + 1u, __ATOMIC_RELAXED);

    uint32_t mask = __atomic_load_n(&st->f2_btn_mask[bank], __ATOMIC_ACQUIRE) & Z8_FP_F2_BTN_VALID_MASK;
    if (mask != 0u) {
        uint32_t next_mask = mask;
        uint32_t healed = 0u;
        for (uint32_t b = 0u; b < Z8_FP_F2_BTN_COUNT; ++b) {
            if ((mask & (UINT32_C(1) << b)) == 0u) continue;
            if (fp_f2_rom_get_setting(k_fp_f2_buttons[b].setting_id) != 0u) {
                next_mask &= ~(UINT32_C(1) << b);
                ++healed;
            }
        }
        if (next_mask != mask) {
            __atomic_store_n(&st->f2_btn_mask[bank], next_mask, __ATOMIC_RELEASE);
            uint32_t hc = __atomic_load_n(&st->heal_count, __ATOMIC_RELAXED);
            __atomic_store_n(&st->heal_count, hc + healed, __ATOMIC_RELAXED);
            fp_f2_mark_save_dirty();
        }
    }
}

/* ============================================================================
 * 5. Native Photo f2 Grid (Page 0x1D1), Picker (Page 0x221) & Hook 21 Callbacks
 * ============================================================================ */
static FP_F2_TEXT uint32_t fp_f2_ld_u16(const uint8_t *m) {
    return (uint32_t)m[0] | ((uint32_t)m[1] << 8u);
}

static FP_F2_TEXT uint32_t fp_f2_row_of(const void *page) {
    const uint8_t *pp = (const uint8_t *)page;
    return fp_f2_ld_u16(pp + 0x32u) + fp_f2_ld_u16(pp + 0x58u);
}

static FP_F2_TEXT uint32_t fp_f2_parent_btn_row(void) {
    void *parent = NULL;
    fp_f2_rom_get_parent(&parent, 1u);
    return parent ? fp_f2_row_of(parent) : UINT32_MAX;
}

/* A row of ours in the picker: available, or gray for a button that cannot have it. */
static FP_F2_TEXT void fp_f2_show_row(void *page, uint32_t row, uint32_t item, int show) {
    fp_f2_rom_row_disable(page, row, show ? 0u : 1u);
    void *row_w = fp_f2_rom_find_widget(item, (uint8_t *)page + 0x18u);
    void *ch = row_w ? fp_f2_rom_find_child_w(row_w, Z8_FP_F2_VALUE_CHILD) : NULL;
    if (!ch) return;
    fp_f2_rom_set_attr1(ch, show ? 0x4000u : 0x1000u, show ? 0u : 250u);
    fp_f2_rom_set_attr2(ch, show ? 0x4000u : 0x1000u, show ? 0u : 250u);
}

/* The function of ours that the button has: the cursor and the mark go there from None. */
static FP_F2_TEXT void fp_f2_mark_row(void *page, uint32_t item, int bound) {
    if (bound) {
        fp_f2_rom_item_mark(page, Z8_FP_F2_NONE_ITEM, 0u);
        fp_f2_rom_item_focus(page, item);
    }
    fp_f2_rom_item_mark(page, item, bound ? 1u : 0u);
}

/* Write stock 0 (None) into Nikon NVRAM & unpair Fn1/Fn2 Power Zoom / Lens Fn ring
 * so SAFE.FLAG or stock boot never sees an unknown setting enum! */
static FP_F2_TEXT void fp_f2_take_from_stock(void *page, uint32_t btn_row, uint32_t setting_id) {
    uint32_t old_val = page ? fp_f2_rom_get_btn_val(page, btn_row) : fp_f2_rom_get_setting(setting_id);
    fp_f2_rom_set_setting(setting_id, 0u);
    (void)fp_f2_rom_unpair_a(btn_row, old_val);
    (void)fp_f2_rom_unpair_b(btn_row, old_val);
}

#ifdef Z8_BIRD_AF
FP_F2_TEXT const Z8FpF2BtnInfo *z8_fp_f2_key_info(uint32_t idx) {
    if (idx < Z8_FP_F2_BTN_COUNT) return &k_fp_f2_buttons[idx];
    return idx < Z8_BIRD_BUTTONS ? &k_fp_f2_lens_buttons[idx - Z8_FP_F2_BTN_COUNT] : NULL;
}

static FP_F2_TEXT uint32_t fp_f2_bird_button(uint32_t row) {
    uint32_t b = 0u;
    while (b < Z8_BIRD_BUTTONS && z8_fp_f2_key_info(b)->row_idx != row) ++b;
    return b;
}

static FP_F2_TEXT uint32_t fp_f2_bird_bank(void) { return fp_f2_rom_get_setting(Z8_FP_F2_BANK_SET_ID) & 3u; }

/* The function of Bird AF on a button. A stock function that the button got since then goes first. */
static FP_F2_TEXT uint32_t fp_f2_bird_key(uint32_t button) {
    struct z8_bird_options o;
    if (button >= Z8_BIRD_BUTTONS || z8_nf_is_safe_bypass()) return Z8_BIRD_KEY_NONE;
    ext_cfg_bird_get(&o);
    uint32_t key = z8_bird_key(&o, fp_f2_bird_bank(), button);
    return fp_f2_rom_get_setting(z8_fp_f2_key_info(button)->setting_id) ? Z8_BIRD_KEY_NONE : key;
}

static FP_F2_TEXT void fp_f2_bird_bind(uint32_t button, uint32_t key) {
    struct z8_bird_options o;
    uint32_t bank = fp_f2_bird_bank();
    if (button >= Z8_BIRD_BUTTONS) return;
    ext_cfg_bird_get(&o);
    if (z8_bird_key(&o, bank, button) == key) return;
    z8_bird_key_set(&o, bank, button, key);
    ext_cfg_bird_options(&o);
}

static FP_F2_TEXT void fp_f2_bird_overlays(void *page) {
    if (!page || z8_nf_is_safe_bypass()) return;
    for (uint32_t b = 0u; b < Z8_BIRD_BUTTONS; ++b) {
        uint32_t key = fp_f2_bird_key(b);
        fp_f2_bird_bind(b, key);
        void *ch_w = key ? fp_f2_rom_find_child(page, z8_fp_f2_key_info(b)->item_id, Z8_FP_F2_VALUE_CHILD) : NULL;
        if (ch_w) fp_f2_rom_set_res(ch_w, k_fp_f2_bird_icons[key - 1u]);
    }
}

static FP_F2_TEXT void fp_f2_bird_rows(void *page, uint32_t btn_row) {
    uint32_t button = fp_f2_bird_button(btn_row), key = fp_f2_bird_key(button);
    int show = button < Z8_BIRD_BUTTONS && !z8_nf_is_safe_bypass();
    for (uint32_t i = 0u; i < Z8_BIRD_KEYS - 1u; ++i) {
        fp_f2_show_row(page, Z8_FP_F2_BIRD_ROW + i, Z8_FP_F2_BIRD_ITEM + i, show && z8_bird_key_there(i + 1u));
        fp_f2_mark_row(page, Z8_FP_F2_BIRD_ITEM + i, key == i + 1u);
    }
}

FP_F2_TEXT int fp_f2_pick_select_bird(void *action) {
    (void)action;
    void *page = fp_f2_rom_current_page();
    uint32_t btn_row = fp_f2_parent_btn_row(), button = fp_f2_bird_button(btn_row);
    if (!page || button >= Z8_BIRD_BUTTONS || z8_nf_is_safe_bypass()) return 0;
    uint32_t key = fp_f2_row_of(page) - Z8_FP_F2_BIRD_ROW + 1u;
    if (key == Z8_BIRD_KEY_NONE || key >= Z8_BIRD_KEYS) return 0;
    fp_f2_take_from_stock(page, btn_row, z8_fp_f2_key_info(button)->setting_id);
    if (z8_fp_f2_is_enabled()) z8_fp_f2_set_binding(fp_f2_bird_bank(), button, 0u);
    fp_f2_bird_bind(button, key);
    return 0;
}
#endif

/* On Photo f2 Grid (Page 0x1D1), NVRAM == 0 (None) automatically displays the
 * plain [Btn] left icon (none_bmp). We ONLY overlay the right child function-icon
 * widget (0x4BA7) with our 72x36 0x810D Registered Face Priority icon! */
static FP_F2_TEXT void fp_f2_apply_overlays(void *page) {
    if (!page || !z8_fp_f2_is_enabled()) return;
    const volatile Z8FpF2State *st = z8_fp_f2_state();
    if (__atomic_load_n(&st->magic, __ATOMIC_ACQUIRE) != Z8_FP_F2_STATE_MAGIC) return;
    uint32_t bank = __atomic_load_n(&st->active_bank, __ATOMIC_ACQUIRE) & 3u;
    uint32_t mask = __atomic_load_n(&st->f2_btn_mask[bank], __ATOMIC_ACQUIRE) & Z8_FP_F2_BTN_VALID_MASK;
    if (mask == 0u) return;

    for (uint32_t b = 0u; b < Z8_FP_F2_BTN_COUNT; ++b) {
        if ((mask & (UINT32_C(1) << b)) == 0u) continue;
        const Z8FpF2BtnInfo *info = &k_fp_f2_buttons[b];
        if (fp_f2_rom_get_setting(info->setting_id) != 0u) continue;
        void *ch_w = fp_f2_rom_find_child(page, info->item_id, Z8_FP_F2_VALUE_CHILD);
        if (ch_w) fp_f2_rom_set_res(ch_w, Z8_FP_F2_MENU_ICON_BMP);
    }
}

FP_F2_TEXT int fp_f2_grid_entry(void *page) {
    if (z8_fp_f2_is_enabled()) {
        z8_fp_f2_sync_native_state();
    }
    int rc = fp_f2_rom_grid_entry(page);
    fp_f2_apply_overlays(page);
#ifdef Z8_BIRD_AF
    fp_f2_bird_overlays(page);
#endif
    return rc;
}

FP_F2_TEXT int fp_f2_grid_refresh(void *page) {
    if (z8_fp_f2_is_enabled()) {
        z8_fp_f2_sync_native_state();
    }
    int rc = fp_f2_rom_grid_refresh(page);
    fp_f2_apply_overlays(page);
#ifdef Z8_BIRD_AF
    fp_f2_bird_overlays(page);
#endif
    return rc;
}

FP_F2_TEXT int fp_f2_pick_entry(void *page) {
    if (z8_fp_f2_is_enabled()) {
        z8_fp_f2_sync_native_state();
    }
    int rc = fp_f2_rom_pick_entry(page);
    if (!page) return rc;

    uint32_t btn_row = fp_f2_parent_btn_row();
    int f2_bit = (btn_row < Z8_FP_F2_GRID_ROW_COUNT) ? z8_fp_f2_find_by_row(btn_row) : -1;
    int show_fp = (z8_fp_f2_is_enabled() && f2_bit >= 0);

    fp_f2_show_row(page, Z8_FP_F2_PICK_FP_ROW, Z8_FP_F2_PICK_ITEM, show_fp);

    if (show_fp) {
        const volatile Z8FpF2State *st = z8_fp_f2_state();
        uint32_t mask = 0u;
        if (__atomic_load_n(&st->magic, __ATOMIC_ACQUIRE) == Z8_FP_F2_STATE_MAGIC) {
            uint32_t bank = __atomic_load_n(&st->active_bank, __ATOMIC_ACQUIRE) & 3u;
            mask = __atomic_load_n(&st->f2_btn_mask[bank], __ATOMIC_ACQUIRE) & Z8_FP_F2_BTN_VALID_MASK;
        }
        fp_f2_mark_row(page, Z8_FP_F2_PICK_ITEM, (mask & (UINT32_C(1) << (uint32_t)f2_bit)) != 0u);
    }
#ifdef Z8_BIRD_AF
    fp_f2_bird_rows(page, btn_row);
#endif
    return rc;
}

FP_F2_TEXT int fp_f2_pick_select_fp(void *action) {
    (void)action;
    if (!z8_fp_f2_is_enabled()) return 0;
    z8_fp_f2_sync_native_state();

    void *page = fp_f2_rom_current_page();
    uint32_t btn_row = fp_f2_parent_btn_row();
    int f2_bit = (btn_row < Z8_FP_F2_GRID_ROW_COUNT) ? z8_fp_f2_find_by_row(btn_row) : -1;
    if (f2_bit < 0) return 0;

    const Z8FpF2BtnInfo *info = &k_fp_f2_buttons[(uint32_t)f2_bit];

    fp_f2_take_from_stock(page, btn_row, info->setting_id);
#ifdef Z8_BIRD_AF
    fp_f2_bird_bind((uint32_t)f2_bit, Z8_BIRD_KEY_NONE);
#endif

    uint32_t bank = fp_f2_rom_get_setting(Z8_FP_F2_BANK_SET_ID) & 3u;
    z8_fp_f2_ensure_init();
    __atomic_store_n(&z8_fp_f2_state()->active_bank, bank, __ATOMIC_RELEASE);
    z8_fp_f2_set_binding(bank, (uint32_t)f2_bit, 1u);
    return 0;
}

FP_F2_TEXT int fp_f2_pick_select_none(void *action) {
    uint32_t btn_row = fp_f2_parent_btn_row();
    int f2_bit = (btn_row < Z8_FP_F2_GRID_ROW_COUNT) ? z8_fp_f2_find_by_row(btn_row) : -1;
    if (f2_bit >= 0 && z8_fp_f2_is_enabled()) {
        uint32_t bank = fp_f2_rom_get_setting(Z8_FP_F2_BANK_SET_ID) & 3u;
        z8_fp_f2_set_binding(bank, (uint32_t)f2_bit, 0u);
    }
#ifdef Z8_BIRD_AF
    if (!z8_nf_is_safe_bypass()) fp_f2_bird_bind(fp_f2_bird_button(btn_row), Z8_BIRD_KEY_NONE);
#endif
    return fp_f2_rom_pick_select(action);
}

/* Hook 21 (0x405352FC): Photo f2 Grid (Page 0x1D1) bottom focus label override */
FP_F2_TEXT uint32_t fp_f2_override_focus_text(uint32_t orig_text_id, uint32_t btn_row_idx) {
#ifdef Z8_BIRD_AF
    uint32_t key = fp_f2_bird_key(fp_f2_bird_button(btn_row_idx));
    if (key) return Z8_FP_F2_BIRD_TEXT + 2u * (key - 1u);
#endif
    if (!z8_fp_f2_is_enabled()) return orig_text_id;
    int f2_bit = z8_fp_f2_find_by_row(btn_row_idx);
    if (f2_bit < 0) return orig_text_id;
    const volatile Z8FpF2State *st = z8_fp_f2_state();
    if (__atomic_load_n(&st->magic, __ATOMIC_ACQUIRE) != Z8_FP_F2_STATE_MAGIC) return orig_text_id;
    uint32_t bank = __atomic_load_n(&st->active_bank, __ATOMIC_ACQUIRE) & 3u;
    uint32_t mask = __atomic_load_n(&st->f2_btn_mask[bank], __ATOMIC_ACQUIRE) & Z8_FP_F2_BTN_VALID_MASK;
    if ((mask & (UINT32_C(1) << (uint32_t)f2_bit)) != 0u) return Z8_FP_F2_TITLE_TEXT_ID;
    return orig_text_id;
}
