/* New QUICK CE 2627 match model: compact per-match facts/events for the
 * provisional board stats, MATCH DETAIL and F12 debug. RAM ring only for now
 * (temporary menus; persistence to be added with the event-registry CAR). */
#ifndef EXPANDED_QUICK_MATCH_H
#define EXPANDED_QUICK_MATCH_H
#include <stdint.h>
#include <stddef.h>

#define EXP_QM_MAX_EVENTS 96
#define EXP_QM_RING 32
#define EXP_QM_NAME 23

enum {
    EXP_QM_EV_GOAL=1,
    EXP_QM_EV_YELLOW=2,
    EXP_QM_EV_RED=3,
    EXP_QM_EV_RED2=4,
    EXP_QM_EV_INJURY=5,
    EXP_QM_EV_SUB=6
};

typedef struct ExpQuickEvent {
    uint8_t type;          /* EXP_QM_EV_* */
    uint8_t side;          /* 0 home, 1 away */
    uint8_t minute;        /* 0..120; 200+k for shoot-out? never stored as event */
    uint8_t level;         /* injury level 1..5 or 0/own-goal flag for GOAL */
    uint16_t player_idx;   /* team-file player index */
    uint16_t sub_idx;      /* entering player index for SUB, else 0xFFFF */
    char name[EXP_QM_NAME];
    char sub_name[EXP_QM_NAME];
} ExpQuickEvent;

typedef struct ExpandedQuickMatchRecord {
    uint8_t valid;
    uint64_t event_id;
    uint16_t stable_comp, stable_home, stable_away;
    int32_t day_index;
    char home_name[17], away_name[17];
    uint8_t score_home, score_away;       /* including extra time */
    uint8_t penalties_home, penalties_away;
    uint8_t flags;                        /* 0x01 ET, 0x02 penalties */
    /* debug snapshot of the new model (initial strength and lambda per 90') */
    float att_home, att_away, def_home, def_away;
    float lam_home, lam_away;
    int8_t boost_lo[2], boost_hi[2];      /* signed range percent, 0 = none */
    uint8_t boost_active[2];
    uint8_t boost_pct[2];                 /* signed -100..100 sampled this match */
    int8_t mol_side;                      /* -1 none, 0 home, 1 away */
    uint8_t ref_profile;                  /* 0 mild, 1 normal, 2 strict */
    uint16_t ref_mult_x100;               /* 100/150/200 */
    uint32_t sim_us;                      /* core simulation microseconds */
    uint8_t nevents;
    ExpQuickEvent ev[EXP_QM_MAX_EVENTS];
} ExpandedQuickMatchRecord;

const ExpandedQuickMatchRecord *ExpandedQuickCE_Last(void);
const ExpandedQuickMatchRecord *ExpandedQuickCE_50HzCurrent(void);
const ExpandedQuickMatchRecord *ExpandedQuickCE_Find(uint64_t event_id);
void ExpandedQuickCE_Store(const ExpandedQuickMatchRecord *rec);
void ExpandedQuickCE_Reset(void);
/* Last event record CAR persistence (hex PE01;, same discipline section). */
char *ExpandedQuickCE_EventsEncode(void);
int ExpandedQuickCE_EventsValidate(const char *text);
int ExpandedQuickCE_EventsDecode(const char *text);
/* 50 Hz real-match capture into the same RAM ring (events with minutes). */
void ExpandedQuickCE_50HzBegin(uint64_t event_id,uint16_t comp,uint32_t home,uint32_t away,
                               int32_t day,const char *home_name,const char *away_name);
void ExpandedQuickCE_50HzEnd(uint8_t score_home,uint8_t score_away,
                             uint8_t pen_home,uint8_t pen_away,uint8_t flags);
void ExpandedQuickCE_50HzCancel(void);
int  ExpandedQuickCE_50HzActive(void);
void ExpandedQuickCE_50HzCard(uint8_t side,uint16_t player_idx,uint8_t yellow,uint8_t red,const char *name);
void ExpandedQuickCE_50HzInjury(uint8_t side,uint16_t player_idx,uint8_t level,const char *name);
void ExpandedQuickCE_50HzSub(uint8_t side,uint16_t out_idx,uint16_t in_idx,
                             const char *out_name,const char *in_name);

#endif
