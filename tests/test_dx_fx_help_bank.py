# SPDX-License-Identifier: GPL-3.0-only
"""Placement rules for the dx-fx help strings.

.menu_aux has 144 bytes left on a stock build with --enable usb-diag. The dx-fx
help entry must therefore not grow .menu_help.tc / .menu_help.ja, which the
linker script places in .menu_aux. Its traditional-Chinese and Japanese arrays
use their own sections, and the linker script puts those sections at the tail of
reserve_font_a next to the other dx-fx data.
"""
from __future__ import annotations

import importlib.util
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HELP_INC = ROOT / 'core/runtime/ext_menu/ext_help.inc'
HELP_H = ROOT / 'core/runtime/ext_menu/ext_help.h'
BUILDER = ROOT / 'core/pipeline/builder.py'
TABLES = ROOT / 'core/runtime/ext_menu/gen_ext_menu_tables.py'

TC_SECTION = '.dx_fx_help.tc'
JA_SECTION = '.dx_fx_help.ja'
RELOCATED = r'HELP_RELOCATED\(tc_sec, ja_sec, name, en, sc, tc, ja\)'


def _block(text: str, name: str) -> str:
    """Return the body of the linker-script output section '  .<name> ...' up to its closing brace."""
    start = text.index(f'\n  .{name} ')
    end = text.index('\n  }}', start)
    return text[start:end]


class DxHelpBankTests(unittest.TestCase):
    def test_dx_fx_help_line_uses_its_own_cjk_sections(self) -> None:
        line = next(l for l in HELP_INC.read_text(encoding='utf-8').splitlines() if 'dx_fx' in l)
        self.assertTrue(line.startswith(f'HELP_RELOCATED("{TC_SECTION}", "{JA_SECTION}", dx_fx, '), line[:80])

    def test_every_help_line_is_one_of_the_two_macros(self) -> None:
        for line in HELP_INC.read_text(encoding='utf-8').splitlines():
            if line.strip() and not line.startswith('/*'):
                self.assertRegex(line, r'^(HELP|HELP_RELOCATED)\(', line[:60])

    def test_help_macro_places_relocated_arrays_in_the_named_sections(self) -> None:
        header = HELP_H.read_text(encoding='utf-8')
        self.assertIn('__attribute__((section(".menu_help.tc")))', header)
        self.assertIn('__attribute__((section(".menu_help.ja")))', header)
        self.assertRegex(header, r'#define ' + RELOCATED + r' \\')
        self.assertRegex(header, r'name##_tc\[\] __attribute__\(\(section\(tc_sec\)\)\)')
        self.assertRegex(header, r'name##_ja\[\] __attribute__\(\(section\(ja_sec\)\)\)')
        # The enum and the label index must still see the relocated entry.
        self.assertRegex(header, r'#define ' + RELOCATED + r' H_##name,')
        self.assertRegex(header, r'#define ' + RELOCATED + r' \[H_##name\] =')
        self.assertEqual(header.count('#undef HELP_RELOCATED'), 3)

    def test_linker_places_dx_fx_help_in_reserve_font_a_not_menu_aux(self) -> None:
        script = BUILDER.read_text(encoding='utf-8')
        font_a = _block(script, 'reserve_font_a')
        menu_aux = _block(script, 'menu_aux')
        self.assertIn(f'*v71nf_ext_ext_menu_ui.c.o({TC_SECTION} {JA_SECTION})', font_a)
        self.assertNotIn(TC_SECTION, menu_aux)
        self.assertNotIn(JA_SECTION, menu_aux)
        # .reserve_font_a precedes .menu_aux in script order, so its pattern wins.
        self.assertLess(script.index('\n  .reserve_font_a '), script.index('\n  .menu_aux '))

    def test_glyph_audit_still_sees_relocated_help_rows(self) -> None:
        spec = importlib.util.spec_from_file_location('gen_ext_menu_tables', TABLES)
        gen = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(gen)
        rows = ('HELP(vertical, "a", "b", "c", "d")\n'
                + f'HELP_RELOCATED("{TC_SECTION}", "{JA_SECTION}", dx_fx, "e", "f", "g", "h")\n')
        rewritten = gen.help_rows_as_label4(rows).splitlines()
        self.assertEqual(rewritten, ['LABEL4("a", "b", "c", "d")',
                                     'LABEL4("e", "f", "g", "h")'])

    def test_every_real_help_row_is_rewritten(self) -> None:
        spec = importlib.util.spec_from_file_location('gen_ext_menu_tables', TABLES)
        gen = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(gen)
        inc = (ROOT / 'core/runtime/ext_menu/ext_help.inc').read_text(encoding='utf-8')
        rows = [ln for ln in inc.splitlines() if ln.startswith('HELP')]
        self.assertGreater(len(rows), 90)
        for out in gen.help_rows_as_label4(inc).splitlines():
            if 'LABEL4(' in out:
                self.assertTrue(out.startswith('LABEL4(\"'), out[:60])
        self.assertEqual(gen.help_rows_as_label4(inc).count('LABEL4('), len(rows))


if __name__ == '__main__':
    unittest.main()
