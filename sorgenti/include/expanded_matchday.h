#ifndef EXPANDED_MATCHDAY_H
#define EXPANDED_MATCHDAY_H
#include <stdint.h>
#include <string.h>
enum { EXP_MD_CAP=32, EXP_MD_XI=11, EXP_MD_BENCH=15, EXP_MD_EMPTY=255 };
typedef struct { uint8_t id,role,available,flags; } ExpMdCandidate;
/* v00.13.410 squad limits of a competition (Copa Simon Bolivar: foreigners / over 28 / under 20).
 * The two maxima count the whole nomination (XI + bench), so they hold on the pitch whatever the
 * substitutions; the minimum is asked of the XI. 255 = no maximum. */
/* Chile Segunda (user 11/12/2026): two minima asked of the whole nomination, e.g. 3 under 25
 * plus 1 under 21 = squad_min_young 4 (age <= squad_young_age) of which squad_min_junior 1. */
enum { EXP_MD_FOREIGN=1, EXP_MD_VETERAN=2, EXP_MD_YOUNG=4, EXP_MD_SQUAD_YOUNG=8, EXP_MD_JUNIOR=16, EXP_MD_FOREIGN_UNKNOWN=32, EXP_MD_AGE_UNKNOWN=64, EXP_MD_NO_MAX=255 };
typedef struct { uint8_t max_foreign,max_veteran,min_young,home_nationality,young_age,veteran_age,
                 squad_min_young,squad_young_age,squad_min_junior,junior_age,
                 bench_young_only,strict_limits; uint16_t young_birth_from,young_birth_to; uint8_t young_red_relief; } ExpMdLimits;   /* Colombia 7+2: bench places only a player of
                                                     * age <= squad_young_age may take; else empty */
typedef struct { uint8_t order[EXP_MD_CAP],count; } ExpMdOrder;
/* The order of the candidates is the nominated roster order. Keep every
 * legal starter in place; fill holes from unused available reserves, same
 * role first. Only one goalkeeper in the XI. A shorter bench is legal. */
static inline int ExpMd_Fits(const ExpMdLimits *l,uint8_t flags,const unsigned *count)
{
    if(l && l->strict_limits &&
       ((l->max_foreign!=EXP_MD_NO_MAX && (flags&EXP_MD_FOREIGN_UNKNOWN)) ||
        (l->max_veteran!=EXP_MD_NO_MAX && (flags&EXP_MD_AGE_UNKNOWN))))return 0;
    return !l || ((!(flags&EXP_MD_FOREIGN) || count[0]<l->max_foreign) &&
                  (!(flags&EXP_MD_VETERAN) || count[1]<l->max_veteran));
}
static inline void ExpMd_Count(uint8_t flags,unsigned *count)
{
    if(flags&EXP_MD_FOREIGN)++count[0];
    if(flags&EXP_MD_VETERAN)++count[1];
}
/* Bench places go first to the players a nomination minimum asks for; as far as the squad allows. */
static inline void ExpMd_BenchMinimum(const ExpMdCandidate *r,unsigned n,unsigned bench,const ExpMdLimits *l,
                                      ExpMdOrder *out,uint32_t *used,unsigned *count,uint8_t flag,unsigned need)
{
    unsigned have=0;
    for(unsigned j=0;j<n;++j)
        if((r[j].flags&flag) && r[j].id<EXP_MD_CAP && (*used&(UINT32_C(1)<<r[j].id)))++have;
    for(unsigned j=0;j<n && have<need && out->count<EXP_MD_XI+bench;++j) {
        const ExpMdCandidate a=r[j];
        if(!a.available || !(a.flags&flag) || a.id>=EXP_MD_CAP || (*used&(UINT32_C(1)<<a.id)) ||
           !ExpMd_Fits(l,a.flags,count))continue;
        out->order[out->count++]=a.id;*used|=UINT32_C(1)<<a.id;ExpMd_Count(a.flags,count);++have;
    }
}
static inline int ExpMd_BuildLimited(const ExpMdCandidate *r,unsigned n,unsigned bench,
                                     const ExpMdLimits *l,ExpMdOrder *out)
{
    uint32_t used=0;
    unsigned count[2]={0,0};
    uint8_t xi[EXP_MD_XI];   /* candidate row of each starter */
    if(!r || !out || n>EXP_MD_CAP || n<EXP_MD_XI || bench>EXP_MD_BENCH)return 0;
    memset(out->order,EXP_MD_EMPTY,sizeof out->order);out->count=0;
    for(unsigned i=0;i<EXP_MD_XI;++i) {
        const ExpMdCandidate a=r[i];
        if(a.available && a.id<EXP_MD_CAP && ((a.role==0)==(i==0)) && !(used&(UINT32_C(1)<<a.id)) &&
           ExpMd_Fits(l,a.flags,count)) {
            out->order[i]=a.id;used|=UINT32_C(1)<<a.id;xi[i]=(uint8_t)i;ExpMd_Count(a.flags,count);
        }
    }
    for(unsigned i=0;i<EXP_MD_XI;++i) {
        if(out->order[i]!=EXP_MD_EMPTY)continue;
        int found=-1;
        for(unsigned pass=0;pass<2 && found<0;++pass)
            for(unsigned j=0;j<n;++j) {
                const ExpMdCandidate a=r[j];
                if(!a.available || a.id>=EXP_MD_CAP || (used&(UINT32_C(1)<<a.id)) || ((a.role==0)!=(i==0)))continue;
                if(!ExpMd_Fits(l,a.flags,count) || (!pass && a.role!=r[i].role))continue;
                found=(int)j;break;
            }
        if(found<0)return 0;
        const unsigned id=r[found].id;
        out->order[i]=(uint8_t)id;used|=UINT32_C(1)<<id;xi[i]=(uint8_t)found;ExpMd_Count(r[found].flags,count);
    }
    /* Minimum of young starters: bring in an unused one for a starter of the same role first. It is
     * as far as the squad allows: unknown ages never stop a match. */
    if(l && l->min_young) {
        unsigned young=0;
        for(unsigned i=0;i<EXP_MD_XI;++i)if(r[xi[i]].flags&EXP_MD_YOUNG)++young;
        for(unsigned pass=0;pass<2 && young<l->min_young;++pass)
            for(unsigned j=0;j<n && young<l->min_young;++j) {
                const ExpMdCandidate a=r[j];
                if(!a.available || !(a.flags&EXP_MD_YOUNG) || a.id>=EXP_MD_CAP || (used&(UINT32_C(1)<<a.id)))continue;
                for(unsigned i=EXP_MD_XI;i-->0;) {
                    const ExpMdCandidate s=r[xi[i]];
                    unsigned less[2]={count[0],count[1]};
                    if((s.flags&EXP_MD_YOUNG) || ((a.role==0)!=(i==0)) || (!pass && a.role!=s.role))continue;
                    if(s.flags&EXP_MD_FOREIGN)--less[0];
                    if(s.flags&EXP_MD_VETERAN)--less[1];
                    if(!ExpMd_Fits(l,a.flags,less))continue;
                    used&=~(UINT32_C(1)<<s.id);used|=UINT32_C(1)<<a.id;
                    out->order[i]=a.id;xi[i]=(uint8_t)j;count[0]=less[0];count[1]=less[1];
                    ExpMd_Count(a.flags,count);++young;break;
                }
            }
    }
    out->count=EXP_MD_XI;
    if(l && l->squad_min_junior)
        ExpMd_BenchMinimum(r,n,bench,l,out,&used,count,EXP_MD_JUNIOR,l->squad_min_junior);
    if(l && l->squad_min_young)
        ExpMd_BenchMinimum(r,n,bench,l,out,&used,count,EXP_MD_SQUAD_YOUNG,l->squad_min_young);
    unsigned open=0;   /* bench players who do not qualify for a reserved place */
    for(unsigned j=0;j<n && out->count<EXP_MD_XI+bench;++j) {
        const ExpMdCandidate a=r[j];
        if(!a.available || a.id>=EXP_MD_CAP || (used&(UINT32_C(1)<<a.id)) || !ExpMd_Fits(l,a.flags,count))continue;
        if(l && l->bench_young_only && !(a.flags&EXP_MD_SQUAD_YOUNG)) {
            if(open+l->bench_young_only>=bench)continue;
            ++open;
        }
        out->order[out->count++]=a.id;used|=UINT32_C(1)<<a.id;ExpMd_Count(a.flags,count);
    }
    if(l && l->strict_limits) {
        unsigned young=0,sy=0,junior=0;
        for(unsigned j=0;j<n;++j) {
            if(r[j].id>=EXP_MD_CAP || !(used&(UINT32_C(1)<<r[j].id)))continue;
            if(r[j].flags&EXP_MD_SQUAD_YOUNG)++sy;
            if(r[j].flags&EXP_MD_JUNIOR)++junior;
        }
        for(unsigned i=0;i<EXP_MD_XI;++i)if(r[xi[i]].flags&EXP_MD_YOUNG)++young;
        if(young<l->min_young || sy<l->squad_min_young || junior<l->squad_min_junior)return 0;
    }
    return 1;
}
/* An edition may specify an explicit birth-year interval instead of an age.
 * Unknown or future birth years never prove eligibility. */
static inline int ExpMd_YouthEligible(const ExpMdLimits *l,unsigned birth,unsigned edition)
{
    if(!l || birth<1900u || birth>edition)return 0;
    if(l->young_birth_from || l->young_birth_to)
        return (!l->young_birth_from || birth>=l->young_birth_from) &&
               (!l->young_birth_to || birth<=l->young_birth_to);
    return edition-birth<=l->young_age;
}
/* Pure rule for a proposed change, not a match-event generator. A caller
 * must establish the actual XI and any regulation-defined exemption. */
static inline unsigned ExpMd_YouthRequired(const ExpMdLimits *l,unsigned dismissed)
{
    if(!l)return 0u;
    if(!l->young_red_relief)return l->min_young;
    return dismissed>=l->min_young?0u:l->min_young-dismissed;
}
static inline int ExpMd_YouthChangeAllowed(unsigned minimum,unsigned on_pitch,
                                           unsigned outgoing,unsigned incoming,unsigned released)
{
    if(minimum>EXP_MD_XI || on_pitch>EXP_MD_XI || outgoing>1u || incoming>1u ||
       outgoing>on_pitch || released>1u)return 0;
    return released || !minimum || on_pitch-outgoing+incoming>=minimum;
}
static inline int ExpMd_Build(const ExpMdCandidate *r,unsigned n,unsigned bench,ExpMdOrder *out)
{
    return ExpMd_BuildLimited(r,n,bench,NULL,out);
}
/* Verified presence intervals for eligible youth players. Half-open minute
 * intervals, so overlap is credited once. The caller must certify player
 * identity, birth cohort, nationality and actual complete match participation;
 * a QUICK score or a nomination is not evidence of minutes. No result or
 * disciplinary/season state is written here. 1 ready, 0 unknown, -1 invalid. */
typedef struct ExpMdYouthSpan { uint16_t begin,end; } ExpMdYouthSpan;
static inline int ExpMd_YouthMinuteCredit(const ExpMdYouthSpan *spans,unsigned n,
    unsigned played_minutes,unsigned cap,int complete,unsigned *credit)
{
    unsigned i,minute,total=0u;
    if(!credit || !played_minutes || played_minutes>UINT16_MAX ||
       !cap || cap>played_minutes || (n && !spans) ||
       (complete!=0 && complete!=1))return -1;
    if(!complete)return 0;
    for(i=0u;i<n;++i)if(spans[i].begin>=spans[i].end ||
                         spans[i].end>played_minutes)return -1;
    for(minute=0u;minute<played_minutes && total<cap;++minute)
        for(i=0u;i<n;++i)if(spans[i].begin<=minute && minute<spans[i].end){++total;break;}
    *credit=total;return 1;
}
/* Only a complete, validated campaign total can trigger the configured
 * deduction. This is an evaluation, not a second standings writer. */
static inline int ExpMd_YouthMinutePenalty(uint32_t credited,uint32_t minimum,
    uint32_t points,int complete,uint32_t *deduction)
{
    if(!deduction || !minimum || !points || (complete!=0 && complete!=1))return -1;
    if(!complete)return 0;
    *deduction=credited<minimum?points:0u;return 1;
}

/* A complete per-club campaign is proven by the exact completed fixture
 * IDs from CE, not by a counter of supplied matches. Intervals must already
 * have verified identity, birth cohort and nationality. No NT-callup credit
 * is inferred; a rule requiring it needs a separate verified source route. */
typedef struct ExpMdYouthTrace {
    uint64_t event_id;
    uint32_t club;
    const ExpMdYouthSpan *spans;
    uint32_t nspans;
    uint16_t played_minutes;
    uint8_t complete;
} ExpMdYouthTrace;
static inline int ExpMd_YouthCampaignCredit(const uint64_t *events,uint32_t ne,
    uint32_t club,const ExpMdYouthTrace *traces,uint32_t nt,unsigned cap,
    uint32_t *credit)
{
    uint32_t i,j,total=0u;
    int missing=0;
    if(!events || !ne || !club || !cap || cap>UINT16_MAX || !credit ||
       nt>ne || (nt && !traces))return -1;
    for(i=0u;i<ne;++i){
        if(!events[i])return -1;
        for(j=0u;j<i;++j)if(events[i]==events[j])return -1;
    }
    for(i=0u;i<nt;++i){
        const ExpMdYouthTrace *t=&traces[i];
        unsigned value=0u,limit;
        int state;
        if(!t->event_id || t->club!=club || t->complete>1u)return -1;
        for(j=0u;j<i;++j)if(traces[j].event_id==t->event_id)return -1;
        for(j=0u;j<ne && events[j]!=t->event_id;++j){}
        if(j==ne)return -1;
        if(!t->complete){missing=1;continue;}
        limit=t->played_minutes<cap?t->played_minutes:cap;
        state=ExpMd_YouthMinuteCredit(t->spans,t->nspans,t->played_minutes,limit,1,&value);
        if(state!=1 || total>UINT32_MAX-value)return -1;
        total+=value;
    }
    if(missing || nt!=ne)return 0;
    *credit=total;return 1;
}

// Evaluate the minimum senior-club participation prerequisite for call-up
// credit. The caller must pass the complete eligible official fixture set
// and player-specific traces, including zero-minute appearances. No national
// team minutes are added here. 1 decided, 0 incomplete, -1 inconsistent.
static inline int ExpMd_YouthCallupEligible(const uint64_t *events,uint32_t ne,
    uint32_t club,const ExpMdYouthTrace *senior,uint32_t nt,
    unsigned per_match_cap,uint32_t minimum,int *eligible)
{
    uint32_t total=0u;
    int state;
    if(!eligible || !minimum)return -1;
    state=ExpMd_YouthCampaignCredit(events,ne,club,senior,nt,per_match_cap,&total);
    if(state==1)*eligible=total>=minimum;
    return state;
}

#endif
