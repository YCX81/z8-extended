# SPDX-License-Identifier: GPL-3.0-only
"""modules/c-burst: the stock sites, and that only a build with NFP can have it."""
from __future__ import annotations

import unittest
from pathlib import Path

from arm64_asm import branch_target
from core.pipeline.registry import build_plan, load_registry
from core.pipeline.zone import load_manifests

ROOT = Path(__file__).resolve().parents[1]
SITES = [
    (0x40F80608, '1d5d0094', 'BL', 'cb_room'),
    (0x40F80668, '00013fd6', 'BL', 'cb_flag_entry'),
    (0x40F8067C, '00013fd6', 'BL', 'cb_flag_entry'),
    (0x40F80A2C, '28110094', 'BL', 'cb_frame'),
    (0x40F99378, '0910941a', 'BL', 'cb_number_entry'),
]


class CBurstTests(unittest.TestCase):
    def test_sites(self):
        hooks = load_manifests(ROOT)['c-burst']['hooks']
        self.assertEqual([(int(h['va'], 16), h['stock'], h['kind'], h['handler']) for h in hooks], SITES)

    def test_the_replaced_calls_are_made_by_the_module(self):
        source = (ROOT / 'modules/c-burst/src/cb_burst.c').read_text(encoding='utf-8')
        for at, stock in ((0x40F80608, '1d5d0094'), (0x40F80A2C, '28110094')):
            target = branch_target(at, int.from_bytes(bytes.fromhex(stock), 'little'))
            self.assertIn(f'0x{target:08X}', source)

    def test_only_with_nfp_and_only_on_request(self):
        mod = load_registry()['modules']['c-burst']
        self.assertEqual((mod['depends'], mod['requires_compat'], mod['optional'], mod['default_enabled']), (['core'], ['nfp'], True, False))
        self.assertNotIn('c-burst', build_plan(with_nfp=True)['enabled_modules'])
        self.assertNotIn('c-burst', build_plan(with_nfp=False, enable=['c-burst'])['enabled_modules'])
        self.assertIn('c-burst', build_plan(with_nfp=True, enable=['c-burst'])['zone_modules'])
        both = build_plan(with_nfp=True, enable=['c-burst', 'card-wav'])['zone_modules']
        self.assertIn('c-burst', both)
        self.assertIn('card-wav', both)

    def test_notifies_card_wav_through_core_before_stop_and_on_reset(self):
        source = (ROOT / 'modules/c-burst/src/cb_burst.c').read_text(encoding='utf-8')
        notify_on = source.index('z8_media_cburst_sound_notify(1u);')
        stop_call = source.index('fw_sound_stop();')
        self.assertLess(notify_on, stop_call)
        self.assertIn('z8_media_cburst_sound_notify(0u);', source)


if __name__ == '__main__':
    unittest.main()
