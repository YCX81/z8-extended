/* SPDX-License-Identifier: GPL-3.0-only
 * Whole-shot 6-slot NV16 Native Photo Coordinator for Z8 FilmSim WLM.
 * Native sources and NEF RAW are strictly zero-touch.
 * Freestanding C11, scalar-only (-mgeneral-regs-only), zero malloc, zero .data/.bss.
 */
#include "z8_native_filmsim_photo.h"
#include "z8_native_photo_platform.h"
#include "z8_zf_grain_kernels.h"
#include "z8_xm6_bridge.h"
#include "z8_filmsim_stages.h"
#include "z8_nfsp_probe.h"
#include <string.h>

#if !defined(FILMSIM_HOST_TEST) && !defined(V71R7_HOST_TEST)
extern const struct z8_xm6_bridge *filmsim_runtime_xm6_bridge(void);
#endif

#if defined(__aarch64__) && defined(__ELF__) && !defined(FILMSIM_HOST_TEST) && !defined(V71R7_HOST_TEST)
#define Z8_NFSP_COLD_SECT __attribute__((section(".r463_ext")))
#define Z8_NFSP_FV_SECT   __attribute__((section(".ext_menu.nfsp")))
#define Z8_NFSP_LUT_SECT  __attribute__((section(".reserve_slot_a.lut_handoff"),noinline,minsize))
#define Z8_NFSP_AUX_SECT  __attribute__((section(".face_ux.text.photo_log"),noinline,minsize))
#define Z8_NFSP_PIPE_SECT __attribute__((section(".face_reid_p0.text.photo_pipe"),noinline,minsize))
#define Z8_NFSP_NEW_PIPE_TEXT __attribute__((section(".nfsp_pipe"),noinline))
#define Z8_NFSP_CLEAN_SECT
#define Z8_NFSP_B_SECT
#define Z8_NFSP_C_SECT
extern void filmsim_runtime_record_hif_tap(uint16_t width, uint16_t height,
                                           const uint8_t y32[32], const uint8_t uv32[32]);
#define Z8_NFSP_HAS_HIF_TAP 1
#else
#define Z8_NFSP_COLD_SECT
#define Z8_NFSP_FV_SECT
#define Z8_NFSP_LUT_SECT
#define Z8_NFSP_AUX_SECT
#define Z8_NFSP_PIPE_SECT
#define Z8_NFSP_NEW_PIPE_TEXT
#define Z8_NFSP_CLEAN_SECT
#define Z8_NFSP_B_SECT
#define Z8_NFSP_C_SECT
#define Z8_NFSP_HAS_HIF_TAP 0
#endif

#if !defined(FILMSIM_HOST_TEST) || defined(V71R7_HOST_TEST)
#include "v71r7_lut_abi.h"
#include "lut_runtime.h"
#define NFSP_HAS_V71R7_LUT 1
#else
#define NFSP_HAS_V71R7_LUT 0
struct V71r7StillTable;
#define FX_Z8_FLIGHT_JPEG_MAIN_ENTER  1u
#define FX_Z8_FLIGHT_JPEG_GRADE_START 3u
#define FX_Z8_FLIGHT_JPEG_GRADE_DONE  4u
#define FX_Z8_FLIGHT_JPEG_FALLBACK    7u
#define FX_Z8_STAGE_JPEG_GRADE        3u
#define FX_Z8_STAGE_JPEG_CACHE_MAINT  5u
#define FX_Z8_STAGE_JPEG_XM6          8u
#endif

static inline int nfsp_lut_is_active(uint32_t *gen_out)
{
#if NFSP_HAS_V71R7_LUT
    return v71r7_lut_is_active_for(V71R7_LUT_STAGE_STILL, gen_out);
#else
    if (gen_out) *gen_out = 0u;
    return 0;
#endif
}

static inline int nfsp_xm6_is_hung_dma(int rc, const struct z8_xm6_bridge *xm6)
{
    if (rc == Z8_XM6_STILL_HUNG_DMA) {
        return 1;
    }
    if (rc == Z8_XM6_STILL_FALLBACK_DIRTY && xm6 &&
        __atomic_load_n(&xm6->still_hung_dma, __ATOMIC_ACQUIRE) != 0u) {
        return 1;
    }
    return 0;
}

static inline int nfsp_lut_apply_still_nv16(uint8_t *y, uint8_t *uv,
                                            uint32_t width, uint32_t height,
                                            uint32_t y_stride, uint32_t uv_stride,
                                            uint32_t *cache_4mib, uint32_t *cache_gen_inout,
                                            const struct V71r7StillTable *table)
{
#if NFSP_HAS_V71R7_LUT
    if (table) return v71r7_lut_still_inplace(table, y, uv, width, height, y_stride, uv_stride,
                                              cache_4mib);
    return v71r7_lut_apply_still_nv16(y, uv, width, height, y_stride, uv_stride,
                                      cache_4mib, cache_gen_inout);
#else
    (void)table;
    (void)y; (void)uv; (void)width; (void)height;
    (void)y_stride; (void)uv_stride; (void)cache_4mib; (void)cache_gen_inout;
    return 0;
#endif
}

static inline int nfsp_neon_allowed(void)
{
#if NFSP_HAS_V71R7_LUT
    return v71r7_neon_sentinel_is_allowed();
#else
    return 1;
#endif
}

static inline void nfsp_flight(uint16_t ev, uint16_t cf, uint32_t a, uint32_t b, uint32_t c)
{
#if NFSP_HAS_V71R7_LUT
    v71r7_flight_record(ev, cf, a, b, c);
#else
    (void)ev; (void)cf; (void)a; (void)b; (void)c;
#endif
}

static inline void nfsp_hb_enter(unsigned stage, uint32_t cap_num, uint32_t aux)
{
#if NFSP_HAS_V71R7_LUT
    v71r7_heartbeat_enter(FX_Z8_HB_JPEG_LANE0, stage, cap_num, aux);
#else
    (void)stage; (void)cap_num; (void)aux;
#endif
}

static inline void nfsp_hb_progress(void)
{
#if NFSP_HAS_V71R7_LUT
    v71r7_heartbeat_progress(FX_Z8_HB_JPEG_LANE0);
#endif
}

static inline void nfsp_hb_idle(void)
{
#if NFSP_HAS_V71R7_LUT
    v71r7_heartbeat_idle(FX_Z8_HB_JPEG_LANE0);
#endif
}

static inline int nfsp_frame_take(int *held_out)
{
    *held_out = 0;
#if NFSP_HAS_V71R7_LUT
    FxZ8LutIoGate *gate = v71r7_io_gate();
    uint32_t epoch = fx_z8_lut_io_epoch(gate);
    if (epoch != 0u) {
        if (fx_z8_lut_frame_take(gate, epoch)) {
            *held_out = 1;
            return 1;
        }
        return 0;
    }
    uint64_t st = __atomic_load_n(&gate->state, __ATOMIC_ACQUIRE);
    if (st & (FX_Z8_LUT_IO_STOPPED | FX_Z8_LUT_IO_EARLY_OFF)) {
        return 0;
    }
#endif
    return 1;
}

static inline void nfsp_frame_drop(int *held)
{
#if NFSP_HAS_V71R7_LUT
    if (held && *held) {
        fx_z8_lut_frame_drop(v71r7_io_gate());
        *held = 0;
    }
#else
    if (held) *held = 0;
#endif
}

static uint32_t u32_le(const void *p)
{
    uint32_t v = 0u;
    memcpy(&v, p, 4u);
    return v;
}

static uint64_t u64_le(const void *p)
{
    uint64_t v = 0u;
    memcpy(&v, p, 8u);
    return v;
}

static void put64_le(void *p, uint64_t v)
{
    memcpy(p, &v, 8u);
}

static uint32_t phase_load(const struct z8_native_filmsim_photo *p)
{
    return __atomic_load_n(&p->phase, __ATOMIC_ACQUIRE);
}

static void lock_shot(struct z8_native_filmsim_photo *p)
{
    while (__atomic_exchange_n(&p->lock, 1u, __ATOMIC_ACQUIRE)) {
        if (p->ops.yield) {
            p->ops.yield(p->ops.context);
        }
    }
}

static int lock_shot_try(struct z8_native_filmsim_photo *p)
{
    uint32_t expected = 0u;
    return __atomic_compare_exchange_n(&p->lock, &expected, 1u, 0,
                                       __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

static void unlock_shot(struct z8_native_filmsim_photo *p)
{
    __atomic_store_n(&p->lock, 0u, __ATOMIC_RELEASE);
}

static void set_reason(struct z8_native_filmsim_photo *p, uint32_t why)
{
    uint32_t zero = 0u;
    __atomic_compare_exchange_n(&p->reason, &zero, why, 0,
                                __ATOMIC_RELAXED, __ATOMIC_RELAXED);
}

#define SOURCE_CLOSED  UINT32_C(0x80000000)
#define SOURCE_READERS UINT32_C(0x7fffffff)

struct source_reader {
    struct z8_native_filmsim_photo *p;
    uint64_t generation;
};

static uint64_t gen_load(const struct z8_native_filmsim_photo *p)
{
    return __atomic_load_n(&p->generation, __ATOMIC_ACQUIRE);
}

static Z8_NFSP_B_SECT int source_enter(struct z8_native_filmsim_photo *p, uint64_t g)
{
    int accepted = 0;
    lock_shot(p);
    uint32_t gate = __atomic_load_n(&p->source_gate, __ATOMIC_ACQUIRE);
    if (g && gen_load(p) == g && !(gate & SOURCE_CLOSED) &&
        (gate & SOURCE_READERS) != SOURCE_READERS && phase_load(p) != Z8_NFSP_IDLE) {
        __atomic_add_fetch(&p->source_gate, 1u, __ATOMIC_ACQ_REL);
        accepted = 1;
    }
    unlock_shot(p);
    return accepted;
}

static void source_leave(struct z8_native_filmsim_photo *p)
{
    __atomic_sub_fetch(&p->source_gate, 1u, __ATOMIC_RELEASE);
}

static void source_close(struct z8_native_filmsim_photo *p)
{
    __atomic_fetch_or(&p->source_gate, SOURCE_CLOSED, __ATOMIC_ACQ_REL);
}

static int source_drained(const struct z8_native_filmsim_photo *p)
{
    uint32_t gate = __atomic_load_n(&p->source_gate, __ATOMIC_ACQUIRE);
    return (gate & SOURCE_CLOSED) && !(gate & SOURCE_READERS);
}

static Z8_NFSP_B_SECT int rd_gen(struct z8_native_filmsim_photo *p, uint64_t g,
                  uint64_t a, void *d, size_t n)
{
    if (!a || a > UINT64_MAX - n || !source_enter(p, g)) {
        return 0;
    }
    int ok = p->ops.read(p->ops.context, a, d, n);
    source_leave(p);
    return ok;
}

static int rd(struct z8_native_filmsim_photo *p, uint64_t a, void *d, size_t n)
{
    return rd_gen(p, gen_load(p), a, d, n);
}

static int snapshot_read(void *o, uint64_t a, void *d, size_t n)
{
    struct source_reader *r = (struct source_reader *)o;
    return rd_gen(r->p, r->generation, a, d, n);
}

static __attribute__((noinline, minsize)) void nfsp_set_soft_cancel(struct z8_native_filmsim_photo *p)
{
    uint32_t expected = 0u;
    (void)__atomic_compare_exchange_n(&p->cancel, &expected, 1u, 0,
                                      __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
}

static inline __attribute__((always_inline)) int nfsp_cancel_blocks_engine(const struct z8_native_filmsim_photo *p)
{
    uint32_t c = __atomic_load_n(&p->cancel, __ATOMIC_ACQUIRE);
    return c >= 2u || (c != 0u && !p->committed);
}

static Z8_NFSP_FV_SECT int cancelled_cb(void *o)
{
    struct z8_native_filmsim_photo *p = (struct z8_native_filmsim_photo *)o;
    uint32_t ph = phase_load(p);
    if (ph == Z8_NFSP_COPY || ph == Z8_NFSP_PROCESS) {
        nfsp_hb_progress();
    }
    if (__atomic_load_n(&p->cancel, __ATOMIC_ACQUIRE)) {
        return 1;
    }
    if (p->ops.pool_valid && !p->ops.pool_valid(p->ops.context)) {
        /* A layout switch (Playback -> Menu) briefly invalidates Class 0x24.
         * With no block held yet the frame is still safe to requeue and must
         * not be poisoned as a POOL failure. Once memory is held, stop
         * immediately so no DMA touches a re-carved pool. */
        if (p->block_count != 0u) {
            set_reason(p, Z8_NFSP_POOL);
            nfsp_set_soft_cancel(p);
            return 1;
        }
        return 0;
    }
    /* V71.7-r18: Tighten cooperative time-slice yield from 16 ms -> 4 ms (3 ms under Live)
     * to prevent post-shutter frame bursts when 45MP still develop overlaps preview/playback. */
    if ((++p->yield_counter & 15u) == 0u && p->ops.yield) {
        if (p->ops.time_us) {
            uint32_t slice_us = 4000u;
            if (p->ops.should_defer && p->ops.should_defer(p->ops.context, UINT64_MAX)) {
                slice_us = 3000u;
            }
            uint32_t now32 = (uint32_t)p->ops.time_us(p->ops.context);
            if ((uint32_t)(now32 - p->yield_slice_us) >= slice_us) {
                p->ops.yield(p->ops.context);
                if (ph == Z8_NFSP_COPY || ph == Z8_NFSP_PROCESS) {
                    nfsp_hb_progress();
                }
                p->yield_slice_us = (uint32_t)p->ops.time_us(p->ops.context);
            }
        } else if ((p->yield_counter & 31u) == 0u) {
            p->ops.yield(p->ops.context);
            if (ph == Z8_NFSP_COPY || ph == Z8_NFSP_PROCESS) {
                nfsp_hb_progress();
            }
        }
    }
    return __atomic_load_n(&p->cancel, __ATOMIC_ACQUIRE) != 0u;
}

static void free_blocks(struct z8_native_filmsim_photo *p)
{
    while (p->block_count) {
        p->ops.release(p->ops.context, &p->blocks[--p->block_count]);
    }
    p->workspace = 0;
}

/* A resize hook can ask for the next clean arena only while blocked on
 * two occupied slots. A failed request, PLAY, or a timeout must leave
 * no parked block. The caller always withdraws before returning. */
Z8_NFSP_LUT_SECT uint64_t z8_nfsp_lut_waiter(struct z8_native_filmsim_photo *p,
                                              uint64_t withdraw)
{
    int release = 0;
    uint64_t held = 0;
    if (!p || (!withdraw && !nfsp_lut_is_active(0))) return 0;
    lock_shot(p);
    uint32_t ph = phase_load(p);
    if (!withdraw) {
        if (ph == Z8_NFSP_READY && !(p->hif_flags & Z8_NFSP_FLAG_LUT_WAITER) &&
            !nfsp_cancel_blocks_engine(p) &&
            p->last_stages_applied == Z8_FS_STAGE_LUT && p->cfg.raw_apply == Z8_RAW_APPLY_OFF &&
            (p->snapshot.quality == 0u || p->snapshot.quality == 3u) &&
            p->block_count == 1u && (p->blocks[0].used & Z8_NFSP_USED_CLEANED_BIT)) {
            __atomic_fetch_or(&p->hif_flags, Z8_NFSP_FLAG_LUT_WAITER, __ATOMIC_RELAXED);
            held = gen_load(p);
        }
    } else if ((ph == Z8_NFSP_READY || ph == Z8_NFSP_HANDOFF) && gen_load(p) == withdraw) {
        __atomic_fetch_and(&p->hif_flags, (uint8_t)~Z8_NFSP_FLAG_LUT_WAITER, __ATOMIC_RELAXED);
        if (ph == Z8_NFSP_HANDOFF) {
            __atomic_store_n(&p->phase, Z8_NFSP_RETIRING, __ATOMIC_RELEASE);
            release = 1;
        }
    }
    unlock_shot(p);
    if (release) {
        free_blocks(p);
        __atomic_store_n(&p->phase, Z8_NFSP_IDLE, __ATOMIC_RELEASE);
    }
    return held;
}

static Z8_NFSP_C_SECT void reap(struct z8_native_filmsim_photo *p)
{
    int should = 0;
    int to_quar = 0;
    lock_shot(p);
    uint32_t s = phase_load(p);
    if (p->retire && !p->active_engines && !p->cleanup_active &&
        !(__atomic_load_n(&p->source_gate, __ATOMIC_ACQUIRE) & SOURCE_READERS) &&
        (s == Z8_NFSP_READY || s == Z8_NFSP_BYPASS)) {
        if (p->poisoned >= Z8_NFSP_QUARANTINE_THRESHOLD) {
            to_quar = 1;
        } else if (p->committed &&
                   __atomic_load_n(&p->reason, __ATOMIC_RELAXED) != Z8_NFSP_ENGINE_ERROR) {
            /* Clean committed shot succeeded: reset consecutive engine-error counter. */
            p->poisoned = 0u;
            if (s == Z8_NFSP_READY && (p->hif_flags & Z8_NFSP_FLAG_LUT_WAITER) &&
                p->block_count == 1u && !nfsp_cancel_blocks_engine(p)) {
                /* No image or descriptor escapes. An explicit waiting resize
                 * may take only the storage after every consumer is done. */
                p->outer = p->context = p->metadata = 0u;
                p->workspace = 0;
                __atomic_store_n(&p->phase, Z8_NFSP_HANDOFF, __ATOMIC_RELEASE);
                unlock_shot(p);
                return;
            }
        }
        __atomic_store_n(&p->phase, Z8_NFSP_RETIRING, __ATOMIC_RELEASE);
        should = 1;
    }
    unlock_shot(p);
    if (should) {
        free_blocks(p);
        __atomic_store_n(&p->phase,
                         to_quar ? Z8_NFSP_QUARANTINE : Z8_NFSP_IDLE,
                         __ATOMIC_RELEASE);
    }
}

static Z8_NFSP_B_SECT void bypass(struct z8_native_filmsim_photo *p, uint32_t why)
{
    set_reason(p, why);
    z8_np_probe_bypass(p, why, z8_np_probe_now_us(p));
    free_blocks(p);
    if (p->ops.time_us) {
        p->finish_us = p->ops.time_us(p->ops.context);
    }
    __atomic_store_n(&p->source_reads_done, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&p->phase, Z8_NFSP_BYPASS, __ATOMIC_RELEASE);
    reap(p);
}

/* V71.7-r4 P1 Crash Fix #3: Quarantine Class 0x24 shadow blocks on un-drained XM6 Core 0
 * timeout so free_blocks() is NEVER called while DSP DMA may still write d->y_dma / d->uv_dma! */
static void quarantine_hung_dma(struct z8_native_filmsim_photo *p, uint32_t why)
{
    set_reason(p, why);
    if (p->ops.time_us) {
        p->finish_us = p->ops.time_us(p->ops.context);
    }
    lock_shot(p);
    p->poisoned = Z8_NFSP_QUARANTINE_THRESHOLD;
    __atomic_store_n(&p->source_reads_done, 1u, __ATOMIC_RELEASE);
    __atomic_store_n(&p->phase, Z8_NFSP_QUARANTINE, __ATOMIC_RELEASE);
    unlock_shot(p);
}

Z8_NFSP_CLEAN_SECT void z8_nfsp_init(struct z8_native_filmsim_photo *p, const struct z8_nfsp_ops *ops)
{
    if (!p) {
        return;
    }
    memset(p, 0, sizeof(*p));
    if (ops) {
        p->ops = *ops;
    }
}

Z8_NFSP_LUT_SECT int z8_nfsp_begin(struct z8_native_filmsim_photo *p, uint64_t ctx,
                                   const Z8FilmSimConfig *cfg, uint32_t shot_seq)
{
    return z8_nfsp_begin_waiting(p, ctx, cfg, shot_seq, 0);
}

Z8_NFSP_LUT_SECT int z8_nfsp_begin_waiting(struct z8_native_filmsim_photo *p, uint64_t ctx,
                                           const Z8FilmSimConfig *cfg, uint32_t shot_seq,
                                           uint64_t ticket)
{
    if (!p) {
        return 0;
    }
    if (!ctx || !cfg || !z8_filmsim_cfg_validate(cfg) ||
        (z8_filmsim_cfg_is_dormant(cfg) && !nfsp_lut_is_active(0))) {
        __atomic_fetch_add(&p->photos_bypassed, 1u, __ATOMIC_RELAXED);
        return 0;
    }
    if (!p->ops.read || !p->ops.allocate || !p->ops.release ||
        !p->ops.map_source || !p->ops.clean || !p->ops.pool_valid ||
        !p->ops.yield) {
        __atomic_fetch_add(&p->photos_bypassed, 1u, __ATOMIC_RELAXED);
        return 0;
    }

    uint64_t ce = __atomic_load_n(&p->cancel_epoch, __ATOMIC_ACQUIRE);
    lock_shot(p);
    int reuse = phase_load(p) == Z8_NFSP_HANDOFF && ticket && gen_load(p) == ticket &&
                (p->hif_flags & Z8_NFSP_FLAG_LUT_WAITER) && !nfsp_cancel_blocks_engine(p) &&
                cfg->raw_apply == Z8_RAW_APPLY_OFF && !z8_filmsim_cfg_needs_hdf(cfg) &&
                !z8_filmsim_cfg_needs_grain(cfg);
    if (!reuse && phase_load(p) != Z8_NFSP_IDLE) {
        unlock_shot(p);
        /* A concurrent resize claimed this slot between z8_np_available()
         * and the lock. Let the caller keep waiting for a real slot instead
         * of counting this frame as permanently bypassed. */
        if (ticket) {
            __atomic_fetch_add(&p->photos_bypassed, 1u, __ATOMIC_RELAXED);
        }
        return 0;
    }
    __atomic_store_n(&p->phase, Z8_NFSP_CLAIM, __ATOMIC_RELEASE);
    __atomic_store_n(&p->cancel, 0u, __ATOMIC_RELEASE);
    p->retire = 0u;
    __atomic_store_n(&p->reason, 0u, __ATOMIC_RELAXED);
    p->active_engines = 0u;
    p->hevc_inflight = 0u;
    __atomic_store_n(&p->hif_flags, 0u, __ATOMIC_RELAXED);
    p->committed = 0u;
    p->wait_seen = p->wait_failed = 0u;
    p->thumbnail_seen = p->thumbnail_result = 0u;
    p->source_reads_done = p->count = p->yield_counter = 0u;
    p->block_count = reuse ? 1u : 0u;
    p->cleanup_active = 0u;
    __atomic_fetch_and(&p->job2_grain_bypasses, Z8_NFSP_JOB2_COUNT_MASK,
                       __ATOMIC_RELEASE);
    __atomic_store_n(&p->source_gate, 0u, __ATOMIC_RELEASE);
    p->kernel_result = 0;
    p->last_stages_applied = 0;
    p->cfg = *cfg;
    p->shot_seq = shot_seq ? shot_seq : 1u;
    p->context = ctx;
    p->stage_start_us = p->copy_done_us = p->finish_us = 0u;
    p->yield_slice_us = 0u;
    p->outer = p->metadata = 0u;
    if (!__atomic_add_fetch(&p->generation, 1u, __ATOMIC_ACQ_REL)) {
        __atomic_add_fetch(&p->generation, 1u, __ATOMIC_ACQ_REL);
    }
    uint64_t g = gen_load(p);
    memset(&p->before_border, 0, sizeof(p->before_border));
    unlock_shot(p);

    uint64_t outer = 0u, metadata = 0u;
    uint32_t context_word = 0u, outer_word = 0u;
    uint32_t quality = 0u;
    int valid = rd_gen(p, g, ctx + 0x18u, &outer, 8u) &&
                rd_gen(p, g, ctx, &context_word, 4u) &&
                rd_gen(p, g, outer + 0x790u, &metadata, 8u) &&
                rd_gen(p, g, outer + 0x10u, &outer_word, 4u);
    /* metadata+0x294: 0=RAW+JPEG/HEIF, 1=RAW only, 3=JPEG/HEIF only (C 3.11 0x41059014/3c).
     * When shooting RAW only and raw_apply disables all active HDF/Grain stages (with 3D LUT off),
     * release the slot immediately back to IDLE with 0 B Class 0x24 allocation and 0 worker work. */
    int raw_only_skip = 0;
    if (valid && !nfsp_lut_is_active(0) &&
        rd_gen(p, g, metadata + 0x294u, &quality, 4u) && quality == 1u) {
        int raw_hdf = (cfg->raw_apply >= Z8_RAW_APPLY_HDF_ONLY) && z8_filmsim_cfg_needs_hdf(cfg);
        int raw_grain = (cfg->raw_apply == Z8_RAW_APPLY_HDF_GRAIN) && z8_filmsim_cfg_needs_grain(cfg);
        if (!raw_hdf && !raw_grain) {
            raw_only_skip = 1;
        }
    }

    lock_shot(p);
    if (gen_load(p) != g || phase_load(p) != Z8_NFSP_CLAIM || p->retire) {
        unlock_shot(p);
        return 0;
    }
    p->outer = outer;
    p->metadata = metadata;
    p->context_word = context_word;
    p->outer_word = outer_word;
    if (__atomic_load_n(&p->cancel_epoch, __ATOMIC_ACQUIRE) != ce) {
        set_reason(p, Z8_NFSP_CANCELLED);
        nfsp_set_soft_cancel(p);
    }
    if (raw_only_skip && !p->retire) {
        set_reason(p, Z8_NFSP_DISABLED);
        p->outer = 0u;
        p->metadata = 0u;
        p->context = 0u;
        __atomic_store_n(&p->source_reads_done, 1u, __ATOMIC_RELEASE);
        __atomic_store_n(&p->phase, Z8_NFSP_RETIRING, __ATOMIC_RELEASE);
        unlock_shot(p);
        free_blocks(p);
        __atomic_store_n(&p->phase, Z8_NFSP_IDLE, __ATOMIC_RELEASE);
        __atomic_fetch_add(&p->photos_bypassed, 1u, __ATOMIC_RELAXED);
        return 0;
    }
    if (!valid || p->retire) {
        set_reason(p, p->retire ? Z8_NFSP_CANCELLED : Z8_NFSP_IDENTITY);
        unlock_shot(p);
        bypass(p, Z8_NFSP_IDENTITY);
        return 0;
    }
    __atomic_store_n(&p->phase, Z8_NFSP_COLLECT, __ATOMIC_RELEASE);
    unlock_shot(p);
    return 1;
}

Z8_NFSP_FV_SECT void z8_nfsp_wait_return(struct z8_native_filmsim_photo *p, uint64_t outer,
                         uint32_t event, uint64_t result)
{
    uint32_t bit = event == 0x80000u ? 1u :
                   event == 0x40000u ? 2u :
                   event == 0x200000u ? 4u :
                   event == 0x40u ? 8u : 0u;
    if (!p || !bit) {
        return;
    }
    lock_shot(p);
    if (phase_load(p) == Z8_NFSP_COLLECT && p->outer == outer && !p->retire) {
        p->wait_seen |= bit;
        if (!(result & 1u)) {
            p->wait_failed |= bit;
        }
    }
    unlock_shot(p);
}

Z8_NFSP_FV_SECT void z8_nfsp_thumbnail_return(struct z8_native_filmsim_photo *p, uint64_t outer,
                              uint64_t result)
{
    if (!p) {
        return;
    }
    lock_shot(p);
    if (phase_load(p) != Z8_NFSP_COLLECT || p->outer != outer || p->retire) {
        unlock_shot(p);
        return;
    }
    struct source_reader reader = {p, gen_load(p)};
    unlock_shot(p);

    struct z8_photo_snapshot before;
    if (result == 1u && !z8_photo_snapshot_outer_read(snapshot_read, &reader, outer, &before)) {
        result = 0u;
    }

    lock_shot(p);
    if (gen_load(p) == reader.generation && phase_load(p) == Z8_NFSP_COLLECT && !p->retire) {
        p->thumbnail_seen = 1u;
        p->thumbnail_result = (uint32_t)result;
        if (result == 1u) {
            p->before_border = before;
        }
    }
    unlock_shot(p);
    reap(p);
}

Z8_NFSP_CLEAN_SECT uint64_t z8_nfsp_context_generation(struct z8_native_filmsim_photo *p, uint64_t ctx)
{
    if (!p) {
        return 0u;
    }
    lock_shot(p);
    uint64_t g = (phase_load(p) == Z8_NFSP_COLLECT && p->context == ctx && !p->retire)
                     ? gen_load(p) : 0u;
    unlock_shot(p);
    return g;
}

int z8_nfsp_prepare_generation(struct z8_native_filmsim_photo *p, uint64_t ctx,
                               uint64_t g, uint64_t start_us, uint64_t timeout_us)
{
    if (!p) {
        return 0;
    }
    lock_shot(p);
    if (!g || gen_load(p) != g || phase_load(p) != Z8_NFSP_COLLECT ||
        ctx != p->context || p->retire) {
        unlock_shot(p);
        return 0;
    }
    __atomic_store_n(&p->phase, Z8_NFSP_PREPARE, __ATOMIC_RELEASE);
    p->stage_start_us = start_us;
    p->yield_slice_us = (uint32_t)start_us;
    (void)timeout_us;
    struct source_reader reader = {p, g};
    int fences = p->wait_seen == Z8_NFSP_WAIT_ALL && !p->wait_failed &&
                 p->thumbnail_seen && p->thumbnail_result == 1u;
    unlock_shot(p);

    if (cancelled_cb(p)) {
        bypass(p, Z8_NFSP_CANCELLED);
        return 0;
    }
    if (!fences) {
        bypass(p, Z8_NFSP_FENCE);
        return 0;
    }
    if (!z8_photo_snapshot_read(snapshot_read, &reader, ctx, &p->snapshot) ||
        p->snapshot.outer != p->outer ||
        p->snapshot.metadata != p->metadata ||
        p->snapshot.context_word != p->context_word ||
        p->snapshot.outer_word10 != p->outer_word) {
        bypass(p, Z8_NFSP_IDENTITY);
        return 0;
    }
    if (cancelled_cb(p)) {
        bypass(p, Z8_NFSP_CANCELLED);
        return 0;
    }
    lock_shot(p);
    if (p->retire || __atomic_load_n(&p->cancel, __ATOMIC_ACQUIRE)) {
        unlock_shot(p);
        bypass(p, Z8_NFSP_CANCELLED);
        return 0;
    }
    __atomic_store_n(&p->phase, Z8_NFSP_PENDING, __ATOMIC_RELEASE);
    unlock_shot(p);
    {
        volatile Z8NfspProbeHdr *ph = z8_np_probe_touch();
        z8_np_probe_inc(&ph->prepare_ok);
        z8_np_probe_event(Z8_NP_EV_PREPARE_OK, 0xffu, Z8_NFSP_PENDING, 0u,
                          (uint16_t)p->wait_seen, (uint16_t)p->shot_seq,
                          (uint16_t)(p->thumbnail_result & 0xffu), (uint32_t)start_us);
    }
    return 1;
}

static int span_inside(uint64_t a, uint64_t n, uint64_t base, uint32_t cap)
{
    return a >= base && a - base <= cap && n <= (uint64_t)cap - (a - base);
}

Z8_NFSP_COLD_SECT static int source_span(struct z8_native_filmsim_photo *p,
                       const struct z8_photo_source_snapshot *s,
                       struct z8_nfsp_plane *d)
{
    struct z8_photo_descriptor q = s->decoded;
    uint64_t block = 0u, base = 0u, yb = 0u, cb = 0u;
    uint32_t actual = 0u;
    uint32_t ox = q.origin_x, oy = q.origin_y;
    q.origin_x = q.origin_y = 0u;

    int is_hif10 = z8_photo_is_hif10(&q);
    if (!s->present || s->firmware_done_flag != 1u ||
        z8_photo_spans(&q, &yb, &cb) != Z8_PHOTO_LAYOUT_OK ||
        ((q.y_stride | q.uv_stride | q.width | ox) & 3u) != 0u ||
        (is_hif10 && ((ox % 12u) != 0u || (oy & 1u) != 0u || (q.height & 1u) != 0u)) ||
        ((q.y_address | q.uv_address) & 63u) != 0u ||
        ox + q.width > q.storage_width ||
        oy + q.height > q.storage_height ||
        yb > UINT32_MAX || cb > UINT32_MAX ||
        !rd(p, s->resource + 8u, &block, 8u) ||
        !rd(p, block, &base, 8u) ||
        !rd(p, block + 8u, &actual, 4u) ||
        !span_inside(q.y_address, yb, base, actual) ||
        !span_inside(q.uv_address, cb, base, actual)) {
        return 0;
    }
    memset(d, 0, sizeof(*d));
    memcpy(d->descriptor, s->raw, sizeof(d->descriptor));
    d->source = s->decoded;
    d->y_bytes = (uint32_t)yb;
    d->uv_bytes = (uint32_t)cb;
    d->roi_x = (uint16_t)ox;
    d->roi_y = (uint16_t)oy;
    d->roi_w = q.width;
    d->roi_h = q.height;
    return 1;
}

static int plan_group(struct z8_native_filmsim_photo *p)
{
    const struct z8_photo_snapshot *s = &p->snapshot;
    if (!s->sources[Z8_PHOTO_MAIN].present || s->sources[Z8_PHOTO_AUX].present) {
        return 0;
    }
    memset(p->role_plane, 0xff, sizeof(p->role_plane));
    for (uint32_t i = 0u; i < Z8_PHOTO_SOURCE_COUNT; ++i) {
        if (!s->sources[i].present) {
            continue;
        }
        uint32_t j = 0u;
        for (; j < p->count; ++j) {
            if (memcmp(p->planes[j].descriptor, s->sources[i].raw,
                       Z8_PHOTO_DESCRIPTOR_BYTES) == 0) {
                break;
            }
        }
        if (j == p->count) {
            if (!source_span(p, &s->sources[i], &p->planes[j])) {
                return 0;
            }
            ++p->count;
        }
        p->role_plane[i] = (uint8_t)j;
        /* Preserve thumbnail's pre-border active rectangle so letterbox margins stay black. */
        if (i == Z8_PHOTO_THUMBNAIL) {
            const struct z8_photo_descriptor *b = &p->before_border.sources[i].decoded;
            struct z8_nfsp_plane *d = &p->planes[j];
            if (!p->before_border.sources[i].present ||
                b->y_address != d->source.y_address ||
                b->uv_address != d->source.uv_address ||
                b->y_stride != d->source.y_stride ||
                b->uv_stride != d->source.uv_stride ||
                b->storage_width != d->source.storage_width ||
                b->storage_height != d->source.storage_height ||
                ((b->origin_x | b->width) & 3u) != 0u ||
                !b->width || !b->height ||
                (uint32_t)b->origin_x + b->width > b->storage_width ||
                (uint32_t)b->origin_y + b->height > b->storage_height) {
                return 0;
            }
            d->roi_x = b->origin_x;
            d->roi_y = b->origin_y;
            d->roi_w = b->width;
            d->roi_h = b->height;
            if (z8_photo_is_hif10(&d->source)) {
                uint32_t rx0 = (uint32_t)d->roi_x;
                uint32_t rx1 = rx0 + (uint32_t)d->roi_w;
                uint32_t ry0 = (uint32_t)d->roi_y;
                uint32_t ry1 = ry0 + (uint32_t)d->roi_h;
                if ((rx0 % 12u) != 0u) {
                    rx0 = ((rx0 + 11u) / 12u) * 12u;
                }
                rx1 &= ~3u;
                ry0 = (ry0 + 1u) & ~1u;
                ry1 &= ~1u;
                if (rx1 <= rx0 || ry1 <= ry0 || (rx1 - rx0) < 16u || (ry1 - ry0) < 16u) {
                    return 0;
                }
                d->roi_x = (uint16_t)rx0;
                d->roi_y = (uint16_t)ry0;
                d->roi_w = (uint16_t)(rx1 - rx0);
                d->roi_h = (uint16_t)(ry1 - ry0);
            }
        }
    }
    const struct z8_nfsp_plane *main_pl = &p->planes[p->role_plane[Z8_PHOTO_MAIN]];
    if (main_pl->roi_w < 16u || main_pl->roi_h < 16u) {
        return 0;
    }
    for (uint32_t j = 0u; j < p->count; ++j) {
        const struct z8_nfsp_plane *d = &p->planes[j];
        int64_t delta = (int64_t)main_pl->roi_w * d->roi_h -
                        (int64_t)main_pl->roi_h * d->roi_w;
        if (delta < 0) {
            delta = -delta;
        }
        /* Tolerance 4*(W+H) covers stock crops + NFP v0.5.0 4:3, 65:24 and 2.39:1 L/M/S
         * (2.39:1 L/M/S max |main_w*d_h - main_h*d_w| = 32,256 vs 4*(8256+3456)=46,848),
         * while still rejecting genuinely mismatched aspect ratios (>500,000). */
        if (delta > 4 * (int64_t)(main_pl->roi_w + main_pl->roi_h)) {
            return 0;
        }
    }
    return p->count > 0u && p->count <= Z8_FILMSIM_MAX_PLANES;
}

/* Returns extra padding bytes needed so [dma + pad, dma + pad + n) never straddles a
 * CEVA-XM6 Core 0 IOMMU window boundary (512 MiB in 0x084..0x08B, 256 MiB in 0x0A0..0x0A1). */
static inline uint64_t nfsp_win_straddle_pad(uint64_t dma, uint32_t n)
{
    if (!n || dma > UINT64_MAX - (uint64_t)n) {
        return 0u;
    }
    uint64_t end = dma + (uint64_t)n - 1u;
    if (dma >= UINT64_C(0x0840000000) && dma < UINT64_C(0x08C0000000)) {
        if ((dma >> 29) != (end >> 29)) {
            uint64_t next = (dma + UINT64_C(0x20000000)) & ~UINT64_C(0x1FFFFFFF);
            return next - dma;
        }
    } else if (dma >= UINT64_C(0x0A00000000) && dma < UINT64_C(0x0A20000000)) {
        if ((dma >> 28) != (end >> 28)) {
            uint64_t next = (dma + UINT64_C(0x10000000)) & ~UINT64_C(0x0FFFFFFF);
            return next - dma;
        }
    }
    return 0u;
}

static Z8_NFSP_LUT_SECT int nfsp_check_handoff(struct z8_native_filmsim_photo *p, uint32_t total)
{
    struct z8_nfsp_allocation *b = &p->blocks[0];
    if (p->block_count != 1u || !b->handle || !b->cpu || !b->dma ||
        !(b->used & Z8_NFSP_USED_CLEANED_BIT) || b->actual < total ||
        b->dma > UINT64_MAX - b->actual || (uintptr_t)b->cpu > UINTPTR_MAX - b->actual ||
        ((b->dma | (uintptr_t)b->cpu) & 511u)) return 0;
    for (uint32_t i = 0; i < p->count; ++i) {
        const struct z8_nfsp_plane *q = &p->planes[i];
        if ((b->dma < q->source.y_address + q->y_bytes && q->source.y_address < b->dma + b->actual) ||
            (b->dma < q->source.uv_address + q->uv_bytes && q->source.uv_address < b->dma + b->actual))
            return 0;
    }
    b->used = 0;
    return 1;
}

static Z8_NFSP_FV_SECT uint8_t *arena_alloc(struct z8_native_filmsim_photo *p,
                            uint32_t n, uint32_t requested, uint64_t *dma_out, int require_xm6)
{
    for (unsigned attempt = 0u; attempt < 2u; ++attempt) {
        for (uint32_t i = 0u; i < p->block_count; ++i) {
            struct z8_nfsp_allocation *b = &p->blocks[i];
            uint64_t at = ((uint64_t)b->used + 511u) & ~UINT64_C(511);
            if (at > b->actual) {
                continue;
            }
            uint64_t pad = require_xm6 ? nfsp_win_straddle_pad(b->dma + at, n) : 0u;
            if (pad > b->actual - at) {
                continue;
            }
            at += pad;
            if (at <= b->actual && n <= b->actual - at) {
                b->used = (uint32_t)at + n;
                *dma_out = b->dma + at;
                return b->cpu + at;
            }
        }
        if (p->block_count == Z8_NFSP_MAX_BLOCKS || cancelled_cb(p)) {
            return 0;
        }
        uint32_t req = (attempt == 0u && requested >= n) ? requested : n;
        struct z8_nfsp_allocation *b = &p->blocks[p->block_count];
        memset(b, 0, sizeof(*b));
        if (!p->ops.allocate(p->ops.context, req, b)) {
            return 0;
        }
        ++p->block_count;
        if (cancelled_cb(p)) {
            return 0;
        }
        if (!b->handle || !b->cpu || !b->dma ||
            (b->dma & 511u) != 0u || ((uintptr_t)b->cpu & 511u) != 0u ||
            b->actual < n ||
            b->dma > UINT64_MAX - b->actual ||
            (uintptr_t)b->cpu > UINTPTR_MAX - b->actual) {
            return 0;
        }
        /* Strict disjointness against all native input planes and prior private blocks */
        for (uint32_t i = 0u; i < p->count; ++i) {
            const struct z8_nfsp_plane *q = &p->planes[i];
            if ((b->dma < q->source.y_address + q->y_bytes && q->source.y_address < b->dma + b->actual) ||
                (b->dma < q->source.uv_address + q->uv_bytes && q->source.uv_address < b->dma + b->actual)) {
                return 0;
            }
        }
        for (uint32_t i = 0u; i + 1u < p->block_count; ++i) {
            const struct z8_nfsp_allocation *q = &p->blocks[i];
            if (b->dma < q->dma + q->actual && q->dma < b->dma + b->actual) {
                return 0;
            }
        }
        /* V71.5: Skip redundant pre-copy dc civac on freshly allocated Class 0x24 block:
         * copy_rows overwrites every destination plane before any DMA reader observes it,
         * and lines below explicitly dc civac every written plane + workspace before READY. */
        uint64_t pad = require_xm6 ? nfsp_win_straddle_pad(b->dma, n) : 0u;
        if (pad == 0u) {
            b->used = n;
            *dma_out = b->dma;
            return b->cpu;
        }
        if (pad <= b->actual && n <= b->actual - pad) {
            b->used = (uint32_t)pad + n;
            *dma_out = b->dma + pad;
            return b->cpu + pad;
        }
        /* Rare case: 512 MiB window boundary split b right through the middle so neither
         * side holds n bytes. Keep b pinned across the boundary (used=0 so smaller planes
         * pack into [0, pad) & [pad, actual)) and allocate one clean non-straddling block
         * of exact size n on attempt==1! */
    }
    return 0;
}

static Z8_NFSP_FV_SECT int copy_rows(struct z8_native_filmsim_photo *p, uint8_t *dest,
                     uint64_t source, uint32_t stride, uint32_t rows)
{
    if (!stride || !rows) {
        return 1;
    }
    /* V71: batch contiguous rows per map_source / dc ivac (<= 480 KiB, safely below
     * native 0x88000 = 544 KiB assert guard even after 64B line rounding). */
    uint32_t max_chunk_rows = 491520u / stride;
    if (max_chunk_rows == 0u) {
        max_chunk_rows = 1u;
    }
    uint32_t r = 0u;
    while (r < rows) {
        if (cancelled_cb(p)) {
            return 0;
        }
        uint32_t chunk = rows - r;
        if (chunk > max_chunk_rows) {
            chunk = max_chunk_rows;
        }
        uint32_t bytes = chunk * stride;
        if (!source_enter(p, gen_load(p))) {
            return 0;
        }
        const uint8_t *s = p->ops.map_source(p->ops.context,
                                             source + (uint64_t)r * stride, bytes);
        if (s) {
            if (nfsp_neon_allowed()) {
                zf_grain_copy_u8_fast(dest + (size_t)r * stride, s, bytes);
            } else {
                memcpy(dest + (size_t)r * stride, s, bytes);
            }
        }
        source_leave(p);
        if (!s) {
            return 0;
        }
        r += chunk;
    }
    return 1;
}

static inline uint64_t nfsp_perf_now_us(const struct z8_native_filmsim_photo *p)
{
    return (p && p->ops.time_us) ? p->ops.time_us(p->ops.context) : 0u;
}

#if NFSP_HAS_V71R7_LUT
struct nfsp_lut_band {
    struct z8_native_filmsim_photo *p;
    uint32_t row_base;
    uint32_t row_limit;
};

/* A stripe can outlive the dispatcher's timeout. Pin each native read using
 * the same shot gate cleanup waits on, never a pointer to a worker's stack. */
static Z8_NFSP_FV_SECT int nfsp_lut_rows(const V71r7Nv16Reader *reader, uint32_t first,
                                         uint32_t rows, const uint8_t **y, const uint8_t **uv)
{
    struct nfsp_lut_band *band = reader->context;
    struct z8_native_filmsim_photo *p = band->p;
    if (!source_enter(p, reader->shot_generation)) {
        return 0;
    }
    const struct z8_nfsp_plane *d = &p->planes[reader->plane];
    uint32_t stride = d->source.y_stride;
    uint32_t row = band->row_base + first;
    if (phase_load(p) == Z8_NFSP_COPY && !__atomic_load_n(&p->cancel, __ATOMIC_ACQUIRE) &&
        p->ops.pool_valid(p->ops.context) && row < band->row_limit &&
        rows <= band->row_limit - row &&
        rows && rows * stride <= 491520u) {
        uint64_t off = (uint64_t)row * stride;
        *y = p->ops.map_source(p->ops.context, d->source.y_address + off, rows * stride);
        *uv = p->ops.map_source(p->ops.context, d->source.uv_address + off, rows * stride);
#ifndef FILMSIM_HOST_TEST
        if (*y && !*uv && !reader->auxiliary)
            *uv = z8_fs_plat_map_owned_chroma(d, d->source.uv_address + off, rows * stride);
#endif
        if (*y && *uv) return 1;
    }
    nfsp_set_soft_cancel(p);
    source_leave(p);
    return 0;
}

static Z8_NFSP_FV_SECT int nfsp_lut_rows_end(void *opaque, uint8_t *y, uint8_t *uv, uint32_t bytes)
{
    struct nfsp_lut_band *band = opaque;
    struct z8_native_filmsim_photo *p = band->p;
    int ok = !bytes || (p->ops.clean(p->ops.context, y, bytes) &&
                        p->ops.clean(p->ops.context, uv, bytes));
    source_leave(p);
    return ok;
}

static Z8_NFSP_FV_SECT __attribute__((noinline, minsize))
int nfsp_grade_native(struct z8_native_filmsim_photo *p, uint32_t j, uint32_t gen,
                      uint32_t *cache, uint32_t *cache_gen,
                      const struct V71r7StillTable *table,
                      int publish, int clean_rows,
                      uint32_t row_start, uint32_t row_count)
{
    struct z8_nfsp_plane *d = &p->planes[j];
    if (d->roi_x || d->roi_y || d->roi_h != d->source.storage_height ||
        d->roi_w != d->source.storage_width ||
        d->source.y_stride != d->source.uv_stride ||
        !cache || !row_count || row_start >= d->roi_h ||
        row_count > d->roi_h - row_start) {
        return 0; /* Retain every byte outside the active rectangle. */
    }
    /* The retained shot arena keeps band bounds live through quarantine. */
    int direct = table != 0;
    uint8_t *tail = (uint8_t *)cache + (direct ? 0u : UINT32_C(0x400000));
    struct nfsp_lut_band *band = (struct nfsp_lut_band *)(void *)(tail + 16u);
    band->p = p;
    band->row_base = row_start;
    band->row_limit = d->roi_h;
#if NFSP_HAS_V71R7_LUT
    if (table && j == p->role_plane[Z8_PHOTO_MAIN] && p->ops.map_source &&
        d->source.uv_stride &&
        d->source.uv_stride >= d->roi_w && d->roi_h) {
        uint32_t rows = d->roi_h < 32u ? d->roi_h : 32u;
        uint32_t max_rows = 491520u / d->source.uv_stride;
        if (rows > max_rows) rows = max_rows;
        if (rows) {
            uint32_t row0 = d->roi_h > rows ? ((d->roi_h - rows) / 2u) & ~31u : 0u;
            size_t bytes = (size_t)rows * d->source.uv_stride;
            if (source_enter(p, gen_load(p))) {
                const uint8_t *su = p->ops.map_source(
                    p->ops.context,
                    d->source.uv_address +
                        (uint64_t)(d->roi_y + row0) * d->source.uv_stride,
                    (uint32_t)bytes);
                if (su)
                    v71r7_lut_still_prepare(table, su, d->roi_w, rows,
                                            d->source.uv_stride);
                source_leave(p);
            }
        }
    }
#endif
    V71r7Nv16Reader reader = {
        .context = band, .shot_generation = gen_load(p), .cancel = &p->cancel,
        /* arena_alloc aligns each private plane to 512 bytes. The 32-row
         * stripes end on independent cache lines even at a 32-byte pitch.
         * Only publish here when the LUT is the final stage. */
        .stride = d->source.y_stride, .plane = (uint16_t)j,
        .auxiliary = j != p->role_plane[Z8_PHOTO_MAIN],
        .publish = publish ? 1u : (clean_rows ? 2u : 0u),
        .completed = (uint32_t *)(void *)tail,
        .begin = nfsp_lut_rows, .end = nfsp_lut_rows_end
    };
    size_t off = (size_t)row_start * d->source.y_stride;
    return v71r7_lut_grade_native_nv16(&reader, gen, d->y + off, d->uv + off,
                                       d->roi_w, row_count,
                                       table ? 0 : cache,
                                       table ? 0 : cache_gen, table);
}

struct nfsp_pipe_result {
    uint64_t xm6_us;
};

struct nfsp_pipe_lut {
    struct z8_native_filmsim_photo *p;
    uint32_t j;
    uint32_t gen;
    uint32_t *cache;
    uint32_t *cache_gen;
    const struct V71r7StillTable *table;
    uint32_t done;
    int rc;
};

static Z8_NFSP_PIPE_SECT int nfsp_pipe_lut_prep(void *opaque, uint32_t row_end,
                                                uint32_t xm6_running)
{
    struct nfsp_pipe_lut *s = opaque;
    struct z8_nfsp_plane *d = &s->p->planes[s->j];
    uint32_t h = d->roi_h;
    (void)xm6_running;
    if (s->rc <= 0) {
        return 0;
    }
    if (s->done >= h || row_end <= s->done) {
        return 1;
    }
    if (row_end > h) {
        row_end = h;
    }
    uint32_t end = row_end;
    if (end < h && h - end < 32u) {
        end = h;
    }
    if (end - s->done < 32u) {
        end = s->done + 32u;
        if (end > h) {
            end = h;
        }
        if (end < h && h - end < 32u) {
            end = h;
        }
    }
    if (end - s->done < 32u) {
        s->rc = 0;
        return 0;
    }
    int rc = nfsp_grade_native(s->p, s->j, s->gen, s->cache, s->cache_gen,
                               s->table, 0, 1, s->done, end - s->done);
    if (rc <= 0) {
        s->rc = rc;
        return 0;
    }
    s->done = end;
    return 1;
}

static Z8_NFSP_PIPE_SECT int nfsp_try_pipe_lut_grain(
    struct z8_native_filmsim_photo *p, uint32_t j, uint32_t gen,
    uint32_t *cache, uint32_t *cache_gen,
    const struct V71r7StillTable *table,
    struct z8_xm6_bridge *xm6, const Z8Xm6BridgeOps *xops,
    int want_hdf, const void *zf_raw_buf,
    struct nfsp_pipe_result *out)
{
    if (!out || want_hdf || !table ||
        !xm6 || !xops || !xops->still_grain_pipe ||
        !zf_raw_buf || p->cfg.xm6_mode != Z8_XM6_MODE_AUTO) {
        return 0;
    }
    struct z8_nfsp_plane *d = &p->planes[j];
    if (d->roi_x || d->roi_y || d->roi_w != d->source.storage_width ||
        d->roi_h != d->source.storage_height ||
        d->source.y_stride != d->source.uv_stride ||
        (d->source.y_stride & 63u) != 0u || (d->roi_w & 31u) != 0u ||
        d->roi_h < 32u || !d->y || !d->uv ||
        !xops->hw_ready(xm6, p->cfg.xm6_mode) ||
        !xops->check_iommu(xm6, d->y_dma, 64u) ||
        !xops->check_iommu(xm6, d->uv_dma, 64u)) {
        return 0;
    }
    struct nfsp_pipe_lut s = {
        .p = p,
        .j = j, .gen = gen, .cache = cache, .cache_gen = cache_gen,
        .table = table,
        .done = 0u, .rc = 1
    };
    uint32_t grain_seed = xops->fold_grain_seed(
        p->job.shot_id ^ ((uint64_t)j * UINT64_C(0x9E3779B97F4A7C15)));
    uint32_t dt_us = 0u;
    int grc = xops->still_grain_pipe(xm6, p->cfg.xm6_mode,
                                     d->y_dma, d->y_dma,
                                     d->roi_w, d->roi_h,
                                     d->source.y_stride, d->y_bytes,
                                     p->cfg.zf_intensity, p->cfg.zf_size,
                                     p->cfg.zf_blur_mode, 0u,
                                     grain_seed, zf_raw_buf,
                                     nfsp_pipe_lut_prep, &s, &dt_us);
    if (s.rc == -2) {
        return -2;
    }
    if (s.rc == -1 || cancelled_cb(p)) {
        return -1;
    }
    if (nfsp_xm6_is_hung_dma(grc, xm6)) {
        return -3;
    }
    if (grc != Z8_XM6_STILL_OK || s.rc <= 0 || s.done != d->roi_h) {
        return 0;
    }
    out->xm6_us = dt_us;
    return 1;
}
#endif

static inline int nfsp_can_fuse_hdf_grain(const Z8Xm6BridgeOps *xops,
                                          int want_hdf, int can_grain_xm6,
                                          uint8_t zf_size, uint8_t reduced_res,
                                          int is_hif10)
{
    /* V71.8: Unified 100%-IDM column-tiled fused Stage 3 supports ALL Zf Grain
     * sizes 1..3 (Small blur=3, Medium blur=5, Large blur=9, EXACT & SHARP s8/s16).
     * Keep 10-bit HIF10 unfused: Stage 1 HDF (HIF10_420) + Stage 2 Slot 39 Grain
     * (Y10_3IN4) applies both HDF and Grain cleanly. */
    (void)reduced_res;
    return !is_hif10 && want_hdf && can_grain_xm6 && xops && xops->still_hdf_fused != 0 &&
           zf_size >= 1u && zf_size <= 3u;
}

#define NFSP_PREP_MARKER_PLANE (Z8_FILMSIM_MAX_PLANES - 1u)
#define NFSP_PRELUT_MAGIC      UINT32_C(0x5052454c) /* 'PREL' */
#define NFSP_PRELUT_FORMAT     UINT32_C(0x0000504c) /* 'PL' */
#define NFSP_PREP_FLAG_FRAME   UINT32_C(0x00000001)
#define NFSP_PREP_FLAG_ASSETS  UINT32_C(0x00000002)
#ifndef NFSP_ARM_HDF_MIN_PIXELS
#define NFSP_ARM_HDF_MIN_PIXELS UINT64_C(4000000)
#endif

#if NFSP_HAS_V71R7_LUT
/* ---- Cross-frame pre-LUT + auxiliary-plane CPU0 helper pipeline ----
 *
 * While the current 45MP shot runs XM6 Stage 3, the DSP owns the main plane
 * and CPU2 would otherwise sleep between strips. This pipeline uses those
 * strip-flight windows for:
 *   1. Pre-copy + pre-LUT of the next PENDING slot (CPU2 + CPU1 helper).
 *   2. Exact ARM HDF+Grain of the current shot's auxiliary planes on the
 *      CPU0 helper (still_smp=0, identical math, no DSP Core0 contention).
 *
 * Every path remains byte-exact: LUT uses the same pinned exact table and
 * ARM HDF/Grain uses the same kernels as the existing fallback path. */

struct nfsp_prelut_run {
    struct z8_native_filmsim_photo *cur;
    struct z8_native_filmsim_photo *next;
    const struct V71r7StillTable *table;
    uint32_t lut_gen;
    uint32_t main_idx;
    uint32_t ws_bytes;
    uint32_t cache_gen;
    uint32_t cleaned_mask;
    uint32_t cur_plane;
    uint32_t cur_row;
    uint32_t *lut_cache;
    uint8_t want_hdf;
    uint8_t run_grain;
    uint8_t claimed;
    uint8_t frame_held;
    uint8_t assets_held;
    uint8_t started;
    uint8_t done;
    uint8_t failed;
    uint8_t raw_copied[Z8_PHOTO_SOURCE_COUNT];
};

struct nfsp_aux_bg_ctx {
    struct z8_native_filmsim_photo *p;
    uint32_t mask;
    uint32_t ws_bytes;
    uint32_t flags;
    volatile int *result;
};

struct nfsp_aux_cpu_run {
    struct nfsp_aux_bg_ctx bg;
    uint64_t token;
    uint8_t started;
    uint8_t joined;
    uint8_t ok;
};

struct nfsp_pipe_run {
    struct z8_native_filmsim_photo *p;
    struct z8_nfsp_pipe_ctx *pipe;
    struct z8_xm6_bridge *xm6;
    const struct V71r7StillTable *table;
    uint32_t lut_gen;
    uint32_t main_idx;
    uint32_t ws_bytes;
    uint32_t *lut_cache;
    uint32_t *lut_cache_gen;
    uint8_t *plane_copied;
    uint8_t *plane_lut_done;
    uint8_t *plane_hdf_done;
    uint8_t *plane_grain_done;
    uint8_t *plane_cpu_dirty;
    uint8_t *plane_lut_cleaned;
    uint8_t want_hdf;
    uint8_t run_grain;
    uint8_t aux_mask;
    uint8_t aux_attempted;
    uint8_t aux_safe;       /* aux helper joined cleanly */
    uint8_t aux_ok;         /* aux planes fully graded by helper */
    uint8_t prelut_hit;     /* next slot prepared and ready */
    struct nfsp_prelut_run pre;
    struct nfsp_aux_cpu_run aux;
};

static Z8_NFSP_NEW_PIPE_TEXT int nfsp_prelut_prepared(const struct z8_native_filmsim_photo *p)
{
    if (!p || p->block_count == 0u || !p->workspace ||
        p->job.abi != Z8_FILMSIM_PIPELINE_ABI ||
        p->job.count == 0u || p->job.count > Z8_PHOTO_SOURCE_COUNT) {
        return 0;
    }
    const z8_filmsim_plane *m = &p->job.planes[NFSP_PREP_MARKER_PLANE];
    return m->width == NFSP_PRELUT_MAGIC &&
           m->format == NFSP_PRELUT_FORMAT &&
           m->u_stride == p->job.count;
}

static Z8_NFSP_NEW_PIPE_TEXT void nfsp_prelut_clear_payload(struct z8_native_filmsim_photo *p)
{
    free_blocks(p);
    memset(&p->job, 0, sizeof(p->job));
    memset(p->planes, 0, sizeof(p->planes));
    p->count = 0u;
    p->workspace = 0;
    p->source_reads_done = 0u;
    p->copy_done_us = 0u;
}

static Z8_NFSP_NEW_PIPE_TEXT void nfsp_prelut_release_owned(struct z8_native_filmsim_photo *p, uint32_t flags)
{
    if (flags & NFSP_PREP_FLAG_ASSETS) {
        if (p->ops.release_assets) {
            p->ops.release_assets(p->ops.context);
        }
    }
    if (flags & NFSP_PREP_FLAG_FRAME) {
        int held = 1;
        nfsp_frame_drop(&held);
    }
}

static Z8_NFSP_NEW_PIPE_TEXT int nfsp_prelut_discard_prepared(struct z8_native_filmsim_photo *p)
{
    if (!nfsp_prelut_prepared(p)) {
        return 0;
    }
    uint32_t flags = p->job.planes[NFSP_PREP_MARKER_PLANE].y_stride;
    nfsp_prelut_clear_payload(p);
    nfsp_prelut_release_owned(p, flags);
    return 1;
}

static Z8_NFSP_NEW_PIPE_TEXT int nfsp_prelut_plane_full(const struct z8_nfsp_plane *d)
{
    return !z8_photo_is_hif10(&d->source) &&
           d->roi_x == 0u && d->roi_y == 0u &&
           d->roi_w == d->source.storage_width &&
           d->roi_h == d->source.storage_height &&
           d->source.y_stride == d->source.uv_stride &&
           d->roi_w >= 32u && (d->roi_w & 31u) == 0u &&
           (d->source.y_stride & 31u) == 0u &&
           d->roi_h >= 32u && d->roi_h <= Z8_FILMSIM_MAX_HEIGHT &&
           d->source.y_stride <= Z8_FILMSIM_MAX_WIDTH;
}

static Z8_NFSP_NEW_PIPE_TEXT void nfsp_prelut_abort(struct nfsp_prelut_run *r, int quarantine)
{
    if (!r || !r->next) {
        return;
    }
    struct z8_native_filmsim_photo *q = r->next;
    if (quarantine) {
        q->poisoned = Z8_NFSP_QUARANTINE_THRESHOLD;
        __atomic_store_n(&q->source_reads_done, 1u, __ATOMIC_RELEASE);
        memset(&q->job, 0, sizeof(q->job));
        memset(q->planes, 0, sizeof(q->planes));
        q->workspace = 0;
        if (r->claimed) {
            (void)__atomic_sub_fetch(&q->active_engines, 1u, __ATOMIC_ACQ_REL);
            r->claimed = 0u;
        }
        nfsp_prelut_release_owned(q,
            (r->frame_held ? NFSP_PREP_FLAG_FRAME : 0u) |
            (r->assets_held ? NFSP_PREP_FLAG_ASSETS : 0u));
        r->frame_held = r->assets_held = 0u;
        __atomic_store_n(&q->phase, Z8_NFSP_QUARANTINE, __ATOMIC_RELEASE);
    } else {
        nfsp_prelut_clear_payload(q);
        nfsp_prelut_release_owned(q,
            (r->frame_held ? NFSP_PREP_FLAG_FRAME : 0u) |
            (r->assets_held ? NFSP_PREP_FLAG_ASSETS : 0u));
        r->frame_held = r->assets_held = 0u;
        if (r->claimed) {
            (void)__atomic_sub_fetch(&q->active_engines, 1u, __ATOMIC_ACQ_REL);
            r->claimed = 0u;
        }
        if (__atomic_load_n(&q->cancel, __ATOMIC_ACQUIRE) || q->retire) {
            set_reason(q, Z8_NFSP_CANCELLED);
            __atomic_store_n(&q->phase, Z8_NFSP_BYPASS, __ATOMIC_RELEASE);
        } else {
            __atomic_store_n(&q->phase, Z8_NFSP_PENDING, __ATOMIC_RELEASE);
        }
    }
    r->failed = 1u;
    r->done = 1u;
    r->started = 0u;
}

static Z8_NFSP_NEW_PIPE_TEXT int nfsp_prelut_start(struct nfsp_prelut_run *r,
                             struct z8_native_filmsim_photo *cur,
                             struct z8_nfsp_pipe_ctx *pipe,
                             const struct V71r7StillTable *table,
                             uint32_t lut_gen)
{
    if (!r || !cur || !pipe || !table || !pipe->slot_count) {
        return 0;
    }
    struct z8_native_filmsim_photo *q = 0;
    for (uint32_t i = 0u; i < pipe->slot_count; ++i) {
        struct z8_native_filmsim_photo *c = pipe->slots[i];
        if (!c || c == cur) {
            continue;
        }
        if (__atomic_load_n(&c->phase, __ATOMIC_ACQUIRE) != Z8_NFSP_PENDING ||
            __atomic_load_n(&c->cancel, __ATOMIC_ACQUIRE) || c->retire ||
            c->block_count != 0u) {
            continue;
        }
        int qraw = (c->snapshot.quality == 1u);
        int qhdf = z8_filmsim_cfg_needs_hdf(&c->cfg) &&
                   (!qraw || c->cfg.raw_apply >= Z8_RAW_APPLY_HDF_ONLY);
        int qgrain = z8_filmsim_cfg_needs_grain(&c->cfg) &&
                     (!qraw || c->cfg.raw_apply == Z8_RAW_APPLY_HDF_GRAIN);
        if (!qhdf && !qgrain) {
            continue;
        }
        if ((int32_t)(c->shot_seq - cur->shot_seq) <= 0) {
            continue;
        }
        if (!q) {
            q = c;
            continue;
        }
        int rc = z8_nfsp_has_review_priority(c);
        int rq = z8_nfsp_has_review_priority(q);
        if ((rc && !rq) ||
            (rc == rq && (int32_t)(c->shot_seq - q->shot_seq) < 0)) {
            q = c;
        }
    }
    if (!q || q->cfg.xm6_mode != Z8_XM6_MODE_AUTO) {
        return 0;
    }
    if (q->ops.pool_valid && !q->ops.pool_valid(q->ops.context)) {
        return 0;
    }
    uint32_t g2 = 0u;
    if (!nfsp_lut_is_active(&g2) || g2 != lut_gen) {
        return 0;
    }
    uint32_t expected = Z8_NFSP_PENDING;
    if (!__atomic_compare_exchange_n(&q->phase, &expected, Z8_NFSP_COPY, 0,
                                     __ATOMIC_SEQ_CST, __ATOMIC_ACQUIRE)) {
        return 0;
    }
    __atomic_fetch_add(&q->active_engines, 1u, __ATOMIC_ACQ_REL);
    memset(r, 0, sizeof(*r));
    r->cur = cur;
    r->next = q;
    r->table = table;
    r->lut_gen = lut_gen;
    r->claimed = 1u;

    int fh = 0;
    if (!nfsp_frame_take(&fh)) {
        nfsp_prelut_abort(r, 0);
        return 0;
    }
    r->frame_held = fh ? 1u : 0u;

    z8_filmsim_assets assets;
    memset(&assets, 0, sizeof(assets));
    if (q->ops.acquire_assets) {
        if (!q->ops.acquire_assets(q->ops.context, &assets)) {
            nfsp_prelut_abort(r, 0);
            return 0;
        }
        r->assets_held = 1u;
    }
    if (!plan_group(q)) {
        nfsp_prelut_abort(r, 0);
        return 0;
    }
    for (uint32_t j = 0u; j < q->count; ++j) {
        if (z8_photo_is_hif10(&q->planes[j].source)) {
            nfsp_prelut_abort(r, 0);
            return 0;
        }
    }

    int raw_only = (q->snapshot.quality == 1u);
    int want_hdf = z8_filmsim_cfg_needs_hdf(&q->cfg) &&
                   (!raw_only || q->cfg.raw_apply >= Z8_RAW_APPLY_HDF_ONLY);
    int want_grain = z8_filmsim_cfg_needs_grain(&q->cfg) &&
                     (!raw_only || q->cfg.raw_apply == Z8_RAW_APPLY_HDF_GRAIN);
    int run_grain = want_grain && (assets.zf_maps != 0);
    if (!want_hdf && !want_grain) {
        nfsp_prelut_abort(r, 0);
        return 0;
    }
    uint32_t main_idx = q->role_plane[Z8_PHOTO_MAIN];
    uint32_t ws_bytes = want_hdf ? Z8_FILMSIM_WORKSPACE_BYTES :
                        (want_grain ? Z8_FILMSIM_GRAIN_WS_MIN : 0u);
    int any_nv16_for_lut = 1;
    uint32_t lut_cache_bytes = 64u;
    uint64_t total = (uint64_t)ws_bytes + (uint64_t)lut_cache_bytes + 4096u;
    for (uint32_t j = 0u; j < q->count; ++j) {
        total += (uint64_t)q->planes[j].y_bytes +
                 (uint64_t)q->planes[j].uv_bytes + 1024u;
    }
    if (!any_nv16_for_lut || total > UINT32_MAX) {
        nfsp_prelut_abort(r, 0);
        return 0;
    }

    memset(&q->job, 0, sizeof(q->job));
    q->job.abi = Z8_FILMSIM_PIPELINE_ABI;
    q->job.count = q->count;
    q->job.analysis_index = main_idx;
    q->job.shot_id = ((uint64_t)q->shot_seq << 32) ^
                     ((uint64_t)(q->generation & UINT32_C(0xffffffff))) ^
                     (q->stage_start_us * UINT64_C(0x9e3779b97f4a7c15));
    if (q->job.shot_id == 0u) {
        q->job.shot_id = 1u;
    }
    q->job.cfg = q->cfg;
    if (raw_only && (!want_hdf || !want_grain)) {
        if (!want_hdf) {
            q->job.cfg.hdf_level = Z8_HDF_OFF;
        }
        if (!want_grain) {
            q->job.cfg.film_style = Z8_STYLE_OFF;
            q->job.cfg.zf_intensity = 0u;
        }
        z8_filmsim_cfg_finalize(&q->job.cfg, q->cfg.seq);
    }
    q->job.assets = assets;
    q->job.cancelled = cancelled_cb;
    q->job.cancel_ctx = q;
    q->job.stages_applied_out = &q->last_stages_applied;

    for (uint32_t j = 0u; j < q->count; ++j) {
        struct z8_nfsp_plane *d = &q->planes[j];
        d->y = arena_alloc(q, d->y_bytes, (uint32_t)total, &d->y_dma, 1);
        total -= d->y_bytes;
        if (!d->y) {
            nfsp_prelut_abort(r, 0);
            return 0;
        }
        d->uv = arena_alloc(q, d->uv_bytes, (uint32_t)total, &d->uv_dma, 1);
        total -= d->uv_bytes;
        if (!d->uv) {
            nfsp_prelut_abort(r, 0);
            return 0;
        }
        put64_le(d->descriptor + 24u, d->y_dma);
        put64_le(d->descriptor + 32u, d->uv_dma);
        size_t yo = (size_t)d->roi_y * d->source.y_stride + d->roi_x;
        size_t co = (size_t)d->roi_y * d->source.uv_stride + d->roi_x;
        q->job.planes[j].y = d->y + yo;
        q->job.planes[j].c = d->uv + co;
        q->job.planes[j].y_bytes = d->y_bytes - yo;
        q->job.planes[j].c_bytes = d->uv_bytes - co;
        q->job.planes[j].width = d->roi_w;
        q->job.planes[j].height = d->roi_h;
        q->job.planes[j].y_stride = d->source.y_stride;
        q->job.planes[j].c_stride = d->source.uv_stride;
        q->job.planes[j].format = Z8_FS_FMT_NV16;
        q->job.planes[j].is_full_res = (j == main_idx) ? 1u : 0u;
    }
    if (ws_bytes > 0u) {
        uint64_t ws_dma = 0u;
        q->workspace = arena_alloc(q, ws_bytes, (uint32_t)total, &ws_dma, 1);
        total -= ws_bytes;
        if (!q->workspace) {
            nfsp_prelut_abort(r, 0);
            return 0;
        }
    } else {
        q->workspace = 0;
    }
    uint64_t cache_dma = 0u;
    uint32_t *cache = (uint32_t *)(void *)arena_alloc(q, lut_cache_bytes,
                                                      (uint32_t)total, &cache_dma, 1);
    if (!cache) {
        nfsp_prelut_abort(r, 0);
        return 0;
    }
    r->main_idx = main_idx;
    r->ws_bytes = ws_bytes;
    r->want_hdf = (uint8_t)(want_hdf ? 1u : 0u);
    r->run_grain = (uint8_t)(run_grain ? 1u : 0u);
    r->lut_cache = cache;
    r->cache_gen = 0u;
    r->cleaned_mask = 0u;
    r->cur_plane = 0u;
    r->cur_row = 0u;
    r->started = 1u;
    (void)any_nv16_for_lut;
    return 1;
}

static Z8_NFSP_NEW_PIPE_TEXT int nfsp_prelut_step(struct nfsp_prelut_run *r)
{
    if (!r || !r->started || r->done) {
        return r && r->done && !r->failed;
    }
    struct z8_native_filmsim_photo *q = r->next;
    if (!q || __atomic_load_n(&q->cancel, __ATOMIC_ACQUIRE) || q->retire ||
        !q->ops.pool_valid(q->ops.context) || v71r7_smp_is_pool_suspended()) {
        nfsp_prelut_abort(r, 0);
        return 0;
    }
    uint32_t g2 = 0u;
    if (!nfsp_lut_is_active(&g2) || g2 != r->lut_gen) {
        nfsp_prelut_abort(r, 0);
        return 0;
    }
    if (r->cur_plane >= q->count) {
        struct z8_photo_snapshot now;
        struct source_reader reader = { q, gen_load(q) };
        if (!z8_photo_snapshot_read(snapshot_read, &reader, q->context, &now) ||
            memcmp(&now, &q->snapshot, sizeof(now)) != 0) {
            nfsp_prelut_abort(r, 0);
            return 0;
        }
        if (__atomic_load_n(&q->cancel, __ATOMIC_ACQUIRE) || q->retire ||
            !nfsp_lut_is_active(&g2) || g2 != r->lut_gen) {
            nfsp_prelut_abort(r, 0);
            return 0;
        }
        if (q->ops.time_us) {
            q->copy_done_us = q->ops.time_us(q->ops.context);
        }
        __atomic_store_n(&q->source_reads_done, 1u, __ATOMIC_RELEASE);
        z8_filmsim_plane *m = &q->job.planes[NFSP_PREP_MARKER_PLANE];
        memset(m, 0, sizeof(*m));
        m->width = NFSP_PRELUT_MAGIC;
        m->height = r->lut_gen;
        m->y_stride = (r->frame_held ? NFSP_PREP_FLAG_FRAME : 0u) |
                      (r->assets_held ? NFSP_PREP_FLAG_ASSETS : 0u);
        m->c_stride = r->cleaned_mask;
        m->u_stride = q->job.count;
        m->y = (uint8_t *)r->lut_cache;
        m->format = NFSP_PRELUT_FORMAT;
        m->v_stride = z8_filmsim_cfg_crc32(&q->cfg);
        if (r->claimed) {
            (void)__atomic_sub_fetch(&q->active_engines, 1u, __ATOMIC_ACQ_REL);
            r->claimed = 0u;
        }
        __atomic_store_n(&q->phase, Z8_NFSP_PENDING, __ATOMIC_RELEASE);
        r->done = 1u;
        r->started = 0u;
        return 1;
    }

    uint32_t j = r->cur_plane;
    struct z8_nfsp_plane *d = &q->planes[j];
    if (nfsp_prelut_plane_full(d)) {
        uint32_t left = d->roi_h - r->cur_row;
        /* ~40 ms per 8256-wide band on two ARM cores: stays inside one
         * XM6 Stage-3 strip flight so the DSP never waits for the CPU. */
        uint32_t band = 512u;
        uint32_t rem = d->roi_h % band;
        if (d->roi_h > band && rem != 0u && rem < 32u) {
            band -= 32u - rem;
        }
        uint32_t n = left > band ? band : left;
        int rc = nfsp_grade_native(q, j, gen_load(q), r->lut_cache, &r->cache_gen,
                                   r->table, 0, 1, r->cur_row, n);
        if (rc == -2) {
            nfsp_prelut_abort(r, 1);
            return 0;
        }
        if (rc <= 0) {
            nfsp_prelut_abort(r, 0);
            return 0;
        }
        r->cur_row += n;
        if (r->cur_row >= d->roi_h) {
            r->cleaned_mask |= UINT32_C(1) << j;
            r->cur_plane++;
            r->cur_row = 0u;
        }
    } else {
        if (!r->raw_copied[j]) {
            if (!copy_rows(q, d->y, d->source.y_address,
                           d->source.y_stride, d->source.storage_height) ||
                !copy_rows(q, d->uv, d->source.uv_address,
                           d->source.uv_stride, d->source.storage_height)) {
                nfsp_prelut_abort(r, 0);
                return 0;
            }
            r->raw_copied[j] = 1u;
        }
        size_t yo = (size_t)d->roi_y * d->source.y_stride + d->roi_x;
        size_t co = (size_t)d->roi_y * d->source.uv_stride + d->roi_x;
        int rc = nfsp_lut_apply_still_nv16(d->y + yo, d->uv + co,
                                           d->roi_w, d->roi_h,
                                           d->source.y_stride, d->source.uv_stride,
                                           r->lut_cache, &r->cache_gen, r->table);
        if (rc == -2) {
            nfsp_prelut_abort(r, 1);
            return 0;
        }
        if (rc <= 0) {
            nfsp_prelut_abort(r, 0);
            return 0;
        }
        r->cur_plane++;
        r->cur_row = 0u;
    }
    return 0;
}

static Z8_NFSP_NEW_PIPE_TEXT int nfsp_aux_cancel_cb(void *opaque)
{
    struct z8_native_filmsim_photo *p = (struct z8_native_filmsim_photo *)opaque;
    return __atomic_load_n(&p->cancel, __ATOMIC_ACQUIRE) != 0u ||
           v71r7_smp_is_pool_suspended();
}

static Z8_NFSP_NEW_PIPE_TEXT void nfsp_aux_bg_fn(void *arg, uint32_t row0, uint32_t row1, unsigned slot)
{
    (void)row0;
    (void)row1;
    (void)slot;
    struct nfsp_aux_bg_ctx *c = (struct nfsp_aux_bg_ctx *)arg;
    struct z8_native_filmsim_photo *p = c->p;
    int result = 1;
    if (__atomic_load_n(&p->cancel, __ATOMIC_ACQUIRE) || v71r7_smp_is_pool_suspended()) {
        result = 0;
        goto done;
    }
    for (uint32_t j = 0u; j < p->count; ++j) {
        if (!(c->mask & (1u << j))) {
            continue;
        }
        if (__atomic_load_n(&p->cancel, __ATOMIC_ACQUIRE) ||
            v71r7_smp_is_pool_suspended()) {
            result = 0;
            goto done;
        }
        z8_filmsim_job gj;
        memset(&gj, 0, sizeof(gj));
        gj.abi = Z8_FILMSIM_PIPELINE_ABI;
        gj.count = 1u;
        gj.analysis_index = 0u;
        uint64_t psid = p->job.shot_id ^ ((uint64_t)j * UINT64_C(0x9E3779B97F4A7C15));
        gj.shot_id = psid ? psid : 1u;
        gj.cfg = p->job.cfg;
        if (!(c->flags & 1u)) {
            gj.cfg.hdf_level = Z8_HDF_OFF;
        }
        if (!(c->flags & 2u)) {
            gj.cfg.film_style = Z8_STYLE_OFF;
            gj.cfg.zf_intensity = 0u;
        }
        z8_filmsim_cfg_finalize(&gj.cfg, p->cfg.seq);
        gj.assets = p->job.assets;
        gj.planes[0] = p->job.planes[j];
        gj.cancelled = nfsp_aux_cancel_cb;
        gj.cancel_ctx = p;
        uint32_t stages = 0u;
        gj.stages_applied_out = &stages;
        int rc = z8_filmsim_apply_group_ex(&gj, p->workspace, c->ws_bytes, 0);
        if (rc != Z8_FS_OK) {
            result = 0;
            goto done;
        }
        struct z8_nfsp_plane *d = &p->planes[j];
        if (!p->ops.clean(p->ops.context, d->y, d->y_bytes) ||
            (d->uv && !p->ops.clean(p->ops.context, d->uv, d->uv_bytes))) {
            result = 0;
            goto done;
        }
    }
done:
    __atomic_store_n(c->result, result, __ATOMIC_RELEASE);
}

static Z8_NFSP_NEW_PIPE_TEXT int nfsp_aux_start(struct nfsp_pipe_run *run)
{
    struct z8_native_filmsim_photo *p = run->p;
    if (!p->workspace || run->ws_bytes < Z8_FILMSIM_WORKSPACE_BYTES) {
        return 0;
    }
    uint8_t mask = 0u;
    for (uint32_t j = 0u; j < p->count; ++j) {
        if (j == run->main_idx) {
            continue;
        }
        struct z8_nfsp_plane *d = &p->planes[j];
        if (z8_photo_is_hif10(&d->source)) {
            return 0;
        }
        if (!run->plane_copied[j] || !run->plane_lut_done[j] ||
            run->plane_hdf_done[j] || run->plane_grain_done[j]) {
            continue;
        }
        if (p->job.planes[j].format != Z8_FS_FMT_NV16) {
            return 0;
        }
        mask |= (uint8_t)(1u << j);
    }
    if (!mask) {
        return 0;
    }
    for (uint32_t j = 0u; j < p->count; ++j) {
        if (!(mask & (1u << j)) || run->plane_lut_cleaned[j]) {
            continue;
        }
        struct z8_nfsp_plane *d = &p->planes[j];
        if (!p->ops.clean(p->ops.context, d->y, d->y_bytes) ||
            (d->uv && !p->ops.clean(p->ops.context, d->uv, d->uv_bytes))) {
            return 0;
        }
        run->plane_lut_cleaned[j] = 1u;
    }
    struct nfsp_aux_cpu_run *a = &run->aux;
    memset(a, 0, sizeof(*a));
    a->bg.p = p;
    a->bg.mask = mask;
    a->bg.ws_bytes = run->ws_bytes;
    a->bg.flags = (uint8_t)((run->want_hdf ? 1u : 0u) | (run->run_grain ? 2u : 0u));
    a->bg.result = (volatile int *)(void *)&p->job.planes[NFSP_PREP_MARKER_PLANE].u_bytes;
    __atomic_store_n(a->bg.result, 0, __ATOMIC_RELEASE);
    a->token = v71r7_smp_helper_bg_submit(nfsp_aux_bg_fn, &a->bg, sizeof(a->bg));
    if (!a->token) {
        return 0;
    }
    a->started = 1u;
    run->aux_mask = mask;
    return 1;
}

/* Returns 1 ok, 0 helper failed/restorable, -1 helper join timeout. */
static Z8_NFSP_NEW_PIPE_TEXT int nfsp_aux_finish(struct nfsp_pipe_run *run)
{
    struct nfsp_aux_cpu_run *a = &run->aux;
    if (!a->started || a->joined) {
        return a->ok ? 1 : 0;
    }
    int done = v71r7_smp_helper_bg_wait(a->token, 1500u);
    if (done == 2) {
        a->joined = 1u;
        run->aux_safe = 1u;
        run->aux_ok = a->ok = 0u;
        return 0;
    }
    if (!done) {
        v71r7_smp_helper_bg_cancel(a->token);
        done = v71r7_smp_helper_bg_wait(a->token, 1500u);
        if (done == 2) {
            a->joined = 1u;
            run->aux_safe = 1u;
            run->aux_ok = a->ok = 0u;
            return 0;
        }
    }
    if (!done) {
        v71r7_smp_helper_bg_quarantine(a->token);
        return -1;
    }
    a->joined = 1u;
    a->ok = (__atomic_load_n(a->bg.result, __ATOMIC_ACQUIRE) == 1) ? 1u : 0u;
    run->aux_safe = 1u;
    run->aux_ok = a->ok;
    return a->ok ? 1 : 0;
}

static Z8_NFSP_NEW_PIPE_TEXT int nfsp_aux_restore(struct nfsp_pipe_run *run)
{
    struct z8_native_filmsim_photo *p = run->p;
    for (uint32_t j = 0u; j < p->count; ++j) {
        if (!(run->aux_mask & (1u << j))) {
            continue;
        }
        struct z8_nfsp_plane *d = &p->planes[j];
        size_t yo = (size_t)d->roi_y * d->source.y_stride + d->roi_x;
        size_t co = (size_t)d->roi_y * d->source.uv_stride + d->roi_x;
        if (!copy_rows(p, d->y, d->source.y_address,
                       d->source.y_stride, d->source.storage_height) ||
            !copy_rows(p, d->uv, d->source.uv_address,
                       d->source.uv_stride, d->source.storage_height)) {
            return 0;
        }
        int lrc = nfsp_lut_apply_still_nv16(d->y + yo, d->uv + co,
                                            d->roi_w, d->roi_h,
                                            d->source.y_stride, d->source.uv_stride,
                                            run->lut_cache, run->lut_cache_gen,
                                            run->table);
        if (lrc <= 0) {
            return 0;
        }
        run->plane_copied[j] = run->plane_lut_done[j] = 1u;
        run->plane_hdf_done[j] = run->plane_grain_done[j] = 0u;
        run->plane_cpu_dirty[j] = 1u;
        run->plane_lut_cleaned[j] = 0u;
    }
    return 1;
}

static Z8_NFSP_NEW_PIPE_TEXT void nfsp_pipe_idle(void *opaque, uint32_t rows_done, uint32_t xm6_running)
{
    (void)rows_done;
    struct nfsp_pipe_run *run = (struct nfsp_pipe_run *)opaque;
    if (!run || !run->p || !xm6_running || !run->xm6) {
        return;
    }
    if (__atomic_load_n(&run->xm6->waiters, __ATOMIC_ACQUIRE) != 0u ||
        v71r7_smp_is_pool_suspended()) {
        return;
    }
    struct z8_native_filmsim_photo *p = run->p;
    if (__atomic_load_n(&p->cancel, __ATOMIC_ACQUIRE)) {
        return;
    }
    if (!run->aux_attempted && run->want_hdf && run->run_grain && run->aux_mask) {
        run->aux_attempted = 1u;
        if (!nfsp_aux_start(run)) {
            run->aux_mask = 0u;
        }
    }
    if (!run->pre.done && !run->pre.failed) {
        if (!run->pre.started) {
            if (run->pipe && run->pipe->prelut_ok) {
                (void)nfsp_prelut_start(&run->pre, p, run->pipe, run->table, run->lut_gen);
            } else {
                run->pre.failed = 1u;
            }
        }
        if (run->pre.started) {
            (void)nfsp_prelut_step(&run->pre);
        }
        if (run->pre.done && !run->pre.failed) {
            run->prelut_hit = 1u;
        }
    }
}

static Z8_NFSP_NEW_PIPE_TEXT int nfsp_pipe_idle_grain(void *opaque, uint32_t rows_done,
                                                      uint32_t xm6_running)
{
    nfsp_pipe_idle(opaque, rows_done, xm6_running);
    return 1;
}

struct nfsp_hdf_grain_pipe {
    struct z8_native_filmsim_photo *p;
    void *workspace;
    uint32_t ws_bytes;
    uint64_t shot_id;
    uint32_t hdf_level;
    uint32_t height;
    uint32_t rows_done;
    z8_fs_stage_plane sp;
    uint64_t composite_us;
    int rc;
};

static Z8_NFSP_NEW_PIPE_TEXT void nfsp_hdf_band_clean(void *opaque, uint8_t *y,
                                                      uint32_t y_bytes, uint8_t *c,
                                                      uint32_t c_bytes)
{
    struct nfsp_hdf_grain_pipe *h = (struct nfsp_hdf_grain_pipe *)opaque;
    if (!h || !h->p || !y || !y_bytes) {
        if (h) {
            __atomic_store_n(&h->rc, -1, __ATOMIC_RELEASE);
        }
        return;
    }
    int ok = h->p->ops.clean(h->p->ops.context, y, y_bytes);
    if (ok && c && c_bytes) {
        ok = h->p->ops.clean(h->p->ops.context, c, c_bytes);
    }
    if (!ok) {
        __atomic_store_n(&h->rc, -1, __ATOMIC_RELEASE);
    }
}

static Z8_NFSP_NEW_PIPE_TEXT int nfsp_hdf_grain_prep(void *opaque, uint32_t row_end,
                                                     uint32_t xm6_running)
{
    struct nfsp_hdf_grain_pipe *h = (struct nfsp_hdf_grain_pipe *)opaque;
    if (!h || !h->p) return 0;
    if (__atomic_load_n(&h->rc, __ATOMIC_ACQUIRE) <= 0) return 0;
    if (cancelled_cb(h->p)) {
        __atomic_store_n(&h->rc, -2, __ATOMIC_RELEASE);
        return 0;
    }
    if (row_end > h->height) row_end = h->height;
    if (row_end > h->rows_done) {
        uint64_t t0 = nfsp_perf_now_us(h->p);
        int rc = z8_fs_stage_hdf_composite_rows(h->hdf_level, h->shot_id, &h->sp,
                                                h->workspace, h->ws_bytes,
                                                h->rows_done, row_end,
                                                cancelled_cb, h->p, 1,
                                                h->rows_done > 0u,
                                                nfsp_hdf_band_clean, h);
        uint64_t dt = nfsp_perf_now_us(h->p) - t0;
        h->composite_us += dt;
        (void)xm6_running;
        if (__atomic_load_n(&h->rc, __ATOMIC_ACQUIRE) <= 0) return 0;
        if (rc != Z8_FS_INT_OK) {
            h->rc = (rc == Z8_FS_INT_CANCELLED && h->rows_done == 0u) ? -2 : -1;
            return 0;
        }
        h->rows_done = row_end;
    }
    return 1;
}

static Z8_NFSP_NEW_PIPE_TEXT int nfsp_pipe_finish(struct nfsp_pipe_run *run)
{
    if (!run) {
        return 0;
    }
    if (run->pre.started && !run->pre.done) {
        nfsp_prelut_abort(&run->pre, 0);
    }
    int arc = nfsp_aux_finish(run);
    if (arc < 0) {
        return -1;
    }
    struct z8_native_filmsim_photo *p = run->p;
    if (arc == 1) {
        for (uint32_t j = 0u; j < p->count; ++j) {
            if (!(run->aux_mask & (1u << j))) {
                continue;
            }
            run->plane_copied[j] = run->plane_lut_done[j] = 1u;
            run->plane_hdf_done[j] = run->plane_grain_done[j] = 1u;
            run->plane_cpu_dirty[j] = 0u;
            run->plane_lut_cleaned[j] = 0u;
        }
    } else if (run->aux_attempted && run->aux_safe &&
               !__atomic_load_n(&p->cancel, __ATOMIC_ACQUIRE) &&
               !v71r7_smp_is_pool_suspended()) {
        if (!nfsp_aux_restore(run)) {
            return -1;
        }
    }
    return 0;
}

/* Validate and consume a pre-LUT arena prepared by the previous shot's XM6
 * stage-3 idle hook. Invalidated preparations are discarded so the normal
 * setup path runs from pristine state. Returns 1 when consumed. */
static Z8_NFSP_NEW_PIPE_TEXT int nfsp_prelut_take_resume(struct z8_native_filmsim_photo *p,
                                   uint32_t *lut_gen_out,
                                   uint32_t *flags_out,
                                   uint32_t *cleaned_out,
                                   uint32_t **cache_out)
{
    if (!nfsp_prelut_prepared(p)) {
        return 0;
    }
    const z8_filmsim_plane *m = &p->job.planes[NFSP_PREP_MARKER_PLANE];
    uint32_t flags = m->y_stride;
    uint32_t cgen = m->height;
    uint32_t cleaned = m->c_stride;
    uint32_t crc = m->v_stride;
    uint32_t *cache = (uint32_t *)(void *)m->y;
    uint32_t cur_gen = 0u;
    int ok = (p->active_engines == 0u) &&
             !__atomic_load_n(&p->cancel, __ATOMIC_ACQUIRE) && !p->retire &&
             p->job.abi == Z8_FILMSIM_PIPELINE_ABI &&
             p->job.count == p->count &&
             p->role_plane[Z8_PHOTO_MAIN] < p->count &&
             crc == z8_filmsim_cfg_crc32(&p->cfg) &&
             nfsp_lut_is_active(&cur_gen) && cur_gen == cgen;
    if (ok && p->ops.acquire_assets && !(flags & NFSP_PREP_FLAG_ASSETS)) {
        ok = 0;
    }
    if (ok && p->ops.acquire_assets && !(flags & NFSP_PREP_FLAG_FRAME)) {
        /* A live LUT IO epoch requires the frame hold to survive into the
         * worker; a host/offline slot may legitimately have no epoch. */
        ok = (fx_z8_lut_io_epoch(v71r7_io_gate()) == 0u);
    }
    if (!ok) {
        (void)nfsp_prelut_discard_prepared(p);
        return 0;
    }
    memset(&p->job.planes[NFSP_PREP_MARKER_PLANE], 0, sizeof(p->job.planes[NFSP_PREP_MARKER_PLANE]));
    p->job.cancelled = cancelled_cb;
    p->job.cancel_ctx = p;
    p->job.stages_applied_out = &p->last_stages_applied;
    if (lut_gen_out) *lut_gen_out = cgen;
    if (flags_out) *flags_out = flags;
    if (cleaned_out) *cleaned_out = cleaned;
    if (cache_out) *cache_out = cache;
    return 1;
}
#endif /* NFSP_HAS_V71R7_LUT */

#if Z8_NFSP_HAS_HIF_TAP
static Z8_NFSP_COLD_SECT void nfsp_hif_tap_main(struct z8_native_filmsim_photo *p,
                                                const struct z8_nfsp_plane *d)
{
    uint8_t y32[32], uv32[32];
    memset(y32, 0, sizeof(y32));
    memset(uv32, 0, sizeof(uv32));
    uint32_t y_row = d->source.storage_height >> 1;
    uint32_t uv_row = d->source.storage_height >> 2;
    uint64_t y_off = (uint64_t)y_row * d->source.y_stride;
    uint64_t uv_off = (uint64_t)uv_row * d->source.uv_stride;
    if (y_off + 64u <= d->y_bytes && uv_off + 64u <= d->uv_bytes &&
        source_enter(p, gen_load(p))) {
        const uint8_t *sy = p->ops.map_source(p->ops.context, d->source.y_address + y_off, 64u);
        if (sy) {
            memcpy(y32, sy, 32u);
        }
        const uint8_t *su = p->ops.map_source(p->ops.context, d->source.uv_address + uv_off, 64u);
        if (su) {
            memcpy(uv32, su, 32u);
        }
        source_leave(p);
        filmsim_runtime_record_hif_tap(d->roi_w, d->roi_h, y32, uv32);
    }
}
#endif

/* Only after a failed first allocation, keep trying for a short bounded
 * window while retiring older completed READY slots. This keeps the normal
 * path non-blocking and avoids the c212 mistake of waiting before every
 * allocation (which serialized the burst and caused CHANGED bypasses). */
static Z8_NFSP_LUT_SECT uint8_t *arena_alloc_under_pressure(
    struct z8_native_filmsim_photo *p, uint32_t n, uint32_t requested,
    uint64_t *dma_out, int require_xm6,
    const struct z8_native_filmsim_photo *peer,
    const struct z8_nfsp_pipe_ctx *pipe)
{
    if (p->block_count == 0u && p->ops.pool_valid &&
        !p->ops.pool_valid(p->ops.context)) {
        return 0;
    }
    uint8_t *dst = arena_alloc(p, n, requested, dma_out, require_xm6);
    if (dst || cancelled_cb(p) || p->block_count ||
        (!peer && (!pipe || !pipe->slot_count))) {
        return dst;
    }
    uint64_t start = nfsp_perf_now_us(p);
    for (unsigned spin = 0u; spin < 800u; ++spin) {
        if ((spin & 15u) == 0u && pipe && pipe->slot_count) {
            for (uint32_t i = 0u; i < pipe->slot_count; ++i) {
                struct z8_native_filmsim_photo *q = pipe->slots[i];
                if (!q || q == p || q->retire ||
                    __atomic_load_n(&q->phase, __ATOMIC_ACQUIRE) != Z8_NFSP_READY) {
                    continue;
                }
                (void)z8_nfsp_retire_encoded(q, p->shot_seq);
            }
        }
#if defined(FILMSIM_HOST_TEST) || defined(V71R7_HOST_TEST)
        if (p->ops.yield) {
            p->ops.yield(p->ops.context);
        }
#else
        ((int (*)(uint32_t))(uintptr_t)UINT64_C(0x40187b00))(1u);
#endif
        if (cancelled_cb(p) || p->block_count) {
            return 0;
        }
        if (p->ops.pool_valid && !p->ops.pool_valid(p->ops.context)) {
            return 0;
        }
        if ((spin & 31u) == 31u) {
            dst = arena_alloc(p, n, requested, dma_out, require_xm6);
            if (dst) {
                return dst;
            }
        }
        uint64_t now = nfsp_perf_now_us(p);
        if (start && now >= start && now - start >= UINT64_C(800000)) {
            break;
        }
    }
    return 0;
}

void z8_nfsp_worker(struct z8_native_filmsim_photo *p)
{
    z8_nfsp_worker_pair_pipe(p, NULL, NULL);
}

void z8_nfsp_worker_pair(struct z8_native_filmsim_photo *p,
                         const struct z8_native_filmsim_photo *peer)
{
    z8_nfsp_worker_pair_pipe(p, peer, NULL);
}

Z8_NFSP_NEW_PIPE_TEXT void z8_nfsp_worker_pair_pipe(struct z8_native_filmsim_photo *p,
                              const struct z8_native_filmsim_photo *peer,
                              struct z8_nfsp_pipe_ctx *pipe)
{
    uint32_t expected = Z8_NFSP_PENDING;
    if (!p) {
        return;
    }
    (void)pipe;
    z8_nfsp_reclaim_cancelled(p, 0);
    reap(p);
    if (__atomic_load_n(&p->phase, __ATOMIC_ACQUIRE) == Z8_NFSP_PENDING &&
        !__atomic_load_n(&p->cancel, __ATOMIC_ACQUIRE) && !p->retire &&
        p->ops.pool_valid && !p->ops.pool_valid(p->ops.context)) {
        return;
    }
    /* V71 Post-Roll Starvation Fix: defer starting photo_worker (CPU2 prio 30)
     * BEFORE CAS(PENDING->COPY) & BEFORE ~100MB class24 alloc while Live post-roll
     * (job==1) is active, bounded by 2.0s hard cap and bypassed on cancel/retire. */
    if (__atomic_load_n(&p->phase, __ATOMIC_ACQUIRE) == Z8_NFSP_PENDING &&
        !__atomic_load_n(&p->cancel, __ATOMIC_ACQUIRE) && !p->retire &&
        p->ops.should_defer && p->ops.should_defer(p->ops.context, p->stage_start_us)) {
        return;
    }
    if (!__atomic_compare_exchange_n(&p->phase, &expected, Z8_NFSP_COPY, 0,
                                     __ATOMIC_SEQ_CST, __ATOMIC_ACQUIRE)) {
        return;
    }
    uint64_t worker_start_us = p->ops.time_us ? p->ops.time_us(p->ops.context) : 0u;
    p->yield_slice_us = (uint32_t)worker_start_us;

    int frame_held = 0;
    int hb_entered = 0;
    const struct V71r7StillTable *table = 0;
    int assets_held = 0;
    uint32_t abort_reason = Z8_NFSP_CANCELLED;
    int abort_count_fail = 0;
    int abort_count_bypass = 0;
    int hung_dma_abort = 0;
    uint32_t lut_gen = 0u;
    int raw_only = 0;
    int want_lut = 0;
    int want_hdf = 0;
    int want_grain = 0;
    int run_grain = 0;
    uint32_t main_idx = 0u;
    int main_is_hif10 = 0;
    int any_nv16_for_lut = 0;
    uint32_t ws_bytes = 0u;
    uint32_t lut_cache_bytes = 0u;
    struct z8_xm6_bridge *xm6 = 0;
    const Z8Xm6BridgeOps *xops = 0;
    int try_xm6 = 0;
    uint32_t *lut_cache = 0;
    uint32_t lut_cache_gen = 0u;
    int lut_cache_cpu_dirty = 0;
    int ws_cpu_dirty = 0;
    uint8_t plane_copied[Z8_PHOTO_SOURCE_COUNT];
    uint8_t plane_lut_done[Z8_PHOTO_SOURCE_COUNT];
    uint8_t plane_hdf_done[Z8_PHOTO_SOURCE_COUNT];
    uint8_t plane_grain_done[Z8_PHOTO_SOURCE_COUNT];
    uint8_t plane_cpu_dirty[Z8_PHOTO_SOURCE_COUNT];
    uint8_t plane_lut_cleaned[Z8_PHOTO_SOURCE_COUNT];
    z8_filmsim_assets assets;
    memset(&assets, 0, sizeof(assets));
    uint64_t xm6_total_us = 0u;
    int any_xm6_ok = 0;
#if NFSP_HAS_V71R7_LUT
    int prepared = 0;
    uint32_t prepared_gen = 0u, prepared_flags = 0u, prepared_cleaned = 0u;
    uint32_t *prepared_cache = 0;
    prepared = nfsp_prelut_take_resume(p, &prepared_gen, &prepared_flags,
                                       &prepared_cleaned, &prepared_cache);
    if (prepared) {
        frame_held = (prepared_flags & NFSP_PREP_FLAG_FRAME) ? 1 : 0;
        assets_held = (prepared_flags & NFSP_PREP_FLAG_ASSETS) ? 1 : 0;
        assets = p->job.assets;
        lut_gen = prepared_gen;
        raw_only = (p->snapshot.quality == 1u);
        want_lut = 1;
        want_hdf = z8_filmsim_cfg_needs_hdf(&p->cfg) &&
                   (!raw_only || p->cfg.raw_apply >= Z8_RAW_APPLY_HDF_ONLY);
        want_grain = z8_filmsim_cfg_needs_grain(&p->cfg) &&
                     (!raw_only || p->cfg.raw_apply == Z8_RAW_APPLY_HDF_GRAIN);
        run_grain = want_grain && (assets.zf_maps != 0);
        main_idx = p->role_plane[Z8_PHOTO_MAIN];
        main_is_hif10 = 0;
        any_nv16_for_lut = 1;
        ws_bytes = want_hdf ? Z8_FILMSIM_WORKSPACE_BYTES :
                    (want_grain ? Z8_FILMSIM_GRAIN_WS_MIN : 0u);
        lut_cache_bytes = 64u;
        lut_cache = prepared_cache;
        lut_cache_cpu_dirty = 1;
#if NFSP_HAS_V71R7_LUT
        table = v71r7_lut_still_acquire(lut_gen);
#endif
        xm6 = (struct z8_xm6_bridge *)assets.xm6_bridge;
        xops = (xm6 && xm6->ops) ? xm6->ops : 0;
        int prep_xm6_auto = (xops && p->cfg.xm6_mode == Z8_XM6_MODE_AUTO &&
                             (want_hdf || run_grain));
        try_xm6 = prep_xm6_auto && xops->hw_ready(xm6, p->cfg.xm6_mode);
        if (prep_xm6_auto && !try_xm6) {
            if (!__atomic_load_n(&xm6->still_hung_dma, __ATOMIC_ACQUIRE) &&
                !__atomic_load_n(&xm6->req_in_flight, __ATOMIC_ACQUIRE))
                __atomic_fetch_or(&p->hif_flags, Z8_NFSP_FLAG_AUTO_CPU_ONLY,
                                  __ATOMIC_RELAXED);
            xops->record_fallback(xm6, Z8_XM6_ERR_NOT_READY);
        }
        memset(plane_copied, 0, sizeof(plane_copied));
        memset(plane_lut_done, 0, sizeof(plane_lut_done));
        memset(plane_hdf_done, 0, sizeof(plane_hdf_done));
        memset(plane_grain_done, 0, sizeof(plane_grain_done));
        memset(plane_cpu_dirty, 0, sizeof(plane_cpu_dirty));
        memset(plane_lut_cleaned, 0, sizeof(plane_lut_cleaned));
        for (uint32_t j = 0u; j < p->count; ++j) {
            plane_copied[j] = 1u;
            plane_lut_done[j] = 1u;
            plane_cpu_dirty[j] = 1u;
            plane_lut_cleaned[j] = (uint8_t)((prepared_cleaned >> j) & 1u);
        }
        goto process_ready;
    }
#endif

    if (!nfsp_frame_take(&frame_held)) {
        bypass(p, Z8_NFSP_CANCELLED);
        return;
    }
    nfsp_hb_enter(FX_Z8_STAGE_JPEG_GRADE, p->shot_seq, (uint32_t)(p->generation & UINT32_C(0xffffffff)));
    hb_entered = 1;

    if (cancelled_cb(p)) {
        abort_reason = Z8_NFSP_CANCELLED;
        goto abort_shot;
    }
    if (!plan_group(p)) {
        abort_reason = Z8_NFSP_SOURCE_SPAN;
        abort_count_fail = 1;
        goto abort_shot;
    }
    nfsp_flight(FX_Z8_FLIGHT_JPEG_MAIN_ENTER, 0u, p->shot_seq, p->count,
                p->planes[p->role_plane[Z8_PHOTO_MAIN]].roi_w);

    if (p->ops.acquire_assets) {
        assets_held = p->ops.acquire_assets(p->ops.context, &assets);
    }

    raw_only = (p->snapshot.quality == 1u);
    want_lut = nfsp_lut_is_active(&lut_gen);
    want_hdf = z8_filmsim_cfg_needs_hdf(&p->cfg) &&
               (!raw_only || p->cfg.raw_apply >= Z8_RAW_APPLY_HDF_ONLY);
    want_grain = z8_filmsim_cfg_needs_grain(&p->cfg) &&
                 (!raw_only || p->cfg.raw_apply == Z8_RAW_APPLY_HDF_GRAIN);
    run_grain = want_grain && (assets.zf_maps != 0);

    if (!want_lut && !want_hdf && !want_grain) {
        abort_reason = Z8_NFSP_DISABLED;
        abort_count_bypass = 1;
        goto abort_shot;
    }

    main_idx = p->role_plane[Z8_PHOTO_MAIN];
    main_is_hif10 = z8_photo_is_hif10(&p->planes[main_idx].source);
    /* The review hook can set its bit during COPY or PROCESS. Never
     * overwrite it when recording this shot's format or DSP decision. */
    if (main_is_hif10) __atomic_fetch_or(&p->hif_flags, 1u, __ATOMIC_RELAXED);
    if (main_is_hif10 && !want_hdf && !want_grain) {
        /* 8-bit .cube LUT alone cannot run on 10-bit packed HIF: fail-safe bypass cleanly */
        abort_reason = Z8_NFSP_FORMAT;
        abort_count_bypass = 1;
        goto abort_shot;
    }
    any_nv16_for_lut = 0;
    if (want_lut) {
        for (uint32_t j = 0u; j < p->count; ++j) {
            if (!z8_photo_is_hif10(&p->planes[j].source)) {
                any_nv16_for_lut = 1;
                break;
            }
        }
    }

    /* V71.5 Grain-Only Y-only allocation: Nikon Zf grain modifies Y strictly without
     * touching UV, so when BOTH LUT and HDF are OFF we keep descriptor+32 at native
     * source.uv_address (0-touch, 100% safe for RAW+JPG Job 2 & HIF10!) and cut RAM in half! */
    ws_bytes = want_hdf ? Z8_FILMSIM_WORKSPACE_BYTES :
                (want_grain ? Z8_FILMSIM_GRAIN_WS_MIN : 0u);
    /* Pinned 3D tables need only the row counter and quarantine-safe band
     * bounds. Untabled 3D fallback retains its 4 MiB tagged cache followed
     * by that same 64-byte scratch line. */
    lut_cache_bytes = any_nv16_for_lut ? UINT32_C(0x400000) + 64u : 0u;
#if NFSP_HAS_V71R7_LUT
    /* Acquire before sizing the arena. Every plane in this shot uses that
     * table, so only the independent completion counter needs storage. */
    if (any_nv16_for_lut) {
        table = v71r7_lut_still_acquire(lut_gen);
        if (table) lut_cache_bytes = 64u;
    }
#endif
    uint64_t total = (uint64_t)ws_bytes + (uint64_t)lut_cache_bytes + 4096u;
    for (uint32_t j = 0u; j < p->count; ++j) {
        int need_uv_j = want_hdf || (want_lut && !z8_photo_is_hif10(&p->planes[j].source));
        total += (uint64_t)p->planes[j].y_bytes +
                 (need_uv_j ? (uint64_t)p->planes[j].uv_bytes : 0u) + 1024u;
    }
    if (total > UINT32_MAX) {
        abort_reason = Z8_NFSP_POOL;
        abort_count_fail = 1;
        goto abort_shot;
    }

    memset(&p->job, 0, sizeof(p->job));
    p->job.abi = Z8_FILMSIM_PIPELINE_ABI;
    p->job.count = p->count;
    p->job.analysis_index = main_idx;
    p->job.shot_id = ((uint64_t)p->shot_seq << 32) ^
                     ((uint64_t)(p->generation & UINT32_C(0xffffffff))) ^
                     (p->stage_start_us * UINT64_C(0x9e3779b97f4a7c15));
    if (p->job.shot_id == 0u) {
        p->job.shot_id = 1u;
    }
    p->job.cfg = p->cfg;
    if (raw_only && (!want_hdf || !want_grain)) {
        if (!want_hdf) {
            p->job.cfg.hdf_level = Z8_HDF_OFF;
        }
        if (!want_grain) {
            p->job.cfg.film_style = Z8_STYLE_OFF;
            p->job.cfg.zf_intensity = 0u;
        }
        z8_filmsim_cfg_finalize(&p->job.cfg, p->cfg.seq);
    }
    p->job.assets = assets;
    p->job.cancelled = cancelled_cb;
    p->job.cancel_ctx = p;
    p->job.stages_applied_out = &p->last_stages_applied;

    xm6 = (struct z8_xm6_bridge *)assets.xm6_bridge;
    xops = (xm6 && xm6->ops) ? xm6->ops : 0;
    int xm6_auto = (xops && p->cfg.xm6_mode == Z8_XM6_MODE_AUTO &&
                    (want_hdf || run_grain));
    try_xm6 = xm6_auto && xops->hw_ready(xm6, p->cfg.xm6_mode);
    if (xm6_auto && !try_xm6) {
        /* try_xm6 guards every DSP submission below, for all planes.
         * Only an initial refusal can prove an AUTO shot stayed on ARM.
         * A later IOMMU miss, partial DSP result or timeout cannot. */
        if (!__atomic_load_n(&xm6->still_hung_dma, __ATOMIC_ACQUIRE) &&
            !__atomic_load_n(&xm6->req_in_flight, __ATOMIC_ACQUIRE))
            __atomic_fetch_or(&p->hif_flags, Z8_NFSP_FLAG_AUTO_CPU_ONLY, __ATOMIC_RELAXED);
        xops->record_fallback(xm6, Z8_XM6_ERR_NOT_READY);
    }

    /* This path only uses the CPU alias and the ordinary image DMA
     * addresses. No plane is translated through XM6. Keep every pool,
     * extent, overlap, alignment and cache check in arena_alloc(). */
    int arm_lut = want_lut && !want_hdf && !want_grain &&
                  !raw_only && !main_is_hif10 && p->cfg.raw_apply == Z8_RAW_APPLY_OFF;
    /* The DSP decision also covers HDF and grain. A CPU-only RAW+JPEG
     * shot can use one contiguous arena across an XM6 window boundary.
     * Leave DSP-capable planes padded even if mapping later fails. */
    int combo = want_lut && want_hdf && run_grain &&
                p->snapshot.quality == 0u && !main_is_hif10;
    int pad_xm6 = !arm_lut && !(combo && !try_xm6 &&
                   (p->cfg.xm6_mode == Z8_XM6_MODE_ARM_ONLY ||
                    (__atomic_load_n(&p->hif_flags, __ATOMIC_RELAXED) & Z8_NFSP_FLAG_AUTO_CPU_ONLY)));
    if (p->block_count && (!arm_lut || !nfsp_check_handoff(p, (uint32_t)total))) {
        free_blocks(p);
    }

    for (uint32_t j = 0u; j < p->count; ++j) {
        struct z8_nfsp_plane *d = &p->planes[j];
        int is_hif10 = z8_photo_is_hif10(&d->source);
        int need_uv_j = want_hdf || (want_lut && !is_hif10);
        d->y = arena_alloc_under_pressure(p, d->y_bytes, (uint32_t)total,
                                          &d->y_dma, pad_xm6, peer, pipe);
        total -= d->y_bytes;
        if (need_uv_j && d->y) {
            d->uv = arena_alloc(p, d->uv_bytes, (uint32_t)total, &d->uv_dma, pad_xm6);
            total -= d->uv_bytes;
        } else {
            d->uv = 0;
            d->uv_dma = d->source.uv_address;
        }
        if (!d->y || (need_uv_j && !d->uv)) {
            abort_reason = Z8_NFSP_POOL;
            abort_count_fail = 1;
            goto abort_shot;
        }
        put64_le(d->descriptor + 24u, d->y_dma);
        if (need_uv_j) {
            put64_le(d->descriptor + 32u, d->uv_dma);
        }
        size_t x_off_b = is_hif10 ? ((size_t)(d->roi_x / 3u) * 4u) : (size_t)d->roi_x;
        size_t yo = (size_t)d->roi_y * d->source.y_stride + x_off_b;
        size_t co = (size_t)(is_hif10 ? (d->roi_y >> 1) : d->roi_y) * d->source.uv_stride + x_off_b;
        p->job.planes[j].y = d->y + yo;
        p->job.planes[j].c = need_uv_j ? (d->uv + co) : 0;
        p->job.planes[j].y_bytes = d->y_bytes - yo;
        p->job.planes[j].c_bytes = need_uv_j ? (d->uv_bytes - co) : 0u;
        p->job.planes[j].width = d->roi_w;
        p->job.planes[j].height = d->roi_h;
        p->job.planes[j].y_stride = d->source.y_stride;
        p->job.planes[j].c_stride = need_uv_j ? d->source.uv_stride : 0u;
        p->job.planes[j].format = is_hif10 ? 0u : Z8_FS_FMT_NV16;
        p->job.planes[j].is_full_res = (j == main_idx) ? 1u : 0u;
    }

    uint64_t ws_dma = 0u;
    if (ws_bytes > 0u) {
        p->workspace = arena_alloc(p, ws_bytes, (uint32_t)total, &ws_dma, pad_xm6);
        total -= ws_bytes;
        if (!p->workspace) {
            abort_reason = Z8_NFSP_POOL;
            abort_count_fail = 1;
            goto abort_shot;
        }
    } else {
        p->workspace = 0;
    }

    if (lut_cache_bytes > 0u) {
        uint64_t cache_dma = 0u;
        lut_cache = (uint32_t *)(void *)arena_alloc(p, lut_cache_bytes, (uint32_t)total,
                                                   &cache_dma, pad_xm6);
        total -= lut_cache_bytes;
        if (!lut_cache) {
            abort_reason = Z8_NFSP_POOL;
            abort_count_fail = 1;
            goto abort_shot;
        }
    }

    memset(plane_copied, 0, sizeof(plane_copied));
    memset(plane_lut_done, 0, sizeof(plane_lut_done));
    memset(plane_hdf_done, 0, sizeof(plane_hdf_done));
    memset(plane_grain_done, 0, sizeof(plane_grain_done));
    memset(plane_cpu_dirty, 0, sizeof(plane_cpu_dirty));
    memset(plane_lut_cleaned, 0, sizeof(plane_lut_cleaned));

#if Z8_NFSP_HAS_HIF_TAP
    if (main_is_hif10) {
        nfsp_hif_tap_main(p, &p->planes[main_idx]);
    }
#endif

    for (uint32_t j = 0u; j < p->count; ++j) {
        struct z8_nfsp_plane *d = &p->planes[j];
        int is_hif10 = z8_photo_is_hif10(&d->source);
        int want_lut_j = want_lut && !is_hif10;
        uint32_t uv_rows = is_hif10 ? (d->source.storage_height >> 1) : d->source.storage_height;
        uint32_t hdf_fmt = is_hif10 ? Z8_XM6_FMT_HIF10_420 : Z8_XM6_FMT_NV16;
        if (cancelled_cb(p)) {
            abort_reason = Z8_NFSP_CANCELLED;
            abort_count_fail = 1;
            goto abort_shot;
        }
        nfsp_hb_progress();

        if (!want_lut_j && try_xm6 && xops->hw_ready(xm6, p->cfg.xm6_mode)) {
            int is_full_frame = (d->roi_x == 0u && d->roi_y == 0u &&
                                 d->roi_w == d->source.storage_width &&
                                 d->roi_h == d->source.storage_height);
            uint8_t reduced_res = (j == main_idx) ? 0u : 1u;
            uint8_t grain_red = (uint8_t)(reduced_res | (is_hif10 ? Z8_XM6_ZF_GRAIN_REDUCED_HIF10 : 0u));
            uint32_t grain_seed = xops->fold_grain_seed(
                p->job.shot_id ^ ((uint64_t)j * UINT64_C(0x9E3779B97F4A7C15)));
            int can_grain_xm6 = run_grain && (assets.xm6_zf_raw_buf != 0);
            int can_fuse = (j != main_idx) &&
                           nfsp_can_fuse_hdf_grain(xops, want_hdf, can_grain_xm6,
                                                   p->cfg.zf_size, reduced_res, is_hif10);
            uint32_t dt_us = 0u;

            if (is_full_frame) {
                /* Site 1: Full-frame zero-copy out-of-place: src=source.dma -> out=shadow.dma
                 * (skips ~90 MiB copy_rows AND ~90 MiB D-Cache clean!).
                 * Pre-check 64B start window on source so OOB source planes (e.g. 0x8D9...
                 * SMALL/MEDIUM) jump directly to shadow copy + in-place XM6 without
                 * incrementing xm6->fallback_cnt. */
                if (want_hdf) {
                    int hrc = Z8_XM6_STILL_FALLBACK_CLEAN;
                    int src_in_win = xops->check_iommu(xm6, d->source.y_address, 64u) &&
                                     xops->check_iommu(xm6, d->source.uv_address, 64u);
                    if (src_in_win) {
                        if (!source_enter(p, gen_load(p))) {
                            abort_reason = Z8_NFSP_CANCELLED;
                            abort_count_fail = 1;
                            goto abort_shot;
                        }
                        hrc = can_fuse
                                  ? xops->still_hdf_fused(xm6, p->cfg.xm6_mode,
                                                          d->source.y_address, d->source.uv_address,
                                                          d->y_dma, d->uv_dma,
                                                          d->roi_w, d->roi_h,
                                                          d->source.y_stride, d->source.uv_stride,
                                                          d->y_bytes, d->uv_bytes,
                                                          Z8_HDF_SPEC_PACK(p->cfg.hdf_level, p->cfg.hdf_style), hdf_fmt,
                                                          p->cfg.zf_intensity, p->cfg.zf_size,
                                                          p->cfg.zf_blur_mode, reduced_res,
                                                          grain_seed, assets.xm6_zf_raw_buf, &dt_us)
                                  : xops->still_hdf(xm6, p->cfg.xm6_mode,
                                                    d->source.y_address, d->source.uv_address,
                                                    d->y_dma, d->uv_dma,
                                                    d->roi_w, d->roi_h,
                                                    d->source.y_stride, d->source.uv_stride,
                                                    d->y_bytes, d->uv_bytes,
                                                    Z8_HDF_SPEC_PACK(p->cfg.hdf_level, p->cfg.hdf_style), hdf_fmt, &dt_us);
                        source_leave(p);

                        if (nfsp_xm6_is_hung_dma(hrc, xm6)) {
                            hung_dma_abort = 1;
                            abort_reason = Z8_NFSP_TIMEOUT;
                            abort_count_fail = 1;
                            goto abort_shot;
                        }
                    }
                    if (hrc == Z8_XM6_STILL_FALLBACK_CLEAN &&
                        xops->hw_ready(xm6, p->cfg.xm6_mode) &&
                        (!src_in_win ||
                         !xops->check_iommu(xm6, d->source.y_address, d->y_bytes) ||
                         !xops->check_iommu(xm6, d->source.uv_address, d->uv_bytes)) &&
                        xops->check_iommu(xm6, d->y_dma, 64u) &&
                        xops->check_iommu(xm6, d->uv_dma, 64u)) {
                        /* V71.7-r19 / V71.8 Source-OOB in-place retry: copy source -> shadow once,
                         * clean shadow, and execute XM6 in-place on IOMMU-mapped shadow! */
                        if (!copy_rows(p, d->y, d->source.y_address, d->source.y_stride, d->source.storage_height) ||
                            !copy_rows(p, d->uv, d->source.uv_address, d->source.uv_stride, uv_rows)) {
                            abort_reason = Z8_NFSP_CANCELLED;
                            abort_count_fail = 1;
                            goto abort_shot;
                        }
                        plane_copied[j] = 1u;
                        plane_cpu_dirty[j] = 1u;
                        int cl_ok = p->ops.clean(p->ops.context, d->y, d->y_bytes) &&
                                    p->ops.clean(p->ops.context, d->uv, d->uv_bytes);
                        if (cl_ok) {
                            plane_cpu_dirty[j] = 0u;
                            hrc = can_fuse
                                      ? xops->still_hdf_fused(xm6, p->cfg.xm6_mode,
                                                              d->y_dma, d->uv_dma,
                                                              d->y_dma, d->uv_dma,
                                                              d->roi_w, d->roi_h,
                                                              d->source.y_stride, d->source.uv_stride,
                                                              d->y_bytes, d->uv_bytes,
                                                              Z8_HDF_SPEC_PACK(p->cfg.hdf_level, p->cfg.hdf_style), hdf_fmt,
                                                              p->cfg.zf_intensity, p->cfg.zf_size,
                                                              p->cfg.zf_blur_mode, reduced_res,
                                                              grain_seed, assets.xm6_zf_raw_buf, &dt_us)
                                      : xops->still_hdf(xm6, p->cfg.xm6_mode,
                                                        d->y_dma, d->uv_dma,
                                                        d->y_dma, d->uv_dma,
                                                        d->roi_w, d->roi_h,
                                                        d->source.y_stride, d->source.uv_stride,
                                                        d->y_bytes, d->uv_bytes,
                                                        Z8_HDF_SPEC_PACK(p->cfg.hdf_level, p->cfg.hdf_style), hdf_fmt, &dt_us);
                            if (nfsp_xm6_is_hung_dma(hrc, xm6)) {
                                hung_dma_abort = 1;
                                abort_reason = Z8_NFSP_TIMEOUT;
                                abort_count_fail = 1;
                                goto abort_shot;
                            }
                            if (hrc == Z8_XM6_STILL_FALLBACK_DIRTY) {
                                /* Recopy pristine source below before ARM NEON fallback */
                                plane_copied[j] = 0u;
                            }
                        }
                    }
                    if (hrc == Z8_XM6_STILL_OK) {
                        plane_copied[j] = 1u;
                        plane_hdf_done[j] = 1u;
                        plane_cpu_dirty[j] = 0u;
                        any_xm6_ok = 1;
                        xm6_total_us += dt_us;
                        if (can_fuse) {
                            plane_grain_done[j] = 1u;
                        }

                        if (run_grain && !plane_grain_done[j]) {
                            int grc = Z8_XM6_STILL_FALLBACK_CLEAN;
                            if (can_grain_xm6 && xops->hw_ready(xm6, p->cfg.xm6_mode)) {
                                /* Stage 2: Slot 39 in-place directly on shadow.dma Y in DRAM */
                                grc = xops->still_grain(xm6, p->cfg.xm6_mode,
                                                        d->y_dma, d->y_dma,
                                                        d->roi_w, d->roi_h,
                                                        d->source.y_stride, d->y_bytes,
                                                        p->cfg.zf_intensity, p->cfg.zf_size,
                                                        p->cfg.zf_blur_mode, grain_red,
                                                        grain_seed, assets.xm6_zf_raw_buf, &dt_us);
                            }
                            if (nfsp_xm6_is_hung_dma(grc, xm6)) {
                                hung_dma_abort = 1;
                                abort_reason = Z8_NFSP_TIMEOUT;
                                abort_count_fail = 1;
                                goto abort_shot;
                            }
                            if (grc == Z8_XM6_STILL_OK) {
                                plane_grain_done[j] = 1u;
                                xm6_total_us += dt_us;
                            } else if (grc == Z8_XM6_STILL_FALLBACK_CLEAN) {
                                /* Shadow DRAM holds clean Stage 1 HDF; invalidate CPU cache before ARM Grain */
                                (void)p->ops.clean(p->ops.context, d->y, d->y_bytes);
                            } else {
                                /* Mid-execution timeout on Stage 2: source.dma is still 100% pristine */
                                plane_copied[j] = 0u;
                                plane_hdf_done[j] = 0u;
                                plane_grain_done[j] = 0u;
                            }
                        }
                    }
                } else if (can_grain_xm6) {
                    /* Grain-only out-of-place: src=source.y_address -> out=shadow.y_dma */
                    int grc = Z8_XM6_STILL_FALLBACK_CLEAN;
                    int src_in_win = xops->check_iommu(xm6, d->source.y_address, 64u);
                    if (src_in_win) {
                        if (!source_enter(p, gen_load(p))) {
                            abort_reason = Z8_NFSP_CANCELLED;
                            abort_count_fail = 1;
                            goto abort_shot;
                        }
                        grc = xops->still_grain(xm6, p->cfg.xm6_mode,
                                                d->source.y_address, d->y_dma,
                                                d->roi_w, d->roi_h,
                                                d->source.y_stride, d->y_bytes,
                                                p->cfg.zf_intensity, p->cfg.zf_size,
                                                p->cfg.zf_blur_mode, grain_red,
                                                grain_seed, assets.xm6_zf_raw_buf, &dt_us);
                        source_leave(p);

                        if (nfsp_xm6_is_hung_dma(grc, xm6)) {
                            hung_dma_abort = 1;
                            abort_reason = Z8_NFSP_TIMEOUT;
                            abort_count_fail = 1;
                            goto abort_shot;
                        }
                    }
                    if (grc == Z8_XM6_STILL_FALLBACK_CLEAN &&
                        xops->hw_ready(xm6, p->cfg.xm6_mode) &&
                        (!src_in_win || !xops->check_iommu(xm6, d->source.y_address, d->y_bytes)) &&
                        xops->check_iommu(xm6, d->y_dma, 64u)) {
                        if (!copy_rows(p, d->y, d->source.y_address, d->source.y_stride, d->source.storage_height)) {
                            abort_reason = Z8_NFSP_CANCELLED;
                            abort_count_fail = 1;
                            goto abort_shot;
                        }
                        plane_copied[j] = 1u;
                        plane_cpu_dirty[j] = 1u;
                        int cl_ok = p->ops.clean(p->ops.context, d->y, d->y_bytes);
                        if (cl_ok) {
                            plane_cpu_dirty[j] = 0u;
                            grc = xops->still_grain(xm6, p->cfg.xm6_mode,
                                                    d->y_dma, d->y_dma,
                                                    d->roi_w, d->roi_h,
                                                    d->source.y_stride, d->y_bytes,
                                                    p->cfg.zf_intensity, p->cfg.zf_size,
                                                    p->cfg.zf_blur_mode, grain_red,
                                                    grain_seed, assets.xm6_zf_raw_buf, &dt_us);
                            if (nfsp_xm6_is_hung_dma(grc, xm6)) {
                                hung_dma_abort = 1;
                                abort_reason = Z8_NFSP_TIMEOUT;
                                abort_count_fail = 1;
                                goto abort_shot;
                            }
                            if (grc == Z8_XM6_STILL_FALLBACK_DIRTY) {
                                plane_copied[j] = 0u;
                            }
                        }
                    }
                    if (grc == Z8_XM6_STILL_OK) {
                        plane_copied[j] = 1u;
                        plane_grain_done[j] = 1u;
                        plane_cpu_dirty[j] = 0u;
                        any_xm6_ok = 1;
                        xm6_total_us += dt_us;
                    }
                }
            } else {
                /* Site 2: Cropped ROI / letterboxed thumbnail: preserve borders via copy_rows first,
                 * then chunked clean + in-place XM6 if ROI start lies inside Core 0 IOMMU. */
                if (!copy_rows(p, d->y, d->source.y_address, d->source.y_stride, d->source.storage_height) ||
                    (d->uv && !copy_rows(p, d->uv, d->source.uv_address, d->source.uv_stride, uv_rows))) {
                    abort_reason = Z8_NFSP_CANCELLED;
                    abort_count_fail = 1;
                    goto abort_shot;
                }
                plane_copied[j] = 1u;
                plane_cpu_dirty[j] = 1u;

                size_t x_off_b = is_hif10 ? ((size_t)(d->roi_x / 3u) * 4u) : (size_t)d->roi_x;
                size_t yo = (size_t)d->roi_y * d->source.y_stride + x_off_b;
                size_t co = (size_t)(is_hif10 ? (d->roi_y >> 1) : d->roi_y) * d->source.uv_stride + x_off_b;
                uint32_t y_roi_span = (uint32_t)(d->y_bytes - yo);
                uint32_t c_roi_span = d->uv ? (uint32_t)(d->uv_bytes - co) : 0u;
                int iommu_ok = xops->check_iommu(xm6, d->y_dma + yo, 64u) &&
                               (!want_hdf || xops->check_iommu(xm6, d->uv_dma + co, 64u));
                if (iommu_ok) {
                    int cl_ok = p->ops.clean(p->ops.context, d->y, d->y_bytes) &&
                                (!d->uv || p->ops.clean(p->ops.context, d->uv, d->uv_bytes));
                    if (cl_ok) {
                        plane_cpu_dirty[j] = 0u;
                        int dirty_abort = 0;
                        if (want_hdf) {
                            int hrc = can_fuse
                                          ? xops->still_hdf_fused(xm6, p->cfg.xm6_mode,
                                                                  d->y_dma + yo, d->uv_dma + co,
                                                                  d->y_dma + yo, d->uv_dma + co,
                                                                  d->roi_w, d->roi_h,
                                                                  d->source.y_stride, d->source.uv_stride,
                                                                  y_roi_span, c_roi_span,
                                                                  Z8_HDF_SPEC_PACK(p->cfg.hdf_level, p->cfg.hdf_style), hdf_fmt,
                                                                  p->cfg.zf_intensity, p->cfg.zf_size,
                                                                  p->cfg.zf_blur_mode, reduced_res,
                                                                  grain_seed, assets.xm6_zf_raw_buf, &dt_us)
                                          : xops->still_hdf(xm6, p->cfg.xm6_mode,
                                                            d->y_dma + yo, d->uv_dma + co,
                                                            d->y_dma + yo, d->uv_dma + co,
                                                            d->roi_w, d->roi_h,
                                                            d->source.y_stride, d->source.uv_stride,
                                                            y_roi_span, c_roi_span,
                                                            Z8_HDF_SPEC_PACK(p->cfg.hdf_level, p->cfg.hdf_style), hdf_fmt, &dt_us);
                            if (nfsp_xm6_is_hung_dma(hrc, xm6)) {
                                hung_dma_abort = 1;
                                abort_reason = Z8_NFSP_TIMEOUT;
                                abort_count_fail = 1;
                                goto abort_shot;
                            }
                            if (hrc == Z8_XM6_STILL_OK) {
                                plane_hdf_done[j] = 1u;
                                if (can_fuse) {
                                    plane_grain_done[j] = 1u;
                                }
                                any_xm6_ok = 1;
                                xm6_total_us += dt_us;
                            } else if (hrc == Z8_XM6_STILL_FALLBACK_DIRTY) {
                                dirty_abort = 1;
                            }
                        }
                        if (!dirty_abort && run_grain && !plane_grain_done[j] &&
                            (!want_hdf || plane_hdf_done[j])) {
                            int grc = Z8_XM6_STILL_FALLBACK_CLEAN;
                            if (can_grain_xm6 && xops->hw_ready(xm6, p->cfg.xm6_mode)) {
                                grc = xops->still_grain(xm6, p->cfg.xm6_mode,
                                                        d->y_dma + yo, d->y_dma + yo,
                                                        d->roi_w, d->roi_h,
                                                        d->source.y_stride, y_roi_span,
                                                        p->cfg.zf_intensity, p->cfg.zf_size,
                                                        p->cfg.zf_blur_mode, grain_red,
                                                        grain_seed, assets.xm6_zf_raw_buf, &dt_us);
                            }
                            if (nfsp_xm6_is_hung_dma(grc, xm6)) {
                                hung_dma_abort = 1;
                                abort_reason = Z8_NFSP_TIMEOUT;
                                abort_count_fail = 1;
                                goto abort_shot;
                            }
                            if (grc == Z8_XM6_STILL_OK) {
                                plane_grain_done[j] = 1u;
                                any_xm6_ok = 1;
                                xm6_total_us += dt_us;
                            } else if (grc == Z8_XM6_STILL_FALLBACK_DIRTY) {
                                dirty_abort = 1;
                            } else if (plane_hdf_done[j]) {
                                (void)p->ops.clean(p->ops.context, d->y, d->y_bytes);
                            }
                        }
                        if (dirty_abort) {
                            /* Re-copy pristine source rows before ARM NEON fallback */
                            plane_copied[j] = 0u;
                            plane_hdf_done[j] = 0u;
                            plane_grain_done[j] = 0u;
                        }
                    }
                } else {
                    xops->record_fallback(xm6, Z8_XM6_ERR_IOMMU_OOB);
                }
            }
        }

#if NFSP_HAS_V71R7_LUT
        if (!plane_copied[j] && j == main_idx && want_lut_j && run_grain &&
            table) {
            struct nfsp_pipe_result pr;
            int prc = nfsp_try_pipe_lut_grain(p, j, lut_gen, lut_cache, &lut_cache_gen,
                                              table, xm6, xops, want_hdf,
                                              assets.xm6_zf_raw_buf, &pr);
            if (prc < 0) {
                hung_dma_abort = (prc == -2 || prc == -3);
                abort_reason = hung_dma_abort ? Z8_NFSP_TIMEOUT : Z8_NFSP_CANCELLED;
                abort_count_fail = hung_dma_abort;
                goto abort_shot;
            }
            if (prc > 0) {
                plane_copied[j] = plane_lut_done[j] = plane_grain_done[j] = 1u;
                plane_cpu_dirty[j] = 0u;
                plane_lut_cleaned[j] = 0u;
                lut_cache_cpu_dirty = 1;
                any_xm6_ok = 1;
                xm6_total_us += pr.xm6_us;
            }
        }

        if (!plane_copied[j] && want_lut_j && (j == main_idx || table)) {
            /* Fuse native source reads directly with pinned 3D table writes
             * into the private shadow. Pure LUT rows are cleaned as they
             * publish; HDF/Grain keep the shadow visible to the XM6 chain or
             * the later ARM fallback. */
            int publish = table && !want_hdf && !want_grain;
            int clean_rows = !publish && try_xm6 && xops && (want_hdf || run_grain) &&
                             xops->check_iommu(xm6, d->y_dma, 64u) &&
                             (!want_hdf || xops->check_iommu(xm6, d->uv_dma, 64u)) &&
                             d->source.y_stride == d->source.uv_stride &&
                             (d->source.y_stride & 63u) == 0u;
            int rc = nfsp_grade_native(p, j, lut_gen, lut_cache, &lut_cache_gen, table,
                                       publish, clean_rows, 0u, d->roi_h);
            if (rc < 0) {
                hung_dma_abort = (rc == -2);
                abort_reason = hung_dma_abort ? Z8_NFSP_TIMEOUT : Z8_NFSP_CANCELLED;
                abort_count_fail = hung_dma_abort;
                goto abort_shot;
            }
            if (rc > 0) {
                plane_copied[j] = plane_lut_done[j] = 1u;
                plane_cpu_dirty[j] = !publish;
                plane_lut_cleaned[j] = (uint8_t)(clean_rows && !publish);
                lut_cache_cpu_dirty = 1;
            }
        }
#endif
        if (!plane_copied[j]) {
            if (!copy_rows(p, d->y, d->source.y_address, d->source.y_stride, d->source.storage_height) ||
                (d->uv && !copy_rows(p, d->uv, d->source.uv_address, d->source.uv_stride, uv_rows))) {
                abort_reason = Z8_NFSP_CANCELLED;
                abort_count_fail = 1;
                goto abort_shot;
            }
            plane_copied[j] = 1u;
            plane_cpu_dirty[j] = 1u;
        }
    }

    struct z8_photo_snapshot now;
    struct source_reader reader = {p, gen_load(p)};
    if (!z8_photo_snapshot_read(snapshot_read, &reader, p->context, &now) ||
        memcmp(&now, &p->snapshot, sizeof(now)) != 0) {
        abort_reason = Z8_NFSP_CHANGED;
        abort_count_fail = 1;
        goto abort_shot;
    }

    __atomic_store_n(&p->source_reads_done, 1u, __ATOMIC_RELEASE);
    if (p->ops.time_us) {
        p->copy_done_us = p->ops.time_us(p->ops.context);
    }
#if NFSP_HAS_V71R7_LUT
process_ready:
#endif
    __atomic_store_n(&p->phase, Z8_NFSP_PROCESS, __ATOMIC_RELEASE);
    nfsp_hb_enter(FX_Z8_STAGE_JPEG_GRADE, p->shot_seq, (uint32_t)(want_lut | (want_hdf << 1) | (run_grain << 2)));
    hb_entered = 1;
    nfsp_flight(FX_Z8_FLIGHT_JPEG_GRADE_START, 0u, p->shot_seq,
                (uint32_t)(want_lut | (want_hdf << 1) | (run_grain << 2)), 0u);

    /* V71.7 Stage 0: Apply 3D/fallback .cube LUT via SMP + NEON/Scalar (with 4 MiB cache)
     * strictly BEFORE Stage 1 HDF & Stage 2 Grain. */
    if (want_lut) {
        for (uint32_t j = 0u; j < p->count; ++j) {
            if ((plane_lut_done[j] && !plane_cpu_dirty[j]) ||
                z8_photo_is_hif10(&p->planes[j].source)) {
                continue;
            }
            if (cancelled_cb(p)) {
                p->kernel_result = Z8_FS_CANCELLED;
                goto process_done;
            }
            struct z8_nfsp_plane *d = &p->planes[j];
            size_t yo = (size_t)d->roi_y * d->source.y_stride + d->roi_x;
            size_t co = (size_t)d->roi_y * d->source.uv_stride + d->roi_x;
            int lrc = plane_lut_done[j] ? 1 :
                      nfsp_lut_apply_still_nv16(d->y + yo, d->uv + co,
                                                d->roi_w, d->roi_h,
                                                d->source.y_stride, d->source.uv_stride,
                                                lut_cache,
                                                &lut_cache_gen, table);
            if (lut_cache) {
                lut_cache_cpu_dirty = 1;
            }
            nfsp_hb_progress();
            if (lrc == -2) {
                hung_dma_abort = 1;
                abort_reason = Z8_NFSP_TIMEOUT;
                abort_count_fail = 1;
                goto abort_shot;
            }
            if (lrc == -1) {
                p->kernel_result = Z8_FS_CANCELLED;
                goto process_done;
            }
            if (lrc <= 0) {
                p->kernel_result = Z8_FS_E_INTERNAL;
                goto process_done;
            }
            plane_lut_done[j] = 1u;
            plane_cpu_dirty[j] = 1u;

            /* Optional XM6 Stage 1 HDF + Stage 2 Grain chaining directly after CPU 3D LUT */
            int need_xm6_j = (want_hdf && !plane_hdf_done[j]) ||
                             (run_grain && !plane_grain_done[j]);
            if (need_xm6_j && try_xm6 && xops->hw_ready(xm6, p->cfg.xm6_mode)) {
                uint32_t y_roi_span = (uint32_t)(d->y_bytes - yo);
                uint32_t c_roi_span = (uint32_t)(d->uv_bytes - co);
                int iommu_ok = xops->check_iommu(xm6, d->y_dma + yo, 64u) &&
                               (!want_hdf || xops->check_iommu(xm6, d->uv_dma + co, 64u));
                if (iommu_ok) {
                    int cl_ok = 1;
                    if (plane_lut_cleaned[j]) {
                        plane_lut_cleaned[j] = 0u;
                    } else {
                        cl_ok = p->ops.clean(p->ops.context, d->y, d->y_bytes) &&
                                p->ops.clean(p->ops.context, d->uv, d->uv_bytes);
                    }
                    if (cl_ok) {
                    uint8_t reduced_res = (j == main_idx) ? 0u : 1u;
                    uint32_t grain_seed = xops->fold_grain_seed(
                        p->job.shot_id ^ ((uint64_t)j * UINT64_C(0x9E3779B97F4A7C15)));
                    int can_grain_xm6 = run_grain && (assets.xm6_zf_raw_buf != 0);
                    int can_fuse = (j != main_idx) &&
                                   nfsp_can_fuse_hdf_grain(xops, want_hdf, can_grain_xm6,
                                                           p->cfg.zf_size, reduced_res, 0);
                    uint32_t dt_us = 0u;
                    plane_cpu_dirty[j] = 0u;
                    int main_arm_hdf_done = 0;
#if NFSP_HAS_V71R7_LUT
                    if (j == main_idx && want_lut && want_hdf && can_grain_xm6 &&
                        xops->still_grain_pipe && p->cfg.xm6_mode == Z8_XM6_MODE_AUTO &&
                        d->roi_x == 0u && d->roi_y == 0u &&
                        d->roi_w == d->source.storage_width &&
                        d->roi_h == d->source.storage_height &&
                        d->source.y_stride == d->source.uv_stride &&
                        (d->source.y_stride & 63u) == 0u &&
                        (d->roi_w & 31u) == 0u && d->roi_h >= 32u &&
                        d->y && d->uv &&
                        (uint64_t)d->roi_w * (uint64_t)d->roi_h > NFSP_ARM_HDF_MIN_PIXELS &&
                        p->workspace && ws_bytes >= Z8_FILMSIM_WORKSPACE_BYTES) {
                        struct nfsp_hdf_grain_pipe hp;
                        memset(&hp, 0, sizeof(hp));
                        hp.p = p;
                        hp.workspace = p->workspace;
                        hp.ws_bytes = ws_bytes;
                        hp.shot_id = p->job.shot_id;
                        hp.hdf_level = Z8_HDF_SPEC_PACK(p->cfg.hdf_level, p->cfg.hdf_style);
                        hp.height = d->roi_h;
                        hp.rc = 1;
                        const z8_filmsim_plane *jp = &p->job.planes[j];
                        hp.sp.y = jp->y;
                        hp.sp.c = jp->c;
                        hp.sp.y_bytes = jp->y_bytes;
                        hp.sp.c_bytes = jp->c_bytes;
                        hp.sp.width = jp->width;
                        hp.sp.height = jp->height;
                        hp.sp.y_stride = jp->y_stride;
                        hp.sp.c_stride = jp->c_stride;
                        hp.sp.format = Z8_FS_INT_FMT_NV16;
                        hp.sp.is_full_res = 1u;
                        int prc = z8_fs_stage_hdf_prepare(
                            hp.hdf_level, hp.shot_id, &hp.sp,
                            hp.workspace, hp.ws_bytes, cancelled_cb, p, 1);
                        if (prc == Z8_FS_INT_CANCELLED ||
                            prc == Z8_FS_INT_CANCELLED_DIRTY) {
                            p->kernel_result = Z8_FS_CANCELLED;
                            goto process_done;
                        }
                        if (prc == Z8_FS_INT_OK) {
                            int grc = xops->still_grain_pipe(
                                xm6, p->cfg.xm6_mode,
                                d->y_dma + yo, d->y_dma + yo,
                                d->roi_w, d->roi_h,
                                d->source.y_stride, y_roi_span,
                                p->cfg.zf_intensity, p->cfg.zf_size,
                                p->cfg.zf_blur_mode, reduced_res,
                                grain_seed, assets.xm6_zf_raw_buf,
                                nfsp_hdf_grain_prep, &hp, &dt_us);
                            if (hp.rc == -2 || (cancelled_cb(p) && grc != Z8_XM6_STILL_OK)) {
                                p->kernel_result = Z8_FS_CANCELLED;
                                goto process_done;
                            }
                            if (nfsp_xm6_is_hung_dma(grc, xm6)) {
                                hung_dma_abort = 1;
                                abort_reason = Z8_NFSP_TIMEOUT;
                                abort_count_fail = 1;
                                goto abort_shot;
                            }
                            if (grc == Z8_XM6_STILL_FALLBACK_DIRTY) {
                                p->kernel_result = Z8_FS_E_INTERNAL;
                                goto process_done;
                            }
                            if (grc == Z8_XM6_STILL_OK) {
                                if (hp.rc <= 0 || hp.rows_done != hp.height) {
                                    p->kernel_result = Z8_FS_E_INTERNAL;
                                    goto process_done;
                                }
                                plane_hdf_done[j] = 1u;
                                plane_grain_done[j] = 1u;
                                any_xm6_ok = 1;
                                xm6_total_us += dt_us;
                                ws_cpu_dirty = 1;
                                main_arm_hdf_done = 1;
                            } else if (grc == Z8_XM6_STILL_FALLBACK_CLEAN && hp.rc > 0) {
                                if (hp.rows_done < hp.height) {
                                    uint64_t t_rem = nfsp_perf_now_us(p);
                                    int crc = z8_fs_stage_hdf_composite_rows(
                                        hp.hdf_level, hp.shot_id, &hp.sp,
                                        hp.workspace, hp.ws_bytes,
                                        hp.rows_done, hp.height,
                                        cancelled_cb, p, 1,
                                        hp.rows_done > 0u,
                                        nfsp_hdf_band_clean, &hp);
                                    hp.composite_us += nfsp_perf_now_us(p) - t_rem;
                                    if (crc == Z8_FS_INT_OK &&
                                        __atomic_load_n(&hp.rc, __ATOMIC_ACQUIRE) > 0) {
                                        hp.rows_done = hp.height;
                                    }
                                }
                                if (hp.rows_done == hp.height &&
                                    __atomic_load_n(&hp.rc, __ATOMIC_ACQUIRE) > 0) {
                                    plane_hdf_done[j] = 1u;
                                    ws_cpu_dirty = 1;
                                    main_arm_hdf_done = 1;
                                } else if (hp.rc == -2 || cancelled_cb(p)) {
                                    p->kernel_result = Z8_FS_CANCELLED;
                                    goto process_done;
                                } else {
                                    p->kernel_result = Z8_FS_E_INTERNAL;
                                    goto process_done;
                                }
                            } else {
                                if (hp.rc == -2 || cancelled_cb(p)) {
                                    p->kernel_result = Z8_FS_CANCELLED;
                                    goto process_done;
                                }
                                p->kernel_result = Z8_FS_E_INTERNAL;
                                goto process_done;
                            }
                        }
                    }
#endif
#if NFSP_HAS_V71R7_LUT
                    struct nfsp_pipe_run main_pipe;
                    int main_pipe_active = 0;
                    memset(&main_pipe, 0, sizeof(main_pipe));
                    if (!main_arm_hdf_done && j == main_idx && pipe && table && lut_cache &&
                        want_lut && want_hdf && can_grain_xm6 &&
                        xops->still_hdf && xops->still_grain &&
                        p->cfg.xm6_mode == Z8_XM6_MODE_AUTO) {
                        main_pipe.p = p;
                        main_pipe.pipe = pipe;
                        main_pipe.xm6 = xm6;
                        main_pipe.table = table;
                        main_pipe.lut_gen = lut_gen;
                        main_pipe.main_idx = main_idx;
                        main_pipe.ws_bytes = ws_bytes;
                        main_pipe.lut_cache = lut_cache;
                        main_pipe.lut_cache_gen = &lut_cache_gen;
                        main_pipe.plane_copied = plane_copied;
                        main_pipe.plane_lut_done = plane_lut_done;
                        main_pipe.plane_hdf_done = plane_hdf_done;
                        main_pipe.plane_grain_done = plane_grain_done;
                        main_pipe.plane_cpu_dirty = plane_cpu_dirty;
                        main_pipe.plane_lut_cleaned = plane_lut_cleaned;
                        main_pipe.want_hdf = 1u;
                        main_pipe.run_grain = 1u;
                        main_pipe_active = 1;
                        uint8_t elig = 0u;
                        for (uint32_t k = 0u; k < p->count; ++k) {
                            if (k == main_idx || !plane_copied[k] ||
                                !plane_lut_done[k] || plane_hdf_done[k] ||
                                plane_grain_done[k] ||
                                z8_photo_is_hif10(&p->planes[k].source)) {
                                continue;
                            }
                            elig |= (uint8_t)(1u << k);
                        }
                        main_pipe.aux_mask = elig;
                        if (elig &&
                            __atomic_load_n(&xm6->waiters, __ATOMIC_ACQUIRE) == 0u &&
                            !v71r7_smp_is_pool_suspended() &&
                            !__atomic_load_n(&p->cancel, __ATOMIC_ACQUIRE)) {
                            if (nfsp_aux_start(&main_pipe)) {
                                main_pipe.aux_attempted = 1u;
                            } else {
                                main_pipe.aux_mask = 0u;
                            }
                        }
                    }
#endif

                    if (!main_arm_hdf_done && want_hdf) {
                        int hrc = can_fuse
                                      ? xops->still_hdf_fused(xm6, p->cfg.xm6_mode,
                                                              d->y_dma + yo, d->uv_dma + co,
                                                              d->y_dma + yo, d->uv_dma + co,
                                                              d->roi_w, d->roi_h,
                                                              d->source.y_stride, d->source.uv_stride,
                                                              y_roi_span, c_roi_span,
                                                              Z8_HDF_SPEC_PACK(p->cfg.hdf_level, p->cfg.hdf_style), Z8_XM6_FMT_NV16,
                                                              p->cfg.zf_intensity, p->cfg.zf_size,
                                                              p->cfg.zf_blur_mode, reduced_res,
                                                              grain_seed, assets.xm6_zf_raw_buf, &dt_us)
                                      : xops->still_hdf(xm6, p->cfg.xm6_mode,
                                                        d->y_dma + yo, d->uv_dma + co,
                                                        d->y_dma + yo, d->uv_dma + co,
                                                        d->roi_w, d->roi_h,
                                                        d->source.y_stride, d->source.uv_stride,
                                                        y_roi_span, c_roi_span,
                                                        Z8_HDF_SPEC_PACK(p->cfg.hdf_level, p->cfg.hdf_style), Z8_XM6_FMT_NV16, &dt_us);
                        if (nfsp_xm6_is_hung_dma(hrc, xm6)) {
#if NFSP_HAS_V71R7_LUT
                            if (main_pipe_active) {
                                (void)nfsp_pipe_finish(&main_pipe);
                                main_pipe_active = 0;
                            }
#endif
                            hung_dma_abort = 1;
                            abort_reason = Z8_NFSP_TIMEOUT;
                            abort_count_fail = 1;
                            goto abort_shot;
                        }
                        if (hrc == Z8_XM6_STILL_OK) {
                            plane_hdf_done[j] = 1u;
                            if (can_fuse) {
                                plane_grain_done[j] = 1u;
                            }
                            any_xm6_ok = 1;
                            xm6_total_us += dt_us;
                        } else if (hrc == Z8_XM6_STILL_FALLBACK_DIRTY) {
#if NFSP_HAS_V71R7_LUT
                            if (main_pipe_active) {
                                (void)nfsp_pipe_finish(&main_pipe);
                                main_pipe_active = 0;
                            }
#endif
                            p->kernel_result = Z8_FS_E_INTERNAL;
                            goto process_done;
                        }
                    }
                    if (!main_arm_hdf_done && run_grain && !plane_grain_done[j] &&
                        (!want_hdf || plane_hdf_done[j])) {
                        int grc = Z8_XM6_STILL_FALLBACK_CLEAN;
                        if (can_grain_xm6 && xops->hw_ready(xm6, p->cfg.xm6_mode)) {
#if NFSP_HAS_V71R7_LUT
                            if (main_pipe_active && xops->still_grain_pipe) {
                                grc = xops->still_grain_pipe(
                                    xm6, p->cfg.xm6_mode,
                                    d->y_dma + yo, d->y_dma + yo,
                                    d->roi_w, d->roi_h,
                                    d->source.y_stride, y_roi_span,
                                    p->cfg.zf_intensity, p->cfg.zf_size,
                                    p->cfg.zf_blur_mode, reduced_res,
                                    grain_seed, assets.xm6_zf_raw_buf,
                                    nfsp_pipe_idle_grain, &main_pipe, &dt_us);
                            } else
#endif
                            {
                                grc = xops->still_grain(xm6, p->cfg.xm6_mode,
                                                        d->y_dma + yo, d->y_dma + yo,
                                                        d->roi_w, d->roi_h,
                                                        d->source.y_stride, y_roi_span,
                                                        p->cfg.zf_intensity, p->cfg.zf_size,
                                                        p->cfg.zf_blur_mode, reduced_res,
                                                        grain_seed, assets.xm6_zf_raw_buf, &dt_us);
                            }
                        }
                        if (nfsp_xm6_is_hung_dma(grc, xm6)) {
#if NFSP_HAS_V71R7_LUT
                            if (main_pipe_active) {
                                (void)nfsp_pipe_finish(&main_pipe);
                                main_pipe_active = 0;
                            }
#endif
                            hung_dma_abort = 1;
                            abort_reason = Z8_NFSP_TIMEOUT;
                            abort_count_fail = 1;
                            goto abort_shot;
                        }
                        if (grc == Z8_XM6_STILL_OK) {
                            plane_grain_done[j] = 1u;
                            any_xm6_ok = 1;
                            xm6_total_us += dt_us;
                        } else if (grc == Z8_XM6_STILL_FALLBACK_DIRTY) {
#if NFSP_HAS_V71R7_LUT
                            if (main_pipe_active) {
                                (void)nfsp_pipe_finish(&main_pipe);
                                main_pipe_active = 0;
                            }
#endif
                            p->kernel_result = Z8_FS_E_INTERNAL;
                            goto process_done;
                        } else if (plane_hdf_done[j]) {
                            (void)p->ops.clean(p->ops.context, d->y, d->y_bytes);
                        }
                    }
#if NFSP_HAS_V71R7_LUT
                    if (main_pipe_active) {
                        int frc = nfsp_pipe_finish(&main_pipe);
                        main_pipe_active = 0;
                        if (frc < 0) {
                            hung_dma_abort = 1;
                            abort_reason = Z8_NFSP_TIMEOUT;
                            abort_count_fail = 1;
                            goto abort_shot;
                        }
                    }
#endif
                    }
                }
            }
        }
    }

    int any_xm6_retained = 0;
    for (uint32_t j = 0u; j < p->count; ++j) {
        if (plane_hdf_done[j] || plane_grain_done[j]) {
            any_xm6_retained = 1;
            break;
        }
    }
    any_xm6_ok = any_xm6_retained;

    int filmsim_needed = want_hdf || run_grain;
    int all_filmsim_done = 1;
    for (uint32_t j = 0u; j < p->count; ++j) {
        if ((want_hdf && !plane_hdf_done[j]) || (run_grain && !plane_grain_done[j])) {
            all_filmsim_done = 0;
            break;
        }
    }

    int hif10_unfinished = 0;
    for (uint32_t j = 0u; j < p->count; ++j) {
        if (z8_photo_is_hif10(&p->planes[j].source) &&
            ((want_hdf && !plane_hdf_done[j]) || (run_grain && !plane_grain_done[j]))) {
            hif10_unfinished = 1;
            break;
        }
    }

    if (!filmsim_needed) {
        /* Pure Stage 0 LUT shot (or Grain requested without ZF_GRAIN.BIN) */
        if (want_lut && !main_is_hif10) {
            p->kernel_result = Z8_FS_OK;
            p->last_stages_applied = Z8_FS_STAGE_LUT |
                                     (want_grain ? Z8_FS_STAGE_GRAIN_MISSING : 0u);
        } else {
            p->kernel_result = Z8_FS_E_ASSET;
            p->last_stages_applied = Z8_FS_STAGE_GRAIN_MISSING;
        }
    } else if (all_filmsim_done) {
        p->kernel_result = Z8_FS_OK;
        p->last_stages_applied = ((want_lut && any_nv16_for_lut) ? Z8_FS_STAGE_LUT : 0u) |
                                 (want_hdf ? Z8_FS_STAGE_HDF : 0u) |
                                 (run_grain ? Z8_FS_STAGE_GRAIN :
                                  (want_grain ? Z8_FS_STAGE_GRAIN_MISSING : 0u));
    } else if (hif10_unfinished) {
        /* Never pass 10-bit packed 3-in-4 HIF planes into 8-bit ARM NEON kernels:
         * fail-safe clean bypass so stock HEVC encoder reads pristine native HIF! */
        p->kernel_result = Z8_FS_BYPASS;
    } else if (!nfsp_neon_allowed()) {
        /* NEON sentinel tripped: never enter ARM NEON HDF/Grain kernels! */
        nfsp_flight(FX_Z8_FLIGHT_JPEG_FALLBACK, 0u, p->shot_seq,
                    (uint32_t)(want_lut | (want_hdf << 1) | (run_grain << 2)), 0u);
        if (want_lut) {
            p->kernel_result = Z8_FS_OK;
            p->last_stages_applied = Z8_FS_STAGE_LUT;
        } else {
            p->kernel_result = Z8_FS_BYPASS;
        }
    } else {
        int any_filmsim_xm6 = 0;
        for (uint32_t j = 0u; j < p->count; ++j) {
            if (plane_hdf_done[j] || plane_grain_done[j]) {
                any_filmsim_xm6 = 1;
                break;
            }
        }
        if (!any_filmsim_xm6) {
            /* Only the private NV16 shot arena supports delayed SMP cleanup.
             * The serial API remains in use for partial DSP completion. */
            p->kernel_result = z8_filmsim_apply_group_ex(&p->job, p->workspace, ws_bytes,
                                                         want_lut && want_hdf && !main_is_hif10);
            if (want_lut && p->kernel_result == Z8_FS_OK) {
                p->last_stages_applied |= Z8_FS_STAGE_LUT;
            }
            ws_cpu_dirty = 1;
            for (uint32_t j = 0u; j < p->count; ++j) {
                plane_cpu_dirty[j] = 1u;
            }
        } else {
            /* Partial XM6 completion: run ARM NEON only for remaining planes/stages */
            uint32_t combined_stages = want_lut ? Z8_FS_STAGE_LUT : 0u;
            int rc = Z8_FS_OK;
            for (uint32_t j = 0u; j < p->count; ++j) {
                if (plane_hdf_done[j]) {
                    combined_stages |= Z8_FS_STAGE_HDF;
                }
                if (plane_grain_done[j]) {
                    combined_stages |= Z8_FS_STAGE_GRAIN;
                }
            }
            if (want_grain && !run_grain) {
                combined_stages |= Z8_FS_STAGE_GRAIN_MISSING;
            }

            if (want_hdf) {
                z8_filmsim_job hjob = p->job;
                hjob.count = 0u;
                hjob.analysis_index = 0u;
                hjob.cfg.film_style = Z8_STYLE_OFF;
                hjob.cfg.zf_intensity = 0u;
                z8_filmsim_cfg_finalize(&hjob.cfg, p->cfg.seq);
                uint32_t hstages = 0u;
                hjob.stages_applied_out = &hstages;
                uint64_t hmax_area = 0u;
                for (uint32_t j = 0u; j < p->count; ++j) {
                    if (!plane_hdf_done[j]) {
                        uint64_t area = (uint64_t)p->job.planes[j].width * p->job.planes[j].height;
                        if (hjob.count == 0u || area > hmax_area) {
                            hmax_area = area;
                            hjob.analysis_index = hjob.count;
                        }
                        hjob.planes[hjob.count++] = p->job.planes[j];
                        plane_cpu_dirty[j] = 1u;
                    }
                }
                if (hjob.count > 0u) {
                    ws_cpu_dirty = 1;
                    rc = z8_filmsim_apply_group(&hjob, p->workspace, ws_bytes);
                    combined_stages |= hstages;
                }
            }
            if (rc == Z8_FS_OK && run_grain) {
                for (uint32_t j = 0u; j < p->count; ++j) {
                    if (!plane_grain_done[j]) {
                        z8_filmsim_job gjob = p->job;
                        gjob.count = 1u;
                        gjob.analysis_index = 0u;
                        gjob.planes[0] = p->job.planes[j];
                        uint64_t psid = p->job.shot_id ^ ((uint64_t)j * UINT64_C(0x9E3779B97F4A7C15));
                        gjob.shot_id = psid ? psid : 1u;
                        gjob.cfg.hdf_level = Z8_HDF_OFF;
                        z8_filmsim_cfg_finalize(&gjob.cfg, p->cfg.seq);
                        uint32_t gstages = 0u;
                        gjob.stages_applied_out = &gstages;
                        ws_cpu_dirty = 1;
                        plane_cpu_dirty[j] = 1u;
                        rc = z8_filmsim_apply_group(&gjob, p->workspace, ws_bytes);
                        combined_stages |= gstages;
                        if (rc != Z8_FS_OK) {
                            break;
                        }
                    }
                }
            }
            p->kernel_result = rc;
            p->last_stages_applied = combined_stages;
        }
    }

process_done:
    if (assets_held && p->ops.release_assets) {
        p->ops.release_assets(p->ops.context);
        assets_held = 0;
    }

    if (p->kernel_result == Z8_FS_HUNG_SMP) {
        hung_dma_abort = 1;
        abort_reason = Z8_NFSP_TIMEOUT;
        abort_count_fail = 1;
        goto abort_shot;
    }
    if (p->kernel_result == Z8_FS_BYPASS) {
        abort_reason = Z8_NFSP_DISABLED;
        abort_count_bypass = 1;
        goto abort_shot;
    }
    if (p->kernel_result != Z8_FS_OK || cancelled_cb(p)) {
        abort_reason = (p->kernel_result == Z8_FS_E_ASSET) ? Z8_NFSP_ASSET_MISSING :
                       (p->kernel_result == Z8_FS_CANCELLED ||
                        p->kernel_result == Z8_FS_CANCELLED_DIRTY) ? Z8_NFSP_CANCELLED :
                       Z8_NFSP_KERNEL;
        abort_count_fail = 1;
        goto abort_shot;
    }

    if (any_xm6_ok && xops) {
        xops->record_still_ok(xm6, xm6_total_us);
    }

    /* Hardware D-cache publication: chunked < 0x88000 dc civac + dsb sy ONLY on planes,
     * workspace, and LUT cache dirtied by CPU (planes processed 100% on XM6 in DRAM skip
     * the 90 MiB clean!), then tag blocks with Z8_NFSP_USED_CLEANED_BIT. */
    nfsp_hb_enter(FX_Z8_STAGE_JPEG_CACHE_MAINT, p->shot_seq, p->last_stages_applied);
    for (uint32_t j = 0u; j < p->count; ++j) {
        if (!plane_cpu_dirty[j]) {
            continue;
        }
        struct z8_nfsp_plane *d = &p->planes[j];
        if (cancelled_cb(p) ||
            !p->ops.clean(p->ops.context, d->y, d->y_bytes)) {
            abort_reason = Z8_NFSP_POOL;
            abort_count_fail = 1;
            goto abort_shot;
        }
        nfsp_hb_progress();
        if (d->uv && !p->ops.clean(p->ops.context, d->uv, d->uv_bytes)) {
            abort_reason = Z8_NFSP_POOL;
            abort_count_fail = 1;
            goto abort_shot;
        }
        nfsp_hb_progress();
    }
    if (ws_cpu_dirty && p->workspace && ws_bytes > 0u &&
        (cancelled_cb(p) || !p->ops.clean(p->ops.context, (uint8_t *)p->workspace, ws_bytes))) {
        abort_reason = Z8_NFSP_POOL;
        abort_count_fail = 1;
        goto abort_shot;
    }
    /* With the pinned table this cleans only the 64-byte row counter. */
    if (lut_cache_cpu_dirty && lut_cache && lut_cache_bytes > 0u &&
        (cancelled_cb(p) || !p->ops.clean(p->ops.context, (uint8_t *)lut_cache, lut_cache_bytes))) {
        abort_reason = Z8_NFSP_POOL;
        abort_count_fail = 1;
        goto abort_shot;
    }
    for (uint32_t i = 0u; i < p->block_count; ++i) {
        p->blocks[i].used |= Z8_NFSP_USED_CLEANED_BIT;
    }
    if (cancelled_cb(p)) {
        abort_reason = Z8_NFSP_CANCELLED;
        abort_count_fail = 1;
        goto abort_shot;
    }

    p->last_main_w = p->planes[main_idx].roi_w;
    p->last_main_h = p->planes[main_idx].roi_h;
    __atomic_fetch_add(&p->photos_completed, 1u, __ATOMIC_RELAXED);

    if (p->ops.time_us) {
        p->finish_us = p->ops.time_us(p->ops.context);
    }
    {
        volatile Z8NfspProbeHdr *ph = z8_np_probe_touch();
        uint32_t dt_ms = 0u;
        if (p->finish_us >= p->stage_start_us && p->stage_start_us) {
            uint64_t dt = p->finish_us - p->stage_start_us;
            dt_ms = dt / 1000u > 0xffffu ? 0xffffu : (uint32_t)(dt / 1000u);
        }
        z8_np_probe_inc(&ph->worker_done);
        z8_np_probe_event(Z8_NP_EV_WORKER_DONE, 0xffu, Z8_NFSP_READY,
                          (uint8_t)(p->last_stages_applied & 0xffu), (uint16_t)dt_ms,
                          (uint16_t)p->shot_seq, 0u, (uint32_t)p->finish_us);
    }
    nfsp_flight(FX_Z8_FLIGHT_JPEG_GRADE_DONE, 0u, p->shot_seq,
                p->last_stages_applied, (uint32_t)any_xm6_ok);
    if (hb_entered) {
        nfsp_hb_idle();
    }
#if NFSP_HAS_V71R7_LUT
    v71r7_lut_still_release(table);
#endif
    nfsp_frame_drop(&frame_held);

    __atomic_store_n(&p->phase, Z8_NFSP_READY, __ATOMIC_RELEASE);
    z8_nfsp_reclaim_cancelled(p, 0);
    reap(p);
    return;

abort_shot:
#if NFSP_HAS_V71R7_LUT
    v71r7_lut_still_release(table);
#endif
    if (assets_held && p->ops.release_assets) {
        p->ops.release_assets(p->ops.context);
    }
    if (hb_entered) {
        nfsp_hb_idle();
    }
    nfsp_frame_drop(&frame_held);
    if (p->block_count == 0u &&
        !__atomic_load_n(&p->cancel, __ATOMIC_ACQUIRE) && !p->retire &&
        p->ops.pool_valid && !p->ops.pool_valid(p->ops.context)) {
        /* Transient layout switch. No private block was ever borrowed and
         * the slot still owns its collected source, so resume as PENDING
         * once Class 0x24 is back in photo layout. */
        __atomic_store_n(&p->phase, Z8_NFSP_PENDING, __ATOMIC_RELEASE);
        return;
    }
    if (abort_count_bypass) {
        __atomic_fetch_add(&p->photos_bypassed, 1u, __ATOMIC_RELAXED);
    } else if (abort_count_fail) {
        __atomic_fetch_add(&p->photos_failed, 1u, __ATOMIC_RELAXED);
    }
    if (hung_dma_abort) {
        quarantine_hung_dma(p, abort_reason);
    } else {
        bypass(p, abort_reason);
    }
}

static Z8_NFSP_FV_SECT __attribute__((noinline, minsize)) void nfsp_cancel_mode(struct z8_native_filmsim_photo *p,
                                                                uint32_t level)
{
    if (!p) {
        return;
    }
    __atomic_add_fetch(&p->cancel_epoch, 1u, __ATOMIC_ACQ_REL);
    set_reason(p, Z8_NFSP_CANCELLED);
    if (level >= 2u) {
        __atomic_store_n(&p->cancel, 2u, __ATOMIC_SEQ_CST);
    } else {
        nfsp_set_soft_cancel(p);
    }
}

void z8_nfsp_cancel(struct z8_native_filmsim_photo *p)
{
    nfsp_cancel_mode(p, 1u);
}

void z8_nfsp_cancel_pool(struct z8_native_filmsim_photo *p)
{
    nfsp_cancel_mode(p, 2u);
}

/* V71.3 Defect 3B + V71.7-r17: Reclaim Class 0x24 photo.blocks when a READY shot is
 * soft-cancelled (uncommitted) or hard-pool-cancelled (even if committed, once
 * active_engines == 0), OR when a QUARANTINE slot's blocks are proven safe to free
 * (can_free_quar != 0: no hung/in-flight XM6 DMA and all SMP helpers drained).
 * Active-engine fence guarantees reap() and z8_nfsp_class24_busy() wait until
 * every detached block handle has finished p->ops.release(). */
Z8_NFSP_FV_SECT __attribute__((minsize))
void z8_nfsp_reclaim_cancelled(struct z8_native_filmsim_photo *p, int can_free_quar)
{
    if (!p) {
        return;
    }
    struct z8_nfsp_allocation detached[Z8_NFSP_MAX_BLOCKS];
    uint32_t detached_count = 0u;
    int reclaimed_ready = 0;
#if NFSP_HAS_V71R7_LUT
    int discarded_prep = 0;
    uint32_t prep_flags = 0u;
#endif

    if (!lock_shot_try(p)) {
        return;
    }
    uint32_t s = phase_load(p);
    /* HANDOFF has already drained readers, cleanup and engines. It still
     * owns one allocation. A hard pool stop can reclaim it without waiting
     * for the blocked resize task to wake. reap() returns it to IDLE. */
    int do_ready = ((s == Z8_NFSP_READY || s == Z8_NFSP_HANDOFF) &&
                    nfsp_cancel_blocks_engine(p) &&
                    !p->active_engines);
    int do_quar = (!do_ready && can_free_quar &&
                   s == Z8_NFSP_QUARANTINE &&
                   p->block_count != 0u &&
                   !p->active_engines && !p->cleanup_active &&
                   !(__atomic_load_n(&p->source_gate, __ATOMIC_ACQUIRE) & SOURCE_READERS));
#if NFSP_HAS_V71R7_LUT
    int do_prep = (!do_ready && !do_quar &&
                   s == Z8_NFSP_PENDING &&
                   nfsp_prelut_prepared(p) &&
                   !p->active_engines &&
                   (__atomic_load_n(&p->cancel, __ATOMIC_ACQUIRE) || p->retire));
#else
    int do_prep = 0;
#endif
#if NFSP_HAS_V71R7_LUT
    if (do_prep) {
        prep_flags = p->job.planes[NFSP_PREP_MARKER_PLANE].y_stride;
        memset(&p->job.planes[NFSP_PREP_MARKER_PLANE], 0,
               sizeof(p->job.planes[NFSP_PREP_MARKER_PLANE]));
        __atomic_store_n(&p->source_reads_done, 1u, __ATOMIC_RELEASE);
        discarded_prep = 1;
    }
#endif
    if (do_ready || do_quar || do_prep) {
        detached_count = p->block_count;
        if (detached_count > Z8_NFSP_MAX_BLOCKS) {
            detached_count = Z8_NFSP_MAX_BLOCKS;
        }
        for (uint32_t i = 0u; i < detached_count; ++i) {
            detached[i] = p->blocks[i];
            memset(&p->blocks[i], 0, sizeof(p->blocks[i]));
        }
        p->block_count = 0u;
        p->workspace = 0;
        if (do_ready || do_prep) {
            __atomic_store_n(&p->phase, Z8_NFSP_BYPASS, __ATOMIC_RELEASE);
            reclaimed_ready = 1;
        }
        if (detached_count) {
            ++p->active_engines;
        }
    }
    unlock_shot(p);

    if (detached_count) {
        if (p->ops.release) {
            for (uint32_t i = detached_count; i > 0u; --i) {
                p->ops.release(p->ops.context, &detached[i - 1u]);
            }
        }
        (void)__atomic_sub_fetch(&p->active_engines, 1u, __ATOMIC_ACQ_REL);
    }
#if NFSP_HAS_V71R7_LUT
    if (discarded_prep) {
        nfsp_prelut_release_owned(p, prep_flags);
        memset(&p->job, 0, sizeof(p->job));
        memset(p->planes, 0, sizeof(p->planes));
        p->copy_done_us = 0u;
        __atomic_fetch_add(&p->photos_bypassed, 1u, __ATOMIC_RELAXED);
    }
#endif
    if (reclaimed_ready) {
        reap(p);
    }
}

/* Tri-state Class 0x24 residency check:
 *   0 = drained (0 B Class 0x24 held, !active_engines, not COPY/PROCESS/READY/RETIRING)
 *   1 = actively draining / in use
 *   2 = quarantined with Class 0x24 blocks still pinned (unsafe to free while DMA/SMP active) */
__attribute__((minsize))
Z8_NFSP_C_SECT int z8_nfsp_class24_busy(struct z8_native_filmsim_photo *p)
{
    if (!p) {
        return 0;
    }
    lock_shot(p);
    uint32_t s = __atomic_load_n(&p->phase, __ATOMIC_SEQ_CST);
    int busy;
    if (s == Z8_NFSP_QUARANTINE) {
        busy = p->active_engines != 0u ? 1 : (p->block_count != 0u ? 2 : 0);
    } else if (s == Z8_NFSP_COPY || s == Z8_NFSP_PROCESS ||
               s == Z8_NFSP_READY || s == Z8_NFSP_RETIRING) {
        busy = 1;
    } else {
        busy = (p->block_count != 0u || p->active_engines != 0u) ? 1 : 0;
    }
    unlock_shot(p);
    return busy;
}

Z8_NFSP_COLD_SECT __attribute__((noinline, minsize))
static int nfsp_job2_pending(const struct z8_native_filmsim_photo *p)
{
    return p->snapshot.quality == 0u &&
           p->cfg.raw_apply != Z8_RAW_APPLY_OFF &&
           !(__atomic_load_n(&p->job2_grain_bypasses, __ATOMIC_ACQUIRE) &
             Z8_NFSP_JOB2_DONE_BIT);
}

Z8_NFSP_COLD_SECT __attribute__((noinline, minsize))
static int nfsp_retire_common(const struct z8_native_filmsim_photo *p)
{
    return !nfsp_job2_pending(p) &&
           p->committed && p->kernel_result == Z8_FS_OK && !p->active_engines &&
           !p->cleanup_active && !p->retire && !p->poisoned &&
           __atomic_load_n(&p->reason, __ATOMIC_ACQUIRE) == Z8_NFSP_NONE &&
           !__atomic_load_n(&p->cancel, __ATOMIC_ACQUIRE) &&
           __atomic_load_n(&p->source_reads_done, __ATOMIC_ACQUIRE) &&
           !(__atomic_load_n(&p->source_gate, __ATOMIC_ACQUIRE) & SOURCE_READERS);
}

Z8_NFSP_COLD_SECT __attribute__((noinline, minsize))
static int nfsp_blocks_clean(const struct z8_native_filmsim_photo *p, int one_block)
{
    if (!p || !p->block_count || p->block_count > Z8_NFSP_MAX_BLOCKS ||
        (one_block && p->block_count != 1u)) {
        return 0;
    }
    for (uint32_t i = 0u; i < p->block_count; ++i) {
        if (!(p->blocks[i].used & Z8_NFSP_USED_CLEANED_BIT)) {
            return 0;
        }
    }
    return 1;
}

Z8_NFSP_COLD_SECT __attribute__((noinline, minsize))
static int nfsp_xm6_ready(const struct z8_native_filmsim_photo *p,
                          const struct z8_xm6_bridge *idle)
{
    return p->cfg.xm6_mode == Z8_XM6_MODE_ARM_ONLY ||
           (p->hif_flags & Z8_NFSP_FLAG_AUTO_CPU_ONLY) ||
           (idle && p->cfg.xm6_mode == Z8_XM6_MODE_AUTO &&
            !__atomic_load_n(&idle->breaker_tripped, __ATOMIC_ACQUIRE) &&
            !__atomic_load_n(&idle->pool_suspended, __ATOMIC_ACQUIRE) &&
            !__atomic_load_n(&idle->still_hung_dma, __ATOMIC_ACQUIRE) &&
            !__atomic_load_n(&idle->req_in_flight, __ATOMIC_ACQUIRE) &&
            !__atomic_load_n(&idle->still_in_flight, __ATOMIC_ACQUIRE) &&
            !__atomic_load_n(&idle->xm6_busy, __ATOMIC_ACQUIRE) &&
            !__atomic_load_n(&idle->waiters, __ATOMIC_ACQUIRE) &&
            __atomic_load_n(&idle->last_err, __ATOMIC_ACQUIRE) == Z8_XM6_ERR_OK);
}

Z8_NFSP_COLD_SECT __attribute__((noinline, minsize))
static int nfsp_retire_stage_ready(const struct z8_native_filmsim_photo *p,
                                   const struct z8_xm6_bridge *idle)
{
    uint32_t stages = p->last_stages_applied;
    if (!stages ||
        (stages & ~(Z8_FS_STAGE_LUT | Z8_FS_STAGE_HDF | Z8_FS_STAGE_GRAIN)) != 0u) {
        return 0;
    }
    if (stages != Z8_FS_STAGE_LUT && !nfsp_xm6_ready(p, idle)) {
        return 0;
    }
    return nfsp_retire_common(p);
}

/* JPEG has already consumed the private image. Keep the private image pinned
 * for normal retirement, without stalling a playback layout that has its own
 * contiguous reserve. Any non-empty LUT/HDF/Grain subset is a completed shot;
 * the per-shot admission bit and stock completion bytes still gate reuse. */
Z8_NFSP_LUT_SECT static int nfsp_combo_ready(const struct z8_native_filmsim_photo *p,
                                              const struct z8_xm6_bridge *idle)
{
    return nfsp_retire_stage_ready(p, idle);
}

#if defined(__aarch64__) && defined(__ELF__) && !defined(FILMSIM_HOST_TEST)
#define NFSP_DONE_SEC __attribute__((section(".reserve_font_a.nfsp_done"),noinline,minsize))
#define NFSP_RETIRE_SEC __attribute__((section(".r463_ext"),noinline,minsize))
#else
#define NFSP_DONE_SEC
#define NFSP_RETIRE_SEC
#endif

/* A pure LUT has no XM6 dependency; once all four private JPEG planes and the
 * stock completion bytes are done, the shadow block can be handed off early. */
static NFSP_DONE_SEC int nfsp_pure_lut_ready(const struct z8_native_filmsim_photo *p)
{
    return p->last_stages_applied == Z8_FS_STAGE_LUT && nfsp_retire_common(p);
}

#if NFSP_HAS_V71R7_LUT
/* Private Quick Review copy only. The 4 MiB tagged cache lets this run
 * while the full-resolution worker still pins the 64 MiB exact table. */
Z8_NFSP_FV_SECT int z8_nfsp_render_review(uint64_t shot_id, uint32_t gen, const Z8FilmSimConfig *cfg,
                           const void *maps, uint8_t *buf, uint32_t capacity)
{
    if (!buf || capacity < Z8_REVIEW_BLOCK_BYTES || !shot_id || !cfg ||
        !z8_filmsim_cfg_validate(cfg) || cfg->raw_apply != Z8_RAW_APPLY_OFF) return 0;
    int want_hdf = z8_filmsim_cfg_needs_hdf(cfg);
    int want_grain = z8_filmsim_cfg_needs_grain(cfg);
    if (want_grain && !maps) return 0;
    uint8_t *chroma = buf + Z8_REVIEW_PLANE_BYTES;
    uintptr_t work = ((uintptr_t)buf + Z8_REVIEW_IMAGE_BYTES + 511u) & ~(uintptr_t)511;
    uint32_t *cache = (uint32_t *)(void *)((uint8_t *)work + Z8_REVIEW_WORK_BYTES);
    uint32_t cache_gen = 0u;
    if (!v71r7_lut_review_nv16_cached(gen, buf, chroma, 1620u, 1080u, 1664u,
                                      cache, &cache_gen)) return 0;
    if (!want_hdf && !want_grain) return 1;
    uint32_t stages = 0;
    z8_filmsim_job job = {
        .abi = Z8_FILMSIM_PIPELINE_ABI, .count = 1u, .shot_id = shot_id,
        .cfg = *cfg, .assets = { .zf_maps = maps },
        .planes = {{ .y = buf, .c = chroma,
                     .y_bytes = Z8_REVIEW_PLANE_BYTES, .c_bytes = Z8_REVIEW_PLANE_BYTES,
                     .width = 1620u, .height = 1080u, .y_stride = 1664u, .c_stride = 1664u,
                     .format = Z8_FS_FMT_NV16, .is_full_res = 0u }},
        .stages_applied_out = &stages
    };
    uint32_t expected = (want_hdf ? Z8_FS_STAGE_HDF : 0u) |
                        (want_grain ? Z8_FS_STAGE_GRAIN : 0u);
    return z8_filmsim_apply_group(&job, (void *)work, Z8_REVIEW_WORK_BYTES) == Z8_FS_OK &&
           stages == expected;
}
#endif

/* Called under the slot lock. A submission alone is insufficient:
 * engine_end must have removed every pin without reporting an error.
 * Keep the immediate predecessor unless the caller is draining for playback.
 * A 45MP shot may occupy several Class 0x24 blocks; all of them must carry
 * the cleaned bit before any early free. */
static NFSP_DONE_SEC int nfsp_old_jpeg(const struct z8_native_filmsim_photo *p, uint32_t next,
                                         const struct z8_xm6_bridge *idle, int for_review,
                                         uint32_t min_ahead, int one_block)
{
    uint32_t quality = p->snapshot.quality;
    uint32_t main_j = p->role_plane[Z8_PHOTO_MAIN];
    uint8_t flags = p->hif_flags &
                    (uint8_t)~(Z8_NFSP_FLAG_AUTO_CPU_ONLY |
                               Z8_NFSP_FLAG_LUT_WAITER |
                               Z8_NFSP_FLAG_REVIEW_PRIO);
    return phase_load(p) == Z8_NFSP_READY && p->shot_seq && next > p->shot_seq &&
           next - p->shot_seq >= min_ahead &&
           p->count >= 1u && p->count <= Z8_PHOTO_SOURCE_COUNT && p->snapshot.output &&
           (quality == 0u || quality == 3u) &&
           (quality != 0u ||
            (p->role_plane[Z8_PHOTO_PREVIEW] == UINT8_MAX &&
             p->role_plane[Z8_PHOTO_AUX] == UINT8_MAX)) &&
           !p->snapshot.container && !p->hevc_inflight &&
           (flags & (uint8_t)~Z8_NFSP_FLAG_JPEG_PLANES) == 0u &&
           (p->count != 4u ||
            (main_j < 4u && (flags & (uint8_t)(2u << main_j)) != 0u)) &&
           nfsp_blocks_clean(p, one_block) &&
           (for_review ? (nfsp_combo_ready(p, idle) || nfsp_pure_lut_ready(p))
                       : nfsp_retire_stage_ready(p, idle));
}

static NFSP_DONE_SEC int nfsp_jpeg_done_ok(const uint8_t done[9], uint32_t quality)
{
    static const uint8_t complete[9] = {1,1,0,1,1,1,1,1,1};
    for (uint32_t i = 0u; i < 9u; ++i) {
        /* JPEG-only has no Basic NEF preview (+0x1e). */
        if (quality == 3u && i == 6u) {
            continue;
        }
        if (done[i] != complete[i]) {
            return 0;
        }
    }
    return 1;
}

/* C3.11 defers stock cleanup while entering PLAY. For a fully encoded
 * RAW+JPEG shot, the private descriptors were stack-local and the NEF
 * job used stock pixels. Confirm the native completion bytes in the same
 * output object before normal retirement of the private block only.
 * Native cleanup still runs at its original time. */
static NFSP_DONE_SEC int nfsp_retire_complete(struct z8_native_filmsim_photo *p, uint32_t next,
                                             const struct z8_xm6_bridge *idle,
                                             struct z8_nfsp_allocation *scratch,
                                             uint32_t min_ahead)
{
    if (!p || phase_load(p) != Z8_NFSP_READY) return 0;
    lock_shot(p);
    int for_review = scratch != 0;
    if (!nfsp_old_jpeg(p, next, idle, for_review, min_ahead, for_review)) {
        unlock_shot(p);
        return 0;
    }
    uint64_t g = gen_load(p), outer = p->outer;
    uint64_t out = p->snapshot.output, meta = p->metadata;
    uint32_t id = p->outer_word;
    uint32_t quality = p->snapshot.quality;
    unlock_shot(p);

    /* Main +18, small +1b/+1f, medium +1c/+20, thumbnail +1d,
     * Basic NEF +1e. The +19/+1a pair must match this single
     * JPEG configuration. Each read holds a generation-scoped lease. */
    uint8_t done[9];
    uint64_t ptr = 0;
    uint32_t word = 0;
    if (!outer || outer > UINT64_MAX - 0x798u || out > UINT64_MAX - 0x21u ||
        !rd_gen(p, g, outer + 0x10u, &word, sizeof(word)) || word != id ||
        !rd_gen(p, g, outer + 0x790u, &ptr, sizeof(ptr)) || ptr != meta ||
        !rd_gen(p, g, outer + 0x6a8u, &ptr, sizeof(ptr)) || ptr != out ||
        !rd_gen(p, g, out + 0x18u, done, sizeof(done)) ||
        !nfsp_jpeg_done_ok(done, quality)) return 0;

    lock_shot(p);
    int ok = g == gen_load(p) &&
             nfsp_old_jpeg(p, next, idle, for_review, min_ahead, for_review);
    if (ok && scratch) {
        struct z8_nfsp_allocation *b = &p->blocks[0];
        ok = b->cpu && b->dma && b->handle && b->actual >= Z8_REVIEW_BLOCK_BYTES;
        if (ok) {
            /* Keep the same class24 owner and drain fence. Only this
             * prefix might be dirty on release. The rest was clean. */
            ++p->active_engines;
            b->used = Z8_REVIEW_BLOCK_BYTES;
            *scratch = *b;
        }
    }
    if (ok) {
        source_close(p);
        p->retire = 1u;
        if (!scratch) {
            /* Early retirement frees the block directly to IDLE; a pending
             * LUT_WAITER ticket must not turn reap() into HANDOFF. */
            __atomic_fetch_and(&p->hif_flags, (uint8_t)~Z8_NFSP_FLAG_LUT_WAITER,
                               __ATOMIC_RELAXED);
        }
    }
    unlock_shot(p);
    if (ok && !scratch) reap(p);
    return ok;
}

NFSP_RETIRE_SEC int z8_nfsp_retire_encoded_ex(struct z8_native_filmsim_photo *p, uint32_t next,
                                              const struct z8_xm6_bridge *idle)
{
    return nfsp_retire_complete(p, next, idle, 0, 2u);
}

NFSP_RETIRE_SEC int z8_nfsp_retire_encoded(struct z8_native_filmsim_photo *p, uint32_t next)
{
    const struct z8_xm6_bridge *idle = 0;
#if !defined(FILMSIM_HOST_TEST) && !defined(V71R7_HOST_TEST)
    idle = filmsim_runtime_xm6_bridge();
#endif
    return z8_nfsp_retire_encoded_ex(p, next, idle);
}

/* A newer READY slot, even if uncommitted, is never used as scratch.
 * Only review may use its immediate predecessor. The old slot, all
 * completion bytes and bridge state are rechecked before retirement.
 * Ordinary shot admission and layout changes never pass an idle bridge. */
NFSP_DONE_SEC struct z8_native_filmsim_photo *z8_nfsp_review_scratch(
    struct z8_native_filmsim_photo *const *slots, unsigned count,
    const struct z8_xm6_bridge *idle, struct z8_nfsp_allocation *out)
{
    if (!out || !slots || count < 2u) return 0;
    for (unsigned r = count; r-- > 0u;) {
        struct z8_native_filmsim_photo *recent = slots[r];
        if (!recent) continue;
        lock_shot(recent);
        uint32_t stages = recent->last_stages_applied;
        uint32_t seq = phase_load(recent) == Z8_NFSP_READY && !recent->retire &&
                       (recent->snapshot.quality == 0u ||
                        recent->snapshot.quality == 3u) &&
                       !recent->snapshot.container && stages &&
                       !(stages & ~(Z8_FS_STAGE_LUT | Z8_FS_STAGE_HDF |
                                    Z8_FS_STAGE_GRAIN))
                       ? recent->shot_seq : 0u;
        unlock_shot(recent);
        /* The all-ones sequence is also the pre-first-shot PLAY marker. */
        if (!seq || seq == UINT32_MAX) continue;
        for (unsigned o = 0u; o < count; ++o) {
            struct z8_native_filmsim_photo *old = slots[o];
            if (!old || old == recent) continue;
            if (nfsp_retire_complete(old, seq, idle, out, 1u)) return old;
        }
    }
    return 0;
}

/* A cleanup notification can arrive after both stock PB hooks. BYPASS
 * and empty QUARANTINE still protect the file, but hold no image. A
 * parked arena has no readers and can be withdrawn now. A finished
 * RAW+JPEG LUT frame needs no further allocation, even when the stock
 * encoder still needs it for the second (NEF preview) job. */
Z8_NFSP_COLD_SECT __attribute__((noinline,minsize))
unsigned z8_nfsp_playback_state_ex(struct z8_native_filmsim_photo *p,
                                   const struct z8_xm6_bridge *idle)
{
    unsigned state = Z8_NFSP_PB_WAIT;
    if (!p) {
        return Z8_NFSP_PB_DRAINED;
    }
    if (!lock_shot_try(p)) {
        return Z8_NFSP_PB_IN_FLIGHT;
    }
    uint32_t ph = phase_load(p);
    if (ph == Z8_NFSP_HANDOFF) {
        state = Z8_NFSP_PB_IN_FLIGHT;
    } else if (ph == Z8_NFSP_IDLE || ph == Z8_NFSP_BYPASS || ph == Z8_NFSP_QUARANTINE) {
        if (p->active_engines) state = Z8_NFSP_PB_IN_FLIGHT;
        else if (!p->block_count) state = Z8_NFSP_PB_DRAINED;
        else if (ph == Z8_NFSP_QUARANTINE) state = Z8_NFSP_PB_QUARANTINED;
    } else if (ph == Z8_NFSP_READY &&
               (p->last_stages_applied == Z8_FS_STAGE_LUT ||
                nfsp_combo_ready(p, idle)) &&
               p->snapshot.quality == 0u && p->snapshot.container == 0u &&
               p->count >= 1u && p->count <= Z8_PHOTO_SOURCE_COUNT &&
               p->block_count == 1u && (p->blocks[0].used & Z8_NFSP_USED_CLEANED_BIT) &&
               !nfsp_cancel_blocks_engine(p)) {
        __atomic_fetch_and(&p->hif_flags, (uint8_t)~Z8_NFSP_FLAG_LUT_WAITER, __ATOMIC_RELAXED);
        state = Z8_NFSP_PB_LUT_READY;
    } else if (ph != Z8_NFSP_READY) {
        state = Z8_NFSP_PB_IN_FLIGHT;
    }
    unlock_shot(p);
    return state;
}

Z8_NFSP_COLD_SECT __attribute__((noinline,minsize))
unsigned z8_nfsp_playback_state(struct z8_native_filmsim_photo *p)
{
    const struct z8_xm6_bridge *idle = 0;
#if !defined(FILMSIM_HOST_TEST) && !defined(V71R7_HOST_TEST)
    idle = filmsim_runtime_xm6_bridge();
#endif
    return z8_nfsp_playback_state_ex(p, idle);
}

/* Free a completed multi-block (or JPEG-only) shot immediately before the
 * stock layout switch carves its Playback reserve. One-block RAW+JPEG shots
 * stay pinned for the existing playback plane handoff. */
NFSP_RETIRE_SEC int z8_nfsp_retire_playback_ex(struct z8_native_filmsim_photo *p,
                                               const struct z8_xm6_bridge *idle)
{
    if (!p || phase_load(p) != Z8_NFSP_READY) {
        return 0;
    }
    uint32_t blocks = __atomic_load_n(&p->block_count, __ATOMIC_ACQUIRE);
    uint32_t quality = __atomic_load_n(&p->snapshot.quality, __ATOMIC_ACQUIRE);
    if (blocks <= 1u && quality != 3u) {
        return 0;
    }
    uint32_t seq = __atomic_load_n(&p->shot_seq, __ATOMIC_ACQUIRE);
    if (!seq || seq == UINT32_MAX) {
        return 0;
    }
    return nfsp_retire_complete(p, seq + 1u, idle, 0, 1u);
}

NFSP_RETIRE_SEC int z8_nfsp_retire_playback(struct z8_native_filmsim_photo *p)
{
    const struct z8_xm6_bridge *idle = 0;
#if !defined(FILMSIM_HOST_TEST) && !defined(V71R7_HOST_TEST)
    idle = filmsim_runtime_xm6_bridge();
#endif
    return z8_nfsp_retire_playback_ex(p, idle);
}

/* Worker-only withdrawal of an idle LUT handoff. Playback never calls the
 * Class 0x24 allocator from its higher-priority UI/layout context. */
Z8_NFSP_LUT_SECT void z8_nfsp_playback_reap_handoff(struct z8_native_filmsim_photo *p)
{
    if (!p || !lock_shot_try(p)) {
        return;
    }
    if (phase_load(p) != Z8_NFSP_HANDOFF) {
        unlock_shot(p);
        return;
    }
    __atomic_store_n(&p->phase, Z8_NFSP_RETIRING, __ATOMIC_RELEASE);
    unlock_shot(p);
    free_blocks(p);
    __atomic_store_n(&p->phase, Z8_NFSP_IDLE, __ATOMIC_RELEASE);
}

static Z8_NFSP_B_SECT void cancel_generation(struct z8_native_filmsim_photo *p, uint64_t g, uint32_t why)
{
    if (!p || !g) {
        return;
    }
    lock_shot(p);
    uint32_t s = phase_load(p);
    if (gen_load(p) == g && s != Z8_NFSP_IDLE && s != Z8_NFSP_RETIRING) {
        __atomic_add_fetch(&p->cancel_epoch, 1u, __ATOMIC_ACQ_REL);
        set_reason(p, why);
        nfsp_set_soft_cancel(p);
    }
    unlock_shot(p);
}

void z8_nfsp_cancel_generation(struct z8_native_filmsim_photo *p, uint64_t g)
{
    cancel_generation(p, g, Z8_NFSP_CANCELLED);
}

void z8_nfsp_timeout_generation(struct z8_native_filmsim_photo *p, uint64_t g)
{
    cancel_generation(p, g, Z8_NFSP_TIMEOUT);
}

/* A second JPEG thumbnail can be waiting on a READY predecessor which
 * cannot retire until Nikon regains the calling task. Only the winner of
 * PENDING -> BYPASS owns this fallback. A worker already copying wins
 * PENDING -> COPY instead. Never drop a source reader, engine or DMA pin. */
Z8_NFSP_AUX_SECT int z8_nfsp_yield_pending_hdf(struct z8_native_filmsim_photo *p, uint64_t g,
                              uint32_t play_seq, int blocked)
{
    (void)play_seq;
    if (!p || !g) return 0;
    /* PLAY alone must not turn a queued LUT+HDF JPEG into a stock
     * image, including the final shot whose play target is shot_seq+1.
     * Keep only the existing stalled-encoder escape and timeout. */
    if (!blocked && nfsp_lut_is_active(NULL)) return 0;
    int won=0;
    lock_shot(p);
    if (gen_load(p)==g && phase_load(p)==Z8_NFSP_PENDING &&
        p->cfg.hdf_level && !p->committed && !p->active_engines &&
        !p->cleanup_active && !p->retire &&
        !(__atomic_load_n(&p->source_gate,__ATOMIC_ACQUIRE)&SOURCE_READERS) &&
        blocked) {
        uint32_t expected=Z8_NFSP_PENDING;
        if (__atomic_compare_exchange_n(&p->phase,&expected,Z8_NFSP_BYPASS,0,
                                       __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
            source_close(p);
            __atomic_store_n(&p->source_reads_done,1u,__ATOMIC_RELEASE);
            set_reason(p,blocked ? Z8_NFSP_TIMEOUT : Z8_NFSP_CANCELLED);
            __atomic_fetch_add(&p->photos_bypassed,1u,__ATOMIC_RELAXED);
            won=1;
        }
    }
    unlock_shot(p);
    return won;
}

Z8_NFSP_AUX_SECT int z8_nfsp_poll_generation(struct z8_native_filmsim_photo *p, uint64_t g)
{
    if (!p || !g) {
        return 1;
    }
    lock_shot(p);
    uint32_t s = phase_load(p);
    int done;
    if (gen_load(p) != g || s == Z8_NFSP_IDLE) {
        done = 1;
    } else if (__atomic_load_n(&p->cancel, __ATOMIC_ACQUIRE) && !p->committed) {
        source_close(p);
        done = source_drained(p);
        if (done) {
            __atomic_store_n(&p->source_reads_done, 1u, __ATOMIC_RELEASE);
        }
    } else {
        done = s != Z8_NFSP_CLAIM && s != Z8_NFSP_COLLECT && s != Z8_NFSP_PREPARE &&
               s != Z8_NFSP_PENDING && s != Z8_NFSP_COPY && s != Z8_NFSP_PROCESS;
    }
    unlock_shot(p);
    return done;
}

Z8_NFSP_B_SECT int z8_nfsp_job2_must_bypass(const Z8FilmSimConfig *cfg)
{
    if (!cfg || !z8_filmsim_cfg_validate(cfg)) {
        return 0;
    }
    int has_hdf = z8_filmsim_cfg_needs_hdf(cfg);
    int has_grain = z8_filmsim_cfg_needs_grain(cfg);
    if (!has_hdf && !has_grain) {
        /* Neither HDF nor Grain applied to shadow plane (e.g. pure 3D LUT): keep stock behavior. */
        return 0;
    }
    if (cfg->raw_apply == Z8_RAW_APPLY_OFF) {
        /* Explicit user opt-out (and 0-byte legacy default): keep .NEF previews untouched. */
        return 1;
    }
    if (cfg->raw_apply == Z8_RAW_APPLY_HDF_ONLY) {
        /* Apply pure HDF to Job 2; bypass if shadow plane carries Grain (e.g. RAW+JPEG). */
        return has_grain ? 1 : 0;
    }
    /* Z8_RAW_APPLY_HDF_GRAIN: apply both HDF and Film Grain to Job 2; z8_np_hook_engine_ex
     * guards against EXPEED 7 engine 15e2 7.04 MiB overflow (err 85) with clean single retry. */
    return 0;
}

Z8_NFSP_COLD_SECT int z8_nfsp_engine_begin_ex(struct z8_native_filmsim_photo *p, uint64_t outer,
                            const void *original, void *local, void *desc,
                            uint32_t engine_slot)
{
    uint8_t raw[Z8_PHOTO_DESCRIPTOR_BYTES];
    uint64_t m = 0u;
    uint32_t word = 0u;

    if (!p || !original || !local || !desc) {
        return 0;
    }
    lock_shot(p);
    if (phase_load(p) != Z8_NFSP_READY || p->retire ||
        nfsp_cancel_blocks_engine(p) ||
        p->outer != outer) {
        unlock_shot(p);
        return 0;
    }
    const Z8FilmSimConfig *eff_cfg = z8_filmsim_cfg_validate(&p->job.cfg) ? &p->job.cfg : &p->cfg;
    if (engine_slot == Z8_NFSP_SLOT_NEF_PREVIEW && z8_nfsp_job2_must_bypass(eff_cfg)) {
        uint32_t old = __atomic_load_n(&p->job2_grain_bypasses, __ATOMIC_RELAXED);
        uint32_t cnt = old & Z8_NFSP_JOB2_COUNT_MASK;
        if (cnt < Z8_NFSP_JOB2_COUNT_MASK) {
            ++cnt;
        }
        __atomic_store_n(&p->job2_grain_bypasses,
                         cnt | Z8_NFSP_JOB2_DONE_BIT, __ATOMIC_RELEASE);
        unlock_shot(p);
        return 0;
    }
    ++p->active_engines;
    unlock_shot(p);

    uint64_t address = u64_le((const uint8_t *)original + 8u);
    if (!rd(p, outer + 0x790u, &m, 8u) ||
        !rd(p, outer + 0x10u, &word, 4u) ||
        m != p->metadata || word != p->outer_word ||
        !rd(p, address, raw, sizeof(raw))) {
        goto unchanged;
    }

    for (uint32_t role = 0u; role < Z8_PHOTO_SOURCE_COUNT; ++role) {
        uint32_t j = p->role_plane[role];
        if (j >= p->count ||
            address != p->snapshot.sources[role].descriptor_address ||
            memcmp(raw, p->snapshot.sources[role].raw, sizeof(raw)) != 0) {
            continue;
        }
        memcpy(desc, p->planes[j].descriptor, Z8_PHOTO_DESCRIPTOR_BYTES);
        memcpy(local, original, 0x50u);
        put64_le((uint8_t *)local + 8u, (uintptr_t)desc);
        lock_shot(p);
        if (p->retire || nfsp_cancel_blocks_engine(p)) {
            unlock_shot(p);
            goto unchanged;
        }
        p->committed = 1u;
        if (engine_slot == Z8_NFSP_SLOT_DEFAULT && p->count == 4u &&
            p->last_stages_applied != 0u &&
            (p->last_stages_applied &
             ~(Z8_FS_STAGE_LUT | Z8_FS_STAGE_HDF | Z8_FS_STAGE_GRAIN)) == 0u) {
            __atomic_fetch_or(&p->hif_flags, (uint8_t)(2u << j), __ATOMIC_RELAXED);
        }
        unlock_shot(p);
        return 1;
    }

unchanged:
    z8_nfsp_engine_end(p, 1u);
    return 0;
}

Z8_NFSP_FV_SECT int z8_nfsp_engine_begin(struct z8_native_filmsim_photo *p, uint64_t outer,
                         const void *original, void *local, void *desc)
{
    return z8_nfsp_engine_begin_ex(p, outer, original, local, desc, Z8_NFSP_SLOT_DEFAULT);
}

Z8_NFSP_C_SECT void z8_nfsp_engine_end(struct z8_native_filmsim_photo *p, uint64_t result)
{
    if (!p) {
        return;
    }
    lock_shot(p);
    if (result != 1u) {
        /* V71.5 3-strike quarantine tolerance: transient single engine error
         * logs failure and recovers cleanly to IDLE; only >= 3 consecutive
         * failing shots enter Z8_NFSP_QUARANTINE. */
        if (__atomic_load_n(&p->reason, __ATOMIC_RELAXED) != Z8_NFSP_ENGINE_ERROR) {
            if (p->poisoned < Z8_NFSP_QUARANTINE_THRESHOLD) {
                ++p->poisoned;
            }
            __atomic_store_n(&p->reason, Z8_NFSP_ENGINE_ERROR, __ATOMIC_RELAXED);
            __atomic_fetch_add(&p->photos_failed, 1u, __ATOMIC_RELAXED);
            volatile Z8NfspProbeHdr *ph = z8_np_probe_touch();
            z8_np_probe_inc(&ph->engine_fails);
            z8_np_probe_event(Z8_NP_EV_ENGINE_FAIL, 0xffu,
                              (uint8_t)phase_load(p), (uint8_t)(result & 0xffu),
                              (uint16_t)(result >> 8), (uint16_t)p->shot_seq, 0u,
                              z8_np_probe_now_us(p));
        }
    }
    if (p->active_engines) {
        --p->active_engines;
    }
    unlock_shot(p);
    reap(p);
}

#if NFSP_HAS_V71R7_LUT
/* C3.11 auto review can wrap a completed JPEG shot in a second object.
 * Its header is different. Require the live encoder header and the complete
 * shared resource list, plus the exact input descriptor checked below.
 * A wrapper must never make the review task wait for a different shot. */
static Z8_NFSP_FV_SECT __attribute__((noinline, minsize))
int nfsp_review_wrapper(struct z8_native_filmsim_photo *p, uint64_t outer)
{
    const struct z8_photo_snapshot *s = &p->snapshot;
    uint64_t refs[5], meta;
    uint32_t word;
    if (!s->stable ||
        s->container != 0u || (s->quality != 0u && s->quality != 3u) ||
        !s->output || !s->sources[Z8_PHOTO_MAIN].resource ||
        !s->sources[Z8_PHOTO_THUMBNAIL].resource ||
        !rd(p, p->outer + 0x10u, &word, sizeof(word)) || word != p->outer_word ||
        !rd(p, p->outer + 0x790u, &meta, sizeof(meta)) || meta != p->metadata) {
        return 0;
    }
    for (unsigned i = 0; i < 2; ++i) {
        if (!rd(p, (i ? outer : p->outer) + 0x688u, refs, sizeof(refs)) ||
            refs[0] != s->sources[Z8_PHOTO_MAIN].resource ||
            refs[1] != s->sources[Z8_PHOTO_PREVIEW].resource ||
            refs[2] != s->sources[Z8_PHOTO_AUX].resource ||
            refs[3] != s->sources[Z8_PHOTO_THUMBNAIL].resource ||
            refs[4] != s->output) {
            return 0;
        }
    }
    return 1;
}
#endif

static Z8_NFSP_FV_SECT int nfsp_review_fast_b3(const struct z8_native_filmsim_photo *p)
{
    const struct z8_photo_snapshot *s = p ? &p->snapshot : 0;
    return p && s && s->stable && s->container == 0u &&
           (s->quality == 0u || s->quality == 3u) &&
           s->sources[Z8_PHOTO_MAIN].present && s->sources[Z8_PHOTO_MAIN].resource &&
           p->cfg.raw_apply == Z8_RAW_APPLY_OFF &&
           nfsp_lut_is_active(0);
}

Z8_NFSP_FV_SECT int z8_nfsp_review_should_wait(struct z8_native_filmsim_photo *p, uint64_t outer)
{
    if (!p || !outer || nfsp_review_fast_b3(p)) {
        return 0;
    }
    lock_shot(p);
    uint32_t s = phase_load(p);
    uint64_t po = p->outer, g = gen_load(p);
    int match = p->outer == outer;
    int wait = 0;
    if (match) {
        /* Wait ONLY while CPU2 photo_worker owns the shot (PENDING/COPY/PROCESS).
         * Never wait in CLAIM/COLLECT/PREPARE so a same-thread call before
         * z8_np_hook_thumbnail cannot deadlock. */
        wait = (!p->retire && !nfsp_cancel_blocks_engine(p) &&
                (s == Z8_NFSP_PENDING || s == Z8_NFSP_COPY || s == Z8_NFSP_PROCESS));
        unlock_shot(p);
        return wait;
    }
    unlock_shot(p);
#if NFSP_HAS_V71R7_LUT
    if (!nfsp_review_wrapper(p, outer)) {
        return 0;
    }
    lock_shot(p);
    if (gen_load(p) != g || p->outer != po) {
        unlock_shot(p);
        return 0;
    }
    s = phase_load(p);
    wait = (!p->retire && !nfsp_cancel_blocks_engine(p) &&
            (s == Z8_NFSP_PENDING || s == Z8_NFSP_COPY || s == Z8_NFSP_PROCESS));
    unlock_shot(p);
    return wait;
#else
    (void)po; (void)g; (void)s; (void)wait;
    return 0;
#endif
}

Z8_NFSP_FV_SECT void z8_nfsp_review_mark_priority(struct z8_native_filmsim_photo *p, uint64_t outer)
{
    if (!p || !outer) {
        return;
    }
    lock_shot(p);
    uint32_t s = phase_load(p);
    uint64_t po = p->outer, g = gen_load(p);
    int match = p->outer == outer;
    if (match) {
        if (!p->retire && !nfsp_cancel_blocks_engine(p) &&
            s != Z8_NFSP_IDLE && s != Z8_NFSP_BYPASS && s != Z8_NFSP_RETIRING) {
            __atomic_fetch_or(&p->hif_flags, Z8_NFSP_FLAG_REVIEW_PRIO, __ATOMIC_RELEASE);
        }
        unlock_shot(p);
        return;
    }
    unlock_shot(p);
#if NFSP_HAS_V71R7_LUT
    if (!nfsp_review_wrapper(p, outer)) {
        return;
    }
    lock_shot(p);
    if (gen_load(p) != g || p->outer != po) {
        unlock_shot(p);
        return;
    }
    s = phase_load(p);
    if (!p->retire && !nfsp_cancel_blocks_engine(p) &&
        s != Z8_NFSP_IDLE && s != Z8_NFSP_BYPASS && s != Z8_NFSP_RETIRING) {
        __atomic_fetch_or(&p->hif_flags, Z8_NFSP_FLAG_REVIEW_PRIO, __ATOMIC_RELEASE);
    }
    unlock_shot(p);
#else
    (void)po; (void)g; (void)match; (void)s;
#endif
}

int z8_nfsp_has_review_priority(const struct z8_native_filmsim_photo *p)
{
    if (!p) {
        return 0;
    }
    return (__atomic_load_n(&p->hif_flags, __ATOMIC_ACQUIRE) & Z8_NFSP_FLAG_REVIEW_PRIO) != 0u;
}

Z8_NFSP_FV_SECT int z8_nfsp_review_begin(struct z8_native_filmsim_photo *p, uint64_t outer,
                         const void *original_params, void *local_params)
{
    uint64_t m = 0u;
    uint32_t word = 0u;

    if (!p || !outer || outer > UINT64_MAX - 0x798u || !original_params || !local_params) {
        return 0;
    }
    lock_shot(p);
    if (phase_load(p) != Z8_NFSP_READY || p->retire ||
        nfsp_cancel_blocks_engine(p)) {
        unlock_shot(p);
        return 0;
    }
    int wrapper = p->outer != outer;
    ++p->active_engines;
    unlock_shot(p);

    const uint8_t *orig_bytes = (const uint8_t *)original_params;
    const uint8_t *orig_desc = orig_bytes + Z8_NFSP_REVIEW_DESC_OFFSET;
    if (wrapper) {
#if NFSP_HAS_V71R7_LUT
        uint32_t stages = p->last_stages_applied;
        if (!stages || (stages & ~(Z8_FS_STAGE_LUT | Z8_FS_STAGE_HDF | Z8_FS_STAGE_GRAIN)) ||
            u32_le(orig_bytes + Z8_NFSP_REVIEW_STRIPE_COUNT_OFFSET) ||
            !nfsp_review_wrapper(p, outer)) {
            goto unchanged;
        }
#else
        goto unchanged;
#endif
    } else if (!rd(p, outer + 0x790u, &m, 8u) ||
               !rd(p, outer + 0x10u, &word, 4u) ||
               m != p->metadata || word != p->outer_word) {
        goto unchanged;
    }
    for (uint32_t role = 0u; role < Z8_PHOTO_SOURCE_COUNT; ++role) {
        uint32_t j = p->role_plane[role];
        if (j >= p->count ||
            !p->snapshot.sources[role].present ||
            memcmp(orig_desc, p->snapshot.sources[role].raw, Z8_PHOTO_DESCRIPTOR_BYTES) != 0) {
            continue;
        }
        uint32_t stripes = u32_le(orig_bytes + Z8_NFSP_REVIEW_STRIPE_COUNT_OFFSET);
        if (stripes != 0u) {
            /* FUN_40eae640 sets params[0x10]=1 and mirrors y_address/uv_address into
             * the 4-stripe tables at +0x40..+0x5F and +0x60..+0x7F for FUN_40e86cb4.
             * Refuse if stripes != 1, stripe[0] mismatches, or stripes[1..3] != 0. */
            if (stripes != 1u ||
                u64_le(orig_bytes + Z8_NFSP_REVIEW_Y_ADDR_OFFSET) != p->planes[j].source.y_address ||
                u64_le(orig_bytes + Z8_NFSP_REVIEW_UV_ADDR_OFFSET) != p->planes[j].source.uv_address ||
                u64_le(orig_bytes + Z8_NFSP_REVIEW_Y_ADDR_OFFSET + 8u) != 0u ||
                u64_le(orig_bytes + Z8_NFSP_REVIEW_Y_ADDR_OFFSET + 16u) != 0u ||
                u64_le(orig_bytes + Z8_NFSP_REVIEW_Y_ADDR_OFFSET + 24u) != 0u ||
                u64_le(orig_bytes + Z8_NFSP_REVIEW_UV_ADDR_OFFSET + 8u) != 0u ||
                u64_le(orig_bytes + Z8_NFSP_REVIEW_UV_ADDR_OFFSET + 16u) != 0u ||
                u64_le(orig_bytes + Z8_NFSP_REVIEW_UV_ADDR_OFFSET + 24u) != 0u) {
                goto unchanged;
            }
        }
        memcpy(local_params, original_params, Z8_NFSP_REVIEW_PARAMS_BYTES);
        memcpy((uint8_t *)local_params + Z8_NFSP_REVIEW_DESC_OFFSET,
               p->planes[j].descriptor, Z8_PHOTO_DESCRIPTOR_BYTES);
        if (stripes == 1u) {
            put64_le((uint8_t *)local_params + Z8_NFSP_REVIEW_Y_ADDR_OFFSET, p->planes[j].y_dma);
            put64_le((uint8_t *)local_params + Z8_NFSP_REVIEW_UV_ADDR_OFFSET, p->planes[j].uv_dma);
        }
        lock_shot(p);
        if (p->retire || nfsp_cancel_blocks_engine(p)) {
            unlock_shot(p);
            goto unchanged;
        }
        p->committed = 1u;
        unlock_shot(p);
        return 1;
    }

unchanged:
    z8_nfsp_review_end(p);
    return 0;
}

void z8_nfsp_review_end(struct z8_native_filmsim_photo *p)
{
    if (!p) {
        return;
    }
    /* Never poison the shot on review scaler return: FUN_40eae640 / FUN_40eade18
     * ignore the 0x40e85c54 return code and only drive LCD auto-review display. */
    lock_shot(p);
    if (p->active_engines) {
        --p->active_engines;
    }
    unlock_shot(p);
    reap(p);
}

Z8_NFSP_COLD_SECT
const void *z8_nfsp_hevc_begin(struct z8_native_filmsim_photo *p, uint64_t outer,
                               const void *params, int is_async)
{
    uint8_t raw[Z8_PHOTO_DESCRIPTOR_BYTES];
    uint64_t m = 0u;
    uint32_t word = 0u;

    if (!p || !params) {
        return 0;
    }
    lock_shot(p);
    if (phase_load(p) != Z8_NFSP_READY || p->retire ||
        nfsp_cancel_blocks_engine(p) ||
        p->outer != outer) {
        unlock_shot(p);
        return 0;
    }
    ++p->active_engines;
    unlock_shot(p);

    /* HEVC Still params struct stores the 40 B descriptor pointer at offset +0x00. */
    uint64_t address = u64_le((const uint8_t *)params);
    if (!rd(p, outer + 0x790u, &m, 8u) ||
        !rd(p, outer + 0x10u, &word, 4u) ||
        m != p->metadata || word != p->outer_word ||
        !rd(p, address, raw, sizeof(raw))) {
        goto unchanged;
    }

    for (uint32_t role = 0u; role < Z8_PHOTO_SOURCE_COUNT; ++role) {
        uint32_t j = p->role_plane[role];
        if (j >= p->count ||
            address != p->snapshot.sources[role].descriptor_address ||
            memcmp(raw, p->snapshot.sources[role].raw, sizeof(raw)) != 0) {
            continue;
        }
        lock_shot(p);
        if (p->retire || nfsp_cancel_blocks_engine(p)) {
            unlock_shot(p);
            goto unchanged;
        }
        p->committed = 1u;
        if (is_async && p->hevc_inflight < 255u) {
            ++p->hevc_inflight;
        }
        unlock_shot(p);
        return p->planes[j].descriptor;
    }

unchanged:
    z8_nfsp_engine_end(p, 1u);
    return 0;
}

Z8_NFSP_COLD_SECT
int z8_nfsp_hevc_end(struct z8_native_filmsim_photo *p, uint64_t outer,
                     uint64_t result)
{
    if (!p) {
        return 0;
    }
    lock_shot(p);
    if (p->outer != outer || p->hevc_inflight == 0u) {
        unlock_shot(p);
        return 0;
    }
    --p->hevc_inflight;
    unlock_shot(p);
    z8_nfsp_engine_end(p, result);
    return 1;
}

Z8_NFSP_FV_SECT void z8_nfsp_retire(struct z8_native_filmsim_photo *p, uint64_t outer)
{
    if (!p) {
        return;
    }
    lock_shot(p);
    uint32_t s = phase_load(p);
    if (s != Z8_NFSP_IDLE && s != Z8_NFSP_RETIRING && s != Z8_NFSP_HANDOFF &&
        (p->outer == outer || s == Z8_NFSP_CLAIM)) {
        p->retire = 1u;
        source_close(p);
        z8_nfsp_cancel(p);
        if (s == Z8_NFSP_COLLECT) {
            __atomic_store_n(&p->phase, Z8_NFSP_BYPASS, __ATOMIC_RELEASE);
        }
        if (source_drained(p)) {
            __atomic_store_n(&p->source_reads_done, 1u, __ATOMIC_RELEASE);
        }
    }
    unlock_shot(p);
    reap(p);
}

Z8_NFSP_CLEAN_SECT uint64_t z8_nfsp_cleanup_begin(struct z8_native_filmsim_photo *p, uint64_t outer)
{
    if (!p) {
        return 0u;
    }
    uint64_t g = 0u;
    lock_shot(p);
    uint32_t s = phase_load(p);
    int wait_worker = (s == Z8_NFSP_PREPARE || s == Z8_NFSP_PENDING ||
                       s == Z8_NFSP_COPY || s == Z8_NFSP_PROCESS);
    if (s != Z8_NFSP_IDLE && s != Z8_NFSP_RETIRING && s != Z8_NFSP_HANDOFF &&
        (p->outer == outer || s == Z8_NFSP_CLAIM)) {
        g = gen_load(p);
        ++p->cleanup_active;
        if (!wait_worker) {
            p->retire = 1u;
            source_close(p);
            if (s != Z8_NFSP_READY) {
                z8_nfsp_cancel(p);
            }
            if (s == Z8_NFSP_CLAIM || s == Z8_NFSP_COLLECT) {
                __atomic_store_n(&p->phase, Z8_NFSP_BYPASS, __ATOMIC_RELEASE);
            }
        }
    }
    unlock_shot(p);
    return g;
}

Z8_NFSP_CLEAN_SECT int z8_nfsp_cleanup_poll(struct z8_native_filmsim_photo *p, uint64_t g)
{
    if (!p || !g) {
        return 1;
    }
    lock_shot(p);
    int done = gen_load(p) != g || source_drained(p);
    if (!done && gen_load(p) == g) {
        uint32_t s = phase_load(p);
        uint32_t gate = __atomic_load_n(&p->source_gate, __ATOMIC_ACQUIRE);
        if (!(gate & SOURCE_READERS) &&
            (s == Z8_NFSP_READY || s == Z8_NFSP_BYPASS ||
             s == Z8_NFSP_IDLE || s == Z8_NFSP_QUARANTINE)) {
            done = 1;
        }
    }
    if (done && gen_load(p) == g) {
        __atomic_store_n(&p->source_reads_done, 1u, __ATOMIC_RELEASE);
    }
    unlock_shot(p);
    return done;
}

Z8_NFSP_CLEAN_SECT void z8_nfsp_cleanup_end(struct z8_native_filmsim_photo *p, uint64_t g)
{
    if (!p || !g) {
        return;
    }
    lock_shot(p);
    if (gen_load(p) == g) {
        if (p->cleanup_active) {
            --p->cleanup_active;
        }
        uint32_t s = phase_load(p);
        if (!p->retire && !p->cleanup_active &&
            (s == Z8_NFSP_BYPASS || s == Z8_NFSP_QUARANTINE ||
             (s == Z8_NFSP_READY && p->committed))) {
            p->retire = 1u;
            source_close(p);
        }
    }
    unlock_shot(p);
    reap(p);
}
