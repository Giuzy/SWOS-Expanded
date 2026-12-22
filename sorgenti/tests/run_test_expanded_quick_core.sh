#!/usr/bin/env bash
# Core helpers of the QUICK CE model on the real source file; the OG symbols the rest of the file needs are never
# called, so the link is completed with placeholder definitions for exactly the names reported as undefined.
set -eu
cd "$(dirname "$0")/.."
CC="${CC:-cc}"
DIR="$(mktemp -d)"
SDL_INC=""
for d in "$(sdl2-config --prefix 2>/dev/null || true)/include/SDL2" /mingw64/include/SDL2 /usr/include/SDL2 /c/msys64/mingw64/include/SDL2; do
  if [ -f "$d/SDL.h" ]; then SDL_INC="-I$d"; break; fi
done
trap 'rm -rf "$DIR"' EXIT
"$CC" -std=gnu11 -DSWOS_SDL_BUILD=1 -DSWOS_WORLDS=1 -Iinclude $SDL_INC -DSDL_MAIN_HANDLED -c tests/test_expanded_quick_core.c -o "$DIR/t.o" -w
: > "$DIR/stubs.c"
for round in 1 2 3 4; do
  "$CC" "$DIR/t.o" $( [ -f "$DIR/stubs.o" ] && echo "$DIR/stubs.o" ) -lm -o "$DIR/q" >"$DIR/link.txt" 2>&1 && break || true
  grep -o "undefined reference to \`[A-Za-z0-9_]*'" "$DIR/link.txt" | sed "s/.*\`//; s/'//" | sort -u > "$DIR/names.txt"
  [ -s "$DIR/names.txt" ] || { cat "$DIR/link.txt"; exit 1; }
  while read -r n; do printf 'char %s[65536];\n' "$n" >> "$DIR/stubs.c"; done < "$DIR/names.txt"
  "$CC" -c "$DIR/stubs.c" -o "$DIR/stubs.o" -w
done
"$DIR/q"
