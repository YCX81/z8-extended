// SPDX-License-Identifier: GPL-3.0-only
// Live film acquisition. The layer callback copies a small bounded sample
// only. Color conversion, metering and detection run after its locks drop.
#include "native.h"
#include "photo_menu.h"

// Remove only symmetric, near-zero LCD/EVF bars. A normal dark sleeve,
// a single dark margin and a film holder are left for the edge detector.
static unsigned black_margin(const uint8_t *y, unsigned stride, unsigned along,
                             unsigned across, int horizontal)
{
    unsigned d;
    for (d=0; d+32<across/2; d+=2) {
        for (unsigned i=1; i<16; ++i) {
            unsigned a=along*i/16;
            unsigned first=horizontal ? d*stride+a : a*stride+d;
            unsigned last=horizontal ? (across-d-1)*stride+a : a*stride+across-d-1;
            if (y[first]>6 || y[last]>6) return d>=4 ? d : 0;
        }
    }
    return 0;
}

static int tap(NegPreview *im, const uint8_t *y, const uint8_t *uv, unsigned w, unsigned h)
{
    if (!im || !y || !uv || w < 128 || h < 128 || w > 4096 || h > 4096 ||
        ((w|h)&1u)) return 0;
    unsigned stride=w;
    unsigned left=black_margin(y,stride,h,w,0);
    unsigned top=black_margin(y,stride,w,h,1);
    w-=2*left;
    h-=2*top;
    y+=top*stride+left;
    uv+=top/2*stride+left;
    unsigned max = w > h ? w : h;
    if (max < NEG_EDGE) max = NEG_EDGE;
    unsigned cols = (w * NEG_EDGE + max/2)/max, rows = (h * NEG_EDGE + max/2)/max;
    if (cols < 32 || rows < 32 || cols > NEG_EDGE || rows > NEG_EDGE) return 0;
    im->width = cols;
    im->height = rows;
    // Sample the 2x2 luma block sharing one NV12 chroma pair. Use a
    // precomputed index to keep division out of the transfer loop.
    uint16_t col[NEG_EDGE];
    for (unsigned i=0; i<cols; ++i) col[i]=(((2*i+1)*w)/(2*cols)) & ~1u;
    uint8_t *out=im->rgb;
    for (unsigned j=0; j<rows; ++j) {
        unsigned row=(((2*j+1)*h)/(2*rows)) & ~1u;
        const uint8_t *l=y+row*stride, *c=uv+row/2*stride;
        for (unsigned i=0; i<cols; ++i) {
            unsigned k=col[i];
            *out++=(l[k]+l[k+1]+l[k+stride]+l[k+stride+1]+2)/4;
            *out++=c[k];
            *out++=c[k+1];
        }
    }
    return 1;
}

static uint8_t channel(int v) { return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v; }
static void convert(NegPreview *im)
{
    unsigned n=im->height*im->width;
    for (unsigned i=0; i<n; ++i) {
        uint8_t *p=im->rgb+3*i;
        int y=p[0];
        JpegCubeChroma k=jpeg_cube_chroma(p[1],p[2]);
        p[0]=channel(y+k.r); p[1]=channel(y+k.g); p[2]=channel(y+k.b);
    }
}

#ifdef V71R7_HOST_TEST
int na_downsample(NegPreview *out, const uint8_t *y, const uint8_t *uv, unsigned w, unsigned h)
{
    if (!tap(out,y,uv,w,h)) return 0;
    convert(out);
    return 1;
}
#endif
