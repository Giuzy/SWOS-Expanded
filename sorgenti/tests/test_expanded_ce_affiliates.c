#include <assert.h>
#include <stdio.h>
#include "expanded_ce_affiliates.h"
int main(void)
{
    const ExpCeAffiliatePair links[]={{1,11},{2,12}};
    const uint32_t middle[]={11,12,13,14,15,16,17,18,19,20,21,22};
    const uint32_t rank[]={31,32,33,34,35,36};
    const uint8_t eligible[]={1,1,0,1,1,1};
    const uint32_t cases[][2]={{3,4},{1,4},{1,2}};
    const uint32_t ordinary[]={21,22},already[]={11,22};
    uint32_t down[4],up[4];size_t n=0;
    for(size_t i=0;i<3;++i){
        assert(ExpCeAffiliate_Compensate(links,2,cases[i],2,middle,12,ordinary,2,rank,eligible,6,down,up,4,&n));
        assert(n==2+i && 12-2-n+2+n==12 && 48-n+n==48);
        assert(down[0]==21 && down[1]==22 && up[0]==31 && up[1]==32);
        if(i)assert(down[2]==11 && up[2]==34);
        if(i==2)assert(down[3]==12 && up[3]==35);
    }
    assert(ExpCeAffiliate_Compensate(links,2,cases[1],2,middle,12,already,2,rank,eligible,6,down,up,4,&n));
    assert(n==2 && down[0]==11 && down[1]==22);
    assert(ExpCeAffiliate_Compensate(links,2,cases[2],2,middle,12,already,2,rank,eligible,6,down,up,4,&n));
    assert(n==3 && down[2]==12 && up[2]==34);
    const uint8_t missing[]={1,1,0,0,0,0};
    n=99;down[0]=999;up[0]=998;
    assert(!ExpCeAffiliate_Compensate(links,2,cases[2],2,middle,12,ordinary,2,rank,missing,6,down,up,4,&n));
    assert(n==99 && down[0]==999 && up[0]==998);
    assert(!ExpCeAffiliate_Compensate(links,2,cases[2],2,middle,12,ordinary,2,rank,eligible,6,down,up,3,&n));
    assert(!ExpCeAffiliate_PromotionAllowed(11,links,2,cases[1],2));
    assert(ExpCeAffiliate_PromotionAllowed(11,links,2,cases[0],2));
    assert(ExpCeAffiliate_PromotionAllowed(11,NULL,0,cases[1],2));
    assert(ExpCeAffiliate_AfterSeason(EXP_AF_ACTIVE,1,0)==EXP_AF_FIRST_LOWER);
    assert(ExpCeAffiliate_AfterSeason(EXP_AF_FIRST_LOWER,0,1)==EXP_AF_ACTIVE);
    assert(ExpCeAffiliate_AfterSeason(EXP_AF_FIRST_LOWER,0,0)==EXP_AF_EXPIRED);
    assert(ExpCeAffiliate_AfterSeason(EXP_AF_EXPIRED,0,1)==EXP_AF_EXPIRED);
    puts("AFFILIATE_COMPENSATION_AND_EXPIRY=PASS");return 0;
}
