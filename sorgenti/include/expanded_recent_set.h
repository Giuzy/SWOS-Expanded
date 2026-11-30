/* v00.13.376 bounded "recently applied" set with O(1) insert, lookup and
 * removal (RG-CE-FORWARD-PERF). Replaces the arrays that were shifted with
 * memmove on every insertion once full and searched linearly. Same
 * semantics: the newest RS_CAP entries are remembered, the oldest is
 * forgotten when a new one arrives. A ring holds the entries in insertion
 * order; an open-addressing table (2*RS_CAP, backward-shift deletion) maps
 * an entry to its ring slot. Header-only, no allocation. */
#ifndef EXPANDED_RECENT_SET_H
#define EXPANDED_RECENT_SET_H
#include <stdint.h>
#include <string.h>
#define RS_CAP 4096u               /* power of two */
typedef struct RsEntry { uint64_t ev; uint32_t team; uint8_t kind, used; } RsEntry;
typedef struct RecentSet {
    RsEntry ring[RS_CAP];
    uint16_t table[2u*RS_CAP];     /* ring slot + 1, 0 empty */
    uint32_t head, n;              /* next write slot, entries in the ring */
} RecentSet;
static inline uint32_t rs_hash(uint64_t ev,uint32_t team,uint8_t kind)
{
    uint64_t h=ev*UINT64_C(0x9E3779B97F4A7C15)^((uint64_t)team<<8|kind)*UINT64_C(0xC2B2AE3D27D4EB4F);
    return (uint32_t)(h^(h>>31))&(2u*RS_CAP-1u);
}
static inline void rs_reset(RecentSet *s){memset(s,0,sizeof *s);}
static inline int rs_find_pos(const RecentSet *s,uint64_t ev,uint32_t team,uint8_t kind)
{
    uint32_t h=rs_hash(ev,team,kind);
    while(s->table[h]) {
        const RsEntry *e=&s->ring[s->table[h]-1u];
        if(e->used && e->ev==ev && e->team==team && e->kind==kind)return (int)h;
        h=(h+1u)&(2u*RS_CAP-1u);
    }
    return -1;
}
static inline int rs_has(const RecentSet *s,uint64_t ev,uint32_t team,uint8_t kind)
{return rs_find_pos(s,ev,team,kind)>=0;}
static inline void rs_table_delete(RecentSet *s,uint32_t h)
{   /* backward-shift deletion keeps every probe chain intact */
    uint32_t j=h;
    s->table[h]=0;
    for(;;) {
        uint32_t k;
        j=(j+1u)&(2u*RS_CAP-1u);
        if(!s->table[j])return;
        {   const RsEntry *e=&s->ring[s->table[j]-1u];
            k=rs_hash(e->ev,e->team,e->kind);
        }
        if((j>h && (k<=h || k>j)) || (j<h && (k<=h && k>j))) {
            s->table[h]=s->table[j];s->table[j]=0;h=j;
        }
    }
}
static inline void rs_remove_slot(RecentSet *s,uint32_t slot)
{
    RsEntry *e=&s->ring[slot];
    int p;
    if(!e->used)return;
    p=rs_find_pos(s,e->ev,e->team,e->kind);
    if(p>=0)rs_table_delete(s,(uint32_t)p);
    e->used=0;
}
static inline void rs_add(RecentSet *s,uint64_t ev,uint32_t team,uint8_t kind)
{
    const uint32_t slot=s->head;
    uint32_t h;
    if(rs_has(s,ev,team,kind))return;
    if(s->n==RS_CAP)rs_remove_slot(s,slot);          /* forget the oldest */
    else ++s->n;
    s->ring[slot]=(RsEntry){ev,team,kind,1u};
    h=rs_hash(ev,team,kind);
    while(s->table[h])h=(h+1u)&(2u*RS_CAP-1u);
    s->table[h]=(uint16_t)(slot+1u);
    s->head=(slot+1u)&(RS_CAP-1u);
}
/* forget every entry of event ev (failed durable save) */
static inline void rs_remove_event(RecentSet *s,uint64_t ev)
{
    uint32_t i,slot=s->head;
    for(i=0;i<s->n;++i) {   /* rare path (failed save): every remembered entry */
        slot=(slot+RS_CAP-1u)&(RS_CAP-1u);
        if(s->ring[slot].used && s->ring[slot].ev==ev)rs_remove_slot(s,slot);
    }
}
#endif
