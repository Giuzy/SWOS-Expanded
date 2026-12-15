#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "expanded_ce_pool_transition.h"

static void exercise(uint32_t direct,uint32_t playoff)
{
    const uint32_t universe[]={101,102,103,104,105,106,107,108};
    uint32_t members[]={101,102,103,104},pool[]={105,106,107,108};
    const uint32_t np=direct+playoff+1u;
    uint32_t next[4],reserve[4],recovered[4],rank[4];
    ExpCePoolSwap work[4];
    unsigned season,i,j;
    for(season=0;season<1000;++season){
        uint32_t winner=0;
        for(i=0;i<4;++i)rank[i]=members[(i+season)%4];
        if(playoff)winner=(season&1u)?pool[direct]:rank[4-direct-1];
        assert(ExpCePool_Transition(1,1,members,rank,4,pool,np,direct,
            playoff,winner,work,4,next,reserve)==EXP_CE_POOL_READY);
        assert(ExpCePool_Recover(universe,4+np,next,4,recovered,np)==EXP_CE_POOL_READY);
        for(i=0;i<np;++i){
            for(j=0;j<np && recovered[j]!=reserve[i];++j){}
            assert(j<np);
        }
        memcpy(members,next,sizeof members);
        memcpy(pool,reserve,np*sizeof *pool);
    }
}
static void cross_region(void)
{
    uint32_t upper[]={90,91},next_upper[]={999,999};
    uint32_t a[]={1,2,3,4},ap[]={5,6,7},b[]={11,12,13,14},bp[]={15,16,17,18};
    uint32_t ar[4],br[4],an[4],bn[4],apn[8],bpn[8];
    ExpCePoolRegion regions[2]={
        {a,ar,ap,4,3,1,1,0,1,an,apn,8,999},
        {b,br,bp,4,4,2,0,0,1,bn,bpn,8,999}
    };
    uint32_t i;
    memcpy(ar,a,sizeof a);memcpy(br,b,sizeof b);
    assert(ExpCePool_CrossRegion(upper,2,1,90,0,1,regions,2,next_upper)==EXP_CE_POOL_WAIT);
    assert(next_upper[0]==999 && regions[0].next_np==999);
    regions[0].winner=6;
    assert(ExpCePool_CrossRegion(upper,2,1,90,0,1,regions,2,next_upper)==EXP_CE_POOL_READY);
    assert(next_upper[0]==1 && next_upper[1]==91);
    assert(regions[0].next_np==2 && regions[1].next_np==5);
    assert(ExpCePool_Has(an,4,7) && ExpCePool_Has(an,4,6) && ExpCePool_Has(an,4,5));
    assert(ExpCePool_Has(bn,4,90) && ExpCePool_Has(bpn,5,12));
    regions[1].pool_cap=4;
    for(i=0;i<4;++i)an[i]=999;
    assert(ExpCePool_CrossRegion(upper,2,1,90,0,1,regions,2,next_upper)==EXP_CE_POOL_INVALID);
    assert(an[0]==999 && an[3]==999 && regions[1].next_np==5);
    regions[1].pool_cap=8;
    assert(ExpCePool_CrossRegion(upper,2,1,90,0,0,regions,2,next_upper)==EXP_CE_POOL_READY);
    assert(regions[0].next_np==3 && regions[1].next_np==4 && ExpCePool_Has(an,4,90));
    assert(ExpCePool_CrossRegion(upper,2,4,90,0,1,regions,2,next_upper)==EXP_CE_POOL_INVALID);
    regions[0].winner=3; /* OG incumbent wins: challenger not promoted */
    assert(ExpCePool_CrossRegion(upper,2,1,90,0,1,regions,2,next_upper)==EXP_CE_POOL_READY);
    assert(ExpCePool_Has(an,4,3) && !ExpCePool_Has(an,4,6) && ExpCePool_Has(an,4,7));
    regions[0].np=2; /* local standby exhausted: borrow from B */
    assert(ExpCePool_CrossRegion(upper,2,1,90,0,1,regions,2,next_upper)==EXP_CE_POOL_READY);
    assert(regions[0].next_np==2 && regions[1].next_np==4);
    assert(ExpCePool_Has(an,4,17) && !ExpCePool_Has(bpn,4,17));
    assert(ExpCePool_Has(an,4,3) && !ExpCePool_Has(an,4,6));
    regions[1].np=2; /* both regions have only reserved roles */
    assert(ExpCePool_CrossRegion(upper,2,1,90,0,1,regions,2,next_upper)==EXP_CE_POOL_INVALID);
    assert(regions[0].next_np==2 && regions[1].next_np==4);
    regions[1].np=4;regions[0].np=3;
    bp[0]=1; /* duplicated global identity */
    assert(ExpCePool_CrossRegion(upper,2,1,90,0,1,regions,2,next_upper)==EXP_CE_POOL_INVALID);
}

static void cross_repeat(void)
{
    uint32_t upper[]={90,91},un[2],a[]={1,2,3,4},b[]={11,12,13,14};
    uint32_t ap[8]={5,6,7},bp[8]={15,16,17,18},an[4],bn[4],apn[8],bpn[8];
    ExpCePoolRegion p[2]={
        {a,a,ap,4,3,1,0,0,1,an,apn,8,0},
        {b,b,bp,4,4,1,0,0,1,bn,bpn,8,0}
    };
    unsigned s;
    for(s=0;s<1000u;++s) {
        const uint32_t from=s&1u,to=1u-from;
        /* upper[0] is the B-origin club initially; alternating transfers
         * make its region of origin alternate without changing its ID. */
        assert(ExpCePool_CrossRegion(upper,2,p[from].members[0],upper[0],
            from,to,p,2,un)==EXP_CE_POOL_READY);
        assert(p[0].next_np==((s&1u)?3u:2u));
        assert(p[1].next_np==((s&1u)?4u:5u));
        memcpy(upper,un,sizeof upper);
        memcpy(a,an,sizeof a);memcpy(b,bn,sizeof b);
        memcpy(ap,apn,p[0].next_np*sizeof *ap);
        memcpy(bp,bpn,p[1].next_np*sizeof *bp);
        p[0].np=p[0].next_np;p[1].np=p[1].next_np;
    }
}

static void cross_consecutive(void)
{
    uint32_t upper[]={90,91,92,93},un[4],a[]={1,2,3,4},b[]={11,12,13,14};
    uint32_t ap[8]={5,6},bp[8]={15,16,17,18},an[4],bn[4],apn[8],bpn[8];
    /* Donor first in array: test order independence of removal/insertion. */
    ExpCePoolRegion p[2]={
        {b,b,bp,4,4,2,0,0,1,bn,bpn,8,0},
        {a,a,ap,4,2,1,1,0,1,an,apn,8,0}
    };
    unsigned s;
    for(s=0;s<4u;++s) {
        uint32_t borrowed=bp[2];
        p[1].winner=ap[1]; /* actual OG result would supply this witness */
        assert(ExpCePool_CrossRegion(upper,4,a[0],upper[s],1,0,p,2,un)==EXP_CE_POOL_READY);
        assert(p[0].next_np==4u && p[1].next_np==2u);
        assert(ExpCePool_Has(an,4,borrowed) && !ExpCePool_Has(bpn,4,borrowed));
        memcpy(upper,un,sizeof upper);
        memcpy(a,an,sizeof a);memcpy(b,bn,sizeof b);
        memcpy(ap,apn,p[1].next_np*sizeof *ap);
        memcpy(bp,bpn,p[0].next_np*sizeof *bp);
        p[0].np=p[0].next_np;p[1].np=p[1].next_np;
    }
}

static int fixed_home(void *u,uint32_t club,uint32_t *out)
{
    (void)u;
    if(!club)return 0;
    *out=club<100u?0u:1u;return 1;
}
static void fixed_pool_capacity(void)
{
    uint32_t x;
    for(x=0u;x<=4u;++x) {
        uint32_t u[8]={201,202,203,204,205,206,207,208},nu[8];
        uint32_t a[8]={1,2,3,4,5,6,7,8},b[10]={101,102,103,104,105,106,107,108,109,110};
        uint32_t ap[6]={11,12,13,14,15,16},bp[7]={111,112,113,114,115,116,117};
        uint32_t na[8],nb[10],npa[6],npb[7],target[2]={6u,7u};
        ExpCePoolRegion reg[2]={{a,a,ap,8u,6u,2u,0u,0u,1,na,npa,6u,0u},
                                {b,b,bp,10u,7u,4u,0u,0u,1,nb,npb,7u,0u}};
        ExpCePoolRegionalMove input[4]={{1u,201u,0u,0u},{2u,202u,0u,0u},
                                      {101u,203u,1u,0u},{102u,204u,1u,0u}},moves[4];
        ExpCePoolRegionalReserve reserves[4];
        uint8_t eligible[2]={1u,1u};
        uint32_t nr=0u,i,j,all[39],n=0u;
        for(i=0u;i<4u;++i)input[i].to=i<x?0u:1u;
        assert(ExpCePool_ResolveRoutes(input,4u,reg,2u,eligible,eligible,
                                      moves,reserves,4u,&nr)==EXP_CE_POOL_READY);
        assert(ExpCePool_CrossRegionFixedN(u,8u,moves,4u,reserves,nr,reg,2u,
                       NULL,target,fixed_home,NULL,nu)==EXP_CE_POOL_READY);
        assert(reg[0].next_np==6u && reg[1].next_np==7u);
        for(i=0u;i<8u;++i)all[n++]=nu[i];
        for(i=0u;i<8u;++i)all[n++]=na[i];
        for(i=0u;i<10u;++i)all[n++]=nb[i];
        for(i=0u;i<6u;++i)all[n++]=npa[i];
        for(i=0u;i<7u;++i)all[n++]=npb[i];
        assert(n==39u);
        for(i=0u;i<n;++i)for(j=0u;j<i;++j)assert(all[i]!=all[j]);
        target[0]=7u;nu[0]=9999u;
        assert(ExpCePool_CrossRegionFixedN(u,8u,moves,4u,reserves,nr,reg,2u,
                       NULL,target,fixed_home,NULL,nu)==EXP_CE_POOL_INVALID && nu[0]==9999u);
    }
    puts("FIXED_POOL_FIVE_AFFILIATION_CASES_ATOMIC_UNIQUENESS=PASS");
}


/* Synthetic sizes match the proposed four-tier structure; no actual
 * ARG standings, routes, pool ordering or winners are asserted here. */
static void pyramid_fixed(void)
{
    uint32_t top[30],middle[36],a[22],b[37],ap[6],bp[7];
    uint32_t nt[30],nm[36],na[22],nb[37],npa[6],npb[7],target[2]={6u,7u};
    uint32_t x,i,j,n,all[138];
    const uint8_t eligible[2]={1u,1u};
    for(x=0u;x<=4u;++x) {
        ExpCePoolRegion reg[2]={{a,a,ap,22u,6u,2u,0u,0u,1,na,npa,6u,0u},
                               {b,b,bp,37u,7u,4u,0u,0u,1,nb,npb,7u,0u}};
        ExpCePoolRegionalMove input[4],moves[4];
        ExpCePoolRegionalReserve reserves[4];
        ExpCePoolSwap swaps[2];
        uint32_t nr=0u;
        for(i=0u;i<30u;++i)top[i]=301u+i;
        for(i=0u;i<36u;++i)middle[i]=201u+i;
        for(i=0u;i<22u;++i)a[i]=1u+i;
        for(i=0u;i<37u;++i)b[i]=101u+i;
        for(i=0u;i<6u;++i)ap[i]=31u+i;
        for(i=0u;i<7u;++i)bp[i]=151u+i;
        for(i=0u;i<4u;++i)
            input[i]=(ExpCePoolRegionalMove){i<2u?a[i]:b[i-2u],middle[32u+i],i/2u,i<x?0u:1u};
        swaps[0].promoted=middle[0];swaps[0].relegated=top[28];
        swaps[1].promoted=middle[1];swaps[1].relegated=top[29];
        assert(ExpCePool_ResolveRoutes(input,4u,reg,2u,eligible,eligible,
                                     moves,reserves,4u,&nr)==EXP_CE_POOL_READY);
        nt[0]=nm[0]=na[0]=nb[0]=npa[0]=npb[0]=9999u;
        assert(ExpCePool_PyramidFixedN(top,30u,middle,36u,0,1,swaps,2u,moves,4u,
                  reserves,nr,reg,2u,NULL,target,fixed_home,NULL,nt,nm)==EXP_CE_POOL_WAIT);
        assert(nt[0]==9999u && nm[0]==9999u && na[0]==9999u && nb[0]==9999u &&
               npa[0]==9999u && npb[0]==9999u && reg[0].next_np==0u);
        swaps[0].promoted=middle[32];
        assert(ExpCePool_PyramidFixedN(top,30u,middle,36u,1,1,swaps,2u,moves,4u,
                  reserves,nr,reg,2u,NULL,target,fixed_home,NULL,nt,nm)==EXP_CE_POOL_INVALID);
        assert(nt[0]==9999u && nm[0]==9999u && na[0]==9999u);
        swaps[0].promoted=middle[0];
        assert(ExpCePool_PyramidFixedN(top,30u,middle,36u,1,1,swaps,2u,moves,4u,
                  reserves,nr,reg,2u,NULL,target,fixed_home,NULL,nt,nm)==EXP_CE_POOL_READY);
        assert(ExpCePool_Has(nt,30u,middle[0]) && ExpCePool_Has(nm,36u,top[28]));
        assert(reg[0].next_np==6u && reg[1].next_np==7u);
        n=0u;
        for(i=0u;i<30u;++i)all[n++]=nt[i];
        for(i=0u;i<36u;++i)all[n++]=nm[i];
        for(i=0u;i<22u;++i)all[n++]=na[i];
        for(i=0u;i<37u;++i)all[n++]=nb[i];
        for(i=0u;i<6u;++i)all[n++]=npa[i];
        for(i=0u;i<7u;++i)all[n++]=npb[i];
        assert(n==138u);
        for(i=0u;i<n;++i)for(j=0u;j<i;++j)assert(all[i]!=all[j]);
        {   /* Reconstruct pools using only immutable identities and the four
             * restored memberships; no remembered pool or move list. */
            uint32_t universe[138],active[125],restored[13];
            for(i=0u;i<n;++i)universe[i]=all[n-1u-i];
            for(i=0u;i<125u;++i)active[i]=all[124u-i];
            assert(ExpCePool_RecoverFixedN(universe,138u,active,125u,target,2u,
                        fixed_home,NULL,restored,13u)==EXP_CE_POOL_READY);
            assert(!memcmp(restored,npa,sizeof npa));
            assert(!memcmp(restored+6u,npb,sizeof npb));
            restored[0]=9999u;active[0]=active[1];
            assert(ExpCePool_RecoverFixedN(universe,138u,active,125u,target,2u,
                        fixed_home,NULL,restored,13u)==EXP_CE_POOL_INVALID);
            assert(restored[0]==9999u);
            active[0]=all[124u];universe[0]=universe[1];
            assert(ExpCePool_RecoverFixedN(universe,138u,active,125u,target,2u,
                        fixed_home,NULL,restored,13u)==EXP_CE_POOL_INVALID);
            assert(restored[0]==9999u);
            universe[0]=all[137u];target[0]=5u;
            assert(ExpCePool_RecoverFixedN(universe,138u,active,125u,target,2u,
                        fixed_home,NULL,restored,13u)==EXP_CE_POOL_INVALID);
            assert(restored[0]==9999u);target[0]=6u;
        }
    }
    puts("PYRAMID_FIXED_138_FIVE_ROUTES_ATOMIC=PASS");
}

static void average_annual_drops(void)
{
    ExpCePoolAverageRow rows[]={{1,40,40,10},{2,30,20,20},{3,70,50,12},{4,20,10,20}};
    uint32_t out[]={99,98};
    assert(ExpCePool_AverageAnnualDrops(rows,4,0,0,0,out)==EXP_CE_POOL_WAIT);
    assert(out[0]==99 && out[1]==98);
    assert(ExpCePool_AverageAnnualDrops(rows,4,1,0,0,out)==EXP_CE_POOL_READY);
    assert(out[0]==1 && out[1]==3); /* annual lowest 1 already relegated */
    rows[1].points=20; /* 20/20 == 40/40: exact, not rounded */
    out[0]=99;out[1]=98;
    assert(ExpCePool_AverageAnnualDrops(rows,4,1,0,0,out)==EXP_CE_POOL_WAIT);
    assert(ExpCePool_AverageAnnualDrops(rows,4,1,3,0,out)==EXP_CE_POOL_INVALID);
    assert(out[0]==99 && out[1]==98);
    assert(ExpCePool_AverageAnnualDrops(rows,4,1,2,0,out)==EXP_CE_POOL_READY);
    assert(out[0]==2 && out[1]==1);
    rows[3].annual_points=12;
    out[0]=99;out[1]=98;
    assert(ExpCePool_AverageAnnualDrops(rows,4,1,1,0,out)==EXP_CE_POOL_WAIT);
    assert(ExpCePool_AverageAnnualDrops(rows,4,1,1,1,out)==EXP_CE_POOL_INVALID);
    assert(out[0]==99 && out[1]==98);
    assert(ExpCePool_AverageAnnualDrops(rows,4,1,1,4,out)==EXP_CE_POOL_READY);
    assert(out[0]==1 && out[1]==4);
    rows[1].played=0;
    assert(ExpCePool_AverageAnnualDrops(rows,4,1,0,0,out)==EXP_CE_POOL_INVALID);
    rows[1].played=20;rows[1].club=1;
    assert(ExpCePool_AverageAnnualDrops(rows,4,1,0,0,out)==EXP_CE_POOL_INVALID);
    assert(out[0]==1 && out[1]==4);
    { const ExpCePoolAverageRow big[]={{1,UINT32_MAX-1u,UINT32_MAX,12},
        {2,UINT32_MAX,UINT32_MAX,10},{3,UINT32_MAX,UINT32_MAX-1u,11}};
      assert(ExpCePool_AverageAnnualDrops(big,3,1,0,0,out)==EXP_CE_POOL_READY);
      assert(out[0]==1 && out[1]==2);
      assert(ExpCePool_AverageAnnualDrops(big,3,1,1,0,out)==EXP_CE_POOL_INVALID);
      assert(ExpCePool_AverageAnnualDrops(big,3,1,0,2,out)==EXP_CE_POOL_INVALID);
      assert(out[0]==1 && out[1]==2); }
    puts("AVERAGE_ANNUAL_TWO_DROPS_ATOMIC=PASS");
}

static void exact_average_and_conditional(void)
{
    const ExpCePoolAverageRow rows[]={{1u,1u,UINT32_MAX,0u},
        {2u,1u,UINT32_MAX-1u,0u},{3u,1u,2u,0u},{4u,2u,4u,0u}};
    uint32_t order[4],out[3]={99u,99u,99u};
    int64_t classes[4];
    const uint32_t ordinary[]={101u,102u,201u};
    assert(ExpCePool_AverageOrder(rows,4u,order,classes)==EXP_CE_POOL_READY);
    assert(order[0]==0u && order[1]==1u && order[2]==2u && order[3]==3u);
    assert(classes[0]==0 && classes[1]==1 && classes[2]==2 && classes[3]==2);
    {ExpCePoolAverageRow bad[2]={{1u,1u,1u,0u},{2u,0u,0u,0u}};
     order[0]=99u;assert(ExpCePool_AverageOrder(bad,2u,order,classes)==EXP_CE_POOL_INVALID && order[0]==99u);}
    assert(ExpCePool_ConditionalPromotions(ordinary,3u,1u,2u,1,0,0u,0u,out)==EXP_CE_POOL_WAIT && out[0]==99u);
    assert(ExpCePool_ConditionalPromotions(ordinary,3u,1u,2u,0,0,0u,0u,out)==EXP_CE_POOL_READY);
    assert(!memcmp(out,ordinary,sizeof out));
    assert(ExpCePool_ConditionalPromotions(ordinary,3u,1u,2u,1,1,301u,102u,out)==EXP_CE_POOL_READY);
    assert(out[0]==101u && out[1]==102u && out[2]==301u);
    assert(ExpCePool_ConditionalPromotions(ordinary,3u,1u,2u,1,1,301u,201u,out)==EXP_CE_POOL_READY);
    assert(out[0]==101u && out[1]==301u && out[2]==201u);
    assert(ExpCePool_ConditionalPromotions(ordinary,3u,1u,2u,1,1,101u,201u,out)==EXP_CE_POOL_INVALID);
    assert(ExpCePool_ConditionalPromotions(ordinary,3u,1u,2u,1,1,301u,999u,out)==EXP_CE_POOL_INVALID);
    assert(ExpCePool_ConditionalPromotions(ordinary,3u,1u,2u,1,1,301u,0u,out)==EXP_CE_POOL_WAIT);
    assert(ExpCePool_ConditionalPromotions(ordinary,3u,1u,2u,0,1,301u,201u,out)==EXP_CE_POOL_INVALID);
    assert(out[0]==101u && out[1]==301u && out[2]==201u);
}

/* Conditional direct reserve berth: all routes and both playoff
 * winners, with/without source berth, through the actual fixed-pool
 * transaction. IDs and results synthetic; no selection-to-club mapping. */
static void conditional_reserve_berth(void)
{
    uint32_t top[4]={301,302,303,304},middle[6]={201,202,203,204,205,206};
    uint32_t a[5]={1,2,3,4,5},b[5]={101,102,103,104,105};
    uint32_t ap[4]={11,12,13,14},bp[5]={111,112,113,114,115};
    uint32_t nt[4],nm[6],na[5],nb[5],npa[4],npb[5],target[2]={4u,5u};
    const uint32_t ordinary[]={1u,2u,101u};
    const ExpCePoolSwap swaps[]={{.relegated=304u,.promoted=201u}};
    const uint8_t eligible[2]={1u,1u};
    uint32_t mode,x,i,j,n,all[29];
    for(mode=0u;mode<3u;++mode)for(x=0u;x<=3u;++x){
        ExpCePoolRegion reg[2]={{a,a,ap,5u,4u,1u,0u,0u,1,na,npa,4u,0u},
                               {b,b,bp,5u,5u,1u,0u,0u,1,nb,npb,5u,0u}};
        ExpCePoolRegionalMove input[3],moves[3];
        ExpCePoolRegionalReserve reserves[3];
        uint32_t selected[3],nr=0u;
        assert(ExpCePool_ConditionalPromotions(ordinary,3u,1u,2u,mode!=0u,mode!=0u,
               mode?112u:0u,mode==1u?2u:mode==2u?101u:0u,selected)==EXP_CE_POOL_READY);
        for(i=0u;i<3u;++i){
            uint32_t c=selected[i],from=c<100u?0u:1u;
            if(c==112u)from|=EXP_CE_POOL_FROM_RESERVE;
            input[i]=(ExpCePoolRegionalMove){c,middle[3u+i],from,i<x?0u:1u};
        }
        assert(ExpCePool_ResolveRoutes(input,3u,reg,2u,eligible,eligible,
                                      moves,reserves,3u,&nr)==EXP_CE_POOL_READY);
        for(i=0u;i<nr;++i)assert(!mode || reserves[i].club!=112u);
        assert(ExpCePool_PyramidFixedN(top,4u,middle,6u,1,1,swaps,1u,moves,3u,
                   reserves,nr,reg,2u,NULL,target,fixed_home,NULL,nt,nm)==EXP_CE_POOL_READY);
        assert(reg[0].next_np==4u && reg[1].next_np==5u);
        for(i=0u;i<3u;++i)assert(ExpCePool_Has(nm,6u,selected[i]));
        n=0u;
        for(i=0u;i<4u;++i)all[n++]=nt[i];
        for(i=0u;i<6u;++i)all[n++]=nm[i];
        for(i=0u;i<5u;++i)all[n++]=na[i];
        for(i=0u;i<5u;++i)all[n++]=nb[i];
        for(i=0u;i<4u;++i)all[n++]=npa[i];
        for(i=0u;i<5u;++i)all[n++]=npb[i];
        assert(n==29u);
        for(i=0u;i<n;++i)for(j=0u;j<i;++j)assert(all[i]!=all[j]);
        if(mode){
            for(i=0u;i<3u && input[i].promoted!=112u;++i){}
            assert(i<3u);input[i].promoted=111u; /* reserved ordinary entrant */
            nr=99u;
            assert(ExpCePool_ResolveRoutes(input,3u,reg,2u,eligible,eligible,
                                  moves,reserves,3u,&nr)==EXP_CE_POOL_INVALID && nr==99u);
            input[i].promoted=999u;
            assert(ExpCePool_ResolveRoutes(input,3u,reg,2u,eligible,eligible,
                                  moves,reserves,3u,&nr)==EXP_CE_POOL_INVALID);
        }
    }
    puts("CONDITIONAL_RESERVE_BERTH_FIXED_POOL_12_CASES=PASS");
}

int main(void)
{
    conditional_reserve_berth();
    exact_average_and_conditional();
    average_annual_drops();
    pyramid_fixed();
    fixed_pool_capacity();
    uint32_t members[]={1,2,3,4},rank[]={2,1,4,3},pool[]={5,6};
    uint32_t next[]={99,99,99,99},reserve[]={99,99};
    uint32_t universe[]={1,2,3,4,5,6};
    ExpCePoolSwap work[2];
    assert(ExpCePool_Transition(0,1,members,rank,4,pool,2,1,1,6,work,2,next,reserve)==EXP_CE_POOL_INVALID);
    assert(ExpCePool_Transition(1,0,members,rank,4,pool,2,1,1,6,work,2,next,reserve)==EXP_CE_POOL_WAIT);
    assert(ExpCePool_Transition(1,1,members,rank,4,pool,2,1,1,0,work,2,next,reserve)==EXP_CE_POOL_WAIT);
    assert(ExpCePool_Transition(1,1,members,rank,4,pool,2,1,1,5,work,2,next,reserve)==EXP_CE_POOL_INVALID);
    rank[0]=9;
    assert(ExpCePool_Transition(1,1,members,rank,4,pool,2,1,1,6,work,2,next,reserve)==EXP_CE_POOL_INVALID);
    assert(next[0]==99 && next[1]==99 && next[2]==99 && next[3]==99 && reserve[0]==99 && reserve[1]==99);
    assert(ExpCePool_Recover(universe,6,rank,4,reserve,2)==EXP_CE_POOL_INVALID);
    assert(reserve[0]==99 && reserve[1]==99);
    rank[0]=2;
    assert(ExpCePool_Transition(1,1,members,rank,4,pool,2,1,1,6,work,2,next,reserve)==EXP_CE_POOL_READY);
    assert(next[0]==1 && next[1]==2 && next[2]==5 && next[3]==6 && reserve[0]==3 && reserve[1]==4);
    { uint32_t up=0,down=0;
      assert(ExpCePool_Balance(3,0,1,&up,&down)==EXP_CE_POOL_READY && up==4 && down==3);
      assert(ExpCePool_Balance(3,1,0,&up,&down)==EXP_CE_POOL_READY && up==3 && down==4);
      assert(ExpCePool_Balance(2,1,1,&up,&down)==EXP_CE_POOL_READY && up==2 && down==2);
      assert(ExpCePool_Balance(UINT32_MAX,1,0,&up,&down)==EXP_CE_POOL_INVALID && up==2 && down==2);
    }
    cross_region();cross_repeat();cross_consecutive();
    {   /* v00.13.387 several play-out pairs: ranked 1..12, direct 3, two pairs
         * (ranked[8] vs pool[3], ranked[7] vs pool[4]); an undecided pair WAITs, a challenger swaps with the club it beat */
        uint32_t rk[12],mem[12],pl[6]={101,102,103,104,105,106},nm[12],np2[6],w[2],i;
        ExpCePoolSwap sw[8]={{0,0}};
        uint32_t cnt=0;
        for(i=0;i<12;++i){rk[i]=mem[i]=i+1u;}
        w[0]=0;w[1]=0;
        assert(ExpCePool_PlanN(rk,12,pl,6,3,2,w,sw,8,&cnt)==EXP_CE_POOL_WAIT);
        w[0]=9;w[1]=105;                                  /* pair0: club above the drop (rank 9) holds; pair1: challenger wins */
        assert(ExpCePool_PlanN(rk,12,pl,6,3,2,w,sw,8,&cnt)==EXP_CE_POOL_READY && cnt==4);
        assert(sw[0].relegated==12 && sw[0].promoted==101 && sw[2].relegated==10 && sw[2].promoted==103);
        assert(sw[3].relegated==8 && sw[3].promoted==105);
        w[0]=7;                                            /* not a participant of pair 0 */
        assert(ExpCePool_PlanN(rk,12,pl,6,3,2,w,sw,8,&cnt)==EXP_CE_POOL_INVALID);
        w[0]=104;w[1]=8;
        assert(ExpCePool_TransitionN(1,1,mem,rk,12,pl,6,3,2,w,sw,8,nm,np2)==EXP_CE_POOL_READY);
        for(i=0;i<12;++i)assert(nm[i]!=12u && nm[i]!=11u && nm[i]!=10u && nm[i]!=9u);   /* three direct + the beaten club */
        assert(nm[8]==104u && nm[7]==8u);
        assert(ExpCePool_PlanN(rk,12,pl,6,3,9,w,sw,8,&cnt)==EXP_CE_POOL_INVALID);       /* more than 8 pairs */
        { uint32_t one=105;                                /* the 0/1-pair form is unchanged */
          assert(ExpCePool_Plan(rk,12,pl,6,3,1,one,sw,8,&cnt)==EXP_CE_POOL_INVALID);
          one=104;assert(ExpCePool_Plan(rk,12,pl,6,3,1,one,sw,8,&cnt)==EXP_CE_POOL_READY && cnt==4);
          assert(ExpCePool_Plan(rk,12,pl,6,3,0,5,sw,8,&cnt)==EXP_CE_POOL_INVALID); }
    }
    exercise(1,1);exercise(3,0);exercise(2,0);exercise(0,0);
    puts("BOTTOM_POOL_TRANSITION_ISOLATED=PASS 4000 ordinary + 1000 cross-region cycles + consecutive borrowing");
    return 0;
}
