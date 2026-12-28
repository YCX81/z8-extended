# SPDX-License-Identifier: GPL-3.0-only
"""lut-dial: manifest, selection, IDs of texts and pictures, the pictures, and the assembly entries.

The assembly test needs clang with the AArch64 target and llvm-objdump (Z8_LLVM_BIN, else the usual places,
else PATH). Z8_STOCK_MAIN names the stock MAIN for the tests of the stock words and of the combined picture.
What is missing is skipped.
"""
from __future__ import annotations

import os
import re
import shutil
import struct
import subprocess
import tempfile
import unittest
import zlib
from pathlib import Path

from core.pipeline import features, zone
from core.pipeline.registry import REPO_ROOT, build_plan

MID = 'lut-dial'
BASE = 0x40160000
MANIFESTS = zone.load_manifests(REPO_ROOT)
MANIFEST = MANIFESTS[MID]
ICONS: dict = {'__name__': 'icons'}
exec(compile((REPO_ROOT / 'modules' / MID / 'icons.py').read_text(encoding='utf-8'), 'icons.py', 'exec'), ICONS)


def find_tool(name: str) -> str | None:
    for d in filter(None, (os.environ.get('Z8_LLVM_BIN'), '/opt/homebrew/opt/llvm@21/bin', '/usr/lib/llvm-21/bin')):
        if Path(d, name).is_file():
            return str(Path(d, name))
    return shutil.which(name)


def stock_main() -> bytes | None:
    path = Path(os.environ.get('Z8_STOCK_MAIN', '/nonexistent'))
    return path.read_bytes() if path.is_file() else None


def picture_stock(picture: bytes) -> bytes:
    """A stand-in for the stock MAIN with one picture."""
    at = ICONS['ICON_TABLE'] - BASE + 24 * ICONS['PICTURE_CONTROL']
    stock = bytearray(at + 24)
    stock[0x1000:0x1000 + len(picture)] = picture
    struct.pack_into('<IIQQ', stock, at, 256, len(picture), 0, BASE + 0x1000)
    return bytes(stock)


class SelectionTests(unittest.TestCase):
    def test_only_the_full_profile_has_it(self):
        self.assertIn(MID, build_plan()['enabled_modules'])
        self.assertNotIn(MID, build_plan(profile='core-no-lut')['enabled_modules'])
        self.assertNotIn(MID, build_plan(disable=[MID])['enabled_modules'])

    def test_it_goes_with_lut_3d(self):
        self.assertFalse({MID, 'lut-3d'} & set(build_plan(disable=['lut-3d'])['enabled_modules']))
        for selection in ({'disable': ['lut-3d']}, {'profile': 'core-no-lut'}):
            with self.assertRaises(ValueError):
                build_plan(**selection, enable=[MID])


class ManifestTests(unittest.TestCase):
    def test_no_problems(self):
        self.assertEqual(features.check(MANIFEST), [])
        self.assertEqual(features.check_all(MANIFESTS), [])

    def test_bad_texts_and_icons(self):
        for change in ({'texts': {'a b': 'x'}}, {'texts': {'a': {'en': 'x'}}}, {'icons': {'a': 'a.png'}}, {'icons': {'1': 'a.py'}}):
            self.assertTrue(features.check({**MANIFEST, **change}), change)
        other = {**MANIFEST, 'id': 'other', 'config': {**MANIFEST['config'], 'magic': 'OTHR'}}
        self.assertTrue(features.check_all({**MANIFESTS, 'other': other}))

    def test_bindings_fit(self):
        self.assertEqual([v['max'] for v in MANIFEST['config']['values']], [63] * 8)

    def test_stock_words(self):
        stock = stock_main()
        if stock is None:
            self.skipTest('Z8_STOCK_MAIN is not set')
        for h in MANIFEST['hooks']:
            at, word = int(h['va'], 16) - BASE, bytes.fromhex(h['stock'])
            self.assertEqual(stock[at:at + len(word)], word, h['va'])


class IdTests(unittest.TestCase):
    def generate(self, *modules: str) -> str:
        icons = {n: b'\x89PNG\r\n\x1a\n' for m in modules for n in MANIFESTS[m].get('icons', {})}
        return features.generate_c(list(modules), MANIFESTS, icons)

    def test_unique_ids_from_the_free_ranges(self):
        ids = [int(v, 16) for v in re.findall(r'const uint32_t lut_dial_\w+ = (0x\w+)u;', self.generate('dx-fx', MID))]
        self.assertEqual(len(set(ids)), 4)
        self.assertTrue(all(i in features.TEXT_IDS or i in features.ICON_IDS for i in ids))

    def test_nothing_without_the_module(self):
        code = self.generate('dx-fx')
        self.assertNotIn('lut_dial', code)
        self.assertIn('z8_feature_text_count = 0;', code)
        self.assertIn('z8_feature_icon_count = 0;', code)

    def test_too_many(self):
        many = {**MANIFEST, 'texts': {f't{i}': 'x' for i in range(len(features.TEXT_IDS) + 1)}, 'icons': {}}
        with self.assertRaises(ValueError):
            features.generate_c([MID], {MID: many})


class PictureTests(unittest.TestCase):
    def test_round_trip_and_filters(self):
        w, h = ICONS['W'], ICONS['H']
        pixels = [[(x * 7 + y * y) & 255 for x in range(w)] for y in range(h)]
        self.assertEqual(ICONS['decode'](ICONS['encode'](pixels)), pixels)
        raw = b''
        for y in range(h):                      # each line with another PNG filter
            kind, line = y % 5, bytearray()
            for x in range(w):
                a, b = pixels[y][x - 1] if x else 0, pixels[y - 1][x] if y else 0
                c = pixels[y - 1][x - 1] if x and y else 0
                p = a + b - c
                near = min((abs(p - a), 0, a), (abs(p - b), 1, b), (abs(p - c), 2, c))[2]
                line.append(pixels[y][x] - (0, a, b, (a + b) // 2, near)[kind] & 255)
            raw += bytes([kind]) + line
        png = ICONS['encode'](pixels)
        at = png.index(b'IDAT')
        size = struct.unpack_from('>I', png, at - 4)[0]
        data = zlib.compress(raw)
        filtered = png[:at - 4] + struct.pack('>I', len(data)) + b'IDAT' + data + b'\0' * 4 + png[at + 4 + size + 4:]
        self.assertEqual(ICONS['decode'](filtered), pixels)

    def check_both(self, stock: bytes):
        icons = features.make_icons(REPO_ROOT, [MID], MANIFESTS, stock)
        self.assertEqual(set(icons), {'lut_dial_icon_lut', 'lut_dial_icon_both'})
        self.assertEqual(icons, features.make_icons(REPO_ROOT, [MID], MANIFESTS, stock))
        both = ICONS['decode'](icons['lut_dial_icon_both'])
        self.assertGreater(sum(both[2][10:37]), 0)       # the cube is upper left
        self.assertEqual(both[33][40], 255)              # the frame of Picture Control is lower right
        self.assertEqual(both[35], [0] * ICONS['W'])

    def test_pictures(self):
        self.check_both(picture_stock(ICONS['encode']([[90] * ICONS['W'] for _ in range(ICONS['H'])])))

    def test_pictures_of_the_real_stock(self):
        stock = stock_main()
        if stock is None:
            self.skipTest('Z8_STOCK_MAIN is not set')
        self.check_both(stock)

    def test_wrong_stock(self):
        with self.assertRaises(ValueError):
            features.make_icons(REPO_ROOT, [MID], MANIFESTS, picture_stock(b'\0' * 100))

    def test_no_picture_files_in_the_repository(self):
        self.assertEqual([p for p in (REPO_ROOT / 'modules' / MID).rglob('*') if p.suffix in ('.png', '.bin')], [])


class Cpu:
    """Runs the few instructions that the entries use. A called C function destroys what it may destroy."""

    def __init__(self, code: dict[str, list[tuple[str, str, str]]], calls: dict, memory: dict[int, int]):
        self.code, self.calls = code, calls
        self.x = [0x1111_0000_0000_0000 * (i % 7) + 0xABC0_0000 + i for i in range(31)]
        self.sp = 0x8000_0000
        self.m = dict(memory)                     # 32-bit words
        self.low = self.sp

    def reg(self, name: str) -> int:
        return self.sp if name == 'sp' else 0 if name in ('wzr', 'xzr') else self.x[int(name[1:])] & (0xFFFFFFFF if name[0] == 'w' else ~0)

    def put(self, name: str, value: int):
        if name == 'sp':
            self.sp = value
            self.low = min(self.low, value)
        else:
            self.x[int(name[1:])] = value & (0xFFFFFFFF if name[0] == 'w' else 0xFFFFFFFFFFFFFFFF)

    def load(self, at: int, size: int) -> int:
        if size == 8:
            return self.load(at, 4) | self.load(at + 4, 4) << 32
        word = self.m[at & ~3]
        return word if size == 4 else word >> 8 * (at & 2) & 0xFFFF

    def store(self, at: int, size: int, value: int):
        for i in range(0, size, 4):
            self.m[at + i] = value >> 8 * i & 0xFFFFFFFF

    def run(self, name: str):
        """Returns where the entry goes on: a symbol, an address or 'ret'."""
        lines, at = self.code[name], 0
        while True:
            op, args, target = lines[at]
            at += 1
            a = re.findall(r'\[[^]]*\]!?|[^,\s]+', args)
            if op in ('stp', 'ldp', 'str', 'ldr', 'ldrh'):
                pair = op in ('stp', 'ldp')
                base, *off = re.findall(r'[^\[\],\s!]+', a[2 if pair else 1])
                rest = a[3 if pair else 2:]
                offset = int(off[0][1:], 0) if off else 0
                address = self.reg(base) + offset
                size = 2 if op == 'ldrh' else 8 if a[0][0] == 'x' else 4
                if args.endswith('!'):
                    self.put(base, address)
                if base == 'sp':
                    assert self.sp <= address, 'below the stack pointer'
                for i, r in enumerate(a[:2] if pair else a[:1]):
                    if op.startswith('st'):
                        self.store(address + i * size, size, self.reg(r))
                    else:
                        self.put(r, self.load(address + i * size, size))
                if rest:
                    self.put(base, self.reg(base) + int(rest[0][1:], 0))
            elif op in ('add', 'sub'):
                self.put(a[0], self.reg(a[1]) + (1 if op == 'add' else -1) * int(a[2][1:], 0))
            elif op == 'mov':
                self.put(a[0], int(a[1][1:], 0) if a[1][0] == '#' else self.reg(a[1]))
            elif op == 'movk':
                shift = int(a[3][1:]) if len(a) > 2 else 0
                self.put(a[0], self.reg(a[0]) & ~(0xFFFF << shift) | int(a[1][1:], 0) << shift)
            elif op == 'cbz':
                if not self.reg(a[0]):
                    at = int(target)
            elif op == 'bl':
                assert self.sp % 16 == 0
                result = self.calls[target](self)
                for i in (*range(19), 30):
                    self.x[i] = 0xDEAD_0000_0000_0000 + i
                self.x[0] = 0xDEAD_BEEF_0000_0000 | result
            elif op == 'b':
                return target
            elif op == 'br':
                return self.reg(a[0])
            elif op == 'ret':
                return 'ret'
            else:
                raise AssertionError(f'unknown instruction {op} {args}')


class EntryTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        clang, objdump = find_tool('clang'), find_tool('llvm-objdump')
        if not clang or not objdump:
            raise unittest.SkipTest('clang or llvm-objdump is missing')
        with tempfile.TemporaryDirectory() as tmp:
            obj = Path(tmp, 'hooks.o')
            subprocess.run([clang, '--target=aarch64-none-elf', '-c', str(REPO_ROOT / 'modules' / MID / 'src/hooks.S'), '-o', str(obj)], check=True)
            text = subprocess.check_output([objdump, '-d', '-r', '--no-show-raw-insn', str(obj)], text=True)
        cls.code, lines = {}, []
        for line in text.splitlines():
            if m := re.match(r'[0-9a-f]+ <(\w+)>:', line):
                lines = cls.code[m[1]] = []
            elif m := re.search(r'R_AARCH64_(?:CALL|JUMP)26\s+(\w+)', line):
                lines[-1] = (*lines[-1][:2], m[1])
            elif m := re.match(r'\s*([0-9a-f]+):\s+(\S+)\s*(.*)', line):
                args = re.sub(r'\s*//.*', '', m[3])
                to = re.search(r'0x([0-9a-f]+) <', args)
                lines.append((m[2], args, str(int(to[1], 16) // 4) if to else ''))

    def go(self, name: str, function: str, result: int = 0, seen=None, memory=None, set_up=None):
        """Runs an entry. Returns where it goes, the registers before and after, and the CPU."""
        def call(cpu):
            if seen:
                seen(cpu)
            return result
        cpu = Cpu(self.code, {function: call}, memory or {})
        if set_up:
            set_up(cpu)
        before = list(cpu.x)
        where = cpu.run(name)
        self.assertEqual(cpu.sp, 0x8000_0000)
        return where, before, cpu

    def same(self, before: list[int], cpu: Cpu, *changed: int):
        self.assertEqual([i for i in range(31) if cpu.x[i] != before[i] and i not in changed], [])

    def test_all_entries_are_hooks(self):
        self.assertLessEqual(set(self.code), {h['handler'] for h in MANIFEST['hooks']})
        self.assertEqual(len(self.code), 11)

    def test_not_ours(self):
        """If the C function returns 0, the next handler finds all registers as the stock code left them."""
        for entry, function in (('lut_dial_icon_entry', 'lut_dial_tile_icon'), ('lut_dial_banner_entry', 'lut_dial_tile_title'),
                                ('lut_dial_release_entry', 'lut_dial_release'), ('lut_dial_picture_entry', 'lut_dial_picture'),
                                ('lut_dial_picture_data_entry', 'lut_dial_picture_data')):
            with self.subTest(entry):
                where, before, cpu = self.go(entry, function, memory={0x8000_0000: 0, 0x8000_0004: 0})
                self.assertEqual(where, entry + '_next')
                self.same(before, cpu)

    def test_ours(self):
        where, before, cpu = self.go('lut_dial_icon_entry', 'lut_dial_tile_icon', 0x810E,
                                     lambda c: self.assertEqual(c.reg('w0'), c.reg('w21')))
        self.assertEqual((where, cpu.x[21], cpu.x[22]), (0x404CC4CC, 1, 0x810E))
        self.same(before, cpu, 16, 21, 22)
        where, before, cpu = self.go('lut_dial_banner_entry', 'lut_dial_tile_title', 0x1F42)
        self.assertEqual((where, cpu.x[21]), (0x404D312C, 0x1F42))
        self.same(before, cpu, 16, 21)
        seen = []
        where, before, cpu = self.go('lut_dial_release_entry', 'lut_dial_release', 1, lambda c: seen.append((c.reg('w0'), c.reg('w1'))),
                                     {0x8000_0000: 0, 0x8000_0004: 0x7777_0009})
        self.assertEqual((where, seen), (0x4048BE00, [(0, 9)]))
        self.same(before, cpu, 16)
        where, before, cpu = self.go('lut_dial_picture_entry', 'lut_dial_picture', 1,
                                     lambda c: seen.append((c.reg('w0') == c.reg('w8'), c.x[1])))
        self.assertEqual((where, seen[-1]), ('ret', (True, before[1])))
        self.same(before, cpu)
        where, before, cpu = self.go('lut_dial_picture_data_entry', 'lut_dial_picture_data', 1, lambda c: seen.append(tuple(c.x[:3])))
        self.assertEqual((where, seen[-1]), ('ret', tuple(before[:3])))
        self.same(before, cpu)

    def test_changed_values(self):
        for entry, function, register, args in (('lut_dial_grid_title_entry', 'lut_dial_grid_title', 20, (20, 19)),
                                                ('lut_dial_key_title_entry', 'lut_dial_key_title', 22, (22,))):
            seen = []
            where, before, cpu = self.go(entry, function, 0x1F4B, lambda c: seen.append(c.x[:2]))
            self.assertEqual((where, cpu.x[register]), (entry + '_next', 0x1F4B))
            self.assertEqual(seen[0][0], before[args[0]] & 0xFFFFFFFF)
            if len(args) > 1:
                self.assertEqual(seen[0][1], before[args[1]])
            self.same(before, cpu, register)

    def test_enable(self):
        def set_up(cpu):
            cpu.x[22] = 0x9000_0000
        seen = []
        where, before, cpu = self.go('lut_dial_enable_entry', 'lut_dial_tile_disabled', 0, lambda c: seen.append([c.reg(f'w{i}') for i in range(3)]),
                                     {0x9000_0000: 79}, set_up)
        self.assertEqual((where, cpu.reg('w9')), ('lut_dial_enable_entry_next', 0))
        self.assertEqual(seen, [[before[9] & 0xFFFFFFFF, 79, before[21] & 0xFFFFFFFF]])
        self.same(before, cpu, 9)

    def test_keys(self):
        def set_up(cpu):
            cpu.x[21] = 0x9000_0000

        def change(cpu):
            self.assertEqual((cpu.x[0], cpu.m[0x9000_0000], cpu.m[0x9000_0004]), (0x9000_0000, cpu.reg('w11'), cpu.reg('w8')))
            cpu.m[0x9000_0000], cpu.m[0x9000_0004] = 5, 6
        where, before, cpu = self.go('lut_dial_key_entry', 'lut_dial_keys', 0, change, None, set_up)
        self.assertEqual((where, cpu.x[11], cpu.x[8]), ('lut_dial_key_entry_next', 5, 6))
        self.same(before, cpu, 8, 11)

    def test_function_starts(self):
        where, before, cpu = self.go('lut_dial_activate_entry', 'lut_dial_activate', 1)
        self.assertEqual((where, cpu.x[0], cpu.x[29], cpu.x[30]), ('ret', 0, before[29], before[30]))
        where, before, cpu = self.go('lut_dial_activate_entry', 'lut_dial_activate', 0)
        self.assertEqual((where, cpu.x[29], cpu.x[30]), ('lut_dial_activate_entry_next', before[29], before[30]))
        self.same(before, cpu, *range(19))
        where, before, cpu = self.go('lut_dial_step_entry', '')
        self.assertEqual((where, cpu.x[1]), ('lut_dial_step', before[19] & 0xFFFFFFFF))
        self.same(before, cpu, 1)


if __name__ == '__main__':
    unittest.main()
