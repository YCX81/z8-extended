#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run the button C120 of modules/bird-af and the line of the shutter button on a built MAIN.

python3 -B tests/check_bird_shutter_arm64.py BUILD_DIR     (needs unicorn; the camera around it is played here)
"""
import argparse
import re
import struct
import subprocess
from pathlib import Path

from unicorn import Uc, UC_ARCH_ARM64, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm64_const import (UC_ARM64_REG_CPACR_EL1, UC_ARM64_REG_LR, UC_ARM64_REG_PC, UC_ARM64_REG_SP, UC_ARM64_REG_X0,
                                 UC_ARM64_REG_X19)

ROOT = Path(__file__).resolve().parents[1]
HALF, FULL, OTHER = 0x3B, 0x3C, 0x10
LINE, LINE_GOES_ON, REST = 0x40FD9350, 0x40FD9354, 0x40187B00
PRE_RELEASE = 0x02001C11
ANCHOR, KEYS, ASKED, SHUTTER = 0xA1171D380, 64, 156, 280         # struct bird_anchor: key, c120_asked, shutter
KEY_C120, MODE_IN_OPTIONS = 10, 69
CH, C120, C120_AND_HS, KEPT_CH = [1, 1, 0], [1, 4, 0], [1, 4, 1], 0x89
STOP = 0x20000000


def places():
    text = (ROOT / 'modules/bird-af/bird_camera.h').read_text(encoding='utf-8')
    return {n: int(v, 16) for n, v in re.findall(r'^#define (\w+) (0x[0-9A-Fa-f]+)', text, re.M)}


class Camera:
    """What the code asks of the camera. The capture takes a new mode over after `lands` ms; the finger moves meanwhile."""

    def __init__(self, main, symbols, mode, kept=0, pre=0, finger=(), lands=6):
        self.at, self.symbols = places(), symbols
        self.mode, self.kept, self.pre, self.finger, self.lands = list(mode), kept, pre, list(finger), lands
        self.left, self.got = 0, []
        cpu = self.cpu = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        cpu.mem_map(0x40160000, (len(main) + 4095) & ~4095)
        cpu.mem_write(0x40160000, main)
        cpu.mem_map(0xA00000000, 0x12000000)
        cpu.mem_map(STOP, 0x100000)
        cpu.reg_write(UC_ARM64_REG_CPACR_EL1, 3 << 20)
        cpu.mem_write(ANCHOR + KEYS, bytes([KEY_C120]))
        for name in ('RELEASE_MODE', 'MODE_AT_WORK'):
            self.put(self.at[name], self.release_mode())
        cpu.hook_add(UC_HOOK_CODE, self.step)

    def put(self, at, v): self.cpu.mem_write(at, struct.pack('<I', v))
    def get(self, at): return struct.unpack('<I', self.cpu.mem_read(at, 4))[0]
    def release_mode(self): return 4 if self.mode[1] == 4 else 1

    def back(self, v=0):
        self.cpu.reg_write(UC_ARM64_REG_X0, v)
        self.cpu.reg_write(UC_ARM64_REG_PC, self.cpu.reg_read(UC_ARM64_REG_LR))

    def step(self, cpu, pc, size, _):
        x = [cpu.reg_read(UC_ARM64_REG_X0 + i) for i in range(2)]
        if pc == self.at['READ_SETTINGS']:
            cpu.mem_write(x[1], struct.pack('<3I', *self.mode))
            self.back(1)
        elif pc == self.at['SET_SETTINGS']:
            self.mode, self.left = list(struct.unpack('<3I', cpu.mem_read(x[1], 12))), self.lands
            self.put(self.at['RELEASE_MODE'], self.release_mode())
            self.back(1)
        elif pc == self.at['BUTTON_PASSES']:
            self.back(1)
        elif pc == self.at['READ_SETTING']:
            self.back(self.pre if x[0] & 0xFFFFFFFF == PRE_RELEASE else 0)
        elif pc == self.symbols['ext_cfg_bird_get']:
            cpu.mem_write(x[0], bytes(MODE_IN_OPTIONS) + bytes([self.kept]))
            self.back()
        elif pc == self.symbols['ext_cfg_bird_options']:
            self.kept = cpu.mem_read(x[0] + MODE_IN_OPTIONS, 1)[0]
            self.back()
        elif pc == REST:
            changes = self.left > 0
            self.left -= changes
            if changes and not self.left:
                self.put(self.at['MODE_AT_WORK'], self.release_mode())
            if changes and self.finger:
                for i, v in enumerate(self.finger.pop(0)):
                    cpu.reg_write(UC_ARM64_REG_X0 + i, v)
                cpu.reg_write(UC_ARM64_REG_PC, LINE)
            else:
                self.back()
        elif pc == LINE_GOES_ON:                                # the stock line; its first instruction has run
            sp = cpu.reg_read(UC_ARM64_REG_SP)
            x19, lr = struct.unpack('<2Q', cpu.mem_read(sp, 16))
            assert self.get(self.at['MODE_AT_WORK']) == self.get(self.at['RELEASE_MODE']), 'an edge while the mode changes'
            pin = x[0] & 0xFFFFFFFF
            self.got.append((pin, x[1]))
            if pin != OTHER:
                self.put(self.at['HALF_KEY' if pin == HALF else 'RELEASE_KEY'], x[1] & 1)
            cpu.reg_write(UC_ARM64_REG_X19, x19)
            cpu.reg_write(UC_ARM64_REG_SP, sp + 16)
            cpu.reg_write(UC_ARM64_REG_PC, lr)

    def call(self, at, *args):
        for i, v in enumerate(args):
            self.cpu.reg_write(UC_ARM64_REG_X0 + i, v)
        self.cpu.reg_write(UC_ARM64_REG_SP, STOP + 0xF0000)
        self.cpu.reg_write(UC_ARM64_REG_LR, STOP)
        self.cpu.emu_start(at, STOP, count=20000000)
        assert self.cpu.reg_read(UC_ARM64_REG_PC) == STOP, 'the worker never came back'

    def press_c120(self):
        self.put(ANCHOR + ASKED, 5)
        self.call(self.symbols['bird_obey_c120'])

    def line(self, pin, level): self.call(LINE, pin, level)


def check(build):
    symbols = {}
    for line in subprocess.check_output(['llvm-nm', '--defined-only', str(build / 'stage1/payload.elf')], text=True).splitlines():
        f = line.split()
        if len(f) == 3:
            symbols[f[2]] = int(f[0], 16)
    run(symbols, (build / 'main.main').read_bytes())


def run(symbols, main):
    camera = lambda *a, **k: Camera(main, symbols, *a, **k)

    finger = [(HALF, 1), (FULL, 1), (FULL, 0), (FULL, 1)]
    c = camera(CH, finger=finger)
    c.press_c120()
    assert c.mode == C120 and c.kept == KEPT_CH and c.got == finger, (c.mode, hex(c.kept), c.got)
    for edge in ((FULL, 0), (HALF, 0), (OTHER, 1)):
        c.line(*edge)
    assert c.got[4:] == [(FULL, 0), (HALF, 0), (OTHER, 1)]
    c.press_c120()
    assert c.mode == CH, 'back to the mode before'

    c = camera(C120_AND_HS, kept=KEPT_CH)
    c.press_c120()
    assert c.mode == CH and c.kept == KEPT_CH, 'C120 is C120 whatever HIGH_SPEED says'

    c = camera(CH, pre=2)
    c.line(HALF, 1)
    c.press_c120()
    assert c.mode == CH and c.get(ANCHOR + ASKED), 'pre-release in CH: a half-press is a burst, and the button waits for it'
    c.line(HALF, 0)
    c.call(symbols['bird_obey_c120'])
    assert c.mode == C120

    c = camera(CH)
    c.line(HALF, 1)
    c.press_c120()
    assert c.mode == C120, 'without pre-release a half-press holds nothing up'

    c = camera(CH)
    c.put(ANCHOR + SHUTTER + 8, 1)                              # an edge has its place and is not written yet
    c.press_c120()
    assert c.mode == CH and c.get(ANCHOR + ASKED)
    c.cpu.mem_write(ANCHOR + SHUTTER + 16, bytes([5]))          # half, down
    c.call(symbols['bird_obey_c120'])
    assert c.got == [(HALF, 1)] and c.mode == C120
    print('the button C120 and the line of the shutter button passed')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('build', type=Path)
    check(p.parse_args().build)
