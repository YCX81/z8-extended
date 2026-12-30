// SPDX-License-Identifier: GPL-3.0-only
// Export to a fresh FWEXT slot, never open a user's LUT for writing.
#define SAVE __attribute__((section(".negative_recent.save"),noinline))
static SAVE int vacant(PhotoMenuCtx *ctx,char *path) {
    int32_t fd;
    FxResult rc=file_open_cb(ctx,path,0,&fd);
    if(rc==FX_EMPTY)return 1;
    if(rc!=FX_OK||file_close_cb(ctx,fd)!=FX_OK)return -1;
    return 0;
}
static SAVE void decimal6(char *p,unsigned n) {
    p[0]='0'+n/1000000; p[1]='.';
    for(int i=7;i>=2;i--){p[i]='0'+n%10;n/=10;}
}
static SAVE unsigned save_cube(PhotoMenuCtx *ctx,JpegCube *cube,char *buf) {
    NaSession *s=&ctx->negative;
    PhotoWorkerState *w=&ctx->worker;
    Negative p;
    if(!na_decode(&p,w->name)||!p.source||!na_build(w->name,cube)||
       !jpeg_cube_finish(cube))return NA_NO_BASE;
    char path[]="A:\\FWEXT\\NEG00.cube",temp[]="A:\\FWEXT\\NEG00.TMP";
    path[0]=temp[0]=w->drive;
    unsigned i;
    for(i=1;i<=99;i++) {
        path[12]=temp[12]='0'+i/10;
        path[13]=temp[13]='0'+i%10;
        int a=vacant(ctx,path),b=vacant(ctx,temp);
        if(a<0||b<0)return NA_WRITE_ERROR;
        if(a && b)break;
    }
    int32_t fd;
    if(i>99)return NA_FULL;
    if(file_open_cb(ctx,temp,0x101u,&fd)!=FX_OK)return NA_WRITE_ERROR;
    static const char header[] __attribute__((section(".negative_recent.header")))=
        "LUT_3D_SIZE 33\nDOMAIN_MIN 0 0 0\nDOMAIN_MAX ";
    memcpy(buf,header,sizeof header-1);
    unsigned off=sizeof header-1, row=0;
    for(unsigned c=0;c<3;c++) {
        decimal6(buf+off,cube->high[c]);
        buf[off+8]=c==2?'\n':' ';off+=9;
    }
    int ok=1;
    while(row<NEG_NODES && ok) {
        unsigned stop=row+1024;
        for(;row<stop && row<NEG_NODES;row++)for(unsigned c=0;c<3;c++) {
            decimal6(buf+off,((uint64_t)cube->rgb[row][c]*1000000+32767)/65535);
            buf[off+8]=c==2?'\n':' ';off+=9;
        }
        if(!work_current(ctx)||s->current!=atomic_load(&s->request)||
           v71r7_standby_quiesced()||!io_admit(ctx,1)) {ok=0;break;}
        uint32_t done=0;
        v71r7_heartbeat_enter(FX_Z8_HB_WORKER,FX_Z8_STAGE_WORKER_CARD_IO,0,FX_Z8_HB_CARD_WRITE);
        uint32_t rc=w_card_write(ctx,fd,buf,off,&done);
        v71r7_heartbeat_enter(FX_Z8_HB_WORKER,FX_Z8_STAGE_WORKER_STEP,0,w->job);
        ok=finish_io(ctx,rc,0)==FX_OK && done==off;
        off=0;
    }
    if(file_close_cb(ctx,fd)!=FX_OK)return NA_WRITE_ERROR;
    if(!work_current(ctx)||w->media_fault)return NA_WRITE_ERROR;
    if(!ok||vacant(ctx,path)!=1||!na_complete(s,NA_ACCEPTED)||
       file_rename_cb(ctx,temp,path)!=FX_OK) {
        if(work_current(ctx)&&!w->media_fault)(void)file_remove_cb(ctx,temp);
        return NA_WRITE_ERROR;
    }
    atomic_store(&s->result,i);
    return NA_SAVED;
}
#undef SAVE
