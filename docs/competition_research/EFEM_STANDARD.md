# Standard dati numerici mondo 2026/27 (decisione utente, 03/12/2026)

Sostituisce ogni indicazione precedente sulla fonte dei numeri.

- Fonte principale per i dati numerici di club e giocatori: **EFEM.club**, database FM27 con versione fissata per tutta la raccolta (**27.0.0**).
- Current Ability, Max Potential e Predicted Potential sono tre campi distinti.
- Club, quando disponibili: EFEM Score, Reputation, Training, Youth, Coaching, Recruitment, Squad Value, Transfer Budget, Wage Budget.
- Giocatori: EFEM Value, Estimated Buy Price, Wage, Contract.
- Valori originali EFEM, senza conversioni in raccolta.
- Valori FM ed EFEM mai mescolati. I dati FM già raccolti (`SWOS_Roster_Research/results_2627/fminside/`) si conservano con la loro provenienza.
- Altre fonti solo per completare rose, allenatori, presidenti, stemmi e maglie.
- Se un club o un dato manca in FM27, si guarda l'edizione precedente più recente (regola utente, 04/12/2026): si segna l'edizione di provenienza e non si sovrascrive un dato FM27.
- Dato non disponibile = mancante, mai inventato.
- La conversione nella scala di SWOS sarà un algoritmo universale, da definire.

## Strumento e campi
`tools/data_compiler/efem_collect.py` (una pagina pubblica per club; `/api/` vietata). Dati locali, non pubblicati:
`SWOS_Roster_Research/results_2627/fm27/`.

| Richiesto | Campo EFEM |
|---|---|
| Current Ability / Max Potential / Predicted Potential | `currentAbility` / `maxPotentialAbility` / `predictedPotentialAbility` |
| EFEM Score, Reputation | `efemScore`, `reputation` |
| Training / Youth | `trainingFacilities` / `youthIntakeRating` (anche `youthFacilities`) |
| Coaching / Recruitment | `youthCoaching`, `coachAbility` / `youthRecruitment` |
| Squad Value | `totalPlayerRecommendedBuyPrice` ("Total Player Value" sul sito) |
| Transfer Budget / Wage Budget | `transferBudget` / **non esposto** (solo `averageWage`) |
| EFEM Value / Estimated Buy Price | `recommendedBuyPrice` / `askingPrice` (corrispondenza dedotta dalle etichette delle pagine) |
| Wage / Contract | `wagePerWeek` / `contractExpiryDate` |
| Presidente | non esposto (staff: Manager, Assistant, Director) |

## 04/12/2026 — BAT collector: actual FM27 schema and missing-field rule
- Actual checked-in FM27 sample: player id, clubName, primaryNationality, positionProficiency, raw numeric price/wage. Use positively verified male club scope, unique source ID/name and non-conflicting current membership; unresolved loans and ambiguous identities only leads. Preserve raw value units (no inferred currency), max PA vs predicted PA, natural positions (100) and raw proficiency. EFEM value is provider recommendedBuyPrice estimate, not FM market value. 1900/0001 contract dates are raw sentinel, not real contract.
- Club explicit CA/PA and stadium capacity are collected when exposed; attendance, playerRating/playerPotentialRating, fmPotential and staff ability never substitute for CA/PA or capacity. Save actual preferred tactic if exposed; store provider formation ratings and highest-rated recommendation separately. Ties retained. No inferred preferred tactic.
- Download original verified public raster crest, not only URL; content-addressed local files in results_2627/crests/<FIFA>/<clubID>/<SHA256>.<ext>, reject placeholders and disallowed routes; actual file hash required for coverage. Manager from exact head coach/manager role; save independent coaches/2627.json via existing writer with source identity and candidate career evidence, no automatic native/current assignment. One writer at a time.
- Target 30 distinct real source players; search permitted FM27 first-team factual rows and missing EFEM profiles, no FM numerical substitutes. Unknown gaps remain DEFERRED, never fabricate a roster. Candidate count is not actual native import or proof of July-1 squad.
- Report effective fields per FIFA country and EFEM/FM source using active SQLite database (.restart for ordinary BAT option 1); distinct added/updated/lost fields, real image files and coach IDs, roster gaps. Offline option 2 uses published shards. Field counts are coverage, not independent downloads.

## 04/12/2026 — Third FM factual source and unresolved club identities
User approves Sortitoutsi FM27 alongside FMInside/FMBlog, for the same authorized missing facts only. EFEM 27.0.0 remains the exclusive numeric source except the previously authorized factual wage/contract/wage-budget fields. Sortitoutsi FM27 guide may differ in patch or have inaccurate guide values. No numerical mixing, no inference of actual preferred tactic, no attendance-to-capacity substitution. Team/loan and senior assignment scope must be verified; team-only rows are EFEM profile leads. Public route seeds in EFEM_CLUB_ROUTE_LEADS.json are lookup hints only, not verified identities. Keep gender/version/nation/UID/name checks, no fuzzy binding and no access-control bypass. Country report distinguishes unidentified labels, unsearched labels, verified source IDs and incomplete fields/rosters. Actual live Sortitoutsi parser/access NP; see RG-EFEM-DEFERRED-IDENTITY.
