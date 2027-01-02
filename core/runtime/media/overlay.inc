/* SPDX-License-Identifier: GPL-3.0-only */
/* Shared shooting overlays, C64 shutdown, standby and GUI notifications.
 * Compiled by exactly one unit: the Live worker or the reduced UI worker. */
#include "live_ui.h"
#ifdef __clang__
#pragma clang attribute push (__attribute__((minsize)), apply_to = function)
#endif
#include "icon32_shoot.h"
#include "icon32_layout.h"
#include "z8_display_mem.h"
#include "z8_display_menu.h"
#include "z8_display_vg.h"
#include "fx_registry.h"
#ifdef __clang__
#pragma clang attribute pop
#endif
#include <stdatomic.h>
#include <stddef.h>
#include "runtime.h"
#include "evf_diag.h"
#include "filmsim_runtime.h"
#include "z8_nf_shared.h"
extern void fx_slots_shutdown(void);
extern uint32_t fx_native_display_is_current_locked(const FxNativeDisplay *);
extern const FxNativeDisplayProfile fx_native_display_profile;
extern void v71nf_ext_cfg_on_card_change(void);
extern void v71nf_ext_cfg_c64_pre_shutdown_flush(void);
extern void z8_nf_ptp_poll(void);
extern void z8_nf_ptp_quiesce(void);
extern uint32_t z8_sq_osd_status(void);
extern uint32_t z8_sq_effective_orient(void);
extern uint32_t z8_sq_osd_pose_rot(uint32_t vw, uint32_t vh);
extern void z8_sq_osd_compose_rotated_rgba(uint32_t sq_status, uint32_t rot_mode, uint8_t *rgba_out);
extern uint32_t z8_ai_hud_status(void);
extern void z8_lv_face_badge_set(uint32_t active);
extern void z8_ai_hud_compose_rgba(uint32_t hud_status, uint32_t rot_mode, uint8_t *rgba_out);
#if defined(Z8_UI_LVGL) && Z8_UI_LVGL
extern int z8_face_lvgl_prepare(uint32_t status, uint32_t vw, uint32_t vh, uint16_t rot_deg, uint8_t *out_clear_transp);
#else
extern int z8_enroll_hud_compose_scene_img(uint32_t status, uint32_t rot_mode,
                                           uint8_t **out_scene_data, uint32_t *out_scene_cap,
                                           uint32_t *out_scene_bytes);
extern void z8_enroll_hud_release_heap_buf(void);
extern int z8_face_insp_compose_scene_img(uint32_t status,
                                          uint8_t **out_scene_data, uint32_t *out_scene_cap,
                                          uint32_t *out_scene_bytes);
extern int z8_p0_guide_compose_scene_img(uint32_t status, uint32_t vw, uint32_t vh,
                                         uint8_t **out_scene_data, uint32_t *out_scene_cap,
                                         uint32_t *out_scene_bytes);
extern int z8_p0_direct_confirm_compose_scene_img(uint32_t status, uint32_t vw, uint32_t vh,
                                                  uint8_t **out_scene_data, uint32_t *out_scene_cap,
                                                  uint32_t *out_scene_bytes);
extern void z8_face_insp_release_heap_buf(void);
#endif
extern void z8_sq_imenu_poll_redraw(void);
extern uint32_t z8_pose18_stick_status(void);
extern int z8_pose18_stick_compose_scene(uint32_t vw, uint32_t vh, uint8_t *buf, uint32_t cap,
                                         uint16_t out_rect[4], uint32_t *out_bytes);
extern uint32_t z8_mf_confirm_overlay_built(void);
extern uint32_t z8_mf_confirm_overlay_poll(uint32_t vw, uint32_t vh, uint32_t *out_sharp_status);
extern int z8_mf_confirm_overlay_compose_guide(uint32_t vw, uint32_t vh, uint8_t *buf, uint32_t cap,
                                               uint16_t out_rect[4], uint32_t *out_bytes);
extern int z8_mf_confirm_overlay_compose_sharp(uint32_t vw, uint32_t vh, uint8_t *buf, uint32_t cap,
                                               uint16_t out_rect[4], uint32_t *out_bytes);
#define SKEL_ONLY_STATUS UINT32_C(0x28000000)
#define SKEL_BUF_CAP     (uint32_t)(sizeof(FxSceneImage) + 320u * 480u * 4u)
#define EXT_LAYER_COUNT  2u
#define EXT_GUIDE_CAP    (uint32_t)(sizeof(FxSceneImage) + 204u * 172u * 4u)
#define EXT_SHARP_CAP    (uint32_t)(sizeof(FxSceneImage) + 256u * 24u * 4u)
typedef struct {
    FxDemoScene scene;
    FxSceneCommand commands[4];
    FxDemoScene erase_scene;
    FxSceneCommand erase_commands[2];
    uint8_t *buf;
    uint32_t buf_cap;
    uint32_t active,need_erase,has_prev,status;
    uint16_t prev_rect[4];
    uintptr_t backing;
} UiOverlayLayer;
#define FN(a,t) ((t)(uintptr_t)(a))
#define UI_MAGIC 0x4c50554bu /* icon32 layout; cold boot required */
/* Original core State prefix from its actual pinned build, not newer source. */
typedef struct {
    FxNativeDescriptor setup;
    uint32_t magic,installed;
    _Atomic uint32_t activation,phase,error,shutdown,retry;
    FxNativeRow rows[47];uintptr_t events[47];
} CorePrefix;
_Static_assert(offsetof(CorePrefix,events[46])==2528u,"pinned core root slot");
_Static_assert(offsetof(CorePrefix,magic)==64u,"pinned core identity");
typedef struct {
    uint32_t magic;
    _Atomic(void *) engine;
    _Atomic uint32_t command,reload,shutdown,save_error;
    uint32_t loaded,slot,display_status;
    uint64_t generation;
    FxNativeMenu child;
    FxNativeDisplay display;
    _Atomic uint64_t gate;
    FxDemoScene scene;
    FxSceneCommand commands[16];
    uint64_t last_present_us;uint32_t presents,refreshes,present_fail,not_current;
    _Atomic uint32_t usb,usb_events,standby_kept;
    _Alignas(4) uint8_t badge_data[sizeof(FxSceneImage)+ICON32_SHOOT_MAX_PIXELS*4u];
    uint32_t icon_phase,icon_save_error,icon_retry,icon_pose;
    uint64_t icon_busy_start,icon_fallback_until;
    _Atomic uint32_t icon_blocked;uintptr_t icon_backing;
#if defined(Z8_UI_LVGL) && Z8_UI_LVGL
    uint8_t z8ui_face_mode,z8ui_clear_transp,z8ui_release_pending,z8ui_pad;
#endif
    uint32_t icon_fail_streak,icon_heals; /* v37, appended: earlier offsets unchanged */
    _Atomic uint32_t mute_cmd; /* v39: UINT32_MAX none, else wanted shutter-sound mute */
    uint32_t mute,saved_requested;
    _Atomic uint32_t mute_live,shutter_seen,shutter_suppressed; /* v39: gate state + USB counters */
    uint32_t target_lost; /* v44: overlay graphics target found disabled -> re-attached */
    uint64_t load_first_us;uint32_t load_waits,load_retries; /* v45 */
    struct evf_diag evf_diag; /* v53 passive: no earlier offset changes */
    _Atomic(void *) filmsim_context; /* filmsim-wlm: appended; earlier offsets unchanged */
    _Atomic uint32_t standby_pause;
    uint32_t c64_saved_photo_pc,c64_saved_video_pc;
    _Atomic uint32_t storage_target;
    /* Dual-badge auxiliary 60x60 Face Priority overlay (coexists with LIVE / S&Q). */
    FxDemoScene aux_scene;
    FxSceneCommand aux_commands[4];
    _Alignas(4) uint8_t aux_badge_data[sizeof(FxSceneImage)+60u*60u*4u];
    uint32_t aux_active,aux_status;
    uintptr_t aux_backing;
    uint64_t lv_settle_us; /* pure-0x5D7 re-attach settle hysteresis after leaving menu/i-menu */
    _Atomic uint32_t submit_deferred; /* 1 when live_ui_evf_submit skipped while compositor blit busy */
#ifdef Z8_NO_LIVE_PHOTO
    /* No capture engine. Only the shared time and file observers are needed. */
    uint64_t irq_seq,irq_timestamp,dcf_last_act_us,dcf_open_mask;
    uint32_t poll_count;
#ifdef Z8_PHOTO_PIPELINE
    /* One ticket per native file descriptor on each of the two cards. */
    struct live_ticket tickets[60];
    uint32_t ticket_lock,ticket_generation,ticket_active_cnt,ticket_drops,card_epoch;
    uint32_t handoff_lock,hold_ms,hold_active;
#endif
#endif
    /* Sony A7R-style protagonist white stick-figure LiveView overlay (appended: 0 ABI offset change). */
    FxDemoScene skel_scene;
    FxSceneCommand skel_commands[4];
    FxDemoScene skel_erase_scene;
    FxSceneCommand skel_erase_commands[2];
    uint8_t *skel_buf;
    uint32_t skel_buf_cap;
    uint32_t skel_active,skel_need_erase,skel_has_prev,skel_status;
    uint16_t skel_prev_rect[4];
    uintptr_t skel_backing;
    /* Bounded-sprite layers for mf-confirm (guide, sharpness peak) (appended: 0 ABI change). */
    UiOverlayLayer ext_layers[EXT_LAYER_COUNT];
    _Atomic uint32_t gui_submit_req;  /* 1 when overlay worker wants GuiTask to run 0x403efed8 */
    _Atomic uint32_t gui_in_wait;     /* 1 while GuiTask is inside live_ui_gui_wait_hook */
    _Atomic uint32_t ext_erased_mask; /* Bit li set when icon32_paint_scene_pair erased re but rd was blocked */
    _Atomic uint64_t gui_wait_last_us;/* cntpct_el0 us timestamp of last GuiTask wait loop visit */
} UiState;
_Static_assert(sizeof(FxSceneImage)==24u,"image ABI");
_Static_assert(offsetof(UiState,badge_data)%4u==0u,"pixel alignment");
_Static_assert(sizeof(UiState)<=UINT32_MAX,"native allocation size");
_Static_assert(offsetof(UiState,usb)==0x4828 && offsetof(UiState,shutdown)==24,"snapshot ABI");
extern uint64_t live_old_system_dispatch(void *,uint32_t);
static __attribute__((noinline,minsize)) FxRegistry *nf_reg(int create) {
    return fx_registry((uintptr_t *)(uintptr_t)Z8_NF_REGISTRY_ROOT_VA, create);
}
static __attribute__((noinline,minsize)) UiState *ui(void) {
    FxRegistry *g=nf_reg(0);if(!g)return 0;
    uintptr_t p=__atomic_load_n(&g->live_ui,__ATOMIC_ACQUIRE);
    if(p<UINT64_C(0xa00000000)||p>UINT64_C(0xa40000000)-sizeof(UiState)||(p&7u))return 0;
    UiState *u=(UiState *)p;return u->magic==UI_MAGIC?u:0;
}
/* Pure-EL1: Allocates UiState on boot (ev=19), publishes g->live_ui at 0xA1171B080,
 * and starts the resident Live/FilmSim runtime worker. Remains strictly dormant (0 Class 0x24
 * pool alloc) while safe_bypass==1 or Live/FilmSim disabled. */
static __attribute__((minsize)) void install(void) {
    if(ui())return;
    FxRegistry *g=nf_reg(1);if(!g||g->live_ui)return;
    UiState *u=FN(0x40d2c408,void *(*)(uint32_t,uint32_t))((uint32_t)sizeof(*u),0u);
    if(!u)return;
    memset(u,0,sizeof(*u));u->command=UINT32_MAX;u->display_status=UINT32_MAX;u->mute_cmd=UINT32_MAX;
    if(!fx_registry_claim(&g->live_ui,(uintptr_t)u)) {
        FN(0x40d2c448,void (*)(void *))(u);return;
    }
    u->scene=(FxDemoScene){720u,480u,16u,0u,u->commands,0,0u,0u};
    u->display.gate=&u->gate;u->display.exact_colors=1u;
    /* Publish last: ui() only returns objects carrying the magic. */
    __atomic_store_n(&u->magic,UI_MAGIC,__ATOMIC_RELEASE);
    live_runtime_boot();
}
extern void v71r7_photo_menu_boot_once(void);
extern void v71r7_photo_menu_on_card_change(void);

__attribute__((minsize))
uint64_t live_ui_system_dispatch(void *message,uint32_t sync) {
    uint32_t event=message?*(const uint32_t *)((const uint8_t *)message+32u):UINT32_MAX;
#ifdef Z8_CARD_WAV
    z8_nf_wav_card_edge(z8_nf_ctrl(), event);
#endif
    UiState *u=ui();
    if(u&&(event==33u||event==34u)){atomic_store(&u->usb,event==33u);atomic_fetch_add(&u->usb_events,1u);}
#ifndef Z8_NO_LIVE_PHOTO
    if(u&&(event==7u||event==8u||event==14u||event==15u||event==16u||event==24u||event==33u||event==34u))
        live_runtime_ui_event(event|atomic_load(&u->usb)<<8);
#endif
    /* Pure-EL1 ev=7 (BSShutdown): idempotent standby quiesce drain, save active
     * C64 NP3 slots, swap to safe stock proxy BEFORE Phase-1 NOR Save, then dispatch
     * straight into stock system_dispatch (via pb_system_entry at 0x40d60ecc). */
    if(u&&event==7u) {
        z8_nf_ptp_quiesce();
        v71nf_ext_cfg_c64_pre_shutdown_flush();
        live_runtime_power_off_sync();
#ifndef Z8_NO_C64_SLOTS
        u->c64_saved_photo_pc=*(volatile uint32_t *)(uintptr_t)UINT64_C(0xa02983cf8);
        u->c64_saved_video_pc=*(volatile uint32_t *)(uintptr_t)UINT64_C(0xa02983cfc);
        fx_slots_shutdown();
#endif
        atomic_fetch_add(&u->standby_kept,1u);
        return live_old_system_dispatch(message,sync);
    }
#ifndef Z8_NO_LIVE_PHOTO
    if(u&&event==8u) {
        live_runtime_event(8u);
    }
    if(u&&event==14u) {
        live_runtime_event(14u);
    }
#endif
    if(event==24u) {
        v71nf_ext_cfg_on_card_change();
#ifndef Z8_NO_LIVE_PHOTO
        if(u&&live_ui_engine_get()) {
            atomic_store(&u->command,UINT32_MAX);
            live_runtime_event(24u);
        } else
#elif defined(Z8_PHOTO_PIPELINE)
        if(u) {
            __atomic_add_fetch(&u->card_epoch,1u,__ATOMIC_RELAXED);
            filmsim_runtime_on_card_change();
        } else
#endif
            v71r7_photo_menu_on_card_change();
    }
    uint64_t result=live_old_system_dispatch(message,sync);
    if(u&&event==15u) {
        live_runtime_standby_resume();
#ifndef Z8_NO_C64_SLOTS
        if(u->c64_saved_photo_pc>=0x1000u)
            (void)FN(0x403f96a8,uint32_t (*)(uint32_t))(u->c64_saved_photo_pc);
        if(u->c64_saved_video_pc>=0x1000u)
            (void)FN(0x403f96a8,uint32_t (*)(uint32_t))(u->c64_saved_video_pc);
        u->c64_saved_photo_pc=0u;
        u->c64_saved_video_pc=0u;
#endif
    }
    if(u&&event==24u)atomic_store(&u->reload,1u);
    if(event==19u){install();v71r7_photo_menu_boot_once();}
    return result;
}
static void icon32_hide_display(UiState *,int);
static __attribute__((noinline,minsize)) void hide(UiState *u) {
    atomic_store_explicit(&u->gate,(atomic_load(&u->gate)&~UINT64_C(1))+2u,memory_order_release);
    if(u->display.attached&&!atomic_load_explicit(&u->display.readers,memory_order_acquire))icon32_hide_display(u,0);
    if(!atomic_load_explicit(&u->display.readers,memory_order_acquire)) {
        u->scene.data=u->badge_data;u->scene.data_capacity=sizeof(u->badge_data);u->scene.data_bytes=0u;
#if !defined(Z8_UI_LVGL) || !Z8_UI_LVGL
        z8_enroll_hud_release_heap_buf();
        z8_face_insp_release_heap_buf();
#endif
        if(u->skel_buf) {
            FN(0x40d2c448,void (*)(void *))(u->skel_buf);
            u->skel_buf=0;u->skel_buf_cap=0u;
        }
        for(uint32_t li=0u;li<EXT_LAYER_COUNT;++li) {
            if(u->ext_layers[li].buf) {
                FN(0x40d2c448,void (*)(void *))(u->ext_layers[li].buf);
                u->ext_layers[li].buf=0;u->ext_layers[li].buf_cap=0u;
            }
        }
    }
    u->display_status=UINT32_MAX;u->icon_retry=0u;u->icon_fallback_until=0u;
    u->aux_active=0u;u->aux_status=0u;
    u->skel_active=0u;u->skel_need_erase=0u;u->skel_has_prev=0u;u->skel_status=0u;
    for(uint32_t li=0u;li<EXT_LAYER_COUNT;++li) {
        u->ext_layers[li].active=0u;u->ext_layers[li].need_erase=0u;
        u->ext_layers[li].has_prev=0u;u->ext_layers[li].status=0u;u->ext_layers[li].backing=0u;
    }
}
#ifdef __clang__
#pragma clang attribute push (__attribute__((minsize)), apply_to = function)
#endif
#include "icon32_alpha.h"
#ifdef __clang__
#pragma clang attribute pop
#endif
/* icon32: caller is the sole UI worker; GUI callbacks borrow retained bytes. */
static void icon32_lock(void) {
    FN(0x40d2bfb4,void (*)(void *))((void *)(uintptr_t)UINT64_C(0xa032bbd68));
}
static void icon32_unlock(void) {
    FN(0x40d2bf60,void (*)(void *))((void *)(uintptr_t)UINT64_C(0xa032bbd68));
}
/* Original callback's gate contract; caller already holds the GUI mutex.
 * The pinned public is_current wrapper takes that mutex before calling
 * 0x401a29c4. Use just its under-lock predicate here. */
static __attribute__((section(".reserve_slot_a"),noinline,minsize)) uint32_t icon32_shoot_draw(void *object,void *unused) {
    (void)unused;
    FxNativeDisplay *d=object;
    UiState *u=(UiState *)((uint8_t *)d - offsetof(UiState,display));
    atomic_fetch_add_explicit(&u->evf_diag.draws,1u,memory_order_relaxed);
    atomic_store_explicit(&u->evf_diag.result,UINT32_MAX,memory_order_relaxed);
    uint64_t ticket=atomic_load_explicit(d->gate,memory_order_seq_cst);
    if(!(ticket&1u))return 1;
    atomic_fetch_add_explicit(&d->readers,1u,memory_order_seq_cst);
    uint32_t result=1;
    if(atomic_load_explicit(d->gate,memory_order_seq_cst)==ticket &&
       fx_native_display_is_current_locked(d)) {
        uint32_t pre_fail=0u, blocked=0u;
        if(u->skel_need_erase) {
            uintptr_t eb=0;
            uint32_t cb_save=d->callbacks;
            uint32_t re=icon32_paint_scene(d,&fx_native_display_profile,0,&eb,&u->skel_erase_scene);
            d->callbacks=cb_save;
            if(re==2u)blocked=1u;
            else if(re==0u)pre_fail=1u;
        }
        if(!pre_fail && u->skel_active) {
            uint32_t cb_save=d->callbacks;
            uint32_t rs=icon32_paint_scene(d,&fx_native_display_profile,0,&u->skel_backing,&u->skel_scene);
            d->callbacks=cb_save;
            if(rs==2u)blocked=1u;
            else if(rs==0u)pre_fail=1u;
        }
        if(pre_fail) result=0u;
        else {
#if defined(Z8_UI_LVGL) && Z8_UI_LVGL
            if(!u->z8ui_face_mode && u->z8ui_release_pending) {
                if(icon32_flush_z8ui_release(d,&fx_native_display_profile)) u->z8ui_release_pending=0u;
            }
            result=u->z8ui_face_mode
                ?icon32_paint_z8ui(d,&fx_native_display_profile,0,&u->icon_backing,d->scene,u->z8ui_clear_transp)
                :icon32_paint(d,&fx_native_display_profile,0,&u->icon_backing);
#else
            result=icon32_paint(d,&fx_native_display_profile,0,&u->icon_backing);
#endif
        }
        if(result==2u)blocked=1u;
        if(result!=0u && u->aux_active) {
            uint32_t cb_save=d->callbacks;
            uint32_t r2=icon32_paint_scene(d,&fx_native_display_profile,0,&u->aux_backing,&u->aux_scene);
            d->callbacks=cb_save;
            if(r2==2u)blocked=1u;
            else if(r2==0u)result=0u;
        }
        uint32_t erased_only=0u;
        for(uint32_t li=0u;result!=0u && li<EXT_LAYER_COUNT;++li) {
            UiOverlayLayer *L=&u->ext_layers[li];
            if(L->need_erase && L->active) {
                uint32_t cb_save=d->callbacks;
                uint32_t rp=icon32_paint_scene_pair(d,&fx_native_display_profile,&L->backing,&L->erase_scene,&L->scene);
                d->callbacks=cb_save;
                if(rp==2u)blocked=1u;
                else if(rp==3u){blocked=1u;erased_only|=(1u<<li);}
                else if(rp==0u){result=0u;break;}
            } else if(L->need_erase) {
                uintptr_t eb=0;
                uint32_t cb_save=d->callbacks;
                uint32_t re=icon32_paint_scene(d,&fx_native_display_profile,0,&eb,&L->erase_scene);
                d->callbacks=cb_save;
                if(re==2u)blocked=1u;
                else if(re==0u){result=0u;break;}
            } else if(L->active) {
                uint32_t cb_save=d->callbacks;
                uint32_t rp=icon32_paint_scene(d,&fx_native_display_profile,0,&L->backing,&L->scene);
                d->callbacks=cb_save;
                if(rp==2u)blocked=1u;
                else if(rp==0u){result=0u;break;}
            }
        }
        atomic_store_explicit(&u->evf_diag.result,result,memory_order_relaxed);
        atomic_store_explicit(&u->ext_erased_mask,erased_only,memory_order_release);
        atomic_store_explicit(&u->icon_blocked,blocked,memory_order_release);
        if(result==2u){d->callbacks++;result=1;}
    }
    atomic_fetch_sub_explicit(&d->readers,1u,memory_order_release);
    return result;
}
/* v46: not ready yet -> same artwork, black outline kept, ink dimmed; the twelve outer arcs
 * light up clockwise from 12 o'clock as the pre-roll fills (ring centre 20,22 in the 110x44 art,
 * arcs at radius 14..17 centred on multiples of 30 degrees). */
#define ICON32_DIM_GAIN 110u
static __attribute__((minsize)) uint32_t icon32_ring_seg(uint32_t x,uint32_t y) {
    int32_t dx=(int32_t)(2u*x+1u)-40,dy=(int32_t)(2u*y+1u)-44;
    if(x>=40u||dx*dx+dy*dy<26*26)return 12u;
    uint32_t ax=(uint32_t)(dx<0?-dx:dx),ay=(uint32_t)(dy<0?-dy:dy);
    uint32_t j=ay*1000u<268u*ax?0u:ay<ax?1u:ay*1000u<3732u*ax?2u:3u;
    return dx>=0&&dy>=0?j:dx<0&&dy>=0?6u-j:dx<0?6u+j:(12u-j)%12u;
}
static __attribute__((minsize)) void icon32_state_rgba(const Icon32Asset *a,uint32_t i,uint32_t phase,int busy,uint32_t progress,uint8_t out[4]) {
    if(busy||progress>=12u){icon32_shoot_rgba(a,i,phase,busy,out);return;}
    uint8_t pair=icon32_shoot_pixel(a,i),alpha=pair&15u;
    uint32_t k=icon32_ring_seg(i%a->w,i/a->w);
    uint32_t gain=k<12u&&(k+3u)%12u<progress?255u:ICON32_DIM_GAIN;
    out[0]=out[1]=out[2]=alpha?(uint8_t)(((pair>>4)*gain+alpha/2u)/alpha):0u;
    out[3]=(uint8_t)(alpha*17u);
}
static __attribute__((noinline,minsize)) void icon32_compose(UiState *u,uint32_t status,uint32_t phase) {
    if(status==SKEL_ONLY_STATUS) {
        uint32_t vw=u->display.viewport[2]-u->display.viewport[0];
        uint32_t vh=u->display.viewport[3]-u->display.viewport[1];
        Icon32Rect fb0=icon32_face_badge(vw,vh);
        u->scene.width=vw;u->scene.height=vh;
        u->scene.data=u->badge_data;u->scene.data_capacity=sizeof(u->badge_data);u->scene.data_bytes=0u;
        u->commands[0]=(FxSceneCommand){FX_SCENE_CLEAR,FX_SCENE_KEEP,0u,0u,0u,0u};
        u->commands[1]=(FxSceneCommand){FX_SCENE_RECT,fb0.x,fb0.y,1u,1u,0u};
        u->scene.count=2u;
        return;
    }
    const uint32_t *target=u->display.target;
    int is_sq=(status&UINT32_C(0x80000000))!=0u;
    int is_ai=(status&UINT32_C(0x40000000))!=0u;
    int is_enr=is_ai&&((status&UINT32_C(0x20000000))!=0u);
    int guide=(status&~UINT32_C(0xFF))==UINT32_C(0x48000000);
    int is_dir=(status&~UINT32_C(0x00FFFFFF))==UINT32_C(0x4C000000);
    _Static_assert(ICON32_SHOOT_MAX_PIXELS>=4096u,"guide backing");
    int is_insp=is_ai&&((status&UINT32_C(0x10000000))!=0u);
    int is_ai_badge=is_ai&&!guide&&!is_dir&&!is_insp&&!is_enr;
    Icon32Asset asset=icon32_shoot_select(target[0],target[1],target[2]);
    uint32_t vw=u->display.viewport[2]-u->display.viewport[0];
    uint32_t vh=u->display.viewport[3]-u->display.viewport[1];
    uint32_t sq_rot=is_sq?z8_sq_osd_pose_rot(vw,vh):0u;
    int sq_vert=(sq_rot==1u||sq_rot==2u);
    const uint32_t w=is_ai_badge?60u:(sq_vert?asset.h:asset.w),h=is_ai_badge?60u:(sq_vert?asset.w:asset.h);
    Icon32Rect b;
    if(is_sq) {
        if(sq_vert) {
            /* Rotated 90 CW / 270 CCW vertical 44x110 badge in right pure-black strip (between H.265 & [i]) */
            b=icon32_rect(vw,vh,720u,480u,664u,194u,asset.dh,asset.dw);
        } else if(sq_rot==3u) {
            /* Transposed portrait surface (480x720 LCD / 960x1280 EVF): upright 110x44 at safe Row 6 */
            b=icon32_rect(vw,vh,480u,720u,12u,232u,asset.dw,asset.dh);
        } else {
            b=icon32_sq_landscape(vw,vh);
        }
    } else if(guide||is_dir) {
        /* r5: Full-viewport aspect-matched Canon Dimmed Guide & Direct Confirm Dialog */
        b=(Icon32Rect){0u,0u,(uint16_t)vw,(uint16_t)vh};
    } else if(is_insp) {
        /* Preserve the grid and inspector aspect ratio, including portrait. */
        b=icon32_face_panel(vw,vh);
    } else if(is_enr) {
        /* Top-center 384x96 authentic Nikon Z8 Chinese multi-angle enrollment card */
        b=icon32_rect(vw,vh,720u,480u,168u,10u,384u,96u);
    } else if(is_ai) {
        /* Persistent 60x60 Face Priority indicator clear of native rails across LCD/EVF/Portrait. */
        b=icon32_face_badge(vw,vh);
    } else {
        b=icon32_shoot_rect(vw,vh,asset.x,asset.y,asset.dw,asset.dh,ICON32_SHOOT_CENTER_X,asset.ink_mid2,asset.w);
    }
    const uint16_t x=b.x,y=b.y;
    u->scene.width=vw;u->scene.height=vh;
    uint32_t n=0u;
    u->commands[n++]=(FxSceneCommand){FX_SCENE_CLEAR,FX_SCENE_KEEP,0u,0u,0u,0u};
    /* KEEP requires a RECT in the scene ABI. The private painter uses it only as bounds. */
    u->commands[n++]=(FxSceneCommand){FX_SCENE_RECT,x,y,b.w,b.h,0u};
    u->scene.data=u->badge_data;u->scene.data_capacity=sizeof(u->badge_data);
    u->scene.data_bytes=0u;
#if defined(Z8_UI_LVGL) && Z8_UI_LVGL
    uint8_t prev_z8ui_face=u->z8ui_face_mode;
    u->z8ui_face_mode=0u;u->z8ui_clear_transp=0u;
    if(is_dir||guide||is_insp||is_enr) {
        if(z8_face_lvgl_prepare(status,b.w,b.h,0u,&u->z8ui_clear_transp)) {
            u->z8ui_face_mode=1u;
            u->z8ui_release_pending=0u;
        } else if(prev_z8ui_face) {
            u->z8ui_release_pending=1u;
        }
    } else {
        if(prev_z8ui_face) u->z8ui_release_pending=1u;
        if(!is_sq&&!is_ai&&((status&LIVE_ERROR)||atomic_load(&u->save_error)||u->icon_fallback_until)) {
#else
    if(is_dir) {
        if(z8_p0_direct_confirm_compose_scene_img(status,vw,vh,&u->scene.data,&u->scene.data_capacity,&u->scene.data_bytes)) {
            u->commands[n++]=(FxSceneCommand){FX_SCENE_IMAGE,x,y,b.w,b.h,0u};
        }
    } else if(guide&&z8_p0_guide_compose_scene_img(status,vw,vh,&u->scene.data,&u->scene.data_capacity,&u->scene.data_bytes)) {
        u->commands[n++]=(FxSceneCommand){FX_SCENE_IMAGE,x,y,b.w,b.h,0u};
    } else if(is_insp&&z8_face_insp_compose_scene_img(status,&u->scene.data,&u->scene.data_capacity,&u->scene.data_bytes)) {
        u->commands[n++]=(FxSceneCommand){FX_SCENE_IMAGE,x,y,b.w,b.h,0u};
    } else if(is_enr&&z8_enroll_hud_compose_scene_img(status,0u,&u->scene.data,&u->scene.data_capacity,&u->scene.data_bytes)) {
        u->commands[n++]=(FxSceneCommand){FX_SCENE_IMAGE,x,y,b.w,b.h,0u};
    } else if(!is_sq&&!is_ai&&((status&LIVE_ERROR)||atomic_load(&u->save_error)||u->icon_fallback_until)) {
#endif
        const char *label=atomic_load(&u->save_error)?"LIVE CARD":status&LIVE_ERROR?"LIVE WAIT":"LIVE";
        for(uint32_t i=0;label[i]&&i<12u&&4u+i*6u+5u<=b.w&&b.h>=11u;i++)
            u->commands[n++]=(FxSceneCommand){FX_SCENE_GLYPH,(uint16_t)(x+4u+i*6u),(uint16_t)(y+4u),(uint16_t)label[i],1u,0xffffffu};
    } else {
        Icon32Rect fb=guide?guide_rect(vw,vh):b;
        if(guide)u->commands[1]=(FxSceneCommand){FX_SCENE_RECT,fb.x,fb.y,fb.w,fb.h,0u};
        uint32_t sw=guide?64u:w,sh=guide?64u:h;
        FxSceneImage im={sw,sh,sw*4u,FX_SCENE_RGBA8,sizeof(FxSceneImage),0u};
        for(size_t j=0;j<sizeof(im);j++)u->badge_data[j]=((const uint8_t *)&im)[j];
        uint8_t *p=u->badge_data+sizeof(im);
        if(guide) {
            guide_pixels(p,status&1u);
        } else if(is_sq) {
            z8_sq_osd_compose_rotated_rgba(status,sq_rot,p);
        } else if(is_ai) {
            z8_ai_hud_compose_rgba(status,0u,p);
        } else {
            uint32_t progress=status&(LIVE_READY|LIVE_WARM|LIVE_BUSY)?12u:(status>>LIVE_PROGRESS_SHIFT)&15u;
            for(uint32_t i=0u;i<w*h;i++) {
                icon32_state_rgba(&asset,i,phase,(status&LIVE_BUSY)!=0,progress,p+4u*i);
            }
        }
        u->scene.data_bytes=sizeof(im)+sw*sh*4u;
        u->commands[n++]=(FxSceneCommand){FX_SCENE_IMAGE,fb.x,fb.y,fb.w,fb.h,0u};
    }
#if defined(Z8_UI_LVGL) && Z8_UI_LVGL
    }
#endif
    u->scene.count=n;
}
static __attribute__((section(".reserve_slot_a"),noinline,minsize)) void icon32_compose_aux(UiState *u,uint32_t aux_st) {
    uint32_t vw=u->display.viewport[2]-u->display.viewport[0];
    uint32_t vh=u->display.viewport[3]-u->display.viewport[1];
    Icon32Rect b=icon32_face_badge(vw,vh);
    u->aux_scene.width=vw;u->aux_scene.height=vh;
    u->aux_scene.capacity=4u;u->aux_scene.commands=u->aux_commands;
    u->aux_scene.data=u->aux_badge_data;
    u->aux_scene.data_capacity=sizeof(u->aux_badge_data);
    u->aux_commands[0]=(FxSceneCommand){FX_SCENE_CLEAR,FX_SCENE_KEEP,0u,0u,0u,0u};
    u->aux_commands[1]=(FxSceneCommand){FX_SCENE_RECT,b.x,b.y,b.w,b.h,0u};
    FxSceneImage im={60u,60u,240u,FX_SCENE_RGBA8,sizeof(FxSceneImage),0u};
    for(size_t j=0;j<sizeof(im);j++)u->aux_badge_data[j]=((const uint8_t *)&im)[j];
    z8_ai_hud_compose_rgba(aux_st,0u,u->aux_badge_data+sizeof(im));
    u->aux_scene.data_bytes=sizeof(im)+60u*60u*4u;
    u->aux_commands[2]=(FxSceneCommand){FX_SCENE_IMAGE,b.x,b.y,b.w,b.h,0u};
    u->aux_scene.count=3u;
}
static __attribute__((noinline,minsize)) void icon32_compose_skel(UiState *u,uint32_t skel_st) {
    uint32_t vw=u->display.viewport[2]-u->display.viewport[0];
    uint32_t vh=u->display.viewport[3]-u->display.viewport[1];
    u->skel_need_erase=0u;
    if(u->skel_has_prev &&
       u->skel_prev_rect[2]>0u && u->skel_prev_rect[3]>0u &&
       (uint32_t)u->skel_prev_rect[0]+u->skel_prev_rect[2]<=vw &&
       (uint32_t)u->skel_prev_rect[1]+u->skel_prev_rect[3]<=vh) {
        u->skel_erase_scene.width=vw;u->skel_erase_scene.height=vh;
        u->skel_erase_scene.capacity=2u;u->skel_erase_scene.count=2u;
        u->skel_erase_scene.commands=u->skel_erase_commands;
        u->skel_erase_commands[0]=(FxSceneCommand){FX_SCENE_CLEAR,FX_SCENE_KEEP,0u,0u,0u,0u};
        u->skel_erase_commands[1]=(FxSceneCommand){FX_SCENE_RECT,u->skel_prev_rect[0],u->skel_prev_rect[1],u->skel_prev_rect[2],u->skel_prev_rect[3],0u};
        u->skel_need_erase=1u;
    }
    u->skel_active=0u;
    if(!skel_st) {
        u->skel_backing=0u;
        return;
    }
    if(!u->skel_buf) {
        u->skel_buf=FN(0x40d2c408,void *(*)(uint32_t,uint32_t))(SKEL_BUF_CAP,0u);
        u->skel_buf_cap=u->skel_buf?SKEL_BUF_CAP:0u;
    }
    if(!u->skel_buf) return;
    uint16_t r[4]={0u,0u,0u,0u};
    uint32_t bytes=0u;
    if(!z8_pose18_stick_compose_scene(vw,vh,u->skel_buf,u->skel_buf_cap,r,&bytes) ||
       !r[2] || !r[3] || (uint32_t)r[0]+r[2]>vw || (uint32_t)r[1]+r[3]>vh) {
        u->skel_backing=0u;
        return;
    }
    if(u->skel_need_erase &&
       r[0]<=u->skel_prev_rect[0] && r[1]<=u->skel_prev_rect[1] &&
       (uint32_t)r[0]+r[2]>=(uint32_t)u->skel_prev_rect[0]+u->skel_prev_rect[2] &&
       (uint32_t)r[1]+r[3]>=(uint32_t)u->skel_prev_rect[1]+u->skel_prev_rect[3]) {
        u->skel_need_erase=0u;
    }
    u->skel_scene.width=vw;u->skel_scene.height=vh;
    u->skel_scene.capacity=4u;u->skel_scene.commands=u->skel_commands;
    u->skel_scene.data=u->skel_buf;u->skel_scene.data_capacity=u->skel_buf_cap;
    u->skel_scene.data_bytes=bytes;
    u->skel_commands[0]=(FxSceneCommand){FX_SCENE_CLEAR,FX_SCENE_KEEP,0u,0u,0u,0u};
    u->skel_commands[1]=(FxSceneCommand){FX_SCENE_RECT,r[0],r[1],r[2],r[3],0u};
    u->skel_commands[2]=(FxSceneCommand){FX_SCENE_IMAGE,r[0],r[1],r[2],r[3],0u};
    u->skel_scene.count=3u;
    u->skel_active=1u;
}
typedef int (*ExtLayerComposeFn)(uint32_t vw, uint32_t vh, uint8_t *buf, uint32_t cap,
                                 uint16_t out_rect[4], uint32_t *out_bytes);
static __attribute__((noinline,minsize)) void icon32_compose_ext_layer(
    UiState *u, UiOverlayLayer *L, uint32_t st, uint32_t cap, ExtLayerComposeFn compose_fn) {
    uint32_t vw=u->display.viewport[2]-u->display.viewport[0];
    uint32_t vh=u->display.viewport[3]-u->display.viewport[1];
    L->need_erase=0u;
    L->active=0u;
    uint16_t r[4]={0u,0u,0u,0u};
    uint32_t bytes=0u;
    int drew=0;
    if(st) {
        if(!L->buf) {
            L->buf=FN(0x40d2c408,void *(*)(uint32_t,uint32_t))(cap,0u);
            L->buf_cap=L->buf?cap:0u;
            if(L->buf) {
                for(uint32_t zi=0u;zi<sizeof(FxSceneImage);++zi) L->buf[zi]=0u;
            }
        }
        if(L->buf && compose_fn(vw,vh,L->buf,L->buf_cap,r,&bytes) &&
           r[2]>0u && r[3]>0u &&
           (uint32_t)r[0]+r[2]<=vw && (uint32_t)r[1]+r[3]<=vh &&
           bytes>sizeof(FxSceneImage) && bytes<=L->buf_cap) {
            L->scene.width=vw;L->scene.height=vh;
            L->scene.capacity=4u;L->scene.commands=L->commands;
            L->scene.data=L->buf;L->scene.data_capacity=L->buf_cap;
            L->scene.data_bytes=bytes;
            L->commands[0]=(FxSceneCommand){FX_SCENE_CLEAR,FX_SCENE_KEEP,0u,0u,0u,0u};
            L->commands[1]=(FxSceneCommand){FX_SCENE_RECT,r[0],r[1],r[2],r[3],0u};
            L->commands[2]=(FxSceneCommand){FX_SCENE_IMAGE,r[0],r[1],r[2],r[3],0u};
            L->scene.count=3u;
            L->active=1u;
            drew=1;
        }
    }
    if(!drew) L->backing=0u;
    int same_rect=drew && L->has_prev &&
                  L->prev_rect[0]==r[0] && L->prev_rect[1]==r[1] &&
                  L->prev_rect[2]==r[2] && L->prev_rect[3]==r[3];
    if(L->has_prev && !same_rect &&
       L->prev_rect[2]>0u && L->prev_rect[3]>0u &&
       (uint32_t)L->prev_rect[0]+L->prev_rect[2]<=vw &&
       (uint32_t)L->prev_rect[1]+L->prev_rect[3]<=vh) {
        L->erase_scene.width=vw;L->erase_scene.height=vh;
        L->erase_scene.capacity=2u;L->erase_scene.count=2u;
        L->erase_scene.commands=L->erase_commands;
        L->erase_commands[0]=(FxSceneCommand){FX_SCENE_CLEAR,FX_SCENE_KEEP,0u,0u,0u,0u};
        L->erase_commands[1]=(FxSceneCommand){FX_SCENE_RECT,L->prev_rect[0],L->prev_rect[1],L->prev_rect[2],L->prev_rect[3],0u};
        L->need_erase=1u;
    }
}
/* Pure LiveView page gate: hide corner badges on i-Menu (0x5D8/0x61F), Info Display
 * (0x665/0x666), Picture Control / WB / ISO / AF shortcut overlays, and menus.
 * Fail-closed when the page pointer is NULL or out of RAM (mid-transition / early boot). */
static __attribute__((section(".reserve_slot_a"),noinline,minsize)) int live_ui_pure_lv_page(void) {
    uintptr_t pg=(uintptr_t)FN(0x403dbdb4,void *(*)(void))();
    if(!pg)return 0;
    int in_a=!(pg&3u)&&pg>=UINT64_C(0xa00000000)&&pg<=UINT64_C(0xa40000000)-0x60u;
    int in_e=!(pg&3u)&&pg>=UINT64_C(0xe00000000)&&pg<=UINT64_C(0xe40000000)-0x60u;
    if(!in_a&&!in_e)return 0;
    return ((*(const volatile uint32_t *)pg)>>16u)==0x5D7u;
}
/* Guard CPU2 compositor submit (0x403efed8) against stealing Nikon's unlocked
 * screen-capture / transition blit descriptors at 0xA032BBE00/40/80 (+0x10 ptr). */
static inline int live_ui_blit_idle(void) {
    return !(*(const volatile uintptr_t *)(uintptr_t)UINT64_C(0xa032bbe10) ||
             *(const volatile uintptr_t *)(uintptr_t)UINT64_C(0xa032bbe50) ||
             *(const volatile uintptr_t *)(uintptr_t)UINT64_C(0xa032bbe90));
}
/* Normal exit: retire just this attachment. No full-backing clear. */
static __attribute__((section(".reserve_slot_a"),noinline,minsize)) void icon32_hide_display(UiState *u,int reflow) {
    FxNativeDisplay *d=&u->display;
    const FxNativeDisplayProfile *p=&fx_native_display_profile;
    icon32_lock();
    uint32_t published=0;
    if(d->attached&&!atomic_load_explicit(&d->readers,memory_order_acquire)) {
        uint32_t valid=icon32_owner(d,p);
        if(FN(0x403f0b58,void *(*)(uint32_t,void *))(0x7fe0u,d->surface)==d->object)
            (void)FN(0x403f0b5c,uint32_t (*)(void *,void *))(d->surface,d->object);
        if(FN(0x403f0b58,void *(*)(uint32_t,void *))(0x7fe0u,d->surface)!=d->object) {
            valid=valid&&icon32_owner(d,p);
#if defined(Z8_UI_LVGL) && Z8_UI_LVGL
            uint32_t z8ui_erased=0u,z8ui_flushed=0u;
#endif
            if(valid) {
                uint32_t previously_painted=(u->icon_backing!=0)||(u->aux_backing!=0)||(u->skel_backing!=0);
                for(uint32_t li=0u;li<EXT_LAYER_COUNT;++li)
                    if(u->ext_layers[li].backing!=0) previously_painted=1u;
#if defined(Z8_UI_LVGL) && Z8_UI_LVGL
                if(!u->z8ui_face_mode && u->z8ui_release_pending) {
                    z8ui_flushed=icon32_flush_z8ui_release(d,p)?1u:0u;
                }
                uint32_t pub_main=0u;
                if(u->z8ui_face_mode) {
                    pub_main=icon32_paint_z8ui(d,p,1,&u->icon_backing,d->scene,1u)==1u;
                    z8ui_erased=pub_main;
                } else {
                    pub_main=icon32_paint(d,p,1,&u->icon_backing)==1u;
                }
#else
                uint32_t pub_main=icon32_paint(d,p,1,&u->icon_backing)==1u;
#endif
                uint32_t pub_aux=(u->aux_backing!=0)?(icon32_paint_scene(d,p,1,&u->aux_backing,&u->aux_scene)==1u):0u;
                uint32_t pub_skel=0u;
                if(u->skel_backing!=0 && u->skel_has_prev) {
                    u->skel_erase_scene.width=d->viewport[2]-d->viewport[0];
                    u->skel_erase_scene.height=d->viewport[3]-d->viewport[1];
                    u->skel_erase_scene.capacity=2u;u->skel_erase_scene.count=2u;
                    u->skel_erase_scene.commands=u->skel_erase_commands;
                    u->skel_erase_commands[0]=(FxSceneCommand){FX_SCENE_CLEAR,FX_SCENE_KEEP,0u,0u,0u,0u};
                    u->skel_erase_commands[1]=(FxSceneCommand){FX_SCENE_RECT,u->skel_prev_rect[0],u->skel_prev_rect[1],u->skel_prev_rect[2],u->skel_prev_rect[3],0u};
                    pub_skel=icon32_paint_scene(d,p,1,&u->skel_backing,&u->skel_erase_scene)==1u;
                }
                uint32_t pub_ext=0u;
                for(uint32_t li=0u;li<EXT_LAYER_COUNT;++li) {
                    UiOverlayLayer *L=&u->ext_layers[li];
                    if(L->backing!=0 && L->has_prev &&
                       L->prev_rect[2]>0u && L->prev_rect[3]>0u &&
                       (uint32_t)L->prev_rect[0]+L->prev_rect[2]<=d->viewport[2]-d->viewport[0] &&
                       (uint32_t)L->prev_rect[1]+L->prev_rect[3]<=d->viewport[3]-d->viewport[1]) {
                        L->erase_scene.width=d->viewport[2]-d->viewport[0];
                        L->erase_scene.height=d->viewport[3]-d->viewport[1];
                        L->erase_scene.capacity=2u;L->erase_scene.count=2u;
                        L->erase_scene.commands=L->erase_commands;
                        L->erase_commands[0]=(FxSceneCommand){FX_SCENE_CLEAR,FX_SCENE_KEEP,0u,0u,0u,0u};
                        L->erase_commands[1]=(FxSceneCommand){FX_SCENE_RECT,L->prev_rect[0],L->prev_rect[1],L->prev_rect[2],L->prev_rect[3],0u};
                        if(icon32_paint_scene(d,p,1,&L->backing,&L->erase_scene)==1u) pub_ext=1u;
                    }
                }
                published=pub_main||pub_aux||pub_skel||pub_ext;
                if((published || (!previously_painted && fx_native_display_is_current_locked(d))) &&
                   !ICON32_VG(p,native_list_count,uint32_t (*)(void *))((uint8_t *)d->surface+0xc8u)) {
                    ICON32_VG(p,gui_set_visible,void (*)(void *,uint32_t))(d->surface,d->original_visible);
                    ICON32_VG(p,native_graphics_target_enable,void (*)(uint32_t,uint32_t,uint32_t,uint32_t))
                        (d->target[0],d->target[1],d->target[2],d->target_was_enabled);
                    published=1;
                }
            }
            u->icon_backing=0;u->aux_backing=0;u->skel_backing=0;
#if defined(Z8_UI_LVGL) && Z8_UI_LVGL
            icon32_z8ui_finish_hide(&u->z8ui_face_mode,&u->z8ui_release_pending,valid,z8ui_erased,z8ui_flushed);
#endif
            u->skel_has_prev=0u;u->skel_need_erase=0u;
            for(uint32_t li=0u;li<EXT_LAYER_COUNT;++li) {
                u->ext_layers[li].backing=0;u->ext_layers[li].has_prev=0u;u->ext_layers[li].need_erase=0u;
            }
            atomic_store_explicit(&u->ext_erased_mask,0u,memory_order_release);
            atomic_store_explicit(&d->attached,0u,memory_order_release);
        }
    }
    icon32_unlock();
    if(published&&!reflow)ICON32_VG(p,native_menu_compositor_submit,void (*)(void *,uint32_t,uint32_t))
        ((void *)(uintptr_t)p->native_menu_progress,3u,7u);
}
static __attribute__((noinline,minsize)) void icon32_unlink_stale(UiState *u) {
    atomic_store_explicit(&u->gate,(atomic_load(&u->gate)&~UINT64_C(1))+2u,memory_order_release);
    icon32_hide_display(u,1);
    u->display_status=UINT32_MAX;u->icon_retry=0u;u->icon_fallback_until=0u;u->icon_fail_streak=0u;
    u->aux_active=0u;u->aux_status=0u;
    u->skel_active=0u;u->skel_need_erase=0u;u->skel_has_prev=0u;u->skel_status=0u;
    for(uint32_t li=0u;li<EXT_LAYER_COUNT;++li) {
        u->ext_layers[li].active=0u;u->ext_layers[li].need_erase=0u;
        u->ext_layers[li].has_prev=0u;u->ext_layers[li].status=0u;u->ext_layers[li].backing=0u;
    }
}
/* v37: an attachment the native GUI silently dropped (menu, playback, monitor
 * rotation, mode switch) keeps failing to present. After this many consecutive
 * failures it is retired and attached again from scratch. */
#define ICON32_HEAL_AFTER 6u
/* v44 (hw 11-12): leaving playback for the shooting view, the stock UI disables the global
 * graphics target that attach enabled (target_was_enabled 0), while the surface stays visible
 * and our object stays listed: presents keep "succeeding" but nothing reaches the LCD.
 * Query the target through the core profile and re-attach (which enables it again) when it was switched off. */
/* v47: parenthesised. v44-v46 expanded `*(T*)(uintptr_t)0x401dee00+192`, i.e. (first profile word)+192,
 * so the check never matched and the target was never re-attached on hw. */
static __attribute__((noinline,minsize)) int overlay_target_off(const UiState *u) {
    if(!u->display.attached||!u->display.global_overlay)return 0;
    uintptr_t enabled=fx_native_display_profile.native_graphics_target_enabled;
    return !(FN(enabled,uint32_t (*)(uint32_t,uint32_t,uint32_t))
        (u->display.target[0],u->display.target[1],u->display.target[2])&1u);
}
static __attribute__((noinline,minsize)) void indicator(UiState *u,uint32_t status) {
    uint32_t photo=*(volatile uint32_t *)(uintptr_t)UINT64_C(0xa03bd062c)==0u;
    if(atomic_load(&u->shutdown)||atomic_load(&u->standby_pause)){u->lv_settle_us=0u;hide(u);return;}
    uint32_t is_sq=0u, is_ai=0u, aux_st=0u, skel_st=0u;
    uint32_t ext_st[EXT_LAYER_COUNT]={0u,0u};
    uint32_t ai_st=z8_ai_hud_status();
    int ai_panel=(ai_st!=0u)&&(((ai_st&UINT32_C(0x30000000))!=0u)||
                               ((ai_st&~UINT32_C(0xFF))==UINT32_C(0x48000000))||
                               ((ai_st&~UINT32_C(0x00FFFFFF))==UINT32_C(0x4C000000)));
    z8_lv_face_badge_set((ai_st!=0u && !ai_panel)?1u:0u);
    if(ai_panel) {
        /* Large AI panels (Inspector/Grid/Enroll Card/Guide/Direct Confirm) take priority. */
        status=ai_st;
        is_ai=1u;
    } else {
        /* Corner badges (LIVE / S&Q / 60x60 Face Priority), stick-figure, and MF Assist
         * show ONLY on pure LiveView (Page 0x5D7). */
        if(!live_ui_pure_lv_page()){u->lv_settle_us=0u;hide(u);return;}
        skel_st=z8_pose18_stick_status();
        uint32_t probe_vw=u->display.attached?(u->display.viewport[2]-u->display.viewport[0]):720u;
        uint32_t probe_vh=u->display.attached?(u->display.viewport[3]-u->display.viewport[1]):480u;
        if(!probe_vw || !probe_vh){probe_vw=720u;probe_vh=480u;}
        ext_st[0]=z8_mf_confirm_overlay_poll(probe_vw,probe_vh,&ext_st[1]);
        int any_ext=(ext_st[0]|ext_st[1])!=0u;
        if(photo) {
            if(status&LIVE_REQUESTED) {
                aux_st=ai_st; /* Coexist: LIVE (top-left) + 60x60 Face Priority (top-right). */
            } else if(ai_st) {
                status=ai_st;
                is_ai=1u;
            } else if(skel_st || any_ext) {
                status=SKEL_ONLY_STATUS;
            } else {
                hide(u);return;
            }
        } else {
            uint32_t sq_st=z8_sq_osd_status();
            if(sq_st) {
                status=sq_st;
                is_sq=1u;
                aux_st=ai_st; /* Coexist: S&Q (top-left) + 60x60 Face Priority (top-right). */
            } else if(ai_st) {
                status=ai_st;
                is_ai=1u;
            } else if(skel_st || any_ext) {
                status=SKEL_ONLY_STATUS;
            } else {
                hide(u);return;
            }
        }
    }
#ifdef Z8_NO_LIVE_PHOTO
    struct live_runtime *rt=0;
#else
    struct live_runtime *rt=atomic_load_explicit(&u->engine,memory_order_acquire);
#endif
    uint64_t t=0,f=0;__asm__ volatile("mrs %0,cntpct_el0; mrs %1,cntfrq_el0":"=r"(t),"=r"(f));t=f?t/f*1000000u+(t%f)*1000000u/f:0;
    /* Large AI panels (384x96 card, 600x380 grid/inspector, full-screen guide/confirm) are
     * strictly event-driven; the compact 60x60 Face Priority badge keeps the 400ms keepalive
     * just like LIVE/S&Q so shutter/AF native redraws never clear it permanently. */
    int is_ai_panel=is_ai&&(((status&UINT32_C(0x30000000))!=0u)||
                            ((status&~UINT32_C(0xFF))==UINT32_C(0x48000000))||
                            ((status&~UINT32_C(0x00FFFFFF))==UINT32_C(0x4C000000)));
#ifdef Z8_NO_LIVE_PHOTO
    uint32_t every=is_ai_panel?0u:400u;
    int skip_probe=(u->poll_count&15u)!=0u;
#else
    uint32_t every=is_ai_panel?0u:(rt?rt->stream.tune.icon_refresh_ms:0u);
    int skip_probe=rt&&(__atomic_load_n(&rt->poll_count,__ATOMIC_RELAXED)&15u)!=0u;
#endif
    uint32_t busy=(is_sq||is_ai)?0u:(status&LIVE_BUSY);
    if(busy&&(u->display_status==UINT32_MAX||!(u->display_status&LIVE_BUSY)))
        u->icon_busy_start=t;
    uint32_t phase=busy?(uint32_t)(((t-u->icon_busy_start)/ICON32_FRAME_US)%ICON32_PHASES):0u;
    uint32_t pose=icon32_orientation();
    if(is_sq) {
        uint32_t no=z8_sq_effective_orient()&15u;
#ifdef Z8_NO_PORTRAIT_VIDEO
        uint32_t pg=0u;
#else
        uint32_t pg=*(const volatile uint32_t *)(uintptr_t)Z8_NF_PORTRAIT_GATE_VA?1u:0u;
#endif
        pose|=(no<<16)|(pg<<20);
    } else if(is_ai) {
        if((status&~UINT32_C(0xFF))==UINT32_C(0x48000000))pose|=1u<<25;
        if((status&~UINT32_C(0x00FFFFFF))==UINT32_C(0x4C000000))pose|=1u<<26;
        pose|=(1u<<22)|((status&UINT32_C(0x20000000))?(1u<<23):0u)|((status&UINT32_C(0x10000000))?(1u<<24):0u);
    }
    uint32_t saved=(is_sq||is_ai||status==SKEL_ONLY_STATUS)?0u:atomic_load(&u->save_error);
    int skel_changed=(skel_st!=u->skel_status)||(!skel_st&&u->skel_has_prev);
    int ext_changed=0;
    for(uint32_t li=0u;li<EXT_LAYER_COUNT;++li) {
        if(ext_st[li]!=u->ext_layers[li].status || (!ext_st[li] && u->ext_layers[li].has_prev))
            ext_changed=1;
    }
    int changed=status!=u->display_status||saved!=u->icon_save_error||pose!=u->icon_pose||aux_st!=u->aux_status||skel_changed||ext_changed;
    int probe=u->icon_fallback_until&&t>=u->icon_fallback_until;
    int animate=busy&&!saved&&!(status&LIVE_ERROR)&&!u->icon_fallback_until&&phase!=u->icon_phase;
    int refresh=every&&t-u->last_present_us>=(uint64_t)every*1000u;
    if(atomic_load_explicit(&u->icon_blocked,memory_order_acquire))u->icon_retry=1u;
    /* V71.7-r28: Skip GUI-mutex liveness probes on unchanged idle ticks (recheck every ~16 polls
     * = ~80 ms) while running immediately on any state/animation/pose change or detach. */
    if(u->display.attached&&!changed&&!animate&&!refresh&&!probe&&!u->icon_retry&&
       skip_probe)return;
    if(u->display.attached&&!fx_native_display_is_current(&u->display)){u->not_current++;icon32_unlink_stale(u);return;}
    if(overlay_target_off(u)){u->target_lost++;icon32_unlink_stale(u);return;}
    if(u->display.attached&&!changed&&!animate&&!refresh&&!probe&&!u->icon_retry)return;
    if(u->display.attached&&((pose!=u->icon_pose&&(is_sq||is_ai||(u->icon_pose>>22u)||aux_st||u->aux_status))||(u->aux_status&&!aux_st))){hide(u);if(u->display.attached)return;}
    if(u->icon_retry&&t-u->last_present_us<ICON32_FRAME_US)return;
    /* Advance epoch even when a previous update left the gate disabled. */
    uint64_t epoch=(atomic_load_explicit(&u->gate,memory_order_acquire)&~UINT64_C(1))+2u;
    atomic_store_explicit(&u->gate,epoch,memory_order_release);
    /* Capture the new target before laying out or enabling a draw. A gated
     * first attach cannot publish a frame with the preceding viewport. */
    FxResult r=FX_OK;
    int freshly_attached=0;
    if(!u->display.attached) {
        if(!is_ai_panel) {
            if(!u->lv_settle_us){u->lv_settle_us=t;return;}
            if(t>=u->lv_settle_us&&(t-u->lv_settle_us)<UINT64_C(120000))return;
        }
        if(atomic_load_explicit(&u->display.readers,memory_order_acquire))return;
        if(!u->scene.count) {
            u->commands[0]=(FxSceneCommand){FX_SCENE_CLEAR,FX_SCENE_KEEP,0u,0u,0u,0u};
            u->scene.count=1u;
        }
        r=fx_native_display_attach_global(&u->display,&u->scene);
        if(r!=FX_OK) {
            u->last_present_us=t;u->present_fail++;u->icon_retry=1u;
            if(rt&&(u->present_fail<=8u||(u->present_fail&255u)==0u))
                live_log(&rt->stream,t,EV_ICON,status,((uint64_t)(uint32_t)r<<32)|u->display.error);
            return;
        }
        freshly_attached=1;
    }
    if(freshly_attached && !ai_panel) {
        uint32_t avw=u->display.viewport[2]-u->display.viewport[0];
        uint32_t avh=u->display.viewport[3]-u->display.viewport[1];
        if(avw && avh) {
            ext_st[0]=z8_mf_confirm_overlay_poll(avw,avh,&ext_st[1]);
        }
    }
    icon32_lock();
    if(atomic_load_explicit(&u->display.readers,memory_order_acquire)) {
        /* Skip: old bytes remain immutable. Old tickets cannot pass a new epoch. */
        atomic_store_explicit(&u->gate,epoch|1u,memory_order_release);
        icon32_unlock();return;
    }
    /* Gate has stayed closed since attach. Only our new base object receives
     * this callback; stock objects and the shared core keep their renderer. */
    *(uintptr_t *)(void *)(u->display.object+0x48u)=(uintptr_t)icon32_shoot_draw;
    if(probe)u->icon_fallback_until=0u;
    if(aux_st) {
        icon32_compose_aux(u,aux_st);
        u->aux_active=1u;
    } else {
        u->aux_active=0u;
        u->aux_backing=0u;
    }
    icon32_compose_skel(u,skel_st);
    icon32_compose_ext_layer(u,&u->ext_layers[0],ext_st[0],EXT_GUIDE_CAP,z8_mf_confirm_overlay_compose_guide);
    icon32_compose_ext_layer(u,&u->ext_layers[1],ext_st[1],EXT_SHARP_CAP,z8_mf_confirm_overlay_compose_sharp);
    icon32_compose(u,status,phase);u->display.error=0u;
    atomic_store_explicit(&u->gate,epoch|1u,memory_order_release);
    icon32_unlock(); /* present/attach acquire GUI exclusion themselves. */
    atomic_store_explicit(&u->submit_deferred,0u,memory_order_release);
    {
        r=fx_native_display_present(&u->display,&u->scene);
        /* Only an attached bitmap draw with a graphics error needs a label.
         * Menu/view transitions and temporarily occupied targets retry the bitmap. */
        if(u->display.error&&u->scene.data_bytes)u->icon_fallback_until=t+2000000u;
    }
    u->last_present_us=t;
    if(r==FX_OK&&!u->display.error) {
        uint32_t ext_erased=atomic_exchange_explicit(&u->ext_erased_mask,0u,memory_order_acq_rel);
        for(uint32_t li=0u;li<EXT_LAYER_COUNT;++li) {
            if(ext_erased & (1u<<li)) {
                u->ext_layers[li].has_prev=0u;
                u->ext_layers[li].need_erase=0u;
            }
        }
        if(atomic_exchange_explicit(&u->submit_deferred,0u,memory_order_acq_rel)) {
            /* Compositor blit was momentarily busy; retry cleanly without advancing
             * display_status or tripping the stale-attachment heal counter. */
            u->icon_retry=1u;
        } else {
            u->display_status=status;u->icon_save_error=saved;u->icon_phase=phase;u->icon_pose=pose;
            u->aux_status=aux_st;
            if(!atomic_load_explicit(&u->icon_blocked,memory_order_acquire)) {
                if(u->skel_active) {
                    u->skel_prev_rect[0]=u->skel_commands[1].x;
                    u->skel_prev_rect[1]=u->skel_commands[1].y;
                    u->skel_prev_rect[2]=u->skel_commands[1].glyph;
                    u->skel_prev_rect[3]=u->skel_commands[1].scale;
                    u->skel_has_prev=1u;
                    u->skel_need_erase=0u;
                    u->skel_status=skel_st;
                } else {
                    u->skel_has_prev=0u;
                    u->skel_need_erase=0u;
                    u->skel_status=0u;
                }
                for(uint32_t li=0u;li<EXT_LAYER_COUNT;++li) {
                    UiOverlayLayer *L=&u->ext_layers[li];
                    if(L->active) {
                        L->prev_rect[0]=L->commands[1].x;
                        L->prev_rect[1]=L->commands[1].y;
                        L->prev_rect[2]=L->commands[1].glyph;
                        L->prev_rect[3]=L->commands[1].scale;
                        L->has_prev=1u;
                        L->need_erase=0u;
                        L->status=ext_st[li];
                    } else {
                        L->has_prev=0u;
                        L->need_erase=0u;
                        L->status=0u;
                    }
                }
                u->icon_retry=0u;
            } else {
                u->icon_retry=1u;
            }
            u->icon_fail_streak=0u;u->presents++;if(refresh)u->refreshes++;
        }
    } else {
        atomic_store_explicit(&u->submit_deferred,0u,memory_order_release);
        u->present_fail++;u->icon_retry=1u;
        if(rt)live_log(&rt->stream,t,EV_ICON,status,u->display.error);
        /* Retry on the existing attachment; a persistent failure starts over. */
        if(++u->icon_fail_streak>=ICON32_HEAL_AFTER){u->icon_heals++;icon32_unlink_stale(u);}
    }
}
#define LIVE_GUI_WAKE_BIT UINT32_C(0x10000000) /* Bit 28: unused in GuiWcEv1 (in w19=0xFFBBFFFF) */
static inline uint64_t live_ui_now_us(void) {
    uint64_t t=0,f=0;
    __asm__ volatile("mrs %0,cntpct_el0; mrs %1,cntfrq_el0":"=r"(t),"=r"(f));
    return f?t/f*1000000u+(t%f)*1000000u/f:0u;
}

/* Non-blocking GuiWcEv1 poll that strips and clears LIVE_GUI_WAKE_BIT (Bit 28).
 * Stock 0x403dba70 (twai_flg -> 0x4017b1ec) stores the full unmasked flgptn word,
 * so Bit 28 would otherwise leak whenever it coincides with a real Nikon event. */
static inline uint32_t live_ui_poll_real(void *ev1,uint32_t real_mask) {
    uint32_t v=FN(0x403dba70,uint32_t (*)(void *,uint32_t,uint32_t))(ev1,real_mask,0u);
    if(v & LIVE_GUI_WAKE_BIT) {
        FN(0x403dba60,void (*)(void *,uint32_t))(ev1,LIVE_GUI_WAKE_BIT);
    }
    return v & ~LIVE_GUI_WAKE_BIT;
}
/* Hook on Nikon's Menu/Idle GuiWcEv1 non-blocking poll at 0x403ff520 (w25=0xFFBBFFFF):
 * mask Bit 28 out of both wait pattern and return value so our wakeup bit never
 * causes 0x403ff524 (tst w0, w25) to skip setting Bit 30 during view-6 exit. */
__attribute__((noinline,minsize))
uint32_t live_ui_gui_poll_mask_hook(void *ev1,uint32_t mask,uint32_t timeout_ms) {
    uint32_t v=FN(0x403dba70,uint32_t (*)(void *,uint32_t,uint32_t))(ev1,mask & ~LIVE_GUI_WAKE_BIT,timeout_ms);
    return v & ~LIVE_GUI_WAKE_BIT;
}

/* Hook on GuiTask's 5 top-of-loop GuiWcEv1 waits (bl 0x403dba70).
 * Runs deferred overlay compositor submits (0x403efed8) strictly ON GuiTask itself
 * when ZERO real Nikon GUI events are pending — never mid-row_draw, never between
 * Surface 0/1, never after an aborted clear, and never stalling gui_mutex. */
__attribute__((noinline,minsize))
uint32_t live_ui_gui_wait_hook(void *ev1,uint32_t mask,uint32_t timeout_ms) {
    UiState *u=ui();
    if(!u) return FN(0x403dba70,uint32_t (*)(void *,uint32_t,uint32_t))(ev1,mask,timeout_ms);
    uint32_t real_mask=mask & ~LIVE_GUI_WAKE_BIT;
    uint32_t cur_timeout=timeout_ms;
    uint64_t start_us=live_ui_now_us();
    atomic_store_explicit(&u->gui_wait_last_us,start_us,memory_order_release);
    atomic_store_explicit(&u->gui_in_wait,1u,memory_order_release);
    uint32_t ret=0u;
    uint32_t did_work=0u;
    for(uint32_t spins=0u;;++spins) {
        /* 1. Peek real Nikon events first (non-blocking, strips+clears Bit 28). If any
         *    real event is queued (including an aborted row_draw retry on 0x800011),
         *    return it immediately without compositing half-drawn Targets 0/1/2. */
        uint32_t real_now=live_ui_poll_real(ev1,real_mask);
        if(real_now!=0u) {
            ret=real_now;
            break;
        }
        /* 2. Zero pending Nikon events and GuiTask is at top of its main loop:
         *    Targets 0/1/2 are guaranteed complete. Flush any pending overlay submit
         *    directly on GuiTask with zero gui_mutex held (identical to stock). */
        if(atomic_exchange_explicit(&u->gui_submit_req,0u,memory_order_acq_rel)) {
            FN(0x403dba60,void (*)(void *,uint32_t))(ev1,LIVE_GUI_WAKE_BIT);
            if(live_ui_blit_idle()) {
                atomic_store_explicit(&u->submit_deferred,0u,memory_order_release);
                (void)FN(0x403efed8,uint64_t (*)(void *,uint32_t,uint32_t))(
                    (void *)(uintptr_t)UINT64_C(0x403efe74),3u,7u);
                if(FN(0x403efe74,uint32_t (*)(void))()!=0u) {
                    atomic_store_explicit(&u->gui_submit_req,1u,memory_order_release);
                    atomic_store_explicit(&u->submit_deferred,1u,memory_order_release);
                }
            } else {
                /* Re-arm without asserting Bit 28 so GuiTask sleeps cleanly; the worker
                 * drains submit_deferred once live_ui_blit_idle() clears. */
                atomic_store_explicit(&u->gui_submit_req,1u,memory_order_release);
                atomic_store_explicit(&u->submit_deferred,1u,memory_order_release);
            }
            did_work=1u;
            /* Immediately yield back to Nikon if a real event arrived during composite. */
            real_now=live_ui_poll_real(ev1,real_mask);
            if(real_now!=0u) {
                ret=real_now;
                break;
            }
        }
        /* 3. Always recompute remaining timeout from start_us + 0x403d7350() whenever
         *    we performed work or looped on a wake (prevents stale wakes from extending
         *    caller timeout caps such as pb_ui_wait_wrap's 16 ms playback tick). */
        if(spins>0u || did_work) {
            uint64_t now_us=live_ui_now_us();
            atomic_store_explicit(&u->gui_wait_last_us,now_us,memory_order_release);
            if(timeout_ms!=UINT32_MAX) {
                uint64_t elapsed_ms=(now_us>=start_us)?(now_us-start_us)/1000u:0u;
                if(elapsed_ms>=timeout_ms) {
                    ret=live_ui_poll_real(ev1,real_mask);
                    break;
                }
                uint32_t rem=timeout_ms-(uint32_t)elapsed_ms;
                uint32_t tbl_rem=FN(0x403d7350,uint32_t (*)(void))();
                cur_timeout=(tbl_rem<rem)?tbl_rem:rem;
            } else {
                cur_timeout=FN(0x403d7350,uint32_t (*)(void))();
            }
            if(cur_timeout==0u) {
                ret=live_ui_poll_real(ev1,real_mask);
                break;
            }
        }
        /* 4. Sleep in stock 0x403dba70 waiting on real_mask | LIVE_GUI_WAKE_BIT. */
        uint32_t got=FN(0x403dba70,uint32_t (*)(void *,uint32_t,uint32_t))(ev1,real_mask|LIVE_GUI_WAKE_BIT,cur_timeout);
        atomic_store_explicit(&u->gui_wait_last_us,live_ui_now_us(),memory_order_release);
        if(got & LIVE_GUI_WAKE_BIT) {
            FN(0x403dba60,void (*)(void *,uint32_t))(ev1,LIVE_GUI_WAKE_BIT);
        }
        /* Test strictly against real_mask (Bits 18/22 outside w19=0xFFBBFFFF can be
         * set in the full unmasked flgptn returned on a Bit 28 wakeup). */
        if((got & real_mask)!=0u) {
            ret=got & ~LIVE_GUI_WAKE_BIT;
            break;
        }
        if((got & LIVE_GUI_WAKE_BIT) && spins<8u) {
            continue;
        }
        ret=0u;
        break;
    }
    atomic_store_explicit(&u->gui_in_wait,0u,memory_order_release);
    atomic_store_explicit(&u->gui_wait_last_us,live_ui_now_us(),memory_order_release);
    return ret;
}

/* Delegate overlay compositor submits (0x403efed8) to GuiTask via GuiWcEv1 bit 28
 * whenever GuiTask is active in its top-level loop (always on pure LiveView 0x5D7
 * once hooked, and for 2 s after the last wait elsewhere), eliminating asynchronous
 * races with Targets 0/1/2 (clear-then-redraw & row_draw aborts) without ever holding
 * gui_mutex across 0x403efed8. */
__attribute__((noinline,minsize))
uint64_t live_ui_evf_submit(void *progress,uint32_t groups,uint32_t outputs) {
    UiState *u=ui();if(u)atomic_fetch_add_explicit(&u->evf_diag.submits,1u,memory_order_relaxed);
    if(!live_ui_blit_idle()) {
        if(u)atomic_store_explicit(&u->submit_deferred,1u,memory_order_release);
        return 0u;
    }
    if(u) {
        atomic_store_explicit(&u->submit_deferred,0u,memory_order_release);
        if(groups==3u && outputs==7u) {
            uint64_t now_us=live_ui_now_us();
            uint64_t last_us=atomic_load_explicit(&u->gui_wait_last_us,memory_order_acquire);
            int gui_active=atomic_load_explicit(&u->gui_in_wait,memory_order_acquire)!=0u ||
                           (last_us!=0u && (live_ui_pure_lv_page() ||
                            (now_us>=last_us && (now_us-last_us)<UINT64_C(2000000))));
            if(gui_active) {
                atomic_store_explicit(&u->gui_submit_req,1u,memory_order_release);
                void *ev1=FN(0x403db984,void *(*)(void))();
                if(ev1) FN(0x403dba50,void (*)(void *,uint32_t))(ev1,LIVE_GUI_WAKE_BIT);
                return 0u;
            }
        }
    }
    return FN(0x403efed8,uint64_t (*)(void *,uint32_t,uint32_t))(progress,groups,outputs);
}

static void overlay_poll_services(UiState *u) {
    if(atomic_load_explicit(&u->submit_deferred,memory_order_acquire)&&live_ui_blit_idle()) {
        const FxNativeDisplayProfile *p=&fx_native_display_profile;
        atomic_store_explicit(&u->submit_deferred,0u,memory_order_release);
        ICON32_VG(p,native_menu_compositor_submit,void (*)(void *,uint32_t,uint32_t))
            ((void *)(uintptr_t)p->native_menu_progress,3u,7u);
    }
    z8_nf_ptp_poll();
}
