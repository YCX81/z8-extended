# SPDX-License-Identifier: GPL-3.0-only
"""Unit tests for modular registry, profile planning, LUT toggle, and CLI."""
from __future__ import annotations

import ast
import json
import subprocess
import sys
import unittest
from pathlib import Path
from unittest.mock import patch

from core.pipeline.builder import BASE, BIRD_AF_HOOKS, _verify_bird_hooks, check_paths_for_plan
from core.pipeline.registry import REPO_ROOT, audit_bank_overlaps, build_plan, collect_banks, load_registry


class ModuleRegistryTests(unittest.TestCase):
    def test_profiles_valid_and_disjoint(self):
        reg = load_registry()
        self.assertIn('full', reg['profiles'])
        self.assertIn('core-no-lut', reg['profiles'])
        self.assertIn('bird-only', reg['profiles'])

        for prof in reg['profiles']:
            for with_nfp in (False, True):
                plan = build_plan(profile=prof, with_nfp=with_nfp)
                missing = check_paths_for_plan(plan)
                self.assertEqual(missing, [], f'Missing paths for {prof}/nfp={with_nfp}: {missing}')

    def test_lut_toggle_reserves_shared_banks(self):
        p_full = build_plan(profile='full')
        p_nolut = build_plan(profile='full', disable=['lut-3d'])
        p_prof = build_plan(profile='core-no-lut')

        self.assertTrue(p_full['lut_3d_enabled'])
        self.assertFalse(p_nolut['lut_3d_enabled'])
        # The dial still needs the engine even without the LUT browser.
        self.assertEqual(p_nolut['enabled_modules'], [*p_prof['enabled_modules'], 'lut-dial', 'airdrop'])
        reduced = build_plan(profile='full', disable=['lut-3d', 'lut-dial', 'airdrop'])
        self.assertEqual(reduced['enabled_modules'], p_prof['enabled_modules'])
        # Retired banks remain protected independently of selection.
        self.assertEqual(p_full['banks'], p_nolut['banks'])
        for name in ('lut_menu', 'lut_core'):
            self.assertEqual([b['owner'] for b in p_nolut['banks'] if b['name'] == name], ['core'])

    def test_independent_module_selection(self):
        specs = load_registry()['modules']
        self.assertEqual(build_plan(profile='core')['enabled_modules'], [])
        for m, spec in specs.items():
            with self.subTest(module=m):
                self.assertEqual(spec['depends'], ['core'])
                only = build_plan(profile='core', enable=[m], with_nfp=True)
                self.assertEqual(only['enabled_modules'], [m])
                self.assertEqual(only['core_services'], sorted(spec.get('services', [])))
                others = [k for k in specs if k != m]
                off = build_plan(enable=others, disable=[m], with_nfp=True)
                self.assertEqual(off['enabled_modules'], others)
                self.assertEqual(off['disabled_modules'], [m])
                self.assertEqual(off['core_services'], sorted({
                    s for k in others for s in specs[k].get('services', [])}))

    def test_all_banks_strictly_disjoint_with_nfp(self):
        reg = load_registry()
        spans = collect_banks(reg, list(reg['modules']), include_nfp=True)
        self.assertEqual(audit_bank_overlaps(spans), [])
        # Guard hard physical-alias ceiling: .ai_ext must stay strictly <= 0x4097F000
        # so it never collides with NFP v0.50+ writable ap_state page 0x0A0FF7F000.
        ai_ext = [s for s in spans if s.owner == 'core' and s.name == 'ai_ext']
        self.assertEqual(len(ai_ext), 1)
        self.assertLessEqual(ai_ext[0].hi, 0x4097F000)
        # Guard retired .enroll_ux (0x40A06000..0x40A10000) stays absent and all P0/f2 + 9 reserve_* banks exist.
        names = {s.name for s in spans}
        self.assertNotIn('enroll_ux', names)
        self.assertNotIn('hil_lab', names)
        for req_bank in (
            'face_ux', 'fp_f2_menu', 'face_ux_grid', 'face_reid_p0', 'face_ux_font', 'face_ux_p0',
            'reserve_font_a', 'reserve_font_b',
            'reserve_lang_a', 'reserve_lang_b', 'reserve_lang_c',
            'reserve_slot_a', 'reserve_slot_b', 'reserve_slot_c', 'reserve_slot_d',
        ):
            self.assertIn(req_bank, names)
        # Guard NFP v0.5.2 upstream reserved code/data/RAM regions have zero overlapping banks.
        nfp_upstream_guards = (
            ('NFP ap_state',            0x4097F000, 0x40980000),
            ('NFP pixelshift',          0x40990000, 0x409B0000),
            ('NFP Log workspace',       0x40B0E000, 0x40B10000),
            ('NFP Log icon table',      0x40B20000, 0x40B45000),
        )
        for s in spans:
            for gname, glo, ghi in nfp_upstream_guards:
                self.assertFalse(
                    s.lo < ghi and s.hi > glo,
                    f'Bank {s.owner}/{s.name} ({s.lo:#x}..{s.hi:#x}) overlaps {gname} ({glo:#x}..{ghi:#x})',
                )
        # The retired bird_af range is reserved. Workspaces live on the heap.
        self.assertNotIn('bird_memory', names)
        self.assertNotIn('bird_pictures', names)
        by_name = {s.name: s for s in spans}
        self.assertEqual((by_name['bird_af'].lo, by_name['bird_af'].hi), (0x4093E000, 0x40948000))
        self.assertEqual((by_name['ext_menu'].lo, by_name['ext_menu'].hi), (0x401B0000, 0x401E1000))
        self.assertEqual((by_name['auto_hd_aux'].lo, by_name['auto_hd_aux'].hi), (0x401E1000, 0x401E2000))
        self.assertEqual((by_name['cjk_ext_1'].lo, by_name['cjk_ext_1'].hi), (0x408C6000, 0x4093E000))
        self.assertEqual((by_name['cjk_ext_2'].lo, by_name['cjk_ext_2'].hi), (0x40B8A000, 0x40BFB000))

    def test_ai_af_and_face_priority_registered(self):
        reg = load_registry()
        self.assertIn('ai-af', reg['modules'])
        self.assertIn('face-priority', reg['modules'])
        p_full = build_plan(profile='full')
        self.assertIn('ai-af', p_full['enabled_modules'])
        self.assertIn('face-priority', p_full['enabled_modules'])

    def test_usb_diag_optional_default_off(self):
        p_full = build_plan(profile='full')
        p_nolut = build_plan(profile='core-no-lut')
        p_diag = build_plan(profile='full', enable=['usb-diag'])
        self.assertFalse(p_full['usb_diag_enabled'])
        self.assertNotIn('usb-diag', p_full['enabled_modules'])
        self.assertFalse(p_nolut['usb_diag_enabled'])
        self.assertTrue(p_diag['usb_diag_enabled'])
        self.assertIn('usb-diag', p_diag['enabled_modules'])
        self.assertEqual(check_paths_for_plan(p_full), [])
        self.assertEqual(check_paths_for_plan(p_diag), [])

    def test_bird_af_optional_default_on_and_nfp_clean(self):
        for profile in ('full', 'core-no-lut', 'bird-only'):
            on, off = build_plan(profile=profile), build_plan(profile=profile, disable=['bird-af'])
            self.assertTrue(on['bird_af_enabled'])
            self.assertFalse(off['bird_af_enabled'])
            bird_banks = {b['name']: (int(b['lo'], 16), int(b['hi'], 16)) for b in on['banks'] if b['owner'] == 'module:bird-af'}
            self.assertEqual(bird_banks, {})
            self.assertEqual(on['placement']['bird-af'], 'linked')
            self.assertNotIn('bird-af', off['placement'])
            self.assertEqual(on['banks'], off['banks'])
            self.assertEqual(check_paths_for_plan(on), [])
            self.assertEqual(check_paths_for_plan(off), [])

        # Verify builder.py does not reintroduce static z8_bird_memory/z8_bird_pictures ROM symbols
        # and preserves -mstrict-align for all bird-af compilation units.
        builder_src = (REPO_ROOT / 'core/pipeline/builder.py').read_text(encoding='utf-8')
        self.assertNotIn('z8_bird_memory', builder_src)
        self.assertNotIn('z8_bird_pictures', builder_src)
        self.assertNotIn("'-mstrict-align')", builder_src)
        # All Bird objects must use the same soft-float calling convention.
        tree = ast.parse(builder_src)
        flags, = (ast.literal_eval(node.value) for node in ast.walk(tree)
                  if isinstance(node, ast.Assign)
                  and any(isinstance(t, ast.Name) and t.id == 'bird_uflags' for t in node.targets))
        self.assertEqual(flags, ['-Oz', '-mgeneral-regs-only', '-mabi=aapcs-soft',
                                 '-ffp-contract=off', '-fno-math-errno', '-fomit-frame-pointer'])
        self.assertEqual(builder_src.count("'-fomit-frame-pointer'"), 1)
        self.assertIn('live_clang, *bird_uflags, *bird_common', builder_src)

    def test_integer_audit_covers_all_bird_objects(self):
        from core.pipeline.builder import BIRD_AF_UNITS
        import runpy

        units = runpy.run_path(str(Path(__file__).with_name("audit_bird_objects.py")))["UNITS"]

        self.assertCountEqual((Path(name).name for name in BIRD_AF_UNITS),
                              ('bird_' + unit for unit in units))

    def test_bird_hooks_survive_later_overlays(self):
        names = {'z8_bird_hits', 'z8_bird_window', 'z8_bird_lens',
                 'z8_bird_lens_kind', 'z8_bird_lens_place', 'z8_bird_cells_wanted'}
        from core.pipeline.resources import load_resources
        declared = {h['handler'] for h in load_resources()['hooks'] if h['owner'] == 'module:bird-af'}
        self.assertLessEqual(names, declared)
        sites = [(int(h['va'], 16), h['handler']) for h in load_resources()['hooks']
                 if h['owner'] == 'module:bird-af']
        self.assertCountEqual([(va, name) for va, _, name, _ in BIRD_AF_HOOKS], sites)
        hooks = tuple((BASE + 4 * i, *entry[1:]) for i, entry in enumerate(BIRD_AF_HOOKS))
        linked = bytes(range(4 * (len(hooks) + 1)))
        final = bytearray(linked)
        final[-4:] = b'TAIL'
        with patch('core.pipeline.builder.BIRD_AF_HOOKS', hooks):
            _verify_bird_hooks(linked, bytes(final))
            for start, _, name, _ in hooks:
                for offset in range(4):
                    with self.subTest(hook=name, offset=offset):
                        changed = final.copy()
                        changed[start - BASE + offset] ^= 1
                        with self.assertRaisesRegex(ValueError, name):
                            _verify_bird_hooks(linked, bytes(changed))

    def test_bird_only_profile_resolution(self):
        plan = build_plan(profile='bird-only')
        plan_nfp = build_plan(profile='bird-only', with_nfp=True)
        self.assertTrue(plan['bird_af_enabled'])
        self.assertFalse(plan['lut_3d_enabled'])
        self.assertFalse(plan['usb_diag_enabled'])
        self.assertTrue(plan_nfp['bird_af_enabled'])
        self.assertIn('bird-af', plan['enabled_modules'])
        self.assertIn('lut-3d', plan['disabled_modules'])
        self.assertIn('usb-diag', plan['disabled_modules'])
        self.assertEqual(check_paths_for_plan(plan), [])
        self.assertEqual(check_paths_for_plan(plan_nfp), [])

    def test_explicit_hs_rate_without_nfp_is_not_silently_dropped(self):
        result = subprocess.run(
            [sys.executable, '-B', str(REPO_ROOT / 'build.py'), '--profile', 'core',
             '--enable', 'hs-rate', '--plan'], capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('--enable hs-rate requires --with-nfp', result.stderr)

    def test_cli_plan_and_check_paths(self):
        for extra in (
            ['--profile', 'core'],
            ['--profile', 'core', '--enable', 'lut-dial'],
            ['--profile', 'full'],
            ['--profile', 'core-no-lut'],
            ['--profile', 'bird-only'],
            ['--profile', 'full', '--disable', 'lut-3d'],
            ['--profile', 'full', '--disable', 'bird-af'],
            ['--profile', 'full', '--enable', 'usb-diag'],
        ):
            res = subprocess.run(
                [sys.executable, '-B', str(REPO_ROOT / 'build.py'), '--check-paths', *extra],
                capture_output=True, text=True, check=True,
            )
            payload = json.loads(res.stdout)
            self.assertTrue(payload['ok'])


if __name__ == '__main__':
    unittest.main()
