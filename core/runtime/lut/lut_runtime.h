/* SPDX-License-Identifier: GPL-3.0-only */
/* V71.7 Unified .cube LUT Runtime Context & Stage 0 Dispatcher.
 *
 * Strictly scalar (-mgeneral-regs-only), zero .data/.bss.
 * Mutable state lives in heap-allocated LutCoreCtx (HEAP_ALLOC 0x40D2C408)
 * anchored at v71r7_anchor()->lut_core_ctx.
 */
#ifndef V71R7_LUT_RUNTIME_H
#define V71R7_LUT_RUNTIME_H

#include <stddef.h>
#include <stdint.h>
#include "v71r7_lut_abi.h"
#include "cube.h"
#include "smp.h"

/* Query active LUT relative path (returns 1 if active) */
int v71r7_lut_get_active_path(char path_out[FX_Z8_LUT_PATH_BYTES]);

/* Pin one LUT for the whole shot. An incomplete table also holds the cube
 * read lock for demand filling. Release before changing the active LUT
 * on this thread. A failed acquisition leaves the tagged cache available. */
struct V71r7StillTable;
const struct V71r7StillTable *v71r7_lut_still_acquire(uint32_t generation);
void v71r7_lut_still_release(const struct V71r7StillTable *table);
/* Optional page-cache prepare before dispatch (no workers reading yet). The
 * chroma plane is sampled to protect hot pages and free cold ones. */
void v71r7_lut_still_prepare(const struct V71r7StillTable *table,
                             const uint8_t *sc, uint32_t width,
                             uint32_t height, uint32_t stride);
/* completed is a private, aligned counter in the shot arena. It must stay
 * allocated if an overdue stripe makes the shot enter quarantine. */
int v71r7_lut_still_inplace(const struct V71r7StillTable *table, uint8_t *y, uint8_t *uv,
                            uint32_t width, uint32_t height, uint32_t ys, uint32_t uvs,
                            uint32_t *completed);

/* Private CPU2 Quick Review image only. Uses the full warm 3D table.
 * Synchronous, never borrows a still worker or leaves an outstanding stripe. */
int v71r7_lut_review_nv16(uint32_t gen, uint8_t *y, uint8_t *uv,
                          uint32_t width, uint32_t height, uint32_t pitch);
/* Exact-table fast path, else a private 4 MiB tagged cache. This keeps Auto
 * Image Review independent of a full-resolution shot pinning the exact table. */
int v71r7_lut_review_nv16_cached(uint32_t gen, uint8_t *y, uint8_t *uv,
                                 uint32_t width, uint32_t height, uint32_t pitch,
                                 uint32_t *cache, uint32_t *cache_gen);

/* Large .cube (grid 34..256) in-camera pipeline. The streaming parser stores
 * a compact table in the exact-table slab; the worker writes the canonical
 * 64 MiB table to a card cache and copies it back before committing. */
int      v71r7_lut_stream_is_large(void *stream_handle);
/* The table being loaded, held until the drop; 0 once the pool took it back. */
uint8_t *v71r7_lut_stream_slab_hold(void *stream_handle);
void     v71r7_lut_stream_slab_drop(void *stream_handle);
/* 1 once after the pool took the table of a large LUT back: the LUT is off until it is loaded again. */
int      v71r7_lut_take_table_loss(void);
uint32_t v71r7_lut_stream_large_pages(void *stream_handle);
uint32_t v71r7_lut_stream_grid(void *stream_handle);
void    *v71r7_lut_stream_begin_pass(uint32_t generation, uint32_t pass,
                                     FxZ8LutProgress *prog_out);
int      v71r7_lut_stream_needs_second_pass(void *stream_handle);
uint32_t v71r7_lut_stream_large_generate(void *stream_handle, uint32_t first_page,
                                         uint32_t page_count, uint32_t *out);
uint32_t v71r7_lut_stream_large_merge(void *stream_handle, uint32_t first_page,
                                      uint32_t page_count, uint32_t *pages);
int      v71r7_lut_stream_finish_large(void *stream_handle, FxZ8LutProgress *prog_out);
int      v71r7_lut_stream_commit_large(void *stream_handle, const char *path,
                                       uint32_t generation, FxZ8LutProgress *prog_out);
void    *v71r7_lut_cache_begin(uint32_t grid, uint32_t generation,
                               FxZ8LutProgress *prog_out);

/* A successful begin pins the native rows until end, including on SMP helpers.
 * The reader is copied into the persistent stripe job. Its context and cancel
 * word and completed-row counter must stay live through quarantine.
 * end releases the pin even for interrupted stripes. A nonzero byte
 * count requests cache publication of two complete private spans. */
typedef struct V71r7Nv16Reader {
    void *context;
    uint64_t shot_generation;
    const uint32_t *cancel;
    uint32_t *completed;
    int (*begin)(const struct V71r7Nv16Reader *, uint32_t, uint32_t,
                 const uint8_t **, const uint8_t **);
    int (*end)(void *, uint8_t *, uint8_t *, uint32_t);
    uint32_t stride; /* Equal Y and UV pitch, including any row padding. */
    uint16_t plane;
    uint8_t auxiliary;
    /* 0 = keep dirty; 1 = clean+published rows; 2 = clean rows only */
    uint8_t publish;
} V71r7Nv16Reader;

/* Full-width native NV16 -> private JPEG input using the active pinned 3D
 * LUT or 4 MiB cache. Returns 1 for tagged cache, 3 for the complete exact
 * table, 5 for demand-filled exact samples, 0 if ineligible, -1 if cancelled,
 * -2 if a helper is late. */
int v71r7_lut_grade_native_nv16(const V71r7Nv16Reader *reader, uint32_t generation,
                               uint8_t *y, uint8_t *uv, uint32_t width, uint32_t height,
                               uint32_t *cache, uint32_t *cache_gen,
                               const struct V71r7StillTable *table);

/* Out-of-place Still NV16 apply on ARM SMP: exact 3D tables/cache.
 * Returns 1 on success, 0 inactive/error, -1 cancelled, -2 if a helper is
 * late. */
int v71r7_lut_apply_still_nv16_oop(const uint8_t *src_y, const uint8_t *src_uv,
                                   uint64_t src_y_dma, uint64_t src_uv_dma,
                                   uint8_t *dst_y, uint8_t *dst_uv,
                                   uint64_t dst_y_dma, uint64_t dst_uv_dma,
                                   uint32_t width, uint32_t height,
                                   uint32_t y_stride, uint32_t uv_stride,
                                   uint32_t *cache_words_4mib, uint32_t *cache_gen_inout);

/* Read last execution path telemetry for testing & diagnostics */
typedef struct {
    uint32_t prepare_ok_cnt;
    uint32_t prepare_fail_cnt;
    uint32_t nv16_neon_calls;
    uint32_t nv16_scalar_calls;
    uint32_t nv16_xm6_calls;
    uint32_t nv12_neon_calls;
    uint32_t nv12_scalar_calls;
    uint32_t cache_clears;
} V71r7LutRuntimeStats;

void v71r7_lut_runtime_get_stats(V71r7LutRuntimeStats *out);

#ifdef V71R7_HOST_TEST
int v71r7_lut_host_exact_slab_live(void);
/* Cleanly stops SMP threads and frees LutCoreCtx + active JpegCube for ASan/LSan tests */
void v71r7_lut_runtime_shutdown_for_test(void);
#endif

#endif /* V71R7_LUT_RUNTIME_H */
