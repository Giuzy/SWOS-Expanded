/* v00.13.357 generic constrained group draw: see include/expanded_ce_draw.h */
#include "expanded_ce_draw.h"
#include <stdio.h>
#include <string.h>

static int has_id(const ExpDrawItem *a,uint32_t id)
{
    unsigned i;
    for(i=0;i<a->nids;++i)if(a->ids[i]==id)return 1;
    return 0;
}
static int in_set(const ExpDrawItem *a,const uint32_t *set,unsigned n)
{
    unsigned i;
    for(i=0;i<n;++i)if(has_id(a,set[i]))return 1;
    return 0;
}
/* two items conflict on a listed pair (either orientation, any identity) */
static int pair_hit(const ExpDrawItem *a,const ExpDrawItem *b,const uint32_t p[2])
{
    return (has_id(a,p[0]) && has_id(b,p[1])) || (has_id(a,p[1]) && has_id(b,p[0]));
}

typedef struct DrawState {
    const ExpDrawSpec *s;
    const ExpDrawItem *it;
    uint32_t n;
    const uint32_t *order;
    uint8_t *g;                       /* group per item, 0xFF = none */
    uint8_t cnt[EXP_DRAW_MAX_GROUPS];
    uint32_t nodes,limit;
} DrawState;

/* can item x join group gi given the items already in it? */
static int fits(const DrawState *st,uint32_t x,unsigned gi)
{
    const ExpDrawSpec *s=st->s;
    const ExpDrawItem *a=&st->it[x];
    uint32_t j;
    unsigned k;
    if(gi>=s->ngroups || st->cnt[gi]>=s->group_size[gi])return 0;
    if(a->allowed && !(a->allowed&(1u<<gi)))return 0;
    if(a->pot<s->npots && s->pot_groups[a->pot] && !(s->pot_groups[a->pot]&(1u<<gi)))return 0;
    for(k=0;k<s->ntag;++k) {
        const ExpDrawTagRule *t=&s->tag[k];
        if(!(a->tags&t->tag))continue;
        if(t->allowed_groups && !(t->allowed_groups&(1u<<gi)))return 0;
        if(t->max<255u && (!t->size || t->size==s->group_size[gi])) {
            unsigned c=0;
            for(j=0;j<st->n;++j)if(st->g[j]==gi && (st->it[j].tags&t->tag))++c;
            if(c+1u>t->max)return 0;
        }
    }
    for(j=0;j<st->n;++j) {
        const ExpDrawItem *b=&st->it[j];
        if(st->g[j]!=gi)continue;
        if(s->one_per_pot && !s->pot_max && b->pot==a->pot)return 0;
        for(k=0;k<s->nsep;++k)
            if(in_set(a,s->sep[k],s->sep_n[k]) && in_set(b,s->sep[k],s->sep_n[k]))return 0;
        for(k=0;k<s->nproh;++k)if(pair_hit(a,b,s->proh[k]))return 0;
    }
    if(s->pot_max) {   /* v00.13.360 e.g. two of each half-pot per group */
        unsigned c=0;
        for(j=0;j<st->n;++j)if(st->g[j]==gi && st->it[j].pot==a->pot)++c;
        if(c+1u>s->pot_max)return 0;
    }
    for(k=0;k<s->nmax;++k) {
        unsigned c=0;
        if(!in_set(a,s->maxset[k],s->max_n[k]))continue;
        for(j=0;j<st->n;++j)if(st->g[j]==gi && in_set(&st->it[j],s->maxset[k],s->max_n[k]))++c;
        if(c+1u>s->max_v[k])return 0;
    }
    if(s->npairmax) {
        unsigned c=0,add=0,p;
        uint32_t j2;
        for(p=0;p<s->npairmax;++p) {
            for(j=0;j<st->n;++j) {
                if(st->g[j]!=gi)continue;
                if(pair_hit(a,&st->it[j],s->pairs[p])){++add;break;}
            }
            for(j=0;j<st->n;++j) {
                if(st->g[j]!=gi)continue;
                for(j2=j+1u;j2<st->n;++j2)
                    if(st->g[j2]==gi && pair_hit(&st->it[j],&st->it[j2],s->pairs[p])){++c;j=st->n;break;}
            }
        }
        if(add && c+add>s->pairmax_v)return 0;
    }
    return 1;
}
static int dfs(DrawState *st,uint32_t pos)
{
    unsigned gi;
    uint32_t x;
    if(pos>=st->n)return 1;
    if(++st->nodes>st->limit)return -1;
    x=st->order[pos];
    for(gi=0;gi<st->s->ngroups;++gi) {
        int r;
        if(!fits(st,x,gi))continue;
        st->g[x]=(uint8_t)gi;++st->cnt[gi];
        r=dfs(st,pos+1u);
        if(r)return r;              /* 1 found, -1 limit */
        st->g[x]=0xFFu;--st->cnt[gi];
    }
    return 0;
}
int ExpDraw_Run(const ExpDrawSpec *s,const ExpDrawItem *items,uint32_t n,
                const uint32_t *order,uint8_t *group_of,char *why,unsigned whylen)
{
    DrawState st;
    uint32_t i,cap=0u;
    int r;
    if(!s || !items || !order || !group_of || n>EXP_DRAW_MAX_ITEMS || s->ngroups>EXP_DRAW_MAX_GROUPS) {
        if(why)snprintf(why,whylen,"draw: invalid input");
        return 0;
    }
    for(i=0;i<s->ngroups;++i)cap+=s->group_size[i];
    if(cap!=n){if(why)snprintf(why,whylen,"draw: %lu items for %lu places",(unsigned long)n,(unsigned long)cap);return 0;}
    memset(&st,0,sizeof st);
    st.s=s;st.it=items;st.n=n;st.order=order;st.g=group_of;st.limit=4000000u;
    for(i=0;i<n;++i)group_of[i]=0xFFu;
    /* drawing order = the real one: each ball to its first feasible group
     * with look-ahead; the DFS keeps earlier choices whenever possible */
    r=dfs(&st,0u);
    if(r==1)return ExpDraw_Validate(s,items,n,group_of,why,whylen);
    if(why)snprintf(why,whylen,r<0?"draw: search limit reached":"draw: constraints cannot all be satisfied");
    return r<0?-1:0;
}
int ExpDraw_Validate(const ExpDrawSpec *s,const ExpDrawItem *items,uint32_t n,
                     const uint8_t *group_of,char *why,unsigned whylen)
{
    DrawState st;
    uint8_t g2[EXP_DRAW_MAX_ITEMS];
    uint32_t i;
    unsigned cnt[EXP_DRAW_MAX_GROUPS]={0};
    if(n>EXP_DRAW_MAX_ITEMS)return 0;
    memset(&st,0,sizeof st);
    st.s=s;st.it=items;st.n=n;st.g=g2;
    for(i=0;i<n;++i)g2[i]=0xFFu;
    /* re-insert one by one: every insertion must fit with the earlier ones
     * (all constraints are pairwise or counting, so order does not matter) */
    for(i=0;i<n;++i) {
        if(group_of[i]>=s->ngroups || !fits(&st,i,group_of[i])) {
            if(why)snprintf(why,whylen,"draw: item %lu violates a constraint in group %u",
                            (unsigned long)i,(unsigned)group_of[i]+1u);
            return 0;
        }
        g2[i]=group_of[i];++st.cnt[group_of[i]];++cnt[group_of[i]];
    }
    for(i=0;i<s->ngroups;++i)
        if(cnt[i]!=s->group_size[i]) {
            if(why)snprintf(why,whylen,"draw: group %lu has %u of %u",(unsigned long)i+1u,cnt[i],s->group_size[i]);
            return 0;
        }
    return 1;
}
