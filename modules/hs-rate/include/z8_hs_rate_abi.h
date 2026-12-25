/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * hs-rate: the C30 40 fps option (and the C120 140 fps option of stage 2).
 *
 * The state block is one 128-byte record at a fixed DRAM address. The menu
 * side writes the settings half atomically; the hooks, which run in stock
 * threads, count with saturating adds. The layout is an ABI: the USB probe
 * reads these offsets on the camera.
 *
 * The functions of z8_hs_rate.c are pure: they read no stock address. The
 * caller passes the stock inputs in, so they also run in the host tests.
 */
#ifndef Z8_HS_RATE_ABI_H
#define Z8_HS_RATE_ABI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define Z8_HS_RATE_MAGIC            0x31525348u   /* 'HSR1' */
#define Z8_HS_RATE_VERSION          1u
#define Z8_HS_RATE_STATE_BYTES      128u

#define Z8_HS_RATE_C40_NUM_DEFAULT  40000u       /* rate numerators are thousandths of frames per second */
#define Z8_HS_RATE_C40_NUM_MIN      30000u
#define Z8_HS_RATE_C40_NUM_MAX      44000u
#define Z8_HS_RATE_C140_NUM_DEFAULT 140000u
#define Z8_HS_RATE_C140_NUM_MIN     120000u
#define Z8_HS_RATE_C140_NUM_MAX     146000u

typedef struct Z8HsRateState {
    /* settings, +0x00..+0x3F: written by the menu side */
    uint32_t magic;              /* +0x00: Z8_HS_RATE_MAGIC */
    uint32_t version;            /* +0x04: Z8_HS_RATE_VERSION */
    uint32_t c40_on;             /* +0x08: 0 off, 1 on; any other value is off */
    uint32_t c40_num;            /* +0x0C: the C40 rate numerator */
    uint32_t c140_on;            /* +0x10: as c40_on, for C140 */
    uint32_t c140_num;           /* +0x14: the C140 rate numerator */
    uint32_t reserved0[10];      /* +0x18..+0x3F: zero */
    /* counters, +0x40..+0x7F: written by the hooks; they saturate */
    uint32_t c40_queries;        /* +0x40: rate queries of the C30 kind */
    uint32_t c40_overrides;      /* +0x44: queries answered with 40 fps */
    uint32_t c40_gate_misses;    /* +0x48: queries refused by the gate */
    uint32_t c140_queries;       /* +0x4C */
    uint32_t c140_overrides;     /* +0x50 */
    uint32_t c140_gate_misses;   /* +0x54 */
    uint32_t post_redirects;     /* +0x58: post-release counts taken from the set rate */
    uint32_t pre_redirects;      /* +0x5C */
    uint32_t last_override_tick; /* +0x60: low 32 bits of the system counter at the last override */
    uint32_t reserved1[7];       /* +0x64..+0x7F: zero */
} Z8HsRateState;

_Static_assert(sizeof(Z8HsRateState) == Z8_HS_RATE_STATE_BYTES, "Z8HsRateState must be 128 bytes");

/* The stock words the gate reads. The EL1 runtime fills this in. */
typedef struct Z8HsRateInputs {
    uint32_t photo;      /* 1 in photo mode */
    uint32_t rel_mode;   /* release dial: 3 is C30, 4 is C120 */
    uint32_t hsfc_mode;  /* high-speed frame capture: 3 is C30, 4 is C120 */
    uint32_t ds_218c;    /* must be 0 */
} Z8HsRateInputs;

/* Fill a state block with its defaults: both options off, stock numerators. */
void z8_hs_rate_state_init(Z8HsRateState *st);

/* 1 when magic and version match. A damaged block never engages an override. */
int z8_hs_rate_state_valid(const Z8HsRateState *st);

/* The rate numerator while the C40 (is_c140 = 0) or the C140 (is_c140 = 1)
 * override engages. 0 when the stock rate stands. */
uint32_t z8_hs_rate_num(const Z8HsRateState *st, const Z8HsRateInputs *in, int is_c140);

/* The post-release count of the time options 0, 1 and 2 while the override
 * engages: (option + 1) frames of the set rate. 0 means "ask the stock
 * function": the option is Max, or the override does not engage. */
uint32_t z8_hs_rate_post_count(const Z8HsRateState *st, const Z8HsRateInputs *in,
                               int is_c140, uint32_t option);

/* Add one to a counter; 0xFFFFFFFF stays. Returns the new value. */
uint32_t z8_hs_rate_bump(uint32_t *counter);

uint32_t z8_hs_rate_state_bytes(void);

#ifdef __cplusplus
}
#endif

#endif /* Z8_HS_RATE_ABI_H */
