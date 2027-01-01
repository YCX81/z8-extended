/* SPDX-License-Identifier: GPL-3.0-only */

#include "bird_link.h"

enum { SIGN_MS = 1000, SCREEN_CHANGED = 0x2564, STRING = 0x3D, FONT = 1217, WIDGET = 0x40, PART = 0x50, HOLDS = 8, SHOWN = 0x28 };
enum { BIRD_SHAPE = 0x1690, BIRD_EDGE = 0x1691, BLACK = 0, WHITE = 0x38, WHITE_IN_FINDER = 0x1B, CLEARS = 0, KEEPS = 0x1000, NO_COLOUR = 0xFA };
enum { ICON = 1, WORDS = 3, FREE_ICON = 0x0B, FOCAL_LENGTH = 0x3B, OTHER_WORDS = 0x4E, THEIR_PART = 4, DRAWN = 1, NOT_FOCAL_LENGTH = 2, AWAY = 94, ON_IS_SHORTER = 8 };
enum { SIGN_OFF = 1, SIGN_ON };
static const uint8_t under_fx[2][2] = { { 0x4A, 0x2B }, { 0x51, 0x51 } };

static uintptr_t widget_of(unsigned sign, unsigned part) { return (uintptr_t)wide((uintptr_t)wide((uintptr_t)wide(SIGNS + 8u * sign) + 8) + PART * part + WIDGET); }
static int is_shown(uintptr_t widget) { return widget && byte(widget + SHOWN); }

static int taken(const uint8_t *signs)
{
    for (unsigned i = 0; i < 2; i++)
        for (unsigned k = 0; k < (unsigned)byte((uintptr_t)wide(SIGNS + 8u * signs[i]) + 1); k++)
            if (is_shown(widget_of(signs[i], k)))
                return 1;
    return 0;
}

static void draw(uintptr_t widget, uint32_t kind, uint32_t what, uint32_t back, uint32_t colour, int x, int y, int w, int h)
{
    const int16_t at[4] = { (int16_t)x, (int16_t)y, (int16_t)(x + w), (int16_t)(y + h) };

    if (!widget)
        return;
    (void)STOCK(PLACE_WIDGET, widget, (uintptr_t)at);
    (void)STOCK(BACK_OF_WIDGET, widget, back);
    (void)STOCK(BACK_OF_WORDS, widget, back, NO_COLOUR);
    (void)STOCK(FILL_WIDGET, widget, kind, what);
    (void)STOCK(COLOUR_WIDGET, widget, colour);
    (void)STOCK(SHOW_WIDGET, widget, bird_anchor()->sign != 0);
}

void bird_obey_sign(void)
{
    static const uint32_t changed = SCREEN_CHANGED;
    volatile struct bird_anchor *a = bird_anchor();
    const uint32_t turned = a->turned, now = turned && word(TAKES_PHOTOS) == 1 && bird_ms() - turned < SIGN_MS ? a->off_flag ? SIGN_OFF : SIGN_ON : 0;

    if (now == a->sign)
        return;
    if (!now)
        a->turned = 0;
    __atomic_store_n(&a->sign, now, __ATOMIC_SEQ_CST);
    (void)STOCK(SETTINGS_CHANGED, 1, (uintptr_t)&changed);
}

void z8_bird_signs(void)
{
    volatile struct bird_anchor *a = bird_anchor();
    const int finder = byte(DISPLAY_KIND) == 2;
    const uint32_t sign = a->sign, white = finder ? WHITE_IN_FINDER : WHITE;
    const int y = finder ? 66 : 104, shorter = sign == SIGN_ON ? ON_IS_SHORTER : 0, first = !a->sign_at;
    int x = finder ? 1162 : 652;
    uintptr_t words;

    if (!sign && first)
        return;
    if (first)
        a->sign_at = DRAWN | (is_shown(widget_of(FOCAL_LENGTH, 0)) ? NOT_FOCAL_LENGTH : 0);
    if (taken(under_fx[finder]))
        x -= AWAY;
    draw(widget_of(FREE_ICON, 0), ICON, BIRD_SHAPE, CLEARS, BLACK, x - 5 + shorter, y, 28 + 2 * ON_IS_SHORTER, 36);
    draw(widget_of(FREE_ICON, 1), ICON, BIRD_EDGE, sign ? KEEPS : CLEARS, white, x + 3 + shorter, y, 28, 36);
    words = a->sign_at & NOT_FOCAL_LENGTH ? widget_of(OTHER_WORDS, THEIR_PART) : widget_of(FOCAL_LENGTH, 0);
    if (words && (first || word(words + HOLDS) == STRING)) {
        (void)STOCK(FONT_OF_WIDGET, words, STOCK(HEIGHT_OF_FONT, FONT));
        (void)STOCK(SAY, (uintptr_t)(sign == SIGN_ON ? "ON" : "OFF"), STRING, FONT);
        draw(words, WORDS, STRING, CLEARS, white, x + 36 + shorter, y + 8, 28 - shorter, 20);
    }
    if (!sign)
        a->sign_at = 0;
}
