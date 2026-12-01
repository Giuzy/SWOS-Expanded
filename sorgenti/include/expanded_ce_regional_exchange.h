#ifndef EXPANDED_CE_REGIONAL_EXCHANGE_H
#define EXPANDED_CE_REGIONAL_EXCHANGE_H
#include <stdint.h>
#include <string.h>
/* Native CE family has at most 16 divisions and 15 movements per division.
 * Pure assignment of already decided sporting movements, never a result writer.
 * A solution is accepted only if its group allocation is unique. Slot permutations
 * inside the same group do not count as different allocations. */
#define EXP_CE_ROUTE_GROUPS 16u
#define EXP_CE_ROUTE_MOVES (EXP_CE_ROUTE_GROUPS*15u)
typedef struct ExpCeRouteWork {
    uint16_t allowed[EXP_CE_ROUTE_MOVES];
    int16_t owner[EXP_CE_ROUTE_MOVES];
    uint8_t group[EXP_CE_ROUTE_MOVES],seen[EXP_CE_ROUTE_MOVES];
    uint32_t n;
} ExpCeRouteWork;
static int ExpCeRoute_Augment(ExpCeRouteWork *w,uint32_t club)
{
    uint32_t i;
    for(i=0;i<w->n;++i){
        const uint16_t bit=(uint16_t)(1u<<w->group[i]);
        if(w->seen[i] || !(w->allowed[club]&bit))continue;
        w->seen[i]=1u;
        if(w->owner[i]<0 || ExpCeRoute_Augment(w,(uint32_t)w->owner[i])){
            w->owner[i]=(int16_t)club;return 1;
        }
    }
    return 0;
}
static int ExpCeRoute_Match(ExpCeRouteWork *w,uint8_t *groups)
{
    uint32_t i;
    for(i=0;i<w->n;++i)w->owner[i]=-1;
    for(i=0;i<w->n;++i){
        memset(w->seen,0,w->n);
        if(!ExpCeRoute_Augment(w,i))return 0;
    }
    for(i=0;i<w->n;++i)groups[(uint32_t)w->owner[i]]=w->group[i];
    return 1;
}
/* 1 unique, 0 impossible, -1 ambiguous, -2 malformed. Out unchanged on failure. */
static int ExpCeRoute_Unique(const uint16_t *allowed,uint32_t n,
                             const uint8_t capacity[EXP_CE_ROUTE_GROUPS],uint8_t *out)
{
    ExpCeRouteWork w;uint8_t first[EXP_CE_ROUTE_MOVES],other[EXP_CE_ROUTE_MOVES];
    uint32_t i,j,k=0;uint16_t active=0;
    if(!allowed || !capacity || !out || !n || n>EXP_CE_ROUTE_MOVES)return -2;
    memset(&w,0,sizeof w);w.n=n;
    for(i=0;i<EXP_CE_ROUTE_GROUPS;++i){
        if(capacity[i]>15u || capacity[i]>n-k)return -2;
        if(capacity[i])active|=(uint16_t)(1u<<i);
        for(j=0;j<capacity[i];++j)w.group[k++]=(uint8_t)i;
    }
    if(k!=n)return -2;
    for(i=0;i<n;++i){
        if(!allowed[i] || (allowed[i]&~active))return -2;
        w.allowed[i]=allowed[i];
    }
    if(!ExpCeRoute_Match(&w,first))return 0;
    for(i=0;i<n;++i){
        const uint16_t keep=w.allowed[i];
        w.allowed[i]=(uint16_t)(keep&~(1u<<first[i]));
        if(w.allowed[i] && ExpCeRoute_Match(&w,other))return -1;
        w.allowed[i]=keep;
    }
    memcpy(out,first,n);return 1;
}
#endif
