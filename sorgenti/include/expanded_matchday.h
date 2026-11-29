#ifndef EXPANDED_MATCHDAY_H
#define EXPANDED_MATCHDAY_H
#include <stdint.h>
#include <string.h>
enum { EXP_MD_CAP=32, EXP_MD_XI=11, EXP_MD_BENCH=15, EXP_MD_EMPTY=255 };
typedef struct { uint8_t id,role,available; } ExpMdCandidate;
typedef struct { uint8_t order[EXP_MD_CAP],count; } ExpMdOrder;
/* The order of the candidates is the nominated roster order. Keep every
 * legal starter in place; fill holes from unused available reserves, same
 * role first. Only one goalkeeper in the XI. A shorter bench is legal. */
static inline int ExpMd_Build(const ExpMdCandidate *r,unsigned n,unsigned bench,ExpMdOrder *out)
{
    uint32_t used=0;
    if(!r || !out || n>EXP_MD_CAP || n<EXP_MD_XI || bench>EXP_MD_BENCH)return 0;
    memset(out->order,EXP_MD_EMPTY,sizeof out->order);out->count=0;
    for(unsigned i=0;i<EXP_MD_XI;++i) {
        const ExpMdCandidate a=r[i];
        if(a.available && a.id<EXP_MD_CAP && ((a.role==0)==(i==0)) && !(used&(UINT32_C(1)<<a.id))) {
            out->order[i]=a.id;used|=UINT32_C(1)<<a.id;
        }
    }
    for(unsigned i=0;i<EXP_MD_XI;++i) {
        if(out->order[i]!=EXP_MD_EMPTY)continue;
        int found=-1;
        for(unsigned pass=0;pass<2 && found<0;++pass)
            for(unsigned j=0;j<n;++j) {
                const ExpMdCandidate a=r[j];
                if(!a.available || a.id>=EXP_MD_CAP || (used&(UINT32_C(1)<<a.id)) || ((a.role==0)!=(i==0)))continue;
                if(!pass && a.role!=r[i].role)continue;
                found=(int)j;break;
            }
        if(found<0)return 0;
        const unsigned id=r[found].id;
        out->order[i]=(uint8_t)id;used|=UINT32_C(1)<<id;
    }
    out->count=EXP_MD_XI;
    for(unsigned j=0;j<n && out->count<EXP_MD_XI+bench;++j) {
        const ExpMdCandidate a=r[j];
        if(!a.available || a.id>=EXP_MD_CAP || (used&(UINT32_C(1)<<a.id)))continue;
        out->order[out->count++]=a.id;used|=UINT32_C(1)<<a.id;
    }
    return 1;
}
#endif
