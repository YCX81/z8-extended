# SPDX-License-Identifier: GPL-3.0-only
"""Registry of fixed resources: DRAM blocks, request bits, hooks and patched stock bytes.

modules/resources.json is written by hand. modules/patch_sites.json lists the stock bytes each
owner changes without a named hook. A build that stops on unregistered bytes lists them in
<output-dir>/ownership.json. Review them, then run:

    python3 -B -m core.pipeline.resources <output-dir>/ownership.json

This adds the patched bytes and prints the hook entries to paste into modules/resources.json.
"""
from __future__ import annotations

import ast
import io
import json
import operator
import re
import sys
import tokenize
from collections.abc import Iterable, Iterator
from pathlib import Path

from core.pipeline.ownership import Area, SpanMap
from core.pipeline.registry import NFP_V052_UNRELOCATED_BANKS, REPO_ROOT, collect_banks, load_registry

RESOURCES_PATH = REPO_ROOT / 'modules/resources.json'
PATCH_SITES_PATH = REPO_ROOT / 'modules/patch_sites.json'

# Boot-cleared DRAM taken from the General heap. Everything in it is ours.
RESERVED_DRAM = (0xA1162B000, 0xA1172B000)
# Writable view of the code area. State there also occupies the ROM bytes behind it.
RW_ALIAS_DELTA = 0x9CF600000
RW_ALIAS = (0x40168000 + RW_ALIAS_DELTA, 0x41600000 + RW_ALIAS_DELTA)
STOCK_DATA_LO = 0x41647000
CUSTOM_ROM = (0x408C0000, 0x40C00000)

SOURCE_DIRS = ('core', 'modules', 'compat')
C_SUFFIXES = {'.c', '.h', '.S', '.inc'}


def load_resources(path: Path = RESOURCES_PATH) -> dict:
    data = json.loads(path.read_text(encoding='utf-8'))
    if data.get('schema') != 'z8-extended.resources/v1':
        raise ValueError(f'Unsupported resource schema: {data.get("schema")}')
    return data


def load_patch_sites(path: Path = PATCH_SITES_PATH) -> dict[str, list[tuple[int, int]]]:
    data = json.loads(path.read_text(encoding='utf-8'))
    if data.get('schema') != 'z8-extended.patch-sites/v1':
        raise ValueError(f'Unsupported patch site schema: {data.get("schema")}')
    return {owner: [(int(lo, 16), int(hi, 16)) for lo, hi in (s.split('-') for s in sites)]
            for owner, sites in data['sites'].items()}


# ── Patched stock bytes ──

def named_sites(resources: dict) -> list[Area]:
    """Hooks and shared patches. A hook covers every instruction it displaces."""
    out = []
    for kind in ('hooks', 'patches'):
        for h in resources[kind]:
            va = int(h['va'], 16)
            out.append(Area(va, va + h.get('bytes', 4), h['owner'], tuple(h.get('shared_with', ())),
                            symbol=h.get('handler', '')))
    return out


def all_areas(registry: dict, resources: dict, sites: dict[str, list[tuple[int, int]]]) -> list[Area]:
    """Everything any owner may change, for all modules and adapters together."""
    areas = [Area(b.lo, b.hi, b.owner, bank=True)
             for b in collect_banks(registry, list(registry['modules']), include_nfp=True, include_spaf=True)]
    areas += [Area(lo, hi, 'compat:nfp', bank=True) for _, lo, hi in NFP_V052_UNRELOCATED_BANKS]
    areas += named_sites(resources)
    areas += [Area(lo, hi, owner) for owner, spans in sites.items() for lo, hi in spans]
    return areas


def owners_for_plan(plan: dict) -> set[str]:
    owners = {'core', *(f'module:{m}' for m in plan['enabled_modules'])}
    if plan['compat_nfp_enabled']:
        owners.add('compat:nfp')
    if plan['compat_spaf_enabled']:
        owners.add('compat:spaf')
    return owners


def areas_for_plan(plan: dict) -> list[Area]:
    """Areas of the owners that take part in this build."""
    owners = owners_for_plan(plan)
    return [a for a in all_areas(load_registry(), load_resources(), load_patch_sites())
            if owners & {a.owner, *a.shared}]


def audit_areas(areas: Iterable[Area]) -> list[str]:
    problems, taken = [], SpanMap()
    for a in areas:
        if a.lo >= a.hi or a.lo % 4 or (not a.bank and a.hi % 4):
            problems.append(f'Invalid range {a.lo:#x}..{a.hi:#x} of {a.owner}')
            continue
        clash = taken.overlapping(a.lo, a.hi)
        for lo, hi, b in clash:
            problems.append(f'{a.owner} {a.symbol or "area"} {a.lo:#x}..{a.hi:#x} overlaps '
                            f'{b.owner} {b.symbol or "area"} {lo:#x}..{hi:#x}')
        if not clash:
            taken.put(a.lo, a.hi, a)
    return problems


# ── DRAM blocks and request bits ──

def dram_spans(resources: dict) -> list[tuple[int, int, dict]]:
    return sorted(((int(d['lo'], 16), int(d['hi'], 16), d) for d in resources['dram']), key=lambda x: x[:2])


def audit_dram(resources: dict, areas: Iterable[Area]) -> list[str]:
    problems = []
    spans = dram_spans(resources)
    for lo, hi, d in spans:
        if lo >= hi:
            problems.append(f'Invalid DRAM block {d["name"]}')
        if any(not lo < int(f, 16) < hi for f in d.get('fields', ())):
            problems.append(f'DRAM block {d["name"]} has a field outside its range')
        if not any(wlo <= lo and hi <= whi for wlo, whi in (RESERVED_DRAM, RW_ALIAS)):
            problems.append(f'DRAM block {d["name"]} is outside the reserved memory')
        if RW_ALIAS[0] <= lo < RW_ALIAS[1]:
            for a in areas:
                if a.lo < hi - RW_ALIAS_DELTA and lo - RW_ALIAS_DELTA < a.hi:
                    problems.append(f'DRAM block {d["name"]} aliases ROM {a.lo:#x}..{a.hi:#x} of {a.owner}')
    for (_, ahi, a), (blo, _, b) in zip(spans, spans[1:]):
        if blo < ahi:
            problems.append(f'DRAM block {a["name"]} ({a["owner"]}) overlaps {b["name"]} ({b["owner"]}) at {blo:#x}')
    return problems


def audit_flags(resources: dict) -> list[str]:
    problems = []
    for word, spec in resources['flags'].items():
        used: dict[int, str] = {}
        for b in spec['bits']:
            if not 0 <= b['bit'] < 32:
                problems.append(f'{word}: {b["name"]} uses invalid bit {b["bit"]}')
            if b['bit'] in used:
                problems.append(f'{word}: bit {b["bit"]} is used by {used[b["bit"]]} and {b["name"]}')
            used[b['bit']] = b['name']
    return problems


# ── Sources against the registry ──

COMMENT_RE = re.compile(r'/\*.*?\*/|//[^\n]*', re.S)
DEFINE_RE = re.compile(r'^[ \t]*#[ \t]*define[ \t]+(\w+)[ \t]+(.+)$', re.M)
STATIC_ASSERT_RE = re.compile(r'\b_Static_assert\s*\(.*?\)\s*;', re.S)
LIMIT_SUFFIXES = ('_END', '_END_VA', '_LIMIT')
LITERAL_RE = re.compile(r'\b0[xX]0*([aA][0-9a-fA-F]{8})(?![0-9a-fA-F])')
OPS = {ast.Add: operator.add, ast.Sub: operator.sub, ast.Mult: operator.mul, ast.BitOr: operator.or_,
       ast.BitAnd: operator.and_, ast.LShift: operator.lshift, ast.RShift: operator.rshift}


class Macros:
    """Object-like C macros that are plain integer expressions."""

    def __init__(self) -> None:
        self.defs: dict[str, list[tuple[str, str]]] = {}

    def add(self, rel: str, text: str) -> None:
        for name, body in DEFINE_RE.findall(text.replace('\\\n', ' ')):
            self.defs.setdefault(name, []).append((rel, body.strip()))

    def values(self) -> Iterator[tuple[str, str, int]]:
        for name, bodies in self.defs.items():
            for rel, body in bodies:
                value = self._eval(body, 0)
                if value is not None:
                    yield rel, name, value

    def _eval(self, body: str, depth: int) -> int | None:
        if depth > 8 or len(body) > 400:
            return None
        body = re.sub(r'\bU?INT(?:32|64|PTR)_C\s*\(([^()]*)\)', r'(\1)', body)
        body = re.sub(r'\(\s*(?:const\s+|volatile\s+)*(?:u?int(?:8|16|32|64|ptr)_t|size_t|unsigned(?:\s+\w+)?)\s*\)', '', body)
        body = re.sub(r'\b(0[xX][0-9a-fA-F]+|\d+)[uUlL]+\b', r'\1', body)
        try:
            return self._node(ast.parse(body.strip(), mode='eval').body, depth)
        except (SyntaxError, ValueError, OverflowError):
            return None

    def _node(self, node: ast.expr, depth: int) -> int | None:
        if isinstance(node, ast.Constant) and type(node.value) is int:
            return node.value
        if isinstance(node, ast.BinOp) and type(node.op) in OPS:
            a, b = self._node(node.left, depth), self._node(node.right, depth)
            if a is None or b is None or isinstance(node.op, (ast.LShift, ast.RShift)) and not 0 <= b < 64:
                return None
            return OPS[type(node.op)](a, b)
        if isinstance(node, ast.Name):
            for _, body in self.defs.get(node.id, ()):
                value = self._eval(body, depth + 1)
                if value is not None:
                    return value
        return None


def source_texts(root: Path) -> Iterator[tuple[str, str]]:
    """Yield firmware sources without comments. Host tools and tests are not part of the image."""
    for top in SOURCE_DIRS:
        for path in sorted((root / top).rglob('*')):
            rel = path.relative_to(root)
            if {'tests', 'test', 'host', '__pycache__'} & set(rel.parts) or path.name.startswith('test_'):
                continue
            if path.suffix in C_SUFFIXES:
                text = path.read_text(encoding='utf-8', errors='replace')
                yield rel.as_posix(), COMMENT_RE.sub(lambda m: ' ' + '\n' * m[0].count('\n'), text)
            elif path.suffix == '.py':
                tokens = tokenize.generate_tokens(io.StringIO(path.read_text(encoding='utf-8')).readline)
                yield rel.as_posix(), ' '.join(t.string for t in tokens if t.type == tokenize.NUMBER)


def audit_sources(resources: dict, root: Path = REPO_ROOT) -> list[str]:
    """Every fixed address and request bit in the sources must be registered."""
    known, ends = {RESERVED_DRAM[0]}, {RESERVED_DRAM[1]}
    for lo, hi, d in dram_spans(resources):
        known |= {lo, *(int(f, 16) for f in d.get('fields', ()))}
        ends.add(hi)
    unused = {(u['source'], int(u['address'], 16)) for u in resources.get('unused_addresses', ())}
    flags = {b['name']: b['bit'] for spec in resources['flags'].values() for b in spec['bits']}
    prefixes = tuple(p for spec in resources['flags'].values() for p in spec['prefixes'])

    found: dict[tuple[str, int], str] = {}
    macros = Macros()
    for rel, text in source_texts(root):
        # Adapters name upstream addresses that they relocate, so only our own block counts there.
        windows = (RESERVED_DRAM,) if rel.startswith('compat/') else (RESERVED_DRAM, RW_ALIAS)
        plain = DEFINE_RE.sub(lambda m: '' if m[1].endswith(LIMIT_SUFFIXES) else m[0], STATIC_ASSERT_RE.sub('', text))
        for m in LITERAL_RE.finditer(plain):
            va = int(m[1], 16)
            if any(lo <= va < hi for lo, hi in windows):
                found.setdefault((rel, va), 'literal')
        if not rel.endswith('.py'):
            macros.add(rel, text)
    problems, defined = [], set()
    for rel, name, value in macros.values():
        if any(lo <= value < hi for lo, hi in (RESERVED_DRAM, RW_ALIAS)):
            # The end of a block is free memory for the next one, so only a limit may name it.
            if value not in ends or not name.endswith(LIMIT_SUFFIXES):
                found[rel, value] = name
        if name.startswith(prefixes) and value and value & (value - 1) == 0:
            defined.add(name)
            bit = value.bit_length() - 1
            if flags.get(name) != bit:
                problems.append(f'{rel}: {name} uses bit {bit}, registered: {flags.get(name, "none")}')
    problems += [f'{rel}: fixed address {va:#x} ({name}) is not registered in modules/resources.json'
                 for (rel, va), name in sorted(found.items()) if va not in known and (rel, va) not in unused]
    problems += [f'{name} is registered but no source defines it' for name in sorted(set(flags) - defined)]
    return problems


def audit_resources(root: Path = REPO_ROOT) -> list[str]:
    """All checks that need no stock firmware."""
    registry = load_registry(root / 'modules/registry.json')
    resources = load_resources(root / 'modules/resources.json')
    areas = all_areas(registry, resources, load_patch_sites(root / 'modules/patch_sites.json'))
    owners = {'core', 'compat:nfp', 'compat:spaf', *(f'module:{m}' for m in registry['modules'])}
    named = {a.owner for a in areas} | {o for a in areas for o in a.shared} | {d['owner'] for d in resources['dram']}
    named |= {b['owner'] for spec in resources['flags'].values() for b in spec['bits']}
    problems = [f'Unknown owner {o}' for o in sorted(named - owners)]
    problems += [f'Shared site {h["va"]} needs a reason' for kind in ('hooks', 'patches') for h in resources[kind]
                 if h.get('shared_with') and not h.get('why')]
    return problems + audit_areas(areas) + audit_dram(resources, areas) + audit_flags(resources) \
        + audit_sources(resources, root)


# ── Adding sites ──

def merge_sites(sites: dict[str, list[tuple[int, int]]], new: Iterable[tuple[str, int, int]],
                fixed: Iterable[Area]) -> dict[str, list[tuple[int, int]]]:
    """Add new spans. Join close ones of the same owner unless another owner sits between them."""
    taken = SpanMap()
    for a in fixed:
        taken.put(a.lo, a.hi, a.owner)
    todo = sorted({(lo, hi, owner) for owner, spans in sites.items() for lo, hi in spans}
                  | {(lo, hi, owner) for owner, lo, hi in new})
    for lo, hi, owner in todo:
        taken.put(lo, hi, owner)
    out: dict[str, list[tuple[int, int]]] = {}
    for lo, hi, owner in todo:
        spans = out.setdefault(owner, [])
        gap = 0x200 if lo >= STOCK_DATA_LO or CUSTOM_ROM[0] <= lo < CUSTOM_ROM[1] else 0x10
        if spans and lo - spans[-1][1] <= gap and not any(
                other != owner for _, _, other in taken.overlapping(spans[-1][1], lo)):
            spans[-1] = (spans[-1][0], max(hi, spans[-1][1]))
        else:
            spans.append((lo, hi))
    return dict(sorted(out.items()))


def write_patch_sites(sites: dict[str, list[tuple[int, int]]], path: Path = PATCH_SITES_PATH) -> None:
    owners = []
    for owner, spans in sites.items():
        cells = [f'"0x{lo:08X}-0x{hi:08X}"' for lo, hi in spans]
        rows = [', '.join(cells[i:i + 5]) for i in range(0, len(cells), 5)]
        owners.append(f'    {json.dumps(owner)}: [\n      ' + ',\n      '.join(rows) + '\n    ]')
    path.write_text('{\n  "schema": "z8-extended.patch-sites/v1",\n  "sites": {\n' + ',\n'.join(owners)
                    + '\n  }\n}\n', encoding='utf-8')


def main(argv: list[str]) -> int:
    new, hooks = [], {}
    for name in argv:
        for u in json.loads(Path(name).read_text(encoding='utf-8'))['unregistered']:
            if 'handler' in u:
                hooks[u['lo']] = {'va': u['lo'], 'owner': u['owner'], 'handler': u['handler']}
            else:
                new.append((u['owner'], int(u['lo'], 16), int(u['hi'], 16)))
    sites = load_patch_sites()
    fixed = all_areas(load_registry(), load_resources(), {})
    sites = merge_sites(sites, new, fixed)
    problems = audit_areas([*fixed, *(Area(lo, hi, owner) for owner, spans in sites.items() for lo, hi in spans)])
    if problems:
        print('\n'.join(problems))
        return 1
    write_patch_sites(sites)
    print(f'{len(new)} changes covered by {sum(map(len, sites.values()))} sites')
    if hooks:
        print('Hooks for modules/resources.json:')
        print(',\n'.join('    ' + json.dumps(hooks[va]) for va in sorted(hooks)))
    return 0


if __name__ == '__main__':
    raise SystemExit(main(sys.argv[1:]))
