/* SPDX-License-Identifier: GPL-3.0-only
 * Shared EL1 DRAM state ABI for Nikon Z8 C3.11 Video Dual-Card Recording
 * (modules/video-dual-card/).
 *
 * Lives strictly inside boot-cleared DRAM tail 0xA1171D400..0xA1171D5FF (512 B),
 * strictly disjoint from Z8C2VideoState (0xA1171D340..0xA1171D37F) and
 * Z8CvThreshState (0xA1171D800..0xA1171DBFF).
 */
#ifndef Z8_VIDEO_DUAL_H
#define Z8_VIDEO_DUAL_H

#include <stddef.h>
#include <stdint.h>

#include "z8_nf_shared.h"

#define Z8_VIDEO_DUAL_STATE_VA    UINT64_C(0xA1171D400)
#define Z8_VDC_STATE_MAX_BYTES    512u
#define Z8_VDC_MAGIC              UINT32_C(0x31434456) /* 'VDC1' */
#define Z8_VDC_VERSION            1u
/* Per-stream FAT32 4 GiB safe stop thresholds aligned with stock write buffers
 * (0x40d08fb4 + 0x40726a40: 48 MiB CFexpress buffer, 8 MiB SD/Proxy buffer):
 *   - Proxy MP4 (8 MiB buf, <= 25 Mbps):        4 GiB - 32 MiB
 *   - M1 H.264  (48 MiB buf, <= 140 Mbps):      4 GiB - 96 MiB
 *   - M1 H.265  (48 MiB buf, <= 400 Mbps):      4 GiB - 128 MiB
 *   - M1 ProRes 422 HQ (48 MiB buf, <= 2060M):  4 GiB - 256 MiB */
#define Z8_VDC_4GB_LIMIT_PROXY     UINT64_C(0xFE000000)
#define Z8_VDC_4GB_LIMIT_H264      UINT64_C(0xFA000000)
#define Z8_VDC_4GB_LIMIT_H265      UINT64_C(0xF8000000)
#define Z8_VDC_4GB_LIMIT_PRORES422 UINT64_C(0xF0000000)
#define Z8_VDC_4GB_SAFE_LIMIT      Z8_VDC_4GB_LIMIT_PROXY
#define Z8_VDC_PROXY_CHUNK_BYTES  UINT32_C(262144)     /* 256 KiB */
#define Z8_VDC_CARD_ABSENT        1u
#define Z8_VDC_CARD_READY         5u

_Static_assert(Z8_VIDEO_DUAL_STATE_VA == Z8_NF_VIDEO_DUAL_STATE_VA,
               "Z8_VIDEO_DUAL_STATE_VA must match z8_nf_shared.h");

enum Z8VdcRawProxyMode {
    Z8_VDC_PROXY_PRIMARY   = 0,
    Z8_VDC_PROXY_SECONDARY = 1,
    Z8_VDC_PROXY_BOTH      = 2,
    Z8_VDC_PROXY_OFF       = 3
};

enum Z8VdcStdMode {
    Z8_VDC_STD_PRIMARY = 0,
    Z8_VDC_STD_BOTH    = 1
};

enum Z8VdcSessionMode {
    Z8_VDC_M0_PASSTHROUGH    = 0,
    Z8_VDC_M1_STD_BOTH       = 1,
    Z8_VDC_M2_PROXY_SUB_ONLY = 2,
    Z8_VDC_M3_PROXY_BOTH     = 3,
    Z8_VDC_M4_PROXY_OFF      = 4
};

/* Matches stock 0x40728afc CardInfo per-slot layout at +0x08 and +0x28 */
typedef struct {
    uint32_t state;        /* 1 = absent, 5 = ready; other = unusable */
    uint32_t pad0;
    uint64_t free_bytes;
    uint32_t cluster_info;
    uint32_t is_exfat;     /* 0 = FAT32 / <=32 GB, non-zero = exFAT */
    uint32_t max_flag;     /* remaining DCF file capacity (0x40728bd4 / 0x40729ec0) */
    uint32_t pad1;
} Z8VdcCardSlotInfo;

_Static_assert(sizeof(Z8VdcCardSlotInfo) == 32u,
               "Z8VdcCardSlotInfo must be 32 B");

/* Matches stock 0x40728afc 80-byte CardInfo structure */
typedef struct {
    uint8_t           valid;
    uint8_t           pad0[7];
    Z8VdcCardSlotInfo slot[2];
    uint32_t          active_primary_slot; /* +0x48: 0 = CFx (slot 1), 1 = SD (slot 2) */
    uint8_t           both_non_zero;
    uint8_t           pad1[3];
} Z8VdcCardInfo;

_Static_assert(sizeof(Z8VdcCardInfo) == 80u,
               "Z8VdcCardInfo must be 80 B");
_Static_assert(offsetof(Z8VdcCardInfo, slot) == 0x08u,
               "Z8VdcCardInfo.slot must be at +0x08");
_Static_assert(offsetof(Z8VdcCardInfo, active_primary_slot) == 0x48u,
               "Z8VdcCardInfo.active_primary_slot must be at +0x48");

/* Per-recording session snapshot (cleared on every fresh prepare/finalize) */
typedef struct {
    uint32_t  active;             /* 1 while a dual-card/override session is active */
    uint32_t  mode;               /* enum Z8VdcSessionMode (M0..M4) */
    uint32_t  movie_file_type;    /* stock MovieFileType (1..6) */
    uint32_t  primary_slot;       /* 0 or 1 */
    uint32_t  secondary_slot;     /* 1 or 0 */
    uint32_t  need_4gb_stop;      /* 1 if either card is FAT32 (is_exfat == 0) */
    uint32_t  suppress_split;     /* 1 if stock 8-segment split is suppressed */
    uint32_t  stop_4gb_triggered; /* 1 once normal stop event has been posted */
    uint32_t  sec_dcf_id;         /* secondary card DCF ID */
    uint32_t  sec_dcf_type;       /* DCF file type registered on secondary */
    uint32_t  sec_open;           /* 1 if secondary DCF handle is currently open */
    uint32_t  sec_closed;         /* 1 if secondary DCF handle has been closed */
    uint32_t  primary_failed;     /* 1 if primary I/O failed during session */
    uint32_t  secondary_failed;   /* 1 if secondary I/O failed during session */
    uint32_t  target_fd;          /* stock fd (e.g. 100 or 101) handled by VDC */
    uint32_t  virtual_null_fd;    /* 1 if target_fd is virtual null sink (M4) */
    uintptr_t sec_dcf_handle;     /* secondary DCF handle from 0x4085a8e0 */
    uint64_t  sec_cur_pos;        /* current tracked write/seek position */
    uint64_t  sec_max_pos;        /* maximum tracked file offset */
    uint64_t  sec_bytes_written;  /* cumulative bytes written to secondary */
    uint32_t  open_seq;           /* open sequence counter within active session */
    uint32_t  rescue;             /* 1 while finalizing healthy card after single-card error */
    uint32_t  fat32_stream_flags; /* per-stream FAT32 tracking flags */
    uint32_t  pad_session;        /* 8-byte alignment pad */
    uint64_t  sec_4gb_limit;      /* active FAT32 4 GiB stop threshold for target stream */
} Z8VdcSessionState;

/* Shared DRAM block at Z8_VIDEO_DUAL_STATE_VA (0xA1171D400, 512 B budget) */
typedef struct {
    /* Header and persisted config mirror (preserved across sessions) */
    uint32_t          magic;          /* +0x00: Z8_VDC_MAGIC ('VDC1') */
    uint32_t          version;        /* +0x04: Z8_VDC_VERSION (1) */
    uint32_t          raw_proxy_mode; /* +0x08: enum Z8VdcRawProxyMode (default 0) */
    uint32_t          std_video_mode; /* +0x0C: enum Z8VdcStdMode (default 0) */

    /* Active recording session state (zeroed on prepare/finalize) */
    Z8VdcSessionState session;

    /* Lightweight diagnostic counters (preserved across sessions) */
    uint32_t          diag_sessions_ok;
    uint32_t          diag_secondary_errors;
    uint32_t          diag_4gb_stops;
    uint32_t          diag_last_error;
    uint32_t          diag_blocked_starts;
    uint32_t          diag_fallback_absent;
    uint32_t          diag_reserved[2];
} Z8VideoDualState;

_Static_assert(sizeof(Z8VideoDualState) <= Z8_VDC_STATE_MAX_BYTES,
               "Z8VideoDualState must fit within 512 B DRAM slot");

#ifdef V71R7_HOST_TEST
extern Z8VideoDualState z8_vdc_host_state;
static inline Z8VideoDualState *z8_vdc_state(void) {
    return &z8_vdc_host_state;
}
#else
static inline Z8VideoDualState *z8_vdc_state(void) {
    return (Z8VideoDualState *)(uintptr_t)Z8_VIDEO_DUAL_STATE_VA;
}
#endif

#endif /* Z8_VIDEO_DUAL_H */
