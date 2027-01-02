/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * What core/runtime/features/z8_features.c needs around it on the host: a card in memory and the CRC.
 * Also three settings files as the builds before z8_features.c wrote them, byte for byte.
 */
#ifndef FEATURES_CARD_H
#define FEATURES_CARD_H

#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "z8_features.h"

typedef struct {
    char name[13];
    uint8_t data[128];
    uint32_t bytes;
} CardFile;

static CardFile card[8];
static uint32_t card_reads, card_writes;
static uint32_t card_fail;               /* 1: a write does nothing. 2: it stops half way */
static uint32_t card_unreadable;         /* part of the store cannot be read */
static void (*card_during_write)(void);
static char card_last[13];               /* the file of the last write */

static inline CardFile *card_file(const char *name)
{
    for (uint32_t i = 0; i < 8u; i++)
        if (!strcmp(card[i].name, name))
            return &card[i];
    return NULL;
}

static inline void card_put(const char *name, const void *from, uint32_t bytes)
{
    CardFile *f = card_file(name);

    if (!f)
        f = card_file("");
    assert(f && bytes <= sizeof f->data && strlen(name) < sizeof f->name);
    strcpy(f->name, name);
    memcpy(f->data, from, bytes);
    f->bytes = bytes;
}

static inline void card_format(void)
{
    memset(card, 0, sizeof card);
    memset(card_last, 0, sizeof card_last);
    card_reads = card_writes = card_fail = card_unreadable = 0;
    card_during_write = NULL;
}

uint32_t z8_file_read(const char *name, void *to, uint32_t capacity)
{
    const CardFile *f = card_file(name);
    uint32_t bytes = f ? f->bytes : 0;

    assert(*name);
    card_reads++;
    if (bytes > capacity)
        bytes = capacity;
    if (bytes)
        memcpy(to, f->data, bytes);
    return bytes;
}

int z8_files_complete(void) { return !card_unreadable; }

int z8_file_write(const char *name, const void *from, uint32_t bytes)
{
    assert(*name && strlen(name) < sizeof card_last);
    card_writes++;
    strcpy(card_last, name);
    if (card_during_write)
        card_during_write();
    if (card_fail) {
        if (card_fail == 2u)
            card_put(name, from, bytes / 2u);
        return 0;
    }
    card_put(name, from, bytes);
    return 1;
}

uint32_t ext_crc32_ieee(const uint8_t *p, uint32_t n)
{
    uint32_t crc = 0xFFFFFFFFu;

    while (n--) {
        crc ^= *p++;
        for (uint32_t bit = 0; bit < 8u; bit++)
            crc = crc & 1u ? crc >> 1 ^ 0xEDB88320u : crc >> 1;
    }
    return ~crc;
}

/* Written by ext_hsrate_cfg_finalize(): C30 at 40 fps and C120 at 140 fps, then C120 at 140 fps only. */
static const uint8_t old_hsrate_41[64] = {
    0x5A, 0x48, 0x53, 0x31, 0x01, 0x00, 0x40, 0x00, 0x29, 0x00, 0x00, 0x00, 0xC7, 0x6E, 0x3E, 0x7A, 0x01, 0x01,
};
static const uint8_t old_hsrate_42[64] = {
    0x5A, 0x48, 0x53, 0x31, 0x01, 0x00, 0x40, 0x00, 0x2A, 0x00, 0x00, 0x00, 0x62, 0xB6, 0x30, 0x61, 0x00, 0x01,
};
/* Written by ext_dxfx_cfg_finalize(): on. */
static const uint8_t old_dxfx_7[32] = {
    0x5A, 0x44, 0x58, 0x31, 0x01, 0x00, 0x20, 0x00, 0x07, 0x00, 0x00, 0x00, 0x4D, 0x55, 0x04, 0xEC, 0x01,
};

#endif /* FEATURES_CARD_H */
