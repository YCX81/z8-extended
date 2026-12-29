/* SPDX-License-Identifier: GPL-3.0-only
 * Platform Hardware Abstraction Layer (HAL) for Pure-EL1 Gyroflow Module.
 *
 * Isolates all Nikon Z8 C3.11 hardware/RTOS calls (I2C, VFS, General pool,
 * clocks, BodyVR DRAM reads, focal length) behind a clean vtable so the exact
 * same C11 capture + IBIS synergy + MOV embedder runs identically under:
 *   1) Bare-metal AArch64 EL1 on Nikon Z8 (z8_gyro_platform_el1.c)
 *   2) Host C11 ASan / UBSan / TSan test harnesses (test_gyroflow_host.c)
 */
#ifndef Z8_GYRO_PLATFORM_H
#define Z8_GYRO_PLATFORM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* VFS open flags matching C3.11 ROM_CARD_OPEN (0x402DD4F8) */
#define Z8_GF_VFS_O_RDONLY      0x000u
#define Z8_GF_VFS_O_RDWR        0x001u
#define Z8_GF_VFS_O_CREAT_WR    0x301u

/* VFS lseek whence */
#define Z8_GF_SEEK_SET          0u
#define Z8_GF_SEEK_CUR          1u
#define Z8_GF_SEEK_END          2u

/* Raw BodyVR 0xD0 snapshot extracted atomically at 0x40EBD24C */
typedef struct {
    uint64_t pkt_ts_us;      /* Timestamp of newest (sub_idx=4) sub-sample (us) */
    uint8_t  dt_ms;          /* Interval from previous packet (ms)              */
    uint8_t  bvr_active;     /* 1 = IBIS servo active, 0 = parked/OFF           */
    uint8_t  lvr_active;     /* 1 = Lens optical VR active                      */
    uint8_t  reserved;
    /* 5 chronological sub-samples per axis: index 0 = oldest, 4 = newest */
    int16_t  hall_x[5];      /* Q4 um (0.0625 um/LSB)                           */
    int16_t  hall_y[5];      /* Q4 um (0.0625 um/LSB)                           */
    int16_t  hall_r[5];      /* IBIS roll Hall LSB                              */
    int16_t  bvr_gyro[3];    /* BodyVR packet yaw/pitch/roll cross-check        */
} Z8GfBvrPacket;

typedef struct Z8GfPlatformOps {
    void *ctx;

    /* Clocks: monotonic microseconds (CNTPCT_EL0 / 24 on Z8) */
    uint64_t (*now_us)(void *ctx);
    uint64_t (*cntpct_ticks)(void *ctx);

    /* Memory allocator: MUST allocate from 11 MiB General pool (pool=0) on Z8,
     * never from the 4 MiB Heap pool (pool=1) to prevent CAPSVC OOM crashes. */
    void *(*alloc_general)(void *ctx, uint32_t size);
    void  (*free_general)(void *ctx, void *ptr);

    /* ICM-42605 I2C access (direct via C3.11 0x40CA5C90/E50/D78 on EL1) */
    int (*i2c_read)(void *ctx, uint8_t reg, uint8_t *buf, uint32_t len);
    int (*i2c_write)(void *ctx, uint8_t reg, uint8_t val);

    /* VFS file operations (direct via C3.11 0x402DD4F8..0x402DDA4C on EL1) */
    int32_t (*vfs_open)(void *ctx, const char *path, uint32_t flags);
    int     (*vfs_close)(void *ctx, int32_t fd);
    int     (*vfs_read)(void *ctx, int32_t fd, void *buf, uint32_t len, uint32_t *got);
    int     (*vfs_write)(void *ctx, int32_t fd, const void *buf, uint32_t len, uint32_t *written);
    int     (*vfs_seek64)(void *ctx, int32_t fd, int64_t off, uint32_t whence, uint64_t *new_pos);

    /* Live camera metadata probes */
    void (*read_focal_ratio)(void *ctx, uint16_t *num_out, uint16_t *den_out);
    int  (*read_clip_path)(void *ctx, char *buf, uint32_t cap);
    uint32_t (*read_rec_flags)(void *ctx);
    void (*set_imu_period_ms)(void *ctx, uint32_t period_ms);

    /* The list of unfinished clips on the active card, 128 bytes */
    int (*list_read)(void *ctx, uint8_t list[128]);
    int (*list_write)(void *ctx, const uint8_t list[128]);

    /* The movie now has this many bytes. Updates the camera's file index. id: z8_gf_index_id() */
    void (*file_resized)(void *ctx, uint32_t id, const char *path, uint64_t size);
} Z8GfPlatformOps;

/* Default bare-metal EL1 platform ops (implemented in z8_gyro_platform_el1.c) */
const Z8GfPlatformOps *z8_gf_el1_platform_ops(void);

#ifdef __cplusplus
}
#endif

#endif /* Z8_GYRO_PLATFORM_H */
