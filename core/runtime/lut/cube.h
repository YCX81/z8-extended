/* SPDX-License-Identifier: GPL-3.0-only */
/* V71.7 Deduplicated .cube 1D/3D LUT Parser & Tetrahedral Interpolator.
 * Adapted from PIPA's Fenestra-Z8-C311-source (GPL-3.0-only)/modules/jpeg_lut/cube.h.
 * Strictly scalar (-mgeneral-regs-only), zero FP, zero SIMD, zero .data/.bss.
 */
#ifndef V71R7_CUBE_H
#define V71R7_CUBE_H

#include <stdint.h>

enum {
    CUBE_MAX_GRID     = 33u,
    CUBE_COMPACT_MAX_GRID = 256u,
    CUBE_COMPACT_16BIT_MAX_GRID = 223u,
    CUBE_MAX_1D_SIZE  = 65536u,
    CUBE_LINE         = 384u,
    CUBE_MAX_BYTES    = 2u * 1024u * 1024u
};

enum {
    CUBE_YUV_ENTRIES = 32u * 32u * 256u
};

typedef struct {
    uint32_t grid, count, flags;
    uint32_t one_d_size;
    uint32_t one_d_next[3];
    uint32_t one_d_index[3];
    uint32_t one_d_rem[3];
    uint32_t one_d_prev[3];
    int32_t  low[3], high[3];
    uint16_t axis[3][256];
    uint16_t rgb[CUBE_MAX_GRID * CUBE_MAX_GRID * CUBE_MAX_GRID][3];
    uint8_t  one_d_curve[3][256];
    void    *alloc_base;
} JpegCube;

/* Large .cube grids live in a compact interleaved RGB table instead of the
 * fixed JpegCube payload. Nodes are uint16_t through grid 223 and uint8_t for
 * the remaining grids up to 256 (where 8-bit RGB inputs land on the nodes). */
typedef struct {
    uint32_t grid, count, flags;
    uint32_t node_bytes, table_bytes;
    uint32_t window_begin, window_end;
    int32_t  low[3], high[3];
    uint16_t axis[3][256];
    uint8_t *nodes;
} JpegCubeCompact;

typedef struct {
    int r, g, b;
} JpegCubeChroma;

void jpeg_cube_init(JpegCube *cube);
int  jpeg_cube_line(JpegCube *cube, char *line);
int  jpeg_cube_finish(JpegCube *cube);
int  jpeg_cube_probe_grid(const char *line, uint32_t *grid_out);

void jpeg_cube_compact_layout(uint32_t grid, uint32_t *node_bytes, uint32_t *table_bytes);
void jpeg_cube_compact_init(JpegCubeCompact *cube, uint32_t grid, uint8_t *nodes,
                            uint32_t node_bytes);
void jpeg_cube_compact_set_window(JpegCubeCompact *cube, uint32_t begin, uint32_t end);
int  jpeg_cube_compact_line(JpegCubeCompact *cube, char *line);
int  jpeg_cube_compact_finish(JpegCubeCompact *cube);
void jpeg_cube_compact_rgb(const JpegCubeCompact *cube, uint8_t r, uint8_t g, uint8_t b,
                           uint8_t out[3]);
int  jpeg_cube_compact_sample_partial(const JpegCubeCompact *cube, unsigned luma,
                                      JpegCubeChroma offset, uint32_t *sample_out);
uint32_t jpeg_cube_compact_sample(const JpegCubeCompact *cube, unsigned luma,
                                  JpegCubeChroma offset);

void jpeg_cube_rgb(const JpegCube *cube, uint8_t r, uint8_t g, uint8_t b, uint8_t out[3]);

static inline JpegCubeChroma jpeg_cube_chroma(unsigned cb, unsigned cr)
{
    int u = (int)cb - 128;
    int v = (int)cr - 128;
    return (JpegCubeChroma){
        (91881 * v + 32768) >> 16,
        (-22554 * u - 46802 * v + 32768) >> 16,
        (116130 * u + 32768) >> 16
    };
}

/* Exact when the rounded interpolation numerator has been shifted by 8:
 * 0 <= t <= (256*65535 + 32896) >> 8 == 65663, divisor 65792/256 == 257. */
static inline unsigned jpeg_cube_reduce(unsigned t)
{
    return (t - (t >> 8)) >> 8;
}

/* Returns packed Y | (Cb << 8) | (Cr << 16) matching grading a pair of identical Y inputs. */
uint32_t jpeg_cube_sample(const JpegCube *cube, unsigned luma, JpegCubeChroma offset);
void     jpeg_cube_422(const JpegCube *cube, uint8_t *y, uint8_t *uv, uint32_t width);
void     jpeg_cube_bake(const JpegCube *cube, uint32_t *table, uint32_t first, uint32_t end);
void     jpeg_cube_apply(const uint32_t *table, uint8_t *y, uint8_t *uv, uint32_t width);

#endif /* V71R7_CUBE_H */
