#ifndef EXPANDED_CE_POOL_TRANSITION_H
#define EXPANDED_CE_POOL_TRANSITION_H
#include "expanded_ce_pool.h"
#include "expanded_ce_fixed_pool.h"
#include <stdlib.h>
#include <stddef.h>
#include <string.h>

/* Caller supplies the immutable population of ONE bottom division and its
 * initial reserve clubs. Recover the inactive set from durable CE membership;
 * the order is catalogue order, NOT a sporting qualification or role order.
 * All buffers must be disjoint. No writes on invalid input. */
static inline int ExpCePool_Recover(const uint32_t *universe,uint32_t nu,
    const uint32_t *members,uint32_t nm,uint32_t *pool,uint32_t np)
{
    uint32_t i,j,k=0;
    if(!universe || !members || !nm || nm>nu || nu-nm!=np ||
       (np && !pool))return EXP_CE_POOL_INVALID;
    for(i=0;i<nu;++i){
        if(!universe[i])return EXP_CE_POOL_INVALID;
        for(j=0;j<i;++j)if(universe[j]==universe[i])return EXP_CE_POOL_INVALID;
    }
    for(i=0;i<nm;++i){
        for(j=0;j<i;++j)if(members[j]==members[i])return EXP_CE_POOL_INVALID;
        for(j=0;j<nu && universe[j]!=members[i];++j){}
        if(j==nu)return EXP_CE_POOL_INVALID;
    }
    for(i=0;i<nu;++i){
        for(j=0;j<nm && members[j]!=universe[i];++j){}
        if(j==nm)pool[k++]=universe[i];
    }
    return EXP_CE_POOL_READY;
}

/* Stage a complete next membership + reciprocal reserve set. The caller
 * must establish bottom-division scope, complete real CE final ranking,
 * and a durable OG playout winner (if required). The input pool is already
 * in the approved role order; this code never chooses challengers. The
 * caller commits the successor once through CE/CAR; this is not a writer.
 * All input/output/work buffers must be disjoint, sized as declared.
 * WAIT/INVALID leave both output arrays unchanged. */
static inline int ExpCePool_TransitionN(int bottom,int complete,
    const uint32_t *members,const uint32_t *ranked,uint32_t nm,
    const uint32_t *pool,uint32_t np,uint32_t direct,uint32_t playoff,
    const uint32_t *winners,ExpCePoolSwap *work,uint32_t cap,
    uint32_t *next_members,uint32_t *next_pool)
{
    uint32_t i,j,k,n=0;
    int rc;
    if(!bottom || !members || !ranked || !nm || !next_members ||
       (np && !next_pool))return EXP_CE_POOL_INVALID;
    if(!complete)return EXP_CE_POOL_WAIT;
    for(i=0;i<nm;++i){
        for(j=0;j<i;++j)if(members[j]==members[i])return EXP_CE_POOL_INVALID;
        for(j=0;j<nm && ranked[j]!=members[i];++j){}
        if(j==nm)return EXP_CE_POOL_INVALID;
    }
    rc=ExpCePool_PlanN(ranked,nm,pool,np,direct,playoff,winners,work,cap,&n);
    if(rc!=EXP_CE_POOL_READY)return rc;
    for(i=0;i<nm;++i){
        next_members[i]=members[i];
        for(j=0;j<n;++j)if(work[j].relegated==members[i]){
            next_members[i]=work[j].promoted;break;
        }
    }
    for(k=0;k<np;++k){
        next_pool[k]=pool[k];
        for(j=0;j<n;++j)if(work[j].promoted==pool[k]){
            next_pool[k]=work[j].relegated;break;
        }
    }
    return EXP_CE_POOL_READY;
}
static inline int ExpCePool_Transition(int bottom,int complete,
    const uint32_t *members,const uint32_t *ranked,uint32_t nm,
    const uint32_t *pool,uint32_t np,uint32_t direct,uint32_t playoff,
    uint32_t winner,ExpCePoolSwap *work,uint32_t cap,
    uint32_t *next_members,uint32_t *next_pool)
{
    if(playoff>1u || (!playoff && winner))return EXP_CE_POOL_INVALID;
    return ExpCePool_TransitionN(bottom,complete,members,ranked,nm,pool,np,direct,playoff,
                                 &winner,work,cap,next_members,next_pool);
}
/* Cross-pyramid transaction planner. No country-specific rules, scores,
 * RNG or publication to CE/CAR. Caller provides a complete regular rank,
 * resolved persistent pool roles and certified OG winners, plus the two
 * upper-level transfers. Region input/output buffers must be disjoint.
 * The pool size may vary; total population across all regions is conserved.
 * The additional promotion uses the first unused local standby, or a free
 * standby in another eligible region if none is local. Never take a direct
 * entrant or a playout challenger. Caller supplies eligible regions in
 * persisted CE selection order, not catalogue order. Additional relegation
 * uses the lowest remaining old member. The borrowed club keeps its ID.
 * Conflicting ordinary/upper movements fail closed, not double-counted. */
typedef struct ExpCePoolRegion {
    const uint32_t *members,*ranked,*pool;
    uint32_t nm,np,direct,playoff,winner;
    int complete;
    uint32_t *next_members,*next_pool;
    uint32_t pool_cap,next_np;
} ExpCePoolRegion;

static inline int ExpCePool_Has(const uint32_t *a,uint32_t n,uint32_t id)
{
    uint32_t i;
    for(i=0;i<n;++i)if(a[i]==id)return 1;
    return 0;
}

/* A single promoted/relegated pair, possibly routed to different regions.
 * On WAIT/INVALID no caller output or next_np is modified. */
static inline int ExpCePool_CrossRegion(const uint32_t *upper,uint32_t nu,
    uint32_t promoted,uint32_t relegated,uint32_t from,uint32_t to,
    ExpCePoolRegion *regions,uint32_t nr,uint32_t *next_upper)
{
    uint32_t i,j,k,total=nu,pos=0u,off;
    uint32_t donor=UINT32_MAX,extra_club=0u;
    int q;
    uint32_t *all=NULL,*stage=NULL,*sizes=NULL;
    int rc=EXP_CE_POOL_INVALID;
    if(!upper || !nu || !regions || !nr || !next_upper || from>=nr || to>=nr ||
       !promoted || !relegated || promoted==relegated ||
       !ExpCePool_Has(upper,nu,relegated))return rc;
    for(i=0;i<nr;++i) {
        const ExpCePoolRegion *p=&regions[i];
        if(!p->complete)return EXP_CE_POOL_WAIT;
        if(!p->members || !p->ranked || !p->nm || !p->next_members ||
           (p->np && !p->pool) || (p->pool_cap && !p->next_pool) ||
           p->direct>=p->nm || p->playoff>1u ||
           p->playoff>=p->nm-p->direct || p->np<p->direct+p->playoff ||
           p->nm>UINT32_MAX-total || p->np>UINT32_MAX-total-p->nm)
            return rc;
        total+=p->nm+p->np;
    }
    if(!ExpCePool_Has(regions[from].members,regions[from].nm,promoted))return rc;
#if SIZE_MAX <= UINT32_MAX
    if(total>SIZE_MAX/sizeof *all || nr>SIZE_MAX/sizeof *sizes)return rc;
#endif
    all=malloc((size_t)total*sizeof *all);
    stage=malloc((size_t)total*sizeof *stage);
    sizes=malloc((size_t)nr*sizeof *sizes);
    if(!all || !stage || !sizes)goto done;
    for(i=0;i<nu;++i)all[pos++]=upper[i];
    for(i=0;i<nr;++i) {
        const ExpCePoolRegion *p=&regions[i];
        for(j=0;j<p->nm;++j)all[pos++]=p->members[j];
        for(j=0;j<p->np;++j)all[pos++]=p->pool[j];
    }
    for(i=0;i<total;++i)
        if(!all[i] || ExpCePool_Has(all,i,all[i]))goto done;
    /* Resolve compensation before any staging, so the donor can precede
     * the recipient in the region array. A borrowed club is removed only
     * from the donor's reserve set and inserted in the recipient league. */
    if(from!=to) {
        const ExpCePoolRegion *p=&regions[from];
        j=p->direct+p->playoff;
        if(j<p->np)donor=from;
        else for(i=0;i<nr;++i) {
            const ExpCePoolRegion *candidate=&regions[i];
            if(i!=from && candidate->np>candidate->direct+candidate->playoff) {
                donor=i;break;
            }
        }
        if(donor==UINT32_MAX)goto done;
        p=&regions[donor];
        extra_club=p->pool[p->direct+p->playoff];
    }
    pos=0u;
    for(i=0;i<nu;++i)stage[pos++]=upper[i]==relegated?promoted:upper[i];
    for(i=0;i<nr;++i) {
        const ExpCePoolRegion *p=&regions[i];
        const uint32_t in=(i==to),out=(i==from);
        uint32_t ordinary=0u,up=0u,down=0u,extra_up=0u,extra_down=0u;
        const uint32_t reserve_used=(i==donor);
        uint32_t extra_in=0u,extra_out=0u,nm=0u,np=0u;
        uint32_t *members=stage+pos,*pool;
        ExpCePoolSwap *swaps=NULL;
        if(p->direct>=p->nm || p->playoff>1u ||
           p->playoff>=p->nm-p->direct || p->np<p->direct+p->playoff)
            goto done;
        for(j=0;j<p->nm;++j)
            if(!ExpCePool_Has(p->members,p->nm,p->ranked[j]) ||
               ExpCePool_Has(p->ranked,j,p->ranked[j]))goto done;
        if(p->direct+p->playoff) {
            swaps=malloc((size_t)(p->direct+p->playoff)*sizeof *swaps);
            if(!swaps)goto done;
        }
        q=ExpCePool_Plan(p->ranked,p->nm,p->pool,p->np,p->direct,p->playoff,
            p->winner,swaps,p->direct+p->playoff,&ordinary);
        if(q!=EXP_CE_POOL_READY) {
            free(swaps);
            if(q==EXP_CE_POOL_WAIT)rc=EXP_CE_POOL_WAIT;
            goto done;
        }
        if(ExpCePool_Balance(ordinary,in,out,&up,&down)!=EXP_CE_POOL_READY) {
            free(swaps);goto done;
        }
        extra_up=up-ordinary;extra_down=down-ordinary;
        for(j=0;j<ordinary;++j)
            if(out && swaps[j].relegated==promoted){free(swaps);goto done;}
        if(extra_up) {
            if(!extra_club){free(swaps);goto done;}
            extra_in=extra_club;
        }
        if(extra_down) {
            for(j=p->nm;j>0u;--j) {
                const uint32_t c=p->ranked[j-1u];
                if(out && c==promoted)continue;
                for(k=0;k<ordinary && swaps[k].relegated!=c;++k){}
                if(k==ordinary){extra_out=c;break;}
            }
            if(!extra_out){free(swaps);goto done;}
        }
        if(reserve_used>p->np || extra_down>UINT32_MAX-(p->np-reserve_used)) {
            free(swaps);goto done;
        }
        sizes[i]=p->np-reserve_used+extra_down;
        if(sizes[i]>p->pool_cap || p->nm>total-pos ||
           sizes[i]>total-pos-p->nm){free(swaps);goto done;}
        pool=members+p->nm;
        for(j=0;j<p->nm;++j) {
            uint32_t c=p->members[j];
            if((out && c==promoted) || c==extra_out)continue;
            for(k=0;k<ordinary && swaps[k].relegated!=c;++k){}
            if(k<ordinary)c=swaps[k].promoted;
            members[nm++]=c;
        }
        if(in)members[nm++]=relegated;
        if(extra_in)members[nm++]=extra_in;
        for(j=0;j<p->np;++j) {
            uint32_t c=p->pool[j];
            if(reserve_used && c==extra_club)continue;
            for(k=0;k<ordinary && swaps[k].promoted!=c;++k){}
            if(k<ordinary)c=swaps[k].relegated;
            pool[np++]=c;
        }
        if(extra_out)pool[np++]=extra_out;
        free(swaps);
        if(nm!=p->nm || np!=sizes[i])goto done;
        pos+=nm+np;
    }
    if(pos!=total)goto done;
    for(i=0;i<total;++i)
        if(!stage[i] || ExpCePool_Has(stage,i,stage[i]) ||
           !ExpCePool_Has(all,total,stage[i]))goto done;
    /* Only now publish the complete candidate into caller-owned buffers. */
    for(i=0;i<nu;++i)next_upper[i]=stage[i];
    off=nu;
    for(i=0;i<nr;++i) {
        ExpCePoolRegion *p=&regions[i];
        for(j=0;j<p->nm;++j)p->next_members[j]=stage[off++];
        for(j=0;j<sizes[i];++j)p->next_pool[j]=stage[off++];
        p->next_np=sizes[i];
    }
    rc=EXP_CE_POOL_READY;
done:
    free(all);free(stage);free(sizes);return rc;
}


/* Multi-region extension: the CE supplies resolved promotion/relegation pairs
 * and explicit standby assignments. No choice of a winner, donor or destination
 * is made here. All normal bottom movements are planned exactly once.
 * Output buffers must be disjoint; WAIT/INVALID preserve all caller outputs. */
/* Explicit direct promotion from a real reserve pool rather than an
 * active division. Existing unflagged from values keep their semantics.
 * A caller may use this only for an already certified eligible berth. */
#define EXP_CE_POOL_FROM_RESERVE UINT32_C(0x80000000)
static inline uint32_t ExpCePool_SourceRegion(uint32_t from)
{return from&~EXP_CE_POOL_FROM_RESERVE;}
static inline int ExpCePool_SourceReserve(uint32_t from)
{return (from&EXP_CE_POOL_FROM_RESERVE)!=0u;}
typedef struct ExpCePoolRegionalMove {
    uint32_t promoted,relegated,from,to;
} ExpCePoolRegionalMove;
typedef struct ExpCePoolRegionalReserve {
    uint32_t club,from,to;
} ExpCePoolRegionalReserve;
typedef struct ExpCePoolRegionWork {
    ExpCePoolSwap *swaps;
    uint32_t *drops;
    uint32_t ordinary,in,out,need,drop,received,used,np;
} ExpCePoolRegionWork;

static inline int ExpCePool_MovedUp(const ExpCePoolRegionalMove *moves,uint32_t n,uint32_t club)
{
    uint32_t i;
    for(i=0;i<n;++i)if(moves[i].promoted==club)return 1;
    return 0;
}
static inline int ExpCePool_CrossRegionN(const uint32_t *upper,uint32_t nu,
    const ExpCePoolRegionalMove *moves,uint32_t nmoves,
    const ExpCePoolRegionalReserve *reserves,uint32_t nreserves,
    ExpCePoolRegion *regions,uint32_t nr,const uint32_t *const *winners,
    uint32_t *next_upper)
{
    uint32_t i,j,k,total=nu,pos=0u;
    uint32_t *all=NULL,*stage=NULL;
    ExpCePoolRegionWork *work=NULL;
    int rc=EXP_CE_POOL_INVALID;
    if(!upper || !nu || !regions || !nr || nr>=EXP_CE_POOL_FROM_RESERVE || !next_upper || nmoves>nu ||
       nreserves>nmoves || (nmoves && !moves) || (nreserves && !reserves))return rc;
    for(i=0;i<nr;++i) {
        const ExpCePoolRegion *p=&regions[i];
        if(!p->complete)return EXP_CE_POOL_WAIT;
        if(!p->members || !p->ranked || !p->nm || !p->next_members ||
           (p->np && !p->pool) || (p->pool_cap && !p->next_pool) ||
           p->direct>=p->nm || p->playoff>EXP_CE_POOL_MAX_PLAYOFF ||
           p->playoff>=p->nm-p->direct || p->np<p->direct+p->playoff ||
           (p->playoff>1u && (!winners || !winners[i])) ||
           p->nm>UINT32_MAX-total || p->np>UINT32_MAX-total-p->nm)return rc;
        total+=p->nm+p->np;
    }
#if SIZE_MAX <= UINT32_MAX
    if(total>SIZE_MAX/sizeof *all || nr>SIZE_MAX/sizeof *work)return rc;
#endif
    all=malloc((size_t)total*sizeof *all);
    stage=malloc((size_t)total*sizeof *stage);
    work=calloc(nr,sizeof *work);
    if(!all || !stage || !work)goto done;
    for(i=0;i<nu;++i)all[pos++]=upper[i];
    for(i=0;i<nr;++i) {
        const ExpCePoolRegion *p=&regions[i];
        ExpCePoolRegionWork *w=&work[i];
        const uint32_t *win=winners && winners[i]?winners[i]:&p->winner;
        int q;
        for(j=0;j<p->nm;++j) {
            all[pos++]=p->members[j];
            if(!ExpCePool_Has(p->members,p->nm,p->ranked[j]))goto done;
        }
        for(j=0;j<p->np;++j)all[pos++]=p->pool[j];
        if(p->direct+p->playoff) {
            w->swaps=malloc((size_t)(p->direct+p->playoff)*sizeof *w->swaps);
            if(!w->swaps)goto done;
        }
        q=ExpCePool_PlanN(p->ranked,p->nm,p->pool,p->np,p->direct,p->playoff,
            win,w->swaps,p->direct+p->playoff,&w->ordinary);
        if(q!=EXP_CE_POOL_READY){rc=q;goto done;}
    }
    for(i=0;i<total;++i)if(!all[i] || ExpCePool_Has(all,i,all[i]))goto done;
    for(i=0;i<nmoves;++i) {
        const ExpCePoolRegionalMove *m=&moves[i];
        const uint32_t from=ExpCePool_SourceRegion(m->from);
        if(from>=nr || m->to>=nr || !ExpCePool_Has(upper,nu,m->relegated))goto done;
        for(j=0;j<i;++j)if(moves[j].promoted==m->promoted || moves[j].relegated==m->relegated)goto done;
        if(ExpCePool_SourceReserve(m->from)){
            const ExpCePoolRegion *p=&regions[from];
            for(j=p->direct+p->playoff;j<p->np && p->pool[j]!=m->promoted;++j){}
            if(j==p->np)goto done; /* never steal an ordinary pool entrant */
            ++work[from].used;   /* one fewer reserve, no active vacancy */
        }else{
            if(!ExpCePool_Has(regions[from].members,regions[from].nm,m->promoted))goto done;
            for(j=0;j<work[from].ordinary;++j)if(work[from].swaps[j].relegated==m->promoted)goto done;
            ++work[from].out;
        }
        ++work[m->to].in;
    }
    for(i=0;i<nr;++i) {
        ExpCePoolRegionWork *w=&work[i];
        uint32_t up,down;
        if(ExpCePool_Balance(w->ordinary,w->in,w->out,&up,&down)!=EXP_CE_POOL_READY)goto done;
        w->need=up-w->ordinary;w->drop=down-w->ordinary;
        if(w->drop>regions[i].nm)goto done;
    }
    for(i=0;i<nreserves;++i) {
        const ExpCePoolRegionalReserve *a=&reserves[i];
        const ExpCePoolRegion *p;
        if(a->from>=nr || a->to>=nr)goto done;
        p=&regions[a->from];
        for(j=p->direct+p->playoff;j<p->np && p->pool[j]!=a->club;++j){}
        if(j==p->np || ExpCePool_MovedUp(moves,nmoves,a->club))goto done; /* not an ordinary or direct berth */
        for(j=0;j<i;++j)if(reserves[j].club==a->club)goto done;
        ++work[a->from].used;++work[a->to].received;
    }
    pos=0u;
    for(i=0;i<nu;++i) {
        uint32_t c=upper[i];
        for(j=0;j<nmoves;++j)if(moves[j].relegated==c){c=moves[j].promoted;break;}
        stage[pos++]=c;
    }
    for(i=0;i<nr;++i) {
        const ExpCePoolRegion *p=&regions[i];
        ExpCePoolRegionWork *w=&work[i];
        uint32_t a=0u,b=0u,d=0u,*members,*pool;
        if(w->received!=w->need || w->used>p->np || w->drop>UINT32_MAX-(p->np-w->used))goto done;
        w->np=p->np-w->used+w->drop;
        if(w->np>p->pool_cap || p->nm>total-pos || w->np>total-pos-p->nm)goto done;
        if(w->drop) {
            w->drops=malloc((size_t)w->drop*sizeof *w->drops);
            if(!w->drops)goto done;
        }
        for(j=p->nm;j>0u && d<w->drop;--j) {
            uint32_t c=p->ranked[j-1u];
            if(ExpCePool_MovedUp(moves,nmoves,c))continue;
            for(k=0;k<w->ordinary && w->swaps[k].relegated!=c;++k){}
            if(k==w->ordinary)w->drops[d++]=c;
        }
        if(d!=w->drop)goto done;
        members=stage+pos;pool=members+p->nm;
        for(j=0;j<p->nm;++j) {
            uint32_t c=p->members[j];
            if(ExpCePool_MovedUp(moves,nmoves,c) || ExpCePool_Has(w->drops,w->drop,c))continue;
            for(k=0;k<w->ordinary && w->swaps[k].relegated!=c;++k){}
            if(k<w->ordinary)c=w->swaps[k].promoted;
            if(a>=p->nm)goto done;
            members[a++]=c;
        }
        for(j=0;j<nmoves;++j)if(moves[j].to==i){if(a>=p->nm)goto done;members[a++]=moves[j].relegated;}
        for(j=0;j<nreserves;++j)if(reserves[j].to==i){if(a>=p->nm)goto done;members[a++]=reserves[j].club;}
        for(j=0;j<p->np;++j) {
            uint32_t c=p->pool[j];
            if(ExpCePool_MovedUp(moves,nmoves,c))continue;
            for(k=0;k<nreserves && reserves[k].club!=c;++k){}
            if(k<nreserves)continue;
            for(k=0;k<w->ordinary && w->swaps[k].promoted!=c;++k){}
            if(k<w->ordinary)c=w->swaps[k].relegated;
            if(b>=w->np)goto done;
            pool[b++]=c;
        }
        for(j=0;j<w->drop;++j){if(b>=w->np)goto done;pool[b++]=w->drops[j];}
        if(a!=p->nm || b!=w->np)goto done;
        pos+=a+b;
    }
    if(pos!=total)goto done;
    for(i=0;i<total;++i)if(!stage[i] || ExpCePool_Has(stage,i,stage[i]) || !ExpCePool_Has(all,total,stage[i]))goto done;
    for(i=0;i<nu;++i)next_upper[i]=stage[i];
    pos=nu;
    for(i=0;i<nr;++i) {
        ExpCePoolRegion *p=&regions[i];
        for(j=0;j<p->nm;++j)p->next_members[j]=stage[pos++];
        for(j=0;j<work[i].np;++j)p->next_pool[j]=stage[pos++];
        p->next_np=work[i].np;
    }
    rc=EXP_CE_POOL_READY;
done:
    if(work)for(i=0;i<nr;++i){free(work[i].swaps);free(work[i].drops);}
    free(work);free(all);free(stage);
    return rc;
}


/* Fixed-capacity variant: reuse CrossRegionN's sporting transactions.
 * Private staging permits temporary unequal free-pool sizes; reconstruct
 * the final partition using the immutable real affiliation and stable ID
 * administrative priority. No output published on WAIT or INVALID. */
typedef int (*ExpCePoolHomeRegion)(void *user,uint32_t club,uint32_t *region);
static inline int ExpCePool_FixedClubCmp(const void *a,const void *b)
{
    uint32_t x=*(const uint32_t *)a,y=*(const uint32_t *)b;
    return x<y?-1:x>y?1:0;
}
/* Recover the canonical reserve assignment from the immutable family universe
 * and the current CE memberships of ALL playable tiers. The flattened output
 * is grouped by target capacities, in stable club-key order within each pool.
 * It is exactly the same home-first assignment as CrossRegionFixedN, so the
 * pools need no second persistent membership list. No outputs on failure. */
static inline int ExpCePool_RecoverFixedN(const uint32_t *universe,uint32_t nu,
    const uint32_t *active,uint32_t na,const uint32_t *target,uint32_t nr,
    ExpCePoolHomeRegion home_of,void *user,uint32_t *out,uint32_t cap)
{
    uint32_t *clubs=NULL,*homes=NULL,*assignment=NULL,*stage=NULL;
    uint32_t i,j,n=0u,pos=0u;
    int rc=EXP_CE_POOL_INVALID;
    if(!universe || !active || !na || na>=nu || !target || !nr ||
       !home_of || !out || cap<nu-na)return rc;
    for(i=0u;i<nr;++i){
        if(target[i]>nu-na-n)return rc;
        n+=target[i];
    }
    if(n!=nu-na)return rc;
#if SIZE_MAX <= UINT32_MAX
    if(n>SIZE_MAX/sizeof *clubs)return rc;
#endif
    clubs=malloc((size_t)n*sizeof *clubs);
    homes=malloc((size_t)n*sizeof *homes);
    assignment=malloc((size_t)n*sizeof *assignment);
    stage=malloc((size_t)n*sizeof *stage);
    if(!clubs || !homes || !assignment || !stage)goto done;
    if(ExpCePool_Recover(universe,nu,active,na,clubs,n)!=EXP_CE_POOL_READY)goto done;
    qsort(clubs,n,sizeof *clubs,ExpCePool_FixedClubCmp);
    for(i=0u;i<n;++i)
        if(!home_of(user,clubs[i],&homes[i]) || homes[i]>=nr)goto done;
    if(!ExpCePool_FixedAssign(clubs,homes,n,target,nr,assignment))goto done;
    for(i=0u;i<nr;++i)for(j=0u;j<n;++j)
        if(assignment[j]==i)stage[pos++]=clubs[j];
    if(pos!=n)goto done;
    memcpy(out,stage,(size_t)n*sizeof *out);rc=EXP_CE_POOL_READY;
done:
    free(clubs);free(homes);free(assignment);free(stage);return rc;
}

static inline int ExpCePool_CrossRegionFixedN(const uint32_t *upper,uint32_t nu,
    const ExpCePoolRegionalMove *moves,uint32_t nmoves,
    const ExpCePoolRegionalReserve *reserves,uint32_t nreserves,
    ExpCePoolRegion *regions,uint32_t nr,const uint32_t *const *winners,
    const uint32_t *target,ExpCePoolHomeRegion home_of,void *user,
    uint32_t *next_upper)
{
    ExpCePoolRegion *work=NULL;
    uint32_t *up=NULL,*clubs=NULL,*homes=NULL,*assignment=NULL,*used=NULL;
    uint32_t i,j,nfree=0u,want=0u,pos=0u;
    int rc=EXP_CE_POOL_INVALID;
    if(!upper || !nu || !regions || !nr || !target || !home_of || !next_upper)return rc;
    for(i=0u;i<nr;++i) {
        const ExpCePoolRegion *p=&regions[i];
        if(!p->complete)return EXP_CE_POOL_WAIT;
        if(!p->nm || !p->next_members || target[i]>p->pool_cap ||
           (target[i] && !p->next_pool) || p->np>UINT32_MAX-nfree ||
           target[i]>UINT32_MAX-want)return rc;
        nfree+=p->np;want+=target[i];
    }
    if(!nfree || nfree!=want)return rc;
#if SIZE_MAX <= UINT32_MAX
    if(nr>SIZE_MAX/sizeof *work || nr>SIZE_MAX/sizeof *used ||
       nu>SIZE_MAX/sizeof *up || nfree>SIZE_MAX/sizeof *clubs)return rc;
#endif
    work=(ExpCePoolRegion *)calloc(nr,sizeof *work);
    up=(uint32_t *)malloc((size_t)nu*sizeof *up);
    clubs=(uint32_t *)malloc((size_t)nfree*sizeof *clubs);
    homes=(uint32_t *)malloc((size_t)nfree*sizeof *homes);
    assignment=(uint32_t *)malloc((size_t)nfree*sizeof *assignment);
    used=(uint32_t *)calloc(nr,sizeof *used);
    if(!work || !up || !clubs || !homes || !assignment || !used)goto done;
    for(i=0u;i<nr;++i) {
#if SIZE_MAX <= UINT32_MAX
        if(regions[i].nm>SIZE_MAX/sizeof *up)goto done;
#endif
        work[i]=regions[i];
        work[i].next_members=(uint32_t *)malloc((size_t)work[i].nm*sizeof *up);
        work[i].next_pool=(uint32_t *)malloc((size_t)nfree*sizeof *up);
        work[i].pool_cap=nfree;
        if(!work[i].next_members || !work[i].next_pool)goto done;
    }
    rc=ExpCePool_CrossRegionN(upper,nu,moves,nmoves,reserves,nreserves,
                            work,nr,winners,up);
    if(rc!=EXP_CE_POOL_READY)goto done;
    rc=EXP_CE_POOL_INVALID;
    for(i=0u;i<nr;++i) {
        if(work[i].next_np>nfree-pos)goto done;
        for(j=0u;j<work[i].next_np;++j)clubs[pos++]=work[i].next_pool[j];
    }
    if(pos!=nfree)goto done;
    qsort(clubs,nfree,sizeof *clubs,ExpCePool_FixedClubCmp);
    for(i=0u;i<nfree;++i)
        if(!home_of(user,clubs[i],&homes[i]) || homes[i]>=nr)goto done;
    if(!ExpCePool_FixedAssign(clubs,homes,nfree,target,nr,assignment))goto done;
    memcpy(next_upper,up,(size_t)nu*sizeof *up);
    for(i=0u;i<nr;++i) {
        memcpy(regions[i].next_members,work[i].next_members,(size_t)work[i].nm*sizeof *up);
        regions[i].next_np=target[i];
    }
    for(i=0u;i<nfree;++i) {
        j=assignment[i];regions[j].next_pool[used[j]++]=clubs[i];
    }
    rc=EXP_CE_POOL_READY;
done:
    if(work)for(i=0u;i<nr;++i){free(work[i].next_members);free(work[i].next_pool);}
    free(work);free(up);free(clubs);free(homes);free(assignment);free(used);
    return rc;
}

/* Resolve destinations and standby assignments for a batch of already decided
 * exchanges. The caller supplies eligible regions in persistent priority order,
 * fixed routes (or UINT32_MAX for a flexible club) and donor eligibility.
 * First count ALL departures and fixed arrivals, then assign flexible arrivals
 * in the caller's durable order to the largest net vacancy. Equal vacancies
 * retain the supplied region order (administrative, never a sporting tie).
 * Local standby is exhausted before a different eligible donor is considered.
 * No result, roster or persistent state is written here. */
static inline int ExpCePool_ResolveRoutes(const ExpCePoolRegionalMove *input,
    uint32_t nmoves,const ExpCePoolRegion *regions,uint32_t nr,
    const uint8_t *flex_eligible,const uint8_t *donor_eligible,
    ExpCePoolRegionalMove *moves,ExpCePoolRegionalReserve *reserves,
    uint32_t reserve_cap,uint32_t *nreserves)
{
    uint32_t i,j,k,n=0u;
    int rc=EXP_CE_POOL_INVALID;
    int64_t *vac=NULL;
    uint32_t *used=NULL;
    ExpCePoolRegionalMove *m=NULL;
    ExpCePoolRegionalReserve *rs=NULL;
    if(!regions || !nr || nr>=EXP_CE_POOL_FROM_RESERVE || !nreserves || (nmoves && (!input || !moves)) ||
       (reserve_cap && !reserves))return rc;
#if SIZE_MAX <= UINT32_MAX
    if(nr>SIZE_MAX/sizeof *vac || nr>SIZE_MAX/sizeof *used ||
       nmoves>SIZE_MAX/sizeof *m || nmoves>SIZE_MAX/sizeof *rs)return rc;
#endif
    vac=calloc(nr,sizeof *vac);used=calloc(nr,sizeof *used);
    if(nmoves){m=malloc((size_t)nmoves*sizeof *m);rs=malloc((size_t)nmoves*sizeof *rs);}
    if(!vac || !used || (nmoves && (!m || !rs)))goto done;
    for(i=0;i<nr;++i){
        const ExpCePoolRegion *p=&regions[i];
        if(!p->complete){rc=EXP_CE_POOL_WAIT;goto done;}
        if(!p->members || !p->ranked || !p->nm || (p->np && !p->pool) ||
           p->direct>=p->nm || p->playoff>=p->nm-p->direct ||
           p->np<p->direct+p->playoff)goto done;
        used[i]=p->direct+p->playoff;
    }
    for(i=0;i<nmoves;++i){
        const uint32_t from=ExpCePool_SourceRegion(input[i].from);
        m[i]=input[i];
        if(!m[i].promoted || !m[i].relegated || from>=nr ||
           (m[i].to!=UINT32_MAX && m[i].to>=nr))goto done;
        for(j=0;j<i;++j)if(m[j].promoted==m[i].promoted || m[j].relegated==m[i].relegated)goto done;
        if(ExpCePool_SourceReserve(m[i].from)){
            const ExpCePoolRegion *p=&regions[from];
            for(j=p->direct+p->playoff;j<p->np && p->pool[j]!=m[i].promoted;++j){}
            if(j==p->np)goto done;
        }else{
            if(!ExpCePool_Has(regions[from].members,regions[from].nm,m[i].promoted))goto done;
            ++vac[from];
        }
        if(m[i].to!=UINT32_MAX)--vac[m[i].to];
    }
    for(i=0;i<nmoves;++i)if(m[i].to==UINT32_MAX){
        uint32_t best=UINT32_MAX;
        if(!flex_eligible)goto done;
        for(j=0;j<nr;++j)if(flex_eligible[j] && (best==UINT32_MAX || vac[j]>vac[best]))best=j;
        if(best==UINT32_MAX)goto done;
        m[i].to=best;--vac[best];
    }
    /* Allocate every local requirement first so borrowing cannot steal a
     * later region's own standby. Ordinary entrants/challengers stay reserved. */
    for(i=0;i<nr;++i)while(vac[i]>0 && used[i]<regions[i].np){
        if(ExpCePool_MovedUp(m,nmoves,regions[i].pool[used[i]])){++used[i];continue;}
        if(n>=nmoves || n>=reserve_cap)goto done;
        rs[n++]=(ExpCePoolRegionalReserve){regions[i].pool[used[i]++],i,i};--vac[i];
    }
    for(i=0;i<nr;++i)while(vac[i]>0){
        if(!donor_eligible)goto done;
        for(j=0;j<nr;++j)if(j!=i && donor_eligible[j]){
            while(used[j]<regions[j].np && ExpCePool_MovedUp(m,nmoves,regions[j].pool[used[j]]))++used[j];
            if(used[j]<regions[j].np)break;
        }
        if(j==nr || n>=nmoves || n>=reserve_cap)goto done;
        rs[n++]=(ExpCePoolRegionalReserve){regions[j].pool[used[j]++],j,i};--vac[i];
    }
    for(i=0;i<n;++i){
        if(!rs[i].club)goto done;
        for(k=0;k<i;++k)if(rs[k].club==rs[i].club)goto done;
    }
    if(nmoves)memcpy(moves,m,(size_t)nmoves*sizeof *m);
    if(n)memcpy(reserves,rs,(size_t)n*sizeof *rs);
    *nreserves=n;rc=EXP_CE_POOL_READY;
done:
    free(vac);free(used);free(m);free(rs);return rc;
}

/* One independent path supplies its final winner/loser and the already
 * decided upper-v-lower playoff. direct_drop and opponent are supplied from
 * the certified upper regular table. Route values are indexed by upper
 * membership, not by national affiliation or display name. A flexible
 * destination is UINT32_MAX. Never turn an unresolved playoff into a result. */
typedef struct ExpCePoolPromotionPath {
    uint32_t winner,runner,direct_drop,opponent,playoff_winner;
} ExpCePoolPromotionPath;
static inline int ExpCePool_PromotionMoves(const uint32_t *upper,const uint32_t *routes,uint32_t nu,
    const ExpCePoolRegion *regions,uint32_t nr,const ExpCePoolPromotionPath *paths,uint32_t np,
    ExpCePoolRegionalMove *out,uint32_t cap,uint32_t *count)
{
    uint32_t i,j,k,n=0u;
    int rc=EXP_CE_POOL_INVALID;
    ExpCePoolRegionalMove *work=NULL;
    if(!upper || !routes || !nu || !regions || !nr || !paths || !np || !out || !count || np>nu/2u)return rc;
#if SIZE_MAX <= UINT32_MAX
    if(np>SIZE_MAX/2u/sizeof *work)return rc;
#endif
    work=malloc((size_t)np*2u*sizeof *work);if(!work)return rc;
    for(i=0;i<nu;++i){
        if(!upper[i] || (routes[i]!=UINT32_MAX && routes[i]>=nr))goto done;
        for(j=0;j<i;++j)if(upper[i]==upper[j])goto done;
    }
    for(i=0;i<nr;++i)if(!regions[i].complete){rc=EXP_CE_POOL_WAIT;goto done;}
    for(i=0;i<np;++i){
        const ExpCePoolPromotionPath *p=&paths[i];
        uint32_t lower[2]={p->winner,p->runner},old[2]={p->direct_drop,p->opponent};
        if(!lower[0] || !lower[1] || lower[0]==lower[1] || !old[0] || !old[1] || old[0]==old[1])goto done;
        for(j=0;j<i;++j){
            const ExpCePoolPromotionPath *q=&paths[j];
            if(lower[0]==q->winner || lower[0]==q->runner || lower[1]==q->winner || lower[1]==q->runner ||
               old[0]==q->direct_drop || old[0]==q->opponent || old[1]==q->direct_drop || old[1]==q->opponent)goto done;
        }
        if(!p->playoff_winner){rc=EXP_CE_POOL_WAIT;goto done;}
        if(p->playoff_winner!=p->runner && p->playoff_winner!=p->opponent)goto done;
        for(j=0;j<2u;++j){
            uint32_t from=UINT32_MAX,to;
            if(ExpCePool_Has(upper,nu,lower[j]))goto done;
            for(k=0;k<nr;++k){
                if(!regions[k].members || !regions[k].nm)goto done;
                if(ExpCePool_Has(regions[k].members,regions[k].nm,lower[j])){
                    if(from!=UINT32_MAX)goto done;
                    from=k;
                }
            }
            if(from==UINT32_MAX)goto done;
            for(k=0;k<nu && upper[k]!=old[j];++k){}
            if(k==nu)goto done;
            to=routes[k];
            if(j==1u && p->playoff_winner==p->opponent)continue;
            if(n>=cap)goto done;
            work[n++]=(ExpCePoolRegionalMove){lower[j],old[j],from,to};
        }
    }
    memcpy(out,work,(size_t)n*sizeof *out);*count=n;rc=EXP_CE_POOL_READY;
done:
    free(work);return rc;
}


/* Compose the upper exchange and the regional/bottom transaction using the
 * same original membership snapshot. Both boundaries must be resolved by
 * CE before calling. A promoted middle member cannot also be relegated
 * from the middle; a newly arriving member cannot move twice in one edition.
 * No persistent writer: the caller receives one complete successor candidate.
 * All output buffers must be disjoint, with capacity as declared. */
static inline int ExpCePool_PyramidFixedN(
    const uint32_t *top,uint32_t nt,const uint32_t *middle,uint32_t nm,
    int top_complete,int middle_complete,
    const ExpCePoolSwap *top_moves,uint32_t ntmoves,
    const ExpCePoolRegionalMove *moves,uint32_t nmoves,
    const ExpCePoolRegionalReserve *reserves,uint32_t nreserves,
    ExpCePoolRegion *regions,uint32_t nr,const uint32_t *const *winners,
    const uint32_t *target,ExpCePoolHomeRegion home_of,void *user,
    uint32_t *next_top,uint32_t *next_middle)
{
    ExpCePoolRegion *work=NULL;
    uint32_t *st=NULL,*sm=NULL;
    uint32_t i,j,k;
    int rc=EXP_CE_POOL_INVALID;
    if(!top || !nt || !middle || !nm || !regions || !nr || !target ||
       !home_of || !next_top || !next_middle || ntmoves>nt || ntmoves>nm ||
       (ntmoves && !top_moves) || (nmoves && !moves))return rc;
    if(!top_complete || !middle_complete)return EXP_CE_POOL_WAIT;
    for(i=0u;i<nr;++i) {
        const ExpCePoolRegion *r=&regions[i];
        if(!r->complete)return EXP_CE_POOL_WAIT;
        if(!r->members || !r->nm || !r->next_members ||
           (r->np && !r->pool) || target[i]>r->pool_cap ||
           (target[i] && !r->next_pool))return rc;
    }
    for(i=0u;i<nt;++i) {
        const uint32_t c=top[i];
        if(!c || ExpCePool_Has(top,i,c) || ExpCePool_Has(middle,nm,c))return rc;
        for(j=0u;j<nr;++j)
            if(ExpCePool_Has(regions[j].members,regions[j].nm,c) ||
               ExpCePool_Has(regions[j].pool,regions[j].np,c))return rc;
    }
    for(i=0u;i<ntmoves;++i) {
        const ExpCePoolSwap *s=&top_moves[i];
        if(!s->promoted || !s->relegated)return EXP_CE_POOL_WAIT;
        if(!ExpCePool_Has(top,nt,s->relegated) ||
           !ExpCePool_Has(middle,nm,s->promoted))return rc;
        for(j=0u;j<i;++j)
            if(top_moves[j].promoted==s->promoted ||
               top_moves[j].relegated==s->relegated)return rc;
        for(j=0u;j<nmoves;++j)
            if(moves[j].relegated==s->promoted)return rc;
    }
#if SIZE_MAX <= UINT32_MAX
    if(nt>SIZE_MAX/sizeof *st || nm>SIZE_MAX/sizeof *sm ||
       nr>SIZE_MAX/sizeof *work)return rc;
#endif
    st=malloc((size_t)nt*sizeof *st);
    sm=malloc((size_t)nm*sizeof *sm);
    work=calloc(nr,sizeof *work);
    if(!st || !sm || !work)goto done;
    for(i=0u;i<nr;++i) {
#if SIZE_MAX <= UINT32_MAX
        if(regions[i].nm>SIZE_MAX/sizeof *sm || target[i]>SIZE_MAX/sizeof *sm)goto done;
#endif
        work[i]=regions[i];
        work[i].next_members=malloc((size_t)work[i].nm*sizeof *sm);
        work[i].next_pool=target[i]?malloc((size_t)target[i]*sizeof *sm):NULL;
        work[i].pool_cap=target[i];
        if(!work[i].next_members || (target[i] && !work[i].next_pool))goto done;
    }
    rc=ExpCePool_CrossRegionFixedN(middle,nm,moves,nmoves,reserves,nreserves,
                                  work,nr,winners,target,home_of,user,sm);
    if(rc!=EXP_CE_POOL_READY)goto done;
    rc=EXP_CE_POOL_INVALID;
    memcpy(st,top,(size_t)nt*sizeof *st);
    for(i=0u;i<ntmoves;++i) {
        for(j=0u;j<nt && st[j]!=top_moves[i].relegated;++j){}
        for(k=0u;k<nm && sm[k]!=top_moves[i].promoted;++k){}
        if(j==nt || k==nm)goto done;
        st[j]=top_moves[i].promoted;
        sm[k]=top_moves[i].relegated;
    }
    /* CrossRegionFixedN proves uniqueness/conservation in its universe.
     * Top was disjoint; exchanges above preserve that proof for all tiers. */
    memcpy(next_top,st,(size_t)nt*sizeof *st);
    memcpy(next_middle,sm,(size_t)nm*sizeof *sm);
    for(i=0u;i<nr;++i) {
        memcpy(regions[i].next_members,work[i].next_members,
               (size_t)work[i].nm*sizeof *sm);
        if(target[i])memcpy(regions[i].next_pool,work[i].next_pool,
                            (size_t)target[i]*sizeof *sm);
        regions[i].next_np=work[i].next_np;
    }
    rc=EXP_CE_POOL_READY;
done:
    if(work)for(i=0u;i<nr;++i){free(work[i].next_members);free(work[i].next_pool);}
    free(work);free(st);free(sm);return rc;
}


/* Select one drop by exact multi-season points/game, then one by annual
 * points, excluding the first club. Inputs are complete CE table witnesses
 * for the current membership, not another standing or result writer.
 * decider_* is the certified loser of the relevant sporting decider (zero
 * while unresolved). Never use display order or rounded averages as a tie
 * breaker. Both drops are staged together; WAIT/INVALID leave out unchanged. */
typedef struct ExpCePoolAverageRow {
    uint32_t club,points,played,annual_points;
} ExpCePoolAverageRow;
/* Exact multi-year averages, worst first. Equal fractions share a class;
 * input order inside an equal class is NOT a sporting decision. Output
 * indices/classes are written only after validating every input row. */
static inline int ExpCePool_AverageOrder(const ExpCePoolAverageRow *rows,
    uint32_t n,uint32_t *order,int64_t *classes)
{
    uint32_t i,j;
    if(!rows || !n || !order || !classes)return EXP_CE_POOL_INVALID;
    for(i=0u;i<n;++i){
        if(!rows[i].club || !rows[i].played || rows[i].annual_points>rows[i].points)
            return EXP_CE_POOL_INVALID;
        for(j=0u;j<i;++j)if(rows[j].club==rows[i].club)return EXP_CE_POOL_INVALID;
    }
    for(i=0u;i<n;++i){
        j=i;
        while(j && (uint64_t)rows[order[j-1u]].points*rows[i].played>
                    (uint64_t)rows[i].points*rows[order[j-1u]].played){
            order[j]=order[j-1u];--j;
        }
        order[j]=i;
    }
    classes[0]=0;
    for(i=1u;i<n;++i){
        const ExpCePoolAverageRow *a=&rows[order[i-1u]],*b=&rows[order[i]];
        classes[i]=classes[i-1u]+((uint64_t)a->points*b->played!=(uint64_t)b->points*a->played);
    }
    return EXP_CE_POOL_READY;
}

/* Conditional extra berth: ordinary winners are already certified by CE.
 * The due flag must come from the source competition's edition cycle, NOT
 * another clock. In a due year replace exactly the loser of the two-branch
 * playoff with the separately verified real representative club. This is
 * selection only: actual membership, affiliation, licence, source edition
 * and pool/rollover must be checked by the existing CE transaction. */
static inline int ExpCePool_ConditionalPromotions(const uint32_t *ordinary,
    uint32_t n,uint32_t a,uint32_t b,int due,int source_complete,
    uint32_t representative,uint32_t playoff_winner,uint32_t *out)
{
    uint32_t i,j,loser=UINT32_MAX;
    if(!ordinary || !out || n<2u || a>=n || b>=n || a==b ||
       (due!=0 && due!=1) || (source_complete!=0 && source_complete!=1))
        return EXP_CE_POOL_INVALID;
    for(i=0u;i<n;++i){
        if(!ordinary[i])return EXP_CE_POOL_INVALID;
        for(j=0u;j<i;++j)if(ordinary[j]==ordinary[i])return EXP_CE_POOL_INVALID;
        if(due && representative && ordinary[i]==representative)return EXP_CE_POOL_INVALID;
    }
    if(!due){
        if(representative || playoff_winner || source_complete)return EXP_CE_POOL_INVALID;
    }else{
        if(!source_complete || !representative || !playoff_winner)return EXP_CE_POOL_WAIT;
        if(playoff_winner==ordinary[a])loser=b;
        else if(playoff_winner==ordinary[b])loser=a;
        else return EXP_CE_POOL_INVALID;
    }
    for(i=0u;i<n;++i)out[i]=i==loser?representative:ordinary[i];
    return EXP_CE_POOL_READY;
}

static inline int ExpCePool_AverageAnnualDrops(const ExpCePoolAverageRow *rows,
    uint32_t n,int complete,uint32_t decider_average,uint32_t decider_annual,
    uint32_t out[2])
{
    uint32_t i,j,a=0u,b=0u,na=0u,nb=0u,first=0u,second=0u;
    if(!rows || !out || n<3u)return EXP_CE_POOL_INVALID;
    if(!complete)return EXP_CE_POOL_WAIT;
    for(i=0u;i<n;++i) {
        if(!rows[i].club || !rows[i].played || rows[i].annual_points>rows[i].points)
            return EXP_CE_POOL_INVALID;
        for(j=0u;j<i;++j)if(rows[j].club==rows[i].club)return EXP_CE_POOL_INVALID;
        if((uint64_t)rows[i].points*rows[a].played <
           (uint64_t)rows[a].points*rows[i].played)a=i;
    }
    for(i=0u;i<n;++i)
        if((uint64_t)rows[i].points*rows[a].played ==
           (uint64_t)rows[a].points*rows[i].played) {
            ++na;if(rows[i].club==decider_average)first=decider_average;
        }
    if(na==1u) {
        if(decider_average)return EXP_CE_POOL_INVALID;
        first=rows[a].club;
    } else {
        if(!decider_average)return EXP_CE_POOL_WAIT;
        if(!first)return EXP_CE_POOL_INVALID;
    }
    for(i=0u;i<n;++i)if(rows[i].club!=first) {
        if(!nb || rows[i].annual_points<rows[b].annual_points){b=i;nb=1u;}
        else if(rows[i].annual_points==rows[b].annual_points)++nb;
    }
    if(nb==1u) {
        if(decider_annual)return EXP_CE_POOL_INVALID;
        second=rows[b].club;
    } else {
        if(!decider_annual)return EXP_CE_POOL_WAIT;
        for(i=0u;i<n;++i)if(rows[i].club!=first && rows[i].club==decider_annual &&
            rows[i].annual_points==rows[b].annual_points)second=decider_annual;
        if(!second)return EXP_CE_POOL_INVALID;
    }
    out[0]=first;out[1]=second;
    return EXP_CE_POOL_READY;
}

#endif
