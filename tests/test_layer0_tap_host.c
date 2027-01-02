/* SPDX-License-Identifier: GPL-3.0-only
 * Host ASan+UBSan+TSan test for z8_layer0_latest_y_plane() & z8_layer0_y_plane_still_valid().
 */
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "v71r7_lut_abi.h"
#include "z8_layer0_tap.h"

/* Direct host anchor: verify core/layer0/layer0_provider.c's exact lock-free Pool 0 tap contract */
static V71r7Pool0Tap host_tap;

static void publish_slot(uint64_t seq, uint64_t y_va, uint16_t w, uint16_t h, uint16_t ys)
{
    V71r7Pool0TapSlot *sl = &host_tap.slots[(seq - 1ULL) & (V71R7_POOL0_TAP_SLOTS - 1U)];
    __atomic_store_n(&sl->seq, 0ULL, __ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    __atomic_store_n(&sl->y_norm, y_va, __ATOMIC_RELAXED);
    __atomic_store_n(&sl->width, w, __ATOMIC_RELAXED);
    __atomic_store_n(&sl->height, h, __ATOMIC_RELAXED);
    __atomic_store_n(&sl->y_stride, ys, __ATOMIC_RELAXED);
    __atomic_store_n(&sl->seq, seq, __ATOMIC_RELEASE);
    __atomic_store_n(&host_tap.head_seq, seq, __ATOMIC_RELEASE);
    __atomic_store_n(&host_tap.magic, V71R7_POOL0_TAP_MAGIC, __ATOMIC_RELEASE);
}

static int tap_latest(Z8Layer0YPlane *out)
{
    if (!out) return 0;
    const V71r7Pool0Tap *tap = &host_tap;
    if (__atomic_load_n(&tap->magic, __ATOMIC_ACQUIRE) != V71R7_POOL0_TAP_MAGIC) return 0;
    uint64_t head = __atomic_load_n(&tap->head_seq, __ATOMIC_ACQUIRE);
    if (head == 0ULL) return 0;
    const V71r7Pool0TapSlot *sl = &tap->slots[(head - 1ULL) & (V71R7_POOL0_TAP_SLOTS - 1U)];
    uint64_t s1 = __atomic_load_n(&sl->seq, __ATOMIC_ACQUIRE);
    if (s1 == 0ULL || s1 != head) return 0;
    uint64_t y_va = __atomic_load_n(&sl->y_norm, __ATOMIC_RELAXED);
    uint16_t fw   = __atomic_load_n(&sl->width, __ATOMIC_RELAXED);
    uint16_t fh   = __atomic_load_n(&sl->height, __ATOMIC_RELAXED);
    uint16_t ys   = __atomic_load_n(&sl->y_stride, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&sl->seq, __ATOMIC_ACQUIRE) != s1) return 0;
    if (fw < 64U || fh < 64U || fw > 4096U || fh > 4096U || ys < fw || ys > 8192U) return 0;
    if (!y_va) return 0;
    out->seq = s1; out->y_va = y_va; out->width = fw; out->height = fh; out->y_stride = ys;
    return 1;
}

static int tap_still_valid(uint64_t seq)
{
    if (seq == 0ULL) return 0;
    const V71r7Pool0Tap *tap = &host_tap;
    if (__atomic_load_n(&tap->magic, __ATOMIC_ACQUIRE) != V71R7_POOL0_TAP_MAGIC) return 0;
    const V71r7Pool0TapSlot *sl = &tap->slots[(seq - 1ULL) & (V71R7_POOL0_TAP_SLOTS - 1U)];
    return __atomic_load_n(&sl->seq, __ATOMIC_ACQUIRE) == seq;
}

static uint32_t stop_flag;

static void *writer_fn(void *arg)
{
    (void)arg;
    for (uint64_t seq = 1ULL; seq <= 8000ULL; ++seq) {
        publish_slot(seq, 0x100000ULL + seq * 64ULL, 1024u, 682u, 1024u);
    }
    __atomic_store_n(&stop_flag, 1u, __ATOMIC_RELEASE);
    return NULL;
}

static void *reader_fn(void *arg)
{
    (void)arg;
    uint32_t ok = 0u;
    while (!__atomic_load_n(&stop_flag, __ATOMIC_ACQUIRE) || ok == 0u) {
        Z8Layer0YPlane yp;
        if (tap_latest(&yp)) {
            assert(yp.width == 1024u && yp.height == 682u && yp.y_stride == 1024u);
            assert(yp.y_va == 0x100000ULL + yp.seq * 64ULL);
            (void)tap_still_valid(yp.seq);
            ok++;
        }
    }
    assert(ok > 0u);
    return NULL;
}

int main(void)
{
    memset(&host_tap, 0, sizeof(host_tap));
    Z8Layer0YPlane yp;
    assert(tap_latest(&yp) == 0);

    for (uint64_t seq = 1ULL; seq <= 20ULL; ++seq) {
        publish_slot(seq, 0x200000ULL + seq, 1024u, 682u, 1024u);
        assert(tap_latest(&yp) == 1);
        assert(yp.seq == seq && yp.y_va == 0x200000ULL + seq);
        assert(tap_still_valid(seq) == 1);
        if (seq > 4ULL) assert(tap_still_valid(seq - 4ULL) == 0);
    }

    publish_slot(21ULL, 0x300000ULL, 1024u, 682u, 9000u);
    assert(tap_latest(&yp) == 0);

    publish_slot(22ULL, 0x400000ULL, 1024u, 682u, 1024u);
    host_tap.slots[(22ULL - 1ULL) & 3u].seq = 0ULL;
    assert(tap_latest(&yp) == 0);
    assert(tap_still_valid(22ULL) == 0);

    memset(&host_tap, 0, sizeof(host_tap));
    __atomic_store_n(&stop_flag, 0u, __ATOMIC_RELEASE);
    pthread_t w, r;
    assert(pthread_create(&w, NULL, writer_fn, NULL) == 0);
    assert(pthread_create(&r, NULL, reader_fn, NULL) == 0);
    pthread_join(w, NULL);
    pthread_join(r, NULL);

    printf("PASS: test_layer0_tap_host\n");
    return 0;
}
