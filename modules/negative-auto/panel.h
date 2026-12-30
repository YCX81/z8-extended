// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>

// UI row numbers never become file names or host pointers.
enum { NA_JA=0, NA_EN=1, NA_CN=8, NA_TW=9 };
enum { NA_HOME=0, NA_TUNE=1, NA_MORE=2, NA_ENTRY=3 };
enum { NA_STAY=0, NA_SHOW_TUNE=NA_TUNE, NA_SHOW_MORE=NA_MORE };
enum { NA_ENABLED=1, NA_PREVIEW=2, NA_SAFE=4, NA_VIDEO=8 };
enum { NA_MAIN_ROWS=13, NA_MORE_ROWS=8, NA_TUNE_ROWS=13 };
unsigned na_label(uint16_t *out, unsigned capacity, unsigned view, unsigned row,
                  int lang, const char *active, unsigned flags);
int na_action(unsigned view, unsigned row, const char *active, unsigned flags);
