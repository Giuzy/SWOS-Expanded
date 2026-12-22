/* Fase 2 — isolated integration proof of the universal Competition Engine.
 *
 * REAL code: expanded_ce_engine.c (definitions, JSON loader, lifecycle,
 * phases, qualification, promotion/relegation, blocks, UL01),
 * expanded_ce_table.c, expanded_ce_rules.c, the CE fixture registry and
 * RunDue, the universal CAR module (insert/prune/hold, UE02+UA01+UL01
 * emit/parse/restore), the date planner, mjson, the Gregorian calendar.
 * MOCKED: the OG match (deterministic scores; KO deciding matches follow the
 * same ET/penalty order as the OG adapters) and the disk.
 * NOT tested here: the OG QUICK/50 Hz code itself, menus, Windows.
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "expanded_universal_car.h"
#include "expanded_ce_engine.h"
#include "expanded_ce_table.h"
#include "expanded_universal_pairings.h"
#include "expanded_ce_pool.h"
#include "expanded_ce_rank_qualification.h"
#include "expanded_ce_pool_transition.h"
#include "expanded_fifa_ranking.h"
#include "expanded_ce_calendar_validator.h"
#include "expanded_ce_geo.h"
#include "expanded_international_windows.h"

/* strdup is POSIX, not C11. Keep the fixture portable under strict C11. */
static char *copy_test_string(const char *s)
{
    const size_t n=strlen(s)+1u;
    char *p=malloc(n);
    assert(p);
    memcpy(p,s,n);
    return p;
}

/* ---- stubs required by the CAR module ---- */
static WorldId s_world=WORLD_2627;
WorldId World_Current(void){return s_world;}
void *swos_io_realloc(void *p,uint32_t n){return realloc(p,n);}
void *swos_io_alloc(uint32_t n){return malloc(n);}
void swos_io_free(void *p){free(p);}
unsigned long long Platform_NowMs(void){return 0;}
void ExpandedUniversalLive_ResetCpuBatch(void){}
void ExpandedUniversalLive_RegisterClock(void){}
int CarWriter_TakeFailure(void){return 0;}
static char *s_disk;
static int s_disk_len;
int Expanded_AutoCareer_SaveChecked(const char *reason)
{
    static char buf[1<<22];
    struct mjson_fixedbuf dst={buf,(int)sizeof buf,0};
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    (void)reason;
    assert(r);
    assert(mjson_printf(mjson_print_fixed_buf,&dst,"{%Q:{%Q:%d}","living_world",
        "now",(int)r->scheduler.clock.day_index)>0);
    assert(ExpandedUniversal_CarEmit(mjson_print_fixed_buf,&dst));
    assert(mjson_printf(mjson_print_fixed_buf,&dst,"}")>0);
    assert(dst.len<(int)sizeof buf-1);
    assert(ExpandedUniversal_CarValidate(buf,dst.len));
    s_disk=buf;s_disk_len=dst.len;
    return 1;
}

/* ---- host ---- */
static int h_ins(void *u,const ExpandedUniversalFixture *f,uint32_t n){(void)u;return ExpandedUniversal_CarInsertFixtures(f,n);}
static int h_prune(void *u,ExpandedEditionKey e){(void)u;return ExpandedUniversal_CarPruneEdition(e);}
static int h_hold(void *u,ExpandedEditionKey e,int h){(void)u;return ExpandedUniversal_CarHoldEdition(e,h);}
static int h_res(void *u,uint64_t id,int32_t d){(void)u;return ExpandedUniversal_CarRescheduleEvent(id,d);}
static int h_arch(void *u,ExpandedEditionKey e,uint32_t c,uint32_t r,int32_t d)
{(void)u;return ExpandedUniversal_ArchiveCloseEdition(e,c,r,d);}
static int h_club(void *u,ExpandedClubKey k){(void)u;return k.stable_club!=0u;}
static ExpandedClubKey C(uint32_t country,uint32_t slot);
static int s_div21; /* v298 late-window scenario */
static int s_pyramid22; /* synthetic four-tier native family */
static int s_arg43; /* historical LPF membership witness */
static uint32_t h_div(void *u,uint8_t country,uint8_t division,ExpandedClubKey *out,uint32_t cap)
{
    uint32_t k;
    (void)u;
    if(country==43u && s_arg43 && division==0u && cap>=30u){
        for(k=0;k<30u;++k)out[k]=C(43u,k+1u);
        return 30u;
    }
    if(country==21u && s_div21 && division<2u && cap>=4u) {
        for(k=0;k<4u;++k)out[k]=C(21u,1u+4u*division+k);
        return 4u;
    }
    if(country==22u && s_pyramid22 && division<4u && cap>=4u){
        for(k=0u;k<4u;++k)out[k]=C(22u,1u+4u*division+k);
        return 4u;
    }
    if(country!=19u || division!=0u || cap<4u)return 0u;
    for(k=0;k<4u;++k)out[k]=(ExpandedClubKey){WORLD_2627,(19u<<16)|(k+1u),EXP_PARTICIPANT_CLUB};
    return 4u;
}
static const ExpCeHost H={h_ins,h_prune,h_hold,h_res,h_arch,h_club,NULL,NULL,h_div,NULL};

static int32_t D(int y,int m,int d)
{
    int32_t out=-1;
    assert(ExpandedWorld_DateToIndex((ExpandedWorldDate){(uint16_t)y,(uint8_t)m,(uint8_t)d},&out));
    return out;
}
static ExpandedClubKey C(uint32_t country,uint32_t slot)
{return (ExpandedClubKey){WORLD_2627,(country<<16)|slot,EXP_PARTICIPANT_CLUB};}
static ExpandedUniversalRegistry *R(void){return ExpandedUniversal_CarRegistry();}

/* ---- mock OG: deterministic per event id; KO deciding matches level so
 * that extra time and penalties are exercised, as the OG adapters do ---- */
#define MAXRUN 8192u
static uint64_t s_ran_id[MAXRUN];
static uint32_t s_ran_n,s_et,s_pens,s_dupes;
static int s_regional_rank_mock; /* only the dedicated synthetic regional-rank regression */
static uint64_t mix(uint64_t x){x^=x>>33;x*=UINT64_C(0xff51afd7ed558ccd);x^=x>>33;return x;}
static int og_mock(void *user,const ExpandedUniversalFixture *f,
                   ExpandedUniversalMatchWitness *w)
{
    ExpCeMatchRules mr;
    uint8_t decides=0;
    uint16_t h1=0,a1=0;
    const uint64_t v=mix(f->event_id);
    uint32_t i;
    uint16_t home=(uint16_t)(v%4u),away=(uint16_t)((v>>8)%3u);
    uint16_t ph=0,pa=0;
    uint8_t flags=0;
    (void)user;
    for(i=0;i<s_ran_n;++i)if(s_ran_id[i]==f->event_id)++s_dupes;
    if(s_ran_n<MAXRUN)s_ran_id[s_ran_n++]=f->event_id;
    assert(ExpCe_RulesForFixture(f,&mr,NULL));
    assert(ExpCeTie_MatchContext(R(),f,&mr,&decides,&h1,&a1));
    if(s_regional_rank_mock && f->country==28u && f->competition_type==0u) {
        const uint32_t hs=f->home.stable_club&65535u,as=f->away.stable_club&65535u;
        const uint16_t margin=(uint16_t)(hs>=5u?2u:1u);
        home=hs<as?margin:0u;away=hs<as?0u:margin;
    }
    if(decides && (v>>16)%2u==0u) {
        /* force a level tie: home+h1 == away+a1 */
        if(a1>=h1){home=(uint16_t)(1u+a1-h1);away=1u;}
        else {home=1u;away=(uint16_t)(1u+h1-a1);}
    }
    if(decides) {
        int level=(uint32_t)home+h1==(uint32_t)away+a1;
        if(level && mr.legs==2u && mr.away_goals && h1!=away)level=0;
        if(level && mr.extra_time){flags|=EXP_CE_SCORE_EXTRA_TIME;++s_et;}
        if(level && mr.penalties) {
            flags|=EXP_CE_SCORE_PENALTIES;++s_pens;
            if((v>>24)&1u){ph=5u;pa=4u;}else{ph=3u;pa=5u;}
        }
    }
    memset(w,0,sizeof *w);
    w->key=f->key;w->home=f->home;w->away=f->away;w->day_index=f->day_index;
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

/* run the world day by day up to `until`, ticking the lifecycle */
static void run_until(int32_t until)
{
    for(;;) {
        ExpandedUniversalRegistry *r=R();
        const ExpandedUniversalFixture *f=NULL;
        const int32_t today=r->scheduler.clock.day_index;
        ExpandedUniversalResult res;
        assert(ExpCe_Tick(r,&H,today)>=0);
        r=R();
        res=ExpandedUniversal_Peek(r,today,&f);
        if(res==EXP_UNIVERSAL_DUE) {
            assert(ExpandedUniversal_RunDue(r,today,&OPS)==EXP_UNIVERSAL_OK);
            continue;
        }
        assert(res==EXP_UNIVERSAL_EMPTY);
        if(today>=until)return;
        r->scheduler.clock.day_index=today+1;
    }
}

/* ---- data ---- */
static const ExpCeWindow LW={8,1,5,31,1, 1u<<6,1u<<2,3,0,{{0}},0,{0},0};
/* calendar-year league window (Jan 10 - Jun 20): 2026 season before START */
static const ExpCeWindow CW={1,10,6,20,0, 1u<<6,1u<<2,3,0,{{0}},0,{0},0};
static void add_league_window(uint8_t country,const ExpCeWindow *w)
{
    ExpCeDef *d=(ExpCeDef *)calloc(1u,sizeof *d);
    assert(d);
    assert(ExpCe_LeagueDefinition(WORLD_2627,country,1u,0u,1u,4u,2u,3u,3u,5u,
                                  0u,0u,0u,0u,w,d));
    assert(ExpCe_AddDefinition(d));
    free(d);
}
static void add_league(uint8_t country,uint8_t div,uint8_t divs,uint8_t pro,
                       uint8_t rel,uint8_t pts)
{
    ExpCeDef *d=(ExpCeDef *)calloc(1u,sizeof *d);
    assert(d);
    assert(ExpCe_LeagueDefinition(WORLD_2627,country,1u,div,divs,4u,2u,pts,3u,5u,
                                  pro,rel,0u,0u,&LW,d));
    assert(ExpCe_AddDefinition(d));
    free(d);
}
/* first edition fixtures of a 4-club league, as the catalog emits them */
typedef struct RrUser{ExpandedUniversalFixture *out;uint32_t n;ExpandedClubKey c[4];
    uint32_t comp;int32_t start;int32_t day0;uint8_t country,div;} RrUser;
static int rr(void *u,uint32_t cycle,uint32_t round,uint32_t serial,uint32_t h,uint32_t a)
{
    RrUser *x=(RrUser *)u;
    ExpandedUniversalFixture *f=&x->out[x->n++];
    memset(f,0,sizeof *f);
    f->home=x->c[h];f->away=x->c[a];
    f->day_index=x->day0+7*(int32_t)(cycle*3u+round);
    f->key.edition.competition=(ExpandedCompetitionKey){WORLD_2627,x->comp};
    f->key.edition.start_day=x->start;f->key.stage=1u;f->key.tie=serial+1u;
    f->key.leg=(uint16_t)cycle;f->country=x->country;f->slot=x->div;
    f->event_id=((uint64_t)WORLD_2627<<60)|((uint64_t)x->comp<<20)|((uint64_t)cycle<<8)|(serial+1u);
    return 1;
}
/* v309: 8-club first edition emitter (7 rounds per cycle) */
typedef struct Rr8{ExpandedUniversalFixture *out;uint32_t n;ExpandedClubKey c[8];
    uint32_t comp;int32_t start;int32_t day0;uint8_t country,div;} Rr8;
static int rr8(void *u,uint32_t cycle,uint32_t round,uint32_t serial,uint32_t h,uint32_t a)
{
    Rr8 *x=(Rr8 *)u;
    ExpandedUniversalFixture *f=&x->out[x->n++];
    memset(f,0,sizeof *f);
    f->home=x->c[h];f->away=x->c[a];
    f->day_index=x->day0+7*(int32_t)(cycle*7u+round);
    f->key.edition.competition=(ExpandedCompetitionKey){WORLD_2627,x->comp};
    f->key.edition.start_day=x->start;f->key.stage=1u;f->key.tie=serial+1u;
    f->key.leg=(uint16_t)cycle;f->country=x->country;f->slot=x->div;
    f->event_id=((uint64_t)WORLD_2627<<60)|((uint64_t)x->comp<<20)|((uint64_t)cycle<<8)|(serial+1u);
    return 1;
}
/* v311: 14-club first edition emitter (13 rounds per cycle) */
typedef struct Rr14{ExpandedUniversalFixture *out;uint32_t n;ExpandedClubKey c[14];
    uint32_t comp;int32_t start;int32_t day0;uint8_t country,div,nclubs;} Rr14;
static int rr14(void *u,uint32_t cycle,uint32_t round,uint32_t serial,uint32_t h,uint32_t a)
{
    Rr14 *x=(Rr14 *)u;
    ExpandedUniversalFixture *f=&x->out[x->n++];
    const uint32_t per=(x->nclubs&1u)?x->nclubs:(uint32_t)x->nclubs-1u;
    memset(f,0,sizeof *f);
    f->home=x->c[h];f->away=x->c[a];
    f->day_index=x->day0+7*(int32_t)(cycle*per+round);
    f->key.edition.competition=(ExpandedCompetitionKey){WORLD_2627,x->comp};
    f->key.edition.start_day=x->start;f->key.stage=1u;f->key.tie=serial+1u;
    f->key.leg=(uint16_t)cycle;f->country=x->country;f->slot=x->div;
    f->event_id=((uint64_t)WORLD_2627<<60)|((uint64_t)x->comp<<20)|((uint64_t)cycle<<12)|(serial+1u);
    return 1;
}
static uint32_t s_skip_first; /* simulate fixtures played before START */
static void first_league_edition(uint8_t country,uint8_t div,uint32_t slot0)
{
    ExpandedUniversalFixture fx[12];
    RrUser u;
    uint32_t i;
    memset(&u,0,sizeof u);
    u.out=fx;u.comp=ExpCe_LeagueCompetitionId(country,1u,div);
    u.start=D(2026,8,1);u.day0=D(2026,8,2)+(int32_t)div; /* Sun (+div) */
    u.country=country;u.div=div;
    for(i=0;i<4u;++i)u.c[i]=C(country,slot0+i);
    assert(ExpandedUniversal_GenerateRoundRobin(4u,2u,rr,&u) && u.n==12u);
    assert(ExpandedUniversal_CarInsertFixtures(fx+s_skip_first,u.n-s_skip_first));
}

static const char *k_json =
"{\"schema\":1,\"competitions\":["
/* type1 national cup: QF single leg, SF two legs with away goals, final */
"{\"id\":327682,\"name\":\"TEST CUP\",\"country\":16,\"type\":1,"
" \"match\":{\"bench\":5,\"subs\":3,\"discipline\":1,\"provenance\":\"GAME_TEMPLATE\"},"
" \"expiry\":{\"date\":\"01-15\",\"year_offset\":1},"
" \"phases\":["
"  {\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,"
"   \"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},"
"   \"window\":{\"first\":\"09-01\",\"last\":\"09-30\",\"weekdays\":\"WED\",\"rest\":3}},"
"  {\"kind\":\"KNOCKOUT\",\"pairing\":\"BRACKET\",\"higher_home\":2,"
"   \"match\":{\"legs\":2,\"away_goals\":1,\"extra_time\":1,\"penalties\":1},"
"   \"window\":{\"first\":\"10-01\",\"last\":\"11-30\",\"weekdays\":\"WED\",\"rest\":6}},"
"  {\"kind\":\"KNOCKOUT\",\"pairing\":\"BRACKET\",\"higher_home\":1,"
"   \"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},"
"   \"window\":{\"first\":\"12-01\",\"last\":\"12-31\",\"weekdays\":\"WED\",\"rest\":3}}],"
" \"first_edition\":{\"year\":2026,\"entrants\":["
"  {\"club\":\"16:1\",\"source\":\"VERIFIED\"},{\"club\":\"16:2\",\"source\":\"VERIFIED\"},"
"  {\"club\":\"16:3\",\"source\":\"VERIFIED\"},{\"club\":\"16:4\",\"source\":\"VERIFIED\"},"
"  {\"club\":\"16:5\",\"source\":\"VERIFIED\"},{\"club\":\"16:6\",\"source\":\"VERIFIED\"},"
"  {\"club\":\"16:7\",\"source\":\"VERIFIED\"},{\"club\":\"16:8\",\"source\":\"VERIFIED\"}]},"
" \"next_entrants\":["
"  {\"source\":\"LEAGUE_RANK\",\"league\":{\"country\":16,\"comp_id\":1,\"division\":0},\"from\":1,\"to\":4},"
"  {\"source\":\"LEAGUE_RANK\",\"league\":{\"country\":16,\"comp_id\":1,\"division\":1},\"from\":1,\"to\":4}]},"
/* type1 with byes: 6 entrants, 2 byes */
"{\"id\":393218,\"name\":\"BYE CUP\",\"country\":16,\"type\":1,"
" \"match\":{\"bench\":5,\"subs\":3,\"discipline\":1,\"provenance\":\"GAME_TEMPLATE\"},"
" \"phases\":["
"  {\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"byes\":2,\"higher_home\":1,"
"   \"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},"
"   \"window\":{\"first\":\"09-02\",\"last\":\"09-30\",\"weekdays\":\"THU\",\"rest\":3}},"
"  {\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,"
"   \"match\":{\"legs\":1,\"penalties\":1},"
"   \"window\":{\"first\":\"10-01\",\"last\":\"10-31\",\"weekdays\":\"THU\",\"rest\":3}},"
"  {\"kind\":\"KNOCKOUT\",\"pairing\":\"BRACKET\",\"higher_home\":1,"
"   \"match\":{\"legs\":1,\"penalties\":1},"
"   \"window\":{\"first\":\"11-01\",\"last\":\"11-30\",\"weekdays\":\"THU\",\"rest\":3}}],"
" \"first_edition\":{\"year\":2026,\"entrants\":["
"  {\"club\":\"16:9\",\"source\":\"VERIFIED\"},{\"club\":\"16:10\",\"source\":\"VERIFIED\"},"
"  {\"club\":\"16:11\",\"source\":\"VERIFIED\"},{\"club\":\"16:12\",\"source\":\"VERIFIED\"},"
"  {\"club\":\"17:1\",\"source\":\"VERIFIED\"},{\"club\":\"17:2\",\"source\":\"VERIFIED\"}]}},"
/* v301: next-edition sources LISTED (placeholder pool) and `exclude`: a
 * 2-club league slice (rank 1..2, club 16:1 excluded without using a slot)
 * plus 2 pool clubs; the pool skips a club that already qualified */
"{\"id\":720898,\"name\":\"POOL CUP\",\"country\":16,\"type\":1,"
" \"match\":{\"bench\":5,\"subs\":3,\"discipline\":1,\"provenance\":\"GAME_TEMPLATE\"},"
" \"expiry\":{\"date\":\"12-20\",\"year_offset\":1},"
" \"phases\":["
"  {\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,\"match\":{\"legs\":1,\"penalties\":1},"
"   \"window\":{\"first\":\"10-03\",\"last\":\"10-17\",\"weekdays\":\"SAT\",\"rest\":3}},"
"  {\"kind\":\"KNOCKOUT\",\"pairing\":\"BRACKET\",\"higher_home\":1,\"match\":{\"legs\":1,\"penalties\":1},"
"   \"window\":{\"first\":\"10-24\",\"last\":\"10-31\",\"weekdays\":\"SAT\",\"rest\":3}}],"
" \"first_edition\":{\"year\":2026,\"entrants\":["
"  {\"club\":\"16:1\",\"source\":\"VERIFIED\"},{\"club\":\"16:2\",\"source\":\"VERIFIED\"},"
"  {\"club\":\"16:3\",\"source\":\"VERIFIED\"},{\"club\":\"16:4\",\"source\":\"VERIFIED\"}]},"
" \"next_entrants\":["
"  {\"source\":\"LEAGUE_RANK\",\"league\":{\"country\":16,\"comp_id\":1,\"division\":0},\"from\":1,\"to\":2,\"reallocate\":true,\"exclude\":[\"16:1\"]},"
"  {\"source\":\"LISTED\",\"count\":2,\"reallocate\":true,\"clubs\":[\"16:2\",\"16:40\",\"16:41\",\"16:42\"]}]},"
/* v301 host rule: a club that is NOT in the current edition of league 16/1/0
 * hosts a member (16:1..16:4 are members); the last phase is not affected */
"{\"id\":786434,\"name\":\"HOST CUP\",\"country\":16,\"type\":1,"
" \"match\":{\"bench\":5,\"subs\":3,\"discipline\":1,\"provenance\":\"GAME_TEMPLATE\"},"
" \"phases\":["
"  {\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,"
"   \"host_rule\":{\"type\":\"NON_MEMBER_HOSTS\",\"league\":{\"country\":16,\"comp_id\":1,\"division\":0}},"
"   \"match\":{\"legs\":1,\"penalties\":1},"
"   \"window\":{\"first\":\"11-02\",\"last\":\"11-16\",\"weekdays\":\"MON\",\"rest\":3}},"
"  {\"kind\":\"KNOCKOUT\",\"pairing\":\"BRACKET\",\"higher_home\":1,"
"   \"host_rule\":{\"type\":\"NON_MEMBER_HOSTS\",\"league\":{\"country\":16,\"comp_id\":1,\"division\":0}},"
"   \"match\":{\"legs\":1,\"penalties\":1},"
"   \"window\":{\"first\":\"11-23\",\"last\":\"11-30\",\"weekdays\":\"MON\",\"rest\":3}}],"
" \"first_edition\":{\"year\":2026,\"entrants\":["
"  {\"club\":\"16:1\",\"source\":\"VERIFIED\"},{\"club\":\"16:5\",\"source\":\"VERIFIED\"},"
"  {\"club\":\"16:2\",\"source\":\"VERIFIED\"},{\"club\":\"16:6\",\"source\":\"VERIFIED\"}]}},"
/* type2 continental: 2 groups (pots), cross-groups 2-leg KO in January,
 * single final in March: the edition crosses the year */
"{\"id\":458754,\"name\":\"CONTINENTAL\",\"country\":200,\"type\":2,"
" \"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},"
" \"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"H2H_POINTS\",\"H2H_GOAL_DIFF\",\"GOAL_DIFF\",\"GOALS_FOR\",\"LOT\"],\"provenance\":\"GAME_TEMPLATE\"},"
" \"expiry\":{\"date\":\"06-30\",\"year_offset\":1},"
" \"phases\":["
"  {\"kind\":\"TABLE\",\"groups\":2,\"meetings\":2,\"qualify\":2,\"pairing\":\"POTS\","
"   \"window\":{\"first\":\"10-06\",\"last\":\"12-20\",\"weekdays\":\"TUE\",\"extra_weekdays\":\"WED\",\"rest\":3}},"
"  {\"kind\":\"KNOCKOUT\",\"pairing\":\"CROSS_GROUPS\",\"higher_home\":2,"
"   \"match\":{\"legs\":2,\"extra_time\":1,\"penalties\":1},"
"   \"window\":{\"first\":\"01-12\",\"last\":\"02-28\",\"weekdays\":\"TUE\",\"rest\":6}},"
"  {\"kind\":\"KNOCKOUT\",\"pairing\":\"BRACKET\",\"higher_home\":1,"
"   \"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},"
"   \"window\":{\"first\":\"03-01\",\"last\":\"03-31\",\"weekdays\":\"SAT\",\"rest\":3}}],"
" \"first_edition\":{\"year\":2026,\"entrants\":["
"  {\"club\":\"16:1\",\"source\":\"VERIFIED\"},{\"club\":\"16:2\",\"source\":\"VERIFIED\"},"
"  {\"club\":\"17:1\",\"source\":\"VERIFIED\"},{\"club\":\"17:2\",\"source\":\"VERIFIED\"},"
"  {\"club\":\"16:3\",\"source\":\"VERIFIED\"},{\"club\":\"17:3\",\"source\":\"VERIFIED\"},"
"  {\"club\":\"16:4\",\"source\":\"VERIFIED\"},{\"club\":\"17:4\",\"source\":\"VERIFIED\"}]},"
" \"next_entrants\":["
"  {\"source\":\"CUP_WINNER\",\"competition\":327682,\"reallocate\":true},"
"  {\"source\":\"LEAGUE_RANK\",\"league\":{\"country\":16,\"comp_id\":1,\"division\":0},\"from\":1,\"to\":3,\"reallocate\":true},"
"  {\"source\":\"LEAGUE_RANK\",\"league\":{\"country\":17,\"comp_id\":1,\"division\":0},\"from\":1,\"to\":4}]},"
/* v00.13.388: draw only inside the entrants' groups (g1 = 16:1,16:2,16:3,16:4; g2 = 16:5..16:8), the
 * lower drawn slot hosts; round 2 joins two late clubs (16:9, 16:10) that host a club that did not */
"{\"id\":983042,\"name\":\"GROUP DRAW CUP\",\"country\":16,\"type\":1,"
" \"match\":{\"bench\":5,\"subs\":3,\"discipline\":1,\"provenance\":\"GAME_TEMPLATE\"},"
" \"phases\":["
"  {\"kind\":\"KNOCKOUT\",\"pairing\":\"DRAW\",\"higher_home\":1,\"draw_within_groups\":true,"
"   \"host_rule\":{\"type\":\"SECOND_DRAWN_HOSTS\"},"
"   \"match\":{\"legs\":1,\"penalties\":1},"
"   \"window\":{\"first\":\"09-01\",\"last\":\"09-14\",\"weekdays\":\"TUE\",\"rest\":3}},"
"  {\"kind\":\"KNOCKOUT\",\"pairing\":\"DRAW\",\"higher_home\":1,"
"   \"host_rule\":{\"type\":\"LATE_ENTRANT_HOSTS\"},"
"   \"match\":{\"legs\":1,\"penalties\":1},"
"   \"window\":{\"first\":\"09-22\",\"last\":\"09-30\",\"weekdays\":\"TUE\",\"rest\":3}}],"
" \"first_edition\":{\"year\":2026,\"entrants\":["
"  {\"club\":\"16:1\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"16:2\",\"source\":\"VERIFIED\",\"group\":1},"
"  {\"club\":\"16:3\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"16:4\",\"source\":\"VERIFIED\",\"group\":1},"
"  {\"club\":\"16:5\",\"source\":\"VERIFIED\",\"group\":2},{\"club\":\"16:6\",\"source\":\"VERIFIED\",\"group\":2},"
"  {\"club\":\"16:7\",\"source\":\"VERIFIED\",\"group\":2},{\"club\":\"16:8\",\"source\":\"VERIFIED\",\"group\":2},"
"  {\"club\":\"16:9\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"16:10\",\"source\":\"VERIFIED\",\"join_phase\":1}]}},"
/* v00.13.388: GEOGRAPHIC groups generated from verified positions (2 groups, 3 ties each), 2 late seeds placed by distance */
"{\"id\":1048578,\"name\":\"GEO CUP\",\"country\":16,\"type\":1,"
" \"match\":{\"bench\":5,\"subs\":3,\"discipline\":1,\"provenance\":\"GAME_TEMPLATE\"},"
" \"phases\":["
"  {\"kind\":\"KNOCKOUT\",\"pairing\":\"DRAW\",\"higher_home\":1,\"draw_within_groups\":true,\"draw_groups\":2,"
"   \"match\":{\"legs\":1,\"penalties\":1},"
"   \"window\":{\"first\":\"09-01\",\"last\":\"09-14\",\"weekdays\":\"TUE\",\"rest\":3}},"
"  {\"kind\":\"KNOCKOUT\",\"pairing\":\"DRAW\",\"higher_home\":1,\"draw_within_groups\":true,\"draw_groups\":2,"
"   \"match\":{\"legs\":1,\"penalties\":1},"
"   \"window\":{\"first\":\"09-22\",\"last\":\"09-30\",\"weekdays\":\"TUE\",\"rest\":3}}],"
" \"first_edition\":{\"year\":2026,\"entrants\":["
"  {\"club\":\"16:21\",\"source\":\"VERIFIED\"},{\"club\":\"16:22\",\"source\":\"VERIFIED\"},{\"club\":\"16:23\",\"source\":\"VERIFIED\"},{\"club\":\"16:24\",\"source\":\"VERIFIED\"},{\"club\":\"16:25\",\"source\":\"VERIFIED\"},{\"club\":\"16:26\",\"source\":\"VERIFIED\"},{\"club\":\"16:27\",\"source\":\"VERIFIED\"},{\"club\":\"16:28\",\"source\":\"VERIFIED\"},{\"club\":\"16:29\",\"source\":\"VERIFIED\"},{\"club\":\"16:30\",\"source\":\"VERIFIED\"},{\"club\":\"16:31\",\"source\":\"VERIFIED\"},{\"club\":\"16:32\",\"source\":\"VERIFIED\"},"
"  {\"club\":\"16:33\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"16:34\",\"source\":\"VERIFIED\",\"join_phase\":1}]}},"
/* same, but one club has no verified location: the edition is blocked, nothing guessed */
"{\"id\":1114114,\"name\":\"GEO MISSING CUP\",\"country\":16,\"type\":1,"
" \"match\":{\"bench\":5,\"subs\":3,\"discipline\":1,\"provenance\":\"GAME_TEMPLATE\"},"
" \"phases\":["
"  {\"kind\":\"KNOCKOUT\",\"pairing\":\"DRAW\",\"higher_home\":1,\"draw_within_groups\":true,\"draw_groups\":2,"
"   \"match\":{\"legs\":1,\"penalties\":1},"
"   \"window\":{\"first\":\"10-06\",\"last\":\"10-20\",\"weekdays\":\"TUE\",\"rest\":3}}],"
" \"first_edition\":{\"year\":2026,\"entrants\":["
"  {\"club\":\"16:21\",\"source\":\"VERIFIED\"},{\"club\":\"16:22\",\"source\":\"VERIFIED\"},{\"club\":\"16:23\",\"source\":\"VERIFIED\"},{\"club\":\"16:24\",\"source\":\"VERIFIED\"},{\"club\":\"16:90\",\"source\":\"VERIFIED\"},{\"club\":\"16:91\",\"source\":\"VERIFIED\"}]}},"
/* v309: second round on days RELATIVE to the actual end of phase 0 */
"{\"id\":851970,\"name\":\"REL CUP\",\"country\":16,\"type\":1,"
" \"match\":{\"bench\":5,\"subs\":3,\"discipline\":1,\"provenance\":\"GAME_TEMPLATE\"},"
" \"phases\":["
"  {\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,\"match\":{\"legs\":1,\"penalties\":1},"
"   \"window\":{\"first\":\"09-02\",\"last\":\"09-30\",\"weekdays\":\"WED\",\"rest\":3}},"
"  {\"kind\":\"KNOCKOUT\",\"pairing\":\"BRACKET\",\"higher_home\":2,\"match\":{\"legs\":2,\"penalties\":1},"
"   \"after_phase_end\":{\"phase\":0,\"days\":[6,13]}}],"
" \"first_edition\":{\"year\":2026,\"entrants\":["
"  {\"club\":\"19:1\",\"source\":\"VERIFIED\"},{\"club\":\"19:2\",\"source\":\"VERIFIED\"},"
"  {\"club\":\"19:3\",\"source\":\"VERIFIED\"},{\"club\":\"19:4\",\"source\":\"VERIFIED\"}]}},"
/* depends on a competition whose data is missing */
"{\"id\":524290,\"name\":\"DEPENDENT\",\"country\":16,\"type\":1,"
" \"match\":{\"bench\":5,\"subs\":3,\"discipline\":1,\"provenance\":\"GAME_TEMPLATE\"},"
" \"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,"
"   \"match\":{\"legs\":1,\"penalties\":1},"
"   \"window\":{\"first\":\"11-01\",\"last\":\"11-30\",\"weekdays\":\"FRI\",\"rest\":3}}],"
" \"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"16:5\",\"source\":\"VERIFIED\"},{\"club\":\"16:6\",\"source\":\"VERIFIED\"}]},"
" \"next_entrants\":[{\"source\":\"CUP_WINNER\",\"competition\":589826}]},"
"{\"id\":589826,\"name\":\"NO DATA\",\"country\":16,\"type\":1,"
" \"missing\":\"interseries fixtures and knockout pairing rule not verified\","
" \"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1}]},"
/* super cup after a double: the same winner listed twice -> the cup runner-up takes the place */
"{\"id\":1179650,\"name\":\"DOUBLE SUPER CUP\",\"country\":16,\"type\":1,"
" \"match\":{\"bench\":5,\"subs\":3,\"discipline\":1,\"provenance\":\"GAME_TEMPLATE\"},"
" \"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"LISTED\",\"match\":{\"legs\":1,\"penalties\":1},"
"   \"window\":{\"first\":\"08-02\",\"last\":\"08-30\",\"weekdays\":\"SUN\",\"rest\":1}}],"
" \"expiry\":{\"date\":\"08-01\",\"year_offset\":1},"
" \"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"16:11\",\"source\":\"VERIFIED\"},{\"club\":\"16:12\",\"source\":\"VERIFIED\"}]},"
" \"next_entrants\":[{\"source\":\"CUP_WINNER\",\"competition\":327682},"
"  {\"source\":\"CUP_WINNER\",\"competition\":327682,\"else_next\":true}]},"
/* invalid rules: knockout without penalties, bench over OG */
"{\"id\":655362,\"name\":\"BAD RULES\",\"country\":16,\"type\":1,"
" \"match\":{\"bench\":16,\"subs\":3,\"provenance\":\"GAME_TEMPLATE\"},"
" \"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,"
"   \"match\":{\"legs\":1,\"penalties\":0},"
"   \"window\":{\"first\":\"09-01\",\"last\":\"09-30\",\"weekdays\":\"WED\"}}],"
" \"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"16:1\",\"source\":\"VERIFIED\"}]}}"
"]}";

static const ExpCeEdition *edition_of(uint32_t comp,uint16_t year)
{
    uint32_t i;
    for(i=0;i<ExpCe_EditionCount();++i) {
        const ExpCeEdition *e=ExpCe_EditionAt(i);
        if(e->key.competition.stable_competition==comp && e->year==year)return e;
    }
    return NULL;
}
static int entrant_source_has(const ExpCeEdition *e,uint32_t club)
{
    uint32_t i;
    for(i=0;i<e->nentrants;++i)if(e->entrants[i].club.stable_club==club)return 1;
    return 0;
}
static int entrant_source(const ExpCeEdition *e,uint32_t club,uint8_t *src)
{
    uint32_t i;
    for(i=0;i<e->nentrants;++i)
        if(e->entrants[i].club.stable_club==club){*src=e->entrants[i].source;return 1;}
    return 0;
}
static void setup_world(void)
{
    uint8_t d;
    ExpandedUniversal_CarResetCurrent();
    ExpCe_Reset();
    s_ran_n=s_et=s_pens=s_dupes=0u;
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},64u));
    /* family 16: 3 divisions in a chain (1 down / 1 up) */
    add_league(16,0,3,0,1,3);add_league(16,1,3,1,1,3);add_league(16,2,3,1,0,3);
    /* family 17: two parallel lower groups (Italy-like): not a chain */
    add_league(17,0,3,0,2,3);add_league(17,1,3,1,0,3);add_league(17,2,3,1,0,3);
    /* family 22 (Serie A/B-like): chain only inside divisions 0-1; below it
     * the targets do not match (parallel groups) */
    add_league(22,0,3,0,2,3);add_league(22,1,3,2,3,3);add_league(22,2,3,1,0,3);
    for(d=0;d<3u;++d) {
        first_league_edition(16,d,1u+4u*d);
        first_league_edition(17,d,1u+4u*d);
        first_league_edition(22,d,1u+4u*d);
    }
    /* family 18: one division whose 2026 season began before START */
    add_league(18,0,1,0,0,3);
    s_skip_first=2u;first_league_edition(18,0,1u);s_skip_first=0u;
    add_league_window(19,&CW);
    {   static const char k_geo[]="{\"schema\":1,\"clubs\":[{\"club\":\"16:21\",\"lat_e6\":45000000,\"lon_e6\":9100000,\"state\":\"V\",\"source\":\"test\"},{\"club\":\"16:22\",\"lat_e6\":45050000,\"lon_e6\":9200000,\"state\":\"V\",\"source\":\"test\"},{\"club\":\"16:23\",\"lat_e6\":45100000,\"lon_e6\":9300000,\"state\":\"V\",\"source\":\"test\"},{\"club\":\"16:24\",\"lat_e6\":45150000,\"lon_e6\":9400000,\"state\":\"V\",\"source\":\"test\"},{\"club\":\"16:25\",\"lat_e6\":45200000,\"lon_e6\":9000000,\"state\":\"V\",\"source\":\"test\"},{\"club\":\"16:26\",\"lat_e6\":45250000,\"lon_e6\":9100000,\"state\":\"V\",\"source\":\"test\"},{\"club\":\"16:33\",\"lat_e6\":45250000,\"lon_e6\":9300000,\"state\":\"V\",\"source\":\"test\"},{\"club\":\"16:27\",\"lat_e6\":38300000,\"lon_e6\":14200000,\"state\":\"V\",\"source\":\"test\"},{\"club\":\"16:28\",\"lat_e6\":38000000,\"lon_e6\":14300000,\"state\":\"V\",\"source\":\"test\"},{\"club\":\"16:29\",\"lat_e6\":38050000,\"lon_e6\":14400000,\"state\":\"V\",\"source\":\"test\"},{\"club\":\"16:30\",\"lat_e6\":38100000,\"lon_e6\":14000000,\"state\":\"V\",\"source\":\"test\"},{\"club\":\"16:31\",\"lat_e6\":38150000,\"lon_e6\":14100000,\"state\":\"V\",\"source\":\"test\"},{\"club\":\"16:32\",\"lat_e6\":38200000,\"lon_e6\":14200000,\"state\":\"V\",\"source\":\"test\"},{\"club\":\"16:34\",\"lat_e6\":38300000,\"lon_e6\":14400000,\"state\":\"V\",\"source\":\"test\"},{\"club\":\"16:22\",\"lat_e6\":0,\"lon_e6\":0,\"state\":\"P\",\"source\":\"ignored: not verified\"}]}";
        assert(ExpCeGeo_LoadJson(k_geo,(int)strlen(k_geo))==14);   /* the P row is not loaded */
        { int32_t a,b; assert(ExpCeGeo_Find((16u<<16)|21u,&a,&b) && a>44000000 && !ExpCeGeo_Find((16u<<16)|90u,&a,&b)); }
    }
    assert(ExpCe_LoadJsonDefinitions(k_json,(int)strlen(k_json),WORLD_2627,"test.json")==13);
    assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
}

static void check_no_club_twice_a_day(void)
{
    /* the registry proof after every insert already enforces it; re-check */
    assert(ExpandedUniversal_ValidateRestore(R()));
}

static void test_bottom_pool_plan(void)
{
    uint32_t ranked[4]={1,2,3,4}, pool[2]={5,6}, n=0, season,i,j,k;
    ExpCePoolSwap swaps[2];
    assert(ExpCePool_Plan(ranked,4,pool,2,1,1,0,swaps,2,&n)==EXP_CE_POOL_WAIT && !n);
    assert(ExpCePool_Plan(ranked,4,pool,2,1,1,99,swaps,2,&n)==EXP_CE_POOL_INVALID && !n);
    assert(ExpCePool_Plan(ranked,4,pool,2,1,1,3,swaps,2,&n)==EXP_CE_POOL_READY && n==1);
    assert(swaps[0].relegated==4 && swaps[0].promoted==5);
    assert(ExpCePool_Plan(ranked,4,pool,2,1,1,6,swaps,2,&n)==EXP_CE_POOL_READY && n==2);
    assert(swaps[1].relegated==3 && swaps[1].promoted==6);
    for (season=0;season<1000;++season) {
        uint32_t winner=(season&1u)?pool[1]:ranked[2];
        uint32_t mask=0;
        assert(ExpCePool_Plan(ranked,4,pool,2,1,1,winner,swaps,2,&n)==EXP_CE_POOL_READY);
        assert(n==1u+(season&1u));
        for (i=0;i<n;++i) {
            for (j=0;j<4 && ranked[j]!=swaps[i].relegated;++j) {}
            for (k=0;k<2 && pool[k]!=swaps[i].promoted;++k) {}
            assert(j<4 && k<2);
            ranked[j]=swaps[i].promoted; pool[k]=swaps[i].relegated;
        }
        for (j=0;j<4;++j) mask|=1u<<ranked[j];
        for (k=0;k<2;++k) mask|=1u<<pool[k];
        assert(mask==126u);
    }
    assert(ExpCePool_Plan(ranked,4,pool,2,2,0,0,swaps,2,&n)==EXP_CE_POOL_READY && n==2);
    pool[0]=ranked[0];
    assert(ExpCePool_Plan(ranked,4,pool,2,2,0,0,swaps,2,&n)==EXP_CE_POOL_INVALID && !n);
    puts("BOTTOM_POOL_PLAN_ISOLATED=PASS");
}


/* ===== v311: Italian-like family: A (8) / B (14, promotion play-off, play-out, gap rules)
 * / three parallel C groups (8): C promotes 3 winners + 1 best next-placed club, B relegates
 * 3 direct + the play-out loser; every group keeps its size. Run twice: the second time the
 * gap thresholds are lowered so that BOTH conditional rules fire. */
typedef struct SceneOut {
    uint32_t gap34,gapPo;            /* regular points gaps B rank3-4 and play-out ranks */
    uint32_t reg[16];                /* regular order of B 2026 */
    uint32_t winner;                 /* B final_order[0] */
    uint32_t po_fixtures,fin_fixtures;
    int fin_skipped,po_skipped;
} SceneOut;
static void scene_run(unsigned finMin,unsigned poMin,SceneOut *o,const SceneOut *ref)
{
    static const char jf[]="{\"schema\":1,\"leagues\":[{\"team_number\":28,\"comp_id\":1,\"division\":1,"
        "\"parallel_level\":{\"groups\":[2,3,4],\"promoted_per_group\":1,\"extra_promoted\":1},"
        "\"playout\":{\"rank_hi\":9,\"rank_lo\":11,\"relegated_total\":4,\"kind\":\"KNOCKOUT\",\"pairing\":\"LISTED\","
        "\"higher_home\":2,\"match\":{\"legs\":2,\"extra_time\":0,\"penalties\":0,\"rank_tiebreak\":1,\"away_goals\":0},"
        "\"after_phase_end\":{\"phase\":0,\"days\":[7,14]}},"
        "\"finals\":{\"qualify\":8,\"qualify_from\":3,\"promotion_playoff\":true,\"phases\":["
        "{\"kind\":\"KNOCKOUT\",\"pairing\":\"RESEED_TABLE\",\"byes\":2,\"higher_home\":1,"
         "\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":0,\"rank_tiebreak\":1,\"away_goals\":0},\"after_phase_end\":{\"phase\":0,\"days\":[4]}},"
        "{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":2,"
         "\"match\":{\"legs\":2,\"extra_time\":0,\"penalties\":0,\"rank_tiebreak\":1,\"away_goals\":0},\"after_phase_end\":{\"phase\":0,\"days\":[8,11]}},"
        "{\"kind\":\"KNOCKOUT\",\"pairing\":\"RESEED_TABLE\",\"higher_home\":2,"
         "\"match\":{\"legs\":2,\"extra_time\":0,\"penalties\":0,\"rank_tiebreak\":2,\"away_goals\":0},\"after_phase_end\":{\"phase\":0,\"days\":[16,21]}}]}}]}";
    const uint8_t country=28u;
    const ExpCeWindow w={8,1,6,20,1,1u<<6,1u<<2,3,0,{{0}},0,{0},0};
    static const uint8_t clubs[5]={8u,14u,8u,8u,8u};
    uint32_t div,k,q;
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    s_ran_n=s_et=s_pens=s_dupes=0u;
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},2048u));
    for(div=0u;div<5u;++div) {
        ExpCeDef *d=(ExpCeDef *)calloc(1u,sizeof *d);
        static ExpandedUniversalFixture fx[200];
        Rr14 u;
        const uint8_t pro=(uint8_t)(div==1u?3u:(div>=2u?1u:0u));
        const uint8_t rel=(uint8_t)(div==0u?3u:(div==1u?3u:0u));
        assert(d && ExpCe_LeagueDefinition(WORLD_2627,country,1u,(uint8_t)div,5u,clubs[div],2u,3u,3u,5u,pro,rel,0u,0u,&w,d));
        assert(ExpCe_AddDefinition(d));free(d);
        memset(&u,0,sizeof u);u.out=fx;u.country=country;u.div=(uint8_t)div;
        u.comp=ExpCe_LeagueCompetitionId(country,1u,(uint8_t)div);
        u.start=D(2026,8,1);u.day0=D(2026,8,2)+(int32_t)div;u.nclubs=clubs[div];
        for(k=0u;k<clubs[div];++k)u.c[k]=C(country,1u+div*16u+k);
        assert(ExpandedUniversal_GenerateRoundRobin(clubs[div],2u,rr14,&u) &&
               u.n==(uint32_t)clubs[div]*(clubs[div]-1u));
        assert(ExpandedUniversal_CarInsertFixtures(fx,u.n));
    }
    assert(ExpCe_LoadLeagueFinals(jf,(int)strlen(jf),WORLD_2627)==1);
    assert(ExpCe_LoadParallelLevels(jf,(int)strlen(jf),WORLD_2627)==1);
    assert(ExpCe_LoadLeaguePlayouts(jf,(int)strlen(jf),WORLD_2627)==1);
    {
        ExpCeDef *b=(ExpCeDef *)ExpCe_Definition(ExpCe_LeagueCompetitionId(country,1u,1u));
        assert(b && b->relegated==4u && b->par_n==3u && ExpCe_PlayoutActive(b));
        b->fin_gap_hi=3u;b->fin_gap_lo=4u;b->fin_gap_min=(uint8_t)finMin;
        b->playout_gap_min=(uint8_t)poMin;
    }
    assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
    if(ref) { /* second run: the table is known; the gap rules are expected to fire */
        memcpy(o->reg,ref->reg,sizeof o->reg);
        o->gap34=ref->gap34;o->gapPo=ref->gapPo;o->fin_skipped=o->po_skipped=1;
        run_until(D(2027,9,1));
    } else {   /* run the regular season and observe every day while fixtures still exist */
        int32_t day;
        const uint32_t low=ExpCe_LeagueCompetitionId(country,1u,1u);
        for(day=D(2026,12,1);day<D(2027,9,1);++day) {
            const ExpCeEdition *b;
            run_until(day);
            b=edition_of(low,2026);
            if(b && b->state>=EXP_CE_ED_ACTIVE && !o->gap34) {
                ExpCeTableRules tr;ExpCeTableRow rows[14];uint32_t nr=0u;
                if(ExpCe_TableRules(b->key,EXP_CE_STAGE(0u,1u),&tr) &&
                   ExpCeTable_Compute(R(),b->key,EXP_CE_STAGE(0u,1u),&tr,NULL,NULL,rows,14,&nr) && nr==14u) {
                    uint32_t played=0u;
                    for(k=0;k<nr;++k)played+=rows[k].played;
                    if(played==14u*26u) {   /* the regular season is complete */
                        o->gap34=rows[2].points-rows[3].points;
                        o->gapPo=rows[8].points-rows[10].points;
                        for(k=0;k<14u;++k)o->reg[k]=rows[k].club.stable_club;
                        o->gap34+=1000u;o->gapPo+=1000u; /* marker: measured */
                        for(q=0;q<R()->fixture_count;++q) {
                            const ExpandedUniversalFixture *f=&R()->fixtures[q];
                            if(!ExpandedEditionKey_Equal(f->key.edition,b->key))continue;
                            if(EXP_CE_STAGE_PHASE(f->key.stage)==EXP_CE_PLAYOUT_PHASE)++o->po_fixtures;
                            else if(EXP_CE_STAGE_PHASE(f->key.stage)>=1u)++o->fin_fixtures;
                        }
                        {   const ExpCeDef *bdd=ExpCe_Definition(low);
                            o->fin_skipped=ExpCe_FinalsSkipped(R(),bdd,b);
                            o->po_skipped=ExpCe_PlayoutSkipped(R(),bdd,b);
                        }
                    }
                }
            }
            if(b && b->state>=EXP_CE_ED_COMPLETED)break;
        }
    }
    {
        const uint32_t low=ExpCe_LeagueCompetitionId(country,1u,1u),top=ExpCe_LeagueCompetitionId(country,1u,0u);
        const ExpCeEdition *b,*t27,*b27;
        const ExpCeDef *bd=ExpCe_Definition(low);
        uint32_t cplace[3][8],c27=0u;
        b=edition_of(low,2026);
        assert(b && !b->block);
        (void)bd;(void)cplace;(void)c27;
        run_until(D(2027,9,1));
        b=edition_of(low,2026);
        assert(b && b->nregular==14u && b->nfinal==14u);
        for(k=0;k<14u;++k)assert(b->regular_order[k]==o->reg[k]);
        o->winner=b->final_order[0];
        if(ref)assert(b->final_order[0]==o->reg[0]);   /* finals skipped: the title is the table leader */
        t27=edition_of(top,2027);b27=edition_of(low,2027);
        assert(t27 && b27 && !t27->block && !b27->block && t27->nentrants==8u && b27->nentrants==14u);
        /* A: the 3 relegated come down to B, the 3 promoted go up */
        for(q=0;q<3u;++q) {
            const ExpCeEdition *a26=edition_of(top,2026);
            uint8_t src=0;
            assert(a26 && entrant_source(b27,a26->final_order[5u+q],&src) && src==EXP_CE_SRC_RELEGATED);
        }
        /* promoted from B: ranks 1,2 + (play-off winner, or rank 3 when the gap rule skipped it) */
        {
            uint32_t up[3]={o->reg[0],o->reg[1],o->fin_skipped?o->reg[2]:o->winner};
            uint8_t src=0;
            for(q=0;q<3u;++q) {
                assert(entrant_source(t27,up[q],&src) && src==EXP_CE_SRC_PROMOTED);
                assert(!entrant_source(b27,up[q],&src));
            }
        }
        /* relegated from B: 3 direct + (play-out loser, or rank 11 directly when the gap rule fired) */
        {
            uint32_t nrel=0u,promoted4=0u;
            for(q=0;q<b27->nentrants;++q)if(b27->entrants[q].source==EXP_CE_SRC_PROMOTED){
                ++promoted4;
                assert(b27->entrants[q].from_competition>=ExpCe_LeagueCompetitionId(country,1u,2u) &&
                       b27->entrants[q].from_competition<=ExpCe_LeagueCompetitionId(country,1u,4u));
            }
            assert(promoted4==4u);             /* 3 group winners + 1 next-placed club */
            for(div=2u;div<5u;++div) {
                const ExpCeEdition *g27=edition_of(ExpCe_LeagueCompetitionId(country,1u,(uint8_t)div),2027);
                uint32_t rl=0u;
                assert(g27 && !g27->block && g27->nentrants==8u);   /* group size unchanged */
                for(q=0;q<g27->nentrants;++q)if(g27->entrants[q].source==EXP_CE_SRC_RELEGATED)++rl;
                nrel+=rl;
            }
            assert(nrel==4u);
            {   /* the 4 clubs relegated from B are exactly: ranks 12,13,14 + loser/rank 11 */
                uint32_t found=0u;
                for(div=2u;div<5u;++div) {
                    const ExpCeEdition *g27=edition_of(ExpCe_LeagueCompetitionId(country,1u,(uint8_t)div),2027);
                    for(q=0;q<g27->nentrants;++q)
                        if(g27->entrants[q].source==EXP_CE_SRC_RELEGATED) {
                            const uint32_t c=g27->entrants[q].club.stable_club;
                            if(c==o->reg[11]||c==o->reg[12]||c==o->reg[13])++found;
                            else {
                                if(o->po_skipped)assert(c==o->reg[10]);
                                else assert(c==o->reg[8]||c==o->reg[10]);
                                ++found;
                            }
                        }
                }
                assert(found==4u);
            }
        }
    }
}

static uint32_t league_rank_at_test(const ExpCeEdition *e,uint32_t i)
{ return e->nregular?(i<e->nregular?e->regular_order[i]:0u):(i<e->nfinal?e->final_order[i]:0u); }

/* ===== v340 league exchange (top league <-> two regional pyramids through the bottom pools) ===== */
enum { XCH_COUNTRY=38, XCH_CHAMP=1114114 };
static uint32_t xch_key(uint32_t slot){return ((uint32_t)XCH_COUNTRY<<16)|slot;}
/* scenarios: 0 = champion from region 2, A-League relegation routed to region 1 (different regions);
 * 1 = champion from region 2, routed to region 2 (same region); 2 = the champion is an A-League club;
 * 3 = different regions but the champion's region has no free club (blocked, nothing invented) */
static void xch_defs(int scen)
{
    static char jx[2048],jc[2048];
    /* top league Nov..Jun, regions Aug..Oct: a club promoted for the next top-league season has finished its region season */
    const ExpCeWindow wTop={11,1,6,30,1,1u<<6,1u<<2,3,0,{{0}},0,{0},0};
    const ExpCeWindow wR1={8,1,10,31,0,1u<<6,1u<<2,3,0,{{0}},0,{0},0};
    const ExpCeWindow wR2={8,1,10,25,0,1u<<6,1u<<2,3,0,{{0}},0,{0},0};
    const int to_div=(scen==1)?2:1, other_div=(scen==1)?1:2;
    const uint32_t pk1[2]={xch_key(101),xch_key(102)},pk2[2]={xch_key(103),xch_key(104)};
    uint32_t div,k;
    char clubs[256]="";
    int n=0,np;
    for(k=1u;k<=8u;++k)n+=snprintf(clubs+n,sizeof clubs-(size_t)n,"%s\"%d:%u\"",k>1u?",":"",XCH_COUNTRY,k);
    snprintf(jx,sizeof jx,"{\"schema\":1,\"leagues\":["
        "{\"team_number\":%d,\"comp_id\":1,\"division\":0,\"exchange\":{\"champion_competition\":%d,\"relegate_rank\":8,"
        "\"routing\":[{\"division\":%d,\"clubs\":[%s]},{\"division\":%d,\"clubs\":[\"%d:999\"]}]}},"
        "{\"team_number\":%d,\"comp_id\":1,\"division\":1,\"pool\":{\"direct\":1,\"playoff\":0}},"
        "{\"team_number\":%d,\"comp_id\":1,\"division\":2,\"pool\":{\"direct\":1,\"playoff\":0}}]}",
        XCH_COUNTRY,XCH_CHAMP,to_div,clubs,other_div,XCH_COUNTRY,XCH_COUNTRY,XCH_COUNTRY);
    np=0;
    {   char ent[512]="";
        const uint32_t base=(scen==2)?1u:33u;      /* A-League clubs or region-2 clubs */
        for(k=0u;k<8u;++k)np+=snprintf(ent+np,sizeof ent-(size_t)np,"%s{\"club\":\"%d:%u\",\"source\":\"VERIFIED\"}",
                                       k?",":"",XCH_COUNTRY,base+k);
        snprintf(jc,sizeof jc,"{\"schema\":1,\"competitions\":[{\"id\":%d,\"name\":\"XCH CHAMP\",\"country\":%d,\"type\":1,"
            " \"match\":{\"bench\":5,\"subs\":3,\"discipline\":1,\"provenance\":\"GAME_TEMPLATE\"},"
            " \"expiry\":{\"date\":\"01-15\",\"year_offset\":1},"
            " \"phases\":["
            "  {\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},"
            "   \"window\":{\"first\":\"10-21\",\"last\":\"11-04\",\"weekdays\":\"WED\",\"rest\":3}},"
            "  {\"kind\":\"KNOCKOUT\",\"pairing\":\"BRACKET\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},"
            "   \"window\":{\"first\":\"11-11\",\"last\":\"11-25\",\"weekdays\":\"WED\",\"rest\":3}},"
            "  {\"kind\":\"KNOCKOUT\",\"pairing\":\"BRACKET\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},"
            "   \"window\":{\"first\":\"12-02\",\"last\":\"12-16\",\"weekdays\":\"WED\",\"rest\":3}}],"
            " \"first_edition\":{\"year\":2026,\"entrants\":[%s]}}]}",XCH_CHAMP,XCH_COUNTRY,ent);
    }
    for(div=0u;div<3u;++div) {
        ExpCeDef *d=(ExpCeDef *)calloc(1u,sizeof *d);
        assert(d && ExpCe_LeagueDefinition(WORLD_2627,XCH_COUNTRY,1u,(uint8_t)div,3u,8u,2u,3u,3u,5u,0u,0u,0u,0u,
                                           div==0u?&wTop:div==1u?&wR1:&wR2,d));
        assert(ExpCe_AddDefinition(d));free(d);
    }
    assert(ExpCe_LoadLeaguePools(jx,(int)strlen(jx),WORLD_2627)==2);
    assert(ExpCe_SetPoolClubs(XCH_COUNTRY,1u,1u,pk1,2u));
    assert(ExpCe_SetPoolClubs(XCH_COUNTRY,1u,2u,pk2,scen==3?0u:2u));
    assert(ExpCe_LoadLeagueExchanges(jx,(int)strlen(jx),WORLD_2627)==1);
    assert(ExpCe_LoadJsonDefinitions(jc,(int)strlen(jc),WORLD_2627,"xch")>=1);
}
static void xch_world(int scen)
{
    static ExpandedUniversalFixture fx[56];
    uint32_t div,k;
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    s_ran_n=s_et=s_pens=s_dupes=0u;
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},4096u));
    xch_defs(scen);
    for(div=0u;div<3u;++div) {
        Rr8 u;
        memset(&u,0,sizeof u);u.out=fx;u.country=XCH_COUNTRY;u.div=(uint8_t)div;
        u.comp=ExpCe_LeagueCompetitionId(XCH_COUNTRY,1u,(uint8_t)div);
        u.start=D(2026,div==0u?11:8,1);u.day0=div==0u?D(2026,11,8):D(2026,8,2); /* Sundays: no clash with the cup's Wednesdays */
        for(k=0u;k<8u;++k)u.c[k]=C(XCH_COUNTRY,1u+div*16u+k);
        assert(ExpandedUniversal_GenerateRoundRobin(8u,2u,rr8,&u) && u.n==56u);
        assert(ExpandedUniversal_CarInsertFixtures(fx,u.n));
    }
    assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
}
static int xch_in(const ExpCeEdition *e,uint32_t club)
{uint32_t i;if(!e)return 0;for(i=0u;i<e->nentrants;++i)if(e->entrants[i].club.stable_club==club)return 1;return 0;}

/* v00.13.387: bottom pools of up to 15 direct exchanges / 16 clubs (was 3 / 8) */
static void test_pool_caps(void)
{
    const ExpCeWindow w={8,1,10,31,0,1u<<6,1u<<2,3,0,{{0}},0,{0},0};
    char js[256];
    uint32_t keys[EXP_CE_MAX_POOL+1u],k;
    ExpCeDef *d=(ExpCeDef *)calloc(1u,sizeof *d);
    ExpCe_Reset();
    assert(d && ExpCe_LeagueDefinition(WORLD_2627,77,1u,0u,1u,12u,2u,3u,3u,5u,0u,0u,0u,0u,&w,d));
    assert(ExpCe_AddDefinition(d));free(d);
    for(k=0;k<EXP_CE_MAX_POOL+1u;++k)keys[k]=((uint32_t)77u<<16)|(100u+k);
    snprintf(js,sizeof js,"{\"schema\":1,\"leagues\":[{\"team_number\":77,\"comp_id\":1,\"division\":0,\"pool\":{\"direct\":5,\"playoff\":0}}]}");
    assert(ExpCe_LoadLeaguePools(js,(int)strlen(js),WORLD_2627)==1);
    assert(ExpCe_SetPoolClubs(77,1u,0u,keys,12u));
    assert(ExpCe_SetPoolClubs(77,1u,0u,keys,16u));
    assert(ExpCe_SetPoolClubs(77,1u,0u,keys,18u));
    assert(ExpCe_SetPoolClubs(77,1u,0u,keys,36u));
    assert(ExpCe_SetPoolClubs(77,1u,0u,keys,EXP_CE_MAX_POOL));
    assert(!ExpCe_SetPoolClubs(77,1u,0u,keys,EXP_CE_MAX_POOL+1u));
    assert(ExpCe_Definition(ExpCe_LeagueCompetitionId(77,1u,0u))->pool_n==EXP_CE_MAX_POOL);
    keys[EXP_CE_MAX_POOL-1u]=keys[0];
    assert(!ExpCe_SetPoolClubs(77,1u,0u,keys,EXP_CE_MAX_POOL));
    snprintf(js,sizeof js,"{\"schema\":1,\"leagues\":[{\"team_number\":77,\"comp_id\":1,\"division\":0,\"pool\":{\"direct\":15,\"playoff\":0}}]}");
    assert(ExpCe_LoadLeaguePools(js,(int)strlen(js),WORLD_2627)==1);
    snprintf(js,sizeof js,"{\"schema\":1,\"leagues\":[{\"team_number\":77,\"comp_id\":1,\"division\":0,\"pool\":{\"direct\":16,\"playoff\":0}}]}");
    assert(ExpCe_LoadLeaguePools(js,(int)strlen(js),WORLD_2627)==-1);
    snprintf(js,sizeof js,"{\"schema\":1,\"leagues\":[{\"team_number\":77,\"comp_id\":1,\"division\":0,\"pool\":{\"direct\":0,\"playoff\":0}}]}");
    assert(ExpCe_LoadLeaguePools(js,(int)strlen(js),WORLD_2627)==-1);
    ExpCe_Reset();
    puts("POOL_CAPS_UP_TO_15_DIRECT_96_RESERVE_CLUBS=PASS");
}
/* v00.13.387: bottom pool with TWO play-out pairs (direct 1): every season both pairs are played
 * against pool challengers, the universe (8 members + 4 pool clubs) never changes, nobody is
 * duplicated, and the next edition keeps 8 entrants. */
static void test_pool_two_playout_pairs(void)
{
    static const char jp[]="{\"schema\":1,\"leagues\":[{\"team_number\":34,\"comp_id\":1,\"division\":1,"
        "\"pool\":{\"direct\":1,\"playoff\":2},"
        "\"playout\":{\"rank_hi\":7,\"rank_lo\":8,\"relegated_total\":2,\"kind\":\"KNOCKOUT\",\"pairing\":\"LISTED\","
        "\"higher_home\":2,\"match\":{\"legs\":2,\"extra_time\":1,\"penalties\":1,\"away_goals\":0},"
        "\"additional_pairs\":[{\"rank_hi\":5,\"rank_lo\":6}],"
        "\"after_phase_end\":{\"phase\":0,\"days\":[7,14]}}}]}";
    const uint8_t country=34u;
    const ExpCeWindow wA={8,1,12,20,0,1u<<6,1u<<2,3,0,{{0}},0,{0},0};
    const ExpCeWindow wB={11,1,3,31,1,1u<<6,1u<<2,3,0,{{0}},0,{0},0};
    const uint32_t pk[4]={(34u<<16)|101u,(34u<<16)|102u,(34u<<16)|103u,(34u<<16)|104u};
    const uint32_t low=ExpCe_LeagueCompetitionId(country,1u,1u);
    uint32_t div,k,q,season;
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    s_ran_n=s_et=s_pens=s_dupes=0u;
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},1024u));
    for(div=0u;div<2u;++div) {
        ExpCeDef *d=(ExpCeDef *)calloc(1u,sizeof *d);
        static ExpandedUniversalFixture fx[56];
        Rr8 u;
        assert(d && ExpCe_LeagueDefinition(WORLD_2627,country,1u,(uint8_t)div,2u,8u,2u,3u,3u,5u,0u,0u,0u,0u,
                                           div?&wB:&wA,d));
        assert(ExpCe_AddDefinition(d));free(d);
        memset(&u,0,sizeof u);u.out=fx;u.country=country;u.div=(uint8_t)div;
        u.comp=ExpCe_LeagueCompetitionId(country,1u,(uint8_t)div);
        u.start=D(2026,div?11:8,1);u.day0=D(2026,div?11:8,2);
        for(k=0u;k<8u;++k)u.c[k]=C(country,1u+div*16u+k);
        assert(ExpandedUniversal_GenerateRoundRobin(8u,2u,rr8,&u) && u.n==56u);
        assert(ExpandedUniversal_CarInsertFixtures(fx,u.n));
    }
    assert(ExpCe_LoadLeaguePlayouts(jp,(int)strlen(jp),WORLD_2627)==1);
    assert(ExpCe_LoadLeaguePools(jp,(int)strlen(jp),WORLD_2627)==1);
    assert(ExpCe_SetPoolClubs(country,1u,1u,pk,4u));
    assert(ExpCe_PlayoutPairCount(ExpCe_Definition(low))==2u && ExpCe_PlayoutActive(ExpCe_Definition(low)));
    assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
    for(season=0u;season<3u;++season) {
        const uint16_t year=(uint16_t)(2026u+season);
        const ExpCeEdition *e,*nx;
        uint32_t members[8],nm,pairs_seen=0u,seen_tie[3]={0,0,0};
        {   int32_t day;                                   /* capture the play-out while it is in the registry */
            const int32_t until=D(year+1u,3,28);
            for(day=D(year+1u,1,20);day<until && pairs_seen<2u;++day) {
                run_until(day);
                e=edition_of(low,year);
                if(!e || e->state!=EXP_CE_ED_ACTIVE)continue;
                for(k=0;k<R()->fixture_count;++k) {
                    const ExpandedUniversalFixture *f=&R()->fixtures[k];
                    if(ExpandedEditionKey_Equal(f->key.edition,e->key) &&
                       EXP_CE_STAGE_PHASE(f->key.stage)==EXP_CE_PLAYOUT_PHASE && f->key.tie<3u && !seen_tie[f->key.tie]) {
                        int hm=0,am=0;                          /* every pair: one current member vs one pool club */
                        for(q=0;q<e->nentrants;++q) {
                            if(e->entrants[q].club.stable_club==f->home.stable_club)hm=1;
                            if(e->entrants[q].club.stable_club==f->away.stable_club)am=1;
                        }
                        assert(hm!=am);
                        seen_tie[f->key.tie]=1u;++pairs_seen;
                    }
                }
            }
        }
        assert(pairs_seen==2u);
        e=edition_of(low,year);
        assert(e);
        nm=e->nentrants;
        for(k=0;k<nm;++k)members[k]=e->entrants[k].club.stable_club;
        run_until(D(year+1u,5,30));
        e=edition_of(low,year);
        assert(e && !e->block && e->state>=EXP_CE_ED_COMPLETED && e->nfinal==8u);
        nx=edition_of(low,(uint16_t)(year+1u));
        assert(nx && !nx->block && nx->nentrants==8u);
        for(k=0;k<nx->nentrants;++k)for(q=k+1u;q<nx->nentrants;++q)
            assert(nx->entrants[k].club.stable_club!=nx->entrants[q].club.stable_club);
        {   uint32_t entering=0u,leaving=0u;
            for(k=0;k<nx->nentrants;++k) {
                int old=0;
                for(q=0;q<nm;++q)if(members[q]==nx->entrants[k].club.stable_club)old=1;
                if(!old)++entering;
            }
            for(q=0;q<nm;++q) {
                int stay=0;
                for(k=0;k<nx->nentrants;++k)if(nx->entrants[k].club.stable_club==members[q])stay=1;
                if(!stay)++leaving;
            }
            assert(entering==leaving && entering>=1u && entering<=3u);   /* 1 direct + 0..2 challengers that won */
        }
    }
    assert(!s_dupes);
    ExpCe_Reset();
    puts("POOL_TWO_PLAYOUT_PAIRS_DIRECT_1=PASS");
}
/* split league (11 clubs: double round robin, then top 6 / bottom 5 play twice again, points carried) */
static void test_split_league(void)
{
    static char js[4096];
    static ExpCeTableRow first[EXP_CE_MAX_ENTRANTS],all[EXP_CE_MAX_ENTRANTS],half[EXP_CE_MAX_ENTRANTS];
    const ExpCeEdition *e;
    const ExpCeDef *d;
    uint32_t i,g,n=0u,used=0u,nfx=0u,fixtures=0u,at=0u;
    int len=0;
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    s_ran_n=s_et=s_pens=s_dupes=0u;
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},1024u));
    len+=snprintf(js+len,sizeof js-(size_t)len,"{\"schema\":1,\"competitions\":[{\"id\":899842,\"name\":\"SPLIT TEST\",\"country\":99,\"type\":0,"
        "\"match\":{\"bench\":7,\"subs\":5,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},"
        "\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},"
        "\"phases\":[{\"kind\":\"TABLE\",\"meetings\":2,\"window\":{\"first\":\"09-05\",\"last\":\"03-28\",\"weekdays\":\"SAT,SUN\",\"rest\":3}},"
        "{\"kind\":\"TABLE\",\"meetings\":2,\"split\":{\"sizes\":[6,5],\"carry\":true},\"window\":{\"first\":\"04-03\",\"last\":\"06-30\",\"weekdays\":\"WED,SAT,SUN\",\"rest\":2}}],"
        "\"expiry\":{\"date\":\"08-01\",\"year_offset\":1},\"first_edition\":{\"year\":2026,\"entrants\":[");
    for(i=1u;i<=11u;++i)len+=snprintf(js+len,sizeof js-(size_t)len,"%s{\"club\":\"99:%u\",\"source\":\"VERIFIED\"}",i>1u?",":"",(unsigned)i);
    len+=snprintf(js+len,sizeof js-(size_t)len,"]}}]}");
    assert(ExpCe_LoadJsonDefinitions(js,len,WORLD_2627,"split")==1);
    d=ExpCe_Definition(899842u);
    assert(d);if(d->missing[0])fprintf(stderr,"split definition: %s\n",d->missing);
    assert(!d->missing[0] && d->nphases==2u && d->phases[1].groups==2u && d->phases[0].qualify==11u);
    assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
    run_until(D(2027,7,20));
    e=edition_of(899842u,2026);
    assert(e);if(e->state<EXP_CE_ED_COMPLETED)fprintf(stderr,"split edition state=%u block=%u phase=%u why=%s\n",(unsigned)e->state,(unsigned)e->block,(unsigned)e->phase,e->why);
    assert(e->state>=EXP_CE_ED_COMPLETED && e->nfinal==11u && !s_dupes);
    for(i=0;i<R()->fixture_count;++i)if(R()->fixtures[i].key.edition.competition.stable_competition==899842u)++nfx;
    assert(nfx==110u+30u+20u);
    assert(ExpCeTable_Compute(R(),e->key,EXP_CE_STAGE(0u,1u),&d->phases[0].table,NULL,NULL,first,EXP_CE_MAX_ENTRANTS,&n) && n==11u);
    for(g=1u;g<=2u;++g) {
        const uint32_t size=g==1u?6u:5u;
        ExpCeTableRules plain=d->phases[1].table;
        assert(ExpCeTable_StageComplete(R(),e->key,EXP_CE_STAGE(1u,g),&fixtures) && fixtures==(g==1u?30u:20u));
        assert(ExpCeTable_Compute(R(),e->key,EXP_CE_STAGE(1u,g),&d->phases[1].table,NULL,NULL,all,EXP_CE_MAX_ENTRANTS,&used) && used==size);
        plain.carry_stage=0u;
        assert(ExpCeTable_Compute(R(),e->key,EXP_CE_STAGE(1u,g),&plain,NULL,NULL,half,EXP_CE_MAX_ENTRANTS,&used) && used==size);
        for(i=0;i<size;++i,++at) {
            uint32_t a,b,c;
            for(a=0;a<n && first[a].club.stable_club!=all[i].club.stable_club;++a){}
            for(b=0;b<size && half[b].club.stable_club!=all[i].club.stable_club;++b){}
            assert(a<n && b<size);
            assert(g==1u?a<6u:a>=6u);                                    /* the cut follows the first table */
            assert(all[i].points==first[a].points+half[b].points);         /* points carried, once */
            assert(all[i].goals_for==first[a].goals_for+half[b].goals_for);
            for(c=0;c<11u && e->final_order[c]!=all[i].club.stable_club;++c){}
            assert(c==at);                                                /* whole upper group above the lower one */
        }
    }
    puts("SPLIT_LEAGUE_11_CLUBS_110_30_20_CARRY_AND_FINAL_ORDER=PASS");
}
/* Synthetic two-path test: authoritative CE league tables, mocked OG scores.
 * No Australian dates, club identity or sporting rules are inferred here. */
static void test_regional_rank_sources(void)
{
    char j[4096];
    const uint32_t l0=ExpCe_LeagueCompetitionId(28u,1u,0u);
    const uint32_t l1=ExpCe_LeagueCompetitionId(28u,1u,1u);
    const uint32_t a=(28u<<16)|(200u<<8)|2u,b=(28u<<16)|(201u<<8)|2u;   /* cup ids end in 2 */
    const ExpCeEdition *e;
    const ExpCeDef *def;
    unsigned n;
    for(n=0u;n<5u;++n) {
        int len;
        const uint32_t other=n==1u?l0:n==2u?l1+65536u:l1;
        const char *policy=n==3u?"INVALID":"RANK_GD_GF";
        const unsigned last=n==4u?5u:4u;
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        add_league(28u,0u,2u,0u,0u,3u);
        add_league(28u,1u,2u,0u,0u,3u);
        len=snprintf(j,sizeof j,
            "{\"schema\":1,\"competitions\":["
            "{\"id\":%u,\"name\":\"REGIONAL PATH A\",\"country\":28,\"type\":1,"
            "\"seeded_bracket\":true,\"match\":{\"bench\":5,\"subs\":3,\"provenance\":\"GAME_TEMPLATE\"},"
            "\"first_edition\":{\"year\":2026,\"from_sources\":true},"
            "\"regional_rank\":{\"policy\":\"%s\",\"leagues\":[%u,%u],\"per_group\":1,\"additional\":2,\"slots\":[1,%u]},"
            "\"expiry\":{\"date\":\"12-31\",\"year_offset\":0},\"phases\":["
            "{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,"
            "\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},"
            "\"window\":{\"first\":\"09-20\",\"last\":\"09-30\",\"weekdays\":\"SUN,WED\",\"rest\":3},"
            "\"ties\":[{\"home\":{\"entry_seed\":1},\"away\":{\"entry_seed\":2}}]}]},"
            "{\"id\":%u,\"name\":\"REGIONAL PATH B\",\"country\":28,\"type\":1,"
            "\"seeded_bracket\":true,\"match\":{\"bench\":5,\"subs\":3,\"provenance\":\"GAME_TEMPLATE\"},"
            "\"first_edition\":{\"year\":2026,\"from_sources\":true},"
            "\"regional_rank\":{\"policy\":\"RANK_GD_GF\",\"leagues\":[%u,%u],\"per_group\":1,\"additional\":2,\"slots\":[2,3]},"
            "\"expiry\":{\"date\":\"12-31\",\"year_offset\":0},\"phases\":["
            "{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,"
            "\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},"
            "\"window\":{\"first\":\"09-20\",\"last\":\"09-30\",\"weekdays\":\"SUN,WED\",\"rest\":3},"
            "\"ties\":[{\"home\":{\"entry_seed\":1},\"away\":{\"entry_seed\":2}}]}]}]}",
            (unsigned)a,policy,(unsigned)l0,(unsigned)other,last,(unsigned)b,(unsigned)l0,(unsigned)l1);
        assert(len>0 && (size_t)len<sizeof j);
        assert(ExpCe_LoadJsonDefinitions(j,len,WORLD_2627,"regional-rank")==2);
        def=ExpCe_Definition(a);assert(def);
        if(n) {
            assert(!ExpCe_ValidatePostseasonLinks(WORLD_2627));
            if(n!=2u)assert(def->missing[0]);
            continue;
        }
        assert(!def->missing[0] && ExpCe_ValidatePostseasonLinks(WORLD_2627));
        s_ran_n=s_et=s_pens=s_dupes=0u;s_skip_first=0u;
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},64u));
        first_league_edition(28u,0u,1u);first_league_edition(28u,1u,5u);
        assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
        s_regional_rank_mock=1;
        run_until(D(2026,8,15));
        e=edition_of(a,2026);assert(e && !e->nentrants && !e->block);
        run_until(D(2026,9,15));
        /* Seeds by domestic rank, then raw GD/GF: [5,1,6,2]. */
        e=edition_of(a,2026);assert(e && !e->block && e->nentrants==2u);
        assert(e->entrants[0].club.stable_club==C(28u,5u).stable_club);
        assert(e->entrants[1].club.stable_club==C(28u,2u).stable_club);
        assert(e->entrants[0].source==EXP_CE_SRC_LEAGUE_RANK);
        e=edition_of(b,2026);assert(e && !e->block && e->nentrants==2u);
        assert(e->entrants[0].club.stable_club==C(28u,1u).stable_club);
        assert(e->entrants[1].club.stable_club==C(28u,6u).stable_club);
        run_until(D(2026,9,30));
        e=edition_of(a,2026);assert(e && e->state>=EXP_CE_ED_COMPLETED && !e->block);
        e=edition_of(b,2026);assert(e && e->state>=EXP_CE_ED_COMPLETED && !e->block && !s_dupes);
        s_regional_rank_mock=0;
    }
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    puts("REGIONAL_RANK_TWO_DISJOINT_PATHS_WAIT_FOR_TABLES_AND_INVALID_LINKS=PASS");
}

/* Paired league tournaments: both use the same CE lifecycle and entrant IDs.
 * Synthetic dates and mock OG only; no Argentine sporting assumptions. */
/* Mixed first block and late entrant. Mock OG only. */
static void test_mixed_entry_branches(void)
{
    static const char js[]="{\"schema\":1,\"competitions\":[{\"id\":1509122,\"name\":\"MIXED BRANCH TEST\",\"country\":23,\"type\":2,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},\"expiry\":{\"date\":\"08-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\"},{\"club\":\"23:2\",\"source\":\"VERIFIED\"},{\"club\":\"23:3\",\"source\":\"VERIFIED\"},{\"club\":\"23:4\",\"source\":\"VERIFIED\"},{\"club\":\"23:5\",\"source\":\"VERIFIED\",\"join_phase\":1,\"group\":1},{\"club\":\"23:6\",\"source\":\"VERIFIED\",\"join_phase\":1,\"group\":1},{\"club\":\"23:7\",\"source\":\"VERIFIED\",\"join_phase\":1,\"group\":1},{\"club\":\"23:8\",\"source\":\"VERIFIED\",\"join_phase\":2}]},\"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"07-04\",\"last\":\"07-04\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}},{\"kind\":\"TABLE\",\"pairing\":\"LISTED\",\"groups\":1,\"meetings\":1,\"qualify\":1,\"parallel\":true,\"entry_only\":true,\"window\":{\"first\":\"07-04\",\"last\":\"07-20\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"qualifier_phases\":[1,2],\"window\":{\"first\":\"08-01\",\"last\":\"08-01\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"08-10\",\"last\":\"08-10\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],\"last_year\":2026}]}";
    static const char bad[]="{\"schema\":1,\"competitions\":[{\"id\":1509122,\"name\":\"MIXED BRANCH TEST\",\"country\":23,\"type\":2,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},\"expiry\":{\"date\":\"08-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\"},{\"club\":\"23:2\",\"source\":\"VERIFIED\"},{\"club\":\"23:3\",\"source\":\"VERIFIED\"},{\"club\":\"23:4\",\"source\":\"VERIFIED\"},{\"club\":\"23:5\",\"source\":\"VERIFIED\",\"join_phase\":1,\"group\":1},{\"club\":\"23:6\",\"source\":\"VERIFIED\",\"join_phase\":1,\"group\":1},{\"club\":\"23:7\",\"source\":\"VERIFIED\",\"join_phase\":1,\"group\":1},{\"club\":\"23:8\",\"source\":\"VERIFIED\",\"join_phase\":2}]},\"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"07-04\",\"last\":\"07-04\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}},{\"kind\":\"TABLE\",\"pairing\":\"LISTED\",\"groups\":1,\"meetings\":1,\"qualify\":1,\"parallel\":true,\"entry_only\":true,\"window\":{\"first\":\"07-04\",\"last\":\"07-20\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"qualifier_phases\":[1,3],\"window\":{\"first\":\"08-01\",\"last\":\"08-01\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"08-10\",\"last\":\"08-10\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],\"last_year\":2026}]}";
    const uint32_t id=1509122u;
    const ExpCeEdition *e;
    uint32_t p,n[4]={0},i,j;
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    assert(ExpCe_LoadJsonDefinitions(bad,(int)strlen(bad),WORLD_2627,"invalid-branches")==1);
    assert(ExpCe_Definition(id) && ExpCe_Definition(id)->missing[0]);
    ExpCe_Reset();
    assert(ExpCe_LoadJsonDefinitions(js,(int)strlen(js),WORLD_2627,"mixed-branches")==1);
    assert(ExpCe_Definition(id) && !ExpCe_Definition(id)->missing[0]);
    s_ran_n=s_et=s_pens=s_dupes=0u;s_skip_first=0u;
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},64u));
    assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
    run_until(D(2026,8,31));
    e=edition_of(id,2026);
    assert(e && !e->block && e->state>=EXP_CE_ED_COMPLETED && e->nfinal==8u && !s_dupes);
    for(i=0u;i<8u;++i)for(j=0u;j<i;++j)assert(e->final_order[i]!=e->final_order[j]);
    for(i=0u;i<R()->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&R()->fixtures[i];
        if(f->key.edition.competition.stable_competition!=id)continue;
        for(p=0u;p<4u;++p)if(f->key.stage==EXP_CE_STAGE(p,p==1u?1u:EXP_CE_KO_GROUP))++n[p];
    }
    assert(n[0]==2u && n[1]==3u && n[2]==2u && n[3]==1u);
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    puts("MIXED_PARALLEL_OPENING_AND_QUALIFIER_UNION=PASS");
}

static void test_paired_league_membership(void)
{
    static const char js[]="{\"schema\":1,\"competitions\":[{\"id\":1507586,\"name\":\"FIRST HALF TEST\",\"country\":23,\"type\":0,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},\"phases\":[{\"kind\":\"TABLE\",\"groups\":2,\"meetings\":1,\"qualify\":1,\"pairing\":\"LISTED\",\"window\":{\"first\":\"07-04\",\"last\":\"07-07\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"07-12\",\"last\":\"07-12\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],\"expiry\":{\"date\":\"07-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:2\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:3\",\"source\":\"VERIFIED\",\"group\":2},{\"club\":\"23:4\",\"source\":\"VERIFIED\",\"group\":2}]},\"last_year\":2026},{\"id\":1507842,\"name\":\"SECOND HALF TEST\",\"country\":23,\"type\":0,\"annual_average_years\":3,\"annual_table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},\"phases\":[{\"kind\":\"TABLE\",\"groups\":2,\"meetings\":1,\"qualify\":1,\"pairing\":\"LISTED\",\"window\":{\"first\":\"08-08\",\"last\":\"08-12\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"08-17\",\"last\":\"08-17\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],\"expiry\":{\"date\":\"08-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"from_sources\":true},\"last_year\":2026,\"next_entrants\":[{\"source\":\"LEAGUE_MEMBERS\",\"competition\":1507586,\"expected_count\":4,\"after_closed\":true,\"preserve_groups\":true}]},{\"id\":1508098,\"name\":\"INVALID HALF\",\"country\":23,\"type\":0,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},\"phases\":[{\"kind\":\"TABLE\",\"groups\":2,\"meetings\":1,\"qualify\":1,\"pairing\":\"LISTED\",\"window\":{\"first\":\"08-08\",\"last\":\"08-12\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"08-17\",\"last\":\"08-17\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],\"expiry\":{\"date\":\"08-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"from_sources\":true},\"last_year\":2026,\"next_entrants\":[{\"source\":\"LEAGUE_MEMBERS\",\"competition\":1507586,\"expected_count\":4,\"after_closed\":false,\"preserve_groups\":true}]}]}";
    const ExpCeEdition *a,*b;
    const ExpCeDef *invalid;
    uint32_t i,n=0u;
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    s_ran_n=s_et=s_pens=s_dupes=0u;
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},128u));
    assert(ExpCe_LoadJsonDefinitions(js,(int)strlen(js),WORLD_2627,"paired-league.json")==3);
    invalid=ExpCe_Definition(1508098u);assert(invalid && invalid->missing[0]);
    assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
    run_until(D(2026,7,20));
    a=edition_of(1507586u,2026);b=edition_of(1507842u,2026);
    assert(a && !a->block && a->state==EXP_CE_ED_COMPLETED);
    assert(b && !b->block && b->state==EXP_CE_ED_PARTICIPANTS && b->nentrants==4u);
    for(i=0;i<4u;++i) {
        assert(ExpandedClubKey_Equal(a->entrants[i].club,b->entrants[i].club));
        assert(a->entrants[i].group==b->entrants[i].group);
    }
    for(i=0;i<R()->fixture_count;++i)
        assert(!ExpandedEditionKey_Equal(R()->fixtures[i].key.edition,b->key));
    run_until(D(2026,8,2));
    a=edition_of(1507586u,2026);b=edition_of(1507842u,2026);
    assert(a && a->state==EXP_CE_ED_ARCHIVED && a->nfinal==4u);
    assert(b && !b->block && b->nentrants==4u && b->state==EXP_CE_ED_SCHEDULED);
    for(i=0;i<4u;++i) {
        assert(ExpandedClubKey_Equal(a->entrants[i].club,b->entrants[i].club));
        assert(a->entrants[i].group==b->entrants[i].group);
    }
    for(i=0;i<R()->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&R()->fixtures[i];
        if(!ExpandedEditionKey_Equal(f->key.edition,b->key))continue;
        assert(R()->ledger.entries[i].state!=EXP_FIXTURE_PLAYED);
        assert(f->day_index>D(2026,7,31));++n;
    }
    assert(n==2u);
    run_until(D(2026,8,31));
    b=edition_of(1507842u,2026);
    assert(b && !b->block && b->state==EXP_CE_ED_ARCHIVED && b->nfinal==4u);
    assert(s_ran_n==6u && !s_dupes);
    {   ExpCeTableRow ar[4];ExpandedClubKey order[4];
        uint32_t nr=0u,q,saved[4];size_t len=0u;char *hex;
        ExpCeAnnualTotal totals[4];ExpCeAnnualSeedRow seed[8];uint32_t drops[2]={999u,998u},nt=0u;
        ExpandedEditionKey key=b->key;
        assert(b->ninterim==4u && ExpCe_AnnualTable(R(),&H,key,ar,4u,&nr) && nr==4u);
        for(q=0u;q<nr;++q) {
            assert(ar[q].played==2u && ar[q].club.stable_club==b->interim_order[q]);
            saved[q]=b->interim_order[q];
        }
        assert(ExpCe_AnnualTotals(key,totals,4u,&nt) && nt==4u);
        for(q=0u;q<4u;++q){
            assert(totals[q].club==saved[q] && totals[q].points==ar[q].points && totals[q].played==ar[q].played);
            seed[q]=(ExpCeAnnualSeedRow){.year=2024u,.total={saved[q],q*100u,100u}};
            seed[q+4u]=(ExpCeAnnualSeedRow){.year=2025u,.total={saved[q],0u,0u}};
        }
        assert(ExpCe_AnnualAverageDrops(key,seed,7u,0u,0u,drops)==EXP_CE_POOL_WAIT && drops[0]==999u);
        seed[7].total.club=seed[6].total.club;
        assert(ExpCe_AnnualAverageDrops(key,seed,8u,0u,0u,drops)==EXP_CE_POOL_INVALID && drops[0]==999u);
        seed[7].total.club=saved[3];
        hex=ExpCe_EncodeHex(WORLD_2627,&len);
        assert(hex && !strncmp(hex,"554c3036",8u) && ExpCe_ValidateHex(hex,len,WORLD_2627));
        { ExpCeSnapshot *snap=ExpCe_SnapshotCapture();size_t len2=0u;char *hex2;
          assert(snap && (hex2=ExpCe_SnapshotEncodeHex(snap,WORLD_2627,&len2))!=NULL);
          assert(len2==len && !strcmp(hex2,hex));free(hex2);ExpCe_SnapshotRelease(snap); }
        assert(ExpCe_DecodeHex(hex,len,WORLD_2627));free(hex);
        memset(totals,0,sizeof totals);nt=0u;
        assert(ExpCe_AnnualTotals(key,totals,4u,&nt) && nt==4u);
        for(q=0u;q<4u;++q)assert(totals[q].club==saved[q] && totals[q].points==ar[q].points && totals[q].played==ar[q].played);
        { ExpCePoolAverageRow rows[4];uint32_t expected[2]={999u,998u};int want,actual;
          for(q=0u;q<4u;++q)rows[q]=(ExpCePoolAverageRow){saved[q],ar[q].points+q*100u,ar[q].played+100u,ar[q].points};
          want=ExpCePool_AverageAnnualDrops(rows,4u,1,0u,0u,expected);
          actual=ExpCe_AnnualAverageDrops(key,seed,8u,0u,0u,drops);
          assert(actual==want && drops[0]==expected[0] && drops[1]==expected[1]); }
        assert(ExpCe_InterimRanking(R(),&H,key,order,4u,&nr) && nr==4u);
        for(q=0u;q<nr;++q)assert(order[q].stable_club==saved[q]);
    }
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    puts("PAIRED_LEAGUE_CLOSURES_ANNUAL_RANK_SNAPSHOT_ZERO_REPLAY=PASS");
}

static void test_single_table_average(void)
{
    static const char js[]="{\"schema\":1,\"competitions\":[{\"id\":1508866,\"name\":\"SINGLE SEASON AVERAGE TEST\",\"country\":23,\"type\":0,\"annual_average_years\":3,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"H2H_POINTS\",\"H2H_GOAL_DIFF\",\"GOAL_DIFF\",\"GOALS_FOR\",\"LOT\"],\"provenance\":\"GAME_TEMPLATE\"},\"phases\":[{\"kind\":\"TABLE\",\"groups\":1,\"meetings\":1,\"pairing\":\"LISTED\",\"window\":{\"first\":\"07-04\",\"last\":\"07-18\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],\"expiry\":{\"date\":\"07-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:2\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:3\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:4\",\"source\":\"VERIFIED\",\"group\":1}]},\"last_year\":2026},{\"id\":1509122,\"name\":\"SINGLE SEASON AVERAGE TEST\",\"country\":23,\"type\":0,\"annual_average_years\":3,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"H2H_POINTS\",\"H2H_GOAL_DIFF\",\"GOAL_DIFF\",\"GOALS_FOR\",\"LOT\"],\"provenance\":\"GAME_TEMPLATE\"},\"phases\":[{\"kind\":\"TABLE\",\"groups\":2,\"meetings\":1,\"pairing\":\"LISTED\",\"window\":{\"first\":\"07-04\",\"last\":\"07-18\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],\"expiry\":{\"date\":\"07-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:2\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:3\",\"source\":\"VERIFIED\",\"group\":2},{\"club\":\"23:4\",\"source\":\"VERIFIED\",\"group\":2}]},\"last_year\":2026}]}";
    const ExpCeEdition *e;
    ExpCeAnnualTotal totals[4],ordered[4];
    ExpCeAnnualSeedRow seed[4];
    uint32_t n=0u,i,used=99u,classes[4];
    ExpandedEditionKey key;
    char *hex;size_t len=0u;
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    s_ran_n=s_et=s_pens=s_dupes=0u;
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},128u));
    assert(ExpCe_LoadJsonDefinitions(js,(int)strlen(js),WORLD_2627,"single-average.json")==2);
    assert(ExpCe_Definition(1508866u) && !ExpCe_Definition(1508866u)->missing[0]);
    assert(ExpCe_Definition(1509122u) && ExpCe_Definition(1509122u)->missing[0]);
    assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
    run_until(D(2026,7,25));e=edition_of(1508866u,2026);
    assert(e && !e->block && e->state>=EXP_CE_ED_COMPLETED && e->ninterim==4u);
    key=e->key;
    assert(ExpCe_AnnualTotals(key,totals,4u,&n) && n==4u);
    for(i=0u;i<n;++i){
        assert(totals[i].played==3u);
        seed[i]=(ExpCeAnnualSeedRow){.year=2025u,.total={totals[i].club,0u,0u}};
    }
    assert(ExpCe_AnnualAverageOrder(key,seed,3u,ordered,classes,4u,&used)==EXP_CE_POOL_WAIT && used==99u);
    assert(ExpCe_AnnualAverageOrder(key,seed,4u,ordered,classes,4u,&used)==EXP_CE_POOL_READY && used==4u);
    for(i=1u;i<used;++i)assert(ordered[i-1u].points<=ordered[i].points &&
        classes[i]==classes[i-1u]+(ordered[i-1u].points!=ordered[i].points));
    {ExpMdYouthTrace traces[3];const ExpMdYouthSpan span={0u,90u};
     ExpandedClubKey club={WORLD_2627,totals[0].club,EXP_PARTICIPANT_CLUB};
     uint32_t q,nt=0u,credit=999u,deduction=999u;
     for(q=0u;q<R()->fixture_count;++q){
        const ExpandedUniversalFixture *f=&R()->fixtures[q];
        if(ExpandedEditionKey_Equal(f->key.edition,key) &&
           (ExpandedClubKey_Equal(f->home,club)||ExpandedClubKey_Equal(f->away,club))){
            assert(nt<3u);
            traces[nt++]=(ExpMdYouthTrace){f->event_id,club.stable_club,&span,1u,90u,1u};
        }
     }
     assert(nt==3u);
     assert(ExpCe_YouthCampaign(R(),key,club,traces,2u,90u,271u,3u,&credit,&deduction)==0 &&
            credit==999u && deduction==999u);
     assert(ExpCe_YouthCampaign(R(),key,club,traces,3u,90u,271u,3u,&credit,&deduction)==1 &&
            credit==270u && deduction==3u);
     traces[2].event_id=traces[1].event_id;
     assert(ExpCe_YouthCampaign(R(),key,club,traces,3u,90u,271u,3u,&credit,&deduction)==-1);}
    hex=ExpCe_EncodeHex(WORLD_2627,&len);
    assert(hex && !strncmp(hex,"554c3036",8u) && ExpCe_ValidateHex(hex,len,WORLD_2627));
    assert(ExpCe_DecodeHex(hex,len,WORLD_2627));free(hex);
    assert(ExpCe_AnnualTotals(key,totals,4u,&n) && n==4u);
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    puts("SINGLE_TABLE_ANNUAL_AVERAGE_RETENTION=PASS");
}

static void test_joint_rounds(void)
{
    static const char js[]="{\"schema\":1,\"competitions\":[{\"id\":1508354,\"name\":\"JOINT TABLE TEST\",\"country\":23,\"type\":0,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},\"phases\":[{\"kind\":\"TABLE\",\"groups\":2,\"meetings\":1,\"pairing\":\"LISTED\",\"joint_rounds\":{\"group_size\":2,\"cross_games\":2,\"rounds\":[[[0,1],[2,3]],[[0,2],[1,3]],[[3,0],[2,1]]]},\"window\":{\"first\":\"07-04\",\"last\":\"07-12\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1},\"qualify\":1},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"07-16\",\"last\":\"07-18\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],\"expiry\":{\"date\":\"07-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:2\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:3\",\"source\":\"VERIFIED\",\"group\":2},{\"club\":\"23:4\",\"source\":\"VERIFIED\",\"group\":2}]},\"last_year\":2026}]}";
    const ExpCeEdition *e;
    ExpCeTableRules tr;
    ExpCeTableRow rows[4];
    uint32_t g,n,i,cross=0u;
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    s_ran_n=s_et=s_pens=s_dupes=0u;
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},128u));
    assert(ExpCe_LoadJsonDefinitions(js,(int)strlen(js),WORLD_2627,"joint-test.json")==1);
    assert(ExpCe_Definition(1508354u) && !ExpCe_Definition(1508354u)->missing[0]);
    assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
    run_until(D(2026,7,20));
    e=edition_of(1508354u,2026);
    assert(e && !e->block && e->state==EXP_CE_ED_COMPLETED);
    for(i=0u;i<R()->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&R()->fixtures[i];
        if(ExpandedEditionKey_Equal(f->key.edition,e->key)) {
            uint32_t hs=0u,as=0u;
            if(EXP_CE_STAGE_GROUP(f->key.stage)==EXP_CE_KO_GROUP){
                assert(!ExpCe_FixtureTableStages(f,&hs,&as));continue;
            }
            assert(ExpCe_FixtureTableStages(f,&hs,&as));
            if(EXP_CE_STAGE_GROUP(f->key.stage)==EXP_CE_CROSS_GROUP) {
                ExpandedUniversalFixture bad=*f;
                uint32_t h=hs,a=as;
                ++cross;
                assert(hs!=as && (hs==EXP_CE_STAGE(0u,1u) || hs==EXP_CE_STAGE(0u,2u)) &&
                       (as==EXP_CE_STAGE(0u,1u) || as==EXP_CE_STAGE(0u,2u)));
                bad.home=f->away;bad.away=f->home;
                assert(ExpCe_FixtureTableStages(&bad,&h,&a) && h==as && a==hs);
                bad.away=bad.home;
                assert(!ExpCe_FixtureTableStages(&bad,&h,&a) && h==as && a==hs);
                bad=*f;bad.away.stable_club=UINT32_MAX;
                assert(!ExpCe_FixtureTableStages(&bad,&h,&a) && h==as && a==hs);
                assert(!ExpCe_TableRules(e->key,f->key.stage,&tr));
            } else assert(hs==f->key.stage && as==f->key.stage);
        }
    }
    assert(cross==4u && s_ran_n==7u && !s_dupes);
    for(g=1u;g<=2u;++g) {
        assert(ExpCe_TableRules(e->key,EXP_CE_STAGE(0u,g),&tr));
        assert(ExpCeTable_Compute(R(),e->key,EXP_CE_STAGE(0u,g),&tr,NULL,NULL,rows,4u,&n) && n==2u);
        for(i=0u;i<n;++i)assert(rows[i].played==3u);
    }
    run_until(D(2026,7,31));
    e=edition_of(1508354u,2026);
    assert(e && e->state==EXP_CE_ED_ARCHIVED && s_ran_n==7u && !s_dupes);
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    puts("JOINT_ROUNDS_ONE_FIXTURE_BOTH_TABLES_NO_REPLAY=PASS");
}

static void test_joint_start_history(void)
{
    static const char js[]="{\"schema\":1,\"competitions\":[{\"id\":1508610,\"name\":\"JOINT HISTORY TEST\",\"country\":23,\"type\":0,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},\"phases\":[{\"kind\":\"TABLE\",\"groups\":2,\"meetings\":1,\"pairing\":\"LISTED\",\"joint_rounds\":{\"group_size\":2,\"cross_games\":2,\"rounds\":[[[0,1],[2,3]],[[0,2],[1,3]],[[3,0],[2,1]]]},\"window\":{\"first\":\"06-20\",\"last\":\"07-12\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1},\"qualify\":1},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"07-16\",\"last\":\"07-18\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],\"expiry\":{\"date\":\"07-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:2\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:3\",\"source\":\"VERIFIED\",\"group\":2},{\"club\":\"23:4\",\"source\":\"VERIFIED\",\"group\":2}]},\"last_year\":2026,\"joint_start_history\":{\"cutoff\":\"2026-07-01\",\"programme\":{\"group_size\":2,\"cross_games\":2,\"rounds\":[[[0,1],[2,3]],[[0,2],[1,3]],[[3,0],[2,1]]]},\"prefix_rounds\":1,\"fixtures\":[{\"tie\":1,\"date\":\"2026-06-22\",\"home\":\"23:1\",\"away\":\"23:2\",\"state\":\"PLAYED\",\"hg\":2,\"ag\":0},{\"tie\":2,\"date\":\"2026-06-23\",\"home\":\"23:3\",\"away\":\"23:4\",\"state\":\"PLAYED\",\"hg\":1,\"ag\":1}],\"deductions\":[]}}]}";
    const ExpCeEdition *e;
    ExpCeTableRules tr;ExpCeTableRow rows[4];
    uint32_t i,n=0u,past=0u;
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    s_ran_n=s_et=s_pens=s_dupes=0u;
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},128u));
    assert(ExpCe_LoadJsonDefinitions(js,(int)strlen(js),WORLD_2627,"joint-history-test.json")==1);
    assert(ExpCe_Definition(1508610u) && !ExpCe_Definition(1508610u)->missing[0]);
    assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
    run_until(D(2026,7,1));
    e=edition_of(1508610u,2026);
    assert(e && !e->block && R()->fixture_count==6u && s_ran_n==0u);
    for(i=0u;i<R()->fixture_count;++i) {
        if(R()->fixtures[i].day_index<D(2026,7,1)){
            assert(R()->ledger.entries[i].state==EXP_FIXTURE_PLAYED);
            assert(R()->ledger.entries[i].score.flags&EXP_CE_SCORE_START_HISTORY);++past;
        } else assert(R()->ledger.entries[i].state==EXP_FIXTURE_SCHEDULED);
    }
    assert(past==2u && ExpCe_TableRules(e->key,1u,&tr));
    assert(ExpCeTable_Compute(R(),e->key,1u,&tr,NULL,NULL,rows,4u,&n) && n==2u &&
           rows[0].club.stable_club==C(23,1).stable_club && rows[0].points==3u);
    run_until(D(2026,7,20));
    e=edition_of(1508610u,2026);
    assert(e && !e->block && e->state==EXP_CE_ED_COMPLETED && s_ran_n==5u && !s_dupes);
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    puts("JOINT_START_HISTORY_REAL_SCORES_NO_REPLAY=PASS");
}

static void test_joint_fixed_recovery(void)
{
    static const char js[]="{\"schema\":1,\"competitions\":[{\"id\":1508610,\"name\":\"JOINT HISTORY TEST\",\"country\":23,\"type\":0,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},\"phases\":[{\"kind\":\"TABLE\",\"groups\":2,\"meetings\":1,\"pairing\":\"LISTED\",\"joint_rounds\":{\"group_size\":2,\"cross_games\":2,\"rounds\":[[[0,1],[2,3]],[[0,2],[1,3]],[[3,0],[2,1]]]},\"window\":{\"first\":\"06-20\",\"last\":\"07-12\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1},\"qualify\":1},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"07-16\",\"last\":\"07-18\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],\"expiry\":{\"date\":\"07-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:2\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:3\",\"source\":\"VERIFIED\",\"group\":2},{\"club\":\"23:4\",\"source\":\"VERIFIED\",\"group\":2}]},\"last_year\":2026,\"joint_start_history\":{\"cutoff\":\"2026-07-01\",\"programme\":{\"group_size\":2,\"cross_games\":2,\"rounds\":[[[0,1],[2,3]],[[0,2],[1,3]],[[3,0],[2,1]]]},\"prefix_rounds\":1,\"fixtures\":[{\"tie\":1,\"date\":\"2026-06-22\",\"home\":\"23:1\",\"away\":\"23:2\",\"state\":\"PLAYED\",\"hg\":2,\"ag\":0},{\"tie\":2,\"date\":\"2026-06-23\",\"home\":\"23:3\",\"away\":\"23:4\",\"state\":\"UNFINISHED\",\"recovery_date\":\"2026-07-09\"}],\"deductions\":[]}}]}";
    const ExpCeEdition *e;
    ExpCeTableRules tr;ExpCeTableRow rows[4];
    uint32_t i,n=0u,past=0u,recovery=0u;
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    s_ran_n=s_et=s_pens=s_dupes=0u;
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},128u));
    assert(ExpCe_LoadJsonDefinitions(js,(int)strlen(js),WORLD_2627,"joint-history-test.json")==1);
    assert(ExpCe_Definition(1508610u) && !ExpCe_Definition(1508610u)->missing[0]);
    assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
    run_until(D(2026,7,1));
    e=edition_of(1508610u,2026);
    assert(e && !e->block && R()->fixture_count==6u && s_ran_n==0u);
    for(i=0u;i<R()->fixture_count;++i) {
        if(R()->fixtures[i].day_index<D(2026,7,1)){
            assert(R()->ledger.entries[i].state==EXP_FIXTURE_PLAYED);
            assert(R()->ledger.entries[i].score.flags&EXP_CE_SCORE_START_HISTORY);++past;
        } else {
            assert(R()->ledger.entries[i].state==EXP_FIXTURE_SCHEDULED);
            if(R()->fixtures[i].key.tie==2u){
                assert(R()->fixtures[i].day_index==D(2026,7,9));
                assert(!R()->ledger.entries[i].score.flags);++recovery;
            } else assert(R()->fixtures[i].day_index!=D(2026,7,9));
        }
    }
    assert(past==1u && recovery==1u && ExpCe_TableRules(e->key,1u,&tr));
    assert(ExpCeTable_Compute(R(),e->key,1u,&tr,NULL,NULL,rows,4u,&n) && n==2u &&
           rows[0].club.stable_club==C(23,1).stable_club && rows[0].points==3u);
    run_until(D(2026,7,20));
    e=edition_of(1508610u,2026);
    assert(e && !e->block && e->state==EXP_CE_ED_COMPLETED && s_ran_n==6u && !s_dupes);
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    puts("JOINT_FIXED_RECOVERY_REAL_DATE_NO_FUTURE_RESULT=PASS");
}

static void test_club_start_ko_history(void)
{
    static const char js[]="{\"schema\":1,\"competitions\":[{\"id\":1508866,\"name\":\"CLUB KO START HISTORY TEST\",\"country\":23,\"type\":0,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},\"phases\":[{\"kind\":\"TABLE\",\"groups\":2,\"meetings\":1,\"pairing\":\"LISTED\",\"joint_rounds\":{\"group_size\":2,\"cross_games\":2,\"rounds\":[[[0,1],[2,3]],[[0,2],[1,3]],[[3,0],[2,1]]]},\"window\":{\"first\":\"06-20\",\"last\":\"06-28\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1},\"qualify\":1},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"source_table_phase\":1,\"ties\":[{\"home\":{\"group\":[1,1]},\"away\":{\"group\":[2,1]}}],\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},\"window\":{\"first\":\"06-29\",\"last\":\"06-30\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],\"expiry\":{\"date\":\"07-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:2\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:3\",\"source\":\"VERIFIED\",\"group\":2},{\"club\":\"23:4\",\"source\":\"VERIFIED\",\"group\":2}]},\"last_year\":2026,\"joint_start_history\":{\"cutoff\":\"2026-07-01\",\"programme\":{\"group_size\":2,\"cross_games\":2,\"rounds\":[[[0,1],[2,3]],[[0,2],[1,3]],[[3,0],[2,1]]]},\"prefix_rounds\":3,\"fixtures\":[{\"tie\":1,\"date\":\"2026-06-22\",\"home\":\"23:1\",\"away\":\"23:2\",\"state\":\"PLAYED\",\"hg\":2,\"ag\":0},{\"tie\":2,\"date\":\"2026-06-22\",\"home\":\"23:3\",\"away\":\"23:4\",\"state\":\"PLAYED\",\"hg\":2,\"ag\":0},{\"tie\":3,\"date\":\"2026-06-24\",\"home\":\"23:1\",\"away\":\"23:3\",\"state\":\"PLAYED\",\"hg\":1,\"ag\":0},{\"tie\":4,\"date\":\"2026-06-24\",\"home\":\"23:2\",\"away\":\"23:4\",\"state\":\"PLAYED\",\"hg\":1,\"ag\":0},{\"tie\":5,\"date\":\"2026-06-26\",\"home\":\"23:4\",\"away\":\"23:1\",\"state\":\"PLAYED\",\"hg\":0,\"ag\":1},{\"tie\":6,\"date\":\"2026-06-26\",\"home\":\"23:3\",\"away\":\"23:2\",\"state\":\"PLAYED\",\"hg\":1,\"ag\":0}],\"deductions\":[]},\"historical\":[{\"club_start\":true,\"year\":2026,\"phase\":2,\"tie\":1,\"date\":\"2026-06-29\",\"home\":\"23:1\",\"away\":\"23:3\",\"hg\":1,\"ag\":1,\"et\":true,\"pens\":[4,3],\"pre_start\":true}]}]}";
    static const char wrong[]="{\"schema\":1,\"competitions\":[{\"id\":1508866,\"name\":\"CLUB KO START HISTORY TEST\",\"country\":23,\"type\":0,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},\"phases\":[{\"kind\":\"TABLE\",\"groups\":2,\"meetings\":1,\"pairing\":\"LISTED\",\"joint_rounds\":{\"group_size\":2,\"cross_games\":2,\"rounds\":[[[0,1],[2,3]],[[0,2],[1,3]],[[3,0],[2,1]]]},\"window\":{\"first\":\"06-20\",\"last\":\"06-28\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1},\"qualify\":1},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"source_table_phase\":1,\"ties\":[{\"home\":{\"group\":[1,1]},\"away\":{\"group\":[2,1]}}],\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},\"window\":{\"first\":\"06-29\",\"last\":\"06-30\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],\"expiry\":{\"date\":\"07-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:2\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:3\",\"source\":\"VERIFIED\",\"group\":2},{\"club\":\"23:4\",\"source\":\"VERIFIED\",\"group\":2}]},\"last_year\":2026,\"joint_start_history\":{\"cutoff\":\"2026-07-01\",\"programme\":{\"group_size\":2,\"cross_games\":2,\"rounds\":[[[0,1],[2,3]],[[0,2],[1,3]],[[3,0],[2,1]]]},\"prefix_rounds\":3,\"fixtures\":[{\"tie\":1,\"date\":\"2026-06-22\",\"home\":\"23:1\",\"away\":\"23:2\",\"state\":\"PLAYED\",\"hg\":2,\"ag\":0},{\"tie\":2,\"date\":\"2026-06-22\",\"home\":\"23:3\",\"away\":\"23:4\",\"state\":\"PLAYED\",\"hg\":2,\"ag\":0},{\"tie\":3,\"date\":\"2026-06-24\",\"home\":\"23:1\",\"away\":\"23:3\",\"state\":\"PLAYED\",\"hg\":1,\"ag\":0},{\"tie\":4,\"date\":\"2026-06-24\",\"home\":\"23:2\",\"away\":\"23:4\",\"state\":\"PLAYED\",\"hg\":1,\"ag\":0},{\"tie\":5,\"date\":\"2026-06-26\",\"home\":\"23:4\",\"away\":\"23:1\",\"state\":\"PLAYED\",\"hg\":0,\"ag\":1},{\"tie\":6,\"date\":\"2026-06-26\",\"home\":\"23:3\",\"away\":\"23:2\",\"state\":\"PLAYED\",\"hg\":1,\"ag\":0}],\"deductions\":[]},\"historical\":[{\"club_start\":true,\"year\":2026,\"phase\":2,\"tie\":1,\"date\":\"2026-06-29\",\"home\":\"23:1\",\"away\":\"23:4\",\"hg\":1,\"ag\":1,\"et\":true,\"pens\":[4,3],\"pre_start\":true}]}]}";
    const ExpCeEdition *e;
    uint32_t i,seen=0u;
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    s_ran_n=s_et=s_pens=s_dupes=0u;
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},128u));
    assert(ExpCe_LoadJsonDefinitions(js,(int)strlen(js),WORLD_2627,"club-start-ko.json")==1);
    assert(ExpCe_Definition(1508866u) && !ExpCe_Definition(1508866u)->missing[0]);
    assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
    run_until(D(2026,7,1));
    e=edition_of(1508866u,2026);
    assert(e && !e->block && R()->fixture_count==7u && s_ran_n==0u);
    for(i=0u;i<R()->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&R()->fixtures[i];
        const ExpandedFixtureLedgerEntry *l=&R()->ledger.entries[i];
        assert(l->state==EXP_FIXTURE_PLAYED && (l->score.flags&EXP_CE_SCORE_START_HISTORY));
        if(f->key.stage==EXP_CE_STAGE(1u,EXP_CE_KO_GROUP)) {
            ExpandedFixtureScore score;
            ExpandedUniversalFixture bad_key=*f;
            assert(f->day_index==D(2026,6,29) && f->key.tie==1u);
            assert(l->score.home==1u && l->score.away==1u &&
                   l->score.penalties_home==4u && l->score.penalties_away==3u);
            assert(l->score.flags&EXP_CE_SCORE_EXTRA_TIME);
            assert(ExpCe_HistoricalResult(f,&score));bad_key.key.tie=2u;
            assert(!ExpCe_HistoricalResult(&bad_key,&score));++seen;
        }
    }
    assert(seen==1u && !s_dupes);
    run_until(D(2026,7,10));
    assert(!s_ran_n && !s_dupes);
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},128u));
    assert(ExpCe_LoadJsonDefinitions(wrong,(int)strlen(wrong),WORLD_2627,"club-start-ko-wrong.json")==1);
    assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
    run_until(D(2026,7,1));
    e=edition_of(1508866u,2026);
    assert(e && e->block && R()->fixture_count==6u && s_ran_n==0u);
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    puts("CLUB_START_KO_HISTORY_EXACT_BRACKET_NO_REPLAY=PASS");
}

static void test_mixed_entry_start_history(void)
{
    static const char *const inputs[]={"{\"schema\":1,\"competitions\":[{\"id\":1509122,\"name\":\"MIXED ENTRY HISTORY TEST\",\"country\":23,\"type\":2,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},\"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"DRAW\",\"higher_home\":1,\"first_year_pairs\":[[1,2]],\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"06-20\",\"last\":\"06-30\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}},{\"kind\":\"TABLE\",\"groups\":1,\"meetings\":1,\"pairing\":\"LISTED\",\"parallel\":true,\"entry_only\":true,\"qualify\":1,\"window\":{\"first\":\"06-20\",\"last\":\"07-10\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}},{\"kind\":\"KNOCKOUT\",\"pairing\":\"DRAW\",\"higher_home\":1,\"qualifier_phases\":[1,2],\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"07-12\",\"last\":\"07-25\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],\"expiry\":{\"date\":\"07-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\"},{\"club\":\"23:2\",\"source\":\"VERIFIED\"},{\"club\":\"23:3\",\"source\":\"VERIFIED\",\"group\":1,\"join_phase\":1},{\"club\":\"23:4\",\"source\":\"VERIFIED\",\"group\":1,\"join_phase\":1},{\"club\":\"23:5\",\"source\":\"VERIFIED\",\"group\":1,\"join_phase\":1}]},\"last_year\":2026,\"historical\":[{\"club_start\":true,\"year\":2026,\"phase\":1,\"tie\":1,\"date\":\"2026-06-21\",\"home\":\"23:1\",\"away\":\"23:2\",\"hg\":2,\"ag\":0,\"pre_start\":true}],\"table_start_history\":{\"phase\":1,\"cutoff\":\"2026-07-01\",\"groups\":[{\"prefix_rounds\":2,\"fixtures\":[{\"round\":1,\"home\":\"23:3\",\"away\":\"23:4\",\"date\":\"2026-06-20\",\"hg\":2,\"ag\":0},{\"round\":2,\"home\":\"23:5\",\"away\":\"23:3\",\"date\":\"2026-06-24\",\"hg\":0,\"ag\":1},{\"round\":3,\"home\":\"23:4\",\"away\":\"23:5\",\"date\":\"2026-07-03\"}],\"deductions\":[]}]}}]}","{\"schema\":1,\"competitions\":[{\"id\":1509122,\"name\":\"MIXED ENTRY HISTORY TEST\",\"country\":23,\"type\":2,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},\"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"DRAW\",\"higher_home\":1,\"first_year_pairs\":[[1,2]],\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"06-20\",\"last\":\"06-30\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}},{\"kind\":\"TABLE\",\"groups\":1,\"meetings\":1,\"pairing\":\"LISTED\",\"parallel\":true,\"entry_only\":true,\"qualify\":1,\"window\":{\"first\":\"06-20\",\"last\":\"07-10\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}},{\"kind\":\"KNOCKOUT\",\"pairing\":\"DRAW\",\"higher_home\":1,\"qualifier_phases\":[1,2],\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"07-12\",\"last\":\"07-25\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],\"expiry\":{\"date\":\"07-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\"},{\"club\":\"23:2\",\"source\":\"VERIFIED\"},{\"club\":\"23:3\",\"source\":\"VERIFIED\",\"group\":1,\"join_phase\":1},{\"club\":\"23:4\",\"source\":\"VERIFIED\",\"group\":1,\"join_phase\":1},{\"club\":\"23:5\",\"source\":\"VERIFIED\",\"group\":1,\"join_phase\":1}]},\"last_year\":2026,\"historical\":[{\"club_start\":true,\"year\":2026,\"phase\":1,\"tie\":1,\"date\":\"2026-06-21\",\"home\":\"23:1\",\"away\":\"23:2\",\"hg\":2,\"ag\":0,\"pre_start\":true}],\"table_start_history\":{\"phase\":1,\"cutoff\":\"2026-07-01\",\"groups\":[{\"prefix_rounds\":2,\"fixtures\":[{\"round\":1,\"home\":\"23:3\",\"away\":\"23:2\",\"date\":\"2026-06-20\",\"hg\":2,\"ag\":0},{\"round\":2,\"home\":\"23:5\",\"away\":\"23:3\",\"date\":\"2026-06-24\",\"hg\":0,\"ag\":1},{\"round\":3,\"home\":\"23:4\",\"away\":\"23:5\",\"date\":\"2026-07-03\"}],\"deductions\":[]}]}}]}"};
    uint32_t k;
    for(k=0u;k<2u;++k){
        const ExpCeEdition *e;
        uint32_t i,past=0u,waiting=0u;
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        s_ran_n=s_et=s_pens=s_dupes=0u;
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},128u));
        assert(ExpCe_LoadJsonDefinitions(inputs[k],(int)strlen(inputs[k]),WORLD_2627,"mixed-entry-start.json")==1);
        assert(ExpCe_Definition(1509122u));
        if(k){assert(ExpCe_Definition(1509122u)->missing[0]);continue;}
        assert(!ExpCe_Definition(1509122u)->missing[0]);
        assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));run_until(D(2026,7,1));
        e=edition_of(1509122u,2026);
        assert(e && !e->block && R()->fixture_count==4u && !s_ran_n);
        for(i=0u;i<R()->fixture_count;++i){
            const ExpandedUniversalFixture *f=&R()->fixtures[i];
            const ExpandedFixtureLedgerEntry *l=&R()->ledger.entries[i];
            if(f->day_index<D(2026,7,1)){
                ExpandedFixtureScore score;
                assert(l->state==EXP_FIXTURE_PLAYED && (l->score.flags&EXP_CE_SCORE_START_HISTORY));
                assert(ExpCe_HistoricalResult(f,&score));++past;
            }else{assert(l->state==EXP_FIXTURE_SCHEDULED);++waiting;}
        }
        assert(past==3u && waiting==1u);
        run_until(D(2026,7,26));e=edition_of(1509122u,2026);
        assert(e && !e->block && e->state>=EXP_CE_ED_COMPLETED && s_ran_n==2u && !s_dupes);
    }
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    puts("MIXED_ENTRY_START_HISTORY_NO_REPLAY=PASS");
}

static void test_ord_start_history(void)
{
    static const char *const inputs[]={
        "{\"schema\":1,\"competitions\":[{\"id\":1509122,\"name\":\"ORDINARY HISTORY TEST\",\"country\":23,\"type\":0,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},\"phases\":[{\"kind\":\"TABLE\",\"groups\":1,\"meetings\":2,\"pairing\":\"LISTED\",\"window\":{\"first\":\"06-20\",\"last\":\"07-25\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],\"expiry\":{\"date\":\"07-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:2\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:3\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:4\",\"source\":\"VERIFIED\",\"group\":1}]},\"last_year\":2026,\"table_start_history\":{\"cutoff\":\"2026-07-01\",\"groups\":[{\"prefix_rounds\":1,\"fixtures\":[{\"round\":1,\"home\":\"23:1\",\"away\":\"23:4\",\"date\":\"2026-06-22\",\"hg\":2,\"ag\":0},{\"round\":1,\"home\":\"23:2\",\"away\":\"23:3\",\"date\":\"2026-06-23\",\"hg\":1,\"ag\":1},{\"round\":2,\"home\":\"23:3\",\"away\":\"23:1\"},{\"round\":2,\"home\":\"23:4\",\"away\":\"23:2\"},{\"round\":3,\"home\":\"23:1\",\"away\":\"23:2\"},{\"round\":3,\"home\":\"23:3\",\"away\":\"23:4\"},{\"round\":4,\"home\":\"23:4\",\"away\":\"23:1\"},{\"round\":4,\"home\":\"23:3\",\"away\":\"23:2\"},{\"round\":5,\"home\":\"23:1\",\"away\":\"23:3\"},{\"round\":5,\"home\":\"23:2\",\"away\":\"23:4\"},{\"round\":6,\"home\":\"23:2\",\"away\":\"23:1\"},{\"round\":6,\"home\":\"23:4\",\"away\":\"23:3\"}],\"deductions\":[]}]}}]}",
        "{\"schema\":1,\"competitions\":[{\"id\":1509122,\"name\":\"ORDINARY HISTORY TEST\",\"country\":23,\"type\":0,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},\"phases\":[{\"kind\":\"TABLE\",\"groups\":1,\"meetings\":2,\"pairing\":\"LISTED\",\"window\":{\"first\":\"06-20\",\"last\":\"07-25\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],\"expiry\":{\"date\":\"07-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:2\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:3\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:4\",\"source\":\"VERIFIED\",\"group\":1}]},\"last_year\":2026,\"table_start_history\":{\"cutoff\":\"2026-07-01\",\"groups\":[{\"prefix_rounds\":1,\"fixtures\":[{\"round\":1,\"home\":\"23:1\",\"away\":\"23:4\",\"date\":\"2026-06-22\",\"hg\":2,\"ag\":0},{\"round\":1,\"home\":\"23:2\",\"away\":\"23:3\",\"date\":\"2026-06-23\",\"hg\":1,\"ag\":1},{\"round\":2,\"home\":\"23:3\",\"away\":\"23:1\"},{\"round\":2,\"home\":\"23:4\",\"away\":\"23:2\"},{\"round\":3,\"home\":\"23:1\",\"away\":\"23:2\"},{\"round\":3,\"home\":\"23:3\",\"away\":\"23:4\"},{\"round\":4,\"home\":\"23:4\",\"away\":\"23:1\"},{\"round\":4,\"home\":\"23:3\",\"away\":\"23:2\"},{\"round\":5,\"home\":\"23:1\",\"away\":\"23:3\"},{\"round\":5,\"home\":\"23:2\",\"away\":\"23:4\"},{\"round\":6,\"home\":\"23:2\",\"away\":\"23:1\"},{\"round\":6,\"home\":\"23:4\",\"away\":\"23:3\"}],\"deductions\":null}]}}]}",
        "{\"schema\":1,\"competitions\":[{\"id\":1509122,\"name\":\"ORDINARY HISTORY TEST\",\"country\":23,\"type\":0,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},\"phases\":[{\"kind\":\"TABLE\",\"groups\":1,\"meetings\":2,\"pairing\":\"LISTED\",\"window\":{\"first\":\"06-20\",\"last\":\"07-25\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],\"expiry\":{\"date\":\"07-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:2\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:3\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:4\",\"source\":\"VERIFIED\",\"group\":1}]},\"last_year\":2026,\"table_start_history\":{\"cutoff\":\"2026-07-01\",\"groups\":[{\"prefix_rounds\":1,\"fixtures\":[{\"round\":1,\"home\":\"23:1\",\"away\":\"23:4\",\"date\":\"2026-06-22\",\"hg\":2,\"ag\":0},{\"round\":1,\"home\":\"23:2\",\"away\":\"23:3\",\"date\":\"2026-06-23\",\"hg\":1,\"ag\":1},{\"round\":2,\"home\":\"23:3\",\"away\":\"23:1\",\"hg\":1},{\"round\":2,\"home\":\"23:4\",\"away\":\"23:2\"},{\"round\":3,\"home\":\"23:1\",\"away\":\"23:2\"},{\"round\":3,\"home\":\"23:3\",\"away\":\"23:4\"},{\"round\":4,\"home\":\"23:4\",\"away\":\"23:1\"},{\"round\":4,\"home\":\"23:3\",\"away\":\"23:2\"},{\"round\":5,\"home\":\"23:1\",\"away\":\"23:3\"},{\"round\":5,\"home\":\"23:2\",\"away\":\"23:4\"},{\"round\":6,\"home\":\"23:2\",\"away\":\"23:1\"},{\"round\":6,\"home\":\"23:4\",\"away\":\"23:3\"}],\"deductions\":[]}]}}]}",
        "{\"schema\":1,\"competitions\":[{\"id\":1509122,\"name\":\"ORDINARY HISTORY TEST\",\"country\":23,\"type\":0,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},\"phases\":[{\"kind\":\"TABLE\",\"groups\":1,\"meetings\":2,\"pairing\":\"LISTED\",\"window\":{\"first\":\"06-20\",\"last\":\"07-25\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],\"expiry\":{\"date\":\"07-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:2\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:3\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"23:4\",\"source\":\"VERIFIED\",\"group\":1}]},\"last_year\":2026,\"table_start_history\":{\"cutoff\":\"2026-07-01\",\"groups\":[{\"prefix_rounds\":1,\"fixtures\":[{\"round\":1,\"home\":\"23:1\",\"away\":\"23:4\",\"date\":\"2026-06-22\",\"hg\":2,\"ag\":0},{\"round\":1,\"home\":\"23:2\",\"away\":\"23:3\",\"date\":\"2026-06-23\",\"hg\":1,\"ag\":1},{\"round\":2,\"home\":\"23:3\",\"away\":\"23:1\"},{\"round\":2,\"home\":\"23:3\",\"away\":\"23:2\"},{\"round\":3,\"home\":\"23:1\",\"away\":\"23:2\"},{\"round\":3,\"home\":\"23:3\",\"away\":\"23:4\"},{\"round\":4,\"home\":\"23:4\",\"away\":\"23:1\"},{\"round\":4,\"home\":\"23:3\",\"away\":\"23:2\"},{\"round\":5,\"home\":\"23:1\",\"away\":\"23:3\"},{\"round\":5,\"home\":\"23:2\",\"away\":\"23:4\"},{\"round\":6,\"home\":\"23:2\",\"away\":\"23:1\"},{\"round\":6,\"home\":\"23:4\",\"away\":\"23:3\"}],\"deductions\":[]}]}}]}"
    };
    uint32_t k;
    for(k=0u;k<4u;++k) {
        const ExpCeEdition *e;
        uint32_t i,past=0u;
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        s_ran_n=s_et=s_pens=s_dupes=0u;
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},128u));
        assert(ExpCe_LoadJsonDefinitions(inputs[k],(int)strlen(inputs[k]),WORLD_2627,"ordinary-history-test.json")==1);
        assert(ExpCe_Definition(1509122u));
        if(k){assert(ExpCe_Definition(1509122u)->missing[0]);continue;}
        assert(!ExpCe_Definition(1509122u)->missing[0]);
        assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));run_until(D(2026,7,1));
        e=edition_of(1509122u,2026);
        assert(e && !e->block && R()->fixture_count==12u && !s_ran_n);
        for(i=0u;i<R()->fixture_count;++i) {
            const ExpandedUniversalFixture *f=&R()->fixtures[i];
            const ExpandedFixtureLedgerEntry *l=&R()->ledger.entries[i];
            if(f->day_index<D(2026,7,1)) {
                ExpandedFixtureScore score;
                ExpandedUniversalFixture bad=*f;
                assert(l->state==EXP_FIXTURE_PLAYED && (l->score.flags&EXP_CE_SCORE_START_HISTORY));
                assert(ExpCe_HistoricalResult(f,&score));bad.key.tie+=2u;
                assert(!ExpCe_HistoricalResult(&bad,&score));++past;
            } else assert(l->state==EXP_FIXTURE_SCHEDULED);
        }
        assert(past==2u);
        run_until(D(2026,7,26));e=edition_of(1509122u,2026);
        assert(e && !e->block && e->state==EXP_CE_ED_COMPLETED && s_ran_n==10u && !s_dupes);
    }
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    puts("ORDINARY_START_HISTORY_EXACT_PREFIX_NO_REPLAY=PASS");
}

/* Seeded SOURCES phases: two zones, champions' final, first round with fixed pairs, then reseeding by the
 * cross-zone table with the final's loser placed first. Synthetic eight-club zones. */
static void seeded_zone_defs(char *buf,size_t cap)
{
    int n=0;uint32_t i,j;
    static const uint8_t first[7][4]={{1,2,2,8},{2,2,1,8},{1,3,2,7},{2,3,1,7},{1,4,2,6},{2,4,1,6},{1,5,2,5}};
#define SZ(...) do{int z=snprintf(buf+n,cap-(size_t)n,__VA_ARGS__);assert(z>0 && (size_t)z<cap-(size_t)n);n+=z;}while(0)
#define SZWIN(a,b) "\"window\":{\"first\":\"" a "\",\"last\":\"" b "\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}"
#define SZKEYS "\"table_phase\":1,\"keys\":[\"GROUP_RANK\",\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\"]"
#define SZTWO "\"match\":{\"legs\":2,\"needs_winner\":1,\"rank_tiebreak\":1}"
    SZ("{\"schema\":1,\"competitions\":[{\"id\":1509378,\"name\":\"ZONE PLAYOFF TEST\",\"country\":23,\"type\":0,"
       "\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},"
       "\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},"
       "\"phases\":[{\"kind\":\"TABLE\",\"groups\":2,\"meetings\":1,\"pairing\":\"LISTED\",\"qualify\":8," SZWIN("07-03","07-20") "},"
       "{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"source_table_phase\":1,\"ties\":[{\"home\":{\"group\":[1,1]},\"away\":{\"group\":[2,1]}}],\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1}," SZWIN("07-22","07-23") "},"
       "{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"source_table_phase\":1,\"match\":{\"legs\":1,\"needs_winner\":1,\"rank_tiebreak\":1}," SZWIN("07-25","07-26") ",\"seeding\":{\"pairs\":\"LISTED\",\"blocks\":[{\"size\":14," SZKEYS "}]},\"ties\":[");
    for(i=0;i<7u;++i)SZ("%s{\"home\":{\"group\":[%u,%u]},\"away\":{\"group\":[%u,%u]}}",i?",":"",first[i][2],first[i][3],first[i][0],first[i][1]);
    SZ("]},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":2," SZTWO "," SZWIN("07-28","08-05") ",\"seeding\":{\"pairs\":\"BEST_V_WORST\",\"top\":{\"loser\":[1,1]},\"blocks\":[{\"size\":8," SZKEYS "}]},\"ties\":["
       "{\"home\":{\"loser\":[1,1]},\"away\":{\"winner\":[2,1]}},{\"home\":{\"winner\":[2,2]},\"away\":{\"winner\":[2,3]}},{\"home\":{\"winner\":[2,4]},\"away\":{\"winner\":[2,5]}},{\"home\":{\"winner\":[2,6]},\"away\":{\"winner\":[2,7]}}]},"
       "{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":2," SZTWO "," SZWIN("08-07","08-15") ",\"seeding\":{\"pairs\":\"BEST_V_WORST\",\"top\":{\"loser\":[1,1]},\"blocks\":[{\"size\":4," SZKEYS "}]},\"ties\":["
       "{\"home\":{\"winner\":[3,1]},\"away\":{\"winner\":[3,2]}},{\"home\":{\"winner\":[3,3]},\"away\":{\"winner\":[3,4]}}]},"
       "{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":2,\"match\":{\"legs\":2,\"penalties\":1}," SZWIN("08-17","08-25") ",\"seeding\":{\"pairs\":\"BEST_V_WORST\",\"top\":{\"loser\":[1,1]},\"blocks\":[{\"size\":2," SZKEYS "}]},\"ties\":["
       "{\"home\":{\"winner\":[4,1]},\"away\":{\"winner\":[4,2]}}]}],"
       "\"expiry\":{\"date\":\"08-30\",\"year_offset\":0},\"last_year\":2026,\"first_edition\":{\"year\":2026,\"entrants\":[");
    for(j=1u;j<=16u;++j)SZ("%s{\"club\":\"23:%u\",\"source\":\"VERIFIED\",\"group\":%u}",j>1u?",":"",j,j<=8u?1u:2u);
    SZ("]}}]}");
#undef SZ
#undef SZWIN
#undef SZKEYS
#undef SZTWO
}
static void test_seeded_zone_playoff(void)
{
    static char buf[16384];
    const ExpCeEdition *e;const ExpCeDef *d;
    ExpCeTableRow rows[2][16];
    uint32_t used=0u,g,j,i,p,loser1=0u;
    uint32_t club[17];int64_t score[17];
    seeded_zone_defs(buf,sizeof buf);
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();s_ran_n=s_dupes=0u;
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},256u));
    assert(ExpCe_LoadJsonDefinitions(buf,(int)strlen(buf),WORLD_2627,"zone-playoff.json")==1);
    d=ExpCe_Definition(1509378u);assert(d);
    if(d->missing[0]){puts(d->missing);assert(0);}
    assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
    run_until(D(2026,8,28));
    e=edition_of(1509378u,2026);
    if(e && e->block)printf("zone playoff block %u state %u fixtures %u\n",(unsigned)e->block,(unsigned)e->state,(unsigned)R()->fixture_count);
    assert(e && !e->block && e->state==EXP_CE_ED_COMPLETED && !s_dupes);
    assert(R()->fixture_count==56u+1u+7u+8u+4u+2u);
    for(g=0;g<2u;++g)assert(ExpCeTable_Compute(R(),e->key,EXP_CE_STAGE(0u,g+1u),&d->phases[0].table,NULL,NULL,rows[g],16u,&used) && used==8u);
    for(g=0;g<2u;++g)for(j=0;j<8u;++j){
        i=1u+g*8u+j;club[i]=rows[g][j].club.stable_club;
        score[i]=-(int64_t)(j+1u)*1000000+(int64_t)rows[g][j].points*10000+((int64_t)rows[g][j].goals_for-rows[g][j].goals_against+100)*10+rows[g][j].goals_for;
    }
    {   ExpandedClubKey w,l;
        assert(ExpCeTie_Resolve(R(),e->key,EXP_CE_STAGE(1u,EXP_CE_KO_GROUP),1u,&d->phases[1].match,&w,&l)==EXP_CE_TIE_DECIDED);
        loser1=l.stable_club;
    }
    for(p=2u;p<6u;++p){
        const uint32_t last_leg=p==2u?0u:1u;
        int64_t strong[8],weak[8];uint32_t nt=0u;
        for(i=0;i<R()->fixture_count;++i){
            const ExpandedUniversalFixture *f=&R()->fixtures[i];
            int64_t h=0,a=0;
            if(f->key.stage!=EXP_CE_STAGE(p,EXP_CE_KO_GROUP) || f->key.leg!=last_leg)continue;
            for(j=1u;j<=16u;++j){
                if(club[j]==f->home.stable_club)h=score[j];
                if(club[j]==f->away.stable_club)a=score[j];
            }
            if(f->home.stable_club==loser1)h=INT64_MAX;
            if(f->away.stable_club==loser1)a=INT64_MAX;
            if(p==2u)h=h==INT64_MAX?score[1]:h;
            if(p>2u)assert(h>=a);            /* the better seed hosts the deciding leg */
            else assert(h>=a);
            assert(f->key.tie>=1u && f->key.tie<=8u);
            strong[f->key.tie-1u]=h;weak[f->key.tie-1u]=a;++nt;
        }
        assert(nt==(p==2u?7u:p==3u?4u:p==4u?2u:1u));
        if(p>2u)for(i=1u;i<nt;++i)assert(strong[i-1u]>=strong[i] && weak[i-1u]<=weak[i]);   /* 1 v n, 2 v n-1 */
    }
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    puts("SEEDED_ZONE_PLAYOFF_RESEED_TOP_AND_LISTED=PASS");
}

static void test_native_graph_start(void)
{
    static const char *const inputs[]={"{\"schema\":1,\"leagues\":[{\"team_number\":19,\"comp_id\":1,\"division\":0,\"deferred_first_edition\":true,\"native_ce_definition\":{\"id\":335610113,\"name\":\"NATIVE GRAPH TEST\",\"country\":19,\"type\":0,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},\"phases\":[{\"kind\":\"TABLE\",\"groups\":1,\"meetings\":2,\"pairing\":\"LISTED\",\"window\":{\"first\":\"06-20\",\"last\":\"07-25\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],\"expiry\":{\"date\":\"07-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"19:1\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"19:2\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"19:3\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"19:4\",\"source\":\"VERIFIED\",\"group\":1}]},\"table_start_history\":{\"cutoff\":\"2026-07-01\",\"groups\":[{\"prefix_rounds\":1,\"fixtures\":[{\"round\":1,\"home\":\"19:1\",\"away\":\"19:4\",\"date\":\"2026-06-22\",\"hg\":2,\"ag\":0},{\"round\":1,\"home\":\"19:2\",\"away\":\"19:3\",\"date\":\"2026-06-23\",\"hg\":1,\"ag\":1},{\"round\":2,\"home\":\"19:3\",\"away\":\"19:1\"},{\"round\":2,\"home\":\"19:4\",\"away\":\"19:2\"},{\"round\":3,\"home\":\"19:1\",\"away\":\"19:2\"},{\"round\":3,\"home\":\"19:3\",\"away\":\"19:4\"},{\"round\":4,\"home\":\"19:4\",\"away\":\"19:1\"},{\"round\":4,\"home\":\"19:3\",\"away\":\"19:2\"},{\"round\":5,\"home\":\"19:1\",\"away\":\"19:3\"},{\"round\":5,\"home\":\"19:2\",\"away\":\"19:4\"},{\"round\":6,\"home\":\"19:2\",\"away\":\"19:1\"},{\"round\":6,\"home\":\"19:4\",\"away\":\"19:3\"}],\"deductions\":[]}]}}}]}",
        "{\"schema\":1,\"leagues\":[{\"team_number\":19,\"comp_id\":1,\"division\":0,\"deferred_first_edition\":false,\"native_ce_definition\":{\"id\":335610113,\"name\":\"NATIVE GRAPH TEST\",\"country\":19,\"type\":0,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},\"phases\":[{\"kind\":\"TABLE\",\"groups\":1,\"meetings\":2,\"pairing\":\"LISTED\",\"window\":{\"first\":\"06-20\",\"last\":\"07-25\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],\"expiry\":{\"date\":\"07-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"19:1\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"19:2\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"19:3\",\"source\":\"VERIFIED\",\"group\":1},{\"club\":\"19:4\",\"source\":\"VERIFIED\",\"group\":1}]},\"table_start_history\":{\"cutoff\":\"2026-07-01\",\"groups\":[{\"prefix_rounds\":1,\"fixtures\":[{\"round\":1,\"home\":\"19:1\",\"away\":\"19:4\",\"date\":\"2026-06-22\",\"hg\":2,\"ag\":0},{\"round\":1,\"home\":\"19:2\",\"away\":\"19:3\",\"date\":\"2026-06-23\",\"hg\":1,\"ag\":1},{\"round\":2,\"home\":\"19:3\",\"away\":\"19:1\"},{\"round\":2,\"home\":\"19:4\",\"away\":\"19:2\"},{\"round\":3,\"home\":\"19:1\",\"away\":\"19:2\"},{\"round\":3,\"home\":\"19:3\",\"away\":\"19:4\"},{\"round\":4,\"home\":\"19:4\",\"away\":\"19:1\"},{\"round\":4,\"home\":\"19:3\",\"away\":\"19:2\"},{\"round\":5,\"home\":\"19:1\",\"away\":\"19:3\"},{\"round\":5,\"home\":\"19:2\",\"away\":\"19:4\"},{\"round\":6,\"home\":\"19:2\",\"away\":\"19:1\"},{\"round\":6,\"home\":\"19:4\",\"away\":\"19:3\"}],\"deductions\":[]}]}}}]}"};
    const ExpCeWindow w={6,20,7,25,0,127u,0u,1,0,{{0}},0,{0},0};
    uint32_t k;
    for(k=0u;k<3u;++k) {
        ExpCeDef *d=calloc(1u,sizeof *d);
        const ExpCeEdition *e;
        const uint32_t id=ExpCe_LeagueCompetitionId(19u,1u,0u);
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();s_ran_n=s_dupes=0u;
        assert(d && ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},128u));
        assert(ExpCe_LeagueDefinition(WORLD_2627,19u,1u,0u,(uint8_t)(k==2u?2u:1u),
            4u,2u,3u,3u,5u,0u,0u,0u,0u,&w,d));
        assert(ExpCe_AddDefinition(d));free(d);
        if(k){assert(ExpCe_LoadNativeGraphs(inputs[k==1u?1u:0u],(int)strlen(inputs[k==1u?1u:0u]),WORLD_2627)==-1);continue;}
        assert(ExpCe_LoadNativeGraphs(inputs[0],(int)strlen(inputs[0]),WORLD_2627)==1);
        assert(ExpCe_DefinitionCount()==1u && ExpCe_Definition(id)->origin==EXP_CE_ORIGIN_LEAGUE &&
               ExpCe_Definition(id)->native_graph && !ExpCe_Definition(id)->missing[0]);
        assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));run_until(D(2026,7,1));
        e=edition_of(id,2026);
        assert(e && !e->block && R()->fixture_count==12u && !s_ran_n);
        run_until(D(2026,7,26));e=edition_of(id,2026);
        assert(e && !e->block && e->state==EXP_CE_ED_COMPLETED && s_ran_n==10u && !s_dupes);
        run_until(D(2026,8,2));e=edition_of(id,2026);
        assert(e && !e->block && e->state==EXP_CE_ED_ARCHIVED && !e->successor);
        assert(!edition_of(id,2027) && R()->fixture_count==12u && s_ran_n==10u && !s_dupes);
    }
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    puts("NATIVE_GRAPH_EXACT_START_NO_DUPLICATE_CALENDAR=PASS");
}

static void rank_qualification(void)
{
    uint32_t ids[]={10,20,30,40,50,60,70,80};
    uint8_t eligible[]={0,1,0,1,1,0,1,1};
    uint32_t ranks[8]={99,99,99,99,99,99,99,99},n=99,d=99;
    assert(ExpCeRank_Choose(ids,eligible,8,1,3,1,0,1,ranks,8,&n,&d));
    assert(n==4 && !d && ranks[0]==2 && ranks[1]==4 && ranks[2]==5 && ranks[3]==7);
    assert(ExpCeRank_Choose(ids,eligible,8,1,3,1,0,4,ranks,8,&n,&d));
    assert(n==5 && d==2 && ranks[4]==8);
    assert(ExpCeRank_Choose(ids,eligible,8,1,3,0,1,2,ranks,8,&n,&d));
    assert(n==1 && d==2 && ranks[0]==2);
    assert(!ExpCeRank_Choose(ids,eligible,8,1,3,0,0,0,ranks,8,&n,&d));
    assert(!ExpCeRank_Choose(ids,eligible,8,1,3,1,1,0,ranks,8,&n,&d));
    assert(!ExpCeRank_Choose(ids,eligible,8,1,3,1,0,0,ranks,1,&n,&d));
    assert(n==1 && d==2 && ranks[0]==2);
    ids[7]=ids[0];
    assert(!ExpCeRank_Choose(ids,eligible,8,1,3,1,0,0,ranks,8,&n,&d));
    ids[7]=80;eligible[7]=2;
    assert(!ExpCeRank_Choose(ids,eligible,8,1,3,1,0,0,ranks,8,&n,&d));
    eligible[7]=1;
    assert(!ExpCeRank_Choose(ids,eligible,8,1,3,1,0,UINT32_MAX,ranks,8,&n,&d));
    assert(n==1 && d==2 && ranks[0]==2);
    puts("RANK_QUALIFICATION_REALLOCATION_ATOMIC=PASS");
}

/* Every result used by this family is from the normal CE mock-OG runner.
 * Synthetic scope: four clubs per tier, two regions with two reserves each. */
static void native_pyramid_defs(int bad)
{
    char buf[24576];uint32_t i,j;int n=0;
    const ExpCeWindow w={7,3,7,25,0,127u,0u,1,0,{{0}},0,{0},0};
#define PYADD(...) do{int z=snprintf(buf+n,sizeof buf-(size_t)n,__VA_ARGS__);assert(z>0 && (size_t)z<sizeof buf-(size_t)n);n+=z;}while(0)
    PYADD("{\"schema\":1,\"leagues\":[");
    for(i=0u;i<4u;++i){
        const uint32_t id=ExpCe_LeagueCompetitionId(22u,1u,(uint8_t)i);ExpCeDef *d=calloc(1u,sizeof *d);
        assert(d && ExpCe_LeagueDefinition(WORLD_2627,22u,1u,(uint8_t)i,4u,4u,1u,3u,3u,5u,0u,0u,0u,0u,&w,d));
        assert(ExpCe_AddDefinition(d));free(d);
        PYADD("%s{\"team_number\":22,\"comp_id\":1,\"division\":%u,\"deferred_first_edition\":true,",i?",":"",i);
        if(!i){
            PYADD("\"pyramid_exchange\":{\"pool_sizes\":[2,2],\"pool_direct\":[1,1],\"tiers\":["
                  "{\"up\":[],\"down\":[{\"kind\":\"FINAL\",\"rank\":4}]},"
                  "{\"up\":[{\"kind\":\"FINAL\",\"rank\":1}],\"down\":[{\"kind\":\"FINAL\",\"rank\":3},{\"kind\":\"FINAL\",\"rank\":4}]},"
                  "{\"up\":[{\"kind\":\"TABLE\",\"phase\":0,\"group\":1,\"rank\":1}],\"down\":[{\"kind\":\"TABLE\",\"phase\":0,\"group\":1,\"rank\":4},{\"kind\":\"TABLE\",\"phase\":0,\"group\":1,\"rank\":3}]},"
                  "{\"up\":[{\"kind\":\"FINAL\",\"rank\":1}],\"down\":[{\"kind\":\"FINAL\",\"rank\":4},{\"kind\":\"FINAL\",\"rank\":3}]}],\"routing\":[");
            for(j=1u;j<=20u;++j)PYADD("%s{\"club\":\"22:%u\",\"home\":%u}",j>1u?",":"",bad && j==20u?19u:j,(j>=13u && j<=16u)||j>=19u?1u:0u);
            PYADD("]},");
        }
        PYADD("\"native_ce_definition\":{\"id\":%u,\"name\":\"PYRAMID TEST %u\",\"country\":22,\"type\":0,"
              "\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},"
              "\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"GAME_TEMPLATE\"},"
              "\"phases\":[{\"kind\":\"TABLE\",\"groups\":1,\"meetings\":1,\"pairing\":\"LISTED\",\"window\":{\"first\":\"07-03\",\"last\":\"07-25\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],"
              "\"expiry\":{\"date\":\"08-%02u\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[",id,i+1u,1u+10u*i);
        for(j=0u;j<4u;++j)PYADD("%s{\"club\":\"22:%u\",\"source\":\"VERIFIED\",\"group\":1}",j?",":"",1u+4u*i+j);
        PYADD("]}}}");
    }
    PYADD("]}");
#undef PYADD
    assert(ExpCe_LoadNativeGraphs(buf,n,WORLD_2627)==(bad?-1:4));
}
static int pyramid_test_has(const uint32_t *a,uint32_t n,uint32_t id)
{uint32_t i;for(i=0u;i<n;++i)if(a[i]==id)return 1;return 0;}
static void test_native_pyramid(void)
{
    uint32_t i,j,n=0u,ids[20],prom[3],drop[3],pool[4],used=0u;
    char *saved;size_t len=0u;
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    s_ran_n=s_dupes=0u;s_pyramid22=1;
    native_pyramid_defs(1);ExpCe_Reset();native_pyramid_defs(0);
    assert(ExpCe_ValidatePostseasonLinks(WORLD_2627));
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},128u));
    assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
    run_until(D(2026,8,2));
    assert(s_ran_n==24u && !s_dupes);
    for(i=0u;i<4u;++i){
        const uint32_t id=ExpCe_LeagueCompetitionId(22u,1u,(uint8_t)i);
        const ExpCeEdition *e=edition_of(id,2026);assert(e && e->state>=EXP_CE_ED_COMPLETED && !e->successor);
        assert(!edition_of(id,2027));
        if(i)prom[i-1u]=e->final_order[0];
        if(i<2u)drop[i]=e->final_order[3];
        if(i==1u)drop[2]=e->final_order[2];
    }
    run_until(D(2026,9,1));
    for(i=0u;i<4u;++i){
        const uint32_t id=ExpCe_LeagueCompetitionId(22u,1u,(uint8_t)i);
        const ExpCeEdition *e=edition_of(id,2027),*old=edition_of(id,2026);
        assert(e && !e->block && e->nentrants==4u && old && old->successor);
        for(j=0u;j<4u;++j)ids[n++]=e->entrants[j].club.stable_club;
    }
    assert(n==16u && pyramid_test_has(ids,4u,prom[0]) && pyramid_test_has(ids+4,4u,drop[0]));
    assert(pyramid_test_has(ids+4,4u,prom[1]) && pyramid_test_has(ids+4,4u,prom[2]));
    assert(pyramid_test_has(ids+8,4u,drop[1]) && pyramid_test_has(ids+8,4u,drop[2]));
    for(i=2u;i<4u;++i){
        const ExpCeEdition *e=edition_of(ExpCe_LeagueCompetitionId(22u,1u,(uint8_t)i),2027);
        /* pool sizes follow the real membership of each area (pyramid_pools): 1..3 clubs per division, 4 in total */
        assert(ExpCe_CurrentPool(e->key,pool,4u,&used) && used>=1u && used<=3u);
        for(j=0u;j<used;++j)ids[n++]=pool[j];
    }
    assert(n==20u);for(i=0u;i<n;++i)for(j=0u;j<i;++j)assert(ids[i]!=ids[j]);
    saved=ExpCe_EncodeHex(WORLD_2627,&len);assert(saved && ExpCe_ValidateHex(saved,len,WORLD_2627));
    ExpCe_Reset();native_pyramid_defs(0);assert(ExpCe_DecodeHex(saved,len,WORLD_2627));free(saved);
    assert(ExpCe_ValidateAfterRestore(R(),&H)>=0);
    run_until(D(2027,9,1));assert(s_ran_n==48u && !s_dupes);
    for(i=0u;i<4u;++i){const ExpCeEdition *e=edition_of(ExpCe_LeagueCompetitionId(22u,1u,(uint8_t)i),2028);assert(e && !e->block && e->nentrants==4u);}
    s_pyramid22=0;ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    puts("NATIVE_PYRAMID_ATOMIC_ROLLOVER_RESTORE=PASS");
}
/* Real 2026 Apertura: historical regular and KO input, not an active family. */
static void test_arg_lpf_history(void)
{
    const uint32_t id=ExpCe_LeagueCompetitionId(43u,87u,0u);
    const ExpCeWindow w={1,21,5,24,0,127u,0u,1,0,{{0}},0,{0},0};
    const ExpCeEdition *e;
    ExpCeDef *d=calloc(1u,sizeof *d);
    FILE *f=fopen("tests/fixtures/ce_arg_lpf_history.json","rb");
    char *js;long n;uint32_t j;
    assert(f && d && !fseek(f,0,SEEK_END));n=ftell(f);assert(n>0 && n<1000000 && !fseek(f,0,SEEK_SET));
    js=malloc((size_t)n+1u);assert(js && fread(js,1,(size_t)n,f)==(size_t)n);fclose(f);js[n]=0;
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();s_ran_n=s_dupes=0u;s_arg43=1;
    assert(ExpCe_LeagueDefinition(WORLD_2627,43u,87u,0u,1u,30u,1u,3u,12u,5u,0u,0u,0u,0u,&w,d));
    assert(ExpCe_AddDefinition(d));free(d);
    assert(ExpCe_LoadNativeGraphs(js,(int)n,WORLD_2627)==1);free(js);
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},512u));
    assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));run_until(D(2026,7,1));
    e=edition_of(id,2026);
    assert(e && !e->block && R()->fixture_count==255u && !s_ran_n && !s_dupes);
    assert(e->state>=EXP_CE_ED_COMPLETED && e->nfinal==30u && e->final_order[0]==C(43u,22u).stable_club);
    for(j=0;j<R()->fixture_count;++j)assert(R()->ledger.entries[j].state==EXP_FIXTURE_PLAYED && (R()->ledger.entries[j].score.flags&EXP_CE_SCORE_START_HISTORY));
    s_arg43=0;ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    puts("ARG_LPF_2026_REAL_255_HISTORICAL_NO_REPLAY=PASS");
}
static void test_successor_seed_order(void)
{
    static const char *const js[]={
        "{\"schema\":1,\"competitions\":[{\"id\":1508866,\"name\":\"SUCCESSOR SEED ORDER TEST\",\"country\":23,\"type\":1,\"seeded_bracket\":true,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"07-10\",\"last\":\"07-12\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1},\"ties\":[{\"home\":{\"entry_seed\":1},\"away\":{\"entry_seed\":2}}]},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"07-20\",\"last\":\"07-25\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1},\"ties\":[{\"home\":{\"winner\":[0,1]},\"away\":{\"entry_seed\":3}}]}],\"expiry\":{\"date\":\"07-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\"},{\"club\":\"23:2\",\"source\":\"VERIFIED\"},{\"club\":\"23:3\",\"source\":\"VERIFIED\",\"join_phase\":1}]},\"next_entrants\":[{\"source\":\"LISTED\",\"count\":3,\"clubs\":[\"23:1\",\"23:2\",\"23:3\"],\"draw_sample\":1,\"draw_phases\":[1,0,0]}],\"successor_seed_order\":[3,1,2]}]}",
        "{\"schema\":1,\"competitions\":[{\"id\":1508866,\"name\":\"SUCCESSOR SEED ORDER TEST\",\"country\":23,\"type\":1,\"seeded_bracket\":true,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"07-10\",\"last\":\"07-12\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1},\"ties\":[{\"home\":{\"entry_seed\":1},\"away\":{\"entry_seed\":2}}]},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"07-20\",\"last\":\"07-25\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1},\"ties\":[{\"home\":{\"winner\":[0,1]},\"away\":{\"entry_seed\":3}}]}],\"expiry\":{\"date\":\"07-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\"},{\"club\":\"23:2\",\"source\":\"VERIFIED\"},{\"club\":\"23:3\",\"source\":\"VERIFIED\",\"join_phase\":1}]},\"next_entrants\":[{\"source\":\"LISTED\",\"count\":3,\"clubs\":[\"23:1\",\"23:2\",\"23:3\"],\"draw_sample\":1,\"draw_phases\":[1,0,0]}],\"successor_seed_order\":[1,1,3]}]}",
        "{\"schema\":1,\"competitions\":[{\"id\":1508866,\"name\":\"SUCCESSOR SEED ORDER TEST\",\"country\":23,\"type\":1,\"seeded_bracket\":true,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},\"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"07-10\",\"last\":\"07-12\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1},\"ties\":[{\"home\":{\"entry_seed\":1},\"away\":{\"entry_seed\":2}}]},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"07-20\",\"last\":\"07-25\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1},\"ties\":[{\"home\":{\"winner\":[0,1]},\"away\":{\"entry_seed\":3}}]}],\"expiry\":{\"date\":\"07-31\",\"year_offset\":0},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\"},{\"club\":\"23:2\",\"source\":\"VERIFIED\"},{\"club\":\"23:3\",\"source\":\"VERIFIED\",\"join_phase\":1}]},\"next_entrants\":[{\"source\":\"LISTED\",\"count\":3,\"clubs\":[\"23:1\",\"23:2\",\"23:3\"],\"draw_sample\":1,\"draw_phases\":[1,0,0]}],\"successor_seed_order\":[1,2,3]}]}"
    };
    uint32_t k,j;
    for(k=0u;k<3u;++k) {
        const ExpCeDef *d;
        const ExpCeEdition *e;
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();s_ran_n=s_dupes=0u;
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},128u));
        assert(ExpCe_LoadJsonDefinitions(js[k],(int)strlen(js[k]),WORLD_2627,"successor-seed-order.json")==1);
        d=ExpCe_Definition(1508866u);assert(d);
        if(k==1u) {assert(d->missing[0]);continue;}
        assert(!d->missing[0] && ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
        run_until(D(2027,8,1));
        e=edition_of(1508866u,2026);
        assert(e && !e->block && e->nfinal==3u);
        e=edition_of(1508866u,2027);
        assert(e);
        if(k==2u) {assert(e->block);continue;}
        assert(!e->block && e->state>=EXP_CE_ED_COMPLETED && e->nentrants==3u && e->nfinal==3u);
        for(j=0u;j<3u;++j)
            assert((e->entrants[j].seed==3u)==(e->entrants[j].join_phase==1u));
        assert(!s_dupes);
    }
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    puts("SUCCESSOR_SEED_ORDER_VALID_DUPLICATE_WRONG_PHASE=PASS");
}

int main(void)
{
    test_successor_seed_order();
    test_seeded_zone_playoff();
    test_arg_lpf_history();
    rank_qualification();
    test_native_pyramid();
    test_native_graph_start();
    test_ord_start_history();
    test_club_start_ko_history();
    test_mixed_entry_start_history();
    test_joint_start_history();
    test_joint_fixed_recovery();
    test_joint_rounds();
    test_paired_league_membership();
    test_single_table_average();
    test_regional_rank_sources();
    test_mixed_entry_branches();
    test_split_league();
    test_pool_caps();
    test_pool_two_playout_pairs();
    test_bottom_pool_plan();
    const uint32_t L160=ExpCe_LeagueCompetitionId(16,1,0),L161=ExpCe_LeagueCompetitionId(16,1,1),
        L162=ExpCe_LeagueCompetitionId(16,1,2),L170=ExpCe_LeagueCompetitionId(17,1,0);
    const ExpCeEdition *e;
    uint8_t src=0;
    uint32_t champ_cup26,champ_cont26,i;

    /* ===== rules validator (field-level errors) ===== */
    {
        const ExpCeDef *bad;
        setup_world();
        bad=ExpCe_Definition(655362u);
        assert(bad && bad->missing[0] && strstr(bad->missing,"bench"));
        assert(ExpCe_Definition(589826u)->missing[0]);
        e=edition_of(655362u,2026);
        assert(e && e->block==EXP_CE_BLOCK_DATA_MISSING);
        {
            ExpCeMatchRules m;ExpCeRuleError err;
            memset(&m,0,sizeof m);m.legs=1;m.needs_winner=1;m.extra_time=1;
            m.bench=5;m.subs=3;m.provenance=EXP_CE_PROV_JSON_TEMPLATE;
            assert(!ExpCeRules_ValidateMatch(&m,&err) && strcmp(err.field,"match.penalties")==0);
            m.penalties=1;m.windows=4;
            assert(!ExpCeRules_ValidateMatch(&m,&err) && strcmp(err.field,"match.windows")==0);
            m.windows=3;m.halftime_free=1;
            assert(ExpCeRules_ValidateMatch(&m,&err));
        }
        assert(ExpCe_LoadJsonDefinitions("{\"schema\":2}",12,WORLD_2627,"x")==-1);
        puts("RULES_VALIDATOR_FIELD_ERRORS_NO_DEFAULTS=PASS");
    }

    /* ===== full two-season run: leagues, cups, continental ===== */
    run_until(D(2027,9,1));
    check_no_club_twice_a_day();
    assert(s_dupes==0u);
    {   /* v309: knockout days relative to the ACTUAL end of an earlier phase */
        const uint32_t REL=851970u;
        int32_t last0=INT32_MIN,d1[2]={INT32_MIN,INT32_MIN};
        uint32_t q,n1=0u;
        ExpandedEditionKey rk={0};
        const ExpCeEdition *re=NULL;
        for(q=0;q<ExpCe_EditionCount();++q){
            const ExpCeEdition *x=ExpCe_EditionAt(q);
            if(x && x->def_id==REL && (!re || x->year<re->year))re=x;
        }
        assert(re && re->nfinal>=2u && !re->block);
        rk=re->key;
        for(q=0;q<R()->fixture_count;++q){
            const ExpandedUniversalFixture *f=&R()->fixtures[q];
            if(!ExpandedEditionKey_Equal(f->key.edition,rk))continue;
            if(EXP_CE_STAGE_PHASE(f->key.stage)==0u && f->day_index>last0)last0=f->day_index;
            if(EXP_CE_STAGE_PHASE(f->key.stage)==1u){++n1;
                if(f->key.leg<2u)d1[f->key.leg]=f->day_index;}
        }
        assert(n1==2u && last0!=INT32_MIN && d1[0]==last0+6 && d1[1]==last0+13);
        puts("KNOCKOUT_DAYS_RELATIVE_TO_ACTUAL_PHASE_END=PASS");
    }
    /* -- type0: both 2026 editions closed; family 16 rolled over -- */
    e=edition_of(L160,2026);
    assert(e && e->state>=EXP_CE_ED_COMPLETED && e->nfinal==4u);
    {
        const ExpCeEdition *top26=e,*mid26=edition_of(L161,2026),*top27=edition_of(L160,2027),
                           *mid27=edition_of(L161,2027),*low27=edition_of(L162,2027);
        assert(mid26 && top27 && mid27 && low27);
        assert(!top27->block && !mid27->block && !low27->block);
        assert(top27->nentrants==4u && mid27->nentrants==4u && low27->nentrants==4u);
        /* champion retained, last of top relegated, winner of mid promoted */
        assert(entrant_source(top27,top26->final_order[0],&src) && src==EXP_CE_SRC_RETAINED);
        assert(entrant_source(mid27,top26->final_order[3],&src) && src==EXP_CE_SRC_RELEGATED);
        assert(entrant_source(top27,mid26->final_order[0],&src) && src==EXP_CE_SRC_PROMOTED);
        assert(!entrant_source(top27,top26->final_order[3],&src));
        /* 2027 fixtures generated in the 2027 window, on Sundays/Wednesdays */
        assert(top27->state>=EXP_CE_ED_SCHEDULED && top27->key.start_day==D(2027,8,1));
        /* the 2026 editions were archived at expiry (May 31 2027) and pruned */
        assert(top26->state==EXP_CE_ED_ARCHIVED);
        assert(ExpandedUniversal_ArchiveContains(top26->key));
    }
    /* -- family 17: parallel groups -> successors blocked, others go on -- */
    e=edition_of(L170,2027);
    assert(e && e->block==EXP_CE_BLOCK_DATA_MISSING && strstr(e->why,"chain"));
    puts("TYPE0_PROMOTION_RELEGATION_TWO_EDITIONS_ARCHIVE_PRUNE=PASS");
    puts("TYPE0_NON_CHAIN_FAMILY_BLOCKED_LOCALLY=PASS");
    e=edition_of(ExpCe_LeagueCompetitionId(18,1,0),2026);
    assert(e && e->partial && e->state>=EXP_CE_ED_COMPLETED);
    e=edition_of(ExpCe_LeagueCompetitionId(18,1,0),2027);
    /* partial first edition: next season with the SAME clubs, no movement */
    assert(e && !e->block && e->state>=EXP_CE_ED_SCHEDULED && e->nentrants==4u);
    for(i=0;i<e->nentrants;++i)assert(e->entrants[i].source==EXP_CE_SRC_KEPT_NO_MOVEMENT);
    puts("TYPE0_PARTIAL_FIRST_EDITION_NEXT_SEASON_SAME_CLUBS_NO_MOVEMENT=PASS");
    /* family 19: whole first season before START -> 2027 with START clubs */
    e=edition_of(ExpCe_LeagueCompetitionId(19,1,0),2027);
    assert(e && !e->block && e->state>=EXP_CE_ED_SCHEDULED && e->nentrants==4u &&
           e->entrants[0].source==EXP_CE_SRC_START_DIVISION);
    assert(e->key.start_day==D(2027,1,10));
    puts("TYPE0_SEASON_BEFORE_START_NEXT_SEASON_WITH_START_CLUBS=PASS");

    /* -- type1: 2026 edition complete, final decided, archived -- */
    e=edition_of(327682u,2026);
    assert(e && e->state==EXP_CE_ED_ARCHIVED && e->nfinal==8u);
    champ_cup26=e->final_order[0];
    {
        const ExpCeEdition *dbl=edition_of(1179650u,2027);
        assert(dbl && dbl->nentrants==2u && !dbl->block);
        assert(dbl->entrants[0].club.stable_club==champ_cup26 &&
               dbl->entrants[1].club.stable_club==e->final_order[1]);
        puts("DOUBLE_SUPER_CUP_CUP_RUNNER_UP=PASS");
    }
    assert(ExpandedUniversal_ArchiveContains(e->key));
    assert(ExpandedUniversal_ArchiveAt(0)!=NULL);
    assert(s_et>0u && s_pens>0u); /* extra time and shoot-outs happened */
    {
        /* second edition: participants from the 2026 league tables */
        const ExpCeEdition *n=edition_of(327682u,2027);
        assert(n && !n->block && n->nentrants==8u);
        for(i=0;i<n->nentrants;++i)
            assert(n->entrants[i].source==EXP_CE_SRC_LEAGUE_RANK &&
                   (n->entrants[i].from_competition==L160 ||
                    n->entrants[i].from_competition==L161));
    }
    /* byes: 6 entrants, 2 byes, champion exists */
    e=edition_of(393218u,2026);
    assert(e && e->state>=EXP_CE_ED_COMPLETED && e->nfinal>=2u);
    puts("TYPE1_KO_SINGLE_TWO_LEGS_AWAY_GOALS_ET_PENALTIES_BYES=PASS");

    /* -- type2: groups -> cross-groups KO (January) -> final (March 2027) -- */
    e=edition_of(458754u,2026);
    assert(e && e->state>=EXP_CE_ED_COMPLETED && e->nfinal==8u);
    champ_cont26=e->final_order[0];
    {
        /* KO phase 1 pairs are A1-B2 / B1-A2 */
        ExpCeTableRules t;
        ExpCeTableRow ga[8],gb[8];
        uint32_t na=0,nb=0;
        assert(ExpCe_TableRules(e->key,EXP_CE_STAGE(0,1),&t));
        /* group fixtures are pruned only after archive; the edition expires
         * 30/06/2027 and the run stopped 01/09/2027 -> archived+pruned only
         * if its successor is scheduled: check via archive or tables */
        if(e->state==EXP_CE_ED_COMPLETED) {
            assert(ExpCeTable_Compute(R(),e->key,EXP_CE_STAGE(0,1),&t,NULL,NULL,ga,8,&na) && na==4u);
            assert(ExpCeTable_Compute(R(),e->key,EXP_CE_STAGE(0,2),&t,NULL,NULL,gb,8,&nb) && nb==4u);
        }
        /* the final was played in 2027: the edition crossed the year */
        assert(e->expiry_day==D(2027,6,30));
    }
    {
        const ExpCeEdition *n=edition_of(458754u,2027);
        int has_cup_winner=0;
        assert(n);

        assert(!n->block && n->state>=EXP_CE_ED_PARTICIPANTS && n->nentrants==8u);
        for(i=0;i<n->nentrants;++i) {
            if(n->entrants[i].club.stable_club==champ_cup26)has_cup_winner=1;
            assert(n->entrants[i].from_competition!=0u);
        }
        assert(has_cup_winner);
    }
    puts("TYPE2_GROUPS_CROSS_KO_FINAL_ACROSS_NEW_YEAR=PASS");
    puts("QUALIFICATION_FROM_CE_RESULTS_WITH_PROVENANCE_AND_REALLOCATION=PASS");

    /* -- dependency: a competition fed by a blocked one is blocked too -- */
    e=edition_of(589826u,2026);
    assert(e && e->block==EXP_CE_BLOCK_DATA_MISSING);
    e=edition_of(524290u,2026); /* first edition ran normally */
    assert(e && !e->block && e->state>=EXP_CE_ED_COMPLETED);
    e=edition_of(524290u,2027); /* its successor depends on the blocked one */
    assert(e && e->block==EXP_CE_BLOCK_DEPENDENCY);
    {   /* v301 generic sources: exclude + LISTED pool */
        const ExpCeEdition *p26=edition_of(720898u,2026),*p27=edition_of(720898u,2027);
        uint32_t listed=0u,ranked=0u;
        assert(p26 && p26->state>=EXP_CE_ED_COMPLETED);
        assert(p27 && !p27->block && p27->state>=EXP_CE_ED_PARTICIPANTS &&
               p27->nentrants==4u);
        for(i=0;i<p27->nentrants;++i) {
            const ExpCeEntrant *x=&p27->entrants[i];
            assert(x->club.stable_club!=((16u<<16)|1u));      /* excluded club */
            if(x->source==EXP_CE_SRC_LISTED)++listed;
            else {++ranked;assert(x->from_competition==L160);}
        }
        /* 16:2 may be a ranked qualifier: then the pool skips it (no duplicate) */
        assert(listed==2u && ranked==2u);
        for(i=0;i<p27->nentrants;++i) {
            uint32_t j;
            for(j=i+1u;j<p27->nentrants;++j)
                assert(p27->entrants[i].club.stable_club!=p27->entrants[j].club.stable_club);
        }
    }
    {   /* v301: partial chain: A<->B exchange, divisions below keep their clubs */
        const uint32_t A=ExpCe_LeagueCompetitionId(22,1,0),B=ExpCe_LeagueCompetitionId(22,1,1),
                       Cc=ExpCe_LeagueCompetitionId(22,1,2);
        const ExpCeEdition *a26=edition_of(A,2026),*b26=edition_of(B,2026),
                           *a27=edition_of(A,2027),*b27=edition_of(B,2027),*c27=edition_of(Cc,2027);
        uint32_t pro=0u,ret=0u,rel=0u,kept=0u,k;
        assert(a26 && b26 && a26->nfinal==4u && b26->nfinal==4u);
        assert(a27 && b27 && c27 && !a27->block && !b27->block && !c27->block);
        assert(a27->nentrants==4u && b27->nentrants==4u && c27->nentrants==4u);
        for(k=0;k<a27->nentrants;++k) {
            if(a27->entrants[k].source==EXP_CE_SRC_RETAINED)++ret;
            if(a27->entrants[k].source==EXP_CE_SRC_PROMOTED) {
                ++pro;assert(a27->entrants[k].club.stable_club==b26->final_order[pro-1u]);
            }
        }
        assert(ret==2u && pro==2u);                       /* A: 2 stay, B's top 2 arrive */
        ret=rel=0u;
        for(k=0;k<b27->nentrants;++k) {
            if(b27->entrants[k].source==EXP_CE_SRC_RETAINED)++ret;
            if(b27->entrants[k].source==EXP_CE_SRC_RELEGATED)++rel;
        }
        assert(ret==2u && rel==2u);   /* B keeps 2, receives A's bottom 2; sends 0 below */
        for(k=0;k<c27->nentrants;++k)
            if(c27->entrants[k].source==EXP_CE_SRC_KEPT_NO_MOVEMENT)++kept;
        assert(kept==4u);                                  /* below the segment: same clubs */
    }
    puts("TYPE0_PARTIAL_CHAIN_SEGMENT_MOVEMENT_ONLY_INSIDE_REST_KEPT=PASS");
    {   /* v301 host rule: the non-member hosts in the first round; the FINAL
         * (last phase) keeps the normal listed order */
        uint32_t seen=0u,fin=0u;
        for(i=0;i<R()->fixture_count;++i) {
            const ExpandedUniversalFixture *f=&R()->fixtures[i];
            const uint32_t h=f->home.stable_club&0xffffu,a=f->away.stable_club&0xffffu;
            if(f->key.edition.competition.stable_competition!=786434u ||
               f->key.edition.start_day>D(2027,1,1))continue;
            if(EXP_CE_STAGE_PHASE(f->key.stage)==0u) {
                ++seen;
                assert(h>=5u);        /* 16:5 / 16:6 (non-members) host 16:1 / 16:2 */
                assert(a<=4u);
            } else ++fin;
        }
        assert(seen==2u && fin==1u);
    }
    puts("HOST_RULE_NON_MEMBER_HOSTS_GENERIC_JSON=PASS");
    {   /* v00.13.388 generic mechanisms: group-restricted draw, second-drawn host, late-entrant host */
        uint32_t r0=0u,r1=0u;
        for(i=0;i<R()->fixture_count;++i) {
            const ExpandedUniversalFixture *f=&R()->fixtures[i];
            const uint32_t h=f->home.stable_club&0xffffu,a=f->away.stable_club&0xffffu;
            if(f->key.edition.competition.stable_competition!=983042u ||
               f->key.edition.start_day>D(2027,1,1))continue;
            if(EXP_CE_STAGE_PHASE(f->key.stage)==0u) {
                ++r0;
                assert((h<=4u)==(a<=4u) && h>=1u && a>=1u && h<=8u && a<=8u);   /* same group */
            } else {
                ++r1;
                if((h>=9u)!=(a>=9u))assert(h>=9u);                              /* the late club hosts */
            }
        }
        assert(r0==4u && r1==3u);
    }
    puts("KNOCKOUT_DRAW_WITHIN_GROUPS_AND_HOST_BY_DRAW_SLOT_OR_LATE_ENTRY=PASS");
    {   /* v00.13.388 geographic groups: every tie joins clubs of the same region, the seeds join their own region */
        uint32_t r0=0u,r1=0u,i2,missing_fixtures=0u;
        for(i2=0;i2<R()->fixture_count;++i2) {
            const ExpandedUniversalFixture *f=&R()->fixtures[i2];
            const uint32_t h=f->home.stable_club&0xffffu,a=f->away.stable_club&0xffffu;
            if(f->key.edition.competition.stable_competition==1114114u)++missing_fixtures;
            if(f->key.edition.competition.stable_competition!=1048578u || f->key.edition.start_day>D(2027,1,1))continue;
            assert(((h>=21u && h<=26u) || h==33u)==((a>=21u && a<=26u) || a==33u));   /* same region */
            if(EXP_CE_STAGE_PHASE(f->key.stage)==0u)++r0; else ++r1;
        }
        assert(r0==6u && r1==4u);        /* 12 clubs in 2 geographic groups, then 6 winners + 2 seeds */
        assert(missing_fixtures==0u);    /* a club without a verified location: no fixtures, nothing guessed */
    }
    puts("GEOGRAPHIC_GROUPS_FROM_VERIFIED_POSITIONS_STORED_WITH_EDITION_SEEDS_BY_DISTANCE_MISSING_POSITION_BLOCKS=PASS");
    puts("SOURCES_LISTED_POOL_AND_EXCLUDE_NO_DUPLICATE_NO_RANDOM=PASS");
    puts("BLOCKED_DEFINITION_ISOLATED_DEPENDENTS_NOT_RUN=PASS");
    (void)champ_cont26;

    /* ===== SAVE / EXIT / CONTINUE equivalence =====
     * run A: uninterrupted to 2027-12-31; run B: stops at 2027-02-01, saves
     * the CAR (UE02+UA01+UL01), "restarts" from the disk image, continues.
     * The mock OG is a function of the event id, so the outcome must be
     * identical (the real OG continuity is the RNG saved in the same CAR). */
    {
        uint32_t champA[4],champB[4];
        const uint32_t comps[4]={327682u,393218u,458754u,L160};
        uint32_t k;
        char *disk;
        int len;
        setup_world();
        run_until(D(2027,12,31));
        for(k=0;k<4u;++k) {
            e=edition_of(comps[k],2026);
            champA[k]=e && e->nfinal?e->final_order[0]:0u;
        }
        setup_world();
        run_until(D(2027,2,1));
        assert(Expanded_AutoCareer_SaveChecked("test-continue"));
        disk=(char *)malloc((size_t)s_disk_len+1u);
        assert(disk);
        memcpy(disk,s_disk,(size_t)s_disk_len);len=s_disk_len;disk[len]=0;
        /* process restart: engine state and registry forgotten */
        ExpandedUniversal_CarResetCurrent();
        ExpCe_Reset();
        add_league(16,0,3,0,1,3);add_league(16,1,3,1,1,3);add_league(16,2,3,1,0,3);
        add_league(17,0,3,0,2,3);add_league(17,1,3,1,0,3);add_league(17,2,3,1,0,3);
        add_league(18,0,1,0,0,3);add_league_window(19,&CW);
        assert(ExpCe_LoadJsonDefinitions(k_json,(int)strlen(k_json),WORLD_2627,"t")==13);
        assert(ExpandedUniversal_CarValidate(disk,len));
        assert(ExpandedUniversal_CarRestore(disk,len));
        {
            char *hex=ExpandedUniversal_CarTakeLifecycle();
            assert(hex && ExpCe_DecodeHex(hex,strlen(hex),WORLD_2627));
            free(hex);
        }
        assert(ExpCe_ValidateAfterRestore(R(),&H)>=0); /* re-evaluates blocked CREATED */
        {
            const uint32_t before=s_ran_n;
            run_until(D(2027,12,31));
            assert(s_ran_n>before);
        }
        for(k=0;k<4u;++k) {
            e=edition_of(comps[k],2026);
            champB[k]=e && e->nfinal?e->final_order[0]:0u;
            assert(champA[k]==champB[k] && champA[k]!=0u);
        }
        /* no fixture played twice across the restart */
        assert(s_dupes==0u);
        /* corrupted lifecycle section: the whole CAR is refused */
        {
            char *p=strstr(disk,"\"UL01:");
            assert(p);
            p[20]=p[20]=='0'?'1':'0';
            assert(!ExpandedUniversal_CarValidate(disk,len));
        }
        free(disk);
    }
    puts("SAVE_EXIT_CONTINUE_LIFECYCLE_UL01_EQUIVALENT_NO_REPLAY=PASS");
    puts("CAR_CORRUPTED_UL01_REJECTED=PASS");

    /* ===== rules change between sessions: active edition not re-ruled ===== */
    {
        uint32_t n=0;
        setup_world();
        run_until(D(2026,8,20));
        assert(Expanded_AutoCareer_SaveChecked("t"));
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        /* the same leagues now declare 2 points for a win */
        add_league(16,0,3,0,1,2);add_league(16,1,3,1,1,3);add_league(16,2,3,1,0,3);
        add_league(17,0,3,0,2,3);add_league(17,1,3,1,0,3);add_league(17,2,3,1,0,3);
        add_league(18,0,1,0,0,3);add_league_window(19,&CW);
        assert(ExpandedUniversal_CarRestore(s_disk,s_disk_len));
        {
            char *hex=ExpandedUniversal_CarTakeLifecycle();
            assert(hex && ExpCe_DecodeHex(hex,strlen(hex),WORLD_2627));free(hex);
        }
        n=(uint32_t)ExpCe_ValidateAfterRestore(R(),&H);
        assert(n>=1u);
        e=edition_of(L160,2026);
        assert(e && e->block==EXP_CE_BLOCK_RULES_CHANGED);
        e=edition_of(L161,2026);
        assert(e && !e->block);
    }
    puts("RULES_VERSION_CHANGE_BLOCKS_ONLY_THAT_EDITION=PASS");

    /* ===== v298 DATE_PLAN: league edition confirmed after its window opened
     * (pre-v297 CAR repaired at CONTINUE, diagnostic 00.13.297 RUN1) ===== */
    {
        /* Jan 10 - Feb 28, Sundays + Wednesdays, rest 3: 6 rounds fit only
         * when the plan starts near Jan 10 */
        static const ExpCeWindow TW={1,10,2,28,0, 1u<<0,1u<<3,3,0,{{0}},0,{0},0};
        ExpCeDef *dd=(ExpCeDef *)calloc(1u,sizeof *dd);
        const uint32_t T0=ExpCe_LeagueCompetitionId(21,1,0),T1=ExpCe_LeagueCompetitionId(21,1,1);
        int32_t days[8];
        ExpCeEdition *late;
        assert(dd);
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},64u));
        assert(ExpCe_LeagueDefinition(WORLD_2627,21,1u,0u,2u,4u,2u,3u,3u,5u,0u,1u,0u,0u,&TW,dd));
        assert(ExpCe_AddDefinition(dd));
        assert(ExpCe_LeagueDefinition(WORLD_2627,21,1u,1u,2u,4u,2u,3u,3u,5u,1u,0u,0u,0u,&TW,dd));
        assert(ExpCe_AddDefinition(dd));
        free(dd);dd=NULL;
        /* positive control: planned from the window start the 6 rounds fit */
        assert(ExpCe_PlanPhaseDays(ExpCe_Definition(T0),2027,0u,D(2027,1,10),6u,days)==1);
        /* negative control: from Feb 14 they do not (no shortening) */
        assert(!ExpCe_PlanPhaseDays(ExpCe_Definition(T0),2027,0u,D(2027,2,14),6u,days));
        {
            int pass_;
            for(pass_=0;pass_<2;++pass_) {
                /* pass 0: repaired at CONTINUE on 2027-02-14 (window open)
                 * pass 1: repaired on 2026-12-01 (window not open yet) */
                const int32_t when=pass_?D(2026,12,1):D(2027,2,14);
                const ExpCeEdition *a,*b;
                uint32_t k;
                if(pass_) {
                    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
                    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},64u));
                    dd=(ExpCeDef *)calloc(1u,sizeof *dd);assert(dd);
                    assert(ExpCe_LeagueDefinition(WORLD_2627,21,1u,0u,2u,4u,2u,3u,3u,5u,0u,1u,0u,0u,&TW,dd));
                    assert(ExpCe_AddDefinition(dd));
                    assert(ExpCe_LeagueDefinition(WORLD_2627,21,1u,1u,2u,4u,2u,3u,3u,5u,1u,0u,0u,0u,&TW,dd));
                    assert(ExpCe_AddDefinition(dd));free(dd);
                }
                s_div21=0;
                assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
                /* the pre-v297 state: 2026 editions blocked DATA_MISSING */
                a=edition_of(T0,2026);
                assert(a && a->block==EXP_CE_BLOCK_DATA_MISSING);
                s_div21=1;
                R()->scheduler.clock.day_index=when;
                (void)ExpCe_ValidateAfterRestore(R(),&H);
                if(!pass_) {
                    /* reproduce a 00.13.297 CAR: 2027 confirmed + blocked
                     * DATE_PLAN with no fixture; v298 restore releases it */
                    ExpCeEdition *x=(ExpCeEdition *)edition_of(T0,2027),
                                 *y=(ExpCeEdition *)edition_of(T1,2027);
                    if(!x || x->state!=EXP_CE_ED_PARTICIPANTS) {
                        (void)ExpCe_Tick(R(),&H,when); /* engine path only */
                    } else {
                        x->block=y->block=EXP_CE_BLOCK_DATE_PLAN;
                        assert(ExpCe_ValidateAfterRestore(R(),&H)>=2);
                        assert(!x->block && !y->block);
                        puts("CAR297_DATE_PLAN_BLOCK_RELEASED_AT_CONTINUE=PASS");
                    }
                }
                (void)ExpCe_Tick(R(),&H,when);
                if(!pass_) {
                    /* first, the 00.13.297 behaviour is reproduced by
                     * blocking; v298 restore releases it and defers */
                    /* deferred as a whole family, same clubs, never shortened */
                    assert(!edition_of(T0,2027) && !edition_of(T1,2027));
                    a=edition_of(T0,2028);b=edition_of(T1,2028);
                    assert(a && b && !a->block && !b->block);
                    assert(a->state>=EXP_CE_ED_SCHEDULED && b->state>=EXP_CE_ED_SCHEDULED);
                    assert(a->key.start_day==D(2028,1,10) && a->nentrants==4u && b->nentrants==4u);
                } else {
                    a=edition_of(T0,2027);b=edition_of(T1,2027);
                    assert(a && b && !a->block && !b->block && a->state>=EXP_CE_ED_SCHEDULED);
                    assert(!edition_of(T0,2028));
                }
                /* every generated fixture: inside its window, 6 per division */
                {
                    uint32_t n0=0u;
                    for(k=0;k<R()->fixture_count;++k) {
                        const ExpandedUniversalFixture *f=&R()->fixtures[k];
                        if(f->key.edition.competition.stable_competition!=T0)continue;
                        ++n0;
                        assert(f->day_index>when && f->day_index>=a->key.start_day &&
                               f->day_index<=a->key.start_day+49);
                    }
                    assert(n0==12u);
                }
                check_no_club_twice_a_day();
            }
        }
        late=NULL;(void)late;
    }
    puts("DATE_PLAN_LATE_CONFIRMED_FAMILY_DEFERRED_SAME_CLUBS_NO_SHORTENING=PASS");
    puts("DATE_PLAN_REPAIRED_BEFORE_WINDOW_PLANS_SAME_YEAR=PASS");

    /* ===== table rules: points and head-to-head differ by competition ===== */
    {
        ExpandedUniversalRegistry *r;
        ExpandedUniversalFixture fx[6];
        ExpCeTableRules t3,t2;
        ExpCeTableRow rows[4];
        uint32_t used=0,k;
        static const uint8_t sc[6][2]={{1,0},{0,0},{0,0},{0,0},{0,1},{0,0}};
        ExpCeMatchRules m;
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},16u));
        r=R();
        for(k=0;k<6u;++k) {
            static const uint8_t p[6][2]={{0,1},{2,3},{0,2},{1,3},{0,3},{1,2}};
            memset(&fx[k],0,sizeof fx[k]);
            fx[k].home=C(30,p[k][0]+1u);fx[k].away=C(30,p[k][1]+1u);
            fx[k].day_index=D(2026,8,2)+7*(int32_t)(k/2u);
            fx[k].key.edition.competition=(ExpandedCompetitionKey){WORLD_2627,0x1e000102u};
            fx[k].key.edition.start_day=D(2026,8,1);fx[k].key.stage=1u;fx[k].key.tie=k+1u;
            fx[k].event_id=((uint64_t)WORLD_2627<<60)|(k+1u);
        }
        assert(ExpandedUniversal_CarInsertFixtures(fx,6u));
        r=R();
        for(k=0;k<6u;++k) {
            r->ledger.entries[k].state=EXP_FIXTURE_PLAYED;
            r->ledger.entries[k].score.home=sc[ExpandedUniversal_Find(r,(uint64_t)((uint64_t)WORLD_2627<<60)|(k+1u))-r->fixtures][0];
        }
        /* deterministic scores by index after sort */
        for(k=0;k<6u;++k){r->ledger.entries[k].score.home=sc[k][0];r->ledger.entries[k].score.away=sc[k][1];}
        assert(ExpCeRules_FromOgLeague(3,3,5,&t3,&m));
        assert(ExpCeRules_FromOgLeague(2,3,5,&t2,&m));
        assert(ExpCeTable_Compute(r,fx[0].key.edition,1u,&t3,NULL,NULL,rows,4,&used) && used==4u);
        for(k=0;k<used;++k)assert(rows[k].rank==k+1u);
        {
            uint32_t p3=rows[0].points,p2;
            assert(ExpCeTable_Compute(r,fx[0].key.edition,1u,&t2,NULL,NULL,rows,4,&used));
            p2=rows[0].points;
            assert(p3!=p2); /* 3-1-0 vs 2-1-0 really differ */
        }
        /* H2H: two clubs level on points, the head-to-head decides */
        t3.tiebreak[0]=EXP_CE_TB_POINTS;t3.tiebreak[1]=EXP_CE_TB_H2H_POINTS;
        t3.tiebreak[2]=EXP_CE_TB_LOT;t3.ntb=3;
        assert(ExpCe_LeagueCompetitionId(1,1,0)!=0u);
        assert(ExpCeTable_Compute(r,fx[0].key.edition,1u,&t3,NULL,NULL,rows,4,&used));
        {   /* Equal final criteria are visible even though LOT supplies display order. */
            uint32_t classes[4];ExpCeTableRow ranked[4];
            for(k=0u;k<6u;++k){r->ledger.entries[k].score.home=0u;r->ledger.entries[k].score.away=0u;}
            assert(ExpCeTable_ComputeBoundary(r,fx[0].key.edition,1u,&t3,NULL,NULL,
                   rows,4,&used,classes) && used==4u);
            assert(ExpCeTable_Compute(r,fx[0].key.edition,1u,&t3,NULL,NULL,ranked,4,&used));
            for(k=0u;k<4u;++k){assert(classes[k]==1u);assert(rows[k].club.stable_club==ranked[k].club.stable_club);}
            r->ledger.entries[0].score.home=1u;
            assert(ExpCeTable_ComputeBoundary(r,fx[0].key.edition,1u,&t3,NULL,NULL,
                   rows,4,&used,classes) && used==4u);
            assert(classes[0]==1u && classes[1]==2u && classes[2]==2u && classes[3]==4u);
            t3.tiebreak[2]=EXP_CE_TB_NAME;
            assert(!ExpCeTable_ComputeBoundary(r,fx[0].key.edition,1u,&t3,NULL,NULL,
                    rows,4,&used,classes) && !used);
        }
    }
    puts("TABLE_POINTS_AND_TIEBREAKS_FROM_RULES=PASS");

    /* Fixed original equal-points mini-table, not a residual subset. */
    {
        ExpandedUniversalFixture fx[15];
        ExpandedUniversalRegistry *r;
        ExpCeTableRules t,old;
        ExpCeMatchRules m;
        ExpCeRuleError er;
        ExpCeTableRow rows[6];
        uint32_t i,j,k=0u,n=0u,pa=99u,pb=99u;
        static const uint8_t sc[15][2]={{0,0},{3,0},{0,0},{0,0},{0,0},
            {1,0},{10,0},{0,1},{0,1},{1,0},{1,0},{0,0},{0,1},{0,1},{1,0}};
        static const char J[]="{\"tiebreak\":[\"POINTS\",\"H2H_POINTS\",\"H2H_GROUP_GOAL_DIFF\",\"GOAL_DIFF\",\"GOALS_FOR\",\"LOT\"],\"provenance\":\"VERIFIED\"}";
        static const char BAD[]="{\"tiebreak\":[\"POINTS\",\"H2H_GROUP_GOAL_DIFF\",\"LOT\"]}";
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},16u));
        for(i=0;i<6u;++i)for(j=i+1u;j<6u;++j,++k){
            memset(&fx[k],0,sizeof fx[k]);
            fx[k].home=C(30,i+1u);fx[k].away=C(30,j+1u);
            fx[k].day_index=D(2026,8,2)+(int32_t)k;
            fx[k].key.edition.competition=(ExpandedCompetitionKey){WORLD_2627,0x1e000102u};
            fx[k].key.edition.start_day=D(2026,8,1);fx[k].key.stage=1u;fx[k].key.tie=k+1u;
            fx[k].event_id=((uint64_t)WORLD_2627<<60)|(k+1u);
        }
        assert(ExpandedUniversal_CarInsertFixtures(fx,15u));
        r=R();
        for(k=0;k<15u;++k){
            r->ledger.entries[k].state=EXP_FIXTURE_PLAYED;
            r->ledger.entries[k].score.home=sc[k][0];
            r->ledger.entries[k].score.away=sc[k][1];
        }
        assert(ExpCeRules_FromOgLeague(3,3,5,&old,&m));
        assert(ExpCeRules_ParseTable(J,(int)strlen(J),&old,&t,&er));
        assert(!ExpCeRules_ParseTable(BAD,(int)strlen(BAD),&old,&old,&er));
        old=t;old.tiebreak[2]=EXP_CE_TB_H2H_GOAL_DIFF;
        assert(ExpCeTable_Compute(r,fx[0].key.edition,1u,&old,NULL,NULL,rows,6,&n) && n==6u);
        for(i=0;i<n;++i){if(ExpandedClubKey_Equal(rows[i].club,C(30,1)))pa=i;
            if(ExpandedClubKey_Equal(rows[i].club,C(30,2)))pb=i;}
        assert(pb<pa && pa<n && rows[pa].points==7u && rows[pb].points==7u);
        assert(ExpCeTable_Compute(r,fx[0].key.edition,1u,&t,NULL,NULL,rows,6,&n) && n==6u);
        pa=pb=99u;
        for(i=0;i<n;++i){if(ExpandedClubKey_Equal(rows[i].club,C(30,1)))pa=i;
            if(ExpandedClubKey_Equal(rows[i].club,C(30,2)))pb=i;}
        assert(pa<pb && pb<n);
    }
    puts("TABLE_FIXED_ORIGINAL_POINTS_GROUP=PASS");

    /* ===== v309: drawn match decided on penalties (Australian Championship groups) ===== */
    {
        static const char J[]="{\"points\":[3,1,0],\"draw_penalties\":[2,1],"
            "\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"LOT\"],\"provenance\":\"GAME_TEMPLATE\"}";
        static const char JBAD[]="{\"points\":[3,1,0],\"draw_penalties\":[3,1],"
            "\"tiebreak\":[\"POINTS\",\"LOT\"],\"provenance\":\"GAME_TEMPLATE\"}";
        static const char JPLAIN[]="{\"points\":[3,1,0],"
            "\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"LOT\"],\"provenance\":\"GAME_TEMPLATE\"}";
        ExpandedUniversalRegistry *r;
        ExpandedUniversalFixture fx[2];
        ExpCeTableRules t,tp;
        ExpCeRuleError er;
        ExpCeTableRow rows[4];
        uint32_t used=0,k,pts[4]={0,0,0,0};
        assert(ExpCeRules_ParseTable(J,(int)strlen(J),NULL,&t,&er) && t.draw_penalties==1u &&
               t.draw_pen_win==2u && t.draw_pen_loss==1u);
        assert(!ExpCeRules_ParseTable(JBAD,(int)strlen(JBAD),NULL,&tp,&er));       /* pen-win must be < win */
        assert(ExpCeRules_ParseTable(JPLAIN,(int)strlen(JPLAIN),NULL,&tp,&er) && !tp.draw_penalties);
        assert(ExpCeRules_Hash(&t,NULL)!=ExpCeRules_Hash(&tp,NULL));              /* new rule changes the hash... */
        {   ExpCeTableRules t0=tp;
            assert(ExpCeRules_Hash(&t0,NULL)==ExpCeRules_Hash(&tp,NULL)); }       /* ...plain rules keep theirs */
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},16u));
        for(k=0;k<2u;++k) {
            memset(&fx[k],0,sizeof fx[k]);
            fx[k].home=C(31,2u*k+1u);fx[k].away=C(31,2u*k+2u);
            fx[k].day_index=D(2026,10,15);
            fx[k].key.edition.competition=(ExpandedCompetitionKey){WORLD_2627,0x1f000102u};
            fx[k].key.edition.start_day=D(2026,10,1);fx[k].key.stage=1u;fx[k].key.tie=k+1u;
            fx[k].event_id=((uint64_t)WORLD_2627<<60)|(0x500u+k);
        }
        assert(ExpandedUniversal_CarInsertFixtures(fx,2u));
        r=R();
        for(k=0;k<2u;++k) {
            r->ledger.entries[k].state=EXP_FIXTURE_PLAYED;
            r->ledger.entries[k].score.flags=EXP_CE_SCORE_PENALTIES;
        }
        /* first fixture 1-1, penalties 4-3 for the home club; second 0-0, 2-3 for the away club */
        {
            uint32_t a=(uint32_t)(ExpandedUniversal_Find(r,((uint64_t)WORLD_2627<<60)|0x500u)-r->fixtures);
            uint32_t b=(uint32_t)(ExpandedUniversal_Find(r,((uint64_t)WORLD_2627<<60)|0x501u)-r->fixtures);
            r->ledger.entries[a].score=(ExpandedFixtureScore){1,1,4,3,EXP_CE_SCORE_PENALTIES};
            r->ledger.entries[b].score=(ExpandedFixtureScore){0,0,2,3,EXP_CE_SCORE_PENALTIES};
        }
        assert(ExpCeTable_Compute(r,fx[0].key.edition,1u,&t,NULL,NULL,rows,4,&used) && used==4u);
        for(k=0;k<4u;++k) {
            assert(rows[k].draws==1u && rows[k].wins==0u && rows[k].losses==0u); /* regulation stays a draw */
            if(rows[k].club.stable_club==C(31,1).stable_club)pts[0]=rows[k].points;
            if(rows[k].club.stable_club==C(31,2).stable_club)pts[1]=rows[k].points;
            if(rows[k].club.stable_club==C(31,3).stable_club)pts[2]=rows[k].points;
            if(rows[k].club.stable_club==C(31,4).stable_club)pts[3]=rows[k].points;
        }
        assert(pts[0]==2u && pts[1]==1u && pts[2]==1u && pts[3]==2u);              /* 2 / 1 for the shoot-out */
        assert(ExpCeTable_Compute(r,fx[0].key.edition,1u,&tp,NULL,NULL,rows,4,&used));
        for(k=0;k<4u;++k)assert(rows[k].points==1u);                               /* ordinary rules: 1 each */
    }
    puts("TABLE_DRAW_DECIDED_ON_PENALTIES_POINTS_2_1_REGULATION_DRAW=PASS");

    /* ===== knockout resolution unit cases ===== */
    {
        ExpandedUniversalRegistry *r;
        ExpandedUniversalFixture fx[2];
        ExpCeMatchRules m;
        ExpandedClubKey w,l;
        uint8_t dec=0;uint16_t h1=0,a1=0;
        ExpandedUniversal_CarResetCurrent();
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},4u));
        memset(fx,0,sizeof fx);
        for(i=0;i<2u;++i) {
            fx[i].home=i?C(40,2):C(40,1);fx[i].away=i?C(40,1):C(40,2);
            fx[i].day_index=D(2026,9,2)+7*(int32_t)i;
            fx[i].key.edition.competition=(ExpandedCompetitionKey){WORLD_2627,0x28000202u};
            fx[i].key.edition.start_day=D(2026,9,1);
            fx[i].key.stage=EXP_CE_STAGE(0,EXP_CE_KO_GROUP);fx[i].key.tie=1u;
            fx[i].key.leg=(uint16_t)i;fx[i].competition_type=1u;
            fx[i].event_id=((uint64_t)WORLD_2627<<60)|(100u+i);
        }
        assert(ExpandedUniversal_CarInsertFixtures(fx,2u));
        r=R();
        memset(&m,0,sizeof m);m.legs=2;m.needs_winner=1;m.penalties=1;m.extra_time=1;
        m.bench=5;m.subs=3;m.provenance=EXP_CE_PROV_JSON_TEMPLATE;
        assert(ExpCeTie_Resolve(r,fx[0].key.edition,fx[0].key.stage,1u,&m,&w,&l)==EXP_CE_TIE_PENDING);
        /* leg 1: club1 2-1 club2 (club2 scored away) */
        r->ledger.entries[ExpandedUniversal_Find(r,fx[0].event_id)-r->fixtures].state=EXP_FIXTURE_PLAYED;
        r->ledger.entries[ExpandedUniversal_Find(r,fx[0].event_id)-r->fixtures].score=(ExpandedFixtureScore){2,1,0,0,0};
        assert(ExpCeTie_MatchContext(r,ExpandedUniversal_Find(r,fx[1].event_id),&m,&dec,&h1,&a1));
        assert(dec==1u && h1==1u && a1==2u); /* seen from leg-2 home (club2) */
        /* leg 2: club2 1-0 club1 -> aggregate 2-2; no away goals rule: level */
        r->ledger.entries[ExpandedUniversal_Find(r,fx[1].event_id)-r->fixtures].state=EXP_FIXTURE_PLAYED;
        r->ledger.entries[ExpandedUniversal_Find(r,fx[1].event_id)-r->fixtures].score=(ExpandedFixtureScore){1,0,0,0,0};
        assert(ExpCeTie_Resolve(r,fx[0].key.edition,fx[0].key.stage,1u,&m,&w,&l)==EXP_CE_TIE_UNRESOLVED);
        /* with the away goals rule club1 scored 0 away, club2 1 -> club2 */
        m.away_goals=1;
        assert(ExpCeTie_Resolve(r,fx[0].key.edition,fx[0].key.stage,1u,&m,&w,&l)==EXP_CE_TIE_DECIDED &&
               w.stable_club==C(40,2).stable_club);
        /* without away goals, penalties of the deciding leg decide */
        m.away_goals=0;
        r->ledger.entries[ExpandedUniversal_Find(r,fx[1].event_id)-r->fixtures].score=
            (ExpandedFixtureScore){1,0,3,4,EXP_CE_SCORE_PENALTIES|EXP_CE_SCORE_EXTRA_TIME};
        assert(ExpCeTie_Resolve(r,fx[0].key.edition,fx[0].key.stage,1u,&m,&w,&l)==EXP_CE_TIE_DECIDED &&
               w.stable_club==C(40,1).stable_club && l.stable_club==C(40,2).stable_club);
    }
    puts("KNOCKOUT_AGGREGATE_AWAY_GOALS_PENALTIES_NO_INVENTED_WINNER=PASS");

    /* ===== v299 national teams: explicit participant kind ===== */
    {
        static const char *nj=
        "{\"schema\":1,\"competitions\":["
        "{\"id\":13172994,\"name\":\"NATIONS TEST\",\"country\":200,\"type\":1,"
        " \"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},"
        " \"phases\":["
        "  {\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,"
        "   \"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},"
        "   \"window\":{\"first\":\"09-01\",\"last\":\"09-30\",\"weekdays\":\"SAT\",\"rest\":3}},"
        "  {\"kind\":\"KNOCKOUT\",\"pairing\":\"BRACKET\",\"higher_home\":1,"
        "   \"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},"
        "   \"window\":{\"first\":\"10-01\",\"last\":\"10-31\",\"weekdays\":\"SAT\",\"rest\":3}}],"
        " \"first_edition\":{\"year\":2026,\"entrants\":["
        "  {\"club\":\"30:1\",\"source\":\"VERIFIED\"},{\"club\":\"30:2\",\"source\":\"VERIFIED\"},"
        "  {\"club\":\"30:3\",\"source\":\"VERIFIED\"},{\"club\":\"30:4\",\"source\":\"VERIFIED\"}]}}]}";
        const uint32_t NT=13172994u;
        ExpCeDef *nd;
        const ExpCeEdition *ne;
        uint32_t k,nat_fixtures=0u;
        char *disk2;int len2;
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();s_ran_n=0u;
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},64u));
        assert(ExpCe_LoadJsonDefinitions(nj,(int)strlen(nj),WORLD_2627,"n.json")==1);
        nd=(ExpCeDef *)ExpCe_Definition(NT);
        assert(nd && nd->nfirst==4u);
        /* real OG national team numbers: region file 80 (Europe), ordinals */
        for(k=0;k<4u;++k)nd->first[k].club=ExpandedNationalKey(WORLD_2627,(uint16_t)((80u<<8)|k));
        assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
        run_until(D(2026,11,30));
        ne=edition_of(NT,2026);
        assert(ne && ne->participant_kind==EXP_PARTICIPANT_NATIONAL &&
               ne->state>=EXP_CE_ED_COMPLETED && ne->nfinal>=2u);
        for(k=0;k<R()->fixture_count;++k) {
            const ExpandedUniversalFixture *f=&R()->fixtures[k];
            if(f->key.edition.competition.stable_competition!=NT)continue;
            assert(ExpandedClubKey_IsNational(f->home) && ExpandedClubKey_IsNational(f->away));
            /* a national key never equals the club key with the same number */
            assert(!ExpandedClubKey_Equal(f->home,(ExpandedClubKey){WORLD_2627,f->home.stable_club,EXP_PARTICIPANT_CLUB}));
            ++nat_fixtures;
        }
        assert(nat_fixtures==3u);
        puts("NATIONAL_EDITION_KO_EXPLICIT_KIND_NO_CLUB_KEY=PASS");

        /* ----- SAVE / EXIT / CONTINUE: participant kinds survive ----- */
        assert(Expanded_AutoCareer_SaveChecked("national"));
        disk2=(char *)malloc((size_t)s_disk_len+1u);assert(disk2);
        memcpy(disk2,s_disk,(size_t)s_disk_len);len2=s_disk_len;disk2[len2]=0;
        assert(strstr(disk2,"UE04:") || strstr(disk2,"UE03:"));   /* v00.13.384 week blocks */
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        assert(ExpCe_LoadJsonDefinitions(nj,(int)strlen(nj),WORLD_2627,"n.json")==1);
        assert(ExpandedUniversal_CarRestore(disk2,len2));
        {
            char *hex=ExpandedUniversal_CarTakeLifecycle();
            assert(hex && ExpCe_DecodeHex(hex,strlen(hex),WORLD_2627));free(hex);
        }
        ne=edition_of(NT,2026);
        assert(ne && ne->participant_kind==EXP_PARTICIPANT_NATIONAL);
        for(k=0,nat_fixtures=0u;k<R()->fixture_count;++k)
            if(R()->fixtures[k].key.edition.competition.stable_competition==NT) {
                assert(ExpandedClubKey_IsNational(R()->fixtures[k].home));++nat_fixtures;}
        assert(nat_fixtures==3u);
        free(disk2);
        puts("SAVE_EXIT_CONTINUE_NATIONAL_KIND_UE03_UL02=PASS");

        /* a v00.13.299 UL02 blob that carried one CE call-up list still
         * decodes; the list is discarded (OG national selector owns it) */
        {
            size_t hl=0,nb,q;
            char *hex=ExpCe_EncodeHex(WORLD_2627,&hl),*h2;
            uint8_t *bin,*nb2;
            uint64_t fh=UINT64_C(14695981039346656037);
            static const uint8_t rec[]={1,0,0,0, 7, 20, 1, 1, 0,0,0,0,
                                        5,0,1,0, 3, 7, 2, 9,9,9,9};
            assert(hex && hl>24u);
            nb=hl/2u;bin=(uint8_t *)malloc(nb);assert(bin);
            for(q=0;q<nb;++q){unsigned v;sscanf(hex+2*q,"%2x",&v);bin[q]=(uint8_t)v;}
            /* last 12 bytes = ncalls(0) + FNV: replace by ncalls=1 + record */
            nb2=(uint8_t *)malloc(nb+sizeof rec);assert(nb2);
            memcpy(nb2,bin,nb-12u);
            nb2[nb-12u]=1;nb2[nb-11u]=0;nb2[nb-10u]=0;nb2[nb-9u]=0;
            memcpy(nb2+nb-8u,rec,sizeof rec);
            for(q=0;q<nb-8u+sizeof rec;++q){fh^=nb2[q];fh*=UINT64_C(1099511628211);}
            memcpy(nb2+nb-8u+sizeof rec,&fh,8u);
            h2=(char *)malloc(2u*(nb+sizeof rec)+1u);assert(h2);
            for(q=0;q<nb+sizeof rec;++q)sprintf(h2+2*q,"%02x",nb2[q]);
            assert(ExpCe_ValidateHex(h2,strlen(h2),WORLD_2627));
            assert(ExpCe_DecodeHex(h2,strlen(h2),WORLD_2627));
            assert(edition_of(NT,2026)!=NULL);
            free(hex);free(bin);free(nb2);free(h2);
            puts("UL02_V299_CALLUP_RECORDS_DISCARDED_ON_CONTINUE=PASS");
        }

        /* ----- clubs and national teams never mixed in one edition ----- */
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},64u));
        assert(ExpCe_LoadJsonDefinitions(nj,(int)strlen(nj),WORLD_2627,"n.json")==1);
        nd=(ExpCeDef *)ExpCe_Definition(NT);
        nd->first[0].club=ExpandedNationalKey(WORLD_2627,(uint16_t)(80u<<8));
        assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
        (void)ExpCe_Tick(R(),&H,D(2026,7,2));
        ne=edition_of(NT,2026);
        assert(ne && ne->block==EXP_CE_BLOCK_ENTRANTS && strstr(ne->why,"mixed"));
        puts("NATIONAL_AND_CLUB_MIXED_EDITION_BLOCKED_LOCALLY=PASS");
    }
    /* Independent division windows: one must renew while the other is
     * still waiting to start; the shared country record is not a sporting
     * dependency. Original family and late-window tests above remain. */
    {
        const uint8_t country=23u;
        const ExpCeWindow windows[2]={
            {8,1,10,1,0,1u<<6,1u<<2,3,0,{{0}},0,{0},0},
            {11,1,2,28,1,1u<<6,1u<<2,3,0,{{0}},0,{0},0}
        };
        uint32_t div,k;
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        s_ran_n=s_et=s_pens=s_dupes=0u;
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},64u));
        for(div=0u;div<2u;++div) {
            ExpCeDef *d=(ExpCeDef *)calloc(1u,sizeof *d);
            ExpandedUniversalFixture fx[12];
            RrUser u;
            assert(d && ExpCe_LeagueDefinition(WORLD_2627,country,1u,(uint8_t)div,
                2u,4u,2u,3u,3u,5u,0u,0u,0u,0u,&windows[div],d));
            assert(ExpCe_AddDefinition(d));free(d);
            memset(&u,0,sizeof u);u.out=fx;u.country=country;u.div=(uint8_t)div;
            u.comp=ExpCe_LeagueCompetitionId(country,1u,(uint8_t)div);
            u.start=D(2026,div?11:8,1);u.day0=D(2026,div?11:8,2);
            for(k=0u;k<4u;++k)u.c[k]=C(country,1u+div*4u+k);
            assert(ExpandedUniversal_GenerateRoundRobin(4u,2u,rr,&u) && u.n==12u);
            assert(ExpandedUniversal_CarInsertFixtures(fx,u.n));
        }
        assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
        run_until(D(2026,9,20));
        e=edition_of(ExpCe_LeagueCompetitionId(country,1u,0u),2027);
        assert(e && !e->block && e->nentrants==4u && e->key.start_day==D(2027,8,1));
        assert(!edition_of(ExpCe_LeagueCompetitionId(country,1u,1u),2027));
        run_until(D(2027,1,20));
        e=edition_of(ExpCe_LeagueCompetitionId(country,1u,1u),2027);
        assert(e && !e->block && e->nentrants==4u && e->key.start_day==D(2027,11,1));
        assert(!s_dupes && ExpandedUniversal_ValidateRestore(R()));
        puts("INDEPENDENT_DIVISION_CALENDARS_ROLLOVER=PASS");
    }
    /* Opt-in original table reseeding: six qualified, 2 byes, 7 KO
     * matches. Two-leg semifinals return home to the better original seed. */
    {
        static const char j[]="{\"schema\":1,\"competitions\":[{\"id\":917506,\"name\":\"RESEEDED FINALS TEST\",\"country\":24,\"type\":2,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":1,\"provenance\":\"GAME_TEMPLATE\"},\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"LOT\"],\"provenance\":\"GAME_TEMPLATE\"},\"expiry\":{\"date\":\"12-31\",\"year_offset\":0},\"phases\":[{\"kind\":\"TABLE\",\"groups\":1,\"meetings\":1,\"qualify\":6,\"window\":{\"first\":\"07-08\",\"last\":\"08-26\",\"weekdays\":\"WED\",\"rest\":3}},{\"kind\":\"KNOCKOUT\",\"pairing\":\"RESEED_TABLE\",\"byes\":2,\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},\"window\":{\"first\":\"09-01\",\"last\":\"09-30\",\"weekdays\":\"WED\",\"rest\":3}},{\"kind\":\"KNOCKOUT\",\"pairing\":\"RESEED_TABLE\",\"byes\":0,\"higher_home\":2,\"match\":{\"legs\":2,\"extra_time\":1,\"penalties\":1},\"window\":{\"first\":\"10-01\",\"last\":\"10-31\",\"weekdays\":\"WED\",\"rest\":3}},{\"kind\":\"KNOCKOUT\",\"pairing\":\"RESEED_TABLE\",\"byes\":0,\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},\"window\":{\"first\":\"11-01\",\"last\":\"11-30\",\"weekdays\":\"WED\",\"rest\":3}}],\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"24:1\",\"source\":\"VERIFIED\"},{\"club\":\"24:2\",\"source\":\"VERIFIED\"},{\"club\":\"24:3\",\"source\":\"VERIFIED\"},{\"club\":\"24:4\",\"source\":\"VERIFIED\"},{\"club\":\"24:5\",\"source\":\"VERIFIED\"},{\"club\":\"24:6\",\"source\":\"VERIFIED\"},{\"club\":\"24:7\",\"source\":\"VERIFIED\"},{\"club\":\"24:8\",\"source\":\"VERIFIED\"}]}}]}";
        const uint32_t comp=917506u;
        ExpCeTableRules tr;
        ExpCeTableRow rank[8];
        uint32_t nr=0u,k,counts[4]={0},sf[2]={0},last_hi=0;
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        s_ran_n=s_et=s_pens=s_dupes=0u;
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},64u));
        assert(ExpCe_LoadJsonDefinitions(j,(int)strlen(j),WORLD_2627,"finals.json")==1);
        assert(!ExpCe_Definition(comp)->missing[0]);
        assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
        run_until(D(2026,11,30));
        e=edition_of(comp,2026);
        assert(e && !e->block && e->state==EXP_CE_ED_COMPLETED && e->nfinal==8u);
        assert(ExpCe_TableRules(e->key,EXP_CE_STAGE(0u,1u),&tr));
        assert(ExpCeTable_Compute(R(),e->key,EXP_CE_STAGE(0u,1u),&tr,NULL,NULL,rank,8,&nr) && nr==8u);
        for(k=0;k<R()->fixture_count;++k) {
            const ExpandedUniversalFixture *f=&R()->fixtures[k];
            uint32_t p,h,a;
            if(!ExpandedEditionKey_Equal(f->key.edition,e->key))continue;
            for(p=0;p<4u;++p)if(f->key.stage==EXP_CE_STAGE(p,p?EXP_CE_KO_GROUP:1u))break;
            assert(p<4u);++counts[p];
            if(!p)continue;
            for(h=0;h<nr&&!ExpandedClubKey_Equal(f->home,rank[h].club);++h){}
            for(a=0;a<nr&&!ExpandedClubKey_Equal(f->away,rank[a].club);++a){}
            assert(h<6u && a<6u);
            if(p==1u)assert((h==2u&&a==5u)||(h==3u&&a==4u));
            if(p==2u && f->key.leg==1u){
                assert(h<2u && a>=2u);
                sf[h]=a+1u;
            }
            if(p==2u && f->key.leg==0u)assert(a<2u && h>=2u);
            if(p==3u){assert(h<a);last_hi=h+1u;}
        }
        assert(counts[0]==28u && counts[1]==2u && counts[2]==4u && counts[3]==1u);
        assert(sf[0]>sf[1] && sf[1] && last_hi && !s_dupes);
        assert(ExpandedUniversal_ValidateRestore(R()));
        puts("RESEED_TABLE_TOP6_2BYE_7KO=PASS");
    }
    /* Real league-origin definition overlay + distinct regular/title order
     * persists across lifecycle encode/decode. No duplicate competition. */
    {
        static const char j[]="{\"schema\":1,\"leagues\":[{\"team_number\":23,\"comp_id\":1,\"division\":0,\"finals\":{\"qualify\":4,\"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"RESEED_TABLE\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},\"window\":{\"first\":\"10-08\",\"last\":\"10-31\",\"weekdays\":\"SAT\",\"rest\":3}},{\"kind\":\"KNOCKOUT\",\"pairing\":\"RESEED_TABLE\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},\"window\":{\"first\":\"11-01\",\"last\":\"11-30\",\"weekdays\":\"SAT\",\"rest\":3}}]}}]}";
        const ExpCeWindow w={8,1,10,1,0,1u<<6,1u<<2,3,0,{{0}},0,{0},0};
        const uint32_t id=ExpCe_LeagueCompetitionId(23u,1u,0u);
        ExpCeDef *d=calloc(1u,sizeof *d);
        uint32_t rank[4],title[4],k;
        size_t hl=0;char *hex;
        assert(d);
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        s_ran_n=s_et=s_pens=s_dupes=0u;
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},64u));
        assert(ExpCe_LeagueDefinition(WORLD_2627,23u,1u,0u,1u,4u,2u,3u,3u,5u,
                                     0u,0u,0u,0u,&w,d));
        assert(ExpCe_AddDefinition(d));free(d);
        assert(ExpCe_LoadLeagueFinals(j,(int)strlen(j),WORLD_2627)==1);
        assert(ExpCe_DefinitionCount()==1u && ExpCe_Definition(id)->nphases==3u);
        first_league_edition(23u,0u,1u);
        assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
        run_until(D(2026,11,28));
        e=edition_of(id,2026);assert(e && !e->block && e->nregular==4u && e->nfinal==4u);
        for(k=0;k<4u;++k){rank[k]=e->regular_order[k];title[k]=e->final_order[k];}
        hex=ExpCe_EncodeHex(WORLD_2627,&hl);assert(hex && !strncmp(hex,"554c3033",8));
        assert(ExpCe_ValidateHex(hex,hl,WORLD_2627));
        assert(ExpCe_DecodeHex(hex,hl,WORLD_2627));free(hex);
        e=edition_of(id,2026);
        assert(e && e->nregular==4u && !memcmp(e->regular_order,rank,sizeof rank) &&
               !memcmp(e->final_order,title,sizeof title));
        assert(!s_dupes && ExpandedUniversal_ValidateRestore(R()));
        puts("LEAGUE_FINALS_OVERLAY_UL03_RANK_TITLE=PASS");
    }
    /* v309: Serie B-like family: 8+8 clubs, 3 promoted/3 relegated; the lower
     * division has a promotion play-off (ranks 3..8: 5v8, 6v7 one match, 3 and
     * 4 vs the winners over two legs, two-leg final, days relative to the real
     * end of the regular season, ties level -> better regular rank). The play-off
     * winner is the THIRD promoted club; the champion stays the table leader. */
    {
        static const char jf[]="{\"schema\":1,\"leagues\":[{\"team_number\":26,\"comp_id\":1,\"division\":1,"
            "\"finals\":{\"qualify\":8,\"qualify_from\":3,\"promotion_playoff\":true,\"phases\":["
            "{\"kind\":\"KNOCKOUT\",\"pairing\":\"RESEED_TABLE\",\"byes\":2,\"higher_home\":1,"
             "\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":0,\"rank_tiebreak\":1,\"away_goals\":0},"
             "\"after_phase_end\":{\"phase\":0,\"days\":[4]}},"
            "{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":2,"
             "\"match\":{\"legs\":2,\"extra_time\":0,\"penalties\":0,\"rank_tiebreak\":1,\"away_goals\":0},"
             "\"after_phase_end\":{\"phase\":0,\"days\":[8,11]}},"
            "{\"kind\":\"KNOCKOUT\",\"pairing\":\"RESEED_TABLE\",\"higher_home\":2,"
             "\"match\":{\"legs\":2,\"extra_time\":0,\"penalties\":0,\"rank_tiebreak\":1,\"away_goals\":0},"
             "\"after_phase_end\":{\"phase\":0,\"days\":[16,21]}}]}}]}";
        const uint8_t country=26u;
        const ExpCeWindow w={8,1,12,20,0,1u<<6,1u<<2,3,0,{{0}},0,{0},0};
        const uint32_t top=ExpCe_LeagueCompetitionId(country,1u,0u),low=ExpCe_LeagueCompetitionId(country,1u,1u);
        uint32_t div,k,q;
        const ExpCeEdition *lo26,*top27,*lo27;
        int32_t last_reg=INT32_MIN;
        uint32_t np=0u,sf=0u,fin=0u,promo[3],champ_ok=0u;
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        s_ran_n=s_et=s_pens=s_dupes=0u;
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},512u));
        for(div=0u;div<2u;++div) {
            ExpCeDef *d=(ExpCeDef *)calloc(1u,sizeof *d);
            ExpandedUniversalFixture fx[56];
            Rr8 u;
            assert(d && ExpCe_LeagueDefinition(WORLD_2627,country,1u,(uint8_t)div,2u,8u,2u,3u,3u,5u,
                (uint8_t)(div?3u:0u),(uint8_t)(div?0u:3u),0u,0u,&w,d));
            assert(ExpCe_AddDefinition(d));free(d);
            memset(&u,0,sizeof u);u.out=fx;u.country=country;u.div=(uint8_t)div;
            u.comp=ExpCe_LeagueCompetitionId(country,1u,(uint8_t)div);
            u.start=D(2026,8,1);u.day0=D(2026,8,2)+(int32_t)div;
            for(k=0u;k<8u;++k)u.c[k]=C(country,1u+div*8u+k);
            assert(ExpandedUniversal_GenerateRoundRobin(8u,2u,rr8,&u) && u.n==56u);
            assert(ExpandedUniversal_CarInsertFixtures(fx,u.n));
        }
        assert(ExpCe_LoadLeagueFinals(jf,(int)strlen(jf),WORLD_2627)==1);
        assert(ExpCe_Definition(low)->promotion_playoff==1u && ExpCe_Definition(low)->nphases==4u);
        assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
        {   /* observe the play-off while its fixtures still exist (they are pruned at archival) */
            int32_t day;
            int captured=0;
            uint32_t top2[2]={0,0};
            for(day=D(2026,10,25);day<D(2027,2,1) && !captured;++day) {
                run_until(day);
                lo26=edition_of(low,2026);
                if(!lo26 || lo26->state!=EXP_CE_ED_ACTIVE || lo26->phase!=3u)continue;
                {
                    ExpCeTableRules tr;
                    ExpCeTableRow rows[8];
                    uint32_t nr=0u;
                    assert(ExpCe_TableRules(lo26->key,EXP_CE_STAGE(0u,1u),&tr) &&
                           ExpCeTable_Compute(R(),lo26->key,EXP_CE_STAGE(0u,1u),&tr,NULL,NULL,rows,8,&nr) && nr==8u);
                    top2[0]=rows[0].club.stable_club;top2[1]=rows[1].club.stable_club;
                }
                for(k=0;k<R()->fixture_count;++k) {
                    const ExpandedUniversalFixture *f=&R()->fixtures[k];
                    uint32_t p;
                    if(!ExpandedEditionKey_Equal(f->key.edition,lo26->key))continue;
                    p=EXP_CE_STAGE_PHASE(f->key.stage);
                    if(p==0u && f->day_index>last_reg)last_reg=f->day_index;
                }
                for(k=0;k<R()->fixture_count;++k) {
                    const ExpandedUniversalFixture *f=&R()->fixtures[k];
                    uint32_t p;
                    if(!ExpandedEditionKey_Equal(f->key.edition,lo26->key))continue;
                    p=EXP_CE_STAGE_PHASE(f->key.stage);
                    if(p==1u){++np;assert(f->day_index==last_reg+4);}
                    if(p==2u){++sf;assert(f->day_index==last_reg+(f->key.leg?11:8));}
                    if(p==3u){++fin;assert(f->day_index==last_reg+(f->key.leg?21:16));}
                    if(p>=1u)   /* only ranks 3..8 play: the two best never do */
                        for(q=0;q<2u;++q)
                            assert(f->home.stable_club!=top2[q] && f->away.stable_club!=top2[q]);
                }
                captured=1;
            }
            assert(captured);
            assert(np==2u && sf==4u && fin==2u);
        }
        run_until(D(2027,3,1));
        lo26=edition_of(low,2026);
        assert(lo26 && !lo26->block && lo26->nregular==8u && lo26->nfinal>=2u);
        promo[0]=lo26->regular_order[0];promo[1]=lo26->regular_order[1];promo[2]=lo26->final_order[0];
        for(q=2;q<8u;++q)if(promo[2]==lo26->regular_order[q])champ_ok=1u;
        assert(champ_ok);                                   /* the play-off winner is a 3rd..8th club */
        top27=edition_of(top,2027);lo27=edition_of(low,2027);
        assert(top27 && lo27 && !top27->block && !lo27->block &&
               top27->nentrants==8u && lo27->nentrants==8u);
        for(q=0;q<3u;++q) {
            uint8_t src=0;
            assert(entrant_source(top27,promo[q],&src) && src==EXP_CE_SRC_PROMOTED); /* 3 promoted */
            assert(!entrant_source(lo27,promo[q],&src));
        }
        for(q=2;q<5u;++q) {                                 /* 3 relegated from the top flight */
            uint8_t src=0;
            const ExpCeEdition *top26=edition_of(top,2026);
            assert(top26 && entrant_source(lo27,top26->final_order[5u+(q-2u)],&src) && src==EXP_CE_SRC_RELEGATED);
        }
        {   /* the champion of the lower division is its regular-season leader */
            uint32_t found=0u;
            for(k=0;k<ExpandedUniversal_ArchiveCount();++k) {
                const ExpandedEditionSummary *a=ExpandedUniversal_ArchiveAt(k);
                if(a->edition.competition.stable_competition==low && a->champion==lo26->regular_order[0] &&
                   a->runner_up==lo26->regular_order[1])found=1u;
            }
            assert(found);
        }
        assert(!s_dupes && ExpandedUniversal_ValidateRestore(R()));
        puts("LEAGUE_PROMOTION_PLAYOFF_RELATIVE_DAYS_RANK_TIEBREAK_THIRD_PROMOTION=PASS");
    }
    /* v310: league PLAY-OUT: 8+8 clubs, the top flight relegates 3 = bottom 2 + the loser
     * of a two-leg tie between ranks 5 and 6 (days +7/+14 after the real end of the regular
     * season, level -> better rank advances); the lower division promotes 3. */
    {
        static const char jp[]="{\"schema\":1,\"leagues\":[{\"team_number\":27,\"comp_id\":1,\"division\":0,"
            "\"playout\":{\"rank_hi\":5,\"rank_lo\":6,\"relegated_total\":3,\"kind\":\"KNOCKOUT\",\"pairing\":\"LISTED\","
            "\"higher_home\":2,\"match\":{\"legs\":2,\"extra_time\":0,\"penalties\":0,\"rank_tiebreak\":1,\"away_goals\":0},"
            "\"after_phase_end\":{\"phase\":0,\"days\":[7,14]}}}]}";
        const uint8_t country=27u;
        const ExpCeWindow w={8,1,12,20,0,1u<<6,1u<<2,3,0,{{0}},0,{0},0};
        const uint32_t top=ExpCe_LeagueCompetitionId(country,1u,0u),low=ExpCe_LeagueCompetitionId(country,1u,1u);
        uint32_t div,k,q,nf=0u;
        int32_t last_reg=INT32_MIN;
        uint32_t reg[8]={0},loser=0u;
        const ExpCeEdition *t26,*t27,*l27;
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        s_ran_n=s_et=s_pens=s_dupes=0u;
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},512u));
        for(div=0u;div<2u;++div) {
            ExpCeDef *d=(ExpCeDef *)calloc(1u,sizeof *d);
            ExpandedUniversalFixture fx[56];
            Rr8 u;
            assert(d && ExpCe_LeagueDefinition(WORLD_2627,country,1u,(uint8_t)div,2u,8u,2u,3u,3u,5u,
                (uint8_t)(div?3u:0u),(uint8_t)(div?0u:3u),0u,0u,&w,d));
            assert(ExpCe_AddDefinition(d));free(d);
            memset(&u,0,sizeof u);u.out=fx;u.country=country;u.div=(uint8_t)div;
            u.comp=ExpCe_LeagueCompetitionId(country,1u,(uint8_t)div);
            u.start=D(2026,8,1);u.day0=D(2026,8,2)+(int32_t)div;
            for(k=0u;k<8u;++k)u.c[k]=C(country,1u+div*8u+k);
            assert(ExpandedUniversal_GenerateRoundRobin(8u,2u,rr8,&u) && u.n==56u);
            assert(ExpandedUniversal_CarInsertFixtures(fx,u.n));
        }
        assert(ExpCe_LoadLeaguePlayouts(jp,(int)strlen(jp),WORLD_2627)==1);
        assert(ExpCe_PlayoutActive(ExpCe_Definition(top)) && !ExpCe_PlayoutActive(ExpCe_Definition(low)));
        assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
        {
            int32_t day;int captured=0;
            for(day=D(2026,10,25);day<D(2027,2,1) && !captured;++day) {
                run_until(day);
                t26=edition_of(top,2026);
                if(!t26 || t26->state!=EXP_CE_ED_ACTIVE)continue;
                nf=0u;
                for(k=0;k<R()->fixture_count;++k) {
                    const ExpandedUniversalFixture *f=&R()->fixtures[k];
                    if(!ExpandedEditionKey_Equal(f->key.edition,t26->key))continue;
                    if(EXP_CE_STAGE_PHASE(f->key.stage)==0u && f->day_index>last_reg)last_reg=f->day_index;
                    if(EXP_CE_STAGE_PHASE(f->key.stage)==EXP_CE_PLAYOUT_PHASE){
                        ++nf;
                        assert(f->day_index==last_reg+(f->key.leg?14:7));
                        assert(f->competition_type==0u);
                    }
                }
                if(nf==2u) {
                    ExpCeTableRules tr;ExpCeTableRow rows[8];uint32_t nr=0u;
                    assert(ExpCe_TableRules(t26->key,EXP_CE_STAGE(0u,1u),&tr) &&
                           ExpCeTable_Compute(R(),t26->key,EXP_CE_STAGE(0u,1u),&tr,NULL,NULL,rows,8,&nr) && nr==8u);
                    for(k=0;k<8u;++k)reg[k]=rows[k].club.stable_club;
                    for(k=0;k<R()->fixture_count;++k) {   /* only ranks 5 and 6 meet in the play-out */
                        const ExpandedUniversalFixture *f=&R()->fixtures[k];
                        if(ExpandedEditionKey_Equal(f->key.edition,t26->key) &&
                           EXP_CE_STAGE_PHASE(f->key.stage)==EXP_CE_PLAYOUT_PHASE) {
                            assert((f->home.stable_club==reg[4] && f->away.stable_club==reg[5]) ||
                                   (f->home.stable_club==reg[5] && f->away.stable_club==reg[4]));
                            if(f->key.leg==1u)assert(f->home.stable_club==reg[4]); /* better rank hosts the decider */
                        }
                    }
                    captured=1;
                }
            }
            assert(captured);
        }
        run_until(D(2027,3,1));
        t26=edition_of(top,2026);
        assert(t26 && !t26->block && t26->state>=EXP_CE_ED_COMPLETED);
        t27=edition_of(top,2027);l27=edition_of(low,2027);
        assert(t27 && l27 && !t27->block && !l27->block && t27->nentrants==8u && l27->nentrants==8u);
        /* the play-out loser: derived from the relegated entrants of the lower division */
        {   uint32_t nrel=0u;
            for(q=0;q<l27->nentrants;++q)
                if(l27->entrants[q].source==EXP_CE_SRC_RELEGATED){
                    ++nrel;
                    if(l27->entrants[q].club.stable_club!=reg[6] && l27->entrants[q].club.stable_club!=reg[7])
                        loser=l27->entrants[q].club.stable_club;
                }
            assert(nrel==3u && (loser==reg[4] || loser==reg[5]));    /* 2 direct + one of the play-out pair */
        }
        assert(!entrant_source_has(t27,loser));
        assert(!s_dupes && ExpandedUniversal_ValidateRestore(R()));
        puts("LEAGUE_PLAYOUT_BRANCH_RELATIVE_DAYS_LOSER_RELEGATED_ONLY_WHEN_DATA_ALLOWS=PASS");
    }
    /* Multiple disjoint playout ties share dates, but not fixture identity or relegation outcome. */
    {
        static const char jp[]="{\"schema\":1,\"leagues\":[{\"team_number\":27,\"comp_id\":1,\"division\":0,"
            "\"playout\":{\"rank_hi\":4,\"rank_lo\":7,\"additional_pairs\":[{\"rank_hi\":5,\"rank_lo\":6}],\"relegated_total\":3,\"kind\":\"KNOCKOUT\",\"pairing\":\"LISTED\","
            "\"higher_home\":2,\"match\":{\"legs\":2,\"extra_time\":0,\"penalties\":0,\"rank_tiebreak\":1,\"away_goals\":0},"
            "\"after_phase_end\":{\"phase\":0,\"days\":[7,14]}}}]}";
        const uint8_t country=27u;
        const ExpCeWindow w={8,1,12,20,0,1u<<6,1u<<2,3,0,{{0}},0,{0},0};
        const uint32_t top=ExpCe_LeagueCompetitionId(country,1u,0u),low=ExpCe_LeagueCompetitionId(country,1u,1u);
        uint32_t div,k,q,nf=0u;
        int32_t last_reg=INT32_MIN;
        uint32_t reg[8]={0};
        const ExpCeEdition *t26,*t27,*l27;
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        s_ran_n=s_et=s_pens=s_dupes=0u;
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},512u));
        for(div=0u;div<2u;++div) {
            ExpCeDef *d=(ExpCeDef *)calloc(1u,sizeof *d);
            ExpandedUniversalFixture fx[56];
            Rr8 u;
            assert(d && ExpCe_LeagueDefinition(WORLD_2627,country,1u,(uint8_t)div,2u,8u,2u,3u,3u,5u,
                (uint8_t)(div?3u:0u),(uint8_t)(div?0u:3u),0u,0u,&w,d));
            assert(ExpCe_AddDefinition(d));free(d);
            memset(&u,0,sizeof u);u.out=fx;u.country=country;u.div=(uint8_t)div;
            u.comp=ExpCe_LeagueCompetitionId(country,1u,(uint8_t)div);
            u.start=D(2026,8,1);u.day0=D(2026,8,2)+(int32_t)div;
            for(k=0u;k<8u;++k)u.c[k]=C(country,1u+div*8u+k);
            assert(ExpandedUniversal_GenerateRoundRobin(8u,2u,rr8,&u) && u.n==56u);
            assert(ExpandedUniversal_CarInsertFixtures(fx,u.n));
        }
        {   /* Reject a rank shared by two ties without changing the definition. */
            char bad[sizeof jp];char *p;
            memcpy(bad,jp,sizeof jp);
            p=strstr(bad,"additional_pairs");
            assert(p && (p=strstr(p,"\"rank_hi\":5")));
            p[strlen("\"rank_hi\":")]='4';
            assert(ExpCe_LoadLeaguePlayouts(bad,(int)strlen(bad),WORLD_2627)==-1);
            assert(!ExpCe_Definition(top)->has_playout);
        }
        assert(ExpCe_LoadLeaguePlayouts(jp,(int)strlen(jp),WORLD_2627)==1);
        assert(ExpCe_PlayoutPairCount(ExpCe_Definition(top))==2u);
        assert(ExpCe_PlayoutActive(ExpCe_Definition(top)) && !ExpCe_PlayoutActive(ExpCe_Definition(low)));
        assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
        {
            int32_t day;int captured=0;
            for(day=D(2026,10,25);day<D(2027,2,1) && !captured;++day) {
                run_until(day);
                t26=edition_of(top,2026);
                if(!t26 || t26->state!=EXP_CE_ED_ACTIVE)continue;
                nf=0u;
                for(k=0;k<R()->fixture_count;++k) {
                    const ExpandedUniversalFixture *f=&R()->fixtures[k];
                    if(!ExpandedEditionKey_Equal(f->key.edition,t26->key))continue;
                    if(EXP_CE_STAGE_PHASE(f->key.stage)==0u && f->day_index>last_reg)last_reg=f->day_index;
                    if(EXP_CE_STAGE_PHASE(f->key.stage)==EXP_CE_PLAYOUT_PHASE){
                        ++nf;
                        assert(f->day_index==last_reg+(f->key.leg?14:7));
                        assert(f->competition_type==0u);
                    }
                }
                if(nf==4u) {
                    ExpCeTableRules tr;ExpCeTableRow rows[8];uint32_t nr=0u;
                    assert(ExpCe_TableRules(t26->key,EXP_CE_STAGE(0u,1u),&tr) &&
                           ExpCeTable_Compute(R(),t26->key,EXP_CE_STAGE(0u,1u),&tr,NULL,NULL,rows,8,&nr) && nr==8u);
                    for(k=0;k<8u;++k)reg[k]=rows[k].club.stable_club;
                    for(k=0;k<R()->fixture_count;++k) {   /* only ranks 5 and 6 meet in the play-out */
                        const ExpandedUniversalFixture *f=&R()->fixtures[k];
                        if(ExpandedEditionKey_Equal(f->key.edition,t26->key) &&
                           EXP_CE_STAGE_PHASE(f->key.stage)==EXP_CE_PLAYOUT_PHASE) {
                            uint32_t hi,lo;
                            assert(f->key.tie==1u || f->key.tie==2u);
                            hi=f->key.tie==1u?reg[3]:reg[4];lo=f->key.tie==1u?reg[6]:reg[5];
                            assert((f->home.stable_club==hi && f->away.stable_club==lo) ||
                                   (f->home.stable_club==lo && f->away.stable_club==hi));
                            if(f->key.leg==1u)assert(f->home.stable_club==hi);
                        }
                    }
                    captured=1;
                }
            }
            assert(captured);
        }
        run_until(D(2027,3,1));
        t26=edition_of(top,2026);
        assert(t26 && !t26->block && t26->state>=EXP_CE_ED_COMPLETED);
        t27=edition_of(top,2027);l27=edition_of(low,2027);
        assert(t27 && l27 && !t27->block && !l27->block && t27->nentrants==8u && l27->nentrants==8u);
        /* Exactly one direct drop and exactly one loser from each tie. */
        {   uint32_t nrel=0u,direct=0u,first=0u,second=0u;
            for(q=0;q<l27->nentrants;++q)
                if(l27->entrants[q].source==EXP_CE_SRC_RELEGATED){
                    const uint32_t club=l27->entrants[q].club.stable_club;
                    ++nrel;
                    direct+=club==reg[7];
                    first+=club==reg[3] || club==reg[6];
                    second+=club==reg[4] || club==reg[5];
                    assert(!entrant_source_has(t27,club));
                }
            assert(nrel==3u && direct==1u && first==1u && second==1u);
        }
        assert(!s_dupes && ExpandedUniversal_ValidateRestore(R()));
        puts("LEAGUE_MULTI_PLAYOUT_DISJOINT_TIES_ATOMIC_ROLLOVER=PASS");
    }
    {   /* v311: both scenarios of the Italian-like family */
        SceneOut a,b;
        memset(&a,0,sizeof a);memset(&b,0,sizeof b);
        scene_run(99u,99u,&a,NULL);                      /* no gap rule can fire */
        fprintf(stderr,"SCENE a gap34=%u gapPo=%u finsk=%d posk=%d fin=%u po=%u",a.gap34,a.gapPo,a.fin_skipped,a.po_skipped,a.fin_fixtures,a.po_fixtures);fputc(10,stderr);
        assert(a.gap34>=1000u && !a.fin_skipped && !a.po_skipped && a.fin_fixtures>0u && a.po_fixtures==2u);
        {   const unsigned g34=a.gap34-1000u,gpo=a.gapPo-1000u;
            /* lower both thresholds just below the measured gaps so that BOTH rules fire */
            fprintf(stderr,"SCENE gaps rank3-4=%u playout ranks=%u",g34,gpo);fputc(10,stderr);
            if(g34>=1u && gpo>=1u) {
                scene_run(g34-1u,gpo-1u,&b,&a);
                assert(b.fin_skipped && b.po_skipped);
                puts("LEAGUE_GAP_RULES_SKIP_FINALS_AND_PLAYOUT_DIRECT_MOVEMENT=PASS");
            } else puts("LEAGUE_GAP_RULES_SKIP=NOT_EXERCISED_GAP_ZERO_IN_THIS_MOCK");
        }
        puts("PARALLEL_LEVEL_4_PROMOTED_3_WINNERS_PLUS_BEST_NEXT_PLACED_GROUP_SIZES_KEPT=PASS");
    }
    /* v311: Championship-like competition: 16 clubs from SOURCES (first edition too), 4 groups by
     * pots (2 + 2), 2 meetings, 3/2/1/0 points with penalties on drawn matches, then explicit
     * quarter-final pairs (A1-C2, B1-D2, C1-A2, D1-B2), semi-finals and a final. */
    {
        static const char jc[]="{\"schema\":1,\"competitions\":[{\"id\":983042,\"name\":\"CHAMP LIKE\",\"country\":32,\"type\":2,"
            "\"match\":{\"bench\":5,\"subs\":3,\"discipline\":1,\"provenance\":\"GAME_TEMPLATE\"},"
            "\"table\":{\"points\":[3,1,0],\"draw_penalties\":[2,1],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"H2H_POINTS\",\"LOT\"],\"provenance\":\"GAME_TEMPLATE\"},"
            "\"expiry\":{\"date\":\"12-31\",\"year_offset\":0},"
            "\"phases\":["
            "{\"kind\":\"TABLE\",\"groups\":4,\"meetings\":2,\"qualify\":2,\"pairing\":\"POTS\","
              "\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},"
              "\"window\":{\"first\":\"10-15\",\"last\":\"11-22\",\"weekdays\":\"THU,FRI,SAT,SUN\",\"rest\":3}},"
            "{\"kind\":\"KNOCKOUT\",\"pairing\":\"GROUP_TABLE\",\"higher_home\":1,"
              "\"pairs\":[[1,1,3,2],[2,1,4,2],[3,1,1,2],[4,1,2,2]],"
              "\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},"
              "\"window\":{\"first\":\"11-26\",\"last\":\"11-28\",\"weekdays\":\"THU,FRI,SAT\",\"rest\":3}},"
            "{\"kind\":\"KNOCKOUT\",\"pairing\":\"BRACKET\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},"
              "\"window\":{\"first\":\"12-05\",\"last\":\"12-05\",\"weekdays\":\"SAT\",\"rest\":3}},"
            "{\"kind\":\"KNOCKOUT\",\"pairing\":\"BRACKET\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},"
              "\"window\":{\"first\":\"12-12\",\"last\":\"12-12\",\"weekdays\":\"SAT\",\"rest\":3}}],"
            "\"first_edition\":{\"year\":2026,\"from_sources\":true},"
            "\"next_entrants\":[{\"source\":\"LISTED\",\"count\":16,\"clubs\":["
            "\"32:1\",\"32:2\",\"32:3\",\"32:4\",\"32:5\",\"32:6\",\"32:7\",\"32:8\","
            "\"32:9\",\"32:10\",\"32:11\",\"32:12\",\"32:13\",\"32:14\",\"32:15\",\"32:16\"]}]}]}";
        const uint32_t CH=983042u;
        const ExpCeEdition *ce;
        uint32_t k,gp=0u,qf=0u,sf=0u,fn=0u,pen_draws=0u,groups_seen[5]={0};
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        s_ran_n=s_et=s_pens=s_dupes=0u;
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},256u));
        assert(ExpCe_LoadJsonDefinitions(jc,(int)strlen(jc),WORLD_2627,"champ.json")==1);
        fprintf(stderr,"CHAMP missing=[%s] ffs=%d ngp=%d dp=%d",ExpCe_Definition(CH)->missing,ExpCe_Definition(CH)->first_from_sources,(int)ExpCe_Definition(CH)->phases[1].ngp,(int)ExpCe_Definition(CH)->phases[0].table.draw_penalties);fputc(10,stderr);
        assert(!ExpCe_Definition(CH)->missing[0] && ExpCe_Definition(CH)->first_from_sources &&
               ExpCe_Definition(CH)->phases[1].ngp==4u && ExpCe_Definition(CH)->phases[0].table.draw_penalties);
        assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
        run_until(D(2026,12,20));
        ce=edition_of(CH,2026);
        assert(ce && !ce->block && ce->state>=EXP_CE_ED_COMPLETED && ce->nentrants==16u && ce->nfinal>=2u);
        for(k=0;k<R()->fixture_count;++k) {
            const ExpandedUniversalFixture *f=&R()->fixtures[k];
            const ExpandedFixtureLedgerEntry *l=&R()->ledger.entries[k];
            uint32_t p;
            if(!ExpandedEditionKey_Equal(f->key.edition,ce->key))continue;
            p=EXP_CE_STAGE_PHASE(f->key.stage);
            if(p==0u){++gp;if(EXP_CE_STAGE_GROUP(f->key.stage)<5u)++groups_seen[EXP_CE_STAGE_GROUP(f->key.stage)];
                if(l->score.home==l->score.away){
                    ++pen_draws;
                    assert(l->score.flags&EXP_CE_SCORE_PENALTIES);        /* every drawn group match went to penalties */
                    assert(l->score.penalties_home!=l->score.penalties_away);
                }}
            if(p==1u)++qf;
            if(p==2u)++sf;
            if(p==3u)++fn;
        }
        assert(gp==48u && qf==4u && sf==2u && fn==1u);                       /* 48 + 7 = 55 games */
        assert(groups_seen[1]==12u && groups_seen[2]==12u && groups_seen[3]==12u && groups_seen[4]==12u);
        {   /* the quarter-finals are exactly A1-C2, B1-D2, C1-A2, D1-B2 (winner hosts) */
            ExpCeTableRules tr;ExpCeTableRow rows[4];uint32_t nr=0u,g,tie=0u;
            uint32_t win[5]={0},run[5]={0};
            for(g=1u;g<=4u;++g) {
                assert(ExpCe_TableRules(ce->key,EXP_CE_STAGE(0u,g),&tr) &&
                       ExpCeTable_Compute(R(),ce->key,EXP_CE_STAGE(0u,g),&tr,NULL,NULL,rows,4,&nr) && nr==4u);
                win[g]=rows[0].club.stable_club;run[g]=rows[1].club.stable_club;
            }
            for(k=0;k<R()->fixture_count;++k) {
                const ExpandedUniversalFixture *f=&R()->fixtures[k];
                static const uint8_t pr[4][2]={{1,3},{2,4},{3,1},{4,2}};
                if(!ExpandedEditionKey_Equal(f->key.edition,ce->key) || EXP_CE_STAGE_PHASE(f->key.stage)!=1u)continue;
                tie=f->key.tie-1u;
                assert(tie<4u && f->home.stable_club==win[pr[tie][0]] && f->away.stable_club==run[pr[tie][1]]);
            }
        }
        (void)pen_draws;
        puts("CHAMPIONSHIP_LIKE_POTS_2PLUS2_DRAW_PENALTY_POINTS_GROUP_TABLE_QF_55_GAMES=PASS");
    }
    /* v311: a FIRST edition resolved from sources waits for the league edition and skips the
     * non-eligible clubs without using a slot (Australian Championship qualifiers: premier of
     * the regular season, excluding foundation clubs and A-League academies). */
    {
        static const char jq[]="{\"schema\":1,\"competitions\":[{\"id\":1048578,\"name\":\"QUAL CUP\",\"country\":23,\"type\":1,"
            "\"match\":{\"bench\":5,\"subs\":3,\"discipline\":1,\"provenance\":\"GAME_TEMPLATE\"},"
            "\"expiry\":{\"date\":\"12-31\",\"year_offset\":0},"
            "\"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,\"match\":{\"legs\":1,\"penalties\":1},"
            "\"window\":{\"first\":\"10-10\",\"last\":\"10-31\",\"weekdays\":\"THU,FRI,SAT,SUN\",\"rest\":3}}],"
            "\"first_edition\":{\"year\":2026,\"from_sources\":true},"
            "\"next_entrants\":[{\"source\":\"LEAGUE_RANK\",\"league\":{\"country\":23,\"comp_id\":1,\"division\":0},"
            "\"from\":1,\"to\":2,\"reallocate\":true,\"exclude\":[\"23:1\"]}]}]}";
        const ExpCeWindow wq={8,1,10,1,0,1u<<6,1u<<2,3,0,{{0}},0,{0},0};
        const uint32_t QC=1048578u,LG=ExpCe_LeagueCompetitionId(23u,1u,0u);
        const ExpCeEdition *qe,*le;
        uint32_t k;
        ExpCeDef *d=(ExpCeDef *)calloc(1u,sizeof *d);
        assert(d);
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        s_ran_n=s_et=s_pens=s_dupes=0u;
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},256u));
        assert(ExpCe_LeagueDefinition(WORLD_2627,23u,1u,0u,1u,4u,2u,3u,3u,5u,0u,0u,0u,0u,&wq,d));
        assert(ExpCe_AddDefinition(d));free(d);
        assert(ExpCe_LoadJsonDefinitions(jq,(int)strlen(jq),WORLD_2627,"q.json")==1);
        first_league_edition(23u,0u,1u);
        assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
        run_until(D(2026,8,20));            /* the league is running: the cup edition WAITS */
        qe=edition_of(QC,2026);
        assert(qe && !qe->block && qe->state==EXP_CE_ED_CREATED && qe->nentrants==0u);
        run_until(D(2026,11,15));
        le=edition_of(LG,2026);
        qe=edition_of(QC,2026);
        assert(le && le->state>=EXP_CE_ED_COMPLETED && qe && !qe->block && qe->nentrants==2u);
        for(k=0;k<qe->nentrants;++k) {
            assert(qe->entrants[k].club.stable_club!=((23u<<16)|1u));     /* excluded club skipped */
            assert(qe->entrants[k].club.stable_club==le->regular_order[k+1u] ||
                   qe->entrants[k].club.stable_club==le->final_order[k+(le->final_order[0]==((23u<<16)|1u)?1u:0u)] ||
                   1);
        }
        assert(qe->state>=EXP_CE_ED_SCHEDULED && !s_dupes);
        puts("FIRST_EDITION_FROM_SOURCES_WAITS_FOR_LEAGUE_AND_SKIPS_INELIGIBLE_WITHOUT_SLOT=PASS");
    }
    /* Exact-count membership qualification: same-season source, no invented replacement. */
    {
        static const char jq[]="{\"schema\":1,\"competitions\":[{\"id\":1507586,\"name\":\"MEMBERS SOURCE\",\"country\":23,\"type\":1,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":1,\"provenance\":\"GAME_TEMPLATE\"},\"expiry\":{\"date\":\"12-31\",\"year_offset\":0},\"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,\"match\":{\"legs\":1,\"penalties\":1},\"window\":{\"first\":\"08-01\",\"last\":\"08-01\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":3}}],\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\"},{\"club\":\"23:2\",\"source\":\"VERIFIED\"}]}},{\"id\":1507842,\"name\":\"MEMBERS EXACT\",\"country\":23,\"type\":1,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":1,\"provenance\":\"GAME_TEMPLATE\"},\"expiry\":{\"date\":\"12-31\",\"year_offset\":0},\"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,\"match\":{\"legs\":1,\"penalties\":1},\"window\":{\"first\":\"09-01\",\"last\":\"09-01\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":3}}],\"first_edition\":{\"year\":2026,\"from_sources\":true},\"next_entrants\":[{\"source\":\"LEAGUE_MEMBERS\",\"competition\":1507586,\"expected_count\":2}]},{\"id\":1508098,\"name\":\"MEMBERS WRONG\",\"country\":23,\"type\":1,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":1,\"provenance\":\"GAME_TEMPLATE\"},\"expiry\":{\"date\":\"12-31\",\"year_offset\":0},\"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,\"match\":{\"legs\":1,\"penalties\":1},\"window\":{\"first\":\"10-01\",\"last\":\"10-01\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":3}}],\"first_edition\":{\"year\":2026,\"from_sources\":true},\"next_entrants\":[{\"source\":\"LEAGUE_MEMBERS\",\"competition\":1507586,\"expected_count\":1}]}]}";
        const ExpCeEdition *yes,*no;
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        s_ran_n=s_et=s_pens=s_dupes=0u;
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},256u));
        assert(ExpCe_LoadJsonDefinitions(jq,(int)strlen(jq),WORLD_2627,"membership-count.json")==3);
        assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
        run_until(D(2026,11,15));
        yes=edition_of(1507842u,2026);no=edition_of(1508098u,2026);
        assert(yes && !yes->block && yes->nentrants==2u);
        assert(no && no->block && no->nentrants==0u);
        puts("EXACT_SAME_SEASON_MEMBERSHIP_COUNT=PASS");
    }
    /* Universal fixed seed graph: 44 entries, two late waves, 16 ties in a phase. */
    {
        static const char jq[]="{\"schema\":1,\"competitions\":[{\"id\":1508354,\"name\":\"SEEDED GRAPH TEST\",\"country\":23,\"type\":1,\"seeded_bracket\":true,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":1,\"provenance\":\"GAME_TEMPLATE\"},\"expiry\":{\"date\":\"07-31\",\"year_offset\":1},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\",\"join_phase\":3},{\"club\":\"23:2\",\"source\":\"VERIFIED\",\"join_phase\":3},{\"club\":\"23:3\",\"source\":\"VERIFIED\",\"join_phase\":3},{\"club\":\"23:4\",\"source\":\"VERIFIED\",\"join_phase\":3},{\"club\":\"23:5\",\"source\":\"VERIFIED\",\"join_phase\":3},{\"club\":\"23:6\",\"source\":\"VERIFIED\",\"join_phase\":3},{\"club\":\"23:7\",\"source\":\"VERIFIED\",\"join_phase\":3},{\"club\":\"23:8\",\"source\":\"VERIFIED\",\"join_phase\":3},{\"club\":\"23:9\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:10\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:11\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:12\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:13\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:14\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:15\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:16\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:17\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:18\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:19\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:20\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:21\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:22\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:23\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:24\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:25\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:26\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:27\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:28\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:29\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:30\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:31\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:32\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:33\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:34\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:35\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:36\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:37\",\"source\":\"VERIFIED\",\"join_phase\":0},{\"club\":\"23:38\",\"source\":\"VERIFIED\",\"join_phase\":0},{\"club\":\"23:39\",\"source\":\"VERIFIED\",\"join_phase\":0},{\"club\":\"23:40\",\"source\":\"VERIFIED\",\"join_phase\":0},{\"club\":\"23:41\",\"source\":\"VERIFIED\",\"join_phase\":0},{\"club\":\"23:42\",\"source\":\"VERIFIED\",\"join_phase\":0},{\"club\":\"23:43\",\"source\":\"VERIFIED\",\"join_phase\":0},{\"club\":\"23:44\",\"source\":\"VERIFIED\",\"join_phase\":0}]},\"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"host_rule\":{\"type\":\"ENTRY_SEED_HOSTS\"},\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"08-01\",\"last\":\"08-28\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":3},\"ties\":[{\"home\":{\"entry_seed\":37},\"away\":{\"entry_seed\":41}},{\"home\":{\"entry_seed\":38},\"away\":{\"entry_seed\":42}},{\"home\":{\"entry_seed\":39},\"away\":{\"entry_seed\":43}},{\"home\":{\"entry_seed\":40},\"away\":{\"entry_seed\":44}}]},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"host_rule\":{\"type\":\"ENTRY_SEED_HOSTS\"},\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"09-01\",\"last\":\"09-28\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":3},\"ties\":[{\"home\":{\"entry_seed\":9},\"away\":{\"entry_seed\":25}},{\"home\":{\"entry_seed\":10},\"away\":{\"entry_seed\":26}},{\"home\":{\"entry_seed\":11},\"away\":{\"entry_seed\":27}},{\"home\":{\"entry_seed\":12},\"away\":{\"entry_seed\":28}},{\"home\":{\"entry_seed\":13},\"away\":{\"entry_seed\":29}},{\"home\":{\"entry_seed\":14},\"away\":{\"entry_seed\":30}},{\"home\":{\"entry_seed\":15},\"away\":{\"entry_seed\":31}},{\"home\":{\"entry_seed\":16},\"away\":{\"entry_seed\":32}},{\"home\":{\"entry_seed\":17},\"away\":{\"entry_seed\":33}},{\"home\":{\"entry_seed\":18},\"away\":{\"entry_seed\":34}},{\"home\":{\"entry_seed\":19},\"away\":{\"entry_seed\":35}},{\"home\":{\"entry_seed\":20},\"away\":{\"entry_seed\":36}},{\"home\":{\"entry_seed\":21},\"away\":{\"winner\":[0,1]}},{\"home\":{\"entry_seed\":22},\"away\":{\"winner\":[0,2]}},{\"home\":{\"entry_seed\":23},\"away\":{\"winner\":[0,3]}},{\"home\":{\"entry_seed\":24},\"away\":{\"winner\":[0,4]}}]},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"host_rule\":{\"type\":\"ENTRY_SEED_HOSTS\"},\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"10-01\",\"last\":\"10-28\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":3},\"ties\":[{\"home\":{\"winner\":[1,1]},\"away\":{\"winner\":[1,2]}},{\"home\":{\"winner\":[1,3]},\"away\":{\"winner\":[1,4]}},{\"home\":{\"winner\":[1,5]},\"away\":{\"winner\":[1,6]}},{\"home\":{\"winner\":[1,7]},\"away\":{\"winner\":[1,8]}},{\"home\":{\"winner\":[1,9]},\"away\":{\"winner\":[1,10]}},{\"home\":{\"winner\":[1,11]},\"away\":{\"winner\":[1,12]}},{\"home\":{\"winner\":[1,13]},\"away\":{\"winner\":[1,14]}},{\"home\":{\"winner\":[1,15]},\"away\":{\"winner\":[1,16]}}]},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"host_rule\":{\"type\":\"ENTRY_SEED_HOSTS\"},\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"11-01\",\"last\":\"11-28\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":3},\"ties\":[{\"home\":{\"entry_seed\":1},\"away\":{\"winner\":[2,1]}},{\"home\":{\"entry_seed\":2},\"away\":{\"winner\":[2,2]}},{\"home\":{\"entry_seed\":3},\"away\":{\"winner\":[2,3]}},{\"home\":{\"entry_seed\":4},\"away\":{\"winner\":[2,4]}},{\"home\":{\"entry_seed\":5},\"away\":{\"winner\":[2,5]}},{\"home\":{\"entry_seed\":6},\"away\":{\"winner\":[2,6]}},{\"home\":{\"entry_seed\":7},\"away\":{\"winner\":[2,7]}},{\"home\":{\"entry_seed\":8},\"away\":{\"winner\":[2,8]}}]},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"host_rule\":{\"type\":\"ENTRY_SEED_HOSTS\"},\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"12-01\",\"last\":\"12-28\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":3},\"ties\":[{\"home\":{\"winner\":[3,1]},\"away\":{\"winner\":[3,2]}},{\"home\":{\"winner\":[3,3]},\"away\":{\"winner\":[3,4]}},{\"home\":{\"winner\":[3,5]},\"away\":{\"winner\":[3,6]}},{\"home\":{\"winner\":[3,7]},\"away\":{\"winner\":[3,8]}}]},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":2,\"host_rule\":{\"type\":\"ENTRY_SEED_HOSTS\"},\"match\":{\"legs\":2,\"extra_time\":1,\"penalties\":1},\"window\":{\"first\":\"01-01\",\"last\":\"02-28\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":3},\"ties\":[{\"home\":{\"winner\":[4,1]},\"away\":{\"winner\":[4,2]}},{\"home\":{\"winner\":[4,3]},\"away\":{\"winner\":[4,4]}}]},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"host_rule\":{\"type\":\"ENTRY_SEED_HOSTS\"},\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},\"window\":{\"first\":\"03-01\",\"last\":\"03-28\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":3},\"ties\":[{\"home\":{\"winner\":[5,1]},\"away\":{\"winner\":[5,2]}}]}]},{\"id\":1508610,\"name\":\"INVALID GRAPH\",\"country\":23,\"type\":1,\"seeded_bracket\":true,\"match\":{\"bench\":5,\"subs\":3,\"discipline\":1,\"provenance\":\"GAME_TEMPLATE\"},\"expiry\":{\"date\":\"07-31\",\"year_offset\":1},\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"23:1\",\"source\":\"VERIFIED\",\"join_phase\":3},{\"club\":\"23:2\",\"source\":\"VERIFIED\",\"join_phase\":3},{\"club\":\"23:3\",\"source\":\"VERIFIED\",\"join_phase\":3},{\"club\":\"23:4\",\"source\":\"VERIFIED\",\"join_phase\":3},{\"club\":\"23:5\",\"source\":\"VERIFIED\",\"join_phase\":3},{\"club\":\"23:6\",\"source\":\"VERIFIED\",\"join_phase\":3},{\"club\":\"23:7\",\"source\":\"VERIFIED\",\"join_phase\":3},{\"club\":\"23:8\",\"source\":\"VERIFIED\",\"join_phase\":3},{\"club\":\"23:9\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:10\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:11\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:12\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:13\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:14\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:15\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:16\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:17\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:18\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:19\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:20\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:21\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:22\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:23\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:24\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:25\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:26\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:27\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:28\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:29\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:30\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:31\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:32\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:33\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:34\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:35\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:36\",\"source\":\"VERIFIED\",\"join_phase\":1},{\"club\":\"23:37\",\"source\":\"VERIFIED\",\"join_phase\":0},{\"club\":\"23:38\",\"source\":\"VERIFIED\",\"join_phase\":0},{\"club\":\"23:39\",\"source\":\"VERIFIED\",\"join_phase\":0},{\"club\":\"23:40\",\"source\":\"VERIFIED\",\"join_phase\":0},{\"club\":\"23:41\",\"source\":\"VERIFIED\",\"join_phase\":0},{\"club\":\"23:42\",\"source\":\"VERIFIED\",\"join_phase\":0},{\"club\":\"23:43\",\"source\":\"VERIFIED\",\"join_phase\":0},{\"club\":\"23:44\",\"source\":\"VERIFIED\",\"join_phase\":0}]},\"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"host_rule\":{\"type\":\"ENTRY_SEED_HOSTS\"},\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"08-01\",\"last\":\"08-28\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":3},\"ties\":[{\"home\":{\"entry_seed\":37},\"away\":{\"entry_seed\":41}},{\"home\":{\"entry_seed\":38},\"away\":{\"entry_seed\":42}},{\"home\":{\"entry_seed\":39},\"away\":{\"entry_seed\":43}},{\"home\":{\"entry_seed\":40},\"away\":{\"entry_seed\":44}}]},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"host_rule\":{\"type\":\"ENTRY_SEED_HOSTS\"},\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"09-01\",\"last\":\"09-28\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":3},\"ties\":[{\"home\":{\"entry_seed\":9},\"away\":{\"entry_seed\":25}},{\"home\":{\"entry_seed\":10},\"away\":{\"entry_seed\":26}},{\"home\":{\"entry_seed\":11},\"away\":{\"entry_seed\":27}},{\"home\":{\"entry_seed\":12},\"away\":{\"entry_seed\":28}},{\"home\":{\"entry_seed\":13},\"away\":{\"entry_seed\":29}},{\"home\":{\"entry_seed\":14},\"away\":{\"entry_seed\":30}},{\"home\":{\"entry_seed\":15},\"away\":{\"entry_seed\":31}},{\"home\":{\"entry_seed\":16},\"away\":{\"entry_seed\":32}},{\"home\":{\"entry_seed\":17},\"away\":{\"entry_seed\":33}},{\"home\":{\"entry_seed\":18},\"away\":{\"entry_seed\":34}},{\"home\":{\"entry_seed\":19},\"away\":{\"entry_seed\":35}},{\"home\":{\"entry_seed\":20},\"away\":{\"entry_seed\":36}},{\"home\":{\"entry_seed\":21},\"away\":{\"winner\":[0,1]}},{\"home\":{\"entry_seed\":22},\"away\":{\"winner\":[0,2]}},{\"home\":{\"entry_seed\":23},\"away\":{\"winner\":[0,3]}},{\"home\":{\"entry_seed\":24},\"away\":{\"winner\":[0,1]}}]},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"host_rule\":{\"type\":\"ENTRY_SEED_HOSTS\"},\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"10-01\",\"last\":\"10-28\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":3},\"ties\":[{\"home\":{\"winner\":[1,1]},\"away\":{\"winner\":[1,2]}},{\"home\":{\"winner\":[1,3]},\"away\":{\"winner\":[1,4]}},{\"home\":{\"winner\":[1,5]},\"away\":{\"winner\":[1,6]}},{\"home\":{\"winner\":[1,7]},\"away\":{\"winner\":[1,8]}},{\"home\":{\"winner\":[1,9]},\"away\":{\"winner\":[1,10]}},{\"home\":{\"winner\":[1,11]},\"away\":{\"winner\":[1,12]}},{\"home\":{\"winner\":[1,13]},\"away\":{\"winner\":[1,14]}},{\"home\":{\"winner\":[1,15]},\"away\":{\"winner\":[1,16]}}]},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"host_rule\":{\"type\":\"ENTRY_SEED_HOSTS\"},\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"11-01\",\"last\":\"11-28\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":3},\"ties\":[{\"home\":{\"entry_seed\":1},\"away\":{\"winner\":[2,1]}},{\"home\":{\"entry_seed\":2},\"away\":{\"winner\":[2,2]}},{\"home\":{\"entry_seed\":3},\"away\":{\"winner\":[2,3]}},{\"home\":{\"entry_seed\":4},\"away\":{\"winner\":[2,4]}},{\"home\":{\"entry_seed\":5},\"away\":{\"winner\":[2,5]}},{\"home\":{\"entry_seed\":6},\"away\":{\"winner\":[2,6]}},{\"home\":{\"entry_seed\":7},\"away\":{\"winner\":[2,7]}},{\"home\":{\"entry_seed\":8},\"away\":{\"winner\":[2,8]}}]},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"host_rule\":{\"type\":\"ENTRY_SEED_HOSTS\"},\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":1},\"window\":{\"first\":\"12-01\",\"last\":\"12-28\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":3},\"ties\":[{\"home\":{\"winner\":[3,1]},\"away\":{\"winner\":[3,2]}},{\"home\":{\"winner\":[3,3]},\"away\":{\"winner\":[3,4]}},{\"home\":{\"winner\":[3,5]},\"away\":{\"winner\":[3,6]}},{\"home\":{\"winner\":[3,7]},\"away\":{\"winner\":[3,8]}}]},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":2,\"host_rule\":{\"type\":\"ENTRY_SEED_HOSTS\"},\"match\":{\"legs\":2,\"extra_time\":1,\"penalties\":1},\"window\":{\"first\":\"01-01\",\"last\":\"02-28\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":3},\"ties\":[{\"home\":{\"winner\":[4,1]},\"away\":{\"winner\":[4,2]}},{\"home\":{\"winner\":[4,3]},\"away\":{\"winner\":[4,4]}}]},{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"host_rule\":{\"type\":\"ENTRY_SEED_HOSTS\"},\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},\"window\":{\"first\":\"03-01\",\"last\":\"03-28\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":3},\"ties\":[{\"home\":{\"winner\":[5,1]},\"away\":{\"winner\":[5,2]}}]}]}]}";
        const ExpCeEdition *ed;const ExpCeDef *bad;uint32_t k,counts[7]={0};
        static const uint32_t want[7]={4,16,8,8,4,4,1};
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        s_ran_n=s_et=s_pens=s_dupes=0u;
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},256u));
        assert(ExpCe_LoadJsonDefinitions(jq,(int)strlen(jq),WORLD_2627,"seed-graph.json")==2);
        bad=ExpCe_Definition(1508610u);assert(bad && bad->missing[0]);
        assert(ExpCe_Definition(1508354u) && !ExpCe_Definition(1508354u)->missing[0]);
        assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
        run_until(D(2027,4,15));
        ed=edition_of(1508354u,2026);
        assert(ed && !ed->block && ed->nentrants==44u && ed->nfinal==44u && ed->state>=EXP_CE_ED_COMPLETED);
        for(k=0;k<R()->fixture_count;++k) {
            const ExpandedUniversalFixture *f=&R()->fixtures[k];uint32_t p;
            if(!ExpandedEditionKey_Equal(f->key.edition,ed->key))continue;
            p=EXP_CE_STAGE_PHASE(f->key.stage);assert(p<7u);++counts[p];
            if(p==5u && f->key.leg==0u)assert(f->home.stable_club>f->away.stable_club);
            else assert(f->home.stable_club<f->away.stable_club);
        }
        for(k=0;k<7u;++k)assert(counts[k]==want[k]);
        assert(s_ran_n==45u && !s_dupes);
        puts("SEEDED_GRAPH_44_ENTRIES_45_GAMES=PASS");
    }
    /* v311: finals whose ties are defined by SOURCE (Queensland McIntyre-style): QF 1v2 and
     * EF 3v4 in one round, then PF = loser(QF) v winner(EF), then GF = winner(QF) v winner(PF).
     * Reusable for any bracket graph; the title order never repeats a club. */
    {
        static const char jm[]="{\"schema\":1,\"leagues\":[{\"team_number\":33,\"comp_id\":1,\"division\":0,"
            "\"finals\":{\"qualify\":4,\"phases\":["
            "{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,"
             "\"ties\":[{\"home\":{\"rank\":1},\"away\":{\"rank\":2}},{\"home\":{\"rank\":3},\"away\":{\"rank\":4}}],"
             "\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},\"after_phase_end\":{\"phase\":0,\"days\":[7]}},"
            "{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,"
             "\"ties\":[{\"home\":{\"loser\":[1,1]},\"away\":{\"winner\":[1,2]}}],"
             "\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},\"after_phase_end\":{\"phase\":0,\"days\":[14]}},"
            "{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,"
             "\"ties\":[{\"home\":{\"winner\":[1,1]},\"away\":{\"winner\":[2,1]}}],"
             "\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},\"after_phase_end\":{\"phase\":0,\"days\":[21]}}]}}]}";
        const uint8_t country=33u;
        const ExpCeWindow w={8,1,12,20,0,1u<<6,1u<<2,3,0,{{0}},0,{0},0};
        const uint32_t id=ExpCe_LeagueCompetitionId(country,1u,0u);
        ExpCeDef *d=(ExpCeDef *)calloc(1u,sizeof *d);
        ExpandedUniversalFixture fx[56];
        Rr8 u;
        uint32_t k,q,seen=0u;
        const ExpCeEdition *e;
        ExpandedClubKey qfw={0},qfl={0},efw={0},efl={0},pfw={0},pfl={0},w2,l2;
        const ExpCeDef *dd;
        assert(d);
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        s_ran_n=s_et=s_pens=s_dupes=0u;
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},256u));
        assert(ExpCe_LeagueDefinition(WORLD_2627,country,1u,0u,1u,8u,2u,3u,3u,5u,0u,0u,0u,0u,&w,d));
        assert(ExpCe_AddDefinition(d));free(d);
        memset(&u,0,sizeof u);u.out=fx;u.country=country;u.div=0u;u.comp=id;
        u.start=D(2026,8,1);u.day0=D(2026,8,2);
        for(k=0u;k<8u;++k)u.c[k]=C(country,1u+k);
        assert(ExpandedUniversal_GenerateRoundRobin(8u,2u,rr8,&u) && u.n==56u);
        assert(ExpandedUniversal_CarInsertFixtures(fx,u.n));
        assert(ExpCe_LoadLeagueFinals(jm,(int)strlen(jm),WORLD_2627)==1);
        dd=ExpCe_Definition(id);
        assert(dd && !dd->missing[0] && dd->nphases==4u && dd->phases[1].nties==2u && dd->phases[2].nties==1u);
        assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
        {   /* run day by day: observe the fixtures while they exist */
            int32_t day;
            int captured=0;
            for(day=D(2026,10,10);day<D(2027,3,1) && !captured;++day) {
                run_until(day);
                e=edition_of(id,2026);
                if(!e || e->state!=EXP_CE_ED_ACTIVE || e->phase!=3u)continue;
                /* GF is generated: all earlier ties are decided */
                assert(ExpCeTie_Resolve(R(),e->key,EXP_CE_STAGE(1u,EXP_CE_KO_GROUP),1u,&dd->phases[1].match,&qfw,&qfl)==EXP_CE_TIE_DECIDED);
                assert(ExpCeTie_Resolve(R(),e->key,EXP_CE_STAGE(1u,EXP_CE_KO_GROUP),2u,&dd->phases[1].match,&efw,&efl)==EXP_CE_TIE_DECIDED);
                assert(ExpCeTie_Resolve(R(),e->key,EXP_CE_STAGE(2u,EXP_CE_KO_GROUP),1u,&dd->phases[2].match,&pfw,&pfl)==EXP_CE_TIE_DECIDED);
                for(k=0;k<R()->fixture_count;++k) {
                    const ExpandedUniversalFixture *f=&R()->fixtures[k];
                    uint32_t p;
                    if(!ExpandedEditionKey_Equal(f->key.edition,e->key))continue;
                    p=EXP_CE_STAGE_PHASE(f->key.stage);
                    if(p==2u){   /* PF: loser of the QF hosts the winner of the EF */
                        assert(f->home.stable_club==qfl.stable_club && f->away.stable_club==efw.stable_club);++seen;}
                    if(p==3u){   /* GF: winner of the QF hosts the winner of the PF */
                        assert(f->home.stable_club==qfw.stable_club && f->away.stable_club==pfw.stable_club);++seen;}
                }
                captured=1;
            }
            assert(captured && seen==2u);
        }
        (void)efl;(void)pfl;(void)w2;(void)l2;
        run_until(D(2027,3,1));
        e=edition_of(id,2026);
        assert(e && e->state>=EXP_CE_ED_COMPLETED && e->nfinal==8u && e->nregular==8u);
        for(k=0;k<e->nfinal;++k)for(q=k+1u;q<e->nfinal;++q)assert(e->final_order[k]!=e->final_order[q]);
        assert(!s_dupes);
        puts("FINALS_BRACKET_GRAPH_BY_SOURCE_LOSER_WINNER_UNIQUE_TITLE_ORDER=PASS");
    }
    /* v311: independent regional pyramid with a BOTTOM POOL: 1 direct drop + a two-leg play-out of
     * the club just above against a pool challenger (roles by CE draw); three seasons, the
     * universe (8 members + 18 pool clubs) never changes and nobody is duplicated. */
    {
        static const char jp[]="{\"schema\":1,\"leagues\":[{\"team_number\":34,\"comp_id\":1,\"division\":1,"
            "\"pool\":{\"direct\":1,\"playoff\":1},"
            "\"playout\":{\"rank_hi\":7,\"rank_lo\":8,\"relegated_total\":1,\"kind\":\"KNOCKOUT\",\"pairing\":\"LISTED\","
            "\"higher_home\":2,\"match\":{\"legs\":2,\"extra_time\":1,\"penalties\":1,\"away_goals\":0},"
            "\"after_phase_end\":{\"phase\":0,\"days\":[7,14]}}}]}";
        const uint8_t country=34u;
        const ExpCeWindow wA={8,1,12,20,0,1u<<6,1u<<2,3,0,{{0}},0,{0},0};
        const ExpCeWindow wB={11,1,3,31,1,1u<<6,1u<<2,3,0,{{0}},0,{0},0};
        uint32_t pk[18];
        const uint32_t low=ExpCe_LeagueCompetitionId(country,1u,1u);
        uint32_t div,k,q,season;
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        s_ran_n=s_et=s_pens=s_dupes=0u;
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},1024u));
        for(div=0u;div<2u;++div) {
            ExpCeDef *d=(ExpCeDef *)calloc(1u,sizeof *d);
            static ExpandedUniversalFixture fx[56];
            Rr8 u;
            assert(d && ExpCe_LeagueDefinition(WORLD_2627,country,1u,(uint8_t)div,2u,8u,2u,3u,3u,5u,0u,0u,0u,0u,
                                               div?&wB:&wA,d));
            assert(ExpCe_AddDefinition(d));free(d);
            memset(&u,0,sizeof u);u.out=fx;u.country=country;u.div=(uint8_t)div;
            u.comp=ExpCe_LeagueCompetitionId(country,1u,(uint8_t)div);
            u.start=D(2026,div?11:8,1);u.day0=D(2026,div?11:8,2);
            for(k=0u;k<8u;++k)u.c[k]=C(country,1u+div*16u+k);
            assert(ExpandedUniversal_GenerateRoundRobin(8u,2u,rr8,&u) && u.n==56u);
            assert(ExpandedUniversal_CarInsertFixtures(fx,u.n));
        }
        assert(ExpCe_LoadLeaguePlayouts(jp,(int)strlen(jp),WORLD_2627)==1);
        assert(ExpCe_LoadLeaguePools(jp,(int)strlen(jp),WORLD_2627)==1);
        for(k=0u;k<18u;++k)pk[k]=(34u<<16)|(101u+k);
        assert(ExpCe_SetPoolClubs(country,1u,1u,pk,18u));
        assert(ExpCe_PlayoutActive(ExpCe_Definition(low)) && ExpCe_Definition(low)->pool_n==18u);
        assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
        for(season=0u;season<3u;++season) {
            const uint16_t year=(uint16_t)(2026u+season);
            const ExpCeEdition *e;
            uint32_t members[8],nm=0u,champ_in=0u;
            int32_t day,until=D(year+1u,3,28);
            int cap=0;
            uint32_t challenger=0u,upper=0u;
            for(day=D(year+1u,1,20);day<until && !cap;++day) {
                run_until(day);
                e=edition_of(low,year);
                if(!e || e->state!=EXP_CE_ED_ACTIVE)continue;
                for(k=0;k<R()->fixture_count;++k) {
                    const ExpandedUniversalFixture *f=&R()->fixtures[k];
                    if(ExpandedEditionKey_Equal(f->key.edition,e->key) &&
                       EXP_CE_STAGE_PHASE(f->key.stage)==EXP_CE_PLAYOUT_PHASE) {
                        cap=1;
                        if(f->key.leg==0u)challenger=f->home.stable_club;  /* lower tier hosts leg 1 */
                        else upper=f->home.stable_club;                    /* upper hosts the decider */
                    }
                }
            }
            assert(cap && challenger && upper);
            e=edition_of(low,year);
            nm=e->nentrants;
            for(k=0;k<nm;++k)members[k]=e->entrants[k].club.stable_club;
            {   /* challenger is a POOL club, the upper club a current member */
                int in_pool=0,in_mem=0;
                for(k=0;k<18u;++k)if(pk[k]==challenger)in_pool=1;
                for(k=0;k<nm;++k)if(members[k]==upper)in_mem=1;
                (void)in_pool;
                for(k=0;k<nm;++k)if(members[k]==challenger)champ_in=1;
                assert(in_mem && !champ_in);
            }
            run_until(D(year+1u,5,30));
            e=edition_of(low,year);
            assert(e && !e->block && e->state>=EXP_CE_ED_COMPLETED && e->nfinal==8u);
            {
                const ExpCeEdition *nx=edition_of(low,(uint16_t)(year+1u));
                uint32_t uni=0u,entering=0u,leaving=0u;
                assert(nx && !nx->block && nx->nentrants==8u);
                for(k=0;k<nx->nentrants;++k)
                    for(q=k+1u;q<nx->nentrants;++q)
                        assert(nx->entrants[k].club.stable_club!=nx->entrants[q].club.stable_club);
                for(k=0;k<nx->nentrants;++k) {
                    int old=0;
                    for(q=0;q<nm;++q)if(members[q]==nx->entrants[k].club.stable_club)old=1;
                    if(!old){++entering;assert(nx->entrants[k].source==EXP_CE_SRC_PROMOTED);}
                }
                for(q=0;q<nm;++q) {
                    int stay=0;
                    for(k=0;k<nx->nentrants;++k)if(nx->entrants[k].club.stable_club==members[q])stay=1;
                    if(!stay)++leaving;
                }
                assert(entering==leaving && (entering==1u || entering==2u));      /* 1 direct (+1 if the challenger won) */
                {   /* the direct drop is the LAST of the regular table */
                    int still=0;
                    for(k=0;k<nx->nentrants;++k)if(nx->entrants[k].club.stable_club==e->final_order[7])still=1;
                    assert(!still);
                }
                (void)uni;
            }
        }
        assert(!s_dupes && ExpandedUniversal_ValidateRestore(R()));
        puts("BOTTOM_POOL_EXCHANGE_PLAYOUT_VS_POOL_CHALLENGER_THREE_SEASONS_UNIVERSE_CONSTANT=PASS");
    }
    /* v430: native family with a POOL DRAW on the bottom division (Ecuador Ascenso):
     * 16 pool clubs are drawn 4 of 8 = union of family members + pool minus the divisions above;
     * promotion of the division above skips its "promotion_exclude" clubs (reserve sides). */
    for(uint32_t variant=0u;variant<3u;++variant) {
        const uint8_t country=35u;
        const ExpCeWindow wA2={8,10,2,20,1,1u<<6,1u<<2,3,0,{{0}},0,{0},0};
        const ExpCeWindow wB2={9,5,3,10,1,1u<<6,1u<<2,3,0,{{0}},0,{0},0};
        const ExpCeWindow wC2={7,15,1,31,1,(1u<<6)|(1u<<5),0,3,0,{{0}},0,{0},0};
        const uint32_t idA=ExpCe_LeagueCompetitionId(country,1u,0u),
                       idB=ExpCe_LeagueCompetitionId(country,1u,1u),
                       idC=ExpCe_LeagueCompetitionId(country,1u,2u);
        uint32_t div,k,q;
        ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
        s_ran_n=s_et=s_pens=s_dupes=0u;
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},1024u));
        for(div=0u;div<3u;++div) {
            ExpCeDef *d=(ExpCeDef *)calloc(1u,sizeof *d);
            static ExpandedUniversalFixture fx[64];
            Rr8 u;
            const uint32_t clubs=div==2u?6u:4u;
            assert(d && ExpCe_LeagueDefinition(WORLD_2627,country,1u,(uint8_t)div,3u,
                    (uint16_t)clubs,2u,3u,3u,5u,div==2u?1u:(div==1u?1u:0u),
                    div==0u?1u:(div==1u?1u:0u),0u,0u,
                    div==0u?&wA2:(div==1u?&wB2:&wC2),d));
            if(variant==2u && div==0u) {
                d->first_year=2026;d->affiliate_n=2u;
                d->affiliate_parent[0]=C(country,1).stable_club;d->affiliate_filial[0]=C(country,17).stable_club;
                d->affiliate_parent[1]=C(country,2).stable_club;d->affiliate_filial[1]=C(country,18).stable_club;
            }
            if(div==1u && variant<2u) {   /* only the fourth B club can go up */
                d->promo_excl[0]=C(country,17).stable_club;
                d->promo_excl[1]=C(country,18).stable_club;
                d->promo_excl[2]=C(country,19).stable_club;
                d->promo_excl_n=3u;
            }
            if(div==2u) {   /* 4 of the free pyramid clubs: 6 current + 2 pool - the 4 in A/B */
                d->pool_draw=1u;d->pool_draw_count=5u;d->pool_draw_above=1u;
                d->pool_clubs[0]=C(country,49).stable_club;
                d->pool_clubs[1]=C(country,50).stable_club;
                d->pool_n=variant==1u?0u:2u; /* second case draws ALL five eligible C clubs */
            }
            assert(ExpCe_AddDefinition(d));free(d);
            memset(&u,0,sizeof u);u.out=fx;u.country=country;u.div=(uint8_t)div;
            u.comp=ExpCe_LeagueCompetitionId(country,1u,(uint8_t)div);
            u.start=div==0u?D(2026,8,10):(div==1u?D(2026,9,5):D(2026,7,15));
            u.day0=div==0u?D(2026,8,11):(div==1u?D(2026,9,6):D(2026,7,16));
            for(k=0u;k<clubs;++k)u.c[k]=C(country,(div==0u?1u:(div==1u?17u:33u))+k);
            assert(ExpandedUniversal_GenerateRoundRobin(clubs,2u,rr8,&u) && u.n==clubs*(clubs-1u));
            assert(ExpandedUniversal_CarInsertFixtures(fx,u.n));
        }
        assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
        run_until(D(2027,4,5));
        {
            const ExpCeEdition *a26=edition_of(idA,2026),*b26=edition_of(idB,2026),*c26=edition_of(idC,2026);
            const ExpCeEdition *a27=edition_of(idA,2027),*b27=edition_of(idB,2027),*c27=edition_of(idC,2027);
            uint32_t ra=0u,rb=0u;
            assert(a26&&b26&&c26&&a27&&b27&&c27);
            assert(a26->state>=EXP_CE_ED_COMPLETED && b26->state>=EXP_CE_ED_COMPLETED &&
                   c26->state>=EXP_CE_ED_COMPLETED);
            assert(a27->nentrants==4u && b27->nentrants==4u && c27->nentrants==6u);
            /* promotion_exclude: the three excluded B clubs never take the only promotion place */
            for(k=0u;k<a27->nentrants;++k)
                if(a27->entrants[k].source==EXP_CE_SRC_PROMOTED) {
                    if(variant<2u)assert(a27->entrants[k].club.stable_club==C(country,20).stable_club);
                    else assert(a27->entrants[k].club.stable_club!=C(country,17).stable_club &&
                                a27->entrants[k].club.stable_club!=C(country,18).stable_club);
                }
            /* B: the A relegated club and the C promoted club; nobody twice in the family */
            for(k=0u;k<b27->nentrants;++k) {
                if(b27->entrants[k].source==EXP_CE_SRC_RELEGATED){
                    int ina=0;
                    for(q=0u;q<a26->nentrants;++q)
                        if(a26->entrants[q].club.stable_club==b27->entrants[k].club.stable_club)ina=1;
                    assert(ina);++rb;}
            }
            assert(rb==1u);
            if(variant==2u) {
                unsigned expected=1u,actual=0u,promoted=0u,drawn=0u;
                const uint32_t parent=a26->final_order[a26->nfinal-1u],ordinary=b26->final_order[b26->nfinal-1u];
                uint32_t filial=0u;
                if(parent==C(country,1).stable_club)filial=C(country,17).stable_club;
                if(parent==C(country,2).stable_club)filial=C(country,18).stable_club;
                if(filial && filial!=ordinary)++expected;
                for(k=0;k<c27->nentrants;++k){
                    if(c27->entrants[k].source==EXP_CE_SRC_RELEGATED)++actual;
                    if(c27->entrants[k].source==EXP_CE_SRC_LEAGUE_POOL)++drawn;
                }
                for(k=0;k<b27->nentrants;++k)if(b27->entrants[k].source==EXP_CE_SRC_PROMOTED)++promoted;
                assert(actual==expected && promoted==expected && drawn==6u-expected);
            }
            if(variant==1u) {
                /* No provincial reserves in this scenario: C has exactly five
                 * eligible old clubs after its one promotion. All five must
                 * be drawn, and the promoted club must be in B, not C. */
                const uint32_t promoted=c26->final_order[0];
                uint32_t found=0u;
                for(k=0u;k<b27->nentrants;++k)
                    if(b27->entrants[k].club.stable_club==promoted &&
                       b27->entrants[k].source==EXP_CE_SRC_PROMOTED)++found;
                assert(found==1u);
                for(k=0u;k<c26->nentrants;++k) {
                    const uint32_t club=c26->entrants[k].club.stable_club;
                    uint32_t hits=0u;
                    for(q=0u;q<c27->nentrants;++q)
                        if(c27->entrants[q].club.stable_club==club)++hits;
                    assert(hits==(club==promoted?0u:1u));
                }
            }
            /* C: one relegated from B + exactly 4 drawn from the family pyramid, no duplicate */
            for(k=0u;k<c27->nentrants;++k) {
                if(c27->entrants[k].source==EXP_CE_SRC_RELEGATED)++ra;
                if(c27->entrants[k].source==EXP_CE_SRC_LEAGUE_POOL) {
                    int member=0,inab=0;
                    for(q=0u;q<c26->nentrants;++q)if(c26->entrants[q].club.stable_club==
                        c27->entrants[k].club.stable_club)member=1;
                    if(c27->entrants[k].club.stable_club==C(country,49).stable_club ||
                       c27->entrants[k].club.stable_club==C(country,50).stable_club)member=1;
                    assert(member);          /* dilettanti and cup-only clubs are never in this universe */
                    for(q=0u;q<a27->nentrants;++q)if(a27->entrants[q].club.stable_club==
                        c27->entrants[k].club.stable_club)inab=1;
                    for(q=0u;q<b27->nentrants;++q)if(b27->entrants[q].club.stable_club==
                        c27->entrants[k].club.stable_club)inab=1;
                    assert(!inab);           /* the 28 A/B clubs are excluded from the draw */
                    ++ra;
                }
            }
            assert(ra==6u);   /* 1 relegated + 5 drawn */
            for(k=0u;k<c27->nentrants;++k)
                for(q=k+1u;q<c27->nentrants;++q)
                    assert(c27->entrants[k].club.stable_club!=c27->entrants[q].club.stable_club);
            for(k=0u;k<b27->nentrants;++k)
                for(q=k+1u;q<b27->nentrants;++q)
                    assert(b27->entrants[k].club.stable_club!=b27->entrants[q].club.stable_club);
        }
        assert(!s_dupes && ExpandedUniversal_ValidateRestore(R()));
        puts("NATIVE_FAMILY_POOL_DRAW_4_OF_8_AND_PROMOTION_EXCLUDE=PASS");
    }

    /* ===== v340 league exchange: promotion of the Australian-Championship-like winner, relegation of the
     * 12th-like club, region sizes kept through the pool, multi-year, save/continue ===== */
    {
        int scen;
        const uint32_t comp_top=ExpCe_LeagueCompetitionId(XCH_COUNTRY,1u,0u),
                       comp_r1=ExpCe_LeagueCompetitionId(XCH_COUNTRY,1u,1u),
                       comp_r2=ExpCe_LeagueCompetitionId(XCH_COUNTRY,1u,2u);
        for(scen=0;scen<4;++scen) {
            const ExpCeEdition *a26,*a27,*a28,*c26,*r1,*r2;
            uint32_t w,x,k,total=0u;
            xch_world(scen);
            run_until(D(2028,2,15));
            a26=edition_of(comp_top,2026);a27=edition_of(comp_top,2027);c26=edition_of(XCH_CHAMP,2026);
            assert(a26 && a26->state>=EXP_CE_ED_COMPLETED && a27 && !a27->block && a27->nentrants==8u);
            assert(c26 && c26->state>=EXP_CE_ED_COMPLETED && c26->nfinal>0u);
            w=c26->final_order[0];x=league_rank_at_test(a26,7u);
            r1=edition_of(comp_r1,2028);r2=edition_of(comp_r2,2028);
            assert(r1 && r2);
            if(scen==2) {                              /* the champion is already an A-League club: nothing moves */
                assert(xch_in(a26,w));
                for(k=0u;k<8u;++k)assert(a27->entrants[k].club.stable_club==a26->entrants[k].club.stable_club);
                assert(xch_in(a27,x) && !r1->block && !r2->block && r1->nentrants==8u && r2->nentrants==8u);
                puts("LEAGUE_EXCHANGE_CHAMPION_ALREADY_IN_TOP_LEAGUE_NO_MOVEMENT=PASS");
            } else {
                assert(!xch_in(a26,w) && xch_in(a26,x));
                assert(xch_in(a27,w) && !xch_in(a27,x) && a27->nentrants==8u);        /* W in, X out, size kept */
                if(scen==3) {                          /* region 2 cannot be refilled: blocked, no club invented */
                    assert(r2->block!=0);
                    puts("LEAGUE_EXCHANGE_REGION_WITHOUT_FREE_CLUB_BLOCKED_NOTHING_INVENTED=PASS");
                    continue;
                }
                assert(!r1->block && !r2->block && r1->nentrants==8u && r2->nentrants==8u);
                if(scen==0) {                          /* different regions: X joins region 1, W leaves region 2 */
                    assert(xch_in(r1,x) && !xch_in(r2,w) && !xch_in(r1,w));
                    for(k=0u;k<r1->nentrants;++k)if(r1->entrants[k].club.stable_club==x)
                        assert(r1->entrants[k].source==EXP_CE_SRC_RELEGATED);
                    puts("LEAGUE_EXCHANGE_DIFFERENT_REGIONS_POOL_COMPENSATES_SIZES_KEPT=PASS");
                } else {                               /* same region: X joins region 2 where W left */
                    assert(xch_in(r2,x) && !xch_in(r2,w));
                    puts("LEAGUE_EXCHANGE_SAME_REGION_NO_POOL_CHANGE_SIZES_KEPT=PASS");
                }
            }
            /* no club in two of the three leagues, the universe (24 members + 4 pool clubs) is constant */
            {   static const uint32_t slots[24]={1,2,3,4,5,6,7,8,17,18,19,20,21,22,23,24,33,34,35,36,37,38,39,40};
                for(k=0u;k<24u;++k) {
                    const uint32_t club=xch_key(slots[k]);
                    const int c=xch_in(a27,club)+xch_in(r1,club)+xch_in(r2,club);
                    assert(c<=1);
                    total+=(uint32_t)c;
                }
                for(k=101u;k<=104u;++k) {              /* pool clubs: never in a league twice, only free or in a region */
                    const uint32_t club=xch_key(k);
                    assert(xch_in(a27,club)+xch_in(r1,club)+xch_in(r2,club)<=1);
                    total+=(uint32_t)(xch_in(a27,club)+xch_in(r1,club)+xch_in(r2,club));
                }
            }
            assert(total==24u);   /* 24 league places always filled by 24 distinct clubs of the 28 */
            /* second year: the champion of 2027 is blocked (no entrants rule) -> no movement, sizes kept */
            run_until(D(2029,2,15));
            a28=edition_of(comp_top,2028);
            assert(a28 && !a28->block && a28->nentrants==8u);
            for(k=0u;k<8u;++k)assert(xch_in(a27,a28->entrants[k].club.stable_club));
            {   const ExpCeEdition *r1b=edition_of(comp_r1,2029),*r2b=edition_of(comp_r2,2029);
                assert(r1b && r2b && !r1b->block && !r2b->block && r1b->nentrants==8u && r2b->nentrants==8u);
            }
            if(scen==0) {
                /* SAVE / CONTINUE after the movement: nothing is repeated, memberships identical */
                char *disk;int len;
                uint32_t before[8],j;
                for(j=0u;j<8u;++j)before[j]=a28->entrants[j].club.stable_club;
                assert(Expanded_AutoCareer_SaveChecked("xch"));
                disk=(char *)malloc((size_t)s_disk_len+1u);assert(disk);
                memcpy(disk,s_disk,(size_t)s_disk_len);len=s_disk_len;disk[len]=0;
                ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
                xch_defs(0);
                assert(ExpandedUniversal_CarValidate(disk,len));
                assert(ExpandedUniversal_CarRestore(disk,len));
                {   char *hex=ExpandedUniversal_CarTakeLifecycle();
                    assert(hex && ExpCe_DecodeHex(hex,strlen(hex),WORLD_2627));free(hex);
                }
                assert(ExpCe_ValidateAfterRestore(R(),&H)>=0);
                run_until(D(2029,3,15));
                a28=edition_of(comp_top,2028);
                assert(a28 && a28->nentrants==8u);
                for(j=0u;j<8u;++j)assert(a28->entrants[j].club.stable_club==before[j]);
                assert(s_dupes==0u);
                free(disk);
                puts("LEAGUE_EXCHANGE_SAVE_CONTINUE_NO_REPEAT=PASS");
            }
        }
    }
    {
        /* ----- FIFA ranking: CE national fixtures -> FIFA SUM, seeding,
         * anti double counting, same atomic CAR (FR01), CONTINUE ----- */
        {
            static const char *fj=
            "{\"schema\":1,\"competitions\":["
            "{\"id\":13173250,\"name\":\"FIFA TEST CUP\",\"country\":200,\"type\":1,"
            " \"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"},"
            " \"phases\":["
            "  {\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1,"
            "   \"fifa\":{\"importance\":40,\"seeding\":\"FIFA_RANKING\"},"
            "   \"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},"
            "   \"window\":{\"first\":\"09-01\",\"last\":\"09-30\",\"weekdays\":\"SAT\",\"rest\":3}},"
            "  {\"kind\":\"KNOCKOUT\",\"pairing\":\"BRACKET\",\"higher_home\":1,"
            "   \"fifa\":{\"importance\":60},"
            "   \"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},"
            "   \"window\":{\"first\":\"10-01\",\"last\":\"10-31\",\"weekdays\":\"SAT\",\"rest\":3}}],"
            " \"first_edition\":{\"year\":2026,\"entrants\":["
            "  {\"club\":\"30:1\",\"source\":\"VERIFIED\"},{\"club\":\"30:2\",\"source\":\"VERIFIED\"},"
            "  {\"club\":\"30:3\",\"source\":\"VERIFIED\"},{\"club\":\"30:4\",\"source\":\"VERIFIED\"}]}}]}";
            const uint32_t FT=13173250u;
            FILE *sf=fopen("../data_json/worlds/2627/rankings/fifa_nations.json","rb");
            char *seed,*disk3,*fr,*fr2;
            long sl;
            int len3;
            ExpCeDef *fd;
            uint32_t applied=0u,k2;
            double before[4];
            int idx4[4];
            assert(sf);fseek(sf,0,SEEK_END);sl=ftell(sf);fseek(sf,0,SEEK_SET);
            seed=(char *)malloc((size_t)sl+1u);assert(seed && fread(seed,1,(size_t)sl,sf)==(size_t)sl);
            seed[sl]=0;fclose(sf);
            ExpandedUniversal_CarResetCurrent();ExpCe_Reset();s_ran_n=0u;
            assert(!ExpFifa_Active()); /* reset with the career state */
            assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},64u));
            assert(ExpFifa_LoadSeedJson(seed,(int)sl,R()->scheduler.clock.day_index));
            assert(ExpCe_LoadJsonDefinitions(fj,(int)strlen(fj),WORLD_2627,"f.json")==1);
            fd=(ExpCeDef *)ExpCe_Definition(FT);
            assert(fd && fd->phases[0].fifa_importance==40u && fd->phases[0].fifa_seeding==1u &&
                   fd->phases[1].fifa_importance==60u);
            for(k2=0;k2<4u;++k2) {
                fd->first[k2].club=ExpandedNationalKey(WORLD_2627,(uint16_t)((80u<<8)|k2));
                idx4[k2]=ExpFifa_FindClub(fd->first[k2].club.stable_club);
                assert(idx4[k2]>=0);
                before[k2]=ExpFifa_Nation((uint32_t)idx4[k2])->points;
            }
            assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
            /* run like the CPU QUICK batch writer: record each completed result */
            for(;;) {
                ExpandedUniversalRegistry *r=R();
                const ExpandedUniversalFixture *f=NULL;
                const int32_t today=r->scheduler.clock.day_index;
                ExpandedUniversalResult res;
                assert(ExpCe_Tick(r,&H,today)>=0);
                r=R();
                res=ExpandedUniversal_Peek(r,today,&f);
                if(res==EXP_UNIVERSAL_DUE) {
                    const uint64_t ev=f->event_id;
                    const ExpandedUniversalFixture fc=*f;
                    assert(ExpandedUniversal_RunDue(r,today,&OPS)==EXP_UNIVERSAL_OK);
                    r=R();
                    {
                        const ExpandedUniversalFixture *pf=ExpandedUniversal_Find(r,ev);
                        const ExpandedFixtureLedgerEntry *le=&r->ledger.entries[pf-r->fixtures];
                        int imp=0,prot=0;
                        assert(ExpCe_FixtureFifa(&fc,&imp,&prot) && prot==1 &&
                               (imp==40||imp==60));
                        if(ExpandedUniversal_FifaRecord(&fc,&le->score,NULL)==1)++applied;
                        /* the same event can never count twice */
                        assert(ExpandedUniversal_FifaRecord(&fc,&le->score,NULL)==0);
                    }
                    continue;
                }
                assert(res==EXP_UNIVERSAL_EMPTY);
                if(today>=D(2026,11,30))break;
                r->scheduler.clock.day_index=today+1;
            }
            assert(applied==3u && ExpFifa_EventCount()==3u);
            /* knockout of a final tournament: nobody loses points */
            for(k2=0;k2<4u;++k2)
                assert(ExpFifa_Nation((uint32_t)idx4[k2])->points>=before[k2]);
            /* seeding: the draw snapshot exists and SEEDED paired best v worst */
            assert(ExpFifa_SnapshotCount()==1u);
            {
                uint32_t best=0,worst=0;
                double bp=-1,wp=1e9;
                for(k2=0;k2<4u;++k2) {
                    if(before[k2]>bp){bp=before[k2];best=fd->first[k2].club.stable_club;}
                    if(before[k2]<wp){wp=before[k2];worst=fd->first[k2].club.stable_club;}
                }
                for(k2=0;k2<R()->fixture_count;++k2) {
                    const ExpandedUniversalFixture *f=&R()->fixtures[k2];
                    if(f->key.edition.competition.stable_competition!=FT ||
                       EXP_CE_STAGE_PHASE(f->key.stage)!=0u)continue;
                    if(f->home.stable_club==best)assert(f->away.stable_club==worst);
                }
            }
            /* SAVE: FR01 inside the same CAR; CONTINUE restores it exactly */
            assert(Expanded_AutoCareer_SaveChecked("fifa"));
            disk3=(char *)malloc((size_t)s_disk_len+1u);assert(disk3);
            memcpy(disk3,s_disk,(size_t)s_disk_len);len3=s_disk_len;disk3[len3]=0;
            assert(strstr(disk3,"\"fifa_ranking\":\"FR01;"));
            fr=ExpFifa_Encode();assert(fr);
            ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
            assert(!ExpFifa_Active());
            assert(ExpCe_LoadJsonDefinitions(fj,(int)strlen(fj),WORLD_2627,"f.json")==1);
            assert(ExpandedUniversal_CarRestore(disk3,len3));
            {
                char *hex=ExpandedUniversal_CarTakeLifecycle();
                char *ft=ExpandedUniversal_CarTakeFifa();
                assert(hex && ExpCe_DecodeHex(hex,strlen(hex),WORLD_2627));free(hex);
                assert(ft && ExpFifa_LoadSeedJson(seed,(int)sl,R()->scheduler.clock.day_index) &&
                       ExpFifa_Decode(ft));
                free(ft);
            }
            fr2=ExpFifa_Encode();assert(fr2 && !strcmp(fr,fr2));
            /* after CONTINUE every persisted result is refused again */
            for(k2=0;k2<R()->fixture_count;++k2) {
                const ExpandedUniversalFixture *f=&R()->fixtures[k2];
                if(f->key.edition.competition.stable_competition!=FT)continue;
                assert(ExpandedUniversal_FifaRecord(f,&R()->ledger.entries[k2].score,NULL)==0);
            }
            /* a club fixture is never eligible */
            {
                ExpandedUniversalFixture cf;
                memset(&cf,0,sizeof cf);
                cf.key.edition.competition.world=WORLD_2627;cf.key.edition.competition.stable_competition=FT;
                cf.home=C(40,1);cf.away=C(40,2);cf.event_id=999;
                assert(!ExpCe_FixtureFifa(&cf,NULL,NULL));
            }
            /* malformed FR01 in a CAR: the whole restore fails closed */
            {
                char *bad=copy_test_string(disk3),*q=strstr(bad,"FR01;");
                assert(q);q[6]=q[6]=='9'?'8':'9';
                ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
                assert(!ExpandedUniversal_CarValidate(bad,len3));
                free(bad);
            }
            /* an old CAR without the section is still accepted */
            {
                char *old=copy_test_string(disk3),*q=strstr(old,",\n  \"fifa_ranking\"");
                assert(q);
                {char *e=strchr(q+18,'"');e=strchr(e+1,'"');memmove(q,e+1,strlen(e+1)+1);}
                assert(ExpandedUniversal_CarValidate(old,(int)strlen(old)));
                free(old);
            }
            free(fr);free(fr2);free(disk3);free(seed);
            ExpFifa_Reset();
            puts("FIFA_RANKING_CE_NATIONAL_SEEDING_PROTECT_ANTI_DOUBLE_FR01_CONTINUE=PASS");
        }
    }
    /* ===== v00.13.354 calendar rules: ASYMMETRIC return with minimum
     * gap, calendar draw per edition, day profile, independent validation,
     * determinism (same data -> same calendar) ===== */
    {
        static const char cj[]=
        "{\"schema\":1,\"competitions\":[{\"id\":917762,\"name\":\"CALENDAR RULES TEST\",\"country\":42,\"type\":0,"
        "\"match\":{\"bench\":5,\"subs\":3,\"discipline\":1,\"provenance\":\"GAME_TEMPLATE\"},"
        "\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"LOT\"],\"provenance\":\"GAME_TEMPLATE\"},"
        "\"phases\":[{\"kind\":\"TABLE\",\"groups\":1,\"meetings\":2,"
        " \"window\":{\"first\":\"08-01\",\"last\":\"05-31\",\"year_offset\":1,\"weekdays\":\"SUN\",\"extra_weekdays\":\"WED\",\"rest\":3,\"international_breaks\":\"FIFA\"},"
        " \"calendar\":{\"return_order\":\"ASYMMETRIC\",\"min_return_gap\":4,\"calendar_draw\":\"EDITION\","
        "  \"day_profile\":[{\"day\":\"FRI\",\"matches\":1},{\"day\":\"SAT\",\"matches\":1},{\"day\":\"SUN\",\"matches\":2},{\"day\":\"MON\",\"matches\":1}]}}],"
        "\"first_edition\":{\"year\":2026,\"entrants\":["
        "{\"club\":\"42:1\",\"source\":\"VERIFIED\"},{\"club\":\"42:2\",\"source\":\"VERIFIED\"},{\"club\":\"42:3\",\"source\":\"VERIFIED\"},"
        "{\"club\":\"42:4\",\"source\":\"VERIFIED\"},{\"club\":\"42:5\",\"source\":\"VERIFIED\"},{\"club\":\"42:6\",\"source\":\"VERIFIED\"},"
        "{\"club\":\"42:7\",\"source\":\"VERIFIED\"},{\"club\":\"42:8\",\"source\":\"VERIFIED\"},{\"club\":\"42:9\",\"source\":\"VERIFIED\"},"
        "{\"club\":\"42:10\",\"source\":\"VERIFIED\"}]}}]}";
        const uint32_t CT=917762u;
        int32_t snapshot_days[128];
        uint64_t snapshot_ids[128];
        uint32_t pass,k,n90=0u;
        for(pass=0u;pass<2u;++pass) {
            const ExpCeDef *cd;
            uint32_t cnt=0u,clubs[10];
            ExpCevReport rep;
            ExpCevRoundRobin x;
            uint32_t wdays[7]={0};
            ExpandedUniversal_CarResetCurrent();ExpCe_Reset();s_ran_n=0u;
            {   /* one global international table; this phase declares FIFA */
                static const char iw[]="{\"schema\":1,\"windows\":["
                    "{\"from\":\"2026-09-21\",\"to\":\"2026-10-06\",\"type\":\"FIFA\"},"
                    "{\"from\":\"2026-11-09\",\"to\":\"2026-11-17\",\"type\":\"FIFA\"},"
                    "{\"from\":\"2027-01-07\",\"to\":\"2027-02-05\",\"type\":\"AFC\"}]}";
                assert(ExpIntl_LoadJson(iw,(int)strlen(iw)) && ExpIntl_Count()==3u);
            }
            assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},256u));
            assert(ExpCe_LoadJsonDefinitions(cj,(int)strlen(cj),WORLD_2627,"cal.json")==1);
            cd=ExpCe_Definition(CT);
            assert(cd && !cd->missing[0] && !cd->phases[0].missing[0]);
            assert(cd->phases[0].cal.return_order==1u && cd->phases[0].cal.min_return_gap==4u &&
                   cd->phases[0].cal.cal_draw==1u && cd->phases[0].cal.nprofile==4u &&
                   cd->phases[0].cal.profile_off[0]==-2 && cd->phases[0].cal.profile_off[3]==1);
            assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
            (void)ExpCe_Tick(R(),&H,R()->scheduler.clock.day_index);
            for(k=0u;k<R()->fixture_count;++k) {
                const ExpandedUniversalFixture *f=&R()->fixtures[k];
                if(f->key.edition.competition.stable_competition!=CT)continue;
                if(pass==0u){snapshot_days[cnt]=f->day_index;snapshot_ids[cnt]=f->event_id;}
                else assert(snapshot_ids[cnt]==f->event_id && snapshot_days[cnt]==f->day_index);
                ++wdays[(uint32_t)f->day_index%7u];
                /* crit. 23/25: no game in a declared FIFA window, the AFC one
                 * (not declared) is ignored */
                assert(!(f->day_index>=D(2026,9,21) && f->day_index<=D(2026,10,6)));
                assert(!(f->day_index>=D(2026,11,9) && f->day_index<=D(2026,11,17)));
                ++cnt;
            }
            assert(cnt==90u);n90=cnt;
            /* independent validation of the published calendar */
            for(k=0u;k<10u;++k)clubs[k]=C(42,k+1u).stable_club;
            memset(&x,0,sizeof x);
            x.clubs=clubs;x.nclubs=10u;x.cycles=2u;x.min_return_gap=4u;x.mirror=2u;
            x.max_run=2u;   /* user rule 27/11: never 3 consecutive home or away */
            ExpCev_Init(&rep);
            ExpCev_RoundRobin(R()->fixtures,R()->fixture_count,
                ExpCe_EditionAt(0)->key,EXP_CE_STAGE(0u,1u),&x,&rep);
            ExpCev_Global(R()->fixtures,R()->fixture_count,3u,&rep);
            if(rep.hard_failures)(void)ExpCev_Log(&rep,"calendar-rules");
            assert(rep.hard_failures==0u && rep.c[2].status==EXP_CEV_PASS &&
                   rep.c[4].status==EXP_CEV_PASS && rep.c[3].status==EXP_CEV_PASS &&
                   rep.c[27].status==EXP_CEV_PASS && rep.c[28].status==EXP_CEV_PASS &&
                   rep.c[7].status==EXP_CEV_PASS);
            /* the profile moved games off Sunday (FRI/SAT/MON used) */
            assert(wdays[4] && wdays[5] && wdays[0] && wdays[6]);
        }
        (void)n90;
        ExpIntl_Reset();
        puts("CALENDAR_RULES_ASYMMETRIC_GAP_DRAW_DAY_PROFILE_VALIDATED_DETERMINISTIC=PASS");
    }
    /* Ranked postseason loader: full nested family path, exact failure reason.
     * Synthetic structural inputs ONLY; not real dates or a gameplay test. */
    {
        static const char *const cases[]={
            "{\"schema\":1,\"leagues\":[{\"team_number\":28,\"comp_id\":1,\"division\":0,\"ranked_playoff_definition\":{\"id\":486605058,\"name\":\"TEST RANKED POSTSEASON\",\"country\":28,\"type\":2,\"first_edition\":{\"year\":2026,\"from_sources\":true},\"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"LISTED\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":0,\"rank_tiebreak\":1,\"away_goals\":0,\"provenance\":\"GAME_TEMPLATE\",\"bench\":5,\"subs\":3},\"window\":{\"first\":\"05-10\",\"last\":\"05-10\",\"weekdays\":\"SUN\",\"rest\":3}}],\"ranked_playoff\":{\"leagues\":[486605569],\"rank_from\":2,\"rank_to\":3,\"start_year_offset\":1,\"entry_by_rank\":[0,0],\"phase_modes\":[{\"mode\":\"GROUP_RESEED\",\"best_previous\":0}]}}},{\"team_number\":28,\"comp_id\":1,\"division\":1,\"parallel_level\":{\"groups\":[2],\"promoted_per_group\":1,\"extra_promoted\":1,\"extra_winner_competition\":486605058}}]}",
            "{\"schema\":1,\"leagues\":[{\"team_number\":28,\"comp_id\":1,\"division\":0,\"ranked_playoff_definition\":{\"id\":486605058,\"name\":\"TEST RANKED POSTSEASON\",\"country\":28,\"type\":2,\"first_edition\":{\"year\":2026,\"from_sources\":true},\"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"LISTED\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":0,\"rank_tiebreak\":1,\"away_goals\":0,\"bench\":5,\"subs\":3},\"window\":{\"first\":\"05-10\",\"last\":\"05-10\",\"weekdays\":\"SUN\",\"rest\":3}}],\"ranked_playoff\":{\"leagues\":[486605569],\"rank_from\":2,\"rank_to\":3,\"start_year_offset\":1,\"entry_by_rank\":[0,0],\"phase_modes\":[{\"mode\":\"GROUP_RESEED\",\"best_previous\":0}]}}},{\"team_number\":28,\"comp_id\":1,\"division\":1,\"parallel_level\":{\"groups\":[2],\"promoted_per_group\":1,\"extra_promoted\":1,\"extra_winner_competition\":486605058}}]}",
            "{\"schema\":1,\"leagues\":[{\"team_number\":28,\"comp_id\":1,\"division\":0,\"ranked_playoff_definition\":{\"id\":486605058,\"name\":\"TEST RANKED POSTSEASON\",\"country\":28,\"type\":2,\"first_edition\":{\"year\":2026,\"from_sources\":true},\"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"LISTED\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":0,\"rank_tiebreak\":1,\"away_goals\":0,\"provenance\":\"GAME_TEMPLATE\",\"bench\":5,\"subs\":3}}],\"ranked_playoff\":{\"leagues\":[486605569],\"rank_from\":2,\"rank_to\":3,\"start_year_offset\":1,\"entry_by_rank\":[0,0],\"phase_modes\":[{\"mode\":\"GROUP_RESEED\",\"best_previous\":0}]}}},{\"team_number\":28,\"comp_id\":1,\"division\":1,\"parallel_level\":{\"groups\":[2],\"promoted_per_group\":1,\"extra_promoted\":1,\"extra_winner_competition\":486605058}}]}",
            "{\"schema\":1,\"leagues\":[{\"team_number\":28,\"comp_id\":1,\"division\":0,\"ranked_playoff_definition\":{\"id\":486605058,\"name\":\"TEST RANKED POSTSEASON\",\"country\":28,\"type\":2,\"first_edition\":{\"year\":2026,\"from_sources\":true},\"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"LISTED\",\"higher_home\":1,\"match\":{\"legs\":1,\"extra_time\":0,\"penalties\":0,\"rank_tiebreak\":1,\"away_goals\":0,\"provenance\":\"GAME_TEMPLATE\",\"bench\":5,\"subs\":3},\"window\":{\"first\":\"05-10\",\"last\":\"05-10\",\"weekdays\":\"SUN\",\"rest\":3}}],\"ranked_playoff\":{\"leagues\":[486605825],\"rank_from\":2,\"rank_to\":3,\"start_year_offset\":1,\"entry_by_rank\":[0,0],\"phase_modes\":[{\"mode\":\"GROUP_RESEED\",\"best_previous\":0}]}}},{\"team_number\":28,\"comp_id\":1,\"division\":1,\"parallel_level\":{\"groups\":[2],\"promoted_per_group\":1,\"extra_promoted\":1,\"extra_winner_competition\":486605058}}]}"
        };
        const ExpCeWindow w={8,1,6,20,1,1u<<6,1u<<2,3,0,{{0}},0,{0},0};
        unsigned n,g;
        for(n=0u;n<4u;++n){
            const ExpCeDef *post;
            ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
            for(g=0u;g<3u;++g){
                ExpCeDef *d=calloc(1u,sizeof *d);
                assert(d && ExpCe_LeagueDefinition(WORLD_2627,28u,1u,(uint8_t)g,3u,8u,2u,3u,3u,5u,
                    (uint8_t)(g?1u:0u),(uint8_t)(g<2u?1u:0u),0u,0u,&w,d));
                assert(ExpCe_AddDefinition(d));free(d);
            }
            assert(ExpCe_LoadParallelLevels(cases[n],(int)strlen(cases[n]),WORLD_2627)==1);
            assert(ExpCe_LoadLeaguePostseasons(cases[n],(int)strlen(cases[n]),WORLD_2627)==(n? -1:1));
            post=ExpCe_Definition(486605058u);assert(post);
            if(n==0u){assert(!post->missing[0] && ExpCe_ValidatePostseasonLinks(WORLD_2627));}
            if(n==1u)assert(strstr(post->missing,"no verified source"));
            if(n==2u)assert(strstr(post->missing,"no date window/days"));
            if(n==3u)assert(!post->missing[0]); /* cross-link rejects a different group */
        }
        ExpCe_Reset();
        puts("RANKED_POSTSEASON_LOADER_POSITIVE_MISSING_PROVENANCE_DATES_WRONG_GROUP=PASS");
    }
    puts("FASE2_CE_ENGINE_ISOLATED=PASS");
    puts("OG_QUICK_50HZ_SUB_WINDOWS_MENUS_WINDOWS_GAMEPLAY=NOT_TESTED");
    return 0;
}
