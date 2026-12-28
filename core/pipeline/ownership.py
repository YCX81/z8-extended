# SPDX-License-Identifier: GPL-3.0-only
"""Byte ownership of the composed MAIN image.

The builder calls WriteLedger.step() after each composition step. The ledger compares the
image with its previous state, so every changed byte is seen, whichever code wrote it. It
never writes to the image. A change is accepted only inside a ROM bank or a registered patch
site of the owner of that step (modules/resources.json).
"""
from __future__ import annotations

import bisect
import subprocess
from collections.abc import Iterable, Iterator
from dataclasses import dataclass
from pathlib import Path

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
        self.last = bytearray(stock)
        self.areas = SpanMap()
        self.written = SpanMap()
        self.problems: list[str] = []
        self.unregistered: list[dict] = []
        self.hooked: set[int] = set()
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
            if area is not None and area.owner == owner and area.lo in self.hooked:
                self.problems.append(f'{owner} changed its installed hook {area.lo:#x}')

    def linked_step(self, image: bytes | bytearray) -> None:
        """Attribute linker output to the owner of the ROM bank that holds it."""
        for lo, hi, area in self._take(image):
            if area is not None and not area.bank:
                self.problems.append(f'Linker output {lo:#x}..{hi:#x} is outside every ROM bank')
            self._record(area.owner if area else 'linker', lo, hi, area)

    def hook_step(self, image: bytes | bytearray, hooks: Iterable[tuple[int, str, int]],
                  symbol_owner: dict[str, str], beside: str = 'unknown') -> None:
        """Check installed branches: (site, handler, handler VA). A handler belongs to one owner.

        Changes that are not hooks are attributed to `beside`.
        """
        expected: dict[int, tuple[str, int]] = {}
        for at, name, target in hooks:
            if at in expected:
                self.problems.append(f'Two hooks at {at:#x}: {expected[at][0]} and {name}')
            expected[at] = (name, target)
        for lo, hi, area in self._take(image):
            for at in range(lo, hi, WORD):
                if at not in expected:
                    self._record(beside, at, at + WORD, area)
                    continue
                name = expected[at][0]
                self._record(symbol_owner.get(name, 'unknown'), at, at + WORD, area, name)
                if area is not None and area.symbol != name:
                    self.problems.append(f'{at:#x} is registered for {area.symbol or "no hook"}, not {name}')
        for at, (name, target) in expected.items():
            word = int.from_bytes(image[at - BASE:at - BASE + WORD], 'little')
            delta = ((word & 0x3FFFFFF) ^ 0x2000000) - 0x2000000
            self.hooked.add(at)
            if word >> 26 not in (0x05, 0x25) or at + delta * 4 != target:
                self.problems.append(f'Hook {at:#x} does not reach {name}')

    def finish(self, image: bytes | bytearray) -> None:
        """Fail if any change has no owner or a wrong one."""
        for lo, hi, _ in self._take(image):
            self.problems.append(f'{lo:#x}..{hi:#x} changed after the last recorded step')
        if self.problems:
            more = f' (+{len(self.problems) - 12} more)' if len(self.problems) > 12 else ''
            raise ValueError('Image ownership: ' + '; '.join(self.problems[:12]) + more)

    def report(self) -> dict:
        return {'written': [{'lo': f'0x{lo:08X}', 'hi': f'0x{hi:08X}', 'owner': owner}
                            for lo, hi, owner in self.written.items],
                'unregistered': self.unregistered}


def source_owner(source: Path, root: Path) -> str:
    """core/... belongs to core and modules/<id>/... to that module."""
    try:
        parts = source.resolve().relative_to(root.resolve()).parts
    except ValueError:
        return 'unknown'
    return f'module:{parts[1]}' if parts[0] == 'modules' else parts[0]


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
