/* SPDX-License-Identifier: GPL-3.0-only */
/* V71.7 NV16 (4:2:2) 4 MiB Tagged YCbCr Cache AArch64 NEON Kernel + NEON Sentinel Probe.
 * Adapted from PIPA's Fenestra-Z8-C311-source (GPL-3.0-only)/modules/jpeg_lut/cube_frame_neon.c.
 *
 * ONE OF ONLY TWO NEON-ENABLED COMPILATION UNITS in work/lut_core/
 * (the other is layer0_color_neon.c). Gated by v71r7_neon_sentinel_is_allowed().
 * Zero .data/.bss.
 */
#include <stddef.h>
#include <stdint.h>
#include "cube_frame.h"
#include "neon_sentinel.h"

#if defined(__aarch64__)
#include <arm_neon.h>

/* AdvSIMD lacks indexed loads. ST4 lays out 16 Y,Cb,Cr,0 keys for
 * paired integer loads. Keep three batches in flight before reusing the
 * first four registers. LD4 then splits the 16 results into channels.
 * The two 64-byte scratch lines are local to each caller. Each aligned
 * 32-bit LDR is a single-copy relaxed load. The sparse and tagged paths
 * recheck misses before consumption. */
#define GATHER_16_ISSUE \
    "ldp w6,w7,[%[idx],#0]\n" \
    "ldp w8,w9,[%[idx],#8]\n" \
    "ldp w10,w11,[%[idx],#16]\n" \
    "ldp w12,w13,[%[idx],#24]\n" \
    "ldp w14,w15,[%[idx],#32]\n" \
    "ldp w16,w17,[%[idx],#40]\n" \
    "ldp w19,w20,[%[idx],#48]\n" \
    "ldp w21,w22,[%[idx],#56]\n" \
    "ldr w6,[%[t],w6,uxtw #2]\n" \
    "ldr w7,[%[t],w7,uxtw #2]\n" \
    "ldr w8,[%[t],w8,uxtw #2]\n" \
    "ldr w9,[%[t],w9,uxtw #2]\n" \
    "ldr w10,[%[t],w10,uxtw #2]\n" \
    "ldr w11,[%[t],w11,uxtw #2]\n" \
    "ldr w12,[%[t],w12,uxtw #2]\n" \
    "ldr w13,[%[t],w13,uxtw #2]\n" \
    "ldr w14,[%[t],w14,uxtw #2]\n" \
    "ldr w15,[%[t],w15,uxtw #2]\n" \
    "ldr w16,[%[t],w16,uxtw #2]\n" \
    "ldr w17,[%[t],w17,uxtw #2]\n" \
    "ldr w19,[%[t],w19,uxtw #2]\n" \
    "ldr w20,[%[t],w20,uxtw #2]\n" \
    "ldr w21,[%[t],w21,uxtw #2]\n" \
    "ldr w22,[%[t],w22,uxtw #2]\n"

#define GATHER_16_STORE \
    "stp w6,w7,[%[pix],#0]\n" \
    "stp w8,w9,[%[pix],#8]\n" \
    "stp w10,w11,[%[pix],#16]\n" \
    "stp w12,w13,[%[pix],#24]\n" \
    "stp w14,w15,[%[pix],#32]\n" \
    "stp w16,w17,[%[pix],#40]\n" \
    "stp w19,w20,[%[pix],#48]\n" \
    "stp w21,w22,[%[pix],#56]\n"

#define GATHER_16 GATHER_16_ISSUE GATHER_16_STORE

#define BUILD_IDX_16 \
    "ld2 {v1.8b,v2.8b},[%[sc]],#16\n" \
    "ld1 {v0.16b},[%[sy]],#16\n" \
    "zip1 v1.16b,v1.16b,v1.16b\n" \
    "zip1 v2.16b,v2.16b,v2.16b\n" \
    "ushr v5.16b,v2.16b,#4\n" \
    "eor v1.16b,v1.16b,v5.16b\n" \
    "shl v4.16b,v2.16b,#4\n" \
    "eor v0.16b,v0.16b,v4.16b\n" \
    "st4 {v0.16b-v3.16b},[%[idx]]\n"

#define PROCESS_16 \
    "ld4 {v4.16b-v7.16b},[%[pix]]\n" \
    "trn1 v0.16b,v5.16b,v6.16b\n" \
    "trn2 v1.16b,v5.16b,v6.16b\n" \
    "st1 {v4.16b},[%[dy]],#16\n" \
    "urhadd v0.16b,v0.16b,v1.16b\n" \
    "st1 {v0.16b},[%[dc]],#16\n"

#if defined(__ELF__) && !defined(V71R7_HOST_TEST)
__attribute__((section(".core2_hd.lut_exact_neon"), noinline))
#endif
void jpeg_cube_exact_row_neon(const uint32_t *table, const uint8_t *sy, const uint8_t *sc,
                              uint8_t *dy, uint8_t *dc, uint32_t width)
{
    _Alignas(64) uint32_t index[16], pixels[16];
    uint32_t blocks = width >> 5;
    if (blocks) {
        /* Two 16-pixel batches in flight: build B indices while A table loads
         * are in flight, then process A while B table loads drain. This keeps
         * the A53 gather pipeline full without changing a single output bit. */
        __asm__ volatile(
            "movi v3.16b,#0\n"
            BUILD_IDX_16
            "1:\n"
            GATHER_16_ISSUE
            BUILD_IDX_16
            GATHER_16_STORE
            GATHER_16_ISSUE
            PROCESS_16
            "subs %w[n],%w[n],#1\n"
            "b.eq 2f\n"
            BUILD_IDX_16
            GATHER_16_STORE
            PROCESS_16
            "b 1b\n"
            "2:\n"
            GATHER_16_STORE
            PROCESS_16
            : [sy] "+&r"(sy), [sc] "+&r"(sc), [dy] "+&r"(dy), [dc] "+&r"(dc), [n] "+&r"(blocks)
            : [t] "r"(table), [idx] "r"(index), [pix] "r"(pixels)
            : "cc","memory","x6","x7","x8","x9","x10","x11","x12","x13",
              "x14","x15","x16","x17","x19","x20","x21","x22",
              "v0","v1","v2","v3","v4","v5","v6","v7");
    }
    width &= 31u;
    if (width) jpeg_cube_exact_row(table, sy, sc, dy, dc, width);
}

#if defined(__ELF__) && !defined(V71R7_HOST_TEST)
#define SPARSE_TEXT __attribute__((section(".reserve_slot_c.lut_sparse"),noinline))
#else
#define SPARSE_TEXT
#endif

/* The caller exclusively owns whole lines. Avoid the byte-at-a-time
 * firmware memset for the 4 MiB cache and any unbuilt 64 KiB slices. */
SPARSE_TEXT void jpeg_cube_fill_lines_neon(uint32_t *first, uint32_t bytes, uint32_t value)
{
    uint32x4_t v = vdupq_n_u32(value);
    uint32x4x4_t empty = {{v, v, v, v}};
    for (uint32_t i = 0; i < bytes / 64u; ++i)
        vst1q_u32_x4(first + 16u*i, empty);
}

static inline void store16(uint8_t *p, uint8x16_t v)
{
    __asm__("st1 {%1.16b}, [%2]" : "=m"(*(uint8_t (*)[16])p) : "w"(v), "r"(p));
}

/* Each miss is a full FF byte in v7. Narrow to four bits per lane
 * and stop at the first batch with any misses, preserving index and
 * pixels for C. On all hits, finish the NV16 output inside the loop. */
#define STORE_16_IF_HIT \
    "shrn v0.8b,v7.8h,#4\n" \
    "trn1 v1.16b,v5.16b,v6.16b\n" \
    "trn2 v2.16b,v5.16b,v6.16b\n" \
    "umov %[bad],v0.d[0]\n" \
    "urhadd v1.16b,v1.16b,v2.16b\n" \
    "cbnz %[bad],2f\n" \
    "subs %w[n],%w[n],#1\n" \
    "st1 {v4.16b},[%[dy]],#16\n" \
    "st1 {v1.16b},[%[dc]],#16\n" \
    "b.ne 1b\n" \
    "2:\n"

#define GATHER_16_OPERANDS \
    : [sy] "+&r"(sy), [sc] "+&r"(sc), [dy] "+&r"(dy), [dc] "+&r"(dc), \
    [n] "+&r"(blocks), [bad] "=&r"(missing) \
    : [t] "r"(table), [idx] "r"(index), [pix] "r"(pixels) \
    : "cc","memory","x6","x7","x8","x9","x10","x11","x12","x13", \
    "x14","x15","x16","x17","x19","x20","x21","x22","v0","v1","v2","v3","v4","v5","v6","v7","v16","v17","v18"

static inline void store_filled16(const uint32_t *pixels, uint8_t *dy, uint8_t *dc)
{
    uint8x16x4_t out = vld4q_u8((const uint8_t *)pixels);
    uint8x16x2_t chroma = vtrnq_u8(out.val[1], out.val[2]);
    store16(dy, out.val[0]);
    store16(dc, vrhaddq_u8(chroma.val[0], chroma.val[1]));
}

#if defined(__ELF__) && !defined(V71R7_HOST_TEST)
__attribute__((section(".reserve_slot_d.lut_neon")))
#endif
uint32_t jpeg_cube_cache_row_neon(const JpegCube *cube, uint32_t *table,
                                  const uint8_t *sy, const uint8_t *sc,
                                  uint8_t *dy, uint8_t *dc, uint32_t width)
{
    if (!cube || !table || !sy || !sc || !dy || !dc || width < 2u) return 0u;
    _Alignas(64) uint32_t index[16], pixels[16];
    uint32_t misses = 0;
    uint32_t blocks = width >> 4;
    while (blocks) {
        uint64_t missing;
        /* The 4 MiB fallback uses the low six bits of Cb and Cr.
         * Form the 12-bit page and its tag before duplicating both for
         * adjacent Ys. An equal tag validates that lane's own snapshot,
         * even when another helper later replaces the same cache word. */
        __asm__ volatile(
            "movi v3.16b,#0\n"
            "movi v17.8b,#1\n"
            "movi v18.8b,#15\n"
            "1:\n"
            "ld2 {v1.8b,v2.8b},[%[sc]],#16\n"
            "ld1 {v0.16b},[%[sy]],#16\n"
            "ushr v4.8b,v1.8b,#6\n"
            "ushr v5.8b,v2.8b,#6\n"
            "sli v1.8b,v2.8b,#6\n"
            "ushr v2.8b,v2.8b,#2\n"
            "sli v4.8b,v5.8b,#2\n"
            "zip1 v1.16b,v1.16b,v1.16b\n"
            "and v2.8b,v2.8b,v18.8b\n"
            "add v4.8b,v4.8b,v17.8b\n"
            "zip1 v2.16b,v2.16b,v2.16b\n"
            "zip1 v16.16b,v4.16b,v4.16b\n"
            "st4 {v0.16b-v3.16b},[%[idx]]\n"
            GATHER_16
            "ld4 {v4.16b-v7.16b},[%[pix]]\n"
            "cmeq v7.16b,v7.16b,v16.16b\n"
            "not v7.16b,v7.16b\n"
            STORE_16_IF_HIT
            GATHER_16_OPERANDS);
        if (!missing) break;
        /* Both source pointers advanced. Nothing has been stored to the
         * destinations. Recheck only misses, including repeated keys. */
        const uint8_t *uv = sc - 16;
        do {
            unsigned lane = (unsigned)__builtin_ctzll(missing) >> 2;
            uint32_t key = index[lane];
            unsigned cb = uv[lane & ~1u], cr = uv[lane | 1u];
            unsigned tag = 1u + (cb >> 6) + ((cr >> 6) << 2);
            uint32_t px = __atomic_load_n(table + key, __ATOMIC_RELAXED);
            if ((px >> 24) != tag) {
                px = (tag << 24) | jpeg_cube_sample(cube, key & 255u, jpeg_cube_chroma(cb, cr));
                __atomic_store_n(table + key, px, __ATOMIC_RELAXED);
                ++misses;
            }
            pixels[lane] = px;
            missing &= ~(UINT64_C(15) << (lane * 4));
        } while (missing);
        store_filled16(pixels, dy, dc);
        dy += 16u;
        dc += 16u;
        --blocks;
    }
    width &= 15u;
    if (width)
        misses += jpeg_cube_cache_row_scalar(cube, table, sy, sc, dy, dc, width);
    return misses;
}

SPARSE_TEXT uint32_t jpeg_cube_sparse_row_neon(const JpegCube *cube, uint32_t *table,
                                               const uint8_t *sy, const uint8_t *sc,
                                               uint8_t *dy, uint8_t *dc, uint32_t width)
{
    _Alignas(64) uint32_t index[16], pixels[16];
    uint32_t misses = 0;
    uint32_t blocks = width >> 4;
    while (blocks) {
        uint64_t missing;
        /* Advance both sources for this block. Leave its destinations
         * and counter unchanged if any lookup was empty. On this path
         * the high byte is either zero or FF, one nibble per lane. */
        __asm__ volatile(
            "movi v3.16b,#0\n"
            "1:\n"
            "ld2 {v1.8b,v2.8b},[%[sc]],#16\n"
            "ld1 {v0.16b},[%[sy]],#16\n"
            "zip1 v2.16b,v2.16b,v2.16b\n"
            "zip1 v1.16b,v1.16b,v1.16b\n"
            "ushr v5.16b,v2.16b,#4\n"
            "eor v1.16b,v1.16b,v5.16b\n"
            "shl v4.16b,v2.16b,#4\n"
            "eor v0.16b,v0.16b,v4.16b\n"
            "st4 {v0.16b-v3.16b},[%[idx]]\n"
            GATHER_16
            "ld4 {v4.16b-v7.16b},[%[pix]]\n"
            STORE_16_IF_HIT
            GATHER_16_OPERANDS);
        if (!missing) break;
        do {
            unsigned lane = (unsigned)__builtin_ctzll(missing) >> 2;
            uint32_t key = index[lane];
            uint32_t px = __atomic_load_n(table + key, __ATOMIC_RELAXED);
            if (px == UINT32_MAX) {
                unsigned cr = key >> 16;
                unsigned cb = jpeg_cube_exact_slot((key >> 8) & 255u, cr);
                JpegCubeChroma uv_off = jpeg_cube_chroma(cb, cr);
                unsigned y = (key & 255u) ^ jpeg_cube_line_mask(cr);
                px = jpeg_cube_sample(cube, y, uv_off);
                __atomic_store_n(table + key, px, __ATOMIC_RELAXED);
                ++misses;
            }
            pixels[lane] = px;
            missing &= ~(UINT64_C(15) << (lane * 4));
        } while (missing);
        store_filled16(pixels, dy, dc);
        dy += 16u;
        dc += 16u;
        --blocks;
    }
    width &= 15u;
    if (width)
        misses += jpeg_cube_sparse_row_scalar(cube, table, sy, sc, dy, dc, width);
    return misses;
}

#if V71R7_LUT_PAGE_CODE
static inline uint64_t page_cycles_now(void)
{
#if defined(__aarch64__) && !defined(V71R7_HOST_TEST)
    uint64_t v;
    __asm__ volatile("isb; mrs %0,cntvct_el0" : "=r"(v) :: "memory");
    return v;
#else
    return 0u;
#endif
}

#if defined(__ELF__) && !defined(V71R7_HOST_TEST)
__attribute__((section(".core2_hd.lut_page_cache")))
#endif
uint32_t jpeg_cube_page_row_neon(const JpegCube *cube, JpegPageCache *cache,
                                 const uint8_t *sy, const uint8_t *sc,
                                 uint8_t *dy, uint8_t *dc, uint32_t width)
{
    if (!cube || !cache || !cache->dir || !cache->pages || !cache->slot_meta ||
        !cache->next_slot || width < 2u)
        return 0u;
    uint64_t cycle0 = page_cycles_now();
    uint32_t built = 0u;
    uint32_t blocks = width >> 4;
    uint32_t off = 0u;
    _Alignas(64) uint32_t index[16], pixels[16];
    _Alignas(16) uint16_t slots[8];
    const uint32_t *pages = cache->pages;
    const uint32_t *dir = cache->dir;
    while (off < blocks) {
        uint32_t n = blocks - off;
        const uint8_t *s_y = sy + (off << 4), *s_c = sc + (off << 4);
        uint8_t *d_y = dy + (off << 4), *d_c = dc + (off << 4);
        __asm__ volatile(
            "1:\n"
            "ld2 {v1.8b,v2.8b},[%[sc]]\n"
            "ld1 {v0.16b},[%[sy]]\n"
            "dup v5.8b,v1.b[0]\n"
            "dup v6.8b,v2.b[0]\n"
            "eor v5.8b,v1.8b,v5.8b\n"
            "eor v6.8b,v2.8b,v6.8b\n"
            "orr v5.8b,v5.8b,v6.8b\n"
            "umaxv b5,v5.8b\n"
            "umov w14,v5.b[0]\n"
            "cbnz w14,2f\n"
            "umov w6,v1.b[0]\n"
            "umov w7,v2.b[0]\n"
            "orr w6,w6,w7,lsl #8\n"
            "add x6,%[dir],w6,uxtw #2\n"
            "ldar w6,[x6]\n"
            "tst w6,#0xffff0000\n"
            "b.ne 10f\n"
            "tst w6,#0x8000\n"
            "b.eq 10f\n"
            "and w6,w6,#0x7fff\n"
            "zip1 v2.16b,v2.16b,v2.16b\n"
            "shl v3.16b,v2.16b,#4\n"
            "eor v0.16b,v0.16b,v3.16b\n"
            "dup v1.16b,w6\n"
            "lsr w7,w6,#8\n"
            "dup v2.16b,w7\n"
            "movi v3.16b,#0\n"
            "st4 {v0.16b-v3.16b},[%[idx]]\n"
            "b 3f\n"
            "2:\n"
            "ldrh w6,[%[sc],#0]\n"
            "ldrh w7,[%[sc],#2]\n"
            "ldrh w8,[%[sc],#4]\n"
            "ldrh w9,[%[sc],#6]\n"
            "ldrh w10,[%[sc],#8]\n"
            "ldrh w11,[%[sc],#10]\n"
            "ldrh w12,[%[sc],#12]\n"
            "ldrh w13,[%[sc],#14]\n"
            "add x6,%[dir],w6,uxtw #2\n"
            "add x7,%[dir],w7,uxtw #2\n"
            "add x8,%[dir],w8,uxtw #2\n"
            "add x9,%[dir],w9,uxtw #2\n"
            "add x10,%[dir],w10,uxtw #2\n"
            "add x11,%[dir],w11,uxtw #2\n"
            "add x12,%[dir],w12,uxtw #2\n"
            "add x13,%[dir],w13,uxtw #2\n"
            "ldar w6,[x6]\n"
            "ldar w7,[x7]\n"
            "ldar w8,[x8]\n"
            "ldar w9,[x9]\n"
            "ldar w10,[x10]\n"
            "ldar w11,[x11]\n"
            "ldar w12,[x12]\n"
            "ldar w13,[x13]\n"
            "orr w14,w6,w7\n"
            "orr w15,w8,w9\n"
            "orr w16,w10,w11\n"
            "orr w17,w12,w13\n"
            "orr w14,w14,w15\n"
            "orr w16,w16,w17\n"
            "orr w14,w14,w16\n"
            "tst w14,#0xffff0000\n"
            "b.ne 10f\n"
            "and w14,w6,w7\n"
            "and w15,w8,w9\n"
            "and w16,w10,w11\n"
            "and w17,w12,w13\n"
            "and w14,w14,w15\n"
            "and w16,w16,w17\n"
            "and w14,w14,w16\n"
            "tst w14,#0x8000\n"
            "b.eq 10f\n"
            "and w6,w6,#0x7fff\n"
            "and w7,w7,#0x7fff\n"
            "and w8,w8,#0x7fff\n"
            "and w9,w9,#0x7fff\n"
            "and w10,w10,#0x7fff\n"
            "and w11,w11,#0x7fff\n"
            "and w12,w12,#0x7fff\n"
            "and w13,w13,#0x7fff\n"
            "orr w14,w6,w7,lsl #16\n"
            "orr w15,w8,w9,lsl #16\n"
            "orr w16,w10,w11,lsl #16\n"
            "orr w17,w12,w13,lsl #16\n"
            "stp w14,w15,[%[slots]]\n"
            "stp w16,w17,[%[slots],#8]\n"
            "zip1 v1.16b,v1.16b,v1.16b\n"
            "zip1 v2.16b,v2.16b,v2.16b\n"
            "shl v3.16b,v2.16b,#4\n"
            "eor v0.16b,v0.16b,v3.16b\n"
            "ld1 {v4.8h},[%[slots]]\n"
            "zip1 v5.8h,v4.8h,v4.8h\n"
            "zip2 v6.8h,v4.8h,v4.8h\n"
            "uzp1 v1.16b,v5.16b,v6.16b\n"
            "uzp2 v2.16b,v5.16b,v6.16b\n"
            "movi v3.16b,#0\n"
            "st4 {v0.16b-v3.16b},[%[idx]]\n"
            "3:\n"
            GATHER_16
            "ld4 {v4.16b-v7.16b},[%[pix]]\n"
            "trn1 v0.16b,v5.16b,v6.16b\n"
            "trn2 v1.16b,v5.16b,v6.16b\n"
            "st1 {v4.16b},[%[dy]]\n"
            "urhadd v0.16b,v0.16b,v1.16b\n"
            "st1 {v0.16b},[%[dc]]\n"
            "add %[sy],%[sy],#16\n"
            "add %[sc],%[sc],#16\n"
            "add %[dy],%[dy],#16\n"
            "add %[dc],%[dc],#16\n"
            "subs %w[n],%w[n],#1\n"
            "b.ne 1b\n"
            "10:\n"
            : [sy] "+&r"(s_y), [sc] "+&r"(s_c), [dy] "+&r"(d_y), [dc] "+&r"(d_c),
              [n] "+&r"(n)
            : [dir] "r"(dir), [t] "r"(pages), [idx] "r"(index),
              [pix] "r"(pixels), [slots] "r"(slots)
            : "cc","memory","x6","x7","x8","x9","x10","x11","x12","x13",
              "x14","x15","x16","x17","x19","x20","x21","x22",
              "v0","v1","v2","v3","v4","v5","v6","v7");
        uint32_t done = (blocks - off) - n;
        off += done;
        if (n) {
            __atomic_fetch_add(&cache->stats.slow_blocks, 1u, __ATOMIC_RELAXED);
            built += jpeg_cube_page_row_scalar(cube, cache, sy + (off << 4), sc + (off << 4),
                                               dy + (off << 4), dc + (off << 4), 16u);
            ++off;
        }
    }
    uint32_t used = blocks << 4;
    if (used < width)
        built += jpeg_cube_page_row_scalar(cube, cache, sy + used, sc + used,
                                           dy + used, dc + used, width - used);
    uint64_t cycle1 = page_cycles_now();
    __atomic_fetch_add(&cache->stats.row_cycles, (uint32_t)(cycle1 - cycle0),
                       __ATOMIC_RELAXED);
    __atomic_fetch_add(&cache->stats.row_calls, 1u, __ATOMIC_RELAXED);
    return built;
}
#endif /* V71R7_LUT_PAGE_CODE */
#undef GATHER_16_OPERANDS
#undef STORE_16_IF_HIT
#undef GATHER_16

#else /* Non-AArch64 fallback */

void jpeg_cube_fill_lines_neon(uint32_t *first, uint32_t bytes, uint32_t value)
{
    for (uint32_t i = 0; i < bytes / 4u; ++i) first[i] = value;
}

uint32_t jpeg_cube_sparse_row_neon(const JpegCube *cube, uint32_t *table,
                                   const uint8_t *sy, const uint8_t *sc,
                                   uint8_t *dy, uint8_t *dc, uint32_t width)
{
    return jpeg_cube_sparse_row_scalar(cube, table, sy, sc, dy, dc, width);
}

void jpeg_cube_exact_row_neon(const uint32_t *table, const uint8_t *sy, const uint8_t *sc,
                              uint8_t *dy, uint8_t *dc, uint32_t width)
{
    jpeg_cube_exact_row(table, sy, sc, dy, dc, width);
}

uint32_t jpeg_cube_cache_row_neon(const JpegCube *cube, uint32_t *cache,
                                  const uint8_t *sy, const uint8_t *sc,
                                  uint8_t *dy, uint8_t *dc, uint32_t width)
{
    return jpeg_cube_cache_row_scalar(cube, cache, sy, sc, dy, dc, width);
}

#if V71R7_LUT_PAGE_CODE
uint32_t jpeg_cube_page_row_neon(const JpegCube *cube, JpegPageCache *cache,
                                 const uint8_t *sy, const uint8_t *sc,
                                 uint8_t *dy, uint8_t *dc, uint32_t width)
{
    if (cache) {
        __atomic_fetch_add(&cache->stats.row_calls, 1u, __ATOMIC_RELAXED);
    }
    return jpeg_cube_page_row_scalar(cube, cache, sy, sc, dy, dc, width);
}
#endif

#endif /* __aarch64__ */

/* ---- Runtime NEON Sentinel Hardware Probe (lives ONLY in this NEON TU!) ---- */

#if defined(__aarch64__) && !defined(V71R7_HOST_TEST) && !defined(__APPLE__)

V71R7_DEFINE_NEON_SENTINEL_ASM(v71r7_neon_sentinel_hw_probe)

#elif defined(__aarch64__) && defined(V71R7_HOST_TEST)

/* Userspace Apple Silicon / AArch64 NEON canary self-test (verifies real d8..d15
 * across delay() call and real v0..v31 register file preservation). */
unsigned v71r7_neon_sentinel_hw_probe(int32_t (*delay)(uint32_t))
{
    uint64_t expected[64];
    uint64_t observed[64];
    for (uint64_t i = 0u; i < 64u; ++i) {
        expected[i] = UINT64_C(0x5eb19c73d284a60f) ^ (i * UINT64_C(0x9e3779b97f4a7c15));
        observed[i] = 0u;
    }

    /* Phase 1: check PCS callee-saved d8..d15 across delay(1) */
    uint64_t saved_d[8];
    int32_t drc = 0;
    __asm__ volatile(
        "stp d8,  d9,  [%[sav], #0]\n"
        "stp d10, d11, [%[sav], #16]\n"
        "stp d12, d13, [%[sav], #32]\n"
        "stp d14, d15, [%[sav], #48]\n"
        "ldp d8,  d9,  [%[exp], #0]\n"
        "ldp d10, d11, [%[exp], #16]\n"
        "ldp d12, d13, [%[exp], #32]\n"
        "ldp d14, d15, [%[exp], #48]\n"
        "mov w0, #1\n"
        "blr %[fn]\n"
        "mov %w[rc], w0\n"
        "stp d8,  d9,  [%[obs], #0]\n"
        "stp d10, d11, [%[obs], #16]\n"
        "stp d12, d13, [%[obs], #32]\n"
        "stp d14, d15, [%[obs], #48]\n"
        "ldp d8,  d9,  [%[sav], #0]\n"
        "ldp d10, d11, [%[sav], #16]\n"
        "ldp d12, d13, [%[sav], #32]\n"
        "ldp d14, d15, [%[sav], #48]\n"
        : [rc] "=&r"(drc)
        : [sav] "r"(saved_d), [exp] "r"(expected), [obs] "r"(observed), [fn] "r"(delay)
        : "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11",
          "x12", "x13", "x14", "x15", "x16", "x17", "x30",
          "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7",
          "v16", "v17", "v18", "v19", "v20", "v21", "v22", "v23",
          "v24", "v25", "v26", "v27", "v28", "v29", "v30", "v31", "cc", "memory"
    );
    if (drc != 0) {
        return V71R7_NEON_FAILED;
    }
    for (unsigned i = 0u; i < 8u; ++i) {
        if (observed[i] != expected[i]) {
            return V71R7_NEON_FAILED;
        }
    }

    /* Phase 2: load all v0..v31 (64 x 64-bit lanes), wait briefly, verify all 64 lanes */
    __asm__ volatile(
        "stp d8,  d9,  [%[sav], #0]\n"
        "stp d10, d11, [%[sav], #16]\n"
        "stp d12, d13, [%[sav], #32]\n"
        "stp d14, d15, [%[sav], #48]\n"
        "mov x9, %[exp]\n"
        "ld1 {v0.16b-v3.16b},   [x9], #64\n"
        "ld1 {v4.16b-v7.16b},   [x9], #64\n"
        "ld1 {v8.16b-v11.16b},  [x9], #64\n"
        "ld1 {v12.16b-v15.16b}, [x9], #64\n"
        "ld1 {v16.16b-v19.16b}, [x9], #64\n"
        "ld1 {v20.16b-v23.16b}, [x9], #64\n"
        "ld1 {v24.16b-v27.16b}, [x9], #64\n"
        "ld1 {v28.16b-v31.16b}, [x9], #64\n"
        "mov w10, #1000\n"
        "1: yield\n"
        "subs w10, w10, #1\n"
        "b.ne 1b\n"
        "mov x9, %[obs]\n"
        "st1 {v0.16b-v3.16b},   [x9], #64\n"
        "st1 {v4.16b-v7.16b},   [x9], #64\n"
        "st1 {v8.16b-v11.16b},  [x9], #64\n"
        "st1 {v12.16b-v15.16b}, [x9], #64\n"
        "st1 {v16.16b-v19.16b}, [x9], #64\n"
        "st1 {v20.16b-v23.16b}, [x9], #64\n"
        "st1 {v24.16b-v27.16b}, [x9], #64\n"
        "st1 {v28.16b-v31.16b}, [x9], #64\n"
        "ldp d8,  d9,  [%[sav], #0]\n"
        "ldp d10, d11, [%[sav], #16]\n"
        "ldp d12, d13, [%[sav], #32]\n"
        "ldp d14, d15, [%[sav], #48]\n"
        :
        : [sav] "r"(saved_d), [exp] "r"(expected), [obs] "r"(observed)
        : "x9", "x10",
          "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7",
          "v16", "v17", "v18", "v19", "v20", "v21", "v22", "v23",
          "v24", "v25", "v26", "v27", "v28", "v29", "v30", "v31", "cc", "memory"
    );
    for (unsigned i = 0u; i < 64u; ++i) {
        if (observed[i] != expected[i]) {
            return V71R7_NEON_FAILED;
        }
    }
    return V71R7_NEON_PASS;
}

#else

unsigned v71r7_neon_sentinel_hw_probe(int32_t (*delay)(uint32_t))
{
    return (delay && delay(1u) == 0) ? V71R7_NEON_PASS : V71R7_NEON_FAILED;
}

#endif
