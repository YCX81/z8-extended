# SPDX-License-Identifier: GPL-3.0-only
"""Automatic placement: manifests, source rules, objects, linking and the plan."""
from __future__ import annotations

import copy
import json
import subprocess
import tempfile
import unittest
from pathlib import Path

from arm64_asm import assemble, find_tool, run
from core.pipeline import features, zone
from core.pipeline.ownership import Area, Hook, SpanMap, WriteLedger, read_link_map
from core.pipeline.registry import REPO_ROOT, build_plan, load_registry
from core.pipeline.resources import audit_areas, audit_placed_sources, load_resources, named_sites, protected_addresses

HOOK = {'va': '0x40400000', 'stock': '1f2003d5', 'kind': 'BL', 'handler': 'demo_hook'}
DEMO = {'schema': zone.SCHEMA, 'id': 'demo', 'units': ['demo.c'], 'include': [], 'exports': ['demo_get'], 'hooks': [HOOK]}


class ManifestTests(unittest.TestCase):
    def problems(self, **change) -> list[str]:
        data = {k: v for k, v in {**copy.deepcopy(DEMO), **change}.items() if v is not None}
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp, 'demo')
            directory.mkdir()
            (directory / 'demo.c').write_text('')
            (directory / 'demo.S').write_text('')
            (Path(tmp) / 'outside.c').write_text('')
            return zone.check_manifest(data, directory)

    def test_good(self):
        self.assertEqual(self.problems(), [])
        self.assertEqual(self.problems(units=['demo.c', 'demo.S']), [])
        for value in (0, 65535):
            self.assertEqual(self.problems(absent={'demo_get': value}), [])

    def test_bad(self):
        for change in ({'schema': 'x'}, {'id': 'other'}, {'units': []}, {'units': ['missing.c']}, {'units': ['../outside.c']},
                       {'units': ['demo.c', 'demo.c']}, {'exports': None}, {'exports': ['a b']}, {'address': '0x41360000'},
                       {'hooks': [{**HOOK, 'va': '0x40400002'}]}, {'hooks': [{**HOOK, 'va': 0x40400000}]},
                       {'hooks': [{**HOOK, 'stock': '1f20'}]}, {'hooks': [{**HOOK, 'kind': 'PTR64'}]},
                       {'hooks': [{k: v for k, v in HOOK.items() if k != 'stock'}]}, {'hooks': [{**HOOK, 'size': 4}]},
                       {'absent': {'other': 0}}, {'absent': {'demo_get': -1}}, {'absent': {'demo_get': 65536}}, {'absent': {'demo_get': True}},
                       {'absent': {'demo_get': '0'}}, {'absent': ['demo_get']}):
            with self.subTest(change):
                try:
                    self.assertTrue(self.problems(**change))
                except TypeError:
                    self.fail('a wrong type must be reported, not raised')

    def test_hooks_join_the_registry(self):
        hooks = [a for a in named_sites(load_resources()) if a.owner == 'module:hs-rate']
        self.assertEqual(len(hooks), 16)
        # A site on the second displaced instruction of 0x41174A10 is taken.
        self.assertTrue(audit_areas([*hooks, Area(0x41174A14, 0x41174A18, 'module:demo', symbol='demo_hook')]))


class SourceTests(unittest.TestCase):
    def audit(self, text: str, header: str = '') -> list[str]:
        with tempfile.TemporaryDirectory() as tmp:
            for rel, body in (('modules/demo/demo.c', text), ('core/include/shared.h', header)):
                path = Path(tmp, rel)
                path.parent.mkdir(parents=True)
                path.write_text(body, encoding='utf-8')
            return audit_placed_sources(Path(tmp), ['demo'], [(0x40ADD000, 0x40ADE000), zone.ZONE])

    def test_own_addresses_are_refused(self):
        for text in ('int x = *(int *)0x40ADD010;', 'int x = *(int *)0x41360000ull;', '#define S UINT64_C(0xA10960000)\n',
                     'int x = *(int *)0xE10960040;', 'char *p = (char *)43227942912ULL;', '#define A 0x41000000\n#define S (A + 0x360000)\n'):
            with self.subTest(text):
                self.assertEqual(len(self.audit(text)), 1)
        self.assertEqual(len(self.audit('#define S (BASE_VA + 0x10)\n', '#define BASE_VA 0x40ADD000\n')), 1)

    def test_stock_addresses_are_fine(self):
        self.assertEqual(self.audit('int x = *(int *)0x40F96584; #define P 0xA03D74254\n/* 0x41360000 */'), [])


class ObjectTests(unittest.TestCase):
    """These compile and link small modules with the flags and the linker script of the builder."""

    @classmethod
    def setUpClass(cls):
        cls.clang, cls.lld, cls.nm = map(find_tool, ('clang', 'ld.lld', 'llvm-nm'))
        if not (cls.clang and cls.lld and cls.nm):
            raise unittest.SkipTest('needs clang, ld.lld and llvm-nm')

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = Path(tmp.name)

    def compile(self, mid: str, text: str, unit: str = 'a.c') -> Path:
        directory = self.tmp / mid
        directory.mkdir(exist_ok=True)
        (directory / unit).write_text(text, encoding='utf-8')
        out = self.tmp / {'core': 'core_a.o', 'svc': f'{zone.CORE_PREFIX}_a.o'}.get(mid, zone.unit_object(mid, unit))
        subprocess.run(zone.compile_command(self.clang, directory, {'include': []}, unit, REPO_ROOT / 'core/include', out), check=True)
        return out

    def sections(self, text: str) -> list[str]:
        return zone.check_sections('demo', zone.object_sections(self.compile('demo', text).read_bytes()))

    def test_allowed_sections(self):
        self.assertEqual(self.sections('static int n; static const char *const t[] = {"a", "b"};\n'
                                       'const char *f(int i) { n += i; return t[n & 1]; }\n'), [])

    def test_refused_sections(self):
        for text in ('int n = 3; int f(void) { return n++; }',
                     '__attribute__((section(".mine"))) int f(void) { return 1; }',
                     '__attribute__((section(".mine"))) const int c = 1;',
                     '__attribute__((section(".bss_mine"))) int c;',
                     'volatile int n; __attribute__((constructor)) void f(void) { n = 1; }'):
            with self.subTest(text):
                self.assertEqual(len(self.sections(text)), 1)

    def references(self, objects: dict[str, str], depends=None) -> list[str]:
        manifests = {m: {'exports': [f'{m}_get'], 'hooks': [{'handler': f'{m}_hook'}]} for m in ('one', 'two') if m in objects}
        paths = {self.compile(m, t): 'core' if m == 'core' else f'module:{m}' for m, t in objects.items()}
        return zone.check_references(paths, manifests, depends or {}, self.nm)

    ONE = 'int one_get(void) { return 1; } int one_inner(void) { return 2; } void one_hook(void) {}\n'

    def test_references(self):
        two = 'int two_get(void) { return 1; } void two_hook(void) {}\n'
        self.assertEqual(self.references({'core': 'int one_get(void); int c(void) { return one_get(); }', 'one': self.ONE}), [])
        self.assertEqual(len(self.references({'core': 'int one_inner(void); int c(void) { return one_inner(); }', 'one': self.ONE})), 1)
        two_uses_one = two + 'int one_get(void); int two_more(void) { return one_get(); }\n'
        self.assertEqual(len(self.references({'one': self.ONE, 'two': two_uses_one})), 1)
        self.assertEqual(self.references({'one': self.ONE, 'two': two_uses_one}, {'two': {'one'}}), [])

    def test_handler_must_be_a_function_of_the_module(self):
        local = self.ONE.replace('void one_hook', 'static __attribute__((used)) void one_hook')
        self.assertEqual(len(self.references({'one': local})), 1)

    def test_handler_must_be_code(self):
        # The final link puts code and constants into one section, so only the objects can tell.
        for hook in ('const unsigned one_hook[2] = {1, 2};', 'unsigned one_hook;',
                     '__asm__(".text\\n.global one_hook\\none_hook: ret");',
                     '__asm__(".text\\n.global one_hook\\n.type one_hook, %object\\none_hook: .word 1");'):
            with self.subTest(hook):
                self.assertEqual(len(self.references({'one': self.ONE.replace('void one_hook(void) {}', hook)})), 1)

    def test_handler_needs_an_instruction(self):
        hook = '__asm__(".section .text.one_hook,\\"ax\\"\\n.global one_hook\\n.type one_hook, %function\\none_hook:{}");'
        for body, bad in (('', 1), ('\\n.size one_hook, .-one_hook', 1), (' nop', 0), (' nop\\n.size one_hook, .-one_hook', 0),
                          (' nop\\n.global one_end\\n.type one_end, %function\\none_end:', 0)):
            with self.subTest(body):
                text = self.ONE.replace('void one_hook(void) {}', hook.format(body))
                self.assertEqual(len(self.references({'one': text})), bad)

    def test_generated_tables_call_the_functions_of_the_manifest(self):
        manifests = {'one': {'exports': [], 'hooks': [], 'config': {'magic': 'ONE1', 'apply': 'one_apply', 'values': [{'key': 'mode', 'max': 1}]},
                             'menu': {'title': 'One', 'help': 'Help', 'show': 'one_show'}, 'events': {'tick': 'one_tick'}}}
        body = '#include <stdint.h>\nvoid one_apply(const uint8_t *v) { (void)v; } void one_show(const uint8_t *v, char *o) { (void)v; (void)o; }\n'
        text = features.generate_c(['one'], manifests)

        def check(module: str, tables_known: bool = True, table_text: str = text) -> list[str]:
            one, tables = self.compile('one', module), self.compile('core', table_text)
            return zone.check_references({one: 'module:one', tables: 'core'}, manifests, {}, self.nm, tables if tables_known else None)

        self.assertEqual(check(body + 'void one_tick(void) {}'), [])
        # The functions are not exports, so nobody else may call them.
        self.assertEqual(check(body + 'void one_tick(void) {}', tables_known=False),
                         [f'core uses {n} of module:one, which does not export it' for n in ('one_apply', 'one_show', 'one_tick')])
        self.assertEqual(check(body + 'void one_tick(void) {} void one_inner(void) {}', table_text=text + 'void one_inner(void); void c(void) { one_inner(); }\n'),
                         ['core uses one_inner of module:one, which does not export it'])
        self.assertEqual(check(body), ['module:one: one_tick is not a global function of this module only'])
        self.assertEqual(check(body + 'const int one_tick = 1;'), ['module:one: one_tick is not a global function of this module only'])

    def test_next_handler_comes_from_the_linker(self):
        hook = {**HOOK, 'handler': 'one_hook', 'before': 'old_entry', 'why': 'w'}
        text = 'void one_hook_next(void); void one_hook(void) { one_hook_next(); }\n'
        for hooks, problems in (([hook], []), ([{k: v for k, v in hook.items() if k != 'before'}], ['module:one uses one_hook_next, which no source file defines'])):
            self.assertEqual(zone.check_references({self.compile('one', text): 'module:one'}, {'one': {'exports': [], 'hooks': hooks}}, {}, self.nm), problems)

    def test_absent_exports(self):
        manifests = {'one': {'exports': ['one_get', 'one_more'], 'hooks': [], 'absent': {'one_get': 0, 'one_more': 65535}},
                     'two': {'exports': ['two_get'], 'hooks': [], 'absent': {'two_get': 7}}, 'three': {'exports': ['three_get'], 'hooks': []}}
        for modules, values in ((['three'], {'one_get': 0, 'one_more': 65535, 'two_get': 7}), (['one'], {'two_get': 7}), (['one', 'two'], {})):
            with self.subTest(modules):
                source = self.tmp / 'absent.S'
                source.write_text(zone.absent_source(modules, manifests), encoding='utf-8')
                o = self.compile('core', source.read_text(), 'absent.S')
                self.assertEqual(zone.object_functions(o.read_bytes()), set(values))
                self.assertEqual(zone.check_sections('absent', zone.object_sections(o.read_bytes())), [])
                code = assemble(source) if values else None
                for name, value in values.items():
                    out = run(code, name, {0: 0x1234, 30: 0x40ABC000})
                    self.assertEqual((out.pc, out.x, out.stores), (0x40ABC000, {0: value}, {}))

    def test_absent_exports_of_this_repository(self):
        manifests = zone.load_manifests(REPO_ROOT)
        source = zone.absent_source([], manifests)
        for mid, m in manifests.items():
            for name in m.get('absent', {}):
                self.assertIn(f'\n{name}:\n', source)
                self.assertNotIn(name, zone.absent_source([mid], manifests))

    def fixed(self, text: str, unit: str = 'a.c') -> list[int]:
        o = self.compile('demo', text, unit)
        o.with_suffix('.ll').unlink(missing_ok=True)
        if unit.endswith('.c'):
            command = zone.compile_command(self.clang, self.tmp / 'demo', {'include': []}, unit, REPO_ROOT / 'core/include', o)
            subprocess.run(zone.ir_command(command, o.with_suffix('.ll')), check=True)
        return protected_addresses(zone.unit_constants(o))

    def test_fixed_addresses_in_compiled_code(self):
        read = 'unsigned f(void) {{ return *(volatile unsigned *)({}); }}\n'
        for text, va in (('43230692224ULL', 0xA10C00380), ('0xA10C00380ULL', 0xA10C00380), ('0502060001600ULL', 0xA10C00380),
                         ('43242042624ULL', 0xA116D3500), ('0xE116D3500ULL', 0xE116D3500), ('0x4136ULL << 16', 0x41360000),
                         ('(0xA1ULL << 28) + 0x961000u', 0xA10961000), ('~0xFFFFFFF5EF3FFC7FULL', 0xA10C00380),
                         ('(char *)0xA10C00000ULL + 0x380', 0xA10C00380)):
            with self.subTest(text):
                self.assertIn(va, self.fixed(read.format(text)))
        for text in ('unsigned f(unsigned long i) { return ((volatile unsigned *)0xA116D3500ULL)[i]; }',
                     'void *const p = (void *)0xA116D3500ULL;', 'const unsigned long p[2] = {1, 0x41360000};',
                     'unsigned long f(unsigned long x) { return x + 0x41360000ul; }',
                     'void f(void) { ((void (*)(void))0x41360000ull)(); }'):
            with self.subTest(text):
                self.assertTrue(self.fixed(text))

    def test_other_numbers_in_compiled_code(self):
        for text in ('static int s[4]; int f(int i) { return s[i]++; }', 'void f(void) { ((void (*)(void))0x40F96584ull)(); }',
                     'unsigned f(void) { return *(volatile unsigned *)0xA03D74254ull; }',
                     'unsigned f(void) { return 0x41360000u; }', 'const unsigned p[2] = {0x41360000, 0xA};'):
            with self.subTest(text):
                self.assertEqual(self.fixed(text), [])

    def test_fixed_addresses_in_assembly(self):
        for body in ('movz x0, #0x4136, lsl #16', 'mov w0, #0x41360000', 'movz x0, #0xa, lsl #32\nmovk x0, #0x116d, lsl #16\nmovk x0, #0x3500',
                     'ldr x0, =0xA116D3500'):
            with self.subTest(body):
                self.assertTrue(self.fixed(f'.text\nf:\n{body}\nret\n', 'a.S'))
        self.assertEqual(self.fixed('.text\nf:\nldr x0, =0x40F96584\nldr x1, =f\nret\n', 'a.S'), [])

    def test_borders_of_the_state_are_private(self):
        for name in ('z8_zone_state_lo', 'z8_zone_state_hi', 'z8_zone_code_lo'):
            text = f'extern unsigned char {name}[]; int one_more(void) {{ return {name}[0]; }}\n'
            self.assertEqual(len(self.references({'one': self.ONE + text})), 1)
            self.assertEqual(self.references({'one': self.ONE, 'core': text}), [])

    def link(self, modules: dict[str, str], start: int = zone.ZONE[0], zoned=None, service: str = '') -> tuple[dict[str, int], dict, bytes]:
        zoned = list(modules) if zoned is None else list(zoned)
        objects = {m: self.compile(m, t) for m, t in modules.items()}
        shared = [self.compile('svc', service)] if service else []
        used = [*modules, *(['svc'] if service else [])]
        core = self.compile('core', ''.join(f'int {m}_get(void);' for m in used)
                            + 'int all(void) { return ' + ' + '.join(f'{m}_get()' for m in used) + '; }')
        script, elf = self.tmp / 'a.ld', self.tmp / 'a.elf'
        script.write_text('SECTIONS {\n  .core 0x401B0000 : { */core_*.o(.text*) }\n' + ''.join(zone.linker_sections(zoned, start)) + '}\n')
        r = subprocess.run([self.lld, '--orphan-handling=warn', '--gc-sections', '--icf=safe', '-T', str(script), '-Map', str(self.tmp / 'a.map'), '--undefined=all',
                            str(core), *map(str, shared), *map(str, objects.values()), '-o', str(elf)], capture_output=True, text=True)
        if r.returncode:
            raise ValueError(r.stderr)
        symbols = {n: int(a, 16) for a, _, n in (line.split() for line in subprocess.check_output([self.nm, elf], text=True).splitlines())}
        placed = read_link_map((self.tmp / 'a.map').read_text(), {**dict.fromkeys([core, *shared], 'core'), **{o: f'module:{m}' for m, o in objects.items()}})
        manifests = {m: {'exports': [f'{m}_get'], 'hooks': []} for m in modules}
        return symbols, zone.zone_report(zoned, symbols, placed, manifests), elf.read_bytes()

    def module(self, name: str, state: int = 100, code: str = '') -> str:
        return f'static volatile unsigned char s[{state}]; int {name}_get(void) {{ return s[0]++ + s[{state - 1}]; }}\n{code}'

    def test_code_and_state_never_overlap(self):
        for start in (zone.ZONE[0], zone.TRIAL_ZONE[0]):
            for order in (('one', 'two'), ('two', 'one')):
                with self.subTest(start=hex(start), order=order):
                    symbols, report, _ = self.link({m: self.module(m, 100 if m == 'one' else 5000) for m in order}, start)
                    spans = sorted([tuple(int(v, 16) for v in m['code']) for m in report['modules'].values()]
                                   + [tuple(int(v, 16) - zone.RW_VIEW for v in m['state']) for m in report['modules'].values()])
                    self.assertEqual(len(spans), 4)
                    self.assertTrue(all(a[1] <= b[0] for a, b in zip(spans, spans[1:])), spans)
                    # The copy ends at a page border, and the state starts there.
                    self.assertEqual(symbols['z8_zone_code_lo'], start)
                    self.assertEqual(symbols['z8_zone_code_hi'] % zone.PAGE, 0)
                    self.assertEqual(symbols['z8_zone_state_lo'], symbols['z8_zone_code_hi'] + zone.RW_VIEW)
                    self.assertEqual((symbols['z8_zone_state_lo'] | symbols['z8_zone_state_hi']) % 64, 0)
                    self.assertGreaterEqual(spans[-1][1] - spans[-2][0], 5100)

    def test_modules_move_when_one_is_added(self):
        both, _, _ = self.link({m: self.module(m) for m in ('one', 'two')})
        alone, _, _ = self.link({'two': self.module('two')})
        self.assertNotEqual(both['two_get'], alone['two_get'])

    def test_module_without_state(self):
        symbols, report, _ = self.link({'one': 'int one_get(void) { return 1; }\n'})
        # The free lines behind the state of the core and of the module.
        self.assertEqual(symbols['z8_zone_state_hi'] - symbols['z8_zone_state_lo'], 2 * 64)
        self.assertEqual((report['core'], report['modules']['one']['state']), ({'code': [], 'state': []}, []))

    def test_no_module(self):
        symbols, report, _ = self.link({'one': 'int one_get(void) { return 1; }\n'}, zoned=())
        self.assertEqual(symbols['z8_zone_code_lo'], symbols['z8_zone_code_hi'])
        self.assertEqual(symbols['z8_zone_state_hi'] - symbols['z8_zone_state_lo'], 64)
        self.assertEqual(report['modules'], {})

    def test_service_of_the_core_stands_first(self):
        _, report, _ = self.link({m: self.module(m) for m in ('one', 'two')}, service=self.module('svc'))
        for kind in ('code', 'state'):
            spans = [tuple(int(v, 16) for v in r[kind]) for r in (report['core'], *report['modules'].values())]
            self.assertEqual(len(spans), 3)
            self.assertTrue(all(a[1] + (64 if kind == 'state' else 0) <= b[0] for a, b in zip(spans, spans[1:])), spans)
        # The core has code in other banks too. Only the part in the zone belongs here.
        self.assertEqual(int(report['core']['code'][0], 16), zone.ZONE[0])

    def test_a_line_stays_free_behind_each_state(self):
        _, report, _ = self.link({m: self.module(m, 128) for m in ('one', 'two')})
        one, two = (report['modules'][m]['state'] for m in ('one', 'two'))
        self.assertGreaterEqual(int(two[0], 16) - int(one[1], 16), 64)

    def test_full_zone(self):
        with self.assertRaisesRegex(ValueError, 'feature zone is full'):
            self.link({'one': self.module('one', zone.ZONE[1] - zone.ZONE[0])})
        with self.assertRaisesRegex(ValueError, 'feature zone is full'):
            self.link({'one': self.module('one', 0xE000)}, zone.TRIAL_ZONE[0])
        size = zone.module_sizes({'one': [self.compile('one', self.module('one', 0x2000))]})
        self.assertEqual(size['one'][1], 0x2000)


class PlanTests(unittest.TestCase):
    def test_nothing_else_may_use_the_zone(self):
        for name, lo, hi in (('feature_zone', *zone.ZONE), ('feature_zone_trial', *zone.TRIAL_ZONE)):
            bank, = (b for b in load_registry()['core']['banks'] if b['name'] == name)
            self.assertEqual((int(bank['lo'], 16), int(bank['hi'], 16)), (lo, hi))

    def test_start(self):
        self.assertEqual(build_plan()['zone_start'], zone.ZONE[0])
        self.assertEqual(build_plan(zone_start=zone.TRIAL_ZONE[0])['zone_start'], zone.TRIAL_ZONE[0])
        for start in (zone.ZONE[0] + 4, zone.ZONE[1], zone.TRIAL_ZONE[1], 0x40ADD000):
            with self.assertRaises(ValueError):
                build_plan(zone_start=start)

    def test_modules_with_a_manifest_have_no_fixed_resources(self):
        for mid in zone.load_manifests(REPO_ROOT):
            self.assertEqual(load_registry()['modules'][mid]['banks'], [])

    def test_only_the_owner_may_name_its_state(self):
        placed = SpanMap()
        for lo, hi, owner in ((0x41360000, 0x41360100, 'module:one'), (0x41360100, 0x41360200, 'module:two'), (0x401FEB00, 0x401FED00, 'core'),
                              (0xA10961000, 0xA10961004, 'module:one'), (0xA10961080, 0xA10961090, 'module:two')):
            placed.put(lo, hi, owner)
        for at, to, fine in ((0x41360000, 0xA10961000, True), (0x41360000, 0xA10961004, True), (0x41360000, 0xA10961080, False),
                             (0x41360100, 0xA10961080, True), (0x41360100, 0xA10961000, False), (0x41360100, 0xA109610C0, False),
                             (0x401FEB00, 0xA10961000, True), (0x401FEB00, 0xA109610C0, True), (0x401FEB00, 0xA10961080, False),
                             (0x40D00000, 0xA10961000, False), (0x41360000, 0xA10960000, False)):
            for audit in ({'literal_hits': [{'src_va': hex(at), 'alias_va': hex(to)}], 'movz_movk_hits': []},
                          {'literal_hits': [], 'movz_movk_hits': [{'pc': hex(at), 'alias_va': hex(to)}]}):
                with self.subTest(at=hex(at), to=hex(to)):
                    left = zone.drop_own_state_uses(audit, placed, (0xA10961000, 0xA109610C0), (0x401FEB00, 0x401FEF00))
                    self.assertEqual(left['total_hits'], 0 if fine else 1)

    def test_targets_are_in_the_code_of_the_module(self):
        placed = SpanMap()
        placed.put(0x41360000, 0x41360100, 'module:demo')
        placed.put(0x41360100, 0x41360200, 'module:other')
        symbols = {'z8_zone_code_lo': 0x41360000, 'z8_zone_code_hi': 0x41361000, 'demo_get': 0x41360010}
        for at, bad in ((0x41360020, 0), (0x41360022, 1), (0x41360120, 1), (0x41360300, 1), (0x401B0000, 1)):
            with self.subTest(hex(at)):
                self.assertEqual(len(zone.check_targets({**symbols, 'demo_hook': at}, placed, {'demo': DEMO})), bad)

    def test_longer_hook_is_checked_and_owned(self):
        stock = bytes(0x40)
        area = Area(0x40160010, 0x40160018, 'module:demo', symbol='demo_hook')
        ledger = WriteLedger(stock, [area])
        image = bytearray(stock)
        image[0x10:0x14] = (0x14000000 | 0x40).to_bytes(4, 'little')
        ledger.hook_step(image, [Hook(0x40160010, 'demo_hook', 0x40160110, 'B')], {'demo_hook': 'module:demo'})
        ledger.finish(image)


if __name__ == '__main__':
    unittest.main()
