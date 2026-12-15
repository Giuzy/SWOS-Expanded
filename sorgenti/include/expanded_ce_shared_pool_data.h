#ifndef EXPANDED_CE_SHARED_POOL_DATA_H
#define EXPANDED_CE_SHARED_POOL_DATA_H
/* Shared immutable catalogue; no sporting decisions, no CAR writes. */
#include "expanded_ce_shared_pool_identity.h"
#include "expanded_national_2627.h"
#include "expanded_test_zero.h"
#include "sqx_match_store.h" /* existing exact PlayerFile hex decoder */
/* Pool globals stored in earlier CARs descend from the old 2560 ceiling. */
#define EXP_CE_POOL_SAVED_CAPACITY ((GLOBAL_TEAM_NUMBERS)>2560u?2560u:(GLOBAL_TEAM_NUMBERS))
#include "mjson.h"
#include "swos_io.h"
#include "game_types.h"
#include "world.h"
#include "team_pool.h"   /* v00.13.387: World_TeamPools (off-file pools of a country) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
typedef struct ExpCeSharedPoolRow {
    uint32_t id, key;
    uint16_t raw,global;
    uint8_t country,division;
    uint8_t admin;          /* retired compatibility field, always zero; no result policy */
    char name[18];
    uint16_t real_mask;
    PlayerFile real_players[16];
    char coach[24];         /* native 23-byte field plus JSON terminator */
    uint8_t has_kit,kit[2][5]; /* optional: shirt type, stripes, basic, shorts, socks */
    uint8_t n_extra;        /* places 17..30, like the squad_extras of a file club */
    PlayerFile extra[14];
} ExpCeSharedPoolRow;
typedef struct ExpCeSharedPoolData {
    ExpCeSharedPoolRow *rows;
    uint32_t n;
} ExpCeSharedPoolData;
static inline void ExpCeSharedPool_Free(ExpCeSharedPoolData *p)
{free(p->rows);p->rows=NULL;p->n=0;}
/* v00.13.387: a country whose own TEAM file has no free ordinal (ITALY: 256) hosts the raw keys of
 * its TEST pool clubs in the world's off-file pool of that country (ITALY_POOL.json = file 194,
 * 42 teams: ordinals >= 42 are free). The key keeps the same shape as for a second file
 * (slot = 256 + ordinal); only ordinals AFTER the pool file's own teams are accepted. */
static inline int ExpCeSharedPool_OffFile(uint32_t country,uint32_t file,uint32_t ord)
{
    int32_t n=0,i;
    const TeamPool *tp=World_TeamPools(&n);
    for(i=0;i<n && tp;++i)
        if((uint32_t)tp[i].country==country && (uint32_t)tp[i].file==file)return ord>=(uint32_t)tp[i].count;
    return 0;
}
static inline int ExpCeSharedPool_Number(const char *j,int n,const char *path,
    uint32_t max,uint32_t *out)
{
    double v=0;
    if(mjson_get_number(j,n,path,&v)<=0 || v<0 || v>(double)max ||
       v!=(double)(uint32_t)v)return 0;
    *out=(uint32_t)v;return 1;
}
/* Converted TEAM rosters retain all original players by slot and UUID.
 * Runtime does not infer a person from a display name. */
static inline int ExpCeSharedPool_Bound(const char *j,int n)
{
    const char *p=NULL;int len=0;
    return mjson_find(j,n,"$.roster.nativeBinding",&p,&len)==MJSON_TOK_OBJECT;
}
/* Optional exact source records replace selected copies of the one TEST_ZERO
 * template. Absent array retains the existing all-TEST behaviour. */
static inline int ExpCeSharedPool_ReadReal(const char *j,int n,ExpCeSharedPoolRow *x)
{
    const char *arr=NULL;
    int alen=0,off=0,ko,kl,vo,vl,vt;
    int bound=ExpCeSharedPool_Bound(j,n);
    int tok=mjson_find(j,n,"$.roster.real_players",&arr,&alen);
    if(tok==MJSON_TOK_INVALID)return !bound;
    if(tok!=MJSON_TOK_ARRAY)return 0;
    while((off=mjson_next(arr,alen,off,&ko,&kl,&vo,&vl,&vt))>0) {
        uint32_t slot;
        char hex[SQX_MATCH_HEX_LEN+1]={0};
        PlayerFile p;
        if(vt!=MJSON_TOK_OBJECT ||
           !ExpCeSharedPool_Number(arr+vo,vl,"$.slot",15u,&slot) ||
           (x->real_mask&(1u<<slot)) ||
           mjson_get_string(arr+vo,vl,"$.record",hex,sizeof hex)!=(int)SQX_MATCH_HEX_LEN ||
           !SqxMatch_Decode(hex,strlen(hex),&p) ||
           (!bound && strcmp((const char *)p.playerName,"TEST")==0) ||
           (uint8_t)p.nationality>=224u ||   /* national table: 0..223 */
           (uint8_t)p.shirtNumber<1u || (uint8_t)p.shirtNumber>99u)
            return 0;
        if(slot==0u && (p.positionAndFace&PF_POSITION_MASK)!=0u)return 0;
        for(unsigned k=0;k<16u;++k)if(x->real_mask&(1u<<k)) {
            if((!bound && SqxMatch_SameName(&x->real_players[k],&p)) ||
               x->real_players[k].shirtNumber==p.shirtNumber)return 0;
        }
        x->real_players[slot]=p;
        x->real_mask|=(uint16_t)(1u<<slot);
    }
    return off==0 && (!bound || x->real_mask==UINT16_MAX);
}
/* Optional places 17..30: one packed PlayerFile per string, read by squad_extras. */
static inline int ExpCeSharedPool_ReadExtra(const char *j,int n,ExpCeSharedPoolRow *x)
{
    const char *arr=NULL;
    int alen=0,off=0,ko,kl,vo,vl,vt;
    int tok=mjson_find(j,n,"$.roster.extra_players",&arr,&alen);
    if(tok==MJSON_TOK_INVALID)return 1;
    if(tok!=MJSON_TOK_ARRAY)return 0;
    while((off=mjson_next(arr,alen,off,&ko,&kl,&vo,&vl,&vt))>0) {
        PlayerFile p;
        if(vt!=MJSON_TOK_STRING || x->n_extra>=14u || vl!=(int)SQX_MATCH_HEX_LEN+2 ||
           !SqxMatch_Decode(arr+vo+1,SQX_MATCH_HEX_LEN,&p) ||
           (uint8_t)p.nationality>=224u)return 0;
        x->extra[x->n_extra++]=p;
    }
    return off==0;
}
/* For converted clubs the complete bound base/EXTRA is mandatory, including
 * all original placeholders. Keep legacy partial TEST_ZERO parsing unchanged. */
static inline int ExpCeSharedPool_CheckBound(const char *j,int n,const ExpCeSharedPoolRow *x)
{
    const char *arr=NULL,*at=NULL;int alen=0,len=0,off=0,ko,kl,vo,vl,vt;
    uint32_t seen=0u,total=16u+x->n_extra;
    char uuid[128],ids[30][128];
    int tok=mjson_find(j,n,"$.roster.nativeBinding",&at,&len),nu;
    if(tok==MJSON_TOK_INVALID)return 1;
    if(tok!=MJSON_TOK_OBJECT || x->real_mask!=UINT16_MAX ||
       (nu=mjson_get_string(j,n,"$.roster.nativeBinding.clubUuid",uuid,sizeof uuid))<=0 || (size_t)nu!=strlen(uuid) ||
       mjson_find(j,n,"$.roster.nativeBinding.players",&arr,&alen)!=MJSON_TOK_ARRAY)return 0;
    while((off=mjson_next(arr,alen,off,&ko,&kl,&vo,&vl,&vt))>0) {
        uint32_t slot;
        if(vt!=MJSON_TOK_OBJECT || !ExpCeSharedPool_Number(arr+vo,vl,"$.slot",total-1u,&slot) ||
           (seen&(1u<<slot)) || (nu=mjson_get_string(arr+vo,vl,"$.metadata.uuid",uuid,sizeof uuid))<=0 ||
           (size_t)nu!=strlen(uuid))return 0;
        /* Identical display names are legal for distinct native slots/UUIDs.
         * Never accept a duplicate identity, even with a different shirt. */
        for(unsigned k=0;k<total;++k)
            if((seen&(1u<<k)) && !strcmp(ids[k],uuid))return 0;
        strcpy(ids[slot],uuid);
        seen|=1u<<slot;
    }
    if(off || seen!=((1u<<total)-1u))return 0;
    for(unsigned i=16u;i<total;++i) {
        const PlayerFile *a=&x->extra[i-16u];
        if((uint8_t)a->shirtNumber<1u || (uint8_t)a->shirtNumber>99u)return 0;
        for(unsigned k=0;k<i;++k) {
            const PlayerFile *b=k<16u?&x->real_players[k]:&x->extra[k-16u];
            if(a->shirtNumber==b->shirtNumber)return 0;
        }
    }
    return 1;
}
/* Optional real coach and kits of a pool club; absent keeps the template. */
static inline int ExpCeSharedPool_ReadLook(const char *j,int n,ExpCeSharedPoolRow *x)
{
    const char *at=NULL;
    int len=0;
    if(mjson_find(j,n,"$.roster.coach",&at,&len)!=MJSON_TOK_INVALID) {
        int nc=mjson_get_string(j,n,"$.roster.coach",x->coach,sizeof x->coach);
        if(nc<=0 || (size_t)nc!=strlen(x->coach) || nc>(ExpCeSharedPool_Bound(j,n)?23:22))return 0;
    }
    if(mjson_find(j,n,"$.roster.kit",&at,&len)==MJSON_TOK_INVALID)return 1;
    for(unsigned k=0;k<2u;++k)for(unsigned i=0;i<5u;++i) {
        char q[40];
        uint32_t v;
        snprintf(q,sizeof q,"$.roster.kit[%u][%u]",k,i);
        if(!ExpCeSharedPool_Number(j,n,q,i?10u:3u,&v))return 0;
        x->kit[k][i]=(uint8_t)v;
    }
    x->has_kit=1;
    return 1;
}
static inline int ExpCeSharedPool_Load(ExpCeSharedPoolData *out)
{
    extern uint16_t _teamsCountryNumbers[256];
    char path[1024],*bytes=NULL;
    FILE *f;
    const char *arr=NULL;
    long size=0;
    int alen=0,off=0,ko,kl,vo,vl,vt,ok=0;
    uint32_t schema=0,cap=0,i;
    ExpCeSharedPoolData p={0};
    char world[16],model[32],player[32];
    if(!out)return 0;
    memset(out,0,sizeof *out);
    f=fopen(swos_data_path("data_json/worlds/2627/competitions/bottom_pools.json",
        path,(uint32_t)sizeof path),"rb");
    if(!f)return 1; /* optional, no pool in worlds without a definition */
    if(fseek(f,0,SEEK_END)!=0 || (size=ftell(f))<=0 || size>INT_MAX ||
       fseek(f,0,SEEK_SET)!=0)goto done;
    bytes=(char *)malloc((size_t)size+1u);
    if(!bytes || fread(bytes,1,(size_t)size,f)!=(size_t)size)goto done;
    bytes[size]=0;
    if(!ExpCeSharedPool_Number(bytes,(int)size,"$.schema",1u,&schema) || schema!=1u ||
       mjson_get_string(bytes,(int)size,"$.world",world,sizeof world)<=0 ||
       strcmp(world,"2627") ||
       mjson_get_string(bytes,(int)size,"$.roster_template.id",model,sizeof model)<=0 ||
       strcmp(model,"TEST_ZERO") ||
       mjson_get_string(bytes,(int)size,"$.roster_template.player.name",player,sizeof player)<=0 ||
       strcmp(player,"TEST") ||
       mjson_find(bytes,(int)size,"$.clubs",&arr,&alen)!=MJSON_TOK_ARRAY)
        goto done;
    {uint32_t z;char q[64];
     if(!ExpCeSharedPool_Number(bytes,(int)size,"$.roster_template.player.price",0u,&z))goto done;
     for(i=0;i<7u;++i){snprintf(q,sizeof q,"$.roster_template.player.skills[%u]",(unsigned)i);
         if(!ExpCeSharedPool_Number(bytes,(int)size,q,0u,&z))goto done;}
     for(i=0;i<4u;++i){snprintf(q,sizeof q,"$.roster_template.player.stats[%u]",(unsigned)i);
         if(!ExpCeSharedPool_Number(bytes,(int)size,q,0u,&z))goto done;}}
    while((off=mjson_next(arr,alen,off,&ko,&kl,&vo,&vl,&vt))>0) {
        const char *j=arr+vo,*flag=NULL;
        int flen=0;
        uint32_t id,file,ord,country,division,slots;
        char key[32],expect[32],roster[32];
        ExpCeSharedPoolRow x={0};
        if(vt!=MJSON_TOK_OBJECT ||
           !ExpCeSharedPool_Number(j,vl,"$.pool_id",GLOBAL_TEAM_NUMBERS,&id) ||
           !ExpCeSharedPool_Number(j,vl,"$.country",254u,&country) ||
           !ExpCeSharedPool_Number(j,vl,"$.proposed_native_file",254u,&file) ||
           !ExpCeSharedPool_Number(j,vl,"$.proposed_native_ordinal",255u,&ord) ||
           !ExpCeSharedPool_Number(j,vl,"$.home_pyramid_division",15u,&division) ||
           !ExpCeSharedPool_Number(j,vl,"$.roster.base_slots",16u,&slots) || slots!=16u ||
           mjson_get_string(j,vl,"$.roster.template",roster,sizeof roster)<=0 ||
           strcmp(roster,"TEST_ZERO") ||
           mjson_get_string(j,vl,"$.native_name",x.name,sizeof x.name)<=0 ||
           strlen(x.name)>17u ||
           mjson_get_string(j,vl,"$.key",key,sizeof key)<=0 ||
           mjson_find(j,vl,"$.administrative_test",&flag,&flen)==MJSON_TOK_INVALID ||
           !((flen==5 && !memcmp(flag,"false",5u)) || (flen==4 && !memcmp(flag,"true",4u))) ||
           (file>=80u && file<=85u))goto done;
        x.raw=(uint16_t)((file<<8)|ord);
        {uint16_t slot;
         if(ExpCeSharedPool_OffFile(country,file,ord))slot=(uint16_t)(256u+ord);   /* off-file pool of the country */
         else {
            if(World_FileCountry((uint8_t)file)!=country)goto done;
            slot=World_Slot((uint8_t)file,(uint8_t)ord);
            if(World_SlotTeam((uint8_t)country,slot)!=x.raw)goto done;
         }
         x.key=(country<<16)|(slot+1u);
         snprintf(expect,sizeof expect,"%u:%u",(unsigned)country,(unsigned)slot+1u);}
        if(strcmp(key,expect) ||
           !ExpCePool_GlobalSlot(EXP_CE_POOL_SAVED_CAPACITY,World_NativeEnd(),id,&x.global))
            goto done;
        x.id=id;x.country=(uint8_t)country;x.division=(uint8_t)division;x.admin=0u; /* legacy true read but never activated */
        if(!ExpCeSharedPool_ReadReal(j,vl,&x) || !ExpCeSharedPool_ReadLook(j,vl,&x) ||
           !ExpCeSharedPool_ReadExtra(j,vl,&x) || !ExpCeSharedPool_CheckBound(j,vl,&x))goto done;
        for(i=0;i<p.n;++i)
            if(p.rows[i].id==id || p.rows[i].raw==x.raw || p.rows[i].key==x.key)goto done;
        if(p.n==cap) {
            uint32_t next=cap?cap*2u:16u;
            ExpCeSharedPoolRow *q=(ExpCeSharedPoolRow *)realloc(p.rows,(size_t)next*sizeof *q);
            if(!q)goto done;
            p.rows=q;cap=next;
        }
        p.rows[p.n++]=x;
    }
    if(off<0)goto done;
    ok=1;*out=p;
done:
    if(!ok)ExpCeSharedPool_Free(&p);
    free(bytes);fclose(f);return ok;
}
/* A pyramid marked "native_pool" lists pool clubs that are ordinary team records (the shared pool has a
 * limited number of places): its "pool_keys" are appended, in that order, to keys[0..*n). 0 = malformed. */
static inline int ExpCeSharedPool_NativeKeys(uint32_t country,uint32_t comp_id,uint32_t division,
                                             uint32_t *keys,uint32_t *n,uint32_t cap)
{
    char path[1024],*bytes=NULL;
    FILE *f=fopen(swos_data_path("data_json/worlds/2627/competitions/bottom_pools.json",
        path,(uint32_t)sizeof path),"rb");
    const char *arr=NULL;
    long size=0;
    int alen=0,off=0,ko,kl,vo,vl,vt,ok=0;
    if(!f)return 1;
    if(fseek(f,0,SEEK_END)!=0 || (size=ftell(f))<=0 || size>INT_MAX || fseek(f,0,SEEK_SET)!=0)goto done;
    bytes=(char *)malloc((size_t)size+1u);
    if(!bytes || fread(bytes,1,(size_t)size,f)!=(size_t)size)goto done;
    bytes[size]=0;
    ok=1;
    if(mjson_find(bytes,(int)size,"$.countries",&arr,&alen)!=MJSON_TOK_ARRAY)goto done;
    while(ok && (off=mjson_next(arr,alen,off,&ko,&kl,&vo,&vl,&vt))>0) {
        const char *py=NULL;
        int plen=0,po=0,pk,pkl,pv,pvl,pt;
        double c=-1;
        if(mjson_get_number(arr+vo,vl,"$.country",&c)<=0 || c!=(double)country ||
           mjson_find(arr+vo,vl,"$.pyramids",&py,&plen)!=MJSON_TOK_ARRAY)continue;
        while(ok && (po=mjson_next(py,plen,po,&pk,&pkl,&pv,&pvl,&pt))>0) {
            const char *row=py+pv,*list=NULL;
            int llen=0,lo=0,lk,lkl,lv,lvl,lt,flag=0;
            double ci=-1,dv=-1;
            if(mjson_get_bool(row,pvl,"$.native_pool",&flag)<=0 || !flag ||
               mjson_get_number(row,pvl,"$.comp_id",&ci)<=0 || ci!=(double)comp_id ||
               mjson_get_number(row,pvl,"$.division",&dv)<=0 || dv!=(double)division)continue;
            if(mjson_find(row,pvl,"$.pool_keys",&list,&llen)!=MJSON_TOK_ARRAY){ok=0;break;}
            while((lo=mjson_next(list,llen,lo,&lk,&lkl,&lv,&lvl,&lt))>0) {
                char text[16];
                unsigned kc=0,slot=0;
                uint32_t key,i;
                if(lt!=MJSON_TOK_STRING || lvl<3 || lvl-2>=(int)sizeof text){ok=0;break;}
                memcpy(text,list+lv+1,(size_t)lvl-2u);text[lvl-2]=0;
                if(sscanf(text,"%u:%u",&kc,&slot)!=2 || kc!=country || !slot || slot>65535u){ok=0;break;}
                key=(kc<<16)|slot;
                for(i=0u;i<*n && keys[i]!=key;++i){}
                if(i<*n)continue;
                if(*n>=cap){ok=0;break;}
                keys[(*n)++]=key;
            }
        }
    }
done:
    free(bytes);fclose(f);return ok;
}
static inline const ExpCeSharedPoolRow *ExpCeSharedPool_Find(const ExpCeSharedPoolData *p,
    uint16_t raw)
{
    uint32_t i;
    for(i=0;i<p->n;++i)if(p->rows[i].raw==raw)return &p->rows[i];
    return NULL;
}
/* Existing rosters remain untouched; reserve globals must map to the
 * exact stable raw key. No regeneration of a saved roster. */
static inline int ExpCeSharedPool_SavedRosterOK(const ExpCeSharedPoolData *p,
    const TeamFileEx *t)
{
    extern uint16_t _teamsCountryNumbers[256];
    uint16_t raw=(uint16_t)(((uint16_t)t->team.countryNumber<<8)|t->team.teamOrdinal);
    const ExpCeSharedPoolRow *x=ExpCeSharedPool_Find(p,raw);
    uint32_t g=(uint16_t)t->team.globalTeamNumber;
    /* The 69 added national teams occupy a separate, immutable range
     * above the original 2560-entry table. The pool reservation predicate
     * predates that extension and must not classify them as pool clubs.
     * Validate both raw national identity AND its exact registered global;
     * do not admit arbitrary records above the old table ceiling. */
    if(ExpandedNational_IsModernFile(t->team.countryNumber)){
        const ExpandedNationalRow *national=ExpandedNational_ByRaw(raw);
        if(!national || x)return 0;
        if(national->added_global!=UINT16_MAX)
            return g==national->added_global;
        /* Original national records keep their previous native-range check. */
    }
    if(x)return g==x->global;
    return !ExpCePool_IsReservedGlobal(World_NativeEnd(),g);
}
static inline void ExpCeSharedPool_Materialize(const ExpCeSharedPoolRow *x,TeamFileEx *t)
{
    ExpCeTestZero_Materialize(x->raw,x->global,x->name,t);
    if(x->coach[0])memcpy(t->team.coachName,x->coach,strlen(x->coach)); /* 23 bytes max, as TEAM */
    if(x->has_kit) {
        t->team.prShirtType=x->kit[0][0];t->team.prStripesColor=x->kit[0][1];
        t->team.prBasicColor=x->kit[0][2];t->team.prShortsColor=x->kit[0][3];
        t->team.prSocksColor=x->kit[0][4];
        t->team.secShirtType=x->kit[1][0];t->team.secStripesColor=x->kit[1][1];
        t->team.secBasicColor=x->kit[1][2];t->team.secShortsColor=x->kit[1][3];
        t->team.secSocksColor=x->kit[1][4];
    }
    if(!x->real_mask)return;
    uint8_t shirts[100]={0};
    for(unsigned i=0;i<16u;++i)if(x->real_mask&(1u<<i)) {
        t->players[i]=x->real_players[i];
        shirts[(uint8_t)t->players[i].shirtNumber]=1u;
    }
    /* Only TEST shirt numbers may change. Real source bytes remain exact. */
    for(unsigned i=0;i<16u;++i)if(!(x->real_mask&(1u<<i))) {
        unsigned shirt=1;
        while(shirt<100u && shirts[shirt])++shirt;
        if(shirt<100u) {
            t->players[i].shirtNumber=(int8_t)shirt;
            shirts[shirt]=1u;
        }
    }
}
#endif
