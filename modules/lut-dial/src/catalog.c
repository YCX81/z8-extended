/* SPDX-License-Identifier: GPL-3.0-only */
#include "lut_dial.h"

/* Blocks are never freed, so the menus can keep pointers to the paths. */
#define BLOCK 32u
#define RETRY 100u               /* ticks before another try after an error */

typedef struct Block {
    struct Block *next;
    char path[BLOCK][PHOTO_SERVICE_PATH_BYTES];
} Block;

static Block *g_blocks;
static uint64_t g_epoch;         /* card of the complete list, 0 while there is none */
static uint32_t g_count;

/* The scan. Only the background worker uses it. */
static struct {
    uint64_t epoch;
    uint32_t count, wait;
    int folders, folder, more;   /* the current page of folders */
    char names[PHOTO_SERVICE_NAMES][PHOTO_SERVICE_NAME_BYTES];
    char files[PHOTO_SERVICE_NAMES][PHOTO_SERVICE_NAME_BYTES];
    char last_folder[PHOTO_SERVICE_NAME_BYTES], last_file[PHOTO_SERVICE_NAME_BYTES];
} g_scan;

static char *entry(uint32_t n, int create)
{
    Block **link = &g_blocks;

    for (;; n -= BLOCK, link = &(*link)->next) {
        Block *b = __atomic_load_n(link, __ATOMIC_ACQUIRE);

        if (!b) {
            if (!create)
                return NULL;
            b = CALL(0x40D2C408, void *, uint32_t, uint32_t)(sizeof *b, 0);
            if (!b)
                return NULL;
            for (uint32_t i = 0; i < sizeof *b; i++)
                ((char *)b)[i] = 0;
            __atomic_store_n(link, b, __ATOMIC_RELEASE);
        }
        if (n < BLOCK)
            return b->path[n];
    }
}

const char *dial_catalog_path(uint32_t n)
{
    const char *path = entry(n, 0);

    return path ? path : "";
}

static void copy_name(char *to, const char *from)
{
    for (uint32_t i = 0; i < PHOTO_SERVICE_NAME_BYTES; i++)
        to[i] = from[i];
}

static void restart(uint64_t epoch, uint32_t wait)
{
    g_scan.epoch = epoch;
    g_scan.wait = wait;
    g_scan.count = 1;            /* OFF */
    g_scan.folders = g_scan.folder = 0;
    g_scan.more = 1;
    g_scan.last_folder[0] = g_scan.last_file[0] = 0;
}

static void publish(void)
{
    if (photo_gui_epoch() != g_scan.epoch)
        return;                  /* the next tick starts again */
    __atomic_store_n(&g_count, g_scan.count, __ATOMIC_RELEASE);
    __atomic_store_n(&g_epoch, g_scan.epoch, __ATOMIC_RELEASE);
}

/* Reads one directory page per call. The worker that loads LUTs also runs this, one after the other, so
 * they never wait for each other, and standby waits for one page at most. */
void lut_dial_tick(void)
{
    uint64_t epoch = photo_service_enabled() ? photo_gui_epoch() : 0;
    const char *folder;
    int n, more = 0;

    if (epoch && epoch == g_epoch)
        return;
    if (g_epoch)
        __atomic_store_n(&g_epoch, 0, __ATOMIC_RELEASE);
    if (!epoch) {
        g_scan.epoch = 0;
        return;
    }
    if (photo_service_state() == PHOTO_SERVICE_BUSY)
        return;
    if (epoch != g_scan.epoch)
        restart(epoch, 0);
    if (g_scan.wait) {
        g_scan.wait--;
        return;
    }
    if (g_scan.folder == g_scan.folders) {
        if (!g_scan.more) {
            publish();
            return;
        }
        n = photo_service_scan(NULL, g_scan.last_folder, g_scan.names, &more);
        if (n < 0) {
            restart(epoch, RETRY);
            return;
        }
        g_scan.folders = n;
        g_scan.folder = 0;
        g_scan.more = n && more;
        if (n)
            copy_name(g_scan.last_folder, g_scan.names[n - 1]);
        return;
    }
    folder = g_scan.names[g_scan.folder];
    n = photo_service_scan(folder, g_scan.last_file, g_scan.files, &more);
    if (n < 0) {
        restart(epoch, RETRY);
        return;
    }
    for (int i = 0; i < n; i++) {
        char *path = entry(g_scan.count, 1);

        if (!path) {             /* out of memory: offer the files so far */
            publish();
            return;
        }
        photo_folder_path(folder, g_scan.files[i], path);
        g_scan.count++;
    }
    if (n && more) {
        copy_name(g_scan.last_file, g_scan.files[n - 1]);
    } else {
        g_scan.last_file[0] = 0;
        g_scan.folder++;
    }
}

uint32_t dial_catalog_count(void)
{
    uint64_t epoch = __atomic_load_n(&g_epoch, __ATOMIC_ACQUIRE);
    uint32_t count;

    if (!epoch || !photo_service_enabled() || photo_gui_epoch() != epoch ||
        STOCK(uint32_t, 0xA03BD062C) || STOCK(uint32_t, 0xA03D7C94C))
        return 0;
    count = __atomic_load_n(&g_count, __ATOMIC_ACQUIRE);
    return count > 1u ? count : 0;
}

int dial_catalog_active(uint32_t *n)
{
    char active[PHOTO_SERVICE_PATH_BYTES] = {0};
    uint32_t count = __atomic_load_n(&g_count, __ATOMIC_ACQUIRE);

    if (!v71r7_lut_get_active_path(active) || !active[0]) {
        *n = 0;
        return 1;
    }
    for (uint32_t i = 1; i < count; i++) {
        if (!photo_name_compare(active, dial_catalog_path(i))) {
            *n = i;
            return 1;
        }
    }
    return 0;
}

int dial_catalog_select(uint32_t n)
{
    return photo_lut_select(dial_catalog_path(n), __atomic_load_n(&g_epoch, __ATOMIC_ACQUIRE)) != 0;
}
