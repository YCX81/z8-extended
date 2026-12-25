# SPDX-License-Identifier: GPL-3.0-only
"""modules/hs-rate: the stock sites and the stock words that the build asserts there.

The build reads the word at each site, compares it with the table, and only
then writes the branch. The words come from the stock C 3.11 main image
(SHA-256 2b43a31c...).
"""
from __future__ import annotations

import importlib.util
import struct
import unittest
from pathlib import Path

from core.pipeline import builder

ROOT = Path(__file__).resolve().parents[1]

C40_FRACTION_VA = 0x41174B34
C40_FRACTION_WORD = 0x29402508              # ldp w8, w9, [x8]
C40_FRACTION_RESUME = 0x41174B38            # the instruction after the load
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


def load_sites():
    spec = importlib.util.spec_from_file_location(
        'z8ext_hs_rate_stock_sites', str(ROOT / 'modules/hs-rate/stock_sites.py'))
    assert spec and spec.loader, 'cannot load modules/hs-rate/stock_sites.py'
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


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
        self.assertEqual(s.STOCK_POST_LIMIT, STOCK_POST_LIMIT)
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

    def test_sites_are_distinct(self):
        s = self.sites
        calls = [va for va, _ in s.POST_LIMIT_CALLS]
        self.assertEqual(calls, sorted(calls))      # the table is in address order
        self.assertEqual(len(set(calls)), 6)
        self.assertNotIn(s.C40_FRACTION_VA, calls)


if __name__ == '__main__':
    unittest.main()
