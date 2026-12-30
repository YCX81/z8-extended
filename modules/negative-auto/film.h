// SPDX-License-Identifier: GPL-3.0-only
// Native Negative Auto. Derived portions retain the MIT grant in LICENSE.
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum {
    NEG_GRID = 33, NEG_NODES = 33 * 33 * 33, NEG_ROLLS = 4, NEG_EDGE = 192,
    NEG_PIXELS = NEG_EDGE * NEG_EDGE, METER_ONE = 4096,
    NEG_COLOR = 1, NEG_MONO = 0, NEG_SOFT = 0, NEG_STANDARD = 1, NEG_HARD = 2,
    NA_REJECT = 0, NA_WEAK, NA_STABLE,
    NA_DEFAULT = 0, NA_EDGE, NA_HOLES, NA_CENTER, NA_REUSE, NA_MANUAL, NA_ESTIMATE
};

typedef struct {
    unsigned width, height;
    uint8_t rgb[3u * NEG_PIXELS];
} NegPreview;

typedef struct {
    uint16_t span[3], anchor, shadow, highlight, texture;
    int16_t neutral[3][3];
    uint16_t confidence;
    uint8_t bands;
} NegMeter;

// At most 145 samples per trimmed axis (191 - 2 * 23). No BSS,
// no image-sized stack arrays, one temporary workspace per reading.
typedef struct { uint16_t d[3]; } Point;
typedef struct {
    Point points[146 * 146];
    uint16_t chroma_hist[3][256], offset[3][3][256], selected[3][256];
} NaMeterSpace;

typedef struct {
    uint8_t base[3], mode, roll, contrast;
    int8_t exposure, warmth, tint, saturation, shadows, highlights;
    uint8_t cast, source, stage, clipped;
    NegMeter meter;
} Negative;

typedef struct {
    uint8_t base[3], quality, source, sides, support, spread;
} NaReading;

typedef struct {
    NegPreview frame;
    NaMeterSpace meter;
} NaWorkspace;

NaReading na_detect(const NegPreview *, int mono);
NaReading na_center(const NegPreview *, int mono);
void na_meter(const NegPreview *, const uint8_t base[3], NegMeter *, NaMeterSpace *);
bool na_frame_valid(const NegPreview *);
bool na_similar(const uint8_t a[3], const uint8_t b[3], unsigned limit);
bool na_usable(const uint8_t rgb[3], int mono);
NaReading na_mask(const NegPreview *,int);
bool na_negative(const NegPreview *);
