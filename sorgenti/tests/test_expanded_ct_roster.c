#include "expanded_ct_roster.h"
#include <assert.h>
#include <stdio.h>
int main(void){
    uint8_t order[32];
    for(unsigned i=0;i<32;i++)order[i]=(uint8_t)i;
    for(unsigned n=0;n<=32;n++)assert(ExpCtRoster_Ready(n)==(n>=20&&n<=EXP_CT_CAPACITY));
    assert(ExpCtRoster_Permutation(order,20));assert(ExpCtRoster_Permutation(order,EXP_CT_CAPACITY));
    order[0]=19;order[19]=0;assert(ExpCtRoster_Permutation(order,EXP_CT_CAPACITY));
    order[1]=19;assert(!ExpCtRoster_Permutation(order,EXP_CT_CAPACITY));order[1]=1;
    order[EXP_CT_CAPACITY-1]=32;assert(!ExpCtRoster_Permutation(order,EXP_CT_CAPACITY));
    assert(!ExpCtRoster_Compatible(0,0,1));assert(ExpCtRoster_Compatible(0,1,1));
#ifdef SWOS_SDL_BUILD
    assert(EXP_CT_CAPACITY==30&&EXP_CT_LOOKUP_BYTES==120&&EXP_CT_NAME_BYTES==510);
    assert(ExpCtRoster_Compatible(20,1,0));assert(ExpCtRoster_Compatible(29,0,1));
#else
    assert(EXP_CT_CAPACITY==20);
#endif
    assert(!ExpCtRoster_Compatible(EXP_CT_CAPACITY,1,1));puts("CT_ROSTER_LIMIT_PASS");
    return 0;
}
