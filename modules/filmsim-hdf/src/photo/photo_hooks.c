/* SPDX-License-Identifier: GPL-3.0-only
 * Unified Photo Hook Callbacks for Nikon Z8 C 4.71 (NFSP-primary; HDA1 optional).
 *
 * Deterministic zero-conflict, zero-double-grading dispatch across 25 stock callsites:
 *   - 8-bit JPEG only (any raw_apply)           -> NFSP primary; busy waits (firmware) / HDA overflow (test)
 *   - 8-bit RAW + JPEG, raw_apply == OFF        -> NFSP primary; busy waits (firmware) / HDA overflow (test)
 *   - RAW only, raw_apply == OFF (& LUT off)    -> Both skip (0 B alloc, 0 overhead)
 *   - RAW only, raw_apply != OFF (or LUT on)    -> NFSP (.NEF Job 2 preview + err 85 single-retry)
 *   - 8-bit RAW + JPEG, raw_apply != OFF        -> NFSP (single-pass Job 1 .JPG + Job 2 .NEF)
 *   - 10-bit HEIF/HIF (metadata+0x2fc == 1)     -> NFSP HIF10 directly at resize entry
 *     (both HIF-only and RAW+HIF)
 *   - Auto Image Review (2 scaler hooks)        -> Bounded wait for a graded image, preempted by PLAY
 *
 * Freestanding C11, scalar-only (-mgeneral-regs-only), zero .data/.bss.
 */
#include "z8_native_filmsim_photo.h"
#include "z8_hdf_async.h"
#include "filmsim_runtime.h"
#include "z8_nfsp_probe.h"
#include <string.h>

#ifndef FILMSIM_PHOTO_TIMEOUT_US
#define FILMSIM_PHOTO_TIMEOUT_US UINT64_C(4000000)
#endif

#if FILMSIM_HDA_ENABLED
#define Z8_NP_SLOT_WAIT_MS 1500u
#define Z8_NP_SLOT_WAIT_US UINT64_C(1500000)
#else
/* Firmware is NFSP-only. Wait for a slot to drain instead of dropping effects;
 * the stock capture pipeline is throttled to the real processing rate. */
#define Z8_NP_SLOT_WAIT_MS 8000u
#define Z8_NP_SLOT_WAIT_US UINT64_C(8000000)
#endif

#define FN(a, t) ((t)(uintptr_t)UINT64_C(a))

#ifdef FILMSIM_HOST_TEST
extern uint64_t filmsim_host_jpeg_engine(uint64_t engine, void *params);
#define Z8_NP_CALL_JPEG_ENGINE(eng, p) filmsim_host_jpeg_engine((eng), (p))
__attribute__((weak)) void filmsim_runtime_note_photo_activity(void) {}
__attribute__((weak)) struct z8_hdf_async_engine *filmsim_runtime_async_hdf(void) { return 0; }
__attribute__((weak)) int filmsim_runtime_still_lut_active(void) { return 0; }
__attribute__((weak)) uint64_t z8_nfsp_lut_waiter(struct z8_native_filmsim_photo *p, uint64_t withdraw)
{ (void)p; (void)withdraw; return 0; }
__attribute__((weak)) int z8_nfsp_begin_waiting(struct z8_native_filmsim_photo *p, uint64_t ctx,
                                                const Z8FilmSimConfig *cfg, uint32_t seq, uint64_t ticket)
{ (void)ticket; return z8_nfsp_begin(p, ctx, cfg, seq); }
__attribute__((weak)) int filmsim_runtime_query_grain_exif(uint8_t *intensity_out, uint8_t *size_out)
{ (void)intensity_out; (void)size_out; return 0; }
__attribute__((weak)) uint64_t filmsim_host_wait64(uint64_t o, uint32_t ev, uint64_t out, uint32_t to)
{ (void)o; (void)ev; (void)out; (void)to; return 1u; }
__attribute__((weak)) uint64_t filmsim_host_wait54(uint64_t o, uint32_t ev, uint64_t out, uint32_t to)
{ (void)o; (void)ev; (void)out; (void)to; return 1u; }
__attribute__((weak)) uint64_t filmsim_host_thumb_resize(uint64_t params)
{ (void)params; return 1u; }
__attribute__((weak)) uint64_t filmsim_host_review_scaler(void *params)
{ (void)params; return 1u; }
__attribute__((weak)) void filmsim_host_hevc_start(void *params, uint64_t cb)
{ (void)params; (void)cb; }
__attribute__((weak)) void filmsim_host_hevc_finish(void *params)
{ (void)params; }
__attribute__((weak)) uint64_t filmsim_host_hevc_sync(void *params)
{ (void)params; return 1u; }
static inline void z8_np_sleep_1ms(struct z8_native_filmsim_photo *p)
{
    if (p && p->ops.yield) {
        p->ops.yield(p->ops.context);
    }
}
#define Z8_NP_CALL_WAIT64(o, ev, out, to) filmsim_host_wait64((o), (ev), (out), (to))
#define Z8_NP_CALL_WAIT54(o, ev, out, to) filmsim_host_wait54((o), (ev), (out), (to))
#define Z8_NP_CALL_THUMB_RESIZE(params)   filmsim_host_thumb_resize((params))
#define Z8_NP_CALL_REVIEW_SCALER(params)  filmsim_host_review_scaler((params))
#define Z8_NP_CALL_HEVC_START(p, cb)      filmsim_host_hevc_start((p), (cb))
#define Z8_NP_CALL_HEVC_FINISH(p)         filmsim_host_hevc_finish((p))
#define Z8_NP_CALL_HEVC_SYNC(p)           filmsim_host_hevc_sync((p))
#define Z8_NP_SLEEP_1MS(p)                z8_np_sleep_1ms((p))
#else
#define Z8_NP_CALL_JPEG_ENGINE(eng, p) \
    FN(0x40e82090, uint64_t (*)(uint64_t, void *))((eng), (p))
#define Z8_NP_CALL_WAIT64(o, ev, out, to) \
    FN(0x40d2bd64, uint64_t (*)(uint64_t, uint32_t, uint64_t, uint32_t))((o), (ev), (out), (to))
#define Z8_NP_CALL_WAIT54(o, ev, out, to) \
    FN(0x40d2be54, uint64_t (*)(uint64_t, uint32_t, uint64_t, uint32_t))((o), (ev), (out), (to))
#define Z8_NP_CALL_THUMB_RESIZE(params) \
    FN(0x40e85c54, uint64_t (*)(uint64_t))((params))
#define Z8_NP_CALL_REVIEW_SCALER(params) \
    FN(0x40e85c54, uint64_t (*)(void *))((params))
#define Z8_NP_CALL_HEVC_START(p, cb) \
    FN(0x40e81dcc, void (*)(void *, uint64_t))((p), (cb))
#define Z8_NP_CALL_HEVC_FINISH(p) \
    FN(0x40e81d78, void (*)(void *))((p))
#define Z8_NP_CALL_HEVC_SYNC(p) \
    FN(0x40e81b60, uint64_t (*)(void *))((p))
#define Z8_NP_SLEEP_1MS(p) \
    ((void)(p), (void)FN(0x40187b00, int (*)(uint32_t))(1))
#endif

#if defined(__aarch64__) && defined(__ELF__) && !defined(FILMSIM_HOST_TEST) && !defined(V71R7_HOST_TEST)
#define Z8_NP_COLD_SECT __attribute__((section(".r463_ext")))
#define Z8_NP_LOG_SECT  __attribute__((section(".face_ux_font.photo_log"), noinline, minsize))
#else
#define Z8_NP_COLD_SECT
#define Z8_NP_LOG_SECT
#endif

extern uint64_t z8_np_original_resize(uint64_t);
extern uint64_t z8_np_original_thumbnail(uint64_t);
extern uint64_t z8_np_original_cleanup(uint64_t);
extern uint64_t z8_np_original_review_func(uint64_t);
extern void live_exposure_confirm_notify(void);

Z8_NP_COLD_SECT
static int z8_np_probe_meta(const struct z8_native_filmsim_photo *s0,
                            const Z8HdfAsyncEngine *eng,
                            uint64_t ctx, uint32_t *quality_out,
                            uint32_t *container_out)
{
    z8_photo_read_fn rd = 0;
    void *rd_ctx = 0;
    if (eng && eng->ops.read_ram) {
        rd = eng->ops.read_ram;
        rd_ctx = eng->ops.ctx;
    } else if (s0 && s0->ops.read) {
        rd = s0->ops.read;
        rd_ctx = s0->ops.context;
    }
    if (!rd || !ctx || !quality_out || !container_out) {
        return 0;
    }
    uint64_t outer = 0u, metadata = 0u;
    uint32_t q = 0u, cont = 0u;
    if (!rd(rd_ctx, ctx + 0x18u, &outer, 8u) || !outer ||
        !rd(rd_ctx, outer + 0x790u, &metadata, 8u) || !metadata ||
        !rd(rd_ctx, metadata + 0x294u, &q, 4u) ||
        !rd(rd_ctx, metadata + 0x2fcu, &cont, 4u)) {
        return 0;
    }
    *quality_out = q;
    *container_out = cont;
    return 1;
}

Z8_NP_COLD_SECT
static int z8_np_slot_self_draining(const struct z8_native_filmsim_photo *p)
{
    if (!p) {
        return 0;
    }
    uint32_t ph = __atomic_load_n(&p->phase, __ATOMIC_ACQUIRE);
    /* Firmware is NFSP-only and must not drop burst frames just because both
     * slots are still in flight. CLAIM/COLLECT/PREPARE advance on the capture
     * or thumbnail task; waiting throttles C20 instead of bypassing the LUT.
     * QUARANTINE is never waitable; IDLE is handled by z8_np_available(). */
    return ph == Z8_NFSP_CLAIM || ph == Z8_NFSP_COLLECT || ph == Z8_NFSP_PREPARE ||
           ph == Z8_NFSP_PENDING || ph == Z8_NFSP_COPY ||
           ph == Z8_NFSP_PROCESS || ph == Z8_NFSP_READY ||
           ph == Z8_NFSP_BYPASS  || ph == Z8_NFSP_RETIRING || ph == Z8_NFSP_HANDOFF;
}

static inline int z8_np_available(const struct z8_native_filmsim_photo *p, uint64_t ticket)
{
    if (!p) return 0;
    uint32_t ph = __atomic_load_n(&p->phase, __ATOMIC_ACQUIRE);
    return ph == Z8_NFSP_IDLE || (ticket && ph == Z8_NFSP_HANDOFF &&
        __atomic_load_n(&p->generation, __ATOMIC_ACQUIRE) == ticket);
}

static inline int z8_np_slot_processing(const struct z8_native_filmsim_photo *p,
                                        uint64_t outer)
{
    if (!p) return 0;
    uint32_t ph = __atomic_load_n(&p->phase, __ATOMIC_ACQUIRE);
    return __atomic_load_n(&p->outer, __ATOMIC_ACQUIRE) == outer &&
           (ph == Z8_NFSP_PENDING || ph == Z8_NFSP_COPY || ph == Z8_NFSP_PROCESS);
}

static inline void z8_np_load_slots(struct z8_native_filmsim_photo *slots[Z8_NFSP_SLOT_COUNT])
{
    for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
        slots[i] = filmsim_runtime_photo_slot(i);
    }
}

static inline uint16_t z8_np_probe_wait_bits(uint32_t event)
{
    return event == 0x80000u ? 1u : event == 0x40000u ? 2u :
           event == 0x200000u ? 4u : event == 0x40u ? 8u : 0u;
}

static inline int z8_np_probe_slot_for_ctx(struct z8_native_filmsim_photo *slots[Z8_NFSP_SLOT_COUNT],
                                           uint64_t ctx)
{
    for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
        if (slots[i] && z8_nfsp_context_generation(slots[i], ctx)) {
            return (int)i;
        }
    }
    return -1;
}

static inline int z8_np_probe_slot_for_outer(struct z8_native_filmsim_photo *slots[Z8_NFSP_SLOT_COUNT],
                                             uint64_t outer)
{
    for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
        if (slots[i] &&
            __atomic_load_n(&slots[i]->outer, __ATOMIC_ACQUIRE) == outer &&
            __atomic_load_n(&slots[i]->phase, __ATOMIC_ACQUIRE) == Z8_NFSP_COLLECT) {
            return (int)i;
        }
    }
    return -1;
}

#if defined(__aarch64__) && defined(__ELF__) && !defined(FILMSIM_HOST_TEST)
__attribute__((section(".reserve_slot_a.lut_wait"),noinline,minsize))
#endif
static int z8_np_begin_nfsp(struct z8_native_filmsim_photo *slots[Z8_NFSP_SLOT_COUNT],
                            uint64_t ctx, const Z8FilmSimConfig *cfg, uint32_t seq,
                            int allow_hda_overflow, int no_wait_when_busy,
                            int allow_lut_handoff)
{
    struct z8_native_filmsim_photo *chosen = 0;
    int begun = 0;
    int any_tried = 0;
    uint64_t waiting[Z8_NFSP_SLOT_COUNT] = {0};
    uint64_t t0 = filmsim_runtime_time_us();
    volatile Z8NfspProbeHdr *ph = z8_np_probe_touch();
    z8_np_probe_inc(&ph->begin_calls);
    int had_free = 0;
    for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
        if (z8_np_available(slots[i], 0)) {
            had_free = 1;
            break;
        }
    }
    unsigned break_code = Z8_NP_BRK_UNKNOWN;
    if (!had_free) {
        unsigned busy = 0u;
        for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
            if (slots[i] &&
                __atomic_load_n(&slots[i]->phase, __ATOMIC_ACQUIRE) != Z8_NFSP_IDLE) {
                ++busy;
            }
        }
        z8_np_probe_inc(&ph->begin_waits);
        z8_np_probe_event(Z8_NP_EV_RESIZE_WAIT_START, 0xffu, 0u, 0u,
                          (uint16_t)busy, (uint16_t)seq, 0u, (uint32_t)t0);
    }
    /* Bounded wait for an NFSP slot. Firmware waits long enough to process every
     * burst frame (C20 throttles); test/HDA builds keep 1.5s. Any in-flight slot
     * is waitable; QUARANTINE is the only state that never drains. */
    for (unsigned wait_i = 0u; wait_i <= Z8_NP_SLOT_WAIT_MS; ++wait_i) {
        for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
            if (z8_np_available(slots[i], waiting[i])) {
                begun = z8_nfsp_begin_waiting(slots[i], ctx, cfg, seq, waiting[i]);
                if (begun) {
                    chosen = slots[i];
                    break;
                }
                /* A failed claim on a slot that is still IDLE/HANDOFF is persistent
                 * (invalid config/ops); a phase change is a normal multi-thread race
                 * and must keep waiting instead of dropping the frame. */
                if (z8_np_available(slots[i], waiting[i])) {
                    any_tried = 1;
                }
            }
        }
        if (chosen) {
            break;
        }
        if (any_tried) {
            break_code = Z8_NP_BRK_ANY_TRIED;
            break;
        }
        /* PLAY can delay cleanup after all seven JPEG calls have
         * returned. Only the older, fully acknowledged slot may go. */
        if (!(wait_i & 15u)) {
            int retired = 0;
            for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
                if (z8_nfsp_retire_encoded(slots[i], seq)) {
                    retired = 1;
                    break;
                }
            }
            if (retired) {
                continue;
            }
        }
        /* JPEG/RAW+JPEG overflow must not park the capture hook for 1.5 s.
         * With HDA removed this frame simply falls back to the stock write. */
        if (allow_hda_overflow || no_wait_when_busy) {
            break_code = Z8_NP_BRK_NO_WAIT_CFG;
            break;
        }
        if (wait_i >= Z8_NP_SLOT_WAIT_MS) {
            break_code = Z8_NP_BRK_TIMEOUT;
            break;
        }
        int any_waitable = 0;
        for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
            if (z8_np_slot_self_draining(slots[i])) {
                any_waitable = 1;
                break;
            }
        }
        if (!any_waitable) {
            break_code = Z8_NP_BRK_NO_WAITABLE;
            break;
        }
        Z8FilmSimConfig check;
        if (!filmsim_runtime_photo_config(&check, 0)) {
            break_code = Z8_NP_BRK_CFG_FAIL;
            break;
        }
        uint64_t now = filmsim_runtime_time_us();
        if (t0 && now >= t0 && (now - t0) >= Z8_NP_SLOT_WAIT_US) {
            break_code = Z8_NP_BRK_TIMEOUT;
            break;
        }
        if (allow_lut_handoff) {
            for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
                if (!waiting[i]) {
                    waiting[i] = z8_nfsp_lut_waiter(slots[i], 0);
                }
            }
        }
        Z8_NP_SLEEP_1MS(slots[0]);
    }
    if (!had_free) {
        uint64_t now_end = filmsim_runtime_time_us();
        uint64_t dt = (now_end >= t0) ? (now_end - t0) : 0u;
        uint32_t dt_us = dt > UINT64_C(0xffffffff) ? UINT32_C(0xffffffff) : (uint32_t)dt;
        uint32_t dt_ms = dt_us / 1000u;
        if (dt_ms > 0xffffu) {
            dt_ms = 0xffffu;
        }
        z8_np_probe_set(&ph->begin_last_wait_us, dt_us);
        z8_np_probe_max(&ph->begin_max_wait_us, dt_us);
        uint32_t tot = __atomic_load_n(&ph->begin_total_wait_us, __ATOMIC_RELAXED) + dt_us;
        z8_np_probe_set(&ph->begin_total_wait_us, tot);
        if (!chosen) {
            if (break_code == Z8_NP_BRK_TIMEOUT) {
                z8_np_probe_inc(&ph->begin_timeouts);
            } else if (break_code == Z8_NP_BRK_ANY_TRIED) {
                z8_np_probe_inc(&ph->begin_any_tried);
            } else if (break_code == Z8_NP_BRK_NO_WAITABLE) {
                z8_np_probe_inc(&ph->begin_no_waitable);
            } else if (break_code == Z8_NP_BRK_CFG_FAIL) {
                z8_np_probe_inc(&ph->begin_cfg_fail);
            } else {
                z8_np_probe_inc(&ph->begin_timeouts);
            }
        }
        z8_np_probe_event(Z8_NP_EV_RESIZE_WAIT_END, 0xffu, 0u,
                          (uint8_t)break_code, (uint16_t)dt_ms,
                          (uint16_t)seq, (uint16_t)(dt_us >> 16),
                          (uint32_t)now_end);
    }
    for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
        if (waiting[i] && chosen != slots[i]) {
            (void)z8_nfsp_lut_waiter(slots[i], waiting[i]);
        }
    }
    if (begun && chosen) {
        Z8FilmSimConfig check;
        if (!filmsim_runtime_photo_config(&check, 0)) {
            z8_nfsp_cancel(chosen);
            z8_np_probe_inc(&ph->begin_no_slot);
            return -1;
        }
        return 1;
    }
    z8_np_probe_inc(&ph->begin_no_slot);
    if (!allow_hda_overflow) {
        if (!any_tried && slots[0]) {
            __atomic_fetch_add(&slots[0]->photos_bypassed, 1u, __ATOMIC_RELAXED);
        }
    }
    return 0;
}

Z8_NP_COLD_SECT
static void z8_np_wait_nfsp(struct z8_native_filmsim_photo *slots[Z8_NFSP_SLOT_COUNT],
                            struct z8_native_filmsim_photo *p,
                            uint64_t g, uint64_t start_us)
{
    while (!z8_nfsp_poll_generation(p, g)) {
        uint64_t elapsed = filmsim_runtime_time_us() - start_us;
        if (__atomic_load_n(&p->phase, __ATOMIC_ACQUIRE) == Z8_NFSP_PENDING) {
            int blocked = 0;
            if (elapsed >= UINT64_C(1200000)) {
                for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
                    if (slots[i] && slots[i] != p &&
                        __atomic_load_n(&slots[i]->phase, __ATOMIC_ACQUIRE) == Z8_NFSP_READY) {
                        blocked = 1;
                        break;
                    }
                }
            }
            uint32_t play = filmsim_play_sequence();
            if (blocked && z8_nfsp_yield_pending_hdf(p, g, play, blocked)) {
                break;
            }
        }
        if (elapsed >= FILMSIM_PHOTO_TIMEOUT_US) {
            z8_nfsp_timeout_generation(p, g);
        }
        Z8_NP_SLEEP_1MS(p);
    }
}

uint64_t z8_np_hook_resize(uint64_t ctx)
{
    live_exposure_confirm_notify();
#if FILMSIM_HDA_ENABLED
    Z8HdfAsyncEngine *eng = filmsim_runtime_async_hdf();
#else
    Z8HdfAsyncEngine *eng = 0;
#endif
    struct z8_native_filmsim_photo *slots[Z8_NFSP_SLOT_COUNT];
    z8_np_load_slots(slots);
    struct z8_native_filmsim_photo *s0 = slots[0];
    Z8FilmSimConfig cfg = {0};
    uint32_t seq = 0u;
    int active = filmsim_runtime_photo_config(&cfg, &seq);
    int want_lut = filmsim_runtime_still_lut_active();
    int want_hdf = active && z8_filmsim_cfg_needs_hdf(&cfg);
    int want_grain = active && z8_filmsim_cfg_needs_grain(&cfg);
    if (z8_hs_rate_frame_engaged((uint64_t)ctx)) {
        active = 0;
        want_lut = 0;
        want_hdf = 0;
        want_grain = 0;
    }

    uint32_t quality = 3u, container = 0u;
    int m_ok = z8_np_probe_meta(s0, eng, ctx, &quality, &container);

    if (!active && !want_lut) {
#if FILMSIM_HDA_ENABLED
        if (eng) {
            if (m_ok && (container == 1u || quality == 1u)) {
                z8_hdf_async_release_if_dormant(eng);
            } else {
                z8_hdf_async_on_resize(eng, ctx, 0, seq, 0, 0, 0);
            }
        } else if (s0) {
            __atomic_fetch_add(&s0->photos_bypassed, 1u, __ATOMIC_RELAXED);
        }
#else
        if (s0) {
            __atomic_fetch_add(&s0->photos_bypassed, 1u, __ATOMIC_RELAXED);
        }
#endif
        uint64_t result = z8_np_original_resize(ctx);
        return result;
    }
    filmsim_runtime_note_photo_activity();

    /* NFSP-Primary + HDA1-Overflow routing:
     *   - container == 1 (HIF10) or quality == 1 (RAW-only) or (quality == 0 && raw_apply != OFF)
     *       -> NFSP only (HDA1 cannot grade HIF10 or .NEF previews).
     *   - 8-bit JPEG-only (quality == 3) or RAW+JPEG (quality == 0 && raw_apply == OFF)
     *       -> NFSP primary (one-pass stock HW JPEG to Slot A+B; a pure LUT can also
     *          supply the NEF preview without modifying the RAW mosaic),
     *          overflowing cleanly to async HDA1 ONLY if NFSP cannot acquire a slot! */
    int meta_nfsp_only = m_ok && (container == 1u || quality == 1u ||
                                  (quality == 0u && cfg.raw_apply != Z8_RAW_APPLY_OFF));
    int nfsp_only = (!eng) || meta_nfsp_only;
    int can_hda_overflow = (!nfsp_only && eng != 0);
    int no_wait_when_busy = 0;

#if FILMSIM_HDA_ENABLED
    if (eng) {
        /* Free dormant HDA1 slabs whenever NFSP is primary so Playback retains full headroom. */
        z8_hdf_async_release_if_dormant(eng);
    }
#endif
    if (m_ok && quality == 1u && container != 1u && !want_lut) {
        int raw_hdf = (cfg.raw_apply >= Z8_RAW_APPLY_HDF_ONLY) && want_hdf;
        int raw_grain = (cfg.raw_apply == Z8_RAW_APPLY_HDF_GRAIN) && want_grain;
        if (!raw_hdf && !raw_grain) {
            /* RAW-only with raw_apply OFF (or HDF-only when only Grain active): 0 B alloc! */
            if (s0) {
                __atomic_fetch_add(&s0->photos_bypassed, 1u, __ATOMIC_RELAXED);
            }
            uint64_t result = z8_np_original_resize(ctx);
            filmsim_runtime_note_photo_activity();
            return result;
        }
    }

    int pure_lut = m_ok && active && want_lut && !want_hdf && !want_grain &&
                   container == 0u && (quality == 0u || quality == 3u) &&
                   cfg.raw_apply == Z8_RAW_APPLY_OFF;
#if FILMSIM_HDA_ENABLED
    int hda_busy = can_hda_overflow && eng && z8_hdf_async_worker_active(eng) &&
                   __atomic_load_n(&eng->defer_count, __ATOMIC_ACQUIRE) != 0u;
#else
    int hda_busy = 0;
#endif
    int begun = 0;
    if (!hda_busy && slots[0]) {
        begun = z8_np_begin_nfsp(slots, ctx, &cfg, seq,
                                 can_hda_overflow, no_wait_when_busy, pure_lut);
    }
    {
        volatile Z8NfspProbeHdr *ph = z8_np_probe_touch();
        z8_np_probe_inc(&ph->resize_calls);
        if (begun) {
            int si = z8_np_probe_slot_for_ctx(slots, ctx);
            z8_np_probe_inc(&ph->resize_claimed);
            if (si >= 0) {
                z8_np_probe_slot((unsigned)si, slots[si]);
                z8_np_probe_event(Z8_NP_EV_RESIZE_CLAIM, (uint8_t)si,
                                  (uint8_t)__atomic_load_n(&slots[si]->phase, __ATOMIC_ACQUIRE),
                                  0u, (uint16_t)seq, (uint16_t)seq, 0u,
                                  (uint32_t)filmsim_runtime_time_us());
            }
        } else if (active || want_lut) {
            z8_np_probe_inc(&ph->resize_bypassed);
            z8_np_probe_event(Z8_NP_EV_RESIZE_BYPASS, 0xffu, 0u,
                              (uint8_t)(begun < 0 ? 1u : 0u), (uint16_t)seq,
                              (uint16_t)seq, 0u, (uint32_t)filmsim_runtime_time_us());
        }
    }
#if FILMSIM_HDA_ENABLED
    if (!begun && can_hda_overflow) {
        z8_hdf_async_on_resize_deferred(eng, ctx, &cfg, seq, want_lut, want_hdf, want_grain);
    }
#endif
    (void)begun;
    uint64_t result = z8_np_original_resize(ctx);
    filmsim_runtime_note_photo_activity();
    return result;
}

uint64_t z8_np_hook_thumbnail(uint64_t ctx)
{
    struct z8_native_filmsim_photo *slots[Z8_NFSP_SLOT_COUNT];
    z8_np_load_slots(slots);
    struct z8_native_filmsim_photo *p = 0;
    uint64_t g = 0u;
    for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
        if (slots[i]) {
            g = z8_nfsp_context_generation(slots[i], ctx);
            if (g) {
                p = slots[i];
                break;
            }
        }
    }
    if (p && g) {
        filmsim_runtime_note_photo_activity();
    }
    uint64_t result = z8_np_original_thumbnail(ctx);
    if (result) {
        if (p && g) {
            filmsim_runtime_note_photo_activity();
        }
        return result;
    }
    if (p && g) {
        uint64_t start_us = filmsim_runtime_time_us();
        if (z8_nfsp_prepare_generation(p, ctx, g, start_us, FILMSIM_PHOTO_TIMEOUT_US)) {
            z8_np_wait_nfsp(slots, p, g, start_us);
        }
        filmsim_runtime_note_photo_activity();
        return result;
    }
#if FILMSIM_HDA_ENABLED
    Z8HdfAsyncEngine *eng = filmsim_runtime_async_hdf();
    if (eng) {
        /* Strictly non-blocking NV16 snapshot enqueue for 8-bit JPEG / RAW+JPEG (raw_apply==0). */
        (void)z8_hdf_async_on_thumbnail(eng, ctx);
    }
#endif
    return result;
}

uint64_t z8_np_hook_cleanup(uint64_t outer)
{
    filmsim_runtime_note_photo_activity();
    struct z8_native_filmsim_photo *slots[Z8_NFSP_SLOT_COUNT];
    z8_np_load_slots(slots);
    struct z8_native_filmsim_photo *p = 0;
    int p_idx = -1;
    uint64_t g = 0u;
    for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
        if (slots[i] && slots[i]->outer == outer) {
            g = z8_nfsp_cleanup_begin(slots[i], outer);
            if (g) {
                p = slots[i];
                p_idx = (int)i;
                break;
            }
        }
    }
    if (!g) {
        for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
            g = z8_nfsp_cleanup_begin(slots[i], outer);
            if (g) {
                p = slots[i];
                p_idx = (int)i;
                break;
            }
        }
    }
    uint64_t cleanup_t0 = filmsim_runtime_time_us();
    /* Bounded wait (<= 5000 ms) so a stalled source reader can never permanently hang PhotoDevelop */
    int cleanup_done = 0;
    if (p && z8_nfsp_cleanup_poll(p, g)) {
        cleanup_done = 1;
    }
    if (p && !cleanup_done) {
        volatile Z8NfspProbeHdr *ph = z8_np_probe_touch();
        z8_np_probe_inc(&ph->cleanup_waits);
        z8_np_probe_event(Z8_NP_EV_CLEANUP_WAIT, (uint8_t)p_idx,
                          (uint8_t)__atomic_load_n(&p->phase, __ATOMIC_ACQUIRE),
                          0u, 0u, (uint16_t)p->shot_seq, 0u, (uint32_t)cleanup_t0);
    }
    unsigned cleanup_waits = 0u;
    while (p && !cleanup_done && cleanup_waits < 5000u) {
        uint64_t now = filmsim_runtime_time_us();
        if (cleanup_t0 && now >= cleanup_t0 && now - cleanup_t0 >= UINT64_C(5000000) &&
            __atomic_load_n(&p->generation, __ATOMIC_ACQUIRE) == g) {
            z8_nfsp_cancel(p);
        }
        Z8_NP_SLEEP_1MS(p);
        ++cleanup_waits;
        if (z8_nfsp_cleanup_poll(p, g)) {
            cleanup_done = 1;
        }
    }
    if (p) {
        volatile Z8NfspProbeHdr *ph = z8_np_probe_touch();
        uint32_t now_end = (uint32_t)filmsim_runtime_time_us();
        uint32_t dt = now_end - (uint32_t)cleanup_t0;
        uint32_t dt_ms = dt / 1000u;
        if (dt_ms > 0xffffu) {
            dt_ms = 0xffffu;
        }
        if (!cleanup_done) {
            z8_np_probe_inc(&ph->cleanup_timeouts);
        }
        z8_np_probe_event(Z8_NP_EV_CLEANUP_WAIT, (uint8_t)p_idx,
                          (uint8_t)__atomic_load_n(&p->phase, __ATOMIC_ACQUIRE),
                          (uint8_t)(cleanup_done ? 0u : 1u), (uint16_t)dt_ms,
                          (uint16_t)p->shot_seq, 0u, now_end);
        z8_np_probe_slot((unsigned)p_idx, p);
    }
#if FILMSIM_HDA_ENABLED
    Z8HdfAsyncEngine *eng = filmsim_runtime_async_hdf();
    if (eng) {
        /* Strictly non-blocking HDA1 cleanup notification (no-op if shot belonged to NFSP). */
        z8_hdf_async_on_cleanup(eng, outer);
    }
#endif
    uint64_t result = z8_np_original_cleanup(outer);
    if (p) {
        z8_nfsp_cleanup_end(p, g);
    }
    filmsim_runtime_note_photo_activity();
    return result;
}

uint64_t z8_np_hook_wait64(uint64_t event_obj, uint32_t event, uint64_t output,
                           uint32_t timeout, uint64_t outer)
{
    struct z8_native_filmsim_photo *slots[Z8_NFSP_SLOT_COUNT];
    z8_np_load_slots(slots);
    int si = z8_np_probe_slot_for_outer(slots, outer);
    uint32_t old_ws = si >= 0 ? __atomic_load_n(&slots[si]->wait_seen, __ATOMIC_ACQUIRE) : 0u;
    uint64_t result = Z8_NP_CALL_WAIT64(event_obj, event, output, timeout);
    for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
        z8_nfsp_wait_return(filmsim_runtime_photo_slot(i), outer, event, result);
    }
    if (si >= 0) {
        volatile Z8NfspProbeHdr *ph = z8_np_probe_touch();
        uint32_t new_ws = __atomic_load_n(&slots[si]->wait_seen, __ATOMIC_ACQUIRE);
        uint16_t bits = z8_np_probe_wait_bits(event);
        if ((result & 1u) == 0u) {
            z8_np_probe_inc(&ph->wait_fail_events);
            z8_np_probe_event(Z8_NP_EV_WAIT_FAIL, (uint8_t)si, Z8_NFSP_COLLECT,
                              0u, bits, (uint16_t)slots[si]->shot_seq, 0u,
                              (uint32_t)filmsim_runtime_time_us());
        } else if (old_ws != Z8_NFSP_WAIT_ALL && new_ws == Z8_NFSP_WAIT_ALL) {
            z8_np_probe_inc(&ph->wait_done_events);
            z8_np_probe_event(Z8_NP_EV_WAIT_DONE, (uint8_t)si, Z8_NFSP_COLLECT,
                              0u, bits, (uint16_t)slots[si]->shot_seq, 0u,
                              (uint32_t)filmsim_runtime_time_us());
        }
        z8_np_probe_slot((unsigned)si, slots[si]);
    }
#if FILMSIM_HDA_ENABLED
    Z8HdfAsyncEngine *eng = filmsim_runtime_async_hdf();
    if (eng) {
        z8_hdf_async_on_wait(eng, outer, event, result);
    }
#endif
    return result;
}

uint64_t z8_np_hook_wait54(uint64_t event_obj, uint32_t event, uint64_t output,
                           uint32_t timeout, uint64_t outer)
{
    struct z8_native_filmsim_photo *slots[Z8_NFSP_SLOT_COUNT];
    z8_np_load_slots(slots);
    int si = z8_np_probe_slot_for_outer(slots, outer);
    uint32_t old_ws = si >= 0 ? __atomic_load_n(&slots[si]->wait_seen, __ATOMIC_ACQUIRE) : 0u;
    uint64_t result = Z8_NP_CALL_WAIT54(event_obj, event, output, timeout);
    for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
        z8_nfsp_wait_return(filmsim_runtime_photo_slot(i), outer, event, result);
    }
    if (si >= 0) {
        volatile Z8NfspProbeHdr *ph = z8_np_probe_touch();
        uint32_t new_ws = __atomic_load_n(&slots[si]->wait_seen, __ATOMIC_ACQUIRE);
        uint16_t bits = z8_np_probe_wait_bits(event);
        if ((result & 1u) == 0u) {
            z8_np_probe_inc(&ph->wait_fail_events);
            z8_np_probe_event(Z8_NP_EV_WAIT_FAIL, (uint8_t)si, Z8_NFSP_COLLECT,
                              0u, bits, (uint16_t)slots[si]->shot_seq, 0u,
                              (uint32_t)filmsim_runtime_time_us());
        } else if (old_ws != Z8_NFSP_WAIT_ALL && new_ws == Z8_NFSP_WAIT_ALL) {
            z8_np_probe_inc(&ph->wait_done_events);
            z8_np_probe_event(Z8_NP_EV_WAIT_DONE, (uint8_t)si, Z8_NFSP_COLLECT,
                              0u, bits, (uint16_t)slots[si]->shot_seq, 0u,
                              (uint32_t)filmsim_runtime_time_us());
        }
        z8_np_probe_slot((unsigned)si, slots[si]);
    }
#if FILMSIM_HDA_ENABLED
    Z8HdfAsyncEngine *eng = filmsim_runtime_async_hdf();
    if (eng) {
        z8_hdf_async_on_wait(eng, outer, event, result);
    }
#endif
    return result;
}

uint64_t z8_np_hook_thumbnail_resize(uint64_t params, uint64_t outer)
{
    struct z8_native_filmsim_photo *slots[Z8_NFSP_SLOT_COUNT];
    z8_np_load_slots(slots);
    int si = z8_np_probe_slot_for_outer(slots, outer);
    uint64_t result = Z8_NP_CALL_THUMB_RESIZE(params);
    for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
        z8_nfsp_thumbnail_return(filmsim_runtime_photo_slot(i), outer, result);
    }
    if (si >= 0) {
        z8_np_probe_event(Z8_NP_EV_THUMB, (uint8_t)si, Z8_NFSP_COLLECT,
                          (uint8_t)(result ? 0u : 1u), (uint16_t)result,
                          (uint16_t)slots[si]->shot_seq, 0u,
                          (uint32_t)filmsim_runtime_time_us());
        z8_np_probe_slot((unsigned)si, slots[si]);
    }
#if FILMSIM_HDA_ENABLED
    Z8HdfAsyncEngine *eng = filmsim_runtime_async_hdf();
    if (eng) {
        z8_hdf_async_on_thumbnail_resize(eng, outer, result);
    }
#endif
    return result;
}

uint64_t z8_np_hook_engine_ex(uint64_t engine, void *params, uint64_t outer,
                              uint32_t engine_slot)
{
    filmsim_runtime_note_photo_activity();
    struct z8_native_filmsim_photo *slots[Z8_NFSP_SLOT_COUNT];
    z8_np_load_slots(slots);
    struct z8_native_filmsim_photo *owner = 0;
    int owner_idx = -1;
    _Alignas(16) uint8_t local[0x50], descriptor[0x28];
    int swapped = 0;
    for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
        if (slots[i] &&
            z8_nfsp_engine_begin_ex(slots[i], outer, params, local, descriptor, engine_slot)) {
            swapped = 1;
            owner = slots[i];
            owner_idx = (int)i;
            break;
        }
    }
    if (!swapped) {
        struct z8_native_filmsim_photo *waitp = 0;
        int waitp_idx = -1;
        for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
            if (z8_np_slot_processing(slots[i], outer)) {
                waitp = slots[i];
                waitp_idx = (int)i;
                break;
            }
        }
        if (waitp) {
            volatile Z8NfspProbeHdr *ph = z8_np_probe_touch();
            uint64_t t0 = filmsim_runtime_time_us();
            z8_np_probe_inc(&ph->engine_waits);
            z8_np_probe_event(Z8_NP_EV_ENGINE_WAIT_START, (uint8_t)waitp_idx,
                              (uint8_t)__atomic_load_n(&waitp->phase, __ATOMIC_ACQUIRE),
                              0u, (uint16_t)engine_slot,
                              (uint16_t)__atomic_load_n(&waitp->shot_seq, __ATOMIC_ACQUIRE),
                              0u, (uint32_t)t0);
            for (;;) {
                uint32_t ph = __atomic_load_n(&waitp->phase, __ATOMIC_ACQUIRE);
                if (ph != Z8_NFSP_PENDING && ph != Z8_NFSP_COPY &&
                    ph != Z8_NFSP_PROCESS) {
                    break;
                }
                if (__atomic_load_n(&waitp->cancel, __ATOMIC_ACQUIRE) ||
                    __atomic_load_n(&waitp->retire, __ATOMIC_ACQUIRE)) {
                    break;
                }
                uint64_t now = filmsim_runtime_time_us();
                if (t0 && now >= t0 && now - t0 >= UINT64_C(1500000)) {
                    break;
                }
                Z8_NP_SLEEP_1MS(waitp);
            }
            uint32_t ph_end = __atomic_load_n(&waitp->phase, __ATOMIC_ACQUIRE);
            int timed_out = (ph_end == Z8_NFSP_PENDING || ph_end == Z8_NFSP_COPY ||
                             ph_end == Z8_NFSP_PROCESS);
            uint64_t now_end = filmsim_runtime_time_us();
            uint64_t dt = (now_end >= t0) ? (now_end - t0) : 0u;
            uint32_t dt_ms = dt / 1000u;
            if (dt_ms > 0xffffu) {
                dt_ms = 0xffffu;
            }
            if (timed_out) {
                z8_np_probe_inc(&ph->engine_timeouts);
            }
            z8_np_probe_event(Z8_NP_EV_ENGINE_WAIT_END, (uint8_t)waitp_idx,
                              (uint8_t)ph_end, (uint8_t)(timed_out ? 1u : 0u),
                              (uint16_t)dt_ms,
                              (uint16_t)__atomic_load_n(&waitp->shot_seq, __ATOMIC_ACQUIRE),
                              0u, (uint32_t)now_end);
            for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
                if (slots[i] &&
                    z8_nfsp_engine_begin_ex(slots[i], outer, params, local, descriptor, engine_slot)) {
                    swapped = 1;
                    owner = slots[i];
                    owner_idx = (int)i;
                    break;
                }
            }
        }
    }
    if (swapped && owner) {
        volatile Z8NfspProbeHdr *ph = z8_np_probe_touch();
        z8_np_probe_inc(&ph->engine_swaps);
        z8_np_probe_event(Z8_NP_EV_ENGINE_SWAP, (uint8_t)(owner_idx < 0 ? 0xff : owner_idx),
                          (uint8_t)__atomic_load_n(&owner->phase, __ATOMIC_ACQUIRE),
                          0u, (uint16_t)engine_slot, (uint16_t)owner->shot_seq, 0u,
                          (uint32_t)filmsim_runtime_time_us());
        if (owner_idx >= 0) {
            z8_np_probe_slot((unsigned)owner_idx, owner);
        }
    }

#if FILMSIM_HDA_ENABLED
    Z8HdfAsyncEngine *eng = (!swapped) ? filmsim_runtime_async_hdf() : 0;
    _Alignas(16) uint8_t pre_params[0x50];
    int want_hda_cap = (eng != 0 && params != 0 && engine_slot != Z8_NFSP_SLOT_NEF_PREVIEW);
    if (want_hda_cap) {
        memcpy(pre_params, params, sizeof(pre_params));
    }
#endif

    int job2_retry_guard = (swapped && owner && engine_slot == Z8_NFSP_SLOT_NEF_PREVIEW);
    uint8_t *out_desc = 0;
    void *rc_ptr = 0;
    void *res_ptr = 0;
    uint8_t saved_res[0x60];
    uint8_t saved_rc[0x20];
    uint32_t saved_out_sz = 0u;
    if (job2_retry_guard) {
        memcpy(&out_desc, (const uint8_t *)params + 0x10u, sizeof(out_desc));
        memcpy(&rc_ptr,   (const uint8_t *)params + 0x40u, sizeof(rc_ptr));
        memcpy(&res_ptr,  (const uint8_t *)params + 0x48u, sizeof(res_ptr));
        if (res_ptr) {
            memcpy(saved_res, res_ptr, sizeof(saved_res));
        }
        if (rc_ptr) {
            memcpy(saved_rc, rc_ptr, sizeof(saved_rc));
        }
        if (out_desc) {
            memcpy(&saved_out_sz, out_desc + 0x10u, sizeof(saved_out_sz));
        }
    }
    uint64_t result = Z8_NP_CALL_JPEG_ENGINE(engine, swapped ? local : params);
    if (swapped && owner) {
        if (result != 1u) {
            volatile Z8NfspProbeHdr *ph = z8_np_probe_touch();
            z8_np_probe_inc(&ph->engine_fails);
            z8_np_probe_event(Z8_NP_EV_ENGINE_FAIL, (uint8_t)(owner_idx < 0 ? 0xff : owner_idx),
                              (uint8_t)__atomic_load_n(&owner->phase, __ATOMIC_ACQUIRE),
                              (uint8_t)(result & 0xffu), (uint16_t)(result >> 8),
                              (uint16_t)owner->shot_seq, 0u,
                              (uint32_t)filmsim_runtime_time_us());
        }
        if (result != 1u && job2_retry_guard) {
            /* EXPEED 7 engine 15e2 Job 2 (fixed 7.04 MiB Basic NEF preview) hit err 85
             * output overflow on a worst-case grained scene: restore caller buffers and
             * retry once with the pristine stock un-grained source params (0% shot fail). */
            if (res_ptr) {
                memcpy(res_ptr, saved_res, sizeof(saved_res));
            }
            if (rc_ptr) {
                memcpy(rc_ptr, saved_rc, sizeof(saved_rc));
            }
            if (out_desc) {
                memcpy(out_desc + 0x10u, &saved_out_sz, sizeof(saved_out_sz));
            }
            result = Z8_NP_CALL_JPEG_ENGINE(engine, params);
            __atomic_fetch_add(&owner->job2_grain_bypasses, 1u, __ATOMIC_RELAXED);
        } else {
            memcpy((uint8_t *)params + 0x20u, local + 0x20u, 0x28u);
        }
        if (engine_slot == Z8_NFSP_SLOT_NEF_PREVIEW) {
            /* Job 2 has returned (or was retried with stock params); the
             * private plane is no longer referenced by the NEF preview. */
            __atomic_fetch_or(&owner->job2_grain_bypasses, Z8_NFSP_JOB2_DONE_BIT,
                              __ATOMIC_RELEASE);
        }
        z8_nfsp_engine_end(owner, result);
    }
#if FILMSIM_HDA_ENABLED
    else if (want_hda_cap && result == 1u) {
        /* Strictly non-blocking capture of stock HW JPEG params + coding-stream digest
         * (no-op if outer is not tracked by HDA1, preventing any double-grading). */
        z8_hdf_async_on_engine_capture(eng, outer, (uint32_t)engine, pre_params, engine_slot);
    }
#endif
    filmsim_runtime_note_photo_activity();
    return result;
}

uint64_t z8_np_hook_engine(uint64_t engine, void *params, uint64_t outer)
{
    return z8_np_hook_engine_ex(engine, params, outer, Z8_NFSP_SLOT_DEFAULT);
}

Z8_NP_COLD_SECT
static __attribute__((noinline))
void z8_np_review_wait(struct z8_native_filmsim_photo *slots[Z8_NFSP_SLOT_COUNT],
                       Z8HdfAsyncEngine *eng, uint64_t outer)
{
    (void)eng;
    for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
        if (slots[i]) {
            z8_nfsp_review_mark_priority(slots[i], outer);
        }
    }
#if FILMSIM_HDA_ENABLED
    if (eng) {
        (void)z8_hdf_async_review_request(eng, outer);
    }
#endif
    int need_wait = 0;
    for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
        if (slots[i] && z8_nfsp_review_should_wait(slots[i], outer)) {
            need_wait = 1;
            break;
        }
    }
#if FILMSIM_HDA_ENABLED
    int nh = eng ? z8_hdf_async_review_should_wait(eng, outer) : 0;
#else
    int nh = 0;
#endif
    if (!need_wait && !nh) {
        return;
    }
    uint64_t t0 = filmsim_runtime_time_us();
    for (unsigned w = 0u; w < 3000u; ++w) {
        struct z8_native_filmsim_photo *wait_slot = 0;
        for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
            if (slots[i] && z8_nfsp_review_should_wait(slots[i], outer)) {
                wait_slot = slots[i];
                break;
            }
        }
#if FILMSIM_HDA_ENABLED
        int wh = eng ? z8_hdf_async_review_should_wait(eng, outer) : 0;
#else
        int wh = 0;
#endif
        if (!wait_slot && !wh) {
            break;
        }
        if (filmsim_play_sequence() != 0u) {
            break;
        }
        uint64_t now = filmsim_runtime_time_us();
        if (t0 && now >= t0 && (now - t0) >= UINT64_C(3000000)) {
            break;
        }
        if (wait_slot) {
            Z8_NP_SLEEP_1MS(wait_slot);
        } else if (eng && eng->ops.sleep_ms) {
            eng->ops.sleep_ms(eng->ops.ctx, 1u);
        } else {
            Z8_NP_SLEEP_1MS(slots[0]);
        }
    }
}

uint64_t z8_np_hook_review_scaler(void *params, uint64_t outer)
{
    struct z8_native_filmsim_photo *slots[Z8_NFSP_SLOT_COUNT];
    z8_np_load_slots(slots);
#if FILMSIM_HDA_ENABLED
    Z8HdfAsyncEngine *eng = filmsim_runtime_async_hdf();
#else
    Z8HdfAsyncEngine *eng = 0;
#endif
    /* Bounded deadlock-free wait (<= 3000 ms) ONLY while CPU2 photo_worker owns this
     * exact shot in NFSP (PENDING/COPY/PROCESS) or HDA1 (RAM slot grading), prioritizing
     * the reviewed shot ahead of all queued burst work! */
    z8_np_review_wait(slots, eng, outer);
    struct z8_native_filmsim_photo *owner = 0;
#if FILMSIM_HDA_ENABLED
    uint32_t hda_jidx = UINT32_C(0xFFFFFFFF);
    int hda_swapped = 0;
#endif
    _Alignas(16) uint8_t local[Z8_NFSP_REVIEW_PARAMS_BYTES];
    int swapped = 0;
    for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
        if (slots[i] && z8_nfsp_review_begin(slots[i], outer, params, local)) {
            swapped = 1;
            owner = slots[i];
            break;
        }
    }
#if FILMSIM_HDA_ENABLED
    if (!swapped && eng) {
        hda_swapped = z8_hdf_async_review_begin(eng, outer, params, local, &hda_jidx);
        swapped = hda_swapped;
    }
    if (swapped && eng) {
        z8_hdf_async_review_note_scaler_swap(eng);
    }
#endif
    uint64_t result = Z8_NP_CALL_REVIEW_SCALER(swapped ? local : params);
    if (owner) {
        z8_nfsp_review_end(owner);
    }
#if FILMSIM_HDA_ENABLED
    else if (hda_swapped && eng) {
        z8_hdf_async_review_end(eng, hda_jidx);
    }
#endif
    return result;
}

/* Wraps FUN_40eade18 (Auto Image Review producer): when stock takes the [x22+0x28]==0
 * RAW quick-develop branch (bypassing 0x40eae0e4 scaler2) or scaler2 fell back ungraded,
 * grades the ~1.5 MP review output descriptor *(ctx + 0x6560) on CPU2/XM6 (~15 ms) before
 * display, skipping whenever 0x40eae0e4 already swapped (zero double-grading!). */
static Z8_NP_LOG_SECT uint64_t z8_np_review_func_body(uint64_t ctx)
{
#if FILMSIM_HDA_ENABLED
    Z8HdfAsyncEngine *eng = filmsim_runtime_async_hdf();
    uint32_t sw_before = eng ? z8_hdf_async_review_swap_seq(eng) : 0u;
    uint64_t result = z8_np_original_review_func(ctx);
    if (result != 0u || !eng || filmsim_play_sequence() != 0u ||
        z8_hs_rate_frame_engaged(ctx)) {
        return result;
    }
    /* Resolve the effective stages before checking the swap sequence: if the
     * scaler already swapped in an NFSP/HDA graded plane, record that output
     * so a later post-grade fallback cannot LUT/HDF/Grain it a second time. */
    Z8FilmSimConfig cfg = {0};
    int cfg_ok = filmsim_runtime_photo_config(&cfg, 0);
    int want_hdf = 0, want_grain = 0, want_lut = 0;
    if (cfg_ok) {
        want_hdf = z8_filmsim_cfg_needs_hdf(&cfg);
        want_grain = z8_filmsim_cfg_needs_grain(&cfg);
        want_lut = filmsim_runtime_still_lut_active();
        struct z8_native_filmsim_photo *s0 = filmsim_runtime_photo_slot(0u);
        uint32_t quality = 3u, container = 0u;
        if (z8_np_probe_meta(s0, eng, ctx, &quality, &container) &&
            quality == 1u && container != 1u) {
            want_hdf   = want_hdf && (cfg.raw_apply >= Z8_RAW_APPLY_HDF_ONLY);
            want_grain = want_grain && (cfg.raw_apply == Z8_RAW_APPLY_HDF_GRAIN);
        }
    }
    if (z8_hdf_async_review_swap_seq(eng) != sw_before) {
        if (cfg_ok) {
            z8_hdf_async_review_note_output(eng, ctx, &cfg, want_hdf, want_grain);
        }
        return result;
    }
    if (!cfg_ok || (!want_hdf && !want_grain && !want_lut)) {
        return result;
    }
    int post_ok = z8_hdf_async_review_post_grade(eng, ctx, &cfg, want_hdf, want_grain);
    (void)post_ok;
    return result;
#else
    (void)ctx;
    return z8_np_original_review_func(ctx);
#endif
}

uint64_t z8_np_hook_review_func(uint64_t ctx)
{
    return z8_np_review_func_body(ctx);
}

/* Issue #3 HIF 10-bit 4:2:0 HEVC Still Encoder Hooks:
 * FUN_40e81c08 copies 40 B descriptor from *(uint64_t *)params synchronously and
 * retains params+0x10 (caller stack pointer), so we temporarily swap *(uint64_t *)params
 * to the permanent planes[j].descriptor address inside p and immediately restore it. */
Z8_NP_COLD_SECT
void z8_np_hook_hevc_start(void *params, uint64_t cb, uint64_t outer)
{
    struct z8_native_filmsim_photo *slots[Z8_NFSP_SLOT_COUNT];
    z8_np_load_slots(slots);
    /* Without a completion byte, leave the stock HEVC descriptor untouched. */
    uint64_t completion = 0;
    if (params) {
        memcpy(&completion, (const uint8_t *)params + 0x40u, 8u);
    }
    if (!completion) {
        Z8_NP_CALL_HEVC_START(params, cb);
        return;
    }
    const void *priv_desc = 0;
    for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
        priv_desc = z8_nfsp_hevc_begin(slots[i], outer, params, 1);
        if (priv_desc) {
            break;
        }
    }
    uint64_t orig_desc = 0u;
    if (priv_desc && params) {
        uint64_t new_desc = (uint64_t)(uintptr_t)priv_desc;
        memcpy(&orig_desc, params, 8u);
        memcpy(params, &new_desc, 8u);
    }
    Z8_NP_CALL_HEVC_START(params, cb);
    if (priv_desc && params) {
        memcpy(params, &orig_desc, 8u);
    }
}

Z8_NP_COLD_SECT
void z8_np_hook_hevc_finish(void *params, uint64_t outer)
{
    Z8_NP_CALL_HEVC_FINISH(params);
    /* 0x40e81d78 writes (hw_err == 0) to *(uint8_t *)(*(void **)(params + 0x40)) if non-NULL. */
    uint64_t st_ptr = 0u;
    if (params) {
        memcpy(&st_ptr, (const uint8_t *)params + 0x40u, 8u);
    }
    uint64_t ok = (st_ptr && *(const uint8_t *)(uintptr_t)st_ptr == 1u) ? 1u : 0u;
    struct z8_native_filmsim_photo *slots[Z8_NFSP_SLOT_COUNT];
    z8_np_load_slots(slots);
    for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
        if (z8_nfsp_hevc_end(slots[i], outer, ok)) {
            break;
        }
    }
}

Z8_NP_COLD_SECT
uint64_t z8_np_hook_hevc_sync(void *params, uint64_t outer)
{
    struct z8_native_filmsim_photo *slots[Z8_NFSP_SLOT_COUNT];
    z8_np_load_slots(slots);
    struct z8_native_filmsim_photo *owner = 0;
    const void *priv_desc = 0;
    for (unsigned i = 0u; i < Z8_NFSP_SLOT_COUNT; ++i) {
        priv_desc = z8_nfsp_hevc_begin(slots[i], outer, params, 0);
        if (priv_desc) {
            owner = slots[i];
            break;
        }
    }
    uint64_t orig_desc = 0u;
    if (priv_desc && params) {
        uint64_t new_desc = (uint64_t)(uintptr_t)priv_desc;
        memcpy(&orig_desc, params, 8u);
        memcpy(params, &new_desc, 8u);
    }
    uint64_t res = Z8_NP_CALL_HEVC_SYNC(params);
    if (priv_desc && params) {
        memcpy(params, &orig_desc, 8u);
    }
    if (priv_desc && owner) {
        z8_nfsp_engine_end(owner, (res & 1u) ? 1u : 0u);
    }
    return res;
}

/* ============================================================================
 * Nikon MakerNote Tag 0x006B (Film Grain Metadata for Nikon NX Studio)
 *
 * Z8 C 3.11's unified little-endian TIFF IFD emitter (0x40d26464) populates
 * emitter->active[0..cnt-1] (capacity 100, offset +0x30) in Pass 1 and emits
 * entries + payloads in Pass 2. Hooking 0x40d2653c (between Pass 1 and Pass 2)
 * injects a single sorted .rodata Z8TiffTagDesc for Tag 0x006B (TIFF UNDEFINED,
 * 16 bytes: "0100" + intensity(1..6) + size(1=S,2=M,3=L) + 10 zero bytes) into
 * MakerNote IFDs (writer_ctx+0x34 == 5, emitter+0x18 == 0x440CD0B0) whenever
 * Nikon Zf Film Grain is active, and passes through untouched (0 bytes changed)
 * when Grain is Off, dormant, or SAFE.FLAG is active.
 * ============================================================================ */
#define Z8_MN_IFD_KIND_MAKERNOTE   5u
#define Z8_MN_DESC_TABLE_VA        UINT64_C(0x440CD0B0)
#define Z8_MN_EMITTER_DESC_OFF     0x18u
#define Z8_MN_EMITTER_ACTIVE_OFF   0x30u
#define Z8_MN_EMITTER_CNT_OFF      0x350u
#define Z8_MN_EMITTER_MAX_TAGS     100u
#define Z8_MN_WRITER_BASE_OFF      0x10u
#define Z8_MN_WRITER_CUR_OFF       0x20u
#define Z8_MN_WRITER_KIND_OFF      0x34u
#define Z8_MN_TAG_FILM_GRAIN       0x006Bu
#define Z8_MN_TYPE_UNDEFINED       7u
#define Z8_MN_FILM_GRAIN_BYTES     16u

typedef struct {
    uint16_t tag;       /* +0x00: 0x006B */
    uint16_t type;      /* +0x02: 7 (TIFF UNDEFINED) */
    uint32_t count;     /* +0x04: 16 */
    uint32_t value_off; /* +0x08: filled by write_fn with rel_off */
    uint32_t pad;       /* +0x0C: 0 */
    void (*write_fn)(uint8_t *ifd_entry, const void *meta_src, void *writer_ctx); /* +0x10 */
} Z8TiffTagDesc;

_Static_assert(sizeof(Z8TiffTagDesc) == 24u, "Z8TiffTagDesc must be 24 bytes");
_Static_assert(offsetof(Z8TiffTagDesc, write_fn) == 0x10u, "Z8TiffTagDesc.write_fn offset");

Z8_NP_COLD_SECT
void z8_mn_write_film_grain_entry(uint8_t *ifd_entry, void *writer_ctx,
                                  uint8_t intensity, uint8_t size)
{
    if (!ifd_entry || !writer_ctx) {
        return;
    }
    uint64_t tiff_base = 0u;
    uint64_t cur_ptr = 0u;
    memcpy(&tiff_base, (const uint8_t *)writer_ctx + Z8_MN_WRITER_BASE_OFF, sizeof(tiff_base));
    memcpy(&cur_ptr, (const uint8_t *)writer_ctx + Z8_MN_WRITER_CUR_OFF, sizeof(cur_ptr));
    if (!cur_ptr || cur_ptr < tiff_base) {
        return;
    }
    uint32_t rel_off = (uint32_t)(cur_ptr - tiff_base);

    /* Byte-wise writes into ifd_entry (2-byte aligned in TIFF IFD, SCTLR_EL1.A safe). */
    ifd_entry[4]  = (uint8_t)(Z8_MN_FILM_GRAIN_BYTES & 0xFFu);
    ifd_entry[5]  = 0u;
    ifd_entry[6]  = 0u;
    ifd_entry[7]  = 0u;
    ifd_entry[8]  = (uint8_t)(rel_off & 0xFFu);
    ifd_entry[9]  = (uint8_t)((rel_off >> 8) & 0xFFu);
    ifd_entry[10] = (uint8_t)((rel_off >> 16) & 0xFFu);
    ifd_entry[11] = (uint8_t)((rel_off >> 24) & 0xFFu);

    uint8_t payload[Z8_MN_FILM_GRAIN_BYTES];
    memset(payload, 0, sizeof(payload));
    payload[0] = (uint8_t)'0';
    payload[1] = (uint8_t)'1';
    payload[2] = (uint8_t)'0';
    payload[3] = (uint8_t)'0';
    if (intensity >= 1u && intensity <= Z8_ZF_INTENSITY_MAX) {
        payload[4] = intensity;
        payload[5] = (size >= Z8_ZF_SIZE_MIN && size <= Z8_ZF_SIZE_MAX)
                         ? size
                         : (uint8_t)Z8_ZF_SIZE_DEFAULT;
    }

    uint8_t *dst = (uint8_t *)(uintptr_t)cur_ptr;
    for (uint32_t i = 0u; i < Z8_MN_FILM_GRAIN_BYTES; ++i) {
        dst[i] = payload[i];
    }

    uint64_t next_ptr = cur_ptr + (uint64_t)Z8_MN_FILM_GRAIN_BYTES;
    memcpy((uint8_t *)writer_ctx + Z8_MN_WRITER_CUR_OFF, &next_ptr, sizeof(next_ptr));
}

Z8_NP_COLD_SECT
static void z8_np_write_mn_film_grain(uint8_t *ifd_entry, const void *meta_src, void *writer_ctx)
{
    (void)meta_src;
    uint8_t intensity = 0u;
    uint8_t size = 0u;
    if (!filmsim_runtime_query_grain_exif(&intensity, &size)) {
        intensity = 0u;
        size = 0u;
    }
    z8_mn_write_film_grain_entry(ifd_entry, writer_ctx, intensity, size);
}

static const Z8TiffTagDesc k_z8_mn_film_grain_desc = {
    Z8_MN_TAG_FILM_GRAIN,
    Z8_MN_TYPE_UNDEFINED,
    Z8_MN_FILM_GRAIN_BYTES,
    0u,
    0u,
    z8_np_write_mn_film_grain
};

Z8_NP_COLD_SECT
uint32_t z8_mn_inject_film_grain_tag(void *emitter, const void *writer_ctx,
                                     uint32_t active_cnt, uint64_t expected_desc_table,
                                     int grain_on, const void *desc_ptr)
{
    if (!grain_on || !emitter || !writer_ctx || !desc_ptr) {
        return active_cnt;
    }
    if (active_cnt == 0u || active_cnt >= Z8_MN_EMITTER_MAX_TAGS) {
        return active_cnt;
    }
    uint32_t ifd_kind = 0u;
    uint64_t desc_table = 0u;
    uint16_t stored_cnt = 0u;
    memcpy(&ifd_kind, (const uint8_t *)writer_ctx + Z8_MN_WRITER_KIND_OFF, sizeof(ifd_kind));
    memcpy(&desc_table, (const uint8_t *)emitter + Z8_MN_EMITTER_DESC_OFF, sizeof(desc_table));
    memcpy(&stored_cnt, (const uint8_t *)emitter + Z8_MN_EMITTER_CNT_OFF, sizeof(stored_cnt));
    if (ifd_kind != Z8_MN_IFD_KIND_MAKERNOTE ||
        desc_table != expected_desc_table ||
        (uint32_t)stored_cnt != active_cnt) {
        return active_cnt;
    }

    uint8_t *active_base = (uint8_t *)emitter + Z8_MN_EMITTER_ACTIVE_OFF;
    uint32_t insert_pos = active_cnt;
    for (uint32_t i = 0u; i < active_cnt; ++i) {
        uintptr_t entry_va = 0u;
        memcpy(&entry_va, active_base + (size_t)i * sizeof(uintptr_t), sizeof(entry_va));
        if (!entry_va) {
            return active_cnt;
        }
        uint16_t tag = 0u;
        memcpy(&tag, (const void *)entry_va, sizeof(tag));
        if (tag == Z8_MN_TAG_FILM_GRAIN) {
            return active_cnt;
        }
        if (insert_pos == active_cnt && tag > Z8_MN_TAG_FILM_GRAIN) {
            insert_pos = i;
        }
    }

    for (uint32_t j = active_cnt; j > insert_pos; --j) {
        uintptr_t prev_va = 0u;
        memcpy(&prev_va, active_base + (size_t)(j - 1u) * sizeof(uintptr_t), sizeof(prev_va));
        memcpy(active_base + (size_t)j * sizeof(uintptr_t), &prev_va, sizeof(prev_va));
    }
    uintptr_t new_va = (uintptr_t)desc_ptr;
    memcpy(active_base + (size_t)insert_pos * sizeof(uintptr_t), &new_va, sizeof(new_va));

    uint16_t next_cnt = (uint16_t)(active_cnt + 1u);
    memcpy((uint8_t *)emitter + Z8_MN_EMITTER_CNT_OFF, &next_cnt, sizeof(next_cnt));
    return (uint32_t)next_cnt;
}

Z8_NP_COLD_SECT
uint32_t z8_np_hook_mn_inject(void *emitter, const void *meta_src,
                              void *writer_ctx, uint32_t active_cnt)
{
    if (!emitter || !writer_ctx || active_cnt == 0u || active_cnt >= Z8_MN_EMITTER_MAX_TAGS) {
        return active_cnt;
    }
    uint32_t ifd_kind = 0u;
    uint64_t desc_table = 0u;
    memcpy(&ifd_kind, (const uint8_t *)writer_ctx + Z8_MN_WRITER_KIND_OFF, sizeof(ifd_kind));
    memcpy(&desc_table, (const uint8_t *)emitter + Z8_MN_EMITTER_DESC_OFF, sizeof(desc_table));
    if (ifd_kind != Z8_MN_IFD_KIND_MAKERNOTE || desc_table != Z8_MN_DESC_TABLE_VA) {
        return active_cnt;
    }
    if (z8_hs_rate_meta_engaged((uint64_t)(uintptr_t)meta_src)) {
        return active_cnt;
    }
    if (!filmsim_runtime_query_grain_exif(0, 0)) {
        return active_cnt;
    }
    return z8_mn_inject_film_grain_tag(emitter, writer_ctx, active_cnt,
                                       Z8_MN_DESC_TABLE_VA, 1, &k_z8_mn_film_grain_desc);
}
