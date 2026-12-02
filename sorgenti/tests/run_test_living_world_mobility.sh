#!/usr/bin/env bash
# Native SWOS fixture pairings plus four connected divisions / 70 years.
set -euo pipefail
# 02/12/2026 -- RETIRED, not failing silently: this test drove the LWE's own 70-year division mobility, and the LWE
# generator is OFF by design in the OG-only world (src/expanded_world_live.c: "NO LWE fixtures, scores, friendlies,
# tables or mobility"; CE + OG are the only authors). It already failed on HEAD before the capacity work (Table() of
# a world with no LWE fixtures). Its job is covered by run_test_expanded_world_live.sh (WORLD_LIVE_OG_ONLY_CONTRACT)
# and the CE multi-year cycle (run_test_expanded_ce_world_cycle.sh). SWOS_RUN_RETIRED_LWE_TEST=1 runs it anyway.
if [ "${SWOS_RUN_RETIRED_LWE_TEST:-0}" != "1" ]; then
  echo "LWE_MOBILITY_70Y=RETIRED_BY_DESIGN (LWE off in the OG-only world; see run_test_expanded_world_live.sh and the CE cycle)"
  exit 0
fi
cd "$(dirname "$0")/.."
CC="${CC:-gcc}"
DIR="$(mktemp -d)"
trap 'rm -rf "$DIR"' EXIT
COMMON=(-std=c11 -O2 -Wall -Wextra -Werror -DSWOS_SDL_BUILD -Iinclude -DFIXTURE_DATA_C=1)
"$CC" "${COMMON[@]}" -Wno-unused-but-set-variable -DMJSON_REALLOC=realloc -include stdlib.h -c src/mjson.c -o "$DIR/mjson.o"
"$CC" "${COMMON[@]}" -Wno-type-limits -c src/miniz_impl.c -o "$DIR/miniz.o"
"$CC" "${COMMON[@]}" src/expanded_world_time.c src/expanded_world_ledger.c \
  src/fixture_data.c src/fixture_rounds.c src/expanded_world_live.c \
  tests/native_fixture_table_ref.c tests/test_living_world_mobility.c \
  "$DIR/mjson.o" "$DIR/miniz.o" -o "$DIR/world_mobility"
"$DIR/world_mobility"
