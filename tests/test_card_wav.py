#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Static, registry, plan, and table-generator checks for built-in modules/card-wav."""
from __future__ import annotations

import importlib.util
import json
import struct
import unittest
from pathlib import Path

from core.pipeline.builder import required_paths_for_plan
from core.pipeline.registry import build_plan, load_registry
from core.pipeline.zone import absent_source, check_manifest, load_manifests

ROOT = Path(__file__).resolve().parents[1]
MOD = ROOT / 'modules' / 'card-wav'


def _load_gen_tables():
    spec = importlib.util.spec_from_file_location('test_card_wav_gen_tables', MOD / 'gen_tables.py')
    mod = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(mod)
    return mod


class CardWavModuleTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.reg = load_registry()
        cls.manifests = load_manifests(ROOT)
        cls.gen = _load_gen_tables()

    def test_module_files_present_and_legacy_adapter_is_optional(self):
        self.assertTrue((ROOT / 'compat' / 'wav').is_dir())
        self.assertIn('wav', self.reg['compat_adapters'])
        self.assertFalse(build_plan(enable=['card-wav'])['compat_wav_enabled'])
        for rel in (
            'module.json', 'gen_tables.py', 'NOTICE.md',
            'src/adapter.c', 'src/picker.c', 'src/hooks.S',
            'src/mark2_import.h', 'src/mark2_import.c', 'src/mark2_native_file.c',
            'src/profile.h', 'src/profile.c', 'src/profile_native.c',
        ):
            self.assertTrue((MOD / rel).is_file(), rel)

    def test_manifest_and_registry(self):
        m = self.reg['modules']['card-wav']
        self.assertEqual(m['license'], 'GPL-3.0-only')
        self.assertTrue(m['optional'])
        self.assertFalse(m['default_enabled'])
        self.assertEqual(m['banks'], [])
        self.assertEqual(['core'], m['depends'])
        independent = build_plan(profile='core', enable=['card-wav'])
        self.assertEqual(independent['enabled_modules'], ['card-wav'])
        with self.assertRaisesRegex(ValueError, 'card-wav'):
            build_plan(enable=['card-wav'], with_wav=True)

        manifest = json.loads((MOD / 'module.json').read_text(encoding='utf-8'))
        self.assertEqual(check_manifest(manifest, MOD), [])
        hook_vas = {h['va'].upper(): h for h in manifest['hooks']}
        # PR #1 seq_end site replaces frame-level stop 0x40F9D00C
        self.assertIn('0X40F9D06C', hook_vas)
        self.assertNotIn('0X40F9D00C', hook_vas)
        # Live Photo DONE hook
        self.assertIn('0X40F9D194', hook_vas)
        # Menu text chaining before live_ui_menu_text
        self.assertEqual(hook_vas['0X4032E130']['before'], 'live_ui_menu_text')
        self.assertIn('card_wav_live_buffer_hook', manifest['exports'])
        self.assertEqual(manifest['absent']['card_wav_live_buffer_hook'], 0)
        self.assertIn('card_wav_cburst_notify', manifest['exports'])
        self.assertEqual(manifest['absent']['card_wav_cburst_notify'], 0)

    def test_build_plan_default_off_and_opt_in_with_nfp_spaf(self):
        for prof in ('core', 'full'):
            plain = build_plan(profile=prof)
            self.assertNotIn('card-wav', plain['enabled_modules'])
            self.assertNotIn('card-wav', plain['zone_modules'])
            self.assertNotIn('c-burst', plain['zone_modules'])
        self.assertIn('card_wav_cburst_notify:', absent_source([], self.manifests))

        enabled = build_plan(profile='full', enable=['card-wav'], with_nfp=True, with_spaf=True)
        self.assertIn('card-wav', enabled['enabled_modules'])
        self.assertIn('card-wav', enabled['zone_modules'])

        both = build_plan(profile='core', enable=['c-burst', 'card-wav'], with_nfp=True)
        self.assertIn('c-burst', both['zone_modules'])
        self.assertIn('card-wav', both['zone_modules'])
        req_on = required_paths_for_plan(enabled)
        self.assertIn(MOD / 'gen_tables.py', req_on)
        self.assertIn(MOD / 'NOTICE.md', req_on)

    def test_source_contracts_burst_livefix_and_relocated_ids(self):
        adapter = (MOD / 'src' / 'adapter.c').read_text(encoding='utf-8')
        for needle in (
            'CXX_REPEAT(k)', 'void m2_seq_end(void)', 'live_shutter_is_wanted',
            'm2_live_done_check', 'card_wav_live_buffer_hook', 'card_wav_cburst_notify',
            'cburst_full', '0x40f80c00u', 'LIVE_PCM_LIMIT', 'g_card_wav_state',
        ):
            self.assertIn(needle, adapter)
        self.assertNotIn('0xa04b89000', adapter)
        self.assertNotIn('m2_cxx_stop', adapter)

        picker = (MOD / 'src' / 'picker.c').read_text(encoding='utf-8')
        self.assertIn('0x0FAEu', picker)
        self.assertIn('0x0FAFu', picker)
        self.assertIn('card_wav_text_next', picker)
        self.assertNotIn('0xc54', picker)
        self.assertNotIn('0xc55', picker)
        self.assertNotIn('0xa04b89600', picker)

    def test_gen_tables_synthetic_stage0(self):
        g = self.gen
        # Build minimal synthetic Stage 0 image with expected stock preimages
        size = g.va_to_file_offset(g.REFRESH_VA) + 16
        img = bytearray(size)
        struct.pack_into('<Q', img, g.va_to_file_offset(g.ROWS_PTR_VA), g.STOCK_ROWS_VA)
        struct.pack_into('<Q', img, g.va_to_file_offset(g.EVENTS_PTR_VA), g.STOCK_EVENTS_VA)
        struct.pack_into('<H', img, g.va_to_file_offset(g.ROW_COUNT_VA), g.STOCK_ROW_COUNT)
        struct.pack_into('<H', img, g.va_to_file_offset(g.RECT_H1_VA), g.STOCK_RECT_H)
        struct.pack_into('<H', img, g.va_to_file_offset(g.RECT_H2_VA), g.STOCK_RECT_H)
        struct.pack_into('<Q', img, g.va_to_file_offset(g.REFRESH_VA), g.STOCK_REFRESH_VA)
        for va in g.SUBMIT_VAS:
            struct.pack_into('<Q', img, g.va_to_file_offset(va), g.STOCK_SUBMIT_VA)

        # Populate distinct stock rows and events
        rows_off = g.STOCK_ROWS_VA - g.BASE
        for r in range(g.STOCK_ROW_COUNT):
            struct.pack_into('<H', img, rows_off + r * g.ROW_BYTES, 0x0100 + r)
            struct.pack_into('<I', img, rows_off + r * g.ROW_BYTES + 24, 0x10 + r)
        ev_off = g.STOCK_EVENTS_VA - g.BASE
        for e in range(g.STOCK_EVENT_COUNT):
            struct.pack_into('<Q', img, ev_off + e * g.EVENT_BYTES, 0xAA00 + e)

        c_src = g.generate_tables_c(bytes(img))
        self.assertIn('card_wav_rows[264]', c_src)
        self.assertIn('card_wav_events[208]', c_src)
        # Relocated row 5 label 0x0FAE little-endian (0xae, 0x0f)
        self.assertIn('0xae, 0x0f', c_src)

        syms = {
            'card_wav_rows': 0x4136B4A0,
            'card_wav_events': 0x4136B5A8,
            'mark2_sound_refresh': 0x413696DC,
            'mark2_discovery_submit': 0x41368D18,
        }
        patches = g.build_ram_init_patches(bytes(img), syms)
        self.assertEqual(len(patches), 9)
        by_name = {p['name']: p for p in patches}
        self.assertEqual(by_name['card_wav_rows_ptr']['new_hex'], struct.pack('<Q', syms['card_wav_rows']).hex())
        self.assertEqual(by_name['card_wav_row_count']['new_hex'], struct.pack('<H', 6).hex())
        self.assertEqual(by_name['card_wav_rect_h1']['new_hex'], struct.pack('<H', 416).hex())
        self.assertEqual(by_name['card_wav_refresh_fn']['new_hex'], struct.pack('<Q', syms['mark2_sound_refresh']).hex())

    def test_builder_emits_ir_and_audits_card_wav_tables(self):
        src = (ROOT / 'core/pipeline/builder.py').read_text(encoding='utf-8')
        self.assertTrue("ir_command(cw_cmd, o_cw.with_suffix('.ll'))" in src, 'missing IR emission for card_wav_tables.c')
        self.assertTrue('for o in card_wav_tbl_objs:' in src, 'missing fixed-address audit for card_wav_tbl_objs')


if __name__ == '__main__':
    unittest.main()
