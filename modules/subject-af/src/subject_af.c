/* SPDX-License-Identifier: GPL-3.0-only */
#include "subject_af_fw.h"
#include "z8_features.h"
#include "z8_subject_af.h"

/* Zero-initialized .bss state read atomically by mid-function trampolines.
 * Starts at 0 (Z8_SYSTEM_STARTING) and returns to 0 on Safe Bypass or Off. */
uint32_t z8_subject_af_state;

static uint32_t g_prev_state;
static uint32_t g_refresh_pending;

static uint32_t photo_mask_from(const uint8_t *v)
{
    uint32_t flip =
        ((uint32_t)(v[SAF_VAL_PHOTO_SINGLE] & 1u) << 0) |
        ((uint32_t)(v[SAF_VAL_PHOTO_DYN_S]  & 1u) << 1) |
        ((uint32_t)(v[SAF_VAL_PHOTO_DYN_M]  & 1u) << 2) |
        ((uint32_t)(v[SAF_VAL_PHOTO_DYN_L]  & 1u) << 3) |
        ((uint32_t)(v[SAF_VAL_PHOTO_WIDE_S] & 1u) << 4) |
        ((uint32_t)(v[SAF_VAL_PHOTO_WIDE_L] & 1u) << 5) |
        ((uint32_t)(v[SAF_VAL_PHOTO_C1]     & 1u) << 6) |
        ((uint32_t)(v[SAF_VAL_PHOTO_C2]     & 1u) << 7) |
        ((uint32_t)(v[SAF_VAL_PHOTO_3D]     & 1u) << 8) |
        ((uint32_t)(v[SAF_VAL_PHOTO_AUTO]   & 1u) << 10);
    return SAF_PHOTO_STOCK_MASK ^ flip;
}

static uint32_t video_mask_from(const uint8_t *v)
{
    uint32_t flip =
        ((uint32_t)(v[SAF_VAL_VIDEO_SINGLE] & 1u) << 0) |
        ((uint32_t)(v[SAF_VAL_VIDEO_WIDE_S] & 1u) << 4) |
        ((uint32_t)(v[SAF_VAL_VIDEO_WIDE_L] & 1u) << 5) |
        ((uint32_t)(v[SAF_VAL_VIDEO_C1]     & 1u) << 6) |
        ((uint32_t)(v[SAF_VAL_VIDEO_C2]     & 1u) << 7) |
        ((uint32_t)(v[SAF_VAL_VIDEO_TRACK]  & 1u) << 9) |
        ((uint32_t)(v[SAF_VAL_VIDEO_AUTO]   & 1u) << 10);
    return SAF_VIDEO_STOCK_MASK ^ flip;
}

uint32_t z8_subject_af_pack_state(uint32_t system_state, const uint8_t *values)
{
    if (system_state != Z8_SYSTEM_READY || !values || !values[SAF_VAL_ENABLE])
        return 0u;

    uint32_t pm = photo_mask_from(values);
    uint32_t vm = video_mask_from(values);
    uint32_t word = (1u << SAF_STATE_ACTIVE_BIT) |
                    (pm << SAF_STATE_PHOTO_SHIFT) |
                    (vm << SAF_STATE_VIDEO_SHIFT);
    if (pm & SAF_BIT_SINGLE)
        word |= (1u << SAF_STATE_PHOTO_SINGLE_BIT) | (1u << SAF_STATE_ANY_SINGLE_BIT);
    if (pm & SAF_BIT_DYN_ANY)
        word |= (1u << SAF_STATE_PHOTO_DYN_BIT) | (1u << SAF_STATE_ANY_DYN_BIT);
    if (vm & SAF_BIT_SINGLE)
        word |= (1u << SAF_STATE_VIDEO_SINGLE_BIT) | (1u << SAF_STATE_ANY_SINGLE_BIT);
    return word;
}

static void notify_stock_subject_refresh(void)
{
    const uint32_t eff_id = SAF_SETTING_EFFECTIVE_SUBJECT;
    const uint32_t subj_ids[2] = {
        SAF_SETTING_PHOTO_SUBJECT,
        SAF_SETTING_VIDEO_SUBJECT
    };
    z8_saf_stock_effective_changed(1u, &eff_id, 0u);
    z8_saf_stock_settings_changed(2u, subj_ids);
}

void z8_subject_af_apply(const uint8_t *values)
{
    uint32_t sys = z8_system_state();
    uint32_t word = z8_subject_af_pack_state(sys, values);

    __atomic_store_n(&z8_subject_af_state, word, __ATOMIC_SEQ_CST);
    /* Close Dekker TOCTOU window with worker-thread z8_features_off():
     * if Safe Bypass landed while this UI call was computing word, re-zero now. */
    if (word && z8_system_state() != Z8_SYSTEM_READY) {
        word = 0u;
        __atomic_store_n(&z8_subject_af_state, 0u, __ATOMIC_SEQ_CST);
        __atomic_store_n(&g_prev_state, 0u, __ATOMIC_RELEASE);
        __atomic_store_n(&g_refresh_pending, 1u, __ATOMIC_RELEASE);
        return;
    }
    if (word != __atomic_load_n(&g_prev_state, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&g_prev_state, word, __ATOMIC_RELEASE);
        if (sys == Z8_SYSTEM_READY) {
            __atomic_store_n(&g_refresh_pending, 1u, __ATOMIC_RELEASE);
        } else if (sys == Z8_SYSTEM_STOCK) {
            /* Safe Bypass transition runs on the worker thread: flush now so
             * stock effective subject type (0x040021F6) returns immediately. */
            __atomic_store_n(&g_refresh_pending, 0u, __ATOMIC_RELEASE);
            notify_stock_subject_refresh();
        }
    }
}

void z8_subject_af_tick(void)
{
    if (__atomic_exchange_n(&g_refresh_pending, 0u, __ATOMIC_ACQ_REL))
        notify_stock_subject_refresh();
}

static uint32_t count_bits11(uint32_t mask)
{
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < 11u; i++)
        n += (mask >> i) & 1u;
    return n;
}

static uint32_t append_str(char *dst, uint32_t pos, uint32_t cap, const char *s)
{
    while (*s && pos + 1u < cap)
        dst[pos++] = *s++;
    dst[pos] = '\0';
    return pos;
}

static uint32_t append_u32(char *dst, uint32_t pos, uint32_t cap, uint32_t v)
{
    if (v >= 10u && pos + 1u < cap)
        dst[pos++] = (char)('0' + (v / 10u));
    if (pos + 1u < cap)
        dst[pos++] = (char)('0' + (v % 10u));
    dst[pos] = '\0';
    return pos;
}

void z8_subject_af_show_root(const uint8_t *values, char out[Z8_FEATURE_TEXT])
{
    (void)append_str(out, 0u, Z8_FEATURE_TEXT,
                     (values && values[SAF_VAL_ENABLE]) ? "On" : "Off");
}

void z8_subject_af_show_photo(const uint8_t *values, char out[Z8_FEATURE_TEXT])
{
    uint32_t on = values ? count_bits11(photo_mask_from(values)) : 6u;
    uint32_t pos = 0u;
    if (!values || !values[SAF_VAL_ENABLE])
        pos = append_str(out, pos, Z8_FEATURE_TEXT, "Off ");
    pos = append_u32(out, pos, Z8_FEATURE_TEXT, on);
    (void)append_str(out, pos, Z8_FEATURE_TEXT, "/10");
}

void z8_subject_af_show_video(const uint8_t *values, char out[Z8_FEATURE_TEXT])
{
    uint32_t on = values ? count_bits11(video_mask_from(values)) : 6u;
    uint32_t pos = 0u;
    if (!values || !values[SAF_VAL_ENABLE])
        pos = append_str(out, pos, Z8_FEATURE_TEXT, "Off ");
    pos = append_u32(out, pos, Z8_FEATURE_TEXT, on);
    (void)append_str(out, pos, Z8_FEATURE_TEXT, "/7");
}

static uint32_t read_photo_dyn_size(void)
{
#ifdef Z8_SUBJECT_AF_HOST_TEST
    extern uint32_t z8_saf_host_dyn_size(void);
    return z8_saf_host_dyn_size();
#else
    return *(const volatile uint32_t *)(uintptr_t)SAF_PHOTO_DYN_SIZE_VA;
#endif
}

static uint32_t subject_af_photo_mask(void)
{
    uint32_t state = __atomic_load_n(&z8_subject_af_state, __ATOMIC_ACQUIRE);
    if (!(state & (1u << SAF_STATE_ACTIVE_BIT)))
        return 0u;
    return (state >> SAF_STATE_PHOTO_SHIFT) & SAF_DOMAIN_MASK;
}

uint32_t z8_subject_af_photo_areas(void)
{
    uint32_t mask = subject_af_photo_mask();
    if (!mask)
        return 0u;
    uint32_t areas = 0u;
    if (mask & SAF_BIT_SINGLE)
        areas |= Z8_SUBJECT_AF_AREA_SINGLE;
    if (mask & SAF_BIT_DYN_ANY) {
        uint32_t sz = read_photo_dyn_size();
        if (sz <= 2u && (mask & (SAF_BIT_DYN_S << sz)))
            areas |= Z8_SUBJECT_AF_AREA_DYNAMIC;
    }
    return areas;
}

uint32_t z8_subject_af_area_blocked(uint32_t is_video, uint32_t area)
{
    uint32_t state = __atomic_load_n(&z8_subject_af_state, __ATOMIC_ACQUIRE);
    if (!(state & (1u << SAF_STATE_ACTIVE_BIT)))
        return 0u;
    uint32_t mask = (state >> (is_video ? SAF_STATE_VIDEO_SHIFT : SAF_STATE_PHOTO_SHIFT)) & SAF_DOMAIN_MASK;
    uint32_t bit = 0u;
    switch (area) {
    case 3u:  bit = SAF_BIT_WIDE_S; break;
    case 4u:  bit = SAF_BIT_WIDE_L; break;
    case 5u:  bit = is_video ? 0u : SAF_BIT_3D; break;
    case 6u:  bit = SAF_BIT_AUTO;   break;
    case 11u: bit = is_video ? SAF_BIT_TRACK : 0u; break;
    case 12u: bit = SAF_BIT_C1;     break;
    case 13u: bit = SAF_BIT_C2;     break;
    default:  return 0u;
    }
    return (bit && !(mask & bit)) ? 1u : 0u;
}
