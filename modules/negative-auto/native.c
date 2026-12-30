// SPDX-License-Identifier: GPL-3.0-only
// A small, value-only profile goes through the normal ticket/epoch mechanism.
// No pointer crosses tasks. '!' is outside both card path grammars, and the
// journal never receives this selector. No persistent ABI or endianness.
#include "native.h"

Negative na_default(unsigned mode, unsigned roll)
{
    Negative p = {.mode = mode, .roll = roll, .contrast = NEG_STANDARD,
                  .base = {232,182,126}, .cast = 1};
    if (mode == NEG_MONO) p.base[0] = p.base[1] = p.base[2] = 234;
    return p;
}

static int valid(const Negative *p)
{
    if (p->mode > NEG_COLOR || p->roll >= NEG_ROLLS || p->contrast > NEG_HARD ||
        p->cast > 2 || p->source > NA_ESTIMATE || p->stage>2 || p->clipped>1) return 0;
    int t[] = {p->exposure, p->warmth, p->tint, p->saturation, p->shadows, p->highlights};
    for (unsigned i = 0; i < 6; ++i)
        if (t[i] < -4 || t[i] > 4) return 0;
    if (p->mode == NEG_MONO && (p->warmth || p->tint || p->saturation)) return 0;
    const NegMeter *m = &p->meter;
    if (m->texture && (m->texture < 128 || m->texture > 3*METER_ONE)) return 0;
    if (m->confidence > METER_ONE || m->anchor > METER_ONE ||
        m->shadow > METER_ONE || m->highlight >= 2*METER_ONE ||
        (m->bands && m->bands != 6 && m->bands != 7)) return 0;
    if (!m->texture && (m->anchor || m->shadow || m->highlight || m->bands || m->confidence))
        return 0;
    for (unsigned i = 0; i < 3; ++i) {
        if (p->base[i] < 12 || p->base[i] > 254) return 0;
        if (m->texture ? (m->span[i] < 448 || m->span[i] >= 3*METER_ONE) : m->span[i] != 0)
            return 0;
        for (unsigned c = 0; c < 3; ++c) {
            int x = m->neutral[i][c];
            if (x < -METER_ONE || x >= 2*METER_ONE || (!(m->bands & (1u<<i)) && x))
                return 0;
        }
    }
    return 1;
}

// Keep all density and neutral measurements lossless. 298 bits in 50
// printable symbols. This also avoids a sequence of unaligned halfword reads.
enum { DIGITS = 50 };
_Static_assert(3 + DIGITS + 2 <= NA_PATH, "selector too long");
typedef struct { unsigned pos; uint8_t d[DIGITS]; } Codec;
static int field(Codec *a, unsigned n, int v, unsigned bias, int write)
{
    unsigned data = write ? (unsigned)(v + (int)bias) : 0;
    for (unsigned i = 0; i < n; ++i) {
        unsigned j = a->pos / 6, b = a->pos % 6;
        ++a->pos;
        if (write) a->d[j] |= (uint8_t)(((data >> i) & 1u) << b);
        else data |= ((a->d[j] >> b) & 1u) << i;
    }
    return (int)data - (int)bias;
}

static void payload(Codec *a, Negative *p, int write)
{
#define ITEM(x, bits, bias) (x) = field(a, bits, x, bias, write)
    for (unsigned i = 0; i < 3; ++i) ITEM(p->base[i], 8, 0);
    ITEM(p->mode,1,0); ITEM(p->roll,2,0); ITEM(p->contrast,2,0);
    ITEM(p->exposure,4,4); ITEM(p->warmth,4,4); ITEM(p->tint,4,4);
    ITEM(p->saturation,4,4); ITEM(p->shadows,4,4); ITEM(p->highlights,4,4);
    ITEM(p->cast,2,0); ITEM(p->source,3,0);
    NegMeter *m = &p->meter;
    for (unsigned i = 0; i < 3; ++i) ITEM(m->span[i],14,0);
    ITEM(m->anchor,13,0); ITEM(m->shadow,13,0); ITEM(m->highlight,13,0);
    ITEM(m->texture,14,0); ITEM(m->confidence,13,0); ITEM(m->bands,3,0);
    for (unsigned k = 0; k < 3; ++k)
        for (unsigned i = 0; i < 3; ++i) ITEM(m->neutral[k][i],14,4096);
    ITEM(p->stage,2,0); ITEM(p->clipped,1,0);
#undef ITEM
}

int na_encode(const Negative *src, char out[NA_PATH])
{
    if (!src || !out || !valid(src)) return 0;
    Negative p = *src;
    Codec a = {0};
    payload(&a, &p, 1);
    unsigned sum = 0;
    out[0] = '!'; out[1] = 'N'; out[2] = '2';
    for (unsigned i = 0; i < DIGITS; ++i) {
        sum += a.d[i];
        out[i+3] = (char)('0' + a.d[i]);
    }
    out[3+DIGITS] = (char)('0' + sum%64);
    out[4+DIGITS] = 0;
    return 1;
}

int na_decode(Negative *out, const char *s)
{
    if (!out || !s || s[0]!='!' || s[1]!='N' || s[2]!='2') return 0;
    Codec a = {0};
    unsigned sum = 0;
    for (unsigned i = 0; i < DIGITS; ++i) {
        unsigned x = (unsigned char)s[i+3] - '0';
        if (x > 63) return 0;
        sum += x;
        a.d[i] = (uint8_t)x;
    }
    if (s[3+DIGITS] != (char)('0'+sum%64) || s[4+DIGITS]) return 0;
    Negative p = {0};
    payload(&a, &p, 0);
    if ((a.d[DIGITS-1] >> (a.pos % 6)) || !valid(&p)) return 0;
    *out = p;
    return 1;
}
