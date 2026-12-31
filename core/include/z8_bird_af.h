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

/* The settings of the page Bird AF, 31 bytes of AFOPT0.CFG. All zero: as the module comes. */
enum { Z8_BIRD_BUTTONS = 18, Z8_BIRD_BANKS = 4, Z8_BIRD_SPEEDS = 13, Z8_BIRD_SPEED_1250 = 4 };
enum { Z8_BIRD_FLIGHT_ALWAYS = 0x40, Z8_BIRD_FLIGHT_NEVER = 0x80 };                 /* flight; else 0 = 1/1250, 1..13 = 1/500..1/8000 */
enum { Z8_BIRD_VR_CAMERA, Z8_BIRD_VR_OFF, Z8_BIRD_VR_NORMAL, Z8_BIRD_VR_SPORT, Z8_BIRD_VRS };
enum { Z8_BIRD_DYNAMIC_OFF = 1, Z8_BIRD_LIMITER_ON = 2 };                           /* switches */
enum { Z8_BIRD_KEY_NONE, Z8_BIRD_KEY_BIRDS, Z8_BIRD_KEY_FLIGHT, Z8_BIRD_KEY_DYNAMIC, Z8_BIRD_KEY_LIMITER, Z8_BIRD_KEYS };
struct z8_bird_options {
    uint8_t flight;
    uint8_t vr;                                         /* perched | in flight << 2 */
    uint8_t switches;
    uint8_t keys[Z8_BIRD_BANKS][7];                     /* 3 bits for each button of f2, 18 in each bank of Custom Settings */
};
_Static_assert(sizeof(struct z8_bird_options) == 31u && 3 * Z8_BIRD_BUTTONS <= 8 * 7 && Z8_BIRD_KEYS <= 8, "part of ExtAfOptCfg");

static inline uint32_t z8_bird_key(const struct z8_bird_options *o, uint32_t bank, uint32_t button)
{
    const uint8_t *k = o->keys[bank % Z8_BIRD_BANKS];
    const uint32_t at = 3u * button, i = at / 8u;

    return ((uint32_t)k[i] | (i < 6u ? (uint32_t)k[i + 1u] << 8 : 0u)) >> at % 8u & 7u;
}

static inline void z8_bird_key_set(struct z8_bird_options *o, uint32_t bank, uint32_t button, uint32_t key)
{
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
#else
int z8_bird_af_on(void);                                /* photo mode, subject birds, not switched off in the menu */
void z8_bird_af_set(int on);                            /* the menu */
uint32_t z8_bird_af_turn(void);                         /* one turn on the worker of CPU 1: ms until the next, 0 if birds are not its business */
int z8_bird_af_packet(struct z8_af_subject_packet *pkt);          /* 1: the subject of the AF packet is ours */
void z8_bird_af_options(const struct z8_bird_options *o);         /* the menu, and the card at start */
void z8_bird_af_tick(void);                             /* the worker of CPU 2, 50 times a second: areas, focus limits, VR, buttons */
void z8_bird_af_buttons(uint32_t *reading);             /* the buttons of the body, three words; those with a function of ours are taken out */
#endif

/* The settings of the menu keep it all: core/runtime/ext_menu/ext_cfg.c */
void ext_cfg_bird_af(uint32_t on);
void ext_cfg_bird_get(struct z8_bird_options *o);
void ext_cfg_bird_options(const struct z8_bird_options *o);

/* The page of the menu: row 0 is the page itself, 1.. its rows. Only with Z8_BIRD_AF, when the build has the module. */
#define Z8_BIRD_MENU_AVAILABLE 1
enum { Z8_BIRD_ROWS = 6 };
struct Z8Text;
const struct Z8Text *z8_bird_menu_title(uint32_t row);
const struct Z8Text *z8_bird_menu_help(uint32_t row);
const struct Z8Text *z8_bird_menu_value(const struct z8_bird_options *o, uint32_t row);
/* How many values a row has, 0 for a switch, and which one is set. */
uint32_t z8_bird_menu_choices(const struct z8_bird_options *o, uint32_t row, uint32_t *current);
void z8_bird_menu_select(struct z8_bird_options *o, uint32_t row, uint32_t index);
void z8_bird_menu_press(struct z8_bird_options *o, uint32_t row);

#endif
