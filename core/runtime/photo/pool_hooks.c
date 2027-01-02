/* SPDX-License-Identifier: GPL-3.0-only */
/* Stock layout transition adapters shared by capture and still processing. */
#include <stdint.h>
#define FN(a,t) ((t)(uintptr_t)(a))
extern void live_handoff_if_pool(uint32_t tag);
extern void live_handoff_photo_pb(uint32_t tag);
extern void filmsim_runtime_release_idle_arenas(void);

/* v69/v71.3/v71.7-r17/C4.67 HangFix Layer 1 + 1B:
 * - Photo -> Playback (new_layout == 0 && new_sub != 0): ZERO-FREEZE live_handoff_photo_pb()!
 * - Photo -> Movie (new_layout != 0, BE_LV == 0): full hard suspend returning 100% Class 0x24. */
__attribute__((section(".live_extra"),minsize,noinline))
uint32_t live_layout_switch_wrap(const void *req) {
 /* Return idle fixed NFSP arenas before any stock layout switch. Menu ->
  * Playback can bypass the Photo->Playback sub==0 handoff while the stock
  * carve still needs the same Class 0x24 contiguous headroom. */
 if(req) filmsim_runtime_release_idle_arenas();
 if(req && *(volatile uint32_t *)(uintptr_t)UINT64_C(0xa03f31a68)==0u) {
  uint32_t new_layout=*(const uint32_t *)req;
  uint8_t new_sub=((const uint8_t *)req)[4];
  uint8_t cur_sub=*(volatile uint8_t *)(uintptr_t)UINT64_C(0xa03f31a6c);
  if(new_layout==0u && new_sub!=0u && cur_sub==0u)
   live_handoff_photo_pb(0xf9u);
  else if(new_layout!=0u && *(volatile uint32_t *)(uintptr_t)UINT64_C(0xa03b71788)==0u)
   live_handoff_if_pool(0xfeu);
 }
 return FN(0x410463e4,uint32_t (*)(const void *))(req);
}
/* v71.5/v71.7-r17/C4.67 HangFix Layer 1C: 0x40f81680 (BL 0x41046ef8 -> 0x41045e08) carves 647.55 MiB
 * subpools 0x5a..0x5f directly from Class 0x24 while Async HDF holds >= 768 MiB contiguous reserve.
 * Uses zero-freeze live_handoff_photo_pb() so Playback opens immediately after bursts! */
uint32_t live_subpool_carve_wrap(void);
__attribute__((noinline,minsize))
uint32_t live_subpool_carve_wrap(void) {
 filmsim_runtime_release_idle_arenas();
 if(*(volatile uint32_t *)(uintptr_t)UINT64_C(0xa03f31a68)==0u &&
    *(volatile uint8_t *)(uintptr_t)UINT64_C(0xa03f31a6c)==0u)
  live_handoff_photo_pb(0xfbu);
 return FN(0x41046ef8,uint32_t (*)(void))();
}
/* v71.5 PB Bounce Fix (Mechanism B): while already in Photo Playback (view=2,
 * owner=1) and pb_state0 is still blocked waiting for PhotoDevelop/DCF before
 * any playback page has mounted (0x403dbdb4() == NULL), swallow KEY_PLAYBACK on
 * arbiter slot 0x2b (0x42ac31b8 -> 0x403917e8) so pressing Playback immediately
 * after shutter (Image Review ON or double-press) does not cancel Playback and
 * bounce back to Shooting LV. Half-press shutter uses a separate arbiter slot
 * and remains instant. */
uint32_t live_pb_arbiter_exit_wrap(void *ctx);
__attribute__((noinline,minsize))
uint32_t live_pb_arbiter_exit_wrap(void *ctx) {
 uintptr_t v=*(volatile uintptr_t *)(uintptr_t)UINT64_C(0xa032280c8);
 if(!(v&7u) && v>=UINT64_C(0xa00000000) && v<=UINT64_C(0xa40000000)-0x110u &&
    *(volatile uint32_t *)(v+0x54u)==2u && *(volatile uint32_t *)(v+0xd0u)==1u &&
    !FN(0x403dbdb4,uintptr_t (*)(void))())
  return 0u;
 return FN(0x403917e8,uint32_t (*)(void *))(ctx);
}
/* v69 HangFix Layer 2A: MOVS playback buffer allocator (0x40711da4 -> 0x4104d264,
 * immediately before 0x40711da8 0x41046f84->0x41047014 & 0x40711db8 0x410463e4). */
__attribute__((section(".live_extra"),minsize,noinline))
void live_movs_alloc_wrap(void *out) {
 live_handoff_if_pool(0xfdu);
 FN(0x4104d264,void (*)(void *))(out);
}
/* v69 HangFix Layer 2B: ProRes HW bring-up entry (0x40cb0f34, REC & PB). */
__attribute__((section(".live_extra"),minsize,noinline))
void live_prores_bringup_notify(void) { live_handoff_if_pool(0xfcu); }
