/* SWOS Expanded — Fase 2 standings and knockout decisions (see header). */
#include "expanded_ce_table.h"
#include <stdlib.h>
#include <string.h>
#define EXP_CE_OPENING_STAGE EXP_CE_STAGE(0u,1u)
#define EXP_CE_OPENING_CAP 64u

typedef struct HistoryRule {
    ExpandedEditionKey edition;
    uint32_t stage,carry_stage,played,count;
    ExpCeInitialDeduction *deductions;
} HistoryRule;
static HistoryRule *s_history;
static uint32_t s_history_n;
static void raw_cache_clear(void);
void ExpCeTable_HistoryReset(void)
{
    uint32_t i;
    raw_cache_clear();
    for(i=0;i<s_history_n;++i)free(s_history[i].deductions);
    free(s_history);s_history=NULL;s_history_n=0;
}
static const HistoryRule *history_find(ExpandedEditionKey edition,uint32_t stage)
{
    uint32_t i;
    for(i=0;i<s_history_n;++i)
        if(s_history[i].stage==stage && ExpandedEditionKey_Equal(s_history[i].edition,edition))
            return &s_history[i];
    return NULL;
}
int ExpCeTable_HistoryAddStage(ExpandedEditionKey edition,uint32_t stage,
    uint32_t carry_stage,uint32_t played,const ExpCeInitialDeduction *deductions,uint32_t count)
{
    HistoryRule *rules;
    ExpCeInitialDeduction *copy=NULL;
    uint32_t i,j;
    if((count&&!deductions) || !EXP_CE_STAGE_GROUP(stage) ||
       EXP_CE_STAGE_GROUP(stage)==EXP_CE_KO_GROUP || history_find(edition,stage))return 0;
    if(EXP_CE_STAGE_GROUP(stage)==EXP_CE_CROSS_GROUP && (carry_stage || count))return 0;
    if(carry_stage && (EXP_CE_STAGE_GROUP(stage)>2u ||
       carry_stage!=EXP_CE_STAGE(EXP_CE_STAGE_PHASE(stage),EXP_CE_CROSS_GROUP)))return 0;
    if(!carry_stage && EXP_CE_STAGE_GROUP(stage)!=EXP_CE_CROSS_GROUP && !played)return 0;
    for(i=0;i<count;++i){
        if(!deductions[i].club||!deductions[i].points)return 0;
        uint32_t q;
        for(j=0;j<i;++j)if(deductions[j].club==deductions[i].club)return 0;
        for(q=0;q<s_history_n;++q)
            if(ExpandedEditionKey_Equal(s_history[q].edition,edition))
                for(j=0;j<s_history[q].count;++j)
                    if(s_history[q].deductions[j].club==deductions[i].club)return 0;
    }
    if(count){
        copy=(ExpCeInitialDeduction *)malloc((size_t)count*sizeof *copy);
        if(!copy)return 0;
        memcpy(copy,deductions,(size_t)count*sizeof *copy);
    }
    rules=(HistoryRule *)realloc(s_history,(size_t)(s_history_n+1u)*sizeof *rules);
    if(!rules){free(copy);return 0;}
    s_history=rules;
    s_history[s_history_n++]=(HistoryRule){edition,stage,carry_stage,played,count,copy};
    return 1;
}
int ExpCeTable_HistoryAdd(ExpandedEditionKey edition,uint32_t played,
    const ExpCeInitialDeduction *deductions,uint32_t count)
{
    return ExpCeTable_HistoryAddStage(edition,1u,0u,played,deductions,count);
}
/* All ordinary group witnesses belong to the same immutable START seed. */
int ExpCeTable_HistoryAddGroups(ExpandedEditionKey edition,uint32_t groups,
    const uint32_t *played,const ExpCeInitialDeduction *const *deductions,const uint32_t *counts)
{
    const uint32_t old=s_history_n;
    uint32_t g;
    if(!groups || groups>=EXP_CE_CROSS_GROUP || !played || !deductions || !counts)return 0;
    for(g=0u;g<groups;++g)
        if(!ExpCeTable_HistoryAddStage(edition,g+1u,0u,played[g],deductions[g],counts[g])) {
            while(s_history_n>old)free(s_history[--s_history_n].deductions);
            return 0;
        }
    return 1;
}
/* Publish all three immutable witnesses or none. */
int ExpCeTable_HistoryAddJoint(ExpandedEditionKey edition,const uint32_t played[3],
    const ExpCeInitialDeduction *a,uint32_t na,const ExpCeInitialDeduction *b,uint32_t nb)
{
    const uint32_t old=s_history_n;
    if(!played)return 0;
    if(ExpCeTable_HistoryAddStage(edition,1u,EXP_CE_CROSS_GROUP,played[0],a,na) &&
       ExpCeTable_HistoryAddStage(edition,2u,EXP_CE_CROSS_GROUP,played[1],b,nb) &&
       ExpCeTable_HistoryAddStage(edition,EXP_CE_CROSS_GROUP,0u,played[2],NULL,0u))return 1;
    while(s_history_n>old)free(s_history[--s_history_n].deductions);
    return 0;
}
void ExpCeTable_SnapshotWrite(ExpCeSnapBuf *b)
{
    uint32_t i;
    ExpCeSnap_PutU32(b,s_history_n);
    for(i=0u;i<s_history_n;++i) {
        const HistoryRule *h=&s_history[i];
        ExpCeSnap_PutU32(b,h->edition.competition.world);
        ExpCeSnap_PutU32(b,h->edition.competition.stable_competition);
        ExpCeSnap_PutI32(b,h->edition.start_day);
        ExpCeSnap_PutU16(b,h->edition.sequence);
        ExpCeSnap_PutU32(b,h->stage);
        ExpCeSnap_PutU32(b,h->carry_stage);
        ExpCeSnap_PutU32(b,h->played);
        ExpCeSnap_PutU32(b,h->count);
        if(h->count)ExpCeSnap_Put(b,h->deductions,(size_t)h->count*sizeof *h->deductions);
    }
}
int ExpCeTable_SnapshotRead(ExpCeSnapRd *r)
{
    uint32_t n,i;
    ExpCeTable_HistoryReset();
    if(!ExpCeSnap_GetU32(r,&n) || n>1000000u){ExpCeTable_HistoryReset();return 0;}
    for(i=0u;i<n;++i) {
        ExpandedEditionKey ed={0};
        uint32_t w=0u,comp=0u,stage=0u,carry=0u,played=0u,count=0u;
        int32_t start=0;
        uint16_t seq=0u;
        ExpCeInitialDeduction *ded=NULL;
        if(!ExpCeSnap_GetU32(r,&w) || !ExpCeSnap_GetU32(r,&comp) ||
           !ExpCeSnap_GetI32(r,&start) || !ExpCeSnap_GetU16(r,&seq) ||
           !ExpCeSnap_GetU32(r,&stage) || !ExpCeSnap_GetU32(r,&carry) ||
           !ExpCeSnap_GetU32(r,&played) || !ExpCeSnap_GetU32(r,&count))goto bad;
        if(count) {
            if(count>4096u)goto bad;
            ded=(ExpCeInitialDeduction *)malloc((size_t)count*sizeof *ded);
            if(!ded)goto bad;
            if(!ExpCeSnap_Get(r,ded,(size_t)count*sizeof *ded)){free(ded);goto bad;}
        }
        ed.competition.world=(uint16_t)w;
        ed.competition.stable_competition=comp;
        ed.start_day=start;ed.sequence=seq;
        if(!ExpCeTable_HistoryAddStage(ed,stage,carry,played,ded,count)){free(ded);goto bad;}
        free(ded);
    }
    return !r->bad;
bad:
    ExpCeTable_HistoryReset();
    return 0;
}
static ExpCeAccessRank s_access;
static ExpCeDisciplineOf s_disc;
static void *s_hook_user;
static ExpCeOpeningRules s_opening;
void ExpCeTable_SetOpeningHook(ExpCeOpeningRules rules){s_opening=rules;}
static ExpCeDisciplineOf s_reds;
void ExpCeTable_SetRedsHook(ExpCeDisciplineOf reds){s_reds=reds;}
static ExpCeDisciplineOf s_youth;
void ExpCeTable_SetYouthHook(ExpCeDisciplineOf youth){s_youth=youth;}
void ExpCeTable_SetHooks(ExpCeAccessRank access,ExpCeDisciplineOf discipline,void *user)
{s_access=access;s_disc=discipline;s_hook_user=user;}
static ExpCeAccessRank s_interim;
void ExpCeTable_SetInterimHook(ExpCeAccessRank interim){s_interim=interim;}
static ExpCeAutoWins s_auto_wins;
void ExpCeTable_SetAutoWinsHook(ExpCeAutoWins auto_wins){s_auto_wins=auto_wins;}
static ExpCeAccessRank s_fifa;
void ExpCeTable_SetFifaHook(ExpCeAccessRank fifa){s_fifa=fifa;}
/* v00.13.376 stage rows: only the fixtures of one (edition, stage), in
 * registry order, instead of a scan of the whole world registry */
static ExpCeStageRows s_rows;
void ExpCeTable_SetRowsHook(ExpCeStageRows rows){s_rows=rows;}
typedef struct TbRows { uint32_t *pos; uint32_t n; int idx; uint32_t buf[256]; } TbRows;
typedef struct TbPosCache {
    uint8_t used;
    const ExpandedUniversalRegistry *r;
    uint64_t rev;
    uint32_t fixture_count,stage,n,last_use;
    ExpandedEditionKey edition;
    ExpCeStageRows hook;
    uint32_t *pos;
} TbPosCache;
#define TB_POS_CACHE_SLOTS 12u
static TbPosCache s_pos_cache[TB_POS_CACHE_SLOTS];
static uint32_t s_pos_cache_seq;
static int s_pos_cache_bypass;
static void tb_pos_cache_clear(void)
{
    uint32_t k;
    for(k=0u;k<TB_POS_CACHE_SLOTS;++k)free(s_pos_cache[k].pos);
    memset(s_pos_cache,0,sizeof s_pos_cache);
    s_pos_cache_seq=0u;
}
static TbPosCache *tb_pos_cache_find(const ExpandedUniversalRegistry *r,ExpandedEditionKey ed,
    uint32_t stage)
{
    uint32_t k;
    if(!r || !r->position_revision)return NULL;
    for(k=0u;k<TB_POS_CACHE_SLOTS;++k) {
        const TbPosCache *c=&s_pos_cache[k];
        if(c->used && c->r==r && c->rev==r->position_revision &&
           c->fixture_count==r->fixture_count && c->stage==stage && c->hook==s_rows &&
           ExpandedEditionKey_Equal(c->edition,ed))return &s_pos_cache[k];
    }
    return NULL;
}
static void tb_pos_cache_store(const ExpandedUniversalRegistry *r,ExpandedEditionKey ed,
    uint32_t stage,const uint32_t *pos,uint32_t n)
{
    uint32_t k,best=0u;
    TbPosCache *c;
    if(!r || !r->position_revision)return;
    for(k=0u;k<TB_POS_CACHE_SLOTS;++k)
        if(!s_pos_cache[k].used){best=k;break;}
    if(k==TB_POS_CACHE_SLOTS) {
        for(k=1u;k<TB_POS_CACHE_SLOTS;++k)
            if(s_pos_cache[k].last_use<s_pos_cache[best].last_use)best=k;
    }
    c=&s_pos_cache[best];
    free(c->pos);memset(c,0,sizeof *c);
    if(n) {
        c->pos=(uint32_t *)malloc((size_t)n*sizeof *c->pos);
        if(!c->pos)return;
        memcpy(c->pos,pos,(size_t)n*sizeof *c->pos);
    }
    c->r=r;c->rev=r->position_revision;c->fixture_count=r->fixture_count;
    c->edition=ed;c->stage=stage;c->n=n;c->hook=s_rows;c->used=1u;
    c->last_use=++s_pos_cache_seq;
}
static void tb_rows(const ExpandedUniversalRegistry *r,ExpandedEditionKey ed,uint32_t stage,TbRows *t)
{
    uint32_t n=0u,k;
    TbPosCache *pc=s_pos_cache_bypass?NULL:tb_pos_cache_find(r,ed,stage);
    t->idx=0;t->pos=t->buf;t->n=0u;
    if(pc) {
        if(pc->n>256u) {
            uint32_t *p=(uint32_t *)malloc((size_t)pc->n*sizeof *p);
            if(!p)return;
            memcpy(p,pc->pos,(size_t)pc->n*sizeof *p);t->pos=p;
        } else if(pc->n) memcpy(t->buf,pc->pos,(size_t)pc->n*sizeof *pc->pos);
        t->n=pc->n;t->idx=1;pc->last_use=++s_pos_cache_seq;
        return;
    }
    if(!s_rows || !s_rows(r,ed,stage,t->buf,256u,&n))return;
    if(n>256u) {
        uint32_t *p=(uint32_t *)malloc((size_t)n*sizeof *p);
        uint32_t m=0u;
        if(!p)return;
        if(!s_rows(r,ed,stage,p,n,&m) || m!=n){free(p);return;}
        t->pos=p;
    }
    t->n=n;t->idx=1;
    if(!s_pos_cache_bypass)tb_pos_cache_store(r,ed,stage,t->pos,n);
    (void)k;
}
static void tb_rows_free(TbRows *t){if(t->pos!=t->buf)free(t->pos);t->pos=t->buf;}
#define TB_COUNT(t,r) ((t).idx?(t).n:(r)->fixture_count)
#define TB_AT(t,k) ((t).idx?(t).pos[k]:(k))
typedef struct TbCtx {
    const ExpandedUniversalRegistry *r;
    ExpandedEditionKey edition;
    uint32_t stage;
    const ExpCeTableRules *rules;
    ExpCeNameCompare name_cmp;
    void *user;
    const ExpCeTableSource *sources;
    uint32_t nsources;
    uint32_t *boundary_class; /* optional rank-equivalence before terminal LOT */
} TbCtx;

/* Select original fixture rows, never substitute keys or scores. */
static int fixture_in(const TbCtx *c,const ExpandedUniversalFixture *f)
{
    uint32_t i;
    if(c->sources) {
        for(i=0u;i<c->nsources;++i)
            if(c->sources[i].stage==f->key.stage &&
               ExpandedEditionKey_Equal(c->sources[i].edition,f->key.edition))return 1;
        return 0;
    }
    return ExpandedEditionKey_Equal(f->key.edition,c->edition) &&
           f->key.stage==c->stage;
}
static void tb_context_rows(const TbCtx *c,TbRows *t)
{
    if(c->sources) {
        /* Existing hook indexes one stage only. Aggregate queries deliberately
         * scan the original ledger instead of using an incomplete stage index. */
        t->idx=0;t->pos=t->buf;t->n=0u;
    } else tb_rows(c->r,c->edition,c->stage,t);
}
static int row_find(ExpCeTableRow *rows,uint32_t n,ExpandedClubKey k)
{
    uint32_t i;
    for(i=0;i<n;++i)if(ExpandedClubKey_Equal(rows[i].club,k))return (int)i;
    return -1;
}
/* Score lite view (goals incl. extra time). */
typedef struct ExpFixtureScoreLite { uint32_t home,away,pen_home,pen_away; uint8_t pen; } ExpFixtureScoreLite;
static void row_apply(ExpCeTableRow *h,ExpCeTableRow *a,
                      const ExpFixtureScoreLite *s,const ExpCeTableRules *t)
{
    ++h->played;++a->played;
    h->goals_for+=s->home;h->goals_against+=s->away;
    a->goals_for+=s->away;a->goals_against+=s->home;
    a->away_goals_for+=s->away;
    a->away_goals_against+=s->home;
    if(s->home>s->away){++h->wins;++a->losses;h->points+=t->win;a->points+=t->loss;}
    else if(s->home<s->away){++a->wins;++a->away_wins;++h->losses;a->points+=t->win;h->points+=t->loss;}
    else if(t->draw_penalties && s->pen && s->pen_home!=s->pen_away) {
        /* v309: a drawn match decided on penalties (e.g. Australian Championship
         * groups): the regulation result stays a DRAW (goals, draws), only the
         * points follow the penalty winner */
        ++h->draws;++a->draws;
        if(s->pen_home>s->pen_away){h->points+=t->draw_pen_win;a->points+=t->draw_pen_loss;}
        else {a->points+=t->draw_pen_win;h->points+=t->draw_pen_loss;}
    }
    else {++h->draws;++a->draws;h->points+=t->draw;a->points+=t->draw;}
}
/* Mini-table among rows[from..to): only fixtures between two of them. */
static int mini_values(const TbCtx *c,ExpCeTableRow *rows,uint32_t from,
                       uint32_t to,uint8_t tb,int64_t *values)
{
    const ExpandedUniversalRegistry *r=c->r;
    ExpCeTableRow stack_mini[192];
    ExpCeTableRow *mini;
    uint32_t i,n=to-from;
    mini=n<=192u?stack_mini:(ExpCeTableRow *)calloc(n,sizeof *mini);
    if(!mini)return 0;
    memset(mini,0,(size_t)n*sizeof *mini);
    for(i=0;i<n;++i)mini[i].club=rows[from+i].club;
    {   TbRows tr;uint32_t k;
    tb_context_rows(c,&tr);
    for(k=0;k<TB_COUNT(tr,r);++k) {
        const uint32_t q=TB_AT(tr,k);
        const ExpandedUniversalFixture *f=&r->fixtures[q];
        const ExpandedFixtureLedgerEntry *l=&r->ledger.entries[q];
        int hi,ai;
        ExpFixtureScoreLite s;
        if(!fixture_in(c,f) || l->state!=EXP_FIXTURE_PLAYED)continue;
        hi=row_find(mini,n,f->home);ai=row_find(mini,n,f->away);
        if(hi<0 || ai<0)continue;
        s.home=l->score.home;s.away=l->score.away;
        s.pen=(l->score.flags&EXP_CE_SCORE_PENALTIES)!=0u;
        s.pen_home=l->score.penalties_home;s.pen_away=l->score.penalties_away;
        row_apply(&mini[hi],&mini[ai],&s,c->rules);
    }
    tb_rows_free(&tr);}
    for(i=0;i<n;++i) {
        const ExpCeTableRow *m=&mini[i];
        values[i]=tb==EXP_CE_TB_H2H_POINTS?(int64_t)m->points:
                  tb==EXP_CE_TB_H2H_GOAL_DIFF?(int64_t)m->goals_for-(int64_t)m->goals_against:
                  tb==EXP_CE_TB_H2H_GOALS_FOR?(int64_t)m->goals_for:
                  (int64_t)m->away_goals_for;
    }
    if(mini!=stack_mini)free(mini);
    return 1;
}
static uint64_t lot_key(const TbCtx *c,ExpandedClubKey k)
{
    uint64_t h=UINT64_C(14695981039346656037);
    uint32_t v[4];
    unsigned i;
    v[0]=c->edition.competition.stable_competition;
    v[1]=(uint32_t)c->edition.start_day;
    v[2]=c->stage;v[3]=k.stable_club;
    for(i=0;i<16u;++i){h^=((const uint8_t *)v)[i];h*=UINT64_C(1099511628211);}
    return h;
}
/* discipline points of the segment's clubs in this stage; 0 = some played
 * fixture of them has no card data (criterion not decisive, never guessed) */
/* what: 0 disciplinary points, EXP_CE_TB_RED_CARDS, EXP_CE_TB_YELLOW_CARDS */
static int discipline_values(const TbCtx *c,const ExpCeTableRow *rows,uint32_t from,
                             uint32_t to,int64_t *values,uint8_t what)
{
    const ExpandedUniversalRegistry *r=c->r;
    uint32_t i,k;
    if(!s_disc || (what && !s_reds))return 0;
    for(k=0;k<to-from;++k)values[k]=0;
    {   TbRows tr;uint32_t z;
    if(c->rules->carry_stage && EXP_CE_STAGE_GROUP(c->rules->carry_stage)==EXP_CE_CROSS_GROUP) {
        tr.idx=0;tr.pos=tr.buf;tr.n=0u;
    } else tb_context_rows(c,&tr);
    for(z=0;z<TB_COUNT(tr,r);++z) {
        const ExpandedUniversalFixture *f;
        uint32_t ph=0,pa=0;
        int hi=-1,ai=-1;
        i=TB_AT(tr,z);f=&r->fixtures[i];
        if((!fixture_in(c,f) && !(c->rules->carry_stage &&
             EXP_CE_STAGE_GROUP(c->rules->carry_stage)==EXP_CE_CROSS_GROUP &&
             f->key.stage==c->rules->carry_stage &&
             ExpandedEditionKey_Equal(f->key.edition,c->edition))) ||
           r->ledger.entries[i].state!=EXP_FIXTURE_PLAYED)continue;
        for(k=0;k<to-from;++k){
            if(ExpandedClubKey_Equal(rows[from+k].club,f->home))hi=(int)k;
            if(ExpandedClubKey_Equal(rows[from+k].club,f->away))ai=(int)k;
        }
        if(hi<0 && ai<0)continue;
        if(!s_disc(s_hook_user,f->event_id,&ph,&pa)){tb_rows_free(&tr);return 0;}
        if(what) {
            uint32_t rh=0,ra=0;
            if(!s_reds(s_hook_user,f->event_id,&rh,&ra)){tb_rows_free(&tr);return 0;}
            if(what==EXP_CE_TB_RED_CARDS){ph=rh;pa=ra;}
            else {ph=ph>=3u*rh?ph-3u*rh:0u;pa=pa>=3u*ra?pa-3u*ra:0u;}
        }
        if(hi>=0)values[hi]-=(int64_t)ph;  /* fewer points ranks higher */
        if(ai>=0)values[ai]-=(int64_t)pa;
    }
    tb_rows_free(&tr);}
    return 1;
}
/* Sort rows[from..to) by criterion index ci, then recurse on equal runs.
 * h2h_n: size of the segment on which the current H2H block started. */
static int rank_segment_h(const TbCtx *c,ExpCeTableRow *rows,uint32_t from,
                          uint32_t to,uint32_t ci,uint32_t h2h_n,uint32_t h2h_from);
static int rank_segment(const TbCtx *c,ExpCeTableRow *rows,uint32_t from,
                        uint32_t to,uint32_t ci)
{
    return rank_segment_h(c,rows,from,to,ci,0u,from);
}
static int rank_segment_h(const TbCtx *c,ExpCeTableRow *rows,uint32_t from,
                          uint32_t to,uint32_t ci,uint32_t h2h_n,uint32_t h2h_from)
{
    const ExpCeTableRules *t=c->rules;
    uint32_t n=to-from,i,j,run;
    int64_t stack_values[192];
    int64_t *values;
    uint8_t tb;
    if(n<2u || ci>=t->ntb)return 1;
    tb=t->tiebreak[ci];
    if(tb==EXP_CE_TB_H2H_REAPPLY) {
        /* a smaller subset still level: the H2H block again, among it only */
        uint32_t s=ci;
        while(s>0u && t->tiebreak[s-1u]>=EXP_CE_TB_H2H_POINTS &&
              t->tiebreak[s-1u]<=EXP_CE_TB_H2H_AWAY_GOALS)--s;
        if(h2h_n && n<h2h_n)return rank_segment_h(c,rows,from,to,s,n,from);
        return rank_segment_h(c,rows,from,to,ci+1u,0u,from);
    }
    if(tb>=EXP_CE_TB_H2H_POINTS && tb<=EXP_CE_TB_H2H_AWAY_GOALS &&
       (ci==0u || t->tiebreak[ci-1u]<EXP_CE_TB_H2H_POINTS || t->tiebreak[ci-1u]>EXP_CE_TB_H2H_AWAY_GOALS))
        {h2h_n=n;h2h_from=from;}        /* a new H2H block starts on these clubs */
    values=n<=192u?stack_values:(int64_t *)malloc((size_t)n*sizeof *values);
    if(!values)return 0;
    if(tb>=EXP_CE_TB_H2H_POINTS && tb<=EXP_CE_TB_H2H_AWAY_GOALS) {
        if(!mini_values(c,rows,from,to,tb,values)){ if(values!=stack_values)free(values); return 0; }
    } else if(tb==EXP_CE_TB_H2H_GROUP_GOAL_DIFF) {
        /* Original equal-points group remains contiguous after H2H_POINTS. */
        int64_t *all;
        if(h2h_n<n || h2h_from>from || to-h2h_from>h2h_n){ if(values!=stack_values)free(values); return 0; }
        all=(int64_t *)malloc((size_t)h2h_n*sizeof *all);
        if(!all){ if(values!=stack_values)free(values); return 0; }
        if(!mini_values(c,rows,h2h_from,h2h_from+h2h_n,EXP_CE_TB_H2H_GOAL_DIFF,all)){
            free(all); if(values!=stack_values)free(values); return 0;
        }
        for(i=0;i<n;++i)values[i]=all[from-h2h_from+i];
        free(all);
    } else if(tb==EXP_CE_TB_GOALS_AGAINST) {
        uint32_t k;
        for(k=0;k<n;++k)values[k]=-(int64_t)rows[from+k].goals_against;
    } else if(tb==EXP_CE_TB_AWAY_GOALS_AGAINST) {
        uint32_t k;
        for(k=0;k<n;++k)values[k]=-(int64_t)rows[from+k].away_goals_against;
    } else if(tb==EXP_CE_TB_OPENING_RANK) {
        /* the opening table is computed with its own rules, which never use
         * this criterion */
        const ExpCeTableRules *op=s_opening?s_opening(c->edition):NULL;
        ExpCeTableRow *all=(ExpCeTableRow *)malloc(EXP_CE_OPENING_CAP*sizeof *all);
        uint32_t k,j2,na=0u;
        if(!all || !op || c->sources ||
           !ExpCeTable_Compute(c->r,c->edition,EXP_CE_OPENING_STAGE,op,NULL,NULL,
                               all,EXP_CE_OPENING_CAP,&na)){free(all); if(values!=stack_values)free(values); return 0; }
        for(k=0;k<n;++k) {
            values[k]=INT64_MIN/2;
            for(j2=0;j2<na;++j2)
                if(ExpandedClubKey_Equal(all[j2].club,rows[from+k].club))values[k]=-(int64_t)j2;
        }
        free(all);
    } else if(tb==EXP_CE_TB_H2H_TWO) {
        uint32_t k;
        int64_t gd[2];
        if(n!=2u) {
            for(k=0;k<n;++k)values[k]=0;
        } else {
            if(!mini_values(c,rows,from,to,EXP_CE_TB_H2H_POINTS,values) ||
               !mini_values(c,rows,from,to,EXP_CE_TB_H2H_GOAL_DIFF,gd)){ if(values!=stack_values)free(values); return 0; }
            for(k=0;k<2u;++k)values[k]=values[k]*1000+gd[k];
        }
    } else if(tb==EXP_CE_TB_DISCIPLINE || tb==EXP_CE_TB_RED_CARDS || tb==EXP_CE_TB_YELLOW_CARDS) {
        if(!discipline_values(c,rows,from,to,values,tb==EXP_CE_TB_DISCIPLINE?0u:tb)) {
            /* unknown card data: not decisive (next criterion), logged */
            uint32_t k;
            for(k=0;k<n;++k)values[k]=0;
        }
    } else if(tb==EXP_CE_TB_MATCH_PENALTIES) {
        /* v00.13.358: ranking shoot-outs won against the other level clubs */
        uint32_t k,q,i2;
        TbRows tr;uint32_t z;
        for(k=0;k<n;++k)values[k]=0;
        tb_context_rows(c,&tr);
        for(z=0;z<TB_COUNT(tr,c->r);++z) {
            const ExpandedUniversalFixture *f;
            const ExpandedFixtureLedgerEntry *l;
            i2=TB_AT(tr,z);f=&c->r->fixtures[i2];l=&c->r->ledger.entries[i2];
            int hi=-1,ai=-1;
            if(!(l->score.flags&EXP_CE_SCORE_POSITION_PSO) || l->state!=EXP_FIXTURE_PLAYED ||
               !fixture_in(c,f))continue;
            for(q=0;q<n;++q){
                if(ExpandedClubKey_Equal(rows[from+q].club,f->home))hi=(int)q;
                if(ExpandedClubKey_Equal(rows[from+q].club,f->away))ai=(int)q;}
            if(hi<0 || ai<0 || l->score.penalties_home==l->score.penalties_away)continue;
            ++values[l->score.penalties_home>l->score.penalties_away?hi:ai];
        }
        tb_rows_free(&tr);
    } else if(tb==EXP_CE_TB_OPP_POINTS || tb==EXP_CE_TB_OPP_GOAL_DIFF || tb==EXP_CE_TB_OPP_GOALS_FOR) {
        uint32_t k;
        for(k=0;k<n;++k)values[k]=tb==EXP_CE_TB_OPP_POINTS?rows[from+k].opp_points:
            tb==EXP_CE_TB_OPP_GOAL_DIFF?rows[from+k].opp_goal_diff:rows[from+k].opp_goals_for;
    } else if(tb==EXP_CE_TB_ACCESS_LIST || tb==EXP_CE_TB_INTERIM_RANK || tb==EXP_CE_TB_FIFA_RANK) {
        uint32_t k;
        const ExpCeAccessRank fn=tb==EXP_CE_TB_ACCESS_LIST?s_access:tb==EXP_CE_TB_FIFA_RANK?s_fifa:s_interim;
        for(k=0;k<n;++k) {
            const uint32_t a=fn?fn(s_hook_user,c->edition,rows[from+k].club):0u;
            values[k]=a?-(int64_t)a:INT64_MIN/2;   /* rank 1 first; unknown last */
        }
    } else if(tb==EXP_CE_TB_NAME || tb==EXP_CE_TB_LOT) {
        /* Record the still-level segment before the terminal display/draw order. */
        if(c->boundary_class && tb==EXP_CE_TB_LOT)
            for(i=from;i<to;++i)c->boundary_class[i]=from+1u;
        /* total orders: insertion sort with the comparator directly */
        for(i=from+1u;i<to;++i) {
            ExpCeTableRow x=rows[i];
            j=i;
            while(j>from) {
                int before;
                if(tb==EXP_CE_TB_NAME && c->name_cmp)
                    before=c->name_cmp(c->user,x.club,rows[j-1u].club)<0;
                else if(tb==EXP_CE_TB_NAME)
                    before=x.club.stable_club<rows[j-1u].club.stable_club;
                else before=lot_key(c,x.club)<lot_key(c,rows[j-1u].club);
                if(!before)break;
                rows[j]=rows[j-1u];--j;
            }
            rows[j]=x;
        }
        if(values!=stack_values)free(values);
        return 1;
    } else {
        for(i=0;i<n;++i) {
            const ExpCeTableRow *w=&rows[from+i];
            values[i]=tb==EXP_CE_TB_POINTS?(int64_t)w->points:
                      tb==EXP_CE_TB_GOAL_DIFF?(int64_t)w->goals_for-(int64_t)w->goals_against:
                      tb==EXP_CE_TB_GOALS_FOR?(int64_t)w->goals_for:
                      tb==EXP_CE_TB_WINS?(int64_t)w->wins:
                      tb==EXP_CE_TB_AWAY_WINS?(int64_t)w->away_wins:
                      (int64_t)w->away_goals_for;
        }
    }
    /* stable insertion sort by value desc (rows + values together) */
    for(i=1u;i<n;++i) {
        ExpCeTableRow x=rows[from+i];
        const int64_t v=values[i];
        j=i;
        while(j>0u && values[j-1u]<v) {
            rows[from+j]=rows[from+j-1u];values[j]=values[j-1u];--j;
        }
        rows[from+j]=x;values[j]=v;
    }
    for(i=0;i<n;i=run) {
        for(run=i+1u;run<n && values[run]==values[i];++run){}
        if(run-i>1u && !rank_segment_h(c,rows,from+i,from+run,ci+1u,h2h_n,h2h_from)) {
            if(values!=stack_values)free(values);
            return 0;
        }
    }
    if(values!=stack_values)free(values);
    return 1;
}
/* Points lost by `club` for the youth-minutes rule in one COMPLETED stage:
 * only when even crediting every unproven match it stays below the minimum. */
static uint32_t youth_drop(const ExpandedUniversalRegistry *r,ExpandedEditionKey edition,
    uint32_t stage,const ExpCeTableRules *rules,ExpandedClubKey club)
{
    uint32_t i,possible=0u,played=0u;
    if(!rules->youth_minimum || !s_youth)return 0u;
    for(i=0u;i<r->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        uint32_t h=0u,a=0u,state;
        int home;
        if(f->key.stage!=stage || !ExpandedEditionKey_Equal(f->key.edition,edition))continue;
        home=ExpandedClubKey_Equal(f->home,club);
        if(!home && !ExpandedClubKey_Equal(f->away,club))continue;
        if(r->ledger.entries[i].state!=EXP_FIXTURE_PLAYED)return 0u;
        ++played;
        state=s_youth(NULL,f->event_id,&h,&a)?(home?h:a):0u;
        if(state!=2u)possible+=rules->youth_per_match;
    }
    return played && possible<rules->youth_minimum?rules->youth_penalty:0u;
}
static int table_compute(const ExpandedUniversalRegistry *r,
                       ExpandedEditionKey edition,uint32_t stage,
                       const ExpCeTableRules *rules,
                       ExpCeNameCompare name_cmp,void *user,
                       ExpCeTableRow *rows,uint32_t capacity,uint32_t *used,
                       uint32_t *boundary_class);
static ExpCePriorFinal s_prior_final;
void ExpCeTable_SetPriorFinal(ExpCePriorFinal fn){s_prior_final=fn;}
static void prior_cup_bonus(ExpandedEditionKey edition,int aggregate,ExpCeTableRow *rows,uint32_t n)
{
    ExpandedClubKey two[2];
    uint8_t points[2];
    if(!s_prior_final || !s_prior_final(edition,aggregate,points,two))return;
    for(uint32_t a=0u;a<2u;++a)
        for(uint32_t k=0u;k<n;++k)
            if(ExpandedClubKey_Equal(rows[k].club,two[a]))rows[k].points+=points[a];
}
/* Points carried into a later phase for the places reached in an earlier one (rules->bonus). */
static void position_bonus(const ExpandedUniversalRegistry *r,ExpandedEditionKey edition,
    const ExpCeTableRules *rules,ExpCeNameCompare name_cmp,void *user,ExpCeTableRow *rows,uint32_t n)
{
    ExpCeTableRules source=*rules;
    ExpCeTableRow table[64];
    source.bonus_from=source.bonus_n=0;source.youth_minimum=0;source.carry_stage=0;
    for(uint32_t a=0u;a<rules->bonus_n;++a) {
        const uint32_t first=rules->bonus[a].group?rules->bonus[a].group:1u;
        const uint32_t last=rules->bonus[a].group?rules->bonus[a].group:rules->bonus[a].groups;
        ExpCeTableRow at[16];
        uint32_t m=0u,best=0u;
        for(uint32_t g=first;g<=last && m<16u;++g) {
            uint32_t count=0u;
            if(!table_compute(r,edition,EXP_CE_STAGE((uint32_t)rules->bonus_from-1u,g),&source,name_cmp,user,
                              table,64u,&count,NULL) || count<rules->bonus[a].rank)continue;
            at[m]=table[rules->bonus[a].rank-1u];
            if(m) {                                 /* best of the groups: points, goal difference, goals */
                const ExpCeTableRow *x=&at[m],*y=&at[best];
                const long dx=(long)x->goals_for-(long)x->goals_against,dy=(long)y->goals_for-(long)y->goals_against;
                if(x->points>y->points || (x->points==y->points && (dx>dy || (dx==dy && x->goals_for>y->goals_for))))
                    best=m;
            }
            ++m;
        }
        for(uint32_t i=0u;i<m;++i) {
            const int add=(rules->bonus[a].group || i==best)?rules->bonus[a].points:rules->bonus[a].other;
            for(uint32_t k=0u;k<n;++k)if(rows[k].club.stable_club==at[i].club.stable_club) {
                if(add>=0)rows[k].points+=(uint32_t)add;
                else rows[k].points-=(uint32_t)-add<rows[k].points?(uint32_t)-add:rows[k].points;
            }
        }
    }
}

/* Exact raw-row cache for the ordinary (non-carry) stage table: after each
 * committed result only the two involved rows change, then the unchanged
 * canonical post-processing/ranking runs below. No result or rule changes. */
#define TB_RAW_CACHE_SLOTS 12u
#define TB_RAW_CACHE_ROWS 192u
typedef struct TbRawSnap {
    uint8_t state;
    uint32_t home,away,pen_home,pen_away,flags;
} TbRawSnap;
typedef struct TbRawCache {
    uint8_t used;
    const ExpandedUniversalRegistry *r;
    uint64_t rev;
    uint32_t fixture_count;
    ExpandedEditionKey edition;
    uint32_t stage;
    uint8_t win,draw,loss,draw_penalties,draw_pen_win,draw_pen_loss;
    uint32_t n,historical,npos;
    uint32_t *pos;
    TbRawSnap *snap;
    ExpCeTableRow rows[TB_RAW_CACHE_ROWS];
    uint32_t last_use;
} TbRawCache;
static TbRawCache s_raw_cache[TB_RAW_CACHE_SLOTS];
static uint32_t s_raw_cache_seq;
static void raw_cache_clear(void)
{
    uint32_t k;
    tb_pos_cache_clear();
    for(k=0u;k<TB_RAW_CACHE_SLOTS;++k) {
        free(s_raw_cache[k].pos);free(s_raw_cache[k].snap);
    }
    memset(s_raw_cache,0,sizeof s_raw_cache);
    s_raw_cache_seq=0u;
}
static int raw_cache_key_equals(const TbRawCache *c,const ExpandedUniversalRegistry *r,
    ExpandedEditionKey edition,uint32_t stage,const ExpCeTableRules *rules)
{
    return c->used && c->r==r && r->position_revision && c->rev==r->position_revision &&
           c->fixture_count==r->fixture_count && c->stage==stage &&
           ExpandedEditionKey_Equal(c->edition,edition) &&
           c->win==rules->win && c->draw==rules->draw && c->loss==rules->loss &&
           c->draw_penalties==rules->draw_penalties &&
           c->draw_pen_win==rules->draw_pen_win && c->draw_pen_loss==rules->draw_pen_loss;
}
static TbRawCache *raw_cache_find(const ExpandedUniversalRegistry *r,ExpandedEditionKey edition,
    uint32_t stage,const ExpCeTableRules *rules)
{
    uint32_t k;
    for(k=0u;k<TB_RAW_CACHE_SLOTS;++k)
        if(raw_cache_key_equals(&s_raw_cache[k],r,edition,stage,rules))return &s_raw_cache[k];
    return NULL;
}
static TbRawCache *raw_cache_slot(const ExpandedUniversalRegistry *r,ExpandedEditionKey edition,
    uint32_t stage,const ExpCeTableRules *rules)
{
    uint32_t k,best=0u;
    TbRawCache *c=raw_cache_find(r,edition,stage,rules);
    if(c)return c;
    for(k=0u;k<TB_RAW_CACHE_SLOTS;++k)
        if(!s_raw_cache[k].used){best=k;break;}
    if(k==TB_RAW_CACHE_SLOTS) {
        for(k=1u;k<TB_RAW_CACHE_SLOTS;++k)
            if(s_raw_cache[k].last_use<s_raw_cache[best].last_use)best=k;
    }
    c=&s_raw_cache[best];
    free(c->pos);free(c->snap);memset(c,0,sizeof *c);
    return c;
}
static void raw_snap_from_ledger(TbRawSnap *d,const ExpandedFixtureLedgerEntry *l)
{
    d->state=l->state;d->home=l->score.home;d->away=l->score.away;
    d->pen_home=l->score.penalties_home;d->pen_away=l->score.penalties_away;
    d->flags=l->score.flags;
}
static int raw_snap_equals(const TbRawSnap *s,const ExpandedFixtureLedgerEntry *l)
{
    return s->state==l->state && s->home==l->score.home && s->away==l->score.away &&
           s->pen_home==l->score.penalties_home && s->pen_away==l->score.penalties_away &&
           s->flags==l->score.flags;
}
/* 0 miss/fallback, 1 exact hit, -1 unresolved CLAIMED */
static int raw_cache_fetch(const ExpandedUniversalRegistry *r,ExpandedEditionKey edition,uint32_t stage,
    const ExpCeTableRules *rules,ExpCeTableRow *rows,uint32_t capacity,uint32_t *used,uint32_t *historical_out)
{
    TbRawCache *c;
    uint32_t z,changed=UINT32_MAX;
    ExpFixtureScoreLite s;
    int hi=(int)-1,ai=(int)-1;
    if(!r || !r->position_revision || !used || !historical_out)return 0;
    c=raw_cache_find(r,edition,stage,rules);
    if(!c || !c->n || c->n>capacity || !c->pos || !c->snap)return 0;
    for(z=0u;z<c->npos;++z) {
        const uint32_t q=c->pos[z];
        const ExpandedUniversalFixture *f;
        const ExpandedFixtureLedgerEntry *l;
        if(q>=r->fixture_count)return 0;
        f=&r->fixtures[q];l=&r->ledger.entries[q];
        if(!ExpandedFixtureKey_Equal(f->key,l->key))return 0;
        if(!ExpandedEditionKey_Equal(f->key.edition,edition) || f->key.stage!=stage)return 0;
        if(f->key.replay!=0u)return 0;
        if(l->state==EXP_FIXTURE_CLAIMED)return -1;
        if(raw_snap_equals(&c->snap[z],l))continue;
        if(changed!=UINT32_MAX)return 0;
        if(c->snap[z].state!=EXP_FIXTURE_SCHEDULED || l->state!=EXP_FIXTURE_PLAYED)return 0;
        changed=z;
    }
    if(changed!=UINT32_MAX) {
        const uint32_t q=c->pos[changed];
        const ExpandedUniversalFixture *f=&r->fixtures[q];
        const ExpandedFixtureLedgerEntry *l=&r->ledger.entries[q];
        for(z=0u;z<c->n;++z) {
            if(ExpandedClubKey_Equal(c->rows[z].club,f->home))hi=(int)z;
            if(ExpandedClubKey_Equal(c->rows[z].club,f->away))ai=(int)z;
        }
        if(hi<0 || ai<0)return 0;
        s.home=l->score.home;s.away=l->score.away;
        s.pen=(l->score.flags&EXP_CE_SCORE_PENALTIES)!=0u;
        s.pen_home=l->score.penalties_home;s.pen_away=l->score.penalties_away;
        row_apply(&c->rows[hi],&c->rows[ai],&s,rules);
        if(l->score.flags&EXP_CE_SCORE_START_HISTORY)++c->historical;
        raw_snap_from_ledger(&c->snap[changed],l);
    }
    memcpy(rows,c->rows,(size_t)c->n*sizeof *rows);
    *used=c->n;*historical_out=c->historical;
    c->last_use=++s_raw_cache_seq;
    return 1;
}
static void raw_cache_store(const ExpandedUniversalRegistry *r,ExpandedEditionKey edition,uint32_t stage,
    const ExpCeTableRules *rules,const uint32_t *pos,uint32_t npos,
    const ExpCeTableRow *rows,uint32_t n,uint32_t historical)
{
    TbRawCache *c;
    uint32_t z;
    if(!r || !r->position_revision || !pos || !npos || !n || n>TB_RAW_CACHE_ROWS)return;
    c=raw_cache_slot(r,edition,stage,rules);
    free(c->pos);free(c->snap);c->pos=NULL;c->snap=NULL;c->used=0;
    c->pos=(uint32_t *)malloc((size_t)npos*sizeof *c->pos);
    c->snap=(TbRawSnap *)malloc((size_t)npos*sizeof *c->snap);
    if(!c->pos || !c->snap){free(c->pos);free(c->snap);c->pos=NULL;c->snap=NULL;return;}
    for(z=0u;z<npos;++z) {
        const uint32_t q=pos[z];
        if(q>=r->fixture_count){free(c->pos);free(c->snap);c->pos=NULL;c->snap=NULL;return;}
        c->pos[z]=q;
        raw_snap_from_ledger(&c->snap[z],&r->ledger.entries[q]);
    }
    c->r=r;c->rev=r->position_revision;c->fixture_count=r->fixture_count;
    c->edition=edition;c->stage=stage;
    c->win=rules->win;c->draw=rules->draw;c->loss=rules->loss;
    c->draw_penalties=rules->draw_penalties;c->draw_pen_win=rules->draw_pen_win;
    c->draw_pen_loss=rules->draw_pen_loss;
    c->n=n;c->historical=historical;c->npos=npos;
    memcpy(c->rows,rows,(size_t)n*sizeof *rows);
    c->used=1u;c->last_use=++s_raw_cache_seq;
}


static int s_table_cache_verify=-1;
/* Reference full raw-row scan for SWOS_CE_MATCH_CACHE_VERIFY=1 only. */
static int raw_rows_reference(const ExpandedUniversalRegistry *r,ExpandedEditionKey edition,
    uint32_t stage,const ExpCeTableRules *rules,TbCtx *c,ExpCeTableRow *rows,
    uint32_t capacity,uint32_t *used,uint32_t *historical)
{
    TbRows tr;uint32_t z,n=0u,h=0u;
    tb_rows(r,edition,stage,&tr);
    for(z=0u;z<TB_COUNT(tr,r);++z) {
        const uint32_t pos=TB_AT(tr,z);
        const ExpandedUniversalFixture *f=&r->fixtures[pos];
        const ExpandedFixtureLedgerEntry *l=&r->ledger.entries[pos];
        int hi,ai;ExpFixtureScoreLite sc;
        if(!ExpandedFixtureKey_Equal(f->key,l->key) || !fixture_in(c,f) ||
           f->key.replay!=0u || l->state==EXP_FIXTURE_CLAIMED) {
            tb_rows_free(&tr);return 0;
        }
        hi=row_find(rows,n,f->home);
        if(hi<0) {
            if(n==capacity){tb_rows_free(&tr);return 0;}
            memset(&rows[n],0,sizeof rows[n]);rows[n].club=f->home;hi=(int)n++;
        }
        ai=row_find(rows,n,f->away);
        if(ai<0) {
            if(n==capacity){tb_rows_free(&tr);return 0;}
            memset(&rows[n],0,sizeof rows[n]);rows[n].club=f->away;ai=(int)n++;
        }
        if(l->state!=EXP_FIXTURE_PLAYED)continue;
        sc.home=l->score.home;sc.away=l->score.away;
        sc.pen=(l->score.flags&EXP_CE_SCORE_PENALTIES)!=0u;
        sc.pen_home=l->score.penalties_home;sc.pen_away=l->score.penalties_away;
        row_apply(&rows[hi],&rows[ai],&sc,rules);
        if(l->score.flags&EXP_CE_SCORE_START_HISTORY)++h;
    }
    tb_rows_free(&tr);
    *used=n;*historical=h;return 1;
}
static int table_compute(const ExpandedUniversalRegistry *r,
                       ExpandedEditionKey edition,uint32_t stage,
                       const ExpCeTableRules *rules,
                       ExpCeNameCompare name_cmp,void *user,
                       ExpCeTableRow *rows,uint32_t capacity,uint32_t *used,
                       uint32_t *boundary_class)
{
    TbCtx c={0};
    uint32_t i,n=0u,historical=0u,cross_history=0u;
    const HistoryRule *history=history_find(edition,stage);
    int raw_hit=0;
    if(used)*used=0u;
    if(!r || !rules || !rows || !used || !capacity || !stage ||
       !r->fixtures || !r->ledger.entries ||
       r->fixture_count!=r->ledger.count ||
       !ExpCeRules_ValidateTable(rules,NULL))return 0;
    c.r=r;c.edition=edition;c.stage=stage;c.rules=rules;
    c.name_cmp=name_cmp;c.user=user;c.boundary_class=boundary_class;
    if(!rules->carry_stage) {
        const int hit=raw_cache_fetch(r,edition,stage,rules,rows,capacity,&n,&historical);
        if(hit<0)return 0;
        raw_hit=hit>0;
        if(raw_hit) {
            if(s_table_cache_verify<0) {
                const char *v=getenv("SWOS_CE_MATCH_CACHE_VERIFY");
                s_table_cache_verify=(v && v[0] && v[0]!='0');
            }
            if(s_table_cache_verify && capacity<=TB_RAW_CACHE_ROWS) {
                ExpCeTableRow fresh[TB_RAW_CACHE_ROWS];
                uint32_t fn=0u,fh=0u;
                int ok;
                memset(fresh,0,sizeof fresh);
                s_pos_cache_bypass=1;
                ok=raw_rows_reference(r,edition,stage,rules,&c,fresh,capacity,&fn,&fh);
                s_pos_cache_bypass=0;
                if(ok && (fn!=n || fh!=historical ||
                          memcmp(rows,fresh,(size_t)fn*sizeof *rows)!=0)) {
                    fprintf(stderr,"[ce-table] CACHE_MISMATCH edition=%lu stage=%u "
                        "cached=%lu/%lu fresh=%lu/%lu\n",
                        (unsigned long)edition.competition.stable_competition,
                        (unsigned)stage,(unsigned long)n,(unsigned long)historical,
                        (unsigned long)fn,(unsigned long)fh);
                    memcpy(rows,fresh,(size_t)fn*sizeof *rows);
                    n=fn;historical=fh;
                }
            }
        }
    }
    if(!raw_hit) {   TbRows tr;uint32_t z;
    n=0u;historical=0u;
    tb_rows(r,edition,stage,&tr);
    for(z=0;z<TB_COUNT(tr,r);++z) {
        const ExpandedUniversalFixture *f;
        const ExpandedFixtureLedgerEntry *l;
        int hi,ai;
        ExpFixtureScoreLite s;
        i=TB_AT(tr,z);f=&r->fixtures[i];l=&r->ledger.entries[i];
        if(!ExpandedFixtureKey_Equal(f->key,l->key)){tb_rows_free(&tr);return 0;}
        if(!fixture_in(&c,f))continue;
        if(f->key.replay!=0u){tb_rows_free(&tr);return 0;}
        hi=row_find(rows,n,f->home);
        if(hi<0) {
            if(n==capacity){tb_rows_free(&tr);return 0;}
            memset(&rows[n],0,sizeof rows[n]);rows[n].club=f->home;hi=(int)n++;
        }
        ai=row_find(rows,n,f->away);
        if(ai<0) {
            if(n==capacity){tb_rows_free(&tr);return 0;}
            memset(&rows[n],0,sizeof rows[n]);rows[n].club=f->away;ai=(int)n++;
        }
        if(l->state==EXP_FIXTURE_CLAIMED){tb_rows_free(&tr);return 0;} /* unresolved */
        if(l->state!=EXP_FIXTURE_PLAYED)continue;
        s.home=l->score.home;s.away=l->score.away;
        s.pen=(l->score.flags&EXP_CE_SCORE_PENALTIES)!=0u;
        s.pen_home=l->score.penalties_home;s.pen_away=l->score.penalties_away;
        row_apply(&rows[hi],&rows[ai],&s,rules);
        if(l->score.flags&EXP_CE_SCORE_START_HISTORY)++historical;
    }
    if(s_auto_wins && n) {
        const uint32_t aw=s_auto_wins(s_hook_user,edition,stage,n);
        for(i=0u;i<n;++i) for(uint32_t w=0u;w<aw;++w) {
            ExpCeTableRow ghost; ExpFixtureScoreLite sc;
            memset(&ghost,0,sizeof ghost); ghost.club=rows[i].club;
            memset(&sc,0,sizeof sc); sc.home=3u; sc.away=0u;
            row_apply(&rows[i],&ghost,&sc,rules);
        }
    }
    if(!rules->carry_stage && tr.idx && tr.n && n)
        raw_cache_store(r,edition,stage,rules,tr.pos,tr.n,rows,n,historical);
    tb_rows_free(&tr);}


    if(!n && rules->carry_stage && EXP_CE_STAGE_GROUP(rules->carry_stage)==EXP_CE_CROSS_GROUP &&
       EXP_CE_STAGE_GROUP(stage)>=1u && EXP_CE_STAGE_GROUP(stage)<EXP_CE_CROSS_GROUP) {
        /* cross-only groups ("cross_template"): the group has no matches of its own stage; its members are
         * the clubs whose group (1..) the cross fixtures carry in the top bytes of key.tie (home<<24, away<<16) */
        TbRows tr;uint32_t z;
        const uint32_t grp=EXP_CE_STAGE_GROUP(stage);
        tb_rows(r,edition,rules->carry_stage,&tr);
        for(z=0;z<TB_COUNT(tr,r);++z) {
            const ExpandedUniversalFixture *f=&r->fixtures[TB_AT(tr,z)];
            const uint32_t hg=(f->key.tie>>24)&0xFFu,ag=(f->key.tie>>16)&0xFFu;
            if(f->key.stage!=rules->carry_stage || !ExpandedEditionKey_Equal(f->key.edition,edition))continue;
            if(hg==grp && row_find(rows,n,f->home)<0) {
                if(n==capacity){tb_rows_free(&tr);return 0;}
                memset(&rows[n],0,sizeof rows[n]);rows[n++].club=f->home;
            }
            if(ag==grp && row_find(rows,n,f->away)<0) {
                if(n==capacity){tb_rows_free(&tr);return 0;}
                memset(&rows[n],0,sizeof rows[n]);rows[n++].club=f->away;
            }
        }
        tb_rows_free(&tr);
    }
    if(rules->carry_stage && rules->carry_stage!=stage && n) {   /* split league or shared inter-group stage */
        TbCtx cc=c;
        TbRows tr;uint32_t z;
        const HistoryRule *carried=NULL;
        uint32_t carried_count=0u;
        cc.stage=rules->carry_stage;
        if(EXP_CE_STAGE_GROUP(cc.stage)!=EXP_CE_CROSS_GROUP)
            carried=history_find(edition,cc.stage);
        tb_rows(r,edition,cc.stage,&tr);
        for(z=0;z<TB_COUNT(tr,r);++z) {
            const ExpandedUniversalFixture *f;
            ExpCeTableRow other[2];
            ExpFixtureScoreLite s;
            const ExpandedFixtureLedgerEntry *l;
            int hi,ai;
            i=TB_AT(tr,z);f=&r->fixtures[i];l=&r->ledger.entries[i];
            if(!fixture_in(&cc,f))continue;
            if(carried && carried->count) {
                if(!ExpandedFixtureKey_Equal(f->key,l->key) || f->key.replay ||
                   l->state!=EXP_FIXTURE_PLAYED){tb_rows_free(&tr);return 0;}
                if(l->score.flags&EXP_CE_SCORE_START_HISTORY)++carried_count;
            }
            hi=row_find(rows,n,f->home);ai=row_find(rows,n,f->away);
            if(hi<0 && ai<0)continue;
            if(EXP_CE_STAGE_GROUP(cc.stage)==EXP_CE_CROSS_GROUP &&
               (!ExpandedFixtureKey_Equal(f->key,l->key) || f->key.replay ||
                l->state==EXP_FIXTURE_CLAIMED || (hi>=0 && ai>=0))) {tb_rows_free(&tr);return 0;}
            if(l->state!=EXP_FIXTURE_PLAYED)continue;
            if(EXP_CE_STAGE_GROUP(cc.stage)==EXP_CE_CROSS_GROUP &&
               (l->score.flags&EXP_CE_SCORE_START_HISTORY))++cross_history;
            memset(other,0,sizeof other);          /* an opponent of the other half: counted for our club only */
            s.home=l->score.home;s.away=l->score.away;
            s.pen=(l->score.flags&EXP_CE_SCORE_PENALTIES)!=0u;
            s.pen_home=l->score.penalties_home;s.pen_away=l->score.penalties_away;
            row_apply(hi<0?&other[0]:&rows[hi],ai<0?&other[1]:&rows[ai],&s,rules);
        }
        tb_rows_free(&tr);
        /* Split final groups carry the regular results AND their deductions.
         * A deduction belongs to one source club; skip clubs in other groups. */
        if(carried && carried->count) {
            uint32_t j,k;
            if(carried_count!=carried->played || carried->carry_stage)return 0;
            for(j=0u;j<carried->count;++j){
                for(k=0u;k<n && rows[k].club.stable_club!=carried->deductions[j].club;++k){}
                if(k==n)continue;
                if(rows[k].points<carried->deductions[j].points)return 0;
                rows[k].points-=carried->deductions[j].points;
            }
        }
    }
    if(rules->carry_stage && EXP_CE_STAGE_GROUP(rules->carry_stage)==EXP_CE_CROSS_GROUP){
        const HistoryRule *x=history_find(edition,rules->carry_stage);
        if(cross_history || x || (history && history->carry_stage)){
            if(!x || x->played!=cross_history || !history ||
               history->carry_stage!=rules->carry_stage)return 0;
        }
    }
    if(historical || (history && (history->stage!=1u || history->carry_stage))){
        const HistoryRule *h=history;uint32_t j,k;
        if(!h || historical!=h->played ||
           (h->carry_stage && h->carry_stage!=rules->carry_stage))return 0;
        for(j=0;j<h->count;++j){
            for(k=0;k<n&&rows[k].club.stable_club!=h->deductions[j].club;++k){}
            if(k==n||rows[k].points<h->deductions[j].points)return 0;
            rows[k].points-=h->deductions[j].points;
        }
    }
    for(i=0u;rules->youth_minimum && i<n;++i) {
        const uint32_t drop=youth_drop(r,edition,stage,rules,rows[i].club);
        rows[i].points-=drop<rows[i].points?drop:rows[i].points;
    }
    if(rules->bonus_n && rules->bonus_from && EXP_CE_STAGE_PHASE(stage)!=(uint32_t)rules->bonus_from-1u)
        position_bonus(r,edition,rules,name_cmp,user,rows,n);
    if(!EXP_CE_STAGE_PHASE(stage))prior_cup_bonus(edition,0,rows,n);
    {   TbRows tr;uint32_t z;
    tb_rows(r,edition,stage,&tr);
    for(z=0;z<TB_COUNT(tr,r);++z) {   /* v00.13.358 opponents' totals (complete stats) */
        const ExpandedUniversalFixture *f;
        int hi,ai;
        i=TB_AT(tr,z);f=&r->fixtures[i];
        if(!fixture_in(&c,f) || r->ledger.entries[i].state!=EXP_FIXTURE_PLAYED)continue;
        hi=row_find(rows,n,f->home);ai=row_find(rows,n,f->away);
        if(hi<0 || ai<0)continue;
        rows[hi].opp_points+=rows[ai].points;
        rows[hi].opp_goal_diff+=(int64_t)rows[ai].goals_for-(int64_t)rows[ai].goals_against;
        rows[hi].opp_goals_for+=rows[ai].goals_for;
        rows[ai].opp_points+=rows[hi].points;
        rows[ai].opp_goal_diff+=(int64_t)rows[hi].goals_for-(int64_t)rows[hi].goals_against;
        rows[ai].opp_goals_for+=rows[hi].goals_for;
    }
    tb_rows_free(&tr);}
    if(boundary_class)for(i=0u;i<n;++i)boundary_class[i]=i+1u;
    if(!rank_segment(&c,rows,0u,n,0u))return 0;
    for(i=0;i<n;++i)rows[i].rank=i+1u;
    *used=n;
    return 1;
}
int ExpCeTable_Compute(const ExpandedUniversalRegistry *r,
                       ExpandedEditionKey edition,uint32_t stage,
                       const ExpCeTableRules *rules,
                       ExpCeNameCompare name_cmp,void *user,
                       ExpCeTableRow *rows,uint32_t capacity,uint32_t *used)
{
    return table_compute(r,edition,stage,rules,name_cmp,user,rows,capacity,used,NULL);
}
int ExpCeTable_ComputeBoundary(const ExpandedUniversalRegistry *r,
                       ExpandedEditionKey edition,uint32_t stage,
                       const ExpCeTableRules *rules,
                       ExpCeNameCompare name_cmp,void *user,
                       ExpCeTableRow *rows,uint32_t capacity,uint32_t *used,
                       uint32_t *boundary_class)
{
    if(used)*used=0u;
    if(!boundary_class || !rules || !rules->ntb || rules->ntb>EXP_CE_MAX_TIEBREAK ||
       rules->tiebreak[rules->ntb-1u]!=EXP_CE_TB_LOT)return 0;
    return table_compute(r,edition,stage,rules,name_cmp,user,rows,capacity,used,boundary_class);
}
/* Merge the counters produced by the same per-match table rule, checking
 * arithmetic before publishing a completed aggregate. */
static int aggregate_add_row(ExpCeTableRow *dst,const ExpCeTableRow *src)
{
#define ADD_COUNTER(x) do { if(dst->x>UINT32_MAX-src->x)return 0;dst->x+=src->x; } while(0)
    ADD_COUNTER(played);ADD_COUNTER(wins);ADD_COUNTER(draws);ADD_COUNTER(losses);
    ADD_COUNTER(goals_for);ADD_COUNTER(goals_against);ADD_COUNTER(away_goals_for);
    ADD_COUNTER(away_goals_against);
    ADD_COUNTER(away_wins);ADD_COUNTER(points);
#undef ADD_COUNTER
    return 1;
}
static int aggregate_add_i64(int64_t *a,int64_t b)
{
    if((b>0 && *a>INT64_MAX-b) || (b<0 && *a<INT64_MIN-b))return 0;
    *a+=b;return 1;
}
static int aggregate_opponents(ExpCeTableRow *a,const ExpCeTableRow *b)
{
    return aggregate_add_i64(&a->opp_points,(int64_t)b->points) &&
           aggregate_add_i64(&a->opp_goal_diff,(int64_t)b->goals_for-(int64_t)b->goals_against) &&
           aggregate_add_i64(&a->opp_goals_for,(int64_t)b->goals_for);
}
typedef struct AggregateSeen { uint32_t fixtures,historical; } AggregateSeen;

int ExpCeTable_ComputeAggregate(const ExpandedUniversalRegistry *r,
    const ExpCeTableSource *sources,uint32_t nsources,
    const ExpandedClubKey *members,const uint32_t *expected_games,uint32_t nmembers,
    const ExpCeTableRules *rules,ExpCeNameCompare name_cmp,void *user,
    ExpCeTableRow *rows,uint32_t capacity,uint32_t *used)
{
    TbCtx c={0};
    AggregateSeen *seen=NULL;
    uint32_t i,j,k,anchor=0u;
    int ok=0;
    if(used)*used=0u;
    if(!r || r->recovery_required || !sources || !nsources || !members ||
       !expected_games || nmembers<2u || !rows || !used || capacity<nmembers ||
       !r->fixtures || !r->ledger.entries || r->fixture_count!=r->ledger.count ||
       !rules || rules->carry_stage || !ExpCeRules_ValidateTable(rules,NULL))return 0;
    for(i=0u;i<rules->ntb;++i)
        if(rules->tiebreak[i]==EXP_CE_TB_ACCESS_LIST ||
           rules->tiebreak[i]==EXP_CE_TB_INTERIM_RANK ||
           rules->tiebreak[i]==EXP_CE_TB_FIFA_RANK ||
           rules->tiebreak[i]==EXP_CE_TB_OPENING_RANK)return 0;
    for(i=0u;i<nsources;++i) {
        const ExpCeTableSource *x=&sources[i],*a=&sources[anchor];
        if(!x->fixtures || !x->edition.competition.stable_competition ||
           x->edition.competition.world!=r->world ||
           !EXP_CE_STAGE_GROUP(x->stage) || EXP_CE_STAGE_GROUP(x->stage)==EXP_CE_KO_GROUP)return 0;
        for(j=0u;j<i;++j)
            if(x->stage==sources[j].stage &&
               ExpandedEditionKey_Equal(x->edition,sources[j].edition))return 0;
        /* Stable LOT anchor independent of the order of the source array.
         * Stage zero is a ranking seed only, never a fixture identifier. */
        if(x->edition.start_day<a->edition.start_day ||
           (x->edition.start_day==a->edition.start_day &&
            (x->edition.competition.stable_competition<a->edition.competition.stable_competition ||
             (x->edition.competition.stable_competition==a->edition.competition.stable_competition &&
              x->edition.sequence<a->edition.sequence))))anchor=i;
    }
    for(i=0u;i<nmembers;++i) {
        if(!expected_games[i] || !ExpandedClubKey_Valid(members[i]) ||
           members[i].world!=r->world || members[i].kind!=members[0].kind)return 0;
        for(j=0u;j<i;++j)if(ExpandedClubKey_Equal(members[i],members[j]))return 0;
        memset(&rows[i],0,sizeof rows[i]);rows[i].club=members[i];
    }
    seen=(AggregateSeen *)calloc(nsources,sizeof *seen);
    if(!seen)return 0;
    c.r=r;c.edition=sources[anchor].edition;c.stage=0u;c.rules=rules;
    c.name_cmp=name_cmp;c.user=user;c.sources=sources;c.nsources=nsources;
    for(i=0u;i<r->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        const ExpandedFixtureLedgerEntry *l=&r->ledger.entries[i];
        ExpCeTableRow delta[2]={0};
        ExpFixtureScoreLite score;
        int hi,ai;
        for(j=0u;j<nsources;++j)
            if(f->key.stage==sources[j].stage &&
               ExpandedEditionKey_Equal(f->key.edition,sources[j].edition))break;
        if(j==nsources)continue;
        if(!ExpandedFixtureKey_Equal(f->key,l->key) || f->key.replay ||
           !f->event_id || l->state!=EXP_FIXTURE_PLAYED ||
           seen[j].fixtures>=sources[j].fixtures)goto done;
        ++seen[j].fixtures;
        hi=row_find(rows,nmembers,f->home);ai=row_find(rows,nmembers,f->away);
        if(hi<0 || ai<0 || hi==ai)goto done;
        score.home=l->score.home;score.away=l->score.away;
        score.pen=(l->score.flags&EXP_CE_SCORE_PENALTIES)!=0u;
        score.pen_home=l->score.penalties_home;score.pen_away=l->score.penalties_away;
        row_apply(&delta[0],&delta[1],&score,rules);
        if(!aggregate_add_row(&rows[hi],&delta[0]) ||
           !aggregate_add_row(&rows[ai],&delta[1]))goto done;
        if(l->score.flags&EXP_CE_SCORE_START_HISTORY)++seen[j].historical;
    }
    for(i=0u;i<nsources;++i) {
        const HistoryRule *history=history_find(sources[i].edition,sources[i].stage);
        if(seen[i].fixtures!=sources[i].fixtures)goto done;
        if(history && history->carry_stage){
            for(j=0u;j<nsources;++j)
                if(sources[j].stage==history->carry_stage &&
                   ExpandedEditionKey_Equal(sources[j].edition,sources[i].edition))break;
            if(j==nsources || !history_find(sources[i].edition,history->carry_stage))goto done;
        }
        if(seen[i].historical || history) {
            if(!history || seen[i].historical!=history->played)goto done;
            for(j=0u;j<history->count;++j) {
                uint64_t earned=0u;
                uint32_t q;
                int primary=0;
                for(k=0u;k<nmembers && rows[k].club.stable_club!=history->deductions[j].club;++k){}
                if(k==nmembers || rows[k].points<history->deductions[j].points)goto done;
                for(q=0u;q<r->fixture_count;++q) {
                    const ExpandedUniversalFixture *f=&r->fixtures[q];
                    const ExpandedFixtureLedgerEntry *l=&r->ledger.entries[q];
                    ExpCeTableRow delta[2]={0};
                    ExpFixtureScoreLite score;
                    int side;
                    if((f->key.stage!=sources[i].stage &&
                        (!history->carry_stage || f->key.stage!=history->carry_stage)) ||
                       !ExpandedEditionKey_Equal(f->key.edition,sources[i].edition))continue;
                    side=ExpandedClubKey_Equal(f->home,rows[k].club)?0:
                         ExpandedClubKey_Equal(f->away,rows[k].club)?1:-1;
                    if(side<0)continue;
                    if(f->key.stage==sources[i].stage)primary=1;
                    score.home=l->score.home;score.away=l->score.away;
                    score.pen=(l->score.flags&EXP_CE_SCORE_PENALTIES)!=0u;
                    score.pen_home=l->score.penalties_home;score.pen_away=l->score.penalties_away;
                    row_apply(&delta[0],&delta[1],&score,rules);
                    earned+=delta[side].points;
                }
                if(!primary || earned<history->deductions[j].points)goto done;
                rows[k].points-=history->deductions[j].points;
            }
        }
    }
    for(i=0u;i<nmembers;++i)if(rows[i].played!=expected_games[i])goto done;
    for(i=0u;rules->youth_minimum && i<nsources;++i)  /* one campaign per source stage */
        for(j=0u;j<nmembers;++j) {
            const uint32_t drop=youth_drop(r,sources[i].edition,sources[i].stage,rules,rows[j].club);
            rows[j].points-=drop<rows[j].points?drop:rows[j].points;
        }
    for(i=0u;i<r->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        int hi,ai;
        if(!fixture_in(&c,f))continue;
        hi=row_find(rows,nmembers,f->home);ai=row_find(rows,nmembers,f->away);
        if(hi<0 || ai<0 || !aggregate_opponents(&rows[hi],&rows[ai]) ||
           !aggregate_opponents(&rows[ai],&rows[hi]))goto done;
    }
    prior_cup_bonus(sources[0].edition,1,rows,nmembers);
    if(!rank_segment(&c,rows,0u,nmembers,0u))goto done;
    for(i=0u;i<nmembers;++i)rows[i].rank=i+1u;
    *used=nmembers;ok=1;
done:
    free(seen);return ok;
}

int ExpCeTable_StageComplete(const ExpandedUniversalRegistry *r,
                             ExpandedEditionKey edition,uint32_t stage,
                             uint32_t *fixtures)
{
    uint32_t i,n=0u;
    if(fixtures)*fixtures=0u;
    if(!r || !r->fixtures || r->fixture_count!=r->ledger.count)return 0;
    {   TbRows tr;uint32_t z;
    tb_rows(r,edition,stage,&tr);
    for(z=0;z<TB_COUNT(tr,r);++z) {
        const ExpandedUniversalFixture *f;
        i=TB_AT(tr,z);f=&r->fixtures[i];
        if(!ExpandedEditionKey_Equal(f->key.edition,edition) ||
           f->key.stage!=stage)continue;
        ++n;
        if(r->ledger.entries[i].state!=EXP_FIXTURE_PLAYED){tb_rows_free(&tr);return 0;}
    }
    tb_rows_free(&tr);}
    if(fixtures)*fixtures=n;
    return n>0u;
}
/* adds one played match to a club's {points, wins, goal difference, goals for} */
static void campaign_add(int *v,ExpandedClubKey c,const ExpandedUniversalFixture *f,
                         const ExpandedFixtureLedgerEntry *l)
{
    const int home=ExpandedClubKey_Equal(f->home,c);
    int mine,other;
    if(!home && !ExpandedClubKey_Equal(f->away,c))return;
    mine=home?l->score.home:l->score.away;
    other=home?l->score.away:l->score.home;
    v[0]+=mine>other?3:mine==other?1:0;
    v[1]+=mine>other;
    v[2]+=mine-other;
    v[3]+=mine;
}
ExpCeTieResult ExpCeTie_Resolve(const ExpandedUniversalRegistry *r,
                                ExpandedEditionKey edition,uint32_t stage,
                                uint32_t tie,const ExpCeMatchRules *rules,
                                ExpandedClubKey *winner,ExpandedClubKey *loser)
{
    const ExpandedUniversalFixture *leg[2]={0,0};
    const ExpandedFixtureLedgerEntry *led[2]={0,0};
    uint32_t i,legs;
    uint32_t a_goals=0,b_goals=0,a_away=0,b_away=0;
    ExpandedClubKey a,b;
    const ExpandedFixtureLedgerEntry *last;
    if(winner)*winner=(ExpandedClubKey){0};
    if(loser)*loser=(ExpandedClubKey){0};
    if(!r || !rules || !winner || !loser || !tie || !rules->needs_winner ||
       !r->fixtures || r->fixture_count!=r->ledger.count)
        return EXP_CE_TIE_INVALID;
    legs=rules->legs;
    {   TbRows tr;uint32_t z;
    tb_rows(r,edition,stage,&tr);
    for(z=0;z<TB_COUNT(tr,r);++z) {
        const ExpandedUniversalFixture *f;
        i=TB_AT(tr,z);f=&r->fixtures[i];
        if(!ExpandedEditionKey_Equal(f->key.edition,edition) ||
           f->key.stage!=stage || f->key.tie!=tie)continue;
        if(f->key.leg>=legs || f->key.replay || leg[f->key.leg]){tb_rows_free(&tr);
            return EXP_CE_TIE_INVALID;}
        leg[f->key.leg]=f;led[f->key.leg]=&r->ledger.entries[i];
    }
    tb_rows_free(&tr);}
    for(i=0;i<legs;++i)
        if(!leg[i])return EXP_CE_TIE_INVALID;
    a=leg[0]->home;b=leg[0]->away;
    if(legs==2u && (!ExpandedClubKey_Equal(leg[1]->home,b) ||
                    !ExpandedClubKey_Equal(leg[1]->away,a)))
        return EXP_CE_TIE_INVALID;
    for(i=0;i<legs;++i) {
        if(led[i]->state==EXP_FIXTURE_CLAIMED)return EXP_CE_TIE_PENDING;
        if(led[i]->state!=EXP_FIXTURE_PLAYED)return EXP_CE_TIE_PENDING;
    }
    a_goals=led[0]->score.home;b_goals=led[0]->score.away;b_away=led[0]->score.away;
    if(legs==2u) {
        a_goals+=led[1]->score.away;b_goals+=led[1]->score.home;
        a_away=led[1]->score.away;
    }
    last=led[legs-1u];
    if(rules->rank_tiebreak==3u && legs==2u) {
        /* points over the two legs only (goals do not count): level = better regular rank below */
        const int one=led[0]->score.home>led[0]->score.away?1:led[0]->score.home<led[0]->score.away?-1:0;
        const int two=led[1]->score.away>led[1]->score.home?1:led[1]->score.away<led[1]->score.home?-1:0;
        const int pa=3*((one>0)+(two>0))+(one==0)+(two==0),pb=3*((one<0)+(two<0))+(one==0)+(two==0);
        if(pa!=pb){*winner=pa>pb?a:b;*loser=pa>pb?b:a;}
        else {*winner=b;*loser=a;}
        return EXP_CE_TIE_DECIDED;
    }
    if(rules->rank_tiebreak==4u || rules->rank_tiebreak==5u) {
        /* relegation play-off added to the first-phase campaign: points, wins, goal difference, goals;
         * still level = the better ranked side (b, host of the second leg) */
        int v[2][4]={{0,0,0,0},{0,0,0,0}};
        uint32_t g,z;
        for(g=1u;g<=24u;++g) {   /* every first-phase group (EXP_CE_MAX_GROUPS) */
            TbRows tr;
            tb_rows(r,edition,EXP_CE_STAGE(0u,g),&tr);
            for(z=0;z<TB_COUNT(tr,r);++z) {
                const ExpandedUniversalFixture *f;
                const ExpandedFixtureLedgerEntry *l;
                i=TB_AT(tr,z);f=&r->fixtures[i];l=&r->ledger.entries[i];
                if(!ExpandedEditionKey_Equal(f->key.edition,edition) ||
                   f->key.stage!=EXP_CE_STAGE(0u,g) || l->state!=EXP_FIXTURE_PLAYED)continue;
                campaign_add(v[0],a,f,l);campaign_add(v[1],b,f,l);
            }
            tb_rows_free(&tr);
        }
        if(rules->rank_tiebreak==5u && EXP_CE_STAGE_PHASE(stage)) {
            /* second leg played as its own phase: the first leg is the phase before */
            const uint32_t prev=EXP_CE_STAGE(EXP_CE_STAGE_PHASE(stage)-1u,EXP_CE_KO_GROUP);
            TbRows tr;
            tb_rows(r,edition,prev,&tr);
            for(z=0;z<TB_COUNT(tr,r);++z) {
                const ExpandedUniversalFixture *f;
                const ExpandedFixtureLedgerEntry *l;
                i=TB_AT(tr,z);f=&r->fixtures[i];l=&r->ledger.entries[i];
                if(!ExpandedEditionKey_Equal(f->key.edition,edition) ||
                   f->key.stage!=prev || l->state!=EXP_FIXTURE_PLAYED)continue;
                campaign_add(v[0],a,f,l);campaign_add(v[1],b,f,l);
            }
            tb_rows_free(&tr);
        }
        for(i=0;i<legs;++i){campaign_add(v[0],a,leg[i],led[i]);campaign_add(v[1],b,leg[i],led[i]);}
        for(i=0;i<4u && v[0][i]==v[1][i];++i){}
        /* still level: the better ranked side, host of the second leg (4: b; 5: a) */
        if(i<4u?v[0][i]>v[1][i]:rules->rank_tiebreak==5u){*winner=a;*loser=b;}
        else {*winner=b;*loser=a;}
        return EXP_CE_TIE_DECIDED;
    }
    if(a_goals!=b_goals) {
        *winner=a_goals>b_goals?a:b;*loser=a_goals>b_goals?b:a;
        return EXP_CE_TIE_DECIDED;
    }
    if(rules->away_goals && legs==2u && a_away!=b_away) {
        *winner=a_away>b_away?a:b;*loser=a_away>b_away?b:a;
        return EXP_CE_TIE_DECIDED;
    }
    if((last->score.flags&EXP_CE_SCORE_PENALTIES) &&
       last->score.penalties_home!=last->score.penalties_away) {
        /* the deciding leg's home side is b on a 2-leg tie, a otherwise */
        const ExpandedClubKey home=legs==2u?b:a,away=legs==2u?a:b;
        const int home_wins=last->score.penalties_home>last->score.penalties_away;
        *winner=home_wins?home:away;*loser=home_wins?away:home;
        return EXP_CE_TIE_DECIDED;
    }
    if(rules->rank_tiebreak) {
        /* v309: the better regular-season rank advances. higher_home makes it
         * the host of the deciding leg (b on a 2-leg tie, a otherwise). */
        const ExpandedClubKey home=legs==2u?b:a,away=legs==2u?a:b;
        *winner=home;*loser=away;
        return EXP_CE_TIE_DECIDED;
    }
    return EXP_CE_TIE_UNRESOLVED;
}
int ExpCeTie_MatchContext(const ExpandedUniversalRegistry *r,
                          const ExpandedUniversalFixture *f,
                          const ExpCeMatchRules *rules,uint8_t *decides_tie,
                          uint16_t *home_first,uint16_t *away_first)
{
    uint32_t i;
    if(decides_tie)*decides_tie=0u;
    if(home_first)*home_first=0u;
    if(away_first)*away_first=0u;
    if(!r || !f || !rules || !decides_tie || !home_first || !away_first)return 0;
    if(!rules->needs_winner)return 1;
    if(rules->legs==1u){*decides_tie=1u;return 1;}
    if(f->key.leg==0u)return 1; /* first leg: a level score is final */
    {   TbRows tr;uint32_t z;
    tb_rows(r,f->key.edition,f->key.stage,&tr);
    for(z=0;z<TB_COUNT(tr,r);++z) {
        const ExpandedUniversalFixture *g;
        const ExpandedFixtureLedgerEntry *l;
        i=TB_AT(tr,z);g=&r->fixtures[i];l=&r->ledger.entries[i];
        if(!ExpandedEditionKey_Equal(g->key.edition,f->key.edition) ||
           g->key.stage!=f->key.stage || g->key.tie!=f->key.tie ||
           g->key.leg!=0u)continue;
        tb_rows_free(&tr);
        if(l->state!=EXP_FIXTURE_PLAYED ||
           !ExpandedClubKey_Equal(g->home,f->away) ||
           !ExpandedClubKey_Equal(g->away,f->home))return 0;
        /* first leg seen from THIS match's home side */
        *home_first=l->score.away;*away_first=l->score.home;
        *decides_tie=1u;
        return 1;
    }
    tb_rows_free(&tr);}
    return 0;
}
