/* Canonical assignment of free clubs only. Input in the caller's stable
 * administrative priority (not a sporting rank); prefer real affiliation,
 * then fill vacant regions in supplied order. Caller certifies that these
 * reserve pools may exchange any free club. No membership or federation
 * is changed here. Minimum number of non-home assignments by construction.
 * All arrays disjoint; invalid inputs leave assignment unchanged. */
#ifndef EXPANDED_CE_FIXED_POOL_H
#define EXPANDED_CE_FIXED_POOL_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static inline int ExpCePool_FixedAssign(const uint32_t *free_clubs,
    const uint32_t *home,uint32_t n,const uint32_t *capacity,uint32_t nr,
    uint32_t *assignment)
{
    uint32_t i,j,total=0u,*left=NULL,*tmp=NULL;
    int ok=0;
    if(!capacity || !nr || (n && (!free_clubs || !home || !assignment)))return 0;
    for(i=0u;i<nr;++i) {
        if(capacity[i]>n-total)return 0;
        total+=capacity[i];
    }
    if(total!=n)return 0;
    if(!n)return 1;
    for(i=0u;i<n;++i) {
        if(!free_clubs[i] || home[i]>=nr)return 0;
        for(j=0u;j<i;++j)if(free_clubs[j]==free_clubs[i])return 0;
    }
#if SIZE_MAX <= UINT32_MAX
    if(nr>SIZE_MAX/sizeof *left || n>SIZE_MAX/sizeof *tmp)return 0;
#endif
    left=(uint32_t *)malloc((size_t)nr*sizeof *left);
    tmp=(uint32_t *)malloc((size_t)n*sizeof *tmp);
    if(!left || !tmp)goto done;
    memcpy(left,capacity,(size_t)nr*sizeof *left);
    for(i=0u;i<n;++i) {
        tmp[i]=UINT32_MAX;
        if(left[home[i]]){tmp[i]=home[i];--left[home[i]];}
    }
    for(i=0u,j=0u;i<n;++i)if(tmp[i]==UINT32_MAX) {
        while(j<nr && !left[j])++j;
        if(j==nr)goto done;
        tmp[i]=j;--left[j];
    }
    memcpy(assignment,tmp,(size_t)n*sizeof *tmp);ok=1;
done:
    free(left);free(tmp);return ok;
}
#endif
