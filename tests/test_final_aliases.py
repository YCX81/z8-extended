# SPDX-License-Identifier: GPL-3.0-only
"""Alias regression cases using small synthetic byte arrays, no compiler or adapter."""
import struct
import unittest
from unittest.mock import patch

from core.pipeline import builder
from core.pipeline.ownership import SpanMap


BASE = builder.BASE
CORE = BASE + 0x1000
BOOT = BASE + 0x3000
ZONE = BASE + 0x4000
TABLES = BASE + 0x5010
WAV = BASE + 0x7000
VIEWS = (builder.ALIAS_DELTA_UNCACHED, builder.ALIAS_DELTA_CACHED)
STATE = ZONE + 0x800 + VIEWS[0]


def bank(name, lo, hi, owner):
    return dict(name=name, lo=hex(lo), hi=hex(hi), owner=owner)


def literal(buf, at, value):
    struct.pack_into('<Q', buf, at - BASE, value)


def materialize(buf, at, target, *, reg=9, narrow=False):
    """MOVZ Wn/Xn, low halfword; two MOVK Xn instructions."""
    low = 0x52800000 if narrow else 0xD2800000
    struct.pack_into('<III', buf, at - BASE,
                     low | (target & 0xFFFF) << 5 | reg,
                     0xF2A00000 | (target >> 16 & 0xFFFF) << 5 | reg,
                     0xF2C00000 | (target >> 32 & 0xFFFF) << 5 | reg)


class FinalAliases(unittest.TestCase):
    def setUp(self):
        constants = patch.multiple(builder, TEXT_SCAN_LO=BASE, TEXT_SCAN_HI=BASE + 0x5000,
                                   BOOT_ZONE=(BOOT, BOOT + 0x80))
        constants.start()
        self.addCleanup(constants.stop)
        self.active = [('core', CORE, CORE + 0x400), ('dynamic/early', BASE + 0x800, BASE + 0x850),
                       ('retired', BOOT + 0x900, BOOT + 0xC00), ('zone', ZONE, ZONE + 0x1000)]
        self.wav = [bank('wav_tables', TABLES, TABLES + 0x100, 'compat:wav'),
                    bank('wav_adapter', WAV, WAV + 0x1000, 'compat:wav')]
        self.plan = [*self.wav]
        self.placed = SpanMap()
        self.placed.put(ZONE, ZONE + 0x100, 'module:a')
        self.placed.put(ZONE + 0x100, ZONE + 0x200, 'module:b')
        self.placed.put(STATE, STATE + 0x40, 'module:a')
        self.placed.put(STATE + 0x80, STATE + 0xC0, 'module:b')
        self.linked = bytearray(0x500D)  # 3 bytes of padding before the tables
        self.img = bytearray(0x7041)  # actual EOF within the reserved final page

    def audit(self):
        # The tiny arrays have no stock NFP/Live memory. The complete-image
        # ownership layer is checked separately in test_alias_ownership.py.
        plan = dict(banks=self.plan,
                    compat_wav_enabled=any(b in self.plan for b in self.wav))
        targets, mandatory, extra, adapters = builder._alias_targets(self.active, plan, ())
        scan = builder.scan_physical_aliases_dual(self.img, targets, extra_text=extra)
        return builder._filter_placed_aliases(scan, bytes(self.img), self.linked, self.placed,
                                              (STATE, STATE + 0x100), mandatory, adapters)

    def test_no_external_adapters_or_partial_adapter(self):
        plan = dict(banks=[], compat_wav_enabled=False)
        targets, pages, extra, adapters = builder._alias_targets(self.active, plan, ())
        self.assertTrue(targets and pages)
        self.assertEqual((extra, adapters), ((), []))
        for banks in ([self.wav[0]], [*self.wav, self.wav[0]]):
            with self.subTest(banks=banks), self.assertRaisesRegex(ValueError, 'alias targets'):
                builder._alias_targets(self.active, dict(plan, banks=banks, compat_wav_enabled=True), ())

    def test_final_includes_every_initial_target_in_both_views(self):
        for name, lo, hi in self.active:
            for delta in VIEWS:
                with self.subTest(bank=name, view=hex(delta)):
                    materialize(self.img, WAV, lo + delta)
                    literal(self.img, TABLES + 4, hi - 1 + delta)
                    report = self.audit()
                    self.assertEqual(report['total_hits'], 2)
                    self.assertEqual(report['literal_hits'][0]['bank'], name)
                    hit, = report['movz_movk_hits']
                    self.assertEqual((hit['start_pc'], hit['pc'], hit['bank']),
                                     (hex(WAV), hex(WAV + 8), name))

    def test_unchanged_sources_are_checked_against_all_new_pages(self):
        for b in self.plan:
            for delta in VIEWS:
                with self.subTest(bank=b['name'], view=hex(delta)):
                    target = int(b['lo'], 16) + delta
                    literal(self.linked, CORE + 4, target)
                    materialize(self.linked, CORE + 32, target)
                    self.img[:len(self.linked)] = self.linked
                    report = self.audit()
                    self.assertEqual(report['total_hits'], 2)
                    self.assertEqual(report['movz_movk_hits'][0]['bank'], b['name'])
                    self.assertEqual(report['literal_hits'][0]['bank'], b['name'])

    def test_copied_state_address_replaces_an_unrelated_immediate(self):
        # MOVZ X20,low; MOVZ W8,#1; MOV X8,X20; two MOVK X8 instructions.
        # The second materialization reuses X20 with a different destination.
        for reg, mov in ((8, 0xAA1403E8), (9, 0x2A1403E9)):
            struct.pack_into('<5I', self.img, ZONE - BASE,
                             0xD2800014 | (STATE & 0xFFFF) << 5, 0x52800020 | reg, mov,
                             0xF2A00000 | (STATE >> 16 & 0xFFFF) << 5 | reg,
                             0xF2C00000 | (STATE >> 32 & 0xFFFF) << 5 | reg)
            self.linked[:20 + ZONE - BASE] = self.img[:20 + ZONE - BASE]
            report = builder.scan_physical_aliases_dual(self.img, self.active)
            hit, = report['movz_movk_hits']
            self.assertEqual((int(hit['alias_va'], 16), int(hit['start_pc'], 16)), (STATE, ZONE))
            self.assertEqual(self.audit()['total_hits'], 0)
            self.placed.put(ZONE, ZONE + 4, 'module:b')
            self.assertEqual(self.audit()['total_hits'], 1)
            self.placed.put(ZONE, ZONE + 0x100, 'module:a')

    def test_copied_foreign_address_still_fails(self):
        for view in VIEWS:
            target = CORE + view
            struct.pack_into('<4I', self.img, WAV - BASE,
                             0xD2800014 | (target & 0xFFFF) << 5, 0xAA1403E8,
                             0xF2A00008 | (target >> 16 & 0xFFFF) << 5,
                             0xF2C00008 | (target >> 32 & 0xFFFF) << 5)
            hit, = self.audit()['movz_movk_hits']
            self.assertEqual(int(hit['alias_va'], 16), target)

    def test_wav_adapter_alone(self):
        self.plan = self.wav
        self.img = bytearray(0x7041)
        materialize(self.img, WAV, CORE + VIEWS[1])
        self.assertEqual(self.audit()['total_hits'], 1)
        with self.assertRaisesRegex(ValueError, 'registered alias targets'):
            builder._alias_targets(self.active, dict(banks=[], compat_wav_enabled=True), ())

    def test_end_of_grown_code_is_word_clipped_not_page_clipped(self):
        materialize(self.img, WAV + 0x34, CORE + VIEWS[0], narrow=True)
        for odd_tail in (0, 1, 2, 3):
            self.img = self.img[:0x7040] + bytearray(odd_tail)
            self.assertEqual(self.audit()['movz_movk_hits'][0]['pc'], hex(WAV + 0x3C))
        self.img = self.img[:0x703F]
        self.assertEqual(self.audit()['total_hits'], 0)

    def test_no_register_state_across_code_ranges_or_table_data(self):
        materialize(self.img, BASE + 0x4FF8, CORE + VIEWS[0])
        self.img[0x7000:0x7004] = self.img[0x5000:0x5004]
        materialize(self.img, TABLES, CORE + VIEWS[1])
        self.assertEqual(self.audit()['total_hits'], 0)
        literal(self.img, TABLES, CORE + VIEWS[1])
        self.assertEqual(self.audit()['total_hits'], 1)

    def test_owner_boundaries_and_boot_endpoints(self):
        literal(self.linked, ZONE, STATE)
        materialize(self.linked, ZONE + 0x24, STATE + 0x40)
        literal(self.linked, BOOT, STATE)
        materialize(self.linked, BOOT + 0x10, STATE + 0x100)
        self.img[:len(self.linked)] = self.linked
        self.assertEqual(self.audit()['total_hits'], 0)
        for buf in (self.linked, self.img):
            literal(buf, ZONE + 0x100, STATE)
            materialize(buf, BOOT + 0x20, STATE + 4)
            literal(buf, ZONE + 0x50, STATE + 0x400000000)
        self.assertEqual(self.audit()['total_hits'], 3)

    def test_entire_source_must_belong_to_one_owner(self):
        # The first word of the literal is in A. The concluding MOVK is in B.
        # Neither reference is entirely owned by its putative beneficiary.
        for buf in (self.linked, self.img):
            literal(buf, ZONE + 0xFC, STATE)
        self.assertEqual(self.audit()['total_hits'], 1)
        for buf in (self.linked, self.img):
            materialize(buf, ZONE + 0xF8, STATE + 0x80)
        self.assertEqual(self.audit()['total_hits'], 1)

    def test_changed_source_reaches_unlinked_plan_and_guard_pages(self):
        self.plan.append(bank('extra', BASE + 0x9000, BASE + 0xA000, 'module:extra'))
        materialize(self.img, WAV, BASE + 0x9000 + VIEWS[0])
        literal(self.img, TABLES, builder.BOOT_MARK_FLASH[0] + VIEWS[1])
        report = self.audit()
        self.assertEqual(report['total_hits'], 2)
        self.assertEqual(report['movz_movk_hits'][0]['bank'], 'extra')
        self.assertEqual(report['literal_hits'][0]['bank'], 'boot_mark')

    def test_no_stage_one_hit_without_its_own_state_exemption_is_lost(self):
        for buf in (self.linked, self.img):
            literal(buf, ZONE, CORE + VIEWS[0])
            materialize(buf, ZONE + 16, CORE + VIEWS[1])
        self.assertEqual(self.audit()['total_hits'], 2)

    def test_new_code_may_not_borrow_a_stale_state_owner(self):
        # Even a stale map claiming the new code belongs to the state owner
        # must not permit references from appended adapter code.
        self.placed.put(WAV, WAV + 0x40, 'module:a')
        literal(self.img, WAV, STATE)
        materialize(self.img, WAV + 0x10, STATE + 4)
        self.assertEqual(self.audit()['total_hits'], 2)

    def test_rewritten_source_must_not_inherit_unchanged_movk_exemption(self):
        materialize(self.linked, ZONE, STATE)
        self.img[:len(self.linked)] = self.linked
        materialize(self.img, ZONE, STATE + 8)
        self.assertEqual(self.linked[0x4004:0x400C], self.img[0x4004:0x400C])
        self.assertEqual(self.audit()['total_hits'], 1)

    def test_existing_scratch_reference_is_not_a_blanket_exemption(self):
        scratch = builder.RETIRED_ENROLL_UX[1] + VIEWS[0]
        literal(self.linked, CORE, scratch)
        self.img[:len(self.linked)] = self.linked
        report = self.audit()
        self.assertEqual((report['total_hits'], report['inherited_outside_required']), (0, 1))
        literal(self.img, CORE, scratch + 4)
        materialize(self.img, WAV, scratch)
        self.assertEqual(self.audit()['total_hits'], 2)


if __name__ == '__main__':
    unittest.main()
