// SPDX-License-Identifier: GPL-3.0-only
#include "native.h"
#include <stdio.h>

static unsigned le(const uint8_t *p)
{
    return p[0] + ((unsigned)p[1]<<8) + ((unsigned)p[2]<<16) + ((unsigned)p[3]<<24);
}
int main(void)
{
    static uint8_t planes[1920*1280*3/2];
    static NegPreview im;
    uint8_t h[12];
    size_t n;
    while ((n = fread(h,1,sizeof(h),stdin))) {
        if (n != sizeof(h)) return 1;
        unsigned w=le(h), rows=le(h+4), mono=le(h+8);
        if (w>1920 || rows>1280 || ((w|rows)&1) || mono>1) return 2;
        unsigned bytes=w*rows*3/2;
        if (fread(planes,1,bytes,stdin) != bytes) return 3;
        if (!na_downsample(&im,planes,planes+w*rows,w,rows)) return 4;
        NaReading r=na_detect(&im,mono);
        printf("%u %u %u %u\n",r.quality,r.base[0],r.base[1],r.base[2]);
    }
    return ferror(stdin);
}
