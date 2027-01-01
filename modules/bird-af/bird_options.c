/* SPDX-License-Identifier: GPL-3.0-only */

#include "z8_bird_af.h"
#include "bird_link.h"
#include "bird_camera.h"
#include "z8_pbface.h"
#include "z8_face_vault.h"
#include "z8_p0_ux_bridge.h"
#include "fp_f2_ui.h"

enum { PHOTO_SUBJECT = 0x0600069A };
enum { LIMITER = 0x0400231E, LIMITER_THERE = 0x04002D3A, LENS_IS = 0x04002D18, LIMITS_LENS = 0x7B00, LIMIT_NEAR = 0x7B01, LIMIT_FAR = 0x7B02, HAS_NEAR = 0x7B05, HAS_FAR = 0x7B06, FTZ = 3, F_LENS = 0xFFFF };
enum { VR_MODE = 0x0700067B, VR_STAYS = 300 };
enum { LIVE_VIEW_PAGE = 0x5D7, VIEW_KIND = 0x54, VIEW_STATE = 0xD0, VIEW_OF_PHOTOS = 3, VIEW_SHOWN = 1 };
enum { SPEED_KEPT = 0x3F, LENS_BUTTONS = 16 };

static uint32_t read(uint32_t id) { return (uint32_t)STOCK(READ_SETTING, id); }
static void set(uint32_t id, uint32_t value) { (void)STOCK(SET_SETTING, id, value); }
static void changed(uint32_t id) { (void)STOCK(SETTINGS_CHANGED, 1, (uintptr_t)&id); }

void z8_bird_af_options(const struct z8_bird_options *o)
{
    volatile uint8_t *to = (volatile uint8_t *)&bird_anchor()->options;
    const uint8_t *from = (const uint8_t *)o;

    for (unsigned i = 0; i < sizeof *o; i++)
        to[i] = from[i];
}

int bird_allowed(void)
{
    const volatile Z8NfControlState *c = z8_nf_ctrl();

    return c->magic == Z8_NF_CTRL_MAGIC && !c->safe_bypass && !bird_anchor()->off_flag;
}

int bird_switch(uint32_t which)
{
#ifdef Z8_SPAF
    if (which == Z8_BIRD_SINGLE_ON)
        return 0;
#endif
    return z8_bird_switch((const struct z8_bird_options *)(uintptr_t)&bird_anchor()->options, which);
}

int bird_flight_speed(void)
{
    const uint32_t flight = bird_anchor()->options.flight, kept = flight & SPEED_KEPT, third = kept && kept <= Z8_BIRD_SPEEDS ? kept - 1u : Z8_BIRD_SPEED_1250;
    const int64_t speed = wide(SHUTTER_SPEED), steps = (uint32_t)speed;

    if (flight & (Z8_BIRD_FLIGHT_ALWAYS | Z8_BIRD_FLIGHT_NEVER))
        return flight & Z8_BIRD_FLIGHT_ALWAYS ? 1 : 0;
    return steps && steps <= 1024 && !open_by_hand() && (speed >> 32) * 30 >= (267 + 10 * (int64_t)third) * steps;
}

static void obey_areas(void)
{
    volatile struct bird_anchor *a = bird_anchor();
    const struct bird_memory *m = bird_mem();
    const int leads = z8_bird_af_on() && m && *(const volatile uint32_t *)&m->work.on;
    const uint32_t areas = leads ? BIRDS_LEAD | (uint32_t)bird_switch(Z8_BIRD_SINGLE_ON) << AREA_SINGLE | (uint32_t)bird_switch(Z8_BIRD_DYNAMIC_OFF) << AREA_DYNAMIC : 0;

    if (areas == a->areas)
        return;
    __atomic_store_n(&a->areas, areas, __ATOMIC_SEQ_CST);
    changed(PHOTO_SUBJECT);
}

static int limits(void) { return bird_allowed() && bird_switch(Z8_BIRD_LIMITER_ON) && word(LENS_MOUNT) == FTZ; }

uint32_t z8_bird_limiter_there(uint32_t id) { return read(id) || limits(); }

void z8_bird_limits_lens(uint32_t *number)
{
    (void)STOCK(LENS_NUMBER, (uintptr_t)number);
    if (!number[0] && limits())
        number[0] = read(LENS_IS) ? read(LENS_IS) : F_LENS;
}

static int own_limits(void)
{
    uint32_t lens[2] = { 0, 0 };

    z8_bird_limits_lens(lens);
    if (!read(LIMITS_LENS) && (read(HAS_NEAR) || read(HAS_FAR)))
        set(LIMITS_LENS, lens[0]);
    else if (read(LIMITS_LENS) && read(LIMITS_LENS) != lens[0])
        (void)STOCK(LIMITS_TO_LENS, 0);
    return read(LIMITER) && read(LIMITS_LENS) == lens[0];
}

static void obey_limits(void)
{
    volatile struct bird_anchor *a = bird_anchor();
    const uint32_t now = (uint32_t)limits();
    const int own = now && own_limits();

    if (now != a->limits) {
        __atomic_store_n(&a->limits, now, __ATOMIC_SEQ_CST);
        changed(LIMITER_THERE);
    }
    a->near = own && read(HAS_NEAR) ? read(LIMIT_NEAR) : 0;
    a->far = own && read(HAS_FAR) ? read(LIMIT_FAR) : 0;
}

static uint32_t vr_or(uint32_t own)
{
    const uint32_t vr = bird_anchor()->vr;

    return vr == Z8_BIRD_VR_CAMERA ? own : vr - Z8_BIRD_VR_OFF;
}

uint32_t z8_bird_vr(uint32_t id, uintptr_t from, uint32_t line) { return vr_or((uint32_t)STOCK(READ_FOR_RULES, id, from, line)); }

uint32_t z8_bird_vr_of_photo(uint32_t id)
{
    const uint32_t own = (uint32_t)STOCK(READ_FOR_PHOTOS, id);

    return id == VR_MODE ? vr_or(own) : own;
}

void z8_bird_exposes(uint32_t what, uint32_t at, uint32_t second, uint32_t sign)
{
    bird_anchor()->exposed_at = at;
    (void)STOCK(NOTE_EXPOSURE, what, at, second, sign);
}

static uint32_t vr_wanted(void)
{
    uint32_t mode[4];
    struct { uint32_t id, kind; int32_t n; uint32_t *mode; } allowed = { 0, 0, 0, mode };
    const uint32_t vr = z8_bird_af_on() ? bird_anchor()->options.vr >> 2 * bird_flight_speed() & 3u : Z8_BIRD_VR_CAMERA;

    if (vr == Z8_BIRD_VR_CAMERA || !(STOCK(ALLOWED_NOW, VR_MODE, (uintptr_t)&allowed, sizeof mode) & 1))
        return Z8_BIRD_VR_CAMERA;
    for (int32_t i = 0; i < allowed.n; i++)
        if (mode[i] == vr - Z8_BIRD_VR_OFF)
            return vr;
    return Z8_BIRD_VR_CAMERA;
}

static int releases(void) { return (word(RELEASE_KEY) & 1) || byte(BURST_OF_ITS_OWN); }

static void obey_vr(void)
{
    volatile struct bird_anchor *a = bird_anchor();
    const uint32_t now = bird_ms(), vr = vr_wanted();

    if (vr != a->vr_next || releases() || now - a->exposed_at < VR_STAYS) {
        a->vr_next = vr;
        a->vr_since = now;
        return;
    }
    if (vr == a->vr || now - a->vr_since < VR_STAYS)
        return;
    __atomic_store_n(&a->vr, vr, __ATOMIC_SEQ_CST);
    changed(VR_MODE);
}

static void reads_keys(void)
{
    volatile struct bird_anchor *a = bird_anchor();
    const uint32_t bank = read(Z8_FP_F2_BANK_SET_ID);

    for (uint32_t i = 0; i < Z8_BIRD_BUTTONS; i++) {
        const uint32_t key = z8_nf_is_safe_bypass() ? Z8_BIRD_KEY_NONE : z8_bird_key((const struct z8_bird_options *)&a->options, bank, i);

        a->key[i] = (uint8_t)(key && !read(z8_fp_f2_key_info(i)->setting_id) ? key : Z8_BIRD_KEY_NONE);
    }
}

void z8_bird_af_tick(void)
{
    obey_areas();
    obey_limits();
    obey_vr();
    reads_keys();
    bird_obey_c120();
    bird_obey_sign();
}

static int shooting(void)
{
    const uint16_t *const page = (const uint16_t *)STOCK(PAGE_OF_NOW, 0);
    const uintptr_t view = (uintptr_t)wide(SHOWN_VIEW);

    return word(PLAYS_BACK) != 1 && word(TAKES_PHOTOS) == 1 && (!page || page[1] == LIVE_VIEW_PAGE)
        && view && half(view + VIEW_KIND) == VIEW_OF_PHOTOS && word(view + VIEW_STATE) == VIEW_SHOWN
        && !z8_p0_direct_is_active() && !z8_p0_grid_is_active() && !z8_face_insp_is_active();
}

static void asks_for_c120(void)
{
    volatile uint32_t *const asked = &bird_anchor()->c120_asked;
    uint32_t none = 0;

    if (!__atomic_compare_exchange_n(asked, &none, bird_ms() | 1u, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
        __atomic_store_n(asked, 0u, __ATOMIC_RELEASE);
}

static void pressed(uint32_t key)
{
    static const uint8_t switches[Z8_BIRD_KEYS] = {
        [Z8_BIRD_KEY_DYNAMIC] = Z8_BIRD_DYNAMIC_OFF, [Z8_BIRD_KEY_LIMITER] = Z8_BIRD_LIMITER_ON, [Z8_BIRD_KEY_SINGLE] = Z8_BIRD_SINGLE_ON, [Z8_BIRD_KEY_3D] = Z8_BIRD_3D_OFF,
        [Z8_BIRD_KEY_FTZ_RATE] = Z8_BIRD_FTZ_RATE_OFF, [Z8_BIRD_KEY_FULL_RATE] = Z8_BIRD_FULL_RATE_ON, [Z8_BIRD_KEY_BURST] = Z8_BIRD_BURST_OFF,
    };
    const int on = !bird_anchor()->off_flag;
    struct z8_bird_options o;

    if (key == Z8_BIRD_KEY_BIRDS) {
        ext_cfg_bird_af(!on);
        bird_anchor()->turned = bird_ms() | 1u;
    }
    if (key == Z8_BIRD_KEY_C120)
        asks_for_c120();
    if (key == Z8_BIRD_KEY_BIRDS || key == Z8_BIRD_KEY_C120 || !on)
        return;
    ext_cfg_bird_get(&o);
    if (key == Z8_BIRD_KEY_FLIGHT)
        o.flight = (uint8_t)((o.flight & SPEED_KEPT) | (o.flight & Z8_BIRD_FLIGHT_ALWAYS ? Z8_BIRD_FLIGHT_NEVER : o.flight & Z8_BIRD_FLIGHT_NEVER ? 0 : Z8_BIRD_FLIGHT_ALWAYS));
    else
        o.switches ^= switches[key];
    ext_cfg_bird_options(&o);
}

static void takes(uint32_t *reading, uint32_t first, uint32_t end, volatile struct bird_pressed *q)
{
    const volatile struct bird_anchor *a = bird_anchor();
    uint32_t down = 0, bound = 0, fresh, taken;
    uint8_t key[Z8_BIRD_BUTTONS];

    for (uint32_t i = first; i < end; i++) {
        const Z8FpF2BtnInfo *b = z8_fp_f2_key_info(i);

        key[i] = a->key[i];
        down |= (uint32_t)!!(reading[b->word_idx] & b->bit_mask) << i;
        bound |= (uint32_t)!!key[i] << i;
    }
    fresh = down & ~q->down & bound;
    if (fresh && !shooting())
        fresh = 0;
    taken = (q->taken & down) | fresh;
    q->down = down;
    q->taken = taken;
    for (uint32_t i = first; i < end; i++) {
        const Z8FpF2BtnInfo *b = z8_fp_f2_key_info(i);

        if (taken >> i & 1)
            reading[b->word_idx] &= ~b->bit_mask;
        if (fresh >> i & 1)
            pressed(key[i]);
    }
}

void z8_bird_af_buttons(uint32_t *reading) { takes(reading, 0, LENS_BUTTONS, &bird_anchor()->body); }
void z8_bird_lens_buttons(uint32_t *reading) { takes(reading, LENS_BUTTONS, Z8_BIRD_BUTTONS, &bird_anchor()->lens); }
