#!/usr/bin/env bash
# Pure C test of the per-competition player discipline. NOT a Windows/gameplay test.
set -eu
cd "$(dirname "$0")/.."
CC="${CC:-cc}"
DIR="$(mktemp -d)"
trap 'rm -rf "$DIR"' EXIT
"$CC" -std=c11 -O1 -Wall -Wextra -Werror -Iinclude src/expanded_ce_player_discipline.c tests/stub_quick_events.c src/expanded_player_identity.c tests/test_expanded_ce_player_discipline.c -o "$DIR/t"
"$DIR/t"
