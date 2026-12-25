/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Host C11 ASan + UBSan unit tests for the pure logic of modules/hs-rate
 * (z8_hs_rate.c): no stock address is read here, the inputs are passed in.
 *   1. state block: init, validity, size and field offsets
 *   2. the gate of the C40 and the C140 rate override
 *   3. the post-release count by the set frame rate
 *   4. the saturating counter
 */
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "z8_hs_rate_abi.h"

/* The stock inputs of a C30 burst: photo mode, release dial on C30,
 * high-speed frame capture on C30, DS 0x218c clear. */
static Z8HsRateInputs c30_inputs(void)
{
    Z8HsRateInputs in = {1u, 3u, 3u, 0u};
    return in;
}

/* The same for C120. */
static Z8HsRateInputs c120_inputs(void)
{
    Z8HsRateInputs in = {1u, 4u, 4u, 0u};
    return in;
}

static void test_state_init_valid_and_layout(void)
{
    Z8HsRateState st;
    size_t i;

    memset(&st, 0xFF, sizeof(st));
    z8_hs_rate_state_init(&st);
    assert(z8_hs_rate_state_valid(&st));
    assert(st.c40_on == 0u && st.c140_on == 0u);          /* stock 30 and 120 until the user opts in */
    assert(st.c40_num == 40000u && st.c140_num == 140000u);
    for (i = 0x18u; i < sizeof(st); i++)
        assert(((const unsigned char *)&st)[i] == 0u);    /* reserved words and counters start at zero */

    /* The layout is an ABI: the USB probe reads these offsets on the camera. */
    assert(sizeof(Z8HsRateState) == 128u);
    assert(z8_hs_rate_state_bytes() == 128u);
    assert(offsetof(Z8HsRateState, magic) == 0x00);
    assert(offsetof(Z8HsRateState, version) == 0x04);
    assert(offsetof(Z8HsRateState, c40_on) == 0x08);
    assert(offsetof(Z8HsRateState, c40_num) == 0x0C);
    assert(offsetof(Z8HsRateState, c140_on) == 0x10);
    assert(offsetof(Z8HsRateState, c140_num) == 0x14);
    assert(offsetof(Z8HsRateState, c40_queries) == 0x40);
    assert(offsetof(Z8HsRateState, c40_overrides) == 0x44);
    assert(offsetof(Z8HsRateState, c40_gate_misses) == 0x48);
    assert(offsetof(Z8HsRateState, c140_queries) == 0x4C);
    assert(offsetof(Z8HsRateState, c140_overrides) == 0x50);
    assert(offsetof(Z8HsRateState, c140_gate_misses) == 0x54);
    assert(offsetof(Z8HsRateState, post_redirects) == 0x58);
    assert(offsetof(Z8HsRateState, pre_redirects) == 0x5C);
    assert(offsetof(Z8HsRateState, last_override_tick) == 0x60);
}

static void test_state_valid_rejects_damage(void)
{
    Z8HsRateState st;
    Z8HsRateInputs in = c30_inputs();

    assert(!z8_hs_rate_state_valid(NULL));

    z8_hs_rate_state_init(&st);
    st.magic ^= 0xFFFFFFFFu;
    assert(!z8_hs_rate_state_valid(&st));

    z8_hs_rate_state_init(&st);
    st.version = 2u;
    assert(!z8_hs_rate_state_valid(&st));
    st.version = 0u;
    assert(!z8_hs_rate_state_valid(&st));

    /* A damaged block never engages the override, whatever its enable words say. */
    z8_hs_rate_state_init(&st);
    st.c40_on = 1u;
    st.c140_on = 1u;
    st.magic = 0u;
    assert(z8_hs_rate_num(&st, &in, 0) == 0u);
    assert(z8_hs_rate_num(&st, &in, 1) == 0u);
    assert(z8_hs_rate_post_count(&st, &in, 0, 0u) == 0u);
}

static void test_gate_c40(void)
{
    Z8HsRateState st;
    Z8HsRateInputs in = c30_inputs();
    static const uint32_t nums[] = {29999u, 30000u, 44000u, 44001u};
    static const uint32_t want[] = {0u, 30000u, 44000u, 0u};
    size_t i;

    z8_hs_rate_state_init(&st);
    assert(z8_hs_rate_num(&st, &in, 0) == 0u);            /* off by default */
    st.c40_on = 1u;
    assert(z8_hs_rate_num(&st, &in, 0) == 40000u);

    /* Each stock input alone closes the gate. */
    in.photo = 0u;
    assert(z8_hs_rate_num(&st, &in, 0) == 0u);
    in.photo = 2u;
    assert(z8_hs_rate_num(&st, &in, 0) == 0u);
    in = c30_inputs();
    in.rel_mode = 4u;
    assert(z8_hs_rate_num(&st, &in, 0) == 0u);
    in.rel_mode = 0u;
    assert(z8_hs_rate_num(&st, &in, 0) == 0u);
    in = c30_inputs();
    in.hsfc_mode = 4u;
    assert(z8_hs_rate_num(&st, &in, 0) == 0u);
    in.hsfc_mode = 0u;
    assert(z8_hs_rate_num(&st, &in, 0) == 0u);
    in = c30_inputs();
    in.ds_218c = 1u;
    assert(z8_hs_rate_num(&st, &in, 0) == 0u);
    in = c30_inputs();
    assert(z8_hs_rate_num(&st, &in, 0) == 40000u);

    /* The dial and the capture mode must name the same speed. */
    in.hsfc_mode = 4u;
    assert(z8_hs_rate_num(&st, &in, 0) == 0u);
    in = c120_inputs();
    in.hsfc_mode = 3u;
    assert(z8_hs_rate_num(&st, &in, 0) == 0u);

    /* The enable word must be exactly 1. */
    in = c30_inputs();
    st.c40_on = 0u;
    assert(z8_hs_rate_num(&st, &in, 0) == 0u);
    st.c40_on = 2u;
    assert(z8_hs_rate_num(&st, &in, 0) == 0u);
    st.c40_on = 0xFFFFFFFFu;
    assert(z8_hs_rate_num(&st, &in, 0) == 0u);
    st.c40_on = 1u;

    /* The numerator stays inside its guard. */
    for (i = 0u; i < sizeof(nums) / sizeof(nums[0]); i++) {
        st.c40_num = nums[i];
        assert(z8_hs_rate_num(&st, &in, 0) == want[i]);
    }
    st.c40_num = 0u;
    assert(z8_hs_rate_num(&st, &in, 0) == 0u);
    st.c40_num = 40000u;

    /* A C140 query does not pass with the dial on C30. */
    assert(z8_hs_rate_num(&st, &in, 1) == 0u);

    assert(z8_hs_rate_num(NULL, &in, 0) == 0u);
    assert(z8_hs_rate_num(&st, NULL, 0) == 0u);
}

static void test_gate_c140(void)
{
    Z8HsRateState st;
    Z8HsRateInputs in = c120_inputs();
    static const uint32_t nums[] = {119999u, 120000u, 146000u, 146001u};
    static const uint32_t want[] = {0u, 120000u, 146000u, 0u};
    size_t i;

    z8_hs_rate_state_init(&st);
    assert(z8_hs_rate_num(&st, &in, 1) == 0u);            /* off by default */
    st.c140_on = 1u;
    assert(z8_hs_rate_num(&st, &in, 1) == 140000u);

    /* Each stock input alone closes the gate. */
    in.photo = 0u;
    assert(z8_hs_rate_num(&st, &in, 1) == 0u);
    in = c120_inputs();
    in.rel_mode = 3u;
    assert(z8_hs_rate_num(&st, &in, 1) == 0u);
    in = c120_inputs();
    in.hsfc_mode = 3u;
    assert(z8_hs_rate_num(&st, &in, 1) == 0u);
    in = c120_inputs();
    in.ds_218c = 1u;
    assert(z8_hs_rate_num(&st, &in, 1) == 0u);
    in = c120_inputs();
    assert(z8_hs_rate_num(&st, &in, 1) == 140000u);

    /* The enable word must be exactly 1. */
    st.c140_on = 0u;
    assert(z8_hs_rate_num(&st, &in, 1) == 0u);
    st.c140_on = 2u;
    assert(z8_hs_rate_num(&st, &in, 1) == 0u);
    st.c140_on = 1u;

    /* The numerator stays inside its guard. */
    for (i = 0u; i < sizeof(nums) / sizeof(nums[0]); i++) {
        st.c140_num = nums[i];
        assert(z8_hs_rate_num(&st, &in, 1) == want[i]);
    }
    st.c140_num = 140000u;

    /* A C40 query does not pass with the dial on C120, even with C40 on. */
    st.c40_on = 1u;
    assert(z8_hs_rate_num(&st, &in, 0) == 0u);
}

static void test_post_count(void)
{
    Z8HsRateState st;
    Z8HsRateInputs in = c30_inputs();
    uint32_t opt;

    z8_hs_rate_state_init(&st);
    st.c40_on = 1u;
    assert(z8_hs_rate_post_count(&st, &in, 0, 0u) == 40u);
    assert(z8_hs_rate_post_count(&st, &in, 0, 1u) == 80u);
    assert(z8_hs_rate_post_count(&st, &in, 0, 2u) == 120u);
    /* Max and anything else go to the stock function: 0 means "not mine". */
    assert(z8_hs_rate_post_count(&st, &in, 0, 3u) == 0u);
    assert(z8_hs_rate_post_count(&st, &in, 0, 4u) == 0u);
    assert(z8_hs_rate_post_count(&st, &in, 0, 0xFFFFFFFFu) == 0u);

    /* Not engaged: the stock count. */
    st.c40_on = 0u;
    for (opt = 0u; opt <= 3u; opt++)
        assert(z8_hs_rate_post_count(&st, &in, 0, opt) == 0u);
    st.c40_on = 1u;
    in.photo = 0u;
    for (opt = 0u; opt <= 3u; opt++)
        assert(z8_hs_rate_post_count(&st, &in, 0, opt) == 0u);

    in = c120_inputs();
    st.c140_on = 1u;
    assert(z8_hs_rate_post_count(&st, &in, 1, 0u) == 140u);
    assert(z8_hs_rate_post_count(&st, &in, 1, 1u) == 280u);
    assert(z8_hs_rate_post_count(&st, &in, 1, 2u) == 420u);
    assert(z8_hs_rate_post_count(&st, &in, 1, 3u) == 0u);

    /* The count follows the set frame rate, to the nearest whole frame. */
    in = c30_inputs();
    st.c40_num = 42500u;
    assert(z8_hs_rate_post_count(&st, &in, 0, 0u) == 43u);
    assert(z8_hs_rate_post_count(&st, &in, 0, 1u) == 86u);
    assert(z8_hs_rate_post_count(&st, &in, 0, 2u) == 129u);
}

static void test_bump_saturates(void)
{
    uint32_t c = 0u;

    assert(z8_hs_rate_bump(&c) == 1u && c == 1u);
    assert(z8_hs_rate_bump(&c) == 2u && c == 2u);
    c = 0xFFFFFFFEu;
    assert(z8_hs_rate_bump(&c) == 0xFFFFFFFFu);
    assert(z8_hs_rate_bump(&c) == 0xFFFFFFFFu && c == 0xFFFFFFFFu);
}

int main(void)
{
    test_state_init_valid_and_layout();
    printf("PASS: test_state_init_valid_and_layout\n");
    test_state_valid_rejects_damage();
    printf("PASS: test_state_valid_rejects_damage\n");
    test_gate_c40();
    printf("PASS: test_gate_c40\n");
    test_gate_c140();
    printf("PASS: test_gate_c140\n");
    test_post_count();
    printf("PASS: test_post_count\n");
    test_bump_saturates();
    printf("PASS: test_bump_saturates\n");
    printf("ALL HS-RATE HOST TESTS PASSED\n");
    return 0;
}
