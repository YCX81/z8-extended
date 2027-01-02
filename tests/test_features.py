# SPDX-License-Identifier: GPL-3.0-only
"""What a module.json may say about settings, menu, events and hooks, and what the build makes of it."""
from __future__ import annotations

import copy
import importlib.util
import itertools
import os
import re
import subprocess
import tempfile
import unittest
from pathlib import Path

from arm64_asm import find_tool
from core.pipeline import features, zone
from core.pipeline.ownership import BASE, Area, Hook, WriteLedger, mov_pair
from core.pipeline.registry import REPO_ROOT, audit_bank_overlaps, build_plan, collect_banks, load_registry
from core.pipeline.resources import all_areas, areas_for_plan, audit_areas, audit_shared_hooks, load_patch_sites, load_resources

MANIFESTS = zone.load_manifests(REPO_ROOT)
# The build draws the real ones, which need the stock firmware.
ICONS = {name: b'png' for m in MANIFESTS.values() for name in m.get('icons', {})}
FOUR = {n: str(n) for n in features.LANGUAGES}
CONFIG = {'magic': 'DEM1', 'apply': 'demo_apply', 'values': [{'key': 'mode', 'max': 2}, {'key': 'extra', 'max': 1}]}
MODE = {'key': 'mode', 'title': FOUR, 'help': 'one\ntwo', 'choices': ['Off', FOUR, '2']}
EXTRA = {'key': 'extra', 'title': 'Extra', 'help': FOUR}
STATUS = {'show': 'demo_status', 'title': 'Status', 'help': 'Read only'}
PAGE = {'title': 'Demo', 'help': 'Help', 'rows': [MODE, EXTRA, STATUS]}
GOOD = {'config': CONFIG, 'menu': PAGE, 'events': {'card': 'demo_card', 'tick': 'demo_tick'}}


def without(entry: dict, key: str) -> dict:
    return {k: v for k, v in entry.items() if k != key}


class CheckTests(unittest.TestCase):
    def refused(self, message: str, *changes: dict) -> None:
        for change in changes:
            with self.subTest(change):
                found = features.check({**GOOD, **change})
                self.assertEqual(len(found), 1, found)
                self.assertRegex(found[0], message)

    def rows(self, *rows: object) -> dict:
        return {'menu': {**PAGE, 'rows': list(rows)}}

    def test_good(self):
        for manifest in (GOOD, {}, {'config': CONFIG}, {'config': CONFIG, 'menu': MODE}, {'menu': STATUS}, {'events': GOOD['events']},
                         {'config': CONFIG, 'menu': {**PAGE, 'show': 'demo_root'}}, *MANIFESTS.values()):
            self.assertEqual(features.check(manifest), [])

    def test_config(self):
        self.refused('^config needs a magic of 4 characters', *({'config': c} for c in (
            {}, without(CONFIG, 'apply'), {**CONFIG, 'more': 1}, {**CONFIG, 'magic': 'DEMO1'}, {**CONFIG, 'magic': 'dem1'}, {**CONFIG, 'magic': 1},
            {**CONFIG, 'apply': 'a b'}, {**CONFIG, 'values': {}})))
        self.refused('^a config value needs a key and max from 1 to 254$', *({'config': {**CONFIG, 'values': [v]}} for v in (
            'mode', {'key': 'mode'}, {'key': 'Mode', 'max': 1}, {'key': '1mode', 'max': 1}, {'key': 1, 'max': 1}, {'key': 'mode', 'max': 0},
            {'key': 'mode', 'max': 255}, {'key': 'mode', 'max': True}, {'key': 'mode', 'max': '1'}, {'key': 'mode', 'max': 1, 'default': 1})))
        many = [{'key': f'k{i}', 'max': 1} for i in range(features.MAX_VALUES + 1)]
        for values in ([], many, [many[0], many[0]]):
            self.assertEqual(features.check({'config': {**CONFIG, 'values': values}}), ['config needs 1 to 16 values with different keys'])
        for highest in (1, 254):
            self.assertEqual(features.check({'config': {**CONFIG, 'values': [{**v, 'max': highest} for v in many[:-1]]}}), [])

    def test_page(self):
        self.refused('^a menu page has 1 to 13 rows$', self.rows(), self.rows(*[EXTRA] * 14), {'menu': {**PAGE, 'rows': EXTRA}})
        self.assertEqual(features.check({**GOOD, **self.rows(*[EXTRA] * 13)}), [])
        self.refused('^menu needs title, help and at most show$', {'menu': without(PAGE, 'help')}, {'menu': {**PAGE, 'key': 'mode'}})
        self.refused('^menu needs title, help and either key with choices or show$', {'menu': {}}, {'menu': []}, {'menu': without(MODE, 'title')})

    def test_row(self):
        self.refused('^row 2 needs title, help and either key with choices or show$', *(self.rows(MODE, r) for r in (
            'text', without(EXTRA, 'title'), without(EXTRA, 'help'), without(EXTRA, 'key'), {**EXTRA, 'show': 'f'}, {**STATUS, 'choices': ['a', 'b']})))
        self.refused('^row 1: other is not a config value$', self.rows({**MODE, 'key': 'other'}))
        self.refused('^menu: mode is not a config value$', {'config': {**CONFIG, 'values': CONFIG['values'][1:]}, 'menu': MODE})
        self.refused('^row 1: mode needs one text for each value from 0 to 2$', *(self.rows(r) for r in (
            without(MODE, 'choices'), {**MODE, 'choices': ['a', 'b']}, {**MODE, 'choices': ['a', 'b', 'c', 'd']}, {**MODE, 'choices': 'abc'},
            {**MODE, 'choices': ['a', 'b', '']}, {**MODE, 'choices': ['a', 'b', without(FOUR, 'ja')]})))
        self.refused('^row 1: show must be a function$', self.rows({**STATUS, 'show': 'a b'}))
        self.refused('^menu: show must be a function$', {'menu': {**PAGE, 'show': '1'}})

    def test_texts_need_every_language(self):
        for language in features.LANGUAGES:
            for key in ('title', 'help'):
                self.refused('^row 1: a text is a string or an object with en, sc, tc, ja$', self.rows({**EXTRA, key: without(FOUR, language)}),
                             self.rows({**EXTRA, key: {**FOUR, language: ''}}))
                self.refused('^menu: a text is a string or an object', {'menu': {**PAGE, key: without(FOUR, language)}})
        self.refused('^row 1: a text is', *(self.rows({**EXTRA, 'title': t}) for t in ('', None, 1, ['a'], {**FOUR, 'ko': 'x'})))

    def test_lengths(self):
        # A row is the title, two characters and the longest choice, or 31 characters that a function may write.
        for row, room in ((EXTRA, 62 - 2 - 3), ({**EXTRA, 'choices': ['a', {**FOUR, 'ja': 'x' * 40}]}, 20), (STATUS, 62 - 2 - 31)):
            for language in features.LANGUAGES:
                self.assertEqual(features.check({**GOOD, **self.rows({**row, 'title': {**FOUR, language: '字' * room}})}), [])
                self.refused('^row 1: the row is longer than 62 characters$', self.rows({**row, 'title': {**FOUR, language: '字' * (room + 1)}}))
        self.refused('^menu: the row is longer', {'menu': {**PAGE, 'title': 'x' * 30}})
        for language in features.LANGUAGES:
            self.assertEqual(features.check({**GOOD, **self.rows({**EXTRA, 'help': {**FOUR, language: ('字' * 40 + '\n') * 3}})}), [])
            self.refused('^row 1: a line of the help is longer than 40 characters$', self.rows({**EXTRA, 'help': {**FOUR, language: 'a\n' + '字' * 41}}))

    def test_events(self):
        self.refused('^events are start, shutdown, resume, card, tick, body_tick, each with one function$', *({'events': e} for e in (
            {'boot': 'f'}, {'card': 'f', 'Card': 'f'}, {'card': 'a b'}, {'card': ['f', 'g']}, ['card'])))
        self.assertEqual(features.check({'events': dict.fromkeys(features.EVENTS, 'f')}), [])

    def test_wrong_types_are_reported(self):
        def change(value: object, path: tuple, new: object) -> object:
            if not path:
                return new
            out = copy.copy(value)
            out[path[0]] = change(value[path[0]], path[1:], new)
            return out

        for path in (('config',), ('config', 'magic'), ('config', 'values'), ('config', 'values', 0), ('config', 'values', 0, 'key'), ('config', 'values', 0, 'max'),
                     ('menu', 'rows'), ('menu', 'rows', 0), ('menu', 'rows', 0, 'key'), ('menu', 'rows', 0, 'choices'), ('menu', 'title'), ('events', 'card'), ('config', 'apply')):
            for new in ([], {}, [[]], 1.5, None, True):
                with self.subTest(path=path, new=new):
                    try:
                        self.assertTrue(features.check(change(GOOD, path, new)))
                    except TypeError as e:
                        self.fail(f'a wrong type must be reported, not raised: {e}')

    def test_unknown_types_in_a_manifest(self):
        for key in ('config', 'menu', 'events', 'absent'):
            self.assertEqual(zone.check_manifest({**MANIFESTS['hs-rate'], key: [1]}, REPO_ROOT / 'modules/hs-rate'),
                             [f'hs-rate/module.json: {key} has the wrong type'])

    def test_units_and_exports_are_text(self):
        for key in ('units', 'include', 'exports'):
            for new in (None, True, ['x'], 1):
                with self.subTest(key=key, new=new):
                    self.assertTrue(zone.check_manifest({**MANIFESTS['dx-fx'], key: [new]}, REPO_ROOT / 'modules/dx-fx'))

    def test_files_and_magics_differ(self):
        def module(magic: str) -> dict:
            return {'config': {**CONFIG, 'magic': magic}}

        self.assertEqual(features.check_all({'one': module('ONE1'), 'two': module('TWO1'), 'none': {}}), [])
        self.assertEqual(features.check_all({'one': module('ONE1'), 'two': module('ONE1')}), ['two and one both use the settings file ONE1'])
        # Names are cut to seven characters. The digit behind them tells the two files of a module apart.
        self.assertEqual(features.check_all({'long-name-a': module('ONE1'), 'long-name-b': module('TWO1')}),
                         ['long-name-b and long-name-a both use the settings file LONGNAM'])
        for name in sorted(features.RESERVED_FILES):
            self.assertEqual(features.check_all({name.lower(): module('ONE1')}), [f'{name.lower()} and the core both use the settings file {name}'])
        self.assertEqual(features.check_all({'sq': {}}), [])
        self.assertEqual(features.check_all(MANIFESTS), [])

    def test_reserved_files_are_those_of_the_core(self):
        used = {n for top in ('core', 'modules') for p in (REPO_ROOT / top).rglob('*') if p.suffix in ('.c', '.h', '.inc')
                for n in re.findall(r'(?<![A-Z0-9_])([A-Z0-9]{1,7})[01]\.CFG\b', p.read_text(encoding='utf-8', errors='replace'))}
        self.assertGreater(len(used), 5)
        self.assertEqual(sorted(used - features.RESERVED_FILES), [])

    def test_file_stem(self):
        for mid, stem in (('hs-rate', 'HSRATE'), ('video-dual-card', 'VIDEODU'), ('dx-fx', 'DXFX'), ('dx-fx-sim', 'DXFXSIM'), ('a', 'A'), ('c64-x', 'C64X')):
            self.assertEqual(features.file_stem(mid), stem)


class GenerateTests(unittest.TestCase):
    """The tables of a selection. The compiler sees them with the flags of the build."""

    def tables(self, modules: list[str], manifests: dict[str, dict]) -> str:
        return features.generate_c(modules, manifests, ICONS)

    def compile(self, *sources: str) -> None:
        clang = find_tool('clang')
        if not clang:
            self.skipTest('needs clang')
        with tempfile.TemporaryDirectory() as tmp:
            paths = [Path(tmp, f'{i}.c') for i in range(len(sources))]
            for path, text in zip(paths, sources):
                path.write_text(text, encoding='utf-8')
            r = subprocess.run([clang, *zone.CFLAGS, '-fsyntax-only', '-I', str(REPO_ROOT / 'core/include'), *map(str, paths)], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)

    def numbers(self, text: str) -> tuple[int, int, int]:
        """Modules, modules with a menu, event handlers."""
        return tuple(int(re.search(rf'\b{n} = (\d+)', text)[1]) for n in ('z8_feature_count', 'z8_feature_menus', 'z8_feature_event_count'))

    def test_selections(self):
        settings_only = {'config': {**CONFIG, 'magic': 'SET1', 'apply': 'set_apply'}}
        show_only = {'menu': {**STATUS, 'show': 'show_status', 'title': 'a "b" \\ c'}}
        events_only = {'events': {'tick': 'ev_tick', 'start': 'ev_start'}}
        extra = {'demo': GOOD, 'settings': settings_only, 'show': show_only, 'events': events_only, 'nothing': {}}
        shipped = [m for m in MANIFESTS if m != 'dx-fx-sim']      # verification builds only
        cases = [([], MANIFESTS, (0, 0, 0)), (['burst-precapture'], MANIFESTS, (1, 1, 0)), (['dx-fx'], MANIFESTS, (1, 1, 0)), (shipped, MANIFESTS, (8, 7, 15)), (list(MANIFESTS), MANIFESTS, (9, 8, 15)),
                 (['demo'], extra, (1, 1, 2)), (['settings'], extra, (1, 0, 0)), (['events'], extra, (0, 0, 2)), (list(extra), extra, (3, 2, 4))]
        texts = [self.tables(modules, manifests) for modules, manifests, _ in cases]
        self.assertEqual([self.numbers(t) for t in texts], [n for _, _, n in cases])
        self.compile(*texts)

    def test_nested_subpages(self):
        bp = MANIFESTS['burst-precapture']
        self.assertEqual(features.check(bp), [])
        self.assertEqual(len(bp['menu']['rows']), 3)
        self.assertEqual([len(r.get('rows', ())) for r in bp['menu']['rows']], [0, 4, 8])
        all_en = {t['en'] for t in features.texts(bp)}
        self.assertTrue({'CL/CH Pre-Capture', 'CH Speeds', 'CL Speeds', 'CH 20 fps', 'CL 1 fps'} <= all_en)
        generated = self.tables(['burst-precapture'], MANIFESTS)
        # Shared choice arrays are deduplicated (one OFF_ON + one STOCK_CUSTOM).
        self.assertEqual(len(re.findall(r'^static const Z8Text c\d+\[\]', generated, re.MULTILINE)), 2)
        self.compile(generated)

        cfg = {'magic': 'SUB1', 'apply': 'sub_apply', 'values': [{'key': 'a', 'max': 1}]}
        leaf = {'title': 'Leaf', 'help': 'Leaf help', 'key': 'a'}
        bad_empty = {'config': cfg, 'menu': {'title': 'Top', 'help': 'Top help', 'rows': [{'title': 'Sub', 'help': 'Sub help', 'rows': []}]}}
        bad_key = {'config': cfg, 'menu': {'title': 'Top', 'help': 'Top help', 'rows': [{'title': 'Sub', 'help': 'Sub help', 'key': 'a', 'rows': [leaf]}]}}
        bad_many = {'config': cfg, 'menu': {'title': 'Top', 'help': 'Top help', 'rows': [{'title': 'Sub', 'help': 'Sub help', 'rows': [leaf] * (features.MAX_ROWS + 1)}]}}
        bad_deep = {'config': cfg, 'menu': {'title': 'Top', 'help': 'Top help', 'rows': [{'title': 'Sub', 'help': 'Sub help', 'rows': [{'title': 'Deep', 'help': 'Deep help', 'rows': [leaf]}]}]}}
        self.assertTrue(features.check(bad_empty))
        self.assertTrue(features.check(bad_key))
        self.assertTrue(features.check(bad_many))
        self.assertTrue(features.check(bad_deep))

    def test_modules_with_a_menu_come_first(self):
        manifests = {'settings': {'config': CONFIG}, 'menu': {'menu': STATUS}, 'both': {'config': {**CONFIG, 'magic': 'BOT1'}, 'menu': MODE}}
        text = self.tables(list(manifests), manifests)
        self.assertEqual(re.findall(r'/\* (\S+) \*/ \{', text), ['menu', 'both', 'settings'])
        self.assertEqual(self.numbers(text), (3, 2, 0))

    def test_contents(self):
        text = self.tables(['demo'], {'demo': GOOD})
        entry, = re.findall(r'/\* demo \*/ (.*)', text)
        magic = int.from_bytes(b'DEM1', 'little')
        self.assertTrue(entry.startswith('{demo_apply, '), entry)
        self.assertTrue(entry.endswith(f', 3, {magic:#x}u, "DEMO", 2, {{2, 1}}}},'), entry)
        # A page without `show` tells whether any setting differs from stock.
        self.assertIn(', NULL, NULL, 0, 255, 0, 0}, ', entry)
        self.assertIn('u"one\\ntwo"', text)
        rows = re.findall(r'^    \{\{t.*\}', text, re.MULTILINE)
        self.assertEqual([r.rsplit('}, ', 1)[1] for r in rows], [f'{c}, NULL, NULL, 0, {v}, {n}, {switch}}}' for c, v, n, switch in (('c0', 0, 3, 0), ('c1', 1, 2, 1))]
                         + ['NULL, demo_status, NULL, 0, 0, 0, 0}'])
        self.assertEqual(re.findall(r'\{Z8_EVENT_(\w+), (\w+)\}', text), [('CARD', 'demo_card'), ('TICK', 'demo_tick')])

    def test_events_follow_the_order_of_the_modules(self):
        manifests = {m: {'events': {'tick': f'{m}_tick', 'start': f'{m}_start'}} for m in ('one', 'two')}
        text = self.tables(['two', 'one'], manifests)
        self.assertEqual(re.findall(r'\{Z8_EVENT_\w+, (\w+)\}', text), ['two_start', 'two_tick', 'one_start', 'one_tick'])

    def test_main_list_is_full(self):
        manifests = {f'm{i}': {'menu': STATUS} for i in range(21)}
        for n in (5, 6, 7, 8, 20):
            self.assertEqual(self.numbers(self.tables(list(manifests)[:n], manifests)), (n, n, 0))
        with self.assertRaisesRegex(ValueError, 'room for 20 modules, but 21 are selected'):
            self.tables(list(manifests), manifests)

    def test_functions(self):
        self.assertEqual(features.functions(GOOD), ['demo_apply', 'demo_card', 'demo_status', 'demo_tick'])
        self.assertEqual(features.functions({}), [])
        handler = {'hooks': [{'handler': 'demo_hook'}], 'exports': ['demo_get']}
        self.assertEqual(zone.entry_points({**GOOD, **handler}), {'demo_apply', 'demo_card', 'demo_status', 'demo_tick', 'demo_hook', 'demo_get'})


class CharacterTests(unittest.TestCase):
    def test_shown_characters(self):
        with tempfile.TemporaryDirectory() as tmp:
            for rel, text in (('core/a/menu.c', 'LABEL4("On", "开", "開", "オ")\n/* LABEL4("a", "注", "b", "c") */ // L("a", "释", "b", "c")\n'
                                                'x(u"é",\n  u"中\\"文", u"b", u"\\nン");\nputs("单");\n'),
                              ('modules/b/help.inc', 'HELP(name, "a", "帮", "幫", "ヘ")\n'), ('modules/b/tool.py', '"a", "工", "b", "c"')):
                Path(tmp, rel).parent.mkdir(parents=True, exist_ok=True)
                Path(tmp, rel).write_text(text, encoding='utf-8')
            shown = features.shown_characters(Path(tmp), {'demo': {'menu': {**STATUS, 'title': {**FOUR, 'tc': '題z'}, 'help': '°'}}})
        self.assertEqual({k: set(v) for k, v in shown.items()}, {'en': set('é°'), 'sc': set('开中文帮°'), 'tc': set('開幫題°'), 'ja': set('オンヘ°')})
        self.assertTrue(all(v == ''.join(sorted(v)) for v in shown.values()))

    def test_menus_of_this_repository(self):
        shown = features.shown_characters(REPO_ROOT, MANIFESTS)
        for m in MANIFESTS.values():
            for t in features.texts(m):
                for language in features.LANGUAGES:
                    self.assertLessEqual({c for c in t[language] if ord(c) > 127}, set(shown[language]))
        # The glyph audit reads the help of the core menu as labels too, without losing a line.
        spec = importlib.util.spec_from_file_location('gen_ext_menu_tables', REPO_ROOT / 'core/runtime/ext_menu/gen_ext_menu_tables.py')
        gen = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(gen)
        menu = REPO_ROOT / 'core/runtime/ext_menu/ext_menu_ui.c'
        all_text = gen.menu_texts(menu)
        lines = [ln for ln in menu.with_name('ext_help.inc').read_text(encoding='utf-8').splitlines() if ln.startswith('HELP')]
        labels = all_text.splitlines()[-len(lines):]
        self.assertGreater(len(lines), 50)
        self.assertGreater(all_text.count('LABEL4('), 100)
        self.assertTrue(all(ln.startswith('LABEL4("') for ln in labels), [ln[:40] for ln in labels if not ln.startswith('LABEL4("')])

    def test_label_source(self):
        text = features.label_source({'demo': GOOD})
        self.assertEqual(text.count('LABEL4('), len(features.OFF_ON) + len(features.STOCK_CUSTOM) + len(features.texts(GOOD)))
        self.assertIn('LABEL4("one\\ntwo", "one\\ntwo", "one\\ntwo", "one\\ntwo")\n', text)


MOVZ_X9 = 0xD2800000 | 0x1234 << 5 | 9
MOVK_X9 = 0xF2A00000 | 0x40AB << 5 | 9


def code(*words: int) -> bytes:
    return b''.join(w.to_bytes(4, 'little') for w in words)


class HookKindTests(unittest.TestCase):
    AT, TARGET = 0x40400000, 0x41367ABC

    def test_mov_pair(self):
        nop = 0xD503201F
        self.assertEqual(mov_pair(code(MOVZ_X9, MOVK_X9)), (9, 0x40AB1234))
        self.assertEqual(mov_pair(code(MOVZ_X9, nop, MOVK_X9)), (9, 0x40AB1234))
        for bad in (code(MOVZ_X9), code(MOVK_X9, MOVZ_X9), code(MOVZ_X9, MOVK_X9 + 1), code(MOVZ_X9, MOVZ_X9), code(MOVZ_X9, MOVK_X9, nop), b'',
                    code(MOVZ_X9 & 0x7FFFFFFF, MOVK_X9 & 0x7FFFFFFF), code(MOVZ_X9, MOVK_X9 | 1 << 22), code(MOVZ_X9 | 1 << 21, MOVK_X9)):
            self.assertIsNone(mov_pair(bad), bad.hex())

    def test_address_in_code(self):
        middle = 0xD2804292
        for stock in (code(MOVZ_X9, MOVK_X9), code(MOVZ_X9, middle, MOVK_X9)):
            hook = Hook(self.AT, 'h', self.TARGET, 'ADDR', len(stock))
            self.assertEqual(hook.size, len(stock))
            new = hook.encode(stock + bytes(8))
            self.assertEqual((len(new), mov_pair(new)), (len(stock), (9, self.TARGET)))
            # Whatever the compiler put between the two halves stays.
            self.assertEqual(new[4:-4], stock[4:-4])
            self.assertTrue(hook.reached_by(new))
            self.assertFalse(hook.reached_by(stock))
            self.assertFalse(hook._replace(target=self.TARGET + 4).reached_by(new))
        for bad in (code(middle, MOVK_X9), bytes(8), code(MOVZ_X9)):
            with self.assertRaisesRegex(ValueError, '0x40400000 does not build an address'):
                Hook(self.AT, 'h', self.TARGET, 'ADDR', 8).encode(bad)
        with self.assertRaisesRegex(ValueError, 'does not build an address'):
            Hook(self.AT, 'h', 1 << 32, 'ADDR', 8).encode(code(MOVZ_X9, MOVK_X9))

    def test_pointer(self):
        hook = Hook(self.AT, 'h', self.TARGET, 'PTR64', 8)
        self.assertEqual(hook.size, 8)
        self.assertEqual(hook.encode(bytes(8)), self.TARGET.to_bytes(8, 'little'))
        self.assertTrue(hook.reached_by(hook.encode(bytes(8))))
        self.assertFalse(hook.reached_by((self.TARGET | 1 << 32).to_bytes(8, 'little')))

    def test_branch(self):
        for kind, opcode in (('B', 5), ('BL', 0x25)):
            for distance in (4, -4, (1 << 27) - 4, -(1 << 27)):
                hook = Hook(self.AT, 'h', self.AT + distance, kind, 16)
                word = hook.encode(bytes(16))
                # Only the first of the displaced instructions is written.
                self.assertEqual((hook.size, len(word), int.from_bytes(word, 'little') >> 26), (4, 4, opcode))
                self.assertTrue(hook.reached_by(word))
                self.assertFalse(hook._replace(kind='BL' if kind == 'B' else 'B').reached_by(word))
            for distance in (2, 1 << 27, -(1 << 27) - 4):
                with self.assertRaisesRegex(ValueError, '0x40400000 cannot branch to h'):
                    Hook(self.AT, 'h', self.AT + distance, kind).encode(bytes(4))

    def test_bad_stock_in_a_manifest(self):
        manifest = without(MANIFESTS['hs-rate'], 'absent')
        good = {'va': '0x40400000', 'stock': '1f2003d5', 'kind': 'BL', 'handler': 'h', 'why': 'w'}
        pair = code(MOVZ_X9, MOVK_X9).hex()

        def check(**change) -> list[str]:
            hooks = [{k: v for k, v in {**good, **change}.items() if v is not None}]
            return zone.check_manifest({**manifest, 'hooks': hooks}, REPO_ROOT / 'modules/hs-rate')

        for change in ({}, {'kind': 'PTR64', 'stock': '0011223344556677'}, {'kind': 'ADDR', 'stock': pair}, {'before': 'other'}, {'before': 'other', 'kind': 'B'}):
            self.assertEqual(check(**change), [])
        for change, message in (
                ({'kind': 'PTR64'}, 'is not an aligned 8-byte pointer'), ({'kind': 'PTR64', 'stock': pair, 'va': '0x40400004'}, 'is not an aligned 8-byte pointer'),
                ({'kind': 'PTR64', 'stock': pair * 2}, 'is not an aligned 8-byte pointer'),
                ({'kind': 'ADDR'}, 'must go from a movz to the movk'), ({'kind': 'ADDR', 'stock': pair[8:] + pair[:8]}, 'must go from a movz to the movk'),
                ({'kind': 'JUMP'}, 'invalid hook'), ({'before': 'a b'}, 'shares a branch'), ({'before': 'other', 'why': None}, 'shares a branch'),
                ({'before': 'other', 'why': ''}, 'shares a branch'), ({'before': 'other', 'kind': 'ADDR', 'stock': pair}, 'shares a branch'),
                ({'before': 'other', 'kind': 'PTR64', 'stock': '0011223344556677'}, 'shares a branch')):
            with self.subTest(change):
                found = check(**change)
                self.assertEqual(len(found), 1, found)
                self.assertIn(message, found[0])


def shared(handler: str, before: str = 'old_entry', va: str = '0x40400000', stock: str = '1f2003d5') -> dict:
    return {'va': va, 'stock': stock, 'kind': 'BL', 'handler': handler, 'before': before, 'why': 'w'}


class SharedSiteTests(unittest.TestCase):
    ONE = {'one': {'hooks': [shared('one_entry')]}}
    TWO = {**ONE, 'two': {'hooks': [shared('two_entry')]}}
    SITE = Area(0x40400000, 0x40400004, 'core', symbol='old_entry')

    def test_chain(self):
        self.assertEqual(zone.next_symbols(['one'], self.ONE), {'one_entry_next': 'old_entry'})
        self.assertEqual(zone.next_symbols(['one', 'two'], self.TWO), {'one_entry_next': 'two_entry', 'two_entry_next': 'old_entry'})
        self.assertEqual(zone.next_symbols(['two', 'one'], self.TWO), {'two_entry_next': 'one_entry', 'one_entry_next': 'old_entry'})
        self.assertEqual(zone.next_symbols(['two'], self.TWO), {'two_entry_next': 'old_entry'})
        self.assertEqual(zone.next_symbols([], self.TWO), {})
        self.assertEqual([m for m, _ in zone.shared_hooks(['two', 'one'], self.TWO)[0x40400000]], ['two', 'one'])

    def test_one_handler_has_one_next(self):
        second = shared('one_entry', va='0x40400010')
        self.assertEqual(zone.next_symbols(['one'], {'one': {'hooks': [shared('one_entry'), second]}}), {'one_entry_next': 'old_entry'})
        with self.assertRaisesRegex(ValueError, 'one_entry would have two different handlers after it'):
            zone.next_symbols(['one'], {'one': {'hooks': [shared('one_entry'), {**second, 'before': 'other'}]}})

    def test_not_a_site_of_its_own(self):
        self.assertEqual(zone.manifest_hooks({'one': {'hooks': [shared('one_entry'), {**without(shared('b'), 'before'), 'va': '0x40400010'}]}}),
                         [{'va': '0x40400010', 'owner': 'module:one', 'handler': 'b', 'bytes': 4}])

    def test_audit(self):
        self.assertEqual(audit_shared_hooks(self.TWO, [self.SITE]), [])
        for sites in ([], [Area(0x40400000, 0x40400004, 'core', symbol='new_entry')],
                      [Area(0x40400000, 0x40400008, 'core', symbol='old_entry')], [Area(0x40400000, 0x40400004, 'core')]):
            self.assertEqual(audit_shared_hooks(self.TWO, sites), [f'module:{m}: old_entry is not the handler of all 4 bytes at 0x40400000' for m in ('one', 'two')])
        real = copy.deepcopy(MANIFESTS)
        areas = all_areas(load_registry(), load_resources(), load_patch_sites())
        self.assertEqual(audit_shared_hooks(real, areas), [])
        hook = next(h for h in real['burst-precapture']['hooks'] if 'before' in h)
        hook['before'] = 'live_shutter_entry'
        self.assertEqual(audit_shared_hooks(real, areas), [f'module:burst-precapture: live_shutter_entry is not the handler of all 4 bytes at {int(hook["va"], 16):#x}'])

    def test_owner_of_the_site(self):
        sites = {0x40F6CFF0: ('bp_shot_entry', 'live_shutter_prepare_entry'), 0x40F6E174: ('bp_end_entry', 'live_shutter_fire_entry')}
        for enable, here in ((['burst-precapture'], True), ([], False)):
            areas = {a.lo: a for a in areas_for_plan(build_plan(enable=enable)) if a.lo in sites}
            for at, (first, after) in sites.items():
                a = areas[at]
                self.assertEqual((a.symbol, a.owner), (first, 'module:burst-precapture') if here else (after, 'module:live-photo'))
                self.assertTrue(a.allows('module:live-photo'))


class SelectionTests(unittest.TestCase):
    """Every choice of the modules with a manifest is a build without a clash."""

    CHOICE = ('hs-rate', 'burst-precapture', 'c-burst', 'video-dual-card', 'dx-fx', 'lut-dial', 'imenu-rows', 'gyroflow', 'airdrop')

    def test_all_selections(self):
        for nfp in (False, True):
            for chosen in itertools.chain.from_iterable(itertools.combinations(self.CHOICE, n) for n in range(len(self.CHOICE) + 1)):
                with self.subTest(nfp=nfp, chosen=chosen):
                    plan = build_plan(with_nfp=nfp, enable=list(chosen), disable=[m for m in self.CHOICE if m not in chosen])
                    modules = [m for m in chosen if m not in ('hs-rate', 'c-burst') or nfp]       # needs the pre-capture of NFP
                    self.assertEqual(plan['zone_modules'], modules)
                    areas = areas_for_plan(plan)
                    self.assertEqual(audit_areas(areas), [])
                    self.assertEqual(audit_bank_overlaps(collect_banks(load_registry(), plan['enabled_modules'], include_nfp=nfp)), [])
                    # Only the first handler owns a shared address. Check every link,
                    # including the final handoff to the handler in the core.
                    first = {}
                    links = {}
                    last = {}
                    for m in modules:
                        for h in MANIFESTS[m]['hooks']:
                            va = int(h['va'], 16)
                            first.setdefault(va, (h['handler'], f'module:{m}'))
                            if 'before' in h:
                                if va in last:
                                    self.assertEqual(last[va]['before'], h['before'])
                                    self.assertEqual(last[va]['stock'], h['stock'])
                                    links[last[va]['handler'] + '_next'] = h['handler']
                                links[h['handler'] + '_next'] = h['before']
                                last[va] = h
                    actual = {a.lo: (a.symbol, a.owner) for a in areas if a.symbol and a.owner.removeprefix('module:') in MANIFESTS}
                    self.assertEqual(actual, first)
                    self.assertEqual(zone.next_symbols(modules, MANIFESTS), links)
                    self.assertEqual(('hs-rate' in modules), 'z8_hs_rate_frame_engaged' not in zone.absent_source(modules, MANIFESTS))
                    self.assertEqual(features.generate_c(modules, MANIFESTS, ICONS).count('*/ {'), len(set(modules) - {'c-burst', 'imenu-rows'}))

    def test_body_storage_is_opt_in(self):
        for extra in ([], ['imenu-nand']):
            modules = build_plan(with_nfp=True, enable=['imenu-rows', *extra])['zone_modules']
            table = features.generate_c(modules, MANIFESTS, ICONS)
            self.assertEqual('Z8_EVENT_BODY_TICK, imenu_nand_tick' in table, bool(extra))
            self.assertEqual(table.count('Z8_EVENT_TICK, imenu_tick'), 1)
            if extra:
                self.assertLess(table.index('Z8_EVENT_BODY_TICK, imenu_bind_storage'),
                                table.index('Z8_EVENT_BODY_TICK, imenu_nand_tick'))

    def test_pose_is_opt_in_and_requires_core2(self):
        for profile in ('full', 'core-no-lut', 'bird-only'):
            self.assertNotIn('pose18', build_plan(profile=profile)['zone_modules'])
        plan = build_plan(enable=['pose18'])
        self.assertIn('pose18', plan['zone_modules'])
        self.assertTrue(plan['xm6_dsp_enabled'])
        with self.assertRaisesRegex(ValueError, 'pose18 requires XM6 Core 2'):
            build_plan(enable=['pose18'], no_xm6=True)

    def test_every_hook_is_written_and_guarded(self):
        plan = build_plan(with_nfp=True, enable=['fwext-internal', 'burst-precapture', 'c-burst', 'dx-fx-sim', 'gyroflow', 'pose18', 'imenu-rows', 'imenu-nand', 'card-wav'])
        self.assertEqual(set(plan['zone_modules']), set(MANIFESTS))
        seen: set[int] = set()
        listed = []
        for m in plan['zone_modules']:
            for h in MANIFESTS[m]['hooks']:
                va = int(h['va'], 16)
                if va not in seen:
                    seen.add(va)
                    listed.append((m, h))
        image = bytearray(max(int(h['va'], 16) for _, h in listed) + 8 - BASE)
        for _, h in listed:
            stock = bytes.fromhex(h['stock'])
            image[int(h['va'], 16) - BASE:int(h['va'], 16) - BASE + len(stock)] = stock
        handlers = {n: zone.ZONE[0] + 16 * i for i, n in enumerate(sorted({h['handler'] for _, h in listed}))}
        hooks = [Hook(int(h['va'], 16), h['handler'], handlers[h['handler']], h['kind'], len(h['stock']) // 2) for _, h in listed]
        ledger = WriteLedger(image, areas_for_plan(plan))
        for h in hooks:
            image[h.at - BASE:h.at - BASE + h.size] = h.encode(image[h.at - BASE:h.at - BASE + h.size])
        ledger.hook_step(image, hooks, {h['handler']: f'module:{m}' for m, h in listed})
        ledger.finish(image)
        # Any later change of a site is found, first and last word.
        for h in hooks:
            for at in {h.at, h.at + h.size - 4}:
                with self.subTest(h.name, at=hex(at)):
                    self.assertTrue(h.reached_by(ledger._bytes(image, h)))
                    broken = bytearray(ledger._bytes(image, h))
                    broken[at - h.at] ^= 0x20
                    self.assertFalse(h.reached_by(broken))
        last = hooks[-1]
        image[last.at - BASE] ^= 0x20
        ledger.step('core', image)
        with self.assertRaisesRegex(ValueError, f'core changed {last.at:#x}..{last.at + 4:#x}, which belongs to module:.*no longer reaches {last.name}'):
            ledger.finish(image)

    def test_sites_hold_the_stock_code(self):
        path = os.environ.get('Z8_STOCK_MAIN')
        if not path:
            self.skipTest('Z8_STOCK_MAIN is not set')
        with open(path, 'rb') as image:
            for m, manifest in MANIFESTS.items():
                for h in manifest['hooks']:
                    with self.subTest(m, va=h['va']):
                        image.seek(int(h['va'], 16) - BASE)
                        self.assertEqual(image.read(len(h['stock']) // 2).hex(), h['stock'])


if __name__ == '__main__':
    unittest.main()
