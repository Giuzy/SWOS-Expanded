#!/usr/bin/env bash
# Player value model of match_sim.c (pure helpers only). The rest of match_sim.c needs OG globals and functions; they
# are never called by this test, so the link is completed with generated placeholder definitions for exactly the
# symbols the linker reports as undefined (no real definition is replaced: only unresolved names get a placeholder).
set -eu
cd "$(dirname "$0")/.."
CC="${CC:-cc}"
DIR="$(mktemp -d)"
trap 'rm -rf "$DIR"' EXIT
"$CC" -std=gnu11 -DSWOS_SDL_BUILD=1 -DSWOS_WORLDS=1 -Iinclude -c src/match_sim.c -o "$DIR/ms.o" -w
"$CC" -std=gnu11 -Wall -Wextra -DSWOS_SDL_BUILD=1 -DSWOS_WORLDS=1 -Iinclude -c tests/test_expanded_player_value.c -o "$DIR/t.o"
: > "$DIR/stubs.c"
for round in 1 2 3; do
  "$CC" "$DIR/t.o" "$DIR/ms.o" $( [ -f "$DIR/stubs.o" ] && echo "$DIR/stubs.o" ) -o "$DIR/pv" >"$DIR/link.txt" 2>&1 && break || true
  grep -o "undefined reference to \`[A-Za-z0-9_]*'" "$DIR/link.txt" | sed "s/.*\`//; s/'//" | sort -u > "$DIR/names.txt"
  [ -s "$DIR/names.txt" ] || { cat "$DIR/link.txt"; exit 1; }
  while read -r n; do printf 'char %s[65536];\n' "$n" >> "$DIR/stubs.c"; done < "$DIR/names.txt"
  "$CC" -c "$DIR/stubs.c" -o "$DIR/stubs.o" -w
done
"$DIR/pv"
