/* SPDX-License-Identifier: GPL-3.0-only
 * Setup -> Z8 Extensions -> Film Sim / HDF. */
#include "z8_ui.h"

static const Z8UiText grain = LABEL4("Film grain", "胶片颗粒", "膠片顆粒", "グレイン効果");
static const Z8UiText strength = LABEL4("Strength", "颗粒强度", "顆粒強度", "グレイン強度");
static const Z8UiText size = LABEL4("Size", "颗粒尺寸", "顆粒尺寸", "グレインサイズ");
static const Z8UiText sharpness = LABEL4("Sharpness", "颗粒锐度", "顆粒銳度", "グレインシャープ");
static const Z8UiText hdf = LABEL4("Glow (HDF)", "柔光 (HDF)", "柔光 (HDF)", "グロー (HDF)");
static const Z8UiText hdf_style = LABEL4("Glow style", "柔光风格", "柔光風格", "グローの種類");
static const Z8UiText scope = LABEL4("Applies to", "应用范围", "套用範圍", "適用範囲");
static const Z8UiText raw = LABEL4("RAW preview", "RAW 预览应用", "RAW 預覽套用", "RAW プレビュー");
static const Z8UiText live = LABEL4("Live Photo video", "实况视频联动", "實況影片聯動", "ライブ連動");
static const Z8UiText preview = LABEL4("Live view preview", "取景实时预览", "取景即時預覽", "ライブプレビュー");
static const Z8UiText engine = LABEL4("Processor", "处理器", "處理器", "プロセッサー");
static const Z8UiText self_test = LABEL4("Processor test", "处理器自检", "處理器自檢", "プロセッサーのテスト");

Z8UI_HELP(h_grain, "Toggle Nikon Zf-style organic\nfilm grain on JPEG/HEIF\nphotos. Adjust intensity,\nsize, and edge sharpness\nbelow.", "开启或关闭 Zf 风格胶片颗\n粒效果。\n开启后可在下方微调颗粒强\n度、颗粒大小与边缘锐度。", "開啟或關閉 Zf 風格膠片顆\n粒效果。\n開啟後可在下方微調顆粒強\n度、顆粒大小與邊緣銳度。", "Zf 風フィルムグレインのオ\nン/オフを切り替えます。\n強さ、大きさ、輪郭を下で調\n整できます。");
Z8UI_HELP(h_strength, "Set film grain visibility\nfrom 0 (Off) to 6\n(Strongest). Values 2-3 give\na natural 35mm film look.", "调节颗粒明显程度（0 为关\n闭，数值越大颗粒越强）。\n日常推荐 2-3 档，接近自\n然胶片质感。", "調節顆粒明顯程度（0 為關\n閉，數值越大顆粒越強）。\n日常建議 2-3 檔，接近自\n然膠片質感。", "グレインの強さを 0（OFF）\n〜 6 で調整します。\n自然な仕上がりには 2〜3 が\n目安です。");
Z8UI_HELP(h_size, "Choose grain particle size\nfrom fine (1) to coarse (3)\nto match high-ISO film\nstocks.", "调整颗粒粗细程度（1 细腻，\n3 粗大）。\n数值越大颗粒感越重，适合\n复古高感风格。", "調整顆粒粗細程度（1 細膩，\n3 粗大）。\n數值越大顆粒感越重，適合\n復古高感風格。", "グレイン粒子の大きさを 1\n（細）〜 3（粗）から選びま\nす。");
Z8UI_HELP(h_sharp, "Switch between classic\nsoft-edged Zf grain and\ncrisper, higher-acutance\ngrain texture.", "选择颗粒边缘质感：原版柔\n和过渡，或更清晰锐利的颗\n粒轮廓。", "選擇顆粒邊緣質感：原版柔\n和過渡，或更清晰銳利的顆\n粒輪廓。", "グレインの輪郭を標準（ソフ\nト）またはシャープから選び\nます。");
Z8UI_HELP(h_hdf, "A soft glow around bright\nlights. Weak suits portraits\nand night scenes.", "让明亮光源周围柔和发光。人\n像和夜景建议用「弱」。", "讓明亮光源周圍柔和發光。人\n像和夜景建議用「弱」。", "明るい光のまわりを柔らかく\nにじませます。人物や夜景は\n「弱」がおすすめです。");
Z8UI_HELP(h_mist, "Black mist keeps shadows\ndark. White mist lifts them\nfor a dreamy look.", "黑柔保持暗部深沉，白柔提亮\n暗部，画面更梦幻。", "黑柔保持暗部深沉，白柔提亮\n暗部，畫面更夢幻。", "ブラックミストは暗部を保\nち、ホワイトミストは暗部を\n明るくします。");
Z8UI_HELP(h_scope, "One setting for all photos,\nor a separate one for each\nPicture Control.", "所有照片共用一组设置，或每\n个优化校准单独设置。", "所有照片共用一組設定，或每\n個優化校準單獨設定。", "全体で一つの設定か、ピクチ\nャーコントロールごとの設定\nかを選びます。");
Z8UI_HELP(h_raw, "Changes the preview inside\nRAW files. The RAW data\nitself stays as shot.", "只改变 RAW 文件内的预览\n图，RAW 数据保持不变。", "只改變 RAW 檔案內的預覽\n圖，RAW 資料保持不變。", "RAW 内のプレビュー画像だけ\nに適用します。RAW データは\n変わりません。");
Z8UI_HELP(h_flive, "Gives Live Photo clips the\nsame grain and glow as the\nphoto.", "让实况视频与照片有相同的颗\n粒和柔光。", "讓實況影片與照片有相同的顆\n粒和柔光。", "ライブ動画にも写真と同じ粒\n子とにじみを加えます。");
Z8UI_HELP(h_preview, "Shows grain and glow on the\nscreen before you shoot.", "拍摄前在画面上显示颗粒和柔\n光效果。", "拍攝前在畫面上顯示顆粒和柔\n光效果。", "撮影前に粒子とにじみの効果\nを画面に表示します。");
Z8UI_HELP(h_engine, "Auto is faster. Choose ARM\nonly if photos come out\nwrong.", "「自动」速度更快。照片效果\n异常时选「仅 ARM」。", "「自動」速度更快。照片效果\n異常時選「僅 ARM」。", "自動の方が高速です。写真の\n仕上がりがおかしいときは\nARM のみを選びます。");
Z8UI_HELP(h_test, "Checks the fast processor and\nshows the result.", "检查高速处理器并显示结果。", "檢查高速處理器並顯示結果。", "高速プロセッサーを検査し、\n結果を表示します。");

static const Z8UiOption grains[] = {
    { Z8_STYLE_OFF, LABEL4("Off", "关闭", "關閉", "OFF") },
    { Z8_STYLE_NIKON_ZF, LABEL4("Zf grain", "Zf 颗粒", "Zf 顆粒", "Zf グレイン") },
};
static const Z8UiOption sizes[] = {
    { 1u, LABEL4("Small", "小", "小", "小") },
    { 2u, LABEL4("Medium", "中", "中", "中") },
    { 3u, LABEL4("Large", "大", "大", "大") },
};
static const Z8UiOption sharpnesses[] = {
    { 0u, LABEL4("Zf exact", "Zf 原版", "Zf 原版", "Zf 標準") },
    { 1u, LABEL4("Sharp", "清晰", "清晰", "シャープ") },
};
static const Z8UiOption levels[] = {
    { 0u, LABEL4("Off", "关闭", "關閉", "OFF") },
    { 1u, LABEL4("Weak", "弱", "弱", "弱") },
    { 2u, LABEL4("Medium", "中", "中", "中") },
    { 3u, LABEL4("Strong", "强", "強", "強") },
};
static const Z8UiOption mists[] = {
    { Z8_HDF_STYLE_STANDARD, LABEL4("Standard", "标准", "標準", "標準") },
    { Z8_HDF_STYLE_BLACK_MIST, LABEL4("Black mist", "黑柔 (通透)", "黑柔 (通透)", "ブラックミスト") },
    { Z8_HDF_STYLE_WHITE_MIST, LABEL4("White mist", "白柔 (柔雾)", "白柔 (柔和)", "ホワイトミスト") },
};
static const Z8UiOption scopes[] = {
    { 0u, LABEL4("All photos", "全部", "全部", "全体") },
    { 1u, LABEL4("Per control", "按预设自动", "按預設自動", "ピクチャー別") },
};
static const Z8UiOption raws[] = {
    { Z8_RAW_APPLY_OFF, LABEL4("Off", "关闭", "關閉", "OFF") },
    { Z8_RAW_APPLY_HDF_ONLY, LABEL4("Glow only", "仅柔光", "僅柔光", "グローのみ") },
    { Z8_RAW_APPLY_HDF_GRAIN, LABEL4("Glow and grain", "柔光 + 颗粒", "柔光 + 顆粒", "グロー + グレイン") },
};
static const Z8UiOption engines[] = {
    { 0u, LABEL4("Auto", "自动", "自動", "オート") },
    { 1u, LABEL4("ARM only", "仅 ARM", "僅 ARM", "ARM のみ") },
};
static const Z8UiOption results[] = {
    { Z8_NF_XM6_DIAG_IDLE, LABEL4("Run", "点击运行", "按 OK 執行", "実行") },
    { Z8_NF_XM6_DIAG_RUNNING, LABEL4("Running...", "测试中...", "測試中...", "実行中...") },
    { Z8_NF_XM6_DIAG_PASS, LABEL4("PASS 4/4", "通过 4/4", "通過 4/4", "合格 4/4") },
    { Z8_NF_XM6_DIAG_FAIL, LABEL4("FAIL", "失败", "失敗", "失敗") },
};

static const Z8UiOption ends[] = {
    { 0u, LABEL4("Off", "关闭", "關閉", "OFF") },
    { Z8_ZF_INTENSITY_MAX, LABEL4("Strongest", "最强", "最強", "最強") },
};

static uint8_t with_glow(const ExtSnapshot *s) { return s->fs_cfg.hdf_level ? Z8UI_SHOW : Z8UI_GREY; }

static void apply(ExtSnapshot *s) { ext_cfg_apply_filmsim(&s->fs_cfg); }
static void run_test(ExtSnapshot *s) { (void)s; ext_cfg_request_action(Z8_NF_ACT_XM6_DIAG); }

/* Grain on means a strength above 0, and the other way round. */
static void apply_grain(ExtSnapshot *s) {
    if (s->fs_cfg.film_style == Z8_STYLE_NIKON_ZF && s->fs_cfg.zf_intensity == 0u) s->fs_cfg.zf_intensity = 3u;
    apply(s);
}
static void apply_strength(ExtSnapshot *s) {
    s->fs_cfg.film_style = s->fs_cfg.zf_intensity ? Z8_STYLE_NIKON_ZF : Z8_STYLE_OFF;
    apply(s);
}

static const Z8UiRow rows[] = {
    Z8UI_BACK,
    Z8UI_CHOICE(grain, h_grain, fs_cfg.film_style, apply_grain, grains),
    Z8UI_NUMBER(strength, h_strength, fs_cfg.zf_intensity, apply_strength, 0u, Z8_ZF_INTENSITY_MAX, .options = ends),
    Z8UI_CHOICE(size, h_size, fs_cfg.zf_size, apply, sizes),
    Z8UI_CHOICE(sharpness, h_sharp, fs_cfg.zf_blur_mode, apply, sharpnesses),
    Z8UI_CHOICE(hdf, h_hdf, fs_cfg.hdf_level, apply, levels),
    Z8UI_CHOICE(hdf_style, h_mist, fs_cfg.hdf_style, apply, mists, .state = with_glow),
    Z8UI_CHOICE(scope, h_scope, fs_cfg.apply_mode, apply, scopes),
    Z8UI_CHOICE(raw, h_raw, fs_cfg.raw_apply, apply, raws),
    Z8UI_TOGGLE(live, h_flive, fs_cfg.live_link, apply),
    Z8UI_TOGGLE(preview, h_preview, fs_cfg.wysiwyg_preview, apply),
    Z8UI_CHOICE(engine, h_engine, fs_cfg.xm6_mode, apply, engines),
    Z8UI_ACTION(self_test, h_test, run_test, Z8UI_FIELD(xm6_diag_state), Z8UI_OPTIONS(results)),
};
Z8UI_DEFINE_PAGE(filmsim, ROOT, rows);
