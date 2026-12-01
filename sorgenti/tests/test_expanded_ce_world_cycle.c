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
/* v00.13.387 test stub: the 2627 off-file pools of src/world_data.c (kWorld2627Pools) */
static const TeamPool s_test_pools[]={{20,194,"ITALY_POOL.json",42,0},{46,191,"BRAZIL_POOL.json",43,0},
    {35,192,"SPAIN_POOL.json",4,0},{14,193,"GERMANY_POOL.json",4,0},{25,195,"HOLLAND_POOL.json",6,0},
    {29,196,"PORTUGAL_POOL.json",5,0}};
const TeamPool *World_TeamPools(int32_t *c){*c=6;return s_test_pools;}
uint32_t ExpCeViewer_TestBuild(uint32_t def_id,char *title,size_t n);   /* EXP_CE_VIEWER_PURE */

TeamFileEx *ExpandedUniversalCatalog_Roster(ExpandedClubKey k)
{
    static TeamFileEx t;
    memset(&t,0,sizeof t);
    snprintf((char *)t.team.teamName,sizeof t.team.teamName,"C%u-%u",
             (unsigned)(k.stable_club>>16),(unsigned)(k.stable_club&0xffffu));
    return &t;
}
int ExpandedUniversalLive_ClubNameCompare(void *u,ExpandedClubKey a,ExpandedClubKey b)
{(void)u;return a.stable_club<b.stable_club?-1:a.stable_club>b.stable_club;}
void *swos_io_realloc(void *p,uint32_t n){return realloc(p,n);}
void *swos_io_alloc(uint32_t n){return malloc(n);}
void swos_io_free(void *p){free(p);}
WorldId World_Current(void){return WORLD_2627;}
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
void ExpandedUniversalLive_ResetCpuBatch(void){}
void ExpandedUniversalLive_RegisterClock(void){}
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
static int h_arch(void *u,ExpandedEditionKey e,uint32_t c,uint32_t r,int32_t d)
{(void)u;return ExpandedUniversal_ArchiveCloseEdition(e,c,r,d);}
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
static uint32_t s_ran_n,s_ran_cap,s_dupes,s_admin;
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
    if(ExpCeAdmin_Decide(f,&admin,&why)){++s_admin;w->score=admin;w->valid=1u;return 1;}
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
static uint32_t s_leagues,s_skipped;
static uint32_t s_comp[512];
static void first_seasons(void)
{
    static ExpandedUniversalFixture fx[8192];
    uint32_t i,next_slot[256];
    memset(next_slot,0,sizeof next_slot);
    for(i=0;i<256u;++i)next_slot[i]=1u;
    for(i=0;i<ExpandedUniversalJsonLeagues_Count();++i) {
        ExpandedUniversalJsonLeague L;
        Em e;
        int32_t start=0,day0;
        ExpandedWorldDate w;
        uint16_t yy;
        if(!ExpandedUniversalJsonLeagues_At(i,&L) || !L.has_calendar || L.declared_clubs<2u ||
           L.declared_clubs>64u){++s_skipped;continue;}
        e.comp=ExpCe_LeagueCompetitionId(L.country,L.comp_id,L.division);
        if(!ExpCe_Definition(e.comp)){++s_skipped;continue;}
        /* first window start on or after 2 July 2026 */
        for(yy=2026u;yy<=2027u;++yy) {
            w.year=yy;w.month=L.first_month;w.day=L.first_day;
            if(ExpandedWorld_DateToIndex(w,&start) && start>=D(2026,7,2))break;
        }
        if(yy>2027u){++s_skipped;continue;}
        day0=start;
        while(ExpandedWorld_Weekday(day0)!=6)++day0;   /* first Sunday */
        e.comp=ExpCe_LeagueCompetitionId(L.country,L.comp_id,L.division);
        e.out=fx;e.n=0u;e.clubs=L.declared_clubs;e.slot0=next_slot[L.country];e.div=L.division;
        e.country=L.country;e.start=start;e.day0=day0;e.step=7;
        next_slot[L.country]+=L.declared_clubs;
        if(!ExpandedUniversal_GenerateRoundRobin(e.clubs,(L.meetings>=1u && L.meetings<=4u)?L.meetings:2u,em_rr,&e) ||
           !ExpandedUniversal_CarInsertFixtures(fx,e.n)){++s_skipped;continue;}
        if(s_leagues<512u)s_comp[s_leagues]=e.comp;
        ++s_leagues;
    }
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
    s_ran_n=s_dupes=s_admin=0u;
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},65536u));
    assert(ExpandedUniversalJsonLeagues_Load());
    assert(ExpCe_BuildWorldDefinitions(WORLD_2627)>0);
    first_seasons();
    assert(s_leagues>0u);
    assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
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
    return 2026u+(uint32_t)(n>=1L && n<=200L?n:3L);
}
int main(void)
{
    uint32_t i,y,m,max_fix=0u,end_y,blocked=0u,first_blocks=0u;
    setup();
    end_y=ce_end_year();
    printf("[world] leagues=%u skipped=%u fixtures=%lu definitions=%lu\n",(unsigned)s_leagues,(unsigned)s_skipped,
           (unsigned long)R()->fixture_count,(unsigned long)ExpCe_DefinitionCount());
    for(y=2026u;y<=end_y;++y)
      for(m=(y==2026u?8u:1u);m<=12u && !(y==end_y && m>7u);++m) {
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
                dumped=today-1;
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
        save_restore();++s_restores;
        {   const unsigned total=(end_y-2026u)*12u,done=s_checks;
            printf("[gate] progress %u/%u months (%u-%02u) | run %.1fs  save-emit %.1fs  validate %.1fs  restore %.1fs  digest %.1fs\n",
                   done,total,(unsigned)y,(unsigned)m,g_run/1000.0,g_emit/1000.0,g_validate/1000.0,g_restore/1000.0,g_sig/1000.0);
            fflush(stdout);
        }
      }
    printf("[world] checks=%u restores=%u post_restore_revalidation_changes=%u dupes=%u seasons=%u max_fixtures=%u blocked_now=%u\n",
           s_checks,s_restores,s_post_restore_changes,s_dupes,(unsigned)(end_y-2026u),(unsigned)max_fix,(unsigned)blocked);
    /* VIEW COMPETITIONS connection: every definition with a viewer entry must build its page
     * (same builder as the game), and no two definitions may share a region button slot. */
    uint32_t v_defs=0u,v_built=0u,v_region_conf=0u;
    char v_failed[512]="";
    {
        char title[96];
        for(i=0;i<ExpCe_DefinitionCount();++i) {
            const ExpCeDef *d=ExpCe_DefinitionAt(i);
            uint32_t k;
            if(!d || (!d->viewer_button && !d->viewer_region))continue;
            ++v_defs;
            if(ExpCeViewer_TestBuild(d->id,title,sizeof title)>0u)++v_built;
            else if(strlen(v_failed)+24u<sizeof v_failed)
                snprintf(v_failed+strlen(v_failed),sizeof v_failed-strlen(v_failed),"%s%lu",v_failed[0]?",":"",(unsigned long)d->id);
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
            fprintf(o,"{\"schema\":\"ce-gate-1\",\"leagues\":%u,\"skipped\":%u,\"definitions\":%lu,\"seasons\":%u,"
                      "\"checks\":%u,\"restores\":%u,\"dupes\":%u,\"revalidationChanges\":%u,\"maxFixtures\":%u,"
                      "\"archive\":%lu,\"viewer\":{\"definitions\":%u,\"built\":%u,\"regionConflicts\":%u,\"failed\":\"%s\"},\"competitions\":[",(unsigned)s_leagues,(unsigned)s_skipped,
                    (unsigned long)ExpCe_DefinitionCount(),(unsigned)(end_y-2026u),s_checks,s_restores,s_dupes,
                    s_post_restore_changes,(unsigned)max_fix,(unsigned long)ExpandedUniversal_ArchiveCount(),
                    (unsigned)v_defs,(unsigned)v_built,(unsigned)v_region_conf,v_failed);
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
                fputs("\"}",o);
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
    puts("CE_WORLD_CYCLE_REAL_CATALOGUE_SAVE_CONTINUE_DIGEST_ANTI_REPLAY=PASS (blocked editions reported, not asserted)");
    puts("OG_QUICK_50HZ_WINDOWS_GAMEPLAY=NOT_TESTED");
    return 0;
}
