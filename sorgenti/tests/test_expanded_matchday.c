#include <assert.h>
#include <stdio.h>
#include "expanded_matchday.h"
int main(void) {
    ExpMdCandidate r[32];ExpMdOrder o;
    for(unsigned i=0;i<32;i++)r[i]=(ExpMdCandidate){(uint8_t)i,(uint8_t)(i==0||i==17?0:6),1};
    for(unsigned n=11;n<=32;n++)for(unsigned b=0;b<=15;b++) {
        assert(ExpMd_Build(r,n,b,&o));assert(o.count==11+(n-11<b?n-11:b));
        for(unsigned i=0;i<o.count;i++)assert(o.order[i]==i);
    }
    r[0].available=0;r[3].available=0;r[14].available=0;
    assert(ExpMd_Build(r,32,15,&o));assert(o.order[0]==17 && o.order[3]==11);
    uint32_t seen=0;
    for(unsigned i=0;i<o.count;i++){unsigned k=o.order[i];assert(r[k].available && !(seen&(UINT32_C(1)<<k)));seen|=UINT32_C(1)<<k;}
    r[17].available=0;assert(!ExpMd_Build(r,32,15,&o));
    r[0].available=1;r[3].available=1;
    for(unsigned i=11;i<32;i++)r[i].available=0;
    assert(ExpMd_Build(r,32,15,&o)&&o.count==11);
    puts("EXPANDED_MATCHDAY=PASS");return 0;
}
