// SPDX-License-Identifier: GPL-3.0-only
// GUI-side Negative Auto controls. No allocation, image work or file I/O.
#include "native.h"
#include "panel.h"
#ifndef Z8_NEGATIVE_AUTO
#define Z8_NEGATIVE_AUTO 1
#endif
#include "../lut-3d/lut_menu/photo_menu.h"

static const uint8_t ranges[]={1,3,5,10,20,48};
// Map both native pages to stable command IDs. Never exceed 14 native rows.
static const uint8_t main_ids[NA_MAIN_ROWS]={0,1,19,7,17,16,2,3,4,5,6,20,18};
static const int8_t steps[]={1,-1,5,-5};
static int next(int x) { return x == 4 ? -4 : x+1; }

static void bind_session(NaSession *s, uint64_t epoch)
{
    if (s->epoch==epoch) return;
    s->epoch=epoch;
    s->range=1; s->pick=0;
    s->saved=s->can_undo=s->step=s->notice=0;
}

static int arm(NaSession *s, unsigned kind, unsigned flags, const Negative *p)
{
    (void)flags;
    if(kind==NA_METER && !p->source){s->notice=NA_NO_BASE;return NA_STAY;}
    PhotoStatus st=photo_lut_status();
    uint64_t old=atomic_load(&s->request);
    if (st.phase!=PHOTO_READY || na_waiting(old)) { s->notice=NA_BUSY; return NA_STAY; }
    unsigned serial=((unsigned)(old >> 22)+1u) & 0x1ffu;
    if(kind==NA_QUICK){serial|=512u;kind=NA_AUTO;}
    uint64_t value=((uint64_t)st.ticket<<32) | ((uint64_t)serial<<22) | (s->pick<<16) | (NA_WAIT<<8) | (ranges[s->range]<<2) | kind;
    if (!atomic_compare_exchange_strong(&s->request,&old,value)) {
        s->notice=NA_BUSY;
        return NA_STAY;
    }
    // A timeout, rejection or cancellation must not destroy a previous
    // undo point. The worker reports success only after committing the LUT.
    s->pending=*p;
    return NA_STAY;
}

static void reset_tone(Negative *p)
{
    p->exposure=p->warmth=p->tint=p->saturation=p->shadows=p->highlights=0;
    p->contrast=NEG_STANDARD;
    p->cast=1;
}

int na_action(unsigned view, unsigned row, const char *active, unsigned flags)
{
    NaSession *s=photo_film_session();
    uint64_t epoch=photo_gui_epoch();
    if (!s || !epoch || (flags&(NA_SAFE|NA_VIDEO|NA_ENABLED))!=NA_ENABLED) return NA_STAY;
    bind_session(s,epoch);
    s->notice=0;
    Negative old={0};
    int on=na_decode(&old,active);
    Negative p=old;
    if(view==NA_HOME) {
        if(row>=NA_MAIN_ROWS)return NA_STAY;
        row=main_ids[row];
    } else if(view==NA_MORE) {
        if(!row || row>=NA_MORE_ROWS)return NA_STAY;
        row+=7;view=NA_HOME;
    }
    uint64_t req=atomic_load(&s->request);
    if (na_waiting(req)) {
        if (view==NA_HOME && row==7) {
            uint64_t cancelled=na_status(req,NA_CANCELLED);
            (void)atomic_compare_exchange_strong(&s->request,&req,cancelled);
        }
        return NA_STAY;
    }
    PhotoStatus state=photo_lut_status();
    if (state.phase==PHOTO_QUEUED || state.phase==PHOTO_READING ||
        state.phase==PHOTO_PREPARING || na_phase(req)==NA_ACCEPTED) {
        s->notice=NA_BUSY;
        return NA_STAY;
    }
    if (na_phase(req)!=NA_IDLE && on && state.phase==PHOTO_READY) {
        uint64_t idle=na_status(req,NA_IDLE);
        if (!atomic_compare_exchange_strong(&s->request,&req,idle)) return NA_STAY;
        if(na_phase(req)==NA_APPLIED || (na_phase(req)==NA_SAVED && (req & (UINT64_C(1)<<31)))) {
            s->undo=s->pending;
            s->can_undo=1;
        }
    }
    if (!on && !(view==NA_HOME && row==1)) { s->notice=NA_NEED_MODE; return NA_STAY; }
    if (view==NA_HOME) {
        switch (row) {
        case 1: p=na_default(on ? !p.mode : NEG_COLOR,p.roll); break;
        case 2: s->range=(s->range+1)%sizeof(ranges); s->pick=0; return NA_STAY;
        case 3: s->pick=(s->pick+1)%(ranges[s->range]+1); return NA_STAY;
        case 4: return arm(s,NA_AUTO,flags,&p);
        case 5: return arm(s,NA_SPOT,flags,&p);
        case 6: return arm(s,NA_METER,flags,&p);
        case 7: return NA_STAY;
        case 20:return NA_SHOW_MORE;
        case 19: return arm(s,NA_QUICK,flags,&p);
        case 8: case 12: return NA_SHOW_TUNE;
        case 9: {
            unsigned roll=(p.roll+1u)%NEG_ROLLS;
            p=(s->saved&(1u<<roll)) ? s->rolls[roll] : na_default(p.mode,roll);
            break;
        }
        case 10: p.contrast=(p.contrast+1)%3; break;
        case 11: p.exposure=next(p.exposure); break;
        case 13: reset_tone(&p); break;
        case 14:
            if (!s->can_undo) { s->notice=NA_UNDO_EMPTY; return NA_STAY; }
            p=s->undo; break;
        case 16: case 17:
            if(!p.source){s->notice=NA_NO_BASE;return NA_STAY;}
            if(row==16)return arm(s,NA_SAVE,flags,&p);
            p.stage=!p.stage;
            break;
        case 18:
            if (!photo_lut_select("!R",epoch)) s->notice=NA_SELECT_ERROR;
            return NA_STAY;
        default: return NA_STAY;
        }
    } else if (view==NA_TUNE) {
        if (p.mode==NEG_MONO && (row<=3 || row==6)) return NA_STAY;
        switch (row) {
        case 1: p.warmth=next(p.warmth); break;
        case 2: p.tint=next(p.tint); break;
        case 3: p.saturation=next(p.saturation); break;
        case 4: p.shadows=next(p.shadows); break;
        case 5: p.highlights=next(p.highlights); break;
        case 6: p.cast=(p.cast+1)%3; break;
        case 7: case 8: case 9: {
            unsigned channel=row-7;
            int v=p.base[channel]+steps[s->step];
            if (v<12) v=12;
            if (v>254) v=254;
            if (v==p.base[channel]) return NA_STAY;
            p.base[channel]=(uint8_t)v;
            p.meter=(NegMeter){0};
            p.source=NA_MANUAL; p.clipped=0;
            break;
        }
        case 10: s->step=(s->step+1)%4; return NA_STAY;
        case 11:
            if (!p.meter.texture) return arm(s,NA_METER,flags,&p);
            p.meter=(NegMeter){0}; break;
        case 12: p=na_default(p.mode,p.roll); break;
        default: return NA_STAY;
        }
    } else return NA_STAY;
    if(view!=NA_HOME || row!=17)p.stage=1;
    char name[NA_PATH];
    if (!na_encode(&p,name) || !photo_lut_select(name,epoch)) {
        s->notice=NA_SELECT_ERROR;
        return NA_STAY;
    }
    if (on) {
        s->rolls[old.roll]=old;
        s->saved|=1u<<old.roll;
        s->undo=old;
        s->can_undo=1;
    } else {
        s->can_undo=0;
    }
    return NA_STAY;
}

typedef struct { uint16_t *s; unsigned n, size; } Line;
static void add(Line *b, uint16_t v)
{
    if (b->n+1<b->size) b->s[b->n++]=v;
}
static void text(Line *b, const uint16_t *s)
{
    while (*s) add(b,*s++);
}
static void value(Line *b, int v, int sign)
{
    if (v<0) { add(b,'-'); v=-v; }
    else if (v && sign) add(b,'+');
    if (v>=100) add(b,'0'+v/100);
    if (v>=10) add(b,'0'+v/10%10);
    add(b,'0'+v%10);
}
enum {
#define NA_TEXT(id, en, sc, tc, ja) N_##id,
#include "labels.inc"
#undef NA_TEXT
    N_COUNT
};
static const uint16_t *const labels[N_COUNT][4] = {
#define NA_TEXT(id, en, sc, tc, ja) [N_##id]={u##en,u##sc,u##tc,u##ja},
#include "labels.inc"
#undef NA_TEXT
};
_Static_assert(N_warm==0 && N_clear==NA_TUNE_ROWS-2, "tune label order");
#define L(id) labels[N_##id][lang]
static const uint16_t *status(unsigned id, int lang)
{
    switch (id) {
    case NA_WAIT: case NA_RETRY: return L(wait);
    case NA_NO_PHOTO: return L(nophoto);
    case NA_BAD_PHOTO: return L(badphoto);
    case NA_NO_BASE: return L(no_base);
    case NA_SHAKE: return L(shake);
    case NA_TIMED_OUT: return L(timeout);
    case NA_NO_MEMORY: return L(memory);
    case NA_NO_METER: return L(flat);
    case NA_CANCELLED: return L(cancel);
    case NA_SELECT_ERROR: return L(error);
    case NA_WRONG: return L(wrong);
    case NA_FULL: return L(full);
    case NA_WRITE_ERROR: return L(writeerror);
    case NA_NEED_MODE: return L(type);
    case NA_BUSY: case NA_ACCEPTED: return L(applying);
    case NA_UNDO_EMPTY: return L(empty);
    default: return 0;
    }
}

static void home(Line *b, unsigned row, int lang, const Negative *p, int on,
                 unsigned flags, NaSession *s)
{
    switch (row) {
    case 0: text(b,L(back)); return;
    case 1:
        text(b,L(mode));
        text(b,!on ? L(off) : p->mode==NEG_COLOR ? L(color) : L(mono));
        return;
    case 2: text(b,L(range)); value(b,ranges[s?s->range:1],0); return;
    case 3: text(b,L(pick)); if(s && s->pick) value(b,s->pick,0); else text(b,L(pickauto)); return;
    case 4: text(b,L(auto)); return;
    case 5: text(b,L(spot)); return;
    case 6: text(b,L(hold)); return;
    case 7: {
        const uint16_t *msg=0;
        if (flags&NA_VIDEO) msg=L(photo);
        else if (!(flags&NA_ENABLED)) msg=L(master);
        else if (s) {
            unsigned phase=na_phase(atomic_load(&s->request));
            unsigned notice=s->notice;
            if (notice==NA_BUSY && photo_lut_status().phase==PHOTO_READY) notice=0;
            if(!notice && phase==NA_SAVED) {
                unsigned n=atomic_load(&s->result);
                text(b,L(saved));text(b,u" FWEXT/NEG");
                add(b,'0'+n/10);add(b,'0'+n%10);text(b,u".cube");
                return;
            }
            msg=status(notice ? notice : phase,lang);
        }
        if (!msg && (!on || !s)) msg=status(NA_NEED_MODE,lang);

        if (msg) { text(b,msg); return; }
        switch (p->source) {
        case NA_EDGE: text(b,L(edge)); break;
        case NA_HOLES: text(b,L(holes)); break;
        case NA_CENTER: text(b,L(center)); break;
        case NA_MANUAL: text(b,L(manual)); break;
        case NA_ESTIMATE: text(b,L(estimate)); break;
        case NA_REUSE: text(b,p->clipped?L(estimate):L(locked)); break;
        default: text(b,L(preset)); break;
        }
        text(b,p->meter.texture ? L(metered) : L(fixed));
        if(s && na_phase(atomic_load(&s->request))==NA_APPLIED) {
            unsigned n=atomic_load(&s->result)%10000;
            text(b,u"  #"); for(unsigned d=1000;d;d/=10) add(b,'0'+n/d%10);
        }
        return;
    }
    case 8:
        text(b,L(rgb));
        if (!on) { add(b,'-'); return; }
        for (unsigned i=0; i<3; ++i) {
            if (i) add(b,'/');
            value(b,p->base[i],0);
        }
        text(b,u" >"); return;
    case 9: text(b,L(roll));
        if (on) { value(b,p->roll+1,0); text(b,u" / 4"); } else add(b,'-');
        return;
    case 10: text(b,L(contrast));
        if (!on) add(b,'-');
        else text(b,p->contrast==NEG_SOFT ? L(soft) :
                    p->contrast==NEG_HARD ? L(hard) : L(normal));
        return;
    case 11: text(b,L(exposure));
        if (on) value(b,p->exposure,1); else add(b,'-');
        return;
    case 12: text(b,L(tune)); return;
    case 13: text(b,L(reset)); return;
    case 14: text(b,L(undo)); return;
    case 16: text(b,L(save));return;
    case 17: text(b,L(apply));text(b,on&&!p->stage?L(on):L(off));return;
    case 19: text(b,L(greenfix));return;
    case 20: text(b,L(more));return;
    case 18: text(b,L(exit)); return;
    }
}

static void tune(Line *b, unsigned row, int lang, const Negative *p, int on, unsigned step)
{
    if (!row) { text(b,L(backmore)); return; }
    if (row>12) return;
    text(b,labels[row-1][lang]);
    if (row==12) return;
    text(b,u"  ");
    if (!on || (p->mode==NEG_MONO && (row<=3 || row==6))) { add(b,'-'); return; }
    if (row==6) {
        text(b,p->cast==0 ? L(off) : p->cast==1 ? L(normal) : L(high));
    } else if (row==11) {
        text(b,p->meter.texture ? L(on) : L(off));
    } else if (row==10) value(b,steps[step%4],1);
    else if (row>=7) value(b,p->base[row-7],0);
    else {
        const int8_t v[]={p->warmth,p->tint,p->saturation,p->shadows,p->highlights};
        value(b,v[row-1],1);
    }
}

unsigned na_label(uint16_t *out, unsigned capacity, unsigned view, unsigned row,
                  int lang, const char *active, unsigned flags)
{
    if (!out || !capacity) return 0;
    lang=lang==NA_CN ? 1 : lang==NA_TW ? 2 : lang==NA_JA ? 3 : 0;
    Line b={out,0,capacity};
    NaSession *s=photo_film_session();
    if (s && s->epoch!=photo_gui_epoch()) s=0;
    Negative p={0};
    int on=na_decode(&p,active);
    if (view==NA_ENTRY) {
        if (row==7) text(&b,p.mode==NEG_COLOR ? L(active_color) :
                         L(active_mono));
        else text(&b,L(entry));
    } else if (view==NA_HOME && row<NA_MAIN_ROWS) home(&b,main_ids[row],lang,&p,on,flags,s);
    else if (view==NA_MORE && row<NA_MORE_ROWS) {
        if(!row)text(&b,L(home));else home(&b,row+7,lang,&p,on,flags,s);
    }
    else if (view==NA_TUNE) tune(&b,row,lang,&p,on,s ? s->step : 0);
    out[b.n]=0;
    return b.n;
}
