// SPDX-License-Identifier: GPL-3.0-only
// Host-only. Read little-endian width, height and mono followed by RGB8.
#include "film.h"
#include <stdio.h>
static unsigned le(const uint8_t *p)
{
    return p[0] + ((unsigned)p[1]<<8) + ((unsigned)p[2]<<16) + ((unsigned)p[3]<<24);
}
int main(void)
{
    NegPreview im;
    uint8_t h[12];
    size_t n;
    while ((n = fread(h,1,sizeof(h),stdin))) {
        if (n != sizeof(h)) return 1;
        im.width=le(h); im.height=le(h+4);
        if (!na_frame_valid(&im) || le(h+8)>1) return 2;
        unsigned bytes=im.width*im.height*3;
        if (fread(im.rgb,1,bytes,stdin) != bytes) return 3;
        NaReading r=na_detect(&im,le(h+8));
        printf("%u %u %u %u\n",r.quality,r.base[0],r.base[1],r.base[2]);
    }
    return ferror(stdin);
}
