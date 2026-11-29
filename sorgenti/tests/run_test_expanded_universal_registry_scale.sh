#!/usr/bin/env bash
# Opt-in scale test; never edits user saves, no new toolchain.
set -eu
cd "$(dirname "$0")/.."
CC="${CC:-cc}"
DIR="$(mktemp -d)"
trap 'rm -rf "$DIR"' EXIT
"$CC" -O2 -std=c11 -Wall -Wextra -Werror -pedantic -Iinclude \
  src/expanded_world_time.c tests/test_expanded_universal_registry_scale.c \
  -o "$DIR/registry_scale"
"$DIR/registry_scale"
