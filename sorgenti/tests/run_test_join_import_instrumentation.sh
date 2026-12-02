#!/usr/bin/env bash
# These are static link/wiring checks, not native match or cup runtime PASS.
set -euo pipefail
cd "$(dirname "$0")/../.."
grep -q 'void DIY_WorldAuditStandingsAtMenu(void)' sorgenti/src/diy_competition.c
grep -q 'DIY_WorldAuditStandingsAtMenu();' sorgenti/src/diy_competition.c
grep -q 'ExpandedWorldLive_Table(country,division,world,32u,&found)' sorgenti/src/diy_competition.c
# 02/12/2026: the old F10/F12 import pages were replaced on purpose by the single OG-only F12 dashboard (5b8114dd,
# 9e917290): their on-screen strings are no longer checked; the audit functions and the rejection tracking still are.
grep -q 'track_rejection(t,file,LIVE_IMPORT_OUTSIDE)' sorgenti/src/expanded_world_live_adapter.c
grep -q 'track_rejection(t,file,LIVE_IMPORT_UNSUPPORTED_DIVISION)' sorgenti/src/expanded_world_live_adapter.c
grep -q 'new witnessed OG matches' sorgenti/src/career_init.c
echo 'JOIN_STANDINGS_AUDIT_STATIC=PASS'
echo 'OG_CUP_AUDIT_STATIC=PASS'
echo 'JOIN_STANDINGS_AUDIT_WINDOWS_RUNTIME=NOT_TESTED'
echo 'OG_CUP_UNEMPLOYED_RUNTIME=NOT_TESTED'
