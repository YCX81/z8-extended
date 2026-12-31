/* SPDX-License-Identifier: GPL-3.0-only */

#include "z8_bird_af.h"
#include "z8_features.h"

#define W(s) ((const uint16_t *)u##s)
#define LABEL4(en, sc, tc, ja) { W(en), W(sc), W(tc), W(ja) }

enum { ROW_PAGE, ROW_FLIGHT, ROW_VR_PERCHED, ROW_VR_FLIGHT, ROW_DYNAMIC, ROW_LIMITER };
enum { ALWAYS, NEVER = Z8_BIRD_SPEEDS + 1, STEPS };

static const Z8Text titles[Z8_BIRD_ROWS] = {
    [ROW_PAGE] = LABEL4("Bird AF settings >", "鸟类对焦设置 >", "鳥類對焦設定 >", "鳥 AF の設定 >"),
    [ROW_FLIGHT] = LABEL4("Flight from", "飞版对焦挡位", "飛版對焦檔位", "飛行モードにする速度"),
    [ROW_VR_PERCHED] = LABEL4("VR while perched", "静版减震", "靜版減震", "静止時の手ブレ補正"),
    [ROW_VR_FLIGHT] = LABEL4("VR in flight", "飞版减震", "飛版減震", "飛行時の手ブレ補正"),
    [ROW_DYNAMIC] = LABEL4("Birds in Dynamic S/M/L", "解锁多点SML识别", "解鎖多點SML識別", "ダイナミック S/M/L で鳥認識"),
    [ROW_LIMITER] = LABEL4("FTZ focus limiter", "解锁FTZ限位器", "解鎖FTZ限位器", "FTZ フォーカスリミッター"),
};

static const Z8Text helps[Z8_BIRD_ROWS] = {
    [ROW_PAGE] = LABEL4("When a bird counts as in\nflight, vibration reduction\nfor each case, Dynamic-area\nAF and the FTZ focus limiter.", "飞版的快门挡位、飞版和静\n版各自的减震、多点识别与\nFTZ 限位器。", "飛版的快門檔位、飛版和靜\n版各自的減震、多點識別與\nFTZ 限位器。", "飛行とみなす速度、飛行時と\n静止時の手ブレ補正、ダイナ\nミックエリア AF、FTZ の\nフォーカスリミッター。"),
    [ROW_FLIGHT] = LABEL4("From this shutter speed on a\nbird is followed in flight,\nslower as one that sits.", "快门等于或快于所选值时，\n按飞行的鸟对焦；更慢时按\n静止的鸟对焦。", "快門等於或快於所選值時，\n按飛行的鳥對焦；更慢時按\n靜止的鳥對焦。", "この速度以上では飛ぶ鳥とし\nて、遅いときは止まった鳥と\nして AF を行います。"),
    [ROW_VR_PERCHED] = LABEL4("VR while a bird sits still.\nA VR switch on the lens rules.", "鸟静止时使用的减震模式。\n镜头有减震开关时以镜头为\n准。", "鳥靜止時使用的減震模式。\n鏡頭有減震開關時以鏡頭為\n準。", "止まった鳥での手ブレ補正で\nす。\nレンズの VR スイッチが優先\nです。"),
    [ROW_VR_FLIGHT] = LABEL4("VR while a bird flies.\nA VR switch on the lens rules.", "鸟飞行时使用的减震模式。\n镜头有减震开关时以镜头为\n准。", "鳥飛行時使用的減震模式。\n鏡頭有減震開關時以鏡頭為\n準。", "飛ぶ鳥での手ブレ補正です。\nレンズの VR スイッチが優先\nです。"),
    [ROW_DYNAMIC] = LABEL4("This firmware finds the bird\nin Dynamic-area AF, with the\nframe in its true size.\nOff: stock Nikon AF.", "动态区域 AF（S、M、L）由\n本固件识别鸟类并对焦，框\n按鸟的实际大小显示。\n关闭则使用原厂对焦。", "動態區域 AF（S、M、L）由\n本固件識別鳥類並對焦，框\n按鳥的實際大小顯示。\n關閉則使用原廠對焦。", "ダイナミックエリア AF でも\n鳥を認識し、枠は実際の大き\nさで表示します。\nOFF: 標準の AF を使います。"),
    [ROW_LIMITER] = LABEL4("The focus limiter of the Photo\nShooting Menu works with\nlenses on the FTZ too, while\nthe subject is Birds.", "主体为鸟类时，FTZ 镜头也\n可以使用照片拍摄菜单里的\n对焦限制器。", "主體為鳥類時，FTZ 鏡頭也\n可以使用照片拍攝選單裡的\n對焦限制器。", "被写体が鳥のとき、FTZ の\nレンズでも静止画撮影メニュ\nーのフォーカスリミッターを\n使えます。"),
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
    LABEL4("Camera setting", "相机设定", "相機設定", "カメラの設定"),
    LABEL4("VR off", "减震关闭", "減震關閉", "補正しない"),
    LABEL4("Normal", "Normal", "Normal", "ノーマル"),
    LABEL4("Sport", "Sport", "Sport", "スポーツ"),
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

const Z8Text *z8_bird_menu_value(const struct z8_bird_options *o, uint32_t row)
{
    if (row == ROW_FLIGHT)
        return &flights[flight_of(o)];
    if (row == ROW_VR_PERCHED || row == ROW_VR_FLIGHT)
        return &vrs[o->vr >> 2 * (row - ROW_VR_PERCHED) & 3];
    return &states[row == ROW_DYNAMIC ? !(o->switches & Z8_BIRD_DYNAMIC_OFF) : !!(o->switches & Z8_BIRD_LIMITER_ON)];
}

uint32_t z8_bird_menu_choices(const struct z8_bird_options *o, uint32_t row, uint32_t *current)
{
    if (row == ROW_FLIGHT) {
        *current = flight_of(o);
        return STEPS;
    }
    if (row != ROW_VR_PERCHED && row != ROW_VR_FLIGHT)
        return 0;
    *current = o->vr >> 2 * (row - ROW_VR_PERCHED) & 3u;
    return Z8_BIRD_VRS;
}

void z8_bird_menu_select(struct z8_bird_options *o, uint32_t row, uint32_t index)
{
    const uint32_t at = 2 * (row - ROW_VR_PERCHED);

    if (row == ROW_FLIGHT)
        o->flight = (uint8_t)(index == ALWAYS ? Z8_BIRD_FLIGHT_ALWAYS : index == NEVER ? Z8_BIRD_FLIGHT_NEVER : index);
    else if (row == ROW_VR_PERCHED || row == ROW_VR_FLIGHT)
        o->vr = (uint8_t)((o->vr & ~(3u << at)) | index << at);
}

void z8_bird_menu_press(struct z8_bird_options *o, uint32_t row)
{
    uint32_t current, count = z8_bird_menu_choices(o, row, &current);

    if (count)
        z8_bird_menu_select(o, row, (current + 1u) % count);
    else
        o->switches ^= row == ROW_DYNAMIC ? Z8_BIRD_DYNAMIC_OFF : Z8_BIRD_LIMITER_ON;
}
