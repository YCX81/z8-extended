# SPDX-License-Identifier: GPL-3.0-only
"""Verification tests for modules/mf-confirm."""
from __future__ import annotations

import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from core.pipeline import features, zone
from core.pipeline.resources import areas_for_plan, audit_areas
from core.pipeline.registry import build_plan

REPO_ROOT = Path(__file__).resolve().parent.parent

# FP / SIMD instruction patterns forbidden in Pure-EL1 scalar modules
FP_SIMD_RE = re.compile(r'\b(fadd|fsub|fmul|fdiv|fcmp|fmov|fcvt|scvtf|ucvtf|ld1|st1|movi|dup|uzp|zip|tbl|v[0-9]+\.|[qds][0-9]+)\b')


class MfConfirmModuleTests(unittest.TestCase):
    def test_manifests_valid_and_unique_magics(self):
        manifests = zone.load_manifests(REPO_ROOT)
        self.assertIn('mf-confirm', manifests)
        self.assertNotIn('focus-distance', manifests)
        self.assertEqual(zone.check_manifest(manifests['mf-confirm'], REPO_ROOT / 'modules/mf-confirm'), [])
        self.assertEqual(features.check_all(manifests), [])
        self.assertEqual(manifests['mf-confirm']['config']['magic'], 'ZMF1')
        self.assertEqual(
            manifests['mf-confirm']['exports'],
            [
                'z8_mf_confirm_get_state',
                'z8_mf_confirm_overlay_built',
                'z8_mf_confirm_overlay_poll',
                'z8_mf_confirm_overlay_compose_guide',
                'z8_mf_confirm_overlay_compose_sharp',
            ],
        )
        self.assertEqual(
            manifests['mf-confirm']['absent'],
            {
                'z8_mf_confirm_get_state': 0,
                'z8_mf_confirm_overlay_built': 0,
                'z8_mf_confirm_overlay_poll': 0,
                'z8_mf_confirm_overlay_compose_guide': 0,
                'z8_mf_confirm_overlay_compose_sharp': 0,
            },
        )

    def test_mf_confirm_hook_sites_disjoint_and_valid(self):
        manifests = zone.load_manifests(REPO_ROOT)
        hooks = manifests['mf-confirm']['hooks']
        expected = {
            0x40E107BC: ('2a030035', 'B', 'mf_confirm_thresh_entry'),
            0x40DAC0C8: ('da0e0194', 'BL', 'mf_confirm_admit_entry'),
            0x40DAC0D0: ('d80e0194', 'BL', 'mf_confirm_admit_entry'),
            0x40DAC6A4: ('630d0194', 'BL', 'mf_confirm_admit_entry'),
            0x40380A9C: ('20030014', 'B', 'mf_confirm_plane3_box_entry'),
            0x40E11464: ('c3020094', 'BL', 'mf_confirm_pdaf_entry'),
        }
        self.assertEqual(len(hooks), len(expected))
        for h in hooks:
            va = int(h['va'], 16)
            self.assertIn(va, expected)
            self.assertEqual((h['stock'], h['kind'], h['handler']), expected[va])

        plan = build_plan(profile='full')
        self.assertIn('mf-confirm', plan['zone_modules'])
        self.assertNotIn('focus-distance', plan['zone_modules'])
        self.assertEqual(audit_areas(areas_for_plan(plan)), [])

    def test_compiled_objects_scalar_only_no_fp_simd(self):
        clang = shutil.which('clang-21') or shutil.which('clang')
        objdump = shutil.which('llvm-objdump-21') or shutil.which('llvm-objdump')
        if not clang or not objdump:
            self.skipTest('needs clang and llvm-objdump')

        manifests = zone.load_manifests(REPO_ROOT)
        with tempfile.TemporaryDirectory() as tmp:
            mod_dir = REPO_ROOT / 'modules/mf-confirm'
            m = manifests['mf-confirm']
            for unit in m['units']:
                out = Path(tmp) / zone.unit_object('mf-confirm', unit)
                cmd = zone.compile_command(clang, mod_dir, m, unit, REPO_ROOT / 'core/include', out)
                r = subprocess.run(cmd, capture_output=True, text=True)
                self.assertEqual(r.returncode, 0, f'mf-confirm/{unit}: {r.stderr}')
                self.assertEqual(zone.check_sections(f'mf-confirm/{unit}', zone.object_sections(out.read_bytes())), [])

                dis = subprocess.check_output([objdump, '-d', str(out)], text=True)
                for line in dis.splitlines():
                    if '\t' not in line:
                        continue
                    parts = line.split('\t')
                    if len(parts) < 3:
                        continue
                    insn = ' '.join(parts[2:]).strip()
                    self.assertIsNone(
                        FP_SIMD_RE.search(insn),
                        f'Forbidden FP/SIMD instruction in mf-confirm/{unit}: {insn}',
                    )


if __name__ == '__main__':
    unittest.main()
