# SPDX-License-Identifier: GPL-3.0-only
"""The film module uses the feature zone, never CJK padding or new hooks."""
from pathlib import Path
import tempfile
import unittest

from core.pipeline.builder import check_paths_for_plan
from core.pipeline.registry import build_plan, load_registry
from core.pipeline.ownership import SpanMap
from core.pipeline.negative_zone import FONTS, OWNER, audit_film_image
from core.pipeline.zone import TRIAL_ZONE, load_manifests, linker_sections


class NegativeLayout(unittest.TestCase):
    def setUp(self):
        self.plan = build_plan(enable=['negative-auto'], with_nfp=True, zone_start=TRIAL_ZONE[0])

    def test_optional_full_only(self):
        plain = build_plan(with_nfp=True)
        self.assertFalse(plain['negative_auto'])
        self.assertTrue(self.plan['negative_auto'])
        self.assertEqual(set(self.plan['enabled_modules']),
                         set(plain['enabled_modules']) | {'negative-auto'})
        self.assertEqual(check_paths_for_plan(self.plan), [])
        both = build_plan(enable=['negative-auto'], with_nfp=True, with_spaf=True)
        self.assertTrue(both['compat_spaf_enabled'] and both['negative_auto'])
        for opt in (dict(skip_fontzh=True),
                    dict(profile='core-no-lut'), dict(disable=['lut-3d'])):
            with self.subTest(opt=opt), self.assertRaises(ValueError):
                build_plan(enable=['negative-auto'], **opt)

    def test_auto_placement_keeps_all_banks_intact(self):
        self.assertIn('negative-auto', self.plan['zone_modules'])
        self.assertEqual(load_registry()['modules']['negative-auto']['banks'], [])
        manifest = load_manifests(Path(__file__).resolve().parents[1])['negative-auto']
        self.assertEqual(manifest['hooks'], [])
        self.assertTrue({'na_action', 'na_label', 'na_thumbnail', 'na_adapt'} <= set(manifest['exports']))
        for nfp in (False, True):
            for spaf in (False, True):
                opts = dict(with_nfp=nfp, with_spaf=spaf)
                plan = build_plan(enable=['negative-auto'], **opts)
                self.assertEqual(build_plan(**opts)['banks'], plan['banks'])
        for name, expected in FONTS.items():
            bank, = [b for b in self.plan['banks'] if b['name'] == name]
            self.assertEqual((int(bank['lo'], 16), int(bank['hi'], 16)), expected)
        for enabled in (False, True):
            code, state = linker_sections(['negative-auto'] if enabled else [], TRIAL_ZONE[0])
            self.assertEqual('z8_film_adapters_lo' in code, enabled)
            self.assertEqual('negative_recent*' in code, enabled)
            self.assertNotIn('negative_recent', state)

    def make_image(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.folder = Path(d.name)
        self.base = FONTS['cjk_ext_1'][0]
        z, end = TRIAL_ZONE
        self.start = z
        self.link = bytearray(end - self.base)
        self.link[z-self.base:z-self.base+48] = b'\x7f' * 48
        self.final = self.link.copy()
        for name, (lo, _) in FONTS.items():
            blob = b'hif\x01' + bytes(100)
            (self.folder / f'{name}.hif').write_bytes(blob)
            self.final[lo-self.base:lo-self.base+len(blob)] = blob
        self.placed = SpanMap()
        self.placed.put(z, z+16, OWNER)
        self.placed.put(z+16, z+32, 'module:lut-3d')
        self.placed.put(z+32, z+48, 'core')
        self.syms = dict(z8_zone_code_lo=z, z8_zone_code_hi=z+4096,
                         z8_film_adapters_lo=z+16, z8_film_adapters_hi=z+48)

    def audit(self):
        return audit_film_image(self.plan, self.folder, self.base, self.link,
                                self.final, self.syms, self.placed)

    def test_font_size_and_magic(self):
        self.make_image()
        for name, (lo, hi) in FONTS.items():
            path = self.folder / f'{name}.hif'
            orig = path.read_bytes()
            for raw in (b'', b'bad!', b'hif\x01' + bytes(hi-lo-3)):
                path.write_bytes(raw)
                with self.subTest(name=name, size=len(raw)), self.assertRaises(ValueError):
                    self.audit()
                path.write_bytes(orig)
            path.write_bytes(b'hif\x01' + bytes(hi-lo-4))
            self.audit()

    def test_postlink_font_or_tail_modified(self):
        self.make_image()
        self.assertEqual(self.audit()['code']['bytes'], 16)
        for name, (lo, hi) in FONTS.items():
            for a in (lo, hi-1):
                for data in (self.link, self.final):
                    data[a-self.base] ^= 1
                    with self.subTest(name=name, addr=a), self.assertRaises(ValueError):
                        self.audit()
                    data[a-self.base] ^= 1

    def test_bounds_and_partial_overwrites(self):
        self.make_image()
        for off in (0, 15, 16, 32, 47, 4095):
            self.final[self.start - self.base + off] ^= 1
            with self.subTest(off=off), self.assertRaises(ValueError):
                self.audit()
            self.final[self.start - self.base + off] ^= 1
        for key in self.syms:
            old = self.syms[key]
            self.syms[key] = TRIAL_ZONE[1]+1
            with self.subTest(key=key), self.assertRaises(ValueError):
                self.audit()
            self.syms[key] = old
        self.placed.put(self.start+16, self.start+32, 'core')
        with self.assertRaises(ValueError):
            self.audit()
        self.make_image()
        self.placed.put(self.start-4, self.start, OWNER)
        with self.assertRaises(ValueError):
            self.audit()
