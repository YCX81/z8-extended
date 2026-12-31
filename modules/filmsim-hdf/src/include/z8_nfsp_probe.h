/* SPDX-License-Identifier: GPL-3.0-only
 * Diagnostic probe for NFSP burst slot/wait/fence failures.
 *
 * Fixed uncached DRAM (boot-cleared 64 KiB tail):
 *   0x0A1171FF00..0x0A1171FFFF : Z8NfspProbeHdr (256 B, 'NPRB')
 *   0x0A1171D400..0x0A1171D7FF : Z8NfspProbeRec ring[64] (1,024 B)
 *
 * Hardware safety: plain aligned 32/16-bit loads/stores only; zero LL/SC,
 * zero CAS, zero fetch_add on uncached DRAM.
 */
#ifndef Z8_NFSP_PROBE_H
#define Z8_NFSP_PROBE_H

#include <stddef.h>
#include <stdint.h>
#include "z8_af_photo_layout.h"
#include "z8_native_filmsim_photo.h"

/* Release builds compile out all USB/HIL probe writes. Override with
 * -DZ8_USB_DEBUG_ENABLE=1 when capturing NFSP traces over USB. */
#ifndef Z8_USB_DEBUG_ENABLE
#define Z8_USB_DEBUG_ENABLE 0
#endif

#define Z8_NFSP_PROBE_MAGIC     UINT32_C(0x4252504E) /* 'NPRB' */
#define Z8_NFSP_PROBE_VERSION   1u
#define Z8_NFSP_PROBE_BYTES     256u
#define Z8_NFSP_RING_ENTRIES    64u
#define Z8_NFSP_RING_BYTES      1024u

enum z8_np_probe_event {
    Z8_NP_EV_NONE = 0,
    Z8_NP_EV_RESIZE_CLAIM = 1,
    Z8_NP_EV_RESIZE_BYPASS = 2,
    Z8_NP_EV_RESIZE_WAIT_START = 3,
    Z8_NP_EV_RESIZE_WAIT_END = 4,
    Z8_NP_EV_WAIT_DONE = 5,
    Z8_NP_EV_WAIT_FAIL = 6,
    Z8_NP_EV_THUMB = 7,
    Z8_NP_EV_ENGINE_SWAP = 8,
    Z8_NP_EV_ENGINE_WAIT_START = 9,
    Z8_NP_EV_ENGINE_WAIT_END = 10,
    Z8_NP_EV_ENGINE_FAIL = 11,
    Z8_NP_EV_CLEANUP_WAIT = 12,
    Z8_NP_EV_PREPARE_OK = 13,
    Z8_NP_EV_WORKER_DONE = 14,
    Z8_NP_EV_BYPASS = 15,
    Z8_NP_EV_ALLOC_FAIL = 16
};

enum z8_np_probe_wait_break {
    Z8_NP_BRK_UNKNOWN = 0,
    Z8_NP_BRK_TIMEOUT = 1,
    Z8_NP_BRK_ANY_TRIED = 2,
    Z8_NP_BRK_NO_WAITABLE = 3,
    Z8_NP_BRK_CFG_FAIL = 4,
    Z8_NP_BRK_NO_WAIT_CFG = 5
};

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t bytes;
    uint32_t seq;
    uint32_t ring_ptr_lo;
    uint32_t ring_ptr_hi;
    uint32_t ring_entries;
    uint32_t ring_head;
    uint32_t ctx_ptr_lo;
    uint32_t ctx_ptr_hi;
    uint32_t begin_calls;
    uint32_t begin_waits;
    uint32_t begin_timeouts;
    uint32_t begin_any_tried;
    uint32_t begin_no_waitable;
    uint32_t begin_cfg_fail;
    uint32_t begin_no_slot;
    uint32_t begin_last_wait_us;
    uint32_t begin_max_wait_us;
    uint32_t begin_total_wait_us;
    uint32_t resize_calls;
    uint32_t resize_claimed;
    uint32_t resize_bypassed;
    uint32_t wait_done_events;
    uint32_t wait_fail_events;
    uint32_t engine_waits;
    uint32_t engine_timeouts;
    uint32_t engine_swaps;
    uint32_t engine_fails;
    uint32_t cleanup_waits;
    uint32_t cleanup_timeouts;
    uint32_t bypass_total;
    uint32_t bypass_identity;
    uint32_t bypass_fence;
    uint32_t bypass_cancelled;
    uint32_t bypass_timeout;
    uint32_t bypass_pool;
    uint32_t bypass_other;
    uint32_t prepare_ok;
    uint32_t worker_done;
    uint32_t slot_state[Z8_NFSP_SLOT_COUNT];
    uint32_t slot_shot[Z8_NFSP_SLOT_COUNT];
    uint32_t slot_counts[Z8_NFSP_SLOT_COUNT];
} Z8NfspProbeHdr;

typedef struct {
    uint32_t t_us;
    uint16_t event;
    uint8_t slot;
    uint8_t phase;
    uint8_t reason;
    uint8_t cpu;
    uint16_t arg;
    uint16_t shot_seq;
    uint16_t extra;
} Z8NfspProbeRec;

_Static_assert(sizeof(Z8NfspProbeHdr) == Z8_NFSP_PROBE_BYTES, "NFSP probe header must be 256 B");
_Static_assert(sizeof(Z8NfspProbeRec) == 16u, "NFSP probe record must be 16 B");
_Static_assert(Z8_NFSP_RING_BYTES == Z8_NFSP_RING_ENTRIES * sizeof(Z8NfspProbeRec),
               "NFSP probe ring size mismatch");
_Static_assert(Z8_NF_NFSP_PROBE_VA + Z8_NFSP_PROBE_BYTES <= Z8_NF_BHAF_STATE_VA,
               "NFSP probe header overlaps BHAF");
_Static_assert(Z8_NF_NFSP_RING_VA + Z8_NFSP_RING_BYTES <= UINT64_C(0x0A1171D800),
               "NFSP probe ring overlaps CVT1");

#if Z8_USB_DEBUG_ENABLE
#if defined(FILMSIM_HOST_TEST) || defined(V71R7_HOST_TEST)
__attribute__((weak)) Z8NfspProbeHdr g_z8_nfsp_probe_host;
__attribute__((weak)) Z8NfspProbeRec g_z8_nfsp_probe_ring_host[Z8_NFSP_RING_ENTRIES];
static inline volatile Z8NfspProbeHdr *z8_np_probe_hdr(void) { return &g_z8_nfsp_probe_host; }
static inline volatile Z8NfspProbeRec *z8_np_probe_ring(void) { return g_z8_nfsp_probe_ring_host; }
#else
static inline volatile Z8NfspProbeHdr *z8_np_probe_hdr(void)
{
    return (volatile Z8NfspProbeHdr *)(uintptr_t)Z8_NF_NFSP_PROBE_VA;
}
static inline volatile Z8NfspProbeRec *z8_np_probe_ring(void)
{
    return (volatile Z8NfspProbeRec *)(uintptr_t)Z8_NF_NFSP_RING_VA;
}
#endif

static inline uint32_t z8_np_probe_cpu(void)
{
#if defined(__aarch64__)
    uint64_t mpidr;
    __asm__ volatile("mrs %0, mpidr_el1" : "=r"(mpidr));
    return (uint32_t)(mpidr & 0xffu);
#else
    return 0u;
#endif
}

static inline volatile Z8NfspProbeHdr *z8_np_probe_touch(void)
{
    volatile Z8NfspProbeHdr *h = z8_np_probe_hdr();
    if (__atomic_load_n(&h->magic, __ATOMIC_RELAXED) != Z8_NFSP_PROBE_MAGIC) {
        uintptr_t ring = (uintptr_t)z8_np_probe_ring();
        __atomic_store_n(&h->version, Z8_NFSP_PROBE_VERSION, __ATOMIC_RELAXED);
        __atomic_store_n(&h->bytes, Z8_NFSP_PROBE_BYTES, __ATOMIC_RELAXED);
        __atomic_store_n(&h->ring_ptr_lo, (uint32_t)ring, __ATOMIC_RELAXED);
        __atomic_store_n(&h->ring_ptr_hi, (uint32_t)((uint64_t)ring >> 32), __ATOMIC_RELAXED);
        __atomic_store_n(&h->ring_entries, Z8_NFSP_RING_ENTRIES, __ATOMIC_RELAXED);
        __atomic_store_n(&h->magic, Z8_NFSP_PROBE_MAGIC, __ATOMIC_RELEASE);
    }
    return h;
}

static inline void z8_np_probe_inc(volatile uint32_t *field)
{
    (void)z8_np_probe_touch();
    __atomic_store_n(field, __atomic_load_n(field, __ATOMIC_RELAXED) + 1u, __ATOMIC_RELAXED);
}

static inline void z8_np_probe_set(volatile uint32_t *field, uint32_t v)
{
    (void)z8_np_probe_touch();
    __atomic_store_n(field, v, __ATOMIC_RELAXED);
}

static inline void z8_np_probe_max(volatile uint32_t *field, uint32_t v)
{
    (void)z8_np_probe_touch();
    if (v > __atomic_load_n(field, __ATOMIC_RELAXED)) {
        __atomic_store_n(field, v, __ATOMIC_RELAXED);
    }
}

static inline void z8_np_probe_event(uint16_t ev, uint8_t slot, uint8_t phase,
                                     uint8_t reason, uint16_t arg,
                                     uint16_t shot_seq, uint16_t extra,
                                     uint32_t t_us)
{
    volatile Z8NfspProbeHdr *h = z8_np_probe_touch();
    uint32_t seq = __atomic_load_n(&h->seq, __ATOMIC_RELAXED) + 1u;
    __atomic_store_n(&h->seq, seq, __ATOMIC_RELEASE);
    uint32_t head = __atomic_load_n(&h->ring_head, __ATOMIC_RELAXED);
    volatile Z8NfspProbeRec *r = &z8_np_probe_ring()[head % Z8_NFSP_RING_ENTRIES];
    __atomic_store_n(&r->t_us, t_us, __ATOMIC_RELAXED);
    __atomic_store_n(&r->event, ev, __ATOMIC_RELAXED);
    r->slot = slot;
    r->phase = phase;
    r->reason = reason;
    r->cpu = (uint8_t)z8_np_probe_cpu();
    __atomic_store_n(&r->arg, arg, __ATOMIC_RELAXED);
    __atomic_store_n(&r->shot_seq, shot_seq, __ATOMIC_RELAXED);
    __atomic_store_n(&r->extra, extra, __ATOMIC_RELAXED);
    __atomic_store_n(&h->ring_head, head + 1u, __ATOMIC_RELEASE);
}

static inline void z8_np_probe_attach_ctx(const void *ctx)
{
    volatile Z8NfspProbeHdr *h = z8_np_probe_touch();
    uintptr_t v = (uintptr_t)ctx;
    __atomic_store_n(&h->ctx_ptr_lo, (uint32_t)v, __ATOMIC_RELAXED);
    __atomic_store_n(&h->ctx_ptr_hi, (uint32_t)((uint64_t)v >> 32), __ATOMIC_RELAXED);
}

static inline void z8_np_probe_slot(unsigned idx,
                                    const struct z8_native_filmsim_photo *p)
{
    if (idx >= Z8_NFSP_SLOT_COUNT || !p) {
        return;
    }
    volatile Z8NfspProbeHdr *h = z8_np_probe_touch();
    uint32_t phase = __atomic_load_n(&p->phase, __ATOMIC_RELAXED);
    uint32_t reason = __atomic_load_n(&p->reason, __ATOMIC_RELAXED);
    uint32_t ws = __atomic_load_n(&p->wait_seen, __ATOMIC_RELAXED);
    uint32_t wf = __atomic_load_n(&p->wait_failed, __ATOMIC_RELAXED);
    uint32_t ts = __atomic_load_n(&p->thumbnail_seen, __ATOMIC_RELAXED);
    uint32_t tr = __atomic_load_n(&p->thumbnail_result, __ATOMIC_RELAXED);
    uint32_t flags = 0u;
    if (ws == Z8_NFSP_WAIT_ALL) flags |= 1u << 0;
    if (ws && ws != Z8_NFSP_WAIT_ALL) flags |= 1u << 11;
    if (wf) flags |= 1u << 1;
    if (ts) flags |= 1u << 2;
    if (tr) flags |= 1u << 3;
    if (__atomic_load_n(&p->cancel, __ATOMIC_RELAXED)) flags |= 1u << 4;
    if (p->retire) flags |= 1u << 5;
    if (p->block_count) flags |= 1u << 6;
    if (p->cleanup_active) flags |= 1u << 7;
    if (__atomic_load_n(&p->active_engines, __ATOMIC_RELAXED)) flags |= 1u << 8;
    if (p->committed) flags |= 1u << 9;
    if (p->poisoned) flags |= 1u << 10;
    __atomic_store_n(&h->slot_state[idx],
                     (phase & 0xffu) | ((reason & 0xffu) << 8) | (flags << 16),
                     __ATOMIC_RELAXED);
    __atomic_store_n(&h->slot_shot[idx],
                     __atomic_load_n(&p->shot_seq, __ATOMIC_RELAXED),
                     __ATOMIC_RELAXED);
    uint32_t byp = __atomic_load_n(&p->photos_bypassed, __ATOMIC_RELAXED);
    uint32_t comp = __atomic_load_n(&p->photos_completed, __ATOMIC_RELAXED);
    uint32_t fail = __atomic_load_n(&p->photos_failed, __ATOMIC_RELAXED);
    __atomic_store_n(&h->slot_counts[idx],
                     (byp & 0x3ffu) | ((comp & 0x7ffu) << 10) | ((fail & 0x7ffu) << 21),
                     __ATOMIC_RELAXED);
}

static inline uint32_t z8_np_probe_now_us(const struct z8_native_filmsim_photo *p)
{
    return (p && p->ops.time_us) ? (uint32_t)p->ops.time_us(p->ops.context) : 0u;
}

static inline void z8_np_probe_bypass(const struct z8_native_filmsim_photo *p,
                                      uint32_t why, uint32_t t_us)
{
    volatile Z8NfspProbeHdr *h = z8_np_probe_touch();
    z8_np_probe_inc(&h->bypass_total);
    if (why == Z8_NFSP_IDENTITY) {
        z8_np_probe_inc(&h->bypass_identity);
    } else if (why == Z8_NFSP_FENCE) {
        z8_np_probe_inc(&h->bypass_fence);
    } else if (why == Z8_NFSP_CANCELLED) {
        z8_np_probe_inc(&h->bypass_cancelled);
    } else if (why == Z8_NFSP_TIMEOUT) {
        z8_np_probe_inc(&h->bypass_timeout);
    } else if (why == Z8_NFSP_POOL) {
        z8_np_probe_inc(&h->bypass_pool);
    } else {
        z8_np_probe_inc(&h->bypass_other);
    }
    uint32_t ph = p ? __atomic_load_n(&p->phase, __ATOMIC_RELAXED) : 0u;
    uint32_t seq = p ? __atomic_load_n(&p->shot_seq, __ATOMIC_RELAXED) : 0u;
    z8_np_probe_event(Z8_NP_EV_BYPASS, 0xffu, (uint8_t)ph, (uint8_t)why,
                      (uint16_t)(why >> 8), (uint16_t)seq, 0u, t_us);
}
#else
static inline volatile Z8NfspProbeHdr *z8_np_probe_touch(void)
{
    return (volatile Z8NfspProbeHdr *)(uintptr_t)Z8_NF_NFSP_PROBE_VA;
}

static inline void z8_np_probe_inc(volatile uint32_t *field)
{
    (void)field;
}

static inline void z8_np_probe_set(volatile uint32_t *field, uint32_t v)
{
    (void)field;
    (void)v;
}

static inline void z8_np_probe_max(volatile uint32_t *field, uint32_t v)
{
    (void)field;
    (void)v;
}

static inline void z8_np_probe_event(uint16_t ev, uint8_t slot, uint8_t phase,
                                     uint8_t reason, uint16_t arg,
                                     uint16_t shot_seq, uint16_t extra,
                                     uint32_t t_us)
{
    (void)ev;
    (void)slot;
    (void)phase;
    (void)reason;
    (void)arg;
    (void)shot_seq;
    (void)extra;
    (void)t_us;
}

static inline void z8_np_probe_attach_ctx(const void *ctx)
{
    (void)ctx;
}

static inline void z8_np_probe_slot(unsigned idx,
                                    const struct z8_native_filmsim_photo *p)
{
    (void)idx;
    (void)p;
}

static inline uint32_t z8_np_probe_now_us(const struct z8_native_filmsim_photo *p)
{
    (void)p;
    return 0u;
}

static inline void z8_np_probe_bypass(const struct z8_native_filmsim_photo *p,
                                      uint32_t why, uint32_t t_us)
{
    (void)p;
    (void)why;
    (void)t_us;
}
#endif

#endif /* Z8_NFSP_PROBE_H */
