// SPDX-License-Identifier: GPL-3.0-only
// Optional host comparison. Build this TU with the original Negative Auto
// headers and sources only. Images and profiles are exchanged by value.
#include "negative.h"
#include <string.h>
#include <assert.h>
void legacy_measure(const uint8_t *rgb, unsigned w, unsigned h, const uint8_t *base,
                    void *result, unsigned length)
{
    NegPreview image = {.width=w,.height=h};
    assert(w>0 && h>0 && w<=192 && h<=192);
    memcpy(image.rgb,rgb,3*w*h);
    NegMeter m = {0};
    neg_meter(&image,base,&m);
    assert(sizeof(m)==length);
    memcpy(result,&m,length);
}
unsigned legacy_export(const uint8_t *base, const int *settings,
                       const void *meter, unsigned length, char *text, unsigned cap)
{
    NegProfile p=neg_default(settings[0],settings[1]);
    p.contrast=settings[2];
    p.exposure=settings[3];
    p.warmth=settings[4];
    p.tint=settings[5];
    p.saturation=settings[6];
    memcpy(p.base,base,3);
    assert(sizeof(p.meter)==length);
    memcpy(&p.meter,meter,length);
    NegCube c={0};
    assert(neg_cube_begin(&c,&p));
    unsigned size=neg_cube_emit(&c,text,cap);
    assert(c.next==NEG_NODES+1 && size<cap);
    text[size]=0;
    return size;
}
