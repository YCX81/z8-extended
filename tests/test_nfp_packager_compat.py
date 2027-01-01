# SPDX-License-Identifier: GPL-3.0-only
"""Comprehensive tests for NFP-compatible CLI packager and macOS non-fork bridge."""
from __future__ import annotations

import ast
import hashlib
import io
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest.mock import patch

REPO_ROOT = Path(__file__).resolve().parents[1]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

import verify as z8_verify
from compat.nfp import packager, relocate_nfp
from compat.nfp.macos import nfp_app_bridge
from core.pipeline import builder
from core.pipeline.registry import build_plan, load_nfp_manifest

PACKAGER_PY = REPO_ROOT / 'compat/nfp/packager.py'
BRIDGE_PY = REPO_ROOT / 'compat/nfp/macos/nfp_app_bridge.py'
MACOS_DIR = REPO_ROOT / 'compat/nfp/macos'

PRIVATE_HOST_RE = re.compile(r'win' + r'-lab')


def _create_mock_upstream_nfp(root: Path, *, tag: str = 'v0.5.2', commit: str = 'b01d1a6') -> Path:
    """Create a minimal synthetic upstream NFP directory (no real upstream code)."""
    (root / 'resources').mkdir(parents=True, exist_ok=True)
    catalog = {
        'schema': 2,
        'features': [
            {
                'id': fid,
                'name': {'en': title, 'zh-Hans': zh},
                'summary': {'en': f'Synthetic summary for {fid}'},
                'camera_entry': {'en': 'Menu'},
                'includes': [{'en': 'item'}],
                'limits': [],
                'docs': [{'title': {'en': 'Doc'}, 'path': f'docs/{fid}.md'}],
            }
            for fid, title, zh in (
                ('video-recording', 'Video Recording', '视频录制'),
                ('log-colour', 'Log Colour', 'Log 色彩'),
                ('still-photo-tools', 'Photo Tools', '照片工具'),
                ('raw-precapture', 'RAW Pre-capture', 'RAW 预拍摄'),
            )
        ],
    }
    (root / 'resources/gui-catalog.json').write_text(json.dumps(catalog, indent=2), encoding='utf-8')
    (root / 'features.py').write_text(
        "FEATURES = ('video-recording', 'log-colour', 'still-photo-tools', 'raw-precapture')\n",
        encoding='utf-8',
    )
    (root / 'release-manifest.json').write_text(
        json.dumps({'schema': 2, 'tag': tag, 'source_commit': commit, 'files': {}}, indent=2),
        encoding='utf-8',
    )
    return root


def _create_mock_nfp_toolkit(root: Path, *, tag: str = 'v0.5.2') -> Path:
    """Create a minimal synthetic extracted NFP release toolkit with one prebuilt unit."""
    _create_mock_upstream_nfp(root, tag=tag)
    (root / 'patches').mkdir(parents=True, exist_ok=True)
    unit = b'\x00\x01\x02\x03'
    (root / 'resources' / 'mock-unit.bin').write_bytes(unit)
    compiled = {
        'schema': 1,
        'units': {
            'mock-unit': {
                'bytes': len(unit),
                'sha256': hashlib.sha256(unit).hexdigest(),
                'symbols': {},
            },
        },
    }
    (root / 'resources' / 'compiled.json').write_text(
        json.dumps(compiled, indent=2), encoding='utf-8',
    )
    return root


def _mock_toolkit_compiled_sha256(toolkit: Path) -> str:
    return hashlib.sha256((toolkit / 'resources/compiled.json').read_bytes()).hexdigest()


def _create_mock_upstream_app(parent: Path) -> Path:
    """Create a minimal synthetic upstream macOS .app bundle for attach testing."""
    app = parent / 'Z8 Patch Builder.app'
    toolkit = app / 'Contents/Resources/toolkit'
    (app / 'Contents/MacOS').mkdir(parents=True, exist_ok=True)
    toolkit.mkdir(parents=True, exist_ok=True)

    patch_txt = '#!/usr/bin/env python3\nprint("upstream-mock-patch")\n'
    verify_txt = '#!/usr/bin/env python3\nprint("upstream-mock-verify")\n'
    (toolkit / 'patch.py').write_text(patch_txt, encoding='utf-8')
    (toolkit / 'verify.py').write_text(verify_txt, encoding='utf-8')

    def _entry(path: Path) -> dict:
        raw = path.read_bytes()
        return {'bytes': len(raw), 'sha256': hashlib.sha256(raw).hexdigest()}

    manifest = {
        'schema': 2,
        'tag': 'v0.5.2',
        'source_commit': 'b01d1a6',
        'files': {
            'patch.py': _entry(toolkit / 'patch.py'),
            'verify.py': _entry(toolkit / 'verify.py'),
        },
    }
    (toolkit / 'release-manifest.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
    return app


class PackagerCliTests(unittest.TestCase):
    def _run_py(self, script: Path, *args: str) -> subprocess.CompletedProcess:
        return subprocess.run(
            [sys.executable, '-B', str(script), *args],
            cwd=str(REPO_ROOT),
            capture_output=True,
            text=True,
            check=False,
        )

    def test_list_and_catalog_json_pure(self):
        r_list = self._run_py(PACKAGER_PY, '--list')
        self.assertEqual(r_list.returncode, 0, r_list.stderr)
        self.assertIn('core-no-lut', r_list.stdout)
        self.assertIn('usb-diag', r_list.stdout)
        self.assertIn('default OFF', r_list.stdout)
        self.assertIn('About NFP', r_list.stdout)

        r_json = self._run_py(PACKAGER_PY, '--catalog-json')
        self.assertEqual(r_json.returncode, 0, r_json.stderr)
        data = json.loads(r_json.stdout)
        self.assertEqual(data['schema'], 'z8-extended.packager-catalog/v1')
        self.assertIn('full', data['profiles'])
        self.assertIn('core-no-lut', data['profiles'])
        self.assertIn('bird-only', data['profiles'])
        self.assertIsNone(data['upstream_nfp'])

        # Must dynamically match compat/nfp/manifest.json (never hardcoded)
        man = load_nfp_manifest()
        self.assertEqual(data['compat_nfp_adapter']['upstream_tag'], man['upstream']['tag'])
        self.assertEqual(data['compat_nfp_adapter']['upstream_commit'], man['upstream']['commit'])
        self.assertTrue(data['compat_nfp_adapter']['about_nfp_omitted'])

        # Verify optional toggles include lut-3d and bird-af (default ON) and usb-diag (default OFF)
        opts = {o['id']: o for o in data['optional_toggles']}
        self.assertTrue(opts['lut-3d']['default_enabled'])
        self.assertTrue(opts['bird-af']['default_enabled'])
        self.assertFalse(opts['usb-diag']['default_enabled'])

    def test_catalog_json_with_mock_upstream_nfp(self):
        with tempfile.TemporaryDirectory() as td:
            mock_nfp = _create_mock_upstream_nfp(Path(td) / 'mock-nfp')
            r = self._run_py(PACKAGER_PY, '--catalog-json', '--with-nfp', str(mock_nfp))
            self.assertEqual(r.returncode, 0, r.stderr)
            data = json.loads(r.stdout)
            unfp = data['upstream_nfp']
            self.assertIsNotNone(unfp)
            self.assertEqual(unfp['detected_tag'], 'v0.5.2')
            self.assertEqual(unfp['detected_commit'], 'b01d1a6')
            self.assertTrue(unfp['gui_catalog_present'])
            self.assertEqual(
                [fg['id'] for fg in unfp['feature_groups']],
                ['video-recording', 'log-colour', 'still-photo-tools', 'raw-precapture'],
            )
            self.assertEqual(unfp['missing_canonical_groups'], [])
            omitted_ids = [item['id'] for item in unfp['omitted_upstream_items']]
            self.assertIn('about-nfp', omitted_ids)

    def test_dry_run_profiles_and_flags(self):
        # 1. full profile (default: lut-3d ON, usb-diag OFF)
        r_full = self._run_py(PACKAGER_PY, '--patch', '--profile', 'full', '--version', '04.71', '--tag', 'p3', '--dry-run')
        self.assertEqual(r_full.returncode, 0, r_full.stderr)
        d_full = json.loads(r_full.stdout)
        self.assertEqual(d_full['mode'], 'dry-run')
        self.assertTrue(d_full['ok'])
        self.assertEqual(d_full['identity'], '04.71.p3')
        self.assertTrue(d_full['plan']['lut_3d_enabled'])
        self.assertFalse(d_full['plan']['usb_diag_enabled'])
        self.assertFalse(d_full['plan']['compat_nfp_enabled'])
        font = REPO_ROOT / 'third_party/noto-sans-sc/NotoSansSC-wght.ttf'
        self.assertEqual(builder.find_default_font(), font)
        self.assertEqual(d_full['toolchain']['default_cjk_font'], str(font))
        self.assertIn('fontTools', d_full['toolchain']['python']['packages'])
        cmd = d_full['build_command']
        self.assertEqual(cmd[cmd.index('--font') + 1], str(font))

        # 2. core-no-lut profile (lut-3d OFF, usb-diag OFF; verifies default identity 04.71.p3)
        r_core = self._run_py(PACKAGER_PY, '--patch', '--profile', 'core-no-lut', '--skip-fontzh', '--dry-run')
        self.assertEqual(r_core.returncode, 0, r_core.stderr)
        d_core = json.loads(r_core.stdout)
        self.assertTrue(d_core['ok'])
        self.assertEqual(d_core['identity'], '04.71.p3')
        self.assertFalse(d_core['plan']['lut_3d_enabled'])
        self.assertFalse(d_core['plan']['usb_diag_enabled'])
        self.assertFalse(d_core['plan']['font_cjk_enabled'])
        self.assertIn('--skip-fontzh', d_core['build_command'])
        self.assertNotIn('--font', d_core['build_command'])

        # 2b. bird-only profile (bird-af ON, lut-3d OFF, usb-diag OFF)
        r_bird = self._run_py(PACKAGER_PY, '--patch', '--profile', 'bird-only', '--dry-run')
        self.assertEqual(r_bird.returncode, 0, r_bird.stderr)
        d_bird = json.loads(r_bird.stdout)
        self.assertTrue(d_bird['ok'])
        self.assertTrue(d_bird['plan']['bird_af_enabled'])
        self.assertFalse(d_bird['plan']['lut_3d_enabled'])
        self.assertFalse(d_bird['plan']['usb_diag_enabled'])

        # 2c. --with-spaf passthrough (coexists with full + bird-af + lut-3d)
        r_spaf = self._run_py(
            PACKAGER_PY, '--patch', '--profile', 'full',
            '--with-spaf', '/tmp/z8-single-point', '--dry-run',
        )
        self.assertEqual(r_spaf.returncode, 0, r_spaf.stderr)
        d_spaf = json.loads(r_spaf.stdout)
        self.assertTrue(d_spaf['ok'])
        self.assertTrue(d_spaf['spaf']['enabled'])
        self.assertTrue(d_spaf['plan']['compat_spaf_enabled'])
        self.assertIn('--with-spaf', d_spaf['build_command'])

        # 3. full + --disable lut-3d + --enable usb-diag
        r_opt = self._run_py(
            PACKAGER_PY, '--patch', '--profile', 'full',
            '--disable', 'lut-3d', '--enable', 'usb-diag',
            '--output', '/tmp/Z_8_0471.bin', '--dry-run',
        )
        self.assertEqual(r_opt.returncode, 0, r_opt.stderr)
        d_opt = json.loads(r_opt.stdout)
        self.assertTrue(d_opt['ok'])
        self.assertFalse(d_opt['plan']['lut_3d_enabled'])
        self.assertTrue(d_opt['plan']['usb_diag_enabled'])
        self.assertEqual(d_opt['output']['mode'], 'file')
        self.assertEqual(d_opt['output']['package_filename'], 'Z_8_0471.bin')

    def test_dry_run_with_mock_nfp_groups_validation(self):
        with tempfile.TemporaryDirectory() as td:
            mock_nfp = _create_mock_upstream_nfp(Path(td) / 'mock-nfp')

            # All 4 groups default with full profile (3D LUT + Bird AF + full NFP v0.5.2 all coexist!)
            r_all = self._run_py(
                PACKAGER_PY, '--patch', '--profile', 'full',
                '--with-nfp', str(mock_nfp), '--dry-run',
            )
            self.assertEqual(r_all.returncode, 0, r_all.stderr)
            d_all = json.loads(r_all.stdout)
            self.assertTrue(d_all['plan']['compat_nfp_enabled'])
            self.assertTrue(d_all['plan']['lut_3d_enabled'])
            self.assertTrue(d_all['plan']['bird_af_enabled'])
            self.assertFalse(d_all['nfp']['subset_requested'])
            self.assertEqual(d_all['nfp']['groups_requested'], list(packager.NFP_CANONICAL_GROUPS))
            self.assertTrue(d_all['nfp']['about_nfp_omitted'])

            # Partial subset clearly flagged with subset_note
            r_sub = self._run_py(
                PACKAGER_PY, '--patch', '--profile', 'full',
                '--with-nfp', str(mock_nfp),
                '--groups', 'video-recording,log-colour',
                '--dry-run',
            )
            self.assertEqual(r_sub.returncode, 0, r_sub.stderr)
            d_sub = json.loads(r_sub.stdout)
            self.assertTrue(d_sub['nfp']['subset_requested'])
            self.assertIn('subset_note', d_sub['nfp'])

            # Invalid group rejected cleanly
            r_bad = self._run_py(
                PACKAGER_PY, '--patch', '--profile', 'full', '--with-nfp', str(mock_nfp),
                '--groups', 'not-a-real-group', '--dry-run',
            )
            self.assertNotEqual(r_bad.returncode, 0)
            self.assertIn('Unknown NFP feature group', r_bad.stderr)

    def test_dry_run_with_nfp_toolkit_and_conflicts(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            toolkit = _create_mock_nfp_toolkit(root / 'nfp-toolkit' / 'NikonFirmwarePatch-v0.5.2')
            mock_nfp = _create_mock_upstream_nfp(root / 'mock-nfp')
            bundle = root / 'bundle'
            bundle.mkdir()

            mock_compiled_sha = _mock_toolkit_compiled_sha256(toolkit)
            with patch.object(
                relocate_nfp, '_pinned_compiled_json_sha256', return_value=mock_compiled_sha
            ):
                for toolkit_arg in (toolkit, toolkit / 'resources', toolkit.parent):
                    buf = io.StringIO()
                    with redirect_stdout(buf):
                        rc = packager.main([
                            '--patch', '--profile', 'full',
                            '--with-nfp-toolkit', str(toolkit_arg), '--dry-run',
                        ])
                    self.assertEqual(rc, 0)
                    d = json.loads(buf.getvalue())
                    self.assertTrue(d['ok'])
                    self.assertTrue(d['plan']['compat_nfp_enabled'])
                    self.assertTrue(d['nfp']['enabled'])
                    self.assertEqual(d['nfp']['source'], 'toolkit')
                    self.assertEqual(d['nfp']['toolkit_path'], str(toolkit.resolve()))
                    self.assertEqual(
                        d['nfp']['toolkit_resources'], str((toolkit / 'resources').resolve())
                    )
                    self.assertEqual(d['nfp']['upstream_inspection']['detected_tag'], 'v0.5.2')
                    cmd = d['build_command']
                    self.assertIn('--with-nfp-toolkit', cmd)
                    self.assertEqual(
                        cmd[cmd.index('--with-nfp-toolkit') + 1], str(toolkit.resolve())
                    )
                    self.assertNotIn('--with-nfp', cmd)
                    self.assertNotIn('--with-nfp-bundle', cmd)

            # --with-nfp alone must stay in repo mode and never enable toolkit mode.
            r_repo = self._run_py(
                PACKAGER_PY, '--patch', '--profile', 'full',
                '--with-nfp', str(mock_nfp), '--dry-run',
            )
            self.assertEqual(r_repo.returncode, 0, r_repo.stderr)
            d_repo = json.loads(r_repo.stdout)
            self.assertEqual(d_repo['nfp']['source'], 'repo')
            self.assertIsNone(d_repo['nfp']['toolkit_path'])
            self.assertIsNone(d_repo['nfp']['toolkit_resources'])
            self.assertNotIn('--with-nfp-toolkit', d_repo['build_command'])

            # No NFP source => NFP stays disabled.
            r_none = self._run_py(PACKAGER_PY, '--patch', '--profile', 'full', '--dry-run')
            self.assertEqual(r_none.returncode, 0, r_none.stderr)
            d_none = json.loads(r_none.stdout)
            self.assertFalse(d_none['plan']['compat_nfp_enabled'])
            self.assertFalse(d_none['nfp']['enabled'])
            self.assertEqual(d_none['nfp']['source'], 'none')
            self.assertIsNone(d_none['nfp']['toolkit_path'])

            # Toolkit is mutually exclusive with both other NFP sources.
            for extra in (
                ['--with-nfp', str(mock_nfp)],
                ['--with-nfp-bundle', str(bundle)],
            ):
                r_bad = self._run_py(
                    PACKAGER_PY, '--patch', '--profile', 'full',
                    '--with-nfp-toolkit', str(toolkit), *extra, '--dry-run',
                )
                self.assertNotEqual(r_bad.returncode, 0)
                self.assertIn('--with-nfp-toolkit cannot be combined', r_bad.stderr)
                r_build_bad = self._run_py(
                    REPO_ROOT / 'build.py', '--plan',
                    '--with-nfp-toolkit', str(toolkit), *extra,
                )
                self.assertNotEqual(r_build_bad.returncode, 0)
                self.assertIn('--with-nfp-toolkit cannot be combined', r_build_bad.stderr)

            with self.assertRaisesRegex(ValueError, 'cannot be combined'):
                packager.build_packager_plan(with_nfp=mock_nfp, with_nfp_toolkit=toolkit)
            with self.assertRaisesRegex(ValueError, 'cannot be combined'):
                packager.build_packager_plan(with_nfp_bundle=bundle, with_nfp_toolkit=toolkit)
            with self.assertRaises(FileNotFoundError):
                packager.build_packager_plan(with_nfp_toolkit=root / 'missing-toolkit')

    def test_missing_or_modified_bundled_font_never_uses_system_fonts(self):
        with tempfile.TemporaryDirectory() as td:
            missing = Path(td).resolve() / 'missing.ttf'
            custom = missing.with_name('custom.ttf')
            custom.write_bytes(b'custom font fixture')
            with patch.object(builder, 'BUNDLED_CJK_FONT', missing):
                self.assertIsNone(builder.find_default_font())
                self.assertIn(str(missing), builder.check_paths_for_plan(build_plan()))
                self.assertEqual(builder.check_paths_for_plan(build_plan(skip_fontzh=True)), [])
                self.assertEqual(builder.check_paths_for_plan(build_plan(), font_path=custom), [])
                cmd = packager.build_packager_plan(font=custom)['build_command']
                self.assertEqual(cmd[cmd.index('--font') + 1], str(custom))
                missing.write_bytes(b'corrupt font fixture')
                with self.assertRaisesRegex(ValueError, 'SHA-256 mismatch'):
                    builder.cjk_font_digest(missing)

    def test_fonttools_required_for_bundled_font_only(self):
        packages = {'keystone': True, 'capstone': True, 'fontTools': False}
        with patch.object(packager, '_probe_python_modules', return_value=packages), \
             patch.object(packager, '_find_clang_major', return_value={'found': True, 'path': None}), \
             patch.object(packager, '_find_llvm_bin_dir', return_value={'found': True}):
            self.assertFalse(packager.probe_toolchain()['native_build_ready'])
            self.assertTrue(packager.probe_toolchain(skip_fontzh=True)['native_build_ready'])
            self.assertTrue(packager.probe_toolchain(font=Path('custom-static.ttf'))['native_build_ready'])
            packages['fontTools'] = True
            self.assertTrue(packager.probe_toolchain()['native_build_ready'])

    def test_check_stock_and_verify_reject_invalid_files(self):
        with tempfile.TemporaryDirectory() as td:
            bad_bin = Path(td) / 'fake.bin'
            bad_bin.write_bytes(b'not-a-firmware')

            r_stock = self._run_py(PACKAGER_PY, '--check-stock', str(bad_bin))
            self.assertNotEqual(r_stock.returncode, 0)
            self.assertIn('ERROR:', r_stock.stderr)

            r_ver = self._run_py(PACKAGER_PY, '--verify', str(bad_bin))
            self.assertNotEqual(r_ver.returncode, 0)
            self.assertIn('ERROR:', r_ver.stderr)


class MacOSBridgeTests(unittest.TestCase):
    def test_translate_nfp_patch_check_and_build(self):
        cfg = {
            'z8_extended_root': str(REPO_ROOT),
            'upstream_nfp_root': '/tmp/mock-nfp',
            'profile': 'core-no-lut',
            'enable': ['usb-diag'],
            'disable': [],
            'skip_fontzh': True,
            'allow_nfp_superset': False,
        }

        tx_check = nfp_app_bridge.translate_nfp_patch_args(['/tmp/Z_8_0311.bin', '--check'], cfg)
        self.assertEqual(tx_check['action'], 'check')
        self.assertIn('--check-stock', tx_check['packager_cmd'])

        tx_build = nfp_app_bridge.translate_nfp_patch_args(
            [
                '/tmp/Z_8_0311.bin',
                '--features', 'video-recording', 'log-colour', 'still-photo-tools', 'raw-precapture',
                '--version', '04.71', '--tag', 'p3',
                '--output', '/tmp/nfp-out-dir',
            ],
            cfg,
        )
        self.assertEqual(tx_build['action'], 'build')
        self.assertEqual(tx_build['profile'], 'core-no-lut')
        cmd = tx_build['packager_cmd']
        self.assertIn('--nfp-clean-dir', cmd)
        self.assertIn('--profile', cmd)
        self.assertIn('core-no-lut', cmd)
        self.assertIn('--enable', cmd)
        self.assertIn('usb-diag', cmd)
        self.assertIn('--skip-fontzh', cmd)
        self.assertIn('--with-nfp', cmd)

        # Subset rejected when allow_nfp_superset is False
        with self.assertRaises(ValueError):
            nfp_app_bridge.translate_nfp_patch_args(
                [
                    '/tmp/Z_8_0311.bin',
                    '--features', 'video-recording',
                    '--version', '04.71', '--tag', 'p3',
                    '--output', '/tmp/nfp-out-dir',
                ],
                cfg,
            )

        # Subset allowed when allow_nfp_superset is True
        cfg_super = dict(cfg, allow_nfp_superset=True)
        tx_super = nfp_app_bridge.translate_nfp_patch_args(
            [
                '/tmp/Z_8_0311.bin',
                '--features', 'video-recording',
                '--version', '04.71', '--tag', 'p3',
                '--output', '/tmp/nfp-out-dir',
            ],
            cfg_super,
        )
        self.assertIn('--allow-nfp-superset', tx_super['packager_cmd'])

    def test_translate_nfp_verify(self):
        cfg = {'z8_extended_root': str(REPO_ROOT)}
        tx = nfp_app_bridge.translate_nfp_verify_args(
            [
                '/tmp/Z_8_0311.bin', '/tmp/out/Z_8_0471.bin',
                '--features', 'video-recording', 'log-colour', 'still-photo-tools', 'raw-precapture',
                '--version', '04.71', '--tag', 'p3',
            ],
            cfg,
        )
        self.assertEqual(tx['action'], 'verify')
        self.assertIn('--check-stock', tx['stock_cmd'])
        self.assertIn('--verify', tx['verify_cmd'])
        self.assertIn('04.71', tx['verify_cmd'])
        self.assertIn('p3', tx['verify_cmd'])

    def test_toolchain_probe_cli(self):
        proc = subprocess.run(
            [sys.executable, '-B', str(BRIDGE_PY), '--probe-toolchain'],
            cwd=str(REPO_ROOT),
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        data = json.loads(proc.stdout)
        self.assertEqual(data['schema'], 'z8-extended.macos-bridge-toolchain/v1')
        self.assertIn('python', data)
        self.assertIn('clang_21', data)
        self.assertIn('llvm_bin', data)
        self.assertIn('native_build_ready', data)
        self.assertIn('container_fallbacks', data)

    def test_attach_to_mock_upstream_app_preserves_original_and_updates_manifest(self):
        with tempfile.TemporaryDirectory() as td:
            base = Path(td)
            src_app = _create_mock_upstream_app(base / 'src')
            orig_patch = (src_app / 'Contents/Resources/toolkit/patch.py').read_bytes()
            orig_manifest = (src_app / 'Contents/Resources/toolkit/release-manifest.json').read_bytes()

            out_dir = base / 'out'
            res = nfp_app_bridge.attach_to_upstream_nfp_app(
                source_app=src_app,
                output_dir=out_dir,
                z8_extended_root=REPO_ROOT,
                profile='core-no-lut',
                enable=['usb-diag'],
                skip_fontzh=True,
                sign_adhoc=False,
            )
            self.assertEqual(res['status'], 'ATTACHED')
            self.assertTrue(res['original_untouched'])

            # Original app bundle must be byte-for-byte untouched
            self.assertEqual((src_app / 'Contents/Resources/toolkit/patch.py').read_bytes(), orig_patch)
            self.assertEqual((src_app / 'Contents/Resources/toolkit/release-manifest.json').read_bytes(), orig_manifest)

            # Bridged copy checks
            dst_app = Path(res['bridged_app'])
            self.assertTrue(dst_app.is_dir())
            self.assertTrue((dst_app / 'Contents/Resources/z8_extended/nfp_app_bridge.py').is_file())
            cfg = json.loads((dst_app / 'Contents/Resources/z8_extended/bridge_config.json').read_text(encoding='utf-8'))
            self.assertEqual(cfg['profile'], 'core-no-lut')
            self.assertEqual(cfg['enable'], ['usb-diag'])
            self.assertTrue(cfg['skip_fontzh'])

            # Every file inside toolkit/ must match updated release-manifest.json (zero unlisted files)
            toolkit = dst_app / 'Contents/Resources/toolkit'
            man = json.loads((toolkit / 'release-manifest.json').read_text(encoding='utf-8'))
            toolkit_files = sorted(
                p.relative_to(toolkit).as_posix()
                for p in toolkit.rglob('*')
                if p.is_file() and p.name != 'release-manifest.json'
            )
            self.assertEqual(toolkit_files, ['patch.py', 'verify.py'])
            for rel in toolkit_files:
                raw = (toolkit / rel).read_bytes()
                self.assertEqual(man['files'][rel]['bytes'], len(raw))
                self.assertEqual(man['files'][rel]['sha256'], hashlib.sha256(raw).hexdigest())


class NonForkAndHygieneTests(unittest.TestCase):
    def test_toolkit_resolver_validation_and_explicit_only_wiring(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            toolkit = _create_mock_nfp_toolkit(root / 'nfp-toolkit' / 'NikonFirmwarePatch-v0.5.2')
            mock_compiled_sha = _mock_toolkit_compiled_sha256(toolkit)
            with patch.object(
                relocate_nfp, '_pinned_compiled_json_sha256', return_value=mock_compiled_sha
            ):
                got_root, got_resources = relocate_nfp.resolve_nfp_toolkit(toolkit)
                self.assertEqual(got_root, toolkit.resolve())
                self.assertEqual(got_resources, (toolkit / 'resources').resolve())
                self.assertEqual(relocate_nfp.resolve_nfp_toolkit(toolkit / 'resources')[0], toolkit.resolve())
                self.assertEqual(relocate_nfp.resolve_nfp_toolkit(toolkit.parent)[0], toolkit.resolve())

                # The compiled.json pin replaces the forgeable release-manifest tag check:
                # a wrong tag is accepted when compiled.json matches the reviewed pin.
                bad_tag = _create_mock_nfp_toolkit(
                    root / 'other' / 'NikonFirmwarePatch-v0.5.3', tag='v0.5.3'
                )
                self.assertEqual(relocate_nfp.resolve_nfp_toolkit(bad_tag)[0], bad_tag.resolve())

                missing_bin = _create_mock_nfp_toolkit(root / 'missing-bin' / 'toolkit')
                (missing_bin / 'resources' / 'mock-unit.bin').unlink()
                with self.assertRaisesRegex(ValueError, 'missing 1 prebuilt unit'):
                    relocate_nfp.resolve_nfp_toolkit(missing_bin)

                # A self-consistent toolkit (unit binary and compiled.json both rewritten)
                # must still be rejected because compiled.json no longer matches the pin.
                tampered = _create_mock_nfp_toolkit(root / 'tampered' / 'toolkit')
                new_unit = b'\x09\x08\x07\x06'
                (tampered / 'resources' / 'mock-unit.bin').write_bytes(new_unit)
                compiled_path = tampered / 'resources' / 'compiled.json'
                compiled = json.loads(compiled_path.read_text(encoding='utf-8'))
                compiled['units']['mock-unit']['bytes'] = len(new_unit)
                compiled['units']['mock-unit']['sha256'] = hashlib.sha256(new_unit).hexdigest()
                compiled_path.write_text(json.dumps(compiled, indent=2), encoding='utf-8')
                with self.assertRaisesRegex(ValueError, r'compiled\.json SHA-256 mismatch'):
                    relocate_nfp.resolve_nfp_toolkit(tampered)

            with patch.object(relocate_nfp, '_run_relocate') as run:
                with patch.object(relocate_nfp, 'resolve_nfp_toolkit') as resolve:
                    relocate_nfp.build_relocated_bundle(
                        root / 'repo', root / 'stock', root / 'out'
                    )
                    run.assert_called_once_with()
                    resolve.assert_not_called()
                    self.assertIsNone(relocate_nfp.TOOLKIT_RESOURCES)

            with patch.object(
                relocate_nfp, '_pinned_compiled_json_sha256', return_value=mock_compiled_sha
            ), patch.object(relocate_nfp, '_run_relocate') as run:
                relocate_nfp.build_relocated_bundle(
                    toolkit, root / 'stock', root / 'out', toolkit=toolkit
                )
                run.assert_called_once_with()
                self.assertEqual(
                    relocate_nfp.TOOLKIT_RESOURCES, (toolkit / 'resources').resolve()
                )

    def test_zero_vendored_upstream_nfp_files_in_macos_dir(self):
        forbidden_names = {
            'Z8PatchBuilder',
            'Z8PatchBuilderTests',
            'gui-catalog.json',
            'combinations.json',
            'compiled.json',
            'precapture.json',
            'runtime.json',
            'Localizable.xcstrings',
            'build_app.py',
            'sync_strings.py',
            'make_dmg_background.swift',
            'z8opengate',
            'z8prores',
            'z8heif',
            'z8area',
            'z8pixelshift',
            'z8precapture',
            'z8log',
        }
        for dirpath, dirnames, filenames in os.walk(MACOS_DIR):
            for name in list(dirnames) + list(filenames):
                self.assertNotIn(
                    name,
                    forbidden_names,
                    f'Unexpected upstream NFP artifact vendored in compat/nfp/macos/: {Path(dirpath, name)}',
                )
            self.assertNotIn('.build', dirnames, 'Swift .build scratch directory must not exist inside repo')

    def test_spdx_headers_syntax_and_no_personal_paths(self):
        owned_files = [
            PACKAGER_PY,
            BRIDGE_PY,
            MACOS_DIR / 'build_macos_app.sh',
            MACOS_DIR / 'README.md',
            MACOS_DIR / 'README.zh-CN.md',
            MACOS_DIR / 'Z8ExtendedPackager/Package.swift',
            Path(__file__).resolve(),
        ]
        swift_sources = sorted((MACOS_DIR / 'Z8ExtendedPackager/Sources').rglob('*.swift'))
        self.assertGreaterEqual(len(swift_sources), 4)
        owned_files.extend(swift_sources)

        for path in owned_files:
            self.assertTrue(path.is_file(), f'Expected file missing: {path}')
            text = path.read_text(encoding='utf-8')
            self.assertIn('SPDX-License-Identifier: GPL-3.0-only', text[:400], f'Missing GPL-3.0-only SPDX header in {path}')
            self.assertIsNone(z8_verify.PERSONAL_PATH_RE.search(text), f'Personal path leaked in {path}')
            self.assertIsNone(PRIVATE_HOST_RE.search(text), f'Private host reference leaked in {path}')
            if path.suffix == '.py':
                ast.parse(text, filename=str(path))


if __name__ == '__main__':
    unittest.main()
