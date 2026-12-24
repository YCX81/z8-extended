#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Compose SPAF + card WAV (or either one) onto a Z8EX D9 package.

This is the source form of the D9 04.71.d9 -> SPAF+WAV port.  It reads the
unmodified external South-Bridge single-point-AF and PIPA12344/z8-card-wav
checkouts at build time; neither upstream project nor any firmware is vendored.

Addresses used by the D9 composition (see profile.py):
  - default SPAF bank 0x40ADD000..0x40AE0000 is occupied by D9 usb-diag hil_lab
    (0x40ADD000..0x40AE6000), so SPAF is relocated to the 12 KiB executable
    code-region bank 0x409AA000..0x409AD000 (core 0x409AA000, arena
    0x409AB000, chain shim 0x409ACDD0, gates
    0x409ACE00/0x409ACE70/0x409ACF00).  An earlier build at
    0x41324000..0x41327000 failed because relocate_spaf did not re-encode
    external PC-relative calls after moving the units; _relocate_unit now
    re-encodes every B/BL/B.cond/ADR/ADRP against the new PC;
  - card-WAV appends its adapter at 0x44F6C000 and grows the EG from
    81,807,711 to 81,856,247 bytes;
  - the SPAF text hook chains to the D9 live menu-text handler (normally
    0x401ED66C, decoded dynamically from 0x4032E130);
  - SPAF title message id 3137/0x0C41 is moved to 0x0FAD.
"""
from __future__ import annotations

import argparse
import binascii
import hashlib
import json
import os
import shutil
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parents[1]
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from compat.d9 import profile  # noqa: E402
from compat.spaf import relocate_spaf  # noqa: E402
from compat.wav import relocate_wav  # noqa: E402
from core.package.z8_package import (  # noqa: E402
    BUILD_ID_OFF,
    CODE_VERSION_OFF,
    RUNTIME_ID_OFF,
    TRAILER_ID_OFF,
    Z8Package,
    encode_public_version_words,
    stamp_identity,
)


def sha256(data: bytes | bytearray) -> str:
    return hashlib.sha256(bytes(data)).hexdigest()


def _default_llvm_bin() -> str:
    env = os.environ.get('Z8_LLVM_BIN', '').strip()
    if env:
        return env
    for name in ('clang-21', 'clang'):
        found = shutil.which(name)
        if found:
            return str(Path(found).resolve().parent)
    return ''


def _stamp_grown(main: bytearray, version: str, tag: str) -> int:
    ident = f'{version}.{tag}'.encode('ascii')
    main[CODE_VERSION_OFF:CODE_VERSION_OFF + 12] = encode_public_version_words(version)
    main[RUNTIME_ID_OFF:RUNTIME_ID_OFF + 8] = ident
    main[TRAILER_ID_OFF:TRAILER_ID_OFF + 8] = ident
    main[len(main) - 9:len(main) - 1] = ident
    h = hashlib.sha256()
    mv = memoryview(main)
    h.update(mv[:BUILD_ID_OFF])
    h.update(b'\x00\x00\x00\x00')
    h.update(mv[BUILD_ID_OFF + 4:])
    bid = struct.unpack_from('<I', h.digest(), 0)[0] | 0x01000000
    struct.pack_into('<I', main, BUILD_ID_OFF, bid)
    return bid


def _make_patch(base_main: bytes, target_main: bytes, name: str) -> dict:
    if len(target_main) < len(base_main):
        raise ValueError('target MAIN is shorter than base MAIN')
    spans = []
    i = 0
    n = len(base_main)
    while i < n:
        if base_main[i] != target_main[i]:
            start = i
            while i < n and base_main[i] != target_main[i]:
                i += 1
            spans.append({
                'offset': start,
                'length': i - start,
                'old': base_main[start:i].hex(),
                'new': target_main[start:i].hex(),
            })
        else:
            i += 1
    return {
        'schema': 'd6-feature-diff/v1',
        'name': name,
        'base_main_sha256': sha256(base_main),
        'target_main_sha256': sha256(target_main),
        'base_len': len(base_main),
        'target_len': len(target_main),
        'span_count': len(spans),
        'spans': spans,
        'append_hex': target_main[n:].hex(),
    }


def compose(base_pkg: Z8Package, stock_pkg: Z8Package, *,
            spaf_repo: Path | None,
            wav_repo: Path | None,
            llvm_bin: str,
            version: str,
            tag: str,
            spaf_bank: tuple[int, int] = (profile.D9_SPAF_BANK_LO, profile.D9_SPAF_BANK_HI),
            apply_spaf: bool = True,
            apply_wav: bool = True) -> tuple[bytes, bytes, dict]:
    """Return (packet, final_main, report)."""
    base_main = base_pkg.main
    if apply_wav:
        if wav_repo is None:
            raise ValueError('apply_wav requires --with-wav')
        if not llvm_bin:
            raise ValueError('apply_wav requires --llvm-bin or Z8_LLVM_BIN')
        eg_grown, wav_report = relocate_wav.apply_wav(
            bytearray(base_main), stock_pkg.eg, wav_repo, llvm_bin)
        main = bytearray(eg_grown[:-2])
        grown = True
    else:
        wav_report = None
        main = bytearray(base_main)
        grown = False

    spaf_report = None
    if apply_spaf:
        if spaf_repo is None:
            raise ValueError('apply_spaf requires --with-spaf')
        lo, hi = spaf_bank
        # Any explicitly requested bank is permitted, but it must not overlap
        # D9's known usb-diag hil_lab bank or the normal spaf_core bank.
        for busy_lo, busy_hi, busy_name in (
            (profile.D9_USB_DIAG_HIL_LAB_LO, profile.D9_USB_DIAG_HIL_LAB_HI, 'usb-diag hil_lab'),
            (relocate_spaf.BANK_LO, relocate_spaf.BANK_HI, 'spaf_core'),
        ):
            if lo < busy_hi and busy_lo < hi:
                raise ValueError(f'SPAF bank {lo:#x}..{hi:#x} overlaps D9 {busy_name}')
        spaf_report = relocate_spaf.apply_spaf(
            main, stock_pkg.main, spaf_repo, bank_lo=lo, bank_hi=hi)
        from core.pipeline.builder import scan_physical_aliases_dual
        alias = scan_physical_aliases_dual(bytes(main), [('spaf_d9', lo, hi)])
        if alias['total_hits']:
            raise ValueError(f'SPAF bank physical-alias hits: {alias["literal_hits"][:4]} '
                             f'{alias["movz_movk_hits"][:4]}')
        spaf_report['alias_hits'] = 0

    if grown:
        build_id = _stamp_grown(main, version, tag)
        eg_final = bytes(main) + binascii.crc_hqx(bytes(main), 0).to_bytes(2, 'big')
        eg_name = f"eg2070_{version.replace('.', '')}{tag}.bi"
        packet = relocate_wav.pack_grown(base_pkg, eg_final, eg_name)
        if relocate_wav.read_grown(base_pkg, packet, eg_name) != eg_final:
            raise ValueError('grown EG readback mismatch')
    else:
        build_id = stamp_identity(main, version, tag)
        eg_name = f"eg2070_{version.replace('.', '')}{tag}.bi"
        packet, _ = base_pkg.replace_main(bytes(main), eg_name)
        eg_final = None

    ident = f'{version}.{tag}'
    if bytes(main[RUNTIME_ID_OFF:RUNTIME_ID_OFF + 8]) != ident.encode():
        raise ValueError('runtime identity verification failed')
    if bytes(main[TRAILER_ID_OFF:TRAILER_ID_OFF + 8]) != ident.encode():
        raise ValueError('trailer identity verification failed')
    if grown and bytes(main[-9:-1]) != ident.encode():
        raise ValueError('end identity verification failed')

    report = {
        'base': {
            'package_sha256': profile.D9_BASE_PACKAGE_SHA256,
            'main_sha256': sha256(base_main),
            'identity': profile.D9_BASE_IDENTITY,
        },
        'output': {
            'identity': ident,
            'package_filename': f"Z_8_{version.replace('.', '')}.bin",
            'package_sha256': sha256(packet),
            'package_bytes': len(packet),
            'eg_name': eg_name,
            'eg_bytes': len(eg_final) if eg_final is not None else None,
            'main_sha256': sha256(main),
            'main_bytes': len(main),
            'build_id': hex(build_id),
        },
        'spaf': spaf_report,
        'spaf_bank': {
            'lo': hex(spaf_bank[0]),
            'hi': hex(spaf_bank[1]),
            'core_va': hex(spaf_bank[0]),
            'arena_va': hex(spaf_bank[0] + 0x1000),
            'chain_shim': hex(spaf_bank[1] - 0x230),
            'gate_text': hex(spaf_bank[1] - 0x200),
            'gate_s1': hex(spaf_bank[1] - 0x190),
            'gate_s2': hex(spaf_bank[1] - 0x100),
        } if apply_spaf else None,
        'card_wav': wav_report,
        'relocated_addresses': {
            'spaf_core': hex(profile.D9_SPAF_CORE_VA),
            'spaf_arena': hex(profile.D9_SPAF_ARENA_VA),
            'spaf_default_bank_occupied_by': 'usb-diag hil_lab',
            'spaf_default_bank': f'0x{profile.D9_USB_DIAG_HIL_LAB_LO:08x}..0x{profile.D9_USB_DIAG_HIL_LAB_HI:08x}',
            'spaf_bank': f'0x{profile.D9_SPAF_BANK_LO:08x}..0x{profile.D9_SPAF_BANK_HI:08x}',
            'spaf_title_id': f'0x{profile.SPAF_TITLE_ID_OLD:04x}->0x{profile.SPAF_TITLE_ID_NEW:04x}',
            'spaf_text_hook': f'0x{profile.SPAF_TEXT_HOOK_VA:08x}',
            'spaf_live_text_handler': f'0x{profile.D9_TEXT_HANDLER_VA:08x}',
            'wav_append_va': f'0x{profile.D9_WAV_APPEND_VA:08x}',
            'wav_label_va': f'0x{profile.D9_WAV_LABEL_VA:08x}',
        },
    }
    return packet, bytes(main), report


def main() -> int:
    ap = argparse.ArgumentParser(description='Compose SPAF + card WAV onto a Z8EX D9 package')
    ap.add_argument('--base', required=True, type=Path, help='D9 original Z_8_0471.bin package')
    ap.add_argument('--stock', required=True, type=Path, help='official Z_8_0311.bin')
    ap.add_argument('--with-spaf', type=Path, default=None,
                    help='unmodified South-Bridge/z8-single-point-subject-detection checkout')
    ap.add_argument('--with-wav', type=Path, default=None,
                    help='unmodified PIPA12344/z8-card-wav checkout')
    ap.add_argument('--no-spaf', action='store_true')
    ap.add_argument('--no-wav', action='store_true')
    ap.add_argument('--version', default='04.52')
    ap.add_argument('--tag', default='d9')
    ap.add_argument('--llvm-bin', default=None,
                    help='LLVM bin directory (needed with --with-wav; default Z8_LLVM_BIN or clang on PATH)')
    ap.add_argument('--spaf-bank-lo', type=lambda s: int(s, 0), default=profile.D9_SPAF_BANK_LO,
                    help=f'SPAF relocated bank low address (default D9: {profile.D9_SPAF_BANK_LO:#x})')
    ap.add_argument('--spaf-bank-hi', type=lambda s: int(s, 0), default=profile.D9_SPAF_BANK_HI,
                    help=f'SPAF relocated bank high address (default D9: {profile.D9_SPAF_BANK_HI:#x})')
    ap.add_argument('--output-dir', required=True, type=Path)
    ap.add_argument('--patch-json', type=Path, default=None,
                    help='optional precomputed D9-feature-diff/v1 patch output for packaging tools')
    args = ap.parse_args()

    apply_spaf = not args.no_spaf
    apply_wav = not args.no_wav
    if not apply_spaf and not apply_wav:
        raise SystemExit('at least one of SPAF and WAV must be enabled')
    if apply_spaf and args.with_spaf is None:
        raise SystemExit('SPAF enabled: provide --with-spaf <external checkout>')
    if apply_wav and args.with_wav is None:
        raise SystemExit('WAV enabled: provide --with-wav <external checkout>')

    base_raw = args.base.read_bytes()
    if sha256(base_raw) != profile.D9_BASE_PACKAGE_SHA256:
        raise SystemExit('base package is not the expected D9 04.71.d9 Z_8_0471.bin')
    base_pkg = Z8Package(base_raw, verify_fixed_hashes=False)
    stock_pkg = Z8Package(args.stock.read_bytes(), verify_fixed_hashes=False)

    llvm_bin = args.llvm_bin if args.llvm_bin is not None else _default_llvm_bin()
    packet, main, report = compose(
        base_pkg, stock_pkg,
        spaf_repo=args.with_spaf,
        wav_repo=args.with_wav,
        llvm_bin=llvm_bin,
        version=args.version,
        tag=args.tag,
        spaf_bank=(args.spaf_bank_lo, args.spaf_bank_hi),
        apply_spaf=apply_spaf,
        apply_wav=apply_wav,
    )

    out = args.output_dir
    out.mkdir(parents=True, exist_ok=True)
    pkg_name = report['output']['package_filename']
    (out / pkg_name).write_bytes(packet)
    (out / 'SHA256SUMS.txt').write_text(f"{sha256(packet)}  {pkg_name}\n", encoding='utf-8')
    (out / 'manifest.json').write_text(json.dumps(report, indent=2, ensure_ascii=False) + '\n',
                                       encoding='utf-8')
    if args.patch_json is not None:
        patch = _make_patch(base_pkg.main, main, args.patch_json.name)
        args.patch_json.parent.mkdir(parents=True, exist_ok=True)
        args.patch_json.write_text(json.dumps(patch, ensure_ascii=False) + '\n', encoding='utf-8')
        report['patch_json'] = str(args.patch_json.name)
        report['patch_sha256'] = sha256(args.patch_json.read_bytes())
        (out / 'manifest.json').write_text(json.dumps(report, indent=2, ensure_ascii=False) + '\n',
                                           encoding='utf-8')
    print(json.dumps(report, indent=2, ensure_ascii=False))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
