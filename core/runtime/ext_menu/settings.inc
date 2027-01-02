/* SPDX-License-Identifier: GPL-3.0-only */
/* One writer, the extension settings worker. Logical keys retain their old
 * names and record codecs. Never reinterpret a disabled feature's bytes. */
enum { CFG_MAGIC = 0x31474643u, CFG_RECORDS = 64 };
typedef struct {
    char key[13];
    uint8_t size, reserved[2], value[128];
} CfgEntry;
typedef struct {
    uint32_t magic, seq, count, crc;
    CfgEntry item[CFG_RECORDS];
} CfgImage;
_Static_assert(sizeof(CfgImage) == 9232, "CFG1 wire layout");
typedef struct {
    _Alignas(64) CfgImage current;
    _Alignas(64) CfgImage scratch;
    uint32_t epoch;
    char drive;
    uint8_t slot, ready, read_only;
} CfgStore;

static uint32_t cfg_bytes(const CfgImage *p) { return 16u + p->count * sizeof(CfgEntry); }
static uint32_t cfg_crc(CfgImage *p) {
    uint32_t saved = p->crc;
    p->crc = 0;
    uint32_t result = ext_crc32_ieee((const uint8_t *)p, cfg_bytes(p));
    p->crc = saved;
    return result;
}
static int cfg_equal(const char *a, const char *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}
static int cfg_key(const char *name) {
    static const char *const fixed[] = {"FLMSIM",  "FXLUT", "PORT",  "SQ",
                                        "FACECFG", "AFOPT", "SCSEL", "IMGRID"};
    if (cfg_equal(name, "live-z8.0") || cfg_equal(name, "live-z8.1"))
        return 1;
    const uint32_t count = sizeof fixed / sizeof fixed[0];
    for (uint32_t i = 0; i < count + z8_feature_count; ++i) {
        const char *s = i < count ? fixed[i] : z8_features[i - count].file;
        if (!*s)
            continue;
        const char *n = name;
        while (*s && *s == *n) {
            ++s;
            ++n;
        }
        if (!*s && (*n == '0' || *n == '1') && cfg_equal(n + 1, ".CFG"))
            return 1;
    }
    return 0;
}
static CfgEntry *cfg_find(CfgImage *p, const char *name) {
    for (uint32_t i = 0; i < p->count; ++i)
        if (cfg_equal(p->item[i].key, name))
            return &p->item[i];
    return NULL;
}
static int cfg_valid(CfgImage *p, uint32_t bytes) {
    if (bytes < 16 || p->magic != CFG_MAGIC || p->count > CFG_RECORDS || cfg_bytes(p) != bytes ||
        p->crc != cfg_crc(p))
        return 0;
    for (uint32_t i = 0; i < p->count; ++i) {
        CfgEntry *e = p->item + i;
        if (!e->key[0] || e->key[12] || !e->size || e->size > sizeof e->value || cfg_find(p, e->key) != e)
            return 0;
    }
    return 1;
}
static int cfg_put(CfgImage *p, const char *name, const void *src, uint32_t bytes) {
    if (!bytes || bytes > 128)
        return 0;
    uint32_t n = 0;
    while (name[n])
        if (++n > 12)
            return 0;
    CfgEntry *e = cfg_find(p, name);
    if (!e) {
        if (p->count == CFG_RECORDS)
            return 0;
        e = &p->item[p->count++];
    }
    memset(e, 0, sizeof *e);
    memcpy(e->key, name, n);
    memcpy(e->value, src, bytes);
    e->size = bytes;
    return 1;
}
static void cfg_path(char path[64], char drive, unsigned slot) {
    make_fen_path(path, drive, slot ? "Z8SET1.CFG" : "Z8SET0.CFG");
}
/* Missing, torn and inaccessible are distinct. Never overwrite a bank
 * which could hold a newer snapshot after an I/O error or version change. */
static int cfg_bank(CfgStore *s, unsigned slot) {
    char path[64];
    cfg_path(path, s->drive, slot);
    int32_t fd = ROM_CARD_OPEN(path, 0, 0x20);
    if ((uint32_t)fd == 0x80000010u)
        return 0;
    if (fd < 0 || (uint32_t)fd == 0x7fff0000u)
        return -1;
    uint32_t got = 0, cap = sizeof(s->scratch);
    uint32_t rc = 0;
    while (got < cap) {
        uint32_t n = 0;
        rc = ROM_CARD_READ(fd, (uint8_t *)&s->scratch + got, cap - got, &n);
        if (rc || !n)
            break;
        if (n > cap - got) {
            rc = 1;
            break;
        }
        got += n;
    }
    uint32_t closed = ROM_CARD_CLOSE(fd);
    if (rc || closed || got > cap)
        return -1;
    if (got >= 4 && s->scratch.magic != CFG_MAGIC)
        return -1;
    return cfg_valid(&s->scratch, got) ? 1 : 2;
}
static int cfg_mount(CfgStore *s, char drive) {
    s->ready = s->read_only = 0;
    s->drive = drive;
    s->epoch = cfg_epoch();
    s->slot = 1;
    s->current.magic = CFG_MAGIC;
    s->current.count = s->current.seq = s->current.crc = 0;
    int found = 0, torn = 0;
    for (unsigned slot = 0; slot < 2; ++slot) {
        int rc = cfg_bank(s, slot);
        if (rc < 0)
            s->read_only = 1;
        if (rc == 2)
            ++torn;
        if (rc == 1 && (!found || (int32_t)(s->scratch.seq - s->current.seq) > 0)) {
            memcpy(&s->current, &s->scratch, cfg_bytes(&s->scratch));
            s->slot = slot;
            found = 1;
        }
    }
    if (s->epoch != cfg_epoch() || (!found && (torn == 2 || s->read_only)))
        return 0;
    s->ready = 1;
    return 1;
}
/* False while a bank that cannot be read might hold a newer snapshot. */
static int cfg_store_complete(const CfgStore *s) {
    return s->ready && !s->read_only && s->epoch == cfg_epoch();
}
static int cfg_store_get(CfgStore *s, const char *path, void *dst, uint32_t cap, uint32_t *got) {
    if (got)
        *got = 0;
    if (!s->ready || s->drive != *path || s->epoch != cfg_epoch())
        return 0;
    CfgEntry *e = cfg_find(&s->current, path + 9);
    if (!e) {
        /* Lazy migration. Reads never write media or remove old files. */
        uint32_t n = 0;
        if (!legacy_read(path, dst, cap, &n) || !n || n > cap || s->epoch != cfg_epoch())
            return 0;
        (void)cfg_put(&s->current, path + 9, dst, n);
        if (got)
            *got = n;
        return 1;
    }
    if (cap < e->size)
        return 0;
    memcpy(dst, e->value, e->size);
    if (got)
        *got = e->size;
    return 1;
}
static int cfg_store_save(CfgStore *s, const char *path, const void *src, uint32_t bytes) {
    if (!s->ready || s->read_only || s->drive != *path || s->epoch != cfg_epoch() || !cfg_writable())
        return 0;
    CfgImage *p = &s->scratch;
    memcpy(p, &s->current, cfg_bytes(&s->current));
    if (!cfg_put(p, path + 9, src, bytes))
        return 0;
    p->seq++;
    p->crc = cfg_crc(p);
    uint32_t size = cfg_bytes(p), crc = p->crc;
    char out[64];
    cfg_path(out, s->drive, s->slot ^ 1u);
    nf_dcache_clean(p, size);
    if (s->epoch != cfg_epoch() || !cfg_writable())
        return 0;
    int32_t fd = ROM_CARD_OPEN(out, 0x301u, 0x20u);
    if (fd < 0 || (uint32_t)fd == 0x7fff0000u)
        return 0;
    uint32_t done = 0;
    uint32_t rc = ROM_CARD_WRITE(fd, p, size, &done, NULL);
    uint32_t closed = ROM_CARD_CLOSE(fd);
    if (rc || closed || done != size || s->epoch != cfg_epoch() || !cfg_writable() ||
        cfg_bank(s, s->slot ^ 1u) != 1 || p->crc != crc || p->seq != s->current.seq + 1u ||
        s->epoch != cfg_epoch() || !cfg_writable())
        return 0;
    memcpy(&s->current, p, size);
    s->slot ^= 1;
    return 1;
}
