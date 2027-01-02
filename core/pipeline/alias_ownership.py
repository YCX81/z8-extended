# SPDX-License-Identifier: GPL-3.0-only
"""Attribute the final alias scan outside the mandatory link/adapter pages.

The caller still applies the mandatory-page checks to the unfiltered result.
All spans below use half-open MAIN addresses, including the RAM aliases.
"""
from __future__ import annotations

import bisect
import struct
import zlib
from collections import Counter

from core.pipeline.registry import load_nfp_manifest
from core.pipeline.resources import load_resources

_BASE = 0x40160000
_UNCACHED = 0x9CF600000
_CACHED = 0xDCF600000
_TEXT = (0x40168000, 0x41647000)
_NFP = 'compat:nfp'
_LIVE = 'module:live-photo'

_GUARDS = {'nfp_prores', 'nfp_anamorphic_hi', 'nfp_ap_state', 'nfp_pixelshift',
           'nfp_quality_png', 'nfp_video_menu', 'nfp_log_workspace', 'nfp_log_icons'}


def private_states(resources, nfp):
    """Resolve the two Live state aliases and the NFP v0.5.2 zero ranges."""
    blocks = [(r['name'], int(r['lo'], 16), int(r['hi'], 16), _NFP)
              for r in nfp['private_zero_ranges']]
    blocks += [(r['name'], int(r['lo'], 16) - _UNCACHED, int(r['hi'], 16) - _UNCACHED, _LIVE)
               for r in resources['dram'] if r['name'] in ('movie_hook_press', 'movie_hook_work')
               and r['owner'] == _LIVE]
    if (Counter(o for _, _, _, o in blocks) != {_LIVE: 2, _NFP: 11}
            or len({name for name, *_ in blocks}) != len(blocks)):
        raise ValueError('Missing or duplicate private alias state')
    end = _BASE
    for name, lo, hi, _ in sorted(blocks, key=lambda row: row[1]):
        if not end <= lo < hi <= _TEXT[1]:
            raise ValueError(f'Invalid or overlapping private alias state {name}')
        end = hi
    return blocks


def _pages(spans):
    pages = set()
    for name, lo, hi in spans:
        if not _BASE <= lo < hi <= 0x50000000:
            raise ValueError(f'Invalid alias target {name} {lo:#x}..{hi:#x}')
        pages.update(range(lo & ~0xFFF, hi, 4096))
    return pages


class _Writes:
    """Index a snapshot of WriteLedger.written.items without mutating the ledger."""

    def __init__(self, spans, size):
        self.spans = tuple(spans)
        self.starts = []
        end = _BASE
        for lo, hi, owner in self.spans:
            if not end <= lo < hi <= _BASE + size or not isinstance(owner, str) or not owner:
                raise ValueError(f'Invalid or overlapping alias ownership at {lo:#x}')
            self.starts.append(lo)
            end = hi

    def overlap(self, lo, hi):
        i = max(0, bisect.bisect_right(self.starts, lo) - 1)
        while i < len(self.spans) and self.starts[i] < hi:
            start, end, owner = self.spans[i]
            if end > lo:
                yield max(start, lo), min(end, hi), owner
            i += 1

    def check_source(self, lo, hi, expected, linked, stock):
        # The ledger records only changed words. Unwritten portions of a literal
        # or instruction sequence must be accounted for by actual stock bytes.
        cursor = lo
        gaps = []
        for a, b, owner in self.overlap(lo, hi):
            if owner != expected:
                raise ValueError(f'Alias source {lo:#x} crosses {owner}, expected {expected}')
            if a > cursor:
                gaps.append((cursor, a))
            cursor = b
        if cursor < hi:
            gaps.append((cursor, hi))
        for a, b in gaps:
            gap = slice(a - _BASE, b - _BASE)
            if linked[gap] != stock[gap]:
                raise ValueError(f'Unowned alias bytes at {a:#x}')
        return gaps


def _stock_png(at, image, linked, stock, ledgers, executable):
    """Prove a literal crosses the IDAT data/CRC and IEND length fields."""
    signature = b'\x89PNG\r\n\x1a\n'
    offset = at - _BASE
    start = stock.rfind(signature, 0, offset)
    if start < 0:
        raise ValueError(f'No stock PNG at alias {at:#x}')
    pos = start + len(signature)
    for tag, size in ((b'IHDR', 13), (b'IDAT', None), (b'IEND', 0)):
        if pos + 12 > len(stock):
            raise ValueError(f'Truncated stock PNG at {at:#x}')
        n, actual = struct.unpack_from('>I4s', stock, pos)
        crc = pos + 8 + n
        if (actual != tag or (size is not None and size != n) or crc + 4 > len(stock)
                or (tag == b'IDAT' and (n == 0 or crc != offset + 1))
                or zlib.crc32(stock[pos + 4:crc]) != struct.unpack_from('>I', stock, crc)[0]):
            raise ValueError(f'Unproven PNG chunk boundary at {at:#x}')
        pos = crc + 4
    lo, hi = start + _BASE, pos + _BASE
    if (any(lo < b and hi > a for a, b in executable)
            or any(any(w.overlap(lo, hi)) for w in ledgers)
            or not stock[start:pos] == linked[start:pos] == image[start:pos]):
        raise ValueError(f'Changed or executable stock PNG at {at:#x}')


def scan_owned_aliases(image, targets, *, scan, mandatory_pages, extra_text, unrelocated,
                       plan, linked, stock, linked_written, written) -> dict:
    """Run the dual-view scan once and check every nonmandatory reference.

    Pass the original target list, both alias views of the mandatory pages,
    scan_physical_aliases_dual and NFP_V052_UNRELOCATED_BANKS. Capture
    tuple(ledger.written.items) at the same point as linked, then supply the
    final written spans after ledger.finish. No hit is removed by this function.
    """
    if len(stock) != len(linked) or len(image) < len(linked):
        raise ValueError('Alias ownership needs equal stock/linked sizes and a complete final MAIN')
    ledgers = _Writes(linked_written, len(linked)), _Writes(written, len(image))
    if not isinstance(plan['enabled_modules'], (list, tuple)) or type(plan['compat_nfp_enabled']) is not bool:
        raise ValueError('Ambiguous alias owner selection')
    enabled = {_NFP: plan['compat_nfp_enabled'], _LIVE: 'live-photo' in plan['enabled_modules']}
    banks = [(b['name'], int(b['lo'], 16), int(b['hi'], 16), b['owner']) for b in plan['banks']]
    adapters = [(a, b) for _, a, b, owner in banks if owner == 'compat:wav']
    cjk = [(a, b) for name, a, b, owner in banks if name == 'cjk_ext_1' and owner == 'core']
    private = private_states(load_resources(), load_nfp_manifest())
    for name, lo, hi, owner in private:
        span = slice(lo - _BASE, hi - _BASE)
        if (hi > _BASE + len(stock) or any(any(data[span]) for data in (stock, linked, image))
                or any(any(w.overlap(lo, hi)) for w in ledgers)
                or any(a < hi and b > lo and who != owner for _, a, b, who in banks)):
            raise ValueError(f'Occupied or missing private zero range {name} at {lo:#x}')

    targets, unrelocated = tuple(targets), tuple(unrelocated)
    guard_names = {name for name, _, _ in unrelocated}
    if len(guard_names) != len(unrelocated) or not _GUARDS <= guard_names:
        raise ValueError('Incomplete unrelocated NFP alias targets')
    original = _pages(targets)
    state_spans = [(name, lo, hi) for name, lo, hi, _ in private]
    # Prepend additional spans so collisions retain the original diagnostic bank names.
    expanded = list(dict.fromkeys([*unrelocated, *state_spans, *targets]))
    pages = _pages(expanded)
    mandatory = set(mandatory_pages)
    required = {p for p in original if p + _UNCACHED in mandatory}
    views = {p + d for p in required for d in (_UNCACHED, _CACHED)}
    if (not required or mandatory != views
            or not _pages((n, a, b) for n, a, b, _ in banks) <= original
            or not _pages(('adapter', a, b) for a, b in adapters) <= required):
        raise ValueError('Incomplete original or mandatory alias targets')
    extra_text = tuple(extra_text)
    for name, lo, hi, owner in banks:
        if (owner == 'compat:wav' and name != 'wav_tables'
                and not (_TEXT[0] <= lo and hi <= _TEXT[1]) and (lo, hi) not in extra_text):
            raise ValueError(f'Missing executable alias scan for {name}')
    audit = scan(image, expanded, extra_text=extra_text)
    if (audit['alias_pages'] != len(pages) or audit['banks_scanned'] != len(expanded)
            or audit['total_hits'] != len(audit['literal_hits']) + len(audit['movz_movk_hits'])):
        raise ValueError('Incomplete physical alias scan')

    references = []
    regions, owners = Counter(), Counter()
    additional = gaps = 0
    for key in ('literal_hits', 'movz_movk_hits'):
        for hit in audit[key]:
            address = int(hit['alias_va'], 16)
            if (address & ~0xFFF) in mandatory:
                continue  # Caller retains the mandatory owner and placement checks.
            literal = key == 'literal_hits'
            lo = int(hit['src_va' if literal else 'start_pc'], 16)
            hi = lo + 8 if literal else int(hit['pc'], 16) + 4
            src = slice(lo - _BASE, hi - _BASE)
            if (lo % 4 or hi % 4 or lo < _BASE or hi - lo < 8 or hi > _BASE + len(linked)
                    or image[src] != linked[src] or any(lo < b and a < hi for a, b in adapters)):
                raise ValueError(f'New or changed alias source {lo:#x}..{hi:#x} -> {address:#x}')
            if literal and struct.unpack_from('<Q', image, lo - _BASE)[0] != address:
                raise ValueError(f'Inconsistent alias literal at {lo:#x}')
            dest = address - (_CACHED if address >> 32 == 14 else _UNCACHED)
            if (dest & ~0xFFF) not in pages:
                raise ValueError(f'Unscanned alias destination {address:#x}')
            if literal and address >> 32 == 14 and len(cjk) == 1 and cjk[0][0] <= dest < cjk[0][1]:
                _stock_png(lo, image, linked, stock, ledgers, [_TEXT, *extra_text, *adapters])
                region, owner = 'stock_png', 'stock'
            else:
                states = [(name, who) for name, a, b, who in private if a <= dest < b]
                if address >> 32 != 10 or len(states) != 1:
                    raise ValueError(f'Unknown private alias {lo:#x} -> {address:#x}')
                region, owner = states[0]
                first = slice(lo - _BASE, lo - _BASE + 4)
                if not enabled[owner] or stock[first] == linked[first]:
                    raise ValueError(f'No enabled writer for {region} at {lo:#x}')
                before, after = (w.check_source(lo, hi, owner, linked, stock) for w in ledgers)
                if before != after:
                    raise ValueError(f'Alias source coverage changed at {lo:#x}')
                gaps += sum(b - a for a, b in before)
            regions[region] += 1
            owners[owner] += 1
            additional += (dest & ~0xFFF) not in original
            references.append(dict(start=hex(lo), end=hex(hi), alias=hex(address), region=region, owner=owner))
    audit['ownership'] = dict(additional_pages=len(pages - original), additional_hits=additional,
                              checked=len(references), by_owner=dict(owners), by_region=dict(regions),
                              unwritten_stock_bytes=gaps, references=references)
    return audit
