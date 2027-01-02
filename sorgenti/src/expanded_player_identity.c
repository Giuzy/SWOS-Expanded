#include "expanded_cpu_training.h"
/* v00.13.360 shared player identity club/national: see header. */
#include "expanded_player_identity.h"
#include "expanded_recent_set.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Legacy PI01 rows have no verified edition. Never assign them to one. */
#define PID_LEGACY_WORLD UINT16_MAX
/* Structural bound: open-addressed uint32 index tables need >=2*n+2 slots. */
#define PID_INDEX_MAX (UINT32_MAX/4u-1u)
typedef struct PidRow {
    uint32_t pid,comp; uint8_t kind; uint32_t apps,goals;
    int32_t start_day; uint16_t sequence,world;
} PidRow;
typedef struct PidState {
    ExpPidPerson *p; uint32_t n,cap;
    PidRow *rows; uint32_t nrows,caprows;
    uint32_t *rh; uint32_t rhcap;          /* row hash: index+1, 0 empty */
    uint32_t *fh; uint32_t fhcap;          /* fingerprint hash over persons: index+1 */
    uint8_t ready;
} PidState;
static PidState s;
static uint8_t *s_cmorale,*s_cstam;
typedef struct { uint64_t skill, role; } TrainingProgress;
static TrainingProgress *s_training;
static int32_t *s_clast;
static uint32_t s_ccap;
static int32_t s_cond_recover_day=INT32_MIN;
static int s_trainAfterMatch;
static ExpandedCpuTraining s_cpuTraining[UINT16_MAX+1u];
static int s_cpuFacilitiesSeeded;

int ExpPid_CpuFacilitiesNeedSeed(void)
{
    if(s_cpuFacilitiesSeeded)return 0;
    s_cpuFacilitiesSeeded=1;
    return 1;
}

unsigned ExpPid_CpuFacilityLevel(uint16_t club,unsigned facility)
{
    const ExpandedCpuTraining *c=&s_cpuTraining[club];
    /* Every facility starts at the same provisional band. Fitness has its
     * own persisted level because the training model already consumes it. */
    return Expanded_FacilityLevel(facility==4 ? c->fitness : c->training);
}

struct ExpandedCpuTraining *ExpPid_CpuTraining(uint16_t club)
{
    return &s_cpuTraining[club];
}
static int32_t s_trainingDay=-1;
static unsigned s_trainingDaily, s_trainingWeekly;
static uint32_t s_restUsed;

void ExpPid_TrainingUsage(int32_t day,unsigned *daily,unsigned *weekly,uint32_t *rest)
{
    *daily=day==s_trainingDay ? s_trainingDaily : 0;
    *weekly=s_trainingDay>=0 && day/7==s_trainingDay/7 ? s_trainingWeekly : 0;
    *rest=day==s_trainingDay ? s_restUsed : 0;
}
void ExpPid_RecordTraining(int32_t day,unsigned cost,uint32_t rest)
{
    ExpPid_TrainingUsage(day,&s_trainingDaily,&s_trainingWeekly,&s_restUsed);
    s_trainingDay=day;
    s_trainingDaily+=cost;
    s_trainingWeekly+=cost;
    s_restUsed|=rest;
}

int ExpPid_TrainAfterMatch(void) { return s_trainAfterMatch; }
void ExpPid_ToggleTrainAfterMatch(void) { s_trainAfterMatch=!s_trainAfterMatch; }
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
    s_trainAfterMatch=0;
    s_cpuFacilitiesSeeded=0;
    memset(s_cpuTraining,0,sizeof s_cpuTraining);
    s_trainingDay=-1;
    s_trainingDaily=s_trainingWeekly=s_restUsed=0;
    free(s.p);free(s.rows);free(s.rh);free(s.fh);free(s_cmorale);free(s_cstam);free(s_clast);free(s_training);s_training=NULL;s_cmorale=s_cstam=NULL;s_clast=NULL;s_ccap=0u;s_cond_recover_day=INT32_MIN;
    memset(&s,0,sizeof s);s_jn=0u;s_jhead=0u;rs_reset(&s_done);
}
uint32_t ExpPid_Count(void){return s.n;}
int ExpPid_HasData(void){return s.n!=0u || s.nrows!=0u;}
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
    uint32_t *next=(uint32_t *)calloc(cap,sizeof *next);
    if(!next)return;
    free(s.fh);s.fh=next;s.fhcap=cap;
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
        if(s.p[i].status!=EXP_PID_CLUB_ONLY && fp_eq(&s.p[i],name,nat)){if(first<0 || i<(uint32_t)first)first=(int)i;++c;}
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
uint32_t ExpPid_ForClubScorer(uint16_t team,uint8_t idx,const char *name,int8_t nationality)
{
    uint32_t h;
    ExpPidPerson *x;
    if(!s.ready || team==UINT16_MAX || idx>=32u || !name || !name[0] ||
       (uint8_t)name[0]==0xffu)return 0u;
    if(!s.fhcap)fh_rebuild();
    if(!s.fhcap)return 0u;
    h=(uint32_t)fp_hash(name,nationality)&(s.fhcap-1u);
    while(s.fh[h]) {
        x=&s.p[s.fh[h]-1u];
        if(x->status==EXP_PID_CLUB_ONLY && x->club_team==team && x->club_idx==idx &&
           fp_eq(x,name,nationality))return x->pid;
        h=(h+1u)&(s.fhcap-1u);
    }
    /* OG file location + fingerprint, never a speculative cross-club merge. */
    if(s.n>=PID_INDEX_MAX)return 0u;
    if(s.n==s.cap) {
        const uint32_t nc=s.cap?s.cap*2u:1024u;
        ExpPidPerson *np;
        if(nc<=s.cap)return 0u;
        np=(ExpPidPerson *)realloc(s.p,(size_t)nc*sizeof *np);
        if(!np)return 0u;
        s.p=np;s.cap=nc;
    }
    x=&s.p[s.n];memset(x,0,sizeof *x);
    x->pid=s.n+1u;x->nat_team=UINT16_MAX;x->nat_idx=UINT8_MAX;
    x->status=EXP_PID_CLUB_ONLY;x->nationality=nationality;
    x->club_team=team;x->club_idx=idx;
    strncpy(x->name,name,EXP_PID_NAME-1u);
    ++s.n;
    if(s.n*2u+2u>s.fhcap) {
        fh_rebuild();
        if(s.n*2u+2u>s.fhcap){--s.n;return 0u;}
    } else s.fh[h]=s.n;
    return s.n;
}
void ExpPid_SetClubLocation(uint32_t pid,uint16_t team,uint8_t idx)
{
    if(pid && pid<=s.n){s.p[pid-1u].club_team=team;s.p[pid-1u].club_idx=idx;}
}
static void natkey_free(void){free(s_nk);s_nk=NULL;s_natkey_n=0u;}
void ExpPid_DetachNational(uint32_t pid)
{
    if (!pid || pid > s.n || s.p[pid - 1].status != EXP_PID_LINKED)
        return;

    ExpPidPerson *person = &s.p[pid - 1];
    person->nat_team = UINT16_MAX;
    person->nat_idx = UINT8_MAX;
    person->status = EXP_PID_CLUB_ONLY;
    person->candidates = 0;
    natkey_free();
}

uint32_t ExpPid_CountStatus(uint8_t st)
{uint32_t i,c=0u;for(i=0;i<s.n;++i)if(s.p[i].status==st)++c;return c;}
/* ---- statistics ---- */
static uint32_t row_h(const PidRow *r)
{
    uint32_t v[5]={r->pid,r->comp,r->kind,(uint32_t)r->start_day,
                   ((uint32_t)r->world<<16)|r->sequence};
    return (uint32_t)fnv(v,sizeof v,UINT64_C(14695981039346656037));
}
static int row_equal(const PidRow *a,const PidRow *b)
{
    return a->pid==b->pid && a->comp==b->comp && a->kind==b->kind &&
           a->start_day==b->start_day && a->sequence==b->sequence && a->world==b->world;
}
static int rh_rebuild(uint32_t want)
{
    uint32_t cap=256u,i;
    while(cap<want*2u+2u)cap*=2u;
    free(s.rh);s.rh=(uint32_t *)calloc(cap,sizeof *s.rh);
    if(!s.rh){s.rhcap=0u;return 0;}
    s.rhcap=cap;
    for(i=0;i<s.nrows;++i) {
        uint32_t h=row_h(&s.rows[i])&(cap-1u);
        while(s.rh[h])h=(h+1u)&(cap-1u);
        s.rh[h]=i+1u;
    }
    return 1;
}
static int row_find(const PidRow *key,int create,int *created)
{
    uint32_t h;
    if(created)*created=0;
    if(!s.rhcap && !rh_rebuild(s.nrows))return -1;
    h=row_h(key)&(s.rhcap-1u);
    while(s.rh[h]) {
        const PidRow *r=&s.rows[s.rh[h]-1u];
        if(row_equal(r,key))return (int)(s.rh[h]-1u);
        h=(h+1u)&(s.rhcap-1u);
    }
    if(!create || s.nrows>=PID_INDEX_MAX)return -1;
    if(s.nrows==s.caprows) {
        const uint32_t nc=s.caprows?s.caprows*2u:1024u;
        PidRow *nr=(PidRow *)realloc(s.rows,nc*sizeof *nr);
        if(!nr)return -1;
        s.rows=nr;s.caprows=nc;
    }
    if((s.nrows+1u)*2u+2u>s.rhcap) {
        s.rows[s.nrows]=*key;
        ++s.nrows;
        if(!rh_rebuild(s.nrows)){--s.nrows;return -1;}
        if(created)*created=1;
        return (int)(s.nrows-1u);
    }
    s.rows[s.nrows]=*key;
    s.rh[h]=s.nrows+1u;
    if(created)*created=1;
    return (int)s.nrows++;
}
static int done(uint64_t ev){return rs_has(&s_done,ev,0u,0u);}
static int record_match(uint64_t ev,uint32_t comp,uint16_t world,int32_t start_day,
                        uint16_t sequence,uint32_t n,const uint32_t *pids,
                        const uint8_t *kind,const uint8_t *apps,const uint8_t *goals,int complete)
{
    uint32_t i,any=0u;
    const uint32_t marker=complete?1u:0u;
    if((n && (!pids || !kind)) || n>PID_JCAP-marker || done(ev))return 0;
    for(i=0;i<n+marker;++i) {
        int created=0,r;
        const int coverage=i==n;
        PidRow key={0};
        const uint32_t a=coverage?1u:(apps?apps[i]:0u),g=coverage?0u:(goals?goals[i]:0u);
        if(!coverage && (!pids[i] || pids[i]>s.n || (!a && !g))) {
            if(complete && g){ExpPid_UndoEvent(ev);return 0;}
            continue;
        }
        if(!coverage && kind[i]>EXP_PID_KIND_NATIONAL){ExpPid_UndoEvent(ev);return 0;}
        /* PID zero is edition witness coverage, never an actual player. */
        key.pid=coverage?0u:pids[i];key.comp=comp;key.kind=coverage?0u:kind[i];key.world=world;
        key.start_day=start_day;key.sequence=sequence;
        r=row_find(&key,1,&created);
        if(r<0){ExpPid_UndoEvent(ev);return 0;}
        if(UINT32_MAX-s.rows[r].apps<a || UINT32_MAX-s.rows[r].goals<g){
            ExpPid_UndoEvent(ev);return 0;
        }
        s.rows[r].apps+=a;s.rows[r].goals+=g;
        s_j[s_jhead].ev=ev;s_j[s_jhead].row=(uint32_t)r;s_j[s_jhead].apps=a;
        s_j[s_jhead].goals=g;s_j[s_jhead].created=(uint8_t)created;
        s_jhead=(s_jhead+1u)%PID_JCAP;
        if(s_jn<PID_JCAP)++s_jn;
        ++any;
    }
    rs_add(&s_done,ev,0u,0u);
    return any?1:0;
}
int ExpPid_RecordMatch(uint64_t ev,uint32_t comp,uint32_t n,const uint32_t *pids,
                       const uint8_t *kind,const uint8_t *apps,const uint8_t *goals)
{
    return record_match(ev,comp,PID_LEGACY_WORLD,0,0u,n,pids,kind,apps,goals,0);
}
int ExpPid_RecordEditionMatch(uint64_t ev,ExpandedEditionKey edition,uint32_t n,
                              const uint32_t *pids,const uint8_t *kind,
                              const uint8_t *apps,const uint8_t *goals)
{
    return ExpPid_RecordEditionWitness(ev,edition,n,pids,kind,apps,goals,0);
}
int ExpPid_RecordEditionWitness(uint64_t ev,ExpandedEditionKey edition,uint32_t n,
                                const uint32_t *pids,const uint8_t *kind,
                                const uint8_t *apps,const uint8_t *goals,int complete)
{
    if(edition.competition.world>=WORLD_COUNT || !edition.competition.stable_competition)return 0;
    return record_match(ev,edition.competition.stable_competition,edition.competition.world,
                        edition.start_day,edition.sequence,n,pids,kind,apps,goals,complete);
}
uint32_t ExpPid_EditionCoverage(ExpandedEditionKey edition)
{
    PidRow key={0};int r;
    if(edition.competition.world>=WORLD_COUNT || !edition.competition.stable_competition)return 0u;
    key.comp=edition.competition.stable_competition;key.world=edition.competition.world;
    key.start_day=edition.start_day;key.sequence=edition.sequence;
    r=row_find(&key,0,NULL);
    return r<0?0u:s.rows[r].apps;
}
void ExpPid_PruneEdition(ExpandedEditionKey edition)
{
    uint32_t i,n=0u;
    if(edition.competition.world>=WORLD_COUNT || !edition.competition.stable_competition)return;
    for(i=0;i<s.nrows;++i) {
        const PidRow *r=&s.rows[i];
        if(r->world==edition.competition.world && r->comp==edition.competition.stable_competition &&
           r->start_day==edition.start_day && r->sequence==edition.sequence)continue;
        s.rows[n++]=*r;
    }
    if(n==s.nrows)return;
    s.nrows=n;
    /* CE archive follows completion, outside the durable undo window. */
    s_jn=s_jhead=0u;
    (void)rh_rebuild(s.nrows);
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
/* Only rows from this exact edition; unknown PI01 history is excluded.
 * Return 1 when a recorded row exists, 0 otherwise (not a coverage proof). */
int ExpPid_EditionStats(uint32_t pid,ExpandedEditionKey edition,uint8_t kind,
                       uint32_t *apps,uint32_t *goals)
{
    PidRow key={0};uint32_t a=0u,g=0u;int found=0;
    if(edition.competition.world<WORLD_COUNT && edition.competition.stable_competition) {
        key.pid=pid;key.comp=edition.competition.stable_competition;
        key.world=edition.competition.world;key.start_day=edition.start_day;key.sequence=edition.sequence;
        for(uint8_t k=0;k<=EXP_PID_KIND_NATIONAL;++k) {
            int r;
            if(kind!=EXP_PID_KIND_ANY && kind!=k)continue;
            key.kind=k;r=row_find(&key,0,NULL);
            if(r>=0){a+=s.rows[r].apps;g+=s.rows[r].goals;found=1;}
        }
    }
    if(apps)*apps=a;
    if(goals)*goals=g;
    return found;
}
/* Original OG highest-scorer ordering: descending goals, then surname. */
static const char *pid_surname(uint32_t pid)
{
    const char *name=s.p[pid-1u].name,*last=strrchr(name,' ');
    return last?last+1:name;
}
static int pid_scorer_before(const PidRow *r,const ExpPidScorer *other)
{
    int cmp;
    if(r->goals!=other->goals)return r->goals>other->goals;
    cmp=strcmp(pid_surname(r->pid),pid_surname(other->pid));
    return cmp<0 || (!cmp && r->pid<other->pid);
}
uint32_t ExpPid_EditionTopScorers(ExpandedEditionKey edition,uint8_t kind,
                                ExpPidScorer *out,uint32_t cap)
{
    uint32_t n=0u,i,j;
    if(!out || !cap || kind>EXP_PID_KIND_NATIONAL ||
       edition.competition.world>=WORLD_COUNT || !edition.competition.stable_competition)return 0u;
    /* Aggregate rows only; OG surname ties, no byte truncation. */
    for(i=0u;i<s.nrows;++i) {
        const PidRow *r=&s.rows[i];
        if(!r->goals || !r->pid || r->pid>s.n || r->kind!=kind ||
           r->comp!=edition.competition.stable_competition ||
           r->world!=edition.competition.world || r->start_day!=edition.start_day ||
           r->sequence!=edition.sequence)continue;
        for(j=0u;j<n;++j)
            if(pid_scorer_before(r,&out[j]))break;
        if(j>=cap)continue;
        if(n<cap)++n;
        if(j+1u<n)memmove(out+j+1u,out+j,(size_t)(n-j-1u)*sizeof *out);
        out[j]=(ExpPidScorer){r->pid,r->goals};
    }
    return n;
}
/* PI01: legacy rows. PI02: same persons, rows with full edition identity
 * appended as world,start_day,sequence. No per-fixture record is serialized. */
char *ExpPid_Encode(void)
{
    size_t cap;
#if SIZE_MAX <= UINT32_MAX
    if((size_t)s.n>(SIZE_MAX-32u)/96u)return NULL;
#endif
    cap=32u+(size_t)s.n*96u;
    if((size_t)s.nrows>(SIZE_MAX-cap)/88u)return NULL;
    cap+=(size_t)s.nrows*88u;
    char *t=(char *)malloc(cap);
    size_t o;
    uint32_t i,k;int v2=0;
    if(!t)return NULL;
    for(i=0;i<s.nrows;++i)if(s.rows[i].world!=PID_LEGACY_WORLD){v2=1;break;}
    for(i=0;!v2 && i<s.n;++i)if(s.p[i].status==EXP_PID_CLUB_ONLY)v2=1;
    o=(size_t)snprintf(t,cap,v2?"PI02;%lu;%lu;":"PI01;%lu;%lu;",(unsigned long)s.n,(unsigned long)s.nrows);
    for(i=0;i<s.n && o<cap;++i) {
        const ExpPidPerson *x=&s.p[i];
        o+=(size_t)snprintf(t+o,cap-o,"%lu,%u,%u,%u,%u,%d,%u,%u,",(unsigned long)x->pid,(unsigned)x->nat_team,
            (unsigned)x->nat_idx,(unsigned)x->status,(unsigned)x->candidates,(int)x->nationality,
            (unsigned)x->club_team,(unsigned)x->club_idx);
        for(k=0;k<EXP_PID_NAME-1u && o+3u<cap;++k)o+=(size_t)snprintf(t+o,cap-o,"%02x",(unsigned)(uint8_t)x->name[k]);
        if(o+1u<cap)t[o++]=';';
    }
    for(i=0;i<s.nrows && o<cap;++i) {
        const PidRow *r=&s.rows[i];
        if(v2)o+=(size_t)snprintf(t+o,cap-o,"%lu,%lu,%u,%lu,%lu,%u,%ld,%u;",
            (unsigned long)r->pid,(unsigned long)r->comp,(unsigned)r->kind,
            (unsigned long)r->apps,(unsigned long)r->goals,(unsigned)r->world,
            (long)r->start_day,(unsigned)r->sequence);
        else o+=(size_t)snprintf(t+o,cap-o,"%lu,%lu,%u,%lu,%lu;",
            (unsigned long)r->pid,(unsigned long)r->comp,(unsigned)r->kind,
            (unsigned long)r->apps,(unsigned long)r->goals);
    }
    if(o>=cap){free(t);return NULL;}
    t[o]=0;
    return t;
}
static int parse(const char *t,PidState *out)
{
    unsigned long np=0,nr=0,i;
    const char *p;int v2;
    memset(out,0,sizeof *out);
    if(!t || (strncmp(t,"PI01;",5) && strncmp(t,"PI02;",5)) ||
       sscanf(t+5,"%lu;%lu;",&np,&nr)!=2 ||
       np>PID_INDEX_MAX || nr>PID_INDEX_MAX)return 0;
    /* Validate counts against actual serialized bytes and allocation size,
     * rather than an arbitrary 200k-person/5M-row ceiling. */
    const size_t bytes=strlen(t);
    if(np>bytes/60u || nr>bytes/10u)return 0;
#if SIZE_MAX <= UINT32_MAX
    if(np>SIZE_MAX/sizeof *out->p || nr>SIZE_MAX/sizeof *out->rows)return 0;
#endif
    v2=!strncmp(t,"PI02;",5);
    p=strchr(t+5,';');if(!p)return 0;p=strchr(p+1,';');if(!p)return 0;++p;
    if(np && !(out->p=(ExpPidPerson *)calloc(np,sizeof *out->p)))return 0;
    if(nr && !(out->rows=(PidRow *)calloc(nr,sizeof *out->rows))){free(out->p);out->p=NULL;return 0;}
    out->cap=(uint32_t)np;out->caprows=(uint32_t)nr;
    for(i=0;i<np;++i) {
        unsigned long pid;unsigned tm,ix,st,cd,ct,ci;int nat;int used=0;unsigned k;
        ExpPidPerson *x=&out->p[i];
        if(sscanf(p,"%lu,%u,%u,%u,%u,%d,%u,%u,%n",&pid,&tm,&ix,&st,&cd,&nat,&ct,&ci,&used)!=8 || !used ||
           pid!=i+1ul || tm>65535u || ix>255u || st<1u || st>EXP_PID_CLUB_ONLY || (st==EXP_PID_CLUB_ONLY && (!v2 || tm!=UINT16_MAX || ix!=UINT8_MAX || (ct==UINT16_MAX ? ci!=UINT8_MAX : ci>=32u) || cd)) || cd>255u || nat<-128 || nat>127 || ct>65535u || ci>255u)goto bad;
        p+=used;
        x->pid=(uint32_t)pid;x->nat_team=(uint16_t)tm;x->nat_idx=(uint8_t)ix;x->status=(uint8_t)st;
        x->candidates=(uint8_t)cd;x->nationality=(int8_t)nat;x->club_team=(uint16_t)ct;x->club_idx=(uint8_t)ci;
        for(k=0;k<EXP_PID_NAME-1u;++k){unsigned b;if(sscanf(p,"%2x",&b)!=1)goto bad;x->name[k]=(char)b;p+=2;}
        if(*p!=';')goto bad;
        ++p;
    }
    for(i=0;i<nr;++i) {
        unsigned long pid,comp,a,g;unsigned kd,w=PID_LEGACY_WORLD,q=0u;long day=0;int used=0;
        if(v2) {
            if(sscanf(p,"%lu,%lu,%u,%lu,%lu,%u,%ld,%u;%n",&pid,&comp,&kd,&a,&g,&w,&day,&q,&used)!=8)goto bad;
        } else if(sscanf(p,"%lu,%lu,%u,%lu,%lu;%n",&pid,&comp,&kd,&a,&g,&used)!=5)goto bad;
        if(!used || pid>np || (!pid && (!v2 || w==PID_LEGACY_WORLD || kd || !a || g)) || kd>1u || comp>UINT32_MAX || a>UINT32_MAX || g>UINT32_MAX ||
           q>UINT16_MAX || day<INT32_MIN || day>INT32_MAX ||
           (w==PID_LEGACY_WORLD?(day!=0 || q!=0u):(w>=WORLD_COUNT || !comp)))goto bad;
        out->rows[i].pid=(uint32_t)pid;out->rows[i].comp=(uint32_t)comp;out->rows[i].kind=(uint8_t)kd;
        out->rows[i].apps=(uint32_t)a;out->rows[i].goals=(uint32_t)g;
        out->rows[i].world=(uint16_t)w;out->rows[i].start_day=(int32_t)day;out->rows[i].sequence=(uint16_t)q;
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

/* ---- dynamic condition sidecar: compact dense arrays indexed by pid-1 ---- */
static void cond_ensure(void)
{
    uint8_t *m,*st;int32_t *ld;uint32_t i;
    TrainingProgress *tp;
    if(s_ccap>=s.n)return;
    m=(uint8_t *)realloc(s_cmorale,s.n);
    st=(uint8_t *)realloc(s_cstam,s.n);
    ld=(int32_t *)realloc(s_clast,(size_t)s.n*sizeof *ld);
    tp=realloc(s_training,(size_t)s.n*sizeof *tp);
    if(tp)s_training=tp;
    if(!m || !st || !ld || !tp){ if(m)s_cmorale=m; if(st)s_cstam=st; if(ld)s_clast=ld; return; }
    s_cmorale=m;s_cstam=st;s_clast=ld;
    if(s_ccap<s.n){
        memset(s_training+s_ccap,0,(s.n-s_ccap)*sizeof *s_training);
        memset(s_cmorale+s_ccap,65,s.n-s_ccap);
        memset(s_cstam+s_ccap,65,s.n-s_ccap);
        for(i=s_ccap;i<s.n;++i)s_clast[i]=INT32_MIN;
    }
    s_ccap=s.n;
}
uint8_t ExpPid_GetMorale(uint32_t pid){cond_ensure();return (pid&&pid<=s_ccap)?s_cmorale[pid-1u]:65u;}
uint8_t ExpPid_GetStamina(uint32_t pid){cond_ensure();return (pid&&pid<=s_ccap)?s_cstam[pid-1u]:65u;}
int32_t ExpPid_GetLastDay(uint32_t pid){cond_ensure();return (pid&&pid<=s_ccap)?s_clast[pid-1u]:INT32_MIN;}
void ExpPid_SetCondition(uint32_t pid,uint8_t morale,uint8_t stamina)
{
    cond_ensure();
    if(!pid||pid>s_ccap)return;
    if(morale>100u)morale=100u;
    if(stamina>100u)stamina=100u;
    s_cmorale[pid-1u]=morale;s_cstam[pid-1u]=stamina;
}
void ExpPid_SetConditionDay(uint32_t pid,uint8_t morale,uint8_t stamina,int32_t day)
{
    cond_ensure();
    if(!pid||pid>s_ccap)return;
    if(morale>100u)morale=100u;
    if(stamina>100u)stamina=100u;
    s_cmorale[pid-1u]=morale;s_cstam[pid-1u]=stamina;s_clast[pid-1u]=day;
}
/* CPU/placeholder training calendar between matches:
 * rest day +1 stamina, normal training 0, heavy training -1.
 * Weekly cycle after a match: rest, normal, heavy, rest, normal, rest. */
static int cond_day_delta(int32_t offset)
{
    if(offset<=0)return 0;
    switch((offset-1)%7) {
    case 0:case 3:case 5:case 6:return 1; /* rest */
    case 2:return -1;                     /* heavy training */
    default:return 0;                     /* normal training */
    }
}
void ExpPid_ConditionDailyRecover(int32_t today,uint16_t club,unsigned fitness)
{
    uint32_t i;
    if(!s.n)return;
    cond_ensure();
    if(s_cond_recover_day==INT32_MIN){s_cond_recover_day=today;return;}
    if(today<=s_cond_recover_day)return;
    {
        int32_t d;
        for(i=0;i<s.n;++i) {
            int32_t ld=s_clast[i];
            if(ld==INT32_MIN)continue;
            { int v=(int)s_cstam[i];
              for(d=s_cond_recover_day+1;d<=today;++d) {
                  if(d>ld)v+=cond_day_delta(d-ld)+(s.p[i].club_team==club ? (int)fitness : 0);
              }
              if(v<1)v=1;
              if(v>100)v=100;
              s_cstam[i]=(uint8_t)v;
            }
        }
    }
    s_cond_recover_day=today;
}
uint32_t ExpPid_ConditionPerson(uint16_t team,uint8_t idx,const char *name,int8_t nat)
{
    uint32_t pid=ExpPid_ForClub(team,idx,name,nat);
    if(pid || !name || !s.fhcap)return pid;
    uint32_t h=(uint32_t)fp_hash(name,nat)&(s.fhcap-1u);
    while(s.fh[h]) {
        const ExpPidPerson *p=&s.p[s.fh[h]-1u];
        if(p->status==EXP_PID_CLUB_ONLY && p->club_team==team && p->club_idx==idx &&
           fp_eq(p,name,nat))return p->pid;
        h=(h+1u)&(s.fhcap-1u);
    }
    /* Not every club player appears in a national squad: give that exact club
     * slot its own stable condition record, so CPU clubs evolve too. Never do
     * this for national-team records, which synchronize from the club person. */
    if(((team>>8)>=80u) && ((team>>8)<=85u))return 0u;
    return ExpPid_ForClubScorer(team,idx,name,nat);
}
uint8_t ExpPid_TrainingValue(uint32_t pid,int role,unsigned index)
{
    if(!pid || pid>s_ccap || index>=8)return 0;
    const TrainingProgress *p=&s_training[pid-1];
    return (uint8_t)((role?p->role:p->skill)>>(8*index));
}
void ExpPid_SetTrainingValue(uint32_t pid,int role,unsigned index,uint8_t value)
{
    cond_ensure();
    if(!pid || pid>s_ccap || index>=8)return;
    uint64_t *field=role?&s_training[pid-1].role:&s_training[pid-1].skill;
    *field=(*field&~(UINT64_C(255)<<(8*index)))|((uint64_t)value<<(8*index));
}
int ExpPid_ConditionForSlot(uint16_t team,uint8_t idx,const char *name,int8_t nat,
                            uint8_t *morale,uint8_t *stamina)
{
    uint32_t pid=ExpPid_ConditionPerson(team,idx,name,nat);
    if(!pid)return 0;
    if(morale)*morale=ExpPid_GetMorale(pid);
    if(stamina)*stamina=ExpPid_GetStamina(pid);
    return 1;
}
char *ExpPid_ConditionEncode(void)
{
    cond_ensure();
    if(s_ccap<s.n)return NULL;
    size_t cap=128u+(size_t)s.n*72u;
    unsigned clubs=0;
    for(unsigned id=0;id<=UINT16_MAX;++id)clubs+=s_cpuTraining[id].active!=0;
    cap+=(size_t)clubs*112u;
    char *t=(char *)malloc(cap);
    size_t o=0;uint32_t i,n=0u;
    if(!t)return NULL;
    for(i=0;i<s.n;++i)if(s_cmorale[i]!=65u || s_cstam[i]!=65u || s_clast[i]!=INT32_MIN || s_training[i].skill || s_training[i].role)++n;
    o=(size_t)snprintf(t,cap,"PC01;%lu,%d,%ld,%u,%u,%lu;",(unsigned long)n,
        s_trainAfterMatch,(long)s_trainingDay,s_trainingDaily,s_trainingWeekly,(unsigned long)s_restUsed);
    for(i=0;i<s.n && o<cap;++i)if(s_cmorale[i]!=65u || s_cstam[i]!=65u || s_clast[i]!=INT32_MIN || s_training[i].skill || s_training[i].role)
        o+=(size_t)snprintf(t+o,cap-o,"%lu,%u,%u,%ld,%llx,%llx;",(unsigned long)(i+1u),
            (unsigned)s_cmorale[i],(unsigned)s_cstam[i],(long)s_clast[i],(unsigned long long)s_training[i].skill,
            (unsigned long long)s_training[i].role);
    if(clubs && o<cap) {
        o+=(size_t)snprintf(t+o,cap-o,"CT01;%u;",clubs);
        for(unsigned id=0;id<=UINT16_MAX && o<cap;++id) {
            const ExpandedCpuTraining *c=&s_cpuTraining[id];
            if(!c->active)continue;
            o+=(size_t)snprintf(t+o,cap-o,"%u,%ld,%ld,%ld,%d,%d,%d,%u,%u,%u;",id,
                (long)c->day,(long)c->lastMatch,(long)c->lastSession,
                (int)(c->form*100+0.5f),(int)(c->morale*100+0.5f),(int)(c->fatigue*100+0.5f),
                c->slots,c->training,c->fitness);
        }
    }
    if(o>=cap){free(t);return NULL;}
    return t;
}

static int cpuTrainingDecode(const char *p,int apply)
{
    unsigned count=0;
    int header=0;
    if(!*p)return 1;
    if(sscanf(p,"CT01;%u;%n",&count,&header)!=1 || !header || count>UINT16_MAX+1u)
        return 0;
    p+=header;
    unsigned previous=0;
    for(unsigned i=0;i<count;++i) {
        unsigned id,slots,training,fitness;
        long day,match,session;
        int form,morale,fatigue,used=0;
        if(sscanf(p,"%u,%ld,%ld,%ld,%d,%d,%d,%u,%u,%u;%n",&id,&day,&match,&session,
            &form,&morale,&fatigue,&slots,&training,&fitness,&used)!=10 || !used ||
            id>UINT16_MAX || (i && id<=previous) || day<0 || day>INT32_MAX ||
            match< -10 || match>day || session< -10 || session>day ||
            form<0 || form>10000 || morale<0 || morale>10000 || fatigue<0 || fatigue>10000 ||
            slots>8 || training<1 || training>5 || fitness<1 || fitness>5)return 0;
        if(apply)s_cpuTraining[id]=(ExpandedCpuTraining){form/100.0f,morale/100.0f,
            fatigue/100.0f,(int32_t)day,(int32_t)match,(int32_t)session,
            (uint8_t)slots,(uint8_t)training,(uint8_t)fitness,1};
        previous=id;
        p+=used;
    }
    return *p==0;
}
int ExpPid_ConditionValidate(const char *t)
{
    unsigned long n=0,i;const char *p;
    if(!t || strncmp(t,"PC01;",5) || sscanf(t+5,"%lu;",&n)!=1 || n>2000000ul)return 0;
    p=strchr(t+5,';');if(!p)return 0;++p;
    for(i=0;i<n;++i){unsigned long pid;unsigned m,st;long ld;unsigned long long skill=0,role=0;int used=0;
        if(sscanf(p,"%lu,%u,%u,%ld,%16llx,%16llx;%n",&pid,&m,&st,&ld,&skill,&role,&used)!=6 || !used)
            sscanf(p,"%lu,%u,%u,%ld;%n",&pid,&m,&st,&ld,&used);
        if(!used || !pid || m>100u || st>100u || ld<INT32_MIN || ld>INT32_MAX)return 0;
        p+=used;}
    return cpuTrainingDecode(p,0);
}
int ExpPid_ConditionDecode(const char *t)
{
    unsigned long n=0,i;const char *p;
    if(!ExpPid_ConditionValidate(t))return 0;
    cond_ensure();
    if(s_ccap<s.n)return 0;
    for(i=0;i<s.n;++i){s_training[i]=(TrainingProgress){0};s_cmorale[i]=65u;s_cstam[i]=65u;s_clast[i]=INT32_MIN;}
    sscanf(t+5,"%lu",&n);
    p=strchr(t+5,';');
    int afterMatch=0;
    long savedDay=-1;
    unsigned daily=0,weekly=0;
    unsigned long rest=0;
    sscanf(t+5,"%lu,%d,%ld,%u,%u,%lu",&n,&afterMatch,&savedDay,&daily,&weekly,&rest);
    s_trainAfterMatch=afterMatch==1;
    s_trainingDay=savedDay>=0 && savedDay<=INT32_MAX ? (int32_t)savedDay : -1;
    s_trainingDaily=daily<=4 ? daily : 0;
    s_trainingWeekly=weekly<=8 ? weekly : 0;
    s_restUsed=(uint32_t)rest;
    ++p;
    s_cond_recover_day=INT32_MIN;
    for(i=0;i<n;++i){unsigned long pid;unsigned m,st;long ld;unsigned long long skill=0,role=0;int used=0;
        if(sscanf(p,"%lu,%u,%u,%ld,%16llx,%16llx;%n",&pid,&m,&st,&ld,&skill,&role,&used)!=6 || !used) {
            skill=role=0;
            sscanf(p,"%lu,%u,%u,%ld;%n",&pid,&m,&st,&ld,&used);
        }
        if(pid<=s.n)s_training[pid-1]=(TrainingProgress){skill,role};
        if(pid<=s.n){s_cmorale[pid-1u]=(uint8_t)m;s_cstam[pid-1u]=(uint8_t)st;s_clast[pid-1u]=(int32_t)ld;}
        p+=used;}
    s_cpuFacilitiesSeeded=0;
    memset(s_cpuTraining,0,sizeof s_cpuTraining);
    return cpuTrainingDecode(p,1);
}
