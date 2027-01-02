/* SPDX-License-Identifier: GPL-3.0-only */
#include "../../../../core/runtime/media/overlay.inc"

extern void photo_ui_sync_parent_gate(void);

__attribute__((minsize)) void *live_ui_engine_get(void) {UiState *u=ui();return u?atomic_load_explicit(&u->engine,memory_order_acquire):0;}
__attribute__((minsize)) _Atomic(void *) *live_ui_filmsim_context_slot(void) {UiState *u=ui();return u?&u->filmsim_context:0;}
/* Called only while an explicit stock codec handoff is pending. Photo REC
 * itself keeps its speaker; a normal playback-view hold must not call this. */
__attribute__((section(".live_extra"),noinline,minsize))
int live_ui_pb_audio_handoff(void) {
    FxRegistry *g=nf_reg(0);if(!g)return 1;
    uintptr_t fn=__atomic_load_n(&g->spare[0],__ATOMIC_ACQUIRE);
    if(!fn)return 1; /* playback worker has not been published */
    if((fn&3u)||fn<UINT64_C(0x40196000)||fn>=UINT64_C(0x401a0000))return 0;
    return ((int (*)(void))fn)();
}
__attribute__((minsize)) void live_ui_engine_set(void *engine) {UiState *u=ui();if(u)atomic_store_explicit(&u->engine,engine,memory_order_release);}
__attribute__((minsize)) uint32_t live_ui_save_error(void) {UiState *u=ui();return u?atomic_load(&u->save_error):1u;}
__attribute__((section(".live_extra"),noinline,minsize)) void live_ui_set_standby_pause(uint32_t pause) {UiState *u=ui();if(u)atomic_store(&u->standby_pause,pause?1u:0u);}
__attribute__((section(".live_extra"),noinline,minsize)) uint32_t live_ui_usb_attached(void) {UiState *u=ui();return u?atomic_load(&u->usb):0u;}
__attribute__((minsize)) int livephoto_is_module_loaded(void) {
    return z8_nf_mod_enabled(Z8_NF_MOD_LIVEPHOTO);
}
__attribute__((minsize)) void live_shutter_mute_set(uint32_t mute) {UiState *u=ui();if(u)atomic_store(&u->mute_live,mute?1u:0u);}
__attribute__((minsize)) uint32_t live_shutter_mute_get(void) {UiState *u=ui();return u?atomic_load(&u->mute_live):0u;}
__attribute__((section(".live_extra"),noinline,minsize)) void live_storage_target_set(uint32_t v) {UiState *u=ui();if(u)atomic_store(&u->storage_target,v<=2u?v:0u);}
__attribute__((section(".live_extra"),noinline,minsize)) uint32_t live_storage_target_get(void) {UiState *u=ui();return u?atomic_load(&u->storage_target):0u;}
/* Pure-EL1: stock shutter-sound task, at its mute check (hooks.S live_shutter_entry).
 * Mute only while Live Photo module is enabled and Live is requested in photo mode.
 * Lock-free, no IO. */
__attribute__((minsize))
uint32_t live_shutter_gate(uint32_t stock) {
    live_shutter_diag(3u,stock);
    UiState *u=ui();if(!u)return stock;
    atomic_fetch_add(&u->shutter_seen,1u);
    if(stock||!livephoto_is_module_loaded())return stock;
    int photo=*(volatile uint32_t *)(uintptr_t)UINT64_C(0xa03bd062c)==0;
    if(!photo||!atomic_load(&u->mute_live)||atomic_load(&u->shutdown)||!(live_status()&LIVE_REQUESTED))return 0u;
    atomic_fetch_add(&u->shutter_suppressed,1u);return 1u;
}
#define CS_STATE ((volatile uint32_t *)(uintptr_t)UINT64_C(0xa1171b000))   /* cardslot: magic 'CSL1', drive */
extern int live_encoder_is_parked(const live_encoder *e);

/* Cross-bank PbRuntime layout (Stage 0 pb-fix37/runtime.c asserts exact offsets). */
#define PB_RT_MAGIC         UINT32_C(0x50425549)
#define PB_RT_MIN_BYTES     9672u
#define PB_RT_OFF_KEY       8u
#define PB_RT_OFF_KEY_EPOCH 20u
#define PB_RT_OFF_GATE      32u
#define PB_RT_OFF_ERROR     44u
#define PB_RT_OFF_FRAMES    72u
#define PB_RT_OFF_CONSUMED  8224u
#define PB_RT_OFF_NB_STARTS 9368u
#define PB_RT_OFF_NB_FAIL   9404u

static __attribute__((noinline,minsize)) void lp_copy(void *dst,const void *src,size_t n) {
    uint8_t *d=(uint8_t *)dst;const uint8_t *s=(const uint8_t *)src;
    while(n--)*d++=*s++;
}
static uint16_t lp_sat16(uint32_t v) { return v>65535u?65535u:(uint16_t)v; }
static uint8_t lp_active_drive(void) {
    return (CS_STATE[0]==0x314c5343u&&CS_STATE[1]==2u)?(uint8_t)'B':(uint8_t)'A';
}
static __attribute__((noinline,minsize)) uint8_t *lp_pb_raw(FxRegistry *g) {
    if(!g)return 0;
    uintptr_t p=__atomic_load_n(&g->playback,__ATOMIC_ACQUIRE);
    if(!fx_registry_ram(p,PB_RT_MIN_BYTES))return 0;
    uint8_t *b=(uint8_t *)p;
    if(*(const uint32_t *)(const void *)(b+0u)!=PB_RT_MAGIC||
       *(const uint32_t *)(const void *)(b+4u)<PB_RT_MIN_BYTES)return 0;
    return b;
}
static __attribute__((minsize)) uint8_t lp_get_pb_key(FxRegistry *g,uint8_t *pb) {
    if(pb) {
        uint32_t k=__atomic_load_n((uint32_t *)(void *)(pb+PB_RT_OFF_KEY),__ATOMIC_ACQUIRE);
        return k==9u?9u:0u;
    }
    if(g) {
        uintptr_t latch=__atomic_load_n(&g->spare[1],__ATOMIC_ACQUIRE);
        if(latch==1u)return 0u;
        if(latch==2u)return 9u;
    }
    return 9u;
}
static __attribute__((minsize)) void lp_set_pb_key(FxRegistry *g,uint8_t key) {
    uint32_t k=key==9u?9u:0u;
    if(g)__atomic_store_n(&g->spare[1],k?2u:1u,__ATOMIC_RELEASE);
    uint8_t *pb=lp_pb_raw(g);
    if(pb) {
        __atomic_store_n((uint32_t *)(void *)(pb+PB_RT_OFF_KEY),k,__ATOMIC_RELEASE);
        __atomic_fetch_add((uint32_t *)(void *)(pb+PB_RT_OFF_KEY_EPOCH),1u,__ATOMIC_RELAXED);
        uint64_t *gp=(uint64_t *)(void *)(pb+PB_RT_OFF_GATE);
        uint64_t old=__atomic_load_n(gp,__ATOMIC_ACQUIRE),next;
        do { next=(old&~UINT64_C(1))+2u; }
        while(!__atomic_compare_exchange_n(gp,&old,next,1,__ATOMIC_SEQ_CST,__ATOMIC_RELAXED));
    }
}
static __attribute__((section(".ext_menu"),noinline,minsize)) void lp_fill_state(LivePhotoIpcState *out) {
    memset(out,0,sizeof(*out));
    out->magic=LP_IPC_MAGIC;
    out->active_drive=lp_active_drive();
    FxRegistry *g=nf_reg(0);
    uint8_t *pb=lp_pb_raw(g);
    int lp_loaded=livephoto_is_module_loaded();
    out->pb_key=lp_get_pb_key(g,pb);
    out->mute=(uint8_t)(live_shutter_mute_get()?1u:0u);
    out->storage_target=(uint8_t)live_storage_target_get();
    uint8_t w5f=0u;
    if(lp_loaded)w5f|=LP_W5_FLAG_LP_LOADED;
    UiState *u=ui();
    if(u&&atomic_load(&u->reload))w5f|=LP_W5_FLAG_RELOAD;
    if(pb) {
        w5f|=LP_W5_FLAG_PB_READY;
        out->pb_consumed_rec=*(const uint32_t *)(const void *)(pb+PB_RT_OFF_CONSUMED);
        out->pb_frames=*(const uint32_t *)(const void *)(pb+PB_RT_OFF_NB_STARTS)+
                       *(const uint32_t *)(const void *)(pb+PB_RT_OFF_FRAMES);
        uint32_t perr=*(const uint32_t *)(const void *)(pb+PB_RT_OFF_ERROR);
        out->pb_err=perr?perr:*(const uint32_t *)(const void *)(pb+PB_RT_OFF_NB_FAIL);
    }
    struct live_runtime *r=(struct live_runtime *)live_ui_engine_get();
    if(r && r->magic==LIVE_RUNTIME_MAGIC && r->size==sizeof(*r)) {
        uint32_t st=live_status();
        out->requested=(uint8_t)((st&LIVE_REQUESTED)?1u:0u);
        if(live_ui_save_error())     out->ui_phase=LP_UI_CARD_ERR;
        else if(st&LIVE_BUSY)        out->ui_phase=LP_UI_BUSY;
        else if(st&LIVE_ERROR)       out->ui_phase=LP_UI_UNAVAILABLE;
        else if(st&LIVE_READY)       out->ui_phase=LP_UI_READY;
        else if(st&LIVE_WARM)        out->ui_phase=LP_UI_SHORT_CLIP;
        else if(st&LIVE_REQUESTED)   out->ui_phase=LP_UI_PREPARING;
        else                         out->ui_phase=LP_UI_OFF;
        out->audio_phase=(uint8_t)(__atomic_load_n(&r->audio_phase,__ATOMIC_ACQUIRE)&0xffu);
        out->w5_parked=(uint8_t)(live_encoder_is_parked(&r->stream.encoder)?1u:0u);
        if(live_encoder_has_pool(&r->stream.encoder))w5f|=LP_W5_FLAG_HAS_POOL;
        if(r->w5_mirror.close_failed)w5f|=LP_W5_FLAG_CLOSE_FAILED;
        out->tx_count=r->transaction_count;
        out->tx_err=r->transaction_error;
        out->encoded=(uint32_t)r->stream.encoded;
        out->dropped=(uint32_t)(r->stream.copy_dropped+r->stream.backlog_dropped);
        out->audio_tracks=r->audio_tracks;
        out->flag_parks=lp_sat16(r->flag_parks);
        out->flag_restores=lp_sat16(r->flag_restores);
        out->log_saves=r->log_saves;
        out->log_err=r->log_err;
    } else {
        out->ui_phase=LP_UI_UNAVAILABLE;
    }
    const struct live_twin *tw=LIVE_TWIN;
    if(tw->magic==LIVE_TWIN_MAGIC) {
        out->twin_copies=lp_sat16(tw->copies);
        out->twin_err=lp_sat16(tw->errors);
    }
    out->w5_flags=w5f;
}
/* V71.7-r4 Live Photo slots.state EL1 IPC handler (ops 49..51, magic 'LPI1').
 * Dispatched from filmsim_slots_svc_dispatch; lives in .text (live_primary). */
__attribute__((minsize))
int live_ipc_service_call(uint32_t raw_op,const void *req,uint32_t req_bytes,
                          void *resp,uint32_t *resp_bytes) {
    if(!resp_bytes)return -2;
    if(raw_op==LP_OP_GET_STATE) {
        if(req_bytes!=0u||!resp||*resp_bytes<sizeof(LivePhotoIpcState))return -2;
        LivePhotoIpcState st;
        lp_fill_state(&st);
        lp_copy(resp,&st,sizeof(st));
        *resp_bytes=(uint32_t)sizeof(st);
        return 0;
    }
    if(raw_op==LP_OP_SET_CFG) {
        if(!req||req_bytes!=sizeof(LivePhotoIpcSetCfg))return -2;
        LivePhotoIpcSetCfg cfg;
        lp_copy(&cfg,req,sizeof(cfg));
        if(cfg.magic!=LP_IPC_MAGIC)return -2;
        uint8_t mask=cfg.apply_mask?cfg.apply_mask:LP_SET_MASK_ALL;
        if((mask&LP_SET_MASK_REQUESTED)&&cfg.requested>1u)return -2;
        if((mask&LP_SET_MASK_MUTE)&&cfg.mute>1u)return -2;
        if((mask&LP_SET_MASK_PB_KEY)&&cfg.pb_key!=0u&&cfg.pb_key!=9u)return -2;
        if((mask&LP_SET_MASK_STORAGE)&&cfg.storage_target>2u)return -2;
        if(!livephoto_is_module_loaded())return -1; /* FX_STATE: retry once phase==2 */
        UiState *u=ui();
        if(!u){install();u=ui();}
        if(!u||atomic_load(&u->shutdown))return -1;
        FxRegistry *g=nf_reg(0);
        if(mask&LP_SET_MASK_REQUESTED)live_requested_set((uint32_t)cfg.requested);
        if(mask&LP_SET_MASK_MUTE)live_shutter_mute_set((uint32_t)cfg.mute);
        if(mask&LP_SET_MASK_PB_KEY)lp_set_pb_key(g,cfg.pb_key);
        if(mask&LP_SET_MASK_STORAGE)live_storage_target_set((uint32_t)cfg.storage_target);
        atomic_store(&u->reload,0u);
        u->loaded=1u;
        if(resp&&*resp_bytes>=sizeof(LivePhotoIpcState)) {
            LivePhotoIpcState st;
            lp_fill_state(&st);
            lp_copy(resp,&st,sizeof(st));
            *resp_bytes=(uint32_t)sizeof(st);
        } else {
            *resp_bytes=0u;
        }
        return 0;
    }
    if(raw_op==LP_OP_FLUSH_LOG) {
        if(req_bytes!=0u)return -2;
        struct live_runtime *r=(struct live_runtime *)live_ui_engine_get();
        if(!r||r->magic!=LIVE_RUNTIME_MAGIC||r->size!=sizeof(*r))return -1;
        __atomic_store_n(&r->log_force_req,1u,__ATOMIC_RELEASE);
        *resp_bytes=0u;
        return 0;
    }
    return -3; /* FX_CAPABILITY */
}
/* Sole UI worker; four bounded reads under the same GUI exclusion as drawing.
 * Fixed root is static native RAM. Foreign pointers are never followed. */
__attribute__((noinline,minsize))
static void live_ui_evf_sample(UiState *u) {
    struct evf_diag *q=&u->evf_diag;uint32_t n=q->used;
    if(n>=EVF_DIAG_SAMPLES)return;
    uint32_t output=*(volatile uint8_t *)(uintptr_t)UINT64_C(0xa03229eb0)?4u:1u;
    uint64_t tick,hz;__asm__ volatile("mrs %0,cntpct_el0; mrs %1,cntfrq_el0":"=r"(tick),"=r"(hz));
    if(!hz || (output==4u ? (n>=3u || tick<q->next || !(live_status()&LIVE_REQUESTED)) : !n))return;
    icon32_lock();
    /* A switch during mutex acquisition invalidates this observation. */
    if(output!=(*(volatile uint8_t *)(uintptr_t)UINT64_C(0xa03229eb0)?4u:1u)){icon32_unlock();return;}
    struct evf_diag_sample *sample=&q->samples[n];uint32_t *w=sample->words;
    FxNativeDisplay *d=&u->display;sample->timestamp_us=tick/hz*1000000u+(tick%hz)*1000000u/hz;
    w[0]=output;w[1]=live_status();w[2]=(uint32_t)atomic_load(&d->attached)|((uint32_t)d->global_overlay<<1)|
        (atomic_load(&u->shutdown)<<2)|(u->loaded<<3)|(atomic_load(&u->icon_blocked)<<4)|((atomic_load(&u->gate)&1u)<<5);
    uintptr_t view=*(volatile uintptr_t *)(uintptr_t)UINT64_C(0xa032280c8);
    w[3]=(uint32_t)view;w[4]=(uint32_t)(view>>32);w[5]=UINT32_MAX;
    if(view>=UINT64_C(0xa00000000)&&view<=UINT64_C(0xa40000000)-0x110u&&!(view&7u))
        w[5]=(*(volatile uint32_t *)(view+0x54u)&65535u)|(*(volatile uint32_t *)(view+0xd0u)<<16);
    w[6]=(uint32_t)(uintptr_t)d->surface;w[7]=(uint32_t)((uintptr_t)d->surface>>32);
    const volatile uint32_t *root=(const volatile uint32_t *)(uintptr_t)UINT64_C(0xa0322a340);
    w[8]=root[0];for(uint32_t i=0;i<3;i++)w[9+i]=root[0x108u/4u+i];
    if(w[9]<=2u&&(w[10]==1u||w[10]==4u)&&w[11]<=4u) {
        const volatile uint8_t *p=FN(0x4033d8cc,const volatile uint8_t *(*)(uint32_t,uint32_t,uint32_t))(w[9],w[10],w[11]);
        if(p){uintptr_t b=*(const volatile uintptr_t *)(p+0x28u);w[12]=(uint32_t)b;w[13]=(uint32_t)(b>>32);
            w[14]=*(const volatile uint32_t *)(p+8u);w[2]|=(uint32_t)p[0x4c]<<8|(*(const volatile uint32_t *)(p+0x3cu)&255u)<<16;}
    }
    w[15]=atomic_load_explicit(&q->draws,memory_order_relaxed);w[16]=atomic_load_explicit(&q->result,memory_order_relaxed);
    w[17]=atomic_load_explicit(&q->submits,memory_order_relaxed);w[18]=d->callbacks;w[19]=d->error;w[20]=u->display_status;
    w[21]=u->presents;w[22]=u->present_fail;w[23]=(u->not_current&65535u)|(u->target_lost<<16);
    icon32_unlock();q->next=tick+hz;q->used=output==1u?EVF_DIAG_SAMPLES:n+1u;
    atomic_store_explicit(&q->published,(n+1u)|(output==1u?0x80000000u:0u),memory_order_release);
}
/* Called by log_step only after its existing write-rate gate. No GUI lock.
 * Immutable published records become ordinary LLG2 crumbs immediately before
 * the normal file write. The original log format and writer are unchanged. */
__attribute__((noinline,minsize))
void live_ui_evf_flush(struct live_runtime *r) {
    UiState *u=ui();if(!u)return;struct evf_diag *q=&u->evf_diag;
    uint32_t published=atomic_load_explicit(&q->published,memory_order_acquire);
    if(q->drained||!(published&0x80000000u)||
       *(volatile uint8_t *)(uintptr_t)UINT64_C(0xa03229eb0)||
       __atomic_load_n(&r->stream.job,__ATOMIC_ACQUIRE)||__atomic_load_n(&r->writer_active,__ATOMIC_ACQUIRE)||
       (__atomic_load_n(&r->capture.phase,__ATOMIC_ACQUIRE)>=LA_POST && __atomic_load_n(&r->capture.phase,__ATOMIC_ACQUIRE)<=LA_ENCODING)||
       __atomic_load_n(&r->capture.press_mailbox,__ATOMIC_ACQUIRE)||
       (__atomic_load_n(&LIVE_TWIN->state,__ATOMIC_ACQUIRE)==2u))return;
    for(uint32_t n=0;n<(published&7u);n++)for(uint32_t k=0;k<8u;k++) {
        const uint32_t *w=q->samples[n].words+3u*k;
        uint64_t t=q->samples[n].timestamp_us,b=(uint64_t)w[1]|((uint64_t)w[2]<<32);
        live_log(&r->stream,t,61u+k,w[0],b);
        uint32_t i=__atomic_fetch_add(&r->crumb_head,1u,__ATOMIC_RELAXED)%32u;
        r->crumbs[i]=(struct live_ev){t,61u+k,w[0],b};
    }
    q->drained=1u;
}

__attribute__((minsize))
void live_ui_poll(void) {
    UiState *u=ui();if(!u)return;
    if(atomic_load(&u->shutdown)){z8_nf_ptp_quiesce();filmsim_runtime_on_stop();hide(u);return;}
    photo_ui_sync_parent_gate();
    overlay_poll_services(u);
    /* FilmSim MUST ALWAYS be polled unconditionally, independent of livephoto.wlm! */
    filmsim_runtime_ui_poll();
    int lp_en=livephoto_is_module_loaded();
    int sq_en=z8_nf_mod_enabled(Z8_NF_MOD_SQ);
    int fp_en=z8_nf_mod_enabled(Z8_NF_MOD_FACEPRIO);
    if(!lp_en) {
        if(live_shutter_mute_get())live_shutter_mute_set(0u);
        if(live_status()&LIVE_REQUESTED)live_requested_set(0u);
    }
    if(!lp_en&&!sq_en&&!fp_en) {
        if(u->display.attached||u->display_status!=UINT32_MAX)hide(u);
        return;
    }
    if(sq_en)z8_sq_imenu_poll_redraw();
    if(lp_en&&!atomic_load(&u->standby_pause))live_ui_evf_sample(u);
    indicator(u,lp_en?live_status():0u);
}

__attribute__((minsize))
void live_ui_poll_anim(void) {
    UiState *u=ui();if(!u||!u->display.attached)return;
    if(atomic_load(&u->shutdown)||atomic_load(&u->standby_pause))return;
    if(!livephoto_is_module_loaded())return;
    uint32_t st=live_status();
    uint64_t t=0,f=0;__asm__ volatile("mrs %0,cntpct_el0; mrs %1,cntfrq_el0":"=r"(t),"=r"(f));
    t=f?t/f*1000000u+(t%f)*1000000u/f:0;
    if(st==u->display_status&&t>=u->last_present_us&&(t-u->last_present_us)<55000u)return;
    indicator(u,st);
}
/* Read-only QEMU diagnostic schema, never a mutable fixed-address mailbox. */
const uint32_t live_ui_metadata[]={UI_MAGIC,3u,(uint32_t)sizeof(UiState),
    (uint32_t)offsetof(UiState,engine),(uint32_t)offsetof(UiState,command),
    (uint32_t)offsetof(UiState,save_error),(uint32_t)offsetof(UiState,loaded),
    (uint32_t)offsetof(UiState,generation),(uint32_t)offsetof(UiState,child),
    (uint32_t)offsetof(UiState,display),(uint32_t)offsetof(UiState,display_status),
    (uint32_t)(offsetof(UiState,display)+offsetof(FxNativeDisplay,attached)),
    (uint32_t)(offsetof(UiState,display)+offsetof(FxNativeDisplay,frames)),
    (uint32_t)(offsetof(UiState,display)+offsetof(FxNativeDisplay,error))};

/* Locate through the owner's final ELF symbols; offsets are target-ABI generated. */
const uint32_t icon32_metadata[]={0x4933324du,2u,sizeof(UiState),
 offsetof(UiState,display),offsetof(UiState,badge_data),sizeof(((UiState *)0)->badge_data),
 offsetof(FxNativeDisplay,width),offsetof(FxNativeDisplay,height),offsetof(FxNativeDisplay,viewport),
 offsetof(FxNativeDisplay,target),offsetof(FxNativeDisplay,attached),offsetof(UiState,gate),offsetof(UiState,icon_pose)};
