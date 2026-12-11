#ifndef EXPANDED_MANAGER_NATIONALITIES_H
#define EXPANDED_MANAGER_NATIONALITIES_H
/* Presentation/manager identity only. Existing native nationality bytes,
 * never team file indexes or new national teams. */
#include "expanded_national_2627.h"
typedef struct { uint8_t nat; const char *fifa, *name; } ExpManagerNatExtra;
static const ExpManagerNatExtra kExpManagerNatExtras[]={
    {153,"GDR","EAST GERMANY"},{154,"URS","SOVIET UNION"},{155,"FRG","WEST GERMANY"},
    {170,"GLP","GUADELOUPE"},{171,"MTQ","MARTINIQUE"},{172,"GUF","FRENCH GUIANA"},
    {193,"REU","REUNION"},{194,"MYT","MAYOTTE"}
};
static inline const ExpandedNationalRow *ExpManagerNat_Row(uint8_t nat)
{
    if(nat==59u)nat=197u;
    if(nat==66u)nat=52u;
    for(unsigned i=0;i<EXP_NATIONAL_COUNT;i++)
        if(kExpandedNational2627[i].og.nationalityCode==nat)return &kExpandedNational2627[i];
    return NULL;
}
static inline const char *ExpManagerNat_Name(uint8_t nat,int modern)
{
    if(nat==255u)return "OTHER";
    if(!modern){
        switch(nat){
        case 37:return "YUGOSLAVIA";
        case 86:return "ZAIRE";
        case 101:return "SWAZILAND";
        case 119:return "TAIWAN";
        case 47:return "MACEDONIA";
        case 6:return "CZECH REPUBLIC";
        default:break;
        }
    }
    const ExpandedNationalRow *r=ExpManagerNat_Row(nat);
    if(r)return r->name;
    for(unsigned i=0;i<sizeof kExpManagerNatExtras/sizeof kExpManagerNatExtras[0];i++)
        if(kExpManagerNatExtras[i].nat==nat)return kExpManagerNatExtras[i].name;
    return NULL;
}
static inline const char *ExpManagerNat_FlagCode(uint8_t nat)
{
    if(nat==255u)return "OTH";
    const ExpandedNationalRow *r=ExpManagerNat_Row(nat);
    if(r)return r->fifa;
    for(unsigned i=0;i<sizeof kExpManagerNatExtras/sizeof kExpManagerNatExtras[0];++i)
        if(kExpManagerNatExtras[i].nat==nat)return kExpManagerNatExtras[i].fifa;
    return NULL;
}
static inline int ExpManagerNat_Append(uint8_t *out,unsigned *n,uint8_t nat)
{
    for(unsigned i=0;i<*n;i++)if(out[i]==nat)return 1;
    if(*n>=255u)return 0;
    out[(*n)++]=nat;return 1;
}
static inline int ExpManagerNat_List(int modern,const uint8_t *original,uint8_t out[256])
{
    unsigned n=0;
    for(unsigned i=0;i<63;i++)if(!ExpManagerNat_Append(out,&n,original[i]))return -1;
    /* 9697: original national records plus additional already-defined legacy
     * nationality bytes. Do not expose the new 2627-only registry as 9697 teams.
     * Bahrain's original roster really uses byte 59, modern roster byte 197. */
    for(unsigned i=0;i<EXP_NATIONAL_COUNT;i++){
        const ExpandedNationalRow *r=&kExpandedNational2627[i];
        uint8_t nat=r->og.nationalityCode;
        if(!modern && r->added_global!=65535u && nat>=152u)continue;
        if(!modern && nat==197u)nat=59u;
        if(!ExpManagerNat_Append(out,&n,nat))return -1;
    }
    for(unsigned i=0;i<sizeof kExpManagerNatExtras/sizeof kExpManagerNatExtras[0];i++)
        if(!ExpManagerNat_Append(out,&n,kExpManagerNatExtras[i].nat))return -1;
    out[n++]=255u;
    return (int)n;
}
static inline unsigned ExpManagerNat_Index(const uint8_t *list,unsigned count,uint8_t nat)
{
    for(unsigned i=0;i<count;i++)if(list[i]==nat)return i;
    return count?count-1u:0u;
}
#endif
