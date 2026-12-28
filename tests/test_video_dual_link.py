# SPDX-License-Identifier: GPL-3.0-only
"""modules/video-dual-card: selection, stock sites, entries, and the font banks behind which it used to live."""
from __future__ import annotations

import importlib.util
import json
import subprocess
import sys
import unittest

import core.pipeline.builder as builder
from arm64_asm import CODE, assemble, branch_target, run
from core.pipeline.registry import (
    NFP_V052_UNRELOCATED_BANKS,
    REPO_ROOT,
    audit_bank_overlaps,
    build_plan,
    collect_banks,
    load_registry,
)
from core.pipeline.zone import load_manifests

MID = 'video-dual-card'
ASM = REPO_ROOT / 'modules/video-dual-card/vdc_hooks.S'
# (site, stock instruction, kind, entry)
SITES = (
    (0x40728304, 'd1e51594', 'BL', 'z8_vdc_hook_reg_ops'),
    (0x4071F7D8, 'ba250094', 'BL', 'z8_vdc_hook_prepare'),
    (0x4072986C, 'ffc301d1', 'B', 'z8_vdc_hook_finalize'),
)
REGISTER, PREPARE, FINALIZE_BODY = 0x40CA1A48, 0x40728EC0, 0x40729870
FILE_OPS = tuple(f'z8_vdc_bm_{n}' for n in ('open', 'close', 'read', 'write', 'seek', 'flush'))


class VideoDualLinkTests(unittest.TestCase):
    def test_registry_profiles_and_optional_toggle(self) -> None:
        mod = load_registry()['modules'][MID]
        self.assertTrue(mod['optional'])
        self.assertTrue(mod['default_enabled'])
        self.assertNotIn('stub_source', mod)
        for profile, options, on in (('full', {}, True), ('core-no-lut', {}, True), ('bird-only', {}, False),
                                     ('full', {'disable': [MID]}, False), ('core-no-lut', {'disable': [MID]}, False),
                                     ('bird-only', {'enable': [MID]}, True)):
            with self.subTest(profile=profile, **options):
                plan = build_plan(profile=profile, **options)
                self.assertEqual(MID in plan['enabled_modules'], on)
                self.assertEqual(MID in plan['disabled_modules'], not on)
                self.assertEqual(MID in plan['zone_modules'], on)
                self.assertEqual(ASM in builder.required_paths_for_plan(plan), on)
                self.assertEqual(builder.check_paths_for_plan(plan), [])
                self.assertEqual([b for b in plan['banks'] if b['owner'] == f'module:{MID}'], [])

    def test_font_banks(self) -> None:
        for include_nfp in (False, True):
            for include_spaf in (False, True):
                spans = collect_banks(load_registry(), list(load_registry()['modules']), include_nfp=include_nfp, include_spaf=include_spaf)
                self.assertEqual(audit_bank_overlaps(spans), [])
                by_name = {s.name: (s.owner, s.lo, s.hi) for s in spans}
                self.assertNotIn('video_dual', by_name)
                self.assertEqual(by_name['cjk_ext_2'], ('core', 0x40B8A000, 0x40BFB000))
                self.assertEqual(by_name['reserve_font_b'], ('core', 0x40BFB000, 0x40C00000))
                for gname, glo, ghi in NFP_V052_UNRELOCATED_BANKS:
                    self.assertFalse(0x40B8A000 < ghi and glo < 0x40C00000, gname)

    def test_font_budget(self) -> None:
        def load_py(name: str, rel: str):
            spec = importlib.util.spec_from_file_location(name, REPO_ROOT / rel)
            mod = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(mod)
            return mod

        patch_v68 = load_py('z8ext_patch_v68_test', 'core/font-cjk/patch_v68.py')
        build_hif = load_py('z8ext_build_cjk_hif_test', 'core/font-cjk/build_cjk_hif.py')
        # The font may fill its bank, and the step that writes it may accept no more.
        self.assertEqual(build_hif.MAX_BLOB_2, 0x40BFB000 - 0x40B8A000)
        self.assertEqual(patch_v68.CJK2_MAX, build_hif.MAX_BLOB_2)

    def test_sites(self) -> None:
        hooks = [(int(h['va'], 16), h['stock'], h['kind'], h['handler']) for h in load_manifests(REPO_ROOT)[MID]['hooks']]
        self.assertEqual(hooks, list(SITES))
        words = [int.from_bytes(bytes.fromhex(s), 'little') for _, s, _, _ in SITES]
        self.assertEqual([w >> 26 for w in words[:2]], [0x25, 0x25])        # bl
        self.assertEqual([branch_target(at, w) for (at, *_), w in zip(SITES, words[:2])], [REGISTER, PREPARE])
        self.assertEqual(words[2], 0xD101C3FF)                              # sub sp, sp, #0x70

    def test_entries(self) -> None:
        ours = {n: CODE + 0x10000 + i * 0x1234 for i, n in enumerate((*FILE_OPS, 'z8_vdc_bm_prepare', 'z8_vdc_bm_finalize'))}
        code = assemble(ASM, **ours)
        self.assertEqual(set(code.symbols), {s[3] for s in SITES} | {'z8_vdc_stock_finalize_tramp'})
        back = 0x40ABC000
        # The registration gets our six file functions. x0 is the table on the stack of the caller.
        out = run(code, 'z8_vdc_hook_reg_ops', {30: back})
        self.assertEqual(out.pc, REGISTER)
        self.assertEqual({n: v for n, v in out.x.items() if n != 16}, {i: ours[n] for i, n in enumerate(FILE_OPS, 1)})
        self.assertEqual((out.sp, out.stores, out.loads, out.flags), (0, {}, set(), False))
        for name, target in (('z8_vdc_hook_prepare', 'z8_vdc_bm_prepare'), ('z8_vdc_hook_finalize', 'z8_vdc_bm_finalize')):
            self.assertEqual(run(code, name, {30: back}), (ours[target], {}, 0, {}, set(), False))
        # The stock function continues behind the instruction that the hook replaced.
        out = run(code, 'z8_vdc_stock_finalize_tramp', {30: back})
        self.assertEqual((out.pc, out.sp, set(out.x), out.stores, out.flags), (FINALIZE_BODY, -0x70, {16}, {}, False))
        self.assertEqual(FINALIZE_BODY, SITES[2][0] + 4)

    def test_cli_check_paths_with_video_dual_overrides(self) -> None:
        for extra in (['--profile', 'full', '--disable', MID], ['--profile', 'bird-only', '--enable', MID]):
            res = subprocess.run([sys.executable, '-B', str(REPO_ROOT / 'build.py'), '--check-paths', *extra],
                                 capture_output=True, text=True, check=True)
            self.assertTrue(json.loads(res.stdout)['ok'])


if __name__ == '__main__':
    unittest.main()
