/* SPDX-License-Identifier: GPL-3.0-only
 * Setup -> Z8 Extensions -> Live Photo, and its format list. */
#include "z8_ui.h"

static const Z8UiText capture = LABEL4("Record Live Photos", "实况开关", "實況開關", "ライブ撮影");
static const Z8UiText format = LABEL4("Format", "实况格式", "實況格式", "写真形式");
static const Z8UiText mute = LABEL4("Mute shutter sound", "快门静音", "快門靜音", "シャッター静音");
static const Z8UiText key = LABEL4("Playback button", "回放按键", "重播按鍵", "再生ボタン");
static const Z8UiText folder = LABEL4("Folder", "实况存储位置", "實況儲存位置", "保存先フォルダ");
static const Z8UiText export_log = LABEL4("Save log to card", "导出实况诊断日志", "匯出實況記錄檔", "ログを出力");
static const Z8UiText stats = LABEL4("Counters", "统计", "統計", "回数");
static const Z8UiText apple   = LABEL4("Apple Live Photo", "Apple Live Photo", "Apple Live Photo", "Apple Live Photo");
static const Z8UiText android = LABEL4("Android Motion Photo", "Android Motion Photo", "Android Motion Photo", "Android Motion Photo");
static const Z8UiText dual    = LABEL4("Dual output", "双格式输出", "雙格式輸出", "両形式で保存");

Z8UI_HELP(h_live, "Record a short video clip\nalongside each photo (Live\nPhoto). Configure format,\nmute, playback key, folder,\nand diagnostics inside.", "拍照时同步记录一段实况短\n视频（Live Photo）。\n进入后可设置格式、静音、\n回放按键、保存目录与日志。", "拍照時同步記錄一段實況短\n片（Live Photo）。\n進入後可設定格式、靜音、\n重播按鍵、儲存目錄與日誌。", "静止画と同時に短い動画（ラ\nイブフォト）を記録します。\n形式、静音、再生ボタン、保\n存先、ログを確認できます。");
Z8UI_HELP(h_lp_fmt, "Apple: photo and MOV.\nAndroid: one JPG. Dual: both.", "苹果：照片加 MOV。安卓：单\n个 JPG。双输出：两者都存。", "蘋果：照片加 MOV。安卓：單\n一 JPG。雙輸出：兩者都存。", "Apple: 写真と MOV。\nAndroid: JPG 一つ。両方も\n選べます。");
Z8UI_HELP(h_mute, "Keeps the shutter sound out\nof the clip.", "避免快门声录入实况视频。", "避免快門聲錄入實況影片。", "シャッター音がライブ動画に\n入らないようにします。");
Z8UI_HELP(h_key, "In playback, press REC to\nplay the clip of a photo.", "回放照片时，按 REC 键播放\n对应的实况视频。", "重播照片時，按 REC 鍵播放\n對應的實況影片。", "再生中に REC ボタンでライ\nブ動画を再生します。");
Z8UI_HELP(h_store, "The folder on the card that\nkeeps the clips.", "实况视频在存储卡上的保存目\n录。", "實況影片在記憶卡上的儲存目\n錄。", "ライブ動画を保存するカード\nのフォルダーです。");
Z8UI_HELP(h_log, "Saves a log file to the card,\nfor finding problems.", "将日志文件保存到存储卡，便\n于排查问题。", "將日誌檔案儲存到記憶卡，便\n於排查問題。", "不具合調査用のログをカード\nに保存します。");
Z8UI_HELP(h_lstat, "Clips recorded, clips played,\nand clips lost.", "已录制、已播放和丢失的实况\n视频数量。", "已錄製、已播放和遺失的實況\n影片數量。", "記録、再生、失敗したライブ\n動画の数です。");

static const Z8UiOption formats[] = {
    { EXT_LP_FMT_APPLE, LABEL4("Apple Live Photo", "Apple Live Photo", "Apple Live Photo", "Apple Live Photo") },
    { EXT_LP_FMT_ANDROID, LABEL4("Android Motion Photo", "Android Motion Photo", "Android Motion Photo", "Android Motion Photo") },
    { EXT_LP_FMT_DUAL, LABEL4("Dual output", "双格式输出", "雙格式輸出", "両形式で保存") },
};
static const Z8UiOption keys[] = {
    { 0u, LABEL4("Off", "关闭", "關閉", "OFF") },
    { 9u, LABEL4("REC", "REC", "REC", "REC") },
};
static const Z8UiOption folders[] = {
    { 0u, LABEL4("100LIVE_, main card", "主卡 100LIVE_", "主卡 100LIVE_", "主カード 100LIVE_") },
    { 2u, LABEL4("LIVE, old folder", "兼容 LIVE\\", "相容 LIVE\\", "従来 LIVE\\") },
};

static void apply(ExtSnapshot *s)         { ext_cfg_apply_live(s->live_req, s->live_mute, s->live_pb_key); }
static void apply_folder(ExtSnapshot *s)  { ext_cfg_apply_live_storage(s->live_storage); }
static void apply_format(ExtSnapshot *s)  { ext_cfg_apply_live_format(s->live_format); }
static void run_export(ExtSnapshot *s)    { (void)s; ext_cfg_request_action(Z8_NF_ACT_FLUSH_LP_LOG); }

static void show_stats(const ExtSnapshot *s, Z8UiLine *l) {
    static const char phases[][4] = { "OFF", "PRP", "WRM", "RDY", "BSY", "ERR", "CRD", "?" };
    z8ui_put_ascii(l, phases[s->live_phase < 7u ? s->live_phase : 7u]);
    z8ui_put_ascii(l, " TX "); z8ui_put_u32(l, s->live_tx);
    if (s->live_tx_err) { z8ui_put_ascii(l, " E"); z8ui_put_u32(l, s->live_tx_err); }
    z8ui_put_ascii(l, " ENC "); z8ui_put_u32(l, s->live_encoded);
    z8ui_put_ascii(l, " PB "); z8ui_put_u32(l, s->live_pb_frames);
}

static const Z8UiRow rows[] = {
    Z8UI_BACK,
    Z8UI_TOGGLE(capture, h_live, live_req, apply),
    Z8UI_LINK(format, h_lp_fmt, LIVE_FORMAT, Z8UI_FIELD(live_format), Z8UI_OPTIONS(formats)),
    Z8UI_TOGGLE(mute, h_mute, live_mute, apply),
    Z8UI_CHOICE(key, h_key, live_pb_key, apply, keys),
    Z8UI_CHOICE(folder, h_store, live_storage, apply_folder, folders),
    Z8UI_ACTION(export_log, h_log, run_export),
    Z8UI_INFO(stats, h_lstat, .value = show_stats),
};
Z8UI_DEFINE_PAGE(live, ROOT, rows);

static const Z8UiRow format_rows[] = {
    Z8UI_BACK,
    Z8UI_PICK(apple, h_lp_fmt, live_format, apply_format, EXT_LP_FMT_APPLE),
    Z8UI_PICK(android, h_lp_fmt, live_format, apply_format, EXT_LP_FMT_ANDROID),
    Z8UI_PICK(dual, h_lp_fmt, live_format, apply_format, EXT_LP_FMT_DUAL),
};
Z8UI_DEFINE_PAGE(live_format, LIVE, format_rows);
