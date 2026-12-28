/* SPDX-License-Identifier: GPL-3.0-only
 * Pure-EL1 Synchronous Post-Record MOV Embedder & N-RAW .gcsv Sidecar Exporter.
 *
 * Pure integer arithmetic (-mgeneral-regs-only safe, zero FP/NEON instructions).
 * Allocates working buffers exclusively from the 11 MiB General pool (pool=0).
 */
#include "z8_gyro_embed.h"
#include "z8_gyro_ibis.h"
#include <stddef.h>

#define EMB_IO_BUF_CAP          24576u /* 24 KiB write staging buffer         */
#define EMB_GY_READ_RECS        128u   /* 128 x 32 B = 4 KiB ~GY read chunk   */
#define EMB_IMU_WIN_CAP         512u   /* Sliding IMU window for frame pack   */
#define EMB_META_Q_CAP          256u   /* Sliding VrCtx meta queue            */
#define EMB_PRE_BIAS_CAP        1024u  /* Pre-roll samples for quiet bias est */
#define EMB_NCTG_SCAN_MAX       16384u /* Prefix scan window for front moov   */

/* ============================================================================
 * Minimal libc-free helpers (safe in freestanding AArch64 EL1)
 * ============================================================================ */
static void emb_memcpy(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    uint32_t i;
    for (i = 0u; i < n; ++i) d[i] = s[i];
}

static void emb_memset(void *dst, uint8_t v, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    uint32_t i;
    for (i = 0u; i < n; ++i) d[i] = v;
}

static uint32_t emb_strlen(const char *s)
{
    uint32_t n = 0u;
    if (!s) return 0u;
    while (s[n] != '\0') n++;
    return n;
}

static int emb_same4(const uint8_t *p, const char tag[4])
{
    return p[0] == (uint8_t)tag[0] && p[1] == (uint8_t)tag[1] &&
           p[2] == (uint8_t)tag[2] && p[3] == (uint8_t)tag[3];
}

static uint16_t rd_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint32_t rd_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] <<  8) |  (uint32_t)p[3];
}

static uint64_t rd_be64(const uint8_t *p)
{
    return ((uint64_t)rd_be32(p) << 32) | (uint64_t)rd_be32(p + 4u);
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr_be16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFFu);
}

static void wr_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >>  8);
    p[3] = (uint8_t)(v & 0xFFu);
}

static void wr_be64(uint8_t *p, uint64_t v)
{
    wr_be32(p,      (uint32_t)(v >> 32));
    wr_be32(p + 4u, (uint32_t)(v & 0xFFFFFFFFu));
}

static void wr_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void wr_le64(uint8_t *p, uint64_t v)
{
    wr_le32(p,      (uint32_t)(v & 0xFFFFFFFFu));
    wr_le32(p + 4u, (uint32_t)(v >> 32));
}

static int emb_join_ext(const char *base, const char *ext, char *out, uint32_t cap)
{
    uint32_t nb = emb_strlen(base);
    uint32_t ne = emb_strlen(ext);
    if (nb == 0u || ne == 0u || nb + ne + 1u > cap) return 0;
    emb_memcpy(out, base, nb);
    emb_memcpy(out + nb, ext, ne);
    out[nb + ne] = '\0';
    return 1;
}

/* ============================================================================
 * Pure-Integer IEEE-754 Bit Encoders (round-to-nearest-even, zero FP insns!)
 * ============================================================================ */
static uint32_t clz64_u(uint64_t v)
{
    return (v == 0u) ? 64u : (uint32_t)__builtin_clzll(v);
}

uint64_t z8_gf_u64_to_f64_bits(uint64_t v)
{
    uint32_t msb, shift;
    uint64_t exp, mant;
    if (v == 0u) return 0u;
    msb = 63u - clz64_u(v);
    exp = (uint64_t)(1023u + msb);
    if (msb <= 52u) {
        mant = (v << (52u - msb)) & UINT64_C(0x000FFFFFFFFFFFFF);
    } else {
        shift = msb - 52u;
        uint64_t shifted = v >> shift;
        uint64_t rem_mask = (UINT64_C(1) << shift) - 1u;
        uint64_t rem = v & rem_mask;
        uint64_t half = UINT64_C(1) << (shift - 1u);
        if (rem > half || (rem == half && (shifted & 1u))) {
            shifted++;
            if (shifted == (UINT64_C(1) << 53)) {
                shifted >>= 1;
                exp++;
            }
        }
        mant = shifted & UINT64_C(0x000FFFFFFFFFFFFF);
    }
    return (exp << 52) | mant;
}

uint64_t z8_gf_i64_to_f64_bits(int64_t v)
{
    if (v == 0) return 0u;
    if (v < 0) {
        uint64_t mag = (uint64_t)(-(v + 1)) + 1u;
        return (UINT64_C(1) << 63) | z8_gf_u64_to_f64_bits(mag);
    }
    return z8_gf_u64_to_f64_bits((uint64_t)v);
}

/* Convert unsigned Q32 fixed-point value (val = mag_q32 * 2^-32) + sign to IEEE f32 */
uint32_t z8_gf_q32_to_f32_bits(uint64_t mag_q32, int neg)
{
    uint32_t msb;
    int32_t exp_unbiased, exp_biased;
    uint64_t mant;
    if (mag_q32 == 0u) return 0u;
    msb = 63u - clz64_u(mag_q32);
    exp_unbiased = (int32_t)msb - 32;
    exp_biased   = exp_unbiased + 127;
    if (exp_biased <= 0) return 0u;
    if (exp_biased >= 255) return (neg ? UINT32_C(0x80000000) : 0u) | UINT32_C(0x7F800000);

    if (msb <= 23u) {
        mant = (mag_q32 << (23u - msb)) & 0x7FFFFFu;
    } else {
        uint32_t shift = msb - 23u;
        uint64_t shifted = mag_q32 >> shift;
        uint64_t rem_mask = (UINT64_C(1) << shift) - 1u;
        uint64_t rem = mag_q32 & rem_mask;
        uint64_t half = UINT64_C(1) << (shift - 1u);
        if (rem > half || (rem == half && (shifted & 1u))) {
            shifted++;
            if (shifted == (UINT64_C(1) << 24)) {
                shifted >>= 1;
                exp_biased++;
            }
        }
        mant = shifted & 0x7FFFFFu;
    }
    return (neg ? UINT32_C(0x80000000) : 0u) | ((uint32_t)exp_biased << 23) | (uint32_t)mant;
}

uint32_t z8_gf_ratio_to_f32_bits(uint64_t num, uint64_t den, int neg)
{
    uint64_t q32;
    if (num == 0u || den == 0u) return 0u;
    /* Scale num to Q32 without overflow */
    if (num <= (UINT64_MAX >> 32)) {
        q32 = ((num << 32) + (den >> 1)) / den;
    } else {
        uint64_t integer = num / den;
        uint64_t rem     = num % den;
        q32 = (integer << 32) | (((rem << 32) + (den >> 1)) / den);
    }
    return z8_gf_q32_to_f32_bits(q32, neg);
}

/* ============================================================================
 * Nikon Shutter Speed Table (TV index = val + 30, range 0..120 -> 30s..1/32000s)
 * ============================================================================ */
static const uint32_t k_nikon_shutter_us[121] = {
    30000000u, 28000000u, 25000000u, 20000000u, 20000000u, 18000000u,
    15000000u, 14000000u, 13000000u, 10000000u, 10000000u,  9000000u,
     8000000u,  7100000u,  6000000u,  6000000u,  5000000u,  4500000u,
     4000000u,  3600000u,  3000000u,  3000000u,  2500000u,  2200000u,
     2000000u,  1800000u,  1600000u,  1500000u,  1300000u,  1100000u,
     1000000u,   769231u,   769231u,   666667u,   625000u,   500000u,
      500000u,   400000u,   400000u,   333333u,   333333u,   250000u,
      250000u,   200000u,   200000u,   166667u,   166667u,   125000u,
      125000u,   100000u,   100000u,    76923u,    76923u,    66667u,
       66667u,    50000u,    50000u,    40000u,    40000u,    33333u,
       33333u,    25000u,    25000u,    22222u,    20000u,    16667u,
       16667u,    12500u,    12500u,    11111u,    10000u,     8000u,
        8000u,     6250u,     6250u,     5556u,     5000u,     4000u,
        4000u,     3125u,     3125u,     2857u,     2500u,     2000u,
        2000u,     1562u,     1562u,     1333u,     1250u,     1000u,
        1000u,      800u,      800u,      667u,      625u,      500u,
         500u,      400u,      400u,      333u,      312u,      250u,
         250u,      200u,      200u,      167u,      156u,      125u,
         125u,      100u,      100u,       83u,       78u,       62u,
          62u,       50u,       50u,       42u,       39u,       31u,
          31u
};

static uint32_t exp_from_raw(uint32_t eb, uint32_t et)
{
    int32_t tv = (int32_t)et;
    int32_t val;
    int32_t idx;
    if (eb == 0u) return 0u;
    if (eb == 1u || eb == 6u) {
        val = tv;
    } else {
        /* Rounded TV conversion: round(tv * 6 / eb) avoids truncating 1/50 -> 1/45 */
        int64_t num = (int64_t)tv * 6LL;
        if (num >= 0) val = (int32_t)((num + (int64_t)(eb >> 1)) / (int64_t)eb);
        else          val = (int32_t)((num - (int64_t)(eb >> 1)) / (int64_t)eb);
    }
    if (val > 1000 || val < -1000) return 0u;
    idx = val + 30;
    if (idx < 0 || idx > 120) return 0u;
    return k_nikon_shutter_us[idx];
}

static uint32_t fallback_readout_us(uint32_t t_us, uint32_t vw)
{
    if (t_us < 11001u || vw < 3000u) return 4900u;
    if (vw >= 5000u && vw <= 7000u)  return ((vw >> 3) > 624u) ? 9400u : 4900u;
    return 14400u;
}

/* ============================================================================
 * MOV Front-moov + NCTG Parser & Trailer Detector
 * ============================================================================ */
static int vfs_read_exact(const Z8GfPlatformOps *ops, int32_t fd, uint64_t off,
                          void *buf, uint32_t len, uint32_t *got_out)
{
    uint64_t pos = 0u;
    uint32_t total = 0u;
    if (ops->vfs_seek64(ops->ctx, fd, (int64_t)off, Z8_GF_SEEK_SET, &pos) != 0) return -1;
    while (total < len) {
        uint32_t n = 0u;
        if (ops->vfs_read(ops->ctx, fd, (uint8_t *)buf + total, len - total, &n) != 0) return -1;
        if (n == 0u) break;
        total += n;
    }
    if (got_out) *got_out = total;
    return 0;
}

static void parse_nctg_tags(const uint8_t *b, uint32_t len, Z8GfMovInfo *info)
{
    uint32_t i = 0u;
    while (i + 10u <= len) {
        /* Real Nikon Z8 NCTG entries use an 8-byte big-endian header:
         *   01 10 <tag:u16> <type:u16> <count:u16> <payload...>
         *   01 10 92 0A (type 5 rational, count 1): FocalLength
         *   01 10 82 9A (type 5 rational, count 1): ExposureTime
         *   01 10 A4 34 (type 2 ASCII,    count N): LensModel */
        if (b[i] == 0x01u && b[i + 1u] == 0x10u) {
            uint16_t tag = rd_be16(b + i + 2u);
            uint16_t typ = rd_be16(b + i + 4u);
            uint16_t cnt = rd_be16(b + i + 6u);
            uint32_t off = i + 8u;
            if (tag == 0x920Au && typ == 5u && cnt >= 1u && off + 8u <= len) {
                uint32_t num = rd_be32(b + off);
                uint32_t den = rd_be32(b + off + 4u);
                if (num > 0u && den > 0u) {
                    uint64_t mm_x1000 = ((uint64_t)num * 1000ULL * Z8_GF_FOCAL_CAL_NUM) /
                                        ((uint64_t)den * Z8_GF_FOCAL_CAL_DEN);
                    if (mm_x1000 >= 5000u && mm_x1000 <= 2000000u) {
                        info->focal_mm_x1000 = (uint32_t)mm_x1000;
                    }
                }
            } else if (tag == 0x829Au && typ == 5u && cnt >= 1u && off + 8u <= len) {
                uint32_t num = rd_be32(b + off);
                uint32_t den = rd_be32(b + off + 4u);
                if (num > 0u && den > 0u) {
                    uint64_t eus = ((uint64_t)num * 1000000ULL) / (uint64_t)den;
                    if (eus >= 1u && eus <= 1000000u) info->exp_us = (uint32_t)eus;
                }
            } else if (tag == 0xA434u && typ == 2u && cnt > 0u && off < len) {
                uint32_t k, ncopy = (uint32_t)cnt;
                if (off + ncopy > len) ncopy = len - off;
                if (ncopy >= (uint32_t)sizeof(info->lens_name)) {
                    ncopy = (uint32_t)sizeof(info->lens_name) - 1u;
                }
                for (k = 0u; k < ncopy && b[off + k] != 0u; ++k) {
                    info->lens_name[k] = (char)b[off + k];
                }
                info->lens_name[k] = '\0';
            }
        }
        i++;
    }
}

static void scan_nctg_stream(const Z8GfPlatformOps *ops, int32_t fd,
                             uint64_t start, uint64_t end,
                             uint8_t *buf, uint32_t buf_cap,
                             Z8GfMovInfo *info)
{
    uint64_t limit = start + UINT64_C(65536);
    uint64_t pos = start;
    if (end < limit) limit = end;
    if (buf_cap < 256u) return;

    while (pos < limit) {
        uint64_t rem = limit - pos;
        uint32_t want = (rem > (uint64_t)buf_cap) ? buf_cap : (uint32_t)rem;
        uint32_t got = 0u;
        if (vfs_read_exact(ops, fd, pos, buf, want, &got) != 0 || got < 12u) break;
        parse_nctg_tags(buf, got, info);
        if (pos + (uint64_t)got >= limit || got <= 64u) break;
        /* Overlap 64 B so no NCTG entry splits across a chunk boundary */
        pos += (uint64_t)(got - 64u);
    }
}

static void parse_trak_stream(const Z8GfPlatformOps *ops, int32_t fd,
                              uint64_t trak_start, uint64_t trak_end,
                              uint8_t *buf, uint32_t buf_cap,
                              Z8GfMovInfo *info)
{
    uint32_t vw = 0u, vh = 0u;
    uint32_t mdhd_ts = 0u;
    uint64_t mdhd_dur = 0u;
    uint32_t stts_frames = 0u, stts_delta = 0u;
    uint32_t stsz_frames = 0u;
    int is_vide = 0;

    uint64_t stack_s[8], stack_e[8];
    uint32_t sp = 1u;
    stack_s[0] = trak_start;
    stack_e[0] = trak_end;

    while (sp > 0u) {
        uint64_t off, end;
        sp--;
        off = stack_s[sp];
        end = stack_e[sp];

        while (off + 8u <= end) {
            uint8_t hdr16[16];
            uint32_t got = 0u;
            uint64_t sz;
            uint32_t hlen = 8u;
            uint64_t pay_pos, plen;

            if (vfs_read_exact(ops, fd, off, hdr16,
                               (end - off >= 16u) ? 16u : (uint32_t)(end - off),
                               &got) != 0 || got < 8u) {
                break;
            }
            sz = (uint64_t)rd_be32(hdr16);
            if (sz == 1u) {
                if (got < 16u) break;
                sz   = rd_be64(hdr16 + 8u);
                hlen = 16u;
            } else if (sz == 0u) {
                sz = end - off;
            }
            if (sz < (uint64_t)hlen || off + sz > end) break;

            pay_pos = off + (uint64_t)hlen;
            plen    = sz - (uint64_t)hlen;

            if (emb_same4(hdr16 + 4u, "mdia") ||
                emb_same4(hdr16 + 4u, "minf") ||
                emb_same4(hdr16 + 4u, "stbl")) {
                if (sp < 8u) {
                    stack_s[sp] = pay_pos;
                    stack_e[sp] = off + sz;
                    sp++;
                }
            } else if (emb_same4(hdr16 + 4u, "tkhd") && plen >= 84u) {
                uint32_t rlen = (plen > 104u) ? 104u : (uint32_t)plen;
                if (vfs_read_exact(ops, fd, pay_pos, buf, rlen, &got) == 0 && got >= 84u) {
                    uint8_t ver = buf[0];
                    uint32_t wh_off = (ver == 1u) ? 88u : 76u;
                    if (wh_off + 8u <= got) {
                        vw = rd_be16(buf + wh_off);
                        vh = rd_be16(buf + wh_off + 4u);
                    }
                }
            } else if (emb_same4(hdr16 + 4u, "mdhd") && plen >= 20u) {
                uint32_t rlen = (plen > 40u) ? 40u : (uint32_t)plen;
                if (vfs_read_exact(ops, fd, pay_pos, buf, rlen, &got) == 0 && got >= 20u) {
                    uint8_t ver = buf[0];
                    if (ver == 1u && got >= 32u) {
                        mdhd_ts  = rd_be32(buf + 20u);
                        mdhd_dur = rd_be64(buf + 24u);
                    } else if (ver == 0u && got >= 20u) {
                        mdhd_ts  = rd_be32(buf + 12u);
                        mdhd_dur = (uint64_t)rd_be32(buf + 16u);
                    }
                }
            } else if (emb_same4(hdr16 + 4u, "hdlr") && plen >= 12u) {
                if (vfs_read_exact(ops, fd, pay_pos, buf, 16u, &got) == 0 && got >= 12u) {
                    if (emb_same4(buf + 8u, "vide")) is_vide = 1;
                }
            } else if (emb_same4(hdr16 + 4u, "stts") && plen >= 16u) {
                uint32_t rlen = (plen > (uint64_t)buf_cap) ? buf_cap : (uint32_t)plen;
                if (vfs_read_exact(ops, fd, pay_pos, buf, rlen, &got) == 0 && got >= 16u) {
                    uint32_t cnt = rd_be32(buf + 4u);
                    uint32_t k;
                    stts_frames = 0u;
                    for (k = 0u; k < cnt && 8u + (k + 1u) * 8u <= got; ++k) {
                        uint32_t sc = rd_be32(buf + 8u + k * 8u);
                        uint32_t sd = rd_be32(buf + 12u + k * 8u);
                        if (k == 0u) stts_delta = sd;
                        stts_frames += sc;
                    }
                }
            } else if (emb_same4(hdr16 + 4u, "stsz") && plen >= 12u) {
                /* Only read the 12 B stsz header (never the 100+ KiB sample-size array!) */
                if (vfs_read_exact(ops, fd, pay_pos, buf, 12u, &got) == 0 && got >= 12u) {
                    stsz_frames = rd_be32(buf + 8u);
                }
            }

            off += sz;
        }
    }

    if (is_vide && vw > 0u && vh > 0u && mdhd_ts > 0u) {
        uint32_t nf = stts_frames ? stts_frames : stsz_frames;
        if (stsz_frames > nf) nf = stsz_frames;
        if (stts_delta == 0u && nf > 0u && mdhd_dur > 0u) {
            stts_delta = (uint32_t)(mdhd_dur / (uint64_t)nf);
        }
        if (nf > 0u && stts_delta > 0u) {
            uint64_t tus = ((uint64_t)stts_delta * 1000000ULL) / (uint64_t)mdhd_ts;
            if (tus >= 500u && tus <= 200000u) {
                info->vw        = vw;
                info->vh        = vh;
                info->vid_ts    = mdhd_ts;
                info->vid_dur   = mdhd_dur ? mdhd_dur : ((uint64_t)nf * (uint64_t)stts_delta);
                info->vid_delta = stts_delta;
                info->nframes   = nf;
                info->t_us      = (uint32_t)tus;
            }
        }
    }
}

static int box_contains_gyroflow_tag(const uint8_t *b, uint32_t len)
{
    uint32_t i;
    const char *needle = "GyroflowTelemetry";
    const uint32_t nlen = 17u;
    if (len < nlen) return 0;
    for (i = 0u; i + nlen <= len; ++i) {
        uint32_t k = 0u;
        while (k < nlen && b[i + k] == (uint8_t)needle[k]) k++;
        if (k == nlen) return 1;
    }
    return 0;
}

int z8_gf_parse_mov_info(const Z8GfPlatformOps *ops,
                         const char *mov_path,
                         Z8GfMovInfo *info_out)
{
    int32_t fd;
    uint64_t fsize = 0u;
    uint64_t pos = 0u;
    uint8_t *buf;
    const uint32_t buf_cap = 4096u;
    uint32_t moov_count = 0u;

    if (!ops || !mov_path || !info_out) return Z8_GF_ERR_BAD_ARG;
    emb_memset(info_out, 0u, (uint32_t)sizeof(*info_out));
    info_out->next_track_id  = 3u;
    info_out->focal_mm_x1000 = Z8_GF_DEFAULT_FOCAL_X1000;
    emb_memcpy(info_out->lens_name, "NIKKOR Z", 9u);

    fd = ops->vfs_open(ops->ctx, mov_path, Z8_GF_VFS_O_RDONLY);
    if (fd < 0) return Z8_GF_ERR_MOV_OPEN;

    if (ops->vfs_seek64(ops->ctx, fd, 0, Z8_GF_SEEK_END, &fsize) != 0 || fsize < 64u) {
        ops->vfs_close(ops->ctx, fd);
        return Z8_GF_ERR_MOV_SEEK;
    }
    info_out->orig_end = fsize;

    buf = (uint8_t *)ops->alloc_general(ops->ctx, buf_cap);
    if (!buf) {
        ops->vfs_close(ops->ctx, fd);
        return Z8_GF_ERR_ALLOC;
    }

    /* Stream-walk top-level ISOBMFF boxes (works for any .MOV/.MP4 size and
     * arbitrary multi-hundred-KiB moov boxes on long 4K/8K clips!) */
    while (pos + 8u <= fsize) {
        uint8_t hdr16[16];
        uint32_t got = 0u;
        uint64_t bsz;
        uint32_t hlen = 8u;

        if (vfs_read_exact(ops, fd, pos, hdr16,
                           (fsize - pos >= 16u) ? 16u : (uint32_t)(fsize - pos),
                           &got) != 0 || got < 8u) {
            break;
        }
        bsz = (uint64_t)rd_be32(hdr16);
        if (bsz == 1u) {
            if (got < 16u) break;
            bsz  = rd_be64(hdr16 + 8u);
            hlen = 16u;
        } else if (bsz == 0u) {
            bsz = fsize - pos;
        }
        if (bsz < (uint64_t)hlen || pos + bsz > fsize) break;

        if (emb_same4(hdr16 + 4u, "moov")) {
            uint64_t moov_pay = pos + (uint64_t)hlen;
            uint64_t moov_end = pos + bsz;
            if (moov_count > 0u) {
                uint64_t mlen = moov_end - moov_pay;
                uint32_t rlen = (mlen > (uint64_t)buf_cap) ? buf_cap : (uint32_t)mlen;
                if (vfs_read_exact(ops, fd, moov_pay, buf, rlen, &got) == 0 && got > 8u) {
                    if (box_contains_gyroflow_tag(buf, got)) {
                        info_out->already_embedded = 1;
                    }
                }
            } else {
                /* Stream-walk all children of original moov regardless of size */
                uint64_t coff = moov_pay;
                while (coff + 8u <= moov_end) {
                    uint8_t chdr16[16];
                    uint32_t cgot = 0u;
                    uint64_t csz;
                    uint32_t chlen = 8u;
                    uint64_t cpay, cplen;

                    if (vfs_read_exact(ops, fd, coff, chdr16,
                                       (moov_end - coff >= 16u) ? 16u : (uint32_t)(moov_end - coff),
                                       &cgot) != 0 || cgot < 8u) {
                        break;
                    }
                    csz = (uint64_t)rd_be32(chdr16);
                    if (csz == 1u) {
                        if (cgot < 16u) break;
                        csz   = rd_be64(chdr16 + 8u);
                        chlen = 16u;
                    } else if (csz == 0u) {
                        csz = moov_end - coff;
                    }
                    if (csz < (uint64_t)chlen || coff + csz > moov_end) break;

                    cpay  = coff + (uint64_t)chlen;
                    cplen = csz - (uint64_t)chlen;

                    if (emb_same4(chdr16 + 4u, "mvhd") && cplen >= 100u) {
                        uint32_t rlen = (cplen > 120u) ? 120u : (uint32_t)cplen;
                        if (vfs_read_exact(ops, fd, cpay, buf, rlen, &cgot) == 0 && cgot >= 100u) {
                            uint8_t ver = buf[0];
                            uint32_t nid_off = (ver == 1u) ? 108u : 96u;
                            if (nid_off + 4u <= cgot) {
                                uint32_t nid = rd_be32(buf + nid_off);
                                if (nid >= 2u) info_out->next_track_id = nid;
                            }
                        }
                    } else if (emb_same4(chdr16 + 4u, "trak")) {
                        parse_trak_stream(ops, fd, cpay, coff + csz, buf, buf_cap, info_out);
                    } else if (emb_same4(chdr16 + 4u, "udta") ||
                               emb_same4(chdr16 + 4u, "meta") ||
                               emb_same4(chdr16 + 4u, "NCDT") ||
                               emb_same4(chdr16 + 4u, "NCTG")) {
                        scan_nctg_stream(ops, fd, cpay, coff + csz, buf, buf_cap, info_out);
                    }
                    coff += csz;
                }
            }
            moov_count++;
        } else if (emb_same4(hdr16 + 4u, "NCDT") ||
                   emb_same4(hdr16 + 4u, "NCTG") ||
                   emb_same4(hdr16 + 4u, "udta")) {
            scan_nctg_stream(ops, fd, pos + (uint64_t)hlen, pos + bsz, buf, buf_cap, info_out);
        }
        pos += bsz;
    }

    if (ops->free_general) ops->free_general(ops->ctx, buf);
    ops->vfs_close(ops->ctx, fd);

    if (info_out->nframes == 0u || info_out->t_us == 0u || info_out->vw == 0u) {
        return Z8_GF_ERR_MOV_PARSE;
    }
    return Z8_GF_OK;
}

/* ============================================================================
 * Protobuf Wire-Format Encoder (minimal, zero dynamic allocation)
 * ============================================================================ */
typedef struct {
    uint8_t *buf;
    uint32_t pos;
    uint32_t cap;
    int      overflow;
} PbBuf;

static void pb_put_byte(PbBuf *pb, uint8_t b)
{
    if (pb->pos < pb->cap) pb->buf[pb->pos++] = b;
    else pb->overflow = 1;
}

static void pb_varint(PbBuf *pb, uint64_t v)
{
    do {
        uint8_t b = (uint8_t)(v & 0x7Fu);
        v >>= 7;
        if (v != 0u) b |= 0x80u;
        pb_put_byte(pb, b);
    } while (v != 0u);
}

static void pb_tag(PbBuf *pb, uint32_t field, uint32_t wt)
{
    pb_varint(pb, ((uint64_t)field << 3) | (uint64_t)wt);
}

static void pb_f32(PbBuf *pb, uint32_t field, uint32_t bits)
{
    uint8_t raw[4];
    pb_tag(pb, field, 5u);
    wr_le32(raw, bits);
    if (pb->pos + 4u <= pb->cap) {
        emb_memcpy(pb->buf + pb->pos, raw, 4u);
        pb->pos += 4u;
    } else {
        pb->overflow = 1;
    }
}

static void pb_f64(PbBuf *pb, uint32_t field, uint64_t bits)
{
    uint8_t raw[8];
    pb_tag(pb, field, 1u);
    wr_le64(raw, bits);
    if (pb->pos + 8u <= pb->cap) {
        emb_memcpy(pb->buf + pb->pos, raw, 8u);
        pb->pos += 8u;
    } else {
        pb->overflow = 1;
    }
}

static void pb_bytes(PbBuf *pb, uint32_t field, const void *data, uint32_t len)
{
    pb_tag(pb, field, 2u);
    pb_varint(pb, len);
    if (pb->pos + len <= pb->cap) {
        if (len > 0u) emb_memcpy(pb->buf + pb->pos, data, len);
        pb->pos += len;
    } else {
        pb->overflow = 1;
    }
}

static void pb_str(PbBuf *pb, uint32_t field, const char *s)
{
    pb_bytes(pb, field, s, emb_strlen(s));
}

static void pb_u64(PbBuf *pb, uint32_t field, uint64_t v)
{
    pb_tag(pb, field, 0u);
    pb_varint(pb, v);
}

static uint32_t build_gyroflow_header_pb(uint8_t *out, uint32_t cap,
                                         const Z8GfMovInfo *mov,
                                         uint32_t readout_f0_us)
{
    PbBuf pb = { out, 0u, cap, 0 };
    uint8_t cam_buf[128], vid_buf[64];
    PbBuf cam = { cam_buf, 0u, (uint32_t)sizeof(cam_buf), 0 };
    PbBuf vid = { vid_buf, 0u, (uint32_t)sizeof(vid_buf), 0 };

    /* Camera/Sensor info (Header sub-message field 1..10) */
    pb_str(&cam, 1u, "Nikon");
    pb_str(&cam, 2u, "NIKON Z 8");
    pb_str(&cam, 3u, "Ver.03.11-EL1");
    pb_str(&cam, 4u, "NIKON");
    pb_str(&cam, 5u, mov->lens_name[0] ? mov->lens_name : "NIKKOR Z");
    pb_u64(&cam, 6u, 4350u); /* pixel_pitch_x nm */
    pb_u64(&cam, 7u, 4350u); /* pixel_pitch_y nm */
    pb_u64(&cam, 8u, 8256u); /* sensor full width  */
    pb_u64(&cam, 9u, 4644u); /* sensor 16:9 height */
    pb_f32(&cam, 10u, UINT32_C(0x3F800000)); /* pixel_scale = 1.0f */

    /* Video stream info */
    pb_u64(&vid, 1u, mov->vw);
    pb_u64(&vid, 2u, mov->vh);
    pb_f64(&vid, 3u, z8_gf_u64_to_f64_bits((uint64_t)mov->nframes * (uint64_t)mov->t_us));
    pb_f32(&vid, 4u, z8_gf_ratio_to_f32_bits(1000000u, mov->t_us, 0));

    pb_bytes(&pb, 1u, cam.buf, cam.pos);
    pb_bytes(&pb, 2u, vid.buf, vid.pos);
    pb_str(&pb, 3u, "XYZ");
    pb_u64(&pb, 8u, 201u);
    pb_f64(&pb, 11u, z8_gf_u64_to_f64_bits((uint64_t)readout_f0_us));
    pb_u64(&pb, 12u, 0u);
    return pb.overflow ? 0u : pb.pos;
}

/* ============================================================================
 * Quietest 0.5-Second Window Gyro Bias Estimator (100 samples @ 200 Hz)
 * ============================================================================ */
static void estimate_gyro_bias(const Z8GyImuRecord *recs, uint32_t n, int32_t bias_out[3])
{
    uint32_t win = 100u;
    uint32_t step = 25u;
    uint32_t best_start = 0u;
    int32_t best_span = 0x7FFFFFFF;
    uint32_t s, i, j;

    bias_out[0] = 0;
    bias_out[1] = 0;
    bias_out[2] = 0;
    if (!recs || n < 16u) return;
    if (n < win) {
        win = n;
        step = n;
    }

    for (s = 0u; s + win <= n; s += step) {
        int32_t max_span = 0;
        for (j = 0u; j < 3u; ++j) {
            int32_t mn = 32767, mx = -32768;
            for (i = 0u; i < win; ++i) {
                int32_t v = (int32_t)recs[s + i].gyro_raw[j];
                if (v < mn) mn = v;
                if (v > mx) mx = v;
            }
            if (mx - mn > max_span) max_span = mx - mn;
        }
        if (max_span < best_span) {
            best_span = max_span;
            best_start = s;
        }
    }

    for (j = 0u; j < 3u; ++j) {
        int64_t sum = 0;
        for (i = 0u; i < win; ++i) sum += (int64_t)recs[best_start + i].gyro_raw[j];
        if (sum >= 0) bias_out[j] = (int32_t)((sum + (int64_t)(win >> 1)) / (int64_t)win);
        else          bias_out[j] = (int32_t)((sum - (int64_t)(win >> 1)) / (int64_t)win);
    }
}

/* ============================================================================
 * Buffered Tail Writer + 64-bit `free` Box Failure Rollback + 2nd `moov`
 * ============================================================================ */
typedef struct {
    const Z8GfPlatformOps *ops;
    int32_t  fd;
    uint8_t *buf;
    uint32_t used;
    uint64_t bytes_written;
    int      err;
} TailWriter;

static int tw_flush(TailWriter *tw)
{
    uint32_t off = 0u;
    if (tw->err != 0) return tw->err;
    while (off < tw->used) {
        uint32_t chunk = tw->used - off;
        uint32_t done = 0u;
        if (chunk > 4096u) chunk = 4096u;
        if (tw->ops->vfs_write(tw->ops->ctx, tw->fd, tw->buf + off, chunk, &done) != 0 ||
            done != chunk) {
            tw->err = Z8_GF_ERR_MOV_WRITE;
            return tw->err;
        }
        off += done;
        tw->bytes_written += done;
    }
    tw->used = 0u;
    return Z8_GF_OK;
}

static int tw_write(TailWriter *tw, const void *data, uint32_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    while (len > 0u) {
        uint32_t avail = EMB_IO_BUF_CAP - tw->used;
        uint32_t take  = (len < avail) ? len : avail;
        emb_memcpy(tw->buf + tw->used, p, take);
        tw->used += take;
        p += take;
        len -= take;
        if (tw->used >= EMB_IO_BUF_CAP) {
            if (tw_flush(tw) != Z8_GF_OK) return tw->err;
        }
    }
    return Z8_GF_OK;
}

/* Build canonical 2nd `moov` box containing a single `gpmd` GyroflowTelemetry track. */
static uint32_t build_second_moov(uint8_t *out, uint32_t cap,
                                  const Z8GfMovInfo *mov,
                                  uint64_t data_abs_offset)
{
    /* Compute sizes bottom-up (all fixed, deterministic, ~498 B total) */
    uint8_t stsd32[32], stts[24], stsc[28], stsz[20], co64[24];
    uint8_t stbl[160], nmhd[12], dref[28], dinf[36], minf[240];
    uint8_t mdhd[32], hdlr[56], mdia[360], tkhd[92], trak[480], mvhd[108];
    uint32_t sz_stbl, sz_minf, sz_mdia, sz_trak, sz_moov;

    /* stsd: 1 entry 'gpmd' (16-byte SampleEntry -> total 32 B) */
    emb_memset(stsd32, 0u, 32u);
    wr_be32(stsd32 + 0u,  32u);
    emb_memcpy(stsd32 + 4u, "stsd", 4u);
    wr_be32(stsd32 + 12u, 1u);
    wr_be32(stsd32 + 16u, 16u);
    emb_memcpy(stsd32 + 20u, "gpmd", 4u);
    wr_be16(stsd32 + 30u, 1u); /* data_reference_index = 1 */

    /* stts: 1 entry (nframes, vid_delta) */
    emb_memset(stts, 0u, 24u);
    wr_be32(stts + 0u,  24u);
    emb_memcpy(stts + 4u, "stts", 4u);
    wr_be32(stts + 12u, 1u);
    wr_be32(stts + 16u, mov->nframes);
    wr_be32(stts + 20u, mov->vid_delta);

    /* stsc: 1 entry (first_chunk=1, samples_per_chunk=nframes, sdi=1) */
    emb_memset(stsc, 0u, 28u);
    wr_be32(stsc + 0u,  28u);
    emb_memcpy(stsc + 4u, "stsc", 4u);
    wr_be32(stsc + 12u, 1u);
    wr_be32(stsc + 16u, 1u);
    wr_be32(stsc + 20u, mov->nframes);
    wr_be32(stsc + 24u, 1u);

    /* stsz: fixed sample_size = 512, sample_count = nframes */
    emb_memset(stsz, 0u, 20u);
    wr_be32(stsz + 0u,  20u);
    emb_memcpy(stsz + 4u, "stsz", 4u);
    wr_be32(stsz + 12u, Z8_GF_PROTO_SAMPLE_BYTES);
    wr_be32(stsz + 16u, mov->nframes);

    /* co64: 1 entry = data_abs_offset */
    emb_memset(co64, 0u, 24u);
    wr_be32(co64 + 0u,  24u);
    emb_memcpy(co64 + 4u, "co64", 4u);
    wr_be32(co64 + 12u, 1u);
    wr_be64(co64 + 16u, data_abs_offset);

    /* stbl = 8 + 32 + 24 + 28 + 20 + 24 = 136 B */
    sz_stbl = 8u + 32u + 24u + 28u + 20u + 24u;
    wr_be32(stbl, sz_stbl);
    emb_memcpy(stbl + 4u, "stbl", 4u);
    emb_memcpy(stbl + 8u,   stsd32, 32u);
    emb_memcpy(stbl + 40u,  stts,   24u);
    emb_memcpy(stbl + 64u,  stsc,   28u);
    emb_memcpy(stbl + 92u,  stsz,   20u);
    emb_memcpy(stbl + 112u, co64,   24u);

    /* nmhd (12 B) */
    emb_memset(nmhd, 0u, 12u);
    wr_be32(nmhd, 12u);
    emb_memcpy(nmhd + 4u, "nmhd", 4u);

    /* dref (28 B) + dinf (36 B) */
    emb_memset(dref, 0u, 28u);
    wr_be32(dref, 28u);
    emb_memcpy(dref + 4u, "dref", 4u);
    wr_be32(dref + 12u, 1u);
    wr_be32(dref + 16u, 12u);
    emb_memcpy(dref + 20u, "url ", 4u);
    dref[27] = 1u; /* self-contained */

    wr_be32(dinf, 36u);
    emb_memcpy(dinf + 4u, "dinf", 4u);
    emb_memcpy(dinf + 8u, dref, 28u);

    /* minf = 8 + 12 + 36 + 136 = 192 B */
    sz_minf = 8u + 12u + 36u + sz_stbl;
    wr_be32(minf, sz_minf);
    emb_memcpy(minf + 4u, "minf", 4u);
    emb_memcpy(minf + 8u, nmhd, 12u);
    emb_memcpy(minf + 20u, dinf, 36u);
    emb_memcpy(minf + 56u, stbl, sz_stbl);

    /* mdhd (32 B, version 0) */
    emb_memset(mdhd, 0u, 32u);
    wr_be32(mdhd, 32u);
    emb_memcpy(mdhd + 4u, "mdhd", 4u);
    wr_be32(mdhd + 20u, mov->vid_ts);
    wr_be32(mdhd + 24u, (uint32_t)mov->vid_dur);

    /* hdlr (50 B: 32 + "GyroflowTelemetry\0" 18 B) */
    const uint32_t sz_hdlr = 32u + 18u;
    emb_memset(hdlr, 0u, sz_hdlr);
    wr_be32(hdlr, sz_hdlr);
    emb_memcpy(hdlr + 4u,  "hdlr", 4u);
    emb_memcpy(hdlr + 16u, "meta", 4u);
    emb_memcpy(hdlr + 32u, "GyroflowTelemetry", 18u);

    /* mdia = 8 + 32 + 50 + 192 = 282 B */
    sz_mdia = 8u + 32u + sz_hdlr + sz_minf;
    wr_be32(mdia, sz_mdia);
    emb_memcpy(mdia + 4u, "mdia", 4u);
    emb_memcpy(mdia + 8u, mdhd, 32u);
    emb_memcpy(mdia + 40u, hdlr, sz_hdlr);
    emb_memcpy(mdia + 40u + sz_hdlr, minf, sz_minf);

    /* tkhd (92 B, version 0, flags=3 enabled+in_movie) */
    emb_memset(tkhd, 0u, 92u);
    wr_be32(tkhd, 92u);
    emb_memcpy(tkhd + 4u, "tkhd", 4u);
    tkhd[11] = 3u;
    wr_be32(tkhd + 20u, mov->next_track_id);
    wr_be32(tkhd + 28u, (uint32_t)mov->vid_dur);
    /* Unity matrix */
    wr_be32(tkhd + 48u, 0x00010000u);
    wr_be32(tkhd + 64u, 0x00010000u);
    wr_be32(tkhd + 80u, 0x40000000u);

    /* trak = 8 + 92 + 282 = 382 B */
    sz_trak = 8u + 92u + sz_mdia;
    wr_be32(trak, sz_trak);
    emb_memcpy(trak + 4u, "trak", 4u);
    emb_memcpy(trak + 8u, tkhd, 92u);
    emb_memcpy(trak + 100u, mdia, sz_mdia);

    /* mvhd (108 B, version 0) */
    emb_memset(mvhd, 0u, 108u);
    wr_be32(mvhd, 108u);
    emb_memcpy(mvhd + 4u, "mvhd", 4u);
    wr_be32(mvhd + 20u, mov->vid_ts);
    wr_be32(mvhd + 24u, (uint32_t)mov->vid_dur);
    wr_be32(mvhd + 28u, 0x00010000u); /* rate 1.0 */
    wr_be16(mvhd + 32u, 0x0100u);     /* vol 1.0  */
    wr_be32(mvhd + 44u, 0x00010000u);
    wr_be32(mvhd + 60u, 0x00010000u);
    wr_be32(mvhd + 76u, 0x40000000u);
    wr_be32(mvhd + 104u, mov->next_track_id + 1u);

    /* moov = 8 + 108 + 382 = 498 B */
    sz_moov = 8u + 108u + sz_trak;
    if (sz_moov > cap) return 0u;
    wr_be32(out, sz_moov);
    emb_memcpy(out + 4u, "moov", 4u);
    emb_memcpy(out + 8u, mvhd, 108u);
    emb_memcpy(out + 116u, trak, sz_trak);
    return sz_moov;
}

/* ============================================================================
 * Failure Rollback: Overwrite Partial Trailer as 64-bit `free` Box + Write .z8a
 * ============================================================================ */
static void rollback_mov_tail(const Z8GfPlatformOps *ops, int32_t fd,
                              uint64_t orig_end, uint64_t written)
{
    uint8_t free16[16];
    uint64_t pos = 0u;
    uint32_t done = 0u;
    if (fd < 0 || written < 16u) return;
    wr_be32(free16 + 0u, 1u);
    emb_memcpy(free16 + 4u, "free", 4u);
    wr_be64(free16 + 8u, written);
    if (ops->vfs_seek64(ops->ctx, fd, (int64_t)orig_end, Z8_GF_SEEK_SET, &pos) == 0) {
        (void)ops->vfs_write(ops->ctx, fd, free16, 16u, &done);
    }
}

static void write_diag_z8a(const Z8GfPlatformOps *ops, const char *clip_base,
                           const Z8GfEmbedResult *res, uint64_t open_us, uint32_t open_mseq)
{
    char path[128];
    Z8GfDiagFile diag;
    int32_t fd;
    uint32_t done = 0u;
    if (!emb_join_ext(clip_base, ".z8a", path, (uint32_t)sizeof(path))) return;
    emb_memset(&diag, 0u, (uint32_t)sizeof(diag));
    diag.magic     = Z8_GF_DIAG_MAGIC;
    diag.fields[0] = (uint64_t)(int64_t)res->err;
    diag.fields[1] = res->nframes;
    diag.fields[2] = res->t_us;
    diag.fields[3] = open_us;
    diag.fields[4] = open_mseq;
    diag.fields[5] = res->imu_used;
    diag.fields[6] = res->ibis_applied_samples;
    diag.fields[7] = res->orig_mov_size;
    diag.fields[8] = res->final_mov_size;
    fd = ops->vfs_open(ops->ctx, path, Z8_GF_VFS_O_CREAT_WR);
    if (fd >= 0) {
        (void)ops->vfs_write(ops->ctx, fd, &diag, (uint32_t)sizeof(diag), &done);
        ops->vfs_close(ops->ctx, fd);
    }
}

/* ============================================================================
 * Two-Pass ~GY Anchor + Bias Discovery
 * ============================================================================ */
typedef struct {
    uint32_t anchor_ord;       /* 1-based unique-meta ordinal for frame 0 */
    uint64_t raw_best_ts;      /* VrCtx frame_ts_us of frame 0            */
    uint32_t exp_h0_us;        /* Pre-fill exposure for k-2 rule          */
    uint32_t exp_h1_us;        /* Pre-fill exposure for k-1 rule          */
    uint32_t anchor_by_mseq;   /* 1 if anchored via open_mseq + 3         */
    uint32_t imu_total;
    uint32_t meta_total;
    uint32_t ibis_total;
    uint32_t ibis_active_cnt;
    uint32_t lvr_active_cnt;
    int32_t  bias_raw[3];
} GyScanInfo;

static int scan_gy_pass1(const Z8GfPlatformOps *ops,
                         const char *gy_path,
                         uint64_t open_us,
                         uint32_t open_mseq,
                         uint32_t t_us,
                         GyScanInfo *out)
{
    int32_t fd;
    uint8_t *rbuf;
    Z8GyImuRecord *pre_imu;
    uint32_t pre_imu_n = 0u;
    uint64_t prev_meta_ts = 0u;
    uint32_t ord = 0u;
    uint32_t prev_e0 = 0u, prev_e1 = 0u;

    uint32_t best_mseq_ord = 0u;
    uint64_t best_mseq_ts = 0u;
    uint32_t best_mseq_eh0 = 0u, best_mseq_eh1 = 0u;

    uint32_t best_time_ord = 0u;
    uint64_t best_time_ts = 0u;
    uint64_t best_time_dist = UINT64_MAX;
    uint32_t best_time_eh0 = 0u, best_time_eh1 = 0u;

    uint32_t target_mseq = open_mseq + 3u;
    uint64_t target_ts   = open_us + 60000u;

    emb_memset(out, 0u, (uint32_t)sizeof(*out));

    fd = ops->vfs_open(ops->ctx, gy_path, Z8_GF_VFS_O_RDONLY);
    if (fd < 0) return Z8_GF_ERR_GY_OPEN;

    rbuf    = (uint8_t *)ops->alloc_general(ops->ctx, EMB_GY_READ_RECS * Z8_GY_REC_BYTES);
    pre_imu = (Z8GyImuRecord *)ops->alloc_general(ops->ctx, EMB_PRE_BIAS_CAP * (uint32_t)sizeof(Z8GyImuRecord));
    if (!rbuf || !pre_imu) {
        if (ops->free_general && rbuf)    ops->free_general(ops->ctx, rbuf);
        if (ops->free_general && pre_imu) ops->free_general(ops->ctx, pre_imu);
        ops->vfs_close(ops->ctx, fd);
        return Z8_GF_ERR_ALLOC;
    }

    for (;;) {
        uint32_t got = 0u, off = 0u;
        if (ops->vfs_read(ops->ctx, fd, rbuf, EMB_GY_READ_RECS * Z8_GY_REC_BYTES, &got) != 0) {
            if (ops->free_general) {
                ops->free_general(ops->ctx, pre_imu);
                ops->free_general(ops->ctx, rbuf);
            }
            ops->vfs_close(ops->ctx, fd);
            return Z8_GF_ERR_GY_READ;
        }
        if (got < Z8_GY_REC_BYTES) break;

        while (off + Z8_GY_REC_BYTES <= got) {
            uint32_t rtype = rd_le32(rbuf + off);
            if (rtype == Z8_GY_TYPE_IMU_SAMPLE) {
                out->imu_total++;
                if (pre_imu_n < EMB_PRE_BIAS_CAP) {
                    emb_memcpy(&pre_imu[pre_imu_n++], rbuf + off, Z8_GY_REC_BYTES);
                }
            } else if (rtype == Z8_GY_TYPE_FRAME_META) {
                Z8GyMetaRecord m;
                emb_memcpy(&m, rbuf + off, Z8_GY_REC_BYTES);
                if (m.frame_ts_us != 0u && m.frame_ts_us != prev_meta_ts) {
                    uint32_t cur_e = exp_from_raw(m.exp_base, m.exp_tv);
                    ord++;
                    out->meta_total++;
                    prev_meta_ts = m.frame_ts_us;

                    /* Rule 1 (preferred): first unique meta with mseq >= open_mseq + 3 within [-T, +1s] */
                    if (best_mseq_ord == 0u && open_mseq > 0u && m.mseq >= target_mseq) {
                        uint64_t lo = (open_us > (uint64_t)t_us) ? (open_us - (uint64_t)t_us) : 0u;
                        uint64_t hi = open_us + 1000000u;
                        if (m.frame_ts_us >= lo && m.frame_ts_us <= hi) {
                            best_mseq_ord = ord;
                            best_mseq_ts  = m.frame_ts_us;
                            best_mseq_eh0 = prev_e0;
                            best_mseq_eh1 = prev_e1;
                        }
                    }

                    /* Rule 2 (fallback): nearest meta within T/2 of open_us + 60 ms */
                    if (open_us > 0u) {
                        uint64_t dist = (m.frame_ts_us >= target_ts)
                                            ? (m.frame_ts_us - target_ts)
                                            : (target_ts - m.frame_ts_us);
                        if (dist <= (uint64_t)(t_us >> 1) && dist < best_time_dist) {
                            best_time_dist = dist;
                            best_time_ord  = ord;
                            best_time_ts   = m.frame_ts_us;
                            best_time_eh0  = prev_e0;
                            best_time_eh1  = prev_e1;
                        }
                    }

                    prev_e0 = prev_e1;
                    prev_e1 = cur_e;
                }
            } else if (rtype == Z8_GY_TYPE_IBIS_HALL) {
                Z8GyIbisRecord b;
                emb_memcpy(&b, rbuf + off, Z8_GY_REC_BYTES);
                out->ibis_total++;
                if (b.bvr_active) out->ibis_active_cnt++;
                if (b.lvr_active) out->lvr_active_cnt++;
            }
            off += Z8_GY_REC_BYTES;
        }
    }

    estimate_gyro_bias(pre_imu, pre_imu_n, out->bias_raw);

    if (ops->free_general) {
        ops->free_general(ops->ctx, pre_imu);
        ops->free_general(ops->ctx, rbuf);
    }
    ops->vfs_close(ops->ctx, fd);

    if (out->imu_total < 16u || out->meta_total == 0u) return Z8_GF_ERR_GY_SHORT;

    if (best_mseq_ord != 0u) {
        out->anchor_ord     = best_mseq_ord;
        out->raw_best_ts    = best_mseq_ts;
        out->exp_h0_us      = best_mseq_eh0;
        out->exp_h1_us      = best_mseq_eh1;
        out->anchor_by_mseq = 1u;
    } else if (best_time_ord != 0u) {
        out->anchor_ord     = best_time_ord;
        out->raw_best_ts    = best_time_ts;
        out->exp_h0_us      = best_time_eh0;
        out->exp_h1_us      = best_time_eh1;
        out->anchor_by_mseq = 0u;
    } else {
        return Z8_GF_ERR_GY_NO_ANCHOR;
    }

    return Z8_GF_OK;
}

/* ============================================================================
 * Pass 2 Streaming Feeder (feeds IMU window, Meta queue, and IBIS window)
 * ============================================================================ */
typedef struct {
    const Z8GfPlatformOps *ops;
    int32_t        fd;
    uint8_t       *rbuf;
    uint32_t       rbuf_len;
    uint32_t       rbuf_off;
    int            eof;

    uint32_t       anchor_ord;
    uint64_t       imu_min_ts;
    uint64_t       prev_meta_ts;
    uint32_t       meta_ord;

    /* IMU sliding ring */
    Z8GyImuRecord *imu_q;
    uint32_t       imu_head;
    uint32_t       imu_count;

    /* Meta FIFO ring */
    Z8GyMetaRecord *meta_q;
    uint32_t       meta_head;
    uint32_t       meta_count;

    /* Phase 2 IBIS Hall sliding window */
    Z8GfIbisWindow *ibis_win;
} GyFeeder;

static int feeder_pump(GyFeeder *f, uint64_t need_imu_until_ts, uint32_t need_metas)
{
    uint64_t need_ibis_until_ts = need_imu_until_ts + 20000u;

    while (!f->eof) {
        uint64_t last_imu_ts = 0u;
        uint64_t last_ibis_ts = 0u;
        int have_imu, have_meta, have_ibis;

        if (f->imu_count > 0u) {
            last_imu_ts = f->imu_q[(f->imu_head + f->imu_count - 1u) & (EMB_IMU_WIN_CAP - 1u)].ts_us;
        }
        if (f->ibis_win && f->ibis_win->count > 0u) {
            uint32_t last_idx = (f->ibis_win->head + f->ibis_win->count - 1u) & (Z8_GF_IBIS_WIN_CAP - 1u);
            last_ibis_ts = f->ibis_win->pts[last_idx].ts_us;
        }

        have_imu  = (last_imu_ts >= need_imu_until_ts) || (f->imu_count >= EMB_IMU_WIN_CAP - 1u);
        have_meta = (!f->meta_q) || (f->meta_count >= need_metas) || (f->meta_count >= EMB_META_Q_CAP - 1u);
        have_ibis = (!f->ibis_win) || (last_ibis_ts >= need_ibis_until_ts) ||
                    (f->ibis_win->count >= Z8_GF_IBIS_WIN_CAP - 1u);

        if (have_meta && (f->imu_count >= EMB_IMU_WIN_CAP - 1u ||
                          (have_imu && (!f->ibis_win || f->ibis_win->count == 0u || have_ibis)))) {
            break;
        }

        if (f->rbuf_off + Z8_GY_REC_BYTES > f->rbuf_len) {
            uint32_t got = 0u;
            if (f->ops->vfs_read(f->ops->ctx, f->fd, f->rbuf,
                                 EMB_GY_READ_RECS * Z8_GY_REC_BYTES, &got) != 0) {
                return Z8_GF_ERR_GY_READ;
            }
            if (got < Z8_GY_REC_BYTES) {
                f->eof = 1;
                break;
            }
            f->rbuf_len = got;
            f->rbuf_off = 0u;
        }

        {
            const uint8_t *rp = f->rbuf + f->rbuf_off;
            uint32_t rtype = rd_le32(rp);
            f->rbuf_off += Z8_GY_REC_BYTES;

            if (rtype == Z8_GY_TYPE_IMU_SAMPLE) {
                Z8GyImuRecord r;
                emb_memcpy(&r, rp, Z8_GY_REC_BYTES);
                if (r.ts_us >= f->imu_min_ts && f->imu_count < EMB_IMU_WIN_CAP) {
                    uint32_t slot = (f->imu_head + f->imu_count) & (EMB_IMU_WIN_CAP - 1u);
                    f->imu_q[slot] = r;
                    f->imu_count++;
                }
            } else if (rtype == Z8_GY_TYPE_FRAME_META) {
                Z8GyMetaRecord m;
                emb_memcpy(&m, rp, Z8_GY_REC_BYTES);
                if (m.frame_ts_us != 0u && m.frame_ts_us != f->prev_meta_ts) {
                    f->prev_meta_ts = m.frame_ts_us;
                    f->meta_ord++;
                    if (f->meta_q && f->meta_ord >= f->anchor_ord && f->meta_count < EMB_META_Q_CAP) {
                        uint32_t slot = (f->meta_head + f->meta_count) & (EMB_META_Q_CAP - 1u);
                        f->meta_q[slot] = m;
                        f->meta_count++;
                    }
                }
            } else if (rtype == Z8_GY_TYPE_IBIS_HALL && f->ibis_win) {
                Z8GyIbisRecord b;
                emb_memcpy(&b, rp, Z8_GY_REC_BYTES);
                z8_gf_ibis_win_push(f->ibis_win, &b);
            }
        }
    }
    return Z8_GF_OK;
}

/* ============================================================================
 * Phase 1 + Phase 2 Sample Conversion: ICM Body Gyro - IBIS Velocity -> f32
 * ============================================================================ */
static void compute_sample_imu_f32(const Z8GyImuRecord *rec,
                                   const int32_t bias_raw[3],
                                   const Z8GfIbisWindow *ibis_win,
                                   uint32_t focal_mm_x1000,
                                   int use_ibis,
                                   int allow_lvr,
                                   const Z8GyroIbisCalib *ibis_calib,
                                   uint32_t gyro_f32[3],
                                   uint32_t acc_f32[3],
                                   int *ibis_applied_out,
                                   int *lvr_gated_out)
{
    /* Verified Nikon Z8 ICM-42605 axis polarity: NEG_X=1, NEG_Y=0, NEG_Z=1 */
    static const int8_t k_axis_sign[3] = { -1, 1, -1 };
    int32_t ibis_q16[3] = { 0, 0, 0 };
    int ibis_rc = 0;
    uint32_t j;

    if (use_ibis && ibis_win) {
        ibis_rc = z8_gf_ibis_eval_rate_q16(ibis_win, rec->ts_us, focal_mm_x1000,
                                           ibis_calib, allow_lvr, ibis_q16);
        if (ibis_rc == 1 && ibis_applied_out) *ibis_applied_out = 1;
        if (ibis_rc == -1 && lvr_gated_out)   *lvr_gated_out = 1;
    }

    for (j = 0u; j < 3u; ++j) {
        int64_t diff = (int64_t)rec->gyro_raw[j] - (int64_t)bias_raw[j];
        int64_t body_q32 = diff * (int64_t)Z8_GF_Q_GYRO_Q32 * (int64_t)k_axis_sign[j];
        int64_t net_q32 = body_q32;

        if (ibis_rc == 1) {
            /* Subtract IBIS angular rate (Q16 -> Q32 via * 65536, avoiding signed shift UB) */
            net_q32 = body_q32 - ((int64_t)ibis_q16[j] * 65536LL);
        }

        if (net_q32 < 0) {
            gyro_f32[j] = z8_gf_q32_to_f32_bits((uint64_t)(-net_q32), 1);
        } else {
            gyro_f32[j] = z8_gf_q32_to_f32_bits((uint64_t)net_q32, 0);
        }

        /* Accelerometer (m/s^2) with matching XYZ sign convention */
        int64_t acc_q32 = (int64_t)rec->accel_raw[j] * (int64_t)Z8_GF_Q_ACC_Q32 * (int64_t)k_axis_sign[j];
        if (acc_q32 < 0) {
            acc_f32[j] = z8_gf_q32_to_f32_bits((uint64_t)(-acc_q32), 1);
        } else {
            acc_f32[j] = z8_gf_q32_to_f32_bits((uint64_t)acc_q32, 0);
        }
    }
}

/* ============================================================================
 * Public Synchronous MOV Embedder (Phase 1 + Phase 2)
 * ============================================================================ */
int z8_gf_embed_mov_sync(const Z8GfPlatformOps *ops,
                         const char *clip_base,
                         const char *clip_ext,
                         uint64_t open_us,
                         uint32_t open_mseq,
                         uint32_t config_flags,
                         const Z8GyroIbisCalib *ibis_calib,
                         Z8GfEmbedResult *res_out)
{
    Z8GfEmbedResult res;
    Z8GfMovInfo mov;
    GyScanInfo scan;
    char mov_path[128], gy_path[128];
    int32_t mov_fd = -1;
    int rc;

    GyFeeder feeder;
    TailWriter tw;
    uint8_t *tw_buf = (uint8_t *)0;
    uint8_t *gy_rbuf = (uint8_t *)0;
    Z8GyImuRecord *imu_q = (Z8GyImuRecord *)0;
    Z8GyMetaRecord *meta_q = (Z8GyMetaRecord *)0;
    Z8GfIbisWindow *ibis_win = (Z8GfIbisWindow *)0;

    emb_memset(&res, 0u, (uint32_t)sizeof(res));
    if (!ops || !clip_base || !clip_ext) {
        res.err = Z8_GF_ERR_BAD_ARG;
        if (res_out) emb_memcpy(res_out, &res, sizeof(res));
        return res.err;
    }

    if (!emb_join_ext(clip_base, clip_ext, mov_path, (uint32_t)sizeof(mov_path)) ||
        !emb_join_ext(clip_base, ".~GY",   gy_path,  (uint32_t)sizeof(gy_path))) {
        res.err = Z8_GF_ERR_BAD_ARG;
        if (res_out) emb_memcpy(res_out, &res, sizeof(res));
        return res.err;
    }

    /* 1. Parse MOV front moov + NCTG */
    rc = z8_gf_parse_mov_info(ops, mov_path, &mov);
    if (rc != Z8_GF_OK) {
        res.err = rc;
        write_diag_z8a(ops, clip_base, &res, open_us, open_mseq);
        if (res_out) emb_memcpy(res_out, &res, sizeof(res));
        return rc;
    }
    res.nframes       = mov.nframes;
    res.t_us          = mov.t_us;
    res.orig_mov_size = mov.orig_end;
    res.final_mov_size = mov.orig_end;

    /* Anti-duplicate guard */
    if (mov.already_embedded) {
        res.err = Z8_GF_OK;
        res.skipped_duplicate = 1u;
        if (res_out) emb_memcpy(res_out, &res, sizeof(res));
        return Z8_GF_OK;
    }

    /* 2. Pass 1: Scan ~GY for frame-0 anchor, quiet gyro bias, and IBIS presence */
    rc = scan_gy_pass1(ops, gy_path, open_us, open_mseq, mov.t_us, &scan);
    if (rc != Z8_GF_OK) {
        res.err = rc;
        write_diag_z8a(ops, clip_base, &res, open_us, open_mseq);
        if (res_out) emb_memcpy(res_out, &res, sizeof(res));
        return rc;
    }
    res.anchor_by_mseq = scan.anchor_by_mseq;
    res.bias_raw[0]    = scan.bias_raw[0];
    res.bias_raw[1]    = scan.bias_raw[1];
    res.bias_raw[2]    = scan.bias_raw[2];
    res.ibis_active    = (scan.ibis_active_cnt > 0u) ? 1u : 0u;

    /* 3. Allocate General-pool working buffers (zero Heap pool usage!) */
    tw_buf   = (uint8_t *)ops->alloc_general(ops->ctx, EMB_IO_BUF_CAP);
    gy_rbuf  = (uint8_t *)ops->alloc_general(ops->ctx, EMB_GY_READ_RECS * Z8_GY_REC_BYTES);
    imu_q    = (Z8GyImuRecord *)ops->alloc_general(ops->ctx, EMB_IMU_WIN_CAP * (uint32_t)sizeof(Z8GyImuRecord));
    meta_q   = (Z8GyMetaRecord *)ops->alloc_general(ops->ctx, EMB_META_Q_CAP * (uint32_t)sizeof(Z8GyMetaRecord));
    ibis_win = (Z8GfIbisWindow *)ops->alloc_general(ops->ctx, (uint32_t)sizeof(Z8GfIbisWindow));

    if (!tw_buf || !gy_rbuf || !imu_q || !meta_q || !ibis_win) {
        rc = Z8_GF_ERR_ALLOC;
        goto cleanup;
    }

    emb_memset(&feeder, 0u, (uint32_t)sizeof(feeder));
    feeder.ops        = ops;
    feeder.fd         = ops->vfs_open(ops->ctx, gy_path, Z8_GF_VFS_O_RDONLY);
    feeder.rbuf       = gy_rbuf;
    feeder.anchor_ord = scan.anchor_ord;
    feeder.imu_min_ts = (scan.raw_best_ts > 600000u) ? (scan.raw_best_ts - 600000u) : 0u;
    feeder.imu_q      = imu_q;
    feeder.meta_q     = meta_q;
    feeder.ibis_win   = ibis_win;
    z8_gf_ibis_win_init(ibis_win);

    if (feeder.fd < 0) {
        rc = Z8_GF_ERR_GY_OPEN;
        goto cleanup;
    }

    /* 4. Open MOV for tail append at orig_end */
    mov_fd = ops->vfs_open(ops->ctx, mov_path, Z8_GF_VFS_O_RDWR);
    if (mov_fd < 0) {
        rc = Z8_GF_ERR_MOV_OPEN;
        goto cleanup;
    }
    {
        uint64_t seek_pos = 0u;
        if (ops->vfs_seek64(ops->ctx, mov_fd, (int64_t)mov.orig_end, Z8_GF_SEEK_SET, &seek_pos) != 0) {
            rc = Z8_GF_ERR_MOV_SEEK;
            goto cleanup;
        }
    }

    tw.ops           = ops;
    tw.fd            = mov_fd;
    tw.buf           = tw_buf;
    tw.used          = 0u;
    tw.bytes_written = 0u;
    tw.err           = Z8_GF_OK;

    /* 5. Write 64-bit mdat header (16 B + nframes * 512 B) */
    {
        uint8_t mdat16[16];
        uint64_t mdat_sz = 16ULL + (uint64_t)mov.nframes * (uint64_t)Z8_GF_PROTO_SAMPLE_BYTES;
        wr_be32(mdat16 + 0u, 1u);
        emb_memcpy(mdat16 + 4u, "mdat", 4u);
        wr_be64(mdat16 + 8u, mdat_sz);
        rc = tw_write(&tw, mdat16, 16u);
        if (rc != Z8_GF_OK) goto cleanup;
    }

    /* 6. Per-frame GyroflowProtobuf assembly loop */
    {
        uint32_t k;
        uint32_t exp_h0 = scan.exp_h0_us;
        uint32_t exp_h1 = scan.exp_h1_us;
        int exp_nctg_fb = 0;
        int64_t samp_lo_next = 0;
        int have_lo_next = 0;
        int use_ibis  = ((config_flags & Z8_GF_FLAG_IBIS_SYNERGY) != 0u) && (scan.ibis_active_cnt > 0u);
        int allow_lvr = ((config_flags & Z8_GF_FLAG_ALLOW_LVR) != 0u);

        for (k = 0u; k < mov.nframes; ++k) {
            Z8GyMetaRecord m;
            uint32_t cur_e, eu, exp_us_k, r_us;
            int64_t cap_k, start_k, end_k, lo_axis, hi_axis;
            uint64_t hi_abs_ts;
            uint32_t focal_k = mov.focal_mm_x1000;
            uint8_t pkt512[Z8_GF_PROTO_SAMPLE_BYTES];
            uint8_t hdr_pb[192];
            uint32_t hlen = 0u;
            uint8_t fmeta_buf[480];
            uint32_t fmeta_budget;
            uint8_t lens_buf[16];
            PbBuf fmeta = { fmeta_buf, 0u, (uint32_t)sizeof(fmeta_buf), 0 };
            PbBuf outer = { pkt512, 0u, Z8_GF_PROTO_SAMPLE_BYTES, 0 };

            /* Pump at least 1 meta record to get frame k's VrCtx timestamp */
            rc = feeder_pump(&feeder, scan.raw_best_ts + (uint64_t)(k + 1u) * (uint64_t)mov.t_us, 1u);
            if (rc != Z8_GF_OK) goto cleanup;
            if (feeder.meta_count == 0u) {
                rc = Z8_GF_ERR_GY_FRAMES_EOF;
                goto cleanup;
            }
            m = feeder.meta_q[feeder.meta_head];
            feeder.meta_head = (feeder.meta_head + 1u) & (EMB_META_Q_CAP - 1u);
            feeder.meta_count--;

            /* Exposure k-2 lead rule + frame-0 NCTG 1/16 cross-check */
            cur_e = exp_from_raw(m.exp_base, m.exp_tv);
            eu = (exp_h0 != 0u) ? exp_h0 : cur_e;
            exp_h0 = exp_h1;
            exp_h1 = cur_e;

            if (k == 0u && mov.exp_us > 0u) {
                uint32_t diff = (eu > mov.exp_us) ? (eu - mov.exp_us) : (mov.exp_us - eu);
                if (eu == 0u || diff > (mov.exp_us >> 4)) {
                    exp_nctg_fb = 1;
                    res.exp_nctg_fallback = 1u;
                }
            }
            if (exp_nctg_fb && mov.exp_us > 0u) {
                exp_us_k = mov.exp_us;
            } else if (eu >= 1u && eu <= 30000000u) {
                exp_us_k = eu;
            } else {
                exp_us_k = mov.exp_us;
            }

            /* Rolling-shutter readout span R */
            r_us = (m.readout_us >= 2000u && m.readout_us <= 18000u)
                       ? m.readout_us
                       : fallback_readout_us(mov.t_us, mov.vw);
            if (k == 0u) {
                res.readout_us_f0 = r_us;
                hlen = build_gyroflow_header_pb(hdr_pb, (uint32_t)sizeof(hdr_pb), &mov, r_us);
                if (hlen == 0u) {
                    rc = Z8_GF_ERR_PROTO_OVERFLOW;
                    goto cleanup;
                }
            }
            /* Exact fmeta cap guaranteeing >= 4 B spare for field-100 padding:
             * outer = magic(18) + ver(2) + [hdr(hlen+3)] + fmeta_tag_len(3) + pad(>=4) */
            {
                uint32_t fixed_outer = 20u + (k == 0u ? (hlen + 3u) : 0u) + 3u + 4u;
                fmeta_budget = (Z8_GF_PROTO_SAMPLE_BYTES > fixed_outer)
                                   ? (Z8_GF_PROTO_SAMPLE_BYTES - fixed_outer)
                                   : 0u;
                if (fmeta_budget > (uint32_t)sizeof(fmeta_buf)) {
                    fmeta_budget = (uint32_t)sizeof(fmeta_buf);
                }
                fmeta.cap = fmeta_budget;
            }

            /* Exposure center & readout [start_k, end_k] on relative axis */
            cap_k   = (int64_t)m.frame_ts_us - (int64_t)scan.raw_best_ts -
                      (int64_t)mov.t_us + (int64_t)Z8_GF_ANCHOR_C_US +
                      (int64_t)(r_us >> 1) - (int64_t)(exp_us_k >> 1);
            start_k = cap_k + (int64_t)(exp_us_k >> 1) - (int64_t)(r_us >> 1);
            end_k   = start_k + (int64_t)r_us;

            hi_axis = cap_k + (int64_t)(mov.t_us >> 1);
            lo_axis = have_lo_next ? samp_lo_next : (cap_k - (int64_t)(mov.t_us >> 1));
            hi_abs_ts = (hi_axis > 0)
                            ? (scan.raw_best_ts + (uint64_t)hi_axis)
                            : scan.raw_best_ts;

            /* Ensure IMU & IBIS windows cover up to hi_abs_ts (+20 ms for IBIS diff) */
            rc = feeder_pump(&feeder, hi_abs_ts, 0u);
            if (rc != Z8_GF_OK) goto cleanup;

            /* Find nearest live focal length sample in frame window */
            {
                uint32_t si;
                uint64_t best_fdist = UINT64_MAX;
                for (si = 0u; si < feeder.imu_count; ++si) {
                    const Z8GyImuRecord *sr = &feeder.imu_q[(feeder.imu_head + si) & (EMB_IMU_WIN_CAP - 1u)];
                    int64_t ts_ax = (int64_t)sr->ts_us - (int64_t)scan.raw_best_ts;
                    if (ts_ax < lo_axis) continue;
                    if (ts_ax >= hi_axis) break;
                    if (sr->focal_num > 0u && sr->focal_den > 0u) {
                        uint64_t dist = (ts_ax >= cap_k) ? (uint64_t)(ts_ax - cap_k) : (uint64_t)(cap_k - ts_ax);
                        if (dist < best_fdist) {
                            uint64_t fx = ((uint64_t)sr->focal_num * 1000ULL * Z8_GF_FOCAL_CAL_NUM) /
                                          ((uint64_t)sr->focal_den * Z8_GF_FOCAL_CAL_DEN);
                            if (fx >= 5000u && fx <= 2000000u) {
                                best_fdist = dist;
                                focal_k = (uint32_t)fx;
                            }
                        }
                    }
                }
            }

            /* Encode FrameMetadata header fields */
            pb_f64(&fmeta, 1u, z8_gf_i64_to_f64_bits(start_k));
            pb_f64(&fmeta, 2u, z8_gf_i64_to_f64_bits(end_k));
            pb_u64(&fmeta, 3u, (uint64_t)(k + 1u));
            if (exp_us_k > 0u) {
                pb_f64(&fmeta, 5u, z8_gf_u64_to_f64_bits((uint64_t)exp_us_k));
            }
            {
                PbBuf lpb = { lens_buf, 0u, (uint32_t)sizeof(lens_buf), 0 };
                pb_f32(&lpb, 2u, z8_gf_ratio_to_f32_bits((uint64_t)focal_k, 1000u, 0));
                pb_bytes(&fmeta, 16u, lpb.buf, lpb.pos);
            }

            /* Consume IMU samples in [lo_axis, hi_axis) into field 17 repeated IMUData */
            {
                int64_t last_consumed_ax = lo_axis;
                int consumed_any = 0;
                int found_next = 0;

                while (feeder.imu_count > 0u) {
                    const Z8GyImuRecord *sr = &feeder.imu_q[feeder.imu_head];
                    int64_t ts_ax = (int64_t)sr->ts_us - (int64_t)scan.raw_best_ts;
                    if (ts_ax < lo_axis) {
                        feeder.imu_head = (feeder.imu_head + 1u) & (EMB_IMU_WIN_CAP - 1u);
                        feeder.imu_count--;
                        continue;
                    }
                    if (ts_ax >= hi_axis) {
                        samp_lo_next = ts_ax;
                        have_lo_next = 1;
                        found_next = 1;
                        break;
                    }

                    uint32_t gf32[3], af32[3];
                    int ib_app = 0, lvr_g = 0;
                    compute_sample_imu_f32(sr, scan.bias_raw, ibis_win, focal_k,
                                           use_ibis, allow_lvr, ibis_calib,
                                           gf32, af32, &ib_app, &lvr_g);
                    if (ib_app) res.ibis_applied_samples++;
                    if (lvr_g)  res.lvr_gated = 1u;

                    uint8_t imu_pb[48];
                    PbBuf ipb = { imu_pb, 0u, (uint32_t)sizeof(imu_pb), 0 };
                    pb_f64(&ipb, 1u, z8_gf_i64_to_f64_bits(ts_ax));
                    pb_f32(&ipb, 2u, gf32[0]);
                    pb_f32(&ipb, 3u, gf32[1]);
                    pb_f32(&ipb, 4u, gf32[2]);
                    pb_f32(&ipb, 5u, af32[0]);
                    pb_f32(&ipb, 6u, af32[1]);
                    pb_f32(&ipb, 7u, af32[2]);

                    /* Guard against rare burst exceeding per-frame 512 B sample budget */
                    if (fmeta.pos + ipb.pos + 4u <= fmeta.cap) {
                        pb_bytes(&fmeta, 17u, ipb.buf, ipb.pos);
                    }
                    res.imu_used++;
                    last_consumed_ax = ts_ax;
                    consumed_any = 1;
                    feeder.imu_head = (feeder.imu_head + 1u) & (EMB_IMU_WIN_CAP - 1u);
                    feeder.imu_count--;
                }

                if (!found_next && consumed_any) {
                    samp_lo_next = last_consumed_ax + 1;
                    have_lo_next = 1;
                }
            }

            /* Prune old IBIS Hall samples > 50 ms behind current frame */
            if (scan.raw_best_ts + (uint64_t)(lo_axis > 0 ? lo_axis : 0) > 50000u) {
                uint64_t cut = scan.raw_best_ts + (uint64_t)(lo_axis > 0 ? lo_axis : 0) - 50000u;
                z8_gf_ibis_win_prune_before(ibis_win, cut);
            }

            /* Assemble outer 512 B GyroflowProtobuf message */
            pb_str(&outer, 1u, "GyroflowProtobuf");
            pb_u64(&outer, 2u, 1u);
            if (k == 0u) {
                pb_bytes(&outer, 3u, hdr_pb, hlen);
            }
            pb_bytes(&outer, 4u, fmeta.buf, fmeta.pos);

            if (outer.overflow || outer.pos > Z8_GF_PROTO_SAMPLE_BYTES) {
                rc = Z8_GF_ERR_PROTO_OVERFLOW;
                goto cleanup;
            }

            /* Pad strictly to 512 B using field 100 (wire type 2) zero bytes */
            {
                uint32_t rem = Z8_GF_PROTO_SAMPLE_BYTES - outer.pos;
                if (rem > 0u) {
                    /* Field 100 tag = (100 << 3) | 2 = 802 -> 2-byte varint: 0xA2 0x06 */
                    if (rem < 3u) {
                        rc = Z8_GF_ERR_PROTO_OVERFLOW;
                        goto cleanup;
                    }
                    if (rem == 131u) {
                        /* Split 131 B into (2+1+124 = 127 B) + (2+1+1 = 4 B) since 127 is 1-B varint */
                        pb_tag(&outer, 100u, 2u);
                        pb_varint(&outer, 124u);
                        emb_memset(outer.buf + outer.pos, 0u, 124u);
                        outer.pos += 124u;
                        pb_tag(&outer, 100u, 2u);
                        pb_varint(&outer, 1u);
                        outer.buf[outer.pos++] = 0u;
                    } else {
                        uint32_t pad_len = (rem >= 132u) ? (rem - 4u) : (rem - 3u);
                        pb_tag(&outer, 100u, 2u);
                        pb_varint(&outer, pad_len);
                        emb_memset(outer.buf + outer.pos, 0u, pad_len);
                        outer.pos += pad_len;
                    }
                    if (outer.pos != Z8_GF_PROTO_SAMPLE_BYTES) {
                        rc = Z8_GF_ERR_PROTO_OVERFLOW;
                        goto cleanup;
                    }
                }
            }

            rc = tw_write(&tw, pkt512, Z8_GF_PROTO_SAMPLE_BYTES);
            if (rc != Z8_GF_OK) goto cleanup;
        }
    }

    /* 7. Build & append 2nd `moov` box */
    {
        uint8_t moov2[544];
        uint32_t m2_len = build_second_moov(moov2, (uint32_t)sizeof(moov2), &mov, mov.orig_end + 16ULL);
        if (m2_len == 0u) {
            rc = Z8_GF_ERR_MOV_WRITE;
            goto cleanup;
        }
        rc = tw_write(&tw, moov2, m2_len);
        if (rc != Z8_GF_OK) goto cleanup;
        rc = tw_flush(&tw);
        if (rc != Z8_GF_OK) goto cleanup;
    }

    res.final_mov_size = mov.orig_end + tw.bytes_written;
    res.err = Z8_GF_OK;
    rc = Z8_GF_OK;

cleanup:
    if (rc != Z8_GF_OK) {
        res.err = rc;
        if (mov_fd >= 0 && tw.bytes_written > 0u) {
            (void)tw_flush(&tw);
            rollback_mov_tail(ops, mov_fd, mov.orig_end, tw.bytes_written);
            res.final_mov_size = mov.orig_end + tw.bytes_written;
        }
        write_diag_z8a(ops, clip_base, &res, open_us, open_mseq);
    }

    if (mov_fd >= 0) ops->vfs_close(ops->ctx, mov_fd);
    if (feeder.fd >= 0) ops->vfs_close(ops->ctx, feeder.fd);
    if (ops->free_general) {
        if (ibis_win) ops->free_general(ops->ctx, ibis_win);
        if (meta_q)   ops->free_general(ops->ctx, meta_q);
        if (imu_q)    ops->free_general(ops->ctx, imu_q);
        if (gy_rbuf)  ops->free_general(ops->ctx, gy_rbuf);
        if (tw_buf)   ops->free_general(ops->ctx, tw_buf);
    }

    /* Optional ~GY cleanup on clean MOV embed */
    if (rc == Z8_GF_OK &&
        (config_flags & Z8_GF_FLAG_DELETE_GY_ON_OK) != 0u &&
        (config_flags & Z8_GF_FLAG_KEEP_RAW_GY) == 0u &&
        ops->vfs_remove) {
        (void)ops->vfs_remove(ops->ctx, gy_path);
    }

    if (res_out) emb_memcpy(res_out, &res, sizeof(res));
    return rc;
}

/* ============================================================================
 * Pure-Integer Decimal Formatter for N-RAW (.NEV) Sidecar `.gcsv` Export
 * ============================================================================ */
static uint32_t fmt_i64(char *dst, int64_t v)
{
    char rev[24];
    uint32_t n = 0u, out = 0u;
    uint64_t u;
    if (v < 0) {
        dst[out++] = '-';
        u = (uint64_t)(-(v + 1)) + 1u;
    } else {
        u = (uint64_t)v;
    }
    do {
        rev[n++] = (char)('0' + (u % 10u));
        u /= 10u;
    } while (u != 0u);
    while (n > 0u) dst[out++] = rev[--n];
    return out;
}

/* Convert deg/s Q32 -> milli-deg/s integer (scale = 0.001 deg/s = 1.74532925e-5 rad/s) */
static int64_t q32_to_milli(int64_t q32)
{
    int neg = (q32 < 0);
    uint64_t mag = neg ? (uint64_t)(-q32) : (uint64_t)q32;
    /* (mag * 1000 + 2^31) >> 32 without overflow */
    uint64_t hi = (mag >> 32) * 1000u;
    uint64_t lo = ((mag & 0xFFFFFFFFu) * 1000u + UINT64_C(0x80000000)) >> 32;
    int64_t res = (int64_t)(hi + lo);
    return neg ? -res : res;
}

int z8_gf_export_gcsv_sync(const Z8GfPlatformOps *ops,
                           const char *clip_base,
                           uint64_t open_us,
                           uint32_t open_mseq,
                           uint32_t focal_mm_x1000,
                           uint32_t config_flags,
                           const Z8GyroIbisCalib *ibis_calib,
                           Z8GfEmbedResult *res_out)
{
    Z8GfEmbedResult res;
    GyScanInfo scan;
    char gy_path[128], csv_path[128];
    int32_t csv_fd = -1;
    uint8_t *tw_buf = (uint8_t *)0;
    uint8_t *gy_rbuf = (uint8_t *)0;
    Z8GyImuRecord *imu_q = (Z8GyImuRecord *)0;
    Z8GfIbisWindow *ibis_win = (Z8GfIbisWindow *)0;
    GyFeeder feeder;
    TailWriter tw;
    int rc;

    emb_memset(&res, 0u, (uint32_t)sizeof(res));
    if (!ops || !clip_base) {
        res.err = Z8_GF_ERR_BAD_ARG;
        if (res_out) emb_memcpy(res_out, &res, sizeof(res));
        return res.err;
    }
    if (focal_mm_x1000 < 5000u) focal_mm_x1000 = Z8_GF_DEFAULT_FOCAL_X1000;

    if (!emb_join_ext(clip_base, ".~GY",  gy_path,  (uint32_t)sizeof(gy_path)) ||
        !emb_join_ext(clip_base, ".gcsv", csv_path, (uint32_t)sizeof(csv_path))) {
        res.err = Z8_GF_ERR_BAD_ARG;
        if (res_out) emb_memcpy(res_out, &res, sizeof(res));
        return res.err;
    }

    rc = scan_gy_pass1(ops, gy_path, open_us, open_mseq, 16667u, &scan);
    if (rc != Z8_GF_OK) {
        res.err = rc;
        if (res_out) emb_memcpy(res_out, &res, sizeof(res));
        return rc;
    }
    res.bias_raw[0] = scan.bias_raw[0];
    res.bias_raw[1] = scan.bias_raw[1];
    res.bias_raw[2] = scan.bias_raw[2];
    res.ibis_active = (scan.ibis_active_cnt > 0u) ? 1u : 0u;

    tw_buf   = (uint8_t *)ops->alloc_general(ops->ctx, EMB_IO_BUF_CAP);
    gy_rbuf  = (uint8_t *)ops->alloc_general(ops->ctx, EMB_GY_READ_RECS * Z8_GY_REC_BYTES);
    imu_q    = (Z8GyImuRecord *)ops->alloc_general(ops->ctx, EMB_IMU_WIN_CAP * (uint32_t)sizeof(Z8GyImuRecord));
    ibis_win = (Z8GfIbisWindow *)ops->alloc_general(ops->ctx, (uint32_t)sizeof(Z8GfIbisWindow));
    if (!tw_buf || !gy_rbuf || !imu_q || !ibis_win) {
        rc = Z8_GF_ERR_ALLOC;
        goto done;
    }

    emb_memset(&feeder, 0u, (uint32_t)sizeof(feeder));
    feeder.ops        = ops;
    feeder.fd         = ops->vfs_open(ops->ctx, gy_path, Z8_GF_VFS_O_RDONLY);
    feeder.rbuf       = gy_rbuf;
    feeder.anchor_ord = scan.anchor_ord;
    feeder.imu_min_ts = (scan.raw_best_ts > 600000u) ? (scan.raw_best_ts - 600000u) : 0u;
    feeder.imu_q      = imu_q;
    feeder.ibis_win   = ibis_win;
    z8_gf_ibis_win_init(ibis_win);
    if (feeder.fd < 0) {
        rc = Z8_GF_ERR_GY_OPEN;
        goto done;
    }

    csv_fd = ops->vfs_open(ops->ctx, csv_path, Z8_GF_VFS_O_CREAT_WR);
    if (csv_fd < 0) {
        rc = Z8_GF_ERR_GCSV_WRITE;
        goto done;
    }

    tw.ops           = ops;
    tw.fd            = csv_fd;
    tw.buf           = tw_buf;
    tw.used          = 0u;
    tw.bytes_written = 0u;
    tw.err           = Z8_GF_OK;

    /* Gyroflow GCSV v1.3 header:
     *   t in us -> tscale = 0.000001
     *   gx,gy,gz in milli-deg/s -> gscale = 0.0000174532925 rad/s per unit
     *   ax,ay,az in milli-(m/s^2) -> ascale = 0.000101971621 g per unit */
    {
        static const char k_hdr[] =
            "GYROFLOW IMU LOG\n"
            "version,1.3\n"
            "id,NIKON_Z8_EL1\n"
            "orientation,XYZ\n"
            "tscale,0.000001\n"
            "gscale,0.0000174532925\n"
            "ascale,0.000101971621\n"
            "t,gx,gy,gz,ax,ay,az\n";
        rc = tw_write(&tw, k_hdr, (uint32_t)(sizeof(k_hdr) - 1u));
        if (rc != Z8_GF_OK) goto done;
    }

    {
        static const int8_t k_axis_sign[3] = { -1, 1, -1 };
        int use_ibis  = ((config_flags & Z8_GF_FLAG_IBIS_SYNERGY) != 0u) && (scan.ibis_active_cnt > 0u);
        int allow_lvr = ((config_flags & Z8_GF_FLAG_ALLOW_LVR) != 0u);

        for (;;) {
            rc = feeder_pump(&feeder, UINT64_MAX - 30000u, 0u);
            if (rc != Z8_GF_OK) goto done;
            if (feeder.imu_count == 0u) break;

            while (feeder.imu_count > 0u) {
                const Z8GyImuRecord *sr = &feeder.imu_q[feeder.imu_head];
                int64_t ts_ax = (int64_t)sr->ts_us - (int64_t)scan.raw_best_ts;
                int32_t ibis_q16[3] = { 0, 0, 0 };
                int ibis_rc = 0;
                uint32_t f_cur = focal_mm_x1000;
                char line[128];
                uint32_t lp = 0u, j;

                if (sr->focal_num > 0u && sr->focal_den > 0u) {
                    uint64_t fx = ((uint64_t)sr->focal_num * 1000ULL * Z8_GF_FOCAL_CAL_NUM) /
                                  ((uint64_t)sr->focal_den * Z8_GF_FOCAL_CAL_DEN);
                    if (fx >= 5000u && fx <= 2000000u) f_cur = (uint32_t)fx;
                }
                if (use_ibis) {
                    ibis_rc = z8_gf_ibis_eval_rate_q16(ibis_win, sr->ts_us, f_cur,
                                                       ibis_calib, allow_lvr, ibis_q16);
                    if (ibis_rc == 1) res.ibis_applied_samples++;
                    if (ibis_rc == -1) res.lvr_gated = 1u;
                    if (sr->ts_us > 50000u) {
                        z8_gf_ibis_win_prune_before(ibis_win, sr->ts_us - 50000u);
                    }
                }

                lp += fmt_i64(line + lp, ts_ax);
                for (j = 0u; j < 3u; ++j) {
                    int64_t gq32 = ((int64_t)sr->gyro_raw[j] - (int64_t)scan.bias_raw[j]) *
                                   (int64_t)Z8_GF_Q_GYRO_Q32 * (int64_t)k_axis_sign[j];
                    if (ibis_rc == 1) gq32 -= ((int64_t)ibis_q16[j] * 65536LL);
                    line[lp++] = ',';
                    lp += fmt_i64(line + lp, q32_to_milli(gq32));
                }
                for (j = 0u; j < 3u; ++j) {
                    int64_t aq32 = (int64_t)sr->accel_raw[j] *
                                   (int64_t)Z8_GF_Q_ACC_Q32 * (int64_t)k_axis_sign[j];
                    line[lp++] = ',';
                    lp += fmt_i64(line + lp, q32_to_milli(aq32));
                }
                line[lp++] = '\n';

                rc = tw_write(&tw, line, lp);
                if (rc != Z8_GF_OK) goto done;

                res.imu_used++;
                feeder.imu_head = (feeder.imu_head + 1u) & (EMB_IMU_WIN_CAP - 1u);
                feeder.imu_count--;
            }
            if (feeder.eof) break;
        }
    }

    rc = tw_flush(&tw);
    if (rc == Z8_GF_OK) {
        res.final_mov_size = tw.bytes_written;
        res.err = Z8_GF_OK;
    }

done:
    if (csv_fd >= 0) ops->vfs_close(ops->ctx, csv_fd);
    if (feeder.fd >= 0) ops->vfs_close(ops->ctx, feeder.fd);
    if (ops->free_general) {
        if (ibis_win) ops->free_general(ops->ctx, ibis_win);
        if (imu_q)    ops->free_general(ops->ctx, imu_q);
        if (gy_rbuf)  ops->free_general(ops->ctx, gy_rbuf);
        if (tw_buf)   ops->free_general(ops->ctx, tw_buf);
    }
    res.err = rc;
    if (res_out) emb_memcpy(res_out, &res, sizeof(res));
    return rc;
}

int z8_gf_process_pending_clip(Z8GfStreamCtx *ctx, Z8GfEmbedResult *res_out)
{
    Z8GfEmbedResult local_res;
    int rc;
    uint32_t flags;

    if (!ctx || ctx->magic != Z8_GF_STATE_MAGIC || !ctx->ops) return Z8_GF_ERR_BAD_ARG;
    if (!__atomic_load_n(&ctx->pending.ready, __ATOMIC_ACQUIRE)) return Z8_GF_OK;

    __atomic_store_n(&ctx->pending.ready, 0u, __ATOMIC_RELEASE);
    flags = __atomic_load_n(&ctx->config_flags, __ATOMIC_ACQUIRE);
    if ((flags & Z8_GF_FLAG_ENABLE) == 0u) return Z8_GF_ERR_DISABLED;

    __atomic_fetch_or(&ctx->status_flags, Z8_GF_STAT_EMBEDDING, __ATOMIC_RELEASE);

    if (ctx->pending.is_nev && (flags & Z8_GF_FLAG_NEV_SIDECAR_GCSV) != 0u) {
        rc = z8_gf_export_gcsv_sync(ctx->ops,
                                    ctx->pending.clip_base,
                                    ctx->pending.open_us,
                                    ctx->pending.open_mseq,
                                    Z8_GF_DEFAULT_FOCAL_X1000,
                                    flags,
                                    &ctx->ibis_calib,
                                    &local_res);
        if (rc == Z8_GF_OK) {
            ctx->clips_gcsv_ok++;
            __atomic_fetch_or(&ctx->status_flags, Z8_GF_STAT_NEV_GCSV_WRITTEN, __ATOMIC_RELEASE);
        } else {
            ctx->clips_failed++;
        }
    } else {
        /* When Nikon Z8 shoots N-RAW, MSG_PATH points to the companion proxy .MP4
         * while <clip_base>.NEV sits alongside it. Export .gcsv BEFORE optional
         * ~GY deletion when a sibling .NEV exists and NEV_SIDECAR_GCSV is set. */
        uint32_t mov_flags = flags;
        int has_sibling_nev = 0;
        if ((flags & Z8_GF_FLAG_NEV_SIDECAR_GCSV) != 0u) {
            char nev_path[128];
            if (emb_join_ext(ctx->pending.clip_base, ".NEV", nev_path, (uint32_t)sizeof(nev_path))) {
                int32_t nfd = ctx->ops->vfs_open(ctx->ops->ctx, nev_path, Z8_GF_VFS_O_RDONLY);
                if (nfd >= 0) {
                    ctx->ops->vfs_close(ctx->ops->ctx, nfd);
                    has_sibling_nev = 1;
                    mov_flags &= ~Z8_GF_FLAG_DELETE_GY_ON_OK;
                }
            }
        }
        rc = z8_gf_embed_mov_sync(ctx->ops,
                                  ctx->pending.clip_base,
                                  ctx->pending.clip_ext,
                                  ctx->pending.open_us,
                                  ctx->pending.open_mseq,
                                  mov_flags,
                                  &ctx->ibis_calib,
                                  &local_res);
        if (rc == Z8_GF_OK) {
            ctx->clips_embedded_ok++;
            if (local_res.skipped_duplicate) {
                __atomic_fetch_or(&ctx->status_flags, Z8_GF_STAT_DUPLICATE_SKIP, __ATOMIC_RELEASE);
            }
        } else {
            ctx->clips_failed++;
            __atomic_fetch_or(&ctx->status_flags, Z8_GF_STAT_ROLLBACK_FREE, __ATOMIC_RELEASE);
        }
        if (has_sibling_nev) {
            Z8GfEmbedResult gcsv_res;
            if (z8_gf_export_gcsv_sync(ctx->ops,
                                       ctx->pending.clip_base,
                                       ctx->pending.open_us,
                                       ctx->pending.open_mseq,
                                       Z8_GF_DEFAULT_FOCAL_X1000,
                                       flags,
                                       &ctx->ibis_calib,
                                       &gcsv_res) == Z8_GF_OK) {
                ctx->clips_gcsv_ok++;
                __atomic_fetch_or(&ctx->status_flags, Z8_GF_STAT_NEV_GCSV_WRITTEN, __ATOMIC_RELEASE);
            }
            if (rc == Z8_GF_OK &&
                (flags & Z8_GF_FLAG_DELETE_GY_ON_OK) != 0u &&
                (flags & Z8_GF_FLAG_KEEP_RAW_GY) == 0u &&
                ctx->ops->vfs_remove) {
                char gy_path[128];
                if (emb_join_ext(ctx->pending.clip_base, ".~GY", gy_path, (uint32_t)sizeof(gy_path))) {
                    (void)ctx->ops->vfs_remove(ctx->ops->ctx, gy_path);
                }
            }
        }
    }

    if (local_res.ibis_active) {
        __atomic_fetch_or(&ctx->status_flags, Z8_GF_STAT_BVR_ACTIVE_LAST, __ATOMIC_RELEASE);
    } else {
        __atomic_fetch_and(&ctx->status_flags, ~Z8_GF_STAT_BVR_ACTIVE_LAST, __ATOMIC_RELEASE);
    }
    if (local_res.ibis_applied_samples > 0u) {
        __atomic_fetch_or(&ctx->status_flags, Z8_GF_STAT_IBIS_APPLIED, __ATOMIC_RELEASE);
    } else {
        __atomic_fetch_and(&ctx->status_flags, ~Z8_GF_STAT_IBIS_APPLIED, __ATOMIC_RELEASE);
    }
    if (local_res.lvr_gated) {
        __atomic_fetch_or(&ctx->status_flags, Z8_GF_STAT_LVR_ACTIVE_LAST, __ATOMIC_RELEASE);
    } else {
        __atomic_fetch_and(&ctx->status_flags, ~Z8_GF_STAT_LVR_ACTIVE_LAST, __ATOMIC_RELEASE);
    }

    ctx->last_err = rc;
    __atomic_fetch_and(&ctx->status_flags, ~Z8_GF_STAT_EMBEDDING, __ATOMIC_RELEASE);

    if (res_out) emb_memcpy(res_out, &local_res, sizeof(local_res));
    return rc;
}
