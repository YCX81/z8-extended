/* SPDX-License-Identifier: GPL-3.0-only
 * Z8 C3.11 / V71.7 platform Class 0x24 allocator (incl. XM6 512 MiB spacer retry),
 * D-cache maintenance, and safe RAM reader.
 * Freestanding C11, scalar-only (-mgeneral-regs-only), zero .data/.bss.
 */
#ifndef Z8_NATIVE_PHOTO_PLATFORM_H
#define Z8_NATIVE_PHOTO_PLATFORM_H

#include <stddef.h>
#include <stdint.h>
#include "z8_native_filmsim_photo.h"

/* 512 MiB (1 << 29) CEVA-XM6 Core 0 IOMMU window boundary check.
 * Returns 1 if [dma, dma + actual - 1] straddles a 512 MiB window boundary
 * or is invalid (actual == 0 or arithmetic overflow). */
static inline int z8_fs_plat_span_straddles_512m(uint64_t dma, uint32_t actual)
{
    if (!actual) {
        return 1;
    }
    if (dma > UINT64_MAX - (uint64_t)(actual - 1u)) {
        return 1;
    }
    return (dma >> 29) != ((dma + (uint64_t)(actual - 1u)) >> 29);
}

/* Optional injectable ops for host unit testing of the 512 MiB spacer retry logic.
 * Pass NULL to use the concrete Z8 C3.11 bare-metal Class 0x24 allocator. */
typedef struct {
    int  (*alloc_raw)(void *ctx, uint32_t requested, struct z8_nfsp_allocation *out);
    void (*release_raw)(void *ctx, struct z8_nfsp_allocation *blk);
    void (*on_spacer)(void *ctx, uint64_t spacer_dma, uint32_t spacer_actual,
                      uint64_t fresh_dma, int ok);
    void *ctx;
} Z8Class24SpacerOps;

/* Maximum single-block size eligible for 2x transient 512 MiB spacer retry.
 * Covers all XM6 arenas (ext_ws 512 KiB, rgblut <=2.7 MiB, diag 4.0 MiB, Live 5.37 MiB)
 * while preventing 45MP still blocks (45-94 MiB) from doubling Selector 0 peak to 188 MiB. */
#define Z8_FS_XM6_SPACER_MAX_BYTES   UINT32_C(0x01800000) /* 24 MiB */

/* Class 0x24 allocator guaranteed not to straddle a 512 MiB XM6 IOMMU boundary:
 * If the first allocation straddles ((dma >> 29) != ((dma + actual - 1) >> 29)),
 * holds the straddling block as a spacer (only when requested <= Z8_FS_XM6_SPACER_MAX_BYTES),
 * allocates a fresh non-straddling block, frees the spacer, and logs FX_Z8_FLIGHT_XM6_SPACER. */
int z8_fs_plat_alloc_class24_xm6_ops(uint32_t requested,
                                     struct z8_nfsp_allocation *out,
                                     const Z8Class24SpacerOps *ops);
int z8_fs_plat_alloc_class24_xm6(uint32_t requested, struct z8_nfsp_allocation *out);

/* Reserve-guarded Class 0x24 allocator for NFSP, Async HDF, Live and XM6 slabs:
 * Atomically checks inside CONFIG_MUTEX via stock 0x40cdad30(0x24, requested + min_reserve_bytes)
 * that Class 0x24 retains at least `min_reserve_bytes` contiguous free headroom
 * for Playback's 0x5a..0x5f subpool carve (63 Class 0x24 units = 688.08 MiB;
 * the default guard keeps 64 units = 699 MiB) BEFORE allocating. */
int      z8_fs_plat_alloc_class24_reserved(uint32_t requested, uint32_t min_reserve_bytes,
                                           struct z8_nfsp_allocation *out);
uint32_t z8_fs_plat_class24_free_chunks(uint32_t chunk_bytes);
uint8_t *z8_fs_plat_cpu_alias(uint64_t dma, uint32_t bytes);

/* Narrow read exception for a completed, allocation-checked Z8 chroma
 * plane. The two inherited Z9 extents split a single 4 KiB page here.
 * Never widen the allocator, generic CPU alias, or metadata reader. */
static inline int z8_fs_owned_chroma_crossing(const struct z8_nfsp_plane *d,
                                              uint64_t addr, uint32_t bytes)
{
    const uint64_t lo = UINT64_C(0x8adf8da00), hi = UINT64_C(0x8adf8dc00);
    const uint32_t plane = 8256u * 5504u;
    if (!d || !bytes || bytes > 32u * 8256u || ((addr | bytes) & 63u) ||
        addr >= hi || addr < lo - 32u * 8256u || addr + bytes <= lo)
        return 0;
    const struct z8_photo_descriptor *s = &d->source;
    return s->storage_width == 8256u && s->storage_height == 5504u &&
           s->y_stride == 8256u && s->uv_stride == 8256u &&
           d->y_bytes == plane && d->uv_bytes == plane &&
           s->y_address >= UINT64_C(0x840000000) && s->y_address < lo &&
           s->uv_address == s->y_address + plane && s->uv_address < lo &&
           s->uv_address + plane > hi && addr >= s->uv_address &&
           addr + bytes <= s->uv_address + plane;
}

#ifndef FILMSIM_HOST_TEST
const uint8_t *z8_fs_plat_map_owned_chroma(const struct z8_nfsp_plane *d,
                                           uint64_t addr, uint32_t bytes);
#endif

#endif /* Z8_NATIVE_PHOTO_PLATFORM_H */
