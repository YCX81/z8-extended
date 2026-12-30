#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
export NEG_FIXTURES="$tmp"
python3 tests/jpg-fixtures.py "$tmp"
flags=(-I. -I../lut-3d/lut_core -I../lut-3d/lut_menu -I../../core/layer0 -I../../core/include -DV71R7_HOST_TEST -DZ8_NEGATIVE_AUTO -D_GNU_SOURCE -std=c11 -O1 -g -Wall -Wextra -Wno-unused-function -Wno-unused-parameter -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
if [[ "$(uname -s)" == Darwin ]]; then
    flags+=("-Dsection(x)=unused")
fi
"${CC:-clang}" "${flags[@]}" *.c ../lut-3d/lut_core/cube.c ../lut-3d/lut_menu/*.c -o "$tmp/menu"
"$tmp/menu"
