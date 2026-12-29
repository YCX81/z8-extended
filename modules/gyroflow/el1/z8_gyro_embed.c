/* SPDX-License-Identifier: GPL-3.0-only
 * Adds the data of a ~GY file to its movie, or writes a .gcsv file for N-RAW, in
 * small steps. See z8_gyro_embed.h.
 *
 * Integer arithmetic only: EL1 code must not touch the FP registers.
 */
#include "z8_gyro_embed.h"
#include "z8_gyro_ibis.h"
#include <stddef.h>

#define EMB_IO_BUF_CAP          24576u /* 24 KiB write staging buffer         */
#define EMB_IO_CHUNK            4096u  /* One write                           */
#define EMB_GY_READ_RECS        128u   /* 128 x 32 B = 4 KiB ~GY read chunk   */
#define EMB_IMU_WIN_CAP         512u   /* Sliding IMU window for frame pack   */
#define EMB_META_Q_CAP          256u   /* Sliding VrCtx meta queue            */
#define EMB_PRE_BIAS_CAP        1024u  /* Pre-roll samples for quiet bias est */
#define EMB_MOOV_BYTES          498u   /* Second moov, always the same size   */
#define EMB_LINE_MAX            128u   /* One line of a .gcsv file            */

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

static uint64_t mdat_bytes(const Z8GfMovInfo *mov)
{
    return 16u + (uint64_t)mov->nframes * Z8_GF_PROTO_SAMPLE_BYTES;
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
    uint64_t free_at = 0u, free_value = 0u;   /* The last box, if it is one of mine */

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
    info_out->file_size = fsize;
    info_out->orig_end  = fsize;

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
        free_at = 0u;
        if (bsz <= 1u && emb_same4(hdr16 + 4u, "free")) {
            free_at    = pos;
            free_value = (got == 16u) ? rd_be64(hdr16 + 8u) : 0u;
        }
        if (bsz == 1u) {
            if (got < 16u) break;
            bsz  = rd_be64(hdr16 + 8u);
            hlen = 16u;
        } else if (bsz == 0u) {
            bsz = fsize - pos;
        }
        if (bsz < (uint64_t)hlen || bsz > fsize - pos) break;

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
    /* What an interrupted or failed job left behind the movie is written again. */
    if (pos == fsize && free_at != 0u &&
        (free_value == mdat_bytes(info_out) || free_value == fsize - free_at || fsize - free_at < 16u)) {
        info_out->orig_end = free_at;
    } else if (pos < fsize && fsize - pos < 8u) {
        info_out->orig_end = pos;
    } else if (pos != fsize) {
        return Z8_GF_ERR_MOV_PARSE;   /* Not closed by the camera */
    }
    if (fsize - info_out->orig_end > mdat_bytes(info_out) + EMB_MOOV_BYTES) return Z8_GF_ERR_MOV_PARSE;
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
    uint8_t cam_buf[160], vid_buf[64];
    uint32_t fps = z8_gf_ratio_to_f32_bits(1000000u, mov->t_us, 0);
    PbBuf cam = { cam_buf, 0u, (uint32_t)sizeof(cam_buf), 0 };
    PbBuf vid = { vid_buf, 0u, (uint32_t)sizeof(vid_buf), 0 };

    /* The numbers are those of gyroflow.proto in telemetry-parser. A wrong one makes Gyroflow reject the
     * whole first message, and with it the sensor size that it needs for the focal length in pixels. */

    /* Header.CameraMetadata */
    pb_str(&cam, 1u, "Nikon");
    pb_str(&cam, 2u, "NIKON Z 8");
    pb_str(&cam, 4u, "Ver.03.11-EL1");
    pb_str(&cam, 5u, "NIKON");
    pb_str(&cam, 6u, mov->lens_name[0] ? mov->lens_name : "NIKKOR Z");
    pb_u64(&cam, 7u, 4350u);  /* pixel_pitch_x_nm */
    pb_u64(&cam, 8u, 4350u);  /* pixel_pitch_y_nm */
    pb_u64(&cam, 9u, 8256u);  /* sensor_pixel_width */
    pb_u64(&cam, 10u, 4644u); /* sensor_pixel_height, of the 16:9 area */
    pb_str(&cam, 13u, "XYZ"); /* imu_orientation */

    /* Header.ClipMetadata */
    pb_u64(&vid, 1u, mov->vw);
    pb_u64(&vid, 2u, mov->vh);
    pb_f64(&vid, 3u, z8_gf_u64_to_f64_bits((uint64_t)mov->nframes * (uint64_t)mov->t_us));
    pb_f32(&vid, 4u, fps);    /* record_frame_rate */
    pb_f32(&vid, 5u, fps);    /* sensor_frame_rate */
    pb_f32(&vid, 6u, fps);    /* file_frame_rate */
    pb_u64(&vid, 8u, 201u);   /* imu_sample_rate */
    pb_f64(&vid, 11u, z8_gf_u64_to_f64_bits((uint64_t)readout_f0_us));
    pb_u64(&vid, 12u, 0u);    /* TopToBottom */

    pb_bytes(&pb, 1u, cam.buf, cam.pos);
    pb_bytes(&pb, 2u, vid.buf, vid.pos);
    return (pb.overflow || cam.overflow || vid.overflow) ? 0u : pb.pos;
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
 * 2nd `moov`
 * ============================================================================ */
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

/* ============================================================================
 * The job. Every function below does one small piece of it and returns
 *   Z8_GF_OK     go on,
 *   Z8_GF_RETRY  a file or memory is not available now, the state is unchanged,
 *   < 0          this output failed.
 * ============================================================================ */
enum { JOB_NONE, JOB_PARSE, JOB_SCAN, JOB_FRAMES, JOB_MOOV, JOB_COMMIT, JOB_CSV, JOB_CSV_END, JOB_DONE };

static int job_stopped(const Z8GfJob *job)
{
    return job->stop && __atomic_load_n(job->stop, __ATOMIC_ACQUIRE) != 0u;
}

static int retry(Z8GfJob *job, int err)
{
    job->last_err = err;
    return Z8_GF_RETRY;
}

static int job_open(Z8GfJob *job, const char *ext, uint32_t flags, int32_t *fd)
{
    char path[80];
    if (!emb_join_ext(job->clip.base, ext, path, (uint32_t)sizeof(path))) return Z8_GF_ERR_BAD_ARG;
    *fd = job->ops->vfs_open(job->ops->ctx, path, flags);
    return Z8_GF_OK;
}

/* The next records of the ~GY file, up to 4 KiB, into rbuf. The file stays open until the step ends. */
static int gy_fill(Z8GfJob *job)
{
    const Z8GfPlatformOps *ops = job->ops;
    uint32_t got = 0u;

    if (job->gy_fd < 0) {
        uint64_t pos = 0u;
        int rc = job_open(job, ".~GY", Z8_GF_VFS_O_RDONLY, &job->gy_fd);
        if (rc != Z8_GF_OK) return rc;
        if (job->gy_fd < 0) return retry(job, Z8_GF_ERR_GY_OPEN);
        if (ops->vfs_seek64(ops->ctx, job->gy_fd, (int64_t)job->gy_off, Z8_GF_SEEK_SET, &pos) != 0) {
            return Z8_GF_ERR_GY_READ;
        }
    }
    if (ops->vfs_read(ops->ctx, job->gy_fd, job->rbuf, EMB_GY_READ_RECS * Z8_GY_REC_BYTES, &got) != 0) {
        return Z8_GF_ERR_GY_READ;
    }
    /* A camera that lost power may leave a piece of a record at the end. */
    job->rbuf_len = got - got % Z8_GY_REC_BYTES;
    job->rbuf_off = 0u;
    job->gy_off  += job->rbuf_len;
    if (got == 0u || got != job->rbuf_len) job->eof = 1u;
    return Z8_GF_OK;
}

/* ---- scan: find the first frame, the gyro bias and whether the sensor was stabilized ---- */

static void scan_meta(Z8GfJob *job, const Z8GyMetaRecord *m)
{
    Z8GfScan *sc = &job->scan;
    const uint64_t open_us = job->clip.open_us;
    const uint32_t t_us = job->mov.t_us;

    if (m->frame_ts_us == 0u || m->frame_ts_us == sc->prev_ts) return;
    sc->prev_ts = m->frame_ts_us;
    sc->meta_total++;

    /* Rule 1 (preferred): first unique meta with mseq >= open_mseq + 3 within [-T, +1s] */
    if (!sc->anchor_by_mseq && job->clip.open_mseq > 0u && m->mseq >= job->clip.open_mseq + 3u) {
        uint64_t lo = (open_us > t_us) ? (open_us - t_us) : 0u;
        if (m->frame_ts_us >= lo && m->frame_ts_us <= open_us + 1000000u) {
            sc->anchor_by_mseq = 1u;
            sc->anchor_ord = sc->meta_total;
            sc->best_ts    = m->frame_ts_us;
            sc->exp_h0     = sc->prev_e0;
            sc->exp_h1     = sc->prev_e1;
        }
    }
    /* Rule 2 (fallback): nearest meta within T/2 of open_us + 60 ms */
    if (!sc->anchor_by_mseq && open_us > 0u) {
        uint64_t target = open_us + 60000u;
        uint64_t dist = (m->frame_ts_us >= target) ? (m->frame_ts_us - target) : (target - m->frame_ts_us);
        if (dist <= (uint64_t)(t_us >> 1) && (sc->anchor_ord == 0u || dist < sc->best_dist)) {
            sc->best_dist  = dist;
            sc->anchor_ord = sc->meta_total;
            sc->best_ts    = m->frame_ts_us;
            sc->exp_h0     = sc->prev_e0;
            sc->exp_h1     = sc->prev_e1;
        }
    }
    sc->prev_e0 = sc->prev_e1;
    sc->prev_e1 = exp_from_raw(m->exp_base, m->exp_tv);
}

static void close_gy(Z8GfJob *job)
{
    if (job->gy_fd >= 0) (void)job->ops->vfs_close(job->ops->ctx, job->gy_fd);
    job->gy_fd = -1;
}

static void rewind_gy(Z8GfJob *job)
{
    close_gy(job);   /* gy_fill() opens it again at gy_off */
    job->gy_off   = 0u;
    job->rbuf_len = 0u;
    job->rbuf_off = 0u;
    job->eof      = 0u;
}

static int job_scan(Z8GfJob *job)
{
    Z8GfScan *sc = &job->scan;
    Z8GyImuRecord *pre_imu = (Z8GyImuRecord *)(void *)job->big;
    int rc = gy_fill(job);
    if (rc != Z8_GF_OK) return rc;

    for (; job->rbuf_off < job->rbuf_len; job->rbuf_off += Z8_GY_REC_BYTES) {
        const uint8_t *rp = job->rbuf + job->rbuf_off;
        uint32_t rtype = rd_le32(rp);
        if (rtype == Z8_GY_TYPE_IMU_SAMPLE) {
            if (sc->imu_total < EMB_PRE_BIAS_CAP) emb_memcpy(&pre_imu[sc->imu_total], rp, Z8_GY_REC_BYTES);
            sc->imu_total++;
        } else if (rtype == Z8_GY_TYPE_FRAME_META) {
            Z8GyMetaRecord m;
            emb_memcpy(&m, rp, Z8_GY_REC_BYTES);
            scan_meta(job, &m);
        } else if (rtype == Z8_GY_TYPE_IBIS_HALL) {
            Z8GyIbisRecord b;
            emb_memcpy(&b, rp, Z8_GY_REC_BYTES);
            if (b.bvr_active) sc->ibis_active = 1u;
        } else if (rtype == Z8_GY_TYPE_CLIP && job->clip.open_us == 0u) {
            Z8GyClipRecord c;
            emb_memcpy(&c, rp, Z8_GY_REC_BYTES);
            job->clip.open_us   = c.open_us;
            job->clip.open_mseq = c.open_mseq;
            job->clip.flags     = c.config_flags;
        }
    }
    if (!job->eof) return Z8_GF_OK;

    if (sc->imu_total < 16u || sc->meta_total == 0u) return Z8_GF_ERR_GY_SHORT;
    if (sc->anchor_ord == 0u) return Z8_GF_ERR_GY_NO_ANCHOR;
    estimate_gyro_bias(pre_imu, (sc->imu_total < EMB_PRE_BIAS_CAP) ? sc->imu_total : EMB_PRE_BIAS_CAP,
                       sc->bias_raw);
    job->res.anchor_by_mseq = sc->anchor_by_mseq;
    job->res.ibis_active    = sc->ibis_active;
    emb_memcpy(job->res.bias_raw, sc->bias_raw, (uint32_t)sizeof(sc->bias_raw));
    return Z8_GF_OK;
}

/* ---- the windows over the ~GY file that a frame or a line needs ---- */

static void windows_init(Z8GfJob *job, int with_meta)
{
    uint64_t ts = job->scan.best_ts;
    rewind_gy(job);
    job->imu_head = job->imu_count = 0u;
    job->meta_head = job->meta_count = 0u;
    job->meta_ord  = 0u;
    job->prev_meta_ts = 0u;
    job->with_meta = (uint32_t)with_meta;
    job->imu_min_ts  = (ts > 600000u) ? (ts - 600000u) : 0u;
    /* A frame needs the sensor position from 50 ms before it, a line of the .gcsv file too. */
    ts = with_meta ? ts : job->imu_min_ts;
    job->ibis_min_ts = (ts > 200000u) ? (ts - 200000u) : 0u;
    z8_gf_ibis_win_init(job->ibis_win);
}

static int windows_fill(Z8GfJob *job, uint64_t need_imu_until_ts, uint32_t need_metas)
{
    Z8GfIbisWindow *win = job->ibis_win;
    for (;;) {
        uint64_t last_imu_ts = 0u, last_ibis_ts = 0u;
        int have_imu, have_meta, have_ibis, full;

        if (job->imu_count > 0u) {
            last_imu_ts = job->imu_q[(job->imu_head + job->imu_count - 1u) & (EMB_IMU_WIN_CAP - 1u)].ts_us;
        }
        if (win->count > 0u) {
            last_ibis_ts = win->pts[(win->head + win->count - 1u) & (Z8_GF_IBIS_WIN_CAP - 1u)].ts_us;
        }
        full = job->imu_count >= EMB_IMU_WIN_CAP - 1u || job->meta_count >= EMB_META_Q_CAP - 1u ||
               win->count >= Z8_GF_IBIS_WIN_CAP - 1u;
        have_meta = !job->with_meta || job->meta_count >= need_metas;
        have_imu  = last_imu_ts >= need_imu_until_ts;
        /* 20 ms more for the central difference */
        have_ibis = !job->scan.ibis_active || last_ibis_ts >= need_imu_until_ts + 20000u;
        if (have_meta && (full || (have_imu && have_ibis))) return Z8_GF_OK;

        if (job->rbuf_off >= job->rbuf_len) {
            int rc;
            if (job->eof) return Z8_GF_OK;
            rc = gy_fill(job);
            if (rc != Z8_GF_OK) return rc;
            continue;
        }
        {
            const uint8_t *rp = job->rbuf + job->rbuf_off;
            uint32_t rtype = rd_le32(rp);
            job->rbuf_off += Z8_GY_REC_BYTES;

            if (rtype == Z8_GY_TYPE_IMU_SAMPLE) {
                Z8GyImuRecord r;
                emb_memcpy(&r, rp, Z8_GY_REC_BYTES);
                if (r.ts_us >= job->imu_min_ts && job->imu_count < EMB_IMU_WIN_CAP) {
                    uint32_t slot = (job->imu_head + job->imu_count) & (EMB_IMU_WIN_CAP - 1u);
                    emb_memcpy(&job->imu_q[slot], &r, Z8_GY_REC_BYTES);
                    job->imu_count++;
                }
            } else if (rtype == Z8_GY_TYPE_FRAME_META && job->with_meta) {
                Z8GyMetaRecord m;
                emb_memcpy(&m, rp, Z8_GY_REC_BYTES);
                if (m.frame_ts_us != 0u && m.frame_ts_us != job->prev_meta_ts) {
                    job->prev_meta_ts = m.frame_ts_us;
                    job->meta_ord++;
                    if (job->meta_ord >= job->scan.anchor_ord && job->meta_count < EMB_META_Q_CAP) {
                        uint32_t slot = (job->meta_head + job->meta_count) & (EMB_META_Q_CAP - 1u);
                        emb_memcpy(&job->meta_q[slot], &m, Z8_GY_REC_BYTES);
                        job->meta_count++;
                    }
                }
            } else if (rtype == Z8_GY_TYPE_IBIS_HALL) {
                Z8GyIbisRecord b;
                emb_memcpy(&b, rp, Z8_GY_REC_BYTES);
                if (b.ts_us >= job->ibis_min_ts) z8_gf_ibis_win_push(win, &b);
            }
        }
    }
}

/* ---- output: `big` holds up to 24 KiB that belong at out_base + out_done ---- */

static void out_start(Z8GfJob *job, uint64_t base, uint64_t size)
{
    job->out_base  = base;
    job->out_size  = size;
    job->out_done  = 0u;
    job->big_used  = 0u;
    job->big_sent  = 0u;
}

static void out_put(Z8GfJob *job, const void *data, uint32_t len)
{
    emb_memcpy(job->big + job->big_used, data, len);
    job->big_used += len;
}

/* Open the output, but only if it is still as I left it. The user may have deleted the clip, and
 * another card may hold a file of the same name. */
static int out_open(Z8GfJob *job, const char *ext, int32_t *fd)
{
    const Z8GfPlatformOps *ops = job->ops;
    uint64_t size = 0u;
    int rc = job_open(job, ext, Z8_GF_VFS_O_RDWR, fd);
    if (rc != Z8_GF_OK) return rc;
    if (*fd < 0) return retry(job, Z8_GF_ERR_MOV_OPEN);
    if (ops->vfs_seek64(ops->ctx, *fd, 0, Z8_GF_SEEK_END, &size) != 0) rc = Z8_GF_ERR_MOV_SEEK;
    else if (size != job->out_size) rc = Z8_GF_ERR_MOV_CHANGED;
    if (rc != Z8_GF_OK) {
        (void)ops->vfs_close(ops->ctx, *fd);
        *fd = -1;
    }
    return rc;
}

/* Write what `big` holds. After a request to stop some of it may remain for the next step. */
static int out_flush(Z8GfJob *job, const char *ext)
{
    const Z8GfPlatformOps *ops = job->ops;
    uint64_t pos = 0u;
    int32_t fd = -1;
    int rc = Z8_GF_OK;

    if (job->out_base == 0u && job->out_done == 0u) {
        rc = job_open(job, ext, Z8_GF_VFS_O_CREAT_WR, &fd);
        if (rc != Z8_GF_OK) return rc;
        if (fd < 0) return retry(job, Z8_GF_ERR_GCSV_WRITE);
        job->out_size = 0u;
    } else {
        rc = out_open(job, ext, &fd);
        if (rc != Z8_GF_OK) return rc;
        if (ops->vfs_seek64(ops->ctx, fd, (int64_t)(job->out_base + job->out_done), Z8_GF_SEEK_SET, &pos) != 0) {
            rc = Z8_GF_ERR_MOV_SEEK;
        }
    }
    while (rc == Z8_GF_OK && job->big_sent < job->big_used) {
        uint32_t chunk = job->big_used - job->big_sent, done = 0u;
        if (chunk > EMB_IO_CHUNK) chunk = EMB_IO_CHUNK;
        if (ops->vfs_write(ops->ctx, fd, job->big + job->big_sent, chunk, &done) != 0 || done != chunk) {
            rc = Z8_GF_ERR_MOV_WRITE;
            break;
        }
        job->big_sent += chunk;
        job->out_done += chunk;
        if (job->out_base + job->out_done > job->out_size) job->out_size = job->out_base + job->out_done;
        if (job_stopped(job)) break;
    }
    if (ops->vfs_close(ops->ctx, fd) != 0 && rc == Z8_GF_OK) rc = Z8_GF_ERR_MOV_WRITE;
    if (job->big_sent == job->big_used) job->big_used = job->big_sent = 0u;
    return rc;
}

static int write_at(Z8GfJob *job, int32_t fd, uint64_t at, const uint8_t *data, uint32_t len)
{
    const Z8GfPlatformOps *ops = job->ops;
    uint64_t pos = 0u;
    uint32_t done = 0u;
    if (ops->vfs_seek64(ops->ctx, fd, (int64_t)at, Z8_GF_SEEK_SET, &pos) != 0) return Z8_GF_ERR_MOV_SEEK;
    if (ops->vfs_write(ops->ctx, fd, data, len, &done) != 0 || done != len) return Z8_GF_ERR_MOV_WRITE;
    return Z8_GF_OK;
}

/* ---- movie ---- */

static int job_parse(Z8GfJob *job)
{
    char path[80];
    int rc;
    if (!emb_join_ext(job->clip.base, job->clip.ext, path, (uint32_t)sizeof(path))) return Z8_GF_ERR_BAD_ARG;
    rc = z8_gf_parse_mov_info(job->ops, path, &job->mov);
    if (rc == Z8_GF_ERR_MOV_OPEN || rc == Z8_GF_ERR_ALLOC) return retry(job, rc);
    if (rc != Z8_GF_OK) return rc;
    job->res.nframes        = job->mov.nframes;
    job->res.t_us           = job->mov.t_us;
    job->res.orig_mov_size  = job->mov.orig_end;
    job->res.final_mov_size = job->mov.file_size;
    return Z8_GF_OK;
}

/* The new part begins as a `free` box without a length, which reaches to the end of the file. So the
 * movie is valid at any moment, whatever happens to the camera. Its next eight bytes are already the
 * length of the later `mdat` box: job_commit() changes the first eight bytes and nothing else. */
static void frames_start(Z8GfJob *job)
{
    uint8_t head[16];
    windows_init(job, 1);
    out_start(job, job->mov.orig_end, job->mov.file_size);
    wr_be32(head, 0u);
    emb_memcpy(head + 4u, "free", 4u);
    wr_be64(head + 8u, mdat_bytes(&job->mov));
    out_put(job, head, 16u);
    job->exp_h0 = job->scan.exp_h0;
    job->exp_h1 = job->scan.exp_h1;
    job->frame  = 0u;
    job->exp_from_file = 0u;
    job->have_lo_next  = 0u;
}

static int job_commit(Z8GfJob *job)
{
    static const uint8_t k_mdat[8] = { 0u, 0u, 0u, 1u, 'm', 'd', 'a', 't' };
    int32_t fd = -1;
    int rc = out_open(job, job->clip.ext, &fd);
    if (rc != Z8_GF_OK) return rc;
    rc = write_at(job, fd, job->mov.orig_end, k_mdat, 8u);
    if (job->ops->vfs_close(job->ops->ctx, fd) != 0 && rc == Z8_GF_OK) rc = Z8_GF_ERR_MOV_WRITE;
    if (rc == Z8_GF_OK) job->res.final_mov_size = job->out_size;
    return rc;
}

/* A job that failed gives the box its length. The length first: every state in between is valid. */
static void close_free_box(Z8GfJob *job)
{
    static const uint8_t k_one[4] = { 0u, 0u, 0u, 1u };
    const Z8GfPlatformOps *ops = job->ops;
    uint8_t len[8];
    uint64_t size = 0u;
    int32_t fd = -1;
    if (job_open(job, job->clip.ext, Z8_GF_VFS_O_RDWR, &fd) != Z8_GF_OK || fd < 0) return;
    /* A write that failed may have added some bytes. */
    if (ops->vfs_seek64(ops->ctx, fd, 0, Z8_GF_SEEK_END, &size) == 0 && size >= job->mov.orig_end + 16u) {
        wr_be64(len, size - job->mov.orig_end);
        if (write_at(job, fd, job->mov.orig_end + 8u, len, 8u) == Z8_GF_OK) {
            (void)write_at(job, fd, job->mov.orig_end, k_one, 4u);
        }
        job->res.final_mov_size = size;
    }
    (void)ops->vfs_close(ops->ctx, fd);
}

static int64_t rel_ts(const Z8GfJob *job, uint64_t ts)
{
    return (int64_t)ts - (int64_t)job->scan.best_ts;
}

static uint32_t focal_of(const Z8GyImuRecord *r, uint32_t otherwise)
{
    if (r->focal_num > 0u && r->focal_den > 0u) {
        uint64_t fx = ((uint64_t)r->focal_num * 1000ULL * Z8_GF_FOCAL_CAL_NUM) /
                      ((uint64_t)r->focal_den * Z8_GF_FOCAL_CAL_DEN);
        if (fx >= 5000u && fx <= 2000000u) return (uint32_t)fx;
    }
    return otherwise;
}

/* Fill up to 512 bytes with field 100 (wire type 2), whose content does not matter */
static int pad_packet(PbBuf *pb)
{
    uint32_t rem = pb->cap - pb->pos;
    if (pb->overflow) return 0;
    if (rem == 0u) return 1;
    if (rem < 3u) return 0;
    if (rem == 131u) {
        /* One field cannot be 131 bytes long: its length takes one byte up to 127, then two. */
        pb_tag(pb, 100u, 2u);
        pb_varint(pb, 1u);
        pb_put_byte(pb, 0u);
        rem -= 4u;
    }
    pb_tag(pb, 100u, 2u);
    rem -= (rem >= 132u) ? 4u : 3u;
    pb_varint(pb, rem);
    if (pb->pos + rem != pb->cap) return 0;
    emb_memset(pb->buf + pb->pos, 0u, rem);
    pb->pos += rem;
    return 1;
}

/* One video frame: 512 bytes of GyroflowProtobuf */
static int job_frame(Z8GfJob *job)
{
    const Z8GfMovInfo *mov = &job->mov;
    const Z8GfScan *sc = &job->scan;
    const uint32_t k = job->frame;
    const int use_ibis  = (job->clip.flags & Z8_GF_FLAG_IBIS_SYNERGY) != 0u && sc->ibis_active;
    const int allow_lvr = (job->clip.flags & Z8_GF_FLAG_ALLOW_LVR) != 0u;
    const Z8GyMetaRecord *m;
    uint8_t pkt512[Z8_GF_PROTO_SAMPLE_BYTES], hdr_pb[192], fmeta_buf[480], lens_buf[16];
    PbBuf outer = { pkt512, 0u, (uint32_t)sizeof(pkt512), 0 };
    PbBuf fmeta = { fmeta_buf, 0u, 0u, 0 };
    PbBuf lens  = { lens_buf, 0u, (uint32_t)sizeof(lens_buf), 0 };
    uint32_t hlen = 0u, cur_e, eu, exp_us_k, r_us, si, focal_k = mov->focal_mm_x1000;
    int64_t cap_k, start_k, lo_axis, hi_axis;
    uint64_t best_fdist = UINT64_MAX;
    int rc;

    /* Until the frame is complete nothing changes that a second attempt would not find again. */
    rc = windows_fill(job, sc->best_ts + (uint64_t)(k + 1u) * mov->t_us, 1u);
    if (rc != Z8_GF_OK) return rc;
    if (job->meta_count == 0u) return Z8_GF_ERR_GY_FRAMES_EOF;
    m = &job->meta_q[job->meta_head];

    /* Exposure k-2 lead rule + frame-0 NCTG 1/16 cross-check */
    cur_e = exp_from_raw(m->exp_base, m->exp_tv);
    eu = (job->exp_h0 != 0u) ? job->exp_h0 : cur_e;
    if (k == 0u && mov->exp_us > 0u) {
        uint32_t diff = (eu > mov->exp_us) ? (eu - mov->exp_us) : (mov->exp_us - eu);
        if (eu == 0u || diff > (mov->exp_us >> 4)) {
            job->exp_from_file = 1u;
            job->res.exp_nctg_fallback = 1u;
        }
    }
    exp_us_k = (!job->exp_from_file && eu >= 1u && eu <= 30000000u) ? eu : mov->exp_us;

    /* Rolling-shutter readout span R */
    r_us = (m->readout_us >= 2000u && m->readout_us <= 18000u) ? m->readout_us
                                                              : fallback_readout_us(mov->t_us, mov->vw);
    if (k == 0u) {
        job->res.readout_us_f0 = r_us;
        hlen = build_gyroflow_header_pb(hdr_pb, (uint32_t)sizeof(hdr_pb), mov, r_us);
        if (hlen == 0u) return Z8_GF_ERR_PROTO_OVERFLOW;
    }
    /* Leave at least 4 bytes for the padding:
     * outer = magic(18) + ver(2) + [hdr(hlen+3)] + fmeta_tag_len(3) + pad(>=4) */
    fmeta.cap = Z8_GF_PROTO_SAMPLE_BYTES - (20u + (k == 0u ? (hlen + 3u) : 0u) + 3u + 4u);
    if (fmeta.cap > (uint32_t)sizeof(fmeta_buf)) fmeta.cap = (uint32_t)sizeof(fmeta_buf);

    /* Exposure center & readout [start_k, end_k] on relative axis */
    cap_k   = rel_ts(job, m->frame_ts_us) - (int64_t)mov->t_us + (int64_t)Z8_GF_ANCHOR_C_US +
              (int64_t)(r_us >> 1) - (int64_t)(exp_us_k >> 1);
    start_k = cap_k + (int64_t)(exp_us_k >> 1) - (int64_t)(r_us >> 1);
    hi_axis = cap_k + (int64_t)(mov->t_us >> 1);
    lo_axis = job->have_lo_next ? job->samp_lo_next : (cap_k - (int64_t)(mov->t_us >> 1));

    rc = windows_fill(job, (hi_axis > 0) ? (sc->best_ts + (uint64_t)hi_axis) : sc->best_ts, 0u);
    if (rc != Z8_GF_OK) return rc;

    job->meta_head = (job->meta_head + 1u) & (EMB_META_Q_CAP - 1u);
    job->meta_count--;
    job->exp_h0 = job->exp_h1;
    job->exp_h1 = cur_e;
    job->frame++;

    /* Find nearest live focal length sample in frame window */
    for (si = 0u; si < job->imu_count; ++si) {
        const Z8GyImuRecord *sr = &job->imu_q[(job->imu_head + si) & (EMB_IMU_WIN_CAP - 1u)];
        int64_t ts_ax = rel_ts(job, sr->ts_us);
        uint64_t dist = (ts_ax >= cap_k) ? (uint64_t)(ts_ax - cap_k) : (uint64_t)(cap_k - ts_ax);
        uint32_t fx;
        if (ts_ax < lo_axis) continue;
        if (ts_ax >= hi_axis) break;
        fx = focal_of(sr, 0u);
        if (fx != 0u && dist < best_fdist) {
            best_fdist = dist;
            focal_k = fx;
        }
    }

    /* Encode FrameMetadata header fields */
    pb_f64(&fmeta, 1u, z8_gf_i64_to_f64_bits(start_k));
    pb_f64(&fmeta, 2u, z8_gf_i64_to_f64_bits(start_k + (int64_t)r_us));
    pb_u64(&fmeta, 3u, (uint64_t)(k + 1u));
    if (exp_us_k > 0u) {
        pb_f64(&fmeta, 5u, z8_gf_u64_to_f64_bits((uint64_t)exp_us_k));
    }
    pb_f32(&lens, 2u, z8_gf_ratio_to_f32_bits((uint64_t)focal_k, 1000u, 0));
    pb_bytes(&fmeta, 16u, lens.buf, lens.pos);

    /* Consume IMU samples in [lo_axis, hi_axis) into field 17 repeated IMUData */
    while (job->imu_count > 0u) {
        const Z8GyImuRecord *sr = &job->imu_q[job->imu_head];
        int64_t ts_ax = rel_ts(job, sr->ts_us);
        if (ts_ax >= hi_axis) {
            job->samp_lo_next = ts_ax;
            job->have_lo_next = 1u;
            break;
        }
        if (ts_ax >= lo_axis) {
            uint32_t gf32[3], af32[3], j;
            int ib_app = 0, lvr_g = 0;
            uint8_t imu_pb[48];
            PbBuf ipb = { imu_pb, 0u, (uint32_t)sizeof(imu_pb), 0 };
            compute_sample_imu_f32(sr, sc->bias_raw, job->ibis_win, focal_k, use_ibis, allow_lvr,
                                   job->calib, gf32, af32, &ib_app, &lvr_g);
            if (ib_app) job->res.ibis_applied_samples++;
            if (lvr_g)  job->res.lvr_gated = 1u;
            pb_f64(&ipb, 1u, z8_gf_i64_to_f64_bits(ts_ax));
            for (j = 0u; j < 3u; ++j) pb_f32(&ipb, 2u + j, gf32[j]);
            for (j = 0u; j < 3u; ++j) pb_f32(&ipb, 5u + j, af32[j]);
            /* Guard against rare burst exceeding per-frame 512 B sample budget */
            if (fmeta.pos + ipb.pos + 4u <= fmeta.cap) {
                pb_bytes(&fmeta, 17u, ipb.buf, ipb.pos);
            }
            job->res.imu_used++;
            job->samp_lo_next = ts_ax + 1;
            job->have_lo_next = 1u;
        }
        job->imu_head = (job->imu_head + 1u) & (EMB_IMU_WIN_CAP - 1u);
        job->imu_count--;
    }

    /* Prune old IBIS Hall samples > 50 ms behind current frame */
    if (sc->best_ts + (uint64_t)(lo_axis > 0 ? lo_axis : 0) > 50000u) {
        z8_gf_ibis_win_prune_before(job->ibis_win,
                                    sc->best_ts + (uint64_t)(lo_axis > 0 ? lo_axis : 0) - 50000u);
    }

    pb_str(&outer, 1u, "GyroflowProtobuf");
    pb_u64(&outer, 2u, 1u);
    if (k == 0u) pb_bytes(&outer, 3u, hdr_pb, hlen);
    pb_bytes(&outer, 4u, fmeta.buf, fmeta.pos);
    if (fmeta.overflow || !pad_packet(&outer)) return Z8_GF_ERR_PROTO_OVERFLOW;
    out_put(job, pkt512, Z8_GF_PROTO_SAMPLE_BYTES);
    return Z8_GF_OK;
}

/* ---- .gcsv ---- */

/* Gyroflow GCSV v1.3 header:
 *   t in us -> tscale = 0.000001
 *   gx,gy,gz in milli-deg/s -> gscale = 0.0000174532925 rad/s per unit
 *   ax,ay,az in milli-(m/s^2) -> ascale = 0.000101971621 g per unit */
static void csv_start(Z8GfJob *job)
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
    windows_init(job, 0);
    out_start(job, 0u, 0u);
    out_put(job, k_hdr, (uint32_t)(sizeof(k_hdr) - 1u));
    job->last_line_ts = 0u;
}

/* One sample. Sets eof_reached after the last one. */
static int job_line(Z8GfJob *job, int *eof_reached)
{
    static const int8_t k_axis_sign[3] = { -1, 1, -1 };
    const Z8GfScan *sc = &job->scan;
    const int allow_lvr = (job->clip.flags & Z8_GF_FLAG_ALLOW_LVR) != 0u;
    const Z8GyImuRecord *sr;
    int32_t ibis_q16[3] = { 0, 0, 0 };
    int ibis_rc = 0, rc;
    char line[EMB_LINE_MAX];
    uint32_t lp = 0u, j;

    if (job->imu_count == 0u) {
        rc = windows_fill(job, job->last_line_ts + 1u, 0u);
        if (rc != Z8_GF_OK) return rc;
        if (job->imu_count == 0u) {
            *eof_reached = job->eof && job->rbuf_off >= job->rbuf_len;
            /* Only sensor positions so far: make room for more of them. */
            z8_gf_ibis_win_prune_before(job->ibis_win, UINT64_MAX);
            return Z8_GF_OK;
        }
    }
    sr = &job->imu_q[job->imu_head];
    rc = windows_fill(job, sr->ts_us, 0u);
    if (rc != Z8_GF_OK) return rc;

    if ((job->clip.flags & Z8_GF_FLAG_IBIS_SYNERGY) != 0u && sc->ibis_active) {
        ibis_rc = z8_gf_ibis_eval_rate_q16(job->ibis_win, sr->ts_us, focal_of(sr, Z8_GF_DEFAULT_FOCAL_X1000),
                                           job->calib, allow_lvr, ibis_q16);
        if (ibis_rc == 1) job->res.ibis_applied_samples++;
        if (ibis_rc == -1) job->res.lvr_gated = 1u;
    }
    if (sr->ts_us > 50000u) z8_gf_ibis_win_prune_before(job->ibis_win, sr->ts_us - 50000u);

    lp += fmt_i64(line + lp, rel_ts(job, sr->ts_us));
    for (j = 0u; j < 3u; ++j) {
        int64_t gq32 = ((int64_t)sr->gyro_raw[j] - (int64_t)sc->bias_raw[j]) *
                       (int64_t)Z8_GF_Q_GYRO_Q32 * (int64_t)k_axis_sign[j];
        if (ibis_rc == 1) gq32 -= ((int64_t)ibis_q16[j] * 65536LL);
        line[lp++] = ',';
        lp += fmt_i64(line + lp, q32_to_milli(gq32));
    }
    for (j = 0u; j < 3u; ++j) {
        int64_t aq32 = (int64_t)sr->accel_raw[j] * (int64_t)Z8_GF_Q_ACC_Q32 * (int64_t)k_axis_sign[j];
        line[lp++] = ',';
        lp += fmt_i64(line + lp, q32_to_milli(aq32));
    }
    line[lp++] = '\n';
    out_put(job, line, lp);

    job->res.imu_used++;
    job->last_line_ts = sr->ts_us;
    job->imu_head = (job->imu_head + 1u) & (EMB_IMU_WIN_CAP - 1u);
    job->imu_count--;
    return Z8_GF_OK;
}

/* ---- the job as a whole ---- */

int z8_gf_job_begin(Z8GfJob *job, const Z8GfPlatformOps *ops, const Z8GfClip *clip,
                    const Z8GyroIbisCalib *calib, const uint32_t *stop)
{
    int32_t fd = -1;

    emb_memset(job, 0u, (uint32_t)sizeof(*job));
    job->ops   = ops;
    job->calib = calib;
    job->stop  = stop;
    job->gy_fd = -1;
    emb_memcpy(&job->clip, clip, (uint32_t)sizeof(*clip));

    job->big      = (uint8_t *)ops->alloc_general(ops->ctx, EMB_PRE_BIAS_CAP * Z8_GY_REC_BYTES);
    job->rbuf     = (uint8_t *)ops->alloc_general(ops->ctx, EMB_GY_READ_RECS * Z8_GY_REC_BYTES);
    job->imu_q    = (Z8GyImuRecord *)ops->alloc_general(ops->ctx, EMB_IMU_WIN_CAP * Z8_GY_REC_BYTES);
    job->meta_q   = (Z8GyMetaRecord *)ops->alloc_general(ops->ctx, EMB_META_Q_CAP * Z8_GY_REC_BYTES);
    job->ibis_win = (Z8GfIbisWindow *)ops->alloc_general(ops->ctx, (uint32_t)sizeof(Z8GfIbisWindow));
    if (!job->big || !job->rbuf || !job->imu_q || !job->meta_q || !job->ibis_win) {
        z8_gf_job_end(job);
        return Z8_GF_ERR_ALLOC;
    }

    /* N-RAW with a proxy: the camera reports the .MP4 file, and the .NEV file is next to it. */
    if (emb_same4((const uint8_t *)clip->ext, ".NEV")) {
        job->want_csv = 1u;
        job->phase    = JOB_SCAN;
    } else {
        job->want_mov = 1u;
        job->phase    = JOB_PARSE;
        if (job_open(job, ".NEV", Z8_GF_VFS_O_RDONLY, &fd) == Z8_GF_OK && fd >= 0) {
            (void)ops->vfs_close(ops->ctx, fd);
            job->want_csv = 1u;
        }
    }
    job->mov.t_us = 16667u;   /* Until the movie says something else */
    return Z8_GF_OK;
}

void z8_gf_job_end(Z8GfJob *job)
{
    const Z8GfPlatformOps *ops = job->ops;
    if (!ops) return;
    if (job->big)      ops->free_general(ops->ctx, job->big);
    if (job->rbuf)     ops->free_general(ops->ctx, job->rbuf);
    if (job->imu_q)    ops->free_general(ops->ctx, job->imu_q);
    if (job->meta_q)   ops->free_general(ops->ctx, job->meta_q);
    if (job->ibis_win) ops->free_general(ops->ctx, job->ibis_win);
    job->big      = (uint8_t *)0;
    job->rbuf     = (uint8_t *)0;
    job->imu_q    = (Z8GyImuRecord *)0;
    job->meta_q   = (Z8GyMetaRecord *)0;
    job->ibis_win = (Z8GfIbisWindow *)0;
    job->phase    = JOB_NONE;
}

int z8_gf_job_active(const Z8GfJob *job)
{
    return job->phase != JOB_NONE;
}

/* The movie is complete or given up. Is there more to do? */
static void movie_done(Z8GfJob *job)
{
    job->want_mov = 0u;
    if (!job->want_csv) {
        job->phase = JOB_DONE;
    } else if (job->scan.anchor_ord != 0u) {
        csv_start(job);
        job->phase = JOB_CSV;
    } else {
        emb_memset(&job->scan, 0u, (uint32_t)sizeof(job->scan));
        rewind_gy(job);
        job->phase = JOB_SCAN;
    }
}

int z8_gf_job_give_up(Z8GfJob *job, int err)
{
    int was_scan = job->phase == JOB_SCAN;
    job->res.err = err;
    if (job->want_mov) {
        /* Unless the file is not mine any more */
        if (job->phase >= JOB_FRAMES && err != Z8_GF_ERR_MOV_CHANGED) {
            close_free_box(job);
        }
        write_diag_z8a(job->ops, job->clip.base, &job->res, job->clip.open_us, job->clip.open_mseq);
        if (was_scan) job->want_csv = 0u;   /* It would read the same file */
        movie_done(job);
    } else {
        job->phase = JOB_DONE;
    }
    return job->phase == JOB_DONE ? err : Z8_GF_BUSY;
}

static int job_piece(Z8GfJob *job)
{
    int rc = Z8_GF_OK, end = 0;

    /* Room for the next piece, or the end of a phase: `big` goes to the card first. */
    if (job->phase == JOB_FRAMES || job->phase == JOB_CSV) {
        uint32_t next = (job->phase == JOB_FRAMES) ? Z8_GF_PROTO_SAMPLE_BYTES : EMB_LINE_MAX;
        if (job->big_sent != 0u || job->big_used + next > EMB_IO_BUF_CAP) {
            return out_flush(job, job->phase == JOB_FRAMES ? job->clip.ext : ".gcsv");
        }
    }
    switch (job->phase) {
    case JOB_PARSE:
        rc = job_parse(job);
        if (rc != Z8_GF_OK) break;
        if (job->mov.already_embedded) {
            job->res.skipped_duplicate = 1u;
            movie_done(job);
        } else {
            job->phase = JOB_SCAN;
        }
        break;
    case JOB_SCAN:
        rc = job_scan(job);
        if (rc != Z8_GF_OK || !job->eof) break;
        if (job->want_mov) {
            frames_start(job);
            job->phase = JOB_FRAMES;
        } else {
            csv_start(job);
            job->phase = JOB_CSV;
        }
        break;
    case JOB_FRAMES:
        rc = job_frame(job);
        if (rc == Z8_GF_OK && job->frame == job->mov.nframes) {
            /* `big` is 32 KiB, so the moov always fits behind the last frames. */
            job->big_used += build_second_moov(job->big + job->big_used, EMB_MOOV_BYTES, &job->mov,
                                               job->mov.orig_end + 16u);
            job->phase = JOB_MOOV;
        }
        break;
    case JOB_MOOV:
        rc = out_flush(job, job->clip.ext);
        if (rc == Z8_GF_OK && job->big_used == 0u) {
            if (job->out_done == mdat_bytes(&job->mov) + EMB_MOOV_BYTES) job->phase = JOB_COMMIT;
            else rc = Z8_GF_ERR_MOV_WRITE;
        }
        break;
    case JOB_COMMIT:
        rc = job_commit(job);
        if (rc == Z8_GF_OK) movie_done(job);
        break;
    case JOB_CSV:
        rc = job_line(job, &end);
        if (rc == Z8_GF_OK && end) job->phase = JOB_CSV_END;
        break;
    case JOB_CSV_END:
        rc = out_flush(job, ".gcsv");
        if (rc == Z8_GF_OK && job->big_used == 0u) {
            job->csv_done = 1u;
            job->phase = JOB_DONE;
        }
        break;
    default:
        break;
    }
    return rc;
}

int z8_gf_job_step(Z8GfJob *job, uint32_t budget_us)
{
    const Z8GfPlatformOps *ops = job->ops;
    uint64_t start = ops->now_us(ops->ctx);
    int rc;

    do {
        rc = job_piece(job);
        if (rc == Z8_GF_OK && job->phase != JOB_DONE) rc = Z8_GF_BUSY;
    } while (rc == Z8_GF_BUSY && !job_stopped(job) && ops->now_us(ops->ctx) - start < budget_us);

    close_gy(job);
    return (job->phase == JOB_DONE) ? job->res.err : rc;
}
