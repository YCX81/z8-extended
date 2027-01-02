/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define Z8_SUBJECT_AF_HOST_TEST 1
#include "z8_features.h"
#include "z8_subject_af.h"
#include "subject_af_fw.h"

/* Host stubs */
static uint32_t g_host_sys_state = Z8_SYSTEM_STARTING;
static uint32_t g_host_sys_race_flip = 0u;
static uint32_t g_host_dyn_size = 0u;
static uint32_t g_eff_calls = 0u;
static uint32_t g_eff_last_id = 0u;
static uint32_t g_set_calls = 0u;
static uint32_t g_set_last_count = 0u;
static uint32_t g_set_last_ids[2] = {0u, 0u};

uint32_t z8_system_state(void)
{
    uint32_t s = g_host_sys_state;
    if (g_host_sys_race_flip) {
        g_host_sys_race_flip = 0u;
        g_host_sys_state = Z8_SYSTEM_STOCK;
    }
    return s;
}
uint32_t z8_saf_host_dyn_size(void) { return g_host_dyn_size; }

void z8_saf_stock_effective_changed(uint32_t count, const uint32_t *ids, uint32_t arg2)
{
    assert(count == 1u && ids != NULL && arg2 == 0u);
    g_eff_calls++;
    g_eff_last_id = ids[0];
}

void z8_saf_stock_settings_changed(uint32_t count, const uint32_t *ids)
{
    assert(count == 2u && ids != NULL);
    g_set_calls++;
    g_set_last_count = count;
    g_set_last_ids[0] = ids[0];
    g_set_last_ids[1] = ids[1];
}

/* Include module C unit directly for white-box host verification. */
#include "../modules/subject-af/src/subject_af.c"

static void test_pack_state_truth_table(void)
{
    uint8_t v[Z8_FEATURE_VALUES] = {0};

    /* Boot / Safe Bypass must always zero state even with enable=1 and toggles set. */
    v[SAF_VAL_ENABLE] = 1u;
    v[SAF_VAL_PHOTO_SINGLE] = 1u;
    v[SAF_VAL_VIDEO_SINGLE] = 1u;
    assert(z8_subject_af_pack_state(Z8_SYSTEM_STARTING, v) == 0u);
    assert(z8_subject_af_pack_state(Z8_SYSTEM_STOCK, v) == 0u);

    /* Master Off must return 0 (Passthrough) while preserving saved row values. */
    v[SAF_VAL_ENABLE] = 0u;
    assert(z8_subject_af_pack_state(Z8_SYSTEM_READY, v) == 0u);

    /* Master On with all sub-options at 0 -> exact stock masks, no Single/Dynamic unlocked. */
    memset(v, 0, sizeof(v));
    v[SAF_VAL_ENABLE] = 1u;
    uint32_t w = z8_subject_af_pack_state(Z8_SYSTEM_READY, v);
    assert((w & (1u << SAF_STATE_ACTIVE_BIT)) != 0u);
    assert(((w >> SAF_STATE_PHOTO_SHIFT) & SAF_DOMAIN_MASK) == SAF_PHOTO_STOCK_MASK);
    assert(((w >> SAF_STATE_VIDEO_SHIFT) & SAF_DOMAIN_MASK) == SAF_VIDEO_STOCK_MASK);
    assert((w & (1u << SAF_STATE_PHOTO_SINGLE_BIT)) == 0u);
    assert((w & (1u << SAF_STATE_PHOTO_DYN_BIT)) == 0u);
    assert((w & (1u << SAF_STATE_VIDEO_SINGLE_BIT)) == 0u);
    assert((w & (1u << SAF_STATE_ANY_SINGLE_BIT)) == 0u);
    assert((w & (1u << SAF_STATE_ANY_DYN_BIT)) == 0u);

    /* Unlock Photo Single only. */
    v[SAF_VAL_PHOTO_SINGLE] = 1u;
    w = z8_subject_af_pack_state(Z8_SYSTEM_READY, v);
    assert(((w >> SAF_STATE_PHOTO_SHIFT) & SAF_DOMAIN_MASK) == (SAF_PHOTO_STOCK_MASK | SAF_BIT_SINGLE));
    assert((w & (1u << SAF_STATE_PHOTO_SINGLE_BIT)) != 0u);
    assert((w & (1u << SAF_STATE_VIDEO_SINGLE_BIT)) == 0u);
    assert((w & (1u << SAF_STATE_ANY_SINGLE_BIT)) != 0u);
    assert((w & (1u << SAF_STATE_ANY_DYN_BIT)) == 0u);

    /* Unlock Video Single only. */
    memset(v, 0, sizeof(v));
    v[SAF_VAL_ENABLE] = 1u;
    v[SAF_VAL_VIDEO_SINGLE] = 1u;
    w = z8_subject_af_pack_state(Z8_SYSTEM_READY, v);
    assert(((w >> SAF_STATE_VIDEO_SHIFT) & SAF_DOMAIN_MASK) == (SAF_VIDEO_STOCK_MASK | SAF_BIT_SINGLE));
    assert((w & (1u << SAF_STATE_PHOTO_SINGLE_BIT)) == 0u);
    assert((w & (1u << SAF_STATE_VIDEO_SINGLE_BIT)) != 0u);
    assert((w & (1u << SAF_STATE_ANY_SINGLE_BIT)) != 0u);

    /* Unlock each Dynamic size independently. */
    const unsigned dyn_idx[3] = { SAF_VAL_PHOTO_DYN_S, SAF_VAL_PHOTO_DYN_M, SAF_VAL_PHOTO_DYN_L };
    const uint32_t dyn_bit[3] = { SAF_BIT_DYN_S, SAF_BIT_DYN_M, SAF_BIT_DYN_L };
    for (unsigned i = 0; i < 3; i++) {
        memset(v, 0, sizeof(v));
        v[SAF_VAL_ENABLE] = 1u;
        v[dyn_idx[i]] = 1u;
        w = z8_subject_af_pack_state(Z8_SYSTEM_READY, v);
        assert(((w >> SAF_STATE_PHOTO_SHIFT) & SAF_DOMAIN_MASK) == (SAF_PHOTO_STOCK_MASK | dyn_bit[i]));
        assert((w & (1u << SAF_STATE_PHOTO_DYN_BIT)) != 0u);
        assert((w & (1u << SAF_STATE_ANY_DYN_BIT)) != 0u);
    }

    /* Disable every stock Photo mode individually and all together. */
    const unsigned p_stock_idx[6] = {
        SAF_VAL_PHOTO_WIDE_S, SAF_VAL_PHOTO_WIDE_L, SAF_VAL_PHOTO_C1,
        SAF_VAL_PHOTO_C2, SAF_VAL_PHOTO_3D, SAF_VAL_PHOTO_AUTO
    };
    const uint32_t p_stock_bit[6] = {
        SAF_BIT_WIDE_S, SAF_BIT_WIDE_L, SAF_BIT_C1,
        SAF_BIT_C2, SAF_BIT_3D, SAF_BIT_AUTO
    };
    for (unsigned i = 0; i < 6; i++) {
        memset(v, 0, sizeof(v));
        v[SAF_VAL_ENABLE] = 1u;
        v[p_stock_idx[i]] = 1u; /* ON_OFF: 1 = Off */
        w = z8_subject_af_pack_state(Z8_SYSTEM_READY, v);
        assert(((w >> SAF_STATE_PHOTO_SHIFT) & SAF_DOMAIN_MASK) == (SAF_PHOTO_STOCK_MASK & ~p_stock_bit[i]));
    }
    memset(v, 0, sizeof(v));
    v[SAF_VAL_ENABLE] = 1u;
    for (unsigned i = 0; i < 6; i++) v[p_stock_idx[i]] = 1u;
    w = z8_subject_af_pack_state(Z8_SYSTEM_READY, v);
    assert(((w >> SAF_STATE_PHOTO_SHIFT) & SAF_DOMAIN_MASK) == 0u);

    /* Disable every stock Video mode individually and all together. */
    const unsigned v_stock_idx[6] = {
        SAF_VAL_VIDEO_WIDE_S, SAF_VAL_VIDEO_WIDE_L, SAF_VAL_VIDEO_C1,
        SAF_VAL_VIDEO_C2, SAF_VAL_VIDEO_TRACK, SAF_VAL_VIDEO_AUTO
    };
    const uint32_t v_stock_bit[6] = {
        SAF_BIT_WIDE_S, SAF_BIT_WIDE_L, SAF_BIT_C1,
        SAF_BIT_C2, SAF_BIT_TRACK, SAF_BIT_AUTO
    };
    for (unsigned i = 0; i < 6; i++) {
        memset(v, 0, sizeof(v));
        v[SAF_VAL_ENABLE] = 1u;
        v[v_stock_idx[i]] = 1u;
        w = z8_subject_af_pack_state(Z8_SYSTEM_READY, v);
        assert(((w >> SAF_STATE_VIDEO_SHIFT) & SAF_DOMAIN_MASK) == (SAF_VIDEO_STOCK_MASK & ~v_stock_bit[i]));
    }
    memset(v, 0, sizeof(v));
    v[SAF_VAL_ENABLE] = 1u;
    for (unsigned i = 0; i < 6; i++) v[v_stock_idx[i]] = 1u;
    w = z8_subject_af_pack_state(Z8_SYSTEM_READY, v);
    assert(((w >> SAF_STATE_VIDEO_SHIFT) & SAF_DOMAIN_MASK) == 0u);
}

static void test_apply_tick_and_exports(void)
{
    uint8_t v[Z8_FEATURE_VALUES] = {0};
    z8_subject_af_state = 0u;
    g_prev_state = 0u;
    g_refresh_pending = 0u;
    g_eff_calls = g_set_calls = 0u;

    /* Initial ready apply with enable=1 + Photo Single + Dyn-M */
    g_host_sys_state = Z8_SYSTEM_READY;
    v[SAF_VAL_ENABLE] = 1u;
    v[SAF_VAL_PHOTO_SINGLE] = 1u;
    v[SAF_VAL_PHOTO_DYN_M] = 1u;
    z8_subject_af_apply(v);

    /* GUI thread must NOT call stock refresh synchronously. */
    assert(g_eff_calls == 0u && g_set_calls == 0u);
    assert(g_refresh_pending == 1u);

    /* Worker tick flushes both Photo (0x0600069A) and Video (0x06001254) + 0x040021F6 once. */
    z8_subject_af_tick();
    assert(g_eff_calls == 1u && g_eff_last_id == SAF_SETTING_EFFECTIVE_SUBJECT);
    assert(g_set_calls == 1u && g_set_last_count == 2u);
    assert(g_set_last_ids[0] == SAF_SETTING_PHOTO_SUBJECT);
    assert(g_set_last_ids[1] == SAF_SETTING_VIDEO_SUBJECT);

    /* Second tick with no change does nothing. */
    z8_subject_af_tick();
    assert(g_eff_calls == 1u && g_set_calls == 1u);

    /* Exports respect live Dynamic S/M/L size! */
    g_host_dyn_size = 0u; /* S: disabled */
    assert(z8_subject_af_photo_areas() == Z8_SUBJECT_AF_AREA_SINGLE);
    g_host_dyn_size = 1u; /* M: enabled */
    assert(z8_subject_af_photo_areas() == (Z8_SUBJECT_AF_AREA_SINGLE | Z8_SUBJECT_AF_AREA_DYNAMIC));
    g_host_dyn_size = 2u; /* L: disabled */
    assert(z8_subject_af_photo_areas() == Z8_SUBJECT_AF_AREA_SINGLE);
    g_host_dyn_size = 99u; /* out-of-range: safe */
    assert(z8_subject_af_photo_areas() == Z8_SUBJECT_AF_AREA_SINGLE);

    /* Safe Bypass immediately zeroes state and flushes stock refresh. */
    g_host_sys_state = Z8_SYSTEM_STOCK;
    z8_subject_af_apply(v);
    assert(z8_subject_af_state == 0u);
    assert(subject_af_photo_mask() == 0u);
    assert(z8_subject_af_photo_areas() == 0u);
    assert(g_eff_calls == 2u && g_set_calls == 2u);

    /* Simulate Dekker TOCTOU race: z8_system_state() returns READY on entry,
     * then worker flips g_system -> Z8_SYSTEM_STOCK before post-store re-check. */
    g_host_sys_state = Z8_SYSTEM_READY;
    g_host_sys_race_flip = 1u;
    z8_subject_af_apply(v);
    assert(z8_subject_af_state == 0u);
    assert(g_prev_state == 0u);
    assert(g_refresh_pending == 1u);
    assert(z8_subject_af_photo_areas() == 0u);
    assert(z8_subject_af_area_blocked(0u, 3u) == 0u);
    assert(z8_subject_af_area_blocked(1u, 3u) == 0u);

    /* Area blocking export: only blocks stock-enabled areas explicitly turned OFF. */
    g_host_sys_state = Z8_SYSTEM_READY;
    memset(v, 0, sizeof(v));
    v[SAF_VAL_ENABLE] = 1u;
    v[SAF_VAL_PHOTO_WIDE_S] = 1u;  /* disable Photo Wide-S */
    v[SAF_VAL_PHOTO_3D] = 1u;      /* disable Photo 3D */
    v[SAF_VAL_VIDEO_TRACK] = 1u;   /* disable Video Subject-tracking */
    v[SAF_VAL_VIDEO_AUTO] = 1u;    /* disable Video Auto */
    z8_subject_af_apply(v);
    assert(z8_subject_af_area_blocked(0u, 3u) == 1u);   /* Photo Wide-S blocked */
    assert(z8_subject_af_area_blocked(0u, 4u) == 0u);   /* Photo Wide-L allowed */
    assert(z8_subject_af_area_blocked(0u, 5u) == 1u);   /* Photo 3D blocked */
    assert(z8_subject_af_area_blocked(0u, 6u) == 0u);   /* Photo Auto allowed */
    assert(z8_subject_af_area_blocked(0u, 11u) == 0u);  /* Video-only enum ignored in Photo */
    assert(z8_subject_af_area_blocked(0u, 12u) == 0u);  /* Photo C1 allowed */
    assert(z8_subject_af_area_blocked(0u, 13u) == 0u);  /* Photo C2 allowed */
    assert(z8_subject_af_area_blocked(0u, 0u) == 0u);   /* Pinpoint never blocked */
    assert(z8_subject_af_area_blocked(0u, 1u) == 0u);   /* Single handled by photo_areas */
    assert(z8_subject_af_area_blocked(0u, 2u) == 0u);   /* Dynamic handled by photo_areas */
    assert(z8_subject_af_area_blocked(1u, 3u) == 0u);   /* Video Wide-S allowed */
    assert(z8_subject_af_area_blocked(1u, 5u) == 0u);   /* Photo-only 3D ignored in Video */
    assert(z8_subject_af_area_blocked(1u, 11u) == 1u);  /* Video Track blocked */
    assert(z8_subject_af_area_blocked(1u, 6u) == 1u);   /* Video Auto blocked */

    /* Turning master Enable Off restores 0 (unblocked) everywhere. */
    v[SAF_VAL_ENABLE] = 0u;
    z8_subject_af_apply(v);
    assert(z8_subject_af_area_blocked(0u, 3u) == 0u);
    assert(z8_subject_af_area_blocked(1u, 11u) == 0u);
}

static void test_show_callbacks(void)
{
    uint8_t v[Z8_FEATURE_VALUES] = {0};
    char buf[Z8_FEATURE_TEXT];

    z8_subject_af_show_root(v, buf);
    assert(strcmp(buf, "Off") == 0);
    z8_subject_af_show_photo(v, buf);
    assert(strcmp(buf, "Off 6/10") == 0);
    z8_subject_af_show_video(v, buf);
    assert(strcmp(buf, "Off 6/7") == 0);

    v[SAF_VAL_ENABLE] = 1u;
    z8_subject_af_show_root(v, buf);
    assert(strcmp(buf, "On") == 0);
    z8_subject_af_show_photo(v, buf);
    assert(strcmp(buf, "6/10") == 0);
    z8_subject_af_show_video(v, buf);
    assert(strcmp(buf, "6/7") == 0);

    v[SAF_VAL_PHOTO_SINGLE] = 1u;
    v[SAF_VAL_PHOTO_DYN_S] = 1u;
    v[SAF_VAL_VIDEO_AUTO] = 1u; /* disabled */
    z8_subject_af_show_root(v, buf);
    assert(strcmp(buf, "On") == 0);
    z8_subject_af_show_photo(v, buf);
    assert(strcmp(buf, "8/10") == 0);
    z8_subject_af_show_video(v, buf);
    assert(strcmp(buf, "5/7") == 0);
}

int main(void)
{
    test_pack_state_truth_table();
    test_apply_tick_and_exports();
    test_show_callbacks();
    puts("test_subject_af_host: ALL PASSED");
    return 0;
}
