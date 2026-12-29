#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""PC companion CLI for Nikon Z8 Pure-EL1 Gyroflow Telemetry & IBIS Synergy.

Commands:
  inspect <clip.~GY>          Summarize type 1 (IMU), type 2 (Meta), type 3 (IBIS Hall), type 4 (clip)
  verify-mov <clip.MOV>       Parse ISOBMFF boxes & decode 512 B GyroflowProtobuf frames
  gcsv <clip.~GY> -o out.gcsv Export Gyroflow v1.3 .gcsv (optional Phase 2 IBIS synergy)
  embed <MOV> <~GY> -o out    Offline MOV tail embedder (Phase 1 & Phase 2 IBIS synergy)
  calibrate-ibis <clip.~GY>   Estimate IBIS Hall signs, scale_xy, roll scale & phase_us
"""
from __future__ import annotations

import argparse
import json
import math
import struct
import sys
from pathlib import Path

GY_REC_BYTES = 32
GY_TYPE_IMU = 1
GY_TYPE_META = 2
GY_TYPE_IBIS = 3
GY_TYPE_CLIP = 4

# Calibrated constants matching EL1 z8_gyro_embed.c & z8_gyro_ibis.c
GYRO_DEG_PER_LSB = 65535998.0 / (2.0 ** 32)       # 0.0152587886 deg/s per LSB
ACC_MPS2_PER_LSB = 2570756.0 / (2.0 ** 32)        # 0.0005985508 m/s^2 per LSB
HALL_UM_PER_LSB = 0.0625                          # Exact Q4 um from C3.11 0x40DB8010
AXIS_SIGNS = (-1.0, 1.0, -1.0)                    # NEG_X=1, NEG_Y=0, NEG_Z=1
ANCHOR_C_US = 5400


def parse_gy_file(path: Path) -> dict:
    raw = path.read_bytes()
    n = len(raw) // GY_REC_BYTES
    imu: list[dict] = []
    meta: list[dict] = []
    ibis: list[dict] = []
    clip: dict | None = None

    for i in range(n):
        off = i * GY_REC_BYTES
        rtype = struct.unpack_from('<I', raw, off)[0]
        if rtype == GY_TYPE_IMU:
            _, seq, ts, gx, gy, gz, ax, ay, az, fn, fd = struct.unpack_from('<IIQ6h2H', raw, off)
            imu.append({
                'seq': seq, 'ts_us': ts,
                'gyro': (gx, gy, gz), 'accel': (ax, ay, az),
                'focal_num': fn, 'focal_den': fd,
            })
        elif rtype == GY_TYPE_META:
            _, mseq, ts, eb, et, rh, flags = struct.unpack_from('<IIQ4I', raw, off)
            meta.append({
                'mseq': mseq, 'frame_ts_us': ts,
                'exp_base': eb, 'exp_tv': et,
                'readout_us': rh, 'rec_flags': flags,
            })
        elif rtype == GY_TYPE_IBIS:
            _, seq, ts, hx, hy, hr, bg0, bvr, lvr, sub, dt_ms, bg1, bg2 = struct.unpack_from(
                '<IIQ4h4B2h', raw, off
            )
            ibis.append({
                'seq': seq, 'ts_us': ts,
                'hall': (hx, hy, hr),
                'bvr_active': bvr, 'lvr_active': lvr,
                'sub_idx': sub, 'dt_ms': dt_ms,
                'bvr_gyro': (bg0, bg1, bg2),
            })
        elif rtype == GY_TYPE_CLIP:
            _, mseq, ts, flags = struct.unpack_from('<IIQI', raw, off)
            clip = {'open_mseq': mseq, 'open_us': ts, 'config_flags': flags}

    return {'imu': imu, 'meta': meta, 'ibis': ibis, 'clip': clip, 'bytes': len(raw)}


def estimate_bias(imu: list[dict]) -> tuple[int, int, int]:
    if len(imu) < 16:
        return (0, 0, 0)
    win = min(100, len(imu))
    step = 25 if len(imu) >= 100 else win
    best_s = 0
    best_span = 1 << 30
    for s in range(0, len(imu) - win + 1, step):
        span = 0
        for j in range(3):
            vals = [imu[s + k]['gyro'][j] for k in range(win)]
            span = max(span, max(vals) - min(vals))
        if span < best_span:
            best_span = span
            best_s = s
    out = []
    for j in range(3):
        avg = sum(imu[best_s + k]['gyro'][j] for k in range(win)) / win
        out.append(int(round(avg)))
    return (out[0], out[1], out[2])


def eval_ibis_rate_deg_s(
    ibis: list[dict],
    ts_us: int,
    focal_mm: float,
    *,
    scale_xy: float = 1.0,
    roll_udeg_per_lsb: float = 61.0,
    phase_us: int = 0,
    signs: tuple[int, int, int] = (1, 1, 1),
    diff_half_us: int = 5000,
    allow_lvr: bool = False,
) -> tuple[float, float, float] | None:
    if len(ibis) < 2 or focal_mm < 5.0:
        return None
    tq = ts_us + phase_us
    t_start = ibis[0]['ts_us']
    t_end = ibis[-1]['ts_us']
    if tq < t_start or tq > t_end:
        return None
    t_lo = max(t_start, tq - diff_half_us)
    t_hi = min(t_end, tq + diff_half_us)
    if t_hi <= t_lo + 500:
        return None

    def interp(t: int):
        lo, hi = 0, len(ibis) - 1
        while lo + 1 < hi:
            mid = (lo + hi) // 2
            if ibis[mid]['ts_us'] <= t:
                lo = mid
            else:
                hi = mid
        a, b = ibis[lo], ibis[hi]
        dt = b['ts_us'] - a['ts_us']
        if dt <= 0 or dt > 60000:
            return None
        frac = (t - a['ts_us']) / dt
        h = tuple(a['hall'][j] + (b['hall'][j] - a['hall'][j]) * frac for j in range(3))
        bvr = bool(a['bvr_active'] and b['bvr_active'])
        lvr = bool(a['lvr_active'] or b['lvr_active'])
        return h, bvr, lvr

    p_lo = interp(t_lo)
    p_hi = interp(t_hi)
    if p_lo is None or p_hi is None:
        return None
    h_lo, bvr_lo, lvr_lo = p_lo
    h_hi, bvr_hi, lvr_hi = p_hi
    if not (bvr_lo and bvr_hi):
        return None
    if (lvr_lo or lvr_hi) and not allow_lvr:
        return None

    dt_s = (t_hi - t_lo) * 1e-6
    dx_mm = (h_hi[0] - h_lo[0]) * HALL_UM_PER_LSB * scale_xy * 1e-3
    dy_mm = (h_hi[1] - h_lo[1]) * HALL_UM_PER_LSB * scale_xy * 1e-3
    dr_deg = (h_hi[2] - h_lo[2]) * roll_udeg_per_lsb * 1e-6

    wx = signs[0] * math.degrees((dx_mm / dt_s) / focal_mm)
    wy = signs[1] * math.degrees((dy_mm / dt_s) / focal_mm)
    wr = signs[2] * (dr_deg / dt_s)
    return (wx, wy, wr)


# ---------------------------------------------------------------------------
# Independent Protobuf & ISOBMFF Verifier
# ---------------------------------------------------------------------------
def _read_varint(buf: bytes, pos: int) -> tuple[int, int]:
    val = 0
    shift = 0
    while pos < len(buf):
        b = buf[pos]
        pos += 1
        val |= (b & 0x7F) << shift
        if not (b & 0x80):
            return val, pos
        shift += 7
    raise ValueError('Truncated varint')


def decode_pb_fields(buf: bytes) -> list[tuple[int, int, object]]:
    pos = 0
    out = []
    while pos < len(buf):
        tag, pos = _read_varint(buf, pos)
        field = tag >> 3
        wt = tag & 7
        if wt == 0:
            v, pos = _read_varint(buf, pos)
            out.append((field, wt, v))
        elif wt == 1:
            v = struct.unpack_from('<d', buf, pos)[0]
            pos += 8
            out.append((field, wt, v))
        elif wt == 2:
            ln, pos = _read_varint(buf, pos)
            out.append((field, wt, buf[pos:pos + ln]))
            pos += ln
        elif wt == 5:
            v = struct.unpack_from('<f', buf, pos)[0]
            pos += 4
            out.append((field, wt, v))
        else:
            raise ValueError(f'Unsupported protobuf wire type {wt}')
    return out


# Wire types of gyroflow.proto (telemetry-parser): 0 varint, 1 double, 2 string or message, 5 float
HEADER_WIRE = {1: 2, 2: 2}
CAMERA_WIRE = {1: 2, 2: 2, 3: 2, 4: 2, 5: 2, 6: 2, 7: 0, 8: 0, 9: 0, 10: 0, 11: 5, 12: 2, 13: 2, 14: 2, 15: 2, 16: 2}
CLIP_WIRE = {1: 0, 2: 0, 3: 1, 4: 5, 5: 5, 6: 5, 7: 0, 8: 0, 9: 2, 10: 5, 11: 1, 12: 0}


def check_header(buf: bytes) -> None:
    """Gyroflow drops the first message when one field of the header has a type other than in gyroflow.proto."""
    def check(data: bytes, wire: dict[int, int], name: str) -> dict[int, object]:
        out = {}
        for field, wt, value in decode_pb_fields(data):
            if wire.get(field) != wt:
                raise ValueError(f'{name} field {field} has wire type {wt}, gyroflow.proto has {wire.get(field)}')
            out[field] = value
        return out
    header = check(buf, HEADER_WIRE, 'Header')
    camera = check(header.get(1, b''), CAMERA_WIRE, 'CameraMetadata')
    clip = check(header.get(2, b''), CLIP_WIRE, 'ClipMetadata')
    missing = [f'CameraMetadata {f}' for f in (1, 2, 5, 6, 7, 8, 9, 10) if f not in camera]
    missing += [f'ClipMetadata {f}' for f in (1, 2, 3, 4, 5, 6, 8, 11) if f not in clip]
    if missing:
        raise ValueError('header without ' + ', '.join(missing))


def verify_mov_file(path: Path) -> dict:
    raw = path.read_bytes()
    pos = 0
    boxes = []
    moovs = []
    free_boxes = []

    while pos + 8 <= len(raw):
        sz = struct.unpack_from('>I', raw, pos)[0]
        btype = raw[pos + 4:pos + 8].decode('latin1')
        hdr = 8
        if sz == 1:
            sz = struct.unpack_from('>Q', raw, pos + 8)[0]
            hdr = 16
        elif sz == 0:
            sz = len(raw) - pos
        if sz < hdr or pos + sz > len(raw):
            raise ValueError(f'Corrupt box {btype!r} at {pos} size={sz}')
        boxes.append({'type': btype, 'offset': pos, 'size': sz})
        if btype == 'moov':
            moovs.append((pos, sz, raw[pos + hdr:pos + sz]))
        elif btype == 'free':
            free_boxes.append({'offset': pos, 'size': sz})
        pos += sz

    if pos != len(raw):
        raise ValueError(f'Trailing unframed bytes: parsed {pos} / {len(raw)}')

    result = {
        'file': str(path),
        'size': len(raw),
        'top_boxes': boxes,
        'moov_count': len(moovs),
        'free_boxes': free_boxes,
        'has_gyroflow_track': False,
        'frames_decoded': 0,
        'imu_samples_decoded': 0,
        'header': None,
        'first_frame': None,
        'last_frame': None,
    }

    # Locate GyroflowTelemetry track in 2nd moov
    for _, _, mdata in moovs[1:]:
        if b'GyroflowTelemetry' not in mdata:
            continue
        result['has_gyroflow_track'] = True
        # Find co64 and stsz inside mdata
        co64_idx = mdata.find(b'co64')
        stsz_idx = mdata.find(b'stsz')
        if co64_idx < 4 or stsz_idx < 4:
            raise ValueError('GyroflowTelemetry moov missing stsz/co64')
        sample_sz, sample_cnt = struct.unpack_from('>II', mdata, stsz_idx + 8)
        chunk_off = struct.unpack_from('>Q', mdata, co64_idx + 12)
        if sample_sz != 512:
            raise ValueError(f'Expected 512 B samples, got {sample_sz}')
        data_off = chunk_off[0]

        for k in range(sample_cnt):
            pkt = raw[data_off + k * 512: data_off + (k + 1) * 512]
            if len(pkt) != 512:
                raise ValueError(f'Short telemetry sample {k}')
            fields = decode_pb_fields(pkt)
            fdict: dict[int, list] = {}
            for fn, _, fv in fields:
                fdict.setdefault(fn, []).append(fv)
            if fdict.get(1, [b''])[0] != b'GyroflowProtobuf':
                raise ValueError(f'Frame {k} bad magic')
            if k == 0 and 3 in fdict:
                check_header(fdict[3][0])
                hdr_f = dict((fn, fv) for fn, _, fv in decode_pb_fields(fdict[3][0]))
                cam_f = dict((fn, fv) for fn, _, fv in decode_pb_fields(hdr_f[1]))
                vid_f = dict((fn, fv) for fn, _, fv in decode_pb_fields(hdr_f[2]))
                result['header'] = {
                    'brand': cam_f.get(1, b'').decode('ascii', 'replace'),
                    'model': cam_f.get(2, b'').decode('ascii', 'replace'),
                    'firmware': cam_f.get(4, b'').decode('ascii', 'replace'),
                    'lens': cam_f.get(6, b'').decode('ascii', 'replace'),
                    'width': vid_f.get(1),
                    'height': vid_f.get(2),
                    'fps': round(float(vid_f.get(4, 0.0)), 3),
                    'readout_us': vid_f.get(11),
                    'imu_orientation': cam_f.get(13, b'').decode('ascii', 'replace'),
                    'pixel_pitch_nm': [cam_f.get(7), cam_f.get(8)],
                    'sensor_size': [cam_f.get(9), cam_f.get(10)],
                }
            fmeta_raw = fdict[4][0]
            fm_fields = decode_pb_fields(fmeta_raw)
            fm_start = fm_end = fm_exp = None
            fm_idx = None
            fm_focal = None
            imus = []
            for fn, _, fv in fm_fields:
                if fn == 1:
                    fm_start = fv
                elif fn == 2:
                    fm_end = fv
                elif fn == 3:
                    fm_idx = fv
                elif fn == 5:
                    fm_exp = fv
                elif fn == 16:
                    lf = dict((a, b) for a, _, b in decode_pb_fields(fv))
                    fm_focal = lf.get(2)
                elif fn == 17:
                    im = dict((a, b) for a, _, b in decode_pb_fields(fv))
                    imus.append({
                        'ts': im.get(1),
                        'gyro': (im.get(2, 0.0), im.get(3, 0.0), im.get(4, 0.0)),
                        'accel': (im.get(5, 0.0), im.get(6, 0.0), im.get(7, 0.0)),
                    })
            result['frames_decoded'] += 1
            result['imu_samples_decoded'] += len(imus)
            summary = {
                'frame_idx': fm_idx,
                'start_us': fm_start,
                'end_us': fm_end,
                'exposure_us': fm_exp,
                'focal_mm': round(float(fm_focal), 3) if fm_focal is not None else None,
                'imu_count': len(imus),
                'imu_samples': imus,
            }
            if k == 0:
                result['first_frame'] = summary
            result['last_frame'] = summary

    return result


def calibrate_ibis_from_gy(gy: dict, focal_mm: float) -> dict:
    """Solve best IBIS Hall sign, scale_xy, roll_udeg_per_lsb, and phase_us
    using mean-centered OLS (immune to unknown gyro DC bias even without a
    stationary pre-roll) across IBIS-ON samples."""
    imu = gy['imu']
    ibis = [r for r in gy['ibis'] if r['bvr_active']]
    if len(imu) < 40 or len(ibis) < 40:
        raise ValueError('Need >= 40 IMU samples and >= 40 IBIS-active Hall samples')

    best_phase = 0
    best_total_err = float('inf')
    best_params = {}

    for phase_us in range(-10000, 10001, 1000):
        # Collect paired (w_body_raw, w_ibis_unit) samples
        pairs: list[tuple[tuple[float, float, float], tuple[float, float, float]]] = []
        for r in imu:
            w_u = eval_ibis_rate_deg_s(
                ibis, r['ts_us'], focal_mm,
                scale_xy=1.0, roll_udeg_per_lsb=1.0,
                phase_us=phase_us, signs=(1, 1, 1),
            )
            if w_u is None:
                continue
            wb = tuple(r['gyro'][j] * GYRO_DEG_PER_LSB * AXIS_SIGNS[j] for j in range(3))
            pairs.append((wb, w_u))

        if len(pairs) < 20:
            continue

        # Mean-centered OLS with intercept: wb_j = alpha_j * wu_j + bias_j
        n_p = len(pairs)
        alphas = []
        errs = []
        for j in range(3):
            mb = sum(wb[j] for wb, _ in pairs) / n_p
            mu = sum(wu[j] for _, wu in pairs) / n_p
            num = sum((wb[j] - mb) * (wu[j] - mu) for wb, wu in pairs)
            den = sum((wu[j] - mu) ** 2 for _, wu in pairs)
            alpha = (num / den) if den > 1e-9 else 0.0
            intercept = mb - alpha * mu
            err = sum((wb[j] - (alpha * wu[j] + intercept)) ** 2 for wb, wu in pairs) / n_p
            alphas.append(alpha)
            errs.append(math.sqrt(err))

        total_err = errs[0] + errs[1] + errs[2]
        if total_err < best_total_err:
            best_total_err = total_err
            best_phase = phase_us
            sx = 1 if alphas[0] >= 0 else -1
            sy = 1 if alphas[1] >= 0 else -1
            sr = 1 if alphas[2] >= 0 else -1
            scale_xy = 0.5 * (abs(alphas[0]) + abs(alphas[1]))
            best_params = {
                'pairs_used': n_p,
                'phase_us': best_phase,
                'sign_x': sx,
                'sign_y': sy,
                'sign_r': sr,
                'scale_xy': round(scale_xy, 4),
                'scale_xy_q16': int(round(scale_xy * 65536)),
                'roll_udeg_per_lsb': round(abs(alphas[2]), 2),
                'rmse_deg_s': [round(e, 4) for e in errs],
            }

    return best_params


def cmd_inspect(args: argparse.Namespace) -> int:
    gy = parse_gy_file(Path(args.gy))
    imu, meta, ibis = gy['imu'], gy['meta'], gy['ibis']
    bias = estimate_bias(imu)
    imu_rate = 0.0
    if len(imu) >= 2:
        dur = (imu[-1]['ts_us'] - imu[0]['ts_us']) * 1e-6
        if dur > 0:
            imu_rate = (len(imu) - 1) / dur
    ibis_rate = 0.0
    if len(ibis) >= 2:
        dur = (ibis[-1]['ts_us'] - ibis[0]['ts_us']) * 1e-6
        if dur > 0:
            ibis_rate = (len(ibis) - 1) / dur
    bvr_on = sum(1 for r in ibis if r['bvr_active'])
    lvr_on = sum(1 for r in ibis if r['lvr_active'])
    ro_vals = [m['readout_us'] for m in meta if 2000 <= m['readout_us'] <= 18000]
    out = {
        'file': str(args.gy),
        'bytes': gy['bytes'],
        'imu_count': len(imu),
        'imu_rate_hz': round(imu_rate, 2),
        'gyro_bias_raw': bias,
        'meta_count': len(meta),
        'readout_us_median': sorted(ro_vals)[len(ro_vals) // 2] if ro_vals else 0,
        'ibis_count': len(ibis),
        'ibis_rate_hz': round(ibis_rate, 2),
        'ibis_bvr_active': bvr_on,
        'ibis_lvr_active': lvr_on,
        'clip': gy['clip'],
    }
    print(json.dumps(out, indent=2))
    return 0


def cmd_gcsv(args: argparse.Namespace) -> int:
    gy = parse_gy_file(Path(args.gy))
    imu, ibis = gy['imu'], gy['ibis']
    if not imu:
        raise SystemExit('No IMU samples in ~GY')
    bias = estimate_bias(imu)
    t0 = imu[0]['ts_us']
    signs = tuple(int(x) for x in args.ibis_signs.split(','))
    lines = [
        'GYROFLOW IMU LOG',
        'version,1.3',
        'id,NIKON_Z8_PC',
        'orientation,XYZ',
        'tscale,0.000001',
        'gscale,0.0000174532925',
        'ascale,0.000101971621',
        't,gx,gy,gz,ax,ay,az',
    ]
    ibis_applied = 0
    for r in imu:
        f_mm = args.focal_mm
        if r['focal_num'] > 0 and r['focal_den'] > 0:
            f_mm = (r['focal_num'] / r['focal_den']) * 1.08
        wb = [(r['gyro'][j] - bias[j]) * GYRO_DEG_PER_LSB * AXIS_SIGNS[j] for j in range(3)]
        if args.ibis_synergy and ibis:
            wi = eval_ibis_rate_deg_s(
                ibis, r['ts_us'], f_mm,
                scale_xy=args.ibis_scale,
                roll_udeg_per_lsb=args.ibis_roll_udeg,
                phase_us=args.ibis_phase_us,
                signs=signs,
                allow_lvr=args.allow_lvr,
            )
            if wi is not None:
                wb = [wb[j] - wi[j] for j in range(3)]
                ibis_applied += 1
        ac = [r['accel'][j] * ACC_MPS2_PER_LSB * AXIS_SIGNS[j] for j in range(3)]
        g_milli = [int(round(v * 1000.0)) for v in wb]
        a_milli = [int(round(v * 1000.0)) for v in ac]
        lines.append(
            f"{r['ts_us'] - t0},{g_milli[0]},{g_milli[1]},{g_milli[2]},"
            f"{a_milli[0]},{a_milli[1]},{a_milli[2]}"
        )
    Path(args.output).write_text('\n'.join(lines) + '\n', encoding='utf-8')
    print(json.dumps({'output': args.output, 'samples': len(imu), 'ibis_applied': ibis_applied}))
    return 0


def cmd_verify_mov(args: argparse.Namespace) -> int:
    res = verify_mov_file(Path(args.mov))
    # Strip verbose per-frame sample arrays for CLI display unless --full
    if not args.full:
        for key in ('first_frame', 'last_frame'):
            if res[key] and 'imu_samples' in res[key]:
                res[key] = dict(res[key])
                res[key]['imu_samples'] = res[key]['imu_samples'][:2]
    print(json.dumps(res, indent=2))
    return 0


def _enc_varint(v: int) -> bytes:
    out = bytearray()
    while True:
        b = v & 0x7F
        v >>= 7
        if v:
            out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def _pb_tag(field: int, wt: int) -> bytes:
    return _enc_varint((field << 3) | wt)


def _pb_u64(field: int, v: int) -> bytes:
    return _pb_tag(field, 0) + _enc_varint(v)


def _pb_f32(field: int, v: float) -> bytes:
    return _pb_tag(field, 5) + struct.pack('<f', v)


def _pb_f64(field: int, v: float) -> bytes:
    return _pb_tag(field, 1) + struct.pack('<d', v)


def _pb_bytes(field: int, data: bytes) -> bytes:
    return _pb_tag(field, 2) + _enc_varint(len(data)) + data


def _pb_str(field: int, text: str) -> bytes:
    return _pb_bytes(field, text.encode('utf-8'))


def _parse_front_mov_info(raw: bytes) -> dict:
    """Parse original front moov (mvhd, video trak, NCTG tags) and detect duplicates."""
    pos = 0
    moov_count = 0
    info = {
        'orig_end': len(raw),
        'vw': 0,
        'vh': 0,
        'vid_ts': 60000,
        'vid_dur': 0,
        'vid_delta': 1000,
        'nframes': 0,
        't_us': 16667,
        'next_track_id': 2,
        'focal_mm': 54.0,
        'exp_us': 0,
        'lens_name': 'NIKKOR Z',
        'already_embedded': False,
    }

    def scan_nctg(buf: bytes) -> None:
        # 1. Real Nikon Z8 NCTG 8-byte header format: 01 10 <tag:u16> <typ:u16> <cnt:u16> <payload>
        i = 0
        n = len(buf)
        while True:
            i = buf.find(b'\x01\x10', i)
            if i < 0 or i + 10 > n:
                break
            tag, typ, cnt = struct.unpack_from('>HHH', buf, i + 2)
            off = i + 8
            if tag == 0x920A and typ == 5 and cnt >= 1 and off + 8 <= n:
                num, den = struct.unpack_from('>II', buf, off)
                if num > 0 and den > 0:
                    f_mm = (num / den) * 1.08
                    if 5.0 <= f_mm <= 2000.0:
                        info['focal_mm'] = f_mm
            elif tag == 0x829A and typ == 5 and cnt >= 1 and off + 8 <= n:
                num, den = struct.unpack_from('>II', buf, off)
                if num > 0 and den > 0:
                    eus = int(round((num / den) * 1e6))
                    if 1 <= eus <= 1000000:
                        info['exp_us'] = eus
            elif tag == 0xA434 and typ == 2 and cnt > 0 and off < n:
                val = buf[off: min(n, off + cnt)]
                txt = val.split(b'\x00', 1)[0].decode('ascii', 'replace').strip()
                if txt:
                    info['lens_name'] = txt
            i += 2
        # 2. Legacy 12-byte NCTG tag fallback
        idx = buf.find(b'NCTG')
        if idx < 0:
            return
        p = idx + 4
        while p + 12 <= n:
            tag, dtype, sz = struct.unpack_from('>III', buf, p)
            if tag == 0 or sz > 4096 or p + 12 + sz > n:
                break
            val = buf[p + 12: p + 12 + sz]
            if tag == 0x0013 and sz >= 8 and info['exp_us'] == 0:
                num, den = struct.unpack_from('>II', val, 0)
                if num > 0 and den > 0:
                    info['exp_us'] = int(round((num / den) * 1e6))
            elif tag == 0x0015 and sz >= 8 and info['focal_mm'] == 54.0:
                num, den = struct.unpack_from('>II', val, 0)
                if num > 0 and den > 0:
                    info['focal_mm'] = (num / den) * 1.08
            elif tag == 0x0018 and dtype == 1 and sz > 1 and info['lens_name'] == 'NIKKOR Z':
                info['lens_name'] = val.split(b'\x00', 1)[0].decode('ascii', 'replace')
            p += 12 + sz

    def iter_children(buf: bytes):
        off = 0
        while off + 8 <= len(buf):
            sz = struct.unpack_from('>I', buf, off)[0]
            bt = buf[off + 4:off + 8].decode('latin1')
            hl = 8
            if sz == 1 and off + 16 <= len(buf):
                sz = struct.unpack_from('>Q', buf, off + 8)[0]
                hl = 16
            elif sz == 0:
                sz = len(buf) - off
            if sz < hl or off + sz > len(buf):
                break
            yield bt, buf[off + hl:off + sz]
            off += sz

    def parse_trak(tbody: bytes) -> None:
        is_vide = False
        w = h = ts = dur = nframes = delta = 0
        for bt, body in iter_children(tbody):
            if bt == 'tkhd' and len(body) >= 84:
                ver = body[0]
                wo = 88 if ver == 1 else 76
                if wo + 8 <= len(body):
                    w = struct.unpack_from('>I', body, wo)[0] >> 16
                    h = struct.unpack_from('>I', body, wo + 4)[0] >> 16
            elif bt == 'mdia':
                for mt, mbody in iter_children(body):
                    if mt == 'mdhd' and len(mbody) >= 24:
                        ver = mbody[0]
                        if ver == 1 and len(mbody) >= 32:
                            ts = struct.unpack_from('>I', mbody, 20)[0]
                            dur = struct.unpack_from('>Q', mbody, 24)[0]
                        else:
                            ts = struct.unpack_from('>I', mbody, 12)[0]
                            dur = struct.unpack_from('>I', mbody, 16)[0]
                    elif mt == 'hdlr' and len(mbody) >= 12:
                        if mbody[8:12] == b'vide':
                            is_vide = True
                    elif mt == 'minf':
                        for it, ibody in iter_children(mbody):
                            if it == 'stbl':
                                for st, sbody in iter_children(ibody):
                                    if st == 'stts' and len(sbody) >= 16:
                                        cnt, dlt = struct.unpack_from('>II', sbody, 8)
                                        if dlt > 0:
                                            delta = dlt
                                        if nframes == 0:
                                            nframes = cnt
                                    elif st == 'stsz' and len(sbody) >= 12:
                                        scnt = struct.unpack_from('>I', sbody, 8)[0]
                                        if scnt > 0:
                                            nframes = scnt
        if is_vide and nframes > 0 and ts > 0:
            info['vw'] = w
            info['vh'] = h
            info['vid_ts'] = ts
            info['vid_dur'] = dur if dur > 0 else nframes * max(delta, 1)
            info['vid_delta'] = delta if delta > 0 else max(1, info['vid_dur'] // nframes)
            info['nframes'] = nframes
            info['t_us'] = int(round((info['vid_delta'] * 1_000_000.0) / ts))

    while pos + 8 <= len(raw):
        sz = struct.unpack_from('>I', raw, pos)[0]
        bt = raw[pos + 4:pos + 8].decode('latin1')
        hl = 8
        if sz == 1:
            sz = struct.unpack_from('>Q', raw, pos + 8)[0]
            hl = 16
        elif sz == 0:
            sz = len(raw) - pos
        if sz < hl or pos + sz > len(raw):
            raise ValueError(f'Corrupt box {bt!r} at {pos}')
        body = raw[pos + hl:pos + sz]
        if bt == 'moov':
            if moov_count > 0 and b'GyroflowTelemetry' in body:
                info['already_embedded'] = True
            elif moov_count == 0:
                for ct, cbody in iter_children(body):
                    if ct == 'mvhd' and len(cbody) >= 100:
                        ver = cbody[0]
                        no = 108 if ver == 1 else 96
                        if no + 4 <= len(cbody):
                            info['next_track_id'] = max(2, struct.unpack_from('>I', cbody, no)[0])
                    elif ct == 'trak':
                        parse_trak(cbody)
                scan_nctg(body)
            moov_count += 1
        elif bt in ('NCDT', 'NCTG'):
            scan_nctg(body)
        pos += sz

    if info['nframes'] == 0 or info['vw'] == 0:
        raise ValueError('Failed to parse video track from front moov')
    return info


def _build_second_moov_bytes(info: dict, data_abs_offset: int) -> bytes:
    def box(tag: bytes, payload: bytes) -> bytes:
        return struct.pack('>I', 8 + len(payload)) + tag + payload

    stsd = box(b'stsd', struct.pack('>II', 0, 1) + struct.pack('>I4s6sH', 16, b'gpmd', b'\x00' * 6, 1))
    stts = box(b'stts', struct.pack('>IIII', 0, 1, info['nframes'], info['vid_delta']))
    stsc = box(b'stsc', struct.pack('>IIIII', 0, 1, 1, info['nframes'], 1))
    stsz = box(b'stsz', struct.pack('>III', 0, 512, info['nframes']))
    co64 = box(b'co64', struct.pack('>IIQ', 0, 1, data_abs_offset))
    stbl = box(b'stbl', stsd + stts + stsc + stsz + co64)
    nmhd = box(b'nmhd', struct.pack('>I', 0))
    dref = box(b'dref', struct.pack('>II', 0, 1) + box(b'url ', struct.pack('>I', 1)))
    dinf = box(b'dinf', dref)
    minf = box(b'minf', nmhd + dinf + stbl)
    mdhd = box(b'mdhd', struct.pack('>IIIIII', 0, 0, 0, info['vid_ts'], info['vid_dur'], 0))
    hdlr = box(b'hdlr', struct.pack('>II4s12s', 0, 0, b'meta', b'\x00' * 12) + b'GyroflowTelemetry\x00')
    mdia = box(b'mdia', mdhd + hdlr + minf)
    tkhd_body = (
        struct.pack('>IIIIII8sHHHH', 3, 0, 0, info['next_track_id'], 0, info['vid_dur'], b'\x00' * 8, 0, 0, 0, 0)
        + struct.pack('>9I', 0x00010000, 0, 0, 0, 0x00010000, 0, 0, 0, 0x40000000)
        + struct.pack('>II', 0, 0)
    )
    tkhd = box(b'tkhd', tkhd_body)
    trak = box(b'trak', tkhd + mdia)
    mvhd_body = (
        struct.pack('>IIIIIIH10s', 0, 0, 0, info['vid_ts'], info['vid_dur'], 0x00010000, 0x0100, b'\x00' * 10)
        + struct.pack('>9I', 0x00010000, 0, 0, 0, 0x00010000, 0, 0, 0, 0x40000000)
        + b'\x00' * 24
        + struct.pack('>I', info['next_track_id'] + 1)
    )
    mvhd = box(b'mvhd', mvhd_body)
    return box(b'moov', mvhd + trak)


def _pad_pb_512(msg: bytes) -> bytes:
    if len(msg) > 512:
        raise ValueError(f'GyroflowProtobuf packet overflow ({len(msg)} > 512 B)')
    rem = 512 - len(msg)
    if rem == 0:
        return msg
    if rem < 3:
        raise ValueError(f'GyroflowProtobuf packet unpaddable remainder ({rem} B)')
    if rem == 131:
        return msg + _pb_bytes(100, b'\x00' * 124) + _pb_bytes(100, b'\x00')
    pad_len = rem - 4 if rem >= 132 else rem - 3
    out = msg + _pb_bytes(100, b'\x00' * pad_len)
    if len(out) != 512:
        raise ValueError(f'Internal padding length mismatch: {len(out)}')
    return out


def embed_mov_offline(
    mov_path: Path,
    gy_path: Path,
    out_path: Path,
    *,
    ibis_synergy: bool = False,
    ibis_scale: float = 1.0,
    ibis_roll_udeg: float = 61.0,
    ibis_phase_us: int = 0,
    ibis_signs: tuple[int, int, int] = (1, 1, 1),
    allow_lvr: bool = False,
    open_mseq: int = 0,
) -> dict:
    raw = mov_path.read_bytes()
    info = _parse_front_mov_info(raw)
    if info['already_embedded']:
        raise ValueError(f'{mov_path} already contains a GyroflowTelemetry track')

    gy = parse_gy_file(gy_path)
    imu, meta, ibis = gy['imu'], gy['meta'], gy['ibis']
    if not imu:
        raise ValueError('No IMU records in ~GY')
    bias = estimate_bias(imu)

    # Deduplicate meta records by frame_ts_us (matching EL1)
    uniq_meta: list[dict] = []
    for m in meta:
        if not uniq_meta or m['frame_ts_us'] != uniq_meta[-1]['frame_ts_us']:
            uniq_meta.append(m)

    # Anchor frame 0 (matches EL1 open_mseq + 3 rule)
    if open_mseq == 0 and gy['clip']:
        open_mseq = gy['clip']['open_mseq']
    anchor_idx = 0
    if open_mseq > 0:
        target = open_mseq + 3
        for idx, m in enumerate(uniq_meta):
            if m['mseq'] == target:
                anchor_idx = idx
                break
    else:
        for idx, m in enumerate(uniq_meta):
            if m['rec_flags'] != 0:
                anchor_idx = idx + 3 if (idx + 3 + info['nframes'] <= len(uniq_meta)) else idx
                break
    if anchor_idx + info['nframes'] > len(uniq_meta):
        raise ValueError(f'Not enough unique meta frames in ~GY ({len(uniq_meta) - anchor_idx} < {info["nframes"]})')

    raw_best_ts = uniq_meta[anchor_idx]['frame_ts_us']
    t_us = info['t_us']
    use_ibis = ibis_synergy and any(r['bvr_active'] for r in ibis)

    # Build 512 B GyroflowProtobuf frames
    packets = bytearray()
    imu_idx = 0
    imu_used = 0
    ibis_applied = 0
    samp_lo_next: int | None = None

    for k in range(info['nframes']):
        m = uniq_meta[anchor_idx + k]
        r_us = m['readout_us'] if 2000 <= m['readout_us'] <= 18000 else 14300
        exp_us_k = info['exp_us'] if info['exp_us'] > 0 else 8000

        cap_k = (m['frame_ts_us'] - raw_best_ts) - t_us + ANCHOR_C_US + (r_us // 2) - (exp_us_k // 2)
        start_k = cap_k + (exp_us_k // 2) - (r_us // 2)
        end_k = start_k + r_us
        hi_axis = cap_k + (t_us // 2)
        lo_axis = samp_lo_next if samp_lo_next is not None else (cap_k - (t_us // 2))

        hdr_pb = b''
        if k == 0:
            cam_pb = (
                _pb_str(1, 'Nikon') + _pb_str(2, 'NIKON Z 8') + _pb_str(4, 'Ver.03.11-EL1')
                + _pb_str(5, 'NIKON') + _pb_str(6, info['lens_name'])
                + _pb_u64(7, 4350) + _pb_u64(8, 4350) + _pb_u64(9, 8256) + _pb_u64(10, 4644)
                + _pb_str(13, 'XYZ')
            )
            vid_pb = (
                _pb_u64(1, info['vw']) + _pb_u64(2, info['vh'])
                + _pb_f64(3, float(info['nframes'] * t_us))
                + _pb_f32(4, 1_000_000.0 / t_us) + _pb_f32(5, 1_000_000.0 / t_us) + _pb_f32(6, 1_000_000.0 / t_us)
                + _pb_u64(8, 201) + _pb_f64(11, float(r_us)) + _pb_u64(12, 0)
            )
            hdr_pb = _pb_bytes(1, cam_pb) + _pb_bytes(2, vid_pb)

        fixed_outer = 20 + (len(hdr_pb) + 3 if k == 0 else 0) + 3 + 4
        fmeta_budget = 512 - fixed_outer

        focal_k = info['focal_mm']
        # Peek nearest live focal in window
        best_fd = 1 << 62
        scan_j = imu_idx
        while scan_j < len(imu):
            ts_ax = imu[scan_j]['ts_us'] - raw_best_ts
            if ts_ax >= hi_axis:
                break
            if ts_ax >= lo_axis and imu[scan_j]['focal_num'] > 0 and imu[scan_j]['focal_den'] > 0:
                d = abs(ts_ax - cap_k)
                if d < best_fd:
                    best_fd = d
                    focal_k = (imu[scan_j]['focal_num'] / imu[scan_j]['focal_den']) * 1.08
            scan_j += 1

        fmeta = bytearray()
        fmeta += _pb_f64(1, float(start_k))
        fmeta += _pb_f64(2, float(end_k))
        fmeta += _pb_u64(3, k + 1)
        if exp_us_k > 0:
            fmeta += _pb_f64(5, float(exp_us_k))
        fmeta += _pb_bytes(16, _pb_f32(2, float(focal_k)))

        last_ax = lo_axis
        consumed_any = False
        found_next = False
        while imu_idx < len(imu):
            sr = imu[imu_idx]
            ts_ax = sr['ts_us'] - raw_best_ts
            if ts_ax < lo_axis:
                imu_idx += 1
                continue
            if ts_ax >= hi_axis:
                samp_lo_next = ts_ax
                found_next = True
                break
            wb = [(sr['gyro'][j] - bias[j]) * GYRO_DEG_PER_LSB * AXIS_SIGNS[j] for j in range(3)]
            if use_ibis:
                wi = eval_ibis_rate_deg_s(
                    ibis, sr['ts_us'], focal_k,
                    scale_xy=ibis_scale, roll_udeg_per_lsb=ibis_roll_udeg,
                    phase_us=ibis_phase_us, signs=ibis_signs, allow_lvr=allow_lvr,
                )
                if wi is not None:
                    wb = [wb[j] - wi[j] for j in range(3)]
                    ibis_applied += 1
            ac = [sr['accel'][j] * ACC_MPS2_PER_LSB * AXIS_SIGNS[j] for j in range(3)]
            ipb = (
                _pb_f64(1, float(ts_ax))
                + _pb_f32(2, wb[0]) + _pb_f32(3, wb[1]) + _pb_f32(4, wb[2])
                + _pb_f32(5, ac[0]) + _pb_f32(6, ac[1]) + _pb_f32(7, ac[2])
            )
            entry = _pb_bytes(17, ipb)
            if len(fmeta) + len(entry) <= fmeta_budget:
                fmeta += entry
            imu_used += 1
            last_ax = ts_ax
            consumed_any = True
            imu_idx += 1

        if not found_next and consumed_any:
            samp_lo_next = last_ax + 1

        outer = _pb_str(1, 'GyroflowProtobuf') + _pb_u64(2, 1)
        if k == 0:
            outer += _pb_bytes(3, hdr_pb)
        outer += _pb_bytes(4, bytes(fmeta))
        packets += _pad_pb_512(outer)

    mdat_hdr = struct.pack('>I4sQ', 1, b'mdat', 16 + len(packets))
    moov2 = _build_second_moov_bytes(info, len(raw) + 16)
    out_path.write_bytes(raw + mdat_hdr + bytes(packets) + moov2)

    verified = verify_mov_file(out_path)
    return {
        'output': str(out_path),
        'orig_size': len(raw),
        'final_size': out_path.stat().st_size,
        'nframes': info['nframes'],
        'imu_used': imu_used,
        'ibis_applied': ibis_applied,
        'verified_frames': verified['frames_decoded'],
        'verified_imu': verified['imu_samples_decoded'],
    }


def cmd_embed(args: argparse.Namespace) -> int:
    signs = tuple(int(x) for x in args.ibis_signs.split(','))
    res = embed_mov_offline(
        Path(args.mov), Path(args.gy), Path(args.output),
        ibis_synergy=args.ibis_synergy,
        ibis_scale=args.ibis_scale,
        ibis_roll_udeg=args.ibis_roll_udeg,
        ibis_phase_us=args.ibis_phase_us,
        ibis_signs=signs,
        allow_lvr=args.allow_lvr,
        open_mseq=args.open_mseq,
    )
    print(json.dumps(res, indent=2))
    return 0


def cmd_calibrate_ibis(args: argparse.Namespace) -> int:
    gy = parse_gy_file(Path(args.gy))
    res = calibrate_ibis_from_gy(gy, args.focal_mm)
    print(json.dumps(res, indent=2))
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description='Nikon Z8 Pure-EL1 Gyroflow & IBIS Synergy Tool')
    sub = ap.add_subparsers(dest='cmd', required=True)

    p_ins = sub.add_parser('inspect', help='Inspect ~GY telemetry stream')
    p_ins.add_argument('gy', help='Path to .~GY file')
    p_ins.set_defaults(func=cmd_inspect)

    p_ver = sub.add_parser('verify-mov', help='Verify MOV trailer & GyroflowProtobuf frames')
    p_ver.add_argument('mov', help='Path to .MOV file')
    p_ver.add_argument('--full', action='store_true', help='Include all decoded IMU samples')
    p_ver.set_defaults(func=cmd_verify_mov)

    p_csv = sub.add_parser('gcsv', help='Export Gyroflow v1.3 .gcsv sidecar')
    p_csv.add_argument('gy', help='Path to .~GY file')
    p_csv.add_argument('-o', '--output', required=True, help='Output .gcsv path')
    p_csv.add_argument('--focal-mm', type=float, default=54.0)
    p_csv.add_argument('--ibis-synergy', action='store_true')
    p_csv.add_argument('--ibis-scale', type=float, default=1.0)
    p_csv.add_argument('--ibis-roll-udeg', type=float, default=61.0)
    p_csv.add_argument('--ibis-phase-us', type=int, default=0)
    p_csv.add_argument('--ibis-signs', default='1,1,1')
    p_csv.add_argument('--allow-lvr', action='store_true')
    p_csv.set_defaults(func=cmd_gcsv)

    p_emb = sub.add_parser('embed', help='Offline MOV tail embedder (Phase 1 & Phase 2 IBIS synergy)')
    p_emb.add_argument('mov', help='Input original .MOV path')
    p_emb.add_argument('gy', help='Input .~GY stream path')
    p_emb.add_argument('-o', '--output', required=True, help='Output embedded .MOV path')
    p_emb.add_argument('--ibis-synergy', action='store_true')
    p_emb.add_argument('--ibis-scale', type=float, default=1.0)
    p_emb.add_argument('--ibis-roll-udeg', type=float, default=61.0)
    p_emb.add_argument('--ibis-phase-us', type=int, default=0)
    p_emb.add_argument('--ibis-signs', default='1,1,1')
    p_emb.add_argument('--allow-lvr', action='store_true')
    p_emb.add_argument('--open-mseq', type=int, default=0, help='Default: from the ~GY file')
    p_emb.set_defaults(func=cmd_embed)

    p_cal = sub.add_parser('calibrate-ibis', help='Solve IBIS Hall scale/signs/phase from ~GY')
    p_cal.add_argument('gy', help='Path to .~GY file')
    p_cal.add_argument('--focal-mm', type=float, default=50.0)
    p_cal.set_defaults(func=cmd_calibrate_ibis)

    args = ap.parse_args(argv)
    return args.func(args)


if __name__ == '__main__':
    sys.exit(main())
