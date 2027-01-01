/* SPDX-License-Identifier: GPL-3.0-only
 * Derived from s3lemming/z9-firmware-patch, commit 88a6f3e5195d7f38792dc8eddeb1526fde4096dc.
 * Z8 C3.11 adaptation: native interfaces, event IDs, state addresses and labels.
 * Experimental; complete native workflow qualification is performed separately.
 */
/* v13 Cxx: native C15 first50ms, other Cxx first40ms; original stop then finite remainder. Native imported PCM allocations are retained for the
 * entire guest lifetime. Upper callback registrations are reusable only after
 * the original final-notification consumer returns with both outputs idle.
 * That registration retirement does not grant a PCM/DMA reclamation fence.
 * Original SOD consumer owns stop/wait/restart; no native worker replacement.
 */
#include <stdint.h>
#include <stddef.h>
#include "z8_features.h"
#define FN(a,t) ((t)(uintptr_t)(a))
#define BYTES 288000u
#define SLOTS 64u
#define LIVE_PCM_LIMIT 262140u /* 65535 four-byte frames (~1.365 s at 48 kHz stereo 16-bit) */
#define BOOT_CXX_LOOP 1u
#define BOOT_CBURST_PULSE 2u
#define ARMED_CBURST_PULSE 5u
/* Loop-burst (CH / Cxx) repeat kinds, one per shutter-sound type A-E.
 * The native dispatcher 0x40F9CE60 gates this exact set with the bit mask
 * 0x2222040 (movz #0x2040 / movk #0x222 at 0x40F9CEAC); kinds 13/17/21/25
 * are the 40 ms terminal segments of types B/C/D/E. */
#define CXX_REPEAT(k) ((k)==6u||(k)==13u||(k)==17u||(k)==21u||(k)==25u)
#ifdef CARD_WAV_HOST_TEST
extern uint8_t card_wav_test_native_u8(uint64_t addr);
extern uint32_t card_wav_test_native_u32(uint64_t addr);
extern void card_wav_test_cxx_tail_call(const void *req);
extern void card_wav_test_notice_forward(uint32_t code, const void *data);
#define NATIVE_U8(a) card_wav_test_native_u8((uint64_t)(a))
#define NATIVE_U32(a) card_wav_test_native_u32((uint64_t)(a))
#else
#define NATIVE_U8(a) (*(volatile uint8_t *)(uintptr_t)(a))
#define NATIVE_U32(a) (*(volatile uint32_t *)(uintptr_t)(a))
#endif
extern int z8_media_live_shutter_is_wanted(void);
/* Custom PCM is published only after native card read, RIFF validation and close. */
typedef void (*notice_fn)(uint32_t,const void *);
extern const notice_fn callback_slots[SLOTS];
struct slot { uint32_t kind,accepted,completed,error,bootstrap; };
struct state {
 uint32_t magic,route,active,armed,kind,inputs,phase,tail;
 uint32_t busy,accepts,completes,errors,pcm_hooks,last_flags,result,stops;
 void *allocation;uint8_t *pcm;notice_fn notice;
 uint32_t current,used,api_replies,api_failures,rejects,stale,duplicates,reserved;
 struct slot slots[SLOTS];
 uint32_t cxx_pending,cxx_enabled,cxx_epoch,cxx_frames,cxx_submits,cxx_dropped,cxx_boots,cxx_stops;
 uint32_t cxx_bad_native,cxx_duplicates,cxx_pcm,last_sequence;
 uintptr_t last_metadata;
 uint8_t *silence;
 uint32_t cxx_waiting,cxx_wakes,cxx_natural_retire;
 uint32_t selected,pcm_bytes,selected_file;
 uint32_t cxx_release,cxx_tail_pending,cxx_tail_active,cxx_loop_bytes,cxx_tail_bytes,cxx_tail_requests;
 /* Live Photo: keep the custom PCM armed while preserving the stock callback. */
 uint32_t live_pending,live_saved_bytes;
 /* c-burst: Cxx burst entered full-buffer single-shot pulse phase. */
 uint32_t cburst_full;
};
static struct state g_card_wav_state;
#define P (&g_card_wav_state)
void m2_composite(void);
static void cxx_tail_request(void);
extern void m2_restore_for_audio(void);
_Static_assert(sizeof(struct state)<=1536,"adapter must end before v09 picker at A04E3D600");
/* Live Photo keeps the stock DONE callback (0x40F9D194) in args[3] so
 * live_shutter_dispatch takes over.  Live Photo then forwards its two native
 * notifications to that stock callback; this hook retires the card-WAV slot
 * without re-forwarding to p->notice (the original callback is replayed by
 * card_wav_done_hook in hooks.S). */
static void m2_live_done(uint32_t code,const void *data){
 struct state *p=P;uint32_t slot=p->current?p->current-1u:0u;
 if(slot>=p->used||!data)return;
 const uint32_t *w=data;struct slot *s=&p->slots[slot];
 if(w[0]!=s->kind){p->errors++;return;}
 if(code==0x4102004u){
  if(!s->accepted){s->accepted=1;s->error=w[1];p->accepts++;
   if(w[1]){p->rejects++;p->active=p->armed=0;p->route=0;}
  }
 }else if(code==0x4102005u){
  if(!s->completed){s->completed=1;s->error|=w[1];p->completes++;}
  p->active=p->armed=0;p->route=0;
  /* No card-WAV callback registration was installed for this live request. */
  s->completed=2;
  p->live_pending=0;
  if(p->live_saved_bytes){p->pcm_bytes=p->live_saved_bytes;p->live_saved_bytes=0;}
 }
}
void m2_live_done_check(uint32_t code,const void *data){
 if(P->live_pending)m2_live_done(code,data);
}
/* Called by live_shutter_buffer (live-photo) on the private Live shutter path.
 * While a card-WAV Live ticket is pending, swap only the descriptor's PCM
 * pointer and length to the active custom WAV. */
uint32_t card_wav_live_buffer_hook(void *p){
 if(z8_system_state()!=Z8_SYSTEM_READY)return 0u;
 struct state *s=P;
 if(p&&s->live_pending){
  uint32_t bytes=s->live_saved_bytes?s->live_saved_bytes:s->pcm_bytes;
  if(bytes>LIVE_PCM_LIMIT)bytes=LIVE_PCM_LIMIT;
  if(s->pcm&&bytes){*(uintptr_t *)p=(uintptr_t)s->pcm;*(uint32_t *)((uint8_t *)p+8)=bytes;return 1u;}
 }
 return 0u;
}
static uint32_t cburst_pulse_bytes(const struct state *p){
 uint32_t pulse=p->cxx_loop_bytes?p->cxx_loop_bytes:7680u;
 if(pulse>p->pcm_bytes)pulse=p->pcm_bytes;
 return pulse;
}
/* Called via core (z8_media_cburst_sound_notify) when c-burst switches a Cxx
 * burst into full-buffer single-shot pulses (state != 0, before fw_sound_stop)
 * and when BURST_PHASE != 0 resets the burst (state == 0). */
void card_wav_cburst_notify(uint32_t state){
 if(z8_system_state()!=Z8_SYSTEM_READY)return;
 __atomic_store_n(&P->cburst_full,state?1u:0u,__ATOMIC_RELEASE);
}
void m2_notice_slot(uint32_t slot,uint32_t code,const void *data) {
 struct state *p=P;
 if(slot>=p->used || !data || (code!=0x4102004u && code!=0x4102005u))return;
 const uint32_t *w=data;struct slot *s=&p->slots[slot];
 if(w[0]!=s->kind){p->errors++;return;}
 if(code==0x4102004u) {
  if(s->accepted){p->duplicates++;return;}
  s->accepted=1;s->error=w[1];p->accepts++;
  if(w[1]){p->rejects++;if(p->current==slot+1){p->active=p->armed=0;p->cxx_enabled=p->cxx_tail_pending=p->cxx_tail_active=0;p->route=0;}}
 } else {
  if(s->completed){p->duplicates++;return;}
  s->completed=1;s->error|=w[1];p->completes++;
  if(p->current==slot+1)p->active=p->armed=0;else {p->stale++;return;}
 }
 /* Preserve each original camera notification once. No token is claimed in
  * its payload; identity comes from the immutable callback registration. */
#ifdef CARD_WAV_HOST_TEST
 if(p->notice)card_wav_test_notice_forward(code,data);
#else
 if(p->notice)p->notice(code,data);
#endif
 if(code==0x4102005u && p->current==slot+1){
  if(s->bootstrap==BOOT_CXX_LOOP){
   uint32_t cbf=__atomic_load_n(&p->cburst_full,__ATOMIC_ACQUIRE);
   uint32_t rel=__atomic_load_n(&p->cxx_release,__ATOMIC_ACQUIRE);
   if(rel && !w[1] && !NATIVE_U8(0xa03bc7009ULL) && !NATIVE_U32(0xa03bc7010ULL)){
    if(p->cxx_tail_bytes){p->cxx_tail_pending=1;cxx_tail_request();}
    else{p->cxx_enabled=0;p->route=0;}
   }else{
    p->cxx_enabled=0;p->cxx_tail_pending=0;p->route=0;
    if(!rel && !cbf)p->errors++;
   }
  }else if(s->bootstrap==BOOT_CBURST_PULSE){
   p->route=0;
  }else if(p->cxx_tail_active){p->cxx_tail_active=0;p->cxx_enabled=0;p->route=0;}
 }

}
/* Runs at original final-notification return sites 40E395B0/40E39728,
 * after the original callback invocation (40E395AC/40E39724). Upper request
 * state and both output pending states must be zero. Only callbacks already
 * completed in that serialized native worker can retire. No PCM is freed. */
void m2_notice_retired(void){
 if(NATIVE_U32(0xa038feb74ULL) || NATIVE_U32(0xa038feb78ULL) || NATIVE_U32(0xa038febb4ULL))return;
 struct state *p=P;
 for(uint32_t i=0;i<p->used;i++)if(p->slots[i].completed==1)
  __atomic_store_n(&p->slots[i].completed,2,__ATOMIC_RELEASE);
}
uint32_t m2_api(uint64_t *args) {
 if(z8_system_state()!=Z8_SYSTEM_READY)return 0u;
 struct state *p=P;uint64_t caller=args[8];
 if(args[3]==0x40f9d194u && !p->selected)m2_restore_for_audio();
 if(p->selected && !p->used && !p->cxx_enabled && ((caller==0x40e314a8u && CXX_REPEAT(args[0]))||(caller==0x40e31514u && args[0]==0)))p->cxx_pending=1;

 if(args[3]!=0x40f9d194u || !p->selected || !p->pcm || !p->pcm_bytes)return 0;
 uint32_t bootstrap=p->cxx_pending && args[1]==0 &&
  ((caller==0x40e314a8u && CXX_REPEAT(args[0])) || (caller==0x40e31514u && args[0]==0));
 if(bootstrap && NATIVE_U8(0xa03bc7009ULL)>1) {
  p->cxx_bad_native++;p->cxx_pending=0;return 0;
 }
 if(!bootstrap && !((caller==0x40e31308u && args[0]==1 && args[1]==1) ||
      (caller==0x40e314a8u && args[0]==0 && args[1]==0)))return 0;
 p->magic=0x4d325313u;p->route=1;
 if(p->active){p->busy++;p->rejects++;return 1;}
 /* A live ticket whose completion never reached card_wav_done_hook must not
  * leak into the next ordinary request.  active==0 here proves the prior
  * native request is no longer running. */
 if(p->live_pending){p->live_pending=0;if(p->live_saved_bytes){p->pcm_bytes=p->live_saved_bytes;p->live_saved_bytes=0;}}
 uint32_t live=0;uint32_t slot;
 if(p->used<SLOTS)slot=p->used++;
 else{
  for(slot=0;slot<SLOTS;slot++)if(__atomic_load_n(&p->slots[slot].completed,__ATOMIC_ACQUIRE)==2)break;
  if(slot==SLOTS){p->rejects++;return 1;}p->reserved++;
 }
 struct slot *s=&p->slots[slot];s->kind=(uint32_t)args[0];s->accepted=s->completed=s->error=s->bootstrap=0;
 p->inputs++;args[10]=p->inputs;
 p->notice=(notice_fn)(uintptr_t)args[3];p->route=1;
 p->slots[slot].bootstrap=bootstrap;
 p->current=slot+1;p->kind=(uint32_t)args[0];p->active=1;p->armed=bootstrap?3:1;
 if(bootstrap){
  p->route=2;p->cxx_pending=0;p->cxx_enabled=1;p->cxx_boots++;p->cxx_release=0;
  p->cxx_tail_pending=p->cxx_tail_active=0;
  uint32_t prefix_limit=caller==0x40e31514u?9600u:7680u;
  p->cxx_loop_bytes=p->pcm_bytes<prefix_limit?p->pcm_bytes:prefix_limit;
  p->cxx_tail_bytes=p->pcm_bytes-p->cxx_loop_bytes;args[1]=0;
  /* Extended C15 uses a cycle budget measured above this PCM hook against
   * the original 50ms resource. Retain its native interval; compensate a
   * shorter custom prefix so output duration plus wait keeps that budget.
   * Other Cxx arrive with zero budget and use a prefix of at most 40ms. */
  if(args[2])args[2]=(uint32_t)args[2]+50u-p->cxx_loop_bytes/192u;
 }else{
  uint32_t tail_req=p->cxx_tail_pending&&caller==0x40e314a8u&&args[0]==0&&args[1]==0;
  uint32_t cburst_pulse=!tail_req&&!p->cxx_tail_active&&__atomic_load_n(&p->cburst_full,__ATOMIC_ACQUIRE)&&
   caller==0x40e31308u&&args[0]==1&&args[1]==1;
  live=!p->cxx_enabled&&!p->cxx_tail_pending&&!p->cxx_tail_active&&!cburst_pulse&&z8_media_live_shutter_is_wanted();
  uint32_t bytes=p->pcm_bytes;
  if(tail_req){p->cxx_tail_pending=0;p->cxx_tail_active=1;bytes=p->cxx_tail_bytes;p->cxx_tail_requests++;}
  else if(cburst_pulse){s->bootstrap=BOOT_CBURST_PULSE;p->armed=ARMED_CBURST_PULSE;bytes=cburst_pulse_bytes(p);}
  if(live){
   /* Live Photo dispatch only takes over a one-segment request.  Keep
    * the frame count in that native shape and cap the custom PCM at
    * 65535 four-byte frames (1.365 s at 48 kHz stereo 16-bit). */
   p->live_pending=1;p->live_saved_bytes=p->pcm_bytes;
   if(bytes>LIVE_PCM_LIMIT)bytes=LIVE_PCM_LIMIT;
   p->pcm_bytes=bytes;args[1]=1;
  }else{
   args[1]=bytes/4u>65535u?2u:1u;
  }
 }
 if(!live)args[3]=(uintptr_t)callback_slots[slot];return 0;
}
void m2_api_result(uint64_t *args) {
 struct state *p=P;uint32_t slot;
 for(slot=0;slot<p->used;slot++)if(args[3]==(uintptr_t)callback_slots[slot])break;
 if(slot==p->used || args[10]!=p->inputs)return;
 p->api_replies++;
 if(!(args[9]&1u)) {
  p->api_failures++;p->rejects++;
  if(p->current==slot+1){p->active=p->armed=0;p->cxx_enabled=p->cxx_tail_pending=p->cxx_tail_active=0;p->route=0;}
 }
}
void m2_pcm(uint64_t *args) {
 if(z8_system_state()!=Z8_SYSTEM_READY)return;
 struct state *p=P;
 if(p->active && p->route==2 && (p->armed==3 || p->armed==4)) {
  if(args[1] && args[2] && args[1]<=9600 && args[2]<=9600/args[1]) {
   args[0]=(uintptr_t)p->pcm;args[2]=1;args[1]=p->cxx_loop_bytes;p->armed=4;p->cxx_pcm++;
  } else p->errors++;
  return;
 }
 if(!p->active || (p->armed!=1 && p->armed!=ARMED_CBURST_PULSE) || args[1]!=(p->kind?4800u:9600u))return;
 if(p->armed==ARMED_CBURST_PULSE){
  uint32_t bytes=cburst_pulse_bytes(p);
  p->armed=2;args[0]=(uintptr_t)p->pcm;args[2]=1u;args[1]=bytes;p->pcm_hooks++;
  return;
 }
 uint32_t bytes=p->cxx_tail_active?p->cxx_tail_bytes:p->pcm_bytes;
 p->armed=2;args[0]=(uintptr_t)(p->pcm+(p->cxx_tail_active?p->cxx_loop_bytes:0));args[2]=bytes/4u>65535u?2u:1u;args[1]=bytes/args[2];p->pcm_hooks++;
}
uint32_t m2_flags(uint32_t flags) {
 if(z8_system_state()!=Z8_SYSTEM_READY)return 0u;
 struct state *p=P;p->last_flags=flags;
 if(flags&~7u)return 0;
 if(flags&1u)p->stops++;
 if(flags&2u){
  if(p->route==2 && p->active){
   p->cxx_waiting=1;FN(0x40f9d09c,void(*)(void))();return 1;
  }
  p->route=0;return 0;
 }
 if(p->route && (flags&4u)) {
  /* Combined stop+phase must retain explicit native stop, without kind2. */
  if(flags&1u)FN(0x40f9d09c,void(*)(void))();
  p->phase++;return 1;
 }
 return 0;
}
uint32_t m2_terminal(uintptr_t caller){
 if(z8_system_state()!=Z8_SYSTEM_READY)return 0u;
 /* 0x40F80EAC (->0x40F80EB0) starts Cxx continuous sound immediately;
  * 0x40F80BFC (->0x40F80C00) is its SOUND_LATE-deferred counterpart. */
 if(caller==0x40f80eb0u || caller==0x40f80c00u){m2_composite();return 0;}
 if(P->route){P->tail++;return 1;}return 0;
}
uint32_t m2_fast_timer(uintptr_t timer) {
 if(z8_system_state()!=Z8_SYSTEM_READY)return 0u;
 if(timer==0xa03bc6fc0ULL && P->route && P->kind==0 && P->active){P->result++;return 1;}
 return 0;
}
void m2_composite(void) {
 if(z8_system_state()!=Z8_SYSTEM_READY)return;
 struct state *p=P;
 __atomic_store_n(&p->cburst_full,0u,__ATOMIC_RELEASE);
 p->route=0;p->cxx_pending=p->selected;p->cxx_enabled=0;p->cxx_epoch++;
 p->last_metadata=0;p->last_sequence=0;
}
void m2_seq_end(void) {
 if(z8_system_state()!=Z8_SYSTEM_READY)return;
 struct state *p=P;
 if(p->cxx_enabled && !__atomic_load_n(&p->cxx_release,__ATOMIC_ACQUIRE)){
  __atomic_store_n(&p->cxx_release,1u,__ATOMIC_RELEASE);
  p->cxx_stops++;
 }
 __atomic_store_n(&p->cburst_full,0u,__ATOMIC_RELEASE);
 /* Runs at 0x40F9D06C: the capture-teardown routines (0x40F746F8/0x40F78294)
  * clear the burst-sequence flag 0xA03BC7014 here and nowhere else. The
  * frame-level stop at 0x40F9D00C is NOT the sequence end - it also fires
  * mid-burst in H20 - so it must not release the tail. */
}
static void cxx_tail_request(void){
 struct { uint32_t control0,control1;uint64_t control2,timestamp; } request={192,1536,1,0};
#ifdef CARD_WAV_HOST_TEST
 card_wav_test_cxx_tail_call(&request);
#else
 FN(0x40c7c778,void(*)(uint64_t *))(&request.timestamp);
 FN(0x40f9cccc,void(*)(const void *))(&request);
#endif
}

int m2_bind_file(uint8_t *pcm,uint32_t bytes,uint32_t file){
 struct state *p=P;
 if(!pcm || !bytes || bytes>BYTES || bytes%192u || p->active || p->armed || p->cxx_enabled || p->cxx_tail_pending)return 1;
 p->pcm=pcm;p->pcm_bytes=bytes;p->selected_file=file;p->route=0;
 p->cxx_loop_bytes=0;p->cxx_tail_bytes=0;
 __atomic_store_n(&p->cburst_full,0u,__ATOMIC_RELEASE);
 __atomic_store_n(&p->selected,1,__ATOMIC_RELEASE);return 0;
}
int m2_native_selection(void){
 struct state *p=P;if(p->active || p->armed || p->cxx_enabled || p->cxx_tail_pending)return 1;
 p->selected=0;p->route=0;p->cxx_pending=0;
 __atomic_store_n(&p->cburst_full,0u,__ATOMIC_RELEASE);return 0;
}
#ifdef CARD_WAV_HOST_TEST
void card_wav_test_get_state(uint32_t *route,uint32_t *active,uint32_t *errors,uint32_t *cxx_enabled,uint32_t *cburst_full){
 struct state *p=P;
 if(route)*route=p->route;
 if(active)*active=p->active;
 if(errors)*errors=p->errors;
 if(cxx_enabled)*cxx_enabled=p->cxx_enabled;
 if(cburst_full)*cburst_full=__atomic_load_n(&p->cburst_full,__ATOMIC_ACQUIRE);
}
#endif
uint32_t m2_custom_selected(void){
 if(z8_system_state()!=Z8_SYSTEM_READY)return 0u;
 return __atomic_load_n(&P->selected,__ATOMIC_ACQUIRE);
}
