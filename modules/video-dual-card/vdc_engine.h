/* SPDX-License-Identifier: GPL-3.0-only
 * Dual-Card DCF Lifecycle and MovieFileOps Mirror Engine for Nikon Z8 C3.11.
 *
 * Portable scalar C11 engine driven by an injectable Z8VdcOps HAL table:
 *   - Host ASan+UBSan unit tests inject deterministic mock HAL functions.
 *   - Bare-metal AArch64 EL1 hooks (Task 5) bind directly to C3.11 ROM APIs.
 */
#ifndef VDC_ENGINE_H
#define VDC_ENGINE_H

#include <stdint.h>

#include "z8_video_dual.h"
#include "vdc_policy.h"

/* Stock Nikon Z8 C3.11 DCF I/O success status (0x04320080) */
#define Z8_VDC_DCF_OK           UINT32_C(0x04320080)

/* Stock Nikon Z8 C3.11 RAW + Proxy fd conventions (0x4072840c) */
#define Z8_VDC_FD_RAW_MAIN      100
#define Z8_VDC_FD_RAW_PROXY     101
#define Z8_VDC_FD_UNSET         UINT32_C(0xFFFFFFFF)

/* Diagnostic error codes stored in Z8VideoDualState.diag_last_error */
#define Z8_VDC_ERR_BLOCKED      UINT32_C(0xE001)
#define Z8_VDC_ERR_ALLOC        UINT32_C(0xE002)
#define Z8_VDC_ERR_PRI_OPEN     UINT32_C(0xE003)
#define Z8_VDC_ERR_PRI_WRITE    UINT32_C(0xE004)
#define Z8_VDC_ERR_PARTIAL_WR   UINT32_C(0xE005)
#define Z8_VDC_ERR_SEC_STATE    UINT32_C(0xE006)
#define Z8_VDC_ERR_SEC_SPACE    UINT32_C(0xE007)

/*
 * Hardware / Stock-Firmware Abstraction Table.
 *
 * Return conventions:
 *   - stock_prepare: non-zero (1) on success, 0 on failure.
 *   - stock_open: fd >= 0 on success, < 0 (-1) on error.
 *   - stock_close/read/write/seek/flush: 0 on success, < 0 (-1) on error.
 *   - dcf_dual_allocate: 0 on success, non-zero on error.
 *   - dcf_open/close/read/write/flush: (int)Z8_VDC_DCF_OK on success, other on error.
 *   - dcf_seek: 0 on success, non-zero on error (normalized by HAL).
 *   - dcf_commit / playback_db_register: 0 on success, non-zero on error.
 */
typedef struct Z8VdcOps {
    int (*stock_prepare)(void *prep_arg);
    void (*stock_finalize)(void);
    int (*stock_open)(const char *path, uint32_t mode);
    int (*stock_close)(int fd);
    int (*stock_read)(int fd, void *buf, uint32_t len, uint32_t *out_n);
    int (*stock_write)(int fd, const void *buf, uint32_t len, uint32_t *out_n);
    int (*stock_seek)(int fd, int64_t off, uint32_t whence);
    int (*stock_flush)(int fd);
    uint32_t (*read_rec_mode)(void);
    int (*dcf_dual_allocate)(uint32_t primary_slot,
                             uint32_t secondary_slot,
                             uint32_t mode,
                             uint32_t movie_file_type,
                             void *prep_arg,
                             uint32_t *out_secondary_id,
                             void **out_secondary_handle);
    int (*dcf_open)(void **handle_slot, uint32_t flags);
    int (*dcf_close)(void *handle);
    int (*dcf_read)(void *handle, void *buf, uint32_t len, uint32_t *out_n);
    int (*dcf_write)(void *handle, const void *buf, uint32_t len, uint32_t *out_n);
    int (*dcf_seek)(void *handle, int64_t off, uint32_t whence, int64_t *out_pos);
    int (*dcf_flush)(void *handle);
    uint64_t (*dcf_check_size)(void *handle);
    int (*dcf_commit)(uint64_t size_res);
    void (*dcf_delete_cancel)(uint32_t dcf_id);
    void (*dcf_release_handle)(void *handle);
    int (*playback_db_register)(uint32_t dcf_id, const void *date_time_6b);
    void (*trigger_normal_stop)(void);
    /* Optional short-critical-section mutex for cross-stream Z8VideoDualState
     * mutations (never held across any stock_* / dcf_* / callback invocation). */
    void (*state_lock)(void);
    void (*state_unlock)(void);
    /* Stock 0x40729f18 remaining recordable seconds calculator for secondary slot.
     * proxy_stream: 0 for M1 (movie_cfg+0x00), 1 for M2/M3 proxy (movie_cfg+0x34).
     * Returns remaining seconds (0 means insufficient free space -> block start). */
    uint32_t (*calc_remaining_sec)(void *prep_arg,
                                   uint32_t proxy_stream,
                                   uint64_t free_bytes,
                                   uint32_t cluster_size,
                                   uint32_t is_exfat);
} Z8VdcOps;

int z8_vdc_prepare_impl(Z8VideoDualState *st,
                        const Z8VdcOps *ops,
                        void *prep_arg,
                        uint32_t movie_file_type,
                        const Z8VdcCardInfo *card_info,
                        uint32_t *io_file_count);

void z8_vdc_finalize_impl(Z8VideoDualState *st,
                          const Z8VdcOps *ops,
                          const void *date_time_6b);

int z8_vdc_open_impl(Z8VideoDualState *st,
                     const Z8VdcOps *ops,
                     const char *path,
                     uint32_t mode);

int z8_vdc_close_impl(Z8VideoDualState *st,
                      const Z8VdcOps *ops,
                      int fd);

int z8_vdc_read_impl(Z8VideoDualState *st,
                     const Z8VdcOps *ops,
                     int fd,
                     void *buf,
                     uint32_t len,
                     uint32_t *out_n);

int z8_vdc_write_impl(Z8VideoDualState *st,
                      const Z8VdcOps *ops,
                      int fd,
                      const void *buf,
                      uint32_t len,
                      uint32_t *out_n);

int z8_vdc_seek_impl(Z8VideoDualState *st,
                     const Z8VdcOps *ops,
                     int fd,
                     int64_t off,
                     uint32_t whence);

int z8_vdc_flush_impl(Z8VideoDualState *st,
                      const Z8VdcOps *ops,
                      int fd);

#endif /* VDC_ENGINE_H */
