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
#include "expanded_ce_player_discipline.h"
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
__attribute__((unused)) static unsigned view_count(uint32_t def,const char *needle,uint32_t *total)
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
static int h_ins(void *u,const ExpandedUniversalFixture *f,uint32_t n){(void)u;return ExpandedUniversal_CarInsertFixtures(f,n);}
static int h_prune(void *u,ExpandedEditionKey e){(void)u;return ExpandedUniversal_CarPruneEdition(e);}
static int h_hold(void *u,ExpandedEditionKey e,int h){(void)u;return ExpandedUniversal_CarHoldEdition(e,h);}
static int h_res(void *u,uint64_t id,int32_t d){(void)u;return ExpandedUniversal_CarRescheduleEvent(id,d);}
static int h_arch(void *u,ExpandedEditionKey e,uint32_t c,uint32_t r,int32_t d)
{(void)u;return ExpandedUniversal_ArchiveCloseEdition(e,c,r,d);}
static int h_club(void *u,ExpandedClubKey k){(void)u;return k.stable_club!=0u;}
static uint32_t h_div(void *u,uint8_t c,uint8_t d,ExpandedClubKey *o,uint32_t cap)
{(void)u;(void)c;(void)d;(void)o;(void)cap;return 0u;}
static unsigned s_pso;
/* mock of the OG penalty routine (game: PenaltyShootoutScorerPair) */
static int h_pso(void *u,const ExpandedUniversalFixture *f,uint16_t *ph,uint16_t *pa)
{(void)u;++s_pso;*ph=(f->event_id&1u)?5u:4u;*pa=(f->event_id&1u)?4u:5u;return 1;}
static const ExpCeHost H={h_ins,h_prune,h_hold,h_res,h_arch,h_club,NULL,NULL,h_div,h_pso};
static int32_t D(int y,int m,int d)
{
    int32_t out=-1;
    assert(ExpandedWorld_DateToIndex((ExpandedWorldDate){(uint16_t)y,(uint8_t)m,(uint8_t)d},&out));
    return out;
}
static ExpandedUniversalRegistry *R(void){return ExpandedUniversal_CarRegistry();}
static unsigned s_games,s_admin,s_real,s_pens;
static int s_custom;
static uint64_t s_seed;
/* OG mock: a level 1-1 after 120 minutes decided on penalties, as the OG
 * adapters do for a single-leg knockout */
static int og_mock(void *u,const ExpandedUniversalFixture *f,ExpandedUniversalMatchWitness *w)
{
    ExpandedFixtureScore admin;
    const char *why=NULL;
    (void)u;++s_games;
    memset(w,0,sizeof *w);
    w->key=f->key;w->home=f->home;w->away=f->away;w->day_index=f->day_index;
    if(ExpCeAdmin_Decide(f,&admin,&why)) {      /* same hook as the native runner */
        ++s_admin;
        w->score=admin;w->valid=1u;
        return 1;
    }
    ++s_real;
    if(s_custom) {   /* Art 20.02 case: fixed results by club pair (A..D = 1:1..1:4) */
        static const struct {uint32_t h,a;uint16_t hg,ag;} R5[]={
            {0x10001u,0x10003u,1,0},{0x10002u,0x10004u,1,0},{0x10001u,0x10004u,0,1},{0x10002u,0x10003u,0,1},
            {0x10001u,0x10002u,1,1},{0x10003u,0x10004u,0,1}};
        unsigned k;
        w->score=(ExpandedFixtureScore){0u,0u,0u,0u,0u};
        for(k=0;k<6u;++k)if(R5[k].h==f->home.stable_club && R5[k].a==f->away.stable_club){w->score.home=R5[k].hg;w->score.away=R5[k].ag;}
        if(s_custom==2 && f->home.stable_club==0x10003u && f->away.stable_club==0x10004u){w->score.home=0u;w->score.away=0u;}
        for(k=0;k<6u;++k)if(R5[k].a==f->home.stable_club && R5[k].h==f->away.stable_club){w->score.home=R5[k].ag;w->score.away=R5[k].hg;}
        if(EXP_CE_STAGE_GROUP(f->key.stage)==EXP_CE_KO_GROUP){w->score.home=2u;w->score.away=0u;}
        w->valid=1u;
        return 1;
    }
    {   const uint64_t v=f->event_id*UINT64_C(0x9E3779B97F4A7C15)+s_seed;
        const uint16_t hg=(uint16_t)((v>>17)%4u),ag=(uint16_t)((v>>29)%3u);
        ExpCeMatchRules mr;uint8_t decides=0;uint16_t h1=0,a1=0;
        w->score=(ExpandedFixtureScore){hg,ag,0u,0u,0u};
        if((v>>7)%3u==0u){w->pc_side[w->npcards]=0u;w->pc_player[w->npcards]=(uint16_t)((v>>11)%4u);
            w->pc_yellow[w->npcards]=1u;w->pc_red[w->npcards]=0u;++w->npcards;}       /* yellow, home */
        if((v>>9)%41u==0u){w->pc_side[w->npcards]=1u;w->pc_player[w->npcards]=(uint16_t)((v>>13)%11u);
            w->pc_yellow[w->npcards]=0u;w->pc_red[w->npcards]=1u;++w->npcards;}       /* dismissal, away */
        if(ExpCe_RulesForFixture(f,&mr,NULL) && ExpCeTie_MatchContext(R(),f,&mr,&decides,&h1,&a1) && decides &&
           (uint32_t)hg+h1==(uint32_t)ag+a1) {   /* level after 90 (aggregate): extra time + penalties */
            w->score.flags=(uint8_t)(EXP_CE_SCORE_EXTRA_TIME|EXP_CE_SCORE_PENALTIES);
            w->score.penalties_home=(v>>40)&1u?5u:3u;w->score.penalties_away=(v>>40)&1u?4u:5u;++s_pens;
        }
    }
    w->valid=1u;
    return 1;
}
static int ok_claim(void *u,const ExpandedUniversalRegistry *r,const ExpandedUniversalFixture *f)
{(void)u;(void)r;(void)f;return 1;}
static unsigned s_pd_rec;
static int ok_done(void *u,const ExpandedUniversalRegistry *r,
                   const ExpandedUniversalFixture *f,const ExpandedUniversalCompletion *p)
{(void)u;(void)r;if(ExpandedUniversal_PlayerDisciplineRecord(f,&p->witness))++s_pd_rec;return 1;}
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
            assert(ExpandedUniversal_RunDue(r,today,&OPS)==EXP_UNIVERSAL_OK);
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
__attribute__((unused)) static const ExpCeEdition *edition_of(uint32_t comp,uint16_t year)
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
__attribute__((unused)) static void add_league_first_season(uint8_t country,uint8_t comp_id,uint32_t clubs)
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
/* v00.13.358 EURO 2028 scenarios: the qualifying ranking is rearranged when
 * its snapshot is taken (test hook) so that 0, 1, 2 reserved host places are
 * used, plus a case that needs the SUPPLEMENTARY final draw (2 paths, three
 * designated groups: two hosts and NIR in the play-offs). Each scenario plays
 * the real JSON from 1 July 2026 to the final: early draw 4/12/2027,
 * play-offs (two-leg ties / paths, extra time, penalties), groups, knockout.
 * Isolated C (mocked OG score, no disk): NOT gameplay, NOT Windows. */
static const uint32_t ENG=20492,IRL=20516,SCO=20520,WAL=20528,NIR=20512;
static int s_scn;
static void move_to(uint32_t *o,uint32_t n,uint32_t club,uint32_t rank)
{
    uint32_t i,j;
    for(i=0;i<n && o[i]!=club;++i){}
    assert(i<n);
    if(i<rank-1u)for(j=i;j<rank-1u;++j)o[j]=o[j+1u];
    else for(j=i;j>rank-1u;--j)o[j]=o[j-1u];
    o[rank-1u]=club;
}
static void hook(uint32_t def,uint32_t *o,uint32_t n)
{
    if(def==13176834u && n==54u && s_scn==3){move_to(o,n,NIR,17);return;}   /* NIR = a UNL League B group winner */
    if(def!=13180930u || n!=54u)return;
    switch(s_scn) {
    case 0: move_to(o,n,ENG,1);move_to(o,n,IRL,2);move_to(o,n,SCO,3);move_to(o,n,WAL,4);break;   /* all direct */
    case 1: move_to(o,n,ENG,1);move_to(o,n,IRL,2);move_to(o,n,SCO,3);move_to(o,n,WAL,30);break;  /* one host reserved */
    case 2: move_to(o,n,ENG,1);move_to(o,n,IRL,2);move_to(o,n,SCO,30);move_to(o,n,WAL,31);break; /* two reserved */
    default:   /* four hosts not direct: two reserved, two in the play-offs with NIR -> supplementary */
        move_to(o,n,SCO,21);move_to(o,n,WAL,22);move_to(o,n,ENG,23);move_to(o,n,IRL,24);move_to(o,n,NIR,40);break;
    }
}
static void scenario(int scn,const char *json,int len)
{
    const uint32_t EU=13180930u;
    const ExpCeEdition *x=NULL;
    const ExpandedUniversalRegistry *r;
    uint32_t q,cnt[9]={0},nd=0,nr=0,np=0,pool[16],fin[32],nfin=0u,g;
    uint8_t mode_at_draw=0;
    s_scn=scn;s_seed=(uint64_t)scn*7919u;s_pens=0;s_pso=0;s_pd_rec=0;
    ExpandedUniversal_CarResetCurrent();
    ExpCe_Reset();
    ExpCe_TestSetInterimHook(hook);
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},64u));
    assert(ExpCe_LoadJsonDefinitions(json,len,WORLD_2627,"ce_competitions.json")>=3);
    assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
    run_until(D(2027,12,5));
    for(q=0;q<ExpCe_EditionCount();++q)if(ExpCe_EditionAt(q)->def_id==EU)x=ExpCe_EditionAt(q);
    assert(x && x->ninterim==54u && !x->block);
    mode_at_draw=x->edraw_mode;
    {   /* Art 64 resets wired to the phases: after the qualifying groups (play-offs drawn,
         * not played yet) every unused yellow is cleared; suspensions stay */
        uint32_t ty=1,tsy=0,tsr=0;
        ExpPd_Totals(EU,x->key.start_day,x->key.sequence,&ty,&tsy,&tsr);
        assert(ty==0u);
    }
    assert(ExpCe_AllocationPreview(EU,x->interim_order,54u,&nd,&nr,&np,pool));
    printf("EURO_SCN %d reserved=%u pool=%u early_draw_mode=%u\n",scn,nr,np,(unsigned)mode_at_draw);
    assert(nr==(scn==0?0u:scn==1?1u:2u));
    assert(mode_at_draw==(scn==3?3u:2u));            /* conditional, or deferred -> supplementary */
    {   /* placeholders / deferred slots never in position 1; UL05 round trip keeps the draw */
        size_t hl=0u;char *hx;
        uint32_t s1[16][6];
        memcpy(s1,x->edraw_slot,sizeof s1);
        for(g=0;g<x->edraw_groups;++g)assert(x->edraw_slot[g][0]<0xFFFFFF00u);
        {   /* pots 1-3 hold 18 known teams; pot 4 = the remaining known qualified teams
             * + one placeholder per tie/path: known placed, open slots = placeholders
             * (conditional) or only the designated groups (supplementary) */
            uint32_t known=0,open=0,s3;
            for(g=0;g<x->edraw_groups;++g)for(s3=0;s3<4u;++s3){if(x->edraw_slot[g][s3]>=0xFFFFFF00u)++open;else ++known;}
            printf("EURO_SCN %d early draw: known=%u open=%u\n",scn,known,open);
            assert(known+open==24u && known==20u+nr-(scn==3?1u:0u) && open==(nr==0u?4u:nr==1u?3u:2u)+(scn==3?1u:0u));
        }
        hx=ExpCe_EncodeHex(1u,&hl);assert(hx && strstr(hx,"554c3035"));   /* "UL05" */
        assert(ExpCe_DecodeHex(hx,hl,1u));free(hx);
        for(q=0;q<ExpCe_EditionCount();++q)if(ExpCe_EditionAt(q)->def_id==EU)x=ExpCe_EditionAt(q);
        assert(x->edraw_mode==mode_at_draw && !memcmp(s1,x->edraw_slot,sizeof s1));
    }
    run_until(D(2028,7,12));
    r=R();x=NULL;
    for(q=0;q<ExpCe_EditionCount();++q)if(ExpCe_EditionAt(q)->def_id==EU)x=ExpCe_EditionAt(q);
    assert(x && x->state==EXP_CE_ED_COMPLETED && x->nfinal==54u && x->edraw_mode==1u);
    for(q=0;q<r->fixture_count;++q) {
        const ExpandedUniversalFixture *f=&r->fixtures[q];
        const uint32_t ph=EXP_CE_STAGE_PHASE(f->key.stage);
        if(!ExpandedEditionKey_Equal(f->key.edition,x->key))continue;
        assert(r->ledger.entries[q].state==EXP_FIXTURE_PLAYED);
        ++cnt[ph];
        if(ph==4u) {
            uint32_t s2,z,hh;
            for(s2=0;s2<2u;++s2) {
                const uint32_t c=s2?f->away.stable_club:f->home.stable_club;
                for(hh=0,z=0;z<nfin;++z)if(fin[z]==c)hh=1;
                if(!hh)fin[nfin++]=c;
            }
        }
    }
    printf("EURO_SCN %d games po=%u/%u/%u groups=%u ko=%u finalists=%u pens=%u position_pso=%u\n",scn,cnt[1],cnt[2],cnt[3],cnt[4],
           cnt[5]+cnt[6]+cnt[7]+cnt[8],nfin,s_pens,s_pso);
    assert(cnt[0]==192u && cnt[4]==36u && cnt[5]+cnt[6]+cnt[7]+cnt[8]==15u && nfin==24u);
    if(nr==0u)assert(cnt[1]==8u && !cnt[2] && !cnt[3]);
    else if(nr==1u)assert(!cnt[1] && cnt[2]==6u && cnt[3]==3u);
    else assert(!cnt[1] && cnt[2]==4u && cnt[3]==2u);
    {   /* Art 64 through the real completion path: records kept per EURO edition only,
         * no pending YELLOW suspension survives the end of the qualifying competition
         * except new ones from the final tournament (2nd/4th yellow rule) */
        uint32_t k2,susp=0;
        printf("EURO_SCN %d player discipline records=%u completions=%u\n",scn,(unsigned)ExpPd_Count(),s_pd_rec);
        assert(ExpPd_Count()>0u && s_pd_rec>=243u);
        for(k2=0;k2<x->nentrants;++k2){uint32_t pl[16];
            susp+=ExpPd_Suspended(EU,x->key.start_day,x->key.sequence,x->entrants[k2].club.stable_club,pl,16);}
        printf("EURO_SCN %d pending suspensions at the end=%u\n",scn,(unsigned)susp);
        {   char *t=ExpPd_Encode();assert(t && ExpPd_Validate(t));free(t);}
    }
    {   /* qualified hosts / NIR in their designated groups */
        static const uint32_t des[5][2]={{20528,1},{20492,2},{20516,5},{20520,6},{20512,4}};
        uint32_t k;
        for(k=0;k<5u;++k)
            for(q=0;q<r->fixture_count;++q){const ExpandedUniversalFixture *f=&r->fixtures[q];
                if(ExpandedEditionKey_Equal(f->key.edition,x->key) && EXP_CE_STAGE_PHASE(f->key.stage)==4u &&
                   (f->home.stable_club==des[k][0] || f->away.stable_club==des[k][0]))
                    assert(f->key.stage==EXP_CE_STAGE(4u,des[k][1]));}
    }
}
/* Art 20.02 (generic MATCH_PENALTIES): A and B level on points (4), goals for (2)
 * and against (2), last group match A-B drawn, nobody else on 4 points -> one
 * ranking shoot-out by the host routine, stored on that fixture; score, points
 * and goals unchanged; the shoot-out winner ranks first. A variant where C
 * also has 4 points must NOT trigger it. */
static void pso_case(int variant)
{
    static const char J[]="{\"schema\":1,\"competitions\":[{\"id\":13180674,\"name\":\"PSO TEST\",\"country\":201,\"type\":2,"
      "\"match\":{\"bench\":5,\"subs\":5,\"windows\":3,\"provenance\":\"VERIFIED\"},"
      "\"table\":{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"H2H_POINTS\",\"H2H_GOAL_DIFF\",\"H2H_GOALS_FOR\",\"GOAL_DIFF\",\"GOALS_FOR\",\"MATCH_PENALTIES\",\"LOT\"],\"provenance\":\"VERIFIED\"},"
      "\"expiry\":{\"date\":\"12-31\",\"year_offset\":0},"
      "\"phases\":[{\"kind\":\"TABLE\",\"groups\":1,\"meetings\":1,\"qualify\":2,"
      "\"round_template\":[[[0,2],[1,3]],[[0,3],[1,2]],[[0,1],[2,3]]],"
      "\"window\":{\"first\":\"09-01\",\"last\":\"09-30\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":2,\"international_breaks\":\"\"},"
      "\"first_edition_days\":[\"2026-09-05\",\"2026-09-10\",\"2026-09-15\"]},"
      "{\"kind\":\"KNOCKOUT\",\"pairing\":\"SOURCES\",\"higher_home\":1,\"ties\":[{\"home\":{\"rank\":1},\"away\":{\"rank\":2}}],"
      "\"match\":{\"legs\":1,\"extra_time\":1,\"penalties\":1},"
      "\"window\":{\"first\":\"10-01\",\"last\":\"10-30\",\"weekdays\":\"MON,TUE,WED,THU,FRI,SAT,SUN\",\"rest\":2,\"international_breaks\":\"\"}}],"
      "\"first_edition\":{\"year\":2026,\"entrants\":[{\"club\":\"1:1\",\"source\":\"VERIFIED\"},{\"club\":\"1:2\",\"source\":\"VERIFIED\"},"
      "{\"club\":\"1:3\",\"source\":\"VERIFIED\"},{\"club\":\"1:4\",\"source\":\"VERIFIED\"}]}}]}";
    const ExpandedUniversalRegistry *r;
    uint32_t q,found=0;
    ExpandedUniversal_CarResetCurrent();
    ExpCe_Reset();
    s_custom=variant;s_pso=0;
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},64u));
    assert(ExpCe_LoadJsonDefinitions(J,(int)strlen(J),WORLD_2627,"pso")==1);
    if(ExpCe_Definition(13180674u)&&ExpCe_Definition(13180674u)->missing[0])fprintf(stderr,"PSO_DEF %s\n",ExpCe_Definition(13180674u)->missing);
    assert(ExpCe_Definition(13180674u) && !ExpCe_Definition(13180674u)->missing[0]);
    assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
    run_until(D(2026,10,31));
    r=R();
    for(q=0;q<r->fixture_count;++q) {
        const ExpandedUniversalFixture *f=&r->fixtures[q];
        const ExpandedFixtureLedgerEntry *l=&r->ledger.entries[q];
        if(f->key.edition.competition.stable_competition!=13180674u)continue;
        if(l->score.flags&EXP_CE_SCORE_POSITION_PSO) {
            ++found;
            assert(l->score.home==1u && l->score.away==1u && l->score.penalties_home!=l->score.penalties_away);
            {   /* the shoot-out winner is first in the table (points 4 / 4, goals equal) */
                ExpCeTableRules tr;ExpCeTableRow rows[8];uint32_t used=0;
                const uint32_t win=l->score.penalties_home>l->score.penalties_away?f->home.stable_club:f->away.stable_club;
                assert(ExpCe_TableRules(f->key.edition,f->key.stage,&tr));
                assert(ExpCeTable_Compute(r,f->key.edition,f->key.stage,&tr,NULL,NULL,rows,8,&used) && used==4u);
                assert(rows[0].club.stable_club==0x10004u);              /* D 6 points */
                assert(rows[1].club.stable_club==win && rows[1].points==4u && rows[2].points==4u);
            }
        }
    }
    if(variant==2){assert(found==0u && s_pso==0u);s_custom=0;   /* four clubs on 4 points: no shoot-out */
        puts("EURO_ART_20_02_NOT_APPLIED_WITH_MORE_CLUBS_LEVEL=PASS");return;}
    assert(found==1u && s_pso==1u);
    s_custom=0;
    puts("EURO_ART_20_02_GROUP_END_PENALTIES_RANKING_ONLY=PASS");
}
int main(void)
{
    pso_case(1);
    pso_case(2);
    int len=0;
    char *json=slurp("../data_json/worlds/2627/competitions/ce_competitions.json",&len);
    int s;
    for(s=0;s<4;++s)scenario(s,json,len);
    free(json);
    puts("EURO2028_PLAYOFF_FORMULAS_0_1_2_RESERVED_EARLY_DRAW_CONDITIONAL_SUPPLEMENTARY_UL05=PASS");
    puts("OG_QUICK_50HZ_WINDOWS_GAMEPLAY=NOT_TESTED");
    return 0;
}
