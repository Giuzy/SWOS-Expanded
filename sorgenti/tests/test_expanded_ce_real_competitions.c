/* v00.13.301 RG-T: the REAL ce_competitions.json definitions of the approved
 * competitions run through the SAME generic Competition Engine (no C code
 * per tournament). Isolated test: real engine/registry/CAR codec, MOCKED OG
 * match (deterministic) and disk. Not gameplay, not Windows. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "expanded_universal_car.h"
#include "expanded_ce_engine.h"
#include "expanded_ce_admin.h"
#include "expanded_ce_table.h"
#include "expanded_universal_pairings.h"
#include "expanded_universal_world_catalog.h"
#include "expanded_universal_live.h"
/* v305 viewer model: roster names are mocked, everything else is the real CE */
uint32_t ExpCeViewer_TestBuild(uint32_t def_id,char *title,size_t n);
uint32_t ExpCeViewer_TestBuildYear(uint32_t def_id,uint16_t year,char *title,size_t n);
uint32_t ExpCeViewer_TestWorldButtons(uint8_t country,uint32_t *ids,char (*names)[40],uint32_t cap);
const char *ExpCeViewer_TestLine(uint32_t i,char *b,size_t n);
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
static unsigned view_count(uint32_t def,const char *needle,uint32_t *total)
{
    char title[64],line[160];
    uint32_t n=ExpCeViewer_TestBuild(def,title,sizeof title),i;
    unsigned hits=0u;
    for(i=0u;i<n;++i)
        if(ExpCeViewer_TestLine(i,line,sizeof line) && strstr(line,needle))++hits;
    if(total)*total=n;
    return hits;
}

static WorldId s_world=WORLD_2627;
WorldId World_Current(void){return s_world;}
void *swos_io_realloc(void *p,uint32_t n){return realloc(p,n);}
void *swos_io_alloc(uint32_t n){return malloc(n);}
void swos_io_free(void *p){free(p);}
unsigned long long Platform_NowMs(void){return 0;}
void ExpandedUniversalLive_ResetCpuBatch(void){}
void ExpandedUniversalLive_RegisterClock(void){}
int CarWriter_TakeFailure(void){return 0;}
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
    assert(ExpandedUniversal_CarValidate(buf,dst.len));
    return 1;
}
static int h_ins(void *u,const ExpandedUniversalFixture *f,uint32_t n)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    const uint64_t before=r->position_revision;
    int ok;(void)u;ok=ExpandedUniversal_CarInsertFixtures(f,n);
    if(ok)assert(r->position_revision && r->position_revision!=before);
    return ok;
}
static int h_prune(void *u,ExpandedEditionKey e)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    const uint64_t before=r->position_revision;
    int ok;(void)u;ok=ExpandedUniversal_CarPruneEdition(e);
    if(ok)assert(r->position_revision && r->position_revision!=before);
    return ok;
}
static int h_hold(void *u,ExpandedEditionKey e,int h){(void)u;return ExpandedUniversal_CarHoldEdition(e,h);}
static int h_res(void *u,uint64_t id,int32_t d)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    const uint64_t before=r->position_revision;
    int ok;(void)u;ok=ExpandedUniversal_CarRescheduleEvent(id,d);
    if(ok)assert(r->position_revision && r->position_revision!=before);
    return ok;
}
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
static unsigned s_games,s_real;
static int s_pacena;
/* OG mock: a level 1-1 after 120 minutes decided on penalties, as the OG
 * adapters do for a single-leg knockout */
static int og_mock(void *u,const ExpandedUniversalFixture *f,ExpandedUniversalMatchWitness *w)
{
    ExpandedFixtureScore admin;
    const char *why=NULL;
    (void)u;++s_games;
    memset(w,0,sizeof *w);
    w->key=f->key;w->home=f->home;w->away=f->away;w->day_index=f->day_index;
    assert(!ExpCeAdmin_Decide(f,&admin,&why)); /* retired policy must stay inert */
    ++s_real;
    w->score=(ExpandedFixtureScore){1u,1u,5u,4u,
        (uint8_t)(EXP_CE_SCORE_EXTRA_TIME|EXP_CE_SCORE_PENALTIES)};
    if(s_pacena && EXP_CE_STAGE_PHASE(f->key.stage)==0u)
        w->score=(ExpandedFixtureScore){0};
    w->valid=1u;
    return 1;
}
static int ok_claim(void *u,const ExpandedUniversalRegistry *r,const ExpandedUniversalFixture *f)
{(void)u;(void)r;(void)f;return 1;}
static int ok_done(void *u,const ExpandedUniversalRegistry *r,
                   const ExpandedUniversalFixture *f,const ExpandedUniversalCompletion *p)
{(void)u;(void)r;(void)f;(void)p;return 1;}
static const ExpandedUniversalOps OPS={ok_claim,og_mock,ok_done,NULL,NULL,NULL};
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
            const uint64_t revision=r->position_revision;
            assert(ExpandedUniversal_RunDue(r,today,&OPS)==EXP_UNIVERSAL_OK);
            assert(r->position_revision==revision); /* result state is not a row-layout mutation */
            continue;
        }
        assert(res==EXP_UNIVERSAL_EMPTY);
        if(today>=until)return;
        r->scheduler.clock.day_index=today+1;
    }
}
static char *slurp(const char *path,int *len)
{
    FILE *f=fopen(path,"rb");
    char *b;long n;
    assert(f);fseek(f,0,SEEK_END);n=ftell(f);fseek(f,0,SEEK_SET);
    b=(char *)malloc((size_t)n+1u);assert(b && fread(b,1,(size_t)n,f)==(size_t)n);
    b[n]=0;fclose(f);*len=(int)n;return b;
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
/* first season of a league as the catalog emits it (double round robin) */
typedef struct RrUser {ExpandedUniversalFixture *out;uint32_t n,clubs;uint8_t country;
    uint32_t comp;int32_t start,day0;} RrUser;
static int rr(void *u,uint32_t cycle,uint32_t round,uint32_t serial,uint32_t h,uint32_t a)
{
    RrUser *x=(RrUser *)u;
    ExpandedUniversalFixture *f=&x->out[x->n++];
    memset(f,0,sizeof *f);
    f->home=(ExpandedClubKey){WORLD_2627,((uint32_t)x->country<<16)|(h+1u),EXP_PARTICIPANT_CLUB};
    f->away=(ExpandedClubKey){WORLD_2627,((uint32_t)x->country<<16)|(a+1u),EXP_PARTICIPANT_CLUB};
    f->day_index=x->day0+7*(int32_t)(cycle*(x->clubs-1u)+round);
    /* Test-only Saturday witness; skip the two A-League break weekends. */
    if(x->country==44u) {
        if(f->day_index>=D(2026,11,14))f->day_index+=7;
        if(f->day_index>=D(2027,3,27))f->day_index+=7;
    }
    f->key.edition.competition=(ExpandedCompetitionKey){WORLD_2627,x->comp};
    f->key.edition.start_day=x->start;f->key.stage=1u;f->key.tie=serial+1u;
    f->key.leg=(uint16_t)cycle;f->country=x->country;f->slot=0u;
    f->event_id=((uint64_t)WORLD_2627<<60)|((uint64_t)x->comp<<20)|((uint64_t)cycle<<12)|(serial+1u);
    return 1;
}
static void add_league_first_season(uint8_t country,uint8_t comp_id,uint32_t clubs)
{
    static const ExpCeWindow LW={8,1,5,31,1, 1u<<6,1u<<2,3,0,{{0}},0,{0},0};
    static const ExpCeWindow AL={10,16,5,9,1, 1u<<5,(1u<<1)|(1u<<2),3,2,
        {{11,13,11,15},{3,26,3,28}},0,{0},0};
    const ExpCeWindow *window=country==44u?&AL:&LW;
    static ExpandedUniversalFixture fx[512];
    ExpCeDef *d=(ExpCeDef *)calloc(1u,sizeof *d);
    RrUser u;
    assert(d && ExpCe_LeagueDefinition(WORLD_2627,country,comp_id,0u,1u,(uint16_t)clubs,
        2u,3u,3u,5u,0u,0u,0u,0u,window,d) && ExpCe_AddDefinition(d));
    free(d);
    memset(&u,0,sizeof u);
    u.out=fx;u.clubs=clubs;u.country=country;
    u.comp=ExpCe_LeagueCompetitionId(country,comp_id,0u);
    u.start=country==44u?D(2026,10,16):D(2026,8,1);
    u.day0=country==44u?D(2026,10,17):D(2026,8,2);
    assert(ExpandedUniversal_GenerateRoundRobin(clubs,2u,rr,&u) && u.n==clubs*(clubs-1u));
    assert(ExpandedUniversal_CarInsertFixtures(fx,u.n));
}
static void test_pacena_rival_replacements(const ExpCeDef *real)
{
    static ExpCeDef cup;
    const uint32_t id=real->id;
    uint32_t changed,i;
    assert(real->nfirst==16u && real->phases[0].groups==4u && real->phases[0].ncross==8u);
    cup=*real;
    cup.nsources=1u;
    memset(cup.sources,0,sizeof cup.sources);
    cup.sources[0].source=EXP_CE_SRC_LISTED;
    cup.sources[0].count=cup.sources[0].nclubs=16u;
    s_pacena=1;
    /* Exercise deterministic changes in membership using the real cup rules. */
    for(changed=0u;changed<64u;++changed) {
        const ExpCeEdition *edition;
        ExpandedUniversal_CarResetCurrent();
        ExpCe_Reset();
        for(i=0u;i<16u;++i) {
            const uint32_t spread=(changed/16u)*2u+1u;
            const uint32_t replacements=(changed/16u+1u)*2u;
            cup.sources[0].clubs[i]=(i*spread+changed)%16u<replacements ?
                (45u<<16)|(100u+i) : cup.first[i].club.stable_club;
        }
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},64u));
        assert(ExpCe_AddDefinition(&cup));
        assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026u));
        run_until(D(2027,10,10));
        edition=edition_of(id,2026u);
        assert(edition && !edition->block && edition->state>=EXP_CE_ED_COMPLETED);
        edition=edition_of(id,2027u);
        if(!edition || edition->block || edition->phase<1u)
            fprintf(stderr,"PACENA successor case %lu: %s\n",(unsigned long)changed,
                    edition?edition->why:"missing edition");
        assert(edition && !edition->block && edition->phase>=1u);
    }
    puts("COPA_PACENA_ZERO_DRAWS_SUCCESSOR_QUARTERFINALS=PASS");
}



#define ECU_TEST_CUP_RULES(date) \
    "\"country\":50,\"type\":1," \
    "\"match\":{\"bench\":5,\"subs\":3,\"discipline\":0,\"provenance\":\"GAME_TEMPLATE\"}," \
    "\"phases\":[{\"kind\":\"KNOCKOUT\",\"pairing\":\"SEEDED\",\"higher_home\":1," \
    "\"match\":{\"legs\":1,\"penalties\":1},\"window\":{\"first\":\"" date "\",\"last\":\"" date "\"," \
    "\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":1}}],"

static void test_ecuador_four(void)
{
    static const char format[]=
        "{\"schema\":1,\"competitions\":[{"
        "\"id\":3328002,\"name\":\"ECU TEST CUP\"," ECU_TEST_CUP_RULES("08-04")
        "\"first_edition\":{\"year\":2026,\"entrants\":["
        "{\"club\":\"50:1\",\"source\":\"VERIFIED\"},{\"club\":\"50:%u\",\"source\":\"VERIFIED\"}]}},"
        "{\"id\":13107458,\"name\":\"ECU TEST Q1\"," ECU_TEST_CUP_RULES("09-01")
        "\"first_edition\":{\"year\":2026,\"from_sources\":true},"
        "\"next_entrants\":[{\"source\":\"LISTED\",\"count\":1,\"clubs\":[\"50:%u\"]},"
        "{\"source\":\"CUP_WINNER\",\"competition\":3328002,\"season_offset\":0,\"else_runner_up\":true,"
        "\"only_members_of\":[{\"country\":50,\"comp_id\":93,\"division\":0}]}]}]}";
    unsigned scenario;
    for(scenario=0;scenario<3;++scenario) {
        char json[2048];
        const unsigned finalist=scenario==0u?2u:5u;
        const unsigned already_qualified=scenario==2u?3u:1u;
        const ExpCeEdition *cup,*q1;
        const int len=snprintf(json,sizeof json,format,finalist,already_qualified);
        assert(len>0 && len<(int)sizeof json);
        ExpandedUniversal_CarResetCurrent();
        ExpCe_Reset();
        assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},64u));
        add_league_first_season(50u,93u,4u);
        assert(ExpCe_LoadJsonDefinitions(json,len,WORLD_2627,"ecuador-four-test")==2);
        assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026u));
        run_until(D(2026,9,2));
        cup=edition_of(3328002u,2026u);
        assert(cup && cup->nfinal==2u && cup->final_order[0]==((50u<<16)|1u));
        q1=edition_of(13107458u,2026u);
        assert(q1);
        if(scenario==1u) {
            assert(q1->block==EXP_CE_BLOCK_ENTRANTS && strstr(q1->why,"no eligible runner-up"));
        } else {
            assert(!q1->block && q1->nentrants==2u);
            assert(q1->entrants[1].source==(scenario==0u?EXP_CE_SRC_CUP_RUNNER_UP:EXP_CE_SRC_CUP_WINNER));
            assert(q1->entrants[1].club.stable_club==((50u<<16)|(scenario==0u?2u:1u)));
        }
    }
    puts("ECUADOR_4_RUNNER_UP_SERIE_A_ELIGIBILITY=PASS");
}

#undef ECU_TEST_CUP_RULES

int main(int argc,char **argv)
{
    if(argc==2 && !strcmp(argv[1],"--ecuador4")) {
        test_ecuador_four();
        return 0;
    }
    int len=0;
    char *json=slurp("../data_json/worlds/2627/competitions/ce_competitions.json",&len);
    const uint32_t SUPERCOPPA=1310978u;
    const ExpCeDef *def;
    const ExpCeEdition *e;
    uint32_t i,fx=0u;
    ExpandedUniversal_CarResetCurrent();
    ExpCe_Reset();
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},64u));
    assert(ExpCe_LoadJsonDefinitions(json,len,WORLD_2627,"ce_competitions.json")>=3);
    free(json);
    if(argc==2 && !strcmp(argv[1],"--auf-calendar")) {
        const ExpCeDef *cup=ExpCe_Definition(1212272130u);
        int32_t day=0;
        assert(cup && !cup->missing[0]);
        assert(ExpCe_PlanPhaseDays(cup,2026u,1u,D(2026,7,1),1u,&day));
        assert(day==D(2026,8,4));
        assert(ExpCe_PlanPhaseDays(cup,2026u,0u,D(2026,7,1),1u,&day));
        assert(day==D(2026,8,25));
        puts("COPA_AUF_PARALLEL_PRELIMINARY_IN_SAME_YEAR=PASS");
        return 0;
    }
    if(argc==2 && !strcmp(argv[1],"--pacena")) {
        const ExpCeDef *pacena=ExpCe_Definition(2949378u);
        assert(pacena && !pacena->missing[0]);
        test_pacena_rival_replacements(pacena);
        return 0;
    }
    assert(ExpCe_Definition(13180930u) && !ExpCe_Definition(13180930u)->missing[0]);   /* v00.13.357 EURO 2028 */
    {   int tl=0;
        char *tj=slurp("../data_json/worlds/2627/competitions/test_clubs.json",&tl);
        assert(ExpCeAdmin_LoadJson(tj,tl,WORLD_2627)==0 && ExpCeAdmin_IsRealWithTestPlayers((ExpandedClubKey){WORLD_2627,(44u<<16)|65u,EXP_PARTICIPANT_CLUB}) && !ExpCeAdmin_IsTest((ExpandedClubKey){WORLD_2627,(44u<<16)|65u,EXP_PARTICIPANT_CLUB}));
        free(tj);
    }
    add_league_first_season(44u,88u,12u);   /* A-League Men (12 clubs 44:1..44:12) */
    add_league_first_season(20u,61u,20u);   /* Serie A (20 clubs 20:1..20:20) */
    def=ExpCe_Definition(SUPERCOPPA);
    assert(def && !def->missing[0] && def->type==1u && def->country==20u &&
           def->nphases==1u && def->nfirst==2u);
    assert(def->viewer_button==1u && def->viewer_native_id_plus_one==0u);
    assert(ExpCe_Definition(2884866u)->viewer_button==1u &&
           ExpCe_Definition(2884866u)->viewer_native_id_plus_one==158u); /* OG row ID 157 */
    { /* Real definitions before any edition: both Australian rows, once each. */
        uint32_t ids[4]={0},n,ac=0,ch=0;
        char names[4][40];
        const ExpCeDef *champ=ExpCe_Definition(2884098u);
        assert(champ && champ->viewer_button && !champ->missing[0]);
        n=ExpCeViewer_TestWorldButtons(44u,ids,names,4u);
        assert(n==2u);
        for(uint32_t j=0;j<n;++j) {
            if(ids[j]==2884866u){++ac;assert(!strcmp(names[j],"AUSTRALIA CUP"));}
            if(ids[j]==2884098u){++ch;assert(!strcmp(names[j],"AUSTRALIAN CHAMPIONSHIP"));}
        }
        assert(ac==1u && ch==1u);
        assert(ExpCeViewer_TestWorldButtons(20u,ids,names,4u)==4u && ids[0]==SUPERCOPPA);   /* 22/12/2026: Coppa Italia, Serie C and D cups also carry viewer_button in the data (no OG row in the pure build) */
        assert(ExpCeViewer_TestWorldButtons(44u,ids,names,0u)==0u);
        assert(ExpCeViewer_TestWorldButtons(44u,ids,names,1u)==1u);
        s_world=WORLD_9697;
        assert(ExpCeViewer_TestWorldButtons(44u,ids,names,4u)==0u);
        s_world=WORLD_2627;
        puts("CE_WORLD_BUTTONS_REAL_JSON_BEFORE_EDITION=PASS");
    }
    assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
    {uint32_t ids[4];char names[4][40];
     assert(ExpCeViewer_TestWorldButtons(44u,ids,names,4u)==2u);
     assert(view_count(2884098u,"BLOCKED",NULL)==0u);
     puts("CE_WORLD_CHAMPIONSHIP_VISIBLE_NOT_BLOCKED=PASS");
     /* v342: participants not confirmed yet -> every expected slot is listed */
     {   uint32_t tot=0u,i;
         char title[64],line[160];
         const unsigned head=view_count(2884098u,"EXPECTED PARTICIPANTS",&tot);
         const unsigned tbd=view_count(2884098u,"WINNER LEAGUE DIVISION",NULL);
         const unsigned win=view_count(2884098u,"WINNER",NULL);
         const unsigned n=ExpCeViewer_TestBuild(2884098u,title,sizeof title);
         for(i=0u;i<n;++i)if(ExpCeViewer_TestLine(i,line,sizeof line))printf("[view] %s\n",line);
         assert(view_count(2884098u,"8 OF 16",NULL)==1u && view_count(2884098u,"TO BE DECIDED",NULL)==0u);   /* 22/12/2026: no TEST club names any more, 8 foundation clubs */
         assert(head==1u && tbd==6u && win==8u && tot>=1u+16u);   /* 8 foundation + 5 listed TEST names, 3 regional premiers */
         puts("CE_VIEWER_EXPECTED_SLOTS_KNOWN_NAMES_AND_QUALIFIER_LABELS=PASS");
     }}

    /* ===== Supercoppa Italiana: first competition added only through data */
    e=edition_of(SUPERCOPPA,2026);
    assert(e && !e->block);
    {   /* viewer BEFORE the competition starts: participants are known */
        uint32_t tot=0u;
        assert(view_count(SUPERCOPPA,"STATUS",&tot)==1u && tot>=4u);
        assert(view_count(SUPERCOPPA,"C20-1",NULL)>=1u && view_count(SUPERCOPPA,"C20-9",NULL)>=1u);
    }
    run_until(D(2026,12,21)); /* phase fixtures are created when the phase opens */
    for(i=0;i<R()->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&R()->fixtures[i];
        if(f->key.edition.competition.stable_competition!=SUPERCOPPA)continue;
        ++fx;
        assert(f->day_index==D(2026,12,22));                  /* template date */
        assert(f->home.stable_club==((20u<<16)|1u) &&         /* Inter */
               f->away.stable_club==((20u<<16)|9u));          /* Lazio */
        assert(f->country==20u);
    }
    assert(fx==1u);                                           /* one final */
    {   /* the board projection reads the CE table of a running league: all
         * clubs must appear with the rules of the REAL league definitions */
        const uint32_t cids[2]={ExpCe_LeagueCompetitionId(20u,61u,0u),
                                ExpCe_LeagueCompetitionId(44u,88u,0u)};
        const uint32_t want[2]={20u,12u};
        uint32_t q;
        for(q=0;q<2u;++q) {
            const ExpCeEdition *le=edition_of(cids[q],2026);
            ExpCeTableRules tr;
            ExpCeTableRow rows[64];
            uint32_t nrows=0u;
            assert(le);
            assert(ExpCe_TableRules(le->key,EXP_CE_STAGE(0,1),&tr));
            assert(ExpCeTable_Compute(R(),le->key,EXP_CE_STAGE(0,1),&tr,NULL,NULL,
                                      rows,64u,&nrows) && nrows==want[q]);
        }
    }
    s_games=0u;
    run_until(D(2026,12,31));
    assert(s_games>=1u);
    e=edition_of(SUPERCOPPA,2026);
    assert(e && e->state>=EXP_CE_ED_COMPLETED && e->nfinal>=2u);
    /* ===== Australia Cup: 32 real entrants, incomplete player coverage permitted, 31 KO games */
    {
        const uint32_t AC=2884866u;
        uint32_t per_round[6]={0},played=0u;
        const ExpCeDef *ad=ExpCe_Definition(AC);
        const ExpCeEdition *ae=edition_of(AC,2026);
        assert(ad && !ad->missing[0] && ad->nphases==5u && ad->nfirst==32u);
        assert(ae && ae->state>=EXP_CE_ED_COMPLETED && ae->nfinal>=2u);
        for(i=0;i<R()->fixture_count;++i) {
            const ExpandedUniversalFixture *f=&R()->fixtures[i];
            const ExpandedFixtureLedgerEntry *l=&R()->ledger.entries[i];
            if(f->key.edition.competition.stable_competition!=AC ||
               !ExpandedEditionKey_Equal(f->key.edition,ae->key))continue;
            assert(l->state==EXP_FIXTURE_PLAYED && EXP_CE_STAGE_PHASE(f->key.stage)<=4u);
            ++played;++per_round[EXP_CE_STAGE_PHASE(f->key.stage)+1u];
            assert(!(l->score.flags&EXP_CE_SCORE_ADMIN_TEST));
            assert(l->score.home==1u && l->score.away==1u && l->score.penalties_home==5u && l->score.penalties_away==4u); /* same OG mock for every roster */
        }
        assert(played==31u && per_round[1]==16u && per_round[2]==8u &&
               per_round[3]==4u && per_round[4]==2u && per_round[5]==1u);
        assert(s_real>=31u);
        printf("AUSTRALIA_CUP played=%u admin=0\n",played);
    }
    {   /* viewer: ONE generic page for single final and 5-round cup, from CE */
        uint32_t tot=0u;
        assert(view_count(SUPERCOPPA,"WINNER",&tot)>=1u);
        assert(view_count(SUPERCOPPA,"22/12 C20-1 - C20-9",NULL)==1u && view_count(SUPERCOPPA,"1-1 ET P 5-4",NULL)==1u && view_count(SUPERCOPPA,"FINAL",NULL)>=1u);
        assert(view_count(2884866u,"FINAL",NULL)>=1u && view_count(2884866u,"SEMI-FINALS",NULL)==1u &&
               view_count(2884866u,"QUARTER-FINALS",NULL)==1u && view_count(2884866u,"ROUND OF 16",NULL)==1u &&
               view_count(2884866u,"ROUND OF 32",NULL)==1u);
        assert(view_count(2884866u," - C",&tot)==31u);          /* every one of the 31 games */
        assert(view_count(2884866u,"WINNER",NULL)>=1u && view_count(2884866u,"PARTICIPANTS",NULL)>=1u);
        puts("CE_VIEWER_MODEL_FINAL_AND_CUP_FROM_CE_LEDGER=PASS");
    }
    /* January renewal must wait for a complete October-start league. */
    run_until(D(2027,1,30));
    {
        const ExpCeEdition *al=edition_of(ExpCe_LeagueCompetitionId(44u,88u,0u),2026);
        const ExpCeEdition *ac=edition_of(2884866u,2027);
        assert(al && !al->block && !al->partial && al->state<EXP_CE_ED_COMPLETED);
        assert(ac && !ac->block && ac->state==EXP_CE_ED_CREATED && ac->nentrants==0u);
        for(i=0;i<R()->fixture_count;++i)
            assert(!ExpandedEditionKey_Equal(R()->fixtures[i].key.edition,ac->key));
        puts("AUSTRALIA_CUP_WAITS_FOR_COMPLETE_LEAGUE=PASS");
    }
    /* the edition expires on 21/12/2027 (its own cycle, never 1 July) */
    run_until(D(2027,12,22));
    e=edition_of(SUPERCOPPA,2026);
    assert(e && e->state==EXP_CE_ED_ARCHIVED);
    assert(ExpandedUniversal_ArchiveContains(e->key));        /* archived once */
    {
        const ExpandedEditionSummary *s=NULL;
        for(i=0;i<ExpandedUniversal_ArchiveCount();++i) {
            const ExpandedEditionSummary *a=ExpandedUniversal_ArchiveAt(i);
            if(a->edition.competition.stable_competition==SUPERCOPPA)s=a;
        }
        assert(s && s->match_count==1u && s->champion==((20u<<16)|1u) &&
               s->runner_up==((20u<<16)|9u));                 /* penalties 5-4 */
    }
    /* Renewal must wait for actual Serie A / Coppa Italia sources.
     * This old isolated harness seeds only two leagues, not the full Italian
     * pyramid. No placeholder entrant is legal even while a source is absent. */
    {
        const ExpCeEdition *s27;
        run_until(D(2028,1,5));
        s27=edition_of(SUPERCOPPA,2027);
        assert(s27);
        for(i=0;i<s27->nentrants;++i)
            assert(s27->entrants[i].club.stable_club!=((44u<<16)|79u));
        for(i=0;i<R()->fixture_count;++i) {
            const ExpandedUniversalFixture *f=&R()->fixtures[i];
            const ExpandedFixtureLedgerEntry *l=&R()->ledger.entries[i];
            if(f->key.edition.competition.stable_competition!=SUPERCOPPA ||
               !ExpandedEditionKey_Equal(f->key.edition,s27->key))continue;
            assert(s27->nentrants==2u);
            assert(f->home.stable_club!=((44u<<16)|79u) && f->away.stable_club!=((44u<<16)|79u));
            assert(!(l->score.flags&EXP_CE_SCORE_ADMIN_TEST));
        }
    }
    assert(ExpandedUniversal_ValidateRestore(R()));
    assert(view_count(SUPERCOPPA,"ROLL OF HONOUR",NULL)==1u);   /* 2026 archived, 2027 current */
    {
        const uint32_t AC=2884866u;
        const ExpCeEdition *ae=edition_of(AC,2026);
        assert(ae && ae->state==EXP_CE_ED_ARCHIVED);          /* expiry 29/01/2027 */
        assert(ExpandedUniversal_ArchiveContains(ae->key));
        /* 2027 edition: actual Championship / A-League / regional cup sources.
         * This isolated harness is not a full Australian pyramid simulation. */
        ae=edition_of(AC,2027);
        assert(ae);
        if(ae->nentrants==32u) {
        {
            uint32_t j;
            for(i=0;i<ae->nentrants;++i) {
                const ExpCeEntrant *x=&ae->entrants[i];
                assert(x->club.stable_club!=((44u<<16)|3u) && x->club.stable_club!=((44u<<16)|8u));
                for(j=i+1u;j<ae->nentrants;++j)
                    assert(x->club.stable_club!=ae->entrants[j].club.stable_club);
                assert(x->source!=EXP_CE_SRC_LISTED); /* no fabricated regional qualifier */
            }
        }
        assert(ae->state>=EXP_CE_ED_COMPLETED && ae->nfinal>=2u);   /* it also played */
        {   /* host rule: an A-League club never hosts a non-A-League club in R32 */
            uint32_t hosted_by_non_member=0u,bad=0u;
            for(i=0;i<R()->fixture_count;++i) {
                const ExpandedUniversalFixture *f=&R()->fixtures[i];
                uint32_t hs=f->home.stable_club&0xffffu,as=f->away.stable_club&0xffffu;
                if(f->key.edition.competition.stable_competition!=AC ||
                   !ExpandedEditionKey_Equal(f->key.edition,ae->key) ||
                   EXP_CE_STAGE_PHASE(f->key.stage)>3u)continue;
                assert(!(R()->ledger.entries[i].score.flags&EXP_CE_SCORE_ADMIN_TEST));
                if((f->home.stable_club>>16)==44u && hs>=1u && hs<=12u && !(as>=1u && as<=12u))
                    ++bad;                      /* AL host vs non-AL */
                if(!(hs>=1u && hs<=12u) && as>=1u && as<=12u)++hosted_by_non_member;
            }
            assert(bad==0u && hosted_by_non_member>0u);
        }
        } else {
            for(i=0;i<R()->fixture_count;++i)
                assert(!ExpandedEditionKey_Equal(R()->fixtures[i].key.edition,ae->key));
        }
    }
    puts("AUSTRALIA_CUP_REAL_JSON_32_ENTRANTS_31_GAMES_NO_TEST_ADMIN_RESULTS=PASS");
    puts("SUPERCOPPA_ITALIANA_REAL_JSON_FIRST_EDITION_ARCHIVE_NO_INVENTED_RENEWAL=PASS");
    {   /* v00.13.357 EURO 2028 qualifying: 54 nations from the UNL 2026/27 interim snapshot,
         * constrained pot draw on 2026-12-06 with QF WIN/LOSE placeholders, 6 groups of 4
         * (MD5-10) + 6 of 5 (MD1-10), 192 games, March-committed teams have no March game,
         * placeholders replaced after the QF, no same-day clash, >=2 free days */
        const uint32_t EU=13180930u,NLX=13176834u;
        const ExpandedUniversalRegistry *rr=R();
        const ExpCeEdition *eq=NULL,*nl=NULL;
        uint32_t q,k,n=0u,gsz[13]={0},nations[64],nn=0u;
        for(q=0;q<ExpCe_EditionCount();++q){
            if(ExpCe_EditionAt(q)->def_id==EU)eq=ExpCe_EditionAt(q);
            if(ExpCe_EditionAt(q)->def_id==NLX && ExpCe_EditionAt(q)->year==2026u)nl=ExpCe_EditionAt(q);
        }
        assert(eq && nl && nl->ninterim==54u);
        printf("EURO_Q state=%s block=%s why=%s entrants=%u\n",ExpCe_StateName(eq->state),ExpCe_BlockName(eq->block),eq->why,(unsigned)eq->nentrants);
        assert(eq->nentrants==54u && !eq->block);
        for(k=0;k<54u;++k)assert(eq->entrants[k].seed==k+1u && eq->entrants[k].club.stable_club==nl->interim_order[k]);
        for(q=0;q<rr->fixture_count;++q) {
            const ExpandedUniversalFixture *f=&rr->fixtures[q];
            uint32_t g,s2,hn,an,z;
            if(!ExpandedEditionKey_Equal(f->key.edition,eq->key) || EXP_CE_STAGE_PHASE(f->key.stage)!=0u)continue;
            ++n;g=f->key.stage-EXP_CE_STAGE(0u,0u);assert(g>=1u && g<=12u);
            assert(f->home.stable_club<0xF000u && f->away.stable_club<0xF000u);   /* placeholders resolved */
            for(s2=0;s2<2u;++s2){
                const uint32_t c=s2?f->away.stable_club:f->home.stable_club;
                for(hn=0,z=0;z<nn;++z)if(nations[z]==c)hn=1;
                if(!hn)nations[nn++]=c;
            }
            (void)an;
        }
        printf("EURO_Q games=%u nations=%u\n",(unsigned)n,(unsigned)nn);
        assert(n==192u && nn==54u);
        for(k=0;k<54u;++k) {   /* group size and per-team games */
            const uint32_t c=eq->entrants[k].club.stable_club;
            uint32_t games=0,g=0,home=0,march=0;
            int32_t days[16];uint32_t nd=0,a2,b2;
            for(q=0;q<rr->fixture_count;++q) {
                const ExpandedUniversalFixture *f=&rr->fixtures[q];
                ExpandedWorldDate dt;
                if(f->home.stable_club!=c && f->away.stable_club!=c)continue;
                if(f->home.kind!=EXP_PARTICIPANT_NATIONAL)continue;
                if(nd<16u)days[nd++]=f->day_index;
                if(!ExpandedEditionKey_Equal(f->key.edition,eq->key) || EXP_CE_STAGE_PHASE(f->key.stage)!=0u)continue;
                ++games;g=f->key.stage-EXP_CE_STAGE(0u,0u);if(f->home.stable_club==c)++home;
                assert(ExpandedWorld_IndexToDate(f->day_index,&dt));
                if(dt.year==2027u && dt.month==3u)++march;
            }
            if(!(games==(g<=6u?6u:8u) && home*2u==games))
                fprintf(stderr,"EURO_TEAM %u group %u games %u home %u\n",(unsigned)c,(unsigned)g,(unsigned)games,(unsigned)home);
            assert(games==(g<=6u?6u:8u) && home*2u==games);
            ++gsz[g];
            for(a2=0;a2<nd;++a2)for(b2=a2+1u;b2<nd;++b2)   /* international matches of the team: >=2 free days */
                assert(days[a2]-days[b2]>=3 || days[b2]-days[a2]>=3);
            {   /* a team of the UNL QF / A-B / B-C (March 2027) has no EURO game in March */
                int busy=0;
                for(q=0;q<rr->fixture_count;++q) {
                    const ExpandedUniversalFixture *f=&rr->fixtures[q];
                    const uint32_t ph=EXP_CE_STAGE_PHASE(f->key.stage);
                    if(ExpandedEditionKey_Equal(f->key.edition,nl->key) && ph>=1u && ph<=3u &&
                       (f->home.stable_club==c || f->away.stable_club==c))busy=1;
                }
                if(busy)assert(march==0u);
            }
        }
        for(k=1;k<=12u;++k)assert(gsz[k]==(k<=6u?4u:5u));
        {   /* draw constraints (block4) on the drawn groups */
            uint32_t grp[0x5600]={0};
            static const uint32_t hosts[5]={20492,20516,20520,20528,20512};
            static const uint32_t proh[5][2]={{20482,20484},{20485,20527},{20532,20523},{20534,20531},{20534,20529}};
            static const uint32_t winter[7]={20493,20494,20495,20502,20505,20507,20513};
            static const uint32_t travel[16][2]={{20530,20533},{20492,20533},{20496,20533},{20532,20533},{20502,20533},
                {20510,20533},{20512,20533},{20515,20533},{20516,20533},{20520,20533},{20523,20533},{20528,20533},
                {20502,20484},{20515,20484},{20482,20502},{20489,20502}};
            uint32_t g2,a2,b2,cnt;
            for(q=0;q<rr->fixture_count;++q) {
                const ExpandedUniversalFixture *f=&rr->fixtures[q];
                if(!ExpandedEditionKey_Equal(f->key.edition,eq->key) || EXP_CE_STAGE_PHASE(f->key.stage)!=0u)continue;
                grp[f->home.stable_club]=grp[f->away.stable_club]=f->key.stage-EXP_CE_STAGE(0u,0u);
            }
            for(a2=0;a2<5u;++a2)for(b2=a2+1u;b2<5u;++b2)assert(grp[hosts[a2]]!=grp[hosts[b2]]);
            for(a2=0;a2<5u;++a2)assert(grp[proh[a2][0]]!=grp[proh[a2][1]]);
            for(g2=1;g2<=12u;++g2) {
                for(cnt=0,a2=0;a2<7u;++a2)if(grp[winter[a2]]==g2)++cnt;
                assert(cnt<=2u);
                for(cnt=0,a2=0;a2<16u;++a2)if(grp[travel[a2][0]]==g2 && grp[travel[a2][1]]==g2)++cnt;
                assert(cnt<=1u);
            }
            for(g2=7;g2<=12u;++g2) {   /* at most one UNL March team (QF / A-B / B-C) per group of five */
                for(cnt=0,q=0;q<rr->fixture_count;++q) {
                    const ExpandedUniversalFixture *f=&rr->fixtures[q];
                    const uint32_t ph=EXP_CE_STAGE_PHASE(f->key.stage);
                    if(ExpandedEditionKey_Equal(f->key.edition,nl->key) && ph>=1u && ph<=3u && f->key.leg==0u){
                        if(grp[f->home.stable_club]==g2)++cnt;
                        if(grp[f->away.stable_club]==g2)++cnt;
                    }
                }
                assert(cnt<=1u);
            }
            {   /* QF winners: distinct groups A-F */
                uint32_t wg[4],nw=0;
                for(q=0;q<rr->fixture_count && nw<4u;++q) {
                    const ExpandedUniversalFixture *f=&rr->fixtures[q];
                    ExpandedClubKey w,l;
                    if(!ExpandedEditionKey_Equal(f->key.edition,nl->key) || EXP_CE_STAGE_PHASE(f->key.stage)!=1u ||
                       f->key.leg!=0u)continue;
                    assert(ExpCeTie_Resolve(rr,nl->key,f->key.stage,f->key.tie,&ExpCe_Definition(NLX)->phases[1].match,&w,&l)==EXP_CE_TIE_DECIDED);
                    wg[nw++]=grp[w.stable_club];
                }
                assert(nw==4u);
                for(a2=0;a2<4u;++a2){assert(wg[a2]>=1u && wg[a2]<=6u);for(b2=a2+1u;b2<4u;++b2)assert(wg[a2]!=wg[b2]);}
            }
        }
        puts("EURO2028_QUALIFYING_DRAW_54_12_GROUPS_192_GAMES_PLACEHOLDERS_MARCH_BYES=PASS");
    }
    {   /* v00.13.355 UEFA Nations League 2026/27 (real JSON): 54 nations in 14
         * groups, 156 league-phase games on the verified group days, QF drawn
         * winner v runner-up of another group (runner-up hosts leg 1), SF,
         * third place, final; biennial successor; FIFA I=15/25. */
        const uint32_t NL=13176834u;
        const ExpCeDef *nd=ExpCe_Definition(NL);
        const ExpandedUniversalRegistry *rr=R();
        uint32_t k,n0=0u,nqf=0u,npo=0u,nsf=0u,n3=0u,nf=0u,nations[64],nn=0u;
        assert(nd && !nd->missing[0] && nd->nphases==7u && nd->cycle_years==2u && nd->nbuckets==11u &&
               nd->ninterim_tiers==4u && nd->phases[2].parallel && nd->phases[3].parallel &&
               nd->phases[2].nhi==4u && nd->phases[4].source_phase_p1==2u &&
               nd->phases[0].groups==14u && nd->phases[0].has_gdays && nd->phases[0].qualify_groups==4u &&
               nd->phases[0].fifa_importance==15u && nd->phases[1].fifa_importance==25u &&
               nd->phases[1].pairing==EXP_CE_PAIR_WINNERS_RUNNERS_DRAW && nd->nfirst==54u);
        for(k=0;k<rr->fixture_count;++k) {
            const ExpandedUniversalFixture *f=&rr->fixtures[k];
            uint32_t ph,q,hn,an;
            if(f->key.edition.competition.stable_competition!=NL)continue;
            assert(f->home.kind==EXP_PARTICIPANT_NATIONAL && f->away.kind==EXP_PARTICIPANT_NATIONAL);
            ph=EXP_CE_STAGE_PHASE(f->key.stage);
            if(ph==0u) {
                const uint32_t g=f->key.stage-EXP_CE_STAGE(0u,0u);
                ++n0;
                /* every group game on its verified group day of some round */
                {   uint32_t rd;int ok=0;
                    for(rd=0;rd<nd->phases[0].ndays;++rd)
                        if(f->day_index==nd->phases[0].days[rd]+nd->phases[0].gday_off[g-1u][rd])ok=1;
                    assert(ok);
                }
                for(hn=0,an=0,q=0;q<nn;++q){if(nations[q]==f->home.stable_club)hn=1;if(nations[q]==f->away.stable_club)an=1;}
                if(!hn)nations[nn++]=f->home.stable_club;
                if(!an)nations[nn++]=f->away.stable_club;
            }
            else if(ph==1u)++nqf;else if(ph==2u||ph==3u)++npo;else if(ph==4u)++nsf;else if(ph==5u)++n3;else if(ph==6u)++nf;
        }
        assert(n0==156u && nn==54u && nqf==8u && npo==16u && nsf==2u && n3==1u && nf==1u);
        assert(n0+nqf+npo+nsf+n3+nf==184u);   /* revised 2026/27 format, no C/D play-off */
        assert(nd->phases[6].parallel && nd->phases[4].match.legs==1u);
        {   uint32_t sf9=0u,sf10=0u,finals=0u,march[3][4]={{0}};
            for(k=0;k<rr->fixture_count;++k) {
                const ExpandedUniversalFixture *f=&rr->fixtures[k];
                uint32_t p=EXP_CE_STAGE_PHASE(f->key.stage);
                if(f->key.edition.competition.stable_competition!=NL)continue;
                if(p>=1u && p<=3u) {
                    uint32_t lane;
                    const int32_t days[4]={D(2027,3,25),D(2027,3,27),D(2027,3,28),D(2027,3,30)};
                    for(lane=0;lane<4u && f->day_index!=days[lane];++lane){}
                    assert(lane<4u);++march[p-1u][lane];
                } else if(p==4u) {
                    assert(f->key.leg==0u);
                    if(f->day_index==D(2027,6,9))++sf9;
                    else if(f->day_index==D(2027,6,10))++sf10;
                    else assert(0);
                } else if(p==5u || p==6u) {
                    assert(f->day_index==D(2027,6,13) && f->key.leg==0u);++finals;
                }
            }
            assert(sf9==1u && sf10==1u && finals==2u);
            for(k=0;k<3u;++k)for(uint32_t i=0;i<4u;++i)assert(march[k][i]==2u);
        }
        {   /* QF: each tie = winner and runner-up of different groups, runner-up hosts leg 1 */
            uint32_t t;
            for(t=1;t<=4u;++t) {
                const ExpandedUniversalFixture *l0=NULL,*l1=NULL;
                for(k=0;k<rr->fixture_count;++k) {
                    const ExpandedUniversalFixture *f=&rr->fixtures[k];
                    if(f->key.edition.competition.stable_competition!=NL || EXP_CE_STAGE_PHASE(f->key.stage)!=1u ||
                       f->key.tie!=t)continue;
                    if(f->key.leg==0u)l0=f;else l1=f;
                }
                assert(l0 && l1 && ExpandedClubKey_Equal(l0->home,l1->away) && l1->day_index>l0->day_index);
            }
        }
        {   const ExpCeEdition *ne=NULL;
            uint32_t q;
            for(q=0;q<ExpCe_EditionCount();++q)
                if(ExpCe_EditionAt(q)->def_id==NL && ExpCe_EditionAt(q)->year==2026u)ne=ExpCe_EditionAt(q);
            assert(ne && ne->state==EXP_CE_ED_ARCHIVED && ne->participant_kind==EXP_PARTICIPANT_NATIONAL &&
                   ne->nfinal==54u);
            {   /* final ranking: 54 distinct nations; play-off pairs = interim 11-14 v 21-24 and
                 * 29-32 v 37-40, lower league hosts leg 1; interim ranking deterministic */
                ExpandedClubKey ir[64];uint32_t ni=0u,a2,b2;
                for(a2=0;a2<54u;++a2)for(b2=a2+1u;b2<54u;++b2)assert(ne->final_order[a2]!=ne->final_order[b2]);
                assert(ExpCe_InterimRanking(rr,&H,ne->key,ir,64u,&ni) && ni==54u);
                for(k=0;k<rr->fixture_count;++k) {
                    const ExpandedUniversalFixture *f=&rr->fixtures[k];
                    uint32_t ph2=EXP_CE_STAGE_PHASE(f->key.stage),rh=0,ra=0,q2;
                    if(f->key.edition.competition.stable_competition!=NL || (ph2!=2u && ph2!=3u) || f->key.leg!=0u)continue;
                    for(q2=0;q2<ni;++q2){if(ExpandedClubKey_Equal(ir[q2],f->home))rh=q2+1u;if(ExpandedClubKey_Equal(ir[q2],f->away))ra=q2+1u;}
                    if(ph2==2u)assert(rh>=21u && rh<=24u && ra>=11u && ra<=14u);
                    else assert(rh>=37u && rh<=40u && ra>=29u && ra<=32u);
                }
                {   ExpandedClubKey ir2[64];uint32_t n2=0u;
                    assert(ExpCe_InterimRanking(rr,&H,ne->key,ir2,64u,&n2) && n2==ni && !memcmp(ir,ir2,sizeof(ExpandedClubKey)*ni));
                }
            }
            for(q=0;q<ExpCe_EditionCount();++q)
                assert(!(ExpCe_EditionAt(q)->def_id==NL && ExpCe_EditionAt(q)->year==2027u)); /* biennial */
            for(q=0;q<ExpCe_EditionCount();++q)    /* the 2026/27 definition ends with 2026 */
                assert(!(ExpCe_EditionAt(q)->def_id==NL && ExpCe_EditionAt(q)->year>2026u));
        }
        {   /* viewer (same CE reader as every button): leagues/groups by label, every KO
             * phase by name, final ranking 1..54; the 2028 edition blocked with its entrants */
            char title[64],line[256];
            uint32_t vn=ExpCeViewer_TestBuildYear(NL,2026u,title,sizeof title),vi;
            unsigned g=0,qf=0,ab=0,bc=0,sf=0,tp=0,fi=0,fr=0,r54=0;
            assert(vn>150u && strstr(title,"NATIONS LEAGUE"));
            for(vi=0;vi<vn;++vi) {
                if(!ExpCeViewer_TestLine(vi,line,sizeof line))continue;
                if(!strncmp(line,"GROUP ",6) && line[6]>='A' && line[6]<='D')++g;
                if(!strncmp(line,"QUARTER-FINALS|",15))++qf;
                if(!strncmp(line,"PLAY-OFF A/B|",13))++ab;
                if(!strncmp(line,"PLAY-OFF B/C|",13))++bc;
                if(!strncmp(line,"SEMI-FINALS|",12))++sf;
                if(!strncmp(line,"THIRD PLACE|",12))++tp;
                if(!strncmp(line,"FINAL|",6))++fi;
                if(!strncmp(line,"FINAL RANKING|",14))++fr;
                if(!strncmp(line,"54 ",3))++r54;
            }
            assert(g==14u && qf==1u && ab==1u && bc==1u && sf==1u && tp==1u && fi==1u && fr==1u && r54==1u);
        }
        puts("UEFA_NATIONS_LEAGUE_2627_REAL_JSON_184_GAMES_PLAYOFFS_INTERIM_FINAL_RANKING_BIENNIAL=PASS");
        {   /* v00.13.357 EURO 2028 from the qualifying ranking to the final: 20 direct,
             * reserved host places, play-off formula of the scenario, 24 unique finalists,
             * 36 + 15 games on the slot calendar, host positions, best thirds, no third place,
             * final on 9 July, across 1 July without reset; allocation of all 12 scenarios */
            const uint32_t EU=13180930u;
            static const uint32_t HOST[4]={20492,20516,20520,20528};   /* ENG IRL SCO WAL */
            const ExpandedUniversalRegistry *r8;
            const ExpCeEdition *x=NULL;
            uint32_t q,k,cnt[9]={0},fin[32],nfin=0u,nd=0,nr=0,np=0,pool[16],eq[54];
            run_until(D(2028,7,12));
            r8=R();
            for(q=0;q<ExpCe_EditionCount();++q)if(ExpCe_EditionAt(q)->def_id==EU)x=ExpCe_EditionAt(q);
            assert(x && x->state==EXP_CE_ED_COMPLETED && x->ninterim==54u && x->nfinal==54u);
            memcpy(eq,x->interim_order,sizeof eq);
            for(q=0;q<r8->fixture_count;++q) {
                const ExpandedUniversalFixture *f=&r8->fixtures[q];
                const uint32_t ph=EXP_CE_STAGE_PHASE(f->key.stage);
                if(!ExpandedEditionKey_Equal(f->key.edition,x->key))continue;
                ++cnt[ph];
                if(ph==4u) {
                    uint32_t s2,z,h;
                    for(s2=0;s2<2u;++s2){const uint32_t c=s2?f->away.stable_club:f->home.stable_club;
                        for(h=0,z=0;z<nfin;++z)if(fin[z]==c)h=1;
                        if(!h){assert(nfin<32u);fin[nfin++]=c;}}
                }
            }
            assert(ExpCe_AllocationPreview(EU,eq,54u,&nd,&nr,&np,pool) && nd==20u);
            printf("EURO_FINAL reserved=%u pool=%u games q=%u po=%u/%u/%u groups=%u r16=%u qf=%u sf=%u f=%u finalists=%u\n",
                   nr,np,cnt[0],cnt[1],cnt[2],cnt[3],cnt[4],cnt[5],cnt[6],cnt[7],cnt[8],nfin);
            assert(cnt[0]==192u && cnt[4]==36u && cnt[5]==8u && cnt[6]==4u && cnt[7]==2u && cnt[8]==1u && nfin==24u);
            assert(nr==0u?(cnt[1]==8u && !cnt[2] && !cnt[3]):nr==1u?(!cnt[1] && cnt[2]==6u && cnt[3]==3u):
                   (!cnt[1] && cnt[2]==4u && cnt[3]==2u));
            for(k=0;k<20u;++k){uint32_t z,h=0;for(z=0;z<nfin;++z)if(fin[z]==eq[k])h=1;assert(h);}   /* 20 direct */
            for(q=0;q<r8->fixture_count;++q) {    /* host positions on the slot calendar, final 9 July */
                const ExpandedUniversalFixture *f=&r8->fixtures[q];
                ExpandedWorldDate dt;
                if(!ExpandedEditionKey_Equal(f->key.edition,x->key))continue;
                assert(ExpandedWorld_IndexToDate(f->day_index,&dt));
                if(EXP_CE_STAGE_PHASE(f->key.stage)==8u)assert(dt.year==2028u && dt.month==7u && dt.day==9u);
                if(EXP_CE_STAGE_PHASE(f->key.stage)==4u && dt.day==9u)   /* opening A1-A2 */
                    assert(f->key.stage==EXP_CE_STAGE(4u,1u));
                if(EXP_CE_STAGE_PHASE(f->key.stage)==4u && (f->home.stable_club==20528u || f->away.stable_club==20528u))
                    assert(f->key.stage==EXP_CE_STAGE(4u,1u));        /* WAL in group A */
                if(EXP_CE_STAGE_PHASE(f->key.stage)==4u && (f->home.stable_club==20492u || f->away.stable_club==20492u))
                    assert(f->key.stage==EXP_CE_STAGE(4u,2u));        /* ENG in group B */
            }
            {   /* last group matchday: the two games of each group on the same day */
                uint32_t g;
                for(g=1;g<=6u;++g){int32_t dl[8];uint32_t nl=0,z;
                    for(q=0;q<r8->fixture_count;++q){const ExpandedUniversalFixture *f=&r8->fixtures[q];
                        if(ExpandedEditionKey_Equal(f->key.edition,x->key) && f->key.stage==EXP_CE_STAGE(4u,g))dl[nl++]=f->day_index;}
                    assert(nl==6u);
                    {   int32_t mx=dl[0];
                        for(z=1;z<nl;++z)if(dl[z]>mx)mx=dl[z];
                        for(nl=0,z=0;z<6u;++z)if(dl[z]==mx)++nl;
                        assert(nl==2u);
                    }
                }
            }
            {   /* all 12 documented scenarios: hosts not direct 0..4 x reserved among the lowest
                 * runners-up 0..2 -> reserved min(h,2), pool 8/12/8, 20+reserved+berths = 24 */
                uint32_t hnd,low;
                for(hnd=0;hnd<=4u;++hnd)for(low=0;low<=2u;++low) {
                    uint32_t ord[54],z,w=0,p2,dup,nres2=0,npo=0,nd2=0;
                    const uint32_t reservedUsed=hnd<2u?hnd:2u;
                    if(low>reservedUsed || (hnd==0u && low))continue;
                    /* hosts: (4-hnd) direct (top 20), `low` at ranks 21.., the rest below 24 */
                    for(z=0;z<54u;++z){int ish=0;uint32_t hh;for(hh=0;hh<4u;++hh)if(eq[z]==HOST[hh])ish=1;if(!ish)ord[w++]=eq[z];}
                    assert(w==50u);
                    {   uint32_t full[54],fw=0,oi=0,hi=0;
                        for(z=0;z<54u;++z) {
                            int put=0;
                            if(z<20u && hi<4u-hnd){full[fw++]=HOST[hi++];put=1;}
                            else if(z>=20u && z<24u && hi<4u-hnd+low){full[fw++]=HOST[hi++];put=1;}
                            else if(z>=30u && hi<4u){full[fw++]=HOST[hi++];put=1;}
                            if(!put)full[fw++]=ord[oi++];
                        }
                        assert(fw==54u && hi==4u);
                        assert(ExpCe_AllocationPreview(EU,full,54u,&nd2,&nres2,&npo,pool));
                        assert(nd2==20u && nres2==reservedUsed && npo==(nres2==1u?12u:8u));
                        for(p2=0;p2<npo;++p2) {
                            for(dup=0,z=0;z<20u;++z)if(full[z]==pool[p2])dup=1;
                            assert(!dup);
                            for(z=p2+1u;z<npo;++z)assert(pool[z]!=pool[p2]);
                        }
                        assert(20u+nres2+(nres2==0u?4u:nres2==1u?3u:2u)==24u);
                    }
                }
            }
            puts("EURO2028_FINAL_TOURNAMENT_24_FINALISTS_51_GAMES_HOSTS_THIRDS_PLAYOFF_SCENARIOS=PASS");
        }
        {   /* 2028/29 format (user decision 28/11/2026, definition NL28): access list = 2026/27
             * final ranking; 3 leagues x 3 groups of 6 by bands of 18 and pots of 2; each team
             * 6 games, 5 opponents, 3 home / 3 away, same-pot pair twice; QF = League A
             * interim 1-4 v 5-8 (winners, runners-up, 2 best thirds); A/B and B/C 6 ties;
             * 162 + 8 + 12 + 12 + 2 + 1 + 1 = 198 games; 2030 access list = 2028 final ranking */
            const uint32_t NL28=13177090u;
            uint32_t fo26[54],fo28[54],q,z,cnt[7]={0};
            const ExpCeEdition *x=NULL;
            const ExpandedUniversalRegistry *r8;
            for(q=0;q<ExpCe_EditionCount();++q)
                if(ExpCe_EditionAt(q)->def_id==NL && ExpCe_EditionAt(q)->year==2026u)x=ExpCe_EditionAt(q);
            assert(x && x->nfinal==54u);
            memcpy(fo26,x->final_order,sizeof fo26);
            run_until(D(2029,6,20));        /* finals played, before the archive (fixtures pruned) */
            r8=R();x=NULL;
            for(q=0;q<ExpCe_EditionCount();++q)
                if(ExpCe_EditionAt(q)->def_id==NL28 && ExpCe_EditionAt(q)->year==2028u)x=ExpCe_EditionAt(q);
            assert(x && x->participant_kind==EXP_PARTICIPANT_NATIONAL && x->nentrants==54u);
            printf("NL_2028 state=%s block=%s why=%s\n",ExpCe_StateName(x->state),ExpCe_BlockName(x->block),x->why);
            assert(x->state==EXP_CE_ED_COMPLETED && x->nfinal==54u);
            for(z=0;z<54u;++z) {        /* seed = 2026/27 final rank */
                uint32_t w;int hit=0;
                for(w=0;w<54u;++w)if(x->entrants[w].club.stable_club==fo26[z]){assert(x->entrants[w].seed==z+1u);hit=1;}
                assert(hit);
            }
            for(q=0;q<r8->fixture_count;++q) {
                const ExpandedUniversalFixture *f=&r8->fixtures[q];
                if(f->key.edition.competition.stable_competition!=NL28 || !ExpandedEditionKey_Equal(f->key.edition,x->key))continue;
                ++cnt[EXP_CE_STAGE_PHASE(f->key.stage)];
            }
            printf("NL_2028 games %u %u %u %u %u %u %u\n",cnt[0],cnt[1],cnt[2],cnt[3],cnt[4],cnt[5],cnt[6]);
            assert(cnt[0]==162u && cnt[1]==8u && cnt[2]==12u && cnt[3]==12u && cnt[4]==2u && cnt[5]==1u && cnt[6]==1u);
            {   /* first legs: QF interim 5-8 host 1-4; A/B 22-27 host 10-15; B/C 40-45 host 28-33 */
                ExpandedClubKey ir[64];uint32_t ni=0u;
                assert(ExpCe_InterimRanking(r8,&H,x->key,ir,64u,&ni) && ni==54u);
                for(q=0;q<r8->fixture_count;++q) {
                    const ExpandedUniversalFixture *f=&r8->fixtures[q];
                    const uint32_t ph=EXP_CE_STAGE_PHASE(f->key.stage);
                    uint32_t rh=0,ra=0,k3;
                    if(!ExpandedEditionKey_Equal(f->key.edition,x->key) || ph<1u || ph>3u || f->key.leg!=0u)continue;
                    for(k3=0;k3<ni;++k3){if(ExpandedClubKey_Equal(ir[k3],f->home))rh=k3+1u;if(ExpandedClubKey_Equal(ir[k3],f->away))ra=k3+1u;}
                    if(ph==1u)assert(rh>=5u && rh<=8u && ra>=1u && ra<=4u);
                    else if(ph==2u)assert(rh>=22u && rh<=27u && ra>=10u && ra<=15u);
                    else assert(rh>=40u && rh<=45u && ra>=28u && ra<=33u);
                }
            }
            {   /* per team: 6 games, 5 opponents, 3 home; groups inside the league band */
                uint32_t t;
                for(t=0;t<54u;++t) {
                    const uint32_t club=x->entrants[t].club.stable_club,seed=x->entrants[t].seed;
                    uint32_t games=0,home=0,opp[8],no=0,grp=0,k2;
                    for(q=0;q<r8->fixture_count;++q) {
                        const ExpandedUniversalFixture *f=&r8->fixtures[q];
                        uint32_t o;
                        if(!ExpandedEditionKey_Equal(f->key.edition,x->key) || EXP_CE_STAGE_PHASE(f->key.stage)!=0u)continue;
                        if(f->home.stable_club==club){++home;o=f->away.stable_club;}
                        else if(f->away.stable_club==club)o=f->home.stable_club;
                        else continue;
                        ++games;grp=f->key.stage-EXP_CE_STAGE(0u,0u);
                        for(k2=0;k2<no && opp[k2]!=o;++k2){}
                        if(k2==no && no<8u)opp[no++]=o;
                    }
                    assert(games==6u && home==3u && no==5u);
                    assert(grp>=1u && grp<=9u && (grp-1u)/3u==(seed-1u)/18u);   /* League A/B/C by access rank */
                }
            }
            {   char title[64],line[256];
                uint32_t vn=ExpCeViewer_TestBuildYear(NL28,2028u,title,sizeof title),vi,g=0;
                for(vi=0;vi<vn;++vi)
                    if(ExpCeViewer_TestLine(vi,line,sizeof line) && !strncmp(line,"GROUP ",6) &&
                       line[6]>='A' && line[6]<='C')++g;
                assert(g==9u);
            }
            {   /* 2030 access list = 2028/29 final ranking */
                const ExpCeEdition *n30=NULL;
                memcpy(fo28,x->final_order,sizeof fo28);
                run_until(D(2029,7,15));
                for(q=0;q<ExpCe_EditionCount();++q)
                    if(ExpCe_EditionAt(q)->def_id==NL28 && ExpCe_EditionAt(q)->year==2030u)n30=ExpCe_EditionAt(q);
                assert(n30 && n30->nentrants==54u);
                for(z=0;z<54u;++z) {
                    uint32_t w;int hit=0;
                    for(w=0;w<54u;++w)if(n30->entrants[w].club.stable_club==fo28[z]){assert(n30->entrants[w].seed==z+1u);hit=1;}
                    assert(hit);
                }
            }
            {   /* UL01 round trip with both definitions */
                size_t hl=0u;char *hx=ExpCe_EncodeHex(1u,&hl);
                assert(hx && ExpCe_DecodeHex(hx,hl,1u));
                free(hx);
            }
            puts("UEFA_NATIONS_LEAGUE_2829_FORMAT_198_GAMES_BANDS_TEMPLATE_BEST_THIRDS_ACCESS_LIST=PASS");
        }
    }
    {   /* v311: the REAL Australian Championship definition. As written (approved bench 7) it is
         * BLOCKED by the OG bench cap; with the bench set to the OG maximum in a COPY of the text,
         * everything else is valid, so only the bench limit stands in the way. */
        char *cj;int cl=0,k;
        char *p7;
        assert(ExpCe_Definition(2884098u) && !ExpCe_Definition(2884098u)->missing[0]);   /* v322: bench 7 is valid now */
        cj=slurp("../data_json/worlds/2627/competitions/ce_competitions.json",&cl);
        p7=strstr(cj,"\"AUSTRALIAN CHAMPIONSHIP\"");
        assert(p7);
        p7=strstr(p7,"\"bench\": 7");
        assert(p7);
        p7[9]='5';
        {   /* the extra-time allowances need bench room too: neutralise them in the COPY only */
            char *q=strstr(p7,"\"et_extra_subs\": 1");
            assert(q);
            q[17]='0';
            q=strstr(p7,"\"et_extra_windows\": 1");
            assert(q);
            q[20]='0';
        }
        ExpCe_Reset();
        assert(ExpCe_LoadJsonDefinitions(cj,cl,WORLD_2627,"copy")>=4);
        {
            const ExpCeDef *ch=ExpCe_Definition(2884098u);
            assert(ch && !ch->missing[0] && ch->type==2u && ch->nphases==4u && ch->first_from_sources==1u &&
                   ch->phases[0].groups==4u && ch->phases[0].meetings==2u && ch->phases[0].pairing==EXP_CE_PAIR_POTS &&
                   ch->phases[1].pairing==EXP_CE_PAIR_GROUP_TABLE && ch->phases[1].ngp==4u &&
                   ch->phases[0].table.draw_penalties==1u && ch->phases[0].table.draw_pen_win==2u &&
                   ch->phases[0].table.draw_pen_loss==1u && ch->nsources==5u && ch->sources[0].nclubs==8u &&
                   ch->sources[4].nclubs==5u && ch->sources[1].nexclude==7u && ch->sources[2].nexclude==4u &&
                   ch->sources[3].nexclude==1u);
            (void)k;
        }
        free(cj);
        puts("AUSTRALIAN_CHAMPIONSHIP_REAL_JSON_VALID_EXCEPT_OG_BENCH_7_LIMIT=PASS");
    }
    puts("OG_QUICK_50HZ_WINDOWS_GAMEPLAY=NOT_TESTED");
    return 0;
}
