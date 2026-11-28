#!/usr/bin/env bash
# Pure C test of the generic constrained group draw. NOT a Windows/gameplay test.
set -eu
cd "$(dirname "$0")/.."
CC="${CC:-cc}"
DIR="$(mktemp -d)"
trap 'rm -rf "$DIR"' EXIT
"$CC" -std=c11 -O1 -Wall -Wextra -Werror -Iinclude src/expanded_ce_draw.c tests/test_expanded_ce_draw.c -o "$DIR/t"
"$DIR/t"
