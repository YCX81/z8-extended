/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * hs-rate: optional C30 40 fps and C120 140 fps high-speed burst rates.
 *
 * The state block is one 128-byte record. The menu side writes the settings
 * half atomically; the hooks, which run in stock threads, count with
 * saturating adds. The layout is an ABI: the USB probe reads these offsets on
 * the camera. The linker chooses the address. zone.json of the build has it
 * (state of hs-rate), and z8_hs_rate_state() returns it.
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

/* Shutter speed codes (DS 0x07000301, signed APEX Tv * 24; larger is faster).
 * Verified on C 3.11 hardware via USB probe. */
#define Z8_HS_RATE_SHUTTER_1_125    168   /* 0xA8: stock C120 slowest */
#define Z8_HS_RATE_SHUTTER_1_160    176   /* 0xB0: C140 slowest at 1/3 EV */
#define Z8_HS_RATE_SHUTTER_1_180    180   /* 0xB4: C140 slowest at 1/2 EV */
#define Z8_HS_RATE_SHUTTER_1_250    192   /* 0xC0: C140 slowest at 1 EV */

/* b2 EV step (DS 0x06001712, RAM 0xA03D6C6FC). */
#define Z8_HS_RATE_EV_STEP_1_3      0u
#define Z8_HS_RATE_EV_STEP_1_2      1u
#define Z8_HS_RATE_EV_STEP_1_0      2u

/* P/A auto-exposure high-speed shutter denominator table (0xA02A61340). */
#define Z8_HS_RATE_AE_DENOM_C120     120u
#define Z8_HS_RATE_AE_DENOM_C140     160u
#define Z8_HS_RATE_AE_DENOM_C140_1_2 180u
#define Z8_HS_RATE_AE_DENOM_C140_1_0 250u

/* P/A auto-exposure C120 shutter floor in Tv * 192 units (stock 1/120 s). */
#define Z8_HS_RATE_TV192_PA_STOCK   0x52D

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
    uint32_t ds_218c;    /* DS 0x0000218C liveview photo/movie flag: 0 in photo */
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

/* 1 when C140 is enabled in a valid state block with an in-range numerator. */
int z8_hs_rate_c140_armed(const Z8HsRateState *st);

/* Slowest allowed shutter code (signed APEX Tv * 24) for C120 at b2 step_mode. */
int32_t z8_hs_rate_slowest_code(uint32_t step_mode, int c140_on);

/* Clamp a shutter code so it is never slower than slowest (larger is faster). */
int32_t z8_hs_rate_clamp_shutter(int32_t code, int32_t slowest);

/* Add one to a counter; 0xFFFFFFFF stays. Returns the new value. */
uint32_t z8_hs_rate_bump(uint32_t *counter);

uint32_t z8_hs_rate_state_bytes(void);

/* ---- the EL1 runtime (z8_hs_rate_runtime.c) and its zero-overhead stub ----
 * A build without --with-nfp links the stub: engaged is 0, c40_num and
 * post_limit answer 0, state is NULL and hw_apply does nothing. The stock
 * 30 and 120 fps stand. */

/* 1 while an override engages at the current position of the dial (C40 or
 * C140). */
int z8_hs_rate_engaged(void);

/* 1 while the frame that the develop step step_ctx works on was shot with an
 * override that is on. The release mode of the frame decides, not the dial:
 * a frame can wait in the buffer while the user turns the dial. A pointer
 * outside DRAM anywhere on the path makes it 0. */
int z8_hs_rate_frame_engaged(uint64_t step_ctx);

/* 1 while the MakerNote writer metadata source meta_src belongs to a frame
 * shot with an override that is on (reads *(meta_src + 0x08) -> +0x24A0).
 * A NULL or out-of-DRAM pointer anywhere on the path makes it 0. */
int z8_hs_rate_meta_engaged(uint64_t meta_src);

/* The rate numerator of the C30 kind of query (kind 2, index 4): 0 for every
 * other query and while the override does not engage. Counts the query.
 * The trampoline z8_hs_rate_c40_fraction calls it. */
uint32_t z8_hs_rate_c40_num(uint32_t kind, uint32_t idx);

/* The rate numerator of the C120 kind of query (kind 14, index 0): 0 for
 * every other query and while the override does not engage. Counts the
 * query. The trampoline z8_hs_rate_c140_fraction calls it. */
uint32_t z8_hs_rate_c140_num(uint32_t kind, uint32_t idx);

/* The post-release count of a time option: ours while the override engages
 * and the option is below Max, else the stock count. The trampoline
 * z8_hs_rate_post_limit_entry calls it. */
uint32_t z8_hs_rate_post_limit(uint32_t option);

/* C120 slowest shutter floor for the stock capability calculator (0x40EF0248):
 * 0xB0 (1/160 s) when C140 is armed, else stock 0xA8 (1/125 s). The stock
 * filter loop at 0x40EF0354 picks 1/160, 1/180 or 1/250 by b2 step. */
uint32_t z8_hs_rate_shutter_floor_code(void);

/* P/A auto-exposure high-speed shutter denominator (0x40ED3108): 160 when
 * hs_idx == 1 (C120) and C140 is armed, else stock_denom unchanged. */
uint32_t z8_hs_rate_ae_denom(uint32_t hs_idx, uint32_t stock_denom);

/* Exposure-engine Tv * 192 C120 shutter floor (0x40D8309C liveview 120 fps
 * branch and 0x40D849EC HSFC P/S/A/M table 0xA029E6B10): raises stock 0x52E
 * (1/120 s) to 0x580 (1/160), 0x5A0 (1/180) or 0x600 (1/250) by b2 EV step
 * while C140 is armed in photo mode, else returns stock_tv192 unchanged. */
int32_t z8_hs_rate_exp_lv_tv192(int32_t stock_tv192);
int32_t z8_hs_rate_exp_hs_tv192(int32_t stock_tv192);
int32_t z8_hs_rate_exp_lv_tv_clamp(int32_t stock_tv192);

/* P/A auto-exposure C120 shutter floor & clamp in Tv * 192 units
 * (0x40D77170, 0x40D79A18, 0x40D78278): raises stock 0x52D (1/120 s) to
 * 0x580 (1/160), 0x5A0 (1/180) or 0x600 (1/250) by b2 EV step while C140 is
 * armed in photo mode. */
int32_t z8_hs_rate_exp_pa_floor(void);
int32_t z8_hs_rate_exp_pa_clamp(int32_t tv192);

/* The state block. NULL without an address (the stub). */
volatile Z8HsRateState *z8_hs_rate_state(void);

/* The menu side. 1 switches an option on, anything else off. Both off,
 * which is also the safe bypass, zeroes the whole block. */
void z8_hs_rate_hw_apply(uint32_t c30_rate, uint32_t c120_rate);

#ifdef __cplusplus
}
#endif

#endif /* Z8_HS_RATE_ABI_H */
