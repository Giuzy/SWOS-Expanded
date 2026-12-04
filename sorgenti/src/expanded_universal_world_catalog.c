/* World 2026/27 catalogue: one general source adapter for ALL native countries.
 * It never advances the world or runs/simulates a match. The old OG pairing
 * table and phase keys are read once and copied with explicit provenance.
 * Missing/ambiguous matches are reported, not fabricated or silently dated.
 */
#ifdef SWOS_SDL_BUILD
#include "expanded_universal_world_catalog.h"
#include "world.h"
#include "expanded_universal_pairings.h"
#include "expanded_universal_json_leagues.h"
#include "expanded_universal_date_planner.h"
#include "expanded_international_windows.h"
#include "expanded_ce_shared_pool_data.h"
#include "expanded_ce_start_history.h"
#include "expanded_ce_admin.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include "world_manifest.h"


typedef struct CatalogClub {
    TeamFileEx *roster;              /* stable across shared TEAM file loads */
    ExpandedClubKey key;
    uint8_t country, division;
} CatalogClub;
/* Derived, read-only index after Seal. The catalog array remains in its
 * original order for RosterAt, CAR and OG import. */
typedef struct CatalogRosterIndex {
    ExpandedClubKey key;
    uint32_t slot;
} CatalogRosterIndex;
typedef struct CatalogLeague {
    uint8_t country, comp_id, division, begin, end, legs;
    uint16_t expected_clubs;
    ExpandedUniversalJsonLeague rule; /* incl. CE calendar (v280) */
} CatalogLeague;
typedef struct CatalogDayClub {
    int32_t day;
    uint32_t club;
    uint8_t kind;                    /* club or national: a national's stable id (<= 0x10000) can equal a country-0 club's */
    uint32_t fixture_index;
} CatalogDayClub;

static struct {
    CatalogClub *clubs;
    CatalogRosterIndex *roster_index;
    uint32_t *dup;uint32_t dupcap;   /* duplicate-key hash (open addressing, club index + 1; 0 empty) */
    CatalogLeague *leagues;
    ExpandedUniversalCatalogFixture *fixtures;
    uint32_t nclubs,cclubs,nleagues,cleagues,nfixtures,cfixtures;
    ExpandedUniversalCatalogAudit audit;
    int32_t start_day;
    uint8_t active;
    uint8_t native_raw_seen[65536];
} s_catalog;

static int cat_grow(void **array,uint32_t *cap,uint32_t need,size_t size)
{
    uint32_t next;
    void *tmp;
    if(need<=*cap)return 1;
    next=*cap?*cap:64u;
    while(next<need) {
        if(next>UINT32_MAX/2u)return 0;
        next*=2u;
    }
#if SIZE_MAX < UINT64_MAX
    /* On 64-bit sizeof(next) <= 4, so this is always false and GCC
     * -Wtype-limits rejects it under the strict standalone runner. */
    if((size_t)next>SIZE_MAX/size)return 0;
#endif
    tmp=realloc(*array,(size_t)next*size);
    if(!tmp)return 0;
    *array=tmp;*cap=next;
    return 1;
}
static void cat_raw_index_free(void);
/* Duplicate check in O(1) (capacity plan phase 1): AddClub used to compare the new key with every club added
 * before it (quadratic: ~50 M compares at 10,000 clubs). Open addressing over the key; same Equal predicate. */
static uint32_t cat_key_hash(ExpandedClubKey k)
{
    uint32_t h=k.stable_club*2654435761u;
    h^=(uint32_t)k.world*40503u;h^=(uint32_t)k.kind*2246822519u;
    return h^(h>>15);
}
static int cat_dup_rebuild(uint32_t want)
{
    uint32_t cap=1024u,i,h;
    uint32_t *t;
    while(cap<want*2u){if(cap>UINT32_MAX/2u)return 0;cap*=2u;}
    t=(uint32_t *)calloc(cap,sizeof *t);
    if(!t)return 0;
    for(i=0;i<s_catalog.nclubs;++i) {
        h=cat_key_hash(s_catalog.clubs[i].key)&(cap-1u);
        while(t[h])h=(h+1u)&(cap-1u);
        t[h]=i+1u;
    }
    free(s_catalog.dup);s_catalog.dup=t;s_catalog.dupcap=cap;
    return 1;
}
static int cat_dup_has(ExpandedClubKey key)
{
    uint32_t h=cat_key_hash(key)&(s_catalog.dupcap-1u);
    while(s_catalog.dup[h]) {
        if(ExpandedClubKey_Equal(s_catalog.clubs[s_catalog.dup[h]-1u].key,key))return 1;
        h=(h+1u)&(s_catalog.dupcap-1u);
    }
    return 0;
}
void ExpandedUniversalCatalog_Reset(void)
{
    uint32_t i;
    cat_raw_index_free();   /* v00.13.376 */
    for(i=0;i<s_catalog.nclubs;++i)free(s_catalog.clubs[i].roster);
    free(s_catalog.roster_index);
    free(s_catalog.dup);
    free(s_catalog.clubs);
    free(s_catalog.leagues);
    free(s_catalog.fixtures);
    memset(&s_catalog,0,sizeof s_catalog);
    ExpandedUniversalJsonLeagues_Reset();
}
int ExpandedUniversalCatalog_Begin(void)
{
    ExpandedWorldDate july;
    ExpandedUniversalCatalog_Reset();
    if(World_Current()!=WORLD_2627)return 1; /* legacy 9697 unchanged */
    july=(ExpandedWorldDate){World_FirstYear(),7u,1u};
    if(!ExpandedWorld_DateToIndex(july,&s_catalog.start_day))return 0;
    s_catalog.active=1u;
    if(!ExpandedUniversalJsonLeagues_Load())
        ++s_catalog.audit.json_rule_failures;
    return 1;
}
static int cat_key(const TeamFileEx *team,ExpandedClubKey *out)
{
    uint8_t file,country,ordinal;
    uint16_t slot,packed;
    if(!team || !out || World_Current()!=WORLD_2627)return 0;
    file=team->team.countryNumber;ordinal=team->team.teamOrdinal;
    /* v00.13.355: OG national teams (region files 80..85) are NATIONAL
     * participants of their real OG team number (expanded_competition_identity) */
    if(file>=80u && file<=85u) {
        *out=ExpandedNationalKey((uint16_t)WORLD_2627,(uint16_t)(((uint16_t)file<<8)|ordinal));
        return ExpandedClubKey_Valid(*out);
    }
    country=World_FileCountry(file);
    slot=World_Slot(file,ordinal);
    packed=(uint16_t)(((uint16_t)file<<8)|ordinal);
    if(slot>=WORLD_CE_SLOTS || World_SlotTeam(country,slot)!=packed)return 0;   /* (phase 2: the CE key holds 65535 slots, the OG tables 512) */
    out->world=(uint16_t)WORLD_2627;
    out->stable_club=((uint32_t)country<<16)|(uint32_t)(slot+1u);
    return ExpandedClubKey_Valid(*out);
}
int ExpandedUniversalCatalog_KeyOf(const TeamFileEx *team,ExpandedClubKey *out)
{
    return cat_key(team,out);
}
int ExpandedUniversalCatalog_AddClub(const TeamFileEx *team)
{
    ExpandedClubKey key={0};
    TeamFileEx *copy;
    CatalogClub *dst;
    if(!s_catalog.active)return World_Current()!=WORLD_2627;
    if(s_catalog.audit.sealed || !cat_key(team,&key))goto reject;
    /* capacity plan phase 3: a record that is only an ALIAS of the same club in its real country is not a second
     * club (one identity, one roster, one sporting state): accepted as "present", never added twice. */
    if(key.kind==EXP_PARTICIPANT_CLUB && WorldManifest_AliasOf(key.stable_club))return 1;
    if(!s_catalog.dup || (s_catalog.nclubs+1u)*2u>s_catalog.dupcap)
        if(!cat_dup_rebuild(s_catalog.nclubs+1u))goto reject;
    if(cat_dup_has(key))goto reject;
    if(!cat_grow((void **)&s_catalog.clubs,&s_catalog.cclubs,
                 s_catalog.nclubs+1u,sizeof *s_catalog.clubs))goto reject;
    copy=(TeamFileEx *)malloc(sizeof *copy);
    if(!copy)goto reject;
    memcpy(copy,team,sizeof *copy);
    /* v342 (27/11/2026, VERIFIED crash 0xCC31): an OG team name holds 16 characters +
     * its terminator (teamName[17]). A 17-character name (shared-pool clubs such as
     * MELBOURNE KNIGHTS) had no terminator and ran into writesZeroHere, which the
     * game uses as a counter: the OG league table then read a non-text byte. */
    copy->team.teamName[sizeof copy->team.teamName-1u]=0;
    dst=&s_catalog.clubs[s_catalog.nclubs++];
    dst->roster=copy;dst->key=key;
    {   /* index the new key (the table was sized above for nclubs+1) */
        uint32_t h=cat_key_hash(key)&(s_catalog.dupcap-1u);
        while(s_catalog.dup[h])h=(h+1u)&(s_catalog.dupcap-1u);
        s_catalog.dup[h]=s_catalog.nclubs;
    }
    dst->country=World_FileCountry(team->team.countryNumber);
    dst->division=team->team.league;
    if(ExpandedClubKey_IsNational(key)){dst->country=0xffu;dst->division=0xffu;} /* never a league member */
    s_catalog.audit.clubs=s_catalog.nclubs;
    return 1;
reject:
    ++s_catalog.audit.failed_clubs;
    return 0;
}
/* Fase 2: clubs of (country, division) as loaded from TEAM (state at
 * career START / CONTINUE), sorted by stable key. */
uint32_t ExpandedUniversalCatalog_DivisionClubs(uint8_t country,uint8_t division,
                                                ExpandedClubKey *out,uint32_t cap)
{
    uint32_t i,n=0u;
    if(!s_catalog.active || !out)return 0u;
    for(i=0;i<s_catalog.nclubs;++i)
        if(s_catalog.clubs[i].country==country &&
           s_catalog.clubs[i].division==division) {
            uint32_t j;
            if(n>=cap)return 0u;
            j=n++;
            while(j>0u && out[j-1u].stable_club>s_catalog.clubs[i].key.stable_club) {
                out[j]=out[j-1u];--j;
            }
            out[j]=s_catalog.clubs[i].key;
        }
    return n;
}
uint32_t ExpandedUniversalCatalog_RosterCount(void)
{
    return s_catalog.active?s_catalog.nclubs:0u;
}
const TeamFileEx *ExpandedUniversalCatalog_RosterAt(uint32_t i)
{
    return s_catalog.active && i<s_catalog.nclubs?
        s_catalog.clubs[i].roster:NULL;
}
static int cat_roster_index_cmp(const void *aa,const void *bb)
{
    const CatalogRosterIndex *a=(const CatalogRosterIndex *)aa;
    const CatalogRosterIndex *b=(const CatalogRosterIndex *)bb;
    if(a->key.world!=b->key.world)return a->key.world<b->key.world?-1:1;
    if(a->key.kind!=b->key.kind)return a->key.kind<b->key.kind?-1:1;
    if(a->key.stable_club!=b->key.stable_club)
        return a->key.stable_club<b->key.stable_club?-1:1;
    return 0;
}
static void cat_build_roster_index(void)
{
    uint32_t i;
    CatalogRosterIndex *index;
    if(!s_catalog.nclubs)return;
#if SIZE_MAX < UINT64_MAX
    if((size_t)s_catalog.nclubs>SIZE_MAX/sizeof *index)return;
#endif
    index=(CatalogRosterIndex *)malloc((size_t)s_catalog.nclubs*sizeof *index);
    if(!index) {
        fprintf(stderr,"[universal-catalog] ROSTER_INDEX allocation_failed=1 original_lookup=1\n");
        return;
    }
    for(i=0u;i<s_catalog.nclubs;++i) {
        index[i].key=s_catalog.clubs[i].key;
        index[i].slot=i;
    }
    qsort(index,s_catalog.nclubs,sizeof *index,cat_roster_index_cmp);
    s_catalog.roster_index=index;
    fprintf(stderr,"[universal-catalog] ROSTER_INDEX entries=%lu bytes=%llu\n",
        (unsigned long)s_catalog.nclubs,
        (unsigned long long)((size_t)s_catalog.nclubs*sizeof *index));
}
TeamFileEx *ExpandedUniversalCatalog_Roster(ExpandedClubKey key)
{
    uint32_t i;
    if(!s_catalog.active || !ExpandedClubKey_Valid(key))return NULL;
    if(key.kind==EXP_PARTICIPANT_CLUB) {            /* an alias key answers with the real club (phase 3) */
        const uint32_t to=WorldManifest_AliasOf(key.stable_club);
        if(to)key.stable_club=to;
    }
    if(s_catalog.audit.sealed && s_catalog.roster_index) {
        CatalogRosterIndex query={0};
        const CatalogRosterIndex *found;
        query.key=key;
        found=(const CatalogRosterIndex *)bsearch(&query,s_catalog.roster_index,
            s_catalog.nclubs,sizeof *s_catalog.roster_index,cat_roster_index_cmp);
        return found?s_catalog.clubs[found->slot].roster:NULL;
    }
    if(s_catalog.dup && s_catalog.dupcap) {     /* not sealed yet: the duplicate hash holds every club (O(1), no scan) */
        uint32_t h=cat_key_hash(key)&(s_catalog.dupcap-1u);
        while(s_catalog.dup[h]) {
            if(ExpandedClubKey_Equal(s_catalog.clubs[s_catalog.dup[h]-1u].key,key))
                return s_catalog.clubs[s_catalog.dup[h]-1u].roster;
            h=(h+1u)&(s_catalog.dupcap-1u);
        }
        return NULL;
    }
    for(i=0;i<s_catalog.nclubs;++i)
        if(ExpandedClubKey_Equal(s_catalog.clubs[i].key,key))
            return s_catalog.clubs[i].roster;
    return NULL;
}
int ExpandedUniversalCatalog_AddLeague(uint8_t country,uint8_t native_comp_id,
                                       uint8_t division,uint8_t begin_phase,
                                       uint8_t end_phase,uint8_t legs)
{
    uint32_t i;
    CatalogLeague *dst;
    ExpandedUniversalJsonLeague rule={0};
    if(!s_catalog.active)return World_Current()!=WORLD_2627;
    if(s_catalog.audit.sealed || division>=16u ||
       !ExpandedUniversalJsonLeagues_Find(
           country,native_comp_id,division,&rule)) {
        ++s_catalog.audit.json_rule_failures;return 0;
    }
    for(i=0;i<s_catalog.nleagues;++i)
        if(s_catalog.leagues[i].country==country &&
           s_catalog.leagues[i].division==division &&
           s_catalog.leagues[i].comp_id==native_comp_id)return 0;
    if(begin_phase!=rule.begin_phase || end_phase!=rule.end_phase ||
       legs!=rule.meetings) {
        ++s_catalog.audit.native_rule_mismatches;
        fprintf(stderr,"[universal-json] NATIVE_RULE_DIFF "
            "country=%u comp=%u division=%u source=JSON_USED\n",
            (unsigned)country,(unsigned)native_comp_id,(unsigned)division);
    }
    if(!cat_grow((void **)&s_catalog.leagues,&s_catalog.cleagues,
                 s_catalog.nleagues+1u,sizeof *s_catalog.leagues))return 0;
    dst=&s_catalog.leagues[s_catalog.nleagues++];
    *dst=(CatalogLeague){country,native_comp_id,division,
         rule.begin_phase,rule.end_phase,rule.meetings,rule.declared_clubs,
         rule};
    s_catalog.audit.league_definitions=s_catalog.nleagues;
    return 1;
}
int ExpandedUniversalCatalog_AddCup(uint8_t country,uint8_t native_comp_id,
                                    uint8_t native_type)
{
    (void)country;(void)native_comp_id;
    if(!s_catalog.active)return World_Current()!=WORLD_2627;
    if(s_catalog.audit.sealed || (native_type!=1u && native_type!=2u))return 0;
    ++s_catalog.audit.cup_definitions;
    /* Entrants/KO brackets must be certified before becoming fixtures. */
    ++s_catalog.audit.missing_cup_fixtures;
    return 1;
}
static int cat_fixture(const ExpandedUniversalFixture *f)
{
    ExpandedUniversalCatalogFixture *dst;
    if(!cat_grow((void **)&s_catalog.fixtures,&s_catalog.cfixtures,
                 s_catalog.nfixtures+1u,sizeof *s_catalog.fixtures))return 0;
    dst=&s_catalog.fixtures[s_catalog.nfixtures++];
    memset(dst,0,sizeof *dst);
    dst->fixture=*f;
    /* v280: no OG phase is involved in the date any more. */
    dst->native_phase=0xffu;
    dst->date_provenance=EXP_CATALOG_DATE_CE_PLANNER;
    dst->past_at_start=f->day_index<s_catalog.start_day;
    if(dst->past_at_start)++s_catalog.audit.prestart_unresolved;
    else ++s_catalog.audit.future_fixtures;
    return 1;
}
/* Stable JSON club order, independent from TEAM insertion and OG seed. */
static int cat_club_cmp(const void *aa,const void *bb)
{
    const CatalogClub *a=*(CatalogClub *const *)aa;
    const CatalogClub *b=*(CatalogClub *const *)bb;
    return a->key.stable_club<b->key.stable_club?-1:
           a->key.stable_club>b->key.stable_club?1:0;
}
typedef struct CatalogPairPlan {
    const CatalogLeague *league;
    CatalogClub **clubs;
    uint32_t rounds,total_rounds;
    int32_t first_day;
    const int32_t *round_days; /* CE planner output, one civil day/round */
    const uint8_t *return_map; /* v00.13.354 ASYMMETRIC: odd cycle round -> position */
} CatalogPairPlan;
static int cat_pair_emit(void *user,uint32_t cycle,uint32_t round,
                         uint32_t serial,uint32_t home,uint32_t away)
{
    const CatalogPairPlan *p=(const CatalogPairPlan *)user;
    const CatalogLeague *l=p->league;
    const uint32_t round_id=cycle*p->rounds+
        ((p->return_map && (cycle&1u) && cycle<l->legs && round<p->rounds)?p->return_map[round]:round);
    ExpandedUniversalFixture f={0};
    int32_t day=0;
    if(home>=l->expected_clubs || away>=l->expected_clubs ||
       round_id>=p->total_rounds || serial>=(1u<<17))return 0;
    day=p->round_days[round_id];
    f.home=p->clubs[home]->key;f.away=p->clubs[away]->key;
    f.day_index=day;f.country=l->country;f.slot=l->division;
    f.competition_type=0u;
    f.key.edition.competition.world=(uint16_t)WORLD_2627;
    f.key.edition.competition.stable_competition=
        ((uint32_t)(l->country+1u)<<24)|
        ((uint32_t)l->comp_id<<16)|
        ((uint32_t)(l->division+1u)<<8)|1u;
    f.key.edition.start_day=p->first_day;
    f.key.edition.sequence=0u;
    f.key.stage=1u;
    f.key.tie=serial+1u;
    f.key.leg=(uint16_t)cycle;
    f.event_id=((uint64_t)WORLD_2627<<60)|
        ((uint64_t)World_FirstYear()<<44)|
        ((uint64_t)l->country<<36)|
        ((uint64_t)l->comp_id<<28)|
        ((uint64_t)l->division<<20)|
        ((uint64_t)cycle<<17)|
        ((uint64_t)serial+1u);
    return ExpandedUniversal_FixtureValid(&f) && cat_fixture(&f);
}
/* JSON MM-DD in the edition: first occurrence on/after 'from' (a break may
 * straddle New Year). Returns 0 on an invalid calendar day. */
static int cat_month_day_on_or_after(uint16_t year,uint8_t month,uint8_t day,
                                     int32_t from,int32_t *out)
{
    uint32_t k;
    for(k=0;k<3u;++k) {
        ExpandedWorldDate d={(uint16_t)(year+k),month,day};
        int32_t idx=0;
        if(month==2u && day==29u &&
           !ExpandedWorld_DateToIndex(d,&idx))d.day=28u; /* leap safety */
        if(!ExpandedWorld_DateToIndex(d,&idx))return 0;
        if(idx>=from) { *out=idx; return 1; }
    }
    return 0;
}
/* v00.13.354: breaks of the last planned league (read by its day profile) */
static ExpandedDatePlanBreak s_cat_breaks[EXP_DATE_PLAN_MAX_BREAKS];
static uint32_t s_cat_nbreaks;
static int32_t s_cat_last_day;
/* Data-driven civil dates for every round: window, weekdays, rest, breaks
 * all from league_calendar.json. OG native phases are NOT consulted. */
static int cat_plan_league_days(const CatalogLeague *l,uint32_t rounds,
                                int32_t *days,int32_t *first_day)
{
    const ExpandedUniversalJsonLeague *r=&l->rule;
    const uint16_t year=World_FirstYear();
    ExpandedDatePlanPolicy policy;
    ExpandedWorldDate first,last;
    uint32_t i;
    int reason=0;
    memset(&policy,0,sizeof policy);
    if(!r->has_calendar) {
        fprintf(stderr,"[universal-dates] NO_CALENDAR country=%u comp=%u "
            "division=%u source=league_calendar.json fail-closed=1 "
            "og-phase-fallback=0\n",(unsigned)l->country,
            (unsigned)l->comp_id,(unsigned)l->division);
        return 0;
    }
    first=(ExpandedWorldDate){year,r->first_month,r->first_day};
    last=(ExpandedWorldDate){(uint16_t)(year+r->last_year_offset),
                             r->last_month,r->last_day};
    if(!ExpandedWorld_DateToIndex(first,&policy.first_day) ||
       !ExpandedWorld_DateToIndex(last,&policy.last_day) ||
       policy.last_day<policy.first_day)return 0;
    policy.match_weekdays=r->match_weekdays;
    policy.extra_weekdays=r->extra_weekdays;
    policy.min_rest_days=r->min_rest_days;
    ExpCalResearch_SetTemplate(&r->cal.research,year,&policy);
    for(i=0;i<r->break_count && i<EXP_DATE_PLAN_MAX_BREAKS;++i) {
        const ExpandedUniversalJsonLeagueBreak *b=&r->breaks[i];
        ExpandedDatePlanBreak *dst=&policy.breaks[policy.break_count];
        if(b->season && b->season!=year)continue;   /* one edition only */
        if(!cat_month_day_on_or_after(year,b->from_month,b->from_day,
                                      policy.first_day,&dst->first_day) ||
           !cat_month_day_on_or_after(year,b->to_month,b->to_day,
                                      dst->first_day,&dst->last_day))
            return 0;
        ++policy.break_count;
    }
    {   /* v00.13.354 same routine as the CE: declared international windows,
         * games moved after a stop when the window gets too short */
        int32_t ext=0;
        reason=ExpIntl_PlanWithWindows(&policy,r->intl_breaks,rounds,days,&ext)?EXP_DATE_PLAN_OK:-1;
        s_cat_nbreaks=policy.break_count;
        memcpy(s_cat_breaks,policy.breaks,sizeof s_cat_breaks);
        if(reason==EXP_DATE_PLAN_OK && ext)
            fprintf(stderr,"[universal-dates] WINDOW_EXTENDED_AFTER_INTERNATIONAL_BREAK +%ld days league=%u/%u\n",
                    (long)ext,(unsigned)l->country,(unsigned)l->division);
    }
    if(reason!=EXP_DATE_PLAN_OK) {
        fprintf(stderr,"[universal-dates] PLAN_FAIL country=%u comp=%u "
            "division=%u rounds=%lu reason=%d window=%04u-%02u-%02u.."
            "%04u-%02u-%02u fail-closed=1 og-phase-fallback=0\n",
            (unsigned)l->country,(unsigned)l->comp_id,(unsigned)l->division,
            (unsigned long)rounds,reason,
            (unsigned)first.year,(unsigned)first.month,(unsigned)first.day,
            (unsigned)last.year,(unsigned)last.month,(unsigned)last.day);
        return 0;
    }
    *first_day=policy.first_day;
    s_cat_last_day=policy.last_day;
    return 1;
}
/* Construct one full edition from approved historical first-cycle
 * pairings. No old OG calendar/score generator is involved. */
static int cat_seed_league(const CatalogLeague *l,CatalogClub **clubs,uint32_t n,
    const ExpCeHistorySeed *s)
{
    ExpCeHistoryGame *plan=NULL;uint32_t *ret=NULL,*seen=NULL;
    uint32_t i,j,k=n-1u,half=n*k/2u,total=n*k,used=0;int ok=0;
    if(s->n!=n || l->legs!=2u || l->rule.extras.rounds || l->rule.break_count ||
       s->cutoff!=s_catalog.start_day || s->rounds!=2u*k)goto done;
    plan=(ExpCeHistoryGame *)calloc(total,sizeof *plan);
    ret=(uint32_t *)calloc(k,sizeof *ret);seen=(uint32_t *)calloc(k,sizeof *seen);
    if(!plan||!ret||!seen)goto done;
    for(i=0;i<s->ng;++i){
        ExpCeHistoryGame x=s->games[i];uint32_t h=0,a=0;
        for(j=0;j<n;++j){h|=clubs[j]->key.stable_club==x.home;a|=clubs[j]->key.stable_club==x.away;}
        if(!h||!a)goto done;
        if(x.round<=k){
            if(used>=half)goto done;
            for(j=0;j<used;++j)if((plan[j].home==x.home&&plan[j].away==x.away)||
               (plan[j].home==x.away&&plan[j].away==x.home)||
               (plan[j].round==x.round&&(plan[j].home==x.home||plan[j].home==x.away||
                 plan[j].away==x.home||plan[j].away==x.away)))goto done;
            plan[used++]=x;
        }
    }
    if(used!=half)goto done;
    for(i=0;i<k;++i){uint32_t count=0;
        for(j=0;j<half;++j)if(plan[j].round==i+1u)++count;
        if(count!=n/2u)goto done;}
    for(i=0;i<s->ng;++i){
        const ExpCeHistoryGame *x=&s->games[i];uint32_t a,b;
        if(x->round<=k)continue;
        for(j=0;j<half;++j)if(plan[j].home==x->away&&plan[j].away==x->home)break;
        if(j==half)goto done;
        a=x->round-k-1u;b=plan[j].round;
        if((ret[a]&&ret[a]!=b)||(seen[b-1u]&&seen[b-1u]!=a+1u))goto done;
        ret[a]=b;seen[b-1u]=a+1u;
    }
    for(i=0;i<k;++i)if(!ret[i]){
        for(j=0;j<k&&seen[j];++j){}
        if(j==k)goto done;
        ret[i]=j+1u;seen[j]=i+1u;
    }
    for(i=0;i<k;++i)for(j=0;j<half;++j)if(plan[j].round==ret[i]){
        ExpCeHistoryGame x={0};uint32_t q;
        x.round=k+i+1u;x.home=plan[j].away;x.away=plan[j].home;
        for(q=0;q<s->ng;++q)if(s->games[q].home==x.home&&s->games[q].away==x.away){
            if(s->games[q].round!=x.round)goto done;
            x=s->games[q];break;
        }
        if(used>=total)goto done;
        plan[used++]=x;
    }
    if(used!=total)goto done;
    for(i=0;i<total;++i)if(!plan[i].played){
        int32_t day=s->days[plan[i].round-1u];
        plan[i].day=day>=s->cutoff?day:INT32_MIN;
    }
    /* Use the ordinary/extra weekday and rest policy for outstanding
     * pre-cutoff recoveries. Do not import individual future dates. */
    for(i=0;i<total;++i)if(plan[i].day==INT32_MIN){
        int32_t day;int found=0;
        for(day=s->cutoff;day<=s->days[s->rounds-1u];++day){
            int wd=ExpandedWorld_Weekday(day),valid=1;
            if(wd<0||wd>6||!((l->rule.match_weekdays|l->rule.extra_weekdays)&(1u<<wd)))continue;
            for(j=0;j<total;++j)if(i!=j&&plan[j].day!=INT32_MIN&&
               (plan[i].home==plan[j].home||plan[i].home==plan[j].away||
                plan[i].away==plan[j].home||plan[i].away==plan[j].away)){
                int64_t delta=(int64_t)day-plan[j].day;
                if(delta<0)delta=-delta;
                if(delta==0||delta<(int64_t)l->rule.min_rest_days){valid=0;break;}
            }
            if(valid){plan[i].day=day;found=1;break;}
        }
        if(!found)goto done;
    }
    for(i=0;i<total;++i){
        const ExpCeHistoryGame *x=&plan[i];ExpandedUniversalFixture f={0};
        const uint32_t serial=i+1u;
        f.home=(ExpandedClubKey){WORLD_2627,x->home,EXP_PARTICIPANT_CLUB};
        f.away=(ExpandedClubKey){WORLD_2627,x->away,EXP_PARTICIPANT_CLUB};
        f.country=l->country;f.slot=l->division;f.competition_type=0;
        f.key.edition.competition.world=WORLD_2627;
        f.key.edition.competition.stable_competition=((uint32_t)(l->country+1u)<<24)|
            ((uint32_t)l->comp_id<<16)|((uint32_t)(l->division+1u)<<8)|1u;
        f.key.edition.start_day=s->start;f.key.stage=1u;
        f.key.tie=serial;f.key.leg=(uint16_t)(x->round>k);f.day_index=x->day;
        f.event_id=((uint64_t)WORLD_2627<<60)|((uint64_t)World_FirstYear()<<44)|
            ((uint64_t)l->country<<36)|((uint64_t)l->comp_id<<28)|
            ((uint64_t)l->division<<20)|((uint64_t)f.key.leg<<17)|serial;
        if(!ExpandedUniversal_FixtureValid(&f)||!cat_fixture(&f))goto done;
        s_catalog.fixtures[s_catalog.nfixtures-1u].seed_continuation=1u;
        if(x->played){
            ExpandedUniversalCatalogFixture *dst=&s_catalog.fixtures[s_catalog.nfixtures-1u];
            if(!dst->past_at_start)goto done;
            dst->historical_verified=1u;
            dst->historical_score=(ExpandedFixtureScore){x->hg,x->ag,0,0,EXP_CE_SCORE_START_HISTORY};
            --s_catalog.audit.prestart_unresolved;++s_catalog.audit.historical_verified;
        }
    }
    fprintf(stderr,"[ce-history] SEED country=%u division=%u history=%lu total=%lu\n",
        l->country,l->division,(unsigned long)s->played,(unsigned long)total);
    ok=1;
done:
    free(plan);free(ret);free(seen);return ok;
}
/* v00.13.354 day profile at START: a day is free when no fixture created
 * before this league (other leagues/cups) uses either club on that day;
 * this league's own fixtures are checked by the shared profile routine. */
typedef struct CatProfileCtx {uint32_t before;} CatProfileCtx;

static int cat_profile_free_day(void *ctx,const ExpandedUniversalFixture *x,
                                const ExpandedUniversalFixture *all,uint32_t n,int32_t day)
{
    const CatProfileCtx *c=(const CatProfileCtx *)ctx;
    uint32_t i;
    for(i=0u;i<s_cat_nbreaks;++i)
        if(day>=s_cat_breaks[i].first_day && day<=s_cat_breaks[i].last_day)return 0;
    for(i=0u;i<c->before;++i) {
        const ExpandedUniversalFixture *o=&s_catalog.fixtures[i].fixture;
        if(o->day_index!=day)continue;
        if(o->home.stable_club==x->home.stable_club || o->away.stable_club==x->home.stable_club ||
           o->home.stable_club==x->away.stable_club || o->away.stable_club==x->away.stable_club)return 0;
    }
    for(i=0u;i<n;++i) {
        const ExpandedUniversalFixture *o=&all[i];
        if(o==x || o->day_index!=day)continue;
        if(o->home.stable_club==x->home.stable_club || o->away.stable_club==x->home.stable_club ||
           o->home.stable_club==x->away.stable_club || o->away.stable_club==x->away.stable_club)return 0;
    }
    return 1;
}
static int cat_make_league(const CatalogLeague *l,const ExpCeHistorySeed *seed)
{
    uint8_t return_map[EXP_CAL_RR_MAX];
    CatalogClub **clubs=NULL;
    int32_t *round_days=NULL;
    uint32_t i,n=0;
    int32_t first_day=0;
    CatalogPairPlan p={0};
    const uint32_t saved_count=s_catalog.nfixtures;
    const uint32_t saved_future=s_catalog.audit.future_fixtures;
    const uint32_t saved_prestart=s_catalog.audit.prestart_unresolved;
    const uint32_t saved_history=s_catalog.audit.historical_verified;
    for(i=0;i<s_catalog.nclubs;++i)
        if(s_catalog.clubs[i].country==l->country &&
           s_catalog.clubs[i].division==l->division)++n;
    if(n!=l->expected_clubs || n<2u ||
       n>UINT32_MAX/sizeof *clubs)goto rollback;
    clubs=(CatalogClub **)malloc((size_t)n*sizeof *clubs);
    if(!clubs)goto rollback;
    n=0u;
    for(i=0;i<s_catalog.nclubs;++i)
        if(s_catalog.clubs[i].country==l->country &&
           s_catalog.clubs[i].division==l->division)
            clubs[n++]=&s_catalog.clubs[i];
    qsort(clubs,(size_t)n,sizeof *clubs,cat_club_cmp);
    for(i=1;i<n;++i)
        if(ExpandedClubKey_Equal(clubs[i-1u]->key,clubs[i]->key))
            goto rollback;
    if(seed){if(!cat_seed_league(l,clubs,n,seed))goto rollback;free(clubs);return 1;}
    p.league=l;p.clubs=clubs;
    p.rounds=(n&1u)?n:n-1u;
    p.total_rounds=p.rounds*l->legs+l->rule.extras.rounds;
    if(!p.total_rounds || p.total_rounds>4096u)goto rollback;
    round_days=(int32_t *)malloc((size_t)p.total_rounds*sizeof *round_days);
    if(!round_days ||
       !cat_plan_league_days(l,p.total_rounds,round_days,&first_day))
        goto rollback;
    p.first_day=first_day;p.round_days=round_days;
    {   /* v00.13.354: the SAME calendar rules as every later CE edition */
        const uint32_t cid=((uint32_t)(l->country+1u)<<24)|
            ((uint32_t)l->comp_id<<16)|((uint32_t)(l->division+1u)<<8)|1u;
        const uint64_t eseed=ExpPair_Seed(cid,first_day);
        if(l->rule.cal_invalid[0])goto rollback;
        if(l->rule.cal.cal_draw) {
            uint64_t ds=eseed^UINT64_C(0xC0FFEE);
            uint32_t k;
            for(k=n;k>1u;--k) {
                const uint32_t j=(uint32_t)(ExpPair_Next(&ds)%k);
                CatalogClub *t=clubs[k-1u];clubs[k-1u]=clubs[j];clubs[j]=t;
            }
        }
        if(l->rule.cal.return_order==1u && l->legs>=2u) {
            int run=0;
            if(!ExpCal_ReturnMap(n,p.rounds,l->rule.cal.min_return_gap,eseed^1u,return_map,&run))
                goto rollback;
            p.return_map=return_map;
            fprintf(stderr,"[universal-catalog] RETURN_ORDER country=%u division=%u order=ASYMMETRIC "
                "min_gap=%u longest_home_away_run=%d\n",(unsigned)l->country,(unsigned)l->division,
                (unsigned)l->rule.cal.min_return_gap,run);
        }
    }
    {
        uint32_t keys[EXP_PAIR_MAX_CLUBS];
        const uint32_t id=((uint32_t)(l->country+1u)<<24)|
            ((uint32_t)l->comp_id<<16)|((uint32_t)(l->division+1u)<<8)|1u;
        if(l->rule.extras.rounds) {
            if(n>EXP_PAIR_MAX_CLUBS)goto rollback;
            for(i=0u;i<n;++i)keys[i]=clubs[i]->key.stable_club;
        }
        if(!ExpandedUniversal_GenerateLeague(n,l->legs,
            l->rule.extras.rounds?keys:NULL,&l->rule.extras,
            ExpPair_Seed(id,first_day),cat_pair_emit,&p))goto rollback;
    }
    if((l->rule.cal.nprofile || l->rule.cal.research.weighted) && s_catalog.nfixtures>saved_count) {
        /* v00.13.354 day profile on this league's fixtures (shared routine) */
        const uint32_t cnt=s_catalog.nfixtures-saved_count;
        ExpandedUniversalFixture *tmp=(ExpandedUniversalFixture *)malloc((size_t)cnt*sizeof *tmp);
        CatProfileCtx pc={saved_count};
        uint32_t moved=0u,kept=0u,skipped=0u,k;
        const uint32_t cid=((uint32_t)(l->country+1u)<<24)|
            ((uint32_t)l->comp_id<<16)|((uint32_t)(l->division+1u)<<8)|1u;
        if(!tmp)goto rollback;
        for(k=0u;k<cnt;++k)tmp[k]=s_catalog.fixtures[saved_count+k].fixture;
        if(l->rule.cal.research.weighted) {
            if(!ExpCalResearch_Apply(tmp,cnt,&l->rule.cal.research,l->rule.match_weekdays,l->rule.min_rest_days,
                round_days,p.total_rounds,first_day,s_cat_last_day,ExpPair_Seed(cid,first_day)^2u,
                cat_profile_free_day,&pc,&moved,&kept,&skipped)){free(tmp);goto rollback;}
        } else ExpCal_ApplyDayProfile(tmp,cnt,&l->rule.cal,l->rule.match_weekdays,l->rule.min_rest_days,
            round_days,p.total_rounds,first_day,ExpPair_Seed(cid,first_day)^2u,
            cat_profile_free_day,&pc,&moved,&kept,&skipped);
        for(k=0u;k<cnt;++k) {
            ExpandedUniversalCatalogFixture *cf=&s_catalog.fixtures[saved_count+k];
            const uint8_t past=tmp[k].day_index<s_catalog.start_day;
            if(past!=cf->past_at_start) {
                if(cf->past_at_start){--s_catalog.audit.prestart_unresolved;++s_catalog.audit.future_fixtures;}
                else {--s_catalog.audit.future_fixtures;++s_catalog.audit.prestart_unresolved;}
                cf->past_at_start=past;
            }
            cf->fixture.day_index=tmp[k].day_index;
        }
        free(tmp);
        fprintf(stderr,"[universal-catalog] DAY_PROFILE country=%u division=%u moved=%lu "
            "kept_on_round_day=%lu rounds_not_profiled=%lu\n",(unsigned)l->country,
            (unsigned)l->division,(unsigned long)moved,(unsigned long)kept,(unsigned long)skipped);
    }
    free(round_days);
    free(clubs);
    return 1;
rollback:
    free(round_days);
    free(clubs);
    s_catalog.nfixtures=saved_count;
    s_catalog.audit.future_fixtures=saved_future;
    s_catalog.audit.prestart_unresolved=saved_prestart;
    s_catalog.audit.historical_verified=saved_history;
    ++s_catalog.audit.bad_pairs;
    return 0;
}
static int cat_day_cmp(const void *aa,const void *bb)
{
    const CatalogDayClub *a=(const CatalogDayClub *)aa;
    const CatalogDayClub *b=(const CatalogDayClub *)bb;
    if(a->day!=b->day)return a->day<b->day?-1:1;
    if(a->club!=b->club)return a->club<b->club?-1:1;
    if(a->kind!=b->kind)return a->kind<b->kind?-1:1;
    return a->fixture_index<b->fixture_index?-1:
           a->fixture_index>b->fixture_index?1:0;
}
/* Every native TEAM row, including those outside the league, is observed
 * before reserves are materialized. Raw identities must not overlap. */
void ExpandedUniversalCatalog_ObserveNativeTeam(const TeamFileEx *t)
{
    if(s_catalog.active && t)
        s_catalog.native_raw_seen[((uint16_t)t->team.countryNumber<<8)|t->team.teamOrdinal]=1u;
}
/* v342: any CE catalog club by its raw OG id (country<<8|ordinal), e.g. a pool club
 * absent from the TEAM file. NULL outside the 2627 CE catalog. */
/* v00.13.376 raw team number -> first catalog club (same answer as the scan
 * below), derived, rebuilt when the club list changes; verified on use. */
static uint32_t *s_raw_idx;
static uint32_t s_raw_n;
static const void *s_raw_clubs;
/* Phase 0 (docs/CAPACITY_EXPANSION_PLAN.md): the shared-pool lookup runs on every team fetch of a match, so it
 * is indexed like the raw lookup: raw -> first club (catalog order) whose global number is reserved for the pool.
 * Built once with the raw index; rebuilt when the club set or the native end changes. */
static uint32_t *s_pool_idx;
static uint32_t s_pool_end=UINT32_MAX,s_pool_n;
static const void *s_pool_clubs;
static void cat_raw_index_free(void){free(s_raw_idx);s_raw_idx=NULL;s_raw_n=0u;s_raw_clubs=NULL;free(s_pool_idx);s_pool_idx=NULL;s_pool_end=UINT32_MAX;s_pool_n=0u;s_pool_clubs=NULL;}
TeamFileEx *ExpandedUniversalCatalog_RosterByRaw(uint16_t raw)
{
    uint32_t i;
    if(World_Current()!=WORLD_2627 || !s_catalog.active)return NULL;
    if(s_raw_n!=s_catalog.nclubs || s_raw_clubs!=(const void *)s_catalog.clubs || !s_raw_idx) {
        free(s_raw_idx);s_raw_idx=(uint32_t *)calloc(65536u,sizeof *s_raw_idx);s_raw_n=0u;s_raw_clubs=NULL;
        if(s_raw_idx) {
            for(i=0;i<s_catalog.nclubs;++i) {
                const TeamFileEx *t=s_catalog.clubs[i].roster;
                const uint16_t k=t?(uint16_t)(((uint16_t)t->team.countryNumber<<8)|t->team.teamOrdinal):0u;
                if(t && !s_raw_idx[k])s_raw_idx[k]=i+1u;
            }
            s_raw_n=s_catalog.nclubs;s_raw_clubs=(const void *)s_catalog.clubs;
        }
    }
    if(s_raw_idx && s_raw_n==s_catalog.nclubs) {
        const uint32_t v=s_raw_idx[raw];
        TeamFileEx *t=v && v<=s_catalog.nclubs?s_catalog.clubs[v-1u].roster:NULL;
        if(!v)return NULL;
        if(t && (((uint16_t)t->team.countryNumber<<8)|t->team.teamOrdinal)==raw)return t;
    }
    for(i=0;i<s_catalog.nclubs;++i) {
        TeamFileEx *t=s_catalog.clubs[i].roster;
        if(t && (((uint16_t)t->team.countryNumber<<8)|t->team.teamOrdinal)==raw)return t;
    }
    return NULL;
}
TeamFileEx *ExpandedUniversalCatalog_SharedPoolRoster(uint16_t raw)
{
    uint32_t i;
    if(World_Current()!=WORLD_2627 || !s_catalog.active)return NULL;
    if(!s_pool_idx || s_pool_end!=(uint32_t)World_NativeEnd() || s_pool_n!=s_catalog.nclubs ||
       s_pool_clubs!=(const void *)s_catalog.clubs) {
        free(s_pool_idx);s_pool_idx=(uint32_t *)calloc(65536u,sizeof *s_pool_idx);s_pool_end=UINT32_MAX;
        if(s_pool_idx) {
            for(i=0;i<s_catalog.nclubs;++i) {
                const TeamFileEx *t=s_catalog.clubs[i].roster;
                if(t && ExpCePool_IsReservedGlobal(World_NativeEnd(),(uint16_t)t->team.globalTeamNumber)) {
                    const uint16_t k=(uint16_t)(((uint16_t)t->team.countryNumber<<8)|t->team.teamOrdinal);
                    if(!s_pool_idx[k])s_pool_idx[k]=i+1u;
                }
            }
            s_pool_end=(uint32_t)World_NativeEnd();
            s_pool_n=s_catalog.nclubs;s_pool_clubs=(const void *)s_catalog.clubs;
        }
    }
    if(s_pool_idx && s_pool_end==(uint32_t)World_NativeEnd()) {
        const uint32_t v=s_pool_idx[raw];
        return v && v<=s_catalog.nclubs?s_catalog.clubs[v-1u].roster:NULL;
    }
    for(i=0;i<s_catalog.nclubs;++i) {
        TeamFileEx *t=s_catalog.clubs[i].roster;
        if((((uint16_t)t->team.countryNumber<<8)|t->team.teamOrdinal)==raw &&
           ExpCePool_IsReservedGlobal(World_NativeEnd(),
               (uint16_t)t->team.globalTeamNumber))
            return t;
    }
    return NULL;
}
static int cat_import_shared_pool(void)
{
    ExpCeSharedPoolData p={0};
    TeamFileEx *stage=NULL;
    uint32_t i,j,old=s_catalog.nclubs;
    int ok=0;
    ExpCeAdmin_PoolTestSet((uint16_t)WORLD_2627,NULL,0u);   /* rebuilt below */
    if(!ExpCeSharedPool_Load(&p))goto done;
    if(!p.n){ok=1;goto done;}
    stage=(TeamFileEx *)calloc(p.n,sizeof *stage);
    if(!stage)goto done;
    for(i=0;i<p.n;++i) {
        ExpandedClubKey k={(uint16_t)WORLD_2627,p.rows[i].key,EXP_PARTICIPANT_CLUB};
        if(s_catalog.native_raw_seen[p.rows[i].raw] || ExpCeAdmin_IsListedTest(k))goto done;
        for(j=0;j<old;++j)
            if(s_catalog.clubs[j].key.stable_club==k.stable_club ||
               (uint16_t)s_catalog.clubs[j].roster->team.globalTeamNumber==p.rows[i].global)
                goto done;
        ExpCeSharedPool_Materialize(&p.rows[i],&stage[i]);
    }
    for(i=0;i<p.n;++i)
        if(!ExpandedUniversalCatalog_AddClub(&stage[i]))goto done;
    {   /* v00.13.387 pool clubs flagged administrative_test: result assigned by the CE policy */
        uint32_t *tk=(uint32_t *)malloc(((size_t)p.n+1u)*sizeof *tk),nt=0u;
        if(!tk)goto done;
        for(i=0;i<p.n;++i)if(p.rows[i].admin)tk[nt++]=p.rows[i].key;
        ExpCeAdmin_PoolTestSet((uint16_t)WORLD_2627,tk,nt);
        free(tk);
    }
    ok=1;
done:
    if(!ok) {
        while(s_catalog.nclubs>old)free(s_catalog.clubs[--s_catalog.nclubs].roster);
        s_catalog.audit.clubs=s_catalog.nclubs;
        ++s_catalog.audit.failed_clubs;
    }
    fprintf(stderr,"[ce-bottom-pool] SHARED_ROSTERS count=%lu status=%s no-native-base-shift=1\n",
        (unsigned long)(ok?p.n:0u),ok?"REGISTERED":"REJECTED");
    {   /* v00.13.387 real capacity of the shared pool (data compiler plans against it) */
        extern uint16_t _teamsCountryNumbers[256];
        const uint32_t end=World_NativeEnd(),cap=EXP_CE_POOL_SAVED_CAPACITY;
        fprintf(stderr,"[ce-bottom-pool] CAPACITY native_end=%lu saved_capacity=%lu margin=%u max_pool_id=%ld used=%lu\n",
            (unsigned long)end,(unsigned long)cap,(unsigned)EXP_CE_POOL_NATIVE_MARGIN,
            (long)cap-(long)end-(long)EXP_CE_POOL_NATIVE_MARGIN,(unsigned long)(ok?p.n:0u));
    }
    free(stage);ExpCeSharedPool_Free(&p);return ok;
}
int ExpandedUniversalCatalog_Seal(void)
{
    CatalogDayClub *days;
    uint32_t i,n;
    if(!s_catalog.active)return World_Current()!=WORLD_2627;
    if(s_catalog.audit.sealed)return 1;
    if(!cat_import_shared_pool())return 0;
    {
        ExpCeHistoryData history={0};uint32_t matched=0;
        if(!ExpCeHistory_Load(&history))return 0;
        for(i=0;i<s_catalog.nleagues;++i){
            const CatalogLeague *l=&s_catalog.leagues[i];
            if(l->rule.deferred_first)continue;
            const ExpCeHistorySeed *s=ExpCeHistory_Find(&history,l->country,l->comp_id,l->division,World_FirstYear());
            if(s)++matched;
            if(!cat_make_league(l,s)){
                ++s_catalog.audit.unsupported_leagues;
                if(s){ExpCeHistory_Free(&history);return 0;}
            }
        }
        if(matched!=history.n){ExpCeHistory_Free(&history);return 0;}
        ExpCeHistory_Free(&history);
    }
    n=s_catalog.nfixtures;
    s_catalog.audit.fixtures=n;
    if(n>UINT32_MAX/2u)return 0;
#if SIZE_MAX < UINT64_MAX
    if((size_t)(n*2u)>SIZE_MAX/sizeof *days)return 0;
#endif
    days=(CatalogDayClub *)malloc((size_t)(n?n*2u:1u)*sizeof *days);
    if(!days)return 0;
    for(i=0;i<n;++i) {
        const ExpandedUniversalFixture *f=&s_catalog.fixtures[i].fixture;
        days[2u*i]=(CatalogDayClub){f->day_index,f->home.stable_club,(uint8_t)f->home.kind,i};
        days[2u*i+1u]=(CatalogDayClub){f->day_index,f->away.stable_club,(uint8_t)f->away.kind,i};
    }
    qsort(days,(size_t)n*2u,sizeof *days,cat_day_cmp);
    for(i=1;i<n*2u;++i)
        if(days[i].day==days[i-1u].day &&
           days[i].club==days[i-1u].club && days[i].kind==days[i-1u].kind &&
           days[i].fixture_index!=days[i-1u].fixture_index) {
            ++s_catalog.audit.day_collisions;
            s_catalog.fixtures[days[i].fixture_index].date_collision=1u;
            s_catalog.fixtures[days[i-1u].fixture_index].date_collision=1u;
        }
    free(days);
    cat_build_roster_index();
    s_catalog.audit.sealed=1u;
    s_catalog.audit.source_complete=(uint8_t)(
        s_catalog.audit.unsupported_leagues==0u &&
        s_catalog.audit.failed_clubs==0u &&
        s_catalog.audit.bad_pairs==0u &&
        s_catalog.audit.day_collisions==0u &&
        s_catalog.audit.prestart_unresolved==0u &&
        s_catalog.audit.missing_cup_fixtures==0u &&
        s_catalog.audit.json_rule_failures==0u);
    fprintf(stderr,"[universal-catalog] world=%s clubs=%lu leagues=%lu "
                   "cup-definitions=%lu fixtures=%lu future=%lu "
                   "prestart-unresolved=%lu unsupported-leagues=%lu "
                   "day-collisions=%lu cup-fixtures-unavailable=%lu "
                   "json-rule-failures=%lu native-rule-diffs=%lu "
                   "pair-source=JSON_CIRCLE_NO_OG "
                   "date-source=CE_PLANNER_JSON og-phase-dates=0 "
                   "source-complete=%u OWNER=INPUT_ONLY not-simulated=1\n",
            World_Tag(),(unsigned long)s_catalog.audit.clubs,
            (unsigned long)s_catalog.audit.league_definitions,
            (unsigned long)s_catalog.audit.cup_definitions,
            (unsigned long)s_catalog.audit.fixtures,
            (unsigned long)s_catalog.audit.future_fixtures,
            (unsigned long)s_catalog.audit.prestart_unresolved,
            (unsigned long)s_catalog.audit.unsupported_leagues,
            (unsigned long)s_catalog.audit.day_collisions,
            (unsigned long)s_catalog.audit.missing_cup_fixtures,
            (unsigned long)s_catalog.audit.json_rule_failures,
            (unsigned long)s_catalog.audit.native_rule_mismatches,
            (unsigned)s_catalog.audit.source_complete);
    return 1;
}
int ExpandedUniversalCatalog_Audit(ExpandedUniversalCatalogAudit *out)
{
    if(!out)return 0;
    *out=s_catalog.audit;
    return s_catalog.active!=0u;
}
const ExpandedUniversalCatalogFixture *ExpandedUniversalCatalog_Fixture(uint32_t i)
{
    return s_catalog.active && s_catalog.audit.sealed &&
           i<s_catalog.nfixtures?&s_catalog.fixtures[i]:NULL;
}
#endif
