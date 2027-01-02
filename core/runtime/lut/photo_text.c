/* SPDX-License-Identifier: GPL-3.0-only */
/* The dial and the optional browser share the Nikon text lookup. */
#include "photo_text.h"

/* Dynamic Row 47 / Page 0x5D6 disabled & master-off labels (Pure-EL1, Stage 3 audited). */
static const Labels4 k_title_mod_disabled =
    LABEL4("Select LUT (Off)",
           "选择 LUT (未启用)",
           "選擇 LUT (未啟用)",
           "LUT 選択 (無効)");
static const Labels4 k_help_mod_disabled =
    LABEL4("Insert card with FWEXT/ or check Setup > Z8 Extensions.",
           "请插入含 FWEXT 目录的卡，或在 设定 > Z8 扩展设置 中查看。",
           "請插入含 FWEXT 目錄的卡，或在 設定 > Z8 擴展設定 中查看。",
           "セットアップ > Z8 拡張設定を確認してください。");
static const Labels4 k_title_master_off =
    LABEL4("Select LUT (Off)",
           "选择 LUT (已关闭)",
           "選擇 LUT (已關閉)",
           "LUT 選択 (OFF)");
static const Labels4 k_help_master_off =
    LABEL4("LUT unavailable: off or burst >10 fps.",
           "LUT 不可用：未开启或连拍高于 10 fps。",
           "LUT 不可用：未開啟或連拍高於 10 fps。",
           "LUT 無効: OFF または 10 fps 超。");
int v71r7_photo_menu_lookup_text(int32_t language, uint32_t text_id,
                                 const uint16_t **text_out, uint32_t *bytes_out) {
    if (!text_out || !bytes_out) return 0;
    uint32_t index = text_id - PHOTO_FIRST_TEXT;
    if (index >= (uint32_t)(sizeof(k_labels) / sizeof(k_labels[0]))) return 0;
    const Labels4 *lbl = &k_labels[index];
    uint32_t dis = lut_ui_disabled_mode();
    if (text_id == 0x1F42u || text_id == 0x1F43u)
        photo_ui_parent_lut_row_disable(dis == 3u ? 1u : 0u);
    if (dis == 1u) {
        if (text_id == 0x1F42u) lbl = &k_title_mod_disabled;
        else if (text_id == 0x1F43u) lbl = &k_help_mod_disabled;
    } else if (dis >= 2u) {
        if (text_id == 0x1F42u) lbl = &k_title_master_off;
        else if (text_id == 0x1F43u) lbl = &k_help_master_off;
    }
    const uint16_t *s = select_locale(lbl, (uint32_t)language);
    uint32_t n = 0;
    while (s[n]) ++n;
    *text_out = s;
    *bytes_out = n * (uint32_t)sizeof(uint16_t);
    return 1;
}

uint32_t photo_text_lookup(int32_t language, int32_t id, const uint16_t **text, uint32_t *bytes) {
    if (id < (int32_t)PHOTO_FIRST_TEXT || id >= (int32_t)PHOTO_TEXT_END) return FX_ARGUMENT;
    return v71r7_photo_menu_lookup_text(language, (uint32_t)id, text, bytes) ? FX_OK : FX_ARGUMENT;
}

int v71r7_photo_menu_resolve_text(uint32_t text_id, uint16_t *dst_utf16, uint32_t max_chars) {
    if (!dst_utf16 || max_chars == 0u) return -1;
    const uint16_t *src = NULL;
    uint32_t bytes = 0u;
    uint32_t lang = ui_get_language(photo_menu_ctx());
    if (!v71r7_photo_menu_lookup_text((int32_t)lang, text_id, &src, &bytes)) return -1;
    uint32_t chars = bytes / (uint32_t)sizeof(uint16_t);
    if (chars >= max_chars) chars = max_chars - 1u;
    for (uint32_t i = 0; i < chars; ++i) dst_utf16[i] = src[i];
    dst_utf16[chars] = 0u;
    return (int)chars;
}
