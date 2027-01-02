/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef SUBJECT_AF_FW_H
#define SUBJECT_AF_FW_H

#include <stdint.h>

/* Stock Nikon Z8 C 3.11 DRAM addresses and setting IDs. */
#define SAF_PHOTO_VIDEO_LEVER_VA      UINT64_C(0x0A03D7C94C) /* u32: 0=Photo, non-zero=Video */
#define SAF_PHOTO_DYN_SIZE_VA         UINT64_C(0x0A03D48524) /* u32: 0=Dyn-S, 1=Dyn-M, 2=Dyn-L */

#define SAF_SETTING_EFFECTIVE_SUBJECT 0x040021F6u
#define SAF_SETTING_PHOTO_SUBJECT     0x0600069Au
#define SAF_SETTING_VIDEO_SUBJECT     0x06001254u

/* Config value indices matching modules/subject-af/module.json (18 values, 0 = stock default). */
enum {
    SAF_VAL_ENABLE       = 0,
    SAF_VAL_PHOTO_SINGLE = 1,
    SAF_VAL_PHOTO_DYN_S  = 2,
    SAF_VAL_PHOTO_DYN_M  = 3,
    SAF_VAL_PHOTO_DYN_L  = 4,
    SAF_VAL_PHOTO_WIDE_S = 5,
    SAF_VAL_PHOTO_WIDE_L = 6,
    SAF_VAL_PHOTO_C1     = 7,
    SAF_VAL_PHOTO_C2     = 8,
    SAF_VAL_PHOTO_3D     = 9,
    SAF_VAL_PHOTO_AUTO   = 10,
    SAF_VAL_VIDEO_SINGLE = 11,
    SAF_VAL_VIDEO_WIDE_S = 12,
    SAF_VAL_VIDEO_WIDE_L = 13,
    SAF_VAL_VIDEO_C1     = 14,
    SAF_VAL_VIDEO_C2     = 15,
    SAF_VAL_VIDEO_TRACK  = 16,
    SAF_VAL_VIDEO_AUTO   = 17,
    SAF_VAL_COUNT        = 18
};

/* 11-bit domain mask layout (shared by photo_mask and video_mask). */
#define SAF_BIT_SINGLE        (1u << 0)  /* 0x001 */
#define SAF_BIT_DYN_S         (1u << 1)  /* 0x002 */
#define SAF_BIT_DYN_M         (1u << 2)  /* 0x004 */
#define SAF_BIT_DYN_L         (1u << 3)  /* 0x008 */
#define SAF_BIT_DYN_ANY       (SAF_BIT_DYN_S | SAF_BIT_DYN_M | SAF_BIT_DYN_L) /* 0x00E */
#define SAF_BIT_WIDE_S        (1u << 4)  /* 0x010 */
#define SAF_BIT_WIDE_L        (1u << 5)  /* 0x020 */
#define SAF_BIT_C1            (1u << 6)  /* 0x040 */
#define SAF_BIT_C2            (1u << 7)  /* 0x080 */
#define SAF_BIT_3D            (1u << 8)  /* 0x100 (Photo only) */
#define SAF_BIT_TRACK         (1u << 9)  /* 0x200 (Video only) */
#define SAF_BIT_AUTO          (1u << 10) /* 0x400 */

#define SAF_DOMAIN_MASK       0x7FFu
#define SAF_PHOTO_STOCK_MASK  (SAF_BIT_WIDE_S | SAF_BIT_WIDE_L | SAF_BIT_C1 | SAF_BIT_C2 | SAF_BIT_3D | SAF_BIT_AUTO)    /* 0x5F0 */
#define SAF_VIDEO_STOCK_MASK  (SAF_BIT_WIDE_S | SAF_BIT_WIDE_L | SAF_BIT_C1 | SAF_BIT_C2 | SAF_BIT_TRACK | SAF_BIT_AUTO) /* 0x6F0 */

/* 32-bit atomic .bss state word layout (0 = inactive / stock passthrough).
 *   [10:0]  photo_mask
 *   [12]    PHOTO_SINGLE_ON
 *   [13]    PHOTO_DYN_ANY_ON
 *   [14]    VIDEO_SINGLE_ON
 *   [26:16] video_mask
 *   [28]    ANY_SINGLE_ON  (PHOTO_SINGLE_ON | VIDEO_SINGLE_ON)
 *   [29]    ANY_DYN_ON     (PHOTO_DYN_ANY_ON)
 *   [31]    ACTIVE         (z8_system_state() == Z8_SYSTEM_READY && enable == 1)
 */
#define SAF_STATE_PHOTO_SHIFT       0u
#define SAF_STATE_VIDEO_SHIFT       16u
#define SAF_STATE_PHOTO_SINGLE_BIT  12u
#define SAF_STATE_PHOTO_DYN_BIT     13u
#define SAF_STATE_VIDEO_SINGLE_BIT  14u
#define SAF_STATE_ANY_SINGLE_BIT    28u
#define SAF_STATE_ANY_DYN_BIT       29u
#define SAF_STATE_ACTIVE_BIT        31u

extern uint32_t z8_subject_af_state;

uint32_t z8_subject_af_pack_state(uint32_t system_state, const uint8_t *values);

/* AAPCS64 stock wrappers defined via DEFINE_STOCK_CALL in src/trampolines.S. */
void z8_saf_stock_effective_changed(uint32_t count, const uint32_t *ids, uint32_t arg2);
void z8_saf_stock_settings_changed(uint32_t count, const uint32_t *ids);

#endif /* SUBJECT_AF_FW_H */
