/* SPDX-License-Identifier: GPL-3.0-only
 * Bare-metal AArch64 EL1 Platform Bindings for Nikon Z8 Official C 3.11.
 *
 * Every single address is directly disassembly-verified on official Z_8_0311.bin
 * (zero Fenestra blob0/blob1 dependency, General pool=0 allocation only).
 */
#include "z8_gyro_platform.h"
#include "z8_gyroflow_abi.h"
#include "z8_gyro_ibis.h"
#include "z8_gyro_stream.h"
#include "z8_gyro_jobs.h"
#include <stddef.h>
#include "z8_features.h"

#ifndef Z8_GF_HOST_TEST

#define C311_FN(va, type) ((type)(uintptr_t)(va))

typedef uint32_t (*c311_i2c_lock_fn)(uint32_t handle);
typedef uint32_t (*c311_i2c_xfer_fn)(uint32_t handle, const void *msg);
typedef uint32_t (*c311_i2c_unlock_fn)(uint32_t handle);
typedef void *   (*c311_pool_alloc_fn)(uint32_t size, uint32_t pool);
typedef void     (*c311_pool_free_fn)(void *ptr);
typedef int32_t  (*c311_vfs_open_fn)(const char *path, uint32_t flags, uint32_t mode);
typedef uint32_t (*c311_vfs_close_fn)(int32_t fd);
typedef void *(*c311_dcf_get_fn)(uint32_t id);
typedef const char *(*c311_dcf_path_fn)(void *file);
typedef void (*c311_dcf_size_fn)(void *file, uint64_t size);
typedef void (*c311_dcf_release_fn)(void *file);
typedef uint32_t (*c311_dcf_lock_fn)(void *lock, int32_t ms, int32_t tries);
typedef uint32_t (*c311_dcf_unlock_fn)(void *lock);
typedef void *(*c311_dcf_folder_fn)(void *index, uint32_t folder);
typedef void *(*c311_dcf_record_fn)(void *folder, uint32_t id, void *copy);
typedef uint32_t (*c311_vfs_read_fn)(int32_t fd, void *buf, uint32_t len, uint32_t *got);
typedef uint32_t (*c311_vfs_write_fn)(int32_t fd, const void *buf, uint32_t len, uint32_t *done, void *aux);
typedef uint32_t (*c311_vfs_lseek64_fn)(int32_t fd, int64_t off, uint32_t whence, uint64_t *new_pos);

/* Disassembly-verified from C3.11 0x40C8BCC8 & 0x40C8DA54 (32 B struct) */
typedef struct {
    uint32_t    flags;      /* +0x00: 1                           */
    uint16_t    slave_addr; /* +0x04: 0x68 (ICM-42605)            */
    uint16_t    pad;        /* +0x06: 0                           */
    const void *tx_buf;     /* +0x08: tx register + optional data */
    void       *rx_buf;     /* +0x10: rx buffer (NULL for write)  */
    uint32_t    tx_len;     /* +0x18: tx length                   */
    uint32_t    rx_len;     /* +0x1C: rx length                   */
} C311I2cMsg;

_Static_assert(sizeof(C311I2cMsg) == 32u, "C311I2cMsg must be 32 B");

static uint64_t el1_cntpct_ticks(void *ctx)
{
    uint64_t v = 0u;
    (void)ctx;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(v));
    return v;
}

static uint64_t el1_now_us(void *ctx)
{
    /* Exact match to stock C3.11 0x40C7C778: CNTPCT_EL0 / 24 (24 MHz -> us) */
    return el1_cntpct_ticks(ctx) / 24u;
}

static void *el1_alloc_general(void *ctx, uint32_t size)
{
    (void)ctx;
    /* pool=0 -> 11 MiB General pool (NEVER touch 4 MiB Heap pool=1!) */
    return C311_FN(Z8_C311_FN_POOL_ALLOC, c311_pool_alloc_fn)(size, 0u);
}

static void el1_free_general(void *ctx, void *ptr)
{
    (void)ctx;
    if (ptr) C311_FN(Z8_C311_FN_POOL_FREE, c311_pool_free_fn)(ptr);
}

static inline void el1_dcache_clean(const void *buf, uint32_t len)
{
    uintptr_t p   = (uintptr_t)buf & ~(uintptr_t)63u;
    uintptr_t end = (uintptr_t)buf + (uintptr_t)len;
    for (; p < end; p += 64u) {
        __asm__ volatile("dc cvac, %0" : : "r"(p) : "memory");
    }
    __asm__ volatile("dsb sy" : : : "memory");
}

static inline void el1_dcache_civac(void *buf, uint32_t len)
{
    uintptr_t p   = (uintptr_t)buf & ~(uintptr_t)63u;
    uintptr_t end = (uintptr_t)buf + (uintptr_t)len;
    for (; p < end; p += 64u) {
        __asm__ volatile("dc civac, %0" : : "r"(p) : "memory");
    }
    __asm__ volatile("dsb sy" : : : "memory");
}

static int el1_i2c_read(void *ctx, uint8_t reg, uint8_t *buf, uint32_t len)
{
    uint32_t handle = *(const volatile uint32_t *)(uintptr_t)Z8_C311_DRAM_ICM_HANDLE;
    uint8_t is_icm  = *(const volatile uint8_t  *)(uintptr_t)Z8_C311_DRAM_ICM_TYPE_FLAG;
    uint8_t tx[1];
    C311I2cMsg msg;
    uint32_t rc = 1u;
    uint32_t attempt;
    (void)ctx;

    if (!is_icm || !buf || len == 0u) return -1;
    if (C311_FN(Z8_C311_FN_I2C_LOCK, c311_i2c_lock_fn)(handle) != 0u) return -1;

    tx[0] = reg;
    msg.flags      = 1u;
    msg.slave_addr = 0x68u;
    msg.pad        = 0u;
    msg.tx_buf     = tx;
    msg.rx_buf     = buf;
    msg.tx_len     = 1u;
    msg.rx_len     = len;

    for (attempt = 0u; attempt < 3u; ++attempt) {
        rc = C311_FN(Z8_C311_FN_I2C_XFER, c311_i2c_xfer_fn)(handle, &msg);
        if (rc == 0u) break;
    }
    (void)C311_FN(Z8_C311_FN_I2C_UNLOCK, c311_i2c_unlock_fn)(handle);
    return (rc == 0u) ? 0 : -1;
}

static int el1_i2c_write(void *ctx, uint8_t reg, uint8_t val)
{
    uint32_t handle = *(const volatile uint32_t *)(uintptr_t)Z8_C311_DRAM_ICM_HANDLE;
    uint8_t is_icm  = *(const volatile uint8_t  *)(uintptr_t)Z8_C311_DRAM_ICM_TYPE_FLAG;
    uint8_t tx[2];
    C311I2cMsg msg;
    uint32_t rc = 1u;
    uint32_t attempt;
    (void)ctx;

    if (!is_icm) return -1;
    if (C311_FN(Z8_C311_FN_I2C_LOCK, c311_i2c_lock_fn)(handle) != 0u) return -1;

    tx[0] = reg;
    tx[1] = val;
    msg.flags      = 1u;
    msg.slave_addr = 0x68u;
    msg.pad        = 0u;
    msg.tx_buf     = tx;
    msg.rx_buf     = (void *)0;
    msg.tx_len     = 2u;
    msg.rx_len     = 0u;

    for (attempt = 0u; attempt < 3u; ++attempt) {
        rc = C311_FN(Z8_C311_FN_I2C_XFER, c311_i2c_xfer_fn)(handle, &msg);
        if (rc == 0u) break;
    }
    (void)C311_FN(Z8_C311_FN_I2C_UNLOCK, c311_i2c_unlock_fn)(handle);
    return (rc == 0u) ? 0 : -1;
}

static int32_t el1_vfs_open(void *ctx, const char *path, uint32_t flags)
{
    int32_t fd;
    (void)ctx;
    fd = C311_FN(Z8_C311_FN_VFS_OPEN, c311_vfs_open_fn)(path, flags, 0x20u);
    if (fd < 0 || (uint32_t)fd == UINT32_C(0x7FFF0000)) return -1;
    return fd;
}

static int el1_vfs_close(void *ctx, int32_t fd)
{
    (void)ctx;
    return (C311_FN(Z8_C311_FN_VFS_CLOSE, c311_vfs_close_fn)(fd) == 0u) ? 0 : -1;
}

static int el1_vfs_read(void *ctx, int32_t fd, void *buf, uint32_t len, uint32_t *got)
{
    uint32_t n = 0u;
    uint32_t rc;
    (void)ctx;
    if (buf && len > 0u) el1_dcache_civac(buf, len);
    rc = C311_FN(Z8_C311_FN_VFS_READ, c311_vfs_read_fn)(fd, buf, len, &n);
    if (got) *got = n;
    return (rc == 0u) ? 0 : -1;
}

static int el1_vfs_write(void *ctx, int32_t fd, const void *buf, uint32_t len, uint32_t *written)
{
    uint32_t n = 0u;
    uint32_t rc;
    (void)ctx;
    if (buf && len > 0u) el1_dcache_clean(buf, len);
    rc = C311_FN(Z8_C311_FN_VFS_WRITE, c311_vfs_write_fn)(fd, buf, len, &n, (void *)0);
    if (written) *written = n;
    return (rc == 0u) ? 0 : -1;
}

static int el1_vfs_seek64(void *ctx, int32_t fd, int64_t off, uint32_t whence, uint64_t *new_pos)
{
    uint64_t pos = 0u;
    uint32_t ok;
    (void)ctx;
    /* C3.11 0x402DD8E8 returns non-zero on success! */
    ok = C311_FN(Z8_C311_FN_VFS_LSEEK64, c311_vfs_lseek64_fn)(fd, off, whence, &pos);
    if (new_pos) *new_pos = pos;
    return (ok != 0u) ? 0 : -1;
}

static void el1_read_focal_ratio(void *ctx, uint16_t *num_out, uint16_t *den_out)
{
    uint32_t n = *(const volatile uint32_t *)(uintptr_t)Z8_C311_DRAM_FOCAL_NUM;
    uint32_t d = *(const volatile uint32_t *)(uintptr_t)Z8_C311_DRAM_FOCAL_DEN;
    (void)ctx;
    if (num_out) *num_out = (uint16_t)(n & 0xFFFFu);
    if (den_out) *den_out = (uint16_t)(d & 0xFFFFu);
}

static int el1_read_clip_path(void *ctx, char *buf, uint32_t cap)
{
    const volatile char *src = (const volatile char *)(uintptr_t)Z8_C311_DRAM_MSG_PATH;
    uint32_t i;
    (void)ctx;
    if (!buf || cap < 8u) return 0;
    for (i = 0u; i + 1u < cap; ++i) {
        char c = src[i];
        buf[i] = c;
        if (c == '\0') break;
    }
    buf[cap - 1u] = '\0';
    return (buf[0] == 'A' || buf[0] == 'B') && buf[1] == ':';
}

static uint32_t el1_read_rec_flags(void *ctx)
{
    uint32_t rec = *(const volatile uint32_t *)(uintptr_t)Z8_C311_DRAM_REC_STATE;
    uint32_t mov = *(const volatile uint32_t *)(uintptr_t)Z8_C311_DRAM_MOVIE_STATE;
    (void)ctx;
    return (rec & 0x3u) | ((mov & 0xFu) << 4);
}

static void el1_set_imu_period_ms(void *ctx, uint32_t period_ms)
{
    uint64_t cfgp = *(const volatile uint64_t *)(uintptr_t)(Z8_C311_DRAM_ICM_CTX + 0x1B8u);
    (void)ctx;
    if (cfgp < UINT64_C(0x0A00000000) || cfgp >= UINT64_C(0x0A40000000) || (cfgp & 3u)) return;
    *(volatile uint32_t *)(uintptr_t)(cfgp + 0x20u) = period_ms;
}

#define LIST_NAME "GYROJOB.BIN"

static int el1_list_read(void *ctx, uint8_t list[128])
{
    (void)ctx;
    return z8_file_read(LIST_NAME, list, 128u) == 128u;
}

static int el1_list_write(void *ctx, const uint8_t list[128])
{
    (void)ctx;
    return z8_file_write(LIST_NAME, list, 128u);
}

static char path_char(char c)
{
    if (c >= 'a' && c <= 'z') return (char)(c - 'a' + 'A');
    return c == '/' ? '\\' : c;
}

/* The record of a file that the camera has finished. 0 if there is none */
static int set_record_size(uint32_t id, uint64_t size)
{
    uint8_t *index = ((uint8_t *volatile *)(uintptr_t)Z8_C311_DCF_INDEXES)[(id >> 29) & 1u];
    uint8_t *rec = (uint8_t *)0;
    void *folder;

    if (!index) return 0;
    if (C311_FN(Z8_C311_FN_DCF_LOCK, c311_dcf_lock_fn)(index + Z8_C311_DCF_INDEX_LOCK, 100, 100) != Z8_C311_DCF_LOCK_OK) return 0;
    folder = C311_FN(Z8_C311_FN_DCF_FOLDER, c311_dcf_folder_fn)(index, (id >> 19) & 0x3FFu);
    if (folder) rec = (uint8_t *)C311_FN(Z8_C311_FN_DCF_RECORD, c311_dcf_record_fn)(folder, id, (void *)0);
    /* Files with the same number share a record. It has the size of the one with this id */
    if (rec && *(uint32_t *)(void *)(rec + Z8_C311_DCF_RECORD_ID) != id) rec = (uint8_t *)0;
    if (rec) *(volatile uint64_t *)(void *)(rec + Z8_C311_DCF_RECORD_SIZE) = size;
    (void)C311_FN(Z8_C311_FN_DCF_UNLOCK, c311_dcf_unlock_fn)(index + Z8_C311_DCF_INDEX_LOCK);
    return rec != (uint8_t *)0;
}

static void el1_file_resized(void *ctx, uint32_t id, const char *path, uint64_t size)
{
    void *file = C311_FN(Z8_C311_FN_DCF_GET_FILE, c311_dcf_get_fn)(id);
    const char *p;
    uint32_t i = 0u;
    (void)ctx;
    if (!file) return;
    /* Change nothing if the index means another file */
    p = C311_FN(Z8_C311_FN_DCF_FILE_PATH, c311_dcf_path_fn)(file);
    if (p) {
        while (path[i] != '\0' && path_char(path[i]) == path_char(p[i])) i++;
        if (path[i] == '\0' && p[i] == '\0' && !set_record_size(id, size)) {
            C311_FN(Z8_C311_FN_DCF_SET_SIZE, c311_dcf_size_fn)(file, size);
        }
    }
    C311_FN(Z8_C311_FN_DCF_RELEASE, c311_dcf_release_fn)(file);
}

static const Z8GfPlatformOps k_el1_ops = {
    (void *)0,
    el1_now_us,
    el1_cntpct_ticks,
    el1_alloc_general,
    el1_free_general,
    el1_i2c_read,
    el1_i2c_write,
    el1_vfs_open,
    el1_vfs_close,
    el1_vfs_read,
    el1_vfs_write,
    el1_vfs_seek64,
    el1_read_focal_ratio,
    el1_read_clip_path,
    el1_read_rec_flags,
    el1_set_imu_period_ms,
    el1_list_read,
    el1_list_write,
    el1_file_resized,
};

const Z8GfPlatformOps *z8_gf_el1_platform_ops(void)
{
    return &k_el1_ops;
}

/* Zero at each start */
static Z8GfStreamCtx g_stream;
static Z8GfJobs g_jobs;
static uint32_t g_mode;          /* The setting: 0 off, 1 on, 2 on without stabilization data */
static uint64_t g_alloc_again;

static inline int is_on(void)
{
    return __atomic_load_n(&g_stream.config_flags, __ATOMIC_ACQUIRE) != 0u;
}

/* Entry points of z8_gyro_trampolines.S. While the feature is off they do nothing, except that the
 * sensor's task gives the sensor back. */
void z8_gf_el1_irq_entry(uint32_t intid, uint64_t cntpct_ticks)
{
    z8_gf_on_irq(&g_stream, intid, cntpct_ticks);
}

void z8_gf_el1_imu_tick_entry(uintptr_t icm_ctx_x26)
{
    int16_t acc[3] = { 0, 0, 0 };
    if (!is_on() && g_stream.icm_armed == 0u) return;
    if (icm_ctx_x26 >= UINT64_C(0x0A00000000) && icm_ctx_x26 < UINT64_C(0x0A40000000)) {
        const volatile int16_t *p = (const volatile int16_t *)(icm_ctx_x26 + 0x28u);
        acc[0] = p[0];
        acc[1] = p[1];
        acc[2] = p[2];
    }
    z8_gf_on_imu_tick(&g_stream, acc);
}

void z8_gf_el1_vrctx_meta_entry(uint64_t frame_ts_us, uintptr_t vrctx_x19)
{
    uint32_t eb = 0u, et = 0u;
    if (!is_on()) return;
    if (vrctx_x19 >= UINT64_C(0x0A00000000) && vrctx_x19 < UINT64_C(0x0A40000000)) {
        eb = *(const volatile uint32_t *)(vrctx_x19 + 0x1BCCu);
        et = *(const volatile uint32_t *)(vrctx_x19 + 0x1BD0u);
    }
    z8_gf_on_vrctx_meta(&g_stream, frame_ts_us, eb, et);
}

void z8_gf_el1_bvr_hall_entry(uintptr_t bvr_pkt_x0)
{
    uint8_t local[0x60];
    uint32_t i;
    Z8GfBvrPacket pkt;
    uint8_t dt_ms = 0u;
    uint8_t widx;

    if (!is_on()) return;
    if (bvr_pkt_x0 < UINT64_C(0x0A00000000) || bvr_pkt_x0 >= UINT64_C(0x0A40000000)) return;
    for (i = 0u; i < 0x60u; ++i) {
        local[i] = ((const volatile uint8_t *)bvr_pkt_x0)[i];
    }
    /* Read dt_ms from the slot just populated by 0x40EBD14C */
    widx = (*(const volatile uint8_t *)(uintptr_t)Z8_C311_DRAM_BVR_HALL_IDX - 1u) & 7u;
    dt_ms = *(const volatile uint8_t *)(uintptr_t)(Z8_C311_DRAM_BVR_HALL_RING + 0x220u + widx);

    if (z8_gf_bvr_unpack_d0_pkt(local, 0x60u, el1_now_us((void *)0), dt_ms, 0u, &pkt)) {
        z8_gf_on_bvr_hall(&g_stream, &pkt);
    }
}

void z8_gf_el1_mov_open_entry(void)
{
    z8_gf_on_mov_open(&g_stream);
}

void z8_gf_el1_rec_start_entry(void)
{
    z8_gf_on_rec_start(&g_stream);
}

void z8_gf_el1_rec_stop_entry(void)
{
    z8_gf_on_rec_stop(&g_stream);
}

/* ---- setting and system events ---- */

static uint32_t flags_of(uint32_t mode)
{
    if (mode == 0u) return 0u;
    return Z8_GF_FLAG_ENABLE | (mode == 1u ? Z8_GF_FLAG_IBIS_SYNERGY : 0u);
}

/* Any task. Off takes effect at once, because without a card there is no next turn of the worker.
 * On waits for the worker, which allocates the buffers first. */
void z8_gf_apply(const uint8_t *values)
{
    __atomic_store_n(&g_mode, values[0], __ATOMIC_SEQ_CST);
    if (values[0] == 0u) z8_gf_stream_set_flags(&g_stream, 0u);
}

void z8_gf_shutdown(void) { __atomic_store_n(&g_jobs.stop, 1u, __ATOMIC_RELEASE); }
void z8_gf_resume(void)   { __atomic_store_n(&g_jobs.stop, 0u, __ATOMIC_RELEASE); }
void z8_gf_card(void)     { z8_gf_jobs_reload(&g_jobs); }

void z8_gf_tick(void)
{
    uint32_t mode = __atomic_load_n(&g_mode, __ATOMIC_SEQ_CST);

    if (mode != 0u) {
        if (g_stream.magic != Z8_GF_STATE_MAGIC) {
            (void)z8_gf_stream_init(&g_stream, &k_el1_ops, 0u);
        }
        if (g_stream.config_flags == 0u) {
            uint64_t now = el1_now_us((void *)0);
            if (now < g_alloc_again) return;
            if (z8_gf_stream_prealloc(&g_stream) != Z8_GF_OK) {
                g_alloc_again = now + Z8_GF_RETRY_US;
                return;
            }
            z8_gf_jobs_reload(&g_jobs);
        }
        z8_gf_stream_set_flags(&g_stream, flags_of(mode));
        /* Switched off in the meantime? */
        if (__atomic_load_n(&g_mode, __ATOMIC_SEQ_CST) == 0u) z8_gf_stream_set_flags(&g_stream, 0u);
    } else if (g_stream.magic != Z8_GF_STATE_MAGIC) {
        return;   /* Never on since the start */
    }

    z8_gf_stream_service(&g_stream);
    if (mode == 0u && z8_gf_jobs_empty(&g_jobs, &g_stream)) {
        (void)z8_gf_stream_release(&g_stream);
        return;
    }
    /* A clip recorded before the feature was switched off still gets its data. */
    z8_gf_jobs_turn(&g_jobs, &g_stream,
                    *(const volatile uint32_t *)(uintptr_t)Z8_C311_DRAM_REC_STATE == 0u);
}
#endif /* !Z8_GF_HOST_TEST */
