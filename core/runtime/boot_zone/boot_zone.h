/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Start-up support for the feature zone (docs/architecture.md, "Feature zone").
 *
 * The stock boot code copies two parts of the firmware from flash to DRAM and maps the copies
 * over the flash addresses. After a restart that keeps DRAM it skips the copy and trusts what is
 * there. The two entries below add the feature zone to the copy, and let the skip happen only if
 * the copies in DRAM come from this build and are complete.
 */
#ifndef Z8_BOOT_ZONE_H
#define Z8_BOOT_ZONE_H

#include <stdint.h>

/* Inside the DRAM copy of 0x40168000..0x4018D128, over zero filler that nothing reads. Every full
 * copy, also one by a firmware without this code, clears it. */
#define Z8_BOOT_MARK_VA      UINT64_C(0xA10C00380)
#define Z8_BOOT_MARK_MAGIC   0x4B4D425Au   /* 'ZBMK' */
#define Z8_BOOT_MARK_FIRST   0x5453465Au   /* 'ZFST': the first segment is complete */

typedef struct Z8BootMark {
    uint32_t magic;       /* +0x00: written last */
    uint32_t build;       /* +0x04: build ID of the firmware the copies come from */
    uint32_t first;       /* +0x08 */
    uint32_t spare[13];
} Z8BootMark;

_Static_assert(sizeof(Z8BootMark) == 64, "Z8BootMark must be one cache line");

/* A flash range that is copied to DRAM. Empty if lo == hi. */
typedef struct Z8BootRange {
    const uint8_t *lo;
    const uint8_t *hi;
} Z8BootRange;

/* The first range is the code of the feature zone. The second is free for an image that is
 * composed on top of this one. */
extern const Z8BootRange z8_boot_ranges[2];

/* `retained` is the stock decision. Returns the one to use: 1 skips the copies. Clears the
 * writable state of all features on every start. */
uint32_t z8_boot_check(uint32_t retained);

/* Replaces the stock copy of a segment. 0 is the first one, 1 the last. */
uint32_t z8_boot_copy(uint32_t channel, uint64_t to, uint64_t from, uint32_t bytes, uint32_t segment);

#endif /* Z8_BOOT_ZONE_H */
