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
from dataclasses import replace
from pathlib import Path

from core.pipeline.ownership import Area, SpanMap, source_owner
from core.pipeline.registry import NFP_V052_UNRELOCATED_BANKS, REPO_ROOT, collect_banks, load_registry
from core.pipeline.zone import load_manifests, manifest_hooks, shared_hooks

RESOURCES_PATH = REPO_ROOT / 'modules/resources.json'
PATCH_SITES_PATH = REPO_ROOT / 'modules/patch_sites.json'

# Boot-cleared DRAM taken from the General heap. Everything in it is ours.
RESERVED_DRAM = (0xA1162B000, 0xA1172B000)
# Writable view of the code area. State there also occupies the ROM bytes behind it.
RW_ALIAS_DELTA = 0x9CF600000
RW_ALIAS = (0x40168000 + RW_ALIAS_DELTA, 0x41600000 + RW_ALIAS_DELTA)
STOCK_DATA_LO = 0x41647000
FREE_ROM = (0x408C0000, 0x40C00000)
# Cached view of DRAM.
CACHED_DELTA = 0x400000000

SOURCE_DIRS = ('core', 'modules', 'compat')
C_SUFFIXES = {'.c', '.h', '.S', '.inc'}


def load_resources(path: Path = RESOURCES_PATH) -> dict:
    """The registry plus the hooks that each module.json next to it declares."""
    data = json.loads(path.read_text(encoding='utf-8'))
    if data.get('schema') != 'z8-extended.resources/v1':
        raise ValueError(f'Unsupported resource schema: {data.get("schema")}')
    data['hooks'] += manifest_hooks(load_manifests(path.parents[1]))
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
                            symbol=h.get('handler', ''), requires_module=h.get('requires_module')))
    return out


def all_areas(registry: dict, resources: dict, sites: dict[str, list[tuple[int, int]]]) -> list[Area]:
    """Everything any owner may change, for all modules and adapters together."""
    areas = [Area(b.lo, b.hi, b.owner, bank=True)
             for b in collect_banks(registry, list(registry['modules']), include_nfp=True, include_wav=True)]
    areas += [Area(lo, hi, 'compat:nfp', bank=True) for _, lo, hi in NFP_V052_UNRELOCATED_BANKS]
    areas += named_sites(resources)
    areas += [Area(lo, hi, owner) for owner, spans in sites.items() for lo, hi in spans]
    return areas


def owners_for_plan(plan: dict) -> set[str]:
    owners = {'core', *(f'module:{m}' for m in plan['enabled_modules'])}
    if plan['compat_nfp_enabled']:
        owners.add('compat:nfp')
    if plan.get('compat_wav_enabled'):
        owners.add('compat:wav')
    return owners


def areas_for_plan(plan: dict) -> list[Area]:
    """Areas of the owners that take part in this build. A shared site belongs to the first handler."""
    owners = owners_for_plan(plan)
    shared = shared_hooks(plan['zone_modules'], load_manifests(REPO_ROOT))
    areas = []
    for a in all_areas(load_registry(), load_resources(), load_patch_sites()):
        if a.requires_module is not None and a.requires_module not in plan['enabled_modules']:
            continue
        chain = shared.get(a.lo) if a.symbol else None
        if chain or owners & {a.owner, *a.shared}:
            areas.append(replace(a, owner=f'module:{chain[0][0]}', symbol=chain[0][1]['handler'],
                                 shared=(a.owner, *a.shared)) if chain else a)
    return areas


def audit_shared_hooks(manifests: dict[str, dict], areas: Iterable[Area]) -> list[str]:
    """`before` must name the handler that is registered for the site."""
    sites = {a.lo: a for a in areas if a.symbol}
    problems = []
    for va, chain in shared_hooks(list(manifests), manifests).items():
        for mid, h in chain:
            a = sites.get(va)
            if a is None or a.symbol != h['before'] or a.hi - a.lo != len(h['stock']) // 2:
                problems.append(f'module:{mid}: {h["before"]} is not the handler of all {len(h["stock"]) // 2} bytes at {va:#x}')
    return problems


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


def dram_regions(resources: dict) -> list[tuple[int, int]]:
    """Memory that blocks may use. Everything else belongs to the stock firmware."""
    return [RESERVED_DRAM, *((int(r['lo'], 16), int(r['hi'], 16)) for r in resources.get('dram_regions', ()))]


def audit_dram(resources: dict, areas: Iterable[Area]) -> list[str]:
    problems = []
    spans, regions = dram_spans(resources), dram_regions(resources)
    for lo, hi, d in spans:
        if lo >= hi:
            problems.append(f'Invalid DRAM block {d["name"]}')
        if any(not lo < int(f, 16) < hi for f in d.get('fields', ())):
            problems.append(f'DRAM block {d["name"]} has a field outside its range')
        if not any(wlo <= lo and hi <= whi for wlo, whi in regions):
            problems.append(f'DRAM block {d["name"]} is outside the memory reserved for blocks')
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
            if not b['name'].startswith(tuple(spec['prefixes'])):
                problems.append(f'{word}: {b["name"]} has the prefix of another mask')
    return problems


# ── Sources against the registry ──

COMMENT_RE = re.compile(r'/\*.*?\*/|//[^\n]*', re.S)
ANY_DEFINE_RE = re.compile(r'^[ \t]*#[ \t]*define[ \t]+(\w+)(?:\([^)\n]*\))?[ \t]+(.+)$', re.M)
WORD_RE = re.compile(r'\b[A-Za-z_]\w*')
DEFINE_RE = re.compile(r'^[ \t]*#[ \t]*define[ \t]+(\w+)[ \t]+(.+)$', re.M)
STATIC_ASSERT_RE = re.compile(r'\b_Static_assert\s*\(.*?\)\s*;', re.S)
LIMIT_SUFFIXES = ('_END', '_END_VA', '_LIMIT')
LITERAL_RE = re.compile(r'\b(0[xX][0-9a-fA-F]{8,}|[1-9][0-9]{9,11})(?![0-9a-fA-F])')
OPS = {ast.Add: operator.add, ast.Sub: operator.sub, ast.Mult: operator.mul, ast.BitOr: operator.or_,
       ast.BitAnd: operator.and_, ast.LShift: operator.lshift, ast.RShift: operator.rshift}


class Macros:
    """Object-like C macros that are plain integer expressions.

    A macro may have several definitions, so an expression has a set of possible values. A name
    means the definition in the same file if there is one.
    """

    def __init__(self) -> None:
        self.defs: dict[str, dict[str, list[str]]] = {}

    def add(self, rel: str, text: str) -> None:
        for name, body in DEFINE_RE.findall(text.replace('\\\n', ' ')):
            self.defs.setdefault(name, {}).setdefault(rel, []).append(body.strip())

    def values(self) -> Iterator[tuple[str, str, int]]:
        for name, files in self.defs.items():
            for rel, bodies in files.items():
                for value in sorted({v for body in bodies for v in self._eval(body, rel, 0)}):
                    yield rel, name, value

    def _eval(self, body: str, rel: str, depth: int) -> set[int]:
        if depth > 8 or len(body) > 400:
            return set()
        body = re.sub(r'\bU?INT(?:32|64|PTR)_C\s*\(([^()]*)\)', r'(\1)', body)
        body = re.sub(r'\(\s*(?:const\s+|volatile\s+)*(?:u?int(?:8|16|32|64|ptr)_t|size_t|unsigned(?:\s+\w+)?)\s*\)', '', body)
        body = re.sub(r'\b(0[xX][0-9a-fA-F]+|\d+)[uUlL]+\b', r'\1', body)
        try:
            return self._node(ast.parse(body.strip(), mode='eval').body, rel, depth)
        except (SyntaxError, ValueError, OverflowError):
            return set()

    def _node(self, node: ast.expr, rel: str, depth: int) -> set[int]:
        if isinstance(node, ast.Constant) and type(node.value) is int:
            return {node.value}
        if isinstance(node, ast.BinOp) and type(node.op) in OPS:
            shift = isinstance(node.op, (ast.LShift, ast.RShift))
            left, right = self._node(node.left, rel, depth), self._node(node.right, rel, depth)
            return {OPS[type(node.op)](a, b) for a in left for b in right if not shift or 0 <= b < 64}
        if isinstance(node, ast.Name):
            files = self.defs.get(node.id, {})
            found = {rel: files[rel]} if rel in files else files
            return {v for at, bodies in found.items() for body in bodies for v in self._eval(body, at, depth + 1)}
        return set()


def source_texts(root: Path) -> Iterator[tuple[str, str]]:
    """Yield firmware sources without comments. Host tools and tests are not part of the image."""
    for top in SOURCE_DIRS:
        for path in sorted((root / top).rglob('*')):
            rel = path.relative_to(root)
            if {'tests', 'test', 'host', '__pycache__'} & set(rel.parts) or path.name.startswith('test_') \
                    or path.name.endswith('_test.py') or path == root / 'core/pipeline/resources.py':
                continue
            if path.suffix in C_SUFFIXES:
                text = path.read_text(encoding='utf-8', errors='replace')
                yield rel.as_posix(), COMMENT_RE.sub(lambda m: ' ' + '\n' * m[0].count('\n'), text)
            elif path.suffix == '.py':
                tokens = tokenize.generate_tokens(io.StringIO(path.read_text(encoding='utf-8')).readline)
                yield rel.as_posix(), ' '.join(t.string for t in tokens if t.type == tokenize.NUMBER)


def address_uses(code: dict[str, str], named: dict[str, dict[str, set[str]]]) -> dict[tuple[str, str], set[str]]:
    """Which file uses which block through a macro: {(file, block): macro names}.

    `named` maps macro -> defining file -> blocks. Macros built on such a macro are followed, for
    example pointer casts. A name means the closest definition: same file, same owner, core/include.
    """
    defines = [(rel, m[1], set(WORD_RE.findall(m[2]))) for rel, text in code.items() for m in ANY_DEFINE_RE.finditer(text)]
    definers: dict[str, set[str]] = {}
    for rel, name, _ in defines:
        definers.setdefault(name, set()).add(rel)

    def meaning(name: str, rel: str) -> set[str]:
        files = definers[name]
        near = [at for at in files if at == rel] or [at for at in files if at.split('/')[:2] == rel.split('/')[:2]] \
            or [at for at in files if at.startswith('core/include/')] or list(files)
        return set().union(*(named[name].get(at, ()) for at in near))

    changed = True
    while changed:
        changed = False
        for rel, name, words in defines:
            blocks = {b for w in words & named.keys() if w != name for b in meaning(w, rel)}
            if blocks - named.get(name, {}).get(rel, set()):
                named.setdefault(name, {}).setdefault(rel, set()).update(blocks)
                changed = True
    uses: dict[tuple[str, str], set[str]] = {}
    for rel, text in code.items():
        for name in set(WORD_RE.findall(text)) & named.keys():
            for block in meaning(name, rel):
                uses.setdefault((rel, block), set()).add(name)
    return uses


def audit_sources(resources: dict, root: Path = REPO_ROOT) -> list[str]:
    """Every fixed address and request bit in the sources must be registered.

    A module may use only the addresses of its own blocks and of those that list it in `used_by`,
    whether as a number or through a macro from any header. The shared headers in core/include
    may define addresses of every block. Accessor functions are not followed.
    """
    known: dict[int, dict | None] = {lo: None for lo, _ in dram_regions(resources)}
    ends = {hi for _, hi in dram_regions(resources)}
    for lo, hi, d in dram_spans(resources):
        known |= {va: d for va in (lo, *(int(f, 16) for f in d.get('fields', ())))}
        ends.add(hi)
    unused = {(u['source'], int(u['address'], 16)) for u in resources.get('unused_addresses', ())}
    flags = {b['name']: b['bit'] for spec in resources['flags'].values() for b in spec['bits']}
    groups = {name for spec in resources['flags'].values() for name in spec.get('groups', ())}
    prefixes = tuple(p for spec in resources['flags'].values() for p in spec['prefixes'])
    flag_re = re.compile(r'\b(?:' + '|'.join(map(re.escape, prefixes)) + r')\w+')
    ours = [*dram_regions(resources), RW_ALIAS]

    found: dict[tuple[str, int], str] = {}
    problems: list[str] = []
    macros = Macros()
    code: dict[str, str] = {}
    for rel, text in source_texts(root):
        # Adapters name upstream addresses that they relocate, so only our own block counts there.
        windows = [RESERVED_DRAM] if rel.startswith('compat/') else ours
        plain = DEFINE_RE.sub(lambda m: '' if m[1].endswith(LIMIT_SUFFIXES) else m[0], STATIC_ASSERT_RE.sub('', text))
        for m in LITERAL_RE.finditer(plain):
            va = int(m[1], 0)
            va -= CACHED_DELTA if va >= 0xE00000000 else 0
            if any(lo <= va < hi for lo, hi in windows):
                found.setdefault((rel, va), 'literal')
        # This also finds bits that are not object-like macros, such as enum constants.
        problems += [f'{rel}: {name} is not registered in modules/resources.json'
                     for name in sorted(set(flag_re.findall(text)) - set(flags) - groups)]
        if not rel.endswith('.py'):
            macros.add(rel, text)
            code[rel] = plain.replace('\\\n', ' ')
    values: dict[tuple[str, str], set[int]] = {}
    for rel, name, value in macros.values():
        va = value - CACHED_DELTA if value >= 0xE00000000 else value
        if any(lo <= va < hi for lo, hi in ours):
            # The end of a block is free memory for the next one, so only a limit may name it.
            if va not in ends or not name.endswith(LIMIT_SUFFIXES):
                found[rel, va] = name
        if name in flags:
            values.setdefault((name, rel), set()).add(value)
    named: dict[str, dict[str, set[str]]] = {}
    uses: dict[tuple[str, str], set[str]] = {}
    for (rel, va), name in sorted(found.items()):
        if (rel, va) in unused:
            continue
        if va not in known:
            problems.append(f'{rel}: fixed address {va:#x} ({name}) is not registered in modules/resources.json')
        elif block := known[va]:
            uses.setdefault((rel, block['name']), set()).add(f'{va:#x}')
    for rel, name, value in macros.values():
        block = known.get(value - CACHED_DELTA if value >= 0xE00000000 else value)
        if block and not name.endswith(LIMIT_SUFFIXES):
            named.setdefault(name, {}).setdefault(rel, set()).add(block['name'])
    for (rel, block), names in address_uses(code, named).items():
        uses.setdefault((rel, block), set()).update(names)
    blocks = {d['name']: d for d in resources['dram']}
    for (rel, name), what in sorted(uses.items()):
        d, owner = blocks[name], source_owner(root / rel, root)
        if not rel.startswith(('core/include/', 'compat/')) and owner not in (d['owner'], *d.get('used_by', ())):
            problems.append(f'{rel}: {", ".join(sorted(what))} is in {name} of {d["owner"]}, which does not list {owner} in used_by')
    for name, bit in flags.items():
        for rel in macros.defs.get(name, {}):
            if (got := values.get((name, rel), set())) != {1 << bit}:
                problems.append(f'{rel}: {name} is {", ".join(map(hex, sorted(got))) or "not a plain expression"}, '
                                f'registered: bit {bit}')
    problems += [f'{name} is registered but no source defines it' for name in sorted(set(flags) - set(macros.defs))]
    return problems


def protected_addresses(values: Iterable[int], root: Path = REPO_ROOT) -> list[int]:
    """Which of these numbers are addresses of our ROM banks, of their writable view or of our DRAM?"""
    resources = load_resources(root / 'modules/resources.json')
    areas = all_areas(load_registry(root / 'modules/registry.json'), resources, load_patch_sites(root / 'modules/patch_sites.json'))
    spans = [*((a.lo, a.hi) for a in areas if a.bank), *dram_regions(resources), RW_ALIAS]
    return sorted(v for v in set(values) if any(lo <= (v - CACHED_DELTA if v >= 0xE00000000 else v) < hi for lo, hi in spans))


def audit_placed_sources(root: Path, automatic: Iterable[str], banks: Iterable[tuple[int, int]]) -> list[str]:
    """Modules with a module.json must not name an address inside our own code or memory.

    Stock addresses are fine. The build repeats this on the compiled code, see check_constants in zone.py.
    """
    prefixes = tuple(f'modules/{mid}/' for mid in automatic)
    spans = list(banks)
    macros = Macros()
    found: dict[tuple[str, int], str] = {}
    for rel, text in source_texts(root):
        if not rel.endswith('.py'):
            macros.add(rel, text)
            if rel.startswith(prefixes):
                for m in LITERAL_RE.finditer(text):
                    found.setdefault((rel, int(m[1], 0)), 'literal')
    found |= {(rel, value): name for rel, name, value in macros.values() if rel.startswith(prefixes)}
    problems = []
    for (rel, value), name in sorted(found.items()):
        va = value - CACHED_DELTA if value >= 0xE00000000 else value
        if any(lo <= va < hi or lo <= va - RW_ALIAS_DELTA < hi for lo, hi in spans):
            problems.append(f'{rel}: {value:#x} ({name}) is an address of the extension. Use a symbol or a static variable')
    return problems


def audit_resources(root: Path = REPO_ROOT) -> list[str]:
    """All checks that need no stock firmware."""
    registry = load_registry(root / 'modules/registry.json')
    resources = load_resources(root / 'modules/resources.json')
    areas = all_areas(registry, resources, load_patch_sites(root / 'modules/patch_sites.json'))
    owners = {'core', *(f'compat:{a}' for a in registry['compat_adapters']), *(f'module:{m}' for m in registry['modules'])}
    named = {a.owner for a in areas} | {o for a in areas for o in a.shared} | {o for d in resources['dram'] for o in (d['owner'], *d.get('used_by', ()))}
    named |= {f'module:{a.requires_module}' for a in areas if a.requires_module is not None}
    named |= {b['owner'] for spec in resources['flags'].values() for b in spec['bits']}
    automatic = load_manifests(root)
    problems = audit_shared_hooks(automatic, areas)
    problems += [f'Unknown owner {o}' for o in sorted(named - owners)]
    problems += [f'module:{m} has a module.json, so it must not have {what}' for m in automatic for what, used in (
        ('banks', registry['modules'].get(m, {}).get('banks')),
        ('fixed DRAM blocks', any(f'module:{m}' in (d['owner'], *d.get('used_by', ())) for d in resources['dram']))) if used]
    problems += [f'Shared site {h["va"]} needs a reason' for kind in ('hooks', 'patches') for h in resources[kind]
                 if h.get('shared_with') and not h.get('why')]
    # Both WAV implementations own the same shutter sites. build_plan rejects
    # selecting both. Check each alternative against every other owner.
    area_problems: list[str] = []
    for excl_wav in ('module:card-wav', 'compat:wav'):
        area_problems += audit_areas(a for a in areas if a.owner != excl_wav)
    problems += list(dict.fromkeys(area_problems))
    return problems + audit_dram(resources, areas) + audit_flags(resources) \
        + audit_sources(resources, root) + audit_placed_sources(root, automatic, [(a.lo, a.hi) for a in areas if a.bank])


# ── Adding sites ──

def merge_sites(sites: dict[str, list[tuple[int, int]]], new: Iterable[tuple[str, int, int]],
                fixed: Iterable[Area]) -> dict[str, list[tuple[int, int]]]:
    """Add new spans.

    Stock code is listed word by word, so an unchanged instruction never counts as registered.
    In stock tables and in free ROM an owner claims the small gaps between its words too,
    unless they belong to someone else.
    """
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
        gap = 0x200 if lo >= STOCK_DATA_LO or FREE_ROM[0] <= lo < FREE_ROM[1] else 0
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
                size = int(u['hi'], 16) - int(u['lo'], 16)
                hooks[u['lo']] = {'va': u['lo'], 'owner': u['owner'], 'handler': u['handler'],
                                  **({'bytes': size} if size != 4 else {})}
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
