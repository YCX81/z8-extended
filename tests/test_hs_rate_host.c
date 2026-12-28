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

#include "z8_features.h"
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

static void test_shutter_floor_and_clamp(void)
{
    Z8HsRateState st;

    /* Stock C120: 1/125 s (0xA8) on all three b2 EV step grids. */
    assert(z8_hs_rate_slowest_code(Z8_HS_RATE_EV_STEP_1_3, 0) == Z8_HS_RATE_SHUTTER_1_125);
    assert(z8_hs_rate_slowest_code(Z8_HS_RATE_EV_STEP_1_2, 0) == Z8_HS_RATE_SHUTTER_1_125);
    assert(z8_hs_rate_slowest_code(Z8_HS_RATE_EV_STEP_1_0, 0) == Z8_HS_RATE_SHUTTER_1_125);
    assert(z8_hs_rate_slowest_code(99u, 0) == Z8_HS_RATE_SHUTTER_1_125);

    /* C140 enabled: 1/160 (0xB0), 1/180 (0xB4), 1/250 (0xC0) by b2 step. */
    assert(z8_hs_rate_slowest_code(Z8_HS_RATE_EV_STEP_1_3, 1) == Z8_HS_RATE_SHUTTER_1_160);
    assert(z8_hs_rate_slowest_code(Z8_HS_RATE_EV_STEP_1_2, 1) == Z8_HS_RATE_SHUTTER_1_180);
    assert(z8_hs_rate_slowest_code(Z8_HS_RATE_EV_STEP_1_0, 1) == Z8_HS_RATE_SHUTTER_1_250);
    assert(z8_hs_rate_slowest_code(99u, 1) == Z8_HS_RATE_SHUTTER_1_250);

    /* Non-1 enable word is treated as off. */
    assert(z8_hs_rate_slowest_code(Z8_HS_RATE_EV_STEP_1_3, 2) == Z8_HS_RATE_SHUTTER_1_125);
    assert(z8_hs_rate_slowest_code(Z8_HS_RATE_EV_STEP_1_3, -1) == Z8_HS_RATE_SHUTTER_1_125);

    /* Clamp: APEX Tv * 24 increases with faster shutter; slower (< slowest) clamps up. */
    assert(z8_hs_rate_clamp_shutter(-0x78, Z8_HS_RATE_SHUTTER_1_160) == Z8_HS_RATE_SHUTTER_1_160); /* 30 s */
    assert(z8_hs_rate_clamp_shutter(0x90,  Z8_HS_RATE_SHUTTER_1_160) == Z8_HS_RATE_SHUTTER_1_160); /* 1/60 s */
    assert(z8_hs_rate_clamp_shutter(0xA8,  Z8_HS_RATE_SHUTTER_1_160) == Z8_HS_RATE_SHUTTER_1_160); /* 1/125 s */
    assert(z8_hs_rate_clamp_shutter(0xB0,  Z8_HS_RATE_SHUTTER_1_160) == 0xB0);                     /* 1/160 s */
    assert(z8_hs_rate_clamp_shutter(0xC0,  Z8_HS_RATE_SHUTTER_1_160) == 0xC0);                     /* 1/250 s */
    assert(z8_hs_rate_clamp_shutter(0x168, Z8_HS_RATE_SHUTTER_1_160) == 0x168);                    /* 1/32000 s */

    /* Armed predicate checks magic, version, c140_on == 1, and numerator guard. */
    assert(z8_hs_rate_c140_armed(NULL) == 0);
    z8_hs_rate_state_init(&st);
    assert(z8_hs_rate_c140_armed(&st) == 0);
    st.c140_on = 1u;
    assert(z8_hs_rate_c140_armed(&st) == 1);
    st.c140_on = 2u;
    assert(z8_hs_rate_c140_armed(&st) == 0);
    st.c140_on = 1u;
    st.c140_num = Z8_HS_RATE_C140_NUM_MIN - 1u;
    assert(z8_hs_rate_c140_armed(&st) == 0);
    st.c140_num = Z8_HS_RATE_C140_NUM_MAX + 1u;
    assert(z8_hs_rate_c140_armed(&st) == 0);
    st.c140_num = Z8_HS_RATE_C140_NUM_DEFAULT;
    st.magic = 0u;
    assert(z8_hs_rate_c140_armed(&st) == 0);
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


/* ---- the EL1 runtime (z8_hs_rate_runtime.c) and what it reads ---- */

#ifdef V71R7_HOST_TEST

#include <stdlib.h>

/* The host stands in for the stock words and for the stock function. */
static Z8HsRateInputs host_inputs;
Z8HsRateState z8_hs_rate_host_state;
uint64_t z8_hs_rate_host_dram[2];
static uint32_t host_ev_step;
static uint32_t stock_calls;

Z8HsRateInputs z8_hs_rate_inputs(void)
{
    return host_inputs;
}

uint32_t z8_hs_rate_ev_step(void)
{
    return host_ev_step;
}

uint32_t z8_hs_rate_stock_post_limit(uint32_t option)
{
    stock_calls++;
    return 1000u + option;
}

static void set_inputs(uint32_t photo, uint32_t rel_mode, uint32_t hsfc_mode, uint32_t ds_218c)
{
    host_inputs.photo = photo;
    host_inputs.rel_mode = rel_mode;
    host_inputs.hsfc_mode = hsfc_mode;
    host_inputs.ds_218c = ds_218c;
}

static void cold_block(void)
{
    /* DRAM at power-on holds anything. */
    memset(&z8_hs_rate_host_state, 0xA5, sizeof(z8_hs_rate_host_state));
}

static uint32_t counter_at(size_t offset)
{
    return *(const volatile uint32_t *)((const char *)&z8_hs_rate_host_state + offset);
}

static void test_hw_apply_publishes_the_settings(void)
{
    size_t i;

    cold_block();
    set_inputs(1u, 3u, 3u, 0u);
    z8_hs_rate_hw_apply(1u, 0u);
    assert(z8_hs_rate_state_valid(&z8_hs_rate_host_state));
    assert(z8_hs_rate_host_state.c40_on == 1u && z8_hs_rate_host_state.c140_on == 0u);
    assert(z8_hs_rate_host_state.c40_num == 40000u && z8_hs_rate_host_state.c140_num == 140000u);
    for (i = 0x40u; i < sizeof(z8_hs_rate_host_state); i += 4u)
        assert(counter_at(i) == 0u);                    /* the counters start at zero at power-on */

    z8_hs_rate_hw_apply(0u, 1u);
    assert(z8_hs_rate_host_state.c40_on == 0u && z8_hs_rate_host_state.c140_on == 1u);
    assert(z8_hs_rate_engaged() == 0);                  /* the dial is on C30 */

    /* The counters live through a change of the settings on a valid block. */
    z8_hs_rate_host_state.c40_queries = 7u;
    z8_hs_rate_host_state.c40_on = 2u;                  /* a damaged enable word */
    z8_hs_rate_hw_apply(1u, 0u);
    assert(z8_hs_rate_host_state.c40_on == 1u && z8_hs_rate_host_state.c140_on == 0u);
    assert(z8_hs_rate_host_state.c40_queries == 7u);
    assert(z8_hs_rate_engaged() == 1);

    /* Only 1 switches an option on. 2 leaves both off, so the block is zero. */
    z8_hs_rate_hw_apply(2u, 2u);
    for (i = 0u; i < sizeof(z8_hs_rate_host_state); i++)
        assert(((const unsigned char *)&z8_hs_rate_host_state)[i] == 0u);
    assert(!z8_hs_rate_state_valid(&z8_hs_rate_host_state));

    /* Both off, which is also the safe bypass: the whole block is zero. */
    z8_hs_rate_hw_apply(1u, 1u);
    z8_hs_rate_host_state.c40_queries = 7u;
    z8_hs_rate_hw_apply(0u, 0u);
    for (i = 0u; i < sizeof(z8_hs_rate_host_state); i++)
        assert(((const unsigned char *)&z8_hs_rate_host_state)[i] == 0u);
    assert(!z8_hs_rate_state_valid(&z8_hs_rate_host_state));
    assert(z8_hs_rate_engaged() == 0);

    /* On again from the zero block: the counters start at zero. */
    z8_hs_rate_hw_apply(1u, 0u);
    assert(z8_hs_rate_state_valid(&z8_hs_rate_host_state));
    assert(z8_hs_rate_host_state.c40_on == 1u && z8_hs_rate_host_state.c140_on == 0u);
    assert(z8_hs_rate_host_state.c40_queries == 0u);
    assert(z8_hs_rate_engaged() == 1);
}

static void test_engaged_follows_the_gate(void)
{
    cold_block();
    set_inputs(1u, 3u, 3u, 0u);
    assert(z8_hs_rate_engaged() == 0);                  /* nothing applied yet */
    z8_hs_rate_hw_apply(1u, 0u);
    assert(z8_hs_rate_engaged() == 1);

    set_inputs(0u, 3u, 3u, 0u);
    assert(z8_hs_rate_engaged() == 0);
    set_inputs(1u, 4u, 4u, 0u);
    assert(z8_hs_rate_engaged() == 0);                  /* dial on C120, C140 off */
    set_inputs(1u, 3u, 3u, 1u);
    assert(z8_hs_rate_engaged() == 0);
    set_inputs(1u, 3u, 3u, 0u);

    z8_hs_rate_host_state.magic = 0u;                   /* a damaged block never engages */
    assert(z8_hs_rate_engaged() == 0);
    z8_hs_rate_host_state.magic = Z8_HS_RATE_MAGIC;

    z8_hs_rate_hw_apply(1u, 1u);
    assert(z8_hs_rate_engaged() == 1);
    set_inputs(1u, 4u, 4u, 0u);
    assert(z8_hs_rate_engaged() == 1);
    z8_hs_rate_hw_apply(0u, 0u);
    assert(z8_hs_rate_engaged() == 0);
}

static void test_c40_num_counts_the_c30_queries(void)
{
    cold_block();
    z8_hs_rate_hw_apply(1u, 0u);
    set_inputs(1u, 3u, 3u, 0u);

    assert(z8_hs_rate_c40_num(2u, 4u) == 40000u);
    assert(z8_hs_rate_c40_num(2u, 4u) == 40000u);
    assert(z8_hs_rate_host_state.c40_queries == 2u);
    assert(z8_hs_rate_host_state.c40_overrides == 2u);
    assert(z8_hs_rate_host_state.c40_gate_misses == 0u);

    /* Other kinds and indices are not ours; they are not counted. */
    assert(z8_hs_rate_c40_num(3u, 4u) == 0u);
    assert(z8_hs_rate_c40_num(2u, 0u) == 0u);
    assert(z8_hs_rate_c40_num(0u, 0u) == 0u);
    assert(z8_hs_rate_host_state.c40_queries == 2u);

    set_inputs(0u, 3u, 3u, 0u);                         /* the gate refuses */
    assert(z8_hs_rate_c40_num(2u, 4u) == 0u);
    assert(z8_hs_rate_host_state.c40_queries == 3u);
    assert(z8_hs_rate_host_state.c40_overrides == 2u);
    assert(z8_hs_rate_host_state.c40_gate_misses == 1u);

    /* C40 queries do not touch the C140 counters. */
    assert(z8_hs_rate_host_state.c140_queries == 0u);
    assert(z8_hs_rate_host_state.c140_overrides == 0u);
    assert(z8_hs_rate_host_state.c140_gate_misses == 0u);
    assert(z8_hs_rate_host_state.pre_redirects == 0u);
}

static void test_c140_num_counts_the_c120_queries(void)
{
    cold_block();
    set_inputs(1u, 4u, 4u, 0u);
    assert(z8_hs_rate_c140_num(14u, 0u) == 0u);         /* no valid block yet */
    assert(z8_hs_rate_host_state.c140_queries == 0xA5A5A5A5u);

    z8_hs_rate_hw_apply(0u, 1u);
    assert(z8_hs_rate_c140_num(14u, 0u) == 140000u);
    assert(z8_hs_rate_c140_num(14u, 0u) == 140000u);
    assert(z8_hs_rate_host_state.c140_queries == 2u);
    assert(z8_hs_rate_host_state.c140_overrides == 2u);
    assert(z8_hs_rate_host_state.c140_gate_misses == 0u);

    /* Other kinds and indexes are not ours: they do not even count. */
    assert(z8_hs_rate_c140_num(14u, 2u) == 0u);
    assert(z8_hs_rate_c140_num(2u, 4u) == 0u);
    assert(z8_hs_rate_c140_num(0u, 0u) == 0u);
    assert(z8_hs_rate_host_state.c140_queries == 2u);

    set_inputs(0u, 4u, 4u, 0u);                         /* gate refuses: photo == 0 */
    assert(z8_hs_rate_c140_num(14u, 0u) == 0u);
    assert(z8_hs_rate_host_state.c140_queries == 3u);
    assert(z8_hs_rate_host_state.c140_overrides == 2u);
    assert(z8_hs_rate_host_state.c140_gate_misses == 1u);

    set_inputs(1u, 3u, 3u, 0u);                         /* gate refuses: dial on C30 */
    assert(z8_hs_rate_c140_num(14u, 0u) == 0u);
    assert(z8_hs_rate_host_state.c140_queries == 4u);
    assert(z8_hs_rate_host_state.c140_gate_misses == 2u);

    /* Illegal enable word (2) must not engage. */
    set_inputs(1u, 4u, 4u, 0u);
    z8_hs_rate_host_state.c140_on = 2u;
    assert(z8_hs_rate_c140_num(14u, 0u) == 0u);
    assert(z8_hs_rate_host_state.c140_queries == 5u);
    assert(z8_hs_rate_host_state.c140_gate_misses == 3u);

    /* C140 queries do not touch the C40 counters. */
    assert(z8_hs_rate_host_state.c40_queries == 0u);
    assert(z8_hs_rate_host_state.c40_overrides == 0u);
    assert(z8_hs_rate_host_state.c40_gate_misses == 0u);
}

static void test_post_limit_redirects_when_engaged(void)
{
    cold_block();
    set_inputs(1u, 3u, 3u, 0u);

    /* Nothing applied: the stock count. */
    stock_calls = 0u;
    assert(z8_hs_rate_post_limit(0u) == 1000u);
    assert(stock_calls == 1u);

    z8_hs_rate_hw_apply(1u, 0u);
    assert(z8_hs_rate_post_limit(0u) == 40u);
    assert(z8_hs_rate_post_limit(1u) == 80u);
    assert(z8_hs_rate_post_limit(2u) == 120u);
    assert(stock_calls == 1u);
    assert(z8_hs_rate_host_state.post_redirects == 3u);

    /* Max is not ours: the stock count. */
    assert(z8_hs_rate_post_limit(3u) == 1003u);
    assert(stock_calls == 2u);
    assert(z8_hs_rate_host_state.post_redirects == 3u);

    set_inputs(0u, 3u, 3u, 0u);                         /* gate closed: the stock count */
    assert(z8_hs_rate_post_limit(0u) == 1000u);
    assert(stock_calls == 3u);
    assert(z8_hs_rate_host_state.post_redirects == 3u);

    z8_hs_rate_hw_apply(0u, 0u);                        /* bypass: the stock count */
    assert(z8_hs_rate_post_limit(2u) == 1002u);
    assert(stock_calls == 4u);

    /* C140: 1 s, 2 s, 3 s return 140, 280, 420; Max falls through to stock. */
    set_inputs(1u, 4u, 4u, 0u);
    z8_hs_rate_hw_apply(0u, 1u);
    assert(z8_hs_rate_post_limit(0u) == 140u);
    assert(z8_hs_rate_post_limit(1u) == 280u);
    assert(z8_hs_rate_post_limit(2u) == 420u);
    assert(stock_calls == 4u);
    assert(z8_hs_rate_host_state.post_redirects == 3u);

    assert(z8_hs_rate_post_limit(3u) == 1003u);
    assert(stock_calls == 5u);
    assert(z8_hs_rate_host_state.post_redirects == 3u);

    set_inputs(0u, 4u, 4u, 0u);                         /* gate closed: stock count */
    assert(z8_hs_rate_post_limit(0u) == 1000u);
    assert(stock_calls == 6u);

    z8_hs_rate_hw_apply(0u, 0u);                        /* bypass: stock count */
    set_inputs(1u, 4u, 4u, 0u);
    assert(z8_hs_rate_post_limit(1u) == 1001u);
    assert(stock_calls == 7u);
}

static void test_frame_engaged_reads_the_frame_mode(void)
{
    /* The three pointers of the path, in a block inside the window that the
     * host names. The firmware window lies in the shadow gap of ASan.
     * M + 0x24a0 ends at 0x44a0 of the block. */
    uint8_t *block = malloc(0x6000u);
    uint64_t ctx, r, m, end;
    uint32_t on_stack = 0u;

    assert(block != NULL);
    memset(block, 0, 0x6000u);
    ctx = (uint64_t)(uintptr_t)block;
    end = ctx + 0x6000u;
    r = ctx + 0x1000u;
    m = ctx + 0x2000u;
    z8_hs_rate_host_dram[0] = ctx;
    z8_hs_rate_host_dram[1] = end;
    *(uint64_t *)(void *)(block + 0x18u) = r;                /* step context -> R */
    *(uint64_t *)(void *)(block + 0x1000u + 0x790u) = m;     /* R -> frame metadata M */
#define FRAME_MODE (*(uint32_t *)(void *)(block + 0x2000u + 0x24a0u))

    cold_block();
    set_inputs(1u, 3u, 3u, 0u);
    z8_hs_rate_hw_apply(1u, 0u);
    FRAME_MODE = 3u;
    assert(z8_hs_rate_frame_engaged(ctx) == 1);              /* a C30 frame, C40 on */
    FRAME_MODE = 4u;
    assert(z8_hs_rate_frame_engaged(ctx) == 0);              /* a C120 frame, C140 off */
    FRAME_MODE = 2u;
    assert(z8_hs_rate_frame_engaged(ctx) == 0);

    z8_hs_rate_hw_apply(1u, 1u);
    assert(z8_hs_rate_frame_engaged(ctx) == 0);              /* mode 2 */
    FRAME_MODE = 4u;
    assert(z8_hs_rate_frame_engaged(ctx) == 1);
    z8_hs_rate_hw_apply(0u, 1u);
    assert(z8_hs_rate_frame_engaged(ctx) == 1);
    FRAME_MODE = 3u;
    assert(z8_hs_rate_frame_engaged(ctx) == 0);              /* C40 off */

    /* The frame wins over the dial: the dial stands on C30 here. */
    FRAME_MODE = 4u;
    assert(z8_hs_rate_frame_engaged(ctx) == 1);

    z8_hs_rate_hw_apply(0u, 0u);                             /* bypass */
    assert(z8_hs_rate_frame_engaged(ctx) == 0);

    /* A pointer outside the window anywhere on the path is not a frame. */
    z8_hs_rate_hw_apply(1u, 1u);
    assert(z8_hs_rate_frame_engaged(0u) == 0);
    assert(z8_hs_rate_frame_engaged(ctx - 8u) == 0);
    assert(z8_hs_rate_frame_engaged(end) == 0);
    assert(z8_hs_rate_frame_engaged((uint64_t)(uintptr_t)&on_stack) == 0);
    assert(z8_hs_rate_frame_engaged(ctx) == 1);
    *(uint64_t *)(void *)(block + 0x18u) = 0u;
    assert(z8_hs_rate_frame_engaged(ctx) == 0);
    *(uint64_t *)(void *)(block + 0x18u) = (uint64_t)(uintptr_t)&on_stack;
    assert(z8_hs_rate_frame_engaged(ctx) == 0);
    *(uint64_t *)(void *)(block + 0x18u) = end;
    assert(z8_hs_rate_frame_engaged(ctx) == 0);
    *(uint64_t *)(void *)(block + 0x18u) = r;
    *(uint64_t *)(void *)(block + 0x1000u + 0x790u) = 0u;
    assert(z8_hs_rate_frame_engaged(ctx) == 0);
    *(uint64_t *)(void *)(block + 0x1000u + 0x790u) = (uint64_t)(uintptr_t)&on_stack;
    assert(z8_hs_rate_frame_engaged(ctx) == 0);
    *(uint64_t *)(void *)(block + 0x1000u + 0x790u) = m;
    assert(z8_hs_rate_frame_engaged(ctx) == 1);

    /* End-of-window bounds: pointer inside DRAM whose field straddles end is rejected. */
    assert(z8_hs_rate_frame_engaged(end - 0x18u) == 0);
    *(uint64_t *)(void *)(block + 0x1000u + 0x790u) = end - 0x24a0u;
    assert(z8_hs_rate_frame_engaged(ctx) == 0);
    *(uint64_t *)(void *)(block + 0x1000u + 0x790u) = m;

    /* Out-of-range numerators in the state block must not engage. */
    FRAME_MODE = 3u;
    z8_hs_rate_host_state.c40_num = Z8_HS_RATE_C40_NUM_MAX + 1u;
    assert(z8_hs_rate_frame_engaged(ctx) == 0);
    z8_hs_rate_host_state.c40_num = Z8_HS_RATE_C40_NUM_DEFAULT;
    assert(z8_hs_rate_frame_engaged(ctx) == 1);
    FRAME_MODE = 4u;
    z8_hs_rate_host_state.c140_num = Z8_HS_RATE_C140_NUM_MIN - 1u;
    assert(z8_hs_rate_frame_engaged(ctx) == 0);
    z8_hs_rate_host_state.c140_num = Z8_HS_RATE_C140_NUM_DEFAULT;
    assert(z8_hs_rate_frame_engaged(ctx) == 1);

    /* MakerNote meta_src path: *(meta_src + 0x08) -> frame metadata M -> +0x24a0. */
    {
        uint64_t mn_src = ctx + 0x0800u;
        *(uint64_t *)(void *)(block + 0x0800u + 0x08u) = m;
        set_inputs(1u, 0u, 0u, 0u);                          /* dial turned back to Single */
        FRAME_MODE = 3u;
        z8_hs_rate_hw_apply(1u, 0u);
        assert(z8_hs_rate_meta_engaged(mn_src) == 1);        /* C30 frame wins over dial */
        FRAME_MODE = 4u;
        assert(z8_hs_rate_meta_engaged(mn_src) == 0);        /* C140 off */
        z8_hs_rate_hw_apply(0u, 1u);
        assert(z8_hs_rate_meta_engaged(mn_src) == 1);        /* C120 frame wins over dial */
        FRAME_MODE = 0u;
        assert(z8_hs_rate_meta_engaged(mn_src) == 0);        /* normal Single frame */
        assert(z8_hs_rate_meta_engaged(0u) == 0);
        assert(z8_hs_rate_meta_engaged(end - 8u) == 0);
        *(uint64_t *)(void *)(block + 0x0800u + 0x08u) = 0u;
        assert(z8_hs_rate_meta_engaged(mn_src) == 0);
    }
#undef FRAME_MODE

    free(block);
    z8_hs_rate_host_dram[0] = 0u;
    z8_hs_rate_host_dram[1] = 0u;
}

/* What the generated tables call: the settings, and the texts of the menu. */
void z8_hs_rate_apply(const uint8_t *values);
void z8_hs_rate_show_speeds(const uint8_t *values, char out[Z8_FEATURE_TEXT]);
void z8_hs_rate_show_status(const uint8_t *values, char out[Z8_FEATURE_TEXT]);

static void test_apply_and_texts(void)
{
    static const char *const speeds[] = {"30/120 fps", "40/120 fps", "30/140 fps", "40/140 fps"};
    uint8_t values[Z8_FEATURE_VALUES] = {0};
    char out[Z8_FEATURE_TEXT + 1u];
    unsigned i;

    cold_block();
    out[Z8_FEATURE_TEXT] = '#';                         /* a text ends in front of this */
    z8_hs_rate_show_status(values, out);                /* what DRAM holds at power-on is not shown */
    assert(!strcmp(out, "0/0 BLK 0/0"));
    for (i = 0u; i < 4u; i++) {
        values[0] = i & 1u;
        values[1] = i >> 1;
        z8_hs_rate_apply(values);
        assert(z8_hs_rate_host_state.c40_on == values[0] && z8_hs_rate_host_state.c140_on == values[1]);
        assert(z8_hs_rate_state_valid(&z8_hs_rate_host_state) == (i != 0u));
        z8_hs_rate_show_speeds(values, out);
        assert(!strcmp(out, speeds[i]));
        z8_hs_rate_show_status(values, out);
        assert(!strcmp(out, "0/0 BLK 0/0"));
    }

    z8_hs_rate_host_state.c40_overrides = 12u;
    z8_hs_rate_host_state.c140_overrides = 3456u;
    z8_hs_rate_host_state.c40_gate_misses = 10u;
    z8_hs_rate_host_state.c140_gate_misses = 7u;
    z8_hs_rate_show_status(values, out);
    assert(!strcmp(out, "12/3456 BLK 10/7"));
    z8_hs_rate_host_state.c40_overrides = 0xFFFFFFFFu;  /* saturated: cut at the end of the text */
    z8_hs_rate_host_state.c140_overrides = 0xFFFFFFFFu;
    z8_hs_rate_host_state.c40_gate_misses = 0xFFFFFFFFu;
    z8_hs_rate_host_state.c140_gate_misses = 0xFFFFFFFFu;
    z8_hs_rate_show_status(values, out);
    assert(!strcmp(out, "4294967295/4294967295 BLK 42949"));
    assert(out[Z8_FEATURE_TEXT] == '#');

    memset(values, 0, sizeof(values));                  /* no card or safe mode */
    z8_hs_rate_apply(values);
    assert(z8_hs_rate_engaged() == 0);
    z8_hs_rate_show_status(values, out);
    assert(!strcmp(out, "0/0 BLK 0/0"));
}

static void run_runtime_tests(void)
{
    test_apply_and_texts();
    printf("PASS: test_apply_and_texts\n");
    test_hw_apply_publishes_the_settings();
    printf("PASS: test_hw_apply_publishes_the_settings\n");
    test_engaged_follows_the_gate();
    printf("PASS: test_engaged_follows_the_gate\n");
    test_c40_num_counts_the_c30_queries();
    printf("PASS: test_c40_num_counts_the_c30_queries\n");
    test_c140_num_counts_the_c120_queries();
    printf("PASS: test_c140_num_counts_the_c120_queries\n");
    test_post_limit_redirects_when_engaged();
    printf("PASS: test_post_limit_redirects_when_engaged\n");
    test_frame_engaged_reads_the_frame_mode();
    printf("PASS: test_frame_engaged_reads_the_frame_mode\n");

    /* Runtime shutter floor (0x40EF0248) and P/A AE denominator (0x40ED3108). */
    cold_block();
    assert(z8_hs_rate_shutter_floor_code() == (uint32_t)Z8_HS_RATE_SHUTTER_1_125);
    assert(z8_hs_rate_ae_denom(1u, 120u) == 120u);

    z8_hs_rate_hw_apply(1u, 0u);                        /* C40 only: C120 shutter stays stock */
    assert(z8_hs_rate_shutter_floor_code() == (uint32_t)Z8_HS_RATE_SHUTTER_1_125);
    assert(z8_hs_rate_ae_denom(1u, 120u) == 120u);

    set_inputs(1u, 4u, 4u, 0u);                         /* photo + C120 */
    host_ev_step = Z8_HS_RATE_EV_STEP_1_3;
    z8_hs_rate_hw_apply(0u, 1u);                        /* C140 on: 0xB0 floor, EV-stepped denom for C120 only */
    assert(z8_hs_rate_shutter_floor_code() == (uint32_t)Z8_HS_RATE_SHUTTER_1_160);
    assert(z8_hs_rate_ae_denom(0u, 60u) == 60u);        /* C15 untouched */
    assert(z8_hs_rate_ae_denom(1u, 120u) == 160u);      /* C120 1/3 EV -> 1/160 */
    assert(z8_hs_rate_ae_denom(2u, 60u) == 60u);        /* C30 untouched */
    assert(z8_hs_rate_ae_denom(3u, 60u) == 60u);        /* C60 untouched */
    host_ev_step = Z8_HS_RATE_EV_STEP_1_2;
    assert(z8_hs_rate_ae_denom(1u, 120u) == 180u);      /* C120 1/2 EV -> 1/180 */
    host_ev_step = Z8_HS_RATE_EV_STEP_1_0;
    assert(z8_hs_rate_ae_denom(1u, 120u) == 250u);      /* C120 1 EV -> 1/250 */
    host_ev_step = Z8_HS_RATE_EV_STEP_1_3;
    set_inputs(0u, 4u, 4u, 0u);                         /* video mode: denom untouched */
    assert(z8_hs_rate_ae_denom(1u, 120u) == 120u);
    set_inputs(1u, 4u, 4u, 1u);                         /* DS 0x218C movie liveview: untouched */
    assert(z8_hs_rate_ae_denom(1u, 120u) == 120u);
    set_inputs(1u, 4u, 4u, 0u);

    /* Illegal enable word (2): stock floor and stock denom stand. */
    z8_hs_rate_host_state.c140_on = 2u;
    assert(z8_hs_rate_shutter_floor_code() == (uint32_t)Z8_HS_RATE_SHUTTER_1_125);
    assert(z8_hs_rate_ae_denom(1u, 120u) == 120u);

    /* Exposure-engine Tv*192 floors (0x40D8309C & 0x40D849EC). */
    z8_hs_rate_hw_apply(0u, 1u);
    set_inputs(1u, 4u, 4u, 0u);                         /* photo + C120 */
    host_ev_step = Z8_HS_RATE_EV_STEP_1_3;
    assert(z8_hs_rate_exp_lv_tv192(0x52E) == 0x580);
    assert(z8_hs_rate_exp_hs_tv192(0x52E) == 0x580);
    assert(z8_hs_rate_exp_pa_floor() == 0x580);
    assert(z8_hs_rate_exp_pa_clamp(0x480) == 0x580);
    assert(z8_hs_rate_exp_pa_clamp(0x600) == 0x600);
    assert(z8_hs_rate_exp_lv_tv_clamp(0x52E) == 0x580);
    assert(z8_hs_rate_exp_lv_tv_clamp(0x540) == 0x580);
    assert(z8_hs_rate_exp_lv_tv_clamp(0x600) == 0x600);
    host_ev_step = Z8_HS_RATE_EV_STEP_1_2;
    assert(z8_hs_rate_exp_lv_tv192(0x52E) == 0x5A0);
    assert(z8_hs_rate_exp_hs_tv192(0x52E) == 0x5A0);
    assert(z8_hs_rate_exp_lv_tv_clamp(0x52E) == 0x5A0);
    assert(z8_hs_rate_exp_pa_floor() == 0x5A0);
    host_ev_step = Z8_HS_RATE_EV_STEP_1_0;
    assert(z8_hs_rate_exp_lv_tv192(0x52E) == 0x600);
    assert(z8_hs_rate_exp_hs_tv192(0x52E) == 0x600);
    assert(z8_hs_rate_exp_lv_tv_clamp(0x52E) == 0x600);
    assert(z8_hs_rate_exp_pa_floor() == 0x600);
    host_ev_step = Z8_HS_RATE_EV_STEP_1_3;

    set_inputs(0u, 4u, 4u, 0u);                         /* video mode: untouched */
    assert(z8_hs_rate_exp_lv_tv192(0x52E) == 0x52E);
    assert(z8_hs_rate_exp_hs_tv192(0x52E) == 0x52E);
    assert(z8_hs_rate_exp_lv_tv_clamp(0x3AE) == 0x3AE);
    set_inputs(1u, 3u, 3u, 0u);                         /* C30: lv floor untouched */
    assert(z8_hs_rate_exp_lv_tv192(0x52E) == 0x52E);
    assert(z8_hs_rate_exp_lv_tv_clamp(0x46E) == 0x46E);

    /* Turning C140 off restores stock floor, denom and Tv*192 floors. */
    set_inputs(1u, 4u, 4u, 0u);
    z8_hs_rate_hw_apply(0u, 0u);
    assert(z8_hs_rate_shutter_floor_code() == (uint32_t)Z8_HS_RATE_SHUTTER_1_125);
    assert(z8_hs_rate_ae_denom(1u, 120u) == 120u);
    assert(z8_hs_rate_exp_lv_tv192(0x52E) == 0x52E);
    assert(z8_hs_rate_exp_hs_tv192(0x52E) == 0x52E);
    assert(z8_hs_rate_exp_lv_tv_clamp(0x52E) == 0x52E);
    assert(z8_hs_rate_exp_pa_floor() == Z8_HS_RATE_TV192_PA_STOCK);
    assert(z8_hs_rate_exp_pa_clamp(0x480) == Z8_HS_RATE_TV192_PA_STOCK);
    printf("PASS: test_runtime_shutter_floor_and_ae_denom\n");
}

#else

static void run_runtime_tests(void)
{
}

#endif /* V71R7_HOST_TEST */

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
    test_shutter_floor_and_clamp();
    printf("PASS: test_shutter_floor_and_clamp\n");
    test_bump_saturates();
    printf("PASS: test_bump_saturates\n");
#ifdef V71R7_HOST_TEST
    run_runtime_tests();
#endif
    printf("ALL HS-RATE HOST TESTS PASSED\n");
    return 0;
}
