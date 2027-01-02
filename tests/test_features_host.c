/* SPDX-License-Identifier: GPL-3.0-only */
/* core/runtime/features: settings files, menu presses, states and events, with tables written by hand. */
#include <stddef.h>
#include <stdio.h>

#include "features_card.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

enum { HSRATE, DXFX, LONGEST, PRESET, PLAIN, FEATURES };

/* ---- what the modules see ---- */

static struct { uint32_t calls, state; uint8_t values[Z8_FEATURE_VALUES]; } applied[FEATURES];
static uint32_t applies;

static void applied_by(uint32_t feature, const uint8_t *values)
{
    applies++;
    applied[feature].calls++;
    applied[feature].state = z8_system_state();
    memcpy(applied[feature].values, values, Z8_FEATURE_VALUES);
}

static void hsrate_apply(const uint8_t *values) { applied_by(HSRATE, values); }
static void dxfx_apply(const uint8_t *values) { applied_by(DXFX, values); }
static void longest_apply(const uint8_t *values) { applied_by(LONGEST, values); }
static void preset_apply(const uint8_t *values) { applied_by(PRESET, values); }

static void on_tick_values(const uint8_t *values) { (void)values; assert(0); }

static char order[16];

static void note(char c)
{
    size_t n = strlen(order);

    assert(n + 1u < sizeof order);
    order[n] = c;
    order[n + 1u] = 0;
}

static void on_start(void) { note('s'); }
static void on_start_too(void) { note('S'); }
static void on_shutdown(void) { note('d'); }
static void on_resume(void) { note('r'); }
static void on_card(void) { note('c'); }
static void on_tick(void) { note('t'); }
static void on_body_tick(void) { note('b'); }

/* ---- the tables ---- */

const Z8Feature z8_features[] = {
    [HSRATE] = {.apply = hsrate_apply, .magic = 0x3153485Au, .file = "HSRATE", .values = 2, .max = {1, 1}},
    [DXFX] = {.apply = dxfx_apply, .magic = 0x3158445Au, .file = "DXFX", .values = 1, .max = {1}},
    [LONGEST] = {.apply = longest_apply, .magic = 0x474E4F4Cu, .file = "LONGEST", .values = 16,
                 .max = {3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 254}},
    [PRESET] = {.apply = preset_apply, .magic = 0x3145525Au, .file = "PRESET", .values = 3, .max = {1, 3, 1},
                .defaults = {1, 2}},     /* on until the user turns it off */
    [PLAIN] = {.apply = NULL},           /* rows without settings */
};
const uint32_t z8_feature_count = FEATURES, z8_feature_menus = FEATURES;
Z8FeatureState z8_feature_state[FEATURES];
const Z8FeatureEvent z8_feature_events[] = {
    {Z8_EVENT_START, on_start}, {Z8_EVENT_SHUTDOWN, on_shutdown}, {Z8_EVENT_RESUME, on_resume},
    {Z8_EVENT_CARD, on_card}, {Z8_EVENT_TICK, on_tick}, {Z8_EVENT_START, on_start_too},
    {Z8_EVENT_BODY_TICK, on_body_tick},
};
const uint32_t z8_feature_event_count = COUNT(z8_feature_events);
const Z8Text z8_feature_texts[] = {
    {.en = u"One", .sc = u"\u4E00", .tc = u"\u58F9", .ja = u"\u3072\u3068"}, {.en = u"", .sc = u"", .tc = u"", .ja = u""}, {0}};
const uint32_t z8_feature_text_count = COUNT(z8_feature_texts) - 1u;
static const uint8_t picture[] = {1, 2, 3};
const Z8FeatureIcon z8_feature_icons[] = {{picture, sizeof picture}, {0}};
const uint32_t z8_feature_icon_count = COUNT(z8_feature_icons) - 1u;

static const Z8FeatureRow first = {.value = 0, .count = 2}, second = {.value = 1, .count = 2},
    four = {.value = 0, .count = 4}, last = {.value = 15, .count = 255}, read_only = {.value = 0, .count = 0},
    any = {.value = Z8_ROW_ANY, .count = 0};

/* ---- helpers ---- */

static void check_values(uint32_t feature, uint32_t v0, uint32_t v1)
{
    uint8_t now[Z8_FEATURE_VALUES], want[Z8_FEATURE_VALUES] = {(uint8_t)v0, (uint8_t)v1};

    memset(now, 0xA5, sizeof now);
    z8_features_get(feature, now);
    assert(!memcmp(now, want, sizeof now));
    if (z8_features[feature].apply)      /* the module always has the same settings */
        assert(!memcmp(applied[feature].values, want, sizeof want));
}

static void load(void)
{
    uint32_t before = applies;

    z8_features_load();
    assert(z8_system_state() == Z8_SYSTEM_READY);
    assert(applies == before + 4u);      /* every module once, and only when all is loaded */
    for (uint32_t i = 0; i < FEATURES; i++)
        assert(!z8_features[i].apply || applied[i].state == Z8_SYSTEM_READY);
}

static uint32_t u32_at(const uint8_t *p, uint32_t at)
{
    uint32_t v;

    memcpy(&v, p + at, sizeof v);
    return v;
}

static void seal(uint8_t *file, uint32_t bytes)
{
    uint32_t crc;

    memset(file + 12, 0, 4);
    crc = ext_crc32_ieee(file, bytes);
    memcpy(file + 12, &crc, 4);
}

/* ---- tests ---- */

static void test_starting(void)
{
    card_format();
    card_put("HSRATE0.CFG", old_hsrate_41, 64);
    z8_feature_state[HSRATE].value[0] = 1;
    z8_feature_state[HSRATE].changed = 1;
    assert(z8_system_state() == Z8_SYSTEM_STARTING);
    check_values(HSRATE, 0, 0);
    z8_features_press(HSRATE, &second);
    z8_features_reset();
    assert(z8_features_save() == 0);
    assert(!z8_feature_state[HSRATE].value[1] && z8_feature_state[HSRATE].value[0] == 1);
    assert(!z8_features_store(hsrate_apply, (const uint8_t[]){1, 1}));
    assert(!applies && !card_reads && !card_writes);
}

static void test_empty_card(void)
{
    card_format();
    load();
    assert(card_reads == 8u);            /* two files of each module with settings */
    for (uint32_t i = 0; i < FEATURES; i++)
        check_values(i, z8_features[i].defaults[0], z8_features[i].defaults[1]);
    assert(z8_features_save() == 0 && !card_writes);
}

static void test_defaults(void)
{
    uint8_t file[64];

    /* They count until the first save, which keeps every setting of the module. */
    card_format();
    load();
    check_values(PRESET, 1, 2);
    z8_features_press(PRESET, &first);
    check_values(PRESET, 0, 2);
    assert(z8_features_save() == 1u && !strcmp(card_last, "PRESET1.CFG"));
    load();
    check_values(PRESET, 0, 2);          /* off stays off */

    /* The same in safe mode and without a card: stock, whatever the module wants. */
    z8_features_off();
    check_values(PRESET, 0, 0);
    z8_features_reset();
    check_values(PRESET, 0, 0);
    assert(z8_features_save() == 0);

    /* One readable file is enough, and damaged settings may have said off. */
    memcpy(file, card_file("PRESET1.CFG")->data, 64);
    file[16] ^= 1u;
    card_put("PRESET0.CFG", file, 64);
    load();
    check_values(PRESET, 0, 2);
    card_put("PRESET1.CFG", file, 64);
    load();
    check_values(PRESET, 0, 0);

    /* Missing and unreadable are not the same. */
    card_format();
    card_unreadable = 1;
    load();
    check_values(PRESET, 0, 0);
    card_unreadable = 0;
    load();
    check_values(PRESET, 1, 2);

    z8_features_select(PRESET, &first, 0);
    z8_features_reset();
    check_values(PRESET, 1, 2);
}

static void test_files_of_earlier_builds(void)
{
    card_format();
    card_put("HSRATE0.CFG", old_hsrate_41, sizeof old_hsrate_41);
    card_put("DXFX1.CFG", old_dxfx_7, sizeof old_dxfx_7);
    load();
    check_values(HSRATE, 1, 1);
    check_values(DXFX, 1, 0);
    check_values(LONGEST, 0, 0);

    /* The same change gives the same file as before, byte for byte. */
    z8_features_press(HSRATE, &first);
    assert(z8_features_save() == 1u && !strcmp(card_last, "HSRATE1.CFG"));
    assert(card_file("HSRATE1.CFG")->bytes == 64u);
    assert(!memcmp(card_file("HSRATE1.CFG")->data, old_hsrate_42, 64));
    assert(!memcmp(card_file("HSRATE0.CFG")->data, old_hsrate_41, 64));

    /* A short file stays until its turn, the new one has 64 bytes. */
    z8_features_press(DXFX, &first);
    assert(z8_features_save() == 1u && !strcmp(card_last, "DXFX0.CFG"));
    assert(card_file("DXFX0.CFG")->bytes == 64u && u32_at(card_file("DXFX0.CFG")->data, 8) == 8u);
    assert(!memcmp(card_file("DXFX1.CFG")->data, old_dxfx_7, 32));
    load();
    check_values(HSRATE, 0, 1);
    check_values(DXFX, 0, 0);
}

static void test_newer_file_counts(void)
{
    uint8_t same[64];

    for (uint32_t swap = 0; swap < 2u; swap++) {
        card_format();
        card_put(swap ? "HSRATE1.CFG" : "HSRATE0.CFG", old_hsrate_41, 64);
        card_put(swap ? "HSRATE0.CFG" : "HSRATE1.CFG", old_hsrate_42, 64);
        load();
        check_values(HSRATE, 0, 1);
        z8_features_press(HSRATE, &first);   /* and the older one is replaced */
        assert(z8_features_save() == 1u);
        assert(!strcmp(card_last, swap ? "HSRATE1.CFG" : "HSRATE0.CFG"));
        assert(u32_at(card_file(card_last)->data, 8) == 43u);
    }
    /* The same number in both: the first. A file with number 0 is a file. */
    memcpy(same, old_hsrate_41, 64);
    memset(same + 8, 0, 4);
    seal(same, 64);
    card_format();
    card_put("HSRATE0.CFG", same, 64);
    same[16] = 0;
    seal(same, 64);
    card_put("HSRATE1.CFG", same, 64);
    load();
    check_values(HSRATE, 1, 1);
    memset(card_file("HSRATE0.CFG")->data, 0, 64);
    load();
    check_values(HSRATE, 0, 1);
}

/* The damaged file is the newer one, so its settings would win. */
static void check_rejected(const uint8_t *file, uint32_t bytes)
{
    card_put("HSRATE1.CFG", file, bytes);
    load();
    check_values(HSRATE, 1, 1);
}

static void test_damaged_files(void)
{
    static const struct { uint32_t at; uint8_t value; } sealed[] = {
        {0, 'X'}, {3, '2'},              /* magic */
        {4, 0}, {4, 2}, {5, 1},          /* version */
        {6, 32}, {6, 63}, {7, 1},        /* length */
        {16, 2}, {17, 2}, {17, 255},     /* a setting above its maximum */
    };
    static const uint32_t lengths[] = {0, 1, 16, 31, 32, 33, 63};
    uint8_t file[64];

    card_format();
    card_put("HSRATE0.CFG", old_hsrate_41, 64);
    for (uint32_t i = 0; i < 64u; i++) {
        memcpy(file, old_hsrate_42, 64);
        file[i] ^= 1u;
        check_rejected(file, 64);
    }
    for (uint32_t i = 0; i < COUNT(sealed); i++) {
        memcpy(file, old_hsrate_42, 64);
        file[sealed[i].at] = sealed[i].value;
        seal(file, 64);
        check_rejected(file, 64);
    }
    for (uint32_t i = 0; i < COUNT(lengths); i++)
        check_rejected(old_hsrate_42, lengths[i]);
    memcpy(file, old_hsrate_42, 64);     /* 32 bytes that say 64, with a CRC over 32 */
    seal(file, 32);
    check_rejected(file, 32);

    /* The bytes behind the settings are free for settings of a later version. */
    memcpy(file, old_hsrate_42, 64);
    file[18] = file[63] = 9;
    seal(file, 64);
    card_put("HSRATE1.CFG", file, 64);
    load();
    check_values(HSRATE, 0, 1);

    /* Both damaged: stock. The next change repairs the second file. */
    file[16] ^= 1u;
    card_put("HSRATE0.CFG", file, 64);
    card_put("HSRATE1.CFG", file, 64);
    load();
    check_values(HSRATE, 0, 0);
    z8_features_press(HSRATE, &first);
    assert(z8_features_save() == 1u && !strcmp(card_last, "HSRATE1.CFG"));
    load();
    check_values(HSRATE, 1, 0);
}

static void test_sixteen_values(void)
{
    uint8_t now[Z8_FEATURE_VALUES], file[32];

    card_format();
    load();
    for (uint32_t i = 0; i < 254u; i++)
        z8_features_press(LONGEST, &last);
    assert(z8_features_save() == 1u && !strcmp(card_last, "LONGEST1.CFG"));
    load();
    z8_features_get(LONGEST, now);
    assert(now[15] == 254 && !now[0] && !memcmp(now, applied[LONGEST].values, sizeof now));
    z8_features_press(LONGEST, &last);
    z8_features_get(LONGEST, now);
    assert(!now[15]);

    /* All of them fit into a short file. */
    memcpy(file, card_file("LONGEST1.CFG")->data, 32);
    file[6] = 32;
    seal(file, 32);
    card_format();
    card_put("LONGEST0.CFG", file, 32);
    load();
    z8_features_get(LONGEST, now);
    assert(now[15] == 254);
}

static void test_save_takes_turns(void)
{
    static const char *const names[] = {"HSRATE1.CFG", "HSRATE0.CFG", "HSRATE1.CFG", "HSRATE0.CFG"};

    card_format();
    load();
    for (uint32_t i = 0; i < COUNT(names); i++) {
        z8_features_press(HSRATE, &first);
        assert(z8_features_save() == 1u && !strcmp(card_last, names[i]));
        assert(u32_at(card_file(card_last)->data, 8) == i + 1u);
        assert(card_writes == i + 1u);
        assert(z8_features_save() == 0 && card_writes == i + 1u);     /* once per change */
    }
    z8_features_press(HSRATE, &first);
    z8_features_press(HSRATE, &second);
    z8_features_press(DXFX, &first);
    assert(z8_features_save() == 2u);    /* one file per module */
    load();
    check_values(HSRATE, 1, 1);
    check_values(DXFX, 1, 0);
}

static void test_failed_write(void)
{
    for (uint32_t fail = 1; fail <= 2u; fail++) {
        card_format();
        card_put("HSRATE0.CFG", old_hsrate_41, 64);
        load();
        card_fail = fail;
        z8_features_press(HSRATE, &first);
        z8_features_press(DXFX, &first);
        assert(z8_features_save() == 2u << 16);
        assert(!memcmp(card_file("HSRATE0.CFG")->data, old_hsrate_41, 64));
        check_values(HSRATE, 0, 1);      /* the camera keeps the change until power off, */

        card_fail = 0;                   /* but nothing writes it again on its own, */
        assert(z8_features_save() == 0 && card_writes == 2u);
        z8_features_press(HSRATE, &second);
        assert(z8_features_save() == 1u);    /* only with the next change, */
        assert(!strcmp(card_last, "HSRATE1.CFG") && u32_at(card_file(card_last)->data, 8) == 43u);
        load();
        check_values(HSRATE, 0, 0);
        check_values(DXFX, 0, 0);        /* and without one it is lost. */
    }
    /* One of two fails. */
    card_format();
    load();
    z8_features_press(HSRATE, &first);
    card_fail = 1;
    assert(z8_features_save() == 1u << 16);
    card_fail = 0;
    z8_features_press(DXFX, &first);
    assert(z8_features_save() == 1u && !strcmp(card_last, "DXFX1.CFG"));
}

static void press_first_again(void)
{
    card_during_write = NULL;
    z8_features_press(HSRATE, &first);
}

static void test_change_during_save(void)
{
    for (uint32_t fail = 0; fail < 2u; fail++) {
        card_format();
        load();
        z8_features_press(HSRATE, &first);
        card_during_write = press_first_again;
        card_fail = fail;
        assert(z8_features_save() == (fail ? 1u << 16 : 1u));
        check_values(HSRATE, 0, 0);
        assert(fail || card_file("HSRATE1.CFG")->data[16] == 1);
        card_fail = 0;
        assert(z8_features_save() == 1u);    /* the change was not forgotten */
        assert(card_file(fail ? "HSRATE1.CFG" : "HSRATE0.CFG")->data[16] == 0);
        assert(z8_features_save() == 0);
        load();
        check_values(HSRATE, 0, 0);
    }
}

static void test_press(void)
{
    static const uint8_t cycle[] = {1, 2, 3, 0, 1};
    uint32_t before;

    card_format();
    load();
    before = applies;
    for (uint32_t i = 0; i < COUNT(cycle); i++) {
        z8_features_press(LONGEST, &four);
        check_values(LONGEST, cycle[i], 0);
        assert(applies == before + i + 1u);
    }
    check_values(HSRATE, 0, 0);
    z8_features_press(HSRATE, &second);
    check_values(HSRATE, 0, 1);
    before = applies;
    z8_features_press(HSRATE, &read_only);
    z8_features_press(HSRATE, &any);
    z8_features_press(PLAIN, &read_only);
    check_values(HSRATE, 0, 1);
    assert(applies == before);
    assert(z8_features_save() == 2u);
}

static void test_store(void)
{
    uint32_t before, writes;

    card_format();
    load();
    before = applies;
    writes = card_writes;
    assert(!z8_features_store(hsrate_apply, (const uint8_t[]){1, 2}));       /* one is too large: none changes */
    assert(!z8_features_store(on_tick_values, (const uint8_t[]){1, 1}));     /* no such module */
    check_values(PLAIN, 0, 0);
    assert(!z8_feature_state[HSRATE].value[0] && !z8_feature_state[HSRATE].changed && z8_features_save() == 0);
    assert(z8_features_store(hsrate_apply, (const uint8_t[]){1, 1}));
    assert(applies == before && z8_feature_state[HSRATE].value[0] == 1 && z8_feature_state[HSRATE].value[1] == 1);
    assert(z8_features_save() && card_writes > writes);
    load();
    check_values(HSRATE, 1, 1);
}

static void test_texts_and_icons(void)
{
    static const struct { uint32_t language; const uint16_t *text; uint32_t bytes; } want[] = {
        {0, u"\u3072\u3068", 4}, {8, u"\u4E00", 2}, {9, u"\u58F9", 2}, {1, u"One", 6}, {99, u"One", 6}};
    uint32_t bytes = 77;

    for (uint32_t i = 0; i < COUNT(want); i++) {
        const uint16_t *t = z8_feature_text(want[i].language, Z8_TEXT_FIRST, &bytes);

        assert(t && bytes == want[i].bytes && !memcmp(t, want[i].text, bytes + 2u));
    }
    assert(z8_feature_text(1, Z8_TEXT_FIRST + 1u, &bytes) && bytes == 0);
    assert(z8_feature_icon(Z8_ICON_FIRST, &bytes) == picture && bytes == sizeof picture);
    bytes = 77;
    assert(!z8_feature_text(1, Z8_TEXT_FIRST - 1u, &bytes) && !z8_feature_text(1, Z8_TEXT_FIRST + 2u, &bytes));
    assert(!z8_feature_icon(Z8_ICON_FIRST - 1u, &bytes) && !z8_feature_icon(Z8_ICON_FIRST + 1u, &bytes) && bytes == 77);
}

static void test_choice(void)
{
    uint8_t values[Z8_FEATURE_VALUES] = {0};

    assert(z8_features_choice(&any, values) == 0);
    values[15] = 254;
    assert(z8_features_choice(&any, values) == 1u);
    assert(z8_features_choice(&last, values) == 254u);
    assert(z8_features_choice(&first, values) == 0);
    values[0] = 3;
    values[1] = 1;
    assert(z8_features_choice(&four, values) == 3u && z8_features_choice(&second, values) == 1u);
    assert(z8_features_choice(&any, values) == 1u);
}

static void test_reset(void)
{
    uint32_t before;

    card_format();
    card_put("HSRATE0.CFG", old_hsrate_41, 64);
    card_put("DXFX0.CFG", old_dxfx_7, 32);
    load();
    before = applies;
    z8_features_reset();
    assert(applies == before + 4u && z8_system_state() == Z8_SYSTEM_READY);
    check_values(HSRATE, 0, 0);
    check_values(DXFX, 0, 0);
    assert(z8_features_save() == 4u);    /* the defaults are saved too */
    load();
    check_values(HSRATE, 0, 0);
    check_values(DXFX, 0, 0);
    z8_features_press(HSRATE, &first);
    check_values(HSRATE, 1, 0);
}

static void test_off_and_return(void)
{
    uint32_t reads, before;

    card_format();
    card_put("HSRATE0.CFG", old_hsrate_41, 64);
    load();
    z8_features_press(DXFX, &first);     /* not saved yet */
    reads = card_reads;
    before = applies;
    z8_features_off();
    assert(z8_system_state() == Z8_SYSTEM_STOCK && applies == before + 4u);
    check_values(HSRATE, 0, 0);
    check_values(DXFX, 0, 0);
    before = applies;
    z8_features_press(HSRATE, &first);
    z8_features_reset();
    assert(z8_features_save() == 0);
    assert(applies == before && card_reads == reads && !card_writes);

    load();                              /* what the card has */
    check_values(HSRATE, 1, 1);
    check_values(DXFX, 0, 0);
    assert(z8_features_save() == 0);

    card_format();                       /* another card without settings */
    z8_features_off();
    load();
    check_values(HSRATE, 0, 0);
}

/* ---- events, z8_system.c ---- */

static void *sent;
static uint32_t sent_sync;

uint64_t live_ui_system_dispatch(void *message, uint32_t sync)
{
    note('L');
    sent = message;
    sent_sync = sync;
    return UINT64_C(0x123456789ABCDEF0);
}

uint64_t z8_system_dispatch(void *message, uint32_t sync);

static void test_events(void)
{
    static const char *const want[] = {"", "sS", "d", "r", "c", "t", "b", ""};

    for (uint32_t event = 0; event < COUNT(want); event++) {
        order[0] = 0;
        z8_features_event(event);
        assert(!strcmp(order, want[event]));
    }
}

static void test_system_messages(void)
{
    uint32_t message[12];

    for (uint32_t code = 0; code < 64u; code++) {
        const char *want = code == 7u ? "dL" : code == 15u ? "Lr" : code == 19u ? "LsS" : code == 24u ? "Lc" : "L";

        memset(message, 0xFF, sizeof message);
        message[8] = code;
        order[0] = 0;
        assert(z8_system_dispatch(message, code & 1u) == UINT64_C(0x123456789ABCDEF0));
        assert(!strcmp(order, want) && sent == message && sent_sync == (code & 1u));
    }
    order[0] = 0;
    assert(z8_system_dispatch(NULL, 1) == UINT64_C(0x123456789ABCDEF0));
    assert(!strcmp(order, "L") && !sent && sent_sync == 1u);
}

int main(void)
{
    test_starting();                     /* first: nothing returns to this state */
    test_empty_card();
    test_defaults();
    test_files_of_earlier_builds();
    test_newer_file_counts();
    test_damaged_files();
    test_sixteen_values();
    test_save_takes_turns();
    test_failed_write();
    test_change_during_save();
    test_press();
    test_store();
    test_texts_and_icons();
    test_choice();
    test_reset();
    test_off_and_return();
    test_events();
    test_system_messages();
    puts("PASS: settings files, presses, states and events of the modules, order of the system messages");
    return 0;
}
