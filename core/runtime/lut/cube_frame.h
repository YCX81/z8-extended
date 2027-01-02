/* SPDX-License-Identifier: GPL-3.0-only */
/* V71.7 NV16 (4:2:2) 4 MiB Tagged YCbCr Cache Row Kernels (Scalar & AArch64 NEON).
 * Adapted from PIPA's Fenestra-Z8-C311-source (GPL-3.0-only)/modules/jpeg_lut/cube_frame.h.
 */
#ifndef V71R7_CUBE_FRAME_H
#define V71R7_CUBE_FRAME_H

#include "cube.h"

enum {
    CUBE_FRAME_CACHE_WORDS = 1u << 20, /* 1,048,576 words = 4 MiB */
    CUBE_FRAME_CACHE_BYTES = CUBE_FRAME_CACHE_WORDS * 4u,
    CUBE_EXACT_WORDS = 1u << 24,
    CUBE_EXACT_BYTES = CUBE_EXACT_WORDS * 4u
};

/* A Cr step is 256 KiB, so similar colors regularly evict the same
 * cache sets. Permute the 16 cache lines within each Cb/Cr page and
 * mix Cr bits 4..7 into the page's low Cb bits. Both XORs are their
 * own inverse and keep all 16 neighbouring Ys in one line. This
 * private layout is shared by the idle builder and all 24-bit readers. */
static inline unsigned jpeg_cube_line_mask(unsigned cr)
{
    return (cr & 15u) << 4;
}

static inline unsigned jpeg_cube_exact_slot(unsigned cb, unsigned cr)
{
    return (cb ^ (cr >> 4)) & 255u;
}

static inline uint32_t jpeg_cube_exact_page(unsigned cb, unsigned cr)
{
    return ((uint32_t)(cr & 255u) << 16) |
           ((uint32_t)jpeg_cube_exact_slot(cb, cr) << 8);
}

static inline uint32_t jpeg_cube_exact_index(unsigned cb, unsigned cr, unsigned y)
{
    return jpeg_cube_exact_page(cb, cr) | (uint32_t)((y ^ jpeg_cube_line_mask(cr)) & 255u);
}

/* Fully expanded, read-only NV16 table.
 * Index = (Y ^ mask(Cr)) + 256*(Cb ^ (Cr >> 4)) + 65536*Cr.
 * The chroma of a pair is rounded exactly as in the tagged still cache. */
void jpeg_cube_exact_row(const uint32_t *table, const uint8_t *sy, const uint8_t *sc,
                         uint8_t *dy, uint8_t *dc, uint32_t width);
void jpeg_cube_exact_row_neon(const uint32_t *table, const uint8_t *sy, const uint8_t *sc,
                              uint8_t *dy, uint8_t *dc, uint32_t width);

/* A partial 24-bit table holds exact pixels (high byte zero) or
 * UINT32_MAX. Stripes may simultaneously discover the same pixel of the
 * pinned LUT. Reset whole 64-byte lines. Grade any even width, including
 * in place. */
void jpeg_cube_fill_lines_neon(uint32_t *first, uint32_t bytes, uint32_t value);
uint32_t jpeg_cube_sparse_row_scalar(const JpegCube *cube, uint32_t *table,
                                     const uint8_t *sy, const uint8_t *sc,
                                     uint8_t *dy, uint8_t *dc, uint32_t width);
uint32_t jpeg_cube_sparse_row_neon(const JpegCube *cube, uint32_t *table,
                                   const uint8_t *sy, const uint8_t *sc,
                                   uint8_t *dy, uint8_t *dc, uint32_t width);

/* Exact page-granular cache. A 65536-entry 32-bit directory maps the full
 * (Cb,Cr) pair to a 1 KiB page holding all 256 Y results. Pages are built in
 * eight 32-luma bands from jpeg_cube_sample(), so every published entry is
 * bit-exact (0 LSB). Ready slots are 0..page_count-1; BUILDING/OVERFLOW/
 * INVALID use the high values below. Metadata and pages are caller-supplied. */
enum {
    JPEG_CUBE_PAGE_WORDS = 256u,
    JPEG_CUBE_PAGE_DIR_ENTRIES = 65536u,
    JPEG_CUBE_PAGE_MAX = 32768u,            /* up to 32 MiB of pages */
    JPEG_CUBE_PAGE_BANDS = 8u,
    JPEG_CUBE_PAGE_FULL = 0xffu,
    JPEG_CUBE_PAGE_SLOT_MASK = 0x7fffu,
    JPEG_CUBE_PAGE_FULL_BIT = 0x8000u,
    JPEG_CUBE_PAGE_BUILDING = 0x80000000u,
    JPEG_CUBE_PAGE_OVERFLOW = 0xfffffffeu,
    JPEG_CUBE_PAGE_INVALID = 0xffffffffu
};

typedef struct {
    uint32_t page_calls;
    uint32_t bands_built;
    uint32_t slow_blocks;
    uint32_t overflows;
    uint32_t evicted;
    uint32_t prepare_calls;
    uint32_t prepare_missing;
    uint32_t free_used;
    uint32_t allocations;
    uint32_t row_cycles;
    uint32_t row_calls;
} JpegPageStats;

typedef struct {
    uint32_t *dir;          /* 65536 entries, 64-byte aligned */
    uint32_t *pages;        /* page_count * 1 KiB, 64-byte aligned */
    uint64_t *slot_meta;    /* page_count: ready(0..7)|building(8..15)|key(16..31)|used(32) */
    uint16_t *free_slots;   /* page_count LIFO stack filled during prepare */
    uint32_t *next_slot;    /* single-copy atomic bump cursor */
    uint32_t  page_count;   /* 1..JPEG_CUBE_PAGE_MAX */
    uint32_t  free_top;     /* single-copy atomic free-slot count */
    uint32_t  evict_cursor; /* rotating victim cursor, prepare-only */
    JpegPageStats stats;    /* per-shot demand counters, cached memory */
} JpegPageCache;

/* Compile-time selection for the runtime still backend. 0 keeps the 64 MiB
 * full table; 8 or 16 (or up to 32) selects the exact page-directory cache. */
#ifndef V71R7_LUT_PAGE_MIB
#define V71R7_LUT_PAGE_MIB 0
#endif
#if V71R7_LUT_PAGE_MIB > 0
#define V71R7_LUT_PAGE_COUNT (V71R7_LUT_PAGE_MIB * 1024u)
#define V71R7_LUT_PAGE_DIR_BYTES (JPEG_CUBE_PAGE_DIR_ENTRIES * 4u)
#define V71R7_LUT_PAGE_META_BYTES (V71R7_LUT_PAGE_COUNT * 10u)
#define V71R7_LUT_PAGE_PAGES_OFFSET \
    (V71R7_LUT_PAGE_DIR_BYTES + V71R7_LUT_PAGE_META_BYTES)
#define V71R7_LUT_PAGE_SLAB_BYTES \
    (V71R7_LUT_PAGE_PAGES_OFFSET + V71R7_LUT_PAGE_COUNT * 1024u)
#if V71R7_LUT_PAGE_MIB > 32
#error "V71R7_LUT_PAGE_MIB exceeds the 32 MiB page budget"
#endif
#endif
#if (V71R7_LUT_PAGE_MIB > 0) || defined(V71R7_HOST_TEST)
#define V71R7_LUT_PAGE_CODE 1
#else
#define V71R7_LUT_PAGE_CODE 0
#endif

/* Return the slot for (cb,cr), allocating one if needed, or -1 when another
 * worker owns the directory entry or no slot is available. Page bands are
 * populated separately by the row/step paths. */
int jpeg_cube_page_lookup(const JpegCube *cube, JpegPageCache *cache,
                          unsigned cb, unsigned cr, uint32_t *built);

/* Grade an NV16 row through the page cache. Missing entries are built on
 * demand; a full directory or a concurrent build falls back to exact scalar
 * sample and chroma rounding. Outputs are bit-exact with jpeg_cube_exact_row(). */
uint32_t jpeg_cube_page_row_scalar(const JpegCube *cube, JpegPageCache *cache,
                                   const uint8_t *sy, const uint8_t *sc,
                                   uint8_t *dy, uint8_t *dc, uint32_t width);
uint32_t jpeg_cube_page_row_neon(const JpegCube *cube, JpegPageCache *cache,
                                 const uint8_t *sy, const uint8_t *sc,
                                 uint8_t *dy, uint8_t *dc, uint32_t width);

/* Prepare a full cache between shots (no workers reading): sample the scene
 * chroma plane, protect hot resident pages, and move cold slots to the free
 * list so new colors do not become permanently uncacheable. */
void jpeg_cube_page_prepare(JpegPageCache *cache, const uint8_t *sc,
                            uint32_t width, uint32_t height, uint32_t stride);

/* Background builder: consider up to 64 chroma pairs in the same central-
 * first slice order as exact_slice_offset(). *cursor is in pages. Builds
 * complete pages while slots remain; returns pages completed. */
uint32_t jpeg_cube_page_step(const JpegCube *cube, JpegPageCache *cache, uint32_t *cursor);

/* Pre-warm cache entries in [first, end) for central chroma (96..159). */
void jpeg_cube_cache_warm(const JpegCube *cube, uint32_t *cache, uint32_t first, uint32_t end);

/* Grade one NV16 (4:2:2) row of even width using the 4 MiB tagged YCbCr cache.
 * Output planes may alias input planes (in-place) or be disjoint.
 * Scalar and NEON implementations are bit-exact (0-diff). */
void     jpeg_cube_cache_row(const JpegCube *cube, uint32_t *cache,
                             const uint8_t *sy, const uint8_t *sc,
                             uint8_t *dy, uint8_t *dc, uint32_t width);
uint32_t jpeg_cube_cache_row_scalar(const JpegCube *cube, uint32_t *cache,
                                    const uint8_t *sy, const uint8_t *sc,
                                    uint8_t *dy, uint8_t *dc, uint32_t width);
uint32_t jpeg_cube_cache_row_neon(const JpegCube *cube, uint32_t *cache,
                                  const uint8_t *sy, const uint8_t *sc,
                                  uint8_t *dy, uint8_t *dc, uint32_t width);

#endif /* V71R7_CUBE_FRAME_H */
