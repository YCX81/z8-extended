# SPDX-License-Identifier: GPL-3.0-only
"""Assemble the entries of a module and run them, for the tests.

run() knows only the few instructions that such an entry may use. Any other one is an error.
"""
from __future__ import annotations

import os
import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path
from typing import NamedTuple

CODE = 0x41360000
WIDE = (1 << 64) - 1


def find_tool(name: str) -> str | None:
    clang = os.environ.get('Z8_TEST_CLANG')
    if clang and name == 'clang':
        return clang
    for d in filter(None, (os.environ.get('Z8_LLVM_BIN'), clang and Path(clang).parent, '/opt/homebrew/opt/llvm@21/bin', '/usr/lib/llvm-21/bin')):
        if Path(d, name).is_file():
            return str(Path(d, name))
    return shutil.which(name)


class Code(NamedTuple):
    data: bytes
    symbols: dict[str, int]
    base: int = CODE


class Exit(NamedTuple):
    pc: int                      # the first address outside the code
    x: dict[int, int]            # registers that were written, also with their old value
    sp: int                      # change of the stack pointer
    stores: dict[int, int]
    loads: set[int]
    flags: bool                  # NZCV was written


def assemble(source: Path, **symbols: int) -> Code:
    """Link one .S file at CODE. `symbols` are the names that other files define."""
    clang, lld, nm = map(find_tool, ('clang', 'ld.lld', 'llvm-nm'))
    if not (clang and lld and nm):
        raise unittest.SkipTest('needs clang, ld.lld and llvm-nm')
    with tempfile.TemporaryDirectory() as tmp:
        o, elf = Path(tmp, 'a.o'), Path(tmp, 'a.elf')
        subprocess.run([clang, '--target=aarch64-none-elf', '-mcpu=cortex-a53', '-c', str(source), '-o', str(o)], check=True)
        subprocess.run([lld, '--no-relax', f'-Ttext={CODE:#x}', '--entry=0', *(f'--defsym={n}={v:#x}' for n, v in symbols.items()), str(o), '-o', str(elf)], check=True)
        rows = [line.split() for line in subprocess.check_output([nm, '--defined-only', '-g', str(elf)], text=True).splitlines()]
        data = elf.read_bytes()
    phoff, = struct.unpack_from('<Q', data, 32)
    for i in range(struct.unpack_from('<H', data, 56)[0]):
        kind, _, at, va, _, size = struct.unpack_from('<IIQQQQ', data, phoff + i * 56)
        if kind == 1 and va <= CODE < va + size:
            return Code(data[at + CODE - va:at + size], {n: int(a, 16) for a, _, n in rows if n not in symbols})
    raise AssertionError('the link has no code')


def elf_symbols(elf: Path) -> dict[str, int]:
    nm = find_tool('llvm-nm')
    if not nm:
        raise SystemExit('needs llvm-nm, on PATH or in Z8_LLVM_BIN')
    rows = (line.split() for line in subprocess.check_output([nm, '--defined-only', str(elf)], text=True).splitlines())
    return {r[2]: int(r[0], 16) for r in rows if len(r) == 3}


def signed(value: int, bits: int) -> int:
    return value - (1 << bits) if value >> (bits - 1) & 1 else value


def branch_target(at: int, word: int) -> int:
    """Where a B, BL, CBZ or CBNZ at `at` leads when it is taken."""
    if word >> 26 & 0x1F == 5:
        return at + 4 * signed(word & 0x3FFFFFF, 26)
    assert word & 0x7E000000 == 0x34000000, f'{word:#x} is not such a branch'
    return at + 4 * signed(word >> 5 & 0x7FFFF, 19)


def run(code: Code, entry: str, x: dict[int, int], memory: dict[int, int] | None = None) -> Exit:
    """Follow an entry until it leaves the code. `memory` holds 32-bit words."""
    reg = [0x5A5A0000_00000000 | i for i in range(31)]
    for i, value in x.items():
        reg[i] = value
    written: set[int] = set()
    loads: set[int] = set()
    stores: dict[int, int] = {}
    pc, sp, zero, flags = code.symbols[entry], 0, False, False

    def get(n: int, wide: int = 1) -> int:
        return 0 if n == 31 else reg[n] & (WIDE if wide else 0xFFFFFFFF)

    def put(n: int, value: int, wide: int) -> None:
        if n != 31:
            reg[n] = value & (WIDE if wide else 0xFFFFFFFF)
            written.add(n)

    for _ in range(100):
        if not code.base <= pc < code.base + len(code.data):
            return Exit(pc, {n: reg[n] for n in written}, sp, stores, loads, flags)
        w, = struct.unpack_from('<I', code.data, pc - code.base)
        wide, rd, rn, rm = w >> 31, w & 31, w >> 5 & 31, w >> 16 & 31
        imm12 = w >> 10 & 0xFFF
        after = pc + 4
        if w & 0x7F800000 in (0x52800000, 0x72800000):                      # movz, movk
            shift = (w >> 21 & 3) * 16
            keep = get(rd) & ~(0xFFFF << shift) if w & 0x20000000 else 0
            put(rd, keep | (w >> 5 & 0xFFFF) << shift, wide)
        elif w & 0x7FE0FC00 == 0x2A000000:                                  # orr, also mov
            put(rd, get(rn) | get(rm), wide)
        elif w & 0x7FE0FC00 == 0x0A000000:                                  # and
            put(rd, get(rn) & get(rm), wide)
        elif w & 0x7FE0FC00 == 0x4B000000:                                  # sub
            put(rd, get(rn) - get(rm), wide)
        elif w & 0x7FC0001F == 0x7100001F:                                  # cmp with a number
            zero, flags = get(rn, wide) == imm12, True
        elif w & 0xFFC003FF == 0xD10003FF:                                  # sub sp, sp, number
            sp -= imm12
        elif w & 0xFFC00000 == 0x91000000 and rd != 31 != rn:               # add with a number
            put(rd, get(rn) + imm12, 1)
        elif w & 0x9F000000 == 0x90000000:                                  # adrp
            put(rd, (pc & ~0xFFF) + (signed((w >> 5 & 0x7FFFF) << 2 | w >> 29 & 3, 21) << 12), 1)
        elif w & 0xFF000000 == 0x58000000:                                  # ldr x, literal
            put(rd, struct.unpack_from('<Q', code.data, pc - code.base + 4 * signed(w >> 5 & 0x7FFFF, 19))[0], 1)
        elif w & 0xFFC00000 == 0xB9400000 and rn != 31:                     # ldr w
            at = get(rn) + imm12 * 4
            loads.add(at)
            put(rd, (memory or {})[at], 0)
        elif w & 0xFFC00000 == 0xB9000000 and rn != 31:                     # str w
            stores[get(rn) + imm12 * 4] = get(rd, 0)
        elif w & 0x7E000000 == 0x34000000:                                  # cbz, cbnz
            if (get(rd, wide) == 0) != bool(w >> 24 & 1):
                after = branch_target(pc, w)
        elif w & 0x7E000000 == 0x36000000:                                  # tbz, tbnz
            if (get(rd) >> (wide << 5 | w >> 19 & 31) & 1) == (w >> 24 & 1):
                after = pc + 4 * signed(w >> 5 & 0x3FFF, 14)
        elif w & 0xFF00001E == 0x54000000:                                  # b.eq, b.ne
            if zero != bool(w & 1):
                after = pc + 4 * signed(w >> 5 & 0x7FFFF, 19)
        elif w & 0xFC000000 == 0x14000000:                                  # b
            after = branch_target(pc, w)
        elif w & 0xFFFFFC1F in (0xD61F0000, 0xD65F0000):                    # br, ret
            after = get(rn)
        else:
            raise AssertionError(f'{entry}: {w:08x} at {pc:#x} is not allowed in an entry')
        pc = after
    raise AssertionError(f'{entry} does not end')
