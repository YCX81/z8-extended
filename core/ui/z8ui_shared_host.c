/* SPDX-License-Identifier: GPL-3.0-only
 * Shared Z8UI LVGL host singleton & 3-tier z8_font provider glue.
 */
#include "z8ui_shared_host.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "z8_nf_shared.h"
#include "z8_font.h"
#include "z8ui_entry_abi.h"

extern void *memset(void *dst, int c, size_t n);

#ifndef V71R7_HOST_TEST
#define Z8_ROM_HEAP_ALLOC(sz, fl) (((void *(*)(uint32_t, uint32_t))(uintptr_t)UINT64_C(0x40d2c408))((sz), (fl)))
#else
extern void *z8_face_bridge_test_alloc(uint32_t sz, uint32_t fl);
#define Z8_ROM_HEAP_ALLOC(sz, fl) z8_face_bridge_test_alloc((sz), (fl))
#endif

typedef struct {
    z8_font_chain_t    chain;
    z8_font_scratch_t *scratch;
} Z8SharedFontSlot;

typedef struct {
    uint32_t            lang;
    uint32_t            ready;
    Z8SharedFontSlot    slots[6];   /* three for face overlays, three for the menu pages */
    Z8UiAbiFontProvider provs[6];
    z8_font_scratch_t   scratch;
} Z8SharedFontGlue;

extern const Z8UiEntryTableAbi z8ui_entry_table;

static const Z8UiEntryTableAbi *z8_shared_entry_get(void) {
    const Z8UiEntryTableAbi *tbl = &z8ui_entry_table;
    if (tbl->magic != Z8UI_ENTRY_ABI_MAGIC || tbl->version != Z8UI_ENTRY_ABI_VERSION ||
        tbl->struct_size < sizeof(Z8UiEntryTableAbi) || !tbl->host_bytes) {
        return NULL;
    }
    return tbl;
}

static bool z8_shared_font_get_dsc(void *ud, uint32_t unicode,
                                   uint16_t *adv_w, uint16_t *box_w, uint16_t *box_h,
                                   int16_t *ofs_x, int16_t *ofs_y) {
    const Z8SharedFontSlot *sl = (const Z8SharedFontSlot *)ud;
    const z8_font_entry_table_t *ft = z8_font_entry_get();
    z8_font_metrics_t m;
    if (!sl || !ft || !ft->get_metrics(&sl->chain, unicode, &m)) return false;
    *adv_w = m.adv_w; *box_w = m.box_w; *box_h = m.box_h;
    *ofs_x = m.ofs_x; *ofs_y = m.ofs_y;
    return true;
}

static bool z8_shared_font_rasterize_a8(void *ud, uint32_t unicode,
                                        uint8_t *dst, uint32_t stride,
                                        uint16_t box_w, uint16_t box_h) {
    const Z8SharedFontSlot *sl = (const Z8SharedFontSlot *)ud;
    const z8_font_entry_table_t *ft = z8_font_entry_get();
    if (!sl || !ft) return false;
    return ft->rasterize_a8(&sl->chain, sl->scratch, unicode, dst, stride, box_w, box_h);
}

static void z8_shared_font_apply(const Z8UiEntryTableAbi *tbl,
                                 const z8_font_entry_table_t *ft,
                                 void *host, volatile Z8UiSharedState *st,
                                 Z8SharedFontGlue *fg, uint32_t lang) {
    /* The menu pages have their own sizes: number screen, rows and titles, help. */
    static const uint16_t k_px[6] = { 28u, 24u, 19u, 112u, 29u, 23u };
    int32_t lh[6], bl[6];
    for (uint32_t i = 0u; i < 6u; ++i) {
        fg->slots[i].scratch = &fg->scratch;
        if (!ft->chain_init_stock(&fg->slots[i].chain, lang, k_px[i])) return;
        fg->provs[i].get_glyph_dsc = z8_shared_font_get_dsc;
        fg->provs[i].rasterize_a8  = z8_shared_font_rasterize_a8;
        fg->provs[i].user_data     = &fg->slots[i];
        lh[i] = fg->slots[i].chain.line_height;
        bl[i] = fg->slots[i].chain.base_line;
    }
    if (tbl->host_set_fonts(host, &fg->provs[0], lh[0], bl[0], &fg->provs[1], lh[1], bl[1],
                            &fg->provs[2], lh[2], bl[2]) == 0u &&
        (!tbl->host_set_menu_fonts || tbl->host_set_menu_fonts(host, &fg->provs[3], &lh[3], &bl[3]) == 0u)) {
        fg->lang = lang;
        fg->ready = 1u;
        __atomic_store_n(&st->font_lang, lang, __ATOMIC_RELEASE);
    }
}

void *z8_z8ui_shared_host_peek(void) {
    volatile Z8UiSharedState *st = z8_z8ui_shared_state();
    uintptr_t hp = __atomic_load_n(&st->shared_host, __ATOMIC_ACQUIRE);
    return (hp > 1u) ? (void *)hp : NULL;
}

void *z8_z8ui_shared_host_get(uint32_t lang) {
    const Z8UiEntryTableAbi *tbl = z8_shared_entry_get();
    if (!tbl) return NULL;

    volatile Z8UiSharedState *st = z8_z8ui_shared_state();
    uintptr_t hp = __atomic_load_n(&st->shared_host, __ATOMIC_ACQUIRE);
    if (hp == 1u) return NULL;
    if (hp == 0u) {
        uintptr_t exp = 0u;
        if (!__atomic_compare_exchange_n(&st->shared_host, &exp, (uintptr_t)1u,
                                         0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            hp = __atomic_load_n(&st->shared_host, __ATOMIC_ACQUIRE);
            if (hp <= 1u) return NULL;
        } else {
            void *mem = Z8_ROM_HEAP_ALLOC(tbl->host_bytes, 0u);
            if (!mem) {
                __atomic_store_n(&st->shared_host, 0u, __ATOMIC_RELEASE);
                return NULL;
            }
            memset(mem, 0, tbl->host_bytes);
            __atomic_store_n(&st->magic, Z8_Z8UI_STATE_MAGIC, __ATOMIC_RELAXED);
            hp = (uintptr_t)mem;
            __atomic_store_n(&st->shared_host, hp, __ATOMIC_RELEASE);
        }
    }

    void *host = (void *)hp;
    const z8_font_entry_table_t *ft = z8_font_entry_get();
    if (ft && tbl->host_set_fonts) {
        uintptr_t fp = __atomic_load_n(&st->shared_font_glue, __ATOMIC_ACQUIRE);
        if (fp == 0u) {
            uintptr_t exp = 0u;
            if (__atomic_compare_exchange_n(&st->shared_font_glue, &exp, (uintptr_t)1u,
                                            0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                Z8SharedFontGlue *fg = (Z8SharedFontGlue *)Z8_ROM_HEAP_ALLOC((uint32_t)sizeof(Z8SharedFontGlue), 0u);
                if (fg) {
                    memset(fg, 0, sizeof(Z8SharedFontGlue));
                    z8_shared_font_apply(tbl, ft, host, st, fg, lang);
                    fp = (uintptr_t)fg;
                    __atomic_store_n(&st->shared_font_glue, fp, __ATOMIC_RELEASE);
                } else {
                    __atomic_store_n(&st->shared_font_glue, 0u, __ATOMIC_RELEASE);
                }
            } else {
                fp = __atomic_load_n(&st->shared_font_glue, __ATOMIC_ACQUIRE);
            }
        } else if (fp > 1u) {
            Z8SharedFontGlue *fg = (Z8SharedFontGlue *)fp;
            if (!fg->ready || fg->lang != lang) {
                z8_shared_font_apply(tbl, ft, host, st, fg, lang);
            }
        }
    }
    return host;
}
