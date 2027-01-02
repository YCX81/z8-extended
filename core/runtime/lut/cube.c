/* SPDX-License-Identifier: GPL-3.0-only */
/* V71.7 Deduplicated .cube 1D/3D LUT Parser & Tetrahedral Interpolator.
 * Adapted from PIPA's Fenestra-Z8-C311-source (GPL-3.0-only)/modules/jpeg_lut/cube.c.
 * Strictly scalar (-mgeneral-regs-only), zero FP, zero SIMD, zero .data/.bss.
 */
#include "cube.h"
#include "v71r7_lut_abi.h"

#if defined(__aarch64__) && defined(__ELF__) && !defined(V71R7_HOST_TEST)
#define LUT_LARGE_A __attribute__((section(".reserve_slot_a.lut_cube"), noinline, minsize))
#define LUT_LARGE_B __attribute__((section(".reserve_slot_b.lut_cube"), noinline, minsize))
#define LUT_LARGE_D __attribute__((section(".reserve_slot_d.lut_cube"), noinline, minsize))
#else
#define LUT_LARGE_A
#define LUT_LARGE_B
#define LUT_LARGE_D
#endif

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

LUT_LARGE_A int jpeg_cube_probe_grid(const char *line, uint32_t *grid_out)
{
    if (!line || !grid_out) {
        return -1;
    }
    char *p = (char *)line;
    p = skip_ws(p);
    if (!match_token(&p, "LUT_3D_SIZE")) {
        return 0;
    }
    if (!is_digit(*p)) {
        return -1;
    }
    uint32_t grid = 0u;
    while (is_digit(*p)) {
        grid = grid * 10u + (uint32_t)(*p++ - '0');
        if (grid > CUBE_COMPACT_MAX_GRID) {
            return -1;
        }
    }
    if (grid < 2u || !at_end(skip_ws(p))) {
        return -1;
    }
    *grid_out = grid;
    return 1;
}

LUT_LARGE_B void jpeg_cube_compact_layout(uint32_t grid, uint32_t *node_bytes,
                                          uint32_t *table_bytes)
{
    uint32_t nodes = (grid >= 2u && grid <= CUBE_COMPACT_MAX_GRID)
                         ? grid * grid * grid : 0u;
    uint32_t bytes_per_node = grid <= CUBE_COMPACT_16BIT_MAX_GRID ? 2u : 1u;
    if (node_bytes) {
        *node_bytes = bytes_per_node;
    }
    if (table_bytes) {
        *table_bytes = nodes * 3u * bytes_per_node;
    }
}

LUT_LARGE_B void jpeg_cube_compact_init(JpegCubeCompact *cube, uint32_t grid, uint8_t *nodes,
                                        uint32_t node_bytes)
{
    if (!cube) {
        return;
    }
    uint32_t bytes_per_node = node_bytes;
    if (bytes_per_node != 1u && bytes_per_node != 2u) {
        uint32_t unused = 0u;
        jpeg_cube_compact_layout(grid, &bytes_per_node, &unused);
    }
    uint32_t nodes_total = grid * grid * grid;
    cube->grid = grid;
    cube->count = 0u;
    cube->flags = 0u;
    cube->node_bytes = bytes_per_node;
    cube->table_bytes = nodes_total * 3u * bytes_per_node;
    cube->window_begin = 0u;
    cube->window_end = nodes_total;
    for (unsigned c = 0u; c < 3u; ++c) {
        cube->low[c] = 0;
        cube->high[c] = UNIT;
    }
    cube->nodes = nodes;
}

LUT_LARGE_B void jpeg_cube_compact_set_window(JpegCubeCompact *cube, uint32_t begin,
                                              uint32_t end)
{
    if (!cube) {
        return;
    }
    cube->window_begin = begin;
    cube->window_end = end;
}

LUT_LARGE_B int jpeg_cube_compact_line(JpegCubeCompact *cube, char *line)
{
    if (!cube || !line || !cube->nodes || !cube->grid) {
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
    if (match_token(&p, "LUT_3D_SIZE")) {
        return 0;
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
        if ((cube->flags & (MINIMUM | MAXIMUM | RANGE)) ||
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
    if (!cube->count && (match_token(&p, "LUT_1D_SIZE") ||
                         match_token(&p, "LUT_1D_INPUT_RANGE"))) {
        return 0;
    }
    int32_t rgb[3];
    uint32_t n = cube->grid;
    uint32_t limit = n * n * n;
    if (cube->count >= limit || !parse_numbers(p, rgb, 3u)) {
        return 0;
    }
    if (cube->count >= cube->window_begin && cube->count < cube->window_end) {
        uint8_t *dst = cube->nodes +
            (size_t)(cube->count - cube->window_begin) * 3u * cube->node_bytes;
        for (unsigned c = 0u; c < 3u; ++c) {
            int32_t value = rgb[c] < 0 ? 0 : (rgb[c] > UNIT ? UNIT : rgb[c]);
            if (cube->node_bytes == 2u) {
                uint16_t v = (uint16_t)(((uint64_t)value * 65535u + UNIT / 2u) / UNIT);
                dst[c * 2u] = (uint8_t)v;
                dst[c * 2u + 1u] = (uint8_t)(v >> 8);
            } else {
                dst[c] = (uint8_t)(((uint64_t)value * 255u + UNIT / 2u) / UNIT);
            }
        }
    }
    ++cube->count;
    return 1;
}

static LUT_LARGE_D unsigned coordinate_grid(uint32_t grid, int32_t low, int32_t high,
                                            unsigned v, unsigned cell_units)
{
    int64_t offset = (int64_t)v * UNIT - (int64_t)low * 255;
    int64_t span = ((int64_t)high - low) * 255;
    unsigned top = (grid - 1u) * cell_units;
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

LUT_LARGE_B int jpeg_cube_compact_finish(JpegCubeCompact *cube)
{
    if (!cube || !cube->nodes) {
        return 0;
    }
    uint32_t n = cube->grid;
    if (n < 2u || n > CUBE_COMPACT_MAX_GRID || cube->count != n * n * n) {
        return 0;
    }
    uint32_t total = n * n * n;
    if ((cube->node_bytes != 1u && cube->node_bytes != 2u) ||
        cube->table_bytes != total * 3u * cube->node_bytes ||
        cube->window_begin >= cube->window_end || cube->window_end > total) {
        return 0;
    }
    for (unsigned c = 0u; c < 3u; ++c) {
        if (cube->high[c] <= cube->low[c]) {
            return 0;
        }
        for (unsigned v = 0u; v < 256u; ++v) {
            cube->axis[c][v] =
                (uint16_t)coordinate_grid(n, cube->low[c], cube->high[c], v, 256u);
        }
    }
    return 1;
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
            cube->axis[c][v] = (uint16_t)coordinate_grid(cube->grid, cube->low[c],
                                                        cube->high[c], v, 256u);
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

static LUT_LARGE_D int compact_load_node(const JpegCubeCompact *cube, uint32_t index,
                                         unsigned out[3])
{
    if (index < cube->window_begin || index >= cube->window_end) {
        return 0;
    }
    size_t node = (size_t)(index - cube->window_begin);
    if (cube->node_bytes == 2u) {
        const uint8_t *p = cube->nodes + node * 6u;
        for (unsigned c = 0u; c < 3u; ++c) {
            out[c] = (unsigned)p[c * 2u] | ((unsigned)p[c * 2u + 1u] << 8);
        }
    } else {
        const uint8_t *p = cube->nodes + node * 3u;
        for (unsigned c = 0u; c < 3u; ++c) {
            out[c] = p[c];
        }
    }
    return 1;
}

static LUT_LARGE_D void compact_tetra(const JpegCubeCompact *cube, uint8_t r, uint8_t g,
                                      uint8_t b, uint32_t idx[4], unsigned w[4])
{
    unsigned n = cube->grid;
    uint32_t end = (n - 1u) << 8;
    uint32_t pos[3] = { cube->axis[0][r], cube->axis[1][g], cube->axis[2][b] };
    uint32_t step[3] = { 1u, n, n * n };
    uint32_t frac[3];
    uint32_t base = 0u;
    for (unsigned c = 0u; c < 3u; ++c) {
        uint32_t lo = (pos[c] - (pos[c] == end ? 1u : 0u)) >> 8;
        base += lo * step[c];
        frac[c] = pos[c] - (lo << 8);
    }
    /* Descending fractions by insertion sort; equal fractions have zero weight. */
    for (unsigned i = 1u; i < 3u; ++i) {
        uint32_t f = frac[i], s = step[i];
        unsigned j = i;
        while (j > 0u && frac[j - 1u] < f) {
            frac[j] = frac[j - 1u];
            step[j] = step[j - 1u];
            --j;
        }
        frac[j] = f;
        step[j] = s;
    }
    w[0] = 256u - frac[0];
    w[1] = frac[0] - frac[1];
    w[2] = frac[1] - frac[2];
    w[3] = frac[2];
    idx[0] = base;
    idx[1] = base + step[0];
    idx[3] = base + 1u + n + n * n;
    idx[2] = idx[3] - step[2];
}

LUT_LARGE_A void jpeg_cube_compact_rgb(const JpegCubeCompact *cube, uint8_t r, uint8_t g,
                                       uint8_t b, uint8_t out[3])
{
    if (!cube || !cube->nodes || !out) {
        return;
    }
    uint32_t idx[4];
    unsigned w[4];
    compact_tetra(cube, r, g, b, idx, w);
    unsigned n0[3], n1[3], n2[3], n3[3];
    (void)compact_load_node(cube, idx[0], n0);
    (void)compact_load_node(cube, idx[1], n1);
    (void)compact_load_node(cube, idx[2], n2);
    (void)compact_load_node(cube, idx[3], n3);
    for (unsigned c = 0u; c < 3u; ++c) {
        uint32_t value = w[0] * n0[c] + w[1] * n1[c] +
                         w[2] * n2[c] + w[3] * n3[c];
        if (cube->node_bytes == 2u) {
            out[c] = (uint8_t)jpeg_cube_reduce((value + 32896u) >> 8);
        } else {
            out[c] = (uint8_t)((value + 128u) >> 8);
        }
    }
}

LUT_LARGE_D int jpeg_cube_compact_sample_partial(const JpegCubeCompact *cube,
                                                 unsigned luma, JpegCubeChroma offset,
                                                 uint32_t *sample_out)
{
    if (!cube || !cube->nodes || !sample_out) {
        return 0;
    }
    int rr = (int)luma + offset.r;
    int gg = (int)luma + offset.g;
    int bb = (int)luma + offset.b;
    uint8_t r8 = (uint8_t)(rr < 0 ? 0 : (rr > 255 ? 255 : rr));
    uint8_t g8 = (uint8_t)(gg < 0 ? 0 : (gg > 255 ? 255 : gg));
    uint8_t b8 = (uint8_t)(bb < 0 ? 0 : (bb > 255 ? 255 : bb));
    uint32_t idx[4];
    unsigned w[4];
    compact_tetra(cube, r8, g8, b8, idx, w);
    unsigned n0[3], n1[3], n2[3], n3[3];
    if (!compact_load_node(cube, idx[0], n0) ||
        !compact_load_node(cube, idx[1], n1) ||
        !compact_load_node(cube, idx[2], n2) ||
        !compact_load_node(cube, idx[3], n3)) {
        return 0;
    }
    uint8_t rgb[3];
    for (unsigned c = 0u; c < 3u; ++c) {
        uint32_t value = w[0] * n0[c] + w[1] * n1[c] +
                         w[2] * n2[c] + w[3] * n3[c];
        if (cube->node_bytes == 2u) {
            rgb[c] = (uint8_t)jpeg_cube_reduce((value + 32896u) >> 8);
        } else {
            rgb[c] = (uint8_t)((value + 128u) >> 8);
        }
    }
    int r = rgb[0], g = rgb[1], b = rgb[2];
    int yv  = (19595 * r + 38470 * g + 7471 * b + 32768) >> 16;
    int cbv = 128 + ((-11059 * r - 21709 * g + 32768 * b + 32768) >> 16);
    int crv = 128 + ((32768 * r - 27439 * g - 5329 * b + 32768) >> 16);
    uint32_t y  = (uint32_t)(yv < 0 ? 0 : (yv > 255 ? 255 : yv));
    uint32_t cb = (uint32_t)(cbv < 0 ? 0 : (cbv > 255 ? 255 : cbv));
    uint32_t cr = (uint32_t)(crv < 0 ? 0 : (crv > 255 ? 255 : crv));
    *sample_out = y | (cb << 8) | (cr << 16);
    return 1;
}

LUT_LARGE_D uint32_t jpeg_cube_compact_sample(const JpegCubeCompact *cube, unsigned luma,
                                              JpegCubeChroma offset)
{
    uint32_t sample = 0u;
    (void)jpeg_cube_compact_sample_partial(cube, luma, offset, &sample);
    return sample;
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
