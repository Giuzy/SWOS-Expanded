#include "expanded_ce_ranked_playoff.h"
#include <assert.h>
#include <stdio.h>
static void count(const ExpCeRpSlot *out,uint32_t n)
{
    unsigned joins[6]={0},i,j;
    assert(n==28);
    for(i=0;i<n;++i){assert(out[i].join<6);++joins[out[i].join];
        for(j=0;j<i;++j)assert(out[i].club!=out[j].club && out[i].seed!=out[j].seed);}
    assert(joins[0]==18 && joins[1]==3 && joins[2]==4 && joins[3]==3);
}
static const ExpCeRpSlot *slot(const ExpCeRpSlot *s,unsigned n,unsigned club)
{unsigned i;for(i=0;i<n;++i)if(s[i].club==club)return &s[i];return 0;}
static void regional_rank_test(void)
{
    ExpCeRegionalRankRow rows[12],out[8],saved[8];
    unsigned i;
    for(i=0;i<6;++i){
        rows[2*i]=(ExpCeRegionalRankRow){i+1,60-i,10,(uint8_t)(i+1),1};
        rows[2*i+1]=(ExpCeRegionalRankRow){i+7,40+i,20,(uint8_t)(i+1),2};
    }
    assert(ExpCeRegionalRank_Select(rows,12,6,1,2,out,8));
    for(i=0;i<6;++i)assert(out[i].club==i+1);
    assert(out[6].club==12 && out[7].club==11);
    memcpy(saved,out,sizeof out);
    rows[9].goals_for=rows[11].goals_for;
    assert(!ExpCeRegionalRank_Select(rows,12,6,1,2,out,8));
    assert(!memcmp(saved,out,sizeof out));
    /* tie on rank, GD, GF: wins, then away goals, then the lot decide */
    rows[9].wins=5;assert(ExpCeRegionalRank_Select(rows,12,6,1,2,out,8) && out[7].club==rows[9].club);
    rows[9].wins=0;rows[11].away_goals=3;assert(ExpCeRegionalRank_Select(rows,12,6,1,2,out,8) && out[7].club==rows[11].club);
    rows[11].away_goals=0;rows[9].lot=7;rows[11].lot=9;assert(ExpCeRegionalRank_Select(rows,12,6,1,2,out,8) && out[7].club==rows[9].club);
    rows[9].lot=0;rows[11].lot=0;
    rows[9].goals_for=44;
    rows[7].goals_for=44;
    assert(!ExpCeRegionalRank_Select(rows,12,6,1,2,out,8));
    rows[7].goals_for=43;
    rows[1].club=rows[0].club;
    assert(!ExpCeRegionalRank_Select(rows,12,6,1,2,out,8));
    rows[1].club=7;
    assert(!ExpCeRegionalRank_Select(rows,11,6,1,2,out,8));
    assert(!ExpCeRegionalRank_Select(rows,12,6,1,2,out,7));
    rows[0].goals_against=UINT32_MAX;
    assert(ExpCeRegionalRank_Select(rows,12,6,1,2,out,8));
    assert(out[5].club==1 && out[6].club==12);
    puts("PASS regional rank quota, raw GD/GF, residual tie, duplicate, capacity, overflow");
}
int main(void)
{
    regional_rank_test();
    ExpCeRpRow rows[60];ExpCeRpSlot out[128];ExpCeRpSpec s={0};
    uint32_t n=0,i;
    s.groups=3;s.first=2;s.last=10;s.entry[2]=3;s.entry[3]=2;s.entry[4]=1;
    s.wildcard=1;s.eligible_first=4;s.eligible_last=15;s.fallback=4;s.wildcard_join=2;
    for(i=0;i<60;++i)rows[i]=(ExpCeRpRow){i+1,60-i%20,10,40,i+1,(uint8_t)(1+i/20),(uint8_t)(1+i%20)};
    assert(ExpCeRp_Select(&s,rows,60,6,25,out,&n));count(out,n);
    assert(slot(out,n,6)->join==2 && slot(out,n,11)->join==0 && !slot(out,n,31));
    assert(ExpCeRp_Select(&s,rows,60,4,25,out,&n));count(out,n);
    assert(slot(out,n,5)->join==1 && slot(out,n,4)->join==2);
    assert(ExpCeRp_Select(&s,rows,60,12,25,out,&n));count(out,n);
    assert(slot(out,n,12)->join==2 && !slot(out,n,11));
    assert(ExpCeRp_Select(&s,rows,60,1,25,out,&n));count(out,n);
    assert(slot(out,n,25)->join==2 && slot(out,n,31)->join==0);
    assert(ExpCeRp_Select(&s,rows,60,1,40,out,&n));count(out,n);
    assert(slot(out,n,4)->join==2 && slot(out,n,11)->join==0);
    n=99;assert(!ExpCeRp_Select(&s,rows,60,0,40,out,&n) && n==99);
    assert(!ExpCeRp_Select(&s,rows,60,1,1,out,&n) && n==99);
    rows[1].club=rows[0].club;assert(!ExpCeRp_Select(&s,rows,60,1,40,out,&n) && n==99);
    puts("CE_RANKED_PLAYOFF_28_ENTRANTS_WILDCARD_SHIFT_NEGATIVE=PASS");
    return 0;
}
