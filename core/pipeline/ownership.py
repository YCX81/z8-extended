# SPDX-License-Identifier: GPL-3.0-only
"""Byte ownership of the composed MAIN image.

The builder calls WriteLedger.step() after each composition step. The ledger compares the
image with its previous state, so every changed byte is seen, whichever code wrote it. It
never writes to the image. A change is accepted only inside a ROM bank or a registered patch
site of the owner of that step (modules/resources.json). The smallest unit is one 4-byte word:
two owners that change different bytes of one word must share it explicitly.
"""
from __future__ import annotations

import bisect
import re
import subprocess
from collections.abc import Iterable, Iterator
from dataclasses import dataclass
from pathlib import Path
from typing import NamedTuple

BASE = 0x40160000
WORD = 4


def changed_words(old: bytes | bytearray, new: bytes | bytearray) -> list[tuple[int, int]]:
    """Return sorted, merged [lo, hi) offsets of 4-byte words that differ."""
    if len(old) != len(new):
        raise ValueError('Image size changed during composition')
    a, b, total = memoryview(old), memoryview(new), len(old)
    runs: list[list[int]] = []

    def descend(lo: int, hi: int, size: int) -> None:
        for at in range(lo, hi, size):
            end = min(at + size, hi)
            if a[at:end] == b[at:end]:
                continue
            if size > WORD:
                descend(at, end, size // 16)
            elif runs and runs[-1][1] == at:
                runs[-1][1] = end
            else:
                runs.append([at, end])

    descend(0, total, WORD * 16 ** 5)
    return [(lo, hi) for lo, hi in runs]


class SpanMap:
    """Disjoint [lo, hi) spans with a value. Later puts replace earlier ones."""

    def __init__(self) -> None:
        self.lo: list[int] = []
        self.items: list[tuple[int, int, object]] = []

    def overlapping(self, lo: int, hi: int) -> list[tuple[int, int, object]]:
        i = max(0, bisect.bisect_right(self.lo, lo) - 1)
        out = []
        while i < len(self.items) and self.items[i][0] < hi:
            if self.items[i][1] > lo:
                out.append(self.items[i])
            i += 1
        return out

    def put(self, lo: int, hi: int, value: object) -> None:
        old = self.overlapping(lo, hi)
        new = [(lo, hi, value)]
        for olo, ohi, oval in old:
            if olo < lo:
                new.insert(0, (olo, lo, oval))
            if ohi > hi:
                new.append((hi, ohi, oval))
        i = bisect.bisect_left(self.lo, old[0][0] if old else lo)
        self.items[i:i + len(old)] = new
        self.lo[i:i + len(old)] = [x[0] for x in new]


def mov_pair(data: bytes) -> tuple[int, int] | None:
    """Register and value of `movz xN, #lo` ... `movk xN, #hi, lsl #16`, the first and the last word of `data`."""
    first, last = int.from_bytes(data[:4], 'little'), int.from_bytes(data[-4:], 'little')
    if len(data) < 8 or first & 0xFFE00000 != 0xD2800000 or last & 0xFFE00000 != 0xF2A00000 or (first ^ last) & 31:
        return None
    return first & 31, first >> 5 & 0xFFFF | (last >> 5 & 0xFFFF) << 16


class Hook(NamedTuple):
    """A stock site that leads to a named handler.

    `kind` is B, BL, PTR64 (an address in a table) or ADDR (an address that code builds with a movz and
    a movk, with `bytes` from the first to the end of the second).
    """
    at: int
    name: str
    target: int
    kind: str
    bytes: int = 4

    @property
    def size(self) -> int:
        return {'PTR64': 8, 'ADDR': self.bytes}.get(self.kind, 4)

    def reached_by(self, data: bytes) -> bool:
        if self.kind == 'ADDR':
            pair = mov_pair(data)
            return pair is not None and pair[1] == self.target
        word = int.from_bytes(data, 'little')
        if self.kind == 'PTR64':
            return word == self.target
        delta = ((word & 0x3FFFFFF) ^ 0x2000000) - 0x2000000
        return word >> 26 == {'B': 0x05, 'BL': 0x25}[self.kind] and self.at + delta * 4 == self.target

    def encode(self, stock: bytes) -> bytes:
        """The new contents of the `size` bytes at the site."""
        if self.kind == 'PTR64':
            return self.target.to_bytes(8, 'little')
        if self.kind == 'ADDR':
            pair = mov_pair(stock[:self.size])
            if pair is None or self.target >> 32:
                raise ValueError(f'{self.at:#x} does not build an address')
            movz, movk = (op | (self.target >> shift & 0xFFFF) << 5 | pair[0] for op, shift in ((0xD2800000, 0), (0xF2A00000, 16)))
            return movz.to_bytes(4, 'little') + stock[4:self.size - 4] + movk.to_bytes(4, 'little')
        delta = self.target - self.at
        if delta % 4 or not -(1 << 27) <= delta < 1 << 27:
            raise ValueError(f'{self.at:#x} cannot branch to {self.name}')
        return ({'B': 0x05, 'BL': 0x25}[self.kind] << 26 | delta >> 2 & 0x3FFFFFF).to_bytes(4, 'little')


@dataclass(frozen=True)
class Area:
    """A span one owner may change. `shared` lists other owners that may change it too."""
    lo: int
    hi: int
    owner: str
    shared: tuple[str, ...] = ()
    bank: bool = False
    symbol: str = ''

    def allows(self, owner: str) -> bool:
        return owner == self.owner or owner in self.shared


class WriteLedger:
    def __init__(self, stock: bytes, areas: Iterable[Area]) -> None:
        self.stock = bytes(stock)
        self.last = bytearray(stock)
        self.areas = SpanMap()
        self.written = SpanMap()
        self.problems: list[str] = []
        self.unregistered: list[dict] = []
        self.hooks: dict[int, Hook] = {}
        self.hook_owner: dict[int, str] = {}
        self.unchecked: dict[int, str] = {}
        self.gates: dict[int, tuple[int, int]] = {}
        for a in areas:
            for _, _, b in self.areas.overlapping(a.lo, a.hi):
                raise ValueError(f'{a.owner} {a.lo:#x}..{a.hi:#x} overlaps {b.owner} {b.lo:#x}..{b.hi:#x}')
            self.areas.put(a.lo, a.hi, a)

    def _take(self, image: bytes | bytearray) -> Iterator[tuple[int, int, Area | None]]:
        """Yield the changes since the previous step, split at area borders."""
        for off, end in changed_words(self.last, image):
            self.last[off:end] = image[off:end]
            at, hi = BASE + off, BASE + end
            for alo, ahi, area in self.areas.overlapping(at, hi):
                if alo > at:
                    yield at, alo, None
                yield max(at, alo), min(hi, ahi), area
                at = min(hi, ahi)
            if at < hi:
                yield at, hi, None

    def _record(self, owner: str, lo: int, hi: int, area: Area | None, handler: str = '') -> None:
        if area is None:
            self.problems.append(f'{owner} changed unregistered bytes {lo:#x}..{hi:#x}')
            self.unregistered.append({'lo': f'0x{lo:08X}', 'hi': f'0x{hi:08X}', 'owner': owner,
                                      **({'handler': handler} if handler else {})})
        elif not area.allows(owner):
            self.problems.append(f'{owner} changed {lo:#x}..{hi:#x}, which belongs to {area.owner}')
        self.written.put(lo, hi, owner)

    def step(self, owner: str, image: bytes | bytearray) -> None:
        """Attribute everything that changed since the previous step to `owner`."""
        for lo, hi, area in self._take(image):
            self._record(owner, lo, hi, area)
            if area is not None and area.owner == owner and area.symbol:
                # An early stage may write a hook that a later one replaces, but not the other way round.
                self.unchecked[area.lo] = f'{owner} changed the hook {area.lo:#x} for {area.symbol} outside a hook step'

    def linked_step(self, image: bytes | bytearray, placed: SpanMap) -> None:
        """Attribute linker output to the owner of each input section (see read_link_map).

        The banks are a pool for all linked modules, and the linker keeps their sections apart.
        Padding and strings merged by the linker belong to the owner of the ROM bank.
        """
        for lo, hi, area in self._take(image):
            if area is None or not area.bank:
                self.problems.append(f'Linker output {lo:#x}..{hi:#x} is outside every ROM bank')
                self.written.put(lo, hi, 'linker')
                continue
            at = lo
            for slo, shi, owner in [*placed.overlapping(lo, hi), (hi, hi, '')]:
                if slo > at:
                    self.written.put(at, slo, area.owner)
                if owner:
                    self.written.put(max(at, slo), min(hi, shi), owner)
                at = min(hi, shi)

    def hook_step(self, image: bytes | bytearray, hooks: Iterable[Hook],
                  symbol_owner: dict[str, str], beside: str = 'unknown') -> None:
        """Check installed hooks. A handler belongs to one owner, and that owner needs the site.

        Changes that are not hooks are attributed to `beside`.
        """
        words: dict[int, Hook] = {}
        for h in hooks:
            if h.at in words or h.at in self.hooks:
                self.problems.append(f'Two hooks at {h.at:#x}: {(words.get(h.at) or self.hooks[h.at]).name} and {h.name}')
            self.hooks[h.at] = h
            words.update({at: h for at in range(h.at, h.at + h.size, WORD)})
        for lo, hi, area in self._take(image):
            for at in range(lo, hi, WORD):
                if at not in words:
                    self._record(beside, at, at + WORD, area)
        # A hook needs its registration even where the site already held the right bytes.
        for h in {h.at: h for h in words.values()}.values():
            owner = symbol_owner.get(h.name, 'unknown')
            self.hook_owner[h.at] = owner
            self.unchecked.pop(h.at, None)
            found = self.areas.overlapping(h.at, h.at + h.size)
            area = found[0][2] if found and found[0][0] <= h.at and h.at + h.size <= found[0][1] else None
            self._record(owner, h.at, h.at + h.size, area, h.name)
            if area is not None and area.symbol != h.name:
                self.problems.append(f'{h.at:#x} is registered for {area.symbol or "no hook"}, not {h.name}')
            if not h.reached_by(self._bytes(image, h)):
                self.problems.append(f'Hook {h.at:#x} does not reach {h.name}')

    def gate(self, at: int, lo: int, hi: int) -> None:
        """Another owner put its code [lo, hi) in front of the hook at `at`.

        The site must now lead to `lo`, and that code must still branch to the hook's handler.
        """
        self.gates[at] = (lo, hi)

    @staticmethod
    def _bytes(image: bytes | bytearray, h: Hook) -> bytes:
        return bytes(image[h.at - BASE:h.at - BASE + h.size])

    def finish(self, image: bytes | bytearray) -> None:
        """Fail if any change has no owner or a wrong one."""
        for lo, hi, _ in self._take(image):
            self.problems.append(f'{lo:#x}..{hi:#x} changed after the last recorded step')
        self.problems += self.unchecked.values()
        for h in self.hooks.values():
            lo, hi = self.gates.get(h.at, (h.target, h.target))
            if not h._replace(target=lo).reached_by(self._bytes(image, h)):
                self.problems.append(f'Hook {h.at:#x} no longer reaches {h.name}')
            elif h.at in self.gates and not any(
                    Hook(at, h.name, h.target, 'B').reached_by(image[at - BASE:at - BASE + WORD]) for at in range(lo, hi, WORD)):
                self.problems.append(f'The gate {lo:#x}..{hi:#x} does not continue to {h.name}')
        if self.problems:
            more = f' (+{len(self.problems) - 12} more)' if len(self.problems) > 12 else ''
            raise ValueError('Image ownership: ' + '; '.join(self.problems[:12]) + more)

    def report(self) -> dict:
        return {'hooks': [{'va': f'0x{h.at:08X}', 'handler': h.name, 'kind': h.kind,
                           'owner': self.hook_owner[h.at]} for h in self.hooks.values()],
                'written': [{'lo': f'0x{lo:08X}', 'hi': f'0x{hi:08X}', 'owner': owner}
                            for lo, hi, owner in self.written.items],
                'unregistered': self.unregistered}


def source_owner(source: Path, root: Path) -> str:
    """core/... belongs to core and modules/<id>/... to that module."""
    try:
        parts = source.resolve().relative_to(root.resolve()).parts
    except ValueError:
        return 'unknown'
    return f'module:{parts[1]}' if parts[0] == 'modules' else parts[0]


MAP_ROW_RE = re.compile(r'^ *([0-9a-f]+) +[0-9a-f]+ +([0-9a-f]+) +\d+ {9}(\S.*\.o):\(.*\)$')


def read_link_map(text: str, object_owner: dict[Path, str]) -> SpanMap:
    """Owner of every input section in an lld link map (-Map)."""
    owners = {str(k): v for k, v in object_owner.items()}
    rows: list[list] = []
    for line in text.splitlines():
        m = MAP_ROW_RE.match(line)
        if m and int(m[2], 16):
            rows.append([int(m[1], 16), int(m[1], 16) + int(m[2], 16), owners[m[3]]])
        elif not m and '.o:(' in line:
            raise ValueError(f'Unknown link map row: {line.strip()}')
    if not rows:
        raise ValueError('The link map has no input sections')
    placed = SpanMap()
    for lo, hi, owner in sorted(rows):
        last = placed.items[-1] if placed.items else None
        placed.put(last[0] if last and last[1:] == (lo, owner) else lo, hi, owner)
    return placed


def symbol_owners(sources: dict[Path, str], nm: str = 'llvm-nm') -> dict[str, str]:
    """Map each global symbol to the owner of the object that defines it."""
    owners: dict[str, str] = {}
    listing = subprocess.check_output([nm, '-A', '--defined-only', '-g', *map(str, sources)], text=True)
    by_name = {str(k): v for k, v in sources.items()}
    for line in listing.splitlines():
        head, _, name = line.rpartition(' ')
        owner = by_name[head[:head.index('.o:') + 2]]
        if owners.setdefault(name, owner) != owner:
            owners[name] = 'ambiguous'
    return owners
