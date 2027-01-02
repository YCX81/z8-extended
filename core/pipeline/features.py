# SPDX-License-Identifier: GPL-3.0-only
"""Settings, menu rows and system events of the modules with a module.json.

The manifests describe them, and generate_c() writes the tables that core/runtime/features and the menu
walk through. Shared code never names a module. See docs/modules.md.
"""
from __future__ import annotations

import json
import re
from pathlib import Path

LANGUAGES = ('en', 'sc', 'tc', 'ja')
EVENTS = ('start', 'shutdown', 'resume', 'card', 'tick', 'body_tick')
MAX_VALUES, MAX_ROWS = 20, 13
# 15 native rows. Up to six modules fit directly. With overflow,
# keep five on the main page and link to a second page of up to 15.
MAX_ROOT_ROWS = 5 + 15
# The menu draws at most 62 characters in a row and 40 in a line of help.
ROW_CHARS, HELP_LINE = 62, 40
# FWEXT settings owned by other code, without the digit at the end.
RESERVED_FILES = {'FLMSIM', 'FLMREC', 'FXLUT', 'FXPHOTO', 'SLTCARD', 'SCSEL', 'PORT', 'PORTRAI', 'SQ', 'FACECFG', 'AFOPT', 'UISET', 'IMGRID', 'Z8SET', 'M2SND'}
OFF_ON = [{'en': 'Off', 'sc': '关闭', 'tc': '關閉', 'ja': 'OFF'}, {'en': 'On', 'sc': '开启', 'tc': '開啟', 'ja': 'ON'}]
ON_OFF = [{'en': 'On', 'sc': '开启', 'tc': '開啟', 'ja': 'ON'}, {'en': 'Off', 'sc': '关闭', 'tc': '關閉', 'ja': 'OFF'}]
STOCK_CUSTOM = [{'en': 'Stock', 'sc': '原厂', 'tc': '原廠', 'ja': '純正'}, {'en': 'Custom', 'sc': '自定义', 'tc': '自訂', 'ja': 'カスタム'}]
# IDs of the stock resource tables that nothing else uses.
TEXT_IDS, ICON_IDS = range(0x1F4B, 0x1F50), range(0x810E, 0x813A)
KEY_RE = re.compile(r'[a-z][a-z0-9_]*')
C_NAME_RE = re.compile(r'[A-Za-z_]\w*')


def is_c_name(value: object) -> bool:
    return isinstance(value, str) and bool(C_NAME_RE.fullmatch(value))


def file_stem(mid: str) -> str:
    """Logical settings keys and legacy inputs are <stem>0.CFG and <stem>1.CFG, with 8.3 names."""
    return mid.replace('-', '').upper()[:7]


def text(value: object) -> dict[str, str]:
    """A text is one string for all languages or an object with all four."""
    return dict.fromkeys(LANGUAGES, value) if isinstance(value, str) else value  # type: ignore[return-value]


def _is_text(value: object) -> bool:
    return isinstance(value, str) and bool(value) or isinstance(value, dict) and set(value) == set(LANGUAGES) \
        and all(isinstance(v, str) and v for v in value.values())


def _keys(entry: object, need: set[str], may: set[str] = frozenset()) -> bool:  # type: ignore[assignment]
    return isinstance(entry, dict) and need <= set(entry) <= need | may


def check(data: dict) -> list[str]:
    """Problems of the optional manifest entries config, menu, events, texts and icons."""
    problems: list[str] = []
    config, menu, events = data.get('config'), data.get('menu'), data.get('events', {})
    limits: dict[str, int] = {}
    if config is not None:
        if not _keys(config, {'magic', 'apply', 'values'}, {'session_only'}) or not isinstance(config['values'], list) \
                or not isinstance(config['magic'], str) or not re.fullmatch(r'[A-Z0-9]{4}', config['magic']) \
                or not is_c_name(config['apply']):
            return ['config needs a magic of 4 characters, the function apply and the list values']
        for v in config['values']:
            if not _keys(v, {'key', 'max'}) or not isinstance(v['key'], str) or not KEY_RE.fullmatch(v['key']) \
                    or type(v['max']) is not int or not 1 <= v['max'] <= 254:
                return ['a config value needs a key and max from 1 to 254']
            limits[v['key']] = v['max']
        if len(limits) != len(config['values']) or not 1 <= len(limits) <= MAX_VALUES:
            problems.append(f'config needs 1 to {MAX_VALUES} values with different keys')
        if type(config.get('session_only', False)) is not bool:
            problems.append('config.session_only must be a boolean')
        elif config.get('session_only') and next(iter(limits), None) != 'mode':
            problems.append('a session-only config needs mode as its first value')
    if isinstance(menu, dict) and 'rows' in menu:
        rows = menu['rows']
        if not isinstance(rows, list) or not 1 <= len(rows) <= MAX_ROWS:
            return [*problems, f'a menu page has 1 to {MAX_ROWS} rows']
        problems += _row_problems('menu', {k: v for k, v in menu.items() if k != 'rows'}, limits, page=True)
        for i, row in enumerate(rows, 1):
            if isinstance(row, dict) and 'rows' in row and 'key' not in row and 'choices' not in row:
                sub = row['rows']
                if not isinstance(sub, list) or not 1 <= len(sub) <= MAX_ROWS:
                    problems.append(f'row {i}: a sub-page has 1 to {MAX_ROWS} rows')
                    continue
                problems += _row_problems(f'row {i}', {k: v for k, v in row.items() if k != 'rows'}, limits, page=True)
                for j, srow in enumerate(sub, 1):
                    problems += _row_problems(f'row {i}.{j}', srow, limits)
            else:
                problems += _row_problems(f'row {i}', row, limits)
    elif menu is not None:
        problems += _row_problems('menu', menu, limits)
    if not isinstance(events, dict) or not set(events) <= set(EVENTS) or not all(map(is_c_name, events.values())):
        problems.append(f'events are {", ".join(EVENTS)}, each with one function')
    problems += [f'the text {n} needs a C name and a string or an object with {", ".join(LANGUAGES)}'
                 for n, t in data.get('texts', {}).items() if not is_c_name(n) or not _is_text(t)]
    problems += [f'the icon {n} needs a C name and a Python file' for n, f in data.get('icons', {}).items()
                 if not is_c_name(n) or not isinstance(f, str) or not f.endswith('.py')]
    return problems


def _row_problems(where: str, row: object, limits: dict[str, int], page: bool = False) -> list[str]:
    """`page`: the row opens a page. Without show it tells whether anything differs from stock."""
    if not (_keys(row, {'title', 'help'}, {'show'}) if page
            else _keys(row, {'title', 'help', 'key'}, {'choices'}) or _keys(row, {'title', 'help', 'show'})):
        return [f'{where} needs title, help and {"at most show" if page else "either key with choices or show"}']
    assert isinstance(row, dict)
    if not _is_text(row['title']) or not _is_text(row['help']):
        return [f'{where}: a text is a string or an object with {", ".join(LANGUAGES)}']
    problems = []
    longest = 31
    if 'key' in row:
        choices = row.get('choices', OFF_ON)
        if not isinstance(row['key'], str) or row['key'] not in limits:
            return [f'{where}: {row["key"]} is not a config value']
        if not isinstance(choices, list) or not all(map(_is_text, choices)) or len(choices) != limits[row['key']] + 1:
            return [f'{where}: {row["key"]} needs one text for each value from 0 to {limits[row["key"]]}']
        longest = max(len(t) for c in choices for t in text(c).values())
    elif not is_c_name(row.get('show', 'none')):
        problems.append(f'{where}: show must be a function')
    if max(map(len, text(row['title']).values())) + 2 + longest > ROW_CHARS:
        problems.append(f'{where}: the row is longer than {ROW_CHARS} characters')
    if any(len(line) > HELP_LINE for t in text(row['help']).values() for line in t.split('\n')):
        problems.append(f'{where}: a line of the help is longer than {HELP_LINE} characters')
    return problems


def check_all(manifests: dict[str, dict]) -> list[str]:
    """File names and identities must differ between all modules, not only between the selected ones."""
    problems, stems, magics, names = [], {n: 'the core' for n in RESERVED_FILES}, {}, {}
    for mid, m in manifests.items():
        for name in (*m.get('texts', {}), *m.get('icons', {})):
            if name in names:
                problems.append(f'{mid} and {names[name]} both name a text or icon {name}')
            names[name] = mid
        if 'config' not in m:
            continue
        for table, name in ((stems, file_stem(mid)), (magics, m['config']['magic'])):
            if name in table:
                problems.append(f'{mid} and {table[name]} both use the settings file {name}')
            table[name] = mid
    return problems


def _all_rows(menu: dict | None) -> list[dict]:
    if not menu:
        return []
    out = [menu]
    for r in menu.get('rows', ()):
        out.append(r)
        out.extend(r.get('rows', ()))
    return out


def functions(manifest: dict) -> list[str]:
    """The functions of a module that the generated tables call."""
    menu = manifest.get('menu')
    names = [manifest['config']['apply']] if 'config' in manifest else []
    names += [r['show'] for r in _all_rows(menu) if 'show' in r]
    return sorted({*names, *manifest.get('events', {}).values()})


def texts(manifest: dict) -> list[dict[str, str]]:
    rows = _all_rows(manifest.get('menu'))
    return [text(t) for r in rows for t in (r['title'], r['help'], *r.get('choices', ()))] + [text(t) for t in manifest.get('texts', {}).values()]


def make_icons(root: Path, modules: list[str], manifests: dict[str, dict], stock: bytes) -> dict[str, bytes]:
    """The PNG files of the selected modules. The function icon(name, stock) in the file that the manifest
    names draws them. It gets the stock MAIN, because a picture can contain a stock one. Such a picture must
    not be in the repository."""
    out = {}
    for mid in modules:
        for name, script in manifests[mid].get('icons', {}).items():
            path = root / 'modules' / mid / script
            code: dict = {'__name__': f'icons_{mid}', '__file__': str(path)}
            exec(compile(path.read_text(encoding='utf-8'), str(path), 'exec'), code)
            png = code['icon'](name, stock)
            if not isinstance(png, bytes) or png[:8] != b'\x89PNG\r\n\x1a\n':
                raise ValueError(f'module:{mid}: {script} did not return a PNG file for {name}')
            out[name] = png
    return out


def label_source(manifests: dict[str, dict]) -> str:
    """All texts in the form that the glyph audit of the menu reads."""
    rows = [*OFF_ON, *STOCK_CUSTOM, *(t for m in manifests.values() for t in texts(m))]
    return ''.join('LABEL4(' + ', '.join(json.dumps(t[n], ensure_ascii=False) for n in LANGUAGES) + ')\n' for t in rows)


def shown_characters(root: Path, manifests: dict[str, dict]) -> dict[str, str]:
    """The characters outside ASCII that the menus use in each language. The font needs all of them.

    In C, a text is four string literals in the order of LANGUAGES.
    """
    literal = r'u?"((?:[^"\\\n]|\\.)*)"'
    rows = [tuple(t[n] for n in LANGUAGES) for m in manifests.values() for t in texts(m)]
    for path in (p for top in ('core', 'modules') for p in (root / top).rglob('*') if p.suffix in ('.c', '.h', '.inc')):
        code = re.sub(r'/\*.*?\*/|//[^\n]*', '', path.read_text(encoding='utf-8'), flags=re.DOTALL)
        rows += re.findall(r'\s*,\s*'.join([literal] * 4), code)
    return {n: ''.join(sorted({c for row in rows for c in row[i] if ord(c) > 127})) for i, n in enumerate(LANGUAGES)}


def settings_flags(selected: dict[str, dict]) -> list[str]:
    """Only omit the session checks when every selected config is persistent."""
    if any(m.get('config', {}).get('session_only') for m in selected.values()):
        return []
    return ['-DZ8_ALL_CONFIGS_PERSIST=1']


def z8ui_shown_characters(root: Path, z8ui_repo: Path | None = None) -> dict[str, str]:
    """Non-ASCII characters used by Z8UI LVGL menu adapters and LiveView face overlays, per language.

    4-string-literal quads (pick_str4 / P0_LABEL4) map each slot to its own language.
    Single-language Simplified Chinese UTF-8 overlay literals (e.g. P0_F20_* / enroll HUD /
    face adapter) are checked against the zh-CN chain (Font[2] + Font[18] + cjk_ext_1/2),
    which z8_font_chain_init_stock() loads for every runtime UI language (en/sc/tc/ja).
    """
    literal = r'u?"((?:[^"\\\n]|\\.)*)"'
    quad_re = re.compile(r'\s*,\s*'.join([literal] * 4))
    single_re = re.compile(literal)
    buckets: dict[str, set[str]] = {n: set() for n in LANGUAGES}
    paths = [
        root / 'modules/face-priority/ui/z8_face_lvgl_adapter.c',
        root / 'modules/face-priority/ui/p0_ui_labels.h',
        root / 'modules/face-priority/ui/z8_enroll_hud_card.c',
    ]
    if z8ui_repo is not None:
        zr = Path(z8ui_repo).resolve()
        paths = [
            zr / 'adapter/z8ui_page_lvgl.c',
            zr / 'adapter/z8ui_face_lvgl.c',
            zr / 'adapter/z8ui_z8ext_bridge.c',
            *paths,
        ]
    for path in paths:
        if not path.is_file():
            continue
        code = re.sub(r'/\*.*?\*/|//[^\n]*', '', path.read_text(encoding='utf-8'), flags=re.DOTALL)
        for m in quad_re.finditer(code):
            for i, lang in enumerate(LANGUAGES):
                for ch in m.group(i + 1):
                    if ord(ch) > 127:
                        buckets[lang].add(ch)
        rest = quad_re.sub('', code)
        for m in single_re.finditer(rest):
            for ch in m.group(1):
                if ord(ch) > 127:
                    buckets['sc'].add(ch)
    return {n: ''.join(sorted(buckets[n])) for n in LANGUAGES}


def merge_shown_characters(*maps: dict[str, str]) -> dict[str, str]:
    """Union multiple per-language shown_characters maps without losing language separation."""
    return {
        n: ''.join(sorted({c for mp in maps for c in mp.get(n, '') if ord(c) > 127}))
        for n in LANGUAGES
    }


def audit_z8ui_glyphs(
    by_lang: dict[str, str],
    stock_cmaps: dict[str, set[int]],
    extra_cmap: set[int],
) -> dict[str, list[str]]:
    """Audit per-language Z8UI strings against each language's exact runtime font chain."""
    missing: dict[str, list[str]] = {}
    for lang in LANGUAGES:
        allowed = stock_cmaps[lang] | extra_cmap
        miss = sorted({c for c in by_lang.get(lang, '') if ord(c) > 127 and ord(c) not in allowed})
        if miss:
            missing[lang] = miss
    return missing


def generate_c(modules: list[str], manifests: dict[str, dict], icons: dict[str, bytes] | None = None,
               *, max_root_rows: int = MAX_ROOT_ROWS) -> str:
    """The tables of the selected modules, in their order. Modules with a menu come first."""
    own_texts = {n: t for m in modules for n, t in manifests[m].get('texts', {}).items()}
    own_icons = {n: (icons or {})[n] for m in modules for n in manifests[m].get('icons', {})}
    for kind, names, ids in (('texts', own_texts, TEXT_IDS), ('icons', own_icons, ICON_IDS)):
        if len(names) > len(ids):
            raise ValueError(f'The selected modules have {len(names)} {kind}, but only {len(ids)} IDs are free')
    chosen = [m for m in modules if 'menu' in manifests[m]] + [m for m in modules if 'config' in manifests[m] and 'menu' not in manifests[m]]
    menus = sum('menu' in manifests[m] for m in chosen)
    if menus > max_root_rows:
        raise ValueError(f'The main list has room for {max_root_rows} modules, but {menus} are selected: {", ".join(chosen[:menus])}')
    strings: dict[str, str] = {}
    out: list[str] = []

    def label(value: object) -> str:
        names = [strings.setdefault(t, f't{len(strings)}') for t in (text(value)[n] for n in LANGUAGES)]
        return '{' + ', '.join(names) + '}'

    def row(entry: dict, keys: list[str], page: bool = False, sub_rows: str = 'NULL', sub_count: int = 0) -> str:
        count, value, choices, toggle = 0, 0, 'NULL', 0
        if 'key' in entry or (page and 'show' not in entry and sub_count == 0):
            table = entry.get('choices', OFF_ON) if 'key' in entry else STOCK_CUSTOM
            choices = f'c{len(out)}'
            out.append(f'static const Z8Text {choices}[] = {{{", ".join(map(label, table))}}};')
            value, count = (keys.index(entry['key']), len(table)) if 'key' in entry else (255, 0)
            if 'key' in entry:
                toggle = 1 if table == OFF_ON else (2 if table == ON_OFF else 0)
        return f'{{{label(entry["title"])}, {label(entry["help"])}, {choices}, {entry.get("show", "NULL")}, {sub_rows}, {sub_count}, {value}, {count}, {toggle}}}'

    features, declared = [], []
    for mid in chosen:
        m = manifests[mid]
        config, menu = m.get('config'), m.get('menu')
        keys = [v['key'] for v in config['values']] if config else []
        shows = {r['show'] for r in _all_rows(menu) if 'show' in r}
        declared += [f'void {n}(const uint8_t *values, char out[Z8_FEATURE_TEXT]);' for n in sorted(shows)]
        rows, root = 'NULL', '{{NULL, NULL, NULL, NULL}, {NULL, NULL, NULL, NULL}, NULL, NULL, NULL, 0, 0, 0, 0}'
        page = menu.get('rows', []) if menu else []
        if page:
            entries = []
            for r in page:
                sub = r.get('rows', [])
                if sub:
                    sub_entries = [row(sr, keys) for sr in sub]
                    sub_name = f'r{len(out)}'
                    out.append(f'static const Z8FeatureRow {sub_name}[] = {{\n    ' + ',\n    '.join(sub_entries) + '\n};')
                    entries.append(row(r, keys, True, sub_name, len(sub)))
                else:
                    entries.append(row(r, keys))
            rows = f'r{len(out)}'
            out.append(f'static const Z8FeatureRow {rows}[] = {{\n    ' + ',\n    '.join(entries) + '\n};')
        if menu:
            root = row(menu, keys, bool(page))
        apply, magic, stem, limits = 'NULL', 0, '', '0'
        if config:
            apply, stem, limits = config['apply'], file_stem(mid), ', '.join(str(v['max']) for v in config['values'])
            if config.get('session_only'):
                stem = ''
            magic = int.from_bytes(config['magic'].encode(), 'little')
            declared.append(f'void {apply}(const uint8_t *values);')
        features.append(f'    /* {mid} */ {{{apply}, {root}, {rows}, {len(page)}, {magic:#x}u, "{stem}", {len(keys)}, {{{limits}}}}},\n')
    text_rows = [label(t) for t in own_texts.values()]
    media = [f'const uint32_t {n} = {at:#x}u;' for names, ids in ((own_texts, TEXT_IDS), (own_icons, ICON_IDS)) for n, at in zip(names, ids)]
    media += [f'static const uint8_t p{i}[] = {{{", ".join(map(str, png))}}};' for i, png in enumerate(own_icons.values())]
    events = [(e, manifests[m]['events'][e]) for m in modules for e in EVENTS if e in manifests[m].get('events', {})]
    declared += [f'void {h}(void);' for h in sorted({h for _, h in events})]
    return '\n'.join([
        '/* SPDX-License-Identifier: GPL-3.0-only */',
        '/* Generated by core/pipeline/features.py from the manifests of the selected modules. */',
        '#include "z8_features.h"', '#include <stddef.h>', '',
        *declared,
        *(f'static const uint16_t {name}[] = u{json.dumps(t, ensure_ascii=False)};' for t, name in strings.items()),
        *out, *media,
        'const Z8Feature z8_features[] = {', ''.join(features) + '    {0}\n};',
        f'const uint32_t z8_feature_count = {len(chosen)}, z8_feature_menus = {menus};',
        f'Z8FeatureState z8_feature_state[{len(chosen) + 1}];',
        'const Z8FeatureEvent z8_feature_events[] = {',
        *(f'    {{Z8_EVENT_{e.upper()}, {h}}},' for e, h in events), '    {0}\n};',
        f'const uint32_t z8_feature_event_count = {len(events)};',
        f'_Static_assert(Z8_TEXT_FIRST == {TEXT_IDS[0]:#x} && Z8_ICON_FIRST == {ICON_IDS[0]:#x}, "features.py and z8_features.h differ");',
        f'const Z8Text z8_feature_texts[] = {{{", ".join([*text_rows, "{0}"])}}};',
        f'const uint32_t z8_feature_text_count = {len(own_texts)};',
        f'const Z8FeatureIcon z8_feature_icons[] = {{{", ".join([*(f"{{p{i}, {len(png)}}}" for i, png in enumerate(own_icons.values())), "{0}"])}}};',
        f'const uint32_t z8_feature_icon_count = {len(own_icons)};', ''])
