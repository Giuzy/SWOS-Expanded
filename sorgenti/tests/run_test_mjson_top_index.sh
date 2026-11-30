#!/usr/bin/env bash
# v00.13.376 mjson top-level index == plain mjson_find. Isolated C.
set -eu
cd "$(dirname "$0")/.."
CC="${CC:-cc}"
DIR="$(mktemp -d)"
trap 'rm -rf "$DIR"' EXIT
"$CC" -std=c11 -O2 -Wall -Wextra -Iinclude src/mjson.c tests/test_mjson_top_index.c -o "$DIR/t"
"$DIR/t"
