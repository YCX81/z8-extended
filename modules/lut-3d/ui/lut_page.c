/* SPDX-License-Identifier: GPL-3.0-only
 * Setup -> Z8 Extensions -> 3D LUT Grading. Also linked when lut-3d is disabled: the
 * settings then go to modules/lut-3d/stub. */
#include "z8_ui.h"

static const Z8UiText master = LABEL4("3D LUT Master", "3D LUT 总开关", "3D LUT 總開關", "3D LUT 全体");
static const Z8UiText preview = LABEL4("Viewfinder Preview", "实时取景预览", "即時取景預覽", "ライブ表示");
static const Z8UiText still = LABEL4("Still JPEG", "照片直出应用", "照片直出套用", "静止画 JPEG");
static const Z8UiText live = LABEL4("Live Photo Video", "实况视频应用", "實況影片套用", "ライブ動画");
static const Z8UiText np3 = LABEL4("Disable NP3", "关闭 NP3", "關閉 NP3", "NP3 を無効化");
static const Z8UiText clear = LABEL4("Clear Active LUT", "清除当前 LUT", "清除目前 LUT", "LUT を解除");
static const Z8UiText reset = LABEL4("Reset Preview Pool", "重置预览缓冲", "重設預覽緩衝", "プレビュー再初期化");
static const Z8UiText active = LABEL4("Active", "当前", "目前", "現在");

Z8UI_HELP(h_master, "Master switch for 3D LUT\ncolor grading. When enabled,\noutputs toggled below receive\nthe loaded .cube LUT.", "3D LUT 调色总开关。\n开启后，下方已打开的预览、\n直出照片或实况视频将应用\n当前载入的 .cube LUT。", "3D LUT 調色總開關。\n開啟後，下方已開啟的預覽、\n直出照片或實況影片將套用\n目前載入的 .cube LUT。", "3D LUT のマスタースイッチ\nです。\nオンにすると下で有効にした\n出力へ .cube LUT を適用し\nます。");
Z8UI_HELP(h_lp, "Preview the active 3D LUT in\nreal time on the LCD and EVF\nwhile framing.", "在取景器与背屏实时预览\nLUT 调色效果，便于现场把\n控曝光与色调。", "在觀景器與背螢幕即時預覽\nLUT 調色效果，便於現場把\n控曝光與色調。", "撮影中のモニターと EVF に\nLUT の色味をリアルタイム表\n示します。");
Z8UI_HELP(h_jpeg, "Bake the active 3D LUT into\nsaved JPEG photos directly\nin-camera.", "将当前 3D LUT 色彩直接烘\n焙写入机内直出 JPEG 照片\n（RAW 原始数据不受影响）。", "將目前 3D LUT 色彩直接烘\n焙寫入機內直出 JPEG 照片\n（RAW 原始資料不受影響）。", "保存する JPEG 静止画へ LUT\nの色味を直接適用します\n（RAW には影響しません）。");
Z8UI_HELP(h_clip, "Apply the active 3D LUT to\nrecorded Live Photo video\nclips.", "对录制的实况短视频同步应\n用当前 3D LUT 调色。", "對錄製的實況短片同步套用\n目前 3D LUT 調色。", "ライブ動画にも現在の 3D\nLUT を適用します。");
Z8UI_HELP(h_clear, "Unload the active LUT from\nmemory and return to normal\ncolors. The .cube file on the\ncard is not deleted.", "卸载当前生效的 LUT 并恢\n复原厂色彩。\n此操作仅取消加载，不会删\n除存储卡上的 .cube 文件。", "卸載目前生效的 LUT 並恢\n復原廠色彩。\n此操作僅取消載入，不會刪\n除記憶卡上的 .cube 檔案。", "現在の LUT を解除し通常の\n色に戻します。\nカード上の .cube ファイル\nは削除されません。");
Z8UI_HELP(h_pool, "Reset the Live View LUT\npreview buffer if the preview\ncolor ever appears stale or\nfrozen.", "若实时取景 LUT 预览偶尔\n卡住或色彩未刷新，可点此\n重置预览缓冲。", "若即時取景 LUT 預覽偶爾\n卡住或色彩未重新整理，可\n點此重設預覽緩衝。", "プレビューの色更新が止まっ\nた時に LUT バッファを再初\n期化します。");
Z8UI_HELP(h_path, "Shows the filename and card\npath of the currently loaded\n3D LUT.", "只读状态项：显示当前已加\n载的 .cube LUT 文件名与\n所在卡路径。", "唯讀狀態項：顯示目前已載\n入的 .cube LUT 檔名與所\n在卡路徑。", "現在読み込まれている LUT\nファイル名を表示します（表\n示専用）。");

Z8UI_HELP(h_np3, "When enabled, photos that use\nthe active LUT temporarily\nuse the Flat Picture Control\ninstead of a custom NP3, so\nthe LUT is not stacked on the\nNP3 look. Your NP3 returns\nwhen LUT is off.",
          "开启后，启用 LUT 的照片会\n临时使用「平直」优化校准，\n不再叠加自定义 NP3 的色调；\n关闭 LUT 或本开关后自动恢\n复原来的 NP3。",
          "開啟後，啟用 LUT 的照片會\n暫時使用「平直」最佳化校準，\n不再疊加自訂 NP3 的色調；\n關閉 LUT 或本開關後自動恢\n復原本的 NP3。",
          "オンにすると、LUT を使用す\nる写真はカスタム NP3 の代\nわりに「フラット」ピクチャ\nーコントロールを使い、NP3\nの色味と重ねません。LUT ま\nたはこの設定をオフにすると\n元の NP3 に戻ります。");

static void apply(ExtSnapshot *s) {
    ext_cfg_apply_lut(s->lut_state.master_on, s->lut_state.preview_on, s->lut_state.still_on, s->lut_state.live_on);
    ext_cfg_apply_lut_np3_off(s->lut_np3_off);
}
static void run_clear(ExtSnapshot *s) { (void)s; ext_cfg_clear_lut(); }
static void run_reset(ExtSnapshot *s) { (void)s; ext_cfg_reset_lut_preview(); }

static void show_active(const ExtSnapshot *s, Z8UiLine *l) {
    if (s->lut_state.active_path[0]) z8ui_put_ascii(l, s->lut_state.active_path);
    else z8ui_put(l, &z8ui_none);
}

static const Z8UiRow rows[] = {
    Z8UI_BACK,
    Z8UI_TOGGLE(master, h_master, lut_state.master_on, apply),
    Z8UI_TOGGLE(preview, h_lp, lut_state.preview_on, apply),
    Z8UI_TOGGLE(still, h_jpeg, lut_state.still_on, apply),
    Z8UI_TOGGLE(live, h_clip, lut_state.live_on, apply),
    Z8UI_TOGGLE(np3, h_np3, lut_np3_off, apply),
    Z8UI_ACTION(clear, h_clear, run_clear),
    Z8UI_ACTION(reset, h_pool, run_reset),
    Z8UI_INFO(active, h_path, .value = show_active),
};
Z8UI_DEFINE_PAGE(lut, ROOT, rows);
