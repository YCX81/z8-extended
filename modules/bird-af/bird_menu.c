/* SPDX-License-Identifier: GPL-3.0-only */

#include "z8_bird_af.h"
#include "z8_features.h"

#define W(s) ((const uint16_t *)u##s)
#define LABEL4(en, sc, tc, ja) { W(en), W(sc), W(tc), W(ja) }

enum { ROW_PAGE, ROW_FLIGHT, ROW_VR_PERCHED, ROW_VR_FLIGHT, ROW_SINGLE, ROW_DYNAMIC, ROW_3D, ROW_FTZ_RATE, ROW_LIMITER, ROW_FULL_RATE, ROW_BURST };
enum { ALWAYS, NEVER = Z8_BIRD_SPEEDS + 1, STEPS };

static const Z8Text titles[Z8_BIRD_ROWS] = {
    [ROW_PAGE] = LABEL4("Bird AF settings >", "鸟类对焦设置 >", "鳥類對焦設定 >", "鳥 AF の設定 >"),
    [ROW_FLIGHT] = LABEL4("Flight from", "飞版对焦挡位", "飛版對焦檔位", "飛行モードにする速度"),
    [ROW_VR_PERCHED] = LABEL4("VR while perched", "静版减震", "靜版減震", "静止時の手ブレ補正"),
    [ROW_VR_FLIGHT] = LABEL4("VR in flight", "飞版减震", "飛版減震", "飛行時の手ブレ補正"),
    [ROW_SINGLE] = LABEL4("Birds in Single-point AF", "解锁单点识别", "解鎖單點識別", "シングルポイントで鳥認識"),
    [ROW_DYNAMIC] = LABEL4("Birds in Dynamic S/M/L", "解锁多点SML识别", "解鎖多點SML識別", "ダイナミック S/M/L で鳥認識"),
    [ROW_3D] = LABEL4("Birds in 3D-tracking", "锁定3D跟踪", "鎖定3D追蹤", "3D-トラッキングで鳥追尾"),
    [ROW_FTZ_RATE] = LABEL4("FTZ AF 120 times/s", "解锁FTZ120次对焦频率", "解鎖FTZ120次對焦頻率", "FTZ AF 毎秒 120 回"),
    [ROW_LIMITER] = LABEL4("FTZ focus limiter", "解锁FTZ限位器", "解鎖FTZ限位器", "FTZ フォーカスリミッター"),
    [ROW_FULL_RATE] = LABEL4("Screen 120 times/s", "屏幕更新率每秒120次", "螢幕更新率每秒120次", "画面更新 毎秒 120 回"),
    [ROW_BURST] = LABEL4("AF 120 times/s", "对焦频率每秒120次", "對焦頻率每秒120次", "AF 毎秒 120 回"),
};

static const Z8Text helps[Z8_BIRD_ROWS] = {
    [ROW_PAGE] = LABEL4("When a bird counts as in\nflight, VR for each case, the\nAF areas with birds, the FTZ\nand 120 readings a second.", "飞版的快门挡位、飞版和静\n版各自的减震、单点、多点\n与 3D 识别、FTZ 镜头，以及\n每秒 120 次对焦。", "飛版的快門檔位、飛版和靜\n版各自的減震、單點、多點\n與 3D 識別、FTZ 鏡頭，以及\n每秒 120 次對焦。", "飛行とみなす速度、飛行時と\n静止時の手ブレ補正、鳥認識\nの AF エリア、FTZ、毎秒\n120 回の AF。"),
    [ROW_FLIGHT] = LABEL4("From this shutter speed on a\nbird is followed in flight,\nslower as one that sits.", "快门等于或快于所选值时，\n按飞行的鸟对焦；更慢时按\n静止的鸟对焦。", "快門等於或快於所選值時，\n按飛行的鳥對焦；更慢時按\n靜止的鳥對焦。", "この速度以上では飛ぶ鳥とし\nて、遅いときは止まった鳥と\nして AF を行います。"),
    [ROW_VR_PERCHED] = LABEL4("Off: as the camera is set.\nVR off: a bird that sits gets\nnone.\nA VR switch on the lens rules.", "关：用相机当前的减震设定。\n减震关闭：静版挡位不减震。\n镜头有减震开关时以镜头为\n准。", "關：用相機目前的減震設定。\n減震關閉：靜版檔位不減震。\n鏡頭有減震開關時以鏡頭為\n準。", "OFF: カメラの設定のまま。\n補正しない：止まった鳥では\n補正しません。\nレンズの VR スイッチが優先\nです。"),
    [ROW_VR_FLIGHT] = LABEL4("Off: as the camera is set.\nVR off: a bird in flight gets\nnone.\nA VR switch on the lens rules.", "关：用相机当前的减震设定。\n减震关闭：飞版挡位不减震。\n镜头有减震开关时以镜头为\n准。", "關：用相機目前的減震設定。\n減震關閉：飛版檔位不減震。\n鏡頭有減震開關時以鏡頭為\n準。", "OFF: カメラの設定のまま。\n補正しない：飛ぶ鳥では補正\nしません。\nレンズの VR スイッチが優先\nです。"),
    [ROW_SINGLE] = LABEL4("Single-point AF finds the\nbird at the point and focuses\non it. Off: as the camera does.", "单点 AF 由本固件识别鸟类\n并对焦。\n关闭：与原装相同。", "單點 AF 由本韌體識別鳥類\n並對焦。\n關閉：與原裝相同。", "シングルポイント AF で鳥を\n認識して AF を行います。\nOFF: カメラ本来の動作です。"),
    [ROW_DYNAMIC] = LABEL4("This firmware finds the bird\nin Dynamic-area AF, with the\nframe in its true size.\nOff: stock Nikon AF.", "动态区域 AF（S、M、L）由\n本固件识别鸟类并对焦，框\n按鸟的实际大小显示。\n关闭则使用原厂对焦。", "動態區域 AF（S、M、L）由\n本固件識別鳥類並對焦，框\n按鳥的實際大小顯示。\n關閉則使用原廠對焦。", "ダイナミックエリア AF でも\n鳥を認識し、枠は実際の大き\nさで表示します。\nOFF: 標準の AF を使います。"),
    [ROW_3D] = LABEL4("3D-tracking follows the bird.\nOff: as the camera does.", "3D 跟踪由本固件识别鸟类\n并跟踪。\n关闭：与原装相同。", "3D 追蹤由本韌體識別鳥類\n並追蹤。\n關閉：與原裝相同。", "3D-トラッキングで鳥を認識\nして追います。\nOFF: カメラ本来の動作です。"),
    [ROW_FTZ_RATE] = LABEL4("Lenses on the FTZ focus 120\ntimes a second.\nOff: as the camera does.", "FTZ 镜头每秒对焦 120 次。\n关闭：与原装相同。", "FTZ 鏡頭每秒對焦 120 次。\n關閉：與原裝相同。", "FTZ のレンズで毎秒 120 回\nAF を行います。\nOFF: カメラ本来の動作です。"),
    [ROW_LIMITER] = LABEL4("The focus limiter of the Photo\nShooting Menu works with\nlenses on the FTZ too, while\nthe subject is Birds.", "主体为鸟类时，FTZ 镜头也\n可以使用照片拍摄菜单里的\n对焦限制器。", "主體為鳥類時，FTZ 鏡頭也\n可以使用照片拍攝選單裡的\n對焦限制器。", "被写体が鳥のとき、FTZ の\nレンズでも静止画撮影メニュ\nーのフォーカスリミッターを\n使えます。"),
    [ROW_FULL_RATE] = LABEL4("The screen gets 120 pictures a\nsecond and AF reads each, from\n1/125 s on. Uses more battery.", "屏幕每秒更新 120 次，对焦\n也每秒 120 次。快门 1/125\n秒或更快时有效。\n可能会导致能耗加高。", "螢幕每秒更新 120 次，對焦\n也每秒 120 次。快門 1/125\n秒或更快時有效。\n可能會導致能耗加高。", "画面を毎秒 120 回更新し、\nAF も毎秒 120 回行います。\n1/125 秒以上で有効。電池の\n消耗が増えます。"),
    [ROW_BURST] = LABEL4("Bursts focus 120 times a\nsecond. Uses more battery.\nOff: as the camera does.", "连拍时每秒对焦 120 次。\n可能会导致能耗加高。\n关闭：与原装相同。", "連拍時每秒對焦 120 次。\n可能會導致能耗加高。\n關閉：與原裝相同。", "連写中に毎秒 120 回 AF を\n行います。電池の消耗が増え\nます。\nOFF: カメラ本来の動作です。"),
};

static const Z8Text keys[2 * (Z8_BIRD_KEYS - 1)] = {
    LABEL4("Bird AF on/off", "鸟类对焦开关", "鳥類對焦開關", "鳥 AF オン/オフ"),
    LABEL4("Switches Bird AF on or off.", "按一下开启或关闭鸟类对焦。", "按一下開啟或關閉鳥類對焦。", "鳥 AF のオン/オフを切り替えます。"),
    LABEL4("Bird in flight / perched", "飞版/静版切换", "飛版/靜版切換", "飛行/静止を切り替え"),
    LABEL4("Each press: always flight, never flight, by shutter speed.", "每按一次切换：始终飞版、始终静版、按快门速度。", "每按一次切換：始終飛版、始終靜版、按快門速度。", "押すたびに切替え：常に飛行、常に静止、シャッタースピードで選ぶ。"),
    LABEL4("Birds in Dynamic S/M/L", "多点SML识别开关", "多點SML識別開關", "ダイナミック S/M/L で鳥認識"),
    LABEL4("Bird detection in Dynamic-area AF on or off.", "开启或关闭动态区域 AF（S、M、L）的鸟类识别。", "開啟或關閉動態區域 AF（S、M、L）的鳥類識別。", "ダイナミックエリア AF での鳥認識をオン/オフします。"),
    LABEL4("FTZ focus limiter", "FTZ限位器开关", "FTZ限位器開關", "FTZ フォーカスリミッター"),
    LABEL4("The focus limiter for lenses on the FTZ on or off.", "开启或关闭 FTZ 镜头的对焦限制器。", "開啟或關閉 FTZ 鏡頭的對焦限制器。", "FTZ のレンズのフォーカスリミッターをオン/オフします。"),
    LABEL4("Birds in Single-point AF", "单点识别开关", "單點識別開關", "シングルポイントで鳥認識"),
    LABEL4("Bird detection in Single-point AF on or off.", "开启或关闭单点 AF 的鸟类识别。", "開啟或關閉單點 AF 的鳥類識別。", "シングルポイント AF での鳥認識をオン/オフします。"),
    LABEL4("Birds in 3D-tracking", "3D跟踪锁定开关", "3D追蹤鎖定開關", "3D-トラッキングで鳥追尾"),
    LABEL4("Bird tracking in 3D-tracking on or off.", "开启或关闭 3D 跟踪的鸟类识别。", "開啟或關閉 3D 追蹤的鳥類識別。", "3D-トラッキングでの鳥認識をオン/オフします。"),
    LABEL4("FTZ AF 120 times/s", "FTZ120次对焦频率开关", "FTZ120次對焦頻率開關", "FTZ AF 毎秒 120 回"),
    LABEL4("120 AF orders a second for lenses on the FTZ on or off.", "开启或关闭 FTZ 镜头每秒 120 次对焦。", "開啟或關閉 FTZ 鏡頭每秒 120 次對焦。", "FTZ のレンズの毎秒 120 回の AF をオン/オフします。"),
    LABEL4("Screen 120 times/s", "屏幕每秒120次开关", "螢幕每秒120次開關", "画面更新 毎秒 120 回"),
    LABEL4("120 screen updates a second on or off.", "开启或关闭屏幕每秒更新 120 次。", "開啟或關閉螢幕每秒更新 120 次。", "毎秒 120 回の画面更新をオン/オフします。"),
    LABEL4("AF 120 times/s", "对焦每秒120次开关", "對焦每秒120次開關", "AF 毎秒 120 回"),
    LABEL4("120 AF readings a second in bursts on or off.", "开启或关闭连拍时每秒 120 次对焦。", "開啟或關閉連拍時每秒 120 次對焦。", "連写中の毎秒 120 回の AF をオン/オフします。"),
    LABEL4("C120 on/off", "C120 开/关", "C120 開/關", "C120 ON/OFF"),
    LABEL4("C120, press again for the release mode before.", "按一下切换到 C120，再按一下恢复原来的释放模式。", "按一下切換到 C120，再按一下恢復原來的釋放模式。", "押すと C120、もう一度押すと元のレリーズモードに戻ります。"),
};

static const Z8Text flights[STEPS] = {
    [ALWAYS] = LABEL4("Always flight", "始终飞版", "始終飛版", "常に飛行"),
    LABEL4("1/500", "1/500", "1/500", "1/500"),
    LABEL4("1/640", "1/640", "1/640", "1/640"),
    LABEL4("1/800", "1/800", "1/800", "1/800"),
    LABEL4("1/1000", "1/1000", "1/1000", "1/1000"),
    LABEL4("1/1250", "1/1250", "1/1250", "1/1250"),
    LABEL4("1/1600", "1/1600", "1/1600", "1/1600"),
    LABEL4("1/2000", "1/2000", "1/2000", "1/2000"),
    LABEL4("1/2500", "1/2500", "1/2500", "1/2500"),
    LABEL4("1/3200", "1/3200", "1/3200", "1/3200"),
    LABEL4("1/4000", "1/4000", "1/4000", "1/4000"),
    LABEL4("1/5000", "1/5000", "1/5000", "1/5000"),
    LABEL4("1/6400", "1/6400", "1/6400", "1/6400"),
    LABEL4("1/8000", "1/8000", "1/8000", "1/8000"),
    [NEVER] = LABEL4("Never flight", "始终静版", "始終靜版", "常に静止"),
};

static const Z8Text vrs[Z8_BIRD_VRS] = {
    LABEL4("Off", "关", "關", "OFF"),
    LABEL4("VR off", "减震关闭", "減震關閉", "補正しない"),
    LABEL4("Normal", "Normal", "Normal", "ノーマル"),
    LABEL4("Sport", "Sport", "Sport", "スポーツ"),
};

#ifdef Z8_SPAF
static const Z8Text by_spaf = LABEL4("SPAF", "SPAF", "SPAF", "SPAF");
#endif
static const uint8_t switches[Z8_BIRD_ROWS] = {
    [ROW_DYNAMIC] = Z8_BIRD_DYNAMIC_OFF, [ROW_3D] = Z8_BIRD_3D_OFF, [ROW_FTZ_RATE] = Z8_BIRD_FTZ_RATE_OFF,
    [ROW_LIMITER] = Z8_BIRD_LIMITER_ON, [ROW_FULL_RATE] = Z8_BIRD_FULL_RATE_ON, [ROW_BURST] = Z8_BIRD_BURST_OFF,
#ifndef Z8_SPAF
    [ROW_SINGLE] = Z8_BIRD_SINGLE_ON,
#endif
};
static const Z8Text states[2] = { LABEL4("Off", "关闭", "關閉", "OFF"), LABEL4("On", "开启", "開啟", "ON") };

static uint32_t flight_of(const struct z8_bird_options *o)
{
    if (o->flight & (Z8_BIRD_FLIGHT_ALWAYS | Z8_BIRD_FLIGHT_NEVER))
        return o->flight & Z8_BIRD_FLIGHT_ALWAYS ? ALWAYS : NEVER;
    return o->flight && o->flight <= Z8_BIRD_SPEEDS ? o->flight : Z8_BIRD_SPEED_1250 + 1;
}

const Z8Text *z8_bird_menu_title(uint32_t row) { return &titles[row]; }
const Z8Text *z8_bird_menu_help(uint32_t row) { return &helps[row]; }
const Z8Text *z8_bird_key_text(uint32_t i) { return &keys[i]; }
int z8_bird_menu_switch(const struct z8_bird_options *o, uint32_t row) { return switches[row] ? z8_bird_switch(o, switches[row]) : Z8_BIRD_ROW_CHOICE; }

const Z8Text *z8_bird_menu_value(const struct z8_bird_options *o, uint32_t row)
{
    if (row == ROW_FLIGHT)
        return &flights[flight_of(o)];
    if (row == ROW_VR_PERCHED || row == ROW_VR_FLIGHT)
        return &vrs[o->vr >> 2 * (row - ROW_VR_PERCHED) & 3];
#ifdef Z8_SPAF
    if (row == ROW_SINGLE)
        return &by_spaf;
#endif
    return &states[z8_bird_switch(o, switches[row])];
}

void z8_bird_menu_press(struct z8_bird_options *o, uint32_t row)
{
    const uint32_t next = (flight_of(o) + 1) % STEPS, at = 2 * (row - ROW_VR_PERCHED);

    if (row == ROW_FLIGHT)
        o->flight = (uint8_t)(next == ALWAYS ? Z8_BIRD_FLIGHT_ALWAYS : next == NEVER ? Z8_BIRD_FLIGHT_NEVER : next);
    else if (row == ROW_VR_PERCHED || row == ROW_VR_FLIGHT)
        o->vr = (uint8_t)((o->vr & ~(3u << at)) | ((o->vr >> at) + 1u) % Z8_BIRD_VRS << at);
    else
        o->switches ^= switches[row];
}
