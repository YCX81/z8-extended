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

from core.pipeline.ownership import BASE, Area, SpanMap, WriteLedger, changed_words, symbol_owners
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
                       {'with_nfp': True, 'with_spaf': True}):
            self.assertEqual(audit_areas(areas_for_plan(build_plan(**kwargs))), [])

    def test_disabled_module_owns_nothing(self):
        owners = {a.owner for a in areas_for_plan(build_plan(disable=['bird-af']))}
        self.assertNotIn('module:bird-af', owners)
        self.assertNotIn('compat:nfp', owners)

    def test_overlapping_dram_blocks(self):
        # Two features that each took the hole behind the bird anchor.
        res = self.block('first', 0xA1171D3A0, 0xA1171D800)
        self.assertEqual(audit_dram(res, self.areas), [])
        res['dram'].append({'name': 'second', 'lo': '0xA1171D400', 'hi': '0xA1171D600', 'owner': 'core'})
        self.assertTrue(any('first' in p and 'second' in p for p in audit_dram(res, self.areas)))

    def test_dram_block_must_not_alias_rom(self):
        bank = next(a for a in self.areas if a.bank)
        lo = bank.lo + 0x9CF600000
        self.assertTrue(any('aliases ROM' in p for p in audit_dram(self.block('state', lo, lo + 16), self.areas)))

    def test_dram_block_outside_reserved_memory(self):
        self.assertTrue(audit_dram(self.block('stray', 0xA03000000, 0xA03000010), self.areas))

    def test_request_bit_used_twice(self):
        res = copy.deepcopy(self.resources)
        bits = res['flags']['save_dirty_mask']['bits']
        bits += [{'bit': 20, 'name': n, 'owner': 'core'} for n in ('Z8_NF_SAVE_HSRATE', 'Z8_NF_SAVE_VDC')]
        self.assertEqual(audit_flags(res), ['save_dirty_mask: bit 20 is used by Z8_NF_SAVE_HSRATE and Z8_NF_SAVE_VDC'])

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
    def audit(self, text: str, name: str = 'modules/demo/demo.h') -> list[str]:
        res = {'schema': '', 'hooks': [], 'patches': [],
               'dram': [{'name': 'a', 'lo': '0xA1171B000', 'hi': '0xA1171B100', 'owner': 'core', 'fields': ['0xA1171B010']}],
               'flags': {'save': {'prefixes': ['Z8_NF_SAVE_'], 'bits': []}}}
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp, name)
            path.parent.mkdir(parents=True)
            path.write_text(text, encoding='utf-8')
            return audit_sources(res, Path(tmp))

    def test_registered_addresses(self):
        self.assertEqual(self.audit('#define A UINT64_C(0x0A1171B000)\n#define F (A + 0x10u)\n#define E_END 0xA1171B100ull\n'), [])

    def test_end_of_a_block_is_not_a_place_for_state(self):
        self.assertEqual(len(self.audit('#define STATE_VA UINT64_C(0xA1171B100)\n')), 1)
        self.assertEqual(len(self.audit('void f(void) { *(int *)0xA1171B100 = 1; }\n', 'modules/demo/a.c')), 1)
        self.assertEqual(self.audit('_Static_assert(A + sizeof(T) <= UINT64_C(0xA1171B100), "fits");\n'), [])

    def test_new_address(self):
        self.assertEqual(len(self.audit('#define S UINT64_C(0xA1171D3A0)\n')), 1)
        self.assertEqual(len(self.audit('#define A UINT64_C(0xA1171B000)\n#define S \\\n  ((uintptr_t)A + 0x20u)\n')), 1)
        self.assertEqual(len(self.audit('void f(void) { *(int *)0xa1171d3a0 = 1; }\n', 'modules/demo/a.c')), 1)
        self.assertEqual(len(self.audit('#define Q ((struct q *)(uintptr_t)UINT64_C(0xa1171d3a0))\n')), 1)
        self.assertEqual(len(self.audit('STATE = 0xA1171D3A0\n', 'modules/demo/a.py')), 1)

    def test_state_behind_code_area(self):
        self.assertEqual(len(self.audit('#define S UINT64_C(0xA10005C00)\n')), 1)

    def test_comments_do_not_count(self):
        self.assertEqual(self.audit('/* 0xA1171D3A0 */ // 0xA1171D3A0\nint x;\n'), [])

    def test_new_request_bit(self):
        self.assertEqual(len(self.audit('#define Z8_NF_SAVE_NEW (1u << 20)\n')), 1)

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

    def test_linker_output_outside_banks(self):
        self.put(0x400)
        self.ledger.linked_step(self.image)
        self.assertProblem('outside every ROM bank')

    def hook(self, name: str, owner: str, target: int = BASE + 0x210, claimed: int = BASE + 0x210):
        self.put(0x400, branch(BASE + 0x400, target))
        self.ledger.hook_step(self.image, [(BASE + 0x400, name, claimed)], {name: owner})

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
        self.ledger.hook_step(self.image, [(BASE + 0x500, 'new_entry', BASE + 0x210)], {'new_entry': 'module:a'})
        self.assertEqual(self.ledger.report()['unregistered'],
                         [{'lo': '0x40160500', 'hi': '0x40160504', 'owner': 'module:a', 'handler': 'new_entry'}])
        self.assertProblem('module:a changed unregistered bytes 0x40160500')

    def test_hook_with_wrong_target(self):
        self.hook('a_entry', 'module:a', target=BASE + 0x214)
        self.assertProblem('does not reach a_entry')

    def test_hook_changed_later(self):
        self.hook('a_entry', 'module:a')
        self.put(0x400)
        self.ledger.step('module:a', self.image)
        self.assertProblem('changed its installed hook')

    def test_two_hooks_at_one_site(self):
        site = BASE + 0x400
        self.put(0x400, branch(site, BASE + 0x210))
        self.ledger.hook_step(self.image, [(site, 'a_entry', BASE + 0x210)] * 2, {'a_entry': 'module:a'})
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

    def test_sites_join_only_without_a_neighbour(self):
        lo = 0x40400000
        near = [('core', lo, lo + 4), ('core', lo + 12, lo + 16)]
        self.assertEqual(merge_sites({}, near, []), {'core': [(lo, lo + 16)]})
        got = merge_sites({}, [*near, ('module:a', lo + 8, lo + 12)], [])
        self.assertEqual(got['core'], [(lo, lo + 4), (lo + 12, lo + 16)])

    def test_symbol_defined_twice_has_no_owner(self):
        listing = '/x/a.c.o: 0000000000000000 T one\n/x/b.c.o: 0000000000000000 T one\n/x/b.c.o: 0000000000000000 T two\n'
        with unittest.mock.patch('subprocess.check_output', return_value=listing):
            owners = symbol_owners({Path('/x/a.c.o'): 'core', Path('/x/b.c.o'): 'module:b'})
        self.assertEqual(owners, {'one': 'ambiguous', 'two': 'module:b'})


if __name__ == '__main__':
    unittest.main()
