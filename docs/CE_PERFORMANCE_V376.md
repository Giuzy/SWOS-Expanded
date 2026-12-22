# RG-CE-FORWARD-PERF / RG-CE-SAVE-SCALE — v00.13.376 (30/11/2026)

User request 30/11/2026: structural CE optimization for 1.0–1.2 M matches per game year. The work builds on the v367 indices, the v373 shared matchday order, the v374 economic rank and the v375 measured audit and plan.

**Base.** The local tree is v374 (`f1408a93`). Remote v375 (`7e17f64f`) changes `match_sim.c`, `test_expanded_universal_live.c` and three guides. The fast-forward needs user authorization, because the agent does not merge or pull. None of the files touched here conflict with v375 except the live test stub. Pointers in `REGRESSION_HISTORY_AND_DEPENDENCIES.md` and `COMPETITION_ENGINE_IMPLEMENTATION_GUIDE.md` go in after the fast-forward.

## What was already there (reused, not rewritten)

v367 introduced several indices:
- the per-pass edition index (`tick_rows`, positions valid while `position_revision` is unchanged);
- the catalog key index (`ExpandedUniversal_Catalog_Roster` with bsearch);
- the merge insert;
- indexed `ExpandedUniversal_Find`;
- the collision date index;
- reduced logging.

Other existing pieces:
- v286–v292: asynchronous CAR worker, immutable snapshot, Zstd, roster block cache.
- v373: the matchday planner.
- v374: the economic rank from the canonical CE table.

## Implemented (source + isolated tests + Windows build; gameplay not proven)

1. **Derived stage index** (`expanded_ce_engine.c`, hook `ExpCeTable_SetRowsHook`).
   - It maps (edition, stage) to the event ids of the stage's fixtures.
   - The CE maintains it when it inserts or prunes through the host.
   - It is rebuilt from the registry when the registry changed by any other path (pointer, count or layout revision).
   - If an id is not found, the reader falls back to the original full scan.
   - Readers get positions sorted in registry order, so the iteration order is identical to the full scan.
   - Readers moved to it:
     - `ExpCeTable_Compute` (rows, H2H mini-tables, discipline, ranking shoot-outs, opponents' totals);
     - `ExpCeTable_StageComplete`;
     - `ExpCeTie_Resolve`;
     - `ExpCeTie_MatchContext`.
   - Every caller benefits: canonical tables, economic rank (`exp_live_economic`), phase completion in `ExpCe_Tick`, qualifiers and knockout resolution.
   - It is never written to the CAR and is never an authority.
2. **Incremental insertion proof** (`expanded_universal_car.c`, `fast_insert`).
   - It replaces the per-insert full backup copy plus the O(N log N) `ValidateRestore` with an equivalent proof of the new rows:
     - ids are absent (indexed `Find`);
     - fixture-key hashes and (day, world, club) hashes are absent, using derived sets rebuilt on any other mutation (reschedule, prune, restore, revision change);
     - the new rows are unique among themselves.
   - After the proof, an in-place backward merge (fixtures and ledger by id, events in chronological order) adds the rows.
   - Any hash hit (a real duplicate or a 64-bit collision) takes the original slow path with the complete proof, so accept/reject is unchanged.
   - `SWOS_CAR_FULL_INSERT_PROOF=1` forces the old path for comparison.
3. **Player-discipline index** (`expanded_ce_player_discipline.c`).
   - Hash heads (edition, team) with per-record next links: `find`, `ExpPd_Suspended` and `ExpPd_Serve` no longer scan every record of every competition.
   - Results are returned in ascending record order (the original order).
   - The index is rebuilt after decode or reset, or when undo shrinks the array.
   - PD01/DS01/PI01 responsibilities are unchanged.
4. **Roster by raw team number** (`ExpandedUniversalCatalog_RosterByRaw`).
   - 65,536-entry first-match table, verified on use, freed on catalog reset, falling back to the original scan.
   - **Person by national slot** (`ExpPid_ForNational`): sorted key array with binary search.
5. **One matchday planning per CPU fixture** (`expanded_universal_native_match.c`).
   - The order proven in `NativePrepare` is kept for the immediately following unattended run of the same event.
   - Manager matches (interactive) still re-plan after possible edits.
   - Historical and administrative fixtures are unaffected.
6. **Exclusive profile.**
   - One aggregated line per FORWARD: `[universal-perf] MATCH_PROFILE rules_tie / economic / prepare / og_run / witness_identity / execute_total` (count and mean µs).
   - Never one line per match.

## Measured (isolated, `-O2`, Windows MinGW, synthetic registry; NOT an OG simulation benchmark)

`tests/run_test_expanded_ce_scale.sh`:
- 20-club double round-robin stages with hashed event ids, inserted through the real CAR insert.
- Tables computed with the real reader.
- Indexed results are asserted equal to the full scan.

| fixtures | insert per stage | table full scan | table indexed | tie context |
|---:|---:|---:|---:|---:|
| 30,400 | 0.51 ms | 0.25 ms | 0.078 ms | 0.011 ms |
| 100,320 | 0.92 ms | 0.50 ms | 0.078 ms | 0.011 ms |
| 300,200 | 1.93 ms | 1.13 ms | 0.078 ms | 0.012 ms |
| 600,400 | 3.56 ms | 2.63 ms | 0.094 ms | 0.012 ms |
| 1,199,660 | 7.49 ms | 5.38 ms | 0.109 ms | 0.011 ms |

The insert figure is the mean while the registry grows. The previous path also paid `ValidateRestore` per insert: 642 ms at 1.2 M (`registry_scale`), plus a full copy.

PD `Suspended` lookup: 0.15 µs with 32,000 and with 320,000 records (independent of size).

## Not done / open (with reasons)

- **A. Truly incremental standings rows.** The canonical table is still computed from the stage's results. Its cost is now proportional to the stage (its fixtures), not to the world, which is the OG principle the request asks for. Persistent incremental rows would add a second state that must match the canonical computation, so they were not added.
- **D. Economic price cache.** Not added. With the stage index the remaining work is about 20 rosters × 16 price reads per table match, which is small. It is to be measured with the new profile before caching, because a cache needs invalidation on transfers and roster changes.
- **F. Strength cache.** The forced dirty flags are kept (v367 fix for zero cached values). Recomputing is about 16 records per side. Selective invalidation needs a writer and reader audit of every roster, tactics and availability change, and is not done blind.
- **Manager-fixture lookup** (`ExpandedUniversal_NextForClub`): still O(N) per civil day. A club index would be the next step.
- **Reschedule** still uses the full backup and proof (rare path).
- **H. Archive.** The existing summary archive and prune were not changed. The prune now updates the stage index incrementally.
- **K. Saves.** No policy change. The proposal of a checkpoint every 30 game days instead of the 512 / 1000 / 4000 count thresholds needs the user's explicit choice: the employed cadence, the unemployed cadence and what replaces the count thresholds. The mandatory CLAIMED/COMPLETED barriers stay untouched.
- **L.** No new concurrency.
- **Not run:** the real OG 1.2 M-match benchmark (needs a full world) and a gameplay FORWARD measurement on Windows, which will come from the new MATCH_PROFILE line.

## Tests

- New `ce_scale` (equivalence plus timing).
- All expanded/CE suites: see the result in the thread report.

## RG-T still to run on Windows

- FORWARD p50/p95/max with MATCH_PROFILE against v374/v375.
- SAVE/CONTINUE (the index and sets are rebuilt from the registry).
- Club change, CT, cups, qualifications, multi-season.

## Integration 30/11 (second and third user messages)

7. **Journals without memmove.**
   - `expanded_ce_player_discipline.c` (2,048 entries) and `expanded_player_identity.c` (16,384) now use ring journals with O(1) push and pop. The oldest entry is overwritten exactly as the former memmove dropped it.
   - The "already applied" lists use the new header-only `expanded_recent_set.h`: a ring plus an open-addressing table with backward-shift deletion, giving O(1) insert, lookup and removal.
   - These lists were 256 / 4,096 entries searched linearly at every match.
   - Rollback (undo of the latest event), deduplication and anti-replay semantics are unchanged.
   - Test `player_identity`:
     - 10,000 entries (newest 4,096 remembered, older forgotten);
     - selective removal;
     - 20,000 recorded matches with exact undo of the last one;
     - no double update of a recent event.
8. **RAM of the insertion proof.**
   - The club-day set holds only days at or after the civil clock at build time.
   - A row earlier than that takes the full proof.
9. **Compiler** (`ce_scale`, MinGW GCC 16.2, 1.2 M; three runs one after another, single thread):

   | variant | insert per stage | table indexed |
   |---|---:|---:|
   | `-O2` (current) | 7.86 ms | 0.109 ms |
   | `-O3` | 7.40 ms | 0.109 ms |
   | `-O2 -flto` | 7.54 ms | 0.109 ms |

   The differences are within the run-to-run noise (about 5%), so `-O2` is kept.
   - PGO was not tried: it needs a representative gameplay profile run, which is not available here.
   - No `-march`/fast-math (portable build for older PCs).

## Attempts that did not help (do not repeat)

- **32-bit fingerprints in the insertion sets** (to halve RAM): with 1.2 M rows about 1 new row in 3,000 collides. With roughly 1,140 hashes per stage that is about 30% of the inserts sent to the full proof (642 ms each); the benchmark slowed beyond 10 minutes. Reverted to 64-bit.
- **`-O3` / LTO:** no measurable gain on the CE paths (above).

## Still to do from the 30/11 mandates (not started or analysis only)

- **Event-queue lifecycle** (only editions with a relevant event):
  - The tick still visits every live edition.
  - Its per-edition checks now use the stage index.
  - A queue needs the wake-up date of every state (draw days, windows, expiry, dependencies) to be proven complete, so nothing has been changed blind.
- **Fixture storage:**
  - Insertions still keep the registry sorted by event id, using a backward merge that moves about N/2 rows per stage insert. That is about 24 s across a full season at 1.2 M.
  - The next structural step is append-only rows plus a hash id index. Find, validation and CAR readers depend on the sorted layout, so it needs its own RG precheck.
- **OG QUICK internals, precalculation, SIMD:**
  - Not started.
  - The measured inner QUICK cost was about 0.28 ms (v374) against about 4.8 ms for the whole CE path.
  - The CE path must first be re-measured on Windows with MATCH_PROFILE.
- **Incremental CAR persistence** (roster differences against a verified base): any CAR format or save-policy change needs the user's approval.
- **Screen-only work during FORWARD:** to be audited with MATCH_PROFILE / FORWARD_BREAKDOWN.
- No new parallelization: the existing CAR worker is unchanged.
- **Real target 0.05–0.10 ms per match:** not measured. Isolated CE reader costs are now in the 0.01–0.1 ms range per call.

## DIAGNOSTICA_SESSIONE_3 (Windows, v376, 30/11/2026): the real cost per CPU match

The `MATCH_PROFILE` lines of RUN1 (about 250 matches per FORWARD) show where the time goes. FORWARD took about 0.9 s per game week. Mean µs per match:

| section | v376 |
|---|---:|
| rules + tie context | 0.6 |
| economic rank | 19–20 |
| **prepare** | **2,450–2,620** |
| OG run (QUICK + adapter) | 610 |
| witness + identity | 5–7 |
| execute total | 3,100–3,270 |

- The fast insert was used (`INSERT_TIMING fast=1`, 0–4 ms).
- `[player-identity] BUILT persons=3376 linked=1754 national_only=1597 to_verify=25`.

**Cause of the prepare cost (V, source):**
- The squad-extras module (`squad_extras.c`) kept only 8 club blocks in a round-robin cache.
- In a world FORWARD almost every match missed it and re-read that club's extras JSON (`DataJson_LoadTeamExtras`), through the matchday planner and the bench readers.
- **Fix:** every club block stays resident, direct-indexed by team number per world (OG principle: data in memory, numeric index). That is 512 KB of pointers per world plus about 0.6 KB per club actually used, freed at `SquadExtras_Reset`.
- The departures generation check is unchanged.
- **Expected:** prepare drops to the planner's own work. NOT measured yet: it needs session 4.

## Save policy (user decision 30/11/2026)

- **Unemployed:** the RAM CPU backlog is checkpointed every 30 civil days, instead of the count threshold. An async failure still forces the next flush.
- **Employed:**
  - the 4000/1000 count threshold is unchanged;
  - durable CLAIMED before / COMPLETED after every manager match are unchanged.
- Quit and menu exits are unchanged.
- **Incremental CAR** (roster differences against a verified base): approved by the user 30/11. Not implemented yet; next block.

## DIAGNOSTICA_SESSIONE_4 (Windows, v376 10:09 build, 30/11/2026): measured gain

Two runs, both clean. About 200–1,050 CPU matches per FORWARD. Mean µs per CPU match, from `MATCH_PROFILE`:

| section | session 3 | session 4 |
|---|---:|---:|
| prepare | 2,450–2,620 | **2.4–7.9** |
| economic rank | 19–20 | 12–24 |
| OG run (QUICK + adapter) | 610 | 586–640 |
| witness + identity | 5–7 | 1.5–7.7 |
| **execute total** | **3,100–3,270** | **617–666** |

**FORWARD timings:**
- A 256-match week went from 914 ms to 292 ms.
- A 1,055-match week takes 2.3 s including one 1.0 s CAR save, or 1.3 s without it.

**Verdict:** the CE overhead around OG is gone (about 20 µs). The remaining per-match cost is the OG path itself (about 0.62 ms). The initial goal of less than 1 ms per CPU match is **met in this measurement**; 0.5 ms is not met yet.

**Next measured bottlenecks:**
1. The OG run, 0.62 ms. It includes `InitInGameTeams_PlayerControlled`, `CalculateViewResult` and the post-match status pass; the v374 inner QUICK was about 0.28 ms. To be profiled inside, without changing the algorithm or the RNG.
2. The CPU batch CAR save, about 1.0 s each (`full_save_ms=1005–1042`, count 1,154–1,659); one save took 83 ms. This is the target of the incremental CAR (user-approved).
3. Lifecycle ticks with editions opening: up to 159–165 ms per FORWARD (`tick_max` 69–70 ms).

## Save cost (session 4) and the 10:37 build

**Measured main-thread cost of a CPU batch save** (`autosave-stage`), about 1,040 ms:
- `AFTER_NATIVE_WORLD_ARRAYS`: 75 ms.
- `SERIALIZED_COMPLETE`: 812 ms, mostly the roster text (2,256 clubs, about 11.8 MB of JSON).
- Snapshot shadow compare: 104 ms, only during the first 3 proof saves of a session.
- Writer: 73 ms (Zstd level 3, 14.1 MB down to 1.2 MB).
- Read-only OG audits after the save: about 70 ms and about 300 log lines.

After the 3 proof saves the asynchronous snapshot path is used: the main thread takes about 83 ms, and the writer takes 720–810 ms in `prepare`. The roster cache misses most clubs, because every club that played changed bytes.

**Changes:**
- **Byte-identical fast emitters** (`include/save_fast_emit.h`):
  - Literals and "%Q:%u/%d/%lu" pairs with plain identifier keys are written directly instead of through `mjson_printf`. That was 137 literal sites plus the numeric helpers and the byte arrays.
  - A key needing escapes keeps the mjson path.
  - Test `save_fast_emit`: every value from -32,768 to 65,535 plus 2^32-1, five keys (two of them needing escapes), compared byte for byte with `mjson_printf`. PASS.
  - The CAR format is unchanged.
- **OG audits:** `Expanded_OGWorld_LogCheckpoint("SAVE_AFTER")` is skipped after unattended `universal-cpu-batch` saves unless `SWOS_DIAGNOSTIC_SESSION` is set. Manager, quit and menu saves still run it.
- **Per-player roster delta (incremental CAR):** approved but not started. It needs a versioned CAR section, and the fast emitters had to be measured first.

**Regressions:**
- All expanded, CE and live suites PASS, plus the new `save_fast_emit`.
- `legacy_suite`, `living_world_70`, `living_world_mobility` and `real_json_world_70` fail, but the diagnostics BAT already classifies them `NOT_RUN_OBSOLETE` (LWE simulation).
- `career_init_lifecycle` and `join_import_instrumentation` fail on HEAD v375 too: static greps for code that is no longer there.

## DIAGNOSTICA_SESSIONE_5: START phases (v376 10:37 build)

Phase durations from `start-perf`, in ms:

| phase | ms |
|---|---:|
| confirm → world import begin | 10 |
| national teams loaded | 154 |
| clubs and catalog built | 25 |
| import end | 1 |
| registry validated | 23 |
| CE begin world | 59 |
| **player identity** | **3,866** |
| CE first tick | 98 |

START cost about 4.2 s, of which 3.9 s was the identity registry.

**Cause:** `ExpandedPlayerIdentity_EnsureBuilt` read the national squads through `TeamDb_Entry`, which lazily parses a second bank of the national team files for the career mode.

**Fix:**
- The national records now come from the world catalog, already loaded at START. These are the same TeamFileEx the CE matches use.
- Person order is deterministic, sorted by national team number.
- CARs that already contain PI01 keep their decoded persons.
- Expected START is about 0.4 s. Not measured yet.

**Build note:**
- The official build (`diagnostica/BUILD_SWOS.sh`) uses `make NETPLAY=0 CC='gcc -include include/debug_no_audio_01060.h'`, with audio disabled.
- The hand builds of 30/11 before 10:42 used plain `make`, which re-enabled audio. They are superseded.
- The 10:42 build uses the official flags.

## Last block before the joint test (user 30/11: "fai ancora questo poi proviamo tutto insieme")

- **Incremental CAR without a format change.**
  - The roster cache now also works per player. A club whose bytes changed re-serialises only its changed head and players; unchanged players reuse their previous text. The text of a record is a pure function of its bytes.
  - The club text is still head + 16 bodies + `]}` (`emit_team_file_ex_head`), byte-identical to the full emitter.
  - The existing self-check runs on the first three cached generations: it compares the cached output with a full uncached serialisation and disables the cache for the session on any mismatch.
  - The log now reports `player_hits`.
  - The CAR stays the same format, so no new section is needed. The approved format change was not used: identical bytes are safer for compatibility.
- **OG QUICK internals.**
  - New profile slot `og_calculate_view_result` measures `CalculateViewResult` alone, separate from the adapter.
  - In sessions, `og_run` also contains the per-match diagnostic lines (`OG_QUICK_RESULT`, `CPU_MATCH_TIMING`, `og-strength` with `SWOS_DIAGNOSTIC_CAPTURE`). Those are not written in normal play.
  - No change to the algorithm, tables or RNG before this measurement.
  - **SIMD:** not applicable so far. The QUICK work is small integer table lookups, and `-O3` (auto-vectorisation) showed no gain.
- **Lifecycle event queue: not implemented** (reason, measured).
  - The tick costs 7–165 ms per FORWARD of 200–1,050 matches, about 0.03–0.15 ms per match. With the stage index the per-edition checks are cheap.
  - A queue must prove the wake-up date of every state: draw days, windows, expiry, dependencies, partial first editions and play-outs. An incomplete queue would silently stop competitions. It is left for a dedicated RG-checked change.
- **Append-only rows with a hash index: not implemented** (reason).
  - Every registry reader, including the inline `ExpandedUniversal_Find`, validation and the CAR, assumes contiguous rows sorted by id.
  - Measured insert cost today: 0–4 ms per phase at about 30,000 fixtures in game, about 7.5 ms per stage at 1.2 M in isolation.
- **Screen-only work in FORWARD:** the per-FORWARD calendar view (`[ce-calendar-view]`) and the career rows are built when the screen is shown, not during the match loop. No match-loop work for screens was found in the profile.
- **PGO: not run.** It needs an instrumented build played through a representative FORWARD on Windows; synthetic tests would train the wrong paths.

**Build:** 10:47 with the official flags (`NETPLAY=0`, audio disabled).

## DIAGNOSTICA_SESSIONE_6 (10:47 build): START still slow, real cause found

The `player_identity` phase still took 3,858 ms. The TeamDb read was not the cause: removing it changed nothing.

**Real cause (V):**
- The identity build also enumerates every club's EXTRA players (`SquadExtras_PeekBenchPlayer`, added in v373/v374) for 2,256 clubs.
- `DataJson_LoadTeamExtras` read and scanned the whole country teams JSON and the whole country extras JSON for every single club.

**Fix (10:57 build):**
- Per-file memo: ordinal → uuid/checksum for the teams file; uuid+checksum+country → `extra_players` span for the extras file.
- Each is built in one pass and kept, since the data files do not change at runtime.
- The match rules are unchanged (first team with the ordinal, same country/uuid/checksum checks, same player loader, same mismatch log).
- Expected: about 91 + 91 file reads instead of about 4,500. Not measured yet.

**FORWARD:**
- 640 µs per match, of which `CalculateViewResult` is 365–372 µs.
- The diagnostics BAT sets `SWOS_DIAGNOSTIC_CAPTURE` and `SWOS_DIAGNOSTIC_SESSION`. So every measured match also writes `og-strength` (inside `CalculateViewResult`), `OG_QUICK_RESULT` and `CPU_MATCH_TIMING`, which normal play does not write.
- True normal-play cost needs a run without those variables.

**Saves:**
- `SERIALIZED_COMPLETE` 612–750 ms (was 812).
- The first three saves of a session are the inline proof saves of the snapshot gate, without the cache.


## Session 1 FORWARD_PULITO (build 11:05) and fix 11:13

- Clean FORWARD: `execute_total` about 40 µs per match, `CalculateViewResult` about 21 µs. START about 0.5 s (`player_identity` 155 ms).
- Saves now dominate. In the snapshot `prepare`: `serialise_ms`=44, `assemble_ms`=1, **`validate_ms`=641–663** on a 14 MB image.
- Cause: `savejson_career_civil_clock_ok_for` parsed the whole CE section twice (`CarValidateFor`, then `CarPeekClockFor`).
- Fix: `ExpandedUniversal_CarValidatePeekFor` does one parse and returns the same validation result plus present/day. The checks and rejections are unchanged.
- Expected: about half of `validate_ms`. Not measured on Windows yet.
- Tests PASS: `expanded_universal_car`, `car_writer`, `expanded_universal_live`, `expanded_ce_euro_cycle`, `save_fast_emit`.

## 11:31: top-level index and one proof save (user decision 1 + 2)

- Measured (DIAGNOSTICA_SESSIONE_2): `validate_ms` went from 641–663 to 348–367 after the single CE parse.
- **mjson top-level index** (`mjson_top_index_begin`/`end`, per thread):
  - The CAR validation looked up about 18 sections on the same 15 MB image, and each lookup re-tokenised the image from its start.
  - Now one pass records every top-level key, and the lookups jump straight to the value.
  - The index is built only when the document is valid and has no duplicate top-level key. Otherwise the original search runs unchanged.
  - It is used only inside `savejson_career_civil_clock_ok_for`.
  - Test: `tests/run_test_mjson_top_index.sh` checks that answers are identical (type, pointer and length) on nested, absent, array, escaped, duplicate and invalid documents: PASS.
- **`CAR_SNAP_PROOF_SAVES`** goes from 3 to 1 (user decision, 30/11). One byte-identical proof per session still activates the snapshot path, and any mismatch still turns it off.
- Windows measurement: not done yet.

## Future-CAR baseline (measured 30/11, isolated test, current format)

- **Test:** `tests/run_test_expanded_ce_scale.sh`, function `car_baseline`.
  - Builds a synthetic deterministic registry through the real insert path, all fixtures SCHEDULED.
  - Emits the real CE CAR section (`ExpandedUniversal_CarEmit`), validates it (`CarValidateFor`, plain and with the top-level index), restores it (`CarRestore`).
  - Compares a field-wise digest (fixtures, keys, clubs, ledger, events, clock) before and after: every size IDENTICAL.
  - Memory from `GetProcessMemoryInfo`, test process only, not the game.

| fixtures | CE bytes | emit ms | validate ms | validate (index) ms | restore ms | working set MB | peak MB | commit MB |
|---|---|---|---|---|---|---|---|---|
| 30,400 | 1.9 M | 48 | 49 | 32 | 49 | 12→13 | 21 | 10→12 |
| 100,320 | 6.3 M | 160 | 166 | 111 | 165 | 25→32 | 61 | 26→36 |
| 300,200 | 19 M | 481 | 510 | 350 | 510 | 70→88 | 176 | 97→129 |
| 600,400 | 38 M | 962 | 1034 | 712 | 1043 | 134→172 | 348 | 191→257 |
| 1,199,660 | 78 M | 2000 | 2174 | 1517 | 2211 | 262→338 | 692 | 379→509 |

**Reading the table:**
- Everything is linear: about 1.7 µs per fixture for emit, 1.3 µs for validate with the index, 1.8 µs for restore.
- The real game section is larger: about 140 B per fixture, against about 65 B here with no results or lifecycle. At 1.2M a real save would be about 2× these times, plus zstd.
- That makes **about 4–8 s per save**, so per-edition blocks are confirmed necessary.
- RAM (measured in the test, extrapolated to the game): at 1.2M, peak about 0.7 GB during emit plus validate (78 MB text, candidate registry copy, derived indexes), on top of the game's working set of about 160 MB. Estimated total peak about 1–1.3 GB: fine on 8 GB PCs, but per-edition blocks would also cut the per-save peak.
- **2.4M:** opt-in with `SWOS_SCALE_2400K=1`, because insert is O(n) per stage. Not run.

**Negative results** (CE validator alone):
- A flipped hex digit in the registry is REFUSED.
- A cut inside the registry string, a cut at half the file, and a lost closing brace are ACCEPTED by the CE validator alone. An unreadable or missing CE section counts as "absent" (old CAR).
- In the game these files are refused by the full check: a universal CAR without its registry fails, and the zstd container hash catches truncation.
- **Requirement for the new block format:** a missing or truncated block must be refused by the CE format itself, not only by the container.

## Checkpoint 30/11 (quota exhausted): items 2–4 of the user's request NOT started

- **2. Future CAR test suite.** PARTLY DONE: see the baseline above. Still to do: results/RNG/anti-replay round-trip on played fixtures (claim/complete API), duplicate-block cases.
  - Extend `tests/test_expanded_ce_scale.c`, which already fills a synthetic registry at 30k/100k/300k/600k/1.2M through the real insert path, and `tests/test_expanded_universal_registry_scale.c`.
  - Add 2.4M; round-trip through `ExpandedUniversal_CarValidateFor`/restore; digest of fixtures+ledger before and after.
  - Negative cases: truncated hex, duplicate event, missing section.
  - Use current-format timings as the baseline.
- **3. RAM at 1.2M.** Measured in the test (table above); measuring the game itself is still to do.
  - Estimate only, not measured: `ExpandedUniversalFixture` ≈ 64 B → ≈ 77 MB for the fixtures, plus the ledger, plus the derived hash sets/indices, plus the CAR image. The worker image is 36 MB today for 33k fixtures; extrapolated it would be hundreds of MB.
  - Measure with the resource-perf counters (working set / private commit) from the scale test.
- **4. Obsolete tests** (`legacy_suite`, `living_world_70`, …): not reviewed yet. They were failing before v376. Do not disable them; list the CE invariants they still assert.

## Excluded and unclassified tests (review 30/11)

**Coverage was lost:**
- 14 CE runners were `NOT_RUN_UNCLASSIFIED` in `run_all_diagnostic_tests.sh`, so the diagnostics BAT never ran them: australia/italy/euro cycles, euro, draw, calendar_validator, player_discipline, table_criteria, fifa_ranking, player_identity, registry_scale, ce_scale, mjson_top_index, save_fast_emit.
- All 14 PASS locally. They are now in the active list.

**The 10 tests excluded as obsolete** (no runner re-enabled; old LWE simulator not reactivated):

| test | invariant still valid for the CE | coverage today |
|---|---|---|
| calendar_integrity_30 | 30-year calendar transitions with CAR round-trip | partial: euro_cycle 2026–2040 with SAVE/CONTINUE (15 years), italy/australia cycles |
| expanded_world_live | a fixture dated May survives autosave and restore | covered by the CE SAVE/CONTINUE round-trips (euro_cycle, universal_car) |
| living_world_70 | 70 seasons with no stalls or leaks | **lost**: no 70-season CE run |
| living_world_mobility | promotion/relegation consistent over many seasons, stable club IDs | partial: italy_cycle rollover; no long run |
| real_json_world_70 | 70 years on the real JSON catalogue | **lost**: no full CE catalogue run over many years |
| career_init_lifecycle, join_import_instrumentation | OG/LWE wiring | obsolete (the wiring no longer exists) |
| engine_suite, legacy_suite | duplicate aggregates | obsolete |
| test11_offer | never offer a non-league club; no file load in offer menus | to check against career_job_offer_flash / offer_gate |

**Next step:** one CE test over many seasons (at least 30, ideally 70) on the real JSON catalogue, with periodic SAVE/CONTINUE and a digest. It would recover both lost invariants without the LWE.

## 70 seasons recovered on the current CE (30/11, measured)

- **Command:** `SWOS_CE_YEARS=70 bash sorgenti/tests/run_test_expanded_ce_italy_cycle.sh`.
  - The default stays 5 years, which is the original test run by the diagnostics. 70 years takes about 5 minutes.
  - **Real CE:** `ExpCe_BuildWorldDefinitions` on the real 2627 JSON, all 14 Italian divisions with the real ITALY.json clubs.
  - **Mocked:** the OG match (deterministic scores) and the disk. This is not gameplay.
- **Result: PASS.**
  - 70 seasons (2026→2096), 840 monthly checks, each with SAVE → reset → CONTINUE and the edition/lifecycle digest equal before and after.
  - 69 checked year transitions: A↔B↔C, B play-off/play-out, 256 clubs every month with none in two divisions.
  - dupes=0 (no fixture executed twice: anti-replay).
  - Every archived edition has champion and runner-up equal to the final order.
  - No BLOCKED edition.
- **Sizes:** registry bounded at about 5.5–5.6k fixtures (pruning works). Archive about 16 editions per year (1,119 at 2096); lifecycle editions 1,261 at 2096, growing linearly.
  - Edition summaries are never pruned. That is fine for 70 years at this scale. At world scale (about 3,000 stages per season) it would be about 200k summaries in 70 years: to cover in the block format.

## Multi-year test on the WHOLE real JSON catalogue (30/11, measured)

- **New:** `sorgenti/tests/test_expanded_ce_world_cycle.c` + `run_test_expanded_ce_world_cycle.sh`, built on the Italian cycle harness.
  - **REAL:** CE definitions from `ExpCe_BuildWorldDefinitions` (145), all 134 leagues of `leagues.json`/`league_calendar.json` with their declared club count, registry/RunDue, CAR codec.
  - **SYNTHETIC:** club identities (cumulative slot per country in division order) and first editions (first window after 01/07/2026, from the Sunday).
  - **MOCKED:** OG match and disk.
- **1 season result** (`SWOS_CE_YEARS=1`, about 5 minutes): PASS.
  - 134 leagues, 0 skipped, 32,049 initial fixtures (in line with the game's ~33k), up to 45,533 in the registry, archive 99, editions 238.
  - 12 monthly SAVE → reset → CONTINUE: the lifecycle digest after DECODE equals the saved one. dupes=0 (anti-replay).
- **Observed, not asserted:**
  - 3 editions BLOCKED: a continental competition with no start date, 2027 entrants provisional (Q1/Q2 allocation not approved), final ranking undefined. These are data/decision gaps already known (DATA_MISSING), not engine errors.
  - `ExpCe_ValidateAfterRestore` changed state after one restore out of 12 (post-restore revalidation, the same as `changed=2` in the game log). The codec stays identical; the revalidation is a separate, documented step.
- **Cost:** about 5 min per season → 70 seasons ≈ 6 h. In the diagnostics it is classed `LONG_RUN_OPT_IN` (not run automatically); run it by hand with `SWOS_CE_YEARS=N`.
- **Next steps:**
  1. Find out which edition the revalidation changes, and why.
  2. A long overnight run (`SWOS_CE_YEARS=10+`).
  3. Real club identities from `teams/*.json` instead of synthetic slots.


# Audit of the future block CAR (30/11, no implementation)

## A1. Writers that must invalidate an edition's block (the "dirty" set)

These are all the points that change persistent CE state today, checked by grep on the v376 source.

| writer | file | what it changes | block to invalidate |
|---|---|---|---|
| `ExpandedUniversal_CarInsertFixtures` | expanded_universal_car.c | adds fixtures, ledger and events (bumps `position_revision`) | edition of the inserted fixtures |
| `ExpandedUniversal_CarPruneEdition` | expanded_universal_car.c | removes an edition's fixtures (the archive keeps the summary) | that edition (block removed) and the archive |
| `ExpandedUniversal_CarHoldEdition` | expanded_universal_car.c | HELD/released state of the events | edition |
| `ExpandedUniversal_CarRescheduleEvent` | expanded_universal_car.c:1700 | fixture `day_index` | edition, plus the global club/day check |
| `CarSaveClaim` / `CarSaveRelease` / `CarSaveCompletion` / `CarSaveCpuBatch(Ex)` | expanded_universal_car.c | ledger CLAIMED/COMPLETED, score, events, clock | edition of the fixture and the clock header |
| `ExpandedUniversal_RunDue` (registry) | fixture registry | due → claim/complete path | edition |
| **`resolve_placeholders`** | expanded_ce_engine.c:4224 | **writes the fixtures' `home`/`away` directly, without bumping `position_revision`** | every edition that contains the placeholder. **Critical: without an explicit dirty mark the cache would keep the placeholder.** |
| historical result (`HISTORICAL_PRE`) | expanded_ce_engine.c:2635 | ledger score of pre-START fixtures | edition |
| `ExpCe_Tick` and the `ed_log` transitions (CREATED, PARTICIPANTS, RULES_ADOPTED, SCHEDULED, ACTIVE, PHASE_ADVANCED/SKIPPED, COMPLETED, ARCHIVED, PRUNED, BLOCKED, DEFERRED, INTERIM_SNAPSHOT, LAST_EDITION) | expanded_ce_engine.c | the edition's lifecycle record (UL01) | lifecycle block of the edition |
| `ExpCe_BlockEdition` | engine:3314 | block/why | edition lifecycle and its dependants |
| `ExpCe_SetPoolClubs` | engine:5594 | pool entrants | lifecycle of the editions that use them |
| `ExpCe_BeginWorld` / `ExpCe_DecodeHex` / `CarRestore` / `CarBegin` | engine / car | the whole state | everything (full rebuild of the cache) |
| `ExpandedUniversal_ArchiveCloseEdition` | car | archive summaries (UA01) | archive block (append-only) |
| `FifaRecord`, `DisciplineRecord`, `PlayerDisciplineRecord`, `PlayerIdentityRecord` | car | global FR01 / discipline / PD / PI sections | their own sections: global, not per edition. Candidates for append-only journal blocks. |

**Design rule:** do not rely on `position_revision`. Add an explicit `ExpCar_MarkDirty(edition)` called by every writer in the table. A debug test should compare the cached bytes against a full re-serialisation, as the roster `EQUIVALENCE PASS` does today.

## A2. Global readers and checks for SAVE / CONTINUE

These must stay, or be recomputed. They are not per-block.

- **Clock:** `living_world.now` must equal the CE registry clock (`CarPeekClock`, v284) and `first_year`. It stays in a header block.
- **Registry** (`ExpandedUniversal_ValidateRestore`): event_id and fixture key globally unique, club/day unique, ledger↔fixture↔event pairing, no completion in the future.
  - Per-block validation is not enough: event_id or club/day collisions between editions need a global index.
  - At CONTINUE the index is rebuilt in full (today about 1.5 s at 1.2M with the index).
  - At SAVE the insert hash sets already held in memory are enough.
- **Archive:** `ExpArchive_AuditFixtures` (archive against fixtures/ledger), and no archived edition may still own live fixtures.
- **Lifecycle:** `ExpCe_ValidateHex` (UL01), then `ExpCe_ValidateAfterRestore` after the restore. The latter may legitimately change state: 1 time in 12 in the world_cycle test.
- **Qualifications / placeholders:** successor and provenance of the editions. Unresolved placeholders are allowed only in national fixtures (`ExpCe_IsPlaceholderKey`, CanRestoreRosters fix v376).
- **Rosters / identity:**
  - `universal_rosters` is mandatory for a universal CAR;
  - `CarCoversClubs`: every club fixture has a roster (nationals excluded);
  - `CanRestoreRosters`;
  - PI01/PD (player identity and discipline), validated by `ExpPd_Validate`.
- **FIFA:** `ExpFifa_Decode` against the seed identity (211 nations).
- **RNG:** `random_seed` and the other RNG fields stay in the main JSON sections (`FX("random_seed")`), captured in the same synchronous pass as the snapshot. The block format must not move them out of that instant.
- **Anti-replay:**
  - ledger CLAIMED → CONTINUE with `replay=FORBIDDEN_ON_CLAIMED`, plus the recovery mark (`CarMarkRecovery`);
  - in the tests, the `s_dupes` counter;
  - this must stay global: ledger states travel with their edition's block, but the "no CLAIMED without recovery" check covers all of them.
- **Owner:** `savejson_universal_owner_for` (universal_engine is a string), plus `og_resident` for old CARs.

## A3. Negative tests to prepare for the block format

**Already measured on the current format** (`car_baseline` in run_test_expanded_ce_scale.sh):
- a flipped hex digit is REFUSED;
- a cut inside the registry, a cut at half and a missing closing brace are ACCEPTED by the CE validator alone. A missing section counts as an "old CAR"; the refusal comes from the full check and the container hash.

**Cases needed for the new format.** Each one must be REFUSED by the CE format itself, keeping the CAR (file-preserved) and logging the reason.
1. **Missing block:** the index lists edition E but its block is absent.
2. **Truncated block:** wrong length or per-block hash mismatch.
3. **Duplicate block:** two blocks for the same edition, or the same event_id in two blocks.
4. **Stale block:** a block from an earlier generation (generation/digest in the index does not match), for example after a partial write or a copy from another CAR.
5. **Wrong world:** a world=9697 block inside a 2627 CAR, or the reverse.
6. **Index vs content:** a block holding fixtures of an edition other than the declared one.
7. **Global collision across blocks:** the same club/day in two different blocks. The global check must catch it, not the per-block one.
8. **Missing global section** (clock/registry header) while blocks are present.
9. **Old CAR without an index:** it is converted; after the first save the digest equals the old one (round-trip like `car_baseline`).

**Harness:** extend `car_baseline` (synthetic deterministic registry, 30k→1.2M) and `test_expanded_ce_world_cycle` (real catalogue) with these cases. A field-wise digest is already available (`reg_digest`, `sig`).

## A4. Atomic write without temporary copies or double serialisations

**Current flow (v376: `car_ops_prepare` → encode → write → verify)**
1. Snapshot capture: copy of the rosters and of **the whole CE registry** (6 MB at 33k fixtures, about 250 MB at 1.2M).
2. Serialisation of the roster and CE parts.
3. `CarImage_Splice` into **one full image**: another copy of everything.
4. Validation of the full image (`savejson_career_civil_clock_ok_for`, now about 65 ms at 33k).
5. Block plan and zstd, reusing unchanged frames.
6. `swos_io_save_atomic` (temp file, then rename).
7. Byte-by-byte read-back: the file is decoded and compared with the image (memcmp).

**Copies and work that can be removed**
- **(a) Copy-on-write snapshot per edition:** copy only the dirty editions (A1). Clean editions are already serialised in the cache with immutable bytes.
- **(b) No splice:** zstd can compress straight from a list of parts (main, cached blocks, new blocks), and the per-block frames are already independent. This removes the full image from RAM, which is the 0.7 GB peak measured by car_baseline at 1.2M.
- **(c) Validate only the new blocks,** plus the global A2 checks on in-memory indexes. A clean block keeps the validation result of its identical bytes, keyed by hash.
- **(d) Verify by per-block hash** after the read-back, without rebuilding the image for a full memcmp. The container hash already covers the file's integrity.
- **(e) Atomicity unchanged:** the whole file is still written to a temp file and renamed. Writing only the changed blocks to disk (an append/journal file) would be a later step needing separate approval.

**Expected effect** (estimate, not measured): at 1.2M a typical weekly save touches only the editions that played that week (a few percent). That means a few hundred ms instead of 4–8 s, and a RAM peak close to the size of the dirty blocks instead of about 0.7 GB.

## v384 implemented (01/12): week blocks UE04

See the RG entry of 01/12 "v384 / RG-CE-SAVE-SCALE" for measurements and tests.

Differences from the audit:
- **Blocks per week, not per edition.** Measured: with per-edition blocks almost every edition is touched by a weekly save.
- **Dirty state from the content hash**, not from writers (A1). This drops the risk of a missed writer, such as `resolve_placeholders`.
- **zstd frame reuse** through cuts at block boundaries (A4 point b, partial). The full image is still assembled.

Still open:
- skipping the decode of already-verified blocks in the save-time check (A4c);
- removing the full image (A4b);
- registry insert is still O(n) per stage.


## 21/12/2026 — NUOVO QUICK CE 2627 vs OG (Windows, misure normali)

Settimana normale senza log per-partita (`SWOS_MATCH_PROFILE=1`), URU disoccupato, 4 FORWARD consecutivi; prime due settimane includono caricamento a freddo di rose/extras (prepare 1,79-3,72 ms), dalla terza:

| voce | OG v376 (docs sopra) | quick nuovo 21/12 |
|---|---:|---:|
| partite/FORWARD | 256-1.055 | 399-437 |
| FORWARD totale | 292 ms (256) / 1,3 s (1.055) | 151-199 ms (399-437) |
| economic | 12-24 us | 17,5-23,5 us |
| prepare | 2,4-7,9 us | 11,7-17,5 us |
| OG run | 586-640 us | 15,1-16,8 us |
| quick calc interno | 360-369 us | 12,7-12,9 us |
| witness/identita | 1,5-7,7 us | 3,2-4,7 us |
| execute total | 617-666 us | 48,9-58,8 us |
| ms/partita totale FORWARD | ~1,14-1,23 | 0,455-0,50 |

- Il nucleo `qm_play_interval` (senza log) e ~9 us; `sim_us` registrato nel quick e 8,9 us medi su 202.653 partite del test 5 anni.
- Il test 5 anni con `SWOS_QUICK_NEW_LOG=1` logga ogni partita: il `fprintf` pesa ~500 us/partita e gonfia `og_calculate_view_result` a 576,7 us. Non e il costo del gioco normale.
- Ottimizzazioni: cache valori giocatore per ruolo, forza ATT/DEF calcolata una volta per segmento, edizione cercata una volta, boost range in cache per edizione/club. Tabella gol statica una sola volta.


### Aggiornamento 21/12/2026 — nucleo dopo cache

- Nucleo `qm_play_interval` misurato su due salti 5 anni completi: 8,9 us medi prima della cache valori giocatore, **4,7 us medi** dopo (max 29 us) su 210.978 partite.
- I dati delle due prove sono due estrazioni distinte per seed `_currentTick` del career, non differenze di algoritmo: statistiche globali sostanzialmente sovrapponibili.


### 21/12/2026 — micro-ottimizzazioni quick

- `qm_simulate_new_quick` non azzera piu i 96 eventi del record (solo header); `qm_add_event` azzera ogni evento scritto.
- Ramo quick 2627 salta `memset(scoring)` e `_viewRandomPhase` dello scorer OG.
- Boost fisico 50 Hz non altera il percorso quick: stesso fattore deterministico riusato a kickoff 50 Hz.
