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

from core.pipeline import features
from core.pipeline.ownership import SpanMap, mov_pair

# Flash that the start-up code copies to DRAM and maps as code. The builder uses the first span.
# Tests link into the second one to get a build with other addresses.
ZONE = (0x41360000, 0x41600000)
TRIAL_ZONE = (0x412C2000, 0x412D0000)
# Writable view of the DRAM behind the code addresses.
RW_VIEW = 0x9CF600000
PAGE = 0x1000
# Flash image base and the RAM initialisation template copied at boot (Z_8_0311.bin).
FLASH_BASE = 0x40160000
RAM_INIT_FILE = 0x4B13000
RAM_INIT_LO = 0xA02808000
RAM_INIT_BYTES = 0x2AD000
RAM_INIT_HI = RAM_INIT_LO + RAM_INIT_BYTES
# Objects of core/runtime/features and the tables that features.py generates.
CORE_PREFIX = 'zonecore'

SCHEMA = 'z8-extended.module/v1'
KEYS = {'schema': str, 'id': str, 'units': list, 'include': list, 'exports': list, 'hooks': list}
# Settings, menu rows, events, texts, icons and pure-integer NEON kernel units are described in features.py/zone.py.
# `absent` lists what an export returns in a build without the module, so that its users need no #ifdef.
OPTIONAL_KEYS = {'config': dict, 'menu': dict, 'events': dict, 'texts': dict, 'icons': dict, 'absent': dict, 'neon': list}
HOOK_KEYS = {'va', 'stock', 'kind', 'handler', 'before', 'why'}
ID_RE = re.compile(r'[a-z0-9]+(-[a-z0-9]+)*')

CFLAGS = [
    '--target=aarch64-none-elf', '-mcpu=cortex-a53', '-Oz', '-std=c11', '-ffreestanding', '-fno-builtin',
    # State and code are more than 4 GiB apart.
    '-mcmodel=large', '-fno-pic', '-fno-common',
    '-fno-stack-protector', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables',
    '-ffunction-sections', '-fdata-sections', '-mgeneral-regs-only', '-mstrict-align',
    # The alias check reads the instructions in order. It cannot follow an address that is put together
    # in an outlined function.
    '-mno-outline', '-mno-outline-atomics', '-Wall', '-Wextra', '-Werror',
]
# Pure-integer AArch64 NEON worker kernels (no FP, no auto-vectorize, no Q-spills).
NEON_CFLAGS = [
    '--target=aarch64-none-elf', '-mcpu=cortex-a53', '-Os', '-std=c11', '-ffreestanding', '-fno-builtin',
    '-mcmodel=large', '-fno-pic', '-fno-common',
    '-fno-stack-protector', '-fno-unwind-tables', '-fno-asynchronous-unwind-tables',
    '-ffunction-sections', '-fdata-sections', '-mstrict-align',
    '-fno-vectorize', '-fno-slp-vectorize', '-mno-outline', '-mno-outline-atomics',
    '-Wall', '-Wextra', '-Werror',
]


# ── Manifests ──

def is_ram_init_va(va: int) -> bool:
    """True when va lies inside the boot-copied RAM initialisation image."""
    return RAM_INIT_LO <= va < RAM_INIT_HI


def ram_init_file_offset(va: int) -> int:
    if not is_ram_init_va(va):
        raise ValueError(f'{va:#x} is outside the RAM init range')
    return RAM_INIT_FILE + (va - RAM_INIT_LO)


def ram_init_flash_va(va: int) -> int:
    """File-mapped Flash VA corresponding to a RAM init template address."""
    return FLASH_BASE + ram_init_file_offset(va)


def hook_image_va(va: int) -> int:
    """Return the MAIN-image Flash VA for a hook VA (translating RAM init PTR64 VAs)."""
    return ram_init_flash_va(va) if is_ram_init_va(va) else va

def check_manifest(data: dict, directory: Path) -> list[str]:
    where = f'{directory.name}/module.json'
    if data.get('schema') != SCHEMA:
        return [f'{where}: unsupported schema {data.get("schema")}']
    problems = [f'{where}: unknown entry {k}' for k in sorted(set(data) - set(KEYS) - set(OPTIONAL_KEYS))]
    problems += [f'{where}: {k} is missing or has the wrong type' for k, t in KEYS.items() if not isinstance(data.get(k), t)]
    problems += [f'{where}: {k} has the wrong type' for k, t in OPTIONAL_KEYS.items() if k in data and not isinstance(data[k], t)]
    if problems:
        return problems
    if data['id'] != directory.name or not ID_RE.fullmatch(data['id']):
        problems.append(f'{where}: id must be the directory name')
    if any(not isinstance(rel, str) for rel in (*data['units'], *data['include'])):
        return [*problems, f'{where}: units and include list paths']
    for rel in (*data['units'], *data['include'], *map(str, data.get('icons', {}).values())):
        if not (directory / rel).resolve().is_relative_to(directory.resolve()) or not (directory / rel).exists():
            problems.append(f'{where}: {rel} is not in the module')
    if not data['units'] or any(Path(u).suffix not in ('.c', '.S') for u in data['units']):
        problems.append(f'{where}: units must be .c or .S files')
    neon = data.get('neon', [])
    if any(not isinstance(u, str) or Path(u).suffix != '.c' or u not in data['units'] for u in neon):
        problems.append(f'{where}: neon must list .c files from units')
    names = [unit_object('x', u) for u in data['units']]
    if len(set(names)) != len(names):
        problems.append(f'{where}: two units have the same name')
    if any(not features.is_c_name(n) for n in data['exports']):
        problems.append(f'{where}: invalid export')
    for h in data['hooks']:
        if not isinstance(h, dict) or not {'va', 'stock', 'kind', 'handler'} <= set(h) <= HOOK_KEYS \
                or not all(isinstance(v, str) for v in h.values()):
            problems.append(f'{where}: a hook needs va, stock, kind and handler, all as text')
            continue
        is_flash = bool(re.fullmatch(r'0x[0-9A-F]{8}', h['va']))
        is_ram = bool(re.fullmatch(r'0x[0-9A-F]{9}', h['va']))
        if not (is_flash or is_ram) or int(h['va'], 16) % 4 or h['kind'] not in ('B', 'BL', 'PTR64', 'ADDR') \
                or not re.fullmatch(r'([0-9a-f]{8})+', h['stock']) or not features.is_c_name(h['handler']):
            problems.append(f'{where}: invalid hook {h["va"]}')
        elif is_ram and (h['kind'] != 'PTR64' or not is_ram_init_va(int(h['va'], 16))
                         or int(h['va'], 16) + len(bytes.fromhex(h['stock'])) > RAM_INIT_HI):
            problems.append(f'{where}: 9-digit hook {h["va"]} must be a PTR64 inside the RAM init image')
        elif h['kind'] == 'PTR64' and (int(h['va'], 16) % 8 or len(h['stock']) != 16):
            problems.append(f'{where}: {h["va"]} is not an aligned 8-byte pointer')
        elif h['kind'] == 'ADDR' and mov_pair(bytes.fromhex(h['stock'])) is None:
            problems.append(f'{where}: the stock code at {h["va"]} must go from a movz to the movk of the same register')
        elif 'before' in h and (h['kind'] not in ('B', 'BL') or not h.get('why') or not features.is_c_name(h['before'])):
            problems.append(f'{where}: {h["va"]} shares a branch, so it needs the next handler and a reason')
    absent = data.get('absent', {})
    if not set(absent) <= {n for n in data['exports'] if isinstance(n, str)} or any(type(v) is not int or not 0 <= v < 1 << 16 for v in absent.values()):
        problems.append(f'{where}: absent gives exports a value from 0 to 65535')
    problems += [f'{where}: {p}' for p in features.check(data)]
    return problems


def load_manifests(root: Path) -> dict[str, dict]:
    """Every module with automatic placement, sorted by ID."""
    out, problems = {}, []
    for path in sorted((root / 'modules').glob('*/module.json')):
        data = json.loads(path.read_text(encoding='utf-8'))
        problems += check_manifest(data, path.parent)
        out[path.parent.name] = data
    if not problems:
        problems = features.check_all(out)
    if problems:
        raise ValueError('; '.join(problems))
    return out


def manifest_hooks(manifests: dict[str, dict]) -> list[dict]:
    """The hooks as entries of modules/resources.json. A hook owns every instruction it displaces.

    A hook with `before` joins a site that another entry has already.
    RAM init PTR64 hooks are registered under their file-mapped Flash VA so ownership checks match the image.
    """
    out = []
    for mid, m in manifests.items():
        for h in m['hooks']:
            if 'before' in h:
                continue
            va = hook_image_va(int(h['va'], 16))
            out.append({'va': f'0x{va:08X}', 'owner': f'module:{mid}', 'handler': h['handler'], 'bytes': len(h['stock']) // 2})
    return out


def shared_hooks(modules: list[str], manifests: dict[str, dict]) -> dict[int, list[tuple[str, dict]]]:
    """Sites where modules run before another handler: address -> (module, hook) in the order of the calls."""
    out: dict[int, list[tuple[str, dict]]] = {}
    for mid in modules:
        for h in manifests[mid]['hooks']:
            if 'before' in h:
                out.setdefault(hook_image_va(int(h['va'], 16)), []).append((mid, h))
    return out


def next_symbols(modules: list[str], manifests: dict[str, dict]) -> dict[str, str]:
    """<handler>_next of a hook with `before` is the handler that it must continue with."""
    out = {}
    for chain in shared_hooks(modules, manifests).values():
        for (_, h), after in zip(chain, [*(h['handler'] for _, h in chain[1:]), chain[-1][1]['before']]):
            if out.setdefault(f'{h["handler"]}_next', after) != after:
                raise ValueError(f'{h["handler"]} would have two different handlers after it')
    return out


def absent_source(modules: list[str], manifests: dict[str, dict]) -> str:
    """Assembly for the exports of modules that are not in the build."""
    return '.text\n' + ''.join(f'.section .text.{n},"ax",%progbits\n.balign 4\n.global {n}\n.type {n}, %function\n{n}:\n    mov x0, #{v}\n    ret\n.size {n}, . - {n}\n'
                               for mid, m in manifests.items() if mid not in modules for n, v in m.get('absent', {}).items())


def unit_object(mid: str, unit: str) -> str:
    return f'zone_{mid}_{unit.replace("/", "_")}.o'


def compile_command(clang: str, directory: Path, manifest: dict, unit: str, core_include: Path, out: Path) -> list[str]:
    if unit.endswith('.c'):
        flags = NEON_CFLAGS if unit in manifest.get('neon', ()) else CFLAGS
    else:
        flags = ['--target=aarch64-none-elf', '-mcpu=cortex-a53']
    return [clang, *flags, '-I', str(core_include), *(a for i in manifest['include'] for a in ('-I', str(directory / i))),
            '-c', str(directory / unit), '-o', str(out)]


# ── Objects ──

class Section(NamedTuple):
    name: str
    type: int
    flags: int
    size: int


def check_load_segments(data: bytes) -> None:
    """Reject a bad ELF64 load map even when the bank sections fit."""
    if len(data) < 64 or data[:6] != b'\x7fELF\x02\x01':
        raise ValueError('Expected a little-endian ELF64 payload')
    offset, = struct.unpack_from('<Q', data, 32)
    stride, count = struct.unpack_from('<HH', data, 54)
    if stride != 56 or not count or offset + count * stride > len(data):
        raise ValueError('Invalid ELF program header table')
    loads = []
    for index in range(count):
        kind, _, start, va, _, size, memory, _ = struct.unpack_from(
            '<II6Q', data, offset + index * stride)
        if kind != 1:
            continue
        if start + size > len(data) or size > memory or va + memory > 1 << 64:
            raise ValueError(f'Invalid PT_LOAD range at program header {index}')
        if size:
            loads.append((start, start + size))
    if not loads:
        raise ValueError('Missing loadable payload')
    loads.sort()
    for (_, end), (start, _) in zip(loads, loads[1:]):
        if start < end:
            raise ValueError('Overlapping PT_LOAD file ranges')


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
        elif s.name in ('.z8ui.entry', '.z8_font.entry') and not (s.flags & 1) and not (s.flags & 4):
            continue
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


def entry_points(manifest: dict) -> set[str]:
    """Functions of a module that something outside of it calls."""
    return {*manifest['exports'], *(h['handler'] for h in manifest['hooks']), *features.functions(manifest)}


def check_references(owners: dict[Path, str], manifests: dict[str, dict], depends: dict[str, set[str]],
                     nm: str = 'llvm-nm', tables: Path | None = None) -> list[str]:
    """Modules with a manifest are used through their exports and use only what they depend on.

    A name that no object defines comes from the linker script, such as the borders of the state of all
    modules. Only the start-up code may use those. `tables` is the generated object that calls the functions
    of the manifests.
    """
    chained = {f'{h["handler"]}_next' for m in manifests.values() for h in m['hooks'] if 'before' in h}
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
        if path == str(tables) and any(name in features.functions(m) for m in manifests.values()):
            continue
        if name not in defined and user.removeprefix('module:') in manifests and name not in chained:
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
            problems |= {f'{here}: {n} is not a global function of this module only' for n in entry_points(m)
                         if defined.get(n) != {here} or n not in functions}
    return sorted(problems)


# ── Linking ──

def zone_limits(start: int) -> tuple[int, int]:
    for lo, hi in (ZONE, TRIAL_ZONE):
        if lo <= start < hi and start % PAGE == 0:
            return start, hi
    raise ValueError(f'The feature zone cannot start at {start:#x}')


def linker_sections(modules: list[str], start: int, native_code: str = '', native_state: str = '') -> tuple[str, str]:
    """Output sections for the code and for the state of the shared service and of the selected modules."""
    lo, hi = zone_limits(start)
    code = ''.join(f'    . = ALIGN(16);\n    *{prefix}_*.o(.text .text.*)\n    . = ALIGN(16);\n    *{prefix}_*.o(.rodata .rodata.*)\n'
                   for prefix in (CORE_PREFIX, *(f'zone_{m}' for m in modules)))
    # The unused line behind each module keeps a pointer to the end of its state out of the next one.
    state = ''.join(f'    . = ALIGN(64);\n    *{prefix}_*.o(.bss .bss.*)\n    . += 64;\n' for prefix in (CORE_PREFIX, *(f'zone_{m}' for m in modules)))
    return f"""
  .feature_zone {lo:#x} : {{
    z8_zone_code_lo = .;
{native_code}{code}  }}
  z8_zone_code_hi = ALIGN(z8_zone_code_lo + SIZEOF(.feature_zone), {PAGE:#x});
  ASSERT(z8_zone_code_hi <= {hi:#x}, "feature zone is full")
""", f"""
  .feature_state z8_zone_code_hi + {RW_VIEW:#x} (NOLOAD) : {{
    z8_zone_state_lo = .;
{native_state}{state}    . = ALIGN(64);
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
            for n in sorted(entry_points(m)) if n in symbols
            and not (lo <= symbols[n] < hi and symbols[n] % 4 == 0
                     and {o for _, _, o in placed.overlapping(symbols[n], symbols[n] + 4)} == {f'module:{mid}'})]


def zone_report(modules: list[str], symbols: dict[str, int], placed: SpanMap, manifests: dict[str, dict]) -> dict:
    """The address table of a build. It is an output, never an input."""
    span = {k: symbols[f'z8_zone_{k}'] for k in ('code_lo', 'code_hi', 'state_lo', 'state_hi')}

    def used(who: str, lo: int, hi: int) -> list[str]:
        rows = [(a, b) for a, b, owner in placed.overlapping(lo, hi) if owner == who]
        return [f'0x{min(a for a, _ in rows):X}', f'0x{max(b for _, b in rows):X}'] if rows else []

    return {
        'schema': 'z8-extended.zone/v1',
        **{k: f'0x{v:X}' for k, v in span.items()},
        'core': {'code': used('core', span['code_lo'], span['code_hi']), 'state': used('core', span['state_lo'], span['state_hi'])},
        'modules': {mid: {
            'code': used(f'module:{mid}', span['code_lo'], span['code_hi']), 'state': used(f'module:{mid}', span['state_lo'], span['state_hi']),
            'symbols': {n: f'0x{symbols[n]:X}' for n in sorted(entry_points(manifests[mid]))
                        if n in symbols},
        } for mid in modules},
    }
