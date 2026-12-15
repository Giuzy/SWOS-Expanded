/* SWOS Expanded — one data-driven fixture/event authority for Expanded Career.
 * Preparation kernel for points 1+2+3, not activated in the live game yet.
 * Original OG 50 Hz match execution is provided ONLY by the caller callback;
 * the legacy OG career/TSKC is NEVER an authority for a fixture or next date.
 * An adapter must atomically persist OG+RNG+ledger+event in CAR, and validate
 * the same witness on restore, before installing this in the live dispatcher.
 */
#ifndef EXPANDED_UNIVERSAL_FIXTURE_REGISTRY_H
#define EXPANDED_UNIVERSAL_FIXTURE_REGISTRY_H
#include <stdint.h>
#include <stdlib.h>
#include <limits.h>
#include "expanded_event_scheduler.h"
#include "expanded_competition_identity.h"

typedef struct ExpandedUniversalFixture {
    ExpandedFixtureKey key;              /* world, competition, edition, stage, tie, leg */
    ExpandedClubKey home, away;         /* stable clubs, same world as edition */
    uint64_t event_id;                  /* caller-provided, globally unique, persistent */
    int32_t day_index;                  /* exact civil match date */
    uint16_t country;                   /* data provenance; never a routing switch */
    uint8_t slot, competition_type;     /* native type 0/1/2 is metadata only */
} ExpandedUniversalFixture;

typedef struct ExpandedUniversalRegistry {
    uint16_t world;                       /* one registry per football world */
    ExpandedEventScheduler scheduler;   /* only civil cursor AFTER migration */
    ExpandedFixtureLedger ledger;       /* one claim and one score per fixture */
    ExpandedUniversalFixture *fixtures;
    uint32_t fixture_count, fixture_capacity;
    uint8_t recovery_required;          /* no retry after uncertain OG/CAR effect */
    uint8_t fixtures_sorted_by_event;  /* transient lookup acceleration, not CAR */
    uint32_t pending_hint;            /* derived from event states, never authority */
    uint64_t position_revision;       /* RAM only: nonzero only for tracked CAR-owned row layout */
} ExpandedUniversalRegistry;

typedef enum ExpandedUniversalResult {
    EXP_UNIVERSAL_INVALID = -4,
    EXP_UNIVERSAL_CONFLICT = -3,
    EXP_UNIVERSAL_FULL = -2,
    EXP_UNIVERSAL_RECOVERY = -1,
    EXP_UNIVERSAL_OK = 0,
    EXP_UNIVERSAL_ALREADY = 1,
    EXP_UNIVERSAL_DUE = 2,
    EXP_UNIVERSAL_EMPTY = 3,
    EXP_UNIVERSAL_BLOCKED = 4
} ExpandedUniversalResult;

/* True original OG result must carry the very fixture identity selected by
 * the scheduler. A successful call without a matching witness is a FAULT,
 * not permission to commit scores or advance standings. */
typedef struct ExpandedUniversalMatchWitness {
    ExpandedFixtureKey key;
    ExpandedClubKey home,away;
    int32_t day_index;
    ExpandedFixtureScore score;
    uint8_t valid; /* set by OG adapter only after original result confirmed */
    /* v00.13.355 team disciplinary points of a real 50 Hz match (OG team
     * statistics), disc_known 0 for OG QUICK results (no cards) */
    uint16_t disc_home, disc_away;
    uint16_t red_home, red_away;   /* sendings-off included in disc_* (3 points each) */
    uint8_t disc_known;
    /* youth-starter witness per side (expanded_ce_discipline.h states) */
    uint8_t youth_home,youth_away;
    /* v00.13.359 per-player cards of the match (player index in the team file) */
    uint8_t npcards;
#define EXP_WITNESS_MAX_PCARDS 24u
    uint8_t pc_side[EXP_WITNESS_MAX_PCARDS], pc_yellow[EXP_WITNESS_MAX_PCARDS], pc_red[EXP_WITNESS_MAX_PCARDS];
    uint32_t pc_player[EXP_WITNESS_MAX_PCARDS];   /* v00.13.360 0x80000000|person id, else team-file index */
    /* v00.13.360 shared identity: appearances and goals of the tracked persons */
    uint8_t nps,ps_complete; /* original scorer + own goals reconcile to result, or administrative result */
#define EXP_WITNESS_MAX_PSTATS 64u /* both OG file rosters, not a cap on number of goals */
    uint32_t ps_pid[EXP_WITNESS_MAX_PSTATS];
    uint8_t ps_side[EXP_WITNESS_MAX_PSTATS], ps_app[EXP_WITNESS_MAX_PSTATS], ps_goals[EXP_WITNESS_MAX_PSTATS];
} ExpandedUniversalMatchWitness;

typedef struct ExpandedUniversalCompletion {
    ExpandedUniversalMatchWitness witness; /* the one genuine OG occurrence */
    ExpandedFixtureLedgerEntry played; /* proposed durable score from OG witness */
    ExpandedScheduledEvent completed;  /* proposed event ACK, same CAR transaction */
} ExpandedUniversalCompletion;

typedef struct ExpandedUniversalOps {
    /* Persist CLAIMED state atomically BEFORE starting OG; no play on failure. */
    int (*save_claim)(void *user, const ExpandedUniversalRegistry *registry,
                      const ExpandedUniversalFixture *fixture);
    /* Invoke original OG match ONCE. Return actual OG score/witness, not AI score. */
    int (*run_match)(void *user, const ExpandedUniversalFixture *fixture,
                     ExpandedUniversalMatchWitness *witness);
    /* Persist proposed played+ACK with actual OG/RNG/world state in ONE CAR.
     * Must NOT merely save registry's still-CLAIMED in-memory state. */
    int (*save_completion)(void *user, const ExpandedUniversalRegistry *registry,
                           const ExpandedUniversalFixture *fixture,
                           const ExpandedUniversalCompletion *proposal);
    void *user;
    /* v284 (OG behaviour): a manual match left BEFORE its end (ESC abort) is
     * not a result. If run_match failed and abandoned() says it was a clean
     * abort, the CLAIMED fixture is put back to SCHEDULED, persisted with
     * save_release, and the manager may play/simulate it again, exactly as
     * the original DIY career code does (`if(_gameCanceled) return 1`).
     * Both are OPTIONAL and last, so positional initialisers stay valid. */
    int (*abandoned)(void *user);
    int (*save_release)(void *user, const ExpandedUniversalRegistry *registry,
                        const ExpandedUniversalFixture *fixture);
} ExpandedUniversalOps;

/* Sorted fixtures (live batch and restored modern CAR) have an indexed
 * event lookup; older/isolated Add() users retain their linear fallback. */
static inline ExpandedUniversalFixture *ExpandedUniversal_Find(
    ExpandedUniversalRegistry *r, uint64_t event_id)
{
    uint32_t i;
    if (!r || !r->fixtures || r->fixture_count > r->fixture_capacity) return 0;
    if(r->fixtures_sorted_by_event) {
        uint32_t lo=0u,hi=r->fixture_count;
        while(lo<hi) {
            const uint32_t mid=lo+(hi-lo)/2u;
            if(r->fixtures[mid].event_id<event_id)lo=mid+1u;
            else hi=mid;
        }
        return lo<r->fixture_count && r->fixtures[lo].event_id==event_id?
            &r->fixtures[lo]:0;
    }
    for(i=0;i<r->fixture_count;++i)
        if(r->fixtures[i].event_id==event_id)return &r->fixtures[i];
    return 0;
}
/* All live bulk fixtures and CAR-decoded rows pair the ledger entry with
 * the same fixture index, so canonical key is checked in O(log N), with a
 * safe generic fallback for older Add() callers. Never trust index alone. */
static inline ExpandedFixtureLedgerEntry *ExpandedUniversal_EntryFor(
    ExpandedUniversalRegistry *r,const ExpandedUniversalFixture *f)
{
    if(!r || !f || !r->ledger.entries ||
       r->ledger.count>r->ledger.capacity)return NULL;
    if(r->fixtures_sorted_by_event) {
        ExpandedUniversalFixture *found=ExpandedUniversal_Find(r,f->event_id);
        if(found==f) {
            const uint32_t i=(uint32_t)(found-r->fixtures);
            return i<r->ledger.count &&
                   ExpandedFixtureKey_Equal(r->ledger.entries[i].key,f->key)?
                   &r->ledger.entries[i]:NULL;
        }
        return NULL;
    }
    return ExpandedFixtureLedger_Find(&r->ledger,f->key);
}
static inline int ExpandedUniversal_FixtureValid(const ExpandedUniversalFixture *f)
{
    ExpandedWorldDate date,start;
    return f && f->event_id && ExpandedFixtureKey_Valid(f->key) &&
        ExpandedClubKey_Valid(f->home) && ExpandedClubKey_Valid(f->away) &&
        ExpandedClubKey_Equal(f->home,f->away)==0 &&
        f->home.world == f->key.edition.competition.world &&
        f->away.world == f->key.edition.competition.world &&
        f->key.edition.start_day <= f->day_index &&
        ExpandedWorld_IndexToDate(f->key.edition.start_day,&start) &&
        f->competition_type <= 2u &&
        ExpandedWorld_IndexToDate(f->day_index,&date);
}
static inline ExpandedUniversalResult ExpandedUniversal_Init(
    ExpandedUniversalRegistry *r, ExpandedUniversalFixture *fixtures,
    ExpandedFixtureLedgerEntry *claims, ExpandedScheduledEvent *events,
    uint16_t world, uint32_t capacity, ExpandedWorldDate start)
{
    if (!r || !fixtures || !claims || !events || !capacity ||
        world >= (uint16_t)WORLD_COUNT ||
        ExpandedEventScheduler_Init(&r->scheduler,events,capacity,start)!=EXP_EVENT_OK)
        return EXP_UNIVERSAL_INVALID;
    r->world=world;
    r->fixtures=fixtures;
    r->fixture_count=0;
    r->fixture_capacity=capacity;
    r->ledger.entries=claims;
    r->ledger.count=0;
    r->ledger.capacity=capacity;
    r->recovery_required=0;
    r->fixtures_sorted_by_event=0u;
    r->pending_hint=0u;
    r->position_revision=0u; /* untracked generic registry: never reuse across ticks */
    return EXP_UNIVERSAL_OK;
}
/* New fixtures are scheduled from verified data, NEVER from OG phase/TSKC.
 * Precheck ALL collisions before touching either scheduler or ledger.
 * Dynamic caller storage determines capacity; no country/team-size constant. */
static inline ExpandedUniversalResult ExpandedUniversal_Add(
    ExpandedUniversalRegistry *r, ExpandedUniversalFixture f)
{
    uint32_t i;
    ExpandedScheduledEvent e;
    ExpandedEventResult se;
    ExpandedFixtureDecision le;
    if (!r || r->recovery_required || !ExpandedEventScheduler_Valid(&r->scheduler) ||
        !r->ledger.entries || r->ledger.count > r->ledger.capacity ||
        !r->fixtures || r->fixture_count > r->fixture_capacity ||
        !ExpandedUniversal_FixtureValid(&f) ||
        f.key.edition.competition.world != r->world ||
        f.day_index < r->scheduler.clock.day_index)
        return EXP_UNIVERSAL_INVALID;
    for (i=0;i<r->fixture_count;++i) {
        const ExpandedUniversalFixture *old=&r->fixtures[i];
        if (ExpandedFixtureKey_Equal(old->key,f.key) || old->event_id==f.event_id) {
            if (old->event_id==f.event_id &&
                ExpandedFixtureKey_Equal(old->key,f.key) &&
                ExpandedClubKey_Equal(old->home,f.home) &&
                ExpandedClubKey_Equal(old->away,f.away) &&
                old->day_index==f.day_index && old->country==f.country &&
                old->slot==f.slot && old->competition_type==f.competition_type)
                return EXP_UNIVERSAL_ALREADY;
            return EXP_UNIVERSAL_CONFLICT;
        }
        if (old->day_index==f.day_index &&
            (ExpandedClubKey_Equal(old->home,f.home) ||
             ExpandedClubKey_Equal(old->home,f.away) ||
             ExpandedClubKey_Equal(old->away,f.home) ||
             ExpandedClubKey_Equal(old->away,f.away)))
            return EXP_UNIVERSAL_CONFLICT; /* no two matches per club/day */
    }
    if (r->fixture_count==r->fixture_capacity ||
        r->ledger.count==r->ledger.capacity ||
        r->scheduler.count==r->scheduler.capacity)
        return EXP_UNIVERSAL_FULL;
    if (ExpandedFixtureLedger_Find(&r->ledger,f.key))return EXP_UNIVERSAL_CONFLICT;
    for(i=0;i<r->scheduler.count;++i)
        if(r->scheduler.events[i].id==f.event_id)return EXP_UNIVERSAL_CONFLICT;
    e.id=f.event_id; e.requires_id=0u; e.day_index=f.day_index;
    e.priority=10u; e.kind=EXP_EVENT_FIXTURE; e.state=EXP_EVENT_PENDING;
    se=ExpandedEventScheduler_Schedule(&r->scheduler,e);
    if (se!=EXP_EVENT_OK)return EXP_UNIVERSAL_CONFLICT;
    le=ExpandedFixtureLedger_Schedule(&r->ledger,f.key);
    if (le!=EXP_FIXTURE_OK) {
        /* Roll back an in-memory schedule; NEVER leave a half-registered pair. */
        for(i=0;i<r->scheduler.count;++i)if(r->scheduler.events[i].id==f.event_id) {
            uint32_t j;
            for(j=i+1u;j<r->scheduler.count;++j)
                r->scheduler.events[j-1u]=r->scheduler.events[j];
            --r->scheduler.count;
            break;
        }
        return EXP_UNIVERSAL_CONFLICT;
    }
    r->fixtures[r->fixture_count++]=f;
    r->position_revision=0u; /* generic mutation disables retained position cache */
    r->fixtures_sorted_by_event=0u; /* Add() may receive arbitrary event order */
    r->pending_hint=0u; /* insert can precede an earlier cached pending */
    return EXP_UNIVERSAL_OK;
}
/* Read-only: the manager and CPU consume THIS same next event; no phase
 * drift or side effects from opening the calendar. Other event kinds are
 * blocked until their universal handlers are installed. */
static inline ExpandedUniversalResult ExpandedUniversal_Peek(
    ExpandedUniversalRegistry *r, int32_t target_day,
    const ExpandedUniversalFixture **due)
{
    uint32_t i,j;
    ExpandedWorldDate date;
    if (due)*due=0;
    if (!due || !r ||
        !ExpandedEventScheduler_Valid(&r->scheduler) ||
        target_day < r->scheduler.clock.day_index ||
        !ExpandedWorld_IndexToDate(target_day,&date))
        return EXP_UNIVERSAL_INVALID;
    if(r->recovery_required)return EXP_UNIVERSAL_RECOVERY;
    /* A single monotone pending cursor avoids scanning all COMPLETED
     * events after every subsequent CPU or manager result. */
    i=r->pending_hint;
    if(i>r->scheduler.count)i=0u;
    for(;i<r->scheduler.count;++i) {
        const ExpandedScheduledEvent *e=&r->scheduler.events[i];
        const ExpandedUniversalFixture *f;
        ExpandedFixtureLedgerEntry *claim;
        /* HELD = blocked edition (Fase 2): skipped, the world goes on */
        if(e->state==EXP_EVENT_COMPLETE || e->state==EXP_EVENT_HELD)continue;
        r->pending_hint=i;
        if(e->state!=EXP_EVENT_PENDING || e->day_index<r->scheduler.clock.day_index)
            return EXP_UNIVERSAL_RECOVERY;
        if(e->day_index>target_day)return EXP_UNIVERSAL_EMPTY;
        if(e->requires_id) {
            int ready=0;
            for(j=0;j<r->scheduler.count;++j)
                if(r->scheduler.events[j].id==e->requires_id &&
                   r->scheduler.events[j].state==EXP_EVENT_COMPLETE)ready=1;
            if(!ready)return EXP_UNIVERSAL_BLOCKED;
        }
        if(e->kind!=EXP_EVENT_FIXTURE)return EXP_UNIVERSAL_BLOCKED;
        f=ExpandedUniversal_Find(r,e->id);
        if(!f || f->day_index!=e->day_index)return EXP_UNIVERSAL_RECOVERY;
        claim=ExpandedUniversal_EntryFor(r,f);
        if(!claim || claim->state!=EXP_FIXTURE_SCHEDULED)
            return EXP_UNIVERSAL_RECOVERY; /* claimed/played: never replay */
        *due=f;
        return EXP_UNIVERSAL_DUE;
    }
    r->pending_hint=r->scheduler.count;
    return EXP_UNIVERSAL_EMPTY;
}
/* Manager calendar is a read-only projection of the SAME world registry.
 * It never owns an extra fixture cursor and never advances the world clock.
 * DUE here means visible/pending, not permission to run before earlier
 * worldwide events have been committed by the central dispatcher. */
static inline ExpandedUniversalResult ExpandedUniversal_NextForClub(
    ExpandedUniversalRegistry *r, ExpandedClubKey club, int32_t through_day,
    const ExpandedUniversalFixture **next)
{
    uint32_t i,j;
    ExpandedWorldDate date;
    const ExpandedUniversalFixture *best=0;
    if(next)*next=0;
    if(!r || !next || !ExpandedClubKey_Valid(club) ||
       club.world != r->world || !r->fixtures ||
       r->fixture_count > r->fixture_capacity ||
       !ExpandedEventScheduler_Valid(&r->scheduler) ||
       through_day < r->scheduler.clock.day_index ||
       !ExpandedWorld_IndexToDate(through_day,&date))
        return EXP_UNIVERSAL_INVALID;
    if(r->recovery_required)return EXP_UNIVERSAL_RECOVERY;
    for(i=0;i<r->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        ExpandedFixtureLedgerEntry *claim;
        const ExpandedScheduledEvent *event=0;
        if(!ExpandedClubKey_Equal(f->home,club) &&
           !ExpandedClubKey_Equal(f->away,club))continue;
        if(f->day_index>through_day)continue;
        for(j=0;j<r->scheduler.count;++j)
            if(r->scheduler.events[j].id==f->event_id) {
                event=&r->scheduler.events[j];break;
            }
        claim=ExpandedUniversal_EntryFor(r,f);
        if(!event || !claim || event->kind!=EXP_EVENT_FIXTURE ||
           event->day_index!=f->day_index)return EXP_UNIVERSAL_RECOVERY;
        if(event->state==EXP_EVENT_COMPLETE &&
           claim->state==EXP_FIXTURE_PLAYED)continue;
        if(event->state==EXP_EVENT_HELD &&
           claim->state==EXP_FIXTURE_SCHEDULED)continue; /* blocked edition */
        if(f->day_index < r->scheduler.clock.day_index)
            return EXP_UNIVERSAL_RECOVERY;
        if(event->state!=EXP_EVENT_PENDING ||
           claim->state!=EXP_FIXTURE_SCHEDULED)return EXP_UNIVERSAL_RECOVERY;
        if(!best || f->day_index<best->day_index ||
           (f->day_index==best->day_index && f->event_id<best->event_id))
            best=f;
    }
    if(!best)return EXP_UNIVERSAL_EMPTY;
    *next=best;
    return EXP_UNIVERSAL_DUE;
}
/* Canonical, no memcmp(packed bytes), indices for snapshot validation. */
typedef struct ExpandedUniversalIdIndex {uint64_t id;uint32_t pos;} ExpandedUniversalIdIndex;
typedef struct ExpandedUniversalKeyIndex {ExpandedFixtureKey key;uint32_t pos;} ExpandedUniversalKeyIndex;
typedef struct ExpandedUniversalDayIndex {int32_t day;uint16_t world;uint8_t kind;uint32_t club;} ExpandedUniversalDayIndex;
static inline int ExpandedUniversal_IdCompare(const void *aa,const void *bb)
{
    const ExpandedUniversalIdIndex *a=(const ExpandedUniversalIdIndex *)aa,
        *b=(const ExpandedUniversalIdIndex *)bb;
    return a->id<b->id?-1:a->id>b->id?1:0;
}
static inline int ExpandedUniversal_KeyCompareValue(ExpandedFixtureKey a,
                                                    ExpandedFixtureKey b)
{
#define CMP_KEY(field) do {if(a.field!=b.field)return a.field<b.field?-1:1;}while(0)
    CMP_KEY(edition.competition.world);
    CMP_KEY(edition.competition.stable_competition);
    CMP_KEY(edition.start_day);
    CMP_KEY(edition.sequence);
    CMP_KEY(stage);CMP_KEY(tie);CMP_KEY(leg);CMP_KEY(replay);
#undef CMP_KEY
    return 0;
}
static inline int ExpandedUniversal_KeyCompare(const void *aa,const void *bb)
{
    const ExpandedUniversalKeyIndex *a=(const ExpandedUniversalKeyIndex *)aa,
        *b=(const ExpandedUniversalKeyIndex *)bb;
    return ExpandedUniversal_KeyCompareValue(a->key,b->key);
}
static inline int ExpandedUniversal_DayCompare(const void *aa,const void *bb)
{
    const ExpandedUniversalDayIndex *a=(const ExpandedUniversalDayIndex *)aa,
        *b=(const ExpandedUniversalDayIndex *)bb;
    if(a->day!=b->day)return a->day<b->day?-1:1;
    if(a->world!=b->world)return a->world<b->world?-1:1;
    if(a->kind!=b->kind)return a->kind<b->kind?-1:1;
    return a->club<b->club?-1:a->club>b->club?1:0;
}
/* v00.13.384 O(n) hashed proof for the normal layout (fixtures strictly
 * ordered by event id, ledger aligned row by row). Same reject conditions as
 * the sorted proof below: unique event ids on both sides and the same id set,
 * unique fixture keys, unique club/day (two appearances of one club on one
 * day included), and the per-row state rules. Returns 1/0, or -1 when the
 * layout is not the normal one or memory is short (the caller then runs the
 * sorted proof). Derived temporary tables only. */
static inline uint64_t ExpandedUniversal_Mix64(uint64_t h)
{
    h^=h>>33;h*=UINT64_C(0xFF51AFD7ED558CCD);h^=h>>33;
    h*=UINT64_C(0xC4CEB9FE1A85EC53);h^=h>>33;return h;
}
static inline uint64_t ExpandedUniversal_KeyHash(ExpandedFixtureKey k)
{
    uint64_t h=ExpandedUniversal_Mix64(((uint64_t)k.edition.competition.world<<32)^k.edition.competition.stable_competition);
    h=ExpandedUniversal_Mix64(h^((uint64_t)(uint32_t)k.edition.start_day<<16)^k.edition.sequence);
    h=ExpandedUniversal_Mix64(h^((uint64_t)k.stage<<32)^k.tie);
    return ExpandedUniversal_Mix64(h^((uint64_t)k.leg<<16)^k.replay);
}
static inline int ExpandedUniversal_ValidateHashed(ExpandedUniversalRegistry *r)
{
    const uint32_t n=r->fixture_count;
    uint32_t cap=1u,i,mask,dmask,dcap;
    uint32_t *ev=NULL,*key=NULL,*day=NULL;
    int ok=0;
    for(i=1u;i<n;++i)if(r->fixtures[i-1u].event_id>=r->fixtures[i].event_id)return -1;
    for(i=0u;i<n;++i)if(!ExpandedFixtureKey_Equal(r->fixtures[i].key,r->ledger.entries[i].key))return -1;
    while(cap<2u*n && cap<(1u<<30))cap<<=1;
    if(cap<2u*n)return -1;
    dcap=cap<(1u<<30)?cap<<1:0u;
    if(!dcap)return -1;
    mask=cap-1u;dmask=dcap-1u;
    ev=(uint32_t *)calloc(cap,sizeof *ev);
    key=(uint32_t *)calloc(cap,sizeof *key);
    day=(uint32_t *)calloc(dcap,sizeof *day);
    if(!ev || !key || !day){free(ev);free(key);free(day);return -1;}
    for(i=0;i<n;++i) {   /* event ids: unique */
        const uint64_t id=r->scheduler.events[i].id;
        uint32_t s=(uint32_t)ExpandedUniversal_Mix64(id)&mask;
        while(ev[s]) {
            if(r->scheduler.events[ev[s]-1u].id==id)goto done;
            s=(s+1u)&mask;
        }
        ev[s]=i+1u;
    }
    for(i=0;i<n;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        const ExpandedFixtureLedgerEntry *claim=&r->ledger.entries[i];
        const ExpandedScheduledEvent *e=NULL;
        uint32_t s,side;
        if(!ExpandedUniversal_FixtureValid(f) ||
           f->key.edition.competition.world!=r->world || !f->event_id)goto done;
        s=(uint32_t)ExpandedUniversal_Mix64(f->event_id)&mask;   /* same id set */
        while(ev[s]) {
            if(r->scheduler.events[ev[s]-1u].id==f->event_id){e=&r->scheduler.events[ev[s]-1u];break;}
            s=(s+1u)&mask;
        }
        if(!e)goto done;
        s=(uint32_t)ExpandedUniversal_KeyHash(f->key)&mask;      /* unique fixture key */
        while(key[s]) {
            if(ExpandedUniversal_KeyCompareValue(r->fixtures[key[s]-1u].key,f->key)==0)goto done;
            s=(s+1u)&mask;
        }
        key[s]=i+1u;
        for(side=0u;side<2u;++side) {                            /* unique club/day */
            const ExpandedClubKey c=side?f->away:f->home;
            const uint64_t h=ExpandedUniversal_Mix64(((uint64_t)(uint32_t)f->day_index<<32)^
                ((uint64_t)c.world<<24)^((uint64_t)c.kind<<16)^ExpandedUniversal_Mix64(c.stable_club));
            uint32_t t=(uint32_t)h&dmask;
            while(day[t]) {
                const uint32_t o=day[t]-1u;
                const ExpandedUniversalFixture *g=&r->fixtures[o>>1];
                const ExpandedClubKey oc=(o&1u)?g->away:g->home;
                if(g->day_index==f->day_index && oc.world==c.world && oc.kind==c.kind &&
                   oc.stable_club==c.stable_club)goto done;
                t=(t+1u)&dmask;
            }
            day[t]=(i<<1|side)+1u;
        }
        if(e->kind!=EXP_EVENT_FIXTURE || e->day_index!=f->day_index ||
           (claim->state==EXP_FIXTURE_PLAYED &&
             e->state!=EXP_EVENT_COMPLETE) ||
           (claim->state!=EXP_FIXTURE_PLAYED &&
             e->state!=EXP_EVENT_PENDING && e->state!=EXP_EVENT_HELD) ||
           (e->state==EXP_EVENT_HELD &&
             claim->state!=EXP_FIXTURE_SCHEDULED) ||
           (claim->state!=EXP_FIXTURE_SCHEDULED &&
            claim->state!=EXP_FIXTURE_CLAIMED &&
            claim->state!=EXP_FIXTURE_PLAYED) ||
           (claim->state==EXP_FIXTURE_SCHEDULED &&
            e->state!=EXP_EVENT_HELD &&
            f->day_index<r->scheduler.clock.day_index))goto done;
    }
    ok=1;
done:
    free(ev);free(key);free(day);
    return ok;
}
/* Read-only O(n log n) full validation: identical reject conditions as
 * the original nested scans, without quadratic START/CAR cost. */
static inline int ExpandedUniversal_ValidateRestore(ExpandedUniversalRegistry *r)
{
    uint32_t i,n;
    ExpandedUniversalIdIndex *fixturesById=NULL,*eventsById=NULL;
    ExpandedUniversalKeyIndex *fixturesByKey=NULL,*claimsByKey=NULL;
    ExpandedUniversalDayIndex *days=NULL;
    int ok=0,paired=1,ordered=1;
    if(!r || r->world >= (uint16_t)WORLD_COUNT || !r->fixtures ||
       r->fixture_count > r->fixture_capacity ||
       !r->ledger.entries || r->ledger.count!=r->fixture_count ||
       !ExpandedEventScheduler_ValidateRestore(&r->scheduler) ||
       r->scheduler.count!=r->fixture_count)return 0;
    n=r->fixture_count;
    if(!n)return 1;
    if(n>UINT32_MAX/2u)return 0;
    {   const int fast=getenv("SWOS_REGISTRY_SORTED_PROOF")?-1:ExpandedUniversal_ValidateHashed(r);
        if(fast>=0)return fast;
    }
#if SIZE_MAX < UINT64_MAX
    if((size_t)n>SIZE_MAX/sizeof *fixturesById ||
       (size_t)n>SIZE_MAX/sizeof *eventsById ||
       (size_t)n>SIZE_MAX/sizeof *fixturesByKey ||
       (size_t)n>SIZE_MAX/sizeof *claimsByKey ||
       (size_t)(n*2u)>SIZE_MAX/sizeof *days)return 0;
#endif
    /* Prove actual ordering and row pairing, not merely the cached flag.
     * A bijective aligned ledger needs only the fixture key uniqueness
     * sort; old/unpaired callers keep the complete general proof. */
    for(i=0u;i<n;++i) {
        if(!ExpandedFixtureKey_Equal(r->fixtures[i].key,r->ledger.entries[i].key))
            paired=0;
        if(i && r->fixtures[i-1u].event_id>=r->fixtures[i].event_id)
            ordered=0;
    }
    if(!ordered)
        fixturesById=(ExpandedUniversalIdIndex *)malloc((size_t)n*sizeof *fixturesById);
    eventsById=(ExpandedUniversalIdIndex *)malloc((size_t)n*sizeof *eventsById);
    fixturesByKey=(ExpandedUniversalKeyIndex *)malloc((size_t)n*sizeof *fixturesByKey);
    if(!paired)
        claimsByKey=(ExpandedUniversalKeyIndex *)malloc((size_t)n*sizeof *claimsByKey);
    days=(ExpandedUniversalDayIndex *)malloc((size_t)(2u*n)*sizeof *days);
    if((!ordered && !fixturesById) || !eventsById || !fixturesByKey ||
       (!paired && !claimsByKey) || !days)goto done;
    for(i=0;i<n;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        if(!ExpandedUniversal_FixtureValid(f) ||
           f->key.edition.competition.world!=r->world)goto done;
        if(!ordered)fixturesById[i]=(ExpandedUniversalIdIndex){f->event_id,i};
        eventsById[i]=(ExpandedUniversalIdIndex){r->scheduler.events[i].id,i};
        fixturesByKey[i]=(ExpandedUniversalKeyIndex){f->key,i};
        if(!paired)claimsByKey[i]=(ExpandedUniversalKeyIndex){r->ledger.entries[i].key,i};
        days[2u*i]=(ExpandedUniversalDayIndex){
            f->day_index,f->home.world,f->home.kind,f->home.stable_club};
        days[2u*i+1u]=(ExpandedUniversalDayIndex){
            f->day_index,f->away.world,f->away.kind,f->away.stable_club};
    }
    if(!ordered)qsort(fixturesById,n,sizeof *fixturesById,ExpandedUniversal_IdCompare);
    qsort(eventsById,n,sizeof *eventsById,ExpandedUniversal_IdCompare);
    qsort(fixturesByKey,n,sizeof *fixturesByKey,ExpandedUniversal_KeyCompare);
    if(!paired)qsort(claimsByKey,n,sizeof *claimsByKey,ExpandedUniversal_KeyCompare);
    qsort(days,2u*n,sizeof *days,ExpandedUniversal_DayCompare);
    for(i=0;i<n;++i) {
        const uint32_t pos=ordered?i:fixturesById[i].pos;
        const ExpandedUniversalFixture *f=&r->fixtures[pos];
        const ExpandedScheduledEvent *e=
            &r->scheduler.events[eventsById[i].pos];
        const ExpandedFixtureLedgerEntry *claim=NULL;
        if(!f->event_id || f->event_id!=e->id ||
           (!paired && ExpandedUniversal_KeyCompareValue(
               fixturesByKey[i].key,claimsByKey[i].key)!=0) ||
           (i && ((!ordered && fixturesById[i-1u].id==fixturesById[i].id) ||
                  eventsById[i-1u].id==eventsById[i].id ||
                  ExpandedUniversal_KeyCompareValue(
                      fixturesByKey[i-1u].key,fixturesByKey[i].key)==0 ||
                  (!paired && ExpandedUniversal_KeyCompareValue(
                      claimsByKey[i-1u].key,claimsByKey[i].key)==0))))goto done;
        /* Alignment was proved for every row above. For legacy unpaired
         * buffers retrieve ledger by the exact canonical fixture key. */
        if(paired)claim=&r->ledger.entries[pos];
        else {
            uint32_t lo=0u,hi=n;
            while(lo<hi) {
                const uint32_t mid=lo+(hi-lo)/2u;
                if(ExpandedUniversal_KeyCompareValue(
                    claimsByKey[mid].key,f->key)<0)lo=mid+1u;
                else hi=mid;
            }
            if(lo>=n || ExpandedUniversal_KeyCompareValue(
                claimsByKey[lo].key,f->key)!=0)goto done;
            claim=&r->ledger.entries[claimsByKey[lo].pos];
        }
        if(e->kind!=EXP_EVENT_FIXTURE || e->day_index!=f->day_index ||
           (claim->state==EXP_FIXTURE_PLAYED &&
             e->state!=EXP_EVENT_COMPLETE) ||
           (claim->state!=EXP_FIXTURE_PLAYED &&
             e->state!=EXP_EVENT_PENDING && e->state!=EXP_EVENT_HELD) ||
           (e->state==EXP_EVENT_HELD &&
             claim->state!=EXP_FIXTURE_SCHEDULED) ||
           (claim->state!=EXP_FIXTURE_SCHEDULED &&
            claim->state!=EXP_FIXTURE_CLAIMED &&
            claim->state!=EXP_FIXTURE_PLAYED) ||
           (claim->state==EXP_FIXTURE_SCHEDULED &&
            e->state!=EXP_EVENT_HELD &&
            f->day_index<r->scheduler.clock.day_index))goto done;
    }
    for(i=1;i<n*2u;++i)
        if(ExpandedUniversal_DayCompare(&days[i-1u],&days[i])==0)
            goto done; /* including two appearances by same club/day */
    ok=1;
done:
    free(fixturesById);free(eventsById);
    free(fixturesByKey);free(claimsByKey);free(days);
    return ok;
}
/* A genuine durable transaction is REQUIRED at the adapters before wiring
 * this into a live menu. A crash after OG but before CAR must retain CLAIMED
 * and require recovery, not silently simulate the same fixture again. */
static inline ExpandedUniversalResult ExpandedUniversal_RunDue(
    ExpandedUniversalRegistry *r, int32_t target_day,
    const ExpandedUniversalOps *ops)
{
    const ExpandedUniversalFixture *f=0;
    const ExpandedScheduledEvent *e=0;
    ExpandedUniversalCompletion proposed;
    ExpandedEventResult next;
    ExpandedFixtureLedgerEntry *claim;
    ExpandedUniversalResult ready;
    if(!ops || !ops->save_claim || !ops->run_match ||
       !ops->save_completion || !r)return EXP_UNIVERSAL_INVALID;
    ready=ExpandedUniversal_Peek(r,target_day,&f);
    if(ready!=EXP_UNIVERSAL_DUE)return ready;
    next=ExpandedEventScheduler_Next(&r->scheduler,f->day_index,&e);
    if(next!=EXP_EVENT_DUE || !e || e->id!=f->event_id) {
        r->recovery_required=1u;
        return EXP_UNIVERSAL_RECOVERY;
    }
    claim=ExpandedUniversal_EntryFor(r,f);
    if(!claim || claim->state!=EXP_FIXTURE_SCHEDULED) {
        r->recovery_required=1u;
        return EXP_UNIVERSAL_RECOVERY;
    }
    claim->state=EXP_FIXTURE_CLAIMED;
    /* Pre-claim CAR checkpoint: crash/restart never treats uncertain match
     * as SCHEDULED. The caller must not invoke OG before this succeeds. */
    if(!ops->save_claim(ops->user,r,f)) {
        r->recovery_required=1u;
        return EXP_UNIVERSAL_RECOVERY;
    }
    proposed.played=*claim;
    {
        ExpandedUniversalMatchWitness witness={0};
        if(!ops->run_match(ops->user,f,&witness) || !witness.valid ||
           !ExpandedFixtureKey_Equal(witness.key,f->key) ||
           !ExpandedClubKey_Equal(witness.home,f->home) ||
           !ExpandedClubKey_Equal(witness.away,f->away) ||
           witness.day_index!=f->day_index) {
            /* Clean manual abort: back to the state BEFORE the match (OG). */
            if(!witness.valid && ops->abandoned && ops->save_release &&
               ops->abandoned(ops->user)) {
                claim->state=EXP_FIXTURE_SCHEDULED;
                if(!ops->save_release(ops->user,r,f)) {
                    claim->state=EXP_FIXTURE_CLAIMED;
                    r->recovery_required=1u;
                    return EXP_UNIVERSAL_RECOVERY;
                }
                return EXP_UNIVERSAL_BLOCKED;
            }
            /* OG may already have changed its RNG and match state:
             * never release and retry the same fixture automatically. */
            r->recovery_required=1u;
            return EXP_UNIVERSAL_RECOVERY;
        }
        proposed.witness=witness;
        proposed.played.score=witness.score;
    }
    proposed.played.state=EXP_FIXTURE_PLAYED;
    proposed.completed=*e;
    proposed.completed.state=EXP_EVENT_COMPLETE;
    /* The save writer must atomically persist the PROPOSED changes plus
     * OG outcome, RNG, club standings and the rest of the world. */
    if(!ops->save_completion(ops->user,r,f,&proposed)) {
        r->recovery_required=1u;
        return EXP_UNIVERSAL_RECOVERY;
    }
    if(claim->state!=EXP_FIXTURE_CLAIMED) {
        r->recovery_required=1u;
        return EXP_UNIVERSAL_RECOVERY;
    }
    claim->score=proposed.played.score;
    claim->state=EXP_FIXTURE_PLAYED;
    if(ExpandedEventScheduler_Complete(&r->scheduler,f->event_id)!=EXP_EVENT_OK) {
        r->recovery_required=1u;
        return EXP_UNIVERSAL_RECOVERY;
    }
    return EXP_UNIVERSAL_OK;
}
#endif /* EXPANDED_UNIVERSAL_FIXTURE_REGISTRY_H */
