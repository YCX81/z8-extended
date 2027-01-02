/* SPDX-License-Identifier: GPL-3.0-only */

#include "z8_bird_af.h"
#include "bird_link.h"
#include "z8_faceprio_abi.h"
#include "z8_subject_select_abi.h"

int z8_bird_af_on(void)
{
    const volatile Z8NfControlState *c = z8_nf_ctrl();

    return c->magic == Z8_NF_CTRL_MAGIC && !c->safe_bypass && bird_is_subject() && !__atomic_load_n(&bird_anchor()->off_flag, __ATOMIC_ACQUIRE);
}

void z8_bird_af_set(int on)
{
    __atomic_store_n(&bird_anchor()->off_flag, on ? 0u : 1u, __ATOMIC_RELEASE);
}

int z8_bird_af_packet(z8_af_subject_packet_t *pkt)
{
    static const uint8_t at[BIRD_PARTS] = { offsetof(z8_af_subject_entry_t, head), offsetof(z8_af_subject_entry_t, face), offsetof(z8_af_subject_entry_t, eye_right), offsetof(z8_af_subject_entry_t, eye_left) };
    const struct bird_memory *m = bird_mem();
    const struct bird_frame frame = { pkt->roi_w, pkt->roi_h };
    struct bird_target t;
    z8_af_subject_entry_t *e = pkt->entries;

    if (!bird_runs(m) || !bird_get(&t, &m->target, sizeof t) || !bird_same_frame(t.frame, frame) || !bird_of_now(m, &t))
        return 0;
    pkt->entry_count = t.shown != 0;
    if (!t.shown)
        return 1;
    for (unsigned i = 0; i < sizeof *e / 4u; i++)
        ((uint32_t *)e)[i] = 0;
    e->group_id = t.shown;
    e->subject_type = 1u;
    e->aux_code = 2u;
    e->eye_left.detect_status = e->eye_right.detect_status = e->face.detect_status = e->head.detect_status = e->body_alt.detect_status = e->body.detect_status = 8u;
    for (int i = 0; i < BIRD_PARTS; i++) {
        z8_af_subject_part_t *p = (z8_af_subject_part_t *)((uint8_t *)e + at[i]);
        const struct bird_side x = bird_fits(t.part[i].x - bird_left(frame), t.part[i].w, frame.w), y = bird_fits(t.part[i].y - bird_top(frame), t.part[i].h, frame.h);

        if (!t.part[i].on)
            continue;
        p->detect_status = 1u;
        p->cx = (int16_t)x.at;
        p->cy = (int16_t)y.at;
        p->w = (int16_t)x.wide;
        p->h = (int16_t)y.wide;
        p->conf = t.part[i].score;
    }
    return 1;
}
