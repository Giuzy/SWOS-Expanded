/* One explicit joint regular-season round template, two equal groups.
 * Slot 0..size-1 is group 1, size..2*size-1 is group 2.
 * Each round contains size oriented matches; no score or date writer.
 * Caller owns the approved slots/rivalries, calendar and CE fixture IDs. */
#ifndef EXPANDED_CE_JOINT_ROUNDS_H
#define EXPANDED_CE_JOINT_ROUNDS_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static inline int ExpCeJoint_Validate(uint32_t size,uint32_t meetings,
    uint32_t cross,uint32_t rounds,const uint8_t *pairs)
{
    uint16_t *counts;
    uint32_t i,j,r,n;
    uint8_t used[256];
    int ok=0;
    if(!pairs || size<2u || size>128u || !meetings || meetings>4u ||
       !cross || cross>size*4u || rounds!=(size-1u)*meetings+cross)return 0;
    n=2u*size;
    counts=(uint16_t *)calloc((size_t)n*n,sizeof *counts);
    if(!counts)return 0;
    for(r=0u;r<rounds;++r) {
        memset(used,0,n);
        for(i=0u;i<size;++i) {
            uint32_t h=pairs[2u*(r*size+i)],a=pairs[2u*(r*size+i)+1u];
            if(h>=n || a>=n || h==a || used[h] || used[a])goto done;
            used[h]=used[a]=1u;
            ++counts[h*n+a];
        }
    }
    for(i=0u;i<n;++i) {
        uint32_t nc=0u;
        for(j=0u;j<n;++j)if(i!=j) {
            uint32_t h=counts[i*n+j],a=counts[j*n+i];
            if(i/size==j/size) {
                if(h+a!=meetings || h>a+1u || a>h+1u)goto done;
            } else nc+=h+a;
        }
        if(nc!=cross)goto done;
    }
    ok=1;
done:
    free(counts);return ok;
}
#endif
