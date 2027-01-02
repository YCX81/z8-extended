// SPDX-License-Identifier: GPL-3.0-only
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <zlib.h>
#include "z8_features.h"
const Z8Feature z8_features[] = {{.file = "GYROFLO"}, {.file = ""}};
const uint32_t z8_feature_count = 2;
static uint32_t ext_crc32_ieee(const uint8_t *p, uint32_t n) { return crc32(0, p, n); }
static unsigned epoch, blocked, partial, fault, change, writes;
static uint32_t cfg_epoch(void) { return epoch; }
static int cfg_writable(void) { return !blocked; }
static void nf_dcache_clean(const void *p, uint32_t n) {
    (void)p;
    (void)n;
}
static void make_fen_path(char out[64], char drive, const char *name) {
    snprintf(out, 64, "%c:\\FWEXT\\%s", drive, name);
}
static uint8_t disk[4][10000];
static uint32_t sizes[4], cursor;
static int32_t ROM_CARD_OPEN(const char *path, unsigned mode, unsigned attr) {
    assert(attr == 32 && !strncmp(path + 9, "Z8SET", 5));
    int i = (path[0] == 'B') * 2 + path[14] - '0';
    assert(i >= 0 && i < 4);
    if (mode) {
        sizes[i] = 0;
        ++writes;
    } else if (fault)
        return -1;
    else if (!sizes[i])
        return (int32_t)0x80000010u;
    cursor = 0;
    return i;
}
static int ROM_CARD_READ(int fd, void *p, uint32_t cap, uint32_t *n) {
    if (cap > 123)
        cap = 123;
    *n = sizes[fd] - cursor < cap ? sizes[fd] - cursor : cap;
    memcpy(p, disk[fd] + cursor, *n);
    cursor += *n;
    return 0;
}
static int ROM_CARD_WRITE(int fd, void *p, uint32_t n, uint32_t *done, void *arg) {
    assert(!arg && n <= sizeof disk[fd]);
    if (partial)
        n /= 2;
    sizes[fd] = *done = n;
    memcpy(disk[fd], p, n);
    if (change)
        ++epoch;
    return 0;
}
static int ROM_CARD_CLOSE(int fd) {
    (void)fd;
    return 0;
}
static unsigned legacy = 1;
static int legacy_read(const char *path, void *dst, uint32_t cap, uint32_t *got) {
    if (!legacy || strcmp(path, "A:\\FWEXT\\GYROFLO0.CFG") || cap < 64)
        return 0;
    memset(dst, 42, 64);
    *got = 64;
    return 1;
}
#include "../core/runtime/ext_menu/settings.inc"
int main(void) {
    CfgStore store;
    const char *a = "A:\\FWEXT\\GYROFLO0.CFG", *b = "A:\\FWEXT\\IMGRID1.CFG";
    uint8_t data[128] = {0};
    uint32_t n;
    assert(cfg_key(a + 9) && cfg_key(b + 9) && cfg_key("AFOPT0.CFG") && cfg_key("live-z8.1"));
    assert(!cfg_key("0.CFG") && !cfg_key("PRIVATE.CFG") && !cfg_key("OTHER.BIN"));
    assert(!cfg_key("SLTCARD0.CFG") && !cfg_key("FACEGAL2.BIN") && !cfg_key("GYROFLO2.CFG"));
    assert(cfg_mount(&store, 'A') && cfg_store_get(&store, a, data, 64, &n) && n == 64 && data[0] == 42 &&
           !writes);
    assert(cfg_store_complete(&store));
    memset(data, 7, 108);
    assert(cfg_store_save(&store, b, data, 108));
    legacy = 0;
    assert(cfg_mount(&store, 'A') && cfg_store_get(&store, a, data, 64, &n) && data[0] == 42);
    assert(cfg_store_get(&store, b, data, 108, &n) && n == 108 && data[0] == 7);
    assert(!cfg_store_get(&store, b, data, 64, &n) && !n);
    assert(!cfg_store_save(&store, a, data, 129));
    blocked = 1;
    assert(!cfg_store_save(&store, b, data, 108));
    blocked = 0;
    data[0] = 8;
    partial = 1;
    assert(!cfg_store_save(&store, b, data, 108));
    partial = 0;
    assert(cfg_mount(&store, 'A') && cfg_store_get(&store, b, data, 108, &n) && data[0] == 7);
    data[0] = 9;
    assert(cfg_store_save(&store, b, data, 108));
    disk[1][40] ^= 1;
    assert(cfg_mount(&store, 'A') && cfg_store_get(&store, b, data, 108, &n) && data[0] == 7);
    assert(cfg_store_get(&store, a, data, 64, &n) && data[0] == 42);
    disk[1][0] ^= 1;
    assert(cfg_mount(&store, 'A') && store.read_only && !cfg_store_save(&store, a, data, 64));
    assert(!cfg_store_complete(&store));
    disk[1][0] ^= 1;
    fault = 1;
    assert(!cfg_mount(&store, 'A') && !cfg_store_save(&store, a, data, 64) && !cfg_store_complete(&store));
    fault = 0;
    assert(cfg_mount(&store, 'B') && !cfg_store_get(&store, a, data, 64, &n));
    assert(!cfg_store_save(&store, a, data, 64));
    assert(cfg_mount(&store, 'A'));
    change = 1;
    assert(!cfg_store_save(&store, a, data, 64) && !cfg_store_get(&store, a, data, 64, &n));
    assert(!cfg_store_complete(&store));
    assert(!cfg_store_save(&store, a, data, 64));
    change = 0;
    assert(cfg_mount(&store, 'B'));
    store.current.seq = UINT32_MAX - 1;
    assert(cfg_store_save(&store, "B:\\FWEXT\\AFOPT0.CFG", data, 64));
    assert(cfg_store_save(&store, "B:\\FWEXT\\AFOPT1.CFG", data, 64));
    assert(cfg_mount(&store, 'B') && store.current.seq == 0 && store.current.count == 2);
    for (unsigned i = 2; i < CFG_RECORDS; i++) {
        char name[13];
        snprintf(name, 13, "TEST%u.CFG", i);
        assert(cfg_put(&store.current, name, data, 64));
    }
    assert(!cfg_store_save(&store, "B:\\FWEXT\\SQ0.CFG", data, 32));
    assert(cfg_store_save(&store, "B:\\FWEXT\\AFOPT1.CFG", data, 64));
    assert(cfg_mount(&store, 'B') && store.current.count == CFG_RECORDS);
    puts("PASS: shared settings, migration, CRC fallback, torn write, source change, full store and wrap");
}
