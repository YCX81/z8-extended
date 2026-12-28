# SPDX-License-Identifier: GPL-3.0-only
"""modules/hs-rate: the stock sites and the stock words that the build asserts there.

The build compares the instructions at each site with modules/hs-rate/module.json
and only then writes the branch. The words come from the stock C 3.11 main image
(SHA-256 2b43a31c...).
"""
from __future__ import annotations

import re
import struct
import unittest
from pathlib import Path
from types import SimpleNamespace

from core.pipeline import builder
from core.pipeline.registry import build_plan, load_registry
from core.pipeline.zone import load_manifests

ROOT = Path(__file__).resolve().parents[1]

C40_FRACTION_VA = 0x41174B34
C40_FRACTION_WORD = 0x29402508              # ldp w8, w9, [x8]
C40_FRACTION_RESUME = 0x41174B38            # the instruction after the load
C140_FRACTION_VA = 0x41174A10
C140_FRACTION_WORD = 0x72001C69             # ands w9, w3, #0xff
C140_FRACTION_REPLAY_WORD = 0x29402908      # ldp w8, w10, [x8] at 0x41174A14
C140_FRACTION_RESUME = 0x41174A18           # stp w8, w10, [x4]; b.eq ...
SHUTTER_FLOOR_VA = 0x40EF0248
SHUTTER_FLOOR_WORD = 0x5280150D             # mov w13, #0xa8
SHUTTER_FLOOR_RESUME = 0x40EF024C           # csel w12, w13, w12, eq
AE_DENOM_VA = 0x40ED3108
AE_DENOM_WORD = 0xB87CD908                  # ldr w8, [x8, w28, sxtw #2]
AE_DENOM_RESUME = 0x40ED310C                # add x1, sp, #0x10
EXP_LV_FLOOR_VA = 0x40D8309C
EXP_LV_FLOOR_WORD = 0x1A8B0156              # csel w22, w10, w11, eq
EXP_LV_FLOOR_RESUME = 0x40D830A0
EXP_HS_FLOOR_VA = 0x40D849EC
EXP_HS_FLOOR_WORD = 0xB868D935              # ldr w21, [x9, w8, sxtw #2]
EXP_HS_FLOOR_RESUME = 0x40D849F8
EXP_LV_TV_VA = 0x40D83CBC
EXP_LV_TV_WORD = 0x786DD960                 # ldrh w0, [x11, w13, sxtw #1]
EXP_LV_TV_RESUME = 0x40D83CC0
EXP_PA_CLAMP1_VA = 0x40D77170
EXP_PA_CLAMP1_WORD = 0x7114B11F             # cmp w8, #0x52c
EXP_PA_CLAMP1_RESUME = 0x40D77180
EXP_PA_CLAMP2_VA = 0x40D79A18
EXP_PA_CLAMP2_WORD = 0x7114B11F             # cmp w8, #0x52c
EXP_PA_CLAMP2_RESUME = 0x40D79A28
EXP_PA_FLOOR_VA = 0x40D78278
EXP_PA_FLOOR_WORD = 0xB868D937              # ldr w23, [x9, w8, sxtw #2]
EXP_PA_FLOOR_RESUME = 0x40D7827C
STOCK_POST_LIMIT = 0x40F96584               # the stock post-release count

# (site of the BL, stock 32-bit word), in address order.
POST_LIMIT_CALLS = (
    (0x40F850E4, 0x94004528),
    (0x40F95C4C, 0x9400024E),
    (0x40F96538, 0x94000013),
    (0x40F97EDC, 0x97FFF9AA),
    (0x40F9931C, 0x97FFF49A),
    (0x40F993FC, 0x97FFF462),
)


HANDLERS = {
    'C40_FRACTION': 'z8_hs_rate_c40_fraction', 'C140_FRACTION': 'z8_hs_rate_c140_fraction',
    'SHUTTER_FLOOR': 'z8_hs_rate_shutter_floor', 'AE_DENOM': 'z8_hs_rate_ae_denom_entry',
    'EXP_LV_FLOOR': 'z8_hs_rate_exp_lv_floor', 'EXP_HS_FLOOR': 'z8_hs_rate_exp_hs_floor',
    'EXP_LV_TV': 'z8_hs_rate_exp_lv_tv_entry', 'EXP_PA_CLAMP1': 'z8_hs_rate_exp_pa_clamp1',
    'EXP_PA_CLAMP2': 'z8_hs_rate_exp_pa_clamp2', 'EXP_PA_FLOOR': 'z8_hs_rate_exp_pa_floor_entry',
}


def load_sites():
    """The hooks of module.json and the address each trampoline jumps back to."""
    hooks = load_manifests(ROOT)['hs-rate']['hooks']
    asm = (ROOT / 'modules/hs-rate/src/z8_hs_rate_hooks.S').read_text(encoding='utf-8')
    out = SimpleNamespace(STOCK={})
    for name, handler in HANDLERS.items():
        hook, = (h for h in hooks if h['handler'] == handler)
        body = asm[asm.index(f'\n{handler}:'):asm.index(f'.size {handler},')]
        lo, hi = re.search(r'movz\s+x16, #(0x\w+)\s+movk\s+x16, #(0x\w+), lsl #16.*?\n\s+br\s+x16', body, re.S).groups()
        setattr(out, name + '_VA', int(hook['va'], 16))
        setattr(out, name + '_STOCK', bytes.fromhex(hook['stock'])[:4])
        setattr(out, name + '_RESUME', int(hi, 16) << 16 | int(lo, 16))
        out.STOCK[name] = bytes.fromhex(hook['stock'])
        assert hook['kind'] == 'B'
    calls = [h for h in hooks if h['handler'] == 'z8_hs_rate_post_limit_entry']
    assert len(calls) + len(HANDLERS) == len(hooks) and all(h['kind'] == 'BL' for h in calls)
    out.POST_LIMIT_CALLS = tuple((int(h['va'], 16), struct.unpack('<I', bytes.fromhex(h['stock']))[0]) for h in calls)
    return out


class StockSitesTest(unittest.TestCase):
    def setUp(self):
        self.sites = load_sites()

    def test_c40_fraction_site_is_the_stock_pair_load(self):
        s = self.sites
        self.assertEqual(s.C40_FRACTION_VA, C40_FRACTION_VA)
        self.assertEqual(s.C40_FRACTION_STOCK, struct.pack('<I', C40_FRACTION_WORD))
        # The trampoline replaces one instruction and resumes after it.
        self.assertEqual(s.C40_FRACTION_RESUME, C40_FRACTION_RESUME)
        self.assertEqual(s.C40_FRACTION_RESUME, s.C40_FRACTION_VA + 4)

    def test_stock_word_of_c40_fraction_is_ldp_w8_w9_from_x8(self):
        w = struct.unpack('<I', self.sites.C40_FRACTION_STOCK)[0]
        self.assertEqual(w, C40_FRACTION_WORD)
        self.assertEqual(w >> 23, 0x52)           # sf=0, opc=01 (LDP), 1001, V=0
        self.assertEqual((w >> 15) & 0x7F, 0)     # offset 0: [x8]
        self.assertEqual((w >> 10) & 0x1F, 9)     # Rt2 = w9
        self.assertEqual((w >> 5) & 0x1F, 8)      # Rn = x8
        self.assertEqual(w & 0x1F, 8)             # Rt = w8

    def test_post_limit_calls_all_call_the_stock_count(self):
        s = self.sites
        self.assertEqual(tuple(s.POST_LIMIT_CALLS), POST_LIMIT_CALLS)
        # decode_branch and enc_branch index the image from BASE on.
        image = bytearray(0x40F993FC + 4 - builder.BASE)
        for va, word in POST_LIMIT_CALLS:
            self.assertEqual(va % 4, 0)
            struct.pack_into('<I', image, va - builder.BASE, word)
        buf = bytes(image)
        for va, word in POST_LIMIT_CALLS:
            self.assertEqual(builder.decode_branch(buf, va), ('BL', STOCK_POST_LIMIT))
            self.assertEqual(builder.enc_branch(va, STOCK_POST_LIMIT, link=True),
                             struct.pack('<I', word))

    def test_c140_fraction_site_is_ands_and_replays_ldp_w8_w10(self):
        s = self.sites
        self.assertEqual(s.C140_FRACTION_VA, C140_FRACTION_VA)
        self.assertEqual(s.C140_FRACTION_STOCK, struct.pack('<I', C140_FRACTION_WORD))
        self.assertEqual(s.C140_FRACTION_RESUME, C140_FRACTION_RESUME)
        self.assertEqual(s.C140_FRACTION_RESUME, s.C140_FRACTION_VA + 8)
        w = struct.unpack('<I', s.C140_FRACTION_STOCK)[0]
        self.assertEqual(w >> 22, 0x1C8)          # sf=0, opc=11 (ANDS), 100100, N=0
        self.assertEqual((w >> 10) & 0x3F, 7)     # imms=7 -> #0xff
        self.assertEqual((w >> 5) & 0x1F, 3)      # Rn = w3
        self.assertEqual(w & 0x1F, 9)             # Rd = w9
        r = C140_FRACTION_REPLAY_WORD
        self.assertEqual(r >> 23, 0x52)           # sf=0, opc=01 (LDP), 1001, V=0
        self.assertEqual((r >> 15) & 0x7F, 0)     # offset 0: [x8]
        self.assertEqual((r >> 10) & 0x1F, 10)    # Rt2 = w10
        self.assertEqual((r >> 5) & 0x1F, 8)      # Rn = x8
        self.assertEqual(r & 0x1F, 8)             # Rt = w8

    def test_shutter_floor_site_is_mov_w13_0xa8(self):
        s = self.sites
        self.assertEqual(s.SHUTTER_FLOOR_VA, SHUTTER_FLOOR_VA)
        self.assertEqual(s.SHUTTER_FLOOR_STOCK, struct.pack('<I', SHUTTER_FLOOR_WORD))
        self.assertEqual(s.SHUTTER_FLOOR_RESUME, SHUTTER_FLOOR_RESUME)
        self.assertEqual(s.SHUTTER_FLOOR_RESUME, s.SHUTTER_FLOOR_VA + 4)
        w = struct.unpack('<I', s.SHUTTER_FLOOR_STOCK)[0]
        self.assertEqual(w >> 21, 0x294)          # sf=0, opc=10 (MOVZ), 100101, hw=00
        self.assertEqual((w >> 5) & 0xFFFF, 0xA8) # imm16 = 0xA8 (1/125 s)
        self.assertEqual(w & 0x1F, 13)            # Rd = w13

    def test_ae_denom_site_is_ldr_w8_x8_w28_sxtw2(self):
        s = self.sites
        self.assertEqual(s.AE_DENOM_VA, AE_DENOM_VA)
        self.assertEqual(s.AE_DENOM_STOCK, struct.pack('<I', AE_DENOM_WORD))
        self.assertEqual(s.AE_DENOM_RESUME, AE_DENOM_RESUME)
        self.assertEqual(s.AE_DENOM_RESUME, s.AE_DENOM_VA + 4)
        w = struct.unpack('<I', s.AE_DENOM_STOCK)[0]
        self.assertEqual(w >> 21, 0x5C3)          # 32-bit LDR (register)
        self.assertEqual((w >> 16) & 0x1F, 28)    # Rm = w28
        self.assertEqual((w >> 13) & 0x7, 6)      # option = 110 (SXTW)
        self.assertEqual((w >> 12) & 0x1, 1)      # S = 1 (scale by 4)
        self.assertEqual((w >> 5) & 0x1F, 8)      # Rn = x8
        self.assertEqual(w & 0x1F, 8)             # Rt = w8

    def test_exposure_engine_0x52e_floor_sites(self):
        s = self.sites
        self.assertEqual(s.EXP_LV_FLOOR_VA, EXP_LV_FLOOR_VA)
        self.assertEqual(s.EXP_LV_FLOOR_STOCK, struct.pack('<I', EXP_LV_FLOOR_WORD))
        self.assertEqual(s.EXP_LV_FLOOR_RESUME, EXP_LV_FLOOR_RESUME)
        self.assertEqual(s.EXP_HS_FLOOR_VA, EXP_HS_FLOOR_VA)
        self.assertEqual(s.EXP_HS_FLOOR_STOCK, struct.pack('<I', EXP_HS_FLOOR_WORD))
        self.assertEqual(s.EXP_HS_FLOOR_RESUME, EXP_HS_FLOOR_RESUME)
        self.assertEqual(s.EXP_LV_TV_VA, EXP_LV_TV_VA)
        self.assertEqual(s.EXP_LV_TV_STOCK, struct.pack('<I', EXP_LV_TV_WORD))
        self.assertEqual(s.EXP_LV_TV_RESUME, EXP_LV_TV_RESUME)

    def test_exposure_engine_pa_0x52d_floor_sites(self):
        s = self.sites
        self.assertEqual(s.EXP_PA_CLAMP1_VA, EXP_PA_CLAMP1_VA)
        self.assertEqual(s.EXP_PA_CLAMP1_STOCK, struct.pack('<I', EXP_PA_CLAMP1_WORD))
        self.assertEqual(s.EXP_PA_CLAMP1_RESUME, EXP_PA_CLAMP1_RESUME)
        self.assertEqual(s.EXP_PA_CLAMP2_VA, EXP_PA_CLAMP2_VA)
        self.assertEqual(s.EXP_PA_CLAMP2_STOCK, struct.pack('<I', EXP_PA_CLAMP2_WORD))
        self.assertEqual(s.EXP_PA_CLAMP2_RESUME, EXP_PA_CLAMP2_RESUME)
        self.assertEqual(s.EXP_PA_FLOOR_VA, EXP_PA_FLOOR_VA)
        self.assertEqual(s.EXP_PA_FLOOR_STOCK, struct.pack('<I', EXP_PA_FLOOR_WORD))
        self.assertEqual(s.EXP_PA_FLOOR_RESUME, EXP_PA_FLOOR_RESUME)

    def test_every_displaced_instruction_is_listed(self):
        s = self.sites
        # The C140 handler replays its second instruction, the two clamps replace all four.
        self.assertEqual(s.STOCK['C140_FRACTION'][4:], struct.pack('<I', C140_FRACTION_REPLAY_WORD))
        for name, stock in s.STOCK.items():
            end = getattr(s, name + '_VA') + len(stock)
            # After the load at EXP_HS_FLOOR stands a stock branch over one more instruction.
            self.assertEqual(getattr(s, name + '_RESUME'), end + (4 if name == 'EXP_HS_FLOOR' else 0), name)
        self.assertEqual(s.STOCK['EXP_HS_FLOOR'][4:], struct.pack('<I', 0x14000002))

    def test_sites_are_distinct(self):
        s = self.sites
        calls = [va for va, _ in s.POST_LIMIT_CALLS]
        self.assertEqual(calls, sorted(calls))      # the table is in address order
        self.assertEqual(len(set(calls)), 6)
        all_sites = [
            s.C40_FRACTION_VA, s.C140_FRACTION_VA,
            s.SHUTTER_FLOOR_VA, s.AE_DENOM_VA,
            s.EXP_LV_FLOOR_VA, s.EXP_HS_FLOOR_VA, s.EXP_LV_TV_VA,
            s.EXP_PA_CLAMP1_VA, s.EXP_PA_CLAMP2_VA, s.EXP_PA_FLOOR_VA,
            *calls,
        ]
        self.assertEqual(len(set(all_sites)), len(all_sites))


PROFILES = ('full', 'core-no-lut', 'bird-only')


class BuildPlanTest(unittest.TestCase):
    """modules/hs-rate exists only in a build with the NFP adapter."""

    def test_hs_rate_is_registered_and_needs_nfp(self):
        mod = load_registry()['modules']['hs-rate']
        self.assertEqual(mod['requires_compat'], ['nfp'])
        self.assertEqual(mod['depends'], ['core'])
        self.assertTrue(mod['optional'])
        self.assertTrue(mod['default_enabled'])
        self.assertEqual(mod['banks'], [])
        self.assertTrue((ROOT / mod['path']).is_dir())
        # Without the module, its users get "not engaged" from generated code instead of a stub file.
        self.assertNotIn('stub_source', mod)
        manifest = load_manifests(ROOT)['hs-rate']
        self.assertEqual(manifest['absent'], dict.fromkeys(manifest['exports'], 0))
        for profile in PROFILES:
            self.assertIn('hs-rate', load_registry()['profiles'][profile]['modules'])

    def test_hs_rate_is_disabled_without_nfp(self):
        for profile in PROFILES:
            plan = build_plan(profile=profile)
            self.assertIn('hs-rate', plan['disabled_modules'], profile)
            self.assertNotIn('hs-rate', plan['enabled_modules'], profile)
            self.assertNotIn('hs-rate', plan['zone_modules'], profile)
            self.assertNotIn('module:hs-rate', [b['owner'] for b in plan['banks']], profile)

    def test_hs_rate_is_enabled_with_nfp(self):
        for profile in PROFILES:
            plan = build_plan(profile=profile, with_nfp=True)
            self.assertIn('hs-rate', plan['enabled_modules'], profile)
            self.assertNotIn('hs-rate', plan['disabled_modules'], profile)
            self.assertEqual(plan['zone_modules'][0], 'hs-rate', profile)
            self.assertNotIn('module:hs-rate', [b['owner'] for b in plan['banks']], profile)

    def test_hs_rate_follows_an_explicit_disable(self):
        plan = build_plan(profile='full', with_nfp=True, disable=['hs-rate'])
        self.assertNotIn('hs-rate', plan['zone_modules'])
        self.assertIn('hs-rate', plan['disabled_modules'])
        self.assertNotIn('hs-rate', plan['enabled_modules'])
        self.assertNotIn('module:hs-rate', [b['owner'] for b in plan['banks']])


if __name__ == '__main__':
    unittest.main()
