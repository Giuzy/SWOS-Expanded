/* v00.13.360 shared player identity club/national: see header. */
#include "expanded_player_identity.h"
#include "expanded_recent_set.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct PidRow { uint32_t pid,comp; uint8_t kind; uint32_t apps,goals; } PidRow;
typedef struct PidState {
    ExpPidPerson *p; uint32_t n,cap;
    PidRow *rows; uint32_t nrows,caprows;
    uint32_t *rh; uint32_t rhcap;          /* row hash: index+1, 0 empty */
    uint32_t *fh; uint32_t fhcap;          /* fingerprint hash over persons: index+1 */
    uint8_t ready;
} PidState;
static PidState s;
/* journal of the latest events (undo, idempotence); not persisted: a played
 * fixture never runs again after CONTINUE */
#define PID_JOURNAL 4096u
/* v00.13.376 ring journal + O(1) applied-event set (no memmove when full) */
#define PID_JCAP (PID_JOURNAL*4u)
static struct { uint64_t ev; uint32_t row; uint32_t apps,goals; uint8_t created; } s_j[PID_JCAP];
static uint32_t s_jn,s_jhead;
static RecentSet s_done;

static void natkey_free(void);
void ExpPid_Reset(void)
{
    natkey_free();
    free(s.p);free(s.rows);free(s.rh);free(s.fh);
    memset(&s,0,sizeof s);s_jn=0u;s_jhead=0u;rs_reset(&s_done);
}
uint32_t ExpPid_Count(void){return s.n;}
int ExpPid_Ready(void){return s.ready;}
static uint64_t fnv(const void *d,size_t n,uint64_t h)
{const uint8_t *b=(const uint8_t *)d;size_t i;for(i=0;i<n;++i){h^=b[i];h*=UINT64_C(1099511628211);}return h;}
static uint64_t fp_hash(const char *name,int8_t nat)
{
    char nb[EXP_PID_NAME];
    memset(nb,0,sizeof nb);
    strncpy(nb,name,EXP_PID_NAME-1u);
    return fnv(&nat,1u,fnv(nb,sizeof nb,UINT64_C(14695981039346656037)));
}
static int fp_eq(const ExpPidPerson *x,const char *name,int8_t nat)
{return x->nationality==nat && strncmp(x->name,name,EXP_PID_NAME-1u)==0;}
static void fh_rebuild(void)
{
    uint32_t cap=64u,i;
    while(cap<s.n*2u+2u)cap*=2u;
    free(s.fh);s.fh=(uint32_t *)calloc(cap,sizeof *s.fh);s.fhcap=s.fh?cap:0u;
    if(!s.fh)return;
    for(i=0;i<s.n;++i) {
        uint32_t h=(uint32_t)fp_hash(s.p[i].name,s.p[i].nationality)&(cap-1u);
        while(s.fh[h])h=(h+1u)&(cap-1u);
        s.fh[h]=i+1u;
    }
}
/* first person with this fingerprint (index), -1 none; *count = how many */
static int fh_find(const char *name,int8_t nat,uint32_t *count)
{
    uint32_t h,c=0u;int first=-1;
    if(count)*count=0u;
    if(!s.fhcap)return -1;
    h=(uint32_t)fp_hash(name,nat)&(s.fhcap-1u);
    while(s.fh[h]) {
        const uint32_t i=s.fh[h]-1u;
        if(fp_eq(&s.p[i],name,nat)){if(first<0 || i<(uint32_t)first)first=(int)i;++c;}
        h=(h+1u)&(s.fhcap-1u);
    }
    if(count)*count=c;
    return first;
}
void ExpPid_BuildBegin(void){ExpPid_Reset();}
int ExpPid_AddNational(uint16_t team,uint8_t idx,const char *name,int8_t nationality)
{
    ExpPidPerson *x;
    if(!name || !name[0] || (uint8_t)name[0]==0xFFu)return 0;
    if(s.n==s.cap) {
        const uint32_t nc=s.cap?s.cap*2u:1024u;
        ExpPidPerson *np=(ExpPidPerson *)realloc(s.p,nc*sizeof *np);
        if(!np)return 0;
        s.p=np;s.cap=nc;
    }
    x=&s.p[s.n];memset(x,0,sizeof *x);
    x->pid=s.n+1u;x->nat_team=team;x->nat_idx=idx;x->nationality=nationality;
    x->club_team=0xFFFFu;x->club_idx=0xFFu;
    strncpy(x->name,name,EXP_PID_NAME-1u);
    ++s.n;
    return 1;
}
void ExpPid_AddClub(uint16_t team,uint8_t idx,const char *name,int8_t nationality)
{
    uint32_t h;
    if(!s.fh)fh_rebuild();
    if(!name || !name[0] || (uint8_t)name[0]==0xFFu || !s.fhcap)return;
    /* One probe sequence: the former preliminary fh_find traversed the
     * same cluster before this loop. Each matching person still sees
     * exactly one candidate, in the same order. */
    h=(uint32_t)fp_hash(name,nationality)&(s.fhcap-1u);
    while(s.fh[h]) {
        ExpPidPerson *x=&s.p[s.fh[h]-1u];
        if(fp_eq(x,name,nationality)) {
            if(x->candidates<255u)++x->candidates;
            if(x->candidates==1u){x->club_team=team;x->club_idx=idx;}
        }
        h=(h+1u)&(s.fhcap-1u);
    }
}
void ExpPid_BuildEnd(void)
{
    uint32_t i,linked=0u,only=0u,verify=0u;
    if(!s.fh)fh_rebuild();
    for(i=0;i<s.n;++i) {
        ExpPidPerson *x=&s.p[i];
        uint32_t same=0u;
        (void)fh_find(x->name,x->nationality,&same);
        if(same>1u || x->candidates>1u) {   /* homonyms: never linked */
            x->status=EXP_PID_TO_VERIFY;x->club_team=0xFFFFu;x->club_idx=0xFFu;++verify;
            fprintf(stderr,"[player-identity] TO_VERIFY pid=%lu national=%04x/%u name=%.22s club_candidates=%u same_in_national=%lu\n",
                    (unsigned long)x->pid,(unsigned)x->nat_team,(unsigned)x->nat_idx,x->name,
                    (unsigned)x->candidates,(unsigned long)same);
        } else if(x->candidates==1u){x->status=EXP_PID_LINKED;++linked;}
        else {x->status=EXP_PID_NATIONAL_ONLY;++only;}
    }
    s.ready=1u;
    fprintf(stderr,"[player-identity] BUILT persons=%lu linked=%lu national_only=%lu to_verify=%lu\n",
            (unsigned long)s.n,(unsigned long)linked,(unsigned long)only,(unsigned long)verify);
}
const ExpPidPerson *ExpPid_At(uint32_t i){return i<s.n?&s.p[i]:NULL;}
const ExpPidPerson *ExpPid_Get(uint32_t pid){return pid && pid<=s.n?&s.p[pid-1u]:NULL;}
/* v00.13.376 (team, index) -> person: sorted key array, binary search,
 * rebuilt after a reset/decode or when the person count changes */
static uint32_t s_natkey_n;
static uint64_t *s_nk;   /* (team<<8|idx)<<32 | person index */
static int nk_cmp(const void *a,const void *b)
{const uint64_t x=*(const uint64_t *)a,y=*(const uint64_t *)b;return x<y?-1:x>y?1:0;}
static void natkey_build(void)
{
    uint32_t i;
    free(s_nk);s_nk=NULL;s_natkey_n=0u;
    if(!s.n || !(s_nk=(uint64_t *)malloc((size_t)s.n*sizeof *s_nk)))return;
    for(i=0;i<s.n;++i)s_nk[i]=((uint64_t)(((uint32_t)s.p[i].nat_team<<8)|s.p[i].nat_idx)<<32)|i;
    qsort(s_nk,s.n,sizeof *s_nk,nk_cmp);
    s_natkey_n=s.n;
}
uint32_t ExpPid_ForNational(uint16_t team,uint8_t idx)
{
    const uint64_t k=(uint64_t)(((uint32_t)team<<8)|idx)<<32;
    uint32_t lo=0u,hi,i;
    if(s_natkey_n!=s.n)natkey_build();
    if(s_nk && s_natkey_n==s.n) {
        hi=s.n;
        while(lo<hi){const uint32_t mid=lo+(hi-lo)/2u;if((s_nk[mid]&UINT64_C(0xFFFFFFFF00000000))<k)lo=mid+1u;else hi=mid;}
        return lo<s.n && (s_nk[lo]&UINT64_C(0xFFFFFFFF00000000))==k?s.p[(uint32_t)s_nk[lo]].pid:0u;
    }
    for(i=0;i<s.n;++i)if(s.p[i].nat_team==team && s.p[i].nat_idx==idx)return s.p[i].pid;
    return 0u;
}
uint32_t ExpPid_ForClub(uint16_t team,uint8_t idx,const char *name,int8_t nationality)
{
    uint32_t c=0u;
    int i;
    if(!name)return 0u;
    i=fh_find(name,nationality,&c);
    if(i<0 || c!=1u || s.p[i].status!=EXP_PID_LINKED)return 0u;
    s.p[i].club_team=team;s.p[i].club_idx=idx;     /* follows transfers and loans */
    return s.p[i].pid;
}
void ExpPid_SetClubLocation(uint32_t pid,uint16_t team,uint8_t idx)
{
    if(pid && pid<=s.n){s.p[pid-1u].club_team=team;s.p[pid-1u].club_idx=idx;}
}
static void natkey_free(void){free(s_nk);s_nk=NULL;s_natkey_n=0u;}
uint32_t ExpPid_CountStatus(uint8_t st)
{uint32_t i,c=0u;for(i=0;i<s.n;++i)if(s.p[i].status==st)++c;return c;}
/* ---- statistics ---- */
static uint32_t row_h(uint32_t pid,uint32_t comp,uint8_t kind)
{uint32_t v[3]={pid,comp,kind};return (uint32_t)fnv(v,sizeof v,UINT64_C(14695981039346656037));}
static int rh_rebuild(uint32_t want)
{
    uint32_t cap=256u,i;
    while(cap<want*2u+2u)cap*=2u;
    free(s.rh);s.rh=(uint32_t *)calloc(cap,sizeof *s.rh);
    if(!s.rh){s.rhcap=0u;return 0;}
    s.rhcap=cap;
    for(i=0;i<s.nrows;++i) {
        uint32_t h=row_h(s.rows[i].pid,s.rows[i].comp,s.rows[i].kind)&(cap-1u);
        while(s.rh[h])h=(h+1u)&(cap-1u);
        s.rh[h]=i+1u;
    }
    return 1;
}
static int row_find(uint32_t pid,uint32_t comp,uint8_t kind,int create,int *created)
{
    uint32_t h;
    if(created)*created=0;
    if(!s.rhcap && !rh_rebuild(s.nrows))return -1;
    h=row_h(pid,comp,kind)&(s.rhcap-1u);
    while(s.rh[h]) {
        const PidRow *r=&s.rows[s.rh[h]-1u];
        if(r->pid==pid && r->comp==comp && r->kind==kind)return (int)(s.rh[h]-1u);
        h=(h+1u)&(s.rhcap-1u);
    }
    if(!create)return -1;
    if(s.nrows==s.caprows) {
        const uint32_t nc=s.caprows?s.caprows*2u:1024u;
        PidRow *nr=(PidRow *)realloc(s.rows,nc*sizeof *nr);
        if(!nr)return -1;
        s.rows=nr;s.caprows=nc;
    }
    if((s.nrows+1u)*2u+2u>s.rhcap) {
        memset(&s.rows[s.nrows],0,sizeof s.rows[0]);
        s.rows[s.nrows].pid=pid;s.rows[s.nrows].comp=comp;s.rows[s.nrows].kind=kind;
        ++s.nrows;
        if(!rh_rebuild(s.nrows)){--s.nrows;return -1;}
        if(created)*created=1;
        return (int)(s.nrows-1u);
    }
    memset(&s.rows[s.nrows],0,sizeof s.rows[0]);
    s.rows[s.nrows].pid=pid;s.rows[s.nrows].comp=comp;s.rows[s.nrows].kind=kind;
    s.rh[h]=s.nrows+1u;
    if(created)*created=1;
    return (int)s.nrows++;
}
static int done(uint64_t ev){return rs_has(&s_done,ev,0u,0u);}
int ExpPid_RecordMatch(uint64_t ev,uint32_t comp,uint32_t n,const uint32_t *pids,
                       const uint8_t *kind,const uint8_t *apps,const uint8_t *goals)
{
    uint32_t i,any=0u;
    if(!pids || !kind || done(ev))return 0;
    for(i=0;i<n;++i) {
        int created=0,r;
        if(!pids[i] || pids[i]>s.n || (!(apps && apps[i]) && !(goals && goals[i])))continue;
        r=row_find(pids[i],comp,kind[i],1,&created);
        if(r<0)return 0;
        s.rows[r].apps+=apps?apps[i]:0u;s.rows[r].goals+=goals?goals[i]:0u;
        s_j[s_jhead].ev=ev;s_j[s_jhead].row=(uint32_t)r;s_j[s_jhead].apps=apps?apps[i]:0u;
        s_j[s_jhead].goals=goals?goals[i]:0u;s_j[s_jhead].created=(uint8_t)created;
        s_jhead=(s_jhead+1u)%PID_JCAP;
        if(s_jn<PID_JCAP)++s_jn;
        ++any;
    }
    rs_add(&s_done,ev,0u,0u);
    return any?1:0;
}
void ExpPid_UndoEvent(uint64_t ev)
{
    uint32_t i;
    int drop=0;
    while(s_jn && s_j[(s_jhead+PID_JCAP-1u)%PID_JCAP].ev==ev) {
        uint32_t r;
        s_jhead=(s_jhead+PID_JCAP-1u)%PID_JCAP;--s_jn;
        r=s_j[s_jhead].row;
        s.rows[r].apps-=s_j[s_jhead].apps;s.rows[r].goals-=s_j[s_jhead].goals;
        if(s_j[s_jhead].created && r+1u==s.nrows && !s.rows[r].apps && !s.rows[r].goals){--s.nrows;drop=1;}
    }
    if(drop)(void)rh_rebuild(s.nrows);
    (void)i;
    rs_remove_event(&s_done,ev);
}
void ExpPid_Stats(uint32_t pid,uint32_t comp,uint8_t kind,uint32_t *apps,uint32_t *goals)
{
    uint32_t i,a=0u,g=0u;
    for(i=0;i<s.nrows;++i) {
        const PidRow *r=&s.rows[i];
        if(r->pid!=pid || (comp && r->comp!=comp) || (kind!=EXP_PID_KIND_ANY && r->kind!=kind))continue;
        a+=r->apps;g+=r->goals;
    }
    if(apps)*apps=a;
    if(goals)*goals=g;
}
/* ---- persistence "PI01;np;nr;" persons "pid,team,idx,status,cand,nat,cteam,cidx,namehex;" rows "pid,comp,kind,apps,goals;" ---- */
char *ExpPid_Encode(void)
{
    const size_t cap=32u+(size_t)s.n*96u+(size_t)s.nrows*56u;
    char *t=(char *)malloc(cap);
    size_t o;
    uint32_t i,k;
    if(!t)return NULL;
    o=(size_t)snprintf(t,cap,"PI01;%lu;%lu;",(unsigned long)s.n,(unsigned long)s.nrows);
    for(i=0;i<s.n && o<cap;++i) {
        const ExpPidPerson *x=&s.p[i];
        o+=(size_t)snprintf(t+o,cap-o,"%lu,%u,%u,%u,%u,%d,%u,%u,",(unsigned long)x->pid,(unsigned)x->nat_team,
            (unsigned)x->nat_idx,(unsigned)x->status,(unsigned)x->candidates,(int)x->nationality,
            (unsigned)x->club_team,(unsigned)x->club_idx);
        for(k=0;k<EXP_PID_NAME-1u && o+3u<cap;++k)o+=(size_t)snprintf(t+o,cap-o,"%02x",(unsigned)(uint8_t)x->name[k]);
        if(o+1u<cap)t[o++]=';';
    }
    for(i=0;i<s.nrows && o<cap;++i)
        o+=(size_t)snprintf(t+o,cap-o,"%lu,%lu,%u,%lu,%lu;",(unsigned long)s.rows[i].pid,(unsigned long)s.rows[i].comp,
                            (unsigned)s.rows[i].kind,(unsigned long)s.rows[i].apps,(unsigned long)s.rows[i].goals);
    if(o>=cap){free(t);return NULL;}
    t[o]=0;
    return t;
}
static int parse(const char *t,PidState *out)
{
    unsigned long np=0,nr=0,i;
    const char *p;
    memset(out,0,sizeof *out);
    if(!t || strncmp(t,"PI01;",5) || sscanf(t+5,"%lu;%lu;",&np,&nr)!=2 || np>200000ul || nr>5000000ul)return 0;
    p=strchr(t+5,';');if(!p)return 0;p=strchr(p+1,';');if(!p)return 0;++p;
    if(np && !(out->p=(ExpPidPerson *)calloc(np,sizeof *out->p)))return 0;
    if(nr && !(out->rows=(PidRow *)calloc(nr,sizeof *out->rows))){free(out->p);out->p=NULL;return 0;}
    out->cap=(uint32_t)np;out->caprows=(uint32_t)nr;
    for(i=0;i<np;++i) {
        unsigned long pid;unsigned tm,ix,st,cd,ct,ci;int nat;int used=0;unsigned k;
        ExpPidPerson *x=&out->p[i];
        if(sscanf(p,"%lu,%u,%u,%u,%u,%d,%u,%u,%n",&pid,&tm,&ix,&st,&cd,&nat,&ct,&ci,&used)!=8 || !used ||
           pid!=i+1ul || tm>65535u || ix>255u || st<1u || st>3u || cd>255u || nat<-128 || nat>127 || ct>65535u || ci>255u)goto bad;
        p+=used;
        x->pid=(uint32_t)pid;x->nat_team=(uint16_t)tm;x->nat_idx=(uint8_t)ix;x->status=(uint8_t)st;
        x->candidates=(uint8_t)cd;x->nationality=(int8_t)nat;x->club_team=(uint16_t)ct;x->club_idx=(uint8_t)ci;
        for(k=0;k<EXP_PID_NAME-1u;++k){unsigned b;if(sscanf(p,"%2x",&b)!=1)goto bad;x->name[k]=(char)b;p+=2;}
        if(*p!=';')goto bad;
        ++p;
    }
    for(i=0;i<nr;++i) {
        unsigned long pid,comp,a,g;unsigned kd;int used=0;
        if(sscanf(p,"%lu,%lu,%u,%lu,%lu;%n",&pid,&comp,&kd,&a,&g,&used)!=5 || !used || !pid || pid>np || kd>1u)goto bad;
        out->rows[i].pid=(uint32_t)pid;out->rows[i].comp=(uint32_t)comp;out->rows[i].kind=(uint8_t)kd;
        out->rows[i].apps=(uint32_t)a;out->rows[i].goals=(uint32_t)g;
        p+=used;
    }
    if(*p)goto bad;
    out->n=(uint32_t)np;out->nrows=(uint32_t)nr;
    return 1;
bad:
    free(out->p);free(out->rows);memset(out,0,sizeof *out);
    return 0;
}
int ExpPid_Validate(const char *t){PidState x;int ok=parse(t,&x);free(x.p);free(x.rows);return ok;}
int ExpPid_Decode(const char *t)
{
    PidState x;
    if(!parse(t,&x))return 0;
    ExpPid_Reset();
    s=x;
    fh_rebuild();(void)rh_rebuild(s.nrows);
    s.ready=1u;
    return 1;
}
