#ifndef EXPANDED_CALENDAR_RESEARCH_H
#define EXPANDED_CALENDAR_RESEARCH_H
/* Data-only round anchors and empirical weekday weights. Shared by START and
 * rollover; no fixture identities, results, clock or persistent state written. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mjson.h"
#include "expanded_world_time.h"
#include "expanded_universal_date_planner.h"
#include "expanded_universal_pairings.h"
#include "expanded_universal_fixture_registry.h"

#define EXP_CAL_RESEARCH_ROUNDS 128u

typedef struct ExpCalResearchRules {
    uint16_t year;
    uint8_t nrounds, weighted;
    int32_t days[EXP_CAL_RESEARCH_ROUNDS];
    uint8_t midweek[EXP_CAL_RESEARCH_ROUNDS];
    uint16_t weights[2][7]; /* ordinary, midweek; MON..SUN */
} ExpCalResearchRules;

static inline int ExpCalResearch_Parse(const char *o,int ol,ExpCalResearchRules *c,char *why,size_t wl)
{
    const char *obj=NULL,*arr=NULL;int len=0,al=0,tok;
    double n;
    memset(c,0,sizeof *c);
    tok=mjson_find(o,ol,"$.round_template",&obj,&len);
    if(tok!=MJSON_TOK_INVALID) {
        int off=0,ko,kl,vo,vl,vt;
        if(tok!=MJSON_TOK_OBJECT || mjson_get_number(obj,len,"$.year",&n)<=0 || n<1900 || n>2200 || n!=(double)(int)n ||
           mjson_find(obj,len,"$.rounds",&arr,&al)!=MJSON_TOK_ARRAY)goto bad_template;
        c->year=(uint16_t)n;
        while((off=mjson_next(arr,al,off,&ko,&kl,&vo,&vl,&vt))>0) {
            char s[16];unsigned y,m,d;int mid=0;int32_t day;
            if(vt!=MJSON_TOK_OBJECT || c->nrounds>=EXP_CAL_RESEARCH_ROUNDS ||
               mjson_get_string(arr+vo,vl,"$.date",s,sizeof s)!=10 || s[4]!='-' || s[7]!='-' ||
               sscanf(s,"%4u-%2u-%2u",&y,&m,&d)!=3 || y<c->year || y>(unsigned)c->year+2u || m<1u || m>12u || d<1u || d>31u ||
               !ExpandedWorld_DateToIndex((ExpandedWorldDate){(uint16_t)y,(uint8_t)m,(uint8_t)d},&day) ||
               (c->nrounds && day<=c->days[c->nrounds-1u]) || mjson_get_bool(arr+vo,vl,"$.midweek",&mid)<=0)goto bad_template;
            c->days[c->nrounds]=day;c->midweek[c->nrounds++]=(uint8_t)(mid!=0);
        }
        if(off<0 || !c->nrounds)goto bad_template;
    }
    tok=mjson_find(o,ol,"$.weekday_weights",&obj,&len);
    if(tok!=MJSON_TOK_INVALID) {
        static const char *const keys[2]={"$.ordinary","$.midweek"};
        static const char names[7][4]={"MON","TUE","WED","THU","FRI","SAT","SUN"};
        unsigned k;
        if(tok!=MJSON_TOK_OBJECT)goto bad_weights;
        for(k=0;k<2u;++k) {
            int off=0,ko,kl,vo,vl,vt,count=0;
            if(mjson_find(obj,len,keys[k],&arr,&al)!=MJSON_TOK_ARRAY)goto bad_weights;
            while((off=mjson_next(arr,al,off,&ko,&kl,&vo,&vl,&vt))>0) {
                char s[8];unsigned j;
                if(vt!=MJSON_TOK_OBJECT || mjson_get_string(arr+vo,vl,"$.day",s,sizeof s)<=0 ||
                   mjson_get_number(arr+vo,vl,"$.weight",&n)<=0 || n<1 || n>65535 || n!=(double)(int)n)goto bad_weights;
                for(j=0;j<7u && strcmp(s,names[j]);++j){}
                if(j==7u || c->weights[k][j])goto bad_weights;
                c->weights[k][j]=(uint16_t)n;++count;
            }
            if(off<0 || !count)goto bad_weights;
        }
        c->weighted=1u;
    }
    return 1;
bad_template:
    snprintf(why,wl,"calendar.round_template");return 0;
bad_weights:
    snprintf(why,wl,"calendar.weekday_weights");return 0;
}

static inline uint64_t ExpCalResearch_Hash(uint64_t h,const ExpCalResearchRules *c)
{
    unsigned i,k;
    if(!c->nrounds && !c->weighted)return h;
#define EXP_CAL_R_HASH(v) do {h^=(uint64_t)(v);h*=UINT64_C(1099511628211);}while(0)
    EXP_CAL_R_HASH(0xD4u);EXP_CAL_R_HASH(c->year);EXP_CAL_R_HASH(c->nrounds);EXP_CAL_R_HASH(c->weighted);
    for(i=0;i<c->nrounds;++i){EXP_CAL_R_HASH((uint32_t)c->days[i]);EXP_CAL_R_HASH(c->midweek[i]);}
    for(k=0;k<2u;++k)for(i=0;i<7u;++i)EXP_CAL_R_HASH(c->weights[k][i]);
#undef EXP_CAL_R_HASH
    return h;
}

static inline void ExpCalResearch_SetTemplate(const ExpCalResearchRules *c,uint16_t year,ExpandedDatePlanPolicy *p)
{
    if(c->nrounds && c->year==year){p->round_template=c->days;p->round_template_count=c->nrounds;}
}

typedef int (*ExpCalResearchFree)(void *,const ExpandedUniversalFixture *,const ExpandedUniversalFixture *,uint32_t,int32_t);
typedef struct ExpCalResearchLast {ExpandedClubKey club;int32_t day;} ExpCalResearchLast;

/* Deterministic weighted sampling among legal weekdays of each logical round.
 * Rest is evaluated against each participant's actual previous match and the
 * next nominal round. An observed single-day midweek sample is not extrapolated
 * to a different known representative weekday. Missing support is logged via
 * kept/skipped, not replaced with invented weight. */
static inline int ExpCalResearch_Apply(ExpandedUniversalFixture *f,uint32_t n,const ExpCalResearchRules *c,
    uint8_t weekdays,uint32_t min_rest,const int32_t *days,uint32_t rounds,int32_t first,int32_t last,
    uint64_t seed,ExpCalResearchFree free_day,void *ctx,uint32_t *moved,uint32_t *kept,uint32_t *skipped)
{
    uint32_t L,i,j,nl=0u;const int32_t rest=min_rest>1u?(int32_t)min_rest:1;
    uint32_t *idx;ExpCalResearchLast *prev;int ok=0;
    if(!n || !rounds || n>UINT32_MAX/2u || (uint64_t)n*2u*sizeof *prev>SIZE_MAX)return 0;
    idx=(uint32_t *)malloc((size_t)n*sizeof *idx);prev=(ExpCalResearchLast *)malloc((size_t)n*2u*sizeof *prev);
    if(!idx || !prev)goto done;
    if(!seed)seed=1u;
    for(L=0;L<rounds;++L) {
        const int32_t D=days[L],next=L+1u<rounds?days[L+1u]:INT32_MAX;
        const int wd=ExpandedWorld_Weekday(D);
        uint32_t count=0u,kind,positive=0u;
        const uint16_t *w;
        uint64_t s=seed^((uint64_t)(L+1u)*UINT64_C(0x9E3779B97F4A7C15));
        if(wd<0 || wd>6 || D<first || D>last || (L && D-days[L-1u]<rest))goto done;
        if(!s)s=1u;
        kind=(c->nrounds==rounds && c->days[L]==D)?c->midweek[L]:!(weekdays&(1u<<wd));
        w=c->weights[kind];for(j=0;j<7u;++j)if(w[j])++positive;
        for(i=0;i<n;++i)if(f[i].day_index==D)idx[count++]=i;
        if(!count)continue;
        for(i=count;i>1u;--i){j=(uint32_t)(ExpPair_Next(&s)%i);{uint32_t t=idx[i-1u];idx[i-1u]=idx[j];idx[j]=t;}}
        for(i=0;i<count;++i)f[idx[i]].day_index=INT32_MIN;
        if(kind && positive==1u && !w[wd])++*skipped;
        for(i=0;i<count;++i) {
            ExpandedUniversalFixture *x=&f[idx[i]];uint32_t q,slot[2],side,total=0u;
            ExpandedClubKey clubs[2]={x->home,x->away};
            int32_t lp[2]={INT32_MIN/2,INT32_MIN/2},candidate[7];uint16_t legal[7]={0};
            for(side=0;side<2u;++side) {
                for(q=0;q<nl && !ExpandedClubKey_Equal(prev[q].club,clubs[side]);++q){}
                if(q==nl){prev[nl].club=clubs[side];prev[nl++].day=INT32_MIN/2;}
                slot[side]=q;lp[side]=prev[q].day;
            }
            if(!(kind && positive==1u && !w[wd]))for(j=0;j<7u;++j) {
                int off=(int)j-wd;int32_t day;
                if(off>3)off-=7;
                if(off< -3)off+=7;
                day=D+off;candidate[j]=day;
                if(!w[j] || day<first || day>last || day-lp[0]<rest || day-lp[1]<rest ||
                   (next!=INT32_MAX && next-day<rest) || (free_day && !free_day(ctx,x,f,n,day)))continue;
                legal[j]=w[j];total+=w[j];
            }
            if(total) {
                uint32_t draw=(uint32_t)(ExpPair_Next(&s)%total);
                for(j=0;j<7u;++j){if(draw<legal[j])break;draw-=legal[j];}
                if(j==7u)goto done;
                x->day_index=candidate[j];if(x->day_index!=D)++*moved;
            } else {
                /* Existing CE collision policy handles external fixtures on
                 * the original valid anchor. Never violate own-phase rest. */
                if(D-lp[0]<rest || D-lp[1]<rest || (next!=INT32_MAX && next-D<rest))goto done;
                x->day_index=D;++*kept;
            }
            prev[slot[0]].day=x->day_index;prev[slot[1]].day=x->day_index;
        }
    }
    ok=1;
done:
    free(idx);free(prev);return ok;
}
#endif
