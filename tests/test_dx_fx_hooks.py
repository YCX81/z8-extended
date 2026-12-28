# SPDX-License-Identifier: GPL-3.0-only
"""Static checks for the DX-lens image-area trampolines and their table in core/pipeline/builder.py.

The stock image checks read the path in the environment variable Z8_STOCK_MAIN and skip when it is unset
or the file cannot be read.
The assembled checks of the simulation trampoline take clang from Z8_TEST_CLANG, else clang-21 or clang on
PATH, with ld.lld from the same directory, and skip when one of them is missing.
"""
from __future__ import annotations

import os
import re
import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

from core.pipeline.builder import BASE, DX_FX_GATE_VA, DX_FX_HOOKS, DX_FX_PRED38_SLOT, DX_FX_PRED38_STOCK
from core.pipeline.builder import DX_FX_PROP_GET_ENTRY, DX_FX_PROP_GET_STOCK, DX_FX_SIM_HOOK, DX_FX_SIM_NEXT, DX_FX_SIM_VA
from core.pipeline.builder import _verify_dx_fx_layout, check_paths_for_plan, enc_branch, required_paths_for_plan
from core.pipeline.registry import REPO_ROOT, build_plan, load_registry

ROOT = Path(__file__).resolve().parents[1]
ASM = ROOT / 'modules/dx-fx/src/dx_fx_hooks.S'
HEADER = ROOT / 'core/include/z8_nf_shared.h'
# The stock property lookup entry (mov w8, w0) stays stock unless the DX lens simulation is linked.
PROP_GET_ENTRY = 0x4101553C
PROP_GET_STOCK = bytes.fromhex('e803002a')

# DX-lens simulation (verification builds only, --enable dx-fx-sim).
SIM_MODULE = 'dx-fx-sim'
SIM_ASM = ROOT / 'modules/dx-fx/src/dx_fx_sim_hooks.S'
SIM_STUB = ROOT / 'modules/dx-fx/stub/dx_fx_sim_stub.c'
SIM_ENTRY = 'dx_fx_sim_get_entry'
SIM_VA = 0xA116D348C                   # DRAM simulation word: 0 = no simulation, else the value of property 0x4002D0C
SIM_NEXT = 0x41015540                  # the stock body follows the replaced entry instruction
SIM_SECTION_DIRECTIVE = '.section .text.dx_fx_sim_hooks, "ax", %progbits'
SIM_DEFSYMS = {'dx_fx_sim_next': SIM_NEXT, 'dx_fx_sim_va': SIM_VA}
SIM_LINK_BASE = 0x4094F700             # a stand-in address inside reserve_font_a for the test link
RESERVE_FONT_A = (0x4094B000, 0x40951000)
# The trampoline checks for property 0x4002D0C (DX lens) and 0x4002D13 (FX-area exemption flag) before
# it reads the simulation word. When the word is not 0, 0x4002D0C stores the word (1..3) and 0x4002D13
# stores 0 through x1 and returns 1. Otherwise it replays the stock entry and branches to the stock body.
# The off path (replay and branch) starts at instruction SIM_OFF_INDEX. b.ne and cbz both go there.
SIM_OFF_INDEX = 14
SIM_BODY = [
    ['movz', 'x16', '#0x2d0c'], ['movk', 'x16', '#0x400', 'lsl', '#16'],
    ['sub', 'w16', 'w0', 'w16'], ['cbz', 'w16', '@6'],
    ['cmp', 'w16', '#7'], ['b.ne', f'@{SIM_OFF_INDEX}'],
    ['ldr', 'x16', '=dx_fx_sim_va'], ['ldr', 'w17', '[x16]'],
    ['cbz', 'w17', f'@{SIM_OFF_INDEX}'],
    ['tbz', 'w0', '#0', '@11'], ['mov', 'w17', 'wzr'],
    ['str', 'w17', '[x1]'], ['mov', 'w0', '#1'], ['ret'],
    ['mov', 'w8', 'w0'], ['b', 'dx_fx_sim_next'],
]
# Mnemonics of the assembled code as capstone prints them: movz, movn and register moves all print as mov.
SIM_MNEMONICS = frozenset({'mov', 'movk', 'sub', 'cmp', 'b.ne', 'ldr', 'cbz', 'tbz', 'str', 'ret', 'b'})
# A write to wN is a write to xN. The trampoline may clobber x16 and x17 (entry after bl), x8 and w0 (the
# stock entry moves w0 to w8, the body returns in w0) and NZCV (cmp only).
SIM_WRITES = frozenset({'x16', 'x17', 'x8', 'x0'})

# (site, stock instruction word, trampoline symbol, stock target when the branch is taken, next instruction)
EXPECTED_HOOKS = (
    (0x40ED91C0, '69000035', 'dx_fx_area_skip_entry',    0x40ED91CC, 0x40ED91C4),
    (0x40ED9174, '69feff35', 'dx_fx_area_skip_hi_entry', 0x40ED9140, 0x40ED9178),
    (0x40ED8F9C, '2801080a', 'dx_fx_frame_fx_entry',     0x40ED8FA0, 0x40ED8FA0),
    (0x405E0560, 'a0000035', 'dx_fx_route_ok_entry',     0x405E0574, 0x405E0564),
    (0x4067C478, 'c0000034', 'dx_fx_route_skip_entry',   0x4067C490, 0x4067C47C),
    (0x4081C728, '00020034', 'dx_fx_ptp_a_entry',        0x4081C768, 0x4081C72C),
    (0x4081CDE4, '60010034', 'dx_fx_ptp_b_entry',        0x4081CE10, 0x4081CDE8),
    (0x4083FFD4, '20010034', 'dx_fx_ptp_c_entry',        0x4083FFF8, 0x4083FFD8),
)
PRED38_ENTRY = 'dx_fx_pred38_entry'
FRAME_FX_ENTRY = 'dx_fx_frame_fx_entry'
# The USB sites skip the stock USB block when the switch is on, so their on path goes to the next instruction.
# Every other branch site goes to the taken target.
ON_NEXT_PREFIX = 'dx_fx_ptp_'

SITE_LINE = re.compile(r'(?m)^\s*#\s*DXFX_SITE\s+(\S+)\s+(\S+)\s+(\S+)\s+(\S+)\s+(\S+)\s*$')
SECTION_DIRECTIVE = '.section .text.dx_fx_hooks, "ax", %progbits'
# The formal trampolines read the gate word, test one value, move one result and branch.
ALLOWED_MNEMONICS = frozenset({'ldr', 'cbz', 'cbnz', 'b', 'mov', 'and', 'ret'})
# x16 holds the gate word address, w17 the gate word. w8 is the result of the frame-size site.
# w0 is the result of the predicate function.
GATE_ONLY_WRITES = frozenset({'x16', 'w17'})
GATE_LOAD = [['ldr', 'x16', '=dx_fx_gate_va'], ['ldr', 'w17', '[x16]']]
PRED38_BODY = GATE_LOAD + [['cbz', 'w17', '@5'], ['mov', 'w0', 'wzr'], ['ret'], ['b', 'dx_fx_pred38_stock']]
LABEL = re.compile(r'^([A-Za-z_.$][\w.$]*|\d+):\s*(.*)$')
LOCAL_REF = re.compile(r'^(\d+)([fb])$')


def _read_asm() -> str:
    if not ASM.is_file():
        raise AssertionError(f'missing trampoline source: {ASM}')
    return ASM.read_text(encoding='utf-8')


def _strip_comments(text: str) -> str:
    text = re.sub(r'/\*.*?\*/', '', text, flags=re.S)
    text = re.sub(r'(?m)//.*$', '', text)
    return re.sub(r'(?m)^\s*#.*$', '', text)


def _parse_sites(text: str) -> list[tuple[int, str, str, int, int]]:
    return [(int(m[1], 16), m[2], m[3], int(m[4], 16), int(m[5], 16)) for m in SITE_LINE.finditer(text)]


def _word(exp: str) -> int:
    """Return the instruction word from its eight hex digits, in image byte order (little-endian)."""
    return int.from_bytes(bytes.fromhex(exp), 'little')


def _statements(text: str) -> list[str]:
    return [re.sub(r'\s+', ' ', line).strip() for line in text.splitlines() if line.strip()]


def _global_symbols(text: str) -> list[str]:
    declared: list[str] = []
    for stmt in _statements(text):
        if stmt.startswith(('.global', '.globl')):
            declared += [name.strip() for name in stmt.split(None, 1)[1].split(',')]
    return declared


def _labeled_lines(text: str) -> list[tuple[str | None, str]]:
    """Return (label, instruction text) for every non-directive line of the stripped text."""
    out: list[tuple[str | None, str]] = []
    for stmt in _statements(text):
        if stmt.startswith('.'):
            continue
        m = LABEL.match(stmt)
        if m:
            out.append((m.group(1), m.group(2)))
        elif stmt:
            out.append((None, stmt))
    return out


def _instructions(text: str) -> list[tuple[str, str]]:
    """Return (enclosing entry label, instruction text) for every instruction in the stripped text."""
    globals_ = set(_global_symbols(text))
    out: list[tuple[str, str]] = []
    owner = ''
    for label, body in _labeled_lines(text):
        if label and label in globals_:
            owner = label
        if body:
            out.append((owner, body))
    return out


def _expected_entries() -> set[str]:
    return {sym for _, _, sym, _, _ in DX_FX_HOOKS} | {PRED38_ENTRY}


def _parse_entries(text: str) -> dict[str, list[list[str]]]:
    """Return the token list of each instruction for every .global entry.

    A reference to a local label (1f, 2b or a name) becomes '@n'. n is the index of the instruction
    that follows the label definition. A local label is any label that is not declared .global.
    """
    globals_ = set(_global_symbols(text))
    entries: dict[str, list[list[str]]] = {}
    defs: dict[str, dict[str, list[int]]] = {}
    pending: list[str] = []
    owner = ''
    for label, body in _labeled_lines(text):
        if label is not None:
            if label in globals_:
                owner = label
                pending = []
            else:
                pending.append(label)
        if body:
            insns = entries.setdefault(owner, [])
            for name in pending:
                defs.setdefault(owner, {}).setdefault(name, []).append(len(insns))
            pending = []
            insns.append(body.replace(',', ' ').split())
    for owner, insns in entries.items():
        labels = defs.get(owner, {})
        for index, tokens in enumerate(insns):
            for k, tok in enumerate(tokens[1:], 1):
                m = LOCAL_REF.match(tok)
                target: int | None
                if m:
                    positions = labels.get(m.group(1), [])
                    if m.group(2) == 'f':
                        target = next((p for p in positions if p > index), None)
                    else:
                        target = next((p for p in reversed(positions) if p < index), None)
                elif tok in labels and len(labels[tok]) == 1:
                    target = labels[tok][0]
                else:
                    continue
                if target is None:
                    raise AssertionError(f'{owner or "<top level>"}: unresolved local label {tok!r}')
                tokens[k] = f'@{target}'
    return entries


def _expected_body(word: int, stem: str) -> list[list[str]]:
    """Derive the instruction sequence of a code-site trampoline from its stock instruction word.

    The first three instructions read the gate word and go to the off path at index 4 when the gate
    word is 0. The off path replays the stock instruction. cbz and cbnz reach only +/-1 MB, so the
    replayed branch goes to a local label at index 6 and a b follows to the stock target.
    """
    opcode = word >> 24
    if opcode in (0x34, 0x35):  # cbz / cbnz wt, label
        mnemonic = 'cbnz' if opcode == 0x35 else 'cbz'
        reg = f'w{word & 31}'
        on = 'next' if stem.startswith(ON_NEXT_PREFIX) else 'target'
        return GATE_LOAD + [
            ['cbz', 'w17', '@4'],
            ['b', f'{stem}_{on}'],
            [mnemonic, reg, '@6'],
            ['b', f'{stem}_next'],
            ['b', f'{stem}_target'],
        ]
    if word & 0xFFE0FC00 == 0x0A000000:  # and wd, wn, wm with imm6 = 0 and LSL
        rd, rn, rm = (f'w{(word >> shift) & 31}' for shift in (0, 5, 16))
        return GATE_LOAD + [
            ['cbz', 'w17', '@5'],
            ['mov', rd, 'wzr'],
            ['b', f'{stem}_next'],
            ['and', rd, rn, rm],
            ['b', f'{stem}_next'],
        ]
    raise AssertionError(f'unexpected stock instruction word {word:#010x}')


def _read_stock_image() -> tuple[bytes | None, str]:
    """Return the stock image, and the reason when it is not available (variable unset, file unreadable)."""
    stock = os.environ.get('Z8_STOCK_MAIN')
    if not stock:
        return None, 'Z8_STOCK_MAIN is not set'
    try:
        return Path(stock).read_bytes(), ''
    except OSError as e:
        return None, f'cannot read Z8_STOCK_MAIN {stock}: {e}'


def _find_clang() -> str | None:
    """Return the compiler that assembles the trampolines, or None when there is none."""
    return os.environ.get('Z8_TEST_CLANG') or shutil.which('clang-21') or shutil.which('clang')


def _elf_section(obj: bytes, name: str) -> bytes:
    """Return the bytes of one section of a little-endian ELF64 file."""
    shoff = struct.unpack_from('<Q', obj, 0x28)[0]
    shentsize, shnum, shstrndx = struct.unpack_from('<HHH', obj, 0x3A)
    headers = [struct.unpack_from('<IIQQQQIIQQ', obj, shoff + i * shentsize) for i in range(shnum)]
    strtab = headers[shstrndx]
    names = obj[strtab[4]:strtab[4] + strtab[5]]
    for h in headers:
        if names[h[0]:].split(b'\0', 1)[0] == name.encode():
            return obj[h[4]:h[4] + h[5]]
    raise AssertionError(f'{name} is not a section of the object')


def _assemble_sim(src: Path, clang: str):
    """Assemble and link one simulation trampoline source as builder.py does with ext_asm_srcs.

    clang makes the object; ld.lld from the same directory links it at SIM_LINK_BASE and resolves the
    two defsyms. Return ((mnemonic, operands, registers written) per instruction, the 8-byte literal).
    """
    lld = Path(clang).parent / 'ld.lld'
    if not lld.is_file():
        raise unittest.SkipTest(f'{lld} is not next to the compiler')
    defs = [f'--defsym={name}={value:#x}' for name, value in SIM_DEFSYMS.items()]
    with tempfile.TemporaryDirectory() as tmp:
        obj = Path(tmp) / 'dx_fx_sim_hooks.o'
        elf = Path(tmp) / 'dx_fx_sim_hooks.elf'
        run = subprocess.run([clang, '--target=aarch64-none-elf', '-mcpu=cortex-a53', '-c', str(src), '-o', str(obj)],
                             capture_output=True, text=True)
        if run.returncode == 127:  # the shell found the compiler, the loader cannot start it
            raise unittest.SkipTest(f'{clang} does not start: {run.stderr.strip()}')
        if run.returncode != 0:
            raise AssertionError(f'{clang} failed on {src}:\n{run.stderr}')
        link = subprocess.run([str(lld), f'-Ttext={SIM_LINK_BASE:#x}', *defs, str(obj), '-o', str(elf)],
                              capture_output=True, text=True)
        if link.returncode == 127:  # the linker is there, the loader cannot start it
            raise unittest.SkipTest(f'{lld} does not start: {link.stderr.strip()}')
        if link.returncode != 0:
            raise AssertionError(f'{lld} failed on {obj}:\n{link.stderr}')
        section = _elf_section(elf.read_bytes(), '.text')
    offset = section.find(struct.pack('<Q', SIM_VA))
    if offset <= 0 or offset % 8:
        raise AssertionError(f'the {SIM_VA:#x} literal is not 8-byte aligned after the code: {section.hex()}')
    try:
        from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM
    except ImportError as exc:
        raise unittest.SkipTest(f'capstone is not installed: {exc}')
    md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
    md.detail = True
    insns = []
    for insn in md.disasm(section[:offset], SIM_LINK_BASE):
        written = {md.reg_name(reg) for reg in insn.regs_access()[1]}
        insns.append((insn.mnemonic, insn.op_str, frozenset(written)))
    if len(insns) * 4 != offset:
        raise AssertionError(f'{offset - len(insns) * 4} code bytes do not decode as instructions')
    return insns, section[offset:]


def _sim_violations(insns: list[tuple[str, str, frozenset[str]]]) -> list[str]:
    """Return one reason per assembled instruction of the simulation trampoline that breaks a rule."""
    found = []
    for mnemonic, operands, written in insns:
        text = f'{mnemonic} {operands}'
        wide = {'x' + reg[1:] if reg[0] == 'w' else reg for reg in written}
        if mnemonic not in SIM_MNEMONICS:
            found.append(f'{text} is not on the whitelist')
        elif 'nzcv' in wide and mnemonic != 'cmp':
            found.append(f'{text} sets the flags')
        elif wide - SIM_WRITES - {'nzcv'}:
            found.append(f'{text} writes {sorted(wide - SIM_WRITES - {"nzcv"})}')
        elif mnemonic == 'str' and operands != 'w17, [x1]':
            found.append(f'{text} is not the store through x1')
        elif re.search(r'(?<![\w])w?sp(?![\w])', operands):
            found.append(f'{text} uses the stack pointer')
    if [m for m, _, _ in insns].count('ret') != 1:
        found.append('exactly one ret is allowed')
    return found


class DxFxHooksTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.raw = _read_asm()
        cls.text = _strip_comments(cls.raw)
        cls.stock, cls.stock_skip = _read_stock_image()

    def test_site_table_matches_asm(self):
        rows = _parse_sites(self.raw)
        self.assertEqual(len(rows), len(EXPECTED_HOOKS), 'one DXFX_SITE line per code site')
        self.assertEqual(set(rows), set(DX_FX_HOOKS))
        self.assertEqual(DX_FX_HOOKS, EXPECTED_HOOKS)
        for site, exp, sym, target, nxt in DX_FX_HOOKS:
            with self.subTest(site=hex(site)):
                self.assertRegex(exp, r'^[0-9a-f]{8}$')
                self.assertEqual(site % 4, 0)
                self.assertEqual(nxt, site + 4)
                self.assertNotIn(site, (target, nxt), 'a stock target equal to the site would loop through the trampoline')

    def test_pred38_constants(self):
        self.assertEqual(DX_FX_PRED38_SLOT, 0x42DEC560)
        self.assertEqual(DX_FX_PRED38_STOCK, 0x403A3AC4)
        self.assertEqual(DX_FX_GATE_VA, 0xA116D3488)

    def test_only_one_section(self):
        stmts = _statements(self.text)
        sections = [s for s in stmts if s.startswith(('.section', '.pushsection'))]
        self.assertEqual(sections, [SECTION_DIRECTIVE])
        self.assertEqual(stmts[-1], '.ltorg', 'the literal pool goes at the end of the section')

    def test_entry_symbols_unique_and_global(self):
        declared = _global_symbols(self.text)
        expected = _expected_entries()
        self.assertEqual(len(declared), len(set(declared)), 'duplicate .global declaration')
        self.assertEqual(set(declared), expected)
        self.assertEqual(len(declared), len(EXPECTED_HOOKS) + 1)
        labels = {label for label, _ in _labeled_lines(self.text) if label}
        self.assertTrue(expected <= labels, f'entry symbols without a label: {sorted(expected - labels)}')

    def test_text_rules(self):
        self.assertIsNone(re.search(r'(?<![\w])w?sp(?![\w])', self.text), 'stack pointer used')
        insns = _instructions(self.text)
        self.assertEqual({owner for owner, _ in insns}, _expected_entries(), 'every entry has a body, no code outside the entries')
        mnemonics = [body.split()[0] for _, body in insns]
        for bad in ('bl', 'blr', 'cmp', 'cmn', 'adds', 'subs', 'ands', 'tst'):
            self.assertNotIn(bad, mnemonics)
        self.assertEqual(set(mnemonics) - ALLOWED_MNEMONICS, set())
        self.assertEqual({owner for owner, body in insns if body.split()[0] == 'and'}, {FRAME_FX_ENTRY}, 'and outside the frame-size trampoline')
        self.assertEqual({owner for owner, body in insns if body.split()[0] == 'ret'}, {PRED38_ENTRY}, 'ret outside the predicate trampoline')
        for owner, body in insns:
            with self.subTest(insn=body):
                parts = body.replace(',', ' ').split()
                mnemonic, operands = parts[0], parts[1:]
                if mnemonic == 'ldr':
                    self.assertTrue(operands == ['x16', '=dx_fx_gate_va'] or operands == ['w17', '[x16]'], body)
                elif mnemonic in ('mov', 'and'):
                    dest = operands[0]
                    allowed = set(GATE_ONLY_WRITES)
                    if owner == FRAME_FX_ENTRY:
                        allowed.add('w8')
                    if owner == PRED38_ENTRY:
                        allowed.add('w0')
                    self.assertIn(dest, allowed, 'write outside x16, x17')

    def test_stub_control_flow(self):
        entries = _parse_entries(self.text)
        self.assertEqual(set(entries), _expected_entries(), 'one code body per entry, no code outside the entries')
        for site, exp, sym, _target, _next in _parse_sites(self.raw):
            with self.subTest(site=hex(site)):
                self.assertEqual(entries[sym], _expected_body(_word(exp), sym.removesuffix('_entry')))
        self.assertEqual(entries[PRED38_ENTRY], PRED38_BODY)

    def test_gate_va_unused_by_stock(self):
        if self.stock is None:
            self.skipTest(self.stock_skip)
        self.assertEqual(self.stock.find(struct.pack('<Q', DX_FX_GATE_VA)), -1, 'stock image holds the 8-byte gate address')
        self.assertEqual(self.stock.find(struct.pack('<I', DX_FX_GATE_VA & 0xFFFFFFFF)), -1, 'stock image holds the 4-byte gate address')

    def test_stock_sites_when_available(self):
        if self.stock is None:
            self.skipTest(self.stock_skip)
        for site, exp, _sym, target, nxt in DX_FX_HOOKS:
            with self.subTest(site=hex(site)):
                word = struct.unpack_from('<I', self.stock, site - BASE)[0]
                self.assertEqual(struct.pack('<I', word).hex(), exp)
                self.assertEqual(nxt, site + 4)
                if word >> 24 in (0x34, 0x35):  # cbz / cbnz
                    imm = (word >> 5) & 0x7FFFF
                    if imm & 0x40000:
                        imm -= 0x80000
                    self.assertEqual(site + imm * 4, target)
        self.assertEqual(struct.unpack_from('<Q', self.stock, DX_FX_PRED38_SLOT - BASE)[0], DX_FX_PRED38_STOCK)

    def test_dx_fx_in_all_profiles(self):
        for profile in load_registry()['profiles']:
            with self.subTest(profile=profile):
                self.assertIn('dx-fx', build_plan(profile=profile)['enabled_modules'])

    def test_required_paths_include_asm(self):
        self.assertIn(REPO_ROOT / 'modules/dx-fx/src/dx_fx_hooks.S', required_paths_for_plan(build_plan(profile='full')))

    def test_gate_va_matches_header(self):
        header = HEADER.read_text(encoding='utf-8')
        m = re.search(r'#define\s+Z8_NF_DXFX_GATE_VA\s+UINT64_C\(0x([0-9A-Fa-f]+)\)', header)
        self.assertIsNotNone(m, 'Z8_NF_DXFX_GATE_VA is not defined in z8_nf_shared.h')
        self.assertEqual(int(m[1], 16), DX_FX_GATE_VA)

    def test_verify_rejects_tampering(self):
        # Synthetic image pair from BASE to the end of the predicate slot, with the stock content at every
        # checked site.
        s1 = bytearray(DX_FX_PRED38_SLOT + 8 - BASE)
        for site, exp, _sym, _target, _nxt in DX_FX_HOOKS:
            s1[site - BASE:site - BASE + 4] = bytes.fromhex(exp)
        slot = DX_FX_PRED38_SLOT - BASE
        s1[slot:slot + 8] = struct.pack('<Q', DX_FX_PRED38_STOCK)
        s1[PROP_GET_ENTRY - BASE:PROP_GET_ENTRY - BASE + 4] = PROP_GET_STOCK
        _verify_dx_fx_layout(s1, s1)
        final = bytearray(s1)
        final[0x100] ^= 0xFF  # a byte outside the checked sites is free to change
        _verify_dx_fx_layout(s1, final)
        for site, _exp, sym, _target, _nxt in DX_FX_HOOKS:
            for i in range(4):
                with self.subTest(site=hex(site), byte=i):
                    final[site - BASE + i] ^= 1
                    with self.assertRaisesRegex(ValueError, sym):
                        _verify_dx_fx_layout(s1, final)
                    final[site - BASE + i] ^= 1
        for i in range(8):
            with self.subTest(slot=hex(DX_FX_PRED38_SLOT), byte=i):
                final[slot + i] ^= 1
                with self.assertRaisesRegex(ValueError, 'dx_fx_pred38'):
                    _verify_dx_fx_layout(s1, final)
                final[slot + i] ^= 1
        for i in range(4):
            with self.subTest(site=hex(PROP_GET_ENTRY), byte=i):
                final[PROP_GET_ENTRY - BASE + i] ^= 1
                with self.assertRaisesRegex(ValueError, 'property lookup entry 0x4101553c'):
                    _verify_dx_fx_layout(s1, final)
                final[PROP_GET_ENTRY - BASE + i] ^= 1
        _verify_dx_fx_layout(s1, bytes(final))


class DxFxSimTests(unittest.TestCase):
    """The DX-lens simulation module (dx-fx-sim) exists only in verification builds."""

    @classmethod
    def setUpClass(cls):
        cls.raw = SIM_ASM.read_text(encoding='utf-8') if SIM_ASM.is_file() else ''
        cls.text = _strip_comments(cls.raw) if cls.raw else ''
        cls.stock, cls.stock_skip = _read_stock_image()

    def test_sim_off_by_default(self):
        registry = load_registry()
        module = registry['modules'][SIM_MODULE]
        self.assertTrue(module['optional'])
        self.assertFalse(module['default_enabled'])
        self.assertEqual(module['depends'], ['core', 'dx-fx'])
        self.assertEqual(module['banks'], [])
        self.assertEqual(module['stub_source'], 'modules/dx-fx/stub/dx_fx_sim_stub.c')
        for profile in registry['profiles']:
            self.assertNotIn(SIM_MODULE, registry['profiles'][profile]['modules'])
            with self.subTest(profile=profile):
                plan = build_plan(profile=profile)
                self.assertIs(plan['dx_fx_sim_enabled'], False)
                self.assertIn(SIM_MODULE, plan['disabled_modules'])
                self.assertNotIn(SIM_MODULE, plan['enabled_modules'])
                self.assertEqual(check_paths_for_plan(plan), [])
        self.assertIn(SIM_STUB, required_paths_for_plan(build_plan(profile='full')))

    def test_sim_opt_in(self):
        plan = build_plan(profile='full', enable=[SIM_MODULE])
        self.assertIs(plan['dx_fx_sim_enabled'], True)
        self.assertIn(SIM_MODULE, plan['enabled_modules'])
        self.assertNotIn(SIM_MODULE, plan['disabled_modules'])
        self.assertEqual(check_paths_for_plan(plan), [])
        self.assertIn(SIM_ASM, required_paths_for_plan(plan))
        self.assertNotIn(SIM_STUB, required_paths_for_plan(plan))
        # The same banks as the release plan: the simulation lives in the dx-fx area of reserve_font_a.
        self.assertEqual(plan['banks'], build_plan(profile='full')['banks'])

    def test_sim_constants(self):
        self.assertEqual((SIM_VA, SIM_NEXT), (0xA116D348C, 0x41015540))
        self.assertEqual((DX_FX_PROP_GET_ENTRY, DX_FX_PROP_GET_STOCK), (PROP_GET_ENTRY, PROP_GET_STOCK.hex()))
        self.assertEqual(DX_FX_SIM_HOOK, (PROP_GET_ENTRY, PROP_GET_STOCK.hex(), SIM_ENTRY, False))
        self.assertNotIn(SIM_VA, (DX_FX_GATE_VA, 0xA116D3480, 0xA116D3484, 0xA116D3490))
        header = HEADER.read_text(encoding='utf-8')
        m = re.search(r'#define\s+Z8_NF_DXFX_SIM_VA\s+UINT64_C\(0x([0-9A-Fa-f]+)\)', header)
        self.assertIsNotNone(m, 'Z8_NF_DXFX_SIM_VA is not defined in z8_nf_shared.h')
        self.assertEqual(int(m[1], 16), SIM_VA)

    def test_sim_va_unused_by_stock(self):
        if self.stock is None:
            self.skipTest(self.stock_skip)
        self.assertEqual(self.stock.find(struct.pack('<Q', SIM_VA)), -1, 'stock image holds the 8-byte simulation address')
        self.assertEqual(self.stock.find(struct.pack('<I', SIM_VA & 0xFFFFFFFF)), -1, 'stock image holds the 4-byte simulation address')
        self.assertEqual(self.stock[PROP_GET_ENTRY - BASE:PROP_GET_ENTRY - BASE + 4], PROP_GET_STOCK, 'stock entry instruction')
        self.assertEqual(self.stock[SIM_NEXT - BASE:SIM_NEXT - BASE + 4], bytes.fromhex('3f0000b9'), 'stock str wzr, [x1]')

    def test_sim_source_rules(self):
        self.assertTrue(self.raw, f'missing simulation trampoline source: {SIM_ASM}')
        stmts = _statements(self.text)
        sections = [s for s in stmts if s.startswith(('.section', '.pushsection'))]
        self.assertEqual(sections, [SIM_SECTION_DIRECTIVE])
        self.assertEqual(stmts[-1], '.ltorg', 'the literal pool goes at the end of the section')
        self.assertIsNone(re.search(r'(?<![\w])w?sp(?![\w])', self.text), 'stack pointer used')
        declared = _global_symbols(self.text)
        self.assertEqual(declared, [SIM_ENTRY])
        self.assertEqual({owner for owner, _ in _instructions(self.text)}, {SIM_ENTRY}, 'no code outside the entry')
        entries = _parse_entries(self.text)
        self.assertEqual(entries, {SIM_ENTRY: SIM_BODY})
        self.assertEqual(SIM_BODY[SIM_OFF_INDEX], ['mov', 'w8', 'w0'], 'the off path must start at the replay')

    def test_sim_trampoline_whitelist(self):
        clang = _find_clang()
        if not clang:
            self.skipTest('no clang on PATH; set Z8_TEST_CLANG')
        insns, literal = _assemble_sim(SIM_ASM, clang)
        self.assertEqual(_sim_violations(insns), [])
        self.assertEqual(literal, struct.pack('<Q', SIM_VA))
        self.assertEqual([m for m, _, _ in insns], ['mov' if t == 'movz' else t for t in (b[0] for b in SIM_BODY)])
        off_path = f'#0x{SIM_LINK_BASE + 4 * SIM_OFF_INDEX:x}'
        self.assertEqual([i[1].rsplit(', ', 1)[-1] for i in insns
                          if i[0] == 'b.ne' or (i[0] == 'cbz' and i[1].startswith('w17,'))], [off_path] * 2,
                         'both miss branches must go to the off path')
        self.assertEqual(insns[-1][1], f'#0x{SIM_NEXT:x}', 'the off path must reach the stock body')

    def test_verify_sim_mode(self):
        # Two synthetic Stage 1 images from BASE to the end of the predicate slot: a release image with
        # the stock entry, and a simulation image with a b to a trampoline in reserve_font_a.
        def image(entry: bytes) -> bytearray:
            img = bytearray(DX_FX_PRED38_SLOT + 8 - BASE)
            for site, exp, _sym, _target, _nxt in DX_FX_HOOKS:
                img[site - BASE:site - BASE + 4] = bytes.fromhex(exp)
            slot = DX_FX_PRED38_SLOT - BASE
            img[slot:slot + 8] = struct.pack('<Q', DX_FX_PRED38_STOCK)
            img[PROP_GET_ENTRY - BASE:PROP_GET_ENTRY - BASE + 4] = entry
            return img

        release = image(PROP_GET_STOCK)
        entry = RESERVE_FONT_A[0] + 0x700
        sim = image(enc_branch(PROP_GET_ENTRY, entry, link=False))
        _verify_dx_fx_layout(release, release)
        _verify_dx_fx_layout(sim, sim, sim_enabled=True)
        with self.assertRaisesRegex(ValueError, 'stock property lookup entry'):  # a sim image is not a release image
            _verify_dx_fx_layout(sim, sim)
        with self.assertRaisesRegex(ValueError, 'dx_fx_sim_get_entry'):  # and the other way round
            _verify_dx_fx_layout(release, release, sim_enabled=True)
        for wrong, why in ((enc_branch(PROP_GET_ENTRY, entry, link=True), 'bl'),
                           (enc_branch(PROP_GET_ENTRY, RESERVE_FONT_A[1], link=False), 'b outside reserve_font_a'),
                           (enc_branch(PROP_GET_ENTRY, RESERVE_FONT_A[0] - 4, link=False), 'b below reserve_font_a')):
            with self.subTest(why):
                bad = image(wrong)
                with self.assertRaisesRegex(ValueError, 'dx_fx_sim_get_entry'):
                    _verify_dx_fx_layout(bad, bad, sim_enabled=True)
        for i in range(4):
            with self.subTest(site=hex(PROP_GET_ENTRY), byte=i):
                final = bytearray(sim)
                final[PROP_GET_ENTRY - BASE + i] ^= 1
                with self.assertRaisesRegex(ValueError, 'dx_fx_sim_get_entry'):
                    _verify_dx_fx_layout(sim, final, sim_enabled=True)
        final = bytearray(sim)
        final[0x100] ^= 0xFF  # a byte outside the checked sites is free to change
        _verify_dx_fx_layout(sim, final, sim_enabled=True)


if __name__ == '__main__':
    unittest.main()
