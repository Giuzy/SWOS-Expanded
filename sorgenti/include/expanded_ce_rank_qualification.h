#ifndef EXPANDED_CE_RANK_QUALIFICATION_H
#define EXPANDED_CE_RANK_QUALIFICATION_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Select exact 1-based positions from a certified ordered snapshot. The
 * caller resolves eligibility from CE membership and previously assigned
 * places; this kernel has no sporting result or membership writer.
 * A reallocation rule fills vacancies from later ranks and passes only
 * unfilled places to the next explicit receiving rule. No partial output. */
static inline int ExpCeRank_Choose(const uint32_t *ranked,const uint8_t *eligible,
    uint32_t n,uint32_t first,uint32_t last,int reallocate,int skip,
    uint32_t incoming,uint32_t *ranks,uint32_t cap,uint32_t *count,uint32_t *deficit)
{
    uint32_t i,j,want,limit,taken=0u,remaining=incoming;
    if(!ranked || !eligible || !ranks || !count || !deficit || !first ||
       last<first || last>n || (reallocate && skip))return 0;
    want=last-first+1u;
    if(reallocate) {
        if(incoming>UINT32_MAX-want)return 0;
        want+=incoming;remaining=0u;
    }
    for(i=0u;i<n;++i) {
        if(!ranked[i] || eligible[i]>1u)return 0;
        for(j=0u;j<i;++j)if(ranked[i]==ranked[j])return 0;
    }
    limit=reallocate?n:last;
    for(i=first-1u;i<limit && taken<want;++i) {
        if(!eligible[i]){if(!reallocate && !skip)return 0;continue;}
        ++taken;
    }
    if(taken>cap)return 0;
    if(reallocate)remaining=want-taken;
    j=0u;
    for(i=first-1u;i<limit && j<taken;++i)if(eligible[i])ranks[j++]=i+1u;
    *count=taken;*deficit=remaining;
    return 1;
}
#endif
