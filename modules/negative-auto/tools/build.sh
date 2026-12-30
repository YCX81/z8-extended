#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail
out=${1:?usage: build.sh PATH_TO_ENGINE}
[[ "$out" = /* ]] || out="$PWD/$out"
cd "$(dirname "$0")/.."
"${CC:-cc}" -std=c11 -O2 -fstack-protector-strong -D_FORTIFY_SOURCE=2 -Wall -Wextra -Werror \
 -I. -I../lut-3d/lut_menu -I../lut-3d/lut_core -I../../core/layer0 -I../../core/include -DV71R7_HOST_TEST \
 tools/engine.c sample.c native.c print.c meter.c detect.c ../lut-3d/lut_core/cube.c -o "$out"
