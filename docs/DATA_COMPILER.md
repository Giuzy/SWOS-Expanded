# Universal data compiler (competitions, rosters, EA stats)

**User assignment (01/12/2026), base v00.13.386 / 53731df.**
- Claude: scripts, compiler, packets, validation, publication, reports, connection to the menus.
- ChatGPT: missing sporting rules and formats in the Competition Engine.

The schema is shared through the generated CE contract (below).

Launch: double-click `AVVIA_INSERIMENTO_COMPETIZIONI.bat`, which goes through `diagnostica/research_runner.py INSERIMENTO` to `tools/data_compiler/inserter.py --menu`.

## Architecture

**Research** writes, **validation** checks, **publication** writes the game data. The compiler never searches the web.

| module | role |
|---|---|
| `packets.py` | Standard packet `swos-packet-1`: domain (competition / club / player / stats), world (2627 / 9697), season, identity, a V/P/I/NA/? state per field with sources, provenance. Dependencies between fields; a field is PUBLISHABLE only if it is V with a value and sources and its dependencies are PUBLISHABLE. P only with an explicit approval (`--approve-partial`). States are never promoted. |
| `ce_contract.py` | Generates `docs/competition_research/CE_CAPABILITIES.json` from the CE source: 23 readers, 281 JSON paths, the files that feed them, the source hash. It is regenerated on every run, so a new CE capability becomes usable without touching the compiler. A key that no reader consumes is **NOT CONNECTED**. |
| `compile_ce.py` | Competition packet → CE definition (`ce_competitions.json`), by **format class**: the packet uses the CE's own vocabulary (phases TABLE/KNOCKOUT, groups, league phase, legs, replays, pairing, pots, qualifications, tables, windows). See the steps below the table. |
| `gate.py` | **Real CE gate.** Copies the competitions into a temporary tree, applies the candidate, and runs `sorgenti/tests/run_test_expanded_ce_world_cycle.sh`: whole catalogue (134 leagues), N seasons, monthly SAVE→reset→CONTINUE with digest, anti-replay. Verdict per competition: CE_PASS / CE_BLOCKED:why / NOT_EXERCISED / CE_MISSING. The OG match is mocked: this proves data and engine, **not gameplay**. |
| `matrix_packets.py` | One packet per **non-league** catalogue row (234: national and league cups, super and intercontinental cups, 17 continental club cups, 31 national-team competitions, 7 play-offs). States come from the matrix; values only from a reviewed `ceDefinitionCompilerInput` block in the row. Without it: BLOCKED, with the missing fields listed. |
| `rosters.py` | Research name groups → player packets (never V). Publication only from reviewed player packets (`docs/competition_research/packets/2627/players/`) with identity, club, name, position and shirt all V, through the existing EXTRA planner `SWOS_Roster_Research/verified_extra_batch.py` (identity, homonym, duplicate and packed-pool guards). No skill is written. |
| `stats.py` | EA FC26/FC27 → stats packets (snapshot digest, normalized attributes). Conservative link to SWOS players: identical normalized name + club, unique on both sides → P to review. **EA→SWOS conversion SUSPENDED** (user decision 01/12): nothing is written. |
| `publish_files.py` | Atomic multi-file publication with backups and rollback. |
| `inserter.py` | The single menu. |

`compile_ce.py` steps:
1. It uses only PUBLISHABLE fields.
2. It requires identity, participants, format and calendar (or roundDates + competitionDays). Without one of them there is no definition, never a fallback.
3. It checks the definition against the contract.
4. It merges by stable id: ADDED / UPDATED / ALREADY_CURRENT, or CONFLICT if the id belongs to a hand-written definition or to another packet.
5. It publishes atomically, with a backup in `competitions/.compiler_backups/`.

Leagues and the `LEAGUE_*_SPEC` rows go through `definition_publish.py`, which is unchanged.

## Menu

1. **Domains:** C (competitions), R (rosters), S (stats), alone or combined.
2. **Mode:**
   - 1 — everything verified;
   - 2 — selection by country (FIFA code), confederation (packet field) or international competition (key or name);
   - 3 — verify only and report gaps, nothing written.

In modes 1 and 2 nothing is written if the CE gate fails.

## State on 02/12 (measured)

- **Mode 3 on the whole catalogue:** 234 non-league competitions, all BLOCKED for missing normalized V values (identity, participants, format, calendar = NO DATA or P not approved). 299 league rows go through the league route.
- **Rosters:** 855 research candidates (393 CURRENT_SQUAD_REVIEW, 134 IDENTITY_REVIEW, 328 NOMINAL_CANDIDATE). None is V, so nothing is imported.
- **Stats:**
  - fc27: 17,849 records with V attributes;
  - fc26: 16,228 records, attributes P (incomplete);
  - 4,054 fc27 links are candidates to review;
  - conversion suspended.
- **CE contract:** 19 keys of the current hand-written definitions are not read by the engine (documentation such as `status`, `participants`, `code`, `access_rank`).

## Limits and next steps

- **Research:** to make competitions publishable, it must write `ceDefinitionCompilerInput` (normalized values with sources) for each row. This is the handover from research to compiler.
- **9697:** the CE has no definition file for 9697 → NOT CONNECTED.
- **Hand-written definitions** (11 in `ce_competitions.json`): to bring them under the compiler, they must be converted into packets (adoption) without changing their bytes.
- **Gate speed:** about 5 minutes per season over the whole catalogue.
- **Menu connections:** checking that the data appears in START/CONTINUE, CAREER, VIEW WORLD/COMPETITIONS, the calendar, tables, brackets, CT and DEBUG WORLD is not done yet. It needs scripted runs of the game (`SWOS_KEY_SCRIPT`) and readers that all use the same CE authority.

## Bottom-division TEST pools (user decision 01/12/2026)

`pools.py` is called by the inserter on the competitions domain.

**Which divisions:** the BOTTOM divisions of the game pyramid, i.e. native `relegated == 0`, with nothing below them in the game.

**What they get:** a reserve pool of exactly R TEST clubs with TEST players (template `TEST_ZERO`), where R is the division's real number of relegations. The CE swaps relegated and pool clubs at each edition change; this capability already exists (`ExpCe_LoadLeaguePools`, `ExpCePool_Transition`).

**Where R comes from:** only from the research row of that division, with movement = V and a single numeric value: `ceDefinitionCompilerInput.movement.relegated`, or a research block `rules.relegated`. Otherwise NO DATA.

**What is written:** `pool` on the division's explicit row in `league_calendar.json`, and clubs in `bottom_pools.json` (append-only `pool_id`, tail ordinal after the country's TEAM file, `administrative_test: false` as for the existing Australian pools). Writing happens only after the real CE gate, and only with a global plan (mode 1).

**Limits:**
- R > 3 is NOT CONNECTED: the CE accepts 1..3 direct exchanges.
- Relegation play-outs are NOT CONNECTED.
- A full TEAM file is BLOCKED (e.g. ITALY: 256 ordinals in use).
- A division without an explicit calendar row is BLOCKED.

**Measured on 02/12:** 108 bottom divisions.
- 107 are NO DATA: movement is not V, or the evidence has no single numeric relegation count.
- 1 is BLOCKED: League Two, R=2, has no explicit calendar row.

## Adoption of the hand-written definitions (02/12)

`adopt.py` splits each of the 11 hand-written definitions of `ce_competitions.json` into packet fields, written to `docs/competition_research/packets/2627/adopted/` (one file per definition).

- **Round trip:** the compiler, given the packet, reproduces EXACTLY the same definition (compared without `packet_key`); all 11 pass.
- **State:** the adopted fields are **P** with a packet-level `approvedPartial` list. The 11 definitions are already active in the game by owner approval; the packet records that, it does not turn the research state into V. Their `missing` and provenance notes stay as they were.
- **Publication:** the inserter then adds only `"packet_key"` to each of the 11 definitions (action ADOPTED). It is a textual patch of the original file (`compile_ce.patch_text`): formatting, line ends and every other byte stay identical.
  - Real result: `ce_competitions.json` goes from 95,872 to 96,336 bytes, 11 lines touched. No CE gate is needed because the definition does not change.
  - A second run says ALREADY_CURRENT.
- **After adoption** the definitions are owned by the compiler: a packet that changes one is an UPDATED, which goes through the CE gate.
- **Tests after adoption:** ce_data, ce_engine, euro_cycle and ce_real_competitions all PASS.

## Menu connection (`viewer.py`, 02/12)

The menus read the CE definitions themselves. A competition appears in them through definition fields, with no per-competition menu code:

| field | where it appears |
|---|---|
| `viewer_button` | club screen of the manager when the club is an entrant (`ExpCeViewer_ClubButtons`) |
| `viewer_native_comp_id` | replaces the OG native cup row with the CE page |
| `viewer_region` 80..85 + `viewer_region_slot` 0..1 | one of the 2 buttons of the OG selector screen of that region, for national-team competitions (`ExpCeViewer_RegionButton`) |

The calendar, tables, brackets, ranking, CAREER and DEBUG WORLD read the same CE ledger and need nothing more.

**The compiler derives these fields** from the packet identity (category, confederation):
- club competitions → `viewer_button`;
- national-team competitions → the region of their confederation (UEFA 80, CAF 81, CONMEBOL 82, CONCACAF 83, AFC 84, OFC 85) and the first free slot.

A reviewed `viewer` field in the packet always wins. Adopted definitions are never changed.

**If the 2 slots of a region are taken**, the competition is reported as NOT CONNECTED. A layout change of an OG screen needs the owner's approval (AGENTS rule), so the compiler does not invent one.

**Verification in the CE gate:**
- every definition with a viewer entry must build its page with the same builder as the game (`ExpCeViewer_TestBuild`);
- region button conflicts must not grow;
- otherwise the publication is refused (MENU_NOT_CONNECTED / MENU_REGION_BUTTON_CONFLICT).
- This proves the data and the builder, NOT the on-screen rendering: a pass in the real game is still to be done with the BAT diagnostics.

## Update 02/12 (v00.13.387): faster gate, larger pools, play-out pools

- **Gate speed.** The profile showed 98% of the time inside the harness: it called the CE tick once per match, while the game ticks once per civil day plus once when the day's results are closed.
  - `run_until` of `test_expanded_ce_world_cycle.c` and `test_expanded_ce_italy_cycle.c` now follows the game's policy.
  - Result: 2 seasons of the whole catalogue take **37 s** (before: about 10 min); save, validate and restore take 10 s of it.
  - A progress counter is printed per month: `[gate] progress n/N months | run … save-emit … validate … restore …`.
  - The inserter default is now 5 seasons.
- **CE pools (runtime, small):**
  - `pool_clubs[16]` (was 8);
  - the loader accepts `direct` 1..15 (was 1..3);
  - the swap buffer has 16 entries.
  - `rules_hash` of existing definitions is unchanged.
  - New test `POOL_CAPS_UP_TO_15_DIRECT_16_CLUBS`.
- **Play-out pool:**
  - if the reviewed movement declares one play-out pair and the division has its `playout` config, the pool gets R+1 clubs and `playoff:1`;
  - more than one pair, or no config, is NOT CONNECTED.
- **Shared pool capacity (global):** pool_id ≤ 2560 − native end − 128.
  - With native end = 2313 (the tests' value) that is **119 clubs in the whole world**, 17 already used.
  - The plan stops at the limit and reports the rest as NOT CONNECTED.
  - The real native end is not in any log yet: the game now prints `[ce-bottom-pool] CAPACITY native_end=… max_pool_id=…` at the start of a career. The plan uses 2313 as an assumption until that line is read.
- **Italy / full TEAM file:** pool clubs use a raw key (file<<8 | ordinal) that must be free. ITALY has 256 teams in file 20, so none is free.
  - A key namespace in an unused file number is possible but changes how raw keys are looked up for pool clubs: **it needs the owner's decision**; not done.
- **Menu check in the gate:** every definition with a viewer entry builds its page (`ExpCeViewer_TestBuild`); the report has `viewer.definitions/built/regionConflicts/failed`, and publication is refused on a regression.

## Update 02/12 (second part): TEST pools with official results, Italy, several play-out pairs

**Owner decisions of 02/12:**
- TEST pool clubs get the result assigned by the CE policy (the real club wins 3-0, TEST vs TEST by pair hash, flag ADMIN_TEST). No OG match is played.
- Italy: **yes** to hosting its pool keys outside the full TEAM file.
- Play-out pools with more than one pair.

**Official results for TEST pool clubs (runtime):**
- `ExpCeAdmin_PoolTestSet` / `ExpCeAdmin_IsListedTest`: a set of pool-club keys, rebuilt at each shared-pool import. It survives a reload of `test_clubs.json`.
- `ExpCeAdmin_IsTest` = list or pool set, so `ExpCeAdmin_Decide` applies the same policy as for the other TEST clubs.
- `bottom_pools.json` now accepts `administrative_test: true`. The compiler writes `true` (`pools.ADMIN_RESULTS`).
- The existing 17 Australian and other pool clubs (false) are unchanged.
- Test: `test_expanded_ce_admin` (set, survival after reload, other world, TEST vs real, TEST vs TEST).

**Italy and the other countries with a full TEAM file (loader):**
- Pool clubs may take their raw key from the **off-file pool of the country** (`World_TeamPools`, e.g. ITALY_POOL.json = file 194 with 42 teams).
- Only ordinals AFTER the pool file's own teams are accepted (≥ 42 for Italy).
- slot = 256 + ordinal, key `country:(slot+1)`, as for a second file.
- Nothing changes in how the game looks up the real teams.
- `pools.team_files()` reads the same table from `world_data.c`.

**Several play-out pairs (runtime):**
- `pool.playoff` is now the NUMBER of pairs (0..8), and must equal the pairs of the division's `playout` config.
- Pair i is played by the i-th club above the direct drop against pool challenger `direct + i`.
- `ExpCePool_PlanN` / `ExpCePool_TransitionN` take one winner per pair. The 0/1-pair functions are wrappers with identical behaviour.
- Pool of up to 16 clubs, direct 1..15.
- Tests:
  - pure planner, N pairs: WAIT with an undecided pair, challenger swaps, invalid winner, more than 8 pairs;
  - end to end, two pairs over three seasons: `POOL_TWO_PLAYOUT_PAIRS_DIRECT_1`.
- The compiler plans R + P pool clubs and checks the number of pairs of the `playout` config.

**Test stubs:** the tests that include the pool data header have a `World_TeamPools` stub (the 6 pools of `world_data.c`).

## Better data collection (02/12): existing BATs updated, no new ones

**Owner decisions of 02/12:**
- One source is enough: no two-source agreement rule.
- No class templates with invented values: only real data.
- Update the existing BATs.

**Wikipedia season pages** (`tools/competition_research/wikipedia_seasons.py`, used by `AVVIA_RICERCA_COMPETIZIONI.bat` through `strict_online.py`):
- For each league division of world 2627 with gaps in participants, format, calendar or movement, it looks for the season page "2026–27 <name>" (or "2026"), and the previous season's page.
- The page is accepted only if all of these hold:
  - the infobox is `Infobox football league season`;
  - the title contains the season and the exact name;
  - a football category or the title names the row's country or demonym.
  - Otherwise NO PAGE: nothing is guessed. Example: "Primera División" of Spain finds no page because Wikipedia calls it La Liga.
- It extracts:
  - participants (names of the league table);
  - teams, matches;
  - first and last date of the season;
  - from the previous season: clubs relegated at the end (the proxy for the rules), promoted in, relegated out.
- The result is staged as evidence `wikipedia:season:<hash>` in the row's `strictAcquisition`, with the revision ids as source. Single source, **no state is changed** (V/P/I/NA/? stay as they are); promotion to V is the user's review.
- Cached, at most 25 s per row.
- Measured on real pages:
  - Serie A: 20 teams, 380 matches, 23/08/2025–24/05/2026, 3 relegated;
  - Bundesliga: 16 teams, 306 matches;
  - Kategoria Superiore: 10 teams, 186 matches, 2 relegated;
  - A-League Men: 12 teams, 163 matches, 0 relegated;
  - Premier League and Brasileirão parsed too.
- The API limits rate (HTTP 429): the existing HTTP layer paces and backs off, and the BAT cache avoids repeating requests.

**Dead-host memory** (`SWOS_Roster_Research/http_retry.py`, shared by the research BATs):
- Hosts that fail for a lasting reason (name not resolved, invalid certificate, HTTP 401/403/410) are written to `tools/competition_research/cache/dead_hosts.json` (git-ignored) for 7 days.
- The next session skips them with a one-line message.
- `SWOS_DEAD_HOSTS_OFF=1` ignores the memory.
- Self-tests of both modules PASS; the online BAT run has not been done here.

**Not done yet:** the review menu ("Rivedi bozze") that turns proposed values into V; appearance data (skin and hair) of players.

## Tornei modulari (v00.13.387, `tools/data_compiler/blocks.py`)

Le competizioni vere sono due fasi di base, TABLE (tabella) e KNOCKOUT (eliminazione). Tutto il resto sono moduli combinabili:
PAIRING, MATCH_RULES, CALENDAR, TABLE_STAGE, LINKS (per fase) ed ENTRANTS, RANKING, EDITIONS, MENU, MOVEMENT, TABLE_RULES, DISCIPLINE (per competizione).
Un pacchetto può dare `format` come `{"stages":[{"core":"KNOCKOUT","pairing":"DRAW","match":{...}}, ...], "modules":{...}}`: il compilatore lo espande in `phases`
(`compose`) validando core, accoppiamenti letti dal sorgente del motore, riferimenti a fasi precedenti (`source_phase` è 1-based come nel CE) e chiavi lette dal CE.
Nessun valore è aggiunto dal compilatore. Prova: le 11 definizioni reali adottate si scompongono in moduli e si ricompongono identiche (`python tools/data_compiler/blocks.py`).
Una capacità nuova del CE compare da sola (contratto rigenerato); le chiavi non coperte da un modulo restano accettate se il CE le legge.

## Nomi alternativi Wikipedia e Rivedi bozze (v00.13.387)

- `tools/competition_research/wikipedia_aliases.json` ({paese: {nome matrice: [nomi Wikipedia]}}): usata solo dopo un NO PAGE. Le righe senza pagina si accumulano in `cache/wikipedia_misses.json` per riempire la tabella.
- `tools/data_compiler/review.py`, voce 1 del menu di `AVVIA_INSERIMENTO_COMPETIZIONI.bat`: mostra ogni campo P con valore e fonti; solo la risposta "s" lo porta a V (`confirmedBy/confirmedAt`), scrittura atomica con backup `.json.bak`.
- Aspetto giocatori: per i giocatori già OG si conservano i valori esistenti; per i nuovi nessun valore inventato (decisione utente: pelle importante, capelli meno).

## v00.13.388: normalizzazione, id, cancello campionati
- `normalize.py` (un adattatore per struttura, mai per paese), `ids.py` + `docs/competition_research/ids/ce_ids.json` (id stabili, riuso delle definizioni esistenti, idempotente), `review.py` (Rivedi bozze), cancello CE multi-anno anche prima di scrivere i campionati.
- Il rapporto del BAT elenca per ogni bloccata la classe: DATI MANCANTI / DATI DA NORMALIZZARE / IDENTITA / CAPACITA CE MANCANTE / COLLEGAMENTO MENU / test falliti, e i club dei paesi nuovi (nativi, nome simile, nuovi).
- Meccanismi CE generici emersi dalla Coppa Italia Serie C: AGGIUNTI (v388) `draw_within_groups` e `host_rule` SECOND_DRAWN_HOSTS / LATE_ENTRANT_HOSTS (vedi RG-CE-KO-GROUP-DRAW-HOST). Ancora mancante: vincitrice che entra in competizioni non CE (playoff nazionale Serie C, Coppa Italia maggiore).
- `match.provenance` del CE: solo VERIFIED, GAME_TEMPLATE, OG_NATIVE.

## Gruppi geografici e posizioni dei club (v00.13.388)
- CE: `draw_within_groups` + `draw_groups` (gruppi generati dalle posizioni verificate, bilanciati, deterministici, salvati nell'edizione); fonti `LEAGUE_MEMBERS`, `join_phase`, `skip_qualified`, `only_members_of`. Dettagli e limiti in RG-CE-GEO-GROUPS.
- `locations.py` produce `club_locations.json` (solo V) e un file di candidati/non trovati; il BAT ricerca giocatori lo esegue dopo la ricerca. Senza posizioni verificate le edizioni successive alla prima di una competizione a gruppi geografici si bloccano con il nome del club (nessun ripiego).
- Normalizzatore: `draw_groups` dai gruppi osservati, teste di serie = vincitrice + secondine di ogni divisione (solo se la scheda lo dice), membri delle divisioni come fonte dalle edizioni successive; la sostituzione delle teste di serie non idonee richiede il grafo playoff (non espressibile) e limita `participants` a P.

## Bozze dei club dei paesi nuovi e log (v00.13.388)
- `tools/data_compiler/club_drafts.py` (eseguito dal BAT ricerca giocatori dopo le posizioni): per i club dei candidati campionato non ancora nativi legge dalla pagina Wikipedia (infobox) i colori di divisa (esadecimale, casa e trasferta), il tipo di maglia (righe 2, anelli 3, maniche 1, tinta unita 0), l'allenatore e, se presente, la formazione (infobox `formation`: solo se è una delle 8 tattiche SWOS, indici 0..7 nell'ordine 4-4-2, 5-4-1, 4-5-1, 5-3-2, 3-5-2, 4-3-3, 4-2-4, 3-4-3); altrimenti la tattica è 0 come in tutti i club ospiti nativi, con il motivo (`tacticsBasis`). Ogni colore è mappato al colore SWOS più vicino (grigio, bianco, nero, arancione, rosso, blu, marrone, azzurro, verde, giallo) con la distanza; i colori lontani sono segnalati. Tutto stato P: pacchetti club in `docs/competition_research/packets/2627/clubs/<paese>/`, mai sovrascritti; senza pagina o senza colori il campo `kit` resta `?` con il motivo. Nessun club viene creato nei file nativi senza approvazione.
- «Rivedi bozze»: ora anche `a` = conferma tutti i campi P del pacchetto (un club alla volta).
- Log dell'inseritore (`INSERIMENTO_COMPETIZIONI.log`): in testa al blocco competizioni un `RIEPILOGO COMPETIZIONI` (conteggi per classe e i motivi più frequenti), poi la CLASSIFICAZIONE, il dettaglio per competizione e il rapporto dei club nuovi con il numero di bozze.

## Banca allenatori indipendente e ricerca più robusta (v00.13.388, 02/12/2026)
- **Banca allenatori** (`tools/data_compiler/coaches.py`): un file per mondo, mai mischiati: `data_json/coaches/2627.json` e `data_json/coaches/9697.json`, caricabili da soli (`coaches.load`). Ogni persona ha un **ID permanente** (`K2627-000001`), mai riusato né rinumerato. Gruppi di dati con stato V/P/I/NA/? e fonti: nome (completo, nome e cognome se la fonte li dà), nascita (data, luogo), nazionalità (codici FIFA), squadra attuale con stato `EMPLOYED/UNEMPLOYED/UNKNOWN` (UNEMPLOYED solo se verificato), carriera (club, chiave club, dal/al, ruolo), tattiche preferite e usate (solo se una fonte le dice), trofei vinti come allenatore (club, competizione, stagione, fonte obbligatoria), `future` (statistiche, reputazione, capacità, contratti, record di carriera: segnaposto sempre null, nessuna formula) e `playerLink` (un ex calciatore diventato allenatore conserva il legame con la sua identità di giocatore).
- **Identità:** la stessa persona = stesso nome normalizzato E stessa data di nascita. Senza data di nascita un nuovo record non si fonde mai per solo nome: è `HOMONYM` e i due si segnalano a vicenda (esito: 72 casi nel 2627 e 108 nel 9697 fra gli allenatori nativi). Un cambio di squadra chiude il periodo precedente e apre il nuovo (`set_current`), non crea una persona.
- **Allenatori OG:** `python tools/data_compiler/coaches.py --import-native` legge (senza modificarli) i file squadra e crea un record per ogni allenatore esistente (2554 nel 2627, 1659 nel 9697), legato al club con `country:ordinal+1`; ripetibile: la seconda esecuzione non cambia nulla.
- **Club → allenatore per ID:** i pacchetti club (`docs/competition_research/packets/2627/clubs/<paese>/`) hanno campi separati `name`, `identity`, `kit` (casa e trasferta anche se ne manca una), `coach` (`coachId`), `tactics` (indice SWOS 0..7 con la base: formazione dell'infobox o convenzione nativa 0): un campo mancante non scarta gli altri. I pacchetti si scrivono DOPO il salvataggio della banca che contiene gli ID che citano. Varianti di nome dello stesso club (LIFE / LIFE SIHANOUKVIL, MOI KAMPONG DEWA / MOI - KOMPONG DE) sono segnalate con `possibleSameAs`, mai fuse.
- **Lettore** (`coach_research.py`): dalla pagina Wikipedia dell'allenatore legge nascita, nazionalità (solo dalla categoria «<Demonimo> football managers», non da «Expatriate … in X»), carriera (`manager_years/manager_clubs`) e trofei da allenatore (solo vittorie, non i secondi posti). Prova reale su una pagina: 12 incarichi e 34 trofei, seconda esecuzione identica. Per allenatori di leghe minori la pagina spesso non esiste: resta il record con nome e club (P).
- **Wikipedia:** cache su disco 7 giorni (`tools/competition_research/cache/wikipedia`, non tracciata), una richiesta ogni 1,6 s, 429/5xx/timeout con attese e ritentativi; se la fonte resta giù `SourceUnavailable`: NON si registra «nessuna pagina», si conserva quanto fatto e la volta dopo si riprende.
- **Log** (`diagnostica/research_delta.py`, tutti i BAT di ricerca): a fine esecuzione `RIEPILOGO RICERCA` con i dati davvero nuovi per tipo (prima → dopo), gli esiti (trovati, nessun dato, errori, timeout, 429, saltati) e, se non c'è nulla di nuovo, i motivi più frequenti; all'avvio, se il log precedente non ha `[END]`, la riga `RIPRESA: l'esecuzione precedente era stata interrotta`.
- Pilota online (Cambogia, 11 club): 8 allenatori nuovi con ID, seconda esecuzione 0 richieste e 0 duplicati. Test: coaches, coach_research, club_drafts, research_delta, inseritore: PASS. Non toccati: motore OG, gameplay, UI, formato CAR.

## Dominio K: club nuovi nei file nativi (v00.13.388, 02/12/2026)
- **Menu:** nell'inseritore la domanda «Cosa inserire?» ora ha **K = club nuovi** (invio = tutto: C, R, S, K). Modo 1/2 scrive, modo 3 è solo verifica. `tools/data_compiler/native_clubs.py`.
- **Cosa inserisce:** solo i club i cui campi `name`, `identity`, `kit`, `coach` e `roster` sono stati confermati (V) in «Rivedi bozze»; la tattica è quella del pacchetto (0 per convenzione nativa se la pagina non dà la formazione). Un club già nativo (nome uguale o contenuto, come per le bozze) non si tocca né si duplica. Scrive nel file ospiti della confederazione (AFC 187, CAF 186, CONCACAF 189, OFC 188; UEFA e CONMEBOL non hanno file ospiti: il club resta bloccato con il motivo), nel formato nativo esatto (JSON indent 2: il writer riproduce byte per byte il file esistente), con copia in `.compiler_backups` e scrittura atomica; poi aggiorna `count`.
- **Record:** `team_ordinal` = massimo + 1, `global_team_number` 0, `league` 0 (come tutti gli ospiti); uuid squadra = uuid5(NS, «26-27/team/<paese>/<ordinale>»), uuid giocatore dalla squadra + slot, checksum con la formula nativa (verificata su tutti i 53 club ospiti AFC). 16 giocatori nelle posizioni della formazione nativa (GK, RB, LB, D, D, RW, LW, M, M, A, A | GK, D, M, A, LW) dalla rosa della pagina Wikipedia (primo blocco `Football squad`): nome in maiuscolo senza accenti, numero della rosa, abilità 0, prezzo 0, faccia 0 (come gli ospiti); la nazionalità è l'indice nativo del paese del giocatore, ricavato dai file nativi (il paese più frequente tra i suoi club); se manca nella tabella si usa il paese del club e lo scrive nel rapporto. Un giocatore messo in una posizione diversa da quella elencata (rosa senza ruoli sufficienti) è segnalato come «convenzione di gioco».
- **Divise (regole utente 02/12):** pantaloncini e calzettoni = colore principale della maglia; tipi 0 tinta unita, 1 maniche colorate, 2 strisce verticali, 3 strisce orizzontali; 11 colori (grigio, bianco, nero, arancione, rosso, blu, marrone/bordeaux, azzurro, verde, giallo, viola = 10); motivi complessi approssimati al tipo più vicino con nota.
- **Allenatore:** il record squadra riceve il NOME del record della banca allenatori indicato dall'`coachId` del pacchetto; la persona passa da riferimento «bozza» al club nativo (`rebind_club`, `187:<ordinale+1>`).
- **Prove:** autotest end to end su copie temporanee (club confermato → inserito, file esistente invariato, seconda esecuzione 0 modifiche, kit non confermato = bloccato). Non toccati: motore, UI, CE, CAR. Dopo l'inserimento ricompilare il gioco.
- **Cambogia (pilota):** 11 bozze, 8 con rosa (24–33 giocatori), 3 senza pagina/rosa (BOEUNG KET, MOI KAMPONG DEWA, PREAH KHAN REACH) quindi bloccate per dati mancanti; 4 coppie di nomi simili segnalate (`possibleSameAs`).

## Capacità del motore per i club nuovi (dominio K) — misura del 02/12/2026

Misurato sui file reali (mondo 2627): 107 file squadra, **2621 club** contro `GLOBAL_TEAM_NUMBERS` = 2629 (swos_types.h): **restano 8 posti nel mondo**. ITALY.json è già a 256 = `TEAM_FILE_MAX_TEAMS` (game_types.h; `teamOrdinal` è uint8_t): quel paese non può crescere nello stesso file. Numeri paese liberi: 149 su 256 (`countryNumber` uint8_t; `_teamsCountryNumbers[256]` uint16). La ricerca ha finora osservato ~531 nomi di partecipanti distinti in 120 paesi (solo le competizioni già ricercate): l'espansione mondiale completa (divisioni inferiori, nazionali, pool) supera di gran lunga 8 posti.
Dipendenze di `GLOBAL_TEAM_NUMBERS` (NON modificare senza il loro esame): `_diyLeagueSeasonStateTable`/scratch (career_diy_league_state.c, swos_data_bulk_imports.c), checksum/copia di diy_competition.c, `FA("diy_league_season_state_table")` nel CAR (save_format_json.c: una dimensione diversa cambia il formato CAR e le CAR esistenti), `EXP_CE_POOL_SAVED_CAPACITY` (tetto 2560, expanded_ce_shared_pool_data.h), `resize_country` (panic 0x8F02 se si sfora), `expanded_world_live_adapter.c`, chiave club CE `paese:(ordinale+1)`. Aumentare la costante è quindi una decisione di formato CAR/ABI da approvare, non un ritocco.
Il dominio K ora **blocca** i club che non entrano (file paese > 256 o mondo > GLOBAL_TEAM_NUMBERS) con riga `BLOCKED ... engine capacity`: nessuna costante viene toccata. Migrazione dei club GUESTS verso il paese reale e rimozione dei posti guest: NON eseguita (cambia numerazione/riferimenti OG, CAR, qualificazioni): richiede piano e approvazione.
