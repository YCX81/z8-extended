/* SPDX-License-Identifier: GPL-3.0-only
 * Standalone Pure-EL1 Shared Font Service (z8_font).
 *
 * Pure integer scalar implementation (-mgeneral-regs-only, 0 .data, 0 .bss).
 * All large scratch buffers live in caller-provided z8_font_scratch_t.
 */
#include "z8_font.h"

/* Nikon Z8 C3.11 stock font pointer/size tables and Stage 3 CJK extension caves. */
#define Z8_STOCK_FONT_PTR_TABLE  UINT64_C(0x42DEC310)
#define Z8_STOCK_FONT_SIZE_TABLE UINT64_C(0x42DEC3D0)
#define Z8_STOCK_FONT_COUNT      24u
#define Z8_CJK_EXT1_VA           UINT64_C(0x408C6000)
#define Z8_CJK_EXT1_MAX_BYTES    (0x4093E000u - 0x408C6000u)
#define Z8_CJK_EXT2_VA           UINT64_C(0x40B8A000)
#define Z8_CJK_EXT2_MAX_BYTES    (0x40BFB000u - 0x40B8A000u)

static void z8f_zero(void *dst, size_t n)
{
    uint8_t *p = (uint8_t *)dst;
    for (size_t i = 0u; i < n; ++i) {
        p[i] = 0u;
    }
}

static inline uint16_t rd_u16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline int16_t rd_i16(const uint8_t *p)
{
    return (int16_t)rd_u16(p);
}

static inline uint32_t rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

bool z8_font_face_init(z8_font_face_t *face, const uint8_t *blob, size_t size)
{
    if (!face || !blob || size < 0x48u) {
        return false;
    }
    if (blob[0] != 'h' || blob[1] != 'i' || blob[2] != 'f' || blob[3] != 0x01u) {
        return false;
    }
    z8f_zero(face, sizeof(*face));
    face->blob     = blob;
    face->size     = size;
    face->flags    = rd_u16(blob + 6u);
    face->asc      = rd_u16(blob + 8u);
    face->desc     = rd_u16(blob + 10u);
    face->adv0     = rd_u16(blob + 24u);
    face->idx_off  = rd_u32(blob + 0x2Cu);
    face->data_off = rd_u32(blob + 0x30u);

    if (face->flags == 6u) {
        if (0x42u > size) {
            return false;
        }
        uint16_t sections = rd_u16(blob + 0x40u);
        if (sections == 0u) {
            return false;
        }
        face->cmap_off = 0x40u + 6u + 5u * (uint32_t)(sections - 1u);
    } else if (face->flags == 0u) {
        face->cmap_off = rd_u32(blob + 0x28u);
    } else {
        return false;
    }

    if (face->cmap_off + 2u > size || face->idx_off + 2u > size || face->data_off >= size) {
        return false;
    }
    face->cmap_cnt   = rd_u16(blob + face->cmap_off);
    face->idx_ranges = rd_u16(blob + face->idx_off);
    if (face->cmap_off + 2u + (size_t)face->cmap_cnt * 6u > size) {
        return false;
    }
    return true;
}

void z8_font_chain_init(z8_font_chain_t *chain, uint16_t px_size)
{
    if (!chain) {
        return;
    }
    z8f_zero(chain, sizeof(*chain));
    if (px_size < 8u) {
        px_size = 8u;
    } else if (px_size > Z8_FONT_MAX_MASK_H) {
        px_size = Z8_FONT_MAX_MASK_H;
    }
    chain->px_size     = px_size;
    chain->line_height = (int16_t)px_size;
    chain->base_line   = (int16_t)((px_size * 288u + 1024u) / 2048u);
    if (chain->base_line < 2) {
        chain->base_line = 2;
    }
}

bool z8_font_chain_add_face(z8_font_chain_t *chain, const uint8_t *blob, size_t size)
{
    if (!chain || chain->face_count >= Z8_FONT_MAX_FACES) {
        return false;
    }
    if (!z8_font_face_init(&chain->faces[chain->face_count], blob, size)) {
        return false;
    }
    ++chain->face_count;
    return true;
}

#if defined(__aarch64__) && !defined(V71R7_HOST_TEST) && !defined(Z8_FONT_HOST_TEST)
static void add_stock_font_idx(z8_font_chain_t *chain, uint32_t idx)
{
    if (idx >= Z8_STOCK_FONT_COUNT) {
        return;
    }
    const uint64_t *ptrs  = (const uint64_t *)(uintptr_t)Z8_STOCK_FONT_PTR_TABLE;
    const uint32_t *sizes = (const uint32_t *)(uintptr_t)Z8_STOCK_FONT_SIZE_TABLE;
    uint64_t va = ptrs[idx];
    uint32_t sz = sizes[idx];
    if (va < UINT64_C(0x40000000) || sz < 0x48u || sz > (2u * 1024u * 1024u)) {
        return;
    }
    (void)z8_font_chain_add_face(chain, (const uint8_t *)(uintptr_t)va, (size_t)sz);
}
#endif

bool z8_font_chain_init_stock(z8_font_chain_t *chain, uint32_t lang, uint16_t px_size)
{
    if (!chain) {
        return false;
    }
    z8_font_chain_init(chain, px_size);
#if defined(__aarch64__) && !defined(V71R7_HOST_TEST) && !defined(Z8_FONT_HOST_TEST)
    /* 1. Proportional ASCII/digits (Font[20]) + monospace ASCII fallback (Font[18]). */
    add_stock_font_idx(chain, 20u);
    add_stock_font_idx(chain, 18u);

    /* 2. Primary language stock CJK font. */
    uint32_t primary_cjk = 2u; /* zh-CN / EN default */
    if (lang == Z8_FONT_LANG_ZH_TW) {
        primary_cjk = 0u;
    } else if (lang == Z8_FONT_LANG_JA) {
        primary_cjk = 13u;
    }
    add_stock_font_idx(chain, primary_cjk);

    /* 3. Stage 3 supplemental CJK fonts (verified by hif\x01 magic; safe if --skip-fontzh). */
    (void)z8_font_chain_add_face(chain,
        (const uint8_t *)(uintptr_t)Z8_CJK_EXT1_VA, Z8_CJK_EXT1_MAX_BYTES);
    (void)z8_font_chain_add_face(chain,
        (const uint8_t *)(uintptr_t)Z8_CJK_EXT2_VA, Z8_CJK_EXT2_MAX_BYTES);

    /* 4. Cross-language stock CJK fallback. */
    if (primary_cjk != 2u) {
        add_stock_font_idx(chain, 2u);
    } else {
        add_stock_font_idx(chain, 0u);
    }
    return chain->face_count > 0u;
#else
    (void)lang;
    return false;
#endif
}

static int32_t hif_lookup_gid(const z8_font_face_t *f, uint32_t cp)
{
    if (!f || cp > 0xFFFFu || f->cmap_cnt == 0u) {
        return -1;
    }
    uint32_t lo = 0u;
    uint32_t hi = f->cmap_cnt;
    const uint8_t *base = f->blob + f->cmap_off + 2u;
    while (lo < hi) {
        uint32_t mid = lo + ((hi - lo) >> 1);
        const uint8_t *e = base + mid * 6u;
        uint16_t first = rd_u16(e);
        uint16_t gid   = rd_u16(e + 2u);
        uint16_t run   = rd_u16(e + 4u);
        if (cp < first) {
            hi = mid;
        } else if (cp >= (uint32_t)first + (uint32_t)run) {
            lo = mid + 1u;
        } else {
            return (int32_t)((uint32_t)gid + (cp - (uint32_t)first));
        }
    }
    return -1;
}

static uint32_t hif_lookup_glyph_off(const z8_font_face_t *f, uint16_t gid)
{
    uint32_t pos = f->idx_off + 2u;
    for (uint16_t r = 0u; r < f->idx_ranges; ++r) {
        if (pos + 8u > f->size) {
            return 0u;
        }
        uint16_t first = rd_u16(f->blob + pos);
        uint32_t base  = rd_u32(f->blob + pos + 2u);
        uint16_t cnt   = rd_u16(f->blob + pos + 6u);
        uint32_t table_end = pos + 8u + (uint32_t)cnt * 2u;
        if (table_end > f->size) {
            return 0u;
        }
        if (gid >= first && (uint32_t)gid < (uint32_t)first + (uint32_t)cnt) {
            uint16_t off = rd_u16(f->blob + pos + 8u + (uint32_t)(gid - first) * 2u);
            if (off == 0u && (gid - first) != 0u) {
                return 0u;
            }
            uint32_t abs_off = f->data_off + base + (uint32_t)off;
            return (abs_off < f->size) ? abs_off : 0u;
        }
        pos = table_end;
    }
    return 0u;
}

typedef struct {
    uint16_t       flags;
    uint16_t       contours;
    int16_t        advance;
    uint16_t       w;
    uint16_t       h;
    int16_t        xmin;
    int16_t        ymax;
    const uint8_t *outline_ptr;
    const uint8_t *blob_end;
} hif_glyph_hdr_t;

static bool hif_parse_glyph_hdr(const z8_font_face_t *f, uint32_t off, hif_glyph_hdr_t *out)
{
    if (!f || !off || off + 10u > f->size) {
        return false;
    }
    const uint8_t *p = f->blob + off;
    const uint8_t *end = f->blob + f->size;
    uint16_t fl = rd_u16(p);
    p += 2;
    if (fl & 0x0008u) {
        return false; /* Composite glyph unsupported */
    }
    uint16_t contours = 0u;
    if (fl & 0x0002u) {
        if (p + 2 > end) return false;
        contours = rd_u16(p);
        p += 2;
    }
    int16_t adv = (int16_t)f->adv0;
    uint16_t adv_mode = (fl >> 7) & 3u;
    if (adv_mode == 3u) {
        if (p + 2 > end) return false;
        adv = rd_i16(p);
        p += 2;
    } else if (adv_mode == 1u) {
        adv = (int16_t)(f->adv0 / 2u);
    }
    uint16_t vert_mode = (fl >> 5) & 3u;
    if (vert_mode == 3u) {
        if (p + 2 > end) return false;
        p += 2;
    }
    if (p + 8 > end) return false;
    uint16_t gw   = rd_u16(p);     p += 2;
    uint16_t gh   = rd_u16(p);     p += 2;
    int16_t  xmin = rd_i16(p);     p += 2;
    int16_t  ymax = rd_i16(p);     p += 2;
    if (!(fl & 0x0400u)) {
        if (p + 4 > end) return false;
        p += 4;
    }
    if (fl & 0x0200u) {
        if (p + 2 > end) return false;
        p += 2;
    }
    out->flags       = fl;
    out->contours    = contours;
    out->advance     = adv;
    out->w           = gw;
    out->h           = gh;
    out->xmin        = xmin;
    out->ymax        = ymax;
    out->outline_ptr = contours ? p : NULL;
    out->blob_end    = end;
    return true;
}

static bool chain_find_glyph(const z8_font_chain_t *chain, uint32_t cp,
                             const z8_font_face_t **out_face,
                             hif_glyph_hdr_t *out_hdr)
{
    if (!chain) {
        return false;
    }
    for (uint8_t i = 0u; i < chain->face_count; ++i) {
        const z8_font_face_t *f = &chain->faces[i];
        int32_t gid = hif_lookup_gid(f, cp);
        if (gid >= 0) {
            uint32_t off = hif_lookup_glyph_off(f, (uint16_t)gid);
            if (off && hif_parse_glyph_hdr(f, off, out_hdr)) {
                *out_face = f;
                return true;
            }
        }
    }
    return false;
}

bool z8_font_get_metrics(const z8_font_chain_t *chain, uint32_t unicode,
                         z8_font_metrics_t *out)
{
    if (!chain || !out || chain->px_size == 0u) {
        return false;
    }
    if (unicode == 0x20u || unicode == 0xA0u) {
        uint16_t sp = (uint16_t)((chain->px_size * 34u) / 100u);
        if (sp < 5u) sp = 5u;
        out->adv_w = sp;
        out->box_w = 0u;
        out->box_h = 0u;
        out->ofs_x = 0;
        out->ofs_y = 0;
        return true;
    }
    if (unicode == 0x3000u) { /* Ideographic space */
        out->adv_w = chain->px_size;
        out->box_w = 0u;
        out->box_h = 0u;
        out->ofs_x = 0;
        out->ofs_y = 0;
        return true;
    }
    if (unicode == 0x2713u || unicode == 0x21A9u) {
        const z8_font_face_t *f_chk = NULL;
        hif_glyph_hdr_t gh_chk;
        if (unicode == 0x21A9u || !chain_find_glyph(chain, unicode, &f_chk, &gh_chk)) {
            uint16_t w_px = (unicode == 0x21A9u)
                ? (uint16_t)((chain->px_size * 135u) / 100u)
                : chain->px_size;
            if (w_px > Z8_FONT_MAX_MASK_W) w_px = Z8_FONT_MAX_MASK_W;
            out->adv_w = w_px;
            out->box_w = w_px;
            out->box_h = (uint16_t)chain->line_height;
            out->ofs_x = 0;
            out->ofs_y = (int16_t)(-chain->base_line);
            return true;
        }
    }

    const z8_font_face_t *face = NULL;
    hif_glyph_hdr_t gh;
    if (!chain_find_glyph(chain, unicode, &face, &gh)) {
        return false;
    }

    int32_t px = (int32_t)chain->px_size;
    int32_t adv_px = ((int32_t)gh.advance * px + 1024) / 2048;
    if (adv_px < 4) adv_px = 4;

    int32_t bw = ((int32_t)gh.w * px + 2047) / 2048 + 2;
    int32_t x0 = ((int32_t)gh.xmin * px) / 2048;
    if (x0 < 0) {
        bw += -x0;
    }
    int32_t mw = adv_px + 2;
    if (bw > mw) mw = bw;
    if (mw > (int32_t)Z8_FONT_MAX_MASK_W) mw = (int32_t)Z8_FONT_MAX_MASK_W;
    int32_t mh = (int32_t)chain->line_height;
    /* The tails of g, p and y reach below the line. The mask grows downwards for them. */
    int32_t depth = (((int32_t)face->asc - gh.ymax + gh.h) * px + 2047) / 2048 + 1;
    if (depth > mh) mh = depth;
    if (mh > (int32_t)Z8_FONT_MAX_MASK_H) mh = (int32_t)Z8_FONT_MAX_MASK_H;

    out->adv_w = (uint16_t)adv_px;
    out->box_w = (uint16_t)mw;
    out->box_h = (uint16_t)mh;
    out->ofs_x = 0;
    out->ofs_y = (int16_t)(chain->line_height - chain->base_line - mh);
    return true;
}

static void trace_edge(z8_font_scratch_t *sc, int32_t mw, int32_t mh,
                       int32_t ax, int32_t ay, int32_t bx, int32_t by)
{
    int32_t sign = 1;
    if (ay > by) {
        int32_t tx = ax, ty = ay;
        ax = bx; ay = by;
        bx = tx; by = ty;
        sign = -1;
    }
    int32_t dy = by - ay;
    if (dy == 0) {
        return;
    }
    int32_t y_max_sub = mh * 16;
    int32_t x_max_sub = mw * 16;
    for (int32_t y = ((ay + 1) & ~3) + 2; y < by; y += 4) {
        if (y < 0 || y >= y_max_sub) {
            continue;
        }
        int32_t x = ax + (int32_t)(((int64_t)(bx - ax) * (int64_t)(y - ay)) / (int64_t)dy);
        if (x < 0) x = 0;
        if (x >= x_max_sub) continue;
        int16_t *row = sc->area[y >> 4];
        int32_t ix = x >> 4;
        row[ix] = (int16_t)(row[ix] + sign * (16 - (x & 15)));
        if (ix + 1 < mw) {
            row[ix + 1] = (int16_t)(row[ix + 1] + sign * (x & 15));
        }
    }
}

static inline int32_t rd_delta(const uint8_t **p, const uint8_t *end, int is_small)
{
    if (is_small) {
        if (*p >= end) return 0;
        return (int8_t)(*(*p)++);
    }
    if (*p + 2 > end) return 0;
    int32_t lo = (int32_t)(*(*p)++);
    int32_t hi = (int32_t)(*(*p)++);
    return (int16_t)(lo | (hi << 8));
}

static void rasterize_hif_contours(z8_font_scratch_t *sc,
                                   int32_t mw, int32_t mh,
                                   const hif_glyph_hdr_t *gh,
                                   int32_t px_size, int32_t asc_units)
{
    for (int32_t py = 0; py < mh; ++py) {
        for (int32_t px = 0; px < mw; ++px) {
            sc->area[py][px] = 0;
        }
    }
    if (!gh->outline_ptr || gh->contours == 0u) {
        return;
    }

    const uint8_t *data = gh->outline_ptr;
    const uint8_t *bend = gh->blob_end;
    if (data + 2 > bend) return;
    uint16_t npts = rd_u16(data);
    if (npts == 0u) return;

    int wide_ends = (npts > 255u);
    const uint8_t *ends = data + 2;
    size_t ends_bytes = (size_t)(gh->contours - 1u) * (wide_ends ? 2u : 1u);
    const uint8_t *on = ends + ends_bytes;
    size_t on_bytes = ((size_t)npts + 7u) / 8u;
    const uint8_t *runs_hdr = on + on_bytes;
    if (runs_hdr + 2 > bend) return;
    uint16_t dcount = rd_u16(runs_hdr);
    const uint8_t *runs = runs_hdr + 2;
    const uint8_t *p = runs + dcount;
    if (p > bend) return;

    uint32_t start = 0u;
    uint32_t kind  = 0u;
    uint32_t left  = 0u;
    int32_t  x = 0, y = 0;

    for (uint16_t c = 0u; c < gh->contours; ++c) {
        uint32_t end;
        if (c + 1u < gh->contours) {
            end = wide_ends ? ((uint32_t)rd_u16(ends + (size_t)c * 2u) + 1u)
                            : ((uint32_t)ends[c] + 1u);
        } else {
            end = npts;
        }
        if (end > npts || end < start) {
            break;
        }

        uint32_t cnt = 0u;
        for (uint32_t i = start; i < end; ++i) {
            if (left == 0u) {
                if (runs >= p) break;
                kind = *runs++;
                left = (kind & 63u) + 1u;
            }
            --left;
            x += rd_delta(&p, bend, (int)(kind & 128u));
            y += rd_delta(&p, bend, (int)(kind & 64u));
            if (cnt < Z8_FONT_MAX_PTS) {
                sc->pt_x[cnt] = (x * px_size + 64) / 128;
                sc->pt_y[cnt] = ((asc_units - y) * px_size + 64) / 128;
                sc->on_curve[cnt] = (uint8_t)((on[i >> 3] >> (i & 7u)) & 1u);
                ++cnt;
            }
        }
        start = end;
        if (cnt < 2u) {
            continue;
        }

        int32_t first_x, first_y;
        uint32_t idx0 = 0u;
        if (sc->on_curve[0]) {
            first_x = sc->pt_x[0];
            first_y = sc->pt_y[0];
            idx0 = 1u;
        } else if (sc->on_curve[cnt - 1u]) {
            first_x = sc->pt_x[cnt - 1u];
            first_y = sc->pt_y[cnt - 1u];
            idx0 = 0u;
        } else {
            first_x = (sc->pt_x[cnt - 1u] + sc->pt_x[0]) / 2;
            first_y = (sc->pt_y[cnt - 1u] + sc->pt_y[0]) / 2;
            idx0 = 0u;
        }

        int32_t last_x = first_x, last_y = first_y;
        int32_t ctrl_x = first_x, ctrl_y = first_y;
        int pending = 0;

        for (uint32_t step = 0u; step <= cnt - idx0; ++step) {
            int32_t qx, qy;
            int curve;
            if (step < cnt - idx0) {
                uint32_t k = idx0 + step;
                qx = sc->pt_x[k];
                qy = sc->pt_y[k];
                curve = !sc->on_curve[k];
            } else {
                qx = first_x;
                qy = first_y;
                curve = 0;
            }

            int32_t dest_x = curve ? ((ctrl_x + qx) / 2) : qx;
            int32_t dest_y = curve ? ((ctrl_y + qy) / 2) : qy;

            if (pending) {
                int32_t ax = last_x, ay = last_y;
                for (int32_t s = 1; s <= 4; ++s) {
                    int32_t u = 4 - s;
                    int32_t bx = (last_x * u * u + 2 * ctrl_x * u * s + dest_x * s * s) / 16;
                    int32_t by = (last_y * u * u + 2 * ctrl_y * u * s + dest_y * s * s) / 16;
                    trace_edge(sc, mw, mh, ax, ay, bx, by);
                    ax = bx;
                    ay = by;
                }
                last_x = dest_x;
                last_y = dest_y;
            } else if (!curve) {
                trace_edge(sc, mw, mh, last_x, last_y, qx, qy);
                last_x = qx;
                last_y = qy;
            }
            pending = curve;
            ctrl_x = qx;
            ctrl_y = qy;
        }
    }
}

static void rasterize_checkmark(uint8_t *dst, uint32_t stride, uint16_t w, uint16_t h)
{
    for (uint16_t y = 0u; y < h; ++y) {
        uint8_t *row = dst + (size_t)y * stride;
        for (uint16_t x = 0u; x < w; ++x) row[x] = 0u;
    }
    int32_t x0 = (w * 15) / 100, y0 = (h * 55) / 100;
    int32_t x1 = (w * 40) / 100, y1 = (h * 78) / 100;
    int32_t x2 = (w * 85) / 100, y2 = (h * 22) / 100;
    for (int32_t t = 0; t <= 16; ++t) {
        int32_t px = x0 + ((x1 - x0) * t) / 16;
        int32_t py = y0 + ((y1 - y0) * t) / 16;
        if (px >= 0 && px < w && py >= 0 && py < h) dst[(size_t)py * stride + (size_t)px] = 255u;
        if (px >= 0 && px < w && py + 1 < h) dst[(size_t)(py + 1) * stride + (size_t)px] = 255u;
    }
    for (int32_t t = 0; t <= 24; ++t) {
        int32_t px = x1 + ((x2 - x1) * t) / 24;
        int32_t py = y1 + ((y2 - y1) * t) / 24;
        if (px >= 0 && px < w && py >= 0 && py < h) dst[(size_t)py * stride + (size_t)px] = 255u;
        if (px >= 0 && px < w && py + 1 < h) dst[(size_t)(py + 1) * stride + (size_t)px] = 255u;
    }
}

/* Crisp Nikon-style U-turn return arrow (U+21A9):
 *    <----+
 *         |
 *   ------+   */
static void rasterize_return_arrow(uint8_t *dst, uint32_t stride, int32_t w, int32_t h)
{
    for (int32_t y = 0; y < h; ++y) {
        uint8_t *row = dst + (size_t)y * stride;
        for (int32_t x = 0; x < w; ++x) row[x] = 0u;
    }
    /* 4x4 supersampled pure-integer antialiased Nikon-style U-turn return arrow.
     * Coordinates are in 1/8-pixel fixed point (subpixel centers at px*8 + {1,3,5,7}). */
    int32_t w8     = w * 8;
    int32_t h8     = h * 8;
    int32_t y_top  = (h8 * 33) / 100;
    int32_t y_bot  = (h8 * 73) / 100;
    int32_t r_mid  = (y_bot - y_top) / 2;
    if (r_mid < 12) r_mid = 12;
    int32_t y_c    = y_top + r_mid;
    int32_t hw     = (h8 * 65) / 1000;
    if (hw < 5) hw = 5;
    int32_t r_out  = r_mid + hw;
    int32_t r_in   = (r_mid > hw) ? (r_mid - hw) : 0;
    int64_t r_out2 = (int64_t)r_out * (int64_t)r_out;
    int64_t r_in2  = (int64_t)r_in * (int64_t)r_in;
    int32_t x_c    = (w8 * 86) / 100 - r_out;
    int32_t x_tip  = (w8 * 12) / 100;
    int32_t head_w = (h8 * 25) / 100;
    if (head_w < 12) head_w = 12;
    int32_t x_base = x_tip + head_w;
    int32_t ah     = (h8 * 22) / 100;
    if (ah < 10) ah = 10;
    int32_t x_tail = (w8 * 22) / 100;
    if (x_c < x_base + 4) x_c = x_base + 4;

    for (int32_t py = 0; py < h; ++py) {
        uint8_t *row = dst + (size_t)py * stride;
        for (int32_t px = 0; px < w; ++px) {
            uint32_t cov = 0u;
            for (int32_t sy_i = 0; sy_i < 4; ++sy_i) {
                int32_t sy = py * 8 + sy_i * 2 + 1;
                int32_t dy_top = sy - y_top;
                if (dy_top < 0) dy_top = -dy_top;
                int32_t dy_bot = sy - y_bot;
                if (dy_bot < 0) dy_bot = -dy_bot;
                int32_t dy_c = sy - y_c;
                int64_t dy_c2 = (int64_t)dy_c * (int64_t)dy_c;
                for (int32_t sx_i = 0; sx_i < 4; ++sx_i) {
                    int32_t sx = px * 8 + sx_i * 2 + 1;
                    int hit = 0;
                    if (sx >= x_base - hw && sx <= x_c && dy_top <= hw) {
                        hit = 1;
                    } else if (sx >= x_tail && sx <= x_c && dy_bot <= hw) {
                        hit = 1;
                    } else if (sx >= x_c) {
                        int32_t dx_c = sx - x_c;
                        int64_t d2 = (int64_t)dx_c * (int64_t)dx_c + dy_c2;
                        if (d2 <= r_out2 && d2 >= r_in2) {
                            hit = 1;
                        }
                    } else if (sx >= x_tip && sx <= x_base) {
                        int32_t dx_h = sx - x_tip;
                        if ((int64_t)dy_top * (int64_t)head_w <= (int64_t)ah * (int64_t)dx_h) {
                            hit = 1;
                        }
                    }
                    if (hit) ++cov;
                }
            }
            row[px] = (uint8_t)((cov * 255u + 8u) / 16u);
        }
    }
}

static void zero_pad_mask(uint8_t *dst, uint32_t stride,
                          int32_t mw, int32_t mh, uint16_t box_w, uint16_t box_h)
{
    for (int32_t py = 0; py < mh; ++py) {
        uint8_t *row = dst + (size_t)py * stride;
        for (uint32_t px = (uint32_t)mw; px < box_w; ++px) {
            row[px] = 0u;
        }
    }
    for (uint32_t py = (uint32_t)mh; py < box_h; ++py) {
        uint8_t *row = dst + (size_t)py * stride;
        for (uint32_t px = 0u; px < box_w; ++px) {
            row[px] = 0u;
        }
    }
}

bool z8_font_rasterize_a8(const z8_font_chain_t *chain,
                          z8_font_scratch_t *scratch,
                          uint32_t unicode,
                          uint8_t *dst,
                          uint32_t stride,
                          uint16_t box_w,
                          uint16_t box_h)
{
    if (!chain || !scratch || !dst || box_w == 0u || box_h == 0u || stride < box_w) {
        return false;
    }
    int32_t mw = (box_w > Z8_FONT_MAX_MASK_W) ? (int32_t)Z8_FONT_MAX_MASK_W : (int32_t)box_w;
    int32_t mh = (box_h > Z8_FONT_MAX_MASK_H) ? (int32_t)Z8_FONT_MAX_MASK_H : (int32_t)box_h;

    if (unicode == 0x21A9u) {
        rasterize_return_arrow(dst, stride, mw, mh);
        zero_pad_mask(dst, stride, mw, mh, box_w, box_h);
        return true;
    }

    const z8_font_face_t *face = NULL;
    hif_glyph_hdr_t gh;
    if (!chain_find_glyph(chain, unicode, &face, &gh)) {
        if (unicode == 0x2713u) {
            rasterize_checkmark(dst, stride, (uint16_t)mw, (uint16_t)mh);
            zero_pad_mask(dst, stride, mw, mh, box_w, box_h);
            return true;
        }
        return false;
    }

    rasterize_hif_contours(scratch, mw, mh, &gh, (int32_t)chain->px_size, (int32_t)face->asc);

    for (int32_t py = 0; py < mh; ++py) {
        uint8_t *out_row = dst + (size_t)py * stride;
        int32_t sum = 0;
        for (int32_t px = 0; px < mw; ++px) {
            sum += scratch->area[py][px];
            int32_t a = (sum < 0) ? -sum : sum;
            int32_t v = (a >= 64) ? 255 : (a * 4 + (a * (64 - a)) / 32);
            if (v > 255) v = 255;
            out_row[px] = (uint8_t)v;
        }
    }
    zero_pad_mask(dst, stride, mw, mh, box_w, box_h);
    return true;
}

static uint32_t utf8_next(const char **ps)
{
    const uint8_t *s = (const uint8_t *)(*ps);
    uint8_t c = s[0];
    if (c == 0u) return 0u;
    if (c < 0x80u) {
        *ps += 1;
        return c;
    }
    if ((c & 0xE0u) == 0xC0u && (s[1] & 0xC0u) == 0x80u) {
        *ps += 2;
        return ((uint32_t)(c & 0x1Fu) << 6) | (uint32_t)(s[1] & 0x3Fu);
    }
    if ((c & 0xF0u) == 0xE0u && (s[1] & 0xC0u) == 0x80u && (s[2] & 0xC0u) == 0x80u) {
        *ps += 3;
        return ((uint32_t)(c & 0x0Fu) << 12) |
               ((uint32_t)(s[1] & 0x3Fu) << 6) |
               (uint32_t)(s[2] & 0x3Fu);
    }
    if ((c & 0xF8u) == 0xF0u && (s[1] & 0xC0u) == 0x80u &&
        (s[2] & 0xC0u) == 0x80u && (s[3] & 0xC0u) == 0x80u) {
        *ps += 4;
        return ((uint32_t)(c & 0x07u) << 18) |
               ((uint32_t)(s[1] & 0x3Fu) << 12) |
               ((uint32_t)(s[2] & 0x3Fu) << 6) |
               (uint32_t)(s[3] & 0x3Fu);
    }
    *ps += 1;
    return 0xFFFDu;
}

uint32_t z8_font_measure_utf8(const z8_font_chain_t *chain, const char *utf8)
{
    if (!chain || !utf8) {
        return 0u;
    }
    uint32_t total = 0u;
    const char *p = utf8;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        if (cp == '\n' || cp == '\r') break;
        z8_font_metrics_t m;
        if (z8_font_get_metrics(chain, cp, &m)) {
            total += m.adv_w;
        } else {
            total += chain->px_size;
        }
    }
    return total;
}
