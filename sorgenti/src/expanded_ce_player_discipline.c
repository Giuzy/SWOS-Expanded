/* v00.13.359 player discipline per competition edition: see header. */
#include "expanded_ce_player_discipline.h"
#include "expanded_player_identity.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct PdRec {
    ExpPdKey k;
    uint8_t yellows, susp_y, susp_r;
} PdRec;
static PdRec *s_rec;
static uint32_t s_n, s_cap;
/* journal of the latest events (undo after a failed durable save, idempotence) */
#define PD_JOURNAL 256u
typedef struct PdJ { uint64_t event_id; uint32_t team; uint8_t kind; int32_t idx; PdRec before; } PdJ;
static PdJ s_j[PD_JOURNAL * 8u];
static uint32_t s_jn;
static uint64_t s_done[PD_JOURNAL];
static uint32_t s_done_team[PD_JOURNAL];
static uint8_t s_done_kind[PD_JOURNAL];
static uint32_t s_done_n;

void ExpPd_Reset(void)
{
    free(s_rec);s_rec=NULL;s_n=s_cap=0u;s_jn=0u;s_done_n=0u;
}
uint32_t ExpPd_Count(void){return s_n;}
static int same_ed(const ExpPdKey *k,uint32_t c,int32_t s,uint16_t q)
{return k->competition==c && k->start_day==s && k->sequence==q;}
static int find(uint32_t c,int32_t s,uint16_t q,uint32_t team,uint32_t player)
{
    uint32_t i;
    for(i=0;i<s_n;++i)
        if(same_ed(&s_rec[i].k,c,s,q) && s_rec[i].k.team==team && s_rec[i].k.player==player)return (int)i;
    return -1;
}
static int add(uint32_t c,int32_t s,uint16_t q,uint32_t team,uint32_t player)
{
    if(s_n==s_cap) {
        const uint32_t nc=s_cap?s_cap*2u:64u;
        PdRec *nr=(PdRec *)realloc(s_rec,nc*sizeof *nr);
        if(!nr)return -1;
        s_rec=nr;s_cap=nc;
    }
    memset(&s_rec[s_n],0,sizeof s_rec[s_n]);
    s_rec[s_n].k.competition=c;s_rec[s_n].k.start_day=s;s_rec[s_n].k.sequence=q;
    s_rec[s_n].k.team=team;s_rec[s_n].k.player=player;
    return (int)s_n++;
}
static int done(uint64_t ev,uint32_t team,uint8_t kind)
{
    uint32_t i;
    for(i=0;i<s_done_n;++i)if(s_done[i]==ev && s_done_team[i]==team && s_done_kind[i]==kind)return 1;
    return 0;
}
static void mark(uint64_t ev,uint32_t team,uint8_t kind)
{
    if(s_done_n==PD_JOURNAL) {   /* keep the latest */
        memmove(s_done,s_done+1,(PD_JOURNAL-1u)*sizeof *s_done);
        memmove(s_done_team,s_done_team+1,(PD_JOURNAL-1u)*sizeof *s_done_team);
        memmove(s_done_kind,s_done_kind+1,(PD_JOURNAL-1u)*sizeof *s_done_kind);
        --s_done_n;
    }
    s_done[s_done_n]=ev;s_done_team[s_done_n]=team;s_done_kind[s_done_n]=kind;++s_done_n;
}
static void journal(uint64_t ev,uint32_t team,uint8_t kind,int32_t idx,const PdRec *before)
{
    if(s_jn==sizeof s_j/sizeof s_j[0]){memmove(s_j,s_j+1,(s_jn-1u)*sizeof *s_j);--s_jn;}
    s_j[s_jn].event_id=ev;s_j[s_jn].team=team;s_j[s_jn].kind=kind;s_j[s_jn].idx=idx;
    if(before)s_j[s_jn].before=*before;else memset(&s_j[s_jn].before,0,sizeof s_j[s_jn].before);
    ++s_jn;
}
/* number of new yellow-accumulation suspensions when the count goes a -> b */
static uint8_t crossed(const ExpPdRules *r,uint8_t a,uint8_t b)
{
    uint8_t n=0,v,t;
    for(v=(uint8_t)(a+1u);v<=b && v;++v) {
        int hit=0;
        for(t=0;t<r->nthr;++t)if(r->thr[t]==v)hit=1;
        if(r->each_after && v>r->each_after)hit=1;
        if(hit)++n;
    }
    return n;
}
int ExpPd_RecordCards(uint32_t c,int32_t s,uint16_t q,uint64_t ev,uint32_t team,
                      const ExpPdCard *cards,uint32_t n,uint8_t side,const ExpPdRules *rules)
{
    uint32_t i;
    if(!rules || done(ev,team,1u))return 0;
    for(i=0;i<n;++i) {
        int ix;
        PdRec before;
        if(cards[i].side!=side || (!cards[i].yellow && !cards[i].red))continue;
        ix=find(c,s,q,team,cards[i].player);
        if(ix<0){if((ix=add(c,s,q,team,cards[i].player))<0)return 0;journal(ev,team,1u,ix,NULL);}
        else {before=s_rec[ix];journal(ev,team,1u,ix,&before);}
        if(cards[i].red) {
            /* a dismissal: red suspension; the yellow(s) of the dismissal are not counted */
            s_rec[ix].susp_r=(uint8_t)(s_rec[ix].susp_r+(rules->red_matches?rules->red_matches:1u));
        } else {
            const uint8_t a=s_rec[ix].yellows,b=(uint8_t)(a+cards[i].yellow);
            s_rec[ix].yellows=b;
            s_rec[ix].susp_y=(uint8_t)(s_rec[ix].susp_y+crossed(rules,a,b));
        }
    }
    mark(ev,team,1u);
    return 1;
}
uint32_t ExpPd_Suspended(uint32_t c,int32_t s,uint16_t q,uint32_t team,uint32_t *players,uint32_t cap)
{
    uint32_t i,n=0;
    for(i=0;i<s_n && n<cap;++i)
        if(same_ed(&s_rec[i].k,c,s,q) && s_rec[i].k.team==team && (s_rec[i].susp_y || s_rec[i].susp_r))
            players[n++]=s_rec[i].k.player;
    return n;
}
int ExpPd_Serve(uint32_t c,int32_t s,uint16_t q,uint64_t ev,uint32_t team)
{
    uint32_t i;
    if(done(ev,team,2u))return 0;
    for(i=0;i<s_n;++i) {
        PdRec before;
        if(!same_ed(&s_rec[i].k,c,s,q) || s_rec[i].k.team!=team || (!s_rec[i].susp_y && !s_rec[i].susp_r))continue;
        before=s_rec[i];journal(ev,team,2u,(int32_t)i,&before);
        if(s_rec[i].susp_r)--s_rec[i].susp_r;   /* the dismissal suspension first */
        else --s_rec[i].susp_y;
    }
    mark(ev,team,2u);
    return 1;
}
void ExpPd_Boundary(uint32_t c,int32_t s,uint16_t q,int clear_y,int clear_sy)
{
    uint32_t i;
    for(i=0;i<s_n;++i) {
        if(!same_ed(&s_rec[i].k,c,s,q))continue;
        if(clear_y)s_rec[i].yellows=0u;
        if(clear_sy)s_rec[i].susp_y=0u;     /* never the red suspension */
    }
}
int ExpPd_Get(uint32_t c,int32_t s,uint16_t q,uint32_t team,uint32_t player,
              uint8_t *y,uint8_t *sy,uint8_t *sr)
{
    const int ix=find(c,s,q,team,player);
    if(ix<0)return 0;
    if(y)*y=s_rec[ix].yellows;
    if(sy)*sy=s_rec[ix].susp_y;
    if(sr)*sr=s_rec[ix].susp_r;
    return 1;
}
void ExpPd_UndoEvent(uint64_t ev)
{
    uint32_t i;
    int created_max=-1;
    while(s_jn && s_j[s_jn-1u].event_id==ev) {
        PdJ *j=&s_j[--s_jn];
        if(j->before.k.competition)s_rec[j->idx]=j->before;
        else if(j->idx>created_max)created_max=j->idx;
    }
    if(created_max>=0 && (uint32_t)created_max+1u==s_n) {   /* records created by this event (at the end) */
        while(s_n && s_rec[s_n-1u].yellows==0u && s_rec[s_n-1u].susp_y==0u && s_rec[s_n-1u].susp_r==0u)--s_n;
    }
    for(i=0;i<s_done_n;) {
        if(s_done[i]==ev){memmove(s_done+i,s_done+i+1,(s_done_n-i-1u)*sizeof *s_done);
            memmove(s_done_team+i,s_done_team+i+1,(s_done_n-i-1u)*sizeof *s_done_team);
            memmove(s_done_kind+i,s_done_kind+i+1,(s_done_n-i-1u)*sizeof *s_done_kind);--s_done_n;}
        else ++i;
    }
}
void ExpPd_Totals(uint32_t c,int32_t s,uint16_t q,uint32_t *y,uint32_t *sy,uint32_t *sr)
{
    uint32_t i,a=0,b=0,d=0;
    for(i=0;i<s_n;++i)if(same_ed(&s_rec[i].k,c,s,q)){a+=s_rec[i].yellows;b+=s_rec[i].susp_y;d+=s_rec[i].susp_r;}
    if(y)*y=a;
    if(sy)*sy=b;
    if(sr)*sr=d;
}
char *ExpPd_Encode(void)
{
    const size_t cap=16u+(size_t)s_n*64u;
    char *t=(char *)malloc(cap);
    size_t o;
    uint32_t i;
    if(!t)return NULL;
    o=(size_t)snprintf(t,cap,"PD01;%u;",(unsigned)s_n);
    for(i=0;i<s_n && o<cap;++i) {
        const PdRec *r=&s_rec[i];
        o+=(size_t)snprintf(t+o,cap-o,"%lu,%ld,%u,%lu,%lu,%u,%u,%u;",(unsigned long)r->k.competition,
            (long)r->k.start_day,(unsigned)r->k.sequence,(unsigned long)r->k.team,(unsigned long)r->k.player,
            (unsigned)r->yellows,(unsigned)r->susp_y,(unsigned)r->susp_r);
    }
    if(o>=cap){free(t);return NULL;}
    if(ExpPid_Count()) {   /* v00.13.360 shared identity in the same section */
        char *pi=ExpPid_Encode();
        char *u;
        if(!pi){free(t);return NULL;}
        u=(char *)realloc(t,o+strlen(pi)+1u);
        if(!u){free(pi);free(t);return NULL;}
        t=u;memcpy(t+o,pi,strlen(pi)+1u);free(pi);
    }
    return t;
}
static int parse(const char *t,PdRec **out,uint32_t *n)
{
    unsigned cnt=0,i;
    const char *p;
    PdRec *r=NULL;
    if(!t || strncmp(t,"PD01;",5) || sscanf(t+5,"%u;",&cnt)!=1 || cnt>1000000u)return 0;
    p=strchr(t+5,';');
    if(!p)return 0;
    ++p;
    if(cnt && !(r=(PdRec *)calloc(cnt,sizeof *r)))return 0;
    for(i=0;i<cnt;++i) {
        unsigned long c,team,pl;long s;unsigned q,y,sy,sr;int used=0;
        if(sscanf(p,"%lu,%ld,%u,%lu,%lu,%u,%u,%u;%n",&c,&s,&q,&team,&pl,&y,&sy,&sr,&used)!=8 || !used ||
           q>65535u || pl>0xFFFFFFFFul || y>255u || sy>255u || sr>255u || !c){free(r);return 0;}
        r[i].k.competition=(uint32_t)c;r[i].k.start_day=(int32_t)s;r[i].k.sequence=(uint16_t)q;
        r[i].k.team=(uint32_t)team;r[i].k.player=(uint32_t)pl;
        r[i].yellows=(uint8_t)y;r[i].susp_y=(uint8_t)sy;r[i].susp_r=(uint8_t)sr;
        p+=used;
    }
    if(*p && strncmp(p,"PI01;",5)){free(r);return 0;}   /* v00.13.360 identity tail */
    if(*p && !ExpPid_Validate(p)){free(r);return 0;}
    *out=r;*n=cnt;
    return 1;
}
int ExpPd_Validate(const char *t){PdRec *r=NULL;uint32_t n=0;int ok=parse(t,&r,&n);free(r);return ok;}
int ExpPd_Decode(const char *t)
{
    PdRec *r=NULL;uint32_t n=0;
    const char *pi;
    if(!parse(t,&r,&n))return 0;
    ExpPd_Reset();
    s_rec=r;s_n=s_cap=n;
    if((pi=strstr(t,"PI01;"))!=NULL)(void)ExpPid_Decode(pi);   /* validated by parse */
    return 1;
}
