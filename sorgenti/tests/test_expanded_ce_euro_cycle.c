/* v00.13.360 RG-T European cycle continuity: the REAL ce_competitions.json
 * (UEFA Nations League 2026/27 + 2028/29 profile, EURO 2028, EURO 2032+)
 * runs through the SAME generic Competition Engine from START 01/07/2026
 * for more than 10 consecutive editions, with SAVE/CONTINUE (CAR emit ->
 * restore -> UL lifecycle + PD01 decode) in the middle of the EURO 2032
 * qualifiers. EURO 2032: European Qualifiers League 1 (3x12, 2 opponents
 * per pot, 1H/1A) and League 2 (3x6, pot partner home and away), hosts
 * ITA/TUR automatic (they play the qualifiers), 20 qualified before the
 * play-offs, 16 play-off teams in 4 paths, 24-team final tournament with
 * hosts in pot 1. Isolated: real engine/registry/CAR codec, MOCKED OG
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
#include "expanded_international_windows.h"
#include "expanded_fifa_ranking.h"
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
static WorldId s_world=WORLD_2627;
WorldId World_Current(void){return s_world;}
void *swos_io_realloc(void *p,uint32_t n){return realloc(p,n);}
void *swos_io_alloc(uint32_t n){return malloc(n);}
void swos_io_free(void *p){free(p);}
unsigned long long Platform_NowMs(void){return 0;}
void ExpandedUniversalLive_ResetCpuBatch(void){}
void ExpandedUniversalLive_RegisterClock(void){}
int CarWriter_TakeFailure(void){return 0;}
static char s_disk[1<<24];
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
static int h_pso(void *u,const ExpandedUniversalFixture *f,uint16_t *ph,uint16_t *pa)
{(void)u;*ph=(f->event_id&1u)?5u:4u;*pa=(f->event_id&1u)?4u:5u;return 1;}
static const ExpCeHost H={h_ins,h_prune,h_hold,h_res,h_arch,h_club,NULL,NULL,h_div,h_pso};
static int32_t D(int y,int m,int d)
{
    int32_t out=-1;
    assert(ExpandedWorld_DateToIndex((ExpandedWorldDate){(uint16_t)y,(uint8_t)m,(uint8_t)d},&out));
    return out;
}
static ExpandedUniversalRegistry *R(void){return ExpandedUniversal_CarRegistry();}
static unsigned s_hist_runs;
static int og_mock(void *u,const ExpandedUniversalFixture *f,ExpandedUniversalMatchWitness *w)
{
    ExpandedFixtureScore admin;
    const char *why=NULL;
    (void)u;
    memset(w,0,sizeof *w);
    w->key=f->key;w->home=f->home;w->away=f->away;w->day_index=f->day_index;
    if(ExpCe_HistoricalResult(f,&admin)){w->score=admin;w->valid=1u;++s_hist_runs;return 1;}
    if(ExpCeAdmin_Decide(f,&admin,&why)){w->score=admin;w->valid=1u;return 1;}
    {   const uint64_t v=f->event_id*UINT64_C(0x9E3779B97F4A7C15)+UINT64_C(77);
        const uint16_t hg=(uint16_t)((v>>17)%4u),ag=(uint16_t)((v>>29)%3u);
        ExpCeMatchRules mr;uint8_t decides=0;uint16_t h1=0,a1=0;
        w->score=(ExpandedFixtureScore){hg,ag,0u,0u,0u};
        if((v>>7)%3u==0u){w->pc_side[w->npcards]=0u;w->pc_player[w->npcards]=(uint16_t)((v>>11)%4u);
            w->pc_yellow[w->npcards]=1u;++w->npcards;}
        if(ExpCe_RulesForFixture(f,&mr,NULL) && ExpCeTie_MatchContext(R(),f,&mr,&decides,&h1,&a1) && decides &&
           (uint32_t)hg+h1==(uint32_t)ag+a1) {
            w->score.flags=(uint8_t)(EXP_CE_SCORE_EXTRA_TIME|EXP_CE_SCORE_PENALTIES);
            w->score.penalties_home=(v>>40)&1u?5u:3u;w->score.penalties_away=(v>>40)&1u?4u:5u;
        }
    }
    w->valid=1u;
    return 1;
}
static int ok_claim(void *u,const ExpandedUniversalRegistry *r,const ExpandedUniversalFixture *f)
{(void)u;(void)r;(void)f;return 1;}
static int ok_done(void *u,const ExpandedUniversalRegistry *r,
                   const ExpandedUniversalFixture *f,const ExpandedUniversalCompletion *p)
{(void)u;(void)r;(void)ExpandedUniversal_PlayerDisciplineRecord(f,&p->witness);
    (void)ExpandedUniversal_FifaRecord(f,&p->witness.score,NULL);   /* same call as the durable completion */
    return 1;}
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
static const ExpCeEdition *edition_of(uint32_t comp,uint16_t year)
{
    uint32_t i;
    for(i=0;i<ExpCe_EditionCount();++i) {
        const ExpCeEdition *e=ExpCe_EditionAt(i);
        if(e->key.competition.stable_competition==comp && e->year==year)return e;
    }
    return NULL;
}
static const char *s_json;static int s_len;
/* editions kept in the UL lifecycle (archived ones live in the edition archive;
 * blocked editions of unrelated club competitions are rebuilt, not saved) */
static uint32_t live_editions(void)
{
    uint32_t i,n=0u;
    for(i=0;i<ExpCe_EditionCount();++i)if(ExpCe_EditionAt(i)->state!=EXP_CE_ED_ARCHIVED && !ExpCe_EditionAt(i)->block){++n;
        if(getenv("EDLIST"))fprintf(stderr,"LIVE %lu %u %s block=%u\n",(unsigned long)ExpCe_EditionAt(i)->def_id,(unsigned)ExpCe_EditionAt(i)->year,ExpCe_StateName(ExpCe_EditionAt(i)->state),(unsigned)ExpCe_EditionAt(i)->block);}
    return n;
}
static const uint32_t NL26=13176834u,NL28=13177090u,EU28=13180930u,EU32=13181186u,WC26=13116930u,WCQ=13185026u;
/* Count only the European-cycle competitions before applying the witness
 * capacity: unrelated club competitions also run in the full JSON. */
static int european_cycle_target(uint32_t c)
{return c==NL26 || c==NL28 || c==EU28 || c==EU32 || c==WC26 || c==WCQ;}
/* completed editions seen (archived ones leave the live list at CONTINUE) */
static uint32_t s_done_c[64];static uint16_t s_done_y[64];static uint32_t s_ndone;
static void tally(void)
{
    uint32_t i,k;
    for(i=0;i<ExpCe_EditionCount();++i) {
        const ExpCeEdition *e=ExpCe_EditionAt(i);
        if(e->state<EXP_CE_ED_COMPLETED || !european_cycle_target(e->key.competition.stable_competition))continue;
        for(k=0;k<s_ndone;++k)if(s_done_c[k]==e->key.competition.stable_competition && s_done_y[k]==e->year)break;
        if(k==s_ndone){
            assert(s_ndone<sizeof s_done_c/sizeof s_done_c[0]);
            s_done_c[s_ndone]=e->key.competition.stable_competition;s_done_y[s_ndone++]=e->year;
        }
    }
}
static void save_restore(void)
{
    tally();
    static char disk[1<<24];
    int len;
    const int32_t today=R()->scheduler.clock.day_index;
    const uint32_t nfix=R()->fixture_count,ned=live_editions(),npd=ExpPd_Count(),nfr=ExpFifa_EventCount();
    assert(Expanded_AutoCareer_SaveChecked("euro-cycle"));
    memcpy(disk,s_disk,(size_t)s_disk_len);len=s_disk_len;disk[len]=0;
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();ExpPd_Reset();
    assert(ExpCe_LoadJsonDefinitions(s_json,s_len,WORLD_2627,"ce_competitions.json")>=4);
    assert(ExpandedUniversal_CarValidate(disk,len));
    assert(ExpandedUniversal_CarRestore(disk,len));
    {   char *hex=ExpandedUniversal_CarTakeLifecycle();
        assert(hex && ExpCe_DecodeHex(hex,strlen(hex),WORLD_2627));free(hex);
    }
    {   char *pd=ExpandedUniversal_CarTakePlayerDiscipline();
        if(pd){assert(ExpPd_Decode(pd));free(pd);}
    }
    {   /* as the live restore: seed reloaded at the CAR day, then FR01 */
        char *fr=ExpandedUniversal_CarTakeFifa();
        int fl=0;char *fj=slurp("../data_json/worlds/2627/rankings/fifa_nations.json",&fl);
        ExpFifa_Reset();
        assert(ExpFifa_LoadSeedJson(fj,fl,today));free(fj);
        if(fr){assert(ExpFifa_Decode(fr));free(fr);}
    }
    assert(ExpCe_ValidateAfterRestore(R(),&H)>=0);
    printf("RESTORE day=%ld/%ld fixtures=%u/%u editions=%u/%u\n",(long)R()->scheduler.clock.day_index,(long)today,(unsigned)R()->fixture_count,(unsigned)nfix,(unsigned)live_editions(),(unsigned)ned);
    assert(R()->scheduler.clock.day_index==today && R()->fixture_count==nfix && live_editions()==ned);
    assert(ExpPd_Count()==npd && ExpFifa_EventCount()==nfr);
    printf("SAVE_CONTINUE day=%ld fixtures=%u editions=%u player_discipline=%u OK\n",
           (long)today,(unsigned)nfix,(unsigned)ned,(unsigned)npd);
}
static const uint32_t ITA=(80u<<8)|24u,TUR=(80u<<8)|46u;   /* "80:23" / "80:45" -> file<<8 | ordinal+1 */
static void check_euro32(uint16_t year,int hosts)
{
    const ExpandedUniversalRegistry *r=R();
    const ExpCeEdition *x=edition_of(EU32,year);
    uint32_t q,cnt[8]={0},gm[7]={0},home[64]={0},games[64]={0},nfin=0u,fin[32];
    uint32_t clubs[64],nc=0u;
    int ita_fin=0,tur_fin=0;
    assert(x && x->state==EXP_CE_ED_COMPLETED && !x->block && x->nentrants==54u && x->ninterim==54u);
    for(q=0;q<r->fixture_count;++q) {
        const ExpandedUniversalFixture *f=&r->fixtures[q];
        const uint32_t ph=EXP_CE_STAGE_PHASE(f->key.stage),g=EXP_CE_STAGE_GROUP(f->key.stage);
        ExpandedWorldDate dt;
        if(!ExpandedEditionKey_Equal(f->key.edition,x->key))continue;
        assert(r->ledger.entries[q].state==EXP_FIXTURE_PLAYED);
        ++cnt[ph];
        assert(ExpandedWorld_IndexToDate(f->day_index,&dt));
        if(ph==0u) {
            uint32_t s,k;
            assert(dt.year==year-1u && dt.month>=9u && dt.month<=11u);
            assert(g>=1u && g<=6u);++gm[g];
            for(s=0;s<2u;++s) {
                const uint32_t c=s?f->away.stable_club:f->home.stable_club;
                for(k=0;k<nc && clubs[k]!=c;++k){}
                if(k==nc){assert(nc<64u);clubs[nc++]=c;}
                ++games[k];if(!s)++home[k];
            }
        }
        if(ph==1u || ph==2u)assert(dt.year==year && dt.month==3u);
        if(ph>=3u)assert(dt.year==year && (dt.month==6u || dt.month==7u));
        if(ph==3u) {
            uint32_t s,z,hh;
            for(s=0;s<2u;++s){const uint32_t c=s?f->away.stable_club:f->home.stable_club;
                for(hh=0,z=0;z<nfin;++z)if(fin[z]==c)hh=1;
                if(!hh)fin[nfin++]=c;
                if(c==ITA)ita_fin=(int)g;
                if(c==TUR)tur_fin=(int)g;}
        }
    }
    printf("EURO%u qualifiers L1=%u/%u/%u L2=%u/%u/%u play-offs=%u+%u final=%u+%u finalists=%u host_groups ITA=%d TUR=%d\n",
           (unsigned)year,gm[1],gm[2],gm[3],gm[4],gm[5],gm[6],cnt[1],cnt[2],cnt[3],
           cnt[4]+cnt[5]+cnt[6]+cnt[7],nfin,ita_fin,tur_fin);
    assert(gm[1]==36u && gm[2]==36u && gm[3]==36u && gm[4]==18u && gm[5]==18u && gm[6]==18u);
    assert(cnt[0]==162u && nc==54u);
    for(q=0;q<nc;++q)assert(games[q]==6u && home[q]==3u);          /* 6 games, 3 home 3 away */
    assert(cnt[1]==8u && cnt[2]==4u && cnt[3]==36u && cnt[4]+cnt[5]+cnt[6]+cnt[7]==15u && nfin==24u);
    if(hosts)assert(ita_fin && tur_fin && ita_fin!=tur_fin);   /* both in pot 1: different groups */
    {   /* League 1 = UNL ranks 1-36, League 2 = 37-54 (entrant seeds) */
        uint32_t k;
        for(k=0;k<x->nentrants;++k) {
            const uint32_t c=x->entrants[k].club.stable_club,sd=x->entrants[k].seed;
            int inl1=0;
            for(q=0;q<r->fixture_count;++q){const ExpandedUniversalFixture *f=&r->fixtures[q];
                if(ExpandedEditionKey_Equal(f->key.edition,x->key) && EXP_CE_STAGE_PHASE(f->key.stage)==0u &&
                   (f->home.stable_club==c || f->away.stable_club==c)){inl1=EXP_CE_STAGE_GROUP(f->key.stage)<=3u;break;}}
            assert(sd>=1u && sd<=54u && inl1==(sd<=36u));
        }
    }
}
/* played fixtures of an edition (all / pre-START historical / post-START historical) */
static void count_played(const ExpCeEdition *x,uint32_t *all,uint32_t *pre,uint32_t *post,uint32_t *sched)
{
    const ExpandedUniversalRegistry *r=R();
    uint32_t q;
    *all=*pre=*post=*sched=0u;
    for(q=0;q<r->fixture_count;++q) {
        const ExpandedFixtureLedgerEntry *l=&r->ledger.entries[q];
        if(!ExpandedEditionKey_Equal(r->fixtures[q].key.edition,x->key))continue;
        if(l->state!=EXP_FIXTURE_PLAYED){++*sched;continue;}
        ++*all;
        if(l->score.flags&EXP_CE_SCORE_HISTORICAL_PRE)++*pre;
        else if(l->score.flags&EXP_CE_SCORE_HISTORICAL)++*post;
    }
}
static void check_wcq(uint16_t year,int hosts)
{
    const ExpandedUniversalRegistry *r=R();
    const ExpCeEdition *x=edition_of(WCQ,year);
    static const uint32_t ESP=(80u<<8)|43u,POR=(80u<<8)|35u;   /* "80:42" / "80:34" */
    uint32_t q,cnt[3]={0},k,esp=0,por=0;
    assert(x && x->state>=EXP_CE_ED_COMPLETED && !x->block && x->nentrants==54u && x->nfinal==54u);
    for(q=0;q<r->fixture_count;++q) {
        const ExpandedUniversalFixture *f=&r->fixtures[q];
        ExpandedWorldDate dt;
        const uint32_t ph=EXP_CE_STAGE_PHASE(f->key.stage);
        if(!ExpandedEditionKey_Equal(f->key.edition,x->key))continue;
        assert(r->ledger.entries[q].state==EXP_FIXTURE_PLAYED && ph<3u);
        ++cnt[ph];
        assert(ExpandedWorld_IndexToDate(f->day_index,&dt));
        if(ph==0u)assert(dt.year==year-1u && dt.month>=9u && dt.month<=11u);
        else assert(dt.year==year && dt.month==3u);
    }
    for(k=0;k<16u;++k){uint32_t z;   /* the 16 places won: unique */
        for(z=0;z<k;++z)assert(x->final_order[z]!=x->final_order[k]);
        if(x->final_order[k]==ESP)esp=1;
        if(x->final_order[k]==POR)por=1;}
    printf("WCQ%u groups=%u play-offs=%u+%u places=16 hosts_ESP_POR=%u%u\n",(unsigned)year,cnt[0],cnt[1],cnt[2],esp,por);
    assert(cnt[0]==162u && cnt[1]==8u && cnt[2]==4u);
    if(hosts)assert(esp && por);
}
int main(void)
{
    uint32_t i,done=0u,nl=0u,eu=0u;
    char *json=slurp("../data_json/worlds/2627/competitions/ce_competitions.json",&s_len);
    s_json=json;
    {   int wl=0;char *wj=slurp("../data_json/worlds/2627/competitions/international_windows.json",&wl);
        assert(ExpIntl_LoadJson(wj,wl) && ExpIntl_Count()>0u);free(wj);
    }
    ExpandedUniversal_CarResetCurrent();
    ExpCe_Reset();
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},64u));
    assert(ExpCe_LoadJsonDefinitions(json,s_len,WORLD_2627,"ce_competitions.json")>=4);
    {   int fl=0;char *fj=slurp("../data_json/worlds/2627/rankings/fifa_nations.json",&fl);
        assert(ExpFifa_LoadSeedJson(fj,fl,D(2026,7,1)) && ExpFifa_Active());free(fj);
    }
    assert(ExpCe_BeginWorld(R(),&H,WORLD_2627,2026));
    {   /* World Cup 2026 historical exception */
        const ExpCeEdition *w;
        uint32_t all,pre,post,sched;
        run_until(D(2026,7,1));
        w=edition_of(WC26,2026);
        assert(w && !w->block);
        count_played(w,&all,&pre,&post,&sched);
        printf("WC2026 START played=%u pre_start=%u post=%u scheduled=%u fifa_events=%u ct_gate=%d\n",
               all,pre,post,sched,(unsigned)ExpFifa_EventCount(),ExpCe_NationalCoachGate());
        /* 79 before START already played (no FIFA update), the 01/07 games revealed that day only */
        assert(pre==79u && all==79u+post && post+sched==9u && ExpFifa_EventCount()==post && ExpCe_NationalCoachGate());
        run_until(D(2026,7,8));
        save_restore();                       /* SAVE/CONTINUE inside the World Cup */
        run_until(D(2026,7,18));
        w=edition_of(WC26,2026);
        count_played(w,&all,&pre,&post,&sched);
        assert(all==103u && post==24u && ExpCe_NationalCoachGate());   /* the final not revealed yet */
        run_until(D(2026,7,20));
        w=edition_of(WC26,2026);
        count_played(w,&all,&pre,&post,&sched);
        printf("WC2026 END played=%u pre_start=%u post=%u fifa_events=%u historical_runs=%u ct_gate=%d top4=%lu,%lu,%lu,%lu\n",
               all,pre,post,(unsigned)ExpFifa_EventCount(),s_hist_runs,ExpCe_NationalCoachGate(),
               (unsigned long)w->final_order[0],(unsigned long)w->final_order[1],(unsigned long)w->final_order[2],(unsigned long)w->final_order[3]);
        assert(w->state>=EXP_CE_ED_COMPLETED && all==104u && pre==79u && post==25u && w->nfinal==48u);
        assert(ExpFifa_EventCount()==25u && !ExpCe_NationalCoachGate());
        /* ESP champion, ARG runner-up, ENG third, FRA fourth (row528 placements) */
        assert(w->final_order[0]==20523u && w->final_order[1]==20993u && w->final_order[2]==20492u && w->final_order[3]==20496u);
    }
    run_until(D(2030,4,20));
    check_wcq(2030,1);
    run_until(D(2031,10,20));                /* in the middle of the EURO 2032 qualifiers */
    {   const ExpCeEdition *x=edition_of(EU32,2032);
        assert(x && x->state!=EXP_CE_ED_COMPLETED);
    }
    save_restore();
    run_until(D(2032,7,20));                 /* completed, not yet archived (expiry 31/07) */
    check_euro32(2032,1);
    run_until(D(2034,4,20));
    check_wcq(2034,0);
    run_until(D(2035,10,1));
    save_restore();
    run_until(D(2036,7,20));
    check_euro32(2036,0);
    run_until(D(2038,4,20));
    check_wcq(2038,0);
    run_until(D(2040,7,20));
    check_euro32(2040,0);
    run_until(D(2040,8,1));
    tally();
    for(i=0;i<s_ndone;++i) {
        const uint32_t c=s_done_c[i];
        assert(european_cycle_target(c));
        printf("COMPLETED %lu %u\n",(unsigned long)c,(unsigned)s_done_y[i]);
        ++done;if(c==NL26||c==NL28)++nl;else if(c==EU28||c==EU32)++eu;
    }
    printf("EUROPEAN_CYCLE completed editions=%u (Nations League %u, EURO %u)\n",done,nl,eu);
    assert(nl>=7u && eu>=4u && done>=15u);   /* + World Cup 2026 + WC qualifiers 2030/2034/2038 */
    free(json);
    puts("WC2026_HISTORICAL_WCQ_UEFA_2030_2034_2038_EUROPEAN_CYCLE_2026_2040_EURO2032_10_EDITIONS_SAVE_CONTINUE=PASS");
    puts("OG_QUICK_50HZ_WINDOWS_GAMEPLAY=NOT_TESTED");
    return 0;
}
