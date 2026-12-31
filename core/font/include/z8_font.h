/* SPDX-License-Identifier: GPL-3.0-only
 * Standalone Pure-EL1 Shared Font Service (z8_font).
 *
 * Zero LVGL / OpenVG / FxScene dependencies.
 * Zero writable .data/.bss; all mutable state and rasterization scratch
 * buffers are caller-owned (heap-allocated).
 *
 * Parses Nikon Z8 native hif\x01 vector outline fonts directly from ROM
 * (stock Font[20]/Font[18]/Font[0]/Font[2]/Font[13] and Stage 3 CJK_EXT_1/2)
 * and rasterizes antialiased A8 bitmaps at arbitrary pixel sizes using pure
 * integer math (-mgeneral-regs-only safe).
 */
#ifndef Z8_FONT_H
#define Z8_FONT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define Z8_FONT_ENTRY_MAGIC   0x5446385Au /* "Z8FT" */
#define Z8_FONT_ENTRY_VERSION 1u

/* Language IDs matching Nikon Z8 / ext_menu_text.h */
#define Z8_FONT_LANG_JA       0u
#define Z8_FONT_LANG_EN       1u
#define Z8_FONT_LANG_ZH_CN    8u
#define Z8_FONT_LANG_ZH_TW    9u

#define Z8_FONT_MAX_FACES     6u
#define Z8_FONT_MAX_MASK_W    80u /* the number screen draws digits 112 px high */
#define Z8_FONT_MAX_MASK_H    112u
#define Z8_FONT_MAX_PTS       384u

typedef struct {
    const uint8_t *blob;
    size_t         size;
    uint16_t       flags;
    uint16_t       asc;
    uint16_t       desc;
    uint16_t       adv0;
    uint32_t       idx_off;
    uint32_t       data_off;
    uint32_t       cmap_off;
    uint16_t       cmap_cnt;
    uint16_t       idx_ranges;
} z8_font_face_t;

typedef struct {
    z8_font_face_t faces[Z8_FONT_MAX_FACES];
    uint8_t        face_count;
    uint8_t        reserved0;
    uint16_t       px_size;
    int16_t        line_height;
    int16_t        base_line;
} z8_font_chain_t;

typedef struct {
    uint16_t adv_w;
    uint16_t box_w;
    uint16_t box_h;
    int16_t  ofs_x;
    int16_t  ofs_y;
} z8_font_metrics_t;

/* Caller-owned heap scratch buffer (~21 KiB) to avoid large GUI task stacks. */
typedef struct {
    int16_t area[Z8_FONT_MAX_MASK_H][Z8_FONT_MAX_MASK_W];
    int32_t pt_x[Z8_FONT_MAX_PTS];
    int32_t pt_y[Z8_FONT_MAX_PTS];
    uint8_t on_curve[Z8_FONT_MAX_PTS];
} z8_font_scratch_t;

/* Direct C API (linkable in Stage 1 or host tests). */
bool     z8_font_face_init(z8_font_face_t *face, const uint8_t *blob, size_t size);
void     z8_font_chain_init(z8_font_chain_t *chain, uint16_t px_size);
bool     z8_font_chain_add_face(z8_font_chain_t *chain, const uint8_t *blob, size_t size);
bool     z8_font_chain_init_stock(z8_font_chain_t *chain, uint32_t lang, uint16_t px_size);
bool     z8_font_get_metrics(const z8_font_chain_t *chain, uint32_t unicode,
                             z8_font_metrics_t *out);
bool     z8_font_rasterize_a8(const z8_font_chain_t *chain,
                              z8_font_scratch_t *scratch,
                              uint32_t unicode,
                              uint8_t *dst,
                              uint32_t stride,
                              uint16_t box_w,
                              uint16_t box_h);
uint32_t z8_font_measure_utf8(const z8_font_chain_t *chain, const char *utf8);

/* Read-only entry table linked into feature_zone (.z8_font.entry). */
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t struct_size;
    uint32_t scratch_bytes;
    bool     (*face_init)(z8_font_face_t *face, const uint8_t *blob, size_t size);
    void     (*chain_init)(z8_font_chain_t *chain, uint16_t px_size);
    bool     (*chain_add_face)(z8_font_chain_t *chain, const uint8_t *blob, size_t size);
    bool     (*chain_init_stock)(z8_font_chain_t *chain, uint32_t lang, uint16_t px_size);
    bool     (*get_metrics)(const z8_font_chain_t *chain, uint32_t unicode,
                            z8_font_metrics_t *out);
    bool     (*rasterize_a8)(const z8_font_chain_t *chain,
                             z8_font_scratch_t *scratch,
                             uint32_t unicode,
                             uint8_t *dst,
                             uint32_t stride,
                             uint16_t box_w,
                             uint16_t box_h);
    uint32_t (*measure_utf8)(const z8_font_chain_t *chain, const char *utf8);
} z8_font_entry_table_t;

extern const z8_font_entry_table_t z8_font_entry_table;

static inline const z8_font_entry_table_t *z8_font_entry_get(void)
{
    const z8_font_entry_table_t *tbl = &z8_font_entry_table;
    if (tbl->magic != Z8_FONT_ENTRY_MAGIC ||
        tbl->version != Z8_FONT_ENTRY_VERSION ||
        tbl->struct_size < sizeof(z8_font_entry_table_t) ||
        !tbl->chain_init_stock || !tbl->get_metrics || !tbl->rasterize_a8) {
        return NULL;
    }
    return tbl;
}

#ifdef __cplusplus
}
#endif

#endif /* Z8_FONT_H */
