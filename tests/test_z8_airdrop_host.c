/* SPDX-License-Identifier: GPL-3.0-only
 *
 * Comprehensive Host Verification & Fault-Injection Suite for Nikon Z8 AirDrop
 * (test_z8_airdrop_host.c).
 *
 * Run via tests/test_airdrop.py. Mocked radio and memory card only.
 */
#define _DARWIN_C_SOURCE
#define _DEFAULT_SOURCE
#include "z8_airdrop_ui.h"

#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* ---- CRC-32 & Minimal Lossless PNG + PPM Writer (zero external deps) ---- */

static uint32_t host_crc32(const uint8_t *data, size_t len)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= (uint32_t)data[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

static uint32_t host_adler32(const uint8_t *data, size_t len)
{
    uint32_t s1 = 1u, s2 = 0u;
    for (size_t i = 0; i < len; ++i) {
        s1 = (s1 + data[i]) % 65521u;
        s2 = (s2 + s1) % 65521u;
    }
    return (s2 << 16) | s1;
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void write_png_chunk(FILE *fp, const char type[4], const uint8_t *data, uint32_t len)
{
    uint8_t len_be[4], crc_be[4];
    put_be32(len_be, len);
    assert(fwrite(len_be, 1, 4, fp) == 4);
    assert(fwrite(type, 1, 4, fp) == 4);
    if (len > 0u) {
        assert(fwrite(data, 1, len, fp) == len);
    }
    uint8_t *tmp = (uint8_t *)malloc((size_t)len + 4u);
    assert(tmp != NULL);
    memcpy(tmp, type, 4u);
    if (len > 0u) memcpy(tmp + 4u, data, len);
    uint32_t crc = host_crc32(tmp, (size_t)len + 4u);
    free(tmp);
    put_be32(crc_be, crc);
    assert(fwrite(crc_be, 1, 4, fp) == 4);
}

static void save_rgba_png_and_ppm(const char *png_path,
                                  const char *ppm_path,
                                  const uint8_t *rgba,
                                  uint32_t w,
                                  uint32_t h)
{
    /* Write PPM (P6) */
    if (ppm_path) {
        FILE *fppm = fopen(ppm_path, "wb");
        assert(fppm != NULL);
        fprintf(fppm, "P6\n%u %u\n255\n", w, h);
        for (uint32_t i = 0; i < w * h; ++i) {
            uint8_t rgb[3] = { rgba[i * 4u + 0u], rgba[i * 4u + 1u], rgba[i * 4u + 2u] };
            assert(fwrite(rgb, 1, 3, fppm) == 3);
        }
        fclose(fppm);
    }

    /* Write RFC 2083 PNG using valid zlib stored DEFLATE blocks */
    FILE *fp = fopen(png_path, "wb");
    assert(fp != NULL);
    static const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    assert(fwrite(sig, 1, 8, fp) == 8);

    uint8_t ihdr[13];
    put_be32(ihdr + 0, w);
    put_be32(ihdr + 4, h);
    ihdr[8]  = 8; /* bit depth */
    ihdr[9]  = 6; /* RGBA */
    ihdr[10] = 0;
    ihdr[11] = 0;
    ihdr[12] = 0;
    write_png_chunk(fp, "IHDR", ihdr, 13u);

    size_t row_raw = (size_t)w * 4u + 1u;
    size_t raw_len = row_raw * (size_t)h;
    uint8_t *raw = (uint8_t *)malloc(raw_len);
    assert(raw != NULL);
    for (uint32_t y = 0; y < h; ++y) {
        raw[(size_t)y * row_raw] = 0u; /* Filter type None */
        memcpy(raw + (size_t)y * row_raw + 1u, rgba + (size_t)y * w * 4u, (size_t)w * 4u);
    }

    size_t num_blocks = (raw_len + 65534u) / 65535u;
    size_t zcap = 2u + num_blocks * 5u + raw_len + 4u;
    uint8_t *zbuf = (uint8_t *)malloc(zcap);
    assert(zbuf != NULL);
    size_t zo = 0u;
    zbuf[zo++] = 0x78u; /* zlib CMF */
    zbuf[zo++] = 0x01u; /* FLG (no compression) */

    size_t rem = raw_len, roff = 0u;
    while (rem > 0u) {
        uint16_t blk = (rem > 65535u) ? 65535u : (uint16_t)rem;
        uint8_t final_bit = (rem <= 65535u) ? 1u : 0u;
        zbuf[zo++] = final_bit;
        zbuf[zo++] = (uint8_t)(blk & 0xFFu);
        zbuf[zo++] = (uint8_t)(blk >> 8);
        uint16_t nblk = (uint16_t)~blk;
        zbuf[zo++] = (uint8_t)(nblk & 0xFFu);
        zbuf[zo++] = (uint8_t)(nblk >> 8);
        memcpy(zbuf + zo, raw + roff, blk);
        zo   += blk;
        roff += blk;
        rem  -= blk;
    }
    put_be32(zbuf + zo, host_adler32(raw, raw_len));
    zo += 4u;

    write_png_chunk(fp, "IDAT", zbuf, (uint32_t)zo);
    write_png_chunk(fp, "IEND", NULL, 0u);
    fclose(fp);
    free(zbuf);
    free(raw);
}

/* Paint a subtle simulated Playback camera photo + Nikon metadata bar backdrop */
static void paint_simulated_playback_backdrop(uint8_t *rgba, uint32_t w, uint32_t h, int is_evf)
{
    /* Previews can use a real playback frame (raw RGBA) in place of the gradient. */
    const char *path = getenv(is_evf ? "Z8_AD_PLAYBACK_EVF" : "Z8_AD_PLAYBACK_LCD");
    FILE *f = path ? fopen(path, "rb") : NULL;
    if (f) {
        size_t got = fread(rgba, 4u, (size_t)w*h, f);
        fclose(f);
        assert(got == (size_t)w*h);
        return;
    }
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            /* Warm twilight landscape gradient + soft glow */
            uint32_t r = 24u + (y * 54u) / h + ((x * 20u) / w);
            uint32_t g = 34u + (y * 42u) / h;
            uint32_t b = 56u + ((h - y) * 58u) / h;
            int32_t dx = (int32_t)x - (int32_t)(w * 3u / 5u);
            int32_t dy = (int32_t)y - (int32_t)(h * 2u / 5u);
            int32_t d2 = (dx * dx + dy * dy) / 256;
            if (d2 < 120) {
                r += (uint32_t)(120 - d2) / 3u;
                g += (uint32_t)(120 - d2) / 4u;
            }
            if (y < 36u || y + 36u >= h) {
                r /= 3u; g /= 3u; b /= 3u; /* Playback top/bottom info bar */
            }
            if (is_evf && (x < 10u || x + 10u >= w)) {
                r /= 2u; g /= 2u; b /= 2u;
            }
            uint8_t *p = rgba + (y * w + x) * 4u;
            p[0] = (uint8_t)(r > 255u ? 255u : r);
            p[1] = (uint8_t)(g > 255u ? 255u : g);
            p[2] = (uint8_t)(b > 255u ? 255u : b);
            p[3] = 255u;
        }
    }
}

/* ---- Build Synthetic Valid / Fault-Injected FWEXT\AIRDROP.BIN Blobs ---- */

static uint8_t *build_airdrop_blob(uint32_t tar_size,
                                   uint32_t blob_flags,
                                   uint32_t bad_magic,
                                   int corrupt_crc,
                                   int strip_phys_marker,
                                   size_t *out_len)
{
    static const uint8_t ble_adv_27[27] = {
        0x02, 0x01, 0x1A,
        0x17, 0xFF, 0x4C, 0x00, 0x05, 0x12,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x01,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00
    };
    uint8_t ble_parms_20[20];
    memset(ble_parms_20, 0, sizeof(ble_parms_20));
    uint32_t p0 = 0x07000200u;
    memcpy(ble_parms_20, &p0, 4u);
    ble_parms_20[4] = 0xA0u;
    ble_parms_20[6] = 0xF0u;

    const char *boot_sh = strip_phys_marker
        ? "(mkdir -p /tmp/zr_ad && ./zr_ad_boot NO_MARKER) &"
        : "(mkdir -p /tmp/zr_ad && ./zr_ad_boot @PHYS@ </dev/null >/dev/null 2>&1 &)";
    uint32_t boot_sh_len = (uint32_t)strlen(boot_sh);

    uint32_t ble_adv_off   = 0x40u;
    uint32_t ble_parms_off = 0x60u;
    uint32_t boot_sh_off   = 0x80u;
    uint32_t tar_gz_off    = (boot_sh_off + boot_sh_len + 1u + 15u) & ~15u;
    size_t total           = (size_t)tar_gz_off + (size_t)tar_size;

    uint8_t *buf = (uint8_t *)calloc(1u, total);
    assert(buf != NULL);

    for (uint32_t i = 0; i < tar_size; ++i) {
        buf[tar_gz_off + i] = (uint8_t)((i * 131u + 17u) & 0xFFu);
    }
    uint32_t crc = host_crc32(buf + tar_gz_off, tar_size);
    if (corrupt_crc && tar_size > 10u) {
        buf[tar_gz_off + tar_size - 5u] ^= 0x5Au;
    }

    struct share55_nor_blob_hdr hdr;
    hdr.magic         = bad_magic ? bad_magic : ZR_AD_SHM_MAGIC;
    hdr.version       = 1u;
    hdr.ble_adv_off   = ble_adv_off;
    hdr.ble_adv_len   = 27u;
    hdr.ble_parms_off = ble_parms_off;
    hdr.ble_parms_len = 20u;
    hdr.boot_sh_off   = boot_sh_off;
    hdr.boot_sh_len   = boot_sh_len;
    hdr.tar_gz_off    = tar_gz_off;
    hdr.tar_gz_len    = tar_size;
    hdr.crc32         = crc;
    hdr.blob_flags    = blob_flags;

    memcpy(buf, &hdr, sizeof(hdr));
    memcpy(buf + ble_adv_off, ble_adv_27, 27u);
    memcpy(buf + ble_parms_off, ble_parms_20, 20u);
    memcpy(buf + boot_sh_off, boot_sh, boot_sh_len + 1u);

    *out_len = total;
    return buf;
}

/* ---- Deterministic Mock Z8 Hardware & Linux oscom Environment ---- */

#define MAX_MOCK_FILES 16
#define MAX_OPEN_FDS   16

typedef struct MockFile {
    int      in_use;
    char     path[64];
    uint8_t *data;
    size_t   size;
} MockFile;

typedef struct MockFd {
    int      open;
    int      file_idx;
    uint64_t pos;
} MockFd;

#ifndef Z8_AD_BODY_CHUNK_KIB
#define Z8_AD_BODY_CHUNK_KIB 192u
#endif
#define TEST_BODY_BYTES ((Z8_AD_BODY_CHUNK_KIB) * 1024u)
_Static_assert(Z8_AD_STREAM_CHUNK_BYTES == 128u * 1024u, "keep the legacy stream cap");
_Static_assert(ZR_AD_DATA_MAX == 192u * 1024u, "keep the existing single-slot ABI");
enum { SEND_NORMAL, SEND_OLD_DONE, SEND_EARLY_DONE, SEND_SHORT_DONE, SEND_PENDING_SLOT,
       SEND_CAPPED_READER, SEND_SHORT_READ, SEND_PAUSE_MOV };

typedef struct MockZ8Env {
    pthread_mutex_t lock;
    _Atomic uint64_t clock_us;
    _Atomic uint32_t card_ok[2];
    _Atomic uint64_t card_epoch[2];
    _Atomic uint32_t rec_or_halfpress;
    _Atomic uint32_t display_target;
    _Atomic uint32_t sleep_mask;
    _Atomic uint32_t sdio_phase_reg;
    _Atomic uint32_t sdio_phase_reads;
    _Atomic uint8_t  wm_mod_on;
    _Atomic uint8_t  wm_nms_run;
    _Atomic uint32_t wl_regon_pin;
    _Atomic uint32_t ble_ready;
    _Atomic uint32_t ble_adv_state;
    _Atomic uint32_t linux_ch0_up;
    _Atomic uint32_t timer_arms;
    _Atomic uint32_t ui_redraws;

    /* Current Playback still item */
    Z8AdPbItem pb_item;
    int        pb_item_valid;

    /* Virtual Card FS & Optional NAND */
    MockFile files[MAX_MOCK_FILES];
    MockFd   fds[MAX_OPEN_FDS];
    uint8_t *nand_blob;
    size_t   nand_size;

    /* Persistent 256 KiB oscom shared memory + mock Linux daemon thread */
    void     *shm_alloc_ptr;
    uint32_t  shm_alloc_calls;
    _Atomic(uint8_t *) shm_base;
    uint64_t  shm_phys_reported;
    char      last_sh_cmd[4096];
    uint32_t  sh_launch_count;

    pthread_t       linux_thread;
    _Atomic int     linux_thread_joinable;
    _Atomic int     linux_daemon_alive;
    _Atomic uint32_t linux_daemon_turns;
    _Atomic int     linux_hang_on_shutdown;
    _Atomic int     exit_reports_idle;
    _Atomic int     keep_heartbeat_after_exit;
    _Atomic int     hold_scan_worker;
    _Atomic int     scan_worker_held;
    _Atomic int     replace_after_verify;
    _Atomic int     send_fault;
    _Atomic int     linux_pause_at_state; /* Pause daemon in specific state for Event 7 test */
    _Atomic uint32_t linux_observed_phase;
    _Atomic uint32_t linux_tar_bytes_rx;
    _Atomic uint32_t linux_file_bytes_rx;
    _Atomic uint32_t linux_mov_bytes_rx;
    _Atomic uint32_t linux_burst_frames_rx;
    _Atomic uint32_t linux_burst_bytes_rx;
    _Atomic uint32_t linux_last_xfer_mode;
    _Atomic uint32_t linux_shutdown_exit_cmds;
    _Atomic uint32_t linux_stop_restore_cmds;
    uint8_t         *linux_rx_tar_copy;
    uint8_t         *linux_rx_file_copy;
    uint8_t         *linux_rx_mov_copy;
    size_t           linux_rx_cap;

    /* RTOS worker pthread simulation + -41 E_OBJ fault injection */
    pthread_t       worker_thread;
    int             worker_joined;
    int32_t         next_task_id;
    int32_t         active_task_id;
    _Atomic int     inject_eobj_count;
    _Atomic int     defer_photo_close;
    _Atomic int     closing_photo;
} MockZ8Env;

static void mock_env_init(MockZ8Env *e)
{
    memset(e, 0, sizeof(*e));
    pthread_mutex_init(&e->lock, NULL);
    atomic_store(&e->clock_us, 1000000ull);
    atomic_store(&e->card_ok[0], 1u);
    atomic_store(&e->card_ok[1], 1u);
    atomic_store(&e->card_epoch[0], 1000000ull);
    atomic_store(&e->card_epoch[1], 1000000ull);
    atomic_store(&e->display_target, Z8_AD_TARGET_LCD);
    atomic_store(&e->sdio_phase_reg, 0x4Bu); /* Factory calibrated SDIO phase 75 */
    atomic_store(&e->wm_mod_on, 1u);
    atomic_store(&e->wm_nms_run, 3u); /* BT + stock Wi-Fi initially running */
    atomic_store(&e->ble_ready, 1u);
    atomic_store(&e->ble_adv_state, 1u);
    atomic_store(&e->linux_ch0_up, 1u);
    e->next_task_id = 100;
    e->linux_rx_cap = 1024u * 1024u;
    e->linux_rx_tar_copy  = (uint8_t *)calloc(1u, e->linux_rx_cap);
    e->linux_rx_file_copy = (uint8_t *)calloc(1u, e->linux_rx_cap);
    e->linux_rx_mov_copy = (uint8_t *)calloc(1u, e->linux_rx_cap);
    assert(e->linux_rx_tar_copy && e->linux_rx_file_copy && e->linux_rx_mov_copy);
}

static void mock_env_clear_files(MockZ8Env *e)
{
    pthread_mutex_lock(&e->lock);
    for (int i = 0; i < MAX_OPEN_FDS; ++i) e->fds[i].open = 0;
    for (int i = 0; i < MAX_MOCK_FILES; ++i) {
        if (e->files[i].in_use) {
            free(e->files[i].data);
            e->files[i].data = NULL;
            e->files[i].in_use = 0;
        }
    }
    free(e->nand_blob);
    e->nand_blob = NULL;
    e->nand_size = 0u;
    pthread_mutex_unlock(&e->lock);
}

static void mock_env_destroy(MockZ8Env *e)
{
    if (atomic_exchange(&e->linux_thread_joinable, 0)) {
        atomic_store(&e->linux_daemon_alive, 0);
        pthread_join(e->linux_thread, NULL);
    }
    if (e->active_task_id > 0 && !e->worker_joined) {
        pthread_join(e->worker_thread, NULL);
        e->worker_joined = 1;
    }
    mock_env_clear_files(e);
    if (e->shm_alloc_ptr) assert(e->shm_base[ZR_AD_SHM_SIZE] == 0xa5u);
    free(e->shm_alloc_ptr);
    free(e->linux_rx_tar_copy);
    free(e->linux_rx_file_copy);
    free(e->linux_rx_mov_copy);
    pthread_mutex_destroy(&e->lock);
}

static void mock_add_file(MockZ8Env *e, const char *path, const uint8_t *data, size_t size)
{
    pthread_mutex_lock(&e->lock);
    for (int i = 0; i < MAX_MOCK_FILES; ++i) {
        if (e->files[i].in_use && strcmp(e->files[i].path, path) == 0) {
            free(e->files[i].data);
            e->files[i].data = (uint8_t *)malloc(size ? size : 1u);
            assert(e->files[i].data != NULL);
            if (size) memcpy(e->files[i].data, data, size);
            e->files[i].size = size;
            pthread_mutex_unlock(&e->lock);
            return;
        }
    }
    for (int i = 0; i < MAX_MOCK_FILES; ++i) {
        if (!e->files[i].in_use) {
            e->files[i].in_use = 1;
            snprintf(e->files[i].path, sizeof(e->files[i].path), "%s", path);
            e->files[i].data = (uint8_t *)malloc(size ? size : 1u);
            assert(e->files[i].data != NULL);
            if (size) memcpy(e->files[i].data, data, size);
            e->files[i].size = size;
            pthread_mutex_unlock(&e->lock);
            return;
        }
    }
    assert(!"MAX_MOCK_FILES exceeded");
}

static void mock_publish_text(volatile _Atomic(char) *out, const char *src, size_t capacity)
{
    size_t i = 0;
    while (i + 1 < capacity && src[i]) {
        out[i] = src[i];
        ++i;
    }
    out[i] = 0;
}

/* Every daemon wait ends one of its turns. mock_sleep_ms() waits for a turn, so
 * mock time cannot outrun a live daemon that the host has descheduled. */
static void mock_daemon_wait(MockZ8Env *e, unsigned us)
{
    atomic_fetch_add(&e->linux_daemon_turns, 1u);
    usleep(us);
}

/* Mock Linux AirDrop Daemon responder running on its own pthread over 256 KiB oscom */
static void *mock_linux_daemon_main(void *arg)
{
    MockZ8Env *e = (MockZ8Env *)arg;
    uint8_t *shm = e->shm_base;
    assert(shm != NULL);
    volatile struct zr_ad_main_ctrl *mc = ZR_AD_MAIN_PTR(shm);
    volatile struct zr_ad_linux_stat *ls = ZR_AD_LINUX_PTR(shm);
    const uint8_t *dbuf = ZR_AD_DATA_PTR(shm);

    /* Cold bootstrap: announce BOOT_READY, consume 128 KiB tar_gz chunks -> IDLE_STOCK */
    ls->cons_seq = 0u;
    ls->linux_state = ZR_AD_ST_BOOT_READY;
    ls->linux_heartbeat++;

    uint32_t expected_tar_seq = 1u;
    atomic_store(&e->linux_tar_bytes_rx, 0u);
    while (atomic_load(&e->linux_daemon_alive)) {
        ls->linux_heartbeat++;
        if (mc->cmd == ZR_AD_CMD_SHUTDOWN_EXIT) break;
        uint32_t pseq = mc->prod_seq;
        if (pseq == expected_tar_seq) {
            uint32_t len = mc->prod_len;
            assert(len && len <= Z8_AD_STREAM_CHUNK_BYTES);
            uint64_t off = mc->prod_offset;
            uint32_t eof = mc->prod_eof;
            if (off + len <= e->linux_rx_cap) {
                memcpy(e->linux_rx_tar_copy + off, dbuf, len);
            }
            atomic_fetch_add(&e->linux_tar_bytes_rx, len);
            ls->cons_seq = pseq;
            ++expected_tar_seq;
            if (eof) {
                ls->linux_state = ZR_AD_ST_IDLE_STOCK;
                break;
            }
        }
        mock_daemon_wait(e, 500);
    }

    uint32_t last_cmd_seq = 0u;
    while (atomic_load(&e->linux_daemon_alive)) {
        ls->linux_heartbeat++;
        uint32_t cseq = mc->cmd_seq;
        if (cseq != 0u && cseq != last_cmd_seq) {
            uint32_t cmd = mc->cmd;
            last_cmd_seq = cseq;

            if (cmd == ZR_AD_CMD_START_SCAN) {
                atomic_store(&e->linux_observed_phase, mc->calibrated_phase);
                ls->cmd_ack_seq = cseq;
                ls->linux_state = ZR_AD_ST_LOADING_NEXMON;
                mock_publish_text(ls->err_detail, "LOAD NEXMON", 24);

                /* Request WL_REG_ON pulse */
                uint32_t wreq = ls->wl_regon_req + 1u;
                ls->wl_regon_mode = 1u;
                ls->wl_regon_req  = wreq;
                for (int w = 0; w < 200 && atomic_load(&e->linux_daemon_alive); ++w) {
                    ls->linux_heartbeat++;
                    if (mc->wl_regon_acked == wreq || mc->abort_flag) break;
                    mock_daemon_wait(e, 500);
                }

                while (atomic_load(&e->linux_pause_at_state) == (int)ZR_AD_ST_LOADING_NEXMON &&
                       !mc->abort_flag && atomic_load(&e->linux_daemon_alive)) {
                    ls->linux_heartbeat++;
                    mock_daemon_wait(e, 1000);
                }
                if (mc->abort_flag) continue;

                /* Enter SCANNING + request BLE pulse + publish discovered Macs */
                ls->ble_pulse_req++;
                mock_publish_text(ls->err_detail, "B3 R12 N1 M2 C6", 24);
                ls->peer_count  = 0u;
                ls->linux_state = ZR_AD_ST_SCANNING;

                while (atomic_load(&e->linux_pause_at_state) == (int)ZR_AD_ST_SCANNING &&
                       !mc->abort_flag && atomic_load(&e->linux_daemon_alive)) {
                    ls->linux_heartbeat++;
                    mock_daemon_wait(e, 1000);
                }
                if (mc->abort_flag) continue;

                for (unsigned i = 0; i < ZR_AD_MAX_PEERS; ++i) {
                    ls->peers[i].valid = 0;
                    ls->peers[i].display_upper[0] = 0;
                    ls->peers[i].port = 0;
                }
                mock_publish_text(ls->peers[0].display_upper, "MACBOOK PRO", 17);
                ls->peers[0].valid = 1u;
                ls->peers[0].port  = 8770u;
                mock_publish_text(ls->peers[1].display_upper, "MAC STUDIO", 17);
                ls->peers[1].valid = 1u;
                ls->peers[1].port  = 8770u;
                ls->err_detail[0]  = '\0';
                ls->peer_count     = 2u;
            } else if (cmd == ZR_AD_CMD_SEND_FILE) {
                uint32_t xmode = mc->xfer_mode;
                atomic_store(&e->linux_last_xfer_mode, xmode);
                int fault = atomic_load(&e->send_fault);
                if (fault == SEND_OLD_DONE) {
                    /* A previous status cannot finish or fail this job. */
                    ls->linux_state = ZR_AD_ST_DONE;
                    for (int i = 0; i < 75; ++i) mock_daemon_wait(e, 400);
                    ls->linux_state = ZR_AD_ST_SCANNING;
                }
                ls->cmd_ack_seq = cseq;
                if (fault == SEND_EARLY_DONE) {
                    ls->linux_state = ZR_AD_ST_DONE;
                    continue;
                }
                ls->bytes_sent  = 0ull;
                ls->cons_seq    = 0u;
                atomic_store(&e->linux_file_bytes_rx, 0u);
                atomic_store(&e->linux_mov_bytes_rx, 0u);
                atomic_store(&e->linux_burst_frames_rx, 0u);
                atomic_store(&e->linux_burst_bytes_rx, 0u);

                /* Scheme A pre-Ask burst sub-JPEG stream */
                if (xmode == ZR_AD_XFER_LIVE_BURST) {
                    uint32_t bcnt = mc->burst_frame_count;
                    ls->synth_done_frames = 0u;
                    ls->synth_ready_frame = 0u;
                    ls->linux_state = ZR_AD_ST_SYNTH_LIVE;
                    uint32_t exp_bseq = 1u;
                    for (uint32_t fi = 0u; fi < bcnt && !mc->abort_flag && atomic_load(&e->linux_daemon_alive); ++fi) {
                        char progress[sizeof(ls->err_detail)];
                        snprintf(progress, sizeof(progress), "SYNTH %u/%u", fi + 1u, bcnt);
                        mock_publish_text(ls->err_detail, progress, sizeof(progress));
                        ls->synth_ready_frame = fi;
                        uint32_t fgot = 0u, fexp = 0u;
                        while (atomic_load(&e->linux_daemon_alive) && !mc->abort_flag) {
                            ls->linux_heartbeat++;
                            if (mc->prod_seq == exp_bseq &&
                                mc->stream_stage == ZR_AD_STREAM_BURST_FRAME &&
                                mc->burst_frame_idx == fi) {
                                if (fexp == 0u) fexp = mc->burst_frame_size;
                                uint32_t clen = mc->prod_len;
                                uint32_t ceof = mc->prod_eof;
                                assert(clen && clen <= Z8_AD_STREAM_CHUNK_BYTES);
                                assert(mc->prod_offset == fgot && fgot + clen <= fexp);
                                fgot += clen;
                                atomic_fetch_add(&e->linux_burst_bytes_rx, clen);
                                ls->cons_seq = exp_bseq;
                                ++exp_bseq;
                                if (ceof && fgot >= fexp) break;
                            }
                            mock_daemon_wait(e, 300);
                        }
                        ls->synth_done_frames = fi + 1u;
                        atomic_fetch_add(&e->linux_burst_frames_rx, 1u);
                    }
                    ls->synth_ready_frame = bcnt;
                }

                ls->linux_state = ZR_AD_ST_ASKING;

                while (atomic_load(&e->linux_pause_at_state) == (int)ZR_AD_ST_ASKING &&
                       !mc->abort_flag && atomic_load(&e->linux_daemon_alive)) {
                    if (xmode != ZR_AD_XFER_LIVE_BURST) assert(mc->prod_seq == 0u);
                    ls->linux_heartbeat++;
                    mock_daemon_wait(e, 1000);
                }
                if (mc->abort_flag) {
                    ls->linux_state = ZR_AD_ST_SCANNING;
                    continue;
                }

                ls->cons_seq    = 0u;
                ls->linux_state = ZR_AD_ST_UPLOADING;
                uint32_t exp_pseq = 1u;
                uint64_t still_sz = mc->file_size;
                uint64_t mov_sz   = (xmode == ZR_AD_XFER_LIVE_NATIVE) ? mc->mov_size : 0ull;
                uint64_t got_still = 0ull, got_mov = 0ull;

                while (atomic_load(&e->linux_daemon_alive) && !mc->abort_flag) {
                    ls->linux_heartbeat++;
                    if ((atomic_load(&e->linux_pause_at_state) == (int)ZR_AD_ST_UPLOADING &&
                         got_still > 0ull) || (fault == SEND_PAUSE_MOV && got_mov)) {
                        mock_daemon_wait(e, 1000);
                        continue;
                    }
                    if (mc->prod_seq == exp_pseq) {
                        uint32_t clen = mc->prod_len;
                        uint64_t coff = mc->prod_offset;
                        uint32_t ceof = mc->prod_eof;
                        uint32_t stg  = mc->stream_stage;
                        /* Return credit only after copying the exact bytes
                         * available from the selected mock VFS. */
                        const uint32_t cap = xmode == ZR_AD_XFER_LIVE_BURST || fault == SEND_SHORT_READ
                                           ? Z8_AD_STREAM_CHUNK_BYTES : TEST_BODY_BYTES;
                        const int still = got_still < still_sz;
                        const uint64_t size = still ? still_sz : mov_sz;
                        assert(stg == (still ? ZR_AD_STREAM_STILL : ZR_AD_STREAM_NATIVE_MOV));
                        assert(coff == (still ? got_still : got_mov));
                        assert(coff < size && size <= e->linux_rx_cap);
                        assert(clen && clen <= ZR_AD_DATA_MAX);
                        assert(clen == (size - coff > cap ? cap : size - coff));
                        assert(ceof == (coff + clen == size));
                        if (fault == SEND_CAPPED_READER && clen > Z8_AD_STREAM_CHUNK_BYTES) {
                            ls->linux_state = ZR_AD_ST_ERROR;
                            break;
                        }
                        if (stg == ZR_AD_STREAM_STILL) {
                            memcpy(e->linux_rx_file_copy + coff, dbuf, clen);
                            got_still += clen;
                            atomic_store(&e->linux_file_bytes_rx, (uint32_t)got_still);
                        } else if (stg == ZR_AD_STREAM_NATIVE_MOV) {
                            memcpy(e->linux_rx_mov_copy + coff, dbuf, clen);
                            got_mov += clen;
                            atomic_store(&e->linux_mov_bytes_rx, (uint32_t)got_mov);
                        }
                        ls->cons_seq   = exp_pseq;
                        ls->bytes_sent = got_still + got_mov;
                        ++exp_pseq;
                        if (got_still >= still_sz && got_mov >= mov_sz && ceof) {
                            if (fault == SEND_SHORT_DONE) ls->bytes_sent--;
                            if (fault == SEND_PENDING_SLOT) ls->cons_seq--;
                            ls->linux_state = ZR_AD_ST_DONE;
                            break;
                        }
                    }
                    mock_daemon_wait(e, 500);
                }
            } else if (cmd == ZR_AD_CMD_STOP_RESTORE) {
                atomic_fetch_add(&e->linux_stop_restore_cmds, 1u);
                ls->linux_state = ZR_AD_ST_RESTORING;
                ls->peer_count  = 0u;
                ls->err_detail[0] = '\0';
                ls->cmd_ack_seq = cseq;
                ls->linux_state = ZR_AD_ST_IDLE_STOCK;
            } else if (cmd == ZR_AD_CMD_SHUTDOWN_EXIT) {
                atomic_fetch_add(&e->linux_shutdown_exit_cmds, 1u);
                if (atomic_load(&e->linux_hang_on_shutdown)) {
                    /* Simulate completely wedged Linux kernel during shutdown */
                    while (atomic_load(&e->linux_daemon_alive) &&
                           atomic_load(&e->linux_hang_on_shutdown)) {
                        mock_daemon_wait(e, 2000);
                    }
                } else {
                    ls->peer_count  = 0u;
                    ls->linux_state = atomic_load(&e->exit_reports_idle)
                                    ? ZR_AD_ST_IDLE_STOCK : ZR_AD_ST_UNINIT;
                    ls->cmd_ack_seq = cseq;
                    while (atomic_load(&e->linux_daemon_alive) &&
                           atomic_load(&e->keep_heartbeat_after_exit)) {
                        ls->linux_heartbeat++;
                        mock_daemon_wait(e, 500);
                    }
                }
                atomic_store(&e->linux_daemon_alive, 0);
                break;
            }
        }
        mock_daemon_wait(e, 500);
    }

    return NULL;
}

/* ---- HAL Callbacks Bound to MockZ8Env ---- */

static uint64_t mock_now_us(void *ctx)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    return atomic_fetch_add(&e->clock_us, 50ull);
}

static void mock_sleep_ms(void *ctx, uint32_t ms)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    if (ms == 20u && atomic_load(&e->hold_scan_worker)) {
        atomic_store(&e->scan_worker_held, 1);
        while (atomic_load(&e->hold_scan_worker)) usleep(200);
        atomic_store(&e->scan_worker_held, 0);
    }
    atomic_fetch_add(&e->clock_us, (uint64_t)ms * 1000ull);
    uint32_t turn = atomic_load(&e->linux_daemon_turns);
    do {
        usleep(400); /* Yield briefly to mock Linux / worker threads */
    } while (atomic_load(&e->linux_daemon_alive) &&
             atomic_load(&e->linux_daemon_turns) == turn);
}

static void mock_arm_timer(void *ctx, uint32_t delay_ms)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    (void)delay_ms;
    atomic_fetch_add(&e->timer_arms, 1u);
}

static void mock_redraw(void *ctx)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    atomic_fetch_add(&e->ui_redraws, 1u);
}

static void *mock_alloc(void *ctx, uint32_t sz)
{
    (void)ctx;
    return calloc(1u, sz);
}

static void mock_free(void *ctx, void *p)
{
    (void)ctx;
    free(p);
}

static void mock_dcache_clean(void *ctx, const void *p, uint32_t len)
{
    (void)ctx; (void)p; (void)len;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

static void mock_dcache_inval(void *ctx, void *p, uint32_t len)
{
    (void)ctx; (void)p; (void)len;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

static int mock_get_pb_item(void *ctx, Z8AdPbItem *out)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    pthread_mutex_lock(&e->lock);
    int ok = e->pb_item_valid;
    if (ok) *out = e->pb_item;
    pthread_mutex_unlock(&e->lock);
    return ok ? 0 : -1;
}

static uint32_t mock_is_rec(void *ctx)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    return atomic_load(&e->rec_or_halfpress);
}

static uint32_t mock_card_ok(void *ctx, uint32_t slot)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    return (slot < 2u) ? atomic_load(&e->card_ok[slot]) : 0u;
}

static uint32_t mock_media_same(void *ctx, uint32_t slot, uint64_t epoch)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    if (slot >= 2u || !atomic_load(&e->card_ok[slot])) return 0u;
    return (epoch >= atomic_load(&e->card_epoch[slot])) ? 1u : 0u;
}

static uint32_t mock_get_target(void *ctx)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    return atomic_load(&e->display_target);
}

static int32_t mock_vfs_open(void *ctx, const char *path, uint32_t flags)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    (void)flags;
    pthread_mutex_lock(&e->lock);
    int fidx = -1;
    for (int i = 0; i < MAX_MOCK_FILES; ++i) {
        if (e->files[i].in_use && strcmp(e->files[i].path, path) == 0) {
            fidx = i;
            break;
        }
    }
    if (fidx < 0) {
        pthread_mutex_unlock(&e->lock);
        return -1;
    }
    for (int fd = 0; fd < MAX_OPEN_FDS; ++fd) {
        if (!e->fds[fd].open) {
            e->fds[fd].open     = 1;
            e->fds[fd].file_idx = fidx;
            e->fds[fd].pos      = 0ull;
            pthread_mutex_unlock(&e->lock);
            return fd + 10;
        }
    }
    pthread_mutex_unlock(&e->lock);
    return -1;
}

static int mock_vfs_close(void *ctx, int32_t fd)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    int idx = fd - 10;
    pthread_mutex_lock(&e->lock);
    if (idx < 0 || idx >= MAX_OPEN_FDS || !e->fds[idx].open) {
        pthread_mutex_unlock(&e->lock);
        return -1;
    }
    MockFile *file = &e->files[e->fds[idx].file_idx];
    int photo = strstr(file->path, "DCIM") != NULL;
    if (strstr(file->path, "AIRDROP.BIN") && atomic_exchange(&e->replace_after_verify, 0)) {
        /* Swap in a valid, same-length program between verification and
         * bootstrap. The second read must not commit the changed tail. */
        struct share55_nor_blob_hdr h;
        memcpy(&h, file->data, sizeof(h));
        file->data[file->size - 1] ^= 0x8cu;
        h.crc32 = host_crc32(file->data + h.tar_gz_off, h.tar_gz_len);
        memcpy(file->data, &h, sizeof(h));
    }
    e->fds[idx].open = 0;
    pthread_mutex_unlock(&e->lock);
    if (photo && atomic_load(&e->defer_photo_close)) {
        atomic_store(&e->closing_photo, 1);
        while (atomic_load(&e->defer_photo_close)) usleep(200);
    }
    return 0;
}

static int mock_vfs_read(void *ctx, int32_t fd, void *buf, uint32_t len, uint32_t *out_got)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    if (e->shm_base && buf == ZR_AD_DATA_PTR(e->shm_base)) assert(len <= ZR_AD_DATA_MAX);
    int idx = fd - 10;
    pthread_mutex_lock(&e->lock);
    if (idx < 0 || idx >= MAX_OPEN_FDS || !e->fds[idx].open) {
        pthread_mutex_unlock(&e->lock);
        return -1;
    }
    MockFile *f = &e->files[e->fds[idx].file_idx];
    uint64_t avail = (e->fds[idx].pos < f->size) ? (f->size - e->fds[idx].pos) : 0ull;
    uint32_t take  = (avail > (uint64_t)len) ? len : (uint32_t)avail;
    if (atomic_load(&e->send_fault) == SEND_SHORT_READ && take > Z8_AD_STREAM_CHUNK_BYTES)
        take = Z8_AD_STREAM_CHUNK_BYTES;
    if (take > 0u) {
        memcpy(buf, f->data + e->fds[idx].pos, take);
        e->fds[idx].pos += take;
    }
    *out_got = take;
    pthread_mutex_unlock(&e->lock);
    return 0;
}

static int mock_vfs_seek64(void *ctx, int32_t fd, int64_t off, uint32_t whence, uint64_t *out_pos)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    int idx = fd - 10;
    pthread_mutex_lock(&e->lock);
    if (idx < 0 || idx >= MAX_OPEN_FDS || !e->fds[idx].open) {
        pthread_mutex_unlock(&e->lock);
        return -1;
    }
    MockFile *f = &e->files[e->fds[idx].file_idx];
    int64_t base = 0;
    if (whence == Z8_AD_VFS_SEEK_CUR) base = (int64_t)e->fds[idx].pos;
    else if (whence == Z8_AD_VFS_SEEK_END) base = (int64_t)f->size;
    int64_t next = base + off;
    if (next < 0 || (uint64_t)next > f->size) {
        pthread_mutex_unlock(&e->lock);
        return -1;
    }
    e->fds[idx].pos = (uint64_t)next;
    if (out_pos) *out_pos = (uint64_t)next;
    pthread_mutex_unlock(&e->lock);
    return 0;
}

static int mock_vfs_stat_size(void *ctx, const char *path, uint64_t *out_size)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    pthread_mutex_lock(&e->lock);
    for (int i = 0; i < MAX_MOCK_FILES; ++i) {
        if (e->files[i].in_use && strcmp(e->files[i].path, path) == 0) {
            *out_size = e->files[i].size;
            pthread_mutex_unlock(&e->lock);
            return 0;
        }
    }
    pthread_mutex_unlock(&e->lock);
    return -1;
}

static int mock_nand_read(void *ctx, uint64_t off, void *buf, uint32_t len, uint32_t *out_got)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    pthread_mutex_lock(&e->lock);
    if (!e->nand_blob || off >= e->nand_size) {
        pthread_mutex_unlock(&e->lock);
        return -1;
    }
    size_t avail = e->nand_size - (size_t)off;
    uint32_t take = (avail > (size_t)len) ? len : (uint32_t)avail;
    memcpy(buf, e->nand_blob + off, take);
    *out_got = take;
    pthread_mutex_unlock(&e->lock);
    return 0;
}

static void *worker_pthread_tramp(void *arg)
{
    struct z8_ad_worker *w = (struct z8_ad_worker *)arg;
    z8_airdrop_worker_entry(w);
    return NULL;
}

static int32_t mock_create_task(void *ctx, const struct z8_ad_task_desc *desc)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    assert(e->active_task_id == 0);
    int32_t tid = ++e->next_task_id;
    e->active_task_id = tid;
    e->worker_joined  = 0;
    int rc = pthread_create(&e->worker_thread, NULL, worker_pthread_tramp, desc->arg);
    assert(rc == 0);
    return tid;
}

static int32_t mock_delete_task(void *ctx, int32_t tid)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    assert(tid == e->active_task_id);
    int rem = atomic_load(&e->inject_eobj_count);
    while (rem > 0) {
        if (atomic_compare_exchange_weak(&e->inject_eobj_count, &rem, rem - 1)) {
            return Z8_AD_RTOS_E_OBJ; /* -41 dormancy lag fault injection! */
        }
    }
    if (!e->worker_joined) {
        pthread_join(e->worker_thread, NULL);
        e->worker_joined = 1;
    }
    e->active_task_id = 0;
    return 0;
}

static uint32_t mock_get_sleep_mask(void *ctx)
{
    return atomic_load(&((MockZ8Env *)ctx)->sleep_mask);
}

static void mock_sleep_inhibit(void *ctx, uint32_t mask)
{
    atomic_fetch_or(&((MockZ8Env *)ctx)->sleep_mask, mask);
}

static void mock_sleep_allow(void *ctx, uint32_t mask)
{
    atomic_fetch_and(&((MockZ8Env *)ctx)->sleep_mask, ~mask);
}

static uint32_t mock_get_sdio_phase(void *ctx)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    atomic_fetch_add(&e->sdio_phase_reads, 1u);
    return atomic_load(&e->sdio_phase_reg);
}

static uint8_t mock_wm_mod_on(void *ctx)
{
    return atomic_load(&((MockZ8Env *)ctx)->wm_mod_on);
}

static uint8_t mock_wm_nms(void *ctx)
{
    return atomic_load(&((MockZ8Env *)ctx)->wm_nms_run);
}

static uint32_t mock_wm_set_mod(void *ctx, uint32_t mode_off)
{
    atomic_store(&((MockZ8Env *)ctx)->wm_mod_on, mode_off ? 0u : 1u);
    return 0u;
}

static uint32_t mock_wm_bt_on(void *ctx)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    atomic_fetch_or(&e->wm_nms_run, 1u);
    atomic_store(&e->ble_ready, 1u);
    return 0u;
}

static uint32_t mock_wm_radio_off(void *ctx, uint8_t bt_off, uint8_t wifi_off)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    uint8_t clr = (uint8_t)((bt_off ? 1u : 0u) | (wifi_off ? 2u : 0u));
    atomic_fetch_and(&e->wm_nms_run, (uint8_t)~clr);
    return 0u;
}

static void mock_wl_regon(void *ctx, uint32_t on)
{
    atomic_store(&((MockZ8Env *)ctx)->wl_regon_pin, on ? 1u : 0u);
}

static void mock_ble_enable(void *ctx, uint32_t mock_lb)
{
    (void)ctx;
    assert(mock_lb == 0u); /* Must always select real HCI UART (0) */
}

static uint32_t mock_ble_ready(void *ctx)
{
    return atomic_load(&((MockZ8Env *)ctx)->ble_ready);
}

static uint32_t mock_ble_adv_state(void *ctx)
{
    return atomic_load(&((MockZ8Env *)ctx)->ble_adv_state);
}

static int mock_ble_privacy(void *ctx, uint32_t en, uint32_t tmo)
{
    (void)ctx; (void)en; (void)tmo;
    return 0;
}

static int mock_ble_adv_data(void *ctx, const uint8_t *ad, uint32_t len)
{
    (void)ctx;
    assert(ad != NULL && len == 27u && ad[4] == 0xFFu && ad[5] == 0x4Cu);
    return 0;
}

static int mock_ble_adv_parms(void *ctx, const uint8_t *p20)
{
    (void)ctx;
    assert(p20 != NULL);
    return 0;
}

static int mock_ble_start(void *ctx)
{
    atomic_store(&((MockZ8Env *)ctx)->ble_adv_state, 3u);
    return 0;
}

static int mock_ble_stop(void *ctx)
{
    atomic_store(&((MockZ8Env *)ctx)->ble_adv_state, 1u);
    return 0;
}

static uint32_t mock_linux_ready(void *ctx)
{
    return atomic_load(&((MockZ8Env *)ctx)->linux_ch0_up);
}

static void *mock_shm_alloc(void *ctx, uint32_t bytes, uint64_t *out_phys)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    ++e->shm_alloc_calls;
    assert(e->shm_alloc_ptr == NULL); /* Must allocate persistent 256 KiB window ONLY ONCE! */
    e->shm_alloc_ptr = calloc(1u, bytes);
    assert(e->shm_alloc_ptr != NULL);
    uintptr_t raw_va = (uintptr_t)e->shm_alloc_ptr;
    uintptr_t aln_va = (raw_va + 4095u) & ~(uintptr_t)4095u;
    e->shm_base = (uint8_t *)aln_va;
    /* ASan cannot see writes into the allocation's alignment padding. */
    assert(aln_va + ZR_AD_SHM_SIZE < raw_va + bytes);
    e->shm_base[ZR_AD_SHM_SIZE] = 0xa5u;
    e->shm_phys_reported = 0x0A08400000ull;
    if (out_phys) {
        *out_phys = e->shm_phys_reported - (uint64_t)(aln_va - raw_va);
    }
    return e->shm_alloc_ptr;
}

static void mock_shm_free(void *ctx, void *p)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    if (p && p == e->shm_alloc_ptr) {
        free(e->shm_alloc_ptr);
        e->shm_alloc_ptr = NULL;
        e->shm_base = NULL;
    }
}

static int mock_linux_send_sh(void *ctx, const char *sh_cmd)
{
    MockZ8Env *e = (MockZ8Env *)ctx;
    assert(strncmp(sh_cmd, "sh ", 3) == 0);
    assert(strstr(sh_cmd, "0000000a08400000") != NULL); /* @PHYS@ substituted cleanly! */
    assert(strstr(sh_cmd, "@PHYS@") == NULL);

    if (atomic_exchange(&e->linux_thread_joinable, 0)) {
        /* Do not hide overlapping ownership by killing the old mock here. */
        assert(!atomic_load(&e->linux_daemon_alive));
        pthread_join(e->linux_thread, NULL);
    }
    snprintf(e->last_sh_cmd, sizeof(e->last_sh_cmd), "%s", sh_cmd);
    ++e->sh_launch_count;
    atomic_store(&e->linux_daemon_alive, 1);
    int rc = pthread_create(&e->linux_thread, NULL, mock_linux_daemon_main, e);
    assert(rc == 0);
    atomic_store(&e->linux_thread_joinable, 1);
    return 0;
}

static void mock_bind_hal(MockZ8Env *e, Z8AdHal *hal, uint8_t backend_mode, uint8_t is_real_hw)
{
    memset(hal, 0, sizeof(*hal));
    hal->ctx         = e;
    hal->backend_mode = backend_mode;
    hal->is_real_hw  = is_real_hw;
    z8_ad_keymap_init_default(&hal->keymap);

    hal->now_us                    = mock_now_us;
    hal->sleep_ms                  = mock_sleep_ms;
    hal->arm_ui_timer              = mock_arm_timer;
    hal->request_ui_redraw         = mock_redraw;
    hal->alloc_general             = mock_alloc;
    hal->free_general              = mock_free;
    hal->dcache_clean              = mock_dcache_clean;
    hal->dcache_inval              = mock_dcache_inval;
    hal->get_playback_item         = mock_get_pb_item;
    hal->is_recording_or_halfpress = mock_is_rec;
    hal->card_is_ok                = mock_card_ok;
    hal->media_same_epoch          = mock_media_same;
    hal->get_active_display_target = mock_get_target;
    hal->vfs_open                  = mock_vfs_open;
    hal->vfs_close                 = mock_vfs_close;
    hal->vfs_read                  = mock_vfs_read;
    hal->vfs_seek64                = mock_vfs_seek64;
    hal->vfs_stat_size             = mock_vfs_stat_size;
    hal->nand_read_payload         = mock_nand_read;
    hal->rtos_create_task          = mock_create_task;
    hal->rtos_delete_task          = mock_delete_task;
    hal->get_sleep_inhibit_mask    = mock_get_sleep_mask;
    hal->sleep_inhibit             = mock_sleep_inhibit;
    hal->sleep_allow               = mock_sleep_allow;
    hal->get_calibrated_sdio_phase = mock_get_sdio_phase;
    hal->wm_is_mod_on              = mock_wm_mod_on;
    hal->wm_nms_running            = mock_wm_nms;
    hal->wm_set_module             = mock_wm_set_mod;
    hal->wm_radio_on_bt_only       = mock_wm_bt_on;
    hal->wm_radio_off              = mock_wm_radio_off;
    hal->wl_regon                  = mock_wl_regon;
    hal->ble_enable_real_hci       = mock_ble_enable;
    hal->ble_is_ready              = mock_ble_ready;
    hal->ble_get_adv_state         = mock_ble_adv_state;
    hal->ble_set_privacy           = mock_ble_privacy;
    hal->ble_set_adv_data          = mock_ble_adv_data;
    hal->ble_set_adv_parms         = mock_ble_adv_parms;
    hal->ble_start_adv             = mock_ble_start;
    hal->ble_stop_adv              = mock_ble_stop;
    hal->linux_ch0_ready           = mock_linux_ready;
    hal->linux_shm_alloc           = mock_shm_alloc;
    hal->linux_shm_free            = mock_shm_free;
    hal->linux_send_sh             = mock_linux_send_sh;
}

static uint32_t make_handle(uint32_t slot, uint32_t folder, uint32_t file_num)
{
    return ((slot & 3u) << 29) | ((folder & 0x3FFu) << 19) | (file_num & 0xFFFFu);
}

/* =========================================================================
 * TEST 1: External FWEXT\AIRDROP.BIN Payload Validation & Corrupt Rejection
 * ========================================================================= */
#ifdef Z8_INTERNAL_FWEXT
static int internal_source;
int fx_internal(void) { return internal_source; }
#endif
static void test_payload_loader_and_rejection(void)
{
    MockZ8Env env;
    mock_env_init(&env);
    Z8AdHal hal;
    mock_bind_hal(&env, &hal, Z8_AD_BACKEND_HW, 1u);

    Z8AirDropSession sess;
    z8_airdrop_session_init(&sess, &hal);

    /* 1a. Missing everywhere -> Z8_AD_STAGE_ERR_NO_PAYLOAD (20) */
    assert(z8_airdrop_load_external_payload(&sess) == Z8_AD_STAGE_ERR_NO_PAYLOAD);

    /* 1b. Corrupt magic -> Z8_AD_STAGE_ERR_HDR (23) */
    size_t blen = 0u;
    uint8_t *bad_magic = build_airdrop_blob(4096u, 0u, 0xDEADBEEFu, 0, 0, &blen);
    mock_add_file(&env, "A:\\FWEXT\\AIRDROP.BIN", bad_magic, blen);
    free(bad_magic);
    assert(z8_airdrop_load_external_payload(&sess) == Z8_AD_STAGE_ERR_HDR);

    /* 1c. Missing @PHYS@ marker in boot_sh -> Z8_AD_STAGE_ERR_HDR (23) */
    uint8_t *no_phys = build_airdrop_blob(4096u, 0u, 0u, 0, 1, &blen);
    mock_add_file(&env, "A:\\FWEXT\\AIRDROP.BIN", no_phys, blen);
    free(no_phys);
    assert(z8_airdrop_load_external_payload(&sess) == Z8_AD_STAGE_ERR_HDR);

    /* 1c-2. Multi-@PHYS@ boot_sh that would overflow cmd_buf (3964 B) -> rejected */
    {
        uint32_t boot_sh_len = Z8_AD_BLOB_MAX_BOOT_SH;
        uint32_t tar_size = 4096u;
        uint32_t boot_sh_off = 0x80u;
        uint32_t tar_gz_off = (boot_sh_off + boot_sh_len + 1u + 15u) & ~15u;
        size_t total = (size_t)tar_gz_off + (size_t)tar_size;
        uint8_t *many_phys = (uint8_t *)calloc(1u, total);
        assert(many_phys != NULL);
        memset(many_phys + boot_sh_off, 'x', boot_sh_len);
        for (uint32_t m = 0u; m < 8u; ++m) {
            memcpy(many_phys + boot_sh_off + m * 8u, "@PHYS@", 6u);
        }
        for (uint32_t i = 0u; i < tar_size; ++i) {
            many_phys[tar_gz_off + i] = (uint8_t)(i & 0xFFu);
        }
        uint32_t crc = host_crc32(many_phys + tar_gz_off, tar_size);
        struct share55_nor_blob_hdr h;
        h.magic         = ZR_AD_SHM_MAGIC;
        h.version       = 1u;
        h.ble_adv_off   = 0x40u;
        h.ble_adv_len   = 27u;
        h.ble_parms_off = 0x60u;
        h.ble_parms_len = 20u;
        h.boot_sh_off   = boot_sh_off;
        h.boot_sh_len   = boot_sh_len;
        h.tar_gz_off    = tar_gz_off;
        h.tar_gz_len    = tar_size;
        h.crc32         = crc;
        h.blob_flags    = 0u;
        memcpy(many_phys, &h, sizeof(h));
        mock_add_file(&env, "A:\\FWEXT\\AIRDROP.BIN", many_phys, total);
        free(many_phys);
        assert(z8_airdrop_load_external_payload(&sess) == Z8_AD_STAGE_ERR_HDR);
    }

    /* 1d. Corrupt tar_gz CRC-32 across multi-chunk 300 KiB payload -> Z8_AD_STAGE_ERR_CRC (21) */
    uint8_t *bad_crc = build_airdrop_blob(300000u, 0u, 0u, 1, 0, &blen);
    mock_add_file(&env, "A:\\FWEXT\\AIRDROP.BIN", bad_crc, blen);
    free(bad_crc);
    assert(z8_airdrop_load_external_payload(&sess) == Z8_AD_STAGE_ERR_CRC);

    /* 1e. Placeholder radio bit (blob_flags & 1): refused on real HW, accepted in QEMU SIM */
    uint8_t *placeholder = build_airdrop_blob(16384u, Z8_AD_BLOB_FLAG_PLACEHOLDER_RADIO, 0u, 0, 0, &blen);
    mock_add_file(&env, "A:\\FWEXT\\AIRDROP.BIN", placeholder, blen);
    assert(z8_airdrop_load_external_payload(&sess) == Z8_AD_STAGE_ERR_PLACEHOLDER);

    sess.hal.backend_mode = Z8_AD_BACKEND_SIM;
    sess.hal.is_real_hw   = 0u;
    assert(z8_airdrop_load_external_payload(&sess) == 0u);
    assert(sess.payload.verified == 1u);
    free(placeholder);

    /* 1f. Card B fallback + NAND callback fallback */
    mock_env_clear_files(&env);
    sess.hal.backend_mode = Z8_AD_BACKEND_HW;
    sess.hal.is_real_hw   = 1u;
    uint8_t *valid_b = build_airdrop_blob(280000u, 0u, 0u, 0, 0, &blen);
    mock_add_file(&env, "B:\\FWEXT\\AIRDROP.BIN", valid_b, blen);
    assert(z8_airdrop_load_external_payload(&sess) == 0u);
    assert(sess.payload.source_kind == Z8_AD_PAYLOAD_CARD_B);
#ifdef Z8_INTERNAL_FWEXT
    /* An inserted card cannot substitute code for the selected snapshot. */
    internal_source = 1;
    assert(z8_airdrop_load_external_payload(&sess) == Z8_AD_STAGE_ERR_NO_PAYLOAD);
#else
    mock_env_clear_files(&env);
#endif
    env.nand_blob = valid_b;
    env.nand_size = blen;
    assert(z8_airdrop_load_external_payload(&sess) == 0u);
    assert(sess.payload.source_kind == Z8_AD_PAYLOAD_NAND);
#ifdef Z8_INTERNAL_FWEXT
    internal_source = 0;
#endif
    mock_env_destroy(&env);
    printf("[PASS] Test 1: External FWEXT\\AIRDROP.BIN loader, fallback & corrupt/placeholder rejection\n");
}

/* Short reads split the four-byte groups at different positions. */
static int crc_short_read(void *ctx, int32_t fd, void *buf, uint32_t len, uint32_t *got)
{
    return mock_vfs_read(ctx, fd, buf, len > 509u ? 509u : len, got);
}

static int crc_interrupted_read(void *ctx, int32_t fd, void *buf, uint32_t len, uint32_t *got)
{
    int rc = crc_short_read(ctx, fd, buf, len, got);
    if (!rc && *got == 509u) atomic_store(&((MockZ8Env *)ctx)->rec_or_halfpress, 1u);
    return rc;
}

static void test_payload_crc_boundaries(void)
{
    MockZ8Env env;
    mock_env_init(&env);
    Z8AdHal hal;
    mock_bind_hal(&env, &hal, Z8_AD_BACKEND_HW, 1u);
    Z8AirDropSession s;
    z8_airdrop_session_init(&s, &hal);
    const uint32_t sizes[] = {1, 2, 3, 4, 5, 7, 8, 9, 509, 510, 2047, 2048, 2049,
                              131071, 131072, 131073, 659028};
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        size_t size;
        uint32_t n = sizes[i];
        /* build_airdrop_blob uses the independent bit-by-bit host CRC. */
        uint8_t *blob = build_airdrop_blob(n, 0, 0, 0, 0, &size);
        mock_add_file(&env, "A:\\FWEXT\\AIRDROP.BIN", blob, size);
        s.hal.vfs_read = crc_short_read;
        assert(z8_airdrop_load_external_payload(&s) == 0u && s.payload.verified);
        s.hal.vfs_read = mock_vfs_read;
        for (uint32_t shift = 0; shift < 4u; ++shift) {
            /* The loader uses only the byte scratch area. Put its final
             * byte next to the ASan red zone at each possible alignment. */
            uint32_t len = n < Z8_AD_STREAM_CHUNK_BYTES ? n : Z8_AD_STREAM_CHUNK_BYTES;
            uint8_t *mem = malloc(ZR_AD_DATA_OFFSET + shift + len);
            assert(mem);
            s.shm_aligned = mem + shift;
            assert(z8_airdrop_load_external_payload(&s) == 0u && s.payload.verified);
            s.shm_aligned = NULL;
            free(mem);
        }
        if (n > 509u) {
            s.hal.vfs_read = crc_interrupted_read;
            assert(z8_airdrop_load_external_payload(&s) == Z8_AD_STAGE_ERR_CANCEL);
            assert(!s.payload.verified);
            atomic_store(&env.rec_or_halfpress, 0u);
            s.hal.vfs_read = mock_vfs_read;
        }
        blob[size - 1] ^= 1u;
        mock_add_file(&env, "A:\\FWEXT\\AIRDROP.BIN", blob, size);
        assert(z8_airdrop_load_external_payload(&s) == Z8_AD_STAGE_ERR_CRC);
        assert(!s.payload.verified);
        for (int j = 0; j < MAX_OPEN_FDS; ++j) assert(!env.fds[j].open);
        free(blob);
    }
    mock_env_destroy(&env);
    puts("[PASS] Payload CRC boundaries, unaligned inputs, short reads, cancellation and tail corruption");
}

/* =========================================================================
 * TEST 2: Z8 8-Char DCF (100NCZ_8) & .JPG / NEF+JPEG / .HIF / NEF+HEIF
 * ========================================================================= */
static void test_dcf_formats_z8(void)
{
    MockZ8Env env;
    mock_env_init(&env);
    Z8AdHal hal;
    mock_bind_hal(&env, &hal, Z8_AD_BACKEND_HW, 1u);

    Z8AirDropSession sess;
    z8_airdrop_session_init(&sess, &hal);

    uint8_t dummy_jpg[4096], dummy_hif[8192];
    memset(dummy_jpg, 0xFF, sizeof(dummy_jpg));
    memset(dummy_hif, 0xAA, sizeof(dummy_hif));

    mock_add_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0001.JPG", dummy_jpg, sizeof(dummy_jpg));
    mock_add_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0002.JPG", dummy_jpg, 3456u);
    mock_add_file(&env, "B:\\DCIM\\105NCZ_8\\DSC_0099.HIF", dummy_hif, sizeof(dummy_hif));
    mock_add_file(&env, "A:\\DCIM\\100NCZ_8\\_DSC0042.HIF", dummy_hif, 7777u);

    char rpath[48], bname[32];
    uint8_t fmt = 0u;
    uint64_t fsz = 0ull;
    uint64_t ep = 1000000ull;

    /* Standalone .JPG in 100NCZ_8 */
    assert(z8_airdrop_resolve_dcf_file(&sess, make_handle(0u, 100u, 1u),
                                       Z8_AD_KIND_JPEG, ep,
                                       "A:\\DCIM\\100NCZ_8\\DSC_0001.JPG",
                                       rpath, bname, &fmt, &fsz) == 0);
    assert(strcmp(rpath, "A:\\DCIM\\100NCZ_8\\DSC_0001.JPG") == 0);
    assert(strcmp(bname, "DSC_0001.JPG") == 0);
    assert(fmt == Z8_AD_FMT_JPEG && fsz == sizeof(dummy_jpg));

    /* NEF+JPEG pair -> resolves sibling .JPG */
    assert(z8_airdrop_resolve_dcf_file(&sess, make_handle(0u, 100u, 2u),
                                       Z8_AD_KIND_NEF | Z8_AD_KIND_JPEG, ep,
                                       "A:\\DCIM\\100NCZ_8\\DSC_0002.NEF",
                                       rpath, bname, &fmt, &fsz) == 0);
    assert(strcmp(rpath, "A:\\DCIM\\100NCZ_8\\DSC_0002.JPG") == 0);
    assert(strcmp(bname, "DSC_0002.JPG") == 0);
    assert(fmt == Z8_AD_FMT_JPEG && fsz == 3456u);

    /* Standalone 10-bit .HIF on SD Slot B */
    assert(z8_airdrop_resolve_dcf_file(&sess, make_handle(1u, 105u, 99u),
                                       Z8_AD_KIND_HEIF, ep,
                                       "B:\\DCIM\\105NCZ_8\\DSC_0099.HIF",
                                       rpath, bname, &fmt, &fsz) == 0);
    assert(strcmp(rpath, "B:\\DCIM\\105NCZ_8\\DSC_0099.HIF") == 0);
    assert(strcmp(bname, "DSC_0099.HIF") == 0);
    assert(fmt == Z8_AD_FMT_HEIF && fsz == sizeof(dummy_hif));

    /* AdobeRGB _DSCxxxx NEF+HEIF pair -> resolves sibling .HIF */
    assert(z8_airdrop_resolve_dcf_file(&sess, make_handle(0u, 100u, 42u),
                                       Z8_AD_KIND_NEF | Z8_AD_KIND_HEIF, ep,
                                       "A:\\DCIM\\100NCZ_8\\_DSC0042.NEF",
                                       rpath, bname, &fmt, &fsz) == 0);
    assert(strcmp(rpath, "A:\\DCIM\\100NCZ_8\\_DSC0042.HIF") == 0);
    assert(fmt == Z8_AD_FMT_HEIF && fsz == 7777u);

    /* Reject NEF-only, MOV/N-RAW, wrong folder number, and path traversal */
    assert(z8_airdrop_resolve_dcf_file(&sess, make_handle(0u, 100u, 2u),
                                       Z8_AD_KIND_NEF, ep,
                                       "A:\\DCIM\\100NCZ_8\\DSC_0002.NEF",
                                       rpath, bname, &fmt, &fsz) < 0);
    assert(z8_airdrop_resolve_dcf_file(&sess, make_handle(0u, 100u, 1u),
                                       Z8_AD_KIND_JPEG | 0x0004u, ep,
                                       "A:\\DCIM\\100NCZ_8\\DSC_0001.JPG",
                                       rpath, bname, &fmt, &fsz) < 0);
    assert(z8_airdrop_resolve_dcf_file(&sess, make_handle(0u, 101u, 1u),
                                       Z8_AD_KIND_JPEG, ep,
                                       "A:\\DCIM\\100NCZ_8\\DSC_0001.JPG",
                                       rpath, bname, &fmt, &fsz) < 0);
    assert(z8_airdrop_resolve_dcf_file(&sess, make_handle(0u, 100u, 1u),
                                       Z8_AD_KIND_JPEG, ep,
                                       "A:\\DCIM\\..\\100NCZ_8\\DSC_0001.JPG",
                                       rpath, bname, &fmt, &fsz) < 0);

    mock_env_destroy(&env);
    printf("[PASS] Test 2: Z8 8-char DCF (100NCZ_8) .JPG, NEF+JPEG, .HIF & NEF+HEIF resolution\n");
}

/* =========================================================================
 * TEST 3: 50 Consecutive Multi-Session Stress Test (pt181 Bug #1 Fix!)
 * ========================================================================= */
/* Leave the GUI idle until the worker has closed the files. Inspect only
 * slots published by the worker. No event can wrap over an unread slot. */
static void wait_for_queued_completion(Z8AirDropSession *s)
{
    uint32_t tail = __atomic_load_n(&s->ev_tail, __ATOMIC_ACQUIRE);
    for (unsigned spin = 0; spin < 6000; ++spin) {
        uint32_t head = __atomic_load_n(&s->ev_head, __ATOMIC_ACQUIRE);
        uint32_t count = head - tail;
        assert(count <= Z8_AD_EV_RING_CAP);
        if (count && s->ev_ring[(head - 1u) % Z8_AD_EV_RING_CAP].kind == Z8_AD_EV_RETIRED) {
            const Z8AdEventSlot *end = &s->ev_ring[(head - 1u) % Z8_AD_EV_RING_CAP];
            assert(count >= 3u && end->id == s->core.live && end->value == Z8_AD_EV_DONE);
            const Z8AdEventSlot *last = &s->ev_ring[(head - 2u) % Z8_AD_EV_RING_CAP];
            assert(last->kind == Z8_AD_EV_PROGRESS && last->id == end->id);
            uint64_t size = 0;
            for (uint32_t i = 0; i < count - 2u; ++i) {
                const Z8AdEventSlot *ev = &s->ev_ring[(tail + i) % Z8_AD_EV_RING_CAP];
                assert(ev->id == end->id);
                if (ev->kind == Z8_AD_EV_ACCEPT) {
                    assert(!size && ev->value);
                    size = ev->value;
                } else if (ev->kind == Z8_AD_EV_PROGRESS) {
                    assert(ev->value < size);
                } else {
                    assert(!size && ev->kind == Z8_AD_EV_SYNTH);
                }
            }
            assert(size && last->value == size);
            assert(!__atomic_load_n(&s->req_id, __ATOMIC_ACQUIRE));
            return;
        }
        usleep(300);
    }
    assert(0 && "worker blocked on GUI delivery");
}

static void test_50_consecutive_multisessions(void)
{
    MockZ8Env env;
    mock_env_init(&env);
    Z8AdHal hal;
    mock_bind_hal(&env, &hal, Z8_AD_BACKEND_HW, 1u);

    /* 320 KiB external tar.gz (> 2 x 128 KiB streaming chunks) */
    size_t blob_len = 0u;
    const uint32_t tar_len = 320u * 1024u;
    uint8_t *blob = build_airdrop_blob(tar_len, 0u, 0u, 0, 0, &blob_len);
    mock_add_file(&env, "A:\\FWEXT\\AIRDROP.BIN", blob, blob_len);

    /* Eight 128 KiB chunks can fill the GUI ring before the next refresh. */
    const size_t photo_len = 1024u * 1024u;
    uint8_t *photo_jpg = (uint8_t *)malloc(photo_len);
    uint8_t *photo_hif = (uint8_t *)malloc(photo_len);
    assert(photo_jpg && photo_hif);
    for (size_t i = 0; i < photo_len; ++i) {
        photo_jpg[i] = (uint8_t)((i * 37u + (i >> 14) + 3u) & 0xFFu);
        photo_hif[i] = (uint8_t)((i * 73u + (i >> 14) + 9u) & 0xFFu);
    }
    mock_add_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0001.JPG", photo_jpg, photo_len);
    mock_add_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0002.HIF", photo_hif, photo_len);

    Z8AirDropSession sess;
    z8_airdrop_session_init(&sess, &hal);

    uint32_t prev_seq = 0u;

    /* Keep the GUI saturation case. Also bracket both the first and second
     * full-slot boundary in both still formats before injecting bad replies. */
    for (int iter = 0; iter < 55; ++iter) {
        int fault = iter < 50 ? SEND_NORMAL : iter - 49;
        if (iter == 16 || iter == 17) fault = SEND_SHORT_READ;
        atomic_store(&env.send_fault, fault);
        int use_heif = (iter % 2) == 1;
        size_t expected = photo_len;
        if (iter >= 2 && iter < 16) {
            int edge = (iter - 2) / 2;
            if (edge < 6) expected = (1u + edge / 3) * TEST_BODY_BYTES - 1u + edge % 3;
            mock_add_file(&env, use_heif ? "A:\\DCIM\\100NCZ_8\\DSC_0002.HIF"
                                         : "A:\\DCIM\\100NCZ_8\\DSC_0001.JPG",
                          use_heif ? photo_hif : photo_jpg, expected);
        }
        pthread_mutex_lock(&env.lock);
        env.pb_item_valid       = 1;
        env.pb_item.handle      = make_handle(0u, 100u, use_heif ? 2u : 1u);
        env.pb_item.kinds       = use_heif ? Z8_AD_KIND_HEIF : (Z8_AD_KIND_NEF | Z8_AD_KIND_JPEG);
        env.pb_item.view_active = 1u;
        env.pb_item.fingerprint = 0x90000000ull + (uint64_t)iter;
        snprintf(env.pb_item.dcf_path, sizeof(env.pb_item.dcf_path), "%s",
                 use_heif ? "A:\\DCIM\\100NCZ_8\\DSC_0002.HIF"
                          : "A:\\DCIM\\100NCZ_8\\DSC_0001.NEF");
        pthread_mutex_unlock(&env.lock);

        /* After session 0, simulate clobbered hardware SDIO phase register (0xFF)
         * to prove Z8AirDropSession persists factory phase 0x4B across all 50 sessions! */
        if (iter == 1) {
            atomic_store(&env.sdio_phase_reg, 0xFFu);
        }

        /* Inject -41 E_OBJ task dormancy lag every 3rd session! */
        if ((iter % 3) == 2) {
            atomic_store(&env.inject_eobj_count, 2);
        }

        assert(z8_airdrop_open(&sess) == 1);

        /* Poll until 2 peers ("MACBOOK PRO", "MAC STUDIO") discovered */
        int found_peers = 0;
        for (int spin = 0; spin < 4000; ++spin) {
            z8_airdrop_step(&sess);
            if (__atomic_load_n(&sess.peer_cnt, __ATOMIC_ACQUIRE) >= 2u &&
                __atomic_load_n(&sess.stage, __ATOMIC_ACQUIRE) == Z8_AD_STAGE_READY) {
                found_peers = 1;
                break;
            }
            usleep(300);
        }
        assert(found_peers == 1);
        /* Both GUI rows must come from the current worker's publication. */
        assert(strcmp(sess.peers[0], "MACBOOK PRO") == 0);
        assert(strcmp(sess.peers[1], "MAC STUDIO") == 0);
        assert(sess.diag_cnt == 0u);
        assert(atomic_load(&env.linux_observed_phase) == 0x4Bu);
        assert(sess.active_format == (use_heif ? Z8_AD_FMT_HEIF : Z8_AD_FMT_JPEG));

        /* Pick peer (alternating MACBOOK PRO and MAC STUDIO) & confirm Send */
        uint32_t target_peer = (uint32_t)(iter & 1);
        z8_airdrop_activate_item(&sess, target_peer);
        assert(sess.core.state == Z8_AD_UI_ASK);
        /* Force the GUI to run between a successful transfer and the file closing.
         * Odd iterations reopen immediately, with no poll before the next open. */
        if (iter == 1) atomic_store(&env.defer_photo_close, 1);
        z8_airdrop_activate_item(&sess, 1u); /* Send */
        assert(sess.core.state == Z8_AD_UI_WAIT || sess.core.state == Z8_AD_UI_SEND);
        if (iter == 0) wait_for_queued_completion(&sess);

        if (iter == 1) {
            for (int spin = 0; spin < 4000 && !atomic_load(&env.closing_photo); ++spin) {
                z8_airdrop_step(&sess);
                usleep(300);
            }
            assert(atomic_load(&env.closing_photo));
            z8_airdrop_step(&sess);
            assert(sess.core.state == Z8_AD_UI_SEND && sess.core.live != 0);
            atomic_store(&env.defer_photo_close, 0);
        }

        /* Poll until transfer completes 100% */
        int transfer_done = 0;
        for (int spin = 0; spin < 4000; ++spin) {
            z8_airdrop_step(&sess);
            if (sess.core.state == Z8_AD_UI_END) {
                transfer_done = 1;
                break;
            }
            usleep(300);
        }
        assert(transfer_done == 1);
        int capped = fault == SEND_CAPPED_READER && TEST_BODY_BYTES > Z8_AD_STREAM_CHUNK_BYTES;
        if ((fault >= SEND_EARLY_DONE && fault <= SEND_PENDING_SLOT) || capped) {
            assert(sess.core.result == Z8_AD_RES_ERROR);
            assert(!sess.core.live);
            assert(z8_airdrop_percent(&sess.core) < 100u);
            if (capped) assert(!atomic_load(&env.linux_file_bytes_rx));
            z8_airdrop_activate_item(&sess, 0u);
            assert(sess.core.state == Z8_AD_UI_OFF);
            continue;
        }
        assert(sess.core.result == Z8_AD_RES_DONE);
        assert(!sess.core.live && !__atomic_load_n(&sess.req_id, __ATOMIC_ACQUIRE));
        assert(z8_airdrop_percent(&sess.core) == 100u);
        assert(atomic_load(&env.linux_file_bytes_rx) == expected);
        assert(memcmp(env.linux_rx_file_copy,
                      use_heif ? photo_hif : photo_jpg,
                      expected) == 0);

        /* Verify strictly monotonic cmd_seq across sessions */
        assert(sess.next_cmd_seq > prev_seq);
        prev_seq = sess.next_cmd_seq;

        /* Close SHARE dialog */
        z8_airdrop_activate_item(&sess, 0u);
        assert(sess.core.state == Z8_AD_UI_OFF);

        /* On odd iterations, test rapid reopen BEFORE reaping completes;
         * on even iterations, drain worker cleanly before next iteration. */
        if ((iter & 1) == 0) {
            int reaped = 0;
            for (int spin = 0; spin < 2000; ++spin) {
                z8_airdrop_step(&sess);
                if (sess.worker.id == 0) {
                    reaped = 1;
                    break;
                }
                usleep(300);
            }
            assert(reaped == 1);
        }
    }

    /* Drain after the final malformed reply. */
    for (int spin = 0; spin < 2000; ++spin) {
        z8_airdrop_step(&sess);
        if (sess.worker.id == 0) break;
        usleep(300);
    }
    assert(sess.worker.id == 0);
    assert(sess.session_open_count == 55u);
    assert(sess.worker_reap_eobj_retries >= 30u); /* E_OBJ -41 retries exercised! */
    assert(env.shm_alloc_calls == 1u);            /* Single 256 KiB oscom allocation! */
    assert(env.sh_launch_count == 1u);            /* Daemon persisted cleanly in IDLE_STOCK! */
    assert(atomic_load(&env.linux_tar_bytes_rx) == tar_len);
    assert(atomic_load(&env.sleep_mask) == 0u);

    free(photo_jpg);
    free(photo_hif);
    free(blob);
    mock_env_destroy(&env);
    printf("[PASS] Test 3: 50 SHARE sessions, 1 stale status, 3 incomplete transfers and 1 capped reader (%u KiB)\n",
           (unsigned)Z8_AD_BODY_CHUNK_KIB);
}

/* =========================================================================
 * TEST 4: System Event 7 Shutdown Interruption in All 4 Active States
 *         + Hung Linux Daemon Bounded <= 400 ms Verification (Bug #2 Fix!)
 * ========================================================================= */
static void test_system_event7_shutdown_all_states(void)
{
    static const int k_states[4] = {
        (int)ZR_AD_ST_LOADING_NEXMON,
        (int)ZR_AD_ST_SCANNING,
        (int)ZR_AD_ST_ASKING,
        (int)ZR_AD_ST_UPLOADING
    };
    static const char *k_names[4] = {
        "LOADING_NEXMON", "SCANNING", "ASKING", "UPLOADING"
    };

    for (int sidx = 0; sidx < 4; ++sidx) {
        MockZ8Env env;
        mock_env_init(&env);
        Z8AdHal hal;
        mock_bind_hal(&env, &hal, Z8_AD_BACKEND_HW, 1u);

        size_t blob_len = 0u;
        uint8_t *blob = build_airdrop_blob(65536u, 0u, 0u, 0, 0, &blob_len);
        mock_add_file(&env, "A:\\FWEXT\\AIRDROP.BIN", blob, blob_len);

        uint8_t *photo = (uint8_t *)calloc(1u, 512u * 1024u);
        assert(photo != NULL);
        mock_add_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0010.JPG", photo, 512u * 1024u);

        env.pb_item_valid       = 1;
        env.pb_item.handle      = make_handle(0u, 100u, 10u);
        env.pb_item.kinds       = Z8_AD_KIND_JPEG;
        env.pb_item.view_active = 1u;
        env.pb_item.fingerprint = 0xABC000ull + (uint64_t)sidx;
        snprintf(env.pb_item.dcf_path, sizeof(env.pb_item.dcf_path),
                 "A:\\DCIM\\100NCZ_8\\DSC_0010.JPG");

        int target_st = k_states[sidx];
        atomic_store(&env.linux_pause_at_state,
                     (target_st <= (int)ZR_AD_ST_SCANNING) ? target_st : 0);

        Z8AirDropSession sess;
        z8_airdrop_session_init(&sess, &hal);
        assert(z8_airdrop_open(&sess) == 1);

        if (target_st > (int)ZR_AD_ST_SCANNING) {
            /* Advance to READY, pick peer 0, confirm Send, pause at ASKING or UPLOADING */
            for (int spin = 0; spin < 3000; ++spin) {
                z8_airdrop_step(&sess);
                if (__atomic_load_n(&sess.peer_cnt, __ATOMIC_ACQUIRE) >= 1u) break;
                usleep(300);
            }
            assert(__atomic_load_n(&sess.peer_cnt, __ATOMIC_ACQUIRE) >= 1u);
            atomic_store(&env.linux_pause_at_state, target_st);
            z8_airdrop_activate_item(&sess, 0u);
            z8_airdrop_activate_item(&sess, 1u);
        }

        /* Wait until mock Linux daemon actually enters target_st */
        int reached = 0;
        for (int spin = 0; spin < 3000; ++spin) {
            z8_airdrop_step(&sess);
            uint8_t *published = sess.shm_aligned;
            if (published) {
                assert(published == env.shm_base);
                volatile struct zr_ad_linux_stat *ls = ZR_AD_LINUX_PTR(published);
                if ((int)ls->linux_state == target_st) {
                    reached = 1;
                    break;
                }
            }
            usleep(300);
        }
        assert(reached == 1);

        /* On UPLOADING test, also simulate hung Linux daemon to prove <= 400 ms ceiling! */
        if (target_st == (int)ZR_AD_ST_UPLOADING) {
            atomic_store(&env.linux_hang_on_shutdown, 1);
        }

        /* Fire System Event 7 (camera shutdown / standby)! */
        z8_airdrop_on_system_event(&sess, Z8_AD_SYS_EVENT_SHUTDOWN);

        volatile struct zr_ad_main_ctrl *mc = ZR_AD_MAIN_PTR(env.shm_base);
        assert(mc->abort_flag == 1u);
        assert(mc->cmd == ZR_AD_CMD_SHUTDOWN_EXIT);
        assert(sess.last_shutdown_elapsed_us <= Z8_AD_SHUTDOWN_BUDGET_US);
        assert(!z8_airdrop_is_open(&sess));
        assert(atomic_load(&env.ble_adv_state) == 1u);
        assert(atomic_load(&env.wl_regon_pin) == 0u);
        assert(atomic_load(&env.sleep_mask) == 0u);

        atomic_store(&env.linux_hang_on_shutdown, 0);
        atomic_store(&env.linux_pause_at_state, 0);
        for (int spin = 0; spin < 1000; ++spin) {
            z8_airdrop_step(&sess);
            if (sess.worker.id == 0) break;
            usleep(300);
        }
        assert(sess.worker.id == 0);

        /* Test Event 15 (standby cancel / resume) allows reopening cleanly! */
        z8_airdrop_on_system_event(&sess, Z8_AD_SYS_EVENT_RESUME_DONE);
        assert(sess.standby_latched == 0u);

        free(photo);
        free(blob);
        mock_env_destroy(&env);
        (void)k_names;
    }
    printf("[PASS] Test 4: System Event 7 shutdown during LOADING_NEXMON, SCANNING, ASKING, UPLOADING (<= 400 ms bounded, sleep inhibit released)\n");
}

/* =========================================================================
 * TEST 5: Card Removal & Shutter Half-Press (m55_rec) Preemption
 * ========================================================================= */
/* The worker may have published EXIT and received its acknowledgement
 * before the GUI notices the same half-press. No daemon remains to
 * acknowledge a second command. */
static void test_halfpress_exit_handoff(void)
{
    MockZ8Env env;
    mock_env_init(&env);
    Z8AdHal hal;
    mock_bind_hal(&env, &hal, Z8_AD_BACKEND_HW, 1u);
    Z8AirDropSession sess;
    z8_airdrop_session_init(&sess, &hal);

    uint8_t *page = calloc(1u, ZR_AD_SHM_SIZE);
    assert(page);
    sess.shm_aligned = page;
    volatile struct zr_ad_main_ctrl *mc = ZR_AD_MAIN_PTR(page);
    volatile struct zr_ad_linux_stat *ls = ZR_AD_LINUX_PTR(page);
    mc->cmd = ZR_AD_CMD_SHUTDOWN_EXIT;
    mc->cmd_seq = 37u;
    mc->abort_flag = 1u;
    sess.last_shutdown_cmd_seq = sess.next_cmd_seq = 37u;
    ls->cmd_ack_seq = 37u;
    ls->linux_state = ZR_AD_ST_IDLE_STOCK;

    z8_airdrop_on_system_event(&sess, Z8_AD_SYS_EVENT_MODE_SWITCH);
    assert(mc->cmd_seq == 37u && sess.next_cmd_seq == 37u);
    assert(sess.last_shutdown_cmd_seq == 37u && mc->abort_flag == 1u);
    assert(sess.last_shutdown_elapsed_us < 50000u);
    assert(atomic_load(&env.sleep_mask) == 0u);

    /* A recycled page alone is not proof of an exit in this session. */
    sess.last_shutdown_cmd_seq = 0u;
    z8_airdrop_on_system_event(&sess, Z8_AD_SYS_EVENT_MODE_SWITCH);
    assert(mc->cmd_seq == 38u && sess.last_shutdown_cmd_seq == 38u);
    assert(sess.last_shutdown_elapsed_us <= Z8_AD_SHUTDOWN_BUDGET_US);
    free(page);
    mock_env_destroy(&env);
}

static void test_card_removal_and_halfpress_preempt(void)
{
    MockZ8Env env;
    mock_env_init(&env);
    Z8AdHal hal;
    mock_bind_hal(&env, &hal, Z8_AD_BACKEND_HW, 1u);

    size_t blob_len = 0u;
    uint8_t *blob = build_airdrop_blob(32768u, 0u, 0u, 0, 0, &blob_len);
    mock_add_file(&env, "A:\\FWEXT\\AIRDROP.BIN", blob, blob_len);

    uint8_t *photo = (uint8_t *)calloc(1u, 384u * 1024u);
    assert(photo != NULL);
    mock_add_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0020.JPG", photo, 384u * 1024u);

    env.pb_item_valid       = 1;
    env.pb_item.handle      = make_handle(0u, 100u, 20u);
    env.pb_item.kinds       = Z8_AD_KIND_JPEG;
    env.pb_item.view_active = 1u;
    env.pb_item.fingerprint = 0x777777ull;
    snprintf(env.pb_item.dcf_path, sizeof(env.pb_item.dcf_path),
             "A:\\DCIM\\100NCZ_8\\DSC_0020.JPG");

    Z8AirDropSession sess;
    z8_airdrop_session_init(&sess, &hal);

    /* 5a. Card removal during active session -> Z8_AD_RES_CARD */
    assert(z8_airdrop_open(&sess) == 1);
    for (int spin = 0; spin < 3000; ++spin) {
        z8_airdrop_step(&sess);
        if (__atomic_load_n(&sess.peer_cnt, __ATOMIC_ACQUIRE) >= 1u) break;
        usleep(300);
    }
    atomic_store(&env.linux_pause_at_state, (int)ZR_AD_ST_UPLOADING);
    z8_airdrop_activate_item(&sess, 0u);
    z8_airdrop_activate_item(&sess, 1u);
    for (int spin = 0; spin < 2000; ++spin) {
        z8_airdrop_step(&sess);
        if (sess.core.state == Z8_AD_UI_SEND && atomic_load(&env.linux_file_bytes_rx)) break;
        usleep(300);
    }
    assert(sess.core.state == Z8_AD_UI_SEND);
    assert(atomic_load(&env.linux_file_bytes_rx) == TEST_BODY_BYTES);

    /* Pull CFexpress Card A! */
    atomic_store(&env.card_ok[0], 0u);
    z8_airdrop_step(&sess);
    assert(sess.core.state == Z8_AD_UI_END);
    assert(sess.core.result == Z8_AD_RES_CARD);
    atomic_store(&env.linux_pause_at_state, 0);
    z8_airdrop_close(&sess);
    for (int spin = 0; spin < 2000; ++spin) {
        z8_airdrop_step(&sess);
        if (sess.worker.id == 0) break;
        usleep(300);
    }
    assert(sess.worker.id == 0);

    /* 5b. Re-insert Card A, reopen, then half-press shutter (m55_rec) -> immediate exit */
    atomic_store(&env.card_ok[0], 1u);
    atomic_fetch_add(&env.card_epoch[0], 5000000ull);
    atomic_fetch_add(&env.clock_us, 10000000ull);
    env.pb_item.fingerprint = 0x888888ull;

    assert(z8_airdrop_open(&sess) == 1);
    for (int spin = 0; spin < 3000; ++spin) {
        z8_airdrop_step(&sess);
        if (__atomic_load_n(&sess.peer_cnt, __ATOMIC_ACQUIRE) >= 1u) break;
        usleep(300);
    }
    assert(__atomic_load_n(&sess.peer_cnt, __ATOMIC_ACQUIRE) >= 1u);

    uint32_t prev_exit_cmds = atomic_load(&env.linux_shutdown_exit_cmds);
    atomic_store(&env.rec_or_halfpress, 1u);
    z8_airdrop_step(&sess);

    assert(!z8_airdrop_is_open(&sess));
    assert(sess.last_shutdown_elapsed_us <= Z8_AD_SHUTDOWN_BUDGET_US);
    assert(atomic_load(&env.sleep_mask) == 0u);
    for (int spin = 0; spin < 1000; ++spin) {
        if (sess.worker.id == 0) break;
        z8_airdrop_step(&sess);
        usleep(300);
    }
    assert(sess.worker.id == 0);
    assert(atomic_load(&env.linux_shutdown_exit_cmds) == prev_exit_cmds + 1u);
    assert(sess.last_shutdown_cmd_seq == sess.next_cmd_seq);
    assert(sess.last_shutdown_cmd_seq == ZR_AD_MAIN_PTR(env.shm_base)->cmd_seq);

    free(photo);
    free(blob);
    mock_env_destroy(&env);
    printf("[PASS] Test 5: CFexpress/SD card removal & shutter half-press (m55_rec) preemption\n");
}

/* =========================================================================
 * TEST 6: Dual-Screen Rear LCD (1024x682) Touch + EVF (720x480) Key-Only Flow
 *         + OpenVG Handle Leak Audit + 4 Diagnostic PNG/PPM Screenshots
 * ========================================================================= */

static uint32_t g_mock_vg_next_handle = 1u;
static uint32_t mock_vg_create_path(uintptr_t fn) { (void)fn; return ++g_mock_vg_next_handle; }
static void     mock_vg_destroy_path(uint32_t h)  { assert(h > 1u); }
static void     mock_vg_clear_path(uint32_t h, uint32_t c) { assert(h > 1u && c == 0xFFFu); }
static void     mock_vg_append_path(uint32_t h, int32_t n, const uint8_t *s, const void *c)
{
    assert(h > 1u && n > 0 && (n % 5) == 0 && s != NULL && c != NULL);
}
static void     mock_vg_draw_path(uint32_t h, uint32_t m) { assert(h > 1u && m == 2u); }
static uint32_t mock_vg_create_paint(void) { return ++g_mock_vg_next_handle; }
static void     mock_vg_destroy_paint(uint32_t h) { assert(h > 1u); }
static void     mock_vg_set_paint(uint32_t h, uint32_t m) { (void)h; assert(m == 2u); }
static uint32_t mock_vg_get_paint(uint32_t m) { assert(m == 2u); return 77u; }
static void     mock_vg_set_param_i(uint32_t p, uint32_t t, int32_t v) { assert(p > 1u); (void)t; (void)v; }
static void     mock_vg_set_param_fv(uint32_t p, uint32_t t, int32_t c, const void *v) { assert(p > 1u && c == 4 && v != NULL); (void)t; }
static void     mock_vg_clear(int32_t x, int32_t y, int32_t w, int32_t h) { (void)x; (void)y; assert(w > 0 && h > 0); }
static void     mock_vg_set_fv(uint32_t t, int32_t c, const void *v) { (void)t; assert(c == 4 && v != NULL); }
static uint32_t mock_vg_get_error(void) { return 0u; }
static uint32_t mock_vg_create_img(uint32_t f, int32_t w, int32_t h, uint32_t q) { assert(f == 193u && w > 0 && h > 0); (void)q; return ++g_mock_vg_next_handle; }
static void     mock_vg_destroy_img(uint32_t h) { assert(h > 1u); }
static void     mock_vg_img_subdata(uint32_t h, const void *d, int32_t st, uint32_t f, int32_t x, int32_t y, int32_t w, int32_t hh)
{
    assert(h > 1u && d != NULL && st < 0 && f == 193u && w > 0 && hh > 0);
    (void)x; (void)y;
}
static void     mock_vg_set_pixels(int32_t dx, int32_t dy, uint32_t img, int32_t sx, int32_t sy, int32_t w, int32_t h)
{
    assert(img > 0u && w > 0 && h > 0);
    (void)dx; (void)dy; (void)sx; (void)sy;
}

static void assert_playback_keys_pass_through(Z8AirDropSession *s)
{
    /* No physical input can start the radio or steal ordinary playback. */
    static const uint32_t keys[] = {0x28b, 0x2ae, 0x2cb, 0x8000, 0x27e,
                                    0x283, 0x284, 0x285, 0x286, 0x29d, 0x29e, 0x29f, 0x2a0};
    uint32_t sessions = s->session_open_count;
    for (unsigned i = 0; i < sizeof keys / sizeof *keys; ++i)
        assert(z8_airdrop_ui_key(s, keys[i]) == 0);
    assert(!z8_airdrop_is_open(s) && sessions == s->session_open_count);
}

static void open_on_lcd_continue_on_evf(MockZ8Env *env, Z8AirDropSession *s)
{
    assert_playback_keys_pass_through(s);
    atomic_store(&env->display_target, Z8_AD_TARGET_LCD);
    z8_airdrop_ui_set_output(s, Z8_AD_TARGET_LCD, s->output_epoch + 1);
    assert(z8_airdrop_ui_touch(s, s->output_epoch, 1, 1, 896, 534, 1024, 682));
    assert(z8_airdrop_ui_touch(s, s->output_epoch, 0, 0, 896, 534, 1024, 682));
    assert(s->core.state == Z8_AD_UI_PICK);
    atomic_store(&env->display_target, Z8_AD_TARGET_EVF);
    z8_airdrop_ui_set_output(s, Z8_AD_TARGET_EVF, s->output_epoch + 1);
}

static void test_dual_screen_ui_and_export_previews(void)
{
    MockZ8Env env;
    mock_env_init(&env);
    Z8AdHal hal;
    mock_bind_hal(&env, &hal, Z8_AD_BACKEND_SIM, 0u);

    size_t blob_len = 0u;
    uint8_t *blob = build_airdrop_blob(16384u, Z8_AD_BLOB_FLAG_PLACEHOLDER_RADIO, 0u, 0, 0, &blob_len);
    mock_add_file(&env, "A:\\FWEXT\\AIRDROP.BIN", blob, blob_len);

    const size_t hif_size = 8400000u; /* 8.0 MiB 10-bit HEIF */
    uint8_t *hif_buf = (uint8_t *)calloc(1u, hif_size);
    assert(hif_buf != NULL);
    mock_add_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0007.HIF", hif_buf, hif_size);

    env.pb_item_valid       = 1;
    env.pb_item.handle      = make_handle(0u, 100u, 7u);
    env.pb_item.kinds       = Z8_AD_KIND_HEIF;
    env.pb_item.view_active = 1u;
    env.pb_item.fingerprint = 0x12345678ull;
    snprintf(env.pb_item.dcf_path, sizeof(env.pb_item.dcf_path),
             "A:\\DCIM\\100NCZ_8\\DSC_0007.HIF");

    Z8AirDropSession sess;
    z8_airdrop_session_init(&sess, &hal);

    (void)mkdir("previews", 0755);

    uint8_t *lcd_rgba = (uint8_t *)malloc(1024u * 682u * 4u);
    uint8_t *evf_rgba = (uint8_t *)malloc(1280u * 960u * 4u);
    assert(lcd_rgba && evf_rgba);

    Z8AdCanvas canvas;
    Z8AdRgbaCanvas rgba_state;

    /* 6a. Rear LCD (1024x682) touch above the photo data:
     * Logical pill (568..692, 352..400) -> on 1024x682 center is (896, 534) */
    atomic_store(&env.display_target, Z8_AD_TARGET_LCD);
    z8_airdrop_ui_set_output(&sess, Z8_AD_TARGET_LCD, 1u);

    assert_playback_keys_pass_through(&sess);
    /* Touch outside pill -> not consumed (0) */
    assert(z8_airdrop_ui_touch(&sess, 1u, 1u, 1u, 100, 100, 1024u, 682u) == 0);
    assert(!z8_airdrop_is_open(&sess));

    /* The stock footer starts near line 594. Keep the entire area below
     * line 575 unchanged and make the former shortcut position pass through. */
    memset(lcd_rgba, 0x55, 1024u * 682u * 4u);
    z8_ad_canvas_init_rgba(&canvas, &rgba_state, lcd_rgba, 1024u, 682u, Z8_AD_TARGET_LCD, 1);
    z8_airdrop_ui_render(&sess, &canvas);
    assert(rgba_state.rects_drawn > 0);
    /* Both inks must survive on a photo and the gaps must remain transparent. */
    unsigned black = 0, white = 0, clear = 0;
    for (unsigned y=505; y<559; ++y) for (unsigned x=872; x<926; ++x) {
        uint8_t v = lcd_rgba[(y*1024u+x)*4u];
        black += v == 0;
        white += v == 255;
        clear += v == 0x55;
    }
    assert(black > 200 && white > 300 && clear > 500);
    for (size_t i = 576u * 1024u * 4u; i < 682u * 1024u * 4u; ++i)
        assert(lcd_rgba[i] == 0x55);
    assert(!z8_airdrop_ui_touch(&sess, 1u, 1u, 1u, 896, 622, 1024u, 682u));
    assert(!z8_airdrop_ui_touch(&sess, 1u, 0u, 0u, 896, 622, 1024u, 682u));
    assert(!z8_airdrop_is_open(&sess));

    paint_simulated_playback_backdrop(lcd_rgba, 1024u, 682u, 0);
    z8_ad_canvas_init_rgba(&canvas, &rgba_state, lcd_rgba, 1024u, 682u, Z8_AD_TARGET_LCD, 1);
    canvas.language = 8;
    z8_airdrop_ui_render(&sess, &canvas);
    save_rgba_png_and_ppm("previews/00_shortcut.png", "previews/00_shortcut.ppm",
                          lcd_rgba, 1024u, 682u);

    /* Touch press + release inside SHARE pill -> opens AirDrop! */
    assert(z8_airdrop_ui_touch(&sess, 1u, 1u, 1u, 896, 534, 1024u, 682u) == 1);
    assert(z8_airdrop_ui_touch(&sess, 1u, 0u, 0u, 896, 534, 1024u, 682u) == 1);
    assert(z8_airdrop_is_open(&sess));

    /* Advance simulated clock into SCANNING (200 ms) -> Screenshot #1 */
    atomic_fetch_add(&env.clock_us, 200000ull);
    z8_airdrop_step(&sess);
    assert(sess.stage == Z8_AD_STAGE_SCANNING);

    paint_simulated_playback_backdrop(lcd_rgba, 1024u, 682u, 0);
    z8_ad_canvas_init_rgba(&canvas, &rgba_state, lcd_rgba, 1024u, 682u, Z8_AD_TARGET_LCD, 1);
    canvas.language = 8;
    z8_airdrop_ui_render(&sess, &canvas);
    assert(rgba_state.rects_drawn > 50u);
    save_rgba_png_and_ppm("previews/z8_lcd_1024x682_01_scanning.png",
                          "previews/z8_lcd_1024x682_01_scanning.ppm",
                          lcd_rgba, 1024u, 682u);

    /* Advance simulated clock to READY (peers discovered) -> Screenshot #2 */
    atomic_fetch_add(&env.clock_us, 200000ull);
    z8_airdrop_step(&sess);
    assert(sess.stage == Z8_AD_STAGE_READY && sess.peer_cnt == 4u);

    paint_simulated_playback_backdrop(lcd_rgba, 1024u, 682u, 0);
    z8_ad_canvas_init_rgba(&canvas, &rgba_state, lcd_rgba, 1024u, 682u, Z8_AD_TARGET_LCD, 1);
    canvas.language = 8;
    z8_airdrop_ui_render(&sess, &canvas);
    save_rgba_png_and_ppm("previews/z8_lcd_1024x682_02_device_pick.png",
                          "previews/z8_lcd_1024x682_02_device_pick.ppm",
                          lcd_rgba, 1024u, 682u);

    Z8AirDropSession long_names = sess;
    strcpy(long_names.peers[0], "WWWWWWWWWWWWWWWW");
    strcpy(long_names.peers[1], "YCX MacBook Pro");
    long_names.live.kind = Z8_AD_LIVE_BURST;
    long_names.live.burst_count = 12;
    long_names.live.send_as_live = 1;
    z8_airdrop_ui_render(&long_names, &canvas);
    save_rgba_png_and_ppm("previews/09_live.png", "previews/09_live.ppm",
                          lcd_rgba, 1024u, 682u);

    /* Test OpenVG backend (Z8AdVgCanvas) on the exact same Device Pick frame! */
    Z8AdVgProfile vg_prof;
    memset(&vg_prof, 0, sizeof(vg_prof));
    vg_prof.vgGetError        = (uintptr_t)mock_vg_get_error;
    vg_prof.vgSetfv           = (uintptr_t)mock_vg_set_fv;
    vg_prof.vgClear           = (uintptr_t)mock_vg_clear;
    vg_prof.vgClearPath       = (uintptr_t)mock_vg_clear_path;
    vg_prof.vgDestroyPath     = (uintptr_t)mock_vg_destroy_path;
    vg_prof.vgAppendPathData  = (uintptr_t)mock_vg_append_path;
    vg_prof.vgDrawPath        = (uintptr_t)mock_vg_draw_path;
    vg_prof.vgCreatePaint     = (uintptr_t)mock_vg_create_paint;
    vg_prof.vgDestroyPaint    = (uintptr_t)mock_vg_destroy_paint;
    vg_prof.vgSetPaint        = (uintptr_t)mock_vg_set_paint;
    vg_prof.vgGetPaint        = (uintptr_t)mock_vg_get_paint;
    vg_prof.vgSetParameteri   = (uintptr_t)mock_vg_set_param_i;
    vg_prof.vgSetParameterfv  = (uintptr_t)mock_vg_set_param_fv;
    vg_prof.vgCreateImage     = (uintptr_t)mock_vg_create_img;
    vg_prof.vgDestroyImage    = (uintptr_t)mock_vg_destroy_img;
    vg_prof.vgImageSubData    = (uintptr_t)mock_vg_img_subdata;
    vg_prof.vgSetPixels       = (uintptr_t)mock_vg_set_pixels;
    vg_prof.create_path_hook  = mock_vg_create_path;

    Z8AdCanvas vg_canvas;
    Z8AdVgCanvas vg_state;
    z8_ad_canvas_init_openvg(&vg_canvas, &vg_state, &vg_prof, 720u, 480u, Z8_AD_TARGET_LCD, 55u, 1);
    z8_airdrop_ui_render(&sess, &vg_canvas);
    uint8_t tiny_icon[16 * 16 * 4];
    memset(tiny_icon, 0xFF, sizeof(tiny_icon));
    vg_canvas.ops->blit_rgba(vg_canvas.ctx, 10, 10, 16, 16, tiny_icon, 64);
    assert(vg_state.draws_submitted > 0u);
    assert(vg_state.paths_created == vg_state.paths_destroyed);
    assert(vg_state.paints_created == vg_state.paints_destroyed);
    assert(vg_state.images_created == 1u && vg_state.images_destroyed == 1u);
    assert(vg_state.last_vg_error == 0u);

    assert(z8_airdrop_ui_key(&sess, Z8_AD_DEFAULT_KEY_UP));
    assert(sess.core.focus == 3u); /* The list wraps. MENU is the only cancel. */
    assert(z8_airdrop_ui_key(&sess, Z8_AD_DEFAULT_KEY_DOWN));
    assert(sess.core.focus == 0u);
    /* Gaps consume a tap without selecting a receiver. */
    assert(z8_airdrop_ui_touch(&sess, 1u, 1u, 1u, 205, 179, 720u, 480u));
    assert(z8_airdrop_ui_touch(&sess, 1u, 0u, 0u, 205, 179, 720u, 480u));
    assert(sess.core.state == Z8_AD_UI_PICK);
    /* Crossing a separator tracks the new row without selecting it on release. */
    assert(z8_airdrop_ui_touch(&sess, 1u, 1u, 1u, 205, 150, 720u, 480u));
    assert(z8_airdrop_ui_touch(&sess, 1u, 1u, 2u, 205, 179, 720u, 480u));
    assert(z8_airdrop_ui_touch(&sess, 1u, 1u, 2u, 205, 208, 720u, 480u));
    assert(z8_airdrop_ui_touch(&sess, 1u, 0u, 0u, 205, 208, 720u, 480u));
    assert(sess.core.focus == 1 && sess.core.state == Z8_AD_UI_PICK);
    /* Tap the first receiver row. */
    assert(z8_airdrop_ui_touch(&sess, 1u, 1u, 1u, 205, 213, 1024u, 682u) == 1);
    assert(z8_airdrop_ui_touch(&sess, 1u, 0u, 0u, 205, 213, 1024u, 682u) == 1);
    assert(sess.core.state == Z8_AD_UI_ASK && sess.core.peer == 0u && sess.core.focus == 0u);
    assert(z8_airdrop_ui_touch(&sess, 1u, 1u, 1u, 380, 320, 720u, 480u));
    assert(z8_airdrop_ui_touch(&sess, 1u, 0u, 0u, 380, 320, 720u, 480u));
    assert(sess.core.state == Z8_AD_UI_PICK && !sess.core.live);
    assert(z8_airdrop_ui_touch(&sess, 1u, 1u, 1u, 205, 150, 720u, 480u));
    assert(z8_airdrop_ui_touch(&sess, 1u, 0u, 0u, 205, 150, 720u, 480u));
    assert(sess.core.state == Z8_AD_UI_ASK && sess.core.focus == 0u);
    /* A repeated OK from the list must not confirm. Arrows do nothing here. */
    assert(z8_airdrop_ui_key(&sess, Z8_AD_DEFAULT_KEY_OK));
    assert(z8_airdrop_ui_key(&sess, Z8_AD_DEFAULT_KEY_RIGHT));
    assert(z8_airdrop_ui_key(&sess, Z8_AD_DEFAULT_KEY_OK));
    assert(sess.core.state == Z8_AD_UI_ASK && !sess.core.live);
    /* Cancel and re-enter with the D-pad. A canceled touch must not arm Send. */
    assert(z8_airdrop_ui_key(&sess, Z8_AD_DEFAULT_KEY_BACK_MENU));
    assert(sess.core.state == Z8_AD_UI_PICK && sess.core.focus == 0);
    assert(z8_airdrop_ui_key(&sess, Z8_AD_DEFAULT_KEY_RIGHT));
    assert(sess.core.state == Z8_AD_UI_ASK && sess.core.focus == 0);
    assert(z8_airdrop_ui_touch(&sess, 1u, 1u, 1u, 530, 320, 720u, 480u));
    assert(z8_airdrop_ui_touch(&sess, 1u, 0u, 9u, 530, 320, 720u, 480u));
    assert(sess.core.state == Z8_AD_UI_ASK && sess.core.focus == 0);
    assert(z8_airdrop_ui_touch(&sess, 1u, 1u, 1u, 530, 320, 720u, 480u));

    assert(z8_airdrop_ui_key(&sess, Z8_AD_DEFAULT_KEY_RIGHT));
    assert(sess.core.focus == 0u);
    /* Sliding off Send and back invalidates the press until a fresh touch. */
    assert(z8_airdrop_ui_touch(&sess, 1u, 1u, 2u, 380, 320, 720u, 480u));
    assert(z8_airdrop_ui_touch(&sess, 1u, 1u, 2u, 530, 320, 720u, 480u));
    assert(z8_airdrop_ui_touch(&sess, 1u, 0u, 0u, 530, 320, 720u, 480u));
    assert(sess.core.state == Z8_AD_UI_ASK && !sess.core.live && sess.core.focus == 0);
    assert(z8_airdrop_ui_touch(&sess, 1u, 1u, 1u, 530, 320, 720u, 480u));
    paint_simulated_playback_backdrop(lcd_rgba, 1024u, 682u, 0);
    z8_airdrop_ui_render(&sess, &canvas);
    save_rgba_png_and_ppm("previews/10_pressed.png", "previews/10_pressed.ppm",
                          lcd_rgba, 1024u, 682u);
    /* 6b. Switch to EVF (720x480 logical plane, touch disabled!) -> Screenshot #3 */
    atomic_store(&env.display_target, Z8_AD_TARGET_EVF);
    z8_airdrop_ui_set_output(&sess, Z8_AD_TARGET_EVF, 2u);

    /* Verify touch on "Cancel" button is strictly ignored while EVF is active! */
    assert(z8_airdrop_ui_touch(&sess, 2u, 1u, 1u, 340, 530, 1024u, 682u) == 1);
    assert(z8_airdrop_ui_touch(&sess, 2u, 0u, 0u, 340, 530, 1024u, 682u) == 1);
    assert(sess.core.state == Z8_AD_UI_ASK); /* Unchanged because EVF blocks touch! */

    paint_simulated_playback_backdrop(evf_rgba, 1280u, 960u, 1);
    z8_ad_canvas_init_rgba(&canvas, &rgba_state, evf_rgba, 1280u, 960u, Z8_AD_TARGET_EVF, 1);
    canvas.language = 8;
    z8_airdrop_ui_render(&sess, &canvas);
    assert(canvas.viewport.x == 0 && canvas.viewport.y == 54);
    assert(canvas.viewport.w == 1280 && canvas.viewport.h == 852);
    save_rgba_png_and_ppm("previews/z8_evf_1280x960_03_confirm_send.png",
                          "previews/z8_evf_1280x960_03_confirm_send.ppm",
                          evf_rgba, 1280u, 960u);

    /* Require explicit Send on EVF too. */
    assert(sess.touch_press_token == 0 && sess.core.focus == 0 && !sess.core.live);
    atomic_fetch_add(&env.clock_us, Z8_AD_BOUNCE_GUARD_US);
    assert(!z8_airdrop_ui_key(&sess, 0x2cb)); /* remapped zoom is never confirmation */
    assert(!sess.core.live && sess.core.state == Z8_AD_UI_ASK);
    assert(z8_airdrop_ui_key(&sess, 0x2ae) == 1);
    assert(sess.core.state == Z8_AD_UI_WAIT);

    paint_simulated_playback_backdrop(evf_rgba, 1280u, 960u, 1);
    z8_ad_canvas_init_rgba(&canvas, &rgba_state, evf_rgba, 1280u, 960u, Z8_AD_TARGET_EVF, 1);
    canvas.language = 8;
    z8_airdrop_ui_render(&sess, &canvas);
    save_rgba_png_and_ppm("previews/03_wait.png", "previews/03_wait.ppm",
                          evf_rgba, 1280u, 960u);

    /* Advance past /Ask answer (500 ms) into UPLOADING at exactly 64% (500ms + 0.64 * 1600ms = 1524ms) */
    uint64_t t_start = sess.sim_job_start_us;
    atomic_store(&env.clock_us, t_start + 550000ull);
    z8_airdrop_step(&sess);
    assert(sess.core.state == Z8_AD_UI_SEND);

    atomic_store(&env.clock_us, t_start + 500000ull + 1025000ull);
    z8_airdrop_step(&sess);
    assert(z8_airdrop_percent(&sess.core) == 64u);

    /* Switch back to Rear LCD 1024x682 -> Screenshot #4 (Uploading 64%) */
    atomic_store(&env.display_target, Z8_AD_TARGET_LCD);
    z8_airdrop_ui_set_output(&sess, Z8_AD_TARGET_LCD, 3u);

    paint_simulated_playback_backdrop(lcd_rgba, 1024u, 682u, 0);
    z8_ad_canvas_init_rgba(&canvas, &rgba_state, lcd_rgba, 1024u, 682u, Z8_AD_TARGET_LCD, 1);
    canvas.language = 8;
    z8_airdrop_ui_render(&sess, &canvas);
    save_rgba_png_and_ppm("previews/z8_lcd_1024x682_04_uploading_64pct.png",
                          "previews/z8_lcd_1024x682_04_uploading_64pct.ppm",
                          lcd_rgba, 1024u, 682u);

    /* Replay the last byte with only the active-job snapshot changed.
     * A partial phase, or one from a retired job, is not a receipt. */
    Z8AirDropSession sample = sess;
    sample.hal.backend_mode = Z8_AD_BACKEND_HW;
    sample.core.req.size = 6268820u;
    sample.core.sent = sample.core.req.size - 1u;
    assert(sample.core.live && sample.core.req.id == sample.core.live);
    assert(z8_airdrop_percent(&sample.core) == 99u);
    uint8_t *pending = malloc(1024u * 682u * 4u);
    assert(pending);
    const char *phases[] = {"UP LIVE HDR", "UPLOAD REPLY", "UPLOAD REPL", "UPLOAD REPLY"};
    for (unsigned n = 0; n < 4; ++n) {
        snprintf(sample.err_detail, sizeof(sample.err_detail), "%s", phases[n]);
        if (n == 3) sample.core.req.id++;
        paint_simulated_playback_backdrop(lcd_rgba, 1024u, 682u, 0);
        z8_airdrop_ui_render(&sample, &canvas);
        if (n == 0) {
            memcpy(pending, lcd_rgba, 1024u * 682u * 4u);
            save_rgba_png_and_ppm("previews/z8_05_sending.png", "previews/z8_05_sending.ppm",
                                  lcd_rgba, 1024u, 682u);
        } else {
            int different = memcmp(pending, lcd_rgba, 1024u * 682u * 4u) != 0;
            assert(different == (n == 1));
            if (n == 1)
                save_rgba_png_and_ppm("previews/z8_06_receipt.png", "previews/z8_06_receipt.ppm",
                                      lcd_rgba, 1024u, 682u);
        }
        assert(sample.core.state == Z8_AD_UI_SEND && sample.core.live);
    }
    free(pending);

    /* Complete the upload and close with MENU. */
    atomic_store(&env.clock_us, t_start + 2500000ull);
    z8_airdrop_step(&sess);
    assert(sess.core.state == Z8_AD_UI_END && sess.core.result == Z8_AD_RES_DONE);
    paint_simulated_playback_backdrop(lcd_rgba, 1024u, 682u, 0);
    z8_ad_canvas_init_rgba(&canvas, &rgba_state, lcd_rgba, 1024u, 682u, Z8_AD_TARGET_LCD, 1);
    canvas.language = 8;
    z8_airdrop_ui_render(&sess, &canvas);
    save_rgba_png_and_ppm("previews/07_done.png", "previews/07_done.ppm",
                          lcd_rgba, 1024u, 682u);

    assert(z8_airdrop_ui_key(&sess, Z8_AD_DEFAULT_KEY_BACK_MENU) == 1);
    assert(!z8_airdrop_is_open(&sess));

    /* 6c. Reopen on LCD, then continue with the viewfinder. */
    open_on_lcd_continue_on_evf(&env, &sess);
    assert(z8_airdrop_is_open(&sess));
    atomic_fetch_add(&env.clock_us, 400000ull);
    z8_airdrop_step(&sess);
    assert(sess.peer_cnt == 4u);

    /* Use both the sub-selector and the multi-selector. */
    assert(z8_airdrop_ui_key(&sess, 0x29e) == 1);
    assert(z8_airdrop_ui_key(&sess, Z8_AD_DEFAULT_KEY_DOWN) == 1);
    assert(sess.core.focus == 2u);
    assert(z8_airdrop_ui_key(&sess, Z8_AD_DEFAULT_KEY_OK) == 1);
    assert(sess.core.state == Z8_AD_UI_ASK && sess.core.focus == 0u);
    atomic_fetch_add(&env.clock_us, Z8_AD_BOUNCE_GUARD_US);
    assert(z8_airdrop_ui_key(&sess, Z8_AD_DEFAULT_KEY_OK) == 1);
    atomic_fetch_add(&env.clock_us, 600000ull);
    z8_airdrop_step(&sess);
    assert(sess.core.state == Z8_AD_UI_END && sess.core.result == Z8_AD_RES_DECLINED);
    paint_simulated_playback_backdrop(evf_rgba, 1280u, 960u, 1);
    z8_ad_canvas_init_rgba(&canvas, &rgba_state, evf_rgba, 1280u, 960u, Z8_AD_TARGET_EVF, 1);
    canvas.language = 8;
    z8_airdrop_ui_render(&sess, &canvas);
    save_rgba_png_and_ppm("previews/08_declined.png", "previews/08_declined.ppm",
                          evf_rgba, 1280u, 960u);

    assert(z8_airdrop_ui_key(&sess, Z8_AD_DEFAULT_KEY_OK) == 1);
    assert(!z8_airdrop_is_open(&sess));

    /* Peer 3 ("MAC MINI", SIM_PEER_LINK_LOSS at 50%) */
    open_on_lcd_continue_on_evf(&env, &sess);
    atomic_fetch_add(&env.clock_us, 400000ull);
    z8_airdrop_step(&sess);
    for (int k = 0; k < 3; ++k) assert(z8_airdrop_ui_key(&sess, Z8_AD_DEFAULT_KEY_DOWN) == 1);
    assert(sess.core.focus == 3u);
    assert(z8_airdrop_ui_key(&sess, Z8_AD_DEFAULT_KEY_OK) == 1);
    atomic_fetch_add(&env.clock_us, Z8_AD_BOUNCE_GUARD_US);
    assert(z8_airdrop_ui_key(&sess, Z8_AD_DEFAULT_KEY_OK) == 1);
    atomic_fetch_add(&env.clock_us, 600000ull);
    z8_airdrop_step(&sess);
    assert(sess.core.state == Z8_AD_UI_SEND);
    atomic_fetch_add(&env.clock_us, 900000ull);
    z8_airdrop_step(&sess);
    assert(sess.core.state == Z8_AD_UI_END && sess.core.result == Z8_AD_RES_LINK);
    assert(z8_airdrop_ui_key(&sess, Z8_AD_DEFAULT_KEY_BACK_MENU) == 1);
    assert(!z8_airdrop_is_open(&sess));

    /* A refreshed device list must never change the recipient of a pending confirmation. */
    open_on_lcd_continue_on_evf(&env, &sess);
    atomic_fetch_add(&env.clock_us, 400000ull);
    z8_airdrop_step(&sess);
    assert(z8_airdrop_ui_key(&sess, Z8_AD_DEFAULT_KEY_RIGHT));
    assert(sess.core.state == Z8_AD_UI_ASK && sess.core.focus == 0);
    assert(strcmp(sess.selected_name, "MACBOOK PRO") == 0);
    strcpy(sess.peers[0], "OTHER MAC");
    atomic_fetch_add(&env.clock_us, Z8_AD_BOUNCE_GUARD_US);
    assert(z8_airdrop_ui_key(&sess, Z8_AD_DEFAULT_KEY_OK));
    assert(sess.core.state == Z8_AD_UI_END && sess.core.result == Z8_AD_RES_PEER_CHANGED);
    assert(!sess.core.live && !sess.req_id);
    assert(z8_airdrop_ui_key(&sess, Z8_AD_DEFAULT_KEY_BACK_MENU));
    open_on_lcd_continue_on_evf(&env, &sess);
    assert(z8_airdrop_ui_key(&sess, Z8_AD_DEFAULT_KEY_BACK_MENU));
    assert_playback_keys_pass_through(&sess);

    free(lcd_rgba);
    free(evf_rgba);
    free(hif_buf);
    free(blob);
    mock_env_destroy(&env);
    printf("[PASS] Test 6: Dual-screen LCD 1024x682 touch + EVF 1280x960 key-only flow + OpenVG 0-leak audit + PNG/PPM screenshots exported\n");
}

static size_t build_mock_z8_exif_jpeg(uint8_t *out,
                                      size_t cap,
                                      const char *dt19,
                                      const char *subsec2,
                                      uint16_t orient,
                                      size_t mpf1_payload_len)
{
    assert(cap >= 1024u + mpf1_payload_len);
    memset(out, 0, cap);
    size_t p = 0u;
    out[p++] = 0xFFu; out[p++] = 0xD8u;

    /* APP1 Exif (LE "II*\0") */
    out[p++] = 0xFFu; out[p++] = 0xE1u;
    uint16_t app1_len = 240u;
    out[p++] = (uint8_t)(app1_len >> 8); out[p++] = (uint8_t)app1_len;
    memcpy(out + p, "Exif\0\0", 6u);
    uint8_t *t = out + p + 6u;
    t[0] = 'I'; t[1] = 'I'; t[2] = 42u; t[3] = 0u;
    t[4] = 8u; /* IFD0 at +8 */
    /* IFD0: 2 entries (0x0112 Orientation, 0x8769 ExifIFD -> +40) */
    t[8] = 2u; t[9] = 0u;
    t[10] = 0x12u; t[11] = 0x01u; t[12] = 3u; t[13] = 0u; t[14] = 1u;
    t[18] = (uint8_t)orient; t[19] = (uint8_t)(orient >> 8);
    t[22] = 0x69u; t[23] = 0x87u; t[24] = 4u; t[25] = 0u; t[26] = 1u;
    t[30] = 40u;
    /* ExifIFD at +40: 3 entries (0x9003 DateTimeOriginal @+90, 0x927C MakerNote @+120 len 80, 0x9291 SubSec inline) */
    t[40] = 3u;
    t[42] = 0x03u; t[43] = 0x90u; t[44] = 2u; t[46] = 20u; t[50] = 90u;
    t[54] = 0x7Cu; t[55] = 0x92u; t[56] = 7u; t[58] = 80u; t[62] = 120u;
    t[66] = 0x91u; t[67] = 0x92u; t[68] = 2u; t[70] = 3u;
    memcpy(t + 74u, subsec2, 3u);
    memcpy(t + 90u, dt19, 19u);
    t[90u + 19u] = '\0';
    memcpy(t + 120u, "Nikon\0\2\x11\0\0", 10u);
    p += app1_len - 2u;

    /* Optional APP2 MPF pointing MPF[1] to trailing sub-JPEG */
    size_t mpf_base = 0u;
    size_t mpf_ioff_pos = 0u;
    if (mpf1_payload_len > 0u) {
        out[p++] = 0xFFu; out[p++] = 0xE2u;
        uint16_t app2_len = 86u;
        out[p++] = (uint8_t)(app2_len >> 8); out[p++] = (uint8_t)app2_len;
        memcpy(out + p, "MPF\0", 4u);
        mpf_base = p + 4u;
        uint8_t *mp = out + mpf_base;
        mp[0] = 'I'; mp[1] = 'I'; mp[2] = 42u; mp[4] = 8u;
        mp[8] = 1u;
        mp[10] = 0x02u; mp[11] = 0xB0u; mp[12] = 7u; mp[14] = 32u; mp[18] = 26u;
        /* MPF[1] at mp + 26 + 16 = mp + 42 */
        uint32_t sz = (uint32_t)mpf1_payload_len;
        memcpy(mp + 42u + 4u, &sz, 4u);
        mpf_ioff_pos = mpf_base + 42u + 8u;
        p += app2_len - 2u;
    }

    /* Dummy SOS + EOI primary scan */
    out[p++] = 0xFFu; out[p++] = 0xDAu; out[p++] = 0u; out[p++] = 8u;
    p += 64u;
    out[p++] = 0xFFu; out[p++] = 0xD9u;

    if (mpf1_payload_len > 0u) {
        uint32_t rel_off = (uint32_t)(p - mpf_base);
        memcpy(out + mpf_ioff_pos, &rel_off, 4u);
        out[p + 0u] = 0xFFu; out[p + 1u] = 0xD8u;
        for (size_t k = 2u; k + 2u < mpf1_payload_len; ++k) {
            out[p + k] = (uint8_t)((k * 29u + 7u) & 0xFFu);
        }
        out[p + mpf1_payload_len - 2u] = 0xFFu;
        out[p + mpf1_payload_len - 1u] = 0xD9u;
        p += mpf1_payload_len;
    }
    return p;
}

static void test_dual_source_live_photo_and_burst_synth(void)
{
    MockZ8Env env;
    mock_env_init(&env);
    Z8AdHal hal;
    mock_bind_hal(&env, &hal, Z8_AD_BACKEND_HW, 1u);

    size_t blob_len = 0u;
    uint8_t *blob = build_airdrop_blob(64u * 1024u, 0u, 0u, 0, 0, &blob_len);
    mock_add_file(&env, "A:\\FWEXT\\AIRDROP.BIN", blob, blob_len);

    /* 7a: Native z8-extended modules/live-photo (100LIVE_ + LIVEDATA\.MAN, deferred PAIRQ still) */
    static uint8_t jpg20[TEST_BODY_BYTES + 1u];
    size_t jpg20_len = build_mock_z8_exif_jpeg(jpg20, sizeof(jpg20), "2026:12:30 00:15:10", "25", 1u, 0u);
    /* Extend the mock scan so the next slot contains just the final byte. */
    memset(jpg20 + jpg20_len - 2u, 0x56, sizeof(jpg20) - jpg20_len);
    jpg20_len = sizeof(jpg20);
    jpg20[jpg20_len - 2u] = 0xFFu;
    jpg20[jpg20_len - 1u] = 0xD9u;
    static uint8_t mov20[2u * TEST_BODY_BYTES + 1u];
    for (size_t i = 0; i < sizeof(mov20); ++i) mov20[i] = (uint8_t)((i * 19u + (i >> 14)) & 0xFFu);
    /* The end of the clip has the content id and an edit at 1.5 seconds. */
    uint8_t *tail = mov20 + sizeof(mov20) - 640u;
    memcpy(tail, "com.apple.quicktime.content.identifier", 38u);
    memcpy(tail + 54u, "\0\0\0\064data\0\0\0\1\0\0\0\0", 16u);
    memcpy(tail + 70u, "A1B2C3D4-E5F6-4789-8ABC-DEF012345678", 36u);
    memcpy(tail + 180u, "\0\0\0\050elst\0\0\0\0\0\0\0\2\0\x16\xe3\x60\xff\xff\xff\xff", 24u);
    char man20[256];
    snprintf(man20, sizeof(man20),
        "native=A:\\DCIM\\100NCZ_8\\DSC_0020.JPG\n"
        "size=%zu\n"
        "uuid=A1B2C3D4-E5F6-4789-8ABC-DEF012345678\n"
        "volume_generation=1\n"
        "mov=A:\\DCIM\\100LIVE_\\DSC_0020.MOV\n", jpg20_len);
    mock_add_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0020.JPG", jpg20, jpg20_len);
    mock_add_file(&env, "A:\\DCIM\\100LIVE_\\DSC_0020.MOV", mov20, sizeof(mov20));
    mock_add_file(&env, "A:\\LIVEDATA\\100NCZ_8\\DSC_0020.MAN", (const uint8_t *)man20, strlen(man20));

    env.pb_item_valid       = 1;
    env.pb_item.handle      = make_handle(0u, 100u, 20u);
    env.pb_item.kinds       = Z8_AD_KIND_JPEG;
    env.pb_item.view_active = 1u;
    env.pb_item.fingerprint = 0xAA0020ull;
    snprintf(env.pb_item.dcf_path, sizeof(env.pb_item.dcf_path), "A:\\DCIM\\100NCZ_8\\DSC_0020.JPG");

    Z8AirDropSession sess;
    z8_airdrop_session_init(&sess, &hal);
    const char *manifest = "A:\\LIVEDATA\\100NCZ_8\\DSC_0020.MAN";
    const char *legacy = "A:\\LIVE\\100NCZ_8\\DSC_0020.MOV";
    Z8AdLiveInfo probe;
    mock_add_file(&env, legacy, mov20, sizeof(mov20));
    mock_add_file(&env, "A:\\DCIM\\100LIVE_\\DSC_0020.JPG", mov20, 513u);
    /* Even a valid movie with this filename must not pair without matching evidence. */
    static const char *bad[] = { "size=", "100NCZ_8", "100LIVE_", "uuid=", "mov=A:" };
    for (size_t b = 0; b < sizeof(bad) / sizeof(bad[0]); ++b) {
        char tmp[256];
        strcpy(tmp, man20);
        char *p = strstr(tmp, bad[b]);
        assert(p);
        p[b == 0u || b == 3u ? 5u : b == 4u ? 4u : 2u] = b == 4u ? 'B' : '9';
        mock_add_file(&env, manifest, (uint8_t *)tmp, strlen(tmp));
        assert(!z8_airdrop_probe_live_info(&sess, env.pb_item.handle, 1000000ull,
                env.pb_item.dcf_path, Z8_AD_FMT_JPEG, jpg20_len, &probe));
        assert(probe.kind == Z8_AD_LIVE_NONE && !probe.send_as_live);
    }
    char dup[280];
    snprintf(dup, sizeof(dup), "%ssize=%zu\n", man20, jpg20_len);
    mock_add_file(&env, manifest, (uint8_t *)dup, strlen(dup));
    assert(!z8_airdrop_probe_live_info(&sess, env.pb_item.handle, 1000000ull,
            env.pb_item.dcf_path, Z8_AD_FMT_JPEG, jpg20_len, &probe));
    mock_add_file(&env, manifest, (uint8_t *)man20, 0u);
    assert(!z8_airdrop_probe_live_info(&sess, env.pb_item.handle, 1000000ull,
            env.pb_item.dcf_path, Z8_AD_FMT_JPEG, jpg20_len, &probe));
    mock_add_file(&env, manifest, (uint8_t *)man20, (size_t)(strstr(man20, "mov=") - man20));
    assert(z8_airdrop_probe_live_info(&sess, env.pb_item.handle, 1000000ull,
            env.pb_item.dcf_path, Z8_AD_FMT_JPEG, jpg20_len, &probe));
    assert(strcmp(probe.mov_path, legacy) == 0 && probe.still_time_us == 1500000u);
    assert(strcmp(probe.still_path, env.pb_item.dcf_path) == 0);
    mock_add_file(&env, manifest, (uint8_t *)man20, strlen(man20));
    assert(!z8_airdrop_probe_live_info(&sess, env.pb_item.handle, 999999ull,
            env.pb_item.dcf_path, Z8_AD_FMT_JPEG, jpg20_len, &probe));
    /* The old companion uses the same SHM version but handles only single
     * pictures. No stream should be started with an ambiguous command. */
    assert(z8_airdrop_open(&sess) == 1);
    for (int spin = 0; spin < 4000; ++spin) {
        z8_airdrop_step(&sess);
        if (sess.peer_cnt >= 2u && __atomic_load_n(&sess.stage, __ATOMIC_ACQUIRE) == Z8_AD_STAGE_READY) break;
        usleep(300);
    }
    assert(sess.peer_cnt >= 2u && sess.live.send_as_live == 1u);
    z8_airdrop_activate_item(&sess, 0u);
    z8_airdrop_activate_item(&sess, 1u);
    for (int spin = 0; spin < 4000; ++spin) {
        z8_airdrop_step(&sess);
        if (sess.core.state == Z8_AD_UI_END) break;
        usleep(300);
    }
    assert(sess.core.state == Z8_AD_UI_END && sess.core.result == Z8_AD_RES_NEEDS_LIVE_PAYLOAD);
    assert(!atomic_load(&env.linux_file_bytes_rx) && !atomic_load(&env.linux_mov_bytes_rx));
    z8_airdrop_activate_item(&sess, 0u);
    for (int spin = 0; spin < 2000 && sess.worker.id; ++spin) {
        z8_airdrop_step(&sess);
        usleep(300);
    }
    assert(!sess.worker.id);
    free(blob);
    blob = build_airdrop_blob(64u * 1024u, Z8_AD_BLOB_FLAG_LIVE_PHOTO, 0u, 0, 0, &blob_len);
    mock_add_file(&env, "A:\\FWEXT\\AIRDROP.BIN", blob, blob_len);
    assert(z8_airdrop_open(&sess) == 1);
    assert(sess.live.kind == Z8_AD_LIVE_NATIVE);
    assert(sess.live.send_as_live == 1u);
    assert(sess.live.patch_still_exif == 1u); /* Deferred PAIRQ: 100LIVE_\DSC_0020.JPG not copied yet */
    assert(strcmp(sess.live.uuid, "A1B2C3D4-E5F6-4789-8ABC-DEF012345678") == 0);
    assert(strcmp(sess.live.still_path, env.pb_item.dcf_path) == 0);
    assert(strcmp(sess.live.mov_path, "A:\\DCIM\\100LIVE_\\DSC_0020.MOV") == 0);
    assert(sess.live.still_time_us == 1500000ull);
    assert(sess.live.mov_size == sizeof(mov20));

    assert(Z8_AD_KEY_LIVE_TOGGLE == 0x281u);
    static const uint32_t unrelated_keys[] = { 0x2aau, 0x2b1u, 0x27fu, 0x2adu, 0x2cbu };
    for (unsigned k = 0u; k < sizeof(unrelated_keys) / sizeof(*unrelated_keys); ++k) {
        (void)z8_airdrop_ui_key(&sess, unrelated_keys[k]);
        assert(sess.live.send_as_live == 1u && sess.core.state == Z8_AD_UI_PICK);
    }
    /* Test physical i button toggle (LIVE -> STILL -> LIVE) & Rear LCD key guide tap toggle */
    assert(z8_airdrop_ui_key(&sess, Z8_AD_KEY_LIVE_TOGGLE) == 1);
    assert(sess.live.send_as_live == 0u);
    /* The guide sits in the list or, before any receiver appears, in the dialog. */
    int listed = z8_airdrop_ui_shape(&sess) == 1u;
    int32_t bx = ((listed ? Z8_AD_LIVE_L : Z8_AD_DLG_L+6) + Z8_AD_LIVE_W/2) * 1024 / 720;
    int32_t by = (listed ? Z8_AD_LIST_HINT_Y :
                  239 + Z8_AD_DLG_H((int)z8_airdrop_ui_shape(&sess)-1)/2 - 26) * 682 / 480;
    assert(z8_airdrop_ui_touch(&sess, sess.output_epoch, 1u, Z8_AD_TOUCH_GESTURE_TAP_DOWN, bx, by, 1024u, 682u) == 1);
    assert(z8_airdrop_ui_touch(&sess, sess.output_epoch, 0u, 0u, bx, by, 1024u, 682u) == 1);
    assert(sess.live.send_as_live == 1u);

    for (int spin = 0; spin < 4000; ++spin) {
        z8_airdrop_step(&sess);
        if (__atomic_load_n(&sess.peer_cnt, __ATOMIC_ACQUIRE) >= 2u &&
            __atomic_load_n(&sess.stage, __ATOMIC_ACQUIRE) == Z8_AD_STAGE_READY) break;
        usleep(300);
    }
    assert(sess.peer_cnt >= 2u);
    z8_airdrop_activate_item(&sess, 0u);
    assert(sess.core.state == Z8_AD_UI_ASK && sess.core.focus == 0u);
    assert(z8_airdrop_ui_touch(&sess, sess.output_epoch, 1u, Z8_AD_TOUCH_GESTURE_TAP_DOWN,
                               530, 320, 720u, 480u));
    assert(sess.touch_press_token);
    assert(z8_airdrop_ui_key(&sess, Z8_AD_KEY_LIVE_TOGGLE));
    assert(z8_airdrop_ui_touch(&sess, sess.output_epoch, 0u, 0u, 530, 320, 720u, 480u));
    assert(sess.core.state == Z8_AD_UI_ASK && !sess.core.live);
    assert(z8_airdrop_toggle_live_mode(&sess));
    sess.core.focus = 1u;
    assert(z8_airdrop_toggle_live_mode(&sess) == 1);
    assert(sess.core.focus == 0u && sess.live.send_as_live == 0u);
    assert(z8_airdrop_toggle_live_mode(&sess) == 1);
    assert(sess.core.focus == 0u && sess.live.send_as_live == 1u);
    z8_airdrop_activate_item(&sess, 1u); /* Send */
    wait_for_queued_completion(&sess);

    for (int spin = 0; spin < 4000; ++spin) {
        z8_airdrop_step(&sess);
        if (sess.core.state == Z8_AD_UI_END) break;
        usleep(300);
    }
    assert(sess.core.state == Z8_AD_UI_END && sess.core.result == Z8_AD_RES_DONE);
    assert(atomic_load(&env.linux_last_xfer_mode) == ZR_AD_XFER_LIVE_NATIVE);
    assert(atomic_load(&env.linux_file_bytes_rx) == jpg20_len);
    assert(atomic_load(&env.linux_mov_bytes_rx) == sizeof(mov20));
    assert(memcmp(env.linux_rx_file_copy, jpg20, jpg20_len) == 0);
    assert(memcmp(env.linux_rx_mov_copy, mov20, sizeof(mov20)) == 0);
    z8_airdrop_activate_item(&sess, 0u);
    for (int spin = 0; spin < 2000; ++spin) {
        z8_airdrop_step(&sess);
        if (sess.worker.id == 0) break;
        usleep(300);
    }

    /* Cancel with an unconsumed second MOV slot. A pending slot must not
     * turn into progress, a stale DONE or a transfer in the next session. */
    atomic_store(&env.send_fault, SEND_PAUSE_MOV);
    assert(z8_airdrop_open(&sess) == 1 && sess.live.send_as_live);
    for (int spin = 0; spin < 4000; ++spin) {
        z8_airdrop_step(&sess);
        if (sess.peer_cnt >= 2u && __atomic_load_n(&sess.stage, __ATOMIC_ACQUIRE) == Z8_AD_STAGE_READY) break;
        usleep(300);
    }
    assert(sess.peer_cnt >= 2u);
    z8_airdrop_activate_item(&sess, 0u);
    z8_airdrop_activate_item(&sess, 1u);
    volatile struct zr_ad_main_ctrl *mc = ZR_AD_MAIN_PTR(env.shm_base);
    volatile struct zr_ad_linux_stat *ls = ZR_AD_LINUX_PTR(env.shm_base);
    for (int spin = 0; spin < 4000; ++spin) {
        z8_airdrop_step(&sess);
        if (sess.core.state == Z8_AD_UI_SEND && atomic_load(&env.linux_mov_bytes_rx) == TEST_BODY_BYTES &&
            mc->prod_seq == ls->cons_seq + 1u) break;
        usleep(300);
    }
    assert(sess.core.state == Z8_AD_UI_SEND && mc->prod_seq == ls->cons_seq + 1u);
    assert(mc->stream_stage == ZR_AD_STREAM_NATIVE_MOV && mc->prod_offset == TEST_BODY_BYTES);
    z8_airdrop_back(&sess);
    for (int spin = 0; spin < 4000 && sess.core.live; ++spin) {
        z8_airdrop_step(&sess);
        usleep(300);
    }
    assert(!sess.core.live && mc->abort_flag && sess.core.result == Z8_AD_RES_CANCELLED);
    assert(z8_airdrop_percent(&sess.core) < 100u);
    assert(atomic_load(&env.linux_mov_bytes_rx) == TEST_BODY_BYTES);
    z8_airdrop_activate_item(&sess, 0u);
    for (int spin = 0; spin < 2000 && sess.worker.id; ++spin) {
        z8_airdrop_step(&sess);
        usleep(300);
    }
    assert(!sess.worker.id);
    atomic_store(&env.send_fault, SEND_NORMAL);

    /* 7b: Scheme A C30 Burst Synthesis (7 contiguous frames 33ms apart + 1 unrelated shot 6s later) */
    static uint8_t bbuf[Z8_AD_STREAM_CHUNK_BYTES + 4096u];
    const size_t sub_jpg_sz = Z8_AD_STREAM_CHUNK_BYTES + 1u;
    size_t bframe_sz = 0u;
    static const char *k_subsecs[7] = { "00", "03", "07", "10", "13", "17", "20" };
    for (uint32_t k = 0u; k < 7u; ++k) {
        bframe_sz = build_mock_z8_exif_jpeg(bbuf, sizeof(bbuf), "2026:12:30 00:20:05", k_subsecs[k], 8u, sub_jpg_sz);
        char pth[48];
        snprintf(pth, sizeof(pth), "A:\\DCIM\\100NCZ_8\\DSC_010%u.JPG", k);
        mock_add_file(&env, pth, bbuf, bframe_sz);
    }
    /* Unrelated frame 6 seconds later must NOT be merged into the burst! */
    size_t lone_sz = build_mock_z8_exif_jpeg(bbuf, sizeof(bbuf), "2026:12:30 00:20:11", "50", 1u, sub_jpg_sz);
    mock_add_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0107.JPG", bbuf, lone_sz);

    env.pb_item.handle      = make_handle(0u, 100u, 103u);
    env.pb_item.kinds       = Z8_AD_KIND_JPEG;
    env.pb_item.fingerprint = 0xBB0103ull;
    snprintf(env.pb_item.dcf_path, sizeof(env.pb_item.dcf_path), "A:\\DCIM\\100NCZ_8\\DSC_0103.JPG");

    /* A bad immediate neighbor leaves only four usable frames. */
    for (unsigned trial = 0; trial < 5; ++trial) {
        size_t n = build_mock_z8_exif_jpeg(bbuf, sizeof(bbuf),
            trial == 0 ? "2026:02:30 00:20:05" : "2026:12:30 00:20:05",
            trial == 1 ? "--" : "13", trial == 2 ? 6u : 8u, sub_jpg_sz);
        if (trial == 3) bbuf[12u + 120u] = 'X';
        if (trial == 4) bbuf[12u + 66u] = 0u;
        mock_add_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0104.JPG", bbuf, n);
        assert(!z8_airdrop_probe_live_info(&sess, env.pb_item.handle, 1000000ull,
                env.pb_item.dcf_path, Z8_AD_FMT_JPEG, bframe_sz, &probe));
        assert(!probe.send_as_live && probe.kind == Z8_AD_LIVE_NONE);
    }
    build_mock_z8_exif_jpeg(bbuf, sizeof(bbuf), "2026:12:30 00:20:05", "13", 8u, sub_jpg_sz);
    mock_add_file(&env, "A:\\DCIM\\100NCZ_8\\DSC_0104.JPG", bbuf, bframe_sz);

    assert(z8_airdrop_open(&sess) == 1);
    assert(sess.live.kind == Z8_AD_LIVE_BURST);
    assert(sess.live.send_as_live == 0u); /* adjacent frames require explicit approval */
    assert(z8_airdrop_ui_key(&sess, Z8_AD_KEY_LIVE_TOGGLE) == 1);
    assert(sess.live.send_as_live == 1u);
    assert(sess.live.orient == 8u);
    assert(sess.live.burst_first_num == 100u);
    assert(sess.live.burst_count == 7u);
    assert(sess.live.burst_key_idx == 3u);

    for (int spin = 0; spin < 4000; ++spin) {
        z8_airdrop_step(&sess);
        if (__atomic_load_n(&sess.peer_cnt, __ATOMIC_ACQUIRE) >= 2u &&
            __atomic_load_n(&sess.stage, __ATOMIC_ACQUIRE) == Z8_AD_STAGE_READY) break;
        usleep(300);
    }
    z8_airdrop_activate_item(&sess, 0u);
    z8_airdrop_activate_item(&sess, 1u); /* Send */
    wait_for_queued_completion(&sess);

    for (int spin = 0; spin < 4000; ++spin) {
        z8_airdrop_step(&sess);
        if (sess.core.state == Z8_AD_UI_END) break;
        usleep(300);
    }
    assert(sess.core.state == Z8_AD_UI_END && sess.core.result == Z8_AD_RES_DONE);
    assert(atomic_load(&env.linux_last_xfer_mode) == ZR_AD_XFER_LIVE_BURST);
    assert(atomic_load(&env.linux_burst_frames_rx) == 7u);
    assert(atomic_load(&env.linux_burst_bytes_rx) == 7u * sub_jpg_sz); /* Streamed MPF[1] sub-JPEGs! */
    assert(atomic_load(&env.linux_file_bytes_rx) == bframe_sz);         /* Streamed full keyframe still! */

    z8_airdrop_activate_item(&sess, 0u);
    for (int spin = 0; spin < 2000; ++spin) {
        z8_airdrop_step(&sess);
        if (sess.worker.id == 0) break;
        usleep(300);
    }

    free(blob);
    mock_env_destroy(&env);
    printf("[PASS] Test 7: Dual-source Live Photo (z8-extended 100LIVE_/PAIRQ + Scheme A 7-frame MPF[1] burst synthesis + UI LIVE/STILL toggle)\n");
}

/* Playback is on B to test the lifetime of a program selected from A
 * independently of the displayed file and its fingerprint. */
static void lifecycle_init(MockZ8Env *e, Z8AirDropSession *s, uint8_t *blob, size_t len)
{
    mock_env_init(e);
    Z8AdHal hal;
    mock_bind_hal(e, &hal, Z8_AD_BACKEND_HW, 1u);
    mock_add_file(e, "A:\\FWEXT\\AIRDROP.BIN", blob, len);
    const uint8_t still[8192] = {0};
    const char *path = "B:\\DCIM\\100NCZ_8\\DSC_0001.JPG";
    mock_add_file(e, path, still, sizeof(still));
    e->pb_item_valid = 1;
    e->pb_item.handle = make_handle(1u, 100u, 1u);
    e->pb_item.kinds = Z8_AD_KIND_JPEG;
    e->pb_item.view_active = 1u;
    e->pb_item.fingerprint = 0xabcu;
    strcpy(e->pb_item.dcf_path, path);
    z8_airdrop_session_init(s, &hal);
}

static void lifecycle_open(MockZ8Env *e, Z8AirDropSession *s, uint32_t launches,
                           uint32_t expected_stage)
{
    assert(z8_airdrop_open(s));
    for (int i = 0; i < 5000; ++i) {
        z8_airdrop_step(s);
        uint32_t st = __atomic_load_n(&s->stage, __ATOMIC_ACQUIRE);
        if (st >= Z8_AD_STAGE_ERR_TASK || (st == Z8_AD_STAGE_READY && s->peer_cnt)) {
            assert(st == expected_stage);
            assert(e->sh_launch_count == launches && e->shm_alloc_calls == 1u);
            if (st == Z8_AD_STAGE_READY) {
                assert(s->payload.verified && s->resident_source == s->payload.source_kind);
                uint32_t n = atomic_load(&e->linux_tar_bytes_rx);
                assert(n == s->payload.hdr.tar_gz_len && n <= e->linux_rx_cap);
                assert(host_crc32(e->linux_rx_tar_copy, n) == s->payload.hdr.crc32);
            }
            return;
        }
        usleep(300);
    }
    assert(!"session did not settle");
}

static void lifecycle_close(MockZ8Env *e, Z8AirDropSession *s)
{
    z8_airdrop_close(s);
    for (int i = 0; i < 5000 && (s->worker.id || s->core.live); ++i) {
        z8_airdrop_step(s);
        usleep(300);
    }
    assert(!s->worker.id && !s->core.live && !s->req_id);
    assert(!atomic_load(&e->sleep_mask));
    assert(!atomic_load(&e->linux_file_bytes_rx) && !atomic_load(&e->linux_mov_bytes_rx));
}

static void test_payload_session_lifetime(void)
{
    MockZ8Env e;
    Z8AirDropSession s;
    size_t n;
    uint8_t *blob = build_airdrop_blob(8192u, 0, 0, 0, 0, &n);
    lifecycle_init(&e, &s, blob, n);
    lifecycle_open(&e, &s, 1u, Z8_AD_STAGE_READY);
    lifecycle_close(&e, &s);
    lifecycle_open(&e, &s, 1u, Z8_AD_STAGE_READY);
    assert(!atomic_load(&e.linux_shutdown_exit_cmds));
    z8_airdrop_on_system_event(&s, Z8_AD_SYS_EVENT_CARD_MIN);
    assert(s.core.state == Z8_AD_UI_END && s.core.result == Z8_AD_RES_CARD);
    lifecycle_close(&e, &s);

    free(blob);
    blob = build_airdrop_blob(16384u, Z8_AD_BLOB_FLAG_LIVE_PHOTO, 0, 0, 0, &n);
    mock_add_file(&e, "A:\\FWEXT\\AIRDROP.BIN", blob, n);
    lifecycle_open(&e, &s, 2u, Z8_AD_STAGE_READY);
    assert(s.payload.hdr.blob_flags & Z8_AD_BLOB_FLAG_LIVE_PHOTO);
    lifecycle_close(&e, &s);

    /* Same path, size and capability flags, with no card notification. */
    struct share55_nor_blob_hdr h;
    memcpy(&h, blob, sizeof(h));
    blob[n - 1] ^= 0x35u;
    mock_add_file(&e, "A:\\FWEXT\\AIRDROP.BIN", blob, n);
    lifecycle_open(&e, &s, 2u, Z8_AD_STAGE_ERR_CRC);
    lifecycle_close(&e, &s);
    h.crc32 = host_crc32(blob + h.tar_gz_off, h.tar_gz_len);
    memcpy(blob, &h, sizeof(h));
    mock_add_file(&e, "A:\\FWEXT\\AIRDROP.BIN", blob, n);
    lifecycle_open(&e, &s, 3u, Z8_AD_STAGE_READY);
    lifecycle_close(&e, &s);
    h.blob_flags = 0u; /* Capability-only update must also take effect. */
    memcpy(blob, &h, sizeof(h));
    mock_add_file(&e, "A:\\FWEXT\\AIRDROP.BIN", blob, n);
    lifecycle_open(&e, &s, 4u, Z8_AD_STAGE_READY);
    lifecycle_close(&e, &s);

    /* Replacement with identical bytes, both polled and notified. */
    atomic_store(&e.card_epoch[0], atomic_load(&e.clock_us));
    lifecycle_open(&e, &s, 5u, Z8_AD_STAGE_READY);
    lifecycle_close(&e, &s);
    z8_airdrop_on_system_event(&s, Z8_AD_SYS_EVENT_CARD_MAX);
    atomic_store(&e.card_epoch[1], atomic_load(&e.clock_us));
    lifecycle_open(&e, &s, 6u, Z8_AD_STAGE_READY);
    lifecycle_close(&e, &s);
    mock_add_file(&e, "B:\\FWEXT\\AIRDROP.BIN", blob, n);
    atomic_store(&e.card_ok[0], 0);
    uint32_t launches = 7u;
    lifecycle_open(&e, &s, launches, Z8_AD_STAGE_READY);
    assert(s.payload.source_kind == Z8_AD_PAYLOAD_CARD_B);
    lifecycle_close(&e, &s);
    /* A missed event with an identical playback fingerprint must not pin
     * the old epoch forever. Reject the stale observation, then re-read. */
    atomic_store(&e.card_epoch[1], atomic_load(&e.clock_us));
    assert(!z8_airdrop_open(&s));
    lifecycle_open(&e, &s, ++launches, Z8_AD_STAGE_READY);
    lifecycle_close(&e, &s);
#ifdef Z8_INTERNAL_FWEXT
    e.nand_blob = blob;
    e.nand_size = n;
    internal_source = 1;
    lifecycle_open(&e, &s, ++launches, Z8_AD_STAGE_READY);
    assert(s.payload.source_kind == Z8_AD_PAYLOAD_NAND);
    lifecycle_close(&e, &s);
    internal_source = 0;
    lifecycle_open(&e, &s, ++launches, Z8_AD_STAGE_READY);
    assert(s.payload.source_kind == Z8_AD_PAYLOAD_CARD_B);
    lifecycle_close(&e, &s);
#else
    free(blob);
#endif

    /* Standby while closed, and cancelled shutdown before a delayed reap.
     * Both UNINIT and IDLE acknowledgements must permit a fresh bootstrap. */
    for (int idle = 0; idle < 2; ++idle) {
        atomic_store(&e.exit_reports_idle, idle);
        if (idle) {
            lifecycle_open(&e, &s, launches, Z8_AD_STAGE_READY);
            atomic_store(&e.inject_eobj_count, 2);
        }
        z8_airdrop_on_system_event(&s, Z8_AD_SYS_EVENT_SHUTDOWN);
        assert(s.last_shutdown_elapsed_us <= Z8_AD_SHUTDOWN_BUDGET_US);
        assert(!z8_airdrop_open(&s));
        uint32_t prev = s.last_shutdown_cmd_seq;
        assert(prev && ZR_AD_MAIN_PTR(e.shm_base)->cmd == ZR_AD_CMD_SHUTDOWN_EXIT);
        z8_airdrop_on_system_event(&s, idle ? Z8_AD_SYS_EVENT_SHUTDOWN_CANCEL
                                           : Z8_AD_SYS_EVENT_RESUME_DONE);
        lifecycle_close(&e, &s);
        lifecycle_open(&e, &s, ++launches, Z8_AD_STAGE_READY);
        assert(s.next_cmd_seq > prev && atomic_load(&e.linux_shutdown_exit_cmds) == launches - 1);
        lifecycle_close(&e, &s);
    }

    /* Cancel before the worker can pick up the confirmed request. */
    lifecycle_open(&e, &s, launches, Z8_AD_STAGE_READY);
    atomic_store(&e.hold_scan_worker, 1);
    for (int i = 0; i < 2000 && !atomic_load(&e.scan_worker_held); ++i) usleep(200);
    assert(atomic_load(&e.scan_worker_held));
    z8_airdrop_activate_item(&s, 0u);
    z8_airdrop_activate_item(&s, 1u);
    assert(s.core.live);
    z8_airdrop_close(&s);
    atomic_store(&e.hold_scan_worker, 0);
    lifecycle_close(&e, &s);
    lifecycle_open(&e, &s, launches, Z8_AD_STAGE_READY);
    lifecycle_close(&e, &s);
    mock_env_destroy(&e);
    puts("[PASS] Payload lifetime, card and source changes, resume, delayed reap and early cancel");
}

static void test_payload_replaced_after_verify(void)
{
    MockZ8Env e;
    Z8AirDropSession s;
    size_t n;
    uint8_t *blob = build_airdrop_blob(Z8_AD_STREAM_CHUNK_BYTES + 1u, 0, 0, 0, 0, &n);
    lifecycle_init(&e, &s, blob, n);
    free(blob);
    atomic_store(&e.replace_after_verify, 1);
    lifecycle_open(&e, &s, 1u, Z8_AD_STAGE_ERR_TAR);
    lifecycle_close(&e, &s);
    assert(s.resident_source == Z8_AD_PAYLOAD_NONE && !ZR_AD_MAIN_PTR(e.shm_base)->prod_eof);
    assert(atomic_load(&e.linux_tar_bytes_rx) == Z8_AD_STREAM_CHUNK_BYTES);
    assert(atomic_load(&e.linux_shutdown_exit_cmds) == 1u);
    lifecycle_open(&e, &s, 2u, Z8_AD_STAGE_READY);
    lifecycle_close(&e, &s);
    mock_env_destroy(&e);
    puts("[PASS] Changed archive rejected before EOF, verified retry loaded");
}

static void test_payload_exit_barrier(void)
{
    /* Missing acknowledgement, acknowledged but still active, and a
     * concurrent shutdown while replacement is waiting for quiet. */
    for (int fault = 0; fault < 3; ++fault) {
        MockZ8Env e;
        Z8AirDropSession s;
        size_t n;
        uint8_t *blob = build_airdrop_blob(8192u, 0, 0, 0, 0, &n);
        lifecycle_init(&e, &s, blob, n);
        free(blob);
        lifecycle_open(&e, &s, 1u, Z8_AD_STAGE_READY);
        lifecycle_close(&e, &s);
        z8_airdrop_on_system_event(&s, Z8_AD_SYS_EVENT_CARD_MIN);
        atomic_store(&e.linux_hang_on_shutdown, fault == 0);
        atomic_store(&e.exit_reports_idle, 1);
        atomic_store(&e.keep_heartbeat_after_exit, fault != 0);
        volatile struct zr_ad_main_ctrl *mc = ZR_AD_MAIN_PTR(e.shm_base);
        volatile struct zr_ad_linux_stat *ls = ZR_AD_LINUX_PTR(e.shm_base);
        if (fault == 2) {
            assert(z8_airdrop_open(&s));
            for (int i = 0; i < 2000 && !atomic_load(&e.linux_shutdown_exit_cmds); ++i)
                usleep(200);
            assert(atomic_load(&e.linux_shutdown_exit_cmds) == 1u);
            z8_airdrop_on_system_event(&s, Z8_AD_SYS_EVENT_SHUTDOWN);
            assert(s.last_shutdown_elapsed_us <= Z8_AD_SHUTDOWN_BUDGET_US);
            assert(!z8_airdrop_open(&s));
        } else {
            lifecycle_open(&e, &s, 1u, Z8_AD_STAGE_ERR_BOOT);
            lifecycle_close(&e, &s);
            /* A retry must leave the outstanding EXIT in place. */
            uint32_t seq = mc->cmd_seq;
            lifecycle_open(&e, &s, 1u, Z8_AD_STAGE_ERR_BOOT);
            assert(mc->cmd_seq == seq);
        }
        lifecycle_close(&e, &s);
        assert(e.sh_launch_count == 1u && atomic_load(&e.linux_shutdown_exit_cmds) == 1u);
        assert(mc->cmd == ZR_AD_CMD_SHUTDOWN_EXIT && mc->abort_flag);
        assert((mc->cmd_seq == ls->cmd_ack_seq) == (fault != 0));
        if (fault != 0) {
            atomic_store(&e.keep_heartbeat_after_exit, 0);
            for (int i = 0; i < 2000 && atomic_load(&e.linux_daemon_alive); ++i) usleep(200);
            assert(!atomic_load(&e.linux_daemon_alive));
            if (fault == 2) z8_airdrop_on_system_event(&s, Z8_AD_SYS_EVENT_RESUME_DONE);
            lifecycle_open(&e, &s, 2u, Z8_AD_STAGE_READY);
            lifecycle_close(&e, &s);
        }
        mock_env_destroy(&e);
    }
    puts("[PASS] Payload replacement waits for acknowledged, quiet EXIT and yields to shutdown");
}

int main(void)
{
    printf("=== Nikon Z8 AirDrop Stage 3 ASan+UBSan Host Verification Suite ===\n");
    test_payload_loader_and_rejection();
    test_payload_crc_boundaries();
    test_dcf_formats_z8();
    test_50_consecutive_multisessions();
    test_system_event7_shutdown_all_states();
    test_halfpress_exit_handoff();
    test_card_removal_and_halfpress_preempt();
    test_dual_screen_ui_and_export_previews();
    test_dual_source_live_photo_and_burst_synth();
    test_payload_session_lifetime();
    test_payload_replaced_after_verify();
    test_payload_exit_barrier();
    printf("=== ALL Z8 AIRDROP STAGE 3 VERIFICATION SUITES PASSED ===\n");
    return 0;
}
