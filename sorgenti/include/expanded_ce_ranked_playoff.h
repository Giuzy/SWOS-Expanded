#ifndef EXPANDED_CE_RANKED_PLAYOFF_H
#define EXPANDED_CE_RANKED_PLAYOFF_H
#include <stdint.h>
#include <string.h>
/* Bounds follow the existing CE: 16 groups, 128 participants per edition. */
#define EXP_CE_RP_GROUPS 16u
#define EXP_CE_RP_ENTRANTS 128u
#define EXP_CE_RP_ROWS (EXP_CE_RP_GROUPS*EXP_CE_RP_ENTRANTS)
typedef struct ExpCeRpRow {
    uint32_t club,points,wins,goals,lot;
    uint8_t group,rank;
} ExpCeRpRow;
typedef struct ExpCeRpSlot {
    uint32_t club;
    uint8_t group,rank,join,seed;
} ExpCeRpSlot;
typedef struct ExpCeRpSpec {
    uint8_t groups,first,last,entry[EXP_CE_RP_ENTRANTS];
    uint8_t wildcard,eligible_first,eligible_last,fallback,wildcard_join;
} ExpCeRpSpec;
static const ExpCeRpRow *ExpCeRp_Find(const ExpCeRpRow *rows,uint32_t n,uint32_t club)
{
    uint32_t i;
    for(i=0;i<n;++i)if(rows[i].club==club)return &rows[i];
    return 0;
}
static const ExpCeRpRow *ExpCeRp_Rank(const ExpCeRpRow *rows,uint32_t n,uint8_t g,uint8_t r)
{
    uint32_t i;
    for(i=0;i<n;++i)if(rows[i].group==g && rows[i].rank==r)return &rows[i];
    return 0;
}
static int ExpCeRp_Better(const ExpCeRpRow *a,const ExpCeRpRow *b)
{
    if(a->rank!=b->rank)return a->rank<b->rank;
    if(a->points!=b->points)return a->points>b->points;
    if(a->wins!=b->wins)return a->wins>b->wins;
    if(a->goals!=b->goals)return a->goals>b->goals;
    return a->lot<b->lot;
}
/* Inputs are completed authoritative tables and an already-decided wildcard
 * final. Lot is a unique CE draw order used only after all sporting criteria.
 * Selection is atomic and never substitutes an unknown cup result. */
static int ExpCeRp_Select(const ExpCeRpSpec *s,const ExpCeRpRow *rows,uint32_t n,
                          uint32_t winner,uint32_t runner,ExpCeRpSlot *out,uint32_t *used)
{
    ExpCeRpSlot work[EXP_CE_RP_ENTRANTS];
    const ExpCeRpRow *wild=0,*w=0,*l=0;
    uint32_t i,j,k=0u,expected;
    uint8_t g;
    if(!s || !rows || !out || !used || !n || n>EXP_CE_RP_ROWS || !s->groups ||
       s->groups>EXP_CE_RP_GROUPS || !s->first || s->last<s->first || s->last>=EXP_CE_RP_ENTRANTS)return 0;
    expected=(uint32_t)s->groups*(s->last-s->first+1u)+s->wildcard;
    if(expected>EXP_CE_RP_ENTRANTS || s->wildcard>1u)return 0;
    for(i=0;i<n;++i){
        if(!rows[i].club || !rows[i].group || rows[i].group>s->groups || !rows[i].rank)return 0;
        for(j=0;j<i;++j)if(rows[i].club==rows[j].club || rows[i].lot==rows[j].lot ||
            (rows[i].group==rows[j].group && rows[i].rank==rows[j].rank))return 0;
    }
    if(s->wildcard){
        if(!winner || !runner || winner==runner || s->eligible_first>s->eligible_last ||
           !s->eligible_first || !s->fallback || !(w=ExpCeRp_Find(rows,n,winner)))return 0;
        l=ExpCeRp_Find(rows,n,runner);
        if(w->rank>=s->eligible_first && w->rank<=s->eligible_last)wild=w;
        else if(l && l->rank>=s->eligible_first && l->rank<=s->eligible_last)wild=l;
        else wild=ExpCeRp_Rank(rows,n,w->group,s->fallback);
        if(!wild || wild->rank<s->eligible_first || wild->rank>s->eligible_last)return 0;
    }
    for(g=1u;g<=s->groups;++g){
        uint32_t slot=s->first,r;
        const uint32_t end=s->last+(wild && wild->group==g && wild->rank>=s->first && wild->rank<=s->last);
        for(r=s->first;r<=end;++r){
            const ExpCeRpRow *x=ExpCeRp_Rank(rows,n,g,(uint8_t)r);
            if(!x)return 0;
            if(x==wild)continue;
            if(slot>s->last || k>=expected)return 0;
            work[k++]=(ExpCeRpSlot){x->club,g,x->rank,s->entry[slot++],0u};
        }
        if(slot!=(uint32_t)s->last+1u)return 0;
    }
    if(wild){if(k>=expected)return 0;work[k++]=(ExpCeRpSlot){wild->club,wild->group,wild->rank,s->wildcard_join,0u};}
    if(k!=expected)return 0;
    for(i=0;i<k;++i){
        const ExpCeRpRow *a=ExpCeRp_Find(rows,n,work[i].club);uint32_t rank=1u;
        for(j=0;j<k;++j)if(i!=j && ExpCeRp_Better(ExpCeRp_Find(rows,n,work[j].club),a))++rank;
        work[i].seed=(uint8_t)rank;
    }
    memcpy(out,work,k*sizeof *out);*used=k;return 1;
}

/* Cross-region regular-table selection. Different group sizes are permitted.
 * These are disjoint leagues, so there is no applicable interregional H2H.
 * Compare rank, raw goal difference, raw goals scored, wins, away goals scored
 * (user decision 09/12/2026). Disjoint leagues have no head-to-head. Last resort:
 * a frozen deterministic lot supplied by the caller (never input order or club ID).
 * A residual tie (equal lots) is unresolved.
 * Input rows contain ranks 1..per_group+1 from each complete source table.
 * Output is the selected global seed list; no writes on failure. */
typedef struct ExpCeRegionalRankRow {
    uint32_t club,goals_for,goals_against;
    uint8_t group,rank;
    uint32_t wins,away_goals,lot;
} ExpCeRegionalRankRow;
static inline int ExpCeRegionalRank_Cmp(const ExpCeRegionalRankRow *a,const ExpCeRegionalRankRow *b)
{
    const int64_t ad=(int64_t)a->goals_for-a->goals_against;
    const int64_t bd=(int64_t)b->goals_for-b->goals_against;
    if(a->rank!=b->rank)return a->rank<b->rank?-1:1;
    if(ad!=bd)return ad>bd?-1:1;
    if(a->goals_for!=b->goals_for)return a->goals_for>b->goals_for?-1:1;
    if(a->wins!=b->wins)return a->wins>b->wins?-1:1;
    if(a->away_goals!=b->away_goals)return a->away_goals>b->away_goals?-1:1;
    if(a->lot!=b->lot)return a->lot<b->lot?-1:1;
    return 0;
}
static inline int ExpCeRegionalRank_Select(const ExpCeRegionalRankRow *rows,uint32_t n,
    uint32_t groups,uint32_t per_group,uint32_t extra,ExpCeRegionalRankRow *out,uint32_t cap)
{
    ExpCeRegionalRankRow work[EXP_CE_RP_ENTRANTS];
    uint32_t i,j,k,want,ranks;
    if(!rows || !out || !groups || groups>EXP_CE_RP_GROUPS || !per_group ||
       per_group>=EXP_CE_RP_ENTRANTS || extra>groups)return 0;
    ranks=per_group+(extra!=0u);want=groups*per_group+extra;
    if(want>cap || n!=groups*ranks || n>EXP_CE_RP_ENTRANTS)return 0;
    for(i=0;i<n;++i){
        if(!rows[i].club || !rows[i].group || rows[i].group>groups ||
           !rows[i].rank || rows[i].rank>ranks)return 0;
        for(j=0;j<i;++j)if(rows[j].club==rows[i].club ||
           (rows[j].group==rows[i].group && rows[j].rank==rows[i].rank))return 0;
        work[i]=rows[i];
    }
    for(i=1;i<n;++i){
        const ExpCeRegionalRankRow x=work[i];
        j=i;
        while(j && ExpCeRegionalRank_Cmp(&x,&work[j-1u])<0){work[j]=work[j-1u];--j;}
        work[j]=x;
    }
    /* Even a tie between the last entrant and first excluded is significant.
     * Ties solely among excluded clubs cannot change the selection. */
    for(k=1;k<n && k<=want;++k)if(!ExpCeRegionalRank_Cmp(&work[k-1u],&work[k]))return 0;
    memcpy(out,work,want*sizeof *out);
    return 1;
}
#endif
