// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "film.h"
#include <stdatomic.h>

enum { NA_QUICK=5, NA_SAVE=0, NA_AUTO=1, NA_SPOT=2, NA_METER=3 };
enum { NA_IDLE=0, NA_WAIT, NA_RETRY, NA_NO_BASE, NA_SHAKE, NA_TIMED_OUT,
       NA_NO_MEMORY, NA_NO_METER, NA_ACCEPTED, NA_CANCELLED, NA_SELECT_ERROR,
       NA_NEED_PREVIEW, NA_NEED_MODE, NA_BUSY, NA_UNDO_EMPTY, NA_APPLIED,
       NA_NO_PHOTO, NA_BAD_PHOTO, NA_WRONG, NA_FULL, NA_SAVED, NA_WRITE_ERROR };
enum { NA_WINDOW_MS=30000, NA_MAX_RECENT=48 };
typedef struct {
    // One atomic command: ticket:32, quick:1, serial:9, index:6, phase:8, count:6, kind:2.
    _Atomic uint64_t request;
    _Atomic unsigned result; // DCF number of the selected photo, published on success
    // Worker only, released on completion, cancellation, standby and card change.
    struct NaScan *scan;
    uint64_t current;
    // GUI only
    uint64_t epoch;
    Negative rolls[NEG_ROLLS], undo, pending;
    uint8_t saved, can_undo, step, notice, range, pick;
} NaSession;

// Only the LUT worker knows the DRAM anchor and owns the enclosing PhotoMenuCtx.
NaSession *photo_film_session(void);

static inline unsigned na_phase(uint64_t r) { return (r >> 8) & 255u; }
static inline unsigned na_kind(uint64_t r) { return r & 3u; }
static inline uint64_t na_status(uint64_t r, unsigned v)
{
    return (r & ~UINT64_C(0xff00)) | ((uint64_t)v << 8);
}
static inline int na_waiting(uint64_t r) { return na_phase(r)==NA_WAIT; }
static inline int na_complete(NaSession *s,unsigned code) {
    uint64_t old=s->current, next=na_status(old,code);
    if (!atomic_compare_exchange_strong(&s->request,&old,next)) return 0;
    s->current=next;
    return 1;
}
int na_thumbnail(NegPreview *,const uint8_t *,unsigned);
// After the neutral draft commits, enqueue the write using its new ticket.
// A cancelled or superseded job cannot publish an export.
static inline void na_ready(NaSession *s,uint32_t ticket) {
    uint64_t v=s->current;
    if(na_phase(v)!=NA_ACCEPTED)return;
    if(v & (UINT64_C(1)<<31)) {
        uint64_t save=((uint64_t)ticket<<32) | (na_status(v,NA_WAIT)&UINT64_C(0xfffffffc));
        atomic_compare_exchange_strong(&s->request,&v,save);
    } else na_complete(s,NA_APPLIED);
}
