/* SPDX-License-Identifier: GPL-3.0-only */
/* V71.7 Unified .cube LUT Runtime Context & Stage 0 Dispatcher.
 *
 * Strictly scalar (-mgeneral-regs-only), zero FP, zero SIMD, zero .data/.bss!
 * Allocates LutCoreCtx lazily via HEAP_ALLOC (0x40D2C408) and anchors it in
 * v71r7_anchor()->lut_core_ctx (DRAM 0xA11640000).
 * Delegates NEON row/frame grading strictly to cube_frame_neon.c & layer0_color_neon.c
 * gated by v71r7_neon_sentinel_is_allowed().
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "lut_runtime.h"
#include "cube_frame.h"
#include "layer0_color.h"
#include "neon_sentinel.h"
#include "z8_native_photo_platform.h"

#ifdef V71R7_HOST_TEST
#include <stdlib.h>
#endif

#if defined(__aarch64__) && defined(__ELF__) && !defined(V71R7_HOST_TEST)
#define LUT_GRAIN_API_SECTION \
    __attribute__((section(".filmsim.lut_grain_api"), noinline))
#else
#define LUT_GRAIN_API_SECTION __attribute__((noinline))
#endif

#define LUT_FN(addr, type)   ((type)(uintptr_t)(addr))
#define Z8_ADDR_HEAP_ALLOC   UINT64_C(0x40D2C408)
#define Z8_ADDR_HEAP_FREE    UINT64_C(0x40D2C448)
#define Z8_ADDR_DLY_TSK      UINT64_C(0x40187B00)

#define LUT_CTX_MAGIC        UINT32_C(0x4C555437) /* "LUT7" */
#define LUT_LARGE_MAGIC      UINT32_C(0x4C47384C) /* "LG8L" */
#define LUT_RW_WRITER_BIT    UINT32_C(0x80000000)
#define LUT_RETIRED_CUBE_CAP 8u

#if defined(__aarch64__) && defined(__ELF__) && !defined(V71R7_HOST_TEST)
#define LUT_LARGE_A __attribute__((section(".reserve_slot_a.lut_large"), noinline, minsize))
#define LUT_LARGE_B __attribute__((section(".reserve_slot_b.lut_large"), noinline, minsize))
#else
#define LUT_LARGE_A
#define LUT_LARGE_B
#endif

/* Weak hook overridden strongly by layer0_provider.c in Bank 1 link:
 * clears Layer 0's cache_ready_gen and drains cache_readers BEFORE ctx->generation changes. */
__attribute__((weak)) void v71r7_layer0_cache_invalidate_before_swap(void) {}

/* The expanded table belongs to one load, even if the caller
 * reuses a generation number. Only its owner can release or replace the slab.
 * One owner covers all parallel stripes, including any quarantined helpers. */
typedef struct V71r7StillTable {
    struct z8_nfsp_allocation slab;
    uint64_t load;
    uint32_t busy;
    union {
        uint32_t retry;   /* No allocation yet, remaining backoff ticks. */
        uint32_t tagged;  /* After allocation, page-cache build cursor. */
    };
    uint32_t sparse;      /* Unbuilt slices may contain CPU-dirty samples. */
    uint32_t filled;      /* Sentinel-filled prefix of the slab, in bytes. */
#if V71R7_LUT_PAGE_MIB > 0
    JpegPageCache page;   /* Runtime page-cache view when configured. */
#endif
} ExactTable;

typedef struct {
    uint32_t magic;
    uint32_t ready;
    uintptr_t owner;
    uint32_t grid;
    uint32_t retry;
    uint32_t lost;             /* The pool took the table back; the worker loads the LUT again. */
} LutLargeCtx;

typedef struct {
    uint32_t magic;
    uint32_t rw_lock;          /* bit31=writer, bits0..30=readers */
    uint32_t active;
    uint32_t generation;
    void    *large;            /* Heap LutLargeCtx; preserves frozen field offsets */
    JpegCube *active_cube;     /* Lazily allocated on heap only while LUT active */
    JpegCube *retired_cubes[LUT_RETIRED_CUBE_CAP]; /* Deferred free while SMP helper quarantined */
    uint8_t  reserved1[1540];  /* Preserve frozen curve-slot offsets */
    char     active_path[FX_Z8_LUT_PATH_BYTES];
    uint8_t  reserved2[12];    /* Preserve frozen bridge-slot offsets */
    V71r7LutRuntimeStats  stats;
    V71r7SmpPool          smp;
    uint64_t              load;
    ExactTable            exact;
} LutCoreCtx;

#ifndef V71R7_HOST_TEST
_Static_assert(offsetof(LutCoreCtx, load) == 2816u, "Preserve legacy LUT core and SMP offsets");
#if V71R7_LUT_PAGE_MIB > 0
_Static_assert(sizeof(LutCoreCtx) == 3008u, "EL1 LUT context size");
#else
_Static_assert(sizeof(LutCoreCtx) == 2880u, "EL1 LUT context size");
#endif
#endif

static void *lut_heap_alloc(uint32_t bytes)
{
#ifdef V71R7_HOST_TEST
    return calloc(1u, bytes ? bytes : 16u);
#else
    void *p = LUT_FN(Z8_ADDR_HEAP_ALLOC, void *(*)(uint32_t, uint32_t))(bytes, 0u);
    if (p) {
        memset(p, 0, bytes);
    }
    return p;
#endif
}

static void lut_heap_free(void *ptr)
{
    if (!ptr) {
        return;
    }
#ifdef V71R7_HOST_TEST
    free(ptr);
#else
    LUT_FN(Z8_ADDR_HEAP_FREE, void (*)(void *))(ptr);
#endif
}

static JpegCube *lut_cube_alloc(void)
{
    uint8_t *raw = (uint8_t *)lut_heap_alloc((uint32_t)(sizeof(JpegCube) + 64u));
    if (!raw) {
        return 0;
    }
    uintptr_t aligned = ((uintptr_t)raw + 63u) & ~(uintptr_t)63u;
    JpegCube *cube = (JpegCube *)(void *)aligned;
    cube->alloc_base = raw;
    return cube;
}

static void lut_cube_free(JpegCube *cube)
{
    if (cube) {
        lut_heap_free(cube->alloc_base ? cube->alloc_base : (void *)cube);
    }
}

static void lut_yield(void)
{
#ifdef V71R7_HOST_TEST
    /* Lightweight spin yield */
    __asm__ volatile("" ::: "memory");
#else
    (void)LUT_FN(Z8_ADDR_DLY_TSK, int32_t (*)(uint32_t))(1u);
#endif
}

#ifndef V71R7_HOST_TEST
__attribute__((minsize, noinline)) void v71r7_anchor_init_once(void)
{
    V71r7DramAnchor *a = v71r7_anchor();
    for (unsigned spin = 0u; spin < 4096u; ++spin) {
        uint32_t m = __atomic_load_n(&a->magic, __ATOMIC_ACQUIRE);
        if (m == V71R7_ANCHOR_MAGIC) {
            return;
        }
        if (m == V71R7_ANCHOR_INIT_MAGIC) {
#ifdef __aarch64__
            __asm__ volatile("yield" ::: "memory");
#endif
            continue;
        }
        uint32_t exp = m;
        if (__atomic_compare_exchange_n(&a->magic, &exp, V71R7_ANCHOR_INIT_MAGIC, 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            volatile uint32_t *w = (volatile uint32_t *)a;
            for (unsigned i = 1u; i < sizeof(*a) / 4u; ++i) {
                w[i] = 0u;
            }
            if (m != 0u) {
                __atomic_store_n(&v71r7_io_gate()->state, 0u, __ATOMIC_RELEASE);
            }
            __atomic_store_n(&a->magic, V71R7_ANCHOR_MAGIC, __ATOMIC_RELEASE);
            return;
        }
    }
}
#endif

static LutCoreCtx *lut_ctx_get(void)
{
    V71r7DramAnchor *anchor = v71r7_anchor();
    void *ptr = __atomic_load_n(&anchor->lut_core_ctx, __ATOMIC_ACQUIRE);
    if (ptr) {
        LutCoreCtx *ctx = (LutCoreCtx *)ptr;
        if (ctx->magic == LUT_CTX_MAGIC) {
            return ctx;
        }
    }
    return 0;
}

static LutCoreCtx *lut_ctx_ensure(void)
{
    LutCoreCtx *ctx = lut_ctx_get();
    if (ctx) {
        return ctx;
    }
    LutCoreCtx *fresh = (LutCoreCtx *)lut_heap_alloc((uint32_t)sizeof(LutCoreCtx));
    if (!fresh) {
        return 0;
    }
    fresh->magic = LUT_CTX_MAGIC;

    v71r7_anchor_init_once();
    V71r7DramAnchor *anchor = v71r7_anchor();
    void *expected = 0;
    if (!__atomic_compare_exchange_n(&anchor->lut_core_ctx, &expected, (void *)fresh,
                                     0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        lut_heap_free(fresh);
        return (LutCoreCtx *)expected;
    }
    return fresh;
}

static LutLargeCtx *lut_large_get(LutCoreCtx *ctx)
{
    if (!ctx) {
        return 0;
    }
    LutLargeCtx *lg = (LutLargeCtx *)__atomic_load_n(&ctx->large, __ATOMIC_ACQUIRE);
    return (lg && lg->magic == LUT_LARGE_MAGIC) ? lg : 0;
}

static LutLargeCtx *lut_large_ensure(LutCoreCtx *ctx)
{
    LutLargeCtx *lg = lut_large_get(ctx);
    if (lg || !ctx) {
        return lg;
    }
    LutLargeCtx *fresh = (LutLargeCtx *)lut_heap_alloc((uint32_t)sizeof(LutLargeCtx));
    if (!fresh) {
        return 0;
    }
    fresh->magic = LUT_LARGE_MAGIC;
    void *expected = 0;
    if (!__atomic_compare_exchange_n(&ctx->large, &expected, (void *)fresh,
                                     0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        lut_heap_free(fresh);
        return (LutLargeCtx *)expected;
    }
    return fresh;
}

static int lut_large_busy(LutCoreCtx *ctx)
{
    LutLargeCtx *lg = lut_large_get(ctx);
    return lg && __atomic_load_n(&lg->owner, __ATOMIC_ACQUIRE) != 0u;
}

static int lut_large_ready(LutCoreCtx *ctx)
{
    LutLargeCtx *lg = lut_large_get(ctx);
    return lg && __atomic_load_n(&lg->ready, __ATOMIC_ACQUIRE) != 0u;
}

static void *lut_large_owner(LutCoreCtx *ctx)
{
    LutLargeCtx *lg = lut_large_get(ctx);
    return lg ? (void *)__atomic_load_n(&lg->owner, __ATOMIC_ACQUIRE) : 0;
}

static LUT_LARGE_A uint8_t *lut_large_slab_acquire(LutCoreCtx *ctx, void *owner);
static void lut_large_abort_owner(LutCoreCtx *ctx, void *owner);
static int lut_large_commit_slab(LutCoreCtx *ctx, void *owner, const char *path,
                                 uint32_t generation, uint32_t *final_gen_out);

/* Exposed to smp.c (avoids any global state in smp.c!) */
V71r7SmpPool *v71r7_lut_core_smp_pool(void)
{
    LutCoreCtx *ctx = lut_ctx_ensure();
    return ctx ? &ctx->smp : 0;
}

/* Non-allocating peek so dormant status/stats/stop queries NEVER allocate LutCoreCtx! */
V71r7SmpPool *v71r7_lut_core_smp_pool_peek(void)
{
    LutCoreCtx *ctx = lut_ctx_get();
    return ctx ? &ctx->smp : 0;
}

static void lut_drain_retired_cubes(LutCoreCtx *ctx, int force)
{
    if (!ctx) {
        return;
    }
    if (!force && !v71r7_smp_quarantine_drained()) {
        return;
    }
    for (unsigned i = 0u; i < LUT_RETIRED_CUBE_CAP; ++i) {
        JpegCube *old = __atomic_exchange_n(&ctx->retired_cubes[i], (JpegCube *)0, __ATOMIC_ACQ_REL);
        if (old) {
            lut_cube_free(old);
        }
    }
}

static void lut_retire_cube(LutCoreCtx *ctx, JpegCube *old_cube)
{
    lut_drain_retired_cubes(ctx, 0);
    if (!old_cube) {
        return;
    }
    if (v71r7_smp_quarantine_drained()) {
        lut_cube_free(old_cube);
        return;
    }
    /* An SMP helper was quarantined and has not yet finished its in-flight stripe:
     * defer freeing old_cube until v71r7_smp_quarantine_drained() confirms zero readers! */
    if (ctx) {
        for (unsigned i = 0u; i < LUT_RETIRED_CUBE_CAP; ++i) {
            JpegCube *empty = 0;
            if (__atomic_compare_exchange_n(&ctx->retired_cubes[i], &empty, old_cube,
                                            0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
                return;
            }
        }
    }
    /* Table full: intentionally retain rather than UAF a live helper. */
}

/* ---- Atomic Reader-Writer Lock for Active JpegCube ---- */

static __attribute__((noinline, minsize)) int rw_read_lock(LutCoreCtx *ctx)
{
    for (unsigned i = 0u; i < 200u; ++i) {
        uint32_t v = __atomic_load_n(&ctx->rw_lock, __ATOMIC_ACQUIRE);
        if ((v & LUT_RW_WRITER_BIT) != 0u || (v & ~LUT_RW_WRITER_BIT) >= 0x7ffffff0u) {
            lut_yield();
            continue;
        }
        if (__atomic_compare_exchange_n(&ctx->rw_lock, &v, v + 1u,
                                        1, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            return 1;
        }
    }
    return 0;
}

static void rw_read_unlock(LutCoreCtx *ctx)
{
    __atomic_fetch_sub(&ctx->rw_lock, 1u, __ATOMIC_RELEASE);
}

static __attribute__((noinline, minsize)) void rw_write_lock(LutCoreCtx *ctx)
{
    for (;;) {
        uint32_t expected = 0u;
        if (__atomic_compare_exchange_n(&ctx->rw_lock, &expected, LUT_RW_WRITER_BIT,
                                        1, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            return;
        }
        lut_yield();
    }
}

static void rw_write_unlock(LutCoreCtx *ctx)
{
    __atomic_store_n(&ctx->rw_lock, 0u, __ATOMIC_RELEASE);
}

/* ---- .cube Buffer Parsing & Preparation ---- */

static void prog_update(FxZ8LutProgress *p, uint32_t gen, uint32_t phase,
                        uint32_t result, uint32_t bytes, uint32_t done, uint32_t total)
{
    if (!p) {
        return;
    }
    p->version    = FX_Z8_LUT_PROGRESS_VERSION;
    p->generation = gen;
    p->phase      = phase;
    p->result     = result;
    p->file_bytes = bytes;
    p->work_done  = done;
    p->work_total = total;
    p->cache_hit  = 0u;
}

enum {
    LUT_STREAM_SMALL = 0u,
    LUT_STREAM_LARGE = 1u,
    LUT_STREAM_CACHE = 2u,
    LUT_STREAM_MAX_BYTES = 1024u * 1024u * 1024u
};

typedef struct {
    JpegCube         *cube;
    JpegCubeCompact   compact;
    char              line[CUBE_LINE];
    uint32_t          line_len;
    uint32_t          total_bytes;
    uint32_t          generation;
    uint32_t          grid;
    uint8_t          *pending;
    uint32_t          pending_len;
    uint8_t          *slab;
    uint8_t           bom_seen;
    uint8_t           bom_buf[3];
    uint8_t           bom_len;
    uint8_t           failed;
    uint8_t           large;
    uint8_t           need_slab;
    uint8_t           finished;
    uint8_t           pass;
    uint8_t           windowed;
    uint8_t           held;
    uint32_t          split_slices;
} LutCubeStream;

/* The table of a large LUT is pool memory that Playback and power off take back at any time.
 * A load touches it only while it holds the claim, and fails once the table is no longer its own. */
static LUT_LARGE_A int lut_stream_hold(LutCubeStream *st, LutCoreCtx *ctx)
{
    for (unsigned i = 0u; i < 200u && lut_large_owner(ctx) == (void *)st; ++i) {
        uint32_t idle = 0u;
        if (__atomic_compare_exchange_n(&ctx->exact.busy, &idle, 1u, 0,
                                        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            if (lut_large_owner(ctx) == (void *)st) {
                st->held = 1u;
                return 1;
            }
            __atomic_store_n(&ctx->exact.busy, 0u, __ATOMIC_RELEASE);
            break;
        }
        lut_yield();
    }
    st->failed = 1u;
    return 0;
}

static LUT_LARGE_A void lut_stream_drop(LutCubeStream *st, LutCoreCtx *ctx)
{
    if (st->held) {
        st->held = 0u;
        __atomic_store_n(&ctx->exact.busy, 0u, __ATOMIC_RELEASE);
    }
}

static LUT_LARGE_A int lut_compact_domain_default(const int32_t low[3],
                                                  const int32_t high[3])
{
    for (unsigned c = 0u; c < 3u; ++c) {
        if (low[c] != 0 || high[c] != 1000000) {
            return 0;
        }
    }
    return 1;
}

static LUT_LARGE_A int lut_stream_setup_compact(LutCubeStream *st, uint32_t node_bytes,
                                                int want_windowed, uint32_t flags,
                                                const int32_t low[3], const int32_t high[3])
{
    uint32_t n = st->grid;
    uint32_t total = n * n * n;
    uint32_t window_begin = 0u, window_end = total;
    uint32_t split_slices = 0u;
    int windowed = want_windowed;
    if (windowed) {
        if (node_bytes != 2u) {
            return 0;
        }
        uint32_t slice = n * n;
        uint32_t cap_nodes = CUBE_EXACT_BYTES / 6u;
        split_slices = cap_nodes / slice;
        if (split_slices >= n) {
            windowed = 0;
        } else {
            if (split_slices < 2u) {
                return 0;
            }
            if (st->pass == 2u) {
                window_begin = (split_slices - 1u) * slice;
                window_end = total;
            } else {
                window_begin = 0u;
                window_end = split_slices * slice;
            }
        }
    }
    uint64_t stored_nodes = (uint64_t)(window_end - window_begin);
    if (stored_nodes * 3u * node_bytes > CUBE_EXACT_BYTES) {
        return 0;
    }
    jpeg_cube_compact_init(&st->compact, n, st->slab, node_bytes);
    jpeg_cube_compact_set_window(&st->compact, window_begin, window_end);
    st->compact.flags |= flags;
    for (unsigned c = 0u; c < 3u; ++c) {
        st->compact.low[c] = low[c];
        st->compact.high[c] = high[c];
    }
    st->windowed = windowed ? 1u : 0u;
    st->split_slices = split_slices;
    return 1;
}

static LUT_LARGE_A int lut_stream_attach_large(LutCubeStream *st, LutCoreCtx *ctx)
{
    if (st->large != LUT_STREAM_LARGE || !st->need_slab) {
        return 1;
    }
#if V71R7_LUT_PAGE_MIB > 0
    (void)ctx;
    st->failed = 1u;
    return -1;
#endif
    uint32_t keep_flags = st->cube ? (st->cube->flags & 63u) : 0u;
    int32_t low[3], high[3];
    for (unsigned c = 0u; c < 3u; ++c) {
        low[c] = st->cube ? st->cube->low[c] : 0;
        high[c] = st->cube ? st->cube->high[c] : 1000000;
    }
    uint32_t node_bytes = 2u;
    int windowed = 0;
    if (st->grid > CUBE_COMPACT_16BIT_MAX_GRID) {
        if (st->grid == 256u && lut_compact_domain_default(low, high)) {
            node_bytes = 1u;
        } else {
            node_bytes = 2u;
            windowed = 1;
        }
    }
    uint8_t *slab = lut_large_slab_acquire(ctx, st);
    if (!slab) {
        return 0;
    }
    st->slab = slab;
    if (!lut_stream_hold(st, ctx) ||
        !lut_stream_setup_compact(st, node_bytes, windowed, keep_flags, low, high)) {
        lut_stream_drop(st, ctx);
        lut_large_abort_owner(ctx, st);
        st->slab = 0;
        st->failed = 1u;
        return -1;
    }
    if (st->cube) {
        lut_cube_free(st->cube);
        st->cube = 0;
    }
    st->need_slab = 0u;
    return 1;
}

static LUT_LARGE_A int lut_stream_push_byte(LutCubeStream *st, uint8_t ch)
{
    if (ch == 0u) {
        st->failed = 1u;
        return 0;
    }
    if (ch != '\n') {
        if (st->line_len >= CUBE_LINE - 1u) {
            st->failed = 1u;
            return 0;
        }
        st->line[st->line_len++] = (char)ch;
        return 1;
    }
    st->line[st->line_len] = '\0';
    if (!st->large) {
        uint32_t grid = 0u;
        int probe = jpeg_cube_probe_grid(st->line, &grid);
        if (probe < 0) {
            st->failed = 1u;
            return 0;
        }
        if (probe > 0 && grid > CUBE_MAX_GRID) {
            if (!st->cube || st->cube->count) {
                st->failed = 1u;
                return 0;
            }
            st->large = LUT_STREAM_LARGE;
            st->grid = grid;
            st->need_slab = 1u;
            st->line_len = 0u;
            return 2;
        }
        if (!jpeg_cube_line(st->cube, st->line)) {
            st->failed = 1u;
            return 0;
        }
    } else {
        if (st->need_slab) {
            return 2;
        }
        if (!jpeg_cube_compact_line(&st->compact, st->line)) {
            st->failed = 1u;
            return 0;
        }
        if (st->grid > CUBE_COMPACT_16BIT_MAX_GRID &&
            st->compact.node_bytes == 1u && st->compact.count == 0u &&
            !lut_compact_domain_default(st->compact.low, st->compact.high)) {
            uint32_t flags = st->compact.flags;
            int32_t low[3], high[3];
            for (unsigned c = 0u; c < 3u; ++c) {
                low[c] = st->compact.low[c];
                high[c] = st->compact.high[c];
            }
            if (!lut_stream_setup_compact(st, 2u, 1, flags, low, high)) {
                st->failed = 1u;
                return 0;
            }
        }
    }
    st->line_len = 0u;
    return 1;
}

static LUT_LARGE_A int lut_stream_consume(LutCubeStream *st, LutCoreCtx *ctx,
                                          const uint8_t *buf, uint32_t bytes, uint32_t *used)
{
    uint32_t i = 0u;
    while (i < bytes) {
        if (st->large == LUT_STREAM_LARGE && st->need_slab) {
            int attached = lut_stream_attach_large(st, ctx);
            if (attached < 0) {
                *used = i;
                return 0;
            }
            if (attached == 0) {
                *used = i;
                return 2;
            }
        }
        uint8_t ch = buf[i++];
        if (!st->bom_seen) {
            st->bom_buf[st->bom_len++] = ch;
            int could_be_bom =
                (st->bom_len == 1u && st->bom_buf[0] == 0xEFu) ||
                (st->bom_len == 2u && st->bom_buf[0] == 0xEFu && st->bom_buf[1] == 0xBBu);
            if (could_be_bom) {
                continue;
            }
            st->bom_seen = 1u;
            if (st->bom_len == 3u &&
                st->bom_buf[0] == 0xEFu && st->bom_buf[1] == 0xBBu && st->bom_buf[2] == 0xBFu) {
                st->bom_len = 0u;
                continue;
            }
            uint8_t pending_bom[3];
            uint8_t count = st->bom_len;
            memcpy(pending_bom, st->bom_buf, count);
            st->bom_len = 0u;
            for (uint8_t k = 0u; k < count; ++k) {
                if (!lut_stream_push_byte(st, pending_bom[k])) {
                    *used = i;
                    return 0;
                }
            }
        } else {
            int pushed = lut_stream_push_byte(st, ch);
            if (!pushed) {
                *used = i;
                return 0;
            }
        }
    }
    *used = bytes;
    return 1;
}

static void *lut_stream_alloc(uint32_t generation, uint32_t pass,
                              FxZ8LutProgress *prog_out)
{
    LutCoreCtx *ctx = lut_ctx_ensure();
    if (!ctx) {
        prog_update(prog_out, generation, FX_Z8_LUT_ERROR, 2u, 0u, 0u, 0u);
        return 0;
    }
    LutCubeStream *st = (LutCubeStream *)lut_heap_alloc((uint32_t)sizeof(LutCubeStream));
    if (!st) {
        __atomic_fetch_add(&ctx->stats.prepare_fail_cnt, 1u, __ATOMIC_RELAXED);
        prog_update(prog_out, generation, FX_Z8_LUT_ERROR, 3u, 0u, 0u, 0u);
        return 0;
    }
    JpegCube *tmp = lut_cube_alloc();
    if (!tmp) {
        lut_heap_free(st);
        __atomic_fetch_add(&ctx->stats.prepare_fail_cnt, 1u, __ATOMIC_RELAXED);
        prog_update(prog_out, generation, FX_Z8_LUT_ERROR, 3u, 0u, 0u, 0u);
        return 0;
    }
    memset(st, 0, sizeof(*st));
    st->cube = tmp;
    st->generation = generation;
    st->pass = (uint8_t)(pass == 2u ? 2u : 1u);
    jpeg_cube_init(tmp);
    prog_update(prog_out, generation, FX_Z8_LUT_PREPARING, 0u, 0u, 0u, 0u);
    return st;
}

void *v71r7_lut_stream_begin(uint32_t generation, FxZ8LutProgress *prog_out)
{
    return lut_stream_alloc(generation, 1u, prog_out);
}

LUT_LARGE_A void *v71r7_lut_stream_begin_pass(uint32_t generation, uint32_t pass,
                                              FxZ8LutProgress *prog_out)
{
    if (pass != 1u && pass != 2u) {
        prog_update(prog_out, generation, FX_Z8_LUT_ERROR, 1u, 0u, 0u, 0u);
        return 0;
    }
    return lut_stream_alloc(generation, pass, prog_out);
}

static LUT_LARGE_A int lut_stream_feed(LutCubeStream *st, LutCoreCtx *ctx, const uint8_t *chunk,
                                       uint32_t bytes, FxZ8LutProgress *prog_out)
{
    if (st->large == LUT_STREAM_CACHE) {
        return 0;
    }
    if (bytes) {
        if (st->pending_len) {
            return 0;
        }
        if (bytes > LUT_STREAM_MAX_BYTES - st->total_bytes) {
            st->failed = 1u;
            prog_update(prog_out, st->generation, FX_Z8_LUT_ERROR, 1u,
                        st->total_bytes, st->total_bytes, st->total_bytes);
            return 0;
        }
        uint32_t used = 0u;
        int rc = lut_stream_consume(st, ctx, chunk, bytes, &used);
        if (rc == 0) {
            prog_update(prog_out, st->generation, FX_Z8_LUT_ERROR, 4u,
                        st->total_bytes + used, st->total_bytes + used,
                        st->total_bytes + bytes);
            return 0;
        }
        if (rc == 2) {
            uint32_t remain = bytes - used;
            if (remain) {
                st->pending = (uint8_t *)lut_heap_alloc(remain);
                if (!st->pending) {
                    st->failed = 1u;
                    return 0;
                }
                memcpy(st->pending, chunk + used, remain);
                st->pending_len = remain;
            }
            st->total_bytes += bytes;
            prog_update(prog_out, st->generation, FX_Z8_LUT_PREPARING, 0u,
                        st->total_bytes, st->total_bytes, st->total_bytes);
            return 2;
        }
        st->total_bytes += bytes;
        prog_update(prog_out, st->generation, FX_Z8_LUT_PREPARING, 0u,
                    st->total_bytes, st->total_bytes, st->total_bytes);
        return 1;
    }
    if (chunk) {
        return 0;
    }
    if (st->pending_len) {
        uint32_t used = 0u;
        int rc = lut_stream_consume(st, ctx, st->pending, st->pending_len, &used);
        if (rc == 2) {
            return 2;
        }
        if (rc == 0) {
            prog_update(prog_out, st->generation, FX_Z8_LUT_ERROR, 4u,
                        st->total_bytes, st->total_bytes, st->total_bytes);
            return 0;
        }
        st->pending_len = 0u;
        lut_heap_free(st->pending);
        st->pending = 0;
        prog_update(prog_out, st->generation, FX_Z8_LUT_PREPARING, 0u,
                    st->total_bytes, st->total_bytes, st->total_bytes);
        return 1;
    }
    return 1;
}

LUT_LARGE_A int v71r7_lut_stream_feed(void *stream_handle, const uint8_t *chunk,
                                      uint32_t bytes, FxZ8LutProgress *prog_out)
{
    LutCubeStream *st = (LutCubeStream *)stream_handle;
    LutCoreCtx *ctx = lut_ctx_get();
    if (!st || !ctx || (!chunk && bytes > 0u) || st->failed ||
        (st->slab && !lut_stream_hold(st, ctx))) {
        return 0;
    }
    int rc = lut_stream_feed(st, ctx, chunk, bytes, prog_out);
    lut_stream_drop(st, ctx);
    return rc;
}

LUT_LARGE_A int v71r7_lut_stream_is_large(void *stream_handle)
{
    LutCubeStream *st = (LutCubeStream *)stream_handle;
    return st && (st->large == LUT_STREAM_LARGE || st->large == LUT_STREAM_CACHE);
}

LUT_LARGE_A uint8_t *v71r7_lut_stream_slab_hold(void *stream_handle)
{
    LutCubeStream *st = (LutCubeStream *)stream_handle;
    LutCoreCtx *ctx = lut_ctx_get();
    return st && ctx && st->slab && lut_stream_hold(st, ctx) ? st->slab : 0;
}

LUT_LARGE_A void v71r7_lut_stream_slab_drop(void *stream_handle)
{
    LutCoreCtx *ctx = lut_ctx_get();
    if (stream_handle && ctx) {
        lut_stream_drop((LutCubeStream *)stream_handle, ctx);
    }
}

LUT_LARGE_A uint32_t v71r7_lut_stream_large_pages(void *stream_handle)
{
    LutCubeStream *st = (LutCubeStream *)stream_handle;
    return (st && st->large == LUT_STREAM_LARGE) ? (CUBE_EXACT_BYTES / 1024u) : 0u;
}

LUT_LARGE_A uint32_t v71r7_lut_stream_grid(void *stream_handle)
{
    LutCubeStream *st = (LutCubeStream *)stream_handle;
    return st ? st->grid : 0u;
}

static LUT_LARGE_A int lut_stream_finish_parse(LutCubeStream *st, LutCoreCtx *ctx)
{
    if (!st || st->failed) {
        return 0;
    }
    if (st->large == LUT_STREAM_LARGE && st->need_slab) {
        int attached = lut_stream_attach_large(st, ctx);
        if (attached <= 0) {
            return attached;
        }
    }
    if (!st->bom_seen && st->bom_len > 0u) {
        st->bom_seen = 1u;
        for (uint8_t k = 0u; k < st->bom_len; ++k) {
            if (lut_stream_push_byte(st, st->bom_buf[k]) == 0) {
                st->failed = 1u;
                return 0;
            }
        }
        st->bom_len = 0u;
    }
    if (st->total_bytes == 0u) {
        st->failed = 1u;
        return 0;
    }
    if (st->line_len > 0u) {
        st->line[st->line_len] = '\0';
        int pushed = lut_stream_push_byte(st, '\n');
        if (pushed == 2) {
            int attached = lut_stream_attach_large(st, ctx);
            if (attached <= 0) {
                return attached;
            }
            if (!jpeg_cube_compact_line(&st->compact, st->line)) {
                st->failed = 1u;
                return 0;
            }
        } else if (pushed == 0) {
            st->failed = 1u;
            return 0;
        }
    }
    if (st->large == LUT_STREAM_LARGE) {
        if (!jpeg_cube_compact_finish(&st->compact)) {
            st->failed = 1u;
            return 0;
        }
        st->finished = 1u;
        return 1;
    }
    if (!st->cube || !jpeg_cube_finish(st->cube)) {
        st->failed = 1u;
        return 0;
    }
    return 1;
}

int v71r7_lut_stream_finish_large(void *stream_handle, FxZ8LutProgress *prog_out)
{
    LutCubeStream *st = (LutCubeStream *)stream_handle;
    LutCoreCtx *ctx = lut_ctx_get();
    if (!st || !ctx || st->large != LUT_STREAM_LARGE) {
        return 0;
    }
    int rc = !st->slab || lut_stream_hold(st, ctx) ? lut_stream_finish_parse(st, ctx) : 0;
    lut_stream_drop(st, ctx);
    if (rc == 2) {
        prog_update(prog_out, st->generation, FX_Z8_LUT_PREPARING, 0u,
                    st->total_bytes, st->total_bytes, st->total_bytes);
        return 2;
    }
    if (rc <= 0) {
        prog_update(prog_out, st->generation, FX_Z8_LUT_ERROR, 4u,
                    st->total_bytes, st->total_bytes, st->total_bytes);
        return 0;
    }
    prog_update(prog_out, st->generation, FX_Z8_LUT_PREPARING, 0u,
                st->total_bytes, st->total_bytes, st->total_bytes);
    return 1;
}

LUT_LARGE_A int v71r7_lut_stream_needs_second_pass(void *stream_handle)
{
    LutCubeStream *st = (LutCubeStream *)stream_handle;
    return st && st->windowed && st->split_slices < st->grid;
}

static LUT_LARGE_A uint32_t lut_stream_large_generate(const LutCubeStream *st,
                                                     uint32_t first_page,
                                                     uint32_t page_count, uint32_t *out)
{
    uint32_t pages = CUBE_EXACT_BYTES / 1024u;
    if (!st || !out || st->large != LUT_STREAM_LARGE || !st->finished ||
        !st->compact.nodes || first_page >= pages || page_count > pages - first_page) {
        return 0u;
    }
    for (uint32_t p = 0u; p < page_count; ++p) {
        uint32_t page = first_page + p;
        unsigned cr = page >> 8;
        unsigned slot = page & 255u;
        unsigned cb = jpeg_cube_exact_slot(slot, cr);
        unsigned mask = jpeg_cube_line_mask(cr);
        JpegCubeChroma off = jpeg_cube_chroma(cb, cr);
        uint32_t *dst = out + p * 256u;
        for (unsigned yslot = 0u; yslot < 256u; ++yslot) {
            unsigned y = yslot ^ mask;
            uint32_t sample = 0u;
            if (jpeg_cube_compact_sample_partial(&st->compact, y, off, &sample)) {
                dst[yslot] = sample;
            } else if (st->windowed && st->pass == 1u) {
                dst[yslot] = UINT32_MAX;
            } else {
                return 0u;
            }
        }
    }
    return page_count;
}

LUT_LARGE_A uint32_t v71r7_lut_stream_large_generate(void *stream_handle, uint32_t first_page,
                                                     uint32_t page_count, uint32_t *out)
{
    LutCubeStream *st = (LutCubeStream *)stream_handle;
    LutCoreCtx *ctx = lut_ctx_get();
    if (!st || !ctx || !st->slab || !lut_stream_hold(st, ctx)) {
        return 0u;
    }
    uint32_t made = lut_stream_large_generate(st, first_page, page_count, out);
    lut_stream_drop(st, ctx);
    return made;
}

static LUT_LARGE_A uint32_t lut_stream_large_merge(const LutCubeStream *st,
                                                  uint32_t first_page,
                                                  uint32_t page_count, uint32_t *pages)
{
    uint32_t total_pages = CUBE_EXACT_BYTES / 1024u;
    if (!st || !pages || st->large != LUT_STREAM_LARGE || !st->finished ||
        !st->compact.nodes || !st->windowed || st->pass != 2u ||
        first_page >= total_pages || page_count > total_pages - first_page) {
        return 0u;
    }
    for (uint32_t p = 0u; p < page_count; ++p) {
        uint32_t page = first_page + p;
        unsigned cr = page >> 8;
        unsigned slot = page & 255u;
        unsigned cb = jpeg_cube_exact_slot(slot, cr);
        unsigned mask = jpeg_cube_line_mask(cr);
        JpegCubeChroma off = jpeg_cube_chroma(cb, cr);
        uint32_t *dst = pages + p * 256u;
        for (unsigned yslot = 0u; yslot < 256u; ++yslot) {
            if (dst[yslot] != UINT32_MAX) {
                continue;
            }
            uint32_t sample = 0u;
            if (!jpeg_cube_compact_sample_partial(&st->compact, yslot ^ mask,
                                                  off, &sample)) {
                return 0u;
            }
            dst[yslot] = sample;
        }
    }
    return page_count;
}

LUT_LARGE_A uint32_t v71r7_lut_stream_large_merge(void *stream_handle, uint32_t first_page,
                                                     uint32_t page_count, uint32_t *pages)
{
    LutCubeStream *st = (LutCubeStream *)stream_handle;
    LutCoreCtx *ctx = lut_ctx_get();
    if (!st || !ctx || !st->slab || !lut_stream_hold(st, ctx)) {
        return 0u;
    }
    uint32_t made = lut_stream_large_merge(st, first_page, page_count, pages);
    lut_stream_drop(st, ctx);
    return made;
}

void *v71r7_lut_cache_begin(uint32_t grid, uint32_t generation, FxZ8LutProgress *prog_out)
{
    LutCoreCtx *ctx = lut_ctx_ensure();
    if (!ctx || grid > CUBE_COMPACT_MAX_GRID) {
        prog_update(prog_out, generation, FX_Z8_LUT_ERROR, 1u, 0u, 0u, 0u);
        return 0;
    }
    LutCubeStream *st = (LutCubeStream *)lut_heap_alloc((uint32_t)sizeof(LutCubeStream));
    if (!st) {
        prog_update(prog_out, generation, FX_Z8_LUT_ERROR, 3u, 0u, 0u, 0u);
        return 0;
    }
    memset(st, 0, sizeof(*st));
    st->generation = generation;
    st->grid = grid;
    st->large = LUT_STREAM_CACHE;
    st->slab = lut_large_slab_acquire(ctx, st);
    if (!st->slab) {
        lut_heap_free(st);
        prog_update(prog_out, generation, FX_Z8_LUT_PREPARING, 3u, 0u, 0u, 0u);
        return 0;
    }
    prog_update(prog_out, generation, FX_Z8_LUT_PREPARING, 0u, 0u, 0u, 0u);
    return st;
}

void v71r7_lut_stream_abort(void *stream_handle)
{
    LutCubeStream *st = (LutCubeStream *)stream_handle;
    if (!st) {
        return;
    }
    LutCoreCtx *ctx = lut_ctx_get();
    if (ctx && st->slab && lut_large_owner(ctx) == (void *)st) {
        lut_large_abort_owner(ctx, st);
    }
    if (st->cube) {
        lut_cube_free(st->cube);
        st->cube = 0;
    }
    if (st->pending) {
        lut_heap_free(st->pending);
    }
    lut_heap_free(st);
}

LUT_LARGE_A int v71r7_lut_stream_commit_large(void *stream_handle, const char *path,
                                              uint32_t generation,
                                              FxZ8LutProgress *prog_out)
{
    LutCubeStream *st = (LutCubeStream *)stream_handle;
    LutCoreCtx *ctx = lut_ctx_get();
    if (!st || !ctx || !st->slab || st->failed ||
        (st->large != LUT_STREAM_LARGE && st->large != LUT_STREAM_CACHE) ||
        (st->large == LUT_STREAM_LARGE && !st->finished)) {
        uint32_t bad_bytes = st ? st->total_bytes : 0u;
        v71r7_lut_stream_abort(stream_handle);
        prog_update(prog_out, generation, FX_Z8_LUT_ERROR, 2u, bad_bytes, 0u, 0u);
        return 0;
    }
    uint32_t bytes = st->total_bytes;
    uint32_t final_gen = generation;
    if (!lut_large_commit_slab(ctx, st, path, generation, &final_gen)) {
        v71r7_lut_stream_abort(stream_handle);
        __atomic_fetch_add(&ctx->stats.prepare_fail_cnt, 1u, __ATOMIC_RELAXED);
        prog_update(prog_out, generation, FX_Z8_LUT_ERROR, 4u, bytes, bytes, bytes);
        return 0;
    }
    if (st->pending) {
        lut_heap_free(st->pending);
    }
    lut_heap_free(st);
    __atomic_fetch_add(&ctx->stats.prepare_ok_cnt, 1u, __ATOMIC_RELAXED);
    prog_update(prog_out, final_gen, FX_Z8_LUT_READY, 0u, bytes, bytes, bytes);
    return 1;
}

int v71r7_lut_stream_commit(void *stream_handle, const char *path, uint32_t generation,
                            FxZ8LutProgress *prog_out)
{
    LutCubeStream *st = (LutCubeStream *)stream_handle;
    LutCoreCtx *ctx = lut_ctx_ensure();
    if (!st || !st->cube || !ctx || st->large != LUT_STREAM_SMALL) {
        if (st && st->large != LUT_STREAM_SMALL) {
            v71r7_lut_stream_abort(st);
            prog_update(prog_out, generation, FX_Z8_LUT_ERROR, 1u, 0u, 0u, 0u);
            return 0;
        }
        v71r7_lut_stream_abort(stream_handle);
        prog_update(prog_out, generation, FX_Z8_LUT_ERROR, 2u, 0u, 0u, 0u);
        return 0;
    }

    uint32_t bytes = st->total_bytes;
    int finished = lut_stream_finish_parse(st, ctx);
    if (finished <= 0) {
        st->failed = 1u;
    }
    if (st->failed) {
        v71r7_lut_stream_abort(st);
        __atomic_fetch_add(&ctx->stats.prepare_fail_cnt, 1u, __ATOMIC_RELAXED);
        prog_update(prog_out, generation, FX_Z8_LUT_ERROR, 4u, bytes, bytes, bytes);
        return 0;
    }

    JpegCube *tmp = st->cube;
    st->cube = 0;
    if (st->pending) {
        lut_heap_free(st->pending);
    }
    lut_heap_free(st);

    v71r7_layer0_cache_invalidate_before_swap();
    rw_write_lock(ctx);
    JpegCube *old_cube = ctx->active_cube;
    ctx->active_cube = tmp;
    LutLargeCtx *lg = lut_large_get(ctx);
    if (lg) {
        __atomic_store_n(&lg->ready, 0u, __ATOMIC_RELEASE);
    }
    ++ctx->load;
    uint32_t final_gen = generation ? generation : (ctx->generation + 1u);
    if (!final_gen) {
        final_gen = 1u;
    }
    __atomic_store_n(&ctx->generation, final_gen, __ATOMIC_RELEASE);
    memset(ctx->active_path, 0, sizeof(ctx->active_path));
    if (path) {
        size_t i = 0u;
        for (; i < sizeof(ctx->active_path) - 1u && path[i]; ++i) {
            ctx->active_path[i] = path[i];
        }
        ctx->active_path[i] = '\0';
    }
    __atomic_store_n(&ctx->active, 1u, __ATOMIC_RELEASE);
    V71r7DramAnchor *anchor = v71r7_anchor();
    __atomic_store_n(&anchor->active_generation, final_gen, __ATOMIC_RELEASE);
    __atomic_fetch_or(&anchor->flags, V71R7_ANCHOR_FLAG_LUT_ACTIVE, __ATOMIC_ACQ_REL);
    rw_write_unlock(ctx);

    lut_retire_cube(ctx, old_cube);
    __atomic_fetch_add(&ctx->stats.prepare_ok_cnt, 1u, __ATOMIC_RELAXED);
    prog_update(prog_out, final_gen, FX_Z8_LUT_READY, 0u, bytes, bytes, bytes);
    return 1;
}

int v71r7_lut_prepare_from_buffer(const uint8_t *buf, uint32_t bytes, const char *path,
                                  uint32_t generation, FxZ8LutProgress *prog_out)
{
    if (!buf || bytes == 0u || bytes > CUBE_MAX_BYTES) {
        prog_update(prog_out, generation, FX_Z8_LUT_ERROR, 1u, bytes, 0u, bytes);
        LutCoreCtx *c = lut_ctx_get();
        if (c) {
            __atomic_fetch_add(&c->stats.prepare_fail_cnt, 1u, __ATOMIC_RELAXED);
        }
        return 0;
    }
    void *st = v71r7_lut_stream_begin(generation, prog_out);
    if (!st) {
        return 0;
    }
    (void)v71r7_lut_stream_feed(st, buf, bytes, prog_out);
    return v71r7_lut_stream_commit(st, path, generation, prog_out);
}

void v71r7_lut_clear_active(void)
{
    v71r7_layer0_cache_invalidate_before_swap();

    LutCoreCtx *ctx = lut_ctx_get();
    V71r7DramAnchor *anchor = v71r7_anchor();
    if (__atomic_load_n(&anchor->magic, __ATOMIC_ACQUIRE) == V71R7_ANCHOR_MAGIC) {
        __atomic_fetch_and(&anchor->flags, ~V71R7_ANCHOR_FLAG_LUT_ACTIVE, __ATOMIC_ACQ_REL);
        __atomic_fetch_add(&anchor->active_generation, 1u, __ATOMIC_RELEASE);
    }

    if (!ctx) {
        return;
    }
    void *owner = lut_large_owner(ctx);
    if (owner) {
        lut_large_abort_owner(ctx, owner);
    }
    rw_write_lock(ctx);
    JpegCube *old_cube = ctx->active_cube;
    ctx->active_cube = 0;
    ctx->active_path[0] = '\0';
    __atomic_store_n(&ctx->active, 0u, __ATOMIC_RELEASE);
    LutLargeCtx *lg = lut_large_get(ctx);
    if (lg) {
        __atomic_store_n(&lg->ready, 0u, __ATOMIC_RELEASE);
    }
    rw_write_unlock(ctx);

    lut_retire_cube(ctx, old_cube);
    (void)v71r7_lut_exact_release();
}

int v71r7_lut_is_active(uint32_t *gen_out)
{
    if (!v71r7_lut_is_module_loaded() || !v71r7_lut_effective_master_on()) {
        if (gen_out) {
            *gen_out = 0u;
        }
        return 0;
    }
    LutCoreCtx *ctx = lut_ctx_get();
    if (!ctx || !__atomic_load_n(&ctx->active, __ATOMIC_ACQUIRE)) {
        if (gen_out) {
            *gen_out = 0u;
        }
        return 0;
    }
    if (gen_out) {
        *gen_out = __atomic_load_n(&ctx->generation, __ATOMIC_ACQUIRE);
    }
    return 1;
}

int v71r7_lut_is_active_for(uint32_t stage_bit, uint32_t *gen_out)
{
    if (!v71r7_lut_is_enabled_for(stage_bit)) {
        if (gen_out) {
            *gen_out = 0u;
        }
        return 0;
    }
    return v71r7_lut_is_active(gen_out);
}

int v71r7_lut_get_active_path(char path_out[FX_Z8_LUT_PATH_BYTES])
{
    if (!v71r7_lut_is_module_loaded() || !v71r7_lut_effective_master_on()) {
        if (path_out) {
            path_out[0] = '\0';
        }
        return 0;
    }
    LutCoreCtx *ctx = lut_ctx_get();
    if (!ctx || !path_out) {
        return 0;
    }
    if (!rw_read_lock(ctx)) {
        return 0;
    }
    int ok = 0;
    if (ctx->active) {
        memcpy(path_out, ctx->active_path, FX_Z8_LUT_PATH_BYTES);
        ok = 1;
    }
    rw_read_unlock(ctx);
    return ok;
}

/* ---- Cache Coherence Helper (Acquire/Release) ---- */

static inline uint32_t exact_direct_tone_hi(unsigned y)
{
    unsigned inv = 255u - y;
    unsigned m = (y < inv) ? y : inv;
    if (m > 32u) {
        m = 32u;
    }
    return m << 24;
}

static LUT_LARGE_B void exact_fill_direct_4mib(const uint32_t *exact, uint32_t *table,
                                               uint32_t first_cr, uint32_t end_cr)
{
    if (!exact || !table || first_cr >= end_cr || end_cr > 64u) {
        return;
    }
    for (uint32_t cr6 = first_cr; cr6 < end_cr; ++cr6) {
        unsigned cr = cr6 << 2;
        for (uint32_t cb6 = 0u; cb6 < 64u; ++cb6) {
            unsigned cb = cb6 << 2;
            uint32_t *col = table + ((cr6 << 14) | (cb6 << 8));
            uint32_t p0 = exact[jpeg_cube_exact_index(cb, cr, 0u)];
            for (uint32_t k = 0u; k < 32u; ++k) {
                uint32_t next_y = (k < 31u) ? ((k + 1u) << 3) : 255u;
                uint32_t p1 = exact[jpeg_cube_exact_index(cb, cr, next_y)];
                unsigned oy  = (p0 & 255u) * 8u + 4u;
                unsigned ocb = ((p0 >> 8) & 255u) * 8u + 4u;
                unsigned ocr = ((p0 >> 16) & 255u) * 8u + 4u;
                int dy  = (int)(p1 & 255u) - (int)(p0 & 255u);
                int dcb = (int)((p1 >> 8) & 255u) - (int)((p0 >> 8) & 255u);
                int dcr = (int)((p1 >> 16) & 255u) - (int)((p0 >> 16) & 255u);
                col[0] = p0 | exact_direct_tone_hi(p0 & 255u);
                for (unsigned f = 1u; f < 8u; ++f) {
                    oy  = (unsigned)((int)oy  + dy);
                    ocb = (unsigned)((int)ocb + dcb);
                    ocr = (unsigned)((int)ocr + dcr);
                    unsigned out_y = oy >> 3;
                    col[f] = out_y | ((ocb >> 3) << 8) | ((ocr >> 3) << 16) |
                             exact_direct_tone_hi(out_y);
                }
                if (k == 31u) {
                    col[7] = p1 | exact_direct_tone_hi(p1 & 255u);
                }
                col += 8u;
                p0 = p1;
            }
        }
    }
}

static LUT_LARGE_B void ensure_cache_gen(LutCoreCtx *ctx, uint32_t *cache_words_4mib,
                                         uint32_t *cache_gen_inout, uint32_t cur_gen,
                                         int direct_lut)
{
    if (!cache_words_4mib || !cache_gen_inout) {
        return;
    }
    if (__atomic_load_n(cache_gen_inout, __ATOMIC_ACQUIRE) != cur_gen) {
        __atomic_store_n(cache_gen_inout, 0u, __ATOMIC_RELEASE);
        if (direct_lut) {
            if (ctx->active_cube) {
                layer0_fill_direct_4mib(ctx->active_cube, cache_words_4mib, 0u, 64u);
            } else if (lut_large_ready(ctx) && ctx->exact.slab.cpu) {
                exact_fill_direct_4mib((const uint32_t *)(const void *)ctx->exact.slab.cpu,
                                       cache_words_4mib, 0u, 64u);
            } else {
                memset(cache_words_4mib, 0, CUBE_FRAME_CACHE_BYTES);
            }
        } else if (v71r7_neon_sentinel_is_allowed()) {
            jpeg_cube_fill_lines_neon(cache_words_4mib, CUBE_FRAME_CACHE_BYTES, 0u);
        } else {
            memset(cache_words_4mib, 0, CUBE_FRAME_CACHE_BYTES);
        }
        __atomic_store_n(cache_gen_inout, cur_gen, __ATOMIC_RELEASE);
        __atomic_fetch_add(&ctx->stats.cache_clears, 1u, __ATOMIC_RELAXED);
    }
}

#if defined(__ELF__) && !defined(V71R7_HOST_TEST)
#define EXACT_TEXT __attribute__((section(".reserve_slot_a.lut_table"),noinline,minsize))
#define LUT_ROWS_TEXT __attribute__((section(".reserve_slot_b.lut_rows"),noinline,minsize))
#if V71R7_LUT_PAGE_MIB > 0
#define LUT_PAGE_TEXT __attribute__((section(".core2_hd.lut_page_cache"),noinline,minsize))
#else
#define LUT_PAGE_TEXT
#endif
#else
#define EXACT_TEXT
#define LUT_ROWS_TEXT
#define LUT_PAGE_TEXT
#endif

enum {
    /* Preserve 768 MiB playback headroom and room for two full still jobs. */
    EXACT_RESERVE_BYTES = 1024u * 1024u * 1024u,
    EXACT_SLICE_BYTES = 64u * 1024u,
    EXACT_FILL_STEP = 8u * 1024u * 1024u,
    EXACT_RETRY_TICKS = 256u
};

static EXACT_TEXT int exact_claim(ExactTable *table)
{
    uint32_t idle = 0;
    if (!__atomic_compare_exchange_n(&table->busy, &idle, 1, 0,
                                      __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return 0;
    /* A helper cannot be reading a slab that was never allocated. */
    if (!table->slab.handle || v71r7_smp_quarantine_drained()) return 1;
    __atomic_store_n(&table->busy, 0, __ATOMIC_RELEASE);
    return 0;
}

static EXACT_TEXT void exact_discard(ExactTable *table)
{
    if (table->slab.handle) {
#ifdef V71R7_HOST_TEST
        free(table->slab.cpu);
#else
        /* Demand filling can dirty any unbuilt slice. Retire the
         * entire slab if the idle builder has not finished cleaning. */
#if V71R7_LUT_PAGE_MIB > 0
        if (table->sparse) table->slab.used = V71R7_LUT_PAGE_SLAB_BYTES;
#else
        if (table->sparse) table->slab.used = CUBE_EXACT_BYTES;
#endif
        z8_fs_plat_release_class24(&table->slab);
#endif
        memset(&table->slab, 0, sizeof(table->slab));
    }
    table->load = 0;
    table->retry = 0;
    table->sparse = 0;
    table->filled = 0;
}

static LUT_LARGE_A uint8_t *lut_large_slab_acquire(LutCoreCtx *ctx, void *owner)
{
    if (!ctx || !owner) {
        return 0;
    }
    LutLargeCtx *lg = lut_large_ensure(ctx);
    if (!lg) {
        return 0;
    }
    ExactTable *table = &ctx->exact;

    rw_write_lock(ctx);
    if (__atomic_load_n(&lg->owner, __ATOMIC_ACQUIRE) != 0u) {
        rw_write_unlock(ctx);
        return 0;
    }
    if (!exact_claim(table)) {
        rw_write_unlock(ctx);
        return 0;
    }
    if (__atomic_load_n(&lg->ready, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&ctx->active, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&lg->ready, 0u, __ATOMIC_RELEASE);
    }
    exact_discard(table);
    memset(&table->slab, 0, sizeof(table->slab));
    table->load = 0;
    table->retry = 0;
    table->filled = 0;
    table->sparse = 0;

    struct z8_nfsp_allocation slab;
    memset(&slab, 0, sizeof(slab));
#ifdef V71R7_HOST_TEST
    slab.cpu = (uint8_t *)aligned_alloc(64, CUBE_EXACT_BYTES);
    if (slab.cpu) {
        slab.handle = slab.cpu;
        slab.actual = CUBE_EXACT_BYTES;
    }
#else
    if (!z8_fs_plat_alloc_class24_reserved(CUBE_EXACT_BYTES, EXACT_RESERVE_BYTES, &slab)) {
        memset(&slab, 0, sizeof(slab));
    }
#endif
    if (!slab.cpu || !slab.handle) {
        __atomic_store_n(&table->busy, 0u, __ATOMIC_RELEASE);
        rw_write_unlock(ctx);
        return 0;
    }
    slab.used = 0;
    table->slab = slab;
    lg->grid = 0u;
    __atomic_store_n(&lg->lost, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&lg->owner, (uintptr_t)owner, __ATOMIC_RELEASE);
    __atomic_store_n(&table->busy, 0u, __ATOMIC_RELEASE);
    rw_write_unlock(ctx);
    return table->slab.cpu;
}

static void lut_large_abort_owner(LutCoreCtx *ctx, void *owner)
{
    if (!ctx || !owner) {
        return;
    }
    LutLargeCtx *lg = lut_large_get(ctx);
    if (!lg) {
        return;
    }
    rw_write_lock(ctx);
    if ((void *)__atomic_load_n(&lg->owner, __ATOMIC_ACQUIRE) == owner) {
        __atomic_store_n(&lg->owner, 0u, __ATOMIC_RELEASE);
        ExactTable *table = &ctx->exact;
        if (exact_claim(table)) {
            exact_discard(table);
            __atomic_store_n(&table->busy, 0u, __ATOMIC_RELEASE);
        }
        __atomic_store_n(&lg->ready, 0u, __ATOMIC_RELEASE);
    }
    rw_write_unlock(ctx);
}

static int lut_large_commit_slab(LutCoreCtx *ctx, void *owner, const char *path,
                                 uint32_t generation, uint32_t *final_gen_out)
{
    if (!ctx || !owner) {
        return 0;
    }
    LutLargeCtx *lg = lut_large_ensure(ctx);
    if (!lg) {
        return 0;
    }
    v71r7_layer0_cache_invalidate_before_swap();
    rw_write_lock(ctx);
    if ((void *)__atomic_load_n(&lg->owner, __ATOMIC_ACQUIRE) != owner ||
        !ctx->exact.slab.cpu || !ctx->exact.slab.handle) {
        rw_write_unlock(ctx);
        return 0;
    }
    ExactTable *table = &ctx->exact;
    JpegCube *old_cube = ctx->active_cube;
    ctx->active_cube = 0;
    ++ctx->load;
    table->load = ctx->load;
    table->retry = 0;
    table->filled = CUBE_EXACT_BYTES;
    table->sparse = 0;
    table->slab.used = CUBE_EXACT_BYTES | Z8_NFSP_USED_CLEANED_BIT;
    __atomic_store_n(&lg->owner, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&lg->ready, 1u, __ATOMIC_RELEASE);

    uint32_t final_gen = generation ? generation : (ctx->generation + 1u);
    if (!final_gen) {
        final_gen = 1u;
    }
    __atomic_store_n(&ctx->generation, final_gen, __ATOMIC_RELEASE);
    memset(ctx->active_path, 0, sizeof(ctx->active_path));
    if (path) {
        size_t i = 0u;
        for (; i < sizeof(ctx->active_path) - 1u && path[i]; ++i) {
            ctx->active_path[i] = path[i];
        }
        ctx->active_path[i] = '\0';
    }
    __atomic_store_n(&ctx->active, 1u, __ATOMIC_RELEASE);
    V71r7DramAnchor *anchor = v71r7_anchor();
    __atomic_store_n(&anchor->active_generation, final_gen, __ATOMIC_RELEASE);
    __atomic_fetch_or(&anchor->flags, V71R7_ANCHOR_FLAG_LUT_ACTIVE, __ATOMIC_ACQ_REL);
    rw_write_unlock(ctx);

    lut_retire_cube(ctx, old_cube);
    if (final_gen_out) {
        *final_gen_out = final_gen;
    }
    return 1;
}

/* A large LUT has no cube to fall back on, so it goes with its table. Frames read the table
 * under the lock and a load writes it under the claim: take both, and never wait for either. */
static EXACT_TEXT int lut_large_retire(LutCoreCtx *ctx, LutLargeCtx *lg)
{
    uint32_t idle = 0u;
    if (!__atomic_compare_exchange_n(&ctx->rw_lock, &idle, LUT_RW_WRITER_BIT, 0,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        return 0;
    }
    int ok = exact_claim(&ctx->exact);
    if (ok) {
        if (!ctx->active_cube) {
            __atomic_store_n(&ctx->active, 0u, __ATOMIC_RELEASE);
            __atomic_fetch_and(&v71r7_anchor()->flags, ~V71R7_ANCHOR_FLAG_LUT_ACTIVE, __ATOMIC_ACQ_REL);
        }
        __atomic_store_n(&lg->ready, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&lg->owner, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&lg->lost, 1u, __ATOMIC_RELEASE);
        exact_discard(&ctx->exact);
        __atomic_store_n(&ctx->exact.busy, 0u, __ATOMIC_RELEASE);
    }
    rw_write_unlock(ctx);
    return ok;
}

int v71r7_lut_take_table_loss(void)
{
    LutLargeCtx *lg = lut_large_get(lut_ctx_get());
    return lg && __atomic_exchange_n(&lg->lost, 0u, __ATOMIC_ACQ_REL) != 0u;
}

EXACT_TEXT int v71r7_lut_exact_release(void)
{
    LutCoreCtx *ctx = lut_ctx_get();
    if (!ctx) return 1;
    if (lut_large_busy(ctx) || lut_large_ready(ctx)) {
        return lut_large_retire(ctx, lut_large_get(ctx));
    }
    ExactTable *table = &ctx->exact;
    if (!exact_claim(table)) {
        return 0;
    }
    exact_discard(table);
    __atomic_store_n(&table->busy, 0, __ATOMIC_RELEASE);
    return 1;
}

/* If shutdown raced a slice or dispatch, retry after unpinning. The
 * release path rechecks quarantine before returning any pool memory. */
static int still_stage_configured(void)
{
    return v71r7_lut_is_module_loaded() &&
           v71r7_lut_effective_master_on() != 0u &&
           ((v71r7_lut_effective_stage_mask() & V71R7_LUT_STAGE_STILL) != 0u);
}

/* The preview of a large LUT needs the table as well. */
static int table_wanted(LutCoreCtx *ctx)
{
    return lut_large_ready(ctx) || still_stage_configured();
}

static EXACT_TEXT void exact_drop(ExactTable *table)
{
    __atomic_store_n(&table->busy, 0, __ATOMIC_RELEASE);
    LutCoreCtx *ctx = (LutCoreCtx *)((uint8_t *)table - offsetof(LutCoreCtx, exact));
    if (!fx_z8_lut_io_epoch(v71r7_io_gate()) || v71r7_smp_is_pool_suspended() ||
        !table_wanted(ctx) ||
        !__atomic_load_n(&ctx->active, __ATOMIC_ACQUIRE))
        (void)v71r7_lut_exact_release();
}

#if V71R7_LUT_PAGE_MIB == 0
/* Each 64 KiB slice covers 64 adjacent Cb values at one Cr, all Y.
 * Start with the two central Cb bands, with Cr alternating around 128,
 * then visit the outer two bands. Only the build order changes. A cursor
 * counts completed slices, not a contiguous extent of valid addresses. */
static EXACT_TEXT uint32_t exact_slice_offset(uint32_t cursor)
{
    uint32_t i = cursor / EXACT_SLICE_BYTES;
    uint32_t row = (i & 511u) >> 1;
    uint32_t cr = (row & 1u) ? 127u - row / 2u : 128u + row / 2u;
    uint32_t band = i < 512u ? 1u + (i & 1u) : 3u * (i & 1u);
    return (4u * cr + band) * EXACT_SLICE_BYTES;
}

/* Initialize an aligned byte range to the empty-entry sentinel. The idle
 * worker fills the slab in chunks before building any slice, so a shot
 * never has to sweep 64 MiB on its critical path once prefill completed. */
static EXACT_TEXT int exact_fill_sentinel(ExactTable *table, uint32_t begin, uint32_t end)
{
    if (begin >= end) return 1;
    uint8_t *base = table->slab.cpu;
    jpeg_cube_fill_lines_neon((uint32_t *)(void *)(base + begin), end - begin, UINT32_MAX);
#ifndef V71R7_HOST_TEST
    if (!z8_fs_plat_clean_dcache(base + begin, end - begin)) return 0;
#endif
    return 1;
}
#else
static EXACT_TEXT void exact_page_cache(ExactTable *table)
{
    JpegPageCache *cache = &table->page;
    uint8_t *base = table->slab.cpu;
    cache->dir = (uint32_t *)(void *)base;
    cache->slot_meta = (uint64_t *)(void *)(base + V71R7_LUT_PAGE_DIR_BYTES);
    cache->free_slots = (uint16_t *)(void *)(base + V71R7_LUT_PAGE_DIR_BYTES +
                                             (size_t)V71R7_LUT_PAGE_COUNT * 8u);
    cache->pages = (uint32_t *)(void *)(base + V71R7_LUT_PAGE_PAGES_OFFSET);
    cache->page_count = V71R7_LUT_PAGE_COUNT;
    cache->next_slot = &table->tagged;
}
#endif

/* CPU-only table. Complete and clean each slice before advancing the cursor.
 * Fully built tables can be released without a flush on the playback path. */
EXACT_TEXT int v71r7_lut_exact_step(void)
{
    LutCoreCtx *ctx = lut_ctx_get();
    if (!ctx) return 0;
    if (lut_large_busy(ctx)) return 0;
    if (v71r7_smp_is_pool_suspended() || !fx_z8_lut_io_epoch(v71r7_io_gate()) ||
        !table_wanted(ctx)) {
        (void)v71r7_lut_exact_release();
        return 0;
    }
    if (fx_z8_lut_frame_count(v71r7_io_gate()) || !rw_read_lock(ctx)) return 0;
    if (lut_large_ready(ctx)) {
        int ready = ctx->active != 0u;
        rw_read_unlock(ctx);
        return ready;
    }
#if V71R7_LUT_PAGE_MIB > 0
    if (!ctx->active_cube || !ctx->active) {
#else
    if (!ctx->active_cube || !ctx->active) {
#endif
        rw_read_unlock(ctx);
        (void)v71r7_lut_exact_release();
        return 0;
    }
    ExactTable *table = &ctx->exact;
    int ready = 0;
    if (!exact_claim(table)) goto unlock;
    if (v71r7_smp_is_pool_suspended() || !fx_z8_lut_io_epoch(v71r7_io_gate()) ||
        fx_z8_lut_frame_count(v71r7_io_gate()) || !v71r7_smp_quarantine_drained()) goto leave;
    struct z8_nfsp_allocation *slab = &table->slab;
#if V71R7_LUT_PAGE_MIB > 0
    int fresh = 0;
    if (table->load != ctx->load) {
        if (table->sparse) exact_discard(table);
        table->load = ctx->load;
        table->retry = 0;
        slab->used = 0;
        table->filled = 0;
        fresh = 1;
    }
    if (!slab->handle) {
        if (table->retry) {
            --table->retry;
            goto leave;
        }
#ifdef V71R7_HOST_TEST
        slab->cpu = aligned_alloc(64, V71R7_LUT_PAGE_SLAB_BYTES);
        slab->handle = slab->cpu;
        slab->actual = V71R7_LUT_PAGE_SLAB_BYTES;
        if (!slab->handle) {
#else
        if (!z8_fs_plat_alloc_class24_reserved(V71R7_LUT_PAGE_SLAB_BYTES,
                                               EXACT_RESERVE_BYTES, slab)) {
#endif
            table->retry = EXACT_RETRY_TICKS;
            goto leave;
        }
        fresh = 1;
    }
    if (fresh) {
        memset(slab->cpu, 0xff, V71R7_LUT_PAGE_DIR_BYTES);
        memset(slab->cpu + V71R7_LUT_PAGE_DIR_BYTES, 0, V71R7_LUT_PAGE_META_BYTES);
        table->tagged = 0;
        table->filled = 0;
        table->sparse = 1;
        slab->used = V71R7_LUT_PAGE_SLAB_BYTES;
        exact_page_cache(table);
        table->page.free_top = 0u;
        table->page.evict_cursor = 0u;
        memset(&table->page.stats, 0, sizeof(table->page.stats));
#ifndef V71R7_HOST_TEST
        if (!z8_fs_plat_clean_dcache(slab->cpu, V71R7_LUT_PAGE_PAGES_OFFSET)) {
            slab->used = V71R7_LUT_PAGE_SLAB_BYTES;
            exact_discard(table);
            table->load = ctx->load;
            table->retry = EXACT_RETRY_TICKS;
            goto leave;
        }
#endif
    }
    if (table->filled < JPEG_CUBE_PAGE_DIR_ENTRIES &&
        __atomic_load_n(&table->tagged, __ATOMIC_RELAXED) < V71R7_LUT_PAGE_COUNT) {
        exact_page_cache(table);
#ifndef V71R7_HOST_TEST
        uint32_t first_slot = __atomic_load_n(&table->tagged, __ATOMIC_RELAXED);
#endif
        (void)jpeg_cube_page_step(ctx->active_cube, &table->page, &table->filled);
#ifndef V71R7_HOST_TEST
        uint32_t built = __atomic_load_n(&table->tagged, __ATOMIC_RELAXED) - first_slot;
        if (built) {
            uint8_t *meta_dst = slab->cpu + V71R7_LUT_PAGE_DIR_BYTES +
                                (size_t)first_slot * 8u;
            uint8_t *dst = slab->cpu + V71R7_LUT_PAGE_PAGES_OFFSET +
                           (size_t)first_slot * (JPEG_CUBE_PAGE_WORDS * sizeof(uint32_t));
            if (!z8_fs_plat_clean_dcache(slab->cpu, V71R7_LUT_PAGE_DIR_BYTES) ||
                !z8_fs_plat_clean_dcache(meta_dst, built * 8u) ||
                !z8_fs_plat_clean_dcache(dst,
                    built * JPEG_CUBE_PAGE_WORDS * sizeof(uint32_t))) {
                slab->used = V71R7_LUT_PAGE_SLAB_BYTES;
                exact_discard(table);
                table->load = ctx->load;
                table->retry = EXACT_RETRY_TICKS;
                goto leave;
            }
        }
#endif
    }
    ready = 0;
#else
    if (table->load != ctx->load) {
        if (table->sparse) exact_discard(table);
        table->load = ctx->load;
        table->retry = 0;
        slab->used = 0;
        table->filled = 0;
    }
    if (!slab->handle) {
        if (table->retry) {
            --table->retry;
            goto leave;
        }
#ifdef V71R7_HOST_TEST
        slab->cpu = aligned_alloc(64, CUBE_EXACT_BYTES);
        slab->handle = slab->cpu;
        slab->actual = CUBE_EXACT_BYTES;
        if (!slab->handle) {
#else
        if (!z8_fs_plat_alloc_class24_reserved(CUBE_EXACT_BYTES, EXACT_RESERVE_BYTES, slab)) {
#endif
            table->retry = EXACT_RETRY_TICKS;
            goto leave;
        }
        table->filled = 0;
    }
    if (table->filled < CUBE_EXACT_BYTES) {
        uint32_t end = table->filled + EXACT_FILL_STEP;
        if (end > CUBE_EXACT_BYTES) end = CUBE_EXACT_BYTES;
        if (!exact_fill_sentinel(table, table->filled, end)) {
            slab->used = CUBE_EXACT_BYTES;
            exact_discard(table);
            table->load = ctx->load;
            table->retry = EXACT_RETRY_TICKS;
            goto leave;
        }
        table->filled = end;
        if (end == CUBE_EXACT_BYTES) slab->used |= Z8_NFSP_USED_CLEANED_BIT;
        goto leave;
    }
    uint32_t used = slab->used & ~Z8_NFSP_USED_CLEANED_BIT;
    if (used < CUBE_EXACT_BYTES) {
        uint32_t offset = exact_slice_offset(used);
        uint32_t *dst = (uint32_t *)(void *)(slab->cpu + offset);
        unsigned first = offset / (256u * 4u);
        for (unsigned i = 0; i < EXACT_SLICE_BYTES / (256u * 4u); ++i) {
            unsigned slot = first + i;
            unsigned cr = slot >> 8;
            unsigned cb = jpeg_cube_exact_slot(slot & 255u, cr);
            JpegCubeChroma delta = jpeg_cube_chroma(cb, cr);
            unsigned mask = jpeg_cube_line_mask(cr);
            for (unsigned y = 0; y < 256; ++y)
                dst[i*256u + (y ^ mask)] = jpeg_cube_sample(ctx->active_cube, y, delta);
        }
#ifndef V71R7_HOST_TEST
        if (!z8_fs_plat_clean_dcache((uint8_t *)dst, EXACT_SLICE_BYTES)) {
            slab->used = CUBE_EXACT_BYTES;
            exact_discard(table);
            table->load = ctx->load;
            table->retry = EXACT_RETRY_TICKS;
            goto leave;
        }
#endif
        used += EXACT_SLICE_BYTES;
        slab->used = used | Z8_NFSP_USED_CLEANED_BIT;
        /* All lazily written lines have now been overwritten and cleaned. */
        if (used == CUBE_EXACT_BYTES) table->sparse = 0;
    }
    ready = used == CUBE_EXACT_BYTES;
#endif
leave:
    exact_drop(table);
unlock:
    rw_read_unlock(ctx);
    return ready;
}

/* A shutter can interrupt idle expansion for an entire burst. The still
 * worker can reuse the unbuilt slices as an exact, demand-filled cache.
 * Its cube read lock and the table claim cover the entire shot. Neither
 * background expansion nor a reload can change colors between planes.
 * Never wait for a table or allocate on this path. */
static EXACT_TEXT uint32_t *exact_pin(LutCoreCtx *ctx, int allow_sparse)
{
    ExactTable *table = &ctx->exact;
    if (lut_large_busy(ctx)) return 0;
    if (!exact_claim(table)) return 0;
#if V71R7_LUT_PAGE_MIB > 0
    if (!allow_sparse || table->load != ctx->load || !table->slab.cpu ||
        v71r7_smp_is_pool_suspended() || !fx_z8_lut_io_epoch(v71r7_io_gate())) goto fail;
    table->sparse = 1;
    return (uint32_t *)(void *)table->slab.cpu;
#else
    uint32_t used = table->slab.used & ~Z8_NFSP_USED_CLEANED_BIT;
    if (table->load != ctx->load || !table->slab.cpu || used > CUBE_EXACT_BYTES ||
        v71r7_smp_is_pool_suspended() || !fx_z8_lut_io_epoch(v71r7_io_gate())) goto fail;
    if (used < CUBE_EXACT_BYTES) {
        if (!allow_sparse || !v71r7_neon_sentinel_is_allowed()) goto fail;
        if (table->filled < CUBE_EXACT_BYTES) {
            /* Prefill incomplete: finish the remaining prefix on demand.
             * Building starts only after prefill, so used is still zero. */
            if (used != 0u ||
                !exact_fill_sentinel(table, table->filled, CUBE_EXACT_BYTES)) goto fail;
            table->filled = CUBE_EXACT_BYTES;
            table->slab.used = Z8_NFSP_USED_CLEANED_BIT;
        }
        table->sparse = 1;
    }
    return (uint32_t *)(void *)table->slab.cpu;
#endif
fail:
    exact_drop(table);
    return 0;
}

/* Only partial tables still need the cube. A complete table can coexist
 * with a newly selected LUT until all its planes and helpers finish. */
EXACT_TEXT const struct V71r7StillTable *v71r7_lut_still_acquire(uint32_t generation)
{
    LutCoreCtx *ctx = lut_ctx_get();
    if (!ctx || !v71r7_lut_is_enabled_for(V71R7_LUT_STAGE_STILL) || !rw_read_lock(ctx))
        return 0;
    /* Channel-separable and general .cube files share this exact 3D table
     * path. Incomplete tables are demand-filled at 0-LSB and converge to the
     * complete table in the background. */
    const ExactTable *t = ctx->active && ctx->generation == generation &&
                          exact_pin(ctx, 1) ? &ctx->exact : 0;
    if (!t || !t->sparse) rw_read_unlock(ctx);
    return t;
}

EXACT_TEXT void v71r7_lut_still_release(const struct V71r7StillTable *t)
{
    if (!t) return;
    if (t->sparse) rw_read_unlock((LutCoreCtx *)((uint8_t *)t - offsetof(LutCoreCtx, exact)));
    exact_drop((ExactTable *)t);
}

LUT_PAGE_TEXT void v71r7_lut_still_prepare(const struct V71r7StillTable *table,
                                           const uint8_t *sc, uint32_t width,
                                           uint32_t height, uint32_t stride)
{
#if V71R7_LUT_PAGE_MIB > 0
    if (!table || !sc) return;
    ExactTable *t = (ExactTable *)(void *)table;
    exact_page_cache(t);
    jpeg_cube_page_prepare(&t->page, sc, width, height, stride);
#else
    (void)table;
    (void)sc;
    (void)width;
    (void)height;
    (void)stride;
#endif
}


/* ---- NV16 (Still) Stripe Worker Callback ---- */

enum {
    NV16_SCALAR, NV16_NEON, NV16_NEON_SPARSE, NV16_SCALAR_SPARSE,
    NV16_NEON_PAGE, NV16_SCALAR_PAGE
};

typedef struct {
    const JpegCube *cube;
    uint32_t       *cache;
    const uint8_t  *src_y;
    const uint8_t  *src_uv;
    uint8_t        *dst_y;
    uint8_t        *dst_uv;
    uint32_t        width;
    uint32_t        y_stride;
    uint32_t        uv_stride;
    int             use_neon;
    uint32_t       *completed;
} Nv16StripeJob;

_Static_assert(sizeof(Nv16StripeJob) <= V71R7_SMP_INLINE_CTX_BYTES,
               "Nv16StripeJob must fit in persistent heap V71r7SmpJob.ctx_storage");

static LUT_ROWS_TEXT int nv16_rows(const Nv16StripeJob *j, uint32_t row_begin, uint32_t row_end)
{
    if (row_begin >= row_end) {
        return 1;
    }
    uint32_t tile_rows = row_end - row_begin;
    uint32_t tile_cols = j->width;
    if (j->use_neon == NV16_NEON_SPARSE ||
        (j->use_neon == NV16_NEON && !j->cube)) {
        tile_rows = 8u;
        tile_cols = 512u;
    }
    for (uint32_t r0 = row_begin; r0 < row_end; r0 += tile_rows) {
        uint32_t r1 = r0 + tile_rows;
        if (r1 > row_end) r1 = row_end;
        for (uint32_t c0 = 0u; c0 < j->width; c0 += tile_cols) {
            uint32_t w = j->width - c0;
            if (w > tile_cols) w = tile_cols;
            for (uint32_t r = r0; r < r1; ++r) {
                if (c0 == 0u && (r & 3u) == 0u && v71r7_smp_is_pool_suspended()) {
                    return 0;
                }
                const uint8_t *sy = j->src_y  + (size_t)r * j->y_stride + c0;
                const uint8_t *sc = j->src_uv + (size_t)r * j->uv_stride + c0;
                uint8_t       *dy = j->dst_y  + (size_t)r * j->y_stride + c0;
                uint8_t       *dc = j->dst_uv + (size_t)r * j->uv_stride + c0;
#if V71R7_LUT_PAGE_CODE
                if (j->use_neon == NV16_NEON_PAGE || j->use_neon == NV16_SCALAR_PAGE) {
                    JpegPageCache *pc = (JpegPageCache *)(void *)j->cache;
                    __atomic_fetch_add(&pc->stats.page_calls, 1u, __ATOMIC_RELAXED);
                    if (j->use_neon == NV16_NEON_PAGE) {
                        (void)jpeg_cube_page_row_neon(j->cube, pc, sy, sc, dy, dc, w);
                    } else {
                        (void)jpeg_cube_page_row_scalar(j->cube, pc, sy, sc, dy, dc, w);
                    }
                } else
#endif
                if (!j->cube) {
                    if (j->use_neon) jpeg_cube_exact_row_neon(j->cache, sy, sc, dy, dc, w);
                    else jpeg_cube_exact_row(j->cache, sy, sc, dy, dc, w);
                } else if (j->use_neon == NV16_NEON_SPARSE) {
                    (void)jpeg_cube_sparse_row_neon(j->cube, j->cache, sy, sc, dy, dc, w);
                } else if (j->use_neon == NV16_SCALAR_SPARSE) {
                    (void)jpeg_cube_sparse_row_scalar(j->cube, j->cache, sy, sc, dy, dc, w);
                } else if (j->cache) {
                    if (j->use_neon) {
                        (void)jpeg_cube_cache_row_neon(j->cube, j->cache, sy, sc, dy, dc, w);
                    } else {
                        (void)jpeg_cube_cache_row_scalar(j->cube, j->cache, sy, sc, dy, dc, w);
                    }
                } else {
                    if (dy != sy) {
                        memcpy(dy, sy, w);
                    }
                    if (dc != sc) {
                        memcpy(dc, sc, w);
                    }
                    jpeg_cube_422(j->cube, dy, dc, w);
                }
            }
        }
    }
    return 1;
}

static EXACT_TEXT void nv16_stripe_cb(void *arg, uint32_t row_begin, uint32_t row_end, unsigned worker_idx)
{
#if defined(V71R7_HOST_TEST) && defined(V71R7_TEST_HOLD_STRIPE)
    extern void lut_test_hold_stripe(unsigned);
    lut_test_hold_stripe(worker_idx);
#else
    (void)worker_idx;
#endif
    const Nv16StripeJob *j = arg;
    if (nv16_rows(j, row_begin, row_end) && j->completed) {
        __atomic_fetch_add(j->completed, row_end - row_begin, __ATOMIC_RELEASE);
    }
}

/* Keep the native reader in an existing executable reserve. */
#if defined(__aarch64__) && defined(__ELF__) && !defined(V71R7_HOST_TEST)
#define LUT_NATIVE_TEXT __attribute__((section(".reserve_slot_d.lut_native"), noinline, minsize))
#define LUT_NATIVE_CORE_TEXT __attribute__((section(".filmsim.lut_native"), noinline, minsize))
#else
#define LUT_NATIVE_TEXT
#define LUT_NATIVE_CORE_TEXT
#endif

typedef struct {
    Nv16StripeJob stripe;
    V71r7Nv16Reader reader;
} NativeNv16Job;

_Static_assert(sizeof(NativeNv16Job) <= V71R7_SMP_INLINE_CTX_BYTES,
               "Native NV16 reader must survive SMP timeout");

static int exact_review_rows(const uint32_t *exact, uint8_t *y, uint8_t *uv,
                             uint32_t width, uint32_t height, uint32_t pitch, int neon)
{
    for (uint32_t r = 0u; r < height; ++r) {
        if ((r & 31u) == 0u && v71r7_smp_is_pool_suspended()) {
            return 0;
        }
        uint8_t *row = y + (size_t)r * pitch;
        uint8_t *chroma = uv + (size_t)r * pitch;
        if (neon) {
            jpeg_cube_exact_row_neon(exact, row, chroma, row, chroma, width);
        } else {
            jpeg_cube_exact_row(exact, row, chroma, row, chroma, width);
        }
    }
    return 1;
}

LUT_NATIVE_TEXT int v71r7_lut_review_nv16(uint32_t gen, uint8_t *y, uint8_t *uv,
                          uint32_t width, uint32_t height, uint32_t pitch)
{
    LutCoreCtx *ctx = lut_ctx_get();
    if (!ctx || !gen || !y || !uv || !height || !width || (width & 1u) || width > pitch ||
        !v71r7_lut_is_enabled_for(V71R7_LUT_STAGE_STILL) ||
        !rw_read_lock(ctx)) return 0;
    int ok = 0;
    if (ctx->active && ctx->generation == gen && lut_large_ready(ctx) &&
        ctx->exact.slab.cpu) {
        ok = exact_review_rows((const uint32_t *)(const void *)ctx->exact.slab.cpu,
                               y, uv, width, height, pitch,
                               v71r7_neon_sentinel_is_allowed());
    } else if (ctx->active && ctx->active_cube && ctx->generation == gen) {
        int neon = v71r7_neon_sentinel_is_allowed();
        if (neon) {
            uint32_t *full = exact_pin(ctx, 0);
            if (full) {
                const Nv16StripeJob stripe = {
                    .cache = full, .src_y = y, .src_uv = uv, .dst_y = y, .dst_uv = uv,
                    .width = width, .y_stride = pitch, .uv_stride = pitch, .use_neon = NV16_NEON
                };
                ok = nv16_rows(&stripe, 0, height) && !v71r7_smp_is_pool_suspended();
                exact_drop(&ctx->exact);
            }
        }
    }
    rw_read_unlock(ctx);
    return ok;
}

#if defined(__aarch64__) && defined(__ELF__) && !defined(V71R7_HOST_TEST)
#define LUT_REVIEW_CACHED_TEXT __attribute__((section(".v71r7_lut_core.lut_review_cache"),noinline,minsize))
#else
#define LUT_REVIEW_CACHED_TEXT
#endif

LUT_REVIEW_CACHED_TEXT int v71r7_lut_review_nv16_cached(uint32_t gen, uint8_t *y, uint8_t *uv,
                                                        uint32_t width, uint32_t height,
                                                        uint32_t pitch, uint32_t *cache,
                                                        uint32_t *cache_gen)
{
    if (v71r7_lut_review_nv16(gen, y, uv, width, height, pitch)) {
        return 1;
    }
    if (!cache || !cache_gen || !y || !uv || !height || height > 5504u ||
        !width || (width & 1u) || width > pitch ||
        v71r7_smp_is_pool_suspended() || !v71r7_lut_is_enabled_for(V71R7_LUT_STAGE_STILL)) {
        return 0;
    }
    int neon = v71r7_neon_sentinel_is_allowed();
    if (neon && ((uintptr_t)cache & 63u) != 0u) {
        return 0;
    }
    LutCoreCtx *ctx = lut_ctx_get();
    if (!ctx || !rw_read_lock(ctx)) {
        return 0;
    }
    int ok = 0;
    if (ctx->active && ctx->generation == gen && lut_large_ready(ctx) &&
        ctx->exact.slab.cpu) {
        ok = exact_review_rows((const uint32_t *)(const void *)ctx->exact.slab.cpu,
                               y, uv, width, height, pitch, neon);
    } else if (ctx->active && ctx->active_cube && ctx->generation == gen) {
        if (__atomic_load_n(cache_gen, __ATOMIC_ACQUIRE) != gen) {
            if (neon) {
                jpeg_cube_fill_lines_neon(cache, CUBE_FRAME_CACHE_BYTES, 0u);
            } else {
                memset(cache, 0, CUBE_FRAME_CACHE_BYTES);
            }
            __atomic_store_n(cache_gen, gen, __ATOMIC_RELEASE);
        }
        ok = 1;
        for (uint32_t r = 0u; r < height; ++r) {
            if ((r & 31u) == 0u && v71r7_smp_is_pool_suspended()) {
                ok = 0;
                break;
            }
            uint8_t *row = y + (size_t)r * pitch;
            uint8_t *chroma = uv + (size_t)r * pitch;
            if (neon) {
                (void)jpeg_cube_cache_row_neon(ctx->active_cube, cache, row, chroma,
                                               row, chroma, width);
            } else {
                (void)jpeg_cube_cache_row_scalar(ctx->active_cube, cache, row, chroma,
                                                 row, chroma, width);
            }
        }
    }
    rw_read_unlock(ctx);
    return ok;
}

LUT_NATIVE_TEXT int v71r7_lut_still_inplace(const struct V71r7StillTable *table,
                                            uint8_t *y, uint8_t *uv, uint32_t width,
                                            uint32_t height, uint32_t ys, uint32_t uvs,
                                            uint32_t *completed)
{
    if (!table || !completed || !y || !uv || !height || !width || (width & 1) ||
        width > ys || width > uvs || v71r7_smp_is_pool_suspended()) return -1;
    __atomic_store_n(completed, 0u, __ATOMIC_RELEASE);
    LutCoreCtx *ctx = lut_ctx_get();
    if (table->sparse && (!ctx || !ctx->active_cube)) return -1;
    int neon = v71r7_neon_sentinel_is_allowed();
#if V71R7_LUT_PAGE_MIB > 0
    ExactTable *page_table = (ExactTable *)(void *)table;
    exact_page_cache(page_table);
    jpeg_cube_page_prepare(&page_table->page, uv, width, height, uvs);
    Nv16StripeJob j = {
        .cube = ctx->active_cube,
        .cache = (uint32_t *)(void *)&page_table->page,
        .src_y = y, .src_uv = uv, .dst_y = y, .dst_uv = uv,
        .width = width, .y_stride = ys, .uv_stride = uvs,
        .use_neon = neon ? NV16_NEON_PAGE : NV16_SCALAR_PAGE,
        .completed = completed
    };
#else
    Nv16StripeJob j = {
        .cube = table->sparse ? ctx->active_cube : 0,
        .cache = (uint32_t *)(void *)table->slab.cpu,
        .src_y = y, .src_uv = uv, .dst_y = y, .dst_uv = uv,
        .width = width, .y_stride = ys, .uv_stride = uvs,
        .use_neon = table->sparse ? (neon ? NV16_NEON_SPARSE : NV16_SCALAR_SPARSE) : neon,
        .completed = completed
    };
#endif
    if (height < 32u) {
        nv16_stripe_cb(&j, 0u, height, 0u);
    } else {
        (void)v71r7_smp_ensure_started();
        if (v71r7_smp_run_stripes_copy(FX_Z8_LUT_HELPER_JPEG, height, 32u,
                                        nv16_stripe_cb, &j, sizeof(j),
                                        FX_Z8_HB_JPEG_LANE0)) return -2;
    }
    if (v71r7_smp_is_pool_suspended() ||
        __atomic_load_n(completed, __ATOMIC_ACQUIRE) != height) return -1;
    if (ctx) __atomic_fetch_add(neon ? &ctx->stats.nv16_neon_calls :
                                       &ctx->stats.nv16_scalar_calls, 1u, __ATOMIC_RELAXED);
    return 1;
}

static LUT_NATIVE_TEXT void native_nv16_stripe(void *arg, uint32_t first, uint32_t end,
                                              unsigned worker_idx)
{
    (void)worker_idx;
    const NativeNv16Job *job = arg;
    const V71r7Nv16Reader *reader = &job->reader;
    if (__atomic_load_n(reader->cancel, __ATOMIC_ACQUIRE)) {
        return;
    }
    Nv16StripeJob stripe = job->stripe;
    uint32_t rows = end - first;
    if (!reader->begin(reader, first, rows, &stripe.src_y, &stripe.src_uv)) {
        return;
    }
    stripe.dst_y += (size_t)first * stripe.y_stride;
    stripe.dst_uv += (size_t)first * stripe.uv_stride;
    /* FX Small (4128 pixels) may carry padding to a 64-byte pitch.
     * Keep those bytes intact without copying the whole active frame. */
    if (stripe.y_stride > stripe.width) {
        for (uint32_t r = 0; r < end - first; ++r) {
            size_t pos = (size_t)r * stripe.y_stride + stripe.width;
            size_t pad = stripe.y_stride - stripe.width;
            memcpy(stripe.dst_y + pos, stripe.src_y + pos, pad);
            memcpy(stripe.dst_uv + pos, stripe.src_uv + pos, pad);
        }
    }
    int done = nv16_rows(&stripe, 0u, rows);
    /* Do not let JPEG see completion of even one stripe before both
     * planes are coherent. A failed publish leaves the count short. */
    uint32_t bytes = done && reader->publish ? rows * stripe.y_stride : 0u;
    if (reader->end(reader->context, stripe.dst_y, stripe.dst_uv, bytes) && done) {
        __atomic_fetch_add(reader->completed, rows, __ATOMIC_RELEASE);
    }
}

LUT_NATIVE_CORE_TEXT int v71r7_lut_grade_native_nv16(const V71r7Nv16Reader *reader,
                                               uint32_t generation, uint8_t *y, uint8_t *uv,
                                               uint32_t width, uint32_t height,
                                               uint32_t *cache, uint32_t *cache_gen,
                                               const struct V71r7StillTable *table)
{
    if (!reader || !reader->cancel || !reader->completed || !reader->begin || !reader->end ||
        !y || !uv || !width || (width & 31u) ||
        reader->stride < width || reader->stride > 8256u || (reader->stride & 31u) ||
        height < 32u || height > 5504u ||
        (!table && !v71r7_lut_is_enabled_for(V71R7_LUT_STAGE_STILL))) {
        return 0;
    }
    LutCoreCtx *ctx = lut_ctx_get();
    if (!ctx || (!table && !rw_read_lock(ctx))) {
        return 0;
    }
    int rc = 0;
    if (table || (ctx->active && (ctx->active_cube || lut_large_ready(ctx)) &&
        generation == __atomic_load_n(&ctx->generation, __ATOMIC_ACQUIRE) &&
        cache && cache_gen)) {
        rc = -1;
        if (!v71r7_smp_is_pool_suspended()) {
            __atomic_store_n(reader->completed, 0u, __ATOMIC_RELEASE);
            int sparse = table && table->sparse;
            int neon = v71r7_neon_sentinel_is_allowed();
            int large_direct = 0;
#if V71R7_LUT_PAGE_MIB > 0
            int page_mode = table != 0;
#else
            int page_mode = 0;
#endif
            int mode;
            if (page_mode) {
                mode = neon ? NV16_NEON_PAGE : NV16_SCALAR_PAGE;
            } else {
                mode = neon;
                if (sparse) mode = neon ? NV16_NEON_SPARSE : NV16_SCALAR_SPARSE;
            }
            NativeNv16Job job = {
                .stripe = { .dst_y = y, .dst_uv = uv,
                            .width = width, .y_stride = reader->stride, .uv_stride = reader->stride,
                            .use_neon = mode },
                .reader = *reader
            };
#if V71R7_LUT_PAGE_MIB > 0
            if (page_mode) {
                ExactTable *page_table = (ExactTable *)(void *)table;
                exact_page_cache(page_table);
                job.stripe.cube = ctx->active_cube;
                job.stripe.cache = (uint32_t *)(void *)&page_table->page;
            }
#endif
            if (!page_mode) {
                if (table) {
                    job.stripe.cache = (uint32_t *)(void *)table->slab.cpu;
                    job.stripe.cube = sparse ? ctx->active_cube : 0;
                } else if (lut_large_ready(ctx) && ctx->exact.slab.cpu) {
                    large_direct = 1;
                    job.stripe.cache = (uint32_t *)(void *)ctx->exact.slab.cpu;
                    job.stripe.cube = 0;
                } else {
                    ensure_cache_gen(ctx, cache, cache_gen, generation, 0);
                    job.stripe.cache = cache;
                    job.stripe.cube = ctx->active_cube;
                }
            }
            (void)v71r7_smp_ensure_started();
            int late = v71r7_smp_run_stripes_copy(FX_Z8_LUT_HELPER_JPEG, height, 32u,
                                                  native_nv16_stripe, &job, sizeof(job),
                                                  FX_Z8_HB_JPEG_LANE0);
            if (late) {
                rc = -2;
            } else if (!v71r7_smp_is_pool_suspended() &&
                       __atomic_load_n(reader->completed, __ATOMIC_ACQUIRE) == height &&
                       !__atomic_load_n(reader->cancel, __ATOMIC_ACQUIRE)) {
                __atomic_fetch_add(neon ? &ctx->stats.nv16_neon_calls :
                                         &ctx->stats.nv16_scalar_calls, 1u, __ATOMIC_RELAXED);
                rc = page_mode ? 3 : sparse ? 5 : (table || large_direct) ? 3 : 1;
            }
        }
    }
    if (!table) rw_read_unlock(ctx);
    return rc;
}

__attribute__((minsize))
int v71r7_lut_apply_still_nv16_oop(const uint8_t *src_y, const uint8_t *src_uv,
                                   uint64_t src_y_dma, uint64_t src_uv_dma,
                                   uint8_t *dst_y, uint8_t *dst_uv,
                                   uint64_t dst_y_dma, uint64_t dst_uv_dma,
                                   uint32_t width, uint32_t height,
                                   uint32_t y_stride, uint32_t uv_stride,
                                   uint32_t *cache_words_4mib, uint32_t *cache_gen_inout)
{
    (void)src_y_dma;
    (void)src_uv_dma;
    (void)dst_y_dma;
    (void)dst_uv_dma;
    if (!v71r7_lut_is_enabled_for(V71R7_LUT_STAGE_STILL)) {
        return 0;
    }
    if (v71r7_smp_is_pool_suspended()) {
        return -1;
    }
    if (!src_y || !src_uv || !dst_y || !dst_uv ||
        width < 2u || (width & 1u) != 0u || height == 0u ||
        y_stride < width || uv_stride < width) {
        return 0;
    }
    LutCoreCtx *ctx = lut_ctx_get();
    if (!ctx || !rw_read_lock(ctx)) {
        return 0;
    }
    int rc = 0;
    if (!ctx->active || (!ctx->active_cube && !lut_large_ready(ctx))) {
        goto out_unlock;
    }
    if (v71r7_smp_is_pool_suspended()) {
        rc = -1;
        goto out_unlock;
    }

#if V71R7_LUT_PAGE_MIB > 0
    {
        uint32_t *pinned = exact_pin(ctx, 1);
        if (pinned) {
            (void)pinned;
            int use_neon = v71r7_neon_sentinel_is_allowed();
            exact_page_cache(&ctx->exact);
            jpeg_cube_page_prepare(&ctx->exact.page, src_uv, width, height, uv_stride);
            Nv16StripeJob job = {
                .cube      = ctx->active_cube,
                .cache     = (uint32_t *)(void *)&ctx->exact.page,
                .src_y     = src_y,
                .src_uv    = src_uv,
                .dst_y     = dst_y,
                .dst_uv    = dst_uv,
                .width     = width,
                .y_stride  = y_stride,
                .uv_stride = uv_stride,
                .use_neon  = use_neon ? NV16_NEON_PAGE : NV16_SCALAR_PAGE
            };
            int undrained = 0;
            uint32_t stripe = height >= 256u ? 32u : (height >= 32u ? 16u : height);
            if (height >= 32u) {
                (void)v71r7_smp_ensure_started();
                undrained = v71r7_smp_run_stripes_copy(FX_Z8_LUT_HELPER_JPEG, height, stripe,
                                                       nv16_stripe_cb, &job, sizeof(job),
                                                       FX_Z8_HB_JPEG_LANE0);
            } else {
                nv16_stripe_cb(&job, 0u, height, 0u);
            }
            if (use_neon) {
                __atomic_fetch_add(&ctx->stats.nv16_neon_calls, 1u, __ATOMIC_RELAXED);
            } else {
                __atomic_fetch_add(&ctx->stats.nv16_scalar_calls, 1u, __ATOMIC_RELAXED);
            }
            exact_drop(&ctx->exact);
            rc = undrained ? -2 : (v71r7_smp_is_pool_suspended() ? -1 : 1);
            goto out_unlock;
        }
    }
#endif

    if (lut_large_ready(ctx) && ctx->exact.slab.cpu) {
        int use_neon = v71r7_neon_sentinel_is_allowed();
        Nv16StripeJob job = {
            .cube      = 0,
            .cache     = (uint32_t *)(void *)ctx->exact.slab.cpu,
            .src_y     = src_y,
            .src_uv    = src_uv,
            .dst_y     = dst_y,
            .dst_uv    = dst_uv,
            .width     = width,
            .y_stride  = y_stride,
            .uv_stride = uv_stride,
            .use_neon  = use_neon
        };
        int undrained = 0;
        uint32_t stripe = height >= 256u ? 32u : (height >= 32u ? 16u : height);
        if (height >= 32u) {
            (void)v71r7_smp_ensure_started();
            undrained = v71r7_smp_run_stripes_copy(FX_Z8_LUT_HELPER_JPEG, height, stripe,
                                                   nv16_stripe_cb, &job, sizeof(job),
                                                   FX_Z8_HB_JPEG_LANE0);
        } else {
            nv16_stripe_cb(&job, 0u, height, 0u);
        }
        if (use_neon) {
            __atomic_fetch_add(&ctx->stats.nv16_neon_calls, 1u, __ATOMIC_RELAXED);
        } else {
            __atomic_fetch_add(&ctx->stats.nv16_scalar_calls, 1u, __ATOMIC_RELAXED);
        }
        rc = undrained ? -2 : (v71r7_smp_is_pool_suspended() ? -1 : 1);
        goto out_unlock;
    }

    uint32_t *full = cache_words_4mib && cache_gen_inout
                         ? exact_pin(ctx, 0) : 0;
    if (!full) ensure_cache_gen(ctx, cache_words_4mib, cache_gen_inout,
                                __atomic_load_n(&ctx->generation, __ATOMIC_ACQUIRE), 0);
    if (v71r7_smp_is_pool_suspended()) {
        if (full) exact_drop(&ctx->exact);
        rc = -1;
        goto out_unlock;
    }
    int use_neon = v71r7_neon_sentinel_is_allowed();

    Nv16StripeJob job = {
        .cube      = full ? 0 : ctx->active_cube,
        .cache     = full ? full : cache_words_4mib,
        .src_y     = src_y,
        .src_uv    = src_uv,
        .dst_y     = dst_y,
        .dst_uv    = dst_uv,
        .width     = width,
        .y_stride  = y_stride,
        .uv_stride = uv_stride,
        .use_neon  = use_neon
    };

    /* Smaller 32-row stripes (~5 ms at 45MP) keep helper cancellation & prio-30 yields tight */
    int undrained = 0;
    uint32_t stripe = height >= 256u ? 32u : (height >= 32u ? 16u : height);
    if (height >= 32u) {
        (void)v71r7_smp_ensure_started();
        undrained = v71r7_smp_run_stripes_copy(FX_Z8_LUT_HELPER_JPEG, height, stripe,
                                               nv16_stripe_cb, &job, sizeof(job),
                                               FX_Z8_HB_JPEG_LANE0);
    } else {
        nv16_stripe_cb(&job, 0u, height, 0u);
    }

    if (use_neon) {
        __atomic_fetch_add(&ctx->stats.nv16_neon_calls, 1u, __ATOMIC_RELAXED);
    } else {
        __atomic_fetch_add(&ctx->stats.nv16_scalar_calls, 1u, __ATOMIC_RELAXED);
    }
    if (full) exact_drop(&ctx->exact);
    rc = undrained ? -2 : (v71r7_smp_is_pool_suspended() ? -1 : 1);

out_unlock:
    rw_read_unlock(ctx);
    return rc;
}

int v71r7_lut_apply_still_nv16(uint8_t *y, uint8_t *uv, uint32_t width, uint32_t height,
                               uint32_t y_stride, uint32_t uv_stride,
                               uint32_t *cache_words_4mib, uint32_t *cache_gen_inout)
{
    int rc = v71r7_lut_apply_still_nv16_oop(y, uv, 0u, 0u, y, uv, 0u, 0u,
                                            width, height, y_stride, uv_stride,
                                            cache_words_4mib, cache_gen_inout);
    return rc > 0 ? 1 : rc;
}

/* ---- NV12 (Layer 0 / Live) Stripe Worker Callback ---- */

typedef struct {
    const JpegCube *cube;
    uint32_t       *cache;
    Layer0Frame     frame;
    uint32_t        row_offset;
    int             use_neon;
    int             check_suspend;
} Nv12StripeJob;

_Static_assert(sizeof(Nv12StripeJob) <= V71R7_SMP_INLINE_CTX_BYTES,
               "Nv12StripeJob must fit in persistent heap V71r7SmpJob.ctx_storage");

static void nv12_stripe_cb(void *arg, uint32_t row_begin, uint32_t row_end, unsigned worker_idx)
{
    (void)worker_idx;
    const Nv12StripeJob *j = (const Nv12StripeJob *)arg;
    if (j->check_suspend && v71r7_smp_is_pool_suspended()) {
        return;
    }
    uint32_t r0 = j->row_offset + row_begin;
    uint32_t r1 = j->row_offset + row_end;
    if (j->cache) {
        if (j->use_neon) {
            layer0_grade_nv12_planes_neon(j->cube, j->cache, &j->frame, r0, r1);
        } else {
            layer0_grade_nv12_planes(j->cube, j->cache, &j->frame, r0, r1);
        }
    } else {
        /* Cacheless safety fallback for degenerate callers passing NULL cache */
        size_t y_s  = j->frame.dst_y_stride  ? j->frame.dst_y_stride  : j->frame.width;
        size_t uv_s = j->frame.dst_uv_stride ? j->frame.dst_uv_stride : j->frame.width;
        for (uint32_t r = r0 & ~1u; r < (r1 & ~1u); r += 2u) {
            uint8_t *y0 = j->frame.dst_y  + (size_t)r * y_s;
            uint8_t *y1 = y0 + y_s;
            uint8_t *uv = j->frame.dst_uv + (size_t)(r >> 1) * uv_s;
            for (uint32_t x = 0u; x < j->frame.width; x += 2u) {
                JpegCubeChroma off = jpeg_cube_chroma(uv[x], uv[x + 1u]);
                uint32_t s00 = jpeg_cube_sample(j->cube, y0[x], off);
                uint32_t s01 = jpeg_cube_sample(j->cube, y0[x + 1u], off);
                uint32_t s10 = jpeg_cube_sample(j->cube, y1[x], off);
                uint32_t s11 = jpeg_cube_sample(j->cube, y1[x + 1u], off);
                y0[x]      = (uint8_t)s00;
                y0[x + 1u] = (uint8_t)s01;
                y1[x]      = (uint8_t)s10;
                y1[x + 1u] = (uint8_t)s11;
                unsigned cb = (unsigned)(uint8_t)(s00 >> 8)  + (uint8_t)(s01 >> 8) +
                              (unsigned)(uint8_t)(s10 >> 8)  + (uint8_t)(s11 >> 8);
                unsigned cr = (unsigned)(uint8_t)(s00 >> 16) + (uint8_t)(s01 >> 16) +
                              (unsigned)(uint8_t)(s10 >> 16) + (uint8_t)(s11 >> 16);
                uv[x]      = (uint8_t)((cb + 2u) >> 2);
                uv[x + 1u] = (uint8_t)((cr + 2u) >> 2);
            }
        }
    }
}

int v71r7_lut_apply_nv12_rows(uint8_t *y, uint8_t *uv,
                              uint32_t width, uint32_t height,
                              uint32_t y_stride, uint32_t uv_stride,
                              uint32_t *cache_4mib, uint32_t *cache_gen_inout,
                              uint32_t first_row, uint32_t end_row,
                              int use_smp)
{
    if (!v71r7_lut_is_enabled_for(V71R7_LUT_STAGE_PREVIEW | V71R7_LUT_STAGE_LIVE)) {
        return 0;
    }
    if (!y || !uv || width < 2u || height < 2u ||
        ((width | height) & 1u) != 0u ||
        y_stride < width || uv_stride < width) {
        return 0;
    }
    LutCoreCtx *ctx = lut_ctx_get();
    if (!ctx || !rw_read_lock(ctx)) {
        return 0;
    }
    if (!ctx->active || (!ctx->active_cube && !lut_large_ready(ctx))) {
        rw_read_unlock(ctx);
        return 0;
    }

    first_row &= ~1u;
    if (end_row > height) {
        end_row = height;
    }
    end_row &= ~1u;
    if (first_row >= end_row) {
        rw_read_unlock(ctx);
        return 1;
    }

    ensure_cache_gen(ctx, cache_4mib, cache_gen_inout,
                     __atomic_load_n(&ctx->generation, __ATOMIC_ACQUIRE), 1);
    int use_neon = v71r7_neon_sentinel_is_allowed();
    uint32_t span = end_row - first_row;

    Nv12StripeJob job = {
        .cube          = ctx->active_cube,
        .cache         = cache_4mib,
        .frame         = {
            .src_y = y, .src_uv = uv,
            .dst_y = y, .dst_uv = uv,
            .width = width, .height = height,
            .src_y_stride = y_stride, .src_uv_stride = uv_stride,
            .dst_y_stride = y_stride, .dst_uv_stride = uv_stride
        },
        .row_offset    = first_row,
        .use_neon      = use_neon,
        .check_suspend = use_smp ? 1 : 0
    };

    /* NV12 stripes MUST have even row boundaries so 2x2 chroma quads never split!
     * V71.7-r25: 16-row stripes (down from 32) cut SMP tail-straggler / CPU2 AF-C preemption
     * stall in half while keeping atomic fetch-add overhead negligible (< 1 us/frame). */
    uint32_t stripe = span >= 64u ? 16u : (span >= 16u ? 8u : span);
    stripe &= ~1u;
    if (stripe < 2u) {
        stripe = 2u;
    }

    int undrained_quar = 0;
    if (use_smp && span > stripe) {
        (void)v71r7_smp_ensure_started();
        /* use_smp == 2 (Live Photo worker) passes FX_Z8_HB_COUNT so it never clobbers
         * Layer 0's FX_Z8_HB_REAR_STEP heartbeat slot when running concurrently! */
        unsigned hb_slot = (use_smp == 2) ? FX_Z8_HB_COUNT : FX_Z8_HB_REAR_STEP;
        undrained_quar = v71r7_smp_run_stripes_copy(FX_Z8_LUT_HELPER_REAR, span, stripe,
                                                    nv12_stripe_cb, &job, sizeof(job),
                                                    hb_slot);
    } else {
        nv12_stripe_cb(&job, 0u, span, 0u);
    }

    if (first_row == 0u) {
        if (use_neon) {
            __atomic_fetch_add(&ctx->stats.nv12_neon_calls, 1u, __ATOMIC_RELAXED);
        } else {
            __atomic_fetch_add(&ctx->stats.nv12_scalar_calls, 1u, __ATOMIC_RELAXED);
        }
    }

    rw_read_unlock(ctx);
    return undrained_quar ? -2 : 1;
}

typedef struct {
    const JpegCube *cube;
    uint32_t       *cache;
    Layer0Frame     frame;
    uint32_t        row_offset;
    int             use_neon;
    int             check_suspend;
    const int8_t   *grain_tile512x256;
} Nv12GrainStripeJob;

_Static_assert(sizeof(Nv12GrainStripeJob) <= V71R7_SMP_INLINE_CTX_BYTES,
               "Nv12GrainStripeJob must fit in persistent heap V71r7SmpJob.ctx_storage");

LUT_GRAIN_API_SECTION
static void nv12_grain_stripe_cb(void *arg, uint32_t row_begin, uint32_t row_end,
                                 unsigned worker_idx)
{
    (void)worker_idx;
    const Nv12GrainStripeJob *j = (const Nv12GrainStripeJob *)arg;
    if (j->check_suspend && v71r7_smp_is_pool_suspended()) {
        return;
    }
    uint32_t r0 = j->row_offset + row_begin;
    uint32_t r1 = j->row_offset + row_end;
    if (j->use_neon) {
        layer0_grade_nv12_planes_neon_grain(j->cube, j->cache, &j->frame,
                                            r0, r1, j->grain_tile512x256);
    } else {
        layer0_grade_nv12_planes_grain(j->cube, j->cache, &j->frame,
                                       r0, r1, j->grain_tile512x256);
    }
}

LUT_GRAIN_API_SECTION
int v71r7_lut_apply_nv12_rows_grain(uint8_t *y, uint8_t *uv,
                                    uint32_t width, uint32_t height,
                                    uint32_t y_stride, uint32_t uv_stride,
                                    uint32_t *cache_4mib, uint32_t *cache_gen_inout,
                                    uint32_t first_row, uint32_t end_row,
                                    int use_smp,
                                    const int8_t *grain_tile512x256)
{
    if (!grain_tile512x256) {
        return v71r7_lut_apply_nv12_rows(y, uv, width, height,
                                         y_stride, uv_stride,
                                         cache_4mib, cache_gen_inout,
                                         first_row, end_row, use_smp);
    }
    if (!v71r7_lut_is_enabled_for(V71R7_LUT_STAGE_PREVIEW | V71R7_LUT_STAGE_LIVE)) {
        return 0;
    }
    if (!y || !uv || !cache_4mib || !cache_gen_inout ||
        width < 2u || height < 2u ||
        ((width | height) & 1u) != 0u ||
        y_stride < width || uv_stride < width) {
        return 0;
    }
    LutCoreCtx *ctx = lut_ctx_get();
    if (!ctx || !rw_read_lock(ctx)) {
        return 0;
    }
    if (!ctx->active || (!ctx->active_cube && !lut_large_ready(ctx))) {
        rw_read_unlock(ctx);
        return 0;
    }

    first_row &= ~1u;
    if (end_row > height) {
        end_row = height;
    }
    end_row &= ~1u;
    if (first_row >= end_row) {
        rw_read_unlock(ctx);
        return 1;
    }

    ensure_cache_gen(ctx, cache_4mib, cache_gen_inout,
                     __atomic_load_n(&ctx->generation, __ATOMIC_ACQUIRE), 1);
    int use_neon = v71r7_neon_sentinel_is_allowed();
    uint32_t span = end_row - first_row;

    Nv12GrainStripeJob job = {
        .cube      = ctx->active_cube,
        .cache     = cache_4mib,
        .frame     = {
            .src_y = y, .src_uv = uv,
            .dst_y = y, .dst_uv = uv,
            .width = width, .height = height,
            .src_y_stride = y_stride, .src_uv_stride = uv_stride,
            .dst_y_stride = y_stride, .dst_uv_stride = uv_stride
        },
        .row_offset = first_row,
        .use_neon = use_neon,
        .check_suspend = use_smp ? 1 : 0,
        .grain_tile512x256 = grain_tile512x256
    };

    uint32_t stripe = span >= 64u ? 16u : (span >= 16u ? 8u : span);
    stripe &= ~1u;
    if (stripe < 2u) {
        stripe = 2u;
    }

    int undrained_quar = 0;
    if (use_smp && span > stripe) {
        (void)v71r7_smp_ensure_started();
        unsigned hb_slot = (use_smp == 2) ? FX_Z8_HB_COUNT : FX_Z8_HB_REAR_STEP;
        undrained_quar = v71r7_smp_run_stripes_copy(FX_Z8_LUT_HELPER_REAR, span, stripe,
                                                    nv12_grain_stripe_cb, &job, sizeof(job),
                                                    hb_slot);
    } else {
        nv12_grain_stripe_cb(&job, 0u, span, 0u);
    }

#if defined(__aarch64__) && !defined(V71R7_HOST_TEST)
    /* Complete caller-core Y dc cvac before returning. SMP helpers execute
     * their own DSB before publishing PARKED, so both cores' Y rows are clean
     * to PoC even when this API is called outside Layer 0. */
    __asm__ volatile("dsb sy" ::: "memory");
#endif

    if (first_row == 0u) {
        if (use_neon) {
            __atomic_fetch_add(&ctx->stats.nv12_neon_calls, 1u, __ATOMIC_RELAXED);
        } else {
            __atomic_fetch_add(&ctx->stats.nv12_scalar_calls, 1u, __ATOMIC_RELAXED);
        }
    }

    rw_read_unlock(ctx);
    return undrained_quar ? -2 : 1;
}

/* ---- V71.7-r11 4 MiB Pre-Filled Direct-Lookup 64x64x256 YCbCr LUT Builder ---- */

typedef struct {
    const JpegCube *cube;
    const uint32_t *exact;
    uint32_t       *table;
    uint32_t        cr_offset;
} DirectLutBuildJob;

_Static_assert(sizeof(DirectLutBuildJob) <= V71R7_SMP_INLINE_CTX_BYTES,
               "DirectLutBuildJob must fit in persistent heap V71r7SmpJob.ctx_storage");

static void direct_lut_build_cb(void *arg, uint32_t cr_begin, uint32_t cr_end,
                                unsigned worker_idx)
{
    (void)worker_idx;
    if (v71r7_smp_is_pool_suspended()) {
        return;
    }
    const DirectLutBuildJob *j = (const DirectLutBuildJob *)arg;
    if (j->exact) {
        exact_fill_direct_4mib(j->exact, j->table,
                               j->cr_offset + cr_begin, j->cr_offset + cr_end);
    } else {
        layer0_fill_direct_4mib(j->cube, j->table,
                                j->cr_offset + cr_begin, j->cr_offset + cr_end);
    }
}

int v71r7_lut_build_direct_4mib_rows(uint32_t *table_4mib, uint32_t expected_gen,
                                     uint32_t first_cr, uint32_t end_cr, int use_smp)
{
    if (!table_4mib) {
        return 0;
    }
    LutCoreCtx *ctx = lut_ctx_get();
    if (!ctx || !rw_read_lock(ctx)) {
        return 0;
    }
    if (!ctx->active || (!ctx->active_cube && !lut_large_ready(ctx))) {
        rw_read_unlock(ctx);
        return 0;
    }
    if (expected_gen != 0u &&
        __atomic_load_n(&ctx->generation, __ATOMIC_ACQUIRE) != expected_gen) {
        rw_read_unlock(ctx);
        return 0;
    }
    if (end_cr > 64u) {
        end_cr = 64u;
    }
    if (first_cr >= end_cr) {
        rw_read_unlock(ctx);
        return 1;
    }

    uint32_t span = end_cr - first_cr;
    int undrained_quar = 0;
    const uint32_t *exact = (!ctx->active_cube && lut_large_ready(ctx) &&
                             ctx->exact.slab.cpu)
                                ? (const uint32_t *)(const void *)ctx->exact.slab.cpu
                                : 0;
    /* V71.7-r18: Layer 0 calls us in 4-slice chunks (cr += 4). Lower SMP gate from 8 -> 4
     * with stripe=2 for 4-slice chunks so post-burst 4 MiB LUT rebuild runs 2x faster on SMP! */
    if (use_smp && span >= 4u) {
        DirectLutBuildJob job = {
            .cube      = ctx->active_cube,
            .exact     = exact,
            .table     = table_4mib,
            .cr_offset = first_cr
        };
        uint32_t stripe = (span >= 8u) ? 4u : 2u;
        unsigned hb_slot = (use_smp == 2) ? FX_Z8_HB_COUNT : FX_Z8_HB_REAR_STEP;
        (void)v71r7_smp_ensure_started();
        undrained_quar = v71r7_smp_run_stripes_copy(FX_Z8_LUT_HELPER_REAR, span, stripe,
                                                    direct_lut_build_cb, &job, sizeof(job),
                                                    hb_slot);
    } else {
        if (exact) {
            exact_fill_direct_4mib(exact, table_4mib, first_cr, end_cr);
        } else {
            layer0_fill_direct_4mib(ctx->active_cube, table_4mib, first_cr, end_cr);
        }
    }

    rw_read_unlock(ctx);
    return undrained_quar ? -2 : 1;
}

int v71r7_lut_apply_nv12(uint8_t *y, uint8_t *uv, uint32_t width, uint32_t height,
                         uint32_t y_stride, uint32_t uv_stride,
                         uint32_t *cache_words_4mib, uint32_t *cache_gen_inout,
                         int use_smp)
{
    return v71r7_lut_apply_nv12_rows(y, uv, width, height, y_stride, uv_stride,
                                     cache_words_4mib, cache_gen_inout,
                                     0u, height, use_smp);
}

/* ---- V71.7-r10 Warm-stp / stnp + Balanced 2-Core SMP (CPU2+CPU1) Plane Copy ---- */

typedef struct {
    uint8_t       *dst;
    const uint8_t *src;
    uint32_t       width;
    int            do_dc_ivac;
} CopyPlaneStripeJob;

_Static_assert(sizeof(CopyPlaneStripeJob) <= V71R7_SMP_INLINE_CTX_BYTES,
               "CopyPlaneStripeJob must fit in persistent heap V71r7SmpJob.ctx_storage");

static void copy_plane_stripe_cb(void *arg, uint32_t row_begin, uint32_t row_end,
                                 unsigned worker_idx)
{
    (void)worker_idx;
    if (v71r7_smp_is_pool_suspended()) {
        return;
    }
    const CopyPlaneStripeJob *j = (const CopyPlaneStripeJob *)arg;
    size_t off = (size_t)row_begin * (size_t)j->width;
    size_t len = (size_t)(row_end - row_begin) * (size_t)j->width;
    layer0_copy_plane_neon(j->dst + off, j->src + off, len, j->do_dc_ivac);
}

void v71r7_copy_plane_smp(uint8_t *dst, const uint8_t *src,
                          uint32_t width, uint32_t rows,
                          int do_dc_ivac, int use_smp)
{
    if (!dst || !src || width == 0u || rows == 0u) {
        return;
    }
    uint64_t total_bytes = (uint64_t)width * (uint64_t)rows;
    int use_neon = v71r7_neon_sentinel_is_allowed();

    if (use_smp && use_neon && rows >= 64u && total_bytes >= UINT64_C(131072) &&
        (width & 63u) == 0u && (((uintptr_t)src | (uintptr_t)dst) & 63u) == 0u) {
        CopyPlaneStripeJob job = {
            .dst        = dst,
            .src        = src,
            .width      = width,
            .do_dc_ivac = do_dc_ivac
        };
        /* V71.7-r13: 128-row stripes (64 when rows <= 128) enable dynamic work-stealing
         * on 2 clean cores (CPU2+CPU1) so CPU1 preemption never stalls CPU2 on a giant
         * half-plane stripe (4 stripes per 432-row EVF chunk, low barrier overhead). */
        uint32_t stripe_rows = (rows <= 128u) ? 64u : 128u;
        unsigned hb_slot = (use_smp == 2) ? FX_Z8_HB_COUNT : FX_Z8_HB_REAR_STEP;
        (void)v71r7_smp_ensure_started();
        (void)v71r7_smp_run_stripes_copy(FX_Z8_LUT_HELPER_REAR, rows, stripe_rows,
                                         copy_plane_stripe_cb, &job, sizeof(job),
                                         hb_slot);
        return;
    }

    if (use_neon) {
        layer0_copy_plane_neon(dst, src, (size_t)total_bytes, do_dc_ivac);
    } else {
#if !defined(V71R7_HOST_TEST) && defined(__aarch64__)
        if (do_dc_ivac & 1) {
            uintptr_t p = (uintptr_t)src & ~(uintptr_t)63u;
            uintptr_t end_p = ((uintptr_t)src + (size_t)total_bytes + 63u) & ~(uintptr_t)63u;
            for (; p < end_p; p += 64u) {
                __asm__ volatile("dc ivac, %0" :: "r"(p) : "memory");
            }
            __asm__ volatile("dsb sy" ::: "memory");
        }
#endif
        memcpy(dst, src, (size_t)total_bytes);
    }
}

/* ---- V71.7-r7 528 KiB L2-Resident Pre-Baked 64x64x33 YCbCr 3D LUT (Host Test Only in r8) ---- */
#ifdef V71R7_HOST_TEST

typedef struct {
    const JpegCube *cube;
    uint32_t       *table;
} BakedLutBuildJob;

_Static_assert(sizeof(BakedLutBuildJob) <= V71R7_SMP_INLINE_CTX_BYTES,
               "BakedLutBuildJob must fit in persistent heap V71r7SmpJob.ctx_storage");

static void baked_lut_build_cb(void *arg, uint32_t cr_begin, uint32_t cr_end, unsigned worker_idx)
{
    (void)worker_idx;
    const BakedLutBuildJob *j = (const BakedLutBuildJob *)arg;
    layer0_bake_ycbcr_64x64x33(j->cube, j->table, cr_begin, cr_end);
}

typedef struct {
    const uint32_t *table;
    Layer0Frame     frame;
    int             use_neon;
    int             check_suspend;
} Nv12BakedStripeJob;

_Static_assert(sizeof(Nv12BakedStripeJob) <= V71R7_SMP_INLINE_CTX_BYTES,
               "Nv12BakedStripeJob must fit in persistent heap V71r7SmpJob.ctx_storage");

static void nv12_baked_stripe_cb(void *arg, uint32_t row_begin, uint32_t row_end, unsigned worker_idx)
{
    (void)worker_idx;
    const Nv12BakedStripeJob *j = (const Nv12BakedStripeJob *)arg;
    if (j->check_suspend) {
        const V71r7DramAnchor *anc = v71r7_anchor();
        if (__atomic_load_n(&anc->magic, __ATOMIC_ACQUIRE) == V71R7_ANCHOR_MAGIC &&
            (__atomic_load_n(&anc->flags, __ATOMIC_ACQUIRE) & V71R7_ANCHOR_FLAG_POOL_SUSPENDED)) {
            return;
        }
    }
    if (j->use_neon) {
        layer0_grade_nv12_baked_neon(j->table, &j->frame, row_begin, row_end);
    } else {
        layer0_grade_nv12_baked(j->table, &j->frame, row_begin, row_end);
    }
}

int v71r7_lut_apply_nv12_baked(uint8_t *y, uint8_t *uv, uint32_t width, uint32_t height,
                               uint32_t y_stride, uint32_t uv_stride,
                               uint32_t *baked_table_528k, uint32_t *baked_gen_inout,
                               int use_smp)
{
    if (!baked_table_528k || !baked_gen_inout) {
        return v71r7_lut_apply_nv12(y, uv, width, height, y_stride, uv_stride,
                                    0, 0, use_smp);
    }
    if (!v71r7_lut_is_enabled_for(V71R7_LUT_STAGE_PREVIEW | V71R7_LUT_STAGE_LIVE)) {
        return 0;
    }
    if (!y || !uv || width < 2u || height < 2u ||
        ((width | height) & 1u) != 0u ||
        y_stride < width || uv_stride < width) {
        return 0;
    }
    LutCoreCtx *ctx = lut_ctx_get();
    if (!ctx || !rw_read_lock(ctx)) {
        return 0;
    }
    if (!ctx->active || !ctx->active_cube) {
        rw_read_unlock(ctx);
        return 0;
    }

    uint32_t cur_gen = __atomic_load_n(&ctx->generation, __ATOMIC_ACQUIRE);
    unsigned hb_slot = (use_smp == 2) ? FX_Z8_HB_COUNT : FX_Z8_HB_REAR_STEP;

    if (__atomic_load_n(baked_gen_inout, __ATOMIC_ACQUIRE) != cur_gen) {
        __atomic_store_n(baked_gen_inout, 0u, __ATOMIC_RELEASE);
        BakedLutBuildJob bjob = { .cube = ctx->active_cube, .table = baked_table_528k };
        if (use_smp) {
            (void)v71r7_smp_ensure_started();
            int bquar = v71r7_smp_run_stripes_copy(FX_Z8_LUT_HELPER_REAR,
                                                   LAYER0_BAKED_CHROMA, 4u,
                                                   baked_lut_build_cb, &bjob, sizeof(bjob),
                                                   hb_slot);
            if (bquar) {
                rw_read_unlock(ctx);
                return -2;
            }
        } else {
            baked_lut_build_cb(&bjob, 0u, LAYER0_BAKED_CHROMA, 0u);
        }
        __atomic_store_n(baked_gen_inout, cur_gen, __ATOMIC_RELEASE);
        __atomic_fetch_add(&ctx->stats.cache_clears, 1u, __ATOMIC_RELAXED);
    }

    int use_neon = v71r7_neon_sentinel_is_allowed();
    Nv12BakedStripeJob job = {
        .table         = baked_table_528k,
        .frame         = {
            .src_y = y, .src_uv = uv,
            .dst_y = y, .dst_uv = uv,
            .width = width, .height = height,
            .src_y_stride = y_stride, .src_uv_stride = uv_stride,
            .dst_y_stride = y_stride, .dst_uv_stride = uv_stride
        },
        .use_neon      = use_neon,
        .check_suspend = use_smp ? 1 : 0
    };

    /* 32-row stripes cut SMP dispatch overhead in half while keeping < 0.15 ms cancel latency */
    uint32_t stripe = height >= 128u ? 32u : (height >= 16u ? 8u : height);
    stripe &= ~1u;
    if (stripe < 2u) {
        stripe = 2u;
    }

    int undrained_quar = 0;
    if (use_smp && height > stripe) {
        (void)v71r7_smp_ensure_started();
        undrained_quar = v71r7_smp_run_stripes_copy(FX_Z8_LUT_HELPER_REAR, height, stripe,
                                                    nv12_baked_stripe_cb, &job, sizeof(job),
                                                    hb_slot);
    } else {
        nv12_baked_stripe_cb(&job, 0u, height, 0u);
    }

    if (use_neon) {
        __atomic_fetch_add(&ctx->stats.nv12_neon_calls, 1u, __ATOMIC_RELAXED);
    } else {
        __atomic_fetch_add(&ctx->stats.nv12_scalar_calls, 1u, __ATOMIC_RELAXED);
    }

    rw_read_unlock(ctx);
    return undrained_quar ? -2 : 1;
}
#endif /* V71R7_HOST_TEST */

void v71r7_lut_runtime_get_stats(V71r7LutRuntimeStats *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof(*out));
    LutCoreCtx *ctx = lut_ctx_get();
    if (!ctx) {
        return;
    }
    out->prepare_ok_cnt   = __atomic_load_n(&ctx->stats.prepare_ok_cnt, __ATOMIC_RELAXED);
    out->prepare_fail_cnt = __atomic_load_n(&ctx->stats.prepare_fail_cnt, __ATOMIC_RELAXED);
    out->nv16_neon_calls  = __atomic_load_n(&ctx->stats.nv16_neon_calls, __ATOMIC_RELAXED);
    out->nv16_scalar_calls= __atomic_load_n(&ctx->stats.nv16_scalar_calls, __ATOMIC_RELAXED);
    out->nv16_xm6_calls   = __atomic_load_n(&ctx->stats.nv16_xm6_calls, __ATOMIC_RELAXED);
    out->nv12_neon_calls  = __atomic_load_n(&ctx->stats.nv12_neon_calls, __ATOMIC_RELAXED);
    out->nv12_scalar_calls= __atomic_load_n(&ctx->stats.nv12_scalar_calls, __ATOMIC_RELAXED);
    out->cache_clears     = __atomic_load_n(&ctx->stats.cache_clears, __ATOMIC_RELAXED);
}

#ifdef V71R7_HOST_TEST
int v71r7_lut_host_exact_slab_live(void)
{
    LutCoreCtx *ctx = lut_ctx_get();
    return ctx && ctx->exact.slab.cpu != 0;
}

void v71r7_lut_runtime_shutdown_for_test(void)
{
    v71r7_smp_stop();
    v71r7_lut_clear_active();
    V71r7DramAnchor *anchor = v71r7_anchor();
    LutCoreCtx *ctx = (LutCoreCtx *)__atomic_exchange_n(&anchor->lut_core_ctx, (void *)0,
                                                        __ATOMIC_ACQ_REL);
    if (ctx) {
        lut_drain_retired_cubes(ctx, 1);
        if (ctx->active_cube) {
            lut_cube_free(ctx->active_cube);
        }
        LutLargeCtx *lg = lut_large_get(ctx);
        if (lg) {
            lut_heap_free(lg);
        }
        lut_heap_free(ctx);
    }
}
#endif
