#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""z8-extended — Modular Pure-EL1 Firmware Extension Builder for Nikon Z8 (C 3.11).

Standalone Pure-EL1 runtime, zero cross-repo dependency, and zero NikonFirmwarePatch fork.
Supports modular feature profiles (including toggling 3D LUT) and optional
external composition with upstream XinmiaoZhao/NikonFirmwarePatch via compat/nfp/.
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

from core.package import verify_stock_package
from core.pipeline.builder import check_paths_for_plan, run_build
from core.pipeline.registry import REPO_ROOT, build_plan, load_registry
from core.pipeline.zone import load_manifests


def cmd_list_modules() -> int:
    reg = load_registry()
    automatic = load_manifests(REPO_ROOT)
    print('=== Core ===')
    print(f"  core (required): {reg['core']['description']}")
    print('\n=== Modules ===')
    for mid, info in reg['modules'].items():
        opt = 'optional' if info.get('optional') else 'required'
        banks = ', '.join(f"{b['name']}({b['lo']}..{b['hi']})" for b in info.get('banks', [])) or ('placed by the linker' if mid in automatic else '(linked in core ext_menu)')
        print(f"  {mid:16s} [{opt:8s}] [{info['license']:14s}]  {info['name']}")
        print(f"                   banks: {banks}")
    print('\n=== External Compatibility Adapters (Non-Fork) ===')
    for cid, info in reg['compat_adapters'].items():
        print(f"  compat/{cid:10s} [optional] [{info['upstream_license']}]  {info['name']}")
        if 'upstream_repo' not in info:
            print(f"                   {info['summary']}")
            continue
        print(f"                   upstream: {info['upstream_repo']} @ {info['upstream_tag']}")
    print('\n=== Profiles ===')
    for pid, info in reg['profiles'].items():
        print(f"  {pid:16s} -> {', '.join(info['modules'])}")
        print(f"                   {info['description']}")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description='Modular Pure-EL1 firmware extension builder for Nikon Z8 (C 3.11)',
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    ap.add_argument('--list-modules', action='store_true', help='List all core, module, compat adapter, and profile definitions')
    ap.add_argument('--plan', action='store_true', help='Validate module selection & ROM bank map and print JSON plan')
    ap.add_argument('--check-paths', action='store_true', help='Verify all repository-local files required for the selected plan exist')
    ap.add_argument('--check-stock', type=Path, help='Verify official Nikon Z8 C 3.11 Z_8_0311.bin size and SHA-256')

    ap.add_argument('--profile', default='full', help='Module profile (default: full, core starts with no features)')
    ap.add_argument('--enable', action='append', default=[], help='Explicitly enable an optional module ID (e.g. --enable usb-diag)')
    ap.add_argument('--disable', action='append', default=[], help='Explicitly disable an optional module ID (e.g. --disable lut-3d)')
    ap.add_argument('--with-nfp', type=Path, default=None,
                    help='Path to an unmodified local clone of upstream XinmiaoZhao/NikonFirmwarePatch (non-fork)')
    ap.add_argument('--with-nfp-bundle', type=Path, default=None,
                    help='Path to a pre-generated relocated NFP v0.5.2 bundle directory (from compat/nfp/relocate_nfp.py)')
    ap.add_argument('--with-nfp-toolkit', type=Path, default=None,
                    help='Path to an extracted official XinmiaoZhao/NikonFirmwarePatch v0.5.2 release toolkit '
                         '(uses its bit-pinned prebuilt units; cannot be combined with --with-nfp or --with-nfp-bundle)')
    ap.add_argument('--with-spaf', type=Path, default=None,
                    help='Path to an unmodified local checkout of South-Bridge/z8-single-point-subject-detection (v36-lite)')

    ap.add_argument('--with-wav', type=Path, default=None,
                    help='Path to an unmodified local checkout of PIPA12344/z8-card-wav (CUSTOM_SOUND WAV shutter)')
    ap.add_argument('--stock', type=Path, help='Path to official Nikon Z8 C 3.11 Z_8_0311.bin')
    ap.add_argument('--output-dir', type=Path, help='Output directory for build artifacts')
    ap.add_argument('--version', default='04.71', help='Public firmware version NN.NN (default: 04.71)')
    ap.add_argument('--tag', default='p3', help='Internal 2-char build tag [a-z][0-9] (default: p3)')
    ap.add_argument('--live-clang', default='clang-21', help='Clang 21 binary for EL1 payloads')
    ap.add_argument('--movie-clang', default='clang-18', help='Optional Clang 18 binary for legacy movie_hook')
    ap.add_argument('--llvm-bin', type=Path, help='Optional directory containing ld.lld / llvm-objcopy / llvm-nm')
    ap.add_argument('--font', type=Path, help='Override the bundled Noto Sans SC font with a TrueType .ttc/.ttf')
    ap.add_argument('--skip-fontzh', action='store_true', help='Skip Stage 3 CJK font overlay (English UI only)')
    ap.add_argument('--no-xm6', action='store_true', help='Skip CEVA-XM6 DSP coexist overlay (pure ARM NEON)')
    ap.add_argument('--main-only', action='store_true', help='Emit raw main.main only (skip Z_8_NNNN.bin packaging)')
    ap.add_argument('--ui-direct-paint', action='store_true',
                    help='Build the native display with direct OpenVG paint support (no UI installed)')
    ap.add_argument('--ui-backend', choices=('scene', 'lvgl'), default='scene',
                    help='UI presentation backend (default: scene; lvgl enables direct paint and requires --with-z8ui)')
    ap.add_argument('--with-z8ui', type=Path, default=None,
                    help='Path to external GoldJohnKing/Z8UI checkout (required when --ui-backend lvgl)')
    ap.add_argument('--bird-spaf-gates', action='store_true',
                    help='Compile bird_areas.S with -DZ8_SPAF for downstream SPAF composition')
    ap.add_argument('--jobs', type=int, default=0, help='Parallel compile workers (0 = auto CPU count)')
    ap.add_argument('--zone-start', type=lambda v: int(v, 0), default=None,
                    help='Move the automatic placement of modules. Only for tests that need a build with other addresses')
    ap.add_argument('--no-cache', action='store_true', help='Bypass header-aware .o and CJK font build cache')

    args = ap.parse_args(argv)

    if args.list_modules:
        return cmd_list_modules()

    if args.check_stock:
        info = verify_stock_package(args.check_stock)
        print(json.dumps({'ok': True, **info}, indent=2))
        return 0

    if args.ui_backend == 'lvgl' and args.with_z8ui is None:
        ap.error('--ui-backend lvgl requires --with-z8ui <path>')
    if args.ui_backend != 'lvgl' and args.with_z8ui is not None:
        ap.error('--with-z8ui requires --ui-backend lvgl')
    if args.with_nfp_toolkit is not None and (
        args.with_nfp is not None or args.with_nfp_bundle is not None
    ):
        ap.error('--with-nfp-toolkit cannot be combined with --with-nfp or --with-nfp-bundle')

    with_nfp = bool(args.with_nfp or args.with_nfp_bundle or args.with_nfp_toolkit)
    if 'hs-rate' in args.enable and not with_nfp:
        ap.error('--enable hs-rate requires --with-nfp or --with-nfp-bundle or --with-nfp-toolkit')
    plan = build_plan(
        profile=args.profile,
        enable=args.enable,
        disable=args.disable,
        with_nfp=with_nfp,
        with_spaf=bool(args.with_spaf),
        with_wav=bool(args.with_wav),
        bird_spaf_gates=args.bird_spaf_gates,
        no_xm6=args.no_xm6,
        skip_fontzh=args.skip_fontzh,
        zone_start=args.zone_start,
        ui_backend=args.ui_backend,
    )

    if args.plan:
        print(json.dumps(plan, indent=2))
        return 0

    if args.check_paths:
        missing = check_paths_for_plan(plan, font_path=args.font, with_z8ui_repo=args.with_z8ui)
        if missing:
            print('MISSING REQUIRED PATHS:', file=sys.stderr)
            for m in missing:
                print(f'  - {m}', file=sys.stderr)
            return 1
        print(json.dumps({
            'ok': True,
            'profile': plan['profile'],
            'ui_backend': plan['ui_backend'],
            'ui_direct_paint': plan['ui_direct_paint'],
            'enabled_modules': plan['enabled_modules'],
            'core_services': plan['core_services'],
            'disabled_modules': plan['disabled_modules'],
            'compat_nfp_enabled': plan['compat_nfp_enabled'],
            'bank_count': len(plan['banks']),
        }, indent=2))
        return 0

    if not args.stock or not args.output_dir:
        ap.error('Provide --stock and --output-dir (or use --list-modules / --plan / --check-paths / --check-stock)')

    receipt = run_build(
        stock_pkg=args.stock,
        output_dir=args.output_dir,
        plan=plan,
        version=args.version,
        tag=args.tag,
        live_clang_name=args.live_clang,
        movie_clang_name=args.movie_clang,
        llvm_bin=args.llvm_bin,
        font_path=args.font,
        with_nfp_repo=args.with_nfp,
        with_nfp_bundle=args.with_nfp_bundle,
        with_nfp_toolkit=args.with_nfp_toolkit,
        with_nfp_toolkit=args.with_nfp_toolkit,
        with_spaf_repo=args.with_spaf,
        with_wav_repo=args.with_wav,
        with_z8ui_repo=args.with_z8ui,
        bird_spaf_gates=args.bird_spaf_gates,
        main_only=args.main_only,
        ui_direct_paint=args.ui_direct_paint or (args.ui_backend == 'lvgl'),
        jobs=args.jobs,
        no_cache=args.no_cache,
    )
    print(json.dumps(receipt, indent=2))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
