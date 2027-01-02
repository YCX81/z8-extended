/* SPDX-License-Identifier: GPL-3.0-only
 * Runtime worker for modules/mf-confirm:
 *  - Read-only Plane-3 AF focus-box observer (hook 0x40380A9C) + user grid XY fallback
 *  - Synchronous MF PDAF observer (hook 0x40E11464, post-0x40E11F70) + non-CPU N/R
 *    bottom-left electronic rangefinder arrow linkage
 *  - Reads Nikon Custom Setting f8 (0x020017F7) for Z-mount electronic lenses;
 *    uses Manual Ring Direction menu setting for all lenses not honoring f8
 *  - Reads Layer 0 Pool 0 Y-plane (throttled <= 30 Hz) for Sharpness Indicator
 *  - Updates Trap Focus state and composes dual-style Focus Guide + Sharpness Indicator
 *    sprites for the shared LiveView overlay owner (core/runtime/media/overlay.inc).
 */
#include "mf_confirm_abi.h"
#include "mf_signal.h"
#include "mf_meter.h"
#include "mf_hud.h"
#include "z8_layer0_tap.h"

#ifndef V71R7_HOST_TEST
#include "z8_features.h"
#endif

#define MF_HUD_THROTTLE_MS      33u /* <= 30 Hz steady-state HUD easing */
#define MF_HUD_MOVE_COALESCE_MS 16u /* <= 60 Hz VSync coalesce cap for live Plane-3 moves */
#define MF_F8_CACHE_TTL_MS     500u /* Custom Setting f8 ROM query cache TTL */
#define MF_PDAF_STALE_MS       350u /* Staleness guard for mf_pdaf_slot (ms)              */

/* Lock-free 2-slot Plane-3 AF box observer (slot 0 = LCD, slot 1 = EVF).
 * Strictly single-writer: mf_confirm_plane3_observe_c ONLY. */
typedef struct {
    uint32_t seq;
    int16_t  bx;
    int16_t  by;
    int16_t  bw;
    int16_t  bh;
    int16_t  disp_w;
    int16_t  disp_h;
    uint8_t  valid;
    uint8_t  pv_sw; /* 0 = Photo, 1 = Video (prevents cross-mode stale box carryover) */
    uint8_t  pad[2];
} mf_plane3_slot_t;

/* Lock-free synchronous PDAF snapshot slot (single-writer: mf_confirm_pdaf_observe_c).
 * Captures the finalized raw optical tuple from 0x40E11464 BEFORE any non-CPU UI swap. */
typedef struct {
    uint32_t seq;            /* even = stable, odd = writer active; cycle_seq = seq >> 1 */
    uint32_t dir_raw;        /* raw optical 0..4 BEFORE any non-CPU rangefinder swap */
    uint32_t verdict;        /* [x0 + 0x08]: 1/3=in-focus, 2=defocused */
    int32_t  defocus_signed; /* [x0 + 0x0C]: signed Q8 um */
    int32_t  thresh;         /* *(int32_t *)0x0A037DBCDC: Q8 um */
    uint32_t lens_type;      /* 0=non-CPU, 1=F, 2/3=Z */
    int32_t  lens_per_mm;    /* camera + 0x1A4 (>= 1000 => electronic Z focus-by-wire) */
    uint32_t timestamp_ms;
    uint8_t  valid;
    uint8_t  pad[3];
} mf_pdaf_slot_t;

static uint8_t mf_read_pv_sw(void)
{
#ifndef V71R7_HOST_TEST
    return (*(const volatile uint32_t *)(uintptr_t)UINT64_C(0x0A03BD062C) != 0u) ? 1u : 0u;
#else
    return 0u;
#endif
}

static mf_plane3_slot_t mf_plane3_slots[2];
static mf_pdaf_slot_t   mf_pdaf_slot;

/* Worker-only state grouped into a single struct so AArch64 large-model codegen
 * loads one base pointer instead of dozens of separate movz/movk sequences. */
typedef struct {
    mf_route_b_filter_t filter;
    mf_meter_state_t    meter;
    mf_hud_input_t      cached_in;
    mf_guide_snapshot_t target_snap;
    mf_guide_snapshot_t cached_snap;
    uint32_t            last_poll_ms;
    uint32_t            last_move_ms;
    uint32_t            last_sharp_ms;
    uint32_t            disp_ease_ms;
    uint32_t            f8_cache_ms;
    uint32_t            last_p3_seq[2];
    uint32_t            last_guide_tok;
    uint32_t            last_sharp_tok;
    uint32_t            last_lens_type;
    int32_t             last_lens_per_mm;
    uint32_t            last_af_area;
    uint16_t            last_vw;
    uint16_t            last_vh;
    uint16_t            disp_theta_q4;
    uint8_t             disp_dir;
    uint8_t             disp_style;
    uint8_t             disp_init;
    uint8_t             last_cam_pose;
    uint8_t             has_poll;
    uint8_t             has_sharp_sample;
    uint8_t             f8_cache_val;
    uint8_t             f8_cache_valid;
} mf_worker_state_t;

static mf_worker_state_t mf_wk;

#ifdef V71R7_HOST_TEST
typedef struct {
    uint32_t system_ready;
    uint32_t now_ms;
    uint32_t mf_mode;
    uint32_t lens_type;
    int32_t  lens_per_mm;
    uint8_t  f8_reverse_ring;
    uint32_t dir_raw;
    uint8_t  in_focus;
    int32_t  defocus_signed;
    int32_t  thresh;
    int16_t  af_q12[4];
    int16_t  grid_xy[2];
    uint8_t  cam_pose;
    int      y_plane_ok;
    Z8Layer0YPlane y_plane;
    int      y_plane_still_valid;
    uint8_t  face_badge_on;
    uint8_t  af_manual_override;
    uint32_t af_area;
} mf_runtime_host_env_t;

extern mf_runtime_host_env_t mf_runtime_host_env;
static uint32_t mf_host_fallback_seq;

void mf_runtime_host_reset_slots(void)
{
    __atomic_store_n(&mf_plane3_slots[0].seq, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&mf_plane3_slots[0].valid, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&mf_plane3_slots[1].seq, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&mf_plane3_slots[1].valid, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&mf_pdaf_slot.seq, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&mf_pdaf_slot.valid, 0u, __ATOMIC_RELAXED);
    mf_host_fallback_seq = 0u;
}
#endif

static uint32_t mf_rt_now_ms(void)
{
#ifndef V71R7_HOST_TEST
    return mf_confirm_now_ms();
#else
    return mf_runtime_host_env.now_ms;
#endif
}

static uint32_t mf_elapsed_ms(uint32_t now_ms, uint32_t ref_ms)
{
    int32_t d = (int32_t)(now_ms - ref_ms);
    return (d > 0) ? (uint32_t)d : 0u;
}

static void mf_cpu_yield(void)
{
#if defined(__aarch64__) && !defined(V71R7_HOST_TEST)
    __asm__ volatile("yield" ::: "memory");
#endif
}

static int mf_rt_system_ready(void)
{
#ifndef V71R7_HOST_TEST
    return (z8_system_state() == Z8_SYSTEM_READY) ? 1 : 0;
#else
    return mf_runtime_host_env.system_ready ? 1 : 0;
#endif
}

static int mf_valid_ram_ptr(uintptr_t va, uint32_t bytes, uint32_t align)
{
#ifndef V71R7_HOST_TEST
    if ((va & (uintptr_t)(align - 1u)) != 0u) return 0;
    if (va >= UINT64_C(0x0A00000000) && va <= UINT64_C(0x0A80000000) - (uint64_t)bytes) return 1;
    if (va >= UINT64_C(0x0E00000000) && va <= UINT64_C(0x0E80000000) - (uint64_t)bytes) return 1;
    return 0;
#else
    (void)bytes;
    (void)align;
    return (va != 0u) ? 1 : 0;
#endif
}

/* Nikon Z8 prop 0x4000013c (0x0A03B992B0): hardware-verified 1 whenever AF-S/AF-C
 * temporary manual focus ring override (a14) is active, even if a13 Peaking is Off;
 * immediately clears to 0 on AF half-press return. */
static uint32_t mf_read_af_manual_override(void)
{
#ifndef V71R7_HOST_TEST
    return (*(const volatile uint32_t *)(uintptr_t)Z8_DRAM_AF_MANUAL_OVERRIDE_VA != 0u) ? 1u : 0u;
#else
    return mf_runtime_host_env.af_manual_override ? 1u : 0u;
#endif
}

/* Unified Photo + Video active AF-Area mode (0x0A038FAAC0 + 0x119C, written every AF cycle
 * by 0x40E19200 via 0x40E0DD60): 6 = Auto-area AF (no user-movable focus point). */
static uint32_t mf_read_af_area(void)
{
#ifndef V71R7_HOST_TEST
    return *(const volatile uint32_t *)(uintptr_t)Z8_DRAM_MF_AF_AREA_VA;
#else
    return mf_runtime_host_env.af_area;
#endif
}

static uint8_t mf_read_stock_f8_reverse_ring(void)
{
#ifndef V71R7_HOST_TEST
    typedef uint32_t (*rom_get_setting_fn_t)(uint32_t);
    rom_get_setting_fn_t fn = (rom_get_setting_fn_t)(uintptr_t)Z8_MF_ROM_GET_SETTING_VA;
    return (fn(Z8_MF_SETTING_F8_REVERSE_RING) == 1u) ? 1u : 0u;
#else
    return mf_runtime_host_env.f8_reverse_ring ? 1u : 0u;
#endif
}

/* Effective focus ring direction for Focus Ring Turn Hint & N/R badge:
 * - Z-mount electronic focus-by-wire lenses (lens_type >= 2 && per_mm >= 1000)
 *   ALWAYS follow Nikon Custom Setting f8 (0x020017F7), ignoring our menu setting.
 * - All lenses that do not honor f8 (non-CPU, F-mount/FTZ, mechanical-ring Z CPU)
 *   follow our Manual Ring Direction menu setting (0=N, 1=R). */
static uint8_t mf_resolve_effective_ring_dir(mf_worker_state_t *wk,
                                             uint32_t lens_type,
                                             int32_t lens_per_mm,
                                             uint32_t now_ms)
{
    if (lens_type >= 2u && lens_per_mm >= 1000) {
        if (!wk->f8_cache_valid || mf_elapsed_ms(now_ms, wk->f8_cache_ms) >= MF_F8_CACHE_TTL_MS) {
            wk->f8_cache_val   = mf_read_stock_f8_reverse_ring();
            wk->f8_cache_ms    = now_ms;
            wk->f8_cache_valid = 1u;
        }
        return wk->f8_cache_val;
    }
    return mf_confirm_get_cfg(MF_CFG_RING_DIR) ? 1u : 0u;
}

/* Nikon Z8 Plane-3 AF CLUT (0x42AC0508) priority classifier covering both Day and
 * Warm Display / Night Vision palettes:
 * - Prio 3: Active red/green user focus box (Day: 1, 2, 7, 11; Warm: 20, 21, 26, 30)
 * - Prio 2: White/amber active focus box (Day: 6, 8, 15; Warm: 25, 27, 29)
 * - Prio 1: Secondary active box (3, 12, 22)
 * - Prio 0: Rejected (black shadows 0, 4, 5, 14, 18, 24, 28; gray unselected 23; unknown) */
static int mf_plane3_color_prio(uint32_t col)
{
    switch (col & 0xFFu) {
    case 1u: case 2u: case 7u: case 11u:
    case 20u: case 21u: case 26u: case 30u:
        return 3;
    case 6u: case 8u: case 15u:
    case 25u: case 27u: case 29u:
        return 2;
    case 3u: case 12u: case 22u:
        return 1;
    default:
        return 0;
    }
}

/* Scan a Nikon Plane-3 AF record array (16 B per record) and extract the active user
 * focus box in display coordinates. */
static int mf_plane3_scan_records(const uint8_t *arr, uint32_t cnt,
                                  int32_t disp_w, int32_t disp_h,
                                  int16_t *out_x, int16_t *out_y,
                                  int16_t *out_w, int16_t *out_h)
{
    int best_prio = 0;
    int32_t u_x0 = 0, u_y0 = 0, u_x1 = 0, u_y1 = 0;
    int32_t best_x = 0, best_y = 0, best_w = 0, best_h = 0;
    int32_t best_area = 0x7FFFFFFF;
    int has_full = 0;
    int has_union = 0;

    for (uint32_t i = 0u; i < cnt; ++i) {
        const uint8_t *rec = arr + i * 16u;
        int32_t rx    = (int32_t)*(const int16_t *)(const void *)(rec + 4u);
        int32_t ry    = (int32_t)*(const int16_t *)(const void *)(rec + 6u);
        int32_t rw    = (int32_t)*(const int16_t *)(const void *)(rec + 8u);
        int32_t rh    = (int32_t)*(const int16_t *)(const void *)(rec + 10u);
        uint32_t col  = (*(const uint32_t *)(const void *)(rec + 12u)) & 0xFFu;

        if (rw < 1 || rh < 1) continue;
        if (rx < -16 || ry < -16 || rx >= disp_w || ry >= disp_h) continue;
        if (rw > (disp_w * 3) / 4 || rh > (disp_h * 3) / 4) continue;

        int prio = mf_plane3_color_prio(col);
        if (prio == 0) continue;

        if (prio > best_prio) {
            best_prio = prio;
            has_full = 0;
            has_union = 0;
            best_area = 0x7FFFFFFF;
        } else if (prio < best_prio) {
            continue;
        }

        if (rw >= 12 && rh >= 12) {
            int32_t area = rw * rh;
            if (!has_full || area < best_area) {
                best_area = area;
                best_x = rx;
                best_y = ry;
                best_w = rw;
                best_h = rh;
                has_full = 1;
            }
        } else if (rw >= 6 || rh >= 6) {
            /* Thin border bar / corner bracket belonging to the active focus box */
            if (!has_union) {
                u_x0 = rx;
                u_y0 = ry;
                u_x1 = rx + rw;
                u_y1 = ry + rh;
                has_union = 1;
            } else {
                if (rx < u_x0) u_x0 = rx;
                if (ry < u_y0) u_y0 = ry;
                if (rx + rw > u_x1) u_x1 = rx + rw;
                if (ry + rh > u_y1) u_y1 = ry + rh;
            }
        }
    }

    if (has_full) {
        *out_x = (int16_t)best_x;
        *out_y = (int16_t)best_y;
        *out_w = (int16_t)best_w;
        *out_h = (int16_t)best_h;
        return 1;
    }
    if (has_union) {
        int32_t uw = u_x1 - u_x0;
        int32_t uh = u_y1 - u_y0;
        if (uw >= 12 && uh >= 12 && uw <= (disp_w * 3) / 4 && uh <= (disp_h * 3) / 4) {
            *out_x = (int16_t)u_x0;
            *out_y = (int16_t)u_y0;
            *out_w = (int16_t)uw;
            *out_h = (int16_t)uh;
            return 1;
        }
    }
    return 0;
}

/* Read-only Plane-3 AF focus-box observer called before Nikon's 0x4038171C renderer.
 * Only bumps seq when the focus box geometry/mode actually changed, preventing 60 Hz
 * static Plane-3 redraws from faking movement and bypassing steady-state polling. */
void mf_confirm_plane3_observe_c(uint32_t disp_sel, const void *af_frame)
{
    (void)disp_sel;
    if (!mf_rt_system_ready() || mf_confirm_is_shutdown()) return;
    if (mf_confirm_get_cfg(MF_CFG_GUIDE) == 0u && mf_confirm_get_cfg(MF_CFG_SHARP) == 0u) return;
    if (mf_read_af_area() == Z8_MF_AF_AREA_AUTO) return;
    if (!mf_valid_ram_ptr((uintptr_t)af_frame, 0x38u, 8u)) return;

    const uint8_t *f = (const uint8_t *)af_frame;
    int32_t disp_w = (int32_t)*(const int16_t *)(const void *)(f + 0x0Cu);
    int32_t disp_h = (int32_t)*(const int16_t *)(const void *)(f + 0x0Eu);
    if (disp_w < 320 || disp_w > 4096 || disp_h < 240 || disp_h > 2160) return;

    uint32_t draw_mode = *(const uint32_t *)(const void *)(f + 0x00u);
    uint16_t cnt       = *(const uint16_t *)(const void *)(f + 0x20u);
    if (cnt == 0u || cnt > 64u) return;

    int16_t best_x = 0, best_y = 0, best_w = 0, best_h = 0;
    int found = 0;

    uintptr_t arr_va = *(const uintptr_t *)(const void *)(f + 0x18u);
    if (mf_valid_ram_ptr(arr_va, (uint32_t)cnt * 16u, 4u)) {
        found = mf_plane3_scan_records((const uint8_t *)arr_va, (uint32_t)cnt,
                                       disp_w, disp_h, &best_x, &best_y, &best_w, &best_h);
    }

    if (!found && draw_mode == 7u &&
        mf_valid_ram_ptr((uintptr_t)(f + 0x38u), (uint32_t)cnt * 16u, 4u)) {
        found = mf_plane3_scan_records(f + 0x38u, (uint32_t)cnt,
                                       disp_w, disp_h, &best_x, &best_y, &best_w, &best_h);
    }

    if (!found) return;

    uint32_t slot_idx = (disp_w >= 1200 || disp_h >= 1200) ? 1u : 0u;
    mf_plane3_slot_t *s = &mf_plane3_slots[slot_idx];
    uint8_t cur_pv = mf_read_pv_sw();

    /* Suppress no-op writes on static 60 Hz redraws or red/green color flips. */
    if (__atomic_load_n(&s->valid, __ATOMIC_RELAXED) &&
        __atomic_load_n(&s->bx, __ATOMIC_RELAXED) == best_x &&
        __atomic_load_n(&s->by, __ATOMIC_RELAXED) == best_y &&
        __atomic_load_n(&s->bw, __ATOMIC_RELAXED) == best_w &&
        __atomic_load_n(&s->bh, __ATOMIC_RELAXED) == best_h &&
        __atomic_load_n(&s->disp_w, __ATOMIC_RELAXED) == (int16_t)disp_w &&
        __atomic_load_n(&s->disp_h, __ATOMIC_RELAXED) == (int16_t)disp_h &&
        __atomic_load_n(&s->pv_sw, __ATOMIC_RELAXED) == cur_pv) {
        return;
    }

    uint32_t seq = __atomic_load_n(&s->seq, __ATOMIC_RELAXED);
    __atomic_store_n(&s->seq, seq + 1u, __ATOMIC_RELAXED); /* odd = writing */
    __atomic_thread_fence(__ATOMIC_RELEASE);               /* prevent payload hoist before odd seq */
    __atomic_store_n(&s->bx, best_x, __ATOMIC_RELAXED);
    __atomic_store_n(&s->by, best_y, __ATOMIC_RELAXED);
    __atomic_store_n(&s->bw, best_w, __ATOMIC_RELAXED);
    __atomic_store_n(&s->bh, best_h, __ATOMIC_RELAXED);
    __atomic_store_n(&s->disp_w, (int16_t)disp_w, __ATOMIC_RELAXED);
    __atomic_store_n(&s->disp_h, (int16_t)disp_h, __ATOMIC_RELAXED);
    __atomic_store_n(&s->valid, 1u, __ATOMIC_RELAXED);
    __atomic_store_n(&s->pv_sw, cur_pv, __ATOMIC_RELAXED);
    __atomic_store_n(&s->seq, seq + 2u, __ATOMIC_RELEASE); /* even = stable */
}

/* Synchronous post-observer at 0x40E11464 (immediately after stock bl 0x40E11F70).
 * Captures the finalized raw optical PDAF tuple for the current cycle with zero tearing,
 * then applies non-CPU N/R rangefinder arrow swap to *arg_x1 if configured. */
void mf_confirm_pdaf_observe_c(uintptr_t arg_x0, uintptr_t arg_x1, uint32_t ret_w0)
{
    if (ret_w0 != 1u) return;
    if (!mf_rt_system_ready() || mf_confirm_is_shutdown()) return;
    if ((mf_confirm_get_cfg(MF_CFG_MASTER) |
         mf_confirm_get_cfg(MF_CFG_GUIDE) |
         mf_confirm_get_cfg(MF_CFG_SHARP)) == 0u) {
        return;
    }
    if (!mf_valid_ram_ptr(arg_x0, 0x10u, 8u) || !mf_valid_ram_ptr(arg_x1, 4u, 4u)) return;

    uintptr_t camera = *(const volatile uintptr_t *)arg_x0;
    if (!mf_valid_ram_ptr(camera, 0x11C0u, 8u)) return;

    /* Fast exit in pure AF modes (allow pure MF or AF+M/A temporary manual ring override) */
    uint32_t mf_mode = *(const volatile uint32_t *)(camera + Z8_MF_CAM_MF_MODE_OFF);
    if (mf_mode != 0u && mf_read_af_manual_override() == 0u) return;

    uint32_t verdict        = *(const volatile uint32_t *)(arg_x0 + 8u);
    int32_t  defocus_signed = *(const volatile int32_t *)(arg_x0 + 12u);
    uint32_t dir_raw        = *(const volatile uint32_t *)arg_x1;
    uint32_t lens_type      = *(const volatile uint32_t *)(camera + Z8_MF_CAM_LENS_TYPE_OFF);
    int32_t  lens_per_mm    = *(const volatile int32_t *)(camera + Z8_MF_CAM_PER_MM_OFF);

#ifndef V71R7_HOST_TEST
    int32_t thresh = *(const volatile int32_t *)(uintptr_t)Z8_DRAM_MF_THRESH_VA;
#else
    int32_t thresh = mf_runtime_host_env.thresh;
#endif
    uint32_t now_ms = mf_rt_now_ms();

    /* Publish raw optical tuple BEFORE any non-CPU bottom-left arrow swap so Canon Style
     * always sees physical front/back focus and Turn Hint applies ring_dir exactly once. */
    uint32_t seq = __atomic_load_n(&mf_pdaf_slot.seq, __ATOMIC_RELAXED);
    __atomic_store_n(&mf_pdaf_slot.seq, seq + 1u, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    __atomic_store_n(&mf_pdaf_slot.dir_raw, dir_raw, __ATOMIC_RELAXED);
    __atomic_store_n(&mf_pdaf_slot.verdict, verdict, __ATOMIC_RELAXED);
    __atomic_store_n(&mf_pdaf_slot.defocus_signed, defocus_signed, __ATOMIC_RELAXED);
    __atomic_store_n(&mf_pdaf_slot.thresh, thresh, __ATOMIC_RELAXED);
    __atomic_store_n(&mf_pdaf_slot.lens_type, lens_type, __ATOMIC_RELAXED);
    __atomic_store_n(&mf_pdaf_slot.lens_per_mm, lens_per_mm, __ATOMIC_RELAXED);
    __atomic_store_n(&mf_pdaf_slot.timestamp_ms, now_ms, __ATOMIC_RELAXED);
    __atomic_store_n(&mf_pdaf_slot.valid, 1u, __ATOMIC_RELAXED);
    __atomic_store_n(&mf_pdaf_slot.seq, seq + 2u, __ATOMIC_RELEASE);

    /* Non-CPU lens bottom-left electronic rangefinder arrow linkage:
     * When non-CPU confirmation is active and Manual Ring Direction is Reversed (R),
     * swap POS (2, right arrow) <-> NEG (3, left arrow) in *arg_x1 so Nikon's stock
     * bottom-left rangefinder matches the non-CPU mechanical lens ring direction.
     * CPU lenses (lens_type != 0) are never modified here. */
    if (mf_mode == 0u && lens_type == 0u &&
        __atomic_load_n(&mf_confirm_enabled_flag, __ATOMIC_ACQUIRE) != 0u &&
        mf_confirm_get_cfg(MF_CFG_RING_DIR) == 1u) {
        if (dir_raw == Z8_MF_RAW_POS) {
            *(volatile uint32_t *)arg_x1 = Z8_MF_RAW_NEG;
        } else if (dir_raw == Z8_MF_RAW_NEG) {
            *(volatile uint32_t *)arg_x1 = Z8_MF_RAW_POS;
        }
    }
}

/* Returns: 1 = valid snapshot read, 0 = slot uninitialized, -1 = transient writer contention. */
static int mf_read_pdaf_slot(mf_pdaf_slot_t *out, uint32_t *out_cycle_seq)
{
    for (uint32_t tries = 0u; tries < 8u; ++tries) {
        uint32_t seq1 = __atomic_load_n(&mf_pdaf_slot.seq, __ATOMIC_ACQUIRE);
        if (seq1 & 1u) {
            mf_cpu_yield();
            continue;
        }
        uint32_t dir_raw        = __atomic_load_n(&mf_pdaf_slot.dir_raw, __ATOMIC_RELAXED);
        uint32_t verdict        = __atomic_load_n(&mf_pdaf_slot.verdict, __ATOMIC_RELAXED);
        int32_t  defocus_signed = __atomic_load_n(&mf_pdaf_slot.defocus_signed, __ATOMIC_RELAXED);
        int32_t  thresh         = __atomic_load_n(&mf_pdaf_slot.thresh, __ATOMIC_RELAXED);
        uint32_t lens_type      = __atomic_load_n(&mf_pdaf_slot.lens_type, __ATOMIC_RELAXED);
        int32_t  lens_per_mm    = __atomic_load_n(&mf_pdaf_slot.lens_per_mm, __ATOMIC_RELAXED);
        uint32_t timestamp_ms   = __atomic_load_n(&mf_pdaf_slot.timestamp_ms, __ATOMIC_RELAXED);
        uint8_t  valid          = __atomic_load_n(&mf_pdaf_slot.valid, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        uint32_t seq2 = __atomic_load_n(&mf_pdaf_slot.seq, __ATOMIC_RELAXED);
        if (seq1 != seq2) {
            mf_cpu_yield();
            continue;
        }
        if (!valid) return 0;
        out->seq            = seq1;
        out->dir_raw        = dir_raw;
        out->verdict        = verdict;
        out->defocus_signed = defocus_signed;
        out->thresh         = thresh;
        out->lens_type      = lens_type;
        out->lens_per_mm    = lens_per_mm;
        out->timestamp_ms   = timestamp_ms;
        out->valid          = valid;
        *out_cycle_seq = seq1 >> 1;
        return 1;
    }
    return -1;
}

static int mf_read_plane3_box_slot(uint32_t slot_idx, uint16_t vw, uint16_t vh,
                                   uint8_t cam_pose,
                                   uint16_t *out_x, uint16_t *out_y,
                                   uint16_t *out_w, uint16_t *out_h)
{
    const mf_plane3_slot_t *s = &mf_plane3_slots[slot_idx];
    uint8_t cur_pv = mf_read_pv_sw();
    for (uint32_t tries = 0u; tries < 8u; ++tries) {
        uint32_t seq1 = __atomic_load_n(&s->seq, __ATOMIC_ACQUIRE);
        if (seq1 & 1u) {
            mf_cpu_yield();
            continue;
        }
        uint8_t valid = __atomic_load_n(&s->valid, __ATOMIC_RELAXED);
        uint8_t pv_sw = __atomic_load_n(&s->pv_sw, __ATOMIC_RELAXED);
        int32_t bx    = (int32_t)__atomic_load_n(&s->bx, __ATOMIC_RELAXED);
        int32_t by    = (int32_t)__atomic_load_n(&s->by, __ATOMIC_RELAXED);
        int32_t bw    = (int32_t)__atomic_load_n(&s->bw, __ATOMIC_RELAXED);
        int32_t bh    = (int32_t)__atomic_load_n(&s->bh, __ATOMIC_RELAXED);
        int32_t dw    = (int32_t)__atomic_load_n(&s->disp_w, __ATOMIC_RELAXED);
        int32_t dh    = (int32_t)__atomic_load_n(&s->disp_h, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        uint32_t seq2 = __atomic_load_n(&s->seq, __ATOMIC_RELAXED);
        if (seq1 != seq2) {
            mf_cpu_yield();
            continue;
        }

        if (!valid || pv_sw != cur_pv || dw < 320 || dh < 240 || bw <= 0 || bh <= 0) return 0;

        int32_t sx, sy, sw, sh;
        if ((dw < dh) == (vw < vh)) {
            /* Same orientation (Landscape -> Landscape or pre-transposed Portrait -> Portrait). */
            sx = (bx * (int32_t)vw + (dw >> 1)) / dw;
            sy = (by * (int32_t)vh + (dh >> 1)) / dh;
            sw = (bw * (int32_t)vw + (dw >> 1)) / dw;
            sh = (bh * (int32_t)vh + (dh >> 1)) / dh;
        } else if (dw > dh && vw < vh) {
            /* Stock Nikon Plane-3 AF renderer (0x4038171C) stays in landscape sensor-aligned
             * coordinates (1024x682 LCD / 1280x960 EVF) while overlay.inc's OpenVG viewport
             * transposes to portrait (480x720 LCD / 960x1280 EVF). Rotate using raw G-sensor
             * pose (0x0A032B7B40), matching z8_pose18_stick.c st_project_q6_to_q4. */
            int32_t rx, ry;
            if (cam_pose == 1u) {
                rx = by;
                ry = dw - (bx + bw);
            } else {
                rx = dh - (by + bh);
                ry = bx;
            }
            sx = (rx * (int32_t)vw + (dh >> 1)) / dh;
            sy = (ry * (int32_t)vh + (dw >> 1)) / dw;
            sw = (bh * (int32_t)vw + (dh >> 1)) / dh;
            sh = (bw * (int32_t)vh + (dw >> 1)) / dw;
        } else {
            return 0;
        }

        if (sw < 12) sw = 12;
        if (sh < 12) sh = 12;
        if (sw > (int32_t)vw) sw = (int32_t)vw;
        if (sh > (int32_t)vh) sh = (int32_t)vh;
        if (sx < 0) sx = 0;
        if (sy < 0) sy = 0;
        if (sx + sw > (int32_t)vw) sx = (int32_t)vw - sw;
        if (sy + sh > (int32_t)vh) sy = (int32_t)vh - sh;

        *out_x = (uint16_t)sx;
        *out_y = (uint16_t)sy;
        *out_w = (uint16_t)sw;
        *out_h = (uint16_t)sh;
        return 1;
    }
    return 0;
}

static uint8_t mf_read_cam_pose(void)
{
#ifndef V71R7_HOST_TEST
    uint32_t raw = *(const volatile uint32_t *)(uintptr_t)Z8_DRAM_MF_POSE_VA;
    if (raw == 1u || raw == 2u) return (uint8_t)raw;
    return 0u;
#else
    return mf_runtime_host_env.cam_pose;
#endif
}

static void mf_resolve_focus_box(uint16_t vw, uint16_t vh, uint8_t cam_pose,
                                 uint16_t *bx, uint16_t *by, uint16_t *bw, uint16_t *bh)
{
    /* In Auto-area AF (Photo or Video), there is no user-movable focus point:
     * always center the Focus Guide at the exact screen center instead of clinging
     * to a stale box or grid coordinate from a previous AF-area mode. */
    if (mf_read_af_area() == Z8_MF_AF_AREA_AUTO) {
        mf_hud_project_af_box(2048, 2048, 240, 260, vw, vh, cam_pose, bx, by, bw, bh);
        return;
    }

    uint32_t primary = (vw >= 1200u || vh >= 1200u) ? 1u : 0u;
    if (mf_read_plane3_box_slot(primary, vw, vh, cam_pose, bx, by, bw, bh)) {
        return;
    }
    if (mf_read_plane3_box_slot(primary ^ 1u, vw, vh, cam_pose, bx, by, bw, bh)) {
        return;
    }

#ifndef V71R7_HOST_TEST
    const volatile int16_t *gxy = (const volatile int16_t *)(uintptr_t)Z8_DRAM_MF_AF_GRID_XY_VA;
    int16_t gx = gxy[0];
    int16_t gy = gxy[1];
#else
    int16_t gx = mf_runtime_host_env.grid_xy[0];
    int16_t gy = mf_runtime_host_env.grid_xy[1];
#endif
    if ((uint32_t)(int32_t)gx < 37u && (uint32_t)(int32_t)gy < 25u && (gx != 0 || gy != 0)) {
        int16_t cx_q12 = (int16_t)((((int32_t)gx * 2 + 1) * 2048) / 37);
        int16_t cy_q12 = (int16_t)((((int32_t)gy * 2 + 1) * 2048) / 25);
        mf_hud_project_af_box(cx_q12, cy_q12, 240, 260, vw, vh, cam_pose, bx, by, bw, bh);
        return;
    }

    mf_hud_project_af_box(2048, 2048, 240, 260, vw, vh, cam_pose, bx, by, bw, bh);
}

/* Read raw landscape sensor-aligned Plane-3 focus box (dw x dh, e.g. 1024x682 or 1280x960)
 * directly for Pool 0 Y-plane sampling without portrait rotation round-trips. */
static int mf_read_plane3_raw_slot(uint32_t slot_idx,
                                   int32_t *out_x, int32_t *out_y,
                                   int32_t *out_w, int32_t *out_h,
                                   int32_t *out_dw, int32_t *out_dh)
{
    const mf_plane3_slot_t *s = &mf_plane3_slots[slot_idx];
    uint8_t cur_pv = mf_read_pv_sw();
    for (uint32_t tries = 0u; tries < 8u; ++tries) {
        uint32_t seq1 = __atomic_load_n(&s->seq, __ATOMIC_ACQUIRE);
        if (seq1 & 1u) {
            mf_cpu_yield();
            continue;
        }
        uint8_t valid = __atomic_load_n(&s->valid, __ATOMIC_RELAXED);
        uint8_t pv_sw = __atomic_load_n(&s->pv_sw, __ATOMIC_RELAXED);
        int32_t bx    = (int32_t)__atomic_load_n(&s->bx, __ATOMIC_RELAXED);
        int32_t by    = (int32_t)__atomic_load_n(&s->by, __ATOMIC_RELAXED);
        int32_t bw    = (int32_t)__atomic_load_n(&s->bw, __ATOMIC_RELAXED);
        int32_t bh    = (int32_t)__atomic_load_n(&s->bh, __ATOMIC_RELAXED);
        int32_t dw    = (int32_t)__atomic_load_n(&s->disp_w, __ATOMIC_RELAXED);
        int32_t dh    = (int32_t)__atomic_load_n(&s->disp_h, __ATOMIC_RELAXED);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        uint32_t seq2 = __atomic_load_n(&s->seq, __ATOMIC_RELAXED);
        if (seq1 != seq2) {
            mf_cpu_yield();
            continue;
        }
        if (!valid || pv_sw != cur_pv || dw < 320 || dh < 240 || bw <= 0 || bh <= 0 || dw < dh) {
            return 0;
        }
        *out_x = bx; *out_y = by; *out_w = bw; *out_h = bh;
        *out_dw = dw; *out_dh = dh;
        return 1;
    }
    return 0;
}

static void mf_resolve_raw_focus_box(uint16_t vw, uint16_t vh,
                                     int32_t *rx, int32_t *ry, int32_t *rw, int32_t *rh,
                                     int32_t *rdw, int32_t *rdh)
{
    uint32_t primary = (vw >= 1200u || vh >= 1200u) ? 1u : 0u;
    int32_t dw = (primary == 1u) ? 1280 : 1024;
    int32_t dh = (primary == 1u) ? 960  : 682;

    if (mf_read_af_area() == Z8_MF_AF_AREA_AUTO) {
        *rx = (dw >> 1) - 24;
        *ry = (dh >> 1) - 24;
        *rw = 48;
        *rh = 48;
        *rdw = dw;
        *rdh = dh;
        return;
    }

    if (mf_read_plane3_raw_slot(primary, rx, ry, rw, rh, rdw, rdh)) return;
    if (mf_read_plane3_raw_slot(primary ^ 1u, rx, ry, rw, rh, rdw, rdh)) return;
    int32_t cx = dw >> 1;
    int32_t cy = dh >> 1;
#ifndef V71R7_HOST_TEST
    const volatile int16_t *gxy = (const volatile int16_t *)(uintptr_t)Z8_DRAM_MF_AF_GRID_XY_VA;
    int16_t gx = gxy[0];
    int16_t gy = gxy[1];
#else
    int16_t gx = mf_runtime_host_env.grid_xy[0];
    int16_t gy = mf_runtime_host_env.grid_xy[1];
#endif
    if ((uint32_t)(int32_t)gx < 37u && (uint32_t)(int32_t)gy < 25u && (gx != 0 || gy != 0)) {
        cx = (((int32_t)gx * 2 + 1) * dw) / 74;
        cy = (((int32_t)gy * 2 + 1) * dh) / 50;
    }
    *rx = cx - 24; *ry = cy - 24; *rw = 48; *rh = 48;
    *rdw = dw; *rdh = dh;
}

static __attribute__((noinline)) int mf_sample_l0_y_plane(uint16_t vw, uint16_t vh, uint32_t now_ms)
{
    Z8Layer0YPlane yp;
#ifndef V71R7_HOST_TEST
    int got = z8_layer0_latest_y_plane(&yp);
#else
    int got = mf_runtime_host_env.y_plane_ok;
    if (got) yp = mf_runtime_host_env.y_plane;
#endif
    if (!got) {
        if (mf_wk.meter.valid && mf_elapsed_ms(now_ms, mf_wk.meter.last_valid_ms) > MF_METER_STALE_MS) {
            mf_meter_reset(&mf_wk.meter);
        }
        return 0;
    }
    if (yp.y_va == 0u || yp.width < 16u || yp.height < 16u || yp.y_stride < yp.width) {
        return 0;
    }

    /* Project raw landscape sensor-aligned focus box onto Pool 0 Y-plane directly,
     * subtracting centered letterbox bars (Video LCD 54 px, Photo EVF 54 px, Video EVF 120 px)
     * and clamping to a compact [24, 48] px dense ROI centered on the PDAF point. */
    int32_t bx = 0, by = 0, bw = 48, bh = 48, dw = 1024, dh = 682;
    mf_resolve_raw_focus_box(vw, vh, &bx, &by, &bw, &bh, &dw, &dh);
    if (dw <= 0) dw = 1024;
    if (dh <= 0) dh = 682;

    int32_t bcx = bx + (bw >> 1);
    int32_t bcy = by + (bh >> 1);
    int32_t yw  = (int32_t)yp.width;
    int32_t yh  = (int32_t)yp.height;

    int32_t scaled_dh = (dh * yw + (dw >> 1)) / dw;
    int32_t scaled_dw = (dw * yh + (dh >> 1)) / dh;
    int32_t cx_yp, cy_yp, rw_i, rh_i;

    if (scaled_dh > yh + 2) {
        /* Vertical letterbox (e.g. 16:9 Video on 3:2 LCD or 3:2/16:9 on 4:3 EVF). */
        int32_t lb_y = (scaled_dh - yh) >> 1;
        cx_yp = (bcx * yw + (dw >> 1)) / dw;
        cy_yp = ((bcy * scaled_dh + (dh >> 1)) / dh) - lb_y;
        rw_i  = (bw * yw + (dw >> 1)) / dw;
        rh_i  = (bh * scaled_dh + (dh >> 1)) / dh;
    } else if (scaled_dw > yw + 2) {
        /* Horizontal pillarbox. */
        int32_t lb_x = (scaled_dw - yw) >> 1;
        cx_yp = ((bcx * scaled_dw + (dw >> 1)) / dw) - lb_x;
        cy_yp = (bcy * yh + (dh >> 1)) / dh;
        rw_i  = (bw * scaled_dw + (dw >> 1)) / dw;
        rh_i  = (bh * yh + (dh >> 1)) / dh;
    } else {
        cx_yp = (bcx * yw + (dw >> 1)) / dw;
        cy_yp = (bcy * yh + (dh >> 1)) / dh;
        rw_i  = (bw * yw + (dw >> 1)) / dw;
        rh_i  = (bh * yh + (dh >> 1)) / dh;
    }

    if (rw_i < 24) rw_i = 24;
    if (rh_i < 24) rh_i = 24;
    if (rw_i > 48) rw_i = 48;
    if (rh_i > 48) rh_i = 48;
    if (rw_i > yw) rw_i = yw;
    if (rh_i > yh) rh_i = yh;

    if (cx_yp < 0) cx_yp = 0;
    if (cy_yp < 0) cy_yp = 0;
    if (cx_yp >= yw) cx_yp = yw - 1;
    if (cy_yp >= yh) cy_yp = yh - 1;

    int32_t rx_i = cx_yp - (rw_i >> 1);
    int32_t ry_i = cy_yp - (rh_i >> 1);
    if (rx_i < 0) rx_i = 0;
    if (ry_i < 0) ry_i = 0;
    if (rx_i + rw_i > yw) rx_i = yw - rw_i;
    if (ry_i + rh_i > yh) ry_i = yh - rh_i;
    if (rx_i < 0) { rx_i = 0; rw_i = yw; }
    if (ry_i < 0) { ry_i = 0; rh_i = yh; }

    uint32_t samples = 0u;
    uint16_t mean_luma = 0u;
    uint32_t score = mf_meter_measure_roi_ex((const uint8_t *)(uintptr_t)yp.y_va,
                                             yp.width, yp.height, yp.y_stride,
                                             (uint16_t)rx_i, (uint16_t)ry_i,
                                             (uint16_t)rw_i, (uint16_t)rh_i,
                                             &samples, &mean_luma);

#ifndef V71R7_HOST_TEST
    if (!z8_layer0_y_plane_still_valid(yp.seq)) return 0;
#else
    if (!mf_runtime_host_env.y_plane_still_valid) return 0;
#endif
    uint16_t cx = (uint16_t)((uint16_t)rx_i + ((uint16_t)rw_i >> 1));
    uint16_t cy = (uint16_t)((uint16_t)ry_i + ((uint16_t)rh_i >> 1));
    return mf_meter_commit(&mf_wk.meter, score, samples, mean_luma, cx, cy, now_ms);
}

static void mf_reset_worker_cache(void)
{
    mf_worker_state_t *wk = &mf_wk;
    mf_signal_reset(&wk->filter);
    mf_meter_reset(&wk->meter);
    mf_hud_invalidate_caches();
    wk->last_guide_tok = 0u;
    wk->last_sharp_tok = 0u;
    wk->has_poll = 0u;
    wk->has_sharp_sample = 0u;
    wk->f8_cache_valid = 0u;
    wk->disp_init = 0u;
    wk->disp_theta_q4 = 960u;
    wk->disp_dir = (uint8_t)MF_GUIDE_DIR_NONE;
    wk->disp_style = 0u;
    wk->disp_ease_ms = 0u;
    wk->last_cam_pose = 0u;
    wk->last_p3_seq[0] = 0u;
    wk->last_p3_seq[1] = 0u;
    wk->target_snap.dir = MF_GUIDE_DIR_NONE;
    wk->target_snap.spread_q8 = 255u;
    wk->target_snap.spread_q12 = 4096u;
    wk->target_snap.theta_q4 = 0u;
    wk->target_snap.valid = 0u;
    wk->cached_snap = wk->target_snap;
    /* Keep mf_plane3_slots and mf_pdaf_slot strictly single-writer (hook threads only). */
}

static __attribute__((noinline)) void mf_ingest_pdaf_tick(mf_worker_state_t *wk, uint32_t mf_mode, uint32_t now_ms)
{
    mf_pdaf_slot_t pdaf;
    uint32_t cycle_seq = 0u;
    int pdaf_rc = mf_read_pdaf_slot(&pdaf, &cycle_seq);

    uint32_t dir_raw     = Z8_MF_RAW_NONE;
    uint8_t  in_focus    = 0u;
    int32_t  defocus     = Z8_MF_DEFOCUS_INVALID;
    int32_t  thresh      = Z8_MF_PDAF_DEFAULT_THRESH;
    uint32_t sample_ms   = now_ms;
    uint32_t lens_type   = 0u;
    int32_t  lens_per_mm = 0;
    int got_pdaf = 0;

    if (pdaf_rc == 1 && mf_elapsed_ms(now_ms, pdaf.timestamp_ms) <= MF_PDAF_STALE_MS) {
        got_pdaf    = 1;
        dir_raw     = pdaf.dir_raw;
        in_focus    = (pdaf.verdict == 1u || pdaf.verdict == 3u) ? 1u : 0u;
        defocus     = pdaf.defocus_signed;
        thresh      = (pdaf.thresh > 0) ? pdaf.thresh : Z8_MF_PDAF_DEFAULT_THRESH;
        sample_ms   = pdaf.timestamp_ms;
        lens_type   = pdaf.lens_type;
        lens_per_mm = pdaf.lens_per_mm;
    } else if (pdaf_rc >= 0) {
#ifndef V71R7_HOST_TEST
        lens_type   = *(const volatile uint32_t *)(uintptr_t)Z8_DRAM_NONCPU_LENS_VA;
        lens_per_mm = *(const volatile int32_t *)(uintptr_t)(Z8_DRAM_MF_CAMERA_VA + Z8_MF_CAM_PER_MM_OFF);
#else
        lens_type   = mf_runtime_host_env.lens_type;
        lens_per_mm = mf_runtime_host_env.lens_per_mm;
        if (pdaf_rc == 0) {
            dir_raw   = mf_runtime_host_env.dir_raw;
            in_focus  = mf_runtime_host_env.in_focus;
            defocus   = mf_runtime_host_env.defocus_signed;
            thresh    = (mf_runtime_host_env.thresh > 0) ? mf_runtime_host_env.thresh
                                                         : Z8_MF_PDAF_DEFAULT_THRESH;
            sample_ms = now_ms;
            cycle_seq = ++mf_host_fallback_seq;
            got_pdaf  = 1;
        }
#endif
    } else {
#ifndef V71R7_HOST_TEST
        lens_type   = *(const volatile uint32_t *)(uintptr_t)Z8_DRAM_NONCPU_LENS_VA;
        lens_per_mm = *(const volatile int32_t *)(uintptr_t)(Z8_DRAM_MF_CAMERA_VA + Z8_MF_CAM_PER_MM_OFF);
#else
        lens_type   = mf_runtime_host_env.lens_type;
        lens_per_mm = mf_runtime_host_env.lens_per_mm;
#endif
    }

    wk->last_lens_type   = lens_type;
    wk->last_lens_per_mm = lens_per_mm;

    if (pdaf_rc >= 0) {
        if (mf_mode == 0u) {
            mf_confirm_update_trap_state(&mf_confirm_gate_state, in_focus, dir_raw, now_ms);
        } else {
            mf_confirm_update_trap_state(&mf_confirm_gate_state, 0u, Z8_MF_RAW_NONE, now_ms);
        }
        if (got_pdaf) {
            mf_signal_eval_route_b_sync(&wk->filter, cycle_seq, dir_raw, in_focus,
                                        defocus, thresh, sample_ms, now_ms, &wk->target_snap);
        } else {
            mf_signal_reset(&wk->filter);
            wk->target_snap.dir          = MF_GUIDE_DIR_NONE;
            wk->target_snap.spread_q8    = 255u;
            wk->target_snap.spread_q12   = 4096u;
            wk->target_snap.theta_q4     = 0u;
            wk->target_snap.source_mode  = 1u;
            wk->target_snap.valid        = 0u;
            wk->target_snap.timestamp_ms = now_ms;
        }
        if (!wk->target_snap.valid || wk->target_snap.dir == MF_GUIDE_DIR_NONE) {
            wk->target_snap.dir        = MF_GUIDE_DIR_NONE;
            wk->target_snap.spread_q8  = 255u;
            wk->target_snap.spread_q12 = 4096u;
            wk->target_snap.theta_q4   = 0u;
            wk->target_snap.valid      = 0u;
        }
    }
}

static __attribute__((noinline)) uint16_t mf_step_display_easing(mf_worker_state_t *wk,
                                                                 uint8_t guide_on,
                                                                 uint8_t tdir,
                                                                 uint32_t now_ms)
{
    uint16_t tgt_q4 = mf_hud_spread_to_theta_q4(guide_on, tdir,
                                                wk->target_snap.valid ? wk->target_snap.spread_q12 : 4096u);
    uint16_t min_q4 = (guide_on == MF_GUIDE_STYLE_TURN_HINT) ? 128u : 144u;
    uint16_t max_q4 = (guide_on == MF_GUIDE_STYLE_TURN_HINT) ? 928u : 960u;

    if (!wk->disp_init || wk->disp_style != guide_on) {
        wk->disp_theta_q4 = tgt_q4;
        wk->disp_dir      = tdir;
        wk->disp_style    = guide_on;
        wk->disp_ease_ms  = now_ms;
        wk->disp_init     = 1u;
    } else if (tdir != wk->disp_dir) {
        if (tdir == (uint8_t)MF_GUIDE_DIR_IN_FOCUS) {
            wk->disp_theta_q4 = 0u;
        } else if (tdir == (uint8_t)MF_GUIDE_DIR_NONE) {
            wk->disp_theta_q4 = max_q4;
        } else if (wk->disp_dir == (uint8_t)MF_GUIDE_DIR_IN_FOCUS) {
            wk->disp_theta_q4 = min_q4;
        } else if (wk->disp_dir == (uint8_t)MF_GUIDE_DIR_NONE) {
            wk->disp_theta_q4 = max_q4;
        } else {
            wk->disp_theta_q4 = tgt_q4;
        }
        wk->disp_dir     = tdir;
        wk->disp_ease_ms = now_ms;
    } else if ((tdir == (uint8_t)MF_GUIDE_DIR_NEAR || tdir == (uint8_t)MF_GUIDE_DIR_FAR) &&
               mf_elapsed_ms(now_ms, wk->disp_ease_ms) >= MF_HUD_THROTTLE_MS) {
        int32_t diff = (int32_t)tgt_q4 - (int32_t)wk->disp_theta_q4;
        int32_t adiff = (diff < 0) ? -diff : diff;
        if (adiff <= 4) {
            wk->disp_theta_q4 = tgt_q4;
        } else {
            int32_t step = (diff * 45 + (diff > 0 ? 50 : -50)) / 100;
            if (step == 0) step = (diff > 0) ? 1 : -1;
            int32_t next = (int32_t)wk->disp_theta_q4 + step;
            if (next < (int32_t)min_q4) next = (int32_t)min_q4;
            if (next > (int32_t)max_q4) next = (int32_t)max_q4;
            wk->disp_theta_q4 = (uint16_t)next;
        }
        wk->disp_ease_ms = now_ms;
    }

    return (tdir == (uint8_t)MF_GUIDE_DIR_NEAR || tdir == (uint8_t)MF_GUIDE_DIR_FAR)
           ? wk->disp_theta_q4 : 0u;
}

void mf_confirm_shutdown(void)
{
    mf_confirm_set_shutdown(1u);
}

void mf_confirm_resume(void)
{
    mf_confirm_set_shutdown(0u);
}

uint32_t z8_mf_confirm_overlay_built(void)
{
    return UINT32_C(0x5A4D4631);
}

uint32_t z8_mf_confirm_overlay_poll(uint32_t vw, uint32_t vh, uint32_t *out_sharp_status)
{
    if (out_sharp_status) *out_sharp_status = 0u;
    if (vw == 0u || vh == 0u || vw > 4096u || vh > 4096u) {
        mf_reset_worker_cache();
        return 0u;
    }

    if (!mf_rt_system_ready() || mf_confirm_is_shutdown()) {
        mf_reset_worker_cache();
        return 0u;
    }

    uint8_t master_on = mf_confirm_get_cfg(MF_CFG_MASTER);
    uint8_t guide_on  = mf_confirm_get_cfg(MF_CFG_GUIDE);
    uint8_t sharp_on  = mf_confirm_get_cfg(MF_CFG_SHARP);

    if (!master_on && !guide_on && !sharp_on) {
        mf_reset_worker_cache();
        return 0u;
    }

#ifndef V71R7_HOST_TEST
    uint32_t mf_mode = *(const volatile uint32_t *)(uintptr_t)Z8_DRAM_MF_MODE_VA;
#else
    uint32_t mf_mode = mf_runtime_host_env.mf_mode;
#endif
    uint32_t now_ms = mf_rt_now_ms();

    uint32_t af_ma = mf_read_af_manual_override();

    /* Focus Guide and Sharpness Indicator run in MF mode (mf_mode == 0) AND during
     * AF-S/AF-C temporary manual focus ring override (a14, 0x0A03B992B0 != 0).
     * In pure AF (mf_mode != 0 && af_ma == 0), stay hidden and reset Trap Focus state. */
    if (mf_mode != 0u && af_ma == 0u) {
        mf_confirm_update_trap_state(&mf_confirm_gate_state, 0u, Z8_MF_RAW_NONE, now_ms);
        mf_reset_worker_cache();
        return 0u;
    }

    mf_worker_state_t *wk = &mf_wk;

    /* Step 1: Full-rate (5 ms poll) synchronous PDAF ingestion BEFORE any HUD present
     * throttle so zero 60/120 Hz PDAF cycles are ever dropped by the 30 Hz display cadence. */
    mf_ingest_pdaf_tick(wk, mf_mode, now_ms);

    if (!guide_on && !sharp_on) {
        wk->last_guide_tok = 0u;
        wk->last_sharp_tok = 0u;
        return 0u;
    }

    /* Step 2: Decoupled display cadence — 16 ms coalesce for Plane-3 focus-box moves
     * or direction state changes (instant green lock), steady 30 Hz (33 ms) for angle
     * easing, and 64 ms cadence for Layer 0 sharpness sampling (avoids GUI mutex contention). */
    uint8_t cam_pose = mf_read_cam_pose();
    uint32_t p3_seq0 = __atomic_load_n(&mf_plane3_slots[0].seq, __ATOMIC_ACQUIRE);
    uint32_t p3_seq1 = __atomic_load_n(&mf_plane3_slots[1].seq, __ATOMIC_ACQUIRE);
    int p3_moved = (((p3_seq0 & 1u) == 0u && p3_seq0 != wk->last_p3_seq[0]) ||
                    ((p3_seq1 & 1u) == 0u && p3_seq1 != wk->last_p3_seq[1])) ? 1 : 0;
    uint8_t tdir = wk->target_snap.valid ? (uint8_t)wk->target_snap.dir : (uint8_t)MF_GUIDE_DIR_NONE;
    int dir_changed = (wk->disp_init && (tdir != wk->disp_dir || guide_on != wk->disp_style)) ? 1 : 0;
    uint32_t cur_af_area = mf_read_af_area();
    int pose_changed = (wk->has_poll && (cam_pose != wk->last_cam_pose ||
                                         cur_af_area != wk->last_af_area)) ? 1 : 0;

    if (wk->has_poll && wk->last_vw == (uint16_t)vw && wk->last_vh == (uint16_t)vh && !pose_changed) {
        uint32_t dt_poll = mf_elapsed_ms(now_ms, wk->last_poll_ms);
        uint32_t dt_move = mf_elapsed_ms(now_ms, wk->last_move_ms);
        if (p3_moved || dir_changed) {
            if (dt_move < MF_HUD_MOVE_COALESCE_MS) {
                if (out_sharp_status) *out_sharp_status = wk->last_sharp_tok;
                return wk->last_guide_tok;
            }
        } else if (dt_poll < MF_HUD_THROTTLE_MS) {
            if (out_sharp_status) *out_sharp_status = wk->last_sharp_tok;
            return wk->last_guide_tok;
        }
    }
    if ((p3_seq0 & 1u) == 0u) wk->last_p3_seq[0] = p3_seq0;
    if ((p3_seq1 & 1u) == 0u) wk->last_p3_seq[1] = p3_seq1;
    wk->last_move_ms = now_ms;
    if ((!p3_moved && !dir_changed) || !wk->has_poll ||
        mf_elapsed_ms(now_ms, wk->last_poll_ms) >= MF_HUD_THROTTLE_MS) {
        wk->last_poll_ms = now_ms;
    }
    wk->last_vw       = (uint16_t)vw;
    wk->last_vh       = (uint16_t)vh;
    wk->last_cam_pose = cam_pose;
    wk->last_af_area  = cur_af_area;
    wk->has_poll      = 1u;

    uint16_t bx = 0u, by = 0u, bw = 0u, bh = 0u;
    mf_resolve_focus_box((uint16_t)vw, (uint16_t)vh, cam_pose, &bx, &by, &bw, &bh);

    /* Layer 0 sharpness sampling exclusively feeds the Sharpness Indicator bar (64 ms cadence). */
    if (sharp_on &&
        (!wk->has_sharp_sample || mf_elapsed_ms(now_ms, wk->last_sharp_ms) >= MF_METER_CADENCE_MS)) {
        if (mf_sample_l0_y_plane((uint16_t)vw, (uint16_t)vh, now_ms)) {
            wk->last_sharp_ms = now_ms;
            wk->has_sharp_sample = 1u;
        }
    }

    mf_guide_snapshot_t snap = wk->target_snap;
    snap.theta_q4 = mf_step_display_easing(wk, guide_on, tdir, now_ms);

    uint8_t eff_ring_dir = mf_resolve_effective_ring_dir(wk, wk->last_lens_type, wk->last_lens_per_mm, now_ms);

    mf_hud_input_t in;
    in.screen_w     = (uint16_t)vw;
    in.screen_h     = (uint16_t)vh;
    in.is_evf       = (vw >= 1200u || vh >= 1200u) ? 1u : 0u;
    in.portrait_rot = cam_pose;
    in.box_x        = bx;
    in.box_y        = by;
    in.box_w        = bw;
    in.box_h        = bh;
    in.guide_on     = guide_on;
    in.sharp_on     = sharp_on;
    in.ring_dir      = eff_ring_dir;
#ifdef V71R7_HOST_TEST
    in.face_badge_on = mf_runtime_host_env.face_badge_on ? 1u : 0u;
#else
    in.face_badge_on = z8_lv_face_badge_active() ? 1u : 0u;
#endif

    wk->cached_in = in;
    wk->cached_snap = snap;

    /* Always visible in MF mode whenever guide_on is 1 (Canon) or 2 (Turn Hint). */
    uint32_t guide_tok = 0u;
    if (guide_on == MF_GUIDE_STYLE_CANON || guide_on == MF_GUIDE_STYLE_TURN_HINT) {
        mf_hud_input_t gin = in;
        gin.sharp_on = 0u;
        gin.face_badge_on = 0u;
        guide_tok = mf_hud_dirty_hash(&gin, &snap, NULL) | 1u;
    }

    uint32_t sharp_tok = 0u;
    if (sharp_on && wk->meter.valid) {
        mf_hud_input_t sin = in;
        sin.sharp_on = 1u;
        sin.guide_on = 0u;
        sin.ring_dir = 0u;
        sin.box_x = 0u; sin.box_y = 0u; sin.box_w = 0u; sin.box_h = 0u;
        sharp_tok = mf_hud_dirty_hash(&sin, NULL, &wk->meter) | 1u;
    }

    wk->last_guide_tok = guide_tok;
    wk->last_sharp_tok = sharp_tok;
    if (out_sharp_status) *out_sharp_status = sharp_tok;
    return guide_tok;
}

int z8_mf_confirm_overlay_compose_guide(uint32_t vw, uint32_t vh, uint8_t *buf, uint32_t cap,
                                        uint16_t out_rect[4], uint32_t *out_bytes)
{
    if (!mf_wk.last_guide_tok || vw != mf_wk.cached_in.screen_w || vh != mf_wk.cached_in.screen_h) {
        return 0;
    }
    return mf_hud_compose_guide_sprite(&mf_wk.cached_in, &mf_wk.cached_snap, buf, cap, out_rect, out_bytes);
}

int z8_mf_confirm_overlay_compose_sharp(uint32_t vw, uint32_t vh, uint8_t *buf, uint32_t cap,
                                        uint16_t out_rect[4], uint32_t *out_bytes)
{
    if (!mf_wk.last_sharp_tok || vw != mf_wk.cached_in.screen_w || vh != mf_wk.cached_in.screen_h) {
        return 0;
    }
    return mf_hud_compose_sharp_sprite(&mf_wk.cached_in, &mf_wk.meter, buf, cap, out_rect, out_bytes);
}
