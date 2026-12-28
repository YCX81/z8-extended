#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Standalone AArch64 EL1 cross-compiler, NAND-relocatable ELF builder, and
strict ISA / FP-NEON / Cortex-A53 erratum-843419 auditor for modules/gyroflow.

Designed so that the module does NOT require a fixed ROM bank address yet:
  - Default mode builds a relocatable ELF object (`gyroflow_el1_nand.o`) with
    all 7 C3.11 hook descriptors in `g_z8_gf_nand_hooks`, ready for a NAND or
    high-RAM dynamic loader.
  - Optional `--load-va 0x...` links the module at any chosen virtual address
    and emits a flat binary + section size report.
  - Optional `--stock-main <main.bin>` verifies every single expected stock
    C3.11 opcode in `g_z8_gf_nand_hooks` against official Z_8_0311.bin!
"""
from __future__ import annotations

import argparse
import json
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

MOD_ROOT = Path(__file__).resolve().parents[1]
INC_DIR = MOD_ROOT / 'include'
EL1_DIR = MOD_ROOT / 'el1'

C_SOURCES = (
    'z8_gyro_ols.c',
    'z8_gyro_ibis.c',
    'z8_gyro_stream.c',
    'z8_gyro_embed.c',
    'z8_gyro_platform_el1.c',
    'z8_gyro_nand_manifest.c',
)
ASM_SOURCES = (
    'z8_gyro_trampolines.S',
)

# Official C3.11 hook table (mirrors z8_gyroflow_abi.h)
STOCK_HOOKS = (
    ('imu_tick',        0x40C8AC64, 0x79C05351),
    ('irq_readout',     0x40C00A54, 0xAA0003F3),
    ('vrctx_meta',      0x40F795A0, 0xF9063E68),
    ('mov_open',        0x40CF2968, 0xF9000268),
    ('rec_start',       0x40CE42D8, 0xB900027F),
    ('rec_stop',        0x40CEEFE0, 0x2A1F03E0),
    ('bvr_hall_phase2', 0x40EBD24C, 0xD65F03C0),
)

# Strict EL1 forbidden instructions (zero FP/NEON/SVE/PAC/LSE-atomic hazards)
FORBIDDEN_MNEMONIC_RE = re.compile(
    r'^\s*[0-9a-f]+:\s+[0-9a-f]{8}\s+'
    r'(f[a-z0-9]+|scvtf|ucvtf|fcvt[a-z]*|movi|fmov|ld1|st1|dup|ins|umov|smov|'
    r'cmeq|cmgt|tbl|tbx|zip1|zip2|uzp1|uzp2|trn1|trn2|ext|cnt|rev64|abs|neg|'
    r'paciasp|autiasp|ldadd|swp|cas[abhl]?)\b',
    re.IGNORECASE,
)
FP_REG_RE = re.compile(r'\b[vqdsbh](?:[0-9]|[12][0-9]|3[01])(?:\.\d+[bhsd])?\b')


def find_tool(candidates: tuple[str, ...]) -> str:
    for c in candidates:
        found = shutil.which(c)
        if found:
            return found
    raise FileNotFoundError(f'None of {candidates} found in PATH')


def find_objdump() -> list[str]:
    for c in ('llvm-objdump', '/opt/homebrew/opt/llvm/bin/llvm-objdump'):
        if shutil.which(c):
            return [shutil.which(c)]
    if shutil.which('xcrun'):
        return ['xcrun', 'llvm-objdump']
    raise FileNotFoundError('llvm-objdump not found')


def audit_object_isa(obj_path: Path, objdump_cmd: list[str]) -> dict:
    dis = subprocess.check_output(objdump_cmd + ['-d', str(obj_path)], text=True)
    violations: list[str] = []
    insn_count = 0
    for line in dis.splitlines():
        m = re.match(r'^\s*([0-9a-f]+):\s+([0-9a-f]{8})\s+(\S+)(.*)$', line)
        if not m:
            continue
        insn_count += 1
        mnem = m.group(3).lower()
        ops = m.group(4)
        # Check FP/NEON register operands (excluding normal x/w/sp/xzr/wzr)
        if FP_REG_RE.search(ops):
            violations.append(f'{obj_path.name}: FP/NEON register in "{line.strip()}"')
        elif mnem.startswith(('fadd', 'fsub', 'fmul', 'fdiv', 'fmov', 'fcvt', 'scvtf', 'ucvtf', 'movi')):
            violations.append(f'{obj_path.name}: FP/NEON mnemonic in "{line.strip()}"')
        elif mnem.startswith(('paci', 'auti', 'ldadd', 'stadd', 'swp', 'cas')):
            violations.append(f'{obj_path.name}: Forbidden ARMv8.1+/PAC mnemonic in "{line.strip()}"')
    return {'instructions': insn_count, 'violations': violations}


def get_section_sizes(elf_path: Path, objdump_cmd: list[str]) -> dict[str, int]:
    out = subprocess.check_output(objdump_cmd + ['-h', str(elf_path)], text=True)
    sizes: dict[str, int] = {}
    for line in out.splitlines():
        m = re.match(r'^\s*\d+\s+(\.\S+)\s+([0-9a-fA-F]+)\s+', line)
        if m:
            sizes[m.group(1)] = int(m.group(2), 16)
    return sizes


def verify_stock_hooks(stock_main_path: Path) -> list[str]:
    data = stock_main_path.read_bytes()
    base = 0x40160000
    errs: list[str] = []
    for name, va, expected in STOCK_HOOKS:
        off = va - base
        if off < 0 or off + 4 > len(data):
            errs.append(f'{name} @ {va:#x}: out of stock main.bin range')
            continue
        actual = struct.unpack_from('<I', data, off)[0]
        if actual != expected:
            errs.append(f'{name} @ {va:#x}: stock opcode {actual:#010x} != expected {expected:#010x}')
    return errs


def build_el1(out_dir: Path, load_va: int | None = None, stock_main: Path | None = None) -> dict:
    clang = find_tool(('clang', '/opt/homebrew/opt/llvm/bin/clang'))
    lld = find_tool(('ld.lld', '/opt/homebrew/bin/ld.lld', '/opt/homebrew/opt/llvm/bin/ld.lld'))
    objdump = find_objdump()

    out_dir.mkdir(parents=True, exist_ok=True)
    cflags = [
        '--target=aarch64-none-elf',
        '-mcpu=cortex-a53',
        '-ffreestanding',
        '-fno-builtin',
        '-fno-stack-protector',
        '-fno-exceptions',
        '-fno-asynchronous-unwind-tables',
        '-mgeneral-regs-only',
        '-ffixed-x18',
        '-Oz',
        '-Wall',
        '-Wextra',
        '-Werror',
        f'-I{INC_DIR}',
    ]

    objs: list[Path] = []
    total_insns = 0
    all_violations: list[str] = []

    for src in C_SOURCES:
        obj = out_dir / (Path(src).stem + '.o')
        subprocess.check_call([clang, *cflags, '-c', str(EL1_DIR / src), '-o', str(obj)])
        aud = audit_object_isa(obj, objdump)
        total_insns += aud['instructions']
        all_violations.extend(aud['violations'])
        objs.append(obj)

    for src in ASM_SOURCES:
        obj = out_dir / (Path(src).stem + '.o')
        subprocess.check_call([
            clang, '--target=aarch64-none-elf', '-mcpu=cortex-a53',
            '-c', str(EL1_DIR / src), '-o', str(obj),
        ])
        aud = audit_object_isa(obj, objdump)
        total_insns += aud['instructions']
        all_violations.extend(aud['violations'])
        objs.append(obj)

    reloc_elf = out_dir / 'gyroflow_el1_nand.o'
    subprocess.check_call([lld, '-r', *[str(o) for o in objs], '-o', str(reloc_elf)])

    # Check zero undefined external symbols (100% self-contained EL1 module!)
    nm_cmd = ['xcrun', 'llvm-nm'] if shutil.which('xcrun') else ['llvm-nm']
    nm_out = subprocess.check_output(nm_cmd + ['-u', str(reloc_elf)], text=True)
    undefs = [ln.strip() for ln in nm_out.splitlines() if ln.strip()]

    sizes = get_section_sizes(reloc_elf, objdump)
    linked_elf_info = None

    if load_va is not None:
        ld_script = out_dir / 'gyroflow_nand.ld'
        ld_script.write_text(
            f'SECTIONS {{\n'
            f'  . = {load_va:#x};\n'
            f'  .text : {{ *(.text.gyroflow_tramp) *(.text*) }}\n'
            f'  .rodata : ALIGN(8) {{ *(.rodata*) }}\n'
            f'  .data : ALIGN(8) {{ *(.data*) }}\n'
            f'  .bss (NOLOAD) : ALIGN(16) {{ *(.bss*) *(COMMON) }}\n'
            f'}}\n',
            encoding='utf-8',
        )
        linked_elf = out_dir / 'gyroflow_el1_linked.elf'
        subprocess.check_call([
            lld, '--fix-cortex-a53-843419',
            '-e', 'z8_gf_el1_init',
            '-T', str(ld_script),
            str(reloc_elf),
            '-o', str(linked_elf),
        ])
        linked_sizes = get_section_sizes(linked_elf, objdump)
        linked_elf_info = {
            'load_va': hex(load_va),
            'elf': str(linked_elf),
            'sections': linked_sizes,
            'code_rodata_bytes': linked_sizes.get('.text', 0) + linked_sizes.get('.rodata', 0),
            'bss_bytes': linked_sizes.get('.bss', 0),
        }

    hook_errs = verify_stock_hooks(stock_main) if stock_main else []

    report = {
        'passed': len(all_violations) == 0 and len(undefs) == 0 and len(hook_errs) == 0,
        'relocatable_elf': str(reloc_elf),
        'objects_compiled': len(objs),
        'total_instructions': total_insns,
        'isa_violations': all_violations,
        'undefined_symbols': undefs,
        'stock_hook_errors': hook_errs,
        'reloc_sections': sizes,
        'linked': linked_elf_info,
    }
    return report


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description='Cross-compile & audit modules/gyroflow for AArch64 EL1')
    ap.add_argument('--out-dir', type=Path, default=None, help='Build directory (default temp dir)')
    ap.add_argument('--load-va', type=lambda s: int(s, 0), default=0x40E00000,
                    help='Test link VA for --fix-cortex-a53-843419 & section sizing')
    ap.add_argument('--stock-main', type=Path, default=None,
                    help='Optional official C3.11 main.bin to verify all 7 hook opcodes')
    args = ap.parse_args(argv)

    if args.out_dir is None:
        with tempfile.TemporaryDirectory(prefix='z8_gf_el1_') as td:
            rep = build_el1(Path(td), load_va=args.load_va, stock_main=args.stock_main)
    else:
        rep = build_el1(args.out_dir, load_va=args.load_va, stock_main=args.stock_main)

    print(json.dumps(rep, indent=2))
    return 0 if rep['passed'] else 1


if __name__ == '__main__':
    sys.exit(main())
