#include "expanded_ce_pool_transition.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void run_case(unsigned n)
{
    const uint32_t upper[]={1,2,3,4,5,6};
    const uint32_t a[]={10,11,12,13,14,15}, b[]={20,21,22,23,24,25}, c[]={30,31,32,33,34,35};
    const uint32_t pa[]={100,101,102,103,104}, pb[]={110,111,112,113,114}, pc[]={120,121,122,123,124};
    const uint32_t wa[]={101,13}; /* two ordinary playouts: win and lose */
    const uint32_t *wins[]={wa,NULL,NULL};
    uint32_t na[6],nb[6],nc[6],npa[10],npb[10],npc[10],nu[6];
    ExpCePoolRegion regions[]={
        {a,a,pa,6,5,1,2,0,1,na,npa,10,99},
        {b,b,pb,6,5,1,0,0,1,nb,npb,10,99},
        {c,c,pc,6,5,1,0,0,1,nc,npc,10,99}
    };
    ExpCePoolRegionalMove moves[]={{10,6,0,1},{11,5,0,2},{20,4,1,2},{30,3,2,0}};
    ExpCePoolRegionalReserve reserves[]={{103,0,0},{114,1,0}};
    uint32_t expected_reserves=n==4?1:2;
    memset(nu,0,sizeof nu);memset(na,0,sizeof na);memset(nb,0,sizeof nb);memset(nc,0,sizeof nc);
    memset(npa,0,sizeof npa);memset(npb,0,sizeof npb);memset(npc,0,sizeof npc);
    assert(ExpCePool_CrossRegionN(upper,6,moves,n,reserves,expected_reserves,regions,3,wins,nu)==EXP_CE_POOL_READY);
    for(unsigned i=0;i<n;++i)assert(ExpCePool_Has(nu,6,moves[i].promoted) && !ExpCePool_Has(nu,6,moves[i].relegated));
    assert(ExpCePool_Has(na,6,100) && ExpCePool_Has(na,6,101));
    assert(!ExpCePool_Has(na,6,14) && !ExpCePool_Has(na,6,15));
    assert(ExpCePool_Has(npa,regions[0].next_np,14) && ExpCePool_Has(npa,regions[0].next_np,15));
    assert(ExpCePool_Has(nb,6,6) && ExpCePool_Has(nc,6,5));
    assert(regions[0].next_np+regions[1].next_np+regions[2].next_np==15);
    for(unsigned i=0;i<6;++i)nu[i]=999;
    for(unsigned i=0;i<3;++i)regions[i].next_np=99;
    uint32_t save_na[6];memcpy(save_na,na,sizeof na);
    assert(ExpCePool_CrossRegionN(upper,6,moves,n,reserves,0,regions,3,wins,nu)==EXP_CE_POOL_INVALID);
    assert(nu[0]==999 && regions[0].next_np==99 && !memcmp(na,save_na,sizeof na));
    moves[1].promoted=moves[0].promoted;
    assert(ExpCePool_CrossRegionN(upper,6,moves,n,reserves,expected_reserves,regions,3,wins,nu)==EXP_CE_POOL_INVALID);
    moves[1].promoted=11;
    reserves[0].club=101; /* ordinary play-out challenger, never standby */
    assert(ExpCePool_CrossRegionN(upper,6,moves,n,reserves,expected_reserves,regions,3,wins,nu)==EXP_CE_POOL_INVALID);
    reserves[0].club=103;
    regions[0].complete=0;
    assert(ExpCePool_CrossRegionN(upper,6,moves,n,reserves,expected_reserves,regions,3,wins,nu)==EXP_CE_POOL_WAIT);
    regions[0].complete=1;
    regions[2].pool_cap=1;
    assert(ExpCePool_CrossRegionN(upper,6,moves,n,reserves,expected_reserves,regions,3,wins,nu)==EXP_CE_POOL_INVALID);
    assert(nu[0]==999 && regions[0].next_np==99 && !memcmp(na,save_na,sizeof na));
}
int main(void)
{
    run_case(2);run_case(3);run_case(4);
    puts("PASS 2/3/4 interregional movements, multi-playout, conservation, reserve, rollback");
    return 0;
}
