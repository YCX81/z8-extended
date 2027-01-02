# SPDX-License-Identifier: GPL-3.0-only
"""Execute actual firmware entry points offline. No card or device required."""
from __future__ import annotations

import hashlib
import json
import mmap
import os
from pathlib import Path
import struct
import unittest

from compat.wav import safe_gate as g
from compat.wav.relocate_wav import BASE, TEXT_HEAD_VA, WAV_ENTRY, WAV_LIMIT, _branch_target, _encode_b, check_live_disabled

CTRL = 0xA1171B090
RAM = 0x60000000
SP = RAM + 0x8000
CTX = RAM + 0x1000
STOP = RAM + 0x2000
WAV_STATE = 0xA04B89000
ENGINE = RAM + 0x9000
DONE = 0x40F9D194
ACCEPT = 0x4102004
COMPLETE = 0x4102005
MAGIC = 0x31464E5A
ACTIVE = (MAGIC, 2, 0)
SAFE = (MAGIC, 3, 1)
# Include independent checks of magic, boot phase and bypass flag.
OFF = [SAFE, (0, 2, 0), (MAGIC, 1, 0), (MAGIC, 2, 1)]


class WavGuardConfiguration(unittest.TestCase):
    def test_guard_reservations(self):
        self.assertEqual(WAV_LIMIT - WAV_ENTRY, 6 * 4096)
        self.assertEqual(g.PROBED, WAV_STATE + 8192 - 4)
        self.assertGreaterEqual(g.PROBED, g.PICKER + 6448)
        self.assertEqual(g._off(g.PREPARE), 0x44D580B0 - BASE)
        self.assertEqual(g._off(g.REFRESH), 0x44D58100 - BASE)
        self.assertEqual(g._off(g.HOLDER), 0x44D36040 - BASE)


@unittest.skipUnless(os.getenv('Z8_WAV_BUILD'), 'set Z8_WAV_BUILD to an expanded build directory')
class WavBypass(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        import unicorn
        from unicorn import arm64_const as arm
        root = Path(os.environ['Z8_WAV_BUILD'])
        cls.main = (root / 'main.main').read_bytes()
        cls.stock = (root / 'stage0' / 'stock.main').read_bytes()
        manifest = json.loads((root / 'manifest.json').read_text())
        if hashlib.sha256(cls.main).hexdigest() != manifest['main_sha256']:
            raise ValueError('MAIN identity mismatch')
        info = manifest['compat_wav']
        cls.symbols = {k: int(v, 16) for k, v in info.get('wav_symbols', {}).items()}
        cls.guards = {k: int(v, 16) for k, v in info['safe_entry_guards'].items()}
        cls.start = BASE + len(cls.main) - 13 - info['safe_guard_bytes']
        if hashlib.sha256(cls.main[cls.start - BASE:-13]).hexdigest() != info['safe_guard_sha256']:
            raise ValueError('WAV guard identity mismatch')
        cls.old_text = int(info['z8x_text_chain_target'], 16)
        cls.has_live = info['live_fix_enabled']
        cls.runtime = int(info.get('live_wanted_runtime_va', '0'), 16)
        cls.wanted = int(info.get('live_wanted_va', '0'), 16)
        cls.buffer = int(info.get('live_buffer_target_va', '0'), 16)
        cls.post = None
        if cls.has_live:
            # Resolve the local RTOS post helper from this build's link map.
            section = False
            posts = []
            for row in (root / 'stage1/payload.map').read_text().splitlines():
                if '.o:(' in row:
                    section = 'live_shutter_z8.c.o:(' in row
                cols = row.split()
                if section and len(cols) == 5 and cols[-1] == 'post':
                    posts.append(int(cols[0], 16))
            cls.post, = posts
        if not cls.has_live:
            check_live_disabled(cls.main)
        cls.arm = arm
        cls.regs = [getattr(arm, f'UC_ARM64_REG_X{i}') for i in range(31)]
        cls.regs += [arm.UC_ARM64_REG_SP, arm.UC_ARM64_REG_NZCV]
        cls.engines = []
        for image in (cls.main, cls.stock):
            u = unicorn.Uc(unicorn.UC_ARCH_ARM64, unicorn.UC_MODE_ARM)
            u.mem_map(BASE, (len(image) + 4095) & ~4095)
            u.mem_write(BASE, image)
            u.mem_map(CTRL & ~4095, 4096)
            u.mem_map(WAV_STATE, 8192)
            u.mem_map(0xA038FE000, 4096)
            u.mem_map(g.HOLDER & ~4095, 4096)
            u.mem_map(RAM, 0x10000)
            cls.engines.append(u)
        cls.u, cls.orig = cls.engines

    def setUp(self):
        # Some Unicorn releases cache whether a translated block needs
        # memory hooks. Later tests intentionally change the hook set.
        self.u.ctl_flush_tb()
        self.u.mem_write(WAV_STATE, bytes(8192))
        self.u.mem_write(CTRL, bytes(112))
        self.u.mem_write(g.PROBED, struct.pack("<I", 0xFFFFFFFF))
        self.u.mem_write(ENGINE, bytes(0x6000))
        self.initial = self.main[g._off(g.HOLDER):g._off(g.HOLDER) + 34]
        self.u.mem_write(g.HOLDER, self.initial)
        self.u.mem_write(RAM, struct.pack('<Q', CTX))
        self.u.mem_write(CTX + 0x50, struct.pack('<Q', g.HOLDER - 16))
        self.u.mem_write(CTX + 0x32, bytes(2))
        self.u.mem_write(CTX + 0x58, bytes(2))

    def execute(self, entry, end, state=SAFE, orig=False, label=0x123):
        u = self.orig if orig else self.u
        u.mem_write(CTRL, struct.pack('<III', *state))
        u.mem_write(SP - 256, bytes(range(256)) * 2)
        values = [RAM, label, RAM + 16, RAM + 24] + list(range(4, 30)) + [STOP, SP, 0xB0000000]
        for r, v in zip(self.regs, values):
            u.reg_write(r, v)
        u.emu_start(entry, end, count=160)
        self.assertEqual(u.reg_read(self.arm.UC_ARM64_REG_PC), end)
        # Compare the live stack only. Scratch below the returned SP is dead.
        sp = u.reg_read(self.arm.UC_ARM64_REG_SP)
        live = bytes(u.mem_read(sp, SP + 128 - sp))
        return [u.reg_read(r) for r in self.regs], live

    def active_target(self, name):
        pc = self.guards[name]
        for off in range(pc - BASE, pc - BASE + 160, 4):
            op, = struct.unpack_from('<I', self.main, off)
            dest = _branch_target(op, BASE + off)
            if dest and WAV_ENTRY <= dest < self.start:
                return dest
        self.fail(f'No WAV destination for {name}')

    def pointer(self, addr):
        return struct.unpack_from('<Q', self.main, g._off(addr))[0]

    def test_entry_readback_rejects_damage(self):
        g.verify_entries(self.main, live=self.has_live)
        with self.assertRaises(ValueError):
            g.verify_entries(self.main, live=not self.has_live)
        with mmap.mmap(-1, len(self.main)) as buf:
            buf[:] = self.main

            def corrupt(pc, replacement=None):
                pos = g._off(pc)
                old = buf[pos:pos + 4]
                if replacement is None:
                    buf[pos] ^= 1
                else:
                    struct.pack_into('<I', buf, pos, replacement)
                try:
                    with self.subTest(pc=hex(pc)), self.assertRaises(ValueError):
                        g.verify_entries(buf, live=self.has_live)
                finally:
                    buf[pos:pos + 4] = old

            pc, _ = g.REPLAY['hook_api']
            corrupt(pc, _encode_b(pc, self.guards['hook_pcm']))
            corrupt(pc, _encode_b(pc, self.active_target('hook_api')))
            corrupt(self.start + 4)
            corrupt(self.guards['label'] + 4)
            corrupt(self.guards['hook_pcm'] + 28)
            corrupt(self.guards['stop_end'] + 16)
            corrupt(g.SUBMIT[1])
            corrupt(g.PREPARE)
            corrupt(g.PREPARE, g.PARENT_RETURN)
            corrupt(g.PARENT_RETURN)
            corrupt(g.REFRESH)
            corrupt(g.CALLS['m2_live_buffer_gate'][0])
            if self.has_live:
                corrupt(self.active_target('m2_live_buffer_gate') + 12)
            corrupt(TEXT_HEAD_VA)

    def test_io_stops_on_reprobe(self):
        from unicorn import UC_HOOK_CODE

        u, arm = self.u, self.arm
        calls = []
        native = {0x40863838: 'init', 0x40863860: 'open', 0x408638C0: 'create',
                  0x40863B38: 'read', 0x408639EC: 'write', 0x408638E8: 'close'}

        def interrupt(cpu, pc, size, opaque):
            operation = native[pc]
            calls.append(operation)
            handle = cpu.reg_read(self.regs[0])
            if operation in ('init', 'open', 'create'):
                cpu.mem_write(handle + 12, struct.pack('<I', 0xFFFFFFFF if operation == 'init' else 3))
            if operation == cut:
                cpu.mem_write(CTRL + 72, struct.pack('<I', 1))
            cpu.reg_write(self.regs[0], 0x4320080)
            cpu.reg_write(arm.UC_ARM64_REG_PC, cpu.reg_read(arm.UC_ARM64_REG_LR))

        for pc in native:
            self.addCleanup(u.hook_del, u.hook_add(UC_HOOK_CODE, interrupt, begin=pc, end=pc))

        def call(name):
            u.reg_write(arm.UC_ARM64_REG_SP, SP)
            u.reg_write(arm.UC_ARM64_REG_LR, STOP)
            for reg, value in zip(self.regs, (RAM + 0x300, RAM + 0x800, 288000, RAM + 0x600)):
                u.reg_write(reg, value)
            u.emu_start(self.symbols[name], STOP, count=10000)
            self.assertEqual(u.reg_read(arm.UC_ARM64_REG_PC), STOP)
            self.assertEqual(u.reg_read(arm.UC_ARM64_REG_SP), SP)
            return u.reg_read(self.regs[0])

        u.mem_write(RAM + 0x300, b'A:\x00')
        u.mem_write(CTRL, struct.pack('<III', *SAFE))
        cut = ''
        self.assertFalse(call('m2_io_begin'))
        for fn in ('m2_native_profile_read', 'm2_native_profile_write', 'm2_native_import'):
            self.assertTrue(call(fn))
        self.assertFalse(calls)
        for fn, cut, expected in (('m2_native_profile_read', 'open', ['init', 'open', 'close']),
                                  ('m2_native_profile_write', 'create', ['init', 'create', 'close']),
                                  ('m2_native_profile_write', 'init', ['init']),
                                  ('m2_native_import', 'open', ['init', 'open', 'close'])):
            with self.subTest(operation=fn, interruption=cut):
                calls.clear()
                u.mem_write(CTRL, struct.pack('<III', *ACTIVE))
                u.mem_write(CTRL + 72, bytes(4))
                u.mem_write(g.PROBED, struct.pack('<I', 0xFFFFFFFF))
                self.assertTrue(call('m2_io_begin'))
                self.assertFalse(call('m2_io_begin'))
                self.assertTrue(call(fn))
                self.assertEqual(calls, expected)
                self.assertFalse(call('m2_io_allowed'))
                # A successful probe of the replacement cannot revive old I/O.
                u.mem_write(g.PROBED, struct.pack('<I', 0xFFFFFFFE))
                self.assertFalse(call('m2_io_allowed'))
                call('m2_io_end')

    def test_audio_and_outer_text(self):
        entries = [(name, pc, pc + 4) for name, (pc, _) in g.REPLAY.items()]
        entries += [(name, pc, dest) for name, (pc, dest) in g.CALLS.items()]
        for name, pc, end in entries:
            if name not in self.guards:
                self.assertFalse(self.has_live)
                self.assertIn(name, ("m2_done_hook", "m2_live_buffer_gate"))
                continue
            with self.subTest(site=name):
                original = self.execute(pc, end, orig=True)
                for state in OFF:
                    fallback = self.buffer if name == 'm2_live_buffer_gate' else end
                    self.assertEqual(self.execute(pc, fallback, state), original)
                regs, _ = self.execute(pc, self.active_target(name), ACTIVE)
                self.assertEqual(regs[16:18], [16, 17])
                self.assertEqual(regs[30:], [pc + 4 if name in g.CALLS else STOP, SP, 0xB0000000])
        for name, (pc, _) in g.RETIRE.items():
            self.assertEqual(self.execute(pc, pc + 4), self.execute(pc, pc + 4, orig=True))

    def test_parent_prepares_first_type_construction(self):
        parent = self.pointer(g.PREPARE)
        self.assertEqual(parent, self.guards['prepare'])
        original = self.execute(g.PARENT_RETURN, STOP, orig=True)

        def run(state, expected):
            # The parent must not forward its context to the Type handler.
            self.assertEqual(self.execute(parent, STOP, state), original)
            actual = bytes(self.u.mem_read(g.HOLDER, 34))
            if expected == 5:
                self.assertEqual(actual, self.initial)
            else:
                rows, events, count, height, alternate = struct.unpack('<QQH6xH6xH', actual)
                self.assertEqual((count, height, alternate), (expected, 416, 416))
                self.assertGreater(events, BASE + len(self.stock))
                if count == 6:
                    self.assertGreater(rows, BASE + len(self.stock))
                    ids = [struct.unpack('<I', self.u.mem_read(rows + i * 44 + 24, 4))[0]
                           for i in range(count)]
                    self.assertEqual(ids, [*range(0x3AA5, 0x3AAA), 0x7E20])
            return actual

        for state in OFF:
            run(ACTIVE, 6)
            run(state, 5)
        initial = run(ACTIVE, 6)
        self.u.mem_write(g.PICKER + 12, struct.pack('<I', 1))
        self.u.mem_write(g.HOLDER, struct.pack('<Q', ENGINE))
        self.u.mem_write(g.HOLDER + 16, struct.pack('<H', 7))
        self.assertEqual(run(ACTIVE, 7)[:8], struct.pack('<Q', ENGINE))
        self.u.mem_write(CTRL + 72, struct.pack('<I', 0x80000000))
        run(ACTIVE, 5)
        self.u.mem_write(CTRL + 72, struct.pack('<I', 1))
        run(ACTIVE, 5)
        self.u.mem_write(g.PROBED, struct.pack('<I', 0xFFFFFFFE))
        self.assertEqual(run(ACTIVE, 6), initial)
        self.u.mem_write(CTRL + 52, struct.pack('<I', 512))
        run(ACTIVE, 5)

    def test_type_menu(self):
        self.assertEqual(self.initial, self.stock[g._off(g.HOLDER):g._off(g.HOLDER) + 34])
        refresh = self.pointer(g.REFRESH)
        for state in OFF:
            self.execute(refresh, 0x405A57F4, state)
            self.assertEqual(bytes(self.u.mem_read(g.HOLDER, 34)), self.initial)
        self.execute(refresh, self.active_target('refresh'), ACTIVE)
        _, events, count = struct.unpack('<QQH', self.u.mem_read(g.HOLDER, 18))
        self.assertGreater(events, BASE + len(self.stock))
        self.assertEqual(count, 6)
        scanned = struct.pack('<QQH', RAM + 0x9000, events, 26)
        self.u.mem_write(g.HOLDER, scanned)
        self.u.mem_write(g.PICKER + 12, struct.pack('<I', 20))
        self.execute(refresh, self.active_target('refresh'), ACTIVE)
        self.assertEqual(bytes(self.u.mem_read(g.HOLDER, 18)), scanned)
        self.u.mem_write(g.PICKER + 12, bytes(4))
        self.execute(refresh, self.active_target('refresh'), ACTIVE)
        self.assertEqual(struct.unpack('<H', self.u.mem_read(g.HOLDER + 16, 2))[0], 6)
        self.execute(refresh, 0x405A57F4)
        self.assertEqual(bytes(self.u.mem_read(g.HOLDER, 34)), self.initial)
        for slot in g.SUBMIT:
            submit = self.pointer(slot)
            self.execute(submit, self.active_target('submit'), ACTIVE)
            for index in range(26):
                self.u.mem_write(CTX + 0x32, struct.pack('<H', index // 2))
                self.u.mem_write(CTX + 0x58, struct.pack('<H', index - index // 2))
                if index < 5:
                    # Run the stock selector up to the native property setter.
                    regs, _ = self.execute(submit, 0x403EC39C)
                    self.assertEqual(regs[:2], [0x2006101, index])
                else:
                    self.execute(submit, STOP)

    def test_card_event_during_probe_read(self):
        from unicorn import UC_HOOK_MEM_READ

        def change_card(cpu, access, address, size, value, opaque):
            cpu.mem_write(CTRL + 72, struct.pack('<I', 1))

        handle = self.u.hook_add(UC_HOOK_MEM_READ, change_card, begin=g.PROBED, end=g.PROBED + 3)
        self.addCleanup(self.u.hook_del, handle)
        self.execute(self.pointer(g.REFRESH), 0x405A57F4, ACTIVE)
        self.assertEqual(bytes(self.u.mem_read(CTRL + 72, 4)), struct.pack('<I', 1))
        self.assertEqual(bytes(self.u.mem_read(g.HOLDER, 34)), self.initial)

    def test_probe_generation(self):
        refresh = self.pointer(g.REFRESH)
        self.u.mem_write(g.PROBED, bytes(4))  # Cold, before the first completed probe.
        self.execute(refresh, 0x405A57F4, ACTIVE)
        self.u.mem_write(g.PROBED, struct.pack('<I', 0xFFFFFFFF))
        self.execute(refresh, self.active_target('refresh'), ACTIVE)
        _, events, _ = struct.unpack('<QQH', self.u.mem_read(g.HOLDER, 18))
        scanned = struct.pack('<QQH', RAM + 0x9000, events, 26)
        self.u.mem_write(g.HOLDER, scanned)
        # The worker may already have consumed REPROBE but not yet finished.
        self.u.mem_write(CTRL + 72, struct.pack('<I', 1))
        self.execute(refresh, 0x405A57F4, ACTIVE)
        self.assertEqual(bytes(self.u.mem_read(g.HOLDER, 34)), self.initial)
        self.u.mem_write(g.PROBED, struct.pack('<I', 0xFFFFFFFE))
        self.u.mem_write(CTRL + 52, struct.pack('<I', 512))
        self.execute(refresh, 0x405A57F4, ACTIVE)
        self.u.mem_write(CTRL + 52, bytes(4))
        self.u.mem_write(g.HOLDER, scanned)
        self.execute(refresh, self.active_target('refresh'), ACTIVE)
        self.assertEqual(struct.unpack('<H', self.u.mem_read(g.HOLDER + 16, 2))[0], 6)
        self.u.mem_write(RAM + 16, b'x' * 12)
        self.execute(self.guards['label'], STOP, ACTIVE, label=0xC55)
        self.assertEqual(bytes(self.u.mem_read(RAM + 16, 12)), bytes(12))
        self.execute(self.guards['label'], self.active_target('label'), ACTIVE, label=0xC54)
        self.u.mem_write(g.PICKER + 6444, struct.pack('<I', 1))
        self.execute(self.guards['label'], self.active_target('label'), ACTIVE, label=0xC55)

    def test_text_chain_and_stale_labels(self):
        self.execute(TEXT_HEAD_VA, self.old_text)
        self.execute(self.guards['label'], self.active_target('label'), ACTIVE)
        for label in (0xC53, 0xC69, 0x1F50):
            self.execute(TEXT_HEAD_VA, self.old_text, label=label)
        for label in range(0xC54, 0xC69):
            self.u.mem_write(RAM + 16, b'x' * 12)
            self.execute(TEXT_HEAD_VA, STOP, label=label)
            self.assertEqual(bytes(self.u.mem_read(RAM + 16, 12)), bytes(12))

    def test_hot_switch_and_retirement(self):
        from unicorn import UC_HOOK_CODE

        u, arm = self.u, self.arm
        args, notice, desc, pcm = RAM + 0x300, RAM + 0x400, RAM + 0x500, RAM + 0x600
        events = []
        live = True

        def stub(cpu, pc, size, opaque):
            if pc == DONE + 4:
                events.append(cpu.reg_read(arm.UC_ARM64_REG_X0))
                sp = cpu.reg_read(arm.UC_ARM64_REG_SP)
                cpu.reg_write(arm.UC_ARM64_REG_LR, struct.unpack('<Q', cpu.mem_read(sp + 8, 8))[0])
                cpu.reg_write(arm.UC_ARM64_REG_SP, sp + 16)
            if pc in (self.post, 0x40E33838):
                events.append(pc)
            value = {self.runtime: ENGINE, self.wanted: int(live)}.get(pc, 1)
            cpu.reg_write(arm.UC_ARM64_REG_X0, value)
            cpu.reg_write(arm.UC_ARM64_REG_PC, cpu.reg_read(arm.UC_ARM64_REG_LR))

        pcs = [DONE + 4, 0x40E33838]
        if self.has_live:
            pcs.extend([self.runtime, self.wanted, self.post])
        for pc in pcs:
            self.addCleanup(u.hook_del, u.hook_add(UC_HOOK_CODE, stub, begin=pc, end=pc))

        def control(state):
            u.mem_write(CTRL, struct.pack('<III', *state))

        def call(name, *values, end=STOP):
            u.reg_write(arm.UC_ARM64_REG_SP, SP)
            u.reg_write(arm.UC_ARM64_REG_LR, STOP)
            for reg, value in zip(self.regs, values):
                u.reg_write(reg, value)
            u.emu_start(self.symbols.get(name, name), end, count=4000)
            self.assertEqual(u.reg_read(arm.UC_ARM64_REG_PC), end)
            self.assertEqual(u.reg_read(arm.UC_ARM64_REG_SP), SP)
            return u.reg_read(arm.UC_ARM64_REG_X0)

        def request(accepted):
            u.mem_write(args, struct.pack('<11Q', 1, 1, 0, DONE, 0, 0, 0, 0, 0x40E31308, accepted, 0))
            self.assertEqual(call('m2_api', args), 0)
            return struct.unpack('<Q', u.mem_read(args + 24, 8))[0]

        def word(offset):
            return struct.unpack('<I', u.mem_read(WAV_STATE + offset, 4))[0]

        control(ACTIVE)
        self.assertEqual(call('m2_bind_file', pcm, 288000, 1), 0)
        for during_send in ((False, True) if self.has_live else ()):
            self.assertEqual(request(1), DONE)
            if during_send:
                control(SAFE)
            call('m2_api_result', args)
            u.mem_write(notice, struct.pack('<II', 1, 0))
            call(DONE, ACCEPT, notice)
            # Exercise the real Live buffer function, stubbing only its RTOS post.
            u.mem_write(ENGINE + 0x5C18, struct.pack('<6I', 1, 1, 1, 0, 0, 2))
            u.mem_write(desc, struct.pack('<QIIIB', 0x1234, 4800, 1, 0, 0))
            call(0x40E35138, desc, end=0x40E3513C)
            self.assertEqual(events[-1], self.post)
            self.assertEqual(struct.unpack('<QI', u.mem_read(desc, 12)),
                             (0x1234, 4800) if during_send else (pcm, 262140))
            control(SAFE)
            call(DONE, COMPLETE, notice)
            control(ACTIVE)
            self.assertEqual([word(i) for i in (8, 12, 92, 1480, 1512, 1516)],
                             [0, 0, 0, 288000, 0, 0])

        live = False
        u.mem_write(notice, struct.pack('<II', 1, 0))
        callback = request(1)
        self.assertNotEqual(callback, DONE)
        call('m2_api_result', args)
        call(DONE, COMPLETE, notice)  # overdue Live reply cannot own this slot
        self.assertEqual(word(8), 1)
        control(SAFE)
        events.clear()
        for code in (ACCEPT, ACCEPT, COMPLETE, COMPLETE):
            call(callback, code, notice)
        self.assertEqual(events, [ACCEPT, COMPLETE])
        self.assertEqual(word(8), 0)
        # Slot zero is complete but cannot be reused while a deferred notice
        # remains registered. Only a worker return with idle outputs retires it.
        for pending, completed in ((1, 1), (0, 2)):
            u.mem_write(0xA038FEBB8, struct.pack('<Q', pending))
            call(0x40E34E8C, end=0x40E34E90)
            self.assertEqual(word(128), completed)
