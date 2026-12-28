#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run the eleven entries of modules/hs-rate in a finished build (manual check, needs unicorn).

    python3 -B tests/check_hs_rate_arm64.py BUILD_DIR

BUILD_DIR is the --output-dir of a build with NFP. The code comes from its main.main, the addresses from
zone.json and stage1/payload.elf. First every entry calls a stand-in that spoils all the registers a C
function may change, then the entries run with the real functions, with the settings off and on.
"""
import argparse
import json
import struct
import sys
from pathlib import Path

import unicorn.arm64_const as regs
from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_MEM_UNMAPPED

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / 'tests')]
from arm64_asm import elf_symbols  # noqa: E402
from core.pipeline.builder import BASE  # noqa: E402
from test_hs_rate import STOCK_POST_LIMIT, load_sites  # noqa: E402

STACK = 0x50000000                # 64 KiB of stack for the stock caller
SP0 = STACK + 0x8000
DATA = 0x50020000                 # the stock tables
RET_TO = 0x41174100               # where a BL in stock code would continue
PHOTO, DIAL, CAPTURE, MOVIE, EV_STEP = 0xA03D74254, 0xA03D7C7A4, 0xA03BC6BC8, 0xA03D7C94C, 0xA03D6C6FC

X = [getattr(regs, f'UC_ARM64_REG_X{i}') for i in range(29)] + [regs.UC_ARM64_REG_FP, regs.UC_ARM64_REG_LR]
SP, PC, NZCV = regs.UC_ARM64_REG_SP, regs.UC_ARM64_REG_PC, regs.UC_ARM64_REG_NZCV

# The C functions behind the entries.
FUNCTIONS = ('c40_num', 'c140_num', 'post_limit', 'shutter_floor_code', 'ae_denom', 'exp_lv_tv192', 'exp_hs_tv192', 'exp_lv_tv_clamp',
             'exp_pa_clamp', 'exp_pa_floor')


def check(build):
    sites = load_sites()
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
    main = (build / 'main.main').read_bytes()
    sym = elf_symbols(build / 'stage1/payload.elf')
    module = json.loads((build / 'zone.json').read_text())['modules'].get('hs-rate')
    if not module:
        raise SystemExit('hs-rate is not in this build')
    lo, hi = (int(v, 16) for v in module['code'])
    for name, at in module['symbols'].items():
        assert sym[name] == int(at, 16) and lo <= sym[name] < hi, name
    assert all(lo <= sym[f'z8_hs_rate_{n}'] < hi for n in FUNCTIONS)
    state_lo, state_hi = (int(v, 16) for v in module['state'])

    cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
    cpu.ctl_set_cpu_model(regs.UC_CPU_ARM64_A53)
    cpu.mem_map(BASE, (len(main) + 4095) & ~4095)
    cpu.mem_write(BASE, main)
    cpu.mem_map(STACK, 0x10000)
    cpu.mem_map(DATA, 0x1000)

    def unmapped(uc, access, address, size, value, data):
        if not 0xA00000000 <= address < 0xB00000000:
            print(f'unexpected access {address:#x} at {uc.reg_read(PC):#x}', file=sys.stderr)
            return False
        uc.mem_map(address & ~0xFFFF, 0x10000)
        return True

    cpu.hook_add(UC_HOOK_MEM_UNMAPPED, unmapped)

    def stop(uc, pc, size, data):
        uc.emu_stop()

    for at in (resume, resume_c140, resume_floor, resume_ae, resume_lv, resume_hs, resume_lv_tv, resume_pa1, resume_pa2, resume_pa3, RET_TO):
        cpu.hook_add(UC_HOOK_CODE, stop, begin=at, end=at)
    # (sp, x0, x1) at each call: the frame the entry took and the words it passed.
    at_callee = []
    answer = 0

    def stand_in(uc, pc, size, data):
        at_callee.append((uc.reg_read(SP), uc.reg_read(X[0]), uc.reg_read(X[1])))
        back = uc.reg_read(X[30])
        uc.reg_write(X[0], answer)
        for i in (*range(1, 19), 30):
            uc.reg_write(X[i], 0x1111111111111111)
        uc.reg_write(NZCV, 0x60000000)
        uc.reg_write(PC, back)

    hooks = [cpu.hook_add(UC_HOOK_CODE, stand_in, begin=sym[f'z8_hs_rate_{n}'], end=sym[f'z8_hs_rate_{n}']) for n in FUNCTIONS]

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
        answer = result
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
        answer = result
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
        answer = result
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
        answer = result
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
        answer = result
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
        answer = cell_v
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
        answer = cell_v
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
    answer = 0x580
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
    answer = 0x580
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
        answer = cell_v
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
        answer = cell_v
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

    print('all 11 entries keep the registers and flags of the stock code')

    # The same entries with the real functions behind them.
    for hook in hooks:
        cpu.hook_del(hook)
    asked = []

    def stock_count(uc, pc, size, data):
        asked.append(uc.reg_read(X[0]))
        uc.reg_write(X[0], 77)
        uc.reg_write(PC, uc.reg_read(X[30]))

    cpu.hook_add(UC_HOOK_CODE, stock_count, begin=STOCK_POST_LIMIT, end=STOCK_POST_LIMIT)

    def poke(at, *words):
        try:
            cpu.mem_read(at, 4)
        except Exception:
            cpu.mem_map(at & ~0xFFFF, 0x10000)
        cpu.mem_write(at, struct.pack(f'<{len(words)}I', *words))

    def enter(name, until, regs_in, flags=0):
        write(regs_in, RET_TO)
        cpu.reg_write(NZCV, flags)
        cpu.emu_start(sym[f'z8_hs_rate_{name}'], until, count=20000)
        assert cpu.reg_read(PC) == until and cpu.reg_read(SP) == SP0 and cpu.reg_read(X[30]) == RET_TO, name

    def state():
        return bytes(cpu.mem_read(state_lo, state_hi - state_lo))

    poke(state_lo, 0)
    TV = 0x580                                      # 1/160 s in Tv * 192
    for values, dial, photo in (((0, 0), 4, 1), ((1, 1), 4, 1), ((1, 1), 3, 1), ((1, 0), 3, 1), ((1, 0), 4, 1), ((0, 1), 4, 1), ((1, 1), 4, 0), ((0, 0), 3, 1)):
        cpu.mem_write(DATA, bytes(values))
        enter('apply', RET_TO, {0: DATA})
        assert any(state()) == any(values), 'the state is zero exactly while both settings are off'
        for at, value in ((PHOTO, photo), (DIAL, dial), (CAPTURE, dial), (MOVIE, 0), (EV_STEP, 0)):
            poke(at, value)
        c40, armed = values[0] and dial == 3 and photo, values[1]
        c140 = armed and dial == 4 and photo
        poke(DATA, 60, 120, 60, 1001)
        enter('c40_fraction', resume, {0: 2, 1: 4, 8: DATA})
        assert (cpu.reg_read(X[8]), cpu.reg_read(X[9])) == ((40000, 1001) if c40 else (60, 120))
        enter('c140_fraction', resume_c140, {0: 14, 1: 0, 3: 0x100, 8: DATA})
        assert (cpu.reg_read(X[8]), cpu.reg_read(X[10])) == ((140000, 1001) if c140 else (60, 120))
        for option in range(4):
            asked.clear()
            enter('post_limit_entry', RET_TO, {0: option})
            ours = option < 3 and (c40 or c140)
            assert cpu.reg_read(X[0]) == ((option + 1) * (140 if c140 else 40) if ours else 77) and asked == ([] if ours else [option])
        enter('shutter_floor', resume_floor, {})
        assert cpu.reg_read(X[13]) == (0xB0 if armed else 0xA8)
        enter('ae_denom_entry', resume_ae, {8: DATA, 28: 1})
        assert cpu.reg_read(X[8]) == (160 if armed and photo else 120)
        for flags, stock in ((0x40000000, 0x4FB), (0, 0x52E)):
            enter('exp_lv_floor', resume_lv, {10: 0x4FB, 11: 0x52E}, flags)
            assert cpu.reg_read(X[22]) == (TV if c140 else stock)
        poke(DATA, 0x46E, 0x52E, 0x46E, 0x52D)
        enter('exp_hs_floor', resume_hs, {8: 1, 9: DATA})
        assert cpu.reg_read(X[21]) == (TV if armed and photo else 0x52E)
        enter('exp_pa_floor_entry', resume_pa3, {8: 3, 9: DATA})
        assert cpu.reg_read(X[23]) == (TV if armed and photo else 0x52D)
        for name, until, register, offset in (('exp_pa_clamp1', resume_pa1, 19, 0x2F0), ('exp_pa_clamp2', resume_pa2, 20, 0x244)):
            for value in (0x480, 0x600):
                enter(name, until, {8: value, register: DATA})
                assert struct.unpack('<I', cpu.mem_read(DATA + offset, 4))[0] == max(value, TV if armed and photo else 0x52D)
        cpu.mem_write(DATA, struct.pack('<2H', 0x52E, 0x6C0))
        for index, stock in ((0, 0x52E), (1, 0x6C0)):
            enter('exp_lv_tv_entry', resume_lv_tv, {11: DATA, 13: index})
            assert cpu.reg_read(X[0]) == (max(stock, TV) if c140 else stock)
    print('with the real functions: stock values while off, 40 and 140 frames per second while on')
    print('PASS')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('build', type=Path)
    check(parser.parse_args().build)
