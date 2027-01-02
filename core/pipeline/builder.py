# SPDX-License-Identifier: GPL-3.0-only
"""Modular Stage 0-4 from-stock EL1 firmware builder for z8-extended.

Standalone Pure-EL1 runtime (zero dependency on external loaders or z8-qemu), and zero vendored
NikonFirmwarePatch fork. Starts solely from the user's official Nikon Z8 C3.11
stock firmware (Z_8_0311.bin) and this repository's modular sources:
  - core/     : shared Pure-EL1 runtime, display lib, ext_menu, Layer 0, CJK font, packager
  - modules/  : live-photo, filmsim-hdf, lut-3d (optional!), c64-slots, portrait-video, sq-video, usb-diag (optional, default OFF!), ai-af, face-priority
  - compat/nfp: optional non-fork external NikonFirmwarePatch v0.5.2 relocator & composer
"""
from __future__ import annotations

from concurrent.futures import ThreadPoolExecutor
import hashlib
import importlib.util
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

from core.package import (
    BUILD_ID_VA,
    MAIN_BASE_VA,
    MAIN_BYTES,
    STOCK_MAIN_SHA256,
    STOCK_PACKAGE_SHA256,
    Z8Package,
    stamp_build_id,
    stamp_identity,
)
from core.package.z8_package import eg_module_name, package_filename, sha256_bytes, sha256_file
from core.pipeline import af_services, features, media_selection, native
from core.pipeline.ownership import Hook, WriteLedger, read_link_map, source_owner, symbol_owners
from core.pipeline.alias_ownership import scan_owned_aliases
from core.pipeline.registry import NFP_V052_UNRELOCATED_BANKS, REPO_ROOT, build_plan, load_registry
from core.pipeline.resources import RW_ALIAS, RW_ALIAS_DELTA, areas_for_plan, audit_resources, dram_regions, load_resources, protected_addresses
from core.pipeline.zone import (
    CORE_PREFIX,
    RW_VIEW,
    TRIAL_ZONE,
    ZONE,
    absent_source,
    check_load_segments,
    check_references,
    check_sections,
    check_targets,
    compile_command,
    drop_own_state_uses,
    ir_command,
    linker_sections,
    load_manifests,
    module_sizes,
    next_symbols,
    object_sections,
    shared_hooks,
    unit_constants,
    unit_object,
    zone_report,
)

CS_PATHS = 0x40A2F000
CS_LIMIT = 0x40A30000
CORE2 = REPO_ROOT / 'modules/face-priority/xm6_neupro/patch_elf2.py'
BASE = MAIN_BASE_VA
ID_OFF = BUILD_ID_VA - BASE
BUNDLED_CJK_FONT = REPO_ROOT / 'third_party/noto-sans-sc/NotoSansSC-wght.ttf'
BUNDLED_CJK_SHA256 = 'a3041811a78c361b1de50f953c805e0244951c21c5bd412f7232ef0d899af0da'

# Histogram vertical layout patch bytes (Stage 0 Portrait)
HIST_CODE_V50 = bytes.fromhex(
    '8b04003403c9fd9740040035098a9fd28965a0f24901c0f222f9443980038e52'
    'c055a87281008052e3031f2a8d40ff97f503002a28cd80d2a865a0f24801c0f2'
    '080140391f09007161010054c0b983520040a0723f44ff9708bc8152e855a872'
    '09ba8152e955a8721f0400712801889a0300001408b88152e855a872'
)


def load_mod(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, str(path))
    assert spec and spec.loader, f'Cannot load module {path}'
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def enc_branch(at: int, target: int, link: bool = False) -> bytes:
    delta = target - at
    assert delta % 4 == 0 and -(1 << 27) <= delta < (1 << 27), (hex(at), hex(target))
    return struct.pack('<I', (0x94000000 if link else 0x14000000) | ((delta // 4) & 0x3FFFFFF))


def decode_branch(buf: bytes, va: int) -> tuple[str, int]:
    w = struct.unpack_from('<I', buf, va - BASE)[0]
    op = w >> 26
    assert op in (5, 37), f'Not B/BL at {va:#x}: {w:#x}'
    imm = ((w & 0x3FFFFFF) ^ 0x2000000) - 0x2000000
    return ('BL' if op == 37 else 'B'), va + imm * 4


def combine(stock: bytes, image: bytearray, layer: bytes, label: str) -> None:
    for at, (b, a) in enumerate(zip(stock, layer)):
        if b == a:
            continue
        if image[at] not in (b, a):
            raise ValueError(f'{label} overlaps another layer at {BASE + at:#x}')
        image[at] = a


def find_compiler(name: str, major: int) -> tuple[str, str]:
    resolved = shutil.which(name)
    if not resolved:
        raise RuntimeError(f'Missing compiler: {name}')
    resolved = str(Path(resolved).resolve())
    ver = subprocess.check_output([resolved, '--version'], text=True).splitlines()[0]
    if f'clang version {major}.' not in ver:
        raise RuntimeError(f'Expected clang {major}.x for {name}, got: {ver}')
    return resolved, ver


def find_optional_compiler(name: str, major: int) -> tuple[str, str] | None:
    resolved = shutil.which(name)
    if not resolved:
        return None
    resolved = str(Path(resolved).resolve())
    ver = subprocess.check_output([resolved, '--version'], text=True).splitlines()[0]
    if f'clang version {major}.' not in ver:
        return None
    return resolved, ver


def find_default_font() -> Path | None:
    """Never substitute a host font. Its outlines may exceed the ROM budget."""
    return BUNDLED_CJK_FONT if BUNDLED_CJK_FONT.is_file() else None


def cjk_font_path(font_path: Path | None) -> Path:
    return font_path.expanduser().resolve() if font_path is not None else BUNDLED_CJK_FONT


def cjk_font_digest(path: Path) -> str:
    digest = sha256_file(path)
    if path == BUNDLED_CJK_FONT and digest != BUNDLED_CJK_SHA256:
        raise ValueError(f'Bundled Noto Sans SC SHA-256 mismatch. Restore {path} from the repository.')
    return digest


def assemble_flat(clang: str, src_path: Path, base_addr: int, defs: list[str], tmp: Path) -> bytes:
    obj = tmp / (src_path.stem + '.o')
    elf = tmp / (src_path.stem + '.elf')
    out_bin = tmp / (src_path.stem + '.bin')
    subprocess.run([clang, '--target=aarch64-none-elf', '-c', str(src_path), '-o', str(obj)], check=True)
    subprocess.run(['ld.lld', f'-Ttext={base_addr:#x}', *defs, str(obj), '-o', str(elf)], check=True)
    subprocess.run(['llvm-objcopy', '-O', 'binary', str(elf), str(out_bin)], check=True)
    return out_bin.read_bytes()


def audit_split_llsc_raw(buf: bytes, base_va: int) -> list[str]:
    hits = []
    n_w = len(buf) // 4
    words = struct.unpack(f'<{n_w}I', buf[:n_w * 4])
    for idx in range(max(0, n_w - 2)):
        w0 = words[idx]
        if (w0 & 0x3FFF7C00) == 0x085F7C00:
            if (words[idx + 1] >> 26) == 0x25 or (words[idx + 2] >> 26) == 0x25:
                hits.append(hex(base_va + idx * 4))
    return hits


ALIAS_DELTA_UNCACHED = 0x9CF600000
ALIAS_DELTA_CACHED = 0xDCF600000
TEXT_SCAN_LO = 0x40168000
TEXT_SCAN_HI = 0x41647000
RETIRED_ENROLL_UX = ('retired_enroll_ux_prores_scratch', 0x40A06000, 0x40A10000)


def _alias_pages(banks: list[tuple[str, int, int]]) -> dict[int, str]:
    pages: dict[int, str] = {}
    for name, lo, hi in banks:
        for pg in range(lo & ~0xFFF, hi, 0x1000):
            pages[pg + ALIAS_DELTA_UNCACHED] = name
            pages[pg + ALIAS_DELTA_CACHED] = name
    return pages


def _scan_alias_instructions(mv: memoryview, lo: int, hi: int, pages: dict[int, str]) -> list[dict]:
    """Scan one contiguous range without inheriting registers from other ranges."""
    start = (max(lo, BASE) - BASE + 3) & ~3
    end = min(hi - BASE, len(mv)) & ~3
    if end <= start:
        return []
    hits = []
    # value, most recent instruction, start of the MOVZ/MOVK chain
    regs: dict[int, tuple[int, int, int]] = {}
    for i, w in enumerate(mv[start:end].cast('I')):
        if (w & 0x5F800000) != 0x52800000:
            # MOV Wd,Wm / Xd,Xm is ORR with the zero register. The compiler
            # can share the low halfword of a state address across several
            # MOVK chains. A copy replaces any earlier value of Rd.
            if w & 0x7FE0FFE0 == 0x2A0003E0 and (w & 31) != 31:
                dest, src = w & 31, w >> 16 & 31
                prev = regs.get(src)
                if src == 31:
                    regs[dest] = 0, i, i
                elif prev is not None and i - prev[1] <= 24:
                    value = prev[0] if w & 0x80000000 else prev[0] & 0xFFFFFFFF
                    regs[dest] = value, i, prev[2]
                else:
                    regs.pop(dest, None)
            continue
        reg = w & 31
        shift = ((w >> 21) & 3) * 16
        wide = bool(w & 0x80000000)
        if reg == 31 or (not wide and shift >= 32):
            continue
        bits = ((w >> 5) & 0xFFFF) << shift
        if not (w & 0x20000000):  # MOVZ Wd or Xd
            regs[reg] = bits, i, i
            continue
        prev = regs.get(reg)
        if prev is None or i - prev[1] > 24:
            continue
        val = (prev[0] & ~(0xFFFF << shift)) | bits
        if not wide:  # A write to Wd zeroes the upper half of Xd.
            val &= 0xFFFFFFFF
        regs[reg] = val, i, prev[2]
        bank = pages.get(val & ~0xFFF)
        if bank is not None:
            hits.append({
                'pc': hex(BASE + start + i * 4),
                'start_pc': hex(BASE + start + prev[2] * 4),
                'alias_va': hex(val),
                'bank': bank,
                'kind': 'mov_0x0A' if val >> 32 == 0x0A else 'mov_0x0E',
            })
    return hits


def scan_physical_aliases_dual(img: bytes, banks: list[tuple[str, int, int]], *,
                               extra_text: tuple[tuple[int, int], ...] = ()) -> dict:
    """Scan both DRAM views for literals throughout MAIN and MOVZ/MOVK in executable ranges."""
    alias_pages = _alias_pages(banks)
    lit_hits: list[dict] = []
    mv = memoryview(img)
    for shift in (0, 4):
        end = shift + (max(0, len(mv) - shift) & ~7)
        for idx, val in enumerate(mv[shift:end].cast('Q')):
            hi32 = val >> 32
            if hi32 == 0x0A or hi32 == 0x0E:
                bname = alias_pages.get(val & ~0xFFF)
                if bname is not None:
                    lit_hits.append({
                        'src_va': hex(BASE + idx * 8 + shift),
                        'alias_va': hex(val),
                        'bank': bname,
                        'kind': 'lit_0x0A' if hi32 == 0x0A else 'lit_0x0E',
                    })

    mov_hits = _scan_alias_instructions(mv, TEXT_SCAN_LO, TEXT_SCAN_HI, alias_pages)
    for lo, hi in extra_text:
        mov_hits.extend(_scan_alias_instructions(mv, lo, hi, alias_pages))
    return {
        'banks_scanned': len(banks),
        'alias_pages': len(alias_pages) // 2,
        'literal_hits': lit_hits,
        'movz_movk_hits': mov_hits,
        'total_hits': len(lit_hits) + len(mov_hits),
    }


def _alias_targets(active, plan, guards):
    """Include each selected adapter exactly once, even in an otherwise empty build."""
    plan_banks = plan['banks']
    for key in ('spaf', 'wav'):
        expected = {b['name'] for b in load_registry()['compat_adapters'][key]['relocated_banks']}
        actual = [b['name'] for b in plan_banks if b['owner'] == 'compat:' + key]
        if (set(actual) != (expected if plan['compat_' + key + '_enabled'] else set())
                or len(actual) != len(set(actual))):
            raise ValueError(f'Unexpected registered alias targets for {key}')
    registered = [(b['name'], int(b['lo'], 16), int(b['hi'], 16)) for b in plan_banks]
    adapters = [span for span, b in zip(registered, plan_banks)
                if b['owner'] in ('compat:spaf', 'compat:wav')]
    # SPAF resides in native text. The WAV table is data. Scan every complete
    # word in the appended adapter, up to the actual EOF.
    extra_text = tuple((lo, hi) for name, lo, hi in adapters
                       if name != 'wav_tables' and not (TEXT_SCAN_LO <= lo and hi <= TEXT_SCAN_HI))
    required = [*active, *adapters]
    mandatory_pages = _alias_pages(required)
    targets = list(dict.fromkeys([*registered, RETIRED_ENROLL_UX, ('boot_mark', *BOOT_MARK_FLASH),
                                  *guards, *required]))
    return targets, mandatory_pages, extra_text, adapters


def _filter_placed_aliases(audit, img, linked, placed, state, mandatory_pages, adapters):
    """Keep all changed sources and any unowned use of the link-time pages."""
    # Only unchanged link-time instructions or literals may use their own state.
    # Check the whole source, including the MOVZ, not only the final MOVK's PC.
    keys = ('literal_hits', 'movz_movk_hits')
    original = {k: [] for k in keys}
    blocked = {k: [] for k in keys}
    inherited = 0
    for key in keys:
        for hit in audit[key]:
            if 'pc' in hit:
                lo, hi = int(hit['start_pc'], 16), int(hit['pc'], 16) + 4
            else:
                lo = int(hit['src_va'], 16)
                hi = lo + 8
            src = slice(lo - BASE, hi - BASE)
            if (hi > BASE + len(linked) or img[src] != linked[src]
                    or any(lo < b and hi > a for _, a, b in adapters)):
                blocked[key].append(hit)
                continue
            if (int(hit['alias_va'], 16) & ~0xFFF) not in mandatory_pages:
                inherited += 1
                continue
            # The link-time exemption tests the address of the concluding word.
            # Do not extend it to literals or sequences straddling two owners.
            source = placed.overlapping(lo, hi)
            if (BOOT_ZONE[0] <= lo and hi <= BOOT_ZONE[1]) or (
                    len(source) == 1 and source[0][0] <= lo and hi <= source[0][1]):
                original[key].append(hit)
            else:
                blocked[key].append(hit)
    own_checked = drop_own_state_uses(original, placed, state, BOOT_ZONE)
    for key in keys:
        audit[key] = own_checked[key] + blocked[key]
    audit['total_hits'] = sum(len(audit[k]) for k in keys)
    audit['inherited_outside_required'] = inherited
    audit['mandatory_pages'] = len(mandatory_pages) // 2
    return audit


def _final_alias_audit(img, linked, active, plan, placed, state, guards, *, stock, linked_written, written):
    """Verify all final aliases, whether or not an external adapter is enabled."""
    targets, mandatory, extra_text, adapters = _alias_targets(active, plan, guards)
    audit = scan_owned_aliases(
        img, targets, scan=scan_physical_aliases_dual, mandatory_pages=mandatory,
        extra_text=extra_text, unrelocated=NFP_V052_UNRELOCATED_BANKS, plan=plan,
        linked=linked, stock=stock, linked_written=linked_written, written=written,
    )
    result = _filter_placed_aliases(audit, img, linked, placed, state, mandatory, adapters)
    if result['inherited_outside_required'] != audit['ownership']['checked']:
        raise ValueError('Incomplete ownership of private alias references')
    return result


# The hooks and the packet run where the firmware saves no FP registers. The loops over pixels and cells are built for speed.
BIRD_AF_SCALAR = ('bird_hooks.c', 'bird_packet.c', 'bird_record.c', 'bird_engine.c', 'bird_options.c', 'bird_menu.c',
                  'bird_screen.c', 'bird_rates.c', 'bird_modes.c', 'bird_sign.c')
BIRD_AF_LOOPS = ('rules/bird_focus.c', 'rules/bird_motion.c', 'bird_picture.c', 'bird_cells.c')
BIRD_AF_UNITS = ('rules/bird_all.c', 'bird_task.c', 'bird_lens.c', *BIRD_AF_LOOPS, *BIRD_AF_SCALAR, 'bird_soft.c', 'bird_lens_kind.S', 'bird_areas.S')
BIRD_AF_PARTS = (
    'bird_camera.h', 'bird_engine.h', 'bird_link.h', 'bird_picture.h', 'bird_net.c', 'bird_sight.c', 'bird_mark.c', 'bird_show.c',
    'rules/bird.h', 'rules/bird_inside.h', 'rules/bird_math.h', 'rules/bird_tune.h', 'rules/bird_vector.h', 'rules/bird_scalar.h',
    'rules/bird_course.c', 'rules/bird_rules.c', 'rules/bird_search.c', 'rules/bird_sharp.c',
)
BIRD_AF_HOOKS = (
    (0x40FE9E8C, 'da130094', 'z8_bird_hits',         True),
    (0x4103C954, '5ee10194', 'z8_bird_window',       True),
    (0x40E1A774, 'cb0b0094', 'z8_bird_cells_wanted', True),
    (0x40E11440, '88f8ff97', 'z8_bird_lens',         True),
    (0x40E0F8F4, '0da1fe97', 'z8_bird_lens_place',   True),
    (0x40E0F05C, '4a2d40b9', 'z8_bird_lens_kind',    True),
    (0x40DB13F4, '4b320094', 'z8_bird_way_of_focus', True),
    (0x40E2B520, '1102fc97', 'z8_bird_subject_comes', True),
    # The focus limiter of a lens on the FTZ
    (0x4044C60C, '637ffe97', 'z8_bird_limiter_there', True),
    (0x40F3EDAC, 'b64f0394', 'z8_bird_limiter_there', True),
    (0x40FD1218, '9b060194', 'z8_bird_limiter_there', True),
    (0x40FD1228, '78600294', 'z8_bird_limits_lens',  True),
    (0x41083284, '13000094', 'z8_bird_by_metres',    True),
    (0x410835D4, '3fffff97', 'z8_bird_by_metres',    True),
    (0x40DBF7EC, '82c60094', 'z8_bird_ends',         True),
    (0x40DC042C, '72c30094', 'z8_bird_ends',         True),
    (0x40DC01A0, '7ccfff97', 'z8_bird_stands',       True),
    (0x40DC05D0, '70ceff97', 'z8_bird_stands',       True),
    # Vibration reduction for birds at rest and in flight
    (0x40F39FE8, '27630394', 'z8_bird_vr',           True),
    (0x40F7B164, 'e024fd97', 'z8_bird_vr_of_photo',  True),
    (0x40F6CEEC, '3bc30094', 'z8_bird_exposes',      True),
    # Dynamic-area AF: the lists of areas with subject detection, and what the display shows
    (0x4042C044, '0a0f8752', 'z8_bird_areas_4042C044', False),
    (0x40DB588C, '410f8752', 'z8_bird_areas_40DB588C', False),
    (0x40DB58D0, '490b8752', 'z8_bird_areas_40DB58D0', False),
    (0x40DB5C28, '49038652', 'z8_bird_areas_40DB5C28', False),
    (0x40DB64B4, '0d0f8752', 'z8_bird_areas_40DB64B4', False),
    (0x40DFC6B8, '0a038652', 'z8_bird_areas_40DFC6B8', False),
    (0x40E2CC14, '0a038652', 'z8_bird_areas_40E2CC14', False),
    (0x40E3E698, '0b0b8652', 'z8_bird_areas_40E3E698', False),
    (0x40F18DE8, '090b8652', 'z8_bird_areas_40F18DE8', False),
    (0x40F2CC68, '0a0f8752', 'z8_bird_areas_40F2CC68', False),
    (0x40F2D450, '0a0b8752', 'z8_bird_areas_40F2D450', False),
    (0x40F2D7CC, '0b078752', 'z8_bird_areas_40F2D7CC', False),
    (0x40F2ED7C, '0a038652', 'z8_bird_areas_40F2ED7C', False),
    (0x40FDBC7C, '090f8752', 'z8_bird_areas_40FDBC7C', False),
    (0x4102FEE4, 'e92b1d32', 'z8_bird_areas_4102FEE4', False),
    (0x40F2CB34, '6a001f12', 'z8_bird_shown_dynamic', False),
    (0x40380470, '880640b9', 'z8_bird_frame_dynamic', False),
    (0x40387848, 'e81a0051', 'z8_bird_frame_size',   False),
    # The live view: each picture with its own place of the frame, in the photo as well, and how many there are
    (0x4103D040, 'fc000094', 'z8_bird_draws',        True),
    (0x4103D0A8, 'e2000094', 'z8_bird_draws',        True),
    (0x40F2E934, '5b000094', 'z8_bird_photo_frame',  True),
    (0x40F2987C, '89810036', 'z8_bird_resting_rate', False),
    (0x40F2AD40, '689a1bb9', 'z8_bird_rate_at',      True),
    # Phase detection in every picture of a burst, and orders for a lens on the FTZ as often
    (0x40DABAA0, '90200094', 'z8_bird_cells_read_at', True),
    (0x40DAEF7C, 'd1f20114', 'z8_bird_next_row',     False),
    (0x40DAEF80, 'e0f20114', 'z8_bird_next_buffer',  False),
    (0x40E18B8C, '8360fa97', 'z8_bird_buffer',       True),
    (0x40E2B3E8, '4702fc97', 'z8_bird_next_frame',   True),
    (0x40DEDC54, '08e183d2', 'z8_bird_lens_orders',  False),
    # The shutter button and a capture ahead wait while the C120 button changes the release mode
    (0x40FD9350, 'f37bbfa9', 'z8_bird_line',         False),
    (0x40FDA268, '87e20094', 'z8_bird_captures_ahead', True),
    (0x40FDB59C, 'badd0094', 'z8_bird_captures_ahead', True),
    (0x40FDBDC0, 'b1db0094', 'z8_bird_captures_ahead', True),
    # The sign that Bird AF was switched on or off by a button
    (0x40413064, 'c0035fd6', 'z8_bird_signs',        False),
    # The buttons on the lens
    (0x40D2739C, 'f40f1ef8', 'z8_bird_lens_buttons_at', False),
)
# Single-point AF with subject detection. The SPAF adapter has its own way to it, and with it these stay out.
BIRD_AF_SINGLE = (
    (0x40E0DD60, '08080051', 'z8_bird_focus_area',   False),
    (0x40F2CB70, '08030054', 'z8_bird_shown_single', False),
)
BIRD_AF_SINGLE_FRAME = (0x42AC0410, 0x4038519C, 'z8_bird_frame_single')
# The case of Dynamic-area AF in the jump table that reports the subject. It lies in the image of the RAM.
BIRD_AF_REPORT = (0xA029EB920, 0x40E2F7E4, 'z8_bird_report_dynamic')


def bird_af_has_spaf(plan: dict, gates: bool = False) -> bool:
    return bool(plan.get('compat_spaf_enabled') or plan.get('bird_spaf_gates') or gates)


def bird_af_hooks(plan: dict, gates: bool = False) -> tuple:
    if not plan.get('bird_af_enabled'):
        return ()
    return BIRD_AF_HOOKS if bird_af_has_spaf(plan, gates) else (*BIRD_AF_HOOKS, *BIRD_AF_SINGLE)


BOOT_ZONE = (0x401FEB00, 0x401FEF00)
BOOT_ZONE_UNITS = ('boot_zone.c', 'boot_zone_hooks.S')
FEATURE_UNITS = ('z8_features.c', 'z8_system.c', 'z8_imenu.c', 'z8_body.c')
BOOT_ZONE_HOOKS = (
    (0x40D6950C, '5319480a', 'z8_boot_check_entry', True),
    (0x41184DD0, '3493ec97', 'z8_boot_copy_entry',  True),
)
# Behind the marker of core/runtime/boot_zone. Its flash bytes must stay zero.
BOOT_MARK_FLASH = (0x40168380, 0x401683C0)


def _verify_bird_hooks(linked: bytes | bytearray, final: bytes, moved: dict[int, int | None] | None = None, hooks: tuple | None = None) -> None:
    """Later overlays must preserve the call sites. The code lies in the feature zone, which is compared as a whole.

    `moved`: the calls that an overlay has taken to another address, or replaced with a value of its own (None).
    """
    for va, _, name, link in BIRD_AF_HOOKS if hooks is None else hooks:
        at = (moved or {}).get(va, va)
        if at is None:
            continue
        want = bytes(linked[va - BASE:va - BASE + 4]) if at == va else enc_branch(at, decode_branch(linked, va)[1], link)
        if final[at - BASE:at - BASE + 4] != want:
            raise ValueError(f'{name} call site modified after linking')


def stock_symbols(objects: list[Path]) -> list[str]:
    """In assembly, stock_40E2F7DC is the stock code at that address."""
    names = {l.split()[-1] for l in subprocess.check_output(['llvm-nm', '-u', *map(str, objects)], text=True).splitlines() if 'stock_' in l}
    return [f'--defsym={n}=0x{n.removeprefix("stock_")}' for n in sorted(names)]


def required_paths_for_plan(plan: dict, *, font_path: Path | None = None) -> list[Path]:
    """Return build inputs including an optional user-supplied font."""
    r = REPO_ROOT
    req: list[Path] = [
        r / 'modules/resources.json',
        r / 'core/pipeline/alias_ownership.py',
        r / 'compat/nfp/manifest.json',
        r / 'modules/patch_sites.json',
        # Core
        r / 'core/package/z8_package.py',
        r / 'core/pipeline/share_tables.py',
        r / 'core/include/z8_nf_shared.h',
        r / 'core/include/z8_af_photo_layout.h',
        r / 'core/include/z8_p0_dcf_cap.h',
        r / 'core/include/z8_ai_ui_abi.h',
        r / 'core/include/z8_input_regs.inc',
        r / 'core/include/z8_af_settings.inc',
        r / 'core/pipeline/native.py',
        r / 'core/pipeline/media_selection.py',
        r / 'core/pipeline/af_services.py',
        *(r / 'core/runtime/media' / name for name in (
            'input.S', 'input.c', 'dispatch.S', 'dispatch.c', 'motion_reader.c',
            'save_all.inc', 'overlay.inc', 'dcf_observer.inc', 'dcf_tickets.inc', 'ui_task.inc')),
        *media_selection.stub_sources(r, plan),
        r / 'core/include/z8_pbface.h',
        r / 'core/display/native_display.c',
        r / 'core/display/include/z8_display_vg.h',
        r / 'core/runtime/pb-fix37/hooks.S',
        r / 'core/runtime/pb-fix37/z8_c2_slot36_dispatch.c',
        r / 'core/runtime/pb-fix37/z8_c2_slot36_dispatch_tramp.S',
        r / 'core/runtime/cardslot/cardslot.c',
        r / 'core/runtime/cardslot/paths.h',
        CORE2,
        r / 'core/runtime/ext_menu/ext_cfg.c',
        r / 'core/runtime/ext_menu/ext_menu_ui.c',
        r / 'core/runtime/ext_menu/ext_help.h',
        r / 'core/runtime/ext_menu/ext_help.inc',
        r / 'core/runtime/ext_menu/af_follow.h',
        r / 'core/runtime/ext_menu/ext_menu_ro_tables.c',
        r / 'core/runtime/ext_menu/ext_menu_text.h',
        r / 'core/runtime/ext_menu/gen_ext_menu_tables.py',
        r / 'core/ui/z8_ui.c',
        r / 'core/ui/z8_ui.h',
        r / 'core/ui/z8_views.h',
        r / 'core/ui/pages.def',
        *(r / src for src in ui_page_sources()),
        r / 'core/layer0/layer0_provider.c',
        r / 'core/layer0/photo_workspace.c',
        r / 'core/layer0/lut_hooks.S',
        r / 'core/layer0/neon_sentinel.c',
        r / 'core/layer0/photo_flight.c',
        r / 'core/layer0/smp.c',
        r / 'core/layer0/v71r7_lut_abi.h',
        # Native sources, filtered below. Their ABI headers are shared.
        r / 'modules/live-photo/src/runtime.c',
        r / 'core/runtime/photo/hangfix_hooks.json',
        r / 'modules/live-photo/src/codec/pair_journal.c',
        r / 'modules/live-photo/src/codec/mp_pack.c',
        r / 'modules/live-photo/src/codec/mp_pack.h',
        r / 'modules/live-photo/neon_scale/live_scale_neon.c',
        r / 'modules/live-photo/legacy/movie_hook.c',
        r / 'modules/live-photo/legacy/liveplan.S',
        r / 'modules/live-photo/legacy/livefbh.S',
        r / 'modules/live-photo/hooks/patch_review_call.py',
        r / 'modules/live-photo/hooks/patch_shutter_calls.py',
        r / 'modules/live-photo/hooks/callsite-guards-r5.json',
        r / 'core/runtime/photo/build_photo_objs.sh',
        *(r / 'core/runtime/photo' / name for name in (
            'photo_crc.c', 'photo_copy.c', 'filmsim_runtime.c', 'z8_filmsim_pipeline.c',
            'z8_hdf_async.c', 'z8_native_filmsim_photo.c', 'z8_native_photo_platform.c',
            'z8_photo_source.c', 'photo_hooks.S', 'photo_hooks.c', 'z8_xm6_bridge.c',
            'pool_hooks.c', 'native_files.c')),
        r / 'modules/filmsim-hdf/src/photo/z8_hdf_async.h',
        r / 'core/runtime/photo/patch_photo_v69.py',
        r / 'core/runtime/photo/patch_xm6_elf0_stage0.py',
        # Shared early DRAM mapping and persistent drive preference
        r / 'core/pipeline/slot_placement.py',
        r / 'modules/c64-slots/tools/z8_slots_image.py',
        r / 'modules/c64-slots/tools/z8_slots_layout.py',
        r / 'modules/c64-slots/tools/z8_c10_memory.py',
        r / 'modules/c64-slots/tools/z8_picture_control.py',
        r / 'modules/c64-slots/src/slotcard.h',
        r / 'modules/c64-slots/src/slotcard_cfg.h',
        r / 'modules/sq-video/src/sq_engine.c',
        r / 'modules/sq-video/src/pack_tiles.py',
        r / 'modules/sq-video/src/sq_tiles.h',
        r / 'modules/sq-video/src/sq_native_ui.c',
        r / 'modules/sq-video/src/sq_hooks.S',
        r / 'modules/sq-video/src/gen_sq_native_tables.py',
        # AI AF & VIP Face Priority modules (C 4.64)
        r / 'modules/ai-af/include/z8_subject_select_abi.h',
        r / 'modules/ai-af/include/z8_async_af_telem.h',
        r / 'modules/ai-af/z8_ai_res_guard.h',
        r / 'modules/ai-af/z8_ai_async_loader.c',
        r / 'modules/ai-af/z8_ipu_oneshot_snap.c',
        r / 'modules/ai-af/z8_ipu_snap_trampoline.S',
        r / 'modules/ai-af/z8_ipu_dir_lock.S',
        r / 'modules/ai-af/z8_subject_policy_v2.c',
        r / 'modules/ai-af/z8_people_keep.h',
        r / 'modules/ai-af/z8_people_keep.c',
        r / 'modules/ai-af/z8_people_link.h',
        r / 'modules/ai-af/z8_people_link.c',
        r / 'modules/ai-af/z8_allinone_probe.c',
        r / 'modules/ai-af/z8_route_b_loader.c',
        r / 'modules/ai-af/z8_cv_thresh.c',
        r / 'modules/ai-af/z8_cv_thresh_trampoline.S',
        r / 'modules/ai-af/z8_hook_b1_af_roi.c',
        r / 'modules/ai-af/z8_hook_b1_trampoline.S',
        r / 'modules/ai-af/z8_facenp_runtime.c',
        r / 'modules/ai-af/z8_facenp_neon.c',
        r / 'modules/ai-af/z8_face_geom_v2.c',
        r / 'modules/ai-af/z8_hd_crop.h',
        r / 'modules/ai-af/z8_hd_crop.c',
        r / 'modules/ai-af/z8_hd_crop_neon.c',
        r / 'modules/ai-af/z8_c2_hd.h',
        r / 'modules/ai-af/z8_c2_hd.c',
        r / 'modules/ai-af/m1/z8_auto_hd_decode.h',
        r / 'modules/ai-af/m1/z8_auto_hd_decode.c',
        r / 'modules/ai-af/m1/z8_m1_u384_arm64.c',
        r / 'modules/face-priority/include/z8_faceprio_abi.h',
        r / 'modules/face-priority/include/z8_p0_mbox_abi.h',
        r / 'modules/face-priority/p0_reid_fsm.h',
        r / 'modules/face-priority/p0_reid_body_fsm.h',
        r / 'modules/face-priority/p0_reid_body_fsm.c',
        r / 'modules/face-priority/el1_hook/z8_faceprio_hook.c',
        r / 'modules/face-priority/el1_hook/z8_faceprio_trampoline.S',
        r / 'modules/face-priority/el1_hook/z8_live_picture.S',
        r / 'modules/face-priority/integration/z8_faceprio_worker.c',
        r / 'modules/face-priority/integration/z8_xm6_c2_probe.c',
        r / 'modules/face-priority/integration/z8_face_c2_zoom.h',
        r / 'modules/face-priority/integration/z8_face_c2_zoom.c',
        r / 'modules/face-priority/integration/z8_people_async_coord.h',
        r / 'modules/face-priority/integration/z8_people_async_coord.c',
        r / 'modules/face-priority/reid_engine/z8_nv12_crop.c',
        r / 'modules/face-priority/reid_engine/z8_reid_engine.c',
        r / 'modules/face-priority/reid_engine/z8_reid_neon_kernels.c',
        r / 'modules/face-priority/reid_engine/z8_facenp_v3_stem_neon.h',
        r / 'modules/face-priority/reid_engine/z8_facenp_v3_stem_neon.c',
        r / 'modules/face-priority/bodynp/z8_bodynp_abi.h',
        r / 'modules/face-priority/bodynp/z8_bodynp_runtime.h',
        r / 'modules/face-priority/bodynp/z8_bodynp_runtime.c',
        r / 'modules/face-priority/bodynp/z8_bodynp_neon.c',
        r / 'modules/face-priority/a1a/z8_land5_int8.c',
        r / 'modules/face-priority/a1a/z8_land5_neon.c',
        r / 'modules/face-priority/a1a/z8_sim_align.c',
        r / 'modules/face-priority/a1a/z8_a1a_reid.c',
        r / 'modules/face-priority/a1a/z8_a1a_neon.c',
        r / 'modules/face-priority/ui/fp_f2_ui.h',
        r / 'modules/face-priority/ui/fp_f2_hooks.S',
        r / 'modules/face-priority/ui/fp_f2_icon.h',
        r / 'modules/face-priority/ui/fp_f2_ui.c',
        r / 'modules/face-priority/ui/fp_f2_ro_tables.c',
        r / 'modules/face-priority/ui/fp_f2_tables.json',
        r / 'modules/face-priority/ui/gen_fp_f2_tables.py',
        r / 'modules/face-priority/ui/p0_ui_labels.h',
        r / 'modules/face-priority/ui/p0_face_grid.h',
        r / 'modules/face-priority/ui/p0_face_grid.c',
        r / 'modules/face-priority/ui/p0_strict_enroll.h',
        r / 'modules/face-priority/ui/p0_strict_enroll.c',
        r / 'modules/face-priority/ui/p0_enroll_plan.h',
        r / 'modules/face-priority/ui/p0_enroll_plan.c',
        r / 'modules/face-priority/ui/z8_p0_ux_bridge.h',
        r / 'modules/face-priority/ui/z8_p0_ux_bridge.c',
        r / 'modules/face-priority/ui/z8_ai_bluebox.c',
        r / 'modules/face-priority/ui/z8_ai_bluebox_trampoline.S',
        r / 'modules/face-priority/ui/z8_enroll_hud_card.c',
        r / 'modules/face-priority/ui/face_outline.h',
        r / 'core/font/include/z8_font.h',
        r / 'core/font/z8_font.c',
        r / 'core/font/z8_font_entry.c',
        r / 'modules/face-priority/ui/z8_voice_prompt.c',
        r / 'modules/face-priority/ui/z8_face_vault.c',
        r / 'modules/face-priority/ui/z8_face_inspector.c',
    ]

    enabled = plan['enabled_modules']
    # Keep the shared slot mapping tools and the stock Core 2 verifier.
    def selected_input(path: Path) -> bool:
        if path.name in af_services.SERVICE_UNITS:
            return af_services.SERVICE_UNITS[path.name] in plan['core_services']
        if path.parent == r / 'core/runtime/photo':
            return 'photo-pipeline' in plan['core_services'] or (
                'live-photo' in enabled and path.name in ('hangfix_hooks.json', 'pool_hooks.c', 'native_files.c'))
        if path == CORE2 or path.suffix == '.h':
            return True
        parts = path.relative_to(r).parts
        if parts[0] != 'modules' or parts[1] not in (
                'live-photo', 'filmsim-hdf', 'sq-video', 'ai-af', 'face-priority'):
            return True
        return native.owner(path, r).removeprefix('module:') in enabled

    req = [path for path in req if selected_input(path)]
    req.append(r / ('core/font-cjk/face_outlines.py' if 'face-priority' in enabled else 'core/runtime/af_absent.c'))
    if 'airdrop' in enabled:
        req += [r / 'modules/airdrop/stock_keys.py', r / 'modules/airdrop/hif_font.py',
                r / 'core/font-cjk/face_outlines.py',
                r / 'core/font-cjk/build_cjk_hif.py']
    if 'af-runtime' in plan['core_services']:
        req += [r / 'core/runtime/af' / name for name in ('task.h', 'platform.inc', 'frames.inc', 'start.inc')]
        if 'face-priority' not in enabled:
            req.append(r / 'core/runtime/af/worker.c')
    if 'c64-slots' in enabled:
        req.append(r / 'modules/c64-slots/src/slotcard.c')
        req += [r / 'modules/c64-slots/tools' / name for name in (
            'place_slots.py', 'patch_c64_imenu_ui.py', 'z8_slots_core.py', 'z8_slots_imenu.py',
            'z8_slots_main_menu.py', 'z8_slots_labels.py', 'z8_c10_image.py', 'z8_c10_media.py',
            'z8_picture_control_labels.py', 'z8_picture_control_list.py', 'z8_picture_control_menu.py',
            'z8_picture_control_main_menu.py')]
    if 'portrait-video' in enabled:
        req += [r / 'modules/portrait-video' / name for name in (
            'tools/z8_orientation_unlock.py', 'tools/video_layout_v2.py', 'tools/portrait_gate_patch.py',
            'overlay52/apply_portrait52.py', 'overlay52/evf_layout.py', 'overlay52/layout_data.py',
            'overlay52/lcd_layout.py', 'overlay53/portrait53.py', 'portrait_pb/patch_portrait_pb.py')]
    if 'live-photo' in enabled:
        aspect = 'aspect_fix.S' if plan['compat_nfp_enabled'] else 'aspect_fix_stock.S'
        req += [r / 'modules/portrait-video/crop-fix' / name for name in ('crop_fix.S', aspect)]
    if plan['xm6_dsp_enabled'] and 'af-runtime' in plan['core_services']:
        req.append(CORE2.with_name('text_z8c2pose_0x42124500.bin' if 'pose18' in plan['zone_modules'] else 'text_z8c2reid_0x42124500.bin'))
    if plan['xm6_dsp_enabled'] and 'photo-pipeline' in plan['core_services']:
        req += [
            r / 'core/runtime/photo/xm6_coexist/text_z8fx_0x418c4580.bin',
            r / 'core/runtime/photo/xm6_coexist/rodata_idm_0x0003bc40.bin',
            r / 'core/runtime/photo/xm6_coexist/coexist_manifest.json',
        ]
    if plan['font_cjk_enabled']:
        font = cjk_font_path(font_path)
        if font == BUNDLED_CJK_FONT:
            req.append(font.with_name('OFL.txt'))
        req += [
            font,
            r / 'core/font-cjk/build_cjk_hif.py',
            r / 'core/font-cjk/patch_v68.py',
            r / 'core/font-cjk/v68_patch_code.c',
        ]
    if 'lut-engine' in plan['core_services']:
        req.extend(r / 'core/runtime/lut' / rel for rel in (
            'cube.c', 'cube_frame.c', 'cube_frame_neon.c', 'layer0_color.c', 'layer0_color_neon.c',
            'lut_runtime.c', 'photo_catalog.c', 'photo_journal.c', 'photo_worker.c', 'photo_text.c',
            'photo_menu.h', 'photo_service.h', 'photo_text.h'))
        if plan['lut_3d_enabled']:
            req.extend(r / 'modules/lut-3d/lut_menu' / rel for rel in (
                'photo_ui.c', 'photo_menu_ro_tables.c', 'gen_photo_menu_tables.py'))
    else:
        req.append(r / 'modules/lut-3d/stub/lut_stub.c')
    if plan.get('usb_diag_enabled'):
        req += [
            r / 'modules/usb-diag/el1/z8_nf_ptp.c',
            r / 'modules/usb-diag/el1/z8_nf_ptp_trampoline.S',
            r / 'modules/usb-diag/host/z8_nf_probe.py',
        ]
    else:
        req += [
            r / 'modules/usb-diag/stub/usb_diag_stub.c',
        ]
    if plan.get('bird_af_enabled'):
        req += [r / 'modules/bird-af' / name for name in (*BIRD_AF_UNITS, *BIRD_AF_PARTS)]
    else:
        req += [
            r / 'modules/bird-af/stub/bird_af_stub.c',
        ]
    for mid, manifest in load_manifests(r).items():
        if mid in plan['zone_modules']:
            req += [r / 'modules' / mid / name for name in manifest['units']]
    req += [r / 'core/runtime/features' / name for name in FEATURE_UNITS]
    req += [r / 'core/runtime/boot_zone' / name for name in (*BOOT_ZONE_UNITS, 'boot_zone.h')]
    if plan['compat_nfp_enabled']:
        req += [
            r / 'compat/nfp/relocate_nfp.py',
            r / 'compat/nfp/apply_nfp.py',
        ]
    if plan.get('compat_spaf_enabled'):
        req += [
            r / 'compat/spaf/relocate_spaf.py',
            r / 'compat/spaf/NOTICE.md',
        ]
    if 'card-wav' in plan.get('enabled_modules', ()):
        req += [
            r / 'modules/card-wav/gen_tables.py',
            r / 'modules/card-wav/NOTICE.md',
        ]
    if plan.get('compat_wav_enabled'):
        req += [
            r / 'compat/wav/relocate_wav.py',
            r / 'compat/wav/livefix.py',
            r / 'compat/wav/layout.py',
            r / 'compat/wav/hot.py',
            r / 'compat/wav/hot.inc',
            r / 'compat/wav/safe_gate.py',
            r / 'compat/wav/safe_gate.S',
            r / 'compat/wav/abi.c',
            r / 'compat/wav/NOTICE.md',
        ]
    return req


def parse_pages_def(text: str, defines: set[str] | frozenset[str] = frozenset()) -> list[str]:
    """Extract active Z8UI_PAGE source paths from pages.def, honoring #ifdef/#ifndef/#else/#endif."""
    active_stack: list[bool] = []
    sources: list[str] = []
    for raw in text.splitlines():
        line = raw.strip()
        if line.startswith('#ifdef '):
            sym = line[7:].strip().split()[0]
            active_stack.append(sym in defines)
        elif line.startswith('#ifndef '):
            sym = line[8:].strip().split()[0]
            active_stack.append(sym not in defines)
        elif line == '#else':
            if active_stack:
                active_stack[-1] = not active_stack[-1]
        elif line == '#endif':
            if active_stack:
                active_stack.pop()
        elif all(active_stack):
            m = re.match(r'^Z8UI_PAGE\(.*"([^"]+)"\)$', line)
            if m and m.group(1) not in sources:
                sources.append(m.group(1))
    return sources


def ui_page_sources(defines: set[str] | frozenset[str] = frozenset()) -> list[str]:
    """Menu page files listed in core/ui/pages.def for the active defines, each once."""
    text = (REPO_ROOT / 'core/ui/pages.def').read_text(encoding='utf-8')
    return parse_pages_def(text, defines)


Z8UI_EXPECTED_LVGL_VERSION = (9, 6, 1)
Z8UI_REQUIRED_DIRS = ('lvgl', 'port', 'draw_openvg', 'adapter', 'tests')


def validate_z8ui_checkout(z8ui_dir: Path | None) -> list[str]:
    """Validate an external Z8UI checkout directory layout and LVGL v9.6.1 pin."""
    if z8ui_dir is None:
        return ['--with-z8ui <path> is required when --ui-backend lvgl is selected']
    root = Path(z8ui_dir)
    if not root.is_dir():
        return [f'Z8UI directory not found: {root}']
    errors: list[str] = []
    for sub in Z8UI_REQUIRED_DIRS:
        if not (root / sub).is_dir():
            errors.append(f'Z8UI missing required directory: {sub}/')
    ver_h = root / 'lvgl/include/lvgl/lv_version.h'
    if not ver_h.is_file():
        errors.append('Z8UI missing LVGL version header: lvgl/include/lvgl/lv_version.h')
    else:
        text = ver_h.read_text(encoding='utf-8', errors='replace')
        found = {}
        for part in ('MAJOR', 'MINOR', 'PATCH'):
            m = re.search(rf'^#define\s+LVGL_VERSION_{part}\s+(\d+)\b', text, re.M)
            if m:
                found[part] = int(m.group(1))
        actual = (found.get('MAJOR'), found.get('MINOR'), found.get('PATCH'))
        if actual != Z8UI_EXPECTED_LVGL_VERSION:
            exp_s = '.'.join(str(x) for x in Z8UI_EXPECTED_LVGL_VERSION)
            errors.append(f'Z8UI LVGL version mismatch: expected {exp_s}, found {actual}')
    bridge_c = root / 'adapter/z8ui_z8ext_bridge.c'
    if not bridge_c.is_file():
        errors.append('Z8UI missing bridge adapter: adapter/z8ui_z8ext_bridge.c')
    else:
        bridge_text = bridge_c.read_text(encoding='utf-8', errors='replace')
        if 'VIEW_BIRD' not in bridge_text:
            errors.append(
                'Z8UI checkout is too old (missing VIEW_BIRD support in adapter/z8ui_z8ext_bridge.c; '
                'requires GoldJohnKing/Z8UI >= e26e6f2)'
            )
    return errors


def check_paths_for_plan(plan: dict, *, font_path: Path | None = None, with_z8ui_repo: Path | None = None) -> list[str]:
    missing = [str(p.relative_to(REPO_ROOT) if p.is_relative_to(REPO_ROOT) else p)
               for p in required_paths_for_plan(plan, font_path=font_path) if not p.is_file()]
    if plan.get('ui_backend') == 'lvgl':
        for extra in (
            REPO_ROOT / 'core/ui/z8ui_entry_abi.h',
            REPO_ROOT / 'core/ui/z8ui_shared_host.h',
            REPO_ROOT / 'core/ui/z8ui_shared_host.c',
            REPO_ROOT / 'modules/face-priority/ui/z8_face_lvgl_adapter.c',
            REPO_ROOT / 'modules/face-priority/ui/z8_face_lvgl_bridge.h',
            REPO_ROOT / 'modules/face-priority/ui/z8_face_lvgl_bridge.c',
        ):
            if not extra.is_file():
                missing.append(str(extra))
        missing.extend(validate_z8ui_checkout(with_z8ui_repo))
    return missing


def _compile_z8ui_objects(
    z8ui_dir: Path,
    obj_dir: Path,
    live_clang: str,
    cc_pool: _ParallelCompiler,
) -> list[Path]:
    """Compile freestanding AArch64 EL1 Z8UI (LVGL + OpenVG) objects for automatic feature_zone linking."""
    z8ui_root = Path(z8ui_dir).resolve()
    ui_sdk = REPO_ROOT / 'ui/sdk'
    ui_rt = REPO_ROOT / 'ui/runtime'
    if not ui_sdk.is_dir():
        raise FileNotFoundError(f'Missing ui/ submodule ({ui_sdk}); run: git submodule update --init -- ui')

    lvgl_dirs = (
        'lvgl/src/core', 'lvgl/src/display', 'lvgl/src/indev', 'lvgl/src/misc',
        'lvgl/src/tick', 'lvgl/src/font', 'lvgl/src/image', 'lvgl/src/fs',
        'lvgl/src/stdlib/builtin', 'lvgl/src/stdlib', 'lvgl/src/osal',
        'lvgl/src/layouts/flex', 'lvgl/src/layouts', 'lvgl/src/themes/default',
        'lvgl/src/themes', 'lvgl/src/widgets/label', 'lvgl/src/widgets/button',
        'lvgl/src/widgets/list', 'lvgl/src/widgets/switch', 'lvgl/src/widgets/line',
        'lvgl/src/widgets/image', 'lvgl/src/widgets/bar', 'lvgl/src/widgets/slider',
        'lvgl/src/draw',
    )
    lvgl_srcs: list[Path] = [z8ui_root / 'lvgl/src/lv_init.c']
    for rel in lvgl_dirs:
        d = z8ui_root / rel
        if d.is_dir():
            lvgl_srcs.extend(sorted(d.glob('*.c')))
    for sub in ('lvgl/src/draw/convert', 'lvgl/src/misc/cache'):
        d = z8ui_root / sub
        if d.is_dir():
            lvgl_srcs.extend(sorted(d.rglob('*.c')))
    lvgl_srcs = sorted(set(lvgl_srcs))

    z8ui_incs = [
        '-I', str(z8ui_root / 'port'),
        '-I', str(z8ui_root / 'draw_openvg'),
        '-I', str(z8ui_root / 'adapter'),
        '-I', str(z8ui_root / 'lvgl'),
        '-I', str(z8ui_root / 'lvgl/include'),
        '-I', str(z8ui_root / 'lvgl/src'),
        '-DLV_CONF_INCLUDE_SIMPLE',
    ]
    z8ext_incs = [
        '-I', str(ui_sdk),
        '-I', str(REPO_ROOT / 'core/ui'),
        '-I', str(REPO_ROOT / 'core/font/include'),
        '-I', str(REPO_ROOT / 'core/include'),
        '-I', str(REPO_ROOT / 'core/display/include'),
        '-I', str(REPO_ROOT / 'core/layer0'),
        '-I', str(REPO_ROOT / 'core/runtime/ext_menu'),
        '-I', str(REPO_ROOT / 'modules/c64-slots/src'),
        '-I', str(REPO_ROOT / 'modules/sq-video/src'),
        '-I', str(REPO_ROOT / 'modules/filmsim-hdf/src/include'),
        '-I', str(REPO_ROOT / 'modules/live-photo/src/ui'),
        '-I', str(REPO_ROOT / 'modules/ai-af'),
        '-I', str(REPO_ROOT / 'modules/ai-af/include'),
        '-I', str(REPO_ROOT / 'modules/face-priority'),
        '-I', str(REPO_ROOT / 'modules/face-priority/include'),
        '-I', str(REPO_ROOT / 'modules/face-priority/integration'),
        '-I', str(REPO_ROOT / 'modules/face-priority/reid_engine'),
        '-I', str(REPO_ROOT / 'modules/face-priority/ui'),
    ]
    fw_cflags = [
        '--target=aarch64-none-elf', '-mcpu=cortex-a53', '-Oz', '-std=c11',
        '-ffreestanding', '-fno-builtin', '-fno-pic', '-fno-stack-protector',
        '-fno-unwind-tables', '-fno-asynchronous-unwind-tables',
        '-ffunction-sections', '-fdata-sections',
        '-mgeneral-regs-only', '-mstrict-align', '-moutline', '-mno-outline-atomics',
        '-DZ8_UI_DIRECT_PAINT=1',
        '-DZ8UI_DRAM_CTX_SLOT_VA=0xA11724500ULL',
        '-DZ8UI_HAS_FACE_ADAPTER=1',
        '-Wall', '-Wextra', '-Wno-unused-parameter', '-Wno-unused-function',
        *z8ui_incs, *z8ext_incs,
    ]

    z8ui_srcs = [
        *lvgl_srcs,
        z8ui_root / 'port/z8ui_font.c',
        z8ui_root / 'port/z8ui_port.c',
        z8ui_root / 'port/z8ui_backend.c',
        z8ui_root / 'port/z8ui_entry.c',
        z8ui_root / 'draw_openvg/z8ui_draw_openvg.c',
        z8ui_root / 'adapter/z8ui_page_lvgl.c',
        z8ui_root / 'adapter/z8ui_face_lvgl.c',
        z8ui_root / 'adapter/z8ui_z8ext_bridge.c',
        ui_rt / 'z8_present.c',
        ui_rt / 'z8_output.c',
        ui_rt / 'z8_refresh.c',
        REPO_ROOT / 'core/ui/z8_present_scene.c',
        REPO_ROOT / 'core/ui/z8_present_native.c',
        REPO_ROOT / 'core/ui/z8ui_shared_host.c',
        REPO_ROOT / 'modules/face-priority/ui/z8_face_lvgl_adapter.c',
        REPO_ROOT / 'modules/face-priority/ui/z8_face_lvgl_bridge.c',
    ]
    objs: list[Path] = []
    for idx, src in enumerate(z8ui_srcs):
        o = obj_dir / f'v71nf_z8ui_{idx:03d}_{src.name}.o'
        objs.append(o)
        cc_pool.add([live_clang, *fw_cflags, '-c', str(src), '-o', str(o)], o)
    tramp_o = obj_dir / 'v71nf_z8ui_tramp_vg.o'
    objs.append(tramp_o)
    cc_pool.add([live_clang, '--target=aarch64-none-elf', '-mcpu=cortex-a53',
                 '-c', str(z8ui_root / 'draw_openvg/z8ui_vg_trampoline.S'), '-o', str(tramp_o)], tramp_o)
    return objs

def _build_cardslot_cave(clang: str, out_dir: Path) -> Path:
    out_dir.mkdir(parents=True, exist_ok=True)
    src_path = REPO_ROOT / 'core/runtime/cardslot/cardslot.c'
    cave_base, cave_end = 0x401FE300, 0x401FEB00
    wrappers = {
        'open':    (0x402DD4F8, 'str x22, [sp, #-0x30]!',     'f60f1df8'),
        'remove':  (0x402DDA4C, 'str x20, [sp, #-0x20]!',     'f40f1ef8'),
        'rename':  (0x402DD9FC, 'stp x21, x20, [sp, #-0x20]!', 'f553bea9'),
        'opendir': (0x402DDC6C, 'stp x21, x20, [sp, #-0x20]!', 'f553bea9'),
        'mkdir':   (0x402DDBDC, 'str x20, [sp, #-0x20]!',     'f40f1ef8'),
        'read':    (0x402DD6C8, 'stp x25, x24, [sp, #-0x40]!', 'f963bca9'),
        'write':   (0x402DD78C, 'sub sp, sp, #0x60',          'ff8301d1'),
    }
    tramp = ['.section .text.tramp,"ax"']
    defs = {}
    for name, (entry, insn, _) in wrappers.items():
        tramp += [f'.globl o_{name}', '.balign 4', f'o_{name}:', '  ' + insn, f'  b BODY_{name}']
        defs['BODY_' + name] = entry + 4
    (out_dir / 'tramp.s').write_text('\n'.join(tramp) + '\n', encoding='utf-8')
    (out_dir / 'cave.ld').write_text(
        f'SECTIONS {{\n  . = {cave_base:#x};\n'
        '  .text : { *(.text.tramp) *(.text*) }\n'
        f'  .paths {CS_PATHS:#x} : {{ *(.paths) *(.rodata*) }}\n'
        '  /DISCARD/ : { *(.comment) *(.note*) *(.ARM.attributes) *(.data*) *(.bss*) }\n}\n',
        encoding='utf-8',
    )
    cflags = [
        '--target=aarch64-none-elf', '-Oz', '-ffreestanding', '-fno-builtin',
        '-fno-stack-protector', '-mgeneral-regs-only', '-mstrict-align', '-fno-pic',
        '-fno-asynchronous-unwind-tables', '-fno-unwind-tables', '-mno-outline-atomics',
        '-Wall', '-Wextra', '-Werror',
    ]
    subprocess.run([clang, *cflags, '-c', str(src_path), '-o', str(out_dir / 'c.o')], check=True)
    subprocess.run([clang, '--target=aarch64-none-elf', '-c', str(out_dir / 'tramp.s'), '-o', str(out_dir / 't.o')], check=True)
    ld_cmd = ['ld.lld', '-T', str(out_dir / 'cave.ld'), '-e', 'hook_open',
              '-o', str(out_dir / 'cave.elf'), str(out_dir / 't.o'), str(out_dir / 'c.o')]
    for k, v in defs.items():
        ld_cmd += ['--defsym', f'{k}={v:#x}']
    subprocess.run(ld_cmd, check=True)
    subprocess.run(['llvm-objcopy', '-O', 'binary', '--only-section=.text',
                    str(out_dir / 'cave.elf'), str(out_dir / 'cave.bin')], check=True)
    subprocess.run(['llvm-objcopy', '-O', 'binary', '--only-section=.paths',
                    str(out_dir / 'cave.elf'), str(out_dir / 'paths.bin')], check=True)
    paths = (out_dir / 'paths.bin').read_bytes()
    if not 0 < len(paths) <= CS_LIMIT - CS_PATHS or audit_split_llsc_raw(paths, CS_PATHS):
        raise ValueError(f'Invalid cardslot paths bank ({len(paths)} bytes)')
    cave = (out_dir / 'cave.bin').read_bytes()
    assert len(cave) <= cave_end - cave_base, f'cardslot cave overflow: {len(cave)}'
    nm = subprocess.check_output(['llvm-nm', '--defined-only', str(out_dir / 'cave.elf')], text=True)
    syms = {l.split()[2]: int(l.split()[0], 16) for l in nm.splitlines() if len(l.split()) == 3}
    if syms['o_open'] != 0x401FE300 or syms['o_opendir'] != 0x401FE318:
        raise ValueError('Physical FWEXT import trampolines moved')
    hooks = {}
    for name, (entry, insn, orig_hex) in wrappers.items():
        target = syms['hook_' + name]
        hooks[name] = {
            'entry': hex(entry), 'orig_insn': insn, 'orig_hex': orig_hex,
            'branch': enc_branch(entry, target, link=False).hex(), 'target': hex(target),
        }
    (out_dir / 'manifest.json').write_text(json.dumps({
        'schema': 'z8-extended.cardslot/v1',
        'paths_base': hex(CS_PATHS), 'paths_bytes': len(paths), 'paths_sha256': sha256_bytes(paths),
        'cave_base': hex(cave_base), 'cave_bytes': len(cave),
        'cave_sha256': sha256_bytes(cave), 'hooks': hooks,
    }, indent=2) + '\n', encoding='utf-8')
    return out_dir


def _parse_depfile(dep_text: str) -> list[str]:
    text = dep_text.replace('\\\r\n', ' ').replace('\\\n', ' ')
    m = re.search(r'(?<!\\):', text)
    if m:
        text = text[m.end():]
    deps: list[str] = []
    cur: list[str] = []
    i, n = 0, len(text)
    while i < n:
        ch = text[i]
        if ch == '\\' and i + 1 < n and text[i + 1] in (' ', '\t', '#', '$', '\\'):
            cur.append(text[i + 1])
            i += 2
            continue
        if ch in (' ', '\t', '\r', '\n'):
            if cur:
                deps.append(''.join(cur))
                cur.clear()
            i += 1
            continue
        cur.append(ch)
        i += 1
    if cur:
        deps.append(''.join(cur))
    seen: set[str] = set()
    return [d for d in deps if d and not (d in seen or seen.add(d))]


class _ParallelCompiler:
    """Thread-pool compiler with header-aware (-MD -MF) SHA-256 object cache."""

    def __init__(self, cache_dir: Path, compiler_version: str, *, use_cache: bool = True, max_workers: int = 0) -> None:
        self.cache_dir = cache_dir
        self.compiler_version = compiler_version
        self.use_cache = use_cache and os.environ.get('Z8_NO_CACHE', '0') != '1'
        self.max_workers = max_workers if max_workers > 0 else max(1, os.cpu_count() or 4)
        self.jobs: list[tuple[list[str], Path]] = []
        self._lock = threading.Lock()
        self._sha_memo: dict[str, tuple[int, str] | None] = {}
        self.sources: dict[Path, Path] = {}

    def _sig(self, path_str: str) -> tuple[int, str] | None:
        with self._lock:
            if path_str in self._sha_memo:
                return self._sha_memo[path_str]
        try:
            data = Path(path_str).read_bytes()
            sig: tuple[int, str] | None = (len(data), hashlib.sha256(data).hexdigest())
        except OSError:
            sig = None
        with self._lock:
            self._sha_memo[path_str] = sig
        return sig

    def add(self, cmd: list[str], out_obj: Path) -> Path:
        self.jobs.append((list(cmd), Path(out_obj)))
        self.sources[Path(out_obj)] = Path(cmd[cmd.index('-c') + 1])
        return Path(out_obj)

    def _key(self, cmd: list[str]) -> str:
        canon: list[str] = []
        skip = False
        for tok in cmd:
            if skip:
                skip = False
                continue
            if tok == '-o':
                skip = True
                continue
            canon.append(tok)
        return hashlib.sha256(json.dumps([self.compiler_version, canon], separators=(',', ':')).encode()).hexdigest()[:32]

    def _run_one(self, job: tuple[list[str], Path]) -> bool:
        cmd, out_obj = job
        out_obj.parent.mkdir(parents=True, exist_ok=True)
        if not self.use_cache:
            subprocess.run(cmd, check=True)
            return False
        key = self._key(cmd)
        meta_path = self.cache_dir / f'{key}.json'
        cached_o = self.cache_dir / f'{key}.o'
        if meta_path.is_file() and cached_o.is_file():
            try:
                deps = json.loads(meta_path.read_text(encoding='utf-8')).get('deps', {})
                if deps and all(
                    (sig := self._sig(dp)) is not None and sig[0] == exp[0] and sig[1] == exp[1]
                    for dp, exp in deps.items()
                ):
                    shutil.copy2(cached_o, out_obj)
                    return True
            except Exception:
                pass
        fd, dep_name = tempfile.mkstemp(prefix='z8ext_dep_', suffix='.d', dir=str(self.cache_dir))
        os.close(fd)
        dep_path = Path(dep_name)
        try:
            subprocess.run([*cmd, '-MD', '-MF', str(dep_path)], check=True)
            deps_map: dict[str, list] = {}
            if dep_path.is_file():
                for dp in _parse_depfile(dep_path.read_text(encoding='utf-8', errors='replace')):
                    rp = str(Path(dp).resolve())
                    sig = self._sig(rp)
                    if sig is not None:
                        deps_map[rp] = [sig[0], sig[1]]
            if deps_map and out_obj.is_file():
                tid = f'{os.getpid()}.{threading.get_ident()}'
                tmp_o = self.cache_dir / f'.{key}.{tid}.o.tmp'
                tmp_m = self.cache_dir / f'.{key}.{tid}.json.tmp'
                shutil.copy2(out_obj, tmp_o)
                os.replace(tmp_o, cached_o)
                tmp_m.write_text(json.dumps({'deps': deps_map}) + '\n', encoding='utf-8')
                os.replace(tmp_m, meta_path)
        finally:
            dep_path.unlink(missing_ok=True)
        return False

    def flush(self) -> dict[str, object]:
        if not self.jobs:
            return {'total': 0, 'hits': 0, 'compiled': 0, 'elapsed_s': 0.0}
        t0 = time.monotonic()
        if self.use_cache:
            self.cache_dir.mkdir(parents=True, exist_ok=True)
        batch = list(self.jobs)
        self.jobs.clear()
        hits = compiled = 0
        with ThreadPoolExecutor(max_workers=self.max_workers) as ex:
            for hit in ex.map(self._run_one, batch):
                if hit:
                    hits += 1
                else:
                    compiled += 1
        return {
            'total': len(batch),
            'hits': hits,
            'compiled': compiled,
            'workers': self.max_workers,
            'elapsed_s': round(time.monotonic() - t0, 3),
        }


def _wav_receipt(report: dict, payload: bytes, module: bytes | None) -> dict:
    """Pair byte counts with hashes for the upstream build and each final output."""
    receipt = {k: report[k] for k in (
        'feature', 'input_module_sha256', 'base_module_sha256', 'compiler',
        'z8x_text_head_restored', 'z8x_text_chain_target', 'z8x_chain_branch_va',
        'eg_before_bytes', 'eg_after_bytes', 'live_fix_enabled', 'live_done_hook_va',
        'live_buffer_gate_va', 'live_pcm_limit_bytes', 'wav_label_va', 'live_wanted_runtime_va',
        'live_wanted_va', 'live_buffer_target_va', 'layout', 'safe_entry_guards',
        'safe_guard_bytes', 'safe_guard_sha256', 'wav_rx_end', 'wav_executable_bytes',
        'wav_symbols', 'safe_sites') if k in report}
    for name, data in (('payload', payload), ('module', module)):
        for key in (name + '_bytes', name + '_sha256'):
            if key in report:
                receipt['upstream_' + key] = report[key]
        if data is not None:  # --main-only does not produce the final EG module.
            receipt[name + '_bytes'] = len(data)
            receipt[name + '_sha256'] = sha256_bytes(data)
    return receipt


def run_build(
    *,
    stock_pkg: Path,
    output_dir: Path,
    plan: dict,
    version: str = '04.71',
    tag: str = 'p1',
    live_clang_name: str = 'clang-21',
    movie_clang_name: str = 'clang-18',
    llvm_bin: Path | None = None,
    font_path: Path | None = None,
    with_nfp_repo: Path | None = None,
    with_nfp_bundle: Path | None = None,
    with_wav_repo: Path | None = None,
    with_spaf_repo: Path | None = None,
    with_z8ui_repo: Path | None = None,
    bird_spaf_gates: bool = False,
    main_only: bool = False,
    ui_direct_paint: bool = False,
    jobs: int = 0,
    no_cache: bool = False,
) -> dict:
    """Execute full Stage 0-4 modular build from official Z_8_0311.bin."""
    if os.name != 'posix':
        raise RuntimeError('From-source AArch64 compilation requires Linux, WSL2, or POSIX LLVM 21 toolchain')

    enabled = set(plan['enabled_modules'])
    af_runtime = 'af-runtime' in plan['core_services']
    face_enabled = 'face-priority' in enabled
    selection_flags = native.compile_flags(plan)
    ui_direct_paint = bool(ui_direct_paint or plan.get('ui_direct_paint'))
    missing = check_paths_for_plan(plan, font_path=font_path, with_z8ui_repo=with_z8ui_repo)
    if missing:
        raise FileNotFoundError(f'Missing inputs for build plan: {missing[:5]}')
    if plan['font_cjk_enabled']:
        fp = cjk_font_path(font_path)
        font_sha = cjk_font_digest(fp)

    live_clang, live_clang_ver = find_compiler(live_clang_name, 21)
    opt_movie = find_optional_compiler(movie_clang_name, 18)
    movie_clang = opt_movie[0] if opt_movie else live_clang

    lbin = (llvm_bin or Path(live_clang).parent).resolve()
    os.environ['PATH'] = str(lbin) + os.pathsep + os.environ['PATH']
    for tool in ('ld.lld', 'llvm-nm', 'llvm-objcopy', 'llvm-objdump', 'llvm-readelf'):
        if not shutil.which(tool):
            raise RuntimeError(f'Missing LLVM tool on PATH: {tool}')

    out = output_dir.resolve()
    out.mkdir(parents=True, exist_ok=True)
    cc_pool = _ParallelCompiler(
        cache_dir=out / '.obj_cache',
        compiler_version=live_clang_ver,
        use_cache=not no_cache,
        max_workers=jobs,
    )
    if not shutil.which('clang-21'):
        shim_dir = out / '_tool_shims'
        shim_dir.mkdir(exist_ok=True)
        shim = shim_dir / 'clang-21'
        if not shim.exists():
            shim.symlink_to(live_clang)
        os.environ['PATH'] = str(shim_dir) + os.pathsep + os.environ['PATH']

    # ── Stage 0: Pure-EL1 Base + Self-Contained Modules (+ Optional External NFP) ──
    print('=== [Stage 0] Decoding stock Z_8_0311.bin via standalone core/package ===', flush=True)
    s0 = out / 'stage0'
    s0.mkdir(parents=True, exist_ok=True)
    (s0 / 'objects').mkdir(exist_ok=True)

    pkg = Z8Package.from_stock_file(stock_pkg)
    stock = pkg.main
    stock_main_path = s0 / 'stock.main'
    stock_main_path.write_bytes(stock)
    assert len(stock) == MAIN_BYTES and sha256_bytes(stock) == STOCK_MAIN_SHA256
    img = bytearray(stock)
    if problems := audit_resources():
        raise ValueError('Resource registry: ' + '; '.join(problems[:12]))
    ledger = WriteLedger(stock, areas_for_plan(plan))

    # Optional external NFP v0.5.2 compatibility composition (NON-FORK)
    nfp_receipt = None
    if plan['compat_nfp_enabled']:
        bundle_dir = with_nfp_bundle
        if bundle_dir is None:
            if with_nfp_repo is None:
                raise ValueError('compat/nfp enabled: pass --with-nfp <upstream-repo> or --with-nfp-bundle <dir>')
            print('=== [Stage 0 / compat/nfp] Relocating external upstream NikonFirmwarePatch v0.5.2 ===', flush=True)
            reloc_mod = load_mod('z8ext_relocate_nfp', REPO_ROOT / 'compat/nfp/relocate_nfp.py')
            bundle_dir = reloc_mod.build_relocated_bundle(with_nfp_repo, stock_main_path, s0 / 'nfp_relocated')
        apply_nfp = load_mod('z8ext_apply_nfp', REPO_ROOT / 'compat/nfp/apply_nfp.py')
        nfp_receipt = apply_nfp.apply(img, bundle_dir=bundle_dir)
        end = apply_nfp.compact_language_blocks(img)
        apply_nfp.verify_contract(img)
        from core.pipeline.share_tables import share as share_lang_tables
        share_lang_tables(img)
        print(f"  [compat/nfp] Interned language blocks end at {end:#x}", flush=True)
        print(f"  [compat/nfp] Applied relocated NFP v0.5.2 ({nfp_receipt['applied_v052_windows']} windows, 0 collisions)", flush=True)
        ledger.step('compat:nfp', img)

    # Self-contained C64 + Portrait tools (zero dependency on z8-qemu)
    c64_tools = REPO_ROOT / 'modules/c64-slots/tools'
    portrait_tools = REPO_ROOT / 'modules/portrait-video/tools'
    sys.path[:0] = [str(c64_tools), str(portrait_tools)]
    from core.pipeline.slot_placement import EarlyPool, install_storage

    early = EarlyPool(plan, ledger)
    portrait_enabled = 'portrait-video' in enabled
    c64_enabled = 'c64-slots' in enabled
    if portrait_enabled:
        from z8_orientation_unlock import build_plan as build_portrait_plan
        orientation = build_portrait_plan(stock, video=True, video_portrait=True, video_file_rotation=True)['image']
        combine(stock, img, orientation, 'portrait')
        ledger.step('module:portrait-video', img)

    live_enabled = 'live-photo' in plan['enabled_modules']
    photo_enabled = 'photo-pipeline' in plan['core_services']
    photo_dir = REPO_ROOT / 'core/runtime/photo'
    sq_enabled = 'sq-video' in plan['enabled_modules']
    # GUI object pool 1: 140 -> 240
    gui_pool_t = 0x4B13000 + (0xA0282C1A0 - 0xA02808000)
    cnt, cur, size, pad = struct.unpack_from('<HHHH', img, gui_pool_t)
    d0, u0 = struct.unpack_from('<QQ', img, gui_pool_t + 8)
    assert (cnt, size, d0, u0) == (140, 0x1C0, 0xA03296950, 0xA032A5E50)
    struct.pack_into('<HHHHQQ', img, gui_pool_t, 240, cur, 0x1C0, pad, 0xA116F0000, 0xA116F0000 + 240 * 0x1C0)
    assert img[0x40399DCC - BASE:0x40399DCC - BASE + 4].hex() == '88a78052'
    assert img[0x40399DD4 - BASE:0x40399DD4 - BASE + 4].hex() == '8811a072'
    assert img[0x40399DDC - BASE:0x40399DDC - BASE + 4].hex() == '003c8552'
    img[0x40399DCC - BASE:0x40399DCC - BASE + 4] = bytes.fromhex('08b48052')
    img[0x40399DDC - BASE:0x40399DDC - BASE + 4] = bytes.fromhex('00a08552')
    ledger.step('core', img)

    slots = install_storage(early, stock, img, c64_enabled)
    portrait_layout = {}
    if portrait_enabled:
        pg_mod = load_mod('z8ext_portrait_gate', portrait_tools / 'portrait_gate_patch.py')
        payload = load_mod('z8ext_portrait_pb', portrait_tools.parent / 'portrait_pb/patch_portrait_pb.py')
        for pname in ('TKHD_POSE', 'TKHD_NEXT', 'POLICY_AND', 'POLICY_NEXT'):
            pa, phx = pg_mod.SITES[pname]
            assert img[pa - BASE:pa - BASE + 4].hex() == phx
        pg_defs = {k: v[0] for k, v in pg_mod.SITES.items()}
        pg_source = '.globl _start\n_start:\n' + pg_mod.CAVE_ASM[pg_mod.CAVE_ASM.index('tkhd:'):]
        measured, _ = pg_mod.asm(pg_source, BASE, pg_defs, clang=live_clang)
        gate = early.alloc('portrait-video', 'gate', len(measured))
        pg_cave, pg_syms = pg_mod.asm(pg_source, gate, pg_defs, clang=live_clang)
        assert len(pg_cave) == len(measured) and not any(img[gate - BASE:gate - BASE + len(pg_cave)])
        img[gate - BASE:gate - BASE + len(pg_cave)] = pg_cave
        for site, name in (('TKHD_POSE', 'tkhd'), ('POLICY_AND', 'policy')):
            pa = pg_mod.SITES[site][0]
            img[pa - BASE:pa - BASE + 4] = pg_mod.branch(pa, pg_syms[name])
        pb_bytes = len(payload.build_cave()[0])
        pb_at = early.alloc('portrait-video', 'playback', pb_bytes)
        portrait_layout.update(portrait_gate_start=gate, portrait_pb_start=pb_at, portrait_pb_limit=pb_at + pb_bytes)

        osd_a, osd_b, osd_n, osd_r = 0x43A21A70, 0x43A3CE90, 644, 68
        ta = bytearray(img[osd_a - BASE:osd_a - BASE + osd_n * osd_r])
        for idx in range(osd_n):
            if struct.unpack_from('<I', ta, idx * osd_r + 56)[0] == 0x1F41:
                struct.pack_into('<4h', ta, idx * osd_r + 32, 252, 368, 414, 450)
        img[osd_a - BASE:osd_a - BASE + osd_n * osd_r] = ta
        img[osd_b - BASE:osd_b - BASE + osd_n * osd_r] = ta

        # Portrait V50 layout and V52/V53 overlays
        v50_layout = load_mod('z8ext_v50_layout', portrait_tools / 'video_layout_v2.py')
        for address, fields, landscape, _ in v50_layout.rows(stock):
            if any(fields[8:10]) or not any(fields[6:8]):
                continue
            packed = struct.pack('<4h', *v50_layout.portrait_rect(fields[14], landscape))
            for delta in (0, 0x1B420):
                at = address + delta + 32 - BASE
                img[at:at + 8] = packed
        hist_s, hist_e = 0x4041B248 - BASE, 0x4041B2C4 - BASE
        assert bytes(img[hist_s:hist_e]) == stock[hist_s:hist_e]
        img[hist_s:hist_e] = HIST_CODE_V50
        ledger.step('module:portrait-video', img)

    if portrait_enabled:
        p52_dir = REPO_ROOT / 'modules/portrait-video/overlay52'
        sys.path.insert(0, str(p52_dir))
        import apply_portrait52 as ap52_mod
        import lcd_layout as lcd52_mod
        pre_p52 = bytes(img)
        ap52_mod.PIN = sha256_bytes(pre_p52)
        p52_edits = ap52_mod.make_edits(pre_p52)
        for x in lcd52_mod.plan(pre_p52):
            a = x['address']
            old_rec = pre_p52[a - BASE:a - BASE + 68]
            new_rec = bytearray(old_rec)
            struct.pack_into('<4h', new_rec, 32, *x['new'])
            p52_edits.append(dict(x, address=hex(a), expected=old_rec.hex(), replacement=bytes(new_rec).hex()))
        for e in p52_edits:
            o = int(e['address'], 16) - BASE
            assert bytes(img[o:o + 68]) == bytes.fromhex(e['expected'])
            img[o:o + 68] = bytes.fromhex(e['replacement'])

        p53_dir = REPO_ROOT / 'modules/portrait-video/overlay53'
        sys.path.insert(0, str(p53_dir))
        import portrait53 as p53_mod
        pre_p53 = bytes(img)
        p53_mod.PIN = sha256_bytes(pre_p53)
        img_p53, _ = p53_mod.apply(pre_p53, pre_p53)
        img = bytearray(img_p53)

        ledger.step('module:portrait-video', img)

    # Crop and aspect fixes are for the Live Photo frame sizes, independently of vertical video.
    if live_enabled:
        crop_dir = REPO_ROOT / 'modules/portrait-video/crop-fix'
        with tempfile.TemporaryDirectory() as td:
            aspect = 'aspect_fix.S' if plan['compat_nfp_enabled'] else 'aspect_fix_stock.S'
            for src, hook, defs in [
                ('crop_fix.S', 0x40CF7D08, ['--defsym=fw_crop_resume=0x40cf7d0c']),
                (aspect, 0x407138D0, []),
            ]:
                if hook == 0x40CF7D08:
                    assert img[hook - BASE:hook - BASE + 4].hex() == '692a0079'
                measured = assemble_flat(live_clang, crop_dir / src, BASE, defs, Path(td))
                start = early.alloc('live-photo', Path(src).stem, len(measured), 8)
                code = assemble_flat(live_clang, crop_dir / src, start, defs, Path(td))
                assert len(code) == len(measured) and not any(img[start - BASE:start - BASE + len(code)])
                img[start - BASE:start - BASE + len(code)] = code
                img[hook - BASE:hook - BASE + 4] = enc_branch(hook, start, link=False)
        ledger.step('module:live-photo', img)

    # EVF Pool #6 superset (0x1C2000) + C64 i-menu UI + optional XM6 DSP
    for addr, old_ws, new_w in [
        (0x40CF4620, (0x5283000D, 0x529B000D, 0x5284000D), 0x5284000D),
        (0x40CF4630, (0x72A002AD, 0x72A0030D, 0x72A0038D), 0x72A0038D),
    ]:
        off = addr - BASE
        assert struct.unpack_from('<I', img, off)[0] in old_ws
        struct.pack_into('<I', img, off, new_w)
    ledger.step('core', img)

    if c64_enabled:
        import patch_c64_imenu_ui
        ui = patch_c64_imenu_ui.apply(img, slots['layout'], slots['ui_base'])
        ui_symbols = ui['rx_cave']['code']['symbols']
        ledger.step('module:c64-slots', img)

    core2 = load_mod('z8ext_core2', CORE2)
    use_pose = 'pose18' in plan['zone_modules']
    if plan['xm6_dsp_enabled'] and photo_enabled:
        patch_xm6 = load_mod('z8ext_patch_xm6', REPO_ROOT / 'core/runtime/photo/patch_xm6_elf0_stage0.py')
        xm6_meta = patch_xm6.apply(img, payload_dir=REPO_ROOT / 'core/runtime/photo/xm6_coexist')
        patch_xm6.verify(img, xm6_meta)
        ledger.step('core', img)
    if plan['xm6_dsp_enabled'] and af_runtime:
        core2.apply(img, pose=use_pose)
        ledger.step('core', img)

    # Pure-EL1 z8_display_lib (0x401A0000..0x401A3000) + cardslot (0x401FE300).
    # pb-fix37 (0x40196000..0x4019F020) is linked in Stage 1 right after payload.elf
    # so it can import z8_pbface_* / z8_p0_direct_* directly; Stage 0 links z8_display_lib
    # against 5 deterministic placeholder addresses inside 0x40196000..0x40196014, which
    # Stage 1 relocates to the exact linked pb_output_* targets.
    use_z8ui_lvgl = (plan.get('ui_backend') == 'lvgl')
    display_flags = (
        selection_flags + (['-DZ8_UI_DIRECT_PAINT=1'] if ui_direct_paint else [])
        + (['-DZ8_UI_LVGL=1'] if use_z8ui_lvgl else [])
    )
    common_cflags = [
        *display_flags,
        '--target=aarch64-none-elf', '-mcpu=cortex-a53', '-Oz', '-ffreestanding', '-fno-builtin',
        '-fno-stack-protector', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables',
        '-mgeneral-regs-only', '-mstrict-align', '-moutline', '-mno-outline-atomics',
        '-ffunction-sections', '-fdata-sections', '-Wall', '-Wextra', '-Werror',
    ]
    pb_dir = REPO_ROOT / 'core/runtime/pb-fix37'
    disp_dir = REPO_ROOT / 'core/display'
    inc_dir = REPO_ROOT / 'core/include'
    disp_inc = disp_dir / 'include'

    disp_objs = []
    for name in ('memory.c', 'scene.c', 'native_vg_call.S', 'native_display.c',
                 'display_profile.c', 'fx_glyph_export.c', 'slots_shutdown.c'):
        o = s0 / 'objects' / f'disp_{name}.o'
        disp_objs.append(o)
        if name.endswith('.S'):
            cmd = [live_clang, '--target=aarch64-none-elf', '-mcpu=cortex-a53', '-c', str(disp_dir / name), '-o', str(o)]
        else:
            extra = ['-DFX_FREESTANDING'] if name == 'memory.c' else []
            cmd = [live_clang, *common_cflags, *extra, '-I', str(disp_inc), '-I', str(inc_dir),
                   '-c', str(disp_dir / name), '-o', str(o)]
        cc_pool.add(cmd, o)
    cc_pool.flush()

    pb_stub_addrs = {
        'pb_output_target_enabled':    0x40196000,
        'pb_output_target_enable':     0x40196004,
        'pb_output_backing_rectangle': 0x40196008,
        'pb_output_initialize_global': 0x4019600C,
        'pb_output_valid':             0x40196010,
    }
    ld0 = s0 / 'stage0_disp.ld'
    ld0.write_text(
        '\n'.join(f'{k} = {v:#x};' for k, v in pb_stub_addrs.items()) + """
ENTRY(fx_native_display_attach_global)
SECTIONS {
  . = 0x401a0000;
  .disp : {
    KEEP(*disp_display_profile.c.o(.rodata*))
    __disp_code_start = .;
    *disp_*.o(.text* .rodata*)
  }
  ASSERT(. <= 0x401a3000, "z8_display_lib overflow (0x401A3000..0x401B0000 reserved for .ai_core)")
  .data : { *(.data*) }
  .bss  : { *(.bss*) *(COMMON) }
  ASSERT(SIZEOF(.data) == 0 && SIZEOF(.bss) == 0, "no writable RX state")
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
""",
        encoding='utf-8',
    )
    elf0 = s0 / 'stage0_disp.elf'
    painter_exports = [
        'fx_native_display_attach_painter', 'fx_native_display_present_painter',
        'fx_native_display_attach',
    ] if ui_direct_paint else []
    keep_syms = [
        *painter_exports,
        'fx_memset', 'fx_memcpy', 'fx_memmove', 'fx_memcmp', 'fx_glyph',
        'fx_ram_copy', 'fx_ram_zero', 'fx_ram_equal',
        'fx_scene_validate', 'fx_native_vg_create_path',
        'fx_native_display_attach_global', 'fx_native_display_detach',
        'fx_native_display_global_ready', 'fx_native_display_capabilities',
        'fx_native_current_view',
        'fx_native_display_is_current', 'fx_native_display_is_current_locked',
        'fx_native_display_present', 'fx_native_display_profile',
        'fx_slots_shutdown', 'memcpy', 'memmove', 'memset', 'memcmp',
    ]
    subprocess.run(['ld.lld', '--gc-sections', *(f'--undefined={s}' for s in keep_syms),
                    '-T', str(ld0), *map(str, disp_objs), '-o', str(elf0)], check=True)
    nm0 = subprocess.check_output(['llvm-nm', '--defined-only', str(elf0)], text=True)
    s0_syms = {p[2]: int(p[0], 16) for l in nm0.splitlines() if len(p := l.split()) == 3}
    s0_syms.update(pb_stub_addrs)
    assert s0_syms['fx_native_display_profile'] == 0x401A0000
    disp_bin_path = s0 / 'disp.bin'
    subprocess.run(['llvm-objcopy', '-O', 'binary', '--only-section=.disp', str(elf0), str(disp_bin_path)], check=True)
    disp_blob = disp_bin_path.read_bytes()
    img[0x401A0000 - BASE:0x401A0000 - BASE + len(disp_blob)] = disp_blob

    cs_dir = _build_cardslot_cave(live_clang, s0 / 'cardslot')
    cs_man = json.loads((cs_dir / 'manifest.json').read_text(encoding='utf-8'))
    cs_paths = (cs_dir / 'paths.bin').read_bytes()
    if any(img[CS_PATHS - BASE:CS_LIMIT - BASE]):
        raise ValueError('Cardslot paths bank already occupied')
    img[CS_PATHS - BASE:CS_PATHS - BASE + len(cs_paths)] = cs_paths
    cs_cave = (cs_dir / 'cave.bin').read_bytes()
    img[0x401FE300 - BASE:0x401FE300 - BASE + len(cs_cave)] = cs_cave
    for h in cs_man['hooks'].values():
        at = int(h['entry'], 16)
        assert img[at - BASE:at - BASE + 4].hex() == h['orig_hex']
        img[at - BASE:at - BASE + 4] = bytes.fromhex(h['branch'])

    stamp_build_id(img)
    ledger.step('core', img)
    s0_main = s0 / 'stage0.main'
    s0_main.write_bytes(img)
    print(f'  [Stage 0 DONE] stage0.main SHA-256 = {sha256_bytes(img)}', flush=True)

    # ── Stage 1: Modular Pure-EL1 Payload (LUT enabled OR zero-overhead stub) ──
    print(f"=== [Stage 1] Compiling modular EL1 payload (lut-engine={'ON' if 'lut-engine' in plan['core_services'] else 'STUB'}, usb-diag={'ON' if plan.get('usb_diag_enabled') else 'OFF/STUB'}, automatic placement={', '.join(plan['enabled_modules']) or 'none'}) ===", flush=True)
    s1 = out / 'stage1'
    obj = s1 / 'objects'
    obj.mkdir(parents=True, exist_ok=True)

    live_src = REPO_ROOT / 'modules/live-photo/src'
    neon_scale = REPO_ROOT / 'modules/live-photo/neon_scale'
    filmsim_dir = REPO_ROOT / 'modules/filmsim-hdf'
    filmsim_src = filmsim_dir / 'src'
    layer0_dir = REPO_ROOT / 'core/layer0'
    lut_core_dir = REPO_ROOT / 'core/runtime/lut'
    lut_menu_dir = REPO_ROOT / 'modules/lut-3d/lut_menu'
    ext_menu_dir = REPO_ROOT / 'core/runtime/ext_menu'
    c64_src_dir = REPO_ROOT / 'modules/c64-slots/src'
    sq_src_dir = REPO_ROOT / 'modules/sq-video/src'
    ptp_src_dir = REPO_ROOT / 'modules/usb-diag/el1'
    ptp_stub_dir = REPO_ROOT / 'modules/usb-diag/stub'
    aio_src = REPO_ROOT / 'modules/ai-af'
    aio_inc = aio_src / 'include'
    aio_m1 = aio_src / 'm1'
    fp_src = REPO_ROOT / 'modules/face-priority'
    fp_ui = fp_src / 'ui'

    # 1a. Link only the units produced by the current FilmSim recipe.
    env_fs = dict(
        os.environ,
        FILMSIM_SRC=str(filmsim_src), SRC_FIX37_DIR=str(live_src),
        LAYER0_DIR=str(layer0_dir), LUT_CORE_DIR=str(lut_core_dir), LUT_MENU_DIR=str(lut_menu_dir),
        CORE_INC_DIR=str(inc_dir), DISPLAY_INC_DIR=str(disp_inc),
        OUT_DIR=str(obj), CC=live_clang,
    )
    filmsim_objs = [obj / 'filmsim_19-live_scale_neon.c.o']
    if photo_enabled:
        subprocess.run(['bash', str(photo_dir / 'build_photo_objs.sh'), *selection_flags],
                       env=env_fs, check=True)
        for name in (obj / 'filmsim.list').read_text().splitlines():
            o = obj / name
            if name.startswith('photo_'):
                cc_pool.sources[o] = photo_dir / name.split('-', 1)[1][:-2]
            filmsim_objs.append(o)
        filmsim_objs.sort()

    # 1b. NEON scaler
    cc_pool.add([
        live_clang, '--target=aarch64-none-elf', '-mcpu=cortex-a53', '-Oz', '-moutline', '-std=c11',
        '-ffreestanding', '-fno-builtin', '-fno-stack-protector',
        '-fno-unwind-tables', '-fno-asynchronous-unwind-tables',
        '-ffunction-sections', '-fdata-sections', '-mstrict-align', '-mno-outline-atomics',
        '-Wall', '-Wextra', '-Werror',
        '-I', str(neon_scale), '-I', str(live_src / 'capture'),
        '-c', str(neon_scale / 'live_scale_neon.c'),
        '-o', str(obj / 'filmsim_19-live_scale_neon.c.o'),
    ], obj / 'filmsim_19-live_scale_neon.c.o')

    # 1c. Live Photo, including the movie and playback callbacks.
    live_units = [
        'runtime.c', 'hooks.S',
        'capture/live_capture.c', 'capture/native_capture.c', 'capture/live_stream.c',
        'ui/live_ui.c',
        'codec/live_w5enc.c', 'codec/live_h264_idr.c', 'codec/live_mov.c', 'codec/live_jpeg.c',
        'codec/live_transaction.c', 'codec/mp_pack.c', 'codec/au_ring.c',
        'codec/preview_writer.c', 'codec/preview_reader.c', 'codec/live_hevc.c',
        'audio/live_audio.c', 'audio/live_audio_mov.c', 'audio/live_audio_native.c',
        'audio/live_audio_z8.c', 'audio/live_shutter_z8.c',
    ]
    live_objs = []
    if live_enabled:
        legacy = live_src.parent / 'legacy'
        movie_obj = obj / 'live_movie_hook.c.o'
        live_objs.append(movie_obj)
        cc_pool.add([movie_clang, '--target=aarch64-none-elf', '-ffreestanding', '-fno-builtin',
                     '-fno-stack-protector', '-mgeneral-regs-only', '-fno-pic', '-O1',
                     '-c', str(legacy / 'movie_hook.c'), '-o', str(movie_obj)], movie_obj)
        for name in ('liveplan.S', 'livefbh.S'):
            helper = obj / f'live_{name}.o'
            live_objs.append(helper)
            cc_pool.add([live_clang, '--target=aarch64-none-elf', '-c', str(legacy / name), '-o', str(helper)], helper)
    wav_flags = ['-DZ8_CARD_WAV=1'] if plan.get('compat_wav_enabled') else []
    for rel in live_units:
        o = obj / ('live_' + rel.replace('/', '_') + '.o')
        live_objs.append(o)
        cc_pool.add([
            live_clang, *display_flags, *(wav_flags if rel == 'ui/live_ui.c' else []),
            '--target=aarch64-none-elf', '-mcpu=cortex-a53', '-Oz', '-moutline',
            '-ffreestanding', '-fno-builtin',
            '-fno-stack-protector', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables',
            '-ffunction-sections', '-fdata-sections', '-mgeneral-regs-only', '-mstrict-align',
            '-mno-outline-atomics', '-DLA_WIDTH=1024', '-DLA_HEIGHT=680', '-DLA_RING_CAPACITY=96',
            '-DLA_SAMPLE_INTERVAL_US=25000', '-DLIVE_BITRATE=12000000', '-DLIVE_IDR_US=500000',
            '-DLIVE_ENCODE_SPEED=9', '-DLIVE_FILMSIM_POOL_HOOKS=1', '-Wall', '-Wextra', '-Werror',
            '-I', str(inc_dir), '-I', str(disp_inc), '-I', str(neon_scale), '-I', str(live_src),
            '-I', str(live_src / 'capture'), '-I', str(live_src / 'codec'),
            '-I', str(live_src / 'ui'), '-I', str(live_src / 'audio'),
            '-I', str(live_src / 'codec/freestanding'), '-I', str(layer0_dir),
            '-I', str(filmsim_src / 'runtime'), '-I', str(filmsim_src / 'include'),
            '-c', str(live_src / rel), '-o', str(o),
        ], o)

    # 1d. Core Layer 0 + optional LUT-3D (or zero-overhead stub)
    b1_common = [
        *selection_flags,
        '--target=aarch64-none-elf', '-mcpu=cortex-a53', '-std=c11', '-ffreestanding', '-fno-builtin',
        '-fno-stack-protector', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables',
        '-ffunction-sections', '-fdata-sections', '-mstrict-align', '-mno-outline-atomics',
        '-Wall', '-Wextra', '-Werror',
        '-I', str(inc_dir), '-I', str(layer0_dir), '-I', str(lut_core_dir),
        '-I', str(live_src / 'codec/freestanding'),
        '-I', str(filmsim_src / 'include'), '-I', str(filmsim_src / 'xm6'),
        '-I', str(filmsim_src / 'photo'), '-I', str(filmsim_src / 'pipeline'),
    ]
    b1_objs: list[Path] = []
    b2_objs: list[Path] = []
    for rel in ('neon_sentinel.c', 'photo_flight.c', 'smp.c', 'photo_workspace.c', 'layer0_provider.c'):
        o = obj / f'v71r7_b1_{rel}.o'
        b1_objs.append(o)
        cc_pool.add([live_clang, '-Oz', '-moutline', '-mgeneral-regs-only', *b1_common,
                     '-c', str(layer0_dir / rel), '-o', str(o)], o)
    o_hooks = obj / 'v71r7_b1_lut_hooks.S.o'
    b1_objs.append(o_hooks)
    cc_pool.add([live_clang, '--target=aarch64-none-elf', '-c', str(layer0_dir / 'lut_hooks.S'),
                 '-o', str(o_hooks)], o_hooks)

    if 'lut-engine' in plan['core_services']:
        for rel in ('cube.c', 'cube_frame.c', 'layer0_color.c', 'lut_runtime.c'):
            o = obj / f'v71r7_b1_{rel}.o'
            b1_objs.append(o)
            cc_pool.add([live_clang, '-Oz', '-moutline', '-mgeneral-regs-only', *b1_common,
                         '-c', str(lut_core_dir / rel), '-o', str(o)], o)
        for rel, opt in (('cube_frame_neon.c', '-Os'), ('layer0_color_neon.c', '-Oz')):
            o = obj / f'v71r7_b1_{rel}.o'
            b1_objs.append(o)
            cc_pool.add([live_clang, opt, '-moutline', *b1_common, '-c', str(lut_core_dir / rel), '-o', str(o)], o)
        b2_flags = [
            *selection_flags,
            '--target=aarch64-none-elf', '-mcpu=cortex-a53', '-Oz', '-moutline', '-std=c11', '-ffreestanding', '-fno-builtin',
            '-fno-pic', '-fno-stack-protector', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables',
            '-ffunction-sections', '-fdata-sections', '-mgeneral-regs-only', '-mstrict-align',
            '-mno-outline-atomics', '-Wall', '-Wextra', '-Werror',
            '-I', str(inc_dir), '-I', str(layer0_dir), '-I', str(lut_core_dir), '-I', str(lut_menu_dir),
        ]
        units = [lut_core_dir / rel for rel in ('photo_catalog.c', 'photo_journal.c', 'photo_text.c', 'photo_worker.c')]
        if plan['lut_3d_enabled']:
            units.extend(lut_menu_dir / rel for rel in ('photo_ui.c', 'photo_menu_ro_tables.c'))
        for src in units:
            rel = src.name
            o = obj / f'v71r7_b2_{rel}.o'
            b2_objs.append(o)
            cc_pool.add([live_clang, *b2_flags, '-c', str(src), '-o', str(o)], o)
    else:
        o_stub = obj / 'v71r7_b1_lut_stub.c.o'
        b1_objs.append(o_stub)
        cc_pool.add([live_clang, '-Oz', '-mno-outline', '-mgeneral-regs-only', *b1_common,
                     '-c', str(REPO_ROOT / 'modules/lut-3d/stub/lut_stub.c'), '-o', str(o_stub)], o_stub)

    # Modules with a module.json. The linker places them, see core/pipeline/zone.py.
    manifests = load_manifests(REPO_ROOT)
    zone_modules = plan['zone_modules']
    selected = {m: manifests[m] for m in zone_modules}
    feature_tables = obj / 'z8_feature_tables.c'
    icons = features.make_icons(REPO_ROOT, zone_modules, manifests, stock)
    feature_tables.write_text(
        features.generate_c(zone_modules, manifests, icons, max_root_rows=20 if use_z8ui_lvgl else features.MAX_ROOT_ROWS),
        encoding='utf-8',
    )
    absent_exports = obj / 'z8_absent_exports.S'
    absent_exports.write_text(absent_source(zone_modules, manifests), encoding='utf-8')
    # 1e. Ext menu + slotcard + pair_journal + optional usb-diag + sq-video + xm6_c2_probe
    ext_flags = [
        *display_flags,
        '--target=aarch64-none-elf', '-mcpu=cortex-a53', '-Oz', '-std=c11', '-ffreestanding', '-fno-builtin',
        '-fno-pic', '-fno-stack-protector', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables',
        '-ffunction-sections', '-fdata-sections', '-mgeneral-regs-only', '-mstrict-align',
        *wav_flags,
        '-moutline', '-mno-outline-atomics', '-Wall', '-Wextra', '-Werror',
        '-I', str(ext_menu_dir), '-I', str(REPO_ROOT / 'core/ui'), '-I', str(c64_src_dir), '-I', str(sq_src_dir),
        '-I', str(ptp_src_dir), '-I', str(inc_dir), '-I', str(disp_inc), '-I', str(REPO_ROOT / 'core/font/include'),
        '-I', str(filmsim_src / 'include'), '-I', str(layer0_dir), '-I', str(lut_core_dir),
        '-I', str(live_src / 'ui'), '-I', str(live_src / 'codec'), '-I', str(live_src / 'codec/freestanding'),
        '-I', str(filmsim_src / 'runtime'), '-I', str(live_src), '-I', str(live_src / 'capture'),
        '-I', str(fp_src), '-I', str(fp_src / 'include'), '-I', str(fp_src / 'integration'),
        '-I', str(fp_src / 'xm6_neupro'), '-I', str(fp_src / 'reid_engine'),
        '-I', str(fp_src / 'a1a'), '-I', str(fp_ui),
        '-I', str(aio_src), '-I', str(aio_inc), '-I', str(aio_m1),
        *(a for mid, m in manifests.items() for i in m['include'] for a in ('-I', str(REPO_ROOT / 'modules' / mid / i))),
    ]
    # The optional NFP patch changes the video row order and event addresses.
    # Compile the tables from this build's Stage 0, never from another profile.
    stage0_bytes = s0_main.read_bytes()
    sq_tables = s1 / 'sq_native_ro_tables.c'
    if sq_enabled:
        gen_sq = load_mod('z8ext_gen_sq', sq_src_dir / 'gen_sq_native_tables.py')
        tile_pack = load_mod('z8ext_tiles', sq_src_dir / 'pack_tiles.py')
        if tile_pack.generate() != (sq_src_dir / 'sq_tiles.h').read_text():
            raise ValueError('S&Q icon atlas is stale. Run pack_tiles.py')
        gen_sq.verify_preimages(stage0_bytes)
        gen_sq.video_source(stage0_bytes, plan['compat_nfp_enabled'])
        sq_tables.write_text(gen_sq.generate_c(stage0_bytes), encoding='utf-8')
    ext_objs: list[Path] = []
    ext_c_srcs: list[Path] = [
        *([REPO_ROOT / 'core/ui/z8_ui.c', *(REPO_ROOT / src for src in ui_page_sources())] if use_z8ui_lvgl else []),
        ext_menu_dir / 'ext_cfg.c',
        ext_menu_dir / 'ext_menu_ui.c',
        ext_menu_dir / 'ext_menu_ro_tables.c',
        *([c64_src_dir / 'slotcard.c'] if 'c64-slots' in enabled else []),
        *([REPO_ROOT / 'core/runtime/af_absent.c'] if not face_enabled else []),
        REPO_ROOT / 'core/runtime/media/dispatch.c',
        *([photo_dir / 'pool_hooks.c', photo_dir / 'native_files.c'] if live_enabled or photo_enabled else []),
        REPO_ROOT / 'core/runtime/media/input.c',
        REPO_ROOT / 'core/runtime/media/motion_reader.c',
        *media_selection.stub_sources(REPO_ROOT, plan),
        *([live_src / 'codec/pair_journal.c'] if live_enabled else []),
        (ptp_src_dir / 'z8_nf_ptp.c') if plan.get('usb_diag_enabled') else (ptp_stub_dir / 'usb_diag_stub.c'),
        *([sq_src_dir / 'sq_engine.c', sq_src_dir / 'sq_native_ui.c', sq_tables] if sq_enabled else []),
        fp_src / 'integration/z8_xm6_c2_probe.c',
        *([] if plan.get('bird_af_enabled') else [REPO_ROOT / 'modules/bird-af/stub/bird_af_stub.c']),
    ]
    bird_spaf = ['-DZ8_SPAF'] if bird_af_has_spaf(plan, bird_spaf_gates) else []
    bird_ui = ['-DZ8_BIRD_AF', *bird_spaf] if plan.get('bird_af_enabled') else []       # rows of modules/bird-af in the menu and in the list of f2
    for src_p in ext_c_srcs:
        o = obj / f'v71nf_ext_{src_p.name}.o'
        ext_objs.append(o)
        ui_flags = []
        if src_p.name == 'no_live.c' and not plan.get('usb_diag_enabled'):
            ui_flags.append('-DZ8_NO_USB_DIAG=1')
        if src_p.name == 'ext_cfg.c' and use_pose:
            ui_flags += ['-DZ8_WITH_POSE18=1', '-I', str(REPO_ROOT / 'modules/pose18/include')]
        if src_p.name == 'ext_menu_ui.c':
            ui_flags += features.settings_flags(selected)
            ui_flags.append(f'-DZ8_MENU_BUILD="{version}.{tag}"')
            if plan.get('bird_af_enabled'):
                ui_flags.append('-DZ8_BIRD_AF')
        cc_pool.add([live_clang, *ext_flags, *ui_flags, '-c', str(src_p), '-o', str(o)], o)
    ext_asm_srcs = [REPO_ROOT / 'core/runtime/media/dispatch.S', REPO_ROOT / 'core/runtime/media/input.S']
    if face_enabled:
        ext_asm_srcs.append(fp_ui / 'fp_f2_hooks.S')
    if sq_enabled:
        ext_asm_srcs.append(sq_src_dir / 'sq_hooks.S')
    if plan.get('usb_diag_enabled'):
        ext_asm_srcs.insert(0, ptp_src_dir / 'z8_nf_ptp_trampoline.S')
    for asm_p in ext_asm_srcs:
        o = obj / f'v71nf_ext_{asm_p.name}.o'
        ext_objs.append(o)
        cc_pool.add([live_clang, '--target=aarch64-none-elf', '-mcpu=cortex-a53',
                     *selection_flags, '-I', str(inc_dir), '-c', str(asm_p), '-o', str(o)], o)

    # Native Photo f2 Custom Controls (.fp_f2_menu) + P0 Re-ID (.face_reid_p0)
    fpf2_objs: list[Path] = []
    for rel in ('fp_f2_ui.c', 'fp_f2_ro_tables.c'):
        o = obj / f'v71nf_fpf2_{rel}.o'
        fpf2_objs.append(o)
        cc_pool.add([live_clang, *ext_flags, *bird_ui, '-c', str(fp_ui / rel), '-o', str(o)], o)
    reid_p0_objs: list[Path] = []
    o_fgeom = obj / 'v71nf_reid_z8_face_geom_v2.c.o'
    reid_p0_objs.append(o_fgeom)
    cc_pool.add([live_clang, *ext_flags, '-c', str(aio_src / 'z8_face_geom_v2.c'), '-o', str(o_fgeom)], o_fgeom)

    # 1e2. AI AF and VIP Face Priority use the shared feature zone.
    pose_flags = ['-DZ8_WITH_POSE18=1', '-I', str(REPO_ROOT / 'modules/pose18/include')] if use_pose else []
    fp_common = [
        *selection_flags,
        *pose_flags,
        '-DZ8_ENROLL_DETAIL=1',
        '--target=aarch64-none-elf', '-mcpu=cortex-a53', '-std=c11', '-ffreestanding', '-fno-builtin',
        '-fno-pic', '-fno-stack-protector', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables',
        '-ffunction-sections', '-fdata-sections', '-mstrict-align', '-moutline', '-mno-outline-atomics',
        '-Wall', '-Wextra', '-Werror',
        '-I', str(fp_src), '-I', str(fp_src / 'include'), '-I', str(fp_src / 'reid_engine'),
        '-I', str(fp_src / 'integration'), '-I', str(fp_src / 'xm6_neupro'), '-I', str(fp_src / 'a1a'),
        '-I', str(fp_src / 'bodynp'), '-I', str(fp_ui), '-I', str(aio_src), '-I', str(aio_inc), '-I', str(aio_m1),
        '-I', str(inc_dir), '-I', str(ext_menu_dir),
    ]
    aicore_objs: list[Path] = []
    for src_p, flags_u in [
        (fp_ui / 'z8_ai_bluebox.c', [*ext_flags, *pose_flags]),
        (fp_src / 'el1_hook/z8_faceprio_hook.c', ['-Oz', '-mgeneral-regs-only', *fp_common]),
        (fp_src / 'integration/z8_faceprio_worker.c', ['-Oz', '-mgeneral-regs-only', *fp_common]),
        *([(REPO_ROOT / 'core/runtime/af/worker.c', ['-Oz', '-mgeneral-regs-only', *fp_common])]
          if af_runtime and not face_enabled else []),
        (fp_src / 'reid_engine/z8_nv12_crop.c', ['-Oz', '-mgeneral-regs-only', *fp_common]),
        (fp_src / 'reid_engine/z8_reid_engine.c', ['-Oz', '-mgeneral-regs-only', *fp_common]),
        (fp_src / 'a1a/z8_land5_int8.c', ['-Oz', '-mgeneral-regs-only', '-DZ8_BAREMETAL_NEON_ONLY', *fp_common]),
        (fp_src / 'a1a/z8_sim_align.c', ['-Oz', '-mgeneral-regs-only', '-DZ8_BAREMETAL_NEON_ONLY', *fp_common]),
        (fp_src / 'a1a/z8_a1a_reid.c', ['-Oz', '-mgeneral-regs-only', '-DZ8_BAREMETAL_NEON_ONLY', *fp_common]),
        (fp_src / 'reid_engine/z8_reid_neon_kernels.c', ['-Os', '-fno-vectorize', '-fno-slp-vectorize', *fp_common]),
        (fp_src / 'a1a/z8_land5_neon.c', ['-Oz', '-fno-vectorize', '-fno-slp-vectorize', *fp_common]),
        (fp_src / 'a1a/z8_a1a_neon.c', ['-Os', '-fno-vectorize', '-fno-slp-vectorize', *fp_common]),
    ]:
        o = obj / f'v71nf_aicore_{src_p.name}.o'
        aicore_objs.append(o)
        cc_pool.add([live_clang, *flags_u, '-c', str(src_p), '-o', str(o)], o)
    for asm_p in (fp_ui / 'z8_ai_bluebox_trampoline.S', fp_src / 'el1_hook/z8_faceprio_trampoline.S',
                  fp_src / 'el1_hook/z8_live_picture.S'):
        o = obj / f'v71nf_aicore_{asm_p.name}.o'
        aicore_objs.append(o)
        cc_pool.add([live_clang, '--target=aarch64-none-elf', '-mcpu=cortex-a53', *selection_flags, '-c', str(asm_p), '-o', str(o)], o)
    o_p0_reid = obj / 'v71nf_reid_p0_reid_body_fsm.c.o'
    reid_p0_objs.append(o_p0_reid)
    cc_pool.add([live_clang, '-Oz', '-mgeneral-regs-only', *fp_common, '-c', str(fp_src / 'p0_reid_body_fsm.c'), '-o', str(o_p0_reid)], o_p0_reid)

    aio_common = [
        *selection_flags,
        *pose_flags,
        '--target=aarch64-none-elf', '-mcpu=cortex-a53', '-std=c11', '-ffreestanding', '-fno-builtin',
        '-fno-pic', '-fno-stack-protector', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables',
        '-ffunction-sections', '-fdata-sections', '-mstrict-align', '-moutline', '-mno-outline-atomics',
        '-Wall', '-Wextra', '-Werror',
        '-I', str(aio_src), '-I', str(aio_inc), '-I', str(ptp_src_dir),
        '-I', str(fp_src), '-I', str(fp_src / 'include'), '-I', str(fp_src / 'integration'), '-I', str(fp_src / 'xm6_neupro'),
        '-I', str(fp_src / 'reid_engine'), '-I', str(fp_src / 'a1a'), '-I', str(fp_src / 'bodynp'), '-I', str(fp_ui),
        '-I', str(aio_m1), '-I', str(ext_menu_dir), '-I', str(inc_dir),
    ]
    aiext_objs: list[Path] = []
    for s_name in ('z8_ipu_snap_trampoline.S', 'z8_cv_thresh_trampoline.S', 'z8_ipu_dir_lock.S'):
        o = obj / f'v71nf_aiext_{s_name}.o'
        aiext_objs.append(o)
        cc_pool.add([live_clang, '--target=aarch64-none-elf', '-mcpu=cortex-a53', '-c', str(aio_src / s_name), '-o', str(o)], o)
    for aio_rel in ('z8_ai_async_loader.c', 'z8_ipu_oneshot_snap.c', 'z8_subject_policy_v2.c', 'z8_people_keep.c', 'z8_people_link.c',
                    'z8_allinone_probe.c', 'z8_route_b_loader.c', 'z8_cv_thresh.c'):
        o = obj / f'v71nf_aiext_{aio_rel}.o'
        aiext_objs.append(o)
        cc_pool.add([live_clang, '-Oz', '-mgeneral-regs-only', *aio_common, '-c', str(aio_src / aio_rel), '-o', str(o)], o)

    r10_objs: list[Path] = []
    o_b1_s = obj / 'v71nf_r10_z8_hook_b1_trampoline.S.o'
    r10_objs.append(o_b1_s)
    cc_pool.add([live_clang, '--target=aarch64-none-elf', '-mcpu=cortex-a53', '-c', str(aio_src / 'z8_hook_b1_trampoline.S'), '-o', str(o_b1_s)], o_b1_s)
    o_b1 = obj / 'v71nf_r10_z8_hook_b1_af_roi.c.o'
    r10_objs.append(o_b1)
    cc_pool.add([live_clang, '-Oz', '-mgeneral-regs-only', *aio_common, '-c', str(aio_src / 'z8_hook_b1_af_roi.c'), '-o', str(o_b1)], o_b1)
    o_fnp_neon = obj / 'v71nf_r10_z8_facenp_neon.c.o'
    r10_objs.append(o_fnp_neon)
    cc_pool.add([live_clang, '-Oz', '-fno-vectorize', '-fno-slp-vectorize', *aio_common, '-c', str(aio_src / 'z8_facenp_neon.c'), '-o', str(o_fnp_neon)], o_fnp_neon)
    r10m_objs = [obj / 'v71nf_r10m_z8_facenp_runtime.c.o']
    cc_pool.add([live_clang, '-Oz', '-mgeneral-regs-only', *aio_common, '-c', str(aio_src / 'z8_facenp_runtime.c'), '-o', str(r10m_objs[0])], r10m_objs[0])

    # Index the same immutable HIF records that the final image will contain (cached by font + script SHA-256).
    face_index_args = []
    if plan['font_cjk_enabled']:
        s3 = out / 'stage3'
        s3_fonts = s3 / 'fonts'
        s3_fonts.mkdir(parents=True, exist_ok=True)
        font_zh = REPO_ROOT / 'core/font-cjk'
        # Keep the baseline font inventory when the optional pose UI is absent.
        font_manifests = manifests if use_pose else {m: v for m, v in manifests.items() if m != 'pose18'}
        shown_map = features.shown_characters(REPO_ROOT, font_manifests)
        if use_z8ui_lvgl:
            shown_map = features.merge_shown_characters(
                shown_map,
                features.z8ui_shown_characters(REPO_ROOT, Path(with_z8ui_repo) if with_z8ui_repo else None),
            )
        shown = json.dumps(shown_map, ensure_ascii=False)
        font_key = hashlib.sha256(
            (font_sha + sha256_file(font_zh / 'build_cjk_hif.py') + STOCK_MAIN_SHA256 + shown).encode()
        ).hexdigest()[:24]
        font_stamp = s3_fonts / '.cjk_cache_key'
        if (
            no_cache
            or not (s3_fonts / 'cjk_ext_1.hif').is_file()
            or not (s3_fonts / 'cjk_ext_2.hif').is_file()
            or not font_stamp.is_file()
            or font_stamp.read_text(encoding='utf-8').strip() != font_key
        ):
            (s3_fonts / 'shown.json').write_text(shown, encoding='utf-8')
            subprocess.run([
                sys.executable, '-B', str(font_zh / 'build_cjk_hif.py'), '--text', str(s3_fonts / 'shown.json'),
                '--stock-main', str(stock_main_path), '--ttf', str(fp), '--out-dir', str(s3_fonts),
            ], check=True)
            font_stamp.write_text(font_key + '\n', encoding='utf-8')
        face_index_args = ['--extra', str(s3_fonts)]
    if face_enabled:
        subprocess.run([sys.executable, '-B', str(REPO_ROOT / 'core/font-cjk/face_outlines.py'),
                        str(stock_main_path), str(obj / 'face_hif.h'), *face_index_args], check=True)
    enrux_objs = [obj / 'v71nf_enrux_z8_enroll_hud_card.c.o']
    cc_pool.add([live_clang, *ext_flags, '-DZ8_FACE_HIF', '-I', str(obj), '-c', str(fp_ui / 'z8_enroll_hud_card.c'), '-o', str(enrux_objs[0])], enrux_objs[0])
    fv_objs: list[Path] = []
    for src_p in (fp_ui / 'z8_voice_prompt.c', fp_ui / 'z8_face_vault.c', fp_ui / 'p0_vault_auto_migrate.c'):
        o = obj / f'v71nf_fv_{src_p.name}.o'
        fv_objs.append(o)
        cc_pool.add([live_clang, *ext_flags, '-c', str(src_p), '-o', str(o)], o)

    # Core 2 HD (.core2_hd), BODYNP V1 + FACENP V3 NEON (.bodynp_v1), People Async/Zoom (.face_c2_zoom)
    core2_hd_objs: list[Path] = []
    for src_p in (aio_m1 / 'z8_m1_u384_arm64.c', aio_m1 / 'z8_auto_hd_decode.c', aio_src / 'z8_c2_hd.c',
                  aio_src / 'z8_hd_crop.c'):
        o = obj / f'v71nf_c2hd_{src_p.name}.o'
        core2_hd_objs.append(o)
        cc_pool.add([live_clang, '-Oz', '-mgeneral-regs-only', *aio_common, '-c', str(src_p), '-o', str(o)], o)

    # Bird AF uses the integer-only AAPCS64 soft-float PCS in every unit.
    # Public callbacks take only integer and pointer arguments. Keep strict
    # alignment on the uncached planes and preserve every FP rounding point.
    bird_objs: list[Path] = []
    bird_common = [f for f in aio_common if f != '-std=c11'] + ['-std=gnu17', *bird_spaf]
    bird_uflags = ['-Oz', '-mgeneral-regs-only', '-mabi=aapcs-soft',
                   '-ffp-contract=off', '-fno-math-errno', '-fomit-frame-pointer']
    for name in BIRD_AF_UNITS if plan.get('bird_af_enabled') else ():
        o = obj / f'v71nf_bird_{Path(name).name}.o'
        bird_objs.append(o)
        if name.endswith('.S'):
            cc_pool.add([live_clang, '--target=aarch64-none-elf', '-mcpu=cortex-a53', *bird_spaf,
                         '-c', str(REPO_ROOT / 'modules/bird-af' / name), '-o', str(o)], o)
            continue
        cc_pool.add([
            live_clang, *bird_uflags, *bird_common,
            '-c', str(REPO_ROOT / 'modules/bird-af' / name), '-o', str(o),
        ], o)

    zone_objs: dict[str, list[Path]] = {}
    for mid in zone_modules:
        directory = REPO_ROOT / 'modules' / mid
        if mid == 'airdrop':
            subprocess.run([sys.executable, '-B', str(directory / 'stock_keys.py'),
                            str(stock_main_path), str(obj / 'airdrop_keys.h')], check=True)
            if plan['font_cjk_enabled']:
                subprocess.run([sys.executable, '-B', str(directory / 'hif_font.py'), str(stock_main_path),
                                str(s3_fonts), str(obj / 'airdrop_hif.h')], check=True)
        zone_objs[mid] = [obj / unit_object(mid, unit) for unit in manifests[mid]['units']]
        for unit, o in zip(manifests[mid]['units'], zone_objs[mid]):
            command = compile_command(live_clang, directory, manifests[mid], unit, inc_dir, o)
            if mid == 'airdrop' and unit == 'src/z8_airdrop_ui.c':
                command[1:1] = ['-include', str(obj / 'airdrop_keys.h')]
                if plan['font_cjk_enabled']:
                    command[1:1] = ['-DZ8_AD_HIF', '-I', str(obj)]
            cc_pool.add(command, o)
            o.with_suffix('.ll').unlink(missing_ok=True)
            if unit.endswith('.c'):
                cc_pool.add(ir_command(command, o.with_suffix('.ll')), o.with_suffix('.ll'))
    gen_card_wav = None
    card_wav_tables: Path | None = None
    card_wav_tbl_objs: list[Path] = []
    if 'card-wav' in zone_modules:
        gen_card_wav = load_mod('z8ext_gen_card_wav', REPO_ROOT / 'modules/card-wav/gen_tables.py')
        card_wav_tables = obj / 'card_wav_tables.c'
        card_wav_tables.write_text(gen_card_wav.generate_tables_c(stage0_bytes), encoding='utf-8')
        o_cw = obj / 'zone_card-wav_gen_tables.c.o'
        card_wav_tbl_objs.append(o_cw)
        cw_cmd = compile_command(live_clang, obj, {'include': []}, card_wav_tables.name, inc_dir, o_cw)
        cc_pool.add(cw_cmd, o_cw)
        o_cw.with_suffix('.ll').unlink(missing_ok=True)
        cc_pool.add(ir_command(cw_cmd, o_cw.with_suffix('.ll')), o_cw.with_suffix('.ll'))
    # The shared service of these modules and the tables for this selection are in the zone as well.
    feature_sources = [*(REPO_ROOT / 'core/runtime/features' / name for name in FEATURE_UNITS), feature_tables, absent_exports]
    feature_objs = [obj / f'{CORE_PREFIX}_{src.name}.o' for src in feature_sources]
    for src, o in zip(feature_sources, feature_objs):
        command = compile_command(live_clang, src.parent, {'include': []}, src.name, inc_dir, o)
        if src.name in FEATURE_UNITS:
            command[1:1] = features.settings_flags(selected)
        cc_pool.add(command, o)
    boot_objs = [obj / f'bootzone_{name}.o' for name in BOOT_ZONE_UNITS]
    for name, o in zip(BOOT_ZONE_UNITS, boot_objs):
        boot_dir = REPO_ROOT / 'core/runtime/boot_zone'
        cc_pool.add(compile_command(live_clang, boot_dir, {'include': []}, name, inc_dir, o), o)

    fp_neon_common = [f for f in fp_common if f != '-moutline'] + ['-mno-outline']
    bodynp_objs: list[Path] = []
    for src_p, flags_u in [
        (fp_src / 'bodynp/z8_bodynp_runtime.c', ['-Oz', '-mgeneral-regs-only', '-DZ8_BODYNP_BAREMETAL_NEON_ONLY', *fp_common]),
        (fp_src / 'bodynp/z8_bodynp_neon.c', ['-Oz', '-fno-vectorize', '-fno-slp-vectorize', *fp_neon_common]),
        (fp_src / 'reid_engine/z8_facenp_v3_stem_neon.c', ['-Oz', '-fno-vectorize', '-fno-slp-vectorize', *fp_neon_common]),
        (aio_src / 'z8_hd_crop_neon.c', [*(['-DZ8_BHC_STANDALONE_NEON=1'] if not face_enabled else []), '-Oz', '-fno-vectorize', '-fno-slp-vectorize', *fp_neon_common]),
    ]:
        o = obj / f'v71nf_bnp_{src_p.name}.o'
        bodynp_objs.append(o)
        cc_pool.add([live_clang, *flags_u, '-c', str(src_p), '-o', str(o)], o)

    face_c2_zoom_objs: list[Path] = []
    for src_p in (fp_src / 'integration/z8_face_c2_zoom.c', fp_src / 'integration/z8_people_async_coord.c'):
        o = obj / f'v71nf_fc2z_{src_p.name}.o'
        face_c2_zoom_objs.append(o)
        cc_pool.add([live_clang, '-Oz', '-mgeneral-regs-only', *fp_common, '-c', str(src_p), '-o', str(o)], o)
    uxgrid_objs = [obj / 'v71nf_uxgrid_z8_face_inspector.c.o']
    cc_pool.add([live_clang, *ext_flags, '-c', str(fp_ui / 'z8_face_inspector.c'), '-o', str(uxgrid_objs[0])], uxgrid_objs[0])
    p0ux_objs: list[Path] = []
    p0ux_rel = ['p0_face_grid.c', 'p0_strict_enroll.c', 'p0_enroll_plan.c', 'z8_p0_ux_bridge.c']
    for rel in p0ux_rel:
        o = obj / f'v71nf_p0ux_{rel}.o'
        p0ux_objs.append(o)
        cc_pool.add([live_clang, *ext_flags, '-c', str(fp_ui / rel), '-o', str(o)], o)
    generated = {sq_tables: sq_src_dir, feature_tables: REPO_ROOT / 'core', absent_exports: REPO_ROOT / 'core'}

    if card_wav_tables is not None:
        generated[card_wav_tables] = REPO_ROOT / 'modules/card-wav'

    def unit_owner(o: Path) -> str:
        if o.name.startswith(('v71nf_font_', 'v71nf_z8ui_')):
            return 'core'
        src = cc_pool.sources.get(o, filmsim_dir)
        return native.owner(generated.get(src, src), REPO_ROOT)

    def keep(o: Path) -> bool:
        service = af_services.SERVICE_UNITS.get(cc_pool.sources.get(o, filmsim_dir).name)
        if service and service not in plan['core_services']:
            return False
        who = unit_owner(o)
        return (who == 'core' or who.removeprefix('module:') in enabled) and media_selection.keep_object(o.name, plan)

    cc_pool.jobs = [(cmd, o) for cmd, o in cc_pool.jobs if keep(o)]
    s1_cc = cc_pool.flush()
    print(f"  [Stage 1 CC] {s1_cc['total']} units ({s1_cc['hits']} cached, {s1_cc['compiled']} compiled, {s1_cc['workers']}w) in {s1_cc['elapsed_s']}s", flush=True)

    # 1f. Link ELF (read Stage 0 bytes early to chain NFP v0.5.2 hooks dynamically)

    def _decode_s0_branch(va: int, expect_link: bool) -> int:
        w = struct.unpack_from('<I', stage0_bytes, va - BASE)[0]
        op = w >> 26
        assert op == (0x25 if expect_link else 0x05), f'Expected {"BL" if expect_link else "B"} at {va:#x}, got {w:#010x}'
        imm = ((w & 0x3FFFFFF) ^ 0x2000000) - 0x2000000
        return va + imm * 4

    writer_hex = stage0_bytes[0x40EA3638 - BASE:0x40EA363C - BASE].hex()
    live_old_writer_va = _decode_s0_branch(0x40EA3638, expect_link=True)
    assert live_old_writer_va in (0x406CC134, 0x409F262C, 0x409F32AC), (
        f'Unexpected 0x40EA3638 writer target {live_old_writer_va:#x} ({writer_hex})'
    )

    tile0_hex = stage0_bytes[0x404CC4C8 - BASE:0x404CC4CC - BASE].hex()
    sq_tile0_chain_va = None if tile0_hex == '55d94029' else _decode_s0_branch(0x404CC4C8, expect_link=False)
    banner_hex = stage0_bytes[0x404D3128 - BASE:0x404D312C - BASE].hex()
    sq_banner_chain_va = 0x404D312C if banner_hex == '150940b9' else _decode_s0_branch(0x404D3128, expect_link=False)

    req_s0 = [
        *painter_exports,
        'fx_glyph',
        'fx_memset', 'fx_memcpy', 'fx_memmove', 'fx_memcmp',
        'fx_native_display_attach_global', 'fx_native_display_detach',
        'fx_native_display_is_current', 'fx_native_display_is_current_locked',
        'fx_native_display_present', 'fx_native_display_profile',
        'fx_slots_shutdown', 'memcpy', 'memmove', 'memset', 'memcmp',
    ]
    if ui_direct_paint:
        # An unbound presenter still calls zp_scene and validates the frame.
        req_s0.extend(['fx_native_vg_create_path', 'fx_scene_validate'])
    defs = {k: s0_syms[k] for k in req_s0}
    defs.update(
        live_menu_text_resume=0x4032E134, live_system_dispatch_resume=0x40D60ECC,
        live_plan_resume=0x402F3268, live_irq_resume=0x40E9083C,
        live_old_writer=live_old_writer_va, live_closed_resume=0x408B7C20,
        live_start_resume=0x40C26808, live_stop_resume=0x40C2681C,
        live_hold_resume=0x40C2682C, live_old_pool=0x4104356C,
        live_w5_bringup_resume=0x402F2D5C, live_pb_dec_res_stock=0x40D02CB8,
        live_stock_shutter_prepare=0x40F9CCCC,
        live_stock_shutter_fire=0x40F9CD54, sq_muxer_fps_resume=0x40D09098,
        sq_vui_fps_resume=0x402F72FC, sq_audio_mute_resume=0x407269C0,
        sq_isp_keep_resume=0x40D08518, sq_isp_drop_resume=0x40D085A0,
        sq_w5_err_resume=0x402F66F8, sq_w5_pad_resume=0x402F675C,
        sq_key_hook_resume=0x41020F84, sq_imenu_enable_resume=0x404D8CD8,
        sq_imenu_tile0_resume=0x404CC4CC, sq_imenu_banner_resume=0x404D312C,
        sq_imenu_banner_chain=sq_banner_chain_va,
        sq_bmp_desc_taken=0x4032DC8C, sq_bmp_desc_resume=0x4032DC84, sq_bmp_ptr_resume=0x4032DD64,
        sq_rec_orient_lock_resume=0x4038D514, sq_muxer_b_fps_resume=0x40D212A8,
        sq_audio_mute_b_resume=0x40727C10, sq_isp_b_keep_resume=0x40D201E0,
        sq_isp_b_drop_resume=0x40D202F0, sq_nctg_fps_resume=0x406D2904,
        sq_nctg_cap_fps_resume=0x406D29D8, sq_pb_set_cfg_stock=0x40CF3FFC,
        sq_pb_group_fix_resume=0x40CF9A08, sq_pb_ring_resume=0x402F3EBC,
        sq_pb_prores_1080p_ok=0x40CFA454, sq_pb_prores_1080p_reject=0x40CFA7B4,
        sq_imenu_activate_resume=0x4048B2C0,
        sq_imenu_release_resume=0x4048BCE4, sq_imenu_release_done=0x4048BE00,
        sq_g2_focus_text_resume=0x4053C72C, sq_g1_banner_text_resume=0x40523EDC,
        fp_f2_focus_text_resume=0x40535300,
        pb_m1_orig_ani_parser=0x40FE76A8, pb_m1_orig_veh_parser=0x40FE7E68,
        m1_rom_open=0x402DD4F8, m1_rom_close=0x402DD558, m1_rom_read=0x402DD6C8,
        m1_rom_fw_clean=0x40D2B8B8, m1_rom_civac=0x40D2B9C8,
        m1_rom_alloc=0x40D2C408, m1_rom_free=0x40D2C448, m1_rom_arm2dsp=0x40CB6B50,
        z8_faceprio_commit_resume=0x40FF8174, z8_enroll_s2_full_req_stock=0x40FB875C,
    )
    desc_hex, ptr_hex = '6b000054', '290140f9'
    if c64_enabled:
        defs['z8_slots_cache_invalidate'] = slots['cache_invalidate']
        defs['sq_c64_bmp_desc_chain'] = int(ui_symbols['hook_c64_bmp_desc'], 16)
        defs['sq_c64_bmp_ptr_chain'] = int(ui_symbols['hook_c64_bmp_ptr'], 16)
        desc_hex = enc_branch(0x4032DC80, defs['sq_c64_bmp_desc_chain']).hex()
        ptr_hex = enc_branch(0x4032DD60, defs['sq_c64_bmp_ptr_chain']).hex()
    reserve = {
        b['name']: (int(b['lo'], 16), int(b['hi'], 16))
        for b in plan['banks']
        if b['name'].startswith('reserve_')
    }
    if len(reserve) != 9:
        raise ValueError(f'Expected 9 reserve_* banks in plan, got {len(reserve)}')
    guard_lo, guard_hi = 0x40B0E000, 0x40B10000
    nfp_reserved_guards = (
        ('NFP ap_state',            0x4097F000, 0x40980000),
        ('NFP pixelshift',          0x40990000, 0x409B0000),
        ('NFP Log workspace',       guard_lo,   guard_hi),
        ('NFP Log icon table',      0x40B20000, 0x40B45000),
    )
    for bank in plan['banks']:
        blo, bhi = int(bank['lo'], 16), int(bank['hi'], 16)
        for glabel, glo, ghi in nfp_reserved_guards:
            if blo < ghi and bhi > glo:
                raise ValueError(f"Bank {bank['name']} overlaps {glabel} ({glo:#x}..{ghi:#x})")
    for name, (lo, hi) in reserve.items():
        if any(stage0_bytes[lo - BASE:hi - BASE]):
            raise ValueError(f'{name} is occupied before linking')
    for lo, hi in (ZONE, TRIAL_ZONE, BOOT_ZONE, BOOT_MARK_FLASH):
        if any(stage0_bytes[lo - BASE:hi - BASE]):
            raise ValueError(f'{lo:#x}..{hi:#x} is reserved for automatic placement but not empty')
    z8_font_objs: list[Path] = []
    z8ui_objs: list[Path] = []
    if use_z8ui_lvgl:
        assert with_z8ui_repo is not None
        font_dir = REPO_ROOT / 'core/font'
        font_inc = font_dir / 'include'
        for fname in ('z8_font.c', 'z8_font_entry.c'):
            fo = obj / f'v71nf_font_{fname}.o'
            z8_font_objs.append(fo)
            cc_pool.add([live_clang, *common_cflags, '-I', str(font_inc), '-c', str(font_dir / fname), '-o', str(fo)], fo)
        z8ui_objs = _compile_z8ui_objects(with_z8ui_repo, obj, live_clang, cc_pool)
        cc_pool.flush()
    for owner, objects in (
        ('core', [*boot_objs, *feature_objs,]),
        ('card-wav', card_wav_tbl_objs),
        *zone_objs.items(),
    ):
        for o in objects:
            if bad := check_sections(f'{owner} {o.name}', object_sections(o.read_bytes())):
                raise ValueError('; '.join(bad))
    for mid, objects in zone_objs.items():
        for unit, o in zip(manifests[mid]['units'], objects):
            if fixed := protected_addresses(unit_constants(o)):
                raise ValueError(f'module:{mid}: {unit} uses the fixed addresses {", ".join(map(hex, fixed[:6]))} of the extension. '
                                 'Use a symbol or a static variable')
    for o in card_wav_tbl_objs:
        if fixed := protected_addresses(unit_constants(o)):
            raise ValueError(f'module:card-wav: {o.name} uses the fixed addresses {", ".join(map(hex, fixed[:6]))} of the extension. '
                             'Use a symbol or a static variable')
    native_objs = [
        o for o in (live_objs + filmsim_objs + b1_objs + b2_objs + ext_objs
                    + fpf2_objs + reid_p0_objs + aicore_objs + aiext_objs
                    + r10_objs + r10m_objs + enrux_objs + fv_objs + core2_hd_objs
                    + bodynp_objs + face_c2_zoom_objs + uxgrid_objs + p0ux_objs + bird_objs + z8_font_objs + z8ui_objs)
        if keep(o)
    ]
    native_code = native.sections({o: unit_owner(o) for o in native_objs})
    zone_code, zone_state = linker_sections(zone_modules, plan['zone_start'], *native_code)
    zone_section = f"""
  .boot_zone {BOOT_ZONE[0]:#x} : {{
    *bootzone_*.o(.text*)
    . = ALIGN(16);
    *bootzone_*.o(.rodata*)
  }}
  ASSERT(. <= {BOOT_ZONE[1]:#x}, "boot_zone is full")
"""

    ld1_body = f"""
ENTRY(z8_system_dispatch)
SECTIONS {{
{zone_section}
  /* Retired RX range. Never extend into the NFP state page. */
  .ai_ext 0x40976000 : {{ z8_ai_ext_end = .; }}
  ASSERT(z8_ai_ext_end <= 0x4097f000, "ai_ext overlaps NFP state")
{zone_code}{zone_state}
  .data : {{ *(.data*) }}
  .bss  : {{ *(.bss*) *(COMMON) }}
  ASSERT(SIZEOF(.data) == 0 && SIZEOF(.bss) == 0, "ZERO writable .data/.bss allowed in ROM!")
  /DISCARD/ : {{ *(.comment) *(.note*) *(.eh_frame*) }}
}}
"""
    ld1_path = s1 / 'payload.ld'
    tile0_chain_def = (
        f'sq_imenu_tile0_chain = {sq_tile0_chain_va:#x};\n'
        if sq_tile0_chain_va is not None
        else 'PROVIDE(sq_imenu_tile0_chain = sq_imenu_tile0_default);\n'
    )
    ld1_path.write_text(
        '\n'.join(f'{k} = {v:#x};' for k, v in defs.items()) + '\n'
        + ''.join(f'{k} = {v};\n' for k, v in media_selection.hook_targets(plan, next_symbols(zone_modules, manifests)).items()) + tile0_chain_def + ld1_body,
        encoding='utf-8',
    )
    elf1 = s1 / 'payload.elf'
    all_s1_objs = native_objs + card_wav_tbl_objs + boot_objs + feature_objs + [o for objects in zone_objs.values() for o in objects]
    exports_s1 = {
        # The movie press continuation is a symbol in the same link as its caller.
        'live_entry', 'live_picture_entry', 'live_take_entry', 'live_batch_entry',
        'live_plan_entry', 'live_fbh_entry', 'live_meta_entry',
        # Live v37 + compose + review + duplex shutter + hangfix ROM hooks
        'live_ui_menu_text', 'z8_system_dispatch', 'live_press_entry', 'live_irq_entry',
        'live_start_entry', 'live_stop_entry', 'live_hold_entry', 'live_pool_wrap',
        'live_closed_entry', 'z8_dcf_finalize', 'z8_dcf_event', 'live_writer_wrap',
        'z8_dcf_open', 'live_w5_bringup_entry', 'live_pb_dec_res_wrap', 'live_shutter_entry', 'live_dcf_dir_filter',
        'live_shutter_prepare_entry', 'live_shutter_fire_entry', 'live_shutter_dispatch',
        'live_ui_evf_submit', 'live_ui_gui_wait_hook', 'live_ui_gui_poll_mask_hook',
        'live_review_pop',
        'live_shutter_open', 'live_shutter_buffer', 'live_shutter_go', 'live_shutter_stop',
        'live_shutter_failure', 'live_shutter_cleanup', 'live_shutter_request_stop',
        'live_shutter_event_wait', 'live_shutter_status', 'live_shutter_volume',
        'live_layout_switch_wrap', 'live_movs_alloc_wrap', 'live_prores_bringup_entry',
        'live_subpool_carve_wrap', 'live_pb_arbiter_exit_wrap',
        # Shared photo hooks and the optional Film Grain MakerNote.
        'z8_np_hook_resize', 'z8_np_hook_thumbnail', 'z8_np_hook_cleanup',
        'z8_np_wait64_stub', 'z8_np_wait54_stub', 'z8_np_thumbnail_resize_stub',
        'z8_np_engine19_stub', 'z8_np_engine19_job2_stub', 'z8_np_engine21_stub',
        'z8_np_review_scaler1_stub', 'z8_np_review_scaler2_stub', 'z8_np_hook_review_func',
        'z8_np_hevc19_start_stub', 'z8_np_hevc19_finish_stub', 'z8_np_hevc20_sync_stub',
        'z8_np_mn_inject_stub',
        # Layer 0 + Power + S&Q + FacePrio / AI / CVT1
        'v71r7_layer0_enqueue_hook', 'v71r7_layer0_display_hook', 'v71r7_layer0_vsync_hook',
        'v71r7_power_sync_hook',
        'sq_muxer_fps_entry', 'sq_vui_fps_entry', 'sq_audio_mute_entry', 'sq_isp_gate_entry',
        'sq_w5_tail_pad_entry', 'sq_key_hook_entry', 'sq_imenu_enable_entry', 'sq_imenu_tile0_entry', 'sq_imenu_tile0_default',
        'sq_imenu_banner_entry', 'sq_bmp_desc_entry', 'sq_bmp_ptr_entry', 'sq_rec_orient_lock_entry',
        'sq_muxer_b_fps_entry', 'sq_audio_mute_b_entry', 'sq_isp_gate_b_entry',
        'sq_nctg_fps_entry', 'sq_nctg_cap_fps_entry', 'sq_pb_cfg_fix_entry',
        'sq_pb_group_fix_entry', 'sq_pb_ring_entry', 'sq_pb_prores_1080p_entry', 'sq_imenu_activate_entry', 'sq_imenu_release_entry',
        'sq_g2_focus_text_entry', 'sq_g1_banner_text_entry', 'fp_f2_focus_text_entry',
        'z8_faceprio_a0_trampoline', 'z8_faceprio_a0_post_sync_trampoline', 'z8_faceprio_a1_trampoline',
        'z8_c2_video_power_trampoline', 'z8_c2_video_pol_flg_trampoline',
        'z8_ipu_snap_trampoline', 'z8_route_b_pre_slot29_hook', 'z8_hook_b1_trampoline', 'z8_hook_l4_copy_trampoline',
        'z8_hook_ipu_is_ready', 'z8_fp_plane3_clut_hook', 'z8_fp_plane3_box_entry',
        'z8_enroll_s2_hook_entry', 'z8_cv_thresh_s1_trampoline', 'z8_cv_thresh_s2_trampoline',
        # RAM-init Menu tables (Setup Ext + Native S&Q + Native Photo f2 + optional Photo LUT)
        'ext_menu_page_lookup', 'v71nf_setup_parent_desc', 'v71nf_ext_child_vector', 'v71nf_ext_child_desc',
        'v71nf_video_parent_desc', 'v71nf_sq_video_child_vector', 'v71nf_sq_video_child_desc',
        'v71nf_sq_g2_grid_vector', 'v71nf_sq_g2_pick_vector', 'v71nf_sq_g2_pick_desc',
        'v71nf_sq_g1_grid_vector', 'v71nf_sq_g1_pick_vector', 'v71nf_sq_g1_pick_desc',
        'v71nf_fp_f2_grid_vector', 'v71nf_fp_f2_pick_vector', 'v71nf_fp_f2_pick_desc',
        'fp_f2_grid_entry', 'fp_f2_grid_refresh', 'fp_f2_pick_entry',
        'fp_f2_pick_select_fp', 'fp_f2_pick_select_none', 'fp_f2_override_focus_text',
        'fp_f2_lookup_text', 'z8_fp_f2_active_mask', 'z8_fp_f2_btn_info',
        'z8_fp_f2_find_by_row', 'z8_fp_f2_set_binding', 'z8_fp_f2_sync_native_state',
        'z8_fp_f2_ensure_init', 'z8_fp_f2_reset_dormant',
        # Exports imported by pb_payload.elf (.pb)
        'z8_pbface_roi', 'z8_pbface_refine', 'z8_pbf_finish', 'z8_pbf_advance',
        'z8_pbf_bind', 'z8_pbf_try_auto_open', 'z8_pbface_read', 'z8_pbface_draw', 'z8_pbface_detect',
        'z8_pbface_read_center_path', 'z8_p0_direct_is_active', 'z8_p0_direct_poll', 'z8_p0_direct_on_decoded',
        'z8_mp_pb_probe_clip', 'z8_mp_pb_open_tail', 'z8_mp_pb_read', 'z8_mp_pb_seek',
        'pb_m1_on_submit', 'pb_m1_on_complete', 'pb_m1_mirror_sibling',
        # P0 ReID + BODYNP + HD Core 2 roots
        'p0_reid_body_fsm_init', 'p0_reid_body_fsm_reset', 'p0_reid_body_fsm_step', 'p0_reid_classify_face_tier',
        'z8_facenp_v3_stem_neon', 'z8_fc2z_init', 'z8_fhb1_people_worker_step', 'z8_auto_hd_decode_56ch_i16',
        'filmsim_runtime_metadata', 'live_ui_metadata', 'v71r7_layer0_hook_specs',
    }
    if plan['lut_3d_enabled']:
        exports_s1.update({'v71r7_photo_parent_desc', 'v71r7_lut_child_vector', 'v71r7_lut_child_desc'})
        # photo_service.h: always there, so the bank does not depend on the modules that use it
        exports_s1.update({'photo_service_enabled', 'photo_service_state', 'photo_service_scan', 'v71r7_lut_get_active_path'})
    if plan.get('usb_diag_enabled'):
        exports_s1.update({'z8_nf_ptp_lookup', 'z8_nf_ptp_session', 'z8_nf_ptp_operations'})
    if plan.get('bird_af_enabled'):
        exports_s1.update({BIRD_AF_REPORT[2], *(h[2] for h in bird_af_hooks(plan, bird_spaf_gates))})
        if not bird_af_has_spaf(plan, bird_spaf_gates):
            exports_s1.add(BIRD_AF_SINGLE_FRAME[2])
    if af_runtime:
        exports_s1.add('z8_live_picture')
    exports_s1.update(h['handler'] for m in zone_modules for h in manifests[m]['hooks'])
    if 'card-wav' in zone_modules:
        exports_s1.update(('mark2_discovery_submit', 'mark2_sound_refresh', 'card_wav_rows', 'card_wav_events'))
    exports_s1.update(h[2] for h in BOOT_ZONE_HOOKS)
    if ui_direct_paint:
        exports_s1.add('z8ui_checked')
    if use_z8ui_lvgl:
        exports_s1.update({
            'z8_font_entry_table',
            'z8ui_entry_table',
            'z8_enroll_hud_title_utf8',
            'z8_enroll_hud_coach_utf8',
            'p0_core_thumb',
            'z8_face_vault_ctrl',
            'z8_enroll_shared_ctrl',
        })
    defined_g = {
        r.split()[-1]
        for r in subprocess.check_output(['llvm-nm', '--defined-only', '-g', *map(str, all_s1_objs)], text=True).splitlines()
        if len(r.split()) >= 3
    }
    keep_s1 = [f'--undefined={s}' for s in sorted(exports_s1 & defined_g)]
    linked = subprocess.run([
        'ld.lld', '--gc-sections', '--icf=safe', *keep_s1, *(stock_symbols(bird_objs) if bird_objs else ()),
        '-T', str(ld1_path), '-Map', str(s1 / 'payload.map'), *map(str, all_s1_objs), '-o', str(elf1),
    ], stderr=subprocess.PIPE, text=True)
    if linked.stderr:
        print(linked.stderr, file=sys.stderr, end='')
    if 'feature zone is full' in linked.stderr:
        raise ValueError('The feature zone is full. At most: ' + ', '.join(
            f'{m} {code} bytes of code, {state} bytes of state' for m, (code, state) in module_sizes({**zone_objs, 'bird-af': bird_objs, 'z8_font': z8_font_objs, 'z8ui_lvgl': z8ui_objs}).items()))
    linked.check_returncode()
    undef = [l for l in subprocess.check_output(['llvm-nm', '-u', str(elf1)], text=True).splitlines() if l.strip()]
    assert not undef, f'Undefined symbols: {undef}'

    # 1g. Compile & link pb-fix37 (0x40196000..0x4019F020) against Stage 0 display lib + Stage 1 P0 direct/pbface exports
    pb_obj_dir = s1 / 'pb_objects'
    pb_obj_dir.mkdir(parents=True, exist_ok=True)
    pb_cflags = [
        *display_flags,
        '--target=aarch64-none-elf', '-mcpu=cortex-a53', '-Oz', '-ffreestanding', '-fno-builtin',
        '-fno-stack-protector', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables',
        '-mgeneral-regs-only', '-mstrict-align', '-moutline', '-mno-outline-atomics',
        '-ffunction-sections', '-fdata-sections', '-Wall', '-Wextra', '-Werror',
        '-DPB_SETTINGS_DISABLED',
        '-I', str(inc_dir), '-I', str(pb_dir), '-I', str(disp_inc), '-I', str(aio_m1),
    ]
    pb_srcs = (
        'hooks.S', 'z8_c2_slot36_dispatch_tramp.S', 'z8_c2_slot36_dispatch.c',
        'runtime.c', 'preview.c', 'preview_writer.c', 'sync.c',
        'native_sync.c', 'ui.c', 'native_ui.c', 'native_profile.c', 'settings.c',
    )
    pb_objs = []
    for name in pb_srcs:
        o = pb_obj_dir / f'pb_{name}.o'
        pb_objs.append(o)
        if name.endswith('.S'):
            cc_pool.add([live_clang, '--target=aarch64-none-elf', '-mcpu=cortex-a53', '-c', str(pb_dir / name), '-o', str(o)], o)
        else:
            cc_pool.add([live_clang, *pb_cflags, '-c', str(pb_dir / name), '-o', str(o)], o)
    cc_pool.flush()

    # Extract ELF banks & symbols from payload.elf
    elf_bytes = elf1.read_bytes()
    check_load_segments(elf_bytes)
    shoff = struct.unpack_from('<Q', elf_bytes, 40)[0]
    _, num, shstrndx = struct.unpack_from('<HHH', elf_bytes, 58)
    hdrs = [struct.unpack_from('<IIQQQQIIQQ', elf_bytes, shoff + i * 64) for i in range(num)]
    shstrs = elf_bytes[hdrs[shstrndx][4]:hdrs[shstrndx][4] + hdrs[shstrndx][5]]
    sec_names = [shstrs[h[0]:].split(b'\0', 1)[0].decode() for h in hdrs]
    # Keep historical ranges in the alias audit, outside the allowed link targets.
    retired = {b['name']: (int(b['lo'], 16), int(b['hi'], 16))
               for b in load_registry()['core']['banks'] if b.get('retired')}
    if retired.get('ai_ext') != (0x40976000, 0x4097F000):
        raise ValueError('The retired .ai_ext guard must cover exactly 36 KiB below the NFP page')
    bounds = {**reserve, **retired, 'menu_aux': (0x40A78000, 0x40A80000)}
    bounds['boot_zone'] = BOOT_ZONE
    bounds['feature_zone'] = next(z for z in (ZONE, TRIAL_ZONE) if z[0] <= plan['zone_start'] < z[1])
    symbols: dict[str, int] = {}
    functions: list[tuple[str, int]] = []
    regions: dict[str, list] = {k: [] for k in bounds}
    for name, h in zip(sec_names, hdrs):
        typ, flags, addr, off, size = h[1:6]
        if typ == 2:
            st = hdrs[h[6]]
            strings = elf_bytes[st[4]:st[4] + st[5]]
            for at in range(off, off + size, 24):
                nm_off, info, _, idx, value, _ = struct.unpack_from('<IBBHQQ', elf_bytes, at)
                if idx != 0:
                    sname = strings[nm_off:].split(b'\0', 1)[0].decode()
                    if sname:
                        symbols[sname] = value
                        if info & 15 == 2 and idx < len(hdrs) and hdrs[idx][2] & 4:  # STT_FUNC, SHF_EXECINSTR
                            functions.append((sname, value))
        if not (flags & 2) or not size:
            continue
        if name == '.feature_state':
            assert typ == 8, 'The state of the modules must not have initial values'
            continue
        assert not (flags & 1) and typ != 8, f'Writable alloc section forbidden: {name}'
        for rname in ('boot_zone', 'feature_zone'):
            lo, hi = bounds[rname]
            if name == '.' + rname and lo <= addr and addr + size <= hi:
                regions[rname].append((addr, name, elf_bytes[off:off + size]))
                break
        else:
            raise AssertionError(f'Section {name} @ {addr:#x}+{size} outside allowed banks')

    pb_lo, pb_hi = 0x40196000, 0x4019F020
    pb_s0_imports = [
        'fx_memset', 'fx_memcpy', 'fx_memmove', 'fx_memcmp',
        'memcpy', 'memset', 'memmove', 'memcmp',
        'fx_ram_copy', 'fx_ram_zero', 'fx_ram_equal',
        'fx_scene_validate', 'fx_glyph', 'fx_native_vg_create_path',
        'fx_native_display_profile', 'fx_native_display_is_current_locked',
        'fx_native_display_is_current', 'fx_native_display_global_ready',
        'fx_native_display_attach_global', 'fx_native_display_detach',
        'fx_native_display_present', 'fx_native_display_capabilities',
        'fx_native_current_view', 'fx_slots_shutdown',
    ]
    pb_defs = {k: s0_syms[k] for k in pb_s0_imports}
    pb_defs.update(
        pb_key_resume=0x41020848, pb_system_resume=0x40D60ED0,
        pb_delete_resume=0x4085C428, pb_protect_resume=0x4085BCB4,
        pb_leave_resume=0x4061A728, pb_state_resume=0x40619DE8,
        pb_ui_old_wait=0x403D7350, pb_ui_old_poll=0x403D71D4,
        pb_c2t_orig_submit=0x40C909A8,
        pb_c2t_complete_resume=0x40FE86FC,
        pb_c2t_busyskip_resume=0x410FA2A0,
        pb_m1_orig_ani_parser=0x40FE76A8,
        pb_m1_orig_veh_parser=0x40FE7E68,
    )
    pb_s1_imports = (
        'z8_pbface_roi', 'z8_pbface_refine', 'z8_pbf_finish', 'z8_pbf_advance',
        'z8_pbf_bind', 'z8_pbf_try_auto_open', 'z8_pbface_read', 'z8_pbface_draw', 'z8_pbface_detect',
        'z8_pbface_read_center_path', 'z8_p0_direct_is_active', 'z8_p0_direct_poll', 'z8_p0_direct_on_decoded',
        'z8_mp_pb_probe_clip', 'z8_mp_pb_open_tail', 'z8_mp_pb_read', 'z8_mp_pb_seek',
        'pb_m1_on_submit', 'pb_m1_on_complete', 'pb_m1_mirror_sibling',
    )
    if not af_runtime:
        pb_s1_imports = tuple(n for n in pb_s1_imports if not n.startswith('pb_m1_'))
    for sname in pb_s1_imports:
        assert sname in symbols, f'Missing Stage 1 export for pb-fix37: {sname}'
        pb_defs[sname] = symbols[sname]
    pb_sites = [
        (0x41020844, 'ffc302d1', 'pb_key_entry',     False),
        (0x40D60ECC, 'f75b01a9', 'pb_system_entry',  False),
        (0x4085C424, 'f553bea9', 'pb_delete_wrap',   False),
        (0x4085BCB0, 'f60f1df8', 'pb_protect_wrap',  False),
        (0x4061A724, 'ff0301d1', 'pb_leave_entry',   False),
        (0x40619DE4, 'ffc301d1', 'pb_state_entry',   False),
        (0x40618BE0, '7df9f697', 'pb_ui_poll_wrap',  True),
        (0x4063B958, '53c7f597', 'pb_native_return', True),
        (0x402D9BA0, '560e0094', 'pb_open_wrap',     True),
        (0x4085FCC0, '4dece997', 'pb_stat_wrap',     True),
        (0x402D9C04, '550e0094', 'pb_close_wrap',    True),
        (0x402D9CB4, '850e0094', 'pb_read_wrap',     True),
        (0x402D9D88, 'bd0e0094', 'pb_seek32_wrap',   True),
        (0x402D9DF4, 'bd0e0094', 'pb_seek64_wrap',   True),
        (0x40711334, '12acfe97', 'pb_info_record',   True),
        (0x40618B84, 'f3f9f697', 'pb_ui_wait_wrap',  True),
        (0x40FE7508, '28a5f297', 'pb_c2t_submit_hook',    True),
        (0x40FE7CBC, '3ba3f297', 'pb_c2t_submit_hook',    True),
        (0x40FE86F8, '68008052', 'pb_c2t_complete_tramp', False),
        (0x410FA29C, 'f7070032', 'pb_c2t_busyskip_tramp', False),
        (0x40FEA210, '16f7ff97', 'pb_m1_veh_parser_hook', True),
        (0x40FEA228, '20f5ff97', 'pb_m1_ani_parser_hook', True),
        (0x40FEA278, 'fcf6ff97', 'pb_m1_veh_parser_hook', True),
        (0x40FEA288, '08f5ff97', 'pb_m1_ani_parser_hook', True),
    ]
    if not af_runtime:
        pb_sites = [site for site in pb_sites if not site[2].startswith(('pb_m1_', 'pb_c2t_'))]
    pb_disp_exports = (
        'pb_output_target_enabled', 'pb_output_target_enable',
        'pb_output_backing_rectangle', 'pb_output_initialize_global', 'pb_output_valid',
    )
    pb_ld = s1 / 'pb_payload.ld'
    pb_ld.write_text(
        '\n'.join(f'{k} = {v:#x};' for k, v in pb_defs.items()) + """
ENTRY(pb_key_entry)
SECTIONS {
  .pb 0x40196000 : {
    *(EXCLUDE_FILE(*pb_native_profile.c.o *pb_z8_c2_slot36_dispatch.c.o) .text*)
    *(EXCLUDE_FILE(*pb_native_profile.c.o *pb_z8_c2_slot36_dispatch.c.o *pb_ui.c.o) .rodata*)
    *pb_ui.c.o(.rodata .rodata.str* .rodata.cst*)
  }
  ASSERT(. <= 0x4019f020, "pb-fix37 bank 0x40196000..0x4019F020 overflow")
  .pb_icons 0x40a7f000 : {
    *pb_ui.c.o(.rodata.icon32_pb_*)
    . = ALIGN(4);
    *pb_native_profile.c.o(.text* .rodata*)
    *pb_z8_c2_slot36_dispatch.c.o(.text* .rodata*)
  }
  ASSERT(. <= 0x40a80000, "playback icons/aux exceed menu_aux")
  .data : { *(.data*) }
  .bss  : { *(.bss*) *(COMMON) }
  ASSERT(SIZEOF(.data) == 0 && SIZEOF(.bss) == 0, "pb-fix37 writable RX state forbidden")
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
""",
        encoding='utf-8',
    )
    pb_elf = s1 / 'pb_payload.elf'
    pb_keep = [f'--undefined={s}' for _, _, s, _ in pb_sites] + [f'--undefined={s}' for s in pb_disp_exports]
    subprocess.run(['ld.lld', '--gc-sections', '--icf=safe', *pb_keep, '-T', str(pb_ld), '-Map', str(s1 / 'pb_payload.map'),
                    *map(str, pb_objs), '-o', str(pb_elf)], check=True)
    pb_undef = [l for l in subprocess.check_output(['llvm-nm', '-u', str(pb_elf)], text=True).splitlines() if l.strip()]
    assert not pb_undef, f'Undefined symbols in pb_payload.elf: {pb_undef}'
    pb_bin_path = s1 / 'pb.bin'
    subprocess.run(['llvm-objcopy', '-O', 'binary', '--only-section=.pb', str(pb_elf), str(pb_bin_path)], check=True)
    # Pack the immutable playback tiles & small playback helpers at the tail of menu_aux.
    icons = subprocess.check_output(['llvm-objcopy', '-O', 'binary', '--only-section=.pb_icons', str(pb_elf), '-'])
    assert 0 < len(icons) <= 0x1000 and not audit_split_llsc_raw(icons, 0x40A7F000)
    regions['menu_aux'].append((0x40A7F000, '.pb_icons', icons))
    pb_bin = pb_bin_path.read_bytes()
    assert 0 < len(pb_bin) <= (pb_hi - pb_lo) and not audit_split_llsc_raw(pb_bin, pb_lo)
    pb_nm = subprocess.check_output(['llvm-nm', '--defined-only', str(pb_elf)], text=True)
    pb_syms = {
        p[2]: int(p[0], 16)
        for l in pb_nm.splitlines()
        if len(p := l.split()) == 3 and (pb_lo <= int(p[0], 16) < pb_hi or 0x40A7F000 <= int(p[0], 16) < 0x40A80000)
    }
    symbols.update({k: v for k, v in pb_syms.items() if k.startswith('pb_')})

    # Every linked section belongs to the module of its source file, whichever bank holds it.
    object_owner = {o: unit_owner(o) for o in [*all_s1_objs, *pb_objs]}
    object_source = {}
    for o in object_owner:
        src = cc_pool.sources.get(o, filmsim_dir)
        object_source[o] = src.relative_to(REPO_ROOT).as_posix() if src.is_relative_to(REPO_ROOT) else ''
    depends = {mid: set(m.get('depends', ())) for mid, m in load_registry()['modules'].items()}
    zone_core_exports = {
        'fx_glyph', 'fx_memset', 'fx_memcpy', 'fx_memmove', 'fx_memcmp',
        'memcpy', 'memmove', 'memset', 'memcmp',
    }
    if bad := check_references({o: object_owner[o] for o in all_s1_objs}, selected, depends,
                               tables=feature_objs[feature_sources.index(feature_tables)],
                               core_exports=zone_core_exports):
        raise ValueError('; '.join(bad))
    link_map = (s1 / 'payload.map').read_text(encoding='utf-8')
    placed = read_link_map(link_map, object_owner)
    if bad := check_targets(symbols, placed, selected):
        raise ValueError('; '.join(bad))
    for lo, hi, owner in read_link_map((s1 / 'pb_payload.map').read_text(encoding='utf-8'), object_owner).items:
        placed.put(lo, hi, owner)

    s1_img = bytearray(stage0_bytes)
    assert not any(s1_img[pb_lo - BASE:pb_hi - BASE]), 'pb-fix37 bank 0x40196000..0x4019F020 not zero in stage0'
    s1_img[pb_lo - BASE:pb_lo - BASE + len(pb_bin)] = pb_bin
    ledger.linked_step(s1_img, placed)
    for at, exp_hex, sname, is_call in pb_sites:
        assert s1_img[at - BASE:at - BASE + 4].hex() == exp_hex, (hex(at), sname)
        s1_img[at - BASE:at - BASE + 4] = enc_branch(at, pb_syms[sname], link=is_call)
    ledger.hook_step(s1_img, [Hook(at, sname, pb_syms[sname], 'BL' if is_call else 'B')
                              for at, _, sname, is_call in pb_sites], symbol_owners({o: object_owner[o] for o in pb_objs}))
    for disp_off, disp_sym in (
        (0xC0, 'pb_output_target_enabled'),
        (0xC8, 'pb_output_target_enable'),
        (0xD8, 'pb_output_backing_rectangle'),
    ):
        ptr_at = s0_syms['fx_native_display_profile'] + disp_off
        assert bytes(stage0_bytes[ptr_at - BASE:ptr_at - BASE + 8]) == struct.pack('<Q', pb_stub_addrs[disp_sym])
        s1_img[ptr_at - BASE:ptr_at - BASE + 8] = struct.pack('<Q', pb_syms[disp_sym])
    s0_pb_by_addr = {v: k for k, v in pb_stub_addrs.items()}
    disp_hi = 0x401A0000 + len(disp_blob)
    relocated_disp_calls = set()
    # The OpenVG table grows at its tail. Never decode its pointers as instructions.
    code_start = s0_syms['__disp_code_start']
    assert s0_syms['fx_native_display_profile'] < code_start < disp_hi and code_start % 4 == 0
    for va in range(code_start, disp_hi, 4):
        w_d = struct.unpack_from('<I', stage0_bytes, va - BASE)[0]
        op_d = w_d >> 26
        if op_d in (5, 37):
            imm_d = ((w_d & 0x3FFFFFF) ^ 0x2000000) - 0x2000000
            tgt_d = va + imm_d * 4
            if tgt_d in s0_pb_by_addr:
                sname_d = s0_pb_by_addr[tgt_d]
                s1_img[va - BASE:va - BASE + 4] = enc_branch(va, pb_syms[sname_d], link=(op_d == 37))
                relocated_disp_calls.add(sname_d)
    assert relocated_disp_calls == {'pb_output_initialize_global', 'pb_output_valid'}, relocated_disp_calls
    ledger.step('core', s1_img)

    for rname, (lo, hi) in bounds.items():
        rs = sorted(regions[rname])
        if not rs:
            continue
        data = bytearray()
        cur = lo
        for addr, _, payload in rs:
            data.extend(bytes(addr - cur))
            data.extend(payload)
            cur = addr + len(payload)
        assert cur <= hi and not audit_split_llsc_raw(bytes(data), lo)
        assert not any(s1_img[lo - BASE:hi - BASE]), f'Bank {rname} ({lo:#x}..{hi:#x}) not zero!'
        s1_img[lo - BASE:lo - BASE + len(data)] = data
    ledger.linked_step(s1_img, placed)

    # Verify retired .enroll_ux (0x40A06000..0x40A10000) remains strictly zero
    assert not any(s1_img[RETIRED_ENROLL_UX[1] - BASE:RETIRED_ENROLL_UX[2] - BASE]), (
        f'Retired bank {RETIRED_ENROLL_UX[0]} ({RETIRED_ENROLL_UX[1]:#x}..{RETIRED_ENROLL_UX[2]:#x}) not zero!'
    )

    # Mandatory Dual-Mode ROM Physical-Alias Collision Gate (64-bit literals + ARM64 MOVZ+MOVK)
    active_banks_for_alias = [
        ('pb_fix37',    0x40196000, 0x4019F020),
        ('z8_disp_lib', 0x401A0000, 0x401A3000),
        *[(module + '/' + name, lo, hi) for module, name, lo, hi in early.used],
        ('cardslot_paths', CS_PATHS, CS_LIMIT),
        ('cardslot',    0x401FE300, 0x401FEB00),
        ('font_zh',     0x401FEF00, 0x401FFF80),
        *[(rname, lo, hi) for rname, (lo, hi) in bounds.items()],
    ]
    alias_audit = scan_physical_aliases_dual(bytes(s1_img), active_banks_for_alias)
    alias_audit = drop_own_state_uses(alias_audit, placed, (symbols['z8_zone_state_lo'], symbols['z8_zone_state_hi']), BOOT_ZONE)
    if alias_audit['total_hits']:
        raise ValueError(f"ROM physical-alias collision: lit={alias_audit['literal_hits'][:5]} "
                         f"movz_movk={alias_audit['movz_movk_hits'][:5]}")

    symbol_owner = symbol_owners(object_owner)
    installed: list[Hook] = []

    # A module with `before` takes the place of the handler that the table names. That one runs after it.
    first = {at: chain[0][1]['handler'] for at, chain in shared_hooks(zone_modules, manifests).items()}

    hook_owners = {h['handler']: h['owner'] for h in load_resources()['hooks']}
    # Install hooks (zero lab HIL / zero AFY1 / zero C2 timing / zero usb_unblock; usb-diag optional default OFF)
    for at, exp_hex, sname, is_call in [
        (0x403DB694, '1f180071', 'ext_menu_page_lookup',    False),
        (0x4032E130, '098995d2', 'live_ui_menu_text',       False),
        (0x40D60EC8, 'f963bca9', 'z8_system_dispatch',      False),
        (0x402F3264, '092c4029', 'live_plan_entry', False),
        (0x402F3C54, '086d1c12', 'live_fbh_entry', True),
        (0x4034974C, 'de040094', 'live_entry', True),
        (0x40C59D18, 'e1031832', 'live_picture_entry', True),
        (0x40CEA514, 'e0071f32', 'live_meta_entry', True),
        (0x40D09710, '290140b9', 'live_take_entry', True),
        (0x40D09764, 'c8024039', 'live_batch_entry', True),
        (0x40FDC9C8, 'fe0f1ff8', 'live_press_entry',        False),
        (0x40E90838, 'f37bbfa9', 'live_irq_entry',          False),
        (0x40C26804, '080440b9', 'live_start_entry',        False),
        (0x40C26818, '080440b9', 'live_stop_entry',         False),
        (0x40C26828, '080440b9', 'live_hold_entry',         False),
        (0x40E8B328, '91e00694', 'live_pool_wrap',          True),
        (0x408B7C1C, 'bf6b3c78', 'live_closed_entry',       False),
        (0x406CD6A0, '0d380694', 'z8_dcf_finalize',      True),
        (0x406CD75C, '7ec0ff97', 'z8_dcf_event',         True),
        (0x40EA3638, writer_hex, 'live_writer_wrap', True),
        (0x406CD468, 'ae370694', 'z8_dcf_open',          True),
        (0x402F2D58, 'ff0302d1', 'live_w5_bringup_entry',   False),
        (0x40CF92C8, '7c260094', 'live_pb_dec_res_wrap',    True),
        (0x40CFA384, '4d220094', 'live_pb_dec_res_wrap',    True),
        (0x40CF6150, 'da320014', 'live_pb_dec_res_wrap',    False),
        (0x40F9CB64, '08014039', 'live_shutter_entry',      True),
        (0x4086BD9C, '611e0094', 'live_dcf_dir_filter',     True),
        (0x40F6CFF0, '37bf0094', 'live_shutter_prepare_entry', True),
        (0x40F6E174, 'f8ba0094', 'live_shutter_fire_entry',    True),
        (0x40E30E3C, '3c0f0014', 'live_shutter_dispatch',      False),
        (0x40E98DF4, 'fc0f1bf8', 'z8_live_picture',            False),
        (0x40E9A540, '66f5f897', 'v71r7_layer0_enqueue_hook',  True),
        (0x40CD862C, 'd779d797', 'v71r7_layer0_display_hook',  True),
        (0x40CD72A4, 'e7080094', 'v71r7_layer0_vsync_hook',    True),
        (0x40CD72D4, 'db080094', 'v71r7_layer0_vsync_hook',    True),
        (0x40D67328, 'dbe6ff97', 'v71r7_power_sync_hook',      True),
        (0x40D67340, 'd5e6ff97', 'v71r7_power_sync_hook',      True),
        *(
            [
                (0x407DEA74, '099c9cd2', 'z8_nf_ptp_lookup',     False),
                (0x407DD4A0, '888e9cd2', 'z8_nf_ptp_session',    False),
                (0x40356A74, 'f60f1df8', 'z8_nf_ptp_operations', False),
            ]
            if plan.get('usb_diag_enabled') else []
        ),
        (0x40D09094, '29bf40b9', 'sq_muxer_fps_entry',         False),
        (0x402F72F8, 'f37b48a9', 'sq_vui_fps_entry',           False),
        (0x407269BC, '5f050071', 'sq_audio_mute_entry',        False),
        (0x40D08514, '79040034', 'sq_isp_gate_entry',          False),
        (0x402F66F4, '3d0740f9', 'sq_w5_tail_pad_entry',       False),
        (0x41020F80, 'ab220029', 'sq_key_hook_entry',          False),
        (0x404D8CD4, '09250839', 'sq_imenu_enable_entry',      False),
        (0x404CC4C8, tile0_hex,  'sq_imenu_tile0_entry',       False),
        (0x404D3128, banner_hex, 'sq_imenu_banner_entry',      False),
        (0x4032DC80, desc_hex, 'sq_bmp_desc_entry',          False),
        (0x4032DD60, ptr_hex, 'sq_bmp_ptr_entry',           False),
        (0x4038D510, 'f75bbda9', 'sq_rec_orient_lock_entry',   False),
        (0x40D212A4, 'a20640f9', 'sq_muxer_b_fps_entry',       False),
        (0x40727C0C, '083140b9', 'sq_audio_mute_b_entry',      False),
        (0x40D201DC, 'bd080034', 'sq_isp_gate_b_entry',        False),
        (0x406D2900, '28a41029', 'sq_nctg_fps_entry',          False),
        (0x406D29D4, '28a41129', 'sq_nctg_cap_fps_entry',      False),
        (0x4071AFF0, '03641794', 'sq_pb_cfg_fix_entry',        True),
        (0x402F3EB8, '0a791f53', 'sq_pb_ring_entry',           False),
        (0x40CF9A04, '88020039', 'sq_pb_group_fix_entry',      False),
        (0x40CFA3D8, '1f1c0071', 'sq_pb_prores_1080p_entry',   False),
        (0x4048B2BC, 'ffc300d1', 'sq_imenu_activate_entry',    False),
        (0x4048BCE0, 'e90340b9', 'sq_imenu_release_entry',     False),
        (0x4053C728, 'e103162a', 'sq_g2_focus_text_entry',     False),
        (0x40523ED8, '61620091', 'sq_g1_banner_text_entry',    False),
        (0x405352FC, 'e103162a', 'fp_f2_focus_text_entry',     False),
        (0x40FEAE50, '00013fd6', 'z8_faceprio_a0_trampoline',  True),
        (0x410EDA58, '1b06f397', 'z8_faceprio_a0_post_sync_trampoline', True),
        (0x40FEAEC0, 'ad340094', 'z8_faceprio_a1_trampoline',  True),
        (0x40FEBC68, '3a93f297', 'z8_c2_video_power_trampoline', True),
        (0x40FEBC88, '3700f597', 'z8_c2_video_pol_flg_trampoline', True),
        (0x40C997BC, '80033fd6', 'z8_ipu_snap_trampoline',     True),
        (0x40FE86D0, '7a0cf597', 'z8_route_b_pre_slot29_hook', True),
        (0x410EDCDC, '6a6a0094', 'z8_hook_b1_trampoline',      True),
        (0x40DFF990, 'dceb1194', 'z8_hook_l4_copy_trampoline', True),
        (0x40C9A05C, '881d9bd2', 'z8_hook_ipu_is_ready',       False),
        (0x403EE36C, '8a9e0a94', 'z8_fp_plane3_clut_hook',     True),
        (0x40380A9C, '20030014', 'z8_fp_plane3_box_entry',     False),
        (0x40D51974, '7a9b0994', 'z8_enroll_s2_hook_entry',    True),
        (0x40FF033C, '327d8052', 'z8_cv_thresh_s1_trampoline', True),
        (0x40FF1194, '1f2d0094', 'z8_cv_thresh_s2_trampoline', True),
        *bird_af_hooks(plan, bird_spaf_gates),
        *BOOT_ZONE_HOOKS,
    ]:
        if at not in first and hook_owners.get(sname, '').removeprefix('module:') in plan['disabled_modules']:
            continue
        if at not in first and not media_selection.keep_hook(sname, plan):
            continue
        if not af_services.keep_hook(sname, plan):
            continue
        sname = first.pop(at, sname)
        installed.append(Hook(at, sname, symbols[sname], 'BL' if is_call else 'B'))
        if sname != 'live_writer_wrap':
            # exp_hex holds every instruction that the handler replaces.
            assert s1_img[at - BASE:at - BASE + len(exp_hex) // 2].hex() == exp_hex, (hex(at), sname)
        s1_img[at - BASE:at - BASE + 4] = enc_branch(at, symbols[sname], link=is_call)
    if first:
        raise ValueError(f'No hook to share at {", ".join(map(hex, first))}')
    for mid, m in selected.items():
        for h in m['hooks']:
            if 'before' in h:
                continue
            at, old = int(h['va'], 16) - BASE, bytes.fromhex(h['stock'])
            if s1_img[at:at + len(old)] != old:
                raise ValueError(f'module:{mid}: {h["va"]} is not stock')
            hook = Hook(at + BASE, h['handler'], symbols[h['handler']], h['kind'], len(old))
            s1_img[at:at + hook.size] = hook.encode(old)
            installed.append(hook)

    # The compositor submit guard and GuiTask wait hooks protect LIVE, S&Q, Face and MF Confirm overlays.
    if live_enabled or sq_enabled or face_enabled or 'mf-confirm' in zone_modules:
        evf_ptr_at = s0_syms['fx_native_display_profile'] + 0x100
        s1_img[evf_ptr_at - BASE:evf_ptr_at - BASE + 8] = struct.pack('<Q', symbols['live_ui_evf_submit'])
        gui_wait_target = symbols['live_ui_gui_wait_hook']
        for at, exp_hex in (
            (0x403FE294, 'f775ff97'),  # GuiTask Menu/Idle loop: bl #0x403dba70
            (0x40401274, 'ff69ff97'),  # GuiTask Shooting/LiveView main loop: bl #0x403dba70
            (0x40507284, 'fb51fb97'),  # GuiTask Shooting/LiveView alt loop: bl #0x403dba70
            (0x40616898, '7614f797'),  # GuiTask Movie Playback loop: bl #0x403dba70
            (0x40618B94, 'b70bf797'),  # GuiTask Still Playback loop: bl #0x403dba70
        ):
            assert s1_img[at - BASE:at - BASE + 4].hex() == exp_hex, hex(at)
            installed.append(Hook(at, 'live_ui_gui_wait_hook', gui_wait_target, 'BL'))
            s1_img[at - BASE:at - BASE + 4] = enc_branch(at, gui_wait_target, link=True)
        gui_poll_mask_target = symbols['live_ui_gui_poll_mask_hook']
        assert s1_img[0x403FF520 - BASE:0x403FF520 - BASE + 4].hex() == '5471ff97', '0x403ff520'
        installed.append(Hook(0x403FF520, 'live_ui_gui_poll_mask_hook', gui_poll_mask_target, 'BL'))
        s1_img[0x403FF520 - BASE:0x403FF520 - BASE + 4] = enc_branch(0x403FF520, gui_poll_mask_target, link=True)
    ledger.hook_step(s1_img, installed, symbol_owner, beside='core')
    # Later composition may reuse this mutable image if an optional module is off.
    alias_linked = bytes(s1_img)
    alias_linked_written = tuple(ledger.written.items)

    if live_enabled:
        live_bank = (symbols['z8_auto_live_photo_lo'], symbols['z8_auto_live_photo_hi'])
        hooks_dir = REPO_ROOT / 'modules/live-photo/hooks'
        patch_review = load_mod('z8ext_patch_review', hooks_dir / 'patch_review_call.py')
        patch_shutter = load_mod('z8ext_patch_shutter', hooks_dir / 'patch_shutter_calls.py')
        pre_rev = bytes(s1_img)
        rev_bytes, _ = patch_review.patch(pre_rev, sha256_bytes(pre_rev), symbols['live_review_pop'], bank=live_bank)
        guards = json.loads((hooks_dir / 'callsite-guards-r5.json').read_text(encoding='utf-8'))
        dup_bytes, _ = patch_shutter.patch(rev_bytes, sha256_bytes(rev_bytes), symbols, guards, banks=(live_bank,))

        installed = [Hook(patch_review.SITE, 'live_review_pop', symbols['live_review_pop'], 'BL'),
                     *(Hook(int(h['site'], 0), h['symbol'], symbols[h['symbol']], h['branch']) for h in guards['hooks'])]
        hf_img = bytearray(dup_bytes)
        ledger.hook_step(hf_img, installed, symbol_owner, beside='module:live-photo')
    else:
        hf_img = s1_img

    if live_enabled or photo_enabled:
        installed = []
        for h in json.loads((photo_dir / 'hangfix_hooks.json').read_text(encoding='utf-8'))['hooks']:
            at = int(h['address'], 16)
            before = bytes.fromhex(h['original_hex'])
            if hf_img[at - BASE:at - BASE + len(before)] != before:
                raise ValueError(f'Unexpected pool hook preimage at {at:#x}')
            tgt = symbols[h['target_symbol']]
            installed.append(Hook(at, h['target_symbol'], tgt, h['kind']))
            if h['kind'] == 'PTR64':
                hf_img[at - BASE:at - BASE + 8] = struct.pack('<Q', tgt)
            else:
                hf_img[at - BASE:at - BASE + 4] = enc_branch(at, tgt, link=(h['kind'] == 'BL'))
        if live_enabled and not photo_enabled:
            # Exposure confirmation also feeds Live's shutter gate without any photo effects.
            at = 0x40EAAFC0
            if hf_img[at - BASE:at - BASE + 4] != bytes.fromhex('fc6fbaa9'):
                raise ValueError('Unexpected resize entry during exposure observer installation')
            hook = Hook(at, 'z8_np_hook_resize', symbols['z8_np_hook_resize'], 'B')
            hf_img[at - BASE:at - BASE + 4] = hook.encode(hf_img[at - BASE:at - BASE + 4])
            installed.append(hook)
        ledger.hook_step(hf_img, installed, symbol_owner, beside='core')

    if photo_enabled:
        patch_photo = load_mod('z8ext_patch_photo', photo_dir / 'patch_photo_v69.py')
        photo_bytes, applied_photo = patch_photo.apply(
            bytes(hf_img), symbols, expected_base_sha256=sha256_bytes(bytes(hf_img)),
            film_grain='filmsim-hdf' in plan['enabled_modules'],
            bank=(symbols['z8_auto_core_lo'], symbols['z8_auto_core_hi']))
        v_img = bytearray(photo_bytes)
        ledger.hook_step(v_img, [Hook(int(p['address'], 16), p['symbol'], int(p['target'], 16), p['instruction'])
                                 for p in applied_photo], symbol_owner, beside='core')
    else:
        v_img = hf_img

    # RAM init patches: Setup Ext (2) + Native S&Q (8) + Native Photo f2 (3) + optional Photo LUT Row 47 (2)
    gen_ext = load_mod('z8ext_gen_ext', ext_menu_dir / 'gen_ext_menu_tables.py')
    if plan['font_cjk_enabled']:
        gen_ext.audit_stage3_cjk_glyphs(stage0_bytes, gen_ext.menu_text_sources(ext_menu_dir / 'ext_menu_ui.c') + features.label_source(selected),
                                        s3_fonts / 'cjk_ext_1.hif', s3_fonts / 'cjk_ext_2.hif')
    if face_enabled:
        gen_fpf2 = load_mod('z8ext_gen_fpf2', fp_ui / 'gen_fp_f2_tables.py')

    def linked_range(module: str) -> tuple[int, int]:
        key = native.label(module)
        return symbols[key + '_lo'], symbols[key + '_hi']

    ram_patches = [
        ('core', gen_ext.build_ram_init_patches(
            stage0_bytes,
            parent_desc_va=symbols['v71nf_setup_parent_desc'],
            ext_vector_va=symbols['v71nf_ext_child_vector'],
            ext_desc_va=symbols['v71nf_ext_child_desc'],
            bank=linked_range('core'),
        )),
        *([('module:sq-video', gen_sq.build_ram_init_patches(stage0_bytes, symbols, bank=linked_range('sq-video')))] if sq_enabled else []),
        *([('module:face-priority', gen_fpf2.build_ram_init_patches(stage0_bytes, symbols, bank=linked_range('face-priority')))] if face_enabled else []),
    ]
    if plan.get('bird_af_enabled'):
        at, case, name = BIRD_AF_REPORT
        ram_patches.append(('module:bird-af', [{'name': name, 'file_offset': hex(gen_ext.INIT_FILE + at - gen_ext.INIT_RAM), 'bytes': 8,
                                                'old_hex': struct.pack('<Q', case).hex(), 'new_hex': struct.pack('<Q', symbols[name]).hex()}]))
        if not bird_af_has_spaf(plan, bird_spaf_gates):
            at, case, name = BIRD_AF_SINGLE_FRAME
            ram_patches.append(('module:bird-af', [{'name': name, 'file_offset': hex(at - BASE), 'bytes': 8,
                                                    'old_hex': struct.pack('<Q', case).hex(), 'new_hex': struct.pack('<Q', symbols[name]).hex()}]))
    if plan['lut_3d_enabled']:
        gen_lut = load_mod('z8ext_gen_lut', lut_menu_dir / 'gen_photo_menu_tables.py')
        ram_patches.insert(0, ('module:lut-3d', gen_lut.build_ram_init_patches(
            stage0_bytes,
            parent_desc_va=symbols['v71r7_photo_parent_desc'],
            lut_vector_va=symbols['v71r7_lut_child_vector'],
            lut_desc_va=symbols['v71r7_lut_child_desc'],
            bank=linked_range('lut-3d'),
        )))

    if gen_card_wav is not None:
        ram_patches.append(('module:card-wav', gen_card_wav.build_ram_init_patches(stage0_bytes, symbols)))

    for owner, patches in ram_patches:
        for rp in patches:
            foff = int(rp['file_offset'], 16)
            sz = int(rp['bytes'])
            assert bytes(v_img[foff:foff + sz]) == bytes.fromhex(rp['old_hex']), rp['name']
            v_img[foff:foff + sz] = bytes.fromhex(rp['new_hex'])
        ledger.step(owner, v_img)

    bid1 = stamp_build_id(v_img)
    ledger.step('core', v_img)
    s1_main = s1 / 'stage1.main'
    s1_main.write_bytes(v_img)
    s1_build_json = s1 / 'stage1-build.json'
    s1_build_json.write_text(json.dumps({
        'schema': 'z8-extended.stage1-build/v1',
        'stage1_sha256': sha256_bytes(v_img),
        'build_id': hex(bid1),
        **portrait_layout,
        'live_payload_start': symbols.get('z8_auto_live_photo_lo', 0),
        'live_payload_bytes': symbols.get('z8_auto_live_photo_hi', 0) - symbols.get('z8_auto_live_photo_lo', 0),
        'live_ui_menu_text': hex(symbols['live_ui_menu_text']),
    }, indent=2) + '\n', encoding='utf-8')
    print(f'  [Stage 1 DONE] stage1.main SHA-256 = {sha256_bytes(v_img)} (build_id={bid1:#010x})', flush=True)

    # ── Stage 2: PortraitPB ──
    s2 = out / 'stage2'
    s2.mkdir(exist_ok=True)
    s2_main = s2 / 'stage2.main'
    s2_meta = s2 / 'stage2-portrait.json'
    if portrait_enabled:
        s1_sha = sha256_file(s1_main)
        subprocess.run([
            sys.executable, '-B', str(REPO_ROOT / 'modules/portrait-video/portrait_pb/patch_portrait_pb.py'),
            '--input', str(s1_main), '--expected-sha256', s1_sha,
            '--build-manifest', str(s1_build_json),
            '--output', str(s2_main), '--meta', str(s2_meta),
            '--version', f'z8-extended-{version}{tag}-stage2',
        ], check=True)
        ledger.step('module:portrait-video', s2_main.read_bytes())
    else:
        shutil.copyfile(s1_main, s2_main)
        s2_meta.write_text(json.dumps({'enabled': False}) + '\n', encoding='utf-8')
    s2_sha = sha256_file(s2_main)

    # ── Stage 3: CJK Font Overlay + Identity Stamp ──
    final_main = out / 'main.main'
    ident = f'{version}.{tag}'
    if not plan['font_cjk_enabled']:
        img_f = bytearray(s2_main.read_bytes())
        bid_f = stamp_identity(img_f, version, tag)
        final_main.write_bytes(img_f)
    else:
        subprocess.run([
            sys.executable, '-B', str(font_zh / 'patch_v68.py'),
            '--base-main', str(s2_main), '--expected-base-sha256', s2_sha,
            '--cjk1', str(s3_fonts / 'cjk_ext_1.hif'),
            '--cjk2', str(s3_fonts / 'cjk_ext_2.hif'),
            '--c-src', str(font_zh / 'v68_patch_code.c'),
            '--version', f'z8-extended-{version}{tag}',
            '--identity', ident,
            '--out-main', str(final_main), '--out-json', str(s3 / 'main.json'),
        ], check=True)
        img_f = bytearray(final_main.read_bytes())
        bid_f = stamp_identity(img_f, version, tag)
        final_main.write_bytes(img_f)

    ledger.step('core', img_f)

    # Share one ledger across the fixed image, the WAV extension and SPAF.
    # Each adapter wraps the handler installed by the previous step.
    wav_mod = None
    wav_report = None
    if plan.get('compat_wav_enabled'):
        if with_wav_repo is None:
            raise ValueError('compat/wav enabled: pass --with-wav <PIPA12344/z8-card-wav checkout>')
        from compat.wav import relocate_wav as wav_mod
        live = None
        if live_enabled:
            origins = read_link_map(link_map, object_source)
            live = wav_mod.live_targets(wav_mod.live_functions(functions, origins), placed)
        eg_grown, wav_report = wav_mod.apply_wav(bytearray(final_main.read_bytes()),
                                                 pkg.eg, with_wav_repo, str(lbin), live=live)
        img_g = bytearray(eg_grown[:-2])
        wav_mod.record_writes(ledger, img_g, wav_report)
        bid_f = wav_mod.stamp_grown_build_id(img_g)
        ledger.step('core', img_g)
        final_main.write_bytes(img_g)
        print(f'  [compat/wav] Applied card-WAV shutter sound (EG {wav_report["eg_after_bytes"]} bytes)', flush=True)

    # Optional external South-Bridge single-point AF adapter (compat/spaf).
    spaf_receipt = None
    if plan.get('compat_spaf_enabled'):
        if with_spaf_repo is None:
            raise ValueError('compat/spaf enabled: pass --with-spaf <z8-single-point-subject-detection checkout>')
        spaf_mod = load_mod('z8ext_relocate_spaf', REPO_ROOT / 'compat/spaf/relocate_spaf.py')
        img_s = bytearray(final_main.read_bytes())
        spaf_receipt = spaf_mod.apply_spaf(img_s, stock, with_spaf_repo, nfp_enabled=plan['compat_nfp_enabled'])
        ledger.step('compat:spaf', img_s)
        resume = int(spaf_receipt['text_gate_resume'], 16)
        ledger.gate(spaf_mod.TEXT_HOOK_VA, spaf_mod.GATE_TEXT, resume + 4, resume=resume)
        for at, to in spaf_mod.BIRD_AF_SITES.items():
            ledger.move(at, to)
        bid_f = (wav_mod.stamp_grown_build_id(img_s) if wav_mod is not None
                 else stamp_identity(img_s, version, tag))
        ledger.step('core', img_s)
        final_main.write_bytes(img_s)
        print(f'  [compat/spaf] Applied single-point AF v36-lite overlay: {spaf_receipt}', flush=True)

    main_bytes = final_main.read_bytes()
    (out / 'ownership.json').write_text(json.dumps(ledger.report(), indent=0) + '\n', encoding='utf-8')
    ledger.finish(main_bytes)
    if spaf_receipt is not None:
        spaf_mod.verify_hooks(main_bytes, spaf_receipt)
    alias_audit = _final_alias_audit(
        main_bytes, alias_linked, active_banks_for_alias, plan, placed,
        (symbols['z8_zone_state_lo'], symbols['z8_zone_state_hi']), nfp_reserved_guards,
        stock=ledger.stock, linked_written=alias_linked_written, written=tuple(ledger.written.items),
    )
    if alias_audit['total_hits']:
        raise ValueError(f"Final MAIN physical-alias collision: {alias_audit['literal_hits'][:5]} "
                         f"{alias_audit['movz_movk_hits'][:5]}")
    alias_owners = alias_audit['ownership']
    (out / 'alias-ownership.json').write_text(json.dumps(alias_owners, indent=2) + '\n', encoding='utf-8')
    print(f"  [final MAIN] {alias_audit['alias_pages']} pages checked, "
          f"{alias_owners['checked']} references outside link-time and adapter pages verified", flush=True)
    for lo, hi in dram_regions(load_resources()):
        if RW_ALIAS[0] <= lo < RW_ALIAS[1] and any(main_bytes[lo - RW_ALIAS_DELTA - BASE:hi - RW_ALIAS_DELTA - BASE]):
            raise ValueError(f'Writable region {lo:#x}..{hi:#x} covers code or data of the image')
    for name, (lo, hi) in reserve.items():
        if main_bytes[lo - BASE:hi - BASE] != s1_img[lo - BASE:hi - BASE]:
            raise ValueError(f'{name} modified after linking')
    if any(main_bytes[guard_lo - BASE:guard_hi - BASE]):
        raise ValueError('NFP Log recording workspace must be zero in final MAIN')
    if plan.get('bird_af_enabled'):
        _verify_bird_hooks(s1_img, main_bytes, spaf_mod.BIRD_AF_SITES if plan['compat_spaf_enabled'] else None, bird_af_hooks(plan, bird_spaf_gates))
    if af_runtime:
        pos = 0x40E98DF4 - BASE
        if main_bytes[pos:pos + 4] != s1_img[pos:pos + 4]:
            raise ValueError('z8_live_picture call site modified after linking')
    for name in ('boot_zone', 'feature_zone'):
        lo, hi = bounds[name]
        if main_bytes[lo - BASE:hi - BASE] != s1_img[lo - BASE:hi - BASE]:
            raise ValueError(f'{name} modified after linking')
    for lo, hi in (BOOT_MARK_FLASH, (symbols['z8_zone_state_lo'] - RW_VIEW, symbols['z8_zone_state_hi'] - RW_VIEW)):
        if any(main_bytes[lo - BASE:hi - BASE]):
            raise ValueError(f'{lo:#x}..{hi:#x} is behind writable memory and must be zero')
    for name, (lo, hi) in retired.items():
        if any(main_bytes[lo - BASE:hi - BASE]):
            raise ValueError(f'Retired bank {name} is not empty')
    report = zone_report(zone_modules, symbols, placed, manifests)
    native.complete_report(report, plan, symbols, placed, early.report())
    (out / 'zone.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    if sq_enabled:
        gen_sq.verify_video_parent(main_bytes, stage0_bytes, plan['compat_nfp_enabled'])
    core2_meta = core2.verify(main_bytes, plan['xm6_dsp_enabled'] and af_runtime, pose=use_pose)
    start = CS_PATHS - BASE
    if main_bytes[start:start + len(cs_paths)] != cs_paths:
        raise ValueError('Cardslot paths changed during composition')
    # Only the card router may reference the old directory.
    if b'\\FENESTRA' in main_bytes[:start] or b'\\FENESTRA' in main_bytes[start + len(cs_paths):]:
        raise ValueError('Unexpected direct use of the legacy card path')
    for sig in (b'FXBOOT1', b'FXCONF1', b'WonderLantern', b'STARTUP-Z8.0', b'BOOT-Z8.FLAG',
                b'LIVEPHOTO.WLM', b'FILMSIM.WLM', b'SLOTCARD.WLM', b'PORTRAIT.WLM', b'FXLUT.WLM'):
        assert main_bytes.find(sig) == -1, f'Forbidden legacy signature found: {sig!r}'

    # Optional Z8UI LVGL+OpenVG payload (auto-placed in Stage 1 feature_zone alongside z8_font).
    z8ui_receipt = None
    if plan.get('ui_backend') == 'lvgl':
        assert with_z8ui_repo is not None
        if plan['font_cjk_enabled']:
            # Per-language Z8UI + dynamic module glyph audit matching runtime z8_font_chain_init_stock() chains.
            gen_ext = load_mod('z8ext_gen_ext', REPO_ROOT / 'core/runtime/ext_menu/gen_ext_menu_tables.py')
            s3_fonts = out / 'stage3/fonts'
            mb_stock = stock_main_path.read_bytes()
            f0 = gen_ext.parse_hif_cmap(gen_ext.extract_stock_font(mb_stock, 0))
            f2 = gen_ext.parse_hif_cmap(gen_ext.extract_stock_font(mb_stock, 2))
            f13 = gen_ext.parse_hif_cmap(gen_ext.extract_stock_font(mb_stock, 13))
            f18 = gen_ext.parse_hif_cmap(gen_ext.extract_stock_font(mb_stock, 18))
            f20 = gen_ext.parse_hif_cmap(gen_ext.extract_stock_font(mb_stock, 20))
            extra_cmap = (
                gen_ext.parse_hif_cmap((s3_fonts / 'cjk_ext_1.hif').read_bytes())
                | gen_ext.parse_hif_cmap((s3_fonts / 'cjk_ext_2.hif').read_bytes())
                | {0x21A9, 0x2713}
            )
            stock_cmaps = {
                'en': f20 | f2 | f18,
                'sc': f2 | f18,
                'tc': f0 | f18,
                'ja': f13 | f18,
            }
            selected_chars = {
                lang: ''.join(sorted({
                    ch
                    for m in selected.values()
                    for t in features.texts(m)
                    for ch in t[lang]
                    if ord(ch) > 127
                }))
                for lang in features.LANGUAGES
            }
            z8ui_by_lang = features.merge_shown_characters(
                features.z8ui_shown_characters(REPO_ROOT, Path(with_z8ui_repo)),
                selected_chars,
            )
            missing_by_lang = features.audit_z8ui_glyphs(z8ui_by_lang, stock_cmaps, extra_cmap)
            assert not missing_by_lang, (
                'Z8UI text contains glyphs absent from per-language runtime font chains: '
                + '; '.join(
                    f'[{lang}] ' + ', '.join(f'{c} U+{ord(c):04X}' for c in chars)
                    for lang, chars in missing_by_lang.items()
                )
            )
        z_lo = symbols['z8_zone_code_lo']
        z_hi = symbols['z8_zone_code_hi']
        entry_va = symbols['z8ui_entry_table']
        font_va = symbols['z8_font_entry_table']
        assert z_lo <= entry_va < z_hi, f'z8ui_entry_table ({entry_va:#x}) outside feature_zone ({z_lo:#x}..{z_hi:#x})'
        assert z_lo <= font_va < z_hi, f'z8_font_entry_table ({font_va:#x}) outside feature_zone ({z_lo:#x}..{z_hi:#x})'
        assert main_bytes[entry_va - BASE:entry_va - BASE + 4] == b'Z8UI', 'z8ui_entry_table magic mismatch in MAIN'
        assert main_bytes[font_va - BASE:font_va - BASE + 4] == b'Z8FT', 'z8_font_entry_table magic mismatch in MAIN'
        z8ui_receipt = {
            'bank_name': 'feature_zone',
            'zone_lo': f'0x{z_lo:08X}',
            'zone_hi': f'0x{z_hi:08X}',
            'zone_code_bytes': z_hi - z_lo,
            'data_bytes': 0,
            'bss_bytes': 0,
            'rom_bank_status': 'feature_zone_auto',
            'injected_into_main': True,
            'entry_table_va': f'0x{entry_va:08X}',
            'font_entry_va': f'0x{font_va:08X}',
            'symbols': {
                k: f'0x{symbols[k]:08X}'
                for k in ('z8ui_entry_table', 'z8_font_entry_table', 'z8ui_host_open',
                          'z8ui_host_sync', 'z8ui_host_input', 'z8ui_host_close', 'z8ui_zp_backend')
                if k in symbols
            },
        }
        print(f'  [Stage 1 Z8UI feature_zone] entry={z8ui_receipt["entry_table_va"]} font={z8ui_receipt["font_entry_va"]} zone={z8ui_receipt["zone_lo"]}..{z8ui_receipt["zone_hi"]}', flush=True)

    # ── Stage 4: Pack .bin via standalone core/package ──
    pkg_name = None
    pkg_sha = None
    eg_final = None
    if not main_only:
        pkg_name = package_filename(version)
        eg_name = eg_module_name(version, tag)
        if plan.get('compat_wav_enabled'):
            eg_final = main_bytes + __import__('binascii').crc_hqx(main_bytes, 0).to_bytes(2, 'big')
            packet = wav_mod.pack_grown(pkg, eg_final, eg_name)
            if wav_mod.read_grown(pkg, packet, eg_name) != eg_final:
                raise ValueError('Packaged card-WAV EG differs from the final build')
        else:
            packet, _ = pkg.replace_main(main_bytes, eg_name)
        pkg_out = out / pkg_name
        pkg_out.write_bytes(packet)
        pkg_sha = sha256_bytes(packet)
        (out / 'SHA256SUMS.txt').write_text(f'{pkg_sha}  {pkg_name}\n', encoding='utf-8')
        print(f'  [Stage 4 DONE] {pkg_name} SHA-256 = {pkg_sha}', flush=True)

    wav_receipt = _wav_receipt(wav_report, main_bytes, eg_final) if wav_report is not None else None
    receipt = {
        'schema': 'z8-extended.build-receipt/v1',
        'ui_backend': plan.get('ui_backend', 'scene'),
        'ui_direct_paint': ui_direct_paint,
        'z8ui': z8ui_receipt,
        'identity': ident,
        'build_id': hex(bid_f),
        'plan': plan,
        'package_filename': pkg_name,
        'package_sha256': pkg_sha,
        'main_sha256': wav_receipt['payload_sha256'] if wav_receipt is not None else sha256_bytes(main_bytes),
        'stock_package_sha256': STOCK_PACKAGE_SHA256,
        'compat_nfp_applied': bool(nfp_receipt),
        'physical_aliases': {
            'total_hits': alias_audit['total_hits'],
            'alias_pages': alias_audit['alias_pages'],
            'mandatory_pages': alias_audit['mandatory_pages'],
            'ownership': {k: v for k, v in alias_owners.items() if k != 'references'},
        },
        'compat_spaf_applied': bool(spaf_receipt),
        'compat_spaf': spaf_receipt,
        'compat_wav_applied': bool(wav_receipt),
        'compat_wav': wav_receipt,
        'bird_spaf_gates': bool(plan.get('bird_spaf_gates') or bird_spaf_gates),
        'xm6_core2': core2_meta,
    }
    (out / 'manifest.json').write_text(json.dumps(receipt, indent=2) + '\n', encoding='utf-8')
    return receipt
