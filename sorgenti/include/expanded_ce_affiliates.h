#ifndef EXPANDED_CE_AFFILIATES_H
#define EXPANDED_CE_AFFILIATES_H
#include <stdint.h>
#include <stddef.h>
/* Pure movement rule, no results, RNG, membership writer or CAR of its own.
 * IDs, ranked candidates and eligibility come from the CE transaction. */
typedef struct { uint32_t parent, filial; } ExpCeAffiliatePair;
enum { EXP_AF_ACTIVE=1, EXP_AF_FIRST_LOWER=2, EXP_AF_EXPIRED=3 };
static inline int ExpCeAffiliate_Has(const uint32_t *a,size_t n,uint32_t id)
{
    for(size_t i=0;i<n;++i)if(a[i]==id)return 1;
    return 0;
}
static inline int ExpCeAffiliate_Unique(const uint32_t *a,size_t n)
{
    if(n && !a)return 0;
    for(size_t i=0;i<n;++i)if(!a[i] || ExpCeAffiliate_Has(a,i,a[i]))return 0;
    return 1;
}
/* Art. 10: only an active link and the parent in the destination matter.
 * The caller must pass the regulation's actual destination membership. */
static inline int ExpCeAffiliate_PromotionAllowed(uint32_t club,const ExpCeAffiliatePair *links,
    size_t nlinks,const uint32_t *destination,size_t ndest)
{
    if(!club || (nlinks && !links) || (ndest && !destination))return 0;
    for(size_t i=0;i<nlinks;++i)if(links[i].filial==club &&
        ExpCeAffiliate_Has(destination,ndest,links[i].parent))return 0;
    return 1;
}
/* Art. 9: union ordinary and forced relegations, then fill exactly the
 * corresponding number of promotion places from the certified ranking.
 * Active links only. Inputs must be complete, disjoint club memberships;
 * eligible[k] comes from the same CE ranking, not a second sports model.
 * On failure outputs and count remain untouched. */
static inline int ExpCeAffiliate_Compensate(const ExpCeAffiliatePair *links,size_t nlinks,
    const uint32_t *upper_down,size_t nu,const uint32_t *middle,size_t nm,
    const uint32_t *ordinary_down,size_t no,const uint32_t *lower_rank,
    const uint8_t *eligible,size_t nl,uint32_t *down,uint32_t *up,size_t cap,size_t *count)
{
    size_t extra=0,available=0,w;
    if(!count || !down || !up || !ordinary_down || !no || !eligible ||
       (nlinks && !links) || !ExpCeAffiliate_Unique(upper_down,nu) ||
       !ExpCeAffiliate_Unique(middle,nm) || !ExpCeAffiliate_Unique(ordinary_down,no) ||
       !ExpCeAffiliate_Unique(lower_rank,nl) || no>cap)return 0;
    for(size_t i=0;i<nu;++i)if(ExpCeAffiliate_Has(middle,nm,upper_down[i]) ||
        ExpCeAffiliate_Has(lower_rank,nl,upper_down[i]))return 0;
    for(size_t i=0;i<nm;++i)if(ExpCeAffiliate_Has(lower_rank,nl,middle[i]))return 0;
    for(size_t i=0;i<no;++i)if(!ExpCeAffiliate_Has(middle,nm,ordinary_down[i]))return 0;
    for(size_t i=0;i<nlinks;++i) {
        const ExpCeAffiliatePair l=links[i];
        if(!l.parent || !l.filial || l.parent==l.filial)return 0;
        for(size_t j=0;j<i;++j)if(links[j].filial==l.filial || links[j].parent==l.filial ||
            links[j].filial==l.parent)return 0;
        if(ExpCeAffiliate_Has(upper_down,nu,l.parent) && ExpCeAffiliate_Has(middle,nm,l.filial) &&
           !ExpCeAffiliate_Has(ordinary_down,no,l.filial))++extra;
    }
    if(extra>cap-no || extra>nm-no)return 0;
    for(size_t i=0;i<nl;++i){if(eligible[i]>1u)return 0;available+=eligible[i];}
    if(available<no+extra)return 0;
    for(w=0;w<no;++w)down[w]=ordinary_down[w];
    for(size_t i=0;i<nlinks;++i)if(ExpCeAffiliate_Has(upper_down,nu,links[i].parent) &&
        ExpCeAffiliate_Has(middle,nm,links[i].filial) && !ExpCeAffiliate_Has(ordinary_down,no,links[i].filial))
        down[w++]=links[i].filial;
    w=0;
    for(size_t i=0;i<nl && w<no+extra;++i)if(eligible[i])up[w++]=lower_rank[i];
    *count=w;return 1;
}
/* Art. 11: input is a completed edition's actual movement; no reset at
 * July 1. Once expired, a new link requires a new verified agreement. */
static inline unsigned ExpCeAffiliate_AfterSeason(unsigned state,unsigned relegated,unsigned returned)
{
    if(state<EXP_AF_ACTIVE || state>EXP_AF_EXPIRED || relegated>1u || returned>1u ||
       (relegated && returned))return 0;
    if(state==EXP_AF_EXPIRED)return EXP_AF_EXPIRED;
    if(state==EXP_AF_FIRST_LOWER)return returned?EXP_AF_ACTIVE:EXP_AF_EXPIRED;
    return relegated?EXP_AF_FIRST_LOWER:EXP_AF_ACTIVE;
}
#endif
