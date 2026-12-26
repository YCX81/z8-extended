#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Emulate the eleven stock-site trampolines of modules/hs-rate (manual check).

This check is not part of CI. It needs clang, ld.lld, llvm-nm and
llvm-objcopy, and the unicorn package:

    python3 tests/check_hs_rate_arm64.py [--llvm-bin DIR]

The check assembles modules/hs-rate/src/z8_hs_rate_hooks.S next to a callee
that spoils every caller register. It then runs each trampoline and compares
the registers with the rule that the trampoline must keep.
"""
import argparse
import importlib.util
import struct
import subprocess
import tempfile
from pathlib import Path

import unicorn.arm64_const as regs
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE

ROOT = Path(__file__).resolve().parents[1]

CODE = 0x40000000                 # link base of the trampolines and the test callee
STACK = 0x50000000                # 64 KiB of stack for the stock caller
SP0 = STACK + 0x8000
DATA = 0x50020000                 # the stock pair table and the cell of the callee
CELL = DATA + 0x10
RET_TO = 0x41174100               # where a BL in stock code would continue

X = [getattr(regs, f'UC_ARM64_REG_X{i}') for i in range(29)] + [regs.UC_ARM64_REG_FP, regs.UC_ARM64_REG_LR]
SP, PC = regs.UC_ARM64_REG_SP, regs.UC_ARM64_REG_PC

# The test callee answers with the word at CELL, then spoils x1..x18 and x30.
SPOIL = '\n'.join(f'    mov     x{i}, x1' for i in range(2, 19))

CALLEE = f"""
    .section .text, "ax", %progbits
    .globl z8_hs_rate_c40_num
z8_hs_rate_c40_num:
    str     x30, [sp, #-16]!
    movz    x10, #{CELL & 0xFFFF}
    movk    x10, #{CELL >> 16 & 0xFFFF}, lsl #16
    ldr     w0, [x10]
    movz    x1, #0x1111
    movk    x1, #0x1111, lsl #16
    movk    x1, #0x1111, lsl #32
    movk    x1, #0x1111, lsl #48
{SPOIL}
    mov     x30, x1
    ldr     x9, [sp], #16
    ret     x9

    .globl z8_hs_rate_c140_num
z8_hs_rate_c140_num:
    b       z8_hs_rate_c40_num

    .globl z8_hs_rate_post_limit
z8_hs_rate_post_limit:
    b       z8_hs_rate_c40_num

    .globl z8_hs_rate_shutter_floor_code
z8_hs_rate_shutter_floor_code:
    cmp     x0, x0                 /* clobber NZCV inside callee */
    b       z8_hs_rate_c40_num

    .globl z8_hs_rate_ae_denom
z8_hs_rate_ae_denom:
    b       z8_hs_rate_c40_num

    .globl z8_hs_rate_exp_lv_tv192
z8_hs_rate_exp_lv_tv192:
    b       z8_hs_rate_c40_num

    .globl z8_hs_rate_exp_hs_tv192
z8_hs_rate_exp_hs_tv192:
    b       z8_hs_rate_c40_num

    .globl z8_hs_rate_exp_lv_tv_clamp
z8_hs_rate_exp_lv_tv_clamp:
    b       z8_hs_rate_c40_num

    .globl z8_hs_rate_exp_pa_clamp
z8_hs_rate_exp_pa_clamp:
    b       z8_hs_rate_c40_num

    .globl z8_hs_rate_exp_pa_floor
z8_hs_rate_exp_pa_floor:
    b       z8_hs_rate_c40_num
"""


def tool(args, name):
    if args.llvm_bin:
        return str(Path(args.llvm_bin) / name)
    return name


def build(args, work):
    (work / 'callee.S').write_text(CALLEE, encoding='utf-8')
    for src in (ROOT / 'modules/hs-rate/src/z8_hs_rate_hooks.S', work / 'callee.S'):
        subprocess.run([tool(args, 'clang'), '--target=aarch64-none-elf', '-mcpu=cortex-a53',
                        '-c', str(src), '-o', str(work / (src.stem + '.o'))], check=True)
    elf = work / 'trampolines.elf'
    subprocess.run([tool(args, 'ld.lld'), f'-Ttext={CODE:#x}', '--entry=z8_hs_rate_c40_fraction',
                    str(work / 'z8_hs_rate_hooks.o'), str(work / 'callee.o'), '-o', str(elf)], check=True)
    subprocess.run([tool(args, 'llvm-objcopy'), '-O', 'binary', str(elf), str(work / 'trampolines.bin')], check=True)
    symbols = {}
    for line in subprocess.check_output([tool(args, 'llvm-nm'), '--defined-only', str(elf)], text=True).splitlines():
        fields = line.split()
        if len(fields) == 3:
            symbols[fields[2]] = int(fields[0], 16)
    return (work / 'trampolines.bin').read_bytes(), symbols


def spec():
    loader = importlib.util.spec_from_file_location(
        'z8ext_hs_rate_stock_sites', str(ROOT / 'modules/hs-rate/stock_sites.py'))
    mod = importlib.util.module_from_spec(loader)
    loader.loader.exec_module(mod)
    return mod


def check(args):
    sites = spec()
    resume = sites.C40_FRACTION_RESUME
    resume_c140 = sites.C140_FRACTION_RESUME
    resume_floor = sites.SHUTTER_FLOOR_RESUME
    resume_ae = sites.AE_DENOM_RESUME
    resume_lv = sites.EXP_LV_FLOOR_RESUME
    resume_hs = sites.EXP_HS_FLOOR_RESUME
    resume_lv_tv = sites.EXP_LV_TV_RESUME
    resume_pa1 = sites.EXP_PA_CLAMP1_RESUME
    resume_pa2 = sites.EXP_PA_CLAMP2_RESUME
    resume_pa3 = sites.EXP_PA_FLOOR_RESUME
    code, sym = build(args, Path(tempfile.mkdtemp(prefix='hs-rate-arm64-')))
    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    cpu.mem_map(CODE, 0x1000)
    cpu.mem_write(CODE, code)
    for page in sorted({a & ~0xFFF for a in (resume, resume_c140, resume_floor, resume_ae, resume_lv, resume_hs, resume_lv_tv, resume_pa1, resume_pa2, resume_pa3, RET_TO)}):
        cpu.mem_map(page, 0x1000)
    cpu.mem_map(STACK, 0x10000)
    cpu.mem_map(DATA, 0x1000)

    def stop(uc, pc, size, data):
        uc.emu_stop()

    for at in (resume, resume_c140, resume_floor, resume_ae, resume_lv, resume_hs, resume_lv_tv, resume_pa1, resume_pa2, resume_pa3, RET_TO):
        cpu.hook_add(UC_HOOK_CODE, stop, begin=at, end=at)
    # (sp, x0, x1) at each entry of the callee: the frame the trampoline took and the words it passed.
    at_callee = []
    callee = sym['z8_hs_rate_c40_num']
    cpu.hook_add(UC_HOOK_CODE,
                 lambda uc, pc, size, data: at_callee.append((uc.reg_read(SP), uc.reg_read(X[0]), uc.reg_read(X[1]))),
                 begin=callee, end=callee)

    def write(regs_in, lr):
        cpu.reg_write(SP, SP0)
        cpu.reg_write(X[30], lr)
        for i in range(30):
            cpu.reg_write(X[i], regs_in.get(i, 0))

    def kept(regs_in, indexes):
        for i in indexes:
            assert cpu.reg_read(X[i]) == regs_in[i], f'x{i} changed'

    # 1. z8_hs_rate_c40_fraction: the replaced load, or the numerator and 1001.
    for result, want8, want9 in ((0, 0xAAAAAAAA, 0xBBBBBBBB), (40000, 40000, 1001)):
        cpu.mem_write(DATA, struct.pack('<II', 0xAAAAAAAA, 0xBBBBBBBB))
        cpu.mem_write(CELL, struct.pack('<I', result))
        regs_in = {i: 0x1000 + i for i in range(19)}
        regs_in.update({0: 2, 1: 4, 8: DATA})        # kind, index, the stock pair table
        write(regs_in, RET_TO)
        at_callee.clear()
        cpu.emu_start(sym['z8_hs_rate_c40_fraction'], resume, count=1000)
        assert cpu.reg_read(PC) == resume
        assert cpu.reg_read(SP) == SP0
        assert cpu.reg_read(X[30]) == RET_TO
        kept(regs_in, (0, 1, 2, 3, 4))                # x4 is the output pointer of the stock code
        # x8 and x9 are the destination pair of the replaced load. x16 and x17
        # are scratch registers of a call, as the stock code expects.
        assert cpu.reg_read(X[8]) == want8 and cpu.reg_read(X[9]) == want9, (result, hex(cpu.reg_read(X[8])))
        assert at_callee == [(SP0 - 64, 2, 4)], at_callee

    # 1b. z8_hs_rate_c140_fraction: replays ldp w8, w10, [x8] and ands w9, w3, #0xff (with NZCV).
    for result, w3_in, want8, want10, want9, want_z in (
        (0,      0x100, 0xAAAAAAAA, 0xBBBBBBBB, 0x00, 1),
        (0,      0x102, 0xAAAAAAAA, 0xBBBBBBBB, 0x02, 0),
        (140000, 0x100, 140000,     1001,       0x00, 1),
        (140000, 0x104, 140000,     1001,       0x04, 0),
    ):
        cpu.mem_write(DATA, struct.pack('<II', 0xAAAAAAAA, 0xBBBBBBBB))
        cpu.mem_write(CELL, struct.pack('<I', result))
        regs_in = {i: 0x1000 + i for i in range(19)}
        regs_in.update({0: 14, 1: 0, 3: w3_in, 8: DATA})
        write(regs_in, RET_TO)
        at_callee.clear()
        cpu.emu_start(sym['z8_hs_rate_c140_fraction'], resume_c140, count=1000)
        assert cpu.reg_read(PC) == resume_c140
        assert cpu.reg_read(SP) == SP0
        assert cpu.reg_read(X[30]) == RET_TO
        kept(regs_in, (0, 1, 2, 3, 4))
        assert cpu.reg_read(X[8]) == want8 and cpu.reg_read(X[10]) == want10
        assert cpu.reg_read(X[9]) == want9
        nzcv = cpu.reg_read(regs.UC_ARM64_REG_NZCV)
        assert ((nzcv >> 30) & 1) == want_z, (result, hex(w3_in), hex(nzcv))
        assert at_callee == [(SP0 - 64, 14, 0)], at_callee

    # 2. z8_hs_rate_post_limit_entry: x0 in, the count out, all else as it was.
    for option, result in ((0, 40), (3, 27)):
        cpu.mem_write(CELL, struct.pack('<I', result))
        regs_in = {i: 0x1000 + i for i in range(19)}
        regs_in[0] = option
        write(regs_in, RET_TO)
        at_callee.clear()
        cpu.emu_start(sym['z8_hs_rate_post_limit_entry'], RET_TO, count=1000)
        assert cpu.reg_read(PC) == RET_TO
        assert cpu.reg_read(SP) == SP0
        assert cpu.reg_read(X[30]) == RET_TO
        assert cpu.reg_read(X[0]) == result
        kept(regs_in, range(1, 19))
        assert at_callee == [(SP0 - 160, option, regs_in[1])], at_callee

    # 3. z8_hs_rate_shutter_floor: w13 out, preserves NZCV and all caller regs except w13/x16.
    for result, nzcv_in in ((0xA8, 0x40000000), (0xB0, 0xA0000000), (0xB0, 0x00000000)):
        cpu.mem_write(CELL, struct.pack('<I', result))
        regs_in = {i: 0x2000 + i for i in range(19)}
        write(regs_in, RET_TO)
        cpu.reg_write(regs.UC_ARM64_REG_NZCV, nzcv_in)
        at_callee.clear()
        cpu.emu_start(sym['z8_hs_rate_shutter_floor'], resume_floor, count=1000)
        assert cpu.reg_read(PC) == resume_floor
        assert cpu.reg_read(SP) == SP0
        assert cpu.reg_read(X[30]) == RET_TO
        assert cpu.reg_read(X[13]) == result
        assert cpu.reg_read(regs.UC_ARM64_REG_NZCV) == nzcv_in, hex(cpu.reg_read(regs.UC_ARM64_REG_NZCV))
        kept(regs_in, (*range(0, 13), 14, 15, 17, 18))

    # 4. z8_hs_rate_ae_denom_entry: replays ldr w8, [x8, w28, sxtw #2], passes (w28, w8), w8 out.
    cpu.mem_write(DATA, struct.pack('<4I', 60, 120, 60, 60))
    for hs_idx, stock_v, result in ((0, 60, 60), (1, 120, 160), (2, 60, 60)):
        cpu.mem_write(CELL, struct.pack('<I', result))
        regs_in = {i: 0x3000 + i for i in range(29)}
        regs_in[8] = DATA
        regs_in[28] = hs_idx
        write(regs_in, RET_TO)
        at_callee.clear()
        cpu.emu_start(sym['z8_hs_rate_ae_denom_entry'], resume_ae, count=1000)
        assert cpu.reg_read(PC) == resume_ae
        assert cpu.reg_read(SP) == SP0
        assert cpu.reg_read(X[30]) == RET_TO
        assert cpu.reg_read(X[8]) == result
        kept(regs_in, (*range(0, 8), *range(9, 16), 17, 18, 28))
        assert at_callee == [(SP0 - 144, hs_idx, stock_v)], at_callee

    # 5. z8_hs_rate_exp_lv_floor: replays csel w22, w10, w11, eq, passes w22, keeps x8/w9/etc.
    for nzcv_in, want_arg, cell_v in ((0x40000000, 0x4FB, 0x4FB), (0x00000000, 0x52E, 0x580)):
        cpu.mem_write(CELL, struct.pack('<I', cell_v))
        regs_in = {i: 0x4000 + i for i in range(29)}
        regs_in[10] = 0x4FB
        regs_in[11] = 0x52E
        write(regs_in, RET_TO)
        cpu.reg_write(regs.UC_ARM64_REG_NZCV, nzcv_in)
        at_callee.clear()
        cpu.emu_start(sym['z8_hs_rate_exp_lv_floor'], resume_lv, count=1000)
        assert cpu.reg_read(PC) == resume_lv and cpu.reg_read(SP) == SP0 and cpu.reg_read(X[30]) == RET_TO
        assert cpu.reg_read(X[22]) == cell_v
        kept(regs_in, (*range(0, 16), 17, 18))
        assert at_callee == [(SP0 - 160, want_arg, regs_in[1])], at_callee

    # 6. z8_hs_rate_exp_hs_floor: table load for w8!=1, calls exp_hs_tv192 for w8==1 (C120).
    cpu.mem_write(DATA, struct.pack('<4I', 0x46E, 0x52E, 0x46E, 0x46E))
    for idx, cell_v, want21, want_calls in ((0, 0x580, 0x46E, 0), (1, 0x580, 0x580, 1), (1, 0x52E, 0x52E, 1), (2, 0x580, 0x46E, 0)):
        cpu.mem_write(CELL, struct.pack('<I', cell_v))
        regs_in = {i: 0x5000 + i for i in range(29)}
        regs_in[8] = idx
        regs_in[9] = DATA
        write(regs_in, RET_TO)
        at_callee.clear()
        cpu.emu_start(sym['z8_hs_rate_exp_hs_floor'], resume_hs, count=1000)
        assert cpu.reg_read(PC) == resume_hs and cpu.reg_read(SP) == SP0 and cpu.reg_read(X[30]) == RET_TO
        assert cpu.reg_read(X[21]) == want21
        kept(regs_in, (*range(0, 16), 17, 18))
        assert len(at_callee) == want_calls

    # 7. z8_hs_rate_exp_pa_clamp1: clamps [x19, #0x2f0] from w8 and resumes at 0x40D77180.
    cpu.mem_write(DATA + 0x2f0, struct.pack('<I', 0x480))
    cpu.mem_write(CELL, struct.pack('<I', 0x580))
    regs_in = {i: 0x6000 + i for i in range(29)}
    regs_in[8] = 0x480
    regs_in[19] = DATA
    write(regs_in, RET_TO)
    at_callee.clear()
    cpu.emu_start(sym['z8_hs_rate_exp_pa_clamp1'], resume_pa1, count=1000)
    assert cpu.reg_read(PC) == resume_pa1 and cpu.reg_read(SP) == SP0 and cpu.reg_read(X[30]) == RET_TO
    assert struct.unpack('<I', cpu.mem_read(DATA + 0x2f0, 4))[0] == 0x580
    kept(regs_in, (*range(0, 16), 17, 18, 19))
    assert at_callee == [(SP0 - 160, 0x480, regs_in[1])], at_callee

    # 8. z8_hs_rate_exp_pa_clamp2: clamps [x20, #0x244] from w8 and resumes at 0x40D79A28.
    cpu.mem_write(DATA + 0x244, struct.pack('<I', 0x480))
    cpu.mem_write(CELL, struct.pack('<I', 0x580))
    regs_in = {i: 0x7000 + i for i in range(29)}
    regs_in[8] = 0x480
    regs_in[20] = DATA
    write(regs_in, RET_TO)
    at_callee.clear()
    cpu.emu_start(sym['z8_hs_rate_exp_pa_clamp2'], resume_pa2, count=1000)
    assert cpu.reg_read(PC) == resume_pa2 and cpu.reg_read(SP) == SP0 and cpu.reg_read(X[30]) == RET_TO
    assert struct.unpack('<I', cpu.mem_read(DATA + 0x244, 4))[0] == 0x580
    kept(regs_in, (*range(0, 16), 17, 18, 20))
    assert at_callee == [(SP0 - 160, 0x480, regs_in[1])], at_callee

    # 9. z8_hs_rate_exp_pa_floor_entry: table load for w8!=3, calls exp_pa_floor for w8==3 (C120).
    cpu.mem_write(DATA, struct.pack('<4I', 0x480, 0x480, 0x480, 0x52D))
    for idx, cell_v, want23, want_calls in ((0, 0x580, 0x480, 0), (1, 0x580, 0x480, 0), (3, 0x580, 0x580, 1), (3, 0x52D, 0x52D, 1)):
        cpu.mem_write(CELL, struct.pack('<I', cell_v))
        regs_in = {i: 0x8000 + i for i in range(29)}
        regs_in[8] = idx
        regs_in[9] = DATA
        write(regs_in, RET_TO)
        at_callee.clear()
        cpu.emu_start(sym['z8_hs_rate_exp_pa_floor_entry'], resume_pa3, count=1000)
        assert cpu.reg_read(PC) == resume_pa3 and cpu.reg_read(SP) == SP0 and cpu.reg_read(X[30]) == RET_TO
        assert cpu.reg_read(X[23]) == want23
        kept(regs_in, (*range(0, 16), 17, 18))
        assert len(at_callee) == want_calls

    # 10. z8_hs_rate_exp_lv_tv_entry: replays ldrh w0, [x11, w13, sxtw #1], clamps via exp_lv_tv_clamp, resumes at 0x40D83CC0 (ret).
    cpu.mem_write(DATA, struct.pack('<4H', 0x52E, 0x540, 0x600, 0x6C0))
    for idx, cell_v, want0, arg0 in ((0, 0x580, 0x580, 0x52E), (1, 0x580, 0x580, 0x540), (2, 0x600, 0x600, 0x600)):
        cpu.mem_write(CELL, struct.pack('<I', cell_v))
        regs_in = {i: 0x9000 + i for i in range(29)}
        regs_in[11] = DATA
        regs_in[13] = idx
        write(regs_in, RET_TO)
        at_callee.clear()
        cpu.emu_start(sym['z8_hs_rate_exp_lv_tv_entry'], resume_lv_tv, count=1000)
        assert cpu.reg_read(PC) == resume_lv_tv and cpu.reg_read(SP) == SP0 and cpu.reg_read(X[30]) == RET_TO
        assert cpu.reg_read(X[0]) == want0
        kept(regs_in, (*range(1, 16), 17, 18))
        assert at_callee == [(SP0 - 144, arg0, regs_in[1])], at_callee

    print('PASS: all 11 hs-rate trampolines keep caller registers and NZCV')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__.strip().splitlines()[0])
    parser.add_argument('--llvm-bin', type=Path, help='directory of clang, ld.lld, llvm-nm and llvm-objcopy')
    check(parser.parse_args())
