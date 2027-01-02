/* SPDX-License-Identifier: GPL-3.0-only */
/* See core/include/z8_features.h. The state is zero after every start, which means off. */
#include "z8_features.h"

#include <stddef.h>

extern uint32_t ext_crc32_ieee(const uint8_t *p, uint32_t n);

/* Two logical records per module. The active FWEXT store publishes shared snapshots. */
typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t bytes;
    uint32_t seq;
    uint32_t crc;                /* of the whole file with this field zero */
    uint8_t value[48];
} SettingsFile;

_Static_assert(sizeof(SettingsFile) == 64, "the size is part of the format");
_Static_assert(offsetof(SettingsFile, value) == 16, "the layout is part of the format");

#define FILE_VERSION     1u
#define FILE_BYTES_SHORT 32u     /* accepted when reading */

static uint32_t g_system;        /* Z8_SYSTEM_* */

uint32_t z8_system_state(void)
{
    return __atomic_load_n(&g_system, __ATOMIC_ACQUIRE);
}

static uint32_t file_crc(SettingsFile *f, uint32_t bytes)
{
    uint32_t was = f->crc, crc;

    f->crc = 0;
    crc = ext_crc32_ieee((const uint8_t *)f, bytes);
    f->crc = was;
    return crc;
}

static void file_name(char out[13], const Z8Feature *f, uint32_t slot)
{
    static const char tail[] = "0.CFG";
    uint32_t n = 0;

    for (; f->file[n]; n++)
        out[n] = f->file[n];
    for (uint32_t i = 0; i < sizeof tail; i++)
        out[n + i] = tail[i];
    out[n] = (char)('0' + slot);
}

static int file_read(const Z8Feature *f, uint32_t slot, SettingsFile *file)
{
    char name[13];
    uint32_t got;

    file_name(name, f, slot);
    got = z8_file_read(name, file, sizeof *file);
    if ((got != sizeof *file && got != FILE_BYTES_SHORT) || file->magic != f->magic ||
        file->version != FILE_VERSION || file->bytes != got || file->crc != file_crc(file, got))
        return 0;
    for (uint32_t i = 0; i < f->values; i++)
        if (file->value[i] > f->max[i])
            return 0;
    return 1;
}

static void set(uint32_t feature, uint32_t i, uint32_t value)
{
    __atomic_store_n(&z8_feature_state[feature].value[i], (uint8_t)value, __ATOMIC_RELEASE);
}

static void apply(uint32_t feature)
{
    uint8_t values[Z8_FEATURE_VALUES];

    if (z8_features[feature].apply) {
        z8_features_get(feature, values);
        z8_features[feature].apply(values);
    }
}

#ifndef Z8_ALL_CONFIGS_PERSIST
static uint32_t session_epoch;

uint32_t z8_features_session_epoch(void)
{
    return __atomic_load_n(&session_epoch, __ATOMIC_ACQUIRE);
}

static void expire_session(void)
{
    __atomic_add_fetch(&session_epoch, 1u, __ATOMIC_RELEASE);
}
#else
static inline void expire_session(void) {}
#endif

void z8_features_load(void)
{
    for (uint32_t n = 0; n < z8_feature_count; n++) {
        const Z8Feature *f = &z8_features[n];
        Z8FeatureState *s = &z8_feature_state[n];
        uint32_t found = 0;

        s->seq = 0;
        s->slot = 0;
        __atomic_store_n(&s->changed, 0u, __ATOMIC_RELEASE);
        for (uint32_t i = 0; i < Z8_FEATURE_VALUES; i++)
            set(n, i, 0);
#ifndef Z8_ALL_CONFIGS_PERSIST
        if (!f->file[0])
            continue;  /* Never import a previous session from either slot. */
#endif
        for (uint32_t slot = 0; f->values && slot < 2u; slot++) {
            SettingsFile file;

            if (file_read(f, slot, &file) && (!found || file.seq > s->seq)) {
                found = 1;
                s->seq = file.seq;
                s->slot = (uint8_t)slot;
                for (uint32_t i = 0; i < f->values; i++)
                    set(n, i, file.value[i]);
            }
        }
    }
    expire_session();
    __atomic_store_n(&g_system, Z8_SYSTEM_READY, __ATOMIC_RELEASE);
    for (uint32_t n = 0; n < z8_feature_count; n++)
        apply(n);
}

uint32_t z8_features_save(void)
{
    uint32_t result = 0;

    if (z8_system_state() != Z8_SYSTEM_READY)
        return 0;
    for (uint32_t n = 0; n < z8_feature_count; n++) {
        const Z8Feature *f = &z8_features[n];
        Z8FeatureState *s = &z8_feature_state[n];
        SettingsFile file;
        uint8_t *raw = (uint8_t *)&file;
        char name[13];

        /* A change after this point sets the mark again. */
        if (!__atomic_load_n(&s->changed, __ATOMIC_ACQUIRE))
            continue;
        __atomic_store_n(&s->changed, 0u, __ATOMIC_SEQ_CST);
#ifndef Z8_ALL_CONFIGS_PERSIST
        if (!f->file[0])
            continue;
#endif
        for (uint32_t i = 0; i < sizeof file; i++)
            raw[i] = 0;
        file.magic = f->magic;
        file.version = FILE_VERSION;
        file.bytes = sizeof file;
        file.seq = ++s->seq;
        for (uint32_t i = 0; i < f->values; i++)
            file.value[i] = __atomic_load_n(&s->value[i], __ATOMIC_SEQ_CST);
        file.crc = file_crc(&file, sizeof file);
        file_name(name, f, s->slot ^ 1u);
        if (z8_file_write(name, &file, sizeof file)) {
            s->slot ^= 1u;
            result += 1u;
        } else {
            result += 1u << 16;
        }
    }
    return result;
}

void z8_features_reset(void)
{
    expire_session();
    if (z8_system_state() != Z8_SYSTEM_READY)
        return;
    for (uint32_t n = 0; n < z8_feature_count; n++) {
        if (!z8_features[n].values)
            continue;
        for (uint32_t i = 0; i < z8_features[n].values; i++)
            set(n, i, 0);
        __atomic_store_n(&z8_feature_state[n].changed, 1u, __ATOMIC_SEQ_CST);
        apply(n);
    }
}

void z8_features_off(void)
{
    expire_session();
    __atomic_store_n(&g_system, Z8_SYSTEM_STOCK, __ATOMIC_RELEASE);
    for (uint32_t n = 0; n < z8_feature_count; n++)
        apply(n);
}

void z8_features_get(uint32_t feature, uint8_t values[Z8_FEATURE_VALUES])
{
    uint32_t on = z8_system_state() == Z8_SYSTEM_READY;

    for (uint32_t i = 0; i < Z8_FEATURE_VALUES; i++)
        values[i] = on ? __atomic_load_n(&z8_feature_state[feature].value[i], __ATOMIC_ACQUIRE) : 0;
}

void z8_features_press(uint32_t feature, const Z8FeatureRow *row)
{
    uint8_t values[Z8_FEATURE_VALUES];
    uint32_t next;

    if (feature >= z8_feature_count || !row || !row->count ||
        row->value >= z8_features[feature].values || z8_system_state() != Z8_SYSTEM_READY)
        return;
    z8_features_get(feature, values);
    next = values[row->value] + 1u;
    z8_features_select(feature, row, next < row->count ? next : 0);
}

void z8_features_select(uint32_t feature, const Z8FeatureRow *row, uint32_t choice)
{
    if (feature >= z8_feature_count || !row || choice >= row->count ||
        row->value >= z8_features[feature].values || choice > z8_features[feature].max[row->value] ||
        z8_system_state() != Z8_SYSTEM_READY)
        return;
    set(feature, row->value, choice);
    __atomic_store_n(&z8_feature_state[feature].changed, 1u, __ATOMIC_SEQ_CST);
    apply(feature);
}

int z8_features_store(void (*feature_apply)(const uint8_t *values), const uint8_t *values)
{
    for (uint32_t n = 0; n < z8_feature_count; n++) {
        const Z8Feature *f = &z8_features[n];

        if (f->apply != feature_apply)
            continue;
        for (uint32_t i = 0; i < f->values; i++)
            if (values[i] > f->max[i])
                return 0;
        if (z8_system_state() != Z8_SYSTEM_READY)
            return 0;
#ifndef Z8_ALL_CONFIGS_PERSIST
        /* Even a same-mode write can race a card edge and restore stale
         * auxiliary permissions. Only the GUI edits this group. */
        if (!f->file[0])
            return 0;
#endif
        for (uint32_t i = 0; i < f->values; i++)
            set(n, i, values[i]);
        __atomic_store_n(&z8_feature_state[n].changed, 1u, __ATOMIC_SEQ_CST);
        return 1;
    }
    return 0;
}

const uint16_t *z8_feature_text(uint32_t language, uint32_t id, uint32_t *bytes)
{
    const Z8Text *t;
    const uint16_t *s;
    uint32_t n = 0;

    if (id - Z8_TEXT_FIRST >= z8_feature_text_count)
        return NULL;
    t = &z8_feature_texts[id - Z8_TEXT_FIRST];
    s = language == 0u ? t->ja : language == 8u ? t->sc : language == 9u ? t->tc : t->en;
    while (s[n])
        n++;
    *bytes = 2u * n;
    return s;
}

const uint8_t *z8_feature_icon(uint32_t id, uint32_t *bytes)
{
    if (id - Z8_ICON_FIRST >= z8_feature_icon_count)
        return NULL;
    *bytes = z8_feature_icons[id - Z8_ICON_FIRST].bytes;
    return z8_feature_icons[id - Z8_ICON_FIRST].png;
}

/* Check whether any value-bearing leaf row inside a sub-page differs from 0.
 * features.py enforces at most one level of sub-page nesting (no recursion needed). */
static uint32_t feature_row_any(const Z8FeatureRow *row, const uint8_t *values)
{
    uint32_t any = 0;

    if (row->rows && row->row_count) {
        for (uint32_t i = 0; i < row->row_count; i++) {
            const Z8FeatureRow *child = &row->rows[i];
            if (child->count && child->value < Z8_FEATURE_VALUES)
                any |= values[child->value];
        }
        return any;
    }
    if (row->count && row->value < Z8_FEATURE_VALUES)
        return values[row->value];
    return 0;
}

uint32_t z8_features_choice(const Z8FeatureRow *row, const uint8_t *values)
{
    uint32_t any = 0;

    if (row->value != Z8_ROW_ANY)
        return values[row->value];
    if (row->rows && row->row_count)
        return feature_row_any(row, values) != 0;
    for (uint32_t i = 0; i < Z8_FEATURE_VALUES; i++)
        any |= values[i];
    return any != 0;
}

#ifndef Z8_ALL_CONFIGS_PERSIST
void z8_features_revoke_session(void)
{
    expire_session();
    for (uint32_t n = 0; n < z8_feature_count; n++) {
        const Z8Feature *f = &z8_features[n];

        if (!f->values || f->file[0])
            continue;
        for (uint32_t i = 0; i < f->values; i++)
            set(n, i, 0);
        __atomic_store_n(&z8_feature_state[n].changed, 0u, __ATOMIC_RELEASE);
        apply(n);  /* Revoke before notifying any lifecycle handler. */
    }
}
#endif

void z8_features_event(uint32_t event)
{
#ifndef Z8_ALL_CONFIGS_PERSIST
    if (event == Z8_EVENT_START || event == Z8_EVENT_CARD ||
        event == Z8_EVENT_SHUTDOWN || event == Z8_EVENT_RESUME)
        z8_features_revoke_session();
#endif
    for (uint32_t i = 0; i < z8_feature_event_count; i++)
        if (z8_feature_events[i].event == event)
            z8_feature_events[i].handler();
}
