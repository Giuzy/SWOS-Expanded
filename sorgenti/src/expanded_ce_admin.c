#include "expanded_ce_admin.h"
#include "mjson.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The old administrative TEST result policy was retired by the owner on
 * 08/12/2026. Only coverage metadata for REAL clubs survives. Keep the
 * legacy entry points as inert ABI/API compatibility; they cannot create a
 * score or classify a club as administrative, even with old JSON/pool flags. */
typedef struct AdminState {
    uint32_t *real;
    uint32_t nreal;
    uint16_t world;
    uint8_t loaded;
} AdminState;
static AdminState s_admin;

void ExpCeAdmin_Reset(void)
{
    free(s_admin.real);
    memset(&s_admin,0,sizeof s_admin);
}
void ExpCeAdmin_SnapshotWrite(ExpCeSnapBuf *b)
{
    ExpCeSnap_PutU16(b,s_admin.world);
    ExpCeSnap_PutU8(b,s_admin.loaded);
    ExpCeSnap_PutU32(b,s_admin.nreal);
    if(s_admin.nreal)ExpCeSnap_Put(b,s_admin.real,(size_t)s_admin.nreal*sizeof *s_admin.real);
}
int ExpCeAdmin_SnapshotRead(ExpCeSnapRd *r)
{
    uint16_t world=0u;uint8_t loaded=0u;uint32_t n=0u;
    uint32_t *real=NULL;
    if(!ExpCeSnap_GetU16(r,&world) || !ExpCeSnap_GetU8(r,&loaded) || !ExpCeSnap_GetU32(r,&n) ||
       n>1000000u)return 0;
    if(n) {
        real=(uint32_t *)malloc((size_t)n*sizeof *real);
        if(!real)return 0;
        if(!ExpCeSnap_Get(r,real,(size_t)n*sizeof *real)){free(real);return 0;}
    }
    ExpCeAdmin_Reset();
    s_admin.real=real;s_admin.nreal=n;s_admin.world=world;s_admin.loaded=loaded;
    return 1;
}
static int cmp_u32(const void *a,const void *b)
{
    const uint32_t x=*(const uint32_t *)a,y=*(const uint32_t *)b;
    return x<y?-1:x>y?1:0;
}
static int read_key(const char *arr,int vo,int vl,int vt,uint32_t *out)
{
    unsigned c=0,o=0;
    int consumed=0;
    char t[24];
    if(vt!=MJSON_TOK_STRING || vl<5 || vl>=(int)sizeof t+2)return 0;
    memcpy(t,arr+vo+1,(size_t)vl-2u);t[vl-2]=0;
    if(sscanf(t,"%u:%u%n",&c,&o,&consumed)!=2 || t[consumed] ||
       c>255u || !o || o>65535u)return 0;
    *out=((uint32_t)c<<16)|o;
    return 1;
}
int ExpCeAdmin_LoadJson(const char *json,int len,uint16_t world)
{
    const char *arr=NULL;
    int alen=0,off=0,ko,kl,vo,vl,vt,tok;
    double schema=0;
    AdminState n;
    uint32_t i,key;
    memset(&n,0,sizeof n);
    n.world=world;
    if(!json || len<=0 || mjson_get_number(json,len,"$.schema",&schema)<=0 ||
       schema!=1 || mjson_find(json,len,"$.clubs",&arr,&alen)!=MJSON_TOK_ARRAY)
        return -1;
    /* Read old configurations without honoring the obsolete list or policy.
     * Legacy administrative keys never become real catalogue identities by
     * virtue of this file. Validate their representation, then discard. */
    while((off=mjson_next(arr,alen,off,&ko,&kl,&vo,&vl,&vt))>0)
        if(!read_key(arr,vo,vl,vt,&key))goto bad;
    if(off<0)goto bad;
    tok=mjson_find(json,len,"$.real_clubs_with_test_players",&arr,&alen);
    if(tok!=MJSON_TOK_INVALID) {
        if(tok!=MJSON_TOK_ARRAY)goto bad;
        off=0;
        while((off=mjson_next(arr,alen,off,&ko,&kl,&vo,&vl,&vt))>0) {
            uint32_t *g;
            if(!read_key(arr,vo,vl,vt,&key))goto bad;
            g=(uint32_t *)realloc(n.real,(size_t)(n.nreal+1u)*sizeof *g);
            if(!g)goto bad;
            n.real=g;n.real[n.nreal++]=key;
        }
        if(off<0)goto bad;
        if(n.nreal)qsort(n.real,n.nreal,sizeof *n.real,cmp_u32);
        for(i=1u;i<n.nreal;++i)if(n.real[i]==n.real[i-1u])goto bad;
    }
    n.loaded=1u;
    ExpCeAdmin_Reset();
    s_admin=n;
    return 0; /* no administrative clubs in the current policy */
bad:
    free(n.real);
    return -1;
}
uint32_t ExpCeAdmin_Count(void){return 0u;}
int ExpCeAdmin_IsRealWithTestPlayers(ExpandedClubKey club)
{
    uint32_t lo=0u,hi=s_admin.nreal;
    if(!s_admin.loaded || club.world!=s_admin.world)return 0;
    while(lo<hi) {
        const uint32_t mid=lo+(hi-lo)/2u;
        if(s_admin.real[mid]<club.stable_club)lo=mid+1u;
        else hi=mid;
    }
    return lo<s_admin.nreal && s_admin.real[lo]==club.stable_club;
}
void ExpCeAdmin_PoolTestSet(uint16_t world,const uint32_t *keys,uint32_t n)
{ (void)world;(void)keys;(void)n; }
int ExpCeAdmin_IsTest(ExpandedClubKey club)
{ (void)club;return 0; }
int ExpCeAdmin_IsListedTest(ExpandedClubKey club)
{ (void)club;return 0; }
int ExpCeAdmin_Decide(const ExpandedUniversalFixture *f,ExpandedFixtureScore *score,
                      const char **reason)
{
    (void)f;(void)score;(void)reason;
    return 0; /* never modifies the caller's score or reason */
}
