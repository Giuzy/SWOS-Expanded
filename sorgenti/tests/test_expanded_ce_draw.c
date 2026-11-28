/* v00.13.357 generic constrained draw (expanded_ce_draw.c): look-ahead keeps
 * the draw completable, impossible constraints fail closed (no relaxation),
 * placeholders carry every possible identity. Isolated C, not gameplay. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "expanded_ce_draw.h"
int main(void)
{
    ExpDrawSpec s;ExpDrawItem it[8];uint32_t ord[8];uint8_t g[8];char why[96];unsigned i;
    /* 2 groups of 2, pots {1,2} {3,4}; 1-3 prohibited, 1 drawn first goes to group 1:
     * without look-ahead 2 could also take group... the solver must place 3 in group 2 */
    memset(&s,0,sizeof s);memset(it,0,sizeof it);
    s.ngroups=2;s.group_size[0]=s.group_size[1]=2;s.npots=2;s.one_per_pot=1;
    for(i=0;i<4;++i){it[i].ids[0]=i+1u;it[i].nids=1;it[i].pot=(uint8_t)(i/2u);ord[i]=i;}
    s.nproh=1;s.proh[0][0]=1;s.proh[0][1]=3;
    assert(ExpDraw_Run(&s,it,4,ord,g,why,sizeof why)==1 && g[0]==0 && g[1]==1 && g[2]==1 && g[3]==0);
    /* look-ahead: 1 and 2 must be apart from 4 as well -> impossible, fail closed */
    s.nproh=3;s.proh[1][0]=1;s.proh[1][1]=4;s.proh[2][0]=2;s.proh[2][1]=4;
    assert(ExpDraw_Run(&s,it,4,ord,g,why,sizeof why)==0 && strstr(why,"cannot"));
    /* placeholder with identities {1,5}: prohibited 5-3 propagates */
    s.nproh=1;s.proh[0][0]=5;s.proh[0][1]=3;
    it[0].ids[1]=5;it[0].nids=2;
    assert(ExpDraw_Run(&s,it,4,ord,g,why,sizeof why)==1 && g[0]!=g[2]);
    /* tag rule: tagged item only in group 2 */
    s.nproh=0;s.ntag=1;s.tag[0].tag=1;s.tag[0].max=1;s.tag[0].allowed_groups=2u;it[0].tags=1;
    assert(ExpDraw_Run(&s,it,4,ord,g,why,sizeof why)==1 && g[0]==1);
    assert(ExpDraw_Validate(&s,it,4,g,why,sizeof why));
    g[0]=0;g[1]=1;assert(!ExpDraw_Validate(&s,it,4,g,why,sizeof why));
    puts("CE_CONSTRAINED_DRAW_LOOKAHEAD_FAIL_CLOSED_PLACEHOLDER_PROPAGATION=PASS");
    return 0;
}
