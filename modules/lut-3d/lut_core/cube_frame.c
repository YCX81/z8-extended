/* SPDX-License-Identifier: GPL-3.0-only */
/* V71.7 NV16 (4:2:2) 4 MiB Tagged YCbCr Cache Scalar Row Kernel.
 * Adapted from PIPA's Fenestra-Z8-C311-source (GPL-3.0-only)/modules/jpeg_lut/cube_frame.c.
 * Strictly scalar (-mgeneral-regs-only), zero FP, zero SIMD, zero .data/.bss.
 */
#include <stddef.h>
#include "cube_frame.h"

/* 20-bit cache index = ((cr & 63) << 14) | ((cb & 63) << 8) | y.
 * 4-bit nonzero tag (1..16) in bits 24..31 distinguishes the 16 chroma quadrants. */
static inline uint32_t tag_for(unsigned cb, unsigned cr)
{
    return 1u + (cb >> 6) + ((cr >> 6) << 2);
}

_Static_assert(__atomic_always_lock_free(sizeof(uint32_t), 0),
               "cache words must be single-copy atomic");

void jpeg_cube_cache_warm(const JpegCube *cube, uint32_t *cache, uint32_t first, uint32_t end)
{
    if (!cube || !cache) {
        return;
    }
    if (end > CUBE_FRAME_CACHE_WORDS) {
        end = CUBE_FRAME_CACHE_WORDS;
    }
    while (first < end) {
        uint32_t group = first >> 8;
        uint32_t next = (group + 1u) << 8;
        if (next > end) {
            next = end;
        }
        /* For each 6-bit chroma index, pre-warm central chroma in 96..159. */
        unsigned cb = 96u + ((group + 32u) & 63u);
        unsigned cr = 96u + (((group >> 6) + 32u) & 63u);
        uint32_t tag = tag_for(cb, cr) << 24;
        JpegCubeChroma offset = jpeg_cube_chroma(cb, cr);
        uint32_t *page = cache + (group << 8);
        for (unsigned y = first & 255u; y < next - (group << 8); ++y) {
            __atomic_store_n(page + y, tag | jpeg_cube_sample(cube, y, offset), __ATOMIC_RELAXED);
        }
        first = next;
    }
}

static __attribute__((noinline)) uint64_t fill_pair(const JpegCube *cube, uint32_t *page,
                                                    uint32_t ys, uint32_t uv,
                                                    uint32_t tag, uint32_t a, uint32_t b)
{
    unsigned y0 = ys & 255u;
    unsigned y1 = ys >> 8;
    JpegCubeChroma offset = jpeg_cube_chroma(uv & 255u, uv >> 8);
    if ((a >> 24) != tag) {
        a = (tag << 24) | jpeg_cube_sample(cube, y0, offset);
        __atomic_store_n(page + y0, a, __ATOMIC_RELAXED);
    }
    if (y1 == y0) {
        b = a;
    } else if ((b >> 24) != tag) {
        b = (tag << 24) | jpeg_cube_sample(cube, y1, offset);
        __atomic_store_n(page + y1, b, __ATOMIC_RELAXED);
    }
    return (uint64_t)a | ((uint64_t)b << 32);
}

static inline uint32_t load_pair(const uint8_t *p, int aligned)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if (aligned) {
        uint16_t value;
        __builtin_memcpy(&value, __builtin_assume_aligned(p, 2), sizeof(value));
        return value;
    }
#else
    (void)aligned;
#endif
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static inline void store_pair(uint8_t *p, uint32_t value, int aligned)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if (aligned) {
        uint16_t pair = (uint16_t)value;
        __builtin_memcpy(__builtin_assume_aligned(p, 2), &pair, sizeof(pair));
        return;
    }
#else
    (void)aligned;
#endif
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

static __attribute__((always_inline)) inline uint32_t render_row(
    const JpegCube *cube, uint32_t *cache,
    const uint8_t *sy, const uint8_t *sc,
    uint8_t *dy, uint8_t *dc, uint32_t width, int aligned)
{
    const uint8_t *end = sy + (width & ~1u);
    uint32_t misses = 0u;
    while (sy != end) {
        uint32_t uv = load_pair(sc, aligned);
        uint32_t ys = load_pair(sy, aligned);
        sy += 2;
        sc += 2;
        unsigned cb = uv & 255u;
        unsigned cr = uv >> 8;
        uint32_t *page = cache + (((cr & 63u) << 14) | ((cb & 63u) << 8));
        uint32_t tag = tag_for(cb, cr);
        uint32_t a = __atomic_load_n(page + (ys & 255u), __ATOMIC_RELAXED);
        uint32_t b = __atomic_load_n(page + (ys >> 8), __ATOMIC_RELAXED);
        if (__builtin_expect((a >> 24) != tag || (b >> 24) != tag, 0)) {
            misses += (unsigned)((a >> 24) != tag);
            misses += (unsigned)((ys >> 8) != (ys & 255u) && (b >> 24) != tag);
            uint64_t pair = fill_pair(cube, page, ys, uv, tag, a, b);
            a = (uint32_t)pair;
            b = (uint32_t)(pair >> 32);
        }
        store_pair(dy, (a & 255u) | ((b & 255u) << 8), aligned);
        /* Rounded byte-wise average matching NEON vrhadd_u8 bit-for-bit. */
        uint32_t chroma = (a | b) - (((a ^ b) >> 1) & 0x007f7f00u);
        store_pair(dc, chroma >> 8, aligned);
        dy += 2;
        dc += 2;
    }
    return misses;
}

#if defined(__ELF__) && !defined(V71R7_HOST_TEST)
__attribute__((section(".reserve_slot_a.lut_exact")))
#endif
void jpeg_cube_exact_row(const uint32_t *table, const uint8_t *sy, const uint8_t *sc,
                         uint8_t *dy, uint8_t *dc, uint32_t width)
{
    for (uint32_t x = 0; x + 1u < width; x += 2u) {
        uint32_t off = jpeg_cube_exact_page(sc[x], sc[x + 1]);
        unsigned mask = jpeg_cube_line_mask(sc[x+1]);
        uint32_t a = table[off | (sy[x] ^ mask)], b = table[off | (sy[x+1] ^ mask)];
        uint32_t chroma = (a | b) - (((a ^ b) >> 1) & 0x007f7f00u);
        dy[x] = (uint8_t)a;
        dy[x + 1] = (uint8_t)b;
        dc[x] = (uint8_t)(chroma >> 8);
        dc[x + 1] = (uint8_t)(chroma >> 16);
    }
}

/* A pinned partial table is shared across workers. Equal keys always
 * resolve to the same 24-bit result, even when two cores miss at once. */
#if defined(__ELF__) && !defined(V71R7_HOST_TEST)
__attribute__((section(".v71r7_lut_menu.lut_sparse_scalar"),noinline,minsize))
#endif
uint32_t jpeg_cube_sparse_row_scalar(const JpegCube *cube, uint32_t *table,
                                     const uint8_t *sy, const uint8_t *sc,
                                     uint8_t *dy, uint8_t *dc, uint32_t width)
{
    uint32_t misses = 0;
    for (uint32_t x = 0; x + 1u < width; x += 2u) {
        uint32_t p[2];
        for (unsigned j = 0; j < 2u; ++j) {
            uint32_t *word = table + jpeg_cube_exact_index(sc[x], sc[x + 1], sy[x + j]);
            p[j] = __atomic_load_n(word, __ATOMIC_RELAXED);
            if (p[j] == UINT32_MAX) {
                p[j] = jpeg_cube_sample(cube, sy[x+j], jpeg_cube_chroma(sc[x], sc[x+1]));
                __atomic_store_n(word, p[j], __ATOMIC_RELAXED);
                ++misses;
            }
        }
        uint32_t chroma = (p[0] | p[1]) - (((p[0] ^ p[1]) >> 1) & 0x007f7f00u);
        dy[x] = (uint8_t)p[0];
        dy[x+1] = (uint8_t)p[1];
        dc[x] = (uint8_t)(chroma >> 8);
        dc[x+1] = (uint8_t)(chroma >> 16);
    }
    return misses;
}

#if V71R7_LUT_PAGE_CODE
#if defined(__ELF__) && !defined(V71R7_HOST_TEST)
#define PAGE_TEXT __attribute__((section(".core2_hd.lut_page_cache"),noinline,minsize))
#else
#define PAGE_TEXT
#endif
#define PAGE_META_USED (UINT64_C(1) << 32)
#define PAGE_META_KEY(meta) ((uint32_t)(((meta) >> 16) & 0xffffu))
#define PAGE_META_READY(meta) ((unsigned)((meta) & 0xffu))
#define PAGE_META_BUILDING(meta) ((unsigned)(((meta) >> 8) & 0xffu))

static inline void page_stat_add(uint32_t *field, uint32_t n)
{
    if (n) __atomic_fetch_add(field, n, __ATOMIC_RELAXED);
}

static inline int page_dir_ready(uint32_t v)
{
    return (v & 0xffff0000u) == 0u;
}

static inline uint32_t page_dir_slot(uint32_t v)
{
    return v & (uint32_t)JPEG_CUBE_PAGE_SLOT_MASK;
}

/* Same central-first order as exact_slice_offset(): 64 adjacent Cb values
 * per slice, alternating Cr around 128, first the two central Cb bands and
 * then the two outer bands. p is a page index in [0, 65536). */
static inline uint32_t page_key_at(uint32_t p)
{
    uint32_t slice = p >> 6;
    uint32_t row = (slice & 511u) >> 1;
    uint32_t cr = (row & 1u) ? 127u - row / 2u : 128u + row / 2u;
    uint32_t band = slice < 512u ? 1u + (slice & 1u) : 3u * (slice & 1u);
    uint32_t cb = (band << 6) | (p & 63u);
    return (cr << 8) | cb;
}

static int page_alloc_slot(JpegPageCache *cache, uint32_t key)
{
    uint32_t slot = UINT32_MAX;
    int from_free = 0;
    for (;;) {
        uint32_t top = __atomic_load_n(&cache->free_top, __ATOMIC_ACQUIRE);
        if (!top) break;
        if (__atomic_compare_exchange_n(&cache->free_top, &top, top - 1u, 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            slot = cache->free_slots[top - 1u];
            from_free = 1;
            break;
        }
    }
    if (slot == UINT32_MAX) {
        slot = __atomic_fetch_add(cache->next_slot, 1u, __ATOMIC_RELAXED);
        if (slot >= cache->page_count || slot >= JPEG_CUBE_PAGE_MAX) return -1;
    }
    __atomic_store_n(&cache->slot_meta[slot],
                     PAGE_META_USED | ((uint64_t)key << 16), __ATOMIC_RELAXED);
    page_stat_add(from_free ? &cache->stats.free_used : &cache->stats.allocations, 1u);
    return (int)slot;
}

PAGE_TEXT int jpeg_cube_page_lookup(const JpegCube *cube, JpegPageCache *cache,
                                    unsigned cb, unsigned cr, uint32_t *built)
{
    (void)built;
    if (!cube || !cache || !cache->dir || !cache->pages || !cache->slot_meta ||
        !cache->free_slots || !cache->next_slot ||
        !cache->page_count || cache->page_count > JPEG_CUBE_PAGE_MAX)
        return -1;
    uint32_t key = ((cr & 255u) << 8) | (cb & 255u);
    uint32_t cur = __atomic_load_n(&cache->dir[key], __ATOMIC_ACQUIRE);
    if (page_dir_ready(cur)) return (int)page_dir_slot(cur);
    if (cur != JPEG_CUBE_PAGE_INVALID) {
        page_stat_add(&cache->stats.overflows, 1u);
        return -1;
    }
    if (__atomic_load_n(&cache->free_top, __ATOMIC_RELAXED) == 0u &&
        __atomic_load_n(cache->next_slot, __ATOMIC_RELAXED) >= cache->page_count) {
        uint32_t expect_full = JPEG_CUBE_PAGE_INVALID;
        (void)__atomic_compare_exchange_n(&cache->dir[key], &expect_full,
                                          JPEG_CUBE_PAGE_OVERFLOW,
                                          0, __ATOMIC_RELEASE, __ATOMIC_RELAXED);
        page_stat_add(&cache->stats.overflows, 1u);
        return -1;
    }
    uint32_t expect = JPEG_CUBE_PAGE_INVALID;
    if (!__atomic_compare_exchange_n(&cache->dir[key], &expect, JPEG_CUBE_PAGE_BUILDING,
                                     0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
        cur = __atomic_load_n(&cache->dir[key], __ATOMIC_ACQUIRE);
        if (page_dir_ready(cur)) return (int)page_dir_slot(cur);
        page_stat_add(&cache->stats.overflows, 1u);
        return -1;
    }
    int slot = page_alloc_slot(cache, key);
    if (slot < 0) {
        __atomic_store_n(&cache->dir[key], JPEG_CUBE_PAGE_OVERFLOW, __ATOMIC_RELEASE);
        page_stat_add(&cache->stats.overflows, 1u);
        return -1;
    }
    __atomic_store_n(&cache->dir[key], (uint32_t)slot, __ATOMIC_RELEASE);
    return slot;
}

/* Build only the requested 32-luma bands. Once a page already has some data,
 * a later miss promotes the whole page so burst frames take the fast path. */
static PAGE_TEXT int page_ensure_bands(const JpegCube *cube, JpegPageCache *cache,
                                       uint32_t key, uint32_t slot, unsigned bands, uint32_t *built)
{
    if (!cube || !cache || !cache->slot_meta || !cache->pages ||
        slot >= cache->page_count || !bands) return -1;
    JpegCubeChroma offset = jpeg_cube_chroma(key & 255u, key >> 8);
    unsigned line_mask = jpeg_cube_line_mask(key >> 8);
    uint32_t *page = cache->pages + ((size_t)slot << 8);
    uint64_t first = __atomic_load_n(&cache->slot_meta[slot], __ATOMIC_ACQUIRE);
    if (!(first & PAGE_META_USED) || PAGE_META_KEY(first) != key) return -1;
    if (PAGE_META_READY(first) != 0u) bands = JPEG_CUBE_PAGE_FULL;
    for (;;) {
        uint64_t m = __atomic_load_n(&cache->slot_meta[slot], __ATOMIC_ACQUIRE);
        if (!(m & PAGE_META_USED) || PAGE_META_KEY(m) != key) return -1;
        unsigned ready = PAGE_META_READY(m);
        unsigned building = PAGE_META_BUILDING(m);
        unsigned missing = bands & ~ready;
        if (!missing) return 1;
        if (building & missing) return -1;
        unsigned band = (unsigned)__builtin_ctz(missing);
        uint64_t claim = m | (UINT64_C(1) << (8u + band));
        if (!__atomic_compare_exchange_n(&cache->slot_meta[slot], &m, claim, 0,
                                         __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
            continue;
        unsigned y0 = band << 5;
        for (unsigned j = 0u; j < 32u; ++j) {
            unsigned y = y0 + j;
            page[y ^ line_mask] = jpeg_cube_sample(cube, y, offset);
        }
        uint64_t pub = claim;
        for (;;) {
            uint64_t next = (pub | (UINT64_C(1) << band)) &
                            ~(UINT64_C(1) << (8u + band));
            if (__atomic_compare_exchange_n(&cache->slot_meta[slot], &pub, next, 0,
                                            __ATOMIC_RELEASE, __ATOMIC_ACQUIRE)) {
                if (PAGE_META_READY(pub) != JPEG_CUBE_PAGE_FULL &&
                    PAGE_META_READY(next) == JPEG_CUBE_PAGE_FULL)
                    __atomic_store_n(&cache->dir[key],
                                     slot | (uint32_t)JPEG_CUBE_PAGE_FULL_BIT,
                                     __ATOMIC_RELEASE);
                break;
            }
        }
        page_stat_add(&cache->stats.bands_built, 1u);
        if (built) ++*built;
    }
}

PAGE_TEXT uint32_t jpeg_cube_page_row_scalar(const JpegCube *cube, JpegPageCache *cache,
                                             const uint8_t *sy, const uint8_t *sc,
                                             uint8_t *dy, uint8_t *dc, uint32_t width)
{
    uint32_t built = 0u;
    if (!cube || !cache || !sy || !sc || !dy || !dc || width < 2u) return 0u;
    for (uint32_t x = 0u; x + 1u < width; x += 2u) {
        unsigned cb = sc[x], cr = sc[x + 1u];
        uint32_t key = ((uint32_t)cr << 8) | cb;
        int slot = jpeg_cube_page_lookup(cube, cache, cb, cr, &built);
        uint32_t a, b;
        int hit = 0;
        if (slot >= 0) {
            unsigned need = (1u << (sy[x] >> 5)) | (1u << (sy[x + 1u] >> 5));
            if (page_ensure_bands(cube, cache, key, (uint32_t)slot, need, &built) > 0) {
                unsigned mask = jpeg_cube_line_mask(cr);
                const uint32_t *page = cache->pages + ((size_t)(unsigned)slot << 8);
                a = __atomic_load_n(&page[sy[x] ^ mask], __ATOMIC_RELAXED);
                b = __atomic_load_n(&page[sy[x + 1u] ^ mask], __ATOMIC_RELAXED);
                hit = 1;
            }
        }
        if (!hit) {
            JpegCubeChroma offset = jpeg_cube_chroma(cb, cr);
            a = jpeg_cube_sample(cube, sy[x], offset);
            b = jpeg_cube_sample(cube, sy[x + 1u], offset);
        }
        uint32_t chroma = (a | b) - (((a ^ b) >> 1) & 0x007f7f00u);
        dy[x] = (uint8_t)a;
        dy[x + 1u] = (uint8_t)b;
        dc[x] = (uint8_t)(chroma >> 8);
        dc[x + 1u] = (uint8_t)(chroma >> 16);
    }
    return built;
}

PAGE_TEXT void jpeg_cube_page_prepare(JpegPageCache *cache, const uint8_t *sc,
                                      uint32_t width, uint32_t height, uint32_t stride)
{
    if (!cache || !cache->dir || !cache->slot_meta || !cache->free_slots ||
        !cache->next_slot || !cache->page_count ||
        cache->page_count > JPEG_CUBE_PAGE_MAX || !sc ||
        width < 2u || !height || stride < width) return;
    page_stat_add(&cache->stats.prepare_calls, 1u);
    uint32_t have_free = __atomic_load_n(&cache->free_top, __ATOMIC_ACQUIRE);
    uint32_t next = __atomic_load_n(cache->next_slot, __ATOMIC_RELAXED);

    uint8_t bloom[1024];
    for (unsigned i = 0u; i < sizeof(bloom); ++i) bloom[i] = 0u;
    uint32_t rows = height < 16u ? height : 16u;
    uint32_t cols = (width >> 1) < 64u ? (width >> 1) : 64u;
    uint32_t missing = 0u;
    for (uint32_t iy = 0u; iy < rows; ++iy) {
        uint32_t y = (uint32_t)(((uint64_t)(2u * iy + 1u) * height) / (2u * rows));
        const uint8_t *row = sc + (size_t)y * stride;
        for (uint32_t ix = 0u; ix < cols; ++ix) {
            uint32_t pair = (uint32_t)(((uint64_t)(2u * ix + 1u) * (width >> 1)) /
                                       (2u * cols));
            uint32_t key = (uint32_t)row[2u * pair] |
                           ((uint32_t)row[2u * pair + 1u] << 8);
            uint32_t cur = __atomic_load_n(&cache->dir[key], __ATOMIC_RELAXED);
            if (page_dir_ready(cur)) {
                uint32_t h1 = key & 8191u;
                uint32_t h2 = (key * 2654435761u) >> 19;
                bloom[h1 >> 3] |= (uint8_t)(1u << (h1 & 7u));
                bloom[h2 >> 3] |= (uint8_t)(1u << (h2 & 7u));
            } else {
                if (cur == JPEG_CUBE_PAGE_OVERFLOW)
                    __atomic_store_n(&cache->dir[key], JPEG_CUBE_PAGE_INVALID,
                                     __ATOMIC_RELAXED);
                ++missing;
            }
        }
    }
    if (missing) page_stat_add(&cache->stats.prepare_missing, missing);
    if (!missing || have_free != 0u || next < cache->page_count) return;
    uint32_t target = missing;
    if (target > cache->page_count / 2u) target = cache->page_count / 2u;
    if (!target) target = 1u;

    uint32_t cursor = cache->evict_cursor;
    if (cursor >= cache->page_count) cursor = 0u;
    uint32_t free_n = 0u, scanned = 0u;
    while (free_n < target && scanned < cache->page_count) {
        uint32_t slot = cursor++;
        if (cursor == cache->page_count) cursor = 0u;
        ++scanned;
        uint64_t meta = __atomic_load_n(&cache->slot_meta[slot], __ATOMIC_RELAXED);
        if (!(meta & PAGE_META_USED)) continue;
        uint32_t key = PAGE_META_KEY(meta);
        uint32_t h1 = key & 8191u;
        uint32_t h2 = (key * 2654435761u) >> 19;
        if ((bloom[h1 >> 3] & (uint8_t)(1u << (h1 & 7u))) &&
            (bloom[h2 >> 3] & (uint8_t)(1u << (h2 & 7u)))) continue;
        uint32_t cur = __atomic_load_n(&cache->dir[key], __ATOMIC_RELAXED);
        if (page_dir_ready(cur) && page_dir_slot(cur) == slot)
            __atomic_store_n(&cache->dir[key], JPEG_CUBE_PAGE_INVALID, __ATOMIC_RELEASE);
        __atomic_store_n(&cache->slot_meta[slot], 0u, __ATOMIC_RELAXED);
        cache->free_slots[free_n++] = (uint16_t)slot;
    }
    cache->evict_cursor = cursor;
    __atomic_store_n(&cache->free_top, free_n, __ATOMIC_RELEASE);
    page_stat_add(&cache->stats.evicted, free_n);
}

PAGE_TEXT uint32_t jpeg_cube_page_step(const JpegCube *cube, JpegPageCache *cache, uint32_t *cursor)
{
    if (!cube || !cache || !cursor || !cache->dir || !cache->pages ||
        !cache->slot_meta || !cache->free_slots || !cache->next_slot ||
        !cache->page_count || cache->page_count > JPEG_CUBE_PAGE_MAX)
        return 0u;
    uint32_t start = *cursor;
    if (start >= JPEG_CUBE_PAGE_DIR_ENTRIES) return 0u;
    uint32_t end = start + 64u;
    if (end > JPEG_CUBE_PAGE_DIR_ENTRIES) end = JPEG_CUBE_PAGE_DIR_ENTRIES;
    uint32_t built = 0u;
    for (uint32_t p = start; p < end; ++p) {
        if (__atomic_load_n(&cache->free_top, __ATOMIC_RELAXED) != 0u ||
            __atomic_load_n(cache->next_slot, __ATOMIC_RELAXED) >= cache->page_count)
            break;
        uint32_t key = page_key_at(p);
        int slot = jpeg_cube_page_lookup(cube, cache, key & 255u, key >> 8, &built);
        if (slot < 0) continue;
        uint64_t before = __atomic_load_n(&cache->slot_meta[slot], __ATOMIC_ACQUIRE);
        if (PAGE_META_READY(before) != JPEG_CUBE_PAGE_FULL &&
            page_ensure_bands(cube, cache, key, (uint32_t)slot,
                              JPEG_CUBE_PAGE_FULL, NULL) > 0 &&
            PAGE_META_READY(__atomic_load_n(&cache->slot_meta[slot], __ATOMIC_ACQUIRE))
                == JPEG_CUBE_PAGE_FULL)
            ++built;
    }
    *cursor = end;
    return built;
}
#endif

__attribute__((noinline)) uint32_t jpeg_cube_cache_row_scalar(
    const JpegCube *cube, uint32_t *cache,
    const uint8_t *sy, const uint8_t *sc,
    uint8_t *dy, uint8_t *dc, uint32_t width)
{
    if (!cube || !cache || !sy || !sc || !dy || !dc || width < 2u) {
        return 0u;
    }
    if (((uintptr_t)sy | (uintptr_t)sc | (uintptr_t)dy | (uintptr_t)dc) & 1u) {
        return render_row(cube, cache, sy, sc, dy, dc, width, 0);
    }
    return render_row(cube, cache, sy, sc, dy, dc, width, 1);
}

__attribute__((noinline)) void jpeg_cube_cache_row(
    const JpegCube *cube, uint32_t *cache,
    const uint8_t *sy, const uint8_t *sc,
    uint8_t *dy, uint8_t *dc, uint32_t width)
{
    (void)jpeg_cube_cache_row_scalar(cube, cache, sy, sc, dy, dc, width);
}
