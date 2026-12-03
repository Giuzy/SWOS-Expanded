/* v00.13.359 player discipline per competition edition (UEFA Art 64 type,
 * generic, data-driven). Pure C, no OG state.
 *
 * Per (edition, team, player): yellow cards counted in the current
 * counting period, suspensions pending for accumulated yellows and for
 * dismissals (kept apart: a yellow reset never cancels a red suspension).
 * Rules come from the competition definition, per phase: yellow thresholds
 * (e.g. 3, 5, every further one) and resets at phase boundaries (unused
 * yellows, pending yellow suspensions). A suspended player misses the next
 * match(es) of the SAME edition only; other competitions are untouched.
 * Persistence: one text section "PD01;" in the same atomic CAR. */
#ifndef EXPANDED_CE_PLAYER_DISCIPLINE_H
#define EXPANDED_CE_PLAYER_DISCIPLINE_H
#include <stdint.h>

typedef struct ExpPdRules {
    uint8_t nthr;                 /* thresholds of accumulated yellows */
    uint8_t thr[6];
    uint8_t each_after;           /* > 0: every further yellow after this count */
    uint8_t red_matches;          /* matches missed for a dismissal (>= 1) */
    uint8_t ban[6];               /* matches missed at thr[i]; 0 = 1 */
    uint8_t cut[6];               /* thr[i] counts up to this team match of the edition; 0 = always */
    uint8_t match;                /* the team's match number being recorded (see ExpPd_Tick) */
    uint8_t red_direct;           /* matches for a direct red; 0 = red_matches */
    uint32_t pool;                /* != 0: dismissals are kept and served under this shared key,
                                     by every competition that names it (league and cups) */
} ExpPdRules;

typedef struct ExpPdCard {
    uint8_t side;                 /* 0 home, 1 away */
    uint32_t player;              /* v00.13.360 player key: 0x80000000|person id (shared
                                     identity) or the index in the team file */
    uint8_t yellow;               /* yellow cards in the match not leading to a dismissal */
    uint8_t red;                  /* dismissal: 1 second yellow (or unknown), 2 direct red */
} ExpPdCard;

typedef struct ExpPdKey {         /* edition identity + team + player */
    uint32_t competition;
    int32_t start_day;
    uint16_t sequence;
    uint32_t team;
    uint32_t player;
} ExpPdKey;

void ExpPd_Reset(void);
uint32_t ExpPd_Count(void);
/* cards of one team in one match (idempotent per event+team); 1 ok, 0 duplicate/error */
int ExpPd_RecordCards(uint32_t competition,int32_t start_day,uint16_t sequence,uint64_t event_id,
                      uint32_t team,const ExpPdCard *cards,uint32_t n,uint8_t side,const ExpPdRules *rules);
/* counts a played match of the team in the edition (idempotent per event): its match number, 0 on error.
 * Only needed by rules with cut-offs; kept as a record of player 0xFFFFFFFF. */
uint8_t ExpPd_Tick(uint32_t competition,int32_t start_day,uint16_t sequence,uint64_t event_id,uint32_t team);
/* players of `team` suspended for its next match of the edition (indices) */
uint32_t ExpPd_Suspended(uint32_t competition,int32_t start_day,uint16_t sequence,uint32_t team,
                         uint32_t *players,uint32_t cap);
/* the team played event_id: each suspended player served one match (idempotent) */
int ExpPd_Serve(uint32_t competition,int32_t start_day,uint16_t sequence,uint64_t event_id,uint32_t team);
/* edition and shared dismissal key: one match served; while a shared dismissal is pending the player's
 * edition yellow suspension waits */
int ExpPd_ServePooled(uint32_t competition,int32_t start_day,uint16_t sequence,uint32_t pool,
                      uint64_t event_id,uint32_t team);
/* phase boundary resets of an edition */
void ExpPd_Boundary(uint32_t competition,int32_t start_day,uint16_t sequence,
                    int clear_yellows,int clear_yellow_suspensions);
/* read access (viewer/tests) */
int ExpPd_Get(uint32_t competition,int32_t start_day,uint16_t sequence,uint32_t team,uint32_t player,
              uint8_t *yellows,uint8_t *susp_yellow,uint8_t *susp_red);
/* undo the effects of one event (failed durable save) */
void ExpPd_UndoEvent(uint64_t event_id);
/* totals of an edition (viewer/tests): yellows, yellow and red suspensions */
void ExpPd_Totals(uint32_t competition,int32_t start_day,uint16_t sequence,
                  uint32_t *yellows,uint32_t *susp_yellow,uint32_t *susp_red);
/* malloc'd "PD01;..." (+ the "PI01;..." shared-identity text when present:
 * same CAR section, same atomic save) */
char *ExpPd_Encode(void);
int ExpPd_Validate(const char *text);
int ExpPd_Decode(const char *text);       /* transactional */
#endif
