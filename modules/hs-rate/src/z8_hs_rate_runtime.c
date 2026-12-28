/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * The EL1 glue of modules/hs-rate (C30 40 fps and C120 140 fps). It reads the
 * stock words of the gate, finds the state block, and hands the pure rules of
 * z8_hs_rate.c what they need. The hooks run in stock threads, so every write
 * to the block is atomic and nothing locks.
 */
#include <stddef.h>
#include <stdint.h>

#include "z8_features.h"
#include "z8_hs_rate_abi.h"

/* Stock words of C 3.11. */
#define Z8_HS_RATE_PHOTO_VA       UINT64_C(0xA03D74254)   /* 1 in photo mode */
#define Z8_HS_RATE_REL_MODE_VA    UINT64_C(0xA03D7C7A4)   /* the release dial: 3 is C30, 4 is C120 */
#define Z8_HS_RATE_HSFC_MODE_VA   UINT64_C(0xA03BC6BC8)   /* high-speed frame capture: 3 is C30, 4 is C120 */
#define Z8_HS_RATE_DS_218C_VA     UINT64_C(0xA03D7C94C)   /* DS 0x0000218C: liveview photo/movie flag (0=photo) */
#define Z8_HS_RATE_EV_STEP_VA     UINT64_C(0xA03D6C6FC)   /* b2 EV step: 0=1/3, 1=1/2, 2=1 EV */
#define Z8_HS_RATE_POST_LIMIT_VA  UINT64_C(0x40F96584)    /* the stock post-release count */

/* The rate queries that carry the C30 and the C120 rate. */
#define Z8_HS_RATE_C40_KIND       2u
#define Z8_HS_RATE_C40_IDX        4u
#define Z8_HS_RATE_C140_KIND      14u
#define Z8_HS_RATE_C140_IDX       0u

#define Z8_HS_RATE_MODE_C30       3u
#define Z8_HS_RATE_MODE_C120      4u

/* DRAM, and the three steps on the path to the release mode of a frame. */
#define Z8_HS_RATE_DRAM_LO        UINT64_C(0xA00000000)
#define Z8_HS_RATE_DRAM_HI        UINT64_C(0xA40000000)
#define Z8_HS_RATE_CTX_OUTER      0x18u     /* develop step context -> R */
#define Z8_HS_RATE_OUTER_META     0x790u    /* R -> frame metadata M */
#define Z8_HS_RATE_MN_META        0x08u     /* MakerNote meta_src -> frame metadata M */
#define Z8_HS_RATE_META_MODE      0x24A0u   /* M -> the release mode the frame was shot in */

#define Z8_HS_RATE_SETTING_WORDS  (0x40u / 4u)
#define Z8_HS_RATE_STATE_WORDS    (Z8_HS_RATE_STATE_BYTES / 4u)

static uint32_t read_u32(uint64_t va)
{
    return *(const volatile uint32_t *)(uintptr_t)va;
}

static uint64_t read_u64(uint64_t va)
{
    return *(const volatile uint64_t *)(uintptr_t)va;
}


#ifdef V71R7_HOST_TEST
/* The host test supplies the stock words, the block and the stock count. */
Z8HsRateInputs z8_hs_rate_inputs(void);
uint32_t z8_hs_rate_ev_step(void);
uint32_t z8_hs_rate_stock_post_limit(uint32_t option);
extern Z8HsRateState z8_hs_rate_host_state;
extern uint64_t z8_hs_rate_host_dram[2];   /* lo and hi of the window the test names */

volatile Z8HsRateState *z8_hs_rate_state(void)
{
    return &z8_hs_rate_host_state;
}

static uint32_t counter_low(void)
{
    return 0u;
}

static int in_dram_range(uint64_t va, uint64_t offset, uint64_t size)
{
    uint64_t lo = z8_hs_rate_host_dram[0];
    uint64_t hi = z8_hs_rate_host_dram[1];

    return va >= lo && va < hi && offset <= hi - va && size <= (hi - va) - offset;
}
#else
static Z8HsRateState g_state;   /* zero after every start */

volatile Z8HsRateState *z8_hs_rate_state(void)
{
    return &g_state;
}

static Z8HsRateInputs z8_hs_rate_inputs(void)
{
    Z8HsRateInputs in;

    in.photo = read_u32(Z8_HS_RATE_PHOTO_VA);
    in.rel_mode = read_u32(Z8_HS_RATE_REL_MODE_VA);
    in.hsfc_mode = read_u32(Z8_HS_RATE_HSFC_MODE_VA);
    in.ds_218c = read_u32(Z8_HS_RATE_DS_218C_VA);
    return in;
}

static uint32_t z8_hs_rate_ev_step(void)
{
    return read_u32(Z8_HS_RATE_EV_STEP_VA);
}

static uint32_t z8_hs_rate_stock_post_limit(uint32_t option)
{
    return ((uint32_t (*)(uint32_t))(uintptr_t)Z8_HS_RATE_POST_LIMIT_VA)(option);
}

/* The low word of the system counter. */
static uint32_t counter_low(void)
{
    uint64_t v;

    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(v) :: "memory");
    return (uint32_t)v;
}

static int in_dram_range(uint64_t va, uint64_t offset, uint64_t size)
{
    return va >= Z8_HS_RATE_DRAM_LO && va < Z8_HS_RATE_DRAM_HI &&
           offset <= Z8_HS_RATE_DRAM_HI - va &&
           size <= (Z8_HS_RATE_DRAM_HI - va) - offset;
}
#endif

/* A copy of the settings of a valid block. 0 when there is none, which also
 * covers the zero block of the safe bypass. */
static int load_settings(Z8HsRateState *copy)
{
    volatile Z8HsRateState *st = z8_hs_rate_state();
    const volatile uint32_t *src;
    uint32_t *dst;
    uint32_t i;

    if (st == NULL || __atomic_load_n(&st->magic, __ATOMIC_ACQUIRE) != Z8_HS_RATE_MAGIC)
        return 0;
    src = (const volatile uint32_t *)st;
    dst = (uint32_t *)copy;
    for (i = 0u; i < Z8_HS_RATE_SETTING_WORDS; i++)
        dst[i] = __atomic_load_n(&src[i], __ATOMIC_ACQUIRE);
    return z8_hs_rate_state_valid(copy);
}

/* One more count in a word that stock threads can touch at the same time.
 * The count saturates; it never wraps. */
static uint32_t count_up(volatile uint32_t *counter)
{
    uint32_t cur = __atomic_load_n(counter, __ATOMIC_RELAXED);
    uint32_t next;

    for (;;) {
        next = cur;
        (void)z8_hs_rate_bump(&next);
        if (next == cur)
            return cur;
        if (__atomic_compare_exchange_n(counter, &cur, next, 0,
                                        __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            return next;
    }
}

int z8_hs_rate_engaged(void)
{
    Z8HsRateState cur;
    Z8HsRateInputs in;

    if (!load_settings(&cur))
        return 0;
    in = z8_hs_rate_inputs();
    return z8_hs_rate_num(&cur, &in, 0) != 0u || z8_hs_rate_num(&cur, &in, 1) != 0u;
}

static int frame_meta_engaged(uint64_t meta)
{
    Z8HsRateState cur;
    uint32_t mode;

    if (!in_dram_range(meta, Z8_HS_RATE_META_MODE, 4u))
        return 0;
    mode = read_u32(meta + Z8_HS_RATE_META_MODE);
    if (!load_settings(&cur))
        return 0;
    if (mode == Z8_HS_RATE_MODE_C30)
        return cur.c40_on == 1u &&
               cur.c40_num >= Z8_HS_RATE_C40_NUM_MIN &&
               cur.c40_num <= Z8_HS_RATE_C40_NUM_MAX;
    if (mode == Z8_HS_RATE_MODE_C120)
        return z8_hs_rate_c140_armed(&cur);
    return 0;
}

int z8_hs_rate_frame_engaged(uint64_t step_ctx)
{
    uint64_t outer, meta;

    if (!in_dram_range(step_ctx, Z8_HS_RATE_CTX_OUTER, 8u))
        return 0;
    outer = read_u64(step_ctx + Z8_HS_RATE_CTX_OUTER);
    if (!in_dram_range(outer, Z8_HS_RATE_OUTER_META, 8u))
        return 0;
    meta = read_u64(outer + Z8_HS_RATE_OUTER_META);
    return frame_meta_engaged(meta);
}

int z8_hs_rate_meta_engaged(uint64_t meta_src)
{
    uint64_t meta;

    if (!in_dram_range(meta_src, Z8_HS_RATE_MN_META, 8u))
        return 0;
    meta = read_u64(meta_src + Z8_HS_RATE_MN_META);
    return frame_meta_engaged(meta);
}

uint32_t z8_hs_rate_c40_num(uint32_t kind, uint32_t idx)
{
    volatile Z8HsRateState *st = z8_hs_rate_state();
    Z8HsRateState cur;
    Z8HsRateInputs in;
    uint32_t num;

    if (st == NULL || kind != Z8_HS_RATE_C40_KIND || idx != Z8_HS_RATE_C40_IDX)
        return 0u;
    if (!load_settings(&cur))
        return 0u;
    (void)count_up(&st->c40_queries);
    in = z8_hs_rate_inputs();
    num = z8_hs_rate_num(&cur, &in, 0);
    if (num != 0u) {
        (void)count_up(&st->c40_overrides);
        __atomic_store_n(&st->last_override_tick, counter_low(), __ATOMIC_RELAXED);
    } else {
        (void)count_up(&st->c40_gate_misses);
    }
    return num;
}

uint32_t z8_hs_rate_c140_num(uint32_t kind, uint32_t idx)
{
    volatile Z8HsRateState *st = z8_hs_rate_state();
    Z8HsRateState cur;
    Z8HsRateInputs in;
    uint32_t num;

    if (st == NULL || kind != Z8_HS_RATE_C140_KIND || idx != Z8_HS_RATE_C140_IDX)
        return 0u;
    if (!load_settings(&cur))
        return 0u;
    (void)count_up(&st->c140_queries);
    in = z8_hs_rate_inputs();
    num = z8_hs_rate_num(&cur, &in, 1);
    if (num != 0u) {
        (void)count_up(&st->c140_overrides);
        __atomic_store_n(&st->last_override_tick, counter_low(), __ATOMIC_RELAXED);
    } else {
        (void)count_up(&st->c140_gate_misses);
    }
    return num;
}

uint32_t z8_hs_rate_post_limit(uint32_t option)
{
    volatile Z8HsRateState *st = z8_hs_rate_state();
    Z8HsRateState cur;
    Z8HsRateInputs in;
    uint32_t count = 0u;

    if (st != NULL && load_settings(&cur)) {
        in = z8_hs_rate_inputs();
        count = z8_hs_rate_post_count(&cur, &in, 0, option);
        if (count == 0u)
            count = z8_hs_rate_post_count(&cur, &in, 1, option);
        if (count != 0u)
            (void)count_up(&st->post_redirects);
    }
    if (count == 0u)
        return z8_hs_rate_stock_post_limit(option);
    return count;
}

uint32_t z8_hs_rate_shutter_floor_code(void)
{
    Z8HsRateState cur;

    if (load_settings(&cur) && z8_hs_rate_c140_armed(&cur))
        return (uint32_t)Z8_HS_RATE_SHUTTER_1_160;
    return (uint32_t)Z8_HS_RATE_SHUTTER_1_125;
}

uint32_t z8_hs_rate_ae_denom(uint32_t hs_idx, uint32_t stock_denom)
{
    Z8HsRateState cur;
    Z8HsRateInputs in;
    uint32_t step;

    if (hs_idx != 1u || !load_settings(&cur) || !z8_hs_rate_c140_armed(&cur))
        return stock_denom;
    in = z8_hs_rate_inputs();
    if (in.photo != 1u || in.ds_218c != 0u)
        return stock_denom;
    step = z8_hs_rate_ev_step();
    if (step == Z8_HS_RATE_EV_STEP_1_0)
        return Z8_HS_RATE_AE_DENOM_C140_1_0;
    if (step == Z8_HS_RATE_EV_STEP_1_2)
        return Z8_HS_RATE_AE_DENOM_C140_1_2;
    return Z8_HS_RATE_AE_DENOM_C140;
}

int32_t z8_hs_rate_exp_lv_tv192(int32_t stock_tv192)
{
    Z8HsRateState cur;
    Z8HsRateInputs in;

    if (!load_settings(&cur) || !z8_hs_rate_c140_armed(&cur))
        return stock_tv192;
    in = z8_hs_rate_inputs();
    if (in.photo != 1u || in.ds_218c != 0u || in.rel_mode != Z8_HS_RATE_MODE_C120)
        return stock_tv192;
    return z8_hs_rate_slowest_code(z8_hs_rate_ev_step(), 1) * 8;
}

int32_t z8_hs_rate_exp_hs_tv192(int32_t stock_tv192)
{
    Z8HsRateState cur;
    Z8HsRateInputs in;

    if (!load_settings(&cur) || !z8_hs_rate_c140_armed(&cur))
        return stock_tv192;
    in = z8_hs_rate_inputs();
    if (in.photo != 1u || in.ds_218c != 0u)
        return stock_tv192;
    return z8_hs_rate_slowest_code(z8_hs_rate_ev_step(), 1) * 8;
}

int32_t z8_hs_rate_exp_lv_tv_clamp(int32_t stock_tv192)
{
    Z8HsRateState cur;
    Z8HsRateInputs in;
    int32_t floor_tv192;

    if (!load_settings(&cur) || !z8_hs_rate_c140_armed(&cur))
        return stock_tv192;
    in = z8_hs_rate_inputs();
    if (in.photo != 1u || in.ds_218c != 0u || in.rel_mode != Z8_HS_RATE_MODE_C120)
        return stock_tv192;
    floor_tv192 = z8_hs_rate_slowest_code(z8_hs_rate_ev_step(), 1) * 8;
    return z8_hs_rate_clamp_shutter(stock_tv192, floor_tv192);
}

int32_t z8_hs_rate_exp_pa_floor(void)
{
    return z8_hs_rate_exp_hs_tv192(Z8_HS_RATE_TV192_PA_STOCK);
}

int32_t z8_hs_rate_exp_pa_clamp(int32_t tv192)
{
    return z8_hs_rate_clamp_shutter(tv192, z8_hs_rate_exp_pa_floor());
}

void z8_hs_rate_hw_apply(uint32_t c30_rate, uint32_t c120_rate)
{
    volatile Z8HsRateState *st = z8_hs_rate_state();
    volatile uint32_t *words;
    const uint32_t *settings;
    Z8HsRateState next;
    uint32_t was_valid, i;

    if (st == NULL)
        return;
    was_valid = __atomic_load_n(&st->magic, __ATOMIC_ACQUIRE) == Z8_HS_RATE_MAGIC &&
                __atomic_load_n(&st->version, __ATOMIC_ACQUIRE) == Z8_HS_RATE_VERSION;
    /* 1. A block without its magic is ignored, whatever else it holds. */
    words = (volatile uint32_t *)st;
    __atomic_store_n(&st->magic, 0u, __ATOMIC_RELEASE);
    if (c30_rate != 1u && c120_rate != 1u) {
        /* Both off, which is also the safe bypass: the whole block is zero.
         * The menu side applies the defaults at power-on, so this also
         * clears the counters once per boot. */
        for (i = 1u; i < Z8_HS_RATE_STATE_WORDS; i++)
            __atomic_store_n(&words[i], 0u, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_RELEASE);
        return;
    }
    /* 2. The settings, off to the side: the numerators at their defaults. */
    z8_hs_rate_state_init(&next);
    next.c40_on = (c30_rate == 1u) ? 1u : 0u;
    next.c140_on = (c120_rate == 1u) ? 1u : 0u;
    settings = (const uint32_t *)&next;
    for (i = 1u; i < Z8_HS_RATE_SETTING_WORDS; i++)
        __atomic_store_n(&words[i], settings[i], __ATOMIC_RELAXED);
    if (!was_valid) {
        /* Nothing valid was there: the counters start at zero. */
        for (i = Z8_HS_RATE_SETTING_WORDS; i < Z8_HS_RATE_STATE_WORDS; i++)
            __atomic_store_n(&words[i], 0u, __ATOMIC_RELAXED);
    }
    __atomic_thread_fence(__ATOMIC_RELEASE);
    /* 3. Publish. The magic comes last. */
    __atomic_store_n(&st->magic, Z8_HS_RATE_MAGIC, __ATOMIC_RELEASE);
}

/* ---- settings and menu, core/include/z8_features.h ---- */

void z8_hs_rate_apply(const uint8_t *values)
{
    z8_hs_rate_hw_apply(values[0], values[1]);
}

static uint32_t put_text(char *out, uint32_t at, const char *text)
{
    while (*text && at < Z8_FEATURE_TEXT - 1u)
        out[at++] = *text++;
    out[at] = 0;
    return at;
}

static uint32_t put_number(char *out, uint32_t at, uint32_t value)
{
    char digits[11];
    uint32_t n = sizeof(digits) - 1u;

    digits[n] = 0;
    do {
        digits[--n] = (char)('0' + value % 10u);
        value /= 10u;
    } while (value);
    return put_text(out, at, &digits[n]);
}

void z8_hs_rate_show_speeds(const uint8_t *values, char out[Z8_FEATURE_TEXT])
{
    put_text(out, put_text(out, 0, values[0] ? "40/" : "30/"), values[1] ? "140 fps" : "120 fps");
}

/* Overrides of C30 and C120 since the start, then the queries that the checks refused. */
void z8_hs_rate_show_status(const uint8_t *values, char out[Z8_FEATURE_TEXT])
{
    const volatile Z8HsRateState *st = z8_hs_rate_state();
    int on = st->magic == Z8_HS_RATE_MAGIC && st->version == Z8_HS_RATE_VERSION;
    uint32_t at;

    (void)values;
    at = put_number(out, 0, on ? st->c40_overrides : 0u);
    at = put_number(out, put_text(out, at, "/"), on ? st->c140_overrides : 0u);
    at = put_number(out, put_text(out, at, " BLK "), on ? st->c40_gate_misses : 0u);
    put_number(out, put_text(out, at, "/"), on ? st->c140_gate_misses : 0u);
}
