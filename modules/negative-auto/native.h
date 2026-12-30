// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "film.h"
#include "../lut-3d/lut_core/cube.h"
enum { NA_PATH = 64 };
Negative na_default(unsigned mode, unsigned roll);
int na_decode(Negative *, const char *);
int na_encode(const Negative *, char out[NA_PATH]);
int na_build(const char *, JpegCube *);
int na_stream(void *, const char *);
uint32_t na_clock(void);
int na_downsample(NegPreview *, const uint8_t *, const uint8_t *, unsigned, unsigned);
int na_output(const char *,JpegCube *);

typedef struct { uint8_t rgb[16*16][3]; } NaSamples;
void na_sample_grid(const NegPreview *,NaSamples *);
int na_adapt(Negative *,const NaSamples *,JpegCube *);
