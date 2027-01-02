/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef Z8_LUT_PHOTO_TEXT_H
#define Z8_LUT_PHOTO_TEXT_H
#include "photo_menu.h"

typedef struct {
    const uint16_t *en;
    const uint16_t *sc;
    const uint16_t *tc;
    const uint16_t *ja;
} Labels4;

#define WIDE(text) ((const uint16_t *)u##text)
#define LABEL4(en_s, sc_s, tc_s, ja_s) \
    { WIDE(en_s), WIDE(sc_s), WIDE(tc_s), WIDE(ja_s) }

static const Labels4 k_labels[] = {
    /* 0x1F40 (reserved) */
    LABEL4("Continuous shooting speed",
           "连拍速度",
           "連拍速度",
           "連続撮影速度"),
    /* 0x1F41 (reserved) */
    LABEL4("Set C30 and C120 shooting speeds.",
           "设置 C30 和 C120 的连拍速度。",
           "設定 C30 與 C120 的連拍速度。",
           "C30/C120 の連続撮影速度を設定します。"),
    /* 0x1F42 (Photo Shooting Menu Row 47 title + Page 0x5D6 header) */
    LABEL4("Select LUT",
           "选择 LUT",
           "選擇 LUT",
           "LUT 選択"),
    /* 0x1F43 (Photo Shooting Menu Row 47 help text) */
    LABEL4("Choose a LUT for the rear display and JPEG photos.",
           "选择用于显示屏和 JPEG 照片的 LUT。",
           "選擇用於顯示螢幕與 JPEG 照片的 LUT。",
           "モニター表示と JPEG 画像に適用する LUT を選びます。"),
    /* 0x1F44 (reserved) */
    LABEL4("Continuous shooting speed",
           "连拍速度",
           "連拍速度",
           "連続撮影速度"),
    /* 0x1F45 (reserved) */
    LABEL4("C30 shooting speed",
           "C30 连拍速度",
           "C30 連拍速度",
           "C30 連続撮影速度"),
    /* 0x1F46 (reserved) */
    LABEL4("C120 shooting speed",
           "C120 连拍速度",
           "C120 連拍速度",
           "C120 連続撮影速度"),
    /* 0x1F47 (Page 0x5D6 Row 0: clear / Off) */
    LABEL4("Off",
           "无LUT",
           "無LUT",
           "OFF"),
    /* 0x1F48 (Page 0x5D6 Row 21: Previous page) */
    LABEL4("Prev",
           "上一页",
           "上一頁",
           "前へ"),
    /* 0x1F49 (Page 0x5D6 Row 22: Next page) */
    LABEL4("Next",
           "下一页",
           "下一頁",
           "次へ"),
    /* 0x1F4A (Dynamic placeholder / empty) */
    LABEL4("", "", "", "")
};
_Static_assert(sizeof(k_labels) / sizeof(k_labels[0]) == PHOTO_TEXT_END - PHOTO_FIRST_TEXT,
               "published text ID count");

/* 0 = enabled, 1 = module disabled, 2 = master off, 3 = burst speed >10 fps */
static inline uint32_t lut_ui_disabled_mode(void) {
    if (!v71r7_lut_is_module_loaded()) return 1u;
    if (!v71r7_lut_effective_master_on()) return 2u;
    if (!v71r7_lut_cont_speed_allowed()) return 3u;
    return 0u;
}

static inline const uint16_t *select_locale(const Labels4 *label, uint32_t language) {
    if (language == PHOTO_LANG_ZH_CN) return label->sc;
    if (language == PHOTO_LANG_ZH_TW) return label->tc;
    if (language == PHOTO_LANG_JA)    return label->ja;
    return label->en;
}

/* ============================================================================
 * 2. Platform Abstraction Wrappers (direct ROM calls on EL1, mockable on Host)
 * ============================================================================ */
static inline uint32_t ui_get_language(PhotoMenuCtx *ctx) {
#ifdef V71R7_HOST_TEST
    if (ctx && ctx->plat && ctx->plat->get_language)
        return ctx->plat->get_language(ctx->plat->user);
    return PHOTO_LANG_EN;
#else
    (void)ctx;
    return ((uint32_t (*)(void))(uintptr_t)UINT64_C(0x4032db54))();
#endif
}

#endif
