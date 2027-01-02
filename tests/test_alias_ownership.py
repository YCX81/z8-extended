# SPDX-License-Identifier: GPL-3.0-only
"""Synthetic MAIN ownership tests. No firmware, builder or external checkout."""
from __future__ import annotations

import mmap
import struct
import unittest
import zlib

from core.pipeline.alias_ownership import private_states, scan_owned_aliases
from core.pipeline.registry import load_nfp_manifest
from core.pipeline.resources import load_resources

BASE = 0x40160000
UNCACHED, CACHED = 0x9CF600000, 0xDCF600000
CORE = 0x401A0000
FIXED, PLACED = 0x40A02000, 0x41580080
PRESS, WORK = 0x40A05C00, 0x40A06000
OG, STAR = 0x4096F000, 0x40A40000
NFP, LIVE = 'compat:nfp', 'module:live-photo'
GUARDS = (
    ('nfp_prores', 0x408C0000, 0x408C6000),
    ('nfp_anamorphic_hi', 0x40974000, 0x40976000),
    ('nfp_ap_state', 0x4097F000, 0x40980000),
    ('nfp_pixelshift', 0x40990000, 0x409B0000),
    ('nfp_quality_png', 0x40A20000, 0x40A24000),
    ('nfp_video_menu', 0x40A30000, 0x40A32000),
    ('nfp_log_workspace', 0x40B0E000, 0x40B10000),
    ('nfp_log_icons', 0x40B20000, 0x40B45000),
)


def png():
    # An uncompressed zlib stream for a synthetic three-pixel grayscale row.
    # Its IDAT tail, CRC and next chunk length form a cached address by chance.
    def chunk(tag, data):
        return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data))
    header = struct.pack('>IIBBBBB', 3, 1, 8, 0, 0, 0, 0)
    row = bytes.fromhex('7801010400fbff005a44e702810186')
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', header) +
            chunk(b'IDAT', row) + chunk(b'IEND', b''))


class StateDefinitions(unittest.TestCase):
    def test_all_registers_and_private_regions_are_unique(self):
        nfp, resources = load_nfp_manifest(), load_resources()
        ranges = private_states(resources, nfp)
        self.assertEqual(len(ranges), 13)
        self.assertEqual(sum(x[3] == 'module:live-photo' for x in ranges), 2)
        first = nfp['private_zero_ranges'][0]
        for key, value in (('lo', first['hi']), ('name', nfp['private_zero_ranges'][1]['name'])):
            with self.subTest(key=key), self.assertRaises(ValueError):
                copy = load_nfp_manifest()
                copy['private_zero_ranges'][0][key] = value
                private_states(resources, copy)
        with self.assertRaisesRegex(ValueError, 'Missing'):
            private_states(resources, {'private_zero_ranges': nfp['private_zero_ranges'][1:]})
        with self.assertRaisesRegex(ValueError, 'Missing'):
            private_states({'dram': []}, nfp)


class AliasOwnership(unittest.TestCase):
    def setUp(self):
        def sparse(end):
            data = mmap.mmap(-1, end - BASE)
            self.addCleanup(data.close)
            return data
        self.stock = sparse(0x41B00000)
        self.linked = sparse(0x41B00000)
        self.image = sparse(0x41B10000)
        self.linked_written, self.written = [], []
        self.plan = dict(banks=[], enabled_modules=['live-photo'], compat_nfp_enabled=False)
        self.targets = [GUARDS[i] for i in (2, 3, 6, 7)] + [('retired', WORK, 0x40A10000)]
        self.mandatory = set()
        self.guards = GUARDS
        self.bank('core', CORE, CORE + 4096, 'core', mandatory=True)
        self.extra = ()
        self.literals, self.mov = [], []
        self.scanned = set()

    def bank(self, name, lo, hi, owner, *, mandatory=False):
        self.plan['banks'].append(dict(name=name, owner=owner, lo=hex(lo), hi=hex(hi)))
        self.targets.append((name, lo, hi))
        if mandatory:
            for p in range(lo & ~4095, hi, 4096):
                self.mandatory.update((p + UNCACHED, p + CACHED))

    def enable_nfp(self):
        self.plan['compat_nfp_enabled'] = True
        for page in (0x40952000, 0x409FD000, 0x40A11000, 0x40AF9000, 0x40B0D000):
            self.bank('bank_' + hex(page), page, page + 4096, NFP)

    def write(self, at, data, owner):
        for buf, ledger in ((self.linked, self.linked_written), (self.image, self.written)):
            buf[at - BASE:at - BASE + len(data)] = data
            ledger.append((at, at + len(data), owner))

    def literal(self, at, address, owner):
        self.write(at, struct.pack('<Q', address), owner)
        self.literals.append(at)

    def materialize(self, at, address, owner):
        self.write(at, struct.pack('<III', 0x52800003 | (address & 65535) << 5,
                                   0xF2A00003 | (address >> 16 & 65535) << 5,
                                   0xF2C00003 | (address >> 32) << 5), owner)
        self.mov.append(at)

    def scan(self, image, targets, *, extra_text):
        """Report only the fixture sites. Decoder coverage lives in test_final_aliases."""
        self.assertIs(image, self.image)
        self.assertEqual(extra_text, self.extra)
        self.scanned = {p for _, a, b in targets for p in range(a & ~4095, b, 4096)}
        literals = [dict(src_va=hex(at), alias_va=hex(struct.unpack_from('<Q', image, at - BASE)[0]))
                    for at in self.literals]
        mov = []
        for at in self.mov:
            words = struct.unpack_from('<III', image, at - BASE)
            addr = sum((word >> 5 & 65535) << (16 * i) for i, word in enumerate(words))
            mov.append(dict(start_pc=hex(at), pc=hex(at + 8), alias_va=hex(addr)))
        return dict(banks_scanned=len(targets), alias_pages=len(self.scanned), literal_hits=literals,
                    movz_movk_hits=mov, total_hits=len(literals) + len(mov))

    def audit(self, scan=None):
        return scan_owned_aliases(self.image, self.targets, scan=scan or self.scan,
                                  mandatory_pages=self.mandatory, extra_text=self.extra,
                                  unrelocated=self.guards, plan=self.plan, linked=self.linked,
                                  stock=self.stock, linked_written=tuple(self.linked_written),
                                  written=tuple(self.written))

    def test_fixed_and_placed_without_nfp(self):
        self.materialize(FIXED, WORK + UNCACHED, LIVE)
        self.materialize(PLACED, PRESS + UNCACHED + 48, LIVE)
        report = self.audit()['ownership']
        self.assertEqual(report['additional_pages'], 26)
        self.assertEqual(report['additional_hits'], 1)
        self.assertEqual(report['by_region'], dict(movie_hook_work=1, movie_hook_press=1))
        self.assertEqual(report['by_owner'], {LIVE: 2})

    def test_21_additional_pages_and_exact_states(self):
        self.enable_nfp()
        addresses = [OG, 0x409ED000, 0x409EFFFF, 0x409FE000, STAR]
        for i, addr in enumerate(addresses):
            self.literal(FIXED + i * 8, addr + UNCACHED, NFP)
        report = self.audit()['ownership']
        self.assertEqual(report['additional_pages'], 21)
        self.assertEqual(report['additional_hits'], 5)
        self.assertEqual(report['by_owner'], {NFP: 5})
        expected = {p for i in (0, 1, 4, 5) for p in range(GUARDS[i][1], GUARDS[i][2], 4096)}
        expected.update([OG, 0x409ED000, 0x409EE000, 0x409EF000, 0x409FE000, STAR, PRESS & ~4095])
        self.assertEqual(len(expected), 21)
        self.assertTrue(expected <= self.scanned)

    def test_no_live_no_nfp(self):
        self.plan['enabled_modules'] = []
        self.assertEqual(self.audit()['ownership']['checked'], 0)
        self.literal(PLACED, WORK + UNCACHED, LIVE)
        with self.assertRaisesRegex(ValueError, 'enabled writer'):
            self.audit()

    def test_disabled_nfp_and_wrong_owner(self):
        self.literal(PLACED, OG + UNCACHED, LIVE)
        with self.assertRaisesRegex(ValueError, 'enabled writer'):
            self.audit()
        self.enable_nfp()
        with self.assertRaisesRegex(ValueError, 'crosses'):
            self.audit()

    def test_split_literal_requires_stock_and_both_ledgers(self):
        self.enable_nfp()
        self.literal(FIXED, OG + UNCACHED, NFP)
        self.linked_written[:] = self.written[:] = [(FIXED, FIXED + 4, NFP)]
        with self.assertRaisesRegex(ValueError, 'Unowned'):
            self.audit()
        p = FIXED + 4 - BASE
        self.stock[p:p + 4] = self.linked[p:p + 4]
        self.assertEqual(self.audit()['ownership']['unwritten_stock_bytes'], 4)
        self.linked_written.clear()
        with self.assertRaisesRegex(ValueError, 'Unowned'):
            self.audit()

    def test_partial_mov_requires_identical_coverage(self):
        self.enable_nfp()
        self.materialize(PLACED, OG + UNCACHED, NFP)
        p = PLACED - BASE
        self.stock[p + 4:p + 12] = self.linked[p + 4:p + 12]
        self.linked_written[:] = self.written[:] = [(PLACED, PLACED + 8, NFP)]
        self.assertEqual(self.audit()['ownership']['unwritten_stock_bytes'], 4)
        self.written[:] = [(PLACED, PLACED + 4, NFP), (PLACED + 8, PLACED + 12, NFP)]
        with self.assertRaisesRegex(ValueError, 'coverage changed'):
            self.audit()

    def test_stock_only_source_does_not_prove_ownership(self):
        self.literal(FIXED, WORK + UNCACHED, LIVE)
        p = FIXED - BASE
        self.stock[p:p + 8] = self.linked[p:p + 8]
        with self.assertRaisesRegex(ValueError, 'enabled writer'):
            self.audit()

    def test_changed_source_and_foreign_writer_inside_chain(self):
        self.materialize(PLACED, WORK + UNCACHED, LIVE)
        p = PLACED - BASE
        self.linked[p] ^= 1
        with self.assertRaisesRegex(ValueError, 'changed alias'):
            self.audit()
        self.linked[p] ^= 1
        for ledger in (self.linked_written, self.written):
            original = ledger[:]
            ledger[:] = [(PLACED, PLACED + 4, LIVE), (PLACED + 4, PLACED + 8, NFP),
                         (PLACED + 8, PLACED + 12, LIVE)]
            with self.assertRaisesRegex(ValueError, 'crosses'):
                self.audit()
            ledger[:] = original

    def test_copied_register_chain_requires_the_original_writer(self):
        # The scanner reports the original MOVZ, even when MOVK updates a copy.
        address = WORK + UNCACHED
        start = PLACED + 0x40
        self.write(start, struct.pack('<5I', 0xD2800014 | (address & 65535) << 5,
                                      0x52800028, 0xAA1403E8,
                                      0xF2A00008 | (address >> 16 & 65535) << 5,
                                      0xF2C00008 | (address >> 32) << 5), LIVE)

        def copied(*args, **kwargs):
            result = self.scan(*args, **kwargs)
            result['movz_movk_hits'].append(dict(start_pc=hex(start), pc=hex(start + 16), alias_va=hex(address)))
            result['total_hits'] = 1
            return result

        self.assertEqual(self.audit(copied)['ownership']['checked'], 1)
        self.linked_written[:] = [(start, start + 4, 'core'), (start + 4, start + 20, LIVE)]
        with self.assertRaisesRegex(ValueError, 'crosses core'):
            self.audit(copied)
        self.linked_written.pop(0)
        with self.assertRaisesRegex(ValueError, 'Unowned'):
            self.audit(copied)

    def test_no_whole_page_or_cached_exemption(self):
        self.enable_nfp()
        self.literals.append(FIXED)
        for addr in (STAR + 1 + UNCACHED, STAR + CACHED, 0x409FDEFF + UNCACHED,
                     PRESS - 1 + UNCACHED, 0x408C0010 + UNCACHED):
            self.linked_written.clear()
            self.written.clear()
            self.write(FIXED, struct.pack('<Q', addr), NFP)
            with self.subTest(addr=hex(addr)), self.assertRaisesRegex(ValueError, 'Unknown'):
                self.audit()

    def test_zero_range_checked_in_full_without_references(self):
        for data in (self.stock, self.linked, self.image):
            data[WORK - BASE + 0x9FFF] = 1
            with self.assertRaisesRegex(ValueError, 'private zero'):
                self.audit()
            data[WORK - BASE + 0x9FFF] = 0
        for ledger in (self.linked_written, self.written):
            ledger.append((STAR, STAR + 1, NFP))
            with self.assertRaisesRegex(ValueError, 'private zero'):
                self.audit()
            ledger.clear()
        self.bank('overlap', STAR, STAR + 1, 'core')
        with self.assertRaisesRegex(ValueError, 'private zero'):
            self.audit()

    def test_unchanged_mandatory_hits_preserved_for_existing_gate(self):
        self.literal(FIXED, CORE + CACHED, LIVE)
        self.materialize(PLACED, CORE + UNCACHED, LIVE)
        audit = self.audit()
        self.assertEqual(audit['total_hits'], 2)
        self.assertEqual(audit['ownership']['checked'], 0)
        self.assertEqual(len(audit['literal_hits']), 1)
        self.assertEqual(len(audit['movz_movk_hits']), 1)

    def test_overlay_and_extension_cannot_inherit(self):
        start = BASE + len(self.linked)
        self.bank('wav_adapter', start, start + 4096, 'compat:wav', mandatory=True)
        with self.assertRaisesRegex(ValueError, 'executable'):
            self.audit()
        self.extra = ((start, start + 4096),)
        self.literals.append(start)
        struct.pack_into('<Q', self.image, start - BASE, WORK + UNCACHED)
        with self.assertRaisesRegex(ValueError, 'changed alias'):
            self.audit()

    def test_reject_missing_coverage_and_overlapping_ledger(self):
        def incomplete(*args, **kwargs):
            result = self.scan(*args, **kwargs)
            result['alias_pages'] -= 1
            return result
        with self.assertRaisesRegex(ValueError, 'Incomplete physical'):
            self.audit(scan=incomplete)
        self.guards = GUARDS[1:]
        with self.assertRaisesRegex(ValueError, 'unrelocated'):
            self.audit()
        self.guards = GUARDS
        self.mandatory.remove(CORE + CACHED)
        with self.assertRaisesRegex(ValueError, 'mandatory'):
            self.audit()
        self.mandatory.add(CORE + CACHED)
        self.written = [(FIXED, FIXED + 8, NFP), (FIXED + 4, FIXED + 12, LIVE)]
        with self.assertRaisesRegex(ValueError, 'overlapping'):
            self.audit()

    def install_png(self, at):
        data = png()
        for buf in (self.stock, self.linked, self.image):
            buf[at - BASE:at - BASE + len(data)] = data
        src = at + len(data) - 17
        self.assertEqual(src % 4, 0)
        self.literals.append(src)
        dest = struct.unpack_from('<Q', self.image, src - BASE)[0] - CACHED
        self.bank('cjk_ext_1', dest & ~4095, (dest & ~4095) + 4096, 'core')

    def test_only_unchanged_stock_png_with_intact_chunks(self):
        at = 0x41800001
        self.install_png(at)
        self.assertEqual(self.audit()['ownership']['by_region'], {'stock_png': 1})
        self.image[at + 21 - BASE] ^= 1
        with self.assertRaisesRegex(ValueError, 'Changed'):
            self.audit()
        self.image[at + 21 - BASE] ^= 1
        self.written.append((at, at + 1, 'core'))
        with self.assertRaisesRegex(ValueError, 'Changed'):
            self.audit()
        self.written.clear()
        for data in (self.stock, self.linked, self.image):
            data[at + 21 - BASE] ^= 1
        with self.assertRaisesRegex(ValueError, 'chunk boundary'):
            self.audit()

    def test_cjk_bank_does_not_exempt_a_plain_literal(self):
        dest = 0x408C6000
        self.bank('cjk_ext_1', dest, dest + 4096, 'core')
        self.literal(PLACED, dest + CACHED, LIVE)
        with self.assertRaisesRegex(ValueError, 'No stock PNG'):
            self.audit()

    def test_truncation_and_ambiguous_configuration(self):
        stock, self.stock = self.stock, b''
        with self.assertRaisesRegex(ValueError, 'equal stock'):
            self.audit()
        self.stock = stock
        self.plan['enabled_modules'] = 'live-photo-disabled'
        with self.assertRaisesRegex(ValueError, 'Ambiguous'):
            self.audit()

    def test_png_inside_executable_is_rejected(self):
        self.install_png(FIXED + 1)
        with self.assertRaisesRegex(ValueError, 'executable stock PNG'):
            self.audit()


if __name__ == '__main__':
    unittest.main()
