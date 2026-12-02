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
uint8_t World_FileCountry(uint8_t f){return f;}
uint16_t World_Slot(uint8_t f,uint8_t o){(void)f;return o;}
uint16_t World_SlotTeam(uint8_t c,uint16_t slot){return (uint16_t)(((uint16_t)c<<8)|slot);}
uint16_t World_FirstYear(void){return 2026u;}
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

/* ---- capacity plan phase 1: synthetic catalogues of 5,000 and 10,000 clubs (STRESS scenarios, not limits) ---- */
#include <time.h>
#include "world_manifest.h"
static double ms(clock_t a){return (double)(clock()-a)*1000.0/CLOCKS_PER_SEC;}
static void build(uint32_t n)
{
    uint32_t i,dups=0,fails=0;
    clock_t t0;
    ExpandedUniversalCatalog_Reset();
    assert(ExpandedUniversalCatalog_Begin());
    {   /* a well-formed TeamFileEx per club: file = 1 + i/256 (a distinct country each), ordinal = i%256 */
        TeamFileEx *t=(TeamFileEx *)calloc(1,sizeof *t);
        t0=clock();
        for(i=0;i<n;++i) {
            memset(t,0,sizeof *t);
            t->team.countryNumber=(uint8_t)(1u+i/256u);
            t->team.teamOrdinal=(uint8_t)(i%256u);
            t->team.globalTeamNumber=(int16_t)(2629u+i);
            t->team.league=0;
            if(!ExpandedUniversalCatalog_AddClub(t))++fails;
        }
        {   /* every club added twice: all refused as duplicates, none lost */
            clock_t t1=clock();
            for(i=0;i<n;++i) {
                memset(t,0,sizeof *t);
                t->team.countryNumber=(uint8_t)(1u+i/256u);
                t->team.teamOrdinal=(uint8_t)(i%256u);
                t->team.globalTeamNumber=(int16_t)(2629u+i);
                if(ExpandedUniversalCatalog_AddClub(t))++dups;
            }
            fprintf(stderr,"[capacity] %lu clubs: AddClub %.1f ms, %lu duplicate re-adds %.1f ms (accepted=%lu failed=%lu)\n",
                (unsigned long)n,(double)(t1-t0)*1000.0/CLOCKS_PER_SEC,(unsigned long)n,ms(t1),(unsigned long)dups,(unsigned long)fails);
        }
        assert(fails==0u && dups==0u && ExpandedUniversalCatalog_RosterCount()==n);
        free(t);
    }
    {   /* lookups by key and by raw id on the unsealed/sealed catalogue */
        clock_t t2=clock();
        volatile uintptr_t sink=0;
        (void)sink;
        for(i=0;i<n;++i) {
            ExpandedClubKey k;
            TeamFileEx probe={0};
            probe.team.countryNumber=(uint8_t)(1u+i/256u);probe.team.teamOrdinal=(uint8_t)(i%256u);
            assert(ExpandedUniversalCatalog_KeyOf(&probe,&k));
            assert(ExpandedUniversalCatalog_Roster(k)!=NULL);
            assert(ExpandedUniversalCatalog_RosterByRaw((uint16_t)(((uint16_t)probe.team.countryNumber<<8)|probe.team.teamOrdinal))!=NULL);
        }
        fprintf(stderr,"[capacity] %lu clubs: key+raw lookups %.1f ms total (%.0f ns/club); shared-pool lookup of a non-pool raw: ",
            (unsigned long)n,ms(t2),ms(t2)*1e6/n);
        t2=clock();
        for(i=0;i<1000000u;++i)(void)ExpandedUniversalCatalog_SharedPoolRoster((uint16_t)(i&0xffffu));
        fprintf(stderr,"%.1f ns\n",ms(t2)*1e6/1000000.0);
    }
}
int main(void)
{
    build(2375u);build(5000u);build(10000u);
    {   /* phase 3: a guest record that is an ALIAS of a real-country club is not a second club */
        static const char man[]="{\"aliases\":[{\"from\":\"187:3\",\"to\":\"99:1\"}]}";
        TeamFileEx *real=(TeamFileEx *)calloc(1,sizeof *real),*guest=(TeamFileEx *)calloc(1,sizeof *guest);
        ExpandedClubKey kr={0},kg={0};
        ExpandedUniversalCatalog_Reset();assert(ExpandedUniversalCatalog_Begin());
        real->team.countryNumber=99;real->team.teamOrdinal=0;real->team.globalTeamNumber=2629;
        guest->team.countryNumber=187;guest->team.teamOrdinal=2;guest->team.globalTeamNumber=2315;
        WorldManifest_Reset();
        assert(WorldManifest_Apply(man,(int)strlen(man),NULL));
        assert(ExpandedUniversalCatalog_AddClub(real) && ExpandedUniversalCatalog_RosterCount()==1u);
        assert(ExpandedUniversalCatalog_AddClub(guest) && ExpandedUniversalCatalog_RosterCount()==1u);   /* not added twice */
        { int a1=ExpandedUniversalCatalog_KeyOf(real,&kr),a2=ExpandedUniversalCatalog_KeyOf(guest,&kg); fprintf(stderr,"[dbg] %d %d\n",a1,a2); assert(a1 && a2);}
        assert(ExpandedUniversalCatalog_Roster(kg)==ExpandedUniversalCatalog_Roster(kr) && ExpandedUniversalCatalog_Roster(kr)!=NULL);
        WorldManifest_Reset();                                          /* without the alias it is a club of its own */
        assert(ExpandedUniversalCatalog_AddClub(guest) && ExpandedUniversalCatalog_RosterCount()==2u);
        free(real);free(guest);
        fprintf(stderr,"[capacity] ALIAS one identity, one roster: PASS\n");
    }
    puts("CAPACITY_SYNTHETIC_CATALOG_5K_10K=PASS (isolated, synthetic; not a gameplay measurement)");
    return 0;
}
int Expanded_AutoCareer_SaveChecked(const char *reason){(void)reason;return 1;}

/* world_manifest.c registers ranges through world.c; these isolated tests mock the registry */
int World_ExtRegister(uint8_t f,uint16_t n){(void)f;(void)n;return 1;}
int World_SegRegister(uint8_t c,uint8_t f,uint16_t n){(void)c;(void)f;(void)n;return 1;}
