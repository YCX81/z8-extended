# SPDX-License-Identifier: GPL-3.0-only
"""Integration tests for Pure-EL1 Gyroflow telemetry & BodyVR IBIS synergy module."""
from __future__ import annotations

import json
import math
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from core.pipeline.builder import check_paths_for_plan
from core.pipeline.registry import REPO_ROOT, build_plan, load_registry

GYRO_HOST_DIR = REPO_ROOT / 'modules/gyroflow/host'
sys.path.insert(0, str(GYRO_HOST_DIR))
import build_gyroflow_el1  # noqa: E402
import z8_gyro_tool  # noqa: E402


def _rms_gyro_from_mov(mov_info: dict) -> float:
    sq = 0.0
    n = 0
    for key in ('first_frame', 'last_frame'):
        fr = mov_info.get(key)
        if not fr:
            continue
        for s in fr['imu_samples']:
            for g in s['gyro']:
                sq += g * g
                n += 1
    return math.sqrt(sq / n) if n else 0.0


def _rms_all_mov_gyro(mov_path: Path) -> float:
    """Decode every frame's gyro samples in a MOV and return overall RMS (deg/s)."""
    raw = mov_path.read_bytes()
    info = z8_gyro_tool.verify_mov_file(mov_path)
    assert info['has_gyroflow_track']
    # Locate 2nd moov co64/stsz to iterate all frames
    pos = 0
    moovs = []
    while pos + 8 <= len(raw):
        sz = int.from_bytes(raw[pos:pos + 4], 'big')
        bt = raw[pos + 4:pos + 8]
        hl = 8
        if sz == 1:
            sz = int.from_bytes(raw[pos + 8:pos + 16], 'big')
            hl = 16
        if bt == b'moov':
            moovs.append(raw[pos + hl:pos + sz])
        pos += sz
    mdata = moovs[1]
    co64_idx = mdata.find(b'co64')
    stsz_idx = mdata.find(b'stsz')
    sample_cnt = int.from_bytes(mdata[stsz_idx + 12:stsz_idx + 16], 'big')
    data_off = int.from_bytes(mdata[co64_idx + 12:co64_idx + 20], 'big')

    sq = 0.0
    n = 0
    for k in range(sample_cnt):
        pkt = raw[data_off + k * 512:data_off + (k + 1) * 512]
        fdict: dict[int, list] = {}
        for fn, _, fv in z8_gyro_tool.decode_pb_fields(pkt):
            fdict.setdefault(fn, []).append(fv)
        for fn, _, fv in z8_gyro_tool.decode_pb_fields(fdict[4][0]):
            if fn == 17:
                im = dict((a, b) for a, _, b in z8_gyro_tool.decode_pb_fields(fv))
                for ax in (2, 3, 4):
                    v = float(im.get(ax, 0.0))
                    sq += v * v
                    n += 1
    return math.sqrt(sq / n) if n else 0.0


class GyroflowModuleTests(unittest.TestCase):
    def test_registry_and_build_plan(self):
        reg = load_registry()
        self.assertIn('gyroflow', reg['modules'])
        mod = reg['modules']['gyroflow']
        self.assertTrue(mod['optional'])
        self.assertFalse(mod['default_enabled'])
        self.assertEqual(mod['banks'], [])
        self.assertEqual(mod['license'], 'GPL-3.0-only')

        p_default = build_plan(profile='full')
        self.assertFalse(p_default['gyroflow_enabled'])
        self.assertNotIn('gyroflow', p_default['enabled_modules'])
        self.assertEqual(check_paths_for_plan(p_default), [])

        p_on = build_plan(profile='full', enable=['gyroflow'], with_nfp=True, with_spaf=True)
        self.assertTrue(p_on['gyroflow_enabled'])
        self.assertIn('gyroflow', p_on['enabled_modules'])
        self.assertEqual(check_paths_for_plan(p_on), [])

        res = subprocess.run(
            [sys.executable, '-B', str(REPO_ROOT / 'build.py'),
             '--check-paths', '--profile', 'full', '--enable', 'gyroflow'],
            capture_output=True, text=True, check=True,
        )
        self.assertTrue(json.loads(res.stdout)['ok'])

    def test_c11_el1_and_python_cli_cross_verify(self):
        clang = shutil.which('clang')
        if not clang:
            self.skipTest('clang not available')

        mod_dir = REPO_ROOT / 'modules/gyroflow'
        with tempfile.TemporaryDirectory(prefix='z8_gf_test_') as td_str:
            td = Path(td_str)
            bin_path = td / 'test_gyroflow_host'
            subprocess.run([
                clang, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
                '-DZ8_GF_HOST_TEST',
                f'-I{mod_dir / "include"}',
                str(mod_dir / 'tests/test_gyroflow_host.c'),
                str(mod_dir / 'el1/z8_gyro_ols.c'),
                str(mod_dir / 'el1/z8_gyro_ibis.c'),
                str(mod_dir / 'el1/z8_gyro_stream.c'),
                str(mod_dir / 'el1/z8_gyro_embed.c'),
                '-lm', '-lpthread', '-o', str(bin_path),
            ], check=True)

            # Also verify disabled-module stub compiles cleanly
            subprocess.run([
                clang, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
                f'-I{mod_dir / "include"}',
                '-c', str(mod_dir / 'stub/gyroflow_stub.c'),
                '-o', str(td / 'stub.o'),
            ], check=True)

            # Run C11 test suites and dump generated MOV / ~GY / rollback / GCSV files
            run = subprocess.run(
                [str(bin_path), '--dump-dir', str(td)],
                capture_output=True, text=True, check=True,
            )
            self.assertIn('ALL 7 GYROFLOW PHASE 1 + PHASE 2 SUITES PASSED!', run.stdout)

            # 1. Cross-verify C-generated Phase 1 MOV via Python independent verifier
            p1 = z8_gyro_tool.verify_mov_file(td / 'phase1.MOV')
            self.assertEqual(p1['moov_count'], 2)
            self.assertTrue(p1['has_gyroflow_track'])
            self.assertEqual(p1['frames_decoded'], 30)
            self.assertGreaterEqual(p1['imu_samples_decoded'], 60)
            self.assertEqual(p1['header']['brand'], 'Nikon')
            self.assertEqual(p1['header']['model'], 'NIKON Z 8')
            self.assertEqual(p1['header']['lens'], 'NIKKOR Z 50mm f/1.8 S')
            self.assertEqual(p1['header']['width'], 3840)
            self.assertEqual(p1['header']['height'], 2160)
            self.assertEqual(p1['header']['readout_us'], 14300.0)
            self.assertAlmostEqual(p1['first_frame']['focal_mm'], 54.0, places=2)
            self.assertAlmostEqual(p1['first_frame']['exposure_us'], 8000.0, places=1)

            # 2. Cross-verify C-generated Rollback MOV (neutered 64-bit free box, 1 moov)
            rb = z8_gyro_tool.verify_mov_file(td / 'rollback.MOV')
            self.assertEqual(rb['moov_count'], 1)
            self.assertFalse(rb['has_gyroflow_track'])
            self.assertEqual(len(rb['free_boxes']), 1)
            self.assertGreater(rb['free_boxes'][0]['size'], 24576)
            self.assertEqual((td / 'rollback.z8a').stat().st_size, 272)

            # 3. Cross-verify C-generated Phase 2 IBIS-synergy MOV & ~GY v2 stream
            p2 = z8_gyro_tool.verify_mov_file(td / 'phase2_ibis.MOV')
            self.assertEqual(p2['moov_count'], 2)
            self.assertTrue(p2['has_gyroflow_track'])
            self.assertEqual(p2['frames_decoded'], 30)

            gy2 = z8_gyro_tool.parse_gy_file(td / 'phase2_ibis.~GY')
            self.assertGreaterEqual(len(gy2['imu']), 180)
            self.assertGreaterEqual(len(gy2['ibis']), 300)

            # Compare uncompensated Phase 2 raw body gyro RMS vs C-embedded residual MOV RMS
            bias2 = z8_gyro_tool.estimate_bias(gy2['imu'])
            raw_sq = 0.0
            raw_n = 0
            # Evaluate over active shake portion (second half of ~GY)
            for r in gy2['imu'][len(gy2['imu']) // 2:]:
                for j in range(3):
                    w = (r['gyro'][j] - bias2[j]) * z8_gyro_tool.GYRO_DEG_PER_LSB * z8_gyro_tool.AXIS_SIGNS[j]
                    raw_sq += w * w
                    raw_n += 1
            rms_raw = math.sqrt(raw_sq / raw_n)
            rms_c_p2 = _rms_all_mov_gyro(td / 'phase2_ibis.MOV')
            self.assertGreater(rms_raw, 5.0)
            self.assertLess(rms_c_p2, rms_raw * 0.25)

            # 4. Cross-verify Python offline embedder matches C EL1 Phase 2 embedder closely
            py_p2_mov = td / 'py_phase2_ibis.MOV'
            emb_rep = z8_gyro_tool.embed_mov_offline(
                td / 'phase1_raw.MOV', td / 'phase2_ibis.~GY', py_p2_mov,
                ibis_synergy=True,
            )
            self.assertEqual(emb_rep['verified_frames'], 30)
            self.assertGreaterEqual(emb_rep['ibis_applied'], 60)
            rms_py_p2 = _rms_all_mov_gyro(py_p2_mov)
            self.assertLess(abs(rms_py_p2 - rms_c_p2), 0.35)

            # 5. Cross-verify CLI subcommands: inspect, verify-mov, gcsv, embed, calibrate-ibis
            cli = [sys.executable, '-B', str(GYRO_HOST_DIR / 'z8_gyro_tool.py')]
            out_ins = json.loads(subprocess.check_output(cli + ['inspect', str(td / 'phase2_ibis.~GY')], text=True))
            self.assertGreater(out_ins['ibis_bvr_active'], 200)
            self.assertGreater(out_ins['ibis_rate_hz'], 200.0)

            out_ver = json.loads(subprocess.check_output(cli + ['verify-mov', str(td / 'phase2_ibis.MOV')], text=True))
            self.assertEqual(out_ver['frames_decoded'], 30)

            out_gcsv_path = td / 'py_export.gcsv'
            out_csv = json.loads(subprocess.check_output(
                cli + ['gcsv', str(td / 'phase2_ibis.~GY'), '-o', str(out_gcsv_path),
                       '--focal-mm', '54.0', '--ibis-synergy'],
                text=True,
            ))
            self.assertGreater(out_csv['ibis_applied'], 100)
            self.assertTrue(out_gcsv_path.read_text(encoding='utf-8').startswith('GYROFLOW IMU LOG\n'))

            out_cli_mov = td / 'cli_embed.MOV'
            out_emb = json.loads(subprocess.check_output(
                cli + ['embed', str(td / 'phase1_raw.MOV'), str(td / 'phase2_ibis.~GY'),
                       '-o', str(out_cli_mov), '--ibis-synergy'],
                text=True,
            ))
            self.assertEqual(out_emb['verified_frames'], 30)
            self.assertGreaterEqual(out_emb['ibis_applied'], 60)

            out_cal = json.loads(subprocess.check_output(
                cli + ['calibrate-ibis', str(td / 'phase2_ibis.~GY'), '--focal-mm', '54.0'],
                text=True,
            ))
            self.assertEqual((out_cal['sign_x'], out_cal['sign_y'], out_cal['sign_r']), (1, 1, 1))
            self.assertLessEqual(abs(out_cal['phase_us']), 2000)

            # 6. Verify C-generated N-RAW .gcsv sidecar
            c_gcsv = (td / 'nraw_sidecar.gcsv').read_text(encoding='utf-8')
            self.assertTrue(c_gcsv.startswith('GYROFLOW IMU LOG\n'))
            self.assertGreater(len(c_gcsv.splitlines()), 100)

    def test_calibrate_ibis_exact_recovery_on_100pct_stabilized_clip(self):
        """Synthetic 100%-compensated IBIS clip recovers scale_xy ~= 1.0, roll ~= 61 udeg/LSB, phase ~= 0."""
        f_mm = 50.0
        imu = []
        ibis = []
        dt_i = 1.0 / 300.0
        for k in range(300):
            ts = k * dt_i
            # Exact analytic antiderivatives of w(t) -> zero numerical integration lag
            int_wx = (15.0 / (2.0 * math.pi * 2.3)) * (1.0 - math.cos(2.0 * math.pi * 2.3 * ts))
            int_wy = (12.0 / (2.0 * math.pi * 1.9)) * math.sin(2.0 * math.pi * 1.9 * ts)
            int_wz = (8.0 / (2.0 * math.pi * 1.5)) * (1.0 - math.cos(2.0 * math.pi * 1.5 * ts))
            sx = math.radians(int_wx) * f_mm
            sy = math.radians(int_wy) * f_mm
            sr = int_wz
            ibis.append({
                'seq': k + 1, 'ts_us': int(round(ts * 1e6)) + 100000,
                'hall': (int(round(sx / 0.0625e-3)), int(round(sy / 0.0625e-3)), int(round(sr / 61e-6))),
                'bvr_active': 1, 'lvr_active': 0, 'sub_idx': k % 5, 'dt_ms': 17, 'bvr_gyro': (0, 0, 0),
            })
        for s in range(200):
            ts = s * 0.005
            wx = 15.0 * math.sin(2.0 * math.pi * 2.3 * ts)
            wy = 12.0 * math.cos(2.0 * math.pi * 1.9 * ts)
            wz = 8.0 * math.sin(2.0 * math.pi * 1.5 * ts)
            imu.append({
                'seq': s + 1, 'ts_us': int(round(ts * 1e6)) + 100000,
                'gyro': (
                    int(round(25.0 - wx / z8_gyro_tool.GYRO_DEG_PER_LSB)),
                    int(round(-18.0 + wy / z8_gyro_tool.GYRO_DEG_PER_LSB)),
                    int(round(12.0 - wz / z8_gyro_tool.GYRO_DEG_PER_LSB)),
                ),
                'accel': (0, 0, 16384), 'focal_num': 5000, 'focal_den': 100,
            })
        res = z8_gyro_tool.calibrate_ibis_from_gy({'imu': imu, 'meta': [], 'ibis': ibis}, f_mm)
        self.assertEqual((res['sign_x'], res['sign_y'], res['sign_r']), (1, 1, 1))
        self.assertAlmostEqual(res['scale_xy'], 1.0, delta=0.05)
        self.assertAlmostEqual(res['roll_udeg_per_lsb'], 61.0, delta=2.0)
        self.assertLessEqual(abs(res['phase_us']), 1000)

    def test_aarch64_el1_build_and_high_va_relocation(self):
        if not (shutil.which('clang') and (shutil.which('ld.lld') or Path('/opt/homebrew/bin/ld.lld').exists())):
            self.skipTest('AArch64 clang/ld.lld toolchain not available')
        for load_va in (0x40E00000, 0x0A12000000):
            with tempfile.TemporaryDirectory(prefix='z8_gf_el1_test_') as td_str:
                rep = build_gyroflow_el1.build_el1(Path(td_str), load_va=load_va)
                self.assertTrue(rep['passed'], rep)
                self.assertEqual(rep['isa_violations'], [])
                self.assertEqual(rep['undefined_symbols'], [])
                self.assertEqual(rep['stock_hook_errors'], [])
                self.assertLess(rep['linked']['code_rodata_bytes'], 32768)
                self.assertLess(rep['linked']['bss_bytes'], 4096)


if __name__ == '__main__':
    unittest.main()
