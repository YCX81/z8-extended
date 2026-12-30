// SPDX-License-Identifier: GPL-3.0-only
// Decode only the bounded Exif IFD1 thumbnail, never the primary camera JPEG.
// Baseline, YCbCr 4:2:2 or 4:2:0, no restart markers. No globals or native codec.
#include "session.h"
#include "native.h"
#ifdef V71R7_HOST_TEST
#include "tests/legacy_nv.inc"
#endif

static uint32_t be16(const uint8_t *p) { return 256u*p[0]+p[1]; }
static uint32_t rd(const uint8_t *p,int le,unsigned n) {
    uint32_t v=0;
    for(unsigned i=0;i<n;i++) v=v*256+p[le?n-i-1:i];
    return v;
}
static const uint8_t *thumbnail(const uint8_t *p,unsigned *bytes) {
    unsigned n=*bytes;
    if(n<4 || be16(p)!=0xffd8) return 0;
    for(unsigned i=2;i+4<=n;) {
        unsigned tag=be16(p+i), len=be16(p+i+2);
        if(len<2 || len>n-i-2 || tag==0xffda) return 0;
        const uint8_t *h=p+i+4;
        i+=len+2;
        if(tag!=0xffe1 || len<22 || be16(h)!=0x4578 || be16(h+2)!=0x6966 || be16(h+4)) continue;
        h+=6; len-=8;
        int le=be16(h)==0x4949;
        if((!le && be16(h)!=0x4d4d) || rd(h+2,le,2)!=42) return 0;
        unsigned off=rd(h+4,le,4), pos=0, size=0;
        for(int pass=0;pass<2;pass++) {
            if(off<8 || off>len-6) return 0;
            unsigned count=rd(h+off,le,2);
            if(count>(len-off-6)/12) return 0;
            const uint8_t *q=h+off+2;
            if(!pass) { off=rd(q+count*12,le,4); continue; }
            for(unsigned t=0;t<count;t++,q+=12) {
                unsigned id=rd(q,le,2);
                if(rd(q+2,le,2)!=4 || rd(q+4,le,4)!=1) continue;
                if(id==513) pos=rd(q+8,le,4);
                if(id==514) size=rd(q+8,le,4);
            }
        }
        if(!pos || pos>len || size<4 || size>len-pos) return 0;
        *bytes=size;
        return h+pos;
    }
    return 0;
}

typedef struct {
    const uint8_t *huff[4],*quant[2],*p,*end;
    unsigned acc,left;
    int pred[3];
    uint8_t plane[3][256];
} Decoder;

static int bits(Decoder *j,unsigned n) {
    while(j->left<n) {
        if(j->p==j->end) return -1;
        unsigned v=*j->p++;
        if(v==255 && (j->p==j->end || *j->p++)) return -1;
        j->acc=j->acc*256+v;
        j->left+=8;
    }
    j->left-=n;
    return (int)((j->acc>>j->left)&((1u<<n)-1));
}
static int symbol(Decoder *j,const uint8_t *h) {
    unsigned pos=0,code=0;
    for(unsigned i=0;i<16;i++) {
        int b=bits(j,1);
        if(b<0) return -1;
        code=2*code+(unsigned)b;
        if(code<h[i]) return h[16+pos+code];
        code-=h[i]; pos+=h[i];
    }
    return -1;
}
static uint8_t clip8(int v) { return v<0?0:v>255?255:v; }
static int block(Decoder *j,unsigned c,unsigned dx,unsigned dy) {
    static const uint8_t zz[64]={
        0,1,8,16,9,2,3,10,17,24,32,25,18,11,4,5,
        12,19,26,33,40,48,41,34,27,20,13,6,7,14,21,28,
        35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,
        58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63};
    static const int16_t basis[8][8]={
        {181,251,237,213,181,142,98,50},
        {181,213,98,-50,-181,-251,-237,-142},
        {181,142,-98,-251,-181,50,237,213},
        {181,50,-237,-142,181,213,-98,-251},
        {181,-50,-237,142,181,-213,-98,251},
        {181,-142,-98,251,-181,-50,237,-213},
        {181,-213,98,50,-181,251,-237,142},
        {181,-251,237,-213,181,-142,98,-50},
    };
    int d[64]={0}, tmp[64];
    for(unsigned k=0;k<64;k++) {
        int s=symbol(j,j->huff[(c!=0)+2*(k!=0)]);
        if(s<0) return 0;
        if(k && !s) break;
        if(k && s==240) { if(k>48) return 0; k+=15; continue; }
        unsigned n=s&15;
        if((!k && s>11) || (k && (!n || n>10))) return 0;
        k+=(unsigned)s>>4;
        if(k>63) return 0;
        int v=bits(j,n);
        if(v<0) return 0;
        if(n && v<(1<<(n-1))) v-= (1<<n)-1;
        if(!k) v=(j->pred[c]+=v);
        v*=j->quant[c!=0][k];
        if(v < -4096 || v>4096) return 0;
        d[zz[k]]=v;
    }
    // Bound 4096 * 256 * 8 per first pass, divide by 256 between passes.
    for(int i=0;i<64;i++) {
        int a=0;
        for(int k=0;k<8;k++) a+=d[(i&56)+k]*basis[i&7][k];
        tmp[i]=(a+128)>>8;
    }
    for(int i=0;i<64;i++) {
        int a=0;
        for(int k=0;k<8;k++) a+=tmp[k*8+(i&7)]*basis[i>>3][k];
        j->plane[c][(dy+(i>>3))*16+dx+(i&7)]=clip8(128+((a+512)>>10));
    }
    return 1;
}

int na_thumbnail(NegPreview *out,const uint8_t *file,unsigned bytes) {
    const uint8_t *p=thumbnail(file,&bytes);
    if(!p || be16(p)!=0xffd8 || be16(p+bytes-2)!=0xffd9) return 0;
    Decoder j={0};
    unsigned w=0,h=0,sy=0;
    const uint8_t *end=p+bytes-2;
    p+=2;
    while(end-p>=4) {
        unsigned tag=be16(p),len=be16(p+2);
        if(len<2 || len>(unsigned)(end-p)-2) return 0;
        const uint8_t *q=p+4;
        p+=2+len;
        if(tag==0xffc0) {
            if(len!=17 || w || q[0]!=8 || q[5]!=3 || q[6]!=1 ||
               (q[7]!=0x21 && q[7]!=0x22) || q[8] ||
               q[9]!=2 || q[12]!=3 || q[10]!=17 || q[13]!=17 || q[11]!=1 || q[14]!=1) return 0;
            w=be16(q+3); h=be16(q+1); sy=q[7]&3;
            if(w<64 || w>NEG_EDGE || h<64 || h>NEG_EDGE || (w&15) || (h&1)) return 0;
        } else if(tag==0xffdb) {
            while(q<p) {
                if(p-q<65 || *q>1) return 0;
                j.quant[*q]=q+1; q+=65;
            }
        } else if(tag==0xffc4) {
            while(q<p) {
                if(p-q<17 || (*q&0xee)) return 0;
                unsigned id=*q++;
                j.huff[(id>>4)*2+(id&1)]=q;
                int avail=1; unsigned count=0;
                for(int i=0;i<16;i++) {
                    avail=2*avail-q[i]; count+=q[i];
                    if(avail<=0) return 0;
                }
                if(!count || count>256 || (unsigned)(p-q)<16+count) return 0;
                q+=16+count;
            }
        } else if(tag==0xffda) {
            if(len!=12 || q[0]!=3 || q[1]!=1 || q[2] || q[3]!=2 || q[4]!=17 ||
               q[5]!=3 || q[6]!=17 || q[7] || q[8]!=63 || q[9]) return 0;
            j.p=p; j.end=end; break;
        } else if((tag&0xfff0)!=0xffe0 && tag!=0xfffe) return 0;
    }
    if(!j.p || !w || !j.quant[0] || !j.quant[1]) return 0;
    for(unsigned i=0;i<4;i++) if(!j.huff[i]) return 0;
    for(unsigned y=0;y<h;y+=8*sy) for(unsigned x=0;x<w;x+=16) {
        for(unsigned b=0;b<2*sy;b++) if(!block(&j,0,(b&1)*8,(b>>1)*8)) return 0;
        if(!block(&j,1,0,0)||!block(&j,2,0,0)) return 0;
        for(unsigned v=0;v<8*sy && y+v<h;v++) for(unsigned u=0;u<16;u++) {
            int yy=j.plane[0][16*v+u], ci=16*(v/sy)+u/2;
            int cb=j.plane[1][ci]-128,cr=j.plane[2][ci]-128;
            uint8_t *r=out->rgb+3*((y+v)*w+x+u);
            r[0]=clip8(yy+((359*cr+128)>>8));
            r[1]=clip8(yy-((88*cb+183*cr+128)>>8));
            r[2]=clip8(yy+((454*cb+128)>>8));
        }
    }
    if(j.p!=end) return 0;
    // Nikon thumbnails often place the 3:2 image inside a 4:3 canvas.
    unsigned pad=0;
    while(2*pad+64<h) {
        unsigned x=0;
        for(;x<w*3;x++) if(out->rgb[pad*w*3+x]>12 || out->rgb[(h-pad-1)*w*3+x]>12) break;
        if(x<w*3) break;
        pad++;
    }
    out->width=w; out->height=h-2*pad;
    if(pad) for(unsigned i=0;i<3*w*out->height;i++) out->rgb[i]=out->rgb[i+3*w*pad];
    return 1;
}
