/* SPDX-License-Identifier: GPL-3.0-only
 * Host ASan+UBSan Unit Tests for Video Dual-Card Recording (video-dual-card).
 *
 * Task 1 coverage:
 *   1. Shared DRAM ABI sizes/offsets and z8_vdc_state() host accessor.
 *   2. MovieFileType classification (Category 1 RAW 5..6 vs Category 2 Std 1..4).
 *   3. Photo-menu Time-lapse bypass (rec_mode != 0) regardless of secondary card state.
 *   4. Full truth table for both primary slots (0 and 1) when both cards are ready.
 *   5. Secondary card absent (state == 1) silent fallback to M0, preserving M4 (OFF).
 *   6. Secondary card inserted but unusable (state 0, 2, 3, 4) blocking only when required.
 *   7. FAT32 4 GB stop & split suppression when either card has is_exfat == 0.
 *   8. 4 GB stop threshold edge cases & 256 KiB proxy chunk sizing.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "z8_video_dual.h"
#include "vdc_policy.h"
#include "vdc_engine.h"
#include "ext_menu.h"

/* Host backing global required by z8_video_dual.h under V71R7_HOST_TEST */
Z8VideoDualState z8_vdc_host_state;

void ext_cfg_set_vdc_host(uint8_t raw_proxy_mode, uint8_t std_video_mode);
void ext_cfg_snapshot_vdc_host(ExtSnapshot *out);

static Z8VdcCardInfo make_cards(uint32_t primary_slot,
                                uint32_t pri_state, uint32_t pri_exfat,
                                uint32_t sec_state, uint32_t sec_exfat) {
    Z8VdcCardInfo ci;
    memset(&ci, 0, sizeof(ci));
    ci.valid = 1u;
    ci.active_primary_slot = primary_slot;
    uint32_t pri = (primary_slot == 1u) ? 1u : 0u;
    uint32_t sec = 1u - pri;
    ci.slot[pri].state = pri_state;
    ci.slot[pri].is_exfat = pri_exfat;
    ci.slot[pri].free_bytes = UINT64_C(64) * 1024u * 1024u * 1024u;
    ci.slot[pri].cluster_info = 131072u;
    ci.slot[pri].max_flag = (pri_state == Z8_VDC_CARD_READY) ? 9999u : 0u;
    ci.slot[sec].state = sec_state;
    ci.slot[sec].is_exfat = sec_exfat;
    ci.slot[sec].free_bytes = UINT64_C(64) * 1024u * 1024u * 1024u;
    ci.slot[sec].cluster_info = 131072u;
    ci.slot[sec].max_flag = (sec_state == Z8_VDC_CARD_READY) ? 9999u : 0u;
    ci.both_non_zero = (pri_state != 0u && sec_state != 0u) ? 1u : 0u;
    return ci;
}

static void test_abi_and_accessor(void) {
    memset(&z8_vdc_host_state, 0, sizeof(z8_vdc_host_state));
    Z8VideoDualState *st = z8_vdc_state();
    assert(st == &z8_vdc_host_state);
    st->magic = Z8_VDC_MAGIC;
    st->raw_proxy_mode = Z8_VDC_PROXY_BOTH;
    st->std_video_mode = Z8_VDC_STD_BOTH;
    assert(z8_vdc_host_state.magic == UINT32_C(0x31434456));
    assert(z8_vdc_host_state.raw_proxy_mode == 2u);
    assert(z8_vdc_host_state.std_video_mode == 1u);
}

static void test_filetype_classification(void) {
    /* Category 1: RAW (ProRes RAW HQ = 5, N-RAW = 6) */
    assert(z8_vdc_is_raw_filetype(5u) == 1);
    assert(z8_vdc_is_std_filetype(5u) == 0);
    assert(z8_vdc_is_raw_filetype(6u) == 1);
    assert(z8_vdc_is_std_filetype(6u) == 0);

    /* Category 2: Standard Video (H.264 = 1, H.265 8-bit = 2, H.265 10-bit = 3, ProRes 422 HQ = 4) */
    for (uint32_t t = 1u; t <= 4u; ++t) {
        assert(z8_vdc_is_raw_filetype(t) == 0);
        assert(z8_vdc_is_std_filetype(t) == 1);
    }

    /* Unknown / out-of-range types */
    assert(z8_vdc_is_raw_filetype(0u) == 0);
    assert(z8_vdc_is_std_filetype(0u) == 0);
    assert(z8_vdc_is_raw_filetype(7u) == 0);
    assert(z8_vdc_is_std_filetype(7u) == 0);
    assert(z8_vdc_is_raw_filetype(99u) == 0);
    assert(z8_vdc_is_std_filetype(99u) == 0);
}

static void test_timelapse_bypass(void) {
    const uint32_t bad_states[] = { 0u, 1u, 2u, 3u, 4u, 5u };
    for (uint32_t rec_mode = 1u; rec_mode <= 2u; ++rec_mode) {
        for (size_t i = 0; i < sizeof(bad_states) / sizeof(bad_states[0]); ++i) {
            Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, bad_states[i], 0u);
            for (uint32_t ft = 1u; ft <= 6u; ++ft) {
                for (uint32_t rp = 0u; rp <= 3u; ++rp) {
                    for (uint32_t sm = 0u; sm <= 1u; ++sm) {
                        Z8VdcDecision d;
                        z8_vdc_decide_session(rec_mode, ft, &ci, rp, sm, &d);
                        assert(d.mode == Z8_VDC_M0_PASSTHROUGH);
                        assert(d.block_start == 0u);
                        assert(d.need_4gb_stop == 0u);
                        assert(d.suppress_split == 0u);
                    }
                }
            }
        }
    }
}

static void test_truth_table_both_ready(void) {
    for (uint32_t pri = 0u; pri <= 1u; ++pri) {
        Z8VdcCardInfo ci = make_cards(pri, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
        for (uint32_t ft = 1u; ft <= 6u; ++ft) {
            for (uint32_t rp = 0u; rp <= 3u; ++rp) {
                for (uint32_t sm = 0u; sm <= 1u; ++sm) {
                    Z8VdcDecision d;
                    z8_vdc_decide_session(0u, ft, &ci, rp, sm, &d);
                    assert(d.primary_slot == pri);
                    assert(d.secondary_slot == 1u - pri);
                    assert(d.block_start == 0u);
                    assert(d.need_4gb_stop == 0u);
                    assert(d.suppress_split == 0u);

                    uint32_t expected_mode = Z8_VDC_M0_PASSTHROUGH;
                    if (ft >= 5u && ft <= 6u) {
                        if (rp == Z8_VDC_PROXY_PRIMARY)        expected_mode = Z8_VDC_M0_PASSTHROUGH;
                        else if (rp == Z8_VDC_PROXY_SECONDARY) expected_mode = Z8_VDC_M2_PROXY_SUB_ONLY;
                        else if (rp == Z8_VDC_PROXY_BOTH)      expected_mode = Z8_VDC_M3_PROXY_BOTH;
                        else if (rp == Z8_VDC_PROXY_OFF)       expected_mode = Z8_VDC_M4_PROXY_OFF;
                    } else {
                        expected_mode = (sm == Z8_VDC_STD_BOTH)
                                            ? Z8_VDC_M1_STD_BOTH
                                            : Z8_VDC_M0_PASSTHROUGH;
                    }
                    assert(d.mode == expected_mode);
                }
            }
        }
    }
}

static void test_secondary_absent_silent_fallback(void) {
    for (uint32_t pri = 0u; pri <= 1u; ++pri) {
        Z8VdcCardInfo ci = make_cards(pri, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_ABSENT, 0u);

        /* Category 2: Std BOTH silently falls back to M0 */
        for (uint32_t ft = 1u; ft <= 4u; ++ft) {
            Z8VdcDecision d;
            z8_vdc_decide_session(0u, ft, &ci, Z8_VDC_PROXY_BOTH, Z8_VDC_STD_BOTH, &d);
            assert(d.mode == Z8_VDC_M0_PASSTHROUGH);
            assert(d.block_start == 0u);
            assert(d.need_4gb_stop == 0u);
            assert(d.suppress_split == 0u);
        }

        /* Category 1: SECONDARY/BOTH fall back to M0, while OFF stays M4 */
        for (uint32_t ft = 5u; ft <= 6u; ++ft) {
            Z8VdcDecision d;

            z8_vdc_decide_session(0u, ft, &ci, Z8_VDC_PROXY_SECONDARY, Z8_VDC_STD_BOTH, &d);
            assert(d.mode == Z8_VDC_M0_PASSTHROUGH);
            assert(d.block_start == 0u);

            z8_vdc_decide_session(0u, ft, &ci, Z8_VDC_PROXY_BOTH, Z8_VDC_STD_BOTH, &d);
            assert(d.mode == Z8_VDC_M0_PASSTHROUGH);
            assert(d.block_start == 0u);

            z8_vdc_decide_session(0u, ft, &ci, Z8_VDC_PROXY_PRIMARY, Z8_VDC_STD_BOTH, &d);
            assert(d.mode == Z8_VDC_M0_PASSTHROUGH);
            assert(d.block_start == 0u);

            z8_vdc_decide_session(0u, ft, &ci, Z8_VDC_PROXY_OFF, Z8_VDC_STD_BOTH, &d);
            assert(d.mode == Z8_VDC_M4_PROXY_OFF);
            assert(d.block_start == 0u);
        }
    }
}

static void test_secondary_inserted_unusable_blocks(void) {
    const uint32_t unusable_states[] = { 0u, 2u, 3u, 4u };
    for (size_t i = 0; i < sizeof(unusable_states) / sizeof(unusable_states[0]); ++i) {
        for (uint32_t pri = 0u; pri <= 1u; ++pri) {
            Z8VdcCardInfo ci = make_cards(pri, Z8_VDC_CARD_READY, 1u, unusable_states[i], 1u);

            /* Category 2: BOTH blocks, PRIMARY does not */
            for (uint32_t ft = 1u; ft <= 4u; ++ft) {
                Z8VdcDecision d;
                z8_vdc_decide_session(0u, ft, &ci, Z8_VDC_PROXY_PRIMARY, Z8_VDC_STD_BOTH, &d);
                assert(d.block_start == 1u);

                z8_vdc_decide_session(0u, ft, &ci, Z8_VDC_PROXY_BOTH, Z8_VDC_STD_PRIMARY, &d);
                assert(d.block_start == 0u);
                assert(d.mode == Z8_VDC_M0_PASSTHROUGH);
            }

            /* Category 1: SECONDARY/BOTH block, PRIMARY/OFF do not */
            for (uint32_t ft = 5u; ft <= 6u; ++ft) {
                Z8VdcDecision d;
                z8_vdc_decide_session(0u, ft, &ci, Z8_VDC_PROXY_SECONDARY, Z8_VDC_STD_PRIMARY, &d);
                assert(d.block_start == 1u);

                z8_vdc_decide_session(0u, ft, &ci, Z8_VDC_PROXY_BOTH, Z8_VDC_STD_PRIMARY, &d);
                assert(d.block_start == 1u);

                z8_vdc_decide_session(0u, ft, &ci, Z8_VDC_PROXY_PRIMARY, Z8_VDC_STD_BOTH, &d);
                assert(d.block_start == 0u);
                assert(d.mode == Z8_VDC_M0_PASSTHROUGH);

                z8_vdc_decide_session(0u, ft, &ci, Z8_VDC_PROXY_OFF, Z8_VDC_STD_BOTH, &d);
                assert(d.block_start == 0u);
                assert(d.mode == Z8_VDC_M4_PROXY_OFF);
            }
        }
    }
}

static void test_fat32_4gb_flag_either_card(void) {
    /* Review Focus #1: primary FAT32 + secondary exFAT, vice versa, both FAT32, both exFAT */
    struct {
        uint32_t pri_exfat;
        uint32_t sec_exfat;
        uint32_t expect_flag;
    } cases[] = {
        { 0u, 1u, 1u },
        { 1u, 0u, 1u },
        { 0u, 0u, 1u },
        { 1u, 1u, 0u }
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, cases[i].pri_exfat,
                                      Z8_VDC_CARD_READY, cases[i].sec_exfat);
        Z8VdcDecision d;
        z8_vdc_decide_session(0u, 3u, &ci, Z8_VDC_PROXY_PRIMARY, Z8_VDC_STD_BOTH, &d);
        assert(d.mode == Z8_VDC_M1_STD_BOTH);
        assert(d.block_start == 0u);
        assert(d.need_4gb_stop == cases[i].expect_flag);
        assert(d.suppress_split == cases[i].expect_flag);

        /* M2 and M3 for both ProRes RAW (5) and N-RAW (6) across all 4 (pri, sec) exFAT combos:
         * - suppress_split is always 0 (stock RAW+Proxy never does 8-segment split).
         * - M2 need_4gb_stop follows sec_exfat == 0 (proxy writes only to secondary).
         * - M3 need_4gb_stop follows pri_exfat == 0 || sec_exfat == 0 (proxy writes to both). */
        const uint32_t raw_types[2] = { 5u, 6u };
        const uint32_t proxy_modes[2] = { Z8_VDC_PROXY_SECONDARY, Z8_VDC_PROXY_BOTH };
        const uint32_t expected_modes[2] = { Z8_VDC_M2_PROXY_SUB_ONLY, Z8_VDC_M3_PROXY_BOTH };
        for (size_t r = 0; r < 2u; ++r) {
            for (size_t m = 0; m < 2u; ++m) {
                z8_vdc_decide_session(0u, raw_types[r], &ci, proxy_modes[m],
                                      Z8_VDC_STD_PRIMARY, &d);
                assert(d.mode == expected_modes[m]);
                assert(d.block_start == 0u);
                uint32_t exp_4gb = (m == 0u) ? (cases[i].sec_exfat == 0u ? 1u : 0u)
                                             : cases[i].expect_flag;
                assert(d.need_4gb_stop == exp_4gb);
                assert(d.suppress_split == 0u);
            }
        }
    }
}

static void test_4gb_threshold_and_chunking(void) {
    /* Per-stream 4 GiB safe limit lookup aligned with stock 48 MiB / 8 MiB buffers */
    assert(z8_vdc_4gb_limit(1u, 0u) == Z8_VDC_4GB_LIMIT_H264);
    assert(z8_vdc_4gb_limit(2u, 0u) == Z8_VDC_4GB_LIMIT_H265);
    assert(z8_vdc_4gb_limit(3u, 0u) == Z8_VDC_4GB_LIMIT_H265);
    assert(z8_vdc_4gb_limit(4u, 0u) == Z8_VDC_4GB_LIMIT_PRORES422);
    assert(z8_vdc_4gb_limit(5u, 1u) == Z8_VDC_4GB_LIMIT_PROXY);
    assert(z8_vdc_4gb_limit(6u, 1u) == Z8_VDC_4GB_LIMIT_PROXY);

    /* 4 GB threshold checks */
    const uint64_t lim = Z8_VDC_4GB_LIMIT_H265;
    assert(z8_vdc_should_trigger_4gb_stop(0u, 0u, lim, lim) == 0);
    assert(z8_vdc_should_trigger_4gb_stop(1u, 0u, 0u, lim) == 0);
    assert(z8_vdc_should_trigger_4gb_stop(1u, 0u, lim, 0u) == 0);
    assert(z8_vdc_should_trigger_4gb_stop(1u, 0u, lim - 1u, lim) == 0);
    assert(z8_vdc_should_trigger_4gb_stop(1u, 0u, lim, lim) == 1);
    assert(z8_vdc_should_trigger_4gb_stop(1u, 0u, lim + 4096u, lim) == 1);
    assert(z8_vdc_should_trigger_4gb_stop(1u, 1u, lim, lim) == 0);
    assert(z8_vdc_should_trigger_4gb_stop(1u, 1u, lim + 1000000u, lim) == 0);

    /* 256 KiB proxy chunk sizing */
    assert(z8_vdc_proxy_chunk_len(0u) == 0u);
    assert(z8_vdc_proxy_chunk_len(17u) == 17u);
    assert(z8_vdc_proxy_chunk_len(262143u) == 262143u);
    assert(z8_vdc_proxy_chunk_len(262144u) == 262144u);
    assert(z8_vdc_proxy_chunk_len(262145u) == 262144u);
    assert(z8_vdc_proxy_chunk_len(600u * 1024u) == 262144u);
}


/* =========================================================================
 * Task 2: Deterministic Mock Z8VdcOps Harness & Engine Lifecycle Tests
 * ========================================================================= */

#define MOCK_BUF_CAP (1024u * 1024u)
#define MOCK_LOG_CAP 256u

enum MockEvent {
    EV_STOCK_PREPARE = 1,
    EV_STOCK_FINALIZE,
    EV_STOCK_OPEN,
    EV_STOCK_CLOSE,
    EV_STOCK_READ,
    EV_STOCK_WRITE,
    EV_STOCK_SEEK,
    EV_STOCK_FLUSH,
    EV_DCF_ALLOC,
    EV_DCF_OPEN,
    EV_DCF_CLOSE,
    EV_DCF_READ,
    EV_DCF_WRITE,
    EV_DCF_SEEK,
    EV_DCF_FLUSH,
    EV_DCF_CHECK_SIZE,
    EV_DCF_COMMIT,
    EV_DCF_DELETE_CANCEL,
    EV_DCF_RELEASE_HANDLE,
    EV_PLAYBACK_DB_REG,
    EV_TRIGGER_NORMAL_STOP
};

typedef struct {
    uint32_t rec_mode;
    int      next_stock_open_fd;
    int      raw_mode_fds; /* 1 -> return 100 on 1st stock_open, 101 on 2nd */
    int      stock_open_calls;
    int      stock_close_calls;
    int      stock_read_calls;
    int      stock_write_calls;
    int      stock_seek_calls;
    int      stock_flush_calls;
    int      stock_prepare_calls;
    int      stock_finalize_calls;

    int      dcf_alloc_calls;
    int      dcf_open_calls;
    int      dcf_close_calls;
    int      dcf_read_calls;
    int      dcf_write_calls;
    int      dcf_seek_calls;
    int      dcf_flush_calls;
    int      dcf_check_size_calls;
    int      dcf_commit_calls;
    int      dcf_delete_cancel_calls;
    int      dcf_release_handle_calls;
    int      playback_db_reg_calls;
    int      normal_stop_calls;

    /* Fault injection */
    int      fail_stock_open_on_call;   /* 1-based call index to fail stock_open */
    int      fail_stock_write_on_call;  /* 1-based call index to fail stock_write */
    int      fail_stock_seek_on_call;   /* 1-based call index to fail stock_seek */
    int      fail_dcf_alloc;
    int      fail_dcf_open;
    int      fail_dcf_write_on_call;    /* 1-based call index to fail with error */
    int      partial_dcf_write_on_call; /* 1-based call index to short-write */
    uint32_t partial_dcf_write_bytes;
    int      fail_dcf_seek_on_call;     /* 1-based call index to fail */
    int      fail_dcf_commit;
    int      force_zero_check_size;
    int      calc_rem_sec_calls;
    uint32_t last_calc_proxy_stream;
    uint64_t last_calc_free_bytes;
    int      force_zero_rem_sec;

    /* State mutex tracking (Important #3 verification) */
    int      state_lock_depth;
    int      state_lock_calls;
    int      state_unlock_calls;
    int      lock_held_during_io;

    /* Recorded parameters */
    uint32_t last_alloc_pri_slot;
    uint32_t last_alloc_sec_slot;
    uint32_t last_alloc_mode;
    uint32_t assigned_sec_dcf_id;
    uint32_t deleted_dcf_id;
    uint32_t registered_dcf_id;
    uint64_t committed_size_res;
    int      sec_handle_sentinel;

    /* Recorded slice sizes for dcf_write */
    uint32_t dcf_write_lens[32];
    uint32_t dcf_write_lens_count;

    /* Event sequence log */
    uint32_t log[MOCK_LOG_CAP];
    uint32_t log_count;

    /* Primary & secondary simulated file streams (buffer + virtual offset for 4 GB tests) */
    uint8_t  pri_buf[MOCK_BUF_CAP];
    uint64_t pri_pos;
    uint64_t pri_max;

    uint8_t  pri_proxy_buf[MOCK_BUF_CAP];
    uint64_t pri_proxy_pos;
    uint64_t pri_proxy_max;

    uint8_t  sec_buf[MOCK_BUF_CAP];
    uint64_t sec_pos;
    uint64_t sec_max;
} MockHal;

static MockHal g_mock;

static void mock_log(uint32_t ev) {
    if (g_mock.state_lock_depth != 0) {
        g_mock.lock_held_during_io++;
    }
    assert(g_mock.state_lock_depth == 0); /* Deadlock invariant: never hold state_lock across I/O */
    if (g_mock.log_count < MOCK_LOG_CAP) {
        g_mock.log[g_mock.log_count++] = ev;
    }
}

static void mock_reset(void) {
    memset(&g_mock, 0, sizeof(g_mock));
    g_mock.assigned_sec_dcf_id = UINT32_C(0x20001);
    g_mock.sec_handle_sentinel = 0x5EC1;
}

static int mock_stock_prepare(void *prep_arg) {
    (void)prep_arg;
    g_mock.stock_prepare_calls++;
    mock_log(EV_STOCK_PREPARE);
    return 1;
}

static void mock_stock_finalize(void) {
    g_mock.stock_finalize_calls++;
    mock_log(EV_STOCK_FINALIZE);
}

static int mock_stock_open(const char *path, uint32_t mode) {
    (void)path;
    (void)mode;
    g_mock.stock_open_calls++;
    mock_log(EV_STOCK_OPEN);
    if (g_mock.fail_stock_open_on_call == g_mock.stock_open_calls) {
        return -1;
    }
    if (g_mock.raw_mode_fds) {
        return (g_mock.stock_open_calls == 1) ? 100 : 101;
    }
    return g_mock.next_stock_open_fd;
}

static int mock_stock_close(int fd) {
    (void)fd;
    g_mock.stock_close_calls++;
    mock_log(EV_STOCK_CLOSE);
    return 0;
}

static int mock_stock_read(int fd, void *buf, uint32_t len, uint32_t *out_n) {
    g_mock.stock_read_calls++;
    mock_log(EV_STOCK_READ);
    uint8_t *src = (fd == 101) ? g_mock.pri_proxy_buf : g_mock.pri_buf;
    uint64_t *pos = (fd == 101) ? &g_mock.pri_proxy_pos : &g_mock.pri_pos;
    uint64_t maxp = (fd == 101) ? g_mock.pri_proxy_max : g_mock.pri_max;
    uint32_t avail = (*pos < maxp) ? (uint32_t)(maxp - *pos) : 0u;
    uint32_t n = (len < avail) ? len : avail;
    if (*pos + n <= MOCK_BUF_CAP && n > 0u) {
        memcpy(buf, src + *pos, n);
    }
    *pos += n;
    if (out_n) *out_n = n;
    return 0;
}

static int mock_stock_write(int fd, const void *buf, uint32_t len, uint32_t *out_n) {
    g_mock.stock_write_calls++;
    mock_log(EV_STOCK_WRITE);
    if (g_mock.fail_stock_write_on_call == g_mock.stock_write_calls) {
        if (out_n) *out_n = 0u;
        return -1;
    }
    uint8_t *dst = (fd == 101) ? g_mock.pri_proxy_buf : g_mock.pri_buf;
    uint64_t *pos = (fd == 101) ? &g_mock.pri_proxy_pos : &g_mock.pri_pos;
    uint64_t *maxp = (fd == 101) ? &g_mock.pri_proxy_max : &g_mock.pri_max;
    if (*pos + len <= MOCK_BUF_CAP && len > 0u) {
        memcpy(dst + *pos, buf, len);
    }
    *pos += len;
    if (*pos > *maxp) *maxp = *pos;
    if (out_n) *out_n = len;
    return 0;
}

static int mock_stock_seek(int fd, int64_t off, uint32_t whence) {
    g_mock.stock_seek_calls++;
    mock_log(EV_STOCK_SEEK);
    if (g_mock.fail_stock_seek_on_call == g_mock.stock_seek_calls) {
        return -1;
    }
    uint64_t *pos = (fd == 101) ? &g_mock.pri_proxy_pos : &g_mock.pri_pos;
    uint64_t maxp = (fd == 101) ? g_mock.pri_proxy_max : g_mock.pri_max;
    int64_t target = 0;
    if (whence == 0u)      target = off;
    else if (whence == 1u) target = (int64_t)(*pos) + off;
    else if (whence == 2u) target = (int64_t)maxp + off;
    else return -1;
    if (target < 0) return -1;
    *pos = (uint64_t)target;
    return 0;
}

static int mock_stock_flush(int fd) {
    (void)fd;
    g_mock.stock_flush_calls++;
    mock_log(EV_STOCK_FLUSH);
    return 0;
}

static uint32_t mock_read_rec_mode(void) {
    return g_mock.rec_mode;
}

static int mock_dcf_dual_allocate(uint32_t primary_slot,
                                  uint32_t secondary_slot,
                                  uint32_t mode,
                                  uint32_t movie_file_type,
                                  void *prep_arg,
                                  uint32_t *out_secondary_id,
                                  void **out_secondary_handle) {
    (void)movie_file_type;
    (void)prep_arg;
    g_mock.dcf_alloc_calls++;
    mock_log(EV_DCF_ALLOC);
    g_mock.last_alloc_pri_slot = primary_slot;
    g_mock.last_alloc_sec_slot = secondary_slot;
    g_mock.last_alloc_mode = mode;
    if (g_mock.fail_dcf_alloc) {
        return -1;
    }
    if (mode == (uint32_t)Z8_VDC_M4_PROXY_OFF) {
        *out_secondary_id = 0u;
        *out_secondary_handle = NULL;
        return 0;
    }
    *out_secondary_id = g_mock.assigned_sec_dcf_id;
    *out_secondary_handle = &g_mock.sec_handle_sentinel;
    return 0;
}

static int mock_dcf_open(void **handle_slot, uint32_t flags) {
    (void)flags;
    g_mock.dcf_open_calls++;
    mock_log(EV_DCF_OPEN);
    assert(handle_slot != NULL && *handle_slot == &g_mock.sec_handle_sentinel);
    if (g_mock.fail_dcf_open) {
        return -1;
    }
    return (int)Z8_VDC_DCF_OK;
}

static int mock_dcf_close(void *handle) {
    g_mock.dcf_close_calls++;
    mock_log(EV_DCF_CLOSE);
    assert(handle == &g_mock.sec_handle_sentinel);
    return (int)Z8_VDC_DCF_OK;
}

static int mock_dcf_read(void *handle, void *buf, uint32_t len, uint32_t *out_n) {
    g_mock.dcf_read_calls++;
    mock_log(EV_DCF_READ);
    assert(handle == &g_mock.sec_handle_sentinel);
    uint32_t avail = (g_mock.sec_pos < g_mock.sec_max) ? (uint32_t)(g_mock.sec_max - g_mock.sec_pos) : 0u;
    uint32_t n = (len < avail) ? len : avail;
    if (g_mock.sec_pos + n <= MOCK_BUF_CAP && n > 0u) {
        memcpy(buf, g_mock.sec_buf + g_mock.sec_pos, n);
    }
    g_mock.sec_pos += n;
    if (out_n) *out_n = n;
    return (int)Z8_VDC_DCF_OK;
}

static int mock_dcf_write(void *handle, const void *buf, uint32_t len, uint32_t *out_n) {
    g_mock.dcf_write_calls++;
    mock_log(EV_DCF_WRITE);
    assert(handle == &g_mock.sec_handle_sentinel);
    if (g_mock.dcf_write_lens_count < 32u) {
        g_mock.dcf_write_lens[g_mock.dcf_write_lens_count++] = len;
    }
    if (g_mock.fail_dcf_write_on_call > 0 &&
        g_mock.dcf_write_calls == g_mock.fail_dcf_write_on_call) {
        if (out_n) *out_n = 0u;
        return 0x043200FF; /* non-DCF_OK error */
    }
    if (g_mock.partial_dcf_write_on_call > 0 &&
        g_mock.dcf_write_calls == g_mock.partial_dcf_write_on_call) {
        uint32_t w = (g_mock.partial_dcf_write_bytes < len) ? g_mock.partial_dcf_write_bytes : 0u;
        if (g_mock.sec_pos + w <= MOCK_BUF_CAP && w > 0u) {
            memcpy(g_mock.sec_buf + g_mock.sec_pos, buf, w);
        }
        g_mock.sec_pos += w;
        if (g_mock.sec_pos > g_mock.sec_max) g_mock.sec_max = g_mock.sec_pos;
        if (out_n) *out_n = w;
        return (int)Z8_VDC_DCF_OK;
    }
    if (g_mock.sec_pos + len <= MOCK_BUF_CAP && len > 0u) {
        memcpy(g_mock.sec_buf + g_mock.sec_pos, buf, len);
    }
    g_mock.sec_pos += len;
    if (g_mock.sec_pos > g_mock.sec_max) g_mock.sec_max = g_mock.sec_pos;
    if (out_n) *out_n = len;
    return (int)Z8_VDC_DCF_OK;
}

static int mock_dcf_seek(void *handle, int64_t off, uint32_t whence, int64_t *out_pos) {
    g_mock.dcf_seek_calls++;
    mock_log(EV_DCF_SEEK);
    assert(handle == &g_mock.sec_handle_sentinel);
    if (g_mock.fail_dcf_seek_on_call > 0 &&
        g_mock.dcf_seek_calls == g_mock.fail_dcf_seek_on_call) {
        return -1;
    }
    int64_t target = 0;
    if (whence == 0u)      target = off;
    else if (whence == 1u) target = (int64_t)g_mock.sec_pos + off;
    else if (whence == 2u) target = (int64_t)g_mock.sec_max + off;
    else return -1;
    if (target < 0) return -1;
    g_mock.sec_pos = (uint64_t)target;
    if (out_pos) *out_pos = target;
    return 0;
}

static int mock_dcf_flush(void *handle) {
    g_mock.dcf_flush_calls++;
    mock_log(EV_DCF_FLUSH);
    assert(handle == &g_mock.sec_handle_sentinel);
    return (int)Z8_VDC_DCF_OK;
}

static uint64_t mock_dcf_check_size(void *handle) {
    g_mock.dcf_check_size_calls++;
    mock_log(EV_DCF_CHECK_SIZE);
    assert(handle == &g_mock.sec_handle_sentinel);
    if (g_mock.force_zero_check_size) {
        return 0u;
    }
    return g_mock.sec_max;
}

static int mock_dcf_commit(uint64_t size_res) {
    g_mock.dcf_commit_calls++;
    mock_log(EV_DCF_COMMIT);
    g_mock.committed_size_res = size_res;
    if (g_mock.fail_dcf_commit) {
        return -5;
    }
    return 0;
}

static void mock_dcf_delete_cancel(uint32_t dcf_id) {
    g_mock.dcf_delete_cancel_calls++;
    mock_log(EV_DCF_DELETE_CANCEL);
    g_mock.deleted_dcf_id = dcf_id;
}

static void mock_dcf_release_handle(void *handle) {
    g_mock.dcf_release_handle_calls++;
    mock_log(EV_DCF_RELEASE_HANDLE);
    assert(handle == &g_mock.sec_handle_sentinel);
}

static int mock_playback_db_register(uint32_t dcf_id, const void *date_time_6b) {
    (void)date_time_6b;
    g_mock.playback_db_reg_calls++;
    mock_log(EV_PLAYBACK_DB_REG);
    g_mock.registered_dcf_id = dcf_id;
    return 0;
}

static void mock_trigger_normal_stop(void) {
    g_mock.normal_stop_calls++;
    mock_log(EV_TRIGGER_NORMAL_STOP);
}

static void mock_state_lock(void) {
    assert(g_mock.state_lock_depth == 0); /* Non-recursive mutex */
    g_mock.state_lock_depth++;
    g_mock.state_lock_calls++;
}

static void mock_state_unlock(void) {
    assert(g_mock.state_lock_depth == 1); /* Balanced unlock */
    g_mock.state_lock_depth--;
    g_mock.state_unlock_calls++;
}

static uint32_t mock_calc_remaining_sec(void *prep_arg,
                                        uint32_t proxy_stream,
                                        uint64_t free_bytes,
                                        uint32_t cluster_size,
                                        uint32_t is_exfat) {
    (void)prep_arg;
    (void)cluster_size;
    (void)is_exfat;
    g_mock.calc_rem_sec_calls++;
    g_mock.last_calc_proxy_stream = proxy_stream;
    g_mock.last_calc_free_bytes = free_bytes;
    if (g_mock.force_zero_rem_sec || free_bytes == 0u) {
        return 0u;
    }
    /* Emulate realistic stock bitrate check: proxy needs >= 2 MiB, std >= 8 MiB */
    uint64_t min_1s = proxy_stream ? (UINT64_C(2) * 1024u * 1024u)
                                   : (UINT64_C(8) * 1024u * 1024u);
    return (free_bytes >= min_1s) ? (uint32_t)(free_bytes / min_1s) : 0u;
}

static const Z8VdcOps g_mock_ops = {
    .stock_prepare        = mock_stock_prepare,
    .stock_finalize       = mock_stock_finalize,
    .stock_open           = mock_stock_open,
    .stock_close          = mock_stock_close,
    .stock_read           = mock_stock_read,
    .stock_write          = mock_stock_write,
    .stock_seek           = mock_stock_seek,
    .stock_flush          = mock_stock_flush,
    .read_rec_mode        = mock_read_rec_mode,
    .dcf_dual_allocate    = mock_dcf_dual_allocate,
    .dcf_open             = mock_dcf_open,
    .dcf_close            = mock_dcf_close,
    .dcf_read             = mock_dcf_read,
    .dcf_write            = mock_dcf_write,
    .dcf_seek             = mock_dcf_seek,
    .dcf_flush            = mock_dcf_flush,
    .dcf_check_size       = mock_dcf_check_size,
    .dcf_commit           = mock_dcf_commit,
    .dcf_delete_cancel    = mock_dcf_delete_cancel,
    .dcf_release_handle   = mock_dcf_release_handle,
    .playback_db_register = mock_playback_db_register,
    .trigger_normal_stop  = mock_trigger_normal_stop,
    .state_lock           = mock_state_lock,
    .state_unlock         = mock_state_unlock,
    .calc_remaining_sec   = mock_calc_remaining_sec
};

static int find_event_index(uint32_t ev) {
    for (uint32_t i = 0; i < g_mock.log_count; ++i) {
        if (g_mock.log[i] == ev) return (int)i;
    }
    return -1;
}

static void fill_pattern(uint8_t *buf, uint32_t len, uint8_t seed) {
    for (uint32_t i = 0; i < len; ++i) {
        buf[i] = (uint8_t)((seed + (i * 31u) + (i >> 8)) & 0xFFu);
    }
}

static void test_engine_m0_passthrough(void) {
    mock_reset();
    Z8VideoDualState st;
    memset(&st, 0, sizeof(st));
    st.magic = Z8_VDC_MAGIC;
    st.version = Z8_VDC_VERSION;
    st.raw_proxy_mode = Z8_VDC_PROXY_PRIMARY;
    st.std_video_mode = Z8_VDC_STD_PRIMARY;

    Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
    uint32_t file_count = 1u;
    assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &file_count) == 1);
    assert(st.session.active == 0u);
    assert(g_mock.stock_prepare_calls == 1);
    assert(g_mock.dcf_alloc_calls == 0);

    int fd = z8_vdc_open_impl(&st, &g_mock_ops, "DSC_0001.MOV", 1u);
    assert(fd == 0);

    uint8_t payload[64];
    fill_pattern(payload, sizeof(payload), 0x11u);
    uint32_t out_n = 0u;
    assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, payload, sizeof(payload), &out_n) == 0);
    assert(out_n == sizeof(payload));
    assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd, 0, 0u) == 0);

    uint8_t rbuf[64];
    assert(z8_vdc_read_impl(&st, &g_mock_ops, fd, rbuf, sizeof(rbuf), &out_n) == 0);
    assert(out_n == sizeof(payload));
    assert(memcmp(rbuf, payload, sizeof(payload)) == 0);

    assert(z8_vdc_flush_impl(&st, &g_mock_ops, fd) == 0);
    assert(z8_vdc_close_impl(&st, &g_mock_ops, fd) == 0);

    uint8_t dt[6] = { 26, 12, 26, 12, 0, 0 };
    z8_vdc_finalize_impl(&st, &g_mock_ops, dt);

    assert(g_mock.stock_open_calls == 1);
    assert(g_mock.stock_write_calls == 1);
    assert(g_mock.stock_seek_calls == 1);
    assert(g_mock.stock_read_calls == 1);
    assert(g_mock.stock_flush_calls == 1);
    assert(g_mock.stock_close_calls == 1);
    assert(g_mock.stock_finalize_calls == 1);
    assert(g_mock.dcf_open_calls == 0);
    assert(g_mock.dcf_write_calls == 0);
    assert(g_mock.playback_db_reg_calls == 0);
}

static void test_engine_m1_std_both_happy_path(void) {
    mock_reset();
    Z8VideoDualState st;
    memset(&st, 0, sizeof(st));
    st.magic = Z8_VDC_MAGIC;
    st.version = Z8_VDC_VERSION;
    st.std_video_mode = Z8_VDC_STD_BOTH;

    Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
    uint32_t file_count = 8u;
    assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &file_count) == 1);
    assert(st.session.active == 1u);
    assert(st.session.mode == Z8_VDC_M1_STD_BOTH);
    assert(st.session.suppress_split == 0u);
    assert(file_count == 1u); /* M1 unconditionally forces single-segment count */
    assert(st.session.sec_dcf_type == 5u); /* H.265 10-bit MOV -> DCF type 5 */
    assert(g_mock.dcf_alloc_calls == 1);
    assert(g_mock.stock_prepare_calls == 0);

    int fd = z8_vdc_open_impl(&st, &g_mock_ops, "DSC_0002.MOV", 1u);
    assert(fd == 0);
    assert(g_mock.stock_open_calls == 1);
    assert(g_mock.dcf_open_calls == 1);

    uint8_t header[128], body[256], patch[16], tail[64];
    fill_pattern(header, sizeof(header), 0x20u);
    fill_pattern(body, sizeof(body), 0x40u);
    fill_pattern(patch, sizeof(patch), 0xA5u);
    fill_pattern(tail, sizeof(tail), 0x77u);

    uint32_t out_n = 0u;
    assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, header, sizeof(header), &out_n) == 0);
    assert(out_n == sizeof(header));
    assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, body, sizeof(body), &out_n) == 0);
    assert(out_n == sizeof(body));

    /* Test SEEK_SET, SEEK_CUR, SEEK_END */
    assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd, 16, 0u) == 0);
    assert(st.session.sec_cur_pos == 16u);
    assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, patch, sizeof(patch), &out_n) == 0);
    assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd, -16, 1u) == 0);
    assert(st.session.sec_cur_pos == 16u);

    /* Read comes from primary only (no double-read) */
    uint8_t rbuf[16];
    assert(z8_vdc_read_impl(&st, &g_mock_ops, fd, rbuf, sizeof(rbuf), &out_n) == 0);
    assert(out_n == sizeof(rbuf));
    assert(memcmp(rbuf, patch, sizeof(rbuf)) == 0);
    assert(g_mock.dcf_read_calls == 0);

    assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd, 0, 2u) == 0);
    assert(st.session.sec_cur_pos == sizeof(header) + sizeof(body));
    assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, tail, sizeof(tail), &out_n) == 0);

    assert(z8_vdc_flush_impl(&st, &g_mock_ops, fd) == 0);
    assert(z8_vdc_close_impl(&st, &g_mock_ops, fd) == 0);

    uint64_t expected_len = sizeof(header) + sizeof(body) + sizeof(tail);
    assert(g_mock.pri_max == expected_len);
    assert(g_mock.sec_max == expected_len);
    assert(memcmp(g_mock.pri_buf, g_mock.sec_buf, (size_t)expected_len) == 0);

    uint8_t dt[6] = { 26, 12, 26, 12, 1, 2 };
    z8_vdc_finalize_impl(&st, &g_mock_ops, dt);

    assert(g_mock.dcf_check_size_calls == 1);
    assert(g_mock.dcf_commit_calls == 1);
    assert(g_mock.committed_size_res == expected_len);
    assert(g_mock.dcf_release_handle_calls == 1);
    assert(g_mock.playback_db_reg_calls == 1);
    assert(g_mock.registered_dcf_id == g_mock.assigned_sec_dcf_id);
    assert(g_mock.stock_finalize_calls == 1);
    assert(find_event_index(EV_PLAYBACK_DB_REG) >= 0);
    assert(find_event_index(EV_STOCK_FINALIZE) >= 0);
    assert(find_event_index(EV_PLAYBACK_DB_REG) < find_event_index(EV_STOCK_FINALIZE));
    assert(st.diag_sessions_ok == 1u);
    assert(st.session.active == 0u);
}

static void test_engine_m2_proxy_secondary_only(void) {
    mock_reset();
    g_mock.raw_mode_fds = 1;
    Z8VideoDualState st;
    memset(&st, 0, sizeof(st));
    st.magic = Z8_VDC_MAGIC;
    st.version = Z8_VDC_VERSION;
    st.raw_proxy_mode = Z8_VDC_PROXY_SECONDARY;

    Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
    uint32_t file_count = 1u;
    assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 6u, &ci, &file_count) == 1);
    assert(st.session.mode == Z8_VDC_M2_PROXY_SUB_ONLY);

    /* Open Main RAW (fd = 100) then Proxy (fd = 101) */
    int fd_raw = z8_vdc_open_impl(&st, &g_mock_ops, "DSC_0003.NEV", 1u);
    assert(fd_raw == 100);
    assert(g_mock.stock_open_calls == 1);
    assert(g_mock.dcf_open_calls == 0);

    int fd_proxy = z8_vdc_open_impl(&st, &g_mock_ops, "DSC_0003.MP4", 1u);
    assert(fd_proxy == 101);
    assert(g_mock.stock_open_calls == 1); /* Proxy NOT opened on primary */
    assert(g_mock.dcf_open_calls == 1);

    /* Write RAW to fd = 100 -> primary only */
    static uint8_t raw_data[4096];
    static uint8_t proxy_data[600u * 1024u];
    fill_pattern(raw_data, sizeof(raw_data), 0x33u);
    fill_pattern(proxy_data, sizeof(proxy_data), 0x88u);

    uint32_t out_n = 0u;
    assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_raw, raw_data, sizeof(raw_data), &out_n) == 0);
    assert(out_n == sizeof(raw_data));
    assert(g_mock.stock_write_calls == 1);
    assert(g_mock.dcf_write_calls == 0);

    /* Write 600 KiB proxy to fd = 101 -> secondary only, 256+256+88 KiB slices */
    assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_proxy, proxy_data, sizeof(proxy_data), &out_n) == 0);
    assert(out_n == sizeof(proxy_data));
    assert(g_mock.stock_write_calls == 1); /* Still 1: no primary proxy writes */
    assert(g_mock.dcf_write_calls == 3);
    assert(g_mock.dcf_write_lens[0] == 262144u);
    assert(g_mock.dcf_write_lens[1] == 262144u);
    assert(g_mock.dcf_write_lens[2] == 600u * 1024u - 524288u);

    /* Seek and read on fd = 101 hit secondary DCF only */
    assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd_proxy, 0, 0u) == 0);
    assert(g_mock.stock_seek_calls == 0);
    assert(g_mock.dcf_seek_calls == 1);

    uint8_t check[32];
    assert(z8_vdc_read_impl(&st, &g_mock_ops, fd_proxy, check, sizeof(check), &out_n) == 0);
    assert(out_n == sizeof(check));
    assert(memcmp(check, proxy_data, sizeof(check)) == 0);
    assert(g_mock.stock_read_calls == 0);
    assert(g_mock.dcf_read_calls == 1);

    assert(z8_vdc_flush_impl(&st, &g_mock_ops, fd_raw) == 0);
    assert(z8_vdc_flush_impl(&st, &g_mock_ops, fd_proxy) == 0);
    assert(z8_vdc_close_impl(&st, &g_mock_ops, fd_raw) == 0);
    assert(z8_vdc_close_impl(&st, &g_mock_ops, fd_proxy) == 0);
    assert(g_mock.stock_flush_calls == 1);
    assert(g_mock.dcf_flush_calls == 1);
    assert(g_mock.stock_close_calls == 1);
    assert(g_mock.dcf_close_calls == 1);

    assert(memcmp(g_mock.pri_buf, raw_data, sizeof(raw_data)) == 0);
    assert(memcmp(g_mock.sec_buf, proxy_data, sizeof(proxy_data)) == 0);

    uint8_t dt[6] = { 26, 12, 26, 12, 2, 0 };
    z8_vdc_finalize_impl(&st, &g_mock_ops, dt);
    assert(g_mock.playback_db_reg_calls == 1);
    assert(find_event_index(EV_PLAYBACK_DB_REG) < find_event_index(EV_STOCK_FINALIZE));
}

static void test_engine_m3_proxy_both_chunking_and_slice_error(void) {
    static uint8_t big_proxy[600u * 1024u];
    uint8_t small_proxy[17];
    fill_pattern(big_proxy, sizeof(big_proxy), 0x51u);
    fill_pattern(small_proxy, sizeof(small_proxy), 0xC3u);

    /* Subtest A: Happy chunking (600 KiB -> 256+256+88 KiB, plus 17 B) */
    {
        mock_reset();
        g_mock.raw_mode_fds = 1;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.raw_proxy_mode = Z8_VDC_PROXY_BOTH;

        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 6u, &ci, &fc) == 1);
        assert(st.session.mode == Z8_VDC_M3_PROXY_BOTH);

        int fd_raw = z8_vdc_open_impl(&st, &g_mock_ops, "DSC_0004.NEV", 1u);
        int fd_proxy = z8_vdc_open_impl(&st, &g_mock_ops, "DSC_0004.MP4", 1u);
        assert(fd_raw == 100 && fd_proxy == 101);
        assert(g_mock.stock_open_calls == 2);
        assert(g_mock.dcf_open_calls == 1);

        uint32_t out_n = 0u;
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_proxy, big_proxy, sizeof(big_proxy), &out_n) == 0);
        assert(out_n == sizeof(big_proxy));
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_proxy, small_proxy, sizeof(small_proxy), &out_n) == 0);
        assert(out_n == sizeof(small_proxy));

        assert(g_mock.dcf_write_calls == 4);
        assert(g_mock.dcf_write_lens[0] == 262144u);
        assert(g_mock.dcf_write_lens[1] == 262144u);
        assert(g_mock.dcf_write_lens[2] == 600u * 1024u - 524288u);
        assert(g_mock.dcf_write_lens[3] == 17u);

        uint64_t total = sizeof(big_proxy) + sizeof(small_proxy);
        assert(g_mock.pri_proxy_max == total);
        assert(g_mock.sec_max == total);
        assert(memcmp(g_mock.pri_proxy_buf, g_mock.sec_buf, (size_t)total) == 0);

        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd_raw) == 0);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd_proxy) == 0);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
        assert(g_mock.playback_db_reg_calls == 1);
    }

    /* Subtest B: Error on slice 2 aborts slice 3 immediately */
    {
        mock_reset();
        g_mock.raw_mode_fds = 1;
        g_mock.fail_dcf_write_on_call = 2;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.raw_proxy_mode = Z8_VDC_PROXY_BOTH;

        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 6u, &ci, &fc) == 1);
        assert(z8_vdc_open_impl(&st, &g_mock_ops, "R.NEV", 1u) == 100);
        assert(z8_vdc_open_impl(&st, &g_mock_ops, "P.MP4", 1u) == 101);

        uint32_t out_n = 0u;
        assert(z8_vdc_write_impl(&st, &g_mock_ops, 101, big_proxy, sizeof(big_proxy), &out_n) == -1);
        assert(g_mock.dcf_write_calls == 2); /* Slice 3 NOT attempted */
        assert(st.session.secondary_failed == 1u);
    }

    /* Subtest C: Partial write (out_n < slice) on slice 2 aborts slice 3 immediately */
    {
        mock_reset();
        g_mock.raw_mode_fds = 1;
        g_mock.partial_dcf_write_on_call = 2;
        g_mock.partial_dcf_write_bytes = 4096u;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.raw_proxy_mode = Z8_VDC_PROXY_BOTH;

        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 6u, &ci, &fc) == 1);
        assert(z8_vdc_open_impl(&st, &g_mock_ops, "R.NEV", 1u) == 100);
        assert(z8_vdc_open_impl(&st, &g_mock_ops, "P.MP4", 1u) == 101);

        uint32_t out_n = 0u;
        assert(z8_vdc_write_impl(&st, &g_mock_ops, 101, big_proxy, sizeof(big_proxy), &out_n) == -1);
        assert(g_mock.dcf_write_calls == 2); /* Slice 3 NOT attempted */
        assert(st.session.secondary_failed == 1u);
        assert(st.session.sec_bytes_written == 262144u + 4096u);
    }
}

static void test_engine_m4_proxy_off_null_sink(void) {
    mock_reset();
    g_mock.raw_mode_fds = 1;
    Z8VideoDualState st;
    memset(&st, 0, sizeof(st));
    st.magic = Z8_VDC_MAGIC;
    st.version = Z8_VDC_VERSION;
    st.raw_proxy_mode = Z8_VDC_PROXY_OFF;

    Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_ABSENT, 0u);
    uint32_t fc = 1u;
    assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 5u, &ci, &fc) == 1);
    assert(st.session.mode == Z8_VDC_M4_PROXY_OFF);
    assert(st.session.virtual_null_fd == 1u);
    assert(st.session.sec_dcf_id == 0u);
    assert(st.session.sec_dcf_handle == 0u);
    assert(g_mock.stock_prepare_calls == 0); /* Must not call stock_prepare (would leak proxy MP4) */
    assert(g_mock.dcf_alloc_calls == 1);
    assert(g_mock.last_alloc_mode == Z8_VDC_M4_PROXY_OFF);

    int fd_raw = z8_vdc_open_impl(&st, &g_mock_ops, "DSC_0005.MOV", 1u);
    assert(fd_raw == 100);
    assert(g_mock.stock_open_calls == 1);

    int fd_proxy = z8_vdc_open_impl(&st, &g_mock_ops, "DSC_0005.MP4", 1u);
    assert(fd_proxy == 101);
    assert(g_mock.stock_open_calls == 1); /* No stock call for proxy */
    assert(g_mock.dcf_open_calls == 0);

    uint8_t raw_buf[128], proxy_buf[256], rbuf[32];
    fill_pattern(raw_buf, sizeof(raw_buf), 0x19u);
    fill_pattern(proxy_buf, sizeof(proxy_buf), 0x72u);

    uint32_t out_n = 0u;
    /* Main RAW writes to primary normally */
    assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_raw, raw_buf, sizeof(raw_buf), &out_n) == 0);
    assert(out_n == sizeof(raw_buf));
    assert(g_mock.stock_write_calls == 1);

    /* Proxy null sink: write, seek, read, flush, close succeed with 0 stock/DCF calls */
    assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_proxy, proxy_buf, sizeof(proxy_buf), &out_n) == 0);
    assert(out_n == sizeof(proxy_buf));
    assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd_proxy, 0, 0u) == 0);
    out_n = 99u;
    assert(z8_vdc_read_impl(&st, &g_mock_ops, fd_proxy, rbuf, sizeof(rbuf), &out_n) == 0);
    assert(out_n == 0u);
    assert(z8_vdc_flush_impl(&st, &g_mock_ops, fd_proxy) == 0);
    assert(z8_vdc_close_impl(&st, &g_mock_ops, fd_proxy) == 0);

    assert(g_mock.stock_write_calls == 1);
    assert(g_mock.stock_seek_calls == 0);
    assert(g_mock.stock_read_calls == 0);
    assert(g_mock.stock_flush_calls == 0);
    assert(g_mock.stock_close_calls == 0);
    assert(g_mock.dcf_write_calls == 0);
    assert(g_mock.dcf_close_calls == 0);

    assert(z8_vdc_flush_impl(&st, &g_mock_ops, fd_raw) == 0);
    assert(z8_vdc_close_impl(&st, &g_mock_ops, fd_raw) == 0);
    assert(memcmp(g_mock.pri_buf, raw_buf, sizeof(raw_buf)) == 0);

    z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
    assert(g_mock.stock_finalize_calls == 1);
    assert(g_mock.playback_db_reg_calls == 0);
    assert(g_mock.dcf_delete_cancel_calls == 0);
    assert(st.diag_sessions_ok == 1u);

    /* M4 allocation failure must fail prepare cleanly and increment diag_blocked_starts */
    mock_reset();
    g_mock.fail_dcf_alloc = 1;
    uint32_t prev_blocked = st.diag_blocked_starts;
    assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 5u, &ci, &fc) == 0);
    assert(st.session.active == 0u);
    assert(st.diag_blocked_starts == prev_blocked + 1u);
    assert(g_mock.stock_prepare_calls == 0);
    assert(g_mock.dcf_alloc_calls == 1);
    assert(g_mock.last_alloc_mode == Z8_VDC_M4_PROXY_OFF);
}

static void test_engine_write_error_and_partial_cleanup(void) {
    uint8_t blk[128];
    fill_pattern(blk, sizeof(blk), 0x61u);

    /* Case 1: Secondary write error mid-recording */
    {
        mock_reset();
        g_mock.fail_dcf_write_on_call = 2;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.std_video_mode = Z8_VDC_STD_BOTH;
        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 1);
        int fd = z8_vdc_open_impl(&st, &g_mock_ops, "M1.MOV", 1u);
        assert(fd == 0);

        uint32_t out_n = 0u;
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, blk, sizeof(blk), &out_n) == 0);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, blk, sizeof(blk), &out_n) == -1);
        assert(st.session.secondary_failed == 1u);

        /* vdc_close still flushes and closes healthy primary */
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd) == -1);
        assert(g_mock.stock_flush_calls == 1);
        assert(g_mock.stock_close_calls == 1);
        assert(g_mock.dcf_close_calls == 1);

        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
        assert(g_mock.dcf_release_handle_calls == 1);
        assert(g_mock.dcf_commit_calls == 0);
        assert(g_mock.playback_db_reg_calls == 0);
        assert(g_mock.dcf_delete_cancel_calls == 0);
        assert(g_mock.stock_finalize_calls == 1);
    }

    /* Case 2: Secondary partial write (written < len) mid-recording */
    {
        mock_reset();
        g_mock.partial_dcf_write_on_call = 2;
        g_mock.partial_dcf_write_bytes = 32u;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.std_video_mode = Z8_VDC_STD_BOTH;
        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 1);
        int fd = z8_vdc_open_impl(&st, &g_mock_ops, "M1.MOV", 1u);
        uint32_t out_n = 0u;
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, blk, sizeof(blk), &out_n) == 0);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, blk, sizeof(blk), &out_n) == -1);
        assert(st.session.secondary_failed == 1u);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd) == -1);
        assert(g_mock.stock_flush_calls == 1);
        assert(g_mock.stock_close_calls == 1);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
        assert(g_mock.dcf_release_handle_calls == 1);
        assert(g_mock.playback_db_reg_calls == 0);
        assert(g_mock.stock_finalize_calls == 1);
    }

    /* Case 3: Secondary seek failure mid-recording */
    {
        mock_reset();
        g_mock.fail_dcf_seek_on_call = 1;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.std_video_mode = Z8_VDC_STD_BOTH;
        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 1);
        int fd = z8_vdc_open_impl(&st, &g_mock_ops, "M1.MOV", 1u);
        uint32_t out_n = 0u;
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, blk, sizeof(blk), &out_n) == 0);
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd, 0, 0u) == -1);
        assert(st.session.secondary_failed == 1u);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd) == -1);
        assert(g_mock.stock_flush_calls == 1);
        assert(g_mock.stock_close_calls == 1);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
        assert(g_mock.dcf_release_handle_calls == 1);
        assert(g_mock.playback_db_reg_calls == 0);
        assert(g_mock.stock_finalize_calls == 1);
    }

    /* Case 4: Secondary fails at open -> closes primary, finalize calls dcf_delete_cancel */
    {
        mock_reset();
        g_mock.fail_dcf_open = 1;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.std_video_mode = Z8_VDC_STD_BOTH;
        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 1);
        assert(z8_vdc_open_impl(&st, &g_mock_ops, "M1.MOV", 1u) == -1);
        assert(g_mock.stock_close_calls == 1);
        assert(st.session.secondary_failed == 1u);

        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
        assert(g_mock.dcf_delete_cancel_calls == 1);
        assert(g_mock.dcf_release_handle_calls == 1);
        assert(find_event_index(EV_DCF_DELETE_CANCEL) < find_event_index(EV_DCF_RELEASE_HANDLE));
        assert(g_mock.deleted_dcf_id == g_mock.assigned_sec_dcf_id);
        assert(g_mock.playback_db_reg_calls == 0);
        assert(g_mock.stock_finalize_calls == 1);
    }

    /* Case 5: Secondary opened & closed with 0 bytes written -> finalize calls dcf_delete_cancel + dcf_release_handle */
    {
        mock_reset();
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.std_video_mode = Z8_VDC_STD_BOTH;
        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 1);
        int fd = z8_vdc_open_impl(&st, &g_mock_ops, "M1.MOV", 1u);
        assert(fd == 0);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd) == 0);

        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
        assert(g_mock.dcf_delete_cancel_calls == 1);
        assert(g_mock.dcf_release_handle_calls == 1);
        assert(find_event_index(EV_DCF_DELETE_CANCEL) < find_event_index(EV_DCF_RELEASE_HANDLE));
        assert(g_mock.deleted_dcf_id == g_mock.assigned_sec_dcf_id);
        assert(g_mock.playback_db_reg_calls == 0);
        assert(g_mock.stock_finalize_calls == 1);
    }
}

static void test_engine_fat32_4gb_stop_both_orientations(void) {
    struct {
        uint32_t pri_exfat;
        uint32_t sec_exfat;
    } orientations[] = {
        { 1u, 0u }, /* primary exFAT, secondary FAT32 */
        { 0u, 1u }  /* primary FAT32, secondary exFAT (Review Focus #1) */
    };

    static uint8_t chunk[4096];
    fill_pattern(chunk, sizeof(chunk), 0x42u);

    for (size_t i = 0; i < 2u; ++i) {
        mock_reset();
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.std_video_mode = Z8_VDC_STD_BOTH;

        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, orientations[i].pri_exfat,
                                      Z8_VDC_CARD_READY, orientations[i].sec_exfat);
        uint32_t file_count = 8u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &file_count) == 1);
        assert(file_count == 1u); /* Stock 8-segment split suppressed */
        assert(st.session.need_4gb_stop == 1u);
        assert(st.session.suppress_split == 1u);

        int fd = z8_vdc_open_impl(&st, &g_mock_ops, "FAT32.MOV", 1u);
        assert(fd == 0);

        /* M1 H.265 10-bit (type 3) uses Z8_VDC_4GB_LIMIT_H265 (4 GiB - 128 MiB) */
        assert(st.session.sec_4gb_limit == Z8_VDC_4GB_LIMIT_H265);
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd, (int64_t)(Z8_VDC_4GB_LIMIT_H265 - 4096u), 0u) == 0);

        /* Write 4095 B -> still 1 B below threshold */
        uint32_t out_n = 0u;
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, chunk, 4095u, &out_n) == 0);
        assert(out_n == 4095u);
        assert(st.session.sec_max_pos == Z8_VDC_4GB_LIMIT_H265 - 1u);
        assert(g_mock.normal_stop_calls == 0);

        /* Write 1 B -> hits Z8_VDC_4GB_LIMIT_H265 -> triggers normal stop ONCE, returns 0 */
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, chunk, 1u, &out_n) == 0);
        assert(out_n == 1u);
        assert(st.session.sec_max_pos == Z8_VDC_4GB_LIMIT_H265);
        assert(st.session.stop_4gb_triggered == 1u);
        assert(g_mock.normal_stop_calls == 1);
        assert(st.diag_4gb_stops == 1u);

        /* Additional write past 0xFF000000 does not re-trigger */
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, chunk, 4096u, &out_n) == 0);
        assert(g_mock.normal_stop_calls == 1);

        /* Seek back to 0 to write moov atom -> succeeds and does not re-trigger */
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd, 0, 0u) == 0);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, chunk, 512u, &out_n) == 0);
        assert(g_mock.normal_stop_calls == 1);

        assert(z8_vdc_flush_impl(&st, &g_mock_ops, fd) == 0);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd) == 0);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
        assert(g_mock.playback_db_reg_calls == 1);
        assert(find_event_index(EV_PLAYBACK_DB_REG) < find_event_index(EV_STOCK_FINALIZE));
    }
}

static void test_engine_timelapse_and_stale_state_reset(void) {
    /* Review Focus #2: Time-lapse forces M0 even with locked FAT32 secondary */
    {
        mock_reset();
        g_mock.rec_mode = 1u;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.std_video_mode = Z8_VDC_STD_BOTH;

        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, 2u /* locked */, 0u);
        uint32_t fc = 8u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 1);
        assert(st.session.active == 0u);
        assert(st.session.mode == Z8_VDC_M0_PASSTHROUGH);
        assert(fc == 8u); /* Untouched */
        assert(g_mock.stock_prepare_calls == 1);
        assert(g_mock.dcf_alloc_calls == 0);
        assert(st.diag_blocked_starts == 0u);
    }

    /* Normal recording with locked secondary blocks start */
    {
        mock_reset();
        g_mock.rec_mode = 0u;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.std_video_mode = Z8_VDC_STD_BOTH;

        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, 2u /* locked */, 1u);
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 0);
        assert(st.diag_blocked_starts == 1u);
        assert(g_mock.stock_prepare_calls == 0);
        assert(g_mock.dcf_alloc_calls == 0);
    }

    /* Review Focus #5: Stale state reset after failed/4GB clip & uninitialized magic */
    {
        mock_reset();
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        /* Simulate uninitialized DRAM magic + dirty stale session fields */
        st.magic = 0u;
        st.raw_proxy_mode = Z8_VDC_PROXY_BOTH;
        st.std_video_mode = Z8_VDC_STD_BOTH;
        st.diag_sessions_ok = 7u;
        st.diag_secondary_errors = 3u;
        st.diag_4gb_stops = 2u;
        st.session.active = 1u;
        st.session.secondary_failed = 1u;
        st.session.primary_failed = 1u;
        st.session.stop_4gb_triggered = 1u;
        st.session.sec_open = 1u;
        st.session.sec_closed = 1u;
        st.session.virtual_null_fd = 1u;
        st.session.sec_cur_pos = UINT64_C(0xFF100000);
        st.session.sec_max_pos = UINT64_C(0xFF100000);
        st.session.sec_bytes_written = 12345u;
        st.session.sec_dcf_handle = (uintptr_t)0xDEADBEEFu;

        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 1);

        /* Magic initialized, config & diag counters preserved, all stale session fields cleared */
        assert(st.magic == Z8_VDC_MAGIC);
        assert(st.version == Z8_VDC_VERSION);
        assert(st.raw_proxy_mode == Z8_VDC_PROXY_BOTH);
        assert(st.std_video_mode == Z8_VDC_STD_BOTH);
        assert(st.diag_sessions_ok == 7u);
        assert(st.diag_secondary_errors == 3u);
        assert(st.diag_4gb_stops == 2u);
        assert(st.session.secondary_failed == 0u);
        assert(st.session.primary_failed == 0u);
        assert(st.session.stop_4gb_triggered == 0u);
        assert(st.session.sec_open == 0u);
        assert(st.session.sec_closed == 0u);
        assert(st.session.virtual_null_fd == 0u);
        assert(st.session.sec_cur_pos == 0u);
        assert(st.session.sec_max_pos == 0u);
        assert(st.session.sec_bytes_written == 0u);

        /* New clip records cleanly end-to-end */
        int fd = z8_vdc_open_impl(&st, &g_mock_ops, "FRESH.MOV", 1u);
        assert(fd == 0);
        uint8_t data[32];
        fill_pattern(data, sizeof(data), 0x99u);
        uint32_t out_n = 0u;
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, data, sizeof(data), &out_n) == 0);
        assert(z8_vdc_flush_impl(&st, &g_mock_ops, fd) == 0);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd) == 0);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
        assert(st.diag_sessions_ok == 8u);
    }

    /* Back-to-back: real 4 GB-stopped clip followed immediately by a fresh clip */
    {
        mock_reset();
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.std_video_mode = Z8_VDC_STD_BOTH;

        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 0u);
        uint32_t fc = 8u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 1);
        int fd = z8_vdc_open_impl(&st, &g_mock_ops, "CLIP1.MOV", 1u);
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd, (int64_t)Z8_VDC_4GB_SAFE_LIMIT, 0u) == 0);
        uint8_t b[16];
        fill_pattern(b, sizeof(b), 0xAAu);
        uint32_t out_n = 0u;
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, b, sizeof(b), &out_n) == 0);
        assert(st.session.stop_4gb_triggered == 1u);
        assert(st.diag_4gb_stops == 1u);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd) == 0);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);

        /* Start clip 2 on same state: 4 GB trigger must be fresh and diag_4gb_stops preserved */
        mock_reset();
        fc = 8u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 1);
        assert(st.session.stop_4gb_triggered == 0u);
        assert(st.diag_4gb_stops == 1u);
        assert(st.diag_sessions_ok == 1u);
        fd = z8_vdc_open_impl(&st, &g_mock_ops, "CLIP2.MOV", 1u);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, b, sizeof(b), &out_n) == 0);
        assert(g_mock.normal_stop_calls == 0);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd) == 0);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
        assert(st.diag_sessions_ok == 2u);
    }
}


static void test_engine_m2_m3_primary_fat32_raw_4gb_stop(void) {
    /* Primary FAT32 RAW is capped synchronously by stock CProResFileService
     * (0x40727a94 at 0xFFFFF000), so our hook does NOT post async 4 GiB stop
     * for fd = 100 and NEVER overwrites caller's io_file_count (remains 2). */
    const uint32_t proxy_modes[2] = { Z8_VDC_PROXY_SECONDARY, Z8_VDC_PROXY_BOTH };
    const uint32_t expected_smodes[2] = { Z8_VDC_M2_PROXY_SUB_ONLY, Z8_VDC_M3_PROXY_BOTH };
    static uint8_t chunk[4096];
    fill_pattern(chunk, sizeof(chunk), 0x5Au);

    for (size_t i = 0; i < 2u; ++i) {
        mock_reset();
        g_mock.raw_mode_fds = 1;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.raw_proxy_mode = proxy_modes[i];

        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 0u, Z8_VDC_CARD_READY, 1u);
        uint32_t file_count = 2u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 6u, &ci, &file_count) == 1);
        assert(st.session.mode == expected_smodes[i]);
        assert(file_count == 2u); /* Item 1.3: M2/M3 preserve stock file_count = 2 */
        assert(st.session.suppress_split == 0u);
        assert(st.session.need_4gb_stop == ((i == 0u) ? 0u : 1u));
        assert(st.session.sec_4gb_limit == Z8_VDC_4GB_LIMIT_PROXY);

        int fd_raw = z8_vdc_open_impl(&st, &g_mock_ops, "RAW.NEV", 1u);
        int fd_proxy = z8_vdc_open_impl(&st, &g_mock_ops, "RAW.MP4", 1u);
        assert(fd_raw == 100 && fd_proxy == 101);

        /* Primary RAW (fd = 100) does not trigger async 4 GiB stop (stock 0x40727a94 handles it) */
        uint32_t out_n = 0u;
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd_raw, (int64_t)Z8_VDC_4GB_LIMIT_PROXY, 0u) == 0);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_raw, chunk, sizeof(chunk), &out_n) == 0);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_proxy, chunk, sizeof(chunk), &out_n) == 0);
        assert(g_mock.normal_stop_calls == 0);

        assert(z8_vdc_flush_impl(&st, &g_mock_ops, fd_raw) == 0);
        assert(z8_vdc_flush_impl(&st, &g_mock_ops, fd_proxy) == 0);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd_raw) == 0);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd_proxy) == 0);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
        assert(g_mock.playback_db_reg_calls == 1);
    }
}

static void test_engine_m2_m3_primary_exfat_secondary_fat32_4gb(void) {
    /* Real-world Z8 pairing: Primary exFAT CFexpress + Secondary 32 GB FAT32 SD.
     * Primary RAW (fd = 100) crossing 4 GiB must NOT trigger 4 GiB stop;
     * Secondary Proxy (fd = 101) reaching 0xFF000000 MUST trigger single-shot stop. */
    const uint32_t proxy_modes[2] = { Z8_VDC_PROXY_SECONDARY, Z8_VDC_PROXY_BOTH };
    const uint32_t expected_smodes[2] = { Z8_VDC_M2_PROXY_SUB_ONLY, Z8_VDC_M3_PROXY_BOTH };
    const uint32_t raw_types[2] = { 5u, 6u };
    static uint8_t chunk[4096];
    fill_pattern(chunk, sizeof(chunk), 0x6Bu);

    for (size_t i = 0; i < 2u; ++i) {
        mock_reset();
        g_mock.raw_mode_fds = 1;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.raw_proxy_mode = proxy_modes[i];

        /* Primary is exFAT (1), Secondary is FAT32 (0) */
        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 0u);
        uint32_t file_count = 2u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, raw_types[i], &ci, &file_count) == 1);
        assert(st.session.mode == expected_smodes[i]);
        assert(file_count == 2u); /* Item 1.3: M2/M3 preserve stock file_count = 2 */
        assert(st.session.need_4gb_stop == 1u);
        assert(st.session.suppress_split == 0u);
        assert(st.session.sec_4gb_limit == Z8_VDC_4GB_LIMIT_PROXY);
        assert(st.session.sec_dcf_type == 7u);

        int fd_raw = z8_vdc_open_impl(&st, &g_mock_ops, "RAW.NEV", 1u);
        int fd_proxy = z8_vdc_open_impl(&st, &g_mock_ops, "RAW.MP4", 1u);
        assert(fd_raw == 100 && fd_proxy == 101);

        /* Primary RAW (fd = 100) seeks & writes well past 4 GiB -> NO stop */
        uint32_t out_n = 0u;
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd_raw, (int64_t)UINT64_C(0x100000000), 0u) == 0);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_raw, chunk, sizeof(chunk), &out_n) == 0);
        assert(out_n == sizeof(chunk));
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd_raw, (int64_t)UINT64_C(0x180000000), 0u) == 0);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_raw, chunk, sizeof(chunk), &out_n) == 0);
        assert(g_mock.normal_stop_calls == 0);
        assert(st.session.stop_4gb_triggered == 0u);
        assert(st.diag_4gb_stops == 0u);

        /* Secondary Proxy (fd = 101) approaches then crosses Z8_VDC_4GB_LIMIT_PROXY -> single-shot stop */
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd_proxy, (int64_t)(Z8_VDC_4GB_LIMIT_PROXY - 4096u), 0u) == 0);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_proxy, chunk, 4095u, &out_n) == 0);
        assert(out_n == 4095u);
        assert(g_mock.normal_stop_calls == 0);
        assert(st.session.stop_4gb_triggered == 0u);

        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_proxy, chunk, 1u, &out_n) == 0);
        assert(out_n == 1u);
        assert(st.session.stop_4gb_triggered == 1u);
        assert(g_mock.normal_stop_calls == 1);
        assert(st.diag_4gb_stops == 1u);

        /* Subsequent writes on both streams do not re-trigger */
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_proxy, chunk, 512u, &out_n) == 0);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_raw, chunk, 512u, &out_n) == 0);
        assert(g_mock.normal_stop_calls == 1);
        assert(st.diag_4gb_stops == 1u);

        assert(z8_vdc_flush_impl(&st, &g_mock_ops, fd_raw) == 0);
        assert(z8_vdc_flush_impl(&st, &g_mock_ops, fd_proxy) == 0);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd_raw) == 0);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd_proxy) == 0);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
        assert(g_mock.playback_db_reg_calls == 1);
    }
}

static void test_engine_m2_vs_m3_primary_fat32_proxy_4gb(void) {
    /* Primary=FAT32 + Secondary=exFAT:
     * - M2: Proxy (fd = 101) writes ONLY to Secondary exFAT -> crossing 4 GiB must NOT stop.
     * - M3: Proxy (fd = 101) mirrors to Primary FAT32 + Secondary exFAT -> 0xFF000000 MUST stop. */
    static uint8_t chunk[4096];
    fill_pattern(chunk, sizeof(chunk), 0x7Cu);
    uint32_t out_n = 0u;

    /* M2: Proxy on Secondary exFAT crosses 4 GiB without stopping */
    {
        mock_reset();
        g_mock.raw_mode_fds = 1;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.raw_proxy_mode = Z8_VDC_PROXY_SECONDARY;

        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 0u, Z8_VDC_CARD_READY, 1u);
        uint32_t file_count = 2u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 6u, &ci, &file_count) == 1);
        assert(st.session.mode == Z8_VDC_M2_PROXY_SUB_ONLY);
        assert(file_count == 2u);
        assert(st.session.need_4gb_stop == 0u);

        int fd_raw = z8_vdc_open_impl(&st, &g_mock_ops, "RAW.NEV", 1u);
        int fd_proxy = z8_vdc_open_impl(&st, &g_mock_ops, "RAW.MP4", 1u);
        assert(fd_raw == 100 && fd_proxy == 101);

        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd_proxy, (int64_t)UINT64_C(0x100000000), 0u) == 0);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_proxy, chunk, sizeof(chunk), &out_n) == 0);
        assert(out_n == sizeof(chunk));
        assert(g_mock.normal_stop_calls == 0);
        assert(st.session.stop_4gb_triggered == 0u);
        assert(st.diag_4gb_stops == 0u);

        assert(z8_vdc_flush_impl(&st, &g_mock_ops, fd_raw) == 0);
        assert(z8_vdc_flush_impl(&st, &g_mock_ops, fd_proxy) == 0);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd_raw) == 0);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd_proxy) == 0);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
    }

    /* M3: Proxy mirrors to Primary FAT32 -> crossing 0xFF000000 triggers single-shot stop */
    {
        mock_reset();
        g_mock.raw_mode_fds = 1;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.raw_proxy_mode = Z8_VDC_PROXY_BOTH;

        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 0u, Z8_VDC_CARD_READY, 1u);
        uint32_t file_count = 8u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 6u, &ci, &file_count) == 1);
        assert(st.session.mode == Z8_VDC_M3_PROXY_BOTH);
        assert(st.session.need_4gb_stop == 1u);

        int fd_raw = z8_vdc_open_impl(&st, &g_mock_ops, "RAW.NEV", 1u);
        int fd_proxy = z8_vdc_open_impl(&st, &g_mock_ops, "RAW.MP4", 1u);
        assert(fd_raw == 100 && fd_proxy == 101);

        /* Keep Primary RAW small while Proxy hits Z8_VDC_4GB_LIMIT_PROXY */
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_raw, chunk, sizeof(chunk), &out_n) == 0);
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd_proxy, (int64_t)(Z8_VDC_4GB_LIMIT_PROXY - 4096u), 0u) == 0);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_proxy, chunk, 4095u, &out_n) == 0);
        assert(g_mock.normal_stop_calls == 0);

        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_proxy, chunk, 1u, &out_n) == 0);
        assert(st.session.stop_4gb_triggered == 1u);
        assert(g_mock.normal_stop_calls == 1);
        assert(st.diag_4gb_stops == 1u);

        /* Also verify M1 H.264 MP4 maps sec_dcf_type -> 7u */
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd_raw) == 0);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd_proxy) == 0);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
    }

    /* M1 H.264 (movie_file_type = 1) maps sec_dcf_type -> 7u; ProRes 422 (4) -> 5u */
    {
        mock_reset();
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.std_video_mode = Z8_VDC_STD_BOTH;
        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
        uint32_t file_count = 8u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 1u, &ci, &file_count) == 1);
        assert(file_count == 1u);
        assert(st.session.sec_dcf_type == 7u);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);

        file_count = 8u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 4u, &ci, &file_count) == 1);
        assert(file_count == 1u);
        assert(st.session.sec_dcf_type == 5u);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
    }
}

static void test_engine_read_syncs_secondary_offset(void) {
    uint8_t init_data[128], patch1[16], patch2[16], rbuf[24];
    fill_pattern(init_data, sizeof(init_data), 0x10u);
    fill_pattern(patch1, sizeof(patch1), 0xB1u);
    fill_pattern(patch2, sizeof(patch2), 0xC2u);

    /* Case 1: M1 (main video fd = 0) */
    {
        mock_reset();
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.std_video_mode = Z8_VDC_STD_BOTH;
        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 1);
        int fd = z8_vdc_open_impl(&st, &g_mock_ops, "SYNC.MOV", 1u);
        assert(fd == 0);

        uint32_t out_n = 0u;
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, init_data, sizeof(init_data), &out_n) == 0);
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd, 16, 0u) == 0);

        /* Read 24 B from primary only -> secondary cursor must also advance to 40 */
        assert(z8_vdc_read_impl(&st, &g_mock_ops, fd, rbuf, sizeof(rbuf), &out_n) == 0);
        assert(out_n == sizeof(rbuf));
        assert(g_mock.dcf_read_calls == 0);
        assert(g_mock.pri_pos == 40u);
        assert(g_mock.sec_pos == 40u);
        assert(st.session.sec_cur_pos == 40u);

        /* Write immediately after read -> both cards write at offset 40 */
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, patch1, sizeof(patch1), &out_n) == 0);
        /* SEEK_CUR +8 -> offset 64 on both cards, then write */
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd, 8, 1u) == 0);
        assert(g_mock.pri_pos == 64u && g_mock.sec_pos == 64u);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, patch2, sizeof(patch2), &out_n) == 0);

        assert(memcmp(g_mock.pri_buf, g_mock.sec_buf, sizeof(init_data)) == 0);
        assert(memcmp(g_mock.sec_buf + 40u, patch1, sizeof(patch1)) == 0);
        assert(memcmp(g_mock.sec_buf + 64u, patch2, sizeof(patch2)) == 0);

        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd) == 0);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
    }

    /* Case 2: M3 (proxy fd = 101) */
    {
        mock_reset();
        g_mock.raw_mode_fds = 1;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.raw_proxy_mode = Z8_VDC_PROXY_BOTH;
        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 6u, &ci, &fc) == 1);
        int fd_raw = z8_vdc_open_impl(&st, &g_mock_ops, "SYNC.NEV", 1u);
        int fd_proxy = z8_vdc_open_impl(&st, &g_mock_ops, "SYNC.MP4", 1u);
        assert(fd_raw == 100 && fd_proxy == 101);

        uint32_t out_n = 0u;
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_proxy, init_data, sizeof(init_data), &out_n) == 0);
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd_proxy, 16, 0u) == 0);
        assert(z8_vdc_read_impl(&st, &g_mock_ops, fd_proxy, rbuf, sizeof(rbuf), &out_n) == 0);
        assert(out_n == sizeof(rbuf));
        assert(g_mock.dcf_read_calls == 0);
        assert(g_mock.pri_proxy_pos == 40u && g_mock.sec_pos == 40u);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_proxy, patch1, sizeof(patch1), &out_n) == 0);
        assert(memcmp(g_mock.pri_proxy_buf, g_mock.sec_buf, sizeof(init_data)) == 0);

        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd_raw) == 0);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd_proxy) == 0);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
    }
}

static void test_engine_finalize_commit_failure(void) {
    mock_reset();
    g_mock.fail_dcf_commit = 1;
    Z8VideoDualState st;
    memset(&st, 0, sizeof(st));
    st.magic = Z8_VDC_MAGIC;
    st.version = Z8_VDC_VERSION;
    st.std_video_mode = Z8_VDC_STD_BOTH;

    Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
    uint32_t fc = 1u;
    assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 1);
    int fd = z8_vdc_open_impl(&st, &g_mock_ops, "CMTFAIL.MOV", 1u);
    assert(fd == 0);

    uint8_t payload[64];
    fill_pattern(payload, sizeof(payload), 0x3Eu);
    uint32_t out_n = 0u;
    assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, payload, sizeof(payload), &out_n) == 0);
    assert(z8_vdc_flush_impl(&st, &g_mock_ops, fd) == 0);
    assert(z8_vdc_close_impl(&st, &g_mock_ops, fd) == 0);

    z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
    assert(g_mock.dcf_check_size_calls == 1);
    assert(g_mock.dcf_commit_calls == 1);
    assert(g_mock.dcf_delete_cancel_calls == 1);  /* Uncommitted entry cancelled */
    assert(g_mock.deleted_dcf_id == g_mock.assigned_sec_dcf_id);
    assert(g_mock.dcf_release_handle_calls == 1); /* Handle still released */
    assert(find_event_index(EV_DCF_DELETE_CANCEL) < find_event_index(EV_DCF_RELEASE_HANDLE));
    assert(g_mock.playback_db_reg_calls == 0);    /* Must NOT register failed commit */
    assert(g_mock.stock_finalize_calls == 1);     /* Primary still finalized */
    assert(st.diag_sessions_ok == 0u);
    assert(st.diag_secondary_errors == 1u);
    assert(st.diag_last_error == (uint32_t)(-5));

    /* Case 2: dcf_check_size returns 0 -> skips commit, cancels entry, releases handle */
    mock_reset();
    g_mock.force_zero_check_size = 1;
    memset(&st, 0, sizeof(st));
    st.magic = Z8_VDC_MAGIC;
    st.version = Z8_VDC_VERSION;
    st.std_video_mode = Z8_VDC_STD_BOTH;
    assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 1);
    fd = z8_vdc_open_impl(&st, &g_mock_ops, "ZSIZE.MOV", 1u);
    assert(fd == 0);
    assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, payload, sizeof(payload), &out_n) == 0);
    assert(z8_vdc_close_impl(&st, &g_mock_ops, fd) == 0);

    z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
    assert(g_mock.dcf_check_size_calls == 1);
    assert(g_mock.dcf_commit_calls == 0);
    assert(g_mock.dcf_delete_cancel_calls == 1);
    assert(g_mock.deleted_dcf_id == g_mock.assigned_sec_dcf_id);
    assert(g_mock.dcf_release_handle_calls == 1);
    assert(find_event_index(EV_DCF_DELETE_CANCEL) < find_event_index(EV_DCF_RELEASE_HANDLE));
    assert(g_mock.playback_db_reg_calls == 0);
    assert(g_mock.stock_finalize_calls == 1);
    assert(st.diag_sessions_ok == 0u);
    assert(st.diag_secondary_errors == 1u);
    assert(st.diag_last_error == Z8_VDC_ERR_SEC_STATE);
}

static void test_engine_state_lock_balance_and_null_ops(void) {
    /* Case 1: Full M3 RAW+Proxy FAT32 4 GB stop + M1 error path with state_lock/unlock */
    {
        mock_reset();
        g_mock.raw_mode_fds = 1;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.raw_proxy_mode = Z8_VDC_PROXY_BOTH;

        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 0u, Z8_VDC_CARD_READY, 1u);
        uint32_t fc = 2u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 6u, &ci, &fc) == 1);
        int fd_raw = z8_vdc_open_impl(&st, &g_mock_ops, "LOCK_RAW.NEV", 1u);
        int fd_prx = z8_vdc_open_impl(&st, &g_mock_ops, "LOCK_PRX.MP4", 1u);
        assert(fd_raw == 100 && fd_prx == 101);

        uint8_t blk[256];
        fill_pattern(blk, sizeof(blk), 0x4Cu);
        uint32_t out_n = 0u;
        /* Push Proxy stream over 4 GB threshold via seek + write */
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd_prx, (int64_t)(Z8_VDC_4GB_LIMIT_PROXY - 64u), 0u) == 0);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_prx, blk, 128u, &out_n) == 0);
        assert(g_mock.normal_stop_calls == 1);
        /* Subsequent proxy & RAW writes after stop already triggered must not re-fire stop */
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_prx, blk, 128u, &out_n) == 0);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_raw, blk, 128u, &out_n) == 0);
        assert(g_mock.normal_stop_calls == 1);
        assert(z8_vdc_flush_impl(&st, &g_mock_ops, fd_raw) == 0);
        assert(z8_vdc_flush_impl(&st, &g_mock_ops, fd_prx) == 0);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd_raw) == 0);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd_prx) == 0);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);

        assert(g_mock.state_lock_calls > 0);
        assert(g_mock.state_lock_calls == g_mock.state_unlock_calls);
        assert(g_mock.state_lock_depth == 0);
        assert(g_mock.lock_held_during_io == 0);
    }

    /* Case 2: NULL state_lock / state_unlock hooks work cleanly */
    {
        mock_reset();
        Z8VdcOps ops_no_lock = g_mock_ops;
        ops_no_lock.state_lock = NULL;
        ops_no_lock.state_unlock = NULL;

        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.std_video_mode = Z8_VDC_STD_BOTH;
        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &ops_no_lock, NULL, 3u, &ci, &fc) == 1);
        int fd = z8_vdc_open_impl(&st, &ops_no_lock, "NOLOCK.MOV", 1u);
        assert(fd == 0);
        uint8_t blk[64];
        fill_pattern(blk, sizeof(blk), 0x5Au);
        uint32_t out_n = 0u;
        assert(z8_vdc_write_impl(&st, &ops_no_lock, fd, blk, sizeof(blk), &out_n) == 0);
        assert(z8_vdc_close_impl(&st, &ops_no_lock, fd) == 0);
        z8_vdc_finalize_impl(&st, &ops_no_lock, NULL);
        assert(g_mock.state_lock_calls == 0);
        assert(g_mock.state_unlock_calls == 0);
        assert(st.diag_sessions_ok == 1u);
    }
}

static void test_engine_open_guards_fail_fast_and_no_double_open(void) {
    Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);

    /* Case 1: M1 retry after failed dcf_open fails fast without re-attempting dcf_open */
    {
        mock_reset();
        g_mock.fail_dcf_open = 1;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.std_video_mode = Z8_VDC_STD_BOTH;
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 1);
        assert(z8_vdc_open_impl(&st, &g_mock_ops, "M1.MOV", 1u) == -1);
        assert(g_mock.dcf_open_calls == 1);
        assert(g_mock.stock_open_calls == 1);
        assert(g_mock.stock_close_calls == 1);

        /* Retry after clearing fault must fail fast without touching stock or DCF */
        g_mock.fail_dcf_open = 0;
        assert(z8_vdc_open_impl(&st, &g_mock_ops, "M1.MOV", 1u) == -1);
        assert(g_mock.dcf_open_calls == 1);
        assert(g_mock.stock_open_calls == 1);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
    }

    /* Case 2: M2 third open does not re-invoke dcf_open on already-open handle */
    {
        mock_reset();
        g_mock.raw_mode_fds = 1;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.raw_proxy_mode = Z8_VDC_PROXY_SECONDARY;
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 6u, &ci, &fc) == 1);
        assert(z8_vdc_open_impl(&st, &g_mock_ops, "R.NEV", 1u) == 100);
        assert(z8_vdc_open_impl(&st, &g_mock_ops, "P.MP4", 1u) == 101);
        assert(g_mock.dcf_open_calls == 1);

        /* Third open must fail fast without calling dcf_open again */
        assert(z8_vdc_open_impl(&st, &g_mock_ops, "EXTRA.MP4", 1u) == -1);
        assert(g_mock.dcf_open_calls == 1);
        assert(st.session.sec_open == 1u);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, 100) == 0);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, 101) == 0);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
    }

    /* Case 3: M3 duplicate proxy open (when sec_open == 1) and retry after failure */
    {
        mock_reset();
        g_mock.raw_mode_fds = 1;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.raw_proxy_mode = Z8_VDC_PROXY_BOTH;
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 6u, &ci, &fc) == 1);
        assert(z8_vdc_open_impl(&st, &g_mock_ops, "R.NEV", 1u) == 100);
        assert(z8_vdc_open_impl(&st, &g_mock_ops, "P.MP4", 1u) == 101);
        assert(g_mock.dcf_open_calls == 1);

        /* Duplicate open returning fd = 101 must not call dcf_open again */
        assert(z8_vdc_open_impl(&st, &g_mock_ops, "P2.MP4", 1u) == -1);
        assert(g_mock.dcf_open_calls == 1);
        assert(g_mock.stock_close_calls == 1); /* Closed duplicate primary fd */
        assert(z8_vdc_close_impl(&st, &g_mock_ops, 100) == 0);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, 101) == 0);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
    }

    /* Case 4: M3 retry after failed dcf_open fails fast */
    {
        mock_reset();
        g_mock.raw_mode_fds = 1;
        g_mock.fail_dcf_open = 1;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.raw_proxy_mode = Z8_VDC_PROXY_BOTH;
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 6u, &ci, &fc) == 1);
        assert(z8_vdc_open_impl(&st, &g_mock_ops, "R.NEV", 1u) == 100);
        assert(z8_vdc_open_impl(&st, &g_mock_ops, "P.MP4", 1u) == -1);
        assert(g_mock.dcf_open_calls == 1);

        g_mock.fail_dcf_open = 0;
        assert(z8_vdc_open_impl(&st, &g_mock_ops, "P.MP4", 1u) == -1);
        assert(g_mock.dcf_open_calls == 1);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
    }
}

/* ============================================================================
 * Task 3: Persistent Global Configuration (ExtVideoDualCfg) & Mirror Sync
 * ============================================================================ */

static void test_vdc_cfg_encode_decode_roundtrip(void) {
    assert(sizeof(ExtVideoDualCfg) == EXT_VDC_CFG_BYTES);
    assert(EXT_VDC_CFG_BYTES == 32u);
    assert(EXT_VDC_CFG_MAGIC == Z8_VDC_MAGIC);
    assert(!ext_vdc_cfg_valid(NULL));

    /* All valid (raw_proxy_mode 0..3, std_video_mode 0..1) combinations round-trip */
    uint32_t seq = 1u;
    for (uint8_t rp = 0u; rp <= 3u; ++rp) {
        for (uint8_t sv = 0u; sv <= 1u; ++sv) {
            ExtVideoDualCfg cfg;
            memset(&cfg, 0xAA, sizeof(cfg));
            cfg.raw_proxy_mode = rp;
            cfg.std_video_mode = sv;
            ext_vdc_cfg_finalize(&cfg, seq);

            assert(cfg.magic == EXT_VDC_CFG_MAGIC);
            assert(cfg.version == EXT_VDC_CFG_VERSION);
            assert(cfg.bytes == EXT_VDC_CFG_BYTES);
            assert(cfg.seq == seq);
            assert(cfg.raw_proxy_mode == rp);
            assert(cfg.std_video_mode == sv);
            for (size_t i = 0u; i < sizeof(cfg.reserved); ++i) {
                assert(cfg.reserved[i] == 0u);
            }
            assert(ext_vdc_cfg_valid(&cfg) == 1);

            /* Flipping any single byte in the 32-byte record must fail validation */
            for (size_t b = 0u; b < sizeof(cfg); ++b) {
                ExtVideoDualCfg corrupt = cfg;
                ((uint8_t *)&corrupt)[b] ^= 0x01u;
                assert(ext_vdc_cfg_valid(&corrupt) == 0);
            }
            ++seq;
        }
    }

    /* Out-of-range raw_proxy_mode = 4 fails validation even with matching CRC */
    {
        ExtVideoDualCfg bad;
        memset(&bad, 0, sizeof(bad));
        ext_vdc_cfg_finalize(&bad, 10u);
        bad.raw_proxy_mode = 4u;
        bad.crc32 = ext_crc32_ieee((const uint8_t *)&bad, offsetof(ExtVideoDualCfg, crc32));
        assert(ext_vdc_cfg_valid(&bad) == 0);
    }

    /* Out-of-range std_video_mode = 2 fails validation even with matching CRC */
    {
        ExtVideoDualCfg bad;
        memset(&bad, 0, sizeof(bad));
        ext_vdc_cfg_finalize(&bad, 11u);
        bad.std_video_mode = 2u;
        bad.crc32 = ext_crc32_ieee((const uint8_t *)&bad, offsetof(ExtVideoDualCfg, crc32));
        assert(ext_vdc_cfg_valid(&bad) == 0);
    }

    /* Non-zero reserved byte fails validation even with matching CRC */
    {
        ExtVideoDualCfg bad;
        memset(&bad, 0, sizeof(bad));
        ext_vdc_cfg_finalize(&bad, 12u);
        bad.reserved[5] = 1u;
        bad.crc32 = ext_crc32_ieee((const uint8_t *)&bad, offsetof(ExtVideoDualCfg, crc32));
        assert(ext_vdc_cfg_valid(&bad) == 0);
    }

    /* Finalize clamps out-of-range fields to 0 */
    {
        ExtVideoDualCfg clamped;
        memset(&clamped, 0, sizeof(clamped));
        clamped.raw_proxy_mode = 99u;
        clamped.std_video_mode = 7u;
        ext_vdc_cfg_finalize(&clamped, 42u);
        assert(clamped.raw_proxy_mode == Z8_VDC_PROXY_PRIMARY);
        assert(clamped.std_video_mode == Z8_VDC_STD_PRIMARY);
        assert(ext_vdc_cfg_valid(&clamped) == 1);
    }

    /* NULL pointer guard in ext_vdc_cfg_finalize */
    ext_vdc_cfg_finalize(NULL, 1u);
}

static void test_vdc_cfg_default_and_mirror_sync(void) {
    /* Cold-boot zeroed state: snapshot defaults to (0, 0) */
    memset(&z8_vdc_host_state, 0, sizeof(z8_vdc_host_state));
    ExtSnapshot snap;
    memset(&snap, 0xFF, sizeof(snap));
    ext_cfg_snapshot_vdc_host(&snap);
    assert(snap.vdc_raw_proxy == Z8_VDC_PROXY_PRIMARY);
    assert(snap.vdc_std_video == Z8_VDC_STD_PRIMARY);

    /* Setting valid (2, 1) syncs both DRAM mirror (with magic/version) and snapshot */
    ext_cfg_set_vdc_host(Z8_VDC_PROXY_BOTH, Z8_VDC_STD_BOTH);
    assert(z8_vdc_host_state.magic == Z8_VDC_MAGIC);
    assert(z8_vdc_host_state.version == Z8_VDC_VERSION);
    assert(z8_vdc_host_state.raw_proxy_mode == Z8_VDC_PROXY_BOTH);
    assert(z8_vdc_host_state.std_video_mode == Z8_VDC_STD_BOTH);

    ext_cfg_snapshot_vdc_host(&snap);
    assert(snap.vdc_raw_proxy == Z8_VDC_PROXY_BOTH);
    assert(snap.vdc_std_video == Z8_VDC_STD_BOTH);

    /* Setting valid (3, 0) updates cleanly */
    ext_cfg_set_vdc_host(Z8_VDC_PROXY_OFF, Z8_VDC_STD_PRIMARY);
    assert(z8_vdc_host_state.raw_proxy_mode == Z8_VDC_PROXY_OFF);
    assert(z8_vdc_host_state.std_video_mode == Z8_VDC_STD_PRIMARY);
    ext_cfg_snapshot_vdc_host(&snap);
    assert(snap.vdc_raw_proxy == Z8_VDC_PROXY_OFF);
    assert(snap.vdc_std_video == Z8_VDC_STD_PRIMARY);

    /* Out-of-range (99, 99) clamps safely to (0, 0) */
    ext_cfg_set_vdc_host(99u, 99u);
    assert(z8_vdc_host_state.magic == Z8_VDC_MAGIC);
    assert(z8_vdc_host_state.raw_proxy_mode == Z8_VDC_PROXY_PRIMARY);
    assert(z8_vdc_host_state.std_video_mode == Z8_VDC_STD_PRIMARY);
    ext_cfg_snapshot_vdc_host(&snap);
    assert(snap.vdc_raw_proxy == Z8_VDC_PROXY_PRIMARY);
    assert(snap.vdc_std_video == Z8_VDC_STD_PRIMARY);

    /* Partial out-of-range clamps only the invalid field */
    ext_cfg_set_vdc_host(4u, 1u);
    assert(z8_vdc_host_state.raw_proxy_mode == Z8_VDC_PROXY_PRIMARY);
    assert(z8_vdc_host_state.std_video_mode == Z8_VDC_STD_BOTH);
    ext_cfg_set_vdc_host(3u, 2u);
    assert(z8_vdc_host_state.raw_proxy_mode == Z8_VDC_PROXY_OFF);
    assert(z8_vdc_host_state.std_video_mode == Z8_VDC_STD_PRIMARY);
}

/* Item 1.1: Stock 0x40729f18 secondary-slot space & DCF dir-full pre-check */
static void test_engine_secondary_space_and_dir_full_block(void) {
    /* 1. free_bytes == 0 blocks M1 before stock_prepare / dcf_dual_allocate */
    {
        mock_reset();
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.std_video_mode = Z8_VDC_STD_BOTH;
        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
        ci.slot[1].free_bytes = 0u;
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 0);
        assert(g_mock.stock_prepare_calls == 0);
        assert(g_mock.dcf_alloc_calls == 0);
        assert(st.diag_blocked_starts == 1u);
        assert(st.diag_last_error == Z8_VDC_ERR_SEC_SPACE);
    }

    /* 2. max_flag == 0 (DCF directory full) blocks M2 before allocation */
    {
        mock_reset();
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.raw_proxy_mode = Z8_VDC_PROXY_SECONDARY;
        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
        ci.slot[1].max_flag = 0u;
        uint32_t fc = 2u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 6u, &ci, &fc) == 0);
        assert(g_mock.stock_prepare_calls == 0);
        assert(g_mock.dcf_alloc_calls == 0);
        assert(st.diag_blocked_starts == 1u);
        assert(st.diag_last_error == Z8_VDC_ERR_SEC_SPACE);
    }

    /* 3. calc_remaining_sec == 0 blocks M1 (passes proxy_stream = 0) & M3 (passes proxy_stream = 1) */
    {
        mock_reset();
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.std_video_mode = Z8_VDC_STD_BOTH;
        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
        ci.slot[1].free_bytes = UINT64_C(4) * 1024u * 1024u; /* < 8 MiB M1 1s floor in mock */
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 0);
        assert(g_mock.calc_rem_sec_calls == 1);
        assert(g_mock.last_calc_proxy_stream == 0u);
        assert(g_mock.dcf_alloc_calls == 0);
        assert(st.diag_last_error == Z8_VDC_ERR_SEC_SPACE);

        /* Same 4 MiB IS enough for M3 proxy (proxy_stream = 1, 2 MiB floor in mock) */
        mock_reset();
        st.raw_proxy_mode = Z8_VDC_PROXY_BOTH;
        fc = 2u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 6u, &ci, &fc) == 1);
        assert(g_mock.calc_rem_sec_calls == 1);
        assert(g_mock.last_calc_proxy_stream == 1u);
        assert(g_mock.dcf_alloc_calls == 1);
        assert(fc == 2u);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
    }

    /* 4. Secondary physically ABSENT with free_bytes == 0 & max_flag == 0 still falls back to M0 */
    {
        mock_reset();
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.std_video_mode = Z8_VDC_STD_BOTH;
        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_ABSENT, 0u);
        ci.slot[1].free_bytes = 0u;
        ci.slot[1].max_flag = 0u;
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 1);
        assert(g_mock.stock_prepare_calls == 1);
        assert(g_mock.dcf_alloc_calls == 0);
        assert(st.diag_blocked_starts == 0u);
        assert(st.diag_fallback_absent == 1u);
    }
}

/* Items 1.2 + 3.2: Healthy-card rescue mode on single-card write failure (both directions)
 * plus primary open/seek/write fault injection and both-cards-failed abort. */
static void test_engine_rescue_mode_and_primary_faults(void) {
    uint8_t blk[128], mdat_hdr[16], ftyp_hdr[24], moov_tail[64];
    fill_pattern(blk, sizeof(blk), 0x31u);
    fill_pattern(mdat_hdr, sizeof(mdat_hdr), 0x41u);
    fill_pattern(ftyp_hdr, sizeof(ftyp_hdr), 0x51u);
    fill_pattern(moov_tail, sizeof(moov_tail), 0x61u);

    /* Case A: M1 Secondary write fails -> pre-seek(0) streaming write & non-zero seek blocked ->
     * seek(0) enters rescue -> healthy Primary receives mdat + ftyp + moov + flush -> close returns -1 */
    {
        mock_reset();
        g_mock.fail_dcf_write_on_call = 2;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.std_video_mode = Z8_VDC_STD_BOTH;
        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 0u);
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 1);
        int fd = z8_vdc_open_impl(&st, &g_mock_ops, "RESCUE_PRI.MOV", 1u);
        assert(fd == 0);

        uint32_t out_n = 0u;
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, blk, sizeof(blk), &out_n) == 0);
        /* 2nd write: primary succeeds (128 B), secondary fails -> returns -1, out_n == pri_written */
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, blk, sizeof(blk), &out_n) == -1);
        assert(out_n == sizeof(blk));
        assert(st.session.primary_failed == 0u);
        assert(st.session.secondary_failed == 1u);
        assert(st.session.rescue == 0u);

        int pri_w_before = g_mock.stock_write_calls;
        int sec_w_before = g_mock.dcf_write_calls;
        int sec_s_before = g_mock.dcf_seek_calls;

        /* Before seek(0), any streaming write or non-zero seek MUST fail (Spec 2.1) */
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, blk, sizeof(blk), &out_n) == -1);
        assert(out_n == 0u);
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd, 4096, 0u) == -1);
        assert(st.session.rescue == 0u);
        assert(g_mock.stock_write_calls == pri_w_before);

        /* Stock teardown step 1 (0x40cf279c): seek(fd, 0, SEEK_SET) enters rescue on healthy Primary */
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd, 0, 0u) == 0);
        assert(st.session.rescue == 1u);
        assert(g_mock.stock_seek_calls == 1);
        assert(g_mock.dcf_seek_calls == sec_s_before);

        /* Write mdat header -> goes ONLY to Primary */
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, mdat_hdr, sizeof(mdat_hdr), &out_n) == 0);
        assert(out_n == sizeof(mdat_hdr));
        assert(g_mock.stock_write_calls == pri_w_before + 1);
        assert(g_mock.dcf_write_calls == sec_w_before);

        /* Rescue flush -> flushes ONLY Primary, returns 0 so CProResFileService keeps fd */
        assert(z8_vdc_flush_impl(&st, &g_mock_ops, fd) == 0);
        assert(g_mock.stock_flush_calls == 1);
        assert(g_mock.dcf_flush_calls == 0);

        /* Stock teardown step 2 (0x40ceef10): seek(0) + ftyp + seek(end) + moov on Primary */
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd, 0, 0u) == 0);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, ftyp_hdr, sizeof(ftyp_hdr), &out_n) == 0);
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd, 256, 0u) == 0);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, moov_tail, sizeof(moov_tail), &out_n) == 0);
        assert(memcmp(g_mock.pri_buf, ftyp_hdr, sizeof(ftyp_hdr)) == 0);
        assert(memcmp(g_mock.pri_buf + 256, moov_tail, sizeof(moov_tail)) == 0);
        assert(g_mock.dcf_write_calls == sec_w_before);
        assert(g_mock.normal_stop_calls == 0); /* No 4 GiB re-trigger in rescue */

        /* Close still reports -1 (error status preserved) */
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd) == -1);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
        assert(g_mock.dcf_commit_calls == 0);
        assert(g_mock.playback_db_reg_calls == 0);
        assert(g_mock.stock_finalize_calls == 1);
    }

    /* Case B: M1 Primary write fails -> seek(0) enters rescue -> healthy Secondary gets trailer & commits! */
    {
        mock_reset();
        g_mock.fail_stock_write_on_call = 2;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.std_video_mode = Z8_VDC_STD_BOTH;
        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 1);
        int fd = z8_vdc_open_impl(&st, &g_mock_ops, "RESCUE_SEC.MOV", 1u);
        assert(fd == 0);

        uint32_t out_n = 0u;
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, blk, sizeof(blk), &out_n) == 0);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, blk, sizeof(blk), &out_n) == -1);
        assert(st.session.primary_failed == 1u);
        assert(st.session.secondary_failed == 0u);

        int pri_w_before = g_mock.stock_write_calls;
        int pri_s_before = g_mock.stock_seek_calls;

        /* Pre-seek(0) write fails */
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, blk, sizeof(blk), &out_n) == -1);
        /* Teardown seek(0) enters rescue -> routes to healthy Secondary */
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd, 0, 0u) == 0);
        assert(st.session.rescue == 1u);
        assert(g_mock.stock_seek_calls == pri_s_before);
        assert(g_mock.dcf_seek_calls == 1);

        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, ftyp_hdr, sizeof(ftyp_hdr), &out_n) == 0);
        assert(out_n == sizeof(ftyp_hdr));
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd, 128, 0u) == 0);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, moov_tail, sizeof(moov_tail), &out_n) == 0);
        assert(memcmp(g_mock.sec_buf, ftyp_hdr, sizeof(ftyp_hdr)) == 0);
        assert(memcmp(g_mock.sec_buf + 128, moov_tail, sizeof(moov_tail)) == 0);
        assert(g_mock.stock_write_calls == pri_w_before);

        assert(z8_vdc_flush_impl(&st, &g_mock_ops, fd) == 0);
        assert(g_mock.dcf_flush_calls == 1);
        assert(g_mock.stock_flush_calls == 0);

        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd) == -1);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
        /* Healthy secondary is committed and registered in PlaybackDB */
        assert(g_mock.dcf_commit_calls == 1);
        assert(g_mock.playback_db_reg_calls == 1);
    }

    /* Case C: Both cards fail (healthy card fails during rescue) -> immediate -1 */
    {
        mock_reset();
        g_mock.fail_dcf_write_on_call = 2;
        g_mock.fail_stock_write_on_call = 3; /* fails on rescue write */
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.std_video_mode = Z8_VDC_STD_BOTH;
        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 1);
        int fd = z8_vdc_open_impl(&st, &g_mock_ops, "BOTH_FAIL.MOV", 1u);
        uint32_t out_n = 0u;
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, blk, sizeof(blk), &out_n) == 0);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, blk, sizeof(blk), &out_n) == -1);
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd, 0, 0u) == 0);
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd, ftyp_hdr, sizeof(ftyp_hdr), &out_n) == -1);
        assert(st.session.primary_failed == 1u && st.session.secondary_failed == 1u);
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd, 0, 0u) == -1);
        assert(z8_vdc_flush_impl(&st, &g_mock_ops, fd) == -1);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd) == -1);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
    }

    /* Case D: Primary stock_open & stock_seek failures in M1/M2/M3 */
    {
        mock_reset();
        g_mock.fail_stock_open_on_call = 1;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.std_video_mode = Z8_VDC_STD_BOTH;
        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
        uint32_t fc = 1u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 1);
        assert(z8_vdc_open_impl(&st, &g_mock_ops, "FAIL.MOV", 1u) == -1);
        assert(st.session.primary_failed == 1u);
        assert(g_mock.dcf_open_calls == 0);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
        assert(g_mock.dcf_delete_cancel_calls == 1);
        assert(g_mock.dcf_release_handle_calls == 1);
    }
    {
        mock_reset();
        g_mock.raw_mode_fds = 1;
        g_mock.fail_stock_seek_on_call = 1;
        Z8VideoDualState st;
        memset(&st, 0, sizeof(st));
        st.magic = Z8_VDC_MAGIC;
        st.version = Z8_VDC_VERSION;
        st.raw_proxy_mode = Z8_VDC_PROXY_BOTH;
        Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
        uint32_t fc = 2u;
        assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 6u, &ci, &fc) == 1);
        int fd_raw = z8_vdc_open_impl(&st, &g_mock_ops, "R.NEV", 1u);
        int fd_proxy = z8_vdc_open_impl(&st, &g_mock_ops, "R.MP4", 1u);
        assert(fd_raw == 100 && fd_proxy == 101);
        /* Seek failure on primary proxy triggers primary_failed; rescue allows secondary proxy trailer */
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd_proxy, 64, 0u) == -1);
        assert(st.session.primary_failed == 1u);
        assert(z8_vdc_seek_impl(&st, &g_mock_ops, fd_proxy, 0, 0u) == 0);
        assert(st.session.rescue == 1u);
        uint32_t out_n = 0u;
        assert(z8_vdc_write_impl(&st, &g_mock_ops, fd_proxy, ftyp_hdr, sizeof(ftyp_hdr), &out_n) == 0);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd_proxy) == -1);
        assert(z8_vdc_close_impl(&st, &g_mock_ops, fd_raw) == 0);
        z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
        assert(g_mock.state_lock_calls == g_mock.state_unlock_calls);
        assert(g_mock.lock_held_during_io == 0);
    }
}

/* Item 2.2: Finalize claims sec_open under state_lock and unlocks before dcf_close/stock_finalize */
static void test_engine_finalize_claims_under_lock(void) {
    mock_reset();
    Z8VideoDualState st;
    memset(&st, 0, sizeof(st));
    st.magic = Z8_VDC_MAGIC;
    st.version = Z8_VDC_VERSION;
    st.std_video_mode = Z8_VDC_STD_BOTH;
    Z8VdcCardInfo ci = make_cards(0u, Z8_VDC_CARD_READY, 1u, Z8_VDC_CARD_READY, 1u);
    uint32_t fc = 1u;
    assert(z8_vdc_prepare_impl(&st, &g_mock_ops, NULL, 3u, &ci, &fc) == 1);
    int fd = z8_vdc_open_impl(&st, &g_mock_ops, "FINLOCK.MOV", 1u);
    assert(fd == 0);
    int locks_before = g_mock.state_lock_calls;
    /* Skip close_impl so finalize_impl must claim sec_open and close handle */
    z8_vdc_finalize_impl(&st, &g_mock_ops, NULL);
    assert(g_mock.state_lock_calls > locks_before);
    assert(g_mock.state_lock_calls == g_mock.state_unlock_calls);
    assert(g_mock.lock_held_during_io == 0);
    assert(g_mock.dcf_close_calls == 1);
    assert(g_mock.stock_finalize_calls == 1);
}

int main(void) {
    /* Task 1: Policy & ABI tests */
    test_abi_and_accessor();
    test_filetype_classification();
    test_timelapse_bypass();
    test_truth_table_both_ready();
    test_secondary_absent_silent_fallback();
    test_secondary_inserted_unusable_blocks();
    test_fat32_4gb_flag_either_card();
    test_4gb_threshold_and_chunking();

    /* Task 2: Dual-Card DCF Lifecycle & MovieFileOps Engine tests */
    test_engine_m0_passthrough();
    test_engine_m1_std_both_happy_path();
    test_engine_m2_proxy_secondary_only();
    test_engine_m3_proxy_both_chunking_and_slice_error();
    test_engine_m4_proxy_off_null_sink();
    test_engine_write_error_and_partial_cleanup();
    test_engine_fat32_4gb_stop_both_orientations();
    test_engine_timelapse_and_stale_state_reset();
    test_engine_m2_m3_primary_fat32_raw_4gb_stop();
    test_engine_m2_m3_primary_exfat_secondary_fat32_4gb();
    test_engine_m2_vs_m3_primary_fat32_proxy_4gb();
    test_engine_read_syncs_secondary_offset();
    test_engine_finalize_commit_failure();
    test_engine_state_lock_balance_and_null_ops();
    test_engine_open_guards_fail_fast_and_no_double_open();
    test_engine_secondary_space_and_dir_full_block();
    test_engine_rescue_mode_and_primary_faults();
    test_engine_finalize_claims_under_lock();

    /* Task 3: Persistent Global Configuration & Mirror Sync tests */
    test_vdc_cfg_encode_decode_roundtrip();
    test_vdc_cfg_default_and_mirror_sync();

    printf("PASS: test_video_dual_host (Task 1 policy + Task 2 engine + Task 3 cfg)\n");
    return 0;
}
