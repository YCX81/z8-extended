/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * core/runtime/boot_zone: which copies of the firmware a restart may trust.
 *
 * A model of the DRAM goes through every sequence of three starts of two builds and of a firmware
 * without this code. Copies fail, and a reset hits every step, with and without losing the cache.
 * A start may skip the copies only if all of them come from the running build and are complete.
 */
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "../core/runtime/boot_zone/boot_zone.h"

enum { FIRST, LAST, ZONE, OVERLAY, COPIES };
enum { OLD, BUILD_A, BUILD_B };
enum { NOTHING, PREFIX, ALL, FAULTS };   /* what a copy that fails has transferred */
#define RW_VIEW   UINT64_C(0x9CF600000)
#define WORDS     16u

_Alignas(64) uint8_t z8_zone_state_lo[128];
static _Alignas(8) uint32_t flash[COPIES][WORDS];
/* The first segment ends with half of an 8-byte word, as in the stock firmware. */
static const uint32_t words[COPIES] = { WORDS - 1u, WORDS, WORDS, WORDS };
const Z8BootRange z8_boot_ranges[2] = {
    { (const uint8_t *)flash[ZONE], (const uint8_t *)flash[ZONE + 1] },
    { (const uint8_t *)flash[OVERLAY], (const uint8_t *)flash[OVERLAY + 1] },
};

static uint32_t running, short_copy;
static volatile Z8BootMark live;   /* what the core sees */
static Z8BootMark dram;            /* what a reset without the cache leaves */
static uint32_t copies[COPIES][WORDS], cleaned[COPIES];
static uint32_t fail_mask, fault, steps, reset_at;
static jmp_buf reset;

/* One point where a reset can hit. */
static void step(void)
{
    if (++steps == reset_at)
        longjmp(reset, 1);
}

static uint32_t word_of(uint32_t build, uint32_t n, uint32_t i) { return build << 16 | n << 8 | i; }

static int holds(uint32_t n, uint32_t build)
{
    for (uint32_t i = 0; i < words[n]; i++)
        if (copies[n][i] != word_of(build, n, i))
            return 0;
    return 1;
}

/* Index of a word in flash. Anything outside is an error. */
static uint32_t word_at(uint64_t from)
{
    uint64_t at = from - (uintptr_t)flash;

    assert(at < sizeof flash && at % 4u == 0 && at / 4u % WORDS < words[at / 4u / WORDS]);
    return (uint32_t)(at / 4u);
}

volatile Z8BootMark *mark(void) { return &live; }
uint32_t build_id(void) { return 0x1000000u + running; }

uint32_t load(uint64_t from)
{
    uint32_t at = word_at(from);

    return flash[at / WORDS][at % WORDS];
}

void store(uint64_t to, uint32_t word)
{
    uint32_t at = word_at(to - RW_VIEW);

    step();
    copies[at / WORDS][at % WORDS] = word;
}

void write_back(const volatile void *at, uint64_t bytes)
{
    step();
    if (at == (const volatile void *)&live)
        for (uint32_t i = 0; i < 16u; i++)
            ((uint32_t *)&dram)[i] = ((volatile uint32_t *)&live)[i];
    else if (at != z8_zone_state_lo) {
        uint32_t n = word_at((uintptr_t)at - RW_VIEW) / WORDS;

        assert(bytes == words[n] * 4u && holds(n, running));
        cleaned[n] = 1u;
    }
    step();
}

uint32_t dma_copy(uint32_t channel, uint64_t to, uint64_t from, uint32_t bytes)
{
    uint32_t n = word_at(from) / WORDS, failed = fail_mask >> n & 1u;

    assert(channel == 5u && to == from + RW_VIEW && from == (uintptr_t)flash[n] && bytes == words[n] * 4u);
    step();
    for (uint32_t i = 0; i < (!failed || fault == ALL ? words[n] : fault == PREFIX ? words[n] / 2u : 0u); i++)
        copies[n][i] = flash[n][i];
    step();
    return failed ? 3u : 0u;
}

/* The stock boot. Returns 1 if it finished, 0 after a reset. */
static int start(uint32_t build, uint32_t retained)
{
    static uint32_t keep;

    running = build;
    steps = 0;
    memset(cleaned, 0, sizeof cleaned);
    for (uint32_t n = 0; n < COPIES; n++)
        for (uint32_t i = 0; i < WORDS; i++)
            flash[n][i] = i < words[n] ? word_of(build, n, i) : 0xDEADDEADu;
    if (setjmp(reset))
        return 0;
    if (build == OLD) {
        keep = retained;
    } else {
        keep = z8_boot_check(retained);
        for (uint32_t i = 0; i < sizeof z8_zone_state_lo; i++)
            assert(z8_zone_state_lo[i] == 0);
    }
    if (keep) {
        assert(retained);
        if (build != OLD) {
            assert(short_copy == build);
            for (uint32_t n = 0; n < COPIES; n++)
                assert(holds(n, build));
        }
        return 1;
    }
    /* The short segment holds zeros where the mark is. */
    short_copy = 0xDEADu;
    step();
    memset((void *)&live, 0, sizeof live);
    short_copy = build;
    write_back(&live, sizeof live);
    for (uint32_t n = FIRST; n <= LAST; n++) {
        uint64_t from = (uintptr_t)flash[n];

        if (build == OLD)
            dma_copy(5u, from + RW_VIEW, from, words[n] * 4u);
        else
            assert(z8_boot_copy(5u, from + RW_VIEW, from, words[n] * 4u, n) == (fail_mask >> n & 1u ? 3u : 0u));
    }
    if (build != OLD) {
        /* The stock code maps the copies now, so this start needs all of them, also after a failure. */
        for (uint32_t n = 0; n < COPIES; n++)
            assert(holds(n, build) && cleaned[n] == (fail_mask >> n & 1u));
        assert(live.magic == (fail_mask ? 0u : Z8_BOOT_MARK_MAGIC));
    }
    return 1;
}

int main(void)
{
    static const uint32_t masks[] = { 0, 1u << FIRST, 1u << LAST, 1u << ZONE, 1u << OVERLAY, 15u };
    unsigned runs = 0, resets = 0, kept = 0;

    /* Two starts prepare the memory. The third one with the mark of the second must not trust it wrongly. */
    for (uint32_t a = OLD; a <= BUILD_B; a++)
        for (uint32_t b = OLD; b <= BUILD_B; b++)
            for (uint32_t f = 0; f < 6u * FAULTS; f++)
                /* Another build gets into flash only after a start that finished, so OLD is not cut short. */
                for (uint32_t at = 0; at < (b == OLD ? 1u : 110u); at++)
                    for (uint32_t lost = 0; lost < 2u; lost++)
                        for (uint32_t warm = 0; warm < 2u; warm++)
                            for (uint32_t c = BUILD_A; c <= BUILD_B; c++) {
                                memset((void *)&live, 0xA5, sizeof live);
                                memset(&dram, 0xA5, sizeof dram);
                                memset(copies, 0xA5, sizeof copies);
                                fail_mask = 0;
                                reset_at = 0;
                                assert(start(a, 0u));
                                memset(z8_zone_state_lo, 0x5A, sizeof z8_zone_state_lo);
                                fail_mask = masks[f / FAULTS];
                                fault = f % FAULTS;
                                reset_at = at;
                                if (!start(b, warm)) {
                                    resets++;
                                    if (lost)
                                        memcpy((void *)&live, &dram, sizeof live);
                                }
                                memset(z8_zone_state_lo, 0x5A, sizeof z8_zone_state_lo);
                                fail_mask = 0;
                                reset_at = 0;
                                /* This assertion is inside start(): a kept copy is complete and ours. */
                                assert(start(c, 1u));
                                kept += steps == 2u;
                                assert(live.magic == Z8_BOOT_MARK_MAGIC && live.build == build_id());
                                runs++;
                            }
    /* A clean restart of the same build does skip the copies. */
    assert(start(BUILD_A, 0u) && start(BUILD_A, 1u) && steps == 2u);
    /* Any damage to the mark leads to a copy. */
    live.magic ^= 1u;
    assert(start(BUILD_A, 1u) && steps > 2u);
    assert(resets > 1000u && kept > 0u && kept < runs);
    printf("boot_zone: %u sequences, %u resets, %u starts without a copy\n", runs, resets, kept);
    return 0;
}
