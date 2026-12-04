# Standard dati numerici mondo 2026/27 (decisione utente, 03/12/2026)

Sostituisce ogni indicazione precedente sulla fonte dei numeri.

- Fonte principale per i dati numerici di club e giocatori: **EFEM.club**, database FM27 con versione fissata per tutta la raccolta (**27.0.0**).
- Current Ability, Max Potential e Predicted Potential sono tre campi distinti.
- Club, quando disponibili: EFEM Score, Reputation, Training, Youth, Coaching, Recruitment, Squad Value, Transfer Budget, Wage Budget.
- Giocatori: EFEM Value, Estimated Buy Price, Wage, Contract.
- Valori originali EFEM, senza conversioni in raccolta.
- Valori FM ed EFEM mai mescolati. I dati FM già raccolti (`SWOS_Roster_Research/results_2627/fminside/`) si conservano con la loro provenienza.
- Altre fonti solo per completare rose, allenatori, presidenti, stemmi e maglie.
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
