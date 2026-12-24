#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Live Photo custom-WAV source overlay for the external z8-card-wav tree.

This is the same two-part Live Photo fix that was validated on the z8x D6
04.71 build, adapted to the current upstream z8-card-wav source:

1. While Live Photo's ``wanted()`` gate is true, keep the stock shutter
   callback (``0x40F9D194``) so Live Photo accepts and owns the request, but
   still arm the card-WAV PCM state (one segment, <= 65,535 four-byte frames).
2. Redirect the stock SFX buffer getter call at ``0x40E33838``'s replacement
   call site (``0x40E35138``) to ``m2_live_buffer_gate`` and swap only that
   live descriptor's PCM pointer/length while a card-WAV Live ticket is
   pending.

The external checkout is copied to a temporary build tree before this source
patch is applied, so the user's checkout is never modified.  The D9 and D6
live_photo routines share the same z8x addresses; the helper still verifies
the exact hook preimages before patching the built MAIN.
"""
from __future__ import annotations

import hashlib
import json
import struct
from pathlib import Path

DONE_VA = 0x40F9D194
DONE_PROLOGUE = 0xA9BF7BF3  # stp x19,x30,[sp,#-0x10]! in stock C3.11/C4.71
LIVE_BUFFER_SITE = 0x40E35138
LIVE_BUFFER_TARGET = 0x4019F224
LIVE_PCM_LIMIT = 262140  # 65535 four-byte frames; Live dispatch accepts 1 segment
BASE = 0x40160000


def _sha(b: bytes | bytearray) -> str:
    return hashlib.sha256(bytes(b)).hexdigest()


def _replace_once(text: str, old: str, new: str, name: str) -> str:
    if text.count(old) != 1:
        raise SystemExit(f'card-WAV live-fix anchor {name!r} matched {text.count(old)} times')
    return text.replace(old, new, 1)


def _branch_word(pc: int, target: int) -> int:
    delta = target - pc
    if delta % 4 or not -(1 << 27) <= delta < (1 << 27):
        raise SystemExit(f'card-WAV live branch out of range: {pc:#x} -> {target:#x}')
    return 0x14000000 | ((delta // 4) & 0x3FFFFFF)


def _branch_target(word: int, pc: int) -> int | None:
    if (word >> 26) not in (0x05, 0x25):
        return None
    imm = word & 0x03FFFFFF
    if imm & 0x02000000:
        imm -= 0x04000000
    return pc + imm * 4


def patch_source(root: Path) -> None:
    """Apply the Live Photo source overlay to a copied card-WAV checkout."""
    z8 = root / 'z8cardwav'
    adapter = z8 / 'firmware' / 'adapter.c'
    text = adapter.read_text(encoding='utf-8')

    text = _replace_once(
        text,
        ' uint32_t cxx_release,cxx_tail_pending,cxx_tail_active,cxx_loop_bytes,cxx_tail_bytes,cxx_tail_requests;\n};',
        ' uint32_t cxx_release,cxx_tail_pending,cxx_tail_active,cxx_loop_bytes,cxx_tail_bytes,cxx_tail_requests;\n'
        ' /* Live Photo: keep the custom PCM armed while preserving the stock callback. */\n'
        ' uint32_t live_pending,live_saved_bytes;\n};',
        'state fields',
    )

    live_code = r'''
/* Live Photo (z8x): runtime() validates the live-runtime magic/size and
 * wanted() is the same gate live_shutter_dispatch uses.  Only this z8x build
 * calls these stock addresses. */
static int m2_live_wanted(void){
 void *r=FN(0x4019f020u,void *(*)(void))();
 return r&&FN(0x4019fb0cu,int(*)(void *))(r);
}
/* Live keeps the stock DONE callback in args[3] so live_shutter_dispatch takes
 * over.  Live Photo then forwards its two native notifications to that stock
 * callback; this hook retires the card-WAV slot without re-forwarding to
 * p->notice (the original callback is replayed below). */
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
 }else return;
}
/* Replay the stock callback after the hook.  The stock entry is a B to
 * m2_done_hook; the original prologue is the exact instruction saved below. */
__attribute__((naked,noinline,used)) static void m2_done_original(uint32_t code,const void *data){
 __asm__ volatile("stp x19, x30, [sp, #-0x10]!\n"
                  "movz x16, #0xd198\n"
                  "movk x16, #0x40f9, lsl #16\n"
                  "br x16\n");
}
__attribute__((used)) void m2_done_hook(uint32_t code,const void *data){
 struct state *p=P;
 if(p->live_pending)m2_live_done(code,data);
 m2_done_original(code,data);
}
/* The stock SFX path chooses stock Type A PCM before the Live buffer hook.
 * live_photo replaces 0x40E33838 with live_shutter_buffer at 0x40E35138, so it
 * never reaches card-WAV's m2_pcm.  While a card-WAV Live ticket is pending,
 * replace only the descriptor's PCM pointer/length; otherwise call the
 * original live_shutter_buffer unchanged. */
__attribute__((used,noinline)) uint32_t m2_live_buffer_gate(void *p){
 struct state *s=P;
 if(p&&s->live_pending){
  uint32_t bytes=s->live_saved_bytes?s->live_saved_bytes:s->pcm_bytes;
  if(s->pcm&&bytes){*(uintptr_t*)p=(uintptr_t)s->pcm;*(uint32_t*)((uint8_t*)p+8)=bytes;}
 }
 return FN(0x4019f224u,uint32_t(*)(void*))(p);
}
'''
    anchor = 'void m2_notice_slot(uint32_t slot,uint32_t code,const void *data) {'
    text = _replace_once(text, anchor, live_code + '\n' + anchor, 'live helpers')

    text = _replace_once(
        text,
        ' p->magic=0x4d325313u;p->route=1;\n'
        ' if(p->active){p->busy++;p->rejects++;return 1;}\n'
        ' uint32_t slot;',
        ' p->magic=0x4d325313u;p->route=1;\n'
        ' if(p->active){p->busy++;p->rejects++;return 1;}\n'
        ' /* A live ticket whose completion never reached m2_done_hook must not\n'
        '  * leak into the next ordinary request.  active==0 here proves the prior\n'
        '  * native request is no longer running. */\n'
        ' if(p->live_pending){p->live_pending=0;if(p->live_saved_bytes){p->pcm_bytes=p->live_saved_bytes;p->live_saved_bytes=0;}}\n'
        ' uint32_t live=0;uint32_t slot;',
        'state reset/live variable',
    )

    text = _replace_once(
        text,
        ' }else{\n'
        '  uint32_t bytes=p->pcm_bytes;\n'
        '  if(p->cxx_tail_pending){p->cxx_tail_pending=0;p->cxx_tail_active=1;bytes=p->cxx_tail_bytes;p->cxx_tail_requests++;}\n'
        '  args[1]=bytes/4u>65535u?2u:1u;\n'
        ' }\n'
        ' args[3]=(uintptr_t)callback_slots[slot];return 0;',
        ' }else{\n'
        '  live=!p->cxx_enabled&&!p->cxx_tail_pending&&!p->cxx_tail_active&&m2_live_wanted();\n'
        '  uint32_t bytes=p->pcm_bytes;\n'
        '  if(p->cxx_tail_pending){p->cxx_tail_pending=0;p->cxx_tail_active=1;bytes=p->cxx_tail_bytes;p->cxx_tail_requests++;}\n'
        '  if(live){\n'
        '   /* Live Photo dispatch only takes over a one-segment request.  Keep\n'
        '    * the frame count in that native shape and cap the custom PCM at\n'
        '    * 65535 four-byte frames (1.365 s at 48 kHz stereo 16-bit). */\n'
        '   p->live_pending=1;p->live_saved_bytes=p->pcm_bytes;\n'
        '   if(bytes>262140u)bytes=262140u;\n'
        '   p->pcm_bytes=bytes;args[1]=1;\n'
        '  }else{\n'
        '   args[1]=bytes/4u>65535u?2u:1u;\n'
        '  }\n'
        ' }\n'
        ' if(!live)args[3]=(uintptr_t)callback_slots[slot];return 0;',
        'm2_api live request',
    )

    adapter.write_text(text, encoding='utf-8')

    # The upstream builder checks the adapted file hashes before compiling.
    prov_path = z8 / 'source-provenance.json'
    prov = json.loads(prov_path.read_text(encoding='utf-8'))
    prov['files']['adapter.c']['adapted_sha256'] = _sha(text.encode('utf-8'))
    prov_path.write_text(json.dumps(prov, indent=2) + '\n', encoding='utf-8')


def apply_main_hooks(eg: bytearray, symbols: dict[str, int]) -> dict:
    """Install the two extra main-image hooks and return a report fragment."""
    for symbol in ('m2_done_hook', 'm2_live_buffer_gate'):
        if symbol not in symbols:
            raise SystemExit(f'card-WAV Live Photo symbol missing: {symbol}')
    done_off = DONE_VA - BASE
    done_before = struct.unpack_from('<I', eg, done_off)[0]
    if done_before != DONE_PROLOGUE:
        raise SystemExit(f'unexpected stock DONE prologue at {DONE_VA:#x}: {done_before:#010x}')
    live_off = LIVE_BUFFER_SITE - BASE
    live_before = struct.unpack_from('<I', eg, live_off)[0]
    if _branch_target(live_before, LIVE_BUFFER_SITE) != LIVE_BUFFER_TARGET:
        raise SystemExit('stock live shutter buffer callsite target changed')
    if (live_before & 0xFC000000) != 0x94000000:
        raise SystemExit('stock live shutter buffer callsite is not BL')

    done_word = _branch_word(DONE_VA, symbols['m2_done_hook'])
    live_word = (live_before & 0xFC000000) | (
        ((symbols['m2_live_buffer_gate'] - LIVE_BUFFER_SITE) // 4) & 0x03FFFFFF)
    struct.pack_into('<I', eg, done_off, done_word)
    struct.pack_into('<I', eg, live_off, live_word)
    if _branch_target(struct.unpack_from('<I', eg, done_off)[0], DONE_VA) != symbols['m2_done_hook']:
        raise SystemExit('DONE hook verification failed')
    if _branch_target(struct.unpack_from('<I', eg, live_off)[0], LIVE_BUFFER_SITE) != symbols['m2_live_buffer_gate']:
        raise SystemExit('live shutter buffer hook verification failed')
    return {
        'live_done_hook_va': hex(symbols['m2_done_hook']),
        'live_done_site': hex(DONE_VA),
        'live_buffer_gate_va': hex(symbols['m2_live_buffer_gate']),
        'live_buffer_site': hex(LIVE_BUFFER_SITE),
        'live_pcm_limit_bytes': LIVE_PCM_LIMIT,
        'live_wanted_runtime_va': hex(0x4019F020),
        'live_wanted_va': hex(0x4019FB0C),
        'live_buffer_target_va': hex(LIVE_BUFFER_TARGET),
    }
