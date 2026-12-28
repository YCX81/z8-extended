/* SPDX-License-Identifier: GPL-3.0-only */
/* See boot_zone.h. This code runs from flash, before the tasks start, on one core. */
#include "boot_zone.h"

#ifndef V71R7_HOST_TEST
#define BUILD_ID_VA     UINT64_C(0x401FE060)
#define DMA_COPY_VA     UINT64_C(0x40CA9AA0)
/* Writable view of the DRAM behind the code addresses. */
#define RW_VIEW         UINT64_C(0x9CF600000)

/* Set by the linker script. */
extern uint8_t z8_zone_code_lo[], z8_zone_code_hi[], z8_zone_state_lo[], z8_zone_state_hi[];

const Z8BootRange z8_boot_ranges[2] = {
    { z8_zone_code_lo, z8_zone_code_hi },
};

static volatile Z8BootMark *mark(void)
{
    return (volatile Z8BootMark *)(uintptr_t)Z8_BOOT_MARK_VA;
}

static uint32_t build_id(void)
{
    return *(const volatile uint32_t *)(uintptr_t)BUILD_ID_VA;
}

static uint32_t dma_copy(uint32_t channel, uint64_t to, uint64_t from, uint32_t bytes)
{
    return ((uint32_t (*)(uint32_t, uint64_t, uint64_t, uint32_t))(uintptr_t)DMA_COPY_VA)(channel, to, from, bytes);
}

static uint32_t load(uint64_t from)
{
    return *(const volatile uint32_t *)(uintptr_t)from;
}

static void store(uint64_t to, uint32_t word)
{
    *(volatile uint32_t *)(uintptr_t)to = word;
}

/* Make writes visible to a restart that loses the caches but keeps DRAM. */
static void write_back(const volatile void *at, uint64_t bytes)
{
    uint64_t p = (uint64_t)(uintptr_t)at & ~UINT64_C(63), end = (uint64_t)(uintptr_t)at + bytes;

    __asm__ volatile("dsb sy" ::: "memory");
    for (; p < end; p += 64u)
        __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}
#else
/* tests/test_boot_zone_host.c supplies these. */
extern uint8_t z8_zone_state_lo[128];
#define z8_zone_state_hi (z8_zone_state_lo + sizeof z8_zone_state_lo)
volatile Z8BootMark *mark(void);
uint32_t build_id(void);
uint32_t dma_copy(uint32_t channel, uint64_t to, uint64_t from, uint32_t bytes);
uint32_t load(uint64_t from);
void store(uint64_t to, uint32_t word);
void write_back(const volatile void *at, uint64_t bytes);
#define RW_VIEW UINT64_C(0x9CF600000)
#endif

uint32_t z8_boot_check(uint32_t retained)
{
    volatile Z8BootMark *m = mark();
    volatile uint64_t *p = (volatile uint64_t *)(uintptr_t)z8_zone_state_lo;
    uint32_t keep = retained == 1u && m->magic == Z8_BOOT_MARK_MAGIC && m->build == build_id();

    if (!keep) {
        /* From here on a restart must copy again until every copy is complete. */
        volatile uint32_t *w = (volatile uint32_t *)m;

        for (uint32_t i = 0; i < sizeof *m / 4u; i++)
            w[i] = 0;
        write_back(m, sizeof *m);
    }
    for (; p < (volatile uint64_t *)(uintptr_t)z8_zone_state_hi; p++)
        *p = 0;
    write_back(z8_zone_state_lo, (uint64_t)(z8_zone_state_hi - z8_zone_state_lo));
    return keep;
}

/* The stock boot maps the target whatever the DMA engine reports, so a copy that failed must be
 * completed here. All lengths are multiples of 4. The stock code then cleans the caches of all cores
 * and invalidates their instruction caches when it maps the copy. Returns the result of the DMA engine. */
static uint32_t copy(uint32_t channel, uint64_t to, uint64_t from, uint32_t bytes)
{
    uint32_t failed = dma_copy(channel, to, from, bytes);

    if (failed) {
        for (uint32_t at = 0; at < bytes; at += 4u)
            store(to + at, load(from + at));
        write_back((const volatile void *)(uintptr_t)to, bytes);
    }
    return failed;
}

uint32_t z8_boot_copy(uint32_t channel, uint64_t to, uint64_t from, uint32_t bytes, uint32_t segment)
{
    volatile Z8BootMark *m = mark();
    uint32_t failed = copy(channel, to, from, bytes);

    /* A copy by hand is good for this start. The next one copies everything again. */
    if (segment == 0u) {
        uint32_t complete = failed == 0u;

        for (uint32_t i = 0; i < 2u; i++) {
            uint64_t lo = (uintptr_t)z8_boot_ranges[i].lo, hi = (uintptr_t)z8_boot_ranges[i].hi;

            if (lo < hi && copy(channel, lo + RW_VIEW, lo, (uint32_t)(hi - lo)))
                complete = 0u;
        }
        m->first = complete ? Z8_BOOT_MARK_FIRST : 0u;
        write_back(m, sizeof *m);
    } else if (failed == 0u && m->first == Z8_BOOT_MARK_FIRST) {
        m->build = build_id();
        write_back(m, sizeof *m);
        m->magic = Z8_BOOT_MARK_MAGIC;
        write_back(m, sizeof *m);
    }
    return failed;
}
