# SPDX-License-Identifier: GPL-3.0-only
"""SAFE.FLAG guards and native notice retirement for the C3.11 card-WAV adapter."""
from __future__ import annotations

import hashlib
from pathlib import Path
import struct
import subprocess

from . import livefix
from .layout import PICKER, PROBED, STATE
from .relocate_wav import BASE, TEXT_HEAD_VA, WAV_ENTRY, WAV_LIMIT, _encode_b

# Only these non-PC-relative instructions are safe to replay out of line.
REPLAY = {
    'hook_api': (0x40E3133C, 0xF81C0FF8),
    'hook_pcm': (0x40D23C4C, 0xD10243FF),
    'hook_flags': (0x40F9C5CC, 0xD10103FF),
    'hook_terminal': (0x40F9CDA0, 0xF81E0FF4),
    'hook_fast_timer': (0x40F9CC64, 0xD28DF808),
    'hook_composite': (0x40F9CFA4, 0xF81F0FFE),
    'hook_cxx_stop': (0x40F9D00C, 0xD28E0129),
    'hook_notice_sync_end': (0x40E35420, 0xA9427BF3),
    'hook_notice_async_end': (0x40E35590, 0x320003E0),
    'm2_done_hook': (0x40F9D194, 0xA9BF7BF3),
}
CALLS = {
    'm2_live_buffer_gate': (0x40E35138, 0x40E33838),
    'mark2_outer_type_text': (0x405A5618, 0x403F2920),
}
RETIRE = {
    'start_end': (0x40E34E8C, 0x2A1503E0),
    'stop_end': (0x40E352F8, 0x320003E0),
}
SUBMIT = (0x43D9EE68, 0x43D9EE88, 0x43D9EF28)
PREPARE = 0xA028ED0B0  # Sound page callback 0, before the child widgets exist.
PARENT_RETURN = 0x405A551C
REFRESH = 0xA028ED100
HOLDER = 0xA028CB040


def _off(va):
    if 0xA02808000 <= va < 0xA02AB5000:
        return va - 0xA02808000 + 0x4B13000
    return va - BASE


def _compile(work: Path, llvm: Path, addr: int, asm: list[str], bindings: dict, live: bool):
    code = Path(__file__).with_suffix('.S').read_text(encoding='utf-8')
    (work / 'safe.S').write_text(code + '\n'.join(asm) + '\n', encoding='utf-8')
    layout = ''.join(f'{name} = {value:#x};\n' for name, value in bindings.items())
    layout += f'SECTIONS {{ . = {addr:#x}; .text : {{ *(.text*) }} }}\n'
    (work / 'safe.ld').write_text(layout, encoding='utf-8')

    def run(name, *args):
        tool = llvm / name
        if tool.with_suffix('.exe').is_file():
            tool = tool.with_suffix('.exe')
        return subprocess.check_output([str(tool), *args], cwd=work, text=True)

    root = Path(__file__).resolve().parents[2]
    run('clang', '--target=aarch64-none-elf', '-ffreestanding', '-DZ8_CARD_WAV=1',
        f'-DWAV_HAS_LIVE={int(live)}', '-I', str(root / 'core/include'),
        '-I', str(root / 'modules/live-photo/src'), '-fsyntax-only',
        str(Path(__file__).resolve().with_name('abi.c')))
    run('clang', '--target=aarch64-none-elf', '-c', 'safe.S', '-o', 'safe.o')
    run('ld.lld', '--build-id=none', '-e', 'guard_refresh', '-T', 'safe.ld', 'safe.o', '-o', 'safe.elf')
    run('llvm-objcopy', '-O', 'binary', '--only-section=.text', 'safe.elf', 'safe.bin')
    syms = {v[2]: int(v[0], 16) for line in run('llvm-nm', 'safe.elf').splitlines()
            if len(v := line.split()) == 3}
    return (work / 'safe.bin').read_bytes(), syms


def install(eg: bytearray, stock: bytes, symbols: dict, previous_text: int,
            work: Path, llvm: Path, live: dict[str, int] | None) -> dict:
    """Check stock and upstream anchors before redirecting any site."""
    start = BASE + len(eg) - 15  # 13-byte identity followed by the EG CRC
    rx_end = (start + 4095) & ~4095
    if start <= WAV_ENTRY or start % 4:
        raise ValueError('Unaligned card-WAV guard start')

    def check(buf, pc, fmt, *values):
        if struct.unpack_from('<' + fmt, buf, _off(pc)) != values:
            raise ValueError(f'Unexpected WAV guard preimage at {pc:#x}')

    check(eg, 0xA02AAB050, 'IIQQQ', 2, 15, WAV_ENTRY, rx_end, WAV_ENTRY)
    rows, events = struct.unpack_from('<QQ', eg, _off(HOLDER))
    if not BASE + len(stock) <= rows < events < WAV_ENTRY:
        raise ValueError('Unexpected WAV menu table address')
    control = 0xA1171B090
    bindings = dict(wav_rows=rows, wav_events=events, ctrl_base=control, ctrl_phase=control + 4,
                    ctrl_epoch=control + 72, ctrl_dirty=control + 52, wav_probed=PROBED,
                    wav_used=STATE + 92, wav_selected_epoch=STATE + 1524, wav_selected=STATE + 1476,
                    picker_epoch=PICKER + 6444, picker_count=PICKER + 12)
    asm, patches = [], []

    def bind(name, symbol, original, sites, kind):
        active = symbols.get(symbol, 0)
        if not WAV_ENTRY <= active < start or active % 4:
            raise ValueError(f'Invalid card-WAV target {symbol}')
        bindings['wav_' + name] = active
        bindings['original_' + name] = original
        for pc in sites:
            if kind == 'ptr':
                check(stock, pc, 'Q', original)
                check(eg, pc, 'Q', active)
            else:
                check(eg, pc, 'I', _encode_b(pc, active, kind == 'bl'))
            patches.append((pc, name, kind))

    for name, (pc, word) in REPLAY.items():
        if live is None and pc == livefix.DONE_VA:
            continue
        check(stock, pc, 'I', word)
        bind(name, name, pc + 4, (pc,), 'b')
        asm.append(f'replay {name}, {word:#x}, {int(name.startswith("hook_notice_"))}')
    retire = symbols.get('m2_notice_retired', 0)
    if not WAV_ENTRY <= retire < start or retire % 4:
        raise ValueError('Invalid WAV registration retirement target')
    bindings['retire_notice'] = retire
    for name, (pc, word) in RETIRE.items():
        for img in (stock, eg):
            check(img, pc, 'I', word)
        bindings['original_' + name] = pc + 4
        patches.append((pc, name, 'b'))
        asm.append(f'finish_notice {name}, {word:#x}')
    for name, (pc, native) in CALLS.items():
        if live is None and pc == livefix.LIVE_BUFFER_SITE:
            continue
        check(stock, pc, 'I', _encode_b(pc, native, True))
        bind(name, name, native, (pc,), 'bl')
        if name == 'm2_live_buffer_gate':
            # Preserve the pre-WAV dispatcher for a Live START already in
            # flight. It falls back to stock itself when it does not own TX.
            bindings['original_' + name] = live['live_shutter_buffer']
        asm.append(f'redirect {name}')
    bind('label', 'mark2_discovery_label', previous_text, (TEXT_HEAD_VA,), 'b')
    bind('submit', 'mark2_discovery_submit', 0x405A5878, SUBMIT, 'ptr')
    bind('refresh', 'mark2_sound_refresh', 0x405A57F4, (REFRESH,), 'ptr')
    # This parent-only slot is still stock after the external builder. Its
    # context is not a Type context. Always return through the original stub.
    for image in (stock, eg):
        check(image, PREPARE, 'Q', PARENT_RETURN)
        check(image, PARENT_RETURN, 'I', 0xD65F03C0)
    bindings['original_prepare'] = PARENT_RETURN
    patches.append((PREPARE, 'prepare', 'ptr'))
    for offset, fmt, native, active in ((0, 'QQH', (0x43D64D94, 0x43D64E70, 5),
                                        (rows, events, 6)), (24, 'H', (480,), (416,)),
                                       (32, 'H', (480,), (416,))):
        check(stock, HOLDER + offset, fmt, *native)
        check(eg, HOLDER + offset, fmt, *active)
    code, linked = _compile(work, llvm, start, asm, bindings, live is not None)
    end = start + len(code)
    new_end = (end + 4095) & ~4095
    if end + 13 > WAV_LIMIT or new_end > WAV_LIMIT or WAV_LIMIT != WAV_ENTRY + 6 * 4096:
        raise ValueError('WAV guards exceed six RX pages')
    guards = {name: linked['guard_' + name] for _, name, _ in patches}
    if any(not start <= va < start + len(code) or va % 4 for va in guards.values()):
        raise ValueError('Unexpected WAV guard address')
    # Check both destinations, including the non-WAV path. The ledger
    # additionally chains shared gates to this build's previous handlers.
    jumps = {}
    for name in guards:
        upper = min((va for va in guards.values() if va > guards[name]), default=end)
        for prefix in ('original_', 'wav_'):
            key = prefix + name
            if key not in bindings:
                continue
            at = linked['jump_' + key]
            if not guards[name] <= at < upper or at % 4:
                raise ValueError(f'Invalid WAV continuation {key}')
            if struct.unpack_from('<I', code, at - start)[0] != _encode_b(at, bindings[key]):
                raise ValueError(f'Incorrect WAV continuation {key}')
            jumps[key] = at
    for pc, name, kind in patches:
        if kind == 'ptr':
            struct.pack_into('<Q', eg, _off(pc), guards[name])
        else:
            struct.pack_into('<I', eg, _off(pc), _encode_b(pc, guards[name], kind == 'bl'))
    for offset, n in ((0, 18), (24, 2), (32, 2)):
        pos = _off(HOLDER) + offset
        eg[pos:pos + n] = stock[pos:pos + n]
    struct.pack_into('<Q', eg, _off(0xA02AAB050) + 16, new_end)
    eg[-15:-15] = code
    exports = ('m2_bind_file', 'm2_api', 'm2_api_result', 'm2_pcm', 'm2_import',
               'm2_notice_retired', 'm2_io_begin', 'm2_io_allowed', 'm2_io_end',
               'm2_restore_for_audio', 'mark2_discovery_submit', 'm2_native_import',
               'm2_native_profile_read', 'm2_native_profile_write')
    symbols.update({'guard_' + k: v for k, v in guards.items()})
    return {'safe_entry_guards': {name: hex(va) for name, va in guards.items()},
            'safe_sites': len(patches), 'safe_jumps': jumps,
            'safe_guard_sha256': hashlib.sha256(code).hexdigest(),
            'wav_symbols': {name: hex(symbols[name]) for name in exports},
            'safe_guard_bytes': len(code), 'wav_rx_end': hex(new_end),
            'wav_executable_bytes': start + len(code) - WAV_ENTRY}


# Exact assembly template, including the literal pool. Only *external*
# B/BL displacements vary with the link map. The two variants differ by
# the optional Live prologue replay and buffer redirection. A guard change
# requires explicit review of this signature and the behavior tests.
_LEGACY_TEMPLATES = {
    False: (1080, '24080996b88ad2dc9381d25716bca4cb6c7a0182be9943ae375ed2688eb214ac'),
    True: (1144, '8d724722b304988fb017b8476be493e51052d5409718c6404a9a4d26e0bf9ea7'),
}
_TEMPLATES = {
    False: (1144, '074d2bdee06898e9179393055e0fa5e1aae273e7d0231857af220848366764e2'),
    True: (1200, '62fd0b6d79fe29ae296c1e5837f36183228c236a0da0bbbc4d896101ab448f96'),
}


def verify_entries(image, *, live: bool, allow_legacy: bool = False) -> None:
    """Check guard entries and continuations directly from MAIN, without a manifest."""
    from core.pipeline.ownership import WriteLedger
    from .relocate_wav import WAV_TABLES, _branch_target, check_live_disabled

    parent, = struct.unpack_from('<Q', image, _off(PREPARE))
    # Only the readback path can accept the earlier exact template. A new
    # build always has to prove that the parent callback was installed.
    legacy = allow_legacy and parent == PARENT_RETURN
    size, expected_hash = (_LEGACY_TEMPLATES if legacy else _TEMPLATES)[live]
    end = BASE + len(image) - 13
    start = end - size
    if not WAV_ENTRY < start < end <= WAV_LIMIT - 13 or start % 4:
        raise ValueError('Invalid card-WAV guard extent')
    if not live:
        check_live_disabled(image)

    def word(pc):
        return struct.unpack_from('<I', image, _off(pc))[0]

    def expect(pc, value):
        if word(pc) != value:
            raise ValueError(f'Unexpected card-WAV branch at {pc:#x}')

    # The linker emits menu, replay, retirement and call guards in this order.
    # The parent guard has one native exit. All other entries have two exits.
    expect(PARENT_RETURN, 0xD65F03C0)
    replay = {k: v for k, v in REPLAY.items() if live or v[0] != livefix.DONE_VA}
    calls = {k: v for k, v in CALLS.items() if live or v[0] != livefix.LIVE_BUFFER_SITE}
    names = ['refresh', 'submit', 'label', *replay, *RETIRE, *calls]
    code = bytearray(image[-13-size:-13])
    entries, exits = [], []
    for pos in range(0, size, 4):
        op, = struct.unpack_from('<I', code, pos)
        if op in (0xA9B67BF0, 0xA9BF7BF0):  # stp x16,x30,[sp,#-160/-16]!
            entries.append(start + pos)
        target = _branch_target(op, start + pos)
        if target is None or start <= target < end:
            continue
        exits.append(target)
        struct.pack_into('<I', code, pos, op & 0xFC000000)
    if not legacy:
        if not entries or parent != entries.pop(0) or not exits or exits.pop(0) != PARENT_RETURN:
            raise ValueError('Incorrect card-WAV sound page preparation')
    if (len(entries) != len(names) or len(exits) != 2 * len(names)
            or hashlib.sha256(code).hexdigest() != expected_hash):
        raise ValueError('Incorrect card-WAV guard template')
    guards = dict(zip(names, entries))
    active = dict(zip(names, exits[::2]))
    native = dict(zip(names, exits[1::2]))
    if (any(not WAV_ENTRY <= va < start for va in active.values())
            or active['start_end'] != active['stop_end']
            or len(set(active.values())) != len(names) - 1):
        raise ValueError('Invalid WAV handler or retirement target')
    for name, (pc, _) in {**replay, **RETIRE}.items():
        expect(pc, _encode_b(pc, guards[name]))
        if native[name] != pc + 4:
            raise ValueError(f'Incorrect card-WAV replay return at {pc:#x}')
    for name, (pc, fallback) in calls.items():
        expect(pc, _encode_b(pc, guards[name], True))
        if name == 'm2_live_buffer_gate':
            addr = active[name]
            if (not BASE <= native[name] < WAV_TABLES or addr + 24 > start
                    or word(addr) != 0xA9BF7BE0 or word(addr + 8) != 0xA8C17BE0
                    or word(addr + 4) >> 26 != 0x25
                    or not WAV_ENTRY <= _branch_target(word(addr + 4), addr + 4) < start
                    or WriteLedger._tail_target(image[addr + 12 - BASE:addr + 24 - BASE]) != native[name]):
                raise ValueError('Incorrect WAV Live buffer continuation')
        elif native[name] != fallback:
            raise ValueError(f'Incorrect WAV call fallback at {pc:#x}')
    for slot in (*SUBMIT, REFRESH):
        name = 'refresh' if slot == REFRESH else 'submit'
        if struct.unpack_from('<Q', image, _off(slot))[0] != guards[name]:
            raise ValueError(f'Incorrect card-WAV {name} pointer at {slot:#x}')
    if native['refresh'] != 0x405A57F4 or native['submit'] != 0x405A5878:
        raise ValueError('Incorrect card-WAV menu fallback')
    prior = native['label']
    if not BASE <= prior < WAV_TABLES or not any(
            word(pc) == _encode_b(pc, prior) for pc in range(active['label'], min(start, active['label'] + 64), 4)):
        raise ValueError('Incorrect card-WAV text continuation')
    label = guards['label']
    expect(TEXT_HEAD_VA, _encode_b(TEXT_HEAD_VA, label))
