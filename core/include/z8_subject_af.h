/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef Z8_SUBJECT_AF_H
#define Z8_SUBJECT_AF_H

#include <stdint.h>

/* Orthogonal photo AF-area unlock bitmask exported by modules/subject-af.
 * Consumers such as bird-af must AND these bits with their own subject check.
 * When subject-af is disabled (--disable subject-af), absent stubs return 0. */
#define Z8_SUBJECT_AF_AREA_SINGLE   (1u << 1)
#define Z8_SUBJECT_AF_AREA_DYNAMIC  (1u << 2)

uint32_t z8_subject_af_photo_areas(void);

/* Returns 1 when subject-af is active and the user explicitly disabled subject
 * detection for a stock-enabled AF-area mode (Photo: Wide-S/L/C1/C2, 3D, Auto;
 * Video: Wide-S/L/C1/C2, Subject-tracking, Auto). Returns 0 when inactive,
 * in Safe Bypass, or when subject-af is disabled (absent = 0). */
uint32_t z8_subject_af_area_blocked(uint32_t is_video, uint32_t area);

#endif /* Z8_SUBJECT_AF_H */
