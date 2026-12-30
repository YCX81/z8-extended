// SPDX-License-Identifier: GPL-3.0-only
#include "native.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>

static NaWorkspace workspace;
static JpegCube cube;
static uint32_t rand_word=0xcfa8733dU;
static uint32_t sample(unsigned n)
{
    rand_word=rand_word*1664525u+1013904223u;
    return (rand_word>>8)%n;
}

#ifdef COMPARE_LEGACY
void legacy_measure(const uint8_t *,unsigned,unsigned,const uint8_t *,void *,unsigned);
unsigned legacy_export(const uint8_t *,const int *,const void *,unsigned,char *,unsigned);
static void compare(const Negative *p)
{
    static char text[CUBE_MAX_BYTES+1];
    static JpegCube before;
    const int opts[]={p->mode,p->roll,p->contrast,p->exposure,p->warmth,p->tint,p->saturation};
    unsigned len=legacy_export(p->base,opts,&p->meter,sizeof(p->meter),text,CUBE_MAX_BYTES);
    jpeg_cube_init(&before);
    for (unsigned off=0;off<len;) {
        char *end=strchr(text+off,'\n');
        assert(end && end-text < len && end-(text+off)<CUBE_LINE);
        *end=0;
        assert(jpeg_cube_line(&before,text+off));
        off=(unsigned)(end-text)+1;
    }
    assert(jpeg_cube_finish(&before));
    assert(before.count==cube.count && before.grid==cube.grid);
    assert(!memcmp(before.axis,cube.axis,sizeof(cube.axis)));
    assert(!memcmp(before.rgb,cube.rgb,sizeof(cube.rgb)));
}
#endif
static void grid(const Negative *p)
{
    Negative restored;
    char name[NA_PATH],again[NA_PATH];
    assert(na_encode(p,name));
    assert(na_decode(&restored,name) && na_encode(&restored,again) && !strcmp(name,again));
    assert(na_build(name,&cube) && jpeg_cube_finish(&cube));
    assert(cube.grid==33 && cube.count==NEG_NODES);
    for (unsigned c=0;c<3;c++) {
        assert(cube.rgb[NEG_NODES-1][c]==0);
        assert(cube.high[c]==(int)((p->base[c]*10000u+127u)/255u*100u));
        for (unsigned i=1;i<256;i++) assert(cube.axis[c][i]>=cube.axis[c][i-1]);
    }
    if (p->mode==NEG_MONO) for (unsigned i=0;i<NEG_NODES;i++)
        assert(cube.rgb[i][0]==cube.rgb[i][1] && cube.rgb[i][1]==cube.rgb[i][2]);
}
static void profile_test(void)
{
    char name[NA_PATH];
    Negative a=na_default(NEG_COLOR,3),b={0};
    assert(na_encode(&a,name));
    unsigned len=(unsigned)strlen(name);
    assert(len==54);
    for (unsigned i=0;i<=len;i++) {
        char saved=name[i];
        for (unsigned k=0;k<128;k++) {
            if ((char)k==saved) continue;
            name[i]=(char)k;
            assert(!na_decode(&b,name));
        }
        name[i]=saved;
        if (i!=len) {
            char *shortened=malloc(i+1);
            assert(shortened);
            memcpy(shortened,name,i);
            shortened[i]=0;
            assert(!na_decode(&b,shortened));
            free(shortened);
        }
    }
    assert(!na_decode(NULL,name) && !na_decode(&b,NULL));
    assert(!na_build("!R",&cube) && !na_build(name,NULL));
    assert(!na_encode(NULL,name) && !na_encode(&a,NULL));
    a.base[0]=255; assert(!na_encode(&a,name));
    a.base[0]=11; assert(!na_encode(&a,name));
    a.base[0]=232; a.exposure=-5; assert(!na_encode(&a,name));
    a.exposure=0; a.meter.texture=1; assert(!na_encode(&a,name));
}
static void scenes(void)
{
    unsigned metered=0;
    for (unsigned i=0;i<96;i++) {
        Negative p=na_default(i&1,i%4);
        p.contrast=i%3;
        p.exposure=(int)sample(9)-4;
        if (p.mode==NEG_COLOR) {
            p.warmth=(int)sample(9)-4;
            p.tint=(int)sample(9)-4;
            p.saturation=(int)sample(9)-4;
            p.base[0]=185+sample(68);
            p.base[1]=110+sample(90);
            p.base[2]=40+sample(106);
        }
        if (i%4>=2) {
            NegPreview *im=&workspace.frame;
            im->width=i<4 ? 192 : 48+sample(145);
            im->height=i<4 ? 192 : 48+sample(145);
            for (unsigned j=0;j<im->width*im->height;j++) {
                unsigned v=28+sample(213);
                for (unsigned c=0;c<3;c++) im->rgb[3*j+c]=p.base[c]*(v+sample(9))/255;
            }
            na_meter(im,p.base,&p.meter,&workspace.meter);
            assert(p.meter.texture>=128);
            ++metered;
#ifdef COMPARE_LEGACY
            NegMeter m={0};
            legacy_measure(im->rgb,im->width,im->height,p.base,&m,sizeof(m));
            assert(!memcmp(&m,&p.meter,offsetof(NegMeter,bands)+1));
#endif
        }
        grid(&p);
#ifdef COMPARE_LEGACY
        compare(&p);
#endif
    }
    printf("96 complete grids, %u metered, %u RGB nodes\n",metered,96u*NEG_NODES);
#ifdef COMPARE_LEGACY
    puts("legacy .cube reparse and metering match at all tested axes and nodes");
#endif
}
static void stress(void)
{
    NegPreview *im=&workspace.frame;
    Negative p=na_default(NEG_COLOR,0);
    im->width=UINT32_MAX;
    assert(!na_frame_valid(im) && !na_frame_valid(NULL));
    assert(!na_center(im,1).quality && !na_detect(im,0).quality);
    p.meter.anchor=99;
    na_meter(im,p.base,&p.meter,&workspace.meter);
    assert(!p.meter.anchor);
    im->width=im->height=192;
    memset(im->rgb,38,sizeof(im->rgb));
    na_meter(im,p.base,&p.meter,&workspace.meter);
    assert(!p.meter.texture);
    for (unsigned i=0;i<400;i++) {
        im->width=32+sample(161);
        im->height=32+sample(161);
        if (i<3) im->width=im->height=190+i;
        for (unsigned k=0;k<im->width*im->height*3;k++) im->rgb[k]=sample(256);
        p=na_default(i&1,0);
        for (unsigned c=0;c<3;c++) p.base[c]=12+sample(243);
        na_meter(im,p.base,&p.meter,&workspace.meter);
        char name[NA_PATH];
        assert(na_encode(&p,name));
        assert(!na_detect(im,p.mode==NEG_MONO).quality);
        (void)na_center(im,p.mode==NEG_MONO);
        assert(!na_mask(im,0).quality && !na_mask(im,1).quality);
        if (i<48) {
            p.shadows=(int)sample(9)-4;
            p.highlights=(int)sample(9)-4;
            p.cast=i%3;
            grid(&p);
        }
    }
    puts("profile corruption, invalid dimensions, flat fields and 400 noise frames passed");
}
extern unsigned na_test_steps(const NaSamples *,const JpegCube *);
static void adaptive_cases(void){
    static JpegCube identity;
    NaSamples s;
    jpeg_cube_init(&identity);
    identity.grid=2; identity.count=8;
    for(unsigned i=0;i<8;i++)for(unsigned c=0;c<3;c++)
        identity.rgb[i][c]=(i>>c&1)?65535:0;
    assert(jpeg_cube_finish(&identity));
    int expected[]={0,0,0,1,2,3,4,4,0};
    int bias[]={-8,0,2,4,6,8,10,24,25};
    for(unsigned j=0;j<sizeof bias/sizeof bias[0];j++){
        memset(&s,124,sizeof s);
        for(int i=0;i<256;i++)s.rgb[i][1]+=bias[j];
        unsigned got=na_test_steps(&s,&identity);
        printf("green bias %+d -> tint +%u\n",bias[j],got);
        assert((int)got==expected[j]);
    }
    for(int i=0;i<256;i++)memcpy(s.rgb[i],(uint8_t[]){24,147,44},3);
    assert(!na_test_steps(&s,&identity));
    for(int i=0;i<8;i++)memcpy(s.rgb[i],(uint8_t[]){132,146,129},3);
    assert(!na_test_steps(&s,&identity));
    for(int i=0;i<8;i++)memcpy(s.rgb[i+16],(uint8_t[]){132,146,129},3);
    assert(!na_test_steps(&s,&identity));
    for(int i=160;i<208;i++)memcpy(s.rgb[i],(uint8_t[]){125,125,125},3);
    assert(!na_test_steps(&s,&identity));
    puts("PASS: saturated foliage, sparse support, local patch, neutral majority");
}
int main(void)
{
    adaptive_cases();
    profile_test();
    scenes();
    stress();
    NegPreview *im=&workspace.frame;
    im->width=160;im->height=106;
    for(unsigned i=0;i<160*106;i++)memcpy(im->rgb+i*3,(uint8_t[]){9,55,92},3);
    assert(!na_negative(im));
    for(unsigned i=0;i<160*106;i++)memcpy(im->rgb+i*3,(uint8_t[]){255,208,142},3);
    assert(na_negative(im) && !na_mask(im,0).quality);
    assert(na_mask(im,1).source==NA_ESTIMATE);
    for(unsigned x=0;x<160;x++)if(x%14<4)memset(im->rgb+3*(160*6+x),255,3);
    NaReading r=na_mask(im,0);
    assert(r.quality==NA_STABLE&&r.base[1]==208&&r.base[2]==142);
    puts("PASS: dark blue rejection, uniform center, clipped mask with repeated perforations");
    return 0;
}
