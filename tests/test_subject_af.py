# SPDX-License-Identifier: GPL-3.0-only
"""Unit tests for modules/subject-af, declarative RAM init PTR64, and Scheme A UI extensions."""
from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from arm64_asm import find_tool
from core.pipeline import features, zone
from core.pipeline.registry import REPO_ROOT, build_plan

SUBJECT_AF_DIR = REPO_ROOT / 'modules/subject-af'
MANIFEST = json.loads((SUBJECT_AF_DIR / 'module.json').read_text(encoding='utf-8'))


class RamInitPtr64Tests(unittest.TestCase):
    def test_ram_init_va_mapping(self):
        self.assertTrue(zone.is_ram_init_va(0xA029EB918))
        self.assertTrue(zone.is_ram_init_va(0xA029EB920))
        self.assertFalse(zone.is_ram_init_va(0xA02807FF8))
        self.assertFalse(zone.is_ram_init_va(0xA02AB5000))
        self.assertFalse(zone.is_ram_init_va(0x42AC0410))
        self.assertEqual(zone.ram_init_flash_va(0xA029EB918), 0x44E56918)
        self.assertEqual(zone.ram_init_flash_va(0xA029EB920), 0x44E56920)

    def test_manifest_hooks_translate_ram_init_to_flash_va(self):
        hooks = {h['handler']: h for h in zone.manifest_hooks({'subject-af': MANIFEST})}
        self.assertEqual(hooks['z8_saf_report_single']['va'], '0x44E56918')
        self.assertEqual(hooks['z8_saf_report_single']['bytes'], 8)
        self.assertEqual(hooks['z8_saf_report_dynamic']['va'], '0x44E56920')
        self.assertEqual(hooks['z8_saf_report_dynamic']['bytes'], 8)
        self.assertEqual(hooks['z8_saf_frame_single']['va'], '0x42AC0410')

    def test_rejects_invalid_ram_init_hooks(self):
        base = {'schema': zone.SCHEMA, 'id': 'subject-af', 'units': ['src/subject_af.c'], 'include': ['include'],
                'exports': [], 'hooks': []}
        bad_cases = [
            {'va': '0xA029EB918', 'stock': '1f2003d5', 'kind': 'B', 'handler': 'bad_b'},
            {'va': '0xA029EB91C', 'stock': 'e4f7e24000000000', 'kind': 'PTR64', 'handler': 'bad_align'},
            {'va': '0xA02807FF8', 'stock': 'e4f7e24000000000', 'kind': 'PTR64', 'handler': 'bad_lo'},
            {'va': '0xA02AB4FFC', 'stock': 'e4f7e24000000000', 'kind': 'PTR64', 'handler': 'bad_edge'},
            {'va': '0xA02AB5000', 'stock': 'e4f7e24000000000', 'kind': 'PTR64', 'handler': 'bad_hi'},
            {'va': '0xA029EB918', 'stock': 'e4f7e24000000000', 'kind': 'PTR64', 'handler': 'bad_before', 'before': 'other', 'why': 'x'},
        ]
        for hook in bad_cases:
            with self.subTest(hook=hook):
                probs = zone.check_manifest({**base, 'hooks': [hook]}, SUBJECT_AF_DIR)
                self.assertTrue(probs, f'Expected rejection for {hook}')
        # Exact upper aligned slot 0xA02AB4FF8..0xA02AB5000 is valid
        ok_edge = {'va': '0xA02AB4FF8', 'stock': 'e4f7e24000000000', 'kind': 'PTR64', 'handler': 'ok_edge'}
        self.assertEqual(zone.check_manifest({**base, 'hooks': [ok_edge]}, SUBJECT_AF_DIR), [])


class SchemeAUiGenerationTests(unittest.TestCase):
    def test_subject_af_manifest_and_generated_tables(self):
        self.assertEqual(zone.check_manifest(MANIFEST, SUBJECT_AF_DIR), [])
        self.assertEqual(features.check(MANIFEST), [])
        text = features.generate_c(['subject-af'], {'subject-af': MANIFEST})
        # Photo sub-page has 10 rows; Video sub-page has 7 rows; root has 3 rows.
        self.assertIn(', 10, 0, 0, 0}', text)
        self.assertIn(', 7, 0, 0, 0}', text)
        self.assertIn('z8_subject_af_apply', text)
        self.assertIn('z8_subject_af_tick', text)
        # OFF_ON toggles emit toggle=1; ON_OFF toggles emit toggle=2.
        self.assertIn(', 0, 2, 1},', text)   # enable (OFF_ON)
        self.assertIn(', 1, 2, 1},', text)   # photo_single (OFF_ON)
        self.assertIn(', 5, 2, 2},', text)   # photo_wide_s (ON_OFF)
        self.assertIn(', 11, 2, 1},', text)  # video_single (OFF_ON)
        self.assertIn(', 12, 2, 2},', text)  # video_wide_s (ON_OFF)

    def test_profiles_and_mutual_exclusion(self):
        for prof in ('full', 'core-no-lut', 'bird-only'):
            plan = build_plan(profile=prof)
            self.assertIn('subject-af', plan['enabled_modules'])
            self.assertIn('subject-af', plan['zone_modules'])
        no_saf = build_plan(profile='full', disable=['subject-af'])
        self.assertNotIn('subject-af', no_saf['enabled_modules'])


class HostCUnitTests(unittest.TestCase):
    def test_subject_af_host_c_asan_ubsan(self):
        clang = find_tool('clang')
        if not clang:
            self.skipTest('clang not found')
        with tempfile.TemporaryDirectory() as td:
            exe = Path(td) / 'test_subject_af_host'
            subprocess.run([
                clang, '-std=c11', '-O1', '-g', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                '-Wall', '-Wextra', '-Werror',
                f'-I{REPO_ROOT / "core/include"}',
                f'-I{SUBJECT_AF_DIR / "include"}',
                str(REPO_ROOT / 'tests/test_subject_af_host.c'),
                '-o', str(exe),
            ], check=True)
            out = subprocess.check_output([str(exe)], text=True)
            self.assertIn('ALL PASSED', out)

    def test_ext_menu_ui_scheme_a_subpage_and_on_off_toggle(self):
        clang = find_tool('clang')
        if not clang:
            self.skipTest('clang not found')
        tables_c = features.generate_c(['subject-af'], {'subject-af': MANIFEST})
        harness = r'''
#include <assert.h>
#include <stdio.h>
#define Z8_SUBJECT_AF_HOST_TEST 1
#include "z8_features.h"
#include "subject_af_fw.h"
uint32_t z8_saf_host_dyn_size(void) { return 0u; }
void z8_saf_stock_effective_changed(uint32_t c, const uint32_t *ids, uint32_t a) { (void)c; (void)ids; (void)a; }
void z8_saf_stock_settings_changed(uint32_t c, const uint32_t *ids) { (void)c; (void)ids; }
#include "ext_menu_ui.c"
#include "features_card.h"
#include "z8_features.c"
#include "subject_af_tables.c"
#include "subject_af.c"
const ExtMenuDescriptor v71nf_ext_child_desc;
int sq_native_lookup_text(int32_t l, uint32_t id, const uint16_t **t, uint32_t *b) { (void)l; (void)id; (void)t; (void)b; return 0; }
int z8_sq_is_enabled(void) { return 1; }
const Z8SqG2BtnInfo *z8_sq_g2_btn_info(uint32_t g) { (void)g; return NULL; }
uint32_t z8_nf_ptp_status_ui(uint32_t *e) { (void)e; return 0; }
int main(void) {
    z8_features_load();
    ExtSnapshot snap = {0};
    ExtUiCtx u = {0};
    WBuf b;
    u.view = VIEW_FEATURE;
    u.feature = 0u;
    u.feature_sub = 0u;
    /* Main page: row 1 = Enable (OFF_ON -> toggle=1 when 0), row 2 = Photo (arrow=1), row 3 = Video (arrow=1) */
    format_row(&u, &snap, 1u, EXT_LANG_EN, &b);
    assert(b.toggle == 1u && b.arrow == 0u);
    format_row(&u, &snap, 2u, EXT_LANG_EN, &b);
    assert(b.arrow == 1u && b.toggle == 0u);
    format_row(&u, &snap, 3u, EXT_LANG_EN, &b);
    assert(b.arrow == 1u && b.toggle == 0u);
    assert(view_title(&u) == &z8_features[0].root.title);

    /* Parent focus saved on VIEW_FEATURE must survive sub-page position saves,
     * while sub-page focus uses feature_sub_pos for VIEW_OPTIONS return. */
    assert(position_slot(&u) == &u.positions[VIEW_FEATURE]);
    u.positions[VIEW_FEATURE].row = 1u;
    /* Enter Photo sub-page (feature_sub = 2): 10 rows */
    u.feature_sub = 2u;
    assert(position_slot(&u) == &u.feature_sub_pos);
    position_slot(&u)->row = 6u;
    position_slot(&u)->scroll = 2u;
    assert(u.positions[VIEW_FEATURE].row == 1u);
    assert(u.feature_sub_pos.row == 6u && u.feature_sub_pos.scroll == 2u);
    uint32_t pcnt = 0u;
    const Z8FeatureRow *prows = feature_rows(0u, 2u, &pcnt);
    assert(pcnt == 10u && prows != NULL);
    assert(view_title(&u) == &z8_features[0].rows[1].title);
    /* Row 1 = Single-point (OFF_ON, val=0 -> Off -> toggle=1) */
    format_row(&u, &snap, 1u, EXT_LANG_EN, &b);
    assert(b.toggle == 1u);
    /* Row 5 = Wide-area (S) (ON_OFF, val=0 -> On -> toggle=2!) */
    format_row(&u, &snap, 5u, EXT_LANG_EN, &b);
    assert(b.toggle == 2u);
    /* Press Row 5 -> val=1 -> Off -> toggle=1! */
    z8_features_press(0u, &prows[4]);
    format_row(&u, &snap, 5u, EXT_LANG_EN, &b);
    assert(b.toggle == 1u);
    /* Sub-page help resolves to sub-page row help */
    assert(help_for_feature_row(0u, 2u, 1u) == &prows[0].help);
    assert(help_for_feature_row(0u, 2u, 5u) == &prows[4].help);

    /* Enter Video sub-page (feature_sub = 3): 7 rows */
    u.feature_sub = 3u;
    uint32_t vcnt = 0u;
    const Z8FeatureRow *vrows = feature_rows(0u, 3u, &vcnt);
    assert(vcnt == 7u && vrows != NULL);
    format_row(&u, &snap, 1u, EXT_LANG_EN, &b);
    assert(b.toggle == 1u); /* Video Single-point default Off */
    format_row(&u, &snap, 6u, EXT_LANG_EN, &b);
    assert(b.toggle == 2u); /* Video Subject-tracking default On */
    puts("SCHEME_A_UI_OK");
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as td:
            tdp = Path(td)
            (tdp / 'subject_af_tables.c').write_text(tables_c, encoding='utf-8')
            (tdp / 'harness.c').write_text(harness, encoding='utf-8')
            exe = tdp / 'ui_scheme_a'
            gc_sections = ['-Wl,-dead_strip'] if sys.platform == 'darwin' else ['-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections']
            subprocess.run([
                clang, '-std=c11', '-O1', '-g', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                '-Wall', '-Wextra', '-Wno-unused-function', '-Wno-unused-parameter',
                '-Dsection(x)=unused', *gc_sections,
                f'-I{tdp}',
                f'-I{REPO_ROOT / "core/include"}',
                f'-I{REPO_ROOT / "core/display/include"}',
                f'-I{REPO_ROOT / "core/layer0"}',
                f'-I{REPO_ROOT / "core/runtime/ext_menu"}',
                f'-I{REPO_ROOT / "core/runtime/features"}',
                f'-I{REPO_ROOT / "core/ui"}',
                f'-I{REPO_ROOT / "modules/live-photo/src/ui"}',
                f'-I{REPO_ROOT / "modules/filmsim-hdf/src/include"}',
                f'-I{REPO_ROOT / "modules/c64-slots/src"}',
                f'-I{REPO_ROOT / "modules/sq-video/src"}',
                f'-I{REPO_ROOT / "modules/ai-af"}',
                f'-I{REPO_ROOT / "modules/ai-af/include"}',
                f'-I{REPO_ROOT / "modules/face-priority"}',
                f'-I{REPO_ROOT / "modules/face-priority/include"}',
                f'-I{REPO_ROOT / "modules/face-priority/integration"}',
                f'-I{REPO_ROOT / "modules/face-priority/reid_engine"}',
                f'-I{REPO_ROOT / "modules/face-priority/ui"}',
                f'-I{REPO_ROOT / "modules/subject-af/include"}',
                f'-I{REPO_ROOT / "modules/subject-af/src"}',
                f'-I{REPO_ROOT / "tests"}',
                str(tdp / 'harness.c'),
                '-o', str(exe),
            ], check=True)
            out = subprocess.check_output([str(exe)], text=True)
            self.assertIn('SCHEME_A_UI_OK', out)

    def test_bird_menu_retired_area_rows(self):
        clang = find_tool('clang')
        if not clang:
            self.skipTest('clang not found')
        harness = r'''
#include <assert.h>
#include <stdio.h>
#include "z8_bird_af.h"
#include "z8_features.h"
int main(void) {
    struct z8_bird_options o = {0};
    assert(Z8_BIRD_ROWS == 9u);
    assert(sizeof(o) == 70u);
    assert(!z8_bird_key_there(Z8_BIRD_KEY_SINGLE));
    assert(!z8_bird_key_there(Z8_BIRD_KEY_DYNAMIC));
    assert(z8_bird_key_there(Z8_BIRD_KEY_3D));
    /* Row 4 is now 3D-tracking (default ON), toggling Z8_BIRD_3D_OFF cleanly. */
    assert(z8_bird_menu_switch(&o, 4u) == 1);
    z8_bird_menu_press(&o, 4u);
    assert(z8_bird_menu_switch(&o, 4u) == 0);
    assert(o.switches == Z8_BIRD_3D_OFF);
    puts("BIRD_MENU_RETIRED_OK");
    return 0;
}
'''
        with tempfile.TemporaryDirectory() as td:
            tdp = Path(td)
            (tdp / 'harness.c').write_text(harness, encoding='utf-8')
            exe = tdp / 'bird_menu_saf'
            subprocess.run([
                clang, '-std=c11', '-O1', '-g', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                '-Wall', '-Wextra', '-Werror',
                f'-I{REPO_ROOT / "core/include"}',
                str(REPO_ROOT / 'modules/bird-af/bird_menu.c'),
                str(tdp / 'harness.c'),
                '-o', str(exe),
            ], check=True)
            out = subprocess.check_output([str(exe)], text=True)
            self.assertIn('BIRD_MENU_RETIRED_OK', out)


if __name__ == '__main__':
    unittest.main()
