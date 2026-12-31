/* SPDX-License-Identifier: GPL-3.0-only */
/* V71.7 Deduplicated .cube 1D/3D LUT Parser & Tetrahedral Interpolator.
 * Adapted from PIPA's Fenestra-Z8-C311-source (GPL-3.0-only)/modules/jpeg_lut/cube.c.
 * Strictly scalar (-mgeneral-regs-only), zero FP, zero SIMD, zero .data/.bss.
 */
#include "cube.h"
#include "v71r7_lut_abi.h"

enum {
    UNIT     = 1000000,
    MINIMUM  = 1,
    MAXIMUM  = 2,
    RANGE    = 4,
    STYLE    = 8,
    RANGE_1D = 16,
    RANGE_3D = 32
};

static int is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }
static int is_digit(char c) { return c >= '0' && c <= '9'; }
static char *skip_ws(char *p) { while (is_space(*p)) ++p; return p; }

V71R7_BANK2_COLD static int match_token(char **cursor, const char *word)
{
    char *p = *cursor;
    while (*word && *p == *word) {
        ++word;
        ++p;
    }
    if (*word || (*p && !is_space(*p) && *p != '#')) {
        return 0;
    }
    *cursor = skip_ws(p);
    return 1;
}

static int at_end(const char *p) { return !*p || *p == '#'; }

/* Bounded decimal parser for CUBE input. Keeps micro-unit (1e-6) precision
 * and accepts scientific notation used by LUT exporters, with zero FP math. */
V71R7_BANK2_COLD static int parse_number(char **cursor, int32_t *result)
{
    char *p = skip_ws(*cursor);
    int negative = (*p == '-');
    if (*p == '+' || *p == '-') {
        ++p;
    }
    uint64_t mantissa = 0u;
    int fraction = 0;
    int digits = 0;
    while (is_digit(*p)) {
        if (++digits > 12) {
            return 0;
        }
        mantissa = mantissa * 10u + (unsigned)(*p++ - '0');
    }
    if (*p == '.') {
        ++p;
        while (is_digit(*p)) {
            if (++digits > 12) {
                return 0;
            }
            mantissa = mantissa * 10u + (unsigned)(*p++ - '0');
            ++fraction;
        }
    }
    if (!digits) {
        return 0;
    }
    int power = 6 - fraction;
    if (*p == 'e' || *p == 'E') {
        ++p;
        int minus = (*p == '-');
        if (*p == '+' || *p == '-') {
            ++p;
        }
        if (!is_digit(*p)) {
            return 0;
        }
        int exponent = 0;
        while (is_digit(*p)) {
            exponent = exponent * 10 + (*p++ - '0');
            if (exponent > 20) {
                return 0;
            }
        }
        power += minus ? -exponent : exponent;
    }
    if (*p && !is_space(*p) && *p != '#') {
        return 0;
    }
    while (power < 0) {
        mantissa /= 10u;
        ++power;
    }
    while (power > 0) {
        if (mantissa > 10000000u) {
            return 0;
        }
        mantissa *= 10u;
        --power;
    }
    if (mantissa > 100000000u) {
        return 0;
    }
    *result = negative ? -(int32_t)mantissa : (int32_t)mantissa;
    *cursor = skip_ws(p);
    return 1;
}

V71R7_BANK2_COLD static int parse_numbers(char *p, int32_t *values, unsigned count)
{
    for (unsigned i = 0u; i < count; ++i) {
        if (!parse_number(&p, &values[i])) {
            return 0;
        }
    }
    return at_end(p);
}

/* 1D inputs are compiled to exact 8-bit channel curves at parse time and then
 * share the unified 3D sample/cache path; no separate 1D runtime is used. */
V71R7_BANK2_COLD static void one_d_target(const JpegCube *cube, unsigned c, unsigned v,
                                          uint32_t *index, uint32_t *rem)
{
    int64_t offset = (int64_t)v * UNIT - (int64_t)cube->low[c] * 255;
    int64_t span = ((int64_t)cube->high[c] - cube->low[c]) * 255;
    if (span <= 0 || offset <= 0) {
        *index = 0u;
        *rem = 0u;
        return;
    }
    if (offset >= span) {
        *index = cube->one_d_size - 1u;
        *rem = 0u;
        return;
    }
    uint64_t numerator = (uint64_t)offset * (cube->one_d_size - 1u);
    *index = (uint32_t)(numerator / (uint64_t)span);
    *rem = (uint32_t)(numerator % (uint64_t)span);
}

V71R7_BANK2_COLD void jpeg_cube_init(JpegCube *cube)
{
    if (!cube) {
        return;
    }
    cube->grid = 0u;
    cube->count = 0u;
    cube->flags = 0u;
    cube->one_d_size = 0u;
    for (unsigned c = 0u; c < 3u; ++c) {
        cube->one_d_next[c] = 0u;
        cube->one_d_index[c] = 0u;
        cube->one_d_rem[c] = 0u;
        cube->one_d_prev[c] = 0u;
        cube->low[c] = 0;
        cube->high[c] = UNIT;
    }
}

V71R7_BANK2_COLD int jpeg_cube_line(JpegCube *cube, char *line)
{
    if (!cube || !line) {
        return 0;
    }
    char *p = skip_ws(line);
    if (match_token(&p, "#LUMIXPHOTOSTYLE")) {
        if ((cube->flags & STYLE) || !match_token(&p, "STD") || !at_end(p)) {
            return 0;
        }
        cube->flags |= STYLE;
        return 1;
    }
    if (at_end(p)) {
        return 1;
    }
    if (!cube->count && match_token(&p, "TITLE")) {
        return 1;
    }
    if (!cube->count && match_token(&p, "LUT_3D_SIZE")) {
        unsigned grid = 0u;
        if (cube->grid || cube->one_d_size || (cube->flags & RANGE_1D) || !is_digit(*p)) {
            return 0;
        }
        while (is_digit(*p)) {
            grid = grid * 10u + (unsigned)(*p++ - '0');
            if (grid > CUBE_MAX_GRID) {
                return 0;
            }
        }
        if (grid < 2u || !at_end(skip_ws(p))) {
            return 0;
        }
        cube->grid = grid;
        return 1;
    }
    if (!cube->count && match_token(&p, "LUT_1D_SIZE")) {
        unsigned size = 0u;
        if (cube->one_d_size || cube->grid || (cube->flags & RANGE_3D) || !is_digit(*p)) {
            return 0;
        }
        while (is_digit(*p)) {
            size = size * 10u + (unsigned)(*p++ - '0');
            if (size > CUBE_MAX_1D_SIZE) {
                return 0;
            }
        }
        if (size < 2u || !at_end(skip_ws(p))) {
            return 0;
        }
        cube->one_d_size = size;
        return 1;
    }
    if (!cube->count && match_token(&p, "DOMAIN_MIN")) {
        if ((cube->flags & (MINIMUM | RANGE)) || !parse_numbers(p, cube->low, 3u)) {
            return 0;
        }
        cube->flags |= MINIMUM;
        return 1;
    }
    if (!cube->count && match_token(&p, "DOMAIN_MAX")) {
        if ((cube->flags & (MAXIMUM | RANGE)) || !parse_numbers(p, cube->high, 3u)) {
            return 0;
        }
        cube->flags |= MAXIMUM;
        return 1;
    }
    if (!cube->count && match_token(&p, "LUT_3D_INPUT_RANGE")) {
        int32_t range[2];
        if ((cube->flags & (MINIMUM | MAXIMUM | RANGE)) || cube->one_d_size ||
            !parse_numbers(p, range, 2u)) {
            return 0;
        }
        for (unsigned c = 0u; c < 3u; ++c) {
            cube->low[c] = range[0];
            cube->high[c] = range[1];
        }
        cube->flags |= RANGE | RANGE_3D;
        return 1;
    }
    if (!cube->count && match_token(&p, "LUT_1D_INPUT_RANGE")) {
        int32_t range[2];
        if ((cube->flags & (MINIMUM | MAXIMUM | RANGE)) || cube->grid ||
            !parse_numbers(p, range, 2u)) {
            return 0;
        }
        for (unsigned c = 0u; c < 3u; ++c) {
            cube->low[c] = range[0];
            cube->high[c] = range[1];
        }
        cube->flags |= RANGE | RANGE_1D;
        return 1;
    }
    int32_t rgb[3];
    if (cube->one_d_size) {
        if (cube->count >= cube->one_d_size || !parse_numbers(p, rgb, 3u)) {
            return 0;
        }
        uint32_t index = cube->count;
        for (unsigned c = 0u; c < 3u; ++c) {
            uint32_t value = rgb[c] < 0 ? 0u :
                             (rgb[c] > UNIT ? (uint32_t)UNIT : (uint32_t)rgb[c]);
            if (!index) {
                cube->one_d_prev[c] = value;
                cube->one_d_next[c] = 0u;
                one_d_target(cube, c, 0u, &cube->one_d_index[c], &cube->one_d_rem[c]);
            }
            for (;;) {
                if (cube->one_d_next[c] >= 256u) {
                    break;
                }
                uint32_t whole = cube->one_d_index[c];
                uint32_t rem = cube->one_d_rem[c];
                uint32_t complete = whole + (rem ? 1u : 0u);
                if (complete > index) {
                    break;
                }
                uint32_t at = cube->one_d_next[c];
                if (!rem) {
                    cube->one_d_curve[c][at] =
                        (uint8_t)(((uint64_t)value * 255u + UNIT / 2u) / UNIT);
                } else {
                    uint64_t span =
                        (uint64_t)((int64_t)cube->high[c] - cube->low[c]) * 255u;
                    uint64_t mixed =
                        (uint64_t)cube->one_d_prev[c] * (span - rem) +
                        (uint64_t)value * rem;
                    uint64_t divisor = (uint64_t)UNIT * span;
                    cube->one_d_curve[c][at] =
                        (uint8_t)((mixed * 255u + divisor / 2u) / divisor);
                }
                ++cube->one_d_next[c];
                if (cube->one_d_next[c] < 256u) {
                    one_d_target(cube, c, cube->one_d_next[c],
                                 &cube->one_d_index[c], &cube->one_d_rem[c]);
                }
            }
            if (index) {
                cube->one_d_prev[c] = value;
            }
        }
        ++cube->count;
        return 1;
    }
    uint32_t n = cube->grid;
    if (!n || cube->count >= n * n * n || !parse_numbers(p, rgb, 3u)) {
        return 0;
    }
    for (unsigned c = 0u; c < 3u; ++c) {
        int32_t value = rgb[c] < 0 ? 0 : (rgb[c] > UNIT ? UNIT : rgb[c]);
        cube->rgb[cube->count][c] = (uint16_t)(((uint64_t)value * 65535u + UNIT / 2u) / UNIT);
    }
    ++cube->count;
    return 1;
}

V71R7_BANK2_COLD static unsigned coordinate(const JpegCube *cube, unsigned c, unsigned v,
                                            unsigned cell_units)
{
    int64_t offset = (int64_t)v * UNIT - (int64_t)cube->low[c] * 255;
    int64_t span = ((int64_t)cube->high[c] - cube->low[c]) * 255;
    unsigned top = (cube->grid - 1u) * cell_units;
    if (span <= 0) {
        return 0u;
    }
    if (offset <= 0) {
        return 0u;
    }
    if (offset >= span) {
        return top;
    }
    return (unsigned)((offset * top + span / 2) / span);
}

V71R7_BANK2_COLD int jpeg_cube_finish(JpegCube *cube)
{
    if (!cube) {
        return 0;
    }
    if (cube->one_d_size) {
        uint32_t n = cube->one_d_size;
        if ((cube->grid && cube->grid != 2u) || n < 2u || n > CUBE_MAX_1D_SIZE ||
            cube->count != n) {
            return 0;
        }
        for (unsigned c = 0u; c < 3u; ++c) {
            if (cube->high[c] <= cube->low[c] || cube->one_d_next[c] != 256u) {
                return 0;
            }
        }
        /* Keep downstream grid guards valid; one_d_size selects the exact curve path. */
        cube->grid = 2u;
        return 1;
    }
    uint32_t n = cube->grid;
    if (n < 2u || n > CUBE_MAX_GRID || cube->count != n * n * n) {
        return 0;
    }
    for (unsigned c = 0u; c < 3u; ++c) {
        if (cube->high[c] <= cube->low[c]) {
            return 0;
        }
        for (unsigned v = 0u; v < 256u; ++v) {
            cube->axis[c][v] = (uint16_t)coordinate(cube, c, v, 256u);
        }
    }
    return 1;
}

/* Each step fits in the low 16 bits (max 33*33). Sorting these keys keeps the
 * fraction and the matching vertex step together. Equal fractions have zero
 * intervening weight, so their order cannot affect the result. */
static inline uint32_t cube_axis_key(uint32_t pos, uint32_t end, uint32_t step,
                                     uint32_t *base)
{
    uint32_t lo = (pos - (pos == end)) >> 8;
    *base += lo * step;
    return ((pos - (lo << 8)) << 16) | step;
}

static inline void cube_order(uint32_t *a, uint32_t *b)
{
    uint32_t x = *a, y = *b;
    *a = x > y ? x : y;
    *b = x > y ? y : x;
}

void jpeg_cube_rgb(const JpegCube *cube, uint8_t r, uint8_t g, uint8_t b, uint8_t out[3])
{
    if (cube->one_d_size) {
        out[0] = cube->one_d_curve[0][r];
        out[1] = cube->one_d_curve[1][g];
        out[2] = cube->one_d_curve[2][b];
        return;
    }
    unsigned n = cube->grid;
    uint32_t base = 0u, end = (n - 1u) << 8;
    uint32_t a = cube_axis_key(cube->axis[0][r], end, 1u, &base);
    uint32_t d = cube_axis_key(cube->axis[1][g], end, n, &base);
    uint32_t e = cube_axis_key(cube->axis[2][b], end, n * n, &base);
    cube_order(&a, &d);
    cube_order(&d, &e);
    cube_order(&a, &d);
    unsigned w0 = 256u - (a >> 16);
    unsigned w1 = (a >> 16) - (d >> 16);
    unsigned w2 = (d >> 16) - (e >> 16);
    unsigned w3 = e >> 16;
    unsigned p1 = base + (uint16_t)a;
    unsigned p3 = base + 1u + n + n * n;
    unsigned p2 = p3 - (uint16_t)e;
#if defined(__clang__)
#pragma clang loop unroll(full)
#endif
    for (unsigned c = 0u; c < 3u; ++c) {
        unsigned value = w0 * cube->rgb[base][c] + w1 * cube->rgb[p1][c] +
                         w2 * cube->rgb[p2][c] + w3 * cube->rgb[p3][c];
        out[c] = (uint8_t)jpeg_cube_reduce((value + 32896u) >> 8);
    }
}

static uint8_t clamp_u8(int value)
{
    return (uint8_t)(value < 0 ? 0 : (value > 255 ? 255 : value));
}

static inline void sample_rgb(const JpegCube *cube, int luma, JpegCubeChroma offset, uint8_t rgb[3])
{
    jpeg_cube_rgb(cube, clamp_u8(luma + offset.r),
                  clamp_u8(luma + offset.g),
                  clamp_u8(luma + offset.b), rgb);
}

uint32_t jpeg_cube_sample(const JpegCube *cube, unsigned luma, JpegCubeChroma offset)
{
    uint8_t rgb[3];
    sample_rgb(cube, (int)luma, offset, rgb);
    int r = rgb[0], g = rgb[1], b = rgb[2];
    uint32_t y  = clamp_u8((19595 * r + 38470 * g + 7471 * b + 32768) >> 16);
    uint32_t cb = clamp_u8(128 + ((-11059 * r - 21709 * g + 32768 * b + 32768) >> 16));
    uint32_t cr = clamp_u8(128 + ((32768 * r - 27439 * g - 5329 * b + 32768) >> 16));
    return y | (cb << 8) | (cr << 16);
}

void jpeg_cube_422(const JpegCube *cube, uint8_t *y, uint8_t *uv, uint32_t width)
{
    for (uint32_t x = 0u; x < width; x += 2u) {
        JpegCubeChroma offset = jpeg_cube_chroma(uv[x], uv[x + 1u]);
        if (y[x] == y[x + 1u]) {
            uint32_t sample = jpeg_cube_sample(cube, y[x], offset);
            y[x] = y[x + 1u] = (uint8_t)sample;
            uv[x] = (uint8_t)(sample >> 8);
            uv[x + 1u] = (uint8_t)(sample >> 16);
            continue;
        }
        uint32_t a = jpeg_cube_sample(cube, y[x], offset);
        uint32_t b = jpeg_cube_sample(cube, y[x + 1u], offset);
        y[x] = (uint8_t)a;
        y[x + 1u] = (uint8_t)b;
        uv[x] = (uint8_t)((((a >> 8) & 255u) + ((b >> 8) & 255u) + 1u) >> 1);
        uv[x + 1u] = (uint8_t)((((a >> 16) & 255u) + ((b >> 16) & 255u) + 1u) >> 1);
    }
}

void jpeg_cube_bake(const JpegCube *cube, uint32_t *table, uint32_t first, uint32_t end)
{
    for (uint32_t i = first; i < end; ++i) {
        uint8_t luma = (uint8_t)i;
        uint8_t cb = (uint8_t)(((i >> 8) & 31u) * 8u + 4u);
        uint8_t cr = (uint8_t)((i >> 13) * 8u + 4u);
        uint32_t sample = jpeg_cube_sample(cube, luma, jpeg_cube_chroma(cb, cr));
        uint32_t dy = (uint32_t)(255 + (int)(sample & 255u) - luma);
        uint32_t db = (uint32_t)(255 + (int)((sample >> 8) & 255u) - cb);
        uint32_t dr = (uint32_t)(255 + (int)(sample >> 16) - cr);
        table[i] = dy | (db << 10) | (dr << 20);
    }
}

void jpeg_cube_apply(const uint32_t *table, uint8_t *y, uint8_t *uv, uint32_t width)
{
    for (uint32_t x = 0u; x < width; x += 2u) {
        uint32_t base = ((uint32_t)(uv[x] >> 3) << 8) | ((uint32_t)(uv[x + 1u] >> 3) << 13);
        uint32_t a = table[base | y[x]];
        uint32_t b = table[base | y[x + 1u]];
        uint32_t sum = a + b + (1u << 10) + (1u << 20);
        y[x] = clamp_u8((int)y[x] + (int)(a & 511u) - 255);
        y[x + 1u] = clamp_u8((int)y[x + 1u] + (int)(b & 511u) - 255);
        uv[x] = clamp_u8((int)uv[x] + (int)((sum >> 11) & 511u) - 255);
        uv[x + 1u] = clamp_u8((int)uv[x + 1u] + (int)(sum >> 21) - 255);
    }
}
