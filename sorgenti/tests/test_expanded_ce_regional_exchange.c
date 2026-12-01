#include "expanded_ce_regional_exchange.h"
#include <assert.h>
#include <stdio.h>
int main(void)
{
    uint8_t cap[16]={0},out[9];uint16_t a[9];unsigned i;
    cap[2]=3;cap[3]=3;cap[4]=3;
    for(i=0;i<9;++i)a[i]=(uint16_t)(1u<<(2u+i/3u));
    assert(ExpCeRoute_Unique(a,9,cap,out)==1);
    for(i=0;i<9;++i)assert(out[i]==2u+i/3u);
    a[0]|=1u<<3; /* multiple allowed but only one feasible group allocation */
    assert(ExpCeRoute_Unique(a,9,cap,out)==1 && out[0]==2);
    a[3]|=1u<<2; /* now two solutions: no policy invented */
    memset(out,99,sizeof out);assert(ExpCeRoute_Unique(a,9,cap,out)==-1 && out[0]==99);
    a[0]=1u<<3;a[3]=1u<<3; /* impossible */
    assert(ExpCeRoute_Unique(a,9,cap,out)==0 && out[0]==99);
    a[0]=1u<<1;assert(ExpCeRoute_Unique(a,9,cap,out)==-2);
    cap[2]=2;assert(ExpCeRoute_Unique(a,9,cap,out)==-2);
    puts("CE_REGIONAL_EXCHANGE_UNIQUE_9_MOVES_NEGATIVE=PASS");
    return 0;
}
