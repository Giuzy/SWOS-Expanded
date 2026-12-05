#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")/.."
CC="${CC:-cc}"
DIR="$(mktemp -d)"
trap 'rm -rf "$DIR"' EXIT
"$CC" -std=c11 -Wall -Wextra -Werror -DSWOS_WORLDS=1 -DSWOS_SDL_BUILD=1 -Iinclude tests/test_team_source_route.c -o "$DIR/team_source_route"
"$DIR/team_source_route"
