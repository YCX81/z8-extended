/* SPDX-License-Identifier: GPL-3.0-only
 * Nikon Z8 C3.11 Native Pure-EL1 Setup Menu UI Controller (Page 0x5D5).
 *
 * ZERO-GLOBAL, STRICT SCALAR (-mgeneral-regs-only, 0 FP/NEON, 0 .data/.bss).
 * Follows the proven native Nikon page lifecycle from photo_ui.c:
 *   - Setup Menu (Page 0x297) Row 0 ("Z8 Extensions / Z8 扩展设置") -> Page 0x5D5.
 *   - Root view + 5 in-page sub-views (Live Photo, FilmSim/HDF, 3D LUT, C64/Card,
 *     Diagnostics & Reset) + inline Portrait Video toggle + Safe Bypass guidance.
 *   - 4-language UTF-16LE (EN, zh-CN, zh-TW, JA), 100% audited for 0 missing glyphs
 *     against Stage 3 CJK fonts by gen_ext_menu_tables.py!
 *   - ZERO card I/O on GUI thread; every toggle applies instantaneously in EL1 and
 *     marks a deferred save bit for CPU2 prio-30 worker ext_cfg.c.
 */
#include "ext_menu_text.h"
#include "z8_features.h"
/* The controller itself is built for the camera and for tests/ui/menu_sim.c;
 * the other host tests only use the tables and pure helpers. */
#if !defined(V71R7_HOST_TEST) || defined(Z8_MENU_SIM)
#define EXT_MENU_CONTROLLER 1
#endif
#ifdef EXT_MENU_CONTROLLER
#include "z8_display_menu.h"
_Static_assert(sizeof(FxNativePage) == 96u, "C3.11 page stride");
#endif
#include "z8_voice_prompt.h"
#include "z8_face_vault.h"
#include "z8_p0_ux_bridge.h"
#ifdef __clang__
#define EXT_Z8UI_SEC        __attribute__((section(".z8ui.ext_menu"), noinline, minsize))
#define EXT_Z8UI_MINSIZE    __attribute__((noinline, minsize))
#else
#define EXT_Z8UI_SEC        __attribute__((section(".z8ui.ext_menu"), noinline))
#define EXT_Z8UI_MINSIZE    __attribute__((noinline))
#endif

#if defined(Z8_UI_LVGL) && Z8_UI_LVGL
#define EXT_USE_Z8UI 1
#define EXT_Z8UI_MAX_ROWS     32u
#define EXT_Z8UI_MAX_FEATURES 20u
#include "z8ui_shared_host.h"
#else
#define EXT_USE_Z8UI 0
#endif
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
#define ADDR(address)     UINT64_C(address)
#endif
#define PHOTO_VIDEO_SW_VA         ADDR(0xa03bd062c)
#define PHOTO_VIDEO_LEVER_VA      ADDR(0xa03d7c94c)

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
#ifndef EXT_Z8UI_HOST_MODEL_TEST
#define ROM_LANGUAGE          FN(0x4032db54, uint32_t (*)(void))
#endif
#define ROM_TEXT_FONT         FN(0x4032e19c, uint32_t (*)(uint32_t, uint32_t))
#define ROM_HELP_LAYOUT       FN(0x403b0c90, void (*)(void *))
#define ROM_ROW_COUNT         FN(0x403afed4, uint32_t (*)(void *))
#define ROM_ITEM_GRAY         FN(0x403b1a5c, void (*)(void *, uint32_t, uint32_t))
#define ROM_ROW_DISABLE       FN(0x403b1ed0, void (*)(void *, uint32_t, uint32_t))
#define ROM_ROW_FOCUS         FN(0x403aff78, void (*)(void *, uint32_t, uint32_t))
#define ROM_ROW_DRAW          UINT64_C(0x4031f060)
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
#ifndef EXT_Z8UI_HOST_MODEL_TEST
#define ROM_STOCK_UP_ACTION   FN(0x403b1b74, int (*)(void *))
#define ROM_STOCK_DOWN_ACTION FN(0x403b1b8c, int (*)(void *))
#endif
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
    TITLE_STATUS   = 0x1405u,
    END_BAR_ITEM   = 0x4ba3u,
    VALUE_CHILD    = 0x4ba7u,
    TEXT_BASE      = 0xfcu,
    EXT_STATUS_SLT = EXT_CHILD_ROWS, /* slot 14 for header status */
    FONT_FILE      = 0x207u,
    FONT_WIDE      = 0x21fu,
    UI_LEFT        = 0x285u,
    UI_TOUCH_BACK  = 0x2a0u,
    UI_STAY        = 0x68cu
};


/* Rows of modules with a module.json follow the fixed rows of the main list. */
#define EXT_ROOT_FEATURES    8u
#define EXT_ROOT_DIAG_ROW    (EXT_ROOT_FEATURES + z8_feature_menus)
#define EXT_ROOT_BACK_ROW    (EXT_ROOT_DIAG_ROW + 1u)
#define EXT_ROOT_ROW_COUNT   (EXT_ROOT_BACK_ROW + 1u)

/* ============================================================================
 * 1. Multilingual UTF-16LE String Table (100% pure .rodata, Stage 3 audited)
 * ============================================================================ */
typedef Z8UiText ExtLabel4;

static const ExtLabel4 k_title       = LABEL4("Z8 Extensions", "Z8 扩展设置", "Z8 擴展設定", "Z8 拡張設定");
static const ExtLabel4 k_help        = LABEL4("Set up photo, movie, and AF\nextensions (Live Photo, Film,\nLUT, C64, S&Q, VIP Face, AI\nAF, Core 2 HD).\nSelect an item and press ?\nfor detailed help.",
                                              "管理 Z8 全部扩展功能（实况、\n胶片柔光、LUT、64 槽、S&Q、\n人脸优先、AI 追焦、副路\n高清）。\n进入子菜单选中项目后按 ?\n查看详细说明。",
                                              "管理 Z8 全部擴展功能（實況、\n膠片柔光、LUT、64 槽、S&Q、\n人臉優先、AI 追焦、副路\n高清）。\n進入子選單選擇項目後按 ?\n檢視詳細說明。",
                                              "静止画・動画・AF 拡張設定\n（ライブフォト、グレイン、\nLUT、64 スロット、S&Q、VIP\n顔優先、AI AF、Core2 補助）。\n項目を選び ? で詳細を表示。");
static const ExtLabel4 k_empty       = LABEL4("", "", "", "");

/* Common values & labels */
#define k_back_up z8ui_back_up
#define k_on z8ui_on
#define k_off z8ui_off
#define k_none z8ui_none
#define k_auto z8ui_auto

/* Header statuses */
static const ExtLabel4 k_st_pure_a   = LABEL4("Pure EL1 (A:)", "纯净模式 (A卡)", "純淨模式 (A卡)", "EL1 (A)");
static const ExtLabel4 k_st_pure_b   = LABEL4("Pure EL1 (B:)", "纯净模式 (B卡)", "純淨模式 (B卡)", "EL1 (B)");
static const ExtLabel4 k_st_bp_card  = LABEL4("Safe (No Card)", "安全旁路 (无卡)", "安全旁路 (無卡)", "セーフ (未検出)");
static const ExtLabel4 k_st_bp_flag  = LABEL4("Safe (SAFE.FLAG)", "安全旁路 (SAFE)", "安全旁路 (SAFE)", "セーフ (SAFE)");

/* C64 & Card sub-view */
static const ExtLabel4 k_c64_lim     = LABEL4("Number of slots", "槽位数量", "槽位數量", "枠の数");
static const ExtLabel4 k_c64_hide20  = LABEL4("Hide built-in Creative looks", "屏蔽原厂 C20", "隱藏內建 C20", "内蔵 C20 非表示");
static const ExtLabel4 k_c64_del     = LABEL4("Delete C10-C64", "删除机内 C10-64", "刪除機內 C10-64", "機内 C10-64 削除");
static const ExtLabel4 k_c64_del_emp = LABEL4("(No C10-C64 slots)", "(机内暂无 C10-64 槽位)", "(機內暫無 C10-64 槽位)", "(機内に C10-C64 なし)");
static const ExtLabel4 k_c64_del_cfm = LABEL4("Tap OK to delete:", "再按 OK 删除(不删卡)", "再按 OK 刪除(不刪卡)", "もう一度 OK で削除:");
static const ExtLabel4 k_c64_prev    = LABEL4("< Prev Page", "< 上一页", "< 上一頁", "< 前のページ");
static const ExtLabel4 k_c64_next    = LABEL4("Next Page >", "下一页 >", "下一頁 >", "次のページ >");
static const ExtLabel4 k_c64_drv     = LABEL4("Preferred card", "首选存储卡", "首選記憶卡", "優先カード");
static const ExtLabel4 k_c64_sync    = LABEL4("Save slots to card now", "立即同步到存储卡", "立即同步到記憶卡", "カードへ同期");
static const ExtLabel4 k_c64_info    = LABEL4("Slots in use", "已载入", "已載入", "読込数");
static const ExtLabel4 k_c64_card    = LABEL4("Card in use", "活动存储卡", "活動記憶卡", "使用カード");

/* Diagnostics sub-view */
static const ExtLabel4 k_dg_fw       = LABEL4("Firmware", "固件", "韌體", "ファーム");
static const ExtLabel4 k_dg_saves    = LABEL4("Settings saved", "配置保存", "設定儲存", "設定保存");
static const ExtLabel4 k_dg_reset    = LABEL4("Reset All Defaults", "恢复全部默认设置", "恢復全部預設值", "全設定を初期化");
static const ExtLabel4 k_dg_confirm  = LABEL4("Tap OK again to Reset!", "再次按 OK 确认恢复默认!", "再次按 OK 確認恢復預設!", "もう一度 OK で初期化!");
static const ExtLabel4 k_dg_done     = LABEL4("Default settings restored", "已恢复默认设置", "已恢復預設值", "初期化しました");

/* Slow & Quick Motion (S&Q) sub-view (LUT-style master switch & diagnostics) */
static const ExtLabel4 k_sq_master   = LABEL4("Slow and quick", "慢与快动作", "慢與快動作", "スロー&クイック");
static const ExtLabel4 k_sq_mode     = LABEL4("Speed", "当前模式", "目前模式", "現在モード");
static const ExtLabel4 k_sq_reset    = LABEL4("Back to normal speed", "重置当前模式 (关闭)", "重設目前模式 (關閉)", "S&Q を OFF に戻す");
static const ExtLabel4 k_sq_g2_bind  = LABEL4("Buttons (g2)", "快捷键 (g2)", "快捷鍵 (g2)", "ボタン (g2)");
static const ExtLabel4 k_sq_g1_bind  = LABEL4("i menu (g1)", "i 菜单 (g1)", "i 選單 (g1)", "i メニュー (g1)");
static const ExtLabel4 k_sq_stat     = LABEL4("Counters", "统计", "統計", "回数");

/* Face Priority, Native Blue Focus Box & On-Camera Registration sub-views */
static const ExtLabel4 k_fp_mode     = LABEL4("Priority", "优先模式", "優先模式", "優先モード");
const ExtLabel4 k_fp_m_reid   = LABEL4("Registered faces", "已注册优先", "已註冊優先", "登録優先");
const ExtLabel4 k_fp_m_left   = LABEL4("Leftmost face", "最左人脸", "最左人臉", "左優先");
const ExtLabel4 k_fp_m_right  = LABEL4("Rightmost face", "最右人脸", "最右人臉", "右優先");
extern int z8_fp_photo_session(uint32_t target, uint32_t capture);
static const ExtLabel4 shot_label  = LABEL4("Take a photo","拍摄照片注册","拍攝照片註冊","撮影して登録");
static const ExtLabel4 enable_review __attribute__((unused)) = LABEL4("Enable image review","请开启拍摄后显示","請開啟拍攝後顯示","撮影直後の画像確認をオン");
static const ExtLabel4 album_label = LABEL4("Choose from photos","从相册注册","從相簿註冊","画像から登録");
static const ExtLabel4 shot_add    = LABEL4("Take sample photo","拍摄照片补充","拍攝照片補充","撮影して追加");
static const ExtLabel4 album_add   = LABEL4("Choose sample photo","从相册补充","從相簿補充","画像から追加");
static const ExtLabel4 k_fp_enroll = LABEL4("Register a person", "人像注册", "人像註冊", "人物登録");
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
static const ExtLabel4 k_fp_learn    = LABEL4("Learn automatically", "自动学习", "自動補充記憶", "自動最適化");
static const ExtLabel4 k_fp_list     = LABEL4("People", "已注册人脸", "已註冊人臉列表", "登録リスト");
static const ExtLabel4 k_fp_bluebox  = LABEL4("Blue frame on a match", "识别时显示蓝框", "識別成功藍色對焦框", "認識時ブルー枠");
static const ExtLabel4 k_fp_sens     = LABEL4("Match sensitivity", "识别灵敏度", "識別靈敏度", "認識感度");
static const ExtLabel4 k_fp_s_loose  = LABEL4("Loose", "宽松", "寬容", "低");
static const ExtLabel4 k_fp_s_std    = LABEL4("Standard", "标准", "標準", "標準");
static const ExtLabel4 k_fp_s_strict = LABEL4("Strict", "严格", "精準", "高");
static const ExtLabel4 k_fp_mvip     = LABEL4("With several matches", "多目标优先级", "多目標優先級", "複数時の優先");
static const ExtLabel4 k_fp_mv_ord   = LABEL4("List order", "按列表顺序", "按列表順序", "リスト順");
static const ExtLabel4 k_fp_mv_best  = LABEL4("Best match", "最佳匹配", "最佳匹配", "一致度優先");
static const ExtLabel4 k_fp_reload   = LABEL4("Reload faces from card", "重新载入人脸库", "重新載入人臉庫", "顔データ再読込");
static const ExtLabel4 k_fp_status   = LABEL4("Status", "状态", "狀態", "状態");
static const ExtLabel4 k_fp_empty    = LABEL4("(Empty - Tap OK to Reg)", "未注册人脸  按 OK 注册", "(無資料 - 按 OK 註冊)", "(未登録 - OK で登録)");

static const ExtLabel4 k_fpd_up      = LABEL4("Move Priority Up", "上移", "優先上移一位", "優先度を上げる");
static const ExtLabel4 k_fpd_down    = LABEL4("Move Priority Down", "下移", "優先下移一位", "優先度を下げる");
static const ExtLabel4 k_fpd_pin     = LABEL4("Pin as #1 Priority", "移至首位", "設為第一優先", "最優先 (#1) に固定");
static const ExtLabel4 k_fpd_inspect = LABEL4("View Sample Photos", "查看样本照片", "檢視樣本照片", "登録サンプル確認");
static const ExtLabel4 k_fpd_angle   = LABEL4("Add sample", "补充学习样本", "補充樣本", "サンプル追加");
static const ExtLabel4 k_fpd_rstlrn  = LABEL4("Reset Learned Data", "重置学习样本", "重設記憶樣本", "自動データ消去");
static const ExtLabel4 k_fpd_del     = LABEL4("Delete Person", "删除此人", "刪除此人物", "削除");
static const ExtLabel4 k_fpd_delcfm  = LABEL4("Tap OK again to Delete!", "再按 OK 确认删除", "再次按 OK 確認刪除!", "もう一度 OK で削除!");

/* Keep the existing action IDs independent of display order.
 * Both drawing and activation use this table. Zero is Back. */
static const uint8_t af_main_rows[] = {0,
#ifdef Z8_BIRD_AF /* the build has modules/bird-af */
    13, 14,
#endif
    1, 11, 2, 8, 4, 5, 12, 10};
static const uint8_t af_more_rows[] = {0, 3, 6, 7, 9};
static uint32_t af_row(uint32_t view, uint32_t row) {
    if (view == VIEW_AF_MORE)
        return row < sizeof(af_more_rows) ? af_more_rows[row] : 0;
    return row < sizeof(af_main_rows) ? af_main_rows[row] : 0;
}
/* Shown gray and left alone: the scene follows the subject, or birds go their own way. */
static int af_gray(const ExtSnapshot *s, uint32_t row) {
    return (row == 2u && s->af_follow_subject) || (s->af_birds && row >= 2u && row <= 8u) || (row == 14u && !s->af_bird_on);
}
static int row_gray(const ExtSnapshot *s, uint32_t view, uint32_t row) {
    return view == VIEW_BIRD ? row && !s->af_bird_on :
           (view == VIEW_AF_OPT || view == VIEW_AF_MORE) && af_gray(s, af_row(view, row));
}
static const ExtLabel4 k_af_bird = LABEL4("Bird AF boost (beta)", "开启鸟类对焦增强（beta）", "開啟鳥類對焦增強（beta）", "鳥 AF 強化を有効化 (beta)");
static const ExtLabel4 k_af_more = LABEL4("Advanced >", "高级设置 >", "進階設定 >", "詳細設定 >");
static const ExtLabel4 k_af_style = LABEL4("AF style", "对焦风格", "對焦風格", "AF スタイル");
/* Strategy and scene preset are orthogonal. */
const ExtLabel4 k_af_strategy[4] = {
    LABEL4("Standard", "标准", "標準", "標準"),
    LABEL4("Panasonic style", "松下风格", "松下風格", "パナソニック風"),
    LABEL4("Sony style", "索尼风格", "索尼風格", "ソニー風"),
    LABEL4("Hybrid", "融合", "融合", "MIX")
};
static const ExtLabel4 k_af_master   = LABEL4("AF strategy", "对焦策略", "對焦策略", "AF 方式");
static const ExtLabel4 k_af_follow   = LABEL4("Follow subject detection", "跟随主体识别", "跟隨主體識別", "被写体検出に連動");
static const ExtLabel4 k_af_preset   = LABEL4("Scene", "场景预设", "場景預設", "シーン設定");
static const ExtLabel4 k_af_p_bird   = LABEL4("Wildlife", "野生动物", "野生動物", "動物");
static const ExtLabel4 k_af_p_port   = LABEL4("People and events", "人像活动", "人像活動", "人物・イベント");
static const ExtLabel4 k_af_p_sport  = LABEL4("Sports", "运动抓拍", "運動抓拍", "スポーツ");
static const ExtLabel4 k_af_p_veh    = LABEL4("Vehicles", "交通赛车", "交通與飛機", "乗り物");
static const ExtLabel4 k_af_p_cust   = LABEL4("Custom file", "自定义 CFG", "自訂 CFG", "カスタム CFG");
static const ExtLabel4 k_af_sticky   = LABEL4("Ignore background", "防背景抢焦", "防背景誤焦", "背景抜け防止");
static const ExtLabel4 k_af_coast    = LABEL4("Hold behind obstacles", "遮挡续追", "遮擋續追", "一時見失い追尾");
static const ExtLabel4 k_af_part     = LABEL4("Steady eye and head", "部位稳定", "部位穩定", "瞳・部位安定");
static const ExtLabel4 k_af_depth    = LABEL4("Narrow area by depth", "景深缩窗", "景深縮窗", "深度 ROI 最適化");
static const ExtLabel4 k_af_wave2    = LABEL4("Eye assist", "Wave2 眼部", "Wave2 眼部", "Wave2 AI 補助");
static const ExtLabel4 k_af_c2hd     = LABEL4("High-detail detection", "副路高清加速", "副路高清加速", "Core2 高画質補助");
static const ExtLabel4 k_af_c2_modes[Z8_AF_C2_COUNT] = {
    LABEL4("Off", "关闭", "關閉", "OFF"),
    LABEL4("On (Auto)", "开启 (自动联动)", "開啟 (自動連動)", "ON (自動連動)"),
    LABEL4("Off", "关闭", "關閉", "OFF"),
    LABEL4("People only", "仅人像放大", "僅人像放大", "人物のみ"),
    LABEL4("Auto-area only", "仅自动高清", "僅自動高清", "自動 HD 480")
};

#if EXT_USE_Z8UI
static const ExtLabel4 k_sections[Z8UI_SECTIONS] = {
    LABEL4("Look", "影调", "影調", "仕上がり"),
    LABEL4("Focus", "对焦", "對焦", "フォーカス"),
    LABEL4("Shooting", "拍摄", "拍攝", "撮影"),
    LABEL4("Video", "视频", "影片", "動画"),
    LABEL4("System", "系统", "系統", "システム"),
};
static const ExtLabel4 k_section_help[Z8UI_SECTIONS] = {
    LABEL4("Film grain and glow, 3D LUT, and Picture Control slots.", "胶片颗粒与柔光、3D LUT 和优化校准槽位。", "膠片顆粒與柔光、3D LUT 和優化校準槽位。", "グレインとグロー、3D LUT、ピクチャーコントロール枠。"),
    LABEL4("AF strategy, birds, and registered faces.", "对焦策略、鸟类对焦和已注册人脸。", "對焦策略、鳥類對焦和已註冊人臉。", "AF 方式、鳥 AF、登録した顔。"),
    LABEL4("Live Photo, burst speed, and FX area with DX lenses.", "实况照片、连拍速度和 DX 镜头画幅。", "實況照片、連拍速度和 DX 鏡頭畫幅。", "ライブフォト、連写速度、DXレンズでのFX。"),
    LABEL4("Portrait video, slow and quick, dual-card recording, and Gyroflow data.", "竖屏录像、慢与快动作、双卡录制和 Gyroflow 数据。", "直拍錄影、慢與快動作、雙卡錄製和 Gyroflow 資料。", "縦動画、スロー&クイック、ダブルスロット記録、Gyroflow データ。"),
    LABEL4("Status, diagnostics, and reset.", "运行状态、诊断信息和恢复默认。", "運作狀態、診斷資訊和恢復預設。", "動作状態、診断情報、初期化。"),
};
static const ExtLabel4 k_bird_af = LABEL4("Bird AF", "鸟类对焦", "鳥類對焦", "鳥 AF");
static const ExtLabel4 k_number_hint = LABEL4("Up and down change the value. Press OK to save, or MENU to cancel.", "按上下键调整数值。按 OK 保存，按 MENU 取消。", "按上下鍵調整數值。按 OK 儲存，按 MENU 取消。", "上下で値を変更します。OK で保存、MENU で中止します。");
#endif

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

enum { C64_DEL_PAGE_SIZE = 10u };

static uint32_t c64_del_layout(uint32_t total, uint32_t page,
                               uint32_t *start_out, uint32_t *items_out,
                               uint32_t *has_prev_out, uint32_t *has_next_out) {
    if (total == 0u) {
        if (start_out) *start_out = 0u;
        if (items_out) *items_out = 0u;
        if (has_prev_out) *has_prev_out = 0u;
        if (has_next_out) *has_next_out = 0u;
        return 2u; /* Row 0 = Back, Row 1 = Empty notice */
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
    return 1u + items + has_prev + has_next;
}

static uint32_t view_row_count(uint32_t view, uint32_t feature, const ExtSnapshot *s) {
    if (s->safe_bypass && view == VIEW_ROOT) return 4u;
    switch (view) {
    case VIEW_ROOT:        return EXT_ROOT_ROW_COUNT;
    case VIEW_C64:         return 8u;
    case VIEW_C64_DEL:     return c64_del_layout(s->c64_used_slots, 0u, NULL, NULL, NULL, NULL);
    case VIEW_SQ:          return 7u;
    case VIEW_FACEPRIO:    return 10u;
    case VIEW_FACE_LIST: {
        uint32_t n = s->fp_person_count;
        if (n > Z8_ENROLL_MAX_UI_PERSONS) n = Z8_ENROLL_MAX_UI_PERSONS;
        return (n == 0u) ? 2u : (1u + n);
    }
    case VIEW_FACE_DETAIL: return 9u;
    case VIEW_PHOTO_SOURCE: return 3u;
    case VIEW_AF_OPT:      return sizeof(af_main_rows);
    case VIEW_AF_MORE:     return sizeof(af_more_rows);
    case VIEW_BIRD:        return Z8_BIRD_ROWS;
    case VIEW_FEATURE:     return (feature < z8_feature_menus) ? (1u + z8_features[feature].row_count) : 1u;
    case VIEW_DIAG:        return 6u;
    default:               return 1u;
    }
}

#include "ext_help.h"

#define pick4 z8ui_pick

/* ============================================================================
 * 2. Public Text Resolution (called from live_ui_menu_text for 0x1F50..0x1F5F)
 * ============================================================================ */
#ifdef EXT_MENU_CONTROLLER
static const ExtLabel4 *current_help(void);
#endif
int v71nf_ext_menu_lookup_text(int32_t language, uint32_t text_id,
                               const uint16_t **text_out, uint32_t *bytes_out) {
    if (!text_out || !bytes_out) return 0;
    const ExtLabel4 *lbl = NULL;
    if (text_id == EXT_TITLE_TEXT_ID) lbl = &k_title;
#ifdef EXT_MENU_CONTROLLER
    else if (text_id == EXT_ROW_HELP_ID) lbl = current_help();
#endif
    else if (text_id == EXT_HELP_TEXT_ID) lbl = &k_help;
    else if (text_id >= FACE_NOTICE_TEXT && text_id <= FACE_NOTICE_TEXT + 1u)
        lbl = &notice_text[text_id - FACE_NOTICE_TEXT];
    else if (text_id >= 0x1f54u && text_id <= 0x1f5au) {
        static const uint8_t extra[] = {H_normal, H_slow, H_fast, H_back, H_lut_off, H_prev, H_next};
        uint32_t id = extra[text_id - 0x1f54u];
#ifdef EXT_MENU_CONTROLLER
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

#ifdef EXT_MENU_CONTROLLER

/* The values of a row that the switch in ext_menu_activate() does not describe: how many there are,
 * 0 for any other row, and which one is set (UINT32_MAX: none of them). A value below that number is
 * stored in the private copy s. */
__attribute__((section(".z8ui.ext_menu"), noinline))
static uint32_t legacy_choices(uint32_t view, uint32_t row, ExtSnapshot *s, uint32_t *current, uint32_t set) {
    static const uint8_t slots[] = { 9u, 32u, 64u };
    static const uint8_t people[] = { Z8_FP_MODE_OFF, Z8_FP_MODE_REID, Z8_FP_MODE_LEFTMOST, Z8_FP_MODE_RIGHTMOST };
    static const uint8_t detail[] = { Z8_AF_C2_OFF, Z8_AF_C2_AUTO, Z8_AF_C2_PEOPLE, Z8_AF_C2_AUTO480 };
    uint32_t style = s->af_b1_feat_mask >> Z8_AF_STRATEGY_SHIFT;
    uint32_t *field = NULL, count = 0u;
    const uint8_t *values = NULL;
    switch (view) {
    case VIEW_C64:
        if (row == 1u) { field = &s->c64_limit; values = slots; count = 3u; }
        else if (row == 4u) { field = &s->pref_drive; count = 3u; }
        break;
    case VIEW_FACEPRIO:
        if (row == 1u) { field = &s->fp_mode; values = people; count = 4u; }
        else if (row == 5u) { field = &s->fp_sensitivity; count = Z8_FP_SENS_COUNT; }
        else if (row == 6u) { field = &s->fp_multi_vip_policy; count = Z8_FP_VIP_POLICY_COUNT; }
        break;
    case VIEW_AF_OPT:
    case VIEW_AF_MORE:
        row = af_row(view, row);
        if (row == 2u) { field = &s->af_preset; count = Z8_AF_PRESET_COUNT; }
        else if (row == 8u) { field = &style; count = 4u; }
        else if (row == 12u) { field = &s->af_c2_hd_mode; values = detail; count = 4u; }
        break;
#ifdef Z8_BIRD_AF
    case VIEW_BIRD:
        count = row ? z8_bird_menu_choices(&s->af_bird, row, current) : 0u;
        if (set < count) z8_bird_menu_select(&s->af_bird, row, set);
        return count;
#endif
    }
    if (!count) return 0u;
    *current = UINT32_MAX;
    for (uint32_t i = 0u; i < count; ++i)
        if (*field == (values ? values[i] : i)) *current = i;
    if (set < count) {
        *field = values ? values[set] : set;
        if (field == &style)
            s->af_b1_feat_mask = (s->af_b1_feat_mask & (Z8_B1_FEAT_ALL | Z8_AF_DEPTH_VETO)) | (style << Z8_AF_STRATEGY_SHIFT);
    }
    return count;
}

/* The value that legacy_choices() stored in s takes effect. */
__attribute__((section(".z8ui.ext_menu"), noinline))
static void legacy_apply(uint32_t view, uint32_t row, const ExtSnapshot *s) {
    if (view == VIEW_C64) {
        if (row == 1u) ext_cfg_apply_c64_limit(s->c64_limit);
        else ext_cfg_apply_pref_drive(s->pref_drive);
    } else if (view == VIEW_FACEPRIO) {
        ext_cfg_apply_faceprio(s->fp_mode, s->fp_blue_box_on, s->fp_sensitivity, s->fp_multi_vip_policy, s->fp_hotkey_btn);
#ifdef Z8_BIRD_AF
    } else if (view == VIEW_BIRD) {
        ext_cfg_bird_options(&s->af_bird);
#endif
    } else if (af_row(view, row) == 12u) {
        ext_cfg_apply_af_c2(s->af_c2_hd_mode);
    } else {
        uint32_t pfm = s->af_pol_feat_mask, bfm = s->af_b1_feat_mask;
        uint8_t  w2  = (uint8_t)s->af_wave2_on;
        if (af_row(view, row) == 2u && s->af_preset < Z8_AF_PRESET_CUSTOM) {
            z8_af_preset_params(s->af_preset, NULL, &pfm, &bfm, &w2);
            bfm |= s->af_b1_feat_mask & Z8_AF_STRATEGY_MASK;
        }
        ext_cfg_apply_af_opt(s->af_master_on, s->af_preset, pfm, bfm, w2);
    }
}

/* ============================================================================
 * 3. Heap-Backed UI State (ZERO static .data/.bss!)
 * ============================================================================ */
#define EXT_UI_CTX_MAGIC UINT32_C(0x3155464E) /* 'NFU1' */

typedef struct {
    uint8_t record[24];
    uint8_t buffer[128];
} ExtTextLease;

typedef struct {
    uint32_t magic;
    uint8_t *page;
    uint32_t active;
    uint32_t epoch;
    uint32_t timer_epoch;
    uint32_t view;
    uint32_t language;
    uint32_t bound;
    uint32_t root_focus;
    uint16_t root_row;
    uint16_t root_scroll;
    int16_t  root_view[4];
    uint32_t reset_armed;
    uint32_t reset_done;
    uint32_t face_sel_slot;
    uint32_t face_del_armed;
    uint32_t face_video_warn;
    uint32_t row_count;
    uint32_t shown_count;           /* table pages: see z8ui_layout */
    uint8_t  shown[EXT_CHILD_ROWS];
    uint32_t last_hash;
    ExtTextLease saved_text[EXT_CHILD_ROWS + 1u];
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
    uint32_t help_empty;
    uint32_t help_pending, help_saved_view, help_saved_row;
    uint32_t c64_del_page;
    uint32_t c64_del_armed_idx; /* 0 = none, else (slot_idx + 1) */
    uint32_t c64_del_count;
    ExtC64SlotSummary c64_del_items[110];
    uint32_t feature; /* of VIEW_FEATURE */
    uint32_t help_safe;
#if EXT_USE_Z8UI
    void    *z8ui_host;
    uint32_t z8ui_last_focus;
    uint32_t z8ui_last_hash;
    uint32_t z8ui_epoch;
    uint32_t z8ui_strip_back;
    uint32_t z8ui_shown_count;
    uint8_t  z8ui_shown[EXT_Z8UI_MAX_ROWS];
    uint8_t  z8ui_active;
    uint8_t  z8ui_content_hidden;
    uint8_t  z8ui_settle_ticks;
    uint8_t  widgets_leased;
    uint8_t  z8ui_focus_mem[Z8UI_VIEW_COUNT];
    uint8_t  z8ui_feat_focus_mem[EXT_Z8UI_MAX_FEATURES];
    ExtSnapshot z8ui_snap;
    uint8_t  section;               /* of VIEW_ROOT: 0 is the list of the sections */
    uint8_t  section_focus[Z8UI_SECTIONS + 1u];
    uint8_t  pick_on;               /* the values of row pick_row cover its page */
    uint8_t  pick_row, pick_focus;
#endif
} ExtUiCtx;
/* Test tools read these two on the camera. New fields go to the end. */
_Static_assert(offsetof(ExtUiCtx, view) == 28u && offsetof(ExtUiCtx, row_count) == 76u, "ExtUiCtx prefix");

#if EXT_USE_Z8UI
#include "z8_display_vg.h"
#include "z8ui_entry_abi.h"



/* Forward declarations for single-source-of-truth model builder. */
static uint32_t ext_layout_table(ExtUiCtx *u, const Z8UiPage *table, const ExtSnapshot *snap, uint32_t strip_back);
static const Z8UiRow *page_row(const ExtUiCtx *u, uint32_t view, uint32_t row);
static int root_feature_at(const ExtUiCtx *u, uint32_t view, uint32_t row, uint32_t *out);
static const ExtLabel4 *row_help(const ExtUiCtx *u, uint32_t view, uint32_t row);
static void format_row(const ExtUiCtx *u, const ExtSnapshot *s, uint32_t row, uint32_t lang, Z8UiLine *b);
static void st_u16(uint8_t *m, uint16_t v);
static uint32_t ext_shown_entry(const ExtUiCtx *u, uint32_t row, uint8_t *out);
static uint32_t ext_z8ui_legacy_offset(const ExtUiCtx *u, uint32_t view);
static uint32_t ext_layout_and_hash(ExtUiCtx *u, const Z8UiPage *table, const ExtSnapshot *snap,
                                    uint32_t lang, uint32_t strip_back, uint32_t *out_hash);

/* Entries of the shown list that are not rows of the page's table. */
#define EXT_FEATURE_ROW 0x80u
#define EXT_SECTION_ROW 0x40u

/* Shared Z8UI host & 3-tier z8_font singleton provided by z8_z8ui_shared_host_get(). */

extern const Z8UiEntryTableAbi z8ui_entry_table;

EXT_Z8UI_SEC static const Z8UiEntryTableAbi *ext_z8ui_table(void) {
    const Z8UiEntryTableAbi *tbl = &z8ui_entry_table;
    if (tbl->magic != Z8UI_ENTRY_ABI_MAGIC || tbl->version != Z8UI_ENTRY_ABI_VERSION ||
        !tbl->view_is_config || !tbl->host_open || !tbl->host_sync_state || !tbl->host_close)
        return NULL;
    return tbl;
}

/* Which entry of the focus memory belongs to what is on the screen. */
EXT_Z8UI_SEC static uint8_t *ext_z8ui_focus_slot(ExtUiCtx *u) {
    if (u->pick_on) return &u->pick_focus;
    if (u->view == VIEW_ROOT) return &u->section_focus[u->section];
    if (u->view == VIEW_FEATURE) return u->feature < EXT_Z8UI_MAX_FEATURES ? &u->z8ui_feat_focus_mem[u->feature] : NULL;
    return u->view < Z8UI_VIEW_COUNT ? &u->z8ui_focus_mem[u->view] : NULL;
}

EXT_Z8UI_SEC static uint32_t ext_z8ui_page_id(const ExtUiCtx *u) {
    if (u->pick_on) return 0x300u + u->pick_row;
    if (u->view == VIEW_ROOT && u->section) return 0x200u + u->section;
    return (u->view == VIEW_FEATURE) ? (0x100u + u->feature) : u->view;
}

EXT_Z8UI_SEC static uint32_t ext_z8ui_get_focus_mem(ExtUiCtx *u) {
    const uint8_t *slot = u ? ext_z8ui_focus_slot(u) : NULL;
    return slot ? *slot : 0u;
}

EXT_Z8UI_SEC static void ext_z8ui_set_focus_mem(ExtUiCtx *u, uint32_t focus) {
    uint8_t *slot = u ? ext_z8ui_focus_slot(u) : NULL;
    if (slot) *slot = (uint8_t)focus;
}

static int ext_is_off_on_choices(const Z8Text *choices) {
    if (!choices || !choices[0].en || !choices[1].en) return 0;
    const uint16_t *a = choices[0].en, *b = choices[1].en;
    return a[0] == 'O' && a[1] == 'f' && a[2] == 'f' && a[3] == 0u &&
           b[0] == 'O' && b[1] == 'n' && b[2] == 0u;
}

EXT_Z8UI_SEC static void ext_feature_row_meta(uint32_t feat, const Z8FeatureRow *r, int is_root,
                                 uint8_t *kind, uint8_t *checked) {
    *checked = 0u;
    if (feat >= z8_feature_menus || !r) {
        *kind = Z8UI_KIND_INFO;
        return;
    }
    if (is_root && z8_features[feat].row_count > 0u) {
        *kind = Z8UI_KIND_LINK;
    } else if (r->count == 0u) {
        *kind = Z8UI_KIND_INFO;
    } else if (r->count == 2u && ext_is_off_on_choices(r->choices)) {
        uint8_t values[Z8_FEATURE_VALUES];
        z8_features_get(feat, values);
        *kind = Z8UI_KIND_TOGGLE;
        *checked = z8_features_choice(r, values) ? 1u : 0u;
    } else {
        *kind = Z8UI_KIND_CHOICE;
    }
}

static void ext_z8ui_snapshot_cb(void *ud, void *out) {
    (void)ud;
    ext_cfg_snapshot((ExtSnapshot *)out);
}

EXT_Z8UI_SEC
static void ext_z8ui_set_native_content_vis(uint8_t *page, uint32_t vis) {
    if (!page) return;
    void *content = *(void **)(page + 32u);
    void *surface = *(void **)(page + 24u);
    if (!content || content == surface) return;
    uintptr_t a = (uintptr_t)content;
    if (a < fx_native_display_profile.ram_begin || a >= fx_native_display_profile.ram_end) return;
    void (*lock_fn)(void *)   = (void (*)(void *))(uintptr_t)fx_native_display_profile.native_mutex_acquire;
    void (*unlock_fn)(void *) = (void (*)(void *))(uintptr_t)fx_native_display_profile.native_mutex_release;
    void (*vis_fn)(void *, uint32_t) = (void (*)(void *, uint32_t))(uintptr_t)fx_native_display_profile.gui_set_visible;
    void (*en_fn)(uint32_t, uint32_t, uint32_t, uint32_t) =
        (void (*)(uint32_t, uint32_t, uint32_t, uint32_t))(uintptr_t)fx_native_display_profile.native_graphics_target_enable;
    void (*bind_fn)(void *) = (void (*)(void *))(uintptr_t)fx_native_display_profile.gui_bind_target;
    uint32_t (*dim_fn)(void) = (uint32_t (*)(void))(uintptr_t)fx_native_display_profile.gui_target_dimensions;
    void (*clr_fn)(const uint16_t *, const uint32_t *, void *) =
        (void (*)(const uint16_t *, const uint32_t *, void *))(uintptr_t)fx_native_display_profile.native_transparent_clear_rectangle;
    void *mtx = (void *)(uintptr_t)fx_native_display_profile.gui_mutex;
    const uint32_t *tuple = (const uint32_t *)((const uint8_t *)content + 0x108u);
    lock_fn(mtx);
    vis_fn(content, vis);
    if (!vis && bind_fn && dim_fn && clr_fn) {
        bind_fn(content);
        uint32_t dim = dim_fn();
        uint16_t rect[4] = { 0u, 0u, (uint16_t)(dim & 0xFFFFu), (uint16_t)(dim >> 16) };
        if (rect[2] > 0u && rect[3] > 0u) clr_fn(rect, &dim, NULL);
    }
    if (en_fn) en_fn(tuple[0], tuple[1], tuple[2], vis);
    unlock_fn(mtx);
}

EXT_Z8UI_SEC static void ext_z8ui_legacy_meta(const ExtUiCtx *u, const ExtSnapshot *s, uint32_t lr,
                                 uint8_t *kind, uint8_t *state, uint8_t *checked) {
    uint8_t k = Z8UI_KIND_ACTION, st = 0u, ch = 0u;
    switch (u->view) {
    case VIEW_C64:
        if (lr == 1u || lr == 4u) k = Z8UI_KIND_CHOICE;
        else if (lr == 2u) { k = Z8UI_KIND_TOGGLE; ch = s->c64_hide_c20 ? 1u : 0u; }
        else if (lr == 3u) k = Z8UI_KIND_LINK;
        else if (lr >= 6u) k = Z8UI_KIND_INFO;
        break;
    case VIEW_C64_DEL:
        if (u->c64_del_count == 0u) k = Z8UI_KIND_INFO;
        break;
    case VIEW_SQ:
        if (lr == 1u) { k = Z8UI_KIND_TOGGLE; ch = s->sq_master_on ? 1u : 0u; }
        else if (lr != 3u) k = Z8UI_KIND_INFO;
        break;
    case VIEW_FACEPRIO:
        if (lr == 1u || lr == 5u || lr == 6u) k = Z8UI_KIND_CHOICE;
        else if (lr == 2u) k = (s->fp_enroll_state == Z8_ENROLL_IDLE) ? Z8UI_KIND_LINK : Z8UI_KIND_ACTION;
        else if (lr == 3u) k = Z8UI_KIND_LINK;
        else if (lr == 4u) { k = Z8UI_KIND_TOGGLE; ch = s->fp_blue_box_on ? 1u : 0u; }
        else if (lr == 7u) { k = Z8UI_KIND_TOGGLE; ch = s->fp_auto_learn_on ? 1u : 0u; }
        else if (lr >= 9u) k = Z8UI_KIND_INFO;
        break;
    case VIEW_FACE_LIST:
        k = Z8UI_KIND_LINK;
        break;
    case VIEW_FACE_DETAIL: {
        uint32_t sl = (u->face_sel_slot < Z8_ENROLL_MAX_UI_PERSONS) ? u->face_sel_slot : 0u;
        if (lr == 1u) { k = Z8UI_KIND_TOGGLE; ch = s->fp_persons[sl].enabled ? 1u : 0u; }
        else if (lr == 5u || lr == 6u) k = Z8UI_KIND_LINK;
        break;
    }
    case VIEW_AF_OPT:
    case VIEW_AF_MORE: {
        uint32_t ar = af_row(u->view, lr);
        st = af_gray(s, ar) ? 1u : 0u;
        if (ar == 10u || ar == 14u) k = Z8UI_KIND_LINK;
        else if (ar == 9u) k = Z8UI_KIND_INFO;
        else if (ar == 2u || ar == 8u || ar == 12u) k = Z8UI_KIND_CHOICE;
        else {
            k = Z8UI_KIND_TOGGLE;
            if (ar == 1u) ch = s->af_master_on ? 1u : 0u;
            else if (ar == 3u) ch = (s->af_pol_feat_mask & Z8_POL_FEAT_STICKY) ? 1u : 0u;
            else if (ar == 4u) ch = (s->af_pol_feat_mask & Z8_POL_FEAT_COAST_REACQ) ? 1u : 0u;
            else if (ar == 5u) ch = (s->af_pol_feat_mask & Z8_POL_FEAT_PART_STAB) ? 1u : 0u;
            else if (ar == 6u) ch = (Z8_AF_EFFECTIVE_B1(s->af_preset, s->af_b1_feat_mask) & Z8_B1_FEAT_DEPTH_SHRINK) ? 1u : 0u;
            else if (ar == 7u) ch = s->af_wave2_on ? 1u : 0u;
            else if (ar == 11u) ch = s->af_follow_subject ? 1u : 0u;
            else if (ar == 13u) ch = s->af_bird_on ? 1u : 0u;
        }
        break;
    }
#ifdef Z8_BIRD_AF
    case VIEW_BIRD:
        st = row_gray(s, VIEW_BIRD, lr) ? 1u : 0u;
        if (lr == 0u) {
            k = Z8UI_KIND_TOGGLE;
            ch = s->af_bird_on ? 1u : 0u;
        } else if (lr >= 1u && lr <= 3u) k = Z8UI_KIND_CHOICE;
        else if (lr == 4u) {
            k = Z8UI_KIND_TOGGLE;
            ch = !(s->af_bird.switches & Z8_BIRD_DYNAMIC_OFF) ? 1u : 0u;
        } else if (lr == 5u) {
            k = Z8UI_KIND_TOGGLE;
            ch = (s->af_bird.switches & Z8_BIRD_LIMITER_ON) ? 1u : 0u;
        } else {
            k = Z8UI_KIND_INFO;
        }
        break;
#endif
    case VIEW_FEATURE:
        if (u->feature < z8_feature_menus && lr >= 1u && (lr - 1u) < z8_features[u->feature].row_count) {
            ext_feature_row_meta(u->feature, &z8_features[u->feature].rows[lr - 1u], 0, &k, &ch);
        } else {
            k = Z8UI_KIND_INFO;
        }
        break;
    case VIEW_DIAG:
        if (lr != 5u) k = Z8UI_KIND_INFO;
        break;
    default:
        break;
    }
    *kind = k; *state = st; *checked = ch;
}

/* Splits the text of a row, "label: value", and cuts the arrow of the stock list. */
EXT_Z8UI_SEC static void ext_z8ui_split(const Z8UiEntryTableAbi *tbl, uint8_t kind, uint16_t *src,
                                             char *label, char *value) {
    if (kind == Z8UI_KIND_PICK && (src[0] == '*' || src[0] == ' ') && src[1] == ' ') src += 2u;
    uint32_t sep = 0u, end = 0u;
    while (src[end]) ++end;
    if (end > 2u && src[end - 1u] == '>' && src[end - 2u] == ' ') src[end - 2u] = 0u;
    while (src[sep] && !(src[sep] == ':' && src[sep + 1u] == ' ')) ++sep;
    int has_value = src[sep] != 0u;
    src[sep] = 0u;
    tbl->utf16_to_utf8(label, Z8UI_ABI_LABEL_MAX, src);
    if (has_value && value && kind != Z8UI_KIND_TOGGLE) {
        tbl->utf16_to_utf8(value, Z8UI_ABI_VALUE_MAX, src + sep + 2u);
    }
}

EXT_Z8UI_SEC static uint32_t ext_z8ui_section_at(const ExtUiCtx *u, uint32_t row) {
    uint8_t idx = 0u;
    if (u->view != VIEW_ROOT || !ext_shown_entry(u, row, &idx) || (idx & 0xC0u) != EXT_SECTION_ROW) return 0u;
    return idx & 0x3Fu;
}

/* The module row at a display row, on the first page or on the page of the module. */
EXT_Z8UI_SEC static const Z8FeatureRow *ext_z8ui_feature_row(const ExtUiCtx *u, uint32_t row, uint32_t *feat) {
    if (root_feature_at(u, u->view, row, feat)) {
        return z8_features[*feat].row_count ? NULL : &z8_features[*feat].root;
    }
    *feat = u->feature;
    if (u->view != VIEW_FEATURE || u->feature >= z8_feature_menus || row >= z8_features[u->feature].row_count) return NULL;
    return &z8_features[u->feature].rows[row];
}

/* The values of a row as a list. Returns how many there are, 0 for a row without a list, and
 * which one is set. A value below that number is stored, and applied if `apply` is set. */
EXT_Z8UI_SEC static uint32_t ext_z8ui_choices(const ExtUiCtx *u, ExtSnapshot *s, uint32_t row,
                                                   uint32_t *current, uint32_t set, int apply) {
    const Z8UiRow *r = page_row(u, u->view, row);
    uint32_t feat = 0u, n;
    if (r) {
        n = z8ui_state(r, s) == Z8UI_SHOW ? z8ui_choices(r, s, current) : 0u;
        if (set < n && apply) z8ui_select(r, s, set);
        return n;
    }
    const Z8FeatureRow *fr = ext_z8ui_feature_row(u, row, &feat);
    if (fr) {
        uint8_t kind, checked, values[Z8_FEATURE_VALUES];
        ext_feature_row_meta(feat, fr, 0, &kind, &checked);
        if (kind != Z8UI_KIND_CHOICE) return 0u;
        z8_features_get(feat, values);
        *current = z8_features_choice(fr, values);
        if (set < fr->count && apply) z8_features_select(feat, fr, set);
        return fr->count;
    }
    if (u->view == VIEW_ROOT || u->view == VIEW_FEATURE) return 0u;
    row += ext_z8ui_legacy_offset(u, u->view);
    if (row_gray(s, u->view, row)) return 0u;
    n = legacy_choices(u->view, row, s, current, set);
    if (set < n && apply) legacy_apply(u->view, row, s);
    return n;
}

EXT_Z8UI_SEC static void ext_z8ui_choice_text(const ExtUiCtx *u, ExtSnapshot *s, uint32_t i, uint32_t lang,
                                                   Z8UiLine *line) {
    const Z8UiRow *r = page_row(u, u->view, u->pick_row);
    uint32_t feat = 0u, current;
    z8ui_begin(line, lang);
    if (r) {
        z8ui_put_choice(r, i, line);
        return;
    }
    const Z8FeatureRow *fr = ext_z8ui_feature_row(u, u->pick_row, &feat);
    if (fr) {
        z8ui_put(line, &fr->choices[i]);
        return;
    }
    /* The text of the whole row with this value in the private copy. */
    (void)ext_z8ui_choices(u, s, u->pick_row, &current, i, 0);
    format_row(u, s, u->pick_row, lang, line);
    uint32_t at = 0u, n = 0u;
    while (line->buf[at] && !(line->buf[at] == ':' && line->buf[at + 1u] == ' ')) ++at;
    if (!line->buf[at]) return;
    for (at += 2u; line->buf[at]; ++at) line->buf[n++] = line->buf[at];
    line->buf[n] = 0u;
    line->len = n;
}

/* The page with the values of one row. */
EXT_Z8UI_SEC static void ext_z8ui_build_choices(ExtUiCtx *u, Z8UiAbiPageModel *m, ExtSnapshot *snap, uint32_t lang,
                                                     const Z8UiEntryTableAbi *tbl) {
    uint32_t current = UINT32_MAX;
    uint32_t n = ext_z8ui_choices(u, snap, u->pick_row, &current, UINT32_MAX, 0);
    const Z8UiRow *r = page_row(u, u->view, u->pick_row);
    const ExtLabel4 *help = row_help(u, u->view, u->pick_row);
    Z8UiLine line;
    if (n > EXT_Z8UI_MAX_ROWS) n = EXT_Z8UI_MAX_ROWS;
    format_row(u, snap, u->pick_row, lang, &line);
    ext_z8ui_split(tbl, Z8UI_KIND_CHOICE, line.buf, m->title, NULL);
    if (r && r->kind == Z8UI_KIND_NUMBER) {
        m->mode = Z8UI_ABI_PAGE_NUMBER;
        tbl->utf16_to_utf8(m->hint, sizeof(m->hint), pick4(&k_number_hint, lang));
    }
    for (uint32_t i = 0u; i < n; ++i) {
        Z8UiAbiPageRow *dst = &m->rows[i];
        dst->id = (uint16_t)(i + 1u);
        dst->kind = Z8UI_KIND_PICK;
        dst->checked = i == current ? 1u : 0u;
        ext_z8ui_choice_text(u, snap, i, lang, &line);
        tbl->utf16_to_utf8(dst->label, sizeof(dst->label), line.buf);
        if (m->mode == Z8UI_ABI_PAGE_NUMBER && r->options && (i == 0u || i + 1u == n)) {
            z8ui_put_ascii(&line, " ");
            z8ui_put(&line, &r->options[i ? 1u : 0u].text);
            tbl->utf16_to_utf8(dst->value, sizeof(dst->value), line.buf);
        }
        if (help) tbl->utf16_to_utf8(dst->help, sizeof(dst->help), pick4(help, lang));
    }
    m->count = (uint8_t)n;
}

EXT_Z8UI_MINSIZE
EXT_Z8UI_SEC static int ext_z8ui_build_model(void *ud, Z8UiAbiPageModel *m) {
    ExtUiCtx *u = (ExtUiCtx *)ud;
    const Z8UiEntryTableAbi *tbl = ext_z8ui_table();
    if (!u || !m || !tbl || !tbl->utf16_to_utf8) return -1;
    ExtSnapshot *snap = &u->z8ui_snap;
    ext_cfg_snapshot(snap);

    uint32_t lang = ROM_LANGUAGE(), hash;
    u->help_empty = !snap->fp_person_count;
    u->help_safe = snap->safe_bypass ? (snap->bypass_reason == Z8_NF_BYPASS_SAFE_FLAG ? 2u : 1u) : 0u;
    u->z8ui_strip_back = 1u;
    uint32_t cnt = ext_layout_and_hash(u, z8ui_page(u->view), snap, lang, 1u, &hash);
    u->row_count = cnt;
    m->page_id = (uint16_t)ext_z8ui_page_id(u);
    m->has_back = u->view != VIEW_ROOT || u->section || u->pick_on;
    if (u->pick_on) {
        ext_z8ui_build_choices(u, m, snap, lang, tbl);
        return 0;
    }
    if (u->view == VIEW_ROOT && u->section) {
        m->title_tile = u->section;
        tbl->utf16_to_utf8(m->title, sizeof(m->title), pick4(&k_sections[u->section - 1u], lang));
    } else if (u->view == VIEW_FEATURE && u->feature < z8_feature_menus) {
        tbl->utf16_to_utf8(m->title, sizeof(m->title), pick4(&z8_features[u->feature].root.title, lang));
    } else if (u->view == VIEW_BIRD) {
        tbl->utf16_to_utf8(m->title, sizeof(m->title), pick4(&k_bird_af, lang));
    }

    uint32_t out_n = (cnt < EXT_Z8UI_MAX_ROWS) ? cnt : EXT_Z8UI_MAX_ROWS;
    for (uint32_t i = 0u; i < out_n; ++i) {
        Z8UiAbiPageRow *dst = &m->rows[i];
        dst->id = (uint16_t)(i + 1u);
        const Z8UiRow *r = page_row(u, u->view, i);
        uint32_t feat = 0u;
        if (r) {
            dst->kind    = r->kind;
            dst->state   = (z8ui_state(r, snap) == Z8UI_GREY) ? 1u : 0u;
            dst->checked = z8ui_checked(r, snap) ? 1u : 0u;
        } else if (ext_z8ui_section_at(u, i)) {
            dst->kind = Z8UI_KIND_LINK;
            dst->tile = (uint8_t)ext_z8ui_section_at(u, i);
        } else if (root_feature_at(u, u->view, i, &feat)) {
            ext_feature_row_meta(feat, &z8_features[feat].root, 1, &dst->kind, &dst->checked);
        } else {
            ext_z8ui_legacy_meta(u, snap, i + ext_z8ui_legacy_offset(u, u->view), &dst->kind, &dst->state, &dst->checked);
        }
        if (m->title_tile) {
            uint32_t at = 0u;
            dst->code[at++] = (char)('a' + m->title_tile - 1u);
            if (i >= 9u) dst->code[at++] = (char)('0' + (i + 1u) / 10u);
            dst->code[at] = (char)('0' + (i + 1u) % 10u);
        }

        Z8UiLine wb;
        format_row(u, snap, i, lang, &wb);
        ext_z8ui_split(tbl, dst->kind, wb.buf, dst->label, dst->value);
        const ExtLabel4 *hl = row_help(u, u->view, i);
        if (hl) {
            tbl->utf16_to_utf8(dst->help, sizeof(dst->help), pick4(hl, lang));
        }
    }
    m->count = (uint8_t)out_n;
    return 0;
}

EXT_Z8UI_SEC
static void ext_z8ui_show_notice(ExtUiCtx *u, const ExtLabel4 *text, uint32_t lang) {
    const Z8UiEntryTableAbi *tbl = ext_z8ui_table();
    if (!u || !u->z8ui_host || !tbl || tbl->struct_size < sizeof(Z8UiEntryTableAbi) ||
        !tbl->host_set_alert || !tbl->utf16_to_utf8) return;
    char body[256];
    tbl->utf16_to_utf8(body, sizeof(body), pick4(text, lang));
    (void)tbl->host_set_alert(u->z8ui_host, NULL, body);
}

EXT_Z8UI_SEC
static void ext_z8ui_mirror_focus(ExtUiCtx *u, const Z8UiEntryTableAbi *tbl) {
    if (!u || !u->z8ui_host || !tbl || !tbl->host_get_focus) return;
    if (tbl->host_is_defer_pending && tbl->host_is_defer_pending(u->z8ui_host)) return;
    uint32_t f = tbl->host_get_focus(u->z8ui_host);
    u->z8ui_last_focus = f;
    ext_z8ui_set_focus_mem(u, f);
    if (u->page && f < EXT_CHILD_ROWS) {
        st_u16(u->page + 0x32u, (uint16_t)f);
        st_u16(u->page + 0x58u, 0u);
    }
}

EXT_Z8UI_SEC
static void ext_z8ui_close(ExtUiCtx *u);

EXT_Z8UI_SEC
static void ext_z8ui_fallback_on_fail(ExtUiCtx *u, uint8_t *page) {
    if (u->z8ui_active) {
        ext_z8ui_close(u);
    }
    if (u->z8ui_content_hidden) {
        ext_z8ui_set_native_content_vis(page, 1u);
        u->z8ui_content_hidden = 0u;
    }
    u->z8ui_active = 0u;
    u->z8ui_strip_back = 0u;
    u->section = u->pick_on = 0u;
    u->bound = 0u;
}

static void ext_z8ui_close(ExtUiCtx *u) {
    if (!u) return;
    const Z8UiEntryTableAbi *tbl = ext_z8ui_table();
    if (u->z8ui_active && u->z8ui_host && tbl) {
        ext_z8ui_mirror_focus(u, tbl);
    }
    if (u->page && u->z8ui_content_hidden) {
        ext_z8ui_set_native_content_vis(u->page, 1u);
    }
    u->z8ui_content_hidden = 0u;
    u->z8ui_active = 0u;
    if (u->z8ui_host && tbl) (void)tbl->host_close(u->z8ui_host);
    u->z8ui_last_focus = UINT32_MAX;
    u->z8ui_last_hash = 0u;
}

EXT_Z8UI_SEC
static int ext_z8ui_content_visible(uint8_t *page) {
    if (!page) return 0;
    void *content = *(void **)(page + 32u);
    void *surface = *(void **)(page + 24u);
    if (!content || content == surface) return 0;
    uintptr_t a = (uintptr_t)content;
    if (a < fx_native_display_profile.ram_begin || a >= fx_native_display_profile.ram_end) return 0;
    return (*(const volatile uint32_t *)((const uint8_t *)content + 0x28u) != 0u) ? 1 : 0;
}

EXT_Z8UI_SEC
static int ext_z8ui_present(ExtUiCtx *u, uint8_t *page, const ExtSnapshot *snap,
                            uint32_t lang, uint32_t focus, uint32_t state_hash,
                            int force, int defer_open) {
    if (!u || !page || !snap) return 0;
    const Z8UiEntryTableAbi *tbl = ext_z8ui_table();
    if (!tbl || tbl->struct_size < sizeof(Z8UiEntryTableAbi) || !tbl->host_set_provider) return 0;
    void *shared_host = z8_z8ui_shared_host_get(lang);
    if (!shared_host) return 0;
    if (u->z8ui_host != shared_host) {
        u->z8ui_host = shared_host;
        u->z8ui_last_focus = UINT32_MAX;
        u->z8ui_last_hash = 0u;
    }
    Z8UiAbiPageProvider prov = { ext_z8ui_build_model, u };
    (void)tbl->host_set_provider(u->z8ui_host, &prov);
    if (ext_z8ui_content_visible(page)) {
        force = 1;
    }
    if (!force && (focus == UINT32_MAX || focus == u->z8ui_last_focus) &&
        state_hash == u->z8ui_last_hash &&
        (!tbl->zp_native_wait || tbl->zp_native_wait(u->z8ui_host, 0u, UINT32_MAX) != 0u)) {
        return 1;
    }
    ext_z8ui_set_native_content_vis(page, 0u);
    u->z8ui_content_hidden = 1u;
    uint32_t pid = ext_z8ui_page_id(u);
    uint32_t rc = tbl->host_sync_state(u->z8ui_host, pid, lang, focus);
    if (rc != 0u) {
        u->z8ui_epoch += 1u;
        Z8UiAbiOutput out = { u->z8ui_epoch, 0u, 720u, 480u, 76, 0, 644, 480 };
        uint32_t reopen_focus = (focus != UINT32_MAX) ? focus : ext_z8ui_get_focus_mem(u);
        if (defer_open && tbl->host_set_defer_open) {
            tbl->host_set_defer_open(u->z8ui_host, 1u, reopen_focus);
        } else if (tbl->host_set_defer_open) {
            tbl->host_set_defer_open(u->z8ui_host, 0u, UINT32_MAX);
        }
        rc = tbl->host_open(u->z8ui_host, page, &out, pid, lang, ext_z8ui_snapshot_cb, NULL);
        if (rc == 0u && !defer_open && reopen_focus != 0u) {
            (void)tbl->host_sync_state(u->z8ui_host, pid, lang, reopen_focus);
        }
    }
    if (rc == 0u) {
        u->z8ui_active = 1u;
        u->z8ui_last_hash = state_hash;
        ext_z8ui_mirror_focus(u, tbl);
        return 1;
    }
    return 0;
}
#endif /* EXT_USE_Z8UI */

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

#if EXT_USE_Z8UI
/* The rows of the LVGL menu: no Back row, and the first page is split into sections. */
EXT_Z8UI_SEC static uint32_t ext_z8ui_layout_table(ExtUiCtx *u, const Z8UiPage *table, const ExtSnapshot *snap) {
    int root = u->view == VIEW_ROOT && !snap->safe_bypass;
    uint32_t n = 0u;
    if (root && !u->section) {
        for (uint32_t i = 1u; i <= Z8UI_SECTIONS; ++i) u->z8ui_shown[n++] = (uint8_t)(EXT_SECTION_ROW | i);
    } else {
        for (uint32_t i = 0u; i < table->count && n < EXT_Z8UI_MAX_ROWS; ++i) {
            const Z8UiRow *r = &table->rows[i];
            if (r->kind == Z8UI_KIND_BACK || z8ui_state(r, snap) == Z8UI_HIDE || (root && r->section != u->section)) continue;
            u->z8ui_shown[n++] = (uint8_t)i;
        }
        for (uint32_t i = 0u; root && i < z8_feature_menus && n < EXT_Z8UI_MAX_ROWS; ++i) {
            if ((z8_features[i].section ? z8_features[i].section : Z8UI_SECTIONS) == u->section)
                u->z8ui_shown[n++] = (uint8_t)(EXT_FEATURE_ROW | i);
        }
    }
    u->z8ui_shown_count = n;
    return n;
}
#endif

/* Lay out a table page into u->shown[], splicing dynamic module-manifest rows into VIEW_ROOT. */
static uint32_t ext_layout_table(ExtUiCtx *u, const Z8UiPage *table, const ExtSnapshot *snap, uint32_t strip_back) {
#if EXT_USE_Z8UI
    if (strip_back) return ext_z8ui_layout_table(u, table, snap);
#else
    (void)strip_back;
#endif
    uint8_t raw[EXT_CHILD_ROWS];
    uint32_t raw_n = z8ui_layout(table, snap, raw), out_n = 0u;
    uint32_t menus = u->view == VIEW_ROOT && !snap->safe_bypass ? z8_feature_menus : 0u;
    for (uint32_t k = 0u; k < raw_n; ++k) {
        if (k == EXT_ROOT_FEATURES && menus) {
            /* Reserve room for trailing static rows (Diagnostics + Back) so
             * native EXT_CHILD_ROWS fallback truncates dynamic items instead. */
            uint32_t keep_after = raw_n - k;
            for (uint32_t n = 0u; n < menus && n < 128u && out_n + keep_after < EXT_CHILD_ROWS; ++n)
                u->shown[out_n++] = (uint8_t)(0x80u | n);
        }
        if (out_n < EXT_CHILD_ROWS) u->shown[out_n++] = raw[k];
    }
    u->shown_count = out_n;
    return out_n;
}

static uint32_t ext_shown_entry(const ExtUiCtx *u, uint32_t row, uint8_t *out) {
#if EXT_USE_Z8UI
    if (u->z8ui_strip_back) {
        if (row >= u->z8ui_shown_count) return 0u;
        *out = u->z8ui_shown[row];
        return 1u;
    }
#endif
    if (row >= u->shown_count) return 0u;
    *out = u->shown[row];
    return 1u;
}

/* The table row the user sees at display row `row`, or NULL on a legacy/dynamic-feature row. */
static const Z8UiRow *page_row(const ExtUiCtx *u, uint32_t view, uint32_t row) {
    const Z8UiPage *page = z8ui_page(view);
    uint8_t idx = 0u;
    if (!page || !ext_shown_entry(u, row, &idx)) return NULL;
    return (idx & 0xC0u) ? NULL : &page->rows[idx];
}

static int root_feature_at(const ExtUiCtx *u, uint32_t view, uint32_t row, uint32_t *out) {
    uint8_t idx = 0u;
    if (view != VIEW_ROOT || !ext_shown_entry(u, row, &idx)) return 0;
    if (!(idx & 0x80u)) return 0;
    uint32_t feat = (uint32_t)(idx & 0x7Fu);
    if (feat >= z8_feature_menus) return 0;
    if (out) *out = feat;
    return 1;
}

__attribute__((section(".menu_aux.mp.z8ui"), noinline))
static uint32_t ext_z8ui_legacy_offset(const ExtUiCtx *u, uint32_t view) {
#if EXT_USE_Z8UI
    if (!u || !u->z8ui_strip_back || z8ui_page(view)) return 0u;
#ifdef Z8_BIRD_AF
    /* Bird AF has its own row on the first page, and its page starts with the switch. */
    if (view == VIEW_BIRD) return 0u;
    if (view == VIEW_AF_OPT) return 3u;
#endif
    return 1u;
#else
    (void)u; (void)view;
    return 0u;
#endif
}

static const ExtLabel4 *row_help(const ExtUiCtx *u, uint32_t view, uint32_t row) {
    const Z8UiRow *r = page_row(u, view, row);
    if (r) return r->help ? r->help : &help_labels[H_back];
    uint32_t feat = 0u;
    if (root_feature_at(u, view, row, &feat)) return &z8_features[feat].root.help;
#if EXT_USE_Z8UI
    if (u->z8ui_strip_back) {
        if (view == VIEW_ROOT) return ext_z8ui_section_at(u, row) ? &k_section_help[ext_z8ui_section_at(u, row) - 1u] : NULL;
        if (view == VIEW_BIRD && row == 0u) return &help_labels[H_bird];
    }
#endif
    return help_for_row(view, u->feature, row + ext_z8ui_legacy_offset(u, view), u->help_safe, u->help_empty);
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
        return row_help(u, u->view, row);
    }
    if (u->help_pending) {
        return row_help(u, u->help_saved_view, u->help_saved_row);
    }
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
    for (uint32_t i = 0u; i <= EXT_STATUS_SLT; ++i) {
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
typedef Z8UiLine WBuf;
#define wb_init(b)   z8ui_begin((b), lang)
#define wb_cat_w     z8ui_put_wide
#define wb_cat_a     z8ui_put_ascii
#define wb_cat_u32   z8ui_put_u32

static void wb_kv_lbl(WBuf *b, const ExtLabel4 *k, const ExtLabel4 *v, uint32_t lang) {
    wb_init(b);
    wb_cat_w(b, pick4(k, lang));
    wb_cat_a(b, ": ");
    wb_cat_w(b, pick4(v, lang));
}

static void wb_kv_a(WBuf *b, const ExtLabel4 *k, const char *v, uint32_t lang) {
    wb_init(b);
    wb_cat_w(b, pick4(k, lang));
    wb_cat_a(b, ": ");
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

static void apply_layout(ExtUiCtx *u, uint8_t *page, uint32_t count, int restore_root) {
    ext_menu_cancel_bounce(page);
    uint32_t old = abs_row(page);
    if (old < EXT_CHILD_ROWS) ROM_ROW_FOCUS(page, old, 0u);
    for (uint32_t i = 0u; i < EXT_CHILD_ROWS; ++i) {
        uint32_t item = EXT_ROW_BASE_ITEM + i;
        int show = (i < count);
        void *widget = ROM_FIND_WIDGET(item, page + 0x18u);
        ROM_ROW_DISABLE(page, i, (uint32_t)!show);
        if (!widget) continue;
        uintptr_t rdraw = (uintptr_t)ROM_ROW_DRAW;
        memcpy((uint8_t *)widget + 0x48u, &rdraw, sizeof(rdraw));
        ROM_DIRTY(widget, (uint32_t)show);
        for (uint32_t cid = VALUE_CHILD; cid <= 0x4baau; ++cid) {
            void *ch = ROM_FIND_CHILD(page, item, cid);
            if (ch) ROM_DYNAMIC(ch, 0u);
        }
    }
    uint32_t rc = ROM_ROW_COUNT(page);
    /* Stock ROM_LIST_LAYOUT (0x403ae8b0) adds a 1-row top indent when row_count <= 2,
     * while ROM_VIEW_LAYOUT clips the viewport to row_count rows (hiding row 1).
     * Clamp page+0x30 >= 3 across ROM_LIST_LAYOUT so 1-2 row views start flush at top. */
    st_u16(page + 0x30u, (uint16_t)(rc <= 2u ? 3u : rc));
    st_u16(page + 0x32u, restore_root ? u->root_row : 0u);
    st_u16(page + 0x58u, restore_root ? u->root_scroll : 0u);
    ROM_LIST_LAYOUT(page);
    st_u16(page + 0x30u, (uint16_t)rc);
    for (uint32_t i = 0u; i < EXT_CHILD_ROWS; ++i) {
        uint8_t *w = (uint8_t *)ROM_FIND_WIDGET(EXT_ROW_BASE_ITEM + i, page + 0x18u);
        if (!w) continue;
        int16_t b[4];
        memcpy(b, w + 0x10u, sizeof(b));
        b[2] = (int16_t)(b[0] + 632);
        ROM_RECT(w, b);
        const int16_t t[4] = {
            (int16_t)(b[0] + 8), (int16_t)(b[1] + 8),
            (int16_t)(b[2] - 8), (int16_t)(b[1] + 48)
        };
        memcpy(w + 0xc0u, t, sizeof(t));
    }
    ROM_VIEW_LAYOUT(page);
    if (restore_root) {
        st_u16(page + 0x32u, u->root_row);
        st_u16(page + 0x58u, u->root_scroll);
    }
    uint32_t vid = ROM_VIEW_ID(2u);
    int16_t rect[4] = { 0, 0, 0, 0 };
    if (restore_root) {
        memcpy(rect, u->root_view, sizeof(rect));
    } else {
        ROM_VIEW_RECT(vid, rect);
        rect[3] = (int16_t)(rect[3] - rect[1]);
        rect[1] = 0;
    }
    ROM_VIEW_SET(vid, rect);
    uint32_t focus = restore_root ? u->root_focus : 0u;
    if (focus >= count) focus = 0u;
    ROM_ROW_FOCUS(page, focus, 1u);
    ROM_SCROLLBAR(page);
    ext_menu_relayout_end_bar(page);
}

static void format_feature(uint32_t feature, const Z8FeatureRow *r, uint32_t lang, WBuf *b) {
    uint8_t values[Z8_FEATURE_VALUES];
    z8_features_get(feature, values);
    if (r->choices) {
        wb_kv_lbl(b, &r->title, &r->choices[z8_features_choice(r, values)], lang);
    } else {
        char text[Z8_FEATURE_TEXT] = {0};
        r->show(values, text);
        text[sizeof(text) - 1u] = 0;
        wb_kv_a(b, &r->title, text, lang);
    }
}

static void format_row(const ExtUiCtx *u, const ExtSnapshot *s, uint32_t row, uint32_t lang, WBuf *b) {
    wb_init(b);
    const Z8UiRow *r = page_row(u, u->view, row);
    if (r) {
        z8ui_format(r, s, b);
        return;
    }
    uint32_t feat = 0u;
    if (root_feature_at(u, u->view, row, &feat)) {
        format_feature(feat, &z8_features[feat].root, lang, b);
        return;
    }
#if EXT_USE_Z8UI
    if (u->z8ui_strip_back && u->view == VIEW_ROOT) {
        if (ext_z8ui_section_at(u, row)) wb_cat_w(b, pick4(&k_sections[ext_z8ui_section_at(u, row) - 1u], lang));
        return;
    }
    if (u->z8ui_strip_back && u->view == VIEW_BIRD && row == 0u) {
        wb_kv_lbl(b, &k_bird_af, s->af_bird_on ? &k_on : &k_off, lang);
        return;
    }
#endif
    row += ext_z8ui_legacy_offset(u, u->view);

    switch (u->view) {
    case VIEW_C64:
        if (row == 0u) wb_cat_w(b, pick4(&k_back_up, lang));
        else if (row == 1u) {
            wb_cat_w(b, pick4(&k_c64_lim, lang));
            wb_cat_a(b, ": ");
            wb_cat_u32(b, s->c64_limit ? s->c64_limit : 9u);
        } else if (row == 2u) {
            wb_kv_lbl(b, &k_c64_hide20, s->c64_hide_c20 ? &k_on : &k_off, lang);
        } else if (row == 3u) {
            wb_cat_w(b, pick4(&k_c64_del, lang));
            wb_cat_a(b, " ("); wb_cat_u32(b, s->c64_used_slots); wb_cat_a(b, ") >");
        } else if (row == 4u) {
            wb_cat_w(b, pick4(&k_c64_drv, lang));
            wb_cat_a(b, ": ");
            if (s->pref_drive == SC_DRIVE_A) wb_cat_a(b, "CFx (A)");
            else if (s->pref_drive == SC_DRIVE_B) wb_cat_a(b, "SD (B)");
            else wb_cat_w(b, pick4(&k_auto, lang));
        } else if (row == 5u) wb_cat_w(b, pick4(&k_c64_sync, lang));
        else if (row == 6u) {
            wb_cat_w(b, pick4(&k_c64_info, lang));
            wb_cat_a(b, ": "); wb_cat_u32(b, s->c64_used_slots);
            wb_cat_a(b, "  Gen "); wb_cat_u32(b, s->c64_head_gen);
            wb_cat_a(b, "  Save "); wb_cat_u32(b, s->c64_commits);
        } else {
            wb_kv_a(b, &k_c64_card, s->active_drive == 2u ? "B: (SD)" : "A: (CFx)", lang);
        }
        break;

    case VIEW_C64_DEL: {
        if (row == 0u) {
            wb_cat_w(b, pick4(&k_back_up, lang));
            break;
        }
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
        if (row == 0u) wb_cat_w(b, pick4(&k_back_up, lang));
        else if (row == 1u) wb_kv_lbl(b, &k_sq_master, s->sq_master_on ? &k_on : &k_off, lang);
        else if (row == 2u) {
            uint32_t sqm = (s->sq_mode < Z8_SQ_MODE_COUNT) ? s->sq_mode : 0u;
            wb_kv_lbl(b, &k_sq_mode, &k_sq_modes[sqm], lang);
        } else if (row == 3u) wb_cat_w(b, pick4(&k_sq_reset, lang));
        else if (row == 4u) {
            uint32_t bank = s->sq_active_bank & 3u;
            uint32_t g2m  = s->sq_g2_btn_mask[bank] & 0xFFFFu;
            char bk[5] = { '[', (char)('A' + bank), ']', ' ', '\0' };
            wb_cat_w(b, pick4(&k_sq_g2_bind, lang));
            wb_cat_a(b, ": ");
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
            wb_cat_a(b, ": ");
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
        } else {
            wb_cat_w(b, pick4(&k_sq_stat, lang));
            wb_cat_a(b, ": R "); wb_cat_u32(b, s->sq_sessions);
            wb_cat_a(b, " D "); wb_cat_u32(b, s->sq_isp_dropped);
            wb_cat_a(b, " K "); wb_cat_u32(b, s->sq_hotkey_cycles);
            wb_cat_a(b, " i "); wb_cat_u32(b, s->sq_imenu_hits);
        }
        break;

    case VIEW_FACEPRIO:
        if (row == 0u) wb_cat_w(b, pick4(&k_back_up, lang));
        else if (row == 1u) {
            const ExtLabel4 *ml = (s->fp_mode == Z8_FP_MODE_REID)      ? &k_fp_m_reid :
                                  (s->fp_mode == Z8_FP_MODE_LEFTMOST)  ? &k_fp_m_left :
                                  (s->fp_mode == Z8_FP_MODE_RIGHTMOST) ? &k_fp_m_right : &k_off;
            wb_kv_lbl(b, &k_fp_mode, ml, lang);
        } else if (row == 2u) {
            int idle = (s->fp_enroll_state == Z8_ENROLL_IDLE);
            wb_cat_w(b, pick4(idle ? &k_fp_enroll : &k_fp_cancel, lang));
            if (idle) wb_cat_a(b, " >");
        } else if (row == 3u) {
            wb_cat_w(b, pick4(&k_fp_list, lang));
            wb_cat_a(b, ": ");
            wb_cat_u32(b, s->fp_person_count);
            wb_cat_a(b, "/8 >");
        } else if (row == 4u) {
            wb_kv_lbl(b, &k_fp_bluebox, s->fp_blue_box_on ? &k_on : &k_off, lang);
        } else if (row == 5u) {
            const ExtLabel4 *sl = (s->fp_sensitivity == Z8_FP_SENS_LOOSE)  ? &k_fp_s_loose :
                                  (s->fp_sensitivity == Z8_FP_SENS_STRICT) ? &k_fp_s_strict : &k_fp_s_std;
            wb_kv_lbl(b, &k_fp_sens, sl, lang);
        } else if (row == 6u) {
            wb_kv_lbl(b, &k_fp_mvip, (s->fp_multi_vip_policy == Z8_FP_VIP_POLICY_BEST) ? &k_fp_mv_best : &k_fp_mv_ord, lang);
        } else if (row == 7u) {
            wb_kv_lbl(b, &k_fp_learn, s->fp_auto_learn_on ? &k_on : &k_off, lang);
        } else if (row == 8u) {
            wb_cat_w(b, pick4(&k_fp_reload, lang));
        } else {
            wb_cat_w(b, pick4(&k_fp_status, lang));
            wb_cat_a(b, ": ");
            if (s->fp_models_mask & Z8_AI_MDL_FACENP_V2) wb_cat_a(b, "FN ");
            if (s->fp_models_mask & Z8_AI_MDL_A1A)       wb_cat_a(b, "A1 ");
            if (s->fp_models_mask & Z8_AI_MDL_LAND5)     wb_cat_a(b, "L5 ");
            if (s->fp_models_mask == 0u)                 wb_cat_a(b, "IDLE ");
            wb_cat_a(b, "P:"); wb_cat_u32(b, s->fp_promotions);
            wb_cat_a(b, " B:"); wb_cat_u32(b, s->fp_blue_recolors);
            if (s->fp_auto_learn_updates > 0u) {
                wb_cat_a(b, " L:"); wb_cat_u32(b, s->fp_auto_learn_updates);
            }
            if (s->fp_active_vip_blue && s->fp_active_vip_person >= 0) {
                wb_cat_a(b, " #");
                wb_cat_u32(b, (uint32_t)(s->fp_active_vip_person + 1));
            }
        }
        break;

    case VIEW_PHOTO_SOURCE: {
        const ExtLabel4 *label = (row == 0u) ? &k_back_up :
            (row == 1u) ? &shot_label : &album_label;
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
        if (row == 0u) {
            wb_cat_w(b, pick4(&k_back_up, lang));
        } else if (s->fp_person_count == 0u) {
            wb_cat_w(b, pick4(&k_fp_empty, lang));
            wb_cat_a(b, " >");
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
                wb_cat_a(b, " >");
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
        if (row == 0u) wb_cat_w(b, pick4(&k_back_up, lang));
        else if (row == 1u) {
            wb_cat_a(b, "#"); wb_cat_u32(b, slot + 1u); wb_cat_a(b, " ");
            if (ps->valid && ps->label[0]) wb_cat_a(b, ps->label);
            else { wb_cat_a(b, "VIP "); wb_cat_u32(b, slot + 1u); }
            wb_cat_a(b, ": ");
            wb_cat_w(b, pick4(ps->enabled ? &k_on : &k_off, lang));
        } else if (row == 2u) wb_cat_w(b, pick4(&k_fpd_up, lang));
        else if (row == 3u) wb_cat_w(b, pick4(&k_fpd_down, lang));
        else if (row == 4u) wb_cat_w(b, pick4(&k_fpd_pin, lang));
        else if (row == 5u) {
            wb_cat_w(b, pick4(&k_fpd_inspect, lang));
            wb_cat_a(b, " ("); wb_cat_u32(b, ps->angle_count); wb_cat_a(b, "/4");
            if (lcnt > 0u) { wb_cat_a(b, "+"); wb_cat_u32(b, lcnt); }
            wb_cat_a(b, ") >");
        } else if (row == 6u) {
            wb_cat_w(b, pick4(&k_fpd_angle, lang));
            wb_cat_a(b, " ("); wb_cat_u32(b, ps->angle_count); wb_cat_a(b, "/4");
            if (lcnt > 0u) { wb_cat_a(b, "+"); wb_cat_u32(b, lcnt); }
            wb_cat_a(b, ") >");
        } else if (row == 7u) {
            wb_cat_w(b, pick4(&k_fpd_rstlrn, lang));
            wb_cat_a(b, " ("); wb_cat_u32(b, lcnt); wb_cat_a(b, "/4)");
        } else {
            wb_cat_w(b, pick4(u->face_del_armed ? &k_fpd_delcfm : &k_fpd_del, lang));
        }
        break;
    }

    case VIEW_AF_OPT:
    case VIEW_AF_MORE:
        row = af_row(u->view, row);
        if (row == 10u) wb_cat_w(b, pick4(&k_af_more, lang));
        else if (row == 0u) wb_cat_w(b, pick4(&k_back_up, lang));
#ifdef Z8_BIRD_AF
        else if (row == 14u) wb_cat_w(b, pick4(z8_bird_menu_title(0u), lang));
#endif
        else if (row == 13u) wb_kv_lbl(b, &k_af_bird, s->af_bird_on ? &k_on : &k_off, lang);
        else if (row == 11u) wb_kv_lbl(b, &k_af_follow, s->af_follow_subject ? &k_on : &k_off, lang);
        else if (row == 1u) wb_kv_lbl(b, &k_af_master, s->af_master_on ? &k_on : &k_off, lang);
        else if (row == 2u) {
            const ExtLabel4 *pl = (s->af_preset == Z8_AF_PRESET_PORTRAIT) ? &k_af_p_port :
                                  (s->af_preset == Z8_AF_PRESET_SPORTS)   ? &k_af_p_sport :
                                  (s->af_preset == Z8_AF_PRESET_VEHICLE)  ? &k_af_p_veh :
                                  (s->af_preset == Z8_AF_PRESET_CUSTOM)   ? &k_af_p_cust : &k_af_p_bird;
            wb_kv_lbl(b, &k_af_preset, pl, lang);
            if (s->af_follow_subject) wb_cat_a(b, " A");
        } else if (row == 3u) {
            wb_kv_lbl(b, &k_af_sticky, (s->af_pol_feat_mask & Z8_POL_FEAT_STICKY) ? &k_on : &k_off, lang);
        } else if (row == 4u) {
            wb_kv_lbl(b, &k_af_coast, (s->af_pol_feat_mask & Z8_POL_FEAT_COAST_REACQ) ? &k_on : &k_off, lang);
        } else if (row == 5u) {
            wb_kv_lbl(b, &k_af_part, (s->af_pol_feat_mask & Z8_POL_FEAT_PART_STAB) ? &k_on : &k_off, lang);
        } else if (row == 6u) {
            wb_kv_lbl(b, &k_af_depth, (Z8_AF_EFFECTIVE_B1(s->af_preset, s->af_b1_feat_mask) & Z8_B1_FEAT_DEPTH_SHRINK) ? &k_on : &k_off, lang);
        } else if (row == 7u) {
            wb_kv_lbl(b, &k_af_wave2, s->af_wave2_on ? &k_on : &k_off, lang);
        } else if (row == 8u) {
            wb_kv_lbl(b, &k_af_style, &k_af_strategy[s->af_b1_feat_mask >> Z8_AF_STRATEGY_SHIFT], lang);
        } else if (row == 12u) {
            wb_kv_lbl(b, &k_af_c2hd, &k_af_c2_modes[s->af_c2_hd_mode], lang);
        } else {
            wb_cat_w(b, pick4(&k_fp_status, lang));
            wb_cat_a(b, ": P "); wb_cat_u32(b, s->af_pol_hits);
            wb_cat_a(b, " B1 "); wb_cat_u32(b, s->af_b1_hits);
            wb_cat_a(b, " W2 "); wb_cat_u32(b, s->af_w2_hits);
            if (s->af_c2_submits) { wb_cat_a(b, " C2 "); wb_cat_u32(b, s->af_c2_submits); }
            if (s->af_cfg_override) wb_cat_a(b, " CFG");
        }
        break;

#ifdef Z8_BIRD_AF
    case VIEW_BIRD:
        if (row == 0u) wb_cat_w(b, pick4(&k_back_up, lang));
        else wb_kv_lbl(b, z8_bird_menu_title(row), z8_bird_menu_value(&s->af_bird, row), lang);
        break;
#endif

    case VIEW_FEATURE:
        if (row == 0u) wb_cat_w(b, pick4(&k_back_up, lang));
        else if (u->feature < z8_feature_menus && (row - 1u) < z8_features[u->feature].row_count) {
            format_feature(u->feature, &z8_features[u->feature].rows[row - 1u], lang, b);
        }
        break;

    case VIEW_DIAG:
        if (row == 0u) wb_cat_w(b, pick4(&k_back_up, lang));
        else if (row == 1u) wb_kv_a(b, &k_dg_fw, "C 4.71r2 AI+S&Q EL1", lang);
        else if (row == 2u) {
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
#if EXT_USE_Z8UI
    ext_z8ui_close(u);
    if (u->widgets_leased) {
        widgets_lease(u, 0);
        u->widgets_leased = 0u;
    }
#else
    widgets_lease(u, 0);
#endif
    u->active = 0u;
    u->bound = 0u;
}

static void maybe_timer(ExtUiCtx *u) {
    if (u && u->active && !timer_active(NULL)) {
        u->timer_epoch = u->epoch;
#if EXT_USE_Z8UI
        uint32_t period = (u->z8ui_active && (u->bound == 1u || u->z8ui_settle_ticks < 4u)) ? 60u : 200u;
#else
        uint32_t period = 200u;
#endif
        if (!ROM_TIMER_START(TIMER_SLOT, period, ext_menu_timer)) u->timer_epoch = 0u;
    }
}

__attribute__((section(".menu_render")))
static uint32_t ext_layout_and_hash(ExtUiCtx *u, const Z8UiPage *table, const ExtSnapshot *snap,
                                    uint32_t lang, uint32_t strip_back, uint32_t *out_hash) {
    uint32_t cnt = table ? ext_layout_table(u, table, snap, strip_back) : view_row_count(u->view, u->feature, snap);
    if (u->view == VIEW_C64_DEL) {
        u->c64_del_count = ext_cfg_list_c64_slots(u->c64_del_items, 110u);
        if (u->c64_del_count > 110u) u->c64_del_count = 110u;
        uint32_t max_p = (u->c64_del_count > 0u) ? ((u->c64_del_count - 1u) / C64_DEL_PAGE_SIZE) : 0u;
        if (u->c64_del_page > max_p) u->c64_del_page = max_p;
        cnt = c64_del_layout(u->c64_del_count, u->c64_del_page, NULL, NULL, NULL, NULL);
    }
    if (!table) {
        uint32_t skip = ext_z8ui_legacy_offset(u, u->view);
#if EXT_USE_Z8UI
        if (strip_back && u->view == VIEW_DIAG) ++skip; /* Reset is a row of the System section */
#endif
        cnt = cnt > skip ? cnt - skip : 0u;
    }

    /* Do not dirty the native touch-scroll backing surface on unrelated AF counters.
     * Hash the actual localized rows and header, never struct padding. */
    uint32_t h = snap->safe_bypass ^ (snap->bypass_reason << 4) ^ (snap->active_drive << 12) ^ (snap->af_birds << 20);
    for (uint32_t i = 0u; i < cnt; ++i) {
        WBuf row;
        format_row(u, snap, i, lang, &row);
        h = (h * 16777619u) ^ ext_crc32_ieee((const uint8_t *)row.buf, (row.len + 1u) * 2u);
    }
    h ^= (u->view << 24u) ^ (u->feature << 20u) ^ (lang << 16u) ^ (u->reset_armed << 8u) ^
         (u->face_sel_slot << 4u) ^ (u->face_video_warn << 3u) ^ (u->face_del_armed << 2u) ^ u->reset_done ^
         (u->c64_del_page << 12u) ^ (u->c64_del_armed_idx << 5u);
#if EXT_USE_Z8UI
    if (strip_back) {
        h = h * 16777619u ^ ((uint32_t)u->section << 16u | (uint32_t)u->pick_on << 8u | u->pick_row);
        if (u->pick_on) {
            uint32_t current;
            /* Without a value to store the snapshot does not change. */
            cnt = ext_z8ui_choices(u, (ExtSnapshot *)(uintptr_t)snap, u->pick_row, &current, UINT32_MAX, 0);
        }
    }
#endif
    *out_hash = h;
    return cnt;
}

__attribute__((section(".menu_render")))
static void render_view(ExtUiCtx *u, uint8_t *page, int relayout, int restore_root) {
    ExtSnapshot snap;
    ext_cfg_snapshot(&snap);
    uint32_t lang = ROM_LANGUAGE();
    u->help_empty = !snap.fp_person_count;
    u->help_safe = snap.safe_bypass ? (snap.bypass_reason == Z8_NF_BYPASS_SAFE_FLAG ? 2u : 1u) : 0u;
    const Z8UiPage *table = z8ui_page(u->view);
    uint32_t h = 0u;
#if EXT_USE_Z8UI
    /* Safe Bypass (no card or SAFE.FLAG) stays strictly 0-byte Z8UI: never allocate
     * or initialize Z8UI; render Nikon's native Page 0x5D5 fallback directly. */
    int want_z8ui = !snap.safe_bypass;
    if (!want_z8ui && u->z8ui_active) {
        ext_z8ui_close(u);
        u->bound = 0u;
    }
    u->z8ui_strip_back = want_z8ui ? 1u : 0u;
    if (!want_z8ui) u->section = u->pick_on = 0u;
    uint32_t cnt = ext_layout_and_hash(u, table, &snap, lang, u->z8ui_strip_back, &h);
    if (want_z8ui && u->pick_on && !cnt) {
        /* The row lost its values while the list was open, for example because it turned grey. */
        u->pick_on = 0u;
        relayout = 1;
        cnt = ext_layout_and_hash(u, table, &snap, lang, 1u, &h);
    }
    if (want_z8ui) {
        u->row_count = cnt;
        uint32_t want_focus = (relayout || restore_root)
            ? ext_z8ui_get_focus_mem(u)
            : UINT32_MAX;
        if (want_focus != UINT32_MAX && cnt > 0u && want_focus >= cnt) want_focus = cnt - 1u;
        int first_open = !u->bound;
        if (first_open) {
            /* Hide native page->content before Nikon runs its initial 0x5D5 draw pass,
             * and do NOT call ROM_REDRAW here (calling ROM_REDRAW prematurely flushes a
             * black screen before Nikon paints the left stock category bar). */
            uint32_t init_row = (want_focus != UINT32_MAX && want_focus < EXT_CHILD_ROWS) ? want_focus : 0u;
            ext_z8ui_set_native_content_vis(page, 0u);
            u->z8ui_content_hidden = 1u;
            st_u16(page + 0x32u, (uint16_t)init_row);
            st_u16(page + 0x58u, 0u);
            ROM_ROW_FOCUS(page, init_row, 1u);
            u->bound = 1u;
        }
        int force = (first_open || !u->z8ui_active || relayout || restore_root || lang != u->language || h != u->last_hash);
        if (ext_z8ui_present(u, page, &snap, lang, want_focus, h, force, first_open)) {
            u->language = lang;
            u->last_hash = h;
            maybe_timer(u);
            return;
        }
        /* Z8UI open/alloc failed: restore native content and fall back to native 0x5D5. */
        ext_z8ui_fallback_on_fail(u, page);
        cnt = ext_layout_and_hash(u, table, &snap, lang, 0u, &h);
    }
#else
    uint32_t cnt = ext_layout_and_hash(u, table, &snap, lang, 0u, &h);
#endif
    if (!u->bound || relayout || cnt != u->row_count || lang != u->language || h != u->last_hash) {
#if EXT_USE_Z8UI
        if (!u->widgets_leased) {
            widgets_lease(u, 1);
            u->widgets_leased = 1u;
        }
#endif
        if (lang != u->language && u->bound) {
            void *ff = font_rec_ptr(FONT_FILE);
            void *fw = font_rec_ptr(FONT_WIDE);
            if (ff) memcpy(ff, u->saved_fonts[0], sizeof(u->saved_fonts[0]));
            if (fw) memcpy(fw, u->saved_fonts[1], sizeof(u->saved_fonts[1]));
        }
        if (!u->bound || relayout || cnt != u->row_count) {
            apply_layout(u, page, cnt, restore_root);
            u->row_count = cnt;
        }
        for (uint32_t i = 0u; i < cnt; ++i) {
            WBuf wb;
            format_row(u, &snap, i, lang, &wb);
            void *node = ROM_FIND_WIDGET(EXT_ROW_BASE_ITEM + i, page + 0x18u);
            bind_wide_slot(node, i, lang, wb.buf);
            const Z8UiRow *r = page_row(u, u->view, i);
            uint32_t lr = i + ext_z8ui_legacy_offset(u, u->view);
            ROM_ITEM_GRAY(page, EXT_ROW_BASE_ITEM + i, r ? z8ui_state(r, &snap) == Z8UI_GREY :
                          row_gray(&snap, u->view, lr));
        }
        /* Focus after binding the actual text, including the native row cursor. */
        if ((u->view == VIEW_FACE_LIST || u->view == VIEW_PHOTO_SOURCE) && relayout && cnt > 1u) {
            ROM_ROW_FOCUS(page, 0u, 0u);
            st_u16(page + 0x32u, 1u);
            ROM_ROW_FOCUS(page, 1u, 1u);
            ROM_SCROLLBAR(page);
        }
        void *st = ROM_FIND_WIDGET(TITLE_STATUS, page + 0x18u);
        if (st) {
            const ExtLabel4 *sl = snap.safe_bypass
                ? ((snap.bypass_reason == Z8_NF_BYPASS_SAFE_FLAG) ? &k_st_bp_flag : &k_st_bp_card)
                : ((snap.active_drive == 2u) ? &k_st_pure_b : &k_st_pure_a);
            ROM_DYNAMIC(st, 1u);
            bind_wide_slot(st, EXT_STATUS_SLT, lang, pick4(sl, lang));
        }
        ROM_HELP_LAYOUT(page);
        if (!u->bound) u->bound = 1u;
        u->language = lang;
        u->last_hash = h;
        ROM_MARK(page + 0x18u, UINT64_C(0x403efe48));
        ROM_REDRAW(UINT64_C(0x403efe74), 3u, 7u);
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
    uint32_t restore_help = 0u, saved_row = 0u;
    if (!u->active || u->page != page) {
        uint32_t hp = u->help_pending, hv = u->help_saved_view, hr = u->help_saved_row;
        release_ui(u);
        u->page = (uint8_t *)page;
        u->active = 1u;
        ++u->epoch;
        u->view = hp ? hv : VIEW_ROOT;
        u->help_pending = 0u;
        restore_help = hp;
        saved_row = hr;
        u->bound = 0u;
        u->root_focus = 0u;
        u->reset_armed = 0u;
        u->reset_done = 0u;
        u->language = UINT32_MAX;
#if EXT_USE_Z8UI
        /* Preserve focus memory across all menu levels (root, submenus, sub-submenus,
         * and per-module VIEW_FEATURE pages) when exiting and re-entering Page 0x5D5. */
        u->z8ui_active = 0u;
        u->z8ui_content_hidden = 0u;
        u->z8ui_settle_ticks = 0u;
        u->widgets_leased = 0u;
        u->section = u->pick_on = 0u;
#else
        widgets_lease(u, 1);
#endif
    } else {
        u->help_pending = 0u;
    }
    if (u->resume_source) {
        u->resume_source = 0u;
        u->view = VIEW_PHOTO_SOURCE;
#if EXT_USE_Z8UI
        u->section = 2u; /* Focus, for the way back */
#endif
    }
    render_view(u, (uint8_t *)page, 1, 0);
#if EXT_USE_Z8UI
    if (!u->z8ui_active && restore_help && saved_row < u->row_count && abs_row(u->page) != saved_row) {
#else
    if (restore_help && saved_row < u->row_count && abs_row(u->page) != saved_row) {
#endif
        ROM_ROW_FOCUS(u->page, abs_row(u->page), 0u);
        st_u16(u->page + 0x58u, 0u);
        st_u16(u->page + 0x32u, (uint16_t)saved_row);
        ROM_ROW_FOCUS(u->page, saved_row, 1u);
        ROM_SCROLLBAR(u->page);
        ROM_MARK(u->page + 0x18u, UINT64_C(0x403efe48));
        ROM_REDRAW(UINT64_C(0x403efe74), 3u, 7u);
    }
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
    /* Do NOT consume u->bound==1 here: Nikon may still run ROM_LIST_LAYOUT right after
     * refresh during page open. Re-apply layout now AND let the first 200ms timer confirm it. */
#if EXT_USE_Z8UI
    if (u->z8ui_active) {
        const Z8UiEntryTableAbi *tbl = ext_z8ui_table();
        if (u->bound == 1u && tbl && tbl->host_is_defer_pending &&
            tbl->host_is_defer_pending(u->z8ui_host)) {
            /* Wait for Nikon's own initial page-open draw pass (which paints the left
             * category bar and then invokes our deferred painter atomically). */
            ext_z8ui_set_native_content_vis((uint8_t *)page, 0u);
            u->z8ui_content_hidden = 1u;
            maybe_timer(u);
            return 0;
        }
        u->z8ui_content_hidden = 0u;
        u->z8ui_settle_ticks = 0u;
        u->z8ui_last_hash = 0u;
        u->last_hash = 0u;
        render_view(u, (uint8_t *)page, 0, 0);
        return 0;
    }
#endif
    render_view(u, (uint8_t *)page, (u->bound == 1u) ? 1 : 0, 0);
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
#if EXT_USE_Z8UI
    if (u->z8ui_active) {
        const Z8UiEntryTableAbi *tbl = ext_z8ui_table();
        int defer_still_pending = (tbl && tbl->host_is_defer_pending &&
                                   tbl->host_is_defer_pending(u->z8ui_host));
        if (defer_still_pending) {
            u->bound = 2u;
            u->z8ui_last_hash = 0u;
            u->last_hash = 0u;
        } else if (u->bound == 1u) {
            u->bound = 2u;
            u->z8ui_settle_ticks = 4u;
        } else if (u->z8ui_settle_ticks < 4u) {
            ++u->z8ui_settle_ticks;
            u->z8ui_last_hash = 0u;
            u->last_hash = 0u;
        }
        render_view(u, u->page, 0, 0);
        return;
    }
#endif
    int first_post_entry = (u->bound == 1u);
    if (first_post_entry) {
        u->bound = 2u;
        int16_t cur_rect[4] = { 0, 0, 0, 0 };
        ROM_VIEW_RECT(ROM_VIEW_ID(2u), cur_rect);
        if (cur_rect[1] != 0 || abs_row(u->page) != 0u) first_post_entry = 0;
    }
    render_view(u, u->page, first_post_entry, 0);
}

__attribute__((section(".z8ui.ext_menu"), noinline))
static void leave_subview(ExtUiCtx *u) {
#if EXT_USE_Z8UI
    if (u->z8ui_active) {
        ext_z8ui_mirror_focus(u, ext_z8ui_table());
        if (u->pick_on || u->view == VIEW_ROOT) {
            if (u->pick_on) u->pick_on = 0u;
            else u->section = 0u;
            render_view(u, u->page, 1, 0);
            return;
        }
    }
#endif
    if (u->bound == 1u) u->bound = 2u;
    u->reset_armed = 0u;
    u->reset_done = 0u;
    u->face_del_armed = 0u;
    u->face_video_warn = 0u;
    u->c64_del_armed_idx = 0u;
    const Z8UiPage *page = z8ui_page(u->view);
    if (page && page->parent != VIEW_ROOT) {
        u->view = page->parent;
        render_view(u, u->page, 1, 0);
        return;
    }
    if (u->view == VIEW_C64_DEL) {
        u->c64_del_page = 0u;
        u->view = VIEW_C64;
        render_view(u, u->page, 1, 0);
        return;
    }
    if (u->view == VIEW_AF_MORE || u->view == VIEW_BIRD) {
#if EXT_USE_Z8UI
        u->view = u->view == VIEW_BIRD && u->z8ui_active ? VIEW_ROOT : VIEW_AF_OPT;
#else
        u->view = VIEW_AF_OPT;
#endif
        render_view(u, u->page, 1, 0);
        return;
    }
    if (u->view == VIEW_PHOTO_SOURCE) {
        uint32_t origin = (u->face_sel_slot < 8u) ? 6u : (u->face_sel_slot == 9u) ? 1u : 2u;
        u->view = (u->face_sel_slot < 8u) ? VIEW_FACE_DETAIL :
            (u->face_sel_slot == 9u) ? VIEW_FACE_LIST : VIEW_FACEPRIO;
        if (u->face_sel_slot >= 8u) u->face_sel_slot = 0u;
#if EXT_USE_Z8UI
        if (u->z8ui_active) {
            ext_z8ui_set_focus_mem(u, origin > 0u ? origin - 1u : 0u);
        }
#endif
        render_view(u, u->page, 1, 0);
#if EXT_USE_Z8UI
        if (u->z8ui_active) return;
#endif
        if (origin < u->row_count && abs_row(u->page) != origin) {
            ROM_ROW_FOCUS(u->page, abs_row(u->page), 0u);
            st_u16(u->page + 0x32u, (uint16_t)origin);
            ROM_ROW_FOCUS(u->page, origin, 1u);
            ROM_SCROLLBAR(u->page);
            ROM_MARK(u->page + 0x18u, UINT64_C(0x403efe48));
            ROM_REDRAW(UINT64_C(0x403efe74), 3u, 7u);
        }
        return;
    }
    if (u->view == VIEW_FACE_DETAIL) {
        u->view = VIEW_FACE_LIST;
        render_view(u, u->page, 1, 0);
        return;
    }
    if (u->view == VIEW_FACE_LIST) {
        u->view = VIEW_FACEPRIO;
        render_view(u, u->page, 1, 0);
        return;
    }
    u->view = VIEW_ROOT;
    render_view(u, u->page, 1, 1);
}

#ifdef __clang__
__attribute__((section(".menu_aux.mp.z8ui"), noinline, minsize))
#else
__attribute__((section(".menu_aux.mp.z8ui"), noinline))
#endif
int ext_menu_nav_action(void *action_arg) {
    ExtMenuAction *a = (ExtMenuAction *)action_arg;
    if (!a) return 0;
#if EXT_USE_Z8UI
    ExtUiCtx *u = ui_ctx_get(0);
    if (u && u->active && u->z8ui_active && u->z8ui_host &&
        u->page == a->page && same_ext_page(a->page)) {
        const Z8UiEntryTableAbi *tbl = ext_z8ui_table();
        if (tbl && tbl->struct_size >= sizeof(Z8UiEntryTableAbi) && tbl->host_view_input) {
            if (u->z8ui_settle_ticks < 4u || ext_z8ui_content_visible(u->page)) {
                ext_z8ui_set_native_content_vis(u->page, 0u);
            }
            Z8UiAbiPageInput in = {
                (a->event == 0x283u || a->event == 0x29du) ? Z8UI_ABI_IN_UP : Z8UI_ABI_IN_DOWN,
                0, 0, 0
            };
            (void)tbl->host_view_input(u->z8ui_host, &in);
            ext_z8ui_mirror_focus(u, tbl);
            return 0;
        }
    }
#endif
    if (a->event == 0x283u || a->event == 0x29du) return ROM_STOCK_UP_ACTION(a);
    return ROM_STOCK_DOWN_ACTION(a);
}

int ext_menu_help_action(void *action_arg) {
    ExtMenuAction *a = (ExtMenuAction *)action_arg;
    ExtUiCtx *u = ui_ctx_get(0);
    if (a && u && u->active && u->page == a->page && same_ext_page(a->page)) {
#if EXT_USE_Z8UI
        if (u->z8ui_active && u->z8ui_host) {
            const Z8UiEntryTableAbi *tbl = ext_z8ui_table();
            if (tbl && tbl->struct_size >= sizeof(Z8UiEntryTableAbi) && tbl->host_view_input) {
                a->target = UI_STAY;
                Z8UiAbiPageInput in = { Z8UI_ABI_IN_HELP, 0, 0, 0 };
                (void)tbl->host_view_input(u->z8ui_host, &in);
                return 0;
            }
        }
#endif
        u->help_saved_view = u->view;
        u->help_saved_row = abs_row(u->page);
        u->help_pending = 1u;
    }
    return 0;
}

int ext_menu_back_action(void *action_arg) {
    ExtMenuAction *a = (ExtMenuAction *)action_arg;
    if (!a) return 0;
    ExtUiCtx *u = ui_ctx_get(0);
    if (u && u->active && u->page == a->page && same_ext_page(a->page)) {
#if EXT_USE_Z8UI
        if (u->z8ui_active && u->z8ui_host) {
            const Z8UiEntryTableAbi *tbl = ext_z8ui_table();
            if (tbl && tbl->struct_size >= sizeof(Z8UiEntryTableAbi) &&
                tbl->host_is_modal_open && tbl->host_view_input &&
                tbl->host_is_modal_open(u->z8ui_host)) {
                a->target = UI_STAY;
                Z8UiAbiPageInput in = { Z8UI_ABI_IN_BACK, 0, 0, 0 };
                (void)tbl->host_view_input(u->z8ui_host, &in);
                return 0;
            }
        }
#endif
#if EXT_USE_Z8UI
        if (u->view != VIEW_ROOT || (u->z8ui_active && (u->section || u->pick_on))) {
#else
        if (u->view != VIEW_ROOT) {
#endif
            a->target = UI_STAY;
            leave_subview(u);
            return 0;
        }
    }
    if (a->event == UI_LEFT || a->event == UI_TOUCH_BACK) {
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

static void open_view(ExtUiCtx *u, uint32_t view) {
#if EXT_USE_Z8UI
    if (u->z8ui_active) {
        ext_z8ui_mirror_focus(u, ext_z8ui_table());
    }
#endif
    if (u->view == VIEW_ROOT) {
        u->root_row = (uint16_t)ld_u16(u->page + 0x32u);
        u->root_scroll = (uint16_t)ld_u16(u->page + 0x58u);
        u->root_focus = abs_row(u->page);
        ROM_VIEW_RECT(ROM_VIEW_ID(2u), u->root_view);
    }
    u->view = view;
    u->reset_armed = 0u;
    u->reset_done = 0u;
    u->face_del_armed = 0u;
    u->face_video_warn = 0u;
    render_view(u, u->page, 1, 0);
}

#if EXT_USE_Z8UI
/* OK on a section, on a row with a list of values, or on one of those values. */
EXT_Z8UI_SEC static int ext_z8ui_press(ExtUiCtx *u, ExtSnapshot *s, uint32_t row) {
    uint32_t current = UINT32_MAX;
    if (u->pick_on) {
        (void)ext_z8ui_choices(u, s, u->pick_row, &current, row, 1);
        u->pick_on = 0u;
        render_view(u, u->page, 1, 0);
        if (s->reset_answer == Z8UI_RESET_YES) ext_z8ui_show_notice(u, &k_dg_done, ROM_LANGUAGE());
        return 1;
    }
    if (ext_z8ui_section_at(u, row)) {
        u->section = (uint8_t)ext_z8ui_section_at(u, row);
        render_view(u, u->page, 1, 0);
        return 1;
    }
    uint32_t n = ext_z8ui_choices(u, s, row, &current, UINT32_MAX, 0);
    if (!n) return 0;
    u->pick_on = 1u;
    u->pick_row = (uint8_t)row;
    u->pick_focus = (uint8_t)(current < n ? current : 0u);
    render_view(u, u->page, 1, 0);
    return 1;
}
#endif

int ext_menu_activate(void *action_arg) {
    ExtMenuAction *a = (ExtMenuAction *)action_arg;
    ExtUiCtx *u = ui_ctx_get(0);
    if (!a || !u || !u->active || u->page != a->page || !same_ext_page(a->page)) return 0;
    uint32_t ev = a->event;
    if (ev != 0x286u && ev != 0x28bu && ev != 0x29fu && ev != 0x2aeu) return 0;
    uint32_t row = abs_row(u->page);
#if EXT_USE_Z8UI
    if (u->z8ui_active && u->z8ui_host) {
        const Z8UiEntryTableAbi *tbl = ext_z8ui_table();
        if (tbl && tbl->struct_size >= sizeof(Z8UiEntryTableAbi)) {
            if (tbl->host_is_modal_open && tbl->host_view_input &&
                tbl->host_is_modal_open(u->z8ui_host)) {
                Z8UiAbiPageInput in = { Z8UI_ABI_IN_OK, 0, 0, 0 };
                (void)tbl->host_view_input(u->z8ui_host, &in);
                return 0;
            }
            if (tbl->host_get_focus) row = tbl->host_get_focus(u->z8ui_host);
        }
        ext_z8ui_set_focus_mem(u, row);
    }
#endif
    if (row >= u->row_count) return 0;

    int first_post_entry = (u->bound == 1u);
    if (first_post_entry) u->bound = 2u;

    ExtSnapshot s;
    ext_cfg_snapshot(&s);

#if EXT_USE_Z8UI
    if (u->z8ui_active && ext_z8ui_press(u, &s, row)) return 0;
#endif
    const Z8UiRow *r = page_row(u, u->view, row);
    if (r) {
        uint32_t to = z8ui_press(r, &s);
        if (to == Z8UI_LEAVE && u->view == VIEW_ROOT) a->target = EXT_PARENT_PAGE;
        else if (to == Z8UI_LEAVE) leave_subview(u);
        else if (to == Z8UI_STAY) render_view(u, u->page, first_post_entry, 0);
        else open_view(u, to);
        return 0;
    }
    uint32_t feat = 0u;
    if (root_feature_at(u, u->view, row, &feat)) {
        if (!z8_features[feat].row_count) {
            z8_features_press(feat, &z8_features[feat].root);
            render_view(u, u->page, first_post_entry, 0);
        } else {
            u->feature = feat;
            open_view(u, VIEW_FEATURE);
        }
        return 0;
    }

#if EXT_USE_Z8UI
    if (u->z8ui_active && u->view == VIEW_BIRD && row == 0u) {
        ext_cfg_bird_af(!s.af_bird_on);
        render_view(u, u->page, first_post_entry, 0);
        return 0;
    }
#endif
    row += ext_z8ui_legacy_offset(u, u->view);
    if (row == 0u) {
        leave_subview(u);
        return 0;
    }
    if (row_gray(&s, u->view, row)) return 0;
    uint32_t current, count = legacy_choices(u->view, row, &s, &current, UINT32_MAX);
    if (count) {
        (void)legacy_choices(u->view, row, &s, &current, current + 1u < count ? current + 1u : 0u);
        legacy_apply(u->view, row, &s);
        render_view(u, u->page, first_post_entry, 0);
        return 0;
    }

    switch (u->view) {
    case VIEW_C64:
        if (row == 2u) {
            ext_cfg_apply_c64_hide_c20(s.c64_hide_c20 ? 0u : 1u);
        } else if (row == 3u) {
            u->c64_del_page = 0u;
            u->c64_del_armed_idx = 0u;
            open_view(u, VIEW_C64_DEL);
            return 0;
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
        if (row == 2u) {
            if (s.fp_enroll_state != Z8_ENROLL_IDLE) {
                z8_face_enroll_cancel();
            } else if (!s.safe_bypass) {
                u->face_sel_slot = 8u;
                open_view(u, VIEW_PHOTO_SOURCE);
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
            open_view(u, VIEW_FACE_LIST);
            return 0;
        } else if (row == 4u) {
            ext_cfg_apply_faceprio(s.fp_mode, s.fp_blue_box_on ? 0u : 1u, s.fp_sensitivity,
                                   s.fp_multi_vip_policy, s.fp_hotkey_btn);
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
#if EXT_USE_Z8UI
                if (u->z8ui_active && u->z8ui_host) {
                    ext_z8ui_show_notice(u, &notice_text[0], ROM_LANGUAGE());
                    return 0;
                }
#endif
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
            open_view(u, VIEW_PHOTO_SOURCE);
            return 0;
        }
        if (row >= 1u && (row - 1u) < s.fp_person_count && (row - 1u) < Z8_ENROLL_MAX_UI_PERSONS &&
            s.fp_persons[row - 1u].valid) {
            u->face_sel_slot = row - 1u;
            open_view(u, VIEW_FACE_DETAIL);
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
            open_view(u, VIEW_PHOTO_SOURCE);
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

    case VIEW_AF_OPT:
    case VIEW_AF_MORE:
        row = af_row(u->view, row);
        if (row == 10u || row == 14u) {
            open_view(u, row == 14u ? VIEW_BIRD : VIEW_AF_MORE);
            return 0;
        }
        if (row == 11u) {
            ext_cfg_follow_subject(!s.af_follow_subject);
        } else if (row == 13u) {
            ext_cfg_bird_af(!s.af_bird_on);
        } else if (row == 1u) {
            ext_cfg_apply_af_opt(s.af_master_on ? 0u : 1u, s.af_preset,
                                 s.af_pol_feat_mask, s.af_b1_feat_mask, s.af_wave2_on);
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
        }
        break;

#ifdef Z8_BIRD_AF
    case VIEW_BIRD: {
        struct z8_bird_options o = s.af_bird;
        z8_bird_menu_press(&o, row);
        ext_cfg_bird_options(&o);
        break;
    }
#endif

    case VIEW_FEATURE:
        if (u->feature < z8_feature_menus && (row - 1u) < z8_features[u->feature].row_count) {
            z8_features_press(u->feature, &z8_features[u->feature].rows[row - 1u]);
        }
        break;

    case VIEW_DIAG:
        if (row == 5u && !s.safe_bypass) {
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

    render_view(u, u->page, first_post_entry, 0);
    return 0;
}

#endif /* EXT_MENU_CONTROLLER */
