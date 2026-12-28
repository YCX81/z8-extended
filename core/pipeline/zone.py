# SPDX-License-Identifier: GPL-3.0-only
"""Modules with automatic placement.

modules/<id>/module.json lists the sources, exported functions and stock hooks of a module. The
linker places its code and its `static` variables in the feature zone, so a module names no address
of its own. The checks here keep it that way.
"""
from __future__ import annotations

import json
import re
import struct
import subprocess
from pathlib import Path
from typing import NamedTuple

from core.pipeline.ownership import SpanMap

# Flash that the start-up code copies to DRAM and maps as code. The builder uses the first span.
# Tests link into the second one to get a build with other addresses.
ZONE = (0x41360000, 0x41600000)
TRIAL_ZONE = (0x412C2000, 0x412D0000)
# Writable view of the DRAM behind the code addresses.
RW_VIEW = 0x9CF600000
PAGE = 0x1000

SCHEMA = 'z8-extended.module/v1'
KEYS = {'schema': str, 'id': str, 'units': list, 'include': list, 'exports': list, 'hooks': list}
HOOK_KEYS = {'va', 'stock', 'kind', 'handler', 'why'}
ID_RE = re.compile(r'[a-z0-9]+(-[a-z0-9]+)*')
C_NAME_RE = re.compile(r'[A-Za-z_]\w*')

CFLAGS = [
    '--target=aarch64-none-elf', '-mcpu=cortex-a53', '-Oz', '-std=c11', '-ffreestanding', '-fno-builtin',
    # State and code are more than 4 GiB apart.
    '-mcmodel=large', '-fno-pic', '-fno-common',
    '-fno-stack-protector', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables',
    '-ffunction-sections', '-fdata-sections', '-mgeneral-regs-only', '-mstrict-align',
    '-moutline', '-mno-outline-atomics', '-Wall', '-Wextra', '-Werror',
]


# ── Manifests ──

def check_manifest(data: dict, directory: Path) -> list[str]:
    where = f'{directory.name}/module.json'
    if data.get('schema') != SCHEMA:
        return [f'{where}: unsupported schema {data.get("schema")}']
    problems = [f'{where}: unknown entry {k}' for k in sorted(set(data) - set(KEYS))]
    problems += [f'{where}: {k} is missing or has the wrong type' for k, t in KEYS.items() if not isinstance(data.get(k), t)]
    if problems:
        return problems
    if data['id'] != directory.name or not ID_RE.fullmatch(data['id']):
        problems.append(f'{where}: id must be the directory name')
    for rel in (*data['units'], *data['include']):
        if not (directory / rel).resolve().is_relative_to(directory.resolve()) or not (directory / rel).exists():
            problems.append(f'{where}: {rel} is not in the module')
    if not data['units'] or any(Path(u).suffix not in ('.c', '.S') for u in data['units']):
        problems.append(f'{where}: units must be .c or .S files')
    names = [unit_object('x', u) for u in data['units']]
    if len(set(names)) != len(names):
        problems.append(f'{where}: two units have the same name')
    if any(not C_NAME_RE.fullmatch(str(n)) for n in data['exports']):
        problems.append(f'{where}: invalid export')
    for h in data['hooks']:
        if not isinstance(h, dict) or not {'va', 'stock', 'kind', 'handler'} <= set(h) <= HOOK_KEYS \
                or not all(isinstance(v, str) for v in h.values()):
            problems.append(f'{where}: a hook needs va, stock, kind and handler, all as text')
        elif not re.fullmatch(r'0x[0-9A-F]{8}', h['va']) or int(h['va'], 16) % 4 or h['kind'] not in ('B', 'BL') \
                or not re.fullmatch(r'([0-9a-f]{8})+', h['stock']) or not C_NAME_RE.fullmatch(h['handler']):
            problems.append(f'{where}: invalid hook {h["va"]}')
    return problems


def load_manifests(root: Path) -> dict[str, dict]:
    """Every module with automatic placement, sorted by ID."""
    out, problems = {}, []
    for path in sorted((root / 'modules').glob('*/module.json')):
        data = json.loads(path.read_text(encoding='utf-8'))
        problems += check_manifest(data, path.parent)
        out[path.parent.name] = data
    if problems:
        raise ValueError('; '.join(problems))
    return out


def manifest_hooks(manifests: dict[str, dict]) -> list[dict]:
    """The hooks as entries of modules/resources.json. A hook owns every instruction it displaces."""
    return [{'va': h['va'], 'owner': f'module:{mid}', 'handler': h['handler'], 'bytes': len(h['stock']) // 2}
            for mid, m in manifests.items() for h in m['hooks']]


def unit_object(mid: str, unit: str) -> str:
    return f'zone_{mid}_{unit.replace("/", "_")}.o'


def feature_define(mid: str) -> str:
    """The macro that shared sources test for a module, such as Z8_HS_RATE."""
    return 'Z8_' + mid.upper().replace('-', '_')


def compile_command(clang: str, directory: Path, manifest: dict, unit: str, core_include: Path, out: Path) -> list[str]:
    flags = CFLAGS if unit.endswith('.c') else ['--target=aarch64-none-elf', '-mcpu=cortex-a53']
    return [clang, *flags, '-I', str(core_include), *(a for i in manifest['include'] for a in ('-I', str(directory / i))),
            '-c', str(directory / unit), '-o', str(out)]


# ── Objects ──

class Section(NamedTuple):
    name: str
    type: int
    flags: int
    size: int


def object_sections(data: bytes) -> list[Section]:
    shoff, = struct.unpack_from('<Q', data, 40)
    _, count, names = struct.unpack_from('<HHH', data, 58)
    rows = [struct.unpack_from('<IIQQQQ', data, shoff + i * 64) for i in range(count)]
    at = rows[names][4]
    return [Section(data[at + r[0]:data.index(b'\0', at + r[0])].decode(), r[1], r[2], r[5]) for r in rows]


def check_sections(name: str, sections: list[Section]) -> list[str]:
    """The linker script places .text, .rodata and .bss. Anything else would be lost or misplaced."""
    problems = []
    for s in sections:
        if not s.flags & 2 or not s.size:
            continue
        kind = s.name.split('.')[1] if s.name.startswith('.') and len(s.name) > 1 else ''
        if s.flags & 1 and s.type != 8:
            problems.append(f'{name}: {s.name} is a writable variable with an initial value. Set it at run time')
        elif kind != ('bss' if s.flags & 1 else 'text' if s.flags & 4 else 'rodata'):
            problems.append(f'{name}: section {s.name} has a custom name')
    return problems


def object_functions(data: bytes) -> set[str]:
    """Global functions of an object: typed as such, with at least one instruction in an executable section."""
    sections = object_sections(data)
    shoff, = struct.unpack_from('<Q', data, 40)
    out = set()
    for i, s in enumerate(sections):
        if s.type != 2:
            continue
        _, _, _, _, at, size, link = struct.unpack_from('<IIQQQQI', data, shoff + i * 64)
        names, = struct.unpack_from('<Q', data, shoff + link * 64 + 24)
        for pos in range(at, at + size, 24):
            name, info, _, index, value, length = struct.unpack_from('<IBBHQQ', data, pos)
            if info == 0x12 and 0 < index < len(sections) and sections[index].flags & 6 == 6 and value % 4 == 0 \
                    and value + 4 <= sections[index].size and (length == 0 or length >= 4):
                out.add(data[names + name:data.index(b'\0', names + name)].decode())
    return out


def ir_command(command: list[str], out: Path) -> list[str]:
    """The compile command of a C unit, but for LLVM IR. The compiler has folded all constants there."""
    return [*command[:-2], '-S', '-emit-llvm', '-Wno-unused-command-line-argument', '-o', str(out)]


def ir_constants(text: str) -> set[int]:
    """The 64-bit integers in LLVM IR. Every fixed address is one of them, however the source spells it."""
    return {int(m[1]) % (1 << 64) for line in text.splitlines() if 'i64' in line and line[:1] not in '!;'
            for m in re.finditer(r'(?<![\w.%@#!"$-])(-?\d{9,20})(?![\w.])', line)}


def object_constants(data: bytes, assembly: bool) -> set[int]:
    """8-byte values and MOVZ/MOVK pairs of an object. Addresses of symbols are relocations and read as zero.

    32-bit registers only count in assembly, because in C code a float looks the same.
    """
    shoff, = struct.unpack_from('<Q', data, 40)
    found = set()
    for i, s in enumerate(object_sections(data)):
        if not s.flags & 2 or s.type == 8:
            continue
        at, = struct.unpack_from('<Q', data, shoff + i * 64 + 24)
        body = data[at:at + s.size]
        found.update(struct.unpack_from('<Q', body, p)[0] for p in range(0, len(body) - 7, 4))
        registers: dict[int, int] = {}
        for word, in struct.iter_unpack('<I', body[:len(body) & ~3] if s.flags & 4 else b''):
            wide, op, shift = word >> 31, word & 0x7F800000, (word >> 21 & 3) * 16
            if op not in (0x52800000, 0x72800000) or not (wide or assembly):
                continue
            part = (word >> 5 & 0xFFFF) << shift
            registers[word & 31] = part if op == 0x52800000 else registers.get(word & 31, 0) & ~(0xFFFF << shift) | part
            found.add(registers[word & 31])
    return found


def unit_constants(o: Path) -> set[int]:
    """The numbers in a compiled unit that can be fixed addresses."""
    ir = o.with_suffix('.ll')
    return object_constants(o.read_bytes(), not ir.exists()) | (ir_constants(ir.read_text(encoding='utf-8')) if ir.exists() else set())


def check_references(owners: dict[Path, str], manifests: dict[str, dict], depends: dict[str, set[str]],
                     nm: str = 'llvm-nm') -> list[str]:
    """Modules with a manifest are used through their exports and use only what they depend on.

    A name that no object defines comes from the linker script, such as the borders of the state of all
    modules. Only the start-up code may use those.
    """
    by_path = {str(k): v for k, v in owners.items()}
    defined: dict[str, set[str]] = {}
    wanted: list[tuple[str, str]] = []
    for line in subprocess.check_output([nm, '-A', '-g', *by_path], text=True).splitlines():
        head, _, name = line.rpartition(' ')
        path, kind = head[:head.index('.o:') + 2], head[-1]
        if kind in 'Uwv':
            wanted.append((path, name))
        else:
            defined.setdefault(name, set()).add(by_path[path])
    problems = set()
    for path, name in wanted:
        user = by_path[path]
        if name not in defined and user.removeprefix('module:') in manifests:
            problems.add(f'{user} uses {name}, which no source file defines')
        for owner in defined.get(name, ()):
            if owner == user:
                continue
            target, source = owner.removeprefix('module:'), user.removeprefix('module:')
            if target in manifests and name not in manifests[target]['exports']:
                problems.add(f'{user} uses {name} of {owner}, which does not export it')
            if source in manifests and owner != 'core' and target not in depends.get(source, ()):
                problems.add(f'{user} uses {name} of {owner} but does not depend on it')
    for mid, m in manifests.items():
        here = f'module:{mid}'
        functions = set().union(*(object_functions(Path(p).read_bytes()) for p, owner in by_path.items() if owner == here))
        if here in by_path.values():
            problems |= {f'{here}: {n} is not a global function of this module only' for n in (*m['exports'], *(h['handler'] for h in m['hooks']))
                         if defined.get(n) != {here} or n not in functions}
    return sorted(problems)


# ── Linking ──

def zone_limits(start: int) -> tuple[int, int]:
    for lo, hi in (ZONE, TRIAL_ZONE):
        if lo <= start < hi and start % PAGE == 0:
            return start, hi
    raise ValueError(f'The feature zone cannot start at {start:#x}')


def linker_sections(modules: list[str], start: int) -> tuple[str, str]:
    """Output sections for the code and for the state of the selected modules, and their limits."""
    lo, hi = zone_limits(start)
    if not modules:
        return (f'\n  z8_zone_code_lo = {lo:#x};\n  z8_zone_code_hi = z8_zone_code_lo;\n',
                f'\n  z8_zone_state_lo = z8_zone_code_hi + {RW_VIEW:#x};\n  z8_zone_state_hi = z8_zone_state_lo;\n')
    code = ''.join(f'    . = ALIGN(16);\n    *zone_{m}_*.o(.text .text.*)\n    . = ALIGN(16);\n    *zone_{m}_*.o(.rodata .rodata.*)\n'
                   for m in modules)
    # The unused line behind each module keeps a pointer to the end of its state out of the next one.
    state = ''.join(f'    . = ALIGN(64);\n    *zone_{m}_*.o(.bss .bss.*)\n    . += 64;\n' for m in modules)
    return f"""
  .feature_zone {lo:#x} : {{
    z8_zone_code_lo = .;
{code}  }}
  z8_zone_code_hi = ALIGN(z8_zone_code_lo + SIZEOF(.feature_zone), {PAGE:#x});
  ASSERT(z8_zone_code_hi <= {hi:#x}, "feature zone is full")
""", f"""
  .feature_state z8_zone_code_hi + {RW_VIEW:#x} (NOLOAD) : {{
    z8_zone_state_lo = .;
{state}    . = ALIGN(64);
    z8_zone_state_hi = .;
  }}
  ASSERT(z8_zone_state_hi <= {hi + RW_VIEW:#x}, "feature zone is full")
"""


def module_sizes(objects: dict[str, list[Path]]) -> dict[str, tuple[int, int]]:
    """Code and state bytes per module before unused sections are dropped, to explain a full zone."""
    out = {}
    for mid, paths in objects.items():
        sections = [s for p in paths for s in object_sections(p.read_bytes()) if s.flags & 2]
        out[mid] = (sum(s.size for s in sections if s.type != 8), sum(s.size for s in sections if s.type == 8))
    return out


def drop_own_state_uses(audit: dict, placed: SpanMap, state: tuple[int, int], boot: tuple[int, int]) -> dict:
    """Remove the alias hits where a module uses its own state and where the start-up code uses the borders.

    What stays is a use of memory that belongs to another module or to nobody.
    """
    spans: dict[object, tuple[int, int]] = {}
    for lo, hi, owner in placed.overlapping(*state):
        a, b = spans.get(owner, (lo, hi))
        spans[owner] = min(a, lo), max(b, hi)

    def own(hit: dict) -> bool:
        at, to = int(hit.get('pc') or hit['src_va'], 16), int(hit['alias_va'], 16)
        if boot[0] <= at < boot[1]:
            return to in state
        return any(spans[owner][0] <= to <= spans[owner][1] for _, _, owner in placed.overlapping(at, at + 4) if owner in spans)

    kept = {k: [h for h in audit[k] if not own(h)] for k in ('literal_hits', 'movz_movk_hits')}
    return {**audit, **kept, 'total_hits': sum(map(len, kept.values()))}


def check_targets(symbols: dict[str, int], placed: SpanMap, manifests: dict[str, dict]) -> list[str]:
    """Every handler and export must be in the linked code of its module."""
    lo, hi = symbols['z8_zone_code_lo'], symbols['z8_zone_code_hi']
    return [f'module:{mid}: {n} is not in the feature zone' for mid, m in manifests.items()
            for n in sorted({*m['exports'], *(h['handler'] for h in m['hooks'])}) if n in symbols
            and not (lo <= symbols[n] < hi and symbols[n] % 4 == 0
                     and {o for _, _, o in placed.overlapping(symbols[n], symbols[n] + 4)} == {f'module:{mid}'})]


def zone_report(modules: list[str], symbols: dict[str, int], placed: SpanMap, manifests: dict[str, dict]) -> dict:
    """The address table of a build. It is an output, never an input."""
    span = {k: symbols[f'z8_zone_{k}'] for k in ('code_lo', 'code_hi', 'state_lo', 'state_hi')}

    def used(mid: str, lo: int, hi: int) -> list[str]:
        rows = [(a, b) for a, b, owner in placed.overlapping(lo, hi) if owner == f'module:{mid}']
        return [f'0x{min(a for a, _ in rows):X}', f'0x{max(b for _, b in rows):X}'] if rows else []

    return {
        'schema': 'z8-extended.zone/v1',
        **{k: f'0x{v:X}' for k, v in span.items()},
        'modules': {mid: {
            'code': used(mid, span['code_lo'], span['code_hi']), 'state': used(mid, span['state_lo'], span['state_hi']),
            'symbols': {n: f'0x{symbols[n]:X}' for n in sorted({*manifests[mid]['exports'], *(h['handler'] for h in manifests[mid]['hooks'])})
                        if n in symbols},
        } for mid in modules},
    }
