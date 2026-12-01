#ifndef EXPANDED_CE_POOL_H
#define EXPANDED_CE_POOL_H

#include <stdint.h>

typedef struct {
    uint32_t relegated, promoted;
} ExpCePoolSwap;

enum {
    EXP_CE_POOL_INVALID = -1,
    EXP_CE_POOL_WAIT = 0,
    EXP_CE_POOL_READY = 1
};

/* Plan, never apply, an exchange at the bottom of a sporting pyramid.
 * ranked: final complete table, best first, stable club IDs.
 * pool: at least direct + playoff eligible clubs, in resolved role order.
 * Index direct is the challenger if playoff == 1; remaining clubs are standby.
 * winner must come from a completed OG tie, verified by the caller.
 * A zero winner means not decided. No synthetic matches, RNG or CAR writes.
 * Output capacity is np; output must not alias input. No partial plan on error.
 */
/* v00.13.387: `playoff` play-out pairs (1..8). Pair i: the club ranked just above the direct
 * drop minus i (ranked[n-direct-1-i]) against the pool challenger pool[direct+i];
 * winners[i] is the certified winner of that pair (0 = not decided yet -> WAIT). A challenger
 * that wins swaps places with the club it beat. ExpCePool_Plan below is the 0/1-pair form. */
#define EXP_CE_POOL_MAX_PLAYOFF 8u
static inline int ExpCePool_PlanN(const uint32_t *ranked, uint32_t n,
    const uint32_t *pool, uint32_t np, uint32_t direct, uint32_t playoff,
    const uint32_t *winners, ExpCePoolSwap *out, uint32_t cap, uint32_t *count)
{
    uint32_t i,j;
    if (!count) return EXP_CE_POOL_INVALID;
    *count=0;
    if (!ranked || !n || playoff>EXP_CE_POOL_MAX_PLAYOFF || direct>=n ||
        playoff>=n-direct || np<direct+playoff ||
        (np && !pool) || ((direct+playoff) && (!out || cap<direct+playoff)) ||
        (playoff && !winners)) return EXP_CE_POOL_INVALID;
    for (i=0;i<n;++i) {
        if (!ranked[i]) return EXP_CE_POOL_INVALID;
        for (j=0;j<i;++j)
            if (ranked[i]==ranked[j]) return EXP_CE_POOL_INVALID;
    }
    for (i=0;i<np;++i) {
        if (!pool[i]) return EXP_CE_POOL_INVALID;
        for (j=0;j<n;++j)
            if (pool[i]==ranked[j]) return EXP_CE_POOL_INVALID;
        for (j=0;j<i;++j)
            if (pool[i]==pool[j]) return EXP_CE_POOL_INVALID;
    }
    for (i=0;i<playoff;++i) {
        if (!winners[i]) return EXP_CE_POOL_WAIT;
        if (winners[i]!=ranked[n-direct-1u-i] && winners[i]!=pool[direct+i])
            return EXP_CE_POOL_INVALID;
    }
    for (i=0;i<direct;++i)
        out[i]=(ExpCePoolSwap){ranked[n-1u-i],pool[i]};
    *count=direct;
    for (i=0;i<playoff;++i)
        if (winners[i]==pool[direct+i])
            out[(*count)++]=(ExpCePoolSwap){ranked[n-direct-1u-i],pool[direct+i]};
    return EXP_CE_POOL_READY;
}
static inline int ExpCePool_Plan(const uint32_t *ranked, uint32_t n,
    const uint32_t *pool, uint32_t np, uint32_t direct, uint32_t playoff,
    uint32_t winner, ExpCePoolSwap *out, uint32_t cap, uint32_t *count)
{
    if (count) *count=0;
    if (playoff>1u || (!playoff && winner)) return EXP_CE_POOL_INVALID;
    return ExpCePool_PlanN(ranked,n,pool,np,direct,playoff,&winner,out,cap,count);
}
/* Counts only; caller stages all affected pyramids atomically. */
static inline int ExpCePool_Balance(uint32_t ordinary,uint32_t incoming,
    uint32_t outgoing,uint32_t *up,uint32_t *down)
{
    uint32_t a=ordinary,b=ordinary;
    if(!up || !down || up==down)return EXP_CE_POOL_INVALID;
    if(incoming>outgoing) {
        if(UINT32_MAX-b<incoming-outgoing)return EXP_CE_POOL_INVALID;
        b+=incoming-outgoing;
    } else {
        if(UINT32_MAX-a<outgoing-incoming)return EXP_CE_POOL_INVALID;
        a+=outgoing-incoming;
    }
    *up=a;*down=b;
    return EXP_CE_POOL_READY;
}
#endif
