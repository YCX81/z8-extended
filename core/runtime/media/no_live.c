/* SPDX-License-Identifier: GPL-3.0-only */
/* A build without Live Photo still needs the shooting HUD and USB worker.
 * Reuse the UI dispatcher's lifetime and the original worker's CPU, priority
 * and stack. No capture engine, audio, writer or mux queue is created. */
#ifndef Z8_NO_LIVE_PHOTO
#error "Only compile this fallback when Live Photo is absent"
#endif
#include "overlay.inc"
#include "native_capture.h"
#include "ui_task.inc"

#ifdef Z8_PHOTO_PIPELINE
static void photo_resume_if_ready(UiState *u);
#endif

static void overlay_worker(void *arg)
{
    UiState *u = arg;
    for (;;) {
        int paused = atomic_load_explicit(&u->standby_pause, memory_order_acquire);
        if (!paused) {
            overlay_poll_services(u);
#ifdef Z8_PHOTO_PIPELINE
            photo_resume_if_ready(u);
            filmsim_runtime_ui_poll();
#endif
            ++u->poll_count;
            int sq = z8_nf_mod_enabled(Z8_NF_MOD_SQ);
            int ext_ovl = z8_mf_confirm_overlay_built() ? 1 : 0;
            if (sq || z8_nf_mod_enabled(Z8_NF_MOD_FACEPRIO) || ext_ovl) {
                if (sq) z8_sq_imenu_poll_redraw();
                indicator(u, 0u);
            } else if (u->display.attached || u->display_status != UINT32_MAX) {
                hide(u);
            }
        }
        FN(0x40187b00, int32_t (*)(uint32_t))(paused ? 20u : 5u);
    }
}

void live_runtime_boot(void)
{
#if defined(Z8_NO_SQ_VIDEO) && defined(Z8_NO_FACE_PRIORITY) && defined(Z8_NO_USB_DIAG) && !defined(Z8_PHOTO_PIPELINE)
    if (!z8_mf_confirm_overlay_built()) {
        return; /* No resident overlay or diagnostics consumer in this build. */
    }
#endif
    enum { STACK_BYTES = 65536 };
    UiState *u = ui();
    if (!u) return;
    void *raw = FN(0x40d2c408, void *(*)(uint32_t, uint32_t))(STACK_BYTES + 16u, 0);
    if (!raw) return;
    struct la_native_task task = {0};
    void *stack = (void *)(((uintptr_t)raw + 15u) & ~(uintptr_t)15u);
    if (!la_native_task_start(&task, overlay_worker, u, stack, STACK_BYTES, 31, 1, 1) && task.id < 1)
        FN(0x40d2c448, void (*)(void *))(raw);
}

#define WORD(address) ((volatile uint32_t *)(uintptr_t)(address))

void live_runtime_power_off_sync(void)
{
    __atomic_store_n(WORD(Z8_NF_STANDBY_QUIESCE_VA), 1u, __ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    UiState *u = ui();
    if (u) atomic_store(&u->standby_pause, 1u);
    for (unsigned i = 0; i < 400u; ++i) {
#ifdef Z8_PHOTO_PIPELINE
        if (filmsim_runtime_async_is_busy()) {
            FN(0x40187b00, int32_t (*)(uint32_t))(1u);
            continue;
        }
#endif
        if (!__atomic_load_n(WORD(Z8_NF_WLM_INFLIGHT_VA), __ATOMIC_ACQUIRE) &&
            !__atomic_load_n(WORD(Z8_NF_PB_IO_INFLIGHT_VA), __ATOMIC_ACQUIRE)) break;
        FN(0x40187b00, int32_t (*)(uint32_t))(1u);
    }
}

void live_runtime_standby_resume(void)
{
    UiState *u = ui();
    if (u) atomic_store(&u->standby_pause, 0u);
    filmsim_runtime_pool_resume();
    __atomic_fetch_add(WORD(Z8_NF_STANDBY_EPOCH_VA), 1u, __ATOMIC_RELAXED);
    __atomic_store_n(WORD(Z8_NF_STANDBY_QUIESCE_VA), 0u, __ATOMIC_RELEASE);
}

void *live_ui_engine_get(void) { return 0; }

int live_ipc_service_call(uint32_t op, const void *req, uint32_t size, void *out, uint32_t *bytes)
{
    (void)op; (void)req; (void)size; (void)out;
    if (bytes) *bytes = 0;
    return -3;
}

#if defined(Z8_AF_RUNTIME) || defined(Z8_PHOTO_PIPELINE)
#include "z8_p0_dcf_cap.h"
#define LIVE_EXT_SEC __attribute__((noinline,minsize))
#define LOAD(p) __atomic_load_n((p),__ATOMIC_ACQUIRE)
#define STORE(p,v) __atomic_store_n((p),(v),__ATOMIC_RELEASE)

static uint64_t now_us(void)
{
    uint64_t n, f;
    __asm__ volatile("isb; mrs %0,cntpct_el0; mrs %1,cntfrq_el0" : "=r"(n), "=r"(f) :: "memory");
    return f ? n / f * 1000000 + (n % f) * 1000000 / f : 0;
}

typedef UiState DcfState;
static inline DcfState *dcf_state(void) { return ui(); }
#include "dcf_observer.inc"
#ifdef Z8_PHOTO_PIPELINE
static void rt_copy(void *dest, const void *src, size_t size) { memcpy(dest, src, size); }
#include "dcf_tickets.inc"
#endif

uint32_t live_open_wrap(void *file)
{
    uint32_t result = FN(0x4085b320, uint32_t (*)(void *))(file);
    if (result == 0x04320080 && file) {
        UiState *u = ui();
        live_dcf_note_open(u, file);
#ifdef Z8_PHOTO_PIPELINE
        if (u) live_ticket_open(u, file);
#endif
        p0_dcf_cap_on_open(file);
    }
    return result;
}

#ifndef Z8_PHOTO_PIPELINE
uint32_t live_finalize_wrap(void *file, uint64_t size)
{
    if (file) {
        UiState *u = ui();
        if (u) STORE(&u->dcf_last_act_us, now_us());
        p0_dcf_cap_on_finalize(file, size);
    }
    return FN(0x4085b6d4, uint32_t (*)(void *, uint64_t))(file, size);
}

uint32_t live_event_wrap(uint32_t event, void *payload)
{
    uint32_t result = FN(0x406bd954, uint32_t (*)(uint32_t, void *))(event, payload);
    if (event == 0x04180002 && payload) {
        p0_dcf_cap_on_event(*(const uint32_t *)payload);
        UiState *u = ui();
        if (u) STORE(&u->dcf_last_act_us, now_us());
    }
    return result;
}

void live_closed_notify(uintptr_t descriptor)
{
    live_dcf_note_close(ui(), descriptor);
    p0_dcf_cap_on_close(descriptor);
}

#endif

#ifndef Z8_NO_FACE_PRIORITY
/* Single C0 IRQ producer. Publish only the timestamp, with the same seqlock
 * protocol as la_irq_signal. This path neither samples nor copies frames. */
void live_irq_notify(uint32_t event, uint64_t status)
{
    if (event != 0x41070030u || !(status & 1u)) return;
    UiState *u = ui();
    if (!u) return;
    uint64_t stamp = now_us();
    __atomic_add_fetch(&u->irq_seq, 1, __ATOMIC_ACQ_REL);
    STORE(&u->irq_timestamp, stamp);
    __atomic_add_fetch(&u->irq_seq, 1, __ATOMIC_RELEASE);
}

int z8_core_read_c0_submit(uint64_t *seq, uint64_t *ts)
{
    UiState *u = ui();
    if (!u || !seq || !ts) return 0;
    for (unsigned i = 0; i < 4u; ++i) {
        uint64_t gen = LOAD(&u->irq_seq);
        if (!gen || (gen & 1u)) continue;
        uint64_t stamp = LOAD(&u->irq_timestamp);
        if (stamp && gen == LOAD(&u->irq_seq)) {
            *ts = stamp;
            *seq = gen >> 1;
            return 1;
        }
    }
    return 0;
}
#endif
#endif

#ifdef Z8_PHOTO_PIPELINE
/* The service context remains at the existing, published UI offset. */
_Atomic(void *) *live_ui_filmsim_context_slot(void)
{
    UiState *u = ui();
    return u ? &u->filmsim_context : NULL;
}

uint32_t live_ticket_generation_now(void)
{
    UiState *u = ui();
    return u ? LOAD(&u->ticket_generation) : 0;
}

uint32_t live_card_epoch_now(void)
{
    UiState *u = ui();
    return u ? LOAD(&u->card_epoch) : 0;
}

uint32_t live_status(void) { return 0; }
int live_runtime_post_roll_active(void) { return 0; }

/* No Wave5 instance or capture engine exists here. Gate photo processing
 * until the stock layout, playback view and LiveView have all recovered. */
static void photo_hold(int playback)
{
    UiState *u = ui();
    if (!u) return;
    uint64_t start = now_us();
    for (;;) {
        uint32_t idle = 0;
        if (__atomic_compare_exchange_n(&u->handoff_lock, &idle, 1, 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) break;
        if (now_us() - start >= 6000000u) return;
        FN(0x40187b00, int32_t (*)(uint32_t))(2u);
    }
    if (playback) filmsim_runtime_playback_enter();
    else (void)filmsim_runtime_pool_suspend();
    STORE(&u->hold_ms, (uint32_t)(now_us() / 1000u));
    STORE(&u->hold_active, 1u);
    STORE(&u->handoff_lock, 0u);
}

void live_handoff_if_pool(uint32_t tag) { (void)tag; photo_hold(0); }
void live_handoff_photo_pb(uint32_t tag) { (void)tag; photo_hold(1); }
void live_w5_bringup_notify(uint32_t client)
{
    if (client != 4u) photo_hold(client == 0xf9u);
}

static void photo_resume_if_ready(UiState *u)
{
    if (!LOAD(&u->hold_active)) return;
    uint32_t idle = 0;
    if (!__atomic_compare_exchange_n(&u->handoff_lock, &idle, 1, 0,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) return;
    uintptr_t view = *(volatile uintptr_t *)(uintptr_t)UINT64_C(0xa032280c8);
    int playback = !(view & 7u) && view >= UINT64_C(0xa00000000) &&
                   view <= UINT64_C(0xa40000000) - 0x110u &&
                   *WORD(view + 0x54u) == 2u;
    uint32_t now = (uint32_t)(now_us() / 1000u);
    if (playback || *WORD(UINT64_C(0xa03bd062c)) || *WORD(UINT64_C(0xa03f31a68)) ||
        *(volatile uint8_t *)(uintptr_t)UINT64_C(0xa03f31a6c) ||
        *(volatile uint64_t *)(uintptr_t)UINT64_C(0xa02d3d980)) {
        STORE(&u->hold_ms, now);
    } else if (*WORD(UINT64_C(0xa03b71788)) && now - LOAD(&u->hold_ms) > 50u &&
               !atomic_load(&u->standby_pause)) {
        filmsim_runtime_playback_exit();
        filmsim_runtime_pool_resume();
        STORE(&u->hold_active, 0u);
    }
    STORE(&u->handoff_lock, 0u);
}
#endif
