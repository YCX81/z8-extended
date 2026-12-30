# SPDX-License-Identifier: GPL-3.0-only
"""Audit the linked film module, its UI/worker adapters, and both intact CJK fonts."""
from __future__ import annotations

from hashlib import sha256
from pathlib import Path

from core.pipeline.zone import zone_limits

FONTS = {'cjk_ext_1': (0x408C6000, 0x4093E000),
         'cjk_ext_2': (0x40B8A000, 0x40BFB000)}
OWNER = 'module:negative-auto'


def audit_film_image(plan, folder, base, linked, final, symbols, placed):
    """Fail closed if a font changed, a required code section escaped or an adapter went missing."""
    bounds = {b['name']: (int(b['lo'], 16), int(b['hi'], 16)) for b in plan['banks']}
    if not (plan['font_cjk_enabled'] and plan['lut_3d_enabled'] and
            'negative-auto' in plan['zone_modules']) or len(linked) != len(final):
        raise ValueError('Incomplete film build')
    fonts = {}
    for name, (lo, hi) in FONTS.items():
        blob = (folder / f'{name}.hif').read_bytes()
        if (bounds.get(name) != (lo, hi) or not base <= lo < hi <= base + len(final)
                or not blob.startswith(b'hif\x01') or len(blob) > hi - lo or any(linked[lo-base:hi-base])
                or final[lo-base:hi-base] != blob.ljust(hi-lo, b'\0')):
            raise ValueError(f'Invalid, changed or occupied font bank: {name}')
        fonts[name] = {'bytes': len(blob), 'sha256': sha256(blob).hexdigest()}

    start, limit = zone_limits(plan['zone_start'])
    lo, hi = symbols['z8_zone_code_lo'], symbols['z8_zone_code_hi']
    a, b = symbols['z8_film_adapters_lo'], symbols['z8_film_adapters_hi']
    if not (base <= start == lo <= a < b <= hi <= limit <= base + len(final)):
        raise ValueError('Invalid film code or adapter bounds')
    spans = [(x, y) for x, y, owner in placed.items if owner == OWNER]
    if not spans or any(not lo <= x < y <= a for x, y in spans):
        raise ValueError('Missing or out-of-zone film code')
    if {owner for _, _, owner in placed.overlapping(a, b)} != {'core', 'module:lut-3d'}:
        raise ValueError('Missing or unexpected film adapter owner')
    if linked[lo-base:hi-base] != final[lo-base:hi-base]:
        raise ValueError('Linked module zone was overwritten')
    def region(x, y):
        raw = final[x-base:y-base]
        if not any(raw):
            raise ValueError('Empty film payload')
        return {'lo': hex(x), 'hi': hex(y), 'bytes': len(raw), 'sha256': sha256(raw).hexdigest()}
    return {'fonts': fonts, 'code': region(min(x for x, _ in spans), max(y for _, y in spans)),
            'adapters': region(a, b)}


def film_labels(folder: Path) -> str:
    """Map the two film tables to the same four-language audit as stock menus."""
    import re
    result = []
    for name, macro in [('labels.inc', 'NA_TEXT'), ('help.inc', 'NA_HELP')]:
        raw = (folder / name).read_text(encoding='utf-8')
        labels, count = re.subn(rf'^{macro}\(\w+, ', 'LABEL4(', raw, flags=re.M)
        if not count or count != raw.count(macro + '('):
            raise ValueError(f'Cannot audit all labels in {name}')
        # Newline is a menu layout control, not a printable glyph.
        result.append(labels.replace(r'\n', ' '))
    return '\n'.join(result)
