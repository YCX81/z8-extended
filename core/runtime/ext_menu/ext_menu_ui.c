/* SPDX-License-Identifier: GPL-3.0-only */
#if defined(Z8_UI_LVGL) && Z8_UI_LVGL && !defined(Z8_MENU_SIM)
#include "ext_menu_lvgl.inc"
#else
/* SPDX-License-Identifier: GPL-3.0-only
 * Nikon Z8 C3.11 Native Pure-EL1 Setup Menu UI Controller (Page 0x5D5).
 *
 * ZERO-GLOBAL, STRICT SCALAR (-mgeneral-regs-only, 0 FP/NEON, 0 .data/.bss).
 * Follows the proven native Nikon page lifecycle from photo_ui.c:
 *   - Setup Menu (Page 0x297) Row 0 ("Z8 Extensions / Z8 扩展设置") -> Page 0x5D5.
 *   - Nikon list navigation, switches and option lists.
 *   - 4-language UTF-16LE (EN, zh-CN, zh-TW, JA), 100% audited for 0 missing glyphs
 *     against Stage 3 CJK fonts by gen_ext_menu_tables.py!
 *   - ZERO card I/O on GUI thread; every toggle applies instantaneously in EL1 and
 *     marks a deferred save bit for CPU2 prio-30 worker ext_cfg.c.
 */
#include "ext_menu.h"
#include "z8_features.h"
#include "../../ui/z8_views.h"
#if defined(Z8_MENU_SIM) || defined(Z8_UI_PLUGIN_MANAGER)
#define EXT_PRESENT_TABLES 1
#include "ext_menu_text.h"
#endif
#if !defined(V71R7_HOST_TEST) || defined(Z8_MENU_SIM)
#include "z8_display_menu.h"
_Static_assert(sizeof(FxNativePage) == 96u, "C3.11 page stride");
#endif
#include "z8_voice_prompt.h"
#include "z8_face_vault.h"
#include "z8_p0_ux_bridge.h"
#include "z8_faceprio_abi.h"
#include "z8_subject_policy_abi.h"
#include "z8_subject_policy_v2_abi.h"
#include "z8_af_b1_abi.h"
#include <string.h>

#if defined(__aarch64__) && !defined(V71R7_HOST_TEST)
#define ENROLL_WIRE_SECTION __attribute__((section(".enroll_ux.wire"), noinline))
#else
#define ENROLL_WIRE_SECTION
#endif

#ifdef Z8_MENU_SIM
#include "menu_sim.h"
#else
#define FN(address, type) ((type)(uintptr_t)UINT64_C(address))
#define ADDR(address) UINT64_C(address)
#endif
#define PHOTO_VIDEO_SW_VA         ADDR(0xA03BD062C)
#define PHOTO_VIDEO_LEVER_VA      ADDR(0xA03D7C94C)

static inline int ext_is_video_mode(void) {
    return (*(const volatile uint32_t *)(uintptr_t)PHOTO_VIDEO_SW_VA != 0u ||
            *(const volatile uint32_t *)(uintptr_t)PHOTO_VIDEO_LEVER_VA != 0u) ? 1 : 0;
}
#define ROM_PLAY_ALLOWED          FN(0x403ac964, uint32_t (*)(void))
#define ROM_EXIT_MENU_TO_PLAYBACK FN(0x403b1bb0, void (*)(void))
#define ROM_EXIT_MENU_TO_LV       FN(0x403b1c1c, void (*)(void))
#define ROM_CURRENT_PAGE      FN(0x403dbdb4, void *(*)(void))
#define ROM_FIND_WIDGET       FN(0x4039e810, void *(*)(uint32_t, void *))
#define ROM_FIND_CHILD        FN(0x4050a6f0, void *(*)(void *, uint32_t, uint32_t))
#define ROM_DRAW_FENCE        FN(0x402e76d4, void (*)(void))
#define ROM_DIRTY             FN(0x403f62b4, void (*)(void *, uint32_t))
#define ROM_DYNAMIC           FN(0x403f621c, void (*)(void *, uint32_t))
#define ROM_WIDGET_ATTR       FN(0x403f6254, void (*)(void *, uint32_t, uint32_t))
#define ROM_SET_WIDE          FN(0x403f2a58, void (*)(const uint16_t *, uint32_t, uint32_t))
#define ROM_BIND_TEXT         FN(0x4031e178, int (*)(void *, uint32_t, uint32_t))
#define ROM_LANGUAGE          FN(0x4032db54, uint32_t (*)(void))
#define ROM_TEXT_FONT         FN(0x4032e19c, uint32_t (*)(uint32_t, uint32_t))
#define ROM_HELP_LAYOUT       FN(0x403b0c90, void (*)(void *))
#define ROM_ALIGN             FN(0x403f19c4, void (*)(void *, uint32_t))
#define ROM_SWITCH            FN(0x405121e4, void (*)(void *, uint32_t))
#define ROM_TOUCH             FN(0x403f6298, void (*)(void *, uint32_t))
#define ROM_ROW_COUNT         FN(0x403afed4, uint32_t (*)(void *))
#define ROM_ITEM_GRAY         FN(0x403b1a5c, void (*)(void *, uint32_t, uint32_t))
#define ROM_ROW_DISABLE       FN(0x403b1ed0, void (*)(void *, uint32_t, uint32_t))
#define ROM_ROW_FOCUS         FN(0x403aff78, void (*)(void *, uint32_t, uint32_t))
#define ROM_ROW_DRAW          ADDR(0x4031f060)
#define ROM_LIST_LAYOUT       FN(0x403ae874, void (*)(void *))
#define ROM_VIEW_LAYOUT       FN(0x403aeb38, void (*)(void *))
#define ROM_SCROLLBAR         FN(0x403aec24, void (*)(void *))
#define ROM_END_BAR_LAYOUT    FN(0x403aed8c, void (*)(void *))
#define ROM_BOUNCE_CANCEL     FN(0x403d8864, void (*)(void *, uint32_t))
#define ROM_RECT              FN(0x4031e2a8, void (*)(void *, const int16_t *))
#define ROM_VIEW_ID           FN(0x403f0db8, uint32_t (*)(uint32_t))
#define ROM_VIEW_SET          FN(0x4039ecc4, void (*)(uint32_t, const int16_t *))
#define ROM_VIEW_RECT         FN(0x4039ed6c, void (*)(uint32_t, int16_t *))
#define ROM_MARK              FN(0x4039e848, void (*)(void *, uintptr_t))
#define ROM_REDRAW            FN(0x403efed8, void (*)(uintptr_t, uint32_t, uint32_t))
#define ROM_TIMER_START       FN(0x403d7084, int (*)(uint32_t, uint32_t, void (*)(void)))
#define ROM_TIMER_CANCEL      FN(0x403d7144, void (*)(uint32_t))
#define ROM_STOCK_BACK_ACTION FN(0x403b1ba4, void (*)(void *))
#define ROM_HEAP_ALLOC        FN(0x40d2c408, void *(*)(uint32_t, uint32_t))

enum {
    /* Must be strictly < UI_STAY (0x68c) because Nikon's target dispatcher 0x403af53c
     * executes `cmp w22(#0x68c), w20; b.ls return` and silently drops any target >= 0x68c!
     * Group 2 only uses 0x001..0x5d6 (0x5d7..0x68b belong to Group 5), so (group=2, id=0x68b)
     * is 100% free and intercepted cleanly by ext_menu_page_lookup. */
    FACE_NOTICE_PAGE = 0x68bu,
    FACE_NOTICE_TEXT = 0x1f5du,
    TIMER_SLOT     = 0x1au,
    TITLE_WIDGET   = 0x1400u,
    END_BAR_ITEM   = 0x4ba3u,
    VALUE_CHILD    = 0x4ba7u,
    TEXT_BASE      = 0xfcu,
    ARROW_CHILD    = 0x4ba8u,
    TITLE_SLOT     = 2u * EXT_CHILD_ROWS,
    FONT_FILE      = 0x207u,
    FONT_WIDE      = 0x21fu,
    UI_LEFT        = 0x285u,
    UI_TOUCH_BACK  = 0x2a0u,
    UI_STAY        = 0x68cu
};

/* Stable logical keys 0..7 match bits 0..7 of the compiled mask. Help,
 * touch and button actions all use the same keys, even after a row is removed. */
/* The AF settings page also hosts the independent bird switch. */
#if defined(Z8_BIRD_AF) && defined(Z8_NO_AI_AF)
#define EXT_ROOT_MASK        ((Z8_COMPILED_MODULES & 0xffu) | (1u << 7))
#else
#define EXT_ROOT_MASK        (Z8_COMPILED_MODULES & 0xffu)
#endif
#define EXT_FIXED_COUNT      ((uint32_t)__builtin_popcount(EXT_ROOT_MASK))
#define EXT_ROOT_FEATURES    8u
#define EXT_ROOT_DIAG_ROW    (EXT_ROOT_FEATURES + z8_feature_menus)
#define EXT_DIRECT_COUNT     (EXT_CHILD_ROWS - EXT_FIXED_COUNT - 1u)
#define EXT_MORE_FIRST       (EXT_DIRECT_COUNT - 1u)
#define EXT_MORE_KEY         255u
#define EXT_HAS_MORE         (z8_feature_menus > EXT_DIRECT_COUNT)
#define EXT_ROOT_ROW_COUNT   (EXT_HAS_MORE ? EXT_CHILD_ROWS : EXT_FIXED_COUNT + z8_feature_menus + 1u)

static int module_list(uint32_t view) {
    return view == VIEW_ROOT || view == VIEW_MORE;
}

static uint32_t module_parent(uint32_t feature) {
    return EXT_HAS_MORE && feature >= EXT_MORE_FIRST ? VIEW_MORE : VIEW_ROOT;
}

/* ============================================================================
 * 1. Multilingual UTF-16LE String Table (100% pure .rodata, Stage 3 audited)
 * ============================================================================ */
typedef Z8Text ExtLabel4;

#define W(s) ((const uint16_t *)u##s)
#ifndef LABEL4
#define LABEL4(en_s, sc_s, tc_s, ja_s) { W(en_s), W(sc_s), W(tc_s), W(ja_s) }
#endif
#ifdef EXT_PRESENT_TABLES
#define MENU_SHARED
#else
#define MENU_SHARED static
#endif

static const ExtLabel4 k_title       = LABEL4("Z8 Extensions", "Z8 扩展设置", "Z8 擴展設定", "Z8 拡張設定");
static const ExtLabel4 k_help        = LABEL4("Choose a setting. Press ?\nfor help with the selected\nitem.",
                                              "选择要调整的设置。按 ?\n查看所选项目的说明。",
                                              "選擇要調整的設定。按 ?\n查看所選項目的說明。",
                                              "設定する項目を選びます。\n? で説明を表示します。");
static const ExtLabel4 k_empty       = LABEL4("", "", "", "");

/* Common values & labels */
static const ExtLabel4 k_on          = LABEL4("On", "开启", "開啟", "ON");
static const ExtLabel4 k_off         = LABEL4("Off", "关闭", "關閉", "OFF");
static const ExtLabel4 k_none        = LABEL4("None", "无", "無", "なし");
static const ExtLabel4 k_auto        = LABEL4("Auto", "自动", "自動", "オート");
static const ExtLabel4 k_small       = LABEL4("Small", "小", "小", "小");
static const ExtLabel4 k_medium      = LABEL4("Medium", "中", "中", "中");
static const ExtLabel4 k_large       = LABEL4("Large", "大", "大", "大");
static const ExtLabel4 k_sharp       = LABEL4("Sharp", "清晰", "清晰", "シャープ");
static const ExtLabel4 k_zf_exact    = LABEL4("Zf Exact", "Zf 原版", "Zf 原版", "Zf 標準");
static const ExtLabel4 k_weak        = LABEL4("Weak", "弱", "弱", "弱");
static const ExtLabel4 k_strong      = LABEL4("Strong", "强", "強", "強");

/* Root menu rows */
static const ExtLabel4 k_r_live      = LABEL4("Live Photo", "实况照片", "實況照片", "ライブフォト");
static const ExtLabel4 k_r_filmsim   = LABEL4("Film Sim / HDF", "胶片模拟 / HDF", "膠片模擬 / HDF", "フィルム / HDF");
static const ExtLabel4 k_r_lut       = LABEL4("3D LUT Grading", "3D LUT 调色", "3D LUT 調色", "3D LUT 調整");
static const ExtLabel4 k_r_c64       = LABEL4("C64 Slots", "C64 滤镜槽", "C64 濾鏡槽", "C64 枠");
static const ExtLabel4 k_r_portrait  = LABEL4("Portrait Video", "竖屏录像", "直拍錄影", "縦動画モード");
static const ExtLabel4 k_r_sq        = LABEL4("Slow & Quick (S&Q)", "慢与快动作 (S&Q)", "慢與快動作 (S&Q)", "スロー&クイック (S&Q)");
static const ExtLabel4 k_r_face      = LABEL4("Face priority", "人脸优先与注册", "人臉優先與註冊", "顔優先・登録");
static const ExtLabel4 k_r_afopt     = LABEL4("AF Strategy", "对焦策略", "對焦策略", "AF 方式");
static const ExtLabel4 k_r_diag      = LABEL4("Diagnostics & Reset", "诊断与恢复默认", "系統與恢復預設", "情報と初期化");

/* Safe bypass rows */
static const ExtLabel4 k_bp_dormant  = LABEL4("Extensions dormant (0 B)", "扩展已休眠 (0 占用)", "擴展已休眠 (0 佔用)", "全拡張は停止中 (0 B)");
static const ExtLabel4 k_bp_init_dir = LABEL4("Create FWEXT/ on Card", "在存储卡创建 FWEXT 目录", "在記憶卡建立 FWEXT 目錄", "カードに FWEXT 作成");
static const ExtLabel4 k_bp_rm_flag  = LABEL4("Delete SAFE.FLAG & restart", "删除卡上 SAFE.FLAG 后重启", "刪除卡上 SAFE.FLAG 後重啟", "SAFE.FLAG 削除後に再起動");

/* Live Photo sub-view */
static const ExtLabel4 k_lp_sw       = LABEL4("Live Photo", "实况照片", "實況照片", "ライブ撮影");
static const ExtLabel4 k_lp_fmt      = LABEL4("Live Format", "实况格式", "實況格式", "写真形式");
static const ExtLabel4 k_lp_fmt_dual = LABEL4("Dual output", "双格式输出", "雙格式輸出", "両形式で保存");
static const ExtLabel4 k_lp_mute     = LABEL4("Shutter Mute", "快门静音", "快門靜音", "シャッター静音");
static const ExtLabel4 k_lp_key      = LABEL4("Playback Key", "回放按键", "重播按鍵", "再生ボタン");
static const ExtLabel4 k_lp_store    = LABEL4("Live Folder", "实况存储位置", "實況儲存位置", "保存先フォルダ");
static const ExtLabel4 k_lp_st_100   = LABEL4("100LIVE_", "主卡 100LIVE_", "主卡 100LIVE_", "主カード 100LIVE_");
static const ExtLabel4 k_lp_st_leg   = LABEL4("Legacy LIVE\\", "兼容 LIVE\\", "相容 LIVE\\", "従来 LIVE\\");
static const ExtLabel4 k_lp_log      = LABEL4("Export Live Log", "导出实况诊断日志", "匯出實況記錄檔", "ログを出力");

/* FilmSim sub-view */
static const ExtLabel4 k_fs_style    = LABEL4("Film Grain", "胶片颗粒", "膠片顆粒", "グレイン効果");
static const ExtLabel4 k_fs_int      = LABEL4("Grain Strength", "颗粒强度", "顆粒強度", "グレイン強度");
static const ExtLabel4 k_fs_size     = LABEL4("Grain Size", "颗粒尺寸", "顆粒尺寸", "グレインサイズ");
static const ExtLabel4 k_fs_blur     = LABEL4("Grain Sharpness", "颗粒锐度", "顆粒銳度", "グレインシャープ");
static const ExtLabel4 k_fs_hdf      = LABEL4("Optical HDF", "光学柔焦 HDF", "光學柔焦 HDF", "HDF 効果");
static const ExtLabel4 k_fs_hdf_sty  = LABEL4("HDF Style", "光学柔焦风格", "光學柔焦風格", "HDF スタイル");
static const ExtLabel4 k_hdf_std     = LABEL4("Standard", "标准", "標準", "標準");
static const ExtLabel4 k_hdf_bm      = LABEL4("Black Mist", "黑柔 (通透)", "黑柔 (通透)", "ブラックミスト");
static const ExtLabel4 k_hdf_wm      = LABEL4("White Mist", "白柔 (柔雾)", "白柔 (柔和)", "ホワイトミスト");
static const ExtLabel4 k_fs_live     = LABEL4("Live Link", "实况视频联动", "實況影片聯動", "ライブ連動");
static const ExtLabel4 k_fs_wysi     = LABEL4("Live View Preview", "取景实时预览", "取景即時預覽", "ライブプレビュー");
static const ExtLabel4 k_fs_diag     = LABEL4("XM6 Self-Test", "XM6 硬件自检", "XM6 硬體自檢", "XM6 テスト");
static const ExtLabel4 k_diag_run    = LABEL4("Run", "点击运行", "按 OK 執行", "実行");
static const ExtLabel4 k_diag_busy   = LABEL4("Running...", "测试中...", "測試中...", "実行中...");
static const ExtLabel4 k_diag_pass   = LABEL4("PASS 4/4", "通过 4/4", "通過 4/4", "合格 4/4");
static const ExtLabel4 k_diag_fail   = LABEL4("FAIL", "失败", "失敗", "失敗");

/* 3D LUT sub-view */
static const ExtLabel4 k_lt_master   = LABEL4("3D LUT Master", "3D LUT 总开关", "3D LUT 總開關", "3D LUT 全体");
static const ExtLabel4 k_lt_prev     = LABEL4("Viewfinder Preview", "实时取景预览", "即時取景預覽", "ライブ表示");
static const ExtLabel4 k_lt_still    = LABEL4("Still JPEG", "照片直出应用", "照片直出套用", "静止画 JPEG");
static const ExtLabel4 k_lt_live     = LABEL4("Live Photo Video", "实况视频应用", "實況影片套用", "ライブ動画");
static const ExtLabel4 k_lt_np3      = LABEL4("Disable NP3", "关闭 NP3", "關閉 NP3", "NP3 を無効化");
static const ExtLabel4 k_lt_clear    = LABEL4("Clear Active LUT", "清除当前 LUT", "清除目前 LUT", "LUT を解除");
static const ExtLabel4 k_lt_reset    = LABEL4("Reset Preview Pool", "重置预览缓冲", "重設預覽緩衝", "プレビュー再初期化");
static const ExtLabel4 k_lt_cur      = LABEL4("Active", "当前", "目前", "現在");

/* C64 & Card sub-view */
static const ExtLabel4 k_c64_lim     = LABEL4("C64 Slot Limit", "C64 槽位上限", "C64 槽位上限", "C64 上限");
static const ExtLabel4 k_c64_hide20  = LABEL4("Hide Stock C20", "屏蔽原厂 C20", "隱藏內建 C20", "内蔵 C20 非表示");
static const ExtLabel4 k_c64_del     = LABEL4("Delete C10-64", "删除机内 C10-64", "刪除機內 C10-64", "機内 C10-64 削除");
static const ExtLabel4 k_c64_del_emp = LABEL4("(No C10-C64 slots)", "(机内暂无 C10-64 槽位)", "(機內暫無 C10-64 槽位)", "(機内に C10-C64 なし)");
static const ExtLabel4 k_c64_del_cfm = LABEL4("Tap OK to delete:", "再按 OK 删除(不删卡)", "再按 OK 刪除(不刪卡)", "もう一度 OK で削除:");
static const ExtLabel4 k_c64_prev    = LABEL4("< Prev Page", "< 上一页", "< 上一頁", "< 前のページ");
static const ExtLabel4 k_c64_next    = LABEL4("Next Page >", "下一页 >", "下一頁 >", "次のページ >");
static const ExtLabel4 k_c64_drv     = LABEL4("Preferred Card", "首选存储卡", "首選記憶卡", "優先カード");
static const ExtLabel4 k_c64_sync    = LABEL4("Sync C64 to Card", "立即同步到存储卡", "立即同步到記憶卡", "カードへ同期");
static const ExtLabel4 k_c64_info    = LABEL4("Slots", "已载入", "已載入", "読込数");
static const ExtLabel4 k_c64_card    = LABEL4("Active Card", "活动存储卡", "活動記憶卡", "使用カード");

/* Diagnostics sub-view */
static const ExtLabel4 k_dg_fw       = LABEL4("Firmware", "固件", "韌體", "ファーム");
static const ExtLabel4 k_dg_saves    = LABEL4("Config Saves", "配置保存", "設定儲存", "設定保存");
static const ExtLabel4 k_dg_reset    = LABEL4("Reset All Defaults", "恢复全部默认设置", "恢復全部預設值", "全設定を初期化");
static const ExtLabel4 k_dg_confirm  = LABEL4("Tap OK again to Reset!", "再次按 OK 确认恢复默认!", "再次按 OK 確認恢復預設!", "もう一度 OK で初期化!");
static const ExtLabel4 k_dg_done     = LABEL4("Defaults Restored", "已恢复默认设置", "已恢復預設值", "初期化しました");

/* Slow & Quick Motion (S&Q) */
static const ExtLabel4 k_sq_master   = LABEL4("S&Q Master", "S&Q 总开关", "S&Q 總開關", "S&Q 全体");
static const ExtLabel4 k_sq_mode     = LABEL4("Active Mode", "当前模式", "目前模式", "現在モード");
static const ExtLabel4 k_sq_reset    = LABEL4("Reset Mode to Off", "重置当前模式 (关闭)", "重設目前模式 (關閉)", "S&Q を OFF に戻す");
static const ExtLabel4 k_sq_g2_bind  = LABEL4("Hotkey (g2)", "快捷键 (g2)", "快捷鍵 (g2)", "ボタン (g2)");
static const ExtLabel4 k_sq_g1_bind  = LABEL4("i-Menu (g1)", "i 菜单 (g1)", "i 選單 (g1)", "i メニュー (g1)");

/* Face Priority, Native Blue Focus Box & On-Camera Registration sub-views */
static const ExtLabel4 k_fp_mode     = LABEL4("Priority Mode", "优先模式", "優先模式", "優先モード");
MENU_SHARED const ExtLabel4 k_fp_m_reid   = LABEL4("Registered VIP", "已注册优先", "已註冊優先", "登録優先");
MENU_SHARED const ExtLabel4 k_fp_m_left   = LABEL4("Leftmost Face", "最左人脸", "最左人臉", "左優先");
MENU_SHARED const ExtLabel4 k_fp_m_right  = LABEL4("Rightmost Face", "最右人脸", "最右人臉", "右優先");
extern int z8_fp_photo_session(uint32_t target, uint32_t capture);
static const ExtLabel4 shot_label  = LABEL4("Take a photo","拍摄照片注册","拍攝照片註冊","撮影して登録");
static const ExtLabel4 enable_review __attribute__((unused)) = LABEL4("Enable image review","请开启拍摄后显示","請開啟拍攝後顯示","撮影直後の画像確認をオン");
static const ExtLabel4 album_label = LABEL4("Choose from photos","从相册注册","從相簿註冊","画像から登録");
static const ExtLabel4 shot_add    = LABEL4("Take sample photo","拍摄照片补充","拍攝照片補充","撮影して追加");
static const ExtLabel4 album_add   = LABEL4("Choose sample photo","从相册补充","從相簿補充","画像から追加");
static const ExtLabel4 k_fp_enroll = LABEL4("Register person", "人像注册", "人像註冊", "人物登録");
static const ExtLabel4 k_fp_cancel = LABEL4("Cancel registration", "取消注册", "取消註冊", "登録を中止");
static const ExtLabel4 k_fp_busy = LABEL4("Try again later","请稍后重试","請稍後重試","しばらくお待ちください");
static const ExtLabel4 notice_text[] = {
    LABEL4("Switch to photo mode\nto register a face in live view.",
           "请切换至照片模式\n进行实时取景人脸注册",
           "請切換至相片模式\n進行即時取景人臉註冊",
           "静止画モードに切り替えて\nライブビューで顔を登録してください"),
    LABEL4("OK", "确定", "確定", "決定")
};
static const ExtLabel4 k_fp_enr_vid  = LABEL4("Switch to Photo Mode", "请先切换至照片模式", "請先切換至照片模式", "静止画モードへ切替");
static const ExtLabel4 k_fp_learn    = LABEL4("Auto Learn", "自动学习", "自動補充記憶", "自動最適化");
static const ExtLabel4 k_fp_list     = LABEL4("Registered People", "已注册人脸", "已註冊人臉列表", "登録リスト");
static const ExtLabel4 k_fp_bluebox  = LABEL4("VIP Blue Focus Box", "识别时显示蓝框", "識別成功藍色對焦框", "認識時ブルー枠");
static const ExtLabel4 k_fp_sens     = LABEL4("Match Sensitivity", "识别灵敏度", "識別靈敏度", "認識感度");
static const ExtLabel4 k_fp_s_loose  = LABEL4("Loose", "宽松", "寬容", "低");
static const ExtLabel4 k_fp_s_std    = LABEL4("Standard", "标准", "標準", "標準");
static const ExtLabel4 k_fp_s_strict = LABEL4("Strict", "严格", "精準", "高");
static const ExtLabel4 k_fp_mvip     = LABEL4("VIP priority", "多目标优先级", "多目標優先級", "複数時の優先");
static const ExtLabel4 k_fp_mv_ord   = LABEL4("List order", "按列表顺序", "按列表順序", "リスト順");
static const ExtLabel4 k_fp_mv_best  = LABEL4("Best Match", "最佳匹配", "最佳匹配", "一致度優先");
static const ExtLabel4 k_fp_reload   = LABEL4("Reload Card Gallery", "重新载入人脸库", "重新載入人臉庫", "顔データ再読込");
static const ExtLabel4 k_fp_empty    = LABEL4("(Empty - Tap OK to Reg)", "未注册人脸  按 OK 注册", "(無資料 - 按 OK 註冊)", "(未登録 - OK で登録)");

static const ExtLabel4 k_fpd_up      = LABEL4("Move Priority Up", "上移", "優先上移一位", "優先度を上げる");
static const ExtLabel4 k_fpd_down    = LABEL4("Move Priority Down", "下移", "優先下移一位", "優先度を下げる");
static const ExtLabel4 k_fpd_pin     = LABEL4("Pin as #1 Priority", "移至首位", "設為第一優先", "最優先 (#1) に固定");
static const ExtLabel4 k_fpd_inspect = LABEL4("View Sample Photos", "查看样本照片", "檢視樣本照片", "登録サンプル確認");
static const ExtLabel4 k_fpd_angle   = LABEL4("Add sample", "补充学习样本", "補充樣本", "サンプル追加");
static const ExtLabel4 k_fpd_rstlrn  = LABEL4("Reset Learned Data", "重置学习样本", "重設記憶樣本", "自動データ消去");
static const ExtLabel4 k_fpd_del     = LABEL4("Delete Person", "删除此人", "刪除此人物", "削除");
static const ExtLabel4 k_fpd_delcfm  = LABEL4("Tap OK again to Delete!", "再按 OK 确认删除", "再次按 OK 確認刪除!", "もう一度 OK で削除!");

/* Stable keys shared by rendering, actions and ? help. */
static const uint8_t af_main[] = {
#ifdef Z8_BIRD_AF
    13, 14,
#endif
    1,
    12,
    11, 8, 10
};
static const uint8_t af_manual[] = {
#ifdef Z8_BIRD_AF
    13, 14,
#endif
    1,
    12,
    11, 2, 8, 10
};
static const uint8_t af_advanced[] = {3, 4, 5, 6, 7};
#ifdef Z8_INTERNAL_FWEXT
#include "fwext_store.h"
static const ExtLabel4 k_c64_body_sync = LABEL4("Save C64 to body","立即保存到机身","立即儲存到機身","カメラ内に保存");
static const ExtLabel4 k_c64_store = LABEL4("C64 storage","C64 存储位置","C64 儲存位置","C64 保存先");
static const ExtLabel4 k_source = LABEL4("FWEXT next boot","FWEXT 启动来源","FWEXT 啟動來源","FWEXT 起動元");
static const ExtLabel4 k_card_src = LABEL4("Card","卡载","記憶卡","カード");
static const ExtLabel4 k_body_src = LABEL4("Internal","机身内置","機身內置","カメラ内");
static const ExtLabel4 k_import = LABEL4("Import to body","从卡导入机身","從卡匯入機身","カードから取込");
static const ExtLabel4 k_skip = LABEL4("Cancel","取消","取消","キャンセル");
static const ExtLabel4 k_basic = LABEL4("Models, settings, LUTs, C64","模型、配置、LUT 和 C64","模型、設定、LUT 與 C64","モデル、設定、LUT、C64");
static const ExtLabel4 k_faces = LABEL4("Also copy face data","同时导入人脸库","同時匯入人臉庫","顔データも含む");
static const ExtLabel4 k_apps = LABEL4("Also copy programs","同时导入程序","同時匯入程式","プログラムも取込");
static const ExtLabel4 k_all_assets = LABEL4("Include faces + programs","含人脸库和程序","含人臉庫和程式","顔情報とプログラムも取込");
static const ExtLabel4 k_inspect = LABEL4("Check without writing","只读检查","唯讀檢查","読込チェック");
static const ExtLabel4 k_manage = LABEL4("Internal storage","机身存储维护","機身儲存維護","内蔵メモリー");
static const ExtLabel4 k_collect = LABEL4("Reclaim space","回收空间","回收空間","空き容量を回復");
static const ExtLabel4 k_purge = LABEL4("Erase internal faces","擦除机身人脸库","清除機身人臉庫","内蔵の顔情報を消去");
static const ExtLabel4 k_resume = LABEL4("Resume cleanup","继续清理","繼續清理","消去を再開");
static const ExtLabel4 k_confirm_purge = LABEL4("Erase permanently?","永久擦除机身人脸库？","永久清除機身人臉庫？","内蔵の顔情報を消去？");
static const ExtLabel4 k_erase_yes = LABEL4("Erase now","确认擦除","確認清除","消去する");
static const ExtLabel4 k_progress[FX_STATES] = {
    LABEL4("","", "", ""),
    LABEL4("Copying","写入中","寫入中","書込中"),
    LABEL4("Imported","导入完成","匯入完成","取込完了"),
    LABEL4("Restart","请重启","請重啟","再起動"),
    LABEL4("Full","空间不足","空間不足","空きなし"),
    LABEL4("Failed","失败","失敗","失敗"),
    LABEL4("Use card first","请先卡载","請先用卡","カード起動"),
    LABEL4("Import first","请先导入","請先匯入","先に取込"),
    LABEL4("Checking","检查中","檢查中","確認中"),
    LABEL4("Unavailable","不可用","無法使用","利用不可"),
    LABEL4("Working","处理中","處理中","処理中"),
    LABEL4("Resume","待继续","待繼續","再開待ち"),
    LABEL4("Reclaimed","已回收","已回收","回復完了"),
    LABEL4("Erased","已擦除","已清除","消去完了"),
    LABEL4("Blank","空白","空白","空白"),
    LABEL4("In use","已占用","已使用","使用中"),
    LABEL4("Read only","只读","唯讀","読込専用")
};
#endif
static const uint8_t diagnostics[] = {1, 2, 3, 4,
#ifdef Z8_INTERNAL_FWEXT
    12, 13, 14,
#endif
    7, 8, 9, 10, 11, 6, 5};
static uint32_t af_count(const ExtSnapshot *s) {
#if defined(Z8_BIRD_AF) && defined(Z8_NO_AI_AF)
    return 2u;
#elif defined(Z8_BIRD_AF)
    if (s->af_birds) return 2u;
#endif
    if (!s->af_master_on) return sizeof(af_main) - 3u;
    return s->af_follow_subject ? sizeof(af_main) : sizeof(af_manual);
}

static uint32_t menu_key(uint32_t view, uint32_t index, const ExtSnapshot *s) {
    /* Both lists use the same logical module keys. An index is always
     * relative to its own page, including when restoring focus after Help. */
    if (view == VIEW_MORE) return EXT_ROOT_FEATURES + EXT_MORE_FIRST + index;
    if (view == VIEW_ROOT && EXT_HAS_MORE && !s->safe_bypass) {
        if (index == EXT_CHILD_ROWS - 2u) return EXT_MORE_KEY;
        if (index == EXT_CHILD_ROWS - 1u) return EXT_ROOT_DIAG_ROW;
    }
    if (view == VIEW_ROOT && !s->safe_bypass) {
        if (index >= EXT_FIXED_COUNT) return EXT_ROOT_FEATURES + index - EXT_FIXED_COUNT;
        for (unsigned key = 0; key < EXT_ROOT_FEATURES; ++key) {
            if ((EXT_ROOT_MASK & (1u << key)) && index-- == 0u) return key;
        }
        return EXT_ROOT_DIAG_ROW;
    }
    if (view == VIEW_ROOT || view == VIEW_OPTIONS) return index;
    if (view == VIEW_AF_OPT) return (s->af_follow_subject ? af_main : af_manual)[index];
    if (view == VIEW_AF_MORE) return af_advanced[index];
    if (view == VIEW_DIAG) return diagnostics[index];
    return index + 1u; /* key zero was the redundant Back row */
}
static const ExtLabel4 k_af_bird = LABEL4("Bird AF boost", "鸟类对焦增强", "鳥類對焦增強", "鳥 AF 強化");
static const ExtLabel4 k_more = LABEL4("More extensions", "更多扩展", "更多擴充", "その他の拡張機能");
static const ExtLabel4 k_af_more = LABEL4("Advanced settings", "高级设置", "進階設定", "詳細設定");
static const ExtLabel4 k_af_style = LABEL4("AF Style", "对焦风格", "對焦風格", "AF スタイル");
/* Strategy and scene preset are orthogonal. */
MENU_SHARED const ExtLabel4 k_af_strategy[4] = {
    LABEL4("Standard", "标准", "標準", "標準"),
    LABEL4("Panasonic style", "松下风格", "松下風格", "パナソニック風"),
    LABEL4("Sony style", "索尼风格", "索尼風格", "ソニー風"),
    LABEL4("Hybrid", "融合", "融合", "MIX")
};
static const ExtLabel4 k_af_master   = LABEL4("Subject tracking", "通用追焦", "一般追焦", "AI AF 強化");
static const ExtLabel4 k_af_follow   = LABEL4("Link to subject type", "跟随主体识别", "跟隨主體識別", "被写体検出に連動");
static const ExtLabel4 k_af_preset   = LABEL4("Scene Preset", "场景预设", "場景預設", "シーン設定");
static const ExtLabel4 k_af_p_bird   = LABEL4("Wildlife", "野生动物", "野生動物", "動物");
static const ExtLabel4 k_af_p_port   = LABEL4("Portrait & Event", "人像活动", "人像活動", "人物・イベント");
static const ExtLabel4 k_af_p_sport  = LABEL4("Sports & Action", "运动抓拍", "運動抓拍", "スポーツ");
static const ExtLabel4 k_af_p_veh    = LABEL4("Motorsport & Air", "交通赛车", "交通與飛機", "乗り物");
static const ExtLabel4 k_af_p_cust   = LABEL4("Custom CFG", "自定义 CFG", "自訂 CFG", "カスタム CFG");
static const ExtLabel4 k_af_sticky   = LABEL4("Anti-Decoy Lock", "防背景抢焦", "防背景誤焦", "背景抜け防止");
static const ExtLabel4 k_af_coast    = LABEL4("Occlusion Coast", "遮挡续追", "遮擋續追", "一時見失い追尾");
static const ExtLabel4 k_af_part     = LABEL4("Part Stability", "部位稳定", "部位穩定", "瞳・部位安定");
static const ExtLabel4 k_af_depth    = LABEL4("AF Depth Shrink", "景深缩窗", "景深縮窗", "深度 ROI 最適化");
static const ExtLabel4 k_af_wave2    = LABEL4("Eye tracking assist", "眼部追踪辅助", "眼部追蹤輔助", "瞳追尾アシスト");
static const ExtLabel4 k_af_c2hd     = LABEL4("HD detection", "高清主体检测", "高清主體偵測", "高画質検出");
static const ExtLabel4 k_af_c2_modes[Z8_AF_C2_COUNT] = {
    LABEL4("Off", "关闭", "關閉", "OFF"),
    LABEL4("Auto", "自动", "自動", "オート"),
    LABEL4("Off", "关闭", "關閉", "OFF"),
    LABEL4("People Only", "仅人像放大", "僅人像放大", "人物のみ"),
    LABEL4("Auto HD 480", "仅自动高清", "僅自動高清", "自動 HD 480")
};

/* Video i-menu centered banner titles for Tile 10 (text IDs 0x1F60..0x1F6B) */
static const ExtLabel4 k_sq_imenu_banner[Z8_SQ_MODE_COUNT] = {
    LABEL4("S&Q Motion: Off",           "慢与快动作 (S&Q): 关闭",          "慢與快動作 (S&Q): 關閉",          "S&Q: OFF"),
    LABEL4("S&Q Motion: Slow -> 24p",   "慢与快动作 (S&Q): 升格 -> 24p",   "慢與快動作 (S&Q): 升格 -> 24p",   "S&Q: スロー -> 24p"),
    LABEL4("S&Q Motion: Slow -> 25p",   "慢与快动作 (S&Q): 升格 -> 25p",   "慢與快動作 (S&Q): 升格 -> 25p",   "S&Q: スロー -> 25p"),
    LABEL4("S&Q Motion: Slow -> 30p",   "慢与快动作 (S&Q): 升格 -> 30p",   "慢與快動作 (S&Q): 升格 -> 30p",   "S&Q: スロー -> 30p"),
    LABEL4("S&Q Motion: Slow -> 50p",   "慢与快动作 (S&Q): 升格 -> 50p",   "慢與快動作 (S&Q): 升格 -> 50p",   "S&Q: スロー -> 50p"),
    LABEL4("S&Q Motion: Slow -> 60p",   "慢与快动作 (S&Q): 升格 -> 60p",   "慢與快動作 (S&Q): 升格 -> 60p",   "S&Q: スロー -> 60p"),
    LABEL4("S&Q Motion: Fast 2x",       "慢与快动作 (S&Q): 降格 2x",       "慢與快動作 (S&Q): 降格 2x",       "S&Q: クイック 2x"),
    LABEL4("S&Q Motion: Fast 4x",       "慢与快动作 (S&Q): 降格 4x",       "慢與快動作 (S&Q): 降格 4x",       "S&Q: クイック 4x"),
    LABEL4("S&Q Motion: Fast 8x",       "慢与快动作 (S&Q): 降格 8x",       "慢與快動作 (S&Q): 降格 8x",       "S&Q: クイック 8x"),
    LABEL4("S&Q Motion: Fast 12x",      "慢与快动作 (S&Q): 降格 12x",      "慢與快動作 (S&Q): 降格 12x",      "S&Q: クイック 12x"),
    LABEL4("S&Q Motion: Fast 24x",      "慢与快动作 (S&Q): 降格 24x",      "慢與快動作 (S&Q): 降格 24x",      "S&Q: クイック 24x"),
    LABEL4("S&Q Motion: Fast 30x",      "慢与快动作 (S&Q): 降格 30x",      "慢與快動作 (S&Q): 降格 30x",      "S&Q: クイック 30x"),
};

static const ExtLabel4 k_sq_modes[Z8_SQ_MODE_COUNT] = {
    LABEL4("Off",               "关闭",              "關閉",              "OFF"),
    LABEL4("Slow -> 24p",       "升格慢放 -> 24p",   "升格慢放 -> 24p",   "スロー -> 24p"),
    LABEL4("Slow -> 25p",       "升格慢放 -> 25p",   "升格慢放 -> 25p",   "スロー -> 25p"),
    LABEL4("Slow -> 30p",       "升格慢放 -> 30p",   "升格慢放 -> 30p",   "スロー -> 30p"),
    LABEL4("Slow -> 50p",       "升格慢放 -> 50p",   "升格慢放 -> 50p",   "スロー -> 50p"),
    LABEL4("Slow -> 60p",       "升格慢放 -> 60p",   "升格慢放 -> 60p",   "スロー -> 60p"),
    LABEL4("Fast 2x (1/2)",     "降格快放 2x",       "降格快放 2x",       "クイック 2x"),
    LABEL4("Fast 4x (1/4)",     "降格快放 4x",       "降格快放 4x",       "クイック 4x"),
    LABEL4("Fast 8x (1/8)",     "降格快放 8x",       "降格快放 8x",       "クイック 8x"),
    LABEL4("Fast 12x (1/12)",   "降格快放 12x",      "降格快放 12x",      "クイック 12x"),
    LABEL4("Fast 24x (1/24)",   "降格快放 24x",      "降格快放 24x",      "クイック 24x"),
    LABEL4("Fast 30x (1/30)",   "降格快放 30x",      "降格快放 30x",      "クイック 30x"),
};

static const ExtLabel4 k_sq_short[Z8_SQ_MODE_COUNT] = {
    LABEL4("Off",      "关闭",    "關閉",    "OFF"),
    LABEL4("Slow 24p", "慢 24p",  "慢 24p",  "24p"),
    LABEL4("Slow 25p", "慢 25p",  "慢 25p",  "25p"),
    LABEL4("Slow 30p", "慢 30p",  "慢 30p",  "30p"),
    LABEL4("Slow 50p", "慢 50p",  "慢 50p",  "50p"),
    LABEL4("Slow 60p", "慢 60p",  "慢 60p",  "60p"),
    LABEL4("Fast 2x",  "快 2x",   "快 2x",   "2x"),
    LABEL4("Fast 4x",  "快 4x",   "快 4x",   "4x"),
    LABEL4("Fast 8x",  "快 8x",   "快 8x",   "8x"),
    LABEL4("Fast 12x", "快 12x",  "快 12x",  "12x"),
    LABEL4("Fast 24x", "快 24x",  "快 24x",  "24x"),
    LABEL4("Fast 30x", "快 30x",  "快 30x",  "30x"),
};

enum { C64_DEL_PAGE_SIZE = 10u };

static uint32_t c64_del_layout(uint32_t total, uint32_t page,
                               uint32_t *start_out, uint32_t *items_out,
                               uint32_t *has_prev_out, uint32_t *has_next_out) {
    if (total == 0u) {
        if (start_out) *start_out = 0u;
        if (items_out) *items_out = 0u;
        if (has_prev_out) *has_prev_out = 0u;
        if (has_next_out) *has_next_out = 0u;
        return 1u; /* Empty notice */
    }
    uint32_t max_page = (total - 1u) / C64_DEL_PAGE_SIZE;
    if (page > max_page) page = max_page;
    uint32_t start = page * C64_DEL_PAGE_SIZE;
    uint32_t rem = total - start;
    uint32_t items = (rem > C64_DEL_PAGE_SIZE) ? C64_DEL_PAGE_SIZE : rem;
    uint32_t has_prev = (page > 0u) ? 1u : 0u;
    uint32_t has_next = (start + items < total) ? 1u : 0u;
    if (start_out) *start_out = start;
    if (items_out) *items_out = items;
    if (has_prev_out) *has_prev_out = has_prev;
    if (has_next_out) *has_next_out = has_next;
    return items + has_prev + has_next;
}

static uint32_t view_row_count(uint32_t view, uint32_t feature, const ExtSnapshot *s) {
    if (s->safe_bypass && view == VIEW_ROOT) return 3u;
    switch (view) {
    case VIEW_ROOT:        return EXT_ROOT_ROW_COUNT;
    case VIEW_MORE:        return !s->safe_bypass && EXT_HAS_MORE ? z8_feature_menus - EXT_MORE_FIRST : 0u;
    case VIEW_LIVE:        return 5u;
    case VIEW_FILMSIM:     return 8u;
    case VIEW_LUT:         return 8u;
    case VIEW_C64:         return 7u;
    case VIEW_C64_DEL:     return c64_del_layout(s->c64_used_slots, 0u, NULL, NULL, NULL, NULL);
    case VIEW_SQ:          return 5u;
    case VIEW_FACEPRIO:    return 8u;
    case VIEW_FACE_LIST: {
        uint32_t n = s->fp_person_count;
        if (n > Z8_ENROLL_MAX_UI_PERSONS) n = Z8_ENROLL_MAX_UI_PERSONS;
        return n ? n : 1u;
    }
    case VIEW_FACE_DETAIL: return 8u;
    case VIEW_PHOTO_SOURCE: return 2u;
#ifdef Z8_BIRD_AF
    case VIEW_BIRD:        return Z8_BIRD_ROWS - 1u;
#endif
    case VIEW_AF_OPT:      return af_count(s);
    case VIEW_AF_MORE:     return sizeof(af_advanced);
    case VIEW_FEATURE:     return z8_features[feature].row_count;
    case VIEW_DIAG:        return s->safe_bypass ? 4u : sizeof(diagnostics);
    default:               return 0u;
    }
}

#include "ext_help.h"

static const uint16_t *pick4(const ExtLabel4 *l, uint32_t lang) {
    if (lang == EXT_LANG_ZH_CN) return l->sc;
    if (lang == EXT_LANG_ZH_TW) return l->tc;
    if (lang == EXT_LANG_JA)    return l->ja;
    return l->en;
}

/* ============================================================================
 * 2. Public Text Resolution (called from live_ui_menu_text for 0x1F50..0x1F5F)
 * ============================================================================ */
#if !defined(V71R7_HOST_TEST) || defined(Z8_MENU_SIM)
static const ExtLabel4 *current_help(void);
#endif
int v71nf_ext_menu_lookup_text(int32_t language, uint32_t text_id,
                               const uint16_t **text_out, uint32_t *bytes_out) {
    if (!text_out || !bytes_out) return 0;
    const ExtLabel4 *lbl = NULL;
    if (text_id == EXT_TITLE_TEXT_ID) lbl = &k_title;
#if !defined(V71R7_HOST_TEST) || defined(Z8_MENU_SIM)
    else if (text_id == EXT_ROW_HELP_ID) lbl = current_help();
#endif
    else if (text_id == EXT_HELP_TEXT_ID) lbl = &k_help;
    else if (text_id >= FACE_NOTICE_TEXT && text_id <= FACE_NOTICE_TEXT + 1u)
        lbl = &notice_text[text_id - FACE_NOTICE_TEXT];
    else if (text_id >= 0x1f54u && text_id <= 0x1f5au) {
        static const uint8_t extra[] = {H_normal, H_slow, H_fast, H_back, H_lut_off, H_prev, H_next};
        uint32_t id = extra[text_id - 0x1f54u];
#if !defined(V71R7_HOST_TEST) || defined(Z8_MENU_SIM)
        if (text_id <= 0x1f55u && !z8_sq_is_enabled())
            id = text_id == 0x1f54u ? H_speed : H_back;
#endif
        lbl = &help_labels[id];
    } else if (text_id >= EXT_EMPTY_TEXT_ID && text_id <= EXT_LAST_TEXT_ID) lbl = &k_empty;
    else if (text_id >= Z8_SQ_IMENU_TEXT_BASE && text_id <= Z8_SQ_IMENU_TEXT_LAST)
        lbl = &k_sq_imenu_banner[text_id - Z8_SQ_IMENU_TEXT_BASE];
    else
        return sq_native_lookup_text(language, text_id, text_out, bytes_out);
    const uint16_t *s = pick4(lbl, (uint32_t)language);
    uint32_t n = 0u;
    while (s[n]) ++n;
    *text_out = s;
    *bytes_out = n * (uint32_t)sizeof(uint16_t);
    return 1;
}

#if !defined(V71R7_HOST_TEST) || defined(Z8_MENU_SIM)

/* ============================================================================
 * 3. Heap-Backed UI State (ZERO static .data/.bss!)
 * ============================================================================ */
#define EXT_UI_CTX_MAGIC UINT32_C(0x3155464E) /* 'NFU1' */

typedef struct {
    uint8_t record[24];
    uint8_t buffer[128];
} ExtTextLease;

typedef struct {
    const ExtLabel4 *title;
    const ExtLabel4 *const *labels;
    const Z8FeatureRow *module;
    uint32_t count, selected;
} ExtOptions;

typedef struct {
    uint16_t row, scroll;
    int16_t rect[4];
} ExtPosition;

typedef struct {
    uint32_t magic;
    uint8_t *page;
    uint32_t active;
    uint32_t epoch;
    uint32_t timer_epoch;
    uint32_t view;
    uint32_t language;
    uint32_t bound;
    uint32_t option_parent, option_key, option_first, option_feature;
    uint32_t reset_armed;
    uint32_t reset_done;
    uint32_t face_sel_slot;
    uint32_t face_del_armed;
    uint32_t face_video_warn;
    uint32_t row_count;
    uint32_t last_hash;
    ExtTextLease saved_text[TITLE_SLOT + 1u];
    uint8_t  saved_fonts[2][16];
    uint8_t  saved_disabled[EXT_CHILD_ROWS];
    uint8_t  saved_gray[EXT_CHILD_ROWS];
    uint32_t resume_source;
    FxNativePage notice;
    ExtMenuDescriptor desc;
    uint32_t layout[6][17];
    ExtMenuRow button;
    ExtMenuEventEntry handlers[16];
    const ExtMenuEventEntry *events;
    uint32_t help_safe, help_empty;
    uint32_t help_pending, help_saved_view;
    uint32_t c64_del_page;
    uint32_t c64_del_armed_idx; /* 0 = none, else (slot_idx + 1) */
    uint32_t c64_del_count;
    ExtC64SlotSummary c64_del_items[110];
    uint32_t feature; /* of VIEW_FEATURE */
    ExtOptions options;
#ifdef EXT_PRESENT_TABLES
    ExtPosition positions[Z8UI_VIEW_COUNT];
#else
    ExtPosition positions[VIEW_MORE + 1u];
#endif
    uint8_t keys[EXT_CHILD_ROWS];
    const ExtLabel4 *help_tip;
#ifndef Z8_ALL_CONFIGS_PERSIST
    uint32_t option_epoch;
#endif
} ExtUiCtx;

__attribute__((always_inline)) static inline int ext_cont_speed_allowed(void)
{
#if defined(Z8_MENU_SIM) || defined(EXT_MENU_HOST_TEST)
    return 1;
#else
    return v71r7_lut_cont_speed_allowed();
#endif
}

static int ext_speed_disabled_row(uint32_t view, uint32_t row, int safe_bypass)
{
    if (ext_cont_speed_allowed()) return 0;
    if (view == VIEW_ROOT) return !safe_bypass && row == 2u;
    if (view == VIEW_FILMSIM) return row >= 1u && row <= 6u;
    if (view == VIEW_LUT) return row >= 1u && row <= 7u;
    return 0;
}

#ifdef EXT_PRESENT_TABLES
/* The native options and feature pages keep their own row keys. Table
 * pages use the index before hidden rows are removed. */
enum { EXT_PLUGIN_KEY = 254u };

static const Z8UiPage *present_page(uint32_t view) {
    return view >= VIEW_LIVE_FORMAT ? z8ui_page(view) : NULL;
}

static int ext_page_row_index(uint32_t view, const Z8UiRow *r, uint32_t *out)
{
    const Z8UiPage *page = z8ui_page(view);
    uintptr_t base;
    uintptr_t cur;
    uintptr_t end;
    if (!page || !r) return 0;
    base = (uintptr_t)page->rows;
    cur = (uintptr_t)r;
    end = base + (uintptr_t)page->count * sizeof(page->rows[0]);
    if (cur < base || cur >= end || ((cur - base) % sizeof(page->rows[0])) != 0u) return 0;
    if (out) *out = (uint32_t)((cur - base) / sizeof(page->rows[0]));
    return 1;
}

static int ext_page_speed_gray(const ExtUiCtx *u, const Z8UiRow *r, int safe_bypass)
{
    uint32_t idx = 0u;
    if (!u || !r || ext_cont_speed_allowed()) return 0;
    if (!ext_page_row_index(u->view, r, &idx)) return 0;
    if (u->view == VIEW_ROOT) return !safe_bypass && (idx == 1u || idx == 2u);
    return ext_speed_disabled_row(u->view, idx, safe_bypass);
}

#ifdef Z8_UI_PLUGIN_MANAGER
static uint32_t plugin_parent(void) {
    /* Do not displace a generated feature or the More row on a full list. */
    return EXT_ROOT_ROW_COUNT < EXT_CHILD_ROWS ? VIEW_ROOT : VIEW_DIAG;
}

static const Z8UiRow *plugin_entry(void) {
    const Z8UiPage *root = z8ui_page(VIEW_ROOT);
    for (unsigned i = 0; root && i < root->count; ++i) {
        const Z8UiRow *r = &root->rows[i];
        if (r->kind == Z8UI_KIND_LINK && r->arg == VIEW_PLUGINS) return r;
    }
    return NULL;
}
#endif

static const Z8UiRow *present_row(uint32_t view, unsigned key) {
#ifdef Z8_UI_PLUGIN_MANAGER
    if (view == plugin_parent() && key == EXT_PLUGIN_KEY) return plugin_entry();
#endif
    const Z8UiPage *pg = present_page(view);
    return pg && key < pg->count ? &pg->rows[key] : NULL;
}
#endif
/* Test tools read these two on the camera. New fields go to the end. */
_Static_assert(offsetof(ExtUiCtx, view) == 28u && offsetof(ExtUiCtx, row_count) == 76u, "ExtUiCtx prefix");

/* Exact Nikon Z8 C3.11 action request ABI (0x403DB910 -> 0x40508DA0 -> 0x40508E04). */
typedef struct {
    uint8_t  *page;
    uint32_t  event;
    uint32_t  target;
} ExtMenuAction;
_Static_assert(offsetof(ExtMenuAction, page) == 0u, "ExtMenuAction.page offset");
_Static_assert(offsetof(ExtMenuAction, event) == 8u, "ExtMenuAction.event offset");
_Static_assert(offsetof(ExtMenuAction, target) == 12u, "ExtMenuAction.target offset");

static ExtUiCtx *ui_ctx_get(int create) {
    volatile Z8NfControlState *c = z8_nf_ctrl();
    uintptr_t p = __atomic_load_n(&c->ext_ui_ctx, __ATOMIC_ACQUIRE);
    if (p > 1u) {
        ExtUiCtx *u = (ExtUiCtx *)p;
        return (u->magic == EXT_UI_CTX_MAGIC) ? u : NULL;
    }
    if (!create || p == 1u) return NULL;
    uintptr_t exp = 0u;
    if (!__atomic_compare_exchange_n(&c->ext_ui_ctx, &exp, (uintptr_t)1u,
                                     0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return NULL;
    ExtUiCtx *u = (ExtUiCtx *)ROM_HEAP_ALLOC((uint32_t)sizeof(ExtUiCtx), 0u);
    if (!u) {
        __atomic_store_n(&c->ext_ui_ctx, 0u, __ATOMIC_RELEASE);
        return NULL;
    }
    memset(u, 0, sizeof(*u));
    __atomic_store_n(&u->magic, EXT_UI_CTX_MAGIC, __ATOMIC_RELEASE);
    __atomic_store_n(&c->ext_ui_ctx, (uintptr_t)u, __ATOMIC_RELEASE);
    return u;
}

/* C3.11 group 2 has no free static page after LUT, Extensions and S&Q.
 * Only this private ID needs heap backing. Keep the stock 16-bit lookup
 * and group bounds for every other page (0x403db694..0x403db6c4). */
void *ext_menu_page_lookup(uint32_t group, uint32_t id) {
    id &= 0xffffu;
    if (group == 2u && id == FACE_NOTICE_PAGE) {
        ExtUiCtx *u = ui_ctx_get(0);
        return u && u->notice.identity ? &u->notice : NULL;
    }
    if (group > 6u) return NULL;
    const volatile uintptr_t *tables = (const volatile uintptr_t *)ADDR(0xa032b50c8);
    return (void *)(tables[group] + id * sizeof(FxNativePage));
}

static int notice_dismiss(void *arg) {
    ExtMenuAction *a = arg;
    ExtUiCtx *u = ui_ctx_get(0);
    if (a && u && a->page == (uint8_t *)&u->notice) {
        u->resume_source = 1u;
        a->target = EXT_CHILD_PAGE;
    }
    return 0;
}

static void show_photo_notice(ExtUiCtx *u, ExtMenuAction *a) {
    /* Stock page 0x2ea supplies Nikon Z8's genuine native multi-line alert dialog:
     * dark translucent panel (0x1e), border (0x20), centered (!) icon (0x21),
     * single multi-line text area (0x1f — zero stray box), native [OK] footer pill
     * (0x23, text 0xa99), and hidden dummy row (0x43d6c398, no yellow list bar). */
    static const ExtMenuCallback callbacks[5] = {
        NULL, NULL, (ExtMenuCallback)(uintptr_t)UINT64_C(0x403b2210), NULL, NULL
    };
    memcpy(u->layout, (const void *)ADDR(0x43d6c200), 5u * sizeof(u->layout[0]));
    memset(u->layout[5], 0, sizeof(u->layout[5]));
    u->layout[3][0] = FACE_NOTICE_TEXT;
    memcpy(&u->button, (const void *)ADDR(0x43d6c398), sizeof(u->button));
    memcpy(u->handlers, v71nf_ext_child_event_table, sizeof(u->handlers));
    for (unsigned i = 0; i < 16u; ++i) {
        ExtMenuEventEntry *e = &u->handlers[i];
        if (e->callback == ext_menu_activate || e->callback == ext_menu_back_action)
            e->callback = notice_dismiss;
        else if (e->event == 0x2b0u) {
            e->event = 0x3bbu;
            e->callback = NULL;
            e->guard = 0u;
            e->target = 0x68cu;
        }
    }
    u->events = u->handlers;
    u->desc = (ExtMenuDescriptor){ .flags = 0x80000118u, .layout = u->layout,
        .rows = &u->button, .events = &u->events, .count = 1u };
    u->notice = (FxNativePage){ .identity = (FACE_NOTICE_PAGE << 16) | 2u,
        .previous = (uintptr_t)u->page, .callbacks = (uintptr_t)callbacks,
        .descriptor = (uintptr_t)&u->desc };
    u->face_video_warn = 0u;
    u->resume_source = 0u;
    a->target = FACE_NOTICE_PAGE;
}

static uintptr_t ld_ptr(const uint8_t *m) {
    uintptr_t v;
    memcpy(&v, m, sizeof(v));
    return v;
}

static uint32_t ld_u16(const uint8_t *m) {
    return (uint32_t)m[0] | ((uint32_t)m[1] << 8u);
}

static void st_u16(uint8_t *m, uint16_t v) {
    memcpy(m, &v, sizeof(v));
}

static int same_ext_page(const void *page) {
    return page && ld_ptr((const uint8_t *)page + 0x50u) == (uintptr_t)&v71nf_ext_child_desc;
}

static uint32_t abs_row(const uint8_t *page) {
    return ld_u16(page + 0x32u) + ld_u16(page + 0x58u);
}

/* The stock help overlay resolves the selected row on demand. No synthetic
 * button events, second navigation stack or writes to the selected option. */
__attribute__((section(".menu_render"), noinline))
static const ExtLabel4 *current_help(void) {
    ExtUiCtx *u = ui_ctx_get(0);
    if (!u) return &k_help;
    if (u->active && same_ext_page(u->page)) {
        uint32_t row = abs_row(u->page);
        if (row >= u->row_count) return &k_help;
#ifdef EXT_PRESENT_TABLES
        const Z8UiRow *entry = present_row(u->view, u->keys[row]);
        if (entry) return entry->help ? entry->help : &k_help;
#endif
        if (u->view == VIEW_OPTIONS)
            return help_for_row(u->option_parent, u->option_feature, u->option_key, 0, 0);
        return help_for_row(u->view, u->feature, u->keys[row], u->help_safe, u->help_empty);
    }
    if (u->help_pending && u->help_tip) return u->help_tip;
    return &k_help;
}

static void *font_rec_ptr(uint32_t font) {
    return (void *)(uintptr_t)(ADDR(0xa032bf0c8) + 16u * font);
}

static void *text_rec_ptr(uint32_t idx) {
    return (void *)(uintptr_t)(ADDR(0xa032bd4a8) + 24u * (TEXT_BASE + idx));
}

static void *dis_flags_ptr(void) {
    return (void *)(uintptr_t)(ADDR(0xa032aa850) + EXT_ROW_BASE_ITEM - 0x2921u);
}

static int timer_active(void (**cb_out)(void)) {
    int act = *(const volatile uint8_t *)(uintptr_t)ADDR(0xa032b4ba0) != 0u;
    if (cb_out) *cb_out = (void (*)(void))ld_ptr((const uint8_t *)(uintptr_t)ADDR(0xa032b4bb0));
    return act;
}

static void widgets_lease(ExtUiCtx *u, int save) {
    for (uint32_t i = 0u; i <= TITLE_SLOT; ++i) {
        ExtTextLease *l = &u->saved_text[i];
        uint8_t *rec = (uint8_t *)text_rec_ptr(i);
        if (!rec) continue;
        uintptr_t buf = 0u;
        if (save) memcpy(l->record, rec, sizeof(l->record));
        memcpy(&buf, l->record + 8u, sizeof(buf));
        if (save) {
            if (buf) memcpy(l->buffer, (const void *)buf, sizeof(l->buffer));
        } else {
            if (buf) memcpy((void *)buf, l->buffer, sizeof(l->buffer));
            memcpy(rec, l->record, sizeof(l->record));
        }
    }
    const uint32_t fonts[2] = { FONT_FILE, FONT_WIDE };
    for (uint32_t i = 0u; i < 2u; ++i) {
        void *rec = font_rec_ptr(fonts[i]);
        if (!rec) continue;
        if (save) memcpy(u->saved_fonts[i], rec, sizeof(u->saved_fonts[i]));
        else memcpy(rec, u->saved_fonts[i], sizeof(u->saved_fonts[i]));
    }
    void *gray = (void *)(uintptr_t)(ADDR(0xa032acac8) + EXT_ROW_BASE_ITEM - 0x2921u);
    if (save) memcpy(u->saved_gray, gray, EXT_CHILD_ROWS);
    else memcpy(gray, u->saved_gray, EXT_CHILD_ROWS);
    void *fl = dis_flags_ptr();
    if (fl) {
        if (save) memcpy(u->saved_disabled, fl, EXT_CHILD_ROWS);
        else memcpy(fl, u->saved_disabled, EXT_CHILD_ROWS);
    }
}

/* ============================================================================
 * 4. UTF-16LE Formatting Helpers (zero libc, zero overflow, strict scalar)
 * ============================================================================ */
typedef struct {
    uint16_t buf[64];
    uint32_t len, split;
    uint32_t toggle, arrow;
} WBuf;

static void wb_init(WBuf *b) { b->len = b->split = b->toggle = b->arrow = 0u; b->buf[0] = 0u; }

static void wb_cat_w(WBuf *b, const uint16_t *s) {
    if (!s) return;
    while (*s && b->len < 62u) b->buf[b->len++] = *s++;
    b->buf[b->len] = 0u;
}

static void wb_cat_a(WBuf *b, const char *s) {
    if (!s) return;
    while (*s && b->len < 62u) b->buf[b->len++] = (uint16_t)(uint8_t)*s++;
    b->buf[b->len] = 0u;
}

static void wb_cat_u32(WBuf *b, uint32_t v) {
    char tmp[12];
    uint32_t n = 0u;
    do { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; } while (v && n < 11u);
    while (n && b->len < 62u) b->buf[b->len++] = (uint16_t)(uint8_t)tmp[--n];
    b->buf[b->len] = 0u;
}

static void wb_separator(WBuf *b) {
    b->split = b->len;
    wb_cat_a(b, ": "); /* fallback for rows without a value widget */
}

static void wb_kv_lbl(WBuf *b, const ExtLabel4 *k, const ExtLabel4 *v, uint32_t lang) {
    wb_init(b);
    wb_cat_w(b, pick4(k, lang));
    wb_separator(b);
    wb_cat_w(b, pick4(v, lang));
    b->toggle = v == &k_on ? 2u : v == &k_off ? 1u : 0u;
}

static void wb_kv_a(WBuf *b, const ExtLabel4 *k, const char *v, uint32_t lang) {
    wb_init(b);
    wb_cat_w(b, pick4(k, lang));
    wb_separator(b);
    wb_cat_a(b, v);
}

static void bind_wide_slot(void *node, uint32_t slot_idx, uint32_t lang, const uint16_t *val) {
    if (!node) return;
    ROM_SET_WIDE(val, TEXT_BASE + slot_idx, FONT_WIDE);
    if (lang == EXT_LANG_JA || lang == EXT_LANG_ZH_CN || lang == EXT_LANG_ZH_TW) {
        uint8_t *fr = (uint8_t *)font_rec_ptr(FONT_WIDE);
        if (fr) *fr = (uint8_t)ROM_TEXT_FONT(lang, 0x8aeu);
    }
    (void)ROM_BIND_TEXT(node, 0u, 0u);
    (void)ROM_BIND_TEXT(node, TEXT_BASE + slot_idx, 4u);
    ROM_DIRTY(node, 1u);
}

/* ============================================================================
 * 5. Layout, Rendering & View Row Builders
 * ============================================================================ */
void ext_menu_cancel_bounce(void *page) {
    if (page) ROM_BOUNCE_CANCEL(page, 0u);
}

int ext_menu_touch_busy(void) {
    /* True while Nikon's native list touch drag (0xA032B5020), flick inertia
     * (0xA032B507C), overscroll bounce (0xA032B5078), or ROM_REDRAW suppress
     * gates (0xA032BBDF0 / 0xA032BBDF4) are active. Defer timer redraws until
     * idle so we never mutate scroll/layout mid-swipe or lose a repaint. */
    return (*(const volatile uint32_t *)(uintptr_t)ADDR(0xa032b5020) != 0u) ||
           (*(const volatile uint8_t  *)(uintptr_t)ADDR(0xa032b507c) != 0u) ||
           (*(const volatile uint32_t *)(uintptr_t)ADDR(0xa032b5078) != 0u) ||
           (*(const volatile uint8_t  *)(uintptr_t)ADDR(0xa032bbdf0) != 0u) ||
           (*(const volatile uint8_t  *)(uintptr_t)ADDR(0xa032bbdf4) != 0u);
}

void ext_menu_relayout_end_bar(void *page) {
    if (!page) return;
    /* Stock 0x403AED8C hides 0x4BA3 (vis=0, dirty=0) on non-scrollable views and
     * only repositions it (without restoring vis/attr) when scrolling returns.
     * Restore baseline state first so scrollable views match stock page open and
     * non-scrollable views are cleanly hidden by ROM_END_BAR_LAYOUT. */
    void *bar = ROM_FIND_WIDGET(END_BAR_ITEM, (uint8_t *)page + 0x18u);
    if (bar) {
        ROM_WIDGET_ATTR(bar, 0x1000u, 0xfau);
        ROM_DYNAMIC(bar, 1u);
        ROM_DIRTY(bar, 1u);
    }
    ROM_END_BAR_LAYOUT(page);
}

static void remember(ExtUiCtx *u) {
    ExtPosition *p = &u->positions[u->view];
    p->row = (uint16_t)ld_u16(u->page + 0x32u);
    p->scroll = (uint16_t)ld_u16(u->page + 0x58u);
    ROM_VIEW_RECT(ROM_VIEW_ID(2u), p->rect);
}

static void apply_layout(ExtUiCtx *u, uint8_t *page, uint32_t count, int restore) {
    ext_menu_cancel_bounce(page);
    uint32_t old = abs_row(page);
    if (old < EXT_CHILD_ROWS) ROM_ROW_FOCUS(page, old, 0u);
    for (uint32_t i = 0u; i < EXT_CHILD_ROWS; ++i) {
        void *widget = ROM_FIND_WIDGET(EXT_ROW_BASE_ITEM + i, page + 0x18u);
        ROM_ROW_DISABLE(page, i, i >= count);
        if (widget) ROM_DIRTY(widget, i < count);
    }
    uint32_t rc = ROM_ROW_COUNT(page);
    ExtPosition pos = {0};
    if (restore) pos = u->positions[u->view];
    if (pos.row + pos.scroll >= count) pos = (ExtPosition){0};
    if (!restore && u->view == VIEW_OPTIONS) {
        uint32_t selected = u->options.selected;
        if (selected >= u->option_first && selected < u->option_first + count)
            pos.row = (uint16_t)(selected - u->option_first);
    }
    /* Avoid the extra top indent which clips the second row on short lists. */
    st_u16(page + 0x30u, (uint16_t)(rc <= 2u ? 3u : rc));
    st_u16(page + 0x32u, pos.row);
    st_u16(page + 0x58u, pos.scroll);
    ROM_LIST_LAYOUT(page);
    st_u16(page + 0x30u, (uint16_t)rc);
    ROM_VIEW_LAYOUT(page);
    st_u16(page + 0x32u, pos.row);
    st_u16(page + 0x58u, pos.scroll);
    uint32_t vid = ROM_VIEW_ID(2u);
    int16_t rect[4];
    ROM_VIEW_RECT(vid, rect);
    int16_t height = (int16_t)(rect[3] - rect[1]);
    rect[1] = pos.rect[1];
    rect[3] = (int16_t)(rect[1] + height);
    ROM_VIEW_SET(vid, rect);
    ROM_ROW_FOCUS(page, pos.row + pos.scroll, 1u);
    ROM_SCROLLBAR(page);
    ext_menu_relayout_end_bar(page);
}

/* A choice is read once on entry. Navigation cannot apply intermediate values. */
static const ExtLabel4 k_apple = LABEL4("Apple Live Photo","Apple Live Photo","Apple Live Photo","Apple Live Photo");
static const ExtLabel4 k_android = LABEL4("Android Motion Photo","Android Motion Photo","Android Motion Photo","Android Motion Photo");
static const ExtLabel4 k_apple_short = LABEL4("Apple","Apple","Apple","Apple");
static const ExtLabel4 k_android_short = LABEL4("Android","Android","Android","Android");
static const ExtLabel4 k_rec = LABEL4("REC","REC","REC","REC");
static const ExtLabel4 k_cf = LABEL4("CFexpress","CFexpress","CFexpress","CFexpress");
static const ExtLabel4 k_sd = LABEL4("SD","SD","SD","SD");
static const ExtLabel4 k_num[] = {
    LABEL4("0","0","0","0"), LABEL4("1","1","1","1"), LABEL4("2","2","2","2"),
    LABEL4("3","3","3","3"), LABEL4("4","4","4","4"), LABEL4("5","5","5","5"),
    LABEL4("6","6","6","6"), LABEL4("9","9","9","9"), LABEL4("32","32","32","32"),
    LABEL4("64","64","64","64")
};
static const uint8_t face_modes[] = {Z8_FP_MODE_OFF, Z8_FP_MODE_REID, Z8_FP_MODE_LEFTMOST, Z8_FP_MODE_RIGHTMOST};
static const uint8_t c2_modes[] = {Z8_AF_C2_OFF, Z8_AF_C2_AUTO, Z8_AF_C2_PEOPLE, Z8_AF_C2_AUTO480};
static const uint8_t slot_limits[] = {9, 32, 64};

static unsigned ordinal(const uint8_t *values, unsigned count, uint32_t value) {
    for (unsigned i = 0; i < count; ++i) if (values[i] == value) return i;
    return 0;
}

#define OPTIONS(name, current, ...) do { \
    static const ExtLabel4 *const labels[] = {__VA_ARGS__}; \
    *out = (ExtOptions){name, labels, NULL, sizeof(labels)/sizeof(*labels), current}; \
    return 1; \
} while (0)

__attribute__((noinline, section(".reserve_font_a.options")))
static int row_options(uint32_t view, uint32_t feature, uint32_t row,
                       const ExtSnapshot *s, ExtOptions *out) {
#ifdef Z8_INTERNAL_FWEXT
    if (view == VIEW_DIAG && row == 12) OPTIONS(&k_source, fx_source(), &k_card_src, &k_body_src);
    if (view == VIEW_DIAG && row == 14) OPTIONS(&k_manage, 0, &k_skip, &k_collect, &k_purge, &k_resume, &k_inspect);
    if (view == VIEW_DIAG && row == 13) OPTIONS(&k_import, 0, &k_skip, &k_basic, &k_faces, &k_apps, &k_all_assets);
#endif
    if (view == VIEW_LIVE) {
        if (row == 2) OPTIONS(&k_lp_fmt, s->live_format, &k_apple, &k_android, &k_lp_fmt_dual);
        if (row == 4) OPTIONS(&k_lp_key, s->live_pb_key == 9, &k_off, &k_rec);
        if (row == 5) OPTIONS(&k_lp_store, s->live_storage == 2, &k_lp_st_100, &k_lp_st_leg);
    } else if (view == VIEW_FILMSIM) {
        const Z8FilmSimConfig *c = &s->fs_cfg;
        if (row == 2) OPTIONS(&k_fs_int, c->zf_intensity, &k_num[0], &k_num[1], &k_num[2], &k_num[3], &k_num[4], &k_num[5], &k_num[6]);
        if (row == 3) OPTIONS(&k_fs_size, c->zf_size ? c->zf_size-1u : 1u, &k_small, &k_medium, &k_large);
        if (row == 4) OPTIONS(&k_fs_blur, c->zf_blur_mode, &k_zf_exact, &k_sharp);
        if (row == 5) OPTIONS(&k_fs_hdf, c->hdf_level, &k_off, &k_weak, &k_medium, &k_strong);
        if (row == 6) OPTIONS(&k_fs_hdf_sty, c->hdf_style, &k_hdf_std, &k_hdf_bm, &k_hdf_wm);
    } else if (view == VIEW_C64) {
        if (row == 1) OPTIONS(&k_c64_lim, ordinal(slot_limits, 3, s->c64_limit), &k_num[7], &k_num[8], &k_num[9]);
        if (row == 4) OPTIONS(&k_c64_drv, s->pref_drive, &k_auto, &k_cf, &k_sd);
    } else if (view == VIEW_FACEPRIO) {
        if (row == 1) OPTIONS(&k_fp_mode, ordinal(face_modes, 4, s->fp_mode), &k_off, &k_fp_m_reid, &k_fp_m_left, &k_fp_m_right);
        if (row == 5) OPTIONS(&k_fp_sens, s->fp_sensitivity, &k_fp_s_loose, &k_fp_s_std, &k_fp_s_strict);
        if (row == 6) OPTIONS(&k_fp_mvip, s->fp_multi_vip_policy, &k_fp_mv_ord, &k_fp_mv_best);
    } else if (view == VIEW_AF_OPT) {
        if (row == 2) OPTIONS(&k_af_preset, s->af_preset, &k_af_p_bird, &k_af_p_port, &k_af_p_sport, &k_af_p_veh, &k_af_p_cust);
        if (row == 8) OPTIONS(&k_af_style, s->af_b1_feat_mask >> Z8_AF_STRATEGY_SHIFT,
                              &k_af_strategy[0], &k_af_strategy[1], &k_af_strategy[2], &k_af_strategy[3]);
        if (row == 12) OPTIONS(&k_af_c2hd, ordinal(c2_modes, 4, s->af_c2_hd_mode),
                               &k_af_c2_modes[0], &k_af_c2_modes[1], &k_af_c2_modes[3], &k_af_c2_modes[4]);
    } else if (view == VIEW_FEATURE || (module_list(view) && row >= EXT_ROOT_FEATURES && row < EXT_ROOT_DIAG_ROW)) {
        if (module_list(view)) feature = row - EXT_ROOT_FEATURES;
        const Z8Feature *f = &z8_features[feature];
        const Z8FeatureRow *r = module_list(view) ? &f->root : &f->rows[row-1u];
        if (r->count && !r->toggle) {
            uint8_t values[Z8_FEATURE_VALUES];
            z8_features_get(feature, values);
            *out = (ExtOptions){&r->title, NULL, r, r->count, z8_features_choice(r, values)};
            return 1;
        }
    }
    return 0;
}
#undef OPTIONS

static const ExtLabel4 *option_label(const ExtOptions *o, uint32_t index) {
    if (index >= o->count) index = 0;
    return o->module ? &o->module->choices[index] : o->labels[index];
}

enum { OPTION_BATCH = EXT_CHILD_ROWS - 2u };
static unsigned option_items(const ExtUiCtx *u) {
    unsigned n = u->options.count - u->option_first;
    return n > OPTION_BATCH ? OPTION_BATCH : n;
}

static void format_feature(uint32_t feature, const Z8FeatureRow *r, uint32_t lang, WBuf *b) {
    uint8_t values[Z8_FEATURE_VALUES];
    z8_features_get(feature, values);
    if (r->choices) {
        uint32_t choice = z8_features_choice(r, values);
        wb_kv_lbl(b, &r->title, &r->choices[choice], lang);
        if (r->toggle) b->toggle = choice + 1u;
    } else {
        char text[Z8_FEATURE_TEXT] = {0};
        r->show(values, text);
        text[sizeof(text) - 1u] = 0;
        wb_kv_a(b, &r->title, text, lang);
    }
}

static void format_row(const ExtUiCtx *u, const ExtSnapshot *s, uint32_t row, uint32_t lang, WBuf *b) {
    wb_init(b);
#ifdef EXT_PRESENT_TABLES
    const Z8UiRow *entry = present_row(u->view, row);
    if (entry) {
        Z8UiLine line;
        z8ui_begin(&line, lang);
        uint32_t idx = 0u;
        int speed_off = 0;
        int speed_none = 0;
        if (!ext_cont_speed_allowed() && ext_page_row_index(u->view, entry, &idx)) {
            speed_off = (u->view == VIEW_ROOT && (idx == 1u || idx == 2u)) ||
                        (u->view == VIEW_FILMSIM && (idx == 1u || idx == 5u)) ||
                        (u->view == VIEW_LUT && idx >= 1u && idx <= 7u);
            speed_none = (u->view == VIEW_LUT && idx == 8u);
        }
        if (speed_off || speed_none) {
            z8ui_put(&line, entry->label);
            z8ui_put_ascii(&line, ": ");
            z8ui_put(&line, speed_none ? &z8ui_none : &z8ui_off);
        } else {
            z8ui_format(entry, s, &line);
        }
        wb_cat_w(b, line.buf);
        b->arrow = entry->kind == Z8UI_KIND_LINK;
        return;
    }
#endif
    if (!ext_cont_speed_allowed()) {
        if (u->view == VIEW_ROOT && (row == 1u || row == 2u)) {
            wb_kv_lbl(b, row == 1u ? &k_r_filmsim : &k_r_lut, &k_off, lang);
            return;
        }
        if (u->view == VIEW_FILMSIM) {
            if (row == 1u) {
                wb_kv_lbl(b, &k_fs_style, &k_off, lang);
                return;
            }
            if (row == 5u) {
                wb_kv_lbl(b, &k_fs_hdf, &k_off, lang);
                return;
            }
        }
        if (u->view == VIEW_LUT && row >= 1u && row <= 7u) {
            const ExtLabel4 *label = row == 1u ? &k_lt_master :
                                     row == 2u ? &k_lt_prev :
                                     row == 3u ? &k_lt_still :
                                     row == 4u ? &k_lt_live :
                                     row == 5u ? &k_lt_np3 :
                                     row == 6u ? &k_lt_clear : &k_lt_reset;
            wb_kv_lbl(b, label, &k_off, lang);
            return;
        }
        if (u->view == VIEW_LUT && row == 8u) {
            wb_kv_lbl(b, &k_lt_cur, &k_none, lang);
            return;
        }
    }
    if (s->safe_bypass && u->view == VIEW_ROOT) {
        if (row == 0u) wb_cat_w(b, pick4(&k_bp_dormant, lang));
        else if (row == 1u) wb_cat_w(b, pick4((s->bypass_reason == Z8_NF_BYPASS_SAFE_FLAG) ? &k_bp_rm_flag : &k_bp_init_dir, lang));
        else if (row == 2u) wb_cat_w(b, pick4(&k_r_diag, lang));
        b->arrow = row == 2u;
        return;
    }

#ifdef Z8_INTERNAL_FWEXT
    /* Cancel is the safe initial choice in the dialog, not the job status. */
    if (u->view == VIEW_DIAG && row == 14u) {
        uint32_t status = fx_status();
        if (fx_maintenance() && status && status < FX_STATES)
            wb_kv_lbl(b, &k_manage, &k_progress[status], lang);
        else wb_cat_w(b, pick4(&k_manage, lang));
        b->arrow = 1;
        return;
    }
    if (u->view == VIEW_DIAG && row == 13u) {
        uint32_t status = fx_status();
        if (!fx_maintenance() && status && status < FX_STATES) wb_kv_lbl(b, &k_import, &k_progress[status], lang);
        else wb_cat_w(b, pick4(&k_import, lang));
        b->arrow = 1;
        return;
    }
#endif
    ExtOptions opts;
    if (row_options(u->view, u->feature, row, s, &opts)) {
        const ExtLabel4 *value = option_label(&opts, opts.selected);
        if (value == &k_apple) value = &k_apple_short;
        if (value == &k_android) value = &k_android_short;
        wb_kv_lbl(b, opts.title, value, lang);
        b->toggle = 0;
        b->arrow = 1;
        return;
    }
    switch (u->view) {
    case VIEW_OPTIONS: {
        unsigned n = option_items(u);
        const ExtLabel4 *label = row < n ? option_label(&u->options, u->option_first + row)
            : row == n && u->option_first ? &k_c64_prev : &k_c64_next;
        wb_cat_w(b, pick4(label, lang));
        break;
    }
    case VIEW_MORE:
    case VIEW_ROOT:
        if (row == EXT_MORE_KEY) {
            wb_cat_w(b, pick4(&k_more, lang));
            b->arrow = 1u;
            break;
        }
        if (row == 0u) wb_kv_a(b, &k_r_live, s->live_req ? "ON" : "OFF", lang);
        else if (row == 1u) wb_cat_w(b, pick4(&k_r_filmsim, lang));
        else if (row == 2u) wb_kv_a(b, &k_r_lut, s->lut_state.master_on ? "ON" : "OFF", lang);
        else if (row == 3u) {
            wb_cat_w(b, pick4(&k_r_c64, lang));
            wb_separator(b);
            wb_cat_u32(b, s->c64_limit ? s->c64_limit : 9u);
            wb_cat_a(b, s->active_drive == 2u ? " (B:)" : " (A:)");
        } else if (row == 4u) wb_kv_lbl(b, &k_r_portrait, s->portrait_on ? &k_on : &k_off, lang);
        else if (row == 5u) {
            if (!s->sq_master_on) {
                wb_kv_a(b, &k_r_sq, "OFF", lang);
            } else {
                uint32_t sqm = (s->sq_mode < Z8_SQ_MODE_COUNT) ? s->sq_mode : 0u;
                if (sqm) wb_kv_lbl(b, &k_r_sq, &k_sq_short[sqm], lang);
                else wb_kv_a(b, &k_r_sq, "ON", lang);
            }
        } else if (row == 6u) wb_cat_w(b, pick4(&k_r_face, lang));
        else if (row == 7u) wb_cat_w(b, pick4(&k_r_afopt, lang));
        else if (row < EXT_ROOT_DIAG_ROW) {
            uint32_t n = row - EXT_ROOT_FEATURES;
            format_feature(n, &z8_features[n].root, lang, b);
        }
        else if (row == EXT_ROOT_DIAG_ROW) wb_cat_w(b, pick4(&k_r_diag, lang));
        b->arrow = row < EXT_ROOT_FEATURES ? row != 4u :
            row == EXT_ROOT_DIAG_ROW || z8_features[row - EXT_ROOT_FEATURES].row_count;
        break;

    case VIEW_LIVE:
        if (row == 1u) wb_kv_lbl(b, &k_lp_sw, s->live_req ? &k_on : &k_off, lang);
        else if (row == 3u) wb_kv_lbl(b, &k_lp_mute, s->live_mute ? &k_on : &k_off, lang);
        break;

    case VIEW_FILMSIM:
        if (row == 1u) wb_kv_lbl(b, &k_fs_style, s->fs_cfg.film_style == Z8_STYLE_NIKON_ZF ? &k_on : &k_off, lang);
        else if (row == 7u) wb_kv_lbl(b, &k_fs_live, s->fs_cfg.live_link ? &k_on : &k_off, lang);
        else if (row == 8u) wb_kv_lbl(b, &k_fs_wysi, s->fs_cfg.wysiwyg_preview ? &k_on : &k_off, lang);
        break;

    case VIEW_LUT:
        if (row == 1u) wb_kv_lbl(b, &k_lt_master, s->lut_state.master_on ? &k_on : &k_off, lang);
        else if (row == 2u) wb_kv_lbl(b, &k_lt_prev, s->lut_state.preview_on ? &k_on : &k_off, lang);
        else if (row == 3u) wb_kv_lbl(b, &k_lt_still, s->lut_state.still_on ? &k_on : &k_off, lang);
        else if (row == 4u) wb_kv_lbl(b, &k_lt_live, s->lut_state.live_on ? &k_on : &k_off, lang);
        else if (row == 5u) wb_kv_lbl(b, &k_lt_np3, s->lut_np3_off ? &k_on : &k_off, lang);
        else if (row == 6u) wb_cat_w(b, pick4(&k_lt_clear, lang));
        else if (row == 7u) wb_cat_w(b, pick4(&k_lt_reset, lang));
        else {
            if (s->lut_state.active_path[0]) wb_kv_a(b, &k_lt_cur, s->lut_state.active_path, lang);
            else wb_kv_lbl(b, &k_lt_cur, &k_none, lang);
        }
        break;

    case VIEW_C64:
        if (row == 2u) {
            wb_kv_lbl(b, &k_c64_hide20, s->c64_hide_c20 ? &k_on : &k_off, lang);
        } else if (row == 3u) {
            wb_cat_w(b, pick4(&k_c64_del, lang));
            wb_separator(b); wb_cat_u32(b, s->c64_used_slots); b->arrow = 1;
        } else if (row == 5u) {
#ifdef Z8_INTERNAL_FWEXT
            if (fx_internal()) {
                wb_cat_w(b, pick4(&k_c64_body_sync, lang));
                break;
            }
#endif
            wb_cat_w(b, pick4(&k_c64_sync, lang));
        } else if (row == 6u) {
            wb_cat_w(b, pick4(&k_c64_info, lang));
            wb_separator(b); wb_cat_u32(b, s->c64_used_slots);
            wb_cat_a(b, "  Gen "); wb_cat_u32(b, s->c64_head_gen);
            wb_cat_a(b, "  Save "); wb_cat_u32(b, s->c64_commits);
        } else {
#ifdef Z8_INTERNAL_FWEXT
            if (fx_internal()) {
                wb_kv_lbl(b, &k_c64_store, &k_body_src, lang);
                break;
            }
#endif
            wb_kv_a(b, &k_c64_card, s->active_drive == 2u ? "B: (SD)" : "A: (CFx)", lang);
        }
        break;

    case VIEW_C64_DEL: {

        uint32_t start = 0u, items = 0u, has_prev = 0u, has_next = 0u;
        (void)c64_del_layout(u->c64_del_count, u->c64_del_page, &start, &items, &has_prev, &has_next);
        if (u->c64_del_count == 0u) {
            wb_cat_w(b, pick4(&k_c64_del_emp, lang));
            break;
        }
        if (row >= 1u && row <= items) {
            const ExtC64SlotSummary *it = &u->c64_del_items[start + (row - 1u)];
            if (u->c64_del_armed_idx == (uint32_t)it->idx + 1u) {
                wb_cat_w(b, pick4(&k_c64_del_cfm, lang));
                wb_cat_a(b, " ");
                wb_cat_a(b, it->bank ? "V" : "P");
                wb_cat_a(b, " C-"); wb_cat_u32(b, it->slot_num);
            } else {
                wb_cat_a(b, it->bank ? "[V] " : "[P] ");
                wb_cat_a(b, "C-"); wb_cat_u32(b, it->slot_num);
                if (it->name[0]) {
                    wb_cat_a(b, "  ");
                    wb_cat_a(b, it->name);
                }
            }
        } else if (has_prev && row == 1u + items) {
            wb_cat_w(b, pick4(&k_c64_prev, lang));
        } else if (has_next) {
            wb_cat_w(b, pick4(&k_c64_next, lang));
        }
        break;
    }

    case VIEW_SQ:
        if (row == 1u) wb_kv_lbl(b, &k_sq_master, s->sq_master_on ? &k_on : &k_off, lang);
        else if (row == 2u) {
            uint32_t sqm = (s->sq_mode < Z8_SQ_MODE_COUNT) ? s->sq_mode : 0u;
            wb_kv_lbl(b, &k_sq_mode, &k_sq_modes[sqm], lang);
        } else if (row == 3u) wb_cat_w(b, pick4(&k_sq_reset, lang));
        else if (row == 4u) {
            uint32_t bank = s->sq_active_bank & 3u;
            uint32_t g2m  = s->sq_g2_btn_mask[bank] & 0xFFFFu;
            char bk[5] = { '[', (char)('A' + bank), ']', ' ', '\0' };
            wb_cat_w(b, pick4(&k_sq_g2_bind, lang));
            wb_separator(b);
            wb_cat_a(b, bk);
            if (g2m == 0u) {
                wb_cat_w(b, pick4(&k_none, lang));
            } else {
                uint32_t shown = 0u;
                for (uint32_t i = 0u; i < Z8_SQ_G2_BTN_COUNT; ++i) {
                    if ((g2m & (1u << i)) == 0u) continue;
                    const Z8SqG2BtnInfo *bi = z8_sq_g2_btn_info(i);
                    if (!bi) continue;
                    if (shown > 0u) wb_cat_a(b, "/");
                    if (shown < 3u) {
                        wb_cat_a(b, bi->short_name);
                    } else {
                        wb_cat_a(b, "+");
                        break;
                    }
                    ++shown;
                }
            }
            if (s->sq_f6_on) wb_cat_a(b, " (f6)");
        } else if (row == 5u) {
            uint32_t g1m = s->sq_g1_slot_mask & 0x0FFFu;
            wb_cat_w(b, pick4(&k_sq_g1_bind, lang));
            wb_separator(b);
            if (g1m == 0u) {
                wb_cat_w(b, pick4(&k_none, lang));
            } else {
                uint32_t shown = 0u;
                for (uint32_t s_idx = 0u; s_idx < Z8_SQ_G1_SLOT_COUNT; ++s_idx) {
                    if ((g1m & (1u << s_idx)) == 0u) continue;
                    if (shown > 0u) wb_cat_a(b, " ");
                    wb_cat_a(b, "#");
                    wb_cat_u32(b, s_idx + 1u);
                    ++shown;
                    if (shown >= 4u) { wb_cat_a(b, "+"); break; }
                }
            }
        }
        break;

    case VIEW_FACEPRIO:
        if (row == 2u) {
            int idle = (s->fp_enroll_state == Z8_ENROLL_IDLE);
            wb_cat_w(b, pick4(idle ? &k_fp_enroll : &k_fp_cancel, lang));
            b->arrow = idle;
        } else if (row == 3u) {
            wb_cat_w(b, pick4(&k_fp_list, lang));
            wb_separator(b);
            wb_cat_u32(b, s->fp_person_count);
            wb_cat_a(b, "/8"); b->arrow = 1;
        } else if (row == 4u) {
            wb_kv_lbl(b, &k_fp_bluebox, s->fp_blue_box_on ? &k_on : &k_off, lang);
        } else if (row == 7u) {
            wb_kv_lbl(b, &k_fp_learn, s->fp_auto_learn_on ? &k_on : &k_off, lang);
        } else if (row == 8u) {
            wb_cat_w(b, pick4(&k_fp_reload, lang));
        }
        break;

    case VIEW_PHOTO_SOURCE: {
        const ExtLabel4 *label = row == 1u ? &shot_label : &album_label;

        if (u->face_sel_slot < 8u && row == 1u) label = &shot_add;
        if (u->face_sel_slot < 8u && row == 2u) label = &album_add;
        if (row && u->face_video_warn == 1u && (row == 2u || u->face_sel_slot < 8u))
            label = &k_fp_enr_vid;
        if (row && u->face_video_warn == 4u + row) label = &k_fp_busy;
        wb_cat_w(b, pick4(label, lang));
        if (row && u->face_sel_slot < 8u) { wb_cat_a(b, "  VIP "); wb_cat_u32(b, u->face_sel_slot + 1u); }
        break;
    }
    case VIEW_FACE_LIST:
        if (s->fp_person_count == 0u) {
            wb_cat_w(b, pick4(&k_fp_empty, lang));
            b->arrow = 1;
        } else {
            uint32_t slot = row - 1u;
            if (slot < Z8_ENROLL_MAX_UI_PERSONS && s->fp_persons[slot].valid) {
                const Z8AiPersonSummary *ps = &s->fp_persons[slot];
                uint32_t lcnt = ps->flags & 0xFFu;
                wb_cat_a(b, "#"); wb_cat_u32(b, slot + 1u);
                wb_cat_a(b, "  ");
                wb_cat_w(b, pick4(ps->enabled ? &k_on : &k_off, lang));
                wb_cat_a(b, "  ");
                if (ps->label[0]) wb_cat_a(b, ps->label);
                else { wb_cat_a(b, "VIP "); wb_cat_u32(b, slot + 1u); }
                wb_cat_a(b, " ("); wb_cat_u32(b, ps->angle_count); wb_cat_a(b, "/4");
                if (lcnt > 0u) { wb_cat_a(b, "+"); wb_cat_u32(b, lcnt); }
                wb_cat_a(b, ")");
                if (s->fp_active_vip_blue && s->fp_active_vip_person == (int32_t)slot) {
                    wb_cat_a(b, " *");
                }
                b->arrow = 1;
            } else {
                wb_cat_a(b, "VIP "); wb_cat_u32(b, slot + 1u); wb_cat_a(b, " ...");
            }
        }
        break;

    case VIEW_FACE_DETAIL: {
        uint32_t slot = u->face_sel_slot;
        if (slot >= Z8_ENROLL_MAX_UI_PERSONS) slot = 0u;
        const Z8AiPersonSummary *ps = &s->fp_persons[slot];
        uint32_t lcnt = ps->flags & 0xFFu;
        if (row == 1u) {
            wb_cat_a(b, "#"); wb_cat_u32(b, slot + 1u); wb_cat_a(b, " ");
            if (ps->valid && ps->label[0]) wb_cat_a(b, ps->label);
            else { wb_cat_a(b, "VIP "); wb_cat_u32(b, slot + 1u); }
            wb_separator(b);
            wb_cat_w(b, pick4(ps->enabled ? &k_on : &k_off, lang));
            b->toggle = 1u + !!ps->enabled;
        } else if (row == 2u) wb_cat_w(b, pick4(&k_fpd_up, lang));
        else if (row == 3u) wb_cat_w(b, pick4(&k_fpd_down, lang));
        else if (row == 4u) wb_cat_w(b, pick4(&k_fpd_pin, lang));
        else if (row == 5u) {
            wb_cat_w(b, pick4(&k_fpd_inspect, lang));
            wb_cat_a(b, " ("); wb_cat_u32(b, ps->angle_count); wb_cat_a(b, "/4");
            if (lcnt > 0u) { wb_cat_a(b, "+"); wb_cat_u32(b, lcnt); }
            wb_cat_a(b, ")"); b->arrow = 1;
        } else if (row == 6u) {
            wb_cat_w(b, pick4(&k_fpd_angle, lang));
            wb_cat_a(b, " ("); wb_cat_u32(b, ps->angle_count); wb_cat_a(b, "/4");
            if (lcnt > 0u) { wb_cat_a(b, "+"); wb_cat_u32(b, lcnt); }
            wb_cat_a(b, ")"); b->arrow = 1;
        } else if (row == 7u) {
            wb_cat_w(b, pick4(&k_fpd_rstlrn, lang));
            wb_cat_a(b, " ("); wb_cat_u32(b, lcnt); wb_cat_a(b, "/4)");
        } else {
            wb_cat_w(b, pick4(u->face_del_armed ? &k_fpd_delcfm : &k_fpd_del, lang));
        }
        break;
    }

#ifdef Z8_BIRD_AF
    case VIEW_BIRD:
        if (row && row < Z8_BIRD_ROWS)
            wb_kv_lbl(b, z8_bird_menu_title(row), z8_bird_menu_value(&s->af_bird, row), lang);
        break;
#endif
    case VIEW_AF_OPT:
    case VIEW_AF_MORE:
#ifdef Z8_BIRD_AF
        if (row == 14u) { wb_cat_w(b, pick4(z8_bird_menu_title(0), lang)); b->arrow = 1; }
        else
#endif
        if (row == 10u) { wb_cat_w(b, pick4(&k_af_more, lang)); b->arrow = 1; }
        else if (row == 13u) wb_kv_lbl(b, &k_af_bird, s->af_bird_on ? &k_on : &k_off, lang);
        else if (row == 11u) wb_kv_lbl(b, &k_af_follow, s->af_follow_subject ? &k_on : &k_off, lang);
        else if (row == 1u) wb_kv_lbl(b, &k_af_master, s->af_master_on ? &k_on : &k_off, lang);
        else if (row == 3u) {
            wb_kv_lbl(b, &k_af_sticky, (s->af_pol_feat_mask & Z8_POL_FEAT_STICKY) ? &k_on : &k_off, lang);
        } else if (row == 4u) {
            wb_kv_lbl(b, &k_af_coast, (s->af_pol_feat_mask & Z8_POL_FEAT_COAST_REACQ) ? &k_on : &k_off, lang);
        } else if (row == 5u) {
            wb_kv_lbl(b, &k_af_part, (s->af_pol_feat_mask & Z8_POL_FEAT_PART_STAB) ? &k_on : &k_off, lang);
        } else if (row == 6u) {
            wb_kv_lbl(b, &k_af_depth, (Z8_AF_EFFECTIVE_B1(s->af_preset, s->af_b1_feat_mask) & Z8_B1_FEAT_DEPTH_SHRINK) ? &k_on : &k_off, lang);
        } else if (row == 7u) {
            wb_kv_lbl(b, &k_af_wave2, s->af_wave2_on ? &k_on : &k_off, lang);
        }
        break;

    case VIEW_FEATURE:
        format_feature(u->feature, &z8_features[u->feature].rows[row - 1u], lang, b);
        break;

    case VIEW_DIAG:
        if (row == 1u) {
#ifdef Z8_MENU_BUILD
            wb_kv_a(b, &k_dg_fw, "C " Z8_MENU_BUILD, lang);
#else
            wb_kv_a(b, &k_dg_fw, "Z8", lang);
#endif
        } else if (row == 2u) {
            wb_cat_w(b, pick4(&k_dg_saves, lang));
            wb_cat_a(b, ": OK "); wb_cat_u32(b, s->cfg_saves_ok);
            wb_cat_a(b, " ERR "); wb_cat_u32(b, s->cfg_saves_err);
        } else if (row == 3u) {
            wb_cat_a(b, "LP:"); wb_cat_u32(b, s->live_tx);
            wb_cat_a(b, " FS:"); wb_cat_u32(b, s->fs_status.photo_applied);
            wb_cat_a(b, " XM6:"); wb_cat_u32(b, s->fs_status.xm6_still_ok);
        } else if (row == 4u) {
            extern uint32_t z8_nf_ptp_status_ui(uint32_t *executions_out);
            uint32_t usb_reqs = 0u;
            uint32_t usb_on = z8_nf_ptp_status_ui(&usb_reqs);
            wb_cat_a(b, "LUT:"); wb_cat_u32(b, s->lut_state.grades);
            wb_cat_a(b, " C64:"); wb_cat_u32(b, s->c64_used_slots);
            wb_cat_a(b, " USB:"); wb_cat_a(b, usb_on ? "ON" : "OFF");
            if (usb_reqs) { wb_cat_a(b, "("); wb_cat_u32(b, usb_reqs); wb_cat_a(b, ")"); }
        } else if (row == 6u) {
            const ExtLabel4 *ds = (s->xm6_diag_state == Z8_NF_XM6_DIAG_RUNNING) ? &k_diag_busy :
                                  (s->xm6_diag_state == Z8_NF_XM6_DIAG_PASS)    ? &k_diag_pass :
                                  (s->xm6_diag_state == Z8_NF_XM6_DIAG_FAIL)    ? &k_diag_fail : &k_diag_run;
            wb_kv_lbl(b, &k_fs_diag, ds, lang);
        } else if (row == 7u) {
            static const char *const phase[] = {"OFF", "PRP", "WRM", "RDY", "BSY", "ERR", "CRD"};
            wb_cat_a(b, "Live ");
            wb_cat_a(b, s->live_phase < 7u ? phase[s->live_phase] : "?");
            wb_cat_a(b, " TX "); wb_cat_u32(b, s->live_tx);
            if (s->live_tx_err) { wb_cat_a(b, " E"); wb_cat_u32(b, s->live_tx_err); }
            wb_cat_a(b, " ENC "); wb_cat_u32(b, s->live_encoded);
            wb_cat_a(b, " PB "); wb_cat_u32(b, s->live_pb_frames);
        } else if (row == 8u) {
            wb_cat_a(b, "S&Q R "); wb_cat_u32(b, s->sq_sessions);
            wb_cat_a(b, " D "); wb_cat_u32(b, s->sq_isp_dropped);
            wb_cat_a(b, " K "); wb_cat_u32(b, s->sq_hotkey_cycles);
            wb_cat_a(b, " i "); wb_cat_u32(b, s->sq_imenu_hits);
        } else if (row == 9u) {
            wb_cat_a(b, "VIP ");
            if (s->fp_models_mask & Z8_AI_MDL_FACENP_V2) wb_cat_a(b, "FN ");
            if (s->fp_models_mask & Z8_AI_MDL_A1A)       wb_cat_a(b, "A1 ");
            if (s->fp_models_mask & Z8_AI_MDL_LAND5)     wb_cat_a(b, "L5 ");
            if (s->fp_models_mask == 0u) wb_cat_a(b, "IDLE ");
            wb_cat_a(b, "P:"); wb_cat_u32(b, s->fp_promotions);
            wb_cat_a(b, " B:"); wb_cat_u32(b, s->fp_blue_recolors);
            if (s->fp_auto_learn_updates > 0u) {
                wb_cat_a(b, " L:"); wb_cat_u32(b, s->fp_auto_learn_updates);
            }
            if (s->fp_active_vip_blue && s->fp_active_vip_person >= 0) {
                wb_cat_a(b, " #");
                wb_cat_u32(b, (uint32_t)(s->fp_active_vip_person + 1));
            }
        } else if (row == 10u) {
            wb_cat_a(b, "AF P "); wb_cat_u32(b, s->af_pol_hits);
            wb_cat_a(b, " B1 "); wb_cat_u32(b, s->af_b1_hits);
            wb_cat_a(b, " W2 "); wb_cat_u32(b, s->af_w2_hits);
            if (s->af_c2_submits) { wb_cat_a(b, " C2 "); wb_cat_u32(b, s->af_c2_submits); }
            if (s->af_cfg_override) wb_cat_a(b, " CFG");
        } else if (row == 11u) {
            wb_cat_w(b, pick4(&k_lp_log, lang));
        } else {
            const ExtLabel4 *rl = u->reset_done ? &k_dg_done :
                                  u->reset_armed ? &k_dg_confirm : &k_dg_reset;
            wb_cat_w(b, pick4(rl, lang));
        }
        break;
    }
}

static void release_ui(ExtUiCtx *u) {
    if (!u || !u->page) return;
    uint8_t *page = u->page;
    if (ROM_CURRENT_PAGE() == page && same_ext_page(page)) ext_menu_cancel_bounce(page);
    u->page = NULL;
    ++u->epoch;
    u->timer_epoch = 0u;
    void (*cb)(void) = NULL;
    if (timer_active(&cb) && cb == ext_menu_timer) ROM_TIMER_CANCEL(TIMER_SLOT);
    ROM_DRAW_FENCE();
    widgets_lease(u, 0);
    u->active = 0u;
    u->bound = 0u;
}

static void maybe_timer(ExtUiCtx *u) {
    if (u && u->active && !timer_active(NULL)) {
        u->timer_epoch = u->epoch;
        if (!ROM_TIMER_START(TIMER_SLOT, 200u, ext_menu_timer)) u->timer_epoch = 0u;
    }
}

static const ExtLabel4 *view_title(const ExtUiCtx *u) {
    static const ExtLabel4 *const titles[] = {
        &k_title, &k_r_live, &k_r_filmsim, &k_r_lut, &k_r_c64, &k_r_diag, &k_r_sq,
        &k_r_face, &k_fp_list, &k_fp_list, &k_r_afopt, &k_af_more, &k_fp_enroll, &k_c64_del
    };
#ifdef Z8_UI_PLUGIN_MANAGER
    if (u->view >= VIEW_PLUGINS && plugin_entry()) return plugin_entry()->label;
#endif
#ifdef EXT_PRESENT_TABLES
    if (u->view == VIEW_LIVE_FORMAT) return &k_r_live;
#endif
    if (u->view == VIEW_MORE) return &k_more;
    if (u->view == VIEW_FEATURE) return &z8_features[u->feature].root.title;
    if (u->view == VIEW_OPTIONS) return u->options.title;
    return u->view < sizeof titles / sizeof titles[0] ? titles[u->view] : &k_title;
}

/* Dynamic filenames and third-party summaries share a single text line.
 * C3.11 uses about 20 logical pixels per Roman character and 38 per CJK
 * glyph. Keep a gutter even if the native value widget ignores clipping. */
static void fit_summary(WBuf *b) {
    if (!b->split || b->toggle) return;
    unsigned cells = 0;
    for (unsigned i = 0; i < b->len; ++i) {
        cells += b->buf[i] < 128u ? 1u : 2u;
        if (cells <= 31u) continue;
        if (b->arrow || i < b->split + 6u) {
            b->buf[b->split] = 0;
            b->len = b->split;
            b->split = 0;
        } else {
            b->buf[i-3u] = b->buf[i-2u] = b->buf[i-1u] = '.';
            b->buf[i] = 0;
            b->len = i;
        }
        break;
    }
}

/* Style 4 allocates the same 4ba7 value and 4ba8 arrow as Setup. The
 * switch variant owns a second image at +0x118. Keep it for the lifetime
 * of the widget, including when this row temporarily displays text. */
#define DRAW_SWITCH ADDR(0x403aa798)
#define DRAW_VALUE  ADDR(0x40321814)
__attribute__((noinline, section(".reserve_font_a.bind")))
static void bind_row(uint8_t *page, unsigned i, unsigned lang, WBuf *b) {
    fit_summary(b);
    unsigned id = EXT_ROW_BASE_ITEM + i;
    uint8_t *row = ROM_FIND_WIDGET(id, page + 0x18u);
    if (!row) return;
    uint8_t *value = ROM_FIND_CHILD(page, id, VALUE_CHILD);
    void *arrow = ROM_FIND_CHILD(page, id, ARROW_CHILD);
    if (arrow) ROM_DYNAMIC(arrow, b->arrow);
    ROM_TOUCH(row, b->toggle ? 0x0a8902aeu : b->arrow ? 0x00890286u : 0x008902aeu);
    int16_t bounds[4];
    memcpy(bounds, row + 0x10u, sizeof bounds);
    int16_t x = bounds[0], y = bounds[1];
    int16_t end = b->arrow ? 604 : 624;
    if (value) {
        uintptr_t draw = b->toggle ? DRAW_SWITCH : DRAW_VALUE;
        void *image = (void *)ld_ptr(value + 0x118u);
        if (image) ROM_DYNAMIC(image, !!b->toggle);
        memcpy(value + 0x48u, &draw, sizeof draw);
        ROM_DYNAMIC(value, !!b->split);
        if (b->split) {
            const uint16_t *v = (b->split + 2u <= b->len) ? (b->buf + b->split + 2u) : (b->buf + b->len);
            b->buf[b->split] = 0;
            if (b->toggle) {
                int16_t box[] = {x+498, y, x+608, y+56};
                ROM_RECT(value, box);
                ROM_BIND_TEXT(value, 0, 0);
                ROM_SWITCH(value, b->toggle == 2);
                end = 490;
            } else {
                /* Keep short values against the native right margin. Allow
                 * longer localized choices to use the free space after the label. */
                unsigned width = 24;
                for (unsigned j = 0; j < b->split; ++j)
                    width += b->buf[j] < 128u ? 20u : 38u;
                if (width > 490u) width = 490u;
                /* Setup resets the 4ba7 right edge to 608 after entry.
                 * Keep that edge on refresh too. Put the arrow gutter in
                 * the right-aligned text so values never jump on a toggle. */
                if (b->arrow && b->len < 63u) {
                    b->buf[b->len++] = ' ';
                    b->buf[b->len] = 0;
                }
                int16_t box[] = {x+(int16_t)width, y+8, x+608, y+48};
                ROM_RECT(value, box);
                memcpy(value + 0xc0u, box, sizeof box);
                bind_wide_slot(value, EXT_CHILD_ROWS+i, lang, v);
                ROM_ALIGN(value, 2u);
                end = (int16_t)width - 8;
            }
            ROM_DIRTY(value, 1u);
        }
    }
    int16_t text[] = {x+6, y+8, x+end, y+48};
    memcpy(row + 0xc0u, text, sizeof text);
    bind_wide_slot(row, i, lang, b->buf);
}

/* Discard the old selection on redraw or before interpreting a queued OK.
 * A card edge can occur while the stock menu keeps the old page open. */
static int expired_options(const ExtUiCtx *u) {
#ifndef Z8_ALL_CONFIGS_PERSIST
    return u->view == VIEW_OPTIONS && u->options.module &&
           !z8_features[u->option_feature].file[0] &&
           u->option_epoch != z8_features_session_epoch();
#else
    (void)u;
    return 0;
#endif
}

__attribute__((section(".menu_render")))
static void render_view(ExtUiCtx *u, uint8_t *page, int relayout, int restore_position) {
    ExtSnapshot snap;
    ext_cfg_snapshot(&snap);
    uint32_t lang = ROM_LANGUAGE();
    u->help_safe = !snap.safe_bypass ? 0u : (snap.bypass_reason == Z8_NF_BYPASS_SAFE_FLAG ? 2u : 1u);
    u->help_empty = !snap.fp_person_count;
    if (expired_options(u)) {
        u->view = u->option_parent;
        relayout = restore_position = 1;
    }
    if ((snap.safe_bypass && u->view != VIEW_ROOT && u->view != VIEW_DIAG) ||
        (u->view == VIEW_AF_MORE && (snap.af_birds || !snap.af_master_on))) {
        u->view = snap.safe_bypass ? VIEW_ROOT : VIEW_AF_OPT;
        relayout = 1;
    }
    uint32_t cnt = view_row_count(u->view, u->feature, &snap);
    if (u->view == VIEW_OPTIONS) {
        unsigned n = option_items(u);
        cnt = n + (u->option_first != 0) + (u->option_first + n < u->options.count);
    }
    if (u->view == VIEW_C64_DEL) {
        u->c64_del_count = ext_cfg_list_c64_slots(u->c64_del_items, 110u);
        if (u->c64_del_count > 110u) u->c64_del_count = 110u;
        uint32_t max_p = (u->c64_del_count > 0u) ? ((u->c64_del_count - 1u) / C64_DEL_PAGE_SIZE) : 0u;
        if (u->c64_del_page > max_p) u->c64_del_page = max_p;
        cnt = c64_del_layout(u->c64_del_count, u->c64_del_page, NULL, NULL, NULL, NULL);
    }

#ifdef EXT_PRESENT_TABLES
    const Z8UiPage *table = present_page(u->view);
    if (table) cnt = z8ui_layout(table, &snap, u->keys);
#ifdef Z8_UI_PLUGIN_MANAGER
    const Z8UiRow *manager = plugin_entry();
    int add_plugin = !snap.safe_bypass && u->view == plugin_parent() && manager &&
                     z8ui_state(manager, &snap) != Z8UI_HIDE;
    if (add_plugin) ++cnt;
#endif
#endif
    if (!cnt || cnt > EXT_CHILD_ROWS) return;
    /* Only invalidate the native scroll surface for visible changes. */
    uint32_t h = snap.safe_bypass ^ (snap.bypass_reason << 4) ^ (snap.active_drive << 12) ^ (snap.af_birds << 20);
    for (uint32_t i=0; i<cnt; ++i) {
        WBuf row;
#ifdef Z8_UI_PLUGIN_MANAGER
        if (add_plugin && i + 1u == cnt) u->keys[i] = EXT_PLUGIN_KEY;
        else
#endif
#ifdef EXT_PRESENT_TABLES
        if (!table)
#endif
        u->keys[i] = (uint8_t)menu_key(u->view, i, &snap);
        format_row(u, &snap, u->keys[i], lang, &row);
#ifdef EXT_PRESENT_TABLES
        const Z8UiRow *entry = present_row(u->view, u->keys[i]);
        if (entry) {
            int speed_gray = ext_page_speed_gray(u, entry, snap.safe_bypass ? 1 : 0);
            h = (h * 16777619u) ^ z8ui_state(entry, &snap) ^ (speed_gray ? 2u : 0u) ^ u->keys[i];
        } else {
            h = (h * 16777619u) ^
                (ext_speed_disabled_row(u->view, u->keys[i], snap.safe_bypass ? 1 : 0) ? 2u : 0u);
        }
#endif
        h = (h * 16777619u) ^ ext_crc32_ieee((const uint8_t *)row.buf, (row.len+1u)*2u);
    }
    h ^= (u->view << 24u) ^ (lang << 16u) ^ (u->reset_armed << 8u) ^
         (u->face_sel_slot << 4u) ^ (u->face_video_warn << 3u) ^ (u->face_del_armed << 2u) ^ u->reset_done ^
         (u->c64_del_page << 12u) ^ (u->c64_del_armed_idx << 5u);

    if (!u->bound || relayout || cnt != u->row_count || lang != u->language || h != u->last_hash) {
        if (lang != u->language && u->bound) {
            void *ff = font_rec_ptr(FONT_FILE);
            void *fw = font_rec_ptr(FONT_WIDE);
            if (ff) memcpy(ff, u->saved_fonts[0], sizeof(u->saved_fonts[0]));
            if (fw) memcpy(fw, u->saved_fonts[1], sizeof(u->saved_fonts[1]));
        }
        if (!u->bound || relayout || cnt != u->row_count) {
            if (!relayout && u->bound && cnt != u->row_count) {
                remember(u);
                restore_position = 1;
            }
            apply_layout(u, page, cnt, restore_position);
            u->row_count = cnt;
        }
        for (uint32_t i = 0u; i < cnt; ++i) {
            WBuf wb;
            format_row(u, &snap, u->keys[i], lang, &wb);
            bind_row(page, i, lang, &wb);
#ifdef EXT_PRESENT_TABLES
            const Z8UiRow *entry = present_row(u->view, u->keys[i]);
            int gray = entry ? (z8ui_state(entry, &snap) != Z8UI_SHOW ||
                                ext_page_speed_gray(u, entry, snap.safe_bypass ? 1 : 0))
                             : ext_speed_disabled_row(u->view, u->keys[i],
                                                      snap.safe_bypass ? 1 : 0);
            ROM_ITEM_GRAY(page, EXT_ROW_BASE_ITEM + i, gray);
#endif
        }
        void *title = ROM_FIND_WIDGET(TITLE_WIDGET, page + 0x18u);
        bind_wide_slot(title, TITLE_SLOT, lang, pick4(view_title(u), lang));
        ROM_HELP_LAYOUT(page);
        int initial = !u->bound;
        u->bound = 1u;
        u->language = lang;
        u->last_hash = h;
        ROM_MARK(page + 0x18u, ADDR(0x403efe48));
        /* The stock page dispatcher submits the first composed frame.
         * Never submit the uninitialized transition surface from entry. */
        if (!initial) ROM_REDRAW(ADDR(0x403efe74), 3u, 7u);
    }
    maybe_timer(u);
}

/* ============================================================================
 * 6. Native Page 0x5D5 Lifecycle & Input Callbacks
 * ============================================================================ */
int ext_menu_entry(void *page) {
    if (!same_ext_page(page)) return 0;
    ExtUiCtx *u = ui_ctx_get(1);
    if (!u) return 0;
    uint32_t restore_help = 0u;
    if (!u->active || u->page != page) {
        uint32_t hp = u->help_pending, hv = u->help_saved_view;
        release_ui(u);
        u->page = (uint8_t *)page;
        u->active = 1u;
        ++u->epoch;
        u->view = hp ? hv : VIEW_ROOT;
        u->help_pending = 0u;
        restore_help = hp;
        u->bound = 0u;
        if (!hp) memset(u->positions, 0, sizeof u->positions);
        u->reset_armed = 0u;
        u->reset_done = 0u;
        u->language = UINT32_MAX;
        widgets_lease(u, 1);
    } else {
        u->help_pending = 0u;
    }
    if (u->resume_source) {
        u->resume_source = 0u;
        u->view = VIEW_PHOTO_SOURCE;
    }
    render_view(u, (uint8_t *)page, !u->bound, restore_help);
    return 0;
}

int ext_menu_exit(void *page) {
    ExtUiCtx *u = ui_ctx_get(0);
    if (u && u->active && u->page == page) release_ui(u);
    return 0;
}

int ext_menu_refresh(void *page) {
    ExtUiCtx *u = ui_ctx_get(0);
    if (!u || !u->active || u->page != page || !same_ext_page(page)) return 0;
    u->resume_source = 0u; /* Parent stayed on the navigation stack. */
    u->help_pending = 0u;
    render_view(u, (uint8_t *)page, 0, 0);
    return 0;
}

void ext_menu_timer(void) {
    ExtUiCtx *u = ui_ctx_get(0);
    if (!u || !u->active || !u->timer_epoch || u->timer_epoch != u->epoch) return;
    void *cur = ROM_CURRENT_PAGE();
    if (!cur || !same_ext_page(u->page)) {
        release_ui(u);
        return;
    }
    if (cur != u->page) {
        if (ld_ptr((const uint8_t *)cur + 8u) == (uintptr_t)u->page || u->help_pending) return;
        release_ui(u);
        return;
    }
    if (ext_menu_touch_busy()) {
        maybe_timer(u);
        return;
    }
    render_view(u, u->page, 0, 0);
}

static void leave_subview(ExtUiCtx *u) {
    u->reset_armed = u->reset_done = u->face_del_armed = u->face_video_warn = 0u;
    u->c64_del_armed_idx = 0u;
    switch (u->view) {
#ifdef EXT_PRESENT_TABLES
    case VIEW_LIVE_FORMAT: u->view = VIEW_LIVE; break;
#ifdef Z8_UI_PLUGIN_MANAGER
    case VIEW_PLUGINS: u->view = plugin_parent(); break;
    case VIEW_PLUGIN_LCD: case VIEW_PLUGIN_EVF:
    case VIEW_PICK_LCD: case VIEW_PICK_EVF:
        u->view = present_page(u->view)->parent;
        break;
#endif
#endif
    case VIEW_OPTIONS: u->view = u->option_parent; break;
    case VIEW_FEATURE: u->view = module_parent(u->feature); break;
    case VIEW_C64_DEL: u->view = VIEW_C64; break;
    case VIEW_BIRD:
    case VIEW_AF_MORE: u->view = VIEW_AF_OPT; break;
    case VIEW_PHOTO_SOURCE:
        u->view = u->face_sel_slot < 8u ? VIEW_FACE_DETAIL :
                  u->face_sel_slot == 9u ? VIEW_FACE_LIST : VIEW_FACEPRIO;
        if (u->face_sel_slot >= 8u) u->face_sel_slot = 0u;
        break;
    case VIEW_FACE_DETAIL: u->view = VIEW_FACE_LIST; break;
    case VIEW_FACE_LIST: u->view = VIEW_FACEPRIO; break;
    default: u->view = VIEW_ROOT; break;
    }
    render_view(u, u->page, 1, 1);
}

int ext_menu_help_action(void *action_arg) {
    ExtMenuAction *a = (ExtMenuAction *)action_arg;
    ExtUiCtx *u = ui_ctx_get(0);
    if (a && u && u->active && u->page == a->page && same_ext_page(a->page)) {
        remember(u);
        u->help_tip = current_help();
        u->help_saved_view = u->view;
        u->help_pending = 1u;
    }
    return 0;
}

int ext_menu_back_action(void *action_arg) {
    ExtMenuAction *a = (ExtMenuAction *)action_arg;
    if (!a) return 0;
    ExtUiCtx *u = ui_ctx_get(0);
    if (u && u->active && u->page == a->page && same_ext_page(a->page) && u->view != VIEW_ROOT) {
        a->target = UI_STAY;
        leave_subview(u);
    } else if (a->event == UI_LEFT || a->event == UI_TOUCH_BACK) {
        ROM_STOCK_BACK_ACTION(a);
    }
    return 0;
}

ENROLL_WIRE_SECTION __attribute__((unused)) static int ext_try_start_face_enroll(ExtUiCtx *u, int32_t slot) {
    if (ext_is_video_mode()) {
        u->face_video_warn = 1u;
        return 0; /* Video mode: remain in menu displaying "Switch to Photo Mode" */
    }
    u->face_video_warn = 0u;
    z8_face_enroll_start(slot);
    release_ui(u);
    ROM_EXIT_MENU_TO_LV();
    return 1;
}

int ext_menu_activate(void *action_arg) {
    ExtMenuAction *a = (ExtMenuAction *)action_arg;
    ExtUiCtx *u = ui_ctx_get(0);
    if (!a || !u || !u->active || u->page != a->page || !same_ext_page(a->page)) return 0;
    uint32_t ev = a->event;
    if (ev != 0x286u && ev != 0x28bu && ev != 0x29fu && ev != 0x2aeu) return 0;
    uint32_t row = abs_row(u->page);
    if (row >= u->row_count) return 0;

    ExtSnapshot s;
    ext_cfg_snapshot(&s);
    uint32_t index = row;
    row = u->keys[index];
    if (expired_options(u) || !!s.safe_bypass != !!u->help_safe ||
        (s.safe_bypass && u->view != VIEW_ROOT && u->view != VIEW_DIAG)) {
        render_view(u, u->page, 1, 0);
        return 0;
    }
    if (u->view == VIEW_AF_OPT &&
        (index >= af_count(&s) || row != menu_key(u->view, index, &s))) {
        render_view(u, u->page, 1, 0);
        return 0;
    }
    if (u->view == VIEW_AF_MORE && (s.af_birds || !s.af_master_on)) {
        render_view(u, u->page, 1, 0);
        return 0;
    }

#ifdef EXT_PRESENT_TABLES
    const Z8UiRow *entry = present_row(u->view, row);
    if (entry) {
        const Z8UiPage *page = present_page(u->view);
        uint8_t shown[EXT_CHILD_ROWS];
        if (s.safe_bypass || ext_speed_disabled_row(u->view, row, s.safe_bypass ? 1 : 0) ||
            z8ui_state(entry, &s) != Z8UI_SHOW ||
            (page && (index >= z8ui_layout(page, &s, shown) || shown[index] != row))) {
            render_view(u, u->page, 1, 0);
            return 0;
        }
        remember(u);
        uint32_t next = z8ui_press(entry, &s);
        a->target = UI_STAY;
        if (next == Z8UI_LEAVE) leave_subview(u);
        else {
            int move = next < Z8UI_VIEW_COUNT && present_page(next);
            if (move) u->view = next;
            render_view(u, u->page, move, 0);
        }
        return 0;
    }
#endif
    if (ext_speed_disabled_row(u->view, row, s.safe_bypass ? 1 : 0)) {
        return 0;
    }
    int choosing = u->view == VIEW_OPTIONS;
    uint32_t choice = 0;
    if (choosing) {
        uint32_t n = option_items(u);
        if (index >= n) {
            if (index == n && u->option_first) u->option_first -= OPTION_BATCH;
            else if (u->option_first + n < u->options.count) u->option_first += n;
            render_view(u, u->page, 1, 0);
            return 0;
        }
        choice = u->option_first + index;
        row = u->option_key;
        if (choice == u->options.selected || choice >= u->options.count ||
            (u->option_parent == VIEW_AF_OPT &&
             (s.af_birds || (row != 12u && !s.af_master_on) || (row == 2u && s.af_follow_subject)))) {
            leave_subview(u);
            return 0;
        }
        if (u->options.module) {
            z8_features_select(u->option_feature, u->options.module, choice);
            leave_subview(u);
            return 0;
        }
        u->view = u->option_parent;
    } else {
        remember(u);
#ifndef Z8_ALL_CONFIGS_PERSIST
        u->option_epoch = z8_features_session_epoch();
#endif
        if (!s.safe_bypass && row_options(u->view, u->feature, row, &s, &u->options)) {
            u->option_key = row;
            u->option_parent = u->view;
            u->option_feature = module_list(u->view) ? row - EXT_ROOT_FEATURES : u->feature;
            u->option_first = (u->options.selected / OPTION_BATCH) * OPTION_BATCH;
            u->view = VIEW_OPTIONS;
            render_view(u, u->page, 1, 0);
            return 0;
        }
    }

    if (s.safe_bypass && u->view == VIEW_ROOT) {
        if (row == 1u && s.bypass_reason != Z8_NF_BYPASS_SAFE_FLAG) {
            ext_cfg_request_action(Z8_NF_ACT_INIT_DIR);
            render_view(u, u->page, 0, 0);
        } else if (row == 2u) {
            u->view = VIEW_DIAG;
            render_view(u, u->page, 1, 0);
        }
        return 0;
    }

    if (module_list(u->view)) {
        if (row == EXT_MORE_KEY && EXT_HAS_MORE) {
            u->view = VIEW_MORE;
            render_view(u, u->page, 1, 0);
            return 0;
        }
        uint32_t feature = row - EXT_ROOT_FEATURES;
        int is_feature = row >= EXT_ROOT_FEATURES && feature < z8_feature_menus;
        if (is_feature && !z8_features[feature].row_count) {
            z8_features_press(feature, &z8_features[feature].root);
            render_view(u, u->page, 0, 0);
        } else if (row <= 3u || row == 5u || row == 6u || row == 7u || is_feature || row == EXT_ROOT_DIAG_ROW) {
            u->view = (row == 0u) ? VIEW_LIVE :
                      (row == 1u) ? VIEW_FILMSIM :
                      (row == 2u) ? VIEW_LUT :
                      (row == 3u) ? VIEW_C64 :
                      (row == 5u) ? VIEW_SQ :
                      (row == 6u) ? VIEW_FACEPRIO :
                      (row == 7u) ? VIEW_AF_OPT :
                      is_feature ? VIEW_FEATURE :
                      VIEW_DIAG;
            u->feature = is_feature ? feature : 0u;
            u->reset_armed = 0u;
            u->reset_done = 0u;
            u->face_del_armed = 0u;
            u->face_video_warn = 0u;
            render_view(u, u->page, 1, 0);
        } else if (row == 4u) {
            ext_cfg_apply_portrait(s.portrait_on ? 0u : 1u);
            render_view(u, u->page, 0, 0);
        }
        return 0;
    }

    switch (u->view) {
    case VIEW_LIVE:
        if (row == 1u) ext_cfg_apply_live(s.live_req ? 0u : 1u, s.live_mute, s.live_pb_key);
        else if (row == 2u) ext_cfg_apply_live_format((uint8_t)choice);
        else if (row == 3u) ext_cfg_apply_live(s.live_req, !s.live_mute, s.live_pb_key);
        else if (row == 4u) ext_cfg_apply_live(s.live_req, s.live_mute, choice ? 9u : 0u);
        else if (row == 5u) ext_cfg_apply_live_storage(choice ? 2u : 0u);
        break;

    case VIEW_FILMSIM: {
        Z8FilmSimConfig c = s.fs_cfg;
        switch (row) {
        case 1:
            c.film_style = c.film_style == Z8_STYLE_NIKON_ZF ? Z8_STYLE_OFF : Z8_STYLE_NIKON_ZF;
            if (c.film_style == Z8_STYLE_NIKON_ZF && !c.zf_intensity) c.zf_intensity = 3u;
            break;
        case 2:
            c.zf_intensity = (uint8_t)choice;
            c.film_style = choice ? Z8_STYLE_NIKON_ZF : Z8_STYLE_OFF;
            break;
        case 3: c.zf_size = (uint8_t)(choice + 1u); break;
        case 4: c.zf_blur_mode = (uint8_t)choice; break;
        case 5: c.hdf_level = (uint8_t)choice; break;
        case 6: c.hdf_style = (uint8_t)choice; break;
        case 7: c.live_link = !c.live_link; break;
        case 8: c.wysiwyg_preview = !c.wysiwyg_preview; break;
        default: return 0;
        }
        ext_cfg_apply_filmsim(&c);
        break;
    }

    case VIEW_LUT:
        if (row == 1u) ext_cfg_apply_lut(s.lut_state.master_on ? 0u : 1u, s.lut_state.preview_on, s.lut_state.still_on, s.lut_state.live_on);
        else if (row == 2u) ext_cfg_apply_lut(s.lut_state.master_on, s.lut_state.preview_on ? 0u : 1u, s.lut_state.still_on, s.lut_state.live_on);
        else if (row == 3u) ext_cfg_apply_lut(s.lut_state.master_on, s.lut_state.preview_on, s.lut_state.still_on ? 0u : 1u, s.lut_state.live_on);
        else if (row == 4u) ext_cfg_apply_lut(s.lut_state.master_on, s.lut_state.preview_on, s.lut_state.still_on, s.lut_state.live_on ? 0u : 1u);
        else if (row == 5u) ext_cfg_apply_lut_np3_off(s.lut_np3_off ? 0u : 1u);
        else if (row == 6u) ext_cfg_clear_lut();
        else if (row == 7u) ext_cfg_reset_lut_preview();
        break;

    case VIEW_C64:
        if (row == 1u) {
            ext_cfg_apply_c64_limit(slot_limits[choice]);
        } else if (row == 2u) {
            ext_cfg_apply_c64_hide_c20(s.c64_hide_c20 ? 0u : 1u);
        } else if (row == 3u) {
            u->c64_del_page = 0u;
            u->c64_del_armed_idx = 0u;
            u->view = VIEW_C64_DEL;
            render_view(u, u->page, 1, 0);
            return 0;
        } else if (row == 4u) {
            ext_cfg_apply_pref_drive(choice);
        } else if (row == 5u) {
            ext_cfg_request_action(Z8_NF_ACT_C64_SYNC);
        }
        break;

    case VIEW_C64_DEL: {
        uint32_t start = 0u, items = 0u, has_prev = 0u, has_next = 0u;
        (void)c64_del_layout(u->c64_del_count, u->c64_del_page, &start, &items, &has_prev, &has_next);
        if (u->c64_del_count == 0u) break;
        if (row >= 1u && row <= items) {
            uint32_t idx = u->c64_del_items[start + (row - 1u)].idx;
            if (u->c64_del_armed_idx == idx + 1u) {
                u->c64_del_armed_idx = 0u;
                (void)ext_cfg_delete_c64_slot(idx);
                render_view(u, u->page, 1, 0);
                return 0;
            }
            u->c64_del_armed_idx = idx + 1u;
        } else if (has_prev && row == 1u + items) {
            u->c64_del_armed_idx = 0u;
            if (u->c64_del_page > 0u) --u->c64_del_page;
            render_view(u, u->page, 1, 0);
            return 0;
        } else if (has_next) {
            u->c64_del_armed_idx = 0u;
            ++u->c64_del_page;
            render_view(u, u->page, 1, 0);
            return 0;
        }
        break;
    }

    case VIEW_SQ:
        if (row == 1u) {
            ext_cfg_apply_sq_master(s.sq_master_on ? 0u : 1u);
        } else if (row == 3u) {
            ext_cfg_apply_sq_reset_mode();
        }
        break;

    case VIEW_FACEPRIO:
        if (row == 1u) {
            ext_cfg_apply_faceprio(face_modes[choice], s.fp_blue_box_on, s.fp_sensitivity,
                                   s.fp_multi_vip_policy, s.fp_hotkey_btn);
        } else if (row == 2u) {
            if (s.fp_enroll_state != Z8_ENROLL_IDLE) {
                z8_face_enroll_cancel();
            } else if (!s.safe_bypass) {
                u->face_sel_slot = 8u;
                u->view = VIEW_PHOTO_SOURCE;
                u->face_video_warn = 0u;
                render_view(u, u->page, 1, 0);
                return 0;
            }
        } else if (row == 3u) {
            if (!s.safe_bypass && s.fp_enroll_state == Z8_ENROLL_IDLE) {
                /* P0: Launch Nikon-aesthetic 2x4 Avatar Grid (reuses 912 KB inspector canvas!) */
                z8_p0_grid_open(0u);
                release_ui(u);
                ROM_EXIT_MENU_TO_LV();
                return 0;
            }
            u->face_del_armed = 0u;
            u->view = VIEW_FACE_LIST;
            render_view(u, u->page, 1, 0);
            return 0;
        } else if (row == 4u) {
            ext_cfg_apply_faceprio(s.fp_mode, s.fp_blue_box_on ? 0u : 1u, s.fp_sensitivity,
                                   s.fp_multi_vip_policy, s.fp_hotkey_btn);
        } else if (row == 5u) {
            uint32_t ns = choice;
            ext_cfg_apply_faceprio(s.fp_mode, s.fp_blue_box_on, ns,
                                   s.fp_multi_vip_policy, s.fp_hotkey_btn);
        } else if (row == 6u) {
            uint32_t np = choice;
            ext_cfg_apply_faceprio(s.fp_mode, s.fp_blue_box_on, s.fp_sensitivity,
                                   np, s.fp_hotkey_btn);
        } else if (row == 7u) {
            ext_cfg_apply_face_auto_learn(s.fp_auto_learn_on ? 0u : 1u);
        } else if (row == 8u) {
            ext_cfg_request_action(Z8_NF_ACT_RELOAD_FACE);
        }
        break;

    case VIEW_PHOTO_SOURCE: {
        uint32_t target = (u->face_sel_slot < 8u) ? (u->face_sel_slot + 1u) : 0u;
        if (s.safe_bypass || s.fp_enroll_state != Z8_ENROLL_IDLE ||
            (target && (target > s.fp_person_count || !s.fp_persons[target - 1u].valid))) return 0;
        if (row != 1u && row != 2u) return 0;
        if (ext_is_video_mode()) {
            if (row == 1u) {
                show_photo_notice(u, a);
                return 0;
            }
            u->face_video_warn = 1u;
            break;
        }
        /* r4: Shoot-Photo (row==1) works independently of Picture Review (0x02000408) via P0DC DCF
         * write-complete observer; Album (row==2) requires playback allowed. */
        if (row == 2u && !ROM_PLAY_ALLOWED()) { u->face_video_warn = 4u + row; break; }
        if (!z8_fp_photo_session(target, row == 1u ? 1u : 0u)) { u->face_video_warn = 4u + row; break; }
        release_ui(u);
        if (row == 1u) ROM_EXIT_MENU_TO_LV(); else ROM_EXIT_MENU_TO_PLAYBACK();
        return 0;
    }
    case VIEW_FACE_LIST:
        if (s.fp_person_count == 0u) {
            if (s.safe_bypass || s.fp_enroll_state != Z8_ENROLL_IDLE) return 0;
            u->face_sel_slot = 9u; /* return to empty list */
            u->face_video_warn = 0u;
            u->view = VIEW_PHOTO_SOURCE;
            render_view(u, u->page, 1, 0);
            return 0;
        }
        if (row >= 1u && (row - 1u) < s.fp_person_count && (row - 1u) < Z8_ENROLL_MAX_UI_PERSONS &&
            s.fp_persons[row - 1u].valid) {
            u->face_sel_slot  = row - 1u;
            u->face_del_armed = 0u;
            u->view = VIEW_FACE_DETAIL;
            render_view(u, u->page, 1, 0);
            return 0;
        }
        break;

    case VIEW_FACE_DETAIL: {
        uint32_t slot = u->face_sel_slot;
        if (slot >= Z8_ENROLL_MAX_UI_PERSONS) slot = 0u;
        if (row != 8u) u->face_del_armed = 0u;
        if (row == 1u) {
            ext_cfg_apply_face_gal_op(Z8_GAL_OP_TOGGLE_ENABLE, slot);
        } else if (row == 2u) {
            if (slot > 0u) {
                ext_cfg_apply_face_gal_op(Z8_GAL_OP_MOVE_UP, slot);
                u->face_sel_slot = slot - 1u;
            }
        } else if (row == 3u) {
            if (slot + 1u < s.fp_person_count && slot + 1u < Z8_ENROLL_MAX_UI_PERSONS) {
                ext_cfg_apply_face_gal_op(Z8_GAL_OP_MOVE_DOWN, slot);
                u->face_sel_slot = slot + 1u;
            }
        } else if (row == 4u) {
            if (slot > 0u) {
                ext_cfg_apply_face_gal_op(Z8_GAL_OP_PIN_TOP, slot);
                u->face_sel_slot = 0u;
            }
        } else if (row == 5u) {
            z8_face_insp_open(slot);
            release_ui(u);
            ROM_EXIT_MENU_TO_LV();
            return 0;
        } else if (row == 6u) {
            u->view = VIEW_PHOTO_SOURCE;
            u->face_video_warn = 0u;
            render_view(u, u->page, 1, 0);
            return 0;
        } else if (row == 7u) {
            ext_cfg_apply_face_gal_op(Z8_GAL_OP_RESET_ADAPTIVE, slot);
        } else if (row == 8u) {
            if (!u->face_del_armed) {
                u->face_del_armed = 1u;
            } else {
                u->face_del_armed = 0u;
                ext_cfg_apply_face_gal_op(Z8_GAL_OP_DELETE, slot);
                u->view = VIEW_FACE_LIST;
                render_view(u, u->page, 1, 0);
                return 0;
            }
        }
        break;
    }

#ifdef Z8_BIRD_AF
    case VIEW_BIRD: {
        if (!s.af_bird_on || !row || row >= Z8_BIRD_ROWS) return 0;
        struct z8_bird_options next = s.af_bird;
        z8_bird_menu_press(&next, row);
        ext_cfg_bird_options(&next);
        break;
    }
#endif
    case VIEW_AF_OPT:
    case VIEW_AF_MORE:
        if (row == 10u || row == 14u) {
            u->view = row == 14u ? VIEW_BIRD : VIEW_AF_MORE;
            render_view(u, u->page, 1, 0);
            return 0;
        }
        if (row == 11u) {
            ext_cfg_follow_subject(!s.af_follow_subject);
        } else if (row == 13u) {
            ext_cfg_bird_af(!s.af_bird_on);
        } else if (row == 1u) {
            ext_cfg_apply_af_opt(s.af_master_on ? 0u : 1u, s.af_preset,
                                 s.af_pol_feat_mask, s.af_b1_feat_mask, s.af_wave2_on);
        } else if (row == 2u) {
            uint32_t np = choice;
            uint32_t pfm = s.af_pol_feat_mask, bfm = s.af_b1_feat_mask;
            uint8_t  w2  = (uint8_t)s.af_wave2_on;
            if (np < Z8_AF_PRESET_CUSTOM) {
                z8_af_preset_params(np, NULL, &pfm, &bfm, &w2);
                bfm |= s.af_b1_feat_mask & Z8_AF_STRATEGY_MASK;
            }
            ext_cfg_apply_af_opt(s.af_master_on, np, pfm, bfm, w2);
        } else if (row == 3u) {
            uint32_t pfm = s.af_pol_feat_mask ^ Z8_POL_FEAT_STICKY;
            ext_cfg_apply_af_opt(s.af_master_on, s.af_preset, pfm, s.af_b1_feat_mask, s.af_wave2_on);
        } else if (row == 4u) {
            uint32_t on = (s.af_pol_feat_mask & Z8_POL_FEAT_COAST_REACQ) ? 0u : 1u;
            uint32_t pfm = on ? (s.af_pol_feat_mask | Z8_POL_FEAT_COAST_REACQ)
                              : (s.af_pol_feat_mask & ~Z8_POL_FEAT_COAST_REACQ);
            uint32_t bfm = on ? (s.af_b1_feat_mask | Z8_B1_FEAT_COAST_REFRESH)
                              : (s.af_b1_feat_mask & ~Z8_B1_FEAT_COAST_REFRESH);
            ext_cfg_apply_af_opt(s.af_master_on, s.af_preset, pfm, bfm, s.af_wave2_on);
        } else if (row == 5u) {
            uint32_t on = (s.af_pol_feat_mask & Z8_POL_FEAT_PART_STAB) ? 0u : 1u;
            uint32_t pfm = on ? (s.af_pol_feat_mask | Z8_POL_FEAT_PART_STAB)
                              : (s.af_pol_feat_mask & ~Z8_POL_FEAT_PART_STAB);
            uint32_t bfm = on ? (s.af_b1_feat_mask | Z8_B1_FEAT_BIAS_CANCEL)
                              : (s.af_b1_feat_mask & ~Z8_B1_FEAT_BIAS_CANCEL);
            ext_cfg_apply_af_opt(s.af_master_on, s.af_preset, pfm, bfm, s.af_wave2_on);
        } else if (row == 6u) {
            uint32_t on = (Z8_AF_EFFECTIVE_B1(s.af_preset, s.af_b1_feat_mask) & Z8_B1_FEAT_DEPTH_SHRINK) ? 0u : 1u;
            uint32_t mask = Z8_B1_FEAT_PART_TIGHTEN | Z8_B1_FEAT_DEPTH_SHRINK;
            uint32_t bfm = on ? ((s.af_b1_feat_mask | mask) & ~Z8_AF_DEPTH_VETO)
                              : ((s.af_b1_feat_mask & ~mask) | Z8_AF_DEPTH_VETO);
            ext_cfg_apply_af_opt(s.af_master_on, s.af_preset, s.af_pol_feat_mask, bfm, s.af_wave2_on);
        } else if (row == 7u) {
            uint32_t nw2 = s.af_wave2_on ? 0u : 1u;
            uint32_t bfm = nw2 ? (s.af_b1_feat_mask | Z8_B1_FEAT_WAVE2_MBOX)
                               : (s.af_b1_feat_mask & ~Z8_B1_FEAT_WAVE2_MBOX);
            ext_cfg_apply_af_opt(s.af_master_on, s.af_preset, s.af_pol_feat_mask, bfm, nw2);
        } else if (row == 8u) {
            uint32_t next = choice;
            uint32_t bfm = (s.af_b1_feat_mask & (Z8_B1_FEAT_ALL | Z8_AF_DEPTH_VETO)) | (next << Z8_AF_STRATEGY_SHIFT);
            ext_cfg_apply_af_opt(s.af_master_on, s.af_preset, s.af_pol_feat_mask, bfm, s.af_wave2_on);
        } else if (row == 12u) {
            ext_cfg_apply_af_c2(c2_modes[choice]);
        }
        break;

    case VIEW_FEATURE:
        z8_features_press(u->feature, &z8_features[u->feature].rows[row - 1u]);
        break;

    case VIEW_DIAG:
#ifdef Z8_INTERNAL_FWEXT
        if (choosing && !s.safe_bypass && row == 14u) {
            if (u->options.title == &k_confirm_purge) {
                if (choice == 1u) fx_request(FX_PURGE);
            } else if (choice == 2u) {
                static const ExtLabel4 *const answers[] = {&k_skip, &k_erase_yes};
                u->options = (ExtOptions){&k_confirm_purge, answers, NULL, 2, 0};
                u->option_first = 0;
                u->view = VIEW_OPTIONS;
                render_view(u, u->page, 1, 0);
                return 0;
            } else if (choice == 4u) {
                fx_request(FX_INSPECT);
            } else if (choice == 1u || choice == 3u) {
                fx_request(choice == 1u ? FX_COLLECT : FX_RESUME);
            }
        }
        if (choosing && !s.safe_bypass && (row == 12u || row == 13u))
            fx_request(row == 12u ? FX_USE_CARD + choice :
                           choice >= 3u ? FX_IMPORT_APPS + choice - 3u : FX_IMPORT + choice - 1u);
#endif
        if (row == 11u && !s.safe_bypass) {
            ext_cfg_request_action(Z8_NF_ACT_FLUSH_LP_LOG);
        } else if (row == 6u && !s.safe_bypass) {
            ext_cfg_request_action(Z8_NF_ACT_XM6_DIAG);
        } else if (row == 5u && !s.safe_bypass) {
            if (!u->reset_armed) {
                u->reset_armed = 1u;
                u->reset_done = 0u;
            } else {
                u->reset_armed = 0u;
                u->reset_done = 1u;
                ext_cfg_request_action(Z8_NF_ACT_RESET_ALL);
            }
        }
        break;
    }

    render_view(u, u->page, choosing, choosing);
    return 0;
}

#endif /* !V71R7_HOST_TEST */

#endif /* native menu */
