/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * What lut-3d offers to other modules: the LUT files of the card and the selected one.
 *
 * Plain types only, because the other headers of this module name fixed addresses. A path is
 * "file.cube" or "LUTS\folder\file.cube", and an empty one means no LUT. An epoch stands for one card and one
 * period of card access. It is 0 while there is none.
 */
#ifndef PHOTO_SERVICE_H
#define PHOTO_SERVICE_H

#include <stdint.h>

#define PHOTO_SERVICE_NAMES 20u          /* names in one page */
#define PHOTO_SERVICE_NAME_BYTES 32u
#define PHOTO_SERVICE_PATH_BYTES 64u

#define PHOTO_SERVICE_TEXT_TITLE 0x1F42u /* text IDs: "Select LUT" and its help */
#define PHOTO_SERVICE_TEXT_HELP  0x1F43u

enum {
    PHOTO_SERVICE_NONE,                  /* no LUT is selected */
    PHOTO_SERVICE_BUSY,                  /* the selected one is being loaded */
    PHOTO_SERVICE_ACTIVE,
    PHOTO_SERVICE_ERROR,
};

/* ---- any task ---- */
int photo_service_enabled(void);         /* the LUT master switch is on and the module can work */
uint32_t photo_service_state(void);      /* PHOTO_SERVICE_* */
int photo_service_np3_disabled(void);    /* LUT photo active <=10 fps with Disable NP3 on */
uint64_t photo_gui_epoch(void);
/* Select a file. Loading goes on in the background. Returns 0 if the card is not the one of `epoch`. */
uint32_t photo_lut_select(const char *path, uint64_t epoch);
/* The file in use. Returns 0 and an empty path if there is none. */
int v71r7_lut_get_active_path(char path[PHOTO_SERVICE_PATH_BYTES]);
/* Order of names in the menu. 0: the same file */
int photo_name_compare(const char *a, const char *b);
/* A folder and a file name to a path */
void photo_folder_path(const char *folder, const char *name, char *path);

/* ---- background worker only (Z8_EVENT_TICK), which is the task that loads LUTs ---- */
/* The folders (folder NULL) or the files of one folder, in the order of the menu and after the name
 * `after` ("" at the start). Reads the directory once. Returns -1 if the card was not available,
 * else the number of names. `more` tells whether others follow. */
int photo_service_scan(const char *folder, const char *after,
                       char names[PHOTO_SERVICE_NAMES][PHOTO_SERVICE_NAME_BYTES], int *more);

#endif /* PHOTO_SERVICE_H */
