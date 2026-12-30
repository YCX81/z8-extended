// SPDX-License-Identifier: GPL-3.0-only
// Included only by the LUT worker. Directory ownership is shared with the
// normal LUT catalog, never with a GUI thread. Paths are plain DCF 8.3.
#define RECENT __attribute__((section(".negative_recent"),noinline))
typedef struct {
    unsigned key;
    char path[32];
    NaReading reading;
    NegMeter meter;
    NaSamples samples;
} NaShot;
typedef struct NaScan {
    unsigned start,folders,folder,count,pos,limit,pick,valid,decoded,entries,rejected;
    char dirs[900][9];
    NaShot shots[NA_MAX_RECENT];
    union {
    struct {
    NegPreview frame;
    union {
        NaMeterSpace meter;
        uint8_t prefix[69632+63];
    } work;
    };
    JpegCube scratch;
    };
} NaScan;
_Static_assert(sizeof(NaScan)<304*1024,"recent JPG worker budget");

static RECENT void recent_drop(PhotoMenuCtx *ctx) {
    NaSession *s=&ctx->negative;
    if (!s->scan) return;
    (void)close_directory(ctx);
    w_heap_free(ctx,s->scan);
    s->scan=NULL;
}
static unsigned decimal_part(const char *p,unsigned n) {
    unsigned v=0;
    while(n--) {
        if(*p<'0'||*p>'9') return 0;
        v=10*v+(*p++-'0');
    }
    return v;
}
static void recent_path(NaScan *a,char drive,char *path) {
    memcpy(path,"A:\\DCIM",8);
    path[0]=drive;
    if(a->folder) {
        path[7]='\\';
        memcpy(path+8,a->dirs[a->folder-1],9);
    }
}
static RECENT void recent_entry(NaScan *a,PhotoWorkerState *w) {
    const uint8_t *e=w->entry_buffer;
    if((e[0x20e]&14) || !!(e[0x20e]&16)!=!a->folder) return;
    unsigned longname=e[14]||e[15],len=a->folder?12:8;
    char name[13];
    for(unsigned i=0;i<=len;i++) {
        unsigned c=longname ? e[14+i*2]+256u*e[15+i*2] : e[i];
        if(i==len) { if(c) return; name[i]=0; break; }
        if(i==8) { if(c!='.') return; }
        else if(c!='_' && !(c>='A'&&c<='Z') && !(c>='a'&&c<='z') && !(c>='0'&&c<='9')) return;
        name[i]=(char)c;
    }
    if(!a->folder) {
        if(decimal_part(name,3)>=100 && a->folders<900)
            memcpy(a->dirs[a->folders++],name,9);
        return;
    }
    if((name[9]|32)!='j'||(name[10]|32)!='p'||(name[11]|32)!='g') return;
    unsigned file=decimal_part(name+4,4);
    if(!file) return;
    unsigned key=decimal_part(a->dirs[a->folder-1],3)*10000+file;
    unsigned i=a->count;
    while(i && a->shots[i-1].key<key) {
        if(i<a->limit) a->shots[i]=a->shots[i-1];
        i--;
    }
    if(i>=a->limit) return;
    NaShot *p=&a->shots[i];
    p->key=key;
    recent_path(a,w->drive,p->path);
    p->path[16]='\\';
    memcpy(p->path+17,name,13);
    if(a->count<a->limit) a->count++;
}

// At most eight native directory entries or one thumbnail per slice.
static RECENT unsigned recent_dir(PhotoMenuCtx *ctx,NaScan *a) {
    PhotoWorkerState *w=&ctx->worker;
    if(!atomic_load(&w->directory_owned)) {
        char path[32];
        recent_path(a,w->drive,path);
        FxResult rc=open_path_directory(ctx,path);
        if(rc==FX_EMPTY) { a->folder++; return NA_WAIT; }
        if(rc!=FX_OK) return NA_SELECT_ERROR;
    }
    for(unsigned k=0;k<8;k++) {
        if(!io_admit(ctx,1)) return NA_CANCELLED;
        memset(w->entry_buffer,0,sizeof(w->entry_buffer));
        v71r7_heartbeat_enter(FX_Z8_HB_WORKER,FX_Z8_STAGE_WORKER_CARD_IO,0,FX_Z8_HB_DIR_NEXT);
        uint32_t rc=w_dir_next(ctx,w->directory,w->entry_buffer);
        v71r7_heartbeat_enter(FX_Z8_HB_WORKER,FX_Z8_STAGE_WORKER_STEP,0,w->job);
        (void)finish_io(ctx,rc==NATIVE_DIR_EOF?0:rc,1);
        if(rc) {
            if(!close_directory(ctx)||rc!=NATIVE_DIR_EOF) return NA_SELECT_ERROR;
            a->folder++;
            break;
        }
        if(++a->entries>120000) return NA_TIMED_OUT;
        recent_entry(a,w);
    }
    return NA_WAIT;
}

static RECENT unsigned recent_photo(PhotoMenuCtx *ctx,NaScan *a,Negative *p) {
    NaShot *shot=&a->shots[a->pos++];
    int32_t fd;
    FxResult rc=file_open_cb(ctx,shot->path,0,&fd);
    if(rc==FX_EMPTY) return NA_WAIT;
    if(rc!=FX_OK) return NA_SELECT_ERROR;
    uint8_t *buf=(uint8_t *)(((uintptr_t)a->work.prefix+63u)&~(uintptr_t)63u);
    unsigned n=0;
    while(n<69632) {
        uint32_t got=0,len=n<65536?32768:4096;
        rc=file_read_cb(ctx,fd,buf+n,len,&got);
        if(rc!=FX_OK || got>len) break;
        n+=got;
        if(got<len) break;
    }
    if(file_close_cb(ctx,fd)!=FX_OK || rc!=FX_OK) return NA_SELECT_ERROR;
    if(!na_thumbnail(&a->frame,buf,n)) return NA_WAIT;
    a->decoded++;
    unsigned kind=na_kind(ctx->negative.current);
    if(p->mode==NEG_COLOR && !na_negative(&a->frame)) {
        a->rejected++;
        return NA_WAIT;
    }
    NaReading r;
    if(kind==NA_METER) {
        r=(NaReading){.quality=NA_STABLE,.source=NA_REUSE};
        memcpy(r.base,p->base,3);
    } else {
        r=kind==NA_SPOT?na_center(&a->frame,p->mode==NEG_MONO):
                        na_detect(&a->frame,p->mode==NEG_MONO);
    }
    if(r.quality!=NA_STABLE && p->mode==NEG_COLOR)
        r=na_mask(&a->frame,kind==NA_SPOT);
    if(r.quality!=NA_STABLE) return NA_WAIT;
    if(kind!=NA_SPOT) na_meter(&a->frame,r.base,&shot->meter,&a->work.meter);
    if(kind==NA_METER && !shot->meter.texture) return NA_WAIT;
    na_sample_grid(&a->frame,&shot->samples);
    shot->reading=r;
    a->valid++;
    return NA_WAIT;
}

static RECENT unsigned recent_read(PhotoMenuCtx *ctx,NaScan *a,char *next) {
    NaSession *s=&ctx->negative;
    if(na_clock()-a->start>=NA_WINDOW_MS) return NA_TIMED_OUT;
    if(a->folder<=a->folders) return recent_dir(ctx,a);
    if(!a->count || a->pick>a->count) return NA_NO_PHOTO;
    Negative p;
    if(!na_decode(&p,ctx->worker.name)) return NA_SELECT_ERROR;
    if(a->pos<(a->pick?a->pick:a->count)) return recent_photo(ctx,a,&p);
    if(!a->decoded) return NA_BAD_PHOTO;
    if(a->rejected==a->decoded) return NA_WRONG;
    if(!a->valid) return na_kind(s->current)==NA_METER?NA_NO_METER:NA_NO_BASE;
    // Select the newest member of the strongest agreement group. Keep its
    // own meter; mixing density measurements between scenes alters contrast.
    unsigned best=0;
    NaShot *winner=NULL;
    for(unsigned i=0;i<a->count;i++) {
        NaShot *x=&a->shots[i];
        if(!x->reading.quality) continue;
        unsigned support=0;
        for(unsigned k=0;k<a->count;k++) {
            NaReading *y=&a->shots[k].reading;
            if(y->quality && na_similar(x->reading.base,y->base,8)) support++;
        }
        if(support>best) { winner=x; best=support; }
    }
    if(!winner || best*2<=a->valid) return NA_SHAKE;
    memcpy(p.base,winner->reading.base,3);
    p.source=winner->reading.source;
    if(p.source!=NA_REUSE) p.clipped=p.source==NA_ESTIMATE;
    p.stage=1;
    p.meter=winner->meter;
    if(na_kind(s->current)!=NA_SPOT && !na_adapt(&p,&winner->samples,&a->scratch))return NA_SELECT_ERROR;
    if(!na_encode(&p,next)) return NA_SELECT_ERROR;
    atomic_store(&s->result,winner->key);
    return NA_ACCEPTED;
}
#include "save.inc"
#undef RECENT
