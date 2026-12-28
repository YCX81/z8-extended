#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Check in finished builds that a module left out of them leaves nothing behind.

    python3 -B tests/check_feature_residue.py --stock STOCK_MAIN [--nfp BUNDLE] BUILD_DIR...

Each BUILD_DIR is the --output-dir of a build. For every module with a manifest that is not in a build:
its hook sites hold the instructions they have without it, the link contains none of its objects, no write
belongs to it, the state area has no room for it, and its texts, file name and file identity are not in
the image. Builds that differ by one module may differ only in the feature zone, at the sites of that
module, and in references to code that moved.
"""
from __future__ import annotations

import argparse
import functools
import importlib.util
import json
import re
import struct
import sys
from concurrent.futures import ProcessPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from core.pipeline import features, zone  # noqa: E402
from core.pipeline.ownership import changed_words  # noqa: E402

BASE = 0x40160000
MANIFESTS = zone.load_manifests(ROOT)
# Texts that code outside the manifests also uses, for example "Status".
COMMON = {t for top in ('core', 'modules') for p in (ROOT / top).rglob('*') if p.suffix in ('.c', '.h', '.inc')
          for t in re.findall(r'"([^"\n]*)"', p.read_text(encoding='utf-8'))}


def at(image: bytes, va: int, size: int) -> bytes:
    return image[va - BASE:va - BASE + size]


class Build:
    def __init__(self, directory: Path, bases: dict[bool, bytes]):
        self.name = directory.name
        self.image = (directory / 'main.main').read_bytes()
        self.nfp = json.loads((directory / 'manifest.json').read_text())['compat_nfp_applied']
        self.base = bases[self.nfp]
        self.report = json.loads((directory / 'zone.json').read_text())
        self.owned = json.loads((directory / 'ownership.json').read_text())
        self.map = text = (directory / 'stage1/payload.map').read_text()
        self.modules = frozenset(self.report['modules'])
        # Stock code that gets the address of a handler
        self.addresses = [(int(h['va'], 16), len(h['stock']) // 2) for m in self.modules for h in MANIFESTS[m]['hooks'] if h['kind'] == 'ADDR']
        # The start-up code holds the size of the zone and its check sum. 0x401FE060 is the build ID.
        self.start = [(int(a, 16), int(n, 16)) for a, n in
                      [('401fe060', '4'), *re.findall(r'^\s*([0-9a-f]+)\s+[0-9a-f]+\s+([0-9a-f]+)\s+\d+\s+\S*/bootzone_\S+$', text, re.MULTILINE)]]


def branch_target(word: int, va: int) -> int | None:
    if word & 0x7C000000 != 0x14000000:
        return None
    offset = word & 0x3FFFFFF
    return va + 4 * (offset - (1 << 26) if offset >> 25 else offset)


def is_zone_adrp(word: int, va: int, register: int) -> bool:
    if word & 0x9F00001F != 0x90000000 | register:
        return False
    pages = (word >> 5 & 0x7FFFF) << 2 | word >> 29 & 3
    page = (va & ~0xFFF) + ((pages - ((pages >> 20) << 21)) << 12)
    # Code, or the writable view of the state behind it
    return any(lo <= page < hi for lo, hi in (zone.ZONE, tuple(a + zone.RW_VIEW for a in zone.ZONE)))


def zone_page(image: bytes, va: int, register: int) -> bool:
    """An adrp shortly before va puts a page of the zone into the register."""
    return any(is_zone_adrp(struct.unpack_from('<I', image, va - back - BASE)[0], va - back, register) for back in range(4, 68, 4))


def absent(b: Build, mid: str) -> list[str]:
    m, out = MANIFESTS[mid], []
    hooks = {int(h['va'], 16): h for h in b.owned['hooks']}
    for h in m['hooks']:
        va, size = int(h['va'], 16), len(h['stock']) // 2
        found = at(b.image, va, size)
        if 'before' in h:
            left = hooks.get(va)
            if left is None or left['handler'] not in {h['before'], *(x['handler'] for o in b.modules for x in MANIFESTS[o]['hooks'] if x['va'] == h['va'])}:
                out.append(f'{va:#x}: the shared site does not lead to {h["before"]}')
        elif found != at(b.base, va, size):
            out.append(f'{va:#x}: {found.hex()} is not what the site has without the module')
        elif va in hooks:
            out.append(f'{va:#x}: still listed as a hook')
    out += [f'{w["lo"]}..{w["hi"]} was written for it' for w in b.owned['written'] if w['owner'] == f'module:{mid}']
    if f'/zone_{mid}_' in b.map:
        out.append('one of its objects was linked')
    own = [t.encode('utf-16-le') + bytes(2) for x in features.texts(m) for t in x.values() if len(t) > 5 and t not in COMMON]
    others = {t.encode('utf-16-le') + bytes(2) for o in b.modules for x in features.texts(MANIFESTS[o]) for t in x.values()}
    needles = [t for t in own if not any(t in x for x in others)]
    if 'config' in m:
        needles += [features.file_stem(mid).encode() + b'\0', m['config']['magic'].encode()]
    code = at(b.image, zone.ZONE[0], zone.ZONE[1] - zone.ZONE[0])
    for n in needles:
        # Four letters can also occur by chance in 82 MB of stock data, but not in the zone.
        if n in code or (len(n) > 8 and b.image.count(n) > b.base.count(n)):
            out.append(f'the image contains {n!r}')
    return out


def pair(small: Build, large: Build, mid: str) -> tuple[list[str], int]:
    """Differences outside the zone between two builds that differ by one module."""
    sites = [(int(h['va'], 16), len(h['stock']) // 2) for h in MANIFESTS[mid]['hooks']]
    out, moved = [], 0
    for lo, hi in changed_words(small.image, large.image):
        for off in range(lo & ~3, hi, 4):
            va = off + BASE
            if zone.ZONE[0] <= va < zone.ZONE[1] or any(a <= va < a + n for a, n in sites):
                continue
            old, new = (struct.unpack_from('<I', x.image, off)[0] for x in (small, large))
            targets = [branch_target(w, va) for w in (old, new)]
            if all(t is not None and zone.ZONE[0] <= t < zone.ZONE[1] for t in targets) and (old ^ new) >> 26 == 0:
                moved += 1
            elif not (old ^ new) & ~(0xFFF << 10) and (old >> 24 == 0x91 or old >> 24 & 0x3F == 0x39) \
                    and all(zone_page(x.image, va, old >> 5 & 31) for x in (small, large)):   # low half of an adrp pair
                moved += 1
            elif any(a <= va < a + n for a, n in small.start):
                moved += 1
            elif old & 31 == new & 31 and all(is_zone_adrp(w, va, w & 31) for w in (old, new)):
                moved += 1
            elif any(x <= va < x + n for x, n in small.addresses):
                moved += 1
            elif zone.ZONE[0] <= old < zone.ZONE[1] and zone.ZONE[0] <= new < zone.ZONE[1]:
                moved += 1
            else:
                out.append(f'{va:#x}: {old:08x} {new:08x}')
    return out, moved


def reference(stock: Path, nfp: Path | None) -> dict[bool, bytes]:
    """The image before any module: stock, and stock with NFP."""
    out = {False: stock.read_bytes()}
    if nfp:
        spec = importlib.util.spec_from_file_location('apply_nfp', ROOT / 'compat/nfp/apply_nfp.py')
        apply_nfp = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(apply_nfp)
        image = bytearray(out[False])
        apply_nfp.apply(image, bundle_dir=nfp)
        apply_nfp.compact_language_blocks(image)
        out[True] = bytes(image)
    return out


def start(stock: Path, nfp: Path | None) -> None:
    global load
    bases = reference(stock, nfp)
    load = functools.lru_cache(maxsize=4)(lambda directory: Build(directory, bases))


def check_build(directory: Path) -> tuple[str, list[str]]:
    b = load(directory)
    left_out = sorted(set(MANIFESTS) - b.modules)
    return f'{b.name}: with {", ".join(sorted(b.modules)) or "no module"}; {len(left_out)} absent', [f'{mid}: {p}' for mid in left_out for p in absent(b, mid)]


def check_pair(dirs: tuple[Path, Path, str]) -> tuple[str, list[str]]:
    small, large = map(load, dirs[:2])
    problems, moved = pair(small, large, dirs[2])
    return f'{small.name} -> {large.name} (+{dirs[2]}): {moved} moved references', problems


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument('--stock', type=Path, required=True)
    ap.add_argument('--nfp', type=Path, help='relocated bundle, for builds with NFP')
    ap.add_argument('--jobs', type=int, default=4)
    ap.add_argument('builds', type=Path, nargs='+')
    args = ap.parse_args()
    kind = {d: (json.loads((d / 'manifest.json').read_text())['compat_nfp_applied'], frozenset(json.loads((d / 'zone.json').read_text())['modules']))
            for d in args.builds}
    if any(nfp for nfp, _ in kind.values()) and not args.nfp:
        ap.error('a build has NFP: --nfp is needed')
    pairs = [(a, b, *(kind[b][1] - kind[a][1])) for a in args.builds for b in args.builds
             if kind[a][0] == kind[b][0] and kind[a][1] < kind[b][1] and len(kind[b][1] - kind[a][1]) == 1]
    bad = 0
    with ProcessPoolExecutor(args.jobs, initializer=start, initargs=(args.stock, args.nfp)) as pool:
        for title, problems in (*pool.map(check_build, args.builds), *pool.map(check_pair, pairs)):
            bad += len(problems)
            print(f'{title}; {len(problems)} problems')
            for p in problems[:20]:
                print('   ', p)
    print('passed' if not bad else f'{bad} problems')
    return bool(bad)


if __name__ == '__main__':
    raise SystemExit(main())
