# SPDX-License-Identifier: GPL-3.0-only
"""Module registry loader, dependency resolver, and ROM bank collision auditor."""
from __future__ import annotations

import json
from dataclasses import dataclass
from pathlib import Path

from core.pipeline.zone import ZONE, load_manifests, zone_limits

REPO_ROOT = Path(__file__).resolve().parents[2]
REGISTRY_PATH = REPO_ROOT / 'modules/registry.json'
NFP_MANIFEST_PATH = REPO_ROOT / 'compat/nfp/manifest.json'

# Upstream NFP v0.5.2 unrelocated code/data/RAM regions that must remain free
# whenever --with-nfp is active.
NFP_V052_UNRELOCATED_BANKS: tuple[tuple[str, int, int], ...] = (
    ('nfp_prores',        0x408C0000, 0x408C6000),
    ('nfp_anamorphic_hi', 0x40974000, 0x40976000),
    ('nfp_ap_state',      0x4097F000, 0x40980000),
    ('nfp_pixelshift',    0x40990000, 0x409B0000),
    ('nfp_quality_png',   0x40A20000, 0x40A24000),
    ('nfp_video_menu',    0x40A30000, 0x40A32000),
    ('nfp_log_workspace', 0x40B0E000, 0x40B10000),
    ('nfp_log_icons',     0x40B20000, 0x40B45000),
)


@dataclass(frozen=True)
class BankSpan:
    owner: str
    name: str
    lo: int
    hi: int

    @property
    def size(self) -> int:
        return self.hi - self.lo


def load_registry(path: Path = REGISTRY_PATH) -> dict:
    data = json.loads(path.read_text(encoding='utf-8'))
    if data.get('schema') != 'z8-extended.modules/v1':
        raise ValueError(f'Unsupported module registry schema: {data.get("schema")}')
    return data


def load_nfp_manifest(path: Path = NFP_MANIFEST_PATH) -> dict:
    data = json.loads(path.read_text(encoding='utf-8'))
    if data.get('schema') != 'z8-extended.compat.nfp/v1':
        raise ValueError(f'Unsupported NFP compat manifest schema: {data.get("schema")}')
    return data


def resolve_selection(
    registry: dict,
    *,
    profile: str = 'full',
    enable: list[str] | None = None,
    disable: list[str] | None = None,
) -> list[str]:
    """Resolve enabled module IDs from profile + explicit enable/disable overrides."""
    profiles = registry['profiles']
    if profile not in profiles:
        raise ValueError(f'Unknown profile {profile!r}; available: {sorted(profiles)}')

    all_modules = registry['modules']
    selected = set(profiles[profile]['modules'])

    for mod in enable or []:
        if mod not in all_modules:
            raise ValueError(f'Unknown module to enable: {mod!r}')
        selected.add(mod)

    for mod in disable or []:
        if mod not in all_modules:
            raise ValueError(f'Unknown module to disable: {mod!r}')
        if not all_modules[mod].get('optional', False):
            raise ValueError(f'Module {mod!r} is required by the current EL1 runtime and cannot be disabled')
        selected.discard(mod)

    if set(disable or ()).intersection(enable or ()):
        raise ValueError('Cannot both enable and disable the same module')
    for mid, spec in all_modules.items():
        if spec.get('depends') != ['core']:
            raise ValueError(f'{mid}: optional features may only depend on core services')

    # Preserve registry declaration order for determinism
    return [m for m in all_modules if m in selected]


def collect_banks(registry: dict, enabled_modules: list[str], *, include_nfp: bool = False,
                  include_wav: bool = False) -> list[BankSpan]:
    """Collect all ROM bank spans for core + enabled modules and enabled external adapters."""
    spans: list[BankSpan] = []
    for b in registry['core']['banks']:
        spans.append(BankSpan('core', b['name'], int(b['lo'], 16), int(b['hi'], 16)))

    for mod_id in enabled_modules:
        mod = registry['modules'][mod_id]
        for b in mod.get('banks', []):
            spans.append(BankSpan(f'module:{mod_id}', b['name'], int(b['lo'], 16), int(b['hi'], 16)))

    for name, active in (('nfp', include_nfp), ('wav', include_wav)):
        if active:
            for b in registry['compat_adapters'][name].get('relocated_banks', []):
                spans.append(BankSpan(f'compat:{name}', b['name'], int(b['lo'], 16), int(b['hi'], 16)))

    return sorted(spans, key=lambda s: (s.lo, s.hi))


def audit_bank_overlaps(spans: list[BankSpan]) -> list[tuple[BankSpan, BankSpan]]:
    """Return list of any overlapping (span_a, span_b) pairs."""
    overlaps: list[tuple[BankSpan, BankSpan]] = []
    ordered = sorted(spans, key=lambda s: (s.lo, s.hi))
    for i, a in enumerate(ordered):
        if a.lo >= a.hi:
            raise ValueError(f'Invalid bank range for {a.owner}/{a.name}: {a.lo:#x}..{a.hi:#x}')
        for b in ordered[i + 1:]:
            if b.lo < a.hi:
                overlaps.append((a, b))
            else:
                break
    return overlaps


VALID_UI_BACKENDS: tuple[str, ...] = ('scene', 'lvgl')
def build_plan(
    *,
    profile: str = 'full',
    enable: list[str] | None = None,
    disable: list[str] | None = None,
    with_nfp: bool = False,
    with_wav: bool = False,
    no_xm6: bool = False,
    skip_fontzh: bool = False,
    zone_start: int | None = None,
    ui_backend: str = 'scene',
) -> dict:
    """Produce a deterministic, overlap-checked build plan dictionary."""
    if ui_backend not in VALID_UI_BACKENDS:
        raise ValueError(f'Unknown UI backend {ui_backend!r}; available: {list(VALID_UI_BACKENDS)}')
    registry = load_registry()
    enabled = resolve_selection(registry, profile=profile, enable=enable, disable=disable)
    # A module with requires_compat exists only when each adapter it names is
    # active in this build. It moves from enabled to disabled.
    active_compat = ({'nfp'} if with_nfp else set()) | ({'wav'} if with_wav else set())
    enabled = [m for m in enabled
               if set(registry['modules'][m].get('requires_compat', ())) <= active_compat]
    if no_xm6 and 'pose18' in enabled:
        raise ValueError('pose18 requires XM6 Core 2')
    disabled = [m for m in registry['modules'] if m not in enabled]
    lut_3d_enabled = 'lut-3d' in enabled
    bird_af_enabled = 'bird-af' in enabled
    start, _ = zone_limits(ZONE[0] if zone_start is None else zone_start)
    automatic = load_manifests(REPO_ROOT)
    native = {}
    for mid, spec in registry['modules'].items():
        placement = spec.get('placement')
        if mid in automatic:
            if placement is not None:
                raise ValueError(f'{mid}: two placement recipes')
        elif placement not in ('early', 'linked', 'early+linked') or spec.get('banks'):
            raise ValueError(f'{mid}: missing placement recipe or fixed module bank')
        elif mid in enabled:
            native[mid] = placement
    if with_wav and 'card-wav' in enabled:
        raise ValueError('Choose either --enable card-wav or --with-wav, not both')
    spans = collect_banks(registry, enabled, include_nfp=with_nfp, include_wav=with_wav)
    overlaps = audit_bank_overlaps(spans)
    if overlaps:
        a, b = overlaps[0]
        raise ValueError(
            f'ROM bank collision between {a.owner}/{a.name} ({a.lo:#x}..{a.hi:#x}) '
            f'and {b.owner}/{b.name} ({b.lo:#x}..{b.hi:#x})'
        )
    if with_nfp:
        for s in spans:
            for gname, glo, ghi in NFP_V052_UNRELOCATED_BANKS:
                if s.lo < ghi and glo < s.hi:
                    raise ValueError(
                        f'ROM bank collision between {s.owner}/{s.name} ({s.lo:#x}..{s.hi:#x}) '
                        f'and upstream NFP v0.5.2 {gname} ({glo:#x}..{ghi:#x})'
                    )
    return {
        'schema': 'z8-extended.build-plan/v1',
        'profile': profile,
        'enabled_modules': enabled,
        'core_services': sorted({s for m in enabled for s in registry['modules'][m].get('services', ())}),
        'disabled_modules': disabled,
        'lut_3d_enabled': lut_3d_enabled,
        'usb_diag_enabled': 'usb-diag' in enabled,
        'bird_af_enabled': bird_af_enabled,
        # Modules that the linker places, and where it starts.
        'zone_modules': [m for m in enabled if m in automatic],
        'native_modules': list(native),
        'placement': {m: native.get(m, 'manifest') for m in enabled},
        'zone_start': start,
        'compat_nfp_enabled': with_nfp,
        'compat_wav_enabled': with_wav,
        'xm6_dsp_enabled': not no_xm6,
        'font_cjk_enabled': not skip_fontzh,
        'ui_backend': ui_backend,
        'ui_direct_paint': ui_backend == 'lvgl',
        'ui_zone_placed': ui_backend == 'lvgl',
        'total_bank_bytes': sum(s.size for s in spans),
        'banks': [
            {
                'owner': s.owner,
                'name': s.name,
                'lo': f'0x{s.lo:08X}',
                'hi': f'0x{s.hi:08X}',
                'bytes': s.size,
            }
            for s in spans
        ],
    }
