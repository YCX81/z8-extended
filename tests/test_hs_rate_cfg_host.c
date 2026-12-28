/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Host test for HSRATE0/1.CFG (ExtHsRateCfg) persistence codec in ext_cfg.c.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "ext_menu.h"

int main(void)
{
    ExtHsRateCfg cfg;

    assert(sizeof(ExtHsRateCfg) == 64u);

    /* Default is valid and leaves both speeds stock (0). */
    ext_hsrate_cfg_default(&cfg);
    assert(ext_hsrate_cfg_valid(&cfg) == 1);
    assert(cfg.magic == EXT_HSRATE_CFG_MAGIC);
    assert(cfg.version == EXT_HSRATE_CFG_VERSION);
    assert(cfg.bytes == EXT_HSRATE_CFG_BYTES);
    assert(cfg.seq == 0u);
    assert(cfg.c30_rate == 0u);
    assert(cfg.c120_rate == 0u);

    /* Valid 40 fps setting round-trips after finalize. */
    cfg.c30_rate = 1u;
    ext_hsrate_cfg_finalize(&cfg, 7u);
    assert(cfg.seq == 7u);
    assert(cfg.c30_rate == 1u);
    assert(cfg.c120_rate == 0u);
    assert(ext_hsrate_cfg_valid(&cfg) == 1);

    /* Valid 140 fps alone and 40+140 fps together round-trip after finalize. */
    cfg.c30_rate = 0u;
    cfg.c120_rate = 1u;
    ext_hsrate_cfg_finalize(&cfg, 70u);
    assert(cfg.c30_rate == 0u);
    assert(cfg.c120_rate == 1u);
    assert(ext_hsrate_cfg_valid(&cfg) == 1);

    cfg.c30_rate = 1u;
    cfg.c120_rate = 1u;
    ext_hsrate_cfg_finalize(&cfg, 71u);
    assert(cfg.c30_rate == 1u);
    assert(cfg.c120_rate == 1u);
    assert(ext_hsrate_cfg_valid(&cfg) == 1);

    /* Out-of-range c30_rate (2) fails valid; finalize clamps >1 to 1. */
    cfg.c30_rate = 2u;
    assert(ext_hsrate_cfg_valid(&cfg) == 0);
    ext_hsrate_cfg_finalize(&cfg, 8u);
    assert(cfg.c30_rate == 1u);
    assert(ext_hsrate_cfg_valid(&cfg) == 1);

    /* Out-of-range c120_rate (2) fails valid; finalize clamps >1 to 1. */
    cfg.c120_rate = 2u;
    assert(ext_hsrate_cfg_valid(&cfg) == 0);
    ext_hsrate_cfg_finalize(&cfg, 9u);
    assert(cfg.c120_rate == 1u);
    assert(ext_hsrate_cfg_valid(&cfg) == 1);

    /* Non-zero reserved byte fails valid; finalize clears reserved. */
    cfg.reserved[10] = 0x5Au;
    assert(ext_hsrate_cfg_valid(&cfg) == 0);
    ext_hsrate_cfg_finalize(&cfg, 10u);
    assert(cfg.reserved[10] == 0u);
    assert(ext_hsrate_cfg_valid(&cfg) == 1);

    /* Bad CRC32, magic, version, bytes, or NULL fail valid. */
    cfg.crc32 ^= 1u;
    assert(ext_hsrate_cfg_valid(&cfg) == 0);
    ext_hsrate_cfg_finalize(&cfg, 11u);
    cfg.magic ^= 1u;
    assert(ext_hsrate_cfg_valid(&cfg) == 0);
    ext_hsrate_cfg_finalize(&cfg, 12u);
    cfg.version = 2u;
    assert(ext_hsrate_cfg_valid(&cfg) == 0);
    ext_hsrate_cfg_finalize(&cfg, 13u);
    cfg.bytes = 32u;
    assert(ext_hsrate_cfg_valid(&cfg) == 0);
    assert(ext_hsrate_cfg_valid(NULL) == 0);

    printf("ALL HS-RATE CFG HOST TESTS PASSED\n");
    return 0;
}
