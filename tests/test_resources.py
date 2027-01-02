# SPDX-License-Identifier: GPL-3.0-only
"""Fixed resource registry and image ownership. None of these tests needs stock firmware."""
from __future__ import annotations

import copy
import os
import random
import shutil
import subprocess
import tempfile
import unittest
import unittest.mock
from pathlib import Path

from core.pipeline.ownership import BASE, Area, Hook, SpanMap, WriteLedger, changed_words, read_link_map, symbol_owners
from core.pipeline.registry import REPO_ROOT, build_plan, load_registry
from core.pipeline.resources import (
    Macros,
    all_areas,
    areas_for_plan,
    audit_areas,
    audit_dram,
    audit_flags,
    audit_resources,
    audit_sources,
    load_patch_sites,
    load_resources,
    merge_sites,
    named_sites,
)

TYPE_HEADERS = (
    'z8_nf_shared.h', 'z8_ai_ui_abi.h', 'z8_p0_dcf_cap.h', 'z8_faceprio_abi.h', 'z8_p0_mbox_abi.h', 'z8_af_b1_abi.h',
    'z8_ai_res_guard.h', 'z8_cv_thresh_abi.h', 'z8_ai_hub_abi.h', 'z8_route_b_loader.h', 'z8_l2_ring_trace_abi.h',
    'z8_subject_policy_abi.h', 'z8_c2_hd.h', 'z8_async_af_telem.h', 'z8_m1_u384_arm64.h', 'z8_face_c2_zoom.h',
    'z8_people_async_coord.h', 'z8_bodynp_abi.h', 'z8_face_vault.h', 'z8_enroll_hud_card.h', 'z8_p0_ux_bridge.h',
    'z8_hdf_async.h', 'z8_photo_perf_telem.h', 'sq_engine.h', 'bird_link.h',
    'z8_people_link.h',
)


def branch(at: int, target: int, link: bool = False) -> bytes:
    return ((0x94000000 if link else 0x14000000) | ((target - at) // 4 & 0x3FFFFFF)).to_bytes(4, 'little')


class RegistryTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.resources = load_resources()
        cls.areas = all_areas(load_registry(), cls.resources, load_patch_sites())

    def block(self, name, lo, hi, owner='core'):
        res = copy.deepcopy(self.resources)
        res['dram'].append({'name': name, 'lo': hex(lo), 'hi': hex(hi), 'owner': owner})
        return res

    def test_registry_is_clean(self):
        self.assertEqual(audit_resources(), [])

    def test_every_selection_has_disjoint_areas(self):
        for kwargs in ({}, {'profile': 'core-no-lut'}, {'disable': ['bird-af']}, {'enable': ['usb-diag']},
                       {'with_nfp': True}, {'disable': ['subject-af']}):
            self.assertEqual(audit_areas(areas_for_plan(build_plan(**kwargs))), [])

    def test_disabled_module_owns_nothing(self):
        owners = {a.owner for a in areas_for_plan(build_plan(disable=['bird-af']))}
        self.assertNotIn('module:bird-af', owners)
        self.assertNotIn('compat:nfp', owners)

    def test_overlapping_dram_blocks(self):
        # Two features that each took the hole behind the bird anchor.
        res = self.block('first', 0xA1171D540, 0xA1171D800)
        self.assertEqual(audit_dram(res, self.areas), [])
        res['dram'].append({'name': 'second', 'lo': '0xA1171D600', 'hi': '0xA1171D700', 'owner': 'core'})
        self.assertTrue(any('first' in p and 'second' in p for p in audit_dram(res, self.areas)))

    def test_dram_block_must_not_alias_rom(self):
        bank = next(a for a in self.areas if a.bank)
        lo = bank.lo + 0x9CF600000
        self.assertTrue(any('aliases ROM' in p for p in audit_dram(self.block('state', lo, lo + 16), self.areas)))

    def test_dram_block_outside_reserved_memory(self):
        self.assertTrue(audit_dram(self.block('stray', 0xA03000000, 0xA03000010), self.areas))

    def test_dram_block_on_stock_code(self):
        # The writable view of the code area also shows stock code.
        self.assertTrue(audit_dram(self.block('state', 0xA10200000, 0xA10200020), self.areas))

    def test_reserved_tails_are_taken(self):
        for lo in (0xA1171E820, 0xA11723730):
            self.assertTrue(audit_dram(self.block('state', lo, lo + 32, 'module:bird-af'), self.areas), hex(lo))

    def test_gui_object_pool_size(self):
        pool = next(d for d in self.resources['dram'] if d['name'] == 'gui_object_pool_1')
        self.assertIn(f'240, cur, 0x1C0, pad, {pool["lo"]}, {pool["lo"]} + 240 * 0x1C0)',
                      (REPO_ROOT / 'core/pipeline/builder.py').read_text(encoding='utf-8'))
        self.assertEqual(int(pool['hi'], 16), int(pool['lo'], 16) + 240 * 0x1C0)

    def test_bit_in_the_wrong_mask(self):
        res = copy.deepcopy(self.resources)
        res['flags']['enabled_mask']['bits'].append({'bit': 13, 'name': 'Z8_NF_SAVE_DEMO', 'owner': 'core'})
        self.assertEqual(audit_flags(res), ['enabled_mask: Z8_NF_SAVE_DEMO has the prefix of another mask'])

    def test_request_bit_used_twice(self):
        res = copy.deepcopy(self.resources)
        bits = res['flags']['save_dirty_mask']['bits']
        bits.append({'bit': 12, 'name': 'Z8_NF_SAVE_DEMO', 'owner': 'core'})
        self.assertEqual(audit_flags(res), ['save_dirty_mask: bit 12 is used by Z8_NF_SAVE_SQ and Z8_NF_SAVE_DEMO'])

    def test_hook_on_displaced_instruction(self):
        # A hook that displaces two instructions leaves no room for one on the second.
        hook = next(a for a in named_sites(self.resources) if a.symbol)
        two = Area(0x40400000, 0x40400008, 'core', symbol='first')
        one = Area(0x40400004, 0x40400008, 'module:sq-video', symbol='second')
        self.assertTrue(audit_areas([two, one]))
        self.assertTrue(audit_areas([*self.areas, Area(hook.lo, hook.hi, 'module:lut-3d', symbol='late')]))

    def test_dram_blocks_match_the_headers(self):
        cc = os.environ.get('CC') or shutil.which('clang')
        if not cc:
            self.skipTest('needs clang')
        typed = [d for d in self.resources['dram'] if 'type' in d]
        self.assertGreater(len(typed), 40)
        lines = [f'#include "{h}"' for h in TYPE_HEADERS]
        for d in typed:
            lines.append(f'_Static_assert({d["macro"]} == {d["lo"]}ull, "{d["name"]}: address");')
            lines.append(f'_Static_assert(sizeof({d["type"]}) <= {d["hi"]}ull - {d["lo"]}ull, "{d["name"]}: size");')
        dirs = sorted({str(p.parent) for top in ('core', 'modules') for p in (REPO_ROOT / top).rglob('*.h')
                       if p.parent.name != 'freestanding'})
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp, 'layout.c')
            src.write_text('\n'.join(lines) + '\n', encoding='utf-8')
            r = subprocess.run([cc, '-w', '-std=gnu17', '-fsyntax-only', *(f'-I{d}' for d in dirs), str(src)],
                               capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr[-3000:])


class SourceScanTests(unittest.TestCase):
    def audit(self, text: str, name: str = 'core/demo/demo.h', other: str = '', bits=(), used_by=(),
              shared: str = '') -> list[str]:
        res = {'schema': '', 'hooks': [], 'patches': [],
               'dram': [{'name': 'a', 'lo': '0xA1171B000', 'hi': '0xA1171B100', 'owner': 'core', 'fields': ['0xA1171B010'],
                         'used_by': list(used_by)}],
               'flags': {'save': {'prefixes': ['Z8_NF_SAVE_'], 'bits': [{'bit': b, 'name': n, 'owner': 'core'} for n, b in bits]}}}
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp, name)
            path.parent.mkdir(parents=True)
            path.write_text(text, encoding='utf-8')
            (path.parent / 'other.c').write_text(other, encoding='utf-8')
            (Path(tmp) / 'core/include').mkdir(parents=True, exist_ok=True)
            (Path(tmp) / 'core/include/shared.h').write_text(shared, encoding='utf-8')
            return audit_sources(res, Path(tmp))

    def test_registered_addresses(self):
        self.assertEqual(self.audit('#define A UINT64_C(0x0A1171B000)\n#define F (A + 0x10u)\n#define E_END 0xA1171B100ull\n'), [])

    def test_end_of_a_block_is_not_a_place_for_state(self):
        self.assertEqual(len(self.audit('#define STATE_VA UINT64_C(0xA1171B100)\n')), 1)
        self.assertEqual(len(self.audit('void f(void) { *(int *)0xA1171B100 = 1; }\n', 'core/demo/a.c')), 1)
        self.assertEqual(self.audit('_Static_assert(A + sizeof(T) <= UINT64_C(0xA1171B100), "fits");\n'), [])

    def test_new_address(self):
        self.assertEqual(len(self.audit('#define S UINT64_C(0xA1171D3A0)\n')), 1)
        self.assertEqual(len(self.audit('#define A UINT64_C(0xA1171B000)\n#define S \\\n  ((uintptr_t)A + 0x20u)\n')), 1)
        self.assertEqual(len(self.audit('void f(void) { *(int *)0xa1171d3a0 = 1; }\n', 'core/demo/a.c')), 1)
        self.assertEqual(len(self.audit('#define Q ((struct q *)(uintptr_t)UINT64_C(0xa1171d3a0))\n')), 1)
        self.assertEqual(len(self.audit('STATE = 0xA1171D3A0\n', 'core/demo/a.py')), 1)

    def test_state_behind_code_area(self):
        self.assertEqual(len(self.audit('#define S UINT64_C(0xA10005C00)\n')), 1)

    def test_comments_do_not_count(self):
        self.assertEqual(self.audit('/* 0xA1171D3A0 */ // 0xA1171D3A0\nint x;\n'), [])

    def test_new_request_bit(self):
        self.assertEqual(len(self.audit('#define Z8_NF_SAVE_NEW (1u << 20)\n')), 1)

    def test_address_of_another_module(self):
        for text in ('#define MINE UINT64_C(0xA1171B000)\n', 'int *p = (int *)(0xA1171B000 + 4);\n',
                     'int *p = (int *)0xE1171B000;\n'):
            found = self.audit(text, 'modules/demo/a.c')
            self.assertTrue(found and 'does not list module:demo' in found[0], text)
            self.assertEqual(self.audit(text, 'modules/demo/a.c', used_by=['module:demo']), [])

    def test_block_of_another_module_through_a_shared_macro(self):
        shared = '#define A_VA UINT64_C(0xA1171B000)\n#define A_PTR(t) ((t *)(uintptr_t)A_VA)\n#define A_END 0xA1171B100ull\n'
        for text, ok in (('#define MINE ((volatile unsigned *)(uintptr_t)A_VA)\nvoid f(void) { *MINE = 1; }\n', False),
                         ('void f(void) { *(int *)A_VA = 1; }\n', False), ('void f(void) { *A_PTR(int) = 1; }\n', False),
                         ('_Static_assert(A_VA == 1, "x");\nunsigned long e = A_END;\n/* A_VA */\n', True)):
            for users in ([], ['module:demo']):
                got = self.audit(text, 'modules/demo/a.c', used_by=users, shared=shared)
                self.assertEqual(got == [], ok or bool(users), (text, got))

    def test_macro_name_means_the_closest_definition(self):
        self.assertEqual(self.audit('#define A_VA UINT64_C(0x1000)\nunsigned long e = A_VA;\n', 'modules/demo/a.c',
                                    shared='#define A_VA UINT64_C(0xA1171B000)\n'), [])

    def test_request_bit_forms(self):
        name = 'Z8_NF_SAVE_DEMO'
        for text in ('#define BIT(n) (1u << (n))\n#define Z8_NF_SAVE_DEMO BIT(13)\n', 'enum { Z8_NF_SAVE_DEMO = 1u << 13 };\n'):
            self.assertTrue(self.audit(text), text)
            self.assertTrue(self.audit(text, bits=[(name, 13)]), text)
        self.assertEqual(self.audit('#define Z8_NF_SAVE_DEMO (1u << 13)\n', bits=[(name, 13)]), [])
        self.assertTrue(self.audit('#define Z8_NF_SAVE_DEMO (1u << 13)\n', bits=[(name, 20)]))
        self.assertTrue(self.audit('#define Z8_NF_SAVE_DEMO (3u << 13)\n', bits=[(name, 13)]))

    def test_same_macro_name_in_two_files(self):
        text = '#define IDX 20\n#define Z8_NF_SAVE_DEMO (1u << IDX)\n'
        self.assertEqual(self.audit(text, other='#define IDX 13\n', bits=[('Z8_NF_SAVE_DEMO', 20)]), [])
        text = text.replace('20', '13')
        self.assertTrue(self.audit(text, other='#define IDX 20\n', bits=[('Z8_NF_SAVE_DEMO', 20)]))

    def test_macro_arithmetic(self):
        m = Macros()
        m.add('a.h', '#define A UINT64_C(0x10)\n#define B ((uint32_t)A * 2u + (1u << 4))\n#define C f(3)\n#define D D\n')
        self.assertEqual({n: v for _, n, v in m.values()}, {'A': 16, 'B': 48})


class LedgerTests(unittest.TestCase):
    def setUp(self):
        self.stock = bytes(0x1000)
        self.image = bytearray(self.stock)
        self.ledger = WriteLedger(self.stock, [
            Area(BASE + 0x100, BASE + 0x200, 'core', bank=True),
            Area(BASE + 0x200, BASE + 0x300, 'module:a', bank=True),
            Area(BASE + 0x400, BASE + 0x404, 'module:a', symbol='a_entry'),
            Area(BASE + 0x404, BASE + 0x408, 'module:b', ('module:a',)),
        ])

    def put(self, off: int, data: bytes = b'\1\2\3\4'):
        self.image[off:off + len(data)] = data

    def assertProblem(self, text: str):
        with self.assertRaisesRegex(ValueError, text):
            self.ledger.finish(self.image)

    def test_owned_writes(self):
        self.put(0x100)
        self.ledger.step('core', self.image)
        self.put(0x404)
        self.ledger.step('module:a', self.image)
        self.put(0x404, b'\5')
        self.ledger.step('module:b', self.image)
        self.ledger.finish(self.image)
        self.assertEqual([w['owner'] for w in self.ledger.report()['written']], ['core', 'module:b'])

    def test_unregistered_write(self):
        self.put(0x304)
        self.ledger.step('core', self.image)
        self.assertEqual(self.ledger.report()['unregistered'],
                         [{'lo': '0x40160304', 'hi': '0x40160308', 'owner': 'core'}])
        self.assertProblem('unregistered bytes 0x40160304')

    def test_write_into_another_owner(self):
        self.put(0x1F0, b'\1' * 0x20)
        self.ledger.step('core', self.image)
        self.assertProblem('0x40160200..0x40160210, which belongs to module:a')

    def test_unrecorded_write(self):
        self.put(0x100)
        self.assertProblem('changed after the last recorded step')

    def test_linker_output_belongs_to_its_source(self):
        a, b = Path('/x/a.c.o'), Path('/x/b.c.o')
        text = (f'{BASE + 0x100:16x} {BASE + 0x100:16x}       20     4 .text\n'
                f'{BASE + 0x100:16x} {BASE + 0x100:16x}        8     4         {a}:(.text.f)\n'
                f'{BASE + 0x100:16x} {BASE + 0x100:16x}        8     1                 f\n'
                f'{BASE + 0x110:16x} {BASE + 0x110:16x}       10     4         {b}:(.text.g)\n')
        self.put(0x100, b'\1' * 0x20)
        self.ledger.linked_step(self.image, read_link_map(text, {a: 'module:a', b: 'module:b'}))
        self.ledger.finish(self.image)
        self.assertEqual([(int(w['lo'], 16) - BASE, w['owner']) for w in self.ledger.report()['written']],
                         [(0x100, 'module:a'), (0x108, 'core'), (0x110, 'module:b')])

    def test_linker_output_outside_banks(self):
        self.put(0x400)
        self.ledger.linked_step(self.image, SpanMap())
        self.assertProblem('outside every ROM bank')

    def hook(self, name: str, owner: str, target: int = BASE + 0x210, claimed: int = BASE + 0x210,
             kind: str = 'B'):
        self.put(0x400, branch(BASE + 0x400, target))
        self.ledger.hook_step(self.image, [Hook(BASE + 0x400, name, claimed, kind)], {name: owner})

    def test_hook(self):
        self.hook('a_entry', 'module:a')
        self.ledger.finish(self.image)

    def test_hook_with_wrong_handler(self):
        self.hook('b_entry', 'module:b')
        self.assertProblem('registered for a_entry, not b_entry')

    def test_hook_with_foreign_handler(self):
        self.hook('a_entry', 'module:b')
        self.assertProblem('belongs to module:a')

    def test_unregistered_hook_names_its_handler(self):
        self.put(0x500, branch(BASE + 0x500, BASE + 0x210))
        self.ledger.hook_step(self.image, [Hook(BASE + 0x500, 'new_entry', BASE + 0x210, 'B')], {'new_entry': 'module:a'})
        self.assertEqual(self.ledger.report()['unregistered'],
                         [{'lo': '0x40160500', 'hi': '0x40160504', 'owner': 'module:a', 'handler': 'new_entry'}])
        self.assertProblem('module:a changed unregistered bytes 0x40160500')

    def test_hook_with_wrong_target(self):
        self.hook('a_entry', 'module:a', target=BASE + 0x214)
        self.assertProblem('does not reach a_entry')

    def test_hook_with_wrong_instruction(self):
        self.hook('a_entry', 'module:a', kind='BL')
        self.assertProblem('does not reach a_entry')

    def test_hook_registration_is_checked_without_a_change(self):
        self.put(0x400, branch(BASE + 0x400, BASE + 0x210))
        self.ledger = WriteLedger(self.image, [Area(BASE + 0x400, BASE + 0x404, 'module:a', symbol='a_entry')])
        self.hook('b_entry', 'core')
        self.assertProblem('registered for a_entry, not b_entry')

    def test_pointer_hook(self):
        areas = [Area(BASE + 0x400, BASE + 0x408, 'module:a', symbol='a_entry')]
        for value, ok in ((BASE + 0x210, True), (BASE + 0x214, False)):
            image = bytearray(self.stock)
            image[0x400:0x408] = value.to_bytes(8, 'little')
            ledger = WriteLedger(self.stock, areas)
            ledger.hook_step(image, [Hook(BASE + 0x400, 'a_entry', BASE + 0x210, 'PTR64')], {'a_entry': 'module:a'})
            if ok:
                ledger.finish(image)
            else:
                self.assertRaisesRegex(ValueError, 'does not reach a_entry', ledger.finish, image)

    def test_extensions_check_padding_owner_size_and_old_prefix(self):
        start = BASE + len(self.stock) + 16
        area = Area(start, start + 20, 'compat:a', bank=True)
        good = self.stock + bytes(16) + b'new payload'
        ledger = WriteLedger(self.stock, [area])
        ledger.step('core', self.stock)
        ledger.extend('compat:a', good, start)
        ledger.finish(good)
        self.assertEqual(ledger.report()['extensions'], [
            {'owner': 'compat:a', 'padding': 16, 'lo': hex(start), 'hi': hex(start + 11)}])
        for owner, image, where in (
            ('compat:b', good, start),
            ('compat:a', good + bytes(10), start),
            ('compat:a', good, start + 4),
            ('compat:a', self.stock + b'X' + good[len(self.stock) + 1:], start),
            ('compat:a', self.stock, start),
        ):
            with self.subTest(owner=owner, length=len(image), start=where), self.assertRaises(ValueError):
                WriteLedger(self.stock, [area]).extend(owner, image, where)
        ledger = WriteLedger(self.stock, [area])
        corrupt = b'X' + good[1:]
        ledger.extend('compat:a', corrupt, start)
        ledger.step('compat:a', corrupt)
        self.assertRaisesRegex(ValueError, 'unregistered bytes', ledger.finish, corrupt)
        ledger = WriteLedger(self.stock, [area])
        ledger.extend('compat:a', good, start)
        self.assertRaisesRegex(ValueError, 'after the last recorded step', ledger.finish, good[:-1] + b'X')

    def test_wrapped_hook_requires_every_continuation(self):
        site, handler, inner, outer = (BASE + off for off in (0x400, 0x210, 0x100, 0x140))
        def finish(a: int, b: int):
            ledger = WriteLedger(self.stock, [Area(BASE + 0x100, BASE + 0x200, 'core', bank=True),
                                              Area(site, site + 4, 'module:a', ('core',), symbol='start')])
            self.put(0x100, bytes(4))
            self.put(0x140, bytes(4))
            self.put(0x400, branch(site, handler))
            ledger.hook_step(self.image, [Hook(site, 'start', handler, 'B')], {'start': 'module:a'})
            for at, to in ((inner, a), (outer, b)):
                self.put(at - BASE, branch(at, to))
                self.put(0x400, branch(site, at))
                ledger.step('core', self.image)
                ledger.gate(site, at, at + 4)
            ledger.finish(self.image)
        finish(handler, inner)
        self.assertRaisesRegex(ValueError, 'does not continue', finish, handler, handler)
        self.assertRaisesRegex(ValueError, 'does not continue', finish, handler + 4, inner)

    def test_indirect_tail_requires_one_register_and_exact_handler(self):
        site, target, wrapper = BASE + 0x400, BASE + 0x210, BASE + 0x100
        def finish(value: int, register: int):
            ledger = WriteLedger(self.stock, [Area(wrapper, wrapper + 12, 'core', bank=True),
                                              Area(site, site + 4, 'module:a', ('core',), symbol='start')])
            self.put(0x100, bytes(12))
            self.put(0x400, branch(site, target, link=True))
            ledger.hook_step(self.image, [Hook(site, 'start', target, 'BL')], {'start': 'module:a'})
            words = (0x52800001 | (value & 0xFFFF) << 5, 0x72A00001 | (value >> 16) << 5,
                     0xD61F0000 | register << 5)
            self.put(0x100, b''.join(w.to_bytes(4, 'little') for w in words))
            self.put(0x400, branch(site, wrapper, link=True))
            ledger.step('core', self.image)
            ledger.gate(site, wrapper, wrapper + 12, indirect_tail=True)
            ledger.finish(self.image)
        finish(target, 1)
        self.assertRaisesRegex(ValueError, 'does not continue', finish, target, 2)
        self.assertRaisesRegex(ValueError, 'does not continue', finish, target + 4, 1)

    def test_exact_gate_continuation_ignores_a_decoy_branch(self):
        site, handler, gate = BASE + 0x400, BASE + 0x210, BASE + 0x100
        image = bytearray(self.stock)
        ledger = WriteLedger(self.stock, [Area(gate, gate + 0x20, 'core', bank=True),
                                          Area(site, site + 4, 'module:a', ('core',), symbol='entry')])
        image[0x400:0x404] = branch(site, handler)
        ledger.hook_step(image, [Hook(site, 'entry', handler, 'B')], {'entry': 'module:a'})
        image[0x400:0x404] = branch(site, gate)
        image[0x100:0x104] = branch(gate, handler)
        image[0x104:0x108] = branch(gate + 4, handler + 4)
        ledger.step('core', image)
        for bad in (gate - 4, gate + 1, gate + 8):
            with self.assertRaisesRegex(ValueError, 'continuation'):
                ledger.gate(site, gate, gate + 8, resume=bad)
        ledger.gate(site, gate, gate + 8, resume=gate + 4)
        with self.assertRaisesRegex(ValueError, 'does not continue'):
            ledger.finish(image)

    def test_gate_in_front_of_a_hook(self):
        site, handler, gate = BASE + 0x400, BASE + 0x210, BASE + 0x100
        def finish(word: bytes, back: int, declared: bool = True):
            image = bytearray(self.stock)
            ledger = WriteLedger(self.stock, [Area(BASE + 0x100, BASE + 0x200, 'core', bank=True),
                                              Area(site, site + 4, 'module:a', ('core',), symbol='a_entry')])
            image[0x400:0x404] = branch(site, handler)
            ledger.hook_step(image, [Hook(site, 'a_entry', handler, 'B')], {'a_entry': 'module:a'})
            image[0x400:0x404] = word
            image[0x108:0x10C] = branch(gate + 8, back)
            ledger.step('core', image)
            if declared:
                ledger.gate(site, gate, gate + 0x20)
            ledger.finish(image)
        finish(branch(site, gate), handler)
        for word in (branch(site, gate + 4), branch(site, gate, link=True), bytes.fromhex('1f2003d5'), bytes(4)):
            self.assertRaisesRegex(ValueError, 'no longer reaches a_entry', finish, word, handler)
        self.assertRaisesRegex(ValueError, 'does not continue to a_entry', finish, branch(site, gate), handler + 4)
        self.assertRaisesRegex(ValueError, 'no longer reaches a_entry', finish, branch(site, gate), handler, False)

    def test_link_map_must_be_understood(self):
        for text in ('', '        40160100         40160100        8     4        /x/a.c.o:(.text.f)\n'):
            self.assertRaises(ValueError, read_link_map, text, {Path('/x/a.c.o'): 'core'})

    def test_hook_changed_later(self):
        self.hook('a_entry', 'module:a')
        self.put(0x400)
        self.ledger.step('module:a', self.image)
        self.assertProblem('outside a hook step')

    def test_hook_written_as_a_plain_patch(self):
        self.put(0x400, branch(BASE + 0x400, BASE + 0x214))
        self.ledger.step('module:a', self.image)
        self.assertProblem('outside a hook step')

    def test_early_hook_replaced_by_the_final_one(self):
        self.put(0x400, branch(BASE + 0x400, BASE + 0x214))
        self.ledger.step('module:a', self.image)
        self.hook('a_entry', 'module:a')
        self.ledger.finish(self.image)

    def test_two_hooks_at_one_site(self):
        site = BASE + 0x400
        self.put(0x400, branch(site, BASE + 0x210))
        self.ledger.hook_step(self.image, [Hook(site, 'a_entry', BASE + 0x210, 'B')] * 2, {'a_entry': 'module:a'})
        self.assertProblem('Two hooks')

    def test_overlapping_areas(self):
        with self.assertRaises(ValueError):
            WriteLedger(self.stock, [Area(BASE, BASE + 8, 'core'), Area(BASE + 4, BASE + 12, 'module:a')])

    def test_changed_words_matches_brute_force(self):
        rng = random.Random(1)
        for size in (0x40, 0x1235, 0x24003):
            old = bytearray(rng.randbytes(size))
            new = bytearray(old)
            for _ in range(rng.randrange(1, 60)):
                new[rng.randrange(size)] ^= 0x55
            want = {i // 4 for i in range(size) if old[i] != new[i]}
            got = {w for lo, hi in changed_words(old, new) for w in range(lo // 4, (hi + 3) // 4)}
            self.assertEqual(got, want)

    def test_span_map_split(self):
        m = SpanMap()
        m.put(0, 100, 'a')
        m.put(40, 60, 'b')
        self.assertEqual(m.items, [(0, 40, 'a'), (40, 60, 'b'), (60, 100, 'a')])
        self.assertEqual(m.overlapping(39, 41), [(0, 40, 'a'), (40, 60, 'b')])

    def test_sites_never_cover_an_unchanged_instruction(self):
        code, table = 0x40400000, 0x42B00000
        def two(lo):
            return [('core', lo, lo + 4), ('core', lo + 8, lo + 12)]
        self.assertEqual(merge_sites({}, two(code), []), {'core': [(code, code + 4), (code + 8, code + 12)]})
        self.assertEqual(merge_sites({}, two(table), []), {'core': [(table, table + 12)]})
        got = merge_sites({}, [*two(table), ('module:a', table + 4, table + 8)], [])
        self.assertEqual(got['core'], [(table, table + 4), (table + 8, table + 12)])

    def test_symbol_defined_twice_has_no_owner(self):
        listing = '/x/a.c.o: 0000000000000000 T one\n/x/b.c.o: 0000000000000000 T one\n/x/b.c.o: 0000000000000000 T two\n'
        with unittest.mock.patch('subprocess.check_output', return_value=listing):
            owners = symbol_owners({Path('/x/a.c.o'): 'core', Path('/x/b.c.o'): 'module:b'})
        self.assertEqual(owners, {'one': 'ambiguous', 'two': 'module:b'})


if __name__ == '__main__':
    unittest.main()
