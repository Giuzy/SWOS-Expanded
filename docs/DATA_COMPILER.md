## 03/12/2026 — Normalizzazione generica degli audit revisionati

Il percorso `pilotResearchAudit(s)` era già riconosciuto come struttura del ramo campionati da `normalize.derive`, ma veniva soltanto etichettato come struttura league e non trasformava i contenuti. Inoltre `candidate_registration.new_row` conservava stato, fonti e alias, non il payload audit; `definition_preview.run_target` terminava il candidato nel ramo read-only senza chiamare il normalizzatore. Di conseguenza il blocco dichiarava «valori normalizzati» mancanti senza mostrare quali sottoinsiemi fossero effettivamente convertibili.

Correzione universale: l'intake revisionato conserva i payload audit in memoria per la normalizzazione; `normalize._reviewed_audits` legge le strutture indipendentemente dal paese/categoria, mantiene le strutture di ricerca per campo, raccoglie le fonti e mappa nel vocabolario CE soltanto i limiti numerici diretti del match override (`benchMaximum`→`bench`, `ordinarySubs`→`subs`, `ordinaryWindows`→`windows`). Gli stati aggregati della matrice prevalgono sugli stati di un singolo audit. Audit multipli discordanti non vengono scelti automaticamente.

Non vengono generati ID/slot, binding UUID, grafi TABLE/KO, calendari completi, movimenti o qualificazioni da soli nomi, campioni o condizioni testuali. I valori parziali restano nello stato sorgente P/I/?; la normalizzazione non li promuove e non pubblica dati sportivi. Il dettaglio C ora mostra i valori CE effettivamente mappati, le strutture lette e le ragioni puntuali non collegate. Il gate CE resta separato.

Selftest del normalizzatore esteso e agganciato all'avvio dell'inseritore. Test di esecuzione del repository, BAT Windows, gate CE, build, gameplay e CAR NON PROVATI in questa modifica.

## 02/12/2026 — Stato delle evidenze distinto dalla registrazione CE

Il selettore C read-only usa le identità revisionate e i crosswalk espliciti del dossier, non le singole observations già collegate. Gli alias di una stessa identità restano fonti, non voci di competizione; un audit revisionato può essere mostrato anche senza observation autonoma (es. Cambodian League 2). Non si usa matching fuzzy e i lead non mappati restano separati.

La completezza dei campi è aggregata conservativamente sui 12 campi operativi: **COMPLETA** solo se ogni campo è V o NA; **PARZIALE** se restano soltanto P; **INCOMPLETA** se almeno un campo è I, ?, o assente. NA chiude il campo, non equivale a una lacuna. Lo stato legacy V/P/I continua a derivare dalle 10 proiezioni legacy; operationalStatus deriva dai 12 campi. Le righe research-only già esistenti con ID tecnico prefisso `reviewed:` vengono ricalcolate in matrix_query, così il vecchio valore hardcoded non resta visibile.

**Completezza della ricerca non significa prontezza CE.** Anche una riga con tutti i campi V/NA resta NON REGISTRATA nel CE finché mancano slot/identità native, valori normalizzati in ceDefinitionCompilerInput, binding dei partecipanti e gate CE. Il dettaglio blocchi e RESULT CATALOGO mostrano separatamente stato evidenze e stato CE. Il ramo candidateRegistration termina prima del preview CE; compile_ce, matrix_packets, definition_publish, gate e publication non vengono aggirati né modificati. Nessun P/I/? è promosso.

CAM nel dossier attuale: CPL = PARZIALE; Cambodian League 2 = INCOMPLETA; Hun Sen Cup = INCOMPLETA. Questi sono stati degli audit esistenti, non una certificazione o una dichiarazione di completezza sportiva.

Verifiche isolate: classificazione V/P/I/NA/? e campo assente; new_row e correzione di status stale in matrix_query; dettaglio blocchi completo/parziale con CE non registrata. Non equivalgono a py_compile/selftest completi, BAT Windows, build, gate CE, gameplay o CAR.

---

## 02/12/2026 — Intake universale delle identità revisionate e gate per ID modificati (script, non runtime)
Decisione utente: correggere l'inseritore universale e committare; CAM, Serie C, Coppa Italia Serie C e Coppa Italia maggiore sono casi di prova, non adattatori per paese. V base 35e071153b07e0a661a31dee8f6793dcf0c76039, v00.13.389. Il log CAM 17:43–17:45 con tutti i contatori a zero evidenzia un'omissione di catalogo, non una certificazione. V dossier CAM: quattro audit con identità/denominazione V, tre identità distinte (Cambodian Premier League, Cambodian League 2, Hun Sen Cup), nessuno pienamente compilabile; campi P/I/? conservati e due osservazioni Hun Sen deduplicate per identità verificata. La matrice base non contiene CAM né CE-only CAM. 15 bozze club P e collegamenti K→C/UUID/rose ancora da certificare.
Implementazione: candidate_registration legge dossier revisionati con paese/mondo/edizione/categoria/denominazione e fonte espliciti, non osservazioni grezze; raggruppa conservativamente senza promuovere P→V o risolvere alias per somiglianza. C modo1/2 e ricerca mirata registrano solo nella matrice canonica via matrix_storage e journal research_checkpoint (addizioni esplicite, INDEX/COVERAGE e shard, nessuna cancellazione; nuove destinazioni assenti supportate nel recovery), modo3 solo lettura. Riepilogo distingue identità, crosswalk, dati non normalizzati e CE. Nessuna riga canonica non equivale a nessuna lacuna. Il selettore blocchi read-only usa le stesse identità revisionate e le observations collegate soltanto tramite reviewedIdentityKey esplicito; gli alias edition-scoped e identity-scoped sono mostrati come riferimenti alla stessa competizione, non come nuove voci. I sourceAliases persistiti nel matrix contengono solo source/sourceId/name/kind/scope/season/observationIndexes, senza copiare URL. Il dettaglio usa i campi aggregati degli audit, conservando P/I/?/NA. L'ingresso dei nuovi campionati nel database nativo richiede ancora una definizione revisionata e il collegamento esatto club/rose; non viene aggirato.
Correzione generica dei campionati: row_target conserva la categoria tecnica, league_targets instrada da categoria e non dal set di ID delle righe dei pacchetti non-league (un playoff embedded può condividere la riga del campionato); V indice ITA 188/189/190 LEAGUE_DIVISION, 322 NATIONAL_CUP, 323 LEAGUE_CUP. Il compilatore blocca dipendenze sportive non normalizzate. Il gate verifica anche gli ID delle divisioni modificate dal calendario/famiglia e richiede CE_PASS (edizione conclusa), oltre a regressioni baseline e collegamento viewer. Nessuna promozione di regole/fasi italiane ancora P o inventate; ITA322/323 e famiglia C restano da chiudere. Non modificati sorgenti C, dati attivi, CAR, UI del gioco o build_info.
Test: ISO Python py_compile e selftest dei moduli matrix_storage c858083d1848a7ebe671a75a5e40ad69e70831d2, research_checkpoint ec908ea3e931a68416b812c805dceb1b52b38302, candidate_registration 4c7d97d10665f00f12cd54ad008a665c9673a8c1, gate 5042bcd420cf5c7237320e728258d6c2dfbbb0f4 su copie SHA esatte PASS (V1/V2, nuove destinazioni, recovery/idempotenza, no alias guessing, changed IDs, mancato completamento rifiutato, baseline). ISO routing helper sorgente esatto 970 byte FNV1a32 ea5bb34e PASS con modulo matrix_packets simulato; audit JS dei dossier/indice reali V, non esecuzione integrale del BAT. Selftest nuovi agganciati all'avvio. Gate C reale, esecuzione integrale dello script con repository completo, Windows, gameplay e CAR NON PROVATI; clone non disponibile in ambiente. Nessuna competizione sportiva pubblicata. Sei fallimenti baseline Claude restano aperti, conversione EA sospesa. RG-DATA-COMPILER/CE-DEFINITION-IMPORT/MATRIX-COMPETITION-SHARDS/NATIVE-CLUBS-K/CE-ITALY-CUP, RG-T10/16. Prossimo: BAT C CAM modo2/4, confermare tre righe di ricerca e blocchi reali; completare binding K→C e regole normalizzate, poi inserimento e gate CE di CAM e ITA. Preservare 9697 e tutti dati, fonti e save validi.

## 02/12/2026 — CAM: zero targets non significa zero lacune
V log utente 02/12/2026 17:43:03–17:45:42 CET EXIT0, blob 9da30bc345d6e8d6dacac251fe6c5ce4b9c2f7e4, HEAD 35e071153b07e0a661a31dee8f6793dcf0c76039 v00.13.389: C modo2 CAM due volte, tutti contatori zero; modo4 CAM 'NESSUN CAMPO MANCANTE'; menu persistente e selftest di avvio PASS, nessuna pubblicazione. V manifest AUTOMATIC_INSERTION.rowShards non contiene CAM; dossier competition_candidates/CAM.json contiene dieci osservazioni (più audit, non dieci tornei distinti), due liste da 11 club e osservazioni Hun Sen; 15 bozze club P riportate dal log. V matrix_packets.all_packets percorre soltanto rowShards; inserter.run_leagues L510–514 scarta ogni target non kind=row, mentre definition_preview.country_targets L332–340 include candidate e run_target L319–330 li dichiara non registrati/non compilabili. operator_ui.choose_fields L84–91 conta solo rows+ceOnlyEntries, quindi zero righe viene erroneamente comunicato come assenza di lacune. operator_blockers.show ha già percorso candidato di sola lettura, non pubblicazione. Separare assenza dal catalogo canonico, lacune nelle fonti, mancata normalizzazione e gate effettivo; contare candidati deduplicati per identità verificata, non etichette/fonti duplicate. Prossimo intervento proposto: percorso generico candidato→matrice tramite writer matrix_storage (nessuna promozione P→V), binding club/UUID/rose K→C e validatore esistente; rendere esplicito il blocco prima del gate e ricercare per campo anche candidati non catalogati, senza inventare dati o bypassare CE. Richiedere approvazione per cambi UI/comportamento e non attivare definizioni senza test. RG-T10/16, casi candidato assente, alias duplicato, scope vuoto/reale, riga canonica, stato P/V, idempotenza, gate e preservazione 9697. V audit statico e log utente; nessun test nuovo, gate CE/Windows gameplay/CAR NP. Nessuna modifica codice/dati o commit.

## 02/12/2026 — Menu persistente e blocchi di inserimento
Dopo verifica il BAT rimane aperto: inserisci verificato nella stessa selezione (piano ricalcolato con gate), visualizza blocchi, ricerca mirata, ripeti verifica o torna al menu. Dopo inserimento/ricerca si torna al menu; 0 principale esce. Menu 5: C competizione (incl. candidate), K club, R giocatore/EXTRA, S statistiche EA. Ricerca per nome/ID e paginazione 20 voci; mostra motivi del planner e campi richiesti non utilizzabili, non l'intero log. Le lacune dei candidati non sono tutte necessariamente bloccanti; le EA restano sospese. Nessuna promozione o modifica ai gate.

## 02/12/2026 — Hotfix avvio inseritore
Log Windows 17:23: ModuleNotFoundError http_retry nel selftest UI. Il selettore di lacune puro è condiviso in `gap_fields.py` senza import di rete; il bootstrap include anche `SWOS_Roster_Research`. Se il processo esce con errore, la console compatta mostra le ultime 14 righe tecniche; il log integrale resta sul disco. Nessun dato sportivo o motore modificato.

## 02/12/2026 — Prima attivazione: competizioni e rose contestuali
- C (default) incorpora le rose verificate dei partecipanti esatti: controllo del record nativo a 16 giocatori nominati, nessuna rosa TEST/RESERVE, identità club/nazione separata e alias manifest risolto, niente associazione per nome. Per prime edizioni da fonti si controllano gli insiemi possibili delle fonti identificabili; fonte/club non risolto blocca il nuovo pacchetto. Campionati nativi usano gli UUID certificati dal compiler della divisione.
- `rosters.prepare_for_clubs` usa il planner EXTRA già verificato per gli UUID esatti, senza modificare gli attributi base o convertire EA; le sostituzioni EXTRA e CE entrano nello stesso gate e batch di pubblicazione (rollback in caso di errore ordinario). R separato resta solo per aggiornamenti successivi e ora usa l'associazione del club, non la nazionalità del giocatore. La verifica non scrive.
- Limite esplicito: i pacchetti K non hanno ancora un legame certificato tra un nuovo UUID/slot nativo pianificato e il partecipante CE; C+K pianifica K in sola verifica e non pubblica club separatamente dopo un gate fallito. Non si può attivare una competizione con questi club finché manca tale legame. Le rose native esistenti non vengono sostituite integralmente; solo EXTRA già V aggiungibili. Nessuna promozione P→V o attivazione di competizioni in questa modifica.

## 02/12/2026 — Console operativa inseritore e ricerca mirata (decisione utente)
- BAT ufficiale invariato, doppio clic. Menu 1/2 inserimento, 3 verifica anche selettiva, 4 ricerca mirata per campo e paese, 0 esci. Titoli maiuscoli, progressi reali per pacchetto/campionato, riepilogo breve; log fisso integrale conserva i dettagli. Codici/numeri paese derivati dal catalogo e mappa nazionale. La revisione manuale P→V non compare più nel menu; il vecchio comando tecnico esplicito resta per sviluppatori, nessuna promozione automatica.
- Ricerca mirata 2627: selezione multipla dei campi applicabili P/I/?; luglio1 solo P/I, NA escluso, calendario legacy escluso se entrambe le componenti operative V. `strict_online --fields` filtra righe e adattatori, salta l'acquisizione domestica generale e la preview rose; conserva gli stati non selezionati e gli stessi checkpoint/delta/quarantene. Riferimenti a fonti non sono evidenza certificata; nessun risultato sportivo inventato. Non garantisce copertura delle fonti.
- Corretto il confine mancante della funzione `run_rosters`: prima il codice R era annidato nel dominio K e R causava NameError. Modalità 3 non riscrive il contratto CE derivato. Motore, dati attivi, CAR, build_info invariati.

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


## 02/12/2026 — Raccolta allenatori come entità indipendenti (decisione utente, contratto logico da implementare)
- Usare le divise, la tattica e il nome allenatore dei club OG già nativi del mondo attivo: niente ricerca sostitutiva o sovrascrittura. Verificare l'identità club prima di classificare un candidato come nuovo (non un confronto di sottostringhe globale).
- Per aggiunte effettive raccogliere divisa casa/trasferta e componenti, allenatore e tattica se attestata, con fonti, data, ambito stagione e stati per campo; nessun 4-4-2 presentato come osservato quando è solo default. Dati mancanti separati per campo, anche quando una sola divisa o il coach sono disponibili. Non perdere dati validi per l'assenza di un altro campo.
- Riusare il percorso di ricerca/bozze esistente: estendere in seguito il contratto `packets.py` (oggi solo competition/club/player/stats) per persone allenatore e relazione di incarico; il club referenzia la persona tramite un'identità indipendente e non possiede l'anagrafica. Raccolta nome completo/alias, ID fonte, data nascita/nazionalità se attestati, incarico club/nazionale e ruolo, data di osservazione e inizio/fine se attestati, formazione osservata distinta dalla preferenza dell'allenatore. Nessun nuovo archivio parallelo, nessun accorpamento per solo nome, nessun ID sportivo inventato. Nome OG abbreviato = lead, non certificazione anagrafica.
- Prossimo lavoro: definire schema/chiavi e crosswalk compatibili con il compilatore e revisione esistenti, preservare le bozze e campi confermati; correggere collisioni, fonti non identificate e gestione di bozze incomplete prima della pubblicazione. Verificare positivi/negativi (omonimi, cambio squadra, allenatore senza incarico, interim, assenza/contrasto di fonti, club identico in paesi diversi, due mondi, cutoff, rerun idempotente, dati preesistenti). Nessun runtime/TEAM/CAR/UI modificato. Vedi GAME_DESIGN 02/12/2026; valori di simulazione rinviati come da decisione 12/11.

**Consegna Claude, 02/12:** estendere ricerca/compilatore esistenti: lista allenatori separata dai club, incarichi datati attuali e precedenti, palmarès individuale con ID allenatore/club/competizione/edizione/data/ruolo e fonti; club solo riferimento, mantenere proiezione OG. Stats allenatori non definite = ignote; predisporre legame futuro con identità giocatore ritirato senza attivare generazione o probabilità. Verificare log remoti effettivamente pubblicati (30/11, non 01/12: COMPETIZIONI 6m29 e GIOCATORI 6m23 senza END; EA 34.077 record, 7.028 candidati univoci su 62.332, conversione sospesa). Recuperare log locali più recenti se esistenti, misurare nuovi fatti anziché tentativi, riprendere da checkpoint, evitare riscrittura di dati validi, rispettare rate limit e blocchi di accesso; usare dati originali/archivi prima e fonti ufficiali/alternative verificabili per lacune. Non fermare raccolta coach/kit/tattica a causa di campi indipendenti mancanti. Nessuna modifica runtime/GUI/ABI/CAR; test offline e ricerca pilota, seconda esecuzione idempotente, omonimi, cambio club, titoli duplicati e data/edizione, cutoff, carriera giocatore-coach futuro. Non pubblicare P come V.

**Palette effettiva (audit 02/12):** `team_colors.c` ammette viola indice 10; `club_drafts.py` usa ancora 0–9. Allineare il mapping e validare percorso import/export/renderer prima di pubblicare. Viola e bordeaux condividono lo slot 12 in partita, con gestione clash OG esistente. Conservare solo dati utili, fonte e approssimazione; foto di maglia non dimostrano pantaloncini/calzettoni. CAM: 17 maglie candidate da screenshot, nessuna riscrittura club nativi.

**Decisione utente 02/12/2026 — semplificazione divise nuove:** non ricercare separatamente pantaloncini e calzettoni; assegnare entrambi al colore principale della rispettiva maglia (casa/trasferta), convenzione di gioco approvata, NON osservazione della divisa reale. Per maglia tinta unita assicurare `basic == stripes`; per maglia bicolore usare `basic` come principale secondo il mapping, conservare `stripes` e `shirt_type`. Non alterare club OG già nativi né dati fonte validi; conservare eventuali colori osservati come evidenza, senza richiederli al compilatore. Se maglia o colore principale ignoti, lasciare il relativo kit pendente, non inventarlo. Quattro tipi nativi (`team_colors.h`): 0 tinta unita, 1 maniche colorate, 2 righe verticali, 3 righe orizzontali; 11 indici colore 0–10, incluso viola 10. Claude: aggiornare `club_drafts.py::kit`, PALETTE/WORD e validatori/import/export esistenti, senza nuovi tipi o modifiche al motore; sbloccare le bozze esistenti incomplete per soli shorts/socks (CAM 17 maglie P, otto coppie, ISI away ancora ignota). Conservare stati P e identità/fonti; indipendenza dei campi coach/tattica. Test mirati 4 tipi, 11 colori, maglia monocroma/bicolore, assenza shorts/socks, maglia ignota, kit nativo invariato, idempotenza e round-trip. Il viola con bordeaux mantiene il limite di palette OG già documentato. Non è autorizzata la pubblicazione automatica delle bozze.

**Decisione utente 02/12/2026 — maglie d'archivio:** ammesse maglie 2025 o precedenti come approssimazione grafica nel mondo 2627, quando il colore principale è rimasto lo stesso. Conservare anno e fonte originali, evidenza di continuità del colore principale per casa/trasferta separatamente; non spacciare il modello d'archivio per divisa reale 2026. Non richiedere ricerca di variazioni estetiche annuali; mapping ai 4 tipi/11 colori nativi e shorts=socks=basic. Se la continuità manca o è in conflitto, conservare come lead P, non promuovere automaticamente. Kit nativi invariati. Claude applica alla ricerca dei 26 paesi e CAM; test archivio con continuità e senza, anno fonte conservato, campo away indipendente, idempotenza.

**Audit 02/12/2026 — dominio K / collocazione club (raccomandazione, da approvare):** Claude riferisce inseritore locale K verso GUESTS_AFC, test su copie temporanee; non presente nel HEAD remoto, non verificato indipendentemente. Il file ospiti non è un contenitore universale di leghe: GUESTS_AFC ha 53 club, file TEAM max256 (ordinale uint8_t), 203 posti teorici; GLOBAL_TEAM_NUMBERS=2629 è capacità globale, non posti liberi. World_CountryTeamFile associa GUESTS_AFC al file187 e World_FileCountry attuale restituisce file; catalogo CE cat_key/AddClub/DivisionClubs usano country derivato dal file e league, quindi append in 187 non registra una divisione CAM e non costituisce accesso nazionale. World_conti::access tratta ospiti separatamente senza classifica domestica. Raccomandazione: prima della pubblicazione K definire registrazione comune per paese reale e TEAM nazionali (esistenti o nuovi), riusare i loader/adapter esistenti, preservare identità/UUID di ospiti già nativi e predisporre migrazione/riferimenti a competizioni e CAR senza duplicati; non spostare/cancellare ospiti né cambiare ABI senza approvazione e audit. Calcolare capacità effettiva di tutti i nuovi club, nazionali e pool, raw/file/global e compatibilità SAVE/CONTINUE, anche UEFA/CONMEBOL; nessun overflow o semplice aumento cieco. Rose: fonti nominali valide già raccolte prima di Wikipedia esclusiva; 16 base e EXTRA con cap30, preservare gli altri nomi in ricerca. Nazionalità mancante: non assegnare d'ufficio quella del club, segnalarla e concordare rappresentazione compatibile. Review campo per campo, non confermare automaticamente dati ignoti o falsi. Nessun nuovo codice/TEAM/CAR/build. Blocco pubblicazione consigliato finché registro e gate comuni non provati; decisioni architetturali da concordare.

**Decisione utente 02/12/2026:** approvata organizzazione per paese per i nuovi club e la ricerca, non accumulo nei GUESTS confederali. Riutilizzare struttura e loader esistenti, un file nazionale logico; dove supera i limiti packed applicare solo segmentazione tecnica compatibile e verificata, senza inventare ABI. Conservare fonti, dossier e ID; non accorpare distruttivamente gli shard. Claude deve definire registrazione e migrazione senza duplicati, dimensionare capacità reale, verificare entrambi i mondi, CE/OG/CAR; nessuna autorizzazione a rinumerare o cambiare UI. Prompt consegnato, non implementato.

**K capacity blocker, 02/12/2026 (Claude local report, not independently rerun):** 2621/2629 records, 8 arithmetic remaining, Italy256, 149 apparently unused country numbers, about531 observed research clubs; K per-country output and fail-closed capacity checks, isolated K/inserter tests reported PASS. Registration, guest migration, full EXTRA and gameplay not done. Recommendation for user approval: expand effective registry capacity, not shuffle remaining slots or blindly raise a constant. Read-only plan first: enumerate actual occupied/reserved global/packed/association slots, CE pool native margin and persisted pool IDs, all global-index consumers and save structures, native IDs and guest refs; derive capacity from complete projected catalog incl. nationals, division pools and growth, and propose any explicit ABI bounds. Distinguish logical country file from technical segmentation. Existing CAR reader already supports legacy length differences (save_format_json.c emitted_len L928 and tail zero-fill L8713), but this does not remap shifted indices or prove compatibility. Preserve 9697 and valid existing CAR; require version-aware reader, immutable identity crosswalk, transactional migration with original save untouched and no replay, reject ambiguity, preserve existing ongoing careers; define whether additions affect only new START or require separately approved migration. No format/constant/runtime change until user approves concrete plan. Keep K blocked when capacity/registration fail; research continues independently. No claim of actual available slots from subtraction alone.

**Revisione piano Claude 02/12:** riportata correzione capacità: native_end2313 (RG), margine128, pool2441–2559, 14 usati, nazionali2560–2628; 105 teorici non garantiti, leggere CAPACITY reale e mappa completa. CAPACITY_EXPANSION_PLAN.md locale non accessibile in HEAD. Consigliato (non ancora approvato dall'utente) mantenere numeri globali esistenti, nuovi da2629, accessor espliciti, buffer dimensionati al catalogo, segmenti tecnici per paese; alias GUESTS risolto a unica identità, rosa, stato sportivo. Controllare ogni reader/writer diretto, limiti int16 e packed, predicate pool, fingerprint, CAR reali, fixture/roster/membership/RNG invariati, compatibilità 9697 e 2627, rollback. La lunghezza legacy non dimostra l'intera compatibilità né byte-identità; schema da decidere solo dopo audit. Pubblicazione K bloccata. Nessun commit o implementazione autorizzata.

**Revisione documento CAPACITY_EXPANSION_PLAN.md (allegato 02/12, 30 righe, fasi A–F):** letto integralmente, non ancora nel HEAD. Utente richiede particolare attenzione alle prestazioni; consegna Claude: prima/dopo con identici dati, seed, configurazione, macchina e logging, misurare START, CONTINUE, FORWARD (tempo/partita e throughput incl. QUICK OG separato da CE), PLAY/COACH OG 50Hz, lifecycle, save/load compresso e RAM/peak/cache; separare scaling per numero club/fixture/rose da costo costante. Provare mondo attuale e stress sintetico 5k/10k club (scenari di misura, non limiti né dati pubblicabili), test confini e 70 stagioni headless non equivalenti a gameplay. Risoluzione global/raw/CE/UUID/alias con indici efficienti creati una volta per mondo, evitare scansioni globali per fixture, riallocazioni o parsing nel percorso caldo, invalidazione deterministica su switch/restore; riusare catalogo e cache, nessun secondo registro sportivo. Audit allargamento oltre 2629: accessor base non basta per chi assume intervalli monotoni, servono conteggi/range espliciti; inizializzare buffer prima di qualsiasi reader anche CLASSIC/DIY e CONTINUE, non solo START; tutti gli accessi, lifetime, puntatori, overflow, sentinel raw/uint8/int16 e pool. Non duplicare UUID/roster nei loader: alias unico club, risoluzione riferimenti storici senza duplicare stato o fixture. CAR: writer esistente emette 2000 se coda zero, altrimenti intera dimensione; ultimo nonzero non garantisce byte-identità; preservare encoding legacy dove possibile, dimostrare compatibilità semantica e byte-identità dove dichiarata, migrazione e rollback su copie, nessun reset/replay; non assumere schema invariato. Pubblicazione K bloccata. Piano consigliato, approvazione concreta ABI/migrazione da utente ancora necessaria; nessuna modifica runtime/script/TEAM/CAR. Registrare risultati e regressioni per fase, fermare regressioni non motivate, non cambiare OG/UX o ridurre verifiche per velocizzare.


## 02/12/2026 — Aggiornamento decisione CAR
La regola permanente in AGENTS.md elimina il vincolo di retrocompatibilità dei salvataggi delle build precedenti; i requisiti legacy del piano sopra sono storici e superati. Non bloccare K per CAR vecchi: servono gate identità/registrazione/capacità, dati verificati e round-trip di nuovi CAR in entrambi i mondi. Preservare tutti i dati e i riferimenti del catalogo.


## 02/12/2026 — Priorità temporanea della ricerca e dei blocchi
Per decisione utente, escludere per ora i 94 pacchetti OG 9697 non collegati al CE dal conteggio operativo di inserimento/ricerca 2627, senza eliminare dati o modificare la strategia futura dei due mondi. Ultimo log 01:40: 152 pacchetti 2627, 139 dati mancanti, 11 pronti, 1 identità/dipendenze e 1 capacità CE (audit RG: Coppa Italia Serie C, collegamenti qualificazione e sostituzioni). Non confondere capacità numerica club con meccanismi sportivi non collegati. Riportare la causa per singola competizione e separare i due mondi; nessun filtro runtime ancora modificato.


### 02/12 — Italy priority, major cup source card + exact-count source (prepared, not built)
Row ITA322 majorCupResearchInput: 44 unique native UUID/CE keys, 20 A+20 B+4 C, seven phases/45 matches. 24/06 official R32 programme (16 matches, 4/day 14–17 Aug), preliminary seed pairs and nominal remaining windows from CU200 (25/05); no future scores. Admission caveat; full graph and venue exceptions pending. ITA323 four seeds must be intersection of actual same-season major-cup membership and Serie C membership, not independently reconstructed prior winners/ranks. CE opt-in LEAGUE_MEMBERS expected_count requires exact count after eligibility/duplicate filters, fails locally rather than inventing entrant. For ITA323 use expected_count=4, join_phase=1, only_members_of C divisions, then ordinary C membership sources excluding already admitted seeds; activate only after major cup/graph works. Remaining: generic seeded graph (phase0 winners, late entry, >8 ties), previous-edition C playoff/cup winner replacements, exact C national playoff calendar (2026 template: 3,6,10/13,17/20,24/27 May, 2/7 Jun, official Lega Pro CU222/L https://www.lega-pro.com/com/2526-222L_Allegati_ABCD.pdf; 2027 dates not certified), promotion bridge to B, C playout and C/D regional exchange, UEFA links. No active CE JSON/OG/CAR changes. Test source added; C/Windows/gameplay NOT RUN. Candidate v389 reconcile with Claude before commit.


### 02/12/2026 — Generic seeded cup graph and cross-packet references (candidate)
Base HEAD 58aa638c v388, extends pending v389. V official Lega Serie A CU253 art3 (27/05/2024, applicable 2026/27), full text and extracted bracket table; CU209 24/06/2026 p1 screenshot SI, attachment/graphic screenshot failed. R32 24/06 programme verified. Seed graph derived from extracted bracket table P; no field promotion, no active JSON, no future scores. CE opt-in seeded_bracket extends existing SOURCES with entry_seed, winner phase0, max ties derived from CE entrants/2, dates from entrants, strict graph validation unique contiguous seeds/joins and previous winners, ENTRY_SEED_HOSTS preserving access rank, explicit first-edition order and existing final host draw. Existing SOURCES unchanged valid shape; no new result writer or schedule. Existing expected_count additionally waits all membership sources and refuses partial/blocked. Fixed prior malformed test listed entrants to objects. C synthetic 44/45 graph and negative duplicated winner test prepared, not executed. normalize.py adapter by structure, not country; reads UUIDs/keys and explicit graph, no invented next entrants; ITA322 candidate only, ITA323 lateEntrantsFrom exact packet 2627:ITA:322 expectedCount4 + current C union. inserter.py resolves exact same-world selected/active packet keys and propagates blocked refs/merge conflicts; compile_ce refuses unresolved refs and seeded graphs lacking successors/rules/dates. Scripts self-tests prepared, no Python/C/build/GP/CAR execution. JS graph cardinality, exact R32 pairs/dates, 44 seeds/45 matches and source preservation SI. Residual: validate full graph graphic/seed order, CE gate/new CAR, prior-edition phase selection with rank/eligibility replacements (second national playoff round), complete ordered access list UEFA/A/B/C, playoff calendar/rules, C/D regional exchange, actual qualification and viewer paths. No commit; reconcile with Claude capacity changes before publication.

## 02/12/2026 — RG-CE-ITALY-CUP / RG-DATA-COMPILER: isolated verification and strict guards
Base HEAD 58aa638c v388, pending v389. ST real local GCC -std=c11 -Wall -Wextra -Werror -pedantic with minimal stubs: exact seeded_bracket_joins/entries (FNV32 170bbc0b) and seeded_phase_entrants (7d93fe1d) copied byte-matched from pending engine, PASS 44 entrants/45 matches/late waves, 128 seeds, duplicate seed/winner, wrong join/count, unresolved winner refused; mock ledger, not whole CE. Python exact copied resolver/block_unready/selftest FNV f419434c and adapter f892c1af (before final card-V guard), PASS references/missing/wrong world, graph44/7 phases, missing successors, duplicate winner/bad UUID/tie dates refused, synthetic native keys. Full repo checkout unavailable (container git ls-remote DNS failure); no full C/Python suite or Windows/gameplay/CAR claimed. Fixed prepared integrated test leg=0/1 instead of 1/2; exact_season_members now distinguishes blocked/undefined/partial/duplicate/wrong world/kind from pending and requires all eligibility sources; single-leg explicit date lanes validate window and earliest. Card-level V required for identity/participants/format/calendar/regulation and V/NA qualification, no approval bypass; new guards not executed in full CE. blocks maps new vocabulary; matrix_packets retains unmet reasons and does not elevate unmapped identity; inserter per-row classes/lacuna and separate 2627 summary. No activation/commit. Estimated extra phase struct storage ~0.8KB/phase (~8KB/definition with ten phases), actual size/performance not measured. Remaining full previous-year access list + ranked playoff replacements, C playoffs/calendar/promotion, C/D and European links; reconcile with Claude; run actual gate.

## 02/12/2026 — RG-CE-CAPACITY / RG-DATA-COMPILER: Claude local phases 1–4+K report, remaining publication gates
Base remote HEAD 58aa638c26ee69c8270509e18645f65ed1dbe9dc v388. User relays Claude local uncommitted report (source/build/log not accessible remotely, not independently rerun). Report: extension >=2629 preserves legacy globals, signed int16 max32767; 255 additional segments per logical country claimed (verify actual packed/file/slot namespace and boundary rejection, not promise that many simultaneous segments), global arrays at ceiling, indexed catalog, pool excludes nationals/extension (86 false-inclusive to 17), manifest team_files.json and GUESTS aliases, current CAR minimal used length. K temporary CAM 8 clubs, idempotent, real repo data untouched. Claimed synthetic 5k/10k and 2ms add10k, indexed pool ~4ns; 3-season 33172 fixtures/555 editions/0 duplicates, advancement 22.5->20.1s, emit 4.3->3.8, validate 10.8->9.6, restore 3.3->2.9; sum 40.9->36.4s (-11.0%, not actual gameplay throughput). 70-season mock OG headless 840 monthly saves/restores with digest, zero duplicates, isolated tests + Windows compile reported SI, no new warnings reported; GP/START/CONTINUE/SAVE/EXIT/9697/CLASSIC/DIY/SEASON/QUICK OG/50Hz/peak RAM NP. Planner L initialized, all 134 leagues attempted, typed club/day key reported fixed. K incomplete: 16+EXTRA up to 30, missing nationality -> club country fallback, no OG leagues for new countries; CE definitions and publication gates still needed. V remote old native_clubs.py blob 5e48e5b9d9e25d4d57322b8325a63715354cd3c5 L97–140 nationality_table infers mapping by votes; L151–167 build_team substitutes club_nat and logs, not evidence of actual nationality. Require authoritative native mapping and explicit unknown only if existing OG readers safely support it; otherwise block/mark incomplete without false nationality. Preserve UUID/raw38/checksums/current EXTRA writer and alias ownership, no duplicate person/club, 16+0..14 extras, negative tests across migration/segments/limits and idempotence; do not activate incomplete data. Mobility test reported failing baseline: reproduce same test/config on parent and candidate, not independently confirmed. Claude local guides reportedly updated; reconcile with pending Italy tree after authorized push, no unilateral commit, no real data publication. RG-T04/05/10/14/16/19/20 pending actual integrated gate.

## Dominio K dopo le fasi 1-K (02/12/2026) — sostituisce le note precedenti su GUESTS_* e sul blocco di capacità
Un file per paese (nessun file ospiti per i club nuovi); paese con più di 256 club = un paese logico con segmenti `<PAESE>_2.json`…; registrazione nel manifest `data_json/worlds/2627/competitions/team_files.json` (nessuna modifica di `world_data.c`); un club presente solo in un file guest ma di un paese reale viene migrato (stessa identità) con alias nel manifest; esecuzione ripetuta = nessun duplicato. Capacità: tetto di `globalTeamNumber` (int16, 32767) e 255 segmenti per paese; nessun blocco 2629. Limiti: rose EXTRA fino a 30 e nazionalità mancante (oggi paese del club con nota nel rapporto) NON ancora gestiti; pubblicazione sui dati reali ancora da autorizzare dopo la prova in gioco.

**Dominio K — stato finale dell'infrastruttura (02/12/2026):** rose 16 + fino a 14 EXTRA (`squad_extras`), nazionalità dalla tabella del motore (nessun sostituto: club bloccato e giocatore nominato; EXTRA omesso con nota), migrazione GUESTS con EXTRA e alias, un file per paese + segmenti, paesi baked mai ampliati in coda, capacità lette dal motore, riepilogo `MANCANTI/ESCLUSI`. Dettagli e misure: `docs/CAPACITY_EXPANSION_PLAN.md` §10. Il motore dell'inseritore è chiuso; restano lacune di DATI e di definizioni CE, elencate lì.

## 03/12/2026 — Evidenze distribuite, riconoscimento per tutti i paesi, partecipanti manuali
**Riconoscimento (`candidate_registration.py`):** sono identità revisionate gli audit di competizione con nome e identità V, edizione `2026/27` o `2026` (anno solare) e ambito di ricerca (`RESEARCH_ONLY_NOT_RUNTIME_OR_JULY1_MEMBERSHIP` oppure `*_NOT_CANONICAL_OPERATIONAL_CLOSURE`). Prima il solo secondo ambito veniva letto: 3 identità, tutte CAM; ora 19 in 16 paesi. Gli altri audit di competizione sono elencati con il motivo (`NON RICONOSCIUTA`, oggi 9: nome/identità P). Una riga di matrice già registrata viene aggiornata (stesso id) quando le sue evidenze cambiano.
**Collegamenti (`evidence_links.py`, `SWOS_Roster_Research/results_2627/evidence_links/<CC>.json`, schema `SWOS_EVIDENCE_LINKS_1`):** solo collegamenti espliciti dossier (nome+head, unico) → sezione → identità + edizione; una sezione di altra edizione è rifiutata (la League Cup 2023 non si trasferisce al 2026/27); un'identità citata solo nei dossier si dichiara con `define` (Cambodian Super Cup). Il blocco `fields` di una sezione è la valutazione SUCCESSIVA del ricercatore: applicata nell'ordine del file, sostituisce la precedente (anche al ribasso) e resta in `history`. Le evidenze senza valutazione sono elencate, mai promosse. I dossier non sono modificati.
**Rapporto:** per ogni identità, edizione, campi chiusi su 12, ogni campo mancante con il riferimento alle prove (`file#dossier.sezione.chiave`) e gli stati cambiati.
**Partecipanti manuali (`bindings.py`, solo modulo e file: nessuna voce di menu, la UI dell'inseritore NON si modifica senza richiesta; `docs/competition_research/bindings/<mondo>/<CC>.json`):** si indica il record (numero paese:ordinale+1 + uuid); nessun duplicato; record sparito o cambiato = errore. È un'assegnazione, non una qualificazione né una prova.
**Limiti APERTI (l'inseritore NON è completo):** gli stati P restano P: nessuna competizione revisionata ha oggi tutti i 12 campi V/NA; il normalizzatore non costruisce grafi di fasi, calendari completi, regole di movimento o qualificazione dagli audit; le assegnazioni manuali non alimentano ancora la definizione CE; nessuna registrazione CE nuova; i collegamenti esistono solo per CAM (gli altri paesi non hanno dossier trasversali); il mondo 9697 non ha audit. UI di gioco invariata.

## 03/12/2026 — Conversione generale campionato -> definizione CE (`evidence_ce.py`, NON pubblica)
Per qualsiasi campionato revisionato senza lega OG: competizione CE di tipo 0 (una fase TABLE, prime squadre elencate, edizioni successive = stesse squadre per classifica). Richiede participants, format, roundDates, competitionDays V (o P approvati) e le squadre collegate; il resto è elencato come mancante nel log, nessuna fase viene tagliata. Verifica 17 campionati con tutti i P approvati: solo Thai League 1 manca soltanto delle squadre (0/16); gli altri non hanno date o formato strutturati nei dossier. APERTO: assegnazione id, scrittura in ce_competitions.json, gate del motore, promozioni/retrocessioni fra due competizioni CE, split, coppe.

## 03/12/2026 — Seconda fase con split (CE e inseritore)
**CE (generico):** fase TABLE con `"split":{"sizes":[6,5],"carry":true}`: dopo la tabella singola precedente, il gruppo g prende le successive `sizes[g]` squadre per classifica; con `carry` i risultati della prima fase restano nelle tabelle (una sola volta; gli scontri diretti usano solo le gare della fase corrente); classifica finale = tutto il gruppo alto sopra il successivo. File: `expanded_ce_engine.c/.h`, `expanded_ce_table.c`, `expanded_ce_rules.h` (`carry_stage`). Test `SPLIT_LEAGUE_11_CLUBS...` (110+30+20 gare, punti portati, ordine finale) PASS; test CE e ciclo mondo 3 stagioni invariati; build Windows OK. Non provato in gioco né SAVE/CONTINUE di un'edizione a split.
**Inseritore (`evidence_ce.py`):** legge `format.stage2.top/bottom` e `carryStage1Results`; la seconda finestra parte il giorno dopo l'ultima data pubblicata della prima fase. Giorni con conteggio 0 non sono giorni di gara. Stato Cambogia con P approvati: League 2 costruibile (mancano solo le squadre nei file); Premier League: manca la data dell'ultima partita (candidate 17/05 e 29/05, non confermata).

## 03/12/2026 — Dalla ricerca al gioco, tramite l'inseritore (`evidence_publish.py`)
Guidato solo da dati: `docs/competition_research/approvals/<mondo>/<CC>.json` (campi P accettati dall'utente, decisioni `set`, squadre con fonte rosa/divisa/allenatore, `provisionalValues`). L'inseritore (modi di scrittura, selezione che include il paese) costruisce in una copia: club (dominio K: file del paese, EXTRA, migrazione dei club già nel gioco dichiarati `native`), banca allenatori, definizioni CE (`evidence_ce`), verifica nel motore (gate), poi scrive. Seconda esecuzione: nessuna modifica. Nessun menu nuovo.
**Cambogia inserita:** CAMBODIA.json (numero 99, 16 club: 9 nuovi di Premier League, Svay Rieng e Phnom Penh Crown migrati con alias, 5 di League 2), squad_extras, team_files.json, competizioni CE 6539266 (Premier League, 11 club, 22 giornate + split 6/5) e 6539522 (League 2, 5 club, 4 incontri). Gate CE: entrambe CE_PASS; ciclo mondo 3 stagioni PASS.
**Provvisori (da correggere):** divise di Svay Rieng, Phnom Penh Crown (guest, conservate) e delle 5 di League 2 (bianco/blu); divisa trasferta di ISI Dangkor Senchey; allenatori «COACH TBD» per Phnom Penh City, Lion King, Chheu Tom Pursat (nomi solo in khmer nella ricerca); skill e prezzi 0; ultima giornata 29/05 decisa dall'utente.
**Non incluso:** coppe (Hun Sen Cup, Super Cup), promozioni/retrocessioni e spareggio fra le due serie, qualificazione AFC. **Anomalia trovata, non corretta:** i giocatori cambogiani dei club guest hanno nazionalità 134 (Laos nella tabella del motore; Cambogia è 201).

## 03/12/2026 — Nazionalità cambogiana e file CE
Svay Rieng e Phnom Penh Crown: 16+16 giocatori 134 (Laos) -> 201 (Cambogia) in GUESTS_AFC.json e CAMBODIA.json (decisione utente). `evidence_publish` ora modifica `ce_competitions.json` in modo minimo (`patch_text`), non lo riformatta più. APERTO: promozione/spareggio CPL-League 2: con 11 club il regolamento non definisce la retrocessione diretta (serve decisione); qualificazione AFC: nessuna competizione AFC nel CE.

## 03/12/2026 — Promozione, retrocessione e spareggio (Cambogia)
Blocco `movement` nel file di approvazione (regola di gioco dell'utente: Premier a 11; prima di League 2 sale, ultima scende, spareggio 10a-2a andata/ritorno a giugno). `evidence_publish.movement` scrive la coppa di spareggio (id 6539778) e le sorgenti delle edizioni successive. Gate 3 anni: tutte e tre CE_PASS, edizioni 2027 con 11/5/2 squadre. Allenatori forniti dall'utente (`coachName`, `keepCase`), banca allenatori collegata ai record. AFC non collegata (nessuna competizione AFC nel CE).

## 03/12/2026 — Paese nuovo nei menu e selezionabile
`evidence_publish.apply_country_menu` scrive nel manifest `team_files.json` i campi `display`, `fifa`, `region` (80..85), `confed`, `divisions [{name,clubs}]` e la divisione di ogni squadra. Il gioco li legge (`world_manifest.c`) e `world_manifest_install.c` crea nome paese e record di lega per i menu, aggiunge il paese al continente e nasconde la riga inattiva con lo stesso codice FIFA. Il record di lega serve solo a menu/identità: il CE resta l'unico autore di calendario e risultati.
Prove: build Windows, 82/82 script di test (3 LWE ritirati), avvio senza finestra con `--world=2627` (`[world-manifest] COUNTRY CAMBODIA number=99 region=84 divisions=2 compId=254`). NON provati in gioco: menu WORLD, scelta club, carriera, SAVE/CONTINUE.

## 03/12/2026 — Calendario, statistiche e regole dei campionati di un paese nuovo
L'inseritore scrive nel manifest `divisions[].competition` = id CE della serie. La riga del campionato (VIEW WORLD e VIEW COMPETITIONS in carriera) apre la stessa schermata OG del CE degli altri campionati; i pulsanti CE doppi per quelle serie non vengono più aggiunti (resta quello dello spareggio). NON provato in gioco, in particolare la classifica marcatori.

Limite paesi nuovi rimosso lato identificativi (03/12/2026); resta la capienza di 64 paesi per continente della schermata OG.

## Coppe, supercoppe, playoff e correzioni a domande (03/12/2026)

- **Coppe e supercoppe** (categorie diverse da LEAGUE_DIVISION): dopo i campionati l'inseritore chiede se inserirle, le partecipanti (numeri, o T per tutte nelle coppe; due squadre nella supercoppa), per ogni turno partita secca o andata/ritorno e data/e, panchina e sostituzioni. Diventano competizioni CE `type 1` (`approval.cups`). Turni successivi in tabellone, primo turno a sorteggio con i bye necessari, testa di serie in casa, riposo minimo 1 giorno.
- Ammonizioni (solo coppe): l'inseritore chiede dopo quante scatta una giornata di squalifica (`approval.cups[].yellows` -> `player_discipline`, `match.discipline` 1). Verificata solo l'accettazione del motore, non la squalifica in partita.
- Squadre TEST: nella coppa si possono creare squadre non presenti nel gioco (`testClubs`): 16 giocatori TEST, fuori da ogni serie, elencate in `test_clubs.json` come `real_clubs_with_test_players` (le partite si giocano). Dal secondo anno la qualificazione puo indicare squadre FISSE (opzione 5).
- Supercoppa: dal secondo anno puo prendere campione + vincitrice coppa; altrimenti stesse squadre. Se una squadra vince entrambe si sceglie (`approval.cups[].double`): `league` = seconda del campionato, `cup` = seconda della coppa (fonte motore `else_next` su `CUP_WINNER`, aggiunta 03/12/2026; caso Cambodian Super Cup 2026, regolamento 1.1.1).
- **Turni preliminari / ingressi successivi** (coppe): turno per turno si chiede chi entra (`rounds[].enter` -> `join_phase`); il totale di ogni turno deve essere pari e si deve poter arrivare a una finale; massimo 8 turni. Un turno con nuovi ingressi e sorteggiato, gli altri seguono il tabellone.
- **Regole per turno**: partita secca o andata/ritorno, supplementari si/no, gol in trasferta. Se resta pari si va sempre ai rigori (ripetizione della partita non supportata).
- **Qualificazioni dal secondo anno** (`rounds[].next`): stesse squadre, tutte le squadre di un campionato, posizioni X-Y, vincitrice di un'altra coppa. Fonti sovrapposte (es. una retrocessa contata due volte) fanno rifiutare la competizione (`QUALIFICAZIONI` / `BLOCCATA_DAL_SECONDO_ANNO`). Le posizioni di classifica di entrambi i campionati sono la scelta sicura.
- **Playoff di campionato**: solo se la ricerca segnala `format.stages`/`format.playoff` e solo "prime N in classifica a eliminazione diretta" (`approval.playoffs`). E una competizione separata alimentata da LEAGUE_RANK, dal primo anno. LIMITE: per il motore il campione del campionato (classifiche, qualificazioni, supercoppa) resta il primo della stagione regolare, non il vincitore dei playoff. Gironi, playout e altri formati restano bloccati.
- **Correzioni**: se esistono risposte, la prima domanda chiede se correggerne una; la voce scelta viene cancellata e richiesta di nuovo. LIMITI: rose di squadre gia entrate nel gioco non rifatte; una competizione gia pubblicata non viene cancellata se poi si risponde NO.
- Una data in cui una squadra ha gia un'altra partita fa fallire la verifica CE ("NON GIOCATA", nessuna scrittura).
- Prove (copia temporanea, ricerca CAM con playoff simulato su League 2): coppa 16 squadre a 5 turni con ingressi ai turni 1-3 e qualificazioni per posizioni (CE_PASS, 2 edizioni), supercoppa e playoff a 4 CE_PASS; configurazioni sovrapposte rifiutate senza scrivere. Gol in trasferta e `tutte le squadre` non provati fino in fondo. NON PROVATI: BAT con tastiera, partite giocate in gioco, playoff da ricerca reale.

## Inserimento a domande (03/12/2026, `tools/data_compiler/evidence_ask.py`)
- Quando: inserimento (non verifica) di **un solo paese o competizione** (voce 2 del menu), solo campionati. Menu e layout invariati.
- Chiede una cosa alla volta, con riga vuota tra i blocchi: dati P da accettare, valori mancanti per la conversione CE (squadre, incontri, date, giorni, seconda fase), panchina/sostituzioni, partecipanti, nomi oltre 16 lettere, squadra già presente, rosa/maglie/allenatore, giocatori mancanti per arrivare a 16, promozioni/spareggio. `0` ferma.
- Le risposte restano in `docs/competition_research/approvals/2627/<CC>.json` (non richieste di nuovo; nuovi campi `research`, `coachName`, `addPlayers`, `kitOverride`, `squad.from=typed`). Poi `evidence_publish` costruisce e scrive solo se il gate CE passa.
- Non coperti: coppe, supercoppe, fasi playoff dentro un campionato, divisioni oltre due per la promozione. Una risposta sbagliata si corregge oggi solo nel file di approvazione.
- Prove: copia temporanea, risposte automatiche — THA (48 domande, Thai League 1, CE_PASS, scritta nella copia); CAM (0 domande, nessuna modifica); `inserter.py --self-test` PASS. NON provati: doppio clic sul BAT con tastiera, gioco con il paese così inserito.

## Coppe con tabellone pubblicato (03/12/2026)

Nel file approvals/2627/<PAESE>.json: `bracketCups` (squadre in ordine di testa di serie con il turno di ingresso, accoppiamenti di ogni turno, `W2.3` = vincitrice della sfida 3 del turno 2, fonti delle edizioni successive) e `successors` (cambia solo le fonti di una competizione gia presente, es. supercoppa). Esempio: approvals/2627/ITA.json. Menu e domande invariati.

## `season_offset` nelle fonti (03/12/2026)

`"season_offset": 1` in una fonte di `next_entrants` prende l'edizione della fonte dell'anno precedente a quello
dell'edizione che si compone, invece dell'ultima scaduta prima del suo inizio. Serve quando la fonte scade dopo
quell'inizio: spareggi giocati a giugno, campionato inferiore che riparte piu' tardi del superiore.
L'inseritore lo mette da solo nelle promozioni e negli spareggi (`movement`, `from_season`).

## 03/12/2026: chiavi di approvazione usate per l'Italia

- `bracketCups.<chiave>.next` con `{"access": {"members": [divisioni], "upper": [divisioni superiori], "prelim": N,
  "playoutFrom": a, "playoutTo": b, "discipline": n, "drawFrom": m}}`: la coppa prende tutti i club delle divisioni
  `members`; N entrano al preliminare (neopromossi da fuori, retrocessi da `upper`, rimasti dopo il play-out
  nei posti a..b, i `discipline` con piu' punti cartellino, il resto estratto tra gli `m` migliori rimasti), gli altri
  al turno successivo. Posti del tabellone riempiti da nord a sud (coordinate di `club_locations.json`).
- `rounds[].rest`: giorni minimi di riposo (andata e ritorno a date lontane).
- `leagueClubs`: club del pool aggiunti a un girone. `leaguePlayouts`: play-out delle divisioni.
  `geographicExchange` (con `bottomExchange`): gironi rifatti per posizione e scambio col pool.
- I club oltre lo slot 255 di un paese (file segmento) hanno chiave `paese:slot+1`.
- `geographicExchange.towns` (es. `geo/2627/ITA.json`): elenco `clubs` con `name`, `town`, `pool` per il pool,
  `lat`/`lon`. L'importatore scrive `competitions/club_locations.json` con chiavi e divisioni prese dalle squadre.
  Senza `lat`/`lon` le coordinate si leggono da `tools/data_compiler/.cache/geonames/<geonames>.txt` (dump GeoNames
  del paese, scaricato a parte, CC BY 4.0, solo comuni); nome mancante o ambiguo: riga `BLOCCATE CITTA` e vanno scritte a mano.
