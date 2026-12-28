# SPDX-License-Identifier: GPL-3.0-only
"""Registry, ROM bank disjointness, hook preimage, and layout guard tests for video-dual-card."""
from __future__ import annotations

import importlib.util
import json
import subprocess
import sys
import unittest
from unittest.mock import patch

import core.pipeline.builder as builder
from core.pipeline.registry import (
    NFP_V052_UNRELOCATED_BANKS,
    REPO_ROOT,
    audit_bank_overlaps,
    build_plan,
    collect_banks,
    load_registry,
)


EXPECTED_VDC_HOOKS = (
    (0x40728304, 'd1e51594', 'z8_vdc_hook_reg_ops',  True),
    (0x4071f7d8, 'ba250094', 'z8_vdc_hook_prepare',  True),
    (0x4072986c, 'ffc301d1', 'z8_vdc_hook_finalize', False),
)


class VideoDualLinkTests(unittest.TestCase):
    def test_registry_profiles_and_optional_toggle(self) -> None:
        reg = load_registry()
        self.assertIn('video-dual-card', reg['modules'])
        mod = reg['modules']['video-dual-card']
        self.assertTrue(mod['optional'])
        self.assertTrue(mod['default_enabled'])
        self.assertNotIn('stub_source', mod)

        for profile in ('full', 'core-no-lut'):
            on = build_plan(profile=profile)
            off = build_plan(profile=profile, disable=['video-dual-card'])
            self.assertTrue(on['video_dual_enabled'])
            self.assertIn('video-dual-card', on['enabled_modules'])
            self.assertFalse(off['video_dual_enabled'])
            self.assertIn('video-dual-card', off['disabled_modules'])
            self.assertEqual(builder.check_paths_for_plan(on), [])
            self.assertEqual(builder.check_paths_for_plan(off), [])
            vdc_banks_on = [b for b in on['banks'] if b['owner'] == 'module:video-dual-card']
            vdc_banks_off = [b for b in off['banks'] if b['owner'] == 'module:video-dual-card']
            self.assertEqual(len(vdc_banks_on), 1)
            self.assertEqual(vdc_banks_off, [])

        bird_only = build_plan(profile='bird-only')
        self.assertFalse(bird_only['video_dual_enabled'])
        self.assertIn('video-dual-card', bird_only['disabled_modules'])
        self.assertEqual(builder.check_paths_for_plan(bird_only), [])

        bird_plus_vdc = build_plan(profile='bird-only', enable=['video-dual-card'])
        self.assertTrue(bird_plus_vdc['video_dual_enabled'])
        self.assertIn('video-dual-card', bird_plus_vdc['enabled_modules'])
        self.assertEqual(builder.check_paths_for_plan(bird_plus_vdc), [])

    def test_video_dual_bank_bounds_and_disjointness(self) -> None:
        reg = load_registry()
        for include_nfp in (False, True):
            for include_spaf in (False, True):
                spans = collect_banks(
                    reg,
                    list(reg['modules']),
                    include_nfp=include_nfp,
                    include_spaf=include_spaf,
                )
                self.assertEqual(audit_bank_overlaps(spans), [])
                vdc = [s for s in spans if s.owner == 'module:video-dual-card' and s.name == 'video_dual']
                self.assertEqual(len(vdc), 1)
                self.assertEqual((vdc[0].lo, vdc[0].hi), (0x40BFB000, 0x40C00000))
                self.assertEqual(vdc[0].size, 0x5000)

                for gname, glo, ghi in NFP_V052_UNRELOCATED_BANKS:
                    self.assertFalse(
                        vdc[0].lo < ghi and vdc[0].hi > glo,
                        f'video_dual overlaps NFP v0.5.2 {gname} ({glo:#x}..{ghi:#x})',
                    )

        # Verify core reserve_font_b and cjk_ext_2 remain intact and contiguous below video_dual
        plan_full = build_plan(profile='full', with_nfp=True, with_spaf=True)
        by_name = {b['name']: (b['owner'], int(b['lo'], 16), int(b['hi'], 16)) for b in plan_full['banks']}
        self.assertEqual(by_name['cjk_ext_2'], ('core', 0x40B8A000, 0x40BF6000))
        self.assertEqual(by_name['reserve_font_b'], ('core', 0x40BF6000, 0x40BFB000))
        self.assertEqual(by_name['video_dual'], ('module:video-dual-card', 0x40BFB000, 0x40C00000))

    def test_cjk2_budget_and_patch_v68_ceiling(self) -> None:
        def load_py(name: str, rel: str):
            spec = importlib.util.spec_from_file_location(name, REPO_ROOT / rel)
            mod = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(mod)
            return mod

        patch_v68 = load_py('z8ext_patch_v68_test', 'core/font-cjk/patch_v68.py')
        build_hif = load_py('z8ext_build_cjk_hif_test', 'core/font-cjk/build_cjk_hif.py')
        self.assertEqual(patch_v68.CJK2_MAX, 0x40BF6000 - 0x40B8A000)
        self.assertEqual(build_hif.MAX_BLOB_2, 0x40BFB000 - 0x40B8A000)
        self.assertIn('局', build_hif.EXTRA_PRIORITY_HAN)
        self.assertIn('匹', build_hif.EXTRA_PRIORITY_HAN)

    def test_vdc_hooks_constants_and_preimages(self) -> None:
        self.assertTrue(hasattr(builder, 'VDC_HOOKS'), 'builder.VDC_HOOKS missing')
        self.assertEqual(builder.VDC_HOOKS, EXPECTED_VDC_HOOKS)

    def test_vdc_layout_guard_detects_post_link_corruption(self) -> None:
        self.assertTrue(hasattr(builder, '_verify_vdc_layout'), 'builder._verify_vdc_layout missing')
        synth_hooks = (
            (builder.BASE + 8,  'd1e51594', 'z8_vdc_hook_reg_ops',  True),
            (builder.BASE + 12, 'ba250094', 'z8_vdc_hook_prepare',  True),
            (builder.BASE + 16, 'ffc301d1', 'z8_vdc_hook_finalize', False),
        )
        with patch.object(builder, 'VDC_HOOKS', synth_hooks):
            bounds = {'video_dual': (builder.BASE, builder.BASE + 8)}
            linked = bytes(range(24))
            final = bytearray(linked)
            builder._verify_vdc_layout(bounds, linked, bytes(final))

            for va in (builder.BASE, builder.BASE + 7):
                changed = final.copy()
                changed[va - builder.BASE] ^= 1
                with self.assertRaisesRegex(ValueError, 'video_dual'):
                    builder._verify_vdc_layout(bounds, linked, bytes(changed))

            for va, _, name, _ in synth_hooks:
                changed = final.copy()
                changed[va - builder.BASE] ^= 1
                with self.assertRaisesRegex(ValueError, name):
                    builder._verify_vdc_layout(bounds, linked, bytes(changed))

            # Disabled build (no video_dual bank in bounds) must pass silently
            builder._verify_vdc_layout({}, linked, bytes(b'\xff' * 24))

    def test_cli_check_paths_with_video_dual_overrides(self) -> None:
        for extra in (
            ['--profile', 'full'],
            ['--profile', 'core-no-lut'],
            ['--profile', 'bird-only'],
            ['--profile', 'full', '--disable', 'video-dual-card'],
            ['--profile', 'bird-only', '--enable', 'video-dual-card'],
        ):
            res = subprocess.run(
                [sys.executable, '-B', str(REPO_ROOT / 'build.py'), '--check-paths', *extra],
                capture_output=True, text=True, check=True,
            )
            payload = json.loads(res.stdout)
            self.assertTrue(payload['ok'])


if __name__ == '__main__':
    unittest.main()
