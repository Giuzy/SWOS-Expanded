#!/usr/bin/env bash
# v00.13.376 fast CAR emitters == mjson_printf (byte-identical). Isolated C.
set -eu
cd "$(dirname "$0")/.."
CC="${CC:-cc}"
DIR="$(mktemp -d)"
trap 'rm -rf "$DIR"' EXIT
"$CC" -std=c11 -O2 -Wall -Wextra -Iinclude src/mjson.c tests/test_save_fast_emit.c -o "$DIR/t"
"$DIR/t"
