/* Fase 2 — validator + capability matrix over the REAL data of a world:
 * data_json/worlds/2627/competitions/{leagues,league_calendar,ce_competitions}.json
 * read by the SAME builder the runtime uses (expanded_ce_definitions.c).
 * Prints one matrix row per definition (file + field of every gap).
 * Static data check only: no match, no Windows, no gameplay. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "expanded_ce_engine.h"
#include "expanded_ce_player_discipline.h"
#include "expanded_universal_json_leagues.h"
#include "world.h"
#include "expanded_ce_shared_pool_data.h"
/* v00.13.387 test stub: the 2627 off-file pools of src/world_data.c (kWorld2627Pools) */
static const TeamPool s_test_pools[]={{20,194,"ITALY_POOL.json",42,0},{46,191,"BRAZIL_POOL.json",43,0},
    {35,192,"SPAIN_POOL.json",4,0},{14,193,"GERMANY_POOL.json",4,0},{25,195,"HOLLAND_POOL.json",6,0},
    {29,196,"PORTUGAL_POOL.json",5,0}};
const TeamPool *World_TeamPools(int32_t *c){*c=6;return s_test_pools;}
#include "expanded_world_live.h"
void *swos_io_realloc(void *p,uint32_t n){return realloc(p,n);}
WorldId World_Current(void){return WORLD_2627;}
/* v311: definitions.c loads the shared pool (identity helpers of the native world) */
/* v317 START regression: actual baked native end, not an all-zero mock. */
uint16_t _teamsCountryNumbers[256]={[255]=2313u};
uint8_t World_FileCountry(uint8_t f){return f==100u?20u:f==101u?8u:f==102u?44u:f==104u?43u:f==105u?45u:f==106u?46u:f==107u?48u:f==108u?49u:f;}   /* 101 = England, 102 = Australia */   /* file 100 = Italy's second team file */
uint16_t World_Slot(uint8_t f,uint8_t o){return (uint16_t)((f==100u||f==101u||f==102u||f==104u||f==105u||f==106u||f==107u||f==108u?256u:0u)+o);}
uint16_t World_SlotTeam(uint8_t c,uint16_t slot){if(c==45u && slot>=256u)return (uint16_t)((105u<<8)|(slot&255u));
    if(c==46u && slot>=256u)return (uint16_t)((106u<<8)|(slot&255u));
    if(c==48u && slot>=256u)return (uint16_t)((107u<<8)|(slot&255u));
    if(c==49u && slot>=256u)return (uint16_t)((108u<<8)|(slot&255u));
    if(c==20u && slot>=256u)return (uint16_t)((100u<<8)|(slot&255u));
    if(c==8u && slot>=256u)return (uint16_t)((101u<<8)|(slot&255u));
    if(c==44u && slot>=256u)return (uint16_t)((102u<<8)|(slot&255u));
    if(c==43u && slot>=256u)return (uint16_t)((104u<<8)|(slot&255u));
    return (uint16_t)(((uint16_t)c<<8)|slot);}
uint16_t World_FirstYear(void){return 2026u;}
const char *swos_data_path(const char *rel,char *buf,uint32_t sz)
{snprintf(buf,sz,"../%s",rel);return buf;}
static const char *prov(uint8_t p)
{return p==EXP_CE_PROV_OG_NATIVE?"OG_NATIVE":p==EXP_CE_PROV_JSON_VERIFIED?"VERIFIED":
        p==EXP_CE_PROV_JSON_TEMPLATE?"GAME_TEMPLATE":"MISSING";}
/* Exact converted pool reader: display homonyms and existing placeholders
 * keep their identities; a native coach may occupy all 23 bytes. */
static void bound_pool_reader_test(void)
{
    const char *coach="Pyatetskiy Korneev Niki";
    PlayerFile records[22]={{0}};
    char j[8192],hex[SQX_MATCH_HEX_LEN+1];
    for(unsigned mode=0;mode<6u;++mode) {
        unsigned n=0;
        ExpCeSharedPoolRow row={0};
        TeamFileEx roster;
#define PUT(...) do { int z=snprintf(j+n,sizeof j-n,__VA_ARGS__); assert(z>=0 && (size_t)z<sizeof j-n);n+=(unsigned)z; } while(0)
        PUT("{\"roster\":{\"coach\":\"%s%s\",\"kit\":[[0,1,2,3,4],[0,1,2,3,4]],\"real_players\":[",coach,mode==4u?"X":"");
        for(unsigned i=0;i<22u;++i) {
            PlayerFile p={0};
            p.nationality=(int8_t)157;p.shirtNumber=(int8_t)(i+1u);
            p.positionAndFace=(uint8_t)((i?6u:0u)<<PF_POSITION_SHIFT);
            if(i==1u || i==2u || i==17u || i==18u)memcpy(p.playerName,"TEST",4u);
            else if(i==3u || i==4u || i==19u)memcpy(p.playerName,"SAME NAME",9u);
            else snprintf((char *)p.playerName,sizeof p.playerName,"P%u",i);
            if(mode==2u && i==19u)p.shirtNumber=4;
            records[i]=p;SqxMatch_Encode(&p,hex);
            if(i<16u)PUT("%s{\"slot\":%u,\"record\":\"%s\"}",i?",":"",i,hex);
            else {
                if(i==16u)PUT("],\"extra_players\":[");
                PUT("%s\"%s\"",i==16u?"":",",hex);
            }
        }
        PUT("]");
        if(mode!=5u) {
            PUT(",\"nativeBinding\":{\"clubUuid\":\"CLUB-A\",\"players\":[");
            for(unsigned i=0;i<(mode==3u?21u:22u);++i)
                PUT("%s{\"slot\":%u,\"metadata\":{\"uuid\":\"P%u\"}}",i?",":"",i,mode==1u && i==19u?3u:i);
            PUT("]}");
        }
        PUT("}}");
#undef PUT
        if(mode==5u) {assert(!ExpCeSharedPool_ReadReal(j,(int)n,&row));continue;}
        assert(ExpCeSharedPool_ReadReal(j,(int)n,&row));
        assert(ExpCeSharedPool_ReadExtra(j,(int)n,&row));
        if(mode==4u) {assert(!ExpCeSharedPool_ReadLook(j,(int)n,&row));continue;}
        assert(ExpCeSharedPool_ReadLook(j,(int)n,&row));
        if(mode==1u || mode==2u || mode==3u) {assert(!ExpCeSharedPool_CheckBound(j,(int)n,&row));continue;}
        assert(ExpCeSharedPool_CheckBound(j,(int)n,&row));
        ExpCeSharedPool_Materialize(&row,&roster);
        assert(!memcmp(roster.players,records,16u*sizeof(PlayerFile)));
        assert(!memcmp(row.extra,records+16,6u*sizeof(PlayerFile)));
        assert(!memcmp(roster.team.coachName,coach,23u));
        assert(roster.team.prShirtType==0u && roster.team.prBasicColor==2u);
    }
    puts("CE_BOUND_POOL_EXACT_TEST_HOMONYMS_COACH23_NEGATIVES=PASS");
}

int main(void)
{
    bound_pool_reader_test();
    uint32_t i,ready=0,missing=0,leagues=0,json=0,chain_ok=0,chain_bad=0;
    int n;
    {
        ExpandedLiveImportRuntime a={0};
        a.rows=2147u;a.accepted=2003u;a.excluded=119u;
        assert(!ExpandedWorldLive_ImportComplete(&a,1));
        a.ce_only=25u;
        assert(ExpandedWorldLive_ImportComplete(&a,1));
        assert(!ExpandedWorldLive_ImportComplete(&a,0));
        a.ce_only=24u;a.ce_only_rejected=1u;
        assert(ExpandedWorldLive_ImportRowsAccounted(&a));
        assert(!ExpandedWorldLive_ImportComplete(&a,1));
        a.ce_only=25u;a.ce_only_rejected=0u;a.catalog_rejected=1u;
        assert(!ExpandedWorldLive_ImportComplete(&a,1));
        a.catalog_rejected=0u;a.failed_files=1u;
        assert(!ExpandedWorldLive_ImportComplete(&a,1));
        a.failed_files=0u;a.ce_only=26u;
        assert(!ExpandedWorldLive_ImportComplete(&a,1));
        a.rows=2122u;a.ce_only=0u;
        assert(ExpandedWorldLive_ImportComplete(&a,1));
        puts("WORLD_IMPORT_ACCOUNTING_CE_ONLY_AND_NEGATIVES=PASS");
    }
    {
        ExpCeSharedPoolData sp={0};
        assert(ExpCeSharedPool_Load(&sp) && sp.n==92u);  /* 43 + 13 ARG pool clubs (08/12) */
        for(uint32_t k=0;k<sp.n;++k) {
            TeamFileEx roster;
            ExpCeSharedPool_Materialize(&sp.rows[k],&roster);
            assert(ExpCePool_IsReservedGlobal(_teamsCountryNumbers[255],sp.rows[k].global));
            assert(ExpCeSharedPool_SavedRosterOK(&sp,&roster));
            roster.team.globalTeamNumber=2440;
            assert(!ExpCeSharedPool_SavedRosterOK(&sp,&roster));
        }
        {TeamFileEx native={0};
         native.team.globalTeamNumber=2440;
         assert(ExpCeSharedPool_SavedRosterOK(&sp,&native));
         native.team.globalTeamNumber=2441;
         assert(!ExpCeSharedPool_SavedRosterOK(&sp,&native));}
        ExpCeSharedPool_Free(&sp);
    }
    assert(ExpandedUniversalJsonLeagues_Load());
    n=ExpCe_BuildWorldDefinitions(WORLD_2627);
    assert(n>0);
    {   /* Viewer ownership is explicit metadata, not a second sports model. */
        const unsigned ids[]={575490u,575746u,1361922u,1362178u};
        const unsigned native_ids[]={118u,119u,132u,163u};
        const unsigned phases[]={9u,8u,7u,6u};
        for(unsigned k=0;k<4;k++){
            const ExpCeDef *d=ExpCe_Definition(ids[k]);
            assert(d && d->viewer_button && d->viewer_native_id_plus_one==native_ids[k]+1u);
            assert(d->nphases==phases[k]);
            assert(strcmp(d->phases[d->nphases-1u].name,"FINAL")==0);
        }
        assert(strcmp(ExpCe_Definition(575490u)->phases[0].name,"4TH QUALIFYING ROUND")==0);
        assert(strcmp(ExpCe_Definition(575746u)->phases[0].name,"PRELIMINARY ROUND")==0);
        const unsigned nested[]={2885122u,2885378u,2887938u};
        for(unsigned k=0;k<3;k++){
            const ExpCeDef *d=ExpCe_Definition(nested[k]);
            assert(d && !d->viewer_button);
        }
        for(unsigned k=4;k<7;k++){
            const ExpCeDef *d=ExpCe_Definition(ExpCe_LeagueCompetitionId(44u,88u,k));
            assert(d && d->clubs==12u && d->division==k);
        }
        puts("CE_VIEWER_ALIASES_PHASES_AUS_PROMOTION_SCOPE=PASS");
    }
    {   struct ExpPdRules pl;memset(&pl,0,sizeof pl);   /* English league suspensions reach the engine */
        assert(ExpCe_PlayerDisciplineRules(154009857u,0u,&pl) && pl.nthr==4u && pl.thr[1]==10u &&
               pl.ban[1]==2u && pl.cut[1]==32u && pl.red_matches==1u);
        assert(ExpCe_PlayerDisciplineRules(154010625u,2u,&pl) && pl.cut[2]==46u);   /* League Two play-off */
        assert(pl.red_direct==2u && pl.pool==0x7F000008u);
        assert(ExpCe_PlayerDisciplineRules(575490u,0u,&pl) && pl.nthr==3u && pl.pool==0x7F000008u);  /* FA Cup */
        assert(ExpCe_PlayerDisciplineRules(575746u,6u,&pl) && !pl.nthr && pl.red_direct==2u);        /* EFL Cup SF */
    }
    printf("| id | origin | type | name | phases | table | match (bench/subs/win/disc) | rollover | status |\n");
    printf("|---|---|---|---|---|---|---|---|---|\n");
    for(i=0;i<ExpCe_DefinitionCount();++i) {
        const ExpCeDef *d=ExpCe_DefinitionAt(i);
        const ExpCePhaseDef *p0=&d->phases[0];
        const char *roll="-";
        if(d->origin==EXP_CE_ORIGIN_LEAGUE) {
            ++leagues;
            if(d->division==0u) {
                if(ExpCe_LeagueFamilyChainOk(d->country,d->comp_id)){++chain_ok;}
                else ++chain_bad;
            }
            roll=ExpCe_LeagueFamilyChainOk(d->country,d->comp_id)?"CHAIN_OK":
                 "DISTRIBUTION_RULE_MISSING";
        } else ++json;
        if(d->missing[0])++missing; else ++ready;
        printf("| %lu | %s | %u | %s | %u | %s %u-%u-%u | %u/%u/%u/%u %s | %s | %s |\n",
            (unsigned long)d->id,d->origin==EXP_CE_ORIGIN_LEAGUE?"leagues.json":d->source_file,
            (unsigned)d->type,d->name,(unsigned)d->nphases,prov(p0->table.provenance),
            (unsigned)p0->table.win,(unsigned)p0->table.draw,(unsigned)p0->table.loss,
            (unsigned)p0->match.bench,(unsigned)p0->match.subs,(unsigned)p0->match.windows,
            (unsigned)p0->match.discipline,prov(p0->match.provenance),roll,
            d->missing[0]?d->missing:"READY");
    }
    printf("\nSUMMARY definitions=%lu leagues=%lu json=%lu ready=%lu missing=%lu "
           "league_families_chain_ok=%lu league_families_need_rule=%lu\n",
           (unsigned long)ExpCe_DefinitionCount(),(unsigned long)leagues,
           (unsigned long)json,(unsigned long)ready,(unsigned long)missing,
           (unsigned long)chain_ok,(unsigned long)chain_bad);
    assert(leagues==147u /* v434 catalogue: + Colombia/Ecuador divisions after Chile */);      /* every division of leagues.json (04/12 National League + 3 NPL; 08/12 Argentina has 4 divisions; 09/12 Brazil C and D) */
    {   /* v309: the REAL Serie B definition: play-off for the 3rd promotion from the data */
        const ExpCeDef *sb=ExpCe_Definition(ExpCe_LeagueCompetitionId(20u,61u,1u));
        const ExpCeDef *sa=ExpCe_Definition(ExpCe_LeagueCompetitionId(20u,61u,0u));
        assert(sb && !sb->missing[0] && sb->promotion_playoff==1u && sb->nphases==4u &&
               sb->phases[0].qualify==8u && sb->phases[0].qualify_from==3u &&
               sb->phases[1].byes==2u && sb->phases[1].nrel==1u && sb->phases[1].rel[0]==4u &&
               sb->phases[2].nrel==2u && sb->phases[2].rel[1]==11u &&
               sb->phases[3].rel[0]==16u && sb->phases[3].rel[1]==21u &&
               sb->phases[1].match.rank_tiebreak==1u && sb->phases[1].match.extra_time==1u &&
               !sb->phases[1].match.penalties && sb->promoted==3u);
        assert(sa && sa->nphases==1u && !sa->promotion_playoff);   /* Serie A is unchanged */
        /* v311: Serie C (three parallel groups) promotes 4 for now: B relegates 3 direct + the
         * play-out loser, the play-out is ACTIVE, and the conditional gap rules are loaded */
        assert(sb->relegated==4u && sb->par_n==3u && sb->par_groups[0]==2u && sb->par_groups[2]==4u &&
               sb->par_per_group==1u && sb->par_extra==1u);
        assert(sb->has_playout==1u && sb->playout_hi==16u && sb->playout_lo==17u &&
               sb->playout_relegated_total==4u && ExpCe_PlayoutActive(sb) &&
               sb->playout.nrel==2u && sb->playout.rel[0]==7u && sb->playout.rel[1]==14u &&
               sb->playout.match.rank_tiebreak==2u && sb->playout_gap_min==4u);
        assert(sb->fin_gap_hi==3u && sb->fin_gap_lo==4u && sb->fin_gap_min==14u &&
               sb->phases[3].match.rank_tiebreak==2u);
        puts("SERIE_B_PLAYOFF_DEFINITION_FROM_REAL_JSON=PASS");
    }
    {   /* v311: regional finals series of the three playable Australian leagues from the real JSON */
        const ExpCeDef *nsw=ExpCe_Definition(ExpCe_LeagueCompetitionId(44u,88u,1u));
        const ExpCeDef *vic=ExpCe_Definition(ExpCe_LeagueCompetitionId(44u,88u,2u));
        const ExpCeDef *qld=ExpCe_Definition(ExpCe_LeagueCompetitionId(44u,88u,3u));
        assert(nsw && vic && qld && !nsw->missing[0] && !vic->missing[0] && !qld->missing[0]);
        assert(nsw->nphases==4u && vic->nphases==4u && qld->nphases==4u);
        assert(nsw->phases[0].qualify==6u && nsw->phases[1].byes==2u && nsw->phases[1].rel[0]==3u &&
               nsw->phases[2].rel[0]==7u && nsw->phases[3].rel[0]==14u);
        assert(qld->phases[0].qualify==4u && qld->phases[1].pairing==EXP_CE_PAIR_SOURCES &&
               qld->phases[1].nties==2u && qld->phases[2].tsrc[0][0][0]==3u &&   /* loser of QF */
               qld->phases[2].tsrc[0][1][0]==2u && qld->phases[3].nties==1u);     /* winner of EF */
        /* v311: bottom pools of the three pyramids from the shared pool (data: bottom_pools.json) */
        assert(nsw->pool_direct==1u && nsw->pool_playoff==1u && nsw->pool_n==3u && ExpCe_PlayoutActive(nsw) &&
               nsw->playout.rel[0]==6u && nsw->playout.rel[1]==13u && nsw->playout.higher_home==2u);
        assert(vic->pool_direct==3u && vic->pool_playoff==0u && vic->pool_n==4u);
        assert(qld->pool_direct==2u && qld->pool_playoff==0u && qld->pool_n==3u);
        {   uint32_t z;
            for(z=0u;z<nsw->pool_n;++z)assert((nsw->pool_clubs[z]>>16)==44u && (nsw->pool_clubs[z]&0xffffu)>=80u);
        }
        {   /* user 04/12: no promotion through the Championship; the NPL play-offs move clubs */
            const ExpCeDef *al=ExpCe_Definition(ExpCe_LeagueCompetitionId(44u,88u,0u));
            assert(al && al->xch_nbr==2u && al->xch_rel_from==11u && al->xch_nprev==12u && !al->xch_champ);
            puts("AUSTRALIAN_LEAGUE_NO_CUP_EXCHANGE=PASS");
        }
        puts("AUSTRALIAN_REGIONAL_FINALS_FROM_REAL_JSON_NSW_VIC_SIX_TEAMS_QLD_PAGE_BRACKET=PASS");
    }
    {   /* v311: the Australian Championship is defined from the real JSON but BLOCKED by the OG bench
         * limit (approved bench 7 > 5): no rule is altered to bypass it */
        const ExpCeDef *ch=ExpCe_Definition(2884098u);
        assert(ch && ch->type==2u && !ch->missing[0]);   /* v322: bench 7 is within the 15-seat bench */
        puts("AUSTRALIAN_CHAMPIONSHIP_DEFINED_UNBLOCKED_BENCH_UPTO_15=PASS");
    }
    assert(json==119u /* v434 catalogue (118 explicit definitions plus generated definition); previous additions: Chile Copa Chile, Supercopa, Chile 4 play-off, 3 continental registers (11/12) + Chile Copa de la Liga (11/12) + 11 Brazilian state cups (10/12: ES, PR, SC, Paulista, FGF, Fares Lopes, FMF, Alagoas, Paraiba, Lotese, Rio) + Supercopa Rei, Nordeste, Norte, Centro-Oeste, Verde, Sul-Sudeste, BRA Libertadores/Sudamericana registers (09/12) + Copa do Brasil (09/12) + Paulista, Baiano, Alagoano, Mineiro, Paranaense, Gaucho, Carioca and Catarinense state championships (09/12) + Bolivian promotion play-off,  Libertadores and Sudamericana qualifier registers (08/12) + Jordan Pro League, First and Second Division, FA Cup, Super Cup (04/12) + 9 Australian cup qualifiers (04/12) + FA Cup, EFL Cup, Community Shield (03/12) + 12 (Coppa Italia Serie D) + Cambodian leagues, play-off, Hun Sen Cup and Super Cup + Coppa Italia, + Coppa Italia Serie C + Serie C play-off (Serie D play-offs live inside the leagues), published by the inserter 03/12 */);          /* + FIFA World Cup 2026 historical, WC qualifiers UEFA 2030+ (v00.13.360); Copa Bolivia, Libertadores, Supercoppa, Australia Cup, Australian Championship, UEFA Nations League 2026/27 and 2028/29+ (v00.13.355), UEFA EURO 2028 (v00.13.357), UEFA EURO 2032+ (v00.13.360) */
    assert(chain_ok==90u && chain_bad==1u); /* Italy: parallel groups */
    puts("CE_REAL_DATA_VALIDATOR_AND_MATRIX=PASS_STATIC_DATA_ONLY");
    return 0;
}
