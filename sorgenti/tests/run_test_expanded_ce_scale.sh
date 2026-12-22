#!/usr/bin/env bash
# v00.13.376 CE scale benchmark (synthetic registry 30k-1.2M, real CAR insert, real indexed readers).
# promotion/relegation, blocks, UL01) + REAL registry/RunDue + REAL CAR
# module. Only the OG match result and the disk are mocked: NOT a Windows
# build or gameplay test.
set -eu
cd "$(dirname "$0")/.."
CC="${CC:-cc}"
DIR="$(mktemp -d)"
trap 'rm -rf "$DIR"' EXIT
SDL_INC=""
for d in "$(sdl2-config --prefix 2>/dev/null || true)/include/SDL2" \
         /mingw64/include/SDL2 /usr/include/SDL2 /c/msys64/mingw64/include/SDL2; do
  if [ -f "$d/SDL.h" ]; then SDL_INC="-I$d"; break; fi
done
"$CC" -std=c11 -Wall -Wextra -Werror -Wno-unused-but-set-variable \
  -DSWOS_SDL_BUILD=1 -DSWOS_WORLDS=1 -Iinclude \
  -c src/mjson.c -o "$DIR/mjson.o"
"$CC" -std=c11 -O2 -Wall -Wextra -Werror -Wno-format-truncation -DSWOS_SDL_BUILD=1 -DSWOS_WORLDS=1 \
  -DSDL_MAIN_HANDLED -Iinclude $SDL_INC \
  src/expanded_world_time.c -DEXP_INTL_NO_IO src/expanded_international_windows.c src/expanded_ce_admin.c src/expanded_car_compact.c \
  src/expanded_edition_archive.c src/expanded_universal_car.c \
  src/expanded_ce_rules.c src/expanded_ce_geo.c src/expanded_ce_table.c src/expanded_ce_discipline.c src/expanded_ce_engine.c src/expanded_ce_player_discipline.c tests/stub_quick_events.c src/expanded_player_identity.c src/expanded_ce_draw.c src/expanded_fifa_ranking.c src/expanded_ce_calendar_validator.c \
  src/expanded_universal_date_planner.c src/expanded_ce_viewer.c -DEXP_CE_VIEWER_PURE=1 \
  tests/test_expanded_ce_scale.c "$DIR/mjson.o" -lm $( [ "${OS:-}" = Windows_NT ] && echo -lpsapi ) -o "$DIR/ce_scale"
"$DIR/ce_scale"
