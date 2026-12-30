#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail
ref=
if [[ $# -gt 0 ]]; then ref=$(realpath "$1"); fi
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
flags=(-std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
extra=()
if [[ -n $ref ]]; then
  "${CC:-clang}" "${flags[@]}" -I"$ref" -c tests/legacy.c -o "$tmp/legacy.o"
  for file in meter negative; do
    "${CC:-clang}" "${flags[@]}" -I"$ref" -c "$ref/$file.c" -o "$tmp/$file.o"
  done
  extra=(-DCOMPARE_LEGACY "$tmp/legacy.o" "$tmp/meter.o" "$tmp/negative.o")
fi
"${CC:-clang}" "${flags[@]}" -I. -I../lut-3d/lut_core -I../../core/layer0 -I../../core/include -DV71R7_HOST_TEST -DZ8_NEGATIVE_AUTO tests/check-math.c print.c native.c meter.c detect.c ../lut-3d/lut_core/cube.c ${extra[@]+"${extra[@]}"} -o "$tmp/check"
"$tmp/check"
