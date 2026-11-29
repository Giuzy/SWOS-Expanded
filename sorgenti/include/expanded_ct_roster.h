#ifndef EXPANDED_CT_ROSTER_H
#define EXPANDED_CT_ROSTER_H
#include <stdint.h>
#define EXP_CT_LEGACY_CAPACITY 20u
#define EXP_CT_MINIMUM 20u
#ifdef SWOS_SDL_BUILD
#define EXP_CT_CAPACITY 30u
#else
#define EXP_CT_CAPACITY EXP_CT_LEGACY_CAPACITY
#endif
#define EXP_CT_LOOKUP_BYTES (4u*EXP_CT_CAPACITY)
#define EXP_CT_NAME_BYTES (17u*EXP_CT_CAPACITY)
static inline int ExpCtRoster_Ready(unsigned count)
{return count>=EXP_CT_MINIMUM && count<=EXP_CT_CAPACITY;}
static inline int ExpCtRoster_Compatible(unsigned index,unsigned source_gk,unsigned slot_gk)
{return index<EXP_CT_CAPACITY && (index>=EXP_CT_LEGACY_CAPACITY || source_gk==slot_gk);}
static inline int ExpCtRoster_Permutation(const uint8_t *order,unsigned span)
{
    uint32_t seen=0;
    if(!order || span>32u)return 0;
    for(unsigned i=0;i<span;i++){
        unsigned p=order[i];
        if(p>=span || (seen&(UINT32_C(1)<<p)))return 0;
        seen|=UINT32_C(1)<<p;
    }
    return 1;
}
#endif
