#!/usr/bin/env bash
# 70 fully archived consecutive seasons, original SWOS fixture tables.
# Isolated C harness. Does NOT load the full Windows career manager state.
set -euo pipefail
# 02/12/2026 -- RETIRED: this drives 70 seasons of the Living World Engine's own fixtures, which are OFF by design in
# the OG-only world (src/expanded_world_live.c: "NO LWE fixtures, scores, friendlies, tables or mobility"). It already
# failed on HEAD before the capacity work. Coverage: run_test_expanded_ce_world_cycle.sh (CE multi-year cycle, real
# catalogue) and run_test_expanded_world_live.sh (OG-only contract). SWOS_RUN_RETIRED_LWE_TEST=1 runs it anyway.
if [ "${SWOS_RUN_RETIRED_LWE_TEST:-0}" != "1" ]; then
  echo "LWE_SYNTHETIC_70Y=RETIRED_BY_DESIGN (LWE off; see the CE multi-year cycle)"
  exit 0
fi
cd "$(dirname "$0")/.."
CC="${CC:-gcc}"
DIR="$(mktemp -d)"
trap 'rm -rf "$DIR"' EXIT
echo "[build] isolated Living World Engine 70-season stress binary"
# Keep strict warnings-as-errors for our engine and tests. The bundled
# upstream mjson/miniz have known legacy warnings under GCC 16.2; compile
# those TWO vendor units separately with only their warning categories
# disabled. Never disable diagnostics for expanded_world_live.c.
COMMON=(-std=c11 -O2 -Wall -Wextra -Werror -DSWOS_SDL_BUILD -Iinclude -DFIXTURE_DATA_C=1)
# In this isolated harness mjson uses the C runtime realloc() instead of
# the game's swos_io_realloc() allocation shim, which is intentionally NOT
# linked into the standalone world test. This is restricted to mjson.o only.
"$CC" "${COMMON[@]}" -Wno-unused-but-set-variable -DMJSON_REALLOC=realloc -include stdlib.h -c src/mjson.c -o "$DIR/mjson.o"
"$CC" "${COMMON[@]}" -Wno-type-limits -c src/miniz_impl.c -o "$DIR/miniz.o"
"$CC" "${COMMON[@]}" \
  src/expanded_world_time.c src/expanded_world_ledger.c \
  src/fixture_data.c src/fixture_rounds.c \
  src/expanded_world_live.c tests/native_fixture_table_ref.c \
  tests/test_living_world_70.c \
  "$DIR/mjson.o" "$DIR/miniz.o" -o "$DIR/living_world_70"
echo "[run] simulate 70 completed native-league seasons without rendering"
"$DIR/living_world_70"
