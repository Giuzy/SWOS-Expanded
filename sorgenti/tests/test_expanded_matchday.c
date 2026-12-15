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
    /* squad limits: 4 foreigners and 3 over age in the nomination, 2 young starters */
    const ExpMdLimits lim={4,3,2,69,20,28,0,0,0,0,0,0,0,0,0};
    for(unsigned i=0;i<32;i++)r[i]=(ExpMdCandidate){(uint8_t)i,(uint8_t)(i==0||i==17?0:6),1,0};
    for(unsigned i=1;i<=7;i++)r[i].flags=EXP_MD_FOREIGN;
    for(unsigned i=8;i<=12;i++)r[i].flags=EXP_MD_VETERAN;
    r[25].flags=r[26].flags=EXP_MD_YOUNG;
    assert(ExpMd_BuildLimited(r,30,12,&lim,&o)&&o.count==23);
    {unsigned f=0,v=0,y=0,k=0;for(unsigned i=0;i<o.count;i++){const uint8_t g=r[o.order[i]].flags;
        if(g&EXP_MD_FOREIGN)++f;if(g&EXP_MD_VETERAN)++v;if(i<11&&(g&EXP_MD_YOUNG))++y;if(i<11&&!r[o.order[i]].role)++k;}
     assert(f==4 && v==3 && y==2 && k==1);}
    /* without limits the nomination is the roster order */
    assert(ExpMd_BuildLimited(r,30,12,NULL,&o));for(unsigned i=0;i<o.count;i++)assert(o.order[i]==i);
    /* too few eligible players: the limited build refuses, the caller plays without limits */
    for(unsigned i=0;i<30;i++)r[i].flags=EXP_MD_FOREIGN;
    assert(!ExpMd_BuildLimited(r,30,12,&lim,&o) && ExpMd_Build(r,30,12,&o));
    /* Chile Segunda: the nomination of 18 holds 4 under 25, one of them under 21 */
    {const ExpMdLimits seg={EXP_MD_NO_MAX,EXP_MD_NO_MAX,0,71,0,255,4,25,1,21,0,0,0,0,0};
     for(unsigned i=0;i<30;i++)r[i]=(ExpMdCandidate){(uint8_t)i,(uint8_t)(i==0||i==17?0:6),1,0};
     r[2].flags=EXP_MD_SQUAD_YOUNG;
     r[24].flags=r[25].flags=r[26].flags=r[27].flags=EXP_MD_SQUAD_YOUNG;
     r[29].flags=EXP_MD_SQUAD_YOUNG|EXP_MD_JUNIOR;
     assert(ExpMd_BuildLimited(r,30,7,&seg,&o)&&o.count==18);
     unsigned y=0,j=0;
     for(unsigned i=0;i<o.count;i++){const uint8_t g=r[o.order[i]].flags;
         if(g&EXP_MD_SQUAD_YOUNG)++y;if(g&EXP_MD_JUNIOR)++j;}
     assert(y==4 && j==1);}
    {const ExpMdLimits strict={.max_foreign=2,.max_veteran=EXP_MD_NO_MAX,.min_young=3,
                               .strict_limits=1,.young_birth_from=2006};
     for(unsigned i=0;i<30;i++)r[i]=(ExpMdCandidate){(uint8_t)i,(uint8_t)(i==0||i==17?0:6),1,0};
     r[1].flags=r[2].flags=r[3].flags=EXP_MD_FOREIGN;
     r[24].flags=r[25].flags=r[26].flags=EXP_MD_YOUNG;
     r[29].flags=EXP_MD_FOREIGN_UNKNOWN|EXP_MD_AGE_UNKNOWN;
     assert(ExpMd_BuildLimited(r,30,12,&strict,&o));
     unsigned f=0,y=0;
     for(unsigned i=0;i<o.count;i++){unsigned g=r[o.order[i]].flags;assert(!(g&EXP_MD_FOREIGN_UNKNOWN));
         if(g&EXP_MD_FOREIGN)++f;if(i<11&&(g&EXP_MD_YOUNG))++y;}
     assert(f==2 && y==3);
     r[26].available=0;assert(!ExpMd_BuildLimited(r,30,12,&strict,&o));
     r[26].available=1;r[26].flags=EXP_MD_AGE_UNKNOWN;assert(!ExpMd_BuildLimited(r,30,12,&strict,&o));
     assert(ExpMd_YouthEligible(&strict,2006,2026) && ExpMd_YouthEligible(&strict,2007,2026));
     assert(!ExpMd_YouthEligible(&strict,2005,2026) && !ExpMd_YouthEligible(&strict,0,2026));
     assert(!ExpMd_YouthEligible(&strict,2027,2026));
     assert(ExpMd_YouthChangeAllowed(3,3,1,1,0));
     assert(!ExpMd_YouthChangeAllowed(3,3,1,0,0));
     assert(ExpMd_YouthChangeAllowed(3,4,1,0,0));
     assert(ExpMd_YouthChangeAllowed(3,3,0,0,0));
     assert(ExpMd_YouthChangeAllowed(3,2,1,0,1));
     assert(!ExpMd_YouthChangeAllowed(3,2,1,0,0));
     assert(!ExpMd_YouthChangeAllowed(3,0,1,0,1));
     assert(ExpMd_YouthRequired(&strict,1)==3u);
     ExpMdLimits relief=strict;relief.young_red_relief=1;
     assert(ExpMd_YouthRequired(&relief,0)==3u && ExpMd_YouthRequired(&relief,1)==2u);
     assert(ExpMd_YouthRequired(&relief,3)==0u && ExpMd_YouthRequired(&relief,4)==0u);
     assert(ExpMd_YouthChangeAllowed(ExpMd_YouthRequired(&relief,1),2,0,0,0));
     assert(!ExpMd_YouthChangeAllowed(ExpMd_YouthRequired(&relief,1),2,1,0,0));}
    {const ExpMdYouthSpan s[]={{0,45},{30,60},{75,90}};unsigned credit=999u;
     uint32_t deduction=999u;
     assert(ExpMd_YouthMinuteCredit(s,3u,90u,90u,1,&credit)==1 && credit==75u);
     assert(ExpMd_YouthMinuteCredit(s,3u,90u,50u,1,&credit)==1 && credit==50u);
     assert(ExpMd_YouthMinuteCredit(s,3u,90u,90u,0,&credit)==0 && credit==50u);
     assert(ExpMd_YouthMinuteCredit(NULL,0u,90u,90u,1,&credit)==1 && credit==0u);
     {const ExpMdYouthSpan bad[]={{80,91}};
      assert(ExpMd_YouthMinuteCredit(bad,1u,90u,90u,1,&credit)==-1 && credit==0u);}
     assert(ExpMd_YouthMinutePenalty(899u,900u,3u,0,&deduction)==0 && deduction==999u);
     assert(ExpMd_YouthMinutePenalty(899u,900u,3u,1,&deduction)==1 && deduction==3u);
     assert(ExpMd_YouthMinutePenalty(900u,900u,3u,1,&deduction)==1 && deduction==0u);}
    {const uint64_t events[]={11u,12u,13u};
     const ExpMdYouthSpan a[]={{0,45},{30,90}},b[]={{0,40}},c[]={{0,20}};
     ExpMdYouthTrace traces[]={{13u,5u,c,1u,90u,1u},{11u,5u,a,2u,90u,1u},{12u,5u,b,1u,90u,1u}};
     uint32_t credit=999u,deduction=999u;
     assert(ExpMd_YouthCampaignCredit(events,3u,5u,traces,2u,90u,&credit)==0 && credit==999u);
     assert(ExpMd_YouthCampaignCredit(events,3u,5u,traces,3u,90u,&credit)==1 && credit==150u);
     assert(ExpMd_YouthMinutePenalty(credit,151u,3u,1,&deduction)==1 && deduction==3u);
     traces[2].complete=0u;credit=999u;
     assert(ExpMd_YouthCampaignCredit(events,3u,5u,traces,3u,90u,&credit)==0 && credit==999u);
     traces[2].complete=1u;traces[2].club=6u;
     assert(ExpMd_YouthCampaignCredit(events,3u,5u,traces,3u,90u,&credit)==-1 && credit==999u);
     traces[2].club=5u;traces[2].event_id=11u;
     assert(ExpMd_YouthCampaignCredit(events,3u,5u,traces,3u,90u,&credit)==-1 && credit==999u);
     traces[2].event_id=99u;
     assert(ExpMd_YouthCampaignCredit(events,3u,5u,traces,3u,90u,&credit)==-1 && credit==999u);
     traces[2].event_id=12u;
     assert(ExpMd_YouthCampaignCredit(events,3u,5u,traces,3u,90u,&credit)==1 && credit==150u);
     {int eligible=99;
      assert(ExpMd_YouthCallupEligible(events,3u,5u,traces,2u,90u,90u,&eligible)==0 && eligible==99);
      assert(ExpMd_YouthCallupEligible(events,3u,5u,traces,3u,90u,150u,&eligible)==1 && eligible==1);
      assert(ExpMd_YouthCallupEligible(events,3u,5u,traces,3u,90u,151u,&eligible)==1 && eligible==0);
      assert(ExpMd_YouthCallupEligible(events,3u,5u,traces,3u,90u,0u,&eligible)==-1 && eligible==0);}}
    puts("EXPANDED_MATCHDAY=PASS");return 0;
}
