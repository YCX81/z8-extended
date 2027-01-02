# SPDX-License-Identifier: GPL-3.0-only
"""Unit tests for --ui-backend scene|lvgl and --with-z8ui build switch."""
from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from core.pipeline.builder import check_paths_for_plan, validate_z8ui_checkout
from core.pipeline.registry import REPO_ROOT, build_plan


def _make_fake_z8ui(root: Path, *, major: int = 9, minor: int = 6, patch: int = 1,
                    view_bird: bool = True, omit: set[str] | None = None) -> Path:
    omit = omit or set()
    for sub in ('lvgl', 'port', 'draw_openvg', 'adapter', 'tests'):
        if sub not in omit:
            (root / sub).mkdir(parents=True, exist_ok=True)
    if 'lvgl' not in omit and 'lv_version.h' not in omit:
        ver_h = root / 'lvgl/include/lvgl/lv_version.h'
        ver_h.parent.mkdir(parents=True, exist_ok=True)
        ver_h.write_text(
            f'#define LVGL_VERSION_MAJOR {major}\n'
            f'#define LVGL_VERSION_MINOR {minor}\n'
            f'#define LVGL_VERSION_PATCH {patch}\n',
            encoding='utf-8',
        )
    if 'adapter' not in omit and 'z8ui_z8ext_bridge.c' not in omit:
        bridge_c = root / 'adapter/z8ui_z8ext_bridge.c'
        bridge_c.write_text(
            'int z8ui_view_is_config(unsigned v) { switch (v) { '
            + ('case VIEW_BIRD: ' if view_bird else '')
            + 'default: return 0; } }\n',
            encoding='utf-8',
        )
    return root


class UiBackendSwitchTests(unittest.TestCase):
    def test_default_plan_is_scene_and_lvgl_uses_feature_zone(self):
        from core.pipeline.resources import areas_for_plan, audit_areas
        p_scene = build_plan(profile='full')
        self.assertEqual(p_scene['ui_backend'], 'scene')
        self.assertFalse(p_scene['ui_direct_paint'])
        self.assertFalse(p_scene['ui_zone_placed'])
        self.assertFalse(any(b['name'] in ('z8ui_lvgl', 'z8_font') for b in p_scene['banks']))
        self.assertEqual(check_paths_for_plan(p_scene), [])

        for prof in ('full', 'core-no-lut', 'bird-only'):
            p_lvgl = build_plan(profile=prof, ui_backend='lvgl')
            self.assertEqual(p_lvgl['ui_backend'], 'lvgl')
            self.assertTrue(p_lvgl['ui_direct_paint'])
            self.assertTrue(p_lvgl['ui_zone_placed'])
            self.assertFalse(any(b['name'] in ('z8ui_lvgl', 'z8_font') for b in p_lvgl['banks']))
            self.assertTrue(any(b['name'] == 'feature_zone' for b in p_lvgl['banks']))
            self.assertEqual(audit_areas(areas_for_plan(p_lvgl)), [])

    def test_lvgl_coexists_with_nfp_and_wav(self):
        from core.pipeline.resources import areas_for_plan, audit_areas
        for prof in ('full', 'core-no-lut', 'bird-only'):
            plan = build_plan(profile=prof, ui_backend='lvgl', enable=['card-wav'], with_nfp=True)
            self.assertEqual(plan['ui_backend'], 'lvgl')
            self.assertTrue(plan['compat_nfp_enabled'])
            self.assertIn('card-wav', plan['enabled_modules'])
            self.assertTrue(plan['ui_zone_placed'])
            self.assertEqual(audit_areas(areas_for_plan(plan)), [])

    def test_lvgl_feature_tables_allow_more_than_four_manifest_menus(self):
        from core.pipeline import features, zone
        manifests = zone.load_manifests(REPO_ROOT)
        five = ['hs-rate', 'video-dual-card', 'dx-fx', 'gyroflow', 'dx-fx-sim']
        with self.assertRaises(ValueError):
            features.generate_c(five, manifests, max_root_rows=4)
        self.assertIn("z8_feature_menus = 5;", features.generate_c(five, manifests))
        src = features.generate_c(five, manifests, max_root_rows=20)
        self.assertIn('z8_feature_menus = 5;', src)

    def test_z8ui_per_language_glyph_extraction_and_audit(self):
        from core.pipeline import features
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            (root / 'core/ui').mkdir(parents=True)
            (root / 'modules/face-priority/ui').mkdir(parents=True)
            (root / 'z8ui/adapter').mkdir(parents=True)
            # 4-language quad in Z8UI bridge + single-language UTF-8 overlay in face adapter
            (root / 'z8ui/adapter/z8ui_z8ext_bridge.c').write_text(
                'pick_str4(lang, "EN", "简体", "繁體", "日本語");\n',
                encoding='utf-8',
            )
            (root / 'modules/face-priority/ui/z8_face_lvgl_adapter.c').write_text(
                'const char *s = "▶正面";\n',
                encoding='utf-8',
            )
            got = features.z8ui_shown_characters(root, root / 'z8ui')
            # Quads stay isolated per language
            self.assertIn('简', got['sc'])
            self.assertNotIn('简', got['tc'])
            self.assertIn('繁', got['tc'])
            self.assertNotIn('繁', got['ja'])
            self.assertIn('語', got['ja'])
            # Single-language SC overlay strings are required in sc (Font[2]+cjk_ext_1/2,
            # loaded by all 4 runtime z8_font chains without duplicating Font[2] glyphs into tc/ja)
            self.assertIn('▶', got['sc'])
            self.assertIn('正', got['sc'])
            self.assertNotIn('正', got['tc'])
            self.assertNotIn('正', got['ja'])

            # Per-language audit must reject a glyph present only in another language's stock font
            stock_cmaps = {
                'en': {ord('▶'), ord('正'), ord('面')},
                'sc': {ord('▶'), ord('正'), ord('面'), ord('简'), ord('体')},
                'tc': {ord('▶'), ord('正'), ord('面'), ord('繁')},  # deliberately missing '體'
                'ja': {ord('▶'), ord('正'), ord('面'), ord('日'), ord('本'), ord('語')},
            }
            miss = features.audit_z8ui_glyphs(got, stock_cmaps, set())
            self.assertEqual(miss, {'tc': ['體']})
            # Adding '體' to extra_cmap (cjk_ext_1/2) makes all 4 languages pass
            self.assertEqual(features.audit_z8ui_glyphs(got, stock_cmaps, {ord('體')}), {})

    def test_unknown_ui_backend_rejected(self):
        with self.assertRaises(ValueError):
            build_plan(profile='full', ui_backend='slint')

    def test_validate_z8ui_checkout(self):
        with tempfile.TemporaryDirectory() as td:
            base = Path(td)
            self.assertEqual(validate_z8ui_checkout(_make_fake_z8ui(base / 'ok')), [])
            errs_dir = validate_z8ui_checkout(_make_fake_z8ui(base / 'no_adp', omit={'adapter'}))
            self.assertTrue(any('adapter' in e for e in errs_dir), errs_dir)
            errs_ver = validate_z8ui_checkout(_make_fake_z8ui(base / 'bad_ver', major=9, minor=5, patch=0))
            self.assertTrue(any('9.6.1' in e for e in errs_ver), errs_ver)
            errs_bridge = validate_z8ui_checkout(_make_fake_z8ui(base / 'no_bridge', omit={'z8ui_z8ext_bridge.c'}))
            self.assertTrue(any('z8ui_z8ext_bridge.c' in e for e in errs_bridge), errs_bridge)
            errs_old = validate_z8ui_checkout(_make_fake_z8ui(base / 'old_z8ui', view_bird=False))
            self.assertTrue(any('VIEW_BIRD' in e and 'e26e6f2' in e for e in errs_old), errs_old)
            self.assertTrue(validate_z8ui_checkout(None))
            self.assertTrue(validate_z8ui_checkout(base / 'missing'))

    def test_cli_switch_validation_and_check_paths(self):
        r_def = subprocess.run(
            [sys.executable, '-B', str(REPO_ROOT / 'build.py'), '--plan'],
            capture_output=True, text=True, check=True,
        )
        self.assertEqual(json.loads(r_def.stdout)['ui_backend'], 'scene')

        r_need = subprocess.run(
            [sys.executable, '-B', str(REPO_ROOT / 'build.py'), '--ui-backend', 'lvgl', '--plan'],
            capture_output=True, text=True,
        )
        self.assertNotEqual(r_need.returncode, 0)

        with tempfile.TemporaryDirectory() as td:
            z8ui_dir = _make_fake_z8ui(Path(td) / 'Z8UI')
            r_mis = subprocess.run(
                [sys.executable, '-B', str(REPO_ROOT / 'build.py'), '--with-z8ui', str(z8ui_dir), '--plan'],
                capture_output=True, text=True,
            )
            self.assertNotEqual(r_mis.returncode, 0)

            r_ok = subprocess.run(
                [sys.executable, '-B', str(REPO_ROOT / 'build.py'),
                 '--ui-backend', 'lvgl', '--with-z8ui', str(z8ui_dir), '--check-paths'],
                capture_output=True, text=True, check=True,
            )
            payload = json.loads(r_ok.stdout)
            self.assertTrue(payload['ok'])
            self.assertEqual(payload['ui_backend'], 'lvgl')
            self.assertTrue(payload['ui_direct_paint'])

    def test_pages_def_conditional_filtering(self):
        from core.pipeline.builder import parse_pages_def, ui_page_sources
        from core.runtime.ext_menu.gen_ext_menu_tables import _parse_pages_def

        default_pages = ui_page_sources()
        self.assertIn('core/ui/root_page.c', default_pages)
        self.assertNotIn('core/ui/plugin_page.c', default_pages)

        with_plugins = ui_page_sources(frozenset({'Z8_UI_PLUGIN_MANAGER'}))
        self.assertIn('core/ui/plugin_page.c', with_plugins)

        sample = (
            'Z8UI_PAGE(A, 0, a, "a.c")\n'
            '#ifdef FOO\n'
            'Z8UI_PAGE(B, 1, b, "b.c")\n'
            '#else\n'
            'Z8UI_PAGE(C, 2, c, "c.c")\n'
            '#endif\n'
        )
        self.assertEqual(parse_pages_def(sample), ['a.c', 'c.c'])
        self.assertEqual(parse_pages_def(sample, frozenset({'FOO'})), ['a.c', 'b.c'])
        self.assertEqual(_parse_pages_def(sample), ['a.c', 'c.c'])
        self.assertEqual(_parse_pages_def(sample, frozenset({'FOO'})), ['a.c', 'b.c'])


if __name__ == '__main__':
    unittest.main()
