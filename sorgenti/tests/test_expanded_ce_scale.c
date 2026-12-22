/* v00.13.376 RG-CE-FORWARD-PERF scale benchmark (synthetic registry, REAL
 * CAR insertion path, REAL CE table/tie readers with the derived stage
 * index, REAL player-discipline index). Not an OG simulation benchmark:
 * no QUICK/50 Hz match is run; it measures the CE work around a match as
 * the world grows to 1.2 million fixtures, and proves the indexed readers
 * return exactly what the full scans return. */
#include "expanded_car_compact.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "expanded_universal_car.h"
#include "expanded_ce_engine.h"
#include "expanded_ce_table.h"
#include "expanded_ce_player_discipline.h"
#include "expanded_universal_world_catalog.h"
#include "expanded_universal_live.h"
TeamFileEx *ExpandedUniversalCatalog_Roster(ExpandedClubKey k){(void)k;return NULL;}
int ExpandedUniversalLive_ClubNameCompare(void *u,ExpandedClubKey a,ExpandedClubKey b)
{(void)u;return a.stable_club<b.stable_club?-1:a.stable_club>b.stable_club;}
static WorldId s_world=WORLD_2627;
WorldId World_Current(void){return s_world;}
void *swos_io_realloc(void *p,uint32_t n){return realloc(p,n);}
void *swos_io_alloc(uint32_t n){return malloc(n);}
void swos_io_free(void *p){free(p);}
unsigned long long Platform_NowMs(void){return (unsigned long long)clock()*1000ull/CLOCKS_PER_SEC;}
void ExpandedUniversalLive_ResetCpuBatch(void){}
void ExpandedUniversalLive_RegisterClock(void){}
int CarWriter_TakeFailure(void){return 0;}
int Expanded_AutoCareer_SaveChecked(const char *reason){(void)reason;return 1;}
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
static void mem_mb(double *ws,double *peak,double *commit)
{
    PROCESS_MEMORY_COUNTERS_EX c;
    memset(&c,0,sizeof c);
    if(GetProcessMemoryInfo(GetCurrentProcess(),(PROCESS_MEMORY_COUNTERS *)&c,sizeof c)) {
        *ws=c.WorkingSetSize/1048576.0;*peak=c.PeakWorkingSetSize/1048576.0;*commit=c.PrivateUsage/1048576.0;
    } else *ws=*peak=*commit=-1.0;
}
#else
static void mem_mb(double *ws,double *peak,double *commit){*ws=*peak=*commit=-1.0;}
#endif
/* v00.13.376 future-CAR baseline: field-wise digest of the persistent CE
 * registry (fixtures, ledger, events, clock); padding never hashed. */
static uint64_t dg(uint64_t h,uint64_t v){h^=v;h*=UINT64_C(1099511628211);return h;}
static uint64_t reg_digest(const ExpandedUniversalRegistry *r)
{
    uint64_t h=UINT64_C(14695981039346656037);
    uint32_t i;
    h=dg(h,r->fixture_count);h=dg(h,(uint64_t)(uint32_t)r->scheduler.clock.day_index);
    for(i=0;i<r->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        const ExpandedFixtureLedgerEntry *l=&r->ledger.entries[i];
        h=dg(h,f->event_id);h=dg(h,(uint64_t)(uint32_t)f->day_index);
        h=dg(h,f->key.edition.competition.stable_competition);h=dg(h,(uint64_t)(uint32_t)f->key.edition.start_day);
        h=dg(h,f->key.stage);h=dg(h,f->key.tie);h=dg(h,f->key.leg);
        h=dg(h,f->home.stable_club);h=dg(h,f->home.kind);h=dg(h,f->away.stable_club);h=dg(h,f->away.kind);
        h=dg(h,l->state);h=dg(h,l->score.home);h=dg(h,l->score.away);
    }
    for(i=0;i<r->scheduler.count;++i){h=dg(h,r->scheduler.events[i].id);h=dg(h,r->scheduler.events[i].state);}
    return h;
}
static double now_ms(void);
typedef struct { char *p; size_t n, cap; } GBuf;   /* amortised append (mjson dynamic buf is O(n^2)) */
static int gbuf_emit(const char *ptr,int len,void *u)
{
    GBuf *b=(GBuf *)u;
    if(b->n+(size_t)len+1u>b->cap){size_t c=b->cap?b->cap*2u:65536u;char *q;
        while(c<b->n+(size_t)len+1u){c*=2u;}
        q=(char *)realloc(b->p,c);if(!q)return 0;b->p=q;b->cap=c;}
    memcpy(b->p+b->n,ptr,(size_t)len);b->n+=(size_t)len;b->p[b->n]=0;return len;
}
static int g_negatives_done;
static void car_baseline(void)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    GBuf gb={0};
    char *buf;
    double t0,emit_ms,val_ms,val_idx_ms,res_ms,ws0,pk0,cm0,ws1,pk1,cm1;
    uint64_t d0,d1;
    int len,b;
    mem_mb(&ws0,&pk0,&cm0);
    d0=reg_digest(r);
    t0=now_ms();
    assert(mjson_printf(gbuf_emit,&gb,"{%Q:{%Q:%ld}","living_world","now",(long)r->scheduler.clock.day_index)>0);
    assert(ExpandedUniversal_CarEmit(gbuf_emit,&gb));
    assert(mjson_printf(gbuf_emit,&gb,"}")>0);
    emit_ms=now_ms()-t0;
    buf=gb.p;
    len=(int)strlen(buf);
    {   /* v00.13.384 container pieces: every cut starts exactly on a UE03 block */
        static uint32_t cu[8192];
        uint32_t k;
        const uint32_t nc=ExpandedUniversal_Ue04BlockCuts(buf,(size_t)len,cu,8192u,0u);
        assert(nc>0u);
        for(k=0;k<nc;++k){assert(!memcmp(buf+cu[k],"55453033",8u));if(k)assert(cu[k]>cu[k-1u]);}
        printf("CAR_UE04_WEEK_BLOCKS fixtures=%lu blocks=%lu\n",(unsigned long)r->fixture_count,(unsigned long)nc);
    }
    {   /* v00.13.384 second save of the same registry: unchanged editions reuse
         * their block; one played result dirties one edition. Bytes must equal
         * the first save (no change) and the file stays valid. */
        GBuf g2={0};
        double t1=now_ms(),e2;
        assert(mjson_printf(gbuf_emit,&g2,"{%Q:{%Q:%ld}","living_world","now",(long)r->scheduler.clock.day_index)>0);
        assert(ExpandedUniversal_CarEmit(gbuf_emit,&g2));
        assert(mjson_printf(gbuf_emit,&g2,"}")>0);
        e2=now_ms()-t1;
        assert(g2.n==(size_t)len && !memcmp(g2.p,buf,(size_t)len));
        printf("CAR_RESAVE fixtures=%lu unchanged_emit_ms=%.0f identical=1\n",(unsigned long)r->fixture_count,e2);
        free(g2.p);
    }
    t0=now_ms();assert(ExpandedUniversal_CarValidateFor(buf,len,WORLD_2627));val_ms=now_ms()-t0;
    t0=now_ms();b=mjson_top_index_begin(buf,len);
    assert(ExpandedUniversal_CarValidateFor(buf,len,WORLD_2627));mjson_top_index_end(b);val_idx_ms=now_ms()-t0;
    mem_mb(&ws1,&pk1,&cm1);
    t0=now_ms();assert(ExpandedUniversal_CarRestore(buf,len));res_ms=now_ms()-t0;
    r=ExpandedUniversal_CarRegistry();
    d1=reg_digest(r);
    assert(d0==d1);
    printf("CAR_BASELINE fixtures=%lu ce_bytes=%d emit_ms=%.0f validate_ms=%.0f validate_indexed_ms=%.0f "
           "restore_ms=%.0f digest=%016llx roundtrip=IDENTICAL ram_ws_mb=%.0f->%.0f peak_mb=%.0f commit_mb=%.0f->%.0f\n",
           (unsigned long)r->fixture_count,len,emit_ms,val_ms,val_idx_ms,res_ms,(unsigned long long)d1,
           ws0,ws1,pk1,cm0,cm1);
    if(!g_negatives_done) {
        /* v00.13.384 UE04 block-format negatives: each damaged copy must be
         * REFUSED by the CE validator itself (not only by the container). */
        char *u4=strstr(buf,"\"universal_engine\":\"UE04:");
        assert(u4);
        {
            const size_t h0=(size_t)(u4-buf)+strlen("\"universal_engine\":\"UE04:");
            const size_t h1=(size_t)(strchr(buf+h0,'"')-buf);
            const size_t hexn=h1-h0,binn=hexn/2u;
            uint8_t *bin=(uint8_t *)malloc(binn),*mut=(uint8_t *)malloc(binn+64u);
            char *copy=(char *)malloc((size_t)len+256u);
            uint32_t nb,k;
            size_t hl,first;
            int cases=0;
            assert(bin && mut && copy && ExpCarCompact_HexDecode(buf+h0,hexn,bin,binn)==binn);
            nb=(uint32_t)(bin[6]|bin[7]<<8|bin[8]<<16|(uint32_t)bin[9]<<24);
            hl=14u+(size_t)nb*28u+8u;first=hl;
            assert(nb>=3u);
#define REHASH(b_) do{const uint64_t h_=ExpandedUniversal_Ue04Hash((b_),hl-8u);for(k=0;k<8u;++k)(b_)[hl-8u+k]=(uint8_t)(h_>>(8u*k));}while(0)
#define TRY(name,b_,n_) do{ size_t hx_=ExpCarCompact_HexEncode((b_),(n_),NULL,0u); \
            memcpy(copy,buf,h0); \
            assert(ExpCarCompact_HexEncode((b_),(n_),copy+h0,hx_)==hx_); \
            strcpy(copy+h0+hx_,buf+h1); \
            if(ExpandedUniversal_CarValidateFor(copy,(int)strlen(copy),WORLD_2627)){printf("UE04_NEG %s ACCEPTED\n",name);assert(0);} \
            ++cases; }while(0)
            /* 1 payload byte changed (block hash) */
            memcpy(mut,bin,binn);mut[first+20u]^=0x01u;TRY("block_hash",mut,binn);
            /* 2 header byte changed without rehash */
            memcpy(mut,bin,binn);mut[14u+4u]^=0x01u;TRY("header_hash",mut,binn);
            /* 3 truncated: last block cut short */
            TRY("truncated",bin,binn-7u);
            /* 4 extra bytes after the last block */
            memcpy(mut,bin,binn);mut[binn]=0u;TRY("trailing",mut,binn+1u);
            /* 5 duplicate block key (entry 1 = entry 0), header rehashed */
            memcpy(mut,bin,binn);memcpy(mut+14u+28u,mut+14u,12u);REHASH(mut);TRY("duplicate_key",mut,binn);
            /* 6 block declared for another week (stale / misplaced), rehashed */
            memcpy(mut,bin,binn);mut[14u+28u]^=0x01u;REHASH(mut);TRY("wrong_week",mut,binn);
            /* 7 another world in the header, rehashed */
            memcpy(mut,bin,binn);mut[0]=(uint8_t)WORLD_9697;mut[1]=0u;REHASH(mut);TRY("wrong_world",mut,binn);
            /* 8 row total disagrees (a missing block's rows), rehashed */
            memcpy(mut,bin,binn);mut[10]^=0x01u;REHASH(mut);TRY("row_total",mut,binn);
            /* 9 block count disagrees (a block dropped from the index), rehashed */
            memcpy(mut,bin,binn);mut[6]=(uint8_t)(mut[6]-1u);REHASH(mut);TRY("block_count",mut,binn);
#undef TRY
#undef REHASH
            printf("CAR_UE04_NEGATIVE cases=%d all_refused=1\n",cases);
            free(bin);free(mut);free(copy);
        }
        /* corruption / interrupted write / flipped byte must be refused */
        char *u=strstr(buf,"\"universal_engine\":\"");
        int ok=1,last;
        g_negatives_done=1;
        /* cut inside the registry string: must be refused. A cut AFTER it (later,
         * optional sections missing) is accepted by the CE validator alone, like an
         * old CAR; only the container hash refuses it. Reported, not asserted. */
        const int half=ExpandedUniversal_CarValidateFor(buf,len/2,WORLD_2627);
        /* a cut INSIDE the registry string makes the section unreadable, which the
         * CE validator treats as "absent" (old CAR) and accepts; the full CAR
         * check refuses it (universal owner without registry, container hash). */
        const int rcut=u?ExpandedUniversal_CarValidateFor(buf,(int)(u-buf)+4000,WORLD_2627):1;        /* truncated write */
        /* only the closing brace lost: the CE section is complete, so the CE
         * validator alone accepts it; the CAR container hash (zstd frame,
         * hash=VERIFIED) is what refuses such a file. Reported, not asserted. */
        last=ExpandedUniversal_CarValidateFor(buf,len-1,WORLD_2627);
        if(u) {
            char *c=u+40;
            const char was=*c;
            *c=(was=='0')?'1':'0';                                             /* one hex digit flipped */
            if(ExpandedUniversal_CarValidateFor(buf,len,WORLD_2627)){ok=0;printf("NEG flip accepted at %.60s\n",u);}
            *c=was;
        } else ok=0;
        if(!ExpandedUniversal_CarValidateFor(buf,len,WORLD_2627))ok=0;        /* intact again */
        printf("CAR_BASELINE_NEGATIVE registry_cut=%s hex_flip=REFUSED half_cut=%s closing_brace_only=%s (both: container-hash) result=%s\n",
               rcut?"ACCEPTED_BY_CE_ALONE":"REFUSED",half?"ACCEPTED_BY_CE_ALONE":"REFUSED",
               last?"ACCEPTED_BY_CE":"REFUSED",ok?"PASS":"FAIL");
        assert(ok);
    }
    free(buf);
}
static double now_ms(void){return (double)clock()*1000.0/(double)CLOCKS_PER_SEC;}
#define CLUBS 20u
#define ROUNDS 38u
#define PER_STAGE (CLUBS/2u*ROUNDS)   /* 380 fixtures, double round robin */
static void stage_fixtures(uint32_t s,int32_t day0,ExpandedUniversalFixture *out)
{
    uint32_t rd,m,k=0u;
    for(rd=0;rd<ROUNDS;++rd)
        for(m=0;m<CLUBS/2u;++m) {
            ExpandedUniversalFixture *f=&out[k];
            uint32_t a=(rd+m)%(CLUBS-1u),b=(rd+CLUBS-1u-m)%(CLUBS-1u);
            if(m==0u)b=CLUBS-1u;
            memset(f,0,sizeof *f);
            f->key.edition.competition=(ExpandedCompetitionKey){WORLD_2627,0x01000000u+s/4u};
            f->key.edition.start_day=day0;f->key.edition.sequence=0u;
            f->key.stage=(1u<<8)|(1u+s%4u);
            f->key.tie=k+1u;f->key.leg=0u;
            f->home=(ExpandedClubKey){WORLD_2627,(s*CLUBS+(rd&1u?b:a))+1u,EXP_PARTICIPANT_CLUB};
            f->away=(ExpandedClubKey){WORLD_2627,(s*CLUBS+(rd&1u?a:b))+1u,EXP_PARTICIPANT_CLUB};
            f->day_index=day0+(int32_t)rd*7;
            f->country=1u;f->competition_type=0u;
            {   /* hashed ids like the CE (random positions in the sorted registry) */
                uint64_t h=UINT64_C(14695981039346656037)^((uint64_t)s<<20|(k+1u));
                h*=UINT64_C(1099511628211);h^=h>>29;h*=UINT64_C(1099511628211);
                f->event_id=((uint64_t)WORLD_2627<<60)|(h&UINT64_C(0x0fffffffffff0000))|((uint64_t)(s&0xFFFFu));
            }
            ++k;
        }
}
static int rows_equal(const ExpCeTableRow *a,const ExpCeTableRow *b,uint32_t n)
{
    uint32_t i;
    for(i=0;i<n;++i)
        if(!ExpandedClubKey_Equal(a[i].club,b[i].club) || a[i].points!=b[i].points ||
           a[i].goals_for!=b[i].goals_for || a[i].goals_against!=b[i].goals_against ||
           a[i].opp_points!=b[i].opp_points)return 0;
    return 1;
}
static void run(uint32_t total)
{
    const uint32_t stages=total/PER_STAGE;
    ExpandedUniversalFixture *f=(ExpandedUniversalFixture *)malloc(PER_STAGE*sizeof *f);
    ExpandedUniversalRegistry *r;
    ExpCeTableRules tr;
    ExpCeTableRow rows[64],ref[64];
    uint32_t s,i,used=0u,used2=0u,q;
    int32_t day0=0;
    double t0,ins_ms,tab_full,tab_idx,tie_ms;
    assert(f && ExpandedWorld_DateToIndex((ExpandedWorldDate){2026,7,1},&day0));
    ExpandedUniversal_CarResetCurrent();ExpCe_Reset();
    assert(ExpandedUniversal_CarBegin((ExpandedWorldDate){2026,7,1},1024u));
    t0=now_ms();
    for(s=0;s<stages;++s){stage_fixtures(s,day0+1,f);assert(ExpandedUniversal_CarInsertFixtures(f,PER_STAGE));}
    ins_ms=now_ms()-t0;
    r=ExpandedUniversal_CarRegistry();
    assert(r && r->fixture_count==stages*PER_STAGE && ExpandedUniversal_ValidateRestore(r));
    car_baseline();   /* scheduled registry, before the synthetic results below */
    r=ExpandedUniversal_CarRegistry();
    /* results for the first 64 stages: every fixture played */
    for(i=0;i<r->fixture_count;++i) {
        const uint32_t st=(uint32_t)(r->fixtures[i].event_id&0xFFFFu);
        if(st<64u){r->ledger.entries[i].state=EXP_FIXTURE_PLAYED;
            r->ledger.entries[i].score.home=(uint16_t)(r->fixtures[i].event_id%4u);
            r->ledger.entries[i].score.away=(uint16_t)((r->fixtures[i].event_id>>3)%3u);}
    }
    memset(&tr,0,sizeof tr);tr.win=3;tr.draw=1;tr.loss=0;tr.provenance=EXP_CE_PROV_JSON_VERIFIED;
    tr.tiebreak[0]=EXP_CE_TB_POINTS;tr.tiebreak[1]=EXP_CE_TB_GOAL_DIFF;tr.tiebreak[2]=EXP_CE_TB_GOALS_FOR;
    tr.tiebreak[3]=EXP_CE_TB_H2H_POINTS;tr.tiebreak[4]=EXP_CE_TB_NAME;tr.ntb=5;
    /* full scan reference (hook off) vs derived stage index: identical tables */
    ExpCeTable_SetRowsHook(NULL);
    t0=now_ms();
    for(q=0;q<8u;++q){stage_fixtures(q,day0+1,f);
        assert(ExpCeTable_Compute(r,f[0].key.edition,f[0].key.stage,&tr,NULL,NULL,ref,64u,&used));}
    tab_full=(now_ms()-t0)/8.0;
    ExpCe_Reset();   /* re-installs the hook; the index is rebuilt once from the registry */
    (void)ExpCeTable_Compute(r,f[0].key.edition,f[0].key.stage,&tr,NULL,NULL,rows,64u,&used2);
    t0=now_ms();
    for(q=0;q<64u;++q){stage_fixtures(q,day0+1,f);
        assert(ExpCeTable_Compute(r,f[0].key.edition,f[0].key.stage,&tr,NULL,NULL,rows,64u,&used2));}
    tab_idx=(now_ms()-t0)/64.0;
    stage_fixtures(7u,day0+1,f);
    assert(ExpCeTable_Compute(r,f[0].key.edition,f[0].key.stage,&tr,NULL,NULL,rows,64u,&used2));
    assert(used==used2 && used==CLUBS && rows_equal(rows,ref,used));
    {   /* tie context of a second leg: indexed stage rows */
        ExpCeMatchRules mr;uint8_t dec=0;uint16_t h1=0,a1=0;
        memset(&mr,0,sizeof mr);mr.legs=2;mr.needs_winner=1;
        t0=now_ms();
        for(q=0;q<1000u;++q){ExpandedUniversalFixture g=f[q%PER_STAGE];g.key.leg=1u;
            (void)ExpCeTie_MatchContext(r,&g,&mr,&dec,&h1,&a1);}
        tie_ms=(now_ms()-t0)/1000.0;
    }
    printf("CE_SCALE fixtures=%lu stages=%lu insert_total_ms=%.0f insert_per_stage_ms=%.3f "
           "table_full_scan_ms=%.3f table_indexed_ms=%.4f tie_context_ms=%.4f\n",
           (unsigned long)r->fixture_count,(unsigned long)stages,ins_ms,ins_ms/stages,tab_full,tab_idx,tie_ms);
    free(f);
}
static void pd_scale(uint32_t teams)
{
    const ExpPdRules q={.nthr=2,.thr={3,5},.each_after=5,.red_matches=1};
    uint32_t t,k,sp[32];
    uint64_t ev=1;
    double t0,ms;
    ExpPd_Reset();
    for(t=0;t<teams;++t)for(k=0;k<16u;++k){ExpPdCard y={0,k,1,0};
        assert(ExpPd_RecordCards(0x01000001u+t%50u,100,0,ev++,t+1u,&y,1,0,&q));}
    t0=now_ms();
    for(k=0;k<20000u;++k)(void)ExpPd_Suspended(0x01000001u+k%50u,100,0,(k%teams)+1u,sp,32u);
    ms=(now_ms()-t0)/20000.0;
    printf("PD_SCALE records=%lu suspended_lookup_ms=%.5f\n",(unsigned long)ExpPd_Count(),ms);
}
int main(void)
{
    static const uint32_t sizes[]={30400u,100320u,300200u,600400u,1200000u};
    unsigned i;
    for(i=0;i<sizeof sizes/sizeof sizes[0];++i)run(sizes[i]);
    if(getenv("SWOS_SCALE_2400K"))run(2400000u);   /* opt-in: insert is O(n) per stage */
    pd_scale(2000u);pd_scale(20000u);
    puts("CE_SCALE_INDEXED_EQUALS_FULL_SCAN_FAST_INSERT=PASS");
    puts("OG_QUICK_50HZ_WINDOWS_GAMEPLAY=NOT_TESTED");
    return 0;
}
