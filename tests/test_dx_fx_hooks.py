# SPDX-License-Identifier: GPL-3.0-only
"""modules/dx-fx and modules/dx-fx-sim: the stock sites, and what each entry does while its setting is on and off."""
from __future__ import annotations

import unittest
from pathlib import Path

from arm64_asm import assemble, branch_target, run
from core.pipeline.builder import check_paths_for_plan, required_paths_for_plan
from core.pipeline.registry import build_plan, load_registry
from core.pipeline.zone import load_manifests

ROOT = Path(__file__).resolve().parents[1]
ASM = ROOT / 'modules/dx-fx/src/dx_fx_hooks.S'
SIM_ASM = ROOT / 'modules/dx-fx-sim/src/dx_fx_sim_hooks.S'
STATE = 0xA10968800              # stands for the word that the linker places

# (site, stock instruction, entry, target of the stock branch, next instruction)
SITES = (
    (0x40ED91C0, '69000035', 'dx_fx_area_skip_entry',    0x40ED91CC, 0x40ED91C4),
    (0x40ED9174, '69feff35', 'dx_fx_area_skip_hi_entry', 0x40ED9140, 0x40ED9178),
    (0x40ED8F9C, '2801080a', 'dx_fx_frame_fx_entry',     0x40ED8FA0, 0x40ED8FA0),
    (0x405E0560, 'a0000035', 'dx_fx_route_ok_entry',     0x405E0574, 0x405E0564),
    (0x4067C478, 'c0000034', 'dx_fx_route_skip_entry',   0x4067C490, 0x4067C47C),
    (0x4081C728, '00020034', 'dx_fx_ptp_a_entry',        0x4081C768, 0x4081C72C),
    (0x4081CDE4, '60010034', 'dx_fx_ptp_b_entry',        0x4081CE10, 0x4081CDE8),
    (0x4083FFD4, '20010034', 'dx_fx_ptp_c_entry',        0x4083FFF8, 0x4083FFD8),
)
FRAME = 'dx_fx_frame_fx_entry'
PRED38, PRED38_SLOT, PRED38_STOCK = 'dx_fx_pred38_entry', 0x42DEC560, 0x403A3AC4
# The USB sites skip the stock USB block while the setting is on. The other branches are taken.
ON_NEXT = 'dx_fx_ptp_'

PROP_GET, PROP_GET_STOCK, PROP_GET_NEXT = 0x4101553C, 'e803002a', 0x41015540
SIM_ENTRY = 'dx_fx_sim_get_entry'
DX_LENS, FX_EXEMPT = 0x4002D0C, 0x4002D13

GARBAGE = 0xDEADBEEF_00000000    # the upper half of a register does not count in a 32-bit test
RETURN = 0x40ABC000


def hooks(mid: str) -> list[tuple]:
    return [(int(h['va'], 16), h['stock'], h['kind'], h['handler']) for h in load_manifests(ROOT)[mid]['hooks']]


def word(stock: str) -> int:
    return int.from_bytes(bytes.fromhex(stock), 'little')


class DxFxTests(unittest.TestCase):
    """check_dx_fx_arm64.py runs the same tests on the linked code of a build."""
    state = STATE

    @classmethod
    def setUpClass(cls):
        cls.code = None
        try:
            cls.code = assemble(ASM, dx_fx_gate=STATE)
        except unittest.SkipTest as e:
            cls.why = str(e)

    def entry(self, name: str, on: int, x: dict[int, int]):
        if self.code is None:
            self.skipTest(self.why)
        out = run(self.code, name, {30: RETURN, **x}, {self.state: on})
        # Leaf functions run around the sites, so an entry leaves everything else alone.
        allowed = {16, 17} | ({8} if name == FRAME else {0} if name == PRED38 else set())
        self.assertLessEqual(set(out.x), allowed)
        self.assertEqual((out.sp, out.stores, out.loads, out.flags), (0, {}, {self.state}, False))
        return out

    def test_manifest_has_these_sites(self):
        self.assertEqual(hooks('dx-fx'), [*((at, stock, 'B', name) for at, stock, name, _, _ in SITES),
                                          (PRED38_SLOT, PRED38_STOCK.to_bytes(8, 'little').hex(), 'PTR64', PRED38)])

    def test_targets_are_those_of_the_stock_instructions(self):
        for at, stock, name, target, after in SITES:
            with self.subTest(name):
                self.assertEqual(after, at + 4)
                if name != FRAME:
                    self.assertEqual(branch_target(at, word(stock)), target)
        self.assertEqual(word(SITES[2][1]), 0x0A080128)     # and w8, w9, w8

    def test_entries(self):
        if self.code is None:
            self.skipTest(self.why)
        self.assertEqual(set(self.code.symbols), {s[2] for s in SITES} | {PRED38})
        self.assertEqual(len(set(self.code.symbols.values())), len(SITES) + 1)

    def test_off_is_the_stock_instruction(self):
        for at, stock, name, target, after in SITES:
            if name == FRAME:
                continue
            w = word(stock)
            for value in (0, 1, 1 << 31, GARBAGE, GARBAGE | 2):
                with self.subTest(name, value=hex(value)):
                    taken = (value & 0xFFFFFFFF == 0) == (w >> 24 == 0x34)
                    self.assertEqual(self.entry(name, 0, {w & 31: value}).pc, target if taken else after)

    def test_on_ignores_the_tested_register(self):
        for at, stock, name, target, after in SITES:
            if name == FRAME:
                continue
            for value in (0, 1, GARBAGE):
                with self.subTest(name, value=hex(value)):
                    self.assertEqual(self.entry(name, 1, {word(stock) & 31: value}).pc, after if name.startswith(ON_NEXT) else target)

    def test_frame_size(self):
        for on, w8, w9, want in ((0, 0xFF0F, 0x0FF0, 0x0F00), (0, 0, 1, 0), (0, GARBAGE | 6, GARBAGE | 3, 2), (1, 0xFF0F, 0x0FF0, 0)):
            with self.subTest(on=on, w8=hex(w8), w9=hex(w9)):
                out = self.entry(FRAME, on, {8: w8, 9: w9})
                self.assertEqual((out.pc, out.x[8]), (SITES[2][4], want))

    def test_predicate(self):
        on, off = (self.entry(PRED38, v, {0: 7}) for v in (1, 0))
        self.assertEqual((on.pc, on.x[0]), (RETURN, 0))
        self.assertEqual(off.pc, PRED38_STOCK)
        self.assertNotIn(0, off.x)

    def test_in_all_profiles_but_optional(self):
        for profile in load_registry()['profiles']:
            with self.subTest(profile):
                plan = build_plan(profile=profile)
                self.assertIn('dx-fx', plan['zone_modules'])
                self.assertIn(ASM, required_paths_for_plan(plan))
                off = build_plan(profile=profile, disable=['dx-fx'])
                self.assertNotIn('dx-fx', off['zone_modules'])
                self.assertNotIn(ASM, required_paths_for_plan(off))
                self.assertEqual(plan['banks'], off['banks'])


class DxFxSimTests(unittest.TestCase):
    """dx-fx-sim is only for builds that test dx-fx without such a lens."""
    code, state = None, STATE

    def test_off_by_default(self):
        registry = load_registry()
        module = registry['modules']['dx-fx-sim']
        self.assertTrue(module['optional'])
        self.assertFalse(module['default_enabled'])
        self.assertEqual((module['depends'], module['banks']), (['core', 'dx-fx'], []))
        self.assertNotIn('stub_source', module)
        for profile in registry['profiles']:
            with self.subTest(profile):
                self.assertNotIn('dx-fx-sim', registry['profiles'][profile]['modules'])
                plan = build_plan(profile=profile)
                self.assertIn('dx-fx-sim', plan['disabled_modules'])
                self.assertNotIn('dx-fx-sim', plan['zone_modules'])
                self.assertNotIn(SIM_ASM, required_paths_for_plan(plan))
                self.assertEqual(check_paths_for_plan(plan), [])

    def test_opt_in(self):
        plan = build_plan(enable=['dx-fx-sim'])
        self.assertEqual([m for m in plan['zone_modules'] if m.startswith('dx-fx')], ['dx-fx', 'dx-fx-sim'])
        self.assertIn(SIM_ASM, required_paths_for_plan(plan))
        self.assertEqual(check_paths_for_plan(plan), [])
        self.assertEqual(plan['banks'], build_plan()['banks'])
        with self.assertRaisesRegex(ValueError, 'dx-fx'):
            build_plan(enable=['dx-fx-sim'], disable=['dx-fx'])

    def test_site(self):
        self.assertEqual(hooks('dx-fx-sim'), [(PROP_GET, PROP_GET_STOCK, 'B', SIM_ENTRY)])
        self.assertEqual(word(PROP_GET_STOCK), 0x2A0003E8)  # mov w8, w0

    def test_entry(self):
        code = self.code or assemble(SIM_ASM, dx_fx_sim_lens=STATE)
        self.assertEqual(set(code.symbols), {SIM_ENTRY})
        out_pointer = 0xA02860000
        for lens in range(4):
            for ident in (DX_LENS, FX_EXEMPT, 0, DX_LENS - 1, DX_LENS + 1, FX_EXEMPT - 1, FX_EXEMPT + 1, DX_LENS + (1 << 16), 0x2D0C, 0xFFFFFFFF):
                with self.subTest(lens=lens, ident=hex(ident)):
                    out = run(code, SIM_ENTRY, {0: GARBAGE | ident, 1: out_pointer, 30: RETURN}, {self.state: lens})
                    self.assertLessEqual(set(out.x), {0, 8, 16, 17})
                    self.assertEqual(out.sp, 0)
                    ours = ident in (DX_LENS, FX_EXEMPT)
                    self.assertEqual(out.loads, {self.state} if ours else set())
                    if ours and lens:
                        self.assertEqual((out.pc, out.x[0]), (RETURN, 1))
                        self.assertEqual(out.stores, {out_pointer: lens if ident == DX_LENS else 0})
                    else:
                        self.assertEqual((out.pc, out.x[8], out.stores), (PROP_GET_NEXT, ident, {}))
                        self.assertNotIn(0, out.x)


if __name__ == '__main__':
    unittest.main()
