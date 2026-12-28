/* SPDX-License-Identifier: GPL-3.0-only
 * Dual-Card DCF Lifecycle and MovieFileOps Mirror Engine for Nikon Z8 C3.11.
 *
 * Freestanding C11 scalar only:
 *   - Zero writable globals (.data/.bss).
 *   - Zero FP/NEON instructions (-mgeneral-regs-only safe).
 *   - Zero libc calls (explicit field resets).
 */
#include "vdc_engine.h"

#define VDC_DCF_TYPE_PROXY_MP4 UINT32_C(7)
#define VDC_4GB_FLAG_SEC       (1u << 0) /* Target/Secondary stream limited by FAT32 */

#ifndef V71R7_HOST_TEST
#define VDC_TEXT   __attribute__((section(".video_dual")))
#define VDC_RODATA __attribute__((section(".video_dual.rodata")))
#else
#define VDC_TEXT
#define VDC_RODATA
#endif

VDC_TEXT static int vdc_dcf_ok(int rc) {
    return ((uint32_t)rc == Z8_VDC_DCF_OK) ? 1 : 0;
}

/* Map stock MovieFileType (0..6) -> DCF file type (matches stock C3.11 0x440d16f0 table) */
VDC_TEXT static uint32_t vdc_map_dcf_type(uint32_t movie_file_type) {
    if (movie_file_type == 1u) {
        return 7u; /* H.264 MP4 */
    }
    if (movie_file_type == 6u) {
        return 6u; /* N-RAW NEV */
    }
    return 5u; /* H.265 / ProRes 422 HQ / ProRes RAW HQ / fallback MOV */
}

VDC_TEXT static void vdc_state_lock(const Z8VdcOps *ops) {
    if (ops && ops->state_lock) {
        ops->state_lock();
    }
}

VDC_TEXT static void vdc_state_unlock(const Z8VdcOps *ops) {
    if (ops && ops->state_unlock) {
        ops->state_unlock();
    }
}

VDC_TEXT static void vdc_mark_primary_failed(Z8VideoDualState *st,
                                             const Z8VdcOps *ops,
                                             int set_err,
                                             uint32_t err_code) {
    vdc_state_lock(ops);
    st->session.primary_failed = 1u;
    if (set_err) {
        st->diag_last_error = err_code;
    }
    vdc_state_unlock(ops);
}

VDC_TEXT static void vdc_mark_secondary_failed(Z8VideoDualState *st,
                                               const Z8VdcOps *ops,
                                               uint32_t err_code) {
    vdc_state_lock(ops);
    st->session.secondary_failed = 1u;
    st->diag_secondary_errors++;
    st->diag_last_error = err_code;
    vdc_state_unlock(ops);
}

VDC_TEXT static void vdc_reset_session(Z8VdcSessionState *s) {
    s->active             = 0u;
    s->mode               = (uint32_t)Z8_VDC_M0_PASSTHROUGH;
    s->movie_file_type    = 0u;
    s->primary_slot       = 0u;
    s->secondary_slot     = 0u;
    s->need_4gb_stop      = 0u;
    s->suppress_split     = 0u;
    s->stop_4gb_triggered = 0u;
    s->sec_dcf_id         = 0u;
    s->sec_dcf_type       = 0u;
    s->sec_open           = 0u;
    s->sec_closed         = 0u;
    s->primary_failed     = 0u;
    s->secondary_failed   = 0u;
    s->target_fd          = Z8_VDC_FD_UNSET;
    s->virtual_null_fd    = 0u;
    s->sec_dcf_handle     = 0u;
    s->sec_cur_pos        = 0u;
    s->sec_max_pos        = 0u;
    s->sec_bytes_written  = 0u;
    s->open_seq           = 0u;
    s->rescue             = 0u;
    s->fat32_stream_flags = 0u;
    s->pad_session        = 0u;
    s->sec_4gb_limit      = 0u;
}

VDC_TEXT static int vdc_is_passthrough(const Z8VideoDualState *st) {
    if (!st || !st->session.active ||
        st->session.mode == (uint32_t)Z8_VDC_M0_PASSTHROUGH) {
        return 1;
    }
    return 0;
}

VDC_TEXT static int vdc_is_target_fd(const Z8VideoDualState *st, int fd) {
    if (vdc_is_passthrough(st) || fd < 0) {
        return 0;
    }
    if (st->session.target_fd == Z8_VDC_FD_UNSET) {
        return 0;
    }
    return ((uint32_t)fd == st->session.target_fd) ? 1 : 0;
}

VDC_TEXT static uint64_t vdc_apply_seek_offset(uint64_t base, int64_t off) {
    if (off >= 0) {
        return base + (uint64_t)off;
    }
    uint64_t mag = (uint64_t)(-(off + 1)) + 1u;
    return (mag >= base) ? 0u : (base - mag);
}

VDC_TEXT static void vdc_maybe_trigger_4gb_stop(Z8VideoDualState *st, const Z8VdcOps *ops) {
    uint32_t sec_need = ((st->session.fat32_stream_flags & VDC_4GB_FLAG_SEC) != 0u) ? 1u : 0u;
    uint64_t limit = st->session.sec_4gb_limit;
    uint64_t max_pos = st->session.sec_max_pos;
    int should_trigger = 0;
    vdc_state_lock(ops);
    if (z8_vdc_should_trigger_4gb_stop(sec_need,
                                       st->session.stop_4gb_triggered,
                                       max_pos,
                                       limit)) {
        st->session.stop_4gb_triggered = 1u;
        st->diag_4gb_stops++;
        should_trigger = 1;
    }
    vdc_state_unlock(ops);
    if (should_trigger && ops->trigger_normal_stop) {
        ops->trigger_normal_stop();
    }
}

VDC_TEXT static int vdc_write_secondary(Z8VideoDualState *st,
                               const Z8VdcOps *ops,
                               const void *buf,
                               uint32_t len,
                               int use_chunking,
                               uint32_t *out_written) {
    if (st->session.secondary_failed != 0u ||
        st->session.sec_open == 0u ||
        st->session.sec_dcf_handle == 0u ||
        !ops->dcf_write) {
        vdc_mark_secondary_failed(st, ops, Z8_VDC_ERR_SEC_STATE);
        if (out_written) {
            *out_written = 0u;
        }
        return -1;
    }

    if (len == 0u) {
        if (out_written) {
            *out_written = 0u;
        }
        return 0;
    }

    const uint8_t *src = (const uint8_t *)buf;
    uint32_t remaining = len;
    uint32_t total = 0u;

    while (remaining > 0u) {
        uint32_t slice = use_chunking ? z8_vdc_proxy_chunk_len(remaining) : remaining;
        uint32_t chunk_written = 0u;
        int drc = ops->dcf_write((void *)st->session.sec_dcf_handle,
                                 src + total,
                                 slice,
                                 &chunk_written);
        if (!vdc_dcf_ok(drc) || chunk_written < slice) {
            uint32_t actual = (chunk_written <= slice) ? chunk_written : slice;
            if (actual > 0u) {
                total += actual;
                st->session.sec_cur_pos += (uint64_t)actual;
                st->session.sec_bytes_written += (uint64_t)actual;
                if (st->session.sec_cur_pos > st->session.sec_max_pos) {
                    st->session.sec_max_pos = st->session.sec_cur_pos;
                }
            }
            vdc_mark_secondary_failed(st, ops,
                                      !vdc_dcf_ok(drc) ? (uint32_t)drc : Z8_VDC_ERR_PARTIAL_WR);
            if (out_written) {
                *out_written = total;
            }
            return -1;
        }

        total += slice;
        remaining -= slice;
        st->session.sec_cur_pos += (uint64_t)slice;
        st->session.sec_bytes_written += (uint64_t)slice;
        if (st->session.sec_cur_pos > st->session.sec_max_pos) {
            st->session.sec_max_pos = st->session.sec_cur_pos;
        }
    }

    if (out_written) {
        *out_written = total;
    }
    return 0;
}

VDC_TEXT static int vdc_seek_secondary(Z8VideoDualState *st,
                              const Z8VdcOps *ops,
                              int64_t off,
                              uint32_t whence) {
    if (st->session.secondary_failed != 0u ||
        st->session.sec_open == 0u ||
        st->session.sec_dcf_handle == 0u ||
        !ops->dcf_seek) {
        vdc_mark_secondary_failed(st, ops, Z8_VDC_ERR_SEC_STATE);
        return -1;
    }

    int64_t new_pos = -1;
    int drc = ops->dcf_seek((void *)st->session.sec_dcf_handle, off, whence, &new_pos);
    if (drc != 0) {
        vdc_mark_secondary_failed(st, ops, (uint32_t)drc);
        return -1;
    }

    if (new_pos >= 0) {
        st->session.sec_cur_pos = (uint64_t)new_pos;
    } else if (whence == 0u) {
        st->session.sec_cur_pos = (off >= 0) ? (uint64_t)off : 0u;
    } else if (whence == 1u) {
        st->session.sec_cur_pos = vdc_apply_seek_offset(st->session.sec_cur_pos, off);
    } else if (whence == 2u) {
        st->session.sec_cur_pos = vdc_apply_seek_offset(st->session.sec_max_pos, off);
    }

    return 0;
}

VDC_TEXT int z8_vdc_prepare_impl(Z8VideoDualState *st,
                        const Z8VdcOps *ops,
                        void *prep_arg,
                        uint32_t movie_file_type,
                        const Z8VdcCardInfo *card_info,
                        uint32_t *io_file_count) {
    if (!ops) {
        return 0;
    }
    if (!st) {
        return ops->stock_prepare ? ops->stock_prepare(prep_arg) : 0;
    }

    /* Ensure header magic/version while preserving config mirror & diag counters */
    if (st->magic != Z8_VDC_MAGIC) {
        st->magic   = Z8_VDC_MAGIC;
        st->version = Z8_VDC_VERSION;
        if (st->raw_proxy_mode > (uint32_t)Z8_VDC_PROXY_OFF) {
            st->raw_proxy_mode = (uint32_t)Z8_VDC_PROXY_PRIMARY;
        }
        if (st->std_video_mode > (uint32_t)Z8_VDC_STD_BOTH) {
            st->std_video_mode = (uint32_t)Z8_VDC_STD_PRIMARY;
        }
    } else if (st->version == 0u) {
        st->version = Z8_VDC_VERSION;
    }

    /* Always clear all per-session state before evaluating a new clip */
    vdc_reset_session(&st->session);

    uint32_t rec_mode = ops->read_rec_mode ? ops->read_rec_mode() : 0u;
    Z8VdcDecision dec;
    z8_vdc_decide_session(rec_mode,
                          movie_file_type,
                          card_info,
                          st->raw_proxy_mode,
                          st->std_video_mode,
                          &dec);

    /* Track silent fallback when secondary card was requested but physically absent */
    if (rec_mode == 0u && card_info != NULL &&
        dec.mode == (uint32_t)Z8_VDC_M0_PASSTHROUGH && dec.block_start == 0u) {
        int wanted_sec = 0;
        if (z8_vdc_is_raw_filetype(movie_file_type) &&
            (st->raw_proxy_mode == (uint32_t)Z8_VDC_PROXY_SECONDARY ||
             st->raw_proxy_mode == (uint32_t)Z8_VDC_PROXY_BOTH)) {
            wanted_sec = 1;
        } else if (z8_vdc_is_std_filetype(movie_file_type) &&
                   st->std_video_mode == (uint32_t)Z8_VDC_STD_BOTH) {
            wanted_sec = 1;
        }
        if (wanted_sec && card_info->slot[dec.secondary_slot].state == Z8_VDC_CARD_ABSENT) {
            st->diag_fallback_absent++;
        }
    }

    if (dec.block_start != 0u) {
        st->diag_blocked_starts++;
        st->diag_last_error = Z8_VDC_ERR_BLOCKED;
        return 0;
    }

    if (dec.mode == (uint32_t)Z8_VDC_M0_PASSTHROUGH) {
        st->session.movie_file_type = movie_file_type;
        st->session.primary_slot    = dec.primary_slot;
        st->session.secondary_slot  = dec.secondary_slot;
        return ops->stock_prepare ? ops->stock_prepare(prep_arg) : 0;
    }

    if (dec.mode == (uint32_t)Z8_VDC_M4_PROXY_OFF) {
        if (!ops->dcf_dual_allocate) {
            st->diag_blocked_starts++;
            st->diag_last_error = Z8_VDC_ERR_ALLOC;
            return 0;
        }
        uint32_t sec_id = 0u;
        void *sec_handle = NULL;
        int alloc_rc = ops->dcf_dual_allocate(dec.primary_slot,
                                              dec.secondary_slot,
                                              (uint32_t)Z8_VDC_M4_PROXY_OFF,
                                              movie_file_type,
                                              prep_arg,
                                              &sec_id,
                                              &sec_handle);
        if (alloc_rc != 0) {
            st->diag_blocked_starts++;
            st->diag_last_error = (uint32_t)alloc_rc;
            return 0;
        }
        st->session.active          = 1u;
        st->session.mode            = (uint32_t)Z8_VDC_M4_PROXY_OFF;
        st->session.movie_file_type = movie_file_type;
        st->session.primary_slot    = dec.primary_slot;
        st->session.secondary_slot  = dec.secondary_slot;
        st->session.target_fd       = (uint32_t)Z8_VDC_FD_RAW_PROXY;
        st->session.virtual_null_fd = 1u;
        return 1;
    }

    /* Stock CardInfo marks a mounted full card as state == 5 without checking
     * free_bytes or DCF file capacity (0x40728be8), and PrepareMovieFiles passes
     * est_size == 0 (0x4071f7b4). Mirror stock's own 0x40729cd4 / 0x40729f18
     * secondary-slot capacity check before allocating DCF entries. */
    uint32_t is_proxy_stream = (dec.mode == (uint32_t)Z8_VDC_M1_STD_BOTH) ? 0u : 1u;
    if (card_info != NULL) {
        const Z8VdcCardSlotInfo *sec_info = &card_info->slot[dec.secondary_slot];
        if (sec_info->free_bytes == 0u || sec_info->max_flag == 0u) {
            st->diag_blocked_starts++;
            st->diag_last_error = Z8_VDC_ERR_SEC_SPACE;
            return 0;
        }
        if (ops->calc_remaining_sec != NULL) {
            uint32_t rem_sec = ops->calc_remaining_sec(prep_arg,
                                                       is_proxy_stream,
                                                       sec_info->free_bytes,
                                                       sec_info->cluster_info,
                                                       sec_info->is_exfat);
            if (rem_sec == 0u) {
                st->diag_blocked_starts++;
                st->diag_last_error = Z8_VDC_ERR_SEC_SPACE;
                return 0;
            }
        }
    }

    if (!ops->dcf_dual_allocate) {
        st->diag_blocked_starts++;
        st->diag_last_error = Z8_VDC_ERR_ALLOC;
        return 0;
    }

    uint32_t sec_id = 0u;
    void *sec_handle = NULL;
    int alloc_rc = ops->dcf_dual_allocate(dec.primary_slot,
                                          dec.secondary_slot,
                                          dec.mode,
                                          movie_file_type,
                                          prep_arg,
                                          &sec_id,
                                          &sec_handle);
    if (alloc_rc != 0 || sec_handle == NULL) {
        st->diag_blocked_starts++;
        st->diag_last_error = (alloc_rc != 0) ? (uint32_t)alloc_rc : Z8_VDC_ERR_ALLOC;
        return 0;
    }

    /* Only M1 clamps caller segment count to 1 (zero LinkageFiles);
     * M2 / M3 preserve stock's 2-entry RAW + Proxy file_count. */
    if (dec.mode == (uint32_t)Z8_VDC_M1_STD_BOTH && io_file_count != NULL) {
        *io_file_count = 1u;
    }

    uint32_t stream_4gb_flags = (dec.need_4gb_stop != 0u) ? VDC_4GB_FLAG_SEC : 0u;
    uint64_t sec_4gb_limit = z8_vdc_4gb_limit(movie_file_type, is_proxy_stream);

    st->session.active             = 1u;
    st->session.mode               = dec.mode;
    st->session.movie_file_type    = movie_file_type;
    st->session.primary_slot       = dec.primary_slot;
    st->session.secondary_slot     = dec.secondary_slot;
    st->session.need_4gb_stop      = dec.need_4gb_stop;
    st->session.suppress_split     = dec.suppress_split;
    st->session.sec_dcf_id         = sec_id;
    st->session.sec_dcf_type       = (dec.mode == (uint32_t)Z8_VDC_M1_STD_BOTH)
                                         ? vdc_map_dcf_type(movie_file_type)
                                         : VDC_DCF_TYPE_PROXY_MP4;
    st->session.sec_dcf_handle     = (uintptr_t)sec_handle;
    st->session.fat32_stream_flags = stream_4gb_flags;
    st->session.sec_4gb_limit      = sec_4gb_limit;
    if (dec.mode == (uint32_t)Z8_VDC_M2_PROXY_SUB_ONLY ||
        dec.mode == (uint32_t)Z8_VDC_M3_PROXY_BOTH) {
        st->session.target_fd = (uint32_t)Z8_VDC_FD_RAW_PROXY;
    } else {
        st->session.target_fd = Z8_VDC_FD_UNSET;
    }
    return 1;
}

VDC_TEXT void z8_vdc_finalize_impl(Z8VideoDualState *st,
                          const Z8VdcOps *ops,
                          const void *date_time_6b) {
    if (!ops) {
        return;
    }
    if (vdc_is_passthrough(st)) {
        if (ops->stock_finalize) {
            ops->stock_finalize();
        }
        if (st) {
            vdc_reset_session(&st->session);
        }
        return;
    }

    if (st->session.mode == (uint32_t)Z8_VDC_M4_PROXY_OFF) {
        if (st->session.primary_failed == 0u) {
            st->diag_sessions_ok++;
        }
        if (ops->stock_finalize) {
            ops->stock_finalize();
        }
        vdc_reset_session(&st->session);
        return;
    }

    /* M1 / M2 / M3: finalize secondary entry strictly before stock_finalize.
     * Claim sec_open/handle under state_lock, then release before any DCF/stock I/O. */
    void *close_h = NULL;
    vdc_state_lock(ops);
    if (st->session.sec_open != 0u && st->session.sec_dcf_handle != 0u) {
        close_h = (void *)st->session.sec_dcf_handle;
        st->session.sec_open = 0u;
        st->session.sec_closed = 1u;
    }
    vdc_state_unlock(ops);
    if (close_h != NULL && ops->dcf_close) {
        (void)ops->dcf_close(close_h);
    }

    if (st->session.sec_bytes_written == 0u) {
        /* Never opened, failed at open, or 0 bytes written -> cancel/delete entry
         * AND release caller's DCF handle ref (0x4085ac54 does not release it). */
        if (ops->dcf_delete_cancel) {
            ops->dcf_delete_cancel(st->session.sec_dcf_id);
        }
        if (st->session.sec_dcf_handle != 0u && ops->dcf_release_handle) {
            ops->dcf_release_handle((void *)st->session.sec_dcf_handle);
        }
    } else if (st->session.secondary_failed != 0u) {
        /* Damaged mid-recording -> release handle, skip commit & PlaybackDB */
        if (st->session.sec_dcf_handle != 0u && ops->dcf_release_handle) {
            ops->dcf_release_handle((void *)st->session.sec_dcf_handle);
        }
    } else {
        /* Healthy secondary -> check size, commit, cancel on failure, release handle */
        void *h = (void *)st->session.sec_dcf_handle;
        int commit_ok = 1;
        if (h != NULL) {
            uint64_t size_res = ops->dcf_check_size ? ops->dcf_check_size(h) : 0u;
            if (ops->dcf_check_size && size_res == 0u) {
                commit_ok = 0;
                vdc_mark_secondary_failed(st, ops, Z8_VDC_ERR_SEC_STATE);
            } else if (ops->dcf_commit) {
                int c_rc = ops->dcf_commit(size_res);
                if (c_rc != 0) {
                    commit_ok = 0;
                    vdc_mark_secondary_failed(st, ops, (uint32_t)c_rc);
                }
            }
            if (!commit_ok && ops->dcf_delete_cancel) {
                ops->dcf_delete_cancel(st->session.sec_dcf_id);
            }
            if (ops->dcf_release_handle) {
                ops->dcf_release_handle(h);
            }
        }
        if (commit_ok) {
            int pb_ok = 1;
            if (ops->playback_db_register) {
                int p_rc = ops->playback_db_register(st->session.sec_dcf_id, date_time_6b);
                if (p_rc != 0) {
                    pb_ok = 0;
                    vdc_state_lock(ops);
                    st->diag_secondary_errors++;
                    st->diag_last_error = (uint32_t)p_rc;
                    vdc_state_unlock(ops);
                }
            }
            if (pb_ok && st->session.primary_failed == 0u) {
                st->diag_sessions_ok++;
            }
        }
    }

    if (ops->stock_finalize) {
        ops->stock_finalize();
    }
    vdc_reset_session(&st->session);
}

/* Shared secondary DCF open + error rollback helper (caller has already
 * set sec_open = 1u under state_lock and released the lock). */
VDC_TEXT static int vdc_open_secondary(Z8VideoDualState *st,
                                       const Z8VdcOps *ops,
                                       void *h,
                                       uint32_t mode,
                                       int pri_fd,
                                       uint32_t target_fd_val,
                                       int inc_open_seq) {
    int drc = ops->dcf_open ? ops->dcf_open(&h, mode) : -1;
    vdc_state_lock(ops);
    st->session.sec_dcf_handle = (uintptr_t)h;
    if (!vdc_dcf_ok(drc)) {
        st->session.sec_open = 0u;
        st->session.secondary_failed = 1u;
        st->diag_secondary_errors++;
        st->diag_last_error = (uint32_t)drc;
        vdc_state_unlock(ops);
        if (pri_fd >= 0 && ops->stock_close) {
            (void)ops->stock_close(pri_fd);
        }
        return -1;
    }
    st->session.sec_closed  = 0u;
    st->session.sec_cur_pos = 0u;
    st->session.sec_max_pos = 0u;
    st->session.target_fd   = target_fd_val;
    if (inc_open_seq) {
        st->session.open_seq++;
    }
    vdc_state_unlock(ops);
    return 0;
}

VDC_TEXT int z8_vdc_open_impl(Z8VideoDualState *st,
                     const Z8VdcOps *ops,
                     const char *path,
                     uint32_t mode) {
    if (!ops) {
        return -1;
    }

    vdc_state_lock(ops);
    if (vdc_is_passthrough(st)) {
        vdc_state_unlock(ops);
        return ops->stock_open ? ops->stock_open(path, mode) : -1;
    }
    uint32_t smode = st->session.mode;
    uint32_t open_seq = st->session.open_seq;

    if (smode == (uint32_t)Z8_VDC_M1_STD_BOTH) {
        if (st->session.secondary_failed != 0u) {
            vdc_state_unlock(ops);
            return -1;
        }
        vdc_state_unlock(ops);

        int fd = ops->stock_open ? ops->stock_open(path, mode) : -1;
        if (fd < 0) {
            vdc_mark_primary_failed(st, ops, 1, Z8_VDC_ERR_PRI_OPEN);
            return -1;
        }

        int do_sec_open = 0;
        void *h = NULL;
        vdc_state_lock(ops);
        if (st->session.target_fd == Z8_VDC_FD_UNSET &&
            st->session.sec_open == 0u &&
            st->session.sec_closed == 0u &&
            st->session.secondary_failed == 0u) {
            st->session.sec_open = 1u;
            h = (void *)st->session.sec_dcf_handle;
            do_sec_open = 1;
        } else {
            st->session.open_seq++;
        }
        vdc_state_unlock(ops);

        if (do_sec_open &&
            vdc_open_secondary(st, ops, h, mode, fd, (uint32_t)fd, 1) != 0) {
            return -1;
        }
        return fd;
    }

    if (smode == (uint32_t)Z8_VDC_M2_PROXY_SUB_ONLY) {
        if (open_seq == 0u) {
            /* 1st open: reserve slot 0 atomically before releasing state_lock */
            st->session.open_seq = 1u;
            vdc_state_unlock(ops);
            int fd = ops->stock_open ? ops->stock_open(path, mode) : -1;
            if (fd < 0) {
                vdc_mark_primary_failed(st, ops, 1, Z8_VDC_ERR_PRI_OPEN);
                return -1;
            }
            return fd;
        }
        /* 2nd open: Entry 1 Proxy MP4 strictly on secondary DCF handle */
        if (st->session.secondary_failed != 0u ||
            st->session.sec_open != 0u ||
            st->session.sec_closed != 0u) {
            vdc_state_unlock(ops);
            return -1;
        }
        st->session.sec_open = 1u;
        st->session.open_seq = open_seq + 1u;
        void *h = (void *)st->session.sec_dcf_handle;
        vdc_state_unlock(ops);

        if (vdc_open_secondary(st, ops, h, mode, -1,
                               (uint32_t)Z8_VDC_FD_RAW_PROXY, 0) != 0) {
            return -1;
        }
        return Z8_VDC_FD_RAW_PROXY;
    }

    if (smode == (uint32_t)Z8_VDC_M3_PROXY_BOTH) {
        if (open_seq >= 1u && st->session.secondary_failed != 0u) {
            vdc_state_unlock(ops);
            return -1;
        }
        st->session.open_seq = open_seq + 1u;
        vdc_state_unlock(ops);

        int fd = ops->stock_open ? ops->stock_open(path, mode) : -1;
        if (fd < 0) {
            vdc_mark_primary_failed(st, ops, 1, Z8_VDC_ERR_PRI_OPEN);
            return -1;
        }
        if (fd == Z8_VDC_FD_RAW_PROXY || open_seq == 1u) {
            vdc_state_lock(ops);
            if (st->session.secondary_failed != 0u ||
                st->session.sec_open != 0u ||
                st->session.sec_closed != 0u) {
                vdc_state_unlock(ops);
                if (ops->stock_close) {
                    (void)ops->stock_close(fd);
                }
                return -1;
            }
            st->session.sec_open = 1u;
            void *h = (void *)st->session.sec_dcf_handle;
            vdc_state_unlock(ops);

            if (vdc_open_secondary(st, ops, h, mode, fd, (uint32_t)fd, 0) != 0) {
                return -1;
            }
        }
        return fd;
    }

    if (smode == (uint32_t)Z8_VDC_M4_PROXY_OFF) {
        if (open_seq == 0u) {
            /* 1st open: Entry 0 Main RAW on primary */
            st->session.open_seq = 1u;
            vdc_state_unlock(ops);
            int fd = ops->stock_open ? ops->stock_open(path, mode) : -1;
            if (fd < 0) {
                vdc_mark_primary_failed(st, ops, 1, Z8_VDC_ERR_PRI_OPEN);
                return -1;
            }
            return fd;
        }
        /* 2nd open: Entry 1 Proxy virtual null sink */
        st->session.target_fd       = (uint32_t)Z8_VDC_FD_RAW_PROXY;
        st->session.virtual_null_fd = 1u;
        st->session.open_seq        = open_seq + 1u;
        vdc_state_unlock(ops);
        return Z8_VDC_FD_RAW_PROXY;
    }

    vdc_state_unlock(ops);
    return ops->stock_open ? ops->stock_open(path, mode) : -1;
}

VDC_TEXT int z8_vdc_close_impl(Z8VideoDualState *st,
                      const Z8VdcOps *ops,
                      int fd) {
    if (!ops) {
        return -1;
    }
    if (!vdc_is_target_fd(st, fd)) {
        int rc = ops->stock_close ? ops->stock_close(fd) : -1;
        if (st && st->session.active && rc != 0) {
            vdc_mark_primary_failed(st, ops, 0, 0u);
        }
        return rc;
    }

    if (st->session.virtual_null_fd != 0u) {
        return 0;
    }

    if (st->session.mode == (uint32_t)Z8_VDC_M2_PROXY_SUB_ONLY) {
        int sec_err = (st->session.secondary_failed != 0u) ? 1 : 0;
        void *h = NULL;
        vdc_state_lock(ops);
        if (st->session.sec_open != 0u && st->session.sec_dcf_handle != 0u) {
            h = (void *)st->session.sec_dcf_handle;
            st->session.sec_open = 0u;
            st->session.sec_closed = 1u;
        }
        vdc_state_unlock(ops);
        if (h != NULL) {
            int drc = ops->dcf_close ? ops->dcf_close(h) : -1;
            if (!vdc_dcf_ok(drc)) {
                vdc_mark_secondary_failed(st, ops, (uint32_t)drc);
                sec_err = 1;
            }
        }
        return sec_err ? -1 : 0;
    }

    /* M1 / M3 mirrored close: always preserve healthy card flush & close */
    int pri_err = (st->session.primary_failed != 0u) ? 1 : 0;
    int sec_err = (st->session.secondary_failed != 0u) ? 1 : 0;

    if (st->session.primary_failed == 0u &&
        st->session.secondary_failed != 0u &&
        ops->stock_flush) {
        int f_rc = ops->stock_flush(fd);
        if (f_rc != 0) {
            vdc_mark_primary_failed(st, ops, 1, (uint32_t)f_rc);
            pri_err = 1;
        }
    }
    if (ops->stock_close) {
        int p_rc = ops->stock_close(fd);
        if (p_rc != 0) {
            vdc_mark_primary_failed(st, ops, 1, (uint32_t)p_rc);
            pri_err = 1;
        }
    } else {
        pri_err = 1;
    }

    void *sec_h = NULL;
    int do_sec_flush = 0;
    vdc_state_lock(ops);
    if (st->session.sec_open != 0u && st->session.sec_dcf_handle != 0u) {
        sec_h = (void *)st->session.sec_dcf_handle;
        do_sec_flush = (st->session.secondary_failed == 0u &&
                        st->session.primary_failed != 0u &&
                        ops->dcf_flush != NULL) ? 1 : 0;
        st->session.sec_open = 0u;
        st->session.sec_closed = 1u;
    }
    vdc_state_unlock(ops);

    if (sec_h != NULL) {
        if (do_sec_flush) {
            int sf_rc = ops->dcf_flush(sec_h);
            if (!vdc_dcf_ok(sf_rc)) {
                vdc_mark_secondary_failed(st, ops, (uint32_t)sf_rc);
                sec_err = 1;
            }
        }
        int drc = ops->dcf_close ? ops->dcf_close(sec_h) : -1;
        if (!vdc_dcf_ok(drc)) {
            vdc_mark_secondary_failed(st, ops, (uint32_t)drc);
            sec_err = 1;
        }
    }

    return (pri_err || sec_err) ? -1 : 0;
}

VDC_TEXT int z8_vdc_read_impl(Z8VideoDualState *st,
                     const Z8VdcOps *ops,
                     int fd,
                     void *buf,
                     uint32_t len,
                     uint32_t *out_n) {
    if (!ops) {
        if (out_n) {
            *out_n = 0u;
        }
        return -1;
    }
    if (!vdc_is_target_fd(st, fd)) {
        uint32_t n = 0u;
        int rc = ops->stock_read ? ops->stock_read(fd, buf, len, &n) : -1;
        if (out_n) {
            *out_n = n;
        }
        return rc;
    }

    if (st->session.virtual_null_fd != 0u) {
        if (out_n) {
            *out_n = 0u;
        }
        return 0;
    }

    if (st->session.mode == (uint32_t)Z8_VDC_M2_PROXY_SUB_ONLY) {
        if (st->session.sec_open == 0u ||
            st->session.sec_dcf_handle == 0u ||
            !ops->dcf_read) {
            if (out_n) {
                *out_n = 0u;
            }
            vdc_mark_secondary_failed(st, ops, Z8_VDC_ERR_SEC_STATE);
            return -1;
        }
        uint32_t n = 0u;
        int drc = ops->dcf_read((void *)st->session.sec_dcf_handle, buf, len, &n);
        if (out_n) {
            *out_n = n;
        }
        if (!vdc_dcf_ok(drc)) {
            vdc_mark_secondary_failed(st, ops, (uint32_t)drc);
            return -1;
        }
        st->session.sec_cur_pos += (uint64_t)n;
        return 0;
    }

    /* M1 / M3: read primary only to avoid double-read, then advance secondary
     * cursor via SEEK_CUR so primary and secondary offsets stay synchronized. */
    uint32_t n = 0u;
    int rc = ops->stock_read ? ops->stock_read(fd, buf, len, &n) : -1;
    if (out_n) {
        *out_n = n;
    }
    if (rc != 0) {
        vdc_mark_primary_failed(st, ops, 1, (uint32_t)rc);
        return -1;
    }
    if (n > 0u &&
        st->session.secondary_failed == 0u &&
        st->session.sec_open != 0u) {
        if (vdc_seek_secondary(st, ops, (int64_t)n, 1u) != 0) {
            return -1;
        }
    }
    return 0;
}

VDC_TEXT int z8_vdc_write_impl(Z8VideoDualState *st,
                      const Z8VdcOps *ops,
                      int fd,
                      const void *buf,
                      uint32_t len,
                      uint32_t *out_n) {
    if (!ops) {
        if (out_n) {
            *out_n = 0u;
        }
        return -1;
    }
    if (!vdc_is_target_fd(st, fd)) {
        uint32_t n = 0u;
        int rc = ops->stock_write ? ops->stock_write(fd, buf, len, &n) : -1;
        if (out_n) {
            *out_n = n;
        }
        if (st && st->session.active && (rc != 0 || n < len)) {
            vdc_mark_primary_failed(st, ops, 1,
                                    (rc != 0) ? (uint32_t)rc : Z8_VDC_ERR_PRI_WRITE);
            return -1;
        }
        return rc;
    }

    if (st->session.virtual_null_fd != 0u) {
        if (out_n) {
            *out_n = len;
        }
        return 0;
    }

    if (st->session.mode == (uint32_t)Z8_VDC_M2_PROXY_SUB_ONLY) {
        uint32_t sec_written = 0u;
        int s_rc = vdc_write_secondary(st, ops, buf, len, 1, &sec_written);
        if (out_n) {
            *out_n = sec_written;
        }
        if (s_rc != 0) {
            return -1;
        }
        vdc_maybe_trigger_4gb_stop(st, ops);
        return 0;
    }

    /* M1 / M3 mirrored write:
     *   - Before stock teardown seek(0), any failure immediately returns -1.
     *   - Once in rescue mode (entered strictly on seek(fd, 0, SEEK_SET) with
     *     exactly one card healthy), allow stock's mdat/ftyp/moov finalization
     *     writes to complete on the healthy card without 4 GiB re-triggering. */
    int use_chunking = (st->session.mode == (uint32_t)Z8_VDC_M3_PROXY_BOTH) ? 1 : 0;
    uint32_t pri_fail = st->session.primary_failed;
    uint32_t sec_fail = st->session.secondary_failed;
    if (pri_fail != 0u || sec_fail != 0u) {
        if ((pri_fail != 0u && sec_fail != 0u) || st->session.rescue == 0u) {
            if (out_n) {
                *out_n = 0u;
            }
            return -1;
        }
        if (pri_fail == 0u) {
            uint32_t pri_w = 0u;
            int p_rc = ops->stock_write ? ops->stock_write(fd, buf, len, &pri_w) : -1;
            if (out_n) {
                *out_n = pri_w;
            }
            if (p_rc != 0 || pri_w < len) {
                vdc_mark_primary_failed(st, ops, 1,
                                        (p_rc != 0) ? (uint32_t)p_rc : Z8_VDC_ERR_PRI_WRITE);
                return -1;
            }
            return 0;
        }
        uint32_t sec_w = 0u;
        int s_rc = vdc_write_secondary(st, ops, buf, len, use_chunking, &sec_w);
        if (out_n) {
            *out_n = sec_w;
        }
        return (s_rc == 0) ? 0 : -1;
    }

    uint32_t pri_written = 0u;
    int p_rc = ops->stock_write ? ops->stock_write(fd, buf, len, &pri_written) : -1;
    if (p_rc != 0 || pri_written < len) {
        vdc_mark_primary_failed(st, ops, 1,
                                (p_rc != 0) ? (uint32_t)p_rc : Z8_VDC_ERR_PRI_WRITE);
        if (out_n) {
            *out_n = pri_written;
        }
        return -1;
    }

    uint32_t sec_written = 0u;
    int s_rc = vdc_write_secondary(st, ops, buf, len, use_chunking, &sec_written);
    if (s_rc != 0) {
        if (out_n) {
            *out_n = pri_written;
        }
        return -1;
    }

    if (out_n) {
        *out_n = pri_written;
    }
    vdc_maybe_trigger_4gb_stop(st, ops);
    return 0;
}

VDC_TEXT int z8_vdc_seek_impl(Z8VideoDualState *st,
                     const Z8VdcOps *ops,
                     int fd,
                     int64_t off,
                     uint32_t whence) {
    if (!ops) {
        return -1;
    }
    if (!vdc_is_target_fd(st, fd)) {
        int rc = ops->stock_seek ? ops->stock_seek(fd, off, whence) : -1;
        if (st && st->session.active && rc != 0) {
            vdc_mark_primary_failed(st, ops, 0, 0u);
        }
        return rc;
    }

    if (st->session.virtual_null_fd != 0u) {
        return 0;
    }

    if (st->session.mode == (uint32_t)Z8_VDC_M2_PROXY_SUB_ONLY) {
        return vdc_seek_secondary(st, ops, off, whence);
    }

    /* M1 / M3 mirrored seek:
     * When exactly one card has failed, stock container teardown begins with
     * seek(fd, 0, SEEK_SET) at 0x40cf279c (mdat size) and 0x40cf3d80/e3c/f24
     * (ftyp/moov). Enter rescue mode on that exact boundary so the healthy
     * card receives a complete playable trailer while the failed card stays skipped. */
    uint32_t pri_fail = st->session.primary_failed;
    uint32_t sec_fail = st->session.secondary_failed;
    if (pri_fail != 0u || sec_fail != 0u) {
        if (pri_fail != 0u && sec_fail != 0u) {
            return -1;
        }
        if (st->session.rescue == 0u) {
            if (off != 0 || whence != 0u) {
                return -1;
            }
            vdc_state_lock(ops);
            st->session.rescue = 1u;
            vdc_state_unlock(ops);
        }
        if (pri_fail == 0u) {
            int p_rc = ops->stock_seek ? ops->stock_seek(fd, off, whence) : -1;
            if (p_rc != 0) {
                vdc_mark_primary_failed(st, ops, 1, (uint32_t)p_rc);
                return -1;
            }
            return 0;
        }
        return vdc_seek_secondary(st, ops, off, whence);
    }

    int p_rc = ops->stock_seek ? ops->stock_seek(fd, off, whence) : -1;
    if (p_rc != 0) {
        vdc_mark_primary_failed(st, ops, 1, (uint32_t)p_rc);
        return -1;
    }

    return vdc_seek_secondary(st, ops, off, whence);
}

VDC_TEXT int z8_vdc_flush_impl(Z8VideoDualState *st,
                      const Z8VdcOps *ops,
                      int fd) {
    if (!ops) {
        return -1;
    }
    if (!vdc_is_target_fd(st, fd)) {
        int rc = ops->stock_flush ? ops->stock_flush(fd) : -1;
        if (st && st->session.active && rc != 0) {
            vdc_mark_primary_failed(st, ops, 0, 0u);
        }
        return rc;
    }

    if (st->session.virtual_null_fd != 0u) {
        return 0;
    }

    if (st->session.mode == (uint32_t)Z8_VDC_M2_PROXY_SUB_ONLY) {
        if (st->session.secondary_failed != 0u ||
            st->session.sec_open == 0u ||
            st->session.sec_dcf_handle == 0u ||
            !ops->dcf_flush) {
            vdc_mark_secondary_failed(st, ops, Z8_VDC_ERR_SEC_STATE);
            return -1;
        }
        int drc = ops->dcf_flush((void *)st->session.sec_dcf_handle);
        if (!vdc_dcf_ok(drc)) {
            vdc_mark_secondary_failed(st, ops, (uint32_t)drc);
            return -1;
        }
        return 0;
    }

    /* M1 / M3 mirrored flush: still flush healthy card even if the other failed */
    int pri_err = (st->session.primary_failed != 0u) ? 1 : 0;
    int sec_err = (st->session.secondary_failed != 0u) ? 1 : 0;

    if (st->session.primary_failed == 0u) {
        int p_rc = ops->stock_flush ? ops->stock_flush(fd) : -1;
        if (p_rc != 0) {
            vdc_mark_primary_failed(st, ops, 1, (uint32_t)p_rc);
            pri_err = 1;
        }
    }

    if (st->session.secondary_failed == 0u &&
        st->session.sec_open != 0u &&
        st->session.sec_dcf_handle != 0u) {
        int drc = ops->dcf_flush ? ops->dcf_flush((void *)st->session.sec_dcf_handle) : -1;
        if (!vdc_dcf_ok(drc)) {
            vdc_mark_secondary_failed(st, ops, (uint32_t)drc);
            sec_err = 1;
        }
    }

    if (st->session.rescue != 0u) {
        return (pri_err && sec_err) ? -1 : 0;
    }
    return (pri_err || sec_err) ? -1 : 0;
}

#ifndef V71R7_HOST_TEST
/* ============================================================================
 * Bare-Metal Nikon Z8 C3.11 EL1 ROM Bindings, Dual-Slot DCF Adapter, and
 * Exported Hook Entry Points (all placed in .video_dual / .video_dual.rodata).
 * ============================================================================ */

/* Verified C3.11 ROM function addresses (z8-c311-main.bin, BASE = 0x40160000) */
#define VDC_ROM_PREPARE_MOVIE      UINT64_C(0x40728ec0)
#define VDC_ROM_STOCK_OPEN         UINT64_C(0x4072840c)
#define VDC_ROM_STOCK_CLOSE        UINT64_C(0x40728594)
#define VDC_ROM_STOCK_READ         UINT64_C(0x4072868c)
#define VDC_ROM_STOCK_WRITE        UINT64_C(0x407287b4)
#define VDC_ROM_STOCK_SEEK         UINT64_C(0x407288e8)
#define VDC_ROM_STOCK_FLUSH        UINT64_C(0x40728a08)

#define VDC_ROM_MUTEX_LOCK         UINT64_C(0x40d2c674)
#define VDC_ROM_MUTEX_UNLOCK       UINT64_C(0x40d2c660)
#define VDC_ROM_CARDSLOT_PREPREL   UINT64_C(0x4031befc)
#define VDC_ROM_MOVIE_ACQ_TOKEN    UINT64_C(0x40874284)
#define VDC_ROM_DATETIME_TO_FAT    UINT64_C(0x408747d8)

#define VDC_ROM_DCF_MUTEX_LOCK     UINT64_C(0x40875834)
#define VDC_ROM_DCF_MUTEX_UNLOCK   UINT64_C(0x408758b4)
#define VDC_ROM_DCF_PACK_ID        UINT64_C(0x4086cd04)
#define VDC_ROM_DCF_READ_CARDINFO  UINT64_C(0x4085fef8)
#define VDC_ROM_DCF_MERGE_CARDINFO UINT64_C(0x4085ff1c)
#define VDC_ROM_DCF_GET_SEQ        UINT64_C(0x4086f00c)
#define VDC_ROM_DCF_CREATE_CORE    UINT64_C(0x40866800)
#define VDC_ROM_DCF_POST_CREATE    UINT64_C(0x4086f05c)
#define VDC_ROM_DCF_NOTIFY_CREATED UINT64_C(0x40866b18)

#define VDC_ROM_DCF_GET_HANDLE     UINT64_C(0x4085a8e0)
#define VDC_ROM_DCF_GET_PATH       UINT64_C(0x4085bfe0)
#define VDC_ROM_DCF_OPEN           UINT64_C(0x4085b098)
#define VDC_ROM_DCF_CLOSE          UINT64_C(0x4085b3f4)
#define VDC_ROM_DCF_READ           UINT64_C(0x4085b9e0)
#define VDC_ROM_DCF_WRITE          UINT64_C(0x4085b85c)
#define VDC_ROM_DCF_SEEK           UINT64_C(0x4085ba00)
#define VDC_ROM_DCF_FLUSH          UINT64_C(0x4085cc70)
#define VDC_ROM_DCF_CHECK_SIZE     UINT64_C(0x4085c0d0)
#define VDC_ROM_DCF_COMMIT         UINT64_C(0x40863c4c)
#define VDC_ROM_DCF_DELETE_CANCEL  UINT64_C(0x4085ac54)
#define VDC_ROM_DCF_RELEASE_HANDLE UINT64_C(0x4085aa7c)
#define VDC_ROM_PLAYBACK_DB_REG    UINT64_C(0x4070c260)
#define VDC_ROM_CALC_REM_SEC       UINT64_C(0x40729f18)
#define VDC_ROM_POST_STOP_EVENT    UINT64_C(0x40c002a0)

/* Verified C3.11 DRAM globals */
#define VDC_DRAM_STOP_OBJ          UINT64_C(0xA0460ba70)
#define VDC_DRAM_REC_MODE          UINT64_C(0xA0460be68)
#define VDC_DRAM_CTRL_MUTEX        UINT64_C(0xA046161f4)
#define VDC_DRAM_MOVIE_TOKEN       UINT64_C(0xA04616210)
#define VDC_DRAM_CTRL_HDR          UINT64_C(0xA04616238)
#define VDC_DRAM_HANDLE_TBL        UINT64_C(0xA04616260)
#define VDC_DRAM_OPEN_COUNT        UINT64_C(0xA04616670)
#define VDC_DRAM_CUR_SEG_IDX       UINT64_C(0xA04616674)
#define VDC_DRAM_DCF_MUTEX         UINT64_C(0xA048229f0)
#define VDC_DRAM_DCF_CARD_CTX      UINT64_C(0xA04822af8)

#define VDC_HANDLE_TBL_STRIDE      0x68u
#define VDC_HANDLE_TBL_BYTES       0x410u
#define VDC_CTRL_HDR_BYTES         0x28u
#define VDC_PLAYBACK_DB_OK         UINT32_C(0x04250080)
#define VDC_DCF_CREATE_MOVIE_MODE  5u
#define VDC_STOP_EVENT_NORMAL      UINT32_C(0x4000)

VDC_RODATA static const char k_vdc_m4_placeholder_path[16] = "NULL_PROXY.MP4";

/* Stock DCF_CreateCore (0x40866800) spec layout (verified at 0x407292d4/0x40729540) */
typedef struct {
    uint32_t dcf_type;
    uint32_t pad;
    uint64_t est_size;
} VdcDcfSpecEntry;

typedef struct {
    uint32_t        count;
    uint32_t        pad;
    VdcDcfSpecEntry entry[2];
} VdcDcfSpec;

_Static_assert(sizeof(VdcDcfSpec) == 0x28u, "VdcDcfSpec must be 40 B");
_Static_assert(offsetof(VdcDcfSpec, entry) == 0x08u, "entry[0] at +0x08");

/* Stock DCF_CreateCore (0x40866800) result layout (verified at 0x40866ce8/0x4086f2c0) */
typedef struct {
    uint32_t file_count;
    uint32_t dcf_id[2];
} VdcDcfCardRes;

typedef struct {
    uint32_t      num_cards;
    VdcDcfCardRes card[2];
    uint32_t      post[4];
} VdcDcfResult;

_Static_assert(offsetof(VdcDcfResult, card) == 0x04u, "card[0] at +0x04");
_Static_assert(sizeof(VdcDcfCardRes) == 0x0cu, "VdcDcfCardRes stride 0x0c");
_Static_assert(offsetof(VdcDcfResult, post) == 0x1cu, "post at +0x1c");

/* Stock PlaybackDB_Register (0x4070c260) argument layout (verified at 0x407299c0) */
typedef struct {
    uint32_t dcf_id;
    uint32_t zero;
    uint8_t  fat_dt[20];
} VdcPlaybackDbArg;

_Static_assert(sizeof(VdcPlaybackDbArg) == 28u, "VdcPlaybackDbArg must be 28 B");
_Static_assert(offsetof(VdcPlaybackDbArg, fat_dt) == 8u, "fat_dt at +0x08");

/* Displaced prologue trampoline for stock FinalizeMovieFiles (0x4072986c) */
extern void z8_vdc_stock_finalize_tramp(void);

/* Scalar memory helpers using volatile stores to prevent libc memset/memcpy calls */
VDC_TEXT static void vdc_zero_bytes(void *dst, uint32_t len) {
    volatile uint8_t *p = (volatile uint8_t *)dst;
    for (uint32_t i = 0u; i < len; i++) {
        p[i] = 0u;
    }
}

VDC_TEXT static void vdc_copy_bytes(void *dst, const void *src, uint32_t len) {
    volatile uint8_t *d = (volatile uint8_t *)dst;
    const volatile uint8_t *s = (const volatile uint8_t *)src;
    for (uint32_t i = 0u; i < len; i++) {
        d[i] = s[i];
    }
}

VDC_TEXT static void vdc_strlcpy32(char *dst, const char *src) {
    volatile char *d = (volatile char *)dst;
    uint32_t i = 0u;
    if (src) {
        for (; i < 31u && src[i] != '\0'; i++) {
            d[i] = src[i];
        }
    }
    for (; i < 32u; i++) {
        d[i] = '\0';
    }
}

VDC_TEXT static int bm_stock_prepare(void *prep_arg) {
    typedef int (*fn_t)(void *);
    return ((fn_t)(uintptr_t)VDC_ROM_PREPARE_MOVIE)(prep_arg);
}

VDC_TEXT static void bm_stock_finalize(void) {
    z8_vdc_stock_finalize_tramp();
}

VDC_TEXT static int bm_stock_open(const char *path, uint32_t mode) {
    typedef int (*fn_t)(const char *, uint32_t);
    return ((fn_t)(uintptr_t)VDC_ROM_STOCK_OPEN)(path, mode);
}

VDC_TEXT static int bm_stock_close(int fd) {
    typedef int (*fn_t)(int);
    return ((fn_t)(uintptr_t)VDC_ROM_STOCK_CLOSE)(fd);
}

VDC_TEXT static int bm_stock_read(int fd, void *buf, uint32_t len, uint32_t *out_n) {
    typedef int (*fn_t)(int, void *, uint32_t, uint32_t *);
    return ((fn_t)(uintptr_t)VDC_ROM_STOCK_READ)(fd, buf, len, out_n);
}

VDC_TEXT static int bm_stock_write(int fd, const void *buf, uint32_t len, uint32_t *out_n) {
    typedef int (*fn_t)(int, const void *, uint32_t, uint32_t *);
    return ((fn_t)(uintptr_t)VDC_ROM_STOCK_WRITE)(fd, buf, len, out_n);
}

VDC_TEXT static int bm_stock_seek(int fd, int64_t off, uint32_t whence) {
    typedef int (*fn_t)(int, int64_t, uint32_t);
    return ((fn_t)(uintptr_t)VDC_ROM_STOCK_SEEK)(fd, off, whence);
}

/* Stock 0x40728a08 returns fd (>= 0) on success and -1 on error (0x40728ad8).
 * Normalize to 0 = success, -1 = error for Z8VdcOps. */
VDC_TEXT static int bm_stock_flush(int fd) {
    typedef int (*fn_t)(int);
    int rc = ((fn_t)(uintptr_t)VDC_ROM_STOCK_FLUSH)(fd);
    return (rc < 0) ? -1 : 0;
}

VDC_TEXT static uint32_t bm_read_rec_mode(void) {
    return *(const volatile uint32_t *)(uintptr_t)VDC_DRAM_REC_MODE;
}

/* Translate MovieFileOps open mode identically to 0x40728454..0x40728470 */
VDC_TEXT static int bm_dcf_open(void **handle_slot, uint32_t mode) {
    typedef int (*fn_t)(void **, uint32_t);
    uint32_t dcf_flags = (mode == 2u) ? 2u : ((mode == 1u) ? 0x101u : 0u);
    return ((fn_t)(uintptr_t)VDC_ROM_DCF_OPEN)(handle_slot, dcf_flags);
}

VDC_TEXT static int bm_dcf_close(void *handle) {
    typedef int (*fn_t)(void *);
    return ((fn_t)(uintptr_t)VDC_ROM_DCF_CLOSE)(handle);
}

VDC_TEXT static int bm_dcf_read(void *handle, void *buf, uint32_t len, uint32_t *out_n) {
    typedef int (*fn_t)(void *, void *, uint32_t, uint32_t *);
    return ((fn_t)(uintptr_t)VDC_ROM_DCF_READ)(handle, buf, len, out_n);
}

VDC_TEXT static int bm_dcf_write(void *handle, const void *buf, uint32_t len, uint32_t *out_n) {
    typedef int (*fn_t)(void *, const void *, uint32_t, uint32_t *);
    return ((fn_t)(uintptr_t)VDC_ROM_DCF_WRITE)(handle, buf, len, out_n);
}

/* Stock 0x4085ba00 returns bool in bit 0 (1 = success, 0 = error; verified at
 * 0x407289dc mvn+sbfx). Normalize cleanly to 0 = success, -1 = error. */
VDC_TEXT static int bm_dcf_seek(void *handle,
                                int64_t off,
                                uint32_t whence,
                                int64_t *out_pos) {
    typedef uint32_t (*fn_t)(void *, int64_t, uint32_t, int64_t *);
    uint32_t dcf_whence = (whence == 2u) ? 2u : ((whence == 1u) ? 1u : 0u);
    int64_t pos = 0;
    uint32_t rc = ((fn_t)(uintptr_t)VDC_ROM_DCF_SEEK)(handle, off, dcf_whence, &pos);
    if (out_pos) {
        *out_pos = pos;
    }
    return ((rc & 1u) != 0u) ? 0 : -1;
}

VDC_TEXT static int bm_dcf_flush(void *handle) {
    typedef int (*fn_t)(void *);
    return ((fn_t)(uintptr_t)VDC_ROM_DCF_FLUSH)(handle);
}

VDC_TEXT static uint64_t bm_dcf_check_size(void *handle) {
    typedef uint64_t (*fn_t)(void *);
    return ((fn_t)(uintptr_t)VDC_ROM_DCF_CHECK_SIZE)(handle);
}

/* Stock 0x40863c4c returns bool in bit 0 (1 = success, 0 = fail; 0x407298f8). */
VDC_TEXT static int bm_dcf_commit(uint64_t size_res) {
    typedef uint32_t (*fn_t)(uint64_t);
    if (size_res == 0u) {
        return -1;
    }
    uint32_t ok = ((fn_t)(uintptr_t)VDC_ROM_DCF_COMMIT)(size_res);
    return ((ok & 1u) != 0u) ? 0 : -1;
}

VDC_TEXT static void bm_dcf_delete_cancel(uint32_t dcf_id) {
    typedef void (*fn_t)(uint32_t);
    if (dcf_id != 0u) {
        ((fn_t)(uintptr_t)VDC_ROM_DCF_DELETE_CANCEL)(dcf_id);
    }
}

VDC_TEXT static void bm_dcf_release_handle(void *handle) {
    typedef void (*fn_t)(void *);
    if (handle != NULL) {
        ((fn_t)(uintptr_t)VDC_ROM_DCF_RELEASE_HANDLE)(handle);
    }
}

/* Matches 0x407299c0..0x407299f8: converts 10-byte camera datetime at
 * 0xA04616238+0x0c via 0x408747d8, passes [dcf_id, 0, fat_dt...] to 0x4070c260,
 * checks return == 0x04250080. */
VDC_TEXT static int bm_playback_db_register(uint32_t dcf_id, const void *date_time_10b) {
    typedef int (*dt_fn_t)(void *, const void *);
    typedef uint32_t (*pb_fn_t)(void *);
    if (dcf_id == 0u || date_time_10b == NULL) {
        return -1;
    }
    VdcPlaybackDbArg arg;
    vdc_zero_bytes(&arg, (uint32_t)sizeof(arg));
    arg.dcf_id = dcf_id;
    int dt_rc = ((dt_fn_t)(uintptr_t)VDC_ROM_DATETIME_TO_FAT)(arg.fat_dt, date_time_10b);
    if (dt_rc != 0) {
        return dt_rc;
    }
    uint32_t rc = ((pb_fn_t)(uintptr_t)VDC_ROM_PLAYBACK_DB_REG)(&arg);
    return (rc == VDC_PLAYBACK_DB_OK) ? 0 : (int)rc;
}

VDC_TEXT static void bm_trigger_normal_stop(void) {
    typedef void (*fn_t)(uintptr_t, uint32_t);
    ((fn_t)(uintptr_t)VDC_ROM_POST_STOP_EVENT)(VDC_DRAM_STOP_OBJ, VDC_STOP_EVENT_NORMAL);
}

VDC_TEXT static void bm_state_lock(void) {
    typedef void (*mutex_fn_t)(void *);
    ((mutex_fn_t)(uintptr_t)VDC_ROM_MUTEX_LOCK)((void *)(uintptr_t)VDC_DRAM_CTRL_MUTEX);
}

VDC_TEXT static void bm_state_unlock(void) {
    typedef void (*mutex_fn_t)(void *);
    ((mutex_fn_t)(uintptr_t)VDC_ROM_MUTEX_UNLOCK)((void *)(uintptr_t)VDC_DRAM_CTRL_MUTEX);
}

/* Native C3.11 Dual-Slot DCF Allocator & PrepareMovieFiles table populator.
 * Handles:
 *   M1: Primary Std + Secondary Std (1 file per card, split suppressed)
 *   M2: Primary RAW + Secondary Proxy MP4 (1 file per card, Entry 1 kind = 0)
 *   M3: Primary RAW+Proxy + Secondary Proxy MP4 (2 files on pri, 1 on sec)
 *   M4: Primary RAW only (1 file on pri, 0 proxy created, Entry 1 kind = 0)
 */
VDC_TEXT static int bm_dcf_dual_allocate(uint32_t primary_slot,
                                         uint32_t secondary_slot,
                                         uint32_t mode,
                                         uint32_t movie_file_type,
                                         void *prep_arg,
                                         uint32_t *out_secondary_id,
                                         void **out_secondary_handle) {
    typedef void (*mutex_fn_t)(void *);
    typedef void (*dcf_lock_fn_t)(void *, uint32_t, uint32_t);
    typedef void (*token_fn_t)(uint32_t);
    typedef void (*preprel_fn_t)(uint32_t, uint32_t, uint32_t);
    typedef int (*dt_fn_t)(void *, const void *);
    typedef uint32_t (*pack_fn_t)(uint32_t, uint32_t, uint32_t, uint32_t);
    typedef void (*cardinfo_fn_t)(void *, void *);
    typedef uint32_t (*getseq_fn_t)(void);
    typedef uint32_t (*create_fn_t)(uint32_t, const uint64_t *, const void *,
                                    const void *, void *, const uint32_t *, void *);
    typedef uint32_t (*post_fn_t)(uint32_t, void *);
    typedef void (*notify_fn_t)(uint32_t, void *, const void *, const uint32_t *);
    typedef void *(*geth_fn_t)(uint32_t);
    typedef const char *(*getp_fn_t)(void *);

    if (out_secondary_id) {
        *out_secondary_id = 0u;
    }
    if (out_secondary_handle) {
        *out_secondary_handle = NULL;
    }
    if (!prep_arg || primary_slot > 1u || movie_file_type == 0u || movie_file_type > 6u) {
        return -1;
    }

    int need_sec = (mode != (uint32_t)Z8_VDC_M4_PROXY_OFF) ? 1 : 0;
    if (need_sec && secondary_slot > 1u) {
        return -1;
    }
    if (mode != (uint32_t)Z8_VDC_M1_STD_BOTH &&
        movie_file_type != 5u && movie_file_type != 6u) {
        return -1;
    }

    uint8_t *pa = (uint8_t *)prep_arg;
    const void *date_time_10b = *(const void *const *)(pa + 0x18);
    if (!date_time_10b) {
        return -1;
    }
    uint64_t est_size = *(const uint64_t *)(pa + 0x20);
    uint32_t is_raw_dual = *(const uint32_t *)(pa + 0x28);

    void *const *card_ctx_tbl = (void *const *)(uintptr_t)VDC_DRAM_DCF_CARD_CTX;
    void *card_ctx_pri = card_ctx_tbl[primary_slot];
    void *card_ctx_sec = need_sec ? card_ctx_tbl[secondary_slot] : NULL;
    if (!card_ctx_pri || (need_sec && !card_ctx_sec)) {
        return -1;
    }

    uint8_t fat_dt[8];
    vdc_zero_bytes(fat_dt, (uint32_t)sizeof(fat_dt));
    if (((dt_fn_t)(uintptr_t)VDC_ROM_DATETIME_TO_FAT)(fat_dt, date_time_10b) != 0) {
        return -1;
    }

    /* Match stock PrepareMovieFiles (0x40728ee4..0x40728f88) prologue */
    vdc_zero_bytes(pa + 0x30, 0x60u);
    ((token_fn_t)(uintptr_t)VDC_ROM_MOVIE_ACQ_TOKEN)(
        *(const volatile uint32_t *)(uintptr_t)VDC_DRAM_MOVIE_TOKEN);
    ((preprel_fn_t)(uintptr_t)VDC_ROM_CARDSLOT_PREPREL)(
        0u, 1u, (movie_file_type < 4u) ? 1u : 0u);
    ((preprel_fn_t)(uintptr_t)VDC_ROM_CARDSLOT_PREPREL)(1u, 1u, 0u);

    void *ctrl_mutex = (void *)(uintptr_t)VDC_DRAM_CTRL_MUTEX;
    ((mutex_fn_t)(uintptr_t)VDC_ROM_MUTEX_LOCK)(ctrl_mutex);

    uint8_t *ctrl_hdr = (uint8_t *)(uintptr_t)VDC_DRAM_CTRL_HDR;
    uint8_t *htbl = (uint8_t *)(uintptr_t)VDC_DRAM_HANDLE_TBL;
    vdc_zero_bytes(ctrl_hdr, VDC_CTRL_HDR_BYTES);
    vdc_zero_bytes(htbl, VDC_HANDLE_TBL_BYTES);
    *(volatile uint32_t *)(uintptr_t)VDC_DRAM_OPEN_COUNT = 0u;
    *(volatile uint32_t *)(uintptr_t)VDC_DRAM_CUR_SEG_IDX = 0u;

    /* Populate controller header at 0xA04616238 identically to 0x40728fb0..0x40728ff0.
     * For M1 (std video), file_count = 1 (suppresses 8-segment LinkageFile loop).
     * For M2/M3/M4 (RAW+Proxy), file_count = 2 so stock FinalizeMovieFiles scans
     * Entry 0 & Entry 1 (skipping Entry 1 whenever its kind == 0). */
    uint32_t ctrl_file_count = (mode == (uint32_t)Z8_VDC_M1_STD_BOTH) ? 1u : 2u;
    *(uint32_t *)(ctrl_hdr + 0x00) = movie_file_type;
    *(uint32_t *)(ctrl_hdr + 0x04) = primary_slot;
    *(uint32_t *)(ctrl_hdr + 0x08) = ctrl_file_count;
    vdc_copy_bytes(ctrl_hdr + 0x0c, date_time_10b, 10u);
    *(uint64_t *)(ctrl_hdr + 0x18) = est_size;
    *(uint32_t *)(ctrl_hdr + 0x20) = (mode == (uint32_t)Z8_VDC_M1_STD_BOTH) ? 0u : is_raw_dual;

    /* Build spec & initial result for DCF_CreateCore (0x40866800) */
    VdcDcfSpec spec;
    VdcDcfResult res;
    vdc_zero_bytes(&spec, (uint32_t)sizeof(spec));
    vdc_zero_bytes(&res, (uint32_t)sizeof(res));

    pack_fn_t pack_id = (pack_fn_t)(uintptr_t)VDC_ROM_DCF_PACK_ID;
    uint32_t dcf_type = vdc_map_dcf_type(movie_file_type);

    if (mode == (uint32_t)Z8_VDC_M1_STD_BOTH) {
        spec.count = 1u;
        spec.entry[0].dcf_type = dcf_type;
        spec.entry[0].est_size = est_size;
        res.num_cards = 2u;
        res.card[0].file_count = 1u;
        res.card[0].dcf_id[0] = pack_id(primary_slot, 0u, 0u, dcf_type);
        res.card[1].file_count = 1u;
        res.card[1].dcf_id[0] = pack_id(secondary_slot, 0u, 0u, dcf_type);
    } else if (mode == (uint32_t)Z8_VDC_M2_PROXY_SUB_ONLY) {
        spec.count = 2u;
        spec.entry[0].dcf_type = movie_file_type;
        spec.entry[1].dcf_type = VDC_DCF_TYPE_PROXY_MP4;
        res.num_cards = 2u;
        res.card[0].file_count = 1u;
        res.card[0].dcf_id[0] = pack_id(primary_slot, 0u, 0u, movie_file_type);
        res.card[1].file_count = 1u;
        res.card[1].dcf_id[0] = pack_id(secondary_slot, 0u, 0u, VDC_DCF_TYPE_PROXY_MP4);
    } else if (mode == (uint32_t)Z8_VDC_M3_PROXY_BOTH) {
        spec.count = 2u;
        spec.entry[0].dcf_type = movie_file_type;
        spec.entry[1].dcf_type = VDC_DCF_TYPE_PROXY_MP4;
        res.num_cards = 2u;
        res.card[0].file_count = 2u;
        res.card[0].dcf_id[0] = pack_id(primary_slot, 0u, 0u, movie_file_type);
        res.card[0].dcf_id[1] = pack_id(primary_slot, 0u, 0u, VDC_DCF_TYPE_PROXY_MP4);
        res.card[1].file_count = 1u;
        res.card[1].dcf_id[0] = pack_id(secondary_slot, 0u, 0u, VDC_DCF_TYPE_PROXY_MP4);
    } else {
        /* M4: allocate ONLY 1 primary RAW DCF entry (zero proxy file leaked) */
        spec.count = 1u;
        spec.entry[0].dcf_type = movie_file_type;
        res.num_cards = 1u;
        res.card[0].file_count = 1u;
        res.card[0].dcf_id[0] = pack_id(primary_slot, 0u, 0u, movie_file_type);
    }

    uint8_t card_info_128b[128];
    vdc_zero_bytes(card_info_128b, (uint32_t)sizeof(card_info_128b));

    uint64_t aux_zero = 0u;
    uint32_t seq_pair[2];
    seq_pair[0] = 0u;
    seq_pair[1] = 0u;

    /* Lock DCF mutex (0xA048229f0), read+merge card info, invoke DCF_CreateCore */
    void *dcf_mutex = (void *)(uintptr_t)VDC_DRAM_DCF_MUTEX;
    ((dcf_lock_fn_t)(uintptr_t)VDC_ROM_DCF_MUTEX_LOCK)(dcf_mutex, 200u, 50u);

    ((cardinfo_fn_t)(uintptr_t)VDC_ROM_DCF_READ_CARDINFO)(card_ctx_pri, card_info_128b);
    if (res.num_cards == 2u) {
        ((cardinfo_fn_t)(uintptr_t)VDC_ROM_DCF_MERGE_CARDINFO)(card_ctx_sec, card_info_128b);
    }
    seq_pair[1] = ((getseq_fn_t)(uintptr_t)VDC_ROM_DCF_GET_SEQ)();

    uint32_t expected_cards = res.num_cards;
    uint32_t expected_cnt[2];
    expected_cnt[0] = res.card[0].file_count;
    expected_cnt[1] = res.card[1].file_count;

    uint32_t drc = ((create_fn_t)(uintptr_t)VDC_ROM_DCF_CREATE_CORE)(
        VDC_DCF_CREATE_MOVIE_MODE,
        &aux_zero,
        fat_dt,
        &spec,
        card_info_128b,
        seq_pair,
        &res);

    int count_ok = 0;
    if (drc == Z8_VDC_DCF_OK &&
        res.num_cards == expected_cards &&
        res.num_cards <= 2u) {
        count_ok = 1;
        for (uint32_t c = 0u; c < expected_cards; c++) {
            if (res.card[c].file_count != expected_cnt[c]) {
                count_ok = 0;
            }
        }
    }

    if (drc == Z8_VDC_DCF_OK && count_ok) {
        (void)((post_fn_t)(uintptr_t)VDC_ROM_DCF_POST_CREATE)(0u, &res);
        ((mutex_fn_t)(uintptr_t)VDC_ROM_DCF_MUTEX_UNLOCK)(dcf_mutex);
        ((notify_fn_t)(uintptr_t)VDC_ROM_DCF_NOTIFY_CREATED)(
            VDC_DCF_CREATE_MOVIE_MODE, &res, &spec, seq_pair);
    } else {
        ((mutex_fn_t)(uintptr_t)VDC_ROM_DCF_MUTEX_UNLOCK)(dcf_mutex);
        if (drc == Z8_VDC_DCF_OK) {
            /* Count mismatch: cancel any created DCF IDs present in res */
            uint32_t nc = (res.num_cards <= 2u) ? res.num_cards : 2u;
            for (uint32_t c = 0u; c < nc; c++) {
                uint32_t nf = (res.card[c].file_count <= 2u) ? res.card[c].file_count : 2u;
                for (uint32_t f = 0u; f < nf; f++) {
                    bm_dcf_delete_cancel(res.card[c].dcf_id[f]);
                }
            }
        }
        ((mutex_fn_t)(uintptr_t)VDC_ROM_MUTEX_UNLOCK)(ctrl_mutex);
        return (drc != Z8_VDC_DCF_OK) ? (int)drc : -1;
    }

    /* Extract created DCF IDs and resolve handles + paths */
    uint32_t pri_id = res.card[0].dcf_id[0];
    uint32_t pri_proxy_id = (mode == (uint32_t)Z8_VDC_M3_PROXY_BOTH)
                                ? res.card[0].dcf_id[1]
                                : 0u;
    uint32_t sec_id = (res.num_cards == 2u) ? res.card[1].dcf_id[0] : 0u;

    geth_fn_t get_handle = (geth_fn_t)(uintptr_t)VDC_ROM_DCF_GET_HANDLE;
    getp_fn_t get_path = (getp_fn_t)(uintptr_t)VDC_ROM_DCF_GET_PATH;

    void *pri_h = get_handle(pri_id);
    const char *pri_path = pri_h ? get_path(pri_h) : NULL;

    void *pri_proxy_h = NULL;
    const char *pri_proxy_path = NULL;
    if (mode == (uint32_t)Z8_VDC_M3_PROXY_BOTH) {
        pri_proxy_h = get_handle(pri_proxy_id);
        pri_proxy_path = pri_proxy_h ? get_path(pri_proxy_h) : NULL;
    }

    void *sec_h = NULL;
    const char *sec_path = NULL;
    if (need_sec) {
        sec_h = get_handle(sec_id);
        if (mode == (uint32_t)Z8_VDC_M2_PROXY_SUB_ONLY) {
            sec_path = sec_h ? get_path(sec_h) : NULL;
        }
    }

    int ok = (pri_h != NULL && pri_path != NULL);
    if (mode == (uint32_t)Z8_VDC_M3_PROXY_BOTH &&
        (pri_proxy_h == NULL || pri_proxy_path == NULL)) {
        ok = 0;
    }
    if (need_sec && sec_h == NULL) {
        ok = 0;
    }
    if (mode == (uint32_t)Z8_VDC_M2_PROXY_SUB_ONLY && sec_path == NULL) {
        ok = 0;
    }

    if (!ok) {
        bm_dcf_delete_cancel(pri_id);
        bm_dcf_release_handle(pri_h);
        if (pri_proxy_id != 0u) {
            bm_dcf_delete_cancel(pri_proxy_id);
            bm_dcf_release_handle(pri_proxy_h);
        }
        if (sec_id != 0u) {
            bm_dcf_delete_cancel(sec_id);
            bm_dcf_release_handle(sec_h);
        }
        ((mutex_fn_t)(uintptr_t)VDC_ROM_MUTEX_UNLOCK)(ctrl_mutex);
        return -1;
    }

    /* Fill Entry 0 in 0xA04616260 (Primary main file) and prep_arg + 0x30/0x38/0x88 */
    uint8_t *e0 = htbl;
    *(uint32_t *)(e0 + 0x00) = 1u;
    *(uint32_t *)(e0 + 0x04) = pri_id;
    *(void **)(e0 + 0x08) = pri_h;
    vdc_strlcpy32((char *)(e0 + 0x38), pri_path);

    *(uint32_t *)(pa + 0x30) = pri_id;
    *(char **)(pa + 0x38) = (char *)(e0 + 0x38);
    *(uint32_t *)(pa + 0x88) = 1u;

    /* Fill Entry 1 & prep_arg + 0x90/0x98/0xe8 for RAW modes (M2/M3/M4) */
    if (mode != (uint32_t)Z8_VDC_M1_STD_BOTH) {
        uint8_t *e1 = htbl + VDC_HANDLE_TBL_STRIDE;
        if (mode == (uint32_t)Z8_VDC_M3_PROXY_BOTH) {
            *(uint32_t *)(e1 + 0x00) = 1u;
            *(uint32_t *)(e1 + 0x04) = pri_proxy_id;
            *(void **)(e1 + 0x08) = pri_proxy_h;
            vdc_strlcpy32((char *)(e1 + 0x38), pri_proxy_path);
            *(uint32_t *)(pa + 0x90) = pri_proxy_id;
        } else if (mode == (uint32_t)Z8_VDC_M2_PROXY_SUB_ONLY) {
            /* Entry 1 kind stays 0 so stock FinalizeMovieFiles skips it */
            vdc_strlcpy32((char *)(e1 + 0x38), sec_path);
            *(uint32_t *)(pa + 0x90) = sec_id;
        } else {
            /* M4: Entry 1 kind stays 0; pass non-zero synthetic tag for DRAM pool */
            vdc_strlcpy32((char *)(e1 + 0x38), k_vdc_m4_placeholder_path);
            *(uint32_t *)(pa + 0x90) = (pri_id & ~UINT32_C(0xF)) | VDC_DCF_TYPE_PROXY_MP4;
        }
        *(char **)(pa + 0x98) = (char *)(e1 + 0x38);
        *(uint32_t *)(pa + 0xe8) = 1u;
    }

    ((mutex_fn_t)(uintptr_t)VDC_ROM_MUTEX_UNLOCK)(ctrl_mutex);

    if (out_secondary_id) {
        *out_secondary_id = sec_id;
    }
    if (out_secondary_handle) {
        *out_secondary_handle = sec_h;
    }
    return 0;
}

typedef struct {
    uint64_t    reserved0;    /* +0x00: 0 (matches 0x40729dd4) */
    const void *stream_cfg;   /* +0x08: movie_cfg+0x00 (M1) or +0x34 (M2/M3) */
    uint64_t    free_bytes;   /* +0x10: available bytes (clamped on FAT32) */
    uint32_t    cluster_size; /* +0x18: slot.cluster_info */
    uint32_t    file_count;   /* +0x1C: 1 */
} VdcRemTimeArg;

/* Call stock 0x40729f18 remaining recordable seconds calculator on secondary
 * slot using exact stream config (movie_cfg+0x00 for M1, movie_cfg+0x34 for
 * M2/M3 proxy), matching 0x40729e34..0x40729e88 instruction for instruction. */
VDC_TEXT static uint32_t bm_calc_remaining_sec(void *prep_arg,
                                               uint32_t proxy_stream,
                                               uint64_t free_bytes,
                                               uint32_t cluster_size,
                                               uint32_t is_exfat) {
    if (!prep_arg) {
        return 0u;
    }
    const uint8_t *movie_cfg = *(const uint8_t *const *)((const uint8_t *)prep_arg + 0x00u);
    if (!movie_cfg) {
        return 0u;
    }
    uint32_t margin = *(const uint32_t *)(movie_cfg + 0xc4u);
    if (free_bytes <= (uint64_t)margin) {
        return 0u;
    }
    uint64_t avail = free_bytes - (uint64_t)margin;
    if (is_exfat == 0u && avail >= UINT64_C(0xFFFFF001)) {
        avail = UINT64_C(0xFFFFF000);
    }
    VdcRemTimeArg arg;
    arg.reserved0    = 0u;
    arg.stream_cfg   = (proxy_stream != 0u)
                           ? (const void *)(movie_cfg + 0x34u)
                           : (const void *)(movie_cfg + 0x00u);
    arg.free_bytes   = avail;
    arg.cluster_size = cluster_size;
    arg.file_count   = 1u;

    typedef uint32_t (*fn_t)(const VdcRemTimeArg *);
    return ((fn_t)(uintptr_t)VDC_ROM_CALC_REM_SEC)(&arg);
}

VDC_RODATA static const Z8VdcOps k_vdc_bm_ops = {
    .stock_prepare        = bm_stock_prepare,
    .stock_finalize       = bm_stock_finalize,
    .stock_open           = bm_stock_open,
    .stock_close          = bm_stock_close,
    .stock_read           = bm_stock_read,
    .stock_write          = bm_stock_write,
    .stock_seek           = bm_stock_seek,
    .stock_flush          = bm_stock_flush,
    .read_rec_mode        = bm_read_rec_mode,
    .dcf_dual_allocate    = bm_dcf_dual_allocate,
    .dcf_open             = bm_dcf_open,
    .dcf_close            = bm_dcf_close,
    .dcf_read             = bm_dcf_read,
    .dcf_write            = bm_dcf_write,
    .dcf_seek             = bm_dcf_seek,
    .dcf_flush            = bm_dcf_flush,
    .dcf_check_size       = bm_dcf_check_size,
    .dcf_commit           = bm_dcf_commit,
    .dcf_delete_cancel    = bm_dcf_delete_cancel,
    .dcf_release_handle   = bm_dcf_release_handle,
    .playback_db_register = bm_playback_db_register,
    .trigger_normal_stop  = bm_trigger_normal_stop,
    .state_lock           = bm_state_lock,
    .state_unlock         = bm_state_unlock,
    .calc_remaining_sec   = bm_calc_remaining_sec,
};

VDC_TEXT int z8_vdc_bm_prepare(void *prep_arg) {
    if (!prep_arg) {
        return bm_stock_prepare(prep_arg);
    }
    uint8_t *pa = (uint8_t *)prep_arg;
    uint8_t *movie_cfg = *(uint8_t *const *)(pa + 0x00);
    const Z8VdcCardInfo *card_info = *(const Z8VdcCardInfo *const *)(pa + 0x08);
    uint32_t *io_file_count = (uint32_t *)(pa + 0x10);
    uint32_t movie_file_type = movie_cfg ? *(const uint32_t *)(movie_cfg + 0x20) : 0u;

    Z8VideoDualState *st = z8_vdc_state();
    int ok = z8_vdc_prepare_impl(st, &k_vdc_bm_ops, prep_arg,
                                 movie_file_type, card_info, io_file_count);
    /* Caller at 0x4071f8d4 re-reads movie_cfg+0xc8 for standard movie segment count */
    if (ok != 0 && movie_cfg != NULL &&
        st->session.active != 0u &&
        st->session.mode == (uint32_t)Z8_VDC_M1_STD_BOTH) {
        *(uint32_t *)(movie_cfg + 0xc8) = 1u;
    }
    return ok;
}

VDC_TEXT void z8_vdc_bm_finalize(void) {
    const void *date_time_10b = (const void *)(uintptr_t)(VDC_DRAM_CTRL_HDR + 0x0cu);
    z8_vdc_finalize_impl(z8_vdc_state(), &k_vdc_bm_ops, date_time_10b);
}

VDC_TEXT int z8_vdc_bm_open(const char *path, uint32_t mode) {
    return z8_vdc_open_impl(z8_vdc_state(), &k_vdc_bm_ops, path, mode);
}

VDC_TEXT int z8_vdc_bm_close(int fd) {
    return z8_vdc_close_impl(z8_vdc_state(), &k_vdc_bm_ops, fd);
}

VDC_TEXT int z8_vdc_bm_read(int fd, void *buf, uint32_t len, uint32_t *out_n) {
    return z8_vdc_read_impl(z8_vdc_state(), &k_vdc_bm_ops, fd, buf, len, out_n);
}

VDC_TEXT int z8_vdc_bm_write(int fd, const void *buf, uint32_t len, uint32_t *out_n) {
    return z8_vdc_write_impl(z8_vdc_state(), &k_vdc_bm_ops, fd, buf, len, out_n);
}

VDC_TEXT int z8_vdc_bm_seek(int fd, int64_t off, uint32_t whence) {
    return z8_vdc_seek_impl(z8_vdc_state(), &k_vdc_bm_ops, fd, off, whence);
}

/* Match stock 0x40728a08 return convention: fd (>= 0) on success, -1 on error */
VDC_TEXT int z8_vdc_bm_flush(int fd) {
    int rc = z8_vdc_flush_impl(z8_vdc_state(), &k_vdc_bm_ops, fd);
    return (rc == 0) ? fd : -1;
}
#endif
