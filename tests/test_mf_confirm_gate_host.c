/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "mf_confirm_abi.h"

static uint8_t unpack_trap_state(const mf_confirm_gate_t *g)
{
    return (uint8_t)(__atomic_load_n(&g->trap_packed, __ATOMIC_ACQUIRE) >> 32);
}

static void test_disabled_and_cpu_lens_passthrough(void)
{
    mf_confirm_gate_t g;
    memset(&g, 0, sizeof(g));
    g.qualify_state = 0x20u; /* Must stay untouched when disabled */

    /* Disabled: always returns orig_ret with zero mutation */
    assert(mf_confirm_admit_step(&g, 0u, 0u, 0u, 1u, 100u) == 0u);
    assert(g.qualify_state == 0x20u && g.gate_calls == 0u && g.gate_accept == 0u);
    assert(mf_confirm_thresh_should_allow(&g, 0u, 0u) == 0u);

    g.qualify_state = 0u;
    g.enabled = 1u;
    /* CPU lens (lens_type != 0) or AF mode (mf_mode != 0) must pass through */
    assert(mf_confirm_admit_step(&g, 1u, 0u, 2u, 1u, 110u) == 1u);
    assert(mf_confirm_admit_step(&g, 0u, 1u, 0u, 1u, 120u) == 0u);
    assert(mf_confirm_admit_step(&g, 0u, 0u, 1u, 1u, 130u) == 0u);
    assert(g.qualify_state == 0u && g.gate_accept == 0u);

    assert(mf_confirm_thresh_should_allow(&g, 2u, 0u) == 0u);
    assert(mf_confirm_thresh_should_allow(&g, 0u, 1u) == 0u);
    assert(mf_confirm_thresh_should_allow(&g, 0u, 0u) == 1u);
    assert(g.threshold_accept == 1u);
}

static void test_qualify_state_hysteresis_and_cpu_hotswap(void)
{
    mf_confirm_gate_t g;
    memset(&g, 0, sizeof(g));
    g.enabled = 1u;

    /* 1st candidate arms latch (0x20) and returns orig 0; 2nd returns 1 */
    assert(mf_confirm_admit_step(&g, 0u, 0u, 0u, 2u, 200u) == 0u);
    assert(g.qualify_state == 0x20u);
    assert(g.gate_accept == 0u);

    assert(mf_confirm_admit_step(&g, 0u, 0u, 0u, 2u, 216u) == 1u);
    assert(g.qualify_state == 0x20u);
    assert(g.gate_accept == 1u);

    /* Bridge 3 short publication gaps (orig_ret == 0), then unlatch on 4th gap */
    assert(mf_confirm_admit_step(&g, 0u, 0u, 1u, 0u, 232u) == 1u);
    assert((g.qualify_state & 0x20u) != 0u);
    assert(mf_confirm_admit_step(&g, 0u, 0u, 1u, 0u, 248u) == 1u);
    assert((g.qualify_state & 0x20u) != 0u);
    assert(mf_confirm_admit_step(&g, 0u, 0u, 1u, 0u, 264u) == 1u);
    assert((g.qualify_state & 0x20u) == 0u);
    assert(mf_confirm_admit_step(&g, 0u, 0u, 1u, 0u, 280u) == 0u);

    /* CPU lens hot-swap: non-zero orig_ret (2 or 3) while latched MUST NOT return 1! */
    assert(mf_confirm_admit_step(&g, 0u, 0u, 0u, 2u, 300u) == 0u);
    assert(mf_confirm_admit_step(&g, 0u, 0u, 0u, 2u, 316u) == 1u);
    assert(g.qualify_state == 0x20u);
    assert(mf_confirm_admit_step(&g, 2u, 0u, 2u, 1u, 332u) == 2u);
    assert(g.qualify_state == 0u);

    assert(mf_confirm_admit_step(&g, 0u, 0u, 0u, 2u, 350u) == 0u);
    assert(mf_confirm_admit_step(&g, 0u, 0u, 0u, 2u, 366u) == 1u);
    assert(mf_confirm_admit_step(&g, 3u, 0u, 3u, 1u, 382u) == 3u);
    assert(g.qualify_state == 0u);
}

static void test_trap_focus_export_debounce_rollover_and_shutdown_resume(void)
{
    mf_confirm_gate_t g;
    memset(&g, 0, sizeof(g));
    g.enabled = 1u;

    /* Confirmed immediately when dir_raw == IN_FOCUS (1) */
    mf_confirm_update_trap_state(&g, 0u, 1u, 1000u);
    assert(unpack_trap_state(&g) == MF_TRAP_CONFIRMED);

    /* Stale in_focus=1 with dir_raw=0/4 MUST go UNKNOWN, not CONFIRMED */
    mf_confirm_update_trap_state(&g, 1u, 0u, 1050u);
    assert(unpack_trap_state(&g) == MF_TRAP_UNKNOWN);
    mf_confirm_update_trap_state(&g, 1u, 4u, 1060u);
    assert(unpack_trap_state(&g) == MF_TRAP_UNKNOWN);

    /* Re-confirm, then brief defocus (< 150 ms) keeps CONFIRMED */
    mf_confirm_update_trap_state(&g, 1u, 1u, 1090u);
    assert(unpack_trap_state(&g) == MF_TRAP_CONFIRMED);
    mf_confirm_update_trap_state(&g, 0u, 2u, 1100u);
    assert(unpack_trap_state(&g) == MF_TRAP_CONFIRMED);
    mf_confirm_update_trap_state(&g, 0u, 2u, 1249u);
    assert(unpack_trap_state(&g) == MF_TRAP_CONFIRMED);

    /* Sustained defocus >= 150 ms transitions to DEFOCUSED */
    mf_confirm_update_trap_state(&g, 0u, 2u, 1250u);
    assert(unpack_trap_state(&g) == MF_TRAP_DEFOCUSED);

    /* Global apply + 32-bit now_ms wraparound in z8_mf_confirm_get_state() */
    uint8_t cfg[4] = { 1u, 1u, 0u, 1u };
    mf_confirm_apply(cfg);
    assert(mf_confirm_enabled_flag == 1u);
    assert(mf_confirm_get_cfg(MF_CFG_MASTER) == 1u);
    assert(mf_confirm_get_cfg(MF_CFG_GUIDE) == 1u);
    assert(mf_confirm_get_cfg(MF_CFG_SHARP) == 0u);
    assert(mf_confirm_get_cfg(MF_CFG_RING_DIR) == 1u);

    uint32_t age = 999u;
    assert(z8_mf_confirm_get_state(&age) == MF_TRAP_UNKNOWN);
    assert(age == 0u);

    mf_confirm_host_now_ms = 0xFFFFFFF0u;
    mf_confirm_update_trap_state(&mf_confirm_gate_state, 0u, 1u, 0xFFFFFFF0u);
    mf_confirm_host_now_ms = 0x00000030u; /* +64 ms across 32-bit wrap */
    assert(z8_mf_confirm_get_state(&age) == MF_TRAP_CONFIRMED);
    assert(age == 64u);

    /* Shutdown clears enabled_flag but preserves saved cfg; resume restores enabled_flag */
    mf_confirm_set_shutdown(1u);
    assert(mf_confirm_enabled_flag == 0u);
    assert(mf_confirm_get_cfg(MF_CFG_MASTER) == 1u);
    assert(z8_mf_confirm_get_state(&age) == MF_TRAP_UNKNOWN && age == 0u);

    mf_confirm_set_shutdown(0u);
    assert(mf_confirm_enabled_flag == 1u);

    uint8_t off[4] = { 0u, 0u, 0u, 0u };
    mf_confirm_apply(off);
    assert(mf_confirm_enabled_flag == 0u);
}

static void *tsan_writer_thread(void *arg)
{
    uint32_t tid = (uint32_t)(uintptr_t)arg;
    for (uint32_t i = 0u; i < 4000u; ++i) {
        if (tid == 0u) {
            uint8_t cfg[4] = { (uint8_t)(i & 1u), 1u, 1u, (uint8_t)((i >> 1) & 1u) };
            mf_confirm_apply(cfg);
            mf_confirm_set_shutdown((i & 15u) == 0u ? 1u : 0u);
        } else if (tid == 1u) {
            __atomic_store_n(&mf_confirm_host_now_ms, 1000u + i, __ATOMIC_RELEASE);
            (void)mf_confirm_admit_step(&mf_confirm_gate_state, (i & 7u) == 0u ? 2u : 0u,
                                        0u, 0u, (i % 4u), 1000u + i);
            mf_confirm_update_trap_state(&mf_confirm_gate_state, 0u, (i % 5u), 1000u + i);
        } else {
            /* Concurrent 2nd admit caller (models 0x40DAC6A4 racing with 0x40DAC0C8/0x40DAC0D0) */
            (void)mf_confirm_admit_step(&mf_confirm_gate_state, 0u,
                                        (i & 3u) == 0u ? 1u : 0u, 0u, (i % 4u), 1000u + i);
        }
    }
    return NULL;
}

static void *tsan_reader_thread(void *arg)
{
    (void)arg;
    for (uint32_t i = 0u; i < 6000u; ++i) {
        uint32_t age = 0u;
        uint8_t st = z8_mf_confirm_get_state(&age);
        assert(st <= MF_TRAP_CONFIRMED);
        if (st == MF_TRAP_UNKNOWN) {
            assert(age == 0u);
        }
    }
    return NULL;
}

static void test_tsan_concurrent_gate_and_export(void)
{
    pthread_t w0, w1, w2, r0, r1;
    assert(pthread_create(&w0, NULL, tsan_writer_thread, (void *)(uintptr_t)0u) == 0);
    assert(pthread_create(&w1, NULL, tsan_writer_thread, (void *)(uintptr_t)1u) == 0);
    assert(pthread_create(&w2, NULL, tsan_writer_thread, (void *)(uintptr_t)2u) == 0);
    assert(pthread_create(&r0, NULL, tsan_reader_thread, NULL) == 0);
    assert(pthread_create(&r1, NULL, tsan_reader_thread, NULL) == 0);
    pthread_join(w0, NULL);
    pthread_join(w1, NULL);
    pthread_join(w2, NULL);
    pthread_join(r0, NULL);
    pthread_join(r1, NULL);
    mf_confirm_set_shutdown(0u);
    uint8_t off[4] = { 0u, 0u, 0u, 0u };
    mf_confirm_apply(off);
}

int main(void)
{
    test_disabled_and_cpu_lens_passthrough();
    test_qualify_state_hysteresis_and_cpu_hotswap();
    test_trap_focus_export_debounce_rollover_and_shutdown_resume();
    test_tsan_concurrent_gate_and_export();
    printf("PASS: test_mf_confirm_gate_host\n");
    return 0;
}
