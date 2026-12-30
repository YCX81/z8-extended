// SPDX-License-Identifier: GPL-3.0-only
// Estimate the unexposed base from a private, ungraded preview. RGB alone
// cannot distinguish orange scenery from a transparent strip boundary.
// Search perpendicular to each edge, then test support *along* that edge.
// Positions are allowed to drift with the film. A single bright patch does
// not get to vote multiple times just because it is wide.
#include "film.h"

static unsigned delta(unsigned a, unsigned b) { return a < b ? b - a : a - b; }
static unsigned power4(const uint8_t *p) { return p[0] + 2u * p[1] + p[2]; }
static unsigned diff(const uint8_t *p, const uint8_t *q)
{
    unsigned m = 0;
    for (unsigned c = 0; c < 3; ++c) {
        unsigned d = delta(p[c], q[c]);
        if (d > m) m = d;
    }
    return m;
}

bool na_similar(const uint8_t a[3], const uint8_t b[3], unsigned limit)
{
    return diff(a,b) <= limit;
}

bool na_frame_valid(const NegPreview *im)
{
    return im && im->width >= 32 && im->height >= 32 &&
           im->width <= NEG_EDGE && im->height <= NEG_EDGE;
}

static bool blocked(const uint8_t *p)
{
    return p[0] < 56 && p[1] < 45 && p[2] < 40;
}
static bool white(const uint8_t *p)
{
    return p[0] >= 192 && p[1] >= 192 && p[2] >= 192 &&
           delta(p[0],p[2]) < 31 && delta(p[0],p[1]) < 26;
}

bool na_usable(const uint8_t p[3], int mono)
{
    int r = p[0], g = p[1], b = p[2];
    if (r > 251 || g > 251 || b > 251 || r < 72 || g < 40 || b < 13) return false;
    if (mono) return g >= 85 && g < 235 && delta(r,g) <= 28 &&
                      delta(g,b) <= 28 && delta(r,b) <= 38;
    // Tolerate a light mask, a moderately blue light source and red stocks.
    return r - b >= 16 && r + 6 >= g && g + 32 >= b &&
           (r - g >= 8 || g - b >= 13) && !(white(p) && r-b<22);
}

static const uint8_t *pixel(const NegPreview *im, unsigned side, unsigned x, unsigned d)
{
    unsigned col = side < 2 ? x : (side == 2 ? d : im->width - 1 - d);
    unsigned row = side >= 2 ? x : (side == 0 ? d : im->height - 1 - d);
    return im->rgb + 3u*(row*im->width+col);
}

static unsigned middle(unsigned a, unsigned b, unsigned c)
{
    if (a > b) { unsigned t=a; a=b; b=t; }
    return c < a ? a : c < b ? c : b;
}

// Spatial median of adjacent locations. A dusty or damaged pixel should
// not bias a red, green and blue estimate from three unrelated regions.
typedef struct {
    uint8_t rgb[3], d, has_hole, outside, dark, interior;
} Ray;
typedef struct {
    uint8_t rgb[3], support, span, anchored, holes, spread, dark;
    uint8_t confidence;
} Strip;

static Ray sample_ray(const NegPreview *im, unsigned side, unsigned x, unsigned cross, int mono)
{
    Ray ret = {0};
    unsigned best = 0, outside_scene = 0, black = 0, clipped = 0;
    // Leave enough room behind a candidate for an independent interior check.
    unsigned limit = cross / 4u;
    for (unsigned d = 0; d < limit; ++d) {
        const uint8_t *p = pixel(im,side,x,d);
        if (blocked(p)) { ++black; continue; }
        if (!mono && white(p) && !na_usable(p,0)) { ret.has_hole = 1; continue; }
        // A clipped colored strip followed by a darker image cannot provide
        // a faithful measurement of the missing channel.
        if (p[0] >= 252 || p[1] >= 252 || p[2] >= 252) { ++clipped; continue; }
        const uint8_t *l = pixel(im,side,x-1,d), *r = pixel(im,side,x+1,d);
        int smooth = diff(l,p) <= 11 || diff(p,r) <= 11;
        if (smooth && na_usable(p,mono) && !clipped) {
            uint8_t v[3];
            for (unsigned c = 0; c < 3; ++c) v[c] = middle(l[c],p[c],r[c]);
            unsigned score = power4(v);
            if (na_usable(v,mono) && score > best + 4) {
                best = score;
                ret.d = d;
                ret.outside = outside_scene <= 1;
                ret.dark = black >= 2;
                for (unsigned c = 0; c < 3; ++c) ret.rgb[c] = v[c];
            }
        }
        if (!best || power4(p)+72 < best) ++outside_scene;
    }
    if (!best) return ret;
    // Confirm a real transition toward a darker, non-holder picture.
    unsigned lower = 0;
    for (unsigned d = ret.d + 1; d <= cross / 3u; ++d) {
        const uint8_t *p = pixel(im,side,x,d);
        if (!blocked(p) && power4(p)+50 < best) ++lower;
    }
    ret.interior = lower >= 3;
    return ret;
}

static unsigned median(const uint16_t hist[256], unsigned n)
{
    unsigned half = (n+1)/2;
    for (unsigned i = 0; i < 256; ++i) {
        if (hist[i] >= half) return i;
        half -= hist[i];
    }
    return 255;
}

static Strip boundary(const NegPreview *im, unsigned side, int mono)
{
    unsigned along = side < 2 ? im->width : im->height;
    unsigned cross = side < 2 ? im->height : im->width;
    Ray rays[NEG_EDGE];
    unsigned start=along/16, end=along-start, n=end-start;
    unsigned holes=0, in_hole=0, light=0, zones=0;
    for (unsigned x = start; x < end; ++x) {
        rays[x] = sample_ray(im,side,x,cross,mono);
        if (rays[x].has_hole && !in_hole) ++holes;
        in_hole = rays[x].has_hole;
        light += in_hole;
        if (in_hole) zones |= 1u << ((x-start)*3/n);
    }
    // Sample a bounded number of hypotheses. Scoring every column against
    // every other column would over-weight flat, featureless interiors.
    unsigned picked = 0, best = 0;
    for (unsigned x = start; x < end; x += n/48 + 1) {
        const Ray *a = &rays[x];
        if (!a->rgb[0] || !a->interior) continue;
        unsigned score = 0;
        for (unsigned y = start; y < end; ++y) {
            const Ray *b = &rays[y];
            if (!b->interior || delta(a->d,b->d) > cross/9 + 4) continue;
            unsigned e = diff(a->rgb,b->rgb);
            if (e <= 17) score += 20 - e + 4 * b->outside;
        }
        if (score > best) { best=score; picked=x; }
    }
    Strip s = {0};
    if (!best || (light*10 >= n*8 && holes < 3)) return s;
    uint16_t hist[3][256] = {{0}};
    unsigned count=0, anchors=0, brackets=0, lo=along, hi=0, err=0, thin=0;
    unsigned sections=0;
    const Ray *a = &rays[picked];
    for (unsigned x=start; x<end; ++x) {
        const Ray *b=&rays[x];
        unsigned e=diff(a->rgb,b->rgb);
        if (!b->interior || e > 18 || delta(a->d,b->d) > cross/9+4) continue;
        if (x < lo) lo=x;
        hi=x;
        sections |= 1u << ((x-start)*4/n);
        anchors += b->outside;
        brackets += b->dark;
        // Count the width of the local plateau, not a gap between sprockets.
        unsigned clear = 0;
        for (unsigned j=0; j<cross/4; ++j)
            clear += diff(b->rgb,pixel(im,side,x,j)) <= 13;
        thin += clear <= 2;
        for (unsigned c=0; c<3; ++c) ++hist[c][b->rgb[c]];
        err += e;
        ++count;
    }
    if (count < 6 || count*100 < n*23 || hi-lo+1 < n/3) return s;
    // Boundary mixing darkens extremely narrow slivers. Use the upper
    // quartile there. On perforated film only compensate for a pronounced
    // secondary blue peak (light passing through the surrounding holes).
    unsigned rank = thin*4 >= count*3 && !holes ? count*3/2 : count;
    if (holes >= 3 && median(hist[2],count) >= median(hist[2],count/2) + 8)
        rank = count*3/5;
    for (unsigned c=0; c<3; ++c) s.rgb[c]=median(hist[c],rank);
    if (!na_usable(s.rgb,mono)) return (Strip){0};
    s.support = count*100/n;
    s.span = (hi-lo+1)*100/n;
    s.anchored = anchors*100/count;
    s.holes = holes >= 3 && zones == 7;
    s.dark = brackets*100/count;
    s.spread = err/count;
    if (s.spread > 9) return (Strip){0};
    if (mono && s.rgb[1] >= 224 && s.dark < 50) return (Strip){0};
    if (s.anchored >= 70 && s.span >= 85 && sections==15 && s.support >= 69 && s.spread <= 6)
        s.confidence = NA_STABLE;
    else if (s.holes && s.span >= 50 && s.support >= 28 && s.spread <= 8)
        s.confidence = NA_STABLE;
    else if (s.anchored >= 65 && s.span >= 40 && s.support >= 38 && s.spread <= 5 &&
             (s.dark >= 40 || (s.span>=75 && s.support>=58)))
        s.confidence = NA_WEAK;
    return s;
}

NaReading na_detect(const NegPreview *im, int mono)
{
    NaReading out = {0};
    if (!na_frame_valid(im)) return out;
    Strip sides[4];
    for (unsigned i = 0; i < 4; ++i) sides[i] = boundary(im,i,mono);
    unsigned best = 0;
    for (unsigned i = 0; i < 4; ++i) {
        const Strip *s = &sides[i];
        if (!s->confidence) continue;
        unsigned score = 50*s->confidence + s->support + 30*s->holes;
        if (score > best) { best=score; out.sides=1u<<i; }
    }
    if (!best) return out;
    unsigned leader = 0;
    while (!(out.sides & (1u << leader))) ++leader;
    const Strip *seed = &sides[leader];
    unsigned count = 0, sum[3]={0}, pair[3]={0}, npair=0;
    out.source = NA_EDGE;
    out.quality = seed->confidence;
    for (unsigned i = 0; i < 4; ++i) {
        const Strip *s=&sides[i];
        if (!s->confidence) continue;
        unsigned tolerance = s->holes || seed->holes ? 18 : 32;
        if (!na_similar(seed->rgb,s->rgb,tolerance)) {
            if (s->confidence == NA_STABLE) return (NaReading){0};
            continue;
        }
        if (s->holes) out.source=NA_HOLES;
        if (s->spread > out.spread) out.spread=s->spread;
        out.sides |= 1u << i;
        if (s->support > out.support) out.support=s->support;
        for (unsigned c=0; c<3; ++c) sum[c]+=s->rgb[c];
        ++count;
        // Opposite sides cancel a first-order light-table gradient.
        if ((i&1) && (out.sides & (1u << (i-1)))) {
            for (unsigned c=0; c<3; ++c) pair[c]+=s->rgb[c]+sides[i-1].rgb[c];
            npair+=2;
        }
    }
    if (count>=2 && (npair || seed->dark>=40)) out.quality=NA_STABLE;
    // A single short or noisy band against a dark object can be image
    // content, even if the entire ray is bounded by a dark patch.
    if (count==1 && !seed->holes && (seed->spread>4 || seed->support<78))
        return (NaReading){0};
    if (count==1 && !seed->holes && seed->dark < 40) {
        // A subject touching just part of one edge is ambiguous. Require
        // the same RGB near *both* extremities of an isolated bare strip.
        unsigned n = leader < 2 ? im->width : im->height;
        unsigned cross = leader < 2 ? im->height : im->width;
        for (unsigned end=0; end<2; ++end) {
            unsigned hit=0, len = (n+19)/20;
            for (unsigned j=0; j<len; ++j) {
                unsigned x=end ? n-j-1 : j;
                for (unsigned d=0; d<cross/5; ++d) {
                    if (diff(pixel(im,leader,x,d),seed->rgb) <= 12) { ++hit; break; }
                }
            }
            if (hit*2<len) return (NaReading){0};
        }
    }
    for (unsigned c=0; c<3; ++c)
        out.base[c]=npair ? (pair[c]+npair/2)/npair : (sum[c]+count/2)/count;
    return out;
}

NaReading na_center(const NegPreview *im, int mono)
{
    NaReading out = {0};
    if (!na_frame_valid(im)) return out;
    // Median estimate followed by joint RGB inlier rejection. The patch
    // must be flat and unexposed. Never infer a reference from a clipped lamp.
    uint16_t hist[3][256] = {{0}};
    const unsigned x0 = im->width/2-3, y0 = im->height/2-3;
    for (unsigned y=y0; y<y0+7; ++y)
        for (unsigned x=x0; x<x0+7; ++x)
            for (unsigned c=0; c<3; ++c) ++hist[c][im->rgb[3*(y*im->width+x)+c]];
    for (unsigned c=0; c<3; ++c) out.base[c]=median(hist[c],49);
    if (!na_usable(out.base,mono)) return (NaReading){0};
    unsigned n=0, error=0;
    for (unsigned y=y0; y<y0+7; ++y)
        for (unsigned x=x0; x<x0+7; ++x) {
            const uint8_t *p=im->rgb+3*(y*im->width+x);
            unsigned d=diff(out.base,p);
            if (d<=7 && na_usable(p,mono)) { ++n; error+=d; }
        }
    if (n<42) return (NaReading){0};
    out.source=NA_CENTER;
    out.quality=NA_STABLE;
    out.support=100*n/49;
    out.spread=error/n;
    return out;
}

// Require repeated white perforations alternating with a flat orange film
// plateau, not just orange scene content. Use G/B if the JPEG clipped red.
// Never represent the missing red measurement as an actual reading.
NaReading na_mask(const NegPreview *im,int center) {
    NaReading none={0};
    if(!na_frame_valid(im)) return none;
    unsigned w=im->width,h=im->height;
    for(unsigned side=0;side<(center?1u:4u);side++) {
        unsigned along=side<2?w:h,cross=side<2?h:w;
        unsigned start=center?along/2-3:along/10,end=along-start+center;
        for(unsigned d=center?cross/2-3:1;d<(center?cross/2-2:cross/4);d++) {
            unsigned n=0,g=0,b=0,gg=0,bb=0,holes=0,white_run=0,zones=0;
            for(unsigned x=start;x<end;x++) {
                const uint8_t *p=pixel(im,side,x,d);
                if(!center) {
                    if(white(p)) {
                        if(++white_run==2){holes++;zones|=1u<<((x-start)*3/(end-start));}
                    } else white_run=0;
                }
                for(unsigned y=0;y<(center?7u:1u);y++) {
                    p=pixel(im,side,x,d+y);
                    if(p[0]<252||p[1]<90||p[1]>230||p[2]<30||p[2]+25>p[1])continue;
                    g+=p[1]; b+=p[2]; gg+=p[1]*p[1]; bb+=p[2]*p[2]; n++;
                }
            }
            if(center ? n<42 : (holes<4||zones!=7||n*4<end-start))continue;
            if(gg*n-g*g>100*n*n||bb*n-b*b>144*n*n)continue;
            return (NaReading){.base={254,(g+n/2)/n,(b+n/2)/n},.quality=NA_STABLE,.source=NA_ESTIMATE};
        }
    }
    return none;
}

// Reject previously inverted blue/dark frames before fitting a new tone curve.
bool na_negative(const NegPreview *im) {
    unsigned count=0,total=0;
    for(unsigned y=0;y<im->height;y+=3) for(unsigned x=0;x<im->width;x+=3) {
        const uint8_t *p=im->rgb+3*(y*im->width+x);
        count+=p[0]>=76 && p[0]>p[1]+10 && p[1]+8>=p[2] && p[0]>p[2]+28;
        total++;
    }
    return count*8>=total;
}

#include "native.h"

// Keep a small grid for each candidate. Fit only the winning photo, with
// its own meter and base. Exclude the holder, perforations and outer rebate.
void na_sample_grid(const NegPreview *f, NaSamples *s) {
    for(unsigned i=0;i<256;i++) {
        unsigned x=(9+2*(i%16))*f->width/48;
        unsigned y=(9+2*(i/16))*f->height/48;
        for(unsigned c=0;c<3;c++)s->rgb[i][c]=f->rgb[3*(y*f->width+x)+c];
    }
}

// Score rendered near-neutral midtones, not the orange input or the global
// average. Ignore saturated foliage, black and paper white. A meaningful
// green residual must be distributed across the frame. One tint step changes
// 2G-R-B by ~4 values in a midtone. Never correct in the opposite direction.
static unsigned green_steps(const NaSamples *s,const JpegCube *cube) {
    unsigned bins[9]={0}, n=0, regions=0;
    for(unsigned i=0;i<256;i++) {
        const uint8_t *v=s->rgb[i];
        uint8_t rgb[3];
        jpeg_cube_rgb(cube,v[0],v[1],v[2],rgb);
        int r=rgb[0],g=rgb[1],b=rgb[2];
        if(g<36||g>215||delta(r,b)>22||delta(r,g)>24||delta(b,g)>24)continue;
        int green=2*g-r-b;
        bins[green<=0 ? 0 : green>32 ? 8 : (green+3)/4]++;
        regions|=1u<<((i>>7)*2+((i>>3)&1));
        n++;
    }
    if(n<12 || (regions&(regions-1))==0)return 0;
    unsigned target=(n+1)/2, q=0;
    while(target>bins[q])target-=bins[q++];
    return q<=1 ? 0 : q>4 ? 4 : q-1;
}

int na_adapt(Negative *p,const NaSamples *s,JpegCube *scratch) {
    if(p->mode!=NEG_COLOR || !p->meter.texture)return 1;
    p->tint=0;
    p->cast=0;
    char name[NA_PATH];
    if(!na_encode(p,name)||!na_build(name,scratch)||!jpeg_cube_finish(scratch))return 0;
    p->tint=green_steps(s,scratch);
    return 1;
}
#ifdef V71R7_HOST_TEST
unsigned na_test_steps(const NaSamples *s,const JpegCube *cube) { return green_steps(s,cube); }
#endif
