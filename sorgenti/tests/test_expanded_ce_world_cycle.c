/* 30/11 RG-T: multi-year cycle of the WHOLE real 2627 league catalogue through
 * the SAME generic Competition Engine (copied harness of the Italian cycle).
 * REAL: definitions built by ExpCe_BuildWorldDefinitions from data_json/worlds/2627
 * (leagues.json, league_calendar.json, ce_competitions.json, ...), every league of
 * ExpandedUniversalJsonLeagues with its declared club count, registry/RunDue,
 * CAR codec SAVE/CONTINUE with digest. SYNTHETIC: club identities (one stable
 * slot per club, cumulative per country in division order) and first editions
 * (start on the league window after 1 July 2026). MOCKED: the OG match
 * (deterministic scores) and the disk. NOT gameplay, NOT Windows.
 * SWOS_CE_YEARS=N seasons (default 3). */
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>
#include "expanded_universal_car.h"
#include "expanded_ce_engine.h"
#include "expanded_ce_admin.h"
#include "expanded_ce_table.h"
#include "expanded_universal_pairings.h"
#include "expanded_universal_json_leagues.h"
#include "expanded_universal_world_catalog.h"
#include "expanded_universal_live.h"
#include "world.h"
#include "expanded_ce_shared_pool_data.h"
#include "expanded_universal_career_dispatch.h"
#include "expanded_world_live.h"
#include "expanded_ce_viewer.h"
#include "world_manifest.h"
#include <dirent.h>
/* v00.13.387 test stub: the 2627 off-file pools of src/world_data.c (kWorld2627Pools) */
static const TeamPool s_test_pools[]={{20,194,"ITALY_POOL.json",42,0},{46,191,"BRAZIL_POOL.json",43,0},
    {35,192,"SPAIN_POOL.json",4,0},{14,193,"GERMANY_POOL.json",4,0},{25,195,"HOLLAND_POOL.json",6,0},
    {29,196,"PORTUGAL_POOL.json",5,0}};
const TeamPool *World_TeamPools(int32_t *c){*c=6;return s_test_pools;}
uint32_t ExpCeViewer_TestBuild(uint32_t def_id,char *title,size_t n);   /* EXP_CE_VIEWER_PURE */

/* v00.13.388: the first season is built by the REAL catalog + ExpandedUniversalLive_Start (the runtime path);
 * only the OG / platform symbols those modules call are mocked here. */
uint16_t _quitToDos,_gameType,_selTeamNumber=0xffffu,_youreSacked;
TeamFileEx _careerTeam;
uint8_t *_secondaryCompetitionPtr,*_tertiaryCompetitionPtr,*_quaternaryCompetitionPtr; /* v00.13.396 live */
uint16_t GetAveragePlayerPrice(TeamFileEx *team)
{
    uint16_t sum=0u;
    unsigned i;
    for(i=0u;i<16u;++i)sum+=(uint8_t)team->players[i].price;
    return (uint16_t)(sum/16u);
}
int16_t MatchSim_PriceRankOffset(int16_t diff,int16_t totalTeams)
{
    int32_t divisor=(int32_t)totalTeams-1,pct;
    if(!divisor)return 0;
    pct=(int32_t)diff*100/divisor;
    if(pct>50)pct=50;
    if(pct< -50)pct=-50;
    return (int16_t)(pct>>1);
}
void Platform_UniversalCpuProgress(uint32_t count){(void)count;}
void Platform_UniversalCpuPump(void){}
void Platform_ResourceSample(unsigned mode){(void)mode;}
static ExpandedWorldClockProvider s_provider;
void ExpandedWorldLive_SetClockProvider(ExpandedWorldClockProvider p){s_provider=p;}
int ExpandedUniversal_NativeTeamKey(const TeamFileEx *t,ExpandedClubKey *out){(void)t;(void)out;return 0;}
void ExpandedUniversal_NativeSetResultPrompt(int on){(void)on;}
ExpandedUniversalResult ExpandedUniversal_CareerExecuteNext(int32_t d,ExpandedUniversalNativeMatch *m)
{(void)d;(void)m;return EXP_UNIVERSAL_EMPTY;}
ExpandedUniversalResult ExpandedUniversal_CareerExecuteNextCpuBatch(int32_t d,ExpandedUniversalNativeMatch *m)
{(void)d;(void)m;return EXP_UNIVERSAL_EMPTY;}
void PenaltyShootoutScorerPair(int16_t *a,uint16_t *b){*a=5;*b=4;}
void ExpandedPlayerIdentity_EnsureBuilt(void){}
void *swos_io_realloc(void *p,uint32_t n){return realloc(p,n);}
void *swos_io_alloc(uint32_t n){return malloc(n);}
void swos_io_free(void *p){free(p);}
WorldId World_Current(void){return WORLD_2627;}
const char *World_Tag(void){return "2627";}
uint16_t _teamsCountryNumbers[256]={[255]=2313u};
/* world_manifest.c registers ranges through world.c; these isolated tests own that registry. A manifest
 * segment (any country, any file number) is registered here, so the key of its clubs is the country's
 * 256*segment + ordinal as in the runtime: no per-country table to extend. */
static uint8_t s_gateSegOwner[256],s_gateSegIndex[256],s_gateSegCount[256];
int World_ExtRegister(uint8_t f,uint16_t n){(void)f;(void)n;return 1;}
int World_SegRegister(uint8_t c,uint8_t f,uint16_t n)
{
    (void)n;
    if(f==c || s_gateSegOwner[f] || s_gateSegCount[c]>=255u)return 0;
    s_gateSegOwner[f]=(uint8_t)(c+1u);
    s_gateSegIndex[f]=++s_gateSegCount[c];
    return 1;
}
uint8_t World_FileCountry(uint8_t f)
{
    if(s_gateSegOwner[f])return (uint8_t)(s_gateSegOwner[f]-1u);
    return f==100u?20u:f==101u?8u:f==102u?44u:f==104u?43u:f==105u?45u:f==106u?46u:f==107u?48u:f==108u?49u:f;
}
uint16_t World_Slot(uint8_t f,uint8_t o)
{
    if(s_gateSegOwner[f])return (uint16_t)(256u*s_gateSegIndex[f]+o);
    return (uint16_t)((f==100u||f==101u||f==102u||f==104u||f==105u||f==106u||f==107u||f==108u?256u:0u)+o);
}
uint16_t World_SlotTeam(uint8_t c,uint16_t slot)
{
    uint32_t f;
    if(slot>=256u)
        for(f=0u;f<256u;++f)
            if(s_gateSegOwner[f] && (uint8_t)(s_gateSegOwner[f]-1u)==c &&
               s_gateSegIndex[f]==(uint8_t)(slot>>8))
                return (uint16_t)((f<<8)|(slot&255u));
    if(c==45u && slot>=256u)return (uint16_t)((105u<<8)|(slot&255u));
    if(c==46u && slot>=256u)return (uint16_t)((106u<<8)|(slot&255u));
    if(c==48u && slot>=256u)return (uint16_t)((107u<<8)|(slot&255u));
    if(c==49u && slot>=256u)return (uint16_t)((108u<<8)|(slot&255u));
    if(c==20u && slot>=256u)return (uint16_t)((100u<<8)|(slot&255u));
    if(c==8u && slot>=256u)return (uint16_t)((101u<<8)|(slot&255u));
    if(c==44u && slot>=256u)return (uint16_t)((102u<<8)|(slot&255u));
    if(c==43u && slot>=256u)return (uint16_t)((104u<<8)|(slot&255u));
    return (uint16_t)(((uint16_t)c<<8)|slot);
}
static uint16_t s_start_year=2026u;
static unsigned g_quick_months;
uint16_t World_FirstYear(void){return s_start_year;}
/* 02/12 data-compiler gate: SWOS_CE_DATA_ROOT points the real CE loaders at a
 * candidate data tree (default: the repository root, as before). */
const char *swos_data_path(const char *rel,char *buf,uint32_t sz)
{
    const char *root=getenv("SWOS_CE_DATA_ROOT");
    snprintf(buf,sz,"%s/%s",root&&root[0]?root:"..",rel);
    return buf;
}
unsigned long long Platform_NowMs(void){return 0;}
int CarWriter_TakeFailure(void){return 0;}

static char s_disk[1<<27];
static int s_disk_len;
int Expanded_AutoCareer_SaveChecked(const char *reason)
{
    struct mjson_fixedbuf dst={s_disk,(int)sizeof s_disk,0};
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    (void)reason;
    assert(r);
    assert(mjson_printf(mjson_print_fixed_buf,&dst,"{%Q:{%Q:%d}","living_world",
        "now",(int)r->scheduler.clock.day_index)>0);
    assert(ExpandedUniversal_CarEmit(mjson_print_fixed_buf,&dst));
    assert(mjson_printf(mjson_print_fixed_buf,&dst,"}")>0);
    assert(dst.len<(int)sizeof s_disk-1);
    assert(ExpandedUniversal_CarValidate(s_disk,dst.len));
    s_disk_len=dst.len;
    return 1;
}
static int h_ins(void *u,const ExpandedUniversalFixture *f,uint32_t n){(void)u;return ExpandedUniversal_CarInsertFixtures(f,n);}
static int h_prune(void *u,ExpandedEditionKey e){(void)u;return ExpandedUniversal_CarPruneEdition(e);}
static int h_hold(void *u,ExpandedEditionKey e,int h){(void)u;return ExpandedUniversal_CarHoldEdition(e,h);}
static int h_res(void *u,uint64_t id,int32_t d){(void)u;return ExpandedUniversal_CarRescheduleEvent(id,d);}
static void ecu_before_archive(ExpandedEditionKey key);
static void historical_wc_before_archive(ExpandedEditionKey key);
static int h_arch(void *u,ExpandedEditionKey e,uint32_t c,uint32_t r,int32_t d)
{
    (void)u;
    /* ExpCe_Tick may complete, archive and prune in the same multi-pass call.
     * Observe the still-detailed completed edition before the host archives it. */
    ecu_before_archive(e);
    historical_wc_before_archive(e);
    return ExpandedUniversal_ArchiveCloseEdition(e,c,r,d);
}
static int h_club(void *u,ExpandedClubKey k){(void)u;return k.stable_club!=0u;}
static uint32_t h_div(void *u,uint8_t c,uint8_t d,ExpandedClubKey *o,uint32_t cap)
{(void)u;(void)c;(void)d;(void)o;(void)cap;return 0u;}
static const ExpCeHost H={h_ins,h_prune,h_hold,h_res,h_arch,h_club,NULL,NULL,h_div,NULL};
static int32_t D(int y,int m,int d)
{
    int32_t out=-1;
    assert(ExpandedWorld_DateToIndex((ExpandedWorldDate){(uint16_t)y,(uint8_t)m,(uint8_t)d},&out));
    return out;
}
static ExpandedUniversalRegistry *R(void){return ExpandedUniversal_CarRegistry();}

/* ---- mock OG: deterministic, varied scores; level knockout ties go to extra time / penalties ---- */
/* anti-replay: every executed event id, open addressing (no size limit) */
static uint64_t *s_ran;
static uint32_t s_ran_n,s_ran_cap,s_dupes;
#define HISTORICAL_WC_2026_ID 13116930u
static uint32_t s_wc_due,s_wc_archived;
static uint64_t mixh(uint64_t x){x^=x>>33;x*=UINT64_C(0xff51afd7ed558ccd);x^=x>>33;return x;}
static void ran_add(uint64_t id)
{
    uint32_t i;
    if((s_ran_n+1u)*2u>s_ran_cap) {
        const uint32_t nc=s_ran_cap?s_ran_cap*2u:(1u<<16);
        uint64_t *n=(uint64_t *)calloc(nc,sizeof *n),*o=s_ran;
        const uint32_t oc=s_ran_cap;
        assert(n);
        s_ran=n;s_ran_cap=nc;s_ran_n=0u;
        for(i=0;i<oc;++i)if(o[i]){uint32_t k=(uint32_t)mixh(o[i])&(nc-1u);while(s_ran[k])k=(k+1u)&(nc-1u);s_ran[k]=o[i];++s_ran_n;}
        free(o);
    }
    {   uint32_t k=(uint32_t)mixh(id)&(s_ran_cap-1u);
        while(s_ran[k]){if(s_ran[k]==id){++s_dupes;return;}k=(k+1u)&(s_ran_cap-1u);}
        s_ran[k]=id;++s_ran_n;
    }
}
static uint64_t mix(uint64_t x){x^=x>>33;x*=UINT64_C(0xff51afd7ed558ccd);x^=x>>33;return x;}
static int og_mock(void *user,const ExpandedUniversalFixture *f,ExpandedUniversalMatchWitness *w)
{
    ExpCeMatchRules mr;
    uint8_t decides=0;
    uint16_t h1=0,a1=0;
    const uint64_t v=mix(f->event_id);
    uint16_t home=(uint16_t)(v%4u),away=(uint16_t)((v>>8)%3u),ph=0,pa=0;
    uint8_t flags=0;
    ExpandedFixtureScore admin;
    const char *why=NULL;
    uint32_t i;
    (void)user;
    (void)i;
    ran_add(f->event_id);
    memset(w,0,sizeof *w);
    w->key=f->key;w->home=f->home;w->away=f->away;w->day_index=f->day_index;
    /* Follow the native runner's historical-result route before mocking OG.
     * Pre-START results are already PLAYED and must never reach RunDue. */
    if(ExpCe_HistoricalResult(f,&admin)) {
        assert(!(admin.flags&EXP_CE_SCORE_HISTORICAL_PRE));
        assert(admin.flags&EXP_CE_SCORE_HISTORICAL);
        if(f->key.edition.competition.stable_competition==HISTORICAL_WC_2026_ID)++s_wc_due;
        w->score=admin;w->valid=1u;
        return 1;
    }
    assert(f->key.edition.competition.stable_competition!=HISTORICAL_WC_2026_ID);
    assert(!ExpCeAdmin_Decide(f,&admin,&why)); /* every ordinary roster reaches the same mock */
    assert(ExpCe_RulesForFixture(f,&mr,NULL));
    assert(ExpCeTie_MatchContext(R(),f,&mr,&decides,&h1,&a1));
    if(decides && (v>>16)%2u==0u) {
        if(a1>=h1){home=(uint16_t)(1u+a1-h1);away=1u;}
        else {home=1u;away=(uint16_t)(1u+h1-a1);}
    }
    if(decides) {
        int level=(uint32_t)home+h1==(uint32_t)away+a1;
        if(level && mr.legs==2u && mr.away_goals && h1!=away)level=0;
        if(level && mr.extra_time)flags|=EXP_CE_SCORE_EXTRA_TIME;
        if(level && mr.penalties) {
            flags|=EXP_CE_SCORE_PENALTIES;
            if((v>>24)&1u){ph=5u;pa=4u;}else{ph=3u;pa=5u;}
        }
    }
    if(f->key.edition.competition.stable_competition==3026434u && ((f->key.edition.start_day/365)&1)==0) {   /* Amazonense: the club with the highest id always wins -> same champion of both turns */
        const int hw=f->home.stable_club>f->away.stable_club;
        home=hw?2u:0u;away=hw?0u:2u;ph=pa=0u;flags=0u;
    }
    /* Uruguay Primera promedios play-off (competition 1214775554, phase 2): both legs end level, so the two clubs are level on
     * points and the neutral decider (phase 4) MUST be played; test data, not a sporting rule (18/12/2026). */
    if(f->key.edition.competition.stable_competition==1214775554u && EXP_CE_STAGE_PHASE(f->key.stage)==2u) {
        home=1u;away=1u;ph=pa=0u;flags=0u;
    }
    w->score=(ExpandedFixtureScore){home,away,ph,pa,flags};
    w->valid=1u;
    return 1;
}
static int ok_claim(void *u,const ExpandedUniversalRegistry *r,const ExpandedUniversalFixture *f)
{(void)u;(void)r;(void)f;return 1;}
static int ok_done(void *u,const ExpandedUniversalRegistry *r,
                   const ExpandedUniversalFixture *f,const ExpandedUniversalCompletion *p)
{(void)u;(void)r;(void)f;(void)p;return 1;}
static const ExpandedUniversalOps OPS={ok_claim,og_mock,ok_done,NULL,NULL,NULL};
/* Witness the approved historical exception before detailed fixtures are pruned.
 * This is catalogue QA, not an additional ranking writer or simulator. */
static void historical_wc_before_archive(ExpandedEditionKey key)
{
    const ExpCeEdition *e=NULL;
    const uint32_t top[4]={20523u,20993u,20492u,20496u}; /* ESP ARG ENG FRA, verified national ID map */
    const uint32_t expected[7]={72u,16u,8u,4u,2u,1u,1u};
    const uint8_t mask=EXP_CE_SCORE_HISTORICAL|EXP_CE_SCORE_HISTORICAL_PRE|
                       EXP_CE_SCORE_EXTRA_TIME|EXP_CE_SCORE_PENALTIES;
    uint32_t counts[7]={0},i,j,pre=0u,after=0u;
    if(key.competition.stable_competition!=HISTORICAL_WC_2026_ID)return;
    for(i=0u;i<ExpCe_EditionCount();++i) {
        const ExpCeEdition *x=ExpCe_EditionAt(i);
        if(ExpandedEditionKey_Equal(x->key,key)){e=x;break;}
    }
    assert(e && e->year==2026u && e->state==EXP_CE_ED_COMPLETED);
    assert(!e->block && !e->partial && e->nentrants==48u && e->nfinal==48u);
    for(i=0u;i<48u;++i) {
        uint32_t found=0u;
        if(i<4u)assert(e->final_order[i]==top[i]);
        for(j=0u;j<i;++j)assert(e->final_order[i]!=e->final_order[j]);
        for(j=0u;j<e->nentrants;++j)if(e->entrants[j].club.stable_club==e->final_order[i])++found;
        assert(found==1u);
    }
    for(i=0u;i<R()->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&R()->fixtures[i];
        const ExpandedFixtureLedgerEntry *l;
        ExpandedFixtureScore h;
        uint32_t phase;
        if(!ExpandedEditionKey_Equal(f->key.edition,key))continue;
        l=&R()->ledger.entries[i];
        assert(l->state==EXP_FIXTURE_PLAYED && ExpCe_HistoricalResult(f,&h));
        assert(l->score.home==h.home && l->score.away==h.away &&
               l->score.penalties_home==h.penalties_home && l->score.penalties_away==h.penalties_away &&
               (l->score.flags&mask)==(h.flags&mask));
        phase=EXP_CE_STAGE_PHASE(f->key.stage);assert(phase<7u);++counts[phase];
        if(f->day_index<D(2026,7,1)){assert(h.flags&EXP_CE_SCORE_HISTORICAL_PRE);++pre;}
        else {assert(!(h.flags&EXP_CE_SCORE_HISTORICAL_PRE));++after;}
    }
    for(i=0u;i<7u;++i)assert(counts[i]==expected[i]);
    assert(pre==79u && after==25u && s_wc_due==25u && !s_wc_archived);
    s_wc_archived=1u;
    puts("CE_WC2026_HISTORICAL_104_RESULTS_48_RANKS=PASS");
}
static uint32_t s_am_walk,s_am_normal,s_am_seen[64],s_am_nseen;
/* Amazonense (3026434): checked while the edition is COMPLETED (archiving prunes its fixtures). Same club winning both
 * turns -> no fixture of the championship final (phase 8) and that club is champion; different clubs -> single-match final (2026 rules). */
static void am_check(void)
{
    uint32_t k;
    for(k=0u;k<ExpCe_EditionCount();++k) {
        const ExpCeEdition *x=ExpCe_EditionAt(k);
        uint32_t q,top=0u,fin=0u,z,ph3=0xffffffffu;
        ExpandedClubKey w3={0},l3,w7={0},l7;
        ExpCeMatchRules mr;
        const int biased=((x->key.start_day/365)&1)==0;
        if(x->def_id!=3026434u || x->state!=EXP_CE_ED_COMPLETED)continue;
        for(z=0u;z<s_am_nseen && s_am_seen[z]!=(uint32_t)x->key.start_day;++z){}
        if(z<s_am_nseen)continue;
        assert(s_am_nseen<64u);s_am_seen[s_am_nseen++]=(uint32_t)x->key.start_day;
        for(q=0u;q<x->nentrants;++q)if(x->entrants[q].club.stable_club>top)top=x->entrants[q].club.stable_club;
        for(q=0u;q<R()->fixture_count;++q) {
            if(!ExpandedEditionKey_Equal(R()->fixtures[q].key.edition,x->key))continue;
            if(EXP_CE_STAGE_PHASE(R()->fixtures[q].key.stage)==8u)++fin;
            if(EXP_CE_STAGE_PHASE(R()->fixtures[q].key.stage)==3u)ph3=q;
        }
        assert(x->nfinal>=2u && ph3!=0xffffffffu && ExpCe_RulesForFixture(&R()->fixtures[ph3],&mr,NULL));
        assert(ExpCeTie_Resolve(R(),x->key,EXP_CE_STAGE(3u,EXP_CE_KO_GROUP),1u,&mr,&w3,&l3)==EXP_CE_TIE_DECIDED);
        assert(ExpCeTie_Resolve(R(),x->key,EXP_CE_STAGE(7u,EXP_CE_KO_GROUP),1u,&mr,&w7,&l7)==EXP_CE_TIE_DECIDED);
        if(w3.stable_club==w7.stable_club) {
            assert(fin==0u && x->final_order[0]==w3.stable_club);
            if(biased)assert(x->final_order[0]==top);
            ++s_am_walk;
        } else {
            assert(!biased && fin==1u && (x->final_order[0]==w3.stable_club || x->final_order[0]==w7.stable_club));
            ++s_am_normal;
        }
    }
}
/* Targeted regression witness for the already-published Ecuador formats.
 * This is a TEST of the configured country, never a country-specific runtime path.
 * Capture COMPLETED editions before archive prunes their fixture detail. */
static const uint32_t ecu_ids[5]={861733121u,861733377u,861733633u,3328002u,3328258u};
static uint32_t ecu_seen;
static const ExpCeEdition *ecu_year(uint32_t id,uint16_t year)
{
    uint32_t i;
    for(i=0u;i<ExpCe_EditionCount();++i) {
        const ExpCeEdition *e=ExpCe_EditionAt(i);
        if(e->def_id==id && e->year==year)return e;
    }
    return NULL;
}
static int ecu_has(const ExpCeEdition *e,uint32_t id)
{
    uint32_t i;
    for(i=0u;e && i<e->nentrants;++i)if(e->entrants[i].club.stable_club==id)return 1;
    return 0;
}
/* v431: independent ledger witness, not a second runtime ranking. */
static unsigned ecu_b_start,ecu_b_carry,ecu_c_rank;
static int ecu_v431(void)
{
    const ExpCeDef *d=ExpCe_Definition(ecu_ids[2]);
    return d && d->nbuckets==4u && d->buckets[1].sel[0].kind==11u;
}
static uint32_t ecu_deduction(uint32_t club)
{
    if(club==((50u<<16)|285u) || club==((50u<<16)|291u))return 6u;
    if(club==((50u<<16)|290u) || club==((50u<<16)|295u))return 3u;
    return 0u;
}
static void ecu_start_check(void)
{
    const ExpCeDef *d=ExpCe_Definition(ecu_ids[1]);
    const ExpCeEdition *e=ecu_year(ecu_ids[1],2026u);
    ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
    uint32_t n=0u,i,total=0u,found=0u;
    if(!ecu_v431())return;
    assert(d && e && ExpCeTable_Compute(R(),e->key,EXP_CE_STAGE(0u,1u),
        &d->phases[0].table,NULL,NULL,rows,EXP_CE_MAX_ENTRANTS,&n) && n==12u);
    for(i=0u;i<n;++i){
        uint32_t club=rows[i].club.stable_club;
        assert(rows[i].played==14u);total+=rows[i].points;
        if(club==((50u<<16)|285u)){assert(rows[i].points==6u);found|=1u;}
        if(club==((50u<<16)|290u)){assert(rows[i].points==1u);found|=2u;}
        if(club==((50u<<16)|291u)){assert(rows[i].points==14u);found|=4u;}
        if(club==((50u<<16)|295u)){assert(rows[i].points==15u);found|=8u;}
    }
    assert(total==203u && found==15u);ecu_b_start=1u;
}
typedef struct {uint32_t played,points,gf,ga,phase;} EcuWitnessRow;
static EcuWitnessRow ecu_stats(const ExpCeEdition *e,uint32_t club)
{
    EcuWitnessRow w={0};uint32_t i;
    for(i=0u;i<R()->fixture_count;++i){
        const ExpandedUniversalFixture *f=&R()->fixtures[i];
        const ExpandedFixtureLedgerEntry *l=&R()->ledger.entries[i];
        uint32_t a,b,p;
        if(!ExpandedEditionKey_Equal(f->key.edition,e->key))continue;
        if(f->home.stable_club==club){a=l->score.home;b=l->score.away;}
        else if(f->away.stable_club==club){a=l->score.away;b=l->score.home;}
        else continue;
        assert(l->state==EXP_FIXTURE_PLAYED);
        ++w.played;w.points+=a>b?3u:a==b?1u:0u;w.gf+=a;w.ga+=b;
        p=EXP_CE_STAGE_PHASE(f->key.stage);if(p>w.phase)w.phase=p;
    }
    return w;
}
static uint64_t ecu_lot(const ExpCeEdition *e,uint32_t phase,uint32_t club)
{
    uint32_t v[4]={e->key.competition.stable_competition,(uint32_t)e->key.start_day,e->key.sequence,phase};
    uint64_t h=UINT64_C(14695981039346656037);unsigned i;
    for(i=0u;i<sizeof v;++i){h^=((const uint8_t *)v)[i];h*=UINT64_C(1099511628211);}
    h=(h?h:1u)^UINT64_C(0x50504743414D5041)^((uint64_t)club*UINT64_C(0x9E3779B97F4A7C15));
    h^=h<<13;h^=h>>7;h^=h<<17;return h;
}
static void ecu_rules_before_archive(ExpandedEditionKey key)
{
    const ExpCeEdition *e;const ExpCeDef *d;uint32_t i,g,n;
    ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
    if(!ecu_v431())return;
    if(key.competition.stable_competition==ecu_ids[1] && !ecu_b_carry){
        e=ecu_year(ecu_ids[1],2026u);d=ExpCe_Definition(ecu_ids[1]);
        if(e && ExpandedEditionKey_Equal(e->key,key)){
            uint32_t seen=0u;
            assert(e->state==EXP_CE_ED_COMPLETED);
            for(g=1u;g<=2u;++g){
                assert(ExpCeTable_Compute(R(),key,EXP_CE_STAGE(1u,g),&d->phases[1].table,
                    NULL,NULL,rows,EXP_CE_MAX_ENTRANTS,&n) && n==6u);
                for(i=0u;i<n;++i){
                    EcuWitnessRow w=ecu_stats(e,rows[i].club.stable_club);
                    uint32_t ded=ecu_deduction(rows[i].club.stable_club);
                    assert(w.played==32u && w.points>=ded && rows[i].played==w.played &&
                        rows[i].points==w.points-ded && rows[i].goals_for==w.gf && rows[i].goals_against==w.ga);
                    seen+=ded;
                }
            }
            assert(seen==18u);ecu_b_carry=1u;
        }
    }
    if(key.competition.stable_competition==ecu_ids[2]){
        unsigned year;
        d=ExpCe_Definition(ecu_ids[2]);
        for(year=2026u;year<=2027u;++year){
            EcuWitnessRow prev={0};
            e=ecu_year(ecu_ids[2],(uint16_t)year);
            if(!e || !ExpandedEditionKey_Equal(e->key,key) || (ecu_c_rank&(1u<<(year-2026u))))continue;
            assert(e->state==EXP_CE_ED_COMPLETED && e->nfinal==48u);
            assert(ExpCeTable_Compute(R(),key,EXP_CE_STAGE(2u,1u),&d->phases[2].table,
                NULL,NULL,rows,EXP_CE_MAX_ENTRANTS,&n) && n==4u);
            assert(e->final_order[0]==rows[0].club.stable_club && e->final_order[1]==rows[1].club.stable_club);
            for(i=0u;i<48u;++i){
                EcuWitnessRow w=ecu_stats(e,e->final_order[i]);
                assert(w.phase==(i<4u?2u:i<16u?1u:0u) && w.played==(i<4u?22u:i<16u?16u:10u));
                if(i==3u || (i>4u && i!=16u)){
                    uint64_t a=(uint64_t)prev.points*w.played,b=(uint64_t)w.points*prev.played;
                    int64_t da=(int64_t)prev.gf-prev.ga,db=(int64_t)w.gf-w.ga;
                    assert(a>b || (a==b && (da>db || (da==db && (prev.gf>w.gf ||
                        (prev.gf==w.gf && ecu_lot(e,w.phase,e->final_order[i-1u])<ecu_lot(e,w.phase,e->final_order[i])))))));
                }
                prev=w;
            }
            ecu_c_rank|=1u<<(year-2026u);
        }
    }
}
static void ecu_check(void)
{
    static const uint32_t expected_clubs[5]={16u,12u,48u,51u,2u};
    static const uint32_t expected_phase[5][8]={
        {240u,72u},{132u,60u},{240u,48u,12u},{2u,1u,16u,16u,8u,4u,4u,1u},{1u}};
    uint32_t c,i,j;
    if(!ExpCe_Definition(ecu_ids[3]) || ecu_seen==31u)return;
    for(c=0u;c<5u;++c) {
        const ExpCeEdition *e=ecu_year(ecu_ids[c],2027u);
        uint32_t phases[8]={0},groups[8][EXP_CE_MAX_GROUPS]={{0}};
        if((ecu_seen&(1u<<c)) || !e || e->state!=EXP_CE_ED_COMPLETED)continue;
        assert(!e->block && !e->partial && e->nentrants==expected_clubs[c] && e->nfinal==e->nentrants);
        for(i=0u;i<e->nentrants;++i)for(j=0u;j<i;++j)
            assert(e->entrants[i].club.stable_club!=e->entrants[j].club.stable_club);
        for(i=0u;i<R()->fixture_count;++i) {
            const ExpandedUniversalFixture *f=&R()->fixtures[i];
            uint32_t p,g;
            if(!ExpandedEditionKey_Equal(f->key.edition,e->key))continue;
            p=EXP_CE_STAGE_PHASE(f->key.stage);
            g=EXP_CE_STAGE_GROUP(f->key.stage);
            assert(p<8u && R()->ledger.entries[i].state==EXP_FIXTURE_PLAYED);
            assert(ecu_has(e,f->home.stable_club) && ecu_has(e,f->away.stable_club));
            ++phases[p];
            if(g && g<=EXP_CE_MAX_GROUPS)++groups[p][g-1u];
            if(c==3u && p==2u) {  /* no B-B in the third preliminary */
                const ExpCeEdition *b=ecu_year(ecu_ids[1],2027u);
                assert(b && !(ecu_has(b,f->home.stable_club) && ecu_has(b,f->away.stable_club)));
            }
        }
        for(i=0u;i<8u;++i)assert(phases[i]==expected_phase[c][i]);
        if(c==0u){assert(groups[1][0]==30u && groups[1][1]==12u && groups[1][2]==30u);}
        if(c==1u){assert(groups[1][0]==30u && groups[1][1]==30u);}
        if(c==2u) {
            const ExpCeEdition *a=ecu_year(ecu_ids[0],2027u),*b=ecu_year(ecu_ids[1],2027u);
            const ExpCeEdition *oldc=ecu_year(ecu_ids[2],2026u);
            uint32_t relegated=0u,drawn=0u;
            assert(a && b && oldc && oldc->nfinal==48u);
            for(i=0u;i<8u;++i)assert(groups[0][i]==30u);
            for(i=0u;i<4u;++i)assert(groups[1][i]==12u);
            assert(groups[2][0]==12u);
            for(i=0u;i<e->nentrants;++i) {
                const ExpCeEntrant *x=&e->entrants[i];
                assert(!ecu_has(a,x->club.stable_club) && !ecu_has(b,x->club.stable_club));
                if(x->source==EXP_CE_SRC_RELEGATED && x->from_competition==ecu_ids[1])++relegated;
                if(x->source==EXP_CE_SRC_LEAGUE_POOL)++drawn;
            }
            assert(relegated==2u && drawn==46u);
            for(i=0u;i<2u;++i)
                assert(ecu_has(b,oldc->final_order[i]) && !ecu_has(e,oldc->final_order[i]));
        }
        if(c==3u) {
            const ExpCeEdition *a=ecu_year(ecu_ids[0],2027u),*b=ecu_year(ecu_ids[1],2027u);
            const ExpCeEdition *oldc=ecu_year(ecu_ids[2],2026u);
            uint32_t na=0u,nb=0u,nc=0u,amateur=0u,join[4]={0};
            assert(a && b && oldc);
            for(i=0u;i<e->nentrants;++i) {
                const ExpCeEntrant *x=&e->entrants[i];
                assert(x->join_phase<4u);++join[x->join_phase];
                if(x->from_competition==ecu_ids[0]){++na;assert(ecu_has(a,x->club.stable_club));}
                else if(x->from_competition==ecu_ids[1]){++nb;assert(ecu_has(b,x->club.stable_club));}
                else if(x->from_competition==ecu_ids[2]){
                    ++nc;assert(x->rank>=3u && x->rank<=22u &&
                        x->club.stable_club==oldc->final_order[x->rank-1u]);
                }else{++amateur;assert(x->source==EXP_CE_SRC_LISTED);}
            }
            assert(na==16u && nb==12u && nc==20u && amateur==3u);
            assert(join[0]==4u && !join[1] && join[2]==31u && join[3]==16u);
        }
        ecu_seen|=1u<<c;
        printf("CE_ECU_2027_WITNESS competition=%u entrants=%u COMPLETE=PASS\n",
            (unsigned)ecu_ids[c],(unsigned)e->nentrants);
    }
}
static void ecu_before_archive(ExpandedEditionKey key)
{
    uint32_t c;
    if(s_start_year!=2026u)return;
    ecu_rules_before_archive(key);
    if(!ExpCe_Definition(ecu_ids[3]) || ecu_seen==31u)return;
    for(c=0u;c<5u;++c) {
        const ExpCeEdition *e;
        if(key.competition.stable_competition!=ecu_ids[c] || (ecu_seen&(1u<<c)))continue;
        e=ecu_year(ecu_ids[c],2027u);
        if(!e || !ExpandedEditionKey_Equal(e->key,key))continue;
        assert(e->state==EXP_CE_ED_COMPLETED);
        ecu_check();
        assert(ecu_seen&(1u<<c));
    }
}
/* Same lifecycle policy as the game's FORWARD (expanded_universal_live.c): the CE
 * tick runs once at each civil day and once more when that day's results are in
 * (closes phases, may add same-day fixtures), NOT once per match (that made the
 * gate ~6 ms per match at 45k fixtures: 98% of its time). */
static void run_until(int32_t until)
{
    for(;;) {
        const int32_t today=R()->scheduler.clock.day_index;
        int ran=0;
        assert(ExpCe_Tick(R(),&H,today)>=0);
        for(;;) {
            ExpandedUniversalRegistry *r=R();
            const ExpandedUniversalFixture *f=NULL;
            const ExpandedUniversalResult res=ExpandedUniversal_Peek(r,today,&f);
            if(res==EXP_UNIVERSAL_DUE) {
                assert(ExpandedUniversal_RunDue(r,today,&OPS)==EXP_UNIVERSAL_OK);
                ran=1;
                continue;
            }
            assert(res==EXP_UNIVERSAL_EMPTY);
            break;
        }
        if(ran) {
            const int changes=ExpCe_Tick(R(),&H,today);
            assert(changes>=0);
            if(changes>0)continue;       /* phase closed: new fixtures of the same day */
        }
        if(s_start_year==2026u){am_check();ecu_check();}
        if(today>=until)return;
        R()->scheduler.clock.day_index=today+1;
    }
}

/* ---- first seasons of every catalogue league (synthetic club slots) ---- */
typedef struct Em{ExpandedUniversalFixture *out;uint32_t n,clubs;uint32_t slot0;uint8_t div,country;
    uint32_t comp;int32_t start,day0,step;} Em;
static int em_rr(void *u,uint32_t cycle,uint32_t round,uint32_t serial,uint32_t h,uint32_t a)
{
    Em *x=(Em *)u;
    ExpandedUniversalFixture *f=&x->out[x->n++];
    const uint32_t per=(x->clubs&1u)?x->clubs:x->clubs-1u;
    memset(f,0,sizeof *f);
    f->home=(ExpandedClubKey){WORLD_2627,((uint32_t)x->country<<16)|(x->slot0+h),EXP_PARTICIPANT_CLUB};
    f->away=(ExpandedClubKey){WORLD_2627,((uint32_t)x->country<<16)|(x->slot0+a),EXP_PARTICIPANT_CLUB};
    f->day_index=x->day0+x->step*(int32_t)(cycle*per+round);
    f->key.edition.competition=(ExpandedCompetitionKey){WORLD_2627,x->comp};
    f->key.edition.start_day=x->start;f->key.stage=1u;f->key.tie=serial+1u;
    f->key.leg=(uint16_t)cycle;f->country=x->country;f->slot=x->div;
    f->event_id=((uint64_t)WORLD_2627<<60)|((uint64_t)(x->comp&0xFFFFFFFFu)<<20)|((uint64_t)cycle<<12)|(serial+1u);
    return 1;
}
static uint32_t s_leagues,s_skipped,s_skip_no_rule,s_skip_no_calendar,s_skip_no_definition,s_skip_refused;
static uint32_t s_comp[512];
/* One club of the native team files -> TeamFileEx, the record the runtime importer feeds to the catalog */
static int load_clubs(void)
{
    char root[1024],path[1400];
    DIR *dir;
    struct dirent *de;
    uint32_t added=0u;
    (void)swos_data_path("data_json/worlds/2627/teams",root,(uint32_t)sizeof root);
    dir=opendir(root);
    assert(dir);
    while((de=readdir(dir))!=NULL) {
        FILE *f;
        long size;
        char *bytes;
        const char *arr=NULL;
        int al=0,off=0,ko,kl,vo,vl,vt;
        double cname=0;
        size_t nl=strlen(de->d_name);
        if(nl<6u || strcmp(de->d_name+nl-5u,".json")!=0)continue;
        snprintf(path,sizeof path,"%s/%s",root,de->d_name);
        f=fopen(path,"rb");
        if(!f)continue;
        fseek(f,0,SEEK_END);size=ftell(f);fseek(f,0,SEEK_SET);
        bytes=(char *)malloc((size_t)size+1u);
        if(!bytes || fread(bytes,1,(size_t)size,f)!=(size_t)size){free(bytes);fclose(f);continue;}
        fclose(f);bytes[size]=0;
        {   char cn[64];   /* club files (country_name present) and the off-file pool files, as the runtime adapter */
            int pool=0;
            for(uint32_t q=0;q<sizeof s_test_pools/sizeof s_test_pools[0];++q)
                if(!strcmp(de->d_name,s_test_pools[q].json))pool=1;
            if((!pool && mjson_get_string(bytes,(int)size,"$.country_name",cn,(int)sizeof cn)<=0) ||
               mjson_find(bytes,(int)size,"$.teams",&arr,&al)!=MJSON_TOK_ARRAY){free(bytes);continue;}
        }
        (void)cname;
        while((off=mjson_next(arr,al,off,&ko,&kl,&vo,&vl,&vt))>0) {
            const char *o=arr+vo;
            double cn=0,to=0,lg=0,gl=0;
            char nm[40];
            static TeamFileEx t;
            if(vt!=MJSON_TOK_OBJECT ||
               mjson_get_number(o,vl,"$.team.country_number",&cn)<=0 ||
               mjson_get_number(o,vl,"$.team.team_ordinal",&to)<=0 ||
               mjson_get_number(o,vl,"$.team.league",&lg)<=0)continue;
            memset(&t,0,sizeof t);
            t.team.countryNumber=(uint8_t)cn;t.team.teamOrdinal=(uint8_t)to;t.team.league=(uint8_t)lg;
            if(mjson_get_number(o,vl,"$.team.global_team_number",&gl)>0)t.team.globalTeamNumber=(uint16_t)gl;
            if(mjson_get_string(o,vl,"$.team.team_name",nm,(int)sizeof nm)>0)
                snprintf((char *)t.team.teamName,sizeof t.team.teamName,"%.16s",nm);
            if(ExpandedUniversalCatalog_AddClub(&t))++added;
        }
        free(bytes);
    }
    closedir(dir);
    return added>0u;
}
static void first_seasons(void)
{
    /* the SAME sequence as the runtime importer: catalog Begin, one AddLeague per league rule, AddClub for
     * every club, Seal (real planner, pairings, day profile, collisions), then ExpandedUniversalLive_Start */
    uint32_t i;
    assert(ExpandedUniversalCatalog_Begin());
    for(i=0;i<ExpandedUniversalJsonLeagues_Count();++i) {
        ExpandedUniversalJsonLeague L;
        memset(&L,0,sizeof L);                       /* a failed _At never leaves stack garbage in a field read below */
        if(!ExpandedUniversalJsonLeagues_At(i,&L)){++s_skipped;++s_skip_no_rule;continue;}
        if(!L.has_calendar){++s_skipped;++s_skip_no_calendar;continue;}
        if(!ExpCe_Definition(ExpCe_LeagueCompetitionId(L.country,L.comp_id,L.division))){
            /* a league rule with a calendar but no CE definition: reported by name, never silently dropped */
            ++s_skipped;++s_skip_no_definition;
            fprintf(stderr,"[first-season] SKIPPED_NO_DEFINITION country=%u comp=%u division=%u\n",
                (unsigned)L.country,(unsigned)L.comp_id,(unsigned)L.division);
            continue;
        }
        if(ExpandedUniversalCatalog_AddLeague(L.country,L.comp_id,L.division,L.begin_phase,L.end_phase,L.meetings))
            ++s_leagues;
        else{
            ++s_skipped;++s_skip_refused;
            fprintf(stderr,"[first-season] SKIPPED_REFUSED country=%u comp=%u division=%u\n",
                (unsigned)L.country,(unsigned)L.comp_id,(unsigned)L.division);
        }
    }
    fprintf(stderr,"[first-season] LEAGUE_RULES total=%lu added=%lu skipped: no_rule=%lu no_calendar=%lu no_definition=%lu refused=%lu\n",
        (unsigned long)ExpandedUniversalJsonLeagues_Count(),(unsigned long)s_leagues,(unsigned long)s_skip_no_rule,
        (unsigned long)s_skip_no_calendar,(unsigned long)s_skip_no_definition,(unsigned long)s_skip_refused);
    assert(s_skip_refused==0u);                      /* a rule that is complete must be accepted by the catalogue */
    assert(s_leagues+s_skipped==ExpandedUniversalJsonLeagues_Count());
    assert(load_clubs());
    assert(ExpandedUniversalCatalog_Seal());
    {   /* phase 0 (capacity plan): the indexed shared-pool lookup equals the original linear scan for EVERY raw id */
        static TeamFileEx *ref[65536];
        uint32_t i,k,hits=0u;
        clock_t t0,t1=0,t2;
        for(i=0;i<ExpandedUniversalCatalog_RosterCount();++i) {
            const TeamFileEx *t=ExpandedUniversalCatalog_RosterAt(i);
            const uint16_t raw=(uint16_t)(((uint16_t)t->team.countryNumber<<8)|t->team.teamOrdinal);
            if(!ref[raw] && ExpCePool_IsReservedGlobal(World_NativeEnd(),(uint16_t)t->team.globalTeamNumber))
                ref[raw]=(TeamFileEx *)t;
        }
        t0=clock();
        for(k=0;k<65536u;++k) {
            TeamFileEx *got=ExpandedUniversalCatalog_SharedPoolRoster((uint16_t)k);   /* first call builds the index */
            if(k==0u){t1=clock();}
            assert(got==ref[k]);hits+=got!=NULL;
        }
        t2=clock();
        {   /* the ORIGINAL linear scan, for the cost comparison (per lookup) */
            clock_t l0=clock();
            volatile uintptr_t sink=0;(void)sink;
            for(k=0;k<20000u;++k) {
                const uint32_t raw=k&0xffffu;
                for(i=0;i<ExpandedUniversalCatalog_RosterCount();++i) {
                    const TeamFileEx *t=ExpandedUniversalCatalog_RosterAt(i);
                    if((uint16_t)(((uint16_t)t->team.countryNumber<<8)|t->team.teamOrdinal)==raw &&
                       ExpCePool_IsReservedGlobal(World_NativeEnd(),(uint16_t)t->team.globalTeamNumber)){sink=sink+(uintptr_t)t;break;}
                }
            }
            fprintf(stderr,"[pool-index] LINEAR_BASELINE %.1f ns/lookup over %lu clubs (original code path)\n",
                (double)(clock()-l0)*1e9/CLOCKS_PER_SEC/20000.0,(unsigned long)ExpandedUniversalCatalog_RosterCount());
        }
        t2=clock();
        for(k=0;k<20000000u;++k)(void)ExpandedUniversalCatalog_SharedPoolRoster((uint16_t)(k&0xffffu));
        fprintf(stderr,"[pool-index] EQUIVALENT_TO_LINEAR raws=65536 pool_hits=%u clubs=%lu first-call(build)=%.3f ms, 20M indexed lookups=%.1f ms index_bytes=%lu\n",
            hits,(unsigned long)ExpandedUniversalCatalog_RosterCount(),(double)(t1-t0)*1000.0/CLOCKS_PER_SEC,
            (double)(clock()-t2)*1000.0/CLOCKS_PER_SEC,(unsigned long)(65536u*sizeof(uint32_t)));
        (void)t2;
    }
    assert(ExpandedUniversalLive_Start());
}
static int cmp_u64(const void *a,const void *b)
{const uint64_t x=*(const uint64_t *)a,y=*(const uint64_t *)b;return x<y?-1:x>y;}
/* v00.13.388: the first season produced by the real catalog planner must be a complete, valid season:
 * every league plays n*(n-1)*meetings games, every club (n-1)*meetings, nothing after the league window
 * ends, no club twice on one day (any competition), no repeated fixture. Result: [first-season] lines. */
static int group_games_ok(uint32_t size,uint32_t meetings,uint32_t extra,uint32_t games,int complete)
{
    const uint32_t bound=size>1u?(size-1u)*meetings+extra:0u;
    return bound && games && games<=bound && (!complete || games==bound);
}
static int first_phase_end(const ExpCeEdition *e,const ExpCePhaseDef *p,int32_t *end)
{
    ExpandedWorldDate first, last;
    if(!e || !p->has_window || !ExpandedWorld_IndexToDate(e->key.start_day,&first))return 0;
    last=(ExpandedWorldDate){first.year,p->window.last_m,p->window.last_d};
    if(!ExpandedWorld_DateToIndex(last,end))return 0;
    if(*end<e->key.start_day) {
        if(last.year==UINT16_MAX)return 0;
        ++last.year;
        if(!ExpandedWorld_DateToIndex(last,end))return 0;
    }
    return 1;
}
static void verify_first_season(void)
{
    uint32_t i,k,leagues=0u,bad=0u,special=0u,limited=0u,deferred=0u,n=R()->fixture_count;
    uint64_t *cd=(uint64_t *)malloc((size_t)n*2u*sizeof *cd);
    uint32_t m=0u;
    assert(cd);
    assert(group_games_ok(6u,2u,0u,10u,1));
    assert(group_games_ok(6u,2u,0u,9u,0));
    assert(!group_games_ok(6u,2u,0u,11u,0));
    assert(!group_games_ok(6u,2u,0u,9u,1));
    for(i=0;i<n;++i) {
        const ExpandedUniversalFixture *f=&R()->fixtures[i];
        /* Real pre-START history is legal, but must already be played, never due again. */
        if(f->day_index<D(s_start_year,7,1))assert(R()->ledger.entries[i].state==EXP_FIXTURE_PLAYED);
        cd[m++]=((uint64_t)f->home.stable_club<<32)|(uint32_t)f->day_index;
        cd[m++]=((uint64_t)f->away.stable_club<<32)|(uint32_t)f->day_index;
    }
    qsort(cd,m,sizeof *cd,cmp_u64);
    for(i=1u;i<m;++i)assert(cd[i]!=cd[i-1u]);          /* no club twice on a day, in any competition */
    free(cd);
    for(k=0;k<ExpandedUniversalJsonLeagues_Count();++k) {
        ExpandedUniversalJsonLeague L;
        uint32_t comp=0u;
        const ExpCeDef *ldef;
        const ExpCeEdition *first_ed=NULL;
        ExpandedEditionKey first_key={0};
        uint32_t count=0u,per[512]={0},per0[512]={0},cgrp[512]={0};
        uint32_t clubs[512],nc=0u,j,g,gsz[EXP_CE_MAX_GROUPS]={0},gfix[EXP_CE_MAX_GROUPS]={0},before0=0u,sbad=0u;
        uint64_t *pk=malloc((size_t)n*sizeof *pk);uint32_t pkn=0u;
        assert(pk);
        int32_t last=INT32_MIN,last0=INT32_MIN,wlast;
        int special_case=0;
        ExpandedWorldDate wd;
        if(!ExpandedUniversalJsonLeagues_At(k,&L) || !L.has_calendar){free(pk);continue;}
        comp=ExpCe_LeagueCompetitionId(L.country,L.comp_id,L.division);
        {   const uint32_t cid=ExpCe_LeagueCompetitionId(L.country,L.comp_id,L.division);
            for(i=0;i<n;++i) {
                const ExpandedUniversalFixture *f=&R()->fixtures[i];
                uint32_t q;
                if(f->key.edition.competition.stable_competition!=cid)continue;
                if(!count){first_key=f->key.edition;first_ed=ExpCe_Edition(first_key);}
                if(!ExpandedEditionKey_Equal(f->key.edition,first_key))continue;
                ++count;
                if(f->day_index>last)last=f->day_index;
                for(q=0;q<2u;++q) {
                    const uint32_t c=q?f->away.stable_club:f->home.stable_club;
                    for(j=0;j<nc && clubs[j]!=c;++j){}
                    if(j==nc){assert(nc<512u);clubs[nc++]=c;per[j]=per0[j]=cgrp[j]=0;}
                    ++per[j];
                    if(EXP_CE_STAGE_PHASE(f->key.stage)==0u) {          /* first phase: its own format */
                        const uint32_t gg=EXP_CE_STAGE_GROUP(f->key.stage)?EXP_CE_STAGE_GROUP(f->key.stage):1u;
                        if(gg<=EXP_CE_MAX_GROUPS) {
                            if(!per0[j]){cgrp[j]=gg;++gsz[gg-1u];}
                        }
                        ++per0[j];
                    }
                }
                if(EXP_CE_STAGE_PHASE(f->key.stage)==0u) {              /* one fixture once, not once per club */
                    const uint32_t gg=EXP_CE_STAGE_GROUP(f->key.stage)?EXP_CE_STAGE_GROUP(f->key.stage):1u;
                    if(gg<=EXP_CE_MAX_GROUPS)++gfix[gg-1u];
                    if(f->day_index<D(s_start_year,7,1))++before0;
                    if(f->day_index>last0)last0=f->day_index;
                    {   const uint64_t a=f->home.stable_club,b=f->away.stable_club;
                        if(pkn<n)pk[pkn++]=a<b?(a<<32)|b:(b<<32)|a;}
                }
            }
        }
        (void)comp;
        if(!count){++deferred;free(pk);continue;}
        ++leagues;
        {   /* the edition window that starts on/after START; seasons already under way at START (or with extra
             * rounds / regional rules) are reported, not asserted: part of their games are in the past */
            ExpandedWorldDate fd;
            int32_t fidx=0;
            uint16_t yy;
            for(yy=s_start_year;yy<=s_start_year+1u;++yy) {
                fd=(ExpandedWorldDate){yy,L.first_month,L.first_day};
                if(ExpandedWorld_DateToIndex(fd,&fidx) && fidx>=D(s_start_year,7,2))break;
            }
            special_case = (yy>s_start_year+1u || L.extras.rounds || yy!=s_start_year);
            wd=(ExpandedWorldDate){(uint16_t)(yy+L.last_year_offset),L.last_month,L.last_day};
        }
        assert(ExpandedWorld_DateToIndex(wd,&wlast));
        ldef=ExpCe_Definition(comp);
        const uint32_t bad_before=bad;
        if(!ldef) {
            ++bad;
            fprintf(stderr,"[first-season] VIOLATION country=%u comp=%u div=%u definition missing\n",
                    (unsigned)L.country,(unsigned)L.comp_id,(unsigned)L.division);
            continue;
        }
        {   /* the FIRST phase's own format: a single table, a grouped stage or the regular stage of a split.
             * These assertions replace the single-round-robin arithmetic that does not apply to grouped/split
             * seasons; the whole-season check (last date, declared clubs, total games) remains only for a
             * plain single-phase league starting with the season. */
            const ExpCePhaseDef *ph0=&ldef->phases[0];
            const uint32_t groups=ph0->groups?ph0->groups:1u;
            const uint32_t meetings=ph0->meetings?ph0->meetings:(L.meetings?L.meetings:1u);
            uint32_t expected=0u,maxsz=nc;
            if(special_case) {
                /* season already under way at START (or extra rounds): the first season is only the part the
                 * planner can still schedule. Assert what the format still requires: no fixture before START,
                 * every declared club present, never more games than its format allows. */
                /* A partial ordinary round robin may contain fewer matches, but
                 * never more than its OWN group permits. Cross-group/joint/fixed
                 * templates have different arithmetic: report the limited
                 * coverage rather than certifying them with a global RR bound. */
                const int ordinary=!ph0->joint_rounds && !ph0->ntpl_rounds &&
                    !ph0->gspec && !ph0->ncross && !ph0->cross_tpl && !ph0->split_n;
                const uint32_t extras=ph0->extras.rounds;
                if(nc!=L.declared_clubs)sbad|=2u;
                if(ordinary) {
                    uint32_t declared[EXP_CE_MAX_GROUPS]={0},known=0u;
                    if(groups>EXP_CE_MAX_GROUPS || !groups)sbad|=32u;
                    if(first_ed && first_ed->year==ldef->first_year &&
                       ldef->nfirst==L.declared_clubs && groups>1u) {
                        for(g=0u;g<ldef->nfirst;++g) {
                            const uint32_t gg=ldef->first[g].group;
                            if(!gg || gg>groups || gg>EXP_CE_MAX_GROUPS)break;
                            ++declared[gg-1u];
                        }
                        known=(g==ldef->nfirst);
                    }
                    for(g=0u;g<groups && g<EXP_CE_MAX_GROUPS;++g) {
                        if(known) {
                            if(gsz[g]!=declared[g])sbad|=32u;
                        } else {
                            const uint32_t lo=L.declared_clubs/groups,hi=lo+(L.declared_clubs%groups?1u:0u);
                            if(gsz[g]<lo || gsz[g]>hi)sbad|=32u;
                        }
                    }
                    for(j=0;j<nc;++j) {
                        const uint32_t gg=cgrp[j];
                        const uint32_t sz=gg && gg<=groups && gg<=EXP_CE_MAX_GROUPS?gsz[gg-1u]:0u;
                        const int complete=first_ed && !first_ed->partial;
                        if(!group_games_ok(sz,meetings,extras,per0[j],complete))sbad|=4u;
                        if(known) {
                            uint32_t q;
                            for(q=0u;q<ldef->nfirst;++q)
                                if(ldef->first[q].club.stable_club==clubs[j])break;
                            if(q==ldef->nfirst || ldef->first[q].group!=gg)sbad|=32u;
                        }
                    }
                    /* No cross-group fixture in a plain RR. The first
                     * encountered group alone is not proof of membership. */
                    for(i=0u;i<n;++i) {
                        const ExpandedUniversalFixture *f=&R()->fixtures[i];
                        uint32_t h,a,gg;
                        if(!ExpandedEditionKey_Equal(f->key.edition,first_key) ||
                           EXP_CE_STAGE_PHASE(f->key.stage)!=0u)continue;
                        gg=EXP_CE_STAGE_GROUP(f->key.stage);
                        if(!gg)gg=1u;
                        for(h=0u;h<nc && clubs[h]!=f->home.stable_club;++h){}
                        for(a=0u;a<nc && clubs[a]!=f->away.stable_club;++a){}
                        if(h==nc || a==nc || cgrp[h]!=gg || cgrp[a]!=gg)sbad|=32u;
                    }
                    ++special;
                } else {
                    ++limited;
                    for(j=0;j<nc;++j)if(!per0[j])sbad|=4u;
                    fprintf(stderr,"[first-season] LIMITED_FORMAT country=%u comp=%u div=%u: separate template witness required\n",
                        (unsigned)L.country,(unsigned)L.comp_id,(unsigned)L.division);
                }
                {   /* no pairing more often than the format asks, even in the part already played */
                    uint32_t q2,run=1u;
                    qsort(pk,pkn,sizeof *pk,cmp_u64);
                    for(q2=1u;q2<pkn;++q2) {
                        if(pk[q2]==pk[q2-1u])++run;
                        else run=1u;
                        if(run>(uint32_t)meetings+(ordinary && extras?1u:0u)){sbad|=16u;break;}
                    }
                }
                if(ordinary && ph0->has_window && last0!=INT32_MIN) {
                    int32_t end;
                    if(!first_phase_end(first_ed,ph0,&end) || last0>end)sbad|=64u;
                }
                if(sbad)++bad;
            } else {
                if(groups==1u) {
                    expected=nc*(nc-1u)/2u*meetings;
                    for(j=0;j<nc;++j)if(per0[j]!=(nc-1u)*meetings)++bad;
                } else {
                    for(g=0;g<groups && g<EXP_CE_MAX_GROUPS;++g) {
                        if(gsz[g]<2u)continue;
                        expected+=gsz[g]*(gsz[g]-1u)/2u*meetings;
                    }
                    for(j=0;j<nc;++j) {
                        const uint32_t gg=cgrp[j]?cgrp[j]-1u:0u;
                        if(!cgrp[j] || gsz[gg]<2u || per0[j]!=(gsz[gg]-1u)*meetings)++bad;
                    }
                }
                if(!L.extras.rounds && expected) {   /* exact phase-0 games of the stated format */
                    uint32_t sum=0u;
                    for(g=0;g<groups && g<EXP_CE_MAX_GROUPS;++g)sum+=gfix[g];
                    if(sum!=expected)++bad;
                } else if(L.extras.rounds) {        /* extra rounds: equal club counts, every pair within the limit */
                    uint32_t first_count=per0[0];int equal=1;
                    for(j=1;j<nc;++j)if(per0[j]!=first_count)equal=0;
                    if(!equal || count!=nc*first_count/2u)++bad;
                }
                if(ph0->has_window && last0!=INT32_MIN) {
                    int32_t end;
                    if(!first_phase_end(first_ed,ph0,&end) || last0>end)++bad;
                }
                if(ldef->nphases==1u && !ph0->split_n) {
                    if(nc!=L.declared_clubs || count!=nc*(nc-1u)*meetings/2u || last>wlast)++bad;
                } else ++special;
                if(groups==1u && nc!=L.declared_clubs)++bad;
            }
            if(nc!=L.declared_clubs || bad!=bad_before) {
                static unsigned shown;
                if(shown++<60u)
                    fprintf(stderr,"[first-season] FORMAT country=%u comp=%u div=%u clubs=%u declared=%u "
                            "phase0_games=%u expected=%u groups=%u special=%d sbad=%u before=%u\n",
                            (unsigned)L.country,(unsigned)L.comp_id,(unsigned)L.division,(unsigned)nc,
                            (unsigned)L.declared_clubs,(unsigned)gfix[0],(unsigned)expected,(unsigned)groups,
                            special_case,(unsigned)sbad,(unsigned)before0);
            }
        }
        if(s_start_year==2026u && L.country==20u && L.comp_id==61u && L.division>=2u && L.division<=4u) {   /* Serie C: official 2026/27 reference */
            assert(nc==20u);
            for(j=0;j<nc;++j)assert(per0[j]==38u);
            assert(count==380u*(ldef->phases[0].groups?ldef->phases[0].groups:1u));
            assert(last==D(2027,4,25));
        }
        free(pk);
    }
    fprintf(stderr,"[first-season] real catalog planner: leagues inspected=%u violations=%u; grouped/split or under-way own-format checks=%u; limited template checks=%u; no initial fixtures=%u; Serie C 380 games/group, 38/club, ends 2027-04-25\n",
           (unsigned)leagues,(unsigned)bad,(unsigned)special,(unsigned)limited,(unsigned)deferred);
    assert(leagues>0u && bad==0u);
}
static const ExpCeEdition *edition_of(uint32_t comp,uint16_t year)
{
    uint32_t i;
    for(i=0;i<ExpCe_EditionCount();++i) {
        const ExpCeEdition *e=ExpCe_EditionAt(i);
        if(e->key.competition.stable_competition==comp && e->year==year)return e;
    }
    return NULL;
}
static __attribute__((unused)) int has(const ExpCeEdition *e,uint32_t slot)
{
    uint32_t i;
    for(i=0;e && i<e->nentrants;++i)if(e->entrants[i].club.stable_club==((44u<<16)|slot))return 1;
    return 0;
}
static void setup(void)
{
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    free(s_ran);s_ran=NULL;s_ran_cap=0u;
    s_ran_n=s_dupes=0u;
    /* Load manifest before real definitions/catalog, as in the runtime. */
    {
        char path[1024];
        FILE *f=fopen(swos_data_path("data_json/worlds/2627/competitions/team_files.json",path,sizeof path),"rb");
        long size=0;
        char *data;
        WorldManifestReport report={0};
        assert(f && !fseek(f,0,SEEK_END) && (size=ftell(f))>0 && size<INT32_MAX && !fseek(f,0,SEEK_SET));
        data=(char *)malloc((size_t)size+1u);assert(data);
        assert(fread(data,1,(size_t)size,f)==(size_t)size);fclose(f);
        data[size]=0;WorldManifest_Reset();
        assert(WorldManifest_Apply(data,(int)size,&report));free(data);
    }
    assert(ExpandedUniversalJsonLeagues_Load());
    assert(ExpCe_BuildWorldDefinitions(WORLD_2627)>0);
    first_seasons();
    assert(R()->scheduler.clock.day_index==D(s_start_year,7,1));
    assert(s_leagues>0u);
    /* ExpandedUniversalLive_Start already began the CE world exactly as the runtime does (no second begin) */
    verify_first_season();
    if(s_start_year==2026u)ecu_start_check();
}
#define SUPERCOPPA 1310978u
static uint32_t it_comp(uint32_t div){return ExpCe_LeagueCompetitionId(20u,61u,(uint8_t)div);}
static int is_it(uint32_t c)
{
    uint32_t d;
    if(c==SUPERCOPPA)return 1;
    for(d=0u;d<14u;++d)if(c==it_comp(d))return 1;
    return 0;
}
/* signature of the whole CE state */
static uint64_t sig(void)
{
    uint64_t h=UINT64_C(14695981039346656037);
    uint32_t i,k;
    for(i=0;i<ExpCe_EditionCount();++i) {
        const ExpCeEdition *x=ExpCe_EditionAt(i);
#define MIX(v) do{h^=(uint64_t)(v);h*=UINT64_C(1099511628211);}while(0)
        MIX(x->key.competition.stable_competition);MIX(x->year);MIX(x->state);MIX(x->block);
        MIX(x->nentrants);MIX(x->nfinal);MIX(x->nregular);MIX(x->phase);MIX(x->successor);MIX(x->expiry_day);
        for(k=0;k<x->nentrants;++k)MIX(x->entrants[k].club.stable_club);
        for(k=0;k<x->nfinal;++k)MIX(x->final_order[k]);
        for(k=0;k<x->nregular;++k)MIX(x->regular_order[k]);
#undef MIX
    }
    return h;
}
/* gate progress / time profile (counter printed per month) */
static double g_emit,g_validate,g_restore,g_sig,g_run;
static double wall_ms(void){return (double)clock()*1000.0/(double)CLOCKS_PER_SEC;}
static ExpCeEdition *s_snap;static uint32_t s_snap_n,s_post_restore_changes;
static void save_restore(void)
{
    static char disk[1<<26];
    int len;
    double t0=wall_ms();
    const uint64_t before=sig();
    {   uint32_t i;
        s_snap_n=ExpCe_EditionCount();
        s_snap=(ExpCeEdition *)realloc(s_snap,(s_snap_n?s_snap_n:1u)*sizeof *s_snap);
        for(i=0;i<s_snap_n;++i)s_snap[i]=*ExpCe_EditionAt(i);
    }
    const int32_t today=R()->scheduler.clock.day_index;
    g_sig+=wall_ms()-t0;t0=wall_ms();
    assert(Expanded_AutoCareer_SaveChecked("it-cycle"));
    g_emit+=wall_ms()-t0;t0=wall_ms();
    assert(s_disk_len<(int)sizeof disk-1);
    memcpy(disk,s_disk,(size_t)s_disk_len);len=s_disk_len;disk[len]=0;
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    assert(ExpandedUniversalJsonLeagues_Load());
    assert(ExpCe_BuildWorldDefinitions(WORLD_2627)>0);
    assert(ExpandedUniversal_CarValidate(disk,len));
    g_validate+=wall_ms()-t0;t0=wall_ms();
    assert(ExpandedUniversal_CarRestore(disk,len));
    {   char *hex=ExpandedUniversal_CarTakeLifecycle();
        assert(hex && ExpCe_DecodeHex(hex,strlen(hex),WORLD_2627));free(hex);
    }
    /* codec identity: the decoded state equals the saved one */
    if(sig()!=before) {
        uint32_t i,shown=0u;
        printf("[world] DIGEST_MISMATCH_AFTER_DECODE editions_now=%lu saved=%lu\n",
               (unsigned long)ExpCe_EditionCount(),(unsigned long)s_snap_n);
        for(i=0;i<ExpCe_EditionCount() && i<s_snap_n && shown<10u;++i) {
            const ExpCeEdition *x=ExpCe_EditionAt(i);
            const ExpCeEdition *o=&s_snap[i];
            if(x->state!=o->state || x->block!=o->block || x->phase!=o->phase || x->successor!=o->successor ||
               x->expiry_day!=o->expiry_day || x->nentrants!=o->nentrants || x->nfinal!=o->nfinal ||
               x->nregular!=o->nregular || x->year!=o->year) {
                printf("[world]  diff comp=%u year=%u/%u state=%d/%d block=%d/%d phase=%d/%d succ=%ld/%ld expiry=%ld/%ld ent=%u/%u fin=%u/%u reg=%u/%u\n",
                    (unsigned)x->key.competition.stable_competition,(unsigned)o->year,(unsigned)x->year,
                    (int)o->state,(int)x->state,(int)o->block,(int)x->block,(int)o->phase,(int)x->phase,
                    (long)o->successor,(long)x->successor,(long)o->expiry_day,(long)x->expiry_day,
                    (unsigned)o->nentrants,(unsigned)x->nentrants,(unsigned)o->nfinal,(unsigned)x->nfinal,
                    (unsigned)o->nregular,(unsigned)x->nregular);
                ++shown;
            }
        }
        assert(0);
    }
    {   const int changed=ExpCe_ValidateAfterRestore(R(),&H);
        assert(changed>=0);
        if(changed)++s_post_restore_changes;
    }
    g_restore+=wall_ms()-t0;
    assert(R()->scheduler.clock.day_index==today);
}
static uint32_t rank_at(const ExpCeEdition *e,uint32_t i)
{return e->nregular?(i<e->nregular?e->regular_order[i]:0u):(i<e->nfinal?e->final_order[i]:0u);}
static const ExpCeEdition *latest_of(uint32_t comp)
{
    const ExpCeEdition *best=NULL;
    uint32_t i;
    for(i=0;i<ExpCe_EditionCount();++i) {
        const ExpCeEdition *x=ExpCe_EditionAt(i);
        if(x->key.competition.stable_competition==comp && (!best || x->key.start_day>best->key.start_day))best=x;
    }
    return best;
}
static int has_key(const ExpCeEdition *e,uint32_t club)
{
    uint32_t i;
    for(i=0;e && i<e->nentrants;++i)if(e->entrants[i].club.stable_club==club)return 1;
    return 0;
}
static unsigned s_checks,s_restores,s_moves;
static uint32_t ce_end_year(void)
{
    const char *e=getenv("SWOS_CE_YEARS");
    const long n=e?strtol(e,NULL,10):3L;
    return s_start_year+(uint32_t)(n>=1L && n<=200L?n:3L);
}
/* Argentine cups: field sizes and distinct clubs of every drawn edition; the two continental
 * records never share a club. */
static void check_argentina_cups(void)
{
    static const struct {uint32_t id,lo,hi;} want[]={
        {2924546u,64u,64u},{2924802u,2u,3u},{2925058u,2u,2u},{2925314u,2u,2u},{2925570u,3u,3u},
        {2925826u,6u,6u},{2926082u,6u,6u}};
    uint32_t i,j,a,b,seen[7]={0};
    for(i=0u;i<ExpCe_EditionCount();++i) {
        const ExpCeEdition *x=ExpCe_EditionAt(i);
        for(j=0u;j<7u && x->def_id!=want[j].id;++j){}
        if(j==7u || !x->nentrants)continue;
        assert(!x->block && x->nentrants>=want[j].lo && x->nentrants<=want[j].hi);
        for(a=0u;a<x->nentrants;++a)for(b=0u;b<a;++b)
            assert(x->entrants[a].club.stable_club!=x->entrants[b].club.stable_club);
        ++seen[j];
        if(x->def_id==2926082u)for(b=0u;b<ExpCe_EditionCount();++b) {
            const ExpCeEdition *l=ExpCe_EditionAt(b);
            uint32_t c;
            if(l->def_id!=2925826u || l->year!=x->year)continue;
            for(a=0u;a<x->nentrants;++a)for(c=0u;c<l->nentrants;++c)
                assert(x->entrants[a].club.stable_club!=l->entrants[c].club.stable_club);
        }
    }
    for(j=0u;j<7u;++j)assert(seen[j]);
    puts("CE_ARGENTINA_CUPS_FIELDS=PASS");
}
int main(void)
{
    uint32_t i,y,m,max_fix=0u,end_y,blocked=0u,first_blocks=0u;
    {   const char *qm=getenv("SWOS_CE_QUICK_MONTHS");
        g_quick_months=(getenv("SWOS_CE_QUICK") && qm)?(unsigned)atoi(qm):0u;
    }
    {   const char *sy=getenv("SWOS_CE_START_YEAR");
        if(sy && *sy) {
            char *end=NULL;
            const long year=strtol(sy,&end,10);
            if(*end || year<2026L || year>2098L){fputs("invalid CE start year\n",stderr);return 2;}
            s_start_year=(uint16_t)year;
        }
    }
    end_y=ce_end_year();
    if(end_y>2200u){fputs("CE horizon beyond civil date range\n",stderr);return 2;}
    setup();
    if(getenv("SWOS_CE_SNAPSHOT_ONLY")) {
        printf("[world] SNAPSHOT_ONLY definitions=%lu\n",(unsigned long)ExpCe_DefinitionCount());
        return 0;
    }
    if(s_start_year!=2026u)puts("CE_2026_CATALOGUE_SPECIFIC_WITNESSES=NOT_APPLICABLE_TO_NEW_CUTOFF");
    printf("[world] leagues=%u skipped=%u fixtures=%lu definitions=%lu\n",(unsigned)s_leagues,(unsigned)s_skipped,
           (unsigned long)R()->fixture_count,(unsigned long)ExpCe_DefinitionCount());
    for(y=s_start_year;y<=end_y && !(g_quick_months && s_checks>=g_quick_months);++y)
      for(m=(y==s_start_year?8u:1u);m<=12u && !(y==end_y && m>7u);++m) {
        if(g_quick_months && s_checks>=g_quick_months)break;
        const double tr0=wall_ms();
        run_until(D((int)y,(int)m,1));
        g_run+=wall_ms()-tr0;
        assert(ExpandedUniversal_ValidateRestore(R()) && s_dupes==0u);
        if(R()->fixture_count>max_fix)max_fix=R()->fixture_count;
        {   /* v00.13.388 diagnostic: SWOS_CE_DUMP_COMP=<id> prints every fixture of that competition once, dated */
            static int32_t dumped=INT32_MIN;
            const char *dc=getenv("SWOS_CE_DUMP_COMP");
            if(dc && dc[0]) {
                const uint32_t want=(uint32_t)strtoul(dc,NULL,10);
                const int32_t today=D((int)y,(int)m,1);
                uint32_t q;
                for(q=0;q<R()->fixture_count;++q) {
                    const ExpandedUniversalFixture *f=&R()->fixtures[q];
                    ExpandedWorldDate dd;
                    if(f->key.edition.competition.stable_competition!=want || f->day_index<=dumped || f->day_index>=today)continue;
                    if(!ExpandedWorld_IndexToDate(f->day_index,&dd))continue;
                    printf("[dump] comp=%u phase=%u %04u-%02u-%02u %lu-%lu\n",(unsigned)want,(unsigned)EXP_CE_STAGE_PHASE(f->key.stage),
                           (unsigned)dd.year,(unsigned)dd.month,(unsigned)dd.day,
                           (unsigned long)f->home.stable_club,(unsigned long)f->away.stable_club);
                }
                if(y==s_start_year && m==9u) {   /* fixtures of the competition as planned at the start of the season */
                    uint32_t cnt=0u;int32_t lo=INT32_MAX,hi=INT32_MIN;
                    for(q=0;q<R()->fixture_count;++q) {
                        const ExpandedUniversalFixture *f=&R()->fixtures[q];
                        if(f->key.edition.competition.stable_competition!=want)continue;
                        ++cnt;if(f->day_index<lo)lo=f->day_index;if(f->day_index>hi)hi=f->day_index;
                    }
                    if(cnt) {
                        ExpandedWorldDate d1={0},d2={0};
                        (void)ExpandedWorld_IndexToDate(lo,&d1);(void)ExpandedWorld_IndexToDate(hi,&d2);
                        printf("[planned] comp=%u fixtures=%u first=%04u-%02u-%02u last=%04u-%02u-%02u\n",(unsigned)want,(unsigned)cnt,
                               (unsigned)d1.year,(unsigned)d1.month,(unsigned)d1.day,(unsigned)d2.year,(unsigned)d2.month,(unsigned)d2.day);
                    }
                }
                dumped=today-1;
            }
        }
        {   /* v00.13.388 diagnostic: SWOS_CE_DUMP_DAY=YYYY-MM-DD prints, once, every fixture planned on that day */
            const char *dd=getenv("SWOS_CE_DUMP_DAY");
            static int done_day;
            unsigned yy2=0,mm2=0,dd2=0;
            if(dd && !done_day && y==s_start_year && m==9u && sscanf(dd,"%u-%u-%u",&yy2,&mm2,&dd2)==3) {
                int32_t idx=D((int)yy2,(int)mm2,(int)dd2);
                uint32_t q;
                done_day=1;
                for(q=0;q<R()->fixture_count;++q) {
                    const ExpandedUniversalFixture *f=&R()->fixtures[q];
                    if(f->day_index==idx)
                        printf("[day] %s comp=%u %lu-%lu\n",dd,(unsigned)f->key.edition.competition.stable_competition,
                               (unsigned long)f->home.stable_club,(unsigned long)f->away.stable_club);
                }
            }
        }
        blocked=0u;
        for(i=0;i<ExpCe_EditionCount();++i) {
            const ExpCeEdition *x=ExpCe_EditionAt(i);
            if(!x->block)continue;
            ++blocked;
            if(first_blocks<20u){++first_blocks;
                printf("[world] BLOCKED comp=%u year=%u block=%d why=%s at %u-%02u\n",(unsigned)x->key.competition.stable_competition,
                       (unsigned)x->year,(int)x->block,x->why,(unsigned)y,(unsigned)m);}
        }
        if(m==7u)printf("[world] %u-07 fixtures=%lu archive=%lu editions=%lu blocked=%u\n",(unsigned)y,
            (unsigned long)R()->fixture_count,(unsigned long)ExpandedUniversal_ArchiveCount(),
            (unsigned long)ExpCe_EditionCount(),(unsigned)blocked);
        ++s_checks;
        {   /* SAVE/CONTINUE costs most of the run: the import check does it every few months */
            static unsigned every;
            if(!every){const char *e=getenv("SWOS_CE_RESTORE_EVERY");every=e?(unsigned)atoi(e):1u;if(!every)every=1u;}
            if(s_checks%every==0u){save_restore();++s_restores;}
        }
        {   const unsigned total=g_quick_months?g_quick_months:(end_y-s_start_year)*12u,done=s_checks;
            printf("[gate] progress %u/%u months (%u-%02u) | run %.1fs  save-emit %.1fs  validate %.1fs  restore %.1fs  digest %.1fs\n",
                   done,total,(unsigned)y,(unsigned)m,g_run/1000.0,g_emit/1000.0,g_validate/1000.0,g_restore/1000.0,g_sig/1000.0);
            fflush(stdout);
        }
      }
    printf("[world] checks=%u restores=%u post_restore_revalidation_changes=%u dupes=%u seasons=%u max_fixtures=%u blocked_now=%u\n",
           s_checks,s_restores,s_post_restore_changes,s_dupes,(unsigned)(end_y-s_start_year),(unsigned)max_fix,(unsigned)blocked);
    /* Every CE definition builds the viewer, and actual native and
     * manifest identities use the SAME resolver as both WORLD callbacks.
     * SDL callbacks, layout and gameplay are not exercised here. */
    uint32_t v_defs=0u,v_built=0u,v_region_conf=0u,v_routes=0u,v_route_failed=0u;
    char v_failed[4096]="";
    if(!getenv("SWOS_CE_QUICK")) {
        char title[96];
        for(i=0;i<ExpCe_DefinitionCount();++i) {
            const ExpCeDef *d=ExpCe_DefinitionAt(i);
            uint32_t k;
            if(!d)continue;
            ++v_defs;
            int route=1,checked=0;
            if(d->origin==EXP_CE_ORIGIN_LEAGUE){
                checked=1;
                route=ExpCeViewer_ResolveNative(d->country,0u,d->comp_id,d->division)==d->id;
            }
            if(d->viewer_native_id_plus_one){
                checked=1;
                route=route && ExpCeViewer_ResolveNative(d->country,1u,
                          (uint8_t)(d->viewer_native_id_plus_one-1u),0xffffu)==d->id;
            }
            for(uint32_t c=0u;c<WorldManifest_CountryCount();++c) {
                const WorldManifestCountry *mc=WorldManifest_Country(c);
                for(unsigned div=0u;mc && div<mc->ndivisions;++div)
                    if(mc->competition[div]==d->id) {
                        checked=1;
                        route=route && ExpCeViewer_ResolveNative(mc->number,0u,0u,(uint16_t)div)==d->id;
                    }
            }
            if(checked){++v_routes;if(!route)++v_route_failed;}
            if(ExpCeViewer_TestBuild(d->id,title,sizeof title)>0u && route)++v_built;
            else {
                assert(strlen(v_failed)+24u<sizeof v_failed);
                snprintf(v_failed+strlen(v_failed),sizeof v_failed-strlen(v_failed),"%s%lu",v_failed[0]?",":"",(unsigned long)d->id);
            }
            for(k=0;k<i;++k) {
                const ExpCeDef *o=ExpCe_DefinitionAt(k);
                if(o && d->viewer_region && o->viewer_region==d->viewer_region && o->viewer_region_slot==d->viewer_region_slot &&
                   o->world==d->world && o->family!=d->family && o->id!=d->family && d->id!=o->family)++v_region_conf;
            }
        }
    }
    {   /* machine-readable gate report for tools/data_compiler (one entry per
         * competition: editions created/completed/archived/blocked + reason) */
        const char *rp=getenv("SWOS_CE_GATE_REPORT");
        FILE *o=rp&&rp[0]?fopen(rp,"w"):NULL;
        if(o) {
            uint32_t k,done=0u;
            fprintf(o,"{\"schema\":\"ce-gate-1\",\"startYear\":%u,\"leagues\":%u,\"skipped\":%u,\"definitions\":%lu,\"seasons\":%u,"
                      "\"checks\":%u,\"restores\":%u,\"dupes\":%u,\"revalidationChanges\":%u,\"maxFixtures\":%u,"
                      "\"archive\":%lu,\"viewer\":{\"definitions\":%u,\"built\":%u,\"regionConflicts\":%u,\"routes\":%u,\"routeFailed\":%u,\"failed\":\"%s\"},\"competitions\":[",(unsigned)s_start_year,(unsigned)s_leagues,(unsigned)s_skipped,
                    (unsigned long)ExpCe_DefinitionCount(),(unsigned)(end_y-s_start_year),s_checks,s_restores,s_dupes,
                    s_post_restore_changes,(unsigned)max_fix,(unsigned long)ExpandedUniversal_ArchiveCount(),
                    (unsigned)v_defs,(unsigned)v_built,(unsigned)v_region_conf,(unsigned)v_routes,(unsigned)v_route_failed,v_failed);
            for(i=0;i<ExpCe_DefinitionCount();++i) {
                const ExpCeDef *d=ExpCe_DefinitionAt(i);
                uint32_t eds=0u,comp=0u,arch=0u,blk=0u;
                const char *why="";
                for(k=0;k<ExpCe_EditionCount();++k) {
                    const ExpCeEdition *x=ExpCe_EditionAt(k);
                    if(x->key.competition.stable_competition!=d->id)continue;
                    ++eds;
                    if(x->state>=EXP_CE_ED_COMPLETED)++comp;
                    if(x->state==EXP_CE_ED_ARCHIVED)++arch;
                    if(x->block){++blk;why=x->why;}
                }
                fprintf(o,"%s{\"id\":%lu,\"name\":\"",done?",":"",(unsigned long)d->id);
                for(k=0;d->name[k];++k)if(d->name[k]!='"' && d->name[k]!='\\' && (unsigned char)d->name[k]>=32u)fputc(d->name[k],o);
                fprintf(o,"\",\"editions\":%u,\"completed\":%u,\"archived\":%u,\"blocked\":%u,\"why\":\"",eds,comp,arch,blk);
                for(k=0;why[k];++k)if(why[k]!='"' && why[k]!='\\' && (unsigned char)why[k]>=32u)fputc(why[k],o);
                fputs("\",\"edition_details\":[",o);
                {
                    uint32_t z,nd=0u;
                    for(z=0u;z<ExpCe_EditionCount();++z) {
                        const ExpCeEdition *x=ExpCe_EditionAt(z);
                        if(x->key.competition.stable_competition!=d->id)continue;
                        fprintf(o,"%s{\"year\":%u,\"start_day\":%ld,\"sequence\":%u,\"state\":%u,"
                                  "\"blocked\":%u,\"partial\":%u,\"entrants\":%u,\"final\":%u}",
                                nd++?",":"",(unsigned)x->year,(long)x->key.start_day,(unsigned)x->key.sequence,
                                (unsigned)x->state,(unsigned)x->block,(unsigned)x->partial,
                                (unsigned)x->nentrants,(unsigned)x->nfinal);
                    }
                }
                fputs("]",o);
                if(s_start_year==2026u && end_y>=2028u) {
                    for(k=0u;k<5u;++k)if(d->id==ecu_ids[k]) {
                        fprintf(o,",\"format_witness_2027\":%u",(unsigned)((ecu_seen>>k)&1u));
                        break;
                    }
                }
                if(s_start_year==2026u && end_y>=2028u && d->id==ecu_ids[1])fprintf(o,",\"rules_witness_2026_2027\":%u",ecu_b_start && ecu_b_carry?1u:0u);
                if(s_start_year==2026u && end_y>=2028u && d->id==ecu_ids[2])fprintf(o,",\"rules_witness_2026_2027\":%u",ecu_c_rank==3u?1u:0u);
                fputs("}",o);
                ++done;
            }
            fputs("]}\n",o);
            fclose(o);
        }
    }
    {   /* v00.13.388 diagnostic: SWOS_CE_DUMP_EDITIONS=<id>[,<id>] prints, per edition of those competitions, how every
         * entrant got there (source kind and source competition): promotions, relegations, playoff winner */
        const char *de=getenv("SWOS_CE_DUMP_EDITIONS");
        if(de && de[0]) {
            uint32_t k;
            for(k=0;k<ExpCe_EditionCount();++k) {
                const ExpCeEdition *x=ExpCe_EditionAt(k);
                char tag[24];
                uint32_t q;
                snprintf(tag,sizeof tag,"%lu",(unsigned long)x->key.competition.stable_competition);
                if(!strstr(de,tag))continue;
                printf("[edition] comp=%s year=%u state=%d entrants=%u final=%u |",tag,(unsigned)x->year,(int)x->state,
                       (unsigned)x->nentrants,(unsigned)x->nfinal);
                for(q=0;q<x->nentrants && q<4u+0u;++q)(void)0;
                {   unsigned cnt[64][2]={{0}};unsigned nk=0,z;
                    for(q=0;q<x->nentrants;++q) {
                        for(z=0;z<nk && !(cnt[z][0]==x->entrants[q].source*100000u+(x->entrants[q].from_competition&0xffffu) && 1);++z){}
                        if(z==nk && nk<64u){cnt[nk][0]=x->entrants[q].source*100000u+(x->entrants[q].from_competition&0xffffu);cnt[nk][1]=0;++nk;}
                        if(z<64u)++cnt[z][1];
                    }
                    for(z=0;z<nk;++z)printf(" src%u/from%u=%u",cnt[z][0]/100000u,cnt[z][0]%100000u,cnt[z][1]);
                }
                for(q=0;q<x->nentrants;++q)
                    if(x->entrants[q].source==EXP_CE_SRC_PROMOTED)
                        printf(" promoted=%lu",(unsigned long)x->entrants[q].club.stable_club);
                if(x->nfinal)printf(" winner=%lu",(unsigned long)x->final_order[0]);
                printf("\n");
            }
        }
    }
    if(!g_quick_months) {
        if(s_start_year==2026u)check_argentina_cups();
        if(s_start_year==2026u && ExpCe_Definition(HISTORICAL_WC_2026_ID))
            assert(s_wc_archived==1u && s_wc_due==25u);
    }
    if(s_start_year==2026u && end_y>=2028u && ExpCe_Definition(ecu_ids[3])) {
        printf("CE_ECU_2027_WITNESSES mask=%u expected=31\n",(unsigned)ecu_seen);
        /* Standalone QA fails on a missing witness. The machine-readable
         * comparison gate reports it per ID so a known incomplete baseline
         * can be compared with the corrected candidate, never passed as ECU. */
        const char *rp=getenv("SWOS_CE_GATE_REPORT");
        if(!rp || !rp[0]){assert(ecu_seen==31u);if(ecu_v431())assert(ecu_b_start && ecu_b_carry && ecu_c_rank==3u);}
    }
    printf("CE_AMAZONENSE_SAME_CLUB_WALKOVER walkover_editions=%u normal_editions=%u\n",(unsigned)s_am_walk,(unsigned)s_am_normal);
    if(s_start_year==2026u && end_y-s_start_year>=2u)assert(s_am_walk>=1u && s_am_normal>=1u);
    puts("CE_WORLD_CYCLE_REAL_CATALOGUE_SAVE_CONTINUE_DIGEST_ANTI_REPLAY=PASS (blocked editions reported, not asserted)");
    puts("OG_QUICK_50HZ_WINDOWS_GAMEPLAY=NOT_TESTED");
    return 0;
}

