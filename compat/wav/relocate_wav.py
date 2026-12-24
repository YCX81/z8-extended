#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""External adapter for PIPA12344/z8-card-wav (card CUSTOM_SOUND WAV shutter).

Reads an unmodified external checkout of the upstream card-WAV project at
build time (``--with-wav <path>``): the upstream builder compiles the V36
mark2 "Sound WAV" stack and extends the EG module.  This adapter only handles
the z8-extended-specific text chain: the stock menu-text instruction at
0x4032E130 is restored for the upstream preimage check, then the card-WAV
non-WAV label branch is retargeted to the build's current menu-text handler
(z8-extended live_ui_menu_text, or an existing SPAF gate).

It also packs/unpacks the grown EG module (the card-WAV payload appends
0x44F6C000.. to the 81,807,709-byte MAIN), because core/package's fixed-size
Z8Package cannot carry it.
"""
from __future__ import annotations

import binascii
import hashlib
import shutil
import struct
import sys
import tempfile
from pathlib import Path

BASE = 0x40160000
TEXT_HEAD_VA = 0x4032E130
TEXT_RESUME_VA = 0x4032E134
EG_NAME = 'eg2070_0471p3.bi'
OUTER_FIELD = None  # filled lazily from core.package


def _sha(b: bytes | bytearray) -> str:
    return hashlib.sha256(bytes(b)).hexdigest()


def _u32(buf: bytes | bytearray, off: int) -> int:
    return struct.unpack_from('<I', buf, off)[0]


def _branch_target(word: int, pc: int) -> int | None:
    if (word >> 26) not in (0x05, 0x25):
        return None
    imm = word & 0x03FFFFFF
    if imm & 0x02000000:
        imm -= 0x04000000
    return pc + imm * 4


def _encode_b(pc: int, target: int, link: bool = False) -> int:
    delta = target - pc
    if delta % 4 or not -(1 << 27) <= delta < (1 << 27):
        raise ValueError(f'branch out of range: {pc:#x} -> {target:#x}')
    return (0x94000000 if link else 0x14000000) | ((delta >> 2) & 0x03FFFFFF)


def apply_wav(main: bytes | bytearray, stock_eg: bytes, repo: Path, llvm_bin: str,
              live_fix: bool = True) -> tuple[bytes, dict]:
    """Run the external card-WAV builder on ``main`` and re-chain menu text.

    ``live_fix`` overlays the z8x Live Photo audio-source fix on a temporary
    copy of the external checkout (the checkout itself is never modified).
    Returns (grown_eg_with_crc, report).  ``main`` must be the current
    z8-extended MAIN (with its 0x4032E130 text hook installed).
    """
    stock_main = stock_eg[:-2]
    live_handler = _branch_target(_u32(main, TEXT_HEAD_VA - BASE), TEXT_HEAD_VA)
    if live_handler is None:
        raise SystemExit('0x4032E130 is not a branch in this build')

    base = bytearray(main)
    base[TEXT_HEAD_VA - BASE:TEXT_HEAD_VA - BASE + 4] = \
        stock_main[TEXT_HEAD_VA - BASE:TEXT_HEAD_VA - BASE + 4]
    base_eg = bytes(base) + binascii.crc_hqx(bytes(base), 0).to_bytes(2, 'big')

    work = Path(tempfile.mkdtemp(prefix='z8x-wav-'))
    build_repo = repo
    try:
        if live_fix:
            from . import livefix
            build_repo = work / 'cardwav-src'
            shutil.copytree(repo, build_repo,
                            ignore=shutil.ignore_patterns('.git', '__pycache__', '*.pyc'))
            livefix.patch_source(build_repo)
        for name in list(sys.modules):
            if name == 'z8cardwav' or name.startswith('z8cardwav.'):
                del sys.modules[name]
        if str(build_repo) in sys.path:
            sys.path.remove(str(build_repo))
        sys.path.insert(0, str(build_repo))
        from z8cardwav import stack  # type: ignore  # external checkout
        keep = work / 'build'
        eg_out, report = stack.stack(stock_eg, base_eg, llvm=llvm_bin, keep=str(keep))
        # find the non-WAV label replay branch (after the disabled label word)
        symbols = {}
        for line in (keep / 'symbols.txt').read_text(encoding='utf-8').splitlines():
            parts = line.split()
            if len(parts) == 3:
                symbols[parts[2]] = int(parts[0], 16)
        label = symbols.get('mark2_discovery_label')
        if not label:
            raise SystemExit('card-WAV mark2_discovery_label missing')
        eg = bytearray(eg_out)
        patched = None
        for off in range(label - BASE, label - BASE + 0x40, 4):
            word = _u32(eg, off)
            if (word >> 26) == 0x05 and _branch_target(word, BASE + off) == TEXT_RESUME_VA:
                eg[off:off + 4] = struct.pack('<I', _encode_b(BASE + off, live_handler))
                patched = BASE + off
                break
        if patched is None:
            raise SystemExit('card-WAV label replay branch not found')

        # identity tail: upstream builder appends the base EG's identity
        expected_tail = base_eg[-2 - 13:-2]
        if bytes(eg[-2 - 13:-2]) != expected_tail:
            raise SystemExit('card-WAV identity tail mismatch')
        report = dict(report or {})
        if live_fix:
            report.update(livefix.apply_main_hooks(eg, symbols))
        report.update({
            'z8x_text_head_restored': True,
            'z8x_text_chain_target': hex(live_handler),
            'z8x_chain_branch_va': hex(patched),
            'eg_before_bytes': len(main) + 2,
            'eg_after_bytes': len(eg),
            'live_fix_enabled': bool(live_fix),
        })
        return bytes(eg), report
    finally:
        if str(build_repo) != str(repo) and str(build_repo) in sys.path:
            sys.path.remove(str(build_repo))
        shutil.rmtree(work, ignore_errors=True)


def stamp_grown_build_id(main_img: bytearray) -> int:
    """Recompute z8x Bootguard build id on a grown (card-WAV) MAIN."""
    from core.package.z8_package import BUILD_ID_OFF  # type: ignore
    h = hashlib.sha256()
    mv = memoryview(main_img)
    h.update(mv[:BUILD_ID_OFF])
    h.update(b'\x00\x00\x00\x00')
    h.update(mv[BUILD_ID_OFF + 4:])
    bid = struct.unpack_from('<I', h.digest(), 0)[0] | 0x01000000
    struct.pack_into('<I', main_img, BUILD_ID_OFF, bid)
    return bid


def pack_grown(base_pkg, eg: bytes, eg_name: str) -> bytes:
    """Pack a grown EG (any length >= 81,807,711) into a Z_8 package."""
    from core.package.z8_package import AUTH_APPEND, OUTER_FIELD as FIELD, xor_transform  # type: ignore
    if binascii.crc_hqx(eg, 0) != 0:
        raise SystemExit('grown EG CRC-16 is not zero')
    if len(eg) < len(base_pkg.eg):
        raise SystemExit('unexpected grown EG length')
    body = bytearray(base_pkg.body[:208])
    eg_idx = next(i for i, m in enumerate(base_pkg.modules) if m.name.startswith('eg2070_'))
    for i, m in enumerate(base_pkg.modules):
        data = eg if i == eg_idx else base_pkg.body[m.offset:m.offset + m.size]
        label = eg_name if i == eg_idx else m.name
        struct.pack_into('>16s4I', body, 48 + i * 32,
                         label.encode('ascii').ljust(16, b'\0'),
                         len(body), len(data), 0, 0)
        body.extend(data)
    body.extend(binascii.crc_hqx(body, 0).to_bytes(2, 'big'))
    body.extend(bytes(14))
    return hashlib.sha1(body + AUTH_APPEND).digest() + FIELD + xor_transform(bytes(body), base_pkg.tables)


def read_grown(base_pkg, packet: bytes, eg_name: str) -> bytes:
    """Independent check of a grown-EG package; returns the EG module."""
    from core.package.z8_package import AUTH_APPEND, OUTER_FIELD as FIELD, xor_transform  # type: ignore
    if packet[20:32] != FIELD:
        raise SystemExit('outer package field differs')
    body = xor_transform(packet[32:], base_pkg.tables)
    if body[:32] != b' ' * 32:
        raise SystemExit('package header differs')
    at = 208
    eg = None
    for i, m in enumerate(base_pkg.modules):
        label, start, size, r0, r1 = struct.unpack_from('>16s4I', body, 48 + i * 32)
        name = label.rstrip(b'\0').decode('ascii')
        if (start, r0, r1) != (at, 0, 0):
            raise SystemExit('module layout differs')
        data = body[start:start + size]
        if binascii.crc_hqx(data, 0) != 0:
            raise SystemExit('module CRC mismatch')
        if i == 2:
            if name != eg_name:
                raise SystemExit('EG name differs')
            eg = data
        elif name != m.name or data != base_pkg.body[m.offset:m.offset + m.size]:
            raise SystemExit('non-EG module changed')
        at = start + size
    if at + 16 != len(body) or eg is None:
        raise SystemExit('package length differs')
    if body[-14:] != bytes(14) or binascii.crc_hqx(body[:-14], 0) != 0:
        raise SystemExit('package CRC mismatch')
    if hashlib.sha1(body + AUTH_APPEND).digest() != packet[:20]:
        raise SystemExit('package SHA-1 mismatch')
    return eg
