#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Check modules/dx-fx, and dx-fx-sim if it is there, in a finished build.

    python3 -B tests/check_dx_fx_arm64.py BUILD_DIR

BUILD_DIR is the --output-dir of the build. The code comes from its main.main, the addresses from zone.json
and stage1/payload.elf. Every stock site must lead to its entry, and every entry must do on both of its paths
what tests/test_dx_fx_hooks.py expects of the sources. Needs llvm-nm.
"""
from __future__ import annotations

import argparse
import json
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / 'tests')]
import test_dx_fx_hooks as source  # noqa: E402
from arm64_asm import Code, elf_symbols  # noqa: E402
from core.pipeline.builder import BASE  # noqa: E402
from core.pipeline.ownership import Hook  # noqa: E402
from core.pipeline.zone import load_manifests  # noqa: E402


def linked(build: Path, module: str, state: str) -> tuple[bytes, Code, int]:
    """The final image, the entries of the module in it, and the address of its state."""
    main, linked_image = ((build / n).read_bytes() for n in ('main.main', 'stage1/stage1.main'))
    symbols, report = elf_symbols(build / 'stage1/payload.elf'), json.loads((build / 'zone.json').read_text())['modules'][module]
    (lo, hi), (state_lo, state_hi) = ([int(v, 16) for v in report[k]] for k in ('code', 'state'))
    entries = {h['handler']: symbols[h['handler']] for h in load_manifests(ROOT)[module]['hooks']}
    assert all(int(report['symbols'][n], 16) == at and lo <= at < hi for n, at in entries.items()), 'zone.json and the link differ'
    assert state_lo <= symbols[state] < state_hi, f'{state} is outside of the state of {module}'
    assert main[lo - BASE:hi - BASE] == linked_image[lo - BASE:hi - BASE], 'the code has changed after the link'
    return main, Code(main[lo - BASE:hi - BASE], entries, lo), symbols[state]


def check(build: Path) -> int:
    modules = json.loads((build / 'zone.json').read_text())['modules']
    if 'dx-fx' not in modules:
        raise SystemExit('dx-fx is not in this build')

    class Linked(source.DxFxTests):
        @classmethod
        def setUpClass(cls):
            cls.main, cls.code, cls.state = linked(build, 'dx-fx', 'dx_fx_gate')

        def site(self, h: dict, target: int) -> None:
            hook = Hook(int(h['va'], 16), h['handler'], target, h['kind'], len(h['stock']) // 2)
            self.assertTrue(hook.reached_by(self.main[hook.at - BASE:hook.at - BASE + hook.size]), f'{h["va"]} does not lead to {h["handler"]}')

        def test_sites(self):
            for h in load_manifests(ROOT)['dx-fx']['hooks']:
                with self.subTest(h['va']):
                    self.site(h, self.code.symbols[h['handler']])

        def test_property_lookup(self):
            h, = load_manifests(ROOT)['dx-fx-sim']['hooks']
            if 'dx-fx-sim' in modules:
                self.site(h, linked(build, 'dx-fx-sim', 'dx_fx_sim_lens')[1].symbols[h['handler']])
            else:
                at = int(h['va'], 16) - BASE
                self.assertEqual(self.main[at:at + 4].hex(), h['stock'])

    class LinkedSim(source.DxFxSimTests):
        @classmethod
        def setUpClass(cls):
            _, cls.code, cls.state = linked(build, 'dx-fx-sim', 'dx_fx_sim_lens')

    names = [n for n in unittest.TestLoader().getTestCaseNames(Linked) if n != 'test_in_all_profiles_but_optional']
    suite = unittest.TestSuite([*map(Linked, names), *([LinkedSim('test_entry')] if 'dx-fx-sim' in modules else [])])
    return not unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('build', type=Path)
    raise SystemExit(check(parser.parse_args().build))
