/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Birds: what the rest of the firmware calls of the optional module bird-af.
 * Its stub, and every test on the host, answers 0: birds are left to the
 * stock firmware.
 */
#ifndef Z8_BIRD_AF_H
#define Z8_BIRD_AF_H

#include <stdint.h>

struct z8_af_subject_packet;

/* The settings of the page Bird AF, part of AFOPT0.CFG. All zero: as the module comes. */
enum { Z8_BIRD_BUTTONS = 18, Z8_BIRD_BANKS = 4, Z8_BIRD_SPEEDS = 13, Z8_BIRD_SPEED_1250 = 4 };
enum { Z8_BIRD_FLIGHT_ALWAYS = 0x40, Z8_BIRD_FLIGHT_NEVER = 0x80 };                 /* flight; else 0 = 1/1250, 1..13 = 1/500..1/8000 */
enum { Z8_BIRD_VR_CAMERA, Z8_BIRD_VR_OFF, Z8_BIRD_VR_NORMAL, Z8_BIRD_VR_SPORT, Z8_BIRD_VRS };
enum {                                                  /* switches */
    Z8_BIRD_DYNAMIC_OFF = 0x01, Z8_BIRD_LIMITER_ON = 0x02, Z8_BIRD_FULL_RATE_ON = 0x04, Z8_BIRD_BURST_OFF = 0x08,
    Z8_BIRD_FTZ_RATE_OFF = 0x10, Z8_BIRD_3D_OFF = 0x20, Z8_BIRD_SINGLE_ON = 0x40,
    Z8_BIRD_OFF_AT_FIRST = Z8_BIRD_LIMITER_ON | Z8_BIRD_FULL_RATE_ON | Z8_BIRD_SINGLE_ON
};
enum {
    Z8_BIRD_KEY_NONE, Z8_BIRD_KEY_BIRDS, Z8_BIRD_KEY_FLIGHT, Z8_BIRD_KEY_DYNAMIC, Z8_BIRD_KEY_LIMITER,
    Z8_BIRD_KEY_SINGLE, Z8_BIRD_KEY_3D, Z8_BIRD_KEY_FTZ_RATE, Z8_BIRD_KEY_FULL_RATE, Z8_BIRD_KEY_BURST, Z8_BIRD_KEY_C120, Z8_BIRD_KEYS
};
struct z8_bird_options {
    uint8_t flight;
    uint8_t vr;                                         /* perched | in flight << 2 */
    uint8_t switches;
    uint8_t keys[Z8_BIRD_BANKS][7];                     /* 3 bits for each button of f2, 18 in each bank of Custom Settings: the functions up to LIMITER */
    uint8_t zero[2];                                    /* firmware that knows only the first 64 bytes of the record wants them zero */
    uint8_t more[Z8_BIRD_BANKS][9];                     /* 4 bits for each button: the functions after LIMITER, from 1 */
    uint8_t mode;                                       /* the release mode before the button C120: 0x80 | C15 as HS << 6 | kind << 3 | mode */
};
_Static_assert(sizeof(struct z8_bird_options) == 70u && 3 * Z8_BIRD_BUTTONS <= 8 * 7 && Z8_BIRD_BUTTONS <= 2 * 9 && Z8_BIRD_KEYS - Z8_BIRD_KEY_LIMITER <= 16, "part of ExtAfOptCfg");

static inline int z8_bird_switch(const struct z8_bird_options *o, uint32_t which)
{
    return !(o->switches & which) != !!(Z8_BIRD_OFF_AT_FIRST & which);
}

/* A card of newer or older firmware may name a retired or unknown function. Single-point and Dynamic AF belong to modules/subject-af. */
static inline int z8_bird_key_there(uint32_t key)
{
    if (key == Z8_BIRD_KEY_SINGLE || key == Z8_BIRD_KEY_DYNAMIC)
        return 0;
    return key < Z8_BIRD_KEYS;
}

static inline uint32_t z8_bird_key(const struct z8_bird_options *o, uint32_t bank, uint32_t button)
{
    const uint8_t *k = o->keys[bank % Z8_BIRD_BANKS];
    const uint32_t at = 3u * button, i = at / 8u, more = o->more[bank % Z8_BIRD_BANKS][button / 2u] >> 4u * (button & 1u) & 15u;

    const uint32_t key = more ? Z8_BIRD_KEY_LIMITER + more : ((uint32_t)k[i] | (i < 6u ? (uint32_t)k[i + 1u] << 8 : 0u)) >> at % 8u & 7u;

    return z8_bird_key_there(key) ? key : Z8_BIRD_KEY_NONE;
}

static inline void z8_bird_key_set(struct z8_bird_options *o, uint32_t bank, uint32_t button, uint32_t key)
{
    const uint32_t more = key > Z8_BIRD_KEY_LIMITER ? key - Z8_BIRD_KEY_LIMITER : 0u, high = 4u * (button & 1u);
    uint8_t *m = &o->more[bank % Z8_BIRD_BANKS][button / 2u];

    *m = (uint8_t)((*m & ~(15u << high)) | more << high);
    key = more ? Z8_BIRD_KEY_NONE : key;
    for (uint32_t b = 0; b < 3u; b++) {
        const uint32_t at = 3u * button + b;
        uint8_t *k = o->keys[bank % Z8_BIRD_BANKS] + at / 8u;

        *k = (uint8_t)((*k & ~(1u << at % 8u)) | (key >> b & 1u) << at % 8u);
    }
}

#if __STDC_HOSTED__ && !defined(Z8_BIRD_AF_HOST_TEST)
static inline int z8_bird_af_on(void) { return 0; }
static inline void z8_bird_af_set(int on) { (void)on; }
static inline uint32_t z8_bird_af_turn(void) { return 0u; }
static inline int z8_bird_af_packet(struct z8_af_subject_packet *pkt) { (void)pkt; return 0; }
static inline void z8_bird_af_options(const struct z8_bird_options *o) { (void)o; }
static inline void z8_bird_af_tick(void) { }
static inline void z8_bird_af_buttons(uint32_t *reading) { (void)reading; }
static inline void z8_bird_af_pictured(uintptr_t picture, uint32_t ms) { (void)picture; (void)ms; }
#else
int z8_bird_af_on(void);                                /* photo mode, subject birds, not switched off in the menu */
void z8_bird_af_set(int on);                            /* the menu */
uint32_t z8_bird_af_turn(void);                         /* one turn on the worker of CPU 1: ms until the next, 0 if birds are not its business */
int z8_bird_af_packet(struct z8_af_subject_packet *pkt);          /* 1: the subject of the AF packet is ours */
void z8_bird_af_options(const struct z8_bird_options *o);         /* the menu, and the card at start */
void z8_bird_af_tick(void);                             /* the worker of CPU 2, 50 times a second: areas, focus limits, VR, buttons, release mode */
void z8_bird_af_buttons(uint32_t *reading);             /* the buttons of the body, three words; those with a function of ours are taken out */
void z8_bird_af_pictured(uintptr_t picture, uint32_t ms);         /* a live-view picture is done, at this time: how old pictures are */
#endif

/* The settings of the menu keep it all: core/runtime/ext_menu/ext_cfg.c */
void ext_cfg_bird_af(uint32_t on);
void ext_cfg_bird_get(struct z8_bird_options *o);
void ext_cfg_bird_options(const struct z8_bird_options *o);

/* The page of the menu: row 0 is the page itself, 1.. its rows. Only with Z8_BIRD_AF, when the build has the module. */
#define Z8_BIRD_MENU_AVAILABLE 1
enum { Z8_BIRD_ROWS = 9 };
enum { Z8_BIRD_ROW_CHOICE = -1 };
struct Z8Text;
const struct Z8Text *z8_bird_menu_title(uint32_t row);
const struct Z8Text *z8_bird_menu_help(uint32_t row);
const struct Z8Text *z8_bird_key_text(uint32_t i);      /* of Z8_BIRD_KEY_BIRDS and on: title and help of each function for a button */
const struct Z8Text *z8_bird_menu_value(const struct z8_bird_options *o, uint32_t row);
int z8_bird_menu_switch(const struct z8_bird_options *o, uint32_t row);               /* 0 or 1, or Z8_BIRD_ROW_CHOICE */
void z8_bird_menu_press(struct z8_bird_options *o, uint32_t row);

#endif
