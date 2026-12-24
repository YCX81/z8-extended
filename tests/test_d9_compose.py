#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Static and layout checks for the compat/d9 SPAF+WAV composition."""
from __future__ import annotations

import json
import struct
import tempfile
import unittest
from pathlib import Path

from compat.d9 import compose, profile
from compat.spaf import relocate_spaf as spaf_mod

ROOT = Path(__file__).resolve().parents[1]
D9 = ROOT / 'compat' / 'd9'


class D9ComposeTests(unittest.TestCase):
    def test_files_and_no_vendored_data(self):
        for name in ('compose.py', 'profile.py', 'README.md', 'NOTICE.md'):
            self.assertTrue((D9 / name).is_file(), name)
        present = {p.name for p in D9.iterdir() if p.is_file()}
        self.assertEqual(present, {'compose.py', 'profile.py', 'README.md', 'NOTICE.md'})
        for forbidden in ('Z_8_0471.bin', 'main.main', 'd9_spaf_wav_patch.json'):
            self.assertFalse((D9 / forbidden).exists(), forbidden)

    def test_relocated_addresses(self):
        self.assertEqual(profile.D9_BASE_IDENTITY, '04.71.d9')
        self.assertEqual(profile.D9_SPAF_BANK_LO, 0x409AA000)
        self.assertEqual(profile.D9_SPAF_BANK_HI, 0x409AD000)
        self.assertEqual(profile.D9_SPAF_CORE_VA, 0x409AA000)
        self.assertEqual(profile.D9_SPAF_ARENA_VA, 0x409AB000)
        self.assertEqual(profile.D9_SPAF_CHAIN_SHIM, 0x409ACDD0)
        self.assertEqual(profile.D9_SPAF_GATE_TEXT, 0x409ACE00)
        self.assertEqual(profile.D9_SPAF_GATE_S1, 0x409ACE70)
        self.assertEqual(profile.D9_SPAF_GATE_S2, 0x409ACF00)
        self.assertEqual(profile.D9_TEXT_HANDLER_VA, 0x401ED66C)
        self.assertEqual(profile.D9_WAV_APPEND_VA, 0x44F6C000)
        self.assertEqual(profile.D9_WAV_LABEL_VA, 0x44F6D0F4)
        self.assertEqual(profile.SPAF_TITLE_ID_OLD, 0x0C41)
        self.assertEqual(profile.SPAF_TITLE_ID_NEW, 0x0FAD)
        self.assertEqual(profile.D9_SPAF_BANK_HI - profile.D9_SPAF_BANK_LO, 0x3000)
        self.assertEqual(profile.D9_SPAF_ARENA_END, 0x409ACDB0)

    def test_compose_cli_has_addresses_and_options(self):
        src = (D9 / 'compose.py').read_text(encoding='utf-8')
        for needle in ('--with-spaf', '--with-wav', '--patch-json', '--base', '--stock',
                       '0x409AA000', '0x44F6C000', '0x401ED66C', 'scan_physical_aliases_dual'):
            self.assertIn(needle, src)
        self.assertIn('D9_BASE_PACKAGE_SHA256', (D9 / 'compose.py').read_text(encoding='utf-8'))

    def test_custom_bank_gates(self):
        blob = spaf_mod._s1_gate(profile.D9_SPAF_GATE_S1, profile.D9_SPAF_ARENA_VA)
        words = struct.unpack(f'<{len(blob) // 4}I', blob)
        active_idx, bypass_idx = len(words) - 2, len(words) - 1
        self.assertEqual(
            spaf_mod._branch_target(words[active_idx],
                                    profile.D9_SPAF_GATE_S1 + active_idx * 4),
            profile.D9_SPAF_ARENA_VA)
        self.assertEqual(words[bypass_idx] >> 26, 0x05)
        self.assertEqual(
            spaf_mod._branch_target(words[bypass_idx],
                                    profile.D9_SPAF_GATE_S1 + bypass_idx * 4),
            spaf_mod.S1_ORIGINAL_VA)

        s2 = spaf_mod._s2_gate(profile.D9_SPAF_GATE_S2, profile.D9_SPAF_ARENA_VA)
        words = struct.unpack(f'<{len(s2) // 4}I', s2)
        active_idx = len(words) - 3
        self.assertEqual(
            spaf_mod._branch_target(words[active_idx],
                                    profile.D9_SPAF_GATE_S2 + active_idx * 4),
            profile.D9_SPAF_ARENA_VA + 0x1D50)

        text = spaf_mod._text_gate(profile.D9_SPAF_CORE_VA + spaf_mod.SPAF_TEXT_OFF,
                                   profile.D9_TEXT_HANDLER_VA,
                                   profile.D9_SPAF_GATE_TEXT)
        words = struct.unpack(f'<{len(text) // 4}I', text)
        self.assertEqual(
            spaf_mod._branch_target(words[-1],
                                    profile.D9_SPAF_GATE_TEXT + (len(words) - 1) * 4),
            profile.D9_TEXT_HANDLER_VA)

        shim = spaf_mod._chain_shim(profile.D9_WAV_LABEL_VA, profile.D9_SPAF_CHAIN_SHIM)
        last = struct.unpack_from('<I', shim, len(shim) - 4)[0]
        self.assertEqual(
            spaf_mod._branch_target(last,
                                    profile.D9_SPAF_CHAIN_SHIM + len(shim) - 4),
            profile.D9_WAV_LABEL_VA)

    def test_apply_spaf_custom_bank_source(self):
        with tempfile.TemporaryDirectory() as td:
            data_dir = Path(td) / 'data'
            data_dir.mkdir()
            (data_dir / 'af0447-spans-lite.json').write_text(json.dumps({'spans': []}), encoding='utf-8')
            (data_dir / 'patches-lite.json').write_text(json.dumps({'patches': []}), encoding='utf-8')
            (data_dir / 'core_lite.bin').write_bytes(b'\x00' * 1552)
            (data_dir / 'arena_v35.bin').write_bytes(b'\x00' * 7600)

            stock = bytearray(spaf_mod.MAIN_BYTES)
            img = bytearray(stock)
            struct.pack_into('<I', img, spaf_mod.TEXT_HOOK_VA - spaf_mod.BASE,
                             spaf_mod._encode_b(spaf_mod.TEXT_HOOK_VA, 0x401ED66C))
            report = spaf_mod.apply_spaf(
                img, bytes(stock), Path(td),
                bank_lo=profile.D9_SPAF_BANK_LO, bank_hi=profile.D9_SPAF_BANK_HI)
            self.assertEqual(report['core_va'], hex(profile.D9_SPAF_CORE_VA))
            self.assertEqual(report['arena_va'], hex(profile.D9_SPAF_ARENA_VA))
            self.assertEqual(report['gate_text'], hex(profile.D9_SPAF_GATE_TEXT))
            # text hook now branches to the relocated text gate
            word = struct.unpack_from('<I', img, spaf_mod.TEXT_HOOK_VA - spaf_mod.BASE)[0]
            self.assertEqual(spaf_mod._branch_target(word, spaf_mod.TEXT_HOOK_VA),
                             profile.D9_SPAF_GATE_TEXT)
            # gate bytes were written inside the D9 free bank
            self.assertTrue(any(img[profile.D9_SPAF_GATE_TEXT - spaf_mod.BASE:
                                    profile.D9_SPAF_GATE_TEXT - spaf_mod.BASE + 8]))

    def test_make_patch_roundtrip(self):
        base = bytes(range(16)) + b'\x00' * 32
        target = bytearray(base)
        target[3] = 0xEE
        target[10:12] = b'\xAA\xBB'
        target.extend(b'\x11\x22\x33')
        patch = compose._make_patch(base, bytes(target), 'test.json')
        rebuilt = bytearray(base)
        for row in patch['spans']:
            self.assertEqual(bytes(rebuilt[row['offset']:row['offset'] + row['length']]),
                             bytes.fromhex(row['old']))
            rebuilt[row['offset']:row['offset'] + row['length']] = bytes.fromhex(row['new'])
        rebuilt.extend(bytes.fromhex(patch['append_hex']))
        self.assertEqual(bytes(rebuilt), bytes(target))
        self.assertEqual(patch['schema'], 'd6-feature-diff/v1')


if __name__ == '__main__':
    unittest.main()
