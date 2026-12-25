/* SWOS Expanded — Fase 2: universal Competition Engine lifecycle.
 *
 * ONE generic engine for every competition type of every world:
 *   type0 league (single table, one phase, divisions chained by
 *         promotion/relegation), type1 knockout cup, type2 multi-phase
 *         (table/group phases and knockout phases in any order).
 * It owns: definitions (from data), editions and their state machine
 *   CREATED -> PARTICIPANTS_CONFIRMED -> SCHEDULED -> ACTIVE -> COMPLETED
 *   -> ARCHIVED,
 * phase generation, qualification/promotion with provenance, per-edition
 * blocks with dependency propagation, and the UL01 persistent section.
 * It NEVER produces a score: results come only from the CE ledger, written
 * by RunDue with the original OG QUICK / 50 Hz witness.
 *
 * Pure C11. Registry mutations go through ExpCeHost (runtime: the CAR
 * module; tests: the same CAR module or mocks).
 */
#ifndef EXPANDED_CE_ENGINE_H
#define EXPANDED_CE_ENGINE_H
#include <stddef.h>
#include <stdint.h>
#include "expanded_ce_rules.h"
#include "expanded_ce_table.h"
#include "expanded_matchday.h"
#include "expanded_universal_fixture_registry.h"
#include "expanded_ce_snapshot.h"

#define EXP_CE_MAX_PHASES 12u   /* 08/12/2026: 12 (ARG Federal A 11 fasi); maschere viewer a 16 bit */
#define EXP_CE_MAX_GROUPS 24u   /* 08/12/2026: Bolivia second tier, 18 opening groups */
#define EXP_CE_MAX_COMPOSE 40u
/* "only_if_level": a one-tie decider played only when the two clubs finish level on points */
#define EXP_CE_DEAD_ONLY_IF_LEVEL 255u
/* "legs_level": the one-tie phase is played only if the two clubs are level on the POINTS of the two legs of the phase
 * before (3 a win, 1 a draw, goals do not count); else the better one passes without a match (Uruguay: spareggio by points,
 * third match on neutral ground only if the two legs are level). */
#define EXP_CE_DEAD_ONLY_IF_LEGS_LEVEL 254u
/* "cut_tie": the one-tie phase is played only if two clubs are level on the promedios across the cut line named by its sides
 * ({"average_cut":k,"side":1|2}); with no tie the phase is not played (Uruguay Primera relegation play-off). */
#define EXP_CE_DEAD_ONLY_IF_CUT_TIE 253u
/* "vacancy_playoff": a tie between eligible losing semifinalists is played only when one finalist is a
 * promotion_excluded (reserve) club; otherwise the phase is skipped. */
#define EXP_CE_DEAD_IF_FINALIST_EXCLUDED 252u
#define EXP_CE_EDRAW_RESERVED 0xFFFFFFFEu
#define EXP_CE_EDRAW_DEFERRED 0xFFFFFFFDu
#define EXP_CE_MAX_ENTRANTS 192u   /* Coppa Italia Serie D: 162 clubs; entry seeds stay uint8 */
#define EXP_CE_MAX_SOURCES 64u   /* Copa do Brasil: 47 entry rules */
#define EXP_CE_MAX_POOL 96u   /* configured reserve identities and LISTED pools; uint8_t count */
#define EXP_CE_MAX_POOL_UNIVERSE 256u /* existing native-family / viewer workspace */
#define EXP_CE_MAX_POOL_EXCHANGES 16u /* existing direct + play-out transaction limit */
#define EXP_CE_MAX_EXCLUDE 16u
#define EXP_CE_MAX_BREAKS 8u
/* v310: stage phase index reserved for the league PLAY-OUT (a parallel relegation
 * tie between two table ranks); never a position of the linear phase chain */
#define EXP_CE_PLAYOUT_PHASE 7u
#define EXP_CE_MAX_PLAYOUT_PAIRS 8u

typedef enum ExpCeEditionState {
    EXP_CE_ED_CREATED = 1,
    EXP_CE_ED_PARTICIPANTS = 2,   /* PARTICIPANTS_CONFIRMED */
    EXP_CE_ED_SCHEDULED = 3,
    EXP_CE_ED_ACTIVE = 4,
    EXP_CE_ED_COMPLETED = 5,
    EXP_CE_ED_ARCHIVED = 6
} ExpCeEditionState;

typedef enum ExpCeBlock {
    EXP_CE_BLOCK_NONE = 0,
    EXP_CE_BLOCK_DATA_MISSING = 1,
    EXP_CE_BLOCK_RULES_INVALID = 2,
    EXP_CE_BLOCK_RULES_CHANGED = 3,   /* data version differs from edition */
    EXP_CE_BLOCK_DATE_PLAN = 4,
    EXP_CE_BLOCK_COLLISION = 5,       /* same club, same day */
    EXP_CE_BLOCK_DEPENDENCY = 6,      /* a source edition is blocked */
    EXP_CE_BLOCK_TIE_UNRESOLVED = 7,
    EXP_CE_BLOCK_ROSTER = 8,
    EXP_CE_BLOCK_ENTRANTS = 9,
    EXP_CE_BLOCK_MATCH_REFUSED = 10,  /* pre-claim refusal of a fixture */
    EXP_CE_BLOCK_CAPACITY = 11
} ExpCeBlock;

typedef enum ExpCePhaseKind {
    EXP_CE_PHASE_TABLE = 1,       /* league or groups (round robin) */
    EXP_CE_PHASE_KNOCKOUT = 2
} ExpCePhaseKind;

typedef enum ExpCePairing {
    EXP_CE_PAIR_LISTED = 1,       /* explicit pairs/groups in edition data */
    EXP_CE_PAIR_SEEDED = 2,       /* 1 v N, 2 v N-1 ... by entrant order */
    EXP_CE_PAIR_CROSS_GROUPS = 3, /* A1-B2, B1-A2, C1-D2, D1-C2 ... */
    EXP_CE_PAIR_BRACKET = 4,      /* winners of ties 1-2, 3-4 ... */
    EXP_CE_PAIR_DRAW = 5,         /* deterministic CE game draw */
    EXP_CE_PAIR_POTS = 6,         /* groups: one club per pot, game draw */
    EXP_CE_PAIR_RESEED_TABLE = 7, /* KO: original single-table rank, best v worst */
    EXP_CE_PAIR_GROUP_TABLE = 8,  /* v311: explicit pairs (group,rank) v (group,rank) from a group phase */
    EXP_CE_PAIR_SOURCES = 9,      /* v311: each tie names its two sides by SOURCE (table rank,
                                     winner/loser of an earlier tie): any bracket graph */
    EXP_CE_PAIR_POT_PAIRS = 11,   /* v00.13.355: entrants = pot HI then pot LO (equal size);
                                     LO drawn first into slots 1..n, HI drawn second;
                                     hi = HI pot (e.g. Nations League play-offs) */
    EXP_CE_PAIR_CONSTRAINED_POTS = 13, /* v00.13.357 groups: constrained pot draw
                                     (expanded_ce_draw.c), placeholders of
                                     another competition's KO ties, group
                                     sizes and per-size round templates */
    EXP_CE_PAIR_HISTORICAL = 15,  /* v00.13.360 fixtures AND results from verified
                                     historical data of one edition (approved
                                     exception, e.g. World Cup 2026): no draw,
                                     no OG match, result revealed on its date */
    EXP_CE_PAIR_ALLOCATION = 14,  /* v00.13.357 KO: entrants and ties from the
                                     edition allocation (direct, reserved,
                                     play-off pool, two-leg ties or paths) */
    EXP_CE_PAIR_BANDED_POTS = 12, /* v00.13.355 groups: entrants by seed in bands
                                     (leagues), each band split into pots of
                                     band_groups x per_group, drawn per_group
                                     to each group of the band; slot order =
                                     pot order */
    EXP_CE_PAIR_WINNERS_RUNNERS_DRAW = 10 /* v00.13.355: group winners v runners-up of a
                                     DIFFERENT group, drawn (runners first, first
                                     feasible winner slot, lookahead); hi = winner */
} ExpCePairing;

typedef enum ExpCeSource {
    EXP_CE_SRC_LISTED = 1,        /* certified list in data (first edition) */
    EXP_CE_SRC_START_DIVISION = 2,/* the division at career START (TEAM) */
    EXP_CE_SRC_RETAINED = 3,      /* stayed in the division */
    EXP_CE_SRC_PROMOTED = 4,
    EXP_CE_SRC_RELEGATED = 5,
    EXP_CE_SRC_LEAGUE_RANK = 6,   /* final rank of a league edition */
    EXP_CE_SRC_CUP_WINNER = 7,
    EXP_CE_SRC_CUP_RUNNER_UP = 8,
    EXP_CE_SRC_PHASE_RANK = 9,    /* rank in a group of the previous phase */
    EXP_CE_SRC_PHASE_WINNER = 10, /* knockout winner of the previous phase */
    EXP_CE_SRC_BYE = 11,
    EXP_CE_SRC_REALLOCATED = 12,  /* next rank after a duplicate */
    EXP_CE_SRC_JOIN = 13,         /* enters directly at a later phase */
    EXP_CE_SRC_INTERIM_RANK = 15, /* v00.13.357 rank in another competition's
                                     interim snapshot (e.g. UNL interim -> EURO) */
    EXP_CE_SRC_KEPT_NO_MOVEMENT = 14, /* previous edition was partial (began
                                        before START): same clubs, no
                                        promotion/relegation applied */
    EXP_CE_SRC_ANNUAL_AFTER_MID = 19, /* rank in the annual table of a three-half league after its intermediate
                                         tournament (waits until it is closed): rank_from..rank_to or fill_to */
    EXP_CE_SRC_LEAGUE_POOL = 18,  /* clubs of a league's reserve pool that are in no division this season */
    EXP_CE_SRC_CUP_ACCESS = 17,     /* every club of the member leagues, split into two joining rounds */
    EXP_CE_SRC_LEAGUE_MEMBERS = 16, /* v00.13.388 member of a competition's edition of the SAME season
                                      (after promotion/relegation), in that edition's order */
    EXP_CE_SRC_PUBLIC_RANK = 21,  /* unqualified clubs in the published national ranking */
    EXP_CE_SRC_SAME_ASSOC = 20     /* next best unqualified clubs of the same-association top league
                                      for duplicate holder slots (pending realloc_same_assoc) */
} ExpCeSource;

typedef struct ExpCeEntrant {
    ExpandedClubKey club;
    uint8_t source;               /* ExpCeSource */
    uint8_t rank;                 /* rank in the source, 0 if none */
    uint8_t group;                /* LISTED group (1..), 0 none */
    uint8_t seed;                 /* order within source (1..), 0 none */
    uint8_t join_phase;           /* 0 = first phase, k = enters at phase k */
    uint32_t from_competition;    /* source competition id, 0 none */
    int32_t from_start_day;       /* source edition start day */
} ExpCeEntrant;

typedef struct ExpCeWindow {
    uint8_t first_m, first_d, last_m, last_d, last_year_offset;
    uint8_t weekdays, extra_weekdays, rest, nbreaks;
    uint8_t breaks[EXP_CE_MAX_BREAKS][4]; /* from_m, from_d, to_m, to_d */
    uint8_t intl;                 /* v00.13.354 international window types paused for (last: positional initialisers) */
    uint16_t break_season[EXP_CE_MAX_BREAKS]; /* v00.13.354 break edition year, 0 = every season */
    uint8_t play_in;              /* v00.13.360 national rounds INSIDE these window types (e.g. FIFA) */
} ExpCeWindow;

#include "expanded_universal_pairings.h"
#include "expanded_calendar_rules.h"
typedef struct ExpCePhaseDef {
    uint8_t kind;                 /* ExpCePhaseKind */
    uint8_t groups;               /* TABLE: number of groups (>=1) */
    uint8_t meetings;             /* TABLE: round robin meetings 1..4 */
    ExpPairExtras extras;
    /* JSON "cross_rivals" (TABLE phase with drawn groups): each pair is drawn in two different groups and also
     * meets twice, on matchday cross_at[0] (first named at home) and cross_at[1]; both results count in the
     * table of each club's own group (stage EXP_CE_CROSS_GROUP). 0 pairs = none. */
    uint8_t ncross, cross_at[2];
    uint32_t cross[8][2];
    uint8_t qualify;              /* TABLE: qualifiers per group to next */
    /* JSON "qualify_best": that many more clubs of the next rank, best across groups; each rank is then
     * listed by record (points, goal difference, goals, away goals). compose "draw": places drawn. */
    uint8_t qualify_best,compose_draw;
    uint8_t skip_same_club;       /* JSON "skip_same_club": KO SOURCES phase whose single tie, when both sides turn out to be
                                     the SAME club (by stable id), is not played: that club passes (walkover without match) */
    uint8_t dead_gap;      /* one-tie play-off not played when the first-phase points gap is larger */
    uint8_t uneven_groups; /* JSON "uneven_groups": drawn groups may differ by one club (9 = 5+4) */
    uint8_t empty_slots;   /* TABLE POTS: declared empty places (total slots = entrants + empty_slots): each real club beats the missing opponent */
    uint8_t neutral;       /* JSON "neutral": neutral ground, no home advantage */
    /* JSON "alt_days": the federation's second dates of a knockout phase. A tie with one of the "clubs", or with a
     * club at seed alt_from..alt_to of this season's "entrants_of" edition, plays its legs on "days" (MM-DD) */
    uint8_t alt_on,alt_from,alt_to,alt_nclubs;
    uint16_t alt_year;            /* 0 = every season */
    uint16_t alt_md[2];           /* month*100+day of leg 1 and 2 */
    uint32_t alt_of,alt_clubs[10];
    uint8_t qualify_overall;      /* JSON "qualify_overall": the N best clubs of ALL groups by record (points, goal
                                     difference, goals, away goals), instead of rank-major per group */
    uint8_t qualify_groups;       /* v00.13.355: only the first N groups qualify (0 = all),
                                     e.g. Nations League League A = groups 1..4 */
    uint8_t qualify_from;         /* v309: first qualifying rank (0/1 = from the top);
                                     Serie B play-off: ranks 3..8 */
    uint8_t pairing;              /* ExpCePairing (KO or group formation) */
    uint8_t allow_same_group;     /* WINNERS_RUNNERS_DRAW: allow any same-group pairing (opt-in, default off) */
    uint8_t byes;                 /* KO: best seeds skip this phase */
    uint8_t host_draw;            /* v00.13.360 KO single match: the host is drawn (CE deterministic) */
    uint8_t higher_home;          /* KO: 1 higher seed hosts leg 1 (or the
                                     single match), 2 higher seed hosts the
                                     deciding leg / lower hosts a single one */
    /* v301 host rule (JSON host_rule NON_MEMBER_HOSTS): in a single-leg KO
     * round, when exactly ONE club of a pair belongs to the current edition
     * of this competition (e.g. the A-League), the OTHER club hosts. 0 =
     * none. Never applied to the last phase (neutral final). */
    uint32_t host_nonmember_comp;
    uint32_t host_prio_comp[8];   /* host_mode 4 LEAGUE_PRIORITY_HOSTS: league (competition id) -> priority */
    uint8_t host_prio_val[8],nhost_prio,host_prio_default;   /* default: a club in none of the listed leagues */
    /* v00.13.388 generic KNOCKOUT mechanisms (Coppa Italia Serie C, any cup):
     * draw_in_groups 1: pairing DRAW pairs only entrants of the same `group` (the first_edition
     *   `group`, kept for later editions by club key); every group must have an even size.
     * host_mode 1 SECOND_DRAWN_HOSTS: the club drawn into the lower slot hosts (single leg);
     * host_mode 2 LATE_ENTRANT_HOSTS: in a pair with exactly one club that joined THIS phase
     *   (join_phase == phase) that club hosts (single leg). 0 = none. */
    uint8_t draw_in_groups;
    uint8_t draw_by_assoc;    /* DRAW within groups: entrant groups assigned by association (club key country) */
    uint8_t nfixed_pairs,fixed_pairs[32][2];   /* DRAW: the real draw of the first edition (entry seeds, hi first) */
    uint8_t draw_group_count;   /* >0: groups are generated GEOGRAPHICALLY (balanced) when the edition has none */
    uint8_t host_mode;
    uint8_t first_host_order; /* opt-in first-edition explicit side order for seeded graph */
    uint8_t rating_blocks;    /* seeded graph: top half of the rating drawn against the bottom half */
    /* v309: knockout round days RELATIVE to the actual last day of an earlier
     * phase of the same edition (e.g. Serie B play-offs: +4, +8/+11, +16/+21
     * days after the regular season really ended). One value per leg round. */
    /* v311 SOURCES ties: side kind (1 table rank, 2 winner of tie, 3 loser of tie),
     * then rank | (phase,tie) */
    uint8_t nties,tsrc[EXP_CE_MAX_ENTRANTS/2u][2][3];
    /* SOURCES rounds above 8 ties ("large_round"); "campaign_seed": the side with the better record in the
     * edition so far (points, wins, goal difference, goals) is the higher seed. Tie sources 7/8 ("best",
     * "best_loser": [phase,rank]) rank the winners/losers of a knockout phase by that record. */
    uint8_t large_round,campaign_seed;
    /* 11/12/2026 (Colombia, universal): "group_slots" = fixed groups by entry seed; "entry_ties" = SOURCES ties may name an entrant
     * joining this phase ({"entry_seed":n}); "home_by" = the higher side is the better entry seed, or the better place in the
     * previous season's ranking of another competition. */
    uint8_t ngslot,gslot_size,gslot[8][8];
    uint8_t title_rank;       /* "title" tie sources: a half-season winner plays only if this high in the annual table */
    uint8_t entry_ties,home_entry_seed;
    uint32_t home_rank_comp;
    uint8_t ngp,gp[8][4];         /* v311 GROUP_TABLE pairs: homeGroup,homeRank,awayGroup,awayRank */
    uint8_t nrel,rel_anchor;
    uint16_t rel[4];
    uint8_t has_window;
    /* cross-competition same-season entrants: TIE_LOSER (1) or GROUP_RANK (2)
       clubs of phase (1-based) of a defined competition join this phase */
    uint8_t ncross_in;
    struct { uint32_t competition; uint8_t phase, kind, rank; } cross_in[4];
    /* FIFA ranking (2627, national editions only). JSON "fifa":
     * {"importance":5|10|15|25|35|40|50|60, "protect":true|false,
     *  "seeding":"FIFA_RANKING"}. importance 0 = not an eligible A-match.
     * protect default: KNOCKOUT phase with importance >= 35 (final
     * tournament knockout rounds). Hashed only when used. */
    uint8_t fifa_importance, fifa_protect, fifa_seeding;
    /* v00.13.354 calendar rules (JSON "calendar" / league_calendar.json
     * "calendar_rules"), shared with the START catalog: expanded_calendar_rules.h */
    ExpCalRules cal;
    ExpCeWindow window;           /* dates (GAME_TEMPLATE unless verified) */
    /* verified real round days of the FIRST edition (take precedence over
     * the window for that edition only; later editions use the window) */
    uint8_t ndays;
    int32_t days[40];              /* a 38-round league can list every date */
    /* v00.13.355 verified day of each GROUP in each round of the first
     * edition, as an offset (-7..7) from days[round] (JSON
     * "first_edition_group_days"); has_gdays 0 = every group on days[] */
    uint8_t has_gdays;
    int8_t gday_off[EXP_CE_MAX_GROUPS][16];
    ExpCeTableRules table;        /* TABLE phases */
    ExpCeMatchRules match;
    uint8_t first_edition_legs;   /* first edition only legs override (1/2); 0 = match.legs */
    /* v00.13.355 generic multi-path phases (UEFA Nations League):
     *  parallel: generated together with the previous phase (same trigger),
     *  and the edition only goes on when the whole parallel block is done;
     *  source_phase_p1: KO entrants = qualifiers of phase (value-1), 0 = the
     *  previous phase; nhi/nlo: entrants from the edition INTERIM ranking
     *  (ExpCeDef.interim), ranks hi[] (pot HI) then lo[] (pot LO). */
    uint8_t parallel, source_phase_p1, nhi, nlo;
    uint8_t legs_phase;   /* "legs_level": n = the two-leg phase (0-based, >=1) whose points decide; 0 = the phase before */
    uint8_t entry_only;            /* independent entrants of this parallel branch */
    uint16_t qualifier_mask;      /* union of qualified entrants from earlier phases */
    uint8_t qualifier_rank;       /* qualifier_phases: only this TABLE rank enters (0 = all) */
    uint8_t hi[8], lo[8];
    /* v00.13.355 display only (viewer), not part of the rules hash:
     * JSON "name" of the phase and "group_labels" (e.g. "A1") */
    char name[24];
    char group_label[EXP_CE_MAX_GROUPS][6];
    /* v00.13.355 BANDED_POTS ("bands":{"size","groups","per_group"}) and a
     * fixed schedule of group slots ("round_template": rounds of [home,away],
     * 0-based slots), e.g. 6 games / 5 opponents in groups of 6 */
    uint8_t band_size, band_groups, band_per_group;
    uint8_t ntpl_rounds, ntpl_matches;
    /* JSON "cross_template":true with "round_template": drawn groups of equal size whose slots are numbered
     * group by group (group*size+slot); the template holds ONLY matches between different groups (each club
     * meets every club of the other groups once). Every result counts in the table of each club's own group. */
    uint8_t cross_tpl;
    uint8_t paired_pots;   /* cross_template: pots of 4 = 2 pairs of rivals (same state); each pair into one half {A,B}|{C,D} */
    /* JSON "take":[from,to] on a TABLE phase fed by source_phase: only the qualifiers from..to (1-based, record order
     * of the source) enter, e.g. the clubs ranked 5th and 6th of two groups play a separate relegation table. */
    uint8_t take_from, take_to;
    uint8_t tpl[16][16][2];
    uint32_t joint_rounds; /* 1-based immutable two-group template in definition pool */
    /* v00.13.357 CONSTRAINED_POTS data (pool entry, 1-based, 0 none);
     * draw_day: the first edition's draw is not made before this day */
    uint8_t gspec;
    int32_t draw_day;
    /* v00.13.357 phase active only for these allocation variants (bit =
     * number of reserved places used), 0 = always; entrants_qualified:
     * entrants = the allocation's qualified teams (direct+reserved+play-off) */
    uint8_t variant_mask, entrants_qualified;
    /* v00.13.357 SOURCES from a group phase: tie side {"group":[g,r]} (kind 4)
     * or {"third":k} (kind 5: column k of the best-thirds mapping row) */
    uint8_t src_tphase;                /* source TABLE phase, 1-based */
    uint8_t thirds_count, nthirds_cross, thirds_cross[12];
    uint8_t nthird_rows;
    uint16_t third_key[15];            /* qualifying third groups (bit mask) */
    uint8_t third_val[15][4];          /* group (0-based) per column */
    uint8_t ntie_days;                 /* first edition: one day per tie */
    int32_t tie_days[EXP_CE_MAX_ENTRANTS];
    char missing[80];             /* non-empty: data missing for this phase */
    /* split league (second phase): this TABLE phase's group g takes the next split_size[g-1] clubs of the previous
     * single-group table, in rank order; split_carry: the previous results stay in the tables. 0 groups: no split. */
    uint8_t split_n, split_carry;
    uint8_t split_size[4];
    /* seeded SOURCES phase (JSON "seeding"): the tie sides, in listed order, form consecutive blocks; each block
     * is ordered by its keys (CE lot last) and the blocks give seeds 1..n. "top" takes seed 1 when it plays.
     * seed_listed 0: ties are 1 v n, 2 v n-1 ...; 1: listed ties stay and the better seed is the first side.
     * A block reads a finished TABLE phase (phase = 1-based) or, with PREVIOUS_SEED, an earlier seeded KO phase
     * (phase = 0-based). tsrc_tp: TABLE phase (1-based) of one group source, 0 = source_table_phase. */
    uint8_t nseed,seed_listed,seed_top[3];
    struct { uint8_t size,phase,nkeys,key[6]; } seed_block[4];
    uint8_t tsrc_tp[EXP_CE_MAX_ENTRANTS/2u][2];
    /* composed groups (TABLE phase, JSON "compose"): each place of the new groups names a finished TABLE phase
     * rank. kind 1: that rank; 2: the best club of rank best_rank among the groups in best_mask (points, goal
     * difference, goals, away goals, CE lot); 3: that rank only when it is not the club taken by kind 2. */
    uint8_t ncompose,compose_phase,best_rank;
    uint8_t compose_later_draw; /* the listed places are real for the first edition only, then drawn */
    uint16_t best_mask;
    /* extra_home: in an even group playing a single round robin these places get one more home match.
     * 1 = always; 2 = only the best club among the places marked 2. */
    struct { uint8_t to,kind,group,rank,extra_home; } compose[EXP_CE_MAX_COMPOSE];
    /* compose kind 4/5: winner / loser of tie `rank` of the knockout phase `group` (0-based).
     * compose "ranked_groups": in the final order the whole first group ranks above the whole second one. */
    uint8_t compose_ranked;
    /* POTS without a draw: the seeds fill the groups in serpentine order (A B C D D C B A ...) */
    uint8_t snake;
    /* POTS: the best `groups` seeds head groups 1..n in order, all the others
     * are drawn freely and dealt evenly (Colombian quadrangulars) */
    uint8_t group_heads;
    /* DRAW: the best seed is placed in tie head_tie[0] and the second in tie
     * head_tie[1] (1-based); every other entrant is drawn freely into the open
     * places. The better seed of each tie is the "hi" side (Colombian Liga
     * art.10: fixed bracket with 1st and 2nd at its two ends) */
    uint8_t head_tie[2];
    /* "zone_groups":Z on a TABLE phase: the clubs of each source league are sorted north to south by their
     * verified position and cut into Z zones; nearby clubs share a group, the same number from every league;
     * the two best seeds of a league never share one. The first zone takes the first groups. */
    uint8_t zone_groups;
    /* bottom places of a TABLE phase (JSON "bottom"): each group is ordered worst first on this phase plus the
     * TABLE phase bottom_with (1-based), by points per game (1) or points (2). The first bottom_count clubs of a
     * group are out: an "eligible" group source skips them. Movement selectors "BOTTOM" read the same order. */
    uint8_t bottom_with,bottom_count[4],bottom_by[4];
    uint8_t title;                /* KO: this tie decides the title (JSON "title"), not the last phase */
} ExpCePhaseDef;

#define EXP_CE_LAYOUT_PLAYOFF_FINAL 1u /* 3: 2nd v 3rd, winner v 1st; 2: only the final */
#define EXP_CE_LAYOUT_THREE_CORNER 2u  /* 1st v 2nd, 3rd v loser, 3rd v winner; one table decides */
typedef struct ExpCeSourceSpec {  /* participants of the NEXT editions */
    uint8_t source;               /* LEAGUE_RANK / CUP_WINNER / CUP_RUNNER_UP */
    uint8_t rank_from, rank_to;   /* LEAGUE_RANK inclusive */
    uint8_t reallocate;           /* duplicate -> next rank of the source */
    uint32_t competition;
    /* v301 generic additions (JSON next_entrants):
     *  - LEAGUE_RANK "exclude": clubs that are skipped WITHOUT consuming a
     *    wanted slot (e.g. clubs of another federation);
     *  - LISTED: an ordered POOL of clubs ("clubs") of which the first
     *    "count" not already qualified are taken (placeholder TEST clubs for
     *    qualification paths the game does not represent yet). No random
     *    choice, no duplicate, an exhausted pool blocks the edition. */
    uint8_t count;                /* LISTED: clubs wanted */
    uint8_t expected_count;       /* LEAGUE_MEMBERS: exact accepted members, 0 = unspecified */
    uint8_t season_back_p1;       /* "season_offset":N -> N+1: the source is the edition of year (this year - N),
                                     waited for; 0 = default choice by end date */
    uint8_t nclubs;               /* LISTED: pool size */
    uint8_t nexclude;
    /* v00.13.430 LISTED draw: the drawn order may enter at different phases (e.g. 1st direct, 2nd/3rd
     * through the preliminary). draw_phase[t] is the 0-based phase of the t-th club drawn; when absent
     * every drawn club uses join_phase. Generic: any competition can list a pool and its entry order. */
    uint8_t draw_phase_n, draw_phase[16];
    uint32_t clubs[EXP_CE_MAX_POOL];
    uint32_t exclude[EXP_CE_MAX_EXCLUDE];
    uint32_t alt_competition;     /* v00.13.355: used while `competition` has
                                     no edition yet (format successor) */
    /* v00.13.388 generic additions:
     *  - join_phase: the clubs of this source enter at that phase (0-based; late entrants / seeds);
     *  - skip_qualified: a club already qualified by an earlier source, or not eligible, is skipped
     *    WITHOUT consuming or requiring a replacement slot;
     *  - only_members_of: a club qualifies only if it is a member of the same-season edition of one
     *    of these competitions (e.g. still in the league the cup is open to);
     *  - else_next (CUP_WINNER): if that club is already in, the next of the same final order takes
     *    the place (e.g. super cup: champion v cup runner-up after a double). */
    uint8_t join_phase;
    uint8_t skip_qualified;
    uint8_t else_next; /* 2 = only the runner-up, subject to next-season membership */
    /* the source applies only when an earlier "skip_qualified" source found its club already in */
    uint8_t after_duplicate;
    /* club already in: the first free one of these (competition, place) of the same season takes the place */
    uint8_t nfallback,fallback_rank[3];
    /* INTERIM_RANK of an annual table: take the best eligible clubs until the edition has this many */
    uint8_t fill_to;
    uint32_t fallback[3];
    uint8_t nmembers_of;
    uint32_t members_of[4];
    /* "only_ranks":[{"competition":id,"from":a,"to":b},..]: a club qualifies only if it finished in one of these
     * places of last season (edition year - 1), e.g. "will be in the top division next season" when that
     * has to be known before the new season is made up */
    uint8_t nonly_ranks,only_from[3],only_to[3];
    uint32_t only_comp[3];
    /* "rotate":{"step":s,"offset":o} on LISTED / LEAGUE_POOL: the candidates are walked from
     * (edition year - first year) * s + o, so the places move every season; 0 step = no rotation */
    uint8_t fill_lone;       /* "lone_wins":1 with fill_to: a single qualified club takes the title unplayed */
    uint8_t rotate_step;
    uint8_t rotate_offset;
    uint8_t rotate_random;   /* "random":1: the start is drawn every season instead of walking */
    /* v00.13.430 "draw_sample":1 on LEAGUE_POOL: a real sampling WITHOUT replacement over the
     * eligible candidates (deterministic per definition/year, written into the edition, so no
     * new draw on CONTINUE). Off = the existing rotation/block behaviour, unchanged. */
    uint8_t draw_sample;
    /* "successor":"FIRST" / "LATER": the source holds only for the edition that follows the first one, or only for
     * the ones after it (a regulation that changes the number of relegations once); 0 = every edition */
    uint8_t successor_only; /* FIRST/LATER successor or INITIAL/AFTER_INITIAL edition gate */
    /* LISTED "not_members_of":[competition id,..]: a listed club that already plays in the same-season edition of one
     * of these is not taken (a reserve list never fields a club twice in one pyramid) */
    uint8_t nnot_members;
    uint32_t not_members[3];
    /* Opt-in paired tournaments (Apertura/Clausura): exact same-year
     * membership when known, phase 0 only after the earlier edition closes.
     * Optional listed groups survive in the ordinary CE entrant record. */
    uint8_t after_closed,preserve_groups;
    /* LEAGUE_MEMBERS + after_closed: the listed groups of this phase are formed from the final order of the earlier
     * paired edition, alternating (rank 1 -> group 1, rank 2 -> group 2, ...): the Uruguayan Torneo Intermedio
     * (odd places Serie A, even places Serie B). The earlier edition must be ARCHIVED with its final order. */
    uint8_t rank_groups;
    uint8_t rank_snake;      /* with rank_groups: serpentine (A B B A A B B A ...) instead of alternating (A B A B ...) */
    /* LEAGUE_MEMBERS "order":"LAST_SEASON": clubs relegated into the league first (they finished higher),
     * then the clubs that stayed, in last season's order, then the promoted ones */
    uint8_t order_last_season;
    /* CUP_WINNER slot whose club is already qualified: the place passes to the
     * next best unqualified club of the SAME association's top league
     * (SAME_ASSOCIATION_LEAGUE source). */
    uint8_t realloc_same_assoc;
    /* "unless_blocked": a source tournament that is blocked (e.g. an unplayable
     * format) does not block this edition: the slot passes to the next source
     * ("cup winner or next annual rank"). */
    uint8_t blocked_source_policy; /* 0 default, 1 pass the slot, 2 require the source */
} ExpCeSourceSpec;

typedef enum ExpCeOrigin {
    EXP_CE_ORIGIN_LEAGUE = 1,     /* leagues.json + league_calendar.json */
    EXP_CE_ORIGIN_JSON = 2        /* ce_competitions.json */
} ExpCeOrigin;

typedef struct ExpCeDef {
    uint32_t id;                  /* stable competition id (CE key) */
    uint16_t world;
    uint8_t country, type, origin;
    /* v310 league play-out: tie between table ranks playout_hi/lo (hi = the better,
     * hosts the deciding leg); the loser is relegated IN ADDITION to the bottom
     * relegated-1 ranks. Active only when `relegated` equals playout_relegated_total
     * (the data and the lower division really provide that many movements). */
    /* v311 PARALLEL LEVEL below this division (e.g. Serie C groups under Serie B):
     * par_n groups; each promotes par_per_group clubs, plus par_extra best of the
     * next-placed clubs across groups (points per game, goal difference, goals for,
     * lower group first). The relegated count of this division equals the total
     * promoted; each relegated club replaces a promoted one in the SAME group
     * (i-th relegated -> group of the i-th promoted): group sizes never change. */
    uint8_t par_n,par_groups[8],par_per_group,par_extra;
    uint32_t par_extra_competition; /* optional same-year CE winner, no ranking fallback */
    uint64_t regional_exchange_hash; /* optional family routing definition, not CAR state */
    /* JSON postseason of completed regular tables from several league groups.
     * Entrants/ranks/seed/join phase already persist in the existing edition. */
    /* Draw of a seeded bracket after the first edition: the entry seeds are shuffled inside consecutive
     * pots of these sizes (the draw is derived from the edition, so it survives SAVE/CONTINUE). */
    uint8_t nentry_draw,entry_draw[16];
    /* Optional successor mapping: input positions from ordered source resolution -> explicit bracket seeds.
     * Permutation only; the graph validates each entrant's original join_phase. First edition unchanged. */
    uint8_t nsuccessor_seed_order,successor_seed_order[EXP_CE_MAX_ENTRANTS];
    uint8_t auto_split_size2,auto_split_to2;   /* optional second tier: the next size2 go to `to`, the rest to to2 */
    uint8_t auto_split_on,auto_split_from,auto_split_size,auto_split_to; /* of the entrants marked join_phase=from, the `size` lowest-rated stay, the rest join at `to` */
    uint8_t entry_draw_from;   /* seeds 1..entry_draw_from are never drawn (fixed order) */
    /* frozen rating (CBF RNC points): inside each join_phase group the seeds follow it (high = seed 1) */
    uint16_t nrating;
    struct {uint32_t club;uint32_t points;} rating[256];
    /* "federations":[[state championship id,"UF"],..]: next_entrants name them in the order of the base
     * ranking of the states; every season the places follow the live one (k-th source = k-th best). */
    uint8_t nfed;
    uint32_t fed[10];
    char fed_uf[10][3];
    /* Small cups whose pairings follow the results (EXP_CE_LAYOUT_*). Entrants keep their source order. */
    uint8_t layout;
    /* Only records who qualified (a competition not played yet in the game): no fixtures. */
    uint8_t register_only;
    /* 1-based TABLE phase whose group ranking (all firsts, all seconds, ...) is the league ranking read
     * by other competitions; 0 = no merged ranking. */
    uint8_t rank_phase;
    uint8_t seeded_bracket; /* opt-in strict SOURCES graph: entry seeds + preceding-round winners */
    uint8_t first_start_phase; /* the FIRST edition (first_year) opens at this phase: the earlier rounds were played before START (0 = phase 0) */
    /* 17/12/2026 league points this cup gives the next season to its winner and finalist, on the tables of the
     * listed competitions (lb_table) or on the whole-year table started by them (lb_annual) */
    uint32_t lb_table[4],lb_annual[4];
    uint8_t lb_nt,lb_na,lb_points[2];
    uint8_t seeded_n;       /* with seeded_bracket: the graph covers only the first seeded_n phases, the rest are DRAW (0 = all) */
    /* Opt-in regional rank source for a seeded single-elimination path.
     * Explicit globally ranked slots; each path stores normal entrant provenance. */
    uint8_t regional_rank_n,regional_rank_each,regional_rank_extra,regional_rank_slots_n;
    uint32_t regional_rank_leagues[EXP_CE_MAX_GROUPS];
    uint8_t regional_rank_slots[EXP_CE_MAX_ENTRANTS];
    /* CUP_ACCESS source: entrants = every club of the member leagues of the same season. `prelim` of them join
     * phase 0, the others phase 1: promoted from outside, relegated from the upper leagues, survivors of the
     * previous play-out ranks, the `disc` worst card totals and a draw among the `draw_from` best of the rest. */
    uint32_t access_members[16], access_upper[4];
    uint8_t access_n, access_nupper, access_prelim, access_from, access_to, access_disc, access_draw_from;
    uint8_t ranked_groups,ranked_first,ranked_last,ranked_start_offset;
    uint32_t ranked_leagues[EXP_CE_MAX_GROUPS],ranked_wildcard;
    uint8_t ranked_entry[EXP_CE_MAX_ENTRANTS];
    uint8_t ranked_eligible_first,ranked_eligible_last,ranked_fallback,ranked_wildcard_join;
    /* v00.13.388 ranked_playoff.after_leagues_end.days: the FIRST phase is played these days after the actual
     * last day of the source leagues' regular season of the same season (one day per leg); 0 = use the window */
    uint8_t ranked_rel_n;
    int16_t ranked_rel[2];
    uint8_t ranked_mode[EXP_CE_MAX_PHASES],ranked_best_previous[EXP_CE_MAX_PHASES];
    /* v311 conditional rules decided by the REGULAR table (derived, never stored):
     * finals skipped (the best fin_gap_hi directly promoted) when the points of
     * rank fin_gap_hi exceed those of rank fin_gap_lo by MORE than fin_gap_min;
     * play-out skipped (rank playout_lo relegated directly) when the points of rank
     * playout_hi exceed those of playout_lo by MORE than playout_gap_min. 0 = none. */
    uint8_t fin_gap_hi,fin_gap_lo,fin_gap_min,playout_gap_min;
    /* v311 BOTTOM POOL of an independent pyramid (shared pool clubs of the same country and
     * division): at rollover the bottom `pool_direct` clubs go to the pool and as many pool
     * clubs come in; with pool_playoff the club ranked just above them plays a two-leg
     * play-out against a pool CHALLENGER (the playout rules below). The pool is the
     * complement of the immutable universe (all clubs this competition has ever had plus the
     * configured pool clubs) in the current membership: no new persistent state. Roles
     * (direct entrants vs challenger) come from a deterministic CE draw. */
    uint8_t pool_direct,pool_playoff,pool_n;
    uint8_t pool_first_listed;   /* the first season takes the pool clubs in listed order, later ones by draw */
    uint8_t pool_regions;      /* "pool": {"regions": 2}: half of the direct entrants come from the northern
                                * half of the free pool (by club latitude), half from the southern one */
    uint32_t pool_clubs[EXP_CE_MAX_POOL]; /* reserve identities; exchange quota is independent of population */
    /* v00.13.430 "pool_draw":{count,above} on the bottom division of a native family: its next entrants
     * are the clubs relegated from the division above plus `count` clubs DRAWN from the family's immutable
     * universe (every club that ever played any division of the family + this division's pool clubs) minus
     * the members of divisions 0..above (e.g. Ecuador Ascenso: 46 of the 64 = 92 - 28). The draw is derived
     * from the edition year and the definition id, so SAVE/CONTINUE never draws again; no extra CAR state. */
    uint8_t pool_draw,pool_draw_count,pool_draw_above;
    /* v00.13.430 "promotion_exclude":["50:5",...]: these clubs are skipped when the division's top
     * `promoted` ranks are collected (first eligible in ranking order, e.g. a reserve team). */
    uint8_t promo_excl_n;
    uint8_t promo_excl_entry;   /* "promotion_exclude_entry": reserve sides are also skipped in finals qualification */
    uint32_t promo_excl[8];
    uint8_t promo_fam_n[8];     /* "promotion_exclude_family": per excluded club, family clubs whose presence in the destination blocks it */
    uint32_t promo_fam[8][8];
    /* Explicit links on the top of an opted-in three-level family. */
    uint8_t affiliate_n;
    uint32_t affiliate_parent[8],affiliate_filial[8];
    /* v340 LEAGUE EXCHANGE (row `exchange` of league_calendar.json): the winner of competition
     * `xch_champ` (same edition year) that is not already a member replaces the club ranked
     * `xch_rank` of this league at rollover; the relegated club returns to the region (league
     * division in `xch_route_div`) it belongs to (static routing, or the region it has been a member
     * of). The regions keep their size through their own bottom pool (pool_roles). */
    uint8_t xch_on,xch_rank,xch_nroute;
    uint32_t xch_champ;
    uint32_t xch_route_club[16];
    uint8_t xch_route_div[16];
    /* 04/12/2026 PROMOTION PLAY-OFFS (row `exchange` with `brackets`): at the rollover of season Y-1 the
     * ranks xch_rel_from.. go down, the winners of the two brackets of year Y go up, and the winners of
     * `xch_po` (year Y: two single ties, bracket runners-up v two members) swap with the member they beat.
     * `xch_prev` = final table of the season before START (best first): the first edition is composed from
     * it once the play-offs of the first year are played. Clubs without a routing go to the region with
     * the most vacancies. */
    uint8_t xch_nbr,xch_rel_from,xch_nprev;
    uint32_t xch_br[2],xch_po,xch_prev[16];
    uint8_t order_by_regional_rank; /* last two entrants (bracket runners-up) best regional rank first */
    uint8_t has_playout,playout_hi,playout_lo,playout_relegated_total;
    uint8_t playout_extra_count,playout_extra_hi[EXP_CE_MAX_PLAYOUT_PAIRS-1u],
            playout_extra_lo[EXP_CE_MAX_PLAYOUT_PAIRS-1u];
    ExpCePhaseDef playout;
    uint8_t title_regular;        /* league finals that award nothing: the champion stays the regular leader */
    uint8_t renew_same;           /* native only division with no movement: next edition, same clubs */
    uint8_t renew_by_ranks;       /* native pyramid: next editions exchange clubs by final ranking */
    /* 16/12/2026 movements written out ("promote"/"relegate"), for divisions whose places are not the top or
     * bottom of one table: kind 1 winner of knockout tie (phase, group=tie), kind 2 place `rank` of a group
     * table (phase, group; negative: from the bottom), kind 3 place `rank` of the final league ranking. */
    uint8_t nup_rule,ndn_rule;
    struct { uint8_t kind,phase,group; int8_t rank; } up_rule[12],dn_rule[12];
    uint8_t nrefill;              /* bottom division: places given again every season ("refill") */
    uint8_t refill_places[40];
    uint32_t refill_competition[40];
    uint8_t refill_nfirst[40];    /* "first": clubs of a source already decided before the career starts, */
    uint32_t refill_first[40][6]; /* best first; used only when that source has no edition in the first season */
    uint8_t promotion_playoff;    /* v309: league with finals whose WINNER is promoted in
                                     addition to the first promoted-1 table ranks, and whose
                                     champion remains the regular-season leader */
    uint8_t first_from_sources;   /* v311: the FIRST edition resolves its entrants from
                                     next_entrants sources (waits for them), not a list */
    uint8_t viewer_button;        /* CE button in WORLD/VIEW COMPETITIONS */
    uint8_t viewer_region;        /* v00.13.355 80..85: button in that region
                                     screen of the OG selector, 0 = none */
    uint8_t viewer_region_slot;   /* v00.13.360 0 bottom-right (entry 89), 1 bottom-left (entry 87) */
    uint8_t ct_gate;              /* v00.13.360 no national-team coach appointment while an edition is live */
    uint16_t viewer_native_id_plus_one; /* optional original menu alias, not a sporting ID */
    /* Presentation only (not in the rules hash): competitions with the same
     * viewer_group share one button in the WORLD list, which opens their list
     * (user 10/12/2026: STATE LEAGUES). */
    char viewer_group[20];
    char viewer_short[18];        /* name inside that list */
    uint16_t viewer_order;        /* position inside that list */
    uint32_t viewer_parent;       /* a cup shown on this competition's screen, not in the list */
    char name[40];
    /* league family link (origin LEAGUE) */
    uint8_t comp_id, division, divisions, promoted, relegated;
    uint8_t native_graph; /* explicit deferred START graph, same native league ID */
    uint8_t on_demand;    /* editions are created by the CE only when needed (boundary decider) */
    uint16_t clubs;
    uint8_t nphases;
    ExpCePhaseDef phases[EXP_CE_MAX_PHASES];
    uint8_t nsources;
    ExpCeSourceSpec sources[EXP_CE_MAX_SOURCES];
    uint8_t has_expiry, expiry_m, expiry_d, expiry_year_offset;
    /* v00.13.355 interim ranking across the groups of a TABLE phase (UEFA
     * Nations League art. 19): tiers = consecutive groups per league, within
     * a tier compared by the cross criteria (EXP_CE_XC_*); unequal group
     * sizes inside a tier: results against the last-placed team are left out
     * for the other positions. ninterim_tiers 0 = none. */
    uint8_t interim_phase, ninterim_tiers, ninterim_cross, interim_exclude_last;
    /* interim "after_round": the snapshot is taken as soon as every club of the interim phase has played that many
     * matches (0 = when the phase is complete, the original behaviour; N >= the matches per club gives the same) */
    uint8_t interim_round;
    uint8_t interim_tiers[8], interim_cross[12];
    /* v00.13.355 final ranking by buckets (in order); each bucket = up to 4
     * selectors, ordered FIXED (selector order) or by interim rank. */
    uint8_t alloc;                /* v00.13.357 allocation spec (pool, 1-based) */
    uint8_t nbuckets;
    struct { uint8_t nsel, by_interim; struct { uint8_t kind, a, b; } sel[4]; } buckets[16];
    char next_missing[96];        /* v00.13.355 non-empty: editions after the first
                                     need data not defined yet (e.g. new format);
                                     their entrants are resolved, phase 0 blocks */
    uint8_t start_year_offset;    /* v00.13.360 first phase starts this many years before the edition year */
    uint8_t cycle_years;          /* v00.13.355 years between editions (0/1 annual,
                                     2 biennial e.g. UEFA Nations League) */
    /* first edition (JSON) */
    uint16_t first_year;
    uint16_t last_year;           /* v00.13.355 no edition after this year (0 = none):
                                     the competition continues as another definition */
    uint32_t nfirst;
    ExpCeEntrant first[EXP_CE_MAX_ENTRANTS];
    uint8_t first_pairs_listed;   /* first[] order = pairs/groups as listed */
    uint64_t rules_hash;
    char missing[96];             /* non-empty: definition cannot run */
    char source_file[48];
    /* v00.13.358 versioned rule profiles: a competition whose format changes
     * continues as a new definition (first_year..last_year each); `family` =
     * id of the first profile (0 = itself), `rules_source` e.g. "OFFICIAL",
     * "GAME_TEMPLATE_2028" (edition the inherited rules come from). A started
     * edition keeps its profile; new data apply to editions not started. */
    uint32_t family;
    char rules_source[32];
    /* v00.13.359 player discipline (Art 64 type): rules per phase range and
     * resets when entering a phase (0-based); npd_rules 0 = not managed */
    uint8_t npd_rules, npd_bounds, pd_red_matches;
    uint8_t pd_from[4], pd_to[4], pd_nthr[4], pd_thr[4][6], pd_each_after[4];
    uint8_t pdb_phase[6], pdb_clear_y[6], pdb_clear_sy[6];
    uint8_t pd_red_direct, pd_red_pool;   /* straight red length; shared dismissal pool (0 none) */
    uint8_t pd_ban[4][6], pd_cut[4][6];   /* per threshold: matches missed, last team match that counts */
    /* Paired regular tournaments: opt-in final annual ranking. The existing
     * immutable ranking snapshot is reused, independently of final_order. */
    uint8_t annual_aggregate;
    /* annual_aggregate with a third paired half: competition id of an intermediate tournament whose regular phase
     * (its own groups, final excluded) is added to the table between the first half and this one (Uruguay: Apertura,
     * Intermedio, Clausura). 0 = the usual two halves. */
    uint32_t annual_mid;
    uint8_t annual_average_years; /* retain only this many annual totals; 0 = rank only */
    ExpCeTableRules annual_table;
} ExpCeDef;

typedef struct ExpCeEdition {
    ExpandedEditionKey key;
    uint32_t def_id;
    uint16_t year;
    uint8_t state, phase, block, phase_ready;
    uint8_t successor;            /* 1 = next edition already created */
    uint8_t partial;              /* first edition began before career START:
                                     earlier results unavailable -> its final
                                     table cannot promote/qualify anyone */
    uint8_t participant_kind;     /* v299: ExpandedParticipantKind shared by
                                     every entrant (club OR national) */
    uint64_t rules_hash;
    int32_t expiry_day;
    uint32_t nentrants;
    ExpCeEntrant entrants[EXP_CE_MAX_ENTRANTS];
    uint32_t nfinal;
    uint32_t final_order[EXP_CE_MAX_ENTRANTS]; /* championship order */
    uint32_t nregular; /* opening single table of a league with finals */
    uint32_t regular_order[EXP_CE_MAX_ENTRANTS];
    /* v00.13.357 immutable snapshot of the interim ranking across groups
     * (ExpCeDef.interim), taken once when its phase completes; readers
     * (later phases, other competitions' draws/sources) use it, so it
     * survives the archive and the pruning of the fixtures (UL04).
     * Opt-in annual_table uses this same rank snapshot, exclusively. */
    uint32_t ninterim;
    uint32_t interim_order[EXP_CE_MAX_ENTRANTS];
    /* v00.13.358 early group draw (before the qualifiers of the last slots are
     * known): edraw_mode 0 none, 1 complete, 2 conditional (placeholder slots
     * reserved, designated winners to their group), 3 deferred (supplementary
     * draw of those slots after the qualifiers are known). Slots: club id,
     * EXP_CE_EDRAW_RESERVED or EXP_CE_EDRAW_DEFERRED (UL05). */
    uint8_t edraw_mode, edraw_phase, edraw_groups, edraw_slots;
    uint32_t edraw_slot[EXP_CE_MAX_GROUPS][6];
    char why[96];                 /* block reason (diagnostic) */
} ExpCeEdition;

typedef struct ExpCePostponement {
    uint64_t event_id;
    int32_t original_day, new_day;
    uint8_t reason;               /* ExpCeBlock that caused it */
} ExpCePostponement;

typedef struct ExpCeHost {
    /* Insert fixtures atomically (all or none), keeping registry invariants
     * (sorted events, paired ledger, no same club/day). 1 ok. */
    int (*insert)(void *user,const ExpandedUniversalFixture *f,uint32_t n);
    /* Remove every (PLAYED) fixture of an ARCHIVED edition. 1 ok. */
    int (*prune)(void *user,ExpandedEditionKey edition);
    /* Hold (1) or release (0) every pending event of an edition. */
    int (*hold)(void *user,ExpandedEditionKey edition,int hold);
    /* Move one HELD/PENDING fixture to a new civil day. */
    int (*reschedule)(void *user,uint64_t event_id,int32_t new_day);
    int (*archive)(void *user,ExpandedEditionKey edition,uint32_t champion,
                   uint32_t runner_up,int32_t closed_day);
    int (*club_ok)(void *user,ExpandedClubKey club); /* roster present */
    ExpCeNameCompare name_cmp;
    void *user;
    /* clubs of a division at career START (catalog/TEAM), for a league
     * whose first season ended before START. Returns the count (0 none).
     * Optional (NULL = such leagues stay blocked). */
    uint32_t (*division_clubs)(void *user,uint8_t country,uint8_t division,
                               ExpandedClubKey *out,uint32_t cap);
    /* v00.13.358 ranking shoot-out of a played (drawn) group match, by the
     * ORIGINAL OG penalty routine (Art 20.02). 1 ok (ph != pa). Optional. */
    int (*pso)(void *user,const ExpandedUniversalFixture *f,uint16_t *ph,uint16_t *pa);
} ExpCeHost;

/* ---- engine state (one per process; world-tagged) ---- */
void ExpCe_Reset(void);
int ExpCe_AddDefinition(const ExpCeDef *def);   /* validates, keeps a copy */
uint32_t ExpCe_DefinitionCount(void);
int ExpCe_WorldDefinitionsActive(uint16_t world);
/* "public_ranking" of a country (Brazil: CBF club ranking), shown by the viewer; best first. */
#define EXP_CE_RANK_ROWS 512u
/* move: places gained (>0) or lost since the previous published ranking, 0 = same or no reference. */
typedef struct ExpCeRankRow {char name[24];char uf[3];uint32_t points,club;int16_t move;} ExpCeRankRow;
typedef struct ExpCePublicRanking {
    uint32_t def_id,n,nstates;
    uint16_t year;                  /* the ranking of this season: it counts the five seasons before it */
    uint8_t live;                   /* 1: the season before it is still being played */
    char button[24],title[40];
    ExpCeRankRow rows[EXP_CE_RANK_ROWS];
    struct {char uf[3];char name[24];} states[32];
    uint8_t country;
} ExpCePublicRanking;
/* NULL = the country has no ranking. Rebuilt on every call from the closed editions and, for the
 * running season, from the current tables and the cup round reached (r may be NULL: closed only). */
const ExpCePublicRanking *ExpCe_Ranking(const ExpandedUniversalRegistry *r,uint8_t country);
int ExpCe_HasRanking(uint8_t country);
const char *ExpCe_RankingButton(uint8_t country);
uint32_t ExpCe_RankingDefinition(uint8_t country);
/* points of a club in the published ranking of a season (what the draws of that season use) */
uint32_t ExpCe_RankingPoints(uint16_t year,uint32_t club);
const ExpCeDef *ExpCe_DefinitionAt(uint32_t i);
const ExpCeDef *ExpCe_Definition(uint32_t id);
uint32_t ExpCe_EditionCount(void);
/* v00.13.376: a not yet resolved WIN/LOSE play-off placeholder of a generated
 * national fixture (id range only: usable before definitions are loaded) */
int ExpCe_IsPlaceholderKey(ExpandedClubKey k);
const ExpCeEdition *ExpCe_EditionAt(uint32_t i);
const ExpCeEdition *ExpCe_Edition(ExpandedEditionKey key);
uint32_t ExpCe_PostponementCount(void);
const ExpCePostponement *ExpCe_PostponementAt(uint32_t i);

/* JSON definitions (ce_competitions.json). Returns definitions added;
 * malformed definitions are added WITH `missing` set (visible in the
 * capability matrix, never run). -1 on a malformed file. */
int ExpCe_LoadLeagueFinals(const char *json,int len,uint16_t world);
/* Full native graphs use the same JSON parser, with the exact native
 * family id, count and deferred catalog declaration checked. */
int ExpCe_LoadNativeGraphs(const char *json,int len,uint16_t world);
int ExpCe_LoadJsonDefinitions(const char *json,int len,uint16_t world,
                              const char *source_file);
/* League family definition from the OG league row (leagues.json). */
int ExpCe_LeagueDefinition(uint16_t world,uint8_t country,uint8_t comp_id,
    uint8_t division,uint8_t divisions,uint16_t clubs,uint8_t meetings,
    uint8_t points_for_win,uint8_t subs,uint8_t bench,uint8_t promoted,
    uint8_t relegated,uint8_t promoted_po,uint8_t relegated_po,
    const ExpCeWindow *window,ExpCeDef *out);
uint32_t ExpCe_LeagueCompetitionId(uint8_t country,uint8_t comp_id,
                                   uint8_t division);
/* Runtime builder (expanded_ce_definitions.c, SDL build): reset + league
 * divisions (ExpandedUniversalJsonLeagues, must be loaded) + the world's
 * ce_competitions.json. Returns league definitions added, -1 when the
 * JSON file exists but is malformed (leagues still added). */
int ExpCe_BuildWorldDefinitions(uint16_t world);
int ExpCe_SnapshotWrite(ExpCeSnapBuf *b);
int ExpCe_SnapshotRead(ExpCeSnapRd *r);
int ExpCe_LeagueFamilyChainOk(uint8_t country,uint8_t comp_id);
int ExpCe_FirstMatchDay(const ExpCeDef *d,uint16_t year,int32_t *day);
int ExpCe_PlanPhaseDays(const ExpCeDef *d,uint16_t year,uint32_t phase,
                        int32_t earliest,uint32_t rounds,int32_t *days);

/* START: register the first editions. League editions already present in
 * the registry (catalog fixtures) become ACTIVE/SCHEDULED; leagues without
 * fixtures and JSON definitions with missing data become blocked editions;
 * other JSON first editions are CREATED and generated by Tick. */
int ExpCe_BeginWorld(ExpandedUniversalRegistry *r,const ExpCeHost *host,
                     uint16_t world,uint16_t first_year);
/* Advance the lifecycle up to `today` (idempotent; never plays a match).
 * Returns the number of transitions made, -1 on an internal fault. */
void ExpCe_TickFilterLast(uint32_t *total,uint32_t *sleeping);
void ExpCe_TickFilterTake(uint32_t *seen,uint32_t *skipped,uint32_t *full);
int ExpCe_Tick(ExpandedUniversalRegistry *r,const ExpCeHost *host,
               int32_t today);

/* Rules of one fixture (its competition + phase). 1 ok. */
int ExpCe_RulesForFixture(const ExpandedUniversalFixture *f,
                          ExpCeMatchRules *match,ExpCeTableRules *table);
/* 1 = this league definition's play-out is active (see has_playout). */
int ExpCe_PlayoutActive(const ExpCeDef *d);
/* Read exact phase date (materialised ledger or canonical date template). */
int ExpCe_PhaseFirstMatchDay(const ExpandedUniversalRegistry *r,ExpandedEditionKey key,
                             uint32_t phase,int32_t *day);
uint32_t ExpCe_PlayoutPairCount(const ExpCeDef *d);
int ExpCe_PlayoutPairRanks(const ExpCeDef *d,uint32_t pair,uint8_t *hi,uint8_t *lo);
/* 1 = the finals / play-out of this edition are skipped by their points-gap rule
 * (regular table complete and the gap exceeded). Reader only. */
int ExpCe_FinalsSkipped(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e);
int ExpCe_PlayoutSkipped(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e);
int ExpCe_LoadParallelLevels(const char *json,int len,uint16_t world);
/* Read-only: whether this definition owns a configured pool; zero is not a failed membership read. */
int ExpCe_PoolConfigured(uint32_t def_id);
/* Read-only current pool membership from the existing rollover helpers. */
int ExpCe_CurrentPool(ExpandedEditionKey key,uint32_t *out,uint32_t cap,uint32_t *used);
/* v311: bottom-pool config rows ("pool": {"direct":N,"playoff":0|1}) of league_calendar.json. */
int ExpCe_LoadLeaguePools(const char *json,int len,uint16_t world);
/* v340: "exchange" config rows (see ExpCeDef::xch_*). */
int ExpCe_LoadLeagueExchanges(const char *json,int len,uint16_t world);
/* v331: real substitution regulation per league row ("match_override" in league_calendar.json). */
int ExpCe_LoadLeagueMatchOverrides(const char *json,int len,uint16_t world);
/* "squad_limits" on a league_calendar.json row -> definitions loaded, -1 on a malformed block. */
int ExpCe_LoadLeagueSquadLimits(const char *json,int len,uint16_t world);
/* 1 = this definition limits the nominated squad. */
struct ExpCeSquadLimits { uint8_t max_foreign,max_veteran,min_young,home_nationality,young_age,veteran_age,
    squad_min_young,squad_young_age,squad_min_junior,junior_age,
    bench_young_only,strict_limits; uint16_t young_birth_from,young_birth_to; uint8_t young_red_relief;
    uint8_t veteran_after_youth; /* max over-age once the youth-minutes minimum is reached (0 none) */
}; /* opt-in strict nomination and explicit birth cohort */
int ExpCe_SquadLimits(uint32_t def_id,struct ExpCeSquadLimits *out);
/* Youth-minutes rule of the phase of a fixture stage: 1 and the table rules. */
int ExpCe_YouthMinutes(uint32_t def_id,uint32_t stage,ExpCeTableRules *out);
/* 1 when the club's proven youth matches in this stage already reach the minimum. */
int ExpCe_YouthReached(const ExpandedUniversalRegistry *r,ExpandedEditionKey edition,
    uint32_t stage,ExpandedClubKey club);
int ExpCe_LoadLeagueDisciplines(const char *json,int len,uint16_t world);
int ExpCe_LoadLeagueTableOverrides(const char *json,int len,uint16_t world);
/* the shared pool clubs of (country, division): stable keys, replaces the list. */
int ExpCe_SetPoolClubs(uint8_t country,uint8_t comp_id,uint8_t division,const uint32_t *keys,uint32_t n);
int ExpCe_LoadLeaguePlayouts(const char *json,int len,uint16_t world);
int ExpCe_LoadRegionalExchanges(const char *json,int len,uint16_t world);
int ExpCe_LoadLeaguePostseasons(const char *json,int len,uint16_t world);
int ExpCe_ValidatePostseasonLinks(uint16_t world);
/* The relegation loser of the play-out of an edition: 1 decided (club set), 0 not
 * decided / none. Reader only. */
int ExpCe_PlayoutLoser(const ExpandedUniversalRegistry *r,const ExpCeDef *d,
                       const ExpCeEdition *e,uint32_t *loser);
/* Phase shape of a fixture: kind (TABLE/KNOCKOUT) and meetings (OG quick
 * scorer: a single-meeting table is played without home advantage, as OG
 * does for playEachTeam==1). 1 ok. */
uint32_t ExpCe_FixtureRound(const ExpandedUniversalFixture *f); /* official matchday, 0: unknown */
/* 1 = the phase of this fixture is played on neutral ground */
int ExpCe_FixtureNeutral(const ExpandedUniversalFixture *f);
int ExpCe_FixturePhase(const ExpandedUniversalFixture *f,uint8_t *kind,
                       uint8_t *meetings);
/* FIFA ranking eligibility of a fixture: national edition, both sides
 * NATIONAL, phase "fifa.importance" set. 1 eligible (importance/protect
 * filled), 0 not eligible. Reader only. */
int ExpCe_FixtureFifa(const ExpandedUniversalFixture *f,int *importance,
                      int *protect);
/* v00.13.355 interim ranking across the groups of an edition (art. 19),
 * readers (viewer) and tests. 1 ok. */
int ExpCe_InterimRanking(const ExpandedUniversalRegistry *r,const ExpCeHost *host,
                         ExpandedEditionKey edition,
                         ExpandedClubKey *out,uint32_t cap,uint32_t *n);
/* Exact completed annual table of an opt-in second tournament, while both
 * source ledgers are retained. The immutable rank snapshot is available
 * through ExpCe_InterimRanking even after archive/prune. */
int ExpCe_AnnualTable(const ExpandedUniversalRegistry *r,const ExpCeHost *host,
    ExpandedEditionKey second,ExpCeTableRow *rows,uint32_t cap,uint32_t *n);
int ExpCe_AnnualTableAfterMid(const ExpandedUniversalRegistry *r,const ExpCeHost *host,
    ExpandedEditionKey second,ExpCeTableRow *rows,uint32_t cap,uint32_t *n);
/* Durable complete regular-season totals, independent of fixture pruning.
 * Opt-in annual_average_years on a paired annual table or a single regular table. */
typedef struct ExpCeAnnualTotal { uint32_t club,points,played; } ExpCeAnnualTotal;
typedef struct ExpCeAnnualSeedRow {
    uint16_t year;
    ExpCeAnnualTotal total; /* explicit 0 games/0 points = did not participate */
    /* optional goals of that season (data only, never saved): the promedios tie-break of art. 62 needs them */
    uint32_t goals_for,goals_against;
    uint8_t has_goals;
} ExpCeAnnualSeedRow;
int ExpCe_AnnualTotals(ExpandedEditionKey edition,ExpCeAnnualTotal *out,
    uint32_t cap,uint32_t *n);
/* Exact rolling averages (worst first); equal fractions share a class.
 * Output is untouched on WAIT/INVALID. No sporting tie-break inferred. */
int ExpCe_AnnualAverageOrder(ExpandedEditionKey edition,const ExpCeAnnualSeedRow *seed,
    uint32_t nseed,ExpCeAnnualTotal *out,uint32_t *classes,uint32_t cap,uint32_t *used);
/* Select the two drops using the certified annual summaries and explicit
 * pre-START seasons; absence is not inferred from a missing seed row.
 * Returns EXP_CE_POOL_READY / WAIT / INVALID, leaves out unchanged otherwise. */
int ExpCe_AnnualAverageDrops(ExpandedEditionKey edition,
    const ExpCeAnnualSeedRow *seed,uint32_t nseed,uint32_t average_decider,
    uint32_t annual_decider,uint32_t out[2]);
/* Evaluate a complete regular single-table campaign against exact ledger
 * event IDs and certified participation traces. Read-only; no sanction is
 * written by this function. Returns 1 ready, 0 wait/unknown, -1 invalid. */
int ExpCe_YouthCampaign(const ExpandedUniversalRegistry *r,ExpandedEditionKey edition,
    ExpandedClubKey club,const ExpMdYouthTrace *traces,uint32_t ntraces,
    unsigned per_match_cap,uint32_t minimum,uint32_t penalty,
    uint32_t *credit,uint32_t *deduction);
/* v00.13.359 player discipline rules of a competition phase (0-based); 1 = managed */
struct ExpPdRules;
/* v00.13.360 historical results (EXP_CE_PAIR_HISTORICAL phases): the verified
 * score of a fixture of such a phase, revealed only when the fixture is
 * played (no OG). Flags: extra time / penalties as played, plus
 * EXP_CE_SCORE_HISTORICAL, plus EXP_CE_SCORE_HISTORICAL_PRE for a game before
 * the career START (already in the FIFA seed; not the league START_HISTORY
 * rule, which carries deductions). 1 = historical. */
#define EXP_CE_SCORE_HISTORICAL 0x10u
#define EXP_CE_SCORE_HISTORICAL_PRE 0x20u
int ExpCe_HistoricalResult(const ExpandedUniversalFixture *f,ExpandedFixtureScore *score);
/* v00.13.360 1 while an edition of a competition with "ct_gate" is not completed
 * (World Cup 2026: no national-team coach appointment before its final) */
int ExpCe_NationalCoachGate(void);
int ExpCe_PlayerDisciplineRules(uint32_t competition,uint32_t phase,struct ExpPdRules *out);
/* v00.13.358 isolated tests only: hook called when an interim snapshot is taken */
void ExpCe_TestSetInterimHook(void (*fn)(uint32_t def_id,uint32_t *order,uint32_t n));
/* v00.13.357 label of an unresolved draw placeholder ("WINNER QF 2"); 0 = not one */
int ExpCe_PlaceholderLabel(ExpandedClubKey k,char *out,size_t n);
/* v00.13.357 allocation (direct / reserved / play-off pool) of a hypothetical
 * interim order for the latest edition of def_id; 1 = complete pool */
int ExpCe_AllocationPreview(uint32_t def_id,const uint32_t *order,uint32_t n,
                            uint32_t *ndirect,uint32_t *nres,uint32_t *npool,uint32_t *pool);
/* Competition name (from the CE definition) of a fixture, for readers. */
int ExpCe_FixtureCompetitionName(const ExpandedUniversalFixture *f,
                                 char *out,size_t n);
/* Table rules of (competition, stage), for readers. */
int ExpCe_TableRules(ExpandedEditionKey edition,uint32_t stage,
                     ExpCeTableRules *table);
/* Canonical table stages for the two participants of a TABLE fixture.
 * For a joint inter-group fixture these are the two listed groups, never
 * the shared carry stage. Outputs are unchanged on invalid membership. */
int ExpCe_FixtureTableStages(const ExpandedUniversalFixture *f,
                             uint32_t *home_stage,uint32_t *away_stage);
/* Local fault: block the edition (+ dependents), hold its events. */
int ExpCe_BlockEdition(ExpandedUniversalRegistry *r,const ExpCeHost *host,
                       ExpandedEditionKey edition,uint8_t block,
                       const char *why);
int ExpCe_EditionBlocked(ExpandedEditionKey edition);

/* UL01 persistent section (hex text inside the CAR JSON). */
char *ExpCe_EncodeHex(uint16_t world,size_t *len);        /* malloc'd */
int ExpCe_DecodeHex(const char *hex,size_t len,uint16_t world);
/* Same checks as Decode, engine state untouched (CAR preflight). */
int ExpCe_ValidateHex(const char *hex,size_t len,uint16_t world);
/* Deep copy of the persistent engine state (CAR snapshot path). */
typedef struct ExpCeSnapshot ExpCeSnapshot;
ExpCeSnapshot *ExpCe_SnapshotCapture(void);

char *ExpCe_SnapshotEncodeHex(const ExpCeSnapshot *s,uint16_t world,size_t *len);
void ExpCe_SnapshotRelease(ExpCeSnapshot *s);

/* After CONTINUE: check every edition against the CURRENT definitions
 * (rules hash) and re-validate blocked ones. */
int ExpCe_ValidateAfterRestore(ExpandedUniversalRegistry *r,
                               const ExpCeHost *host);

const char *ExpCe_StateName(uint8_t state);
const char *ExpCe_BlockName(uint8_t block);
const char *ExpCe_SourceName(uint8_t source);
#endif
