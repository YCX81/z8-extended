#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Compile and execute pure-C Host ASan+UBSan unit tests across core/ and modules/.
# Requires clang (firmware sources use Clang's __attribute__((minsize))).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CC="${CC:-clang}"
TMPDIR_TESTS="$(mktemp -d)"
trap 'rm -rf "$TMPDIR_TESTS"' EXIT

ASAN_FLAGS=(
  -std=c11 -D_POSIX_C_SOURCE=200809L -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
  -Wall -Wextra -Wno-unused-function -Wno-unused-parameter
)
DARWIN_SEC_FLAG=()
GC_LD_FLAGS=(-ffunction-sections -fdata-sections -Wl,--gc-sections)
if [[ "$(uname -s)" == "Darwin" ]]; then
  DARWIN_SEC_FLAG=("-Dsection(x)=unused")
  GC_LD_FLAGS=(-Wl,-dead_strip)
fi

echo "Host ASan+UBSan: shared settings snapshots on card and internal FWEXT"
for store in settings_store settings_internal; do
  "$CC" "${ASAN_FLAGS[@]}" -fno-sanitize-recover=all -I"$ROOT/core/include" \
    "$ROOT/tests/test_${store}.c" -lz -o "$TMPDIR_TESTS/$store"
  "$TMPDIR_TESTS/$store"
done

echo "Host ASan+UBSan: internal FWEXT import and recovery"
"$CC" "${ASAN_FLAGS[@]}" -fno-sanitize-recover=all -I"$ROOT/core/include" \
  "$ROOT/tests/test_fwext_store.c" -lz -o "$TMPDIR_TESTS/fwext"
"$TMPDIR_TESTS/fwext"
"$CC" "${ASAN_FLAGS[@]}" -fno-sanitize-recover=all -DFWEXT_INSPECT_ONLY -I"$ROOT/core/include" \
  "$ROOT/tests/test_fwext_store.c" -lz -o "$TMPDIR_TESTS/fwext-inspect"
"$TMPDIR_TESTS/fwext-inspect"
bash "$ROOT/tests/ui/menu.sh" fwext

echo "Host ASan+UBSan: standalone Pose 18 B1 and L4 mailbox"
"$CC" "${ASAN_FLAGS[@]}" -DZ8_AF_B1_HOST_TEST=1 -DZ8_POSE18_HOST_TEST=1 \
  -DZ8_WITH_POSE18=1 -DZ8_NO_AI_AF=1 -DZ8_NO_FACE_PRIORITY=1 \
  -I"$ROOT/core/include" -I"$ROOT/modules/ai-af" -I"$ROOT/modules/ai-af/include" \
  -I"$ROOT/modules/face-priority/include" -I"$ROOT/modules/pose18/include" -I"$ROOT/modules/pose18/src" \
  "$ROOT/tests/test_af_pose_only_host.c" "$ROOT/modules/ai-af/z8_hook_b1_af_roi.c" \
  "$ROOT/modules/pose18/src/z8_pose18_decode.c" \
  "$ROOT/modules/pose18/src/z8_pose18_pupil.c" \
  "$ROOT/modules/pose18/src/z8_pose18_stick.c" \
  -o "$TMPDIR_TESTS/test_af_pose_only"
"$TMPDIR_TESTS/test_af_pose_only"

echo "Host ASan+UBSan: AF model selection without optional providers"
for af_mode in ai bird face pose; do
  af_flags=(-DZ8_AF_RUNTIME=1 -DZ8_AI_HUB_HOST_TEST=1 -DV71R7_HOST_TEST=1)
  if [[ "$af_mode" != ai ]]; then af_flags+=(-DZ8_NO_AI_AF=1); fi
  if [[ "$af_mode" != face ]]; then af_flags+=(-DZ8_NO_FACE_PRIORITY=1); fi
  if [[ "$af_mode" == bird ]]; then af_flags+=(-DZ8_WITH_BIRD_AF=1); fi
  "$CC" "${ASAN_FLAGS[@]}" "${af_flags[@]}" "${GC_LD_FLAGS[@]}" \
    -I"$ROOT/core/include" -I"$ROOT/modules/ai-af" -I"$ROOT/modules/ai-af/include" \
    -I"$ROOT/modules/face-priority/include" -I"$ROOT/modules/face-priority/ui" \
    "$ROOT/tests/test_af_loader_selection.c" "$ROOT/modules/ai-af/z8_ai_async_loader.c" \
    -o "$TMPDIR_TESTS/test_af_loader_$af_mode"
  "$TMPDIR_TESTS/test_af_loader_$af_mode"
done

echo "Host ASan+UBSan: playback, settings and key handling without Face Priority"
for af_mode in enabled disabled; do
  af_flags=(-DV71R7_HOST_TEST=1 -DZ8_NO_FACE_PRIORITY=1)
  if [[ "$af_mode" == disabled ]]; then
    af_flags+=(-DZ8_NO_AI_AF=1)
  fi
  "$CC" "${ASAN_FLAGS[@]}" "${af_flags[@]}" \
    -I"$ROOT/core/include" -I"$ROOT/core/display/include" -I"$ROOT/core/layer0" \
    -I"$ROOT/core/runtime/ext_menu" -I"$ROOT/modules/ai-af" -I"$ROOT/modules/ai-af/include" \
    -I"$ROOT/modules/face-priority/include" -I"$ROOT/modules/face-priority/ui" \
    -I"$ROOT/modules/c64-slots/src" -I"$ROOT/modules/sq-video/src" \
    -I"$ROOT/modules/filmsim-hdf/src/include" -I"$ROOT/modules/live-photo/src/ui" \
    "$ROOT/tests/test_af_absent_host.c" "$ROOT/core/runtime/af_absent.c" \
    "$ROOT/core/runtime/ext_menu/ext_cfg.c" -o "$TMPDIR_TESTS/test_af_absent_$af_mode"
  "$TMPDIR_TESTS/test_af_absent_$af_mode"
done

echo "Host ASan+UBSan: photo DCF, shared primitives and stale effects with Live and FilmSim disabled"
"$CC" "${ASAN_FLAGS[@]}" "${DARWIN_SEC_FLAG[@]}" "${GC_LD_FLAGS[@]}" \
  -DV71R7_HOST_TEST=1 -DZ8_NO_LIVE_PHOTO=1 -DZ8_NO_FILMSIM_HDF=1 -DZ8_PHOTO_PIPELINE=1 \
  -I"$ROOT/modules/live-photo/src/capture" -I"$ROOT/modules/live-photo/src/codec" \
  -I"$ROOT/modules/filmsim-hdf/src/include" -I"$ROOT/modules/filmsim-hdf/src/pipeline" \
  -I"$ROOT/modules/filmsim-hdf/src/hdf" -I"$ROOT/modules/filmsim-hdf/src/zf_grain" \
  "$ROOT/tests/test_photo_service_host.c" "$ROOT/core/runtime/photo/z8_filmsim_pipeline.c" \
  "$ROOT/core/runtime/photo/photo_crc.c" "$ROOT/core/runtime/photo/photo_copy.c" \
  -o "$TMPDIR_TESTS/test_photo_service"
"$TMPDIR_TESTS/test_photo_service"

echo "Host ASan+UBSan: shared DCF observer and omitted FilmSim / S&Q services"
"$CC" "${ASAN_FLAGS[@]}" -DV71R7_HOST_TEST=1 -DZ8_NO_FACE_PRIORITY=1 \
  -I"$ROOT/core/include" -I"$ROOT/modules/sq-video/src" \
  -I"$ROOT/modules/filmsim-hdf/src/runtime" -I"$ROOT/modules/filmsim-hdf/src/include" \
  "$ROOT/tests/test_media_absent_host.c" "$ROOT/core/runtime/media/no_sq.c" \
  "$ROOT/core/runtime/media/no_filmsim.c" -o "$TMPDIR_TESTS/test_media_absent"
"$TMPDIR_TESTS/test_media_absent"

echo "Host ASan+UBSan: card directory and model group selection"
"$CC" "${ASAN_FLAGS[@]}" ${DARWIN_SEC_FLAG[@]+"${DARWIN_SEC_FLAG[@]}"} \
  "$ROOT/tests/test_cardslot_paths.c" -o "$TMPDIR_TESTS/test_cardslot_paths"
"$TMPDIR_TESTS/test_cardslot_paths"

echo "Host ASan+UBSan: landscape shooting i-menu"
"$CC" "${ASAN_FLAGS[@]}" -I"$ROOT/core/include" -fno-sanitize-recover=all \
  -DV71R7_HOST_TEST "$ROOT/core/runtime/features/z8_body.c" \
  "$ROOT/tests/test_imenu_rows_host.c" "$ROOT/core/runtime/features/z8_imenu.c" -o "$TMPDIR_TESTS/test_imenu_rows_host"
"$TMPDIR_TESTS/test_imenu_rows_host"

echo "Host ASan+UBSan: landscape S&Q badge clearance"
"$CC" "${ASAN_FLAGS[@]}" -I"$ROOT/modules/live-photo/src/ui" \
  "$ROOT/tests/test_sq_layout.c" -o "$TMPDIR_TESTS/test_sq_layout"
"$TMPDIR_TESTS/test_sq_layout"

echo "Host ASan+UBSan: dormant FilmSim config snapshot preservation (ext_cfg.c)"
"$CC" "${ASAN_FLAGS[@]}" ${DARWIN_SEC_FLAG[@]+"${DARWIN_SEC_FLAG[@]}"} -DV71R7_HOST_TEST=1 \
  -I"$ROOT/core/include" \
  -I"$ROOT/core/display/include" \
  -I"$ROOT/core/layer0" \
  -I"$ROOT/core/runtime/ext_menu" \
  -I"$ROOT/modules/c64-slots/src" \
  -I"$ROOT/modules/sq-video/src" \
  -I"$ROOT/modules/filmsim-hdf/src/include" \
  -I"$ROOT/modules/live-photo/src/ui" \
  -I"$ROOT/modules/face-priority/include" \
  -I"$ROOT/modules/face-priority/ui" \
  "$ROOT/tests/test_filmsim_dormant_cfg_host.c" \
  "$ROOT/core/runtime/ext_menu/ext_cfg.c" \
  -o "$TMPDIR_TESTS/test_filmsim_dormant_cfg_host"
"$TMPDIR_TESTS/test_filmsim_dormant_cfg_host"

echo "Host ASan+UBSan: S&Q playback reorder group fix (Hook 22 + Hook 19)"
"$CC" "${ASAN_FLAGS[@]}" ${DARWIN_SEC_FLAG[@]+"${DARWIN_SEC_FLAG[@]}"} -DV71R7_HOST_TEST=1 \
  -I"$ROOT/core/include" \
  -I"$ROOT/core/display/include" \
  -I"$ROOT/core/layer0" \
  -I"$ROOT/core/runtime/ext_menu" \
  -I"$ROOT/modules/c64-slots/src" \
  -I"$ROOT/modules/sq-video/src" \
  -I"$ROOT/modules/filmsim-hdf/src/include" \
  -I"$ROOT/modules/live-photo/src/ui" \
  -I"$ROOT/modules/face-priority/include" \
  -I"$ROOT/modules/face-priority/ui" \
  "$ROOT/tests/test_sq_pb_group_host.c" "$ROOT/core/runtime/features/z8_imenu.c" \
  "$ROOT/modules/sq-video/src/sq_engine.c" \
  "$ROOT/core/runtime/ext_menu/ext_cfg.c" \
  -o "$TMPDIR_TESTS/test_sq_pb_group_host"
"$TMPDIR_TESTS/test_sq_pb_group_host"

echo "Host ASan+UBSan: Video i-Menu rear touchscreen S&Q switch (Hook 23: 0x4048B2BC)"
"$CC" "${ASAN_FLAGS[@]}" ${DARWIN_SEC_FLAG[@]+"${DARWIN_SEC_FLAG[@]}"} -DV71R7_HOST_TEST=1 \
  -I"$ROOT/core/include" \
  -I"$ROOT/core/display/include" \
  -I"$ROOT/core/layer0" \
  -I"$ROOT/core/runtime/ext_menu" \
  -I"$ROOT/modules/c64-slots/src" \
  -I"$ROOT/modules/sq-video/src" \
  -I"$ROOT/modules/filmsim-hdf/src/include" \
  -I"$ROOT/modules/live-photo/src/ui" \
  -I"$ROOT/modules/face-priority/include" \
  -I"$ROOT/modules/face-priority/ui" \
  "$ROOT/tests/test_sq_imenu_touch_host.c" "$ROOT/core/runtime/features/z8_imenu.c" \
  "$ROOT/modules/sq-video/src/sq_engine.c" \
  "$ROOT/core/runtime/ext_menu/ext_cfg.c" \
  -o "$TMPDIR_TESTS/test_sq_imenu_touch_host"
"$TMPDIR_TESTS/test_sq_imenu_touch_host"

echo "Host ASan+UBSan: Nikon MakerNote Tag 0x006B Film Grain metadata (photo_hooks.c)"
"$CC" "${ASAN_FLAGS[@]}" ${DARWIN_SEC_FLAG[@]+"${DARWIN_SEC_FLAG[@]}"} -DFILMSIM_HOST_TEST=1 \
  -I"$ROOT/core/include" \
  -I"$ROOT/core/layer0" \
  -I"$ROOT/modules/filmsim-hdf/src/include" \
  -I"$ROOT/modules/filmsim-hdf/src/photo" \
  -I"$ROOT/modules/filmsim-hdf/src/runtime" \
  -I"$ROOT/modules/filmsim-hdf/src/pipeline" \
  -I"$ROOT/modules/filmsim-hdf/src/hdf" \
  -I"$ROOT/modules/filmsim-hdf/src/zf_grain" \
  -I"$ROOT/modules/filmsim-hdf/src/xm6" \
  -I"$ROOT/core/runtime/lut" \
  -I"$ROOT/modules/live-photo/src" \
  "$ROOT/tests/test_mn_film_grain_host.c" \
  "$ROOT/core/runtime/photo/photo_hooks.c" \
  -o "$TMPDIR_TESTS/test_mn_film_grain_host"
"$TMPDIR_TESTS/test_mn_film_grain_host"

HDF_ROOT="$ROOT/modules/filmsim-hdf"
for mode in 0 1; do
  extra=()
  if [ "$mode" = 1 ]; then extra=(-DHDF_SCALAR); fi
  "$CC" "${ASAN_FLAGS[@]}" ${extra[@]+"${extra[@]}"} \
    -I"$HDF_ROOT/src/hdf" -I"$HDF_ROOT/xm6_src/tests" \
    "$ROOT/tests/test_hdf_reference.c" "$HDF_ROOT/src/hdf/z8_hdf.c" \
    "$HDF_ROOT/src/hdf/z8_hdf_kernels.c" -o "$TMPDIR_TESTS/test_hdf_reference"
  "$TMPDIR_TESTS/test_hdf_reference"
done

echo "[1/9] Host ASan+UBSan: modules/lut-3d/stub + core/layer0 symbol contract (--disable lut-3d)"
"$CC" "${ASAN_FLAGS[@]}" -DV71R7_HOST_TEST=1 \
  -I"$ROOT/core/include" \
  -I"$ROOT/core/layer0" \
  -I"$ROOT/core/runtime/lut" \
  "$ROOT/tests/test_lut_stub_host.c" \
  "$ROOT/modules/lut-3d/stub/lut_stub.c" \
  "$ROOT/core/layer0/neon_sentinel.c" \
  "$ROOT/core/layer0/photo_flight.c" \
  "$ROOT/core/layer0/smp.c" \
  -lpthread -lm -o "$TMPDIR_TESTS/test_lut_stub_host"
"$TMPDIR_TESTS/test_lut_stub_host"

# Also compile layer0_provider.c & lut_stub.c as objects and prove 0 unresolved LUT/copy symbols
"$CC" -std=c11 -O2 -c -DV71R7_HOST_TEST=1 \
  -I"$ROOT/core/include" -I"$ROOT/core/layer0" -I"$ROOT/core/runtime/lut" \
  "$ROOT/core/layer0/layer0_provider.c" -o "$TMPDIR_TESTS/layer0_provider.o"
"$CC" -std=c11 -O2 -c -DV71R7_HOST_TEST=1 \
  -I"$ROOT/core/include" -I"$ROOT/core/layer0" -I"$ROOT/core/runtime/lut" \
  "$ROOT/modules/lut-3d/stub/lut_stub.c" -o "$TMPDIR_TESTS/lut_stub.o"
python3 - "$TMPDIR_TESTS/layer0_provider.o" "$TMPDIR_TESTS/lut_stub.o" <<'PY'
import subprocess, sys
l0_undef = {s.lstrip('_') for s in subprocess.check_output(['nm', '-u', sys.argv[1]], text=True).split()}
stub_def = {line.split()[-1].lstrip('_') for line in subprocess.check_output(['nm', '-g', '--defined-only', sys.argv[2]], text=True).splitlines() if line.strip()}
lut_needed = {s for s in l0_undef if s.startswith(('v71r7_lut_', 'v71r7_copy_plane_', 'v71r7_photo_menu_'))}
missing = sorted(lut_needed - stub_def)
assert not missing, f'lut_stub.c missing symbols needed by layer0_provider.c: {missing}'
print(f'PASS: lut_stub.o resolves all {len(lut_needed)} LUT/copy symbols required by layer0_provider.o ({sorted(lut_needed)})')
PY

echo "[2/9] Host ASan+UBSan: modules/usb-diag read-only PTP security boundaries & default-off stub contract"
"$CC" "${ASAN_FLAGS[@]}" -DV71R7_HOST_TEST=1 \
  -I"$ROOT/core/include" \
  -I"$ROOT/core/display/include" \
  -I"$ROOT/modules/live-photo/src/ui" \
  -I"$ROOT/modules/usb-diag/el1" \
  "$ROOT/modules/usb-diag/el1/test_nf_ptp_host.c" \
  "$ROOT/modules/usb-diag/el1/z8_nf_ptp.c" \
  -o "$TMPDIR_TESTS/test_nf_ptp_host"
"$TMPDIR_TESTS/test_nf_ptp_host"

"$CC" -std=c11 -O2 -Wall -Wextra -Werror -c \
  "$ROOT/modules/usb-diag/stub/usb_diag_stub.c" -o "$TMPDIR_TESTS/usb_diag_stub.o"
python3 - "$TMPDIR_TESTS/usb_diag_stub.o" <<'PY'
import subprocess, sys
stub_def = {line.split()[-1].lstrip('_') for line in subprocess.check_output(['nm', '-g', '--defined-only', sys.argv[1]], text=True).splitlines() if line.strip()}
req = {'z8_nf_ptp_active', 'z8_nf_ptp_poll', 'z8_nf_ptp_quiesce', 'z8_nf_ptp_status_ui'}
missing = sorted(req - stub_def)
assert not missing, f'usb_diag_stub.c missing symbols: {missing}'
print(f'PASS: usb_diag_stub.o resolves all {len(req)} default-off PTP symbols ({sorted(req)})')
PY

"$CC" -std=c11 -O2 -Wall -Wextra -Werror -ffreestanding -c -I"$ROOT/core/include" \
  "$ROOT/modules/bird-af/stub/bird_af_stub.c" -o "$TMPDIR_TESTS/bird_af_stub.o"
python3 - "$TMPDIR_TESTS/bird_af_stub.o" <<'PY'
import subprocess, sys
stub_def = {line.split()[-1].lstrip('_') for line in subprocess.check_output(['nm', '-g', '--defined-only', sys.argv[1]], text=True).splitlines() if line.strip()}
req = {'z8_bird_af_on', 'z8_bird_af_packet', 'z8_bird_af_set', 'z8_bird_af_turn'}
missing = sorted(req - stub_def)
assert not missing, f'bird_af_stub.c missing symbols: {missing}'
print(f'PASS: bird_af_stub.o resolves all {len(req)} bird symbols ({sorted(req)})')
PY

echo "[3/9] Host ASan+UBSan: modules/lut-3d Photo Menu Row 47 (Page 0x5D6)"
"$CC" "${ASAN_FLAGS[@]}" -DV71R7_HOST_TEST=1 \
  -I"$ROOT/core/include" \
  -I"$ROOT/core/layer0" \
  -I"$ROOT/core/runtime/lut" \
  -I"$ROOT/modules/lut-3d/lut_menu" \
  "$ROOT/core/runtime/lut/photo_catalog.c" \
  "$ROOT/core/runtime/lut/photo_journal.c" \
  "$ROOT/modules/lut-3d/lut_menu/photo_ui.c" \
  "$ROOT/core/runtime/lut/photo_text.c" \
  "$ROOT/core/runtime/lut/photo_worker.c" \
  "$ROOT/modules/lut-3d/lut_menu/photo_menu_ro_tables.c" \
  "$ROOT/modules/lut-3d/lut_menu/test_photo_menu_host.c" \
  -o "$TMPDIR_TESTS/test_photo_menu_host"
"$TMPDIR_TESTS/test_photo_menu_host"

echo "[4/9] Host ASan+UBSan: modules/filmsim-hdf (CEVA-XM6 Bridge + 3-Style HDF + Zf Grain + Auto Review)"
CC="$CC" bash "$ROOT/modules/filmsim-hdf/tests/run_xm6_bridge_test.sh"
"$CC" "${ASAN_FLAGS[@]}" -pthread -DFILMSIM_HOST_TEST=1 \
  -I"$ROOT/modules/filmsim-hdf/src/include" \
  -I"$ROOT/modules/filmsim-hdf/src/photo" \
  -I"$ROOT/modules/filmsim-hdf/src/runtime" \
  -I"$ROOT/modules/filmsim-hdf/src/pipeline" \
  -I"$ROOT/modules/filmsim-hdf/src/hdf" \
  -I"$ROOT/modules/filmsim-hdf/src/zf_grain" \
  -I"$ROOT/modules/filmsim-hdf/src/xm6" \
  -I"$ROOT/core/include" \
  -I"$ROOT/core/layer0" \
  -I"$ROOT/core/runtime/lut" \
  -I"$ROOT/modules/live-photo/src" \
  "$ROOT/modules/filmsim-hdf/tests/test_review_scaler_host.c" \
  "$ROOT/core/runtime/photo/z8_native_filmsim_photo.c" \
  "$ROOT/core/runtime/photo/z8_photo_source.c" \
  "$ROOT/core/runtime/photo/z8_filmsim_pipeline.c" \
  "$ROOT/modules/filmsim-hdf/src/pipeline/z8_filmsim_stage_hdf.c" \
  "$ROOT/modules/filmsim-hdf/src/pipeline/z8_filmsim_stage_grain.c" \
  "$ROOT/modules/filmsim-hdf/src/pipeline/z8_filmsim_assets.c" \
  "$ROOT/modules/filmsim-hdf/src/hdf/z8_hdf.c" \
  "$ROOT/modules/filmsim-hdf/src/hdf/z8_hdf_kernels.c" \
  "$ROOT/modules/filmsim-hdf/src/zf_grain/z8_zf_grain.c" \
  "$ROOT/modules/filmsim-hdf/src/zf_grain/z8_zf_grain_kernels.c" \
  -lm -o "$TMPDIR_TESTS/test_review_scaler_host"
"$TMPDIR_TESTS/test_review_scaler_host"

echo "[5/9] Host ASan+UBSan: modules/filmsim-hdf HDA1 Async Burst & Fault-Injection Stress"
"$CC" "${ASAN_FLAGS[@]}" -pthread -DFILMSIM_HOST_TEST=1 \
  -I"$ROOT/modules/filmsim-hdf/src/include" \
  -I"$ROOT/modules/filmsim-hdf/src/photo" \
  -I"$ROOT/modules/filmsim-hdf/src/runtime" \
  -I"$ROOT/modules/filmsim-hdf/src/pipeline" \
  -I"$ROOT/modules/filmsim-hdf/src/hdf" \
  -I"$ROOT/modules/filmsim-hdf/src/zf_grain" \
  -I"$ROOT/modules/filmsim-hdf/src/xm6" \
  -I"$ROOT/core/include" \
  -I"$ROOT/core/layer0" \
  -I"$ROOT/core/runtime/lut" \
  -I"$ROOT/modules/live-photo/src" \
  "$ROOT/modules/filmsim-hdf/tests/test_hdf_async_burst.c" \
  "$ROOT/core/runtime/photo/z8_hdf_async.c" \
  "$ROOT/core/runtime/photo/z8_photo_source.c" \
  "$ROOT/core/runtime/photo/z8_filmsim_pipeline.c" \
  "$ROOT/modules/filmsim-hdf/src/pipeline/z8_filmsim_stage_hdf.c" \
  "$ROOT/modules/filmsim-hdf/src/pipeline/z8_filmsim_stage_grain.c" \
  "$ROOT/modules/filmsim-hdf/src/pipeline/z8_filmsim_assets.c" \
  "$ROOT/modules/filmsim-hdf/src/hdf/z8_hdf.c" \
  "$ROOT/modules/filmsim-hdf/src/hdf/z8_hdf_kernels.c" \
  "$ROOT/modules/filmsim-hdf/src/zf_grain/z8_zf_grain.c" \
  "$ROOT/modules/filmsim-hdf/src/zf_grain/z8_zf_grain_kernels.c" \
  -lm -o "$TMPDIR_TESTS/test_hdf_async_burst"
"$TMPDIR_TESTS/test_hdf_async_burst"

echo "[6/9] Host ASan+UBSan: modules/ai-af + modules/face-priority + core/runtime/ext_menu (C 4.71)"
# Exercise both sides of the six-module threshold and a full second page.
(cd "$ROOT" && python3 -B - "$TMPDIR_TESTS") <<'PY'
import sys
from pathlib import Path
from core.pipeline import features, zone
manifests = zone.load_manifests(Path('.'))
full_menu = ['hs-rate', 'burst-precapture', 'video-dual-card', 'dx-fx', 'dx-fx-sim', 'gyroflow', 'airdrop']
for name, modules in (('none', []), ('six', full_menu)):
    Path(sys.argv[1], f'features_{name}.c').write_text(features.generate_c(modules, manifests), encoding='utf-8')
for count in (7, 20):
    fixtures = {}
    for i in range(count):
        label = {'title': f'Example {i}', 'help': f'Help {i}'}
        row = {**label, 'key': 'mode'}
        if i % 3 != 1:
            row['choices'] = ['Zero', 'One', 'Two']
        fixtures[f'm{i}'] = {
            'config': {'apply': 'demo_apply', 'magic': f'M{i:03}', 'values': [{'key': 'mode', 'max': 1 if i % 3 == 1 else 2}]},
            'menu': {**label, 'rows': [row]} if i % 3 == 0 else row,
        }
    Path(sys.argv[1], f'features_{count}.c').write_text(features.generate_c(list(fixtures), fixtures), encoding='utf-8')
PY
for tables in none six 7 20; do
  extra=()
  if [ "$tables" = six ]; then extra=(-DMODULES); fi
  if [[ "$tables" = 7 || "$tables" = 20 ]]; then extra=("-DOVERFLOW=$tables"); fi
  # Native help has no EXT_PRESENT_TABLES. The full page registry is linked by tests/ui/menu.sh.
  # Sections with a name of their own would keep code that this test does not link.
  "$CC" "${ASAN_FLAGS[@]}" "-Dsection(x)=unused" -ffunction-sections -fdata-sections ${extra[@]+"${extra[@]}"} \
    -I"$ROOT/core/include" \
    -I"$ROOT/core/display/include" \
    -I"$ROOT/core/layer0" \
    -I"$ROOT/core/runtime/ext_menu" \
    -I"$ROOT/core/ui" \
    -I"$ROOT/modules/c64-slots/src" \
    -I"$ROOT/modules/sq-video/src" \
    -I"$ROOT/modules/filmsim-hdf/src/include" \
    -I"$ROOT/modules/live-photo/src/ui" \
    -I"$ROOT/modules/ai-af" \
    -I"$ROOT/modules/ai-af/include" \
    -I"$ROOT/modules/face-priority" \
    -I"$ROOT/modules/face-priority/include" \
    -I"$ROOT/modules/face-priority/integration" \
    -I"$ROOT/modules/face-priority/reid_engine" \
    -I"$ROOT/modules/face-priority/ui" \
    "$ROOT/modules/bird-af/bird_menu.c" \
    "$ROOT/tests/test_ext_help_host.c" \
    "$TMPDIR_TESTS/features_$tables.c" \
    "$ROOT/core/runtime/features/z8_features.c" \
    "${GC_LD_FLAGS[@]}" -o "$TMPDIR_TESTS/test_ext_help_$tables"
  "$TMPDIR_TESTS/test_ext_help_$tables"
done

echo "Host ASan+UBSan: menu row engine, page tables and menu snapshot (tests/ui)"
CC="$CC" bash "$ROOT/tests/ui/menu.sh" check

"$CC" "${ASAN_FLAGS[@]}" ${DARWIN_SEC_FLAG[@]+"${DARWIN_SEC_FLAG[@]}"} -DV71R7_HOST_TEST=1 \
  -I"$ROOT/core/include" \
  -I"$ROOT/core/display/include" \
  -I"$ROOT/core/layer0" \
  -I"$ROOT/core/runtime/ext_menu" \
  -I"$ROOT/modules/c64-slots/src" \
  -I"$ROOT/modules/sq-video/src" \
  -I"$ROOT/modules/filmsim-hdf/src/include" \
  -I"$ROOT/modules/live-photo/src/ui" \
  -I"$ROOT/modules/ai-af" \
  -I"$ROOT/modules/ai-af/include" \
  -I"$ROOT/modules/face-priority" \
  -I"$ROOT/modules/face-priority/include" \
  -I"$ROOT/modules/face-priority/integration" \
  -I"$ROOT/modules/face-priority/reid_engine" \
  -I"$ROOT/modules/face-priority/ui" \
  "$ROOT/tests/test_ai_af_faceprio_host.c" \
  "$ROOT/modules/ai-af/z8_face_geom_v2.c" \
  "$ROOT/modules/face-priority/ui/z8_ai_bluebox.c" \
  "$ROOT/modules/face-priority/ui/z8_enroll_hud_card.c" \
  "$ROOT/modules/face-priority/ui/z8_face_vault.c" \
  "$ROOT/modules/face-priority/ui/z8_face_inspector.c" \
  "$ROOT/modules/face-priority/ui/fp_f2_ui.c" \
  "$ROOT/modules/face-priority/ui/p0_face_grid.c" \
  "$ROOT/modules/face-priority/ui/p0_strict_enroll.c" \
  "$ROOT/modules/face-priority/ui/p0_enroll_plan.c" \
  "$ROOT/modules/face-priority/ui/p0_vault_auto_migrate.c" \
  "$ROOT/modules/face-priority/ui/z8_p0_ux_bridge.c" \
  "$ROOT/core/runtime/ext_menu/ext_cfg.c" \
  -o "$TMPDIR_TESTS/test_ai_af_faceprio_host"
"$TMPDIR_TESTS/test_ai_af_faceprio_host"

echo "[7/9] Host ASan+UBSan: Native Photo f2 Face Priority UI (Pages 0x1D1 & 0x221)"
for sq in enabled disabled; do
  fp_providers=("$ROOT/modules/sq-video/src/sq_native_ui.c")
  if [[ "$sq" == disabled ]]; then
    fp_providers=(-DZ8_NO_SQ_VIDEO=1 "$ROOT/core/runtime/media/no_sq.c" "$ROOT/core/runtime/media/input.c")
  fi
  "$CC" "${ASAN_FLAGS[@]}" ${DARWIN_SEC_FLAG[@]+"${DARWIN_SEC_FLAG[@]}"} -DV71R7_HOST_TEST=1 \
    -I"$ROOT/core/include" \
    -I"$ROOT/core/display/include" \
    -I"$ROOT/core/layer0" \
    -I"$ROOT/core/runtime/ext_menu" \
    -I"$ROOT/modules/c64-slots/src" \
    -I"$ROOT/modules/sq-video/src" \
    -I"$ROOT/modules/live-photo/src/ui" \
    -I"$ROOT/modules/ai-af" \
    -I"$ROOT/modules/ai-af/include" \
    -I"$ROOT/modules/ai-af/m1" \
    -I"$ROOT/modules/face-priority" \
    -I"$ROOT/modules/face-priority/include" \
    -I"$ROOT/modules/face-priority/reid_engine" \
    -I"$ROOT/modules/face-priority/ui" \
    -I"$ROOT/modules/usb-diag/el1" \
    -I"$ROOT/modules/filmsim-hdf/src/include" \
    -I"$ROOT/core/runtime/lut" \
    "$ROOT/tests/test_fp_f2_host.c" \
    "$ROOT/modules/face-priority/ui/fp_f2_ui.c" \
    "$ROOT/modules/face-priority/ui/fp_f2_ro_tables.c" \
    "${fp_providers[@]}" \
    -o "$TMPDIR_TESTS/test_fp_f2_host"
  "$TMPDIR_TESTS/test_fp_f2_host"
done

echo "Host ASan+UBSan: C1/C2 native primary and AF packets"
"$CC" "${ASAN_FLAGS[@]}" ${DARWIN_SEC_FLAG[@]+"${DARWIN_SEC_FLAG[@]}"} \
  -I"$ROOT/core/include" \
  -I"$ROOT/core/layer0" \
  -I"$ROOT/modules/ai-af" \
  -I"$ROOT/modules/ai-af/include" \
  -I"$ROOT/modules/ai-af/m1" \
  -I"$ROOT/modules/face-priority" \
  -I"$ROOT/modules/face-priority/include" \
  -I"$ROOT/modules/face-priority/reid_engine" \
  -I"$ROOT/modules/face-priority/ui" \
  -I"$ROOT/modules/face-priority/el1_hook" \
  -I"$ROOT/modules/face-priority/ui" \
  -DZ8_AF_B1_HOST_TEST=1 -DZ8_SILICON_EXACT_REPLAY=1 \
  -DZ8_SUBJ_POLICY_HOST_TEST=1 \
  "$ROOT/modules/ai-af/z8_subject_policy_v2.c" \
  "$ROOT/modules/ai-af/z8_people_keep.c" \
  "$ROOT/modules/ai-af/z8_people_link.c" \
  "$ROOT/modules/ai-af/z8_hook_b1_af_roi.c" \
  "$ROOT/tests/test_custom_wide.c" -o "$TMPDIR_TESTS/test_custom_wide"
"$TMPDIR_TESTS/test_custom_wide"

echo "Host ASan+UBSan: the chosen person stays while people cross"
"$CC" "${ASAN_FLAGS[@]}" ${DARWIN_SEC_FLAG[@]+"${DARWIN_SEC_FLAG[@]}"} \
  -DZ8_SUBJ_POLICY_HOST_TEST=1 -DZ8_AF_B1_HOST_TEST=1 -DZ8_SILICON_EXACT_REPLAY=1 \
  -I"$ROOT/core/include" -I"$ROOT/core/layer0" -I"$ROOT/modules/ai-af" -I"$ROOT/modules/ai-af/include" \
  -I"$ROOT/modules/ai-af/m1" -I"$ROOT/modules/face-priority" -I"$ROOT/modules/face-priority/include" \
  -I"$ROOT/modules/face-priority/reid_engine" -I"$ROOT/modules/face-priority/ui" -I"$ROOT/modules/face-priority/el1_hook" \
  "$ROOT/modules/ai-af/z8_people_keep.c" "$ROOT/modules/ai-af/z8_people_link.c" \
  "$ROOT/modules/ai-af/z8_subject_policy_v2.c" "$ROOT/modules/ai-af/z8_hook_b1_af_roi.c" \
  "$ROOT/tests/test_people_keep_host.c" -o "$TMPDIR_TESTS/test_people_keep_host"
"$TMPDIR_TESTS/test_people_keep_host"

echo "Host ASan+UBSan: one eye at a time in the focus packet"
"$CC" "${ASAN_FLAGS[@]}" ${DARWIN_SEC_FLAG[@]+"${DARWIN_SEC_FLAG[@]}"} \
  -DZ8_AF_B1_HOST_TEST=1 -DZ8_SUBJ_POLICY_HOST_TEST=1 -DZ8_FACEPRIO_HOST_TEST=1 \
  -I"$ROOT/core/include" -I"$ROOT/modules/ai-af" -I"$ROOT/modules/ai-af/include" \
  -I"$ROOT/modules/face-priority/include" \
  "$ROOT/modules/ai-af/z8_hook_b1_af_roi.c" "$ROOT/tests/test_eye_side_host.c" \
  -o "$TMPDIR_TESTS/test_eye_side_host"
"$TMPDIR_TESTS/test_eye_side_host"

echo "[8/9] Host ASan+UBSan: P0 Re-ID FSM + Worker + A0/A1/B1 Integration"
"$CC" "${ASAN_FLAGS[@]}" ${DARWIN_SEC_FLAG[@]+"${DARWIN_SEC_FLAG[@]}"} \
  -DZ8_FACEPRIO_HOST_TEST=1 -DV71R7_HOST_TEST=1 -DZ8_ENROLL_DETAIL=1 -DZ8_BODYNP_HOST_TEST=1 \
  -I"$ROOT/tests" \
  -I"$ROOT/core/include" \
  -I"$ROOT/core/display/include" \
  -I"$ROOT/core/layer0" \
  -I"$ROOT/core/runtime/ext_menu" \
  -I"$ROOT/modules/c64-slots/src" \
  -I"$ROOT/modules/sq-video/src" \
  -I"$ROOT/modules/ai-af" \
  -I"$ROOT/modules/ai-af/include" \
  -I"$ROOT/modules/face-priority" \
  -I"$ROOT/modules/face-priority/include" \
  -I"$ROOT/modules/face-priority/reid_engine" \
  -I"$ROOT/modules/face-priority/a1a" \
  -I"$ROOT/modules/face-priority/el1_hook" \
  -I"$ROOT/modules/face-priority/integration" \
  -I"$ROOT/modules/face-priority/xm6_neupro" \
  -I"$ROOT/modules/face-priority/bodynp" \
  -I"$ROOT/modules/face-priority/ui" \
  -I"$ROOT/modules/live-photo/src/ui" \
  -I"$ROOT/modules/filmsim-hdf/src/include" \
  -DZ8_AF_B1_HOST_TEST=1 -DZ8_SILICON_EXACT_REPLAY=1 \
  "$ROOT/modules/ai-af/z8_hook_b1_af_roi.c" \
  "$ROOT/tests/test_p0_reid_integration.c" \
  "$ROOT/modules/face-priority/p0_reid_body_fsm.c" \
  "$ROOT/modules/face-priority/bodynp/z8_bodynp_runtime.c" \
  "$ROOT/modules/face-priority/bodynp/z8_bodynp_neon.c" \
  "$ROOT/modules/face-priority/el1_hook/z8_faceprio_hook.c" \
  "$ROOT/modules/ai-af/z8_people_keep.c" \
  "$ROOT/modules/ai-af/z8_people_link.c" \
  "$ROOT/modules/ai-af/z8_face_geom_v2.c" \
  "$ROOT/modules/face-priority/ui/z8_ai_bluebox.c" \
  "$ROOT/modules/face-priority/ui/fp_f2_ui.c" \
  "$ROOT/modules/face-priority/ui/z8_enroll_hud_card.c" \
  "$ROOT/modules/face-priority/ui/z8_voice_prompt.c" \
  "$ROOT/modules/face-priority/ui/z8_face_vault.c" \
  "$ROOT/modules/face-priority/ui/z8_face_inspector.c" \
  "$ROOT/modules/face-priority/ui/p0_face_grid.c" \
  "$ROOT/modules/face-priority/ui/p0_strict_enroll.c" \
  "$ROOT/modules/face-priority/ui/p0_enroll_plan.c" \
  "$ROOT/modules/face-priority/ui/p0_vault_auto_migrate.c" \
  "$ROOT/modules/face-priority/ui/z8_p0_ux_bridge.c" \
  "$ROOT/modules/face-priority/reid_engine/z8_nv12_crop.c" \
  -o "$TMPDIR_TESTS/test_p0_reid_integration"
"$TMPDIR_TESTS/test_p0_reid_integration"

echo "[9/9] Host ASan+UBSan + TSan: RG45 Concurrency Hardening across 19 Real Production TUs"
CONC_COMMON=(
  -std=gnu11 -O1 -g -pthread -Wall -Wextra -Wno-unused-function -Wno-unused-parameter
  ${DARWIN_SEC_FLAG[@]+"${DARWIN_SEC_FLAG[@]}"}
  -DZ8_CONC_HOST_TEST=1 -DV71R7_HOST_TEST=1 -DZ8_AI_HUB_HOST_TEST=1 -DZ8_XM6_C2_HOST_TEST=1
  -DZ8_M1_ARM64_HOST_TEST=1 -DZ8_FACEPRIO_HOST_TEST=1 -DZ8_AF_B1_HOST_TEST=1 -DZ8_SUBJ_POLICY_HOST_TEST=1
  -DZ8_CV_THRESH_HOST_TEST=1 -DZ8_VOICE_HOST_TEST=1 -DZ8_ENROLL_HOST_TEST=1 -DZ8_FACE_VAULT_HOST_TEST=1
  -DZ8_FACENP_HOST_TEST=1 -DZ8_BODYNP_HOST_TEST=1 -DZ8_ENROLL_DETAIL=1 -DPB_SETTINGS_DISABLED=1 -DLIVE_HOST_TEST=1
  -I"$ROOT/tests"
  -I"$ROOT/core/include"
  -I"$ROOT/core/display/include"
  -I"$ROOT/core/layer0"
  -I"$ROOT/core/runtime/ext_menu"
  -I"$ROOT/core/runtime/pb-fix37"
  -I"$ROOT/modules/c64-slots/src"
  -I"$ROOT/modules/usb-diag/el1"
  -I"$ROOT/modules/sq-video/src"
  -I"$ROOT/modules/filmsim-hdf/src/include"
  -I"$ROOT/core/runtime/lut"
  -I"$ROOT/modules/ai-af"
  -I"$ROOT/modules/ai-af/include"
  -I"$ROOT/modules/ai-af/m1"
  -I"$ROOT/modules/face-priority"
  -I"$ROOT/modules/face-priority/include"
  -I"$ROOT/modules/face-priority/reid_engine"
  -I"$ROOT/modules/face-priority/a1a"
  -I"$ROOT/modules/face-priority/el1_hook"
  -I"$ROOT/modules/face-priority/integration"
  -I"$ROOT/modules/face-priority/xm6_neupro"
  -I"$ROOT/modules/face-priority/bodynp"
  -I"$ROOT/modules/face-priority/ui"
  -I"$ROOT/modules/live-photo/src/codec"
  -I"$ROOT/modules/live-photo/src/ui"
)
CONC_SRCS=(
  "$ROOT/modules/ai-af/z8_ai_async_loader.c"
  "$ROOT/modules/face-priority/integration/z8_xm6_c2_probe.c"
  "$ROOT/modules/ai-af/m1/z8_auto_hd_decode.c"
  "$ROOT/modules/ai-af/m1/z8_m1_u384_arm64.c"
  "$ROOT/modules/face-priority/integration/z8_faceprio_worker.c"
  "$ROOT/modules/ai-af/z8_hook_b1_af_roi.c"
  "$ROOT/modules/ai-af/z8_face_geom_v2.c"
  "$ROOT/modules/face-priority/p0_reid_body_fsm.c"
  "$ROOT/modules/face-priority/bodynp/z8_bodynp_runtime.c"
  "$ROOT/modules/face-priority/bodynp/z8_bodynp_neon.c"
  "$ROOT/modules/face-priority/el1_hook/z8_faceprio_hook.c"
  "$ROOT/modules/ai-af/z8_people_keep.c"
  "$ROOT/modules/ai-af/z8_people_link.c"
  "$ROOT/modules/face-priority/ui/z8_ai_bluebox.c"
  "$ROOT/modules/face-priority/ui/fp_f2_ui.c"
  "$ROOT/modules/face-priority/ui/z8_enroll_hud_card.c"
  "$ROOT/modules/face-priority/ui/z8_voice_prompt.c"
  "$ROOT/modules/face-priority/ui/z8_face_vault.c"
  "$ROOT/modules/face-priority/ui/z8_face_inspector.c"
  "$ROOT/modules/face-priority/ui/p0_face_grid.c"
  "$ROOT/modules/face-priority/ui/p0_strict_enroll.c"
  "$ROOT/modules/face-priority/ui/p0_enroll_plan.c"
  "$ROOT/modules/face-priority/ui/p0_vault_auto_migrate.c"
  "$ROOT/modules/face-priority/ui/z8_p0_ux_bridge.c"
  "$ROOT/modules/face-priority/reid_engine/z8_nv12_crop.c"
  "$ROOT/tests/conc_prod_harness.c"
  "$ROOT/tests/test_conc_prod.c"
)
"$CC" "${CONC_COMMON[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all "${CONC_SRCS[@]}" -o "$TMPDIR_TESTS/test_conc_prod_asan"
"$TMPDIR_TESTS/test_conc_prod_asan"
"$CC" "${CONC_COMMON[@]}" -fsanitize=thread "${CONC_SRCS[@]}" -o "$TMPDIR_TESTS/test_conc_prod_tsan"
"$TMPDIR_TESTS/test_conc_prod_tsan"

echo "Host ASan+UBSan: clean-room core/display (memory, scene, glyph, OpenVG lifecycle)"
CC="$CC" bash "$ROOT/tests/ui/paint.sh"

echo "Host ASan+UBSan: clean-room pb-fix37 native_ui detach contract"
cat > "$TMPDIR_TESTS/pb_ui_stubs.c" <<'EOF'
#include "native_ui.h"
const FxDemoScene *pb_icon32_scene(FxNativeDisplay *d, const FxDemoScene *s) { (void)d; return s; }
void pb_icon32_label(FxDemoScene *s, FxSceneCommand *c, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)s; (void)c; (void)x; (void)y; (void)w; (void)h;
}
EOF
"$CC" "${ASAN_FLAGS[@]}" \
  -I"$ROOT/core/runtime/pb-fix37" \
  -I"$ROOT/core/display/include" \
  -I"$ROOT/core/include" \
  "$ROOT/core/runtime/pb-fix37/test_native_restore.c" \
  "$ROOT/core/runtime/pb-fix37/native_ui.c" \
  "$ROOT/core/display/scene.c" \
  "$ROOT/core/display/fx_glyph_export.c" \
  "$TMPDIR_TESTS/pb_ui_stubs.c" \
  -o "$TMPDIR_TESTS/test_pb_native_restore"
"$TMPDIR_TESTS/test_pb_native_restore"

echo "Host ASan+UBSan: Phases 1-4 Production AF/HD/Re-ID/Auto suite"
"$CC" "${ASAN_FLAGS[@]}" ${DARWIN_SEC_FLAG[@]+"${DARWIN_SEC_FLAG[@]}"} \
  -DZ8_BHAF_HOST_TEST=1 -DZ8_FC2Z_HOST_TEST=1 -DZ8_BODYNP_HOST_TEST=1 -DZ8_FACENP_V3_STEM_HOST_TEST=1 \
  -DV71R7_HOST_TEST=1 \
  -I"$ROOT/core/include" \
  -I"$ROOT/modules/ai-af" \
  -I"$ROOT/modules/ai-af/include" \
  -I"$ROOT/modules/ai-af/m1" \
  -I"$ROOT/modules/face-priority" \
  -I"$ROOT/modules/face-priority/include" \
  -I"$ROOT/modules/face-priority/reid_engine" \
  -I"$ROOT/modules/face-priority/integration" \
  -I"$ROOT/modules/face-priority/xm6_neupro" \
  -I"$ROOT/modules/face-priority/bodynp" \
  "$ROOT/tests/test_prod_phase1_to_4_host.c" \
  "$ROOT/modules/ai-af/z8_face_geom_v2.c" \
  "$ROOT/modules/ai-af/z8_hd_crop.c" \
  "$ROOT/modules/ai-af/z8_hd_crop_neon.c" \
  "$ROOT/modules/ai-af/z8_c2_hd.c" \
  "$ROOT/modules/ai-af/m1/z8_auto_hd_decode.c" \
  "$ROOT/modules/face-priority/reid_engine/z8_facenp_v3_stem_neon.c" \
  "$ROOT/modules/face-priority/p0_reid_body_fsm.c" \
  "$ROOT/modules/face-priority/bodynp/z8_bodynp_runtime.c" \
  "$ROOT/modules/face-priority/bodynp/z8_bodynp_neon.c" \
  "$ROOT/modules/face-priority/integration/z8_face_c2_zoom.c" \
  -o "$TMPDIR_TESTS/test_prod_phase1_to_4_host"
"$TMPDIR_TESTS/test_prod_phase1_to_4_host"

echo "[Track 2] Host ASan+UBSan + TSan: HD 480/576 Decoupled L1-NEON Cropper (30 Hz)"
"$CC" "${ASAN_FLAGS[@]}" -pthread -DZ8_BHC_STANDALONE_NEON=1 \
  -I"$ROOT/modules/ai-af" \
  "$ROOT/tests/test_track2_hd_crop_host.c" \
  "$ROOT/modules/ai-af/z8_hd_crop.c" \
  "$ROOT/modules/ai-af/z8_hd_crop_neon.c" \
  -o "$TMPDIR_TESTS/test_track2_asan"
"$TMPDIR_TESTS/test_track2_asan"
"$CC" -std=c11 -D_POSIX_C_SOURCE=200809L -O1 -g -pthread -fsanitize=thread -DZ8_BHC_STANDALONE_NEON=1 \
  -I"$ROOT/modules/ai-af" \
  "$ROOT/tests/test_track2_hd_crop_host.c" \
  "$ROOT/modules/ai-af/z8_hd_crop.c" \
  "$ROOT/modules/ai-af/z8_hd_crop_neon.c" \
  -o "$TMPDIR_TESTS/test_track2_tsan"
"$TMPDIR_TESTS/test_track2_tsan"

echo "[Track 3] Host ASan+UBSan + TSan: Auto HD 480 Fake-Tear Fix & 30 Hz Active Scheduler"
"$CC" -std=gnu11 -O1 -g -pthread -fsanitize=address,undefined -fno-sanitize-recover=all \
  ${DARWIN_SEC_FLAG[@]+"${DARWIN_SEC_FLAG[@]}"} \
  -DZ8_CONC_HOST_TEST=1 -DZ8_M1_ARM64_HOST_TEST=1 -DV71R7_HOST_TEST=1 \
  -I"$ROOT/core/include" -I"$ROOT/modules/ai-af" -I"$ROOT/modules/ai-af/include" -I"$ROOT/modules/ai-af/m1" \
  -I"$ROOT/modules/face-priority/include" \
  "$ROOT/tests/test_track3_autohd_retry_and_pace_host.c" \
  "$ROOT/modules/ai-af/m1/z8_m1_u384_arm64.c" \
  "$ROOT/modules/ai-af/m1/z8_auto_hd_decode.c" \
  -o "$TMPDIR_TESTS/test_track3_asan"
"$TMPDIR_TESTS/test_track3_asan"
"$CC" -std=gnu11 -O1 -g -pthread -fsanitize=thread \
  ${DARWIN_SEC_FLAG[@]+"${DARWIN_SEC_FLAG[@]}"} \
  -DZ8_CONC_HOST_TEST=1 -DZ8_M1_ARM64_HOST_TEST=1 -DV71R7_HOST_TEST=1 \
  -I"$ROOT/core/include" -I"$ROOT/modules/ai-af" -I"$ROOT/modules/ai-af/include" -I"$ROOT/modules/ai-af/m1" \
  -I"$ROOT/modules/face-priority/include" \
  "$ROOT/tests/test_track3_autohd_retry_and_pace_host.c" \
  "$ROOT/modules/ai-af/m1/z8_m1_u384_arm64.c" \
  "$ROOT/modules/ai-af/m1/z8_auto_hd_decode.c" \
  -o "$TMPDIR_TESTS/test_track3_tsan"
"$TMPDIR_TESTS/test_track3_tsan"

echo "[Track 5] Host ASan+UBSan + TSan: Z8FaceVault Auto-Migration & VIP 3-Tier Permissions"
for san_mode in asan tsan; do
  if [[ "$san_mode" == "asan" ]]; then
    SFLAGS=(-fsanitize=address,undefined -fno-sanitize-recover=all)
  else
    SFLAGS=(-fsanitize=thread)
  fi
  "$CC" -std=gnu11 -O1 -g -pthread "${SFLAGS[@]}" ${DARWIN_SEC_FLAG[@]+"${DARWIN_SEC_FLAG[@]}"} \
    -DTRACK5_HOST_TEST=1 -DV71R7_HOST_TEST=1 -DZ8_FACE_VAULT_HOST_TEST=1 -DZ8_BODYNP_HOST_TEST=1 \
    -I"$ROOT/core/include" -I"$ROOT/core/display/include" -I"$ROOT/modules/ai-af" -I"$ROOT/modules/ai-af/include" \
    -I"$ROOT/modules/live-photo/src/ui" \
    -I"$ROOT/modules/face-priority" -I"$ROOT/modules/face-priority/include" -I"$ROOT/modules/face-priority/reid_engine" \
    -I"$ROOT/modules/face-priority/bodynp" -I"$ROOT/modules/face-priority/ui" \
    "$ROOT/tests/test_track5_vip_host.c" \
    "$ROOT/modules/face-priority/ui/p0_vault_auto_migrate.c" \
    "$ROOT/modules/face-priority/ui/z8_face_vault.c" \
    "$ROOT/modules/face-priority/ui/z8_enroll_hud_card.c" \
    "$ROOT/modules/face-priority/ui/p0_enroll_plan.c" \
    "$ROOT/modules/face-priority/p0_reid_body_fsm.c" \
    "$ROOT/modules/face-priority/bodynp/z8_bodynp_runtime.c" \
    "$ROOT/modules/face-priority/bodynp/z8_bodynp_neon.c" \
    "$ROOT/modules/ai-af/z8_face_geom_v2.c" \
    "${GC_LD_FLAGS[@]}" -lm -o "$TMPDIR_TESTS/test_track5_${san_mode}"
  "$TMPDIR_TESTS/test_track5_${san_mode}"
done

echo "[k1 Menu] Host ASan+UBSan: Page 0x5D5 Core 2 HD Sub-NPU Menu + Video/SAFE Lockout"
"$CC" "${ASAN_FLAGS[@]}" ${DARWIN_SEC_FLAG[@]+"${DARWIN_SEC_FLAG[@]}"} \
  -DV71R7_HOST_TEST=1 -DZ8_AI_HUB_HOST_TEST=1 -DZ8_M1_ARM64_HOST_TEST=1 \
  -I"$ROOT/core/include" \
  -I"$ROOT/core/display/include" \
  -I"$ROOT/core/layer0" \
  -I"$ROOT/core/runtime/ext_menu" \
  -I"$ROOT/modules/c64-slots/src" \
  -I"$ROOT/modules/sq-video/src" \
  -I"$ROOT/modules/filmsim-hdf/src/include" \
  -I"$ROOT/modules/live-photo/src/ui" \
  -I"$ROOT/modules/ai-af" \
  -I"$ROOT/modules/ai-af/include" \
  -I"$ROOT/modules/ai-af/m1" \
  -I"$ROOT/modules/face-priority" \
  -I"$ROOT/modules/face-priority/include" \
  -I"$ROOT/modules/face-priority/integration" \
  -I"$ROOT/modules/face-priority/reid_engine" \
  -I"$ROOT/modules/face-priority/ui" \
  "$ROOT/tests/test_k1_c2_radar_menu_host.c" \
  "$ROOT/modules/ai-af/z8_face_geom_v2.c" \
  "$ROOT/modules/face-priority/ui/z8_ai_bluebox.c" \
  "$ROOT/modules/face-priority/ui/z8_enroll_hud_card.c" \
  "$ROOT/modules/face-priority/ui/z8_face_vault.c" \
  "$ROOT/modules/face-priority/ui/z8_face_inspector.c" \
  "$ROOT/modules/face-priority/ui/fp_f2_ui.c" \
  "$ROOT/modules/face-priority/ui/p0_face_grid.c" \
  "$ROOT/modules/face-priority/ui/p0_strict_enroll.c" \
  "$ROOT/modules/face-priority/ui/p0_enroll_plan.c" \
  "$ROOT/modules/face-priority/ui/z8_p0_ux_bridge.c" \
  "$ROOT/core/runtime/ext_menu/ext_cfg.c" \
  "$ROOT/modules/ai-af/z8_ai_async_loader.c" \
  "$ROOT/modules/ai-af/m1/z8_m1_u384_arm64.c" \
  "$ROOT/modules/ai-af/m1/z8_auto_hd_decode.c" \
  -o "$TMPDIR_TESTS/test_k1_c2_radar_menu_host"
"$TMPDIR_TESTS/test_k1_c2_radar_menu_host"

echo "[k8 B1+L4] Host ASan+UBSan + TSan: Hook B1 ROM Subject-Type ABI + 'B1L4'->L4 0x40DFF990 Sync + Static Bird Lead Guard"
for san_mode in asan tsan; do
  if [[ "$san_mode" == "asan" ]]; then
    SFLAGS=(-fsanitize=address,undefined -fno-sanitize-recover=all)
  else
    SFLAGS=(-fsanitize=thread)
  fi
  "$CC" -std=c11 -D_POSIX_C_SOURCE=200809L -O1 -g -pthread "${SFLAGS[@]}" ${DARWIN_SEC_FLAG[@]+"${DARWIN_SEC_FLAG[@]}"} \
    -DZ8_AF_B1_HOST_TEST=1 -DZ8_B1_TEST_PRE_OVERRIDE=1 -DZ8_BHAF_HOST_TEST=1 -DZ8_FC2Z_HOST_TEST=1 -DZ8_BHC_STANDALONE_NEON=1 -DV71R7_HOST_TEST=1 \
    -I"$ROOT/core/include" \
    -I"$ROOT/modules/ai-af" \
    -I"$ROOT/modules/ai-af/include" \
    -I"$ROOT/modules/ai-af/m1" \
    -I"$ROOT/modules/face-priority" \
    -I"$ROOT/modules/face-priority/include" \
    -I"$ROOT/modules/face-priority/reid_engine" \
    -I"$ROOT/modules/face-priority/integration" \
    -I"$ROOT/modules/face-priority/xm6_neupro" \
    -I"$ROOT/modules/face-priority/bodynp" \
    "$ROOT/tests/test_b1_l4_three_bugs_host.c" \
    "$ROOT/modules/ai-af/z8_hook_b1_af_roi.c" \
    "$ROOT/modules/ai-af/z8_c2_hd.c" \
    "$ROOT/modules/ai-af/z8_hd_crop.c" \
    "$ROOT/modules/ai-af/z8_hd_crop_neon.c" \
    -o "$TMPDIR_TESTS/test_b1_l4_three_bugs_${san_mode}"
  "$TMPDIR_TESTS/test_b1_l4_three_bugs_${san_mode}"
done

echo "Host ASan+UBSan: C64 in-camera delete & Hide Stock C20 persistence (slotcard.c)"
"$CC" "${ASAN_FLAGS[@]}" ${DARWIN_SEC_FLAG[@]+"${DARWIN_SEC_FLAG[@]}"} \
  -I"$ROOT/modules/c64-slots/src" \
  "$ROOT/tests/test_c64_delete_hide_c20_host.c" \
  "$ROOT/modules/c64-slots/src/slotcard.c" \
  -o "$TMPDIR_TESTS/test_c64_delete_hide_c20_host"
"$TMPDIR_TESTS/test_c64_delete_hide_c20_host"

echo "Host ASan+UBSan: Android Motion Photo (MP02) config, XMP/MPF packer, single-file & twin-card"
"$CC" "${ASAN_FLAGS[@]}" ${DARWIN_SEC_FLAG[@]+"${DARWIN_SEC_FLAG[@]}"} \
  -DV71R7_HOST_TEST=1 -DLIVE_HOST_TEST=1 \
  -I"$ROOT/core/include" \
  -I"$ROOT/core/display/include" \
  -I"$ROOT/core/layer0" \
  -I"$ROOT/core/runtime/ext_menu" \
  -I"$ROOT/modules/c64-slots/src" \
  -I"$ROOT/modules/sq-video/src" \
  -I"$ROOT/modules/filmsim-hdf/src/include" \
  -I"$ROOT/modules/live-photo/src/ui" \
  -I"$ROOT/modules/live-photo/src/capture" \
  -I"$ROOT/modules/live-photo/src/codec" \
  -I"$ROOT/modules/ai-af" \
  -I"$ROOT/modules/ai-af/include" \
  -I"$ROOT/modules/ai-af/m1" \
  -I"$ROOT/modules/face-priority" \
  -I"$ROOT/modules/face-priority/include" \
  -I"$ROOT/modules/face-priority/reid_engine" \
  -I"$ROOT/modules/face-priority/ui" \
  "$ROOT/tests/test_motion_photo_host.c" \
  "$ROOT/core/runtime/ext_menu/ext_cfg.c" \
  "$ROOT/modules/live-photo/src/codec/mp_pack.c" \
  "$ROOT/modules/live-photo/src/codec/live_transaction.c" \
  "$ROOT/modules/live-photo/src/codec/live_mov.c" \
  "$ROOT/modules/live-photo/src/codec/live_jpeg.c" \
  "$ROOT/modules/live-photo/src/codec/live_hevc.c" \
  "$ROOT/modules/live-photo/src/codec/au_ring.c" \
  "$ROOT/modules/live-photo/src/codec/preview_writer.c" \
  -o "$TMPDIR_TESTS/test_motion_photo_host"
"$TMPDIR_TESTS/test_motion_photo_host"

echo "Host ASan+UBSan: CEVA-XM6 Core 2 Slot 36 unified/HD runtime (z8_m1_u384_xm6_runtime.c)"
"$CC" "${ASAN_FLAGS[@]}" \
  -I"$ROOT/modules/face-priority/xm6_neupro/src" \
  "$ROOT/tests/test_xm6_c2_runtime_host.c" \
  "$ROOT/modules/face-priority/xm6_neupro/src/z8_m1_u384_xm6_runtime.c" \
  -o "$TMPDIR_TESTS/test_xm6_c2_runtime_host"
"$TMPDIR_TESTS/test_xm6_c2_runtime_host"
"$CC" "${ASAN_FLAGS[@]}" -DZ8_WITH_POSE18=1 \
  -I"$ROOT/modules/face-priority/xm6_neupro/src" \
  "$ROOT/tests/test_xm6_c2_runtime_host.c" \
  "$ROOT/modules/face-priority/xm6_neupro/src/z8_m1_u384_xm6_runtime.c" \
  -o "$TMPDIR_TESTS/test_xm6_c2_runtime_pose18_host"
"$TMPDIR_TESTS/test_xm6_c2_runtime_pose18_host"

echo "Host ASan+UBSan: Display Layer 0 WYSIWYG Preview 28-suite provider (layer0_provider.c)"
"$CC" "${ASAN_FLAGS[@]}" -O2 -DV71R7_HOST_TEST=1 \
  -Wno-unused-function -Wno-unused-parameter \
  -I"$ROOT/core/include" \
  -I"$ROOT/core/layer0" \
  "$ROOT/core/layer0/test_layer0_host.c" \
  "$ROOT/core/layer0/layer0_provider.c" \
  "$ROOT/core/layer0/photo_workspace.c" \
  -lm \
  -o "$TMPDIR_TESTS/test_layer0_host"
"$TMPDIR_TESTS/test_layer0_host"

echo "Host ASan+UBSan: Bird AF integer soft-float differential tests"
"$CC" -std=c11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror \
  "$ROOT/tests/test_bird_soft_host.c" -lm -o "$TMPDIR_TESTS/test_bird_soft_host"
"$TMPDIR_TESTS/test_bird_soft_host"

echo "Host ASan+UBSan: Bird AF rules, focus, tracking, frames and packets"
run_bird_host() {
  local variant="$1"
  shift
  "$CC" -std=gnu17 -O1 -g -ffp-contract=off -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror -Wno-unused-function \
    -I"$ROOT/core/include" -I"$ROOT/modules/bird-af" -I"$ROOT/modules/ai-af/include" -I"$ROOT/modules/face-priority/include" \
    "$@" "$ROOT/tests/test_bird_af_host.c" -lm -o "$TMPDIR_TESTS/test_bird_af_$variant"
  "$TMPDIR_TESTS/test_bird_af_$variant"
  echo "[PASS] Bird AF $variant"
}
run_bird_host scalar
case "$(uname -m)" in
  arm64|aarch64) run_bird_host neon -DZ8_BIRD_AF_NEON_REFERENCE=1 ;;
esac

echo "Host ASan+UBSan: start-up copy, version check and state of the feature zone (test_boot_zone_host.c)"
"$CC" -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror \
  -DV71R7_HOST_TEST=1 \
  "$ROOT/tests/test_boot_zone_host.c" \
  "$ROOT/core/runtime/boot_zone/boot_zone.c" \
  -o "$TMPDIR_TESTS/test_boot_zone_host"
"$TMPDIR_TESTS/test_boot_zone_host"

echo "Host ASan+UBSan: modules/hs-rate pure rules, EL1 runtime, state block, rate gate and post-release count (test_hs_rate_host.c)"
"$CC" -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror \
  -DV71R7_HOST_TEST=1 \
  -I"$ROOT/core/include" \
  -I"$ROOT/modules/hs-rate/include" \
  "$ROOT/tests/test_hs_rate_host.c" \
  "$ROOT/modules/hs-rate/src/z8_hs_rate.c" \
  "$ROOT/modules/hs-rate/src/z8_hs_rate_runtime.c" \
  -o "$TMPDIR_TESTS/test_hs_rate_host"
"$TMPDIR_TESTS/test_hs_rate_host"

echo "Host ASan+UBSan: settings files, menu presses and events of the modules (test_features_host.c)"
"$CC" -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror \
  -I"$ROOT/core/include" \
  "$ROOT/tests/test_features_host.c" \
  "$ROOT/core/runtime/features/z8_features.c" \
  "$ROOT/core/runtime/features/z8_system.c" \
  -o "$TMPDIR_TESTS/test_features_host"
"$TMPDIR_TESTS/test_features_host"

echo "Host ASan+UBSan: modules/lut-dial catalogue, dial, i-menu tile and pages (test_lut_dial_host.c)"
"$CC" -std=c11 -D_POSIX_C_SOURCE=200809L -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror \
  -include "$ROOT/tests/test_lut_dial_host.h" -I"$ROOT/core/include" \
  "$ROOT/tests/test_lut_dial_host.c" "$ROOT/core/runtime/features/z8_imenu.c" \
  "$ROOT/modules/lut-dial/src/catalog.c" "$ROOT/modules/lut-dial/src/dial.c" \
  "$ROOT/modules/lut-dial/src/imenu.c" "$ROOT/modules/lut-dial/src/pages.c" \
  -o "$TMPDIR_TESTS/test_lut_dial_host"
"$TMPDIR_TESTS/test_lut_dial_host"

echo "Host ASan+UBSan: modules/burst-precapture windows, stamps and verdicts (test_burst_precapture_host.c)"
"$CC" "${ASAN_FLAGS[@]}" -I"$ROOT/modules/burst-precapture" \
  "$ROOT/tests/test_burst_precapture_host.c" -o "$TMPDIR_TESTS/test_burst_precapture_host"
"$TMPDIR_TESTS/test_burst_precapture_host"

echo "Host ASan+UBSan: modules/c-burst stop test, frames, sound and number (test_c_burst_host.c)"
"$CC" "${ASAN_FLAGS[@]}" -I"$ROOT/modules/c-burst/src" \
  "$ROOT/tests/test_c_burst_host.c" -o "$TMPDIR_TESTS/test_c_burst_host"
"$TMPDIR_TESTS/test_c_burst_host"

echo "Host ASan+UBSan: modules/video-dual-card policy, mirror engine and settings (test_video_dual_host.c)"
"$CC" "${ASAN_FLAGS[@]}" -DV71R7_HOST_TEST=1 \
  -I"$ROOT/modules/video-dual-card" \
  -I"$ROOT/modules/video-dual-card/include" \
  "$ROOT/tests/test_video_dual_host.c" \
  "$ROOT/modules/video-dual-card/vdc_policy.c" \
  "$ROOT/modules/video-dual-card/vdc_engine.c" \
  -o "$TMPDIR_TESTS/test_video_dual_host"
"$TMPDIR_TESTS/test_video_dual_host"

echo "Host ASan+UBSan and TSan: modules/gyroflow capture, jobs, power loss, queue and switch (test_gyroflow_host.c)"
for SAN in address,undefined thread; do
  "$CC" -std=c11 -O1 -g -pthread -fsanitize="$SAN" -fno-sanitize-recover=all -Wall -Wextra -Werror \
    -DZ8_GF_HOST_TEST -I"$ROOT/modules/gyroflow/include" \
    "$ROOT/modules/gyroflow/tests/test_gyroflow_host.c" "$ROOT"/modules/gyroflow/el1/z8_gyro_{ols,ibis,stream,embed,jobs}.c \
    -lm -o "$TMPDIR_TESTS/test_gyroflow_host"
  "$TMPDIR_TESTS/test_gyroflow_host"
done

echo "Host ASan+UBSan: pose tensor metadata and workspace"
"$CC" "${ASAN_FLAGS[@]}" -DZ8_WITH_POSE18=1 -I"$ROOT/modules/ai-af" \
  "$ROOT/tests/test_pose18_meta.c" -o "$TMPDIR_TESTS/test_pose18_meta"
"$TMPDIR_TESTS/test_pose18_meta"

echo "Host ASan+UBSan + TSan: pose settings, worker and AF publication"
for san_mode in address,undefined thread; do
  "$CC" -std=c11 -D_POSIX_C_SOURCE=200809L -O1 -g -pthread -fsanitize="$san_mode" \
    -fno-sanitize-recover=all -Wall -Wextra -Werror -DZ8_POSE18_HOST_TEST=1 \
    -I"$ROOT/core/include" -I"$ROOT/modules/pose18/include" -I"$ROOT/modules/pose18/src" \
    "$ROOT/tests/test_pose18_host.c" "$ROOT/modules/pose18/src/z8_pose18_decode.c" \
    "$ROOT/modules/pose18/src/z8_pose18_pupil.c" "$ROOT/modules/pose18/src/z8_pose18_stick.c" \
    -o "$TMPDIR_TESTS/test_pose18_${san_mode}"
  "$TMPDIR_TESTS/test_pose18_${san_mode}"
done

echo "Host ASan+UBSan + TSan: Portrait-AF v2 (A7R6 skeleton, BirdAF dual-path, pupil_roi, CVT1 & Plane 3 live overlay)"
for san_mode in asan tsan; do
  if [[ "$san_mode" == "asan" ]]; then
    SFLAGS=(-fsanitize=address,undefined -fno-sanitize-recover=all)
  else
    SFLAGS=(-fsanitize=thread)
  fi
  "$CC" -std=c11 -D_POSIX_C_SOURCE=200809L -O1 -g -pthread "${SFLAGS[@]}" ${DARWIN_SEC_FLAG[@]+"${DARWIN_SEC_FLAG[@]}"} \
    -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-parameter \
    -DZ8_WITH_POSE18=1 -DZ8_POSE18_HOST_TEST=1 -DZ8_AF_B1_HOST_TEST=1 \
    -DZ8_CV_THRESH_HOST_TEST=1 -DZ8_SUBJ_POLICY_HOST_TEST=1 -DZ8_FC2Z_HOST_TEST=1 -DV71R7_HOST_TEST=1 \
    -I"$ROOT/core/include" \
    -I"$ROOT/core/display/include" \
    -I"$ROOT/core/layer0" \
    -I"$ROOT/core/runtime/ext_menu" \
    -I"$ROOT/core/runtime/lut" \
    -I"$ROOT/modules/pose18/include" \
    -I"$ROOT/modules/c64-slots/src" \
    -I"$ROOT/modules/sq-video/src" \
    -I"$ROOT/modules/filmsim-hdf/src/include" \
    -I"$ROOT/modules/live-photo/src/ui" \
    -I"$ROOT/modules/usb-diag/el1" \
    -I"$ROOT/modules/ai-af" \
    -I"$ROOT/modules/ai-af/include" \
    -I"$ROOT/modules/ai-af/m1" \
    -I"$ROOT/modules/face-priority" \
    -I"$ROOT/modules/face-priority/include" \
    -I"$ROOT/modules/face-priority/integration" \
    -I"$ROOT/modules/face-priority/reid_engine" \
    -I"$ROOT/modules/face-priority/xm6_neupro" \
    -I"$ROOT/modules/face-priority/bodynp" \
    -I"$ROOT/modules/face-priority/ui" \
    "$ROOT/tests/test_portrait_af_v2_host.c" \
    "$ROOT/modules/pose18/src/z8_pose18_decode.c" \
    "$ROOT/modules/pose18/src/z8_pose18_anchor.c" \
    "$ROOT/modules/pose18/src/z8_pose18_pupil.c" \
    "$ROOT/modules/pose18/src/z8_pose18_stick.c" \
    "$ROOT/modules/face-priority/integration/z8_face_c2_zoom.c" \
    "$ROOT/modules/ai-af/z8_hook_b1_af_roi.c" \
    "$ROOT/modules/ai-af/z8_cv_thresh.c" \
    "$ROOT/modules/ai-af/z8_subject_policy_v2.c" \
    "$ROOT/modules/ai-af/z8_people_keep.c" \
    "$ROOT/modules/ai-af/z8_people_link.c" \
    "$ROOT/modules/ai-af/z8_face_geom_v2.c" \
    "$ROOT/modules/face-priority/ui/z8_ai_bluebox.c" \
    "$ROOT/modules/face-priority/ui/z8_enroll_hud_card.c" \
    "$ROOT/modules/face-priority/ui/z8_face_vault.c" \
    "$ROOT/modules/face-priority/ui/z8_face_inspector.c" \
    "$ROOT/modules/face-priority/ui/fp_f2_ui.c" \
    "$ROOT/modules/face-priority/ui/p0_face_grid.c" \
    "$ROOT/modules/face-priority/ui/p0_strict_enroll.c" \
    "$ROOT/modules/face-priority/ui/p0_enroll_plan.c" \
    "$ROOT/modules/face-priority/ui/p0_vault_auto_migrate.c" \
    "$ROOT/modules/face-priority/ui/z8_p0_ux_bridge.c" \
    "$ROOT/core/runtime/ext_menu/ext_cfg.c" \
    -o "$TMPDIR_TESTS/test_portrait_af_v2_${san_mode}"
  "$TMPDIR_TESTS/test_portrait_af_v2_${san_mode}"
done

echo "Host ASan+UBSan: cardless FWEXT storage with the C64 state machine"
"$CC" "${ASAN_FLAGS[@]}" -fno-sanitize-recover=all -I"$ROOT/core/include" \
  "$ROOT/tests/test_fwext_slots.c" "$ROOT/modules/c64-slots/src/slotcard.c" -lz -o "$TMPDIR_TESTS/fwext-slots"
"$TMPDIR_TESTS/fwext-slots"
echo "Host ASan+UBSan: Z8UI dynamic manifest features model (5 & 6 modules, native fallback)"
(cd "$ROOT" && python3 -B - "$TMPDIR_TESTS/features_five_only.c") <<'PY'
import sys
from pathlib import Path
from core.pipeline import features, zone
manifests = zone.load_manifests(Path('.'))
five = ['hs-rate', 'video-dual-card', 'dx-fx', 'gyroflow', 'dx-fx-sim']
Path(sys.argv[1]).write_text(features.generate_c(five, manifests, max_root_rows=20), encoding='utf-8')
PY
"$CC" "${ASAN_FLAGS[@]}" "-Dsection(x)=unused" -DTEST_Z8UI_EXPECT_MENUS=5u -ffunction-sections -fdata-sections \
  -I"$ROOT/core/include" \
  -I"$ROOT/core/display/include" \
  -I"$ROOT/core/font/include" \
  -I"$ROOT/core/layer0" \
  -I"$ROOT/core/runtime/ext_menu" \
  -I"$ROOT/core/ui" \
  -I"$ROOT/modules/c64-slots/src" \
  -I"$ROOT/modules/sq-video/src" \
  -I"$ROOT/modules/filmsim-hdf/src/include" \
  -I"$ROOT/modules/live-photo/src/ui" \
  -I"$ROOT/modules/ai-af" \
  -I"$ROOT/modules/ai-af/include" \
  -I"$ROOT/modules/face-priority" \
  -I"$ROOT/modules/face-priority/include" \
  -I"$ROOT/modules/face-priority/integration" \
  -I"$ROOT/modules/face-priority/reid_engine" \
  -I"$ROOT/modules/face-priority/ui" \
  "$ROOT/tests/test_z8ui_features_host.c" \
  "$ROOT/core/ui/z8_ui.c" \
  "$ROOT/core/ui/root_page.c" \
  "$TMPDIR_TESTS/features_five_only.c" \
  "$ROOT/core/runtime/features/z8_features.c" \
  "${GC_LD_FLAGS[@]}" -o "$TMPDIR_TESTS/test_z8ui_features_host_5"
"$TMPDIR_TESTS/test_z8ui_features_host_5"
(cd "$ROOT" && python3 -B - "$TMPDIR_TESTS/features_five.c") <<'PY'
import sys
from pathlib import Path
from core.pipeline import features, zone
manifests = zone.load_manifests(Path('.'))
manifests['extra-demo'] = {
    'config': {'magic': 'EXDM', 'apply': 'z8_extra_demo_apply', 'values': [{'key': 'on', 'max': 1}]},
    'menu': {'title': 'Extra Toggle', 'help': 'Overflow test row past 14.', 'key': 'on'},
}
six = ['hs-rate', 'video-dual-card', 'dx-fx', 'gyroflow', 'dx-fx-sim', 'extra-demo']
Path(sys.argv[1]).write_text(features.generate_c(six, manifests, max_root_rows=20), encoding='utf-8')
PY
"$CC" "${ASAN_FLAGS[@]}" "-Dsection(x)=unused" -ffunction-sections -fdata-sections \
  -I"$ROOT/core/include" \
  -I"$ROOT/core/display/include" \
  -I"$ROOT/core/font/include" \
  -I"$ROOT/core/layer0" \
  -I"$ROOT/core/runtime/ext_menu" \
  -I"$ROOT/core/ui" \
  -I"$ROOT/modules/c64-slots/src" \
  -I"$ROOT/modules/sq-video/src" \
  -I"$ROOT/modules/filmsim-hdf/src/include" \
  -I"$ROOT/modules/live-photo/src/ui" \
  -I"$ROOT/modules/ai-af" \
  -I"$ROOT/modules/ai-af/include" \
  -I"$ROOT/modules/face-priority" \
  -I"$ROOT/modules/face-priority/include" \
  -I"$ROOT/modules/face-priority/integration" \
  -I"$ROOT/modules/face-priority/reid_engine" \
  -I"$ROOT/modules/face-priority/ui" \
  "$ROOT/tests/test_z8ui_features_host.c" \
  "$ROOT/core/ui/z8_ui.c" \
  "$ROOT/core/ui/root_page.c" \
  "$TMPDIR_TESTS/features_five.c" \
  "$ROOT/core/runtime/features/z8_features.c" \
  "${GC_LD_FLAGS[@]}" -o "$TMPDIR_TESTS/test_z8ui_features_host"
"$TMPDIR_TESTS/test_z8ui_features_host"

echo "Host ASan+UBSan: Z8UI LiveView release-pending transition & shared font init retry (test_z8ui_lifecycle_host.c)"
"$CC" "${ASAN_FLAGS[@]}" -DV71R7_HOST_TEST=1 \
  -I"$ROOT/core/include" \
  -I"$ROOT/core/display/include" \
  -I"$ROOT/core/font/include" \
  -I"$ROOT/core/ui" \
  -I"$ROOT/modules/live-photo/src/ui" \
  -I"$ROOT/modules/face-priority/ui" \
  "$ROOT/tests/test_z8ui_lifecycle_host.c" \
  "$ROOT/core/ui/z8ui_shared_host.c" \
  "$ROOT/modules/face-priority/ui/z8_face_lvgl_bridge.c" \
  -o "$TMPDIR_TESTS/test_z8ui_lifecycle_host"
"$TMPDIR_TESTS/test_z8ui_lifecycle_host"

for live_flag in -DZ8_NO_LIVE_PHOTO=1 -UZ8_NO_LIVE_PHOTO; do
  "$CC" "${ASAN_FLAGS[@]}" "$live_flag" "$ROOT/tests/test_media_dispatch_host.c" \
    "$ROOT/core/runtime/media/dispatch.c" -o "$TMPDIR_TESTS/test_media_dispatch_host"
  "$TMPDIR_TESTS/test_media_dispatch_host"
done

echo "Host ASan+UBSan: modules/card-wav adapter, burst types A-E, Live Photo hook, relocated IDs and WAV/profile codec (test_card_wav_host.c)"
"$CC" "${ASAN_FLAGS[@]}" -DCARD_WAV_HOST_TEST=1 \
  -I"$ROOT/core/include" \
  -I"$ROOT/modules/card-wav/src" \
  "$ROOT/tests/test_card_wav_host.c" \
  "$ROOT/modules/card-wav/src/adapter.c" \
  "$ROOT/modules/card-wav/src/picker.c" \
  "$ROOT/modules/card-wav/src/mark2_import.c" \
  "$ROOT/modules/card-wav/src/profile.c" \
  -o "$TMPDIR_TESTS/test_card_wav_host"
"$TMPDIR_TESTS/test_card_wav_host"

echo "Host ASan+UBSan+TSan: modules/mf-confirm gate, Route B/A signal, meter, HUD and runtime (test_mf_*_host.c)"
"$CC" "${ASAN_FLAGS[@]}" -DV71R7_HOST_TEST=1 -pthread \
  -I"$ROOT/core/include" -I"$ROOT/modules/mf-confirm/include" \
  "$ROOT/tests/test_mf_confirm_gate_host.c" \
  "$ROOT/modules/mf-confirm/src/mf_confirm_gate.c" \
  -o "$TMPDIR_TESTS/test_mf_confirm_gate_host"
"$TMPDIR_TESTS/test_mf_confirm_gate_host"

"$CC" "${TSAN_FLAGS[@]}" -DV71R7_HOST_TEST=1 -pthread \
  -I"$ROOT/core/include" -I"$ROOT/modules/mf-confirm/include" \
  "$ROOT/tests/test_mf_confirm_gate_host.c" \
  "$ROOT/modules/mf-confirm/src/mf_confirm_gate.c" \
  -o "$TMPDIR_TESTS/test_mf_confirm_gate_host_tsan"
"$TMPDIR_TESTS/test_mf_confirm_gate_host_tsan"

"$CC" "${ASAN_FLAGS[@]}" -DV71R7_HOST_TEST=1 \
  -I"$ROOT/modules/mf-confirm/include" \
  "$ROOT/tests/test_mf_signal_host.c" \
  "$ROOT/modules/mf-confirm/src/mf_signal.c" \
  -o "$TMPDIR_TESTS/test_mf_signal_host"
"$TMPDIR_TESTS/test_mf_signal_host"

"$CC" "${ASAN_FLAGS[@]}" -DV71R7_HOST_TEST=1 \
  -I"$ROOT/modules/mf-confirm/include" \
  "$ROOT/tests/test_mf_meter_host.c" \
  "$ROOT/modules/mf-confirm/src/mf_meter.c" \
  -o "$TMPDIR_TESTS/test_mf_meter_host"
"$TMPDIR_TESTS/test_mf_meter_host"

"$CC" "${ASAN_FLAGS[@]}" -DV71R7_HOST_TEST=1 \
  -I"$ROOT/core/include" -I"$ROOT/modules/mf-confirm/include" -I"$ROOT/core/display/include" \
  "$ROOT/tests/test_mf_hud_host.c" \
  "$ROOT/modules/mf-confirm/src/mf_confirm_gate.c" \
  "$ROOT/modules/mf-confirm/src/mf_signal.c" \
  "$ROOT/modules/mf-confirm/src/mf_meter.c" \
  "$ROOT/modules/mf-confirm/src/mf_hud.c" \
  "$ROOT/modules/mf-confirm/src/mf_runtime.c" \
  "$ROOT/core/display/scene.c" "$ROOT/core/display/memory.c" "$ROOT/core/display/fx_glyph_export.c" \
  -o "$TMPDIR_TESTS/test_mf_hud_host"
"$TMPDIR_TESTS/test_mf_hud_host"

echo "Host ASan+UBSan+TSan: core Layer 0 Y-plane tap accessor (test_layer0_tap_host.c)"
"$CC" "${ASAN_FLAGS[@]}" -DV71R7_HOST_TEST=1 -pthread \
  -I"$ROOT/core/include" -I"$ROOT/core/layer0" \
  "$ROOT/tests/test_layer0_tap_host.c" \
  -o "$TMPDIR_TESTS/test_layer0_tap_host"
"$TMPDIR_TESTS/test_layer0_tap_host"

"$CC" "${TSAN_FLAGS[@]}" -DV71R7_HOST_TEST=1 -pthread \
  -I"$ROOT/core/include" -I"$ROOT/core/layer0" \
  "$ROOT/tests/test_layer0_tap_host.c" \
  -o "$TMPDIR_TESTS/test_layer0_tap_host_tsan"
"$TMPDIR_TESTS/test_layer0_tap_host_tsan"

SUITES="$(grep -oE 'test_[a-z0-9_]+\.c"' "${BASH_SOURCE[0]}" | sort -u | wc -l | tr -d ' ')"
echo "ALL $SUITES HOST C11 ASAN+UBSAN+TSAN TEST SUITES AND THE XM6 BRIDGE TESTS PASSED!"
