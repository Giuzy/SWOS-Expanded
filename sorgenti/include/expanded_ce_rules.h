/* SWOS Expanded — Fase 2: universal, versioned competition rules.
 *
 * ONE rules model for every competition of every world (type0 leagues,
 * type1 cups, type2 multi-phase). Pure C11: no SDL, no OG globals, so the
 * same code is used by the runtime CE and by the isolated tests.
 *
 * Two families of rules:
 *  - table rules  (points, ordered tie-breakers) for league/group phases;
 *  - match rules  (legs, winner required, extra time, penalties, away goals,
 *                  bench size, substitutions, substitution windows, half-time
 *                  and extra-time allowances, OG discipline mode).
 *
 * OG mapping (V, source audit 23/11/2026):
 *   bench       -> InitializeInGameTeamsAndStartGame maxSubs -> _gameMaxSubstitutes
 *   subs        -> InitializeInGameTeamsAndStartGame minSubs -> _maxSubsPerTeam
 *   discipline  -> paramD3 (competition byte 0x3C): 1 domestic, 0 continental/
 *                  national (checkEuropeanCupsAndClear3C); player_injury_status
 *   extra_time  -> _extraTimeState=1, penalties -> _penaltiesState=1,
 *   away_goals  -> _playing2ndGame=1 on the second leg (game_state.c).
 * Native league record byte subsAndMaxSubs: hi nibble subs, lo nibble bench
 * (0x35 = 3 from 5). Windows/half-time/extra-time allowances do not exist in
 * OG: they are applied by a CE-only adapter during CE matches.
 *
 * Nothing here invents a rule: a missing value is MISSING (validator error),
 * never a European default. The OG native provenance is used only where the
 * value really comes from the OG record of that competition.
 */
#ifndef EXPANDED_CE_RULES_H
#define EXPANDED_CE_RULES_H
#include <stddef.h>
#include <stdint.h>

#define EXP_CE_MAX_TIEBREAK 16u /* v00.13.355: 16 (hash keeps the first 10 slots as before) */
/* OG roster: 16 players, 11 starters -> at most 5 on the bench. */
#define EXP_CE_OG_MAX_BENCH 15u   /* v322: 11+15 match squad (extended bench, RG-MATCH-BENCH-EXT) */

typedef enum ExpCeProvenance {
    EXP_CE_PROV_MISSING = 0,
    EXP_CE_PROV_OG_NATIVE = 1,      /* the OG record of this competition */
    EXP_CE_PROV_JSON_VERIFIED = 2,  /* JSON with a verified real source */
    EXP_CE_PROV_JSON_TEMPLATE = 3   /* JSON game template (not official) */
} ExpCeProvenance;

typedef enum ExpCeTieBreak {
    EXP_CE_TB_END = 0,
    EXP_CE_TB_POINTS,
    EXP_CE_TB_GOAL_DIFF,
    EXP_CE_TB_GOALS_FOR,
    EXP_CE_TB_WINS,
    EXP_CE_TB_AWAY_GOALS_FOR,
    EXP_CE_TB_H2H_POINTS,      /* mini-table among the tied clubs only */
    EXP_CE_TB_H2H_GOAL_DIFF,
    EXP_CE_TB_H2H_GOALS_FOR,
    EXP_CE_TB_H2H_AWAY_GOALS,
    EXP_CE_TB_NAME,            /* OG: alphabetical club name (native sort) */
    EXP_CE_TB_LOT,             /* deterministic game draw (CE, documented) */
    /* v00.13.355 (UEFA Nations League art. 15/19, generic): */
    EXP_CE_TB_H2H_REAPPLY,     /* re-apply the preceding H2H criteria to the
                                  clubs STILL level only (subset) */
    EXP_CE_TB_AWAY_WINS,
    EXP_CE_TB_DISCIPLINE,      /* lower disciplinary points first; only when
                                  the data of every compared club is known */
    EXP_CE_TB_ACCESS_LIST,     /* better (lower) access-list rank of the edition:
                                  a total order, no random component */
    EXP_CE_TB_OPP_POINTS,      /* v00.13.358 (UCL art 18 comparator, generic):  */
    EXP_CE_TB_OPP_GOAL_DIFF,   /* sums over the opponents met in the stage       */
    EXP_CE_TB_OPP_GOALS_FOR,
    EXP_CE_TB_FIFA_RANK,       /* better FIFA ranking position (total order) */
    EXP_CE_TB_MATCH_PENALTIES, /* v00.13.358 winner of a ranking shoot-out between
                                  the two level teams (score flag POSITION_PSO) */
    EXP_CE_TB_INTERIM_RANK,    /* v00.13.357 better rank in the edition's interim
                                  snapshot (e.g. EURO qualifying overall ranking
                                  in the final tournament): total order */
    EXP_CE_TB_H2H_GROUP_GOAL_DIFF, /* GD against original points-tied group */
    EXP_CE_TB_RED_CARDS,       /* fewer sendings-off first */
    EXP_CE_TB_YELLOW_CARDS,    /* fewer bookings first */
    EXP_CE_TB_GOALS_AGAINST,   /* fewer goals conceded first */
    EXP_CE_TB_H2H_TWO,         /* head to head (points, then goal difference)
                                  only when exactly two clubs are level */
    EXP_CE_TB_AWAY_GOALS_AGAINST, /* fewer goals conceded away first */
    EXP_CE_TB_OPENING_RANK,    /* better rank in the opening table (phase 1) of
                                  the same edition: total order */
    EXP_CE_TB_COUNT
} ExpCeTieBreak;

typedef struct ExpCeTableRules {
    uint8_t win, draw, loss;
    /* v309: drawn match decided on penalties (draw_penalties=1): the winner
     * of the shoot-out gets draw_pen_win points, the loser draw_pen_loss; the
     * regulation result is still a draw. 0 = ordinary draw points. */
    uint8_t draw_penalties, draw_pen_win, draw_pen_loss;
    uint8_t tiebreak[EXP_CE_MAX_TIEBREAK];
    uint8_t ntb;
    uint8_t provenance;
    /* second phase of a split league: results of this stage (phase<<8|group) are carried into the table, for the
     * clubs of the table only (0: nothing carried). Head-to-head criteria stay on the current stage's matches. */
    uint32_t carry_stage;
    /* Youth-minutes bag (APF art. 24 type), 0 = no rule. A match credits
     * youth_per_match to a club whose STARTING eleven has an eligible youth
     * (youth_nationality, born youth_birth_from or later); substitutes count 0
     * (user rule 16/12/2026). A club that provably ends the completed stage
     * below youth_minimum loses youth_penalty points; matches without that
     * proof (history before START, unidentified ages) never penalise. */
    uint16_t youth_minimum,youth_birth_from;
    uint8_t youth_per_match,youth_penalty,youth_nationality;
    /* 16/12/2026 position bonus of a later phase: points given for the place reached in the group table of an
     * earlier phase (1-based, 0 none). group 0: among the clubs at `rank` in groups 1..groups the best one gets
     * `points`, the others `other`. Computed from the results each time, so nothing extra is saved. */
    uint8_t bonus_from,bonus_n;
    struct { uint8_t group,rank,groups; int8_t points,other; } bonus[12];
    /* 17/12/2026 points for the winner and the finalist of a cup of the season before (0 = no rule). */
    uint32_t prior_cup;
    uint8_t prior_points[2];
} ExpCeTableRules;

typedef struct ExpCeMatchRules {
    uint8_t legs;            /* 1 single match, 2 home/away aggregate */
    uint8_t needs_winner;    /* knockout tie: a level result is not final */
    uint8_t extra_time;      /* after a level single match / level aggregate */
    uint8_t penalties;       /* after extra time (or regulation if no ET) */
    uint8_t away_goals;      /* aggregate tie-break BEFORE extra time */
    /* v309: a tie still level after the played decision (aggregate, extra
     * time) goes to the club with the better REGULAR-SEASON rank. By
     * construction that club hosts the deciding leg (higher_home), so no
     * table is read. Replaces penalties as terminal decider (Serie B play-off). */
    /* 1 = rank decides a level tie; 2 = rank decides UNLESS the two clubs finished the
     * regular season level on points, then the deciding match goes to extra time and
     * penalties (decided by the CE before the match, from the regular table) */
    uint8_t rank_tiebreak;
    uint8_t bench;           /* players on the bench (OG maxSubs) */
    uint8_t subs;            /* substitutions allowed (OG minSubs) */
    uint8_t windows;         /* 0 = no window limit (OG behaviour) */
    uint8_t halftime_free;   /* a half-time session does not use a window */
    uint8_t et_extra_subs;   /* additional substitutions in extra time */
    uint8_t et_extra_windows;/* additional windows in extra time */
    uint8_t discipline;      /* OG paramD3: 1 domestic, 0 continental */
    uint8_t provenance;
} ExpCeMatchRules;

/* Validation errors name the field; `where` is caller text (file/path). */
typedef struct ExpCeRuleError {
    char field[48];
    char reason[96];
} ExpCeRuleError;

/* OG native: the values encoded in the OG league record. */
int ExpCeRules_FromOgLeague(uint8_t points_for_win, uint8_t subs,
                            uint8_t bench, ExpCeTableRules *table,
                            ExpCeMatchRules *match);
/* OG native cup round flags (roundLegs/roundExtraTime/roundPenalties):
 * value 1 = always, >1 = only on replay (not supported -> error). */
int ExpCeRules_FromOgCupRound(uint8_t subs, uint8_t bench, uint8_t legs,
                              uint8_t extra_time, uint8_t penalties,
                              uint8_t away_goals_mode, uint8_t discipline,
                              ExpCeMatchRules *match, ExpCeRuleError *err);

int ExpCeRules_ValidateTable(const ExpCeTableRules *t, ExpCeRuleError *err);
int ExpCeRules_ValidateMatch(const ExpCeMatchRules *m, ExpCeRuleError *err);

/* JSON objects (mjson). `base` (may be NULL) provides inherited values for
 * phase overrides: only keys present in the object change the copy. A key
 * absent with base==NULL stays MISSING and fails validation. */
int ExpCeRules_ParseTable(const char *json, int len,
                          const ExpCeTableRules *base,
                          ExpCeTableRules *out, ExpCeRuleError *err);
int ExpCeRules_ParseMatch(const char *json, int len,
                          const ExpCeMatchRules *base,
                          ExpCeMatchRules *out, ExpCeRuleError *err);
int ExpCeRules_TieBreakFromName(const char *name, uint8_t *out);
const char *ExpCeRules_TieBreakName(uint8_t tb);

/* Stable 64-bit fingerprint of a rule set (edition snapshot/version). */
uint64_t ExpCeRules_Hash(const ExpCeTableRules *t, const ExpCeMatchRules *m);
#endif
