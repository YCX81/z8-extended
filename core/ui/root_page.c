/* SPDX-License-Identifier: GPL-3.0-only
 * Setup -> Z8 Extensions: one row per module. When extensions are asleep (no card or
 * SAFE.FLAG) the module rows give way to what the user can do about it. */
#include "ext_menu_text.h"
#include "z8_faceprio_abi.h"

static const Z8UiText live = LABEL4("Live Photo", "实况照片", "實況照片", "ライブフォト");
static const Z8UiText film = LABEL4("Film grain and glow", "胶片颗粒与柔光", "膠片顆粒與柔光", "グレインとグロー");
static const Z8UiText lut = LABEL4("3D LUT", "3D LUT", "3D LUT", "3D LUT");
static const Z8UiText slots = LABEL4("Picture Control slots", "优化校准槽位", "優化校準槽位", "ピクチャーコントロール枠");
static const Z8UiText portrait = LABEL4("Portrait video", "竖屏录像", "直拍錄影", "縦動画モード");
static const Z8UiText sq = LABEL4("Slow and quick", "慢与快动作", "慢與快動作", "スロー&クイック");
static const Z8UiText face = LABEL4("Registered faces", "已注册人脸", "已註冊人臉", "登録した顔");
static const Z8UiText af = LABEL4("AF strategy", "对焦策略", "對焦策略", "AF 方式");
static const Z8UiText diag = LABEL4("Diagnostics", "诊断信息", "診斷資訊", "診断情報");
#ifdef Z8_BIRD_AF
static const Z8UiText bird = LABEL4("Bird AF", "鸟类对焦", "鳥類對焦", "鳥 AF");
#endif
static const Z8UiText status = LABEL4("Extensions", "扩展功能", "擴展功能", "拡張機能");
static const Z8UiText active = LABEL4("Active", "已启用", "已啟用", "有効");
static const Z8UiText card = LABEL4("Settings card", "设置所在存储卡", "設定所在記憶卡", "設定のカード");
static const Z8UiText reset = LABEL4("Reset extension settings", "恢复扩展默认设置", "恢復擴展預設值", "拡張設定を初期化");
static const Z8UiOption answers[] = {
    { Z8UI_RESET_NO, LABEL4("Cancel", "取消", "取消", "キャンセル") },
    { Z8UI_RESET_YES, LABEL4("Reset", "恢复默认", "恢復預設", "初期化") },
};
static const Z8UiText asleep = LABEL4("Extensions dormant (0 B)", "扩展已休眠 (0 占用)", "擴展已休眠 (0 佔用)", "全拡張は停止中 (0 B)");
static const Z8UiText make_folder = LABEL4("Create FWEXT/ on Card", "在存储卡创建 FWEXT 目录", "在記憶卡建立 FWEXT 目錄", "カードに FWEXT 作成");
static const Z8UiText delete_flag = LABEL4("Delete SAFE.FLAG & restart", "删除卡上 SAFE.FLAG 后重启", "刪除卡上 SAFE.FLAG 後重啟", "SAFE.FLAG 削除後に再起動");
static const Z8UiText sq_modes[Z8_SQ_MODE_COUNT] = {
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

Z8UI_HELP(h_live, "Records a short clip with\neach photo.", "拍照时同时记录一小段视频。", "拍照時同時記錄一小段影片。", "写真と一緒に短い動画を記録\nします。");
Z8UI_HELP(h_film, "Film grain and a soft glow\naround highlights, in photos\nand Live Photo clips.", "为照片和实况视频添加胶片颗\n粒，以及高光周围的柔光。", "為照片和實況影片加入膠片顆\n粒，以及高光周圍的柔光。", "写真とライブ動画に、フィル\nムのような粒子と光のにじみ\nを加えます。");
Z8UI_HELP(h_lut, "Applies a .cube color look.\nChoose the file in the Photo\nShooting Menu.", "应用 .cube 调色文件。文件\n在照片拍摄菜单中选择。", "套用 .cube 調色檔案。檔案\n在照片拍攝選單中選擇。", ".cube の色調を適用します。\nファイルは静止画撮影メニ\nューで選びます。");
Z8UI_HELP(h_slots, "More places for custom\nPicture Controls: 32 or 64\ninstead of 9. The extra ones\nare kept on the card.", "自定义优化校准可从 9 个增\n加到 32 或 64 个。多出的保\n存在存储卡上。", "自訂優化校準可從 9 個增加\n到 32 或 64 個。多出的儲存\n在記憶卡上。", "カスタムピクチャーコント\nロールを 9 個から 32 また\nは 64 個に増やします。増え\nた分はカードに保存します。");
Z8UI_HELP(h_vertical, "Movies shot with the camera\nheld upright play upright.", "竖持相机拍摄的视频，播放时\n也是竖屏。", "直持相機拍攝的影片，播放時\n也是直向。", "縦位置で撮った動画を、縦向\nきの動画として記録します。");
Z8UI_HELP(h_sq, "Records slow-motion and\nfast-motion movies.", "拍摄慢动作和快动作视频。", "拍攝慢動作和快動作影片。", "スローモーションとクイック\nモーションの動画を撮影しま\nす。");
Z8UI_HELP(h_face, "Focuses first on people you\nregister, up to 8. A blue\nframe marks them.", "优先对焦已注册的人物，最多\n8 人，并以蓝色框标示。", "優先對焦已註冊的人物，最多\n8 人，並以藍色框標示。", "登録した人（8 人まで）に優\n先してピントを合わせ、青い\n枠で示します。");
Z8UI_HELP(h_af, "How autofocus follows a\nsubject, and what it does\nwhen something gets in the\nway.", "设置对焦如何跟踪主体，以及\n主体被遮挡时如何处理。", "設定對焦如何追蹤主體，以及\n主體被遮擋時如何處理。", "被写体の追い方と、手前に物\nが入ったときの動作を設定し\nます。");
Z8UI_HELP(h_diag, "Firmware version, saved\nsettings and counters.", "固件版本、设置保存记录和\n运行计数。", "韌體版本、設定儲存記錄和\n運作計數。", "バージョン、設定の保存回数、\n動作回数を表示します。");
Z8UI_HELP(h_safe, "Safe Bypass is active: all\nextension hooks are dormant\nand the camera runs as stock\nfirmware.", "当前处于安全旁路模式：全\n部扩展功能均已暂停，相机\n完全按原厂固件逻辑运行。", "目前處於安全旁路模式：全\n部擴展功能均已暫停，相機\n完全按原廠韌體邏輯運作。", "セーフバイパス動作中です。\nすべての拡張機能は停止し、\n純正ファームウェアと同様に\n動作します。");
Z8UI_HELP(h_folder, "Create the FWEXT folder on\nthe active memory card so\nextension configs and AI\nmodels can load\nautomatically.", "在当前存储卡根目录创建\nFWEXT 文件夹。\n创建后即可自动加载扩展配\n置文件与 AI 模型。", "在目前記憶卡根目錄建立\nFWEXT 資料夾。\n建立後即可自動載入擴展設\n定檔與 AI 模型。", "カードに FWEXT フォルダー\nを作成します。\n作成すると拡張設定と AI モ\nデルが有効になります。");
Z8UI_HELP(h_flag, "SAFE.FLAG was detected on the\ncard, forcing safe bypass.\nDelete SAFE.FLAG on a\ncomputer and restart to\nre-enable extensions.", "检测到存储卡存在\nSAFE.FLAG，已强制进入安\n全旁路。\n请用电脑删除卡内\nSAFE.FLAG 后重启相机以恢\n复扩展。", "偵測到記憶卡存在\nSAFE.FLAG，已強制進入安\n全旁路。\n請用電腦刪除卡內\nSAFE.FLAG 後重啟相機以恢\n復擴展。", "カード上の SAFE.FLAG によ\nり安全停止中です。\nPC で SAFE.FLAG を削除して\n再起動してください。");

#ifdef Z8_BIRD_AF
Z8UI_HELP(h_bird, "Finds and follows birds while\nSubject Detection is Birds.", "主体识别选「鸟类」时，自动\n寻找并跟踪鸟。", "主體識別選「鳥類」時，自動\n尋找並跟蹤鳥。", "被写体検出が鳥のとき、鳥を\n自動で見つけて追います。");
#endif
Z8UI_HELP(h_status, "The extensions are running.", "扩展功能正在运行。", "擴展功能正在運作。", "拡張機能は動作中です。");
Z8UI_HELP(h_card, "The memory card that holds\nyour extension settings.", "保存扩展设置的存储卡。", "儲存擴展設定的記憶卡。", "拡張設定を保存しているカー\nドです。");
Z8UI_HELP(h_reset, "Sets every extension back to\nits default. Photos and\nregistered faces stay.", "将所有扩展设置恢复为默认\n值。照片和已注册人脸会保\n留。", "將所有擴展設定恢復為預設\n值。照片和已註冊人臉會保\n留。", "すべての拡張設定を初期値に\n戻します。写真と登録した顔\nは残ります。");

static uint8_t when_awake(const ExtSnapshot *s)  { return s->safe_bypass ? Z8UI_HIDE : Z8UI_SHOW; }
static uint8_t when_asleep(const ExtSnapshot *s) { return s->safe_bypass ? Z8UI_SHOW : Z8UI_HIDE; }
static uint8_t when_flag(const ExtSnapshot *s) {
    return s->safe_bypass && s->bypass_reason == Z8_NF_BYPASS_SAFE_FLAG ? Z8UI_SHOW : Z8UI_HIDE;
}
static uint8_t when_no_folder(const ExtSnapshot *s) {
    return s->safe_bypass && s->bypass_reason != Z8_NF_BYPASS_SAFE_FLAG ? Z8UI_SHOW : Z8UI_HIDE;
}

static void apply_portrait(ExtSnapshot *s) { ext_cfg_apply_portrait(s->portrait_on); }
static void apply_reset(ExtSnapshot *s) {
    if (s->reset_answer == Z8UI_RESET_YES) ext_cfg_request_action(Z8_NF_ACT_RESET_ALL);
}
static void run_make_folder(ExtSnapshot *s) { (void)s; ext_cfg_request_action(Z8_NF_ACT_INIT_DIR); }

static void show_film(const ExtSnapshot *s, Z8UiLine *l) {
    int on = (s->fs_cfg.film_style == Z8_STYLE_NIKON_ZF && s->fs_cfg.zf_intensity > 0u) || s->fs_cfg.hdf_level > 0u;
    z8ui_put(l, on ? &z8ui_on : &z8ui_off);
}
static void show_slots(const ExtSnapshot *s, Z8UiLine *l) { z8ui_put_u32(l, s->c64_limit ? s->c64_limit : 9u); }
static void show_active(const ExtSnapshot *s, Z8UiLine *l) { (void)s; z8ui_put(l, &active); }
static void show_card(const ExtSnapshot *s, Z8UiLine *l) { z8ui_put_ascii(l, s->active_drive == 2u ? "B: SD" : "A: CFexpress"); }
static void show_nothing(const ExtSnapshot *s, Z8UiLine *l) { (void)s; (void)l; }
static void show_sq(const ExtSnapshot *s, Z8UiLine *l) {
    uint32_t mode = s->sq_mode < Z8_SQ_MODE_COUNT ? s->sq_mode : 0u;
    z8ui_put(l, !s->sq_master_on ? &z8ui_off : mode ? &sq_modes[mode] : &z8ui_on);
}
static void show_face(const ExtSnapshot *s, Z8UiLine *l) {
    static const Z8UiText person = LABEL4(" person", " 人", " 人", " 人");
    static const Z8UiText people = LABEL4(" people", " 人", " 人", " 人");
    if (!s->fp_person_count) {
        z8ui_put(l, &z8ui_none);
        return;
    }
    z8ui_put_u32(l, s->fp_person_count);
    z8ui_put(l, s->fp_person_count == 1u ? &person : &people);
}
static void show_af(const ExtSnapshot *s, Z8UiLine *l) {
    z8ui_put(l, s->af_master_on ? &k_af_strategy[s->af_b1_feat_mask >> Z8_AF_STRATEGY_SHIFT] : &z8ui_off);
}

#ifdef Z8_UI_PLUGIN_MANAGER
static const Z8UiText plugins = LABEL4("UI Plugins", "UI 插件管理", "UI 插件管理", "UI プラグイン");
Z8UI_HELP(h_plugins, "Choose UI plugins for the\nmonitor and viewfinder.\nSave to keep your changes.", "分别设置背屏和取景器的\n插件。选择保存配置，重启\n后继续使用。", "分別設定螢幕和觀景窗的\n插件。儲存設定後，重新\n啟動時繼續使用。", "モニターとファインダーの\n表示を個別に設定します。\n設定を保存してください。");
#endif

/* The stock list shows the rows in this order, the LVGL menu by section. */
static const Z8UiRow rows[] = {
    Z8UI_LINK(film, h_film, FILMSIM, .value = show_film, .state = when_awake, .section = 1),
    Z8UI_LINK(lut, h_lut, LUT, Z8UI_FIELD(lut_state.master_on), .state = when_awake, .section = 1),
    Z8UI_LINK(slots, h_slots, C64, .value = show_slots, .state = when_awake, .section = 1),
    Z8UI_LINK(af, h_af, AF_OPT, .value = show_af, .state = when_awake, .section = 2),
#ifdef Z8_BIRD_AF
    Z8UI_LINK(bird, h_bird, BIRD, Z8UI_FIELD(af_bird_on), .state = when_awake, .section = 2, .lvgl_only = 1),
#endif
    Z8UI_LINK(face, h_face, FACEPRIO, .value = show_face, .state = when_awake, .section = 2),
    Z8UI_LINK(live, h_live, LIVE, Z8UI_FIELD(live_req), .state = when_awake, .section = 3),
    Z8UI_TOGGLE(portrait, h_vertical, portrait_on, apply_portrait, .state = when_awake, .section = 4),
    Z8UI_LINK(sq, h_sq, SQ, .value = show_sq, .state = when_awake, .section = 4),
#ifdef Z8_UI_PLUGIN_MANAGER
    Z8UI_LINK(plugins, h_plugins, PLUGINS, .state = when_awake, .section = 5),
#endif
    Z8UI_INFO(status, h_status, .value = show_active, .state = when_awake, .section = 5, .lvgl_only = 1),
    Z8UI_INFO(card, h_card, .value = show_card, .state = when_awake, .section = 5, .lvgl_only = 1),
    Z8UI_INFO(asleep, h_safe, .state = when_asleep, .section = 5),
    Z8UI_INFO(delete_flag, h_flag, .state = when_flag, .section = 5),
    Z8UI_ACTION(make_folder, h_folder, run_make_folder, .state = when_no_folder, .section = 5),
    Z8UI_LINK(diag, h_diag, DIAG, .section = 5),
    Z8UI_CHOICE(reset, h_reset, reset_answer, apply_reset, answers, .value = show_nothing, .state = when_awake,
                .section = 5, .lvgl_only = 1),
    { .kind = Z8UI_KIND_BACK, .label = &z8ui_back },
};
Z8UI_DEFINE_PAGE(root, ROOT, rows);
