/* SWOS Expanded — Fase 2: standings and knockout decisions from the ONE CE
 * ledger, under the competition's own rules (expanded_ce_rules.h).
 * Readers only: never writes a score, never simulates. Pure C11.
 *
 * Stage encoding (CE fixture key, also used by the engine):
 *   stage = (phase << 8) | group      group 1..254 for a league/group table,
 *                                     group 0xFF for a knockout phase
 * (stage is never 0: ExpandedFixtureKey_Valid). Existing type0 league
 * fixtures use stage 1 = phase 0, group 1.
 */
#ifndef EXPANDED_CE_TABLE_H
#define EXPANDED_CE_TABLE_H
#include "expanded_ce_rules.h"
#include "expanded_universal_fixture_registry.h"
#include "expanded_ce_snapshot.h"

#define EXP_CE_STAGE(phase,group) ((((uint32_t)(phase))<<8)|(uint32_t)(group))
#define EXP_CE_STAGE_PHASE(stage) ((uint32_t)(stage)>>8)
#define EXP_CE_STAGE_GROUP(stage) ((uint32_t)(stage)&0xffu)
#define EXP_CE_KO_GROUP 0xffu
/* One shared regular fixture stage, counted in both group tables, never KO. */
#define EXP_CE_CROSS_GROUP 0xfeu

/* score.flags bits written by the OG adapters (witness). */
#define EXP_CE_SCORE_EXTRA_TIME 0x01u  /* extra time was played */
#define EXP_CE_SCORE_PENALTIES  0x02u  /* shoot-out was played */
#define EXP_CE_SCORE_POSITION_PSO 0x04u /* v00.13.358 group shoot-out for the RANKING only
                                         (EURO Art 20.02): result, points and goals
                                         unchanged; penalties_home/away hold it */
#define EXP_CE_SCORE_START_HISTORY 0x08u /* verified pre-START, never an OG witness */
typedef struct ExpCeInitialDeduction { uint32_t club, points; } ExpCeInitialDeduction;
/* Immutable rules of a seeded edition; loaded from the same START JSON
 * on START and CONTINUE. Older unseeded CARs are not retroactively changed. */
void ExpCeTable_HistoryReset(void);
int ExpCeTable_HistoryAdd(ExpandedEditionKey edition,uint32_t played,
    const ExpCeInitialDeduction *deductions,uint32_t count);
/* Opt-in grouped START witness. Cross stage has no deductions; each group
 * certifies its own count and refers to the same cross witness. */
int ExpCeTable_HistoryAddStage(ExpandedEditionKey edition,uint32_t stage,
    uint32_t carry_stage,uint32_t played,const ExpCeInitialDeduction *deductions,uint32_t count);
/* One atomic registration of ordinary group witnesses. */
int ExpCeTable_HistoryAddGroups(ExpandedEditionKey edition,uint32_t groups,
    const uint32_t *played,const ExpCeInitialDeduction *const *deductions,const uint32_t *counts);
int ExpCeTable_HistoryAddJoint(ExpandedEditionKey edition,const uint32_t played[3],
    const ExpCeInitialDeduction *a,uint32_t na,const ExpCeInitialDeduction *b,uint32_t nb);
void ExpCeTable_SnapshotWrite(ExpCeSnapBuf *b);
int ExpCeTable_SnapshotRead(ExpCeSnapRd *r);

typedef struct ExpCeTableRow {
    ExpandedClubKey club;
    uint32_t played,wins,draws,losses,goals_for,goals_against,away_goals_for;
    uint32_t away_wins;            /* v00.13.355 */
    uint32_t points;
    uint32_t away_goals_against;
    /* v00.13.358 sums over the opponents met in the stage (UCL 2026/27 art 18
     * comparator): their points, goal difference and goals for */
    int64_t opp_points, opp_goal_diff, opp_goals_for;
    uint32_t rank; /* 1-based after sorting */
} ExpCeTableRow;

/* Optional OG name comparator (EXP_CE_TB_NAME): <0 if a sorts first. */
typedef int (*ExpCeNameCompare)(void *user,ExpandedClubKey a,ExpandedClubKey b);

/* Table of (edition, stage). Rows include every club of the stage, also
 * those that have not played yet. 1 ok, 0 invalid/CLAIMED/overflow. */
/* League points a cup of the season before gives to its winner and finalist (the cup definition names the
 * league tables). `aggregate` = the whole-year table of a league played in two halves. 1 = found. Set by the
 * engine; worked out at every computation from the cup's final, nothing is saved. */
typedef int (*ExpCePriorFinal)(ExpandedEditionKey edition,int aggregate,uint8_t points[2],ExpandedClubKey out[2]);
void ExpCeTable_SetPriorFinal(ExpCePriorFinal fn);
int ExpCeTable_Compute(const ExpandedUniversalRegistry *r,
                       ExpandedEditionKey edition,uint32_t stage,
                       const ExpCeTableRules *rules,
                       ExpCeNameCompare name_cmp,void *user,
                       ExpCeTableRow *rows,uint32_t capacity,uint32_t *used);
/* Same standings and LOT order, plus the 1-based first rank of each
 * equivalence class immediately BEFORE terminal LOT. The caller supplies
 * capacity class entries. Requires terminal LOT; no fixtures or results written.
 * Complete-stage/decisive-placement checks remain the lifecycle's responsibility. */
int ExpCeTable_ComputeBoundary(const ExpandedUniversalRegistry *r,
    ExpandedEditionKey edition,uint32_t stage,const ExpCeTableRules *rules,
    ExpCeNameCompare name_cmp,void *user,ExpCeTableRow *rows,uint32_t capacity,
    uint32_t *used,uint32_t *boundary_class);
/* One exact regular table stage of an aggregate. The caller supplies the
 * expected complete fixture count from its certified competition format. */
typedef struct ExpCeTableSource {
    ExpandedEditionKey edition;
    uint32_t stage, fixtures;
} ExpCeTableSource;
/* Complete multi-stage / multi-edition standings (e.g. an annual table).
 * Read the original ledger, never create fixtures or copy scores into CAR.
 * Every source and member must be unique; expected_games is in member order.
 * Only explicitly selected regular TABLE stages, all PLAYED, are counted.
 * Failure (including pruned/incomplete history) leaves *used == 0.
 * No carry_stage or edition-local ACCESS_LIST/INTERIM_RANK/FIFA_RANK here.
 * Caller must certify family, stage shape, common points rules and retention. */
int ExpCeTable_ComputeAggregate(const ExpandedUniversalRegistry *r,
    const ExpCeTableSource *sources,uint32_t nsources,
    const ExpandedClubKey *members,const uint32_t *expected_games,uint32_t nmembers,
    const ExpCeTableRules *rules,ExpCeNameCompare name_cmp,void *user,
    ExpCeTableRow *rows,uint32_t capacity,uint32_t *used);

/* v00.13.355 data hooks of the generic criteria (set by the engine):
 *  access(user, edition, club) -> access-list rank (1 best), 0 unknown;
 *  discipline(user, event_id, &home, &away) -> 1 known points of a played
 *  fixture, 0 unknown (QUICK results carry no cards). */
typedef uint32_t (*ExpCeAccessRank)(void *user,ExpandedEditionKey edition,ExpandedClubKey club);
typedef int (*ExpCeDisciplineOf)(void *user,uint64_t event_id,uint32_t *home,uint32_t *away);
void ExpCeTable_SetHooks(ExpCeAccessRank access,ExpCeDisciplineOf discipline,void *user);
/* sendings-off per fixture (RED_CARDS / YELLOW_CARDS) */
void ExpCeTable_SetRedsHook(ExpCeDisciplineOf reds);
/* Per-fixture youth starter witness: 1 returned, home/away state 1 an eligible
 * youth started, 2 none did (all eleven identified), 0 not provable. */
void ExpCeTable_SetYouthHook(ExpCeDisciplineOf youth);
/* v00.13.357 rank of a club in the edition's interim snapshot (INTERIM_RANK) */
void ExpCeTable_SetInterimHook(ExpCeAccessRank interim);
/* Declared empty group slots: returns the automatic wins (3-0) each real club
 * gets in this stage/group against the missing opponents (0 = none). */
typedef uint32_t (*ExpCeAutoWins)(void *user,ExpandedEditionKey edition,uint32_t stage,uint32_t real_clubs);
void ExpCeTable_SetAutoWinsHook(ExpCeAutoWins auto_wins);
/* rules of the opening table of an edition, for EXP_CE_TB_OPENING_RANK */
typedef const ExpCeTableRules *(*ExpCeOpeningRules)(ExpandedEditionKey edition);
void ExpCeTable_SetOpeningHook(ExpCeOpeningRules rules);
/* v00.13.358 FIFA ranking position of a national team (FIFA_RANK criterion) */
void ExpCeTable_SetFifaHook(ExpCeAccessRank fifa);
/* v00.13.376 derived stage index (RG-CE-FORWARD-PERF): positions of the
 * fixtures of (edition, stage) in registry order. Returns 1 and *n (rows
 * copied up to cap) when the index is valid for this registry, 0 = the
 * reader falls back to the full scan (same result, never an authority). */
typedef int (*ExpCeStageRows)(const ExpandedUniversalRegistry *r,ExpandedEditionKey edition,
                              uint32_t stage,uint32_t *pos,uint32_t cap,uint32_t *n);
void ExpCeTable_SetRowsHook(ExpCeStageRows rows);
/* 1 = every fixture of (edition, stage) is PLAYED (no SCHEDULED/CLAIMED). */
int ExpCeTable_StageComplete(const ExpandedUniversalRegistry *r,
                             ExpandedEditionKey edition,uint32_t stage,
                             uint32_t *fixtures);

typedef enum ExpCeTieResult {
    EXP_CE_TIE_INVALID = -1,
    EXP_CE_TIE_PENDING = 0,     /* a leg is not played yet */
    EXP_CE_TIE_DECIDED = 1,
    EXP_CE_TIE_UNRESOLVED = 2   /* level although the rules need a winner */
} ExpCeTieResult;
/* Knockout tie (edition, stage, tie): legs from the rules, aggregate, away
 * goals only if the rules enable it, then the penalties stored with the
 * DECIDING leg. home/away of leg 1 define the pair. */
ExpCeTieResult ExpCeTie_Resolve(const ExpandedUniversalRegistry *r,
                                ExpandedEditionKey edition,uint32_t stage,
                                uint32_t tie,const ExpCeMatchRules *rules,
                                ExpandedClubKey *winner,ExpandedClubKey *loser);
/* For the second leg (or a single match) of a tie: what OG must do if the
 * score is level at the end of regulation. first-leg goals are returned
 * from the HOME side's point of view of the match being played. */
int ExpCeTie_MatchContext(const ExpandedUniversalRegistry *r,
                          const ExpandedUniversalFixture *f,
                          const ExpCeMatchRules *rules,
                          uint8_t *decides_tie,
                          uint16_t *home_first_leg_goals,
                          uint16_t *away_first_leg_goals);
#endif
