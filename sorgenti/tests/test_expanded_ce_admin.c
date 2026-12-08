/* RG-CE-REAL-CLUBS-TEST-PLAYERS: retired TEST result policy must stay inert. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "expanded_ce_admin.h"
void *swos_io_realloc(void *p,uint32_t n){return realloc(p,n);}
void *swos_io_alloc(uint32_t n){return malloc(n);}
void swos_io_free(void *p){free(p);}

static const char *LEGACY=
"{\"schema\":1,\"policy\":{"
"\"test_vs_real\":{\"winner_goals\":3,\"loser_goals\":0},"
"\"test_vs_test\":{\"winner_goals\":1,\"loser_goals\":0,\"selection\":\"PAIR_HASH\"}},"
"\"clubs\":[\"44:55\",\"44:56\"],\"real_clubs_with_test_players\":[\"44:65\",\"8:93\"]}";
static const char *CURRENT="{\"schema\":1,\"clubs\":[],\"real_clubs_with_test_players\":[\"44:65\",\"8:93\"]}";
static ExpandedClubKey K(unsigned c,unsigned s)
{return (ExpandedClubKey){2627u,(c<<16)|s,EXP_PARTICIPANT_CLUB};}
static void genuine(ExpandedClubKey h,ExpandedClubKey a,uint32_t comp,uint16_t leg)
{
    ExpandedUniversalFixture f;
    ExpandedFixtureScore s,prior;
    const char *why="UNCHANGED",*before=why;
    memset(&f,0,sizeof f);
    f.home=h;f.away=a;f.key.edition.competition=(ExpandedCompetitionKey){2627u,comp};
    f.key.edition.start_day=100;f.key.edition.sequence=1u;f.key.leg=leg;
    memset(&s,0,sizeof s);s.home=7u;s.away=6u;memcpy(&prior,&s,sizeof s);
    assert(!ExpCeAdmin_Decide(&f,&s,&why));
    assert(!memcmp(&s,&prior,sizeof s) && why==before);
    assert(!ExpCeAdmin_IsTest(h) && !ExpCeAdmin_IsTest(a));
}
int main(void)
{
    const uint32_t pool[]={ (44u<<16)|90u,(8u<<16)|93u };
    ExpandedClubKey other=K(44,65);
    unsigned i;
    ExpCeAdmin_Reset();
    genuine(K(44,55),K(44,1),1u,0u);
    assert(ExpCeAdmin_LoadJson(LEGACY,(int)strlen(LEGACY),2627u)==0);
    assert(ExpCeAdmin_Count()==0u && !ExpCeAdmin_IsListedTest(K(44,55)));
    assert(ExpCeAdmin_IsRealWithTestPlayers(K(44,65)));
    assert(ExpCeAdmin_IsRealWithTestPlayers(K(8,93)));
    assert(!ExpCeAdmin_IsRealWithTestPlayers(K(44,55))); /* no inferred identity */
    ExpCeAdmin_PoolTestSet(2627u,pool,2u);
    for(i=0u;i<200u;++i) {
        genuine(K(44,55),K(44,1),i+1u,0u);
        genuine(K(44,55),K(44,56),i+1u,0u);
        genuine(K(44,56),K(44,55),i+1u,1u);
        genuine(K(8,93),K(44,90),i+1u,0u);
        genuine(K(44,65),K(8,93),i+1u,1u);
    }
    other.world=9697u;
    assert(!ExpCeAdmin_IsRealWithTestPlayers(other));
    assert(ExpCeAdmin_LoadJson(CURRENT,(int)strlen(CURRENT),2627u)==0);
    genuine(K(8,93),K(44,65),1u,0u);
#define BAD(js) do{assert(ExpCeAdmin_LoadJson((js),(int)strlen(js),2627u)==-1); \
    assert(ExpCeAdmin_Count()==0u && ExpCeAdmin_IsRealWithTestPlayers(K(44,65)));}while(0)
    BAD("{\"schema\":2,\"clubs\":[]}");
    BAD("{\"schema\":1,\"clubs\":[\"x\"]}");
    BAD("{\"schema\":1,\"clubs\":[],\"real_clubs_with_test_players\":[\"44:65\",\"44:65\"]}");
    BAD("{\"schema\":1,\"clubs\":[],\"real_clubs_with_test_players\":[\"44:65x\"]}");
    BAD("{\"schema\":1,\"clubs\":[],\"real_clubs_with_test_players\":{}}");
    ExpCeAdmin_Reset();
    assert(!ExpCeAdmin_IsRealWithTestPlayers(K(44,65)));
    genuine(K(44,90),K(8,93),2u,0u);
    puts("EXP_CE_RETIRED_ADMIN_NO_NEW_TEST_RESULTS=PASS_ISOLATED_ONLY");
    puts("OG_NATIVE_GAMEPLAY_WINDOWS=NOT_TESTED_HERE");
    return 0;
}
