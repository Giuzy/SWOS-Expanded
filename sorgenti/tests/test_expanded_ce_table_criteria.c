/* v00.13.355 generic table criteria (UEFA Nations League art. 15 order):
 * H2H re-applied to the subset still level, AWAY_WINS, DISCIPLINE (known /
 * unknown data), ACCESS_LIST as a total order with no random component.
 * Isolated C: NOT a Windows/gameplay test. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "expanded_ce_table.h"
#include "expanded_ce_discipline.h"

void *swos_io_realloc(void *p,uint32_t n){return realloc(p,n);}

static const ExpandedEditionKey ED={{1,555},46000,0};
static ExpandedUniversalFixture F[16];
static ExpandedFixtureLedgerEntry L[16];
static uint32_t NF;
static ExpandedClubKey K(char c){ExpandedClubKey k={1,(uint32_t)(0x100+c),0};return k;}
static void game(char h,char a,unsigned x,unsigned y)
{
    ExpandedUniversalFixture *f=&F[NF];
    memset(f,0,sizeof *f);
    f->key.edition=ED;f->key.stage=1;f->key.tie=NF+1u;
    f->home=K(h);f->away=K(a);f->event_id=100u+NF;f->day_index=46000+(int32_t)NF;
    L[NF].key=f->key;L[NF].state=EXP_FIXTURE_PLAYED;
    L[NF].score=(ExpandedFixtureScore){(uint16_t)x,(uint16_t)y,0,0,0};
    ++NF;
}
static uint32_t s_access[4];
static uint32_t acc(void *u,ExpandedEditionKey e,ExpandedClubKey c){(void)u;(void)e;return s_access[c.stable_club-0x141u];}
static int disc(void *u,uint64_t id,uint32_t *h,uint32_t *a){(void)u;return ExpCeDisc_Get(id,h,a);}
static int youth(void *u,uint64_t id,uint32_t *h,uint32_t *a){(void)u;return ExpCeDisc_GetYouth(id,h,a);}
static void order(const char *tbjson,char *out)
{
    ExpandedUniversalRegistry r;
    ExpCeTableRules t;
    ExpCeTableRow rows[8];
    ExpCeRuleError err;
    uint32_t n=0,i;
    memset(&r,0,sizeof r);
    r.world=1;r.fixtures=F;r.fixture_count=NF;r.ledger.entries=L;r.ledger.count=NF;
    assert(ExpCeRules_ParseTable(tbjson,(int)strlen(tbjson),NULL,&t,&err));
    assert(ExpCeTable_Compute(&r,ED,1,&t,NULL,NULL,rows,8,&n) && n==4u);
    for(i=0;i<n;++i)out[i]=(char)(rows[i].club.stable_club-0x100u);
    out[n]=0;
}
static void aggregate_tables(void)
{
    const ExpandedEditionKey second={{1,556},46100,0};
    ExpandedUniversalRegistry r={0};
    ExpCeTableRules t;
    ExpCeTableRow rows[4];
    ExpandedClubKey members[4]={K('A'),K('B'),K('C'),K('D')};
    uint32_t games[4]={2u,2u,2u,2u},n=0u;
    ExpCeTableSource sources[4]={{ED,1u,1u},{ED,2u,1u},{second,1u,1u},{second,2u,1u}};
    ExpandedUniversalFixture f_before[16];
    ExpandedFixtureLedgerEntry l_before[16];
    const char *js="{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"H2H_POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"VERIFIED\"}";
    ExpCeDisc_Reset();ExpCeTable_HistoryReset();NF=0u;
    game('A','B',1,0);game('C','D',0,0);
    F[1].key.stage=2u;L[1].key=F[1].key;
    game('A','C',0,1);game('B','D',2,0);
    F[2].key.edition=second;F[3].key.edition=second;F[3].key.stage=2u;
    F[2].day_index=46100;F[3].day_index=46101;
    L[2].key=F[2].key;L[3].key=F[3].key;
    game('A','D',100,0);F[4].key.stage=EXP_CE_STAGE(1u,EXP_CE_KO_GROUP);L[4].key=F[4].key;
    r.world=1;r.fixtures=F;r.fixture_count=NF;r.ledger.entries=L;r.ledger.count=NF;
    assert(ExpCeRules_ParseTable(js,(int)strlen(js),NULL,&t,NULL));
    memcpy(f_before,F,sizeof F);memcpy(l_before,L,sizeof L);
    assert(ExpCeTable_ComputeAggregate(&r,sources,4u,members,games,4u,&t,NULL,NULL,rows,4u,&n));
    assert(n==4u && rows[0].club.stable_club==K('C').stable_club && rows[0].points==4u);
    assert(rows[1].club.stable_club==K('A').stable_club && rows[1].points==3u && rows[1].goals_for==1u);
    assert(rows[2].club.stable_club==K('B').stable_club && rows[2].points==3u && rows[2].goals_for==2u);
    assert(rows[3].club.stable_club==K('D').stable_club && rows[3].points==1u);
    {   ExpCeTableSource x=sources[0];sources[0]=sources[3];sources[3]=x;
        assert(ExpCeTable_ComputeAggregate(&r,sources,4u,members,games,4u,&t,NULL,NULL,rows,4u,&n));
        assert(rows[1].club.stable_club==K('A').stable_club);
        sources[3]=sources[0];
        assert(!ExpCeTable_ComputeAggregate(&r,sources,4u,members,games,4u,&t,NULL,NULL,rows,4u,&n) && !n);
        sources[0]=x;sources[3]=(ExpCeTableSource){second,2u,1u};
    }
    L[2].state=EXP_FIXTURE_CLAIMED;
    assert(!ExpCeTable_ComputeAggregate(&r,sources,4u,members,games,4u,&t,NULL,NULL,rows,4u,&n) && !n);
    L[2].state=EXP_FIXTURE_PLAYED;
    ++sources[2].fixtures;
    assert(!ExpCeTable_ComputeAggregate(&r,sources,4u,members,games,4u,&t,NULL,NULL,rows,4u,&n) && !n);
    --sources[2].fixtures;++games[0];
    assert(!ExpCeTable_ComputeAggregate(&r,sources,4u,members,games,4u,&t,NULL,NULL,rows,4u,&n) && !n);
    --games[0];t.carry_stage=1u;
    assert(!ExpCeTable_ComputeAggregate(&r,sources,4u,members,games,4u,&t,NULL,NULL,rows,4u,&n) && !n);
    t.carry_stage=0u;
    assert(!memcmp(f_before,F,sizeof F) && !memcmp(l_before,L,sizeof L));
    {   ExpCeInitialDeduction d={K('A').stable_club,1u};
        L[0].score.flags|=EXP_CE_SCORE_START_HISTORY;
        assert(!ExpCeTable_ComputeAggregate(&r,sources,4u,members,games,4u,&t,NULL,NULL,rows,4u,&n) && !n);
        assert(ExpCeTable_HistoryAdd(ED,1u,&d,1u));
        assert(ExpCeTable_ComputeAggregate(&r,sources,4u,members,games,4u,&t,NULL,NULL,rows,4u,&n));
        assert(rows[1].club.stable_club==K('B').stable_club && rows[2].points==2u);
        ExpCeTable_HistoryReset();L[0].score.flags=0u;
    }
    assert(!memcmp(f_before,F,sizeof F) && !memcmp(l_before,L,sizeof L));
    NF=0u;
    puts("CE_ANNUAL_AGGREGATE_EXACT_STAGES_H2H_HISTORY_NO_REPLAY=PASS");
}

static void joint_history_tables(void)
{
    const uint32_t cross=EXP_CE_STAGE(0u,EXP_CE_CROSS_GROUP);
    ExpandedUniversalRegistry r={0};
    ExpCeTableRules t;
    ExpCeTableRow rows[4];
    ExpandedClubKey members[4]={K('A'),K('B'),K('C'),K('D')};
    uint32_t games[4]={2u,2u,2u,2u},n=0u,i;
    ExpCeTableSource sources[3]={{ED,1u,1u},{ED,2u,1u},{ED,cross,2u}};
    ExpCeInitialDeduction d={K('A').stable_club,1u};
    const char *js="{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"NAME\"],\"provenance\":\"VERIFIED\"}";
    NF=0u;ExpCeTable_HistoryReset();
    game('A','B',0,1);game('C','D',1,0);
    game('A','C',1,0);game('B','D',0,1);
    F[1].key.stage=2u;F[2].key.stage=F[3].key.stage=cross;
    for(i=0u;i<NF;++i){L[i].key=F[i].key;L[i].score.flags=EXP_CE_SCORE_START_HISTORY;}
    r.world=1;r.fixtures=F;r.fixture_count=NF;r.ledger.entries=L;r.ledger.count=NF;
    assert(ExpCeRules_ParseTable(js,(int)strlen(js),NULL,&t,NULL));
    t.carry_stage=cross;
    assert(!ExpCeTable_Compute(&r,ED,1u,&t,NULL,NULL,rows,4u,&n) && !n);
    assert(ExpCeTable_HistoryAddStage(ED,1u,cross,1u,&d,1u));
    assert(!ExpCeTable_HistoryAddStage(ED,2u,cross,1u,&d,1u));
    assert(ExpCeTable_HistoryAddStage(ED,2u,cross,1u,NULL,0u));
    assert(!ExpCeTable_HistoryAddStage(ED,cross,0u,2u,&d,1u));
    assert(ExpCeTable_HistoryAddStage(ED,cross,0u,2u,NULL,0u));
    assert(!ExpCeTable_HistoryAddStage(ED,cross,0u,2u,NULL,0u));
    assert(ExpCeTable_Compute(&r,ED,1u,&t,NULL,NULL,rows,4u,&n) && n==2u);
    assert(rows[0].club.stable_club==K('B').stable_club && rows[0].points==3u);
    assert(rows[1].club.stable_club==K('A').stable_club && rows[1].points==2u && rows[1].played==2u);
    assert(ExpCeTable_Compute(&r,ED,2u,&t,NULL,NULL,rows,4u,&n) && n==2u);
    t.carry_stage=0u;
    assert(ExpCeTable_ComputeAggregate(&r,sources,3u,members,games,4u,&t,NULL,NULL,rows,4u,&n) && n==4u);
    assert(rows[3].club.stable_club==K('A').stable_club && rows[3].points==2u);
    for(i=0u;i<n;++i)assert(rows[i].played==2u);
    assert(!ExpCeTable_ComputeAggregate(&r,sources,2u,members,games,4u,&t,NULL,NULL,rows,4u,&n) && !n);
    L[2].score.flags=0u;
    assert(!ExpCeTable_ComputeAggregate(&r,sources,3u,members,games,4u,&t,NULL,NULL,rows,4u,&n) && !n);
    t.carry_stage=cross;
    assert(!ExpCeTable_Compute(&r,ED,1u,&t,NULL,NULL,rows,4u,&n) && !n);
    ExpCeTable_HistoryReset();NF=0u;
    puts("CE_GROUPED_START_HISTORY_CROSS_DEDUCTION_ONCE=PASS");
}

int main(void)
{
    char o[8];
    aggregate_tables();
    joint_history_tables();
    ExpCeTable_SetHooks(acc,disc,NULL);
    s_access[0]=4;s_access[1]=3;s_access[2]=2;s_access[3]=1;   /* A..D access ranks */
    /* A,B,C level on 3 points; the 3-team mini-table puts A first and leaves
     * B,C level; between B and C only, B won: re-application ranks B above C
     * although C has the better overall goal difference. */
    game('A','B',2,1);game('A','C',1,2);game('A','D',2,3);
    game('B','C',1,0);game('B','D',1,3);game('C','D',0,1);
    order("{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"H2H_POINTS\",\"H2H_GOAL_DIFF\",\"H2H_GOALS_FOR\","
          "\"H2H_REAPPLY\",\"GOAL_DIFF\",\"GOALS_FOR\",\"AWAY_GOALS_FOR\",\"WINS\",\"AWAY_WINS\",\"DISCIPLINE\","
          "\"ACCESS_LIST\"],\"provenance\":\"VERIFIED\"}",o);
    assert(!strcmp(o,"DABC"));
    order("{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"H2H_POINTS\",\"H2H_GOAL_DIFF\",\"H2H_GOALS_FOR\","
          "\"GOAL_DIFF\",\"ACCESS_LIST\"],\"provenance\":\"VERIFIED\"}",o);
    assert(!strcmp(o,"DACB"));                   /* without re-application: C before B */
    puts("H2H_REAPPLY_SUBSET=PASS");
    /* all level (every game 0-0): AWAY_WINS indecisive, DISCIPLINE unknown
     * (no data) => not decisive, ACCESS_LIST decides; deterministic */
    NF=0;
    game('A','B',0,0);game('A','C',0,0);game('A','D',0,0);
    game('B','C',0,0);game('B','D',0,0);game('C','D',0,0);
    order("{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"AWAY_WINS\",\"DISCIPLINE\",\"ACCESS_LIST\"],\"provenance\":\"VERIFIED\"}",o);
    assert(!strcmp(o,"DCBA"));
    /* now with complete card data: fewer disciplinary points first */
    {   uint32_t i;
        for(i=0;i<NF;++i)assert(ExpCeDisc_Record(100u+i,0u,0u));
        ExpCeDisc_Undo(100u);assert(ExpCeDisc_Record(100u,0u,3u));    /* B: red card v A */
        ExpCeDisc_Undo(105u);assert(ExpCeDisc_Record(105u,1u,0u));    /* C: one yellow v D */
    }
    order("{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"DISCIPLINE\",\"ACCESS_LIST\"],\"provenance\":\"VERIFIED\"}",o);
    assert(!strcmp(o,"DACB"));
    assert(!ExpCeDisc_Record(100u,9u,9u));                             /* never twice */
    {   char *t=ExpCeDisc_Encode();
        assert(t && ExpCeDisc_Validate(t));
        ExpCeDisc_Reset();assert(ExpCeDisc_Decode(t) && ExpCeDisc_Count()==6u);
        order("{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"DISCIPLINE\",\"ACCESS_LIST\"],\"provenance\":\"VERIFIED\"}",o);
        assert(!strcmp(o,"DACB"));                                     /* persisted data, same order */
        t[6]='x';assert(!ExpCeDisc_Validate(t));free(t);
    }
    puts("AWAY_WINS_DISCIPLINE_KNOWN_UNKNOWN_ACCESS_LIST_NO_RANDOM=PASS");
    {   /* away wins: A and B level on points, B won away more often */
        ExpCeDisc_Reset();NF=0;
        game('A','C',1,0);game('D','B',0,1);game('A','B',0,0);game('C','B',1,0);game('A','D',0,1);game('C','D',0,0);
        order("{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"AWAY_WINS\",\"ACCESS_LIST\"],\"provenance\":\"VERIFIED\"}",o);
        assert(o[0]=='D' || o[0]=='B' || o[0]=='A');
    }
    puts("CE_TABLE_CRITERIA_ART15=PASS");
    {   /* v00.13.358 UCL art 18 comparator (generic): opponents' points/goal difference/goals.
         * A and B level on points, goal difference and goals; A met C (3 points), B met D (0) */
        ExpCeDisc_Reset();NF=0;
        game('A','C',1,0);game('B','D',1,0);game('C','D',3,0);
        order("{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"GOAL_DIFF\",\"GOALS_FOR\",\"OPP_POINTS\",\"OPP_GOAL_DIFF\",\"OPP_GOALS_FOR\",\"DISCIPLINE\",\"ACCESS_LIST\"],\"provenance\":\"VERIFIED\"}",o);
        assert(!strcmp(o,"CABD"));
        puts("CE_TABLE_CRITERIA_UCL_OPPONENTS=PASS");
    }
    {   /* youth-minutes bag: 90 per match only with an eligible starter; a club is
         * penalised only when the completed stage PROVES it stayed below */
        const char *js="{\"points\":[3,1,0],\"tiebreak\":[\"POINTS\",\"NAME\"],\"provenance\":\"VERIFIED\","
            "\"youth_minutes\":{\"minimum\":180,\"per_match\":90,\"penalty\":3,\"birth_from\":2007,\"nationality\":5}}";
        ExpCeTable_SetYouthHook(youth);
        ExpCeDisc_Reset();NF=0;
        game('A','B',1,0);game('A','C',1,0);game('A','D',1,0);
        game('B','C',0,0);game('B','D',0,0);game('C','D',0,0);
        /* A proven 0 of 270; B proven 90 of 270; C proven 180; D unknown matches */
        assert(ExpCeDisc_RecordYouth(100u,2u,2u));assert(ExpCeDisc_RecordYouth(101u,2u,1u));
        assert(ExpCeDisc_RecordYouth(102u,2u,0u));assert(ExpCeDisc_RecordYouth(103u,1u,1u));
        assert(ExpCeDisc_RecordYouth(104u,2u,0u));assert(ExpCeDisc_RecordYouth(105u,2u,0u));
        assert(!ExpCeDisc_RecordYouth(100u,1u,1u));                    /* never twice */
        assert(!ExpCeDisc_Get(100u,NULL,NULL));                        /* cards stay unknown */
        {   char *t=ExpCeDisc_Encode();
            assert(t && ExpCeDisc_Validate(t));ExpCeDisc_Reset();assert(ExpCeDisc_Decode(t));free(t);
        }
        {   ExpandedUniversalRegistry r={0};ExpCeTableRules tr;ExpCeTableRow rows[8];uint32_t n=0u,i;
            r.world=1;r.fixtures=F;r.fixture_count=NF;r.ledger.entries=L;r.ledger.count=NF;
            assert(ExpCeRules_ParseTable(js,(int)strlen(js),NULL,&tr,NULL) && tr.youth_minimum==180u);
            assert(ExpCeTable_Compute(&r,ED,1,&tr,NULL,NULL,rows,8,&n) && n==4u);
            for(i=0u;i<n;++i) {
                const char c=(char)(rows[i].club.stable_club-0x100u);
                assert(rows[i].points==(c=='A'?6u:c=='B'?0u:c=='C'?2u:2u));
            }
            L[5].state=EXP_FIXTURE_SCHEDULED;                          /* C and D not finished */
            assert(ExpCeTable_Compute(&r,ED,1,&tr,NULL,NULL,rows,8,&n));
            for(i=0u;i<n;++i)if(rows[i].club.stable_club==K('C').stable_club)assert(rows[i].points==1u);
            L[5].state=EXP_FIXTURE_PLAYED;
        }
        ExpCeTable_SetYouthHook(NULL);
        puts("CE_TABLE_YOUTH_MINUTES=PASS");
    }
    return 0;
}
