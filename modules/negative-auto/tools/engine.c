// SPDX-License-Identifier: GPL-3.0-only
// Host-only export. Accept a bounded RGB8 preview from the launcher and
// print a cube only after a lossless reparse through Z8 Extended's parser.
#include "native.h"
#include "session.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static NaWorkspace work;
static NegPreview ref;
static JpegCube lut, check;
static char buf[CUBE_MAX_BYTES];
static size_t offset;

static int read_frame(NegPreview *p)
{
    uint8_t wh[2];
    if (fread(wh,1,2,stdin)!=2) return 0;
    if(!wh[0] && !wh[1]) {
        static uint8_t jpeg[69632];
        unsigned char le[3];
        if(fread(le,1,3,stdin)!=3)return 0;
        unsigned len=le[0]+256u*le[1]+65536u*le[2];
        return len<=sizeof jpeg && fread(jpeg,1,len,stdin)==len && na_thumbnail(p,jpeg,len);
    }
    p->width=wh[0]; p->height=wh[1];
    if (!na_frame_valid(p)) return 0;
    size_t n=p->width*p->height*3;
    return fread(p->rgb,1,n,stdin)==n;
}

static int put_line(const char *s)
{
    char tmp[CUBE_LINE];
    size_t bytes=strlen(s);
    if (bytes>=sizeof(tmp) || bytes+1>sizeof(buf)-offset) return 0;
    memcpy(tmp,s,bytes+1);
    if (!jpeg_cube_line(&check,tmp)) return 0;
    memcpy(buf+offset,s,bytes);
    offset+=bytes;
    buf[offset++]='\n';
    return 1;
}

static int triplet(const char *prefix, unsigned a,unsigned b,unsigned c)
{
    char row[CUBE_LINE];
    int n=snprintf(row,sizeof(row),"%s%u.%06u %u.%06u %u.%06u",prefix,
                   a/1000000,a%1000000,b/1000000,b%1000000,c/1000000,c%1000000);
    return n>0 && n<(int)sizeof(row) && put_line(row);
}

static unsigned code(uint16_t x) { return ((uint64_t)x*1000000+32767)/65535; }

static int emit(void)
{
    jpeg_cube_init(&check);
    if (!put_line("TITLE \"Negative Auto\"") || !put_line("LUT_3D_SIZE 33") ||
        !put_line("DOMAIN_MIN 0 0 0") ||
        !triplet("DOMAIN_MAX ",lut.high[0],lut.high[1],lut.high[2])) return 0;
    for (unsigned i=0;i<lut.count;i++) {
        const uint16_t *v=lut.rgb[i];
        if (!triplet("",code(v[0]),code(v[1]),code(v[2]))) return 0;
    }
    return jpeg_cube_finish(&check) && check.grid==33 && check.count==NEG_NODES &&
           !memcmp(check.axis,lut.axis,sizeof(lut.axis)) &&
           !memcmp(check.rgb,lut.rgb,sizeof(lut.rgb));
}

int main(void)
{
    uint8_t h[16];
    if (fread(h,1,sizeof(h),stdin)!=sizeof(h) || h[0]>1 || h[1]>3 || h[2]>1 ||
        h[3]>2 || h[4]>2 || h[14]>1 || h[15] || !read_frame(&work.frame) ||
        (h[1]==3 && !read_frame(&ref)) || fgetc(stdin)!=EOF || ferror(stdin)) return 2;
    for (unsigned i=5;i<=10;i++) if (h[i]>8) return 2;
    Negative p=na_default(h[0],0);
    p.contrast=h[3]; p.cast=h[4]; p.exposure=h[5]-4;
    p.warmth=h[6]-4; p.tint=h[7]-4; p.saturation=h[8]-4;
    p.shadows=h[9]-4; p.highlights=h[10]-4;
    if(p.mode==NEG_COLOR && !na_negative(&work.frame))return 6;
    if (h[1]==2) {
        memcpy(p.base,h+11,3);
        p.source=NA_MANUAL;
    } else {
        NaReading r=h[1]==0 ? na_detect(&work.frame,!p.mode) :
                              na_center(h[1]==3?&ref:&work.frame,!p.mode);
        if (r.quality!=NA_STABLE && p.mode==NEG_COLOR)
            r=na_mask(h[1]==3?&ref:&work.frame,h[1]!=0);
        if (r.quality!=NA_STABLE) return 3;
        p.clipped=r.source==NA_ESTIMATE;
        memcpy(p.base,r.base,3);
        p.source=r.source;
    }
    if (!h[2] && h[1]!=1) na_meter(&work.frame,p.base,&p.meter,&work.meter);
    if(h[14]){
        NaSamples s;
        na_sample_grid(&work.frame,&s);
        if(!na_adapt(&p,&s,&lut))return 4;
    }
    char name[NA_PATH];
    if (!na_encode(&p,name) || !na_build(name,&lut) || !jpeg_cube_finish(&lut) || !emit()) return 4;
    fprintf(stderr,"%u %u %u %u %u %d\n",p.base[0],p.base[1],p.base[2],p.source,!!p.meter.texture,p.tint);
    return fwrite(buf,1,offset,stdout)==offset && !fflush(stdout) ? 0 : 5;
}
