/* SWOS Expanded — Fase 2 universal Competition Engine lifecycle.
 * See include/expanded_ce_engine.h. Pure C11 (planner needs SWOS_SDL_BUILD
 * only because of its file guard; no SDL symbol is used here).
 */
#include "expanded_ce_engine.h"
#include "expanded_ce_geo.h"
#include "expanded_ce_pool_transition.h"
#include "expanded_ce_affiliates.h"
#include "expanded_ce_joint_rounds.h"
#include "expanded_ce_regional_exchange.h"
#include "expanded_ce_ranked_playoff.h"
#include "expanded_ce_rank_qualification.h"
#include "expanded_universal_date_planner.h"
#include "expanded_universal_pairings.h"
#include "expanded_world_time.h"
#include "mjson.h"
#include "expanded_fifa_ranking.h"
#include "expanded_ce_calendar_validator.h"
#include "expanded_international_windows.h"
#include "expanded_ce_discipline.h"
#include "expanded_ce_draw.h"
#include "expanded_ce_player_discipline.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Sparse derived annual summaries, owned by the SAME CE snapshot/UL writer.
 * No copied fixture results, and no allocation for rank-only definitions. */
typedef struct CeAnnualSummary {
    ExpandedEditionKey key;
    uint32_t n;
    ExpCeAnnualTotal rows[EXP_CE_MAX_ENTRANTS];
} CeAnnualSummary;
static struct {
    ExpCeDef *defs;
    uint32_t ndefs, cdefs;
    ExpCeEdition *eds;
    uint32_t neds, ceds;
    ExpCePostponement *posts;
    uint32_t nposts, cposts;
    CeAnnualSummary *annual;
    uint32_t nannual,cannual;
    uint16_t world;
    uint32_t last_def; /* lookup cache */
} s_ce;

/* Direct def_id -> index map and same-day Tick memo. */
static uint32_t *s_def_hash;
static uint32_t s_def_hash_cap;
static int32_t s_tick_cache_day=INT32_MIN;
static uint64_t s_tick_cache_sig;
static int s_tick_cache_valid;
static int32_t s_filter_last_day;
static int s_filter_day_valid;
static uint32_t s_filter_seen,s_filter_skipped,s_filter_full;
static uint32_t s_filter_last_total,s_filter_last_sleeping;
static void def_index_clear(void){free(s_def_hash);s_def_hash=NULL;s_def_hash_cap=0u;}
static void def_index_rebuild(void)
{
    uint32_t cap=16u,i;
    while(cap<s_ce.ndefs*2u+2u)cap<<=1;
    free(s_def_hash);s_def_hash=NULL;s_def_hash_cap=cap;
    s_def_hash=(uint32_t *)calloc(cap,sizeof *s_def_hash);
    if(!s_def_hash){s_def_hash_cap=0u;return;}
    for(i=0u;i<s_ce.ndefs;++i) {
        uint32_t h=(s_ce.defs[i].id*2654435761u)&(cap-1u);
        while(s_def_hash[h])h=(h+1u)&(cap-1u);
        s_def_hash[h]=i+1u;
    }
}
static int ce_grow(void **arr,uint32_t *cap,uint32_t need,size_t size)
{
    uint32_t next;
    void *p;
    if(need<=*cap)return 1;
    next=*cap?*cap:16u;
    while(next<need){if(next>0x7fffffffu)return 0;next*=2u;}
    if(!size || (size_t)next>SIZE_MAX/size)return 0;
    p=realloc(*arr,(size_t)next*size);
    if(!p)return 0;
    *arr=p;*cap=next;
    return 1;
}
static ExpCeEdition *ed_find(ExpandedEditionKey k);
static ExpCeDef *def_find(uint32_t id);
static const ExpCeTableRules *ce_opening_rules(ExpandedEditionKey k);
static uint32_t ce_empty_wins(void *u,ExpandedEditionKey k,uint32_t stage,uint32_t real_clubs);
/* v00.13.355 data of the generic table criteria ACCESS_LIST / DISCIPLINE */
static uint32_t ce_access_rank(void *u,ExpandedEditionKey k,ExpandedClubKey c)
{
    const ExpCeEdition *e=ed_find(k);
    uint32_t i;
    (void)u;
    if(!e)return 0u;
    for(i=0;i<e->nentrants;++i)
        if(ExpandedClubKey_Equal(e->entrants[i].club,c))return e->entrants[i].seed;
    return 0u;
}
static uint32_t ce_interim_rank(void *u,ExpandedEditionKey k,ExpandedClubKey c)
{
    const ExpCeEdition *e=ed_find(k);
    uint32_t i;
    (void)u;
    if(!e)return 0u;
    for(i=0;i<e->ninterim;++i)if(e->interim_order[i]==c.stable_club)return i+1u;
    return 0u;
}
static uint32_t ce_empty_wins(void *u,ExpandedEditionKey k,uint32_t stage,uint32_t real_clubs)
{
    const ExpCeEdition *e=ed_find(k);
    const ExpCeDef *d;
    const ExpCePhaseDef *ph;
    uint32_t p=EXP_CE_STAGE_PHASE(stage),g=EXP_CE_STAGE_GROUP(stage),total,cap;
    (void)u;
    if(!e)return 0u;
    d=def_find(e->def_id);
    if(!d || p>=d->nphases)return 0u;
    ph=&d->phases[p];
    if(ph->kind!=EXP_CE_PHASE_TABLE || !ph->empty_slots || ph->groups<1u || g<1u || g>ph->groups)return 0u;
    total=e->nentrants+(uint32_t)ph->empty_slots;
    if(total%ph->groups)return 0u;
    cap=total/ph->groups;
    if(real_clubs>=cap)return 0u;
    return (cap-real_clubs)*(ph->meetings?ph->meetings:1u);
}
/* v00.13.358 FIFA ranking position (1 = best) of a national team, 0 unknown */
static uint32_t ce_fifa_rank(void *u,ExpandedEditionKey k,ExpandedClubKey c)
{
    const int ix=ExpFifa_FindClub(c.stable_club);
    uint32_t i,pos=1u;
    const ExpFifaNation *me;
    (void)u;(void)k;
    if(ix<0 || !(me=ExpFifa_Nation((uint32_t)ix)))return 0u;
    for(i=0;i<ExpFifa_Count();++i){const ExpFifaNation *o=ExpFifa_Nation(i);
        if(o && (o->points>me->points || (o->points==me->points && o->seed_index<me->seed_index)))++pos;}
    return pos;
}
static int ce_discipline_of(void *u,uint64_t id,uint32_t *h,uint32_t *a)
{(void)u;return ExpCeDisc_Get(id,h,a);}
static int ce_reds_of(void *u,uint64_t id,uint32_t *h,uint32_t *a)
{(void)u;return ExpCeDisc_GetReds(id,h,a);}
static int ce_youth_of(void *u,uint64_t id,uint32_t *h,uint32_t *a)
{(void)u;return ExpCeDisc_GetYouth(id,h,a);}
/* ---- v00.13.357 CONSTRAINED_POTS group specs (pool, reset with the defs) ---- */
#define EXP_CE_GSPEC_MAX 16u
#define EXP_CE_PH_MAX 8u
typedef struct ExpCeGroupSpec {
    ExpDrawSpec draw;
    uint8_t ngroups, size[EXP_CE_MAX_GROUPS];
    uint8_t pot_size[EXP_DRAW_MAX_POTS];
    uint8_t nph;                       /* placeholders: KO ties of another competition */
    uint32_t ph_comp[EXP_CE_PH_MAX];
    uint8_t ph_phase[EXP_CE_PH_MAX], ph_tie[EXP_CE_PH_MAX];
    uint8_t win_tag, lose_tag, commit_tag;
    uint8_t ncommit;                   /* teams in these KO phases of a competition */
    uint32_t commit_comp[4];
    uint8_t commit_phase[4];
    uint8_t committed_last;            /* tagged item takes the last slot of its group */
    uint8_t ntpl;                      /* round templates per group size */
    uint8_t tpl_size[3], tpl_off[3], tpl_nr[3], tpl_nm[3];
    uint8_t tpl[3][16][8][2];
    /* v00.13.357 final-tournament draw: pot 1 policy (mandatory teams, best of
     * a set when none of it is in pot 1), fixed group/slot of listed teams,
     * slot 1 for the pot-1 team, and one date per group match (first edition) */
    uint8_t nmand, nbest, nfixed, slot1_pot, has_match_days;
    uint8_t pot1_auto;                 /* v00.13.360 the edition's automatic qualifiers (hosts) in pot 1 */
    int32_t early_day;                 /* v00.13.358 early draw day (first edition), 0 none */
    uint8_t placeholder_pot;           /* 1-based pot of the play-off placeholders */
    uint32_t mand[4], best[4], fixed_team[8];
    uint8_t fixed_group[8], fixed_slot[8];
    int32_t match_day[EXP_CE_MAX_GROUPS][8][4];
} ExpCeGroupSpec;
static ExpCeGroupSpec s_gspec[EXP_CE_GSPEC_MAX];
static uint8_t s_gspec_later[EXP_CE_GSPEC_MAX];   /* v00.13.462 the draw serves the LATER editions of a tournament whose first edition lists its real groups */
static int gspec_later_only(const ExpCePhaseDef *p);

static uint32_t s_ngspec;
#define EXP_CE_PH_ID(gs,i,side) (0xF000u|((uint32_t)(gs)<<8)|((uint32_t)(i)<<1)|(uint32_t)(side))
static int ph_decode(uint32_t stable,uint32_t *gs,uint32_t *i,uint32_t *side)
{
    if((stable&0xF000u)!=0xF000u || stable>0xFFFFu)return 0;
    *gs=(stable>>8)&0xFu;*i=(stable>>1)&0x7Fu;*side=stable&1u;
    return *gs>=1u && *gs<=s_ngspec && *i<s_gspec[*gs-1u].nph;
}
/* Joint schedule templates belong to definitions, not the save or fixture
 * ledger. Pointer-free phase handles remain stable during definition copies. */
typedef struct CeJointSeed {
    int32_t day;                 /* original actual date, even if unfinished */
    int32_t recovery_day;        /* optional verified future date, never a result */
    uint16_t hg,ag;
    uint8_t state;               /* 1 verified PLAYED, 2 approved unfinished */
} CeJointSeed;
typedef struct CeJoint {
    uint32_t size,meetings,cross,rounds;
    uint8_t *pairs;
    /* Opt-in first edition only. All prefix slots have a verified witness
     * or the one explicitly unresolved recovery; the rest are templates. */
    uint8_t *first_pairs;
    CeJointSeed *seed;
    uint32_t prefix,pending;
    int32_t cutoff;
    uint64_t deduction_hash;
    ExpandedClubKey first_keys[EXP_CE_MAX_ENTRANTS];
} CeJoint;
static CeJoint *s_joint;
static uint32_t s_njoint;
static const CeJoint *joint_find(uint32_t id)
{return id && id<=s_njoint?&s_joint[id-1u]:NULL;}
static void joint_reset(void)
{
    uint32_t i;
    for(i=0u;i<s_njoint;++i){
        free(s_joint[i].pairs);free(s_joint[i].first_pairs);free(s_joint[i].seed);
    }
    free(s_joint);s_joint=NULL;s_njoint=0u;
}

/* Ordinary first-edition table programme. It is immutable definition
 * evidence; the CE registry remains the only fixture/result authority. */
typedef struct CeOrdMatch {
    ExpandedClubKey home,away;
    int32_t day; /* result or published date; 0 = dated by the CE */
    uint16_t hg,ag;
    uint8_t played; /* 1 only for an actual pre-START result */
} CeOrdMatch;
typedef struct CeOrdGroup {
    uint32_t size,rounds,prefix,per_round;
    CeOrdMatch *matches;
} CeOrdGroup;
typedef struct CeOrdSeed {
    uint32_t def,ngroups;
    uint16_t year;
    uint8_t phase; /* TABLE phase the programme belongs to (a later one: played before START too) */
    int32_t cutoff;
    uint64_t deduction_hash;
    CeOrdGroup groups[EXP_CE_MAX_GROUPS];
} CeOrdSeed;
static CeOrdSeed *s_ord;
static uint32_t s_nord;
static void ord_free(CeOrdSeed *x)
{
    uint32_t g;
    for(g=0u;g<x->ngroups;++g)free(x->groups[g].matches);
}
static void ord_reset(void)
{
    uint32_t i;
    for(i=0u;i<s_nord;++i)ord_free(&s_ord[i]);
    free(s_ord);s_ord=NULL;s_nord=0u;
}
static const CeOrdSeed *ord_find_phase(uint32_t def,uint16_t year,uint32_t phase)
{
    uint32_t i;
    for(i=0u;i<s_nord;++i)
        if(s_ord[i].def==def && s_ord[i].year==year && s_ord[i].phase==phase)return &s_ord[i];
    return NULL;
}
static const CeOrdSeed *ord_find(uint32_t def,uint16_t year){return ord_find_phase(def,year,0u);}
static const CeOrdMatch *ord_match(const CeOrdSeed *x,const ExpandedUniversalFixture *f)
{
    uint32_t g;
    const CeOrdGroup *gr;
    const CeOrdMatch *m;
    if(!x || !f || EXP_CE_STAGE_PHASE(f->key.stage)!=x->phase || f->key.leg || f->key.replay ||
       (f->competition_type!=0u && f->competition_type!=2u) || !f->key.tie)return NULL;
    g=EXP_CE_STAGE_GROUP(f->key.stage);
    if(!g || g>x->ngroups)return NULL;
    gr=&x->groups[g-1u];
    if(f->key.tie>gr->rounds*gr->per_round)return NULL;
    m=&gr->matches[f->key.tie-1u];
    if(!ExpandedClubKey_Equal(m->home,f->home) || !ExpandedClubKey_Equal(m->away,f->away))return NULL;
    if(m->played ? f->day_index!=m->day :
       m->day ? f->day_index<x->cutoff : f->day_index<=x->cutoff)return NULL;
    return m;
}
static int ord_ledger_valid(const CeOrdSeed *x,const ExpandedUniversalRegistry *r,
                            ExpandedEditionKey ed)
{
    uint32_t i,seen[EXP_CE_MAX_GROUPS]={0};
    if(!x || !r || r->fixture_count!=r->ledger.count)return 0;
    for(i=0u;i<r->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        const ExpandedFixtureLedgerEntry *l=&r->ledger.entries[i];
        const CeOrdMatch *m;
        if(!ExpandedEditionKey_Equal(f->key.edition,ed) || EXP_CE_STAGE_PHASE(f->key.stage)!=x->phase)continue;
        m=ord_match(x,f);
        if(!m || !ExpandedFixtureKey_Equal(f->key,l->key))return 0;
        if(m->played) {
            if(l->state!=EXP_FIXTURE_PLAYED || l->score.home!=m->hg || l->score.away!=m->ag ||
               l->score.penalties_home || l->score.penalties_away ||
               l->score.flags!=(EXP_CE_SCORE_START_HISTORY|EXP_CE_SCORE_HISTORICAL|EXP_CE_SCORE_HISTORICAL_PRE))return 0;
        } else if(l->score.flags&(EXP_CE_SCORE_START_HISTORY|EXP_CE_SCORE_HISTORICAL|EXP_CE_SCORE_HISTORICAL_PRE))return 0;
        ++seen[EXP_CE_STAGE_GROUP(f->key.stage)-1u];
    }
    for(i=0u;i<x->ngroups;++i)if(seen[i]!=x->groups[i].rounds*x->groups[i].per_round)return 0;
    return 1;
}
/* Every seeded phase of an edition: a phase not generated yet has nothing to check. */
static int ord_edition_valid(const CeOrdSeed *all,uint32_t n,uint32_t def,uint16_t year,
                             const ExpandedUniversalRegistry *r,ExpandedEditionKey ed)
{
    uint32_t i,k;
    for(i=0u;i<n;++i) {
        const CeOrdSeed *x=&all[i];
        if(x->def!=def || x->year!=year)continue;
        if(x->phase) {
            for(k=0u;k<r->fixture_count;++k)
                if(ExpandedEditionKey_Equal(r->fixtures[k].key.edition,ed) &&
                   EXP_CE_STAGE_PHASE(r->fixtures[k].key.stage)==x->phase)break;
            if(k==r->fixture_count)continue;
        }
        if(!ord_ledger_valid(x,r,ed))return 0;
    }
    return 1;
}
static void ExpCe_AllocReset(void);
static void sx_clear(void);
static int ce_stage_rows(const ExpandedUniversalRegistry *r,ExpandedEditionKey ed,uint32_t st,uint32_t *pos,uint32_t cap,uint32_t *n);
/* ---- v00.13.360 verified historical fixtures/results (definition "historical") ---- */
typedef struct ExpCeHist {
    uint32_t def,home,away;
    int32_t day;
    uint16_t year,hg,ag,ph,pa;
    uint16_t start_ko_tie;         /* nonzero: exact first-edition club KO witness */
    uint8_t start_leg;             /* two-legged witness: 0 first leg, 1 return */
    uint8_t phase,group,flags;
} ExpCeHist;
static ExpCeHist *s_hist;
static uint32_t s_nhist,s_caphist;
static void hist_reset(void){free(s_hist);s_hist=NULL;s_nhist=s_caphist=0u;}
static void pd_enter(const ExpCeDef *d,const ExpCeEdition *e,uint32_t p);
static void tick_rows_clear(void);
static void due_rows_clear(void);
/* Reviewed family routing is definition data, never persisted a second time.
 * It is immutable until the next definition load. */
typedef struct CeRegionRoute {
    uint32_t club;
    uint16_t upper,lower;
    int32_t x,y;                  /* GEOGRAPHIC: longitude (scaled to the latitude degree) and latitude, 1e-4 degrees */
} CeRegionRoute;
typedef struct CeRegional {
    uint32_t family,nroutes,caproutes;
    uint16_t upper,lower;
    uint8_t geo;                  /* routing_policy GEOGRAPHIC: the groups of each tier are redrawn every season */
    int32_t ax[16],ay[16];        /* one anchor per group */
    CeRegionRoute *routes;
    uint64_t hash;
} CeRegional;
static CeRegional *s_regional;
static uint32_t s_nregional;
static void regional_free(CeRegional *a,uint32_t n)
{
    uint32_t i;
    for(i=0u;i<n;++i)free(a[i].routes);
    free(a);
}
static const CeRegional *regional_find(uint32_t family)
{
    uint32_t i;
    for(i=0u;i<s_nregional;++i)if(s_regional[i].family==family)return &s_regional[i];
    return NULL;
}
static const CeRegionRoute *regional_route(const CeRegional *a,uint32_t club)
{
    uint32_t i;
    for(i=0u;i<a->nroutes;++i)if(a->routes[i].club==club)return &a->routes[i];
    return NULL;
}
/* A native four-tier family with two regional bottom paths. All movement
 * selectors refer to the current CE edition, never fixed club winners. */
typedef struct CePyramidPick { uint8_t kind,phase,group; uint16_t rank; } CePyramidPick;
typedef struct CePyramidRoute { uint32_t club; uint8_t home; } CePyramidRoute;
typedef struct CePyramid {
    uint32_t family,annual,nroutes,nseed;
    uint32_t decider_two,decider_more,decider_again; /* on-demand definitions: level boundary = real match(es) */
    uint8_t table_boundary; /* opt-in: full table criteria, neutral match for two, LOT for more */
    uint64_t hash;
    CePyramidRoute *routes;
    ExpCeAnnualSeedRow *seed;
    uint8_t nu[4],nd[4],keep_groups[4],annual_draw,fixed_rel,table_order;
    uint32_t pools[2],direct[2];
    CePyramidPick up[4][EXP_CE_MAX_ENTRANTS],down[4][EXP_CE_MAX_ENTRANTS];
    /* "berth": every `berth_every` seasons from `berth_year` the winner of the cup `berth_cup` (a regional
     * selection, edition of the year before) goes up to the second division, and the two promotion picks
     * berth_pick[..]={tier,index} play one tie for the place left. The selections live in the pools of
     * their area but are never drawn into a division; the pool sizes then follow the real membership. */
    uint32_t berth_cup,berth_playoff;
    uint16_t berth_year,berth_every;
    uint8_t berth_pick[2][2];
    uint32_t nselect,select[64];
} CePyramid;
static CePyramid *s_pyramid;
static uint32_t s_npyramid;
/* A two-division family whose league is the first tournament of the year. Movements are
 * decided after the second tournament (`annual`, one per division): both divisions drop
 * their two worst points-per-match averages over the seasons of annual_average_years;
 * the second division promotes by its two champions and the whole-year table, with two
 * on-demand finals when the rules need them. */
typedef struct CeSemester {
    uint32_t family,annual[2],grand,playoff;
    ExpCeAnnualSeedRow *seed[2];
    uint32_t nseed[2];
} CeSemester;
#define EXP_CE_MAX_SEMESTER 8u
static CeSemester s_semester[EXP_CE_MAX_SEMESTER];
static uint32_t s_nsemester;
static void avgseed_reset(void);
struct CeAvgSeed {uint32_t def;ExpCeAnnualSeedRow *rows;uint32_t n;};
typedef struct CeAvgSeed CeAvgSeed;
static const CeAvgSeed *avgseed_find(uint32_t def);
static int cut_tie_pair(const ExpandedUniversalRegistry *r,const ExpCeHost *host,const ExpCeDef *d,const ExpCeEdition *e,
                        uint32_t k,ExpandedClubKey *worse,ExpandedClubKey *better);
static void semester_reset(void)
{
    uint32_t i;
    for(i=0u;i<s_nsemester;++i){free(s_semester[i].seed[0]);free(s_semester[i].seed[1]);}
    memset(s_semester,0,sizeof s_semester);s_nsemester=0u;
    avgseed_reset();
}
static const CeSemester *semester_find(uint32_t family)
{
    uint32_t i;
    for(i=0u;i<s_nsemester;++i)if(s_semester[i].family==family)return &s_semester[i];
    return NULL;
}
static void pyramid_reset(void)
{
    semester_reset();
    uint32_t i;
    for(i=0u;i<s_npyramid;++i){free(s_pyramid[i].routes);free(s_pyramid[i].seed);}
    free(s_pyramid);s_pyramid=NULL;s_npyramid=0u;
}
static const CePyramid *pyramid_find(uint32_t family)
{
    uint32_t i;
    for(i=0u;i<s_npyramid;++i)if(s_pyramid[i].family==family)return &s_pyramid[i];
    return NULL;
}
static int pyramid_home(void *u,uint32_t club,uint32_t *out)
{
    const CePyramid *cfg=u;uint32_t i;
    for(i=0u;i<cfg->nroutes;++i)if(cfg->routes[i].club==club){*out=cfg->routes[i].home;return 1;}
    return 0;
}
/* Two native divisions fed by one reserve pool split by area (league_calendar row "area_exchange"):
 * every club belongs to an area, the second tier opens with two groups per area, the last of each of those
 * groups goes to the pool and as many pool clubs of the same area are drawn back. The pool never changes size. */
#define CE_AREA_CLUBS 256u
typedef struct CeArea {
    uint32_t family,playoff,areas,n,club[CE_AREA_CLUBS];
    uint8_t area[CE_AREA_CLUBS];
} CeArea;
static CeArea *s_area;
static uint32_t s_narea,s_caparea;
static const CeArea *area_find(uint32_t family)
{
    uint32_t i;
    for(i=0u;i<s_narea;++i)if(s_area[i].family==family)return &s_area[i];
    return NULL;
}
uint32_t ExpCe_AreaPlayoff(uint32_t family)
{
    const CeArea *a=area_find(family);
    return a?a->playoff:0u;
}
static uint32_t area_of(const CeArea *a,uint32_t club)
{
    uint32_t i;
    for(i=0u;i<a->n;++i)if(a->club[i]==club)return a->area[i];
    return 0u;
}
static int32_t *s_busy;
static uint32_t s_busy_n,s_busy_cap;
static void ranking_reset(void);
/* The cup of the season before that gives league points (its "league_bonus") to the table being computed. */
static int prior_cup_final(ExpandedEditionKey edition,int aggregate,uint8_t points[2],ExpandedClubKey out[2])
{
    uint32_t i,j,k;
    const ExpCeEdition *mine=NULL;
    for(i=0u;i<s_ce.neds && !mine;++i)
        if(ExpandedEditionKey_Equal(s_ce.eds[i].key,edition))mine=&s_ce.eds[i];
    if(!mine)return 0;
    for(k=0u;k<s_ce.ndefs;++k) {
        const ExpCeDef *d=&s_ce.defs[k];
        int hit=0;
        if(d->world!=edition.competition.world || (!d->lb_nt && !d->lb_na))continue;
        if(aggregate) {for(j=0u;j<d->lb_na;++j)if(d->lb_annual[j]==edition.competition.stable_competition)hit=1;}
        else {for(j=0u;j<d->lb_nt;++j)if(d->lb_table[j]==edition.competition.stable_competition)hit=1;}
        if(!hit)continue;
        for(i=0u;i<s_ce.neds;++i) {
            const ExpCeEdition *x=&s_ce.eds[i];
            if(x->key.competition.stable_competition!=d->id || x->year+1u!=mine->year ||
               x->state<EXP_CE_ED_COMPLETED || x->nfinal<2u)continue;
            out[0]=(ExpandedClubKey){edition.competition.world,x->final_order[0],EXP_PARTICIPANT_CLUB};
            out[1]=(ExpandedClubKey){edition.competition.world,x->final_order[1],EXP_PARTICIPANT_CLUB};
            points[0]=d->lb_points[0];points[1]=d->lb_points[1];
            return 1;
        }
    }
    return 0;
}
void ExpCe_Reset(void)
{
    ExpCeTable_SetPriorFinal(prior_cup_final);
    ranking_reset();
    free(s_area);s_area=NULL;s_narea=s_caparea=0u;
    free(s_busy);s_busy=NULL;s_busy_n=s_busy_cap=0u;
    regional_free(s_regional,s_nregional);s_regional=NULL;s_nregional=0u;
    pyramid_reset();
    tick_rows_clear();
    s_ngspec=0u;memset(s_gspec,0,sizeof s_gspec);memset(s_gspec_later,0,sizeof s_gspec_later);
    ExpCe_AllocReset();
    hist_reset();joint_reset();ord_reset();
    ExpCeTable_SetHooks(ce_access_rank,ce_discipline_of,NULL);
    ExpCeTable_SetRedsHook(ce_reds_of);
    ExpCeTable_SetYouthHook(ce_youth_of);
    ExpCeTable_SetInterimHook(ce_interim_rank);
    ExpCeTable_SetAutoWinsHook(ce_empty_wins);
    ExpCeTable_SetOpeningHook(ce_opening_rules);
    ExpCeTable_SetFifaHook(ce_fifa_rank);
    ExpCeTable_SetRowsHook(ce_stage_rows);   /* v00.13.376 */
    sx_clear();
    ExpCeTable_HistoryReset();
    def_index_clear();
    s_tick_cache_valid=0;s_filter_day_valid=0;
    free(s_ce.defs);free(s_ce.eds);free(s_ce.posts);free(s_ce.annual);
    memset(&s_ce,0,sizeof s_ce);
}
uint32_t ExpCe_DefinitionCount(void){return s_ce.ndefs;}
int ExpCe_WorldDefinitionsActive(uint16_t world){return s_ce.ndefs!=0u && s_ce.world==world;}
const ExpCeDef *ExpCe_DefinitionAt(uint32_t i){return i<s_ce.ndefs?&s_ce.defs[i]:NULL;}
static ExpCeDef *def_find(uint32_t id)
{
    uint32_t h;
    if(!id || !s_ce.ndefs || !s_def_hash || !s_def_hash_cap)return NULL;
    h=(id*2654435761u)&(s_def_hash_cap-1u);
    while(s_def_hash[h]) {
        const uint32_t i=s_def_hash[h]-1u;
        if(i<s_ce.ndefs && s_ce.defs[i].id==id){s_ce.last_def=i;return &s_ce.defs[i];}
        h=(h+1u)&(s_def_hash_cap-1u);
    }
    return NULL;
}
const ExpCeDef *ExpCe_Definition(uint32_t id){return def_find(id);}
uint32_t ExpCe_EditionCount(void){return s_ce.neds;}
int ExpCe_IsPlaceholderKey(ExpandedClubKey k)
{
    return k.kind==EXP_PARTICIPANT_NATIONAL &&
           (k.stable_club&0xF000u)==0xF000u && k.stable_club<=0xFFFFu;
}
const ExpCeEdition *ExpCe_EditionAt(uint32_t i){return i<s_ce.neds?&s_ce.eds[i]:NULL;}
static ExpCeEdition *ed_find(ExpandedEditionKey k)
{
    uint32_t i;
    for(i=0;i<s_ce.neds;++i)
        if(ExpandedEditionKey_Equal(s_ce.eds[i].key,k))return &s_ce.eds[i];
    return NULL;
}
/* Effective match rules of a phase for one edition: an optional first_edition_legs
 * override applies only to the definition's first edition (default unchanged). */
static ExpCeMatchRules phase_match_rules(const ExpCeDef *d,const ExpCePhaseDef *ph,uint16_t year)
{
    ExpCeMatchRules m=ph->match;
    if(ph->first_edition_legs && year==d->first_year)m.legs=ph->first_edition_legs;
    return m;
}
static uint32_t phase_legs_year(const ExpCeDef *d,const ExpCePhaseDef *ph,uint16_t year)
{
    return (uint32_t)((ph->first_edition_legs && year==d->first_year)?ph->first_edition_legs:ph->match.legs);
}
static const ExpCeTableRules *ce_opening_rules(ExpandedEditionKey k)
{
    const ExpCeEdition *e=ed_find(k);
    const ExpCeDef *d=e?def_find(e->def_id):NULL;
    uint32_t i;
    if(!d || !d->nphases || d->phases[0].kind!=EXP_CE_PHASE_TABLE ||
       d->phases[0].groups>1u)return NULL;
    for(i=0u;i<d->phases[0].table.ntb;++i)
        if(d->phases[0].table.tiebreak[i]==EXP_CE_TB_OPENING_RANK)return NULL;
    return &d->phases[0].table;
}
const ExpCeEdition *ExpCe_Edition(ExpandedEditionKey k){return ed_find(k);}
uint32_t ExpCe_PostponementCount(void){return s_ce.nposts;}
const ExpCePostponement *ExpCe_PostponementAt(uint32_t i)
{return i<s_ce.nposts?&s_ce.posts[i]:NULL;}

static const char *const k_states[]={"?","CREATED","PARTICIPANTS_CONFIRMED",
    "SCHEDULED","ACTIVE","COMPLETED","ARCHIVED"};
static const char *const k_blocks[]={"NONE","DATA_MISSING","RULES_INVALID",
    "RULES_CHANGED","DATE_PLAN","COLLISION","DEPENDENCY","TIE_UNRESOLVED",
    "ROSTER","ENTRANTS","MATCH_REFUSED","CAPACITY"};
static const char *const k_sources[]={"?","LISTED","START_DIVISION","RETAINED",
    "PROMOTED","RELEGATED","LEAGUE_RANK","CUP_WINNER","CUP_RUNNER_UP",
    "PHASE_RANK","PHASE_WINNER","BYE","REALLOCATED","JOIN","KEPT_NO_MOVEMENT"};
const char *ExpCe_StateName(uint8_t s){return s<=6u?k_states[s]:"?";}
const char *ExpCe_BlockName(uint8_t b){return b<=11u?k_blocks[b]:"?";}
const char *ExpCe_SourceName(uint8_t s){return s<=14u?k_sources[s]:"?";}

uint32_t ExpCe_LeagueCompetitionId(uint8_t country,uint8_t comp_id,
                                   uint8_t division)
{
    /* SAME formula as expanded_universal_world_catalog.c::cat_pair_emit:
     * a league's competition id never changes across editions. */
    return ((uint32_t)(country+1u)<<24)|((uint32_t)comp_id<<16)|
           ((uint32_t)(division+1u)<<8)|1u;
}

/* ------------------------------------------------------------------ */
/* definitions                                                          */
/* ------------------------------------------------------------------ */
/* An annual-table definition opts in to a pair of ordinary regular RR
 * phases; inter-group extra fixtures and slot templates need a separate
 * certified schedule contract before they are admitted here. */
static int annual_regular_supported(const ExpCeDef *d)
{
    const ExpCePhaseDef *p=&d->phases[0];
    return d->nphases && d->type==0u && p->kind==EXP_CE_PHASE_TABLE &&
        p->groups && p->groups<=EXP_CE_MAX_GROUPS && p->meetings>=1u && p->meetings<=4u &&
        (p->groups==1u || p->pairing==EXP_CE_PAIR_LISTED) &&
        p->pairing!=EXP_CE_PAIR_HISTORICAL && (!p->gspec || (p->pairing==EXP_CE_PAIR_LISTED && gspec_later_only(p))) && !p->ntpl_rounds &&
        !p->extras.rounds && !p->extras.nrivalries && !p->split_n &&
        (!p->table.carry_stage || (joint_find(p->joint_rounds) &&
            p->table.carry_stage==EXP_CE_STAGE(0u,EXP_CE_CROSS_GROUP))) &&
        ExpCeRules_ValidateTable(&p->table,NULL);
}
static int annual_points_equal(const ExpCeTableRules *a,const ExpCeTableRules *b)
{
    return a->win==b->win && a->draw==b->draw && a->loss==b->loss &&
        a->draw_penalties==b->draw_penalties &&
        a->draw_pen_win==b->draw_pen_win && a->draw_pen_loss==b->draw_pen_loss;
}
/* Group of a club in a phase whose listed groups alternate by the final order of the earlier paired edition:
 * rank 1 -> group 1, rank 2 -> group 2, ... rank ngroups+1 -> group 1. 0 when the club is not in that order. */
static uint32_t rank_group_of(const ExpCeEdition *earlier,uint32_t stable_club,uint32_t groups,uint32_t snake)
{
    uint32_t i;
    if(!earlier || !groups || earlier->nfinal!=earlier->nentrants)return 0u;
    for(i=0u;i<earlier->nfinal;++i)
        if(earlier->final_order[i]==stable_club)
            return snake && ((i/groups)&1u)?groups-(i%groups):1u+(i%groups);
    return 0u;
}
static int annual_definition_valid(const ExpCeDef *d)
{
    uint32_t i;
    const ExpCeSourceSpec *sp=&d->sources[0];
    if(!d->annual_aggregate) {
        const ExpCePhaseDef *p=&d->phases[0];
        if(!d->annual_average_years)return 1;
        /* The same persisted annual totals can represent a complete
         * ordinary single-table season, not only paired tournaments.
         * No split, additional table or decider enters its denominator. */
        return d->world==WORLD_2627 && d->nphases==1u &&
            (d->origin==EXP_CE_ORIGIN_JSON || d->native_graph) &&
            annual_regular_supported(d) && p->groups==1u &&
            !p->joint_rounds && !p->table.carry_stage && !p->table.draw_penalties &&
            !d->ninterim_tiers && !d->on_demand && !d->register_only &&
            d->cycle_years<=1u;
    }
    if(d->origin!=EXP_CE_ORIGIN_JSON || d->nsources!=1u ||
       sp->source!=EXP_CE_SRC_LEAGUE_MEMBERS || !sp->after_closed ||
       !sp->expected_count || sp->competition==d->id ||
       !d->first_from_sources || d->nfirst || d->cycle_years>1u ||
       d->ninterim_tiers || d->alloc || d->nbuckets ||
       !annual_regular_supported(d) ||
       (d->phases[0].groups>1u && !sp->preserve_groups) ||
       d->annual_table.carry_stage || !ExpCeRules_ValidateTable(&d->annual_table,NULL) ||
       !annual_points_equal(&d->annual_table,&d->phases[0].table))return 0;
    for(i=0u;i<d->annual_table.ntb;++i)
        if(d->annual_table.tiebreak[i]==EXP_CE_TB_ACCESS_LIST ||
           d->annual_table.tiebreak[i]==EXP_CE_TB_INTERIM_RANK ||
           d->annual_table.tiebreak[i]==EXP_CE_TB_FIFA_RANK)return 0;
    return 1;
}
static int annual_mid_valid(const ExpCeDef *d,const ExpCeDef *first)
{
    const ExpCeDef *m;
    if(!d->annual_mid)return 1;
    m=def_find(d->annual_mid);
    return m && !m->missing[0] && m->id!=d->id && m->id!=(first?first->id:0u) && !m->annual_aggregate &&
        m->world==d->world && m->country==d->country && m->type==0u && m->cycle_years<=1u &&
        annual_regular_supported(m) && annual_points_equal(&m->phases[0].table,&d->annual_table);
}
static int annual_link_valid(const ExpCeDef *d,const ExpCeDef *first)
{
    return d->annual_aggregate && annual_definition_valid(d) && annual_mid_valid(d,first) &&
        first && !first->missing[0] && !first->annual_aggregate &&
        first->world==d->world && first->country==d->country &&
        first->type==0u && first->id==d->sources[0].competition &&
        first->cycle_years<=1u && annual_regular_supported(first) &&
        (!d->sources[0].preserve_groups || first->phases[0].groups==d->phases[0].groups) &&
        annual_points_equal(&first->phases[0].table,&d->annual_table);
}

static int parse_moves(const char *c,int cl,ExpCeDef *d)
{
    static const char *const key[2]={"$.promote","$.relegate"};
    for(int side=0;side<2;++side) {
        const char *a=NULL;
        int al=0,off=0,ko,kl,vo,vl,vt;
        uint32_t n=0u;
        if(mjson_find(c,cl,key[side],&a,&al)!=MJSON_TOK_ARRAY)continue;
        while((off=mjson_next(a,al,off,&ko,&kl,&vo,&vl,&vt))>0) {
            double x=0,y=0,z=0;
            uint8_t kind=0u,phase=0u,group=0u;
            int8_t rank=0;
            if(vt!=MJSON_TOK_OBJECT || n>=12u)return 0;
            if(mjson_get_number(a+vo,vl,"$.winner[0]",&x)>0 && mjson_get_number(a+vo,vl,"$.winner[1]",&y)>0) {
                if(x<0 || x>15 || y<1 || y>48)return 0;
                kind=1u;phase=(uint8_t)x;group=(uint8_t)y;
                if(mjson_find(a+vo,vl,"$.duplicate_regular_rank",NULL,NULL)!=MJSON_TOK_INVALID) {
                    if(mjson_get_number(a+vo,vl,"$.duplicate_regular_rank",&z)<=0 ||
                       z<1 || z>64 || z!=(int)z)return 0;
                    rank=(int8_t)z;
                }
            } else if(mjson_get_number(a+vo,vl,"$.table[0]",&x)>0 && mjson_get_number(a+vo,vl,"$.table[1]",&y)>0 &&
                      mjson_get_number(a+vo,vl,"$.table[2]",&z)>0) {
                if(x<0 || x>15 || y<1 || y>16 || !z || z<-64 || z>64)return 0;
                kind=2u;phase=(uint8_t)x;group=(uint8_t)y;rank=(int8_t)z;
            } else if(mjson_get_number(a+vo,vl,"$.rank",&z)>0 && z && z>=-64 && z<=64) {
                kind=3u;rank=(int8_t)z;
            } else if(mjson_get_number(a+vo,vl,"$.annual",&z)>0 && z && z>=-64 && z<=64) {
                kind=4u;rank=(int8_t)z;           /* place in the annual table of the paired tournament (negative: from the bottom) */
            } else if(mjson_get_number(a+vo,vl,"$.average",&z)>0 && z>=1 && z<=64) {
                kind=5u;rank=(int8_t)z;           /* k-th WORST club of the multi-year average (promedios) */
            } else if(mjson_get_number(a+vo,vl,"$.pair_winner[0]",&x)>0 && mjson_get_number(a+vo,vl,"$.pair_winner[1]",&y)>0) {
                if(x<0 || x>15 || y<1 || y>48)return 0;
                kind=6u;phase=(uint8_t)x;group=(uint8_t)y;     /* winner of a tie of the paired tournament */
            } else if(mjson_get_number(a+vo,vl,"$.average_cut[0]",&x)>0 && mjson_get_number(a+vo,vl,"$.average_cut[1]",&y)>0) {
                if(x<1 || x>64 || y<0 || y>15)return 0;
                kind=7u;rank=(int8_t)x;phase=(uint8_t)y;       /* the k-th worst of the promedios, or the loser of the play-off phase when level */
            } else return 0;
            if(side){d->dn_rule[n].kind=kind;d->dn_rule[n].phase=phase;d->dn_rule[n].group=group;d->dn_rule[n].rank=rank;}
            else {d->up_rule[n].kind=kind;d->up_rule[n].phase=phase;d->up_rule[n].group=group;d->up_rule[n].rank=rank;}
            ++n;
        }
        if(side)d->ndn_rule=(uint8_t)n;else d->nup_rule=(uint8_t)n;
    }
    return 1;
}

static uint64_t def_hash(const ExpCeDef *d)
{
    uint64_t h=UINT64_C(14695981039346656037);
    uint32_t p;
    if(d->native_graph){h^=0x4E4154u;h*=UINT64_C(1099511628211);}
    /* Opt-in ordinary seed: include exact keys, dates, scores and sanctions. */
    {
        uint32_t q;
        for(q=0u;q<EXP_CE_MAX_PHASES;++q) {
            const CeOrdSeed *s=ord_find_phase(d->id,d->first_year,q);
            uint32_t g,i,j;
            if(!s)continue;
            if(q){h^=0x4F5000u+q;h*=UINT64_C(1099511628211);}
            h^=0x4F5244u;h*=UINT64_C(1099511628211);
            h^=(uint32_t)s->cutoff;h*=UINT64_C(1099511628211);
            h^=s->deduction_hash;h*=UINT64_C(1099511628211);
            for(g=0u;g<s->ngroups;++g) {
                const CeOrdGroup *gr=&s->groups[g];
                const uint32_t w[]={g+1u,gr->size,gr->rounds,gr->prefix};
                for(j=0u;j<sizeof w/sizeof w[0];++j){h^=w[j];h*=UINT64_C(1099511628211);}
                for(i=0u;i<gr->rounds*gr->per_round;++i) {
                    const CeOrdMatch *m=&gr->matches[i];
                    const uint32_t v[]={m->home.stable_club,m->away.stable_club,(uint32_t)m->day,m->hg,m->ag};
                    for(j=0u;j<sizeof v/sizeof v[0];++j){h^=v[j];h*=UINT64_C(1099511628211);}
                    if(m->day && !m->played){h^=0x505354u;h*=UINT64_C(1099511628211);}
                }
            }
        }
    }
    /* Old national-history definitions retain their existing hash. */
    for(p=0u;p<s_nhist;++p) {
        const ExpCeHist *x=&s_hist[p];
        if(x->def==d->id && x->start_ko_tie) {
            const uint32_t w[]={0x4B4F53u,x->year,x->phase,x->start_ko_tie,x->home,x->away,
                (uint32_t)x->day,x->hg,x->ag,x->ph,x->pa,x->flags};
            uint32_t q;
            for(q=0u;q<sizeof w/sizeof w[0];++q){h^=w[q];h*=UINT64_C(1099511628211);}
            if(x->start_leg){h^=0x4C32u;h*=UINT64_C(1099511628211);}
        }
    }
    for(p=0;p<d->nsources;++p) {
        const ExpCeSourceSpec *sp=&d->sources[p];
        if(sp->rotate_step){h^=0xE5u;h*=UINT64_C(1099511628211);
            h^=((uint32_t)sp->rotate_offset<<24)|((uint32_t)sp->rotate_step<<16)|p;h*=UINT64_C(1099511628211);
            if(sp->rotate_random){h^=0xE7u;h*=UINT64_C(1099511628211);}
            if(sp->draw_sample){h^=0xE8u;h*=UINT64_C(1099511628211);}}
        if(sp->nnot_members){uint32_t i;for(i=0;i<sp->nnot_members;++i){h^=0x5D00u^sp->not_members[i];h*=UINT64_C(1099511628211);h^=p;h*=UINT64_C(1099511628211);}}
        if(sp->draw_sample && !sp->rotate_step){h^=0xE8u;h*=UINT64_C(1099511628211);h^=p;h*=UINT64_C(1099511628211);}
        if(sp->draw_phase_n){unsigned i;h^=0xEBu;h*=UINT64_C(1099511628211);
            for(i=0;i<sp->draw_phase_n && i<16u;++i){h^=sp->draw_phase[i];h*=UINT64_C(1099511628211);}}
        if(sp->successor_only){h^=0x5C00u|sp->successor_only;h*=UINT64_C(1099511628211);h^=p;h*=UINT64_C(1099511628211);}
        if(sp->else_next==2u){
            uint32_t i;
            h^=0xE2u;h*=UINT64_C(1099511628211);
            for(i=0u;i<sp->nmembers_of;++i){h^=sp->members_of[i];h*=UINT64_C(1099511628211);}
        }
        if(sp->else_next){h^=0xE1u;h*=UINT64_C(1099511628211);h^=p;h*=UINT64_C(1099511628211);}
        if(sp->order_last_season){h^=0x4C53u;h*=UINT64_C(1099511628211);h^=p;h*=UINT64_C(1099511628211);}
        {unsigned i;for(i=0;i<sp->nonly_ranks;++i){h^=0x4F00u|p;h*=UINT64_C(1099511628211);h^=sp->only_comp[i];h*=UINT64_C(1099511628211);
            h^=((uint32_t)sp->only_from[i]<<8)|sp->only_to[i];h*=UINT64_C(1099511628211);}}
        if(sp->fill_lone){h^=0x10FEu;h*=UINT64_C(1099511628211);h^=p;h*=UINT64_C(1099511628211);}
        if(sp->fill_to){h^=0xF8u;h*=UINT64_C(1099511628211);h^=((uint32_t)sp->fill_to<<8)|p;h*=UINT64_C(1099511628211);}
        if(sp->after_duplicate){h^=0xF5u;h*=UINT64_C(1099511628211);h^=p;h*=UINT64_C(1099511628211);}
        if(sp->realloc_same_assoc){h^=0x5A41u;h*=UINT64_C(1099511628211);h^=p;h*=UINT64_C(1099511628211);}
        if(sp->blocked_source_policy){h^=sp->blocked_source_policy==1u?0x5A42u:0x5A43u;h*=UINT64_C(1099511628211);h^=p;h*=UINT64_C(1099511628211);}
        if(sp->source==EXP_CE_SRC_SAME_ASSOC){h^=0x5A42u;h*=UINT64_C(1099511628211);h^=p;h*=UINT64_C(1099511628211);h^=sp->join_phase;h*=UINT64_C(1099511628211);}
        if(sp->nfallback){unsigned z;h^=0xF6u;h*=UINT64_C(1099511628211);
            for(z=0;z<sp->nfallback;++z){h^=sp->fallback[z];h*=UINT64_C(1099511628211);
                h^=sp->fallback_rank[z];h*=UINT64_C(1099511628211);}}
        if(sp->season_back_p1){h^=0xE3u;h*=UINT64_C(1099511628211);h^=((uint32_t)sp->season_back_p1<<16)|p;h*=UINT64_C(1099511628211);}
        if(sp->after_closed || sp->preserve_groups) {
            h^=0xE9u;h*=UINT64_C(1099511628211);
            h^=((uint32_t)sp->after_closed<<16)|((uint32_t)sp->preserve_groups<<8)|p;h*=UINT64_C(1099511628211);
        }
        if(sp->rank_groups){h^=0xEAu;h*=UINT64_C(1099511628211);h^=p;h*=UINT64_C(1099511628211);if(sp->rank_snake){h^=0xEBu;h*=UINT64_C(1099511628211);}}
        if(sp->expected_count) {
            uint32_t i,j;
            const uint32_t values[]={p,sp->competition,sp->expected_count,sp->join_phase,sp->skip_qualified,sp->nmembers_of};
            h^=0xEDu;h*=UINT64_C(1099511628211);
            for(i=0;i<sizeof values/sizeof values[0];++i)for(j=0;j<4u;++j){h^=(uint8_t)(values[i]>>(8u*j));h*=UINT64_C(1099511628211);}
            for(i=0;i<sp->nmembers_of;++i)for(j=0;j<4u;++j){h^=(uint8_t)(sp->members_of[i]>>(8u*j));h*=UINT64_C(1099511628211);}
        }
    }
    if(d->interim_round){h^=0xA995u;h*=UINT64_C(1099511628211);h^=d->interim_round;h*=UINT64_C(1099511628211);}
    if(d->annual_aggregate) {
        h^=0xA991u;h*=UINT64_C(1099511628211);
        h^=ExpCeRules_Hash(&d->annual_table,&d->phases[0].match);h*=UINT64_C(1099511628211);
        if(d->annual_mid){h^=0xA994u;h*=UINT64_C(1099511628211);h^=d->annual_mid;h*=UINT64_C(1099511628211);}
        if(d->annual_average_years){h^=0xA992u;h*=UINT64_C(1099511628211);
            h^=d->annual_average_years;h*=UINT64_C(1099511628211);}
    } else if(d->annual_average_years) {
        h^=0xA993u;h*=UINT64_C(1099511628211);
        h^=d->annual_average_years;h*=UINT64_C(1099511628211);
    }
    if(d->seeded_bracket){h^=0xEBu;h*=UINT64_C(1099511628211);if(d->seeded_n){h^=0xECu^d->seeded_n;h*=UINT64_C(1099511628211);}}
    if(d->first_start_phase){h^=0xEDu^d->first_start_phase;h*=UINT64_C(1099511628211);}
    if(d->auto_split_on){h^=0xF7u^d->auto_split_from^((uint32_t)d->auto_split_size<<8)^((uint32_t)d->auto_split_to<<16)^((uint32_t)d->auto_split_size2<<24)^((uint64_t)d->auto_split_to2<<32);h*=UINT64_C(1099511628211);}
    if(d->entry_draw_from){h^=0xF5u^d->entry_draw_from;h*=UINT64_C(1099511628211);}
    /* Opt-in campaign ranking: include the entire bucket contract only when used.
     * Do not change hashes of historical definitions without this selector. */
    {uint32_t b,z,active=0u;
     for(b=0u;b<d->nbuckets;++b)for(z=0u;z<d->buckets[b].nsel;++z)
         if(d->buckets[b].sel[z].kind==11u)active=1u;
     if(active){h^=UINT64_C(0x50504743414D5041);h*=UINT64_C(1099511628211);
         h^=d->nbuckets;h*=UINT64_C(1099511628211);
         for(b=0u;b<d->nbuckets;++b){
             h^=((uint32_t)d->buckets[b].nsel<<8)|d->buckets[b].by_interim;h*=UINT64_C(1099511628211);
             for(z=0u;z<d->buckets[b].nsel;++z){
                 h^=((uint32_t)d->buckets[b].sel[z].kind<<16)|((uint32_t)d->buckets[b].sel[z].a<<8)|d->buckets[b].sel[z].b;
                 h*=UINT64_C(1099511628211);
             }
         }
     }}
    if(d->nsuccessor_seed_order){unsigned z;h^=UINT64_C(0x5355434353454544);h*=UINT64_C(1099511628211);
        h^=d->nsuccessor_seed_order;h*=UINT64_C(1099511628211);
        for(z=0;z<d->nsuccessor_seed_order;++z){h^=d->successor_seed_order[z];h*=UINT64_C(1099511628211);}}
    if(d->nrating){unsigned z;h^=0xF6u;h*=UINT64_C(1099511628211);
        for(z=0;z<d->nrating;++z){h^=d->rating[z].club;h*=UINT64_C(1099511628211);h^=d->rating[z].points;h*=UINT64_C(1099511628211);}}
    if(d->nfed){unsigned z;h^=0xF8u;h*=UINT64_C(1099511628211);
        for(z=0;z<d->nfed;++z){h^=d->fed[z];h*=UINT64_C(1099511628211);}}
    if(d->nentry_draw){unsigned z;h^=0xF3u;h*=UINT64_C(1099511628211);
        for(z=0;z<d->nentry_draw;++z){h^=d->entry_draw[z];h*=UINT64_C(1099511628211);}}
    if(d->register_only){h^=0xF9u;h*=UINT64_C(1099511628211);}
    if(d->layout){h^=0xF7u;h*=UINT64_C(1099511628211);h^=d->layout;h*=UINT64_C(1099511628211);}
    if(d->rank_phase){h^=0xF4u;h*=UINT64_C(1099511628211);h^=d->rank_phase;h*=UINT64_C(1099511628211);}
    if(d->regional_rank_n) {
        uint32_t i,j;
        const uint8_t b[]={d->regional_rank_n,d->regional_rank_each,d->regional_rank_extra,d->regional_rank_slots_n};
        h^=0xC8u;h*=UINT64_C(1099511628211);
        for(i=0;i<sizeof b;++i){h^=b[i];h*=UINT64_C(1099511628211);}
        for(i=0;i<d->regional_rank_n && i<EXP_CE_MAX_GROUPS;++i)for(j=0;j<4u;++j){
            h^=(uint8_t)(d->regional_rank_leagues[i]>>(8u*j));h*=UINT64_C(1099511628211);}
        for(i=0;i<d->regional_rank_slots_n && i<EXP_CE_MAX_ENTRANTS;++i){h^=d->regional_rank_slots[i];h*=UINT64_C(1099511628211);}
    }
    if(d->access_n){uint32_t i,j;h^=0xCAu;h*=UINT64_C(1099511628211);
        for(i=0;i<(uint32_t)d->access_n+d->access_nupper+5u;++i){
            const uint32_t v=i<d->access_n?d->access_members[i]:
                i<(uint32_t)d->access_n+d->access_nupper?d->access_upper[i-d->access_n]:
                (&d->access_prelim)[i-d->access_n-d->access_nupper];
            for(j=0;j<4u;++j){h^=(uint8_t)(v>>(8u*j));h*=UINT64_C(1099511628211);}}}
    if(d->cycle_years>1u){h^=0xCCu;h*=UINT64_C(1099511628211);h^=d->cycle_years;h*=UINT64_C(1099511628211);}
    if(d->start_year_offset){h^=0x5Fu;h*=UINT64_C(1099511628211);h^=d->start_year_offset;h*=UINT64_C(1099511628211);}
    for(p=0;p<d->nphases;++p) {
        const ExpCePhaseDef *ph=&d->phases[p];
        const uint64_t r=ExpCeRules_Hash(ph->kind==EXP_CE_PHASE_TABLE?
                                         &ph->table:NULL,&ph->match);
        uint8_t b[8];
        unsigned i;
        b[0]=ph->kind;b[1]=ph->groups;b[2]=ph->meetings;b[3]=ph->qualify;
        b[4]=ph->pairing;b[5]=ph->byes;b[6]=ph->higher_home;b[7]=(uint8_t)p;
        if(ph->qualify_from>1u){h^=0xC3u;h*=UINT64_C(1099511628211);h^=ph->qualify_from;h*=UINT64_C(1099511628211);}
        if(ph->skip_same_club){h^=0xB9u;h*=UINT64_C(1099511628211);}
        if(ph->dead_gap){h^=0xBAu^ph->dead_gap;h*=UINT64_C(1099511628211);}
        if(ph->uneven_groups){h^=0xBBu;h*=UINT64_C(1099511628211);}
        if(ph->empty_slots){h^=0xC7u^ph->empty_slots;h*=UINT64_C(1099511628211);}
        if(ph->neutral){h^=0xBCu;h*=UINT64_C(1099511628211);}
        if(ph->alt_on){
            uint32_t z;
            h^=0xBDu^ph->alt_year^((uint32_t)ph->alt_md[0]<<16)^ph->alt_of;h*=UINT64_C(1099511628211);
            h^=ph->alt_md[1]^((uint32_t)ph->alt_from<<16)^((uint32_t)ph->alt_to<<24);h*=UINT64_C(1099511628211);
            for(z=0;z<ph->alt_nclubs;++z){h^=ph->alt_clubs[z];h*=UINT64_C(1099511628211);}
        }
        if(ph->qualify_overall){h^=0xB7u^((uint64_t)ph->qualify_overall<<8);h*=UINT64_C(1099511628211);}
        if(ph->qualify_best || ph->compose_draw){h^=0xB5u;h*=UINT64_C(1099511628211);
            h^=ph->qualify_best;h*=UINT64_C(1099511628211);h^=ph->compose_draw;h*=UINT64_C(1099511628211);}
        for(i=0;i<8u;++i){h^=b[i];h*=UINT64_C(1099511628211);}
        for(i=0;i<8u;++i){h^=(uint8_t)(r>>(8u*i));h*=UINT64_C(1099511628211);}
        for(i=0;i<4u;++i){h^=(uint8_t)(ph->host_nonmember_comp>>(8u*i));h*=UINT64_C(1099511628211);}
        if(ph->nhost_prio){uint32_t q;h^=0xB4u+ph->host_prio_default;h*=UINT64_C(1099511628211);for(q=0u;q<ph->nhost_prio;++q){h^=ph->host_prio_comp[q];h*=UINT64_C(1099511628211);h^=ph->host_prio_val[q];h*=UINT64_C(1099511628211);}}
        if(ph->nfixed_pairs){uint32_t z;h^=0xB1u;h*=UINT64_C(1099511628211);for(z=0;z<ph->nfixed_pairs;++z){h^=((uint32_t)ph->fixed_pairs[z][0]<<8)|ph->fixed_pairs[z][1];h*=UINT64_C(1099511628211);}}
        if(ph->draw_in_groups || ph->draw_group_count || ph->host_mode || ph->draw_by_assoc){h^=0xA9u;h*=UINT64_C(1099511628211);h^=ph->draw_in_groups;h*=UINT64_C(1099511628211);h^=ph->draw_group_count;h*=UINT64_C(1099511628211);h^=ph->host_mode;h*=UINT64_C(1099511628211);h^=ph->draw_by_assoc;h*=UINT64_C(1099511628211);}   /* only when used: historical hashes unchanged */
        if(ph->first_host_order){h^=0xECu;h*=UINT64_C(1099511628211);}
        if(ph->rating_blocks){h^=0x5Bu;h*=UINT64_C(1099511628211);}
        if(ph->ngslot){unsigned z;h^=0x4753u^((uint64_t)ph->gslot_size<<16);h*=UINT64_C(1099511628211);
            for(z=0;z<(unsigned)ph->ngslot*ph->gslot_size;++z){h^=ph->gslot[z/ph->gslot_size][z%ph->gslot_size];h*=UINT64_C(1099511628211);}}
        if(ph->entry_ties || ph->home_entry_seed || ph->home_rank_comp){
            h^=0x4842u^((uint64_t)ph->entry_ties<<16)^((uint64_t)ph->home_entry_seed<<17)^((uint64_t)ph->home_rank_comp<<24);h*=UINT64_C(1099511628211);}
        if(ph->large_round || ph->campaign_seed){h^=0x4353u^((uint64_t)ph->large_round<<20)^((uint64_t)ph->campaign_seed<<24);h*=UINT64_C(1099511628211);}
        if(d->seeded_bracket && ph->ntie_days){unsigned z,j;h^=0xEAu;h*=UINT64_C(1099511628211);for(z=0;z<ph->ntie_days;++z)for(j=0;j<4u;++j){h^=(uint8_t)((uint32_t)ph->tie_days[z]>>(8u*j));h*=UINT64_C(1099511628211);}}
        if(ph->allow_same_group){h^=0xD1u;h*=UINT64_C(1099511628211);}
        if(ph->first_edition_legs){h^=0xD2u^ph->first_edition_legs;h*=UINT64_C(1099511628211);}
        if(ph->ncross_in){unsigned z;h^=0xD4u;h*=UINT64_C(1099511628211);
            for(z=0u;z<ph->ncross_in;++z){h^=ph->cross_in[z].competition;h*=UINT64_C(1099511628211);
                h^=ph->cross_in[z].phase;h*=UINT64_C(1099511628211);h^=ph->cross_in[z].kind;h*=UINT64_C(1099511628211);
                h^=ph->cross_in[z].rank;h*=UINT64_C(1099511628211);}}
        if(ph->nties){unsigned z;h^=0xE7u;h*=UINT64_C(1099511628211);
            for(z=0u;z<ph->nties*6u;++z){h^=ph->tsrc[z/6u][(z/3u)%2u][z%3u];h*=UINT64_C(1099511628211);}}
        if(ph->nseed){unsigned z,j;const uint8_t *q=(const uint8_t *)ph->seed_block;h^=0xEDu;h*=UINT64_C(1099511628211);
            h^=ph->seed_listed;h*=UINT64_C(1099511628211);
            for(z=0;z<3u;++z){h^=ph->seed_top[z];h*=UINT64_C(1099511628211);}
            for(z=0;z<ph->nseed*sizeof ph->seed_block[0];++z){h^=q[z];h*=UINT64_C(1099511628211);}
            for(z=0;z<ph->nties;++z)for(j=0;j<2u;++j){h^=ph->tsrc_tp[z][j];h*=UINT64_C(1099511628211);}}
        if(ph->ncompose){unsigned z;const uint8_t *q=(const uint8_t *)ph->compose;h^=0xEEu;h*=UINT64_C(1099511628211);
            h^=ph->compose_phase;h*=UINT64_C(1099511628211);h^=ph->best_rank;h*=UINT64_C(1099511628211);
            if(ph->compose_later_draw){h^=0xA7u;h*=UINT64_C(1099511628211);}
            h^=ph->best_mask&0xffu;h*=UINT64_C(1099511628211);h^=ph->best_mask>>8;h*=UINT64_C(1099511628211);
            if(ph->compose_ranked){h^=0xCAu;h*=UINT64_C(1099511628211);}
            if(ph->snake){h^=0xCBu;h*=UINT64_C(1099511628211);}
            if(ph->zone_groups){h^=0xCC00u|ph->zone_groups;h*=UINT64_C(1099511628211);}
            for(z=0;z<ph->ncompose*sizeof ph->compose[0];++z){h^=q[z];h*=UINT64_C(1099511628211);}}
        if(ph->bottom_with){unsigned z;h^=0xEFu;h*=UINT64_C(1099511628211);h^=ph->bottom_with;h*=UINT64_C(1099511628211);
            for(z=0;z<4u;++z){h^=ph->bottom_count[z];h*=UINT64_C(1099511628211);h^=ph->bottom_by[z];h*=UINT64_C(1099511628211);}}
        if(ph->title){h^=0xF1u;h*=UINT64_C(1099511628211);}
        if(ph->group_heads){h^=0xB7u;h*=UINT64_C(1099511628211);}
        if(ph->head_tie[0]){h^=0xB9u^((uint64_t)ph->head_tie[0]<<8)^((uint64_t)ph->head_tie[1]<<16);h*=UINT64_C(1099511628211);}
        if(ph->ngp){unsigned z;h^=0xE1u;h*=UINT64_C(1099511628211);
            for(z=0u;z<ph->ngp*4u;++z){h^=ph->gp[z/4u][z%4u];h*=UINT64_C(1099511628211);}}
        h=ExpCal_Hash(h,&ph->cal);
        if(ph->parallel || ph->source_phase_p1 || ph->nhi || ph->qualify_groups || ph->take_from) {
            unsigned z;
            h^=0x5Au;h*=UINT64_C(1099511628211);
            h^=ph->parallel;h*=UINT64_C(1099511628211);
            h^=ph->source_phase_p1;h*=UINT64_C(1099511628211);
            h^=ph->qualify_groups;h*=UINT64_C(1099511628211);
            if(ph->take_from){h^=0xD3u;h*=UINT64_C(1099511628211);h^=ph->take_from;h*=UINT64_C(1099511628211);h^=ph->take_to;h*=UINT64_C(1099511628211);}
            for(z=0;z<ph->nhi;++z){h^=ph->hi[z];h*=UINT64_C(1099511628211);h^=ph->lo[z];h*=UINT64_C(1099511628211);}
        }
        if(ph->entry_only || ph->qualifier_mask) {
            h^=UINT64_C(0x454E5452594D4552);h*=UINT64_C(1099511628211);
            h^=ph->entry_only;h*=UINT64_C(1099511628211);
            h^=ph->qualifier_mask;h*=UINT64_C(1099511628211);
            if(ph->qualifier_rank){h^=0xD5u;h*=UINT64_C(1099511628211);h^=ph->qualifier_rank;h*=UINT64_C(1099511628211);}
        }
        if(ph->split_n) {
            unsigned z;
            h^=0x59u;h*=UINT64_C(1099511628211);
            h^=ph->split_carry;h*=UINT64_C(1099511628211);
            for(z=0;z<ph->split_n;++z){h^=ph->split_size[z];h*=UINT64_C(1099511628211);}
        }
        if(ph->fifa_importance || ph->fifa_protect || ph->fifa_seeding) {
            h^=0xF1u;h*=UINT64_C(1099511628211);
            h^=ph->fifa_importance;h*=UINT64_C(1099511628211);
            h^=ph->fifa_protect;h*=UINT64_C(1099511628211);
            h^=ph->fifa_seeding;h*=UINT64_C(1099511628211);
        }
        if(ph->joint_rounds) {
            const CeJoint *j=joint_find(ph->joint_rounds);
            uint32_t z;
            h^=0xCAu;h*=UINT64_C(1099511628211);
            if(j) {
                h^=j->size;h*=UINT64_C(1099511628211);
                h^=j->meetings;h*=UINT64_C(1099511628211);
                h^=j->cross;h*=UINT64_C(1099511628211);
                h^=j->rounds;h*=UINT64_C(1099511628211);
                for(z=0u;z<2u*j->size*j->rounds;++z){h^=j->pairs[z];h*=UINT64_C(1099511628211);}
                if(j->seed) {
                    h^=0x5EEDu;h*=UINT64_C(1099511628211);
                    h^=(uint32_t)j->cutoff;h*=UINT64_C(1099511628211);
                    h^=j->prefix;h*=UINT64_C(1099511628211);
                    h^=j->deduction_hash;h*=UINT64_C(1099511628211);
                    for(z=0u;z<2u*j->size;++z){h^=j->first_keys[z].stable_club;h*=UINT64_C(1099511628211);}
                    for(z=0u;z<2u*j->size*j->rounds;++z){h^=j->first_pairs[z];h*=UINT64_C(1099511628211);}
                    for(z=0u;z<j->prefix*j->size;++z) {
                        const CeJointSeed *x=&j->seed[z];
                        h^=(uint32_t)x->day;h*=UINT64_C(1099511628211);
                        h^=((uint32_t)x->hg<<16)|x->ag;h*=UINT64_C(1099511628211);
                        h^=x->state;h*=UINT64_C(1099511628211);
                        if(x->recovery_day){h^=0x524543u;h*=UINT64_C(1099511628211);
                            h^=(uint32_t)x->recovery_day;h*=UINT64_C(1099511628211);}
                    }
                }
            }
        }
        if(ph->band_size || ph->ntpl_rounds) {   /* v00.13.355, only when used */
            unsigned z;
            h^=0xB7u;h*=UINT64_C(1099511628211);
            h^=ph->band_size;h*=UINT64_C(1099511628211);h^=ph->band_groups;h*=UINT64_C(1099511628211);
            h^=ph->band_per_group;h*=UINT64_C(1099511628211);
            h^=ph->ntpl_rounds;h*=UINT64_C(1099511628211);h^=ph->ntpl_matches;h*=UINT64_C(1099511628211);
            if(ph->cross_tpl){h^=0xC7u;h*=UINT64_C(1099511628211);}
            if(ph->paired_pots){h^=0xC8u;h*=UINT64_C(1099511628211);}
            for(z=0;z<(unsigned)ph->ntpl_rounds*ph->ntpl_matches*2u;++z)
                {h^=ph->tpl[z/(ph->ntpl_matches*2u)][(z/2u)%ph->ntpl_matches][z%2u];h*=UINT64_C(1099511628211);}
        }
        if(ph->nrel) { /* only when used: existing definitions keep their hash */
            h^=0xA5u;h*=UINT64_C(1099511628211);
            h^=ph->rel_anchor;h*=UINT64_C(1099511628211);
            for(i=0;i<ph->nrel;++i){h^=(uint8_t)ph->rel[i];h*=UINT64_C(1099511628211);
                h^=(uint8_t)(ph->rel[i]>>8);h*=UINT64_C(1099511628211);}
        }
        if(ph->ncross) {
            uint32_t k;
            const uint32_t w[]={0x435253u,ph->ncross,ph->cross_at[0],ph->cross_at[1]};
            for(k=0u;k<4u;++k){h^=w[k];h*=UINT64_C(1099511628211);}
            for(k=0u;k<ph->ncross;++k) {
                h^=ph->cross[k][0];h*=UINT64_C(1099511628211);
                h^=ph->cross[k][1];h*=UINT64_C(1099511628211);
            }
        }
        if(ph->extras.rounds || ph->extras.nrivalries) {
            uint32_t k,j,z;
            h^=ph->extras.rounds;h*=UINT64_C(1099511628211);
            h^=ph->extras.nrivalries;h*=UINT64_C(1099511628211);
            for(k=0u;k<ph->extras.nrivalries&&k<EXP_PAIR_MAX_RIVALRIES;++k)
                for(j=0u;j<2u;++j)for(z=0u;z<4u;++z) {
                    h^=(uint8_t)(ph->extras.rivalries[k][j]>>(8u*z));
                    h*=UINT64_C(1099511628211);
                }
        }
    }
    if(d->ranked_groups){
        uint32_t i,j;
        const uint8_t b[]={d->ranked_groups,d->ranked_first,d->ranked_last,d->ranked_start_offset,
            d->ranked_eligible_first,d->ranked_eligible_last,d->ranked_fallback,d->ranked_wildcard_join};
        h^=0xE5u;h*=UINT64_C(1099511628211);
        for(i=0u;i<sizeof b;++i){h^=b[i];h*=UINT64_C(1099511628211);}
        for(i=0u;i<d->ranked_groups;++i)for(j=0u;j<4u;++j){
            h^=(uint8_t)(d->ranked_leagues[i]>>(j*8u));h*=UINT64_C(1099511628211);}
        for(j=0u;j<4u;++j){h^=(uint8_t)(d->ranked_wildcard>>(j*8u));h*=UINT64_C(1099511628211);}
        for(i=d->ranked_first;i<=d->ranked_last && i<EXP_CE_MAX_ENTRANTS;++i){
            h^=d->ranked_entry[i];h*=UINT64_C(1099511628211);}
        if(d->ranked_rel_n){unsigned q;h^=0xB7u;h*=UINT64_C(1099511628211);for(q=0;q<d->ranked_rel_n;++q){h^=(uint8_t)d->ranked_rel[q];h*=UINT64_C(1099511628211);}}
        for(i=0u;i<d->nphases;++i){h^=d->ranked_mode[i];h*=UINT64_C(1099511628211);
            h^=d->ranked_best_previous[i];h*=UINT64_C(1099511628211);}
    }
    if(d->regional_exchange_hash){unsigned i;h^=0xE4u;h*=UINT64_C(1099511628211);
        for(i=0u;i<8u;++i){h^=(uint8_t)(d->regional_exchange_hash>>(8u*i));h*=UINT64_C(1099511628211);}}
    if(d->promotion_playoff){h^=0x77u;h*=UINT64_C(1099511628211);}
    if(d->renew_same){h^=0x5253u;h*=UINT64_C(1099511628211);}
    if(d->renew_by_ranks){h^=0x5242u;h*=UINT64_C(1099511628211);}
    if(d->nrefill){unsigned i;h^=0x5246u;h*=UINT64_C(1099511628211);
        for(i=0u;i<d->nrefill;++i){unsigned q;h^=((uint64_t)d->refill_competition[i]<<8)|d->refill_places[i];h*=UINT64_C(1099511628211);
            for(q=0u;q<d->refill_nfirst[i];++q){h^=d->refill_first[i][q];h*=UINT64_C(1099511628211);}}}
    if(d->title_regular){h^=0x78u;h*=UINT64_C(1099511628211);}
    if(d->fin_gap_min||d->playout_gap_min){h^=0x91u;h*=UINT64_C(1099511628211);
        h^=d->fin_gap_hi;h*=UINT64_C(1099511628211);h^=d->fin_gap_lo;h*=UINT64_C(1099511628211);
        h^=d->fin_gap_min;h*=UINT64_C(1099511628211);h^=d->playout_gap_min;h*=UINT64_C(1099511628211);}
    if(d->first_from_sources){h^=0x2Fu;h*=UINT64_C(1099511628211);}
    if(d->on_demand){h^=0xF2u;h*=UINT64_C(1099511628211);}
    if(d->xch_on){unsigned i;h^=0x7Bu;h*=UINT64_C(1099511628211);
        h^=d->xch_rank;h*=UINT64_C(1099511628211);h^=d->xch_champ;h*=UINT64_C(1099511628211);
        for(i=0u;i<d->xch_nroute && i<16u;++i){h^=d->xch_route_club[i];h*=UINT64_C(1099511628211);
            h^=d->xch_route_div[i];h*=UINT64_C(1099511628211);}}
    if(d->xch_nbr){unsigned i;h^=0x7Cu;h*=UINT64_C(1099511628211);
        h^=d->xch_rel_from;h*=UINT64_C(1099511628211);
        h^=d->xch_br[0];h*=UINT64_C(1099511628211);h^=d->xch_br[1];h*=UINT64_C(1099511628211);
        h^=d->xch_po;h*=UINT64_C(1099511628211);
        for(i=0u;i<d->xch_nprev;++i){h^=d->xch_prev[i];h*=UINT64_C(1099511628211);}}
    if(d->order_by_regional_rank){h^=0x7Du;h*=UINT64_C(1099511628211);}
    if(d->pool_regions){h^=0x72u;h*=UINT64_C(1099511628211);}
    if(d->pool_first_listed){h^=0x73u;h*=UINT64_C(1099511628211);}
    if(d->pool_direct||d->pool_playoff){unsigned i;h^=0x6Du;h*=UINT64_C(1099511628211);
        h^=d->pool_direct;h*=UINT64_C(1099511628211);h^=d->pool_playoff;h*=UINT64_C(1099511628211);
        for(i=0u;i<d->pool_n && i<EXP_CE_MAX_POOL;++i){h^=(uint8_t)d->pool_clubs[i];h*=UINT64_C(1099511628211);
            h^=(uint8_t)(d->pool_clubs[i]>>8);h*=UINT64_C(1099511628211);h^=(uint8_t)(d->pool_clubs[i]>>16);h*=UINT64_C(1099511628211);}}
    if(d->pool_draw){unsigned i;h^=0xE9u;h*=UINT64_C(1099511628211);
        h^=d->pool_draw_count;h*=UINT64_C(1099511628211);h^=d->pool_draw_above;h*=UINT64_C(1099511628211);
        for(i=0u;i<d->pool_n && i<EXP_CE_MAX_POOL;++i){h^=(uint8_t)d->pool_clubs[i];h*=UINT64_C(1099511628211);
            h^=(uint8_t)(d->pool_clubs[i]>>8);h*=UINT64_C(1099511628211);h^=(uint8_t)(d->pool_clubs[i]>>16);h*=UINT64_C(1099511628211);}}
    if(d->promo_excl_n){unsigned i;h^=0xEAu;h*=UINT64_C(1099511628211);
        for(i=0u;i<d->promo_excl_n && i<8u;++i){h^=d->promo_excl[i];h*=UINT64_C(1099511628211);}}
    if(d->promo_excl_entry){h^=0xEBu;h*=UINT64_C(1099511628211);}
    if(d->promo_excl_n){unsigned i,j;h^=0xECu;h*=UINT64_C(1099511628211);
        for(i=0u;i<d->promo_excl_n && i<8u;++i){h^=d->promo_fam_n[i];h*=UINT64_C(1099511628211);
            for(j=0u;j<d->promo_fam_n[i] && j<8u;++j){h^=d->promo_fam[i][j];h*=UINT64_C(1099511628211);}}}
    if(d->affiliate_n){unsigned i;h^=UINT64_C(0x41464649);h*=UINT64_C(1099511628211);
        h^=d->affiliate_n;h*=UINT64_C(1099511628211);
        for(i=0u;i<d->affiliate_n && i<8u;++i){
            h^=d->affiliate_parent[i];h*=UINT64_C(1099511628211);
            h^=d->affiliate_filial[i];h*=UINT64_C(1099511628211);}}
    if(d->par_n) {
        unsigned i;
        h^=0x5Bu;h*=UINT64_C(1099511628211);
        h^=d->par_n;h*=UINT64_C(1099511628211);
        h^=d->par_per_group;h*=UINT64_C(1099511628211);
        h^=d->par_extra;h*=UINT64_C(1099511628211);
        for(i=0u;i<d->par_n && i<8u;++i){h^=d->par_groups[i];h*=UINT64_C(1099511628211);}
        if(d->par_extra_competition){h^=0xE2u;h*=UINT64_C(1099511628211);
            h^=d->par_extra_competition;h*=UINT64_C(1099511628211);}
    }
    if(d->has_playout) { /* only when used: existing definitions keep their hash */
        const ExpCePhaseDef *po=&d->playout;
        const uint64_t r=ExpCeRules_Hash(NULL,&po->match);
        unsigned i;
        h^=0x3Du;h*=UINT64_C(1099511628211);
        h^=d->playout_hi;h*=UINT64_C(1099511628211);
        h^=d->playout_lo;h*=UINT64_C(1099511628211);
        h^=d->playout_relegated_total;h*=UINT64_C(1099511628211);
        h^=po->higher_home;h*=UINT64_C(1099511628211);
        for(i=0u;i<8u;++i){h^=(uint8_t)(r>>(8u*i));h*=UINT64_C(1099511628211);}
        for(i=0u;i<po->nrel;++i){h^=(uint8_t)po->rel[i];h*=UINT64_C(1099511628211);}
        if(d->playout_extra_count){h^=0xE3u;h*=UINT64_C(1099511628211);
            h^=d->playout_extra_count;h*=UINT64_C(1099511628211);
            for(i=0u;i<d->playout_extra_count && i<EXP_CE_MAX_PLAYOUT_PAIRS-1u;++i){
                h^=d->playout_extra_hi[i];h*=UINT64_C(1099511628211);
                h^=d->playout_extra_lo[i];h*=UINT64_C(1099511628211);}}
    }
    return h;
}
enum { CE_RANKED_GROUP=1, CE_RANKED_POTS=2, CE_RANKED_GENERIC=3 };
static int ranked_definition_valid(const ExpCeDef *d)
{
    uint32_t i,j,joins[EXP_CE_MAX_PHASES]={0},per[EXP_CE_MAX_PHASES]={0},previous=0u,group_previous=0u;
    int group_path=1;
    if(!d->ranked_groups)return 1;
    if(d->origin!=EXP_CE_ORIGIN_JSON || d->type==0u || !d->first_from_sources || d->nfirst || d->nsources ||
       !d->ranked_first || d->ranked_last<d->ranked_first || d->ranked_last>=EXP_CE_MAX_ENTRANTS ||
       d->ranked_groups>EXP_CE_MAX_GROUPS || d->ranked_start_offset>1u || d->start_year_offset ||
       (uint32_t)d->ranked_groups*(d->ranked_last-d->ranked_first+1u)+(d->ranked_wildcard!=0u)>EXP_CE_MAX_ENTRANTS)return 0;
    for(i=0u;i<d->ranked_groups;++i){
        if(!d->ranked_leagues[i] || d->ranked_leagues[i]==d->id || d->ranked_leagues[i]==d->ranked_wildcard)return 0;
        for(j=0u;j<i;++j)if(d->ranked_leagues[i]==d->ranked_leagues[j])return 0;
    }
    for(i=d->ranked_first;i<=d->ranked_last;++i){
        uint32_t p=d->ranked_entry[i];
        if(p>=d->nphases)return 0;
        joins[p]+=d->ranked_groups;++per[p];
    }
    if(d->ranked_wildcard){
        if(d->ranked_wildcard==d->id || !d->ranked_eligible_first ||
           d->ranked_eligible_first>d->ranked_eligible_last ||
           d->ranked_fallback<d->ranked_eligible_first || d->ranked_fallback>d->ranked_eligible_last ||
           d->ranked_wildcard_join>=d->nphases || d->ranked_mode[d->ranked_wildcard_join]!=CE_RANKED_POTS)return 0;
        ++joins[d->ranked_wildcard_join];
    }
    for(i=0u;i<d->nphases;++i){
        const ExpCePhaseDef *p=&d->phases[i];
        const uint32_t total=previous+joins[i];
        if(p->kind!=EXP_CE_PHASE_KNOCKOUT || p->byes || p->parallel || p->source_phase_p1 ||
           p->nhi || p->entrants_qualified || p->nties || total<2u || (total&1u))return 0;
        if(d->ranked_mode[i]==CE_RANKED_GROUP){
            const uint32_t gn=group_previous+per[i];
            if(!group_path || gn<2u || (gn&1u) || total!=gn*d->ranked_groups ||
               p->pairing!=EXP_CE_PAIR_LISTED || p->higher_home!=1u || p->match.legs!=1u ||
               p->match.rank_tiebreak!=1u || p->match.extra_time || p->match.penalties ||
               d->ranked_best_previous[i])return 0;
            group_previous=gn/2u;
        }else if(d->ranked_mode[i]==CE_RANKED_POTS){
            if(p->pairing!=EXP_CE_PAIR_POT_PAIRS || p->higher_home!=2u || p->match.legs!=2u ||
               p->match.rank_tiebreak!=1u || p->match.extra_time || p->match.penalties ||
               d->ranked_best_previous[i]>previous || joins[i]+d->ranked_best_previous[i]!=total/2u)return 0;
            group_path=0;
        }else if(d->ranked_mode[i]==CE_RANKED_GENERIC){
            if(joins[i] || d->ranked_best_previous[i] ||
               (p->pairing!=EXP_CE_PAIR_DRAW && p->pairing!=EXP_CE_PAIR_BRACKET) ||
               !p->match.penalties || p->match.rank_tiebreak)return 0;
            group_path=0;
        }else return 0;
        if(p->match.away_goals)return 0;
        previous=total/2u;
    }
    return previous==1u;
}
/* A strict single-elimination graph: each entry seed appears once, and
 * each winner of the immediately previous phase appears once in the next.
 * No arbitrary country policy, no synthetic winner, no second bracket state. */
static uint32_t seeded_bracket_joins(const ExpCeDef *d,uint8_t *joins)
{
    uint32_t p,t,s,n=0u,i;
    const uint32_t lim=d->seeded_n?d->seeded_n:d->nphases;
    if(lim>d->nphases)return 0;
    memset(joins,255,EXP_CE_MAX_ENTRANTS+1u);
    for(p=0;p<lim;++p) {
        const ExpCePhaseDef *ph=&d->phases[p];
        uint8_t used[EXP_CE_MAX_ENTRANTS/2u]={0};
        const uint32_t prev=p?d->phases[p-1u].nties:0u;
        if(ph->kind!=EXP_CE_PHASE_KNOCKOUT || ph->pairing!=EXP_CE_PAIR_SOURCES ||
           !ph->nties || ph->nties>EXP_CE_MAX_ENTRANTS/2u || ph->byes ||
           ph->parallel || ph->source_phase_p1 || ph->nhi || ph->entrants_qualified ||
           ph->draw_in_groups || ph->fifa_seeding ||
           (ph->host_mode && ph->host_mode!=3u) ||
           (ph->first_host_order && ph->host_mode!=3u) ||
           (ph->ntie_days && ph->ntie_days!=ph->nties*ph->match.legs))return 0;
        for(t=0;t<ph->nties;++t)for(s=0;s<2u;++s) {
            const uint8_t *x=ph->tsrc[t][s];
            if(x[0]==6u) {
                if(!x[1] || x[1]>EXP_CE_MAX_ENTRANTS || joins[x[1]]!=255u)return 0;
                joins[x[1]]=(uint8_t)p;++n;
            } else if(x[0]==2u && p && x[1]==p-1u && x[2] && x[2]<=prev) {
                if(used[x[2]-1u]++)return 0;
            } else return 0;
        }
        for(i=0;i<prev;++i)if(!used[i])return 0;
    }
    if(!lim || !d->phases[lim-1u].nties || n<2u)return 0; /* several last ties: play-off round */
    /* hybrid: the phases after the graph are free draws (or brackets of the drawn ties) among the winners of the last graph phase */
    /* ... or fixed ties between winners / losers of earlier rounds (third-place tie, then the final) */
    for(p=lim;p<d->nphases;++p) {
        const ExpCePhaseDef *ph=&d->phases[p];
        if(ph->kind!=EXP_CE_PHASE_KNOCKOUT)return 0;
        if(ph->pairing==EXP_CE_PAIR_SOURCES) {
            for(t=0;t<ph->nties;++t)for(s=0;s<2u;++s)
                if((ph->tsrc[t][s][0]!=2u && ph->tsrc[t][s][0]!=3u) || ph->tsrc[t][s][1]>=p)return 0;
        } else if(ph->pairing!=EXP_CE_PAIR_DRAW && ph->pairing!=EXP_CE_PAIR_BRACKET)return 0;
    }
    for(i=1u;i<=EXP_CE_MAX_ENTRANTS;++i)
        if((i<=n)!=(joins[i]!=255u))return 0;
    return n;
}
static int seeded_bracket_entries(const ExpCeDef *d,const ExpCeEntrant *en,uint32_t n)
{
    uint8_t joins[EXP_CE_MAX_ENTRANTS+1u],seen[EXP_CE_MAX_ENTRANTS+1u]={0};
    uint32_t i,j,want=seeded_bracket_joins(d,joins);
    if(!want || n!=want)return 0;
    for(i=0;i<n;++i) {
        const uint32_t seed=en[i].seed;
        if(!seed || seed>n || seen[seed]++ || en[i].join_phase!=joins[seed])return 0;
        for(j=0;j<i;++j)if(ExpandedClubKey_Equal(en[i].club,en[j].club))return 0;
    }
    return 1;
}
static int regional_rank_valid(const ExpCeDef *d)
{
    uint8_t joins[EXP_CE_MAX_ENTRANTS+1u];
    uint32_t i,j,total;
    if(!d->regional_rank_n)return 1;
    total=(uint32_t)d->regional_rank_n*d->regional_rank_each+d->regional_rank_extra;
    if(d->origin!=EXP_CE_ORIGIN_JSON || d->type!=1u || !d->seeded_bracket ||
       !d->first_from_sources || d->nfirst || d->nsources || d->ranked_groups || d->access_n ||
       d->regional_rank_n<2u || d->regional_rank_n>EXP_CE_RP_GROUPS ||
       !d->regional_rank_each || d->regional_rank_extra>d->regional_rank_n ||
       (uint32_t)d->regional_rank_n*(d->regional_rank_each+(d->regional_rank_extra!=0u))>EXP_CE_RP_ENTRANTS ||
       !d->regional_rank_slots_n || d->regional_rank_slots_n>total ||
       seeded_bracket_joins(d,joins)!=d->regional_rank_slots_n)return 0;
    for(i=0;i<d->regional_rank_n;++i){
        if(!d->regional_rank_leagues[i] || d->regional_rank_leagues[i]==d->id)return 0;
        for(j=0;j<i;++j)if(d->regional_rank_leagues[i]==d->regional_rank_leagues[j])return 0;
    }
    for(i=0;i<d->regional_rank_slots_n;++i)
        if(!d->regional_rank_slots[i] || d->regional_rank_slots[i]>total ||
           (i && d->regional_rank_slots[i]<=d->regional_rank_slots[i-1u]))return 0;
    return 1;
}
static int def_check(ExpCeDef *d)
{
    uint32_t p;
    ExpCeRuleError err;
    char buf[96];
    if(d->missing[0])return 0;
    if(!d->id || d->nphases<1u || d->nphases>EXP_CE_MAX_PHASES || d->type>2u) {
        snprintf(d->missing,sizeof d->missing,"definition: id/type/phases invalid");
        return 0;
    }
    for(p=0;p<d->nphases;++p) {
        ExpCePhaseDef *ph=&d->phases[p];
        if((ph->entry_only || ph->qualifier_mask) &&
           (d->origin!=EXP_CE_ORIGIN_JSON || d->type==0u || !p || d->layout ||
            ph->source_phase_p1 || ph->ncompose || ph->nhi || ph->split_n ||
            ph->take_from || ph->entrants_qualified ||
            ph->pairing==EXP_CE_PAIR_SOURCES || ph->pairing==EXP_CE_PAIR_HISTORICAL ||
            (ph->entry_only && (!ph->parallel || ph->qualifier_mask)) ||
            (ph->qualifier_mask && (ph->parallel || (ph->qualifier_mask & ~((1u<<p)-1u)))))) {
            snprintf(d->missing,sizeof d->missing,"phase %u: incompatible entry/qualifier branches",(unsigned)p);
            return 0;
        }
        if(ph->kind==EXP_CE_PHASE_TABLE && ph->table.draw_penalties &&
           (!ph->match.penalties || ph->match.extra_time || ph->match.legs!=1u) &&
           !ph->missing[0])
            snprintf(ph->missing,sizeof ph->missing,
                     "table.draw_penalties needs single-leg match penalties and no extra time");
        if(ph->missing[0]) {
            snprintf(buf,sizeof buf,"phase %u: %.79s",(unsigned)p,ph->missing);
            snprintf(d->missing,sizeof d->missing,"%s",buf);
            return 0;
        }
        if(ph->joint_rounds) {
            const CeJoint *j=joint_find(ph->joint_rounds);
            uint32_t z;
            if(!j || (d->origin!=EXP_CE_ORIGIN_JSON && !d->native_graph) || p!=0u ||
               ph->kind!=EXP_CE_PHASE_TABLE || ph->groups!=2u ||
               ph->pairing!=EXP_CE_PAIR_LISTED || ph->meetings!=j->meetings ||
               2u*j->size>EXP_CE_MAX_ENTRANTS || ph->extras.rounds ||
               ph->extras.nrivalries || ph->ntpl_rounds || ph->gspec ||
               ph->split_n || (ph->table.carry_stage && ph->table.carry_stage!=EXP_CE_STAGE(p,EXP_CE_CROSS_GROUP)) || ph->cal.cal_draw ||
               ph->cal.return_order || ph->has_gdays ||
               (d->nfirst && d->nfirst!=2u*j->size)) {
                snprintf(d->missing,sizeof d->missing,"joint_rounds: incompatible phase/size");return 0;
            }
            for(z=0u;z<ph->table.ntb;++z) {
                const uint8_t tb=ph->table.tiebreak[z];
                if(tb==EXP_CE_TB_OPP_POINTS || tb==EXP_CE_TB_OPP_GOAL_DIFF ||
                   tb==EXP_CE_TB_OPP_GOALS_FOR) {
                    snprintf(d->missing,sizeof d->missing,"joint_rounds: opponent totals unsupported");return 0;
                }
            }
            ph->table.carry_stage=EXP_CE_STAGE(p,EXP_CE_CROSS_GROUP);
        }
        if(ph->allow_same_group && ph->pairing!=EXP_CE_PAIR_WINNERS_RUNNERS_DRAW) {
            snprintf(d->missing,sizeof d->missing,"phase %u: allow_same_group needs WINNERS_RUNNERS_DRAW",(unsigned)p);
            return 0;
        }
        if(ph->first_edition_legs && (ph->kind!=EXP_CE_PHASE_KNOCKOUT || ph->first_edition_legs>2u)) {
            snprintf(d->missing,sizeof d->missing,"phase %u: first_edition_legs needs KNOCKOUT",(unsigned)p);
            return 0;
        }
        if(ph->qualifier_rank && !ph->qualifier_mask) {
            snprintf(d->missing,sizeof d->missing,"phase %u: qualifier_rank needs qualifier_phases",(unsigned)p);
            return 0;
        }
        if(ph->kind==EXP_CE_PHASE_TABLE) {
            if(ph->pairing==EXP_CE_PAIR_RESEED_TABLE) {
                snprintf(d->missing,sizeof d->missing,"phase %u: RESEED_TABLE is KO only",(unsigned)p);
                return 0;
            }
            if(!ExpCeRules_ValidateTable(&ph->table,&err)) {
                snprintf(d->missing,sizeof d->missing,"phase %u %.24s: %.48s",
                         (unsigned)p,err.field,err.reason);return 0;
            }
            if(ph->ncross) {
                if(ph->groups<2u || ph->pairing!=EXP_CE_PAIR_POTS || ph->joint_rounds || ph->gspec ||
                   ph->ntpl_rounds || ph->extras.rounds || ph->split_n ||
                   (ph->table.carry_stage && ph->table.carry_stage!=EXP_CE_STAGE(p,EXP_CE_CROSS_GROUP))) {
                    snprintf(d->missing,sizeof d->missing,"cross_rivals: needs drawn groups only");return 0;
                }
                ph->table.carry_stage=EXP_CE_STAGE(p,EXP_CE_CROSS_GROUP);
            }
            if(ph->cross_tpl) {
                if(ph->groups<2u || (ph->pairing!=EXP_CE_PAIR_POTS && !(ph->pairing==EXP_CE_PAIR_LISTED && ph==&d->phases[p] && p>0u)) || !ph->ntpl_rounds || ph->ncross || ph->joint_rounds ||
                   ph->gspec || ph->extras.rounds || ph->split_n ||
                   (ph->table.carry_stage && ph->table.carry_stage!=EXP_CE_STAGE(p,EXP_CE_CROSS_GROUP))) {
                    snprintf(d->missing,sizeof d->missing,"cross_template: needs drawn groups and a round template");return 0;
                }
                ph->table.carry_stage=EXP_CE_STAGE(p,EXP_CE_CROSS_GROUP);
            }
            if((ph->extras.rounds||ph->extras.nrivalries) &&
               (ph->groups!=1u || !ExpPair_ValidExtras(d->clubs,ph->meetings,&ph->extras))) {
                snprintf(d->missing,sizeof d->missing,"phase %u: extra round policy invalid",(unsigned)p);
                return 0;
            }
            if(!ph->groups || ph->groups>EXP_CE_MAX_GROUPS || !ph->meetings ||
               ph->meetings>4u ||
               (ph->match.needs_winner && !ph->table.draw_penalties)) {
                snprintf(d->missing,sizeof d->missing,
                         "phase %u: groups/meetings invalid",(unsigned)p);
                return 0;
            }
        } else if(ph->kind==EXP_CE_PHASE_KNOCKOUT) {
            if(ph->pairing==EXP_CE_PAIR_RESEED_TABLE &&
               (!p || d->phases[0].kind!=EXP_CE_PHASE_TABLE ||
                d->phases[0].groups!=1u)) {
                snprintf(d->missing,sizeof d->missing,
                         "phase %u: RESEED_TABLE requires opening single table",(unsigned)p);
                return 0;
            }
            if(!ph->match.needs_winner || !ph->pairing ||
               (ph->pairing!=EXP_CE_PAIR_LISTED && ph->higher_home!=1u &&
                ph->higher_home!=2u)) {
                snprintf(d->missing,sizeof d->missing,
                         "phase %u: knockout needs pairing+higher_home",(unsigned)p);
                return 0;
            }
        } else {
            snprintf(d->missing,sizeof d->missing,"phase %u: kind",(unsigned)p);
            return 0;
        }
        {   /* v311: a group phase whose draws are decided on penalties validates its match
             * rules as a tie that needs a winner (penalties allowed, no extra time) */
            ExpCeMatchRules mchk=ph->match;
            if(ph->kind==EXP_CE_PHASE_TABLE && ph->table.draw_penalties)mchk.needs_winner=1u;
            if(!ExpCeRules_ValidateMatch(&mchk,&err)) {                snprintf(d->missing,sizeof d->missing,"phase %u %.24s: %.48s",
                     (unsigned)p,err.field,err.reason);return 0;
            }
        }
        if(!ph->has_window && !ph->ndays && !ph->nrel) {
            snprintf(d->missing,sizeof d->missing,
                     "phase %u: no date window/days",(unsigned)p);return 0;
        }
        if(p+1u<d->nphases && ph->kind==EXP_CE_PHASE_TABLE &&
           !ph->qualify) {
            snprintf(d->missing,sizeof d->missing,
                     "phase %u: qualifiers to next phase missing",(unsigned)p);
            return 0;
        }
    }
    for(p=0;p<d->nsources;++p) {
        const ExpCeSourceSpec *sp=&d->sources[p];
        if(!sp->after_closed && !sp->preserve_groups && !sp->rank_groups)continue;
        /* Whole membership, one earlier tournament: no filtering or
         * fallback. Only an explicit JSON league opts in. */
        if(d->origin!=EXP_CE_ORIGIN_JSON || d->type!=0u ||
           d->nsources!=1u || sp->source!=EXP_CE_SRC_LEAGUE_MEMBERS ||
           !sp->after_closed || !sp->expected_count || sp->competition==d->id ||
           sp->join_phase || sp->skip_qualified || sp->nmembers_of ||
           sp->nexclude || sp->reallocate || sp->nnot_members ||
           sp->season_back_p1 || sp->successor_only ||
           (sp->preserve_groups && sp->rank_groups) ||
           ((sp->preserve_groups || sp->rank_groups) && (d->phases[0].kind!=EXP_CE_PHASE_TABLE ||
               d->phases[0].groups<2u || d->phases[0].pairing!=EXP_CE_PAIR_LISTED))) {
            snprintf(d->missing,sizeof d->missing,"paired league membership: invalid source/options");
            return 0;
        }
    }
    if(!annual_definition_valid(d)) {
        snprintf(d->missing,sizeof d->missing,"annual_table: invalid regular phases/rules");return 0;
    }
    {uint32_t b,z,q;
     for(b=0u;b<d->nbuckets;++b)for(z=0u;z<d->buckets[b].nsel;++z)
         if(d->buckets[b].sel[z].kind==11u){
             const uint32_t last=d->buckets[b].sel[z].a;
             int ok=last<d->nphases && d->buckets[b].nsel==1u && !d->buckets[b].by_interim;
             for(q=0u;ok && q<=last;++q){
                 const ExpCePhaseDef *ph=&d->phases[q];
                 ok=ph->kind==EXP_CE_PHASE_TABLE && ph->groups && !ph->table.carry_stage &&
                    !ph->joint_rounds && !ph->ncross && !ph->cross_tpl &&
                    annual_points_equal(&ph->table,&d->phases[0].table);
             }
             if(!ok){snprintf(d->missing,sizeof d->missing,"phase_campaign_rest: ordinary non-carry tables required");return 0;}
         }}

    if(d->nsuccessor_seed_order) {
        uint8_t joins[EXP_CE_MAX_ENTRANTS+1u],seen[EXP_CE_MAX_ENTRANTS+1u]={0};
        const uint32_t n=seeded_bracket_joins(d,joins);
        uint32_t z;
        /* Explicit source-slot mapping is an opt-in alternative to rating/auto-split/entry-draw seeding. */
        if(!d->seeded_bracket || !d->nsources || d->first_from_sources || d->auto_split_on ||
           d->nentry_draw || d->nrating || d->ranked_groups || d->regional_rank_n ||
           d->access_n || !n || n!=d->nsuccessor_seed_order) {
            snprintf(d->missing,sizeof d->missing,"successor_seed_order: incompatible graph/sources/count");return 0;
        }
        for(z=0;z<n;++z) {
            const uint32_t seed=d->successor_seed_order[z];
            if(!seed || seed>n || seen[seed]++) {
                snprintf(d->missing,sizeof d->missing,"successor_seed_order: not a permutation");return 0;
            }
        }
    }
    if(d->seeded_bracket) {
        uint8_t joins[EXP_CE_MAX_ENTRANTS+1u];
        if(d->origin!=EXP_CE_ORIGIN_JSON || d->ranked_groups || !seeded_bracket_joins(d,joins) ||
           (d->nfirst && !d->first_start_phase && !seeded_bracket_entries(d,d->first,d->nfirst))) {
            snprintf(d->missing,sizeof d->missing,"seeded_bracket: invalid graph or entry seeds");return 0;
        }
    } else {
        for(p=0;p<d->nphases;++p) {
            const ExpCePhaseDef *ph=&d->phases[p];uint32_t t,s;
            if(ph->nseed) {
                uint32_t b,sum=0u;
                int ok=ph->kind==EXP_CE_PHASE_KNOCKOUT && ph->pairing==EXP_CE_PAIR_SOURCES && ph->nties<=16u;
                for(b=0;ok && b<ph->nseed;++b) {
                    const uint32_t q=ph->seed_block[b].phase;
                    sum+=ph->seed_block[b].size;
                    if(ph->seed_block[b].key[0]==7u)ok=q<p && d->phases[q].nseed;
                    else ok=q>=1u && q<=p && d->phases[q-1u].kind==EXP_CE_PHASE_TABLE;
                }
                if(!ok || sum!=2u*ph->nties || (ph->seed_top[0] && (ph->seed_top[1]>=p || !ph->seed_top[1]))) {
                    snprintf(d->missing,sizeof d->missing,"phase %u: invalid seeding",(unsigned)p);return 0;
                }
            }
            if(ph->nties>(ph->large_round?48u:ph->nseed?16u:8u) || ph->host_mode==3u || ph->first_host_order) {
                snprintf(d->missing,sizeof d->missing,"seeded_bracket required");return 0;
            }
            for(t=0;t<ph->nties;++t)for(s=0;s<2u;++s) {
                const uint8_t *x=ph->tsrc[t][s];
                if((x[0]==6u && !ph->entry_ties) || ((x[0]==2u || x[0]==3u) && (!x[1] || x[2]>(ph->large_round?48u:16u)))) {
                    snprintf(d->missing,sizeof d->missing,"seeded_bracket required for tie source");return 0;
                }
            }
        }
    }
    if(!regional_rank_valid(d)){
        snprintf(d->missing,sizeof d->missing,"regional_rank: invalid dependency/seeded graph");return 0;
    }
    if(!ranked_definition_valid(d)){
        snprintf(d->missing,sizeof d->missing,"ranked_playoff: invalid dependency/phase shape");return 0;
    }
    {
        const ExpCePhaseDef *last=&d->phases[d->nphases-1u];
        if(last->kind==EXP_CE_PHASE_TABLE && last->groups!=1u && !last->split_n) {
            snprintf(d->missing,sizeof d->missing,
                     "last phase has groups: no title decider");
            return 0;
        }
    }
    return 1;
}
int ExpCe_AddDefinition(const ExpCeDef *def)
{
    ExpCeDef *d;
    if(!def || !def->id || def_find(def->id))return 0;
    if(!ce_grow((void **)&s_ce.defs,&s_ce.cdefs,s_ce.ndefs+1u,sizeof *s_ce.defs))
        return 0;
    d=&s_ce.defs[s_ce.ndefs++];
    *d=*def;
    (void)def_check(d);
    d->rules_hash=def_hash(d);
    def_index_rebuild();
    return 1;
}
int ExpCe_LeagueDefinition(uint16_t world,uint8_t country,uint8_t comp_id,
    uint8_t division,uint8_t divisions,uint16_t clubs,uint8_t meetings,
    uint8_t points_for_win,uint8_t subs,uint8_t bench,uint8_t promoted,
    uint8_t relegated,uint8_t promoted_po,uint8_t relegated_po,
    const ExpCeWindow *window,ExpCeDef *out)
{
    ExpCePhaseDef *ph;
    if(!out)return 0;
    memset(out,0,sizeof *out);
    out->id=ExpCe_LeagueCompetitionId(country,comp_id,division);
    out->world=world;out->country=country;out->type=0u;
    out->origin=EXP_CE_ORIGIN_LEAGUE;
    out->comp_id=comp_id;out->division=division;out->divisions=divisions;
    out->promoted=promoted;out->relegated=relegated;out->clubs=clubs;
    snprintf(out->name,sizeof out->name,"LEAGUE %u/%u/%u",
             (unsigned)country,(unsigned)comp_id,(unsigned)division+1u);
    snprintf(out->source_file,sizeof out->source_file,"leagues.json");
    out->nphases=1u;
    ph=&out->phases[0];
    ph->kind=EXP_CE_PHASE_TABLE;ph->groups=1u;ph->meetings=meetings;
    if(!ExpCeRules_FromOgLeague(points_for_win,subs,bench,&ph->table,&ph->match))
        snprintf(ph->missing,sizeof ph->missing,
                 "OG league rules invalid (points/subs/bench)");
    if(window){ph->has_window=1u;ph->window=*window;}
    else snprintf(ph->missing,sizeof ph->missing,"league_calendar.json row");
    /* Playoff/playout counts exist in the OG record but their format does
     * not: never invent a playoff bracket. */
    if(promoted_po || relegated_po)
        snprintf(out->missing,sizeof out->missing,
                 "promotion/relegation playoff format not defined");
    out->has_expiry=0u; /* expiry = end of the league window */
    return 1;
}

/* ------------------------------------------------------------------ */
/* dates                                                                */
/* ------------------------------------------------------------------ */
static int md_on_or_after(uint8_t m,uint8_t d,int32_t from,int32_t *out)
{
    ExpandedWorldDate f;
    uint32_t k;
    if(!ExpandedWorld_IndexToDate(from,&f))return 0;
    for(k=0;k<3u;++k) {
        ExpandedWorldDate x={(uint16_t)(f.year+k),m,d};
        int32_t idx=0;
        if(m==2u && d==29u && !ExpandedWorld_DateToIndex(x,&idx))x.day=28u;
        if(!ExpandedWorld_DateToIndex(x,&idx))return 0;
        if(idx>=from){*out=idx;return 1;}
    }
    return 0;
}
static int edition_start_day(const ExpCeDef *d,uint16_t year,int32_t *out)
{
    const ExpCeWindow *w=&d->phases[0].window;
    if(d->phases[0].ndays && year==d->first_year){*out=d->phases[0].days[0];return 1;}
    if(!d->phases[0].has_window)return 0;
    if(d->ranked_groups && (uint32_t)year+d->ranked_start_offset>UINT16_MAX)return 0;
    ExpandedWorldDate x={(uint16_t)(d->ranked_groups?year+d->ranked_start_offset:year-d->start_year_offset),w->first_m,w->first_d};
    uint32_t i;
    if(!ExpandedWorld_DateToIndex(x,out))return 0;
    /* The opening parallel block shares one edition key. Anchor it to
     * the earliest window so a preliminary cannot wrap into the next year. */
    for(i=1u;i<d->nphases && d->phases[i].parallel;++i) {
        const ExpCePhaseDef *p=&d->phases[i];
        int32_t first;
        if(!p->has_window)continue;
        x.month=p->window.first_m;x.day=p->window.first_d;
        if(!ExpandedWorld_DateToIndex(x,&first))return 0;
        if(first<*out)*out=first;
    }
    return 1;
}
static int edition_expiry_day(const ExpCeDef *d,uint16_t year,int32_t start,
                              int32_t *out)
{
    const ExpCePhaseDef *lp=&d->phases[d->nphases-1u];
    const ExpCeWindow *w=&lp->window;
    if(d->has_expiry) {
        ExpandedWorldDate x={(uint16_t)(year+d->expiry_year_offset),
                             d->expiry_m,d->expiry_d};
        return ExpandedWorld_DateToIndex(x,out);
    }
    if(lp->ndays && year==d->first_year){*out=lp->days[lp->ndays-1u];return 1;}
    if(!lp->has_window)return 0;
    /* the last phase window end, first occurrence after the start */
    return md_on_or_after(w->last_m,w->last_d,start,out);
}
/* v00.13.342: days on which a club of the phase being generated already has
 * a fixture of another competition (sorted). The planner never uses them. */
/* Reusable temporary storage, not a calendar or a second registry.
 * All participant keys use world + kind + stable_club. */
static int busy_cmp(const void *a,const void *b)
{
    const int32_t x=*(const int32_t *)a,y=*(const int32_t *)b;
    return x<y?-1:x>y?1:0;
}
/* One optional fixed recovery lane, active only during joint START planning.
 * It is not discarded when other competitions yield priority. */
static int32_t s_recovery_plan_day;
static uint32_t s_recovery_plan_rest;
static int busy_blocked(void *ctx,int32_t day)
{
    (void)ctx;
    if(s_recovery_plan_day && (int64_t)day>= (int64_t)s_recovery_plan_day-s_recovery_plan_rest &&
       (int64_t)day<= (int64_t)s_recovery_plan_day+s_recovery_plan_rest)return 1;
    return s_busy_n && bsearch(&day,s_busy,s_busy_n,sizeof s_busy[0],busy_cmp)!=NULL;
}
static int busy_key_cmp(const void *aa,const void *bb)
{
    const ExpandedClubKey *a=(const ExpandedClubKey *)aa,*b=(const ExpandedClubKey *)bb;
    if(a->world!=b->world)return a->world<b->world?-1:1;
    if(a->kind!=b->kind)return a->kind<b->kind?-1:1;
    return a->stable_club<b->stable_club?-1:a->stable_club>b->stable_club?1:0;
}
static int busy_build(const ExpandedUniversalRegistry *r,const ExpCeEntrant *ent,uint32_t n)
{
    uint32_t i,j,w=0u;
    ExpandedClubKey keys[EXP_CE_MAX_ENTRANTS];
    s_busy_n=0u;
    if(!r || !n)return 1;
    if(n>EXP_CE_MAX_ENTRANTS)return 0;
    for(j=0u;j<n;++j)keys[j]=ent[j].club;
    qsort(keys,n,sizeof keys[0],busy_key_cmp);
    for(i=0u;i<r->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        if(bsearch(&f->home,keys,n,sizeof keys[0],busy_key_cmp) ||
           bsearch(&f->away,keys,n,sizeof keys[0],busy_key_cmp)) {
            if(w==UINT32_MAX || !ce_grow((void **)&s_busy,&s_busy_cap,w+1u,sizeof *s_busy))
                return 0;
            s_busy[w++]=f->day_index;
        }
    }
    if(w) {
        uint32_t unique=1u;
        qsort(s_busy,w,sizeof s_busy[0],busy_cmp);
        for(i=1u;i<w;++i)
            if(s_busy[i]!=s_busy[unique-1u])s_busy[unique++]=s_busy[i];
        s_busy_n=unique;
    }
    return 1;
}
/* breaks of the last planned window (read by the day profile) */
static ExpandedDatePlanBreak s_plan_breaks[EXP_DATE_PLAN_MAX_BREAKS];
static uint32_t s_plan_nbreaks;
static int32_t s_plan_first_day,s_plan_last_day;
static int s_plan_national;   /* edition being planned has national teams */
static uint8_t s_plan_intl;   /* effective international window types of the phase */
/* Plan `rounds` civil days for a phase. earliest = first allowed day. */
static int plan_window_days(const ExpCePhaseDef *ph,int32_t edition_start,
                            int32_t earliest,uint32_t rounds,int32_t *days,int relax_weekdays);
/* explicit verified days (first edition) or the window planner */
static int plan_phase_days_ex(const ExpCeDef *d,const ExpCeEdition *e,
                              const ExpCePhaseDef *ph,int32_t earliest,
                              uint32_t rounds,int32_t *days)
{
    s_plan_nbreaks=0u;
    s_plan_first_day=INT32_MIN;s_plan_last_day=INT32_MAX;
    s_plan_national=e && e->participant_kind==EXP_PARTICIPANT_NATIONAL;
    s_plan_intl=ph->window.intl;
    if(s_plan_intl==EXP_INTL_INHERIT)   /* league finals/play-outs: same as the league season */
        s_plan_intl=(d && d->origin==EXP_CE_ORIGIN_LEAGUE && d->phases[0].window.intl!=EXP_INTL_INHERIT)?
                    d->phases[0].window.intl:0u;
    if(ph->ndays && e->year==d->first_year) {
        uint32_t i;
        if(ph->ndays!=rounds)return 0;
        for(i=0;i<rounds;++i) {
            if(ph->days[i]<earliest || (i && ph->days[i]<=ph->days[i-1u]))return 0;
            days[i]=ph->days[i];
        }
        return 1;
    }
    if(!ph->has_window)return 0;
    return plan_window_days(ph,e->key.start_day,earliest,rounds,days,
                            d && d->origin==EXP_CE_ORIGIN_JSON);
}
static int plan_window_days(const ExpCePhaseDef *ph,int32_t edition_start,
                            int32_t earliest,uint32_t rounds,int32_t *days,int relax_weekdays)
{
    ExpandedDatePlanPolicy pol;
    const ExpCeWindow *w=&ph->window;
    int32_t first=0,last=0;
    uint32_t i;
    memset(&pol,0,sizeof pol);
    if(!md_on_or_after(w->first_m,w->first_d,edition_start,&first))return 0;
    if(!md_on_or_after(w->last_m,w->last_d,first,&last))return 0;
    if(w->last_year_offset) {
        /* explicit year offset (league windows crossing New Year) */
        ExpandedWorldDate fs,x;
        if(!ExpandedWorld_IndexToDate(first,&fs))return 0;
        x=(ExpandedWorldDate){(uint16_t)(fs.year+w->last_year_offset),
                              w->last_m,w->last_d};
        if(!ExpandedWorld_DateToIndex(x,&last))return 0;
    }
    { ExpandedWorldDate season;
        if(!ExpandedWorld_IndexToDate(first,&season))return 0;
        ExpCalResearch_SetTemplate(&ph->cal.research,season.year,&pol);
    }
    if(first<earliest)first=earliest;
    if(last<first)return 0;
    if(w->play_in) {
        /* v00.13.360 national-team rounds inside the international windows of
         * the phase period (GAME_TEMPLATE of the FIFA calendar): each window
         * holds (length+1)/4 rounds (9 days: 2, 16 days: 4), from its 2nd day,
         * `rest` days apart, never on a busy day; windows in order. */
        ExpIntlWindow iw[16];
        const uint32_t nw=ExpIntl_Overlapping(w->play_in,first,last,iw,16u);
        uint32_t k=0u,q;
        int32_t prev=INT32_MIN/2;
        for(q=0;q<nw && k<rounds;++q) {
            const uint32_t cap=(uint32_t)(iw[q].last_day-iw[q].first_day+2)/4u;
            uint32_t used=0u;
            int32_t dd;
            for(dd=iw[q].first_day+1;dd<=iw[q].last_day && used<cap && k<rounds;++dd) {
                if(dd<first || dd>last || dd<prev+(int32_t)w->rest+1 || busy_blocked(NULL,dd))continue;
                days[k++]=dd;prev=dd;++used;
            }
        }
        s_plan_nbreaks=0u;
        if(k<rounds)fprintf(stderr,"[ce-intl] PLAY_IN_WINDOWS_TOO_FEW rounds=%lu dated=%lu\n",
                            (unsigned long)rounds,(unsigned long)k);
        return k==rounds;
    }
    pol.first_day=first;pol.last_day=last;
    pol.match_weekdays=w->weekdays;pol.extra_weekdays=w->extra_weekdays;
    pol.min_rest_days=w->rest;
    pol.blocked=busy_blocked;
    for(i=0;i<w->nbreaks && i<EXP_DATE_PLAN_MAX_BREAKS;++i) {
        ExpandedDatePlanBreak *b=&pol.breaks[pol.break_count];
        if(w->break_season[i]) {   /* break of one edition only */
            ExpandedWorldDate es;
            if(!ExpandedWorld_IndexToDate(edition_start,&es) || es.year!=w->break_season[i])continue;
        }
        if(!md_on_or_after(w->breaks[i][0],w->breaks[i][1],first,&b->first_day) ||
           !md_on_or_after(w->breaks[i][2],w->breaks[i][3],b->first_day,
                           &b->last_day))return 0;
        ++pol.break_count;
    }
    {   /* v00.13.354: international windows (global table) of the declared
         * types; a national-team edition plays IN them. Games stopped by a
         * window move after it (window extended, logged). */
        int32_t ext=0;
        const uint8_t kind=(uint8_t)(s_plan_national?0u:s_plan_intl);
        int ok=ExpIntl_PlanWithWindows(&pol,kind,rounds,days,&ext);
        if(!ok && relax_weekdays) {
            ExpandedDatePlanPolicy base=pol;
            base.match_weekdays=0x7Fu;base.extra_weekdays=0u;
            ok=ExpIntl_PlanWithWindows(&base,kind,rounds,days,&ext);pol=base;
        }
        /* the day profile later moves single games: same breaks */
        s_plan_nbreaks=pol.break_count;
        s_plan_first_day=pol.first_day;s_plan_last_day=pol.last_day;
        memcpy(s_plan_breaks,pol.breaks,sizeof s_plan_breaks);
        if(ok && ext)fprintf(stderr,"[ce-intl] WINDOW_EXTENDED_AFTER_INTERNATIONAL_BREAK +%ld days (window end %ld -> %ld)\n",(long)ext,(long)last,(long)pol.last_day);
        return ok;
    }
}

/* ------------------------------------------------------------------ */
/* fixtures                                                             */
/* ------------------------------------------------------------------ */
static uint64_t fixture_event_id(const ExpandedFixtureKey *k)
{
    uint64_t h=UINT64_C(14695981039346656037);
    uint32_t v[7];
    unsigned i;
    v[0]=k->edition.competition.stable_competition;
    v[1]=(uint32_t)k->edition.start_day;v[2]=k->edition.sequence;
    v[3]=k->stage;v[4]=k->tie;v[5]=k->leg;v[6]=k->replay;
    for(i=0;i<sizeof v;++i){h^=((const uint8_t *)v)[i];h*=UINT64_C(1099511628211);}
    h&=UINT64_C(0x0fffffffffffffff);
    if(!h)h=1u;
    return ((uint64_t)k->edition.competition.world<<60)|h;
}
/* ---- v00.13.376 derived stage index (RG-CE-FORWARD-PERF) ----
 * (edition, stage) -> event ids of its fixtures. Derived only: maintained by
 * the CE when IT inserts or prunes through the host, rebuilt from the
 * registry when the registry changed by any other path (other pointer,
 * count or layout revision), and abandoned (full-scan fallback) the moment
 * an id is not found. Readers get positions in registry order, so their
 * iteration order is exactly the full scan's. Never an authority, never in
 * the CAR. */
typedef struct SxEntry { ExpandedEditionKey ed; uint32_t stage; uint64_t *ids; uint32_t n,cap; uint8_t used; } SxEntry;
static SxEntry *s_sx;
static uint32_t s_sxcap,s_sxused,s_sxtotal;
static const ExpandedUniversalRegistry *s_sxreg;
static uint64_t s_sxrev;
static int s_sxok;
static uint32_t sx_hash(ExpandedEditionKey ed,uint32_t st)
{
    uint32_t v[5]={ed.competition.stable_competition,(uint32_t)ed.start_day,ed.sequence,ed.competition.world,st};
    uint64_t h=UINT64_C(14695981039346656037);
    unsigned i;
    for(i=0;i<sizeof v;++i){h^=((const uint8_t *)v)[i];h*=UINT64_C(1099511628211);}
    return (uint32_t)(h^(h>>32));
}
static void sx_clear(void)
{
    uint32_t i;
    for(i=0;i<s_sxcap;++i)free(s_sx[i].ids);
    free(s_sx);s_sx=NULL;s_sxcap=s_sxused=s_sxtotal=0u;s_sxreg=NULL;s_sxrev=0u;s_sxok=0;
}
static SxEntry *sx_slot(ExpandedEditionKey ed,uint32_t st,int create)
{
    uint32_t h,i;
    if(create && (s_sxused+1u)*2u>s_sxcap) {        /* grow: rehash moving the id vectors */
        const uint32_t nc=s_sxcap?s_sxcap*2u:1024u;
        SxEntry *nt=(SxEntry *)calloc(nc,sizeof *nt);
        if(!nt)return NULL;
        for(i=0;i<s_sxcap;++i)if(s_sx[i].used) {
            uint32_t k=sx_hash(s_sx[i].ed,s_sx[i].stage)&(nc-1u);
            while(nt[k].used)k=(k+1u)&(nc-1u);
            nt[k]=s_sx[i];
        }
        free(s_sx);s_sx=nt;s_sxcap=nc;
    }
    if(!s_sxcap)return NULL;
    h=sx_hash(ed,st)&(s_sxcap-1u);
    while(s_sx[h].used) {
        if(s_sx[h].stage==st && ExpandedEditionKey_Equal(s_sx[h].ed,ed))return &s_sx[h];
        h=(h+1u)&(s_sxcap-1u);
    }
    if(!create)return NULL;
    memset(&s_sx[h],0,sizeof s_sx[h]);
    s_sx[h].ed=ed;s_sx[h].stage=st;s_sx[h].used=1u;++s_sxused;
    return &s_sx[h];
}
static int sx_add(const ExpandedUniversalFixture *f)
{
    SxEntry *e=sx_slot(f->key.edition,f->key.stage,1);
    if(!e)return 0;
    if(e->n==e->cap) {
        const uint32_t nc=e->cap?e->cap*2u:8u;
        uint64_t *ni=(uint64_t *)realloc(e->ids,nc*sizeof *ni);
        if(!ni)return 0;
        e->ids=ni;e->cap=nc;
    }
    e->ids[e->n++]=f->event_id;
    return 1;
}
static int sx_rebuild(const ExpandedUniversalRegistry *r)
{
    uint32_t i;
    sx_clear();
    if(!r || !r->fixtures)return 0;
    for(i=0;i<r->fixture_count;++i)if(!sx_add(&r->fixtures[i])){sx_clear();return 0;}
    s_sxreg=r;s_sxtotal=r->fixture_count;s_sxrev=r->position_revision;s_sxok=1;
    return 1;
}
static int sx_current(const ExpandedUniversalRegistry *r)
{
    return s_sxok && s_sxreg==r && s_sxtotal==r->fixture_count && s_sxrev==r->position_revision;
}
/* after the CE inserted n fixtures through the host */
static void sx_after_insert(const ExpandedUniversalRegistry *r,const ExpandedUniversalFixture *f,uint32_t n,
                            uint32_t count_before,uint64_t rev_before)
{
    uint32_t i;
    if(!s_sxok || s_sxreg!=r || s_sxtotal!=count_before || s_sxrev!=rev_before ||
       r->fixture_count!=count_before+n){s_sxok=0;return;}
    for(i=0;i<n;++i)if(!sx_add(&f[i])){s_sxok=0;return;}
    s_sxtotal=r->fixture_count;s_sxrev=r->position_revision;
}
/* after the CE pruned an edition through the host */
static void sx_after_prune(const ExpandedUniversalRegistry *r,ExpandedEditionKey ed,
                           uint32_t count_before,uint64_t rev_before)
{
    uint32_t i,removed=0u;
    if(!s_sxok || s_sxreg!=r || s_sxtotal!=count_before || s_sxrev!=rev_before){s_sxok=0;return;}
    for(i=0;i<s_sxcap;++i)
        if(s_sx[i].used && ExpandedEditionKey_Equal(s_sx[i].ed,ed)){removed+=s_sx[i].n;s_sx[i].n=0u;}
    if(count_before-removed!=r->fixture_count){s_sxok=0;return;}
    s_sxtotal=r->fixture_count;s_sxrev=r->position_revision;
}
static int sx_pos_cmp(const void *a,const void *b)
{const uint32_t x=*(const uint32_t *)a,y=*(const uint32_t *)b;return x<y?-1:x>y?1:0;}
static int sx_prune_call(const ExpandedUniversalRegistry *r,const ExpCeHost *host,ExpandedEditionKey ed)
{
    const uint32_t cb=r?r->fixture_count:0u;
    const uint64_t rb=r?r->position_revision:0u;
    if(!host->prune(host->user,ed))return 0;
    if(r)sx_after_prune(r,ed,cb,rb);else s_sxok=0;
    return 1;
}
static int ce_stage_rows(const ExpandedUniversalRegistry *r,ExpandedEditionKey ed,uint32_t st,
                         uint32_t *pos,uint32_t cap,uint32_t *n)
{
    const SxEntry *e;
    uint32_t i;
    if(!r || !r->fixtures || !r->fixtures_sorted_by_event || !n)return 0;
    if(!sx_current(r) && !sx_rebuild(r))return 0;
    e=sx_slot(ed,st,0);
    *n=e?e->n:0u;
    if(!e || e->n>cap)return 1;
    for(i=0;i<e->n;++i) {
        const ExpandedUniversalFixture *f=
            ExpandedUniversal_Find((ExpandedUniversalRegistry *)r,e->ids[i]);
        if(!f || f->key.stage!=st || !ExpandedEditionKey_Equal(f->key.edition,ed)){s_sxok=0;return 0;}
        pos[i]=(uint32_t)(f-r->fixtures);
    }
    if(e->n>1u)qsort(pos,e->n,sizeof *pos,sx_pos_cmp);   /* registry order = full-scan order */
    return 1;
}
typedef struct GenBuf {
    ExpandedUniversalFixture *f;
    uint32_t n,cap;
} GenBuf;
static int gen_push(GenBuf *g,const ExpandedUniversalFixture *f)
{
    if(!ce_grow((void **)&g->f,&g->cap,g->n+1u,sizeof *g->f))return 0;
    g->f[g->n++]=*f;
    return 1;
}
/* v00.13.342 generic priority + make-up (recupero) rule. A phase is planned
 * avoiding every day on which one of its clubs already has a fixture; when
 * its own window cannot fit (e.g. a short knockout window) the phase has
 * priority: it is planned ignoring those days and the already registered,
 * still SCHEDULED, future fixtures of OTHER editions that collide are moved
 * to the first following day free for both clubs. Nothing is invented. */
static int plan_with_priority(const ExpCeDef *d,const ExpCeEdition *e,
                              const ExpCePhaseDef *ph,int32_t earliest,
                              uint32_t rounds,int32_t *days)
{
    const uint32_t keep=s_busy_n;
    if(plan_phase_days_ex(d,e,ph,earliest,rounds,days))return 1;
    if(!keep)return 0;
    s_busy_n=0u;                    /* priority: ignore the other competitions' days */
    if(plan_phase_days_ex(d,e,ph,earliest,rounds,days))return 1;
    s_busy_n=keep;
    return 0;
}
#define EXP_CE_MAKEUP_MAX 64u
#define EXP_CE_MAKEUP_SPAN 35
static int club_free_on(const ExpandedUniversalRegistry *r,const GenBuf *g,uint64_t skip_id,
                        ExpandedClubKey c1,ExpandedClubKey c2,int32_t day)
{
    uint32_t i;
    for(i=0u;i<r->fixture_count;++i) {
        const ExpandedUniversalFixture *x=&r->fixtures[i];
        if(x->day_index!=day || x->event_id==skip_id)continue;
        if(ExpandedClubKey_Equal(x->home,c1) || ExpandedClubKey_Equal(x->away,c1) ||
           ExpandedClubKey_Equal(x->home,c2) || ExpandedClubKey_Equal(x->away,c2))return 0;
    }
    for(i=0u;i<g->n;++i) {
        const ExpandedUniversalFixture *x=&g->f[i];
        if(x->day_index!=day)continue;
        if(ExpandedClubKey_Equal(x->home,c1) || ExpandedClubKey_Equal(x->away,c1) ||
           ExpandedClubKey_Equal(x->home,c2) || ExpandedClubKey_Equal(x->away,c2))return 0;
    }
    return 1;
}
/* Temporary date/position index for collision discovery only. It is never
 * retained across reschedules; original registry order within each date
 * is preserved so the make-up decision order cannot change. */
typedef struct CeCollisionDateIndex {
    int32_t day;
    uint32_t pos;
} CeCollisionDateIndex;
static int collision_date_cmp(const void *aa,const void *bb)
{
    const CeCollisionDateIndex *a=(const CeCollisionDateIndex *)aa;
    const CeCollisionDateIndex *b=(const CeCollisionDateIndex *)bb;
    if(a->day!=b->day)return a->day<b->day?-1:1;
    return a->pos<b->pos?-1:a->pos>b->pos?1:0;
}
static CeCollisionDateIndex *collision_date_index(const ExpandedUniversalRegistry *r)
{
    CeCollisionDateIndex *v;
    uint32_t i;
    if(!r->fixture_count)return NULL;
#if SIZE_MAX < UINT64_MAX
    if((size_t)r->fixture_count>SIZE_MAX/sizeof *v)return NULL;
#endif
    v=(CeCollisionDateIndex *)malloc((size_t)r->fixture_count*sizeof *v);
    if(!v)return NULL;
    for(i=0u;i<r->fixture_count;++i) {
        v[i].day=r->fixtures[i].day_index;
        v[i].pos=i;
    }
    qsort(v,r->fixture_count,sizeof *v,collision_date_cmp);
    return v;
}
static uint32_t collision_first_day(const CeCollisionDateIndex *v,uint32_t n,int32_t day)
{
    uint32_t lo=0u,hi=n;
    while(lo<hi) {
        const uint32_t mid=lo+(hi-lo)/2u;
        if(v[mid].day<day)lo=mid+1u;else hi=mid;
    }
    return lo;
}
/* 1 = no collision remains (after moving make-ups), 0 = cannot be resolved */
static int resolve_collisions(ExpandedUniversalRegistry *r,const ExpCeHost *host,
                              const GenBuf *g,int32_t today)
{
    uint64_t ids[EXP_CE_MAKEUP_MAX];
    uint32_t n=0u,i,j,k;
    CeCollisionDateIndex *dates=NULL;
    if(!r)return 1;
    /* Avoid building an index for a small phase; allocation failure uses
     * the original complete scan (same checks, no skipped fixtures). */
    if(g->n>=16u)dates=collision_date_index(r);
    for(i=0u;i<g->n;++i) {
        const ExpandedUniversalFixture *y=&g->f[i];
        const uint32_t start=dates?collision_first_day(dates,r->fixture_count,y->day_index):0u;
        for(j=start;j<r->fixture_count;++j) {
            const ExpandedUniversalFixture *x;
            const ExpandedFixtureLedgerEntry *entry;
            int dup=0;
            if(dates && dates[j].day!=y->day_index)break;
            x=&r->fixtures[dates?dates[j].pos:j];
            if(x->day_index!=y->day_index)continue;
            if(!ExpandedClubKey_Equal(x->home,y->home) && !ExpandedClubKey_Equal(x->home,y->away) &&
               !ExpandedClubKey_Equal(x->away,y->home) && !ExpandedClubKey_Equal(x->away,y->away))continue;
            if(x->event_id==y->event_id)goto rejected;
            entry=ExpandedUniversal_EntryFor(r,x);
            if(x->day_index<=today || !entry ||
               entry->state!=EXP_FIXTURE_SCHEDULED)goto rejected;
            for(k=0u;k<n;++k)if(ids[k]==x->event_id)dup=1;
            if(dup)continue;
            if(n>=EXP_CE_MAKEUP_MAX || !host || !host->reschedule)goto rejected;
            ids[n++]=x->event_id;
        }
    }
    free(dates); /* subsequent rescheduling may mutate/reallocate registry */
    for(k=0u;k<n;++k) {
        const ExpandedUniversalFixture *x=ExpandedUniversal_Find(r,ids[k]);
        int32_t day,to=0,from;
        if(!x)return 0;
        from=x->day_index;
        for(day=x->day_index+1;day<=x->day_index+EXP_CE_MAKEUP_SPAN;++day)
            if(club_free_on(r,g,ids[k],x->home,x->away,day)){to=day;break;}
        if(!to || !host->reschedule(host->user,ids[k],to))return 0;
        fprintf(stderr,"[ce-engine] MAKEUP event=%llu moved +%d days (priority phase)\n",
                (unsigned long long)ids[k],(int)(to-from));
    }
    return 1;
rejected:
    free(dates);
    return 0;
}
static void fixture_base(const ExpCeDef *d,const ExpCeEdition *e,
                         ExpandedUniversalFixture *f)
{
    memset(f,0,sizeof *f);
    f->key.edition=e->key;
    f->country=d->country;
    f->slot=d->origin==EXP_CE_ORIGIN_LEAGUE?d->division:(uint8_t)e->phase;
    f->competition_type=d->type;
}
typedef struct RrCtx {
    GenBuf *g;
    const ExpCeDef *d;
    const ExpCeEdition *e;
    const ExpandedClubKey *clubs;
    uint32_t n,rounds_per_cycle,group,phase;
    const int32_t *days;
    uint32_t serial_base;
    const uint8_t *return_map;   /* ASYMMETRIC: odd cycle round -> position */
    const int8_t *group_off;     /* first edition verified day offsets of this group */
    uint32_t cycles;
    const int32_t *match_day;    /* v00.13.357 [round][4] date per match (or NULL) */
    uint32_t match_nm;
} RrCtx;
static int rr_emit(void *user,uint32_t cycle,uint32_t round,uint32_t serial,
                   uint32_t home,uint32_t away)
{
    RrCtx *c=(RrCtx *)user;
    ExpandedUniversalFixture f;
    if(home>=c->n || away>=c->n)return 0;
    fixture_base(c->d,c->e,&f);
    f.home=c->clubs[home];f.away=c->clubs[away];
    {
        const uint32_t pos=(c->return_map && (cycle&1u) && cycle<c->cycles &&
                            round<c->rounds_per_cycle)?c->return_map[round]:round;
        f.day_index=c->days[cycle*c->rounds_per_cycle+pos];
        if(c->group_off && cycle*c->rounds_per_cycle+pos<16u)
            f.day_index+=c->group_off[cycle*c->rounds_per_cycle+pos];
    }
    if(c->match_day && c->match_nm && serial/c->match_nm<8u && serial%c->match_nm<4u &&
       c->match_day[(serial/c->match_nm)*4u+serial%c->match_nm])
        f.day_index=c->match_day[(serial/c->match_nm)*4u+serial%c->match_nm];
    f.key.stage=EXP_CE_STAGE(c->phase,c->group);
    f.key.tie=c->serial_base+serial+1u;
    f.key.leg=(uint16_t)cycle;
    f.event_id=fixture_event_id(&f.key);
    return gen_push(c->g,&f);
}
static int key_cmp(const void *a,const void *b)
{
    const ExpandedClubKey *x=(const ExpandedClubKey *)a,*y=(const ExpandedClubKey *)b;
    return x->stable_club<y->stable_club?-1:x->stable_club>y->stable_club?1:0;
}
/* deterministic CE game draw (documented): FNV seeded by edition/phase */
static uint64_t draw_next(uint64_t *s)
{
    *s^=*s<<13;*s^=*s>>7;*s^=*s<<17;
    return *s;
}
static uint64_t draw_seed(const ExpCeEdition *e,uint32_t phase)
{
    uint64_t h=UINT64_C(14695981039346656037);
    uint32_t v[4]={e->key.competition.stable_competition,
                   (uint32_t)e->key.start_day,e->key.sequence,phase};
    unsigned i;
    for(i=0;i<sizeof v;++i){h^=((const uint8_t *)v)[i];h*=UINT64_C(1099511628211);}
    return h?h:1u;
}
static void draw_shuffle(ExpCeEntrant *a,uint32_t n,uint64_t *seed)
{
    uint32_t i;
    for(i=n;i>1u;--i) {
        const uint32_t j=(uint32_t)(draw_next(seed)%i);
        ExpCeEntrant t=a[i-1u];a[i-1u]=a[j];a[j]=t;
    }
}

/* ---- v00.13.354 calendar rules: asymmetric return, draw, day profile ---- */
/* registry + this phase: is `day` free for both clubs of x? (profile) */
typedef struct ProfileCtx {const ExpandedUniversalRegistry *r;} ProfileCtx;
static int profile_free_day(void *ctx,const ExpandedUniversalFixture *x,
                            const ExpandedUniversalFixture *all,uint32_t n,int32_t day)
{
    const ProfileCtx *p=(const ProfileCtx *)ctx;
    GenBuf g;
    uint32_t b;
    for(b=0u;b<s_plan_nbreaks;++b)
        if(day>=s_plan_breaks[b].first_day && day<=s_plan_breaks[b].last_day)return 0;
    g.f=(ExpandedUniversalFixture *)all;g.n=n;g.cap=n;
    return !p->r || club_free_on(p->r,&g,x->event_id,x->home,x->away,day);
}
/* Inspect chronological sequences including both intra- and inter-group
 * games. The joint template may never bypass explicit max-run/return-gap. */
static int grouped_run_ok(const GenBuf *g,ExpandedClubKey clubs[EXP_CE_MAX_GROUPS][EXP_CE_MAX_ENTRANTS],
                        const uint32_t *sizes,uint32_t ngroups,uint32_t maxrun,uint32_t mingap,
                        int32_t cutoff,uint32_t rest)
{
    uint32_t gi,i,k;
    if(!maxrun && !mingap && !rest)return 1;
    for(gi=0u;gi<ngroups;++gi)for(i=0u;i<sizes[gi];++i) {
        uint32_t run=0u,played=0u,lastpos[256]={0};
        int32_t prev=INT32_MIN;
        int last=-1;
        for(;;) {
            uint32_t best=UINT32_MAX,og,oi;
            int32_t day=INT32_MAX;
            const ExpandedUniversalFixture *f;
            int home;
            for(k=0u;k<g->n;++k)if(g->f[k].day_index>prev && g->f[k].day_index<day &&
                (ExpandedClubKey_Equal(g->f[k].home,clubs[gi][i]) ||
                 ExpandedClubKey_Equal(g->f[k].away,clubs[gi][i]))) {
                best=k;day=g->f[k].day_index;
            }
            if(best==UINT32_MAX)break;
            f=&g->f[best];home=ExpandedClubKey_Equal(f->home,clubs[gi][i]);
            if(day>=cutoff && rest && prev!=INT32_MIN && (int64_t)day-prev<rest)return 0;
            run=home==last?run+1u:1u;last=home;prev=day;++played;
            if(day>=cutoff && maxrun && run>maxrun)return 0;
            if(mingap) {
                uint32_t base=0u;
                for(og=0u;og<ngroups;++og){
                    for(oi=0u;oi<sizes[og];++oi)
                        if(ExpandedClubKey_Equal(home?f->away:f->home,clubs[og][oi]))break;
                    if(oi<sizes[og])break;
                    base+=sizes[og];
                }
                if(og>=ngroups || base+oi>=256u ||
                   (day>=cutoff && lastpos[base+oi] && played-lastpos[base+oi]<mingap))return 0;
                lastpos[base+oi]=played;
            }
        }
    }
    return 1;
}

/* Independent validation of a generated TABLE phase before publication.
 * Returns the HARD failures (0 = publish). */
static uint32_t validate_table_phase(const GenBuf *g,const ExpCeDef *d,const ExpCeEdition *e,
    uint32_t phase,ExpandedClubKey groups[EXP_CE_MAX_GROUPS][EXP_CE_MAX_ENTRANTS],
    const uint32_t *size)
{
    const ExpCePhaseDef *ph=&d->phases[phase];
    ExpCevReport rep;
    uint32_t gi,hard=0u;
    char tag[80];
    if(ph->joint_rounds) {
        const CeJoint *j=joint_find(ph->joint_rounds);
        if(!j || size[0]!=j->size || size[1]!=j->size || g->n!=j->size*j->rounds)return 1u;
        const int seeded=j && j->seed && e->year==d->first_year;
        if(!grouped_run_ok(g,groups,size,2u,ph->cal.max_run,ph->cal.min_return_gap,
                         seeded?j->cutoff:INT32_MIN,seeded?ph->window.rest:0u)) {
            fprintf(stderr,"[ce-validate] joint programme violates home/away run or return gap\n");return 1u;
        }
        ExpCev_Init(&rep);
        ExpCev_Global(g->f,g->n,seeded?0u:ph->window.rest,&rep);
        if(rep.c[27].status!=EXP_CEV_PASS || rep.c[21].status!=EXP_CEV_PASS ||
           (!seeded && ph->window.rest && rep.c[28].status!=EXP_CEV_PASS))return 1u;
        snprintf(tag,sizeof tag,"competition=%lu edition=%ld phase=%u joint=1",
                 (unsigned long)d->id,(long)e->key.start_day,(unsigned)phase);
        return ExpCev_Log(&rep,tag);
    }
    for(gi=0u;gi<ph->groups;++gi) {
        uint32_t clubs[EXP_CE_MAX_ENTRANTS],j;
        ExpCevRoundRobin x;
        for(j=0u;j<size[gi];++j)clubs[j]=groups[gi][j].stable_club;
        memset(&x,0,sizeof x);
        if(ph->ntpl_rounds || ph->gspec) {   /* fixed template: slots checked at load, global checks only */
            ExpCev_Init(&rep);
            ExpCev_Global(g->f,g->n,0u,&rep);
            snprintf(tag,sizeof tag,"competition=%lu edition=%ld phase=%u group=%u template=1",
                     (unsigned long)d->id,(long)e->key.start_day,(unsigned)phase,(unsigned)gi+1u);
            hard+=ExpCev_Log(&rep,tag);
            continue;
        }
        x.clubs=clubs;x.nclubs=size[gi];x.cycles=ph->meetings;
        x.extra_rounds=ph->extras.rounds;x.min_return_gap=ph->cal.min_return_gap;
        x.max_run=ph->cal.max_run;
        x.mirror=(uint8_t)(ph->meetings<2u?0u:ph->cal.return_order==1u?2u:ph->extras.rounds?0u:1u);
        ExpCev_Init(&rep);
        ExpCev_RoundRobin(g->f,g->n,e->key,EXP_CE_STAGE(phase,gi+1u),&x,&rep);
        ExpCev_Global(g->f,g->n,(ph->cal.nprofile||ph->cal.research.weighted)?(ph->window.rest>1u?ph->window.rest:1u):0u,&rep);
        snprintf(tag,sizeof tag,"competition=%lu edition=%ld phase=%u group=%u",
                 (unsigned long)d->id,(long)e->key.start_day,(unsigned)phase,(unsigned)gi+1u);
        hard+=ExpCev_Log(&rep,tag);
    }
    return hard;
}
/* ------------------------------------------------------------------ */
/* phase entrants, pairings, generation                                 */
/* ------------------------------------------------------------------ */
/* Derived position index; active only inside a lifecycle pass. For a tracked
 * CAR registry the storage may be retained across ticks with unchanged row
 * revision. Generic registries (revision zero) retain the old per-pass lifetime.
 * No cached ledger state, no result authority. */
typedef struct CeEditionRow {
    ExpandedEditionKey edition;
    uint32_t pos;
} CeEditionRow;
static CeEditionRow *s_tick_rows;
static const ExpandedUniversalRegistry *s_tick_registry;
static uint32_t s_tick_count;
static uint64_t s_tick_revision;
static int s_tick_active;
static int ce_edition_cmp(ExpandedEditionKey a,ExpandedEditionKey b)
{
    if(a.competition.world!=b.competition.world)
        return a.competition.world<b.competition.world?-1:1;
    if(a.competition.stable_competition!=b.competition.stable_competition)
        return a.competition.stable_competition<b.competition.stable_competition?-1:1;
    if(a.start_day!=b.start_day)return a.start_day<b.start_day?-1:1;
    return a.sequence<b.sequence?-1:a.sequence>b.sequence?1:0;
}
static int ce_edition_row_cmp(const void *aa,const void *bb)
{
    const CeEditionRow *a=(const CeEditionRow *)aa,*b=(const CeEditionRow *)bb;
    const int c=ce_edition_cmp(a->edition,b->edition);
    if(c)return c;
    return a->pos<b->pos?-1:a->pos>b->pos?1:0;
}
static void tick_rows_clear(void)
{
    free(s_tick_rows);
    s_tick_rows=NULL;s_tick_registry=NULL;s_tick_count=0u;
    s_tick_revision=0u;s_tick_active=0;
}
/* Outside a pass, no caller may consult retained positions. */
static void tick_rows_suspend(void)
{
    s_tick_active=0;
    if(!s_tick_revision)tick_rows_clear();
}
static void tick_rows_build(const ExpandedUniversalRegistry *r)
{
    uint32_t i;
    if(r && r->position_revision && s_tick_rows && s_tick_registry==r &&
       s_tick_revision==r->position_revision && s_tick_count==r->fixture_count) {
        s_tick_active=1;return;
    }
    tick_rows_clear();
    if(!r || !r->fixtures || r->fixture_count<256u || s_ce.neds<8u)return;
#if SIZE_MAX < UINT64_MAX
    if((size_t)r->fixture_count>SIZE_MAX/sizeof *s_tick_rows)return;
#endif
    s_tick_rows=(CeEditionRow *)malloc((size_t)r->fixture_count*sizeof *s_tick_rows);
    if(!s_tick_rows)return;
    for(i=0u;i<r->fixture_count;++i) {
        s_tick_rows[i].edition=r->fixtures[i].key.edition;
        s_tick_rows[i].pos=i;
    }
    qsort(s_tick_rows,r->fixture_count,sizeof *s_tick_rows,ce_edition_row_cmp);
    s_tick_registry=r;s_tick_count=r->fixture_count;
    s_tick_revision=r->position_revision;s_tick_active=1;
}
/* Dedicated, retained edition->fixture-position index for the due guard.
 * Unlike tick_rows it is NOT cleared by internal tick_rows_clear calls; it
 * is rebuilt only when the registry structure revision/count changes. */
static CeEditionRow *s_due_rows;
static const ExpandedUniversalRegistry *s_due_reg;
static uint32_t s_due_count;
static uint64_t s_due_rev;
static void due_rows_clear(void)
{
    free(s_due_rows);s_due_rows=NULL;s_due_reg=NULL;s_due_count=0u;s_due_rev=0u;
}
static int due_rows_ensure(const ExpandedUniversalRegistry *r)
{
    uint32_t i;
    if(!r || !r->position_revision || !r->fixtures)return 0;
    if(s_due_rows && s_due_reg==r && s_due_count==r->fixture_count &&
       s_due_rev==r->position_revision)return 1;
    due_rows_clear();
    if(!r->fixture_count)return 0;
#if SIZE_MAX < UINT64_MAX
    if((size_t)r->fixture_count>SIZE_MAX/sizeof *s_due_rows)return 0;
#endif
    s_due_rows=(CeEditionRow *)malloc((size_t)r->fixture_count*sizeof *s_due_rows);
    if(!s_due_rows)return 0;
    for(i=0u;i<r->fixture_count;++i) {
        s_due_rows[i].edition=r->fixtures[i].key.edition;
        s_due_rows[i].pos=i;
    }
    qsort(s_due_rows,r->fixture_count,sizeof *s_due_rows,ce_edition_row_cmp);
    s_due_reg=r;s_due_count=r->fixture_count;s_due_rev=r->position_revision;
    return 1;
}
typedef struct CeEditionRange {
    uint32_t first,end;
    const CeEditionRow *rows;
} CeEditionRange;
static CeEditionRange edition_range(const ExpandedUniversalRegistry *r,ExpandedEditionKey ed)
{
    CeEditionRange out={0u,r->fixture_count,NULL};
    uint32_t lo=0u,hi=r->fixture_count;
    if(!s_tick_active || !s_tick_rows || s_tick_registry!=r ||
       s_tick_count!=r->fixture_count || s_tick_revision!=r->position_revision)return out;
    while(lo<hi) {
        const uint32_t mid=lo+(hi-lo)/2u;
        if(ce_edition_cmp(s_tick_rows[mid].edition,ed)<0)lo=mid+1u;else hi=mid;
    }
    out.first=lo;hi=s_tick_count;
    while(lo<hi) {
        const uint32_t mid=lo+(hi-lo)/2u;
        if(ce_edition_cmp(s_tick_rows[mid].edition,ed)<=0)lo=mid+1u;else hi=mid;
    }
    out.end=lo;out.rows=s_tick_rows;
    return out;
}
static uint32_t edition_row(CeEditionRange range,uint32_t i)
{
    return range.rows?range.rows[i].pos:i;
}
static int parse_club(const char *t,uint16_t world,ExpandedClubKey *k);
/* Ranking of a country (CBF "Convencao de Pontos"): a season gives points for the league place and for
 * the cup round reached; the ranking of season N adds the five seasons before it with weights 5,4,3,2,1.
 * Real points up to the base season come from the data, later seasons from the editions of the career. */
#define RANK_BASE_FIRST 2022u       /* first season of "hist" */
#define RANK_BASE_LAST 2026u        /* last season with real data (replaced club by club when played) */
typedef struct CeRankRaw {
    char name[24],uf[3];
    uint32_t club;
    uint16_t hist[4],league_base,cup_base;
} CeRankRaw;
static ExpCePublicRanking s_pubrank;
static CeRankRaw s_rankraw[EXP_CE_RANK_ROWS];
static uint32_t s_nraw,s_rank_gen=1u,s_cup_points[10];
static uint8_t s_rank_comp;
static char s_rank_title[40];
/* places of each state in the national cup and in the lowest division, by its position in the ranking of the
 * states; "state_competitions" are the championship and the qualifying cups of each state */
typedef struct CeStateComp {uint32_t comp;char uf[3];uint8_t cup;} CeStateComp;
static CeStateComp s_statecomp[48];
static uint32_t s_nstatecomp;
static uint8_t s_places[2][32];      /* [0 national cup, 1 lowest division][position-1] */
static struct {uint16_t year;uint32_t gen;uint32_t pts[EXP_CE_RANK_ROWS];} s_rankcache[2];
static void rank_dirty(void){++s_rank_gen;}
static void ranking_reset(void){s_nraw=0u;s_nstatecomp=0u;rank_dirty();}
int ExpCe_HasRanking(uint8_t country){return s_nraw && s_pubrank.country==country;}
const char *ExpCe_RankingButton(uint8_t country){return ExpCe_HasRanking(country)?s_pubrank.button:NULL;}
uint32_t ExpCe_RankingDefinition(uint8_t country){return ExpCe_HasRanking(country)?s_pubrank.def_id:0u;}
static int rank_row_of(uint32_t club)
{
    uint32_t i;
    if(club)for(i=0;i<s_nraw;++i)if(s_rankraw[i].club==club)return (int)i;
    return -1;
}
static uint32_t rank_league_points(uint32_t division,uint32_t place)
{
    static const uint16_t top[4]={800,400,200,100};
    const uint32_t pct=place==1u?100u:place==2u?80u:place==3u?75u:place==4u?70u:69u-((place<23u?place:23u)-5u);
    return division<4u?(uint32_t)top[division]*pct/100u:0u;
}
/* cup_points index of the club in k-th place of a closed cup: 0 champion, 1 runner-up, 2 semi-final ... */
static uint32_t rank_cup_stage(const ExpCeDef *d,uint32_t k)
{
    uint32_t acc=2u,back;
    if(k<2u)return k;
    for(back=1u;back<d->nphases;++back) {
        const uint32_t p=d->nphases-1u-back;
        const uint32_t size=d->phases[p].nties?d->phases[p].nties:(1u<<(back<8u?back:8u));
        if(k<acc+size)return back+1u<10u?back+1u:9u;
        acc+=size;
    }
    return 9u;
}
static int rank_competition(const ExpCeDef *d,uint32_t *division)
{
    if(!d)return 0;
    if(d->id==s_pubrank.def_id)return 2;
    if(d->origin==EXP_CE_ORIGIN_LEAGUE && d->country==s_pubrank.country && d->comp_id==s_rank_comp && d->division<4u) {
        *division=d->division;return 1;
    }
    return 0;
}
/* 1 if the edition changed something: closed -> final places; running (r given) -> places today. */
static int rank_apply(const ExpandedUniversalRegistry *r,const ExpCeEdition *e,uint32_t *league,uint32_t *cup)
{
    const ExpCeDef *d=def_find(e->def_id);
    uint32_t division=0u,k,i;
    const int kind=rank_competition(d,&division);
    int used=0;
    if(!kind || e->partial)return 0;
    if(e->state>=EXP_CE_ED_COMPLETED) {
        for(k=0;k<e->nfinal;++k) {
            const int row=rank_row_of(e->final_order[k]);
            if(row<0)continue;
            if(kind==1)league[row]=rank_league_points(division,k+1u);
            else cup[row]=s_cup_points[rank_cup_stage(d,k)];
            used=1;
        }
        return used;
    }
    if(!r || e->state<EXP_CE_ED_SCHEDULED)return 0;
    if(kind==2) {
        const CeEditionRange range=edition_range(r,e->key);
        for(i=range.first;i<range.end;++i) {
            const ExpandedUniversalFixture *f=&r->fixtures[edition_row(range,i)];
            uint32_t phase,back,side;
            if(!ExpandedEditionKey_Equal(f->key.edition,e->key))continue;
            phase=EXP_CE_STAGE_PHASE(f->key.stage);
            if(phase>=d->nphases)continue;
            back=d->nphases-phase;if(back>9u)back=9u;       /* in the final = runner-up so far */
            for(side=0u;side<2u;++side) {
                const int row=rank_row_of(side?f->away.stable_club:f->home.stable_club);
                if(row>=0 && s_cup_points[back]>cup[row]){cup[row]=s_cup_points[back];used=1;}
            }
        }
        return used;
    }
    if(d->nphases && d->phases[0].kind==EXP_CE_PHASE_TABLE) {
        ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
        const uint32_t groups=d->phases[0].groups?d->phases[0].groups:1u;
        uint32_t g,n;
        for(g=1u;g<=groups;++g) {
            if(!ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(0u,g),&d->phases[0].table,NULL,NULL,
                                   rows,EXP_CE_MAX_ENTRANTS,&n))continue;
            for(k=0;k<n;++k) {
                const int row=rows[k].played?rank_row_of(rows[k].club.stable_club):-1;
                if(row<0)continue;
                league[row]=rank_league_points(division,k*groups+g);
                used=1;
            }
        }
    }
    return used;
}
/* ranking of season `year`; returns 1 if the season before it took anything from the career */
static int rank_compute(const ExpandedUniversalRegistry *r,uint32_t year,uint32_t *out)
{
    uint32_t y,i,e;
    int from_career=0;
    memset(out,0,sizeof(uint32_t)*EXP_CE_RANK_ROWS);
    for(y=year-5u;y<year;++y) {
        const uint32_t weight=5u-(year-1u-y);
        uint32_t league[EXP_CE_RANK_ROWS],cup[EXP_CE_RANK_ROWS];
        if(y<RANK_BASE_FIRST)continue;
        if(y<RANK_BASE_LAST) {
            for(i=0;i<s_nraw;++i)out[i]+=weight*s_rankraw[i].hist[y-RANK_BASE_FIRST];
            continue;
        }
        for(i=0;i<s_nraw;++i) {
            league[i]=y==RANK_BASE_LAST?s_rankraw[i].league_base:0u;
            cup[i]=y==RANK_BASE_LAST?s_rankraw[i].cup_base:0u;
        }
        for(e=0;e<s_ce.neds;++e)
            if(s_ce.eds[e].year==y && rank_apply(r,&s_ce.eds[e],league,cup) && y+1u==year)from_career=1;
        for(i=0;i<s_nraw;++i)out[i]+=weight*(league[i]+cup[i]);
    }
    return from_career;
}
static const uint32_t *rank_published(uint16_t year)
{
    const uint32_t slot=year&1u;
    if(s_rankcache[slot].year!=year || s_rankcache[slot].gen!=s_rank_gen) {
        (void)rank_compute(NULL,year,s_rankcache[slot].pts);
        s_rankcache[slot].year=year;s_rankcache[slot].gen=s_rank_gen;
    }
    return s_rankcache[slot].pts;
}
uint32_t ExpCe_RankingPoints(uint16_t year,uint32_t club)
{
    const int row=rank_row_of(club);
    return row<0?0u:rank_published(year)[row];
}
/* rating used by the draws: the published ranking for the competition that carries it */
static uint32_t rating_of(const ExpCeDef *d,uint16_t year,uint32_t club)
{
    uint32_t j;
    if(s_nraw && d->id==s_pubrank.def_id)return ExpCe_RankingPoints(year,club);
    for(j=0;j<d->nrating;++j)if(d->rating[j].club==club)return d->rating[j].points;
    return 0u;
}
/* order[k] = federation of `d` (data index) that is k-th in the ranking of the states of `year` */
static void rank_federations(const ExpCeDef *d,uint16_t year,uint8_t *order)
{
    const uint32_t *pts=rank_published(year);
    uint32_t total[10],i,k,j;
    for(k=0;k<d->nfed;++k) {
        total[k]=0u;order[k]=(uint8_t)k;
        for(i=0;i<s_nraw;++i)if(!strcmp(s_rankraw[i].uf,d->fed_uf[k]))total[k]+=pts[i];
    }
    for(i=1u;i<d->nfed;++i) {
        const uint8_t x=order[i];
        for(j=i;j && total[order[j-1u]]<total[x];--j)order[j]=order[j-1u];
        order[j]=x;
    }
}
static const CeStateComp *state_comp(uint32_t competition)
{
    uint32_t i;
    for(i=0;i<s_nstatecomp;++i)if(s_statecomp[i].comp==competition)return &s_statecomp[i];
    return NULL;
}
/* Places left to the championship of a state in `year`: its quota minus the places its qualifying cups
 * already filled among `ents`. */
static uint32_t state_places_left(uint16_t year,const char *uf,int which,const ExpCeEntrant *ents,uint32_t n)
{
    const uint32_t *pts=rank_published(year);
    uint32_t total[32],i,k,mine=32u,place=0u,taken=0u,quota;
    for(k=0;k<s_pubrank.nstates;++k) {
        total[k]=0u;
        for(i=0;i<s_nraw;++i)if(!strcmp(s_rankraw[i].uf,s_pubrank.states[k].uf))total[k]+=pts[i];
        if(!strcmp(s_pubrank.states[k].uf,uf))mine=k;
    }
    if(mine==32u)return 0u;
    for(k=0;k<s_pubrank.nstates;++k)if(total[k]>total[mine] || (total[k]==total[mine] && k<mine))++place;
    quota=s_places[which][place];
    for(i=0;i<n;++i) {
        const CeStateComp *c=state_comp(ents[i].from_competition);
        if(c && c->cup && !strcmp(c->uf,uf))++taken;
    }
    return quota>taken?quota-taken:0u;
}
/* the season before `year` still has a league or the cup of the ranking to finish */
static int rank_season_open(uint16_t year)
{
    uint32_t i,division;
    for(i=0;i<s_ce.neds;++i) {
        const ExpCeEdition *e=&s_ce.eds[i];
        if(e->year+1u==year && !e->partial && !e->block && e->state<EXP_CE_ED_COMPLETED &&
           rank_competition(def_find(e->def_id),&division))return 1;
    }
    return 0;
}
static int rank_place(const uint32_t *pts,uint32_t row)
{
    uint32_t i,place=1u;
    for(i=0;i<s_nraw;++i)if(pts[i]>pts[row] || (pts[i]==pts[row] && i<row))++place;
    return (int)place;
}
const ExpCePublicRanking *ExpCe_Ranking(const ExpandedUniversalRegistry *r,uint8_t country)
{
    uint32_t now[EXP_CE_RANK_ROWS],before[EXP_CE_RANK_ROWS],i,j,division;
    uint32_t season=RANK_BASE_LAST,year,n=0u;
    int running=0,have_before=0;
    if(!ExpCe_HasRanking(country))return NULL;
    for(i=0;i<s_ce.neds;++i) {
        const ExpCeEdition *e=&s_ce.eds[i];
        if(e->year>season && e->state>=EXP_CE_ED_SCHEDULED && rank_competition(def_find(e->def_id),&division))
            season=e->year;
    }
    year=season+1u;
    /* nothing played yet in the latest season: keep the ranking published for it */
    if(!rank_compute(r,year,now) && season>RANK_BASE_LAST){year=season;(void)rank_compute(NULL,year,now);}
    for(i=0;i<s_ce.neds;++i) {
        const ExpCeEdition *e=&s_ce.eds[i];
        if(e->year+1u==year && e->state<EXP_CE_ED_COMPLETED && e->state>=EXP_CE_ED_SCHEDULED &&
           rank_competition(def_find(e->def_id),&division))running=1;
    }
    if(year>RANK_BASE_LAST+1u){(void)rank_compute(NULL,year-1u,before);have_before=1;}
    for(i=0;i<s_nraw;++i) {
        ExpCeRankRow row;
        if(!now[i])continue;
        memset(&row,0,sizeof row);
        memcpy(row.name,s_rankraw[i].name,sizeof row.name);
        memcpy(row.uf,s_rankraw[i].uf,sizeof row.uf);
        row.points=now[i];row.club=s_rankraw[i].club;
        if(have_before && before[i])row.move=(int16_t)(rank_place(before,i)-rank_place(now,i));
        for(j=n;j && s_pubrank.rows[j-1u].points<row.points;--j)s_pubrank.rows[j]=s_pubrank.rows[j-1u];
        s_pubrank.rows[j]=row;++n;
    }
    s_pubrank.n=n;s_pubrank.year=(uint16_t)year;s_pubrank.live=(uint8_t)running;
    snprintf(s_pubrank.title,sizeof s_pubrank.title,"%.24s %u%s",s_rank_title,(unsigned)year,running?" LIVE":"");
    return &s_pubrank;
}
static void load_public_ranking(const char *o,int ol,uint32_t def_id,uint8_t country,uint16_t world)
{
    const char *a=NULL;int al=0,off=0,k,kl,v,vl,t,i;
    double num=0;
    memset(&s_pubrank,0,sizeof s_pubrank);
    memset(s_places,0,sizeof s_places);
    s_nraw=0u;s_nstatecomp=0u;rank_dirty();
    s_pubrank.def_id=def_id;s_pubrank.country=country;
    if(mjson_get_string(o,ol,"$.button",s_pubrank.button,sizeof s_pubrank.button)<=0 ||
       mjson_get_string(o,ol,"$.title",s_rank_title,sizeof s_rank_title)<=0 ||
       mjson_get_number(o,ol,"$.comp_id",&num)<=0)return;
    s_rank_comp=(uint8_t)num;
    for(i=0;i<10;++i) {
        char path[24];
        snprintf(path,sizeof path,"$.cup_points[%d]",i);
        if(mjson_get_number(o,ol,path,&num)<=0)return;
        s_cup_points[i]=(uint32_t)num;
    }
    if(mjson_find(o,ol,"$.states",&a,&al)==MJSON_TOK_ARRAY)
        while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0 && s_pubrank.nstates<32u) {
            if(mjson_get_string(a+v,vl,"$[0]",s_pubrank.states[s_pubrank.nstates].uf,3)<=0 ||
               mjson_get_string(a+v,vl,"$[1]",s_pubrank.states[s_pubrank.nstates].name,24)<=0)continue;
            ++s_pubrank.nstates;
        }
    off=0;
    if(mjson_find(o,ol,"$.state_competitions",&a,&al)==MJSON_TOK_ARRAY)
        while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0 && s_nstatecomp<48u) {
            CeStateComp *x=&s_statecomp[s_nstatecomp];
            double cup=0;
            if(mjson_get_number(a+v,vl,"$[0]",&num)<=0 || mjson_get_string(a+v,vl,"$[1]",x->uf,3)<=0 ||
               mjson_get_number(a+v,vl,"$[2]",&cup)<=0)continue;
            x->comp=(uint32_t)num;x->cup=(uint8_t)(cup!=0);
            ++s_nstatecomp;
        }
    for(i=0;i<2;++i) {          /* [[last position, places], ..] */
        uint32_t from=0u;
        off=0;
        if(mjson_find(o,ol,i?"$.division_places":"$.cup_places",&a,&al)!=MJSON_TOK_ARRAY)continue;
        while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0) {
            double to=0;
            if(mjson_get_number(a+v,vl,"$[0]",&to)<=0 || mjson_get_number(a+v,vl,"$[1]",&num)<=0)break;
            while(from<(uint32_t)to && from<32u)s_places[i][from++]=(uint8_t)num;
        }
    }
    off=0;
    if(mjson_find(o,ol,"$.rows",&a,&al)!=MJSON_TOK_ARRAY)return;
    /* [name, state, club or "", 2022, 2023, 2024, 2025, league 2026, cup 2026] */
    while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0 && s_nraw<EXP_CE_RANK_ROWS) {
        CeRankRaw *x=&s_rankraw[s_nraw];
        char key[24];ExpandedClubKey ck;
        uint32_t val[6];
        memset(x,0,sizeof *x);
        if(mjson_get_string(a+v,vl,"$[0]",x->name,sizeof x->name)<=0 ||
           mjson_get_string(a+v,vl,"$[1]",x->uf,sizeof x->uf)<=0)continue;
        if(mjson_get_string(a+v,vl,"$[2]",key,sizeof key)>0 && parse_club(key,world,&ck))x->club=ck.stable_club;
        for(i=0;i<6;++i) {
            char path[8];
            snprintf(path,sizeof path,"$[%d]",i+3);
            if(mjson_get_number(a+v,vl,path,&num)<=0 || num<0)break;
            val[i]=(uint32_t)num;
        }
        if(i<6)continue;
        for(i=0;i<4;++i)x->hist[i]=(uint16_t)val[i];
        x->league_base=(uint16_t)val[4];x->cup_base=(uint16_t)val[5];
        ++s_nraw;
    }
}

static int32_t stage_last_day(const ExpandedUniversalRegistry *r,
                              ExpandedEditionKey ed,uint32_t phase)
{
    uint32_t i;
    const CeEditionRange range=edition_range(r,ed);
    int32_t last=INT32_MIN;
    for(i=range.first;i<range.end;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[edition_row(range,i)];
        if(ExpandedEditionKey_Equal(f->key.edition,ed) &&
           EXP_CE_STAGE_PHASE(f->key.stage)==phase && f->day_index>last)
            last=f->day_index;
    }
    return last;
}
static uint32_t ko_ties(const ExpandedUniversalRegistry *r,
                        ExpandedEditionKey ed,uint32_t phase)
{
    uint32_t i,ties=0u;
    const CeEditionRange range=edition_range(r,ed);
    const uint32_t stage=EXP_CE_STAGE(phase,EXP_CE_KO_GROUP);
    for(i=range.first;i<range.end;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[edition_row(range,i)];
        if(ExpandedEditionKey_Equal(f->key.edition,ed) &&
           f->key.stage==stage && f->key.tie>ties)ties=f->key.tie;
    }
    return ties;
}
static int phase_generated(const ExpandedUniversalRegistry *r,
                           ExpandedEditionKey ed,uint32_t phase)
{
    return stage_last_day(r,ed,phase)!=INT32_MIN;
}
static int entrant_has(const ExpCeEntrant *a,uint32_t n,ExpandedClubKey k)
{
    uint32_t i;
    for(i=0;i<n;++i)if(ExpandedClubKey_Equal(a[i].club,k))return 1;
    return 0;
}
static int src_phase_entrants(const ExpandedUniversalRegistry *r,const ExpCeDef *d,
                              const ExpCeEdition *e,const ExpCeHost *host,uint32_t phase,
                              ExpCeEntrant *out,uint32_t *n);
static int alt_has_tie(const ExpCePhaseDef *ph,const ExpCeEdition *e,ExpandedClubKey a,ExpandedClubKey b)
{
    uint32_t i,q;
    if(!ph->alt_on || (ph->alt_year && ph->alt_year!=e->year))return 0;
    for(i=0;i<ph->alt_nclubs;++i)
        if(ph->alt_clubs[i]==a.stable_club || ph->alt_clubs[i]==b.stable_club)return 1;
    if(ph->alt_of)
        for(q=0;q<s_ce.neds;++q) {
            const ExpCeEdition *m=&s_ce.eds[q];
            if(m->def_id!=ph->alt_of || m->year!=e->year)continue;
            for(i=ph->alt_from;i && i<=ph->alt_to && i<=m->nentrants;++i)
                if(m->entrants[i-1u].club.stable_club==a.stable_club ||
                   m->entrants[i-1u].club.stable_club==b.stable_club)return 1;
        }
    return 0;
}
/* the second date in the edition's year, on the same weekday as in the 2027 calendar it comes from */
static int alt_day(uint16_t year,uint16_t md,int32_t *out)
{
    int32_t ref=0,day=0,delta;
    if(!ExpandedWorld_DateToIndex((ExpandedWorldDate){2027u,(uint8_t)(md/100u),(uint8_t)(md%100u)},&ref) ||
       !ExpandedWorld_DateToIndex((ExpandedWorldDate){year,(uint8_t)(md/100u),(uint8_t)(md%100u)},&day))return 0;
    delta=((ref-day)%7+7)%7;
    *out=day+(delta>3?delta-7:delta);
    return 1;
}
static int promo_excl_now(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e,uint32_t club);
/* "dead_gap": a one-tie relegation play-off is not played when the two clubs are separated by more than that many
 * first-phase points: the better placed one stays up. 1 = not played (*w stays up, *l goes down). */
static int ko_dead_gap(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e,
                       const ExpCeHost *host,uint32_t phase,ExpandedClubKey *w,ExpandedClubKey *l)
{
    const ExpCePhaseDef *ph=&d->phases[phase];
    ExpCeEntrant ent[EXP_CE_MAX_ENTRANTS];
    uint32_t n=0u,i,j,played=0u,points[2]={0u,0u},better;
    CeEditionRange range;
    if(ph->dead_gap==EXP_CE_DEAD_IF_FINALIST_EXCLUDED) {   /* vacancy only when a finalist is a reserve side */
        const ExpCePhaseDef *fin=NULL;uint32_t fp,fi;
        if(w)memset(w,0,sizeof *w);
        if(l)memset(l,0,sizeof *l);
        if(!d->promo_excl_n || !r)return 1;   /* nothing to decide: phase not played */
        for(fp=0u;fp<d->nphases;++fp)if(d->phases[fp].title){fin=&d->phases[fp];break;}
        if(!fin)return 1;
        {
            ExpCeEntrant fe[EXP_CE_MAX_ENTRANTS];uint32_t fn=0u;
            if(!src_phase_entrants(r,d,e,host,fp,fe,&fn) || fn!=2u)return 0;
            for(fi=0u;fi<2u;++fi)if(promo_excl_now(r,d,e,fe[fi].club.stable_club))return 0;
        }
        (void)fin;
        return 1;
    }
    /* "only_if_level" compares the points of the table the two clubs come from; "dead_gap" those of the first phase */
    const uint32_t base=(ph->dead_gap==EXP_CE_DEAD_ONLY_IF_LEVEL && ph->src_tphase)?ph->src_tphase-1u:0u;
    const int legs_mode=ph->dead_gap==EXP_CE_DEAD_ONLY_IF_LEGS_LEVEL;   /* only the two legs of the phase before count */
    if(ph->dead_gap==EXP_CE_DEAD_ONLY_IF_CUT_TIE) {     /* not played when no two clubs are level across the cut line */
        ExpandedClubKey ca,cb;
        if(ph->kind!=EXP_CE_PHASE_KNOCKOUT || !r || ph->tsrc[0][0][0]!=15u ||
           cut_tie_pair(r,host,d,e,ph->tsrc[0][0][1],&ca,&cb)!=0)return 0;
        if(w)memset(w,0,sizeof *w);
        if(l)memset(l,0,sizeof *l);
        return 1;
    }
    const uint32_t legs_ph=legs_mode?(ph->legs_phase?(uint32_t)ph->legs_phase:phase-1u):0u;     /* the two-leg phase whose points decide */
    if(legs_mode && phase && (uint32_t)e->phase>=legs_ph && r && !phase_generated(r,e->key,legs_ph)) {
        if(w)memset(w,0,sizeof *w);     /* the phase before was not played: nothing to decide */
        if(l)memset(l,0,sizeof *l);
        return 1;
    }
    if(!ph->dead_gap || ph->kind!=EXP_CE_PHASE_KNOCKOUT || ph->pairing!=EXP_CE_PAIR_SOURCES || ph->nties!=1u ||
       (d->phases[0].kind!=EXP_CE_PHASE_TABLE && !legs_mode) || !phase || !r || !r->fixtures || r->fixture_count!=r->ledger.count)return 0;
    if(!src_phase_entrants(r,d,e,host,phase,ent,&n) || n!=2u)return 0;
    /* first-phase points of the two clubs (3 a win, 1 a draw), straight from the ledger */
    range=edition_range(r,e->key);
    for(i=range.first;i<range.end;++i) {
        const uint32_t pos=edition_row(range,i);
        const ExpandedUniversalFixture *f=&r->fixtures[pos];
        const ExpandedFixtureLedgerEntry *x=&r->ledger.entries[pos];
        const uint32_t fp=EXP_CE_STAGE_PHASE(f->key.stage);
        if(!ExpandedEditionKey_Equal(f->key.edition,e->key) ||
           (legs_mode?fp!=legs_ph:(fp!=base && !(ph->match.rank_tiebreak==5u && fp+1u==phase))) ||  /* 5: second leg, the first one counts too */
           x->state!=EXP_FIXTURE_PLAYED)continue;
        for(j=0;j<2u;++j) {
            const int home=ExpandedClubKey_Equal(f->home,ent[j].club);
            if(!home && !ExpandedClubKey_Equal(f->away,ent[j].club))continue;
            if(x->score.home==x->score.away)points[j]+=1u;
            else if(home==(x->score.home>x->score.away))points[j]+=3u;
            ++played;
        }
    }
    if(!played)return 0;
    better=points[1]>points[0]?1u:0u;
    if(points[better]-points[better^1u]<=((ph->dead_gap==EXP_CE_DEAD_ONLY_IF_LEVEL || legs_mode)?0u:ph->dead_gap))return 0;
    if(w)*w=ent[better].club;
    if(l)*l=ent[better^1u].club;
    return 1;
}
/* A KO phase flagged "skip_same_club" with one tie whose two sides resolve to the SAME club (same stable id AND kind)
 * is a walkover: no fixture exists, that club passes. 1 = walkover (club in *c), 0 = not (also while the sources are
 * undecided). The two sides must name different sources, so a duplicated source cannot masquerade as a walkover. */
static int ko_walkover(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e,
                       const ExpCeHost *host,uint32_t phase,ExpandedClubKey *c)
{
    const ExpCePhaseDef *ph=&d->phases[phase];
    ExpCeEntrant ent[EXP_CE_MAX_ENTRANTS];
    uint32_t n=0u;
    if(ph->dead_gap)return ko_dead_gap(r,d,e,host,phase,c,NULL);
    if(!ph->skip_same_club || ph->kind!=EXP_CE_PHASE_KNOCKOUT || ph->pairing!=EXP_CE_PAIR_SOURCES || ph->nties!=1u ||
       !memcmp(ph->tsrc[0][0],ph->tsrc[0][1],sizeof ph->tsrc[0][0]))return 0;
    if(!src_phase_entrants(r,d,e,host,phase,ent,&n) || n!=2u)return 0;
    if(!ExpandedClubKey_Equal(ent[0].club,ent[1].club))return 0;
    if(c)*c=ent[0].club;
    return 1;
}
/* 1 complete+decided, 0 pending, -1 unresolved/invalid tie. */
static int phase_complete(const ExpandedUniversalRegistry *r,const ExpCeDef *d,
                          const ExpCeEdition *e,uint32_t phase)
{
    const ExpCePhaseDef *ph=&d->phases[phase];
    uint32_t g,t,n=0u;
    /* Same StageComplete predicate for all legal TABLE groups in one pass.
     * No derived cache: observes every current ledger state immediately,
     * including newly inserted, held/released, restored and pruned fixtures. */
    if(ph->kind==EXP_CE_PHASE_TABLE && ph->groups>0u && ph->groups<EXP_CE_KO_GROUP) {
        uint8_t present[EXP_CE_KO_GROUP]={0};
        uint32_t i,seen=0u,counts[3]={0};
        const CeJoint *joint=joint_find(ph->joint_rounds);
        CeEditionRange range;
        if(!r || !r->fixtures || r->fixture_count!=r->ledger.count)return 0;
        range=edition_range(r,e->key);
        for(i=range.first;i<range.end;++i) {
            const uint32_t pos=edition_row(range,i);
            const ExpandedUniversalFixture *f=&r->fixtures[pos];
            if(!ExpandedEditionKey_Equal(f->key.edition,e->key) ||
               EXP_CE_STAGE_PHASE(f->key.stage)!=phase)continue;
            g=EXP_CE_STAGE_GROUP(f->key.stage);
            if(joint) {
                uint32_t which=g==EXP_CE_CROSS_GROUP?2u:g==1u?0u:g==2u?1u:3u;
                if(which>2u || r->ledger.entries[pos].state!=EXP_FIXTURE_PLAYED ||
                   !ExpandedFixtureKey_Equal(f->key,r->ledger.entries[pos].key))return 0;
                ++counts[which];
            }
            if((ph->ncross || ph->cross_tpl) && g==EXP_CE_CROSS_GROUP) {
                if(r->ledger.entries[pos].state!=EXP_FIXTURE_PLAYED)return 0;
                ++counts[2];
            }
            if(!g || g>ph->groups)continue;
            if(r->ledger.entries[pos].state!=EXP_FIXTURE_PLAYED)return 0;
            if(!present[g]){present[g]=1u;++seen;}
        }
        if(joint) {
            const uint32_t intra=joint->size*(joint->size-1u)/2u*joint->meetings;
            return seen==2u && counts[0]==intra && counts[1]==intra &&
                   counts[2]==joint->size*joint->cross;
        }
        if(!phase) {
            if(!ord_edition_valid(s_ord,s_nord,d->id,e->year,r,e->key))return 0;
        }
        if(ph->cross_tpl)return counts[2]==(uint32_t)ph->ntpl_rounds*ph->ntpl_matches;
        return seen==ph->groups && (!ph->ncross || counts[2]==2u*ph->ncross);
    }
    if(ph->kind==EXP_CE_PHASE_KNOCKOUT && (ph->skip_same_club || ph->dead_gap) && !phase_generated(r,e->key,phase) &&
       ko_walkover(r,d,e,NULL,phase,NULL))return 1;
    if(!phase_generated(r,e->key,phase))return 0;
    if(ph->kind==EXP_CE_PHASE_TABLE) {
        for(g=1u;g<=ph->groups;++g)
            if(!ExpCeTable_StageComplete(r,e->key,EXP_CE_STAGE(phase,g),&n))
                return 0;
        return 1;
    }
    n=ko_ties(r,e->key,phase);
    {   ExpCeMatchRules pm=phase_match_rules(d,ph,e->year);
        for(t=1u;t<=n;++t) {
            ExpandedClubKey w,l;
            const ExpCeTieResult res=ExpCeTie_Resolve(r,e->key,
                EXP_CE_STAGE(phase,EXP_CE_KO_GROUP),t,&pm,&w,&l);
            if(res==EXP_CE_TIE_PENDING)return 0;
            if(res!=EXP_CE_TIE_DECIDED)return -1;
        }
    }
    return n>0u;
}
static int phase_entrants(const ExpandedUniversalRegistry *r,
                          const ExpCeDef *d,const ExpCeEdition *e,
                          const ExpCeHost *host,uint32_t phase,
                          ExpCeEntrant *out,uint32_t *n);
/* qualifiers of phase p (to p+1), byes of p included */
static int cross_group_better(const ExpCeTableRow *x,uint64_t lot,const ExpCeTableRow *y,uint64_t ylot);
/* The qualifiers of a group phase with "qualify_best": winners, runners-up ... then the best of the next
 * rank, every rank ordered by its record. A level record falls back to the club key: no lot. */
static int best_qualifiers(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e,
                           const ExpCeHost *host,uint32_t phase,ExpCeEntrant *out,uint32_t *n)
{
    const ExpCePhaseDef *ph=&d->phases[phase];
    ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS],at[EXP_CE_MAX_GROUPS];
    uint8_t group[EXP_CE_MAX_GROUPS];
    uint32_t rank,g,i,used=0u,k=0u;
    *n=0u;
    if(ph->qualify_best>ph->groups)return 0;
    for(rank=1u;rank<=(uint32_t)ph->qualify+1u;++rank) {
        const uint32_t take=rank<=ph->qualify?ph->groups:ph->qualify_best;
        for(g=1u;g<=ph->groups;++g) {
            if(!ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(phase,g),&ph->table,host?host->name_cmp:NULL,
                   host?host->user:NULL,rows,EXP_CE_MAX_ENTRANTS,&used) || used<rank)return 0;
            for(i=g-1u;i && cross_group_better(&rows[rank-1u],rows[rank-1u].club.stable_club,
                                                &at[i-1u],at[i-1u].club.stable_club);--i) {
                at[i]=at[i-1u];group[i]=group[i-1u];
            }
            at[i]=rows[rank-1u];group[i]=(uint8_t)g;
        }
        for(i=0u;i<take;++i,++k) {
            if(k>=EXP_CE_MAX_ENTRANTS)return 0;
            out[k]=(ExpCeEntrant){at[i].club,EXP_CE_SRC_PHASE_RANK,(uint8_t)rank,group[i],(uint8_t)(k+1u),0u,
                e->key.competition.stable_competition,e->key.start_day};
        }
    }
    *n=k;
    return 1;
}
/* Every club of every group of a TABLE phase, ordered by record across the groups (points, goal difference, goals,
 * away goals; level = club key). Used by "qualify_overall" and by the tie source {"overall": k}. */
static int overall_rows(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e,
                        const ExpCeHost *host,uint32_t phase,ExpCeTableRow *all,uint8_t *grp,uint8_t *rk,uint32_t *na_out)
{
    const ExpCePhaseDef *ph=&d->phases[phase];
    ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
    uint32_t g,rank,used=0u,na=0u,i2;
    for(g=1u;g<=ph->groups;++g) {
        if(!ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(phase,g),&ph->table,
               host?host->name_cmp:NULL,host?host->user:NULL,rows,EXP_CE_MAX_ENTRANTS,&used))return 0;
        for(rank=1u;rank<=used;++rank) {
            if(na>=EXP_CE_MAX_ENTRANTS)return 0;
            for(i2=na;i2 && cross_group_better(&rows[rank-1u],rows[rank-1u].club.stable_club,
                                               &all[i2-1u],all[i2-1u].club.stable_club);--i2) {
                all[i2]=all[i2-1u];grp[i2]=grp[i2-1u];rk[i2]=rk[i2-1u];
            }
            all[i2]=rows[rank-1u];grp[i2]=(uint8_t)g;rk[i2]=(uint8_t)rank;++na;
        }
    }
    *na_out=na;
    return 1;
}
static int phase_qualifiers(const ExpandedUniversalRegistry *r,
                            const ExpCeDef *d,const ExpCeEdition *e,
                            const ExpCeHost *host,uint32_t phase,
                            ExpCeEntrant *out,uint32_t *n)
{
    const ExpCePhaseDef *ph=&d->phases[phase];
    uint32_t k=0u,g,t;
    *n=0u;
    if(ph->kind==EXP_CE_PHASE_TABLE) {
        ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
        uint32_t used=0u,rank;
        if(ph->qualify_overall) {
            ExpCeTableRow all[EXP_CE_MAX_ENTRANTS];
            uint8_t grp[EXP_CE_MAX_ENTRANTS],rk[EXP_CE_MAX_ENTRANTS];
            uint32_t na=0u,j2;
            if(!overall_rows(r,d,e,host,phase,all,grp,rk,&na) || ph->qualify_overall>na)return 0;
            for(j2=0u;j2<ph->qualify_overall;++j2,++k)
                out[k]=(ExpCeEntrant){all[j2].club,EXP_CE_SRC_PHASE_RANK,rk[j2],grp[j2],(uint8_t)(k+1u),0u,
                    e->key.competition.stable_competition,e->key.start_day};
            *n=k;
            return 1;
        }
        if(ph->qualify_best)return best_qualifiers(r,d,e,host,phase,out,n);
        /* rank-major order: all group winners first, then runners-up */
        for(rank=ph->qualify_from?ph->qualify_from:1u;rank<=ph->qualify;++rank)
            for(g=1u;g<=(ph->qualify_groups?ph->qualify_groups:ph->groups);++g) {
                if(!ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(phase,g),&ph->table,
                       host?host->name_cmp:NULL,host?host->user:NULL,
                       rows,EXP_CE_MAX_ENTRANTS,&used) || used<rank ||
                   k>=EXP_CE_MAX_ENTRANTS)return 0;
                out[k]=(ExpCeEntrant){rows[rank-1u].club,EXP_CE_SRC_PHASE_RANK,
                    (uint8_t)rank,(uint8_t)g,(uint8_t)(k+1u),0u,
                    e->key.competition.stable_competition,e->key.start_day};
                ++k;
            }
    } else {
        ExpCeEntrant prev[EXP_CE_MAX_ENTRANTS];
        uint32_t np=0u,ties=ko_ties(r,e->key,phase);
        ExpCeMatchRules pm=phase_match_rules(d,ph,e->year);
        for(t=1u;t<=ties;++t) {
            ExpandedClubKey w,l;
            if(ExpCeTie_Resolve(r,e->key,EXP_CE_STAGE(phase,EXP_CE_KO_GROUP),t,
                                &pm,&w,&l)!=EXP_CE_TIE_DECIDED ||
               k>=EXP_CE_MAX_ENTRANTS)return 0;
            out[k]=(ExpCeEntrant){w,EXP_CE_SRC_PHASE_WINNER,0u,0u,
                (uint8_t)(k+1u),0u,e->key.competition.stable_competition,
                e->key.start_day};
            ++k;
        }
        /* byes of this phase go on, before the winners (they are seeds) */
        if(ph->byes) {
            uint32_t b;
            if(!phase_entrants(r,d,e,host,phase,prev,&np) || np<ph->byes)
                return 0;
            if(k+ph->byes>EXP_CE_MAX_ENTRANTS)return 0;
            memmove(out+ph->byes,out,(size_t)k*sizeof *out);
            for(b=0;b<ph->byes;++b) {
                out[b]=prev[b];out[b].source=EXP_CE_SRC_BYE;
                out[b].seed=(uint8_t)(b+1u);out[b].join_phase=0u;
            }
            k+=ph->byes;
        }
    }
    *n=k;
    return 1;
}
/* Reconstruct original single-table seeding from the authoritative ledger.
 * No persisted random draw or extra writer; active editions retain all
 * earlier phase fixtures. Never seed from incomplete results. */
static int reseed_table(const ExpandedUniversalRegistry *r,const ExpCeDef *d,
                        const ExpCeEdition *e,const ExpCeHost *host,
                        ExpCeEntrant *out,uint32_t n)
{
    ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
    uint32_t nr=0u,i,j;
    if(d->phases[0].kind!=EXP_CE_PHASE_TABLE || d->phases[0].groups!=1u ||
       phase_complete(r,d,e,0u)!=1 ||
       !ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(0u,1u),&d->phases[0].table,
           host?host->name_cmp:NULL,host?host->user:NULL,
           rows,EXP_CE_MAX_ENTRANTS,&nr) || nr!=e->nentrants)return 0;
    for(i=0;i<n;++i) {
        for(j=0;j<nr;++j)
            if(ExpandedClubKey_Equal(out[i].club,rows[j].club))break;
        if(j==nr || j>=d->phases[0].qualify ||
           j+1u<(d->phases[0].qualify_from?d->phases[0].qualify_from:1u))return 0;
        out[i].seed=(uint8_t)(j+1u);
        for(j=0;j<i;++j)if(out[j].seed==out[i].seed)return 0;
    }
    for(i=1u;i<n;++i) {
        const ExpCeEntrant x=out[i];
        j=i;
        while(j && out[j-1u].seed>x.seed){out[j]=out[j-1u];--j;}
        out[j]=x;
    }
    return 1;
}
/* ---- v00.13.355 interim ranking across groups (art. 19, generic) ---- */
enum { EXP_CE_XC_GROUP_POSITION=1, EXP_CE_XC_POINTS, EXP_CE_XC_GOAL_DIFF, EXP_CE_XC_GOALS_FOR,
       EXP_CE_XC_AWAY_GOALS_FOR, EXP_CE_XC_WINS, EXP_CE_XC_AWAY_WINS, EXP_CE_XC_DISCIPLINE,
       EXP_CE_XC_ACCESS_LIST, EXP_CE_XC_INTERIM_RANK,
       /* v00.13.360 unequal schedules (UCL 2026/27 art. 18 type) */
       EXP_CE_XC_OPP_POINTS, EXP_CE_XC_OPP_GOAL_DIFF, EXP_CE_XC_OPP_GOALS_FOR, EXP_CE_XC_FIFA_RANK };
typedef struct XRow { ExpandedClubKey club; uint32_t pos, gsize, group;
    int64_t pts,gd,gf,agf,w,aw,disc; int disc_known; uint32_t access,irank;
    int64_t opp_pts,opp_gd,opp_gf; uint32_t fifa; } XRow;
static uint32_t ce_access_rank(void *u,ExpandedEditionKey k,ExpandedClubKey c);
/* stats of club over the group stage, optionally without games v `skip` */
static void xrow_stats(const ExpandedUniversalRegistry *r,const ExpCeTableRules *t,
                       ExpandedEditionKey ed,uint32_t stage,XRow *x,const ExpandedClubKey *skip)
{
    uint32_t i;
    x->pts=x->gd=x->gf=x->agf=x->w=x->aw=x->disc=0;x->disc_known=1;
    for(i=0;i<r->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        const ExpandedFixtureLedgerEntry *l=&r->ledger.entries[i];
        int home;
        uint32_t gs,gc,dh=0,da=0;
        if(!ExpandedEditionKey_Equal(f->key.edition,ed) || f->key.stage!=stage ||
           l->state!=EXP_FIXTURE_PLAYED)continue;
        if(ExpandedClubKey_Equal(f->home,x->club))home=1;
        else if(ExpandedClubKey_Equal(f->away,x->club))home=0;
        else continue;
        if(skip && (ExpandedClubKey_Equal(home?f->away:f->home,*skip)))continue;
        gs=home?l->score.home:l->score.away;gc=home?l->score.away:l->score.home;
        x->gf+=gs;x->gd+=(int64_t)gs-(int64_t)gc;
        if(!home)x->agf+=gs;
        if(gs>gc){x->pts+=t->win;++x->w;if(!home)++x->aw;}
        else if(gs==gc)x->pts+=t->draw;else x->pts+=t->loss;
        if(ExpCeDisc_Get(f->event_id,&dh,&da))x->disc+=home?dh:da;else x->disc_known=0;
    }
}
static const uint8_t *s_xc;static uint8_t s_nxc;
static int xrow_cmp(const void *pa,const void *pb)
{
    const XRow *a=(const XRow *)pa,*b=(const XRow *)pb;
    uint8_t i;
    for(i=0;i<s_nxc;++i) {
        int64_t x=0,y=0;
        switch(s_xc[i]) {
        case EXP_CE_XC_GROUP_POSITION:x=-(int64_t)a->pos;y=-(int64_t)b->pos;break;
        case EXP_CE_XC_POINTS:x=a->pts;y=b->pts;break;
        case EXP_CE_XC_GOAL_DIFF:x=a->gd;y=b->gd;break;
        case EXP_CE_XC_GOALS_FOR:x=a->gf;y=b->gf;break;
        case EXP_CE_XC_AWAY_GOALS_FOR:x=a->agf;y=b->agf;break;
        case EXP_CE_XC_WINS:x=a->w;y=b->w;break;
        case EXP_CE_XC_AWAY_WINS:x=a->aw;y=b->aw;break;
        case EXP_CE_XC_DISCIPLINE:   /* only when both are known: never guessed */
            if(a->disc_known && b->disc_known){x=-a->disc;y=-b->disc;}
            break;
        case EXP_CE_XC_INTERIM_RANK:
            x=a->irank?-(int64_t)a->irank:INT64_MIN/2;y=b->irank?-(int64_t)b->irank:INT64_MIN/2;break;
        case EXP_CE_XC_ACCESS_LIST:
            x=a->access?-(int64_t)a->access:INT64_MIN/2;y=b->access?-(int64_t)b->access:INT64_MIN/2;break;
        case EXP_CE_XC_OPP_POINTS:x=a->opp_pts;y=b->opp_pts;break;
        case EXP_CE_XC_OPP_GOAL_DIFF:x=a->opp_gd;y=b->opp_gd;break;
        case EXP_CE_XC_OPP_GOALS_FOR:x=a->opp_gf;y=b->opp_gf;break;
        case EXP_CE_XC_FIFA_RANK:
            x=a->fifa?-(int64_t)a->fifa:INT64_MIN/2;y=b->fifa?-(int64_t)b->fifa:INT64_MIN/2;break;
        default:break;
        }
        if(x!=y)return x>y?-1:1;
    }
    return 0;
}
/* "after_round": every club of every group of the interim phase has played at least `interim_round` matches. */
static int interim_round_reached(const ExpandedUniversalRegistry *r,const ExpCeDef *d,
                                 const ExpCeEdition *e,const ExpCeHost *host)
{
    const uint32_t p=d->interim_phase;
    const ExpCePhaseDef *ph;
    uint32_t g,i;
    if(!d->interim_round || p>=d->nphases)return 0;
    ph=&d->phases[p];
    if(ph->kind!=EXP_CE_PHASE_TABLE || !ph->groups)return 0;
    for(g=1u;g<=ph->groups;++g) {
        ExpCeTableRow tr[EXP_CE_MAX_ENTRANTS];
        uint32_t used=0u;
        if(!ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(p,g),&ph->table,host?host->name_cmp:NULL,host?host->user:NULL,
                               tr,EXP_CE_MAX_ENTRANTS,&used) || !used)return 0;
        for(i=0u;i<used;++i)if(tr[i].played<d->interim_round)return 0;
    }
    return 1;
}
/* Interim ranking of edition e (all tiers, in order). 1 ok (out[0..*n)). */
static int interim_ranking(const ExpandedUniversalRegistry *r,const ExpCeDef *d,
                           const ExpCeEdition *e,const ExpCeHost *host,
                           ExpandedClubKey *out,uint32_t *n)
{
    const uint32_t p=d->interim_phase;
    const ExpCePhaseDef *ph;
    uint32_t tier,g0=1u,k=0u;
    *n=0u;
    if(e->ninterim) {   /* v00.13.357 immutable snapshot wins */
        for(k=0;k<e->ninterim;++k)
            out[k]=(ExpandedClubKey){e->key.competition.world,e->interim_order[k],e->participant_kind};
        *n=e->ninterim;
        return 1;
    }
    if(!d->ninterim_tiers || p>=d->nphases)return 0;
    ph=&d->phases[p];
    if(ph->kind!=EXP_CE_PHASE_TABLE ||
       (d->interim_round?(!interim_round_reached(r,d,e,host) && phase_complete(r,d,e,p)!=1):phase_complete(r,d,e,p)!=1))return 0;
    for(tier=0;tier<d->ninterim_tiers;++tier) {
        XRow rows[EXP_CE_MAX_ENTRANTS];
        uint32_t nr=0u,g,maxsize=0u,minsize=255u,i;
        for(g=g0;g<g0+d->interim_tiers[tier];++g) {
            ExpCeTableRow tr[EXP_CE_MAX_ENTRANTS];
            uint32_t used=0u;
            if(g>ph->groups || !ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(p,g),&ph->table,
                   host?host->name_cmp:NULL,host?host->user:NULL,tr,EXP_CE_MAX_ENTRANTS,&used))return 0;
            if(used>maxsize)maxsize=used;
            if(used<minsize)minsize=used;
            for(i=0;i<used && nr<EXP_CE_MAX_ENTRANTS;++i) {
                memset(&rows[nr],0,sizeof rows[nr]);
                rows[nr].club=tr[i].club;rows[nr].pos=i+1u;rows[nr].gsize=used;rows[nr].group=g;
                rows[nr].access=ce_access_rank(NULL,e->key,tr[i].club);
                rows[nr].opp_pts=tr[i].opp_points;rows[nr].opp_gd=tr[i].opp_goal_diff;
                rows[nr].opp_gf=tr[i].opp_goals_for;rows[nr].fifa=ce_fifa_rank(NULL,e->key,tr[i].club);
                ++nr;
            }
        }
        for(i=0;i<nr;++i) {
            /* unequal sizes: positions above the last of a larger group compare
             * without the games against that group's last-placed team */
            const ExpandedClubKey *skip=NULL;
            ExpandedClubKey last;
            if(d->interim_exclude_last && maxsize!=minsize && rows[i].gsize==maxsize && rows[i].pos<maxsize) {
                uint32_t j;
                for(j=0;j<nr;++j)
                    if(rows[j].group==rows[i].group && rows[j].pos==maxsize){last=rows[j].club;skip=&last;}
            }
            xrow_stats(r,&ph->table,e->key,EXP_CE_STAGE(p,rows[i].group),&rows[i],skip);
        }
        s_xc=d->interim_cross;s_nxc=d->ninterim_cross;
        qsort(rows,nr,sizeof rows[0],xrow_cmp);
        for(i=0;i<nr;++i){if(k>=EXP_CE_MAX_ENTRANTS)return 0;out[k++]=rows[i].club;}
        g0+=d->interim_tiers[tier];
    }
    *n=k;
    return 1;
}
int ExpCe_InterimRanking(const ExpandedUniversalRegistry *r,const ExpCeHost *host,
                         ExpandedEditionKey edition,
                         ExpandedClubKey *out,uint32_t cap,uint32_t *n)
{
    const ExpCeEdition *e=ed_find(edition);
    const ExpCeDef *d=e?def_find(e->def_id):NULL;
    ExpandedClubKey tmp[EXP_CE_MAX_ENTRANTS];
    uint32_t m=0u;
    if(n)*n=0u;
    if(!r || !d || !out || !n || !interim_ranking(r,d,e,host,tmp,&m) || m>cap)return 0;
    memcpy(out,tmp,(size_t)m*sizeof *tmp);*n=m;
    return 1;
}
typedef struct KoPair { ExpCeEntrant hi,lo; } KoPair;
static const ExpCeEdition *ed_latest_before(uint32_t comp,int32_t before);
/* ---- v00.13.357 qualification allocation (data: definition "allocation") ----
 * After the group phase (interim snapshot of THIS edition):
 *   direct    = interim ranks [direct_from..direct_to]
 *   reserved  = up to `reserved_max` of `reserved` teams not direct, best interim rank
 *   pool      = ordered steps (interim ranks of this edition, or interim ranks of
 *               another competition's snapshot, each with an optional max),
 *               skipping teams already direct/reserved/in the pool, until the
 *               size for the number of reserved places used is reached
 *   variant   = number of reserved places used (selects the play-off phases)
 *   format    = two-leg ties (top half v bottom half) or paths of four
 *               (pots P1..P4: P1 v P4, P2 v P3; separated teams in distinct
 *               paths, "if possible" teams separated only when feasible) */
#define EXP_CE_ALLOC_MAX 4u
typedef struct ExpCeAllocSpec {
    uint8_t direct_from,direct_to;
    uint8_t nreserved,reserved_max;
    uint32_t reserved[8];
    uint8_t nsteps;
    uint32_t step_comp[8];              /* 0 = this edition's interim */
    uint8_t step_n[8],step_max[8];
    uint8_t step_rank[8][64];
    uint8_t size_by_reserved[4];
    uint8_t two_leg_variants;           /* bit mask: two-leg ties */
    uint8_t nsep,nsoft;
    uint32_t sep[8],soft[8];
    uint8_t po_ties_phase,po_paths_phase;  /* 0-based: two-leg phase, path finals phase */
    /* v00.13.360 automatic qualifiers of one edition (hosts: they play the
     * qualifying groups, rank normally, and are skipped at slot assignment);
     * direct_total > 0: direct places = direct_total minus the automatic ones,
     * taken in interim order skipping them */
    uint8_t nauto,direct_total;
    uint32_t auto_team[8];
    uint16_t auto_year[8];
} ExpCeAllocSpec;
static ExpCeAllocSpec s_alloc[EXP_CE_ALLOC_MAX];
static uint32_t s_nalloc;
static void ExpCe_AllocReset(void){s_nalloc=0u;}
typedef struct AllocResult {
    uint32_t ndirect,nres,npool,nauto;
    ExpandedClubKey direct[64],res[8],pool[64],autoq[8];   /* pool in pot order */
    uint16_t pool_seed[64];
} AllocResult;
static int alloc_has(const ExpandedClubKey *a,uint32_t n,uint32_t s)
{uint32_t i;for(i=0;i<n;++i)if(a[i].stable_club==s)return 1;return 0;}
static int alloc_compute(const ExpCeDef *d,const ExpCeEdition *e,AllocResult *A)
{
    const ExpCeAllocSpec *s;
    uint32_t i,st,want,k;
    memset(A,0,sizeof *A);
    if(!d->alloc || d->alloc>s_nalloc || !e->ninterim)return 0;
    s=&s_alloc[d->alloc-1u];
    for(i=0;i<s->nauto;++i)   /* automatic qualifiers of this edition (entrants only) */
        if(s->auto_year[i]==e->year) {
            const ExpandedClubKey ck={e->key.competition.world,s->auto_team[i],e->participant_kind};
            if(entrant_has(e->entrants,e->nentrants,ck) && A->nauto<8u)A->autoq[A->nauto++]=ck;
        }
    if(s->direct_total) {
        for(i=0;i<e->ninterim && A->ndirect+A->nauto<s->direct_total;++i)
            if(!alloc_has(A->autoq,A->nauto,e->interim_order[i]))
                A->direct[A->ndirect++]=(ExpandedClubKey){e->key.competition.world,e->interim_order[i],e->participant_kind};
    } else
    for(i=s->direct_from;i<=s->direct_to && i<=e->ninterim;++i)
        A->direct[A->ndirect++]=(ExpandedClubKey){e->key.competition.world,e->interim_order[i-1u],e->participant_kind};
    for(i=0;i<e->ninterim && A->nres<s->reserved_max;++i) {
        const uint32_t c=e->interim_order[i];
        uint32_t j;int isres=0;
        for(j=0;j<s->nreserved;++j)if(s->reserved[j]==c)isres=1;
        if(isres && !alloc_has(A->direct,A->ndirect,c))
            A->res[A->nres++]=(ExpandedClubKey){e->key.competition.world,c,e->participant_kind};
    }
    if(A->nres>3u)return 0;
    want=s->size_by_reserved[A->nres];
    for(st=0;st<s->nsteps && A->npool<want;++st) {
        const ExpCeEdition *src=s->step_comp[st]?ed_latest_before(s->step_comp[st],e->key.start_day):e;
        uint32_t taken=0u;
        if(!src || !src->ninterim)return 0;
        for(k=0;k<s->step_n[st] && A->npool<want;++k) {
            const uint32_t rk=s->step_rank[st][k];
            uint32_t c;
            if(!rk || rk>src->ninterim)continue;
            if(s->step_max[st] && taken>=s->step_max[st])break;
            c=src->interim_order[rk-1u];
            if(alloc_has(A->direct,A->ndirect,c) || alloc_has(A->res,A->nres,c) || alloc_has(A->pool,A->npool,c) ||
               alloc_has(A->autoq,A->nauto,c))continue;
            {   /* eligibility: an entrant of this edition */
                const ExpandedClubKey ck={e->key.competition.world,c,e->participant_kind};
                if(!entrant_has(e->entrants,e->nentrants,ck))continue;
                A->pool[A->npool]=ck;
            }
            /* pot order: this edition's ranks first (e.g. runners-up), then the
             * other competition's interim rank (e.g. UNL), whatever the step */
            A->pool_seed[A->npool]=(uint16_t)((s->step_comp[st]?1000u:0u)+rk);
            ++A->npool;++taken;
        }
    }
    for(k=1u;k<A->npool;++k) {      /* stable sort by pot key */
        const ExpandedClubKey c=A->pool[k];const uint16_t sk=A->pool_seed[k];
        uint32_t j=k;
        while(j && A->pool_seed[j-1u]>sk){A->pool[j]=A->pool[j-1u];A->pool_seed[j]=A->pool_seed[j-1u];--j;}
        A->pool[j]=c;A->pool_seed[j]=sk;
    }
    return A->npool==want;
}
/* v00.13.360 pot-1 mandatory teams: the listed ones, then (pot1_automatic)
 * the automatic qualifiers (hosts) of this edition */
static uint32_t mand_list(const ExpCeDef *d,const ExpCeEdition *e,const ExpCeGroupSpec *gs,uint32_t out[12])
{
    uint32_t n=0u,i;
    for(i=0;i<gs->nmand && n<12u;++i)out[n++]=gs->mand[i];
    if(gs->pot1_auto && d->alloc && d->alloc<=s_nalloc) {
        const ExpCeAllocSpec *s=&s_alloc[d->alloc-1u];
        for(i=0;i<s->nauto && n<12u;++i)if(s->auto_year[i]==e->year)out[n++]=s->auto_team[i];
    }
    return n;
}
int ExpCe_PlaceholderLabel(ExpandedClubKey k,char *out,size_t n)
{
    uint32_t gs,i,side;
    const ExpCeDef *od;
    if(k.kind!=EXP_PARTICIPANT_NATIONAL || !ph_decode(k.stable_club,&gs,&i,&side) || !out || !n)return 0;
    od=def_find(s_gspec[gs-1u].ph_comp[i]);
    snprintf(out,n,"%s %s %u",side?"LOSER":"WINNER",
             od && s_gspec[gs-1u].ph_phase[i]<od->nphases && od->phases[s_gspec[gs-1u].ph_phase[i]].name[0]?
             "QF":"TIE",(unsigned)s_gspec[gs-1u].ph_tie[i]);
    return 1;
}
/* v00.13.357 readers/tests: allocation of a hypothetical interim order for the
 * latest edition of def_id (same entrants), without touching the edition */
int ExpCe_AllocationPreview(uint32_t def_id,const uint32_t *order,uint32_t n,
                            uint32_t *ndirect,uint32_t *nres,uint32_t *npool,uint32_t *pool)
{
    const ExpCeDef *d=def_find(def_id);
    const ExpCeEdition *src=NULL;
    ExpCeEdition *tmp;
    AllocResult A;
    uint32_t i;
    int ok;
    for(i=0;i<s_ce.neds;++i)if(s_ce.eds[i].def_id==def_id)src=&s_ce.eds[i];
    if(!d || !src || !order || n>EXP_CE_MAX_ENTRANTS || !(tmp=(ExpCeEdition *)malloc(sizeof *tmp)))return 0;
    *tmp=*src;
    memcpy(tmp->interim_order,order,n*sizeof *order);tmp->ninterim=n;
    ok=alloc_compute(d,tmp,&A);
    free(tmp);
    if(ndirect)*ndirect=A.ndirect;
    if(nres)*nres=A.nres;
    if(npool)*npool=A.npool;
    if(pool)for(i=0;i<A.npool;++i)pool[i]=A.pool[i].stable_club;
    return ok;
}
/* v00.13.358 EURO Art 20.02 (generic, table criterion MATCH_PENALTIES): after a
 * group phase, two clubs level on points, goals for and goals against, no other
 * club of the group on those points, whose LAST group match was against each
 * other and was drawn -> one ranking shoot-out (OG routine via the host),
 * stored on that fixture (flag POSITION_PSO); score, points, goals unchanged. */
static int group_end_pso(ExpandedUniversalRegistry *r,const ExpCeHost *host,const ExpCeDef *d,
                         const ExpCeEdition *e,uint32_t phase)
{
    const ExpCePhaseDef *ph=&d->phases[phase];
    uint32_t g,i,j,k,n=0u,t;
    int uses=0;
    for(t=0;t<ph->table.ntb;++t)if(ph->table.tiebreak[t]==EXP_CE_TB_MATCH_PENALTIES)uses=1;
    if(!uses || ph->kind!=EXP_CE_PHASE_TABLE)return 0;
    for(g=1u;g<=ph->groups;++g) {
        ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
        uint32_t used=0u;
        const uint32_t stage=EXP_CE_STAGE(phase,g);
        if(!ExpCeTable_Compute(r,e->key,stage,&ph->table,host?host->name_cmp:NULL,host?host->user:NULL,
                               rows,EXP_CE_MAX_ENTRANTS,&used))continue;
        for(i=0;i<used;++i)for(j=i+1u;j<used;++j) {
            int last_i=1,last_j=1,others=0;
            uint32_t mf=UINT32_MAX;
            if(rows[i].points!=rows[j].points || rows[i].goals_for!=rows[j].goals_for ||
               rows[i].goals_against!=rows[j].goals_against)continue;
            for(k=0;k<used;++k)if(k!=i && k!=j && rows[k].points==rows[i].points)others=1;
            if(others)continue;
            for(k=0;k<r->fixture_count;++k) {   /* their mutual match */
                const ExpandedUniversalFixture *f=&r->fixtures[k];
                if(!ExpandedEditionKey_Equal(f->key.edition,e->key) || f->key.stage!=stage)continue;
                if((ExpandedClubKey_Equal(f->home,rows[i].club) && ExpandedClubKey_Equal(f->away,rows[j].club)) ||
                   (ExpandedClubKey_Equal(f->home,rows[j].club) && ExpandedClubKey_Equal(f->away,rows[i].club)))mf=k;
            }
            if(mf==UINT32_MAX)continue;
            for(k=0;k<r->fixture_count;++k) {   /* ... and the last group match of both */
                const ExpandedUniversalFixture *f=&r->fixtures[k];
                if(!ExpandedEditionKey_Equal(f->key.edition,e->key) || f->key.stage!=stage || k==mf ||
                   f->day_index<=r->fixtures[mf].day_index)continue;
                if(ExpandedClubKey_Equal(f->home,rows[i].club) || ExpandedClubKey_Equal(f->away,rows[i].club))last_i=0;
                if(ExpandedClubKey_Equal(f->home,rows[j].club) || ExpandedClubKey_Equal(f->away,rows[j].club))last_j=0;
            }
            {   ExpandedFixtureLedgerEntry *l=&r->ledger.entries[mf];
                uint16_t ph2=0,pa2=0;
                if(!last_i || !last_j || l->state!=EXP_FIXTURE_PLAYED || l->score.home!=l->score.away ||
                   (l->score.flags&EXP_CE_SCORE_POSITION_PSO))continue;
                if(!host || !host->pso || !host->pso(host->user,&r->fixtures[mf],&ph2,&pa2) || ph2==pa2) {
                    fprintf(stderr,"[ce-engine] POSITION_PSO_UNAVAILABLE event=%llu (next criteria decide)\n",
                            (unsigned long long)r->fixtures[mf].event_id);
                    continue;
                }
                l->score.penalties_home=ph2;l->score.penalties_away=pa2;
                l->score.flags=(uint8_t)(l->score.flags|EXP_CE_SCORE_POSITION_PSO);
                fprintf(stderr,"[ce-engine] POSITION_PSO event=%llu penalties=%u:%u (ranking only, Art 20.02)\n",
                        (unsigned long long)r->fixtures[mf].event_id,(unsigned)ph2,(unsigned)pa2);
                ++n;
            }
        }
    }
    return (int)n;
}
/* v00.13.358 isolated tests only: rearrange an interim snapshot when it is
 * taken (forces allocation scenarios). Never set by the game. */
static void (*s_interim_test_hook)(uint32_t def_id,uint32_t *order,uint32_t n);
void ExpCe_TestSetInterimHook(void (*fn)(uint32_t def_id,uint32_t *order,uint32_t n)){s_interim_test_hook=fn;}
/* the allocation variant (reserved places used) is known: is phase p used? */
static int phase_skipped(const ExpCeDef *d,const ExpCeEdition *e,uint32_t p)
{
    AllocResult A;
    if(p>=d->nphases || !d->phases[p].variant_mask)return 0;
    if(!alloc_compute(d,e,&A))return 0;
    return !(d->phases[p].variant_mask&(1u<<A.nres));
}
/* KO pairs of an ALLOCATION phase: two-leg ties (variant in two_leg_variants)
 * or the semi-finals of paths. pairs[t].hi hosts per the phase host rule. */
static int alloc_pairs(const ExpCeDef *d,const ExpCeEdition *e,uint32_t phase,
                       ExpCeEntrant *ent,uint32_t *n,KoPair *pairs,uint32_t *np,char *why,size_t wl)
{
    const ExpCeAllocSpec *s=&s_alloc[d->alloc-1u];
    AllocResult A;
    uint32_t i,m;
    uint64_t seed=draw_seed(e,phase);
    if(!alloc_compute(d,e,&A)){snprintf(why,wl,"allocation incomplete");return 0;}
    m=A.npool;
    for(i=0;i<m;++i)ent[i]=(ExpCeEntrant){A.pool[i],EXP_CE_SRC_PHASE_RANK,0u,0u,(uint8_t)(i+1u),0u,
        e->key.competition.stable_competition,e->key.start_day};
    *n=m;
    if(s->two_leg_variants&(1u<<A.nres)) {
        /* seeds = first half (runners-up first, then the next steps), draw */
        const uint32_t h=m/2u;
        uint32_t lo[32],hi[32];
        if(m&1u || h>32u){snprintf(why,wl,"allocation: odd pool");return 0;}
        for(i=0;i<h;++i){hi[i]=i;lo[i]=h+i;}
        for(i=h;i>1u;--i){const uint32_t j=(uint32_t)(draw_next(&seed)%i),t=lo[i-1u];lo[i-1u]=lo[j];lo[j]=t;}
        for(i=0;i<h;++i){pairs[i].hi=ent[hi[i]];pairs[i].lo=ent[lo[i]];}
        *np=h;
        return 1;
    }
    {   /* paths of four: pots of m/4 in pool order; separated teams in distinct paths */
        const uint32_t P=m/4u;
        ExpDrawSpec ds;ExpDrawItem it[EXP_DRAW_MAX_ITEMS];
        uint32_t ord[EXP_DRAW_MAX_ITEMS],start=0u,pot;
        uint8_t gof[EXP_DRAW_MAX_ITEMS];
        char dw[96];
        int r=0,soft;
        if(m%4u || !P || P>8u){snprintf(why,wl,"allocation: %lu teams not in paths of four",(unsigned long)m);return 0;}
        memset(it,0,sizeof it);
        for(i=0;i<m;++i){it[i].ids[0]=A.pool[i].stable_club;it[i].nids=1u;it[i].pot=(uint8_t)(i/P);}
        for(pot=0;pot<4u;++pot) {
            const uint32_t k0=start;
            for(i=0;i<P;++i)ord[start++]=pot*P+i;
            for(i=P;i>1u;--i){const uint32_t j=(uint32_t)(draw_next(&seed)%i),t=ord[k0+i-1u];ord[k0+i-1u]=ord[k0+j];ord[k0+j]=t;}
        }
        for(soft=1;soft>=0 && r!=1;--soft) {   /* "if possible" separation first, then without it */
            memset(&ds,0,sizeof ds);
            ds.ngroups=(uint8_t)P;for(i=0;i<P;++i)ds.group_size[i]=4u;
            ds.npots=4u;ds.one_per_pot=1u;
            if(s->nsep){ds.sep_n[ds.nsep]=s->nsep;memcpy(ds.sep[ds.nsep],s->sep,s->nsep*sizeof(uint32_t));++ds.nsep;}
            if(soft && s->nsoft){ds.sep_n[ds.nsep]=s->nsoft;memcpy(ds.sep[ds.nsep],s->soft,s->nsoft*sizeof(uint32_t));++ds.nsep;}
            r=ExpDraw_Run(&ds,it,m,ord,gof,dw,sizeof dw);
        }
        if(r!=1){if(snprintf(why,wl,"play-off paths: %.80s",dw)<0 && wl)why[0]=0;return 0;}
        *np=0u;
        for(i=0;i<P;++i) {          /* path i: P1 v P4 (P1 hosts), P2 v P3 (P2 hosts) */
            uint32_t sl[4]={0},j;
            for(j=0;j<m;++j)if(gof[j]==i)sl[it[j].pot]=j;
            pairs[(*np)].hi=ent[sl[0]];pairs[(*np)++].lo=ent[sl[3]];
            pairs[(*np)].hi=ent[sl[1]];pairs[(*np)++].lo=ent[sl[2]];
        }
        return 1;
    }
}
/* entrants of a phase with entrants_qualified: direct + reserved + play-off winners */
static int alloc_qualified(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e,
                           ExpCeEntrant *out,uint32_t *n)
{
    const ExpCeAllocSpec *s;
    AllocResult A;
    uint32_t i,k=0u,t,p;
    if(!alloc_compute(d,e,&A))return 0;
    s=&s_alloc[d->alloc-1u];
    for(i=0;i<A.ndirect;++i)out[k++]=(ExpCeEntrant){A.direct[i],EXP_CE_SRC_PHASE_RANK,0u,0u,0u,0u,0u,0};
    for(i=0;i<A.nres;++i)out[k++]=(ExpCeEntrant){A.res[i],EXP_CE_SRC_PHASE_RANK,0u,0u,0u,0u,0u,0};
    for(i=0;i<A.nauto;++i)out[k++]=(ExpCeEntrant){A.autoq[i],EXP_CE_SRC_PHASE_RANK,0u,0u,0u,0u,0u,0};
    p=(s->two_leg_variants&(1u<<A.nres))?s->po_ties_phase:s->po_paths_phase;
    for(t=1u;t<=ko_ties(r,e->key,p);++t) {
        ExpandedClubKey w,l;
        if(ExpCeTie_Resolve(r,e->key,EXP_CE_STAGE(p,EXP_CE_KO_GROUP),t,&d->phases[p].match,&w,&l)!=EXP_CE_TIE_DECIDED)return 0;
        if(k>=EXP_CE_MAX_ENTRANTS)return 0;
        out[k++]=(ExpCeEntrant){w,EXP_CE_SRC_PHASE_WINNER,0u,0u,0u,0u,0u,0};
    }
    for(i=0;i<k;++i) {   /* seed = interim rank of this edition (qualifying ranking) */
        uint32_t q;
        out[i].seed=0u;
        for(q=0;q<e->ninterim;++q)if(e->interim_order[q]==out[i].club.stable_club){out[i].seed=(uint8_t)(q+1u);break;}
        out[i].from_competition=e->key.competition.stable_competition;out[i].from_start_day=e->key.start_day;
    }
    *n=k;
    return 1;
}
/* Rebuild source rank/group/seed from the existing persisted entrant set.
 * Do not use the ordering of a previous tie as a regular-table ranking. */
static int ranked_phase_order(const ExpCeDef *d,const ExpCeEdition *e,uint32_t phase,
                              ExpCeEntrant *out,uint32_t n)
{
    ExpCeEntrant tmp[EXP_CE_MAX_ENTRANTS];uint8_t used[EXP_CE_MAX_ENTRANTS]={0};
    uint32_t i,j,k=0u;
    const uint8_t mode=d->ranked_mode[phase];
    if(!n || n>EXP_CE_MAX_ENTRANTS || (n&1u))return 0;
    for(i=0u;i<n;++i){
        for(j=0u;j<e->nentrants;++j)
            if(ExpandedClubKey_Equal(out[i].club,e->entrants[j].club))break;
        if(j==e->nentrants || !e->entrants[j].rank || !e->entrants[j].group || !e->entrants[j].seed)return 0;
        out[i]=e->entrants[j];
        for(j=0u;j<i;++j)if(ExpandedClubKey_Equal(out[i].club,out[j].club))return 0;
    }
    if(mode==CE_RANKED_GROUP){
        uint32_t g;
        for(g=1u;g<=d->ranked_groups;++g){
            ExpCeEntrant group[EXP_CE_MAX_ENTRANTS];uint32_t ng=0u;
            for(i=0u;i<n;++i)if(out[i].group==g)group[ng++]=out[i];
            if(ng<2u || (ng&1u))return 0;
            for(i=1u;i<ng;++i){ExpCeEntrant x=group[i];j=i;
                while(j && group[j-1u].rank>x.rank){group[j]=group[j-1u];--j;}group[j]=x;}
            for(i=0u;i<ng/2u;++i){tmp[k++]=group[i];tmp[k++]=group[ng-1u-i];}
        }
    }else if(mode==CE_RANKED_POTS){
        for(i=0u;i<n;++i)if(out[i].join_phase==phase){tmp[k++]=out[i];used[i]=1u;}
        for(i=0u;i<d->ranked_best_previous[phase];++i){
            uint32_t best=UINT32_MAX;
            for(j=0u;j<n;++j)if(!used[j] && (best==UINT32_MAX || out[j].seed<out[best].seed))best=j;
            if(best==UINT32_MAX)return 0;
            tmp[k++]=out[best];used[best]=1u;
        }
        if(k!=n/2u)return 0;
        for(i=0u;i<n;++i)if(!used[i])tmp[k++]=out[i];
    }else if(mode==CE_RANKED_GENERIC)return 1;
    else return 0;
    if(k!=n)return 0;
    memcpy(out,tmp,n*sizeof *out);return 1;
}
/* worst-first order of one group of a phase with a "bottom" rule; a full tie is settled by the CE lot */
static int bottom_order(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e,
                        const ExpCeHost *host,uint32_t phase,uint32_t group,ExpandedClubKey *out,uint32_t *n,
                        int64_t *values)
{
    const ExpCePhaseDef *ph=&d->phases[phase];
    ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS],other[EXP_CE_MAX_ENTRANTS];
    int64_t val[EXP_CE_MAX_ENTRANTS],gd[EXP_CE_MAX_ENTRANTS],gf[EXP_CE_MAX_ENTRANTS];
    uint64_t lot[EXP_CE_MAX_ENTRANTS];
    uint32_t nr=0u,no=0u,i,j,g,tp,found[EXP_CE_MAX_ENTRANTS]={0};
    uint32_t pts[EXP_CE_MAX_ENTRANTS],played[EXP_CE_MAX_ENTRANTS];
    *n=0u;
    if(!ph->bottom_with || !group || group>4u || group>ph->groups || !ph->bottom_by[group-1u])return 0;
    tp=ph->bottom_with-1u;
    if(tp>=phase || d->phases[tp].kind!=EXP_CE_PHASE_TABLE || phase_complete(r,d,e,tp)!=1 ||
       phase_complete(r,d,e,phase)!=1 ||
       !ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(phase,group),&ph->table,
           host?host->name_cmp:NULL,host?host->user:NULL,rows,EXP_CE_MAX_ENTRANTS,&nr))return 0;
    for(i=0;i<nr;++i) {
        out[i]=rows[i].club;pts[i]=rows[i].points;played[i]=rows[i].played;
        gd[i]=(int64_t)rows[i].goals_for-rows[i].goals_against;gf[i]=rows[i].goals_for;
    }
    for(g=1u;g<=d->phases[tp].groups;++g) {
        if(!ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(tp,g),&d->phases[tp].table,
               host?host->name_cmp:NULL,host?host->user:NULL,other,EXP_CE_MAX_ENTRANTS,&no))return 0;
        for(i=0;i<nr;++i)for(j=0;j<no;++j)if(ExpandedClubKey_Equal(out[i],other[j].club)) {
            pts[i]+=other[j].points;played[i]+=other[j].played;
            gd[i]+=(int64_t)other[j].goals_for-other[j].goals_against;gf[i]+=other[j].goals_for;
            found[i]=1u;
        }
    }
    for(i=0;i<nr;++i) {
        uint64_t s=draw_seed(e,phase)^((uint64_t)out[i].stable_club*UINT64_C(0x9E3779B97F4A7C15));
        if(!found[i] || !played[i])return 0;
        lot[i]=draw_next(&s);
        val[i]=ph->bottom_by[group-1u]==1u?(int64_t)pts[i]*1000000/played[i]:(int64_t)pts[i];
    }
    for(i=1;i<nr;++i) {
        const ExpandedClubKey c=out[i];const int64_t v=val[i],a=gd[i],f=gf[i];const uint64_t l=lot[i];
        for(j=i;j;--j) {
            const int worse=v!=val[j-1u]?v<val[j-1u]:a!=gd[j-1u]?a<gd[j-1u]:f!=gf[j-1u]?f<gf[j-1u]:l<lot[j-1u];
            if(!worse)break;
            out[j]=out[j-1u];val[j]=val[j-1u];gd[j]=gd[j-1u];gf[j]=gf[j-1u];lot[j]=lot[j-1u];
        }
        out[j]=c;val[j]=v;gd[j]=a;gf[j]=f;lot[j]=l;
    }
    if(values)for(i=0;i<nr;++i)values[i]=val[i];
    *n=nr;
    return 1;
}
/* removes the "bottom" clubs of a group from its table, keeping the order of the others */
static int eligible_rows(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e,
                         const ExpCeHost *host,uint32_t phase,uint32_t group,ExpCeTableRow *rows,uint32_t *n)
{
    ExpandedClubKey worst[EXP_CE_MAX_ENTRANTS];
    uint32_t nw=0u,i,j,k=0u,count;
    if(!d->phases[phase].bottom_with)return 1;
    if(!bottom_order(r,d,e,host,phase,group,worst,&nw,NULL))return 0;
    count=d->phases[phase].bottom_count[group-1u];
    for(i=0;i<*n;++i) {
        for(j=0;j<count && j<nw && !ExpandedClubKey_Equal(worst[j],rows[i].club);++j){}
        if(j==count || j==nw)rows[k++]=rows[i];
    }
    *n=k;
    return 1;
}
/* points, goal difference, goals for, away goals for, draw */
static int cross_group_better(const ExpCeTableRow *x,uint64_t lot,const ExpCeTableRow *y,uint64_t ylot)
{
    const int64_t a=(int64_t)x->goals_for-x->goals_against,b=(int64_t)y->goals_for-y->goals_against;
    return x->points!=y->points?x->points>y->points:a!=b?a>b:
           x->goals_for!=y->goals_for?x->goals_for>y->goals_for:
           x->away_goals_for!=y->away_goals_for?x->away_goals_for>y->away_goals_for:lot<ylot;
}
static int layout_entrants(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e,
                           uint32_t phase,ExpCeEntrant *out,uint32_t *n)
{
    ExpandedClubKey w={0},l={0};
    uint32_t i;
    *n=0u;
    if(d->layout==EXP_CE_LAYOUT_PLAYOFF_FINAL) {
        if(e->nentrants!=2u && e->nentrants!=3u)return 0;
        if(!phase) {
            if(e->nentrants!=3u)return 0;
            out[0]=e->entrants[1];out[1]=e->entrants[2];*n=2u;return 1;
        }
        out[0]=e->entrants[0];
        if(e->nentrants==2u){out[1]=e->entrants[1];*n=2u;return 1;}
    } else {
        if(e->nentrants!=3u)return 0;
        if(!phase){out[0]=e->entrants[0];out[1]=e->entrants[1];*n=2u;return 1;}
        out[0]=e->entrants[2];
    }
    if(ExpCeTie_Resolve(r,e->key,EXP_CE_STAGE(0u,EXP_CE_KO_GROUP),1u,&d->phases[0].match,&w,&l)!=EXP_CE_TIE_DECIDED)
        return 0;
    if(d->layout==EXP_CE_LAYOUT_THREE_CORNER && phase==1u)w=l;
    for(i=0u;i<e->nentrants && !ExpandedClubKey_Equal(e->entrants[i].club,w);++i){}
    if(i==e->nentrants)return 0;
    out[1]=e->entrants[i];*n=2u;
    return 1;
}
/* the three matches of a THREE_CORNER make one table: points (a shoot-out decides a draw's points),
 * goal difference, goals, cards, draw */
static int corner_order(const ExpandedUniversalRegistry *r,const ExpCeDef *d,ExpCeEdition *e)
{
    const ExpCeTableRules *t=&d->phases[0].table;
    struct { uint32_t club;int64_t v[4];uint64_t lot; } row[3];
    uint32_t i,j,played=0u;
    if(e->nentrants!=3u)return 0;
    for(i=0u;i<3u;++i) {
        uint64_t s=draw_seed(e,0u)^((uint64_t)e->entrants[i].club.stable_club*UINT64_C(0x9E3779B97F4A7C15));
        memset(&row[i],0,sizeof row[i]);
        row[i].club=e->entrants[i].club.stable_club;row[i].lot=draw_next(&s);
    }
    for(j=0u;j<r->fixture_count;++j) {
        const ExpandedUniversalFixture *f=&r->fixtures[j];
        const ExpandedFixtureScore *sc=&r->ledger.entries[j].score;
        uint32_t h,a,disc_home=0u,disc_away=0u;
        if(!ExpandedEditionKey_Equal(f->key.edition,e->key))continue;
        if(r->ledger.entries[j].state!=EXP_FIXTURE_PLAYED)return 0;
        for(h=0u;h<3u && row[h].club!=f->home.stable_club;++h){}
        for(a=0u;a<3u && row[a].club!=f->away.stable_club;++a){}
        if(h==3u || a==3u)return 0;
        ++played;
        row[h].v[1]+=(int64_t)sc->home-sc->away;row[a].v[1]+=(int64_t)sc->away-sc->home;
        row[h].v[2]+=sc->home;row[a].v[2]+=sc->away;
        if(sc->home>sc->away){row[h].v[0]+=t->win;row[a].v[0]+=t->loss;}
        else if(sc->home<sc->away){row[a].v[0]+=t->win;row[h].v[0]+=t->loss;}
        else if(sc->penalties_home>sc->penalties_away){row[h].v[0]+=t->draw_pen_win;row[a].v[0]+=t->draw_pen_loss;}
        else {row[a].v[0]+=t->draw_pen_win;row[h].v[0]+=t->draw_pen_loss;}
        if(ce_discipline_of(NULL,f->event_id,&disc_home,&disc_away)) {
            row[h].v[3]-=disc_home;row[a].v[3]-=disc_away;
        }
    }
    if(played!=3u)return 0;
    for(i=0u;i<3u;++i) {
        uint32_t better=0u,k;
        for(j=0u;j<3u;++j)if(j!=i) {
            for(k=0u;k<4u && row[j].v[k]==row[i].v[k];++k){}
            if(k<4u?row[j].v[k]>row[i].v[k]:row[j].lot<row[i].lot)++better;
        }
        e->final_order[better]=row[i].club;
    }
    e->nfinal=3u;
    return 1;
}
static int composed_entrants(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e,
                             const ExpCeHost *host,uint32_t phase,ExpCeEntrant *out,uint32_t *n,
                             ExpandedClubKey *extra_home,uint32_t *nextra)
{
    const ExpCePhaseDef *ph=&d->phases[phase];
    ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS],best={0},host_row={0};
    ExpandedClubKey picked[EXP_CE_MAX_COMPOSE]={{0}};
    uint32_t used=0u,g,i,k=0u,tp,have=0u,have_host=0u;
    uint64_t best_lot=0u,host_lot=0u;
    ExpCeTableRow bests[EXP_CE_MAX_GROUPS];
    uint64_t lots[EXP_CE_MAX_GROUPS];
    uint32_t nbest=0u,taken=0u;
    *n=0u;
    if(nextra)*nextra=0u;
    if(!ph->compose_phase)return 0;
    tp=ph->compose_phase-1u;
    if(tp>=phase || d->phases[tp].kind!=EXP_CE_PHASE_TABLE || phase_complete(r,d,e,tp)!=1)return 0;
    for(g=1u;g<=d->phases[tp].groups;++g) {
        if(!ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(tp,g),&d->phases[tp].table,
               host?host->name_cmp:NULL,host?host->user:NULL,rows,EXP_CE_MAX_ENTRANTS,&used))return 0;
        for(i=0;i<ph->ncompose;++i)if((ph->compose[i].kind==1u || ph->compose[i].kind==3u) && ph->compose[i].group==g) {
            if(!ph->compose[i].rank || ph->compose[i].rank>used)return 0;
            picked[i]=rows[ph->compose[i].rank-1u].club;
            if(ph->compose[i].extra_home==2u) {
                const ExpCeTableRow *x=&rows[ph->compose[i].rank-1u];
                uint64_t s=draw_seed(e,tp)^((uint64_t)x->club.stable_club*UINT64_C(0xD6E8FEB86659FD93));
                const uint64_t lot=draw_next(&s);
                if(!have_host || cross_group_better(x,lot,&host_row,host_lot)){host_row=*x;host_lot=lot;have_host=1u;}
            }
        }
        if(ph->best_rank && g<=16u && (ph->best_mask&(1u<<(g-1u)))) {
            const ExpCeTableRow *x;
            uint64_t s,lot;
            int better;
            if(ph->best_rank>used)return 0;
            x=&rows[ph->best_rank-1u];
            s=draw_seed(e,tp)^((uint64_t)x->club.stable_club*UINT64_C(0x9E3779B97F4A7C15));
            lot=draw_next(&s);
            better=!have || cross_group_better(x,lot,&best,best_lot);
            if(better){best=*x;best_lot=lot;have=1u;}
            /* every candidate in order: several "best" places take the first, the second, ... */
            for(i=nbest;i && cross_group_better(x,lot,&bests[i-1u],lots[i-1u]);--i){bests[i]=bests[i-1u];lots[i]=lots[i-1u];}
            bests[i]=*x;lots[i]=lot;++nbest;
        }
    }
    for(i=0;i<ph->ncompose;++i) {
        ExpandedClubKey c=picked[i];
        if(ph->compose[i].kind==2u){if(taken>=nbest)return 0;c=bests[taken++].club;}
        else if(ph->compose[i].kind==3u && have && ExpandedClubKey_Equal(c,best.club))continue;
        else if(ph->compose[i].kind==4u || ph->compose[i].kind==5u) {   /* side of an earlier knockout tie */
            const uint32_t kp=ph->compose[i].group;
            ExpandedClubKey w,l;
            if(kp>=phase || d->phases[kp].kind!=EXP_CE_PHASE_KNOCKOUT ||
               ExpCeTie_Resolve(r,e->key,EXP_CE_STAGE(kp,EXP_CE_KO_GROUP),ph->compose[i].rank,
                   &d->phases[kp].match,&w,&l)!=EXP_CE_TIE_DECIDED)return 0;
            c=ph->compose[i].kind==4u?w:l;
        }
        if(!c.stable_club || k>=EXP_CE_MAX_ENTRANTS || entrant_has(out,k,c))return 0;
        out[k]=(ExpCeEntrant){c,EXP_CE_SRC_PHASE_RANK,
            ph->compose[i].kind==2u?ph->best_rank:ph->compose[i].rank,ph->compose[i].to,(uint8_t)(k+1u),0u,
            e->key.competition.stable_competition,e->key.start_day};
        ++k;
        if(extra_home && nextra && (ph->compose[i].extra_home==1u ||
           (ph->compose[i].extra_home==2u && have_host && ExpandedClubKey_Equal(c,host_row.club))))
            extra_home[(*nextra)++]=c;
    }
    if(ph->compose_draw || (ph->compose_later_draw && e->year!=d->first_year)) {
        /* the places stay, the clubs are drawn into them */
        uint64_t seed=draw_seed(e,phase);
        for(i=k;i>1u;--i) {
            const uint32_t j2=(uint32_t)(draw_next(&seed)%i);
            const ExpCeEntrant x=out[i-1u],y=out[j2];
            out[i-1u].club=y.club;out[i-1u].rank=y.rank;
            out[j2].club=x.club;out[j2].rank=x.rank;
        }
    }
    *n=k;
    return 1;
}
static const ExpCeEdition *same_season_edition(uint32_t comp,uint16_t year);
static int phase_entrants(const ExpandedUniversalRegistry *r,
                          const ExpCeDef *d,const ExpCeEdition *e,
                          const ExpCeHost *host,uint32_t phase,
                          ExpCeEntrant *out,uint32_t *n)
{
    uint32_t i,k=0u;
    *n=0u;
    if(d->layout)return layout_entrants(r,d,e,phase,out,n);
    if(d->phases[phase].entrants_qualified)return alloc_qualified(r,d,e,out,n);
    if(d->phases[phase].pairing==EXP_CE_PAIR_ALLOCATION && d->alloc) {
        KoPair kp[EXP_CE_MAX_ENTRANTS/2u];uint32_t np=0u;char w2[96];
        return alloc_pairs(d,e,phase,out,n,kp,&np,w2,sizeof w2);
    }
    if(d->phases[phase].nhi) {
        /* v00.13.355: two pots from the interim ranking (hi[] then lo[]) */
        ExpandedClubKey ir[EXP_CE_MAX_ENTRANTS];
        uint32_t ni=0u,j;
        const ExpCePhaseDef *pp=&d->phases[phase];
        if(!interim_ranking(r,d,e,host,ir,&ni))return 0;
        for(j=0;j<(uint32_t)pp->nhi+pp->nlo;++j) {
            const uint32_t rk=j<pp->nhi?pp->hi[j]:pp->lo[j-pp->nhi];
            if(!rk || rk>ni || k>=EXP_CE_MAX_ENTRANTS)return 0;
            out[k]=(ExpCeEntrant){ir[rk-1u],EXP_CE_SRC_PHASE_RANK,(uint8_t)rk,0u,(uint8_t)(k+1u),0u,
                e->key.competition.stable_competition,e->key.start_day};
            ++k;
        }
        *n=k;
        return 1;
    }
    if(d->phases[phase].ncompose)return composed_entrants(r,d,e,host,phase,out,n,NULL,NULL);
    if(d->phases[phase].split_n) {          /* split: the previous table, cut by rank into the phase's groups */
        const ExpCePhaseDef *pp=&d->phases[phase],*prev=&d->phases[phase-1u];
        ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
        uint32_t used=0u,g,j,at=0u,total=0u;
        for(g=0;g<pp->split_n;++g)total+=pp->split_size[g];
        if(phase_complete(r,d,e,phase-1u)!=1 ||
           !ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(phase-1u,1u),&prev->table,
               host?host->name_cmp:NULL,host?host->user:NULL,rows,EXP_CE_MAX_ENTRANTS,&used) ||
           used!=total)return 0;
        for(g=0;g<pp->split_n;++g)
            for(j=0;j<pp->split_size[g];++j,++at)
                out[at]=(ExpCeEntrant){rows[at].club,EXP_CE_SRC_PHASE_RANK,(uint8_t)(at+1u),(uint8_t)(g+1u),
                    (uint8_t)(at+1u),0u,e->key.competition.stable_competition,e->key.start_day};
        *n=at;
        return 1;
    }
    if(d->phases[phase].qualifier_mask) {
        uint32_t p;
        for(p=0u;p<phase;++p)if(d->phases[phase].qualifier_mask&(1u<<p)) {
            ExpCeEntrant q[EXP_CE_MAX_ENTRANTS];
            uint32_t nq=0u,j;
            if(phase_complete(r,d,e,p)!=1 || !phase_qualifiers(r,d,e,host,p,q,&nq) ||
               !nq || nq>EXP_CE_MAX_ENTRANTS-k)return 0;
            for(j=0u;j<nq;++j) {
                if(d->phases[phase].qualifier_rank && d->phases[p].kind==EXP_CE_PHASE_TABLE &&
                   q[j].rank!=d->phases[phase].qualifier_rank)continue;
                if(entrant_has(out,k,q[j].club))return 0;
                out[k]=q[j];out[k].seed=(uint8_t)(k+1u);++k;
            }
        }
    } else if(!d->phases[phase].entry_only && phase>0u &&
       !(d->first_start_phase && phase==d->first_start_phase && e->year==d->first_year) &&
       !phase_qualifiers(r,d,e,host,
          d->phases[phase].source_phase_p1?(uint32_t)d->phases[phase].source_phase_p1-1u:phase-1u,
          out,&k))return 0;
    if(d->phases[phase].take_from) {   /* only qualifiers from..to of the source enter this phase */
        const uint32_t f=d->phases[phase].take_from,t=d->phases[phase].take_to;
        if(!t || t<f || t>k)return 0;
        for(i=f-1u;i<t;++i)out[i-(f-1u)]=out[i];
        k=t-f+1u;
    }
    for(i=0;i<e->nentrants;++i)
        if(e->entrants[i].join_phase==phase) {
            if(k>=EXP_CE_MAX_ENTRANTS ||
               entrant_has(out,k,e->entrants[i].club))return 0;
            out[k]=e->entrants[i];
            if(phase>0u)out[k].source=out[k].source?out[k].source:EXP_CE_SRC_JOIN;
            ++k;
        }
    for(i=0u;i<d->phases[phase].ncross_in && !(e->year==d->first_year && d->nfirst);++i) {
        const ExpCePhaseDef *pp=&d->phases[phase];
        const uint32_t comp=pp->cross_in[i].competition,cph=(uint32_t)pp->cross_in[i].phase-1u;
        const ExpCeDef *sd=def_find(comp);
        const ExpCeEdition *se=NULL;
        uint32_t maxseed=0u,q;
        if(!sd || sd==d || sd->missing[0] || cph>=sd->nphases)return 0;
        if(!(se=same_season_edition(comp,e->year)) || !se->nentrants)return 0;
        if(phase_complete(r,sd,se,cph)!=1)return 0;
        if(pp->cross_in[i].kind==1u) {
            uint32_t t,ties;
            const ExpCePhaseDef *sp=&sd->phases[cph];
            ExpCeMatchRules sm;
            if(sp->kind!=EXP_CE_PHASE_KNOCKOUT)return 0;
            ties=ko_ties(r,se->key,cph);
            if(!ties)return 0;
            sm=phase_match_rules(sd,sp,se->year);
            for(t=1u;t<=ties;++t) {
                ExpandedClubKey w={0},l={0};
                if(ExpCeTie_Resolve(r,se->key,EXP_CE_STAGE(cph,EXP_CE_KO_GROUP),t,&sm,&w,&l)!=EXP_CE_TIE_DECIDED ||
                   !l.stable_club)return 0;
                {   uint32_t f;int fixed=0;
                    for(f=0u;f<e->nentrants;++f)
                        if(e->entrants[f].join_phase==phase && ExpandedClubKey_Equal(e->entrants[f].club,l)){fixed=1;break;}
                    if(fixed){if(!entrant_has(out,k,l))return 0;continue;}
                }
                for(q=0u;q<k;++q)if(out[q].seed>maxseed)maxseed=out[q].seed;
                if(entrant_has(out,k,l))return 0;
                if(k>=EXP_CE_MAX_ENTRANTS || maxseed>=255u)return 0;
                out[k]=(ExpCeEntrant){l,EXP_CE_SRC_JOIN,0u,0u,(uint8_t)(maxseed+1u),0u,
                                      comp,se->key.start_day};
                ++k;
            }
        } else if(pp->cross_in[i].kind==2u) {
            const ExpCePhaseDef *sp=&sd->phases[cph];
            ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
            uint32_t used=0u,g,rank=pp->cross_in[i].rank;
            if(sp->kind!=EXP_CE_PHASE_TABLE || !rank)return 0;
            for(g=1u;g<=sp->groups;++g) {
                if(!ExpCeTable_Compute(r,se->key,EXP_CE_STAGE(cph,g),&sp->table,
                       host?host->name_cmp:NULL,host?host->user:NULL,
                       rows,EXP_CE_MAX_ENTRANTS,&used) || used<rank)return 0;
                {   uint32_t f;int fixed=0;
                    for(f=0u;f<e->nentrants;++f)
                        if(e->entrants[f].join_phase==phase &&
                           ExpandedClubKey_Equal(e->entrants[f].club,rows[rank-1u].club)){fixed=1;break;}
                    if(fixed){if(!entrant_has(out,k,rows[rank-1u].club))return 0;continue;}
                }
                for(q=0u;q<k;++q)if(out[q].seed>maxseed)maxseed=out[q].seed;
                if(entrant_has(out,k,rows[rank-1u].club))return 0;
                if(k>=EXP_CE_MAX_ENTRANTS || maxseed>=255u)return 0;
                out[k]=(ExpCeEntrant){rows[rank-1u].club,EXP_CE_SRC_JOIN,(uint8_t)rank,(uint8_t)g,
                                      (uint8_t)(maxseed+1u),0u,comp,se->key.start_day};
                ++k;
            }
        } else return 0;
    }
    if(d->ranked_groups && !ranked_phase_order(d,e,phase,out,k))return 0;
    if(d->phases[phase].pairing==EXP_CE_PAIR_RESEED_TABLE &&
       !reseed_table(r,d,e,host,out,k))return 0;
    *n=k;
    return 1;
}
/* membership of a club in the CURRENT (latest) edition of a competition */
static int club_in_current_edition(uint32_t comp,ExpandedClubKey c)
{
    const ExpCeEdition *best=NULL;
    uint32_t i;
    for(i=0;i<s_ce.neds;++i) {
        const ExpCeEdition *o=&s_ce.eds[i];
        if(o->def_id!=comp || !o->nentrants)continue;
        if(!best || o->key.start_day>best->key.start_day)best=o;
    }
    return best && entrant_has(best->entrants,best->nentrants,c);
}
/* host_mode 4: the club of the league with the higher priority hosts; equal priority = host drawn per tie
 * (a club that is in none of the listed leagues has priority 0). */
static uint32_t host_priority_of(const ExpCePhaseDef *ph,ExpandedClubKey c)
{
    uint32_t q,best=0u;
    for(q=0u;q<ph->nhost_prio;++q)
        if(ph->host_prio_val[q]>best && club_in_current_edition(ph->host_prio_comp[q],c))best=ph->host_prio_val[q];
    return best?best:ph->host_prio_default;
}
static void apply_host_rule(const ExpCeDef *d,const ExpCeEdition *e,uint32_t phase,KoPair *pairs,uint32_t np)
{
    const ExpCePhaseDef *ph=&d->phases[phase];
    uint32_t i;
    if(ph->host_mode==4u) {
        for(i=0;i<np;++i) {
            const uint32_t a=host_priority_of(ph,pairs[i].hi.club),b=host_priority_of(ph,pairs[i].lo.club);
            int swap=(b>a);
            if(a==b) {
                uint64_t hs=draw_seed(e,phase)^((uint64_t)(i+1u)*UINT64_C(0x9E3779B97F4A7C15));
                swap=(int)(draw_next(&hs)&1u);
            }
            if(swap){const ExpCeEntrant t=pairs[i].hi;pairs[i].hi=pairs[i].lo;pairs[i].lo=t;}
        }
        return;
    }
    if(ph->host_mode==3u) {
        if(ph->first_host_order && e->year==d->first_year)return;
        for(i=0;i<np;++i)if(pairs[i].hi.seed>pairs[i].lo.seed) {
            const ExpCeEntrant x=pairs[i].hi;pairs[i].hi=pairs[i].lo;pairs[i].lo=x;
        }
        return;
    }
    if(ph->host_mode && ph->match.legs==1u) {   /* v00.13.388: swap so that .hi hosts */
        for(i=0;i<np;++i) {
            int swap=0;
            if(ph->host_mode==1u)swap=1;   /* the lower slot (second drawn) hosts */
            else {   /* a club that joined THIS phase hosts a club that did not */
                const int a=pairs[i].hi.join_phase==phase && phase>0u,b=pairs[i].lo.join_phase==phase && phase>0u;
                swap=(b && !a);
                if(a && !b)continue;
            }
            if(swap){const ExpCeEntrant t=pairs[i].hi;pairs[i].hi=pairs[i].lo;pairs[i].lo=t;}
        }
        return;
    }
    if(!ph->host_nonmember_comp || ph->match.legs!=1u || phase+1u>=d->nphases ||
       (ph->higher_home!=1u && ph->pairing!=EXP_CE_PAIR_LISTED))return;
    for(i=0;i<np;++i) {
        const int hi_in=club_in_current_edition(ph->host_nonmember_comp,pairs[i].hi.club);
        const int lo_in=club_in_current_edition(ph->host_nonmember_comp,pairs[i].lo.club);
        if(hi_in && !lo_in) { /* the non-member hosts the member */
            const ExpCeEntrant t=pairs[i].hi;
            pairs[i].hi=pairs[i].lo;pairs[i].lo=t;
        }
    }
}
/* FIFA seeding (phase "fifa.seeding":"FIFA_RANKING", national editions):
 * order the entrants best first by the ranking snapshot frozen at the FIRST
 * draw of this edition phase; later ranking changes never alter it. Byes,
 * SEEDED pairs and POTS then use the generic order. */
static int fifa_seed_entrants(const ExpCeDef *d,const ExpCeEdition *e,uint32_t phase,
                              ExpCeEntrant *ent,uint32_t n,char *why,size_t whylen)
{
    uint32_t clubs[EXP_FIFA_SNAPSHOT_CLUBS],i,k;
    ExpCeEntrant tmp[EXP_CE_MAX_ENTRANTS];
    if(!d->phases[phase].fifa_seeding || n<2u)return 1;
    if(e->participant_kind!=EXP_PARTICIPANT_NATIONAL || n>EXP_FIFA_SNAPSHOT_CLUBS ||
       n>EXP_CE_MAX_ENTRANTS || !ExpFifa_Active()) {
        snprintf(why,whylen,"phase %u: FIFA seeding unavailable",(unsigned)phase);
        return 0;
    }
    for(i=0;i<n;++i)clubs[i]=ent[i].club.stable_club;
    if(!ExpFifa_SeedOrder(e->key.competition.stable_competition,e->key.start_day,
                          e->key.sequence,phase,e->key.start_day,clubs,n)) {
        snprintf(why,whylen,"phase %u: entrant without FIFA ranking",(unsigned)phase);
        return 0;
    }
    memcpy(tmp,ent,(size_t)n*sizeof *ent);
    for(i=0;i<n;++i)
        for(k=0;k<n;++k)
            if(tmp[k].club.stable_club==clubs[i]){ent[i]=tmp[k];ent[i].seed=(uint8_t)(i+1u);break;}
    return 1;
}
static int ko_pairs_raw(const ExpCeDef *d,const ExpCeEdition *e,uint32_t phase,
                    ExpCeEntrant *ent,uint32_t n,KoPair *pairs,uint32_t *np,
                    char *why,size_t whylen)
{
    const ExpCePhaseDef *ph=&d->phases[phase];
    uint32_t i,m;
    ExpCeEntrant *pool=ent+ph->byes;
    if(n<ph->byes+2u || ((n-ph->byes)&1u)) {
        snprintf(why,whylen,"knockout phase %u: %lu entrants, %u byes: odd",
                 (unsigned)phase,(unsigned long)n,(unsigned)ph->byes);
        return 0;
    }
    m=n-ph->byes;
    *np=m/2u;
    switch(ph->pairing) {
    case EXP_CE_PAIR_LISTED:
    case EXP_CE_PAIR_SOURCES:
    case EXP_CE_PAIR_BRACKET:
        for(i=0;i<*np;++i){pairs[i].hi=pool[2u*i];pairs[i].lo=pool[2u*i+1u];}
        return 1;
    case EXP_CE_PAIR_RESEED_TABLE:
    case EXP_CE_PAIR_SEEDED:
        for(i=0;i<*np;++i){pairs[i].hi=pool[i];pairs[i].lo=pool[m-1u-i];}
        return 1;
    case EXP_CE_PAIR_DRAW: {
        uint64_t seed=draw_seed(e,phase);
        if(ph->head_tie[0] && !(ph->nfixed_pairs && e->year==d->first_year)) {
            ExpCeEntrant x[EXP_CE_MAX_ENTRANTS],y;
            uint32_t j,at=2u;
            if(m<4u || m>EXP_CE_MAX_ENTRANTS || (m&1u) || ph->head_tie[0]>*np || ph->head_tie[1]>*np) {
                snprintf(why,whylen,"head_ties: %lu entrants",(unsigned long)m);
                return 0;
            }
            memcpy(x,pool,(size_t)m*sizeof *x);
            for(i=1u;i<m;++i) {      /* by seed */
                y=x[i];j=i;
                while(j && x[j-1u].seed>y.seed){x[j]=x[j-1u];--j;}
                x[j]=y;
            }
            draw_shuffle(x+2u,m-2u,&seed);
            for(i=0u;i<*np;++i) {
                if(i+1u==ph->head_tie[0])pairs[i].hi=x[0];
                else if(i+1u==ph->head_tie[1])pairs[i].hi=x[1];
                else pairs[i].hi=x[at++];
                pairs[i].lo=x[at++];
                if(pairs[i].lo.seed<pairs[i].hi.seed){y=pairs[i].hi;pairs[i].hi=pairs[i].lo;pairs[i].lo=y;}
            }
            return 1;
        }
        if(ph->draw_in_groups) {   /* v00.13.388: only clubs of the same group meet */
            ExpCeEntrant tmp[EXP_CE_MAX_ENTRANTS];
            uint32_t g,k,out=0u,cnt;
            if(m>EXP_CE_MAX_ENTRANTS)return 0;
            if(ph->draw_by_assoc) {   /* v00.13.441: groups are the club associations (sorted country code) */
                uint32_t country[EXP_CE_MAX_ENTRANTS],nc=0u;
                for(i=0u;i<m;++i) {
                    const uint32_t c=(pool[i].club.stable_club>>16)&0xffu;
                    uint32_t q,at;
                    for(q=0u;q<nc && country[q]!=c;++q){}
                    if(q==nc) {
                        if(nc>=EXP_CE_MAX_GROUPS){snprintf(why,whylen,"phase %u: too many associations",(unsigned)phase);return 0;}
                        at=nc;
                        while(at>0u && country[at-1u]>c){country[at]=country[at-1u];--at;}
                        country[at]=c;++nc;
                    }
                }
                if(nc<2u){snprintf(why,whylen,"phase %u: draw_by_association needs 2+ associations",(unsigned)phase);return 0;}
                for(i=0u;i<m;++i) {
                    const uint32_t c=(pool[i].club.stable_club>>16)&0xffu;
                    uint32_t q;
                    for(q=0u;q<nc && country[q]!=c;++q){}
                    pool[i].group=(uint8_t)(q+1u);
                }
            }
            for(i=0;i<m;++i) {
                if(!pool[i].group) {   /* winners of an earlier round keep the group stored in the edition */
                    uint32_t q;
                    for(q=0;q<e->nentrants;++q)
                        if(e->entrants[q].club.stable_club==pool[i].club.stable_club){pool[i].group=e->entrants[q].group;break;}
                }
                if(!pool[i].group) {
                    snprintf(why,whylen,"phase %u: club %lu has no draw group",(unsigned)phase,
                             (unsigned long)pool[i].club.stable_club);
                    return 0;
                }
            }
            for(g=1u;g<=EXP_CE_MAX_GROUPS;++g) {
                const uint32_t base=out;
                for(k=0;k<m;++k)if(pool[k].group==g)tmp[out++]=pool[k];
                cnt=out-base;
                if(cnt&1u) {
                    snprintf(why,whylen,"phase %u: draw group %u has %lu clubs: odd",(unsigned)phase,
                             (unsigned)g,(unsigned long)cnt);
                    return 0;
                }
                draw_shuffle(tmp+base,cnt,&seed);
            }
            if(out!=m)return 0;
            memcpy(pool,tmp,(size_t)m*sizeof *tmp);
            for(i=0;i<*np;++i){pairs[i].hi=pool[2u*i];pairs[i].lo=pool[2u*i+1u];}
            return 1;
        }
        if(ph->nfixed_pairs && e->year==d->first_year) {   /* the real, already drawn pairs of the first edition */
            ExpCeEntrant tmp[EXP_CE_MAX_ENTRANTS];
            uint32_t k;
            if(ph->nfixed_pairs*2u!=m || m>EXP_CE_MAX_ENTRANTS)return 0;
            for(k=0;k<ph->nfixed_pairs;++k) {
                int a=-1,b=-1;
                for(i=0;i<m;++i){
                    if(pool[i].seed==ph->fixed_pairs[k][0])a=(int)i;
                    if(pool[i].seed==ph->fixed_pairs[k][1])b=(int)i;
                }
                if(a<0 || b<0 || a==b){snprintf(why,whylen,"phase %u: fixed pair %u not found",(unsigned)phase,(unsigned)k+1u);return 0;}
                tmp[2u*k]=pool[a];tmp[2u*k+1u]=pool[b];
            }
            memcpy(pool,tmp,(size_t)m*sizeof *tmp);
            for(i=0;i<*np;++i){pairs[i].hi=pool[2u*i];pairs[i].lo=pool[2u*i+1u];}
            return 1;
        }
        draw_shuffle(pool,m,&seed);
        for(i=0;i<*np;++i){pairs[i].hi=pool[2u*i];pairs[i].lo=pool[2u*i+1u];}
        return 1;
    }
    case EXP_CE_PAIR_GROUP_TABLE: {
        uint32_t p;
        if(ph->ngp==0u || *np!=ph->ngp || ph->byes) {
            snprintf(why,whylen,"GROUP_TABLE: %lu entrants need %u explicit pairs",
                     (unsigned long)n,(unsigned)ph->ngp);
            return 0;
        }
        for(p=0u;p<ph->ngp;++p) {
            const ExpCeEntrant *hi=NULL,*lo=NULL;
            for(i=0u;i<n;++i) {
                if(pool[i].group==ph->gp[p][0] && pool[i].rank==ph->gp[p][1])hi=&pool[i];
                if(pool[i].group==ph->gp[p][2] && pool[i].rank==ph->gp[p][3])lo=&pool[i];
            }
            if(!hi || !lo || hi==lo) {
                snprintf(why,whylen,"GROUP_TABLE pair %u: qualifier not found",(unsigned)p+1u);
                return 0;
            }
            pairs[p].hi=*hi;pairs[p].lo=*lo;
        }
        return 1;
    }
    case EXP_CE_PAIR_POT_PAIRS: {
        /* v00.13.355 (UEFA play-off draw): LO pot drawn first into slots
         * 1..np, HI pot drawn second; hi = HI pot. Deterministic CE draw. */
        uint32_t lo_ord[64],hi_ord[64];
        uint64_t seed=draw_seed(e,phase);
        if(m>128u || (m&1u)){snprintf(why,whylen,"POT_PAIRS: odd pots");return 0;}
        for(i=0;i<*np;++i){lo_ord[i]=*np+i;hi_ord[i]=i;}
        for(i=*np;i>1u;--i){const uint32_t j=(uint32_t)(draw_next(&seed)%i);const uint32_t t=lo_ord[i-1u];lo_ord[i-1u]=lo_ord[j];lo_ord[j]=t;}
        for(i=*np;i>1u;--i){const uint32_t j=(uint32_t)(draw_next(&seed)%i);const uint32_t t=hi_ord[i-1u];hi_ord[i-1u]=hi_ord[j];hi_ord[j]=t;}
        for(i=0;i<*np;++i){pairs[i].lo=pool[lo_ord[i]];pairs[i].hi=pool[hi_ord[i]];}
        return 1;
    }
    case EXP_CE_PAIR_WINNERS_RUNNERS_DRAW: {
        /* v00.13.355 (UEFA Nations League QF draw, block7KnockoutDraw):
         * runners-up drawn first, each placed against the first winner (in
         * numeric slot order) of a different group that keeps the rest of
         * the draw feasible. Deterministic CE draw per edition/phase. */
        const uint32_t groups=m/2u;
        uint32_t order[8],used=0u,k;
        uint64_t seed=draw_seed(e,phase);
        if(groups<2u || groups>8u || m!=2u*groups) {
            snprintf(why,whylen,"WINNERS_RUNNERS_DRAW needs 2..8 groups x 2 qualifiers");
            return 0;
        }
        for(i=0;i<groups;++i)
            if(pool[i].rank!=1u ||
               (pool[groups+i].rank!=2u && pool[groups+i].source!=EXP_CE_SRC_PHASE_WINNER)) {
                snprintf(why,whylen,"WINNERS_RUNNERS_DRAW: qualifiers not 1st/2nd");
                return 0;
            }
        for(i=0;i<groups;++i)order[i]=i;
        for(i=groups;i>1u;--i){const uint32_t j=(uint32_t)(draw_next(&seed)%i);const uint32_t t=order[i-1u];order[i-1u]=order[j];order[j]=t;}
        for(k=0;k<groups;++k) {
            const ExpCeEntrant *ru=&pool[groups+order[k]];
            uint32_t w;
            int placed=0;
            for(w=0;w<groups && !placed;++w) {
                uint32_t rest_ok=1u,a,b2;
                if((used>>w)&1u || (!ph->allow_same_group && pool[w].group==ru->group))continue;
                /* lookahead: the remaining runners must still be placeable
                 * (Hall: here simply every remaining runner keeps a free
                 * winner of another group; groups <= 8) */
                for(a=k+1u;a<groups && rest_ok;++a) {
                    const ExpCeEntrant *r2=&pool[groups+order[a]];
                    uint32_t found=0u;
                    for(b2=0;b2<groups;++b2)
                        if(b2!=w && !((used>>b2)&1u) && (ph->allow_same_group || pool[b2].group!=r2->group))found=1u;
                    rest_ok=found;
                }
                if(k+2u==groups) {   /* last two: exact check */
                    const ExpCeEntrant *r2=&pool[groups+order[k+1u]];
                    uint32_t b3;
                    if(ph->allow_same_group) {
                        rest_ok=0u;
                        for(b3=0;b3<groups;++b3)
                            if(b3!=w && !((used>>b3)&1u)){rest_ok=1u;break;}
                    } else {
                        for(b3=0;b3<groups;++b3)
                            if(b3!=w && !((used>>b3)&1u))rest_ok=pool[b3].group!=r2->group;
                    }
                }
                if(!rest_ok)continue;
                used|=1u<<w;
                pairs[w].hi=pool[w];pairs[w].lo=*ru;placed=1;
            }
            if(!placed) {
                snprintf(why,whylen,"WINNERS_RUNNERS_DRAW: no feasible draw");
                return 0;
            }
        }
        *np=groups;
        return 1;
    }
    case EXP_CE_PAIR_CROSS_GROUPS: {
        /* pool is rank-major: winners W[0..G), runners-up R[0..G) */
        const uint32_t groups=m/2u;
        if(groups<2u || (groups&1u)) {
            snprintf(why,whylen,"CROSS_GROUPS needs an even number of groups "
                     "and 2 qualifiers each");
            return 0;
        }
        for(i=0;i<groups;++i) {
            const uint32_t other=i^1u;
            if(pool[i].rank!=1u || pool[groups+other].rank!=2u) {
                snprintf(why,whylen,"CROSS_GROUPS: qualifiers not 1st/2nd");
                return 0;
            }
            pairs[i].hi=pool[i];pairs[i].lo=pool[groups+other];
        }
        return 1;
    }
    default:
        snprintf(why,whylen,"knockout pairing %u unsupported",(unsigned)ph->pairing);
        return 0;
    }
}
/* "home_by": place of a club in the order the rule names (lower = better) */
static uint32_t home_by_place(const ExpCePhaseDef *ph,const ExpCeEdition *e,ExpandedClubKey c)
{
    uint32_t i,q;
    if(ph->home_entry_seed) {
        for(i=0u;i<e->nentrants;++i)
            if(ExpandedClubKey_Equal(e->entrants[i].club,c))return e->entrants[i].seed;
        return UINT32_MAX;
    }
    for(i=0u;i<s_ce.neds;++i) {
        const ExpCeEdition *o=&s_ce.eds[i];
        if(o->key.competition.stable_competition!=ph->home_rank_comp || (uint32_t)o->year+1u!=e->year)continue;
        for(q=0u;q<o->ninterim;++q)if(o->interim_order[q]==c.stable_club)return q+1u;
    }
    return UINT32_MAX;
}
static void apply_home_by(const ExpCeDef *d,const ExpCeEdition *e,uint32_t phase,KoPair *pairs,uint32_t np)
{
    const ExpCePhaseDef *ph=&d->phases[phase];
    uint32_t i;
    if(!ph->home_entry_seed && !ph->home_rank_comp)return;
    for(i=0u;i<np;++i)
        if(home_by_place(ph,e,pairs[i].lo.club)<home_by_place(ph,e,pairs[i].hi.club)) {
            const ExpCeEntrant y=pairs[i].hi;pairs[i].hi=pairs[i].lo;pairs[i].lo=y;
        }
}
static int ko_pairs(const ExpCeDef *d,const ExpCeEdition *e,uint32_t phase,
                    ExpCeEntrant *ent,uint32_t n,KoPair *pairs,uint32_t *np,
                    char *why,size_t whylen)
{
    if(!fifa_seed_entrants(d,e,phase,ent,n,why,whylen) ||
       !ko_pairs_raw(d,e,phase,ent,n,pairs,np,why,whylen))return 0;
    apply_host_rule(d,e,phase,pairs,*np);
    apply_home_by(d,e,phase,pairs,*np);
    return 1;
}
/* v00.13.357 the registry the phase is being generated for (draw readers) */
static const ExpandedUniversalRegistry *s_gen_r;
/* the latest edition of `comp` started before `before` */
static const ExpCeEdition *ed_latest_before(uint32_t comp,int32_t before)
{
    const ExpCeEdition *best=NULL;
    uint32_t i;
    for(i=0;i<s_ce.neds;++i) {
        const ExpCeEdition *o=&s_ce.eds[i];
        if(o->key.competition.stable_competition!=comp || o->key.start_day>=before)continue;
        if(!best || o->key.start_day>best->key.start_day)best=o;
    }
    return best;
}
/* the two sides (leg 0) of tie `tie` of KO phase `phase` of edition o */
static int ko_tie_sides(const ExpandedUniversalRegistry *r,const ExpCeEdition *o,uint32_t phase,
                        uint32_t tie,ExpandedClubKey *a,ExpandedClubKey *b)
{
    uint32_t i;
    if(!r || !o)return 0;
    for(i=0;i<r->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        if(!ExpandedEditionKey_Equal(f->key.edition,o->key) ||
           f->key.stage!=EXP_CE_STAGE(phase,EXP_CE_KO_GROUP) || f->key.tie!=tie || f->key.leg!=0u)continue;
        *a=f->home;*b=f->away;
        return 1;
    }
    return 0;
}
static int constrained_draw(const ExpCeDef *d,const ExpCeEdition *e,uint32_t phase,
                            ExpCeEntrant *ent,uint32_t n,
                            ExpandedClubKey groups[EXP_CE_MAX_GROUPS][EXP_CE_MAX_ENTRANTS],
                            uint32_t *size,char *why,size_t whylen)
{
    const ExpCeGroupSpec *gs=&s_gspec[d->phases[phase].gspec-1u];
    ExpDrawItem it[EXP_DRAW_MAX_ITEMS];
    ExpandedClubKey key[EXP_DRAW_MAX_ITEMS];
    uint32_t order[EXP_DRAW_MAX_ITEMS],ni=0u,i,j,p,start=0u;
    uint8_t gof[EXP_DRAW_MAX_ITEMS];
    uint64_t seed=draw_seed(e,phase);
    int rr;
    if(n>EXP_DRAW_MAX_ITEMS){snprintf(why,whylen,"draw: too many entrants");return 0;}
    for(i=1u;i<n;++i) {           /* by seed (access ranking) */
        const ExpCeEntrant x=ent[i];
        j=i;
        while(j && ent[j-1u].seed>x.seed){ent[j]=ent[j-1u];--j;}
        ent[j]=x;
    }
    memset(it,0,sizeof it);
    if(gs->nmand || gs->nbest || gs->pot1_auto) {
        /* pot 1 policy (user-approved EURO 2020/24 compatible adaptation):
         * mandatory teams present, then the best of `best` if none of them is
         * in pot 1 by rank, then the best remaining by rank; next pots by rank */
        ExpCeEntrant tmp[EXP_CE_MAX_ENTRANTS];
        uint8_t used[EXP_CE_MAX_ENTRANTS]={0};
        uint32_t m=0u,q,want=gs->pot_size[0];
        int bestin=0;
        uint32_t mand[12];const uint32_t nm=mand_list(d,e,gs,mand);
        for(q=0;q<nm;++q)for(i=0;i<n;++i)
            if(!used[i] && ent[i].club.stable_club==mand[q] && m<want){tmp[m++]=ent[i];used[i]=1u;}
        for(i=0;i<n && !bestin;++i)
            for(q=0;q<gs->nbest;++q)if(ent[i].club.stable_club==gs->best[q] && used[i])bestin=1;
        {   uint32_t room=want-m,cnt=0u;   /* would a `best` team reach pot 1 by rank? */
            for(i=0;i<n && cnt<room;++i){if(used[i])continue;
                for(q=0;q<gs->nbest;++q)if(ent[i].club.stable_club==gs->best[q])bestin=1;
                ++cnt;}
        }
        if(!bestin)
            for(i=0;i<n && !bestin;++i)
                for(q=0;q<gs->nbest;++q)
                    if(!used[i] && ent[i].club.stable_club==gs->best[q] && m<want){tmp[m++]=ent[i];used[i]=1u;bestin=1;break;}
        for(i=0;i<n;++i)if(!used[i]){tmp[m++]=ent[i];used[i]=1u;}
        memcpy(ent,tmp,(size_t)n*sizeof *ent);
    }
    for(i=0;i<n;++i) {
        uint32_t acc=0u,pi=0u;
        for(p=0;p<gs->draw.npots;++p){acc+=gs->pot_size[p];if(i<acc){pi=p;break;}}
        if(i>=acc && p==gs->draw.npots){snprintf(why,whylen,"draw: pots smaller than entrants");return 0;}
        it[ni].ids[0]=ent[i].club.stable_club;it[ni].nids=1u;it[ni].pot=(uint8_t)pi;
        {   uint32_t q;   /* fixed group of a listed team (e.g. host) */
            for(q=0;q<gs->nfixed;++q)if(gs->fixed_team[q]==ent[i].club.stable_club)it[ni].allowed=1u<<gs->fixed_group[q];
        }
        key[ni]=ent[i].club;
        ++ni;
    }
    /* placeholders: both teams of a KO tie of another competition become WIN
     * and LOSE items carrying both identities (constraint propagation) */
    for(p=0;p<gs->nph;++p) {
        const ExpCeEdition *o=ed_latest_before(gs->ph_comp[p],e->key.start_day);
        ExpandedClubKey a,b;
        uint32_t ia=ni,ib=ni;
        if(!o || !ko_tie_sides(s_gen_r,o,gs->ph_phase[p],gs->ph_tie[p],&a,&b)) {
            snprintf(why,whylen,"draw: placeholder tie %u of %lu not drawn yet",
                     (unsigned)gs->ph_tie[p],(unsigned long)gs->ph_comp[p]);
            return 0;
        }
        for(i=0;i<ni;++i){if(ExpandedClubKey_Equal(key[i],a))ia=i;if(ExpandedClubKey_Equal(key[i],b))ib=i;}
        if(ia==ni || ib==ni){snprintf(why,whylen,"draw: placeholder team not an entrant");return 0;}
        it[ia].ids[0]=a.stable_club;it[ia].ids[1]=b.stable_club;it[ia].nids=2u;it[ia].tags|=gs->win_tag;
        it[ib].ids[0]=a.stable_club;it[ib].ids[1]=b.stable_club;it[ib].nids=2u;it[ib].tags|=gs->lose_tag;
        key[ia]=(ExpandedClubKey){e->key.competition.world,EXP_CE_PH_ID(d->phases[phase].gspec,p,0u),a.kind};
        key[ib]=(ExpandedClubKey){e->key.competition.world,EXP_CE_PH_ID(d->phases[phase].gspec,p,1u),a.kind};
    }
    for(p=0;p<gs->ncommit;++p) {   /* teams busy in another competition's KO phase */
        const ExpCeEdition *o=ed_latest_before(gs->commit_comp[p],e->key.start_day);
        uint32_t t;
        if(!o)continue;
        for(t=1u;t<=32u;++t) {
            ExpandedClubKey a,b;
            if(!ko_tie_sides(s_gen_r,o,gs->commit_phase[p],t,&a,&b))break;
            for(i=0;i<ni;++i)
                if(it[i].nids==1u && (it[i].ids[0]==a.stable_club || it[i].ids[0]==b.stable_club))
                    it[i].tags|=gs->commit_tag;
        }
    }
    /* drawing order: pot by pot, CE deterministic order inside the pot */
    for(p=0;p<gs->draw.npots;++p) {
        const uint32_t k0=start;
        for(i=0;i<ni;++i)if(it[i].pot==p)order[start++]=i;
        for(i=start-k0;i>1u;--i) {
            const uint32_t jj=(uint32_t)(draw_next(&seed)%i),t=order[k0+i-1u];
            order[k0+i-1u]=order[k0+jj];order[k0+jj]=t;
        }
    }
    {   ExpDrawSpec dr=gs->draw;
        for(p=0;p<dr.nmax;++p) {
            if(dr.max_v[p]==255u) {
                uint32_t cnt=0u,q;
                for(i=0u;i<n;++i)for(q=0u;q<dr.max_n[p];++q)if(ent[i].club.stable_club==dr.maxset[p][q])++cnt;
                dr.max_v[p]=(uint8_t)(dr.ngroups?(cnt+dr.ngroups-1u)/dr.ngroups:cnt);
                if(!dr.max_v[p])dr.max_v[p]=1u;
            }
        }
        rr=ExpDraw_Run(&dr,it,ni,order,gof,why,(unsigned)whylen);
    }
    if(rr!=1)return 0;
    memset(size,0,EXP_CE_MAX_GROUPS*sizeof *size);
    for(p=0;p<gs->draw.npots;++p)          /* slot order = pot order */
        for(i=0;i<ni;++i)if(it[i].pot==p)groups[gof[i]][size[gof[i]]++]=key[i];
    if(gs->nfixed || gs->slot1_pot) {      /* positions: fixed slots, pot-1 team in slot 1, rest drawn */
        uint32_t g;
        for(g=0;g<gs->ngroups;++g) {
            ExpandedClubKey pos[16];uint8_t taken[16]={0};
            ExpandedClubKey rest[16];uint32_t nrest=0u,s2,q;
            for(s2=0;s2<size[g];++s2) {
                const ExpandedClubKey c=groups[g][s2];
                int placed=0;
                for(q=0;q<gs->nfixed;++q)
                    if(gs->fixed_team[q]==c.stable_club && gs->fixed_slot[q]<size[g] && !taken[gs->fixed_slot[q]]){
                        pos[gs->fixed_slot[q]]=c;taken[gs->fixed_slot[q]]=1u;placed=1;}
                if(!placed)rest[nrest++]=c;
            }
            if(gs->slot1_pot && !taken[0])         /* the pot-1 team (first in pot order) */
                for(q=0;q<nrest;++q) {
                    uint32_t it2;
                    for(it2=0;it2<ni;++it2)
                        if(ExpandedClubKey_Equal(key[it2],rest[q]) && it[it2].pot==gs->slot1_pot-1u) {
                            pos[0]=rest[q];taken[0]=1u;rest[q]=rest[--nrest];q=nrest;break;}
                }
            for(q=nrest;q>1u;--q){const uint32_t jj=(uint32_t)(draw_next(&seed)%q);const ExpandedClubKey t2=rest[q-1u];rest[q-1u]=rest[jj];rest[jj]=t2;}
            for(s2=0,q=0;s2<size[g];++s2)if(!taken[s2])pos[s2]=rest[q++];
            memcpy(groups[g],pos,size[g]*sizeof pos[0]);
        }
    }
    if(gs->committed_last)                 /* a committed item takes the last slot */
        for(i=0;i<ni;++i) {
            uint32_t g=gof[i],s2;
            if(!(it[i].tags&gs->commit_tag) || (it[i].tags&gs->win_tag))continue;
            for(s2=0;s2<size[g];++s2)if(ExpandedClubKey_Equal(groups[g][s2],key[i]))break;
            for(;s2+1u<size[g];++s2)groups[g][s2]=groups[g][s2+1u];
            groups[g][size[g]-1u]=key[i];
        }
    return 1;
}
/* ---- v00.13.358 early group draw with play-off placeholders (generic) ----
 * The group phase `phase` (CONSTRAINED_POTS, entrants QUALIFIED) is drawn on
 * its early_draw day although the play-off winners are unknown: the known
 * teams (allocation direct + reserved) are drawn into the pots by rank with
 * the pot-1 policy and the fixed (designated) groups/slots; each play-off
 * tie/path is a placeholder in `placeholder_pot`. If every possible winner
 * with a designated group can be served (designated groups <= placeholders),
 * the placeholder slots of those groups are RESERVED (conditional
 * assignment); otherwise the placeholder pot is DEFERRED and drawn once
 * after the play-offs (supplementary draw). Positions are drawn now; a
 * placeholder never takes slot 1. Nothing is materialised until resolved. */
static int po_candidates(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e,
                         uint32_t cand[8][4],uint32_t *ncand,uint32_t *nph)
{
    const ExpCeAllocSpec *s=&s_alloc[d->alloc-1u];
    AllocResult A;
    uint32_t t,np=0u;
    if(!alloc_compute(d,e,&A))return 0;
    if(s->two_leg_variants&(1u<<A.nres)) {
        const uint32_t nt=ko_ties(r,e->key,s->po_ties_phase);
        for(t=1u;t<=nt && np<8u;++t) {
            ExpandedClubKey a,b;
            if(!ko_tie_sides(r,e,s->po_ties_phase,t,&a,&b))return 0;
            cand[np][0]=a.stable_club;cand[np][1]=b.stable_club;ncand[np++]=2u;
        }
    } else {
        const uint32_t sp=s->po_paths_phase?s->po_paths_phase-1u:0u,nt=ko_ties(r,e->key,sp);
        for(t=1u;t+1u<=nt && np<8u;t+=2u) {
            ExpandedClubKey a,b,c2,d2;
            if(!ko_tie_sides(r,e,sp,t,&a,&b) || !ko_tie_sides(r,e,sp,t+1u,&c2,&d2))return 0;
            cand[np][0]=a.stable_club;cand[np][1]=b.stable_club;cand[np][2]=c2.stable_club;cand[np][3]=d2.stable_club;
            ncand[np++]=4u;
        }
    }
    *nph=np;
    return np>0u && np==(s->size_by_reserved[A.nres]/(s->two_leg_variants&(1u<<A.nres)?2u:4u));
}
static int fixed_group_of(const ExpCeGroupSpec *gs,uint32_t club)
{uint32_t q;for(q=0;q<gs->nfixed;++q)if(gs->fixed_team[q]==club)return gs->fixed_group[q];return -1;}
static int early_draw(const ExpandedUniversalRegistry *r,const ExpCeDef *d,ExpCeEdition *e,uint32_t phase,char *why,size_t wl)
{
    const ExpCeGroupSpec *gs=&s_gspec[d->phases[phase].gspec-1u];
    AllocResult A;
    ExpCeEntrant known[EXP_CE_MAX_ENTRANTS];
    uint32_t cand[8][4],ncand[8],nph=0u,nk=0u,i,q,G=gs->ngroups,ppot=gs->placeholder_pot?gs->placeholder_pot-1u:3u;
    uint32_t pot_of[EXP_CE_MAX_ENTRANTS],members[EXP_CE_MAX_GROUPS][6],nmem[EXP_CE_MAX_GROUPS]={0};
    uint32_t dmask=0u,rmask=0u,npot4known;
    uint64_t seed=draw_seed(e,phase)^UINT64_C(0xEA7D);
    ExpDrawSpec ds;ExpDrawItem it[EXP_DRAW_MAX_ITEMS];uint32_t ord[EXP_DRAW_MAX_ITEMS];uint8_t gof[EXP_DRAW_MAX_ITEMS];
    char dw[96];
    if(!alloc_compute(d,e,&A) || !po_candidates(r,d,e,cand,ncand,&nph))return 0;   /* not ready */
    for(i=0;i<A.ndirect;++i)known[nk++]=(ExpCeEntrant){A.direct[i],0,0,0,0,0,0,0};
    for(i=0;i<A.nres;++i)known[nk++]=(ExpCeEntrant){A.res[i],0,0,0,0,0,0,0};
    for(i=0;i<A.nauto;++i)known[nk++]=(ExpCeEntrant){A.autoq[i],0,0,0,0,0,0,0};
    for(i=0;i<nk;++i)known[i].seed=(uint8_t)ce_interim_rank(NULL,e->key,known[i].club);
    if(G>EXP_CE_MAX_GROUPS || gs->draw.npots!=4u || nk+nph!=G*4u){snprintf(why,wl,"early draw: %lu known + %lu placeholders",(unsigned long)nk,(unsigned long)nph);return -1;}
    for(i=1u;i<nk;++i){const ExpCeEntrant x=known[i];q=i;while(q && known[q-1u].seed>x.seed){known[q]=known[q-1u];--q;}known[q]=x;}
    {   /* pot-1 policy over the KNOWN teams only (never a placeholder) */
        ExpCeEntrant tmp[EXP_CE_MAX_ENTRANTS];uint8_t used[EXP_CE_MAX_ENTRANTS]={0};uint32_t m=0u,want=gs->pot_size[0];int bestin=0;
        uint32_t mand[12];const uint32_t nm=mand_list(d,e,gs,mand);
        for(q=0;q<nm;++q)for(i=0;i<nk;++i)if(!used[i] && known[i].club.stable_club==mand[q] && m<want){tmp[m++]=known[i];used[i]=1u;}
        {uint32_t room=want-m,cnt=0u;for(i=0;i<nk && cnt<room;++i){if(used[i])continue;for(q=0;q<gs->nbest;++q)if(known[i].club.stable_club==gs->best[q])bestin=1;++cnt;}}
        for(i=0;i<nk && !bestin;++i)for(q=0;q<gs->nbest;++q)if(known[i].club.stable_club==gs->best[q] && m<want && !used[i]){tmp[m++]=known[i];used[i]=1u;bestin=1;break;}
        for(i=0;i<nk;++i)if(!used[i]){tmp[m++]=known[i];used[i]=1u;}
        memcpy(known,tmp,nk*sizeof *known);
    }
    for(i=0;i<nk;++i)pot_of[i]=i/G<3u?i/G:3u;
    npot4known=G-nph;
    (void)npot4known;(void)ppot;(void)gof;
    if(ppot!=3u){snprintf(why,wl,"early draw: placeholders supported in pot 4 only");return -1;}
    /* pots 1..3: definitive draw (designated groups for qualified teams) */
    memset(&ds,0,sizeof ds);memset(it,0,sizeof it);
    ds.ngroups=(uint8_t)G;for(i=0;i<G;++i)ds.group_size[i]=3u;
    ds.npots=3u;ds.one_per_pot=1u;
    {   uint32_t n3=0u,p;
        for(p=0;p<3u;++p){const uint32_t k0=n3;
            for(i=0;i<nk;++i)if(pot_of[i]==p){int fg=fixed_group_of(gs,known[i].club.stable_club);
                it[i].ids[0]=known[i].club.stable_club;it[i].nids=1u;it[i].pot=(uint8_t)p;it[i].allowed=fg>=0?1u<<fg:0u;ord[n3++]=i;}
            for(i=n3-k0;i>1u;--i){const uint32_t j=(uint32_t)(draw_next(&seed)%i),t=ord[k0+i-1u];ord[k0+i-1u]=ord[k0+j];ord[k0+j]=t;}
        }
        if(n3!=G*3u){snprintf(why,wl,"early draw: pots 1-3 incomplete");return -1;}
        {   /* draw on the first G*3 items: re-index into a compact array */
            ExpDrawItem it3[EXP_DRAW_MAX_ITEMS];uint32_t map[EXP_DRAW_MAX_ITEMS],o3[EXP_DRAW_MAX_ITEMS];uint8_t g3[EXP_DRAW_MAX_ITEMS];
            for(i=0;i<n3;++i){it3[i]=it[ord[i]];map[i]=ord[i];o3[i]=i;}
            if(ExpDraw_Run(&ds,it3,n3,o3,g3,dw,sizeof dw)!=1){snprintf(why,wl,"early draw pots 1-3: %.70s",dw);return -1;}
            for(i=0;i<n3;++i){gof[map[i]]=g3[i];members[g3[i]][nmem[g3[i]]++]=map[i];}
        }
    }
    /* designated groups of the possible play-off winners */
    for(i=0;i<nph;++i)for(q=0;q<ncand[i];++q){int fg=fixed_group_of(gs,cand[i][q]);if(fg>=0)dmask|=1u<<fg;}
    {   uint32_t pc=0u,b;for(b=0;b<G;++b)if(dmask&(1u<<b))++pc;
        if(pc<=nph) {
            /* conditional: reserve the designated groups (+ drawn extra groups) for the placeholders */
            uint32_t free_g[EXP_CE_MAX_GROUPS],nf=0u,need=nph-pc,k4[8],nk4=0u;
            rmask=dmask;
            for(i=0;i<nk;++i)if(pot_of[i]==3u){int fg=fixed_group_of(gs,known[i].club.stable_club);
                if(fg>=0 && (rmask&(1u<<fg))){snprintf(why,wl,"early draw: designated group taken");return -1;}
                k4[nk4++]=i;}
            for(b=0;b<G;++b)if(!(rmask&(1u<<b)))free_g[nf++]=b;
            /* known pot-4 teams with a fixed group keep it */
            for(q=0;q<nk4;++q){int fg=fixed_group_of(gs,known[k4[q]].club.stable_club);
                if(fg>=0){gof[k4[q]]=(uint8_t)fg;members[fg][nmem[fg]++]=k4[q];
                    for(b=0;b<nf;++b)if(free_g[b]==(uint32_t)fg){free_g[b]=free_g[--nf];break;}}}
            for(b=nf;b>1u;--b){const uint32_t j=(uint32_t)(draw_next(&seed)%b),t=free_g[b-1u];free_g[b-1u]=free_g[j];free_g[j]=t;}
            for(b=0;b<need;++b)rmask|=1u<<free_g[nf-1u-b];
            nf-=need;
            for(q=0,b=0;q<nk4;++q){if(fixed_group_of(gs,known[k4[q]].club.stable_club)>=0)continue;
                if(b>=nf){snprintf(why,wl,"early draw: pot 4 does not fit");return -1;}
                gof[k4[q]]=(uint8_t)free_g[b];members[free_g[b]][nmem[free_g[b]]++]=k4[q];++b;}
            e->edraw_mode=2u;
        } else {
            /* supplementary draw after the play-offs, ONLY for the designated groups:
             * the known pot-4 teams fill the other groups definitively now
             * (keep every compatible definitive assignment) */
            uint32_t ng[EXP_CE_MAX_GROUPS],nn=0u,k4[8],nk4=0u;
            for(b=0;b<G;++b)if(!(dmask&(1u<<b)))ng[nn++]=b;
            for(i=0;i<nk;++i)if(pot_of[i]==3u)k4[nk4++]=i;
            for(q=0;q<nk4;++q) {                         /* a qualified designated team: its own group */
                const int fg=fixed_group_of(gs,known[k4[q]].club.stable_club);
                uint32_t z;
                if(fg<0)continue;
                if(dmask&(1u<<fg)){snprintf(why,wl,"early draw: designated group %d claimed twice",fg+1);return -1;}
                gof[k4[q]]=(uint8_t)fg;members[fg][nmem[fg]++]=k4[q];
                for(z=0;z<nn;++z)if(ng[z]==(uint32_t)fg){ng[z]=ng[--nn];break;}
            }
            for(b=nk4;b>1u;--b){const uint32_t j=(uint32_t)(draw_next(&seed)%b),t=k4[b-1u];k4[b-1u]=k4[j];k4[j]=t;}
            for(q=0,b=0;q<nk4 && b<nn;++q) {
                const int fg=fixed_group_of(gs,known[k4[q]].club.stable_club);
                if(fg>=0)continue;                      /* already in its designated group */
                gof[k4[q]]=(uint8_t)ng[b];members[ng[b]][nmem[ng[b]]++]=k4[q];++b;
            }
            e->edraw_mode=3u;
        }
    }
    /* positions: fixed slots, pot-1 at slot 1, the rest (incl. the pot-4 marker) drawn */
    e->edraw_phase=(uint8_t)phase;e->edraw_groups=(uint8_t)G;e->edraw_slots=4u;
    for(i=0;i<G;++i) {
        uint32_t pos[6]={0},taken[6]={0},rest[6],nr2=0u,s2,haspot4=0u;
        for(q=0;q<nmem[i];++q) {
            const uint32_t c=known[members[i][q]].club.stable_club;
            uint32_t z;int placed=0;
            for(z=0;z<gs->nfixed;++z)if(gs->fixed_team[z]==c && gs->fixed_group[z]==i && gs->fixed_slot[z]<4u && !taken[gs->fixed_slot[z]]){
                pos[gs->fixed_slot[z]]=c;taken[gs->fixed_slot[z]]=1u;placed=1;}
            if(pot_of[members[i][q]]==3u)haspot4=1u;
            if(!placed)rest[nr2++]=c;
        }
        if(!haspot4)rest[nr2++]=e->edraw_mode==2u?EXP_CE_EDRAW_RESERVED:EXP_CE_EDRAW_DEFERRED;
        if(!taken[0])for(q=0;q<nr2;++q){uint32_t z;for(z=0;z<nk;++z)
            if(known[z].club.stable_club==rest[q] && pot_of[z]==0u){pos[0]=rest[q];taken[0]=1u;rest[q]=rest[--nr2];q=nr2;break;}}
        if(!taken[0]){snprintf(why,wl,"early draw: group %lu without a slot-1 team",(unsigned long)i+1u);return -1;}
        for(q=nr2;q>1u;--q){const uint32_t j=(uint32_t)(draw_next(&seed)%q),t=rest[q-1u];rest[q-1u]=rest[j];rest[j]=t;}
        for(s2=0,q=0;s2<4u;++s2)if(!taken[s2])pos[s2]=rest[q++];
        for(s2=0;s2<4u;++s2)e->edraw_slot[i][s2]=pos[s2];
    }
    (void)rmask;
    return 1;
}
/* after the play-offs: resolve the stored early draw into club groups (slot order) */
static int stored_draw_groups(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e,uint32_t phase,
                              ExpandedClubKey groups[EXP_CE_MAX_GROUPS][EXP_CE_MAX_ENTRANTS],uint32_t *size,char *why,size_t wl)
{
    const ExpCeGroupSpec *gs=&s_gspec[d->phases[phase].gspec-1u];
    const ExpCeAllocSpec *s=&s_alloc[d->alloc-1u];
    AllocResult A;
    uint32_t win[8],nph=0u,i,q,g,s2;
    uint32_t cand[8][4],ncand[8];
    if(!alloc_compute(d,e,&A) || !po_candidates(r,d,e,cand,ncand,&nph))return 0;
    for(i=0;i<nph;++i) {               /* winners of the ties / path finals, in order */
        const uint32_t p=(s->two_leg_variants&(1u<<A.nres))?s->po_ties_phase:s->po_paths_phase;
        ExpandedClubKey w,l;
        if(ExpCeTie_Resolve(r,e->key,EXP_CE_STAGE(p,EXP_CE_KO_GROUP),i+1u,&d->phases[p].match,&w,&l)!=EXP_CE_TIE_DECIDED)return 0;
        win[i]=w.stable_club;
    }
    memset(size,0,EXP_CE_MAX_GROUPS*sizeof *size);
    {   uint32_t slot_of[EXP_CE_MAX_GROUPS];   /* group -> placeholder slot index */
        uint32_t dest[8];int used_g[EXP_CE_MAX_GROUPS]={0};
        for(g=0;g<e->edraw_groups;++g){slot_of[g]=0xFFu;for(s2=0;s2<e->edraw_slots;++s2)
            if(e->edraw_slot[g][s2]==EXP_CE_EDRAW_RESERVED || e->edraw_slot[g][s2]==EXP_CE_EDRAW_DEFERRED)slot_of[g]=s2;}
        if(e->edraw_mode==2u) {        /* designated winners first, then the others in placeholder order */
            for(i=0;i<nph;++i){int fg=fixed_group_of(gs,win[i]);dest[i]=0xFFu;
                if(fg>=0){if(slot_of[fg]==0xFFu || used_g[fg]){snprintf(why,wl,"early draw: designated group %d not reserved",fg+1);return -1;}
                    dest[i]=(uint32_t)fg;used_g[fg]=1;}}
            for(i=0;i<nph;++i)if(dest[i]==0xFFu){for(g=0;g<e->edraw_groups;++g)if(slot_of[g]!=0xFFu && !used_g[g])break;
                if(g==e->edraw_groups){snprintf(why,wl,"early draw: no reserved group left");return -1;}
                dest[i]=g;used_g[g]=1;}
        } else {                        /* supplementary draw: deferred pot of known pot-4 teams + winners */
            ExpDrawSpec ds;ExpDrawItem it[16];uint32_t ord[16],pool[16],np2=0u,deferred_g[EXP_CE_MAX_GROUPS],nd=0u;uint8_t gof[16];char dw[96];
            uint64_t seed=draw_seed(e,phase)^UINT64_C(0x5099);
            for(g=0;g<e->edraw_groups;++g)if(slot_of[g]!=0xFFu)deferred_g[nd++]=g;
            for(i=0;i<A.ndirect+A.nres;++i){const uint32_t c=i<A.ndirect?A.direct[i].stable_club:A.res[i-A.ndirect].stable_club;int in=0;
                for(g=0;g<e->edraw_groups && !in;++g)for(s2=0;s2<e->edraw_slots;++s2)if(e->edraw_slot[g][s2]==c)in=1;
                if(!in)pool[np2++]=c;}
            for(i=0;i<nph;++i)pool[np2++]=win[i];
            if(np2!=nd){snprintf(why,wl,"supplementary draw: %lu teams for %lu slots",(unsigned long)np2,(unsigned long)nd);return -1;}
            memset(&ds,0,sizeof ds);memset(it,0,sizeof it);
            ds.ngroups=(uint8_t)nd;for(i=0;i<nd;++i)ds.group_size[i]=1u;ds.npots=1u;
            for(i=0;i<np2;++i){int fg=fixed_group_of(gs,pool[i]);it[i].ids[0]=pool[i];it[i].nids=1u;
                if(fg>=0)for(q=0;q<nd;++q)if(deferred_g[q]==(uint32_t)fg)it[i].allowed=1u<<q;
                if(fg>=0 && !it[i].allowed){snprintf(why,wl,"supplementary draw: designated group %d not deferred",fg+1);return -1;}
                ord[i]=i;}
            for(i=np2;i>1u;--i){const uint32_t j=(uint32_t)(draw_next(&seed)%i),t=ord[i-1u];ord[i-1u]=ord[j];ord[j]=t;}
            if(ExpDraw_Run(&ds,it,np2,ord,gof,dw,sizeof dw)!=1){snprintf(why,wl,"supplementary draw: %.70s",dw);return -1;}
            /* store the outcome in the slots (persisted: CONTINUE never redraws) */
            for(i=0;i<np2;++i)((ExpCeEdition *)e)->edraw_slot[deferred_g[gof[i]]][slot_of[deferred_g[gof[i]]]]=pool[i];
            for(i=0;i<nph;++i)dest[i]=0xFFFFu;   /* already placed */
            fprintf(stderr,"[ce-engine] SUPPLEMENTARY_DRAW competition=%lu edition=%ld slots=%lu\n",
                    (unsigned long)d->id,(long)e->key.start_day,(unsigned long)nd);
        }
        for(i=0;i<nph;++i)if(dest[i]<EXP_CE_MAX_GROUPS)
            ((ExpCeEdition *)e)->edraw_slot[dest[i]][slot_of[dest[i]]]=win[i];
    }
    for(g=0;g<e->edraw_groups;++g) {
        for(s2=0;s2<e->edraw_slots;++s2) {
            const uint32_t c=e->edraw_slot[g][s2];
            if(c==EXP_CE_EDRAW_RESERVED || c==EXP_CE_EDRAW_DEFERRED){snprintf(why,wl,"early draw: unresolved slot");return -1;}
            groups[g][size[g]++]=(ExpandedClubKey){e->key.competition.world,c,e->participant_kind};
        }
    }
    ((ExpCeEdition *)e)->edraw_mode=1u;
    return 1;
}
/* Phase "zone_groups" (see the header). 1 ok, 0 = blocked (why). */
static int zone_groups(const ExpCeDef *d,uint32_t phase,const ExpCeEntrant *ent,uint32_t n,
                       ExpandedClubKey groups[EXP_CE_MAX_GROUPS][EXP_CE_MAX_ENTRANTS],
                       uint32_t *size,char *why,size_t whylen)
{
    const ExpCePhaseDef *ph=&d->phases[phase];
    const uint32_t z=ph->zone_groups,per_zone=ph->groups/z;
    int32_t lat[EXP_CE_MAX_ENTRANTS],lon[EXP_CE_MAX_ENTRANTS];
    uint32_t of[EXP_CE_MAX_ENTRANTS],list[EXP_CE_MAX_ENTRANTS];
    uint8_t done[EXP_CE_MAX_ENTRANTS]={0};
    uint32_t i,j,k;
    if(!per_zone || ph->groups%z || n>EXP_CE_MAX_ENTRANTS) {
        snprintf(why,whylen,"phase %u: %u groups do not split into %u zones",(unsigned)phase,
                 (unsigned)ph->groups,(unsigned)z);
        return 0;
    }
    for(i=0;i<n;++i)if(!ExpCeGeo_Find(ent[i].club.stable_club,&lat[i],&lon[i])) {
        snprintf(why,whylen,"phase %u: club %lu has no verified location (zone groups)",(unsigned)phase,
                 (unsigned long)ent[i].club.stable_club);
        return 0;
    }
    for(i=0;i<n;++i) {
        uint32_t m=0u,q,best=0u,second=0u;
        int has_best=0,has_second=0;
        if(done[i])continue;
        for(j=i;j<n;++j)if(ent[j].from_competition==ent[i].from_competition){list[m++]=j;done[j]=1u;}
        if(m%ph->groups) {
            snprintf(why,whylen,"phase %u: %lu clubs of one league do not spread over %u groups",(unsigned)phase,
                     (unsigned long)m,(unsigned)ph->groups);
            return 0;
        }
        q=m/ph->groups;
        for(j=1u;j<m;++j) {      /* north first (higher latitude), then west first */
            const uint32_t v=list[j];
            for(k=j;k;--k) {
                const uint32_t u=list[k-1u];
                if(lat[u]>lat[v] || (lat[u]==lat[v] && (lon[u]<lon[v] ||
                   (lon[u]==lon[v] && ent[u].club.stable_club<ent[v].club.stable_club))))break;
                list[k]=u;
            }
            list[k]=v;
        }
        for(j=0;j<m;++j)of[list[j]]=j/q;
        for(j=0;j<m;++j)if(!has_best || ent[list[j]].seed<ent[list[best]].seed){best=j;has_best=1;}
        for(j=0;j<m;++j)if(j!=best && (!has_second || ent[list[j]].seed<ent[list[second]].seed)){second=j;has_second=1;}
        if(has_second && of[list[best]]==of[list[second]]) {
            /* the weaker of the two changes places with the nearest club of the next group of its zone */
            const uint32_t g=of[list[second]],start=g*q,end=start+q;
            uint32_t other=m;
            if(end<m && of[list[end]]/per_zone==g/per_zone)other=end;
            else if(start && of[list[start-1u]]/per_zone==g/per_zone)other=start-1u;
            if(other<m) {
                of[list[second]]=of[list[other]];
                of[list[other]]=g;
            }
        }
    }
    for(i=0;i<n;++i)groups[of[i]][size[of[i]]++]=ent[i].club;
    return 1;
}
static int gspec_later_only(const ExpCePhaseDef *p)
{
    return p->gspec && p->gspec<=s_ngspec && p->gspec<=EXP_CE_GSPEC_MAX && s_gspec_later[p->gspec-1u];
}
static int form_groups(const ExpCeDef *d,const ExpCeEdition *e,uint32_t phase,
                       ExpCeEntrant *ent,uint32_t n,
                       ExpandedClubKey groups[EXP_CE_MAX_GROUPS][EXP_CE_MAX_ENTRANTS],
                       uint32_t *size,char *why,size_t whylen)
{
    const ExpCePhaseDef *ph=&d->phases[phase];
    uint32_t i,g;
    if(!fifa_seed_entrants(d,e,phase,ent,n,why,whylen))return 0;
    memset(size,0,EXP_CE_MAX_GROUPS*sizeof *size);
    if(ph->groups==1u) {
        for(i=0;i<n;++i)groups[0][size[0]++]=ent[i].club;
    } else if(phase && ph->pairing==EXP_CE_PAIR_POTS && e->year==d->first_year &&
              ord_find_phase(d->id,e->year,phase)) {
        /* a later group stage already played before START: the clubs qualified on the
         * pitch, each goes to the group whose listed matches name it */
        const CeOrdSeed *s=ord_find_phase(d->id,e->year,phase);
        for(i=0;i<n;++i) {
            uint32_t k,found=0u;
            for(g=0u;g<s->ngroups && g<ph->groups && !found;++g)
                for(k=0u;k<s->groups[g].rounds*s->groups[g].per_round;++k)
                    if(ExpandedClubKey_Equal(s->groups[g].matches[k].home,ent[i].club) ||
                       ExpandedClubKey_Equal(s->groups[g].matches[k].away,ent[i].club)) {
                        groups[g][size[g]++]=ent[i].club;found=1u;break;
                    }
            if(!found) {
                snprintf(why,whylen,"phase %u: qualified club not in the played groups",(unsigned)phase);
                return 0;
            }
        }
    } else if(ph->pairing==EXP_CE_PAIR_LISTED ||
              (ph->pairing==EXP_CE_PAIR_POTS && e->year==d->first_year &&
               ord_find_phase(d->id,e->year,phase))) {
        /* groups already drawn in reality before START come from the definition */
        for(i=0;i<n;++i) {
            g=ent[i].group;
            if(g<1u || g>ph->groups) {
                snprintf(why,whylen,"phase %u: entrant without listed group",
                         (unsigned)phase);
                return 0;
            }
            groups[g-1u][size[g-1u]++]=ent[i].club;
        }
    } else if(ph->ngslot) {
        /* the regulation fixes every place of every group from the access ranking */
        uint32_t k;
        if(ph->ngslot!=ph->groups || n!=(uint32_t)ph->ngslot*ph->gslot_size) {
            snprintf(why,whylen,"phase %u: %lu entrants do not fill the fixed groups",(unsigned)phase,(unsigned long)n);
            return 0;
        }
        for(g=0u;g<ph->ngslot;++g)for(k=0u;k<ph->gslot_size;++k) {
            for(i=0u;i<n && ent[i].seed!=ph->gslot[g][k];++i){}
            if(i==n) {
                snprintf(why,whylen,"phase %u: no entrant with seed %u",(unsigned)phase,(unsigned)ph->gslot[g][k]);
                return 0;
            }
            groups[g][size[g]++]=ent[i].club;
        }
    } else if(ph->zone_groups) {
        if(!zone_groups(d,phase,ent,n,groups,size,why,whylen))return 0;
    } else if(ph->pairing==EXP_CE_PAIR_CONSTRAINED_POTS && ph->gspec && ph->gspec<=s_ngspec &&
              e->edraw_mode && e->edraw_phase==phase) {
        /* v00.13.358 resolve the early draw (no new draw at CONTINUE) */
        if(stored_draw_groups(s_gen_r,d,e,phase,groups,size,why,whylen)!=1)return 0;
        return 1;
    } else if(ph->pairing==EXP_CE_PAIR_CONSTRAINED_POTS && ph->gspec && ph->gspec<=s_ngspec) {
        if(!constrained_draw(d,e,phase,ent,n,groups,size,why,whylen))return 0;
    } else if(ph->pairing==EXP_CE_PAIR_BANDED_POTS) {
        /* v00.13.355: bands of band_size entrants by seed (access list), band b
         * -> groups b*band_groups.. ; pots of band_groups*per_group, each drawn
         * per_group to every group of the band (CE deterministic draw) */
        const uint32_t bs=ph->band_size,bg=ph->band_groups,pg=ph->band_per_group?ph->band_per_group:1u;
        uint64_t seed=draw_seed(e,phase);
        uint32_t b,pot;
        if(!bs || !bg || bs!=bg*pg*(bs/(bg*pg)) || n%bs || (n/bs)*bg!=ph->groups) {
            snprintf(why,whylen,"phase %u: %lu entrants do not fit bands %u/%u/%u",
                     (unsigned)phase,(unsigned long)n,(unsigned)bs,(unsigned)bg,(unsigned)pg);
            return 0;
        }
        for(i=1u;i<n;++i) {      /* by seed (access-list rank) */
            const ExpCeEntrant x=ent[i];
            uint32_t j=i;
            while(j && ent[j-1u].seed>x.seed){ent[j]=ent[j-1u];--j;}
            ent[j]=x;
        }
        for(b=0;b<n/bs;++b)
            for(pot=0;pot<bs/(bg*pg);++pot) {
                ExpCeEntrant *pe=ent+b*bs+pot*bg*pg;
                draw_shuffle(pe,bg*pg,&seed);
                for(i=0;i<bg*pg;++i)groups[b*bg+i/pg][size[b*bg+i/pg]++]=pe[i].club;
            }
    } else if(ph->pairing==EXP_CE_PAIR_POTS && ph->ncross) {
        /* drawn groups of equal size with each rival pair in two different groups */
        uint64_t seed=draw_seed(e,phase);
        const uint32_t cap=n/ph->groups;
        uint8_t used[EXP_CE_MAX_ENTRANTS]={0};
        uint32_t k,q,side;
        if(n%ph->groups) {
            snprintf(why,whylen,"phase %u: %lu entrants not divisible by %u groups",
                     (unsigned)phase,(unsigned long)n,(unsigned)ph->groups);
            return 0;
        }
        draw_shuffle(ent,n,&seed);
        for(k=0u;k<ph->ncross;++k) {
            uint32_t at[2]={n,n},first=EXP_CE_MAX_GROUPS,second=EXP_CE_MAX_GROUPS;
            for(i=0u;i<n;++i)for(side=0u;side<2u;++side)
                if(ent[i].club.stable_club==ph->cross[k][side])at[side]=i;
            /* Balance intact derby pairs first. Single replacements fill
             * the spaces left afterwards, keeping inter-group opponents available. */
            if(at[0]==n || at[1]==n)continue;
            /* The two groups with most room; ties follow the shuffled entrant order. */
            for(q=0u;q<ph->groups;++q) {
                g=(uint32_t)((q+at[0]+at[1])%ph->groups);
                if(size[g]>=cap)continue;
                if(first==EXP_CE_MAX_GROUPS || size[g]<size[first]){second=first;first=g;}
                else if(second==EXP_CE_MAX_GROUPS || size[g]<size[second])second=g;
            }
            for(side=0u;side<2u;++side) {
                g=side?second:first;
                if(g==EXP_CE_MAX_GROUPS) {
                    snprintf(why,whylen,"phase %u: rivals cannot be separated",(unsigned)phase);
                    return 0;
                }
                groups[g][size[g]++]=ent[at[side]].club;used[at[side]]=1u;
            }
        }
        for(i=0u,g=0u;i<n;++i) {
            if(used[i])continue;
            while(g<ph->groups && size[g]>=cap)++g;
            if(g==ph->groups)return 0;
            groups[g][size[g]++]=ent[i].club;
        }
    } else if(ph->pairing==EXP_CE_PAIR_POTS && ph->snake) {
        for(i=1u;i<n;++i) {      /* by seed: the order of the qualification list */
            const ExpCeEntrant x=ent[i];
            uint32_t j=i;
            while(j && ent[j-1u].seed>x.seed){ent[j]=ent[j-1u];--j;}
            ent[j]=x;
        }
        for(i=0u;i<n;++i) {
            const uint32_t pos=i%ph->groups;
            g=(i/ph->groups)&1u?ph->groups-1u-pos:pos;
            groups[g][size[g]++]=ent[i].club;
        }
    } else if(ph->pairing==EXP_CE_PAIR_POTS && ph->group_heads) {
        uint64_t seed=draw_seed(e,phase);
        if(n%ph->groups || n<2u*ph->groups) {
            snprintf(why,whylen,"phase %u: %lu entrants do not fit %u headed groups",
                     (unsigned)phase,(unsigned long)n,(unsigned)ph->groups);
            return 0;
        }
        for(i=1u;i<n;++i) {      /* by seed: the heads come first */
            const ExpCeEntrant x=ent[i];
            uint32_t j=i;
            while(j && ent[j-1u].seed>x.seed){ent[j]=ent[j-1u];--j;}
            ent[j]=x;
        }
        for(g=0u;g<ph->groups;++g)groups[g][size[g]++]=ent[g].club;
        draw_shuffle(ent+ph->groups,n-ph->groups,&seed);
        for(i=ph->groups;i<n;++i) {
            g=i%ph->groups;
            groups[g][size[g]++]=ent[i].club;
        }
    } else if(ph->pairing==EXP_CE_PAIR_POTS) {
        uint64_t seed=draw_seed(e,phase);
        if(n%ph->groups && (!ph->uneven_groups || ph->paired_pots) && !ph->empty_slots) {
            snprintf(why,whylen,"phase %u: %lu entrants not divisible by %u "
                     "groups",(unsigned)phase,(unsigned long)n,(unsigned)ph->groups);
            return 0;
        }
        if(ph->paired_pots && (ph->groups!=4u || !ph->cross_tpl)) {
            snprintf(why,whylen,"phase %u: paired_pots needs 4 groups and a cross template",(unsigned)phase);
            return 0;
        }
        for(i=0;i<n;i+=ph->groups) {
            if(ph->paired_pots) {   /* rivals (entrants 2k,2k+1 of the pot) in the two groups of one half */
                const uint32_t half=(uint32_t)(draw_next(&seed)&1u);
                uint32_t pr;
                for(pr=0u;pr<2u;++pr) {
                    const uint32_t flip=(uint32_t)(draw_next(&seed)&1u);
                    const uint32_t base=((pr^half)&1u)*2u;
                    groups[base+flip][size[base+flip]++]=ent[i+pr*2u].club;
                    groups[base+(flip^1u)][size[base+(flip^1u)]++]=ent[i+pr*2u+1u].club;
                }
                continue;
            }
            {   const uint32_t take=n-i<ph->groups?n-i:ph->groups; /* uneven_groups: short last pot */
                draw_shuffle(ent+i,take,&seed);
                for(g=0;g<take;++g)groups[g][size[g]++]=ent[i+g].club;
            }
        }
    } else {
        snprintf(why,whylen,"phase %u: group formation %u unsupported",
                 (unsigned)phase,(unsigned)ph->pairing);
        return 0;
    }
    for(g=0;g<ph->groups;++g) {
        if(size[g]<2u) {
            snprintf(why,whylen,"phase %u group %u: <2 clubs",(unsigned)phase,
                     (unsigned)g+1u);
            return 0;
        }
        /* A historical joint programme refers to the verified listed slot
         * order, not the numerical order of the native club identifiers. */
        const CeJoint *joint=joint_find(ph->joint_rounds);
        if(ph->pairing!=EXP_CE_PAIR_BANDED_POTS && ph->pairing!=EXP_CE_PAIR_CONSTRAINED_POTS &&
           !(joint && joint->seed && e->year==d->first_year))
            qsort(groups[g],size[g],sizeof groups[g][0],key_cmp);
        if(ph->ntpl_rounds && !ph->cross_tpl) {
            uint32_t r2,m2;
            for(r2=0;r2<ph->ntpl_rounds;++r2)for(m2=0;m2<ph->ntpl_matches;++m2)
                if(ph->tpl[r2][m2][0]>=size[g] || ph->tpl[r2][m2][1]>=size[g]) {
                    snprintf(why,whylen,"phase %u group %u: round template needs more clubs",
                             (unsigned)phase,(unsigned)g+1u);
                    return 0;
                }
        }
    }
    return 1;
}
/* v311: sides of a SOURCES phase (rank of the opening table, winner/loser of an earlier
 * tie), in tie order: out[2t]=home, out[2t+1]=away. 1 ok, 0 not resolvable (yet). */
/* v00.13.357 the best `count` third-placed teams of a group phase (cross
 * criteria of the KO phase); *mask = their groups (bit g-1). 1 ok. */
static int best_thirds(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e,
                       const ExpCeHost *host,uint32_t kophase,uint16_t *mask)
{
    const ExpCePhaseDef *kp=&d->phases[kophase];
    const uint32_t tp=kp->src_tphase-1u;
    const ExpCePhaseDef *ph=&d->phases[tp];
    XRow rows[EXP_CE_MAX_GROUPS];
    uint32_t g,nr=0u,i;
    *mask=0u;
    if(!kp->src_tphase || tp>=d->nphases || ph->kind!=EXP_CE_PHASE_TABLE || phase_complete(r,d,e,tp)!=1)return 0;
    for(g=1u;g<=ph->groups;++g) {
        ExpCeTableRow tr[EXP_CE_MAX_ENTRANTS];
        uint32_t used=0u;
        if(!ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(tp,g),&ph->table,host?host->name_cmp:NULL,
                               host?host->user:NULL,tr,EXP_CE_MAX_ENTRANTS,&used) || used<3u)return 0;
        memset(&rows[nr],0,sizeof rows[nr]);
        rows[nr].club=tr[2].club;rows[nr].pos=3u;rows[nr].gsize=used;rows[nr].group=g;
        rows[nr].access=ce_access_rank(NULL,e->key,tr[2].club);
        rows[nr].irank=ce_interim_rank(NULL,e->key,tr[2].club);
        xrow_stats(r,&ph->table,e->key,EXP_CE_STAGE(tp,g),&rows[nr],NULL);
        ++nr;
    }
    s_xc=kp->thirds_cross;s_nxc=kp->nthirds_cross;
    qsort(rows,nr,sizeof rows[0],xrow_cmp);
    if(kp->thirds_count>nr)return 0;
    for(i=0;i<kp->thirds_count;++i)*mask|=(uint16_t)(1u<<(rows[i].group-1u));
    return 1;
}
static uint32_t drawn_seed(const ExpCeDef *d,const ExpCeEdition *e,uint32_t seed)
{
    uint32_t p,base=d->entry_draw_from;
    if(!d->nentry_draw || e->year==d->first_year)return seed;
    for(p=0u;p<d->nentry_draw;++p) {
        const uint32_t size=d->entry_draw[p];
        if(seed>base && seed<=base+size) {
            uint8_t order[EXP_CE_MAX_ENTRANTS];
            uint64_t s=draw_seed(e,0u)^((uint64_t)(p+1u)*UINT64_C(0x9E3779B97F4A7C15));
            uint32_t i;
            for(i=0u;i<size;++i)order[i]=(uint8_t)i;
            for(i=size;i>1u;--i) {
                const uint32_t j=(uint32_t)(draw_next(&s)%i);
                const uint8_t t=order[i-1u];order[i-1u]=order[j];order[j]=t;
            }
            return base+order[seed-base-1u]+1u;
        }
        base+=size;
    }
    return seed;
}
/* Seed of an entrant: the access-list seed, or - with a frozen rating - its rank inside its own join_phase group
 * (points descending, no points last, then the stable id), counted from that group's first seed. */
static uint32_t rated_seed(const ExpCeDef *d,const ExpCeEdition *e,const ExpCeEntrant *en)
{
    uint32_t i,rank=1u,lo=en->seed,mine=0u;
    if(!d->nrating)return en->seed;
    mine=rating_of(d,e->year,en->club.stable_club);
    for(i=0;i<e->nentrants;++i) {
        const ExpCeEntrant *o=&e->entrants[i];
        uint32_t pts=0u;
        if(o->join_phase!=en->join_phase)continue;
        if(o->seed<lo)lo=o->seed;
        pts=rating_of(d,e->year,o->club.stable_club);
        if(pts>mine || (pts==mine && o->club.stable_club<en->club.stable_club))++rank;
    }
    return lo+rank-1u;
}
/* "rating_blocks" (Copa do Brasil art. 17): all the clubs of the phase are ranked by the rating, the
 * upper half (block I) is drawn against the lower half (block II) and the home order is drawn too.
 * Deterministic from the edition, so a reload gives the same pairs. */
static int rating_blocks_draw(const ExpCeDef *d,const ExpCeEdition *e,uint32_t phase,ExpCeEntrant *a,uint32_t n)
{
    ExpCeEntrant sorted[EXP_CE_MAX_ENTRANTS];
    uint32_t pts[EXP_CE_MAX_ENTRANTS],i,j,half=n/2u;
    uint64_t seed=draw_seed(e,phase);
    if(n<2u || (n&1u) || n>EXP_CE_MAX_ENTRANTS)return 0;
    for(i=0;i<n;++i)pts[i]=rating_of(d,e->year,a[i].club.stable_club);
    for(i=0;i<n;++i) {
        uint32_t rank=0u;
        for(j=0;j<n;++j)
            if(pts[j]>pts[i] || (pts[j]==pts[i] && a[j].club.stable_club<a[i].club.stable_club))++rank;
        sorted[rank]=a[i];
    }
    draw_shuffle(sorted,half,&seed);
    draw_shuffle(sorted+half,n-half,&seed);
    for(i=0;i<half;++i) {
        const int away_first=(int)(draw_next(&seed)&1u);
        a[2u*i]=away_first?sorted[half+i]:sorted[i];
        a[2u*i+1u]=away_first?sorted[i]:sorted[half+i];
    }
    return 1;
}
static int seeded_phase_entrants(const ExpandedUniversalRegistry *r,const ExpCeDef *d,
                                 const ExpCeEdition *e,uint32_t phase,ExpCeEntrant *out,uint32_t *n)
{
    const ExpCePhaseDef *ph=&d->phases[phase];
    uint32_t t,s,k=0u;
    *n=0u;
    if(!phase && !seeded_bracket_entries(d,e->entrants,e->nentrants))return 0;
    for(t=0;t<ph->nties;++t)for(s=0;s<2u;++s) {
        const uint8_t *x=ph->tsrc[t][s];
        uint32_t i;
        ExpandedClubKey w={0},l={0};
        if((x[0]==2u || x[0]==3u) && ExpCeTie_Resolve(r,e->key,EXP_CE_STAGE(x[1],EXP_CE_KO_GROUP),
                        x[2],&d->phases[x[1]].match,&w,&l)!=EXP_CE_TIE_DECIDED)return 0;
        for(i=0;i<e->nentrants;++i) {
            const ExpCeEntrant *en=&e->entrants[i];
            if(x[0]==6u ? (rated_seed(d,e,en)==drawn_seed(d,e,x[1]) && en->join_phase==phase) : ExpandedClubKey_Equal(en->club,x[0]==3u?l:w))break;
        }
        if(i==e->nentrants || k>=EXP_CE_MAX_ENTRANTS || entrant_has(out,k,e->entrants[i].club))return 0;
        out[k++]=e->entrants[i]; /* preserve original access-list seed, join and provenance */
    }
    if(ph->rating_blocks && !rating_blocks_draw(d,e,phase,out,k))return 0;
    *n=k;return 1;
}
static int src_phase_entrants(const ExpandedUniversalRegistry *r,const ExpCeDef *d,
                              const ExpCeEdition *e,const ExpCeHost *host,uint32_t phase,
                              ExpCeEntrant *out,uint32_t *n);
/* Seeds of a "seeding" phase (see ExpCePhaseDef.nseed). Everything is rebuilt from the ledger, so a reload
 * gives the same order; the lot depends only on the edition, the block source and the club. */
static int seed_sources_order(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e,
                              const ExpCeHost *host,uint32_t phase,ExpCeEntrant *ent,uint32_t n)
{
    const ExpCePhaseDef *ph=&d->phases[phase];
    ExpCeEntrant sorted[EXP_CE_MAX_ENTRANTS];
    int64_t val[EXP_CE_MAX_ENTRANTS][6];
    uint64_t lot[EXP_CE_MAX_ENTRANTS];
    uint32_t b,i,j,k,at=0u;
    if(n<2u || n>EXP_CE_MAX_ENTRANTS || (n&1u))return 0;
    if(ph->skip_same_club && n==2u && ExpandedClubKey_Equal(ent[0].club,ent[1].club))return 1;
    for(i=0;i<n;++i)for(j=0;j<i;++j)if(ExpandedClubKey_Equal(ent[i].club,ent[j].club))return 0;
    memcpy(sorted,ent,(size_t)n*sizeof *ent);
    for(b=0;b<ph->nseed;++b) {
        const uint32_t size=ph->seed_block[b].size,q=ph->seed_block[b].phase,nk=ph->seed_block[b].nkeys;
        const int previous=ph->seed_block[b].key[0]==7u;
        ExpCeEntrant prev[EXP_CE_MAX_ENTRANTS];
        ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
        uint32_t np=0u,g,used=0u,left=size;
        if(!size || at+size>n || nk>6u)return 0;
        for(i=at;i<at+size;++i) {
            uint64_t s=draw_seed(e,previous?q:q-1u)^((uint64_t)sorted[i].club.stable_club*UINT64_C(0x9E3779B97F4A7C15));
            lot[i]=draw_next(&s);
            memset(val[i],0,sizeof val[i]);
        }
        if(previous) {
            if(q>=phase || !src_phase_entrants(r,d,e,host,q,prev,&np))return 0;
            for(i=at;i<at+size;++i) {
                for(j=0;j<np && !ExpandedClubKey_Equal(prev[j].club,sorted[i].club);++j){}
                if(j==np)return 0;
                val[i][0]=-(int64_t)prev[j].seed;
            }
        } else {
            if(!q || q-1u>=phase || phase_complete(r,d,e,q-1u)!=1)return 0;
            for(g=1u;g<=d->phases[q-1u].groups && left;++g) {
                if(!ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(q-1u,g),&d->phases[q-1u].table,
                       host?host->name_cmp:NULL,host?host->user:NULL,rows,EXP_CE_MAX_ENTRANTS,&used) ||
                   !eligible_rows(r,d,e,host,q-1u,g,rows,&used))return 0;
                for(i=at;i<at+size;++i)for(j=0;j<used;++j) {
                    if(!ExpandedClubKey_Equal(rows[j].club,sorted[i].club))continue;
                    for(k=0;k<nk;++k)switch(ph->seed_block[b].key[k]) {
                        case 1u:val[i][k]=-(int64_t)(j+1u);break;
                        case 2u:val[i][k]=rows[j].points;break;
                        case 3u:val[i][k]=(int64_t)rows[j].goals_for-rows[j].goals_against;break;
                        case 4u:val[i][k]=rows[j].goals_for;break;
                        case 5u:val[i][k]=rows[j].away_goals_for;break;
                        case 6u:val[i][k]=rows[j].played?(int64_t)rows[j].points*1000000/rows[j].played:0;break;
                        case 8u:val[i][k]=rows[j].wins;break;
                        case 9u:val[i][k]=-(int64_t)ce_access_rank(NULL,e->key,rows[j].club);break;   /* initial seed */
                        case 10u: {   /* place in the annual table of the paired tournament (regular phases) */
                            ExpCeTableRow ar[EXP_CE_MAX_ENTRANTS];uint32_t au=0u,aq;
                            if(!ExpCe_AnnualTable(r,host,e->key,ar,EXP_CE_MAX_ENTRANTS,&au))return 0;
                            for(aq=0u;aq<au && !ExpandedClubKey_Equal(ar[aq].club,sorted[i].club);++aq){}
                            if(aq==au)return 0;
                            val[i][k]=-(int64_t)(aq+1u);
                        } break;
                        default:return 0;
                    }
                    --left;
                }
            }
            if(left)return 0;   /* a club of this block is not in that table */
        }
        for(i=at+1u;i<at+size;++i) {
            const ExpCeEntrant x=sorted[i];const uint64_t lx=lot[i];int64_t vx[6];
            memcpy(vx,val[i],sizeof vx);
            for(j=i;j>at;--j) {
                for(k=0;k<6u && vx[k]==val[j-1u][k];++k){}
                if(!(k<6u?vx[k]>val[j-1u][k]:lx<lot[j-1u]))break;
                sorted[j]=sorted[j-1u];lot[j]=lot[j-1u];memcpy(val[j],val[j-1u],sizeof vx);
            }
            sorted[j]=x;lot[j]=lx;memcpy(val[j],vx,sizeof vx);
        }
        at+=size;
    }
    if(at!=n)return 0;
    if(ph->seed_top[0]) {
        ExpandedClubKey w,l,c;
        const uint32_t q=ph->seed_top[1];
        if(q>=phase || ExpCeTie_Resolve(r,e->key,EXP_CE_STAGE(q,EXP_CE_KO_GROUP),ph->seed_top[2],
                                        &d->phases[q].match,&w,&l)!=EXP_CE_TIE_DECIDED)return 0;
        c=ph->seed_top[0]==2u?w:l;
        for(i=0;i<n && !ExpandedClubKey_Equal(sorted[i].club,c);++i){}
        if(i<n) {
            const ExpCeEntrant x=sorted[i];
            memmove(sorted+1,sorted,(size_t)i*sizeof *sorted);sorted[0]=x;
        }
    }
    for(i=0;i<n;++i)sorted[i].seed=(uint8_t)(i+1u);
    if(!ph->seed_listed) {
        for(i=0;i<n/2u;++i){ent[2u*i]=sorted[i];ent[2u*i+1u]=sorted[n-1u-i];}
        return 1;
    }
    for(i=0;i<n;++i)for(j=0;j<n;++j)
        if(ExpandedClubKey_Equal(ent[i].club,sorted[j].club)){ent[i].seed=sorted[j].seed;break;}
    for(i=0;i+1u<n;i+=2u)if(ent[i].seed>ent[i+1u].seed){const ExpCeEntrant x=ent[i];ent[i]=ent[i+1u];ent[i+1u]=x;}
    return 1;
}
/* Record of a club in the edition before `phase`, as one comparable value: points, wins, goal difference,
 * goals scored. Rebuilt from the ledger, so a reload gives the same order. */
static int64_t campaign_value(const ExpandedUniversalRegistry *r,const ExpCeEdition *e,uint32_t phase,uint32_t club)
{
    uint32_t k;
    int64_t pts=0,won=0,gd=0,gf=0;
    for(k=0u;k<r->fixture_count;++k) {
        const ExpandedUniversalFixture *f=&r->fixtures[k];
        const ExpandedFixtureLedgerEntry *l=&r->ledger.entries[k];
        int64_t a,b;
        if(!ExpandedEditionKey_Equal(f->key.edition,e->key) || EXP_CE_STAGE_PHASE(f->key.stage)>=phase ||
           l->state!=EXP_FIXTURE_PLAYED)continue;
        if(f->home.stable_club==club){a=l->score.home;b=l->score.away;}
        else if(f->away.stable_club==club){a=l->score.away;b=l->score.home;}
        else continue;
        pts+=a>b?3:a==b?1:0;won+=a>b;gd+=a-b;gf+=a;
    }
    return ((pts*1000+won)*100000+(gd+50000))*100000+gf;
}
static int campaign_better(const ExpandedUniversalRegistry *r,const ExpCeEdition *e,const ExpCeHost *host,
                           uint32_t phase,ExpandedClubKey a,ExpandedClubKey b)
{
    const int64_t x=campaign_value(r,e,phase,a.stable_club),y=campaign_value(r,e,phase,b.stable_club);
    if(x!=y)return x>y;
    if(host && host->name_cmp) {
        const int c=host->name_cmp(host->user,a,b);
        if(c)return c<0;
    }
    return a.stable_club<b.stable_club;
}
static int exact_season_members(uint32_t comp,const ExpCeEdition *target,const ExpCeEdition **out);
static int phase_complete_table(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e)
{
    return d->phases[0].kind==EXP_CE_PHASE_TABLE && phase_complete(r,d,e,0u)==1;
}
/* 16/12/2026 title play-off of a two-half season (Peru art. 7.3): the winner of each half, if high enough in the
 * annual table, plus the first two of that table; one club winning both halves is champion by itself. The list is
 * ordered by the annual table. A "title" tie source takes its k-th club or, when there are fewer, the place given
 * as fallback: both sides then name the same club and the tie is a walkover. */
static int title_clubs(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e,
                       const ExpCeHost *host,uint32_t eligible,ExpandedClubKey *out,uint32_t *n)
{
    const ExpCeEdition *first=NULL;
    ExpCeTableRow annual[EXP_CE_MAX_ENTRANTS],half[EXP_CE_MAX_ENTRANTS];
    uint32_t na=0u,nh=0u,i,w;
    ExpandedClubKey champ[2];
    *n=0u;
    if(!d->annual_aggregate || phase_complete_table(r,d,e)!=1 ||
       exact_season_members(d->sources[0].competition,e,&first)!=1 || !first->nfinal ||
       !ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(0u,1u),&d->phases[0].table,host?host->name_cmp:NULL,
           host?host->user:NULL,half,EXP_CE_MAX_ENTRANTS,&nh) || !nh ||
       !ExpCe_AnnualTable(r,host,e->key,annual,EXP_CE_MAX_ENTRANTS,&na) || na<2u)return 0;
    champ[0]=(ExpandedClubKey){e->key.competition.world,first->final_order[0],EXP_PARTICIPANT_CLUB};
    champ[1]=half[0].club;
    if(champ[0].stable_club==champ[1].stable_club){out[(*n)++]=champ[1];return 1;}
    for(i=0u;i<na;++i) {
        int in=i<2u;
        for(w=0u;w<2u;++w)
            if(annual[i].club.stable_club==champ[w].stable_club && (!eligible || i<eligible))in=1;
        if(in && *n<4u)out[(*n)++]=annual[i].club;
    }
    return 1;
}

static int src_phase_entrants(const ExpandedUniversalRegistry *r,const ExpCeDef *d,
                              const ExpCeEdition *e,const ExpCeHost *host,uint32_t phase,
                              ExpCeEntrant *out,uint32_t *n)
{
    const ExpCePhaseDef *ph=&d->phases[phase];
    ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
    uint32_t nr=0u,t,s,k=0u;
    int have_table=0;
    *n=0u;
    if(d->seeded_bracket)return seeded_phase_entrants(r,d,e,phase,out,n);
    if(!ph->nties || ph->nties>(ph->large_round?48u:ph->nseed?16u:8u))return 0;
    for(t=0u;t<ph->nties;++t)
        for(s=0u;s<2u;++s) {
            const uint8_t *x=ph->tsrc[t][s];
            ExpandedClubKey c={0};
            uint32_t seed=0u;
            if(x[0]==6u) {
                uint32_t q;
                if(!ph->entry_ties)return 0;
                for(q=0u;q<e->nentrants &&
                    !(e->entrants[q].seed==x[1] && e->entrants[q].join_phase==phase);++q){}
                if(q==e->nentrants || k>=EXP_CE_MAX_ENTRANTS)return 0;
                out[k++]=e->entrants[q];
                continue;
            } else if(x[0]==4u || x[0]==5u) {
                /* v00.13.357 rank in a group, or third of the mapped group */
                const uint32_t own=(ph->tsrc_tp[t][s]&0x7fu)?(ph->tsrc_tp[t][s]&0x7fu):ph->src_tphase;
                const uint32_t tp=own-1u;
                ExpCeTableRow tr[EXP_CE_MAX_ENTRANTS];
                uint32_t used=0u,g=x[1],rk=x[2];
                if(!own || tp>=phase || d->phases[tp].kind!=EXP_CE_PHASE_TABLE ||
                   phase_complete(r,d,e,tp)!=1)return 0;
                if(x[0]==5u) {
                    uint16_t mk=0u;uint32_t rw;
                    if(!best_thirds(r,d,e,host,phase,&mk))return 0;
                    for(rw=0;rw<ph->nthird_rows && ph->third_key[rw]!=mk;++rw){}
                    if(rw==ph->nthird_rows)return 0;    /* combination not in the table */
                    g=ph->third_val[rw][x[1]]+1u;rk=3u;
                }
                if(!ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(tp,g),&d->phases[tp].table,
                       host?host->name_cmp:NULL,host?host->user:NULL,tr,EXP_CE_MAX_ENTRANTS,&used) ||
                   ((ph->tsrc_tp[t][s]&0x80u) && !eligible_rows(r,d,e,host,tp,g,tr,&used)))
                    return 0;
                if(d->promo_excl_n && d->promo_excl_entry) {   /* reserve sides cannot take the promotion/final phase: ranking scrolls */
                    uint32_t w=0u,z;
                    for(z=0u;z<used;++z)
                        if(!promo_excl_now(r,d,e,tr[z].club.stable_club))tr[w++]=tr[z];
                    used=w;
                }
                if(rk>used)return 0;
                c=tr[rk-1u].club;seed=rk;
            } else if(x[0]==10u) {
                ExpCeTableRow all[EXP_CE_MAX_ENTRANTS];
                uint8_t grp[EXP_CE_MAX_ENTRANTS],rk2[EXP_CE_MAX_ENTRANTS];
                uint32_t na=0u;
                const uint32_t tp=ph->src_tphase-1u;
                if(!ph->src_tphase || tp>=phase || d->phases[tp].kind!=EXP_CE_PHASE_TABLE ||
                   phase_complete(r,d,e,tp)!=1 ||
                   !overall_rows(r,d,e,host,tp,all,grp,rk2,&na) || x[1]>na)return 0;
                c=all[x[1]-1u].club;seed=x[1];
            } else if(x[0]==9u) {
                ExpCeEntrant qv[EXP_CE_MAX_ENTRANTS];
                uint32_t nq=0u;
                const uint32_t tp=ph->src_tphase-1u;
                if(!ph->src_tphase || tp>=phase || d->phases[tp].kind!=EXP_CE_PHASE_TABLE ||
                   phase_complete(r,d,e,tp)!=1 ||
                   !phase_qualifiers(r,d,e,host,tp,qv,&nq) || x[1]>nq)return 0;
                c=qv[x[1]-1u].club;seed=x[1];
            } else if(x[0]==1u) {
                if(!have_table) {
                    if(d->phases[0].kind!=EXP_CE_PHASE_TABLE || d->phases[0].groups!=1u ||
                       phase_complete(r,d,e,0u)!=1 ||
                       !ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(0u,1u),&d->phases[0].table,
                           host?host->name_cmp:NULL,host?host->user:NULL,rows,EXP_CE_MAX_ENTRANTS,&nr))
                        return 0;
                    have_table=1;
                }
                if(x[1]>nr)return 0;
                c=rows[x[1]-1u].club;seed=x[1];
            } else if(x[0]==11u) {
                ExpandedClubKey set[4];
                uint32_t m=0u;
                if(!title_clubs(r,d,e,host,ph->title_rank,set,&m) || !m || !x[1] || !x[2])return 0;
                c=set[(x[1]<=m?x[1]:(x[2]<=m?x[2]:m))-1u];seed=x[1];
            } else if(x[0]==15u) {
                /* the two clubs level on the promedios across the cut line of the k worst: 1 = the worse by art. 62, 2 = the better */
                ExpandedClubKey cw,cbt;
                if(cut_tie_pair(r,host,d,e,x[1],&cw,&cbt)!=1)return 0;
                c=x[2]==1u?cw:cbt;seed=x[2];
            } else if(x[0]==13u || x[0]==14u) {
                /* a paired league (annual_table): the winner of a half, or a place of the annual table, once the
                 * regular table is complete; a tie with the same club on both sides is skipped by skip_same_club */
                ExpCeTableRow ar[EXP_CE_MAX_ENTRANTS];
                const ExpCeEdition *firstHalf=NULL;
                uint32_t na=0u;
                if(!d->annual_aggregate || phase_complete_table(r,d,e)!=1)return 0;
                if(x[0]==14u) {
                    if(!ExpCe_AnnualTable(r,host,e->key,ar,EXP_CE_MAX_ENTRANTS,&na) || x[1]>na)return 0;
                    c=ar[x[1]-1u].club;
                    if(x[2]) {          /* guaranteed place of the winner of the first tournament (Uruguay Segunda play-off) */
                        const ExpCeEdition *fh=NULL;
                        ExpCeAnnualTotal tot[EXP_CE_MAX_ENTRANTS];
                        uint32_t cls[EXP_CE_MAX_ENTRANTS],used=0u,k2,wr=0u,low=0u;
                        const CeAvgSeed *sd2=avgseed_find(d->id);
                        uint32_t win;
                        if(exact_season_members(d->sources[0].competition,e,&fh)!=1 || !fh->nfinal)return 0;
                        win=fh->final_order[0];
                        for(k2=0u;k2<na;++k2)if(ar[k2].club.stable_club==win)wr=k2+1u;
                        if(!wr)return 0;
                        if(wr>x[1]) {
                            if(x[2]>1u) {   /* not in the relegation zone of the multi-year average */
                                {const int st2=ExpCe_AnnualAverageOrder(e->key,sd2?sd2->rows:NULL,sd2?sd2->n:0u,tot,cls,EXP_CE_MAX_ENTRANTS,&used);
                                if(st2!=EXP_CE_POOL_READY){
                                    fprintf(stderr,"[ce-engine] SEAT_AVERAGE_UNAVAILABLE def=%lu year=%u state=%d seeds=%lu\n",
                                        (unsigned long)d->id,(unsigned)e->year,st2,(unsigned long)(sd2?sd2->n:0u));
                                    return 0;}}
                                for(k2=0u;k2<(uint32_t)x[2]-1u && k2<used;++k2)if(tot[k2].club==win)low=1u;
                            }
                            if(!low)c=(ExpandedClubKey){e->key.competition.world,win,EXP_PARTICIPANT_CLUB};
                        }
                    }
                } else if(x[1]==1u) {
                    if(exact_season_members(d->sources[0].competition,e,&firstHalf)!=1 || !firstHalf->nfinal)return 0;
                    c=(ExpandedClubKey){e->key.competition.world,firstHalf->final_order[0],EXP_PARTICIPANT_CLUB};
                } else {
                    if(!ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(0u,1u),&d->phases[0].table,
                           host?host->name_cmp:NULL,host?host->user:NULL,ar,EXP_CE_MAX_ENTRANTS,&na) || !na)return 0;
                    c=ar[0].club;
                }
                seed=x[1];
            } else if(x[0]==12u) {
                /* k-th best record of the edition so far among the qualifiers of the source table phase */
                ExpCeEntrant qv[EXP_CE_MAX_ENTRANTS];
                uint32_t nq=0u,i,j;
                const uint32_t tp=ph->src_tphase-1u;
                if(!ph->src_tphase || tp>=phase || d->phases[tp].kind!=EXP_CE_PHASE_TABLE ||
                   phase_complete(r,d,e,tp)!=1 || !phase_qualifiers(r,d,e,host,tp,qv,&nq) || x[1]>nq)return 0;
                for(i=1u;i<nq;++i) {
                    const ExpCeEntrant v=qv[i];
                    for(j=i;j>0u && campaign_better(r,e,host,phase,v.club,qv[j-1u].club);--j)qv[j]=qv[j-1u];
                    qv[j]=v;
                }
                c=qv[x[1]-1u].club;seed=x[1];
            } else if(x[0]==7u || x[0]==8u) {
                /* the rank-th best record among the winners (7) or losers (8) of a knockout phase */
                ExpandedClubKey side[EXP_CE_MAX_ENTRANTS/2u],w,l;
                const uint32_t pp=x[1];
                uint32_t m,i,j,count;
                if(pp>=phase || pp<1u || d->phases[pp].kind!=EXP_CE_PHASE_KNOCKOUT)return 0;
                count=ko_ties(r,e->key,pp);
                if(!count || count>EXP_CE_MAX_ENTRANTS/2u || x[2]>count)return 0;
                for(m=0u;m<count;++m) {
                    if(ExpCeTie_Resolve(r,e->key,EXP_CE_STAGE(pp,EXP_CE_KO_GROUP),m+1u,
                                        &d->phases[pp].match,&w,&l)!=EXP_CE_TIE_DECIDED)return 0;
                    side[m]=x[0]==7u?w:l;
                }
                for(i=1u;i<count;++i) {
                    const ExpandedClubKey v=side[i];
                    for(j=i;j>0u && campaign_better(r,e,host,phase,v,side[j-1u]);--j)side[j]=side[j-1u];
                    side[j]=v;
                }
                c=side[x[2]-1u];seed=x[2];
            } else {
                ExpandedClubKey w,l;
                const uint32_t pp=x[1];
                if(pp>=phase || pp<1u || d->phases[pp].kind!=EXP_CE_PHASE_KNOCKOUT)return 0;
                if(x[2]==1u && d->phases[pp].dead_gap && !phase_generated(r,e->key,pp)) {
                    if(!ko_dead_gap(r,d,e,host,pp,&w,&l))return 0;   /* decider not needed: the table decides */
                } else if(x[2]==1u && x[0]==2u && d->phases[pp].skip_same_club && !phase_generated(r,e->key,pp)) {
                    if(!ko_walkover(r,d,e,host,pp,&w))return 0;      /* one club only: it passed without a match */
                    l=w;
                } else if(ExpCeTie_Resolve(r,e->key,EXP_CE_STAGE(pp,EXP_CE_KO_GROUP),x[2],
                                    &d->phases[pp].match,&w,&l)!=EXP_CE_TIE_DECIDED)return 0;
                c=x[0]==2u?w:l;
            }
            if(k>=EXP_CE_MAX_ENTRANTS)return 0;
            out[k]=(ExpCeEntrant){c,x[0]==1u?EXP_CE_SRC_PHASE_RANK:EXP_CE_SRC_PHASE_WINNER,
                (uint8_t)seed,0u,(uint8_t)(k+1u),0u,e->key.competition.stable_competition,e->key.start_day};
            ++k;
        }
    if(ph->nseed && !seed_sources_order(r,d,e,host,phase,out,k))return 0;
    if(ph->campaign_seed)for(t=0u;t+1u<k;t+=2u)
        if(campaign_better(r,e,host,phase,out[t+1u].club,out[t].club)) {
            const ExpCeEntrant y=out[t];out[t]=out[t+1u];out[t+1u]=y;
        }
    *n=k;
    return 1;
}
static int ExpCeHistory_DateOf(const char *j,int n,const char *path,int32_t *out)
{
    char b[16];unsigned y,m,dd;
    return mjson_get_string(j,n,path,b,sizeof b)==10 && sscanf(b,"%4u-%2u-%2u",&y,&m,&dd)==3 &&
        m>=1u && m<=12u && dd>=1u && dd<=31u &&
        ExpandedWorld_DateToIndex((ExpandedWorldDate){(uint16_t)y,(uint8_t)m,(uint8_t)dd},out);
}
/* v00.13.360 entrants of a HISTORICAL phase = the teams of its verified
 * fixtures; each must be an edition entrant, a KO side must have won its
 * previous KO tie, and after a group phase must have finished in the top 3
 * of its group (data consistency, never a substitute for the data). */
static int hist_entrants(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e,
                         const ExpCeHost *host,uint32_t phase,ExpCeEntrant *out,uint32_t *n,char *why,size_t wl)
{
    uint32_t q,k=0u,s2;
    *n=0u;why[0]=0;
    for(q=0;q<s_nhist;++q) {
        const ExpCeHist *h=&s_hist[q];
        if(h->def!=d->id || h->phase!=phase || h->year!=e->year)continue;
        for(s2=0;s2<2u;++s2) {
            const ExpandedClubKey c={e->key.competition.world,s2?h->away:h->home,
                                     phase?e->participant_kind:EXP_PARTICIPANT_NATIONAL};
            uint32_t z;int ok=0;
            for(z=0;z<e->nentrants;++z)if(e->entrants[z].club.stable_club==c.stable_club){ok=1;if(!phase)out[k<EXP_CE_MAX_ENTRANTS?k:0]=e->entrants[z];}
            if(!ok){snprintf(why,wl,"historical: team %lu not an entrant",(unsigned long)c.stable_club);return 0;}
            if(entrant_has(out,k,c))continue;
            if(phase) {
                const uint32_t sp=d->phases[phase].source_phase_p1?d->phases[phase].source_phase_p1-1u:phase-1u;
                const ExpCePhaseDef *pp=&d->phases[sp];
                if(pp->kind==EXP_CE_PHASE_KNOCKOUT) {
                    /* a side of a decided tie of the source phase (winner; loser for a
                     * third-place match, which names the semi-finals as source) */
                    uint32_t t,won=0u;
                    ExpCeMatchRules pm=phase_match_rules(d,pp,e->year);
                    for(t=1u;t<=ko_ties(r,e->key,sp) && !won;++t) {
                        ExpandedClubKey w,l;
                        if(ExpCeTie_Resolve(r,e->key,EXP_CE_STAGE(sp,EXP_CE_KO_GROUP),t,&pm,&w,&l)==EXP_CE_TIE_DECIDED &&
                           (w.stable_club==c.stable_club || l.stable_club==c.stable_club))won=1u;
                    }
                    if(!won)return 0;                   /* source tie not decided yet: wait */
                } else {
                    uint32_t g,used=0u,rk=0u;
                    ExpCeTableRow tr[EXP_CE_MAX_ENTRANTS];
                    if(phase_complete(r,d,e,sp)!=1)return 0;
                    for(g=1u;g<=pp->groups && !rk;++g) {
                        uint32_t i2;
                        if(!ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(sp,g),&pp->table,
                               host?host->name_cmp:NULL,host?host->user:NULL,tr,EXP_CE_MAX_ENTRANTS,&used))return 0;
                        for(i2=0;i2<used;++i2)if(tr[i2].club.stable_club==c.stable_club)rk=i2+1u;
                    }
                    if(!rk || rk>3u){snprintf(why,wl,"historical: team %lu not qualified from the groups",(unsigned long)c.stable_club);return 0;}
                }
                if(k>=EXP_CE_MAX_ENTRANTS)return 0;
                out[k]=(ExpCeEntrant){c,EXP_CE_SRC_PHASE_WINNER,0u,0u,(uint8_t)(k+1u),0u,
                                      e->key.competition.stable_competition,e->key.start_day};
            }
            if(k>=EXP_CE_MAX_ENTRANTS)return 0;
            ++k;
        }
    }
    *n=k;
    return k>=2u;
}
int ExpCe_HistoricalResult(const ExpandedUniversalFixture *f,ExpandedFixtureScore *sc)
{
    const ExpCeEdition *e;
    uint32_t q,phase;
    if(!f || !sc || !(e=ed_find(f->key.edition)))return 0;
    phase=EXP_CE_STAGE_PHASE(f->key.stage);
    {
        const CeOrdSeed *s=ord_find_phase(e->def_id,e->year,phase);
        const CeOrdMatch *m=ord_match(s,f);
        if(m && m->played) {
            memset(sc,0,sizeof *sc);sc->home=m->hg;sc->away=m->ag;
            sc->flags=EXP_CE_SCORE_START_HISTORY|EXP_CE_SCORE_HISTORICAL|EXP_CE_SCORE_HISTORICAL_PRE;
            return 1;
        }
        if(s)return 0; /* an ordinary seed has no other history in its phase */
    }
    if(!phase) {
        const ExpCeDef *d=def_find(e->def_id);
        const CeJoint *j=d?joint_find(d->phases[0].joint_rounds):NULL;
        if(j && j->seed && e->year==d->first_year && f->key.tie &&
           f->key.tie<=j->prefix*j->size && !f->key.leg && !f->key.replay &&
           f->competition_type==d->type) {
            const uint32_t ix=f->key.tie-1u,hs=j->first_pairs[2u*ix],as=j->first_pairs[2u*ix+1u];
            const CeJointSeed *x=&j->seed[ix];
            const uint32_t stage=EXP_CE_STAGE(0u,hs/j->size==as/j->size?hs/j->size+1u:EXP_CE_CROSS_GROUP);
            if(x->state==1u && f->day_index==x->day && f->key.stage==stage &&
               ExpandedClubKey_Equal(f->home,j->first_keys[hs]) &&
               ExpandedClubKey_Equal(f->away,j->first_keys[as])) {
                memset(sc,0,sizeof *sc);sc->home=x->hg;sc->away=x->ag;
                sc->flags=EXP_CE_SCORE_START_HISTORY|EXP_CE_SCORE_HISTORICAL|EXP_CE_SCORE_HISTORICAL_PRE;
                return 1;
            }
        }
    }
    for(q=0;q<s_nhist;++q) {
        const ExpCeHist *h=&s_hist[q];
        if(h->def!=e->def_id || h->year!=e->year || h->phase!=phase ||
           h->home!=f->home.stable_club || h->away!=f->away.stable_club || h->day!=f->day_index)continue;
        if(h->start_ko_tie && (f->key.stage!=EXP_CE_STAGE(phase,EXP_CE_KO_GROUP) ||
           f->key.tie!=h->start_ko_tie || f->key.leg!=h->start_leg || f->key.replay ||
           f->home.kind!=EXP_PARTICIPANT_CLUB || f->away.kind!=EXP_PARTICIPANT_CLUB ||
           f->competition_type!=def_find(e->def_id)->type))continue;
        memset(sc,0,sizeof *sc);
        sc->home=h->hg;sc->away=h->ag;sc->penalties_home=h->ph;sc->penalties_away=h->pa;sc->flags=h->flags;
        return 1;
    }
    return 0;
}
int ExpCe_NationalCoachGate(void)
{
    uint32_t i;
    for(i=0;i<s_ce.neds;++i) {
        const ExpCeEdition *e=&s_ce.eds[i];
        const ExpCeDef *d=def_find(e->def_id);
        if(d && d->ct_gate && e->state<EXP_CE_ED_COMPLETED && !e->block)return 1;
    }
    return 0;
}
/* First-edition club KO data is an overlay on an ordinary SOURCES phase,
 * not a second bracket or a substitute for its qualifiers. All ties are
 * resolved by the existing ledger, and future editions use normal generation. */
static uint32_t start_ko_count(const ExpCeDef *d,uint32_t phase,uint16_t year)
{
    uint32_t i,n=0u;
    if(year!=d->first_year)return 0u;
    for(i=0u;i<s_nhist;++i)if(s_hist[i].def==d->id && s_hist[i].year==year &&
        s_hist[i].phase==phase && s_hist[i].start_ko_tie)++n;
    return n;
}
static int generate_start_ko(const ExpandedUniversalRegistry *r,const ExpCeDef *d,
                            const ExpCeEdition *e,uint32_t phase,int32_t today,
                            const ExpCeEntrant *ent,uint32_t n,GenBuf *g)
{
    const ExpCePhaseDef *p=&d->phases[phase];
    int32_t cutoff=0;
    uint32_t tie,i,leg;
    const uint32_t legs=phase_legs_year(d,p,e->year);
    /* a drawn round of the first season uses its listed real pairs (entry seeds) */
    const int drawn=p->pairing==EXP_CE_PAIR_DRAW && p->nfixed_pairs && e->year==d->first_year;
    const uint32_t nties=drawn?p->nfixed_pairs:p->nties;
    if((p->pairing!=EXP_CE_PAIR_SOURCES && !drawn) || legs<1u || legs>2u ||
       p->byes || (p->parallel && (!p->entry_only || !drawn)) ||
       e->participant_kind!=EXP_PARTICIPANT_CLUB ||
       n!=2u*nties || (start_ko_count(d,phase,e->year)!=(uint32_t)legs*nties &&
        p->ntie_days!=(uint32_t)legs*nties) ||
       !ExpandedWorld_DateToIndex((ExpandedWorldDate){e->year,7u,1u},&cutoff) ||
       today!=cutoff || (phase && !p->entry_only && phase_complete(r,d,e,phase-1u)!=1))return 0;
    for(tie=1u;tie<=nties;++tie)for(leg=0u;leg<legs;++leg) {
        const ExpCeHist *x=NULL;
        ExpandedClubKey a={0},b={0};
        ExpandedUniversalFixture f;
        if(!drawn){a=ent[2u*(tie-1u)].club;b=ent[2u*(tie-1u)+1u].club;}
        else {
            for(i=0u;i<n;++i) {
                if(ent[i].seed==p->fixed_pairs[tie-1u][0])a=ent[i].club;
                if(ent[i].seed==p->fixed_pairs[tie-1u][1])b=ent[i].club;
            }
            if(!a.stable_club || !b.stable_club)return 0;
        }
        for(i=0u;i<s_nhist;++i)if(s_hist[i].def==d->id && s_hist[i].year==e->year &&
           s_hist[i].phase==phase && s_hist[i].start_ko_tie==tie && s_hist[i].start_leg==leg) {
            if(x)return 0;
            x=&s_hist[i];
        }
        if(x && (x->day>=cutoff || x->day<e->key.start_day ||
           !((x->home==a.stable_club && x->away==b.stable_club) ||
             (x->home==b.stable_club && x->away==a.stable_club))))return 0;
        /* a return leg still to play needs its first leg already played */
        if(!x && (p->ntie_days!=(uint32_t)legs*nties ||
           p->tie_days[(tie-1u)*legs+leg]<cutoff ||
           (leg && (!g->n || g->f[g->n-1u].key.tie!=tie || g->f[g->n-1u].day_index>=cutoff))))return 0;
        fixture_base(d,e,&f);
        f.home=x?(ExpandedClubKey){d->world,x->home,EXP_PARTICIPANT_CLUB}:a;
        f.away=x?(ExpandedClubKey){d->world,x->away,EXP_PARTICIPANT_CLUB}:b;
        f.day_index=x?x->day:p->tie_days[(tie-1u)*legs+leg];
        if(!x && leg){f.home=g->f[g->n-1u].away;f.away=g->f[g->n-1u].home;}
        for(i=0u;i<g->n;++i)
            if(g->f[i].key.tie!=tie &&
               (g->f[i].home.stable_club==f.home.stable_club || g->f[i].away.stable_club==f.home.stable_club ||
                g->f[i].home.stable_club==f.away.stable_club || g->f[i].away.stable_club==f.away.stable_club))return 0;
        /* each side met its previous-round match before this one */
        if(phase && !p->entry_only)for(i=0u;i<r->fixture_count;++i) {
            const ExpandedUniversalFixture *q=&r->fixtures[i];
            if(ExpandedEditionKey_Equal(q->key.edition,e->key) && EXP_CE_STAGE_PHASE(q->key.stage)==phase-1u &&
               (q->home.stable_club==f.home.stable_club || q->away.stable_club==f.home.stable_club ||
                q->home.stable_club==f.away.stable_club || q->away.stable_club==f.away.stable_club) &&
               q->day_index>=f.day_index)return 0;
        }
        f.key.stage=EXP_CE_STAGE(phase,EXP_CE_KO_GROUP);
        f.key.tie=tie;f.key.leg=(uint16_t)leg;
        f.event_id=fixture_event_id(&f.key);
        if(!gen_push(g,&f))return 0;
    }
    return 1;
}

/* Generate the fixtures of `phase` of edition e. 1 ok, 0 = blocked (why). */
/* v00.13.388: geographic groups of an edition. The edition's entrants carry `group` (persisted with
 * the edition, so SAVE/CONTINUE reproduce it). Groups given by the definition (first edition) are
 * kept; otherwise they are generated from the VERIFIED club positions: balanced bisection of the
 * clubs present from the first round, late entrants matched to the nearest groups. A missing
 * position blocks the edition with the club named: nothing is guessed. */
static int ensure_geo_groups(const ExpCeDef *d,ExpCeEdition *e,uint32_t phase,char *why,size_t whylen)
{
    const ExpCePhaseDef *ph=&d->phases[phase];
    int32_t lat[EXP_CE_MAX_ENTRANTS],lon[EXP_CE_MAX_ENTRANTS],llat[16],llon[16];
    uint32_t key[EXP_CE_MAX_ENTRANTS],ix[EXP_CE_MAX_ENTRANTS],lx[16],n=0u,m=0u,i,withg=0u;
    uint8_t grp[EXP_CE_MAX_ENTRANTS],lg[16];
    if(!ph->draw_in_groups || !ph->draw_group_count)return 1;
    for(i=0;i<e->nentrants;++i)if(e->entrants[i].group)++withg;
    if(withg==e->nentrants)return 1;                       /* already grouped (definition or earlier phase) */
    if(withg){snprintf(why,whylen,"phase %u: some clubs have a draw group and some do not",(unsigned)phase);return 0;}
    for(i=0;i<e->nentrants;++i) {
        int32_t a,b;
        const uint32_t c=e->entrants[i].club.stable_club;
        if(!ExpCeGeo_Find(c,&a,&b)) {
            snprintf(why,whylen,"phase %u: club %lu has no verified location (geographic groups)",
                     (unsigned)phase,(unsigned long)c);
            return 0;
        }
        if(e->entrants[i].join_phase==0u) {
            if(n>=EXP_CE_MAX_ENTRANTS)return 0;
            lat[n]=a;lon[n]=b;key[n]=c;ix[n++]=i;
        } else {
            if(m>=16u)return 0;
            llat[m]=a;llon[m]=b;lx[m++]=i;
        }
    }
    if(!ExpCeGeo_Balance(lat,lon,key,n,ph->draw_group_count,grp)) {
        snprintf(why,whylen,"phase %u: %lu first-round clubs cannot form %u even groups",(unsigned)phase,
                 (unsigned long)n,(unsigned)ph->draw_group_count);
        return 0;
    }
    if(m && !ExpCeGeo_PlaceLate(lat,lon,grp,n,ph->draw_group_count,llat,llon,m,lg)) {
        snprintf(why,whylen,"phase %u: late entrants cannot be placed",(unsigned)phase);
        return 0;
    }
    for(i=0;i<n;++i)e->entrants[ix[i]].group=grp[i];
    for(i=0;i<m;++i)e->entrants[lx[i]].group=lg[i];
    return 1;
}
static int ranked_source(const ExpCeDef *d,const ExpCeEdition *e,uint32_t id,
                         const ExpCeEdition **out);
/* The ordinary prefix and its remaining slot rounds are inserted in the
 * same CE transaction as any other generated phase. Existing planner owns
 * every future civil date, existing historical result reader owns the seed. */
/* The official matchday of a fixture that comes from a real programme (0: the competition was not seeded from
 * one). The programme is stored round by round, so a recovered match keeps the round it belongs to. */
uint32_t ExpCe_FixtureRound(const ExpandedUniversalFixture *f)
{
    const ExpCeEdition *e=NULL;
    const CeOrdSeed *s;
    uint32_t i,g;
    if(!f)return 0u;
    for(i=0u;i<s_ce.neds && !e;++i)
        if(ExpandedEditionKey_Equal(s_ce.eds[i].key,f->key.edition))e=&s_ce.eds[i];
    if(!e)return 0u;
    s=ord_find_phase(e->def_id,e->year,EXP_CE_STAGE_PHASE(f->key.stage));
    g=EXP_CE_STAGE_GROUP(f->key.stage);
    if(!s || !g || g>s->ngroups || !f->key.tie || !s->groups[g-1u].per_round ||
       f->key.tie>s->groups[g-1u].rounds*s->groups[g-1u].per_round)return 0u;
    return (f->key.tie-1u)/s->groups[g-1u].per_round+1u;
}
static int generate_ord_start(const CeOrdSeed *s,const ExpCeDef *d,ExpCeEdition *e,
                             ExpCeEntrant *ent,uint32_t n,int32_t today,GenBuf *g,
                             uint8_t *block,char *why,size_t whylen)
{
    const uint32_t phase=s->phase;
    const ExpCePhaseDef *ph=&d->phases[phase];
    static ExpandedClubKey clubs[EXP_CE_MAX_GROUPS][EXP_CE_MAX_ENTRANTS];
    uint32_t sizes[EXP_CE_MAX_GROUPS],gi,i,j,needed=0u;
    int32_t days[2048];
    ExpCevReport report;
    if(((phase && !ph->entry_only)?today<s->cutoff:today!=s->cutoff) || s->ngroups!=ph->groups ||
       !form_groups(d,e,phase,ent,n,clubs,sizes,why,whylen))return 0;
    for(gi=0u;gi<s->ngroups;++gi) {
        const CeOrdGroup *gr=&s->groups[gi];
        if(sizes[gi]!=gr->size)return 0;
        for(i=0u;i<gr->rounds*gr->per_round;++i) {
            const CeOrdMatch *m=&gr->matches[i];
            uint32_t h=0u,a=0u;
            for(j=0u;j<sizes[gi];++j) {
                h|=(uint32_t)ExpandedClubKey_Equal(clubs[gi][j],m->home);
                a|=(uint32_t)ExpandedClubKey_Equal(clubs[gi][j],m->away);
            }
            if(!h || !a)return 0;
        }
        for(i=gr->prefix*gr->per_round;i<gr->rounds*gr->per_round;++i)
            if(!gr->matches[i].day) {
                if(gr->rounds-gr->prefix>needed)needed=gr->rounds-gr->prefix;
                break;
            }
    }
    if(needed>2048u || (needed && !plan_with_priority(d,e,ph,today+1,needed,days))) {
        *block=EXP_CE_BLOCK_DATE_PLAN;return 0;
    }
    for(gi=0u;gi<s->ngroups;++gi) {
        const CeOrdGroup *gr=&s->groups[gi];
        for(i=0u;i<gr->rounds*gr->per_round;++i) {
            const CeOrdMatch *m=&gr->matches[i];
            const uint32_t round=i/gr->per_round;
            ExpandedUniversalFixture f;
            fixture_base(d,e,&f);f.home=m->home;f.away=m->away;
            f.day_index=m->day?m->day:days[round-gr->prefix];
            f.key.stage=EXP_CE_STAGE(phase,gi+1u);f.key.tie=i+1u;
            f.event_id=fixture_event_id(&f.key);
            if(!gen_push(g,&f)){*block=EXP_CE_BLOCK_CAPACITY;return 0;}
        }
    }
    if(!grouped_run_ok(g,clubs,sizes,s->ngroups,ph->cal.max_run,ph->cal.min_return_gap,
                       s->cutoff,ph->window.rest))return 0;
    ExpCev_Init(&report);
    ExpCev_Global(g->f,g->n,0u,&report);
    return report.c[27].status==EXP_CEV_PASS && report.c[21].status==EXP_CEV_PASS &&
           !ExpCev_Log(&report,"ordinary-start-history");
}
static int count_home_emit(void *user,uint32_t cycle,uint32_t round,uint32_t serial,
                           uint32_t home,uint32_t away)
{
    (void)cycle;(void)round;(void)serial;(void)away;
    if(home>=EXP_CE_MAX_ENTRANTS)return 0;
    ++((uint8_t *)user)[home];
    return 1;
}
/* Moves the clubs entitled to an extra home match into the calendar places that give it. Only the places
 * change: the pairings and the home/away pattern of the round robin stay the ones of the generator. */
static int seat_extra_home(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e,
    const ExpCeHost *host,uint32_t phase,
    ExpandedClubKey groups[EXP_CE_MAX_GROUPS][EXP_CE_MAX_ENTRANTS],const uint32_t *size)
{
    const ExpCePhaseDef *ph=&d->phases[phase];
    ExpCeEntrant ent[EXP_CE_MAX_ENTRANTS];
    ExpandedClubKey entitled[32];
    uint32_t n=0u,ne=0u,gi,i,j;
    for(i=0;i<ph->ncompose && !ph->compose[i].extra_home;++i){}
    if(i==ph->ncompose)return 1;
    if(ph->meetings!=1u || ph->extras.rounds ||
       !composed_entrants(r,d,e,host,phase,ent,&n,entitled,&ne))return 0;
    for(gi=0u;gi<ph->groups;++gi) {
        uint8_t homes[EXP_CE_MAX_ENTRANTS]={0};
        ExpandedClubKey yes[EXP_CE_MAX_ENTRANTS],no[EXP_CE_MAX_ENTRANTS];
        uint32_t ny=0u,nn=0u,ay=0u,an=0u;
        const uint32_t size_g=size[gi],half=size_g/2u;
        if(size_g&1u)continue;          /* every club already has the same number */
        for(i=0u;i<size_g;++i) {
            for(j=0u;j<ne && !ExpandedClubKey_Equal(entitled[j],groups[gi][i]);++j){}
            if(j<ne)yes[ny++]=groups[gi][i];
            else no[nn++]=groups[gi][i];
        }
        if(ny!=half || !ExpandedUniversal_GenerateLeague(size_g,1u,NULL,&ph->extras,
                          ExpPair_Seed(d->id,e->key.start_day),count_home_emit,homes))return 0;
        for(i=0u;i<size_g;++i) {
            if(homes[i]==half) {
                if(ay>=ny)return 0;
                groups[gi][i]=yes[ay++];
            } else {
                if(an>=nn)return 0;
                groups[gi][i]=no[an++];
            }
        }
    }
    return 1;
}
/* Every sibling shares its predecessor. The next block waits for the
 * last fixture across the preceding parallel block. */
static int32_t prior_block_last_day(const ExpandedUniversalRegistry *r,
    const ExpCeDef *d,ExpandedEditionKey key,uint32_t phase)
{
    uint32_t first=phase,p;
    int32_t last=INT32_MIN;
    while(first && d->phases[first].parallel)--first;
    if(!first)return last;
    p=first-1u;
    for(;;) {
        const int32_t x=stage_last_day(r,key,p);
        if(x>last)last=x;
        if(!p || !d->phases[p].parallel)break;
        --p;
    }
    return last;
}
static int cross_inputs_pending(const ExpandedUniversalRegistry *r,const ExpCeDef *d,
                               const ExpCeEdition *e,uint32_t phase)
{
    const ExpCePhaseDef *pp=&d->phases[phase];
    uint32_t i;
    for(i=0u;i<pp->ncross_in;++i) {
        const uint32_t cph=(uint32_t)pp->cross_in[i].phase-1u;
        const ExpCeDef *sd=def_find(pp->cross_in[i].competition);
        const ExpCeEdition *se;
        if(!sd || sd==d || sd->missing[0] || cph>=sd->nphases)return 0;
        se=same_season_edition(pp->cross_in[i].competition,e->year);
        if(!se)return 1;
        if(se->block)return 0;
        if(phase_complete(r,sd,se,cph)!=1)return 1;
    }
    return 0;
}
static int generate_phase(ExpandedUniversalRegistry *r,const ExpCeHost *host,
                          const ExpCeDef *d,ExpCeEdition *e,uint32_t phase,
                          int32_t today,uint8_t *block,char *why,size_t whylen)
{
    const ExpCePhaseDef *ph=&d->phases[phase];
    ExpCeEntrant ent[EXP_CE_MAX_ENTRANTS];
    uint32_t n=0u,i;
    const uint32_t legs=phase_legs_year(d,ph,e->year);
    GenBuf g={0};
    int32_t earliest=today+1;
    int ok=0;
    *block=EXP_CE_BLOCK_DATA_MISSING;
    s_gen_r=r;
    if(phase==0u && d->next_missing[0] && e->year!=d->first_year) {
        snprintf(why,whylen,"%.95s",d->next_missing);
        return 0;
    }
    if(phase>0u) {
        const int32_t prev=prior_block_last_day(r,d,e->key,phase);
        if(prev!=INT32_MIN && prev+1+(int32_t)ph->window.rest>earliest)
            earliest=prev+1+(int32_t)ph->window.rest;
    }
    if(!(ph->pairing==EXP_CE_PAIR_HISTORICAL?hist_entrants(r,d,e,host,phase,ent,&n,why,whylen):
         (ph->kind==EXP_CE_PHASE_KNOCKOUT && ph->pairing==EXP_CE_PAIR_SOURCES)?
         src_phase_entrants(r,d,e,host,phase,ent,&n):
         phase_entrants(r,d,e,host,phase,ent,&n)) || n<2u) {
        if(ph->pairing==EXP_CE_PAIR_HISTORICAL && why[0]){*block=EXP_CE_BLOCK_DATA_MISSING;return 0;}
        if(ph->ncross_in && cross_inputs_pending(r,d,e,phase)) {
            why[0]=0;*block=0;return 0;   /* source phase still being played */
        }
        snprintf(why,whylen,"phase %u: entrants unavailable (%lu)",
                 (unsigned)phase,(unsigned long)n);
        *block=EXP_CE_BLOCK_ENTRANTS;
        return 0;
    }
    if(ph->kind==EXP_CE_PHASE_KNOCKOUT && ph->pairing==EXP_CE_PAIR_SOURCES && !d->seeded_bracket) {
        for(i=0;i+1u<n;i+=2u)
            if(ExpandedClubKey_Equal(ent[i].club,ent[i+1u].club)) {
                snprintf(why,whylen,"phase %u: the same club is on both sides of tie %lu",
                         (unsigned)phase,(unsigned long)(i/2u+1u));
                *block=EXP_CE_BLOCK_ENTRANTS;
                return 0;
            }
    }
    /* v299: one participant kind per edition (clubs OR national teams) */
    for(i=0;i<n;++i)
        if(ent[i].club.kind!=ent[0].club.kind ||
           (phase>0u && ent[i].club.kind!=e->participant_kind)) {
            snprintf(why,whylen,"phase %u: clubs and national teams mixed",
                     (unsigned)phase);
            *block=EXP_CE_BLOCK_ENTRANTS;
            return 0;
        }
    if(phase==0u)e->participant_kind=ent[0].club.kind;
    for(i=0;i<n;++i)
        if(host && host->club_ok && !host->club_ok(host->user,ent[i].club)) {
            snprintf(why,whylen,"phase %u: club %lu has no roster",
                     (unsigned)phase,(unsigned long)ent[i].club.stable_club);
            *block=EXP_CE_BLOCK_ROSTER;
            return 0;
        }
    if(!busy_build(r,ent,n)) {
        snprintf(why,whylen,"phase %u: busy-day index allocation failed",(unsigned)phase);
        *block=EXP_CE_BLOCK_CAPACITY;goto done;
    }
    if(ph->kind==EXP_CE_PHASE_TABLE && ph->gspec && ph->gspec<=s_ngspec && ph->pairing==EXP_CE_PAIR_LISTED && ph->groups>1u &&
       gspec_later_only(ph)) {
        /* groups of a later edition of a tournament whose first edition came with its real groups: drawn with the
         * written constraints, stored in the edition (SAVE/CONTINUE keep them), never drawn twice */
        uint32_t withg=0u,k;
        for(k=0u;k<e->nentrants;++k)if(e->entrants[k].group)++withg;
        if(!withg) {
            static ExpandedClubKey gg[EXP_CE_MAX_GROUPS][EXP_CE_MAX_ENTRANTS];
            ExpCeEntrant tmp[EXP_CE_MAX_ENTRANTS];
            uint32_t gsz[EXP_CE_MAX_GROUPS],gi2,q;
            memcpy(tmp,ent,(size_t)n*sizeof *tmp);
            if(!constrained_draw(d,e,phase,tmp,n,gg,gsz,why,whylen)) {
                *block=EXP_CE_BLOCK_DATA_MISSING;return 0;
            }
            fprintf(stderr,"[ce-engine] GROUP_DRAW competition=%lu year=%u groups=%u sizes=%u,%u\n",
                    (unsigned long)d->id,(unsigned)e->year,(unsigned)ph->groups,(unsigned)gsz[0],(unsigned)gsz[1]);
            for(gi2=0u;gi2<ph->groups;++gi2)for(q=0u;q<gsz[gi2];++q) {
                for(k=0u;k<e->nentrants;++k)
                    if(ExpandedClubKey_Equal(e->entrants[k].club,gg[gi2][q]))e->entrants[k].group=(uint8_t)(gi2+1u);
                for(k=0u;k<n;++k)
                    if(ExpandedClubKey_Equal(ent[k].club,gg[gi2][q]))ent[k].group=(uint8_t)(gi2+1u);
            }
        }
    }
    if(ord_find_phase(d->id,e->year,phase)) {
        if(!generate_ord_start(ord_find_phase(d->id,e->year,phase),d,e,ent,n,today,&g,block,why,whylen)) {
            snprintf(why,whylen,"ordinary START history: membership or calendar witness failed");goto done;
        }
    } else if(start_ko_count(d,phase,e->year)) {
        if(!generate_start_ko(r,d,e,phase,today,ent,n,&g)) {
            snprintf(why,whylen,"phase %u: club START KO witness does not match bracket",(unsigned)phase);
            goto done;
        }
    } else if(ph->pairing==EXP_CE_PAIR_HISTORICAL) {
        /* v00.13.360 the verified fixtures of this phase, on their real dates */
        uint32_t q,serial[EXP_CE_MAX_GROUPS+1u];
        memset(serial,0,sizeof serial);
        for(q=0;q<s_nhist;++q) {
            const ExpCeHist *h=&s_hist[q];
            ExpandedUniversalFixture f;
            const uint32_t gi=ph->kind==EXP_CE_PHASE_TABLE?h->group:0u;
            if(h->def!=d->id || h->phase!=phase || h->year!=e->year)continue;
            if(gi>EXP_CE_MAX_GROUPS || (ph->kind==EXP_CE_PHASE_TABLE && (!gi || gi>ph->groups))) {
                snprintf(why,whylen,"phase %u: historical group invalid",(unsigned)phase);goto done;
            }
            fixture_base(d,e,&f);
            f.home=(ExpandedClubKey){e->key.competition.world,h->home,e->participant_kind};
            f.away=(ExpandedClubKey){e->key.competition.world,h->away,e->participant_kind};
            f.day_index=h->day;
            f.key.stage=EXP_CE_STAGE(phase,ph->kind==EXP_CE_PHASE_TABLE?gi:EXP_CE_KO_GROUP);
            f.key.tie=++serial[gi];f.key.leg=0u;
            f.event_id=fixture_event_id(&f.key);
            if(!gen_push(&g,&f)){*block=EXP_CE_BLOCK_CAPACITY;goto done;}
        }
        if(!g.n){snprintf(why,whylen,"phase %u: no historical fixtures",(unsigned)phase);goto done;}
    } else
    if(ph->kind==EXP_CE_PHASE_TABLE) {
        static ExpandedClubKey groups[EXP_CE_MAX_GROUPS][EXP_CE_MAX_ENTRANTS];
        uint32_t size[EXP_CE_MAX_GROUPS],rounds=0u,gi;
        int32_t days[2048];
        if(!form_groups(d,e,phase,ent,n,groups,size,why,whylen))return 0;
        if(ph->cal.cal_draw)    /* crit. 38: calendar numbers drawn per edition */
            for(gi=0;gi<ph->groups;++gi)
                ExpCal_DrawOrder(groups[gi],size[gi],draw_seed(e,phase)^UINT64_C(0xC0FFEE)^gi);
        if(ph->ncompose && !seat_extra_home(r,d,e,host,phase,groups,size)) {
            snprintf(why,whylen,"phase %u: extra home matches cannot be assigned",(unsigned)phase);
            *block=EXP_CE_BLOCK_DATA_MISSING;return 0;
        }
        const ExpCeGroupSpec *gsp=ph->gspec && ph->gspec<=s_ngspec && s_gspec[ph->gspec-1u].ntpl?&s_gspec[ph->gspec-1u]:NULL;   /* a draw spec without round templates only forms groups */
        const CeJoint *joint=joint_find(ph->joint_rounds);
        s_gen_r=r;
        if(joint && (size[0]!=joint->size || size[1]!=joint->size)) {
            snprintf(why,whylen,"joint_rounds: wrong listed group sizes");goto done;
        }
        for(gi=0;gi<ph->groups;++gi) {
            uint32_t tt;
            if(gsp)for(tt=0;tt<gsp->ntpl;++tt)
                if(gsp->tpl_size[tt]==size[gi] && gsp->tpl_off[tt]+gsp->tpl_nr[tt]>rounds)
                    rounds=gsp->tpl_off[tt]+gsp->tpl_nr[tt];
        }
        for(gi=0;gi<ph->groups;++gi) {
            const uint32_t rr=joint?joint->rounds:gsp?0u:ph->ntpl_rounds?ph->ntpl_rounds:
                ((size[gi]&1u)?size[gi]:size[gi]-1u)*ph->meetings+ph->extras.rounds;
            if(rr>rounds)rounds=rr;
        }
        if(ph->ncross) {
            rounds+=2u;
            if(ph->cross_at[1]>rounds) {
                snprintf(why,whylen,"cross_rivals: matchday outside the programme");goto done;
            }
        }
        const int seeded=joint && joint->seed && e->year==d->first_year;
        int32_t recovery_day=0;
        if(seeded && joint->pending)for(uint32_t q=0u;q<joint->prefix*joint->size;++q)
            if(joint->seed[q].state==2u)recovery_day=joint->seed[q].recovery_day;
        const uint32_t floating=seeded && joint->pending && !recovery_day?1u:0u;
        const uint32_t needed=seeded?rounds-joint->prefix+floating:rounds;
        if(seeded && today!=joint->cutoff) {
            snprintf(why,whylen,"joint START history: not career cutoff");goto done;
        }
        if(seeded)for(gi=0u;gi<2u*joint->size;++gi)
            if(!ExpandedClubKey_Equal(groups[gi/joint->size][gi%joint->size],joint->first_keys[gi])){
                snprintf(why,whylen,"joint START history: membership/order mismatch");goto done;
            }
        s_recovery_plan_day=recovery_day;s_recovery_plan_rest=ph->window.rest;
        const int planned=rounds && rounds<=2048u &&
                          (!needed || plan_with_priority(d,e,ph,earliest,needed,days));
        s_recovery_plan_day=0;s_recovery_plan_rest=0u;
        if(!planned || (recovery_day && (recovery_day<earliest ||
           recovery_day<s_plan_first_day || recovery_day>s_plan_last_day))) {
            snprintf(why,whylen,"phase %u: %lu rounds do not fit the window",
                     (unsigned)phase,(unsigned long)rounds);
            *block=EXP_CE_BLOCK_DATE_PLAN;
            return 0;
        }
        if(joint) {
            uint32_t rr,mm;
            for(rr=0u;rr<joint->rounds;++rr)for(mm=0u;mm<joint->size;++mm) {
                const uint32_t ix=2u*(rr*joint->size+mm);
                const uint8_t *pairs=seeded?joint->first_pairs:joint->pairs;
                const uint32_t hs=pairs[ix],as=pairs[ix+1u];
                ExpandedUniversalFixture f;
                fixture_base(d,e,&f);
                f.home=groups[hs/joint->size][hs%joint->size];
                f.away=groups[as/joint->size][as%joint->size];
                if(seeded && rr<joint->prefix) {
                    const CeJointSeed *x=&joint->seed[ix/2u];
                    f.day_index=x->state==1u?x->day:(recovery_day?recovery_day:days[0]);
                } else f.day_index=days[seeded?rr-joint->prefix+floating:rr];
                f.key.stage=EXP_CE_STAGE(phase,hs/joint->size==as/joint->size?
                                        hs/joint->size+1u:EXP_CE_CROSS_GROUP);
                f.key.tie=rr*joint->size+mm+1u;
                f.event_id=fixture_event_id(&f.key);
                if(!gen_push(&g,&f)){*block=EXP_CE_BLOCK_CAPACITY;goto done;}
            }
        } else if(ph->cross_tpl) {   /* only matches between different groups, slots numbered group by group */
            uint32_t r2,m2;
            for(gi=1u;gi<ph->groups;++gi)if(size[gi]!=size[0]) {
                snprintf(why,whylen,"phase %u: cross template needs equal groups",(unsigned)phase);goto done;
            }
            for(r2=0;r2<ph->ntpl_rounds;++r2)for(m2=0;m2<ph->ntpl_matches;++m2) {
                const uint32_t hs=ph->tpl[r2][m2][0],as=ph->tpl[r2][m2][1];
                ExpandedUniversalFixture f;
                if(hs>=size[0]*ph->groups || as>=size[0]*ph->groups || hs/size[0]==as/size[0]) {
                    snprintf(why,whylen,"phase %u: cross template slot invalid",(unsigned)phase);goto done;
                }
                fixture_base(d,e,&f);
                f.home=groups[hs/size[0]][hs%size[0]];
                f.away=groups[as/size[0]][as%size[0]];
                f.day_index=days[r2];
                f.key.stage=EXP_CE_STAGE(phase,EXP_CE_CROSS_GROUP);
                f.key.tie=((hs/size[0]+1u)<<24)|((as/size[0]+1u)<<16)|(r2*ph->ntpl_matches+m2+1u);
                f.event_id=fixture_event_id(&f.key);
                if(!gen_push(&g,&f)){*block=EXP_CE_BLOCK_CAPACITY;goto done;}
            }
        } else if(ph->ncross) {   /* the group matchdays are the planned days not taken by the rivals */
            int32_t own[2048];
            uint32_t k,leg,no=0u;
            for(k=0u;k<rounds;++k)
                if(k+1u!=ph->cross_at[0] && k+1u!=ph->cross_at[1])own[no++]=days[k];
            for(gi=0;gi<ph->groups;++gi) {
                RrCtx c;
                memset(&c,0,sizeof c);
                c.g=&g;c.d=d;c.e=e;c.clubs=groups[gi];c.n=size[gi];
                c.rounds_per_cycle=(size[gi]&1u)?size[gi]:size[gi]-1u;
                c.group=gi+1u;c.phase=phase;c.days=own;c.cycles=ph->meetings;
                if(!ExpandedUniversal_GenerateLeague(size[gi],ph->meetings,NULL,&ph->extras,
                     ExpPair_Seed(d->id,e->key.start_day),rr_emit,&c)) {
                    snprintf(why,whylen,"phase %u: round robin failed",(unsigned)phase);
                    *block=EXP_CE_BLOCK_CAPACITY;goto done;
                }
            }
            {
                /* Rivals still both in the field keep their derby. A club whose rival left meets another
                 * club in the same position (another group first), so everyone plays the same number. */
                ExpandedClubKey pr[sizeof ph->cross/sizeof ph->cross[0]][2];
                ExpandedClubKey odd[EXP_CE_MAX_ENTRANTS];
                uint8_t at[EXP_CE_MAX_ENTRANTS],taken[EXP_CE_MAX_ENTRANTS]={0};
                uint32_t remaining[EXP_CE_MAX_GROUPS]={0};
                uint32_t np=0u,no=0u,q,side,x,y;
                for(k=0u;k<ph->ncross;++k) {
                    uint32_t found=0u;
                    for(gi=0u;gi<ph->groups;++gi)for(q=0u;q<size[gi];++q)for(side=0u;side<2u;++side)
                        if(groups[gi][q].stable_club==ph->cross[k][side]){pr[np][side]=groups[gi][q];++found;}
                    if(found==2u)++np;
                }
                for(gi=0u;gi<ph->groups;++gi)for(q=0u;q<size[gi];++q) {
                    for(x=0u;x<np && !ExpandedClubKey_Equal(pr[x][0],groups[gi][q]) &&
                             !ExpandedClubKey_Equal(pr[x][1],groups[gi][q]);++x){}
                    if(x==np && no<EXP_CE_MAX_ENTRANTS) {
                        odd[no]=groups[gi][q];at[no++]=(uint8_t)gi;
                        ++remaining[gi];
                    }
                }
                /* Start with the two largest unmatched groups. Pairing merely
                 * in draw order can leave both final clubs in the same group. */
                if(no!=2u*(ph->ncross-np)) {
                    snprintf(why,whylen,"cross_rivals: incomplete replacement field");goto done;
                }
                while(np<ph->ncross) {
                    uint32_t first=EXP_CE_MAX_GROUPS,second=EXP_CE_MAX_GROUPS;
                    for(gi=0u;gi<ph->groups;++gi) {
                        if(!remaining[gi])continue;
                        if(first==EXP_CE_MAX_GROUPS || remaining[gi]>remaining[first]) {
                            second=first;first=gi;
                        } else if(second==EXP_CE_MAX_GROUPS || remaining[gi]>remaining[second])
                            second=gi;
                    }
                    if(second==EXP_CE_MAX_GROUPS) {
                        snprintf(why,whylen,"cross_rivals: replacements cannot be separated");goto done;
                    }
                    for(x=0u;taken[x] || at[x]!=first;++x){}
                    for(y=0u;taken[y] || at[y]!=second;++y){}
                    --remaining[first];--remaining[second];
                    taken[x]=taken[y]=1u;pr[np][0]=odd[x];pr[np++][1]=odd[y];
                }
                for(leg=0u;leg<2u;++leg)for(k=0u;k<np;++k) {
                    ExpandedUniversalFixture f;
                    fixture_base(d,e,&f);
                    f.home=pr[k][leg];f.away=pr[k][1u-leg];
                    f.day_index=days[ph->cross_at[leg]-1u];
                    f.key.stage=EXP_CE_STAGE(phase,EXP_CE_CROSS_GROUP);
                    f.key.tie=leg*ph->ncross+k+1u;
                    f.event_id=fixture_event_id(&f.key);
                    if(!gen_push(&g,&f)){*block=EXP_CE_BLOCK_CAPACITY;goto done;}
                }
            }
        } else for(gi=0;gi<ph->groups;++gi) {
            RrCtx c;
            memset(&c,0,sizeof c);
            c.g=&g;c.d=d;c.e=e;c.clubs=groups[gi];c.n=size[gi];
            c.rounds_per_cycle=(size[gi]&1u)?size[gi]:size[gi]-1u;
            c.group=gi+1u;c.phase=phase;c.days=days;
            c.cycles=ph->meetings;
            if(ph->has_gdays && ph->ndays && e->year==d->first_year && gi<EXP_CE_MAX_GROUPS)
                c.group_off=ph->gday_off[gi];
            if(gsp) {   /* v00.13.357 template of this group size, from its first matchday */
                uint32_t tt,r2,m2;
                for(tt=0;tt<gsp->ntpl && gsp->tpl_size[tt]!=size[gi];++tt){}
                if(tt==gsp->ntpl) {
                    snprintf(why,whylen,"phase %u group %u: no round template for %u clubs",
                             (unsigned)phase,(unsigned)gi+1u,(unsigned)size[gi]);
                    goto done;
                }
                c.rounds_per_cycle=rounds;c.cycles=1u;
                c.match_day=(gsp->has_match_days && e->year==d->first_year)?&gsp->match_day[gi][0][0]:NULL;
                c.match_nm=gsp->tpl_nm[tt];
                for(r2=0;r2<gsp->tpl_nr[tt];++r2)for(m2=0;m2<gsp->tpl_nm[tt];++m2)
                    if(gsp->tpl[tt][r2][m2][0]>=size[gi] || gsp->tpl[tt][r2][m2][1]>=size[gi] ||
                       !rr_emit(&c,0u,gsp->tpl_off[tt]+r2,r2*gsp->tpl_nm[tt]+m2,
                                gsp->tpl[tt][r2][m2][0],gsp->tpl[tt][r2][m2][1])) {
                        snprintf(why,whylen,"phase %u: round template failed",(unsigned)phase);
                        *block=EXP_CE_BLOCK_CAPACITY;goto done;
                    }
                continue;
            }
            if(ph->ntpl_rounds) {   /* v00.13.355 fixed schedule of group slots */
                uint32_t r2,m2;
                c.rounds_per_cycle=ph->ntpl_rounds;c.cycles=1u;
                for(r2=0;r2<ph->ntpl_rounds;++r2)for(m2=0;m2<ph->ntpl_matches;++m2)
                    if(!rr_emit(&c,0u,r2,r2*ph->ntpl_matches+m2,ph->tpl[r2][m2][0],ph->tpl[r2][m2][1])) {
                        snprintf(why,whylen,"phase %u: round template failed",(unsigned)phase);
                        *block=EXP_CE_BLOCK_CAPACITY;goto done;
                    }
                continue;
            }
            uint32_t keys[EXP_PAIR_MAX_CLUBS],j;
            uint8_t rmap[EXP_CAL_RR_MAX];
            if(ph->cal.return_order==1u && ph->meetings>=2u) {
                int run=0;
                if(!ExpCal_ReturnMap(size[gi],c.rounds_per_cycle,ph->cal.min_return_gap,
                                  draw_seed(e,phase)^(gi+1u),rmap,&run)) {
                    snprintf(why,whylen,"phase %u: return gap %u impossible with %lu rounds",
                             (unsigned)phase,(unsigned)ph->cal.min_return_gap,
                             (unsigned long)c.rounds_per_cycle);
                    *block=EXP_CE_BLOCK_DATA_MISSING;goto done;
                }
                c.return_map=rmap;
                fprintf(stderr,"[ce-engine] RETURN_ORDER competition=%lu edition=%ld group=%u "
                    "order=ASYMMETRIC min_gap=%u longest_home_away_run=%d\n",(unsigned long)d->id,
                    (long)e->key.start_day,(unsigned)gi+1u,(unsigned)ph->cal.min_return_gap,run);
            }
            if(ph->extras.rounds) {
                if(size[gi]>EXP_PAIR_MAX_CLUBS)goto done;
                for(j=0u;j<size[gi];++j)keys[j]=groups[gi][j].stable_club;
            }
            if(!ExpandedUniversal_GenerateLeague(size[gi],ph->meetings,
                 ph->extras.rounds?keys:NULL,&ph->extras,
                 ExpPair_Seed(d->id,e->key.start_day),rr_emit,&c)) {
                snprintf(why,whylen,"phase %u: round robin failed",(unsigned)phase);
                *block=EXP_CE_BLOCK_CAPACITY;goto done;
            }
        }
        /* Historical dates are immutable; the continuation uses CE round
         * anchors, never the day-profile mover on the witnessed prefix. */
        if(!seeded && (ph->cal.nprofile || ph->cal.research.weighted)) {
            uint32_t moved=0u,kept=0u,skipped=0u;
            ProfileCtx pc={r};
            const int32_t lo=earliest>e->key.start_day?earliest:e->key.start_day;
            if(ph->cal.research.weighted) {
                const int32_t first=lo>s_plan_first_day?lo:s_plan_first_day;
                if(!ExpCalResearch_Apply(g.f,g.n,&ph->cal.research,ph->window.weekdays,ph->window.rest,
                    days,rounds,first,s_plan_last_day,draw_seed(e,phase),profile_free_day,&pc,&moved,&kept,&skipped)){
                    snprintf(why,whylen,"phase %u: weighted calendar failed",(unsigned)phase);
                    *block=EXP_CE_BLOCK_CAPACITY;goto done;
                }
            } else ExpCal_ApplyDayProfile(g.f,g.n,&ph->cal,ph->window.weekdays,ph->window.rest,
                days,rounds,lo,draw_seed(e,phase),profile_free_day,&pc,&moved,&kept,&skipped);
            fprintf(stderr,"[ce-engine] DAY_PROFILE competition=%lu edition=%ld phase=%u "
                "moved=%lu kept_on_round_day=%lu rounds_not_profiled=%lu\n",(unsigned long)d->id,
                (long)e->key.start_day,(unsigned)phase,(unsigned long)moved,
                (unsigned long)kept,(unsigned long)skipped);
        }
        if(validate_table_phase(&g,d,e,phase,groups,size)) {
            snprintf(why,whylen,"phase %u: calendar validation failed (CALENDAR_HARD_CONFLICT)",
                     (unsigned)phase);
            *block=EXP_CE_BLOCK_CAPACITY;goto done;
        }
    } else {
        KoPair pairs[EXP_CE_MAX_ENTRANTS/2u];
        uint32_t np=0u,t;
        int32_t days[2];
        if(ph->pairing==EXP_CE_PAIR_ALLOCATION) {
            if(!d->alloc || !alloc_pairs(d,e,phase,ent,&n,pairs,&np,why,whylen))return 0;
        } else if(!ensure_geo_groups(d,e,phase,why,whylen) ||
                  !ko_pairs(d,e,phase,ent,n,pairs,&np,why,whylen))return 0;
        if(phase==0u && d->ranked_groups && d->ranked_rel_n) {
            /* v00.13.388: first round N days after the ACTUAL end of the source leagues (latest one) */
            int32_t anchor=INT32_MIN;
            uint32_t li,k;
            int okRel=d->ranked_rel_n==legs;
            for(li=0u;okRel && li<d->ranked_groups;++li) {
                const ExpCeEdition *src=NULL;
                int32_t a;
                if(ranked_source(d,e,d->ranked_leagues[li],&src)!=1){okRel=0;break;}
                a=stage_last_day(r,src->key,0u);
                if(a==INT32_MIN){okRel=0;break;}
                if(a>anchor)anchor=a;
            }
            for(k=0u;okRel && k<d->ranked_rel_n;++k) {
                days[k]=anchor+(int32_t)d->ranked_rel[k];
                if(days[k]<earliest)okRel=0;
            }
            if(!okRel) {
                snprintf(why,whylen,"phase 0: days after the source leagues' end do not fit");
                *block=EXP_CE_BLOCK_DATE_PLAN;
                return 0;
            }
        } else if(ph->nrel) {
            /* v309: days relative to the ACTUAL end of an earlier phase */
            const int32_t anchor=stage_last_day(r,e->key,ph->rel_anchor);
            uint32_t k;
            int okRel=anchor!=INT32_MIN && ph->rel_anchor<phase &&
                      ph->nrel==legs;
            for(k=0u;okRel && k<ph->nrel;++k) {
                days[k]=anchor+(int32_t)ph->rel[k];
                if(days[k]<earliest)okRel=0;
            }
            if(!okRel) {
                snprintf(why,whylen,"phase %u: relative days do not fit after phase %u",
                         (unsigned)phase,(unsigned)ph->rel_anchor);
                *block=EXP_CE_BLOCK_DATE_PLAN;
                return 0;
            }
        } else if(!plan_with_priority(d,e,ph,earliest,legs,days)) {
            snprintf(why,whylen,"phase %u: knockout legs do not fit the window",
                     (unsigned)phase);
            *block=EXP_CE_BLOCK_DATE_PLAN;
            return 0;
        }
        /* First-edition KO date lanes: extend the existing one-leg array
         * to tie-major [leg1,leg2] for two-leg ties. Date slots only. */
        if(d->seeded_bracket && ph->ntie_days && legs==1u && e->year==d->first_year) {
            int32_t first=0,last=0;
            if(!ph->has_window || ph->ntie_days!=np ||
               !md_on_or_after(ph->window.first_m,ph->window.first_d,e->key.start_day,&first) ||
               !md_on_or_after(ph->window.last_m,ph->window.last_d,first,&last)) {
                snprintf(why,whylen,"phase %u: invalid one-leg date lanes",(unsigned)phase);
                *block=EXP_CE_BLOCK_DATE_PLAN;goto done;
            }
            for(t=0;t<np;++t)if(ph->tie_days[t]<earliest || ph->tie_days[t]<first || ph->tie_days[t]>last) {
                snprintf(why,whylen,"phase %u: one-leg date lane does not fit",(unsigned)phase);
                *block=EXP_CE_BLOCK_DATE_PLAN;goto done;
            }
        }
        if(ph->ntie_days && legs==2u && e->year==d->first_year) {
            int32_t first=0,last=0;
            if(!ph->has_window || ph->ntie_days!=np*2u ||
               !md_on_or_after(ph->window.first_m,ph->window.first_d,e->key.start_day,&first) ||
               !md_on_or_after(ph->window.last_m,ph->window.last_d,first,&last)) {
                snprintf(why,whylen,"phase %u: invalid two-leg date lanes",(unsigned)phase);
                *block=EXP_CE_BLOCK_DATE_PLAN;goto done;
            }
            for(t=0;t<np;++t) {
                const int32_t a=ph->tie_days[2u*t],b=ph->tie_days[2u*t+1u];
                if(a<earliest || a<first || b>last ||
                   b-a<(int32_t)ph->window.rest+1) {
                    snprintf(why,whylen,"phase %u: two-leg date lane does not fit",(unsigned)phase);
                    *block=EXP_CE_BLOCK_DATE_PLAN;goto done;
                }
            }
        }
        for(t=0;t<np;++t) {
            uint32_t leg;
            /* higher_home: 1 higher seed hosts leg 1/single match;
             * 2 higher seed hosts the deciding leg (lower hosts a single) */
            const ExpCeEntrant *first=
                (ph->pairing==EXP_CE_PAIR_LISTED || ph->higher_home==1u)?
                &pairs[t].hi:&pairs[t].lo;
            const ExpCeEntrant *second=first==&pairs[t].hi?&pairs[t].lo:&pairs[t].hi;
            if(ph->host_draw && legs==1u) {   /* v00.13.360 host drawn per tie */
                uint64_t hs=draw_seed(e,phase)^((uint64_t)(t+1u)*UINT64_C(0x9E3779B97F4A7C15));
                if(draw_next(&hs)&1u){const ExpCeEntrant *tmp=first;first=second;second=tmp;}
            }
            for(leg=0;leg<legs;++leg) {
                ExpandedUniversalFixture f;
                fixture_base(d,e,&f);
                f.home=leg?second->club:first->club;
                f.away=leg?first->club:second->club;
                f.day_index=days[leg];
                if(ph->ntie_days && e->year==d->first_year) {
                    if(legs==1u && ph->ntie_days>t)
                        f.day_index=ph->tie_days[t];    /* existing one day per tie */
                    else if(legs==2u)
                        f.day_index=ph->tie_days[2u*t+leg]; /* validated tie-major lanes */
                }
                if(leg<2u && alt_has_tie(ph,e,first->club,second->club)) {
                    int32_t second_date=0;
                    if(alt_day(e->year,ph->alt_md[leg],&second_date) && second_date>today) {
                        f.day_index=second_date;
                        fprintf(stderr,"[ce-engine] SECOND_DATE competition=%lu year=%u phase=%u tie=%lu leg=%lu day=%ld home=%lu away=%lu\n",
                            (unsigned long)e->key.competition.stable_competition,(unsigned)e->year,(unsigned)phase,
                            (unsigned long)t+1u,(unsigned long)leg,(long)second_date,
                            (unsigned long)f.home.stable_club,(unsigned long)f.away.stable_club);
                    }
                }
                f.key.stage=EXP_CE_STAGE(phase,EXP_CE_KO_GROUP);
                f.key.tie=t+1u;f.key.leg=(uint16_t)leg;
                f.event_id=fixture_event_id(&f.key);
                if(!gen_push(&g,&f)){*block=EXP_CE_BLOCK_CAPACITY;goto done;}
            }
        }
    }
    for(i=0;i<g.n;++i)
        if(!ExpandedUniversal_FixtureValid(&g.f[i])) {
            snprintf(why,whylen,"phase %u: generated fixture invalid",(unsigned)phase);
            *block=EXP_CE_BLOCK_CAPACITY;goto done;
        }
    {   const uint32_t cb=r?r->fixture_count:0u;const uint64_t rb=r?r->position_revision:0u;
    if(!resolve_collisions(r,host,&g,today) ||
       !host || !host->insert || !host->insert(host->user,g.f,g.n)) {
        snprintf(why,whylen,"phase %u: %lu fixtures rejected by the registry "
                 "(same club same day / id collision)",(unsigned)phase,
                 (unsigned long)g.n);
        *block=EXP_CE_BLOCK_COLLISION;goto done;
    }
    if(r)sx_after_insert(r,g.f,g.n,cb,rb);}
    ok=1;
    fprintf(stderr,"[ce-engine] PHASE_GENERATED world=%u competition=%lu "
        "edition=%ld year=%u phase=%u kind=%s fixtures=%lu entrants=%lu "
        "dates=%s\n",(unsigned)e->key.competition.world,
        (unsigned long)e->key.competition.stable_competition,
        (long)e->key.start_day,(unsigned)e->year,(unsigned)phase,
        ph->kind==EXP_CE_PHASE_TABLE?"TABLE":"KNOCKOUT",(unsigned long)g.n,
        (unsigned long)n,
        ph->match.provenance==EXP_CE_PROV_JSON_VERIFIED?"VERIFIED_WINDOW":
        "GAME_TEMPLATE");
done:
    s_busy_n=0u;
    free(g.f);
    return ok;
}

/* ------------------------------------------------------------------ */
/* league PLAY-OUT (v310): a relegation tie between two table ranks     */
/* ------------------------------------------------------------------ */
/* points of regular ranks hi and lo (1-based) of the completed regular table */
static int regular_gap(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e,
                       uint32_t hi,uint32_t lo,uint32_t *gap)
{
    ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
    uint32_t nr=0u;
    if(!r || !d || !e || hi<1u || lo<=hi || d->phases[0].kind!=EXP_CE_PHASE_TABLE ||
       d->phases[0].groups!=1u || e->partial || phase_complete(r,d,e,0u)!=1 ||
       !ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(0u,1u),&d->phases[0].table,NULL,NULL,
                           rows,EXP_CE_MAX_ENTRANTS,&nr) || nr<lo)return 0;
    *gap=rows[hi-1u].points>=rows[lo-1u].points?rows[hi-1u].points-rows[lo-1u].points:0u;
    return 1;
}
int ExpCe_FinalsSkipped(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e)
{
    uint32_t gap=0u;
    return d && d->fin_gap_min && d->nphases>1u && regular_gap(r,d,e,d->fin_gap_hi,d->fin_gap_lo,&gap) &&
           gap>d->fin_gap_min;
}
uint32_t ExpCe_PlayoutPairCount(const ExpCeDef *d)
{
    return d && d->has_playout && d->playout_extra_count<EXP_CE_MAX_PLAYOUT_PAIRS?
           1u+d->playout_extra_count:0u;
}
int ExpCe_PlayoutPairRanks(const ExpCeDef *d,uint32_t pair,uint8_t *hi,uint8_t *lo)
{
    if(!hi || !lo || pair>=ExpCe_PlayoutPairCount(d))return 0;
    *hi=pair?d->playout_extra_hi[pair-1u]:d->playout_hi;
    *lo=pair?d->playout_extra_lo[pair-1u]:d->playout_lo;
    return 1;
}
static int playout_pairs_valid(const ExpCeDef *d,uint32_t total)
{
    uint8_t used[256]={0};
    uint32_t i,n=ExpCe_PlayoutPairCount(d);
    if(!n || total<n || total>=d->clubs)return 0;
    for(i=0u;i<n;++i){
        uint8_t hi=0,lo=0;
        if(!ExpCe_PlayoutPairRanks(d,i,&hi,&lo) || !hi || hi>=lo ||
           lo>d->clubs-(total-n) || used[hi] || used[lo])return 0;
        used[hi]=used[lo]=1u;
    }
    return 1;
}
int ExpCe_PlayoutActive(const ExpCeDef *d)
{
    if(d && d->origin==EXP_CE_ORIGIN_LEAGUE && d->has_playout && d->pool_playoff)
        return !d->missing[0] && d->pool_direct && d->pool_playoff==ExpCe_PlayoutPairCount(d) &&
               d->pool_n>=d->pool_direct+d->pool_playoff;   /* v387: one pair per play-out pair */
    return d && d->origin==EXP_CE_ORIGIN_LEAGUE && !d->missing[0] &&
           d->relegated==d->playout_relegated_total && playout_pairs_valid(d,d->relegated);
}
static int playout_pair_skipped(const ExpandedUniversalRegistry *r,const ExpCeDef *d,
                               const ExpCeEdition *e,uint32_t pair)
{
    uint32_t gap=0u;uint8_t hi=0,lo=0;
    return d->playout_gap_min && ExpCe_PlayoutPairRanks(d,pair,&hi,&lo) &&
           regular_gap(r,d,e,hi,lo,&gap) && gap>d->playout_gap_min;
}
int ExpCe_PlayoutSkipped(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e)
{
    uint32_t i;
    if(!ExpCe_PlayoutActive(d))return 0;
    for(i=0u;i<ExpCe_PlayoutPairCount(d);++i)
        if(!playout_pair_skipped(r,d,e,i))return 0;
    return 1;
}
/* "regions": 2 -- the free clubs split by latitude into a northern and a southern half; the draw order is kept
 * but the first `direct` entries take half from each. A club without a verified position leaves the order as it
 * is (no guessed region). */
static void pool_regional_order(const ExpCeDef *d,uint32_t *pool,uint32_t np)
{
    int32_t lat[256],sorted[256],cut;
    uint32_t out[256],half,i,j,n=0u,need[2];
    uint8_t used[256];
    if(d->pool_regions!=2u || np<2u || np>256u || d->pool_direct<2u)return;
    for(i=0u;i<np;++i) {
        int32_t lon=0;
        if(!ExpCeGeo_Find(pool[i],&lat[i],&lon)) {
            fprintf(stderr,"[ce-engine] POOL_REGIONS id=%lu club=%lu has no position: draw order kept\n",
                (unsigned long)d->id,(unsigned long)pool[i]);
            return;
        }
    }
    for(i=0u;i<np;++i) {                       /* north first */
        for(j=i;j>0u && sorted[j-1u]<lat[i];--j)sorted[j]=sorted[j-1u];
        sorted[j]=lat[i];
    }
    half=np/2u;cut=sorted[half-1u];            /* northern half: latitude >= cut */
    need[0]=(d->pool_direct+1u)/2u;need[1]=d->pool_direct/2u;
    memset(used,0,sizeof used);
    for(i=0u;i<np;++i) {
        const uint32_t region=lat[i]>=cut?0u:1u;
        if(need[region]){--need[region];used[i]=1u;out[n++]=pool[i];}
    }
    for(i=0u;i<np;++i)if(!used[i])out[n++]=pool[i];
    memcpy(pool,out,np*sizeof *pool);
}
/* ---- v311 bottom pool: universe, current pool, deterministic role order ---- */
static int up_has(const uint32_t *a,uint32_t n,uint32_t v);
static int cmp_u32_local(const void *a,const void *b)
{const uint32_t x=*(const uint32_t *)a,y=*(const uint32_t *)b;return x<y?-1:x>y?1:0;}
/* all clubs this competition ever had (any edition) + the configured pool clubs */
static uint32_t pool_universe(const ExpCeDef *d,uint32_t *out,uint32_t cap)
{
    uint32_t n=0u,i,j;
    for(i=0u;i<d->pool_n;++i)
        if(!up_has(out,n,d->pool_clubs[i])) {
            if(n>=cap)return UINT32_MAX;
            out[n++]=d->pool_clubs[i];
        }
    for(i=0u;i<s_ce.neds;++i) {
        const ExpCeEdition *x=&s_ce.eds[i];
        if(x->def_id!=d->id)continue;
        for(j=0u;j<x->nentrants;++j)
            if(!up_has(out,n,x->entrants[j].club.stable_club)) {
                if(n>=cap)return UINT32_MAX;
                out[n++]=x->entrants[j].club.stable_club;
            }
    }
    return n;
}
/* ---- v340 league exchange helpers ---- */
static uint32_t league_rank_count(const ExpCeEdition *e);
static uint32_t league_rank_at(const ExpCeEdition *e,uint32_t i);
/* the exchange config (an `xch_on` league of the same country/competition) that routes `d` */
static const ExpCeDef *xch_link(const ExpCeDef *d)
{
    uint32_t i,k;
    if(!d || d->origin!=EXP_CE_ORIGIN_LEAGUE || d->xch_on)return NULL;
    for(i=0u;i<s_ce.ndefs;++i) {
        const ExpCeDef *a=&s_ce.defs[i];
        if(!a->xch_on || a->country!=d->country || a->comp_id!=d->comp_id)continue;
        for(k=0u;k<a->xch_nroute;++k)if(a->xch_route_div[k]==d->division)return a;
    }
    return NULL;
}
static const ExpCeEdition *latest_edition_of(uint32_t def_id)
{
    const ExpCeEdition *best=NULL;
    uint32_t i;
    for(i=0u;i<s_ce.neds;++i)
        if(s_ce.eds[i].def_id==def_id && (!best || s_ce.eds[i].key.start_day>best->key.start_day))
            best=&s_ce.eds[i];
    return best;
}
static int ed_has_club(const ExpCeEdition *e,uint32_t club)
{
    uint32_t i;
    for(i=0u;i<e->nentrants;++i)if(e->entrants[i].club.stable_club==club)return 1;
    return 0;
}
static int xch_up_has(const uint32_t *a,uint32_t n,uint32_t v)
{uint32_t i;for(i=0u;i<n;++i)if(a[i]==v)return 1;return 0;}
/* the league division (region) a club belongs to: static routing first, else the region it has
 * been a member of in any edition. -1 = unknown (never invented). */
static int xch_region_of(const ExpCeDef *a,uint32_t club)
{
    uint32_t k,i;
    for(k=0u;k<a->xch_nroute;++k)if(a->xch_route_club[k]==club)return (int)a->xch_route_div[k];
    for(k=0u;k<a->xch_nroute;++k) {
        const ExpCeDef *rd=def_find(ExpCe_LeagueCompetitionId(a->country,a->comp_id,a->xch_route_div[k]));
        if(!rd)continue;
        for(i=0u;i<s_ce.neds;++i)
            if(s_ce.eds[i].def_id==rd->id && ed_has_club(&s_ce.eds[i],club))return (int)a->xch_route_div[k];
    }
    return -1;
}
/* the region of a club for the movement P -> S: static routing, else a membership older than S, else
 * (04/12/2026, clubs without a state) the region with the most vacancies left by this movement. */
static int xch_region_known(const ExpCeDef *a,uint32_t club,int32_t before)
{
    uint32_t k,i;
    for(k=0u;k<a->xch_nroute;++k)if(a->xch_route_club[k]==club)return (int)a->xch_route_div[k];
    for(i=0u;i<s_ce.neds;++i) {
        const ExpCeEdition *o=&s_ce.eds[i];
        const ExpCeDef *rd;
        if(o->key.start_day>=before || !ed_has_club(o,club) || !(rd=def_find(o->def_id)))continue;
        if(rd!=a && rd->origin==EXP_CE_ORIGIN_LEAGUE && rd->country==a->country && rd->comp_id==a->comp_id &&
           rd->division)return (int)rd->division;
    }
    return -1;
}
static int xch_region_dyn(const ExpCeDef *a,uint32_t club,const ExpCeEdition *p,const ExpCeEdition *sx)
{
    int vac[16]={0},r;
    uint32_t i;
    if(!a->xch_nbr)return xch_region_of(a,club);
    r=xch_region_known(a,club,sx->key.start_day);
    if(r>=0)return r;
    for(i=0u;i<sx->nentrants;++i)                       /* promoted: leaves a vacancy */
        if(!ed_has_club(p,sx->entrants[i].club.stable_club)) {
            r=xch_region_known(a,sx->entrants[i].club.stable_club,sx->key.start_day);
            if(r>0 && r<16)++vac[r];
        }
    for(i=0u;i<p->nentrants;++i)                        /* relegated with a home: fills one */
        if(!ed_has_club(sx,p->entrants[i].club.stable_club)) {
            r=xch_region_known(a,p->entrants[i].club.stable_club,sx->key.start_day);
            if(r>0 && r<16)--vac[r];
        }
    for(i=0u;i<p->nentrants;++i) {                      /* the clubs without a home, table order */
        const uint32_t c=league_rank_at(p,i);
        int best=-1,d;
        if(i>=league_rank_count(p))break;
        if(ed_has_club(sx,c) || xch_region_known(a,c,sx->key.start_day)>=0)continue;
        for(d=1;d<16;++d)
            if(def_find(ExpCe_LeagueCompetitionId(a->country,a->comp_id,(uint8_t)d)) &&
               (best<0 || vac[d]>vac[best]))best=d;
        if(c==club || best<0)return best;
        --vac[best];
    }
    return -1;
}
static const ExpCeEdition *edition_in_year(uint32_t def_id,uint16_t year)
{
    uint32_t i;
    for(i=0u;i<s_ce.neds;++i)
        if(s_ce.eds[i].def_id==def_id && s_ce.eds[i].year==year)return &s_ce.eds[i];
    return NULL;
}
/* Top league of a promotion play-off exchange: 1 movement (down[i] out, up[i] in), 0 none,
 * -1 wait (a play-off of the next year is not finished). */
static int xch_moves(const ExpCeDef *a,const ExpCeEdition *e,uint32_t *up,uint32_t *down,uint32_t *n)
{
    const uint32_t ids[3]={a->xch_br[0],a->xch_br[1],a->xch_po};
    const ExpCeEdition *s[3];
    uint32_t i,nu=0u,nd=0u,count=league_rank_count(e);
    *n=0u;
    if(e->partial || count!=e->nentrants || count<a->xch_rel_from)return 0;
    for(i=0u;i<3u;++i) {
        if(!def_find(ids[i]))return 0;
        s[i]=edition_in_year(ids[i],(uint16_t)(e->year+1u));
        if(!s[i])return -1;
        if(s[i]->state<EXP_CE_ED_COMPLETED)return s[i]->block?0:-1;
        if(s[i]->partial || s[i]->nfinal<(i<2u?1u:4u))return 0;
    }
    for(i=a->xch_rel_from;i<=count;++i)down[nd++]=league_rank_at(e,i-1u);
    for(i=0u;i<2u;++i)up[nu++]=s[i]->final_order[0];
    for(i=0u;i<2u;++i)                                   /* play-off winners from below go up */
        if(!ed_has_club(e,s[2]->final_order[i]))up[nu++]=s[2]->final_order[i];
    for(i=2u;i<4u;++i)                                   /* members beaten in the play-off go down */
        if(ed_has_club(e,s[2]->final_order[i]) && !xch_up_has(down,nd,s[2]->final_order[i]))
            down[nd++]=s[2]->final_order[i];
    if(nu!=nd)return 0;
    for(i=0u;i<nu;++i)if(ed_has_club(e,up[i]))return 0;
    *n=nu;
    return 1;
}
/* A-League side: 1 exchange (W replaces X), 0 none, -1 wait (the champion edition is not complete) */
static int xch_decide(const ExpCeDef *a,const ExpCeEdition *e,uint32_t *w,uint32_t *x)
{
    const ExpCeEdition *src=NULL;
    uint32_t i;
    if(!a->xch_on || e->partial || league_rank_count(e)!=e->nentrants || e->nentrants<a->xch_rank)return 0;
    if(!def_find(a->xch_champ))return 0;
    for(i=0u;i<s_ce.neds;++i)
        if(s_ce.eds[i].def_id==a->xch_champ && s_ce.eds[i].year==e->year)src=&s_ce.eds[i];
    if(!src)return 0;
    if(src->block && src->state<EXP_CE_ED_COMPLETED)return 0;
    if(src->state<EXP_CE_ED_COMPLETED)return -1;
    if(src->partial || !src->nfinal)return 0;
    *w=src->final_order[0];
    if(ed_has_club(e,*w))return 0;                 /* already in the league: no promotion, no relegation */
    *x=league_rank_at(e,a->xch_rank-1u);
    if(xch_region_of(a,*x)<0)return 0;             /* destination unknown: no movement */
    return 1;
}
/* region side: the A-League editions around this region edition (P running at its start, S its
 * successor). 1 ok, 0 nothing to do, -1 wait for the A-League rollover. */
static int xch_region_state(const ExpCeDef *a,const ExpCeEdition *e,const ExpCeEdition **p,const ExpCeEdition **s)
{
    const ExpCeEdition *best=NULL;
    uint32_t i;
    for(i=0u;i<s_ce.neds;++i) {
        const ExpCeEdition *o=&s_ce.eds[i];
        if(o->def_id!=a->id || o->key.start_day>e->key.start_day)continue;
        if(!best || o->key.start_day>best->key.start_day)best=o;
    }
    if(!best)return 0;
    if(!best->successor)return best->state>=EXP_CE_ED_COMPLETED?-1:0;
    for(i=0u;i<s_ce.neds;++i)
        if(s_ce.eds[i].def_id==a->id && s_ce.eds[i].year==(uint16_t)(best->year+1u)){*p=best;*s=&s_ce.eds[i];return 1;}
    return -1;
}
/* region side: does the A-League movement of P -> S concern this region at all? */
static int xch_region_affected(const ExpCeDef *d,const ExpCeDef *a,const ExpCeEdition *e,
                               const ExpCeEdition *p,const ExpCeEdition *sx)
{
    uint32_t i;
    for(i=0u;i<p->nentrants;++i) {
        const uint32_t c=p->entrants[i].club.stable_club;
        if(!ed_has_club(sx,c) && xch_region_dyn(a,c,p,sx)==(int)d->division)return 1;
    }
    for(i=0u;i<sx->nentrants;++i) {
        const uint32_t c=sx->entrants[i].club.stable_club;
        if(!ed_has_club(p,c) && ed_has_club(e,c))return 1;
    }
    return 0;
}
/* region side: apply the exchange to the next membership nx (count *nn, size N). `ranked` = the
 * current members best first. -1: no pool club available / inconsistent (never invented). */
static int xch_region_adjust(const ExpCeDef *d,const ExpCeDef *a,const ExpCeEdition *e,
    const ExpCeEdition *p,const ExpCeEdition *sx,uint32_t *nx,uint32_t *nn,uint32_t N,
    const uint32_t *ranked,uint32_t nr,const uint32_t *pool,uint32_t np,uint32_t *xin,uint32_t *nxin)
{
    uint32_t i,k,n=*nn;
    *nxin=0u;
    for(i=0u;i<p->nentrants;++i) {          /* relegated into this region */
        const uint32_t c=p->entrants[i].club.stable_club;
        if(!ed_has_club(sx,c) && xch_region_dyn(a,c,p,sx)==(int)d->division && !xch_up_has(nx,n,c)){
            if(*nxin>=4u || n>=EXP_CE_MAX_ENTRANTS)return -1;
            xin[(*nxin)++]=c;nx[n++]=c;
        }
    }
    for(i=0u;i<sx->nentrants;++i) {         /* promoted out of this region */
        const uint32_t c=sx->entrants[i].club.stable_club;
        if(!ed_has_club(p,c) && ed_has_club(e,c)) {
            for(k=0u;k<n;++k)if(nx[k]==c){nx[k]=nx[--n];break;}
        }
    }
    while(n>N) {                             /* one too many: the worst kept club goes to the pool */
        int done=0;
        for(i=nr;i>0u && !done;--i) {
            const uint32_t c=ranked[i-1u];
            if(xch_up_has(xin,*nxin,c))continue;
            for(k=0u;k<n;++k)if(nx[k]==c){nx[k]=nx[--n];done=1;break;}
        }
        if(!done)return -1;
    }
    for(i=0u;i<np && n<N;++i) {              /* one short: the next pool club by the CE draw order */
        const uint32_t c=pool[i];
        if(xch_up_has(nx,n,c) || ed_has_club(sx,c))continue;
        nx[n++]=c;
    }
    for(i=0u;a->xch_nbr && i<nr && n<N;++i)  /* pool used up: the best ranked relegated club stays */
        if(!xch_up_has(nx,n,ranked[i]) && !ed_has_club(sx,ranked[i]))nx[n++]=ranked[i];
    if(n!=N)return -1;
    *nn=n;
    return 1;
}

/* pool = universe minus members, then the role order of THIS edition: a deterministic CE
 * draw seeded by (competition, year), never catalogue order. pool[0..direct) are the direct
 * entrants, pool[direct] the play-out challenger. Returns the pool size, UINT32_MAX on error. */
static uint32_t pool_roles(const ExpCeDef *d,const ExpCeEdition *e,uint32_t *pool,uint32_t cap)
{
    uint32_t uni[EXP_CE_MAX_POOL_UNIVERSE],nu=pool_universe(d,uni,EXP_CE_MAX_POOL_UNIVERSE),np=0u,i;
    uint64_t seed;
    if(nu==UINT32_MAX)return UINT32_MAX;
    for(i=0u;i<nu;++i) {
        uint32_t j;int in=0;
        for(j=0u;j<e->nentrants;++j)if(e->entrants[j].club.stable_club==uni[i])in=1;
        {   /* v340: a club that now plays in the linked top league is not a free club */
            const ExpCeDef *xa=xch_link(d);
            const ExpCeEdition *top=xa?latest_edition_of(xa->id):NULL;
            if(top && ed_has_club(top,uni[i]))in=1;
        }
        if(!in){if(np>=cap)return UINT32_MAX;pool[np++]=uni[i];}
    }
    if(d->pool_first_listed && e->year==d->first_year)return np;   /* real order of the season before START */
    qsort(pool,np,sizeof *pool,cmp_u32_local);
    seed=UINT64_C(0x9E3779B97F4A7C15)^((uint64_t)d->id<<20)^e->year;
    for(i=np;i>1u;--i) {                       /* Fisher-Yates with a fixed LCG */
        uint32_t j,t;
        seed=seed*UINT64_C(6364136223846793005)+UINT64_C(1442695040888963407);
        j=(uint32_t)((seed>>33)%i);
        t=pool[i-1u];pool[i-1u]=pool[j];pool[j]=t;
    }
    pool_regional_order(d,pool,np);
    return np;
}
/* 1 generated and fully played with a decided tie (loser set), 0 otherwise */
static int playout_losers(const ExpandedUniversalRegistry *r,const ExpCeDef *d,
                          const ExpCeEdition *e,uint32_t *losers)
{
    uint32_t i,n=ExpCe_PlayoutPairCount(d);
    if(!r || !d || !e || !losers || !ExpCe_PlayoutActive(d))return 0;
    for(i=0u;i<n;++i){
        ExpandedClubKey w,l;
        if(playout_pair_skipped(r,d,e,i)){
            ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
            uint32_t nr=0u;uint8_t hi=0,lo=0;
            if(!ExpCe_PlayoutPairRanks(d,i,&hi,&lo) ||
               !ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(0u,1u),&d->phases[0].table,NULL,NULL,
                                   rows,EXP_CE_MAX_ENTRANTS,&nr) || nr<lo)return 0;
            losers[i]=rows[lo-1u].club.stable_club;
        }else{
            if(ExpCeTie_Resolve(r,e->key,EXP_CE_STAGE(EXP_CE_PLAYOUT_PHASE,EXP_CE_KO_GROUP),i+1u,
                                &d->playout.match,&w,&l)!=EXP_CE_TIE_DECIDED)return 0;
            losers[i]=l.stable_club;
        }
    }
    return 1;
}
int ExpCe_PlayoutLoser(const ExpandedUniversalRegistry *r,const ExpCeDef *d,
                       const ExpCeEdition *e,uint32_t *loser)
{
    return ExpCe_PlayoutPairCount(d)==1u && playout_losers(r,d,e,loser);
}
/* 1 generated, 0 not yet / not applicable, -1 blocked (why). */
static int generate_playout(ExpandedUniversalRegistry *r,const ExpCeHost *host,
                            const ExpCeDef *d,ExpCeEdition *e,int32_t today,
                            uint8_t *block,char *why,size_t wl)
{
    ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
    uint32_t nr=0u,leg,pair,nf=0u;
    const ExpCePhaseDef *ph=&d->playout;
    ExpandedUniversalFixture fx[2u*EXP_CE_MAX_PLAYOUT_PAIRS];
    int32_t days[2],anchor;
    *block=EXP_CE_BLOCK_DATA_MISSING;
    if(!ExpCe_PlayoutActive(d) || e->partial)return 0;
    if(phase_complete(r,d,e,0u)!=1)return 0;
    if(ExpCe_PlayoutSkipped(r,d,e))return 0; /* gap rule: no play-out is played */
    if(!ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(0u,1u),&d->phases[0].table,
           host?host->name_cmp:NULL,host?host->user:NULL,rows,EXP_CE_MAX_ENTRANTS,&nr) ||
       nr!=e->nentrants) {
        snprintf(why,wl,"play-out: regular table unavailable");return -1;
    }
    anchor=stage_last_day(r,e->key,0u);
    if(anchor==INT32_MIN || ph->nrel!=ph->match.legs || ph->nrel<1u || ph->nrel>2u) {
        snprintf(why,wl,"play-out: no anchor / relative days mismatch");
        *block=EXP_CE_BLOCK_DATE_PLAN;return -1;
    }
    for(leg=0u;leg<ph->nrel;++leg) {
        days[leg]=anchor+(int32_t)ph->rel[leg];
        if(days[leg]<=today){
            snprintf(why,wl,"play-out: relative day already passed");
            *block=EXP_CE_BLOCK_DATE_PLAN;return -1;
        }
    }
    for(pair=0u;pair<ExpCe_PlayoutPairCount(d);++pair){
        ExpandedClubKey hi,lo,first,second;
        if(playout_pair_skipped(r,d,e,pair))continue;
        if(d->pool_playoff) {   /* v311: upper = just above the direct drop, lower = pool challenger */
            uint32_t pool[EXP_CE_MAX_POOL_UNIVERSE],np=pool_roles(d,e,pool,EXP_CE_MAX_POOL_UNIVERSE);
            if(np==UINT32_MAX || np<d->pool_direct+d->pool_playoff || nr<=d->pool_direct+d->pool_playoff) {
                snprintf(why,wl,"play-out: bottom pool has no challenger");return -1;
            }
            hi=rows[nr-d->pool_direct-1u-pair].club;      /* v387: pair i = i-th club above the direct drop */
            lo=(ExpandedClubKey){e->key.competition.world,pool[d->pool_direct+pair],EXP_PARTICIPANT_CLUB};
        } else {
            uint8_t rh=0,rl=0;
            if(!ExpCe_PlayoutPairRanks(d,pair,&rh,&rl) || nr<rl){
                snprintf(why,wl,"play-out: rank unavailable");return -1;
            }
            hi=rows[rh-1u].club;lo=rows[rl-1u].club;
        }
        if(host && host->club_ok &&
           (!host->club_ok(host->user,hi) || !host->club_ok(host->user,lo))) {
            snprintf(why,wl,"play-out: club has no roster");*block=EXP_CE_BLOCK_ROSTER;return -1;
        }
        /* higher_home 1: the better rank hosts leg 0; 2: it hosts the deciding leg */
        first=ph->higher_home==1u?hi:lo;second=first.stable_club==hi.stable_club?lo:hi;
        for(leg=0u;leg<ph->match.legs;++leg) {
            fixture_base(d,e,&fx[nf]);
            fx[nf].home=leg?second:first;
            fx[nf].away=leg?first:second;
            fx[nf].day_index=days[leg];
            fx[nf].key.stage=EXP_CE_STAGE(EXP_CE_PLAYOUT_PHASE,EXP_CE_KO_GROUP);
            fx[nf].key.tie=pair+1u;fx[nf].key.leg=(uint16_t)leg;
            fx[nf].event_id=fixture_event_id(&fx[nf].key);
            if(!ExpandedUniversal_FixtureValid(&fx[nf])) {
                snprintf(why,wl,"play-out: generated fixture invalid");
                *block=EXP_CE_BLOCK_CAPACITY;return -1;
            }
            ++nf;
        }
    }
    if(!nf)return 0;
    s_sxok=0;   /* v00.13.376 rare path: the stage index is rebuilt on the next read */
    if(!host || !host->insert || !host->insert(host->user,fx,nf)) {
        snprintf(why,wl,"play-out: fixtures rejected by the registry");
        *block=EXP_CE_BLOCK_COLLISION;return -1;
    }
    fprintf(stderr,"[ce-engine] PLAYOUT_GENERATED world=%u competition=%lu year=%u "
        "pairs=%u fixtures=%u source=CE_TABLE no-invented-club=1\n",
        (unsigned)e->key.competition.world,
        (unsigned long)e->key.competition.stable_competition,(unsigned)e->year,
        (unsigned)ExpCe_PlayoutPairCount(d),(unsigned)nf);
    return 1;
}
/* ------------------------------------------------------------------ */
/* lifecycle                                                            */
/* ------------------------------------------------------------------ */
static ExpCeEdition *ed_new(const ExpCeDef *d,uint16_t year,int32_t start)
{
    ExpCeEdition *e;
    if(!ce_grow((void **)&s_ce.eds,&s_ce.ceds,s_ce.neds+1u,sizeof *s_ce.eds))
        return NULL;
    e=&s_ce.eds[s_ce.neds++];
    memset(e,0,sizeof *e);
    e->key.competition=(ExpandedCompetitionKey){d->world,d->id};
    e->key.start_day=start;e->key.sequence=0u;
    e->def_id=d->id;e->year=year;e->state=EXP_CE_ED_CREATED;
    e->rules_hash=d->rules_hash;
    return e;
}
static void ed_log(const char *tag,const ExpCeEdition *e,const char *why)
{
    ExpandedWorldDate s={0};
    (void)ExpandedWorld_IndexToDate(e->key.start_day,&s);
    fprintf(stderr,"[ce-engine] %s world=%u competition=%lu edition=%04u-%02u-%02u "
        "year=%u state=%s phase=%u block=%s why=%s\n",tag,
        (unsigned)e->key.competition.world,
        (unsigned long)e->key.competition.stable_competition,
        (unsigned)s.year,(unsigned)s.month,(unsigned)s.day,(unsigned)e->year,
        ExpCe_StateName(e->state),(unsigned)e->phase,ExpCe_BlockName(e->block),
        why?why:"-");
}
static void ed_block(ExpandedUniversalRegistry *r,const ExpCeHost *host,
                     ExpCeEdition *e,uint8_t block,const char *why)
{
    uint32_t i;
    (void)r;
    if(e->block)return;
    e->block=block;
    snprintf(e->why,sizeof e->why,"%s",why?why:"");
    if(host && host->hold)(void)host->hold(host->user,e->key,1);
    ed_log("EDITION_BLOCKED",e,e->why);
    /* dependents: not-yet-confirmed editions that draw entrants from this
     * competition wait as DEPENDENCY (never consume an unfinished result) */
    for(i=0;i<s_ce.neds;++i) {
        ExpCeEdition *o=&s_ce.eds[i];
        const ExpCeDef *od=def_find(o->def_id);
        uint32_t k;
        if(o==e || o->block || o->state!=EXP_CE_ED_CREATED || !od ||
           o->nentrants)continue; /* listed entrants need no source */
        /* 22/12/2026 (user): a blocked national/regional edition must not stop the CONMEBOL/continental cups: their
         * resolution skips that source (the next sources and the reallocation take its slot) */
        if(od->country==200u)continue;
        for(k=0;k<od->nsources;++k)
            if(od->sources[k].competition==e->key.competition.stable_competition) {
                char w[96];
                snprintf(w,sizeof w,"source competition %lu blocked",
                         (unsigned long)e->key.competition.stable_competition);
                ed_block(r,host,o,EXP_CE_BLOCK_DEPENDENCY,w);
                break;
            }
    }
}
int ExpCe_BlockEdition(ExpandedUniversalRegistry *r,const ExpCeHost *host,
                       ExpandedEditionKey edition,uint8_t block,const char *why)
{
    ExpCeEdition *e=ed_find(edition);
    if(!e || !block)return 0;
    ed_block(r,host,e,block,why);
    return 1;
}
int ExpCe_EditionBlocked(ExpandedEditionKey edition)
{
    const ExpCeEdition *e=ed_find(edition);
    return e && e->block;
}
/* final order: champion first. TABLE last phase: table ranks.
 * KO last phase: winner, runner-up, then losers of earlier KO phases by
 * elimination (latest first), then group non-qualifiers by group rank. */
static void fo_push(ExpCeEdition *e,uint32_t *k,uint32_t club)
{
    uint32_t i;
    for(i=0u;i<*k;++i)if(e->final_order[i]==club)return; /* already placed (bracket graphs) */
    e->final_order[(*k)++]=club;
}
/* v00.13.355 final ranking by data buckets. Selector kinds: 1 winner of
 * (phase a, tie b), 2 loser of (a,b), 3 winners of phase a, 4 losers of
 * phase a, 5 interim ranks a..b. Phases are 0-based here. */
static int ko_side(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e,
                   uint32_t phase,uint32_t tie,int winner,ExpandedClubKey *out)
{
    ExpandedClubKey w,l;
    if(phase<d->nphases && tie==1u && d->phases[phase].dead_gap && !phase_generated(r,e->key,phase)) {
        if(!ko_dead_gap(r,d,e,NULL,phase,&w,&l))return 0;
        *out=winner?w:l;
        return 1;
    }
    if(phase<d->nphases && tie==1u && d->phases[phase].skip_same_club && !phase_generated(r,e->key,phase)) {
        if(!winner || !ko_walkover(r,d,e,NULL,phase,out))return 0;   /* walkover: only the winner exists */
        return 1;
    }
    if(phase>=d->nphases || ExpCeTie_Resolve(r,e->key,EXP_CE_STAGE(phase,EXP_CE_KO_GROUP),tie,
           &d->phases[phase].match,&w,&l)!=EXP_CE_TIE_DECIDED)return 0;
    *out=winner?w:l;
    return 1;
}
/* v430 performance order inside a phase: points per match, goal difference, goals for, stable key. */
static int phase_perf_better(const ExpCeTableRow *a,const ExpCeTableRow *b)
{
    const uint64_t l=(uint64_t)a->points*(uint64_t)(b->played?b->played:1u);
    const uint64_t rr=(uint64_t)b->points*(uint64_t)(a->played?a->played:1u);
    const int64_t da=(int64_t)a->goals_for-(int64_t)a->goals_against;
    const int64_t db=(int64_t)b->goals_for-(int64_t)b->goals_against;
    if(l!=rr)return l>rr;
    if(da!=db)return da>db;
    if(a->goals_for!=b->goals_for)return a->goals_for>b->goals_for;
    return a->club.stable_club<b->club.stable_club;
}
/* Qualification order within the same reached phase. Exact PPG, then cumulative
 * GD/GF. CE edition lot (same established draw mechanism); completed final_order
 * is already serialized. Distinct club keys yield distinct xorshift inputs. */
static uint64_t campaign_lot(const ExpCeEdition *e,uint32_t phase,uint32_t club)
{
    uint64_t s=draw_seed(e,phase)^UINT64_C(0x50504743414D5041)^
        ((uint64_t)club*UINT64_C(0x9E3779B97F4A7C15));
    return draw_next(&s);
}
static int campaign_ppg_better(const ExpCeEdition *e,uint32_t phase,
                               const ExpCeTableRow *a,const ExpCeTableRow *b)
{
    const uint64_t x=(uint64_t)a->points*b->played,y=(uint64_t)b->points*a->played;
    const int64_t da=(int64_t)a->goals_for-a->goals_against;
    const int64_t db=(int64_t)b->goals_for-b->goals_against;
    if(x!=y)return x>y;
    if(da!=db)return da>db;
    if(a->goals_for!=b->goals_for)return a->goals_for>b->goals_for;
    return campaign_lot(e,phase,a->club.stable_club)<campaign_lot(e,phase,b->club.stable_club);
}
/* Add earlier ordinary stages once per candidate. Only candidates from the
 * last reached phase enter this bucket; missing/duplicate membership fails closed. */
static int campaign_add_previous(const ExpandedUniversalRegistry *r,const ExpCeDef *d,
                                 const ExpCeEdition *e,const ExpCeHost *host,
                                 uint32_t phase,ExpCeTableRow *all,uint32_t n)
{
    uint32_t p,g,i,j;
    for(i=0u;i<n;++i) {
        if(!all[i].played)return 0;
        for(j=0u;j<i;++j)if(ExpandedClubKey_Equal(all[i].club,all[j].club))return 0;
    }
    for(p=0u;p<phase;++p) {
        uint8_t seen[EXP_CE_MAX_ENTRANTS]={0};
        const ExpCePhaseDef *ph=&d->phases[p];
        if(phase_complete(r,d,e,p)!=1)return 0;
        for(g=1u;g<=ph->groups;++g) {
            ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];uint32_t used=0u;
            if(!ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(p,g),&ph->table,
                host?host->name_cmp:NULL,host?host->user:NULL,rows,EXP_CE_MAX_ENTRANTS,&used))return 0;
            for(i=0u;i<n;++i)for(j=0u;j<used;++j)if(ExpandedClubKey_Equal(all[i].club,rows[j].club)){
                if(seen[i]++ || !rows[j].played ||
                   UINT32_MAX-all[i].played<rows[j].played || UINT32_MAX-all[i].points<rows[j].points ||
                   UINT32_MAX-all[i].goals_for<rows[j].goals_for || UINT32_MAX-all[i].goals_against<rows[j].goals_against)return 0;
                all[i].played+=rows[j].played;all[i].points+=rows[j].points;
                all[i].goals_for+=rows[j].goals_for;all[i].goals_against+=rows[j].goals_against;
            }
        }
        for(i=0u;i<n;++i)if(seen[i]!=1u)return 0;
    }
    return 1;
}
static int bucket_order(const ExpandedUniversalRegistry *r,const ExpCeDef *d,ExpCeEdition *e,
                        const ExpCeHost *host)
{
    ExpandedClubKey ir[EXP_CE_MAX_ENTRANTS];
    uint32_t ni=0u,b,k=0u;
    /* a final ranking of explicit selectors does not need an interim campaign order: only the selectors
     * that ask for it (INTERIM, REST) require one */
    if(!interim_ranking(r,d,e,host,ir,&ni))ni=0u;
    for(b=0;b<d->nbuckets;++b) {
        ExpandedClubKey set[EXP_CE_MAX_ENTRANTS];
        uint32_t ns=0u,s2,i,j;
        for(s2=0;s2<d->buckets[b].nsel;++s2) {
            const uint8_t kind=d->buckets[b].sel[s2].kind,a=d->buckets[b].sel[s2].a,bb=d->buckets[b].sel[s2].b;
            if(kind==1u||kind==2u) {
                if(ns>=EXP_CE_MAX_ENTRANTS || !ko_side(r,d,e,a,bb,kind==1u,&set[ns]))return 0;
                ++ns;
            } else if(kind==3u||kind==4u) {
                const uint32_t ties=ko_ties(r,e->key,a);
                uint32_t t;
                if(!ties)return 0;
                for(t=1;t<=ties;++t){if(ns>=EXP_CE_MAX_ENTRANTS || !ko_side(r,d,e,a,t,kind==3u,&set[ns]))return 0;++ns;}
            } else if(kind==5u) {
                uint32_t q;
                if(!a || bb<a || bb>ni)return 0;
                for(q=a;q<=bb;++q){if(ns>=EXP_CE_MAX_ENTRANTS)return 0;set[ns++]=ir[q-1u];}
            } else if(kind==8u) {   /* rank bb of the single-group table phase a */
                ExpCeTableRow tr[EXP_CE_MAX_ENTRANTS];
                uint32_t used=0u;
                if(a>=d->nphases || d->phases[a].kind!=EXP_CE_PHASE_TABLE || d->phases[a].groups!=1u || !bb ||
                   !ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(a,1u),&d->phases[a].table,
                       host?host->name_cmp:NULL,host?host->user:NULL,tr,EXP_CE_MAX_ENTRANTS,&used) || bb>used ||
                   ns>=EXP_CE_MAX_ENTRANTS)return 0;
                set[ns++]=tr[bb-1u].club;
            } else if(kind==9u) {   /* rank bb over ALL groups of the TABLE phase a */
                ExpCeTableRow all[EXP_CE_MAX_ENTRANTS];
                uint8_t grp[EXP_CE_MAX_ENTRANTS],rk2[EXP_CE_MAX_ENTRANTS];
                uint32_t na=0u;
                if(a>=d->nphases || d->phases[a].kind!=EXP_CE_PHASE_TABLE || !bb ||
                   !overall_rows(r,d,e,host,a,all,grp,rk2,&na) || bb>na || ns>=EXP_CE_MAX_ENTRANTS)return 0;
                set[ns++]=all[bb-1u].club;
            } else if(kind==7u) {   /* v00.13.360 the allocation's qualified teams (slots won) */
                ExpCeEntrant qv[EXP_CE_MAX_ENTRANTS];
                uint32_t nq=0u,q;
                if(!alloc_qualified(r,d,e,qv,&nq))return 0;
                for(q=0;q<nq;++q){if(ns>=EXP_CE_MAX_ENTRANTS)return 0;set[ns++]=qv[q].club;}
            } else if(kind==6u) {   /* v00.13.357 every entrant not placed yet, interim order */
                uint32_t q,z;
                for(q=0;q<ni;++q) {
                    int placed=0;
                    for(z=0;z<k;++z)if(e->final_order[z]==ir[q].stable_club)placed=1;
                    for(z=0;z<ns;++z)if(ExpandedClubKey_Equal(set[z],ir[q]))placed=1;
                    if(!placed){if(ns>=EXP_CE_MAX_ENTRANTS)return 0;set[ns++]=ir[q];}
                }
            } else if(kind==10u || kind==11u) {  /* phase rest: single-phase or cumulative PPG/GD/GF/lot */
                const ExpCePhaseDef *ph=(a<d->nphases)?&d->phases[a]:NULL;
                ExpCeTableRow all[EXP_CE_MAX_ENTRANTS],tmp;
                uint32_t na=0u,g2,r2,z2,w;
                if(!ph || ph->kind!=EXP_CE_PHASE_TABLE || !ph->groups)return 0;
                for(g2=0u;g2<ph->groups;++g2) {
                    ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];uint32_t used=0u;
                    if(!ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(a,g2+1u),&ph->table,
                           host?host->name_cmp:NULL,host?host->user:NULL,rows,EXP_CE_MAX_ENTRANTS,&used))return 0;
                    if(used>EXP_CE_MAX_ENTRANTS-na)return 0;
                    for(r2=0u;r2<used;++r2)all[na++]=rows[r2];
                }
                w=0u;
                for(r2=0u;r2<na;++r2) {
                    int placed=0;
                    for(z2=0u;z2<k;++z2)if(e->final_order[z2]==all[r2].club.stable_club)placed=1;
                    for(z2=0u;z2<ns;++z2)if(ExpandedClubKey_Equal(set[z2],all[r2].club))placed=1;
                    if(!placed)all[w++]=all[r2];
                }
                na=w;
                if(kind==11u && (!na || phase_complete(r,d,e,a)!=1 ||
                   !campaign_add_previous(r,d,e,host,a,all,na)))return 0;
                for(r2=1u;r2<na;++r2) {
                    tmp=all[r2];z2=r2;
                    while(z2>0u && (kind==11u?campaign_ppg_better(e,a,&tmp,&all[z2-1u]):
                       phase_perf_better(&tmp,&all[z2-1u]))) {all[z2]=all[z2-1u];--z2;}
                    all[z2]=tmp;
                }
                for(r2=0u;r2<na;++r2) {
                    if(ns>=EXP_CE_MAX_ENTRANTS)return 0;
                    set[ns++]=all[r2].club;
                }
            } else return 0;
        }
        if(d->buckets[b].by_interim==2u) {   /* "CAMPAIGN": points, wins, goal difference, goals of every match */
            for(i=1;i<ns;++i){
                const ExpandedClubKey x=set[i];
                for(j=i;j>0 && campaign_better(r,e,host,EXP_CE_MAX_PHASES,x,set[j-1u]);--j)set[j]=set[j-1u];
                set[j]=x;
            }
        } else if(d->buckets[b].by_interim) {   /* stable order by interim rank */
            for(i=1;i<ns;++i){
                ExpandedClubKey x=set[i];uint32_t rx=0,ry;
                for(rx=0;rx<ni && !ExpandedClubKey_Equal(ir[rx],x);++rx){}
                j=i;
                while(j>0){
                    for(ry=0;ry<ni && !ExpandedClubKey_Equal(ir[ry],set[j-1u]);++ry){}
                    if(ry<=rx)break;
                    set[j]=set[j-1u];--j;
                }
                set[j]=x;
            }
        }
        for(i=0;i<ns;++i) {
            for(j=0;j<k;++j)if(e->final_order[j]==set[i].stable_club)return 0;   /* placed twice */
            if(k>=EXP_CE_MAX_ENTRANTS)return 0;
            e->final_order[k++]=set[i].stable_club;
        }
    }
    if(k!=e->nentrants) {
        fprintf(stderr,"[ce-engine] BUCKET_FAIL def=%lu placed=%lu/%u\n",
                (unsigned long)d->id,(unsigned long)k,(unsigned)e->nentrants);
        return 0;   /* every entrant exactly once */
    }
    e->nfinal=k;
    return 1;
}
/* League ranking of a grouped native season: the clubs of `rank_phase`, all group firsts then all seconds
 * and so on (inside one rank: points, goal difference, goals, away goals, draw), then everybody else in
 * the order of the final ranking. */
static int merged_group_ranking(const ExpandedUniversalRegistry *r,const ExpCeDef *d,ExpCeEdition *e,
                                const ExpCeHost *host)
{
    const uint32_t phase=d->rank_phase-1u;
    const ExpCePhaseDef *ph;
    ExpCeTableRow rows[EXP_CE_MAX_GROUPS][EXP_CE_MAX_ENTRANTS];
    uint32_t used[EXP_CE_MAX_GROUPS]={0},g,rank,k=0u,i,j;
    if(phase>=d->nphases || (ph=&d->phases[phase])->kind!=EXP_CE_PHASE_TABLE || !ph->groups)return 0;
    for(g=0u;g<ph->groups;++g)
        if(!ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(phase,g+1u),&ph->table,
               host?host->name_cmp:NULL,host?host->user:NULL,rows[g],EXP_CE_MAX_ENTRANTS,&used[g]))return 0;
    for(rank=0u;rank<EXP_CE_MAX_ENTRANTS;++rank) {
        const ExpCeTableRow *at[EXP_CE_MAX_GROUPS];
        uint64_t lot[EXP_CE_MAX_GROUPS];
        uint32_t n=0u;
        for(g=0u;g<ph->groups;++g)if(rank<used[g]) {
            const ExpCeTableRow *x=&rows[g][rank];
            uint64_t s=draw_seed(e,phase)^((uint64_t)x->club.stable_club*UINT64_C(0xA24BAED4963EE407));
            const uint64_t l=draw_next(&s);
            for(i=n;i && cross_group_better(x,l,at[i-1u],lot[i-1u]);--i){at[i]=at[i-1u];lot[i]=lot[i-1u];}
            at[i]=x;lot[i]=l;++n;
        }
        if(!n)break;
        for(i=0u;i<n && k<e->nentrants;++i)e->regular_order[k++]=at[i]->club.stable_club;
    }
    for(i=0u;i<e->nfinal && k<e->nentrants;++i) {
        for(j=0u;j<k && e->regular_order[j]!=e->final_order[i];++j){}
        if(j==k)e->regular_order[k++]=e->final_order[i];
    }
    if(k!=e->nentrants)return 0;
    e->nregular=k;
    return 1;
}
static int final_order(const ExpandedUniversalRegistry *r,const ExpCeDef *d,
                       ExpCeEdition *e,const ExpCeHost *host)
{
    int32_t p;
    uint32_t k=0u;
    e->nfinal=0u;
    if(d->nbuckets)return bucket_order(r,d,e,host);
    if(d->layout==EXP_CE_LAYOUT_THREE_CORNER)return corner_order(r,d,e);
    const int skipped=d->origin==EXP_CE_ORIGIN_LEAGUE && ExpCe_FinalsSkipped(r,d,e);
    /* composed graphs revisit clubs in several tables: every table counts from rank 1 and a club keeps its
     * first (best) place; a "title" tie puts its winner and loser on top. */
    int composed=0;
    for(p=0;p<(int32_t)d->nphases;++p)if(d->phases[p].ncompose || d->phases[p].title)composed=1;
    for(p=0;!skipped && p<(int32_t)d->nphases;++p)if(d->phases[p].title) {
        ExpandedClubKey w,l;
        if(d->phases[p].dead_gap && !phase_generated(r,e->key,(uint32_t)p))break;   /* no decider: the table stands */
        if(d->phases[p].kind!=EXP_CE_PHASE_KNOCKOUT)return 0;
        ExpCeMatchRules pm=phase_match_rules(d,&d->phases[p],e->year);
        if(ExpCeTie_Resolve(r,e->key,EXP_CE_STAGE(p,EXP_CE_KO_GROUP),1u,&pm,&w,&l)!=EXP_CE_TIE_DECIDED) {
            /* a title tie with the same club on both sides (skip_same_club) is a walkover: that club is champion */
            if(!ko_walkover(r,d,e,host,(uint32_t)p,&w)){
                fprintf(stderr,"[ce-engine] FINAL_ORDER_TITLE_UNRESOLVED def=%lu year=%u phase=%d\n",(unsigned long)d->id,(unsigned)e->year,(int)p);
                return 0;
            }
            fo_push(e,&k,w.stable_club);
            break;
        }
        fo_push(e,&k,w.stable_club);fo_push(e,&k,l.stable_club);
        break;
    }
    for(p=skipped?0:(int32_t)d->nphases-1;p>=0;--p) {
        const ExpCePhaseDef *ph=&d->phases[p];
        if(ph->kind==EXP_CE_PHASE_TABLE) {
            ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
            uint32_t used=0u,rank,g;
            const uint32_t from=((uint32_t)p+1u==d->nphases || skipped || composed)?1u:(uint32_t)ph->qualify+1u;
            /* v309: ranks ABOVE the first qualifying rank (e.g. the two directly
             * promoted Serie B clubs) did not play the finals; they follow the
             * finals result in the title order (rollover uses regular_order) */
            if(!skipped && (uint32_t)p+1u!=d->nphases && ph->qualify_from>1u)
                for(rank=1u;rank<ph->qualify_from;++rank)
                    for(g=1u;g<=ph->groups;++g) {
                        if(!ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(p,g),&ph->table,
                               host?host->name_cmp:NULL,host?host->user:NULL,
                               rows,EXP_CE_MAX_ENTRANTS,&used))return 0;
                        if(used>=rank) {
                            if(k>=EXP_CE_MAX_ENTRANTS)return 0;
                            e->final_order[k++]=rows[rank-1u].club.stable_club;
                        }
                    }
            if(ph->split_n || ph->compose_ranked) {   /* the whole upper group ranks above the whole next one */
                for(g=1u;g<=ph->groups;++g) {
                    if(!ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(p,g),&ph->table,
                           host?host->name_cmp:NULL,host?host->user:NULL,
                           rows,EXP_CE_MAX_ENTRANTS,&used) || k+used>EXP_CE_MAX_ENTRANTS)return 0;
                    for(rank=0u;rank<used;++rank) {
                        if(ph->compose_ranked)fo_push(e,&k,rows[rank].club.stable_club);   /* a later decider placed it */
                        else e->final_order[k++]=rows[rank].club.stable_club;
                    }
                }
                break;                  /* every club is placed: the earlier phase adds nothing */
            }
            for(rank=from;rank<=EXP_CE_MAX_ENTRANTS;++rank) {
                int any=0;
                for(g=1u;g<=ph->groups;++g) {
                    if(!ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(p,g),&ph->table,
                           host?host->name_cmp:NULL,host?host->user:NULL,
                           rows,EXP_CE_MAX_ENTRANTS,&used))return 0;
                    if(used>=rank) {
                        if(k>=EXP_CE_MAX_ENTRANTS)return 0;
                        if(composed)fo_push(e,&k,rows[rank-1u].club.stable_club);
                        else e->final_order[k++]=rows[rank-1u].club.stable_club;
                        any=1;
                    }
                }
                if(!any)break;
            }
        } else {
            const uint32_t ties=ko_ties(r,e->key,(uint32_t)p);
            uint32_t t;
            if(!ties && ph->dead_gap && !phase_generated(r,e->key,(uint32_t)p))continue;   /* tie not played */
            if((uint32_t)p+1u==d->nphases) {
                /* 04/12/2026 a qualifying cup may close with several ties (not a league):
                 * every winner first, in tie order, then the beaten clubs */
                ExpandedClubKey w,l;
                uint32_t side;
                if(!ties) {      /* a final with the same club on both sides (skip_same_club) is a walkover: that club passes */
                    ExpandedClubKey wc;
                    if(ph->skip_same_club && ko_walkover(r,d,e,host,(uint32_t)p,&wc)){fo_push(e,&k,wc.stable_club);continue;}
                    return 0;
                }
                if(ties!=1u && d->origin==EXP_CE_ORIGIN_LEAGUE)return 0;
                { ExpCeMatchRules pm=phase_match_rules(d,ph,e->year);
                for(side=0u;side<2u;++side)
                    for(t=1u;t<=ties;++t) {
                        if(ExpCeTie_Resolve(r,e->key,EXP_CE_STAGE(p,EXP_CE_KO_GROUP),t,
                               &pm,&w,&l)!=EXP_CE_TIE_DECIDED ||
                           k>=EXP_CE_MAX_ENTRANTS)return 0;
                        fo_push(e,&k,side?l.stable_club:w.stable_club);
                    }
                }
            } else {
                ExpCeMatchRules pm=phase_match_rules(d,ph,e->year);
                for(t=1u;t<=ties;++t) {
                    ExpandedClubKey w,l;
                    if(ExpCeTie_Resolve(r,e->key,EXP_CE_STAGE(p,EXP_CE_KO_GROUP),
                           t,&pm,&w,&l)!=EXP_CE_TIE_DECIDED ||
                       k>=EXP_CE_MAX_ENTRANTS)return 0;
                    fo_push(e,&k,l.stable_club);
                }
            }
        }
    }
    e->nfinal=k;
    if(d->origin==EXP_CE_ORIGIN_LEAGUE && d->nphases>1u) {
        ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
        uint32_t nr=0u,i;
        if(e->partial || k!=e->nentrants)return 0;
        if(d->native_graph && d->phases[0].groups>1u) {
            /* Complete final order is a closure witness, not a merged regular
             * ranking. Movement must use explicit group/phase selectors. */
            uint32_t j;
            for(i=0u;i<k;++i) {
                if(!entrant_has(e->entrants,e->nentrants,(ExpandedClubKey){d->world,e->final_order[i],EXP_PARTICIPANT_CLUB}))return 0;
                for(j=0u;j<i;++j)if(e->final_order[j]==e->final_order[i])return 0;
            }
            e->nregular=0u;
            return d->rank_phase?merged_group_ranking(r,d,e,host):1;
        }
        if(d->phases[0].groups!=1u ||
           !ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(0u,1u),&d->phases[0].table,
                host?host->name_cmp:NULL,host?host->user:NULL,
                rows,EXP_CE_MAX_ENTRANTS,&nr) || nr!=e->nentrants)return 0;
        for(i=0;i<nr;++i)e->regular_order[i]=rows[i].club.stable_club;
        e->nregular=d->renew_by_ranks?0u:nr;   /* movements by final ranking: the later phases count */
    }
    return k>=2u;
}
static uint32_t league_rank_count(const ExpCeEdition *e)
{return e->nregular?e->nregular:e->nfinal;}
static uint32_t league_rank_at(const ExpCeEdition *e,uint32_t i)
{return e->nregular?e->regular_order[i]:e->final_order[i];}
/* latest COMPLETED/ARCHIVED edition of a competition (source of entrants) */
static const ExpCeEdition *latest_closed(uint32_t competition,int *blocked)
{
    const ExpCeEdition *best=NULL;
    uint32_t i;
    *blocked=0;
    for(i=0;i<s_ce.neds;++i) {
        const ExpCeEdition *o=&s_ce.eds[i];
        if(o->key.competition.stable_competition!=competition)continue;
        if(o->block && o->state<EXP_CE_ED_COMPLETED)*blocked=1;
        if(o->state<EXP_CE_ED_COMPLETED || !o->nfinal)continue;
        if(o->partial){*blocked=1;continue;} /* not a sporting result */
        if(!best || o->key.start_day>best->key.start_day)best=o;
    }
    return best;
}
/* v341: the source edition a dependent edition (starting at `dep_start`) must use. Among the
 * editions of `competition` that END (their own expiry, from their definition) no later than
 * `dep_start`, the one that started last: complete -> use it; not complete -> the dependent edition
 * WAITS (pending) or is blocked (blocked). This ties an annual dependency to the right season (the
 * Championship of 2027 needs the 2027 league seasons, not the closed 2026 ones) while a cup played
 * in December still uses the last season that finished (Supercoppa 2027 <- league 2026/27).
 * NULL with neither flag: no edition ends before dep_start, the caller falls back to latest_closed. */
static const ExpCeEdition *source_for(uint32_t competition,int32_t dep_start,int *blocked,int *pending)
{
    const ExpCeEdition *best=NULL;
    const ExpCeDef *d=def_find(competition);
    uint32_t i;
    *blocked=0;*pending=0;
    if(!d)return NULL;
    for(i=0;i<s_ce.neds;++i) {
        const ExpCeEdition *o=&s_ce.eds[i];
        int32_t end=0;
        if(o->key.competition.stable_competition!=competition || o->partial)continue;
        {   int ok=edition_expiry_day(d,o->year,o->key.start_day,&end);
            int p;
            /* a league whose last phase is a finals series with relative days has no absolute end:
             * its regular-season window is the earliest the competition can end */
            for(p=(int)d->nphases-1;p>=0 && !ok;--p)
                if(d->phases[p].has_window)
                    ok=md_on_or_after(d->phases[p].window.last_m,d->phases[p].window.last_d,o->key.start_day,&end);
            if(!ok || end>dep_start || o->key.start_day>=dep_start)continue;
        }
        if(!best || o->key.start_day>best->key.start_day)best=o;
    }
    if(!best)return NULL;
    if(best->state>=EXP_CE_ED_COMPLETED && best->nfinal)return best;
    if(best->block)*blocked=1; else *pending=1;
    return NULL;
}
/* JSON successor: entrants from the source specs, with provenance.
 * 1 confirmed, 0 wait (source not complete yet), -1 blocked (why). */
/* Same sporting year, exact source edition; no latest-closed fallback.
 * The regular table may be complete while its independent playout is active.
 * Only actual OG-backed results are read. */
static int ranked_source(const ExpCeDef *d,const ExpCeEdition *e,uint32_t id,
                         const ExpCeEdition **out)
{
    uint32_t i;const ExpCeDef *sd=def_find(id);const ExpCeEdition *src=NULL;
    if(!sd || sd->world!=d->world || sd->country!=d->country || sd->missing[0])return -1;
    for(i=0u;i<s_ce.neds;++i){
        const ExpCeEdition *x=&s_ce.eds[i];
        if(x->def_id!=id || x->year!=e->year)continue;
        if(src || x->key.start_day>=e->key.start_day)return -1;
        src=x;
    }
    if(!src)return 0;
    if(src->partial || src->block)return -1;
    if(!src->nentrants && src->state<EXP_CE_ED_COMPLETED)return 0;
    if(src->participant_kind!=EXP_PARTICIPANT_CLUB)return -1;
    *out=src;return 1;
}
static int resolve_ranked_playoff(const ExpandedUniversalRegistry *r,const ExpCeHost *host,
                                  const ExpCeDef *d,ExpCeEdition *e,char *why,size_t wl)
{
    ExpCeRpRow rows[EXP_CE_RP_ROWS];
    ExpCeRpSlot slots[EXP_CE_RP_ENTRANTS];
    ExpCeRpSpec spec={0};const ExpCeEdition *sources[EXP_CE_MAX_GROUPS];
    uint32_t i,j,n=0u,ns=0u,clubs=0u,games=0u,winner=0u,runner=0u;
    uint64_t seed=draw_seed(e,0u);
    spec.groups=d->ranked_groups;spec.first=d->ranked_first;spec.last=d->ranked_last;
    memcpy(spec.entry,d->ranked_entry,sizeof spec.entry);
    spec.wildcard=(uint8_t)(d->ranked_wildcard!=0u);spec.eligible_first=d->ranked_eligible_first;
    spec.eligible_last=d->ranked_eligible_last;spec.fallback=d->ranked_fallback;spec.wildcard_join=d->ranked_wildcard_join;
    for(i=0u;i<d->ranked_groups;++i){
        const ExpCeDef *sd=def_find(d->ranked_leagues[i]);const ExpCeEdition *src=NULL;
        ExpCeTableRow table[EXP_CE_MAX_ENTRANTS];uint32_t nr=0u,expected;
        int rs=ranked_source(d,e,d->ranked_leagues[i],&src);
        if(rs==0)return 0;
        if(rs<0 || !sd || sd->origin!=EXP_CE_ORIGIN_LEAGUE || sd->phases[0].kind!=EXP_CE_PHASE_TABLE ||
           sd->phases[0].groups!=1u || sd->phases[0].extras.rounds || sd->clubs<=d->ranked_last ||
           (spec.wildcard && (spec.eligible_last>sd->clubs || spec.fallback>sd->clubs)))goto fail;
        if(phase_complete(r,sd,src,0u)!=1){
            if(src->state>=EXP_CE_ED_COMPLETED)goto fail; /* pruned or inconsistent */
            return 0;
        }
        expected=(sd->clubs-1u)*sd->phases[0].meetings;
        if((i && (clubs!=sd->clubs || games!=expected)) ||
           !ExpCeTable_Compute(r,src->key,EXP_CE_STAGE(0u,1u),&sd->phases[0].table,
              host?host->name_cmp:NULL,host?host->user:NULL,table,EXP_CE_MAX_ENTRANTS,&nr) ||
           nr!=sd->clubs || n>EXP_CE_RP_ROWS-nr)goto fail;
        clubs=sd->clubs;games=expected;sources[i]=src;
        for(j=0u;j<nr;++j){
            if(table[j].club.world!=d->world || table[j].club.kind!=EXP_PARTICIPANT_CLUB ||
               table[j].played!=expected)goto fail;
            rows[n]=(ExpCeRpRow){table[j].club.stable_club,table[j].points,table[j].wins,
                table[j].goals_for,n+1u,(uint8_t)(i+1u),(uint8_t)(j+1u)};
            ++n;
        }
    }
    if(d->ranked_wildcard){
        const ExpCeEdition *src=NULL;int rs=ranked_source(d,e,d->ranked_wildcard,&src);
        if(rs==0)return 0;
        if(rs<0)goto fail;
        if(src->state<EXP_CE_ED_COMPLETED)return 0;
        if(src->nfinal<2u)goto fail;
        winner=src->final_order[0];runner=src->final_order[1];
        if(!ExpCeRp_Find(rows,n,winner) || !ExpCeRp_Find(rows,n,runner))goto fail;
    }
    /* Frozen deterministic CE lot only for otherwise indistinguishable ranks. */
    for(i=n;i>1u;--i){j=(uint32_t)(draw_next(&seed)%i);
        {uint32_t x=rows[i-1u].lot;rows[i-1u].lot=rows[j].lot;rows[j].lot=x;}}
    if(!ExpCeRp_Select(&spec,rows,n,winner,runner,slots,&ns))goto fail;
    for(i=0u;i<ns;++i){
        const ExpCeRpSlot *x=&slots[i];const ExpCeEdition *src=sources[x->group-1u];
        e->entrants[i]=(ExpCeEntrant){
            (ExpandedClubKey){d->world,x->club,EXP_PARTICIPANT_CLUB},EXP_CE_SRC_LEAGUE_RANK,
            x->rank,x->group,x->seed,x->join,src->def_id,src->key.start_day};
    }
    e->nentrants=ns;return 1;
fail:
    snprintf(why,wl,"ranked_playoff: incomplete/inconsistent source tables or wildcard");
    return -2;
}
/* Read the completed regular tables of exactly this edition year, never a
 * prior closed season or the finals winner. Unequal league sizes are valid.
 * All source clubs must be disjoint; no interregional H2H is applicable. */
static int resolve_regional_rank(const ExpandedUniversalRegistry *r,const ExpCeHost *host,
                                 const ExpCeDef *d,ExpCeEdition *e,char *why,size_t wl)
{
    ExpCeRegionalRankRow rows[EXP_CE_RP_ENTRANTS],selected[EXP_CE_RP_ENTRANTS];
    const ExpCeEdition *sources[EXP_CE_MAX_GROUPS];
    uint8_t joins[EXP_CE_MAX_ENTRANTS+1u];
    uint32_t i,j,k,n=0u;
    const uint32_t ranks=d->regional_rank_each+(d->regional_rank_extra!=0u);
    if(!regional_rank_valid(d))goto fail;
    for(i=0;i<d->regional_rank_n;++i){
        const ExpCeDef *sd=def_find(d->regional_rank_leagues[i]);
        const ExpCeEdition *src=NULL;
        ExpCeTableRow table[EXP_CE_MAX_ENTRANTS];
        uint32_t nr=0u,expected;
        int rs=ranked_source(d,e,d->regional_rank_leagues[i],&src);
        if(!rs)return 0;
        if(rs<0 || !sd || sd->origin!=EXP_CE_ORIGIN_LEAGUE || sd->phases[0].kind!=EXP_CE_PHASE_TABLE ||
           sd->phases[0].groups!=1u || sd->phases[0].extras.rounds || sd->clubs<ranks ||
           src->nentrants!=sd->clubs)goto fail;
        if(phase_complete(r,sd,src,0u)!=1){
            if(src->state>=EXP_CE_ED_COMPLETED)goto fail;
            return 0;
        }
        expected=(sd->clubs-1u)*sd->phases[0].meetings;
        if(!ExpCeTable_Compute(r,src->key,EXP_CE_STAGE(0u,1u),&sd->phases[0].table,
              host?host->name_cmp:NULL,host?host->user:NULL,table,EXP_CE_MAX_ENTRANTS,&nr) ||
           nr!=sd->clubs || n>EXP_CE_RP_ENTRANTS-ranks)goto fail;
        for(j=0;j<nr;++j){
            if(table[j].club.world!=d->world || table[j].club.kind!=EXP_PARTICIPANT_CLUB ||
               table[j].rank!=j+1u || table[j].played!=expected ||
               !ed_has_club(src,table[j].club.stable_club))goto fail;
            for(k=0;k<i;++k)if(ed_has_club(sources[k],table[j].club.stable_club))goto fail;
            if(j<ranks)rows[n++]=(ExpCeRegionalRankRow){table[j].club.stable_club,
                table[j].goals_for,table[j].goals_against,(uint8_t)(i+1u),(uint8_t)(j+1u),
                table[j].wins,table[j].away_goals_for,
                (uint32_t)((((uint64_t)table[j].club.stable_club*UINT64_C(0x9E3779B97F4A7C15))^
                    ((uint64_t)e->year*UINT64_C(0xC2B2AE3D27D4EB4F)))>>32)};
        }
        sources[i]=src;
    }
    if(!ExpCeRegionalRank_Select(rows,n,d->regional_rank_n,d->regional_rank_each,
             d->regional_rank_extra,selected,EXP_CE_RP_ENTRANTS))goto fail;
    if(seeded_bracket_joins(d,joins)!=d->regional_rank_slots_n)goto fail;
    for(i=0;i<d->regional_rank_slots_n;++i){
        const ExpCeRegionalRankRow *x=&selected[d->regional_rank_slots[i]-1u];
        const ExpCeEdition *src=sources[x->group-1u];
        e->entrants[i]=(ExpCeEntrant){
            (ExpandedClubKey){d->world,x->club,EXP_PARTICIPANT_CLUB},EXP_CE_SRC_LEAGUE_RANK,
            x->rank,x->group,(uint8_t)(i+1u),joins[i+1u],src->def_id,src->key.start_day};
    }
    e->nentrants=d->regional_rank_slots_n;return 1;
fail:
    snprintf(why,wl,"regional_rank: source table incomplete, overlap or unresolved rank tie");
    return -2;
}
/* v00.13.388: edition of `comp` of the same season (year) with confirmed participants */
static const ExpCeEdition *same_season_edition(uint32_t comp,uint16_t year)
{
    uint32_t i;
    for(i=0;i<s_ce.neds;++i) {
        const ExpCeEdition *o=&s_ce.eds[i];
        if(o->key.competition.stable_competition==comp && o->year==year && o->nentrants)return o;
    }
    return NULL;
}
/* A club of "promotion_exclude" with a family list is blocked only while a club of the same
 * family (itself excluded) occupies the destination division (the division above, next season if
 * already known, otherwise the current one). Without family list the exclusion is unconditional. */
static int promo_excl_now(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e,uint32_t club)
{
    uint32_t q;int idx=-1;
    (void)r;
    for(q=0u;q<d->promo_excl_n;++q)if(d->promo_excl[q]==club){idx=(int)q;break;}
    if(idx<0)return 0;
    if(!d->promo_fam_n[idx] || !d->division)return 1;
    {
        const uint32_t upid=ExpCe_LeagueCompetitionId(d->country,d->comp_id,(uint8_t)(d->division-1u));
        const ExpCeEdition *up=same_season_edition(upid,(uint16_t)(e->year+1u));
        if(!up)up=same_season_edition(upid,e->year);
        if(!up)return 1;
        for(q=0u;q<d->promo_fam_n[idx] && q<8u;++q) {
            const uint32_t m=d->promo_fam[idx][q];
            if(m!=club && ed_has_club(up,m))return 1;
        }
        return 0;
    }
}
/* Opt-in exact source: distinguish unknown membership from a permanently
 * invalid source, without waiting forever for a blocked indirect dependency. */
static int exact_season_members(uint32_t comp,const ExpCeEdition *target,const ExpCeEdition **out)
{
    const ExpCeDef *sd=def_find(comp);
    const ExpCeEdition *m=NULL;uint32_t i;
    *out=NULL;
    if(!sd || sd->world!=target->key.competition.world || sd->missing[0])return -1;
    for(i=0;i<s_ce.neds;++i) {
        const ExpCeEdition *x=&s_ce.eds[i];
        if(x->def_id!=comp || x->year!=target->year)continue;
        if(m || x->block || x->partial || x->key.competition.world!=target->key.competition.world)return -1;
        m=x;
    }
    if(!m || !m->nentrants)return 0;
    for(i=0;i<m->nentrants;++i)
        if(m->entrants[i].club.kind!=EXP_PARTICIPANT_CLUB ||
           m->entrants[i].club.world!=target->key.competition.world)return -1;
    *out=m;return 1;
}
/* A completed annual table has exactly the same membership in both
 * tournaments. Expected counts are calculated from the actual durable
 * group membership and certified RR rules, never from observed results. */
static uint32_t s_ann_def,s_ann_year;
static int annual_fail(int code)
{
    static uint64_t seen[64];static unsigned n;
    const uint64_t k=((uint64_t)s_ann_def<<32)|((uint64_t)s_ann_year<<8)|(uint64_t)code;
    unsigned i;
    for(i=0u;i<n;++i)if(seen[i]==k)return 0;
    if(n<64u){seen[n++]=k;fprintf(stderr,"[ce-engine] ANNUAL_TABLE_UNAVAILABLE def=%lu year=%u check=%d\n",
        (unsigned long)s_ann_def,(unsigned)s_ann_year,code);}
    return 0;
}
static int annual_table_impl(const ExpandedUniversalRegistry *r,const ExpCeHost *host,
    ExpandedEditionKey second,ExpCeTableRow *rows,uint32_t cap,uint32_t *n,uint32_t partial)
{
    const ExpCeEdition *e=ed_find(second),*first=NULL;
    const ExpCeDef *d=e?def_find(e->def_id):NULL,*sd;
    const ExpCeEdition *eds[3],*midEd=NULL;
    const ExpCeDef *defs[3],*md=NULL;
    ExpandedClubKey members[EXP_CE_MAX_ENTRANTS];
    uint32_t games[EXP_CE_MAX_ENTRANTS]={0},ns=0u,i,j,h,nh=2u;
    ExpCeTableSource sources[3u*(EXP_CE_MAX_GROUPS+1u)];
    s_ann_def=0u;s_ann_year=0u;
    if(e){s_ann_def=e->def_id;s_ann_year=e->year;}
    if(n)*n=0u;
    if(!r || !n || !rows || !d || !d->annual_aggregate ||
       e->partial || e->block || e->state<EXP_CE_ED_SCHEDULED ||
       !e->nentrants || e->nentrants!=d->sources[0].expected_count ||
       e->nentrants>EXP_CE_MAX_ENTRANTS || e->nentrants>cap ||
       e->rules_hash!=d->rules_hash || e->participant_kind!=EXP_PARTICIPANT_CLUB)return annual_fail(1);
    sd=def_find(d->sources[0].competition);
    if(!annual_link_valid(d,sd) ||
       exact_season_members(sd->id,e,&first)!=1 ||
       first->state<EXP_CE_ED_COMPLETED || first->key.start_day>=e->key.start_day ||
       first->nentrants!=e->nentrants || first->nfinal!=first->nentrants ||
       first->rules_hash!=sd->rules_hash || first->phase_ready==2u)return annual_fail(2);
    eds[0]=first;eds[1]=e;defs[0]=sd;defs[1]=d;
    if(d->annual_mid) {     /* the intermediate tournament of the same season, closed, same clubs */
        md=def_find(d->annual_mid);
        if(!md || exact_season_members(md->id,e,&midEd)!=1 || midEd->state<EXP_CE_ED_COMPLETED ||
           midEd->key.start_day>=e->key.start_day || midEd->key.start_day<=first->key.start_day ||
           midEd->nentrants!=e->nentrants || midEd->nfinal!=midEd->nentrants ||
           midEd->rules_hash!=md->rules_hash || midEd->phase_ready==2u)return annual_fail(3);
        eds[1]=midEd;eds[2]=e;defs[1]=md;defs[2]=d;nh=3u;
        if(partial)nh=2u;       /* the table after the intermediate tournament: first half + intermediate only */
    } else if(partial)return annual_fail(4);
    for(i=0u;i<e->nentrants;++i) {
        members[i]=e->entrants[i].club;
        if(e->entrants[i].join_phase)return annual_fail(5);
        for(j=0u;j<first->nentrants;++j)
            if(ExpandedClubKey_Equal(first->entrants[j].club,members[i]))break;
        if(j==first->nentrants || first->entrants[j].join_phase ||
           (d->sources[0].preserve_groups && e->entrants[i].group!=first->entrants[j].group))return annual_fail(6);
    }
    for(h=0u;h<nh;++h) {
        const ExpCePhaseDef *p=&defs[h]->phases[0];
        uint32_t sizes[EXP_CE_MAX_GROUPS]={0},groups[EXP_CE_MAX_ENTRANTS];
        for(i=0u;i<e->nentrants;++i) {
            for(j=0u;j<eds[h]->nentrants;++j)
                if(ExpandedClubKey_Equal(eds[h]->entrants[j].club,members[i]))break;
            if(j==eds[h]->nentrants)return annual_fail(7);
            groups[i]=p->groups==1u?1u:eds[h]->entrants[j].group;
            if(!groups[i] || groups[i]>p->groups)return annual_fail(8);
            ++sizes[groups[i]-1u];
        }
        for(j=0u;j<p->groups;++j) {
            if(sizes[j]<2u)return annual_fail(9);
            sources[ns++]=(ExpCeTableSource){eds[h]->key,EXP_CE_STAGE(0u,j+1u),
                sizes[j]*(sizes[j]-1u)/2u*p->meetings};
        }
        {   const CeJoint *joint=joint_find(p->joint_rounds);
            if(joint) {
                if(sizes[0]!=joint->size || sizes[1]!=joint->size)return annual_fail(10);
                sources[ns++]=(ExpCeTableSource){eds[h]->key,EXP_CE_STAGE(0u,EXP_CE_CROSS_GROUP),
                    joint->size*joint->cross};
            }
            for(i=0u;i<e->nentrants;++i)
                games[i]+=(sizes[groups[i]-1u]-1u)*p->meetings+(joint?joint->cross:0u);
        }
    }
    return ExpCeTable_ComputeAggregate(r,sources,ns,members,games,e->nentrants,
        &d->annual_table,host?host->name_cmp:NULL,host?host->user:NULL,rows,cap,n);
}

int ExpCe_AnnualTable(const ExpandedUniversalRegistry *r,const ExpCeHost *host,
    ExpandedEditionKey second,ExpCeTableRow *rows,uint32_t cap,uint32_t *n)
{
    return annual_table_impl(r,host,second,rows,cap,n,0u);
}
/* The annual table of a three-half league taken after the intermediate tournament (first half + intermediate,
 * the second half not played yet): `second` is the edition of the league with annual_mid. */
int ExpCe_AnnualTableAfterMid(const ExpandedUniversalRegistry *r,const ExpCeHost *host,
    ExpandedEditionKey second,ExpCeTableRow *rows,uint32_t cap,uint32_t *n)
{
    return annual_table_impl(r,host,second,rows,cap,n,1u);
}

static const CeAnnualSummary *annual_summary_find(ExpandedEditionKey key)
{
    uint32_t i;
    for(i=0u;i<s_ce.nannual;++i)
        if(ExpandedEditionKey_Equal(s_ce.annual[i].key,key))return &s_ce.annual[i];
    return NULL;
}
static int annual_summary_capture(const ExpCeDef *d,const ExpCeEdition *e,
    const ExpCeTableRow *rows,uint32_t n)
{
    CeAnnualSummary *s;uint32_t i,j;
    if(!d->annual_average_years)return 1;
    if(!n || n!=e->nentrants || n>EXP_CE_MAX_ENTRANTS || e->partial || e->block ||
       annual_summary_find(e->key) || s_ce.nannual==UINT32_MAX)return 0;
    for(i=0u;i<n;++i){
        if(!rows[i].played || !entrant_has(e->entrants,n,rows[i].club))return 0;
        for(j=0u;j<i;++j)if(ExpandedClubKey_Equal(rows[i].club,rows[j].club))return 0;
    }
    if(!ce_grow((void **)&s_ce.annual,&s_ce.cannual,s_ce.nannual+1u,sizeof *s_ce.annual))return 0;
    s=&s_ce.annual[s_ce.nannual++];s->key=e->key;s->n=n;
    for(i=0u;i<n;++i)s->rows[i]=(ExpCeAnnualTotal){rows[i].club.stable_club,rows[i].points,rows[i].played};
    /* Retain only the explicit rolling window for this definition. */
    for(i=0u;i<s_ce.nannual;){
        const ExpCeEdition *old=ed_find(s_ce.annual[i].key);
        if(old && old->def_id==d->id && old->key.competition.world==d->world &&
           (uint32_t)old->year+d->annual_average_years<=e->year){
            memmove(&s_ce.annual[i],&s_ce.annual[i+1u],(size_t)(s_ce.nannual-i-1u)*sizeof *s_ce.annual);
            --s_ce.nannual;
        }else ++i;
    }
    return 1;
}
int ExpCe_AnnualTotals(ExpandedEditionKey key,ExpCeAnnualTotal *out,uint32_t cap,uint32_t *n)
{
    const ExpCeEdition *e=ed_find(key);
    const ExpCeDef *d=e?def_find(e->def_id):NULL;
    const CeAnnualSummary *s=annual_summary_find(key);
    uint32_t i;
    /* the summary exists once the annual table of the regular phase is closed: a play-off after it (Uruguay Segunda)
     * may already need the multi-year order while the edition is still ACTIVE */
    if(!n || !out || !e || !d || !s || !d->annual_average_years || e->partial || e->block ||
       e->state<EXP_CE_ED_ACTIVE || e->rules_hash!=d->rules_hash ||
       s->n!=e->nentrants || s->n!=e->ninterim || !s->n || s->n>cap)return 0;
    for(i=0u;i<s->n;++i)
        if(s->rows[i].club!=e->interim_order[i] || !s->rows[i].played)return 0;
    memcpy(out,s->rows,(size_t)s->n*sizeof *out);*n=s->n;return 1;
}
static int annual_average_rows(ExpandedEditionKey key,const ExpCeAnnualSeedRow *seed,
    uint32_t nseed,ExpCePoolAverageRow *rows,uint32_t *nrows)
{
    const ExpCeEdition *e=ed_find(key);
    const ExpCeDef *d=e?def_find(e->def_id):NULL;
    ExpCeAnnualTotal now[EXP_CE_MAX_ENTRANTS],previous[EXP_CE_MAX_ENTRANTS];
    uint32_t n=0u,i,j,k,year,first;
    if(!d || !d->annual_average_years || (nseed && !seed) ||
       e->year<d->annual_average_years || e->year<d->first_year)return EXP_CE_POOL_INVALID;
    first=(uint32_t)e->year-d->annual_average_years+1u;
    for(i=0u;i<nseed;++i){
        if(!seed[i].year || seed[i].year>=d->first_year || !seed[i].total.club ||
           (!seed[i].total.played && seed[i].total.points))return EXP_CE_POOL_INVALID;
        for(j=0u;j<i;++j)if(seed[j].year==seed[i].year && seed[j].total.club==seed[i].total.club)
            return EXP_CE_POOL_INVALID;
    }
    if(!ExpCe_AnnualTotals(key,now,EXP_CE_MAX_ENTRANTS,&n))return EXP_CE_POOL_WAIT;
    for(i=0u;i<n;++i)rows[i]=(ExpCePoolAverageRow){now[i].club,now[i].points,now[i].played,now[i].points};
    /* The average covers the current unbroken spell only: walking back, the first
     * season a club was not a member ends its history (a newly promoted club needs
     * no older seed). */
    uint8_t ended[EXP_CE_MAX_ENTRANTS]={0};
    for(year=(uint32_t)e->year-1u;year>=first;--year){
        uint32_t np=0u;
        if(year>=d->first_year){
            const ExpCeEdition *old=NULL;
            for(j=0u;j<s_ce.neds;++j)if(s_ce.eds[j].def_id==d->id && s_ce.eds[j].year==year){
                if(old)return EXP_CE_POOL_INVALID;
                old=&s_ce.eds[j];
            }
            if(!old || !ExpCe_AnnualTotals(old->key,previous,EXP_CE_MAX_ENTRANTS,&np)) {
                {const CeAnnualSummary *sm=old?annual_summary_find(old->key):NULL;
                fprintf(stderr,"[ce-engine] AVERAGE_PREVIOUS_UNAVAILABLE def=%lu year=%u old=%d state=%d summary=%d n=%lu entrants=%lu interim=%lu partial=%d block=%d\n",
                    (unsigned long)d->id,(unsigned)year,old!=NULL,old?(int)old->state:-1,sm!=NULL,
                    (unsigned long)(sm?sm->n:0u),(unsigned long)(old?old->nentrants:0u),(unsigned long)(old?old->ninterim:0u),
                    old?(int)old->partial:-1,old?(int)old->block:-1);}
                return EXP_CE_POOL_WAIT;}
        }
        for(i=0u;i<n;++i){
            uint32_t points=0u,played=0u;
            if(ended[i])continue;
            if(year<d->first_year){
                for(k=0u;k<nseed;++k)if(seed[k].year==year && seed[k].total.club==rows[i].club)break;
                if(k==nseed)return EXP_CE_POOL_WAIT;
                points=seed[k].total.points;played=seed[k].total.played;
                if(!played)ended[i]=1u;
            }else{
                /* Missing from a COMPLETE prior annual membership = absent,
                 * never assume this for a missing edition or missing seed. */
                for(k=0u;k<np;++k)if(previous[k].club==rows[i].club){points=previous[k].points;played=previous[k].played;break;}
                if(k==np)ended[i]=1u;
            }
            if(rows[i].points>UINT32_MAX-points || rows[i].played>UINT32_MAX-played)return EXP_CE_POOL_INVALID;
            rows[i].points+=points;rows[i].played+=played;
        }
    }
    *nrows=n;
    return EXP_CE_POOL_READY;
}
/* Goals of the multi-year spell, for the promedios tie-break (art. 62: goal difference and goals scored, averaged over the same
 * seasons as the points). The current season and every retained one come from the annual table of the registry; seasons before the
 * first of the game from the explicit seed rows, which must carry goals. 1 ready, 0 a season is missing (the rollover waits). */
typedef struct CeCutGoals {uint32_t club,played,gf,ga;} CeCutGoals;
static int avg_goal_rows(const ExpandedUniversalRegistry *r,const ExpCeHost *host,ExpandedEditionKey key,
    const ExpCeAnnualSeedRow *seed,uint32_t nseed,CeCutGoals *out,uint32_t *nout)
{
    const ExpCeEdition *e=ed_find(key);
    const ExpCeDef *d=e?def_find(e->def_id):NULL;
    ExpCeTableRow now[EXP_CE_MAX_ENTRANTS],prev[EXP_CE_MAX_ENTRANTS];
    uint8_t ended[EXP_CE_MAX_ENTRANTS]={0};
    uint32_t n=0u,np,i,k,j,year,first;
    if(!d || !out || !nout || !d->annual_average_years || e->year<d->annual_average_years || e->year<d->first_year)return 0;
    first=(uint32_t)e->year-d->annual_average_years+1u;
    if(!ExpCe_AnnualTable(r,host,key,now,EXP_CE_MAX_ENTRANTS,&n))return 0;
    for(i=0u;i<n;++i)out[i]=(CeCutGoals){now[i].club.stable_club,now[i].played,now[i].goals_for,now[i].goals_against};
    for(year=(uint32_t)e->year-1u;year>=first;--year){
        if(year>=d->first_year){
            const ExpCeEdition *old=NULL;
            for(j=0u;j<s_ce.neds;++j)if(s_ce.eds[j].def_id==d->id && s_ce.eds[j].year==year)old=&s_ce.eds[j];
            np=0u;
            if(!old || !ExpCe_AnnualTable(r,host,old->key,prev,EXP_CE_MAX_ENTRANTS,&np))return 0;
            for(i=0u;i<n;++i){
                if(ended[i])continue;
                for(k=0u;k<np;++k)if(prev[k].club.stable_club==out[i].club)break;
                if(k==np){ended[i]=1u;continue;}
                out[i].played+=prev[k].played;out[i].gf+=prev[k].goals_for;out[i].ga+=prev[k].goals_against;
            }
        } else for(i=0u;i<n;++i){
            if(ended[i])continue;
            for(k=0u;k<nseed;++k)if(seed[k].year==year && seed[k].total.club==out[i].club)break;
            if(k==nseed)return 0;
            if(!seed[k].total.played){ended[i]=1u;continue;}
            if(!seed[k].has_goals)return 0;
            out[i].played+=seed[k].total.played;out[i].gf+=seed[k].goals_for;out[i].ga+=seed[k].goals_against;
        }
    }
    *nout=n;return 1;
}
/* art. 62 order of two clubs level on the promedios: better goal difference average, then more goals scored on average
 * (exact fractions). >0 a is better, <0 b is better, 0 still level (head-to-head, then the lot, are the next criteria). */
static int cut_goals_cmp(const CeCutGoals *a,const CeCutGoals *b)
{
    const int64_t ga=(int64_t)a->gf-(int64_t)a->ga,gb=(int64_t)b->gf-(int64_t)b->ga;
    const int64_t l=ga*(int64_t)b->played,rr=gb*(int64_t)a->played;
    if(l!=rr)return l>rr?1:-1;
    {const int64_t fl=(int64_t)a->gf*(int64_t)b->played,fr=(int64_t)b->gf*(int64_t)a->played;
     if(fl!=fr)return fl>fr?1:-1;}
    return 0;
}
/* The clubs level on the promedios across the cut line of the k worst (positions k and k+1 from the bottom share a class), ordered
 * by the goal criteria of art. 62. 1: exactly two clubs, *worse and *better (the better hosts the return leg of the play-off);
 * 0: no tie on the cut line; -1: not computable yet (a missing season or goals: the edition waits or is blocked with the cause);
 * -2: more than two clubs, or still level after the goals (head-to-head and the lot are not built yet): never invented. */
/* 1 when this cause was already logged for the definition and year (a rule is read at every tick: one line each) */
static int cut_told(uint32_t def,uint32_t year,uint32_t cause)
{
    static uint64_t told[48];static unsigned ntold;
    const uint64_t k=((uint64_t)def<<24)|((uint64_t)year<<8)|cause;
    unsigned i;
    for(i=0u;i<ntold;++i)if(told[i]==k)return 1;
    if(ntold<48u)told[ntold++]=k;
    return 0;
}
static int cut_tie_pair(const ExpandedUniversalRegistry *r,const ExpCeHost *host,const ExpCeDef *d,const ExpCeEdition *e,
                        uint32_t k,ExpandedClubKey *worse,ExpandedClubKey *better)
{
    ExpCeAnnualTotal tot[EXP_CE_MAX_ENTRANTS];
    CeCutGoals goals[EXP_CE_MAX_ENTRANTS];
    uint32_t cls[EXP_CE_MAX_ENTRANTS],used=0u,ng=0u,lo,hi,i,ia=UINT32_MAX,ib=UINT32_MAX;
    const CeAvgSeed *sd;
    int c;
    if(!r || !d || !e || !worse || !better || k<1u)return -1;
    sd=avgseed_find(d->id);
    if(ExpCe_AnnualAverageOrder(e->key,sd?sd->rows:NULL,sd?sd->n:0u,tot,cls,EXP_CE_MAX_ENTRANTS,&used)!=EXP_CE_POOL_READY || k>=used)return -1;
    if(cls[k-1u]!=cls[k])return 0;
    lo=k-1u;while(lo>0u && cls[lo-1u]==cls[k-1u])--lo;
    hi=k;while(hi+1u<used && cls[hi+1u]==cls[k])++hi;
    if(hi-lo+1u!=2u){
        if(!cut_told(d->id,e->year,1u))fprintf(stderr,"[ce-engine] PROMEDIOS_TIE_MORE_THAN_TWO def=%lu year=%u clubs=%lu: art. 62 order for three or more clubs not built, rollover waits\n",
                (unsigned long)d->id,(unsigned)e->year,(unsigned long)(hi-lo+1u));
        return -2;
    }
    if(!avg_goal_rows(r,host,e->key,sd?sd->rows:NULL,sd?sd->n:0u,goals,&ng)){
        if(!cut_told(d->id,e->year,2u))
            fprintf(stderr,"[ce-engine] PROMEDIOS_TIE_GOALS_UNAVAILABLE def=%lu year=%u: goals of the seasons of the spell missing (seed or fixtures)\n",
                    (unsigned long)d->id,(unsigned)e->year);
        return -1;
    }
    for(i=0u;i<ng;++i){if(goals[i].club==tot[lo].club)ia=i;if(goals[i].club==tot[hi].club)ib=i;}
    if(ia==UINT32_MAX || ib==UINT32_MAX)return -1;
    c=cut_goals_cmp(&goals[ia],&goals[ib]);
    if(!c){
        if(!cut_told(d->id,e->year,3u))fprintf(stderr,"[ce-engine] PROMEDIOS_TIE_STILL_LEVEL def=%lu year=%u: goal difference and goals level, head-to-head not built, rollover waits\n",
                (unsigned long)d->id,(unsigned)e->year);
        return -2;
    }
    {const uint32_t cw=c>0?tot[hi].club:tot[lo].club,cb=c>0?tot[lo].club:tot[hi].club;
     *worse=(ExpandedClubKey){e->key.competition.world,cw,EXP_PARTICIPANT_CLUB};
     *better=(ExpandedClubKey){e->key.competition.world,cb,EXP_PARTICIPANT_CLUB};}
    return 1;
}
/* Exact multi-year ordering, equal fractions remain one class. The
 * caller must resolve any decisive class with the certified rule/ledger;
 * no name order or extra match is inferred. */
int ExpCe_AnnualAverageOrder(ExpandedEditionKey key,const ExpCeAnnualSeedRow *seed,
    uint32_t nseed,ExpCeAnnualTotal *out,uint32_t *classes,uint32_t cap,uint32_t *used)
{
    ExpCePoolAverageRow rows[EXP_CE_MAX_ENTRANTS];
    uint32_t order[EXP_CE_MAX_ENTRANTS],n=0u,i;
    int64_t rank[EXP_CE_MAX_ENTRANTS];
    int state;
    if(!out || !classes || !used)return EXP_CE_POOL_INVALID;
    state=annual_average_rows(key,seed,nseed,rows,&n);
    if(state!=EXP_CE_POOL_READY)return state;
    if(n>cap || ExpCePool_AverageOrder(rows,n,order,rank)!=EXP_CE_POOL_READY)return EXP_CE_POOL_INVALID;
    for(i=0u;i<n;++i){
        const ExpCePoolAverageRow *r=&rows[order[i]];
        out[i]=(ExpCeAnnualTotal){r->club,r->points,r->played};
        classes[i]=(uint32_t)rank[i];
    }
    *used=n;return EXP_CE_POOL_READY;
}
int ExpCe_YouthCampaign(const ExpandedUniversalRegistry *r,ExpandedEditionKey key,
    ExpandedClubKey club,const ExpMdYouthTrace *traces,uint32_t ntraces,
    unsigned per_match_cap,uint32_t minimum,uint32_t penalty,
    uint32_t *credit,uint32_t *deduction)
{
    const ExpCeEdition *e=ed_find(key);
    const ExpCeDef *d=e?def_find(e->def_id):NULL;
    const ExpCePhaseDef *p=d?&d->phases[0]:NULL;
    uint64_t *events;
    uint32_t i,n=0u,expected,sum=0u,drop=0u;
    int state=0;
    if(!r || !credit || !deduction || !per_match_cap || !minimum || !penalty ||
       (ntraces && !traces) || club.kind!=EXP_PARTICIPANT_CLUB ||
       club.world!=key.competition.world || !club.stable_club)return -1;
    if(!e || !d)return 0;
    if(e->block || e->partial || e->rules_hash!=d->rules_hash ||
       !annual_regular_supported(d) || p->groups!=1u || p->joint_rounds ||
       p->table.carry_stage || e->nentrants<2u ||
       !entrant_has(e->entrants,e->nentrants,club))return -1;
    for(i=0u;i<e->nentrants;++i)if(e->entrants[i].join_phase)return -1;
    if(!r->fixtures || !r->ledger.entries || r->fixture_count!=r->ledger.count ||
       r->fixture_count>r->fixture_capacity || r->ledger.count>r->ledger.capacity)return -1;
    if(phase_complete(r,d,e,0u)!=1)return 0;
    expected=(uint32_t)(e->nentrants-1u)*p->meetings;
    if(ntraces>expected)return -1;
    events=malloc((size_t)expected*sizeof *events);
    if(!events)return -1;
    for(i=0u;i<r->fixture_count;++i){
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        const ExpandedFixtureLedgerEntry *l=&r->ledger.entries[i];
        if(!ExpandedEditionKey_Equal(f->key.edition,key) || f->key.stage!=EXP_CE_STAGE(0u,1u) ||
           (!ExpandedClubKey_Equal(f->home,club) && !ExpandedClubKey_Equal(f->away,club)))continue;
        if(n>=expected || !ExpandedFixtureKey_Equal(f->key,l->key) || !f->event_id){state=-1;goto done;}
        if(l->state!=EXP_FIXTURE_PLAYED)goto done;
        events[n++]=f->event_id;
    }
    if(n!=expected)goto done; /* includes archive/prune or partial history */
    state=ExpMd_YouthCampaignCredit(events,n,club.stable_club,traces,ntraces,per_match_cap,&sum);
    if(state!=1)goto done;
    state=ExpMd_YouthMinutePenalty(sum,minimum,penalty,1,&drop);
    if(state==1){*credit=sum;*deduction=drop;}
done:
    free(events);return state;
}
int ExpCe_AnnualAverageDrops(ExpandedEditionKey key,const ExpCeAnnualSeedRow *seed,
    uint32_t nseed,uint32_t average_decider,uint32_t annual_decider,uint32_t out[2])
{
    ExpCePoolAverageRow rows[EXP_CE_MAX_ENTRANTS];
    uint32_t n=0u;
    int state;
    if(!out)return EXP_CE_POOL_INVALID;
    state=annual_average_rows(key,seed,nseed,rows,&n);
    if(state!=EXP_CE_POOL_READY)return state;
    return ExpCePool_AverageAnnualDrops(rows,n,1,average_decider,annual_decider,out);
}

/* 1 eligible, 0 not eligible, -1 a required edition does not exist yet (wait) */
static int source_eligible(const ExpCeSourceSpec *sp,const ExpCeEdition *e,ExpandedClubKey c)
{
    uint32_t q;
    int waiting=0;
    if(sp->nonly_ranks) {
        uint32_t j,rank;
        for(q=0;q<sp->nonly_ranks;++q) {
            const ExpCeEdition *x=NULL;
            for(j=0;j<s_ce.neds;++j) {
                const ExpCeEdition *o=&s_ce.eds[j];
                /* "season_offset":0 = places of this same season, else of the season before */
                if(o->key.competition.stable_competition==sp->only_comp[q] &&
                   (uint32_t)o->year+(sp->season_back_p1?sp->season_back_p1-1u:1u)==e->year &&
                   o->state>=EXP_CE_ED_COMPLETED && o->nfinal)x=o;
            }
            if(!x){waiting=1;continue;}
            for(rank=sp->only_from[q];rank<=sp->only_to[q] && rank<=league_rank_count(x);++rank)
                if(league_rank_at(x,rank-1u)==c.stable_club)return 1;
        }
        return waiting?-1:0;
    }
    if(!sp->nmembers_of)return 1;
    for(q=0;q<sp->nmembers_of;++q) {
        const ExpCeEdition *m=same_season_edition(sp->members_of[q],e->year);
        if(!m){if(def_find(sp->members_of[q]))waiting=1;continue;}
        if(entrant_has(m->entrants,m->nentrants,c))return 1;
    }
    return waiting?-1:0;
}
/* ---- CUP_ACCESS: a cup of every club of some leagues, with a preliminary round (Coppa Italia Serie D) ---- */
typedef struct CeAccess {
    uint32_t club,ord,points,played,disc;
    int32_t gd,x,y;
    uint8_t pos,prelim;
} CeAccess;
static const ExpCeEdition *season_edition(uint32_t comp,uint16_t year)
{
    uint32_t i;
    for(i=0;i<s_ce.neds;++i)if(s_ce.eds[i].def_id==comp && s_ce.eds[i].year==year)return &s_ce.eds[i];
    return NULL;
}
static int access_cmp_geo(const void *pa,const void *pb)
{
    const CeAccess *a=(const CeAccess *)pa,*b=(const CeAccess *)pb;
    if(a->prelim!=b->prelim)return a->prelim?-1:1;
    if(a->y!=b->y)return a->y>b->y?-1:1;
    if(a->x!=b->x)return a->x<b->x?-1:1;
    return a->ord<b->ord?-1:1;
}
static int access_cmp_best(const void *pa,const void *pb)
{
    const CeAccess *a=*(const CeAccess *const *)pa,*b=*(const CeAccess *const *)pb;
    const uint64_t x=(uint64_t)a->points*(b->played?b->played:1u),y=(uint64_t)b->points*(a->played?a->played:1u);
    if(x!=y)return x>y?-1:1;
    if(a->gd!=b->gd)return a->gd>b->gd?-1:1;
    return a->ord<b->ord?-1:1;
}
/* 1 confirmed, 0 wait, -1 blocked (why) */
static int resolve_access(const ExpandedUniversalRegistry *r,const ExpCeHost *host,
                          const ExpCeDef *d,ExpCeEdition *e,char *why,size_t wl)
{
    CeAccess a[EXP_CE_MAX_ENTRANTS],*pool[EXP_CE_MAX_ENTRANTS];
    ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
    const CeRegional *geo=NULL;
    uint32_t i,j,k,n=0u,taken=0u,np=0u;
    const uint16_t prev=(uint16_t)(e->year-1u);
    memset(a,0,sizeof a);
    for(i=0;i<(uint32_t)d->access_n+d->access_nupper;++i) {
        const int up=i>=d->access_n;
        const uint32_t comp=up?d->access_upper[i-d->access_n]:d->access_members[i];
        const ExpCeEdition *p=season_edition(comp,prev),*m=up?NULL:same_season_edition(comp,e->year);
        if(!def_find(comp) || !p){snprintf(why,wl,"cup access: league %lu has no previous season",(unsigned long)comp);return -1;}
        if(p->state<EXP_CE_ED_COMPLETED || (!up && !m))return 0;
    }
    for(i=0;i<d->access_n;++i) {
        const ExpCeEdition *m=same_season_edition(d->access_members[i],e->year);
        const ExpCeDef *sd=def_find(d->access_members[i]);
        if(!geo && sd)geo=regional_find(sd->family);
        for(j=0;j<m->nentrants;++j) {
            if(n>=EXP_CE_MAX_ENTRANTS){snprintf(why,wl,"cup access: too many clubs");return -1;}
            a[n].club=m->entrants[j].club.stable_club;a[n].ord=n;a[n].prelim=1u;++n;
        }
    }
    for(k=0;k<n;++k) {                     /* prelim 1 = came from outside: stays 1 if never found */
        for(i=0;i<d->access_n;++i) {
            const ExpCeEdition *p=season_edition(d->access_members[i],prev);
            for(j=0;j<p->nentrants;++j)if(p->entrants[j].club.stable_club==a[k].club)break;
            if(j<p->nentrants)break;
        }
        if(i<d->access_n) {
            const ExpCeEdition *p=season_edition(d->access_members[i],prev);
            const ExpCeDef *sd=def_find(p->def_id);
            uint32_t nr=0u,t;
            a[k].prelim=0u;
            for(t=0;t<league_rank_count(p);++t)if(league_rank_at(p,t)==a[k].club)a[k].pos=(uint8_t)(t+1u);
            if(a[k].pos>=d->access_from && a[k].pos<=d->access_to)a[k].prelim=1u;
            if(ExpCeTable_Compute(r,p->key,EXP_CE_STAGE(0u,1u),&sd->phases[0].table,
                   host?host->name_cmp:NULL,host?host->user:NULL,rows,EXP_CE_MAX_ENTRANTS,&nr))
                for(t=0;t<nr;++t)if(rows[t].club.stable_club==a[k].club) {
                    a[k].points=rows[t].points;a[k].played=rows[t].played;
                    a[k].gd=(int32_t)rows[t].goals_for-(int32_t)rows[t].goals_against;
                }
            for(t=0;t<r->fixture_count;++t) {
                const ExpandedUniversalFixture *f=&r->fixtures[t];
                uint32_t hp=0u,ap=0u;
                if(!ExpandedEditionKey_Equal(f->key.edition,p->key) || f->key.stage!=EXP_CE_STAGE(0u,1u) ||
                   !ExpCeDisc_Get(f->event_id,&hp,&ap))continue;
                if(f->home.stable_club==a[k].club)a[k].disc+=hp;
                else if(f->away.stable_club==a[k].club)a[k].disc+=ap;
            }
        } else {
            for(i=0;i<d->access_nupper;++i) {
                const ExpCeEdition *p=season_edition(d->access_upper[i],prev);
                for(j=0;j<p->nentrants;++j)if(p->entrants[j].club.stable_club==a[k].club)break;
                if(j<p->nentrants)break;
            }
        }
        if(geo){const CeRegionRoute *rt=regional_route(geo,a[k].club);if(rt){a[k].x=rt->x;a[k].y=rt->y;}}
        taken+=a[k].prelim;
    }
    if(taken>d->access_prelim || n<=d->access_prelim){snprintf(why,wl,"cup access: %lu preliminary clubs, %u places",
        (unsigned long)taken,(unsigned)d->access_prelim);return -1;}
    for(i=0;i<d->access_disc && taken<d->access_prelim;++i) {      /* worst card totals */
        CeAccess *worst=NULL;
        for(k=0;k<n;++k)if(!a[k].prelim && (!worst || a[k].disc>worst->disc))worst=&a[k];
        if(!worst || !worst->disc)break;          /* no cards recorded: the place goes to the draw */
        worst->prelim=1u;++taken;
    }
    for(k=0;k<n;++k)if(!a[k].prelim)pool[np++]=&a[k];
    qsort(pool,np,sizeof pool[0],access_cmp_best);
    i=d->access_draw_from;
    if(i<(uint32_t)d->access_prelim-taken)i=d->access_prelim-taken;
    if(np>i)np=i;
    {   uint64_t seed=draw_seed(e,0u);
        while(taken<d->access_prelim && np) {
            const uint32_t pick=(uint32_t)(draw_next(&seed)%np);
            pool[pick]->prelim=1u;++taken;
            pool[pick]=pool[--np];
        }
    }
    if(taken!=d->access_prelim){snprintf(why,wl,"cup access: preliminary places not filled");return -1;}
    /* entry seeds: preliminary clubs first, each round ordered north to south like the published bracket */
    qsort(a,n,sizeof a[0],access_cmp_geo);
    for(k=0;k<n;++k)
        e->entrants[k]=(ExpCeEntrant){(ExpandedClubKey){d->world,a[k].club,EXP_PARTICIPANT_CLUB},
            EXP_CE_SRC_CUP_ACCESS,a[k].pos,0u,(uint8_t)(k+1u),(uint8_t)(a[k].prelim?0u:1u),d->access_members[0],e->key.start_day};
    e->nentrants=n;
    return 1;
}
/* The cards and tables of a member league season are still needed by next season's CUP_ACCESS draw. */
static int access_holds_fixtures(const ExpCeEdition *p)
{
    uint32_t i,j;
    for(i=0;i<s_ce.neds;++i) {
        const ExpCeEdition *c=&s_ce.eds[i];
        const ExpCeDef *d;
        if(c->year!=p->year+1u || c->nentrants || c->block || !(d=def_find(c->def_id)))continue;
        for(j=0;j<d->access_n;++j)if(d->access_members[j]==p->def_id)return 1;
    }
    return 0;
}
/* A source table may be pruned only after every same-season regional rank
 * consumer has stored its qualified entrants. Retain the existing access hold. */
static int regional_rank_holds_fixtures(const ExpCeEdition *p)
{
    uint32_t i,j;
    for(i=0;i<s_ce.neds;++i){
        const ExpCeEdition *c=&s_ce.eds[i];
        const ExpCeDef *d;
        if(c->year!=p->year || c->nentrants || c->block || !(d=def_find(c->def_id)))continue;
        for(j=0;j<d->regional_rank_n;++j)if(d->regional_rank_leagues[j]==p->def_id)return 1;
    }
    return 0;
}
/* Do not prune an earlier tournament until its paired annual rank has
 * been materialised. The snapshot uses the existing UL04 rank section. */
static int annual_holds_fixtures(const ExpCeEdition *p)
{
    uint32_t i,j;
    for(i=0u;i<s_ce.ndefs;++i) {
        const ExpCeDef *d=&s_ce.defs[i];
        if(!d->annual_aggregate || (d->sources[0].competition!=p->def_id && d->annual_mid!=p->def_id) ||
           p->year<d->first_year || (d->last_year && p->year>d->last_year))continue;
        for(j=0u;j<s_ce.neds;++j) {
            const ExpCeEdition *e=&s_ce.eds[j];
            if(e->def_id==d->id && e->year==p->year &&
               e->ninterim && e->ninterim==e->nentrants && !e->partial)break;
        }
        if(j==s_ce.neds)return 1;
    }
    return 0;
}

/* A league whose promedios cover several seasons needs the goals (and the head-to-head) of the previous season at the next
 * rollover (art. 62 tie-break on the cut line). Its fixtures, and those of the tournaments summed into its annual table, stay
 * until that rollover is done (user 18/12/2026: no new field in the CAR, the registry already holds them). */
static int average_holds_fixtures(const ExpCeEdition *p)
{
    uint32_t i,j;
    for(i=0u;i<s_ce.ndefs;++i) {
        const ExpCeDef *d=&s_ce.defs[i];
        if(d->annual_average_years<2u || d->world!=p->key.competition.world)continue;
        if(!(d->id==p->def_id || (d->annual_aggregate && (d->sources[0].competition==p->def_id || d->annual_mid==p->def_id))))continue;
        if(p->year<d->first_year || (d->last_year && p->year>=d->last_year))continue;
        for(j=0u;j<s_ce.neds;++j) {
            const ExpCeEdition *n=&s_ce.eds[j];
            if(n->def_id==d->id && n->year==(uint16_t)(p->year+1u))break;
        }
        /* the rollover that reads the cut line runs after the next season is archived and ends when ITS successor exists */
        if(j==s_ce.neds || s_ce.eds[j].state<EXP_CE_ED_ARCHIVED || !s_ce.eds[j].successor)return 1;
        {   /* the successor edition may exist before the family rollover has actually produced year+2 participants */
            uint32_t z;int rolled=0;
            for(z=0u;z<s_ce.neds;++z) {
                const ExpCeEdition *q=&s_ce.eds[z];
                if(q->year!=(uint16_t)(p->year+2u) || q->state<EXP_CE_ED_PARTICIPANTS)continue;
                if(q->def_id==d->id || (d->nsources && q->def_id==d->sources[0].competition)){rolled=1;break;}
            }
            if(!rolled)return 1;
        }
    }
    return 0;
}

/* where a rotating source starts in its candidates this season */
static uint32_t rotate_start(const ExpCeDef *d,const ExpCeEdition *e,const ExpCeSourceSpec *sp)
{
    const uint32_t years=e->year>d->first_year?(uint32_t)(e->year-d->first_year):0u;
    if(!sp->rotate_step)return 0u;
    if(sp->rotate_random) {          /* same draw for every source of the edition: offsets stay disjoint */
        uint64_t h=(((uint64_t)d->id<<16)|e->year)*UINT64_C(0x9E3779B97F4A7C15);
        h^=h>>31;h*=UINT64_C(0xBF58476D1CE4E5B9);h^=h>>29;
        return (uint32_t)(h&0xffffffu)+sp->rotate_offset;
    }
    return years*sp->rotate_step+sp->rotate_offset;
}

/* v00.13.430 draw_sample: deterministic splitmix64 seed and Fisher-Yates order.
 * The chosen entrants are stored in the edition (CAR), so CONTINUE cannot redraw. */
static uint64_t pool_draw_mix(uint64_t x)
{
    x+=UINT64_C(0x9E3779B97F4A7C15);
    x=(x^(x>>30))*UINT64_C(0xBF58476D1CE4E5B9);
    x=(x^(x>>27))*UINT64_C(0x94D049BB133111EB);
    return x^(x>>31);
}
static uint64_t pool_draw_seed(const ExpCeDef *d,const ExpCeEdition *e,const ExpCeSourceSpec *sp)
{
    uint64_t h=pool_draw_mix(((uint64_t)d->id<<32)^(uint64_t)e->year);
    h=pool_draw_mix(h^(uint64_t)sp->competition);
    return pool_draw_mix(h^((uint64_t)sp->rotate_offset<<40)^(uint64_t)sp->join_phase);
}
static void pool_draw_order(uint32_t *idx,uint32_t n,uint64_t seed)
{
    uint32_t i;
    for(i=0u;i<n;++i)idx[i]=i;
    for(i=n;i>1u;--i) {
        const uint64_t x=pool_draw_mix(seed+(uint64_t)i);
        const uint32_t j=(uint32_t)(x%(uint64_t)i);
        const uint32_t t=idx[i-1u];idx[i-1u]=idx[j];idx[j]=t;
    }
}

/* Annual-table sources use the exact season and certified membership sets.
 * All choices still pass through the ordinary CE entrant provenance writer. */
static int annual_rank_source(const ExpCeSourceSpec *sp,const ExpCeEdition *ie,
    ExpCeEdition *e,uint32_t *count,uint32_t *deficit,char *why,size_t wl)
{
    const ExpCeEdition *include[4]={0},*exclude[3]={0};
    uint8_t eligible[EXP_CE_MAX_ENTRANTS];
    uint32_t selected[EXP_CE_MAX_ENTRANTS],i,j,n=0u,rest=0u,k=*count;
    if(ie->participant_kind!=EXP_PARTICIPANT_CLUB || ie->ninterim>EXP_CE_MAX_ENTRANTS ||
       k>EXP_CE_MAX_ENTRANTS || sp->nmembers_of>4u || sp->nnot_members>3u)return -1;
    for(i=0u;i<sp->nmembers_of;++i) {
        const int ms=exact_season_members(sp->members_of[i],e,&include[i]);
        if(ms<=0){if(ms<0)snprintf(why,wl,"annual rank: eligible membership invalid");return ms<0?-2:0;}
    }
    for(i=0u;i<sp->nnot_members;++i) {
        const int ms=exact_season_members(sp->not_members[i],e,&exclude[i]);
        if(ms<=0){if(ms<0)snprintf(why,wl,"annual rank: excluded membership invalid");return ms<0?-2:0;}
    }
    for(i=0u;i<ie->ninterim;++i) {
        const ExpandedClubKey c={e->key.competition.world,ie->interim_order[i],EXP_PARTICIPANT_CLUB};
        int allowed=!sp->nmembers_of;
        if(!entrant_has(ie->entrants,ie->nentrants,c))return -2;
        for(j=0u;j<sp->nmembers_of;++j)
            if(entrant_has(include[j]->entrants,include[j]->nentrants,c))allowed=1;
        for(j=0u;j<sp->nnot_members;++j)
            if(entrant_has(exclude[j]->entrants,exclude[j]->nentrants,c))allowed=0;
        for(j=0u;j<sp->nexclude;++j)if(sp->exclude[j]==c.stable_club)allowed=0;
        if(entrant_has(e->entrants,k,c))allowed=0;
        if(allowed && sp->nonly_ranks) {
            const int el=source_eligible(sp,e,c);
            if(el<0)return 0;
            allowed=el;
        }
        eligible[i]=(uint8_t)allowed;
    }
    if(sp->fill_to) {
        for(i=0u;i<ie->ninterim && k+n<sp->fill_to;++i)if(eligible[i])selected[n++]=i+1u;
        if(k+n!=sp->fill_to && !(sp->fill_lone && k==1u && !n)) {
            snprintf(why,wl,"annual rank %lu: entrants %lu + %lu, target %u",
                     (unsigned long)sp->competition,(unsigned long)k,(unsigned long)n,
                     (unsigned)sp->fill_to);
            return -1;
        }
        rest=*deficit;
    } else if(!ExpCeRank_Choose(ie->interim_order,eligible,ie->ninterim,
       sp->rank_from,sp->rank_to,sp->reallocate,sp->skip_qualified,*deficit,
       selected,EXP_CE_MAX_ENTRANTS-k,&n,&rest)) {
        snprintf(why,wl,"annual rank: invalid rank or reallocation rule");return -1;
    }
    for(i=0u;i<n;++i) {
        const uint32_t rank=selected[i];
        const ExpandedClubKey c={e->key.competition.world,ie->interim_order[rank-1u],EXP_PARTICIPANT_CLUB};
        e->entrants[k]=(ExpCeEntrant){c,rank==sp->rank_from+i?EXP_CE_SRC_INTERIM_RANK:EXP_CE_SRC_REALLOCATED,
            (uint8_t)rank,0u,(uint8_t)(k+1u),sp->join_phase,sp->competition,ie->key.start_day};
        ++k;
    }
    *count=k;*deficit=rest;
    return 1;
}
static int pyramid_pools(const CePyramid *cfg,const ExpCeEdition *const *cur,
                        uint32_t *pool,uint32_t cap,uint32_t sizes[2]);
static const ExpandedUniversalRegistry *s_res_r;     /* set around the entrant resolution of an edition */
static const ExpCeHost *s_res_host;
static int resolve_sources(const ExpCeDef *d,ExpCeEdition *e,char *why,size_t wl)
{
    uint32_t s,k=0u,deficit=0u,deficit_source=0u,duplicates=0u;
    uint8_t pending_assoc[8],pending_n[8],npending=0u;
    memset(pending_n,0,sizeof pending_n);
    if(!d->nsources) {
        snprintf(why,wl,"no participant rule for editions after the first");
        return -1;
    }
    /* Sources are applied in order. A cup slot whose club already
     * qualified passes on (deficit) ONLY if the spec says so; the next
     * LEAGUE_RANK spec with reallocate=1 takes that many extra clubs from
     * its table, skipping duplicates (e.g. "next best league club"). */
    uint8_t fed_order[10];
    ExpCeSourceSpec fed_spec;
    /* the draws and places use the ranking published at the end of the season before */
    if(s_nraw && (d->nfed || d->id==s_pubrank.def_id) && rank_season_open(e->year))return 0;
    if(d->nfed && s_nraw)rank_federations(d,e->year,fed_order);
    for(s=0;s<d->nsources;++s) {
        const ExpCeSourceSpec *sp=&d->sources[s];
        int blocked=0;
        if(d->nfed && s_nraw) {       /* the place of the k-th federation of the data goes to today's k-th */
            uint32_t f,t;
            for(f=0;f<d->nfed && d->fed[f]!=sp->competition;++f){}
            if(f<d->nfed && fed_order[f]!=f) {
                fed_spec=*sp;
                fed_spec.competition=d->fed[fed_order[f]];
                for(t=0;t<d->nsources;++t)if(d->sources[t].competition==fed_spec.competition) {
                    fed_spec.nclubs=d->sources[t].nclubs;
                    memcpy(fed_spec.clubs,d->sources[t].clubs,sizeof fed_spec.clubs);
                    break;
                }
                sp=&fed_spec;
            }
        }
        const ExpCeEdition *src;
        uint32_t want,rank,taken=0u;
        const int league=sp->source==EXP_CE_SRC_LEAGUE_RANK;
        if(sp->successor_only==1u && e->year!=d->first_year+1u)continue;
        if(sp->successor_only==2u && e->year==d->first_year+1u)continue;
        if(sp->successor_only==3u && e->year!=d->first_year)continue;
        if(sp->successor_only==4u && e->year==d->first_year)continue;
        if(sp->after_duplicate && !duplicates)continue;
        if(sp->source==EXP_CE_SRC_PUBLIC_RANK) {
            deficit=0u;
            if(k>=sp->fill_to)continue;
            if(!ExpCe_HasRanking(d->country) || !sp->fill_to) {
                snprintf(why,wl,"public ranking missing");return -1;
            }
            if(rank_season_open(e->year))return 0;
            const uint32_t *points=rank_published(e->year);
            while(k<sp->fill_to) {
                uint32_t row,best=s_nraw;
                for(row=0u;row<s_nraw;++row) {
                    const ExpandedClubKey club={d->world,s_rankraw[row].club,EXP_PARTICIPANT_CLUB};
                    if(!club.stable_club || entrant_has(e->entrants,k,club))continue;
                    if(best==s_nraw || points[row]>points[best])best=row;
                }
                if(best==s_nraw || k>=EXP_CE_MAX_ENTRANTS) {
                    snprintf(why,wl,"public ranking exhausted at %lu entrants",(unsigned long)k);return -1;
                }
                const ExpandedClubKey club={d->world,s_rankraw[best].club,EXP_PARTICIPANT_CLUB};
                const unsigned place=(unsigned)rank_place(points,best);
                e->entrants[k]=(ExpCeEntrant){club,EXP_CE_SRC_PUBLIC_RANK,(uint8_t)(place<=255u?place:0u),
                      0u,(uint8_t)(k+1u),sp->join_phase,0u,0};
                ++k;
            }
            continue;
        }
        if(sp->source==EXP_CE_SRC_SAME_ASSOC) {
            uint32_t ai;
            if(!npending)continue;
            for(ai=0u;ai<npending;++ai) {
                const uint8_t ac=pending_assoc[ai],need=pending_n[ai];
                const ExpCeDef *ld=NULL;
                const ExpCeEdition *le=NULL;
                uint32_t di,rank=sp->rank_from?sp->rank_from:1u,got=0u;
                for(di=0u;di<s_ce.ndefs;++di) {
                    const ExpCeDef *x=&s_ce.defs[di];
                    if(x->world==d->world && x->country==ac && x->origin==EXP_CE_ORIGIN_LEAGUE &&
                       x->type==0u && x->division==0u && !x->missing[0]){ld=x;break;}
                }
                if(!ld){snprintf(why,wl,"same association %u: no top league",(unsigned)ac);return -1;}
                for(di=0u;di<s_ce.neds;++di) {
                    const ExpCeEdition *o=&s_ce.eds[di];
                    if(o->def_id!=ld->id || (uint32_t)o->year+1u!=e->year || o->partial)continue;
                    if(o->block)return -2;
                    if(o->state>=EXP_CE_ED_COMPLETED && o->nfinal)le=o;
                    else return 0;   /* previous league season still being played */
                }
                if(!le){snprintf(why,wl,"same association %u: previous league season missing",(unsigned)ac);return 0;}
                while(got<need && rank<=league_rank_count(le)) {
                    const ExpandedClubKey c={e->key.competition.world,
                        league_rank_at(le,rank-1u),EXP_PARTICIPANT_CLUB};
                    const uint32_t used_rank=rank++;
                    if(entrant_has(e->entrants,k,c))continue;
                    {const int el=source_eligible(sp,e,c);
                     if(el<0)return 0;
                     if(!el)continue;}
                    if(k>=EXP_CE_MAX_ENTRANTS)return -1;
                    e->entrants[k]=(ExpCeEntrant){c,EXP_CE_SRC_SAME_ASSOC,(uint8_t)used_rank,0u,
                        (uint8_t)(k+1u),sp->join_phase,ld->id,le->key.start_day};
                    ++k;++got;
                }
                if(got<need){
                    snprintf(why,wl,"same association %u: %lu of %u replacement clubs",
                             (unsigned)ac,(unsigned long)got,(unsigned)need);
                    return -1;
                }
            }
            memset(pending_n,0,sizeof pending_n);npending=0u;
            continue;
        }
        if(sp->source==EXP_CE_SRC_LISTED) {
            /* ordered pool (placeholder clubs for paths not in the game):
             * the first `count` not already qualified; never random, never a
             * duplicate; an exhausted pool blocks the edition. */
            uint32_t q,order[EXP_CE_MAX_POOL];
            const uint32_t start=sp->nclubs?rotate_start(d,e,sp)%sp->nclubs:0u;
            want=sp->count;
            if(sp->reallocate){want+=deficit;deficit=0u;}
            if(sp->draw_sample && sp->nclubs)pool_draw_order(order,sp->nclubs,pool_draw_seed(d,e,sp));
            for(q=0;q<sp->nclubs && taken<want;++q) {
                const uint32_t at=sp->draw_sample?order[q]:(uint32_t)((start+q)%sp->nclubs);
                const ExpandedClubKey c={e->key.competition.world,sp->clubs[at],
                                         EXP_PARTICIPANT_CLUB};
                if(entrant_has(e->entrants,k,c))continue;
                {   uint32_t z;int in=0;
                    for(z=0;z<sp->nnot_members && !in;++z) {
                        const ExpCeEdition *m=same_season_edition(sp->not_members[z],e->year);
                        if(!m){if(def_find(sp->not_members[z]))return 0;continue;}   /* wait for the memberships */
                        in=ed_has_club(m,c.stable_club);
                    }
                    if(in)continue;
                }
                if(k>=EXP_CE_MAX_ENTRANTS)return -1;
                {   const uint8_t jp=sp->draw_phase_n?
                        sp->draw_phase[taken<sp->draw_phase_n?taken:(sp->draw_phase_n-1u)]:
                        sp->join_phase;
                    e->entrants[k]=(ExpCeEntrant){c,EXP_CE_SRC_LISTED,0u,0u,
                        (uint8_t)(k+1u),jp,0u,0};}
                ++k;++taken;
            }
            if(taken<want) {
                snprintf(why,wl,"listed pool exhausted: %lu of %lu clubs",
                         (unsigned long)taken,(unsigned long)want);
                return -1;
            }
            continue;
        }
        if(sp->source==EXP_CE_SRC_LEAGUE_MEMBERS) {
            /* v00.13.388: the clubs that are members of the same-season edition of `competition`
             * (promotion/relegation already applied by the CE), in that edition's order */
            const ExpCeEdition *m=NULL;
            uint32_t q;
            const uint32_t before=k;
            if(sp->expected_count) {
                int ms=exact_season_members(sp->competition,e,&m);
                if(ms<0){snprintf(why,wl,"source %lu: membership not certified",(unsigned long)sp->competition);return -1;}
                if(!ms)return 0;
                for(q=0;q<sp->nmembers_of;++q) {
                    const ExpCeEdition *eligible=NULL;
                    ms=exact_season_members(sp->members_of[q],e,&eligible);
                    if(ms<0){snprintf(why,wl,"membership source %lu not certified",(unsigned long)sp->members_of[q]);return -1;}
                    if(!ms)return 0;
                }
            } else {
                /* "season_offset": the members of an earlier season */
                m=same_season_edition(sp->competition,
                    (uint16_t)(e->year-(sp->season_back_p1?sp->season_back_p1-1u:0u)));
                if(!m) {
                    if(!def_find(sp->competition)){snprintf(why,wl,"source %lu not defined",(unsigned long)sp->competition);return -1;}
                    return 0;   /* wait until that edition's participants are confirmed */
                }
            }
            if(sp->after_closed) {
                const ExpCeDef *sd=def_find(sp->competition);
                uint32_t counts[EXP_CE_MAX_GROUPS]={0};
                if(!sd || sd->type!=0u || sd->country!=d->country ||
                   m->key.start_day>=e->key.start_day || m->nentrants!=sp->expected_count) {
                    snprintf(why,wl,"paired league membership: wrong source/date/count");return -1;
                }
                if(sp->rank_groups) {
                    /* groups come from the final order of the earlier edition: wait until it is closed */
                    if(m->state!=EXP_CE_ED_ARCHIVED || m->nfinal!=m->nentrants)return 0;
                }
                if(sp->preserve_groups) {
                    const uint32_t groups=d->phases[0].groups;
                    if(sd->phases[0].kind!=EXP_CE_PHASE_TABLE ||
                       sd->phases[0].groups!=groups || sd->phases[0].pairing!=EXP_CE_PAIR_LISTED) {
                        snprintf(why,wl,"paired league membership: source listed groups unavailable");return -1;
                    }
                    for(q=0;q<m->nentrants;++q) {
                        const uint32_t g=m->entrants[q].group;
                        if(!g || g>groups || m->entrants[q].join_phase) {
                            snprintf(why,wl,"paired league membership: missing durable group");return -1;
                        }
                        ++counts[g-1u];
                    }
                    for(q=0;q<groups;++q)if(counts[q]<2u) {
                        snprintf(why,wl,"paired league membership: empty/incomplete group");return -1;
                    }
                }
            }
            uint32_t at[EXP_CE_MAX_ENTRANTS],nat=0u,pass,x;
            if(m->nentrants>EXP_CE_MAX_ENTRANTS)return -1;
            for(pass=0u;pass<3u;++pass)for(x=0u;x<m->nentrants;++x) {
                const uint32_t kind=!sp->order_last_season?0u:
                    m->entrants[x].source==EXP_CE_SRC_RELEGATED?0u:
                    m->entrants[x].source==EXP_CE_SRC_PROMOTED?2u:1u;
                if(kind==pass)at[nat++]=x;
            }
            for(x=0;x<nat;++x) {
                q=at[x];
                const ExpandedClubKey c=m->entrants[q].club;
                const int el=source_eligible(sp,e,c);
                if(el<0)return 0;
                if(!el)continue;
                if(entrant_has(e->entrants,k,c)) {
                    if(sp->skip_qualified)continue;
                    snprintf(why,wl,"club %lu qualified twice",(unsigned long)c.stable_club);
                    return -1;
                }
                if(k>=EXP_CE_MAX_ENTRANTS)return -1;
                e->entrants[k]=(ExpCeEntrant){c,EXP_CE_SRC_LEAGUE_MEMBERS,0u,
                                              sp->preserve_groups?m->entrants[q].group:
                                              sp->rank_groups?rank_group_of(m,c.stable_club,d->phases[0].groups,sp->rank_snake):0u,
                                              (uint8_t)(k+1u),sp->join_phase,
                                              sp->competition,m->key.start_day};
                ++k;
            }
            if(sp->expected_count && k-before!=sp->expected_count) {
                snprintf(why,wl,"source %lu: expected %u members, got %lu",(unsigned long)sp->competition,(unsigned)sp->expected_count,(unsigned long)(k-before));
                return -1;
            }
            continue;
        }
        if(sp->source==EXP_CE_SRC_LEAGUE_POOL) {
            /* the league's configured pool plus every club it ever had, minus the clubs that are in a
             * division of its family this season */
            const ExpCeDef *ld=def_find(sp->competition);
            const ExpCeEdition *cur[16];
            uint32_t pool[256],np=0u,q,j,taken2=0u;
            if(!ld || !ld->divisions || ld->divisions>16u) {
                snprintf(why,wl,"source %lu not defined",(unsigned long)sp->competition);return -1;
            }
            if(ld->native_graph) {      /* the pool below this division, as the pyramid holds it this season */
                const CePyramid *cfg=pyramid_find(ExpCe_LeagueCompetitionId(ld->country,ld->comp_id,0u));
                const ExpCeEdition *four[4];
                uint32_t at;
                if(!cfg || ld->divisions!=4u || ld->division<2u || ld->division>3u) {
                    snprintf(why,wl,"source %lu has no pool",(unsigned long)sp->competition);return -1;
                }
                for(q=0;q<4u;++q)
                    if(!(four[q]=same_season_edition(ExpCe_LeagueCompetitionId(ld->country,ld->comp_id,(uint8_t)q),
                                                     e->year)))return 0;
                {   uint32_t sizes[2];
                    if(!pyramid_pools(cfg,four,pool,256u,sizes))return 0;
                    at=ld->division==2u?0u:sizes[0];
                    np=sizes[ld->division-2u];}
                {   uint32_t order[256],dq;
                    if(sp->draw_sample)pool_draw_order(order,np,pool_draw_seed(d,e,sp));
                    for(dq=0;dq<np && (!sp->count || taken2<sp->count);++dq) {   /* drawn anew every season */
                        const uint32_t ci=sp->draw_sample?order[dq]:dq;
                        const ExpandedClubKey c={e->key.competition.world,pool[at+ci],EXP_PARTICIPANT_CLUB};
                        uint32_t de;int skip=0;
                        if(sp->draw_sample)
                            for(de=0u;de<sp->nexclude;++de)if(sp->exclude[de]==c.stable_club)skip=1;
                        if(skip || entrant_has(e->entrants,k,c))continue;
                        if(k>=EXP_CE_MAX_ENTRANTS)return -1;
                        e->entrants[k]=(ExpCeEntrant){c,EXP_CE_SRC_LEAGUE_POOL,0u,0u,(uint8_t)(k+1u),sp->join_phase,
                                                      sp->competition,0};
                        ++k;++taken2;
                    }
                }
                if(sp->count && taken2<sp->count) {
                    snprintf(why,wl,"league pool: %lu of %u clubs",(unsigned long)taken2,(unsigned)sp->count);
                    return -1;
                }
                continue;
            }
            for(q=0;q<ld->divisions;++q)
                if(!(cur[q]=same_season_edition(ExpCe_LeagueCompetitionId(ld->country,ld->comp_id,(uint8_t)q),
                                                e->year)))return 0;   /* wait for the memberships */
            np=pool_universe(ld,pool,EXP_CE_MAX_POOL_UNIVERSE);
            if(np==UINT32_MAX){snprintf(why,wl,"league pool: universe capacity");return -1;}
            for(q=0;q<sp->nclubs;++q) {   /* clubs outside the pool that share its places */
                if(!up_has(pool,np,sp->clubs[q])) {
                    if(np>=EXP_CE_MAX_POOL_UNIVERSE){snprintf(why,wl,"league pool: universe capacity");return -1;}
                    pool[np++]=sp->clubs[q];
                }
            }
            qsort(pool,np,sizeof *pool,cmp_u32_local);
            {   /* only the clubs that are in no division, so that the rotation walks the free ones */
                uint32_t free_n=0u;
                for(q=0;q<np;++q) {
                    int in=0;
                    for(j=0;j<ld->divisions && !in;++j)in=ed_has_club(cur[j],pool[q]);
                    if(!in)pool[free_n++]=pool[q];
                }
                np=free_n;
            }
            {   uint32_t order[256],dq;
                if(sp->draw_sample)pool_draw_order(order,np,pool_draw_seed(d,e,sp));
                for(dq=0;dq<np && (!sp->count || taken2<sp->count);++dq) {
                    const uint32_t ci=sp->draw_sample?order[dq]:(uint32_t)((rotate_start(d,e,sp)+dq)%np);
                    const ExpandedClubKey c={e->key.competition.world,pool[ci],EXP_PARTICIPANT_CLUB};
                    uint32_t de;int skip=0;
                    if(sp->draw_sample)
                        for(de=0u;de<sp->nexclude;++de)if(sp->exclude[de]==c.stable_club)skip=1;
                    if(skip || entrant_has(e->entrants,k,c))continue;
                    if(k>=EXP_CE_MAX_ENTRANTS)return -1;
                    e->entrants[k]=(ExpCeEntrant){c,EXP_CE_SRC_LEAGUE_POOL,0u,0u,(uint8_t)(k+1u),sp->join_phase,
                                                  sp->competition,0};
                    ++k;++taken2;
                }
            }
            if(sp->count && taken2<sp->count) {
                snprintf(why,wl,"league pool: %lu of %u clubs",(unsigned long)taken2,(unsigned)sp->count);
                return -1;
            }
            continue;
        }
        if(sp->source==EXP_CE_SRC_ANNUAL_AFTER_MID) {
            /* annual table (first half + intermediate tournament) of the league edition of this season;
             * waits until the intermediate tournament is closed. fill_to takes the next eligible clubs in order. */
            const ExpCeEdition *le=NULL;
            ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
            uint32_t nr=0u,i2,taken3=0u,want3;
            int ms;
            if(!def_find(sp->competition)){snprintf(why,wl,"source %lu not defined",(unsigned long)sp->competition);return -1;}
            ms=exact_season_members(sp->competition,e,&le);
            if(ms<0){snprintf(why,wl,"annual after intermediate: league edition invalid");return -2;}
            if(ms==0 || !s_res_r)return 0;
            if(!ExpCe_AnnualTableAfterMid(s_res_r,s_res_host,le->key,rows,EXP_CE_MAX_ENTRANTS,&nr) || !nr)return 0;
            if(sp->fill_to)want3=sp->fill_to>k?sp->fill_to-k:0u;
            else if(sp->rank_from && sp->rank_to>=sp->rank_from)want3=sp->rank_to-sp->rank_from+1u;
            else {snprintf(why,wl,"annual after intermediate: rank range invalid");return -1;}
            for(i2=sp->fill_to?0u:sp->rank_from-1u;i2<nr && taken3<want3;++i2) {
                const ExpandedClubKey c=rows[i2].club;
                if(entrant_has(e->entrants,k,c))continue;
                if(k>=EXP_CE_MAX_ENTRANTS)return -1;
                e->entrants[k]=(ExpCeEntrant){c,EXP_CE_SRC_INTERIM_RANK,(uint8_t)(i2+1u),0u,(uint8_t)(k+1u),sp->join_phase,
                                              sp->competition,le->key.start_day};
                ++k;++taken3;
            }
            if(taken3<want3){snprintf(why,wl,"annual after intermediate: %lu of %lu clubs",(unsigned long)taken3,(unsigned long)want3);return -1;}
            continue;
        }
        if(sp->source==EXP_CE_SRC_INTERIM_RANK) {
            /* v00.13.357: ranks of the interim snapshot of the latest edition of
             * `competition` that started before this one; wait until it exists */
            const ExpCeEdition *ie=NULL;
            const ExpCeDef *id=def_find(sp->competition);
            uint32_t q2,rk;
            if(id && id->annual_aggregate && !sp->season_back_p1) {
                snprintf(why,wl,"annual rank: exact season_offset required");return -1;
            }
            for(q2=0;q2<s_ce.neds;++q2) {
                const ExpCeEdition *o=&s_ce.eds[q2];
                if(o->key.competition.stable_competition!=sp->competition ||
                   o->key.start_day>=e->key.start_day)continue;
                if(id && id->annual_aggregate) {
                    if((uint32_t)o->year+sp->season_back_p1-1u!=e->year)continue;
                    if(ie){snprintf(why,wl,"annual rank: ambiguous exact season");return -2;}
                }
                if(!ie || o->key.start_day>ie->key.start_day)ie=o;
            }
            if(!ie || !def_find(sp->competition)) {
                if(!def_find(sp->competition)){snprintf(why,wl,"source %lu not defined",(unsigned long)sp->competition);return -1;}
                return 0;
            }
            if(id && id->annual_aggregate) {
                if(ie->block || ie->partial){snprintf(why,wl,"annual source blocked or partial");return -2;}
                if(ie->state<EXP_CE_ED_COMPLETED)return 0;
                if(!ie->ninterim || ie->ninterim!=ie->nentrants){snprintf(why,wl,"annual source snapshot missing");return -2;}
                {
                    const int rc=annual_rank_source(sp,ie,e,&k,&deficit,why,wl);
                    if(rc<=0)return rc;
                    continue;
                }
            }
            if(!ie->ninterim) {
                if(ie->block){
                    if(d->country==200u && sp->blocked_source_policy!=2u){fprintf(stderr,"[ce-engine] SOURCE_SKIPPED_BLOCKED def=%lu source=%lu\n",
                        (unsigned long)d->id,(unsigned long)sp->competition);continue;}
                    snprintf(why,wl,"source %lu blocked",(unsigned long)sp->competition);return -2;
                }
                return 0;                       /* interim phase still being played */
            }
            if(!sp->rank_from || sp->rank_to<sp->rank_from || sp->rank_to>ie->ninterim) {
                snprintf(why,wl,"source %lu interim rank range invalid",(unsigned long)sp->competition);
                return -1;
            }
            for(rk=sp->rank_from;rk<=sp->rank_to;++rk) {
                const ExpandedClubKey c={e->key.competition.world,ie->interim_order[rk-1u],ie->participant_kind};
                if(entrant_has(e->entrants,k,c)){snprintf(why,wl,"club %lu qualified twice",(unsigned long)c.stable_club);return -1;}
                if(k>=EXP_CE_MAX_ENTRANTS)return -1;
                e->entrants[k]=(ExpCeEntrant){c,EXP_CE_SRC_INTERIM_RANK,(uint8_t)rk,0u,(uint8_t)(k+1u),sp->join_phase,
                                              sp->competition,ie->key.start_day};
                ++k;
            }
            continue;
        }
        if(league && sp->season_back_p1>1u && sp->nclubs) {
            /* "season_offset" before the source's first season: that table was played before the career
             * started, "clubs" is its real final order. Same eligibility rules as a table of the game. */
            const ExpCeDef *qd=def_find(sp->competition);
            if(qd && (uint32_t)qd->first_year+sp->season_back_p1-1u>e->year) {
                if(!sp->rank_from || sp->rank_to<sp->rank_from) {
                    snprintf(why,wl,"source %lu rank range invalid",(unsigned long)sp->competition);return -1;
                }
                want=(uint32_t)sp->rank_to-sp->rank_from+1u;
                if(sp->reallocate){want+=deficit;deficit=0u;}
                if(sp->fill_to)want=sp->fill_to>k?sp->fill_to-k:0u;
                for(rank=sp->rank_from;taken<want && rank<=sp->nclubs;++rank) {
                    const ExpandedClubKey c={e->key.competition.world,sp->clubs[rank-1u],EXP_PARTICIPANT_CLUB};
                    uint32_t z;int in=0;
                    for(z=0;z<sp->nnot_members && !in;++z) {
                        const ExpCeEdition *m=same_season_edition(sp->not_members[z],e->year);
                        if(!m){if(def_find(sp->not_members[z]))return 0;continue;}   /* wait for the memberships */
                        in=ed_has_club(m,c.stable_club);
                    }
                    if(in)continue;
                    if(entrant_has(e->entrants,k,c)) {
                        if(!sp->fill_to && sp->skip_qualified){++duplicates;if(want>taken)--want;}
                        continue;
                    }
                    if(k>=EXP_CE_MAX_ENTRANTS)return -1;
                    e->entrants[k]=(ExpCeEntrant){c,EXP_CE_SRC_LISTED,0u,0u,(uint8_t)(k+1u),sp->join_phase,0u,0};
                    ++k;++taken;
                }
                if(sp->reallocate && !sp->fill_to && taken<want) { deficit+=want-taken;deficit_source=sp->competition; }
                continue;
            }
        }
        if(sp->source==EXP_CE_SRC_CUP_WINNER && sp->nclubs) {
            /* 04/12/2026 the qualifying cup cannot have been played before its first year:
             * the listed founders hold the place in that edition only */
            const ExpCeDef *qd=def_find(sp->competition);
            if(qd && qd->first_year>e->year) {
                uint32_t q;
                for(q=0;q<sp->nclubs;++q) {
                    const ExpandedClubKey c={e->key.competition.world,sp->clubs[q],EXP_PARTICIPANT_CLUB};
                    if(entrant_has(e->entrants,k,c))continue;
                    if(k>=EXP_CE_MAX_ENTRANTS)return -1;
                    e->entrants[k]=(ExpCeEntrant){c,EXP_CE_SRC_LISTED,0u,0u,(uint8_t)(k+1u),sp->join_phase,0u,0};
                    ++k;
                }
                continue;
            }
        }
        if(sp->season_back_p1) {   /* the exact season: a play-off played before the league's expiry day */
            uint32_t q3;
            src=NULL;
            for(q3=0;q3<s_ce.neds;++q3) {
                const ExpCeEdition *o=&s_ce.eds[q3];
                if(o->key.competition.stable_competition!=sp->competition ||
                   (uint32_t)o->year+sp->season_back_p1-1u!=e->year || o->partial)continue;
                if(o->state>=EXP_CE_ED_COMPLETED && o->nfinal)src=o;
                else if(o->block)blocked=1;
            }
        } else {   int pend=0;
            src=source_for(sp->competition,e->key.start_day,&blocked,&pend);
            if(!src && pend)return 0;           /* the season this edition needs is still being played */
            if(!src && !blocked)src=latest_closed(sp->competition,&blocked);
            if(!src && !blocked && sp->alt_competition) {   /* v00.13.355 predecessor definition */
                pend=0;
                src=source_for(sp->alt_competition,e->key.start_day,&blocked,&pend);
                if(!src && pend)return 0;
                if(!src && !blocked)src=latest_closed(sp->alt_competition,&blocked);
            }
        }
        if(!src && !blocked) {   /* a blocked edition stops its successors even when the next year is not created */
            uint32_t q4;
            for(q4=0u;q4<s_ce.neds;++q4)
                if(s_ce.eds[q4].key.competition.stable_competition==sp->competition && s_ce.eds[q4].block){blocked=1;break;}
        }
        if(!src) {
            if(blocked) {
                if(sp->blocked_source_policy==1u) {
                    /* A transferable cup slot stays with its configured receiving rule, even
                     * when the source has no winner. Fixed fill_to rules need no deficit. */
                    if(sp->source==EXP_CE_SRC_CUP_WINNER && !sp->rank_from && sp->reallocate) {
                        ++deficit;
                        deficit_source=sp->competition;
                    }
                    continue;
                }
                if(d->country==200u && sp->blocked_source_policy!=2u){fprintf(stderr,"[ce-engine] SOURCE_SKIPPED_BLOCKED def=%lu source=%lu\n",
                    (unsigned long)d->id,(unsigned long)sp->competition);continue;}
                snprintf(why,wl,"source %lu blocked",(unsigned long)sp->competition);
                return -2; /* dependency */
            }
            if(!def_find(sp->competition)) {
                snprintf(why,wl,"source %lu not defined",(unsigned long)sp->competition);
                return -1;
            }
            return 0; /* wait for it */
        }
        if(src->key.start_day>=e->key.start_day) {
            snprintf(why,wl,"source %lu newer than the edition",
                     (unsigned long)sp->competition);
            return -1;
        }
        if(league) {
            if(!sp->rank_from || sp->rank_to<sp->rank_from) {
                snprintf(why,wl,"source %lu rank range invalid",
                         (unsigned long)sp->competition);
                return -1;
            }
            rank=sp->rank_from;
            want=(uint32_t)sp->rank_to-sp->rank_from+1u;
            if(s_nraw && d->id==s_pubrank.def_id) {
                const CeStateComp *sc=state_comp(sp->competition);
                if(sc && !sc->cup)want=state_places_left(e->year,sc->uf,0,e->entrants,k);
            }
            if(sp->reallocate){want+=deficit;deficit=0u;}
        } else if(sp->source==EXP_CE_SRC_CUP_WINNER && sp->rank_from &&
                  sp->rank_to>=sp->rank_from) {   /* 04/12/2026 several qualifiers of one cup */
            rank=sp->rank_from;
            want=(uint32_t)sp->rank_to-sp->rank_from+1u;
        } else {
            rank=sp->source==EXP_CE_SRC_CUP_WINNER?1u:2u;
            want=1u;
        }
        /* "fill_to": this table completes the list up to that many places, passing over clubs already in */
        if(league && sp->fill_to)want=sp->fill_to>k?sp->fill_to-k:0u;
        /* a cup place with "else_next" and "to": N goes down the finishing order only to place N; with no
         * free, eligible club there it stays empty and the next rule ("fill_to") completes the list */
        const int capped=sp->source==EXP_CE_SRC_CUP_WINNER && sp->else_next && !sp->rank_from && sp->rank_to;
        while(taken<want) {
            ExpandedClubKey c;
            uint32_t xi;
            int skip=0;
            if(sp->else_next==2u &&
               (rank>2u || (rank==2u && src->nfinal<2u))) {
                snprintf(why,wl,"cup %lu: no eligible runner-up for the duplicate winner",
                         (unsigned long)sp->competition);
                return -1;
            }
            if(capped && rank>sp->rank_to)break;
            if(rank<1u || rank>(league?league_rank_count(src):src->nfinal)) {
                if(league && sp->reallocate) { /* table too short: the slots go
                                                  to the next receiving rule */
                    deficit+=want-taken;deficit_source=sp->competition;
                    break;
                }
                snprintf(why,wl,"source %lu has no rank %lu",
                         (unsigned long)sp->competition,(unsigned long)rank);
                return -1;
            }
            c=(ExpandedClubKey){e->key.competition.world,
              league?league_rank_at(src,rank-1u):src->final_order[rank-1u],
              src->participant_kind};
            for(xi=0;xi<sp->nexclude;++xi)
                if(sp->exclude[xi]==c.stable_club)skip=1;
            if(skip){++rank;continue;} /* excluded: does not use a slot */
            if(!skip && (league || capped || sp->source==EXP_CE_SRC_CUP_RUNNER_UP) && sp->nnot_members) {   /* members of other competitions of the season (CONMEBOL registers) do not count */
                uint32_t z;
                for(z=0;z<sp->nnot_members && !skip;++z) {
                    const ExpCeEdition *m=same_season_edition(sp->not_members[z],e->year);
                    if(!m){if(def_find(sp->not_members[z]))return 0;continue;}   /* wait for the memberships */
                    if(ed_has_club(m,c.stable_club))skip=1;
                }
                if(skip){
                    ++rank;
                    if(!league && sp->skip_qualified && want>taken)--want;
                    continue;
                }
            }
            {   const int el=(sp->else_next==2u && rank==1u)?1:source_eligible(sp,e,c);
                if(el<0)return 0;
                if(!el){++rank;if(sp->skip_qualified && want>taken)--want;continue;}
            }
            if(sp->source==EXP_CE_SRC_CUP_WINNER && sp->else_next &&
               entrant_has(e->entrants,k,c)){++rank;continue;} /* the runner-up takes the place */
            if(entrant_has(e->entrants,k,c) && sp->nfallback) {
                uint32_t f,q4;
                int found=0;
                for(f=0u;f<sp->nfallback && !found;++f) {
                    const ExpCeEdition *o=NULL;
                    for(q4=0u;q4<s_ce.neds;++q4)
                        if(s_ce.eds[q4].def_id==sp->fallback[f] && s_ce.eds[q4].year==src->year &&
                           s_ce.eds[q4].state>=EXP_CE_ED_COMPLETED && s_ce.eds[q4].nfinal)o=&s_ce.eds[q4];
                    if(!o || sp->fallback_rank[f]>o->nfinal)continue;
                    c.stable_club=o->final_order[sp->fallback_rank[f]-1u];
                    found=!entrant_has(e->entrants,k,c);
                }
                if(!found){snprintf(why,wl,"no free replacement for a club qualified twice");return -1;}
            }
            if(entrant_has(e->entrants,k,c) && sp->realloc_same_assoc && !league) {
                const uint32_t ac=(c.stable_club>>16)&0xffu;uint32_t q2;
                for(q2=0u;q2<npending && pending_assoc[q2]!=ac;++q2){}
                if(q2==npending) {
                    if(npending>=8u)return -1;
                    pending_assoc[npending]=ac;pending_n[npending++]=0u;
                }
                if(pending_n[q2]>=15u)return -1;
                ++pending_n[q2];++duplicates;
                break;   /* the slot passes to SAME_ASSOCIATION_LEAGUE */
            }
            if(entrant_has(e->entrants,k,c) && league && sp->fill_to){++rank;continue;} /* next in the table */
            if(entrant_has(e->entrants,k,c) && sp->skip_qualified){++duplicates;++rank;if(want>taken)--want;continue;}
            if(entrant_has(e->entrants,k,c)) {
                if(!sp->reallocate) {
                    snprintf(why,wl,"dup club %lu: no realloc src=%lu/%lu rank=%lu",
                             (unsigned long)c.stable_club,(unsigned long)s,(unsigned long)sp->competition,(unsigned long)rank);
                    return -1;
                }
                if(!league && !sp->rank_from){++deficit;deficit_source=sp->competition;break;} /* slot passes on */
                ++rank;continue;
            }
            if(k>=EXP_CE_MAX_ENTRANTS)return -1;
            e->entrants[k]=(ExpCeEntrant){c,
                (league && rank!=sp->rank_from+taken)?EXP_CE_SRC_REALLOCATED:
                (sp->else_next==2u && rank==2u)?EXP_CE_SRC_CUP_RUNNER_UP:
                    sp->source,
                (uint8_t)rank,0u,(uint8_t)(k+1u),sp->join_phase,sp->competition,
                src->key.start_day};
            ++k;++taken;++rank;
        }
    }
    if(d->order_by_regional_rank && k>=2u) {   /* 04/12/2026: the last two entrants are bracket
                                                * runners-up, better regional rank first */
        uint32_t q,rank_of[2]={0u,0u};
        for(q=0u;q<2u;++q) {
            const ExpCeEntrant *ru=&e->entrants[k-2u+q];
            const ExpCeDef *bd=def_find(ru->from_competition);
            uint32_t i,j;
            for(i=0u;bd && i<s_ce.neds;++i) {
                const ExpCeEdition *o=&s_ce.eds[i];
                if(o->def_id!=bd->id || o->year!=e->year)continue;
                for(j=0u;j<o->nentrants && j<bd->regional_rank_slots_n;++j)
                    if(o->entrants[j].club.stable_club==ru->club.stable_club)
                        rank_of[q]=bd->regional_rank_slots[j];
            }
            if(!rank_of[q]){snprintf(why,wl,"play-off runner-up without a regional rank");return -1;}
        }
        if(rank_of[1]<rank_of[0]) {
            const ExpCeEntrant t=e->entrants[k-2u];
            e->entrants[k-2u]=e->entrants[k-1u];e->entrants[k-1u]=t;
            e->entrants[k-2u].seed=(uint8_t)(k-1u);e->entrants[k-1u].seed=(uint8_t)k;
        }
    }
    if(npending) {
        snprintf(why,wl,"same-association slot(s) without a receiving rule");
        return -1;
    }
    if(deficit) {
        snprintf(why,wl,"%lu reallocated slot(s) without a receiving rule (source %lu)",
                 (unsigned long)deficit,(unsigned long)deficit_source);
        return -1;
    }
    if(d->nsuccessor_seed_order && e->year!=d->first_year) {
        uint32_t z;
        if(k!=d->nsuccessor_seed_order) {
            snprintf(why,wl,"successor_seed_order: entrant count mismatch");return -1;
        }
        for(z=0;z<k;++z)e->entrants[z].seed=d->successor_seed_order[z];
        if(!seeded_bracket_entries(d,e->entrants,k)) {
            snprintf(why,wl,"successor_seed_order: incompatible entry phase/seed");return -1;
        }
    }
    if(d->auto_split_on) {
        /* entry phase by frozen rating: the lowest-rated clubs of the marked group play the early round,
         * the others enter one round later; seeds are renumbered group by group, original order kept */
        uint32_t i,j,cnt=0u,idx[EXP_CE_MAX_ENTRANTS],pts[EXP_CE_MAX_ENTRANTS];
        ExpCeEntrant tmp[EXP_CE_MAX_ENTRANTS];
        uint32_t at=0u,ph;
        for(i=0;i<k;++i) {
            if(e->entrants[i].join_phase!=d->auto_split_from)continue;
            pts[cnt]=rating_of(d,e->year,e->entrants[i].club.stable_club);
            idx[cnt++]=i;
        }
        if(s_nraw && d->id==s_pubrank.def_id && d->auto_split_size2 && e->year>d->first_year+1u) {
            /* The best two non-promoted Serie B clubs get round three only if
             * they already hold one of the places in the early-round pool. */
            const uint32_t series_a=ExpCe_LeagueCompetitionId(d->country,s_rank_comp,0u);
            const uint32_t series_b=ExpCe_LeagueCompetitionId(d->country,s_rank_comp,1u);
            const ExpCeEdition *top=same_season_edition(series_a,e->year);
            const ExpCeEdition *second=same_season_edition(series_b,(uint16_t)(e->year-1u));
            uint32_t eligible=0u;
            if(!top || !second || second->state<EXP_CE_ED_COMPLETED)return 0;
            for(i=0u;i<league_rank_count(second) && eligible<2u;++i) {
                const uint32_t club=league_rank_at(second,i);
                if(ed_has_club(top,club))continue;
                ++eligible;
                for(j=0u;j<cnt;++j)if(e->entrants[idx[j]].club.stable_club==club)
                    pts[j]=UINT32_MAX;
            }
        }
        if(cnt<(uint32_t)d->auto_split_size+d->auto_split_size2) {
            snprintf(why,wl,"auto_split: %lu clubs for %lu early slots",(unsigned long)cnt,(unsigned long)d->auto_split_size);
            return -1;
        }
        for(i=0;i<cnt;++i) {   /* rank: lower points first; ties: higher stable id first (inverse of rated_seed) */
            uint32_t below=0u;
            for(j=0;j<cnt;++j)
                if(pts[j]<pts[i] || (pts[j]==pts[i] && e->entrants[idx[j]].club.stable_club>e->entrants[idx[i]].club.stable_club))++below;
            if(below>=d->auto_split_size) {
                if(d->auto_split_size2 && below>=(uint32_t)d->auto_split_size+d->auto_split_size2)e->entrants[idx[i]].join_phase=d->auto_split_to2;
                else e->entrants[idx[i]].join_phase=d->auto_split_to;
            }
        }
        for(ph=0;ph<8u;++ph)
            for(i=0;i<k;++i)if(e->entrants[i].join_phase==ph){tmp[at]=e->entrants[i];tmp[at].seed=(uint8_t)(at+1u);++at;}
        if(at!=k)return -1;
        memcpy(e->entrants,tmp,(size_t)k*sizeof *tmp);
    }
    e->nentrants=k;
    return 1;
}
/* 1 = the family's promotion/relegation counts form a simple chain
 * (relegated(d) == promoted(d+1), none above the top / below the bottom)
 * and every division is defined; 0 = rollover needs a distribution rule. */
int ExpCe_LeagueFamilyChainOk(uint8_t country,uint8_t comp_id)
{
    const ExpCeDef *d0=def_find(ExpCe_LeagueCompetitionId(country,comp_id,0u));
    uint32_t i;
    if(!d0 || !d0->divisions || d0->divisions>16u || d0->promoted)return 0;
    for(i=0;i<d0->divisions;++i) {
        const ExpCeDef *a=def_find(ExpCe_LeagueCompetitionId(country,comp_id,(uint8_t)i));
        const ExpCeDef *b=i+1u<d0->divisions?
            def_find(ExpCe_LeagueCompetitionId(country,comp_id,(uint8_t)(i+1u))):NULL;
        if(!a)return 0;
        if(i+1u==d0->divisions){if(a->relegated)return 0;}
        else if(!b || a->relegated!=b->promoted)return 0;
    }
    return 1;
}
/* Length of the LEADING simple chain of a family whose full chain is broken
 * (e.g. parallel groups below): divisions 0..len-1 with relegated(d) ==
 * promoted(d+1) > 0 for every inner pair. Movement is performed inside this
 * prefix only; the division at its bottom executes no relegation toward the
 * non-chain divisions and the divisions below keep their clubs. A prefix of
 * one division is no chain (the family stays blocked). */
static uint32_t league_chain_prefix(const ExpCeDef *d0)
{
    uint32_t i,len=1u;
    if(!d0 || !d0->divisions || d0->divisions>16u || d0->promoted)return 0u;
    for(i=0;i+1u<d0->divisions;++i) {
        const ExpCeDef *a=def_find(ExpCe_LeagueCompetitionId(d0->country,d0->comp_id,(uint8_t)i));
        const ExpCeDef *b=def_find(ExpCe_LeagueCompetitionId(d0->country,d0->comp_id,(uint8_t)(i+1u)));
        if(!a || !b || !a->relegated || a->relegated!=b->promoted)break;
        len=i+2u;
    }
    return len>=2u?len:0u;
}
/* Distinct calendar windows and no sporting links: these are independent
 * divisions sharing a native catalogue record, not one promotion chain.
 * Preserve the existing family path whenever a movement/link is declared. */
static int league_family_independent(const ExpCeDef *d)
{
    const ExpCeDef *first=NULL;
    uint32_t i;
    int different=0;
    if(!d || d->origin!=EXP_CE_ORIGIN_LEAGUE || d->native_graph ||
       d->divisions<2u || d->divisions>16u)return 0;
    for(i=0u;i<d->divisions;++i) {
        const ExpCeDef *x=def_find(ExpCe_LeagueCompetitionId(d->country,d->comp_id,(uint8_t)i));
        const ExpCeWindow *w,*f;
        if(!x || x->divisions!=d->divisions || x->promoted || x->relegated ||
           x->missing[0] || !x->phases[0].has_window)return 0;
        if(!first){first=x;continue;}
        w=&x->phases[0].window;f=&first->phases[0].window;
        if(w->first_m!=f->first_m || w->first_d!=f->first_d ||
           w->last_m!=f->last_m || w->last_d!=f->last_d ||
           w->last_year_offset!=f->last_year_offset)different=1;
    }
    return different;
}
static int league_independent_rollover(ExpandedUniversalRegistry *r,
    const ExpCeHost *host,const ExpCeDef *d,ExpCeEdition *e)
{
    const uint32_t idx=(uint32_t)(e-s_ce.eds);
    const uint16_t year=(uint16_t)(e->year+1u);
    ExpCeEdition *n;
    int32_t start=0;
    uint32_t i;
    uint32_t xw=0u,xx=0u;
    int xs=0;                                   /* v340: A-League side of the exchange */
    const ExpCeDef *xa=NULL;                    /* v340: region side */
    const ExpCeEdition *xp=NULL,*xsx=NULL;
    int xr=0;
    uint32_t mup[8],mdn[8],nm=0u;               /* 04/12/2026 promotion play-offs */
    if(e->successor || e->block || e->year==65535u ||
       e->nentrants!=d->clubs || e->nentrants>EXP_CE_MAX_ENTRANTS)return 0;
    for(i=0u;i<s_ce.neds;++i)
        if(s_ce.eds[i].def_id==d->id && s_ce.eds[i].year==year)return 0;
    if(d->xch_nbr) {
        if(xch_moves(d,e,mup,mdn,&nm)<0)return 0;
    } else if(d->xch_on) {
        xs=xch_decide(d,e,&xw,&xx);
        if(xs<0)return 0;                       /* the champion edition of this year is not complete */
    } else if((xa=xch_link(d))!=NULL) {
        xr=xch_region_state(xa,e,&xp,&xsx);
        if(xr<0)return 0;                       /* the top league has not rolled over yet */
    }
    if(!edition_start_day(d,year,&start) || !(n=ed_new(d,year,start)))return 0;
    e=&s_ce.eds[idx]; /* ed_new may reallocate */
    e->successor=1u;
    if(xa)xr=xch_region_state(xa,e,&xp,&xsx);   /* ed_new may have moved the edition array */
    n->nentrants=e->nentrants;
    for(i=0u;i<e->nentrants;++i)
        n->entrants[i]=(ExpCeEntrant){e->entrants[i].club,
            EXP_CE_SRC_KEPT_NO_MOVEMENT,0u,0u,(uint8_t)(i+1u),0u,
            d->id,e->key.start_day};
    n->state=EXP_CE_ED_PARTICIPANTS;
    if(nm) {
        uint32_t k;
        for(k=0u;k<nm;++k)
            for(i=0u;i<n->nentrants;++i)
                if(n->entrants[i].club.stable_club==mdn[k]) {
                    n->entrants[i]=(ExpCeEntrant){(ExpandedClubKey){d->world,mup[k],EXP_PARTICIPANT_CLUB},
                        EXP_CE_SRC_PROMOTED,0u,0u,(uint8_t)(i+1u),0u,d->xch_po,e->key.start_day};
                    break;
                }
        ed_log("EDITION_PARTICIPANTS",n,"promotion play-offs: bracket and play-off winners up, bottom and beaten clubs down");
        return 1;
    }
    if(xs==1) {                                  /* the champion replaces the club ranked last */
        for(i=0u;i<n->nentrants;++i)
            if(n->entrants[i].club.stable_club==xx) {
                n->entrants[i]=(ExpCeEntrant){(ExpandedClubKey){d->world,xw,EXP_PARTICIPANT_CLUB},
                    EXP_CE_SRC_CUP_WINNER,0u,0u,(uint8_t)(i+1u),0u,d->xch_champ,e->key.start_day};
                break;
            }
        ed_log("EDITION_PARTICIPANTS",n,"league exchange: cup winner promoted, last ranked relegated to its region");
        return 1;
    }
    if(d->pool_direct && !e->partial && league_rank_count(e)==e->nentrants && e->nentrants<=64u) {
        /* v311 bottom pool exchange: complete regular order, deterministic roles, the OG
         * play-out winner when a challenger plays; one atomic successor */
        uint32_t members[64],ranked[64],pool[EXP_CE_MAX_POOL_UNIVERSE],np,nxm[64],
                 nxp[EXP_CE_MAX_POOL_UNIVERSE],win[EXP_CE_MAX_PLAYOUT_PAIRS]={0},k;
        ExpCePoolSwap work[EXP_CE_MAX_POOL_EXCHANGES];
        int rc;
        uint32_t pdirect=d->pool_direct;
        for(k=0u;k<e->nentrants;++k){members[k]=e->entrants[k].club.stable_club;ranked[k]=league_rank_at(e,k);}
        np=pool_roles(d,e,pool,EXP_CE_MAX_POOL_UNIVERSE);
        if(np==UINT32_MAX)goto pool_fail;
        if(np<pdirect+d->pool_playoff) {
            /* 04/12/2026 (user: promotion and relegation always): fewer free clubs than places
             * this season -> swap as many as there are */
            if(np<=d->pool_playoff) {
                if(!(xr==1 && xa->xch_nbr))goto pool_fail;
                for(k=0u;k<e->nentrants;++k)nxm[k]=members[k];
                goto pool_exchange;
            }
            pdirect=np-d->pool_playoff;
        }
        for(k=0u;k<d->pool_playoff && k<EXP_CE_MAX_PLAYOUT_PAIRS;++k) {   /* v387: every pair decided */
            ExpandedClubKey w,l;
            if(ExpCeTie_Resolve(r,e->key,EXP_CE_STAGE(EXP_CE_PLAYOUT_PHASE,EXP_CE_KO_GROUP),k+1u,
                                &d->playout.match,&w,&l)!=EXP_CE_TIE_DECIDED)goto pool_fail;
            win[k]=w.stable_club;
        }
        rc=ExpCePool_TransitionN(1,1,members,ranked,e->nentrants,pool,np,pdirect,d->pool_playoff,
                                 win,work,EXP_CE_MAX_POOL_EXCHANGES,nxm,nxp);
        if(rc!=EXP_CE_POOL_READY)goto pool_fail;
pool_exchange:
        if(xr==1) {                              /* v340: exchange with the top league through the pool */
            uint32_t nn=e->nentrants,xin[4],nxin=0u;
            if(xch_region_adjust(d,xa,e,xp,xsx,nxm,&nn,e->nentrants,ranked,e->nentrants,pool,np,xin,&nxin)<0) {
                ed_block(r,host,n,EXP_CE_BLOCK_DATA_MISSING,"league exchange: no free club available for the region");
                return 1;
            }
        }
        for(k=0u;k<e->nentrants;++k) {
            uint32_t q,from=0u;
            for(q=0u;q<e->nentrants;++q)if(e->entrants[q].club.stable_club==nxm[k])from=1u;
            n->entrants[k]=(ExpCeEntrant){(ExpandedClubKey){d->world,nxm[k],EXP_PARTICIPANT_CLUB},
                from?EXP_CE_SRC_KEPT_NO_MOVEMENT:EXP_CE_SRC_PROMOTED,0u,0u,(uint8_t)(k+1u),0u,d->id,e->key.start_day};
            if(!from)n->entrants[k].source=EXP_CE_SRC_PROMOTED; /* entered from the pool */
            if(!from && xr==1 && ed_has_club(xp,nxm[k]))n->entrants[k].source=EXP_CE_SRC_RELEGATED; /* from the top league */
        }
        ed_log("EDITION_PARTICIPANTS",n,"bottom pool exchange (direct drops, play-out, roles by CE draw)");
        (void)r;(void)host;
        return 1;
pool_fail:
        if(xr==1 && xch_region_affected(d,xa,e,xp,xsx)) {   /* v340: never lose the club that moved */
            ed_block(r,host,n,EXP_CE_BLOCK_DATA_MISSING,"league exchange: the region pool cannot be applied");
            return 1;
        }
        ed_log("EDITION_PARTICIPANTS",n,"bottom pool exchange not possible yet: same clubs");
    } else {
    if(xr==1 && xch_region_affected(d,xa,e,xp,xsx)) {      /* v340: a region without a pool cannot absorb it */
        ed_block(r,host,n,EXP_CE_BLOCK_DATA_MISSING,"league exchange: the region has no pool");
        return 1;
    }
    ed_log("EDITION_PARTICIPANTS",n,"independent calendar: same clubs, no movement");
    }
    (void)r;(void)host;
    return 1;
}
/* League family rollover: all divisions of (country, comp_id) completed.
 * 1 created successors, 0 wait, -1 blocked. */
/* Prepare every successor in private memory before publishing any of them.
 * One malformed ranking or allocation failure must not split a family.
 * The existing prefix/partial policies are preserved, not expanded here. */
/* v309: the clubs a division promotes at rollover (stable ids, best first).
 * Normal: the first `promoted` regular ranks. promotion_playoff: the first
 * promoted-1 regular ranks plus the WINNER of the finals (a club outside them
 * by construction). UINT32_MAX = the finals result is missing/inconsistent. */
/* Paired annual tournament of a league (Clausura of an Apertura family): rules of kind 4/5/6 read it. */
static CeAvgSeed *s_avgseed;static uint32_t s_navgseed,s_cavgseed;
static void avgseed_reset(void)
{
    uint32_t i;
    for(i=0u;i<s_navgseed;++i)free(s_avgseed[i].rows);
    free(s_avgseed);s_avgseed=NULL;s_navgseed=s_cavgseed=0u;
}
static const CeAvgSeed *avgseed_find(uint32_t def)
{uint32_t i;for(i=0u;i<s_navgseed;++i)if(s_avgseed[i].def==def)return &s_avgseed[i];return NULL;}
static const ExpCeDef *pair_def_of(const ExpCeDef *dd)
{
    uint32_t i;
    for(i=0u;i<s_ce.ndefs;++i)
        if(s_ce.defs[i].annual_aggregate && s_ce.defs[i].world==dd->world && s_ce.defs[i].sources[0].competition==dd->id)
            return &s_ce.defs[i];
    return NULL;
}
static const ExpCeEdition *pair_edition(const ExpCeDef *pd,uint32_t year)
{
    uint32_t i;
    for(i=0u;i<s_ce.neds;++i)if(s_ce.eds[i].def_id==pd->id && s_ce.eds[i].year==year)return &s_ce.eds[i];
    return NULL;
}
static int uses_pair_rules(const ExpCeDef *dd)
{
    uint32_t i;
    for(i=0u;i<dd->nup_rule;++i)if(dd->up_rule[i].kind>=4u)return 1;
    for(i=0u;i<dd->ndn_rule;++i)if(dd->dn_rule[i].kind>=4u)return 1;
    return 0;
}
/* The clubs named by written movement rules; UINT32_MAX while one is not decided or two rules give one club. */
static uint32_t ruled_set(const ExpandedUniversalRegistry *r,const ExpCeDef *dd,const ExpCeEdition *o,
                          int up,uint32_t *out)
{
    const uint32_t count=up?dd->nup_rule:dd->ndn_rule;
    uint32_t n=0u,i,j;
    for(i=0u;i<count && n<15u;++i) {
        const uint8_t kind=up?dd->up_rule[i].kind:dd->dn_rule[i].kind;
        const uint32_t phase=up?dd->up_rule[i].phase:dd->dn_rule[i].phase;
        const uint32_t group=up?dd->up_rule[i].group:dd->dn_rule[i].group;
        const int rank=up?dd->up_rule[i].rank:dd->dn_rule[i].rank;
        uint32_t club=0u;
        if(kind==1u) {
            ExpandedClubKey winner;
            if(!ko_side(r,dd,o,phase,group,1,&winner))return UINT32_MAX;
            club=winner.stable_club;
            if(rank>0) {
                for(j=0u;j<n && out[j]!=club;++j){}
                if(j<n) {
                    ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
                    uint32_t used=0u,candidate;
                    const int follows_table=up && i && dd->up_rule[i-1u].kind==2u;
                    const uint32_t table_phase=follows_table?dd->up_rule[i-1u].phase:0u;
                    const uint32_t table_group=follows_table?dd->up_rule[i-1u].group:1u;
                    if(table_phase>=dd->nphases || table_group>dd->phases[table_phase].groups ||
                       !ExpCeTable_Compute(r,o->key,EXP_CE_STAGE(table_phase,table_group),&dd->phases[table_phase].table,
                           NULL,NULL,rows,EXP_CE_MAX_ENTRANTS,&used))return UINT32_MAX;
                    for(candidate=(uint32_t)rank-1u;candidate<used;++candidate) {
                        club=rows[candidate].club.stable_club;
                        for(j=0u;j<n && out[j]!=club;++j){}
                        if(j==n)break;
                    }
                    if(candidate==used)return UINT32_MAX;
                }
            }
        } else if(kind==2u) {
            ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
            uint32_t used=0u;
            if(phase>=dd->nphases || !ExpCeTable_Compute(r,o->key,EXP_CE_STAGE(phase,group),&dd->phases[phase].table,
                   NULL,NULL,rows,EXP_CE_MAX_ENTRANTS,&used) || !rank || (uint32_t)(rank>0?rank:-rank)>used)
                return UINT32_MAX;
            club=rows[rank>0?(uint32_t)rank-1u:used-(uint32_t)(-rank)].club.stable_club;
        } else if(kind>=4u) {
            const ExpCeDef *pd=pair_def_of(dd);
            const ExpCeEdition *pe=pd?pair_edition(pd,o->year):NULL;
            if(!pd || !pe || pe->block || pe->state<EXP_CE_ED_COMPLETED)return UINT32_MAX;
            if(kind==6u) {
                ExpandedClubKey w,l;
                if(phase>=pd->nphases || ExpCeTie_Resolve(r,pe->key,EXP_CE_STAGE(phase,EXP_CE_KO_GROUP),group,
                       &pd->phases[phase].match,&w,&l)!=EXP_CE_TIE_DECIDED)return UINT32_MAX;
                club=w.stable_club;
            } else if(kind==7u) {
                ExpandedClubKey cw,cbt,lo;
                ExpCeAnnualTotal tot[EXP_CE_MAX_ENTRANTS];
                uint32_t cls[EXP_CE_MAX_ENTRANTS],used=0u;
                const CeAvgSeed *sd=avgseed_find(pd->id);
                const int t=cut_tie_pair(r,NULL,pd,pe,(uint32_t)rank,&cw,&cbt);
                if(t==1) {      /* two clubs level across the cut line: the one that loses the play-off goes down */
                    if(!ko_side(r,pd,pe,phase,1u,0,&lo))return UINT32_MAX;
                    club=lo.stable_club;
                } else if(t==0) {
                    if(ExpCe_AnnualAverageOrder(pe->key,sd?sd->rows:NULL,sd?sd->n:0u,tot,cls,EXP_CE_MAX_ENTRANTS,&used)!=
                           EXP_CE_POOL_READY || rank<1 || (uint32_t)rank>used)return UINT32_MAX;
                    club=tot[rank-1].club;
                } else return UINT32_MAX;
            } else if(kind==4u) {
                ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
                uint32_t used=0u;
                if(!ExpCe_AnnualTable(r,NULL,pe->key,rows,EXP_CE_MAX_ENTRANTS,&used) || !rank ||
                   (uint32_t)(rank>0?rank:-rank)>used)return UINT32_MAX;
                club=rows[rank>0?(uint32_t)rank-1u:used-(uint32_t)(-rank)].club.stable_club;
            } else {
                ExpCeAnnualTotal tot[EXP_CE_MAX_ENTRANTS];
                uint32_t cls[EXP_CE_MAX_ENTRANTS],used=0u;
                const CeAvgSeed *sd=avgseed_find(pd->id);
                if(ExpCe_AnnualAverageOrder(pe->key,sd?sd->rows:NULL,sd?sd->n:0u,tot,cls,EXP_CE_MAX_ENTRANTS,&used)!=
                       EXP_CE_POOL_READY || rank<1 || (uint32_t)rank>used)return UINT32_MAX;
                /* a tie of the multi-year average on the cut line needs the real decider: never a lot */
                if((uint32_t)rank<used && count>0u && (uint32_t)rank==count && cls[rank-1]==cls[rank]){
                    static uint64_t told[32];static unsigned ntold;
                    const uint64_t tk=((uint64_t)dd->id<<24)|((uint64_t)o->year<<8)|(uint64_t)(uint8_t)rank;
                    unsigned ti,known=0u;
                    for(ti=0u;ti<ntold;++ti)if(told[ti]==tk)known=1u;
                    if(!known && ntold<32u){told[ntold++]=tk;
                    fprintf(stderr,"[ce-engine] PROMEDIOS_TIE_ON_CUT_LINE def=%lu year=%u place=%d: decider not implemented, rollover waits\n",
                            (unsigned long)dd->id,(unsigned)o->year,(int)rank);}
                    return UINT32_MAX;
                }
                club=tot[rank-1].club;
            }
        } else {
            const uint32_t cnt=league_rank_count(o);
            if(!rank || (uint32_t)(rank>0?rank:-rank)>cnt)return UINT32_MAX;
            club=league_rank_at(o,rank>0?(uint32_t)rank-1u:cnt-(uint32_t)(-rank));
        }
        for(j=0u;j<n;++j)if(out[j]==club)return UINT32_MAX;
        out[n++]=club;
    }
    return n;
}
static uint32_t league_up_set(const ExpandedUniversalRegistry *r,const ExpCeDef *dd,
                             const ExpCeEdition *o,uint32_t *out)
{
    uint32_t n=0u,j;
    if(dd->nup_rule)return ruled_set(r,dd,o,1,out);
    if(!dd->promoted)return 0u;
    if(dd->promoted>15u)return UINT32_MAX;
    if(dd->promo_excl_n) {          /* v430: first `promoted` eligible clubs in ranking order */
        uint32_t cand[EXP_CE_MAX_ENTRANTS+1u],nc=0u,k,skip;
        for(j=0u;j<league_rank_count(o) && nc<EXP_CE_MAX_ENTRANTS;++j)cand[nc++]=league_rank_at(o,j);
        if(dd->promotion_playoff && !ExpCe_FinalsSkipped(r,dd,o) && o->nfinal) {
            const uint32_t w=o->final_order[0];
            for(k=0u;k<nc && cand[k]!=w;++k){}
            if(k==nc && nc<EXP_CE_MAX_ENTRANTS)cand[nc++]=w;
        }
        {   /* vacancy play-off: its winner takes the place of the non-promotable finalist */
            uint32_t vp,zv;uint32_t vac=0u;int have=0;
            for(vp=0u;vp<dd->nphases;++vp)
                if(dd->phases[vp].dead_gap==EXP_CE_DEAD_IF_FINALIST_EXCLUDED &&
                   phase_generated(r,o->key,vp)) {
                    ExpandedClubKey vw,vl;
                    if(ExpCeTie_Resolve(r,o->key,EXP_CE_STAGE(vp,EXP_CE_KO_GROUP),1u,
                           &dd->phases[vp].match,&vw,&vl)==EXP_CE_TIE_DECIDED) {
                        vac=vw.stable_club;have=1;
                    }
                }
            for(zv=0u;zv<nc && cand[zv]!=vac;++zv){}
            if(have && zv==nc) {
                uint32_t at=(nc && o->nfinal>=2u && (cand[0]==o->final_order[0] || cand[0]==o->final_order[1]))?1u:0u;
                if(at>nc)at=nc;
                if(nc<EXP_CE_MAX_ENTRANTS) {
                    for(k=nc;k>at;--k)cand[k]=cand[k-1u];
                    cand[at]=vac;++nc;
                }
            }
        }
        for(j=0u;j<nc && n<dd->promoted;++j) {
            skip=promo_excl_now(r,dd,o,cand[j]);
            if(!skip)out[n++]=cand[j];
        }
        return n<dd->promoted?UINT32_MAX:n;
    }
    if(!dd->promotion_playoff || ExpCe_FinalsSkipped(r,dd,o)) {
        if(league_rank_count(o)<dd->promoted)return UINT32_MAX;
        for(j=0;j<dd->promoted;++j)out[n++]=league_rank_at(o,j);
        return n;
    }
    if(o->nfinal<1u || league_rank_count(o)<dd->promoted)return UINT32_MAX;
    for(j=0;j+1u<dd->promoted;++j)out[n++]=league_rank_at(o,j);
    for(j=0;j<n;++j)if(out[j]==o->final_order[0])return UINT32_MAX;
    out[n++]=o->final_order[0];
    return n;
}
static int up_has(const uint32_t *a,uint32_t n,uint32_t v)
{uint32_t i;for(i=0;i<n;++i)if(a[i]==v)return 1;return 0;}
/* v310: the clubs a division relegates (`want` movements). Normal: the bottom
 * `want` regular ranks. With an active play-out: the bottom want-1 ranks plus the
 * LOSER of the play-out tie (UINT32_MAX when it is not decided/inconsistent). */
static uint32_t league_down_set(const ExpandedUniversalRegistry *r,const ExpCeDef *dd,
                                const ExpCeEdition *o,uint32_t want,uint32_t *out)
{
    const uint32_t cnt=league_rank_count(o);
    uint32_t n=0u,j;
    if(dd->ndn_rule && want==dd->relegated)return ruled_set(r,dd,o,0,out);
    if(!want)return 0u;
    if(want>15u || cnt<want)return UINT32_MAX;
    if(ExpCe_PlayoutActive(dd) && want==dd->relegated) {
        uint32_t losers[EXP_CE_MAX_PLAYOUT_PAIRS],np=ExpCe_PlayoutPairCount(dd);
        if(np>want || !playout_losers(r,dd,o,losers))return UINT32_MAX;
        for(j=cnt-(want-np);j<cnt;++j)out[n++]=league_rank_at(o,j);
        for(j=0u;j<np;++j){
            if(up_has(out,n,losers[j]))return UINT32_MAX;
            out[n++]=losers[j];
        }
        return n;
    }
    for(j=cnt-want;j<cnt;++j)out[n++]=league_rank_at(o,j);
    return n;
}
static const ExpCeEdition *semester_edition(uint32_t def,uint16_t year)
{
    uint32_t i;
    for(i=0u;i<s_ce.neds;++i)
        if(s_ce.eds[i].def_id==def && s_ce.eds[i].year==year)return &s_ce.eds[i];
    return NULL;
}
/* the two worst averages; level averages: the lower club of this year's regular table */
static int semester_drops(const CeSemester *s,uint32_t division,const ExpCeEdition *second,uint32_t out[2])
{
    ExpCePoolAverageRow rows[EXP_CE_MAX_ENTRANTS];
    uint32_t n=0u,i,k;
    const int state=annual_average_rows(second->key,s->seed[division],s->nseed[division],rows,&n);
    if(state!=EXP_CE_POOL_READY || n<3u)return state==EXP_CE_POOL_WAIT?0:-1;
    for(k=0u;k<2u;++k) {
        uint32_t worst=UINT32_MAX;
        for(i=0u;i<n;++i) {
            if(!rows[i].played)return -1;
            if(k && rows[i].club==out[0])continue;
            if(worst==UINT32_MAX ||
               (uint64_t)rows[i].points*rows[worst].played<=(uint64_t)rows[worst].points*rows[i].played)
                worst=i;
        }
        out[k]=rows[worst].club;
    }
    return 1;
}
/* whole-year table: every match of both tournaments, knockouts included (shoot-outs do
 * not count). Level clubs: goal difference, goals, away goals, fewer conceded, wins. */
static int semester_year_table(const ExpandedUniversalRegistry *r,const ExpCeEdition *first,
    const ExpCeEdition *second,const ExpCeDef *sd,uint32_t *order,uint32_t *count)
{
    struct {uint32_t club,games;int32_t v[6];} row[EXP_CE_MAX_ENTRANTS],x;
    const uint32_t n=second->nentrants;
    uint32_t i,j,side;
    if(n>EXP_CE_MAX_ENTRANTS || r->fixture_count!=r->ledger.count)return 0;
    memset(row,0,(size_t)n*sizeof *row);
    for(i=0u;i<n;++i)row[i].club=second->entrants[i].club.stable_club;
    for(i=0u;i<r->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        const ExpandedFixtureLedgerEntry *l=&r->ledger.entries[i];
        if(!ExpandedEditionKey_Equal(f->key.edition,first->key) &&
           !ExpandedEditionKey_Equal(f->key.edition,second->key))continue;
        if(l->state!=EXP_FIXTURE_PLAYED)return 0;
        for(side=0u;side<2u;++side) {
            const uint32_t club=side?f->away.stable_club:f->home.stable_club;
            const int32_t gf=side?l->score.away:l->score.home,ga=side?l->score.home:l->score.away;
            for(j=0u;j<n && row[j].club!=club;++j){}
            if(j==n)return 0;                    /* both tournaments have the same clubs */
            ++row[j].games;
            row[j].v[0]+=gf>ga?sd->annual_table.win:gf==ga?sd->annual_table.draw:sd->annual_table.loss;
            row[j].v[1]+=gf-ga;
            row[j].v[2]+=gf;
            row[j].v[3]+=side?gf:0;
            row[j].v[4]-=ga;
            row[j].v[5]+=gf>ga;
        }
    }
    for(i=0u;i<n;++i)if(!row[i].games)return 0;
    for(i=1u;i<n;++i) {
        uint32_t at=i;
        x=row[i];
        while(at) {
            uint32_t k=0u;
            while(k<6u && x.v[k]==row[at-1u].v[k])++k;
            if(k==6u?x.club>row[at-1u].club:x.v[k]<row[at-1u].v[k])break;
            row[at]=row[at-1u];--at;
        }
        row[at]=x;
    }
    for(i=0u;i<n;++i)order[i]=row[i].club;
    *count=n;
    return 1;
}
/* An on-demand two-legged final between `better` (hosts the return) and `other`.
 * 1: winner and loser set; 0: created now or still to play; -1: invalid. */
static int semester_final(uint32_t def,uint16_t season,uint32_t better,uint32_t other,
                          uint32_t family,uint32_t *winner,uint32_t *loser)
{
    const ExpCeDef *d=def_find(def);
    ExpandedEditionKey key={0};
    ExpCeEdition *e;
    int32_t base=0,day=0;
    if(!d || !d->on_demand || d->missing[0] || !d->nphases || !d->phases[0].has_window ||
       !ExpandedWorld_DateToIndex((ExpandedWorldDate){season,7u,1u},&base) ||
       !md_on_or_after(d->phases[0].window.first_m,d->phases[0].window.first_d,base,&day))return -1;
    key.competition=(ExpandedCompetitionKey){d->world,d->id};key.start_day=day;
    e=ed_find(key);
    if(!e) {
        if(!(e=ed_new(d,season,day)))return -1;
        e->entrants[0]=(ExpCeEntrant){(ExpandedClubKey){d->world,better,EXP_PARTICIPANT_CLUB},
            EXP_CE_SRC_LEAGUE_MEMBERS,1u,0u,1u,0u,family,0};
        e->entrants[1]=(ExpCeEntrant){(ExpandedClubKey){d->world,other,EXP_PARTICIPANT_CLUB},
            EXP_CE_SRC_LEAGUE_MEMBERS,2u,0u,2u,0u,family,0};
        e->nentrants=2u;e->participant_kind=EXP_PARTICIPANT_CLUB;e->expiry_day=day+30;
        ed_log("EDITION_CREATED",e,"promotion decided by a final");
        return 0;
    }
    if(e->block)return -1;
    if(e->state<EXP_CE_ED_COMPLETED)return 0;
    if(e->nfinal<2u)return -1;
    *winner=e->final_order[0];*loser=e->final_order[1];
    return 1;
}
typedef struct CeSemesterMoves {uint32_t down[2][2],up[2];} CeSemesterMoves;
/* both divisions' relegations, once both second tournaments are over */
static int semester_all_drops(const CeSemester *s,const ExpCeEdition *const *cur,CeSemesterMoves *m)
{
    uint32_t i;
    for(i=0u;i<2u;++i) {
        const ExpCeEdition *second=semester_edition(s->annual[i],cur[i]->year);
        int state;
        if(!second)return 0;
        if(second->block)return -1;
        if(second->state<EXP_CE_ED_COMPLETED)return 0;
        state=semester_drops(s,i,second,m->down[i]);
        if(state!=1)return state;
    }
    return 1;
}
/* 1 ready, 0 waiting (a final may just have been created: edition pointers moved), -1 invalid */
static int semester_moves(const ExpandedUniversalRegistry *r,const CeSemester *s,
                          const ExpCeEdition *const *cur,CeSemesterMoves *m)
{
    const ExpCeEdition *second[2];
    const ExpCeDef *sd;
    uint32_t order[EXP_CE_MAX_ENTRANTS],n=0u,i,c1,c2,p1,p2,direct,rival,best,winner=0u,loser=0u;
    uint16_t year;
    int state;
    /* the promotion finals only need the second division: they are played while the
     * first division is still finishing its season */
    second[1]=semester_edition(s->annual[1],cur[1]->year);
    if(!second[1])return 0;
    if(second[1]->block)return -1;
    if(second[1]->state<EXP_CE_ED_COMPLETED)return 0;
    sd=def_find(s->annual[1]);year=cur[1]->year;
    if(!sd || !cur[1]->nfinal || !second[1]->nfinal ||
       !semester_year_table(r,cur[1],second[1],sd,order,&n) || n<4u)return -1;
    c1=cur[1]->final_order[0];c2=second[1]->final_order[0];
    for(p1=0u;p1<n && order[p1]!=c1;++p1){}
    for(p2=0u;p2<n && order[p2]!=c2;++p2){}
    if(p1==n || p2==n)return -1;
    if(c1!=c2 && p1<2u && p2<2u){m->up[0]=c1;m->up[1]=c2;return semester_all_drops(s,cur,m);}
    if(c1==c2) {                       /* one champion twice: the two best of the rest play */
        direct=c1;
        for(i=0u;i<n && order[i]==c1;++i){}
        best=order[i];
        for(++i;i<n && order[i]==c1;++i){}
        rival=order[i];
    } else {
        if(p1<2u){direct=c1;rival=c2;}
        else if(p2<2u){direct=c2;rival=c1;}
        else {                         /* neither champion in the first two: grand final */
            state=semester_final(s->grand,year,p1<p2?c1:c2,p1<p2?c2:c1,s->family,&direct,&rival);
            if(state!=1)return state;
        }
        for(i=0u;i<n && (order[i]==c1 || order[i]==c2);++i){}
        best=order[i];
    }
    {   uint32_t pa,pb;
        for(pa=0u;pa<n && order[pa]!=best;++pa){}
        for(pb=0u;pb<n && order[pb]!=rival;++pb){}
        state=semester_final(s->playoff,year,pa<pb?best:rival,pa<pb?rival:best,s->family,&winner,&loser);
    }
    if(state!=1)return state;
    m->up[0]=direct;m->up[1]=winner;
    return semester_all_drops(s,cur,m);
}
/* v311: promoted clubs of a parallel level and where the relegated ones go.
 * Fills P (promoted, best first) with their group index, and R (relegated, in order
 * of the upper division regular table). 1 ok, 0 not ready/inconsistent. */
static int parallel_level_plan(const ExpandedUniversalRegistry *r,const ExpCeDef *up,
                               const ExpCeEdition *upc,const ExpCeDef *const *div,
                               const ExpCeEdition *const *cur,
                               uint32_t *P,uint32_t *Pg,uint32_t *nP,uint32_t *R,uint32_t *nR)
{
    uint32_t gi,e,used[8]={0},n=0u,j;
    *nP=0u;*nR=0u;
    for(gi=0u;gi<up->par_n;++gi) {
        uint32_t ups[16],nup=league_up_set(r,div[up->par_groups[gi]],cur[up->par_groups[gi]],ups);
        if(nup==UINT32_MAX || nup!=up->par_per_group)return 0;
        for(j=0u;j<nup;++j){P[n]=ups[j];Pg[n]=gi;++n;}
        used[gi]=nup;
    }
    if(up->par_extra_competition){
        const ExpCeDef *sd=def_find(up->par_extra_competition);
        const ExpCeEdition *src=NULL;
        uint32_t winner,group=UINT32_MAX,k;
        if(up->par_extra!=1u || !sd || sd->world!=up->world ||
           sd->country!=up->country)return 0;
        for(k=0u;k<s_ce.neds;++k){
            const ExpCeEdition *x=&s_ce.eds[k];
            if(x->def_id==sd->id && x->year==upc->year){
                if(src)return 0;
                src=x;
            }
        }
        if(!src || src->state<EXP_CE_ED_COMPLETED || src->block || src->partial || !src->nfinal ||
           src->participant_kind!=EXP_PARTICIPANT_CLUB)return 0;
        winner=src->final_order[0];
        if(up_has(P,n,winner))return 0;
        for(gi=0u;gi<up->par_n;++gi){
            const ExpCeEdition *g=cur[up->par_groups[gi]];
            if(ed_has_club(g,winner)){
                if(group!=UINT32_MAX || src->key.start_day<=g->key.start_day)return 0;
                group=gi;
            }
        }
        if(group==UINT32_MAX)return 0;
        P[n]=winner;Pg[n]=group;++n;
    }else for(e=0u;e<up->par_extra;++e) {
        int best=-1;uint32_t bp=0,bf=0,bpl=1u,bclub=0u;
        int32_t bg=0;
        for(gi=0u;gi<up->par_n;++gi) {
            const uint32_t g=up->par_groups[gi];
            ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
            uint32_t nr=0u,x,club;
            if(used[gi]>=league_rank_count(cur[g]))continue;
            club=league_rank_at(cur[g],used[gi]);
            if(!ExpCeTable_Compute(r,cur[g]->key,EXP_CE_STAGE(0u,1u),&div[g]->phases[0].table,
                                   NULL,NULL,rows,EXP_CE_MAX_ENTRANTS,&nr))return 0;
            for(x=0u;x<nr && rows[x].club.stable_club!=club;++x){}
            if(x==nr || !rows[x].played)return 0;
            {   /* points per game: pts/played compared by cross multiplication */
                const uint64_t a=(uint64_t)rows[x].points*bpl,b=(uint64_t)bp*rows[x].played;
                const int32_t gd=(int32_t)rows[x].goals_for-(int32_t)rows[x].goals_against;
                int better=best<0;
                if(!better) {
                    if(a!=b)better=a>b;
                    else if(gd!=bg)better=gd>bg;
                    else if(rows[x].goals_for!=bf)better=rows[x].goals_for>bf;
                }
                if(better){best=(int)gi;bp=rows[x].points;bpl=rows[x].played;
                           bg=gd;bf=rows[x].goals_for;bclub=club;}
            }
        }
        if(best<0)return 0;
        P[n]=bclub;Pg[n]=(uint32_t)best;++n;++used[best];
    }
    *nP=n;
    {   uint32_t nrel=league_down_set(r,up,upc,up->relegated,R);
        if(nrel==UINT32_MAX || nrel!=n)return 0;
        *nR=nrel;
    }
    return n>0u && n<=15u;
}
/* Existing family rollover owns publication. These moves are temporary,
 * computed only from complete CE orders/tie results and reviewed routing.
 * Every departing group receives exactly as many clubs as it loses here. */
typedef struct CeRegionalMove {
    uint32_t club;
    uint8_t from,to,source;
} CeRegionalMove;
/* Fixed mix for the pool draw: no stored state, same result on every restore. */
static uint32_t regional_draw(uint32_t club,uint32_t year)
{uint32_t x=club*2654435761u^(year*40503u);x^=x>>15;x*=2246822519u;return x^(x>>13);}
/* Bottom exchange of a GEOGRAPHIC family with the clubs below it: every lower group sends its `relegated` clubs
 * down and takes as many from its own pool = routed clubs that are in no division of the family and are nearest to
 * that group's anchor (drawn by season). A group whose pool is too small takes the nearest free clubs left.
 * A club relegated now is still a member of the finished season, so it cannot come straight back. */
static int regional_pool(const ExpandedUniversalRegistry *r,const CeRegional *cfg,
                         const ExpCeDef *const *div,const ExpCeEdition *const *cur,uint32_t nd,
                         CeRegionalMove *moves,uint32_t n,uint32_t *nm)
{
    uint32_t i,j,k,g,pass;
    for(i=0u;i<nd;++i)if((cfg->lower&(1u<<i)) && div[i]->relegated) {
        uint32_t list[16],nd2=league_down_set(r,div[i],cur[i],div[i]->relegated,list);
        if(nd2==UINT32_MAX || nd2!=div[i]->relegated || n+2u*nd2>2u*EXP_CE_ROUTE_MOVES)return 0;
        for(j=0u;j<nd2;++j) {
            if(!ed_has_club(cur[i],list[j]))return 0;
            for(k=0u;k<n;++k)if(moves[k].club==list[j])return 0;
            moves[n++]=(CeRegionalMove){list[j],(uint8_t)i,0xFFu,EXP_CE_SRC_RELEGATED};
        }
        for(j=0u;j<nd2;++j) {
            const CeRegionRoute *best=NULL;
            uint32_t bestdraw=0u;
            int64_t bestdist=0;
            for(pass=0u;pass<2u && !best;++pass)
                for(k=0u;k<cfg->nroutes;++k) {
                    const CeRegionRoute *c=&cfg->routes[k];
                    uint32_t q,nearest=0u,draw;
                    int64_t dist=0,nd0=INT64_MAX;
                    int used=0;
                    for(q=0u;q<nd && !used;++q)used=ed_has_club(cur[q],c->club);
                    for(q=0u;q<n && !used;++q)used=moves[q].club==c->club;
                    if(used)continue;
                    for(g=0u;g<nd;++g)if(cfg->lower&(1u<<g)) {
                        const int64_t dx=(int64_t)c->x-cfg->ax[g],dy=(int64_t)c->y-cfg->ay[g],dd=dx*dx+dy*dy;
                        if(dd<nd0){nd0=dd;nearest=g;}
                        if(g==i)dist=dd;
                    }
                    draw=regional_draw(c->club,cur[i]->year);
                    if(!pass ? (nearest==i && (!best || draw<bestdraw))
                             : (!best || dist<bestdist)) {best=c;bestdraw=draw;bestdist=dist;}
                }
            if(!best)return 0;
            moves[n++]=(CeRegionalMove){best->club,(uint8_t)i,(uint8_t)i,EXP_CE_SRC_PROMOTED};
        }
    }
    *nm=n;return 1;
}
static int regional_plan(const ExpandedUniversalRegistry *r,const CeRegional *cfg,
                         const ExpCeDef *const *div,const ExpCeEdition *const *cur,
                         uint32_t nd,uint32_t seg,const uint32_t *higher_promoted,uint32_t nh,
                         CeRegionalMove *moves,uint32_t *nm)
{
    uint8_t uc[16]={0},lc[16]={0},dest[EXP_CE_ROUTE_MOVES];
    uint16_t allowed[EXP_CE_ROUTE_MOVES];
    uint32_t nu=0u,nl=0u,i,j,k;
    *nm=0u;
    if(!cfg || nd>16u || seg<2u || seg>=nd)return 0;
    /* This optional second tier must exactly cover the existing lower
     * parallel level and its remaining divisions. No overlapping graph. */
    {uint16_t upper=0u,lower=0u;
     const ExpCeDef *a=div[seg-1u];
     for(i=0u;i<a->par_n;++i)upper|=(uint16_t)(1u<<a->par_groups[i]);
     for(i=seg;i<nd;++i)if(!(upper&(1u<<i)))lower|=(uint16_t)(1u<<i);
     if(upper!=cfg->upper || lower!=cfg->lower)return 0;}
    /* Every club may move between these tiers in later editions.
     * Require coverage of the whole family, including its higher leagues. */
    for(i=0u;i<nd;++i){
        if(cur[i]->partial || cur[i]->nentrants!=div[i]->clubs ||
           league_rank_count(cur[i])!=cur[i]->nentrants)return 0;
        for(j=0u;j<cur[i]->nentrants;++j){
            ExpandedClubKey club=cur[i]->entrants[j].club;
            if(club.world!=div[i]->world || club.kind!=EXP_PARTICIPANT_CLUB ||
               !regional_route(cfg,club.stable_club))return 0;
        }
    }
    for(i=0u;i<nd;++i)if(cfg->upper&(1u<<i)){
        uint32_t list[16],n=league_down_set(r,div[i],cur[i],div[i]->relegated,list);
        if(n==UINT32_MAX || !n || n>15u || nu>EXP_CE_ROUTE_MOVES-n)return 0;
        uc[i]=(uint8_t)n;
        for(j=0u;j<n;++j){
            const CeRegionRoute *route=regional_route(cfg,list[j]);
            if(!route || up_has(higher_promoted,nh,list[j]) ||
               !ed_has_club(cur[i],list[j]))return 0;
            for(k=0u;k<nu;++k)if(moves[k].club==list[j])return 0;
            moves[nu]=(CeRegionalMove){list[j],(uint8_t)i,0u,EXP_CE_SRC_RELEGATED};
            allowed[nu++]=route->lower;
        }
    }
    for(i=0u;i<nd;++i)if(cfg->lower&(1u<<i)){
        uint32_t list[16],n=league_up_set(r,div[i],cur[i],list);
        if(n==UINT32_MAX || !n || n>15u || nl>EXP_CE_ROUTE_MOVES-n || (div[i]->relegated && !cfg->geo))return 0;
        lc[i]=(uint8_t)n;
        for(j=0u;j<n;++j){
            if(!regional_route(cfg,list[j]) || !ed_has_club(cur[i],list[j]))return 0;
            for(k=0u;k<nu+nl;++k)if(moves[k].club==list[j])return 0;
            moves[nu+nl]=(CeRegionalMove){list[j],(uint8_t)i,0u,EXP_CE_SRC_PROMOTED};
            ++nl;
        }
    }
    if(!nu || nu!=nl)return 0;
    if(cfg->geo) {                /* provisional groups by capacity; regional_regroup redraws both tiers */
        if(!regional_pool(r,cfg,div,cur,nd,moves,nu+nl,&k))return 0;
        *nm=k;
        uint8_t lleft[16],uleft[16];
        memcpy(lleft,lc,sizeof lleft);memcpy(uleft,uc,sizeof uleft);
        for(i=0u,k=0u;i<nu;++i){while(k<16u && !lleft[k])++k;if(k>=16u)return 0;moves[i].to=(uint8_t)k;--lleft[k];}
        for(i=0u,k=0u;i<nl;++i){while(k<16u && !uleft[k])++k;if(k>=16u)return 0;moves[nu+i].to=(uint8_t)k;--uleft[k];}
        return 1;
    }
    if(ExpCeRoute_Unique(allowed,nu,lc,dest)!=1)return 0;
    for(i=0u;i<nu;++i)moves[i].to=dest[i];
    for(i=0u;i<nl;++i)allowed[i]=regional_route(cfg,moves[nu+i].club)->upper;
    if(ExpCeRoute_Unique(allowed,nl,uc,dest)!=1)return 0;
    for(i=0u;i<nl;++i)moves[nu+i].to=dest[i];
    *nm=nu+nl;return 1;
}
/* Minimum total squared distance from the group anchors with every group kept at its size (Hungarian
 * algorithm, integers only). Clubs are taken in stable-id order, so the result never depends on history order. */
static int regroup_cmp(const void *a,const void *b)
{const uint32_t x=((const ExpCeEntrant *)a)->club.stable_club,y=((const ExpCeEntrant *)b)->club.stable_club;
 return x<y?-1:x>y?1:0;}
static int regional_regroup(const CeRegional *cfg,uint16_t mask,ExpCeEdition *next,
                            const ExpCeDef *const *div,uint32_t nd)
{
    ExpCeEntrant *all;
    int64_t *u,*v,*minv;
    uint32_t *p,*way,i,j,n=0u,m=0u;
    uint8_t *used,group[EXP_CE_ROUTE_MOVES];
    int ok=0;
    all=malloc(EXP_CE_ROUTE_MOVES*sizeof *all);
    u=calloc(EXP_CE_ROUTE_MOVES+1u,3u*sizeof *u);
    p=calloc(EXP_CE_ROUTE_MOVES+1u,2u*sizeof *p);
    used=malloc(EXP_CE_ROUTE_MOVES+1u);
    if(!all || !u || !p || !used)goto done;
    v=u+EXP_CE_ROUTE_MOVES+1u;minv=v+EXP_CE_ROUTE_MOVES+1u;way=p+EXP_CE_ROUTE_MOVES+1u;
    for(i=0u;i<nd;++i)if(mask&(1u<<i)) {
        if(n+next[i].nentrants>EXP_CE_ROUTE_MOVES || m+div[i]->clubs>EXP_CE_ROUTE_MOVES)goto done;
        for(j=0u;j<next[i].nentrants;++j)all[n++]=next[i].entrants[j];
        for(j=0u;j<div[i]->clubs;++j)group[m++]=(uint8_t)i;
    }
    if(!n || n!=m)goto done;
    qsort(all,n,sizeof *all,regroup_cmp);
    for(i=1u;i<=n;++i) {
        uint32_t j0=0u;
        p[0]=i;
        for(j=0u;j<=n;++j){minv[j]=INT64_MAX;used[j]=0u;}
        do {
            const uint32_t i0=p[j0];
            const CeRegionRoute *c=regional_route(cfg,all[i0-1u].club.stable_club);
            int64_t delta=INT64_MAX;
            uint32_t j1=0u;
            if(!c)goto done;
            used[j0]=1u;
            for(j=1u;j<=n;++j)if(!used[j]) {
                const int64_t dx=(int64_t)c->x-cfg->ax[group[j-1u]],dy=(int64_t)c->y-cfg->ay[group[j-1u]];
                const int64_t cur=dx*dx+dy*dy-u[i0]-v[j];
                if(cur<minv[j]){minv[j]=cur;way[j]=j0;}
                if(minv[j]<delta){delta=minv[j];j1=j;}
            }
            for(j=0u;j<=n;++j) {
                if(used[j]){u[p[j]]+=delta;v[j]-=delta;}
                else minv[j]-=delta;
            }
            j0=j1;
        } while(p[j0]);
        do {const uint32_t j1=way[j0];p[j0]=p[j1];j0=j1;} while(j0);
    }
    for(i=0u;i<nd;++i)if(mask&(1u<<i))next[i].nentrants=0u;
    for(j=1u;j<=n;++j) {          /* slots in group order: every group fills up to its own size */
        ExpCeEdition *e=&next[group[j-1u]];
        ExpCeEntrant *to=&e->entrants[e->nentrants++];
        *to=all[p[j]-1u];
        to->seed=(uint8_t)e->nentrants;
    }
    ok=1;
done:
    free(all);free(u);free(p);free(used);
    return ok;
}
/* v430 the immutable pool universe of a native family: the configured pool clubs plus every club that ever
 * played ANY division of the family, minus the members of divisions 0..excl_hi of the current season. The
 * same function feeds the rollover draw and the read-only pool projection, so they can never diverge. */
static uint32_t family_pool_free(const ExpCeDef *d,const ExpCeEdition *const *cur,uint32_t nd,
                                 uint32_t excl_hi,uint32_t *pool,uint32_t cap)
{
    uint32_t nu=0u,i,j;
    if(d->pool_n>cap)return 0u;
    for(i=0u;i<d->pool_n;++i)pool[nu++]=d->pool_clubs[i];
    for(i=0u;i<s_ce.neds;++i) {
        const ExpCeEdition *x=&s_ce.eds[i];uint32_t q,fam=0u;
        for(q=0u;q<nd;++q)
            if(x->def_id==ExpCe_LeagueCompetitionId(d->country,d->comp_id,(uint8_t)q)){fam=1u;break;}
        if(!fam)continue;
        for(j=0u;j<x->nentrants;++j)
            if(!up_has(pool,nu,x->entrants[j].club.stable_club)) {
                if(nu>=cap)return 0u;
                pool[nu++]=x->entrants[j].club.stable_club;
            }
    }
    {   uint32_t w=0u;
        for(i=0u;i<nu;++i) {
            uint32_t q,in=0u;
            for(q=0u;q<=excl_hi && q<nd;++q)if(ed_has_club(cur[q],pool[i])){in=1u;break;}
            if(!in)pool[w++]=pool[i];
        }
        nu=w;
    }
    return nu;
}
/* Reserve pool under the BOTTOM division of a promotion chain: free = the division's pool clubs and every club
 * that ever played it, minus the members of ANY division of the family; ordered by the same CE draw as
 * pool_roles. Returns the count (>= want) or 0. */
static uint32_t chain_pool(const ExpCeDef *d,const ExpCeEdition *const *cur,uint32_t nd,
                           uint32_t *pool,uint32_t cap,uint32_t want)
{
    uint32_t np=0u,i,j,k;
    uint64_t seed;
    if(d->pool_n>cap)return 0u;
    for(i=0u;i<d->pool_n;++i)pool[np++]=d->pool_clubs[i];
    for(i=0u;i<s_ce.neds;++i) {
        const ExpCeEdition *x=&s_ce.eds[i];
        if(x->def_id!=d->id)continue;
        for(j=0u;j<x->nentrants;++j)
            if(!up_has(pool,np,x->entrants[j].club.stable_club)) {
                if(np>=cap)return 0u;
                pool[np++]=x->entrants[j].club.stable_club;
            }
    }
    for(i=0u,k=0u;i<np;++i) {
        int in=0;
        for(j=0u;j<nd && !in;++j)in=ed_has_club(cur[j],pool[i]);
        if(!in)pool[k++]=pool[i];
    }
    np=k;
    if(np<want)return 0u;
    if(d->pool_first_listed && cur[d->division]->year==d->first_year)return np;   /* real order before START */
    qsort(pool,np,sizeof *pool,cmp_u32_local);
    seed=UINT64_C(0x9E3779B97F4A7C15)^((uint64_t)d->id<<20)^cur[d->division]->year;
    for(i=np;i>1u;--i) {
        uint32_t t;
        seed=seed*UINT64_C(6364136223846793005)+UINT64_C(1442695040888963407);
        j=(uint32_t)((seed>>33)%i);
        t=pool[i-1u];pool[i-1u]=pool[j];pool[j]=t;
    }
    pool_regional_order(d,pool,np);
    return np;
}
/* The full immutable universe and ALL four memberships determine the free
 * clubs. Pool draw order uses the existing season/key deterministic draw. */
static int pyramid_pools(const CePyramid *cfg,const ExpCeEdition *const *cur,
                        uint32_t *pool,uint32_t cap,uint32_t sizes[2])
{
    uint32_t i,j,n=0u,active[4u*EXP_CE_MAX_ENTRANTS],*universe;
    int ok=0;
    for(i=0u;i<4u;++i){
        if(!cur[i] || cur[i]->block || cur[i]->partial || !cur[i]->nentrants ||
           cur[i]->nentrants>EXP_CE_MAX_ENTRANTS || cur[i]->year!=cur[0]->year ||
           cur[i]->successor)return 0;
        for(j=0u;j<cur[i]->nentrants;++j)active[n++]=cur[i]->entrants[j].club.stable_club;
    }
    if(cfg->nroutes!=n+cfg->pools[0]+cfg->pools[1] || cap<cfg->nroutes-n)return 0;
    {   /* a club relegated to another area than the one that promoted, or a promoted selection, changes
         * how many clubs each area has in reserve: the sizes follow the real membership */
        sizes[0]=sizes[1]=0u;
        for(i=0u;i<cfg->nroutes;++i){
            for(j=0u;j<n && active[j]!=cfg->routes[i].club;++j){}
            if(j==n)++sizes[cfg->routes[i].home?1u:0u];
        }
    }
    universe=malloc((size_t)cfg->nroutes*sizeof *universe);if(!universe)return 0;
    for(i=0u;i<cfg->nroutes;++i)universe[i]=cfg->routes[i].club;
    ok=ExpCePool_RecoverFixedN(universe,cfg->nroutes,active,n,sizes,2u,
                             pyramid_home,(void *)cfg,pool,cap)==EXP_CE_POOL_READY;
    free(universe);if(!ok)return 0;
    n=0u;
    for(i=0u;i<2u;++i){
        for(j=1u;j<sizes[i];++j){
            uint32_t k=j,x=pool[n+j],h=regional_draw(x,cur[0]->year);
            while(k){uint32_t y=pool[n+k-1u],hy=regional_draw(y,cur[0]->year);
                if(hy<h || (hy==h && y<x))break;
                pool[n+k]=y;--k;
            }
            pool[n+k]=x;
        }
        n+=sizes[i];
    }
    return 1;
}
/* Read-only projection of the SAME pool membership used by the rollover.
 * The current season must be identified, never reuse the initial JSON list
 * as the membership of a successor. Refuse unknown/incomplete families. */
/* Read-only distinction: no configured pool vs a configured pool whose
 * current membership could not be resolved. Same graph gates as CurrentPool. */
int ExpCe_PoolConfigured(uint32_t def_id)
{
    const ExpCeDef *d=def_find(def_id);
    if(!d||d->origin!=EXP_CE_ORIGIN_LEAGUE)return 0;
    /* a native league graph with a pool of its own ("pool_direct") is read like an ordinary chain */
    if(d->native_graph && !d->pool_direct){
        const uint32_t root=ExpCe_LeagueCompetitionId(d->country,d->comp_id,0u);
        if(area_find(root))return d->division==1u;
        return pyramid_find(root)!=NULL&&d->divisions==4u&&
               d->division>=2u&&d->division<=3u;
    }
    if(d->pool_draw)return d->divisions>1u && d->division+1u==d->divisions;
    if(!d->pool_n)return 0;
    if(league_family_independent(d)||d->divisions==1u)return 1;
    return d->divisions&&d->division+1u==d->divisions;
}
int ExpCe_CurrentPool(ExpandedEditionKey key,uint32_t *out,uint32_t cap,uint32_t *used)
{
    const ExpCeDef *d=def_find(key.competition.stable_competition);
    const ExpCeEdition *ed=ExpCe_Edition(key);
    uint32_t pool[256],n=0u;
    if(!used)return 0;
    *used=0u;
    if(!d || !ed || !out || !cap || d->world!=key.competition.world ||
       d->origin!=EXP_CE_ORIGIN_LEAGUE || d->missing[0] ||
       ed->block || ed->successor || !ed->nentrants ||
       ed!=latest_edition_of(d->id))return 0;
    if(d->native_graph && !d->pool_direct && area_find(ExpCe_LeagueCompetitionId(d->country,d->comp_id,0u))){
        const CeArea *a=area_find(ExpCe_LeagueCompetitionId(d->country,d->comp_id,0u));
        const ExpCeEdition *cur[2];uint32_t i;
        if(d->division!=1u)return 0;
        for(i=0u;i<2u;++i)
            if(!(cur[i]=latest_edition_of(ExpCe_LeagueCompetitionId(d->country,d->comp_id,(uint8_t)i))) ||
               !cur[i]->nentrants)return 0;
        for(i=0u;i<a->n;++i)if(!ed_has_club(cur[0],a->club[i]) && !ed_has_club(cur[1],a->club[i])) {
            if(n>=cap)return 0;
            out[n++]=a->club[i];
        }
        *used=n;return 1;
    }
    if(d->native_graph && !d->pool_direct){
        const CePyramid *cfg=pyramid_find(ExpCe_LeagueCompetitionId(d->country,d->comp_id,0u));
        const ExpCeEdition *cur[4];uint32_t i,offset;
        if(!cfg || d->division<2u || d->division>3u || d->divisions!=4u)return 0;
        for(i=0u;i<4u;++i)cur[i]=latest_edition_of(ExpCe_LeagueCompetitionId(d->country,d->comp_id,(uint8_t)i));
        {   uint32_t sizes[2];
            if(!pyramid_pools(cfg,cur,pool,256u,sizes))return 0;
            offset=d->division==2u?0u:sizes[0];n=sizes[d->division-2u];}
        if(n>cap)return 0;
        memcpy(out,pool+offset,n*sizeof *out);*used=n;return 1;
    }
    if(d->pool_draw) {      /* v430: the same family universe the rollover draws from, read-only */
        const ExpCeEdition *cur[16];
        uint32_t i;
        if(!d->divisions || d->divisions>16u || d->division+1u!=d->divisions)return 0;
        for(i=0u;i<d->divisions;++i) {
            cur[i]=latest_edition_of(ExpCe_LeagueCompetitionId(d->country,d->comp_id,(uint8_t)i));
            if(!cur[i] || cur[i]->year!=ed->year || cur[i]->successor || cur[i]->block ||
               !cur[i]->nentrants || cur[i]->state>=EXP_CE_ED_ARCHIVED)return 0;
        }
        n=family_pool_free(d,cur,d->divisions,d->pool_draw_above,pool,256u);
        if(!n || n>cap)return 0;
        memcpy(out,pool,n*sizeof *out);*used=n;return 1;
    }
    if(!d->pool_n || ed->state>=EXP_CE_ED_ARCHIVED)return 0;
    if(league_family_independent(d) || d->divisions==1u) {
        n=pool_roles(d,ed,pool,256u);
        if(n==UINT32_MAX)return 0;
    } else {
        const ExpCeEdition *cur[16];
        if(!d->divisions || d->divisions>16u ||
           d->division>=d->divisions || !ExpCe_LeagueFamilyChainOk(d->country,d->comp_id) ||
           d->division+1u!=d->divisions)return 0;
        for(uint32_t i=0u;i<d->divisions;++i) {
            cur[i]=latest_edition_of(ExpCe_LeagueCompetitionId(d->country,d->comp_id,(uint8_t)i));
            if(!cur[i] || cur[i]->year!=ed->year || cur[i]->successor || cur[i]->block ||
               !cur[i]->nentrants || cur[i]->state>=EXP_CE_ED_ARCHIVED)return 0;
        }
        n=chain_pool(d,cur,d->divisions,pool,256u,0u);
        if(!n)return 0; /* an empty or over-capacity chain is not a certified list */
    }
    if(n>cap)return 0;
    memcpy(out,pool,n*sizeof *out);
    *used=n;return 1;
}
/* Selection kind: 1=table rank, 2=KO winner, 3=KO loser, 4=final rank, 5=bottom order (1 = worst).
 * Table picks never fall back to a merged final/title ranking. */
static int pyramid_pick(const ExpandedUniversalRegistry *r,const ExpCeHost *host,
    const ExpCeDef *d,const ExpCeEdition *e,const CePyramidPick *s,uint32_t *club)
{
    ExpandedClubKey c={0};
    if(s->kind==4u){if(!s->rank || s->rank>e->nfinal)return 0;c=(ExpandedClubKey){d->world,e->final_order[s->rank-1u],EXP_PARTICIPANT_CLUB};}
    else {
        if(s->phase>=d->nphases || phase_complete(r,d,e,s->phase)!=1)return 0;
        if(s->kind==1u){
            const ExpCePhaseDef *p=&d->phases[s->phase];ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];uint32_t n=0u;
            if(p->kind!=EXP_CE_PHASE_TABLE || !s->group || s->group>p->groups ||
               !ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(s->phase,s->group),&p->table,
                   host?host->name_cmp:NULL,host?host->user:NULL,rows,EXP_CE_MAX_ENTRANTS,&n) ||
               !s->rank || s->rank>n)return 0;
            c=rows[s->rank-1u].club;
        }else if(s->kind==5u){
            ExpandedClubKey worst[EXP_CE_MAX_ENTRANTS];uint32_t n=0u;
            if(!bottom_order(r,d,e,host,s->phase,s->group,worst,&n,NULL) || !s->rank || s->rank>n)return 0;
            c=worst[s->rank-1u];
        }else if(s->kind==2u || s->kind==3u){
            if(!ko_side(r,d,e,s->phase,s->rank,s->kind==2u,&c))return 0;
        }else return 0;
    }
    if(c.world!=d->world || c.kind!=EXP_PARTICIPANT_CLUB || !entrant_has(e->entrants,e->nentrants,c))return 0;
    *club=c.stable_club;return 1;
}
/* AFA art. 111 style boundary: clubs level on the deciding value are separated by
 * real CE matches, two clubs by one match, three or more by a single round robin
 * (points, goal difference, goals for), repeated while still level. The editions
 * are ordinary CE editions of on-demand definitions, dated December-January at the
 * end of the season, keyed by (season, slot, repetition). 1: out holds `need` clubs, worst
 * first; 0: waiting for the matches; -1: invalid. A call that creates an edition
 * returns 0 at once (the edition array may have moved). */
static int pyramid_decide(const ExpandedUniversalRegistry *r,const ExpCeHost *host,const CePyramid *cfg,
    uint16_t world,uint16_t season,uint32_t slot,const uint32_t *clubs,uint32_t n,uint32_t need,uint32_t *out)
{
    uint32_t set[EXP_CE_MAX_ENTRANTS],rep,i,got=0u;
    int32_t jan=0;
    if(n>EXP_CE_MAX_ENTRANTS || need>n || slot>255u ||
       (!cfg->table_boundary && !ExpandedWorld_DateToIndex((ExpandedWorldDate){season,12u,1u},&jan)))return -1;
    memcpy(set,clubs,(size_t)n*sizeof *set);
    for(rep=0u;rep<256u;++rep) {
        const ExpCeDef *d;
        ExpCeEdition *e;
        ExpandedEditionKey key={0};
        int32_t start=jan,expiry=jan+90;
        if(!need)return 1;
        if(need==n){for(i=0u;i<n;++i)out[got++]=set[i];return 1;}
        d=def_find(n==2u?cfg->decider_two:rep?cfg->decider_again:cfg->decider_more);
        if(!d || !d->on_demand || d->missing[0] || !d->nphases)return -1;
        if(cfg->table_boundary && (n!=2u || d->world!=world || d->nphases!=1u ||
           d->phases[0].kind!=EXP_CE_PHASE_KNOCKOUT || !d->phases[0].neutral ||
           d->phases[0].match.legs!=1u || !d->phases[0].match.needs_winner ||
           !edition_start_day(d,season,&start) || !edition_expiry_day(d,season,start,&expiry) ||
           expiry<start))return -1;
        key.competition=(ExpandedCompetitionKey){world,d->id};key.start_day=start;
        key.sequence=(uint16_t)((slot<<8)|rep);
        e=ed_find(key);
        if(!e) {
            if(cfg->table_boundary && (!r || r->scheduler.clock.day_index>start))return -1;
            if(!(e=ed_new(d,season,start)))return -1;
            e->key.sequence=key.sequence;
            for(i=0u;i<n;++i)e->entrants[i]=(ExpCeEntrant){(ExpandedClubKey){world,set[i],EXP_PARTICIPANT_CLUB},
                EXP_CE_SRC_LEAGUE_MEMBERS,0u,0u,(uint8_t)(i+1u),0u,cfg->family,0};
            e->nentrants=n;e->participant_kind=EXP_PARTICIPANT_CLUB;e->expiry_day=expiry;
            ed_log("EDITION_CREATED",e,"level on a boundary: decider");
            return 0;
        }
        if(e->block || (cfg->table_boundary && (e->year!=season || e->rules_hash!=d->rules_hash ||
           e->nentrants!=2u || !ed_has_club(e,set[0]) || !ed_has_club(e,set[1]))))return -1;
        if(e->state<EXP_CE_ED_COMPLETED)return 0;
        if(n==2u) {
            if(e->nfinal!=2u || need!=1u)return -1;
            if(cfg->table_boundary && (e->nentrants!=2u ||
               !ed_has_club(e,set[0]) || !ed_has_club(e,set[1]) ||
               e->final_order[0]==e->final_order[1] ||
               !ed_has_club(e,e->final_order[0]) || !ed_has_club(e,e->final_order[1])))return -1;
            out[got++]=e->final_order[1];return 1;
        } else {
            ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
            uint32_t nr=0u,lo,hi,cut;
            if(!ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(0u,1u),&d->phases[0].table,
                   host?host->name_cmp:NULL,host?host->user:NULL,rows,EXP_CE_MAX_ENTRANTS,&nr) || nr!=n)return -1;
            /* rows are best first: the `need` last ones are the losers */
            cut=n-need;
#define DECIDER_LEVEL(a,b) (rows[a].points==rows[b].points && rows[a].goals_for==rows[b].goals_for && \
                            rows[a].goals_against+rows[b].goals_for==rows[b].goals_against+rows[a].goals_for)
            /* 22/12/2026 (AFA art. 111, user check): a single round robin decides; when the clubs are still level after it,
             * the group table's own remaining criteria (head to head, then name: never a lot) give the order and the
             * decider is NOT repeated (a repeat found no room in the window and stopped the whole Argentine pyramid) */
            if(1 || !DECIDER_LEVEL(cut-1u,cut)) {
                for(i=n;i>cut;--i)out[got++]=rows[i-1u].club.stable_club;
                return 1;
            }
            for(lo=cut-1u;lo && DECIDER_LEVEL(lo-1u,cut);--lo){}
            for(hi=cut+1u;hi<n && DECIDER_LEVEL(hi,cut);++hi){}
#undef DECIDER_LEVEL
            for(i=n;i>hi;--i){out[got++]=rows[i-1u].club.stable_club;--need;}
            for(i=lo;i<hi;++i)set[i-lo]=rows[i].club.stable_club;
            n=hi-lo;
        }
    }
    return -1;
}
/* club/val are ordered worst first; out receives the k worst clubs, worst first */
static int pyramid_boundary(const ExpandedUniversalRegistry *r,const ExpCeHost *host,const CePyramid *cfg,
    uint16_t world,uint16_t season,uint32_t slot,const uint32_t *club,const int64_t *val,uint32_t n,
    uint32_t k,uint32_t *out)
{
    uint32_t lo,hi;
    if(!k || k>n)return -1;
    if(k==n || val[k]!=val[k-1u]){memcpy(out,club,(size_t)k*sizeof *out);return 1;}
    for(lo=k-1u;lo && val[lo-1u]==val[k-1u];--lo){}
    for(hi=k+1u;hi<n && val[hi]==val[k-1u];++hi){}
    memcpy(out,club,(size_t)lo*sizeof *out);
    return pyramid_decide(r,host,cfg,world,season,slot,club+lo,hi-lo,k-lo,out+lo);
}
/* Table criteria already resolved every inequality; only a terminal LOT
 * class crossing the actual selection boundary is decisive. More than two
 * retain the explicitly configured LOT order; exactly two play one neutral
 * OG fixture. For promotion take its winner, for relegation its loser. */
static int pyramid_table_boundary(const ExpandedUniversalRegistry *r,const ExpCeHost *host,
    const CePyramid *cfg,uint16_t world,uint16_t season,uint32_t slot,int up,
    const uint32_t *club,const int64_t *val,uint32_t n,uint32_t k,uint32_t *out)
{
    uint32_t lo,hi,loser=0u;
    int state;
    if(!k || k>n)return -1;
    if(k==n || val[k]!=val[k-1u]){memcpy(out,club,(size_t)k*sizeof *out);return 1;}
    for(lo=k-1u;lo && val[lo-1u]==val[k-1u];--lo){}
    for(hi=k+1u;hi<n && val[hi]==val[k-1u];++hi){}
    if(hi-lo>2u){memcpy(out,club,(size_t)k*sizeof *out);return 1;}
    if(hi-lo!=2u || k-lo!=1u)return -1;
    state=pyramid_decide(r,host,cfg,world,season,slot,club+lo,2u,1u,&loser);
    if(state!=1)return state;
    if(loser!=club[lo] && loser!=club[lo+1u])return -1;
    memcpy(out,club,(size_t)lo*sizeof *out);
    out[lo]=up?(loser==club[lo]?club[lo+1u]:club[lo]):loser;
    return 1;
}
/* the movement of one list of picks (division i) with real deciders on level boundaries */
static int pyramid_picks_decided(const ExpandedUniversalRegistry *r,const ExpCeHost *host,const CePyramid *cfg,
    const ExpCeDef *d,const ExpCeEdition *e,uint32_t division,int up,const CePyramidPick *picks,uint32_t np,
    uint32_t *out)
{
    const uint16_t world=d->world,season=e->year;
    uint32_t i,j;
    int pending=0;
    for(i=0u;i<np;++i) {
        const CePyramidPick *s=&picks[i];
        uint32_t club[EXP_CE_MAX_ENTRANTS],got[EXP_CE_MAX_ENTRANTS],n=0u,k=0u,pos;
        int64_t val[EXP_CE_MAX_ENTRANTS];
        int state;
        if(s->kind!=1u && s->kind!=5u && s->kind!=6u) {
            if(!pyramid_pick(r,host,d,e,s,&out[i]))return -1;
            continue;
        }
        if(s->kind==6u) {     /* relegation by average: worst first, a level boundary is played off */
            ExpCeAnnualTotal total[EXP_CE_MAX_ENTRANTS];
            uint32_t classes[EXP_CE_MAX_ENTRANTS];
            state=ExpCe_AnnualAverageOrder(e->key,cfg->seed,cfg->nseed,total,classes,EXP_CE_MAX_ENTRANTS,&n);
            if(state!=EXP_CE_POOL_READY)return state==EXP_CE_POOL_WAIT?0:-1;
            if(up || !s->rank || s->rank>n)return -1;
            {   /* a club that goes up is not relegated: the next worst average takes its place */
                uint32_t prom[EXP_CE_MAX_ENTRANTS],m=0u,q;
                state=pyramid_picks_decided(r,host,cfg,d,e,division,1,cfg->up[division],cfg->nu[division],prom);
                if(state<0)return state;
                if(!state){pending=1;continue;}
                for(j=0u;j<n;++j){
                    const uint32_t x=n-1u-j;
                    for(q=0u;q<cfg->nu[division] && prom[q]!=total[x].club;++q){}
                    if(q<cfg->nu[division])continue;
                    club[m]=total[x].club;val[m]=-(int64_t)classes[x];++m;
                }
                n=m;
                if(s->rank>n)return -1;
            }
            pos=s->rank;
            for(j=0u;j<np;++j)if(picks[j].kind==6u && picks[j].rank<=n && picks[j].rank>k)k=picks[j].rank;
            state=pyramid_boundary(r,host,cfg,world,season,division*32u+24u,club,val,n,k,got);
            if(state<0)return state;
            if(!state){pending=1;continue;}
            out[i]=got[pos-1u];
            continue;
        }
        if(s->phase>=d->nphases || phase_complete(r,d,e,s->phase)!=1)return -1;
        if(s->kind==5u) {
            ExpandedClubKey worst[EXP_CE_MAX_ENTRANTS];
            if(!bottom_order(r,d,e,host,s->phase,s->group,worst,&n,val))return -1;
            for(j=0u;j<n;++j)club[j]=worst[j].stable_club;
        } else {
            const ExpCePhaseDef *ph=&d->phases[s->phase];
            ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
            uint32_t classes[EXP_CE_MAX_ENTRANTS];
            if(ph->kind!=EXP_CE_PHASE_TABLE || !s->group || s->group>ph->groups)return -1;
            if(cfg->table_boundary || cfg->table_order){
                if(!ExpCeTable_ComputeBoundary(r,e->key,EXP_CE_STAGE(s->phase,s->group),&ph->table,
                   host?host->name_cmp:NULL,host?host->user:NULL,rows,EXP_CE_MAX_ENTRANTS,&n,classes))return -1;
            }else if(!ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(s->phase,s->group),&ph->table,
                   host?host->name_cmp:NULL,host?host->user:NULL,rows,EXP_CE_MAX_ENTRANTS,&n))return -1;
            for(j=0u;j<n;++j) {   /* promotion reads from the top, relegation from the bottom */
                const uint32_t index=up?j:n-1u-j;
                const ExpCeTableRow *x=&rows[index];
                club[j]=x->club.stable_club;
                val[j]=(cfg->table_boundary || cfg->table_order)?(up?(int64_t)classes[index]:-(int64_t)classes[index]):
                       up?-(int64_t)x->points:(int64_t)x->points;
            }
        }
        if(!s->rank || s->rank>n)return -1;
        pos=(s->kind==5u || up)?s->rank:n+1u-s->rank;
        for(j=0u;j<np;++j) {
            const CePyramidPick *o=&picks[j];
            uint32_t q;
            if(o->kind!=s->kind || o->phase!=s->phase || o->group!=s->group || !o->rank || o->rank>n)continue;
            q=(o->kind==5u || up)?o->rank:n+1u-o->rank;
            if(q>k)k=q;
        }
        if(cfg->table_boundary || (cfg->table_order && s->kind==1u)){
            if(s->kind!=1u)return -1;
            state=pyramid_table_boundary(r,host,cfg,world,season,
                division*32u+(up?16u:2u)+s->group,up,club,val,n,k,got);
        }else state=pyramid_boundary(r,host,cfg,world,season,
            division*32u+(up?16u:2u)+(s->kind==5u?8u:0u)+s->group,club,val,n,k,got);
        if(state<0)return state;
        if(!state){pending=1;continue;}   /* the other boundaries are decided at the same time */
        out[i]=got[pos-1u];
    }
    return pending?0:1;
}
/* annual average, then annual points among the others, each with its own decider */
static int pyramid_annual_decided(const ExpandedUniversalRegistry *r,const ExpCeHost *host,const CePyramid *cfg,
    uint16_t world,const ExpCeEdition *annual,uint32_t out[2])
{
    ExpCePoolAverageRow rows[EXP_CE_MAX_ENTRANTS];
    uint32_t club[EXP_CE_MAX_ENTRANTS],n=0u,m,pass,i,j;
    int64_t val[EXP_CE_MAX_ENTRANTS];
    const uint16_t season=annual->year;
    int state=annual_average_rows(annual->key,cfg->seed,cfg->nseed,rows,&n);
    if(state!=EXP_CE_POOL_READY)return state==EXP_CE_POOL_WAIT?0:-1;
    for(pass=0u;pass<2u;++pass) {
        if(!pass){
            uint32_t order[EXP_CE_MAX_ENTRANTS];
            if(ExpCePool_AverageOrder(rows,n,order,val)!=EXP_CE_POOL_READY)return -1;
            m=n;for(i=0u;i<n;++i)club[i]=rows[order[i]].club;
        }else for(i=0u,m=0u;i<n;++i) {
            const int64_t v=(int64_t)rows[i].annual_points;
            const uint32_t c=rows[i].club;
            if(c==out[0])continue;
            for(j=m;j && val[j-1u]>v;--j){val[j]=val[j-1u];club[j]=club[j-1u];}
            val[j]=v;club[j]=c;++m;
        }
        state=pyramid_boundary(r,host,cfg,world,season,pass,club,val,m,1u,&out[pass]);
        if(state!=1)return state;
    }
    return 1;
}
static int pyramid_berth_champion(const CePyramid *cfg,uint16_t world,uint16_t season,uint32_t *club);
static int pyramid_berth_playoff(const ExpandedUniversalRegistry *r,const ExpCeHost *host,const CePyramid *cfg,
    uint16_t world,uint16_t season,uint32_t a,uint32_t b,uint32_t *loser);
/* Every decider of the family is requested together, as soon as the four sporting
 * editions are closed (also before their expiry date). Works on copies: creating a
 * decider edition may move the edition array. 1: all boundaries are settled. */
static int pyramid_prepare(const ExpandedUniversalRegistry *r,const ExpCeHost *host,
    const ExpCeDef *d0,const CePyramid *cfg)
{
    const ExpCeDef *div[4];
    ExpCeEdition *snap=(ExpCeEdition *)calloc(5u,sizeof *snap);
    uint32_t out[EXP_CE_MAX_ENTRANTS],i;
    int result=0,pending=0,state;
    if(!snap)return -1;
    for(i=0u;i<4u;++i){
        const ExpCeEdition *c;
        div[i]=def_find(ExpCe_LeagueCompetitionId(d0->country,d0->comp_id,(uint8_t)i));
        c=div[i]?latest_edition_of(div[i]->id):NULL;
        if(!c || c->successor || c->block || c->partial || c->state<EXP_CE_ED_COMPLETED ||
           (i && c->year!=snap[0].year))goto done;
        snap[i]=*c;
    }
    if(cfg->annual){
        const ExpCeEdition *a=NULL;
        if(exact_season_members(cfg->annual,&snap[0],&a)!=1 || a->state<EXP_CE_ED_COMPLETED)goto done;
        snap[4]=*a;
    }
    for(i=0u;i<4u;++i){
        state=pyramid_picks_decided(r,host,cfg,div[i],&snap[i],i,1,cfg->up[i],cfg->nu[i],out);
        if(state<0){result=-1;goto done;}
        if(!state)pending=1;
        state=(!i && cfg->annual)?pyramid_annual_decided(r,host,cfg,div[i]->world,&snap[4],out):
            pyramid_picks_decided(r,host,cfg,div[i],&snap[i],i,0,cfg->down[i],cfg->nd[i],out);
        if(state<0){result=-1;goto done;}
        if(!state)pending=1;
    }
    if(!pending && cfg->berth_cup){
        uint32_t picks[2][EXP_CE_MAX_ENTRANTS],champion=0u,loser=0u;
        const uint32_t a=cfg->berth_pick[0][0],b=cfg->berth_pick[1][0];
        state=pyramid_berth_champion(cfg,d0->world,snap[0].year,&champion);
        if(state<0){result=-1;goto done;}
        if(!state)pending=1;
        if(state==1 &&
           pyramid_picks_decided(r,host,cfg,div[a],&snap[a],a,1,cfg->up[a],cfg->nu[a],picks[0])==1 &&
           pyramid_picks_decided(r,host,cfg,div[b],&snap[b],b,1,cfg->up[b],cfg->nu[b],picks[1])==1){
            state=pyramid_berth_playoff(r,host,cfg,d0->world,snap[0].year,picks[0][cfg->berth_pick[0][1]],
                                        picks[1][cfg->berth_pick[1][1]],&loser);
            if(state<0){result=-1;goto done;}
            if(!state)pending=1;
        }
    }
    result=pending?0:1;
done:
    free(snap);
    return result;
}
/* All four next memberships are staged, using only existing CE ranking/tie
 * witnesses and immutable routes. The sole publication is the existing CE
 * edition array. No movement is inferred from league name or geography. */
/* Fixed first-phase groups across a rank exchange: a club that stays keeps its group, a new club takes a place
 * left free (lowest group first, new clubs in key order). Deterministic, so a reload gives the same groups. */
static void keep_listed_groups(const ExpCeEdition *old,ExpCeEdition *next)
{
    uint32_t size[EXP_CE_MAX_GROUPS+1u]={0},used[EXP_CE_MAX_GROUPS+1u]={0},i,j,g;
    for(i=0u;i<old->nentrants;++i)if(old->entrants[i].group<=EXP_CE_MAX_GROUPS)++size[old->entrants[i].group];
    for(j=0u;j<next->nentrants;++j) {
        next->entrants[j].group=0u;
        for(i=0u;i<old->nentrants;++i)
            if(ExpandedClubKey_Equal(old->entrants[i].club,next->entrants[j].club)) {
                g=old->entrants[i].group;
                if(g && g<=EXP_CE_MAX_GROUPS){next->entrants[j].group=(uint8_t)g;++used[g];}
                break;
            }
    }
    for(g=1u;g<=EXP_CE_MAX_GROUPS;++g)while(used[g]<size[g]) {
        uint32_t best=UINT32_MAX;
        for(j=0u;j<next->nentrants;++j)
            if(!next->entrants[j].group && (best==UINT32_MAX ||
               next->entrants[j].club.stable_club<next->entrants[best].club.stable_club))best=j;
        if(best==UINT32_MAX)return;
        next->entrants[best].group=(uint8_t)g;++used[g];
    }
}
/* Bottom division of a family with "refill" places (a national division that is entered again every
 * season through other competitions): the clubs relegated into it come in; then each listed competition
 * of the season just played gives its places to its best clubs that are in no division above; the places
 * left go to the best clubs of the previous table that were not promoted. Without a played edition of a
 * source its places stay with the previous clubs. Returns the number of entrants. */
static uint32_t league_refill(const ExpCeDef *d,const ExpCeEdition *cur,const ExpCeEdition *next,
                              uint32_t nabove,ExpCeEdition *n,uint32_t k)
{
    ExpCeEntrant before[EXP_CE_MAX_ENTRANTS];
    uint32_t i,j,q,s,m=0u,given=0u,kept=0u;
    if(k>EXP_CE_MAX_ENTRANTS)return k;
    memcpy(before,n->entrants,(size_t)k*sizeof *before);
    for(j=0u;j<k;++j)if(before[j].source!=EXP_CE_SRC_RETAINED)n->entrants[m++]=before[j];
    for(s=0u;s<d->nrefill;++s) {
        const ExpCeEdition *src=NULL;
        uint32_t taken=0u,places=d->refill_places[s];
        if(s_nraw && d->country==s_pubrank.country && d->comp_id==s_rank_comp) {
            const CeStateComp *sc=state_comp(d->refill_competition[s]);
            if(sc && !sc->cup)places=state_places_left(n->year,sc->uf,1,n->entrants,m);
        }
        for(q=0u;q<s_ce.neds;++q) {
            const ExpCeEdition *o=&s_ce.eds[q];
            if(o->def_id==d->refill_competition[s] && o->year==cur->year &&
               o->state>=EXP_CE_ED_COMPLETED && o->nfinal)src=o;
        }
        if(!src && cur->year==d->first_year) {
            /* results from before the career started: the real clubs of that season */
            for(j=0u;j<d->refill_nfirst[s] && taken<places && m<d->clubs;++j) {
                const ExpandedClubKey c={cur->key.competition.world,d->refill_first[s][j],EXP_PARTICIPANT_CLUB};
                int in=entrant_has(n->entrants,m,c);
                for(i=0u;i<nabove && !in;++i)in=entrant_has(next[i].entrants,next[i].nentrants,c);
                if(in)continue;
                n->entrants[m]=(ExpCeEntrant){c,EXP_CE_SRC_LEAGUE_RANK,(uint8_t)(j+1u),0u,0u,0u,
                                              d->refill_competition[s],cur->key.start_day};
                fprintf(stderr,"[ce-engine] DIVISION_REFILL_REAL source=%lu club=%lu:%lu\n",
                        (unsigned long)d->refill_competition[s],(unsigned long)(c.stable_club>>16),
                        (unsigned long)(c.stable_club&0xffffu));
                ++m;++taken;++given;
            }
        }
        if(!src)continue;
        for(j=0u;j<league_rank_count(src) && taken<places && m<d->clubs;++j) {
            const ExpandedClubKey c={cur->key.competition.world,league_rank_at(src,j),EXP_PARTICIPANT_CLUB};
            int in=entrant_has(n->entrants,m,c);
            for(i=0u;i<nabove && !in;++i)in=entrant_has(next[i].entrants,next[i].nentrants,c);
            if(in)continue;
            n->entrants[m]=(ExpCeEntrant){c,EXP_CE_SRC_LEAGUE_RANK,(uint8_t)(j+1u),0u,0u,0u,
                                          src->def_id,src->key.start_day};
            ++m;++taken;++given;
        }
    }
    for(j=0u;j<k && m<d->clubs;++j) {
        if(before[j].source!=EXP_CE_SRC_RETAINED || entrant_has(n->entrants,m,before[j].club))continue;
        n->entrants[m++]=before[j];++kept;
    }
    for(j=0u;j<m;++j)n->entrants[j].seed=(uint8_t)(j+1u);
    fprintf(stderr,"[ce-engine] DIVISION_REFILL competition=%lu year=%u qualified=%u kept=%u total=%u\n",
            (unsigned long)d->id,(unsigned)n->year,(unsigned)given,(unsigned)kept,(unsigned)m);
    return m;
}
/* The second regional division is rebuilt every season: the clubs coming down from the second level keep
 * their place, the others are drawn from the whole region (who has just left it included). */
static int pyramid_draw(const CePyramid *cfg,const ExpCeEdition *cur,const ExpCeDef *const *div,
    uint32_t members[4][EXP_CE_MAX_ENTRANTS],uint32_t result[4][EXP_CE_MAX_ENTRANTS])
{
    uint32_t drawn[EXP_CE_MAX_ENTRANTS],n=0u,i,j;
    const uint32_t want=div[3]->clubs;
    const uint64_t seed=draw_seed(cur,99u);
    for(j=0u;j<want;++j)if(ExpCePool_Has(members[1],div[1]->clubs,result[3][j]))drawn[n++]=result[3][j];
    while(n<want){
        uint32_t best=0u;uint64_t low=UINT64_MAX;
        for(i=0u;i<cfg->nroutes;++i){
            const uint32_t c=cfg->routes[i].club;
            uint64_t s;
            if(cfg->routes[i].home!=1u || ExpCePool_Has(drawn,n,c) || ExpCePool_Has(cfg->select,cfg->nselect,c) ||
               ExpCePool_Has(result[0],div[0]->clubs,c) || ExpCePool_Has(result[1],div[1]->clubs,c) ||
               ExpCePool_Has(result[2],div[2]->clubs,c))continue;
            s=(seed^((uint64_t)c*UINT64_C(0x9E3779B97F4A7C15)))*UINT64_C(0xBF58476D1CE4E5B9);
            s^=s>>31;
            if(!best || s<low){best=c;low=s;}
        }
        if(!best)return 0;
        drawn[n++]=best;
    }
    memcpy(result[3],drawn,(size_t)want*sizeof *drawn);
    return 1;
}
/* Is `season` one with a selection berth, and who holds it? 1: yes (champion set), 0: the cup of
 * the year before is not over yet, 2: no berth this season, -1: invalid. */
static int pyramid_berth_champion(const CePyramid *cfg,uint16_t world,uint16_t season,uint32_t *club)
{
    uint32_t i;
    const ExpCeEdition *cup=NULL;
    if(!cfg->berth_cup || season<cfg->berth_year || (season-cfg->berth_year)%cfg->berth_every)return 2;
    for(i=0u;i<s_ce.neds;++i)
        if(s_ce.eds[i].def_id==cfg->berth_cup && (uint32_t)s_ce.eds[i].year+1u==season &&
           s_ce.eds[i].key.competition.world==world)cup=&s_ce.eds[i];
    if(!cup)return 2;
    if(cup->block || cup->partial)return -1;
    if(cup->state<EXP_CE_ED_COMPLETED || !cup->nfinal)return 0;
    *club=cup->final_order[0];
    return 1;
}
/* The tie between the two promotion picks: 1 with *loser set, 0 waiting, -1 invalid. */
static int pyramid_berth_playoff(const ExpandedUniversalRegistry *r,const ExpCeHost *host,const CePyramid *cfg,
    uint16_t world,uint16_t season,uint32_t a,uint32_t b,uint32_t *loser)
{
    CePyramid tie=*cfg;
    const uint32_t two[2]={a,b};
    tie.decider_two=cfg->berth_playoff;tie.table_boundary=0u;
    return pyramid_decide(r,host,&tie,world,season,250u,two,2u,1u,loser);
}
static int pyramid_berth(const ExpandedUniversalRegistry *r,const ExpCeHost *host,const CePyramid *cfg,
    uint16_t world,uint16_t season,const ExpCeDef *const *div,uint32_t members[4][EXP_CE_MAX_ENTRANTS],
    uint32_t up[4][EXP_CE_MAX_ENTRANTS],uint32_t result[4][EXP_CE_MAX_ENTRANTS])
{
    uint32_t champion=0u,loser=0u,i,j,from,home=0u,at;
    const uint32_t a=up[cfg->berth_pick[0][0]][cfg->berth_pick[0][1]];
    const uint32_t b=up[cfg->berth_pick[1][0]][cfg->berth_pick[1][1]];
    int state=pyramid_berth_champion(cfg,world,season,&champion);
    if(state==2)return 1;
    if(state!=1)return state;
    for(i=0u;i<4u;++i)if(ExpCePool_Has(result[i],div[i]->clubs,champion))return 1;   /* already playing */
    state=pyramid_berth_playoff(r,host,cfg,world,season,a,b,&loser);
    if(state!=1)return state;
    if(loser!=a && loser!=b)return -1;
    for(at=0u;at<div[1]->clubs && result[1][at]!=loser;++at){}
    if(at==div[1]->clubs)return -1;
    from=cfg->berth_pick[loser==a?0:1][0];
    result[1][at]=champion;
    /* the loser stays where it was: it takes the place of a club that had just come out of the reserve */
    for(j=0u;j<div[from]->clubs;++j) {
        const uint32_t c=result[from][j];
        if(c==loser || ExpCePool_Has(members[1],div[1]->clubs,c))continue;
        if(from==2u){if(ExpCePool_Has(members[2],div[2]->clubs,c))continue;}
        else if(!pyramid_home((void *)cfg,c,&home) || home!=1u)continue;
        result[from][j]=loser;
        fprintf(stderr,"[ce-engine] SELECTION_BERTH season=%u champion=%lu playoff-loser=%lu back-to-division=%lu\n",
                (unsigned)season,(unsigned long)champion,(unsigned long)loser,(unsigned long)from);
        return 1;
    }
    return -1;
}
static int pyramid_rollover(ExpandedUniversalRegistry *r,const ExpCeHost *host,
    const ExpCeDef *d0,const CePyramid *cfg)
{
    const ExpCeDef *div[4];const ExpCeEdition *cur[4];ExpCeEdition *next=NULL;
    uint32_t old[4],members[4][EXP_CE_MAX_ENTRANTS],up[4][EXP_CE_MAX_ENTRANTS],down[4][EXP_CE_MAX_ENTRANTS];
    uint32_t order[2][EXP_CE_MAX_ENTRANTS],result[4][EXP_CE_MAX_ENTRANTS];
    uint32_t pool[256],npool[256],i,j,k,nmoves=0u,nreserve=0u,sizes[2];
    ExpCePoolSwap swaps[EXP_CE_MAX_ENTRANTS];ExpCePoolRegionalMove moves[EXP_CE_MAX_ENTRANTS];
    ExpCePoolRegionalReserve reserves[EXP_CE_MAX_ENTRANTS];ExpCePoolRegion regions[2];
    const uint8_t eligible[2]={1u,1u};
    if(!cfg || d0->divisions!=4u || !host || !host->club_ok)return 0;
    if(cfg->decider_two){
        const int ready=pyramid_prepare(r,host,d0,cfg);
        if(ready!=1)return ready;
    }
    for(i=0u;i<4u;++i){
        div[i]=def_find(ExpCe_LeagueCompetitionId(d0->country,d0->comp_id,(uint8_t)i));
        cur[i]=div[i]?latest_edition_of(div[i]->id):NULL;
        if(!cur[i] || cur[i]->successor || cur[i]->block || cur[i]->partial ||
           cur[i]->state<EXP_CE_ED_COMPLETED || cur[i]->year==UINT16_MAX ||
           r->scheduler.clock.day_index<cur[i]->expiry_day || (i && cur[i]->year!=cur[0]->year) ||
           cur[i]->nentrants!=div[i]->clubs || cur[i]->nfinal!=div[i]->clubs)return 0;
        old[i]=(uint32_t)(cur[i]-s_ce.eds);
        for(j=0u;j<cur[i]->nentrants;++j)members[i][j]=cur[i]->entrants[j].club.stable_club;
        if(cfg->decider_two){
            const int state=pyramid_picks_decided(r,host,cfg,div[i],cur[i],i,1,cfg->up[i],cfg->nu[i],up[i]);
            if(state!=1)return state<0?-1:0;
        }
        for(j=0u;j<cfg->nu[i];++j){
            if((!cfg->decider_two && !pyramid_pick(r,host,div[i],cur[i],&cfg->up[i][j],&up[i][j])) ||
               ExpCePool_Has(up[i],j,up[i][j]))return 0;
        }
        if(!i && cfg->annual){
            const ExpCeEdition *a=NULL;
            if(exact_season_members(cfg->annual,cur[i],&a)!=1 || a->state!=EXP_CE_ED_ARCHIVED ||
               a->nentrants!=cur[i]->nentrants)return 0;
            for(j=0u;j<a->nentrants;++j)if(!ed_has_club(cur[i],a->entrants[j].club.stable_club))return 0;
            if(cfg->decider_two){
                const int state=pyramid_annual_decided(r,host,cfg,div[i]->world,a,down[i]);
                if(state!=1)return state<0?-1:0;
            }else if(ExpCe_AnnualAverageDrops(a->key,cfg->seed,cfg->nseed,0u,0u,down[i])!=EXP_CE_POOL_READY)return 0;
        }else{
            if(cfg->decider_two){
                const int state=pyramid_picks_decided(r,host,cfg,div[i],cur[i],i,0,cfg->down[i],cfg->nd[i],down[i]);
                if(state!=1)return state<0?-1:0;
            }
            for(j=0u;j<cfg->nd[i];++j){
                if((!cfg->decider_two && !pyramid_pick(r,host,div[i],cur[i],&cfg->down[i][j],&down[i][j])) ||
                   ExpCePool_Has(down[i],j,down[i][j]) || ExpCePool_Has(up[i],cfg->nu[i],down[i][j]))return 0;
            }
        }
    }
    if(!pyramid_pools(cfg,cur,pool,256u,sizes))return 0;
    for(i=0u;i<cfg->nroutes;++i)if(!host->club_ok(host->user,(ExpandedClubKey){d0->world,cfg->routes[i].club,EXP_PARTICIPANT_CLUB}))return 0;
    for(i=0u;i<cfg->nu[1];++i)swaps[i]=(ExpCePoolSwap){.relegated=down[0][i],.promoted=up[1][i]};
    for(i=2u;i<4u;++i){
        uint32_t n=0u,reg=i-2u,offset=reg?sizes[0]:0u;
        /* The helper only reads the relegation tail. The prefix is not a
         * sporting rank: explicitly selected worst-first clubs occupy tail. */
        for(j=0u;j<div[i]->clubs;++j)if(!ExpCePool_Has(down[i],cfg->nd[i],members[i][j]))order[reg][n++]=members[i][j];
        for(j=cfg->nd[i];j>0u;--j)order[reg][n++]=down[i][j-1u];
        if(n!=div[i]->clubs)return 0;
        regions[reg]=(ExpCePoolRegion){members[i],order[reg],pool+offset,n,sizes[reg],cfg->direct[reg],0u,0u,1,result[i],npool+offset,sizes[reg],0u};
        for(j=0u;j<cfg->nu[i];++j){
            uint32_t to;
            if(!pyramid_home((void *)cfg,down[1][nmoves],&to))return 0;
            moves[nmoves]=(ExpCePoolRegionalMove){up[i][j],down[1][nmoves],reg,to};++nmoves;
        }
    }
    /* fixed relegations: exactly that many go down; places still empty after the arrivals from above
     * are filled by further promotions from the area reserve (the route resolver borrows them) */
    for(i=0u;i<2u;++i)if(cfg->fixed_rel&(1u<<i))regions[i].direct=cfg->nd[i+2u];
    {ExpCePoolRegionalMove resolved[EXP_CE_MAX_ENTRANTS];uint32_t after[2]={sizes[0],sizes[1]};
    if(ExpCePool_ResolveRoutes(moves,nmoves,regions,2u,eligible,eligible,resolved,reserves,
                EXP_CE_MAX_ENTRANTS,&nreserve)!=EXP_CE_POOL_READY)return 0;
    {   /* a club that moves to another area changes the area sizes of the reserve: the only split that
         * matches the real home areas of the free clubs is accepted by the transaction */
        const uint32_t total=sizes[0]+sizes[1];
        int state=EXP_CE_POOL_INVALID;
        for(k=0u;k<=total && state!=EXP_CE_POOL_READY;++k){
            const uint32_t first=(sizes[0]+k)%(total+1u);      /* unchanged sizes are tried first */
            after[0]=first;after[1]=total-first;
            for(i=0u;i<2u;++i){regions[i].next_pool=npool+(i?after[0]:0u);regions[i].pool_cap=after[i];}
            state=ExpCePool_PyramidFixedN(members[0],div[0]->clubs,members[1],div[1]->clubs,1,1,
                swaps,cfg->nu[1],resolved,nmoves,reserves,nreserve,regions,2u,NULL,after,
                pyramid_home,(void *)cfg,result[0],result[1]);
        }
        if(state!=EXP_CE_POOL_READY)return 0;
    }}
    if(cfg->annual_draw && !pyramid_draw(cfg,cur[3],div,members,result))return 0;
    if(cfg->berth_cup){
        const int state=pyramid_berth(r,host,cfg,d0->world,cur[0]->year,div,members,up,result);
        if(state!=1)return state<0?-1:0;
    }
    next=calloc(4u,sizeof *next);if(!next)return -1;
    for(i=0u;i<4u;++i){
        ExpCeEdition *n=&next[i];uint32_t used[EXP_CE_MAX_GROUPS]={0},target[EXP_CE_MAX_GROUPS]={0};
        n->year=(uint16_t)(cur[i]->year+1u);n->key.competition=(ExpandedCompetitionKey){d0->world,div[i]->id};
        if(!edition_start_day(div[i],n->year,&n->key.start_day) || ed_find(n->key) ||
           n->key.start_day<=r->scheduler.clock.day_index ||
           !edition_expiry_day(div[i],n->year,n->key.start_day,&n->expiry_day))goto fail;
        n->def_id=div[i]->id;n->rules_hash=div[i]->rules_hash;n->participant_kind=EXP_PARTICIPANT_CLUB;
        n->nentrants=div[i]->clubs;n->state=EXP_CE_ED_PARTICIPANTS;
        for(j=0u;j<n->nentrants;++j){
            uint32_t from=4u,rank=0u,group=0u;uint32_t id=result[i][j];
            for(k=0u;k<4u;++k){uint32_t q;for(q=0u;q<cur[k]->nentrants;++q)if(members[k][q]==id){from=k;rank=q;break;}if(from!=4u)break;}
            if(from==i && cfg->keep_groups[i])group=cur[i]->entrants[rank].group;
            n->entrants[j]=(ExpCeEntrant){(ExpandedClubKey){d0->world,id,EXP_PARTICIPANT_CLUB},
                from==i?EXP_CE_SRC_RETAINED:from<i?EXP_CE_SRC_RELEGATED:EXP_CE_SRC_PROMOTED,
                0u,(uint8_t)group,(uint8_t)(j+1u),0u,from<4u?div[from]->id:div[i]->id,
                from<4u?cur[from]->key.start_day:cur[i]->key.start_day};
            if(cfg->keep_groups[i]){
                uint32_t g=cur[i]->entrants[j].group;if(!g || g>div[i]->phases[0].groups)goto fail;
                ++target[g-1u];if(group)++used[group-1u];
            }
        }
        if(cfg->keep_groups[i])for(j=0u;j<n->nentrants;++j)if(!n->entrants[j].group){
            for(k=0u;k<div[i]->phases[0].groups && used[k]>=target[k];++k){}
            if(k==div[i]->phases[0].groups)goto fail;
            n->entrants[j].group=(uint8_t)(k+1u);++used[k];
        }
    }
    if(s_ce.neds>UINT32_MAX-4u || !ce_grow((void **)&s_ce.eds,&s_ce.ceds,s_ce.neds+4u,sizeof *s_ce.eds))goto fail;
    k=s_ce.neds;memcpy(s_ce.eds+k,next,4u*sizeof *next);s_ce.neds+=4u;free(next);
    for(i=0u;i<4u;++i)s_ce.eds[old[i]].successor=1u;
    for(i=0u;i<4u;++i)ed_log("EDITION_PARTICIPANTS",&s_ce.eds[k+i],"validated atomic native pyramid rollover");
    return 1;
fail:
    free(next);return -1;
}
/* A native league definition that is the only division of its family has no movement to decide: the next
 * edition keeps the same clubs. */
static int native_single_rollover(ExpandedUniversalRegistry *r,const ExpCeDef *d)
{
    const ExpCeEdition *cur=latest_edition_of(d->id);
    ExpCeEdition *n;
    uint32_t old,j;
    if(!cur || cur->successor || cur->block || cur->partial || cur->state<EXP_CE_ED_COMPLETED ||
       cur->year==UINT16_MAX || r->scheduler.clock.day_index<cur->expiry_day ||
       cur->nentrants!=d->clubs)return 0;
    old=(uint32_t)(cur-s_ce.eds);
    n=(ExpCeEdition *)calloc(1u,sizeof *n);if(!n)return -1;
    n->year=(uint16_t)(cur->year+1u);n->key.competition=(ExpandedCompetitionKey){d->world,d->id};
    if(!edition_start_day(d,n->year,&n->key.start_day) || ed_find(n->key) ||
       n->key.start_day<=r->scheduler.clock.day_index ||
       !edition_expiry_day(d,n->year,n->key.start_day,&n->expiry_day) ||
       !ce_grow((void **)&s_ce.eds,&s_ce.ceds,s_ce.neds+1u,sizeof *s_ce.eds)){free(n);return -1;}
    cur=&s_ce.eds[old];
    n->def_id=d->id;n->rules_hash=d->rules_hash;n->participant_kind=EXP_PARTICIPANT_CLUB;
    n->nentrants=cur->nentrants;n->state=EXP_CE_ED_PARTICIPANTS;
    for(j=0u;j<n->nentrants;++j)
        n->entrants[j]=(ExpCeEntrant){cur->entrants[j].club,EXP_CE_SRC_RETAINED,0u,cur->entrants[j].group,
            (uint8_t)(j+1u),0u,d->id,cur->key.start_day};
    s_ce.eds[s_ce.neds++]=*n;free(n);
    s_ce.eds[old].successor=1u;
    ed_log("EDITION_PARTICIPANTS",&s_ce.eds[s_ce.neds-1u],"native single league: same clubs");
    return 1;
}
static uint64_t area_lot(const ExpCeEdition *e,uint32_t club)
{
    uint64_t s=draw_seed(e,0u)^((uint64_t)club*UINT64_C(0x9E3779B97F4A7C15));
    return draw_next(&s);
}
/* The last tie of a competition that ends in a final: its two clubs. */
static int final_result(const ExpandedUniversalRegistry *r,const ExpCeDef *d,const ExpCeEdition *e,
                        ExpandedClubKey *w,ExpandedClubKey *l)
{
    const uint32_t p=d->nphases-1u;
    return d->nphases && d->phases[p].kind==EXP_CE_PHASE_KNOCKOUT &&
           ExpCeTie_Resolve(r,e->key,EXP_CE_STAGE(p,EXP_CE_KO_GROUP),1u,&d->phases[p].match,w,l)==EXP_CE_TIE_DECIDED;
}
/* Both divisions and the play-off are over: the two next editions are built together or not at all.
 * First tier: the last goes down, the champion below goes up; the next to last and the runner-up below play
 * for one more place. Second tier: the last of every opening group leaves for the pool, replaced by a draw
 * among the pool clubs of that area that were there before this change. */
static int area_rollover(ExpandedUniversalRegistry *r,const ExpCeHost *host,const CeArea *a)
{
    const ExpCeDef *d[2],*pd=def_find(a->playoff);
    const ExpCeEdition *cur[2],*po;
    ExpCeEdition *next;
    ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
    ExpandedClubKey champion={0},runner={0},winner={0},loser={0};
    uint32_t old[2],list[2][EXP_CE_MAX_ENTRANTS],from[2][EXP_CE_MAX_ENTRANTS],n[2]={0,0};
    uint32_t lasts[EXP_CE_MAX_GROUPS],picks[EXP_CE_MAX_GROUPS],nl=0u,np=0u,used=0u,down,decider,i,j,k,g,area;
    int swap;
    for(i=0u;i<2u;++i) {
        const ExpCeDef *dd=def_find(i?ExpCe_LeagueCompetitionId(def_find(a->family)->country,
                                    def_find(a->family)->comp_id,1u):a->family);
        d[i]=dd;
        if(!dd || !(cur[i]=latest_edition_of(dd->id)))return -1;
        if(cur[i]->successor)return 0;
        if(cur[i]->block)return -1;
        if(cur[i]->partial || cur[i]->state<EXP_CE_ED_COMPLETED || cur[i]->year==UINT16_MAX ||
           r->scheduler.clock.day_index<cur[i]->expiry_day || cur[i]->nentrants!=dd->clubs)return 0;
        old[i]=(uint32_t)(cur[i]-s_ce.eds);
    }
    if(!pd || cur[0]->year!=cur[1]->year)return -1;
    po=same_season_edition(a->playoff,cur[0]->year);
    if(!po || po->state<EXP_CE_ED_COMPLETED)return 0;
    if(!final_result(r,d[1],cur[1],&champion,&runner) || !final_result(r,pd,po,&winner,&loser))return 0;
    if(!ExpCeTable_Compute(r,cur[0]->key,EXP_CE_STAGE(0u,1u),&d[0]->phases[0].table,host?host->name_cmp:NULL,
           host?host->user:NULL,rows,EXP_CE_MAX_ENTRANTS,&used) || used!=d[0]->clubs || used<3u)return -1;
    down=rows[used-1u].club.stable_club;
    decider=rows[used-2u].club.stable_club;
    swap=winner.stable_club==runner.stable_club && loser.stable_club==decider;
    if(!swap && !(winner.stable_club==decider && loser.stable_club==runner.stable_club))return -1;
    for(g=1u;g<=d[1]->phases[0].groups;++g) {
        if(!ExpCeTable_Compute(r,cur[1]->key,EXP_CE_STAGE(0u,g),&d[1]->phases[0].table,host?host->name_cmp:NULL,
               host?host->user:NULL,rows,EXP_CE_MAX_ENTRANTS,&used) || !used)return -1;
        lasts[nl++]=rows[used-1u].club.stable_club;
    }
    for(area=1u;area<=a->areas;++area) {
        uint32_t want=0u;
        for(i=0u;i<nl;++i)if(area_of(a,lasts[i])==area)++want;
        for(j=0u;j<want;++j) {
            uint32_t best=0u;
            for(i=0u;i<a->n;++i) {
                const uint32_t c=a->club[i];
                if(a->area[i]!=area || ed_has_club(cur[0],c) || ed_has_club(cur[1],c))continue;
                for(k=0u;k<np && picks[k]!=c;++k){}
                if(k<np)continue;
                if(!best || area_lot(cur[1],c)<area_lot(cur[1],best))best=c;
            }
            if(!best)return -1;   /* an area without enough pool clubs */
            picks[np++]=best;
        }
    }
    if(np!=nl)return -1;
    for(i=0u;i<2u;++i)for(j=0u;j<cur[i]->nentrants;++j) {
        const uint32_t c=cur[i]->entrants[j].club.stable_club;
        if(i==0u && (c==down || (swap && c==decider)))continue;
        if(i==1u && (c==champion.stable_club || (swap && c==runner.stable_club)))continue;
        if(i==1u){for(k=0u;k<nl && lasts[k]!=c;++k){}if(k<nl)continue;}
        list[i][n[i]]=c;from[i][n[i]++]=i;
    }
    list[0][n[0]]=champion.stable_club;from[0][n[0]++]=1u;
    if(swap){list[0][n[0]]=runner.stable_club;from[0][n[0]++]=1u;}
    list[1][n[1]]=down;from[1][n[1]++]=0u;
    if(swap){list[1][n[1]]=decider;from[1][n[1]++]=0u;}
    for(i=0u;i<np;++i){list[1][n[1]]=picks[i];from[1][n[1]++]=2u;}
    if(n[0]!=d[0]->clubs || n[1]!=d[1]->clubs)return -1;
    next=(ExpCeEdition *)calloc(2u,sizeof *next);
    if(!next)return -1;
    for(i=0u;i<2u;++i) {
        ExpCeEdition *e=&next[i];
        e->year=(uint16_t)(cur[i]->year+1u);e->key.competition=(ExpandedCompetitionKey){d[i]->world,d[i]->id};
        if(!edition_start_day(d[i],e->year,&e->key.start_day) || ed_find(e->key) ||
           e->key.start_day<=r->scheduler.clock.day_index ||
           !edition_expiry_day(d[i],e->year,e->key.start_day,&e->expiry_day)){free(next);return -1;}
        e->def_id=d[i]->id;e->rules_hash=d[i]->rules_hash;e->participant_kind=EXP_PARTICIPANT_CLUB;
        e->nentrants=n[i];e->state=EXP_CE_ED_PARTICIPANTS;
        for(j=0u;j<n[i];++j)
            e->entrants[j]=(ExpCeEntrant){(ExpandedClubKey){d[i]->world,list[i][j],EXP_PARTICIPANT_CLUB},
                from[i][j]==i?EXP_CE_SRC_RETAINED:from[i][j]<i?EXP_CE_SRC_RELEGATED:EXP_CE_SRC_PROMOTED,
                0u,0u,(uint8_t)(j+1u),0u,d[from[i][j]==2u?1u:from[i][j]]->id,
                cur[from[i][j]==2u?1u:from[i][j]]->key.start_day};
    }
    for(area=1u;area<=a->areas;++area) {   /* two groups per area, the first one the larger when odd */
        uint32_t members[EXP_CE_MAX_ENTRANTS],m=0u;
        for(j=0u;j<n[1];++j)if(area_of(a,list[1][j])==area) {
            for(k=m;k && area_lot(cur[1],list[1][j])<area_lot(cur[1],list[1][members[k-1u]]);--k)members[k]=members[k-1u];
            members[k]=j;++m;
        }
        if(m<4u){free(next);return -1;}
        for(k=0u;k<m;++k)next[1].entrants[members[k]].group=(uint8_t)(2u*area-(k<(m+1u)/2u?1u:0u));
    }
    for(j=0u;j<n[1];++j)if(!next[1].entrants[j].group){free(next);return -1;}
    if(!ce_grow((void **)&s_ce.eds,&s_ce.ceds,s_ce.neds+2u,sizeof *s_ce.eds)){free(next);return -1;}
    k=s_ce.neds;memcpy(s_ce.eds+k,next,2u*sizeof *next);s_ce.neds+=2u;free(next);
    for(i=0u;i<2u;++i){s_ce.eds[old[i]].successor=1u;ed_log("EDITION_PARTICIPANTS",&s_ce.eds[k+i],"area exchange");}
    return 1;
}
/* Reconstruct the contract from immutable edition memberships, not a second
 * CAR registry or the administrative clock. Zero means incomplete history. */
static unsigned affiliate_state(const ExpCeDef *const *div,const ExpCeEdition *const *cur,
                                uint32_t parent,uint32_t filial)
{
    unsigned state=EXP_AF_ACTIVE,previous_top=1u;
    uint32_t y=div[0]->first_year;
    if(!y || y>cur[0]->year)return 0;
    for(;y<=cur[0]->year;++y) {
        const ExpCeEdition *a=same_season_edition(div[0]->id,(uint16_t)y);
        const ExpCeEdition *b=same_season_edition(div[1]->id,(uint16_t)y);
        unsigned top;
        if(!a || !b || a->partial || b->partial || a->block || b->block ||
           a->nentrants!=div[0]->clubs || b->nentrants!=div[1]->clubs)return 0;
        top=(unsigned)ed_has_club(a,parent);
        if(y==div[0]->first_year) {
            if(!top || !ed_has_club(b,filial) || ed_has_club(b,parent) || ed_has_club(a,filial))return 0;
        } else {
            if(state==EXP_AF_ACTIVE && previous_top && !top && !ed_has_club(b,parent))return 0;
            state=ExpCeAffiliate_AfterSeason(state,previous_top && !top,!previous_top && top);
            if(!state)return 0;
        }
        if(state==EXP_AF_ACTIVE && (!top || ed_has_club(a,filial)))return 0;
        if(state==EXP_AF_FIRST_LOWER && (top || !ed_has_club(b,parent) || ed_has_club(b,filial)))return 0;
        previous_top=top;
    }
    return state;
}
typedef struct CeAffiliateMoves {
    uint32_t up[3][16],down[3][16],nu[3],nd[3];
} CeAffiliateMoves;
static int affiliate_family_plan(const ExpandedUniversalRegistry *r,const ExpCeDef *const *div,
                                 const ExpCeEdition *const *cur,CeAffiliateMoves *m)
{
    ExpCeAffiliatePair links[8];
    unsigned nl=0;
    uint32_t ordinary[16],middle[EXP_CE_MAX_ENTRANTS],rank[EXP_CE_MAX_ENTRANTS],destination[EXP_CE_MAX_ENTRANTS];
    uint8_t eligible[EXP_CE_MAX_ENTRANTS];
    uint32_t no,nr=league_rank_count(cur[2]),nm=cur[1]->nentrants,ndest=0,j,z;
    size_t count=0;
    if(!div[0]->affiliate_n || div[0]->affiliate_n>8u || div[0]->promoted || div[2]->relegated ||
       !div[2]->pool_draw || div[2]->pool_draw_above!=1u ||
       div[2]->pool_draw_count+div[1]->relegated!=div[2]->clubs ||
       div[0]->relegated!=div[1]->promoted || div[1]->relegated!=div[2]->promoted ||
       !div[1]->relegated || nm>EXP_CE_MAX_ENTRANTS || nr>EXP_CE_MAX_ENTRANTS ||
       div[0]->promo_excl_n || div[1]->promo_excl_n || div[2]->promo_excl_n)return 0;
    for(j=0;j<3u;++j)if(div[j]->promotion_playoff || div[j]->has_playout ||
        div[j]->pool_direct || div[j]->nrefill || (j && div[j]->affiliate_n) ||
        league_rank_count(cur[j])!=cur[j]->nentrants)return 0;
    memset(m,0,sizeof *m);
    for(j=0;j<div[0]->affiliate_n;++j) {
        const uint32_t p=div[0]->affiliate_parent[j],f=div[0]->affiliate_filial[j];
        unsigned state=affiliate_state(div,cur,p,f);
        if(!state)return 0;
        if(state!=EXP_AF_EXPIRED)links[nl++]=(ExpCeAffiliatePair){p,f};
    }
    m->nd[0]=league_down_set(r,div[0],cur[0],div[0]->relegated,m->down[0]);
    no=league_down_set(r,div[1],cur[1],div[1]->relegated,ordinary);
    if(m->nd[0]==UINT32_MAX || no==UINT32_MAX || div[1]->promoted>15u)return 0;
    /* Filter the movements, not the sporting title or ranking. */
    for(j=0;j<league_rank_count(cur[1]) && m->nu[1]<div[1]->promoted;++j) {
        const uint32_t c=league_rank_at(cur[1],j);
        if(up_has(ordinary,no,c))continue;
        for(z=0;z<nl && links[z].filial!=c;++z){}
        if(z==nl)m->up[1][m->nu[1]++]=c;
    }
    if(m->nu[1]!=div[1]->promoted)return 0;
    for(j=0;j<nm;++j)middle[j]=cur[1]->entrants[j].club.stable_club;
    for(j=0;j<nm;++j)if(!up_has(m->up[1],m->nu[1],middle[j]) &&
       !up_has(ordinary,no,middle[j]))destination[ndest++]=middle[j];
    for(j=0;j<m->nd[0];++j) {
        if(ndest>=EXP_CE_MAX_ENTRANTS)return 0;
        destination[ndest++]=m->down[0][j];
    }
    for(j=0;j<nr;++j) {
        rank[j]=league_rank_at(cur[2],j);
        eligible[j]=(uint8_t)ExpCeAffiliate_PromotionAllowed(rank[j],links,nl,destination,ndest);
    }
    if(!ExpCeAffiliate_Compensate(links,nl,m->down[0],m->nd[0],middle,nm,
            ordinary,no,rank,eligible,nr,m->down[1],m->up[2],15u,&count))return 0;
    m->nd[1]=m->nu[2]=(uint32_t)count;
    for(j=0;j<m->nu[1];++j)if(up_has(m->down[1],m->nd[1],m->up[1][j]))return 0;
    return 1;
}
static int league_family_rollover(ExpandedUniversalRegistry *r,
                                  const ExpCeHost *host,const ExpCeDef *d0)
{
    const ExpCeDef *div[16];
    const ExpCeEdition *cur[16];
    uint32_t old[16],nd=d0->divisions,i,j,k,seg=0u;
    ExpCeEdition *next;
    int chain=1,invalid=0,plActive=0;
    uint32_t plP[16],plPg[16],nplP=0u,plR[16],nplR=0u;
    const CeRegional *regional=regional_find(d0->id);
    CeRegionalMove regional_moves[2u*EXP_CE_ROUTE_MOVES];
    uint32_t nregional=0u;
    const CeSemester *semester=semester_find(d0->id);
    CeSemesterMoves moves;
    CeAffiliateMoves af;
    const int affiliates=d0->affiliate_n!=0u;
    memset(&moves,0,sizeof moves);
    memset(&af,0,sizeof af);
    if(!nd || nd>16u)return -1;
    /* Do not send an explicit multi-phase family through the legacy simple
     * rank exchange while its cross-pyramid/annual movement rules are absent.
     * Its complete movement graph must be wired before publishing data. */
    if(d0->native_graph && nd==1u && d0->renew_same)return native_single_rollover(r,d0);
    if(d0->native_graph && area_find(d0->id))return area_rollover(r,host,area_find(d0->id));
    /* every promotion and relegation of the family is a place in the final ranking: the exchange below */
    if(d0->native_graph && !d0->renew_by_ranks)return pyramid_rollover(r,host,d0,pyramid_find(d0->id));
    for(i=0;i<nd;++i) {
        uint32_t best=UINT32_MAX;
        div[i]=def_find(ExpCe_LeagueCompetitionId(d0->country,d0->comp_id,(uint8_t)i));
        if(!div[i])return -1;
        for(j=0;j<s_ce.neds;++j) {
            const ExpCeEdition *o=&s_ce.eds[j];
            if(o->def_id!=div[i]->id)continue;
            if(best==UINT32_MAX || o->key.start_day>s_ce.eds[best].key.start_day)best=j;
        }
        if(best==UINT32_MAX)return -1;
        old[i]=best;cur[i]=&s_ce.eds[best];
        if(cur[i]->successor || cur[i]->block)return cur[i]->block?-1:0;
        if(cur[i]->state<EXP_CE_ED_COMPLETED)return 0;
        if(uses_pair_rules(div[i])) {     /* promotions/relegations read the paired tournament: wait until it is complete */
            const ExpCeDef *pd=pair_def_of(div[i]);
            const ExpCeEdition *pe=pd?pair_edition(pd,cur[i]->year):NULL;
            if(!pe || pe->state<EXP_CE_ED_COMPLETED)return pe && pe->block?-1:0;
        }
        if(cur[i]->year==UINT16_MAX || (i && cur[i]->year!=cur[0]->year))return -1;
        if(cur[i]->partial)chain=-1;
    }
    if(chain>0)chain=ExpCe_LeagueFamilyChainOk(d0->country,d0->comp_id);
    if(semester) {
        int state;
        if(nd!=2u || chain!=1)return -1;
        state=semester_moves(r,semester,cur,&moves);
        if(state!=1)return state;
        for(i=0;i<nd;++i)cur[i]=&s_ce.eds[old[i]];
        fprintf(stderr,"[ce-engine] SEMESTER_MOVES family=%lu year=%u downA=%lu,%lu upB=%lu,%lu downB=%lu,%lu\n",
            (unsigned long)d0->id,(unsigned)cur[0]->year,(unsigned long)(moves.down[0][0]&65535u),(unsigned long)(moves.down[0][1]&65535u),
            (unsigned long)(moves.up[0]&65535u),(unsigned long)(moves.up[1]&65535u),
            (unsigned long)(moves.down[1][0]&65535u),(unsigned long)(moves.down[1][1]&65535u));
    }
    if(chain==0) {
        seg=league_chain_prefix(d0);
        if(seg>=2u && seg<nd)chain=2;
    }
    {
        const ExpCeDef *upd=(chain==2 && seg>=1u)?div[seg-1u]:NULL;
        if(upd && upd->par_n) {
            uint32_t gi;
            plActive=1;
            for(gi=0u;gi<upd->par_n;++gi)
                if(upd->par_groups[gi]<seg || upd->par_groups[gi]>=nd)plActive=0;
            if(plActive && !parallel_level_plan(r,upd,cur[seg-1u],div,cur,plP,plPg,&nplP,plR,&nplR))
                return -1;
        }
    }
    if(regional && chain>=0 && (!plActive || chain!=2 ||
       !regional_plan(r,regional,div,cur,nd,seg,plP,nplP,regional_moves,&nregional))) {
        fprintf(stderr,"[ce-engine] REGIONAL_EXCHANGE_UNRESOLVED family=%lu year=%u no-movement=1\n",
                (unsigned long)d0->id,(unsigned)cur[0]->year);
        return -1;
    }
    next=calloc(nd,sizeof *next);
    if(!next)return -1;
    for(i=0;i<nd;++i) {
        ExpCeEdition *n=&next[i];
        const ExpCeEdition *o=cur[i];
        uint32_t up=0u,down=0u;
        n->year=(uint16_t)(o->year+1u);
        if(!edition_start_day(div[i],n->year,&n->key.start_day))goto fail;
        n->key.competition=(ExpandedCompetitionKey){div[i]->world,div[i]->id};
        n->def_id=div[i]->id;n->rules_hash=div[i]->rules_hash;
        n->state=EXP_CE_ED_CREATED;
        if(ed_find(n->key))goto fail;
        if(div[i]->missing[0] || chain==0) {
            invalid=1;
            continue;
        }
        if(o->nentrants!=div[i]->clubs || o->nentrants>EXP_CE_MAX_ENTRANTS)goto fail;
        for(j=0;j<o->nentrants;++j) {
            const ExpandedClubKey c=o->entrants[j].club;
            if(c.world!=d0->world || c.kind!=EXP_PARTICIPANT_CLUB || !c.stable_club ||
               entrant_has(o->entrants,j,c))goto fail;
        }
        if(chain<0 || (chain==2 && i>=seg))continue;
        up=div[i]->promoted;
        down=(chain==2 && i+1u==seg && !plActive)?0u:div[i]->relegated;
        /* written movement rules (groups and play-offs) do not need one complete ranking of the division */
        if(!div[i]->nup_rule && !div[i]->ndn_rule &&
           (league_rank_count(o)!=o->nentrants || up+down>league_rank_count(o)))goto fail;
        for(j=0;j<league_rank_count(o);++j) {
            const ExpandedClubKey c={d0->world,league_rank_at(o,j),EXP_PARTICIPANT_CLUB};
            if(!entrant_has(o->entrants,o->nentrants,c))goto fail;
            for(k=0;k<j;++k)if(league_rank_at(o,k)==league_rank_at(o,j))goto fail;
        }
    }
    if(affiliates && (invalid || chain!=1 || nd!=3u || semester || regional || plActive ||
       !affiliate_family_plan(r,div,cur,&af))) {
        fprintf(stderr,"[ce-engine] AFFILIATE_EXCHANGE_UNRESOLVED family=%lu year=%u no-movement=1\n",
            (unsigned long)d0->id,(unsigned)cur[0]->year);
        goto fail;
    }
    if(!invalid) {
        for(i=0;i<nd;++i) {
            ExpCeEdition *n=&next[i];
            k=0u;
            if(chain<0 || (chain==2 && i>=seg)) {
                /* v311: a parallel group exchanges clubs with the division above */
                uint32_t gi=UINT32_MAX;
                if(plActive) {
                    const ExpCeDef *upd=div[seg-1u];
                    uint32_t q;
                    for(q=0u;q<upd->par_n;++q)if(upd->par_groups[q]==i)gi=q;
                }
                for(j=0;j<cur[i]->nentrants;++j) {
                    uint32_t q,gone=0u;
                    if(gi!=UINT32_MAX)
                        for(q=0u;q<nplP;++q)
                            if(plPg[q]==gi && plP[q]==cur[i]->entrants[j].club.stable_club)gone=1u;
                    for(q=0u;q<nregional;++q)
                        if(regional_moves[q].from==i && regional_moves[q].club==cur[i]->entrants[j].club.stable_club)gone=1u;
                    if(gone)continue;
                    if(k>=EXP_CE_MAX_ENTRANTS)goto fail;
                    n->entrants[k]=(ExpCeEntrant){cur[i]->entrants[j].club,
                        EXP_CE_SRC_KEPT_NO_MOVEMENT,0u,0u,(uint8_t)(k+1u),0u,
                        div[i]->id,cur[i]->key.start_day};
                    ++k;
                }
                if(gi!=UINT32_MAX) {
                    uint32_t q;
                    for(q=0u;q<nplR;++q) {
                        if(plPg[q]!=gi)continue;
                        if(k>=EXP_CE_MAX_ENTRANTS)goto fail;
                        n->entrants[k]=(ExpCeEntrant){
                            (ExpandedClubKey){d0->world,plR[q],EXP_PARTICIPANT_CLUB},
                            EXP_CE_SRC_RELEGATED,(uint8_t)(q+1u),0u,(uint8_t)(k+1u),0u,
                            div[seg-1u]->id,cur[seg-1u]->key.start_day};
                        ++k;
                    }
                }
                for(j=0u;j<nregional;++j)if(regional_moves[j].to==i){
                    const CeRegionalMove *m=&regional_moves[j];
                    if(k>=EXP_CE_MAX_ENTRANTS)goto fail;
                    n->entrants[k]=(ExpCeEntrant){
                        (ExpandedClubKey){d0->world,m->club,EXP_PARTICIPANT_CLUB},
                        m->source,0u,0u,(uint8_t)(k+1u),0u,
                        div[m->from]->id,cur[m->from]->key.start_day};
                    ++k;
                }
            } else {
                const uint32_t down=(chain==2 && i+1u==seg && !plActive)?0u:div[i]->relegated;
                uint32_t ups[16],nup=(semester||affiliates)?0u:league_up_set(r,div[i],cur[i],ups);
                /* written relegation rules already say who leaves; the pool only fills the places */
                const uint32_t out=(chain==1 && i+1u==nd && !div[i]->pool_draw && !div[i]->ndn_rule)?
                    div[i]->pool_direct:0u;
                uint32_t dn[16],ndn=(semester||affiliates)?0u:league_down_set(r,div[i],cur[i],out?out:down,dn);
                if(affiliates){nup=af.nu[i];ndn=af.nd[i];memcpy(ups,af.up[i],sizeof ups);memcpy(dn,af.down[i],sizeof dn);}
                if(semester) {
                    if(i){ups[0]=moves.up[0];ups[1]=moves.up[1];nup=2u;}
                    dn[0]=moves.down[i][0];dn[1]=moves.down[i][1];ndn=2u;
                    if((out?out:down)!=2u || (i && div[i]->promoted!=2u))goto fail;
                }
                if(nup==UINT32_MAX || ndn==UINT32_MAX)goto fail;
                if(!div[i]->pool_draw)
                for(j=0u;j<league_rank_count(cur[i]);++j) {
                    if(up_has(ups,nup,league_rank_at(cur[i],j)) ||
                       up_has(dn,ndn,league_rank_at(cur[i],j)))continue;
                    if(k>=EXP_CE_MAX_ENTRANTS)goto fail;
                    n->entrants[k]=(ExpCeEntrant){
                        (ExpandedClubKey){d0->world,league_rank_at(cur[i],j),EXP_PARTICIPANT_CLUB},
                        EXP_CE_SRC_RETAINED,(uint8_t)(j+1u),0u,(uint8_t)(k+1u),0u,
                        div[i]->id,cur[i]->key.start_day};
                    ++k;
                }
                if(i>0u) {
                    uint32_t dn2[16],ndn2=affiliates?af.nd[i-1u]:semester?2u:league_down_set(r,div[i-1u],cur[i-1u],
                                                          div[i-1u]->relegated,dn2);
                    if(affiliates)memcpy(dn2,af.down[i-1u],sizeof dn2);
                    if(semester){dn2[0]=moves.down[i-1u][0];dn2[1]=moves.down[i-1u][1];}
                    if(ndn2==UINT32_MAX)goto fail;
                    for(j=0u;j<ndn2;++j) {
                        if(k>=EXP_CE_MAX_ENTRANTS)goto fail;
                        n->entrants[k]=(ExpCeEntrant){
                            (ExpandedClubKey){d0->world,dn2[j],EXP_PARTICIPANT_CLUB},
                            EXP_CE_SRC_RELEGATED,(uint8_t)(j+1u),0u,(uint8_t)(k+1u),0u,
                            div[i-1u]->id,cur[i-1u]->key.start_day};
                        ++k;
                    }
                }
                if(div[i]->pool_draw) {   /* v430: the bottom division draws the rest from the family pyramid */
                    uint32_t uni[256],nu,j2,w=0u;
                    const uint32_t draw=affiliates?(k<=div[i]->clubs?div[i]->clubs-k:UINT32_MAX):div[i]->pool_draw_count;
                    uint64_t seed;
                    nu=family_pool_free(div[i],cur,nd,div[i]->pool_draw_above,uni,256u);
                    for(j2=0u;j2<nu;++j2) {
                        /* The pool is from the OLD pyramid. The upper successor divisions
                         * are already built in this transaction: exclude their members too,
                         * in particular the clubs just promoted out of this division.
                         * The relegated clubs already entered above keep their guaranteed places. */
                        const ExpandedClubKey candidate={d0->world,uni[j2],EXP_PARTICIPANT_CLUB};
                        uint32_t q;
                        int taken=entrant_has(n->entrants,k,candidate);
                        for(q=0u;q<i && !taken;++q)
                            taken=entrant_has(next[q].entrants,next[q].nentrants,candidate);
                        if(!taken)uni[w++]=uni[j2];
                    }
                    nu=w;
                    if(nu<draw)goto fail;
                    seed=UINT64_C(0x9E3779B97F4A7C15)^((uint64_t)div[i]->id<<20)^(uint64_t)n->year;
                    {   uint32_t z;
                        for(z=nu;z>1u;--z) {
                            uint32_t t,sw;
                            seed=seed*UINT64_C(6364136223846793005)+UINT64_C(1442695040888963407);
                            sw=(uint32_t)((seed>>33)%z);
                            t=uni[z-1u];uni[z-1u]=uni[sw];uni[sw]=t;
                        }
                    }
                    for(j2=0u;j2<draw;++j2) {
                        if(k>=EXP_CE_MAX_ENTRANTS)goto fail;
                        n->entrants[k]=(ExpCeEntrant){
                            (ExpandedClubKey){d0->world,uni[j2],EXP_PARTICIPANT_CLUB},
                            EXP_CE_SRC_LEAGUE_POOL,0u,0u,(uint8_t)(k+1u),0u,
                            div[i]->id,cur[i]->key.start_day};
                        ++k;
                    }
                }
                if(out) {            /* the bottom of the chain swaps with its reserve pool */
                    uint32_t pool[256];
                    if(!chain_pool(div[i],cur,nd,pool,256u,out))goto fail;
                    for(j=0u;j<out;++j) {
                        if(k>=EXP_CE_MAX_ENTRANTS)goto fail;
                        n->entrants[k]=(ExpCeEntrant){
                            (ExpandedClubKey){d0->world,pool[j],EXP_PARTICIPANT_CLUB},
                            EXP_CE_SRC_PROMOTED,(uint8_t)(j+1u),0u,(uint8_t)(k+1u),0u,
                            div[i]->id,cur[i]->key.start_day};
                        ++k;
                    }
                }
                if(plActive && i+1u==seg) {
                    uint32_t q;
                    for(q=0u;q<nplP;++q) {
                        const uint32_t gdiv=div[seg-1u]->par_groups[plPg[q]];
                        if(k>=EXP_CE_MAX_ENTRANTS)goto fail;
                        n->entrants[k]=(ExpCeEntrant){
                            (ExpandedClubKey){d0->world,plP[q],EXP_PARTICIPANT_CLUB},
                            EXP_CE_SRC_PROMOTED,(uint8_t)(q+1u),0u,(uint8_t)(k+1u),0u,
                            div[gdiv]->id,cur[gdiv]->key.start_day};
                        ++k;
                    }
                } else if(i+1u<(chain==2?seg:nd)) {
                    uint32_t ups2[16],nup2=affiliates?af.nu[i+1u]:semester?2u:league_up_set(r,div[i+1u],cur[i+1u],ups2);
                    if(affiliates)memcpy(ups2,af.up[i+1u],sizeof ups2);
                    if(semester){ups2[0]=moves.up[0];ups2[1]=moves.up[1];}
                    if(nup2==UINT32_MAX)goto fail;
                    for(j=0;j<nup2;++j) {
                        if(k>=EXP_CE_MAX_ENTRANTS)goto fail;
                        n->entrants[k]=(ExpCeEntrant){
                            (ExpandedClubKey){d0->world,ups2[j],EXP_PARTICIPANT_CLUB},
                            EXP_CE_SRC_PROMOTED,(uint8_t)(j+1u),0u,(uint8_t)(k+1u),0u,
                            div[i+1u]->id,cur[i+1u]->key.start_day};
                        ++k;
                    }
                }
            }
            if(chain==1 && i && i+1u==nd && div[i]->nrefill)k=league_refill(div[i],cur[i],next,i,n,k);
            if((div[i]->nup_rule || div[i]->ndn_rule) && k<div[i]->clubs) {
                /* the places that written rules leave open (fewer clubs up from below than went down) are taken
                 * by the reserve pool */
                uint32_t pool[256];
                const uint32_t have=chain_pool(div[nd-1u],cur,nd,pool,256u,1u);   /* the family's one pool */
                for(j=0;j<have && k<div[i]->clubs && k<EXP_CE_MAX_ENTRANTS;++j) {
                    const ExpandedClubKey c={d0->world,pool[j],EXP_PARTICIPANT_CLUB};
                    uint32_t q,taken=entrant_has(n->entrants,k,c);
                    for(q=0;q<i && !taken;++q)taken=entrant_has(next[q].entrants,next[q].nentrants,c);
                    if(taken)continue;
                    n->entrants[k]=(ExpCeEntrant){c,EXP_CE_SRC_LEAGUE_POOL,0u,0u,(uint8_t)(k+1u),0u,div[i]->id,
                                                  cur[i]->key.start_day};
                    ++k;
                }
            }
            n->nentrants=k;
            if(k!=div[i]->clubs)goto fail;
            for(j=0;j<k;++j) {
                uint32_t q;
                const ExpandedClubKey c=n->entrants[j].club;
                if(entrant_has(n->entrants,j,c))goto fail;
                for(q=0;q<i;++q)if(entrant_has(next[q].entrants,next[q].nentrants,c))goto fail;
            }
            if((div[i]->renew_by_ranks || d0->renew_by_ranks) && div[i]->nphases && div[i]->phases[0].groups>1u &&
               div[i]->phases[0].pairing==EXP_CE_PAIR_LISTED && !gspec_later_only(&div[i]->phases[0]))
                keep_listed_groups(cur[i],n);     /* a tournament with a written group draw forms its groups anew */
            n->state=EXP_CE_ED_PARTICIPANTS;
        }
        if(nregional && regional->geo &&
           (!regional_regroup(regional,regional->upper,next,div,nd) ||
            !regional_regroup(regional,regional->lower,next,div,nd)))goto fail;
    }
    /* Reserve once; no fallible operations between publication and flags. */
    if(s_ce.neds>UINT32_MAX-nd ||
       !ce_grow((void **)&s_ce.eds,&s_ce.ceds,s_ce.neds+nd,sizeof *s_ce.eds))goto fail;
    k=s_ce.neds;
    memcpy(s_ce.eds+k,next,(size_t)nd*sizeof *next);
    s_ce.neds+=nd;
    for(i=0;i<nd;++i)s_ce.eds[old[i]].successor=1u;
    free(next);
    for(i=0;i<nd;++i) {
        ExpCeEdition *n=&s_ce.eds[k+i];
        if(invalid)
            ed_block(r,host,n,EXP_CE_BLOCK_DATA_MISSING,
                     div[i]->missing[0]?div[i]->missing:"promotion/relegation targets not a simple chain (parallel groups): distribution rule missing");
        else
            ed_log("EDITION_PARTICIPANTS",n,"validated atomic league family rollover");
    }
    return 1;
fail:
    free(next);
    return -1;
}
static int league_waits_for_graph(const ExpCeDef *d)
{
    uint32_t i;
    const ExpCeDef *base;
    if(!d || d->origin!=EXP_CE_ORIGIN_LEAGUE)return 0;
    base=def_find(ExpCe_LeagueCompetitionId(d->country,d->comp_id,0u));
    if(!base)return 0;
    if(regional_find(base->id))return 1;
    for(i=0u;i<base->divisions;++i){
        const ExpCeDef *x=def_find(ExpCe_LeagueCompetitionId(d->country,d->comp_id,(uint8_t)i));
        if(x && x->par_extra_competition)return 1;
    }
    return 0;
}
static int ed_index(const ExpCeEdition *e){return (int)(e-s_ce.eds);}
/* Defer every division of a league family, all still PARTICIPANTS with no
 * fixtures, from `year` to `year+1` when `year`'s window has already opened.
 * Fail-closed (0) when any division already has a schedule, when the
 * successor year already exists, or when the window has not opened yet
 * (then the plan is impossible for a data reason and must stay blocked). */
static int league_family_defer(const ExpCeDef *d,uint16_t year,int32_t today)
{
    uint32_t i,n=0u;
    int32_t start=0;
    ExpCeEdition *fam[256];
    if(!d || d->origin!=EXP_CE_ORIGIN_LEAGUE || year>=0xFFFFu)return 0;
    for(i=0;i<s_ce.neds;++i) {
        ExpCeEdition *o=&s_ce.eds[i];
        const ExpCeDef *od=def_find(o->def_id);
        if(!od || od->origin!=EXP_CE_ORIGIN_LEAGUE || od->country!=d->country ||
           od->comp_id!=d->comp_id ||
           (league_family_independent(d) && od->id!=d->id))continue;
        if(o->year==(uint16_t)(year+1u))return 0;      /* successor exists */
        if(o->year!=year)continue;
        if(o->state!=EXP_CE_ED_PARTICIPANTS || o->block || n>=256u)return 0;
        if(today<o->key.start_day)return 0;            /* not late: real gap */
        fam[n++]=o;
    }
    if(!n)return 0;
    for(i=0;i<n;++i) {
        const ExpCeDef *od=def_find(fam[i]->def_id);
        if(!od || !edition_start_day(od,(uint16_t)(year+1u),&start) ||
           start<=today)return 0;
    }
    for(i=0;i<n;++i) {
        const ExpCeDef *od=def_find(fam[i]->def_id);
        char why[96];
        ExpandedWorldDate was={0};
        (void)ExpandedWorld_IndexToDate(fam[i]->key.start_day,&was);
        (void)edition_start_day(od,(uint16_t)(year+1u),&start);
        fam[i]->year=(uint16_t)(year+1u);
        fam[i]->key.start_day=start;
        snprintf(why,sizeof why,"window %04u-%02u-%02u already open when "
                 "confirmed: same clubs, next legal window",(unsigned)was.year,
                 (unsigned)was.month,(unsigned)was.day);
        ed_log("EDITION_DEFERRED_TO_NEXT_WINDOW",fam[i],why);
    }
    return 1;
}

/* v00.13.357 placeholders (WIN/LOSE of a KO tie of another competition) in
 * generated fixtures: replaced by the real team as soon as that tie is
 * decided. Fixture keys/event ids never change (same fixture identity). */
static int resolve_placeholders(ExpandedUniversalRegistry *r,int32_t today)
{
    uint32_t i,changed=0u;
    for(i=0;i<r->fixture_count;++i) {
        ExpandedUniversalFixture *f=&r->fixtures[i];
        unsigned side;
        for(side=0;side<2u;++side) {
            ExpandedClubKey *c=side?&f->away:&f->home;
            uint32_t gs,pi,ps,j;
            const ExpCeGroupSpec *g;
            const ExpCeEdition *o;
            const ExpCeDef *od;
            ExpandedClubKey w,l,real;
            if(c->kind!=EXP_PARTICIPANT_NATIONAL || !ph_decode(c->stable_club,&gs,&pi,&ps))continue;
            g=&s_gspec[gs-1u];
            o=ed_latest_before(g->ph_comp[pi],f->key.edition.start_day);
            od=o?def_find(o->def_id):NULL;
            if(!od || g->ph_phase[pi]>=od->nphases ||
               ExpCeTie_Resolve(r,o->key,EXP_CE_STAGE(g->ph_phase[pi],EXP_CE_KO_GROUP),g->ph_tie[pi],
                                &od->phases[g->ph_phase[pi]].match,&w,&l)!=EXP_CE_TIE_DECIDED) {
                if(f->day_index<=today)
                    fprintf(stderr,"[ce-engine] PLACEHOLDER_UNRESOLVED event=%llu placeholder=%u day=%ld\n",
                            (unsigned long long)f->event_id,(unsigned)c->stable_club,(long)f->day_index);
                continue;
            }
            real=ps?l:w;
            {   const uint32_t ph_id=c->stable_club;
                for(j=0;j<r->fixture_count;++j) {
                    ExpandedUniversalFixture *x=&r->fixtures[j];
                    if(x->home.stable_club==ph_id && x->home.kind==EXP_PARTICIPANT_NATIONAL)x->home=real;
                    if(x->away.stable_club==ph_id && x->away.kind==EXP_PARTICIPANT_NATIONAL)x->away=real;
                }
                fprintf(stderr,"[ce-engine] PLACEHOLDER_RESOLVED placeholder=%u team=%lu (%s of tie %u)\n",
                        (unsigned)ph_id,(unsigned long)real.stable_club,ps?"LOSER":"WINNER",(unsigned)g->ph_tie[pi]);
                ++changed;
            }
        }
    }
    return (int)changed;
}
static uint64_t ce_tick_registry_sig(const ExpandedUniversalRegistry *r)
{
    uint64_t h=UINT64_C(14695981039346656037);
    uint32_t i;
#define CE_TMIX(v) do{h^=(uint64_t)(v);h*=UINT64_C(1099511628211);}while(0)
    CE_TMIX(r->fixture_count);CE_TMIX(r->scheduler.count);CE_TMIX(r->ledger.count);
    CE_TMIX((uint32_t)r->scheduler.clock.day_index);CE_TMIX(r->position_revision);
    for(i=0u;i<r->fixture_count && r->fixtures;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        CE_TMIX(f->event_id);CE_TMIX((uint32_t)f->day_index);CE_TMIX(f->key.stage);
        CE_TMIX(f->key.tie);CE_TMIX(f->home.stable_club);CE_TMIX(f->away.stable_club);
    }
    for(i=0u;i<r->ledger.count && r->ledger.entries;++i) {
        const ExpandedFixtureLedgerEntry *e=&r->ledger.entries[i];
        CE_TMIX(e->state);CE_TMIX(e->score.home);CE_TMIX(e->score.away);
        CE_TMIX(e->score.penalties_home);CE_TMIX(e->score.penalties_away);
        CE_TMIX(e->score.flags);
    }
#undef CE_TMIX
    return h;
}
/* Conservative per-edition filter: return 0 only when nothing in this
 * edition can need a lifecycle step today. Any doubt returns 1 (full path).
 * Only SCHEDULED/ACTIVE use fixture dates; CREATED/PARTICIPANTS stay always
 * due, COMPLETED only wakes for rollover/expiry/xch, ARCHIVED only for its
 * existing native-graph rollover. No rule or state is changed by the guard. */
static int edition_due_today(const ExpandedUniversalRegistry *r,const ExpCeDef *d,
                             const ExpCeEdition *e,int32_t today)
{
    uint32_t k;
    if(!d || !e || e->block)return 0;
    if(e->state==EXP_CE_ED_ARCHIVED)return d->native_graph && !e->successor;
    if(e->state==EXP_CE_ED_CREATED || e->state==EXP_CE_ED_PARTICIPANTS)return 1;
    if(e->state==EXP_CE_ED_COMPLETED) {
        if(d->origin==EXP_CE_ORIGIN_LEAGUE && d->nphases>1u && today<e->expiry_day)return 0;
        if(!e->successor || d->xch_nbr)return 1;
        return today>=e->expiry_day;
    }
    if(e->state==EXP_CE_ED_SCHEDULED || e->state==EXP_CE_ED_ACTIVE) {
        int seen=0,all_played=1;
        CeEditionRange rg;
        if(today>=e->expiry_day)return 1; /* never sleep past expiry */
        if(e->year==d->first_year && d->alloc && !e->edraw_mode) {
            uint32_t p2;
            for(p2=e->phase+1u;p2<d->nphases;++p2) {
                const ExpCePhaseDef *pp=&d->phases[p2];
                const ExpCeGroupSpec *gs=pp->gspec&&pp->gspec<=s_ngspec?&s_gspec[pp->gspec-1u]:NULL;
                if(gs && gs->early_day && today>=gs->early_day)return 1;
            }
        }
        if(!due_rows_ensure(r))return 1;
        {
            uint32_t lo=0u,hi=s_due_count;
            while(lo<hi) {
                const uint32_t mid=lo+(hi-lo)/2u;
                if(ce_edition_cmp(s_due_rows[mid].edition,e->key)<0)lo=mid+1u;else hi=mid;
            }
            rg.first=lo;hi=s_due_count;
            while(lo<hi) {
                const uint32_t mid=lo+(hi-lo)/2u;
                if(ce_edition_cmp(s_due_rows[mid].edition,e->key)<=0)lo=mid+1u;else hi=mid;
            }
            rg.end=lo;rg.rows=s_due_rows;
        }
        if(!rg.rows)return 1;
        for(k=rg.first;k<rg.end;++k) {
            const uint32_t pos=s_due_rows[k].pos;
            const ExpandedUniversalFixture *f=&r->fixtures[pos];
            const ExpandedFixtureLedgerEntry *l=&r->ledger.entries[pos];
            if(!ExpandedEditionKey_Equal(f->key.edition,e->key))continue;
            seen=1;
            if(f->day_index==today || l->state==EXP_FIXTURE_CLAIMED)return 1;
            if(l->state!=EXP_FIXTURE_PLAYED) {
                all_played=0;
                if(f->day_index<=today)return 1;
            }
        }
        if(!seen || all_played)return 1;
        return 0;
    }
    return 1;
}
void ExpCe_TickFilterLast(uint32_t *total,uint32_t *sleeping)
{
    if(total)*total=s_filter_last_total;
    if(sleeping)*sleeping=s_filter_last_sleeping;
}
void ExpCe_TickFilterTake(uint32_t *seen,uint32_t *skipped,uint32_t *full)
{
    if(seen)*seen=s_filter_seen;
    if(skipped)*skipped=s_filter_skipped;
    if(full)*full=s_filter_full;
    s_filter_seen=s_filter_skipped=s_filter_full=0u;
}
int ExpCe_Tick(ExpandedUniversalRegistry *r,const ExpCeHost *host,int32_t today)
{
    int changes=0,pass;
    uint32_t i;
    uint64_t sig;
    if(!r)return -1;
    /* Full signature scan only when asking for the same-day cache hit. */
    if(s_tick_cache_valid && today==s_tick_cache_day) {
        sig=ce_tick_registry_sig(r);
        if(sig==s_tick_cache_sig) {
            tick_rows_suspend();
            return 0;
        }
    }
    tick_rows_suspend();
    {
        const char *fe=getenv("SWOS_CE_TICK_FULLSCAN");
        int force_full=(fe && fe[0] && fe[0]!='0');
        if(!s_filter_day_valid || today<s_filter_last_day ||
           (s_filter_last_day && today>s_filter_last_day+1))force_full=1;
        if(force_full)++s_filter_full;
        if(s_ngspec)changes+=resolve_placeholders(r,today); /* participants only, not edition keys/positions */
        for(pass=0;pass<8;++pass) {
            int moved=0;
            tick_rows_build(r);
            if(pass==0) { s_filter_last_total=s_ce.neds; s_filter_last_sleeping=0u; }
            for(i=0;i<s_ce.neds;++i) {
                ExpCeEdition *e=&s_ce.eds[i];
                const ExpCeDef *d=def_find(e->def_id);
                char why[96];
                uint8_t block=0;
                if(!d || e->block || (e->state==EXP_CE_ED_ARCHIVED && !(d->native_graph && !e->successor)))continue;
                if(!force_full && !edition_due_today(r,d,e,today)) {
                    ++s_filter_skipped;
                    if(pass==0)++s_filter_last_sleeping;
                    continue;
                }
                ++s_filter_seen;
                switch(e->state) {
            case EXP_CE_ED_CREATED: {
                int res;
                if(d->missing[0]) {
                    tick_rows_clear();
                    ed_block(r,host,e,EXP_CE_BLOCK_DATA_MISSING,d->missing);
                    ++moved;break;
                }
                if(d->origin==EXP_CE_ORIGIN_LEAGUE)break; /* family rollover */
                if(e->nentrants)res=1; /* first edition: listed entrants */
                else if(d->regional_rank_n)res=resolve_regional_rank(r,host,d,e,why,sizeof why);
                else if(d->ranked_groups)res=resolve_ranked_playoff(r,host,d,e,why,sizeof why);
                else if(d->access_n)res=resolve_access(r,host,d,e,why,sizeof why);
                else {s_res_r=r;s_res_host=host;res=resolve_sources(d,e,why,sizeof why);s_res_r=NULL;s_res_host=NULL;}
                if(res<0){tick_rows_clear();ed_block(r,host,e,res==-2?EXP_CE_BLOCK_DEPENDENCY:
                                   EXP_CE_BLOCK_ENTRANTS,why);++moved;}
                else if(res>0){
                    /* v00.13.355: the edition kind follows its entrants as soon as
                     * they are confirmed (a successor blocked before phase 0 must
                     * persist in UL01 with entrants of the same kind) */
                    uint32_t q;int same=e->nentrants>0u;
                    for(q=1u;q<e->nentrants;++q)
                        if(e->entrants[q].club.kind!=e->entrants[0].club.kind)same=0;
                    if(same)e->participant_kind=e->entrants[0].club.kind;
                    e->state=EXP_CE_ED_PARTICIPANTS;
                    ed_log("EDITION_PARTICIPANTS",e,NULL);++moved;}
                break;
            }
            case EXP_CE_ED_PARTICIPANTS:
                /* v398: known members remain visible while waiting for the
                 * preceding tournament. Only phase publication waits for
                 * its actual completion + expiry (ARCHIVED). Recheck the
                 * exact membership before generation, including after load. */
                if(d->nsources==1u && d->sources[0].after_closed) {
                    const ExpCeSourceSpec *sp=&d->sources[0];
                    const ExpCeEdition *m=NULL;
                    const ExpCeDef *sd=def_find(sp->competition);
                    const int ms=exact_season_members(sp->competition,e,&m);
                    uint32_t q,j;
                    int valid=1;
                    if(ms<0 || !sd || sd->type!=0u || sd->country!=d->country) {
                        tick_rows_clear();
                        ed_block(r,host,e,EXP_CE_BLOCK_DEPENDENCY,"paired league source unavailable");++moved;break;
                    }
                    if(!ms)break;
                    if(m->key.start_day>=e->key.start_day ||
                       m->nentrants!=sp->expected_count || e->nentrants!=sp->expected_count)
                        valid=0;
                    if(sp->preserve_groups &&
                       (sd->phases[0].kind!=EXP_CE_PHASE_TABLE ||
                        sd->phases[0].pairing!=EXP_CE_PAIR_LISTED ||
                        sd->phases[0].groups!=d->phases[0].groups))valid=0;
                    for(q=0u;valid && q<e->nentrants;++q) {
                        uint32_t z;
                        for(z=0u;z<q;++z)
                            if(ExpandedClubKey_Equal(e->entrants[q].club,e->entrants[z].club))valid=0;
                        for(j=0u;j<m->nentrants;++j)
                            if(ExpandedClubKey_Equal(e->entrants[q].club,m->entrants[j].club))break;
                        if(j==m->nentrants || e->entrants[q].join_phase ||
                           (sp->preserve_groups &&
                            (!m->entrants[j].group || m->entrants[j].group>d->phases[0].groups ||
                             m->entrants[j].join_phase || e->entrants[q].group!=m->entrants[j].group)) ||
                           (sp->rank_groups && m->state==EXP_CE_ED_ARCHIVED &&
                            (!e->entrants[q].group ||
                             e->entrants[q].group!=rank_group_of(m,e->entrants[q].club.stable_club,d->phases[0].groups,sp->rank_snake))))valid=0;
                    }
                    if(!valid || (m->state==EXP_CE_ED_ARCHIVED && m->nfinal!=m->nentrants)) {
                        fprintf(stderr,"[ce-engine] PAIRED_MISMATCH def=%lu year=%u valid=%d start=%ld/%ld n=%lu/%lu expected=%lu state=%u nfinal=%lu groups=%u/%u\n",
                                (unsigned long)d->id,(unsigned)e->year,valid,(long)m->key.start_day,(long)e->key.start_day,
                                (unsigned long)m->nentrants,(unsigned long)e->nentrants,(unsigned long)sp->expected_count,
                                (unsigned)m->state,(unsigned long)m->nfinal,(unsigned)d->phases[0].groups,(unsigned)sd->phases[0].groups);
                        tick_rows_clear();
                        ed_block(r,host,e,EXP_CE_BLOCK_ENTRANTS,"paired league membership mismatch");++moved;break;
                    }
                    if(m->state!=EXP_CE_ED_ARCHIVED)break;
                }
                if(d->phases[0].draw_day && e->year==d->first_year && today<d->phases[0].draw_day)
                    break;                       /* v00.13.357 draw not before its day */
                tick_rows_clear();
                if(d->register_only || (e->nentrants==1u && d->nsources &&
                   d->sources[d->nsources-1u].fill_lone)) {   /* the qualified clubs are the whole record */
                    uint32_t q;
                    e->nfinal=e->nentrants;
                    for(q=0u;q<e->nentrants;++q)e->final_order[q]=e->entrants[q].club.stable_club;
                    e->state=EXP_CE_ED_COMPLETED;e->phase=0u;e->phase_ready=1u;
                    if(!edition_expiry_day(d,e->year,e->key.start_day,&e->expiry_day))e->expiry_day=e->key.start_day;
                    ed_log("EDITION_REGISTERED",e,NULL);++moved;break;
                }
                const uint32_t opening=(d->first_start_phase && e->year==d->first_year)?d->first_start_phase:
                    d->layout==EXP_CE_LAYOUT_PLAYOFF_FINAL && e->nentrants==2u?1u:0u;
                if(!generate_phase(r,host,d,e,opening,today,&block,why,sizeof why)) {
                    e=&s_ce.eds[i];
                    /* v298: a league edition confirmed only AFTER its window
                     * opened (e.g. a pre-v297 CAR repaired at CONTINUE) cannot
                     * fit its rounds any more: never shorten it, never squeeze
                     * the rest days, never invent catch-up matches -> move the
                     * whole family to its next legal window, same clubs. */
                    if(block==EXP_CE_BLOCK_DATE_PLAN &&
                       league_family_defer(d,e->year,today)) {
                        ++moved;break;
                    }
                    if(block)ed_block(r,host,e,block,why);
                } else {
                    e=&s_ce.eds[i];
                    e->state=EXP_CE_ED_SCHEDULED;e->phase=(uint8_t)opening;e->phase_ready=1u;
                    if(!edition_expiry_day(d,e->year,e->key.start_day,&e->expiry_day))
                        e->expiry_day=e->key.start_day;
                    ed_log("EDITION_SCHEDULED",e,NULL);
                    while((uint32_t)e->phase+1u<d->nphases && d->phases[e->phase+1u].parallel) {
                        if(!generate_phase(r,host,d,e,(uint32_t)e->phase+1u,today,&block,why,sizeof why)) {
                            e=&s_ce.eds[i];if(block)ed_block(r,host,e,block,why);break;
                        }
                        e=&s_ce.eds[i];++e->phase;
                        pd_enter(d,e,e->phase);
                        ed_log("PHASE_ADVANCED",e,"parallel");
                    }
                }
                ++moved;
                break;
            case EXP_CE_ED_SCHEDULED:
            case EXP_CE_ED_ACTIVE: {
                int pc;
                {   /* v00.13.358 early group draw of a later phase, on its day */
                    uint32_t p2;
                    for(p2=e->phase+1u;p2<d->nphases && !e->edraw_mode;++p2) {
                        const ExpCePhaseDef *pp=&d->phases[p2];
                        const ExpCeGroupSpec *gsx=pp->gspec && pp->gspec<=s_ngspec?&s_gspec[pp->gspec-1u]:NULL;
                        if(!gsx || !gsx->early_day || e->year!=d->first_year || today<gsx->early_day || !d->alloc)continue;
                        {   const int er=early_draw(r,d,e,p2,why,sizeof why);
                            if(er<0){tick_rows_clear();ed_block(r,host,e,EXP_CE_BLOCK_DATA_MISSING,why);++moved;}
                            else if(er>0){ed_log(e->edraw_mode==2u?"EARLY_DRAW_CONDITIONAL":"EARLY_DRAW_DEFERRED",e,NULL);++moved;}
                        }
                    }
                    if(e->block)break;
                }
                pc=phase_complete(r,d,e,e->phase);
                {   /* v00.13.355: a parallel block is complete when all its phases are */
                    uint32_t q=e->phase;
                    while(pc==1 && q>0u && d->phases[q].parallel){--q;pc=phase_complete(r,d,e,q);}
                }
                if(e->state==EXP_CE_ED_SCHEDULED) {
                    /* any played fixture -> ACTIVE */
                    uint32_t k;
                    const CeEditionRange range=edition_range(r,e->key);
                    for(k=range.first;k<range.end;++k) {
                        const uint32_t pos=edition_row(range,k);
                        if(ExpandedEditionKey_Equal(r->fixtures[pos].key.edition,e->key) &&
                           r->ledger.entries[pos].state==EXP_FIXTURE_PLAYED) {
                            e->state=EXP_CE_ED_ACTIVE;++moved;
                            ed_log("EDITION_ACTIVE",e,NULL);break;
                        }
                    }
                }
                /* v310: league play-out, generated beside the linear phases once the
                 * regular season is complete; the edition cannot close before it */
                if(d->origin==EXP_CE_ORIGIN_LEAGUE && ExpCe_PlayoutActive(d) &&
                   !e->partial && !phase_generated(r,e->key,EXP_CE_PLAYOUT_PHASE) &&
                   phase_complete(r,d,e,0u)==1 && !ExpCe_PlayoutSkipped(r,d,e)) {
                    uint8_t pblock=0u;
                    int gi;
                    tick_rows_clear();
                    gi=generate_playout(r,host,d,e,today,&pblock,why,sizeof why);
                    if(gi<0){ed_block(r,host,&s_ce.eds[ed_index(e)],pblock,why);++moved;break;}
                    if(gi>0)++moved;
                    e=&s_ce.eds[ed_index(e)];
                }
                if(d->interim_round && d->ninterim_tiers && !e->ninterim && e->phase==d->interim_phase) {
                    /* snapshot of the ranking after N matches per club, while the phase is still being played */
                    ExpandedClubKey ir[EXP_CE_MAX_ENTRANTS];
                    uint32_t ni=0u,q;
                    if(interim_round_reached(r,d,e,host) && interim_ranking(r,d,e,host,ir,&ni) && ni) {
                        for(q=0;q<ni;++q)e->interim_order[q]=ir[q].stable_club;
                        e->ninterim=ni;
                        if(s_interim_test_hook)s_interim_test_hook(d->id,e->interim_order,ni);
                        ed_log("INTERIM_SNAPSHOT",e,NULL);
                        ++moved;
                    }
                }
                if(pc<0) {
                    tick_rows_clear();
                    snprintf(why,sizeof why,"phase %u: tie level although a "
                             "winner is required",(unsigned)e->phase);
                    ed_block(r,host,e,EXP_CE_BLOCK_TIE_UNRESOLVED,why);++moved;
                    break;
                }
                if(!pc)break;
                /* Completed phase may call OG PSO, generate, hold or archive.
                 * Drop the position index before any such callback. */
                tick_rows_clear();
                if(d->phases[e->phase].kind==EXP_CE_PHASE_TABLE)(void)group_end_pso(r,host,d,e,e->phase);
                if((d->annual_aggregate || d->annual_average_years) && e->phase==0u && !e->ninterim) {
                    ExpCeTableRow ar[EXP_CE_MAX_ENTRANTS];
                    uint32_t na=0u,q;
                    int valid;
                    if(d->annual_aggregate)
                        valid=ExpCe_AnnualTable(r,host,e->key,ar,EXP_CE_MAX_ENTRANTS,&na);
                    else {
                        const ExpCePhaseDef *p=&d->phases[0];
                        valid=ExpCeTable_Compute(r,e->key,EXP_CE_STAGE(0u,1u),&p->table,
                            host?host->name_cmp:NULL,host?host->user:NULL,ar,EXP_CE_MAX_ENTRANTS,&na);
                        if(valid && e->nentrants>=2u)for(q=0u;q<na;++q)
                            if(ar[q].played!=(uint32_t)(e->nentrants-1u)*p->meetings){valid=0;break;}
                    }
                    if(!valid || na!=e->nentrants) {
                        ed_block(r,host,e,EXP_CE_BLOCK_DATA_MISSING,
                                 "annual table: incomplete or incompatible regular results");++moved;break;
                    }
                    if(!annual_summary_capture(d,e,ar,na)){
                        ed_block(r,host,e,EXP_CE_BLOCK_DATA_MISSING,
                                 "annual totals: incomplete or unavailable snapshot");++moved;break;
                    }
                    for(q=0u;q<na;++q)e->interim_order[q]=ar[q].club.stable_club;
                    e->ninterim=na;ed_log("ANNUAL_SNAPSHOT",e,NULL);
                }
                if(d->ninterim_tiers && e->phase==d->interim_phase && !e->ninterim) {
                    ExpandedClubKey ir[EXP_CE_MAX_ENTRANTS];
                    uint32_t ni=0u,q;
                    if(interim_ranking(r,d,e,host,ir,&ni) && ni) {
                        for(q=0;q<ni;++q)e->interim_order[q]=ir[q].stable_club;
                        e->ninterim=ni;
                        if(s_interim_test_hook)s_interim_test_hook(d->id,e->interim_order,ni);
                        ed_log("INTERIM_SNAPSHOT",e,NULL);
                    }
                }
                if((uint32_t)e->phase+1u<d->nphases &&
                   !(e->phase==0u && d->origin==EXP_CE_ORIGIN_LEAGUE && ExpCe_FinalsSkipped(r,d,e))) {
                    if(d->origin==EXP_CE_ORIGIN_LEAGUE && e->partial) {
                        ed_block(r,host,e,EXP_CE_BLOCK_DATA_MISSING,
                                 "finals require complete regular table");++moved;break;
                    }
                    const int idx=ed_index(e);
                    while((uint32_t)e->phase+2u<d->nphases && phase_skipped(d,e,(uint32_t)e->phase+1u)) {
                        ++e->phase;                     /* v00.13.357 other allocation variant */
                        pd_enter(d,e,e->phase);
                        ed_log("PHASE_SKIPPED",e,"allocation variant");
                    }
                    if(((uint32_t)e->phase+2u==d->nphases || d->phases[e->phase+1u].dead_gap ||
                        d->phases[e->phase+1u].skip_same_club) &&
                       ko_walkover(r,d,e,host,(uint32_t)e->phase+1u,NULL)) {
                        e=&s_ce.eds[idx];++e->phase;   /* same club on both sides: it passes without a match */
                        pd_enter(d,e,e->phase);
                        ed_log("PHASE_WALKOVER",e,d->phases[e->phase].dead_gap?
                               "play-off not played: points gap too large":"same club on both sides of the final");
                    } else if(!generate_phase(r,host,d,e,(uint32_t)e->phase+1u,today,
                                       &block,why,sizeof why)) {
                        e=&s_ce.eds[idx];if(block)ed_block(r,host,e,block,why);
                    } else {
                        e=&s_ce.eds[idx];++e->phase;
                        pd_enter(d,e,e->phase);
                        ed_log("PHASE_ADVANCED",e,NULL);
                        /* v00.13.355: phases flagged parallel start together */
                        while((uint32_t)e->phase+1u<d->nphases && d->phases[e->phase+1u].parallel) {
                            if(ko_walkover(r,d,e,host,(uint32_t)e->phase+1u,NULL)) {
                                ++e->phase;pd_enter(d,e,e->phase);
                                ed_log("PHASE_WALKOVER",e,"same club on both sides of the tie");
                                continue;
                            }
                            if(!generate_phase(r,host,d,e,(uint32_t)e->phase+1u,today,&block,why,sizeof why)) {
                                e=&s_ce.eds[idx];if(block)ed_block(r,host,e,block,why);break;
                            }
                            e=&s_ce.eds[idx];++e->phase;
                            pd_enter(d,e,e->phase);
                            ed_log("PHASE_ADVANCED",e,"parallel");
                        }
                    }
                    ++moved;break;
                }
                if(d->origin==EXP_CE_ORIGIN_LEAGUE && ExpCe_PlayoutActive(d) && !e->partial) {
                    uint32_t losers[EXP_CE_MAX_PLAYOUT_PAIRS];
                    if((!phase_generated(r,e->key,EXP_CE_PLAYOUT_PHASE) &&
                        !ExpCe_PlayoutSkipped(r,d,e)) ||
                       !playout_losers(r,d,e,losers))break; /* play-out still to be played */
                }
                if(!final_order(r,d,e,host)) {
                    ed_block(r,host,e,EXP_CE_BLOCK_DATA_MISSING,
                             "final ranking undefined");++moved;break;
                }
                e->state=EXP_CE_ED_COMPLETED;
                rank_dirty();
                if(e->expiry_day<e->key.start_day)e->expiry_day=today;
                ed_log("EDITION_COMPLETED",e,NULL);
                ++moved;
                break;
            }
            case EXP_CE_ED_COMPLETED: {
                const int idx=ed_index(e);
                if(d->origin==EXP_CE_ORIGIN_LEAGUE && d->nphases>1u &&
                   today<e->expiry_day)break;
                if(!e->successor) {
                    tick_rows_clear();
                    if(d->origin==EXP_CE_ORIGIN_LEAGUE) {
                        const ExpCeDef *d0=def_find(ExpCe_LeagueCompetitionId(
                            d->country,d->comp_id,0u));
                        if(league_family_independent(d)) {
                            if(league_independent_rollover(r,host,d,e))++moved;
                        } else if(d0 && league_family_rollover(r,host,d0)>0)++moved;
                    } else {
                        int32_t start=0;
                        ExpCeEdition *n;
                        const uint16_t ny=(uint16_t)(e->year+(d->cycle_years>1u?d->cycle_years:1u));
                        if(d->on_demand)s_ce.eds[idx].successor=1u;
                        else if(d->last_year && ny>d->last_year) {   /* v00.13.355 continues as another definition */
                            s_ce.eds[idx].successor=1u;
                            ed_log("LAST_EDITION",e,"no successor of this definition");
                        } else if(edition_start_day(d,ny,&start) &&
                           (n=ed_new(d,ny,start))!=NULL) {
                            s_ce.eds[idx].successor=1u;
                            ed_log("EDITION_CREATED",n,"successor");
                            ++moved;
                        }
                    }
                }
                e=&s_ce.eds[idx];
                /* Keep completed source editions retryable while the same
                 * season playoff/route is unresolved. Pruning stays with CAR. */
                if(!e->successor && (league_waits_for_graph(d) || d->xch_nbr ||
                   (xch_link(d) && xch_link(d)->xch_nbr)))break;
                if(d->xch_nbr && e->successor && !phase_generated(r,e->key,0u)) {
                    e->state=EXP_CE_ED_ARCHIVED;     /* the season before START: no fixtures to archive */
                    ed_log("EDITION_ARCHIVED",e,"season before START");++moved;break;
                }
                if(today>=e->expiry_day && d->register_only) {
                    e->state=EXP_CE_ED_ARCHIVED;    /* a qualification record has no matches to archive */
                    ed_log("EDITION_ARCHIVED",e,"qualification record");++moved;break;
                }
                if(today>=e->expiry_day) {
                    int ar;
                    if(!host || !host->archive)break;
                    tick_rows_clear();
                    /* v309: a league whose finals only decide a promotion keeps the
                     * regular-season leader as champion */
                    ar=(d->promotion_playoff || d->title_regular) && e->nregular>=2u?
                       host->archive(host->user,e->key,e->regular_order[0],
                                     e->regular_order[1],today):
                       host->archive(host->user,e->key,e->final_order[0],
                                     e->final_order[1],today);
                    if(ar!=0 && ar!=1)
                        break; /* never archive without the registry proof */
                    e=&s_ce.eds[idx];
                    e->state=EXP_CE_ED_ARCHIVED;
                    ed_log("EDITION_ARCHIVED",e,NULL);
                    ++moved;
                }
                break;
            }
            case EXP_CE_ED_ARCHIVED:
                /* A native graph may close its sporting edition before the
                 * annual family movement can be decided (e.g. first half).
                 * Retain the same edition and ledger; retry the one existing
                 * family writer, never create a second calendar. */
                if(d->native_graph && !e->successor) {
                    const ExpCeDef *d0=def_find(ExpCe_LeagueCompetitionId(d->country,d->comp_id,0u));
                    tick_rows_clear();
                    if(d0 && league_family_rollover(r,host,d0)>0)++moved;
                }
                break;
            default:
                break;
            }
        }
        /* Retained storage is inactive during pruning; CAR revisions change
         * before any structural writer, including pruning/rollback. */
        tick_rows_suspend();
        /* prune the fixtures of archived editions whose successor runs */
        for(i=0;i<s_ce.neds;++i) {
            ExpCeEdition *e=&s_ce.eds[i];
            uint32_t j;
            if(e->state!=EXP_CE_ED_ARCHIVED || !e->successor || e->phase_ready==2u || access_holds_fixtures(e) || regional_rank_holds_fixtures(e) || annual_holds_fixtures(e) || average_holds_fixtures(e))
                continue;
            for(j=0;j<s_ce.neds;++j) {
                const ExpCeEdition *n=&s_ce.eds[j];
                if(n->def_id==e->def_id && n->year>e->year &&
                   n->state>=EXP_CE_ED_SCHEDULED && host && host->prune &&
                   sx_prune_call(r,host,e->key)) {
                    e->phase_ready=2u; /* fixtures pruned */
                    ed_log("EDITION_PRUNED",e,NULL);
                    ++moved;break;
                }
            }
        }
        changes+=moved;
        if(!moved)break;
    }
    }
    s_tick_cache_day=today;
    s_tick_cache_sig=ce_tick_registry_sig(r);
    s_tick_cache_valid=1;
    s_filter_last_day=today;s_filter_day_valid=1;
    return changes;
}
/* A league with no first-edition fixture in the registry:
 *  - its whole first-year window ended before career START (e.g. Jan-Jun
 *    seasons): the career's first edition of it is the NEXT season, with the
 *    clubs of the division at START (source START_DIVISION, the data's own
 *    state on 1 July) -> CREATED with entrants, generated by Tick;
 *  - otherwise (clubs/calendar mismatch): blocked, data missing. */
static int begin_league_without_fixtures(ExpandedUniversalRegistry *r,
    const ExpCeHost *host,const ExpCeDef *d,uint16_t first_year)
{
    ExpCeEdition *e;
    int32_t start=0,last=0;
    const ExpCeWindow *w=&d->phases[0].window;
    const int32_t today=r->scheduler.clock.day_index;
    if(d->native_graph) {
        ExpandedClubKey clubs[EXP_CE_MAX_ENTRANTS];
        uint32_t n,i,j;
        if(d->missing[0] || first_year!=d->first_year || !host || !host->division_clubs ||
           !edition_start_day(d,first_year,&start))return 0;
        n=host->division_clubs(host->user,d->country,d->division,clubs,EXP_CE_MAX_ENTRANTS);
        if(n!=d->nfirst || n!=d->clubs)return 0;
        for(i=0u;i<n;++i) {
            for(j=0u;j<i;++j)if(ExpandedClubKey_Equal(clubs[i],clubs[j]))return 0;
            if(!entrant_has(d->first,d->nfirst,clubs[i]))return 0;
        }
        if(!(e=ed_new(d,first_year,start)))return 0;
        memcpy(e->entrants,d->first,(size_t)n*sizeof *d->first);
        e->nentrants=n;e->participant_kind=EXP_PARTICIPANT_CLUB;
        e->state=EXP_CE_ED_PARTICIPANTS;
        ed_log("EDITION_PARTICIPANTS",e,"exact native graph membership, CE owns START fixtures");
        return 1;
    }
    if(d->xch_nbr && d->xch_nprev==d->clubs && first_year &&
       edition_start_day(d,(uint16_t)(first_year-1u),&start)) {
        /* 04/12/2026: the first season is composed after the promotion play-offs of the first year */
        uint32_t k;
        if(!(e=ed_new(d,(uint16_t)(first_year-1u),start)))return 0;
        for(k=0u;k<d->xch_nprev;++k) {
            e->entrants[k]=(ExpCeEntrant){(ExpandedClubKey){d->world,d->xch_prev[k],EXP_PARTICIPANT_CLUB},
                EXP_CE_SRC_START_DIVISION,0u,0u,(uint8_t)(k+1u),0u,0u,0};
            e->regular_order[k]=e->final_order[k]=d->xch_prev[k];
        }
        e->nentrants=e->nregular=e->nfinal=d->xch_nprev;
        e->state=EXP_CE_ED_COMPLETED;
        e->expiry_day=today;
        ed_log("EDITION_COMPLETED",e,"season before START: waits for the promotion play-offs");
        return 1;
    }
    if(!d->missing[0] && d->phases[0].has_window &&
       edition_start_day(d,first_year,&start) &&
       md_on_or_after(w->last_m,w->last_d,start,&last) &&
       (w->last_year_offset?0:1) && last<today && host && host->division_clubs) {
        ExpandedClubKey clubs[EXP_CE_MAX_ENTRANTS];
        const uint32_t n=host->division_clubs(host->user,d->country,d->division,
                                              clubs,EXP_CE_MAX_ENTRANTS);
        const uint16_t year=(uint16_t)(first_year+1u);
        uint32_t k;
        if(n==d->clubs && edition_start_day(d,year,&start) &&
           (e=ed_new(d,year,start))!=NULL) {
            for(k=0;k<n;++k)
                e->entrants[k]=(ExpCeEntrant){clubs[k],EXP_CE_SRC_START_DIVISION,
                    0u,0u,(uint8_t)(k+1u),0u,0u,0};
            e->nentrants=n;
            e->state=EXP_CE_ED_PARTICIPANTS;
            ed_log("EDITION_PARTICIPANTS",e,
                   "first season ended before START: next season, START clubs");
            return 1;
        }
    }
    if(!edition_start_day(d,first_year,&start))start=0;
    if(!(e=ed_new(d,first_year,start)))return 0;
    ed_block(r,host,e,EXP_CE_BLOCK_DATA_MISSING,
             d->missing[0]?d->missing:
             "no first-edition fixtures (clubs/calendar mismatch)");
    return 1;
}
int ExpCe_BeginWorld(ExpandedUniversalRegistry *r,const ExpCeHost *host,
                     uint16_t world,uint16_t first_year)
{
    uint32_t i,k;
    if(!r)return 0;
    for(i=0u;i<s_npyramid;++i)for(k=0u;k<s_pyramid[i].nroutes;++k)
        if(!host || !host->club_ok || !host->club_ok(host->user,
            (ExpandedClubKey){world,s_pyramid[i].routes[k].club,EXP_PARTICIPANT_CLUB})) {fprintf(stderr,"[ce-engine] START_ROUTE_CLUB_UNKNOWN club=%lu:%lu\n",(unsigned long)(s_pyramid[i].routes[k].club>>16),(unsigned long)(s_pyramid[i].routes[k].club&65535u));return 0;}
    s_ce.world=world;
    for(i=0;i<s_ce.ndefs;++i) {
        const ExpCeDef *d=&s_ce.defs[i];
        ExpCeEdition *e;
        int32_t start=0;
        if(d->world!=world)continue;
        if(d->origin==EXP_CE_ORIGIN_LEAGUE) {
            /* catalog fixtures of the first edition: find their key */
            const ExpandedUniversalFixture *f=NULL;
            for(k=0;k<r->fixture_count;++k)
                if(r->fixtures[k].key.edition.competition.stable_competition==d->id) {
                    f=&r->fixtures[k];break;
                }
            if(d->native_graph && f){fprintf(stderr,"[ce-engine] START_DUPLICATE_CALENDAR def=%lu\n",(unsigned long)d->id);return 0;} /* not a fallback */
            if(!f) {
                if(!begin_league_without_fixtures(r,host,d,first_year)){fprintf(stderr,"[ce-engine] START_LEAGUE_FAILED def=%lu\n",(unsigned long)d->id);return 0;}
                continue;
            }
            if(ed_find(f->key.edition))continue;
            if(!(e=ed_new(d,first_year,f->key.edition.start_day)))return 0;
            e->key=f->key.edition;
            for(k=0;k<r->fixture_count;++k) {
                const ExpandedUniversalFixture *g=&r->fixtures[k];
                if(!ExpandedEditionKey_Equal(g->key.edition,e->key))continue;
                if(!entrant_has(e->entrants,e->nentrants,g->home) &&
                   e->nentrants<EXP_CE_MAX_ENTRANTS)
                    e->entrants[e->nentrants++]=(ExpCeEntrant){g->home,
                        EXP_CE_SRC_START_DIVISION,0u,0u,0u,0u,0u,0};
                if(!entrant_has(e->entrants,e->nentrants,g->away) &&
                   e->nentrants<EXP_CE_MAX_ENTRANTS)
                    e->entrants[e->nentrants++]=(ExpCeEntrant){g->away,
                        EXP_CE_SRC_START_DIVISION,0u,0u,0u,0u,0u,0};
            }
            e->state=EXP_CE_ED_SCHEDULED;e->phase=0u;e->phase_ready=1u;
            if(!edition_expiry_day(d,first_year,e->key.start_day,&e->expiry_day))
                e->expiry_day=e->key.start_day;
            {
                /* fixtures before START are not in the registry (catalog
                 * past_at_start): a round robin with fewer matches than
                 * n(n-1)/2 x meetings is a PARTIAL first edition */
                uint32_t have=0u;
                const uint32_t n=d->clubs,expect=n*(n-1u)/2u*d->phases[0].meetings+n*d->phases[0].extras.rounds/2u;
                for(k=0;k<r->fixture_count;++k)
                    if(ExpandedEditionKey_Equal(r->fixtures[k].key.edition,e->key))++have;
                if(have<expect) {
                    e->partial=1u;
                    fprintf(stderr,"[ce-engine] FIRST_EDITION_PARTIAL world=%u "
                        "competition=%lu fixtures=%lu expected=%lu reason=started-"
                        "before-career-START rollover=BLOCKED_UNTIL_REAL_RESULTS\n",
                        (unsigned)world,(unsigned long)d->id,(unsigned long)have,
                        (unsigned long)expect);
                }
            }
            if(d->missing[0])
                fprintf(stderr,"[ce-engine] LEAGUE_FIRST_EDITION_RUNS world=%u "
                    "competition=%lu note=%s (blocks only the rollover)\n",
                    (unsigned)world,(unsigned long)d->id,d->missing);
        } else {
            if(d->on_demand)continue;
            if(!d->first_year || d->first_year<first_year) {
                /* an edition before START: not part of this career */
                if(d->missing[0] || !d->first_year) {
                    if(!edition_start_day(d,first_year,&start))start=0;
                    if(!(e=ed_new(d,first_year,start)))return 0;
                    ed_block(r,host,e,EXP_CE_BLOCK_DATA_MISSING,
                             d->missing[0]?d->missing:"first edition undefined");
                }
                continue;
            }
            if(!edition_start_day(d,d->first_year,&start)) {
                if(!(e=ed_new(d,d->first_year,0)))return 0;
                ed_block(r,host,e,EXP_CE_BLOCK_DATA_MISSING,"start date");
                continue;
            }
            if(!(e=ed_new(d,d->first_year,start)))return 0;
            if(d->missing[0]){ed_block(r,host,e,EXP_CE_BLOCK_DATA_MISSING,d->missing);continue;}
            memcpy(e->entrants,d->first,(size_t)d->nfirst*sizeof *d->first);
            e->nentrants=d->nfirst;
            if(!e->nentrants && !d->first_from_sources)
                ed_block(r,host,e,EXP_CE_BLOCK_ENTRANTS,"first edition entrants");
        }
    }
    return 1;
}
int ExpCe_RulesForFixture(const ExpandedUniversalFixture *f,
                          ExpCeMatchRules *match,ExpCeTableRules *table)
{
    const ExpCeDef *d;
    uint32_t phase;
    if(!f || !(d=def_find(f->key.edition.competition.stable_competition)))return 0;
    phase=EXP_CE_STAGE_PHASE(f->key.stage);
    /* v310 league play-out (stage phase 7); v00.13.357: only for a league with a
     * play-out, since JSON competitions may now have 10 phases (EURO SF = 7) */
    if(phase==EXP_CE_PLAYOUT_PHASE && d->origin==EXP_CE_ORIGIN_LEAGUE && !d->native_graph) {
        if(!ExpCe_PlayoutActive(d) || f->competition_type!=d->type || !f->key.tie ||
           f->key.tie>ExpCe_PlayoutPairCount(d) || f->key.leg>=d->playout.match.legs)return 0;
        if(match)*match=d->playout.match;
        if(table)memset(table,0,sizeof *table);
        return 1;
    }
    /* integrity: the fixture's declared type must be its definition's */
    if(phase>=d->nphases || d->phases[phase].missing[0] ||
       f->competition_type!=d->type)return 0;
    if(match)*match=d->phases[phase].match;
    if(table)*table=d->phases[phase].table;
    return 1;
}
/* Validator/diagnostics: plan the round days of (definition, year, phase)
 * exactly as generate_phase does (no registry change). */
int ExpCe_PlanPhaseDays(const ExpCeDef *d,uint16_t year,uint32_t phase,
                        int32_t earliest,uint32_t rounds,int32_t *days)
{
    ExpCeEdition e;
    int32_t start=0;
    if(!d || phase>=d->nphases || !days || !edition_start_day(d,year,&start))
        return 0;
    memset(&e,0,sizeof e);
    e.key.start_day=start;e.year=year;
    s_busy_n=0u;
    return plan_phase_days_ex(d,&e,&d->phases[phase],earliest,rounds,days);
}
/* 04/12/2026 (user): the day of the first match of an edition not drawn yet. */
int ExpCe_FirstMatchDay(const ExpCeDef *d,uint16_t year,int32_t *day)
{
    int32_t days[256];
    uint32_t n=1u;
    if(!d || !day || !d->nphases)return 0;
    if(d->phases[0].ndays && year==d->first_year)n=d->phases[0].ndays;
    if(n>256u || !ExpCe_PlanPhaseDays(d,year,0u,0,n,days))return 0;
    *day=days[0];
    return 1;
}
/* First date of an exact phase. Prefer actual materialised fixtures. For
 * relative phases require a real anchor, not the competition's first day.
 * Only certified explicit dates or the same CE planning template are used. */
int ExpCe_PhaseFirstMatchDay(const ExpandedUniversalRegistry *r,ExpandedEditionKey key,
                             uint32_t phase,int32_t *day)
{
    const ExpCeDef *d=def_find(key.competition.stable_competition);
    const ExpCeEdition *ed=ExpCe_Edition(key);
    const ExpCePhaseDef *p;
    int32_t first=INT32_MAX,earliest=key.start_day,days[256];
    uint32_t n=1u;
    if(!r || !d || !ed || !day || r->world!=key.competition.world ||
       d->world!=key.competition.world || r->recovery_required)return 0;
    if(phase==EXP_CE_PLAYOUT_PHASE && d->origin==EXP_CE_ORIGIN_LEAGUE && !d->native_graph) {
        if(!ExpCe_PlayoutActive(d))return 0;
        p=&d->playout;
    } else {
        if(phase>=d->nphases)return 0;
        p=&d->phases[phase];
    }
    for(uint32_t i=0u;i<r->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        if(ExpandedEditionKey_Equal(f->key.edition,key) &&
           EXP_CE_STAGE_PHASE(f->key.stage)==phase && f->day_index<first)first=f->day_index;
    }
    if(first!=INT32_MAX){*day=first;return 1;}
    if(ed->block || ed->state>=EXP_CE_ED_COMPLETED || p->missing[0] || d->missing[0])return 0;
    if(p==&d->playout) {
        int32_t anchor=stage_last_day(r,key,0u);
        if(ed->partial || ExpCe_PlayoutSkipped(r,d,ed) ||
           anchor==INT32_MIN || !p->nrel || p->nrel!=p->match.legs)return 0;
        *day=anchor+(int32_t)p->rel[0];return 1;
    }
    if(phase==0u && d->ranked_groups && d->ranked_rel_n) {
        int32_t anchor=INT32_MIN;
        for(uint32_t i=0u;i<d->ranked_groups;++i) {
            const ExpCeEdition *src=NULL;
            if(ranked_source(d,ed,d->ranked_leagues[i],&src)!=1)return 0;
            int32_t a=stage_last_day(r,src->key,0u);
            if(a==INT32_MIN)return 0;
            if(a>anchor)anchor=a;
        }
        if(anchor==INT32_MIN)return 0;
        *day=anchor+(int32_t)d->ranked_rel[0];return 1;
    }
    if(p->nrel) {
        int32_t anchor;
        if(p->rel_anchor>=phase || p->nrel!=p->match.legs)return 0;
        anchor=stage_last_day(r,key,p->rel_anchor);
        if(anchor==INT32_MIN)return 0;
        *day=anchor+(int32_t)p->rel[0];return 1;
    }
    if(phase>0u) {
        const int32_t last=prior_block_last_day(r,d,key,phase);
        if(last!=INT32_MIN && last+1+(int32_t)p->window.rest>earliest)
            earliest=last+1+(int32_t)p->window.rest;
    }
    if(ed->year==d->first_year && p->ntie_days) {
        for(uint32_t i=0u;i<p->ntie_days;++i)
            if(p->tie_days[i]<first)first=p->tie_days[i];
        if(first==INT32_MAX || first<earliest)return 0;
        *day=first;return 1;
    }
    if(ed->year==d->first_year && p->ndays)n=p->ndays;
    else if(p->kind==EXP_CE_PHASE_KNOCKOUT)n=p->match.legs;
    if(!n || n>256u || !ExpCe_PlanPhaseDays(d,ed->year,phase,earliest,n,days))return 0;
    *day=days[0];return 1;
}
int ExpCe_FixturePhase(const ExpandedUniversalFixture *f,uint8_t *kind,
                       uint8_t *meetings)
{
    const ExpCeDef *d;
    uint32_t phase;
    if(!f || !(d=def_find(f->key.edition.competition.stable_competition)))return 0;
    phase=EXP_CE_STAGE_PHASE(f->key.stage);
    if(phase==EXP_CE_PLAYOUT_PHASE && ExpCe_PlayoutActive(d)) {
        if(kind)*kind=EXP_CE_PHASE_KNOCKOUT;
        if(meetings)*meetings=d->playout.match.legs;
        return 1;
    }
    if(phase>=d->nphases)return 0;
    if(kind)*kind=d->phases[phase].kind;
    if(meetings)*meetings=d->phases[phase].meetings;
    return 1;
}
int ExpCe_FixtureNeutral(const ExpandedUniversalFixture *f)
{
    const ExpCeDef *d;
    uint32_t phase;
    if(!f || !(d=def_find(f->key.edition.competition.stable_competition)))return 0;
    phase=EXP_CE_STAGE_PHASE(f->key.stage);
    return phase<d->nphases && d->phases[phase].neutral;
}
int ExpCe_FixtureFifa(const ExpandedUniversalFixture *f,int *importance,int *protect)
{
    const ExpCeDef *d;
    const ExpCeEdition *e;
    const ExpCePhaseDef *ph;
    uint32_t phase;
    if(!f || f->key.edition.competition.world!=WORLD_2627 ||
       f->home.kind!=EXP_PARTICIPANT_NATIONAL || f->away.kind!=EXP_PARTICIPANT_NATIONAL ||
       !(d=def_find(f->key.edition.competition.stable_competition)))return 0;
    phase=EXP_CE_STAGE_PHASE(f->key.stage);
    if(phase>=d->nphases)return 0;
    e=ExpCe_Edition(f->key.edition);
    if(e && e->participant_kind!=EXP_PARTICIPANT_NATIONAL)return 0;
    ph=&d->phases[phase];
    if(!ph->fifa_importance)return 0;
    if(importance)*importance=ph->fifa_importance;
    if(protect)*protect=ph->fifa_protect==1u ||
        (ph->fifa_protect==0u && ph->kind==EXP_CE_PHASE_KNOCKOUT && ph->fifa_importance>=35u);
    return 1;
}
/* CE-derived competition name of a fixture (readers: calendar, viewers).
 * 1 ok, 0 unknown competition (the caller keeps a neutral label). */
int ExpCe_FixtureCompetitionName(const ExpandedUniversalFixture *f,
                                 char *out,size_t n)
{
    const ExpCeDef *d;
    if(!f || !out || !n || !(d=def_find(f->key.edition.competition.stable_competition)) ||
       !d->name[0])return 0;
    snprintf(out,n,"%s",d->name);
    return 1;
}
int ExpCe_TableRules(ExpandedEditionKey edition,uint32_t stage,
                     ExpCeTableRules *table)
{
    const ExpCeDef *d=def_find(edition.competition.stable_competition);
    const uint32_t phase=EXP_CE_STAGE_PHASE(stage);
    if(!d || !table || phase>=d->nphases ||
       d->phases[phase].kind!=EXP_CE_PHASE_TABLE ||
       EXP_CE_STAGE_GROUP(stage)==EXP_CE_CROSS_GROUP)return 0;
    *table=d->phases[phase].table;
    return ExpCeRules_ValidateTable(table,NULL);
}

int ExpCe_FixtureTableStages(const ExpandedUniversalFixture *f,
                             uint32_t *home_stage,uint32_t *away_stage)
{
    const ExpCeDef *d;
    const ExpCeEdition *e;
    const ExpCePhaseDef *p;
    const CeJoint *j;
    uint32_t phase,group,h=0u,a=0u,i,counts[2]={0};
    if(!f || !home_stage || !away_stage || home_stage==away_stage ||
       !(d=def_find(f->key.edition.competition.stable_competition)) ||
       d->world!=f->key.edition.competition.world || f->competition_type!=d->type ||
       ExpandedClubKey_Equal(f->home,f->away))return 0;
    phase=EXP_CE_STAGE_PHASE(f->key.stage);group=EXP_CE_STAGE_GROUP(f->key.stage);
    if(phase>=d->nphases || (p=&d->phases[phase])->kind!=EXP_CE_PHASE_TABLE ||
       p->missing[0])return 0;
    if(group!=EXP_CE_CROSS_GROUP) {
        if(!group || group>p->groups)return 0;
        *home_stage=*away_stage=f->key.stage;return 1;
    }
    /* Joint phases are restricted to phase zero with durable LISTED groups. */
    if(phase || !(j=joint_find(p->joint_rounds)) ||
       !(e=ed_find(f->key.edition)) || e->def_id!=d->id ||
       e->nentrants!=2u*j->size)return 0;
    for(i=0u;i<e->nentrants;++i) {
        const ExpCeEntrant *x=&e->entrants[i];
        if(x->join_phase || x->group<1u || x->group>2u ||
           x->club.world!=d->world || x->club.kind!=e->participant_kind)return 0;
        ++counts[x->group-1u];
        if(ExpandedClubKey_Equal(x->club,f->home)){if(h)return 0;h=x->group;}
        if(ExpandedClubKey_Equal(x->club,f->away)){if(a)return 0;a=x->group;}
    }
    if(!h || !a || h==a || counts[0]!=j->size || counts[1]!=j->size)return 0;
    *home_stage=EXP_CE_STAGE(phase,h);*away_stage=EXP_CE_STAGE(phase,a);
    return 1;
}

/* ------------------------------------------------------------------ */
/* JSON definitions (ce_competitions.json)                              */
/* ------------------------------------------------------------------ */
static int json_str(const char *j,int l,const char *path,char *out,size_t n)
{
    return mjson_get_string(j,l,path,out,(int)n)>0;
}
static int parse_md(const char *t,uint8_t *m,uint8_t *d)
{
    unsigned a,b;
    if(!t || strlen(t)!=5u || t[2]!='-' ||
       sscanf(t,"%2u-%2u",&a,&b)!=2 || a<1u || a>12u || b<1u || b>31u)return 0;
    *m=(uint8_t)a;*d=(uint8_t)b;
    return 1;
}
static int parse_weekdays(const char *t,uint8_t *mask)
{
    static const char names[7][4]={"MON","TUE","WED","THU","FRI","SAT","SUN"};
    uint8_t out=0u;
    if(!t || !mask)return 0;
    if(!*t){*mask=0u;return 1;}
    for(;;) {
        int i,f=-1;
        for(i=0;i<7;++i)if(strncmp(t,names[i],3)==0)f=i;
        if(f<0 || (out&(1u<<f)))return 0;
        out=(uint8_t)(out|(1u<<f));t+=3;
        if(!*t)break;
        if(*t!=',')return 0;
        ++t;
    }
    *mask=out;
    return 1;
}
static int parse_window(const char *j,int l,ExpCeWindow *w,char *why,size_t wl)
{
    char t[40];
    double v=0;
    memset(w,0,sizeof *w);
    if(!json_str(j,l,"$.first",t,sizeof t) || !parse_md(t,&w->first_m,&w->first_d) ||
       !json_str(j,l,"$.last",t,sizeof t) || !parse_md(t,&w->last_m,&w->last_d)) {
        snprintf(why,wl,"window.first/last MM-DD");return 0;
    }
    if(!json_str(j,l,"$.weekdays",t,sizeof t) || !parse_weekdays(t,&w->weekdays) ||
       !w->weekdays) {snprintf(why,wl,"window.weekdays");return 0;}
    if(json_str(j,l,"$.extra_weekdays",t,sizeof t) &&
       !parse_weekdays(t,&w->extra_weekdays)) {
        snprintf(why,wl,"window.extra_weekdays");return 0;
    }
    if(mjson_get_number(j,l,"$.rest",&v)>0) {
        if(v<0 || v>14){snprintf(why,wl,"window.rest 0..14");return 0;}
        w->rest=(uint8_t)v;
    }
    if(mjson_get_number(j,l,"$.last_year_offset",&v)>0) {
        if(v<0 || v>2){snprintf(why,wl,"window.last_year_offset 0..2");return 0;}
        w->last_year_offset=(uint8_t)v;
    }
    {   /* v00.13.354: default FIFA windows (user rule 27/11/2026: every club
         * competition stops when the national teams play); "" = none */
        char it[48];
        const int il=mjson_get_string(j,l,"$.international_breaks",it,(int)sizeof it);
        w->intl=EXP_INTL_INHERIT;   /* absent: league finals inherit the league row, others none */
        if(il==0)w->intl=0u;
        else if(il>0 && !ExpIntl_ParseMask(it,&w->intl)) {
            snprintf(why,wl,"window.international_breaks");return 0;
        }
        /* v00.13.360 "play_in":"FIFA": the rounds are dated inside those windows */
        if(mjson_get_string(j,l,"$.play_in",it,(int)sizeof it)>0 && !ExpIntl_ParseMask(it,&w->play_in)) {
            snprintf(why,wl,"window.play_in");return 0;
        }
    }
    return 1;
}
static int parse_club(const char *t,uint16_t world,ExpandedClubKey *k)
{
    unsigned c,o;
    /* "country:slot" stable world-pack key (same as CE club keys) */
    if(!t || sscanf(t,"%u:%u",&c,&o)!=2 || c>255u || !o || o>65535u)return 0;
    k->world=world;k->stable_club=((uint32_t)c<<16)|o;
    return 1;
}
/* Opt-in historical club tie. A complete single-leg SOURCES phase at
 * the first START is required. Existing national historical data uses
 * the old representation and never enters this branch. */
static int parse_start_ko(const char *x,int len,const ExpCeDef *d,ExpCeHist *h)
{
    const ExpCePhaseDef *p;
    const char *o=NULL;int ol=0,flag=0;
    ExpandedClubKey a={0},b={0};
    char key[24];
    double v=0;
    int32_t cutoff,start;
    uint32_t q;
    if(d->world!=WORLD_2627 || d->origin!=EXP_CE_ORIGIN_JSON ||
       !d->first_year || d->first_from_sources || !d->nfirst ||
       mjson_get_number(x,len,"$.year",&v)<=0 || v!=d->first_year ||
       mjson_get_number(x,len,"$.phase",&v)<=0 || v<1 || v>d->nphases || v!=(uint32_t)v)return 0;
    h->year=d->first_year;h->phase=(uint8_t)((uint32_t)v-1u);
    p=&d->phases[h->phase];
    {   const uint32_t legs=phase_legs_year(d,p,h->year);
    /* SOURCES ties, or a draw whose real first-season pairs are listed */
    if(p->kind!=EXP_CE_PHASE_KNOCKOUT ||
       (p->pairing!=EXP_CE_PAIR_SOURCES && !(p->pairing==EXP_CE_PAIR_DRAW && p->nfixed_pairs)) ||
       legs<1u || legs>2u || p->byes ||
       (p->parallel && (!p->entry_only || p->pairing!=EXP_CE_PAIR_DRAW)) ||
       mjson_get_number(x,len,"$.tie",&v)<=0 || v<1 ||
       v>(p->pairing==EXP_CE_PAIR_DRAW?p->nfixed_pairs:p->nties) || v!=(uint32_t)v)return 0;
    h->start_ko_tie=(uint16_t)v;
    if(legs==2u) {
        if(mjson_get_number(x,len,"$.leg",&v)<=0 || (v!=1 && v!=2))return 0;
        h->start_leg=(uint8_t)((uint32_t)v-1u);
    }
    if(!ExpandedWorld_DateToIndex((ExpandedWorldDate){h->year,7u,1u},&cutoff) ||
       !edition_start_day(d,h->year,&start) || !ExpCeHistory_DateOf(x,len,"$.date",&h->day) ||
       h->day<start || h->day>=cutoff ||
       mjson_get_bool(x,len,"$.pre_start",&flag)<=0 || !flag ||
       !json_str(x,len,"$.home",key,sizeof key) || !parse_club(key,d->world,&a) ||
       !json_str(x,len,"$.away",key,sizeof key) || !parse_club(key,d->world,&b) ||
       a.stable_club==b.stable_club)return 0;
    {uint32_t found=0u;
     for(q=0u;q<d->nfirst;++q) {
         if(p->entry_only && d->first[q].join_phase!=h->phase)continue;
         if(ExpandedClubKey_Equal(d->first[q].club,a))found|=1u;
         if(ExpandedClubKey_Equal(d->first[q].club,b))found|=2u;
     }
     if(found!=3u)return 0;}
    h->home=a.stable_club;h->away=b.stable_club;
    if(mjson_get_number(x,len,"$.hg",&v)<=0 || v<0 || v>31 || v!=(uint32_t)v)return 0;
    h->hg=(uint16_t)v;
    if(mjson_get_number(x,len,"$.ag",&v)<=0 || v<0 || v>31 || v!=(uint32_t)v)return 0;
    h->ag=(uint16_t)v;
    h->flags=EXP_CE_SCORE_START_HISTORY|EXP_CE_SCORE_HISTORICAL|EXP_CE_SCORE_HISTORICAL_PRE;
    flag=0;
    if(mjson_find(x,len,"$.et",&o,&ol)!=MJSON_TOK_INVALID) {
        if(mjson_get_bool(x,len,"$.et",&flag)<=0 || (flag && !p->match.extra_time))return 0;
        if(flag)h->flags|=EXP_CE_SCORE_EXTRA_TIME;
    }
    if(mjson_find(x,len,"$.pens",&o,&ol)!=MJSON_TOK_INVALID) {
        if(!p->match.penalties || (legs==1u?h->hg!=h->ag:!h->start_leg) ||
           mjson_get_number(x,len,"$.pens[0]",&v)<=0 || v<0 || v>99 || v!=(uint32_t)v)return 0;
        h->ph=(uint16_t)v;
        if(mjson_get_number(x,len,"$.pens[1]",&v)<=0 || v<0 || v>99 || v!=(uint32_t)v ||
           h->ph==(uint16_t)v)return 0;
        h->pa=(uint16_t)v;h->flags|=EXP_CE_SCORE_PENALTIES;
        if(p->match.extra_time && !(h->flags&EXP_CE_SCORE_EXTRA_TIME))return 0;
    } else if(legs==1u && h->hg==h->ag)return 0;
    for(q=0u;q<s_nhist;++q)if(s_hist[q].def==d->id && s_hist[q].year==h->year &&
       s_hist[q].phase==h->phase && s_hist[q].start_ko_tie==h->start_ko_tie && s_hist[q].start_leg==h->start_leg)return 0;
    return 1;
    }
}

static const struct {const char *n;uint8_t v;} k_pairings[]={
    {"LISTED",EXP_CE_PAIR_LISTED},{"SEEDED",EXP_CE_PAIR_SEEDED},
    {"CROSS_GROUPS",EXP_CE_PAIR_CROSS_GROUPS},{"BRACKET",EXP_CE_PAIR_BRACKET},
    {"DRAW",EXP_CE_PAIR_DRAW},{"POTS",EXP_CE_PAIR_POTS},
    {"RESEED_TABLE",EXP_CE_PAIR_RESEED_TABLE},{"GROUP_TABLE",EXP_CE_PAIR_GROUP_TABLE},{"SOURCES",EXP_CE_PAIR_SOURCES},
    {"WINNERS_RUNNERS_DRAW",EXP_CE_PAIR_WINNERS_RUNNERS_DRAW},{"POT_PAIRS",EXP_CE_PAIR_POT_PAIRS},
    {"BANDED_POTS",EXP_CE_PAIR_BANDED_POTS},{"CONSTRAINED_POTS",EXP_CE_PAIR_CONSTRAINED_POTS},
    {"ALLOCATION",EXP_CE_PAIR_ALLOCATION},{"HISTORICAL",EXP_CE_PAIR_HISTORICAL}};
static int parse_calendar_rules(const char *o,int ol,ExpCePhaseDef *ph,char *why,size_t wl)
{
    if(ph->kind!=EXP_CE_PHASE_TABLE){snprintf(why,wl,"calendar: TABLE phase only");return 0;}
    return ExpCal_Parse(o,ol,ph->has_window?ph->window.weekdays:0u,&ph->cal,why,wl);
}
/* v00.13.357 "constrained_draw" of a TABLE phase (CONSTRAINED_POTS) */
static int s_gs_clubs;   /* the spec being parsed declares later_editions_only: its lists name clubs */
static int gs_nation(const char *s,int len,uint32_t *out)
{
    char b[16];unsigned f=0,o=0;
    if(len<5 || len>=(int)sizeof b)return 0;
    memcpy(b,s+1,(size_t)len-2u);b[len-2]=0;
    if(sscanf(b,"%u:%u",&f,&o)!=2)return 0;
    if(f>=80u && f<=85u && o<=255u) {
        *out=ExpandedNationalKey(0u,(uint16_t)((f<<8)|o)).stable_club;
        return 1;
    }
    /* a club "country:slot" (v00.13.462: group draws of league tournaments, e.g. Uruguay Segunda Competencia) */
    if(!s_gs_clubs || f>255u || !o || o>65535u)return 0;
    *out=((uint32_t)f<<16)|o;
    return 1;
}
/* array of "file:ord" -> ids; returns count or -1 */
static int gs_list(const char *a,int al,uint32_t *ids,unsigned cap)
{
    int off=0,k,kl,v,vl,t;unsigned n=0;
    while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0) {
        if(t!=MJSON_TOK_STRING || n>=cap || !gs_nation(a+v,vl,&ids[n]))return -1;
        ++n;
    }
    return (int)n;
}
static uint32_t gs_groups_mask(const char *a,int al)
{
    int off=0,k,kl,v,vl,t;uint32_t m=0;
    while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0) {
        double x=0;
        if(t==MJSON_TOK_NUMBER && mjson_get_number(a+v,vl,"$",&x)>0 && x>=1 && x<=EXP_CE_MAX_GROUPS)
            m|=1u<<((unsigned)x-1u);
    }
    return m;
}
static int gs_template(const char *a,int al,ExpCeGroupSpec *g,unsigned tt)
{
    int ro=0,rk,rkl,rv,rvl,rt;
    while((ro=mjson_next(a,al,ro,&rk,&rkl,&rv,&rvl,&rt))>0) {
        int mo=0,mk,mkl,mv,mvl,mt;uint8_t nm=0,used[16]={0};
        if(rt!=MJSON_TOK_ARRAY || g->tpl_nr[tt]>=16u)return 0;
        while((mo=mjson_next(a+rv,rvl,mo,&mk,&mkl,&mv,&mvl,&mt))>0) {
            double h=-1,w=-1;
            if(mt!=MJSON_TOK_ARRAY || nm>=8u ||
               mjson_get_number(a+rv+mv,mvl,"$[0]",&h)<=0 || mjson_get_number(a+rv+mv,mvl,"$[1]",&w)<=0 ||
               h<0 || w<0 || h>15 || w>15 || h==w || used[(int)h] || used[(int)w])return 0;
            used[(int)h]=used[(int)w]=1u;
            g->tpl[tt][g->tpl_nr[tt]][nm][0]=(uint8_t)h;g->tpl[tt][g->tpl_nr[tt]][nm][1]=(uint8_t)w;++nm;
        }
        if(!nm || (g->tpl_nr[tt] && nm!=g->tpl_nm[tt]))return 0;
        g->tpl_nm[tt]=nm;++g->tpl_nr[tt];
    }
    return g->tpl_nr[tt]>0;
}
static int parse_gspec_inner(const char *o,int ol,ExpCePhaseDef *ph);
static int parse_gspec(const char *o,int ol,ExpCePhaseDef *ph)
{
    int b=0,r;
    const uint32_t idx=s_ngspec;
    s_gs_clubs=(mjson_get_bool(o,ol,"$.later_editions_only",&b)>0 && b);
    r=parse_gspec_inner(o,ol,ph);
    if(r && s_ngspec==idx+1u && idx<EXP_CE_GSPEC_MAX)s_gspec_later[idx]=(uint8_t)(s_gs_clubs!=0);
    s_gs_clubs=0;
    return r;
}
static int parse_gspec_inner(const char *o,int ol,ExpCePhaseDef *ph)
{
    ExpCeGroupSpec *g;
    const char *a=NULL;int al=0,off,k,kl,v,vl,t;
    double x=0;
    unsigned i,tot=0,pots=0;
#define GSF(m) do{snprintf(ph->missing,sizeof ph->missing,"constrained_draw.%s",m);return 0;}while(0)
    if(s_ngspec>=EXP_CE_GSPEC_MAX)GSF("too many specs");
    g=&s_gspec[s_ngspec];memset(g,0,sizeof *g);
    if(mjson_find(o,ol,"$.group_sizes",&a,&al)!=MJSON_TOK_ARRAY)GSF("group_sizes");
    off=0;while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0) {
        if(g->ngroups>=EXP_CE_MAX_GROUPS || mjson_get_number(a+v,vl,"$",&x)<=0 || x<2 || x>16)GSF("group_sizes");
        g->size[g->ngroups]=(uint8_t)x;g->draw.group_size[g->ngroups]=(uint8_t)x;tot+=(unsigned)x;++g->ngroups;
    }
    if(g->ngroups!=ph->groups)GSF("group_sizes count != groups");
    g->draw.ngroups=g->ngroups;
    if(mjson_find(o,ol,"$.pots",&a,&al)!=MJSON_TOK_ARRAY)GSF("pots");
    off=0;while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0) {
        if(pots>=EXP_DRAW_MAX_POTS || mjson_get_number(a+v,vl,"$",&x)<=0 || x<1 || x>64)GSF("pots");
        g->pot_size[pots++]=(uint8_t)x;
    }
    g->draw.npots=(uint8_t)pots;
    {   unsigned s2=0;for(i=0;i<pots;++i)s2+=g->pot_size[i];if(s2!=tot)GSF("pots sum != places");}
    if(mjson_find(o,ol,"$.pot_groups",&a,&al)==MJSON_TOK_ARRAY) {
        off=0;i=0;while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0 && i<pots)
            g->draw.pot_groups[i++]=t==MJSON_TOK_ARRAY?gs_groups_mask(a+v,vl):0u;
    }
    if(mjson_get_number(o,ol,"$.pot_max_per_group",&x)>0 && x>=1 && x<=8)g->draw.pot_max=(uint8_t)x;
    {   int b=0;if(mjson_get_bool(o,ol,"$.pot1_automatic",&b)>0)g->pot1_auto=(uint8_t)(b!=0);
}
    {   int b=0;if(mjson_get_bool(o,ol,"$.one_per_pot",&b)>0)g->draw.one_per_pot=(uint8_t)(b!=0);
        b=0;if(mjson_get_bool(o,ol,"$.committed_last",&b)>0)g->committed_last=(uint8_t)(b!=0);}
    if(mjson_find(o,ol,"$.separate",&a,&al)==MJSON_TOK_ARRAY) {
        off=0;while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0) {
            int c;
            if(g->draw.nsep>=EXP_DRAW_MAX_SETS || (c=gs_list(a+v,vl,g->draw.sep[g->draw.nsep],EXP_DRAW_MAX_SETSZ))<2)GSF("separate");
            g->draw.sep_n[g->draw.nsep++]=(uint8_t)c;
        }
    }
    if(mjson_find(o,ol,"$.prohibited",&a,&al)==MJSON_TOK_ARRAY) {
        off=0;while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0) {
            if(g->draw.nproh>=EXP_DRAW_MAX_PAIRS || gs_list(a+v,vl,g->draw.proh[g->draw.nproh],2u)!=2)GSF("prohibited");
            ++g->draw.nproh;
        }
    }
    if(mjson_find(o,ol,"$.max_per_group",&a,&al)==MJSON_TOK_ARRAY) {
        off=0;while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0) {
            const char *ta=NULL;int tl=0,c;
            int ev=0;
            if(g->draw.nmax>=EXP_DRAW_MAX_SETS || mjson_find(a+v,vl,"$.teams",&ta,&tl)!=MJSON_TOK_ARRAY ||
               (c=gs_list(ta,tl,g->draw.maxset[g->draw.nmax],EXP_DRAW_MAX_SETSZ))<1)GSF("max_per_group");
            /* "even": true = the members present are split as evenly as possible between the groups (limit set per edition) */
            if(mjson_get_bool(a+v,vl,"$.even",&ev)>0 && ev)x=255;
            else if(mjson_get_number(a+v,vl,"$.max",&x)<=0 || x<1 || x>16)GSF("max_per_group");
            g->draw.max_n[g->draw.nmax]=(uint8_t)c;g->draw.max_v[g->draw.nmax++]=(uint8_t)x;
        }
    }
    if(mjson_find(o,ol,"$.max_pairs_per_group",&a,&al)==MJSON_TOK_OBJECT) {
        const char *pa=NULL;int pl=0;
        if(mjson_find(a,al,"$.pairs",&pa,&pl)!=MJSON_TOK_ARRAY ||
           mjson_get_number(a,al,"$.max",&x)<=0 || x<0 || x>8)GSF("max_pairs_per_group");
        g->draw.pairmax_v=(uint8_t)x;
        off=0;while((off=mjson_next(pa,pl,off,&k,&kl,&v,&vl,&t))>0) {
            if(g->draw.npairmax>=EXP_DRAW_MAX_PAIRS || gs_list(pa+v,vl,g->draw.pairs[g->draw.npairmax],2u)!=2)GSF("max_pairs_per_group.pairs");
            ++g->draw.npairmax;
        }
    }
    g->win_tag=1u;g->lose_tag=2u;g->commit_tag=2u;
    if(mjson_find(o,ol,"$.placeholders",&a,&al)==MJSON_TOK_ARRAY) {
        off=0;while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0) {
            double c=0,p=0,ti=0;
            if(g->nph>=EXP_CE_PH_MAX || mjson_get_number(a+v,vl,"$.competition",&c)<=0 ||
               mjson_get_number(a+v,vl,"$.phase",&p)<=0 || p<1 || p>EXP_CE_MAX_PHASES ||
               mjson_get_number(a+v,vl,"$.tie",&ti)<=0 || ti<1 || ti>32)GSF("placeholders");
            g->ph_comp[g->nph]=(uint32_t)c;g->ph_phase[g->nph]=(uint8_t)(p-1);g->ph_tie[g->nph]=(uint8_t)ti;++g->nph;
        }
    }
    if(mjson_find(o,ol,"$.committed",&a,&al)==MJSON_TOK_ARRAY) {
        off=0;while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0) {
            double c=0,p=0;
            if(g->ncommit>=4u || mjson_get_number(a+v,vl,"$.competition",&c)<=0 ||
               mjson_get_number(a+v,vl,"$.phase",&p)<=0 || p<1 || p>EXP_CE_MAX_PHASES)GSF("committed");
            g->commit_comp[g->ncommit]=(uint32_t)c;g->commit_phase[g->ncommit++]=(uint8_t)(p-1);
        }
    }
    if(g->nph) {   /* WIN placeholders: allowed groups, one per group */
        ExpDrawTagRule *r=&g->draw.tag[g->draw.ntag++];
        r->tag=g->win_tag;r->max=1u;r->size=0u;
        if(mjson_find(o,ol,"$.win_groups",&a,&al)==MJSON_TOK_ARRAY)r->allowed_groups=gs_groups_mask(a,al);
    }
    if(mjson_find(o,ol,"$.committed_max_in_size",&a,&al)==MJSON_TOK_OBJECT) {
        ExpDrawTagRule *r=&g->draw.tag[g->draw.ntag++];
        double sz=0,mx=0;
        if(mjson_get_number(a,al,"$.size",&sz)<=0 || mjson_get_number(a,al,"$.max",&mx)<=0)GSF("committed_max_in_size");
        r->tag=g->commit_tag;r->size=(uint8_t)sz;r->max=(uint8_t)mx;
    }
    if(mjson_find(o,ol,"$.round_templates",&a,&al)==MJSON_TOK_ARRAY) {
        off=0;while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0) {
            const char *ra=NULL;int rl=0;double sz=0,fr=1;
            if(g->ntpl>=3u || mjson_get_number(a+v,vl,"$.size",&sz)<=0 ||
               mjson_find(a+v,vl,"$.rounds",&ra,&rl)!=MJSON_TOK_ARRAY)GSF("round_templates");
            (void)mjson_get_number(a+v,vl,"$.from_round",&fr);
            if(fr<1 || fr>16)GSF("round_templates.from_round");
            g->tpl_size[g->ntpl]=(uint8_t)sz;g->tpl_off[g->ntpl]=(uint8_t)(fr-1);
            if(!gs_template(ra,rl,g,g->ntpl))GSF("round_templates.rounds");
            ++g->ntpl;
        }
    }
    if(mjson_find(o,ol,"$.pot1_mandatory",&a,&al)==MJSON_TOK_ARRAY){int c=gs_list(a,al,g->mand,4u);if(c<0)GSF("pot1_mandatory");g->nmand=(uint8_t)c;}
    if(mjson_find(o,ol,"$.pot1_best_of",&a,&al)==MJSON_TOK_ARRAY){int c=gs_list(a,al,g->best,4u);if(c<0)GSF("pot1_best_of");g->nbest=(uint8_t)c;}
    if(mjson_get_number(o,ol,"$.slot1_pot",&x)>0 && x>=1 && x<=8)g->slot1_pot=(uint8_t)x;
    if(mjson_find(o,ol,"$.fixed",&a,&al)==MJSON_TOK_ARRAY) {
        off=0;while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0) {
            const char *ta=NULL;int tl=0;double gg=0,ss=0;
            if(g->nfixed>=8u || mjson_find(a+v,vl,"$.team",&ta,&tl)!=MJSON_TOK_STRING ||
               !gs_nation(ta,tl,&g->fixed_team[g->nfixed]) || mjson_get_number(a+v,vl,"$.group",&gg)<=0 ||
               mjson_get_number(a+v,vl,"$.slot",&ss)<=0 || gg<1 || gg>g->ngroups || ss<1 || ss>16)GSF("fixed");
            g->fixed_group[g->nfixed]=(uint8_t)(gg-1);g->fixed_slot[g->nfixed]=(uint8_t)(ss-1);++g->nfixed;
        }
    }
    if(mjson_find(o,ol,"$.first_edition_match_days",&a,&al)==MJSON_TOK_ARRAY) {
        /* per group: per round: one date per match */
        unsigned gi2=0;
        off=0;while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0 && gi2<g->ngroups) {
            int ro=0,rk,rkl,rv,rvl,rt;unsigned r2=0;
            while((ro=mjson_next(a+v,vl,ro,&rk,&rkl,&rv,&rvl,&rt))>0 && r2<8u) {
                int mo=0,mk,mkl,mv,mvl,mt;unsigned m2=0;
                while((mo=mjson_next(a+v+rv,rvl,mo,&mk,&mkl,&mv,&mvl,&mt))>0 && m2<4u) {
                    char dt2[16];unsigned y,mo2,dd;int32_t idx=0;
                    if(mt!=MJSON_TOK_STRING || mvl!=12)GSF("first_edition_match_days");
                    memcpy(dt2,a+v+rv+mv+1,10u);dt2[10]=0;
                    if(sscanf(dt2,"%4u-%2u-%2u",&y,&mo2,&dd)!=3 ||
                       !ExpandedWorld_DateToIndex((ExpandedWorldDate){(uint16_t)y,(uint8_t)mo2,(uint8_t)dd},&idx))GSF("first_edition_match_days date");
                    g->match_day[gi2][r2][m2++]=idx;
                }
                ++r2;
            }
            ++gi2;
        }
        g->has_match_days=1u;
    }
    {   char dt[16];
        if(json_str(o,ol,"$.early_draw",dt,sizeof dt)) {   /* v00.13.358 */
            unsigned y,m,dd;int32_t idx=0;
            if(sscanf(dt,"%4u-%2u-%2u",&y,&m,&dd)!=3 ||
               !ExpandedWorld_DateToIndex((ExpandedWorldDate){(uint16_t)y,(uint8_t)m,(uint8_t)dd},&idx))GSF("early_draw");
            g->early_day=idx;
        }
        if(mjson_get_number(o,ol,"$.placeholder_pot",&x)>0 && x>=1 && x<=8)g->placeholder_pot=(uint8_t)x;
    }
    {   char dt[16];
        if(json_str(o,ol,"$.first_edition_draw",dt,sizeof dt)) {
            unsigned y,m,dd;int32_t idx=0;
            if(sscanf(dt,"%4u-%2u-%2u",&y,&m,&dd)!=3 ||
               !ExpandedWorld_DateToIndex((ExpandedWorldDate){(uint16_t)y,(uint8_t)m,(uint8_t)dd},&idx))GSF("first_edition_draw");
            ph->draw_day=idx;
        }
    }
#undef GSF
    ph->gspec=(uint8_t)(++s_ngspec);
    return 1;
}
/* v00.13.359 "player_discipline":{"red_matches":1,"rules":[{"phases":[1,4],"thresholds":[3,5],
 * "each_after":5},...],"resets":[{"enter_phase":2,"clear_yellows":true,"clear_yellow_suspensions":false}]}
 * (phases 1-based in JSON) */
static int parse_pdisc(const char *o,int ol,ExpCeDef *d)
{
    const char *a=NULL;int al=0,off=0,k,kl,v,vl,t;
    double x=0;
    if(mjson_get_number(o,ol,"$.red_matches",&x)>0 && x>=1 && x<=10)d->pd_red_matches=(uint8_t)x;
    if(mjson_get_number(o,ol,"$.red_direct",&x)>0 && x>=1 && x<=10)d->pd_red_direct=(uint8_t)x;
    if(mjson_get_number(o,ol,"$.red_pool",&x)>0 && x>=1 && x<=255)d->pd_red_pool=(uint8_t)x;
    if(mjson_find(o,ol,"$.rules",&a,&al)!=MJSON_TOK_ARRAY)return 0;
    while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0) {
        const char *ta=NULL;int tl=0,o2=0,k2,kl2,v2,vl2,t2;double f=0,to=0;
        if(d->npd_rules>=4u || mjson_get_number(a+v,vl,"$.phases[0]",&f)<=0 || mjson_get_number(a+v,vl,"$.phases[1]",&to)<=0 ||
           f<1 || to<f || to>EXP_CE_MAX_PHASES || mjson_find(a+v,vl,"$.thresholds",&ta,&tl)!=MJSON_TOK_ARRAY)return 0;
        d->pd_from[d->npd_rules]=(uint8_t)(f-1);d->pd_to[d->npd_rules]=(uint8_t)(to-1);
        while((o2=mjson_next(ta,tl,o2,&k2,&kl2,&v2,&vl2,&t2))>0 && d->pd_nthr[d->npd_rules]<6u) {
            double y=0;
            if(mjson_get_number(ta+v2,vl2,"$",&y)<=0 || y<1 || y>20)return 0;
            d->pd_thr[d->npd_rules][d->pd_nthr[d->npd_rules]++]=(uint8_t)y;
        }
        if(mjson_get_number(a+v,vl,"$.each_after",&x)>0 && x>=1 && x<=20)d->pd_each_after[d->npd_rules]=(uint8_t)x;
        {   unsigned z;char key[24];double y=0;
            for(z=0u;z<6u;++z) {
                snprintf(key,sizeof key,"$.bans[%u]",z);
                if(mjson_get_number(a+v,vl,key,&y)>0 && y>=1 && y<=10)d->pd_ban[d->npd_rules][z]=(uint8_t)y;
                snprintf(key,sizeof key,"$.cutoffs[%u]",z);
                if(mjson_get_number(a+v,vl,key,&y)>0 && y>=1 && y<=200)d->pd_cut[d->npd_rules][z]=(uint8_t)y;
            }
        }
        ++d->npd_rules;
    }
    off=0;
    if(mjson_find(o,ol,"$.resets",&a,&al)==MJSON_TOK_ARRAY)
        while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0) {
            int b1=0,b2=0;
            if(d->npd_bounds>=6u || mjson_get_number(a+v,vl,"$.enter_phase",&x)<=0 || x<2 || x>EXP_CE_MAX_PHASES)return 0;
            (void)mjson_get_bool(a+v,vl,"$.clear_yellows",&b1);(void)mjson_get_bool(a+v,vl,"$.clear_yellow_suspensions",&b2);
            d->pdb_phase[d->npd_bounds]=(uint8_t)(x-1);d->pdb_clear_y[d->npd_bounds]=(uint8_t)(b1!=0);
            d->pdb_clear_sy[d->npd_bounds]=(uint8_t)(b2!=0);++d->npd_bounds;
        }
    return d->npd_rules>0u;
}
int ExpCe_PlayerDisciplineRules(uint32_t competition,uint32_t phase,struct ExpPdRules *out)
{
    const ExpCeDef *d=def_find(competition);
    uint32_t i;
    if(!d || !out || !d->npd_rules)return 0;
    for(i=0;i<d->npd_rules;++i)
        if(phase>=d->pd_from[i] && phase<=d->pd_to[i]) {
            memset(out,0,sizeof *out);
            out->nthr=d->pd_nthr[i];memcpy(out->thr,d->pd_thr[i],6u);
            memcpy(out->ban,d->pd_ban[i],6u);memcpy(out->cut,d->pd_cut[i],6u);
            out->red_direct=d->pd_red_direct;
            out->pool=d->pd_red_pool?UINT32_C(0x7F000000)|d->pd_red_pool:0u;
            out->each_after=d->pd_each_after[i];out->red_matches=d->pd_red_matches?d->pd_red_matches:1u;
            return 1;
        }
    return 0;
}
/* the edition enters phase p (generated or skipped): discipline resets */
static void pd_enter(const ExpCeDef *d,const ExpCeEdition *e,uint32_t p)
{
    uint32_t i;
    for(i=0;i<d->npd_bounds;++i)
        if(d->pdb_phase[i]==p)
            ExpPd_Boundary(e->key.competition.stable_competition,e->key.start_day,e->key.sequence,
                           d->pdb_clear_y[i],d->pdb_clear_sy[i]);
}
/* v00.13.357 definition "allocation" (see alloc_compute) */
static int ranks_list(const char *a,int al,uint8_t *out,unsigned cap)
{
    int off=0,k,kl,v,vl,t;unsigned n=0;
    while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0) {
        double x=0;
        if(t==MJSON_TOK_ARRAY) {     /* [from,to] */
            double f=0,to=0;unsigned r2;
            if(mjson_get_number(a+v,vl,"$[0]",&f)<=0 || mjson_get_number(a+v,vl,"$[1]",&to)<=0 || f<1 || to<f || to>255)return -1;
            for(r2=(unsigned)f;r2<=(unsigned)to;++r2){
                if(n>=cap)return -1;
                out[n++]=(uint8_t)r2;
            }
        } else if(mjson_get_number(a+v,vl,"$",&x)>0 && x>=1 && x<=255) {
            if(n>=cap)return -1;
            out[n++]=(uint8_t)x;
        } else return -1;
    }
    return (int)n;
}
static int parse_alloc(const char *o,int ol,ExpCeDef *d)
{
    ExpCeAllocSpec *s;
    const char *a=NULL;int al=0,off,k,kl,v,vl,t,c;
    double x=0;
    if(s_nalloc>=EXP_CE_ALLOC_MAX)return 0;
    s=&s_alloc[s_nalloc];memset(s,0,sizeof *s);
    if(mjson_find(o,ol,"$.direct_ranks",&a,&al)!=MJSON_TOK_ARRAY ||
       mjson_get_number(a,al,"$[0]",&x)<=0)return 0;
    s->direct_from=(uint8_t)x;
    if(mjson_get_number(a,al,"$[1]",&x)<=0 || x<s->direct_from)return 0;
    s->direct_to=(uint8_t)x;
    if(mjson_find(o,ol,"$.reserved",&a,&al)==MJSON_TOK_ARRAY) {
        if((c=gs_list(a,al,s->reserved,8u))<0)return 0;
        s->nreserved=(uint8_t)c;
    }
    if(mjson_get_number(o,ol,"$.reserved_max",&x)>0 && x>=0 && x<=3)s->reserved_max=(uint8_t)x;
    if(mjson_find(o,ol,"$.pool",&a,&al)!=MJSON_TOK_ARRAY)return 0;
    off=0;while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0) {
        const char *ra=NULL;int rl=0;
        if(s->nsteps>=8u || mjson_find(a+v,vl,"$.ranks",&ra,&rl)!=MJSON_TOK_ARRAY ||
           (c=ranks_list(ra,rl,s->step_rank[s->nsteps],64u))<1)return 0;
        s->step_n[s->nsteps]=(uint8_t)c;
        if(mjson_get_number(a+v,vl,"$.competition",&x)>0)s->step_comp[s->nsteps]=(uint32_t)x;
        if(mjson_get_number(a+v,vl,"$.max",&x)>0 && x>=1 && x<=64)s->step_max[s->nsteps]=(uint8_t)x;
        ++s->nsteps;
    }
    if(mjson_find(o,ol,"$.size_by_reserved",&a,&al)!=MJSON_TOK_ARRAY)return 0;
    off=0;c=0;while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0 && c<4) {
        if(mjson_get_number(a+v,vl,"$",&x)<=0 || x<0 || x>64)return 0;
        s->size_by_reserved[c++]=(uint8_t)x;
    }
    if(mjson_find(o,ol,"$.two_leg_variants",&a,&al)==MJSON_TOK_ARRAY) {
        off=0;while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0)
            if(mjson_get_number(a+v,vl,"$",&x)>0 && x>=0 && x<=3)s->two_leg_variants|=(uint8_t)(1u<<(unsigned)x);
    }
    if(mjson_find(o,ol,"$.separate_paths",&a,&al)==MJSON_TOK_ARRAY){if((c=gs_list(a,al,s->sep,8u))<0)return 0;s->nsep=(uint8_t)c;}
    if(mjson_find(o,ol,"$.separate_paths_if_possible",&a,&al)==MJSON_TOK_ARRAY){if((c=gs_list(a,al,s->soft,8u))<0)return 0;s->nsoft=(uint8_t)c;}
    if(mjson_get_number(o,ol,"$.ties_phase",&x)<=0 || x<1 || x>EXP_CE_MAX_PHASES)return 0;
    s->po_ties_phase=(uint8_t)(x-1);
    if(mjson_get_number(o,ol,"$.paths_final_phase",&x)<=0 || x<1 || x>EXP_CE_MAX_PHASES)return 0;
    s->po_paths_phase=(uint8_t)(x-1);
    if(mjson_get_number(o,ol,"$.direct_total",&x)>0 && x>=1 && x<=64)s->direct_total=(uint8_t)x;
    if(mjson_find(o,ol,"$.automatic",&a,&al)==MJSON_TOK_ARRAY) {
        off=0;while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0) {
            const char *ta=NULL;int tl=0;uint32_t ids[8];int q;
            if(mjson_get_number(a+v,vl,"$.year",&x)<=0 || x<1900 || x>9999 ||
               mjson_find(a+v,vl,"$.teams",&ta,&tl)!=MJSON_TOK_ARRAY || (c=gs_list(ta,tl,ids,8u))<1)return 0;
            for(q=0;q<c;++q){if(s->nauto>=8u)return 0;s->auto_team[s->nauto]=ids[q];s->auto_year[s->nauto++]=(uint16_t)x;}
        }
    }
    d->alloc=(uint8_t)(++s_nalloc);
    return 1;
}
/* Complete, oriented slot programme (not real future results). A partial
 * programme is never expanded by guessing the missing inter-group pair. */
static int parse_joint_rounds(const char *j,int len,ExpCePhaseDef *ph)
{
    CeJoint x={0},*next;
    const char *arr=NULL;
    int al=0,ro=0,rk,rkl,rv,rvl,rt;
    uint32_t r=0u;
    double v;
    if(mjson_get_number(j,len,"$.group_size",&v)<=0 || v<2 || v>128 ||
       v!=(double)(uint32_t)v)return 0;
    x.size=(uint32_t)v;x.meetings=ph->meetings;
    if(mjson_get_number(j,len,"$.cross_games",&v)<=0 || v<1 || v>x.size*4u ||
       v!=(double)(uint32_t)v)return 0;
    x.cross=(uint32_t)v;x.rounds=(x.size-1u)*x.meetings+x.cross;
    if(mjson_find(j,len,"$.rounds",&arr,&al)!=MJSON_TOK_ARRAY)return 0;
    x.pairs=(uint8_t *)malloc((size_t)2u*x.size*x.rounds);
    if(!x.pairs)return 0;
    while((ro=mjson_next(arr,al,ro,&rk,&rkl,&rv,&rvl,&rt))>0) {
        uint32_t m=0u;
        int mo=0,mk,mkl,mv,mvl,mt;
        if(rt!=MJSON_TOK_ARRAY || r>=x.rounds)goto fail;
        while((mo=mjson_next(arr+rv,rvl,mo,&mk,&mkl,&mv,&mvl,&mt))>0) {
            double h=0,a=0;const char *extra=NULL;int extra_len=0;
            if(mt!=MJSON_TOK_ARRAY || m>=x.size ||
               mjson_get_number(arr+rv+mv,mvl,"$[0]",&h)<=0 ||
               mjson_get_number(arr+rv+mv,mvl,"$[1]",&a)<=0 ||
               mjson_find(arr+rv+mv,mvl,"$[2]",&extra,&extra_len)!=MJSON_TOK_INVALID ||
               h<0 || h>=2u*x.size || a<0 || a>=2u*x.size ||
               h!=(double)(uint32_t)h || a!=(double)(uint32_t)a)goto fail;
            x.pairs[2u*(r*x.size+m)]=(uint8_t)h;
            x.pairs[2u*(r*x.size+m)+1u]=(uint8_t)a;++m;
        }
        if(mo<0 || m!=x.size)goto fail;
        ++r;
    }
    if(ro<0 || r!=x.rounds || !ExpCeJoint_Validate(x.size,x.meetings,x.cross,x.rounds,x.pairs) ||
       s_njoint==UINT32_MAX || (size_t)s_njoint+1u>SIZE_MAX/sizeof *next)goto fail;
    next=(CeJoint *)realloc(s_joint,((size_t)s_njoint+1u)*sizeof *next);
    if(!next)goto fail;
    s_joint=next;s_joint[s_njoint++]=x;ph->joint_rounds=s_njoint;return 1;
fail:
    free(x.pairs);return 0;
}

/* Opt-in complete ordinary group slot programme. No missing prefix match,
 * implicit sanction list, mixed groups, duplicate pair or future result. */
static int s_ord_fail_at;
#define OFAIL(n) do{s_ord_fail_at=(n);goto fail;}while(0)
static int parse_ord_start(const char *json,int len,ExpCeDef *d)
{
    CeOrdSeed x={0},*next;
    const ExpCePhaseDef *ph;
    const char *arr=NULL,*fa=NULL,*da=NULL;
    int al=0,fl=0,dl=0,off=0,k,kl,v,vl,t;
    uint32_t phase=0u,ng=0u,i,j,played[EXP_CE_MAX_GROUPS]={0},nd[EXP_CE_MAX_GROUPS]={0};
    s_ord_fail_at=0;
    ExpCeInitialDeduction ded[EXP_CE_MAX_GROUPS][EXP_CE_MAX_ENTRANTS];
    const ExpCeInitialDeduction *dp[EXP_CE_MAX_GROUPS];
    ExpandedClubKey members[EXP_CE_MAX_GROUPS][EXP_CE_MAX_ENTRANTS];
    uint32_t sizes[EXP_CE_MAX_GROUPS]={0};
    ExpandedEditionKey ed={0};
    int32_t start=0,expected=0;
    double z;
    if(mjson_get_number(json,len,"$.phase",&z)>0) {
        /* a later phase already under way at START; the first phase must be seeded before it */
        if(z<1 || z>=d->nphases || z!=(double)(uint32_t)z)return 0;
        phase=(uint32_t)z;
        /* Independent entry-only branches have their own first-edition
         * membership, not qualifiers from an earlier ordinary TABLE. */
        if(!d->phases[phase].entry_only && !ord_find(d->id,d->first_year) &&
           !(phase && d->phases[phase-1u].kind==EXP_CE_PHASE_KNOCKOUT &&
             start_ko_count(d,phase-1u,d->first_year)))return 0;
    }
    ph=&d->phases[phase];
    if(d->world!=WORLD_2627 || d->origin!=EXP_CE_ORIGIN_JSON || (d->type!=0u && d->type!=2u) ||
       ph->kind!=EXP_CE_PHASE_TABLE || !ph->groups || ph->groups>EXP_CE_MAX_GROUPS ||
       (ph->entry_only && (!phase || !ph->parallel || ph->pairing!=EXP_CE_PAIR_LISTED)) ||
       (ph->groups>1u && ph->pairing!=EXP_CE_PAIR_LISTED && ph->pairing!=EXP_CE_PAIR_POTS &&
        !(phase && ph->ncompose)) ||
       (ph->meetings<1u || ph->meetings>4u) || ph->joint_rounds || (ph->gspec && !(ph->pairing==EXP_CE_PAIR_LISTED && gspec_later_only(ph))) ||
       (ph->ntpl_rounds && !ph->ngslot && !phase) ||   /* fixed groups: the template builds the later editions */
       ph->extras.rounds || ph->ndays || ph->table.carry_stage ||
       ph->table.draw_penalties || d->first_from_sources || !d->nfirst ||
       ord_find_phase(d->id,d->first_year,phase) || (!d->native_graph && def_find(d->id)) ||
       !ExpandedWorld_DateToIndex((ExpandedWorldDate){d->first_year,7u,1u},&expected) ||
       !ExpCeHistory_DateOf(json,len,"$.cutoff",&x.cutoff) || x.cutoff!=expected ||
       !edition_start_day(d,d->first_year,&start) || start>=x.cutoff ||
       mjson_find(json,len,"$.groups",&arr,&al)!=MJSON_TOK_ARRAY)return 0;
    x.def=d->id;x.year=d->first_year;x.ngroups=ph->groups;x.phase=(uint8_t)phase;
    x.deduction_hash=UINT64_C(14695981039346656037);
    for(i=0u;(!phase || ph->entry_only) && i<d->nfirst;++i) {
        const ExpCeEntrant *a=&d->first[i];
        const uint32_t g=ph->groups==1u?0u:(uint32_t)a->group-1u;
        if(ph->entry_only) {
            if(a->join_phase!=phase)continue;
        }else if(a->join_phase && (ph->ngslot ||
                 (a->join_phase<d->nphases && (d->phases[a->join_phase].entry_only ||
                  d->phases[a->join_phase].entry_ties))))continue;   /* cup: later entrants by listed ties */
        if(g>=x.ngroups || sizes[g]>=EXP_CE_MAX_ENTRANTS ||
           a->club.kind!=EXP_PARTICIPANT_CLUB || a->club.world!=d->world ||
           a->join_phase!=phase)return 0;
        for(j=0u;j<i;++j)if(ExpandedClubKey_Equal(a->club,d->first[j].club))return 0;
        members[g][sizes[g]++]=a->club;
    }
    while((off=mjson_next(arr,al,off,&k,&kl,&v,&vl,&t))>0) {
        const char *o=arr+v;
        CeOrdGroup *g;
        uint32_t count=0u,cycle,total,round;
        int fo=0,fk,fkl,fv,fvl,ft,doo=0,dk,dkl,dv,dvl,dt;
        uint8_t pairs[EXP_CE_MAX_ENTRANTS][EXP_CE_MAX_ENTRANTS]={{0}};
        uint8_t used[EXP_CE_MAX_ENTRANTS]={0};
        if(t!=MJSON_TOK_OBJECT || ng>=x.ngroups)OFAIL(1);
        if(phase && !ph->entry_only) {   /* the groups of a later phase come from results: its programme names them */
            int mo=0,mk,mkl,mv,mvl,mt;
            const char *ma=NULL;int ml=0;
            if(mjson_find(o,vl,"$.fixtures",&ma,&ml)!=MJSON_TOK_ARRAY)OFAIL(2);
            while((mo=mjson_next(ma,ml,mo,&mk,&mkl,&mv,&mvl,&mt))>0) {
                static const char *const side[]={"$.home","$.away"};
                char a[24];ExpandedClubKey c={0};
                for(j=0u;j<2u;++j) {
                    if(mt!=MJSON_TOK_OBJECT || !json_str(ma+mv,mvl,side[j],a,sizeof a) ||
                       !parse_club(a,d->world,&c))OFAIL(3);
                    for(i=0u;i<sizes[ng] && !ExpandedClubKey_Equal(members[ng][i],c);++i){}
                    if(i==sizes[ng]) {
                        if(sizes[ng]>=EXP_CE_MAX_ENTRANTS)OFAIL(4);
                        members[ng][sizes[ng]++]=c;
                    }
                }
            }
        }
        if(sizes[ng]<2u)OFAIL(5);
        g=&x.groups[ng];g->size=sizes[ng];g->per_round=g->size/2u;
        cycle=(g->size&1u)?g->size:g->size-1u;g->rounds=cycle*ph->meetings;
        if(mjson_get_number(o,vl,"$.prefix_rounds",&z)<=0 || z<1 || z>g->rounds ||
           z!=(double)(uint32_t)z)OFAIL(6);
        g->prefix=(uint32_t)z;total=g->rounds*g->per_round;
        g->matches=(CeOrdMatch *)calloc(total,sizeof *g->matches);
        if(!g->matches || mjson_find(o,vl,"$.fixtures",&fa,&fl)!=MJSON_TOK_ARRAY)OFAIL(7);
        while((fo=mjson_next(fa,fl,fo,&fk,&fkl,&fv,&fvl,&ft))>0) {
            const char *m=fa+fv,*unused=NULL;
            int ul=0;
            char a[24],b[24];
            CeOrdMatch *r;
            uint32_t h,aw;
            if(ft!=MJSON_TOK_OBJECT || count>=total)OFAIL(8);
            round=count/g->per_round;
            if(count%g->per_round==0u)memset(used,0,sizeof used);
            if(mjson_get_number(m,fvl,"$.round",&z)<=0 || z!=(double)(round+1u))OFAIL(9);
            r=&g->matches[count];
            if(!json_str(m,fvl,"$.home",a,sizeof a) || !parse_club(a,d->world,&r->home) ||
               !json_str(m,fvl,"$.away",b,sizeof b) || !parse_club(b,d->world,&r->away))OFAIL(10);
            for(h=0u;h<g->size && !ExpandedClubKey_Equal(members[ng][h],r->home);++h){}
            for(aw=0u;aw<g->size && !ExpandedClubKey_Equal(members[ng][aw],r->away);++aw){}
            if(h==g->size || aw==g->size || h==aw || used[h] || used[aw])OFAIL(11);
            used[h]=used[aw]=1u;++pairs[h][aw];
            {
                const int dated=mjson_find(m,fvl,"$.date",&unused,&ul)!=MJSON_TOK_INVALID;
                const int scored=mjson_find(m,fvl,"$.hg",&unused,&ul)!=MJSON_TOK_INVALID ||
                                 mjson_find(m,fvl,"$.ag",&unused,&ul)!=MJSON_TOK_INVALID;
                int postponed=0;
                if(mjson_find(m,fvl,"$.postponed",&unused,&ul)!=MJSON_TOK_INVALID &&
                   (mjson_get_bool(m,fvl,"$.postponed",&postponed)<=0 || !postponed ||
                    round>=g->prefix))OFAIL(12);
                if(dated && (!ExpCeHistory_DateOf(m,fvl,"$.date",&r->day) || !r->day ||
                             r->day<start))OFAIL(13);
                if(round<g->prefix && !postponed) {
                    if(!dated || r->day>=x.cutoff ||
                       mjson_get_number(m,fvl,"$.hg",&z)<=0 || z<0 || z>31 || z!=(double)(uint32_t)z)OFAIL(14);
                    r->hg=(uint16_t)z;
                    if(mjson_get_number(m,fvl,"$.ag",&z)<=0 || z<0 || z>31 || z!=(double)(uint32_t)z)OFAIL(15);
                    r->ag=(uint16_t)z;r->played=1u;++played[ng];
                } else if(scored || (postponed && !dated) || (dated && r->day<x.cutoff))OFAIL(16);
                if(r->day)for(i=0u;i<count;++i) {
                    const CeOrdMatch *p=&g->matches[i];
                    if(p->day==r->day && (ExpandedClubKey_Equal(p->home,r->home) ||
                       ExpandedClubKey_Equal(p->away,r->home) || ExpandedClubKey_Equal(p->home,r->away) ||
                       ExpandedClubKey_Equal(p->away,r->away)))OFAIL(17);
                }
            }
            ++count;
        }
        if(fo<0 || count!=total || !played[ng])OFAIL(18);
        for(i=0u;i<g->size;++i)for(j=i+1u;j<g->size;++j)
            if((uint32_t)pairs[i][j]+pairs[j][i]!=ph->meetings)OFAIL(19);
        if(mjson_find(o,vl,"$.deductions",&da,&dl)!=MJSON_TOK_ARRAY)OFAIL(20);
        while((doo=mjson_next(da,dl,doo,&dk,&dkl,&dv,&dvl,&dt))>0) {
            char a[24];ExpandedClubKey c={0};
            if(dt!=MJSON_TOK_OBJECT || nd[ng]>=g->size ||
               !json_str(da+dv,dvl,"$.club",a,sizeof a) || !parse_club(a,d->world,&c) ||
               mjson_get_number(da+dv,dvl,"$.points",&z)<=0 || z<1 || z>UINT32_MAX ||
               z!=(double)(uint32_t)z)OFAIL(21);
            for(i=0u;i<g->size && !ExpandedClubKey_Equal(members[ng][i],c);++i){}
            if(i==g->size)OFAIL(22);
            for(i=0u;i<nd[ng];++i)if(ded[ng][i].club==c.stable_club)OFAIL(23);
            ded[ng][nd[ng]++]=(ExpCeInitialDeduction){c.stable_club,(uint32_t)z};
            x.deduction_hash^=c.stable_club;x.deduction_hash*=UINT64_C(1099511628211);
            x.deduction_hash^=(uint32_t)z;x.deduction_hash*=UINT64_C(1099511628211);
        }
        if(doo<0)OFAIL(24);
        dp[ng]=ded[ng];++ng;
    }
    if(off<0 || ng!=x.ngroups || s_nord==UINT32_MAX ||
       (size_t)s_nord+1u>SIZE_MAX/sizeof *next)OFAIL(25);
    next=(CeOrdSeed *)realloc(s_ord,((size_t)s_nord+1u)*sizeof *next);
    if(!next)OFAIL(26);
    s_ord=next;
    ed.competition=(ExpandedCompetitionKey){d->world,d->id};ed.start_day=start;
    if(!phase) {
        if(!ExpCeTable_HistoryAddGroups(ed,x.ngroups,played,dp,nd))OFAIL(27);
    } else for(i=0u;i<x.ngroups;++i)
        if(!ExpCeTable_HistoryAddStage(ed,EXP_CE_STAGE(phase,i+1u),0u,played[i],dp[i],nd[i]))OFAIL(28);
    s_ord[s_nord++]=x;return 1;
fail:
    fprintf(stderr,"[ce-engine] ORD_START_FAIL at %d\n",s_ord_fail_at);
    ord_free(&x);return 0;
}

/* A first-edition joint seed is not a second calendar: its complete
 * slot programme is validated by the same joint kernel; future dates
 * still come from plan_with_priority. No terminal score in pending. */
static int parse_joint_start(const char *j,int len,ExpCeDef *d)
{
    ExpCePhaseDef ph={0};
    CeJoint *x,*tmp;
    CeJointSeed *seed=NULL;
    const char *o=NULL,*arr=NULL;
    int ol=0,al=0,off=0,k,kl,v,vl,t;
    uint32_t id=d->phases[0].joint_rounds,prefix=0u,pending=0u,n=0u,i;
    uint32_t counts[3]={0},ng[2]={0};
    ExpandedClubKey keys[EXP_CE_MAX_ENTRANTS];
    ExpandedEditionKey ed={0};
    double z;
    int32_t cutoff,start,expected;
    uint64_t deduction_hash=UINT64_C(14695981039346656037);
    int ok=0;
    if(!id || d->world!=WORLD_2627 || d->origin!=EXP_CE_ORIGIN_JSON ||
       d->phases[0].kind!=EXP_CE_PHASE_TABLE || d->phases[0].groups!=2u ||
       d->phases[0].pairing!=EXP_CE_PAIR_LISTED || d->phases[0].ndays ||
       d->first_from_sources || !d->first_year ||
       !ExpandedWorld_DateToIndex((ExpandedWorldDate){d->first_year,7u,1u},&expected) ||
       !ExpCeHistory_DateOf(j,len,"$.cutoff",&cutoff) || cutoff!=expected ||
       !edition_start_day(d,d->first_year,&start) || start>=cutoff ||
       mjson_find(j,len,"$.programme",&o,&ol)!=MJSON_TOK_OBJECT)return 0;
    ph.meetings=d->phases[0].meetings;
    if(!parse_joint_rounds(o,ol,&ph))return 0;
    x=&s_joint[id-1u];tmp=&s_joint[ph.joint_rounds-1u];
    if(x->seed || x->size!=tmp->size || x->rounds!=tmp->rounds ||
       x->cross!=tmp->cross || d->nfirst!=2u*x->size ||
       mjson_get_number(j,len,"$.prefix_rounds",&z)<=0 || z<1 || z>x->rounds ||
       z!=(double)(uint32_t)z)goto done;
    prefix=(uint32_t)z;
    for(i=0u;i<d->nfirst;++i) {
        const ExpCeEntrant *a=&d->first[i];uint32_t q;
        if(a->group<1u || a->group>2u || a->join_phase ||
           a->club.kind!=EXP_PARTICIPANT_CLUB || a->club.world!=d->world ||
           ng[a->group-1u]>=x->size)goto done;
        for(q=0u;q<i;++q)if(ExpandedClubKey_Equal(a->club,d->first[q].club))goto done;
        keys[(a->group-1u)*x->size+ng[a->group-1u]++]=a->club;
    }
    if(ng[0]!=x->size || ng[1]!=x->size)goto done;
    seed=(CeJointSeed *)calloc((size_t)prefix*x->size,sizeof *seed);
    if(!seed || mjson_find(j,len,"$.fixtures",&arr,&al)!=MJSON_TOK_ARRAY)goto done;
    while((off=mjson_next(arr,al,off,&k,&kl,&v,&vl,&t))>0) {
        const char *a=arr+v;
        char h[24],b[24],state[24];
        ExpandedClubKey hk={0},ak={0};
        CeJointSeed *r;
        uint32_t ix,hs,as,group;
        if(t!=MJSON_TOK_OBJECT || mjson_get_number(a,vl,"$.tie",&z)<=0 ||
           z<1 || z>prefix*x->size || z!=(double)(uint32_t)z)goto done;
        ix=(uint32_t)z-1u;r=&seed[ix];hs=tmp->pairs[2u*ix];as=tmp->pairs[2u*ix+1u];
        if(r->state || !json_str(a,vl,"$.home",h,sizeof h) || !parse_club(h,d->world,&hk) ||
           !json_str(a,vl,"$.away",b,sizeof b) || !parse_club(b,d->world,&ak) ||
           !ExpandedClubKey_Equal(hk,keys[hs]) || !ExpandedClubKey_Equal(ak,keys[as]) ||
           !ExpCeHistory_DateOf(a,vl,"$.date",&r->day) || r->day<start || r->day>=cutoff ||
           !json_str(a,vl,"$.state",state,sizeof state))goto done;
        group=hs/x->size==as/x->size?hs/x->size:2u;
        { const char *recovery=NULL;int rl=0;
          if(mjson_find(a,vl,"$.recovery_date",&recovery,&rl)!=MJSON_TOK_INVALID &&
             (strcmp(state,"UNFINISHED") || !ExpCeHistory_DateOf(a,vl,"$.recovery_date",&r->recovery_day) ||
              r->recovery_day<=cutoff || r->recovery_day<=r->day || prefix==x->rounds))goto done; }
        if(!strcmp(state,"PLAYED")){
            if(mjson_get_number(a,vl,"$.hg",&z)<=0 || z<0 || z>31 || z!=(double)(uint32_t)z)goto done;
            r->hg=(uint16_t)z;
            if(mjson_get_number(a,vl,"$.ag",&z)<=0 || z<0 || z>31 || z!=(double)(uint32_t)z)goto done;
            r->ag=(uint16_t)z;r->state=1u;++counts[group];
        } else if(!strcmp(state,"UNFINISHED")) {
            const char *unused=NULL;int ul=0;
            if(pending || mjson_find(a,vl,"$.hg",&unused,&ul)!=MJSON_TOK_INVALID ||
               mjson_find(a,vl,"$.ag",&unused,&ul)!=MJSON_TOK_INVALID)goto done;
            r->state=2u;++pending;
        } else goto done;
        ++n;
    }
    if(off<0 || n!=prefix*x->size || n==pending)goto done;
    /* Deduction witnesses are per group; don't invent a sanctions snapshot.
     * The input must explicitly certify the deduction list, even if empty. */
    {
        ExpCeInitialDeduction deductions[2][EXP_CE_MAX_ENTRANTS];
        uint32_t nd[2]={0};
        if(mjson_find(j,len,"$.deductions",&arr,&al)!=MJSON_TOK_ARRAY)goto done;
        off=0;
        while((off=mjson_next(arr,al,off,&k,&kl,&v,&vl,&t))>0) {
            char name[24];ExpandedClubKey key={0};uint32_t q,g;
            if(t!=MJSON_TOK_OBJECT || !json_str(arr+v,vl,"$.club",name,sizeof name) ||
               !parse_club(name,d->world,&key) || mjson_get_number(arr+v,vl,"$.points",&z)<=0 ||
               z<1 || z>UINT32_MAX || z!=(double)(uint32_t)z)goto done;
            for(q=0u;q<2u*x->size;++q)if(ExpandedClubKey_Equal(key,keys[q]))break;
            if(q==2u*x->size)goto done;
            g=q/x->size;
            for(q=0u;q<nd[g];++q)if(deductions[g][q].club==key.stable_club)goto done;
            deductions[g][nd[g]++]=(ExpCeInitialDeduction){key.stable_club,(uint32_t)z};
            deduction_hash^=key.stable_club;deduction_hash*=UINT64_C(1099511628211);
            deduction_hash^=(uint32_t)z;deduction_hash*=UINT64_C(1099511628211);
        }
        if(off<0)goto done;
        ed.competition=(ExpandedCompetitionKey){d->world,d->id};ed.start_day=start;
        if(!ExpCeTable_HistoryAddJoint(ed,counts,deductions[0],nd[0],deductions[1],nd[1]))goto done;
    }
    x->first_pairs=tmp->pairs;tmp->pairs=NULL;x->seed=seed;seed=NULL;
    x->prefix=prefix;x->pending=pending;x->cutoff=cutoff;x->deduction_hash=deduction_hash;
    memcpy(x->first_keys,keys,(size_t)2u*x->size*sizeof *keys);
    ok=1;
done:
    free(seed);free(tmp->pairs);--s_njoint;
    return ok;
}

static int parse_compose(const char *j,int len,ExpCePhaseDef *ph)
{
    const char *a=NULL,*o=NULL,*list=NULL;int al=0,ol=0,off=0,ko,kl,vo,vl,vt,ll=0;
    double x=0;uint32_t out_groups=0u;
    if(mjson_get_number(j,len,"$.table_phase",&x)<=0 || x<1 || x>EXP_CE_MAX_PHASES)return 0;
    ph->compose_phase=(uint8_t)x;
    if(mjson_find(j,len,"$.best",&o,&ol)==MJSON_TOK_OBJECT) {
        int at=0,k2,l2,v2,n2,t2;
        if(mjson_get_number(o,ol,"$.rank",&x)<=0 || x<1 || x>32)return 0;
        ph->best_rank=(uint8_t)x;
        if(mjson_find(o,ol,"$.groups",&list,&ll)!=MJSON_TOK_ARRAY)return 0;
        while((at=mjson_next(list,ll,at,&k2,&l2,&v2,&n2,&t2))>0) {
            const int g=t2==MJSON_TOK_NUMBER?atoi(list+v2):0;
            if(g<1 || g>16)return 0;
            ph->best_mask|=(uint16_t)(1u<<(g-1));
        }
        if(!ph->best_mask)return 0;
    }
    {int dr=0;if(mjson_get_bool(j,len,"$.draw",&dr)>0)ph->compose_draw=(uint8_t)(dr!=0);}
    {int ld=0;if(mjson_get_bool(j,len,"$.later_draw",&ld)>0)ph->compose_later_draw=(uint8_t)(ld!=0);}
    if(mjson_find(j,len,"$.groups",&a,&al)!=MJSON_TOK_ARRAY)return 0;
    while((off=mjson_next(a,al,off,&ko,&kl,&vo,&vl,&vt))>0) {
        const char *g=a+vo;int at=0,k2,l2,v2,n2,t2;
        if(vt!=MJSON_TOK_ARRAY || ++out_groups>EXP_CE_MAX_GROUPS)return 0;
        while((at=mjson_next(g,vl,at,&k2,&l2,&v2,&n2,&t2))>0) {
            int flag=0;double gr=0,rk=0;
            if(t2!=MJSON_TOK_OBJECT || ph->ncompose>=EXP_CE_MAX_COMPOSE)return 0;
            ph->compose[ph->ncompose].to=(uint8_t)out_groups;
            if((mjson_get_number(g+v2,n2,"$.winner[0]",&gr)>0 && mjson_get_number(g+v2,n2,"$.winner[1]",&rk)>0) ||
               (mjson_get_number(g+v2,n2,"$.loser[0]",&gr)>0 && mjson_get_number(g+v2,n2,"$.loser[1]",&rk)>0)) {
                double w0=0;
                if(gr<1 || gr>EXP_CE_MAX_PHASES || rk<1 || rk>32)return 0;
                ph->compose[ph->ncompose].kind=(uint8_t)(mjson_get_number(g+v2,n2,"$.winner[0]",&w0)>0?4u:5u);
                ph->compose[ph->ncompose].group=(uint8_t)(gr-1);ph->compose[ph->ncompose].rank=(uint8_t)rk;
            } else if(mjson_get_bool(g+v2,n2,"$.best",&flag)>0 && flag) {
                if(!ph->best_rank)return 0;
                ph->compose[ph->ncompose].kind=2u;
            } else {
                if(mjson_get_number(g+v2,n2,"$.group",&gr)<=0 || mjson_get_number(g+v2,n2,"$.rank",&rk)<=0 ||
                   gr<1 || gr>EXP_CE_MAX_GROUPS || rk<1 || rk>32)return 0;
                ph->compose[ph->ncompose].kind=1u;
                if(mjson_get_bool(g+v2,n2,"$.unless_best",&flag)>0 && flag)ph->compose[ph->ncompose].kind=3u;
                ph->compose[ph->ncompose].group=(uint8_t)gr;ph->compose[ph->ncompose].rank=(uint8_t)rk;
                if(mjson_get_number(g+v2,n2,"$.extra_home",&gr)>0) {
                    if(gr!=1 && gr!=2)return 0;
                    ph->compose[ph->ncompose].extra_home=(uint8_t)gr;
                }
            }
            ++ph->ncompose;
        }
    }
    {int rg=0;if(mjson_get_bool(j,len,"$.ranked_groups",&rg)>0)ph->compose_ranked=(uint8_t)(rg!=0);}
    /* groups of a table phase, or the ties of a knockout phase with a bracket fixed by the group places */
    if(ph->kind==EXP_CE_PHASE_KNOCKOUT){if(!out_groups)return 0;}
    else if(out_groups<1u || ph->kind!=EXP_CE_PHASE_TABLE)return 0;   /* one group = a league table built from the places of the earlier groups */
    else ph->groups=(uint8_t)out_groups;
    ph->pairing=EXP_CE_PAIR_LISTED;
    return 1;
}
static int parse_seeding(const char *j,int len,ExpCePhaseDef *ph)
{
    static const char *const names[]={"","GROUP_RANK","POINTS","GOAL_DIFF","GOALS_FOR","AWAY_GOALS_FOR","PPG",
                                      "PREVIOUS_SEED","WINS",
                                      "ENTRY_SEED","ANNUAL_RANK"};
    const char *a=NULL,*o=NULL;int al=0,ol=0,off=0,ko,kl,vo,vl,vt;
    char pairs[16];double x=0,y=0;
    if(mjson_get_string(j,len,"$.pairs",pairs,sizeof pairs)<=0)return 0;
    if(!strcmp(pairs,"LISTED"))ph->seed_listed=1u;
    else if(strcmp(pairs,"BEST_V_WORST"))return 0;
    if(mjson_find(j,len,"$.top",&o,&ol)==MJSON_TOK_OBJECT) {
        if(mjson_get_number(o,ol,"$.loser[0]",&x)>0 && mjson_get_number(o,ol,"$.loser[1]",&y)>0)ph->seed_top[0]=3u;
        else if(mjson_get_number(o,ol,"$.winner[0]",&x)>0 && mjson_get_number(o,ol,"$.winner[1]",&y)>0)ph->seed_top[0]=2u;
        else return 0;
        if(x<1 || x>=EXP_CE_MAX_PHASES || y<1 || y>16)return 0;
        ph->seed_top[1]=(uint8_t)x;ph->seed_top[2]=(uint8_t)y;
    }
    if(mjson_find(j,len,"$.blocks",&a,&al)!=MJSON_TOK_ARRAY)return 0;
    while((off=mjson_next(a,al,off,&ko,&kl,&vo,&vl,&vt))>0) {
        const char *keys=NULL;int kn=0,at=0,k2,l2,v2,n2,t2,previous;
        if(vt!=MJSON_TOK_OBJECT || ph->nseed>=4u)return 0;
        if(mjson_get_number(a+vo,vl,"$.size",&x)<=0 || x<1 || x>32)return 0;
        ph->seed_block[ph->nseed].size=(uint8_t)x;
        previous=mjson_get_number(a+vo,vl,"$.seed_phase",&y)>0;
        if(!previous && mjson_get_number(a+vo,vl,"$.table_phase",&y)<=0)return 0;
        if(y<0 || y>EXP_CE_MAX_PHASES)return 0;
        ph->seed_block[ph->nseed].phase=(uint8_t)y;
        if(mjson_find(a+vo,vl,"$.keys",&keys,&kn)!=MJSON_TOK_ARRAY)return 0;
        while((at=mjson_next(keys,kn,at,&k2,&l2,&v2,&n2,&t2))>0) {
            uint32_t q;
            if(t2!=MJSON_TOK_STRING || ph->seed_block[ph->nseed].nkeys>=6u)return 0;
            for(q=1u;q<sizeof names/sizeof names[0];++q)
                if((int)strlen(names[q])==n2-2 && !memcmp(keys+v2+1,names[q],(size_t)(n2-2)))break;
            if(q==sizeof names/sizeof names[0])return 0;
            ph->seed_block[ph->nseed].key[ph->seed_block[ph->nseed].nkeys++]=(uint8_t)q;
        }
        if(!ph->seed_block[ph->nseed].nkeys ||
           previous!=(ph->seed_block[ph->nseed].key[0]==7u))return 0;
        ++ph->nseed;
    }
    return ph->nseed>0u;
}

static int parse_phase(const char *j,int l,const ExpCeTableRules *tbase,
                       const ExpCeMatchRules *mbase,ExpCePhaseDef *ph)
{
    char t[96];
    const char *o=NULL;
    int ol=0;
    double v=0;
    ExpCeRuleError err;
    memset(ph,0,sizeof *ph);
    if(!json_str(j,l,"$.kind",t,sizeof t)) {
        snprintf(ph->missing,sizeof ph->missing,"kind");return 0;
    }
    if(strcmp(t,"TABLE")==0)ph->kind=EXP_CE_PHASE_TABLE;
    else if(strcmp(t,"KNOCKOUT")==0)ph->kind=EXP_CE_PHASE_KNOCKOUT;
    else {snprintf(ph->missing,sizeof ph->missing,"kind TABLE|KNOCKOUT");return 0;}
#define NUM(path,field,lo,hi) do{ if(mjson_get_number(j,l,path,&v)>0){ \
        if(v<lo||v>hi){snprintf(ph->missing,sizeof ph->missing,"%s range",path);return 0;} \
        ph->field=(uint8_t)v;} }while(0)
    ph->groups=1u;ph->meetings=1u;
    NUM("$.groups",groups,1,EXP_CE_MAX_GROUPS);
    {   const char *so=NULL;int sl=0;     /* "split":{"sizes":[6,5],"carry":true} */
        if(mjson_find(j,l,"$.split",&so,&sl)==MJSON_TOK_OBJECT) {
            char key[24];
            uint32_t z;
            int b=0;
            for(z=0;z<4u;++z) {
                snprintf(key,sizeof key,"$.sizes[%lu]",(unsigned long)z);
                if(mjson_get_number(so,sl,key,&v)<=0)break;
                if(v<2||v>64){snprintf(ph->missing,sizeof ph->missing,"split.sizes range");return 0;}
                ph->split_size[z]=(uint8_t)v;ph->split_n=(uint8_t)(z+1u);
            }
            if(ph->split_n<2u){snprintf(ph->missing,sizeof ph->missing,"split.sizes (2..4)");return 0;}
            if(mjson_get_bool(so,sl,"$.carry",&b)>0)ph->split_carry=(uint8_t)(b!=0);
        }
    }
    NUM("$.meetings",meetings,1,4);
    {   const char *co=NULL,*pa=NULL,*ra=NULL;int cl=0,pl=0,rl=0;
        const int ct=mjson_find(j,l,"$.cross_rivals",&co,&cl);
        if(ct!=MJSON_TOK_INVALID) {
            int off=0,k,kl,v,vl,t,ok=ct==MJSON_TOK_OBJECT &&
                mjson_find(co,cl,"$.pairs",&pa,&pl)==MJSON_TOK_ARRAY &&
                mjson_find(co,cl,"$.rounds",&ra,&rl)==MJSON_TOK_ARRAY;
            double x=0,y=0;
            while(ok && (off=mjson_next(pa,pl,off,&k,&kl,&v,&vl,&t))>0) {
                char a[24],b[24];unsigned ac,ao,bc,bo,q;
                if(ph->ncross>=8u || t!=MJSON_TOK_ARRAY ||
                   mjson_get_string(pa+v,vl,"$[0]",a,sizeof a)<=0 || mjson_get_string(pa+v,vl,"$[1]",b,sizeof b)<=0 ||
                   sscanf(a,"%u:%u",&ac,&ao)!=2 || sscanf(b,"%u:%u",&bc,&bo)!=2 ||
                   ac>255u || bc>255u || !ao || !bo || ao>65535u || bo>65535u){ok=0;break;}
                ph->cross[ph->ncross][0]=(ac<<16)|ao;ph->cross[ph->ncross][1]=(bc<<16)|bo;
                if(ph->cross[ph->ncross][0]==ph->cross[ph->ncross][1])ok=0;
                for(q=0u;q<ph->ncross;++q)
                    if(ph->cross[q][0]==ph->cross[ph->ncross][0] || ph->cross[q][0]==ph->cross[ph->ncross][1] ||
                       ph->cross[q][1]==ph->cross[ph->ncross][0] || ph->cross[q][1]==ph->cross[ph->ncross][1])ok=0;
                ++ph->ncross;
            }
            if(ok && mjson_get_number(ra,rl,"$[0]",&x)>0 && mjson_get_number(ra,rl,"$[1]",&y)>0 &&
               x>=1 && y>x && y<=64) {ph->cross_at[0]=(uint8_t)x;ph->cross_at[1]=(uint8_t)y;}
            else ok=0;
            if(!ok || !ph->ncross){snprintf(ph->missing,sizeof ph->missing,"cross_rivals: pairs and rounds");return 0;}
        }
    }
    {   const char *jo=NULL;int jl=0;
        const int jt=mjson_find(j,l,"$.joint_rounds",&jo,&jl);
        if(jt!=MJSON_TOK_INVALID && (jt!=MJSON_TOK_OBJECT || !parse_joint_rounds(jo,jl,ph))) {
            snprintf(ph->missing,sizeof ph->missing,"joint_rounds: invalid/incomplete slot programme");return 0;
        }
    }
    NUM("$.qualify",qualify,0,64);
    NUM("$.qualify_groups",qualify_groups,0,EXP_CE_MAX_GROUPS);
    NUM("$.qualify_best",qualify_best,0,EXP_CE_MAX_GROUPS);
    NUM("$.native_qualify_from",qualify_from,1,63);   /* first qualifying rank of a native league: the ranks above it are placed after the finals (own key: "qualify_from" already exists unread in Argentine data) */
    NUM("$.qualify_overall",qualify_overall,0,64);
    {int sc=0;if(mjson_get_bool(j,l,"$.skip_same_club",&sc)>0)ph->skip_same_club=(uint8_t)(sc!=0);}
    {int vp=0;if(mjson_get_bool(j,l,"$.vacancy_playoff",&vp)>0 && vp)ph->dead_gap=EXP_CE_DEAD_IF_FINALIST_EXCLUDED;}
    {double tr_=0;if(mjson_get_number(j,l,"$.title_rank",&tr_)>0 && tr_>=1 && tr_<=64)ph->title_rank=(uint8_t)tr_;}
    {double dg=0;if(mjson_get_number(j,l,"$.dead_gap",&dg)>0 && dg>=1 && dg<200)ph->dead_gap=(uint8_t)dg;}
    {int lv=0;if(mjson_get_bool(j,l,"$.only_if_level",&lv)>0 && lv)ph->dead_gap=EXP_CE_DEAD_ONLY_IF_LEVEL;}
    {double lv=0;if(mjson_get_number(j,l,"$.legs_level",&lv)>0 && lv>=1 && lv<=15){ph->dead_gap=EXP_CE_DEAD_ONLY_IF_LEGS_LEVEL;ph->legs_phase=(uint8_t)lv;}
     else {int lb=0;if(mjson_get_bool(j,l,"$.legs_level",&lb)>0 && lb)ph->dead_gap=EXP_CE_DEAD_ONLY_IF_LEGS_LEVEL;}}
    {int lv=0;if(mjson_get_bool(j,l,"$.cut_tie",&lv)>0 && lv)ph->dead_gap=EXP_CE_DEAD_ONLY_IF_CUT_TIE;}
    {int ug=0;if(mjson_get_bool(j,l,"$.uneven_groups",&ug)>0)ph->uneven_groups=(uint8_t)(ug!=0);}
    {int nv=0;if(mjson_get_bool(j,l,"$.neutral",&nv)>0)ph->neutral=(uint8_t)(nv!=0);}
    {   const char *ad=NULL;int al=0;
        if(mjson_find(j,l,"$.alt_days",&ad,&al)==MJSON_TOK_OBJECT) {
            double v=0;uint32_t z;char t[24];
            for(z=0;z<2u;++z) {
                char path[16];unsigned m=0,dd=0;
                snprintf(path,sizeof path,"$.days[%u]",(unsigned)z);
                if(!json_str(ad,al,path,t,sizeof t) || sscanf(t,"%2u-%2u",&m,&dd)!=2 || !m || m>12u || !dd || dd>31u) {
                    snprintf(ph->missing,sizeof ph->missing,"alt_days.days");return 0;
                }
                ph->alt_md[z]=(uint16_t)(m*100u+dd);
            }
            if(mjson_get_number(ad,al,"$.year",&v)>0 && v>=2026 && v<2200)ph->alt_year=(uint16_t)v;
            if(mjson_get_number(ad,al,"$.entrants_of",&v)>0 && v>0)ph->alt_of=(uint32_t)v;
            if(mjson_get_number(ad,al,"$.seed_from",&v)>0 && v>=1 && v<=250)ph->alt_from=(uint8_t)v;
            if(mjson_get_number(ad,al,"$.seed_to",&v)>0 && v>=1 && v<=250)ph->alt_to=(uint8_t)v;
            for(z=0;z<10u;++z) {
                char path[16];ExpandedClubKey k;
                snprintf(path,sizeof path,"$.clubs[%u]",(unsigned)z);
                if(!json_str(ad,al,path,t,sizeof t))break;
                if(!parse_club(t,WORLD_2627,&k)){snprintf(ph->missing,sizeof ph->missing,"alt_days.clubs");return 0;}
                ph->alt_clubs[ph->alt_nclubs++]=k.stable_club;
            }
            ph->alt_on=1u;
        }
    }
    NUM("$.source_phase",source_phase_p1,0,EXP_CE_MAX_PHASES);   /* 1-based phase */
    NUM("$.qualifier_rank",qualifier_rank,0,64);
    {   const char *ca=NULL;int cal=0;
        if(mjson_find(j,l,"$.cross_inputs",&ca,&cal)!=MJSON_TOK_INVALID) {
            int co=0,ck,ckl,cv,cvl,ct;
            if(mjson_find(j,l,"$.cross_inputs",&ca,&cal)!=MJSON_TOK_ARRAY) {
                snprintf(ph->missing,sizeof ph->missing,"cross_inputs");return 0;
            }
            while((co=mjson_next(ca,cal,co,&ck,&ckl,&cv,&cvl,&ct))>0) {
                double cid=0,ph1=0,rk=0;char kd[24];
                if(ct!=MJSON_TOK_OBJECT || ph->ncross_in>=4u ||
                   mjson_get_number(ca+cv,cvl,"$.competition",&cid)<=0 || cid<1 || cid>4294967295.0 ||
                   mjson_get_number(ca+cv,cvl,"$.phase",&ph1)<=0 || ph1<1 || ph1>EXP_CE_MAX_PHASES ||
                   !json_str(ca+cv,cvl,"$.kind",kd,sizeof kd)) {
                    snprintf(ph->missing,sizeof ph->missing,"cross_inputs");return 0;
                }
                if(!strcmp(kd,"TIE_LOSER")) {
                    ph->cross_in[ph->ncross_in].kind=1u;rk=0;
                } else if(!strcmp(kd,"GROUP_RANK")) {
                    if(mjson_get_number(ca+cv,cvl,"$.rank",&rk)<=0 || rk<1 || rk>64) {
                        snprintf(ph->missing,sizeof ph->missing,"cross_inputs rank");return 0;
                    }
                    ph->cross_in[ph->ncross_in].kind=2u;
                } else {snprintf(ph->missing,sizeof ph->missing,"cross_inputs kind");return 0;}
                ph->cross_in[ph->ncross_in].competition=(uint32_t)cid;
                ph->cross_in[ph->ncross_in].phase=(uint8_t)ph1;
                ph->cross_in[ph->ncross_in].rank=(uint8_t)rk;
                ++ph->ncross_in;
            }
            if(!ph->ncross_in){snprintf(ph->missing,sizeof ph->missing,"cross_inputs empty");return 0;}
        }
    }
    {
        const char *qa=NULL;int ql=0;
        int eo=0;
        if(mjson_find(j,l,"$.entry_only",&qa,&ql)!=MJSON_TOK_INVALID) {
            if(mjson_get_bool(j,l,"$.entry_only",&eo)<=0) {
                snprintf(ph->missing,sizeof ph->missing,"entry_only");return 0;
            }
            ph->entry_only=(uint8_t)(eo!=0);
        }
        if(mjson_find(j,l,"$.qualifier_phases",&qa,&ql)!=MJSON_TOK_INVALID) {
            int off=0,k,kl,v2,vl2,t2;unsigned previous=0u;
            if(mjson_find(j,l,"$.qualifier_phases",&qa,&ql)!=MJSON_TOK_ARRAY) {
                snprintf(ph->missing,sizeof ph->missing,"qualifier_phases");return 0;
            }
            while((off=mjson_next(qa,ql,off,&k,&kl,&v2,&vl2,&t2))>0) {
                double x=0;
                if(mjson_get_number(qa+v2,vl2,"$",&x)<=0 || x<1 || x>EXP_CE_MAX_PHASES ||
                   x!=(unsigned)x || (unsigned)x<=previous) {
                    snprintf(ph->missing,sizeof ph->missing,"qualifier_phases: invalid/duplicate/order");return 0;
                }
                previous=(unsigned)x;ph->qualifier_mask|=(uint16_t)(1u<<(previous-1u));
            }
            if(!ph->qualifier_mask) {
                snprintf(ph->missing,sizeof ph->missing,"qualifier_phases: empty");return 0;
            }
        }
    }
    NUM("$.take_from",take_from,0,64);
    NUM("$.take_to",take_to,0,64);
    {   int pb=0;
        if(mjson_get_bool(j,l,"$.parallel",&pb)>0)ph->parallel=(uint8_t)(pb!=0);
    }
    {   const char *co=NULL;int cl=0;   /* pairing CONSTRAINED_POTS (read below) */
        if(mjson_find(j,l,"$.constrained_draw",&co,&cl)==MJSON_TOK_OBJECT && !parse_gspec(co,cl,ph)) {
            if(!ph->missing[0])snprintf(ph->missing,sizeof ph->missing,"constrained_draw");
            return 0;
        }
    }
    {   /* v00.13.357 allocation variants / qualified entrants */
        const char *va=NULL;int vl2=0;char et[16];
        if(mjson_find(j,l,"$.variants",&va,&vl2)==MJSON_TOK_ARRAY) {
            int vo=0,vk,vkl,vv,vvl,vt2;
            while((vo=mjson_next(va,vl2,vo,&vk,&vkl,&vv,&vvl,&vt2))>0) {
                double x=0;
                if(mjson_get_number(va+vv,vvl,"$",&x)>0 && x>=0 && x<=3)ph->variant_mask|=(uint8_t)(1u<<(unsigned)x);
            }
        }
        if(json_str(j,l,"$.entrants",et,sizeof et) && strcmp(et,"QUALIFIED")==0)ph->entrants_qualified=1u;
    }
    {   /* v00.13.355 bands and round template */
        const char *bo=NULL,*ta=NULL;int bl=0,tl=0;
        if(mjson_find(j,l,"$.bands",&bo,&bl)==MJSON_TOK_OBJECT) {
            double x=0;
            if(mjson_get_number(bo,bl,"$.size",&x)>0 && x>=2 && x<=64)ph->band_size=(uint8_t)x;
            if(mjson_get_number(bo,bl,"$.groups",&x)>0 && x>=1 && x<=EXP_CE_MAX_GROUPS)ph->band_groups=(uint8_t)x;
            if(mjson_get_number(bo,bl,"$.per_group",&x)>0 && x>=1 && x<=8)ph->band_per_group=(uint8_t)x;
            if(!ph->band_size || !ph->band_groups) {
                snprintf(ph->missing,sizeof ph->missing,"bands size/groups");return 0;
            }
        }
        {int ct=0;if(mjson_get_bool(j,l,"$.cross_template",&ct)>0)ph->cross_tpl=(uint8_t)(ct!=0);}
        {int pp=0;if(mjson_get_bool(j,l,"$.paired_pots",&pp)>0)ph->paired_pots=(uint8_t)(pp!=0);}
        {int sn=0;if(mjson_get_bool(j,l,"$.snake",&sn)>0)ph->snake=(uint8_t)(sn!=0);}
        {int gh=0;if(mjson_get_bool(j,l,"$.group_heads",&gh)>0)ph->group_heads=(uint8_t)(gh!=0);}
        {double zg=0;if(mjson_get_number(j,l,"$.zone_groups",&zg)>0 && zg>=2 && zg<=8)ph->zone_groups=(uint8_t)zg;}
        if(mjson_find(j,l,"$.round_template",&ta,&tl)==MJSON_TOK_ARRAY) {
            int ro=0,rk,rkl,rv,rvl,rt;
            while((ro=mjson_next(ta,tl,ro,&rk,&rkl,&rv,&rvl,&rt))>0) {
                int mo=0,mk,mkl,mv,mvl,mt;uint8_t nm=0,used[64]={0};
                if(rt!=MJSON_TOK_ARRAY || ph->ntpl_rounds>=16u){snprintf(ph->missing,sizeof ph->missing,"round_template rounds");return 0;}
                while((mo=mjson_next(ta+rv,rvl,mo,&mk,&mkl,&mv,&mvl,&mt))>0) {
                    double h=0,a=0;
                    if(mt!=MJSON_TOK_ARRAY || nm>=16u ||
                       mjson_get_number(ta+rv+mv,mvl,"$[0]",&h)<=0 || mjson_get_number(ta+rv+mv,mvl,"$[1]",&a)<=0 ||
                       h<0 || a<0 || h>63 || a>63 || h==a || used[(int)h] || used[(int)a]) {
                        snprintf(ph->missing,sizeof ph->missing,"round_template match");return 0;
                    }
                    used[(int)h]=used[(int)a]=1u;
                    ph->tpl[ph->ntpl_rounds][nm][0]=(uint8_t)h;ph->tpl[ph->ntpl_rounds][nm][1]=(uint8_t)a;++nm;
                }
                if(!nm || (ph->ntpl_rounds && nm!=ph->ntpl_matches)){snprintf(ph->missing,sizeof ph->missing,"round_template size");return 0;}
                ph->ntpl_matches=nm;++ph->ntpl_rounds;
            }
        }
    }
    {   /* v00.13.355 display names (viewer only) */
        const char *ga=NULL;int gl=0;
        (void)json_str(j,l,"$.name",ph->name,sizeof ph->name);
        if(mjson_find(j,l,"$.group_labels",&ga,&gl)==MJSON_TOK_ARRAY) {
            int go=0,gk,gkl,gv,gvl,gt;unsigned gi=0u;
            while((go=mjson_next(ga,gl,go,&gk,&gkl,&gv,&gvl,&gt))>0 && gi<EXP_CE_MAX_GROUPS) {
                if(gt==MJSON_TOK_STRING && gvl>=3 && gvl-2<(int)sizeof ph->group_label[0]) {
                    memcpy(ph->group_label[gi],ga+gv+1,(size_t)gvl-2u);
                    ph->group_label[gi][gvl-2]=0;
                }
                ++gi;
            }
        }
    }
    {   /* "interim_pots":{"hi":[11,12,13,14],"lo":[21,22,23,24]} */
        const char *ip=NULL;int il=0;
        if(mjson_find(j,l,"$.interim_pots",&ip,&il)==MJSON_TOK_OBJECT) {
            uint32_t side;
            for(side=0;side<2u;++side) {
                const char *a=NULL;int al=0,off=0,ko,kl,vo,vl,vt;
                if(mjson_find(ip,il,side?"$.lo":"$.hi",&a,&al)!=MJSON_TOK_ARRAY){snprintf(ph->missing,sizeof ph->missing,"interim_pots");return 0;}
                while((off=mjson_next(a,al,off,&ko,&kl,&vo,&vl,&vt))>0) {
                    char nb[8];double dv;
                    if(vt!=MJSON_TOK_NUMBER || vl>=(int)sizeof nb || (side?ph->nlo:ph->nhi)>=8u){snprintf(ph->missing,sizeof ph->missing,"interim_pots rank");return 0;}
                    memcpy(nb,a+vo,(size_t)vl);nb[vl]=0;dv=atof(nb);
                    if(dv<1||dv>128){snprintf(ph->missing,sizeof ph->missing,"interim_pots rank");return 0;}
                    if(side)ph->lo[ph->nlo++]=(uint8_t)dv;else ph->hi[ph->nhi++]=(uint8_t)dv;
                }
            }
            if(ph->nhi!=ph->nlo || !ph->nhi){snprintf(ph->missing,sizeof ph->missing,"interim_pots sizes");return 0;}
        }
    }
    NUM("$.byes",byes,0,64);
    NUM("$.higher_home",higher_home,0,2);
    {int b=0;if(mjson_get_bool(j,l,"$.large_round",&b)>0)ph->large_round=(uint8_t)(b!=0);
     b=0;if(mjson_get_bool(j,l,"$.campaign_seed",&b)>0)ph->campaign_seed=(uint8_t)(b!=0);}
    {   int hd=0;if(mjson_get_bool(j,l,"$.host_draw",&hd)>0)ph->host_draw=(uint8_t)(hd!=0);
        hd=0;if(mjson_get_bool(j,l,"$.allow_same_group",&hd)>0)ph->allow_same_group=(uint8_t)(hd!=0);
        if(mjson_get_number(j,l,"$.first_edition_legs",&v)>0) {
            if(v<1 || v>2 || v!=(double)(int)v){snprintf(ph->missing,sizeof ph->missing,"first_edition_legs 1..2");return 0;}
            ph->first_edition_legs=(uint8_t)v;
        }
        NUM("$.empty_slots",empty_slots,1,64);
    }
#undef NUM
    if(json_str(j,l,"$.pairing",t,sizeof t)) {
        size_t i;
        for(i=0;i<sizeof k_pairings/sizeof k_pairings[0];++i)
            if(strcmp(t,k_pairings[i].n)==0)ph->pairing=k_pairings[i].v;
        if(!ph->pairing){snprintf(ph->missing,sizeof ph->missing,"pairing");return 0;}
    }
    if(ph->empty_slots && (ph->kind!=EXP_CE_PHASE_TABLE || ph->pairing!=EXP_CE_PAIR_POTS)) {
        snprintf(ph->missing,sizeof ph->missing,"empty_slots: TABLE POTS only");return 0;
    }
    {   double a=0,b=0;
        if(mjson_get_number(j,l,"$.head_ties[0]",&a)>0) {
            if(ph->pairing!=EXP_CE_PAIR_DRAW || mjson_get_number(j,l,"$.head_ties[1]",&b)<=0 ||
               a<1 || a>32 || b<1 || b>32 || a==b) {
                snprintf(ph->missing,sizeof ph->missing,"head_ties: DRAW, two different ties");return 0;
            }
            ph->head_tie[0]=(uint8_t)a;ph->head_tie[1]=(uint8_t)b;
        }
    }
    {   /* fixed groups by entry seed, entry-seed ties and the home side rule */
        const char *ga=NULL;int gl=0,go=0,gk,gkl,gv,gvl,gt,bv=0;
        double v=0;
        if(mjson_find(j,l,"$.group_slots",&ga,&gl)==MJSON_TOK_ARRAY) {
            while((go=mjson_next(ga,gl,go,&gk,&gkl,&gv,&gvl,&gt))>0) {
                int so=0,sk,skl,sv,svl,st;uint8_t ns=0u;
                if(gt!=MJSON_TOK_ARRAY || ph->ngslot>=8u){snprintf(ph->missing,sizeof ph->missing,"group_slots");return 0;}
                while((so=mjson_next(ga+gv,gvl,so,&sk,&skl,&sv,&svl,&st))>0) {
                    const unsigned long q=st==MJSON_TOK_NUMBER?strtoul(ga+gv+sv,NULL,10):0ul;
                    if(!q || q>EXP_CE_MAX_ENTRANTS || ns>=8u){snprintf(ph->missing,sizeof ph->missing,"group_slots seed");return 0;}
                    ph->gslot[ph->ngslot][ns++]=(uint8_t)q;
                }
                if(!ns || (ph->ngslot && ns!=ph->gslot_size)){snprintf(ph->missing,sizeof ph->missing,"group_slots size");return 0;}
                ph->gslot_size=ns;++ph->ngslot;
            }
        }
        if(mjson_get_bool(j,l,"$.entry_ties",&bv)>0)ph->entry_ties=(uint8_t)(bv!=0);
        {char hb[16];
         if(json_str(j,l,"$.home_by",hb,sizeof hb) && !strcmp(hb,"ENTRY_SEED"))ph->home_entry_seed=1u;}
        if(mjson_get_number(j,l,"$.home_by.rank_of",&v)>0 && v>0)ph->home_rank_comp=(uint32_t)v;
    }
    /* explicit data gap declared by the data author */
    if(json_str(j,l,"$.missing",t,sizeof t)) {
        snprintf(ph->missing,sizeof ph->missing,"%.79s",t);
    }
    ph->match=*mbase;
    if(ph->kind==EXP_CE_PHASE_KNOCKOUT)ph->match.needs_winner=1u;
    {   /* v311: a group phase whose drawn matches are decided on penalties plays them like a
         * single-leg tie that needs a winner (the table keeps the regulation draw) */
        const char *tp=NULL;int tl=0;
        if(ph->kind==EXP_CE_PHASE_TABLE &&
           ((tbase && tbase->draw_penalties) ||
            mjson_find(j,l,"$.table.draw_penalties",&tp,&tl)==MJSON_TOK_ARRAY))
            ph->match.needs_winner=1u;
    }
    if(mjson_find(j,l,"$.match",&o,&ol)==MJSON_TOK_OBJECT &&
       !ExpCeRules_ParseMatch(o,ol,&ph->match,&ph->match,&err)) {
        snprintf(ph->missing,sizeof ph->missing,"%.24s: %.50s",err.field,err.reason);
        return 0;
    }
    if(ph->kind==EXP_CE_PHASE_TABLE) {
        ph->table=*tbase;
        if(mjson_find(j,l,"$.table",&o,&ol)==MJSON_TOK_OBJECT &&
           !ExpCeRules_ParseTable(o,ol,&ph->table,&ph->table,&err)) {
            snprintf(ph->missing,sizeof ph->missing,"%.24s: %.50s",err.field,err.reason);
            return 0;
        }
    }
    {   /* v00.13.388 "draw_within_groups": a DRAW knockout round pairs only clubs of one group */
        int dg=0,da=0;
        if(mjson_get_bool(j,l,"$.draw_by_association",&da)>0 && da) {
            if(ph->kind!=EXP_CE_PHASE_KNOCKOUT || ph->pairing!=EXP_CE_PAIR_DRAW) {
                snprintf(ph->missing,sizeof ph->missing,"draw_by_association: KNOCKOUT DRAW only");return 0;
            }
            ph->draw_by_assoc=1u;ph->draw_in_groups=1u;
        }
        if(mjson_get_bool(j,l,"$.draw_within_groups",&dg)>0 && dg) {
            if(ph->kind!=EXP_CE_PHASE_KNOCKOUT || ph->pairing!=EXP_CE_PAIR_DRAW) {
                snprintf(ph->missing,sizeof ph->missing,"draw_within_groups: KNOCKOUT DRAW only");return 0;
            }
            ph->draw_in_groups=1u;
            {   double gc=0;
                if(mjson_get_number(j,l,"$.draw_groups",&gc)>0) {
                    if(gc<2 || gc>16 || gc!=(double)(int)gc){snprintf(ph->missing,sizeof ph->missing,"draw_groups 2..16");return 0;}
                    ph->draw_group_count=(uint8_t)gc;
                }
            }
        }
    }
    if(mjson_find(j,l,"$.first_year_pairs",&o,&ol)==MJSON_TOK_ARRAY) {
        int po=0,pk,pkl,pv,pvl,pt;
        if(ph->pairing!=EXP_CE_PAIR_DRAW){snprintf(ph->missing,sizeof ph->missing,"first_year_pairs: DRAW only");return 0;}
        while((po=mjson_next(o,ol,po,&pk,&pkl,&pv,&pvl,&pt))>0) {
            double a=0,b=0;
            if(pt!=MJSON_TOK_ARRAY || ph->nfixed_pairs>=32u || mjson_get_number(o+pv,pvl,"$[0]",&a)<=0 ||
               mjson_get_number(o+pv,pvl,"$[1]",&b)<=0 || a<1 || b<1 || a>255 || b>255) {
                snprintf(ph->missing,sizeof ph->missing,"first_year_pairs");return 0;
            }
            ph->fixed_pairs[ph->nfixed_pairs][0]=(uint8_t)a;ph->fixed_pairs[ph->nfixed_pairs][1]=(uint8_t)b;++ph->nfixed_pairs;
        }
    }
    if(mjson_find(j,l,"$.host_rule",&o,&ol)==MJSON_TOK_OBJECT) {
        double cc=0,cid=0,dv=0;
        char ht[32];
        if(json_str(o,ol,"$.type",ht,sizeof ht) && strcmp(ht,"ENTRY_SEED_HOSTS")==0) {
            int b=0;
            if(ph->kind!=EXP_CE_PHASE_KNOCKOUT){snprintf(ph->missing,sizeof ph->missing,"host_rule: KNOCKOUT only");return 0;}
            ph->host_mode=3u;
            if(mjson_get_bool(o,ol,"$.first_edition_order",&b)>0)ph->first_host_order=(uint8_t)(b!=0);
        } else if(json_str(o,ol,"$.type",ht,sizeof ht) && strcmp(ht,"LEAGUE_PRIORITY_HOSTS")==0) {
            const char *la=NULL;int lal=0;uint32_t li;
            if(ph->kind!=EXP_CE_PHASE_KNOCKOUT || ph->match.legs!=1u) {
                snprintf(ph->missing,sizeof ph->missing,"host_rule: single-leg KNOCKOUT only");return 0;
            }
            if(mjson_find(o,ol,"$.leagues",&la,&lal)!=MJSON_TOK_ARRAY){snprintf(ph->missing,sizeof ph->missing,"host_rule leagues");return 0;}
            for(li=0u;li<8u;++li) {
                char key[40];double lc=0,lcid=0,ld=0,lp=0;
                snprintf(key,sizeof key,"$[%u].country",(unsigned)li);
                if(mjson_get_number(la,lal,key,&lc)<=0)break;
                snprintf(key,sizeof key,"$[%u].comp_id",(unsigned)li);
                if(mjson_get_number(la,lal,key,&lcid)<=0){snprintf(ph->missing,sizeof ph->missing,"host_rule league");return 0;}
                snprintf(key,sizeof key,"$[%u].division",(unsigned)li);
                if(mjson_get_number(la,lal,key,&ld)<=0 && ld!=0.0){snprintf(ph->missing,sizeof ph->missing,"host_rule league");return 0;}
                snprintf(key,sizeof key,"$[%u].priority",(unsigned)li);
                if(mjson_get_number(la,lal,key,&lp)<=0 || lp<1 || lp>250){snprintf(ph->missing,sizeof ph->missing,"host_rule priority");return 0;}
                ph->host_prio_comp[li]=ExpCe_LeagueCompetitionId((uint8_t)lc,(uint8_t)lcid,(uint8_t)ld);
                ph->host_prio_val[li]=(uint8_t)lp;
                ph->nhost_prio=(uint8_t)(li+1u);
            }
            if(!ph->nhost_prio){snprintf(ph->missing,sizeof ph->missing,"host_rule leagues empty");return 0;}
            {double dp=0;if(mjson_get_number(o,ol,"$.default_priority",&dp)>0){
                if(dp<1 || dp>250){snprintf(ph->missing,sizeof ph->missing,"host_rule default_priority");return 0;}
                ph->host_prio_default=(uint8_t)dp;}}
            ph->host_mode=4u;
        } else if(json_str(o,ol,"$.type",ht,sizeof ht) &&
           (strcmp(ht,"SECOND_DRAWN_HOSTS")==0 || strcmp(ht,"LATE_ENTRANT_HOSTS")==0)) {
            if(ph->kind!=EXP_CE_PHASE_KNOCKOUT || ph->match.legs!=1u) {
                snprintf(ph->missing,sizeof ph->missing,"host_rule: single-leg KNOCKOUT only");return 0;
            }
            ph->host_mode=(uint8_t)(strcmp(ht,"SECOND_DRAWN_HOSTS")==0?1u:2u);
        } else
        if(!json_str(o,ol,"$.type",ht,sizeof ht) || strcmp(ht,"NON_MEMBER_HOSTS")!=0 ||
           mjson_get_number(o,ol,"$.league.country",&cc)<=0 ||
           mjson_get_number(o,ol,"$.league.comp_id",&cid)<=0 ||
           mjson_get_number(o,ol,"$.league.division",&dv)<=0) {
            snprintf(ph->missing,sizeof ph->missing,"host_rule");return 0;
        }
        else ph->host_nonmember_comp=ExpCe_LeagueCompetitionId((uint8_t)cc,(uint8_t)cid,(uint8_t)dv);
    }
    if(mjson_find(j,l,"$.fifa",&o,&ol)==MJSON_TOK_OBJECT) {
        double fi=0;
        int fb=0;
        char fs[32];
        if(mjson_get_number(o,ol,"$.importance",&fi)>0) {
            if(!ExpFifa_ImportanceValid((int)fi) || fi!=(double)(int)fi) {
                snprintf(ph->missing,sizeof ph->missing,"fifa.importance");return 0;
            }
            ph->fifa_importance=(uint8_t)fi;
        }
        if(mjson_get_bool(o,ol,"$.protect",&fb)>0)ph->fifa_protect=fb?1u:2u;
        if(json_str(o,ol,"$.seeding",fs,sizeof fs)) {
            if(strcmp(fs,"FIFA_RANKING")){snprintf(ph->missing,sizeof ph->missing,"fifa.seeding");return 0;}
            ph->fifa_seeding=1u;
        }
    }
    if(mjson_find(j,l,"$.window",&o,&ol)==MJSON_TOK_OBJECT) {
        if(!parse_window(o,ol,&ph->window,ph->missing,sizeof ph->missing))return 0;
        ph->has_window=1u;
    }
    if(mjson_find(j,l,"$.calendar",&o,&ol)==MJSON_TOK_OBJECT &&
       !parse_calendar_rules(o,ol,ph,ph->missing,sizeof ph->missing))return 0;
    if(mjson_find(j,l,"$.ties",&o,&ol)==MJSON_TOK_ARRAY) {
        /* "ties": [{"home":{"rank":1},"away":{"rank":2}}, {"home":{"loser":[1,1]},"away":{"winner":[1,2]}}] */
        int to=0,tk,tkl,tv,tvl,tt;
        while((to=mjson_next(o,ol,to,&tk,&tkl,&tv,&tvl,&tt))>0) {
            unsigned side;
            if(tt!=MJSON_TOK_OBJECT || ph->nties>=EXP_CE_MAX_ENTRANTS/2u){snprintf(ph->missing,sizeof ph->missing,"ties");return 0;}
            for(side=0u;side<2u;++side) {
                const char *sp=NULL;int sl=0;
                double a=0,b=0;
                uint8_t *x=ph->tsrc[ph->nties][side];
                if(mjson_find(o+tv,tvl,side?"$.away":"$.home",&sp,&sl)!=MJSON_TOK_OBJECT){
                    snprintf(ph->missing,sizeof ph->missing,"ties side");return 0;}
                if(mjson_get_number(sp,sl,"$.entry_seed",&a)>0 && a>=1 && a<=EXP_CE_MAX_ENTRANTS && a==(uint32_t)a){x[0]=6u;x[1]=(uint8_t)a;}
                else if(mjson_get_number(sp,sl,"$.rank",&a)>0 && a>=1 && a<=64){x[0]=1u;x[1]=(uint8_t)a;}
                else if(mjson_get_number(sp,sl,"$.winner[0]",&a)>0 && mjson_get_number(sp,sl,"$.winner[1]",&b)>0 &&
                        a>=0 && a<=EXP_CE_MAX_PHASES-1u && b>=1 && b<=EXP_CE_MAX_ENTRANTS/2u && a==(uint32_t)a && b==(uint32_t)b){x[0]=2u;x[1]=(uint8_t)a;x[2]=(uint8_t)b;}
                else if(mjson_get_number(sp,sl,"$.loser[0]",&a)>0 && mjson_get_number(sp,sl,"$.loser[1]",&b)>0 &&
                        a>=1 && a<=EXP_CE_MAX_PHASES-1u && b>=1 && b<=16){x[0]=3u;x[1]=(uint8_t)a;x[2]=(uint8_t)b;}
                else if(mjson_get_number(sp,sl,"$.group[0]",&a)>0 && mjson_get_number(sp,sl,"$.group[1]",&b)>0 &&
                        a>=1 && a<=EXP_CE_MAX_GROUPS && b>=1 && b<=16){x[0]=4u;x[1]=(uint8_t)a;x[2]=(uint8_t)b;
                    {double tp=0;int el=0;if(mjson_get_number(sp,sl,"$.group[2]",&tp)>0) {
                        if(tp<1 || tp>EXP_CE_MAX_PHASES){snprintf(ph->missing,sizeof ph->missing,"ties source");return 0;}
                        ph->tsrc_tp[ph->nties][side]=(uint8_t)tp;}
                     if(mjson_get_bool(sp,sl,"$.eligible",&el)>0 && el)ph->tsrc_tp[ph->nties][side]|=0x80u;}}
                else if(mjson_get_number(sp,sl,"$.overall",&a)>0 && a>=1 && a<=48 && a==(uint32_t)a){x[0]=10u;x[1]=(uint8_t)a;}   /* k-th club of the source table phase over ALL groups, record order */
                else if(mjson_get_number(sp,sl,"$.qualifier",&a)>0 && a>=1 && a<=48 && a==(uint32_t)a){x[0]=9u;x[1]=(uint8_t)a;}   /* k-th qualifier of the source table phase (all groups, record order) */
                else if(mjson_get_number(sp,sl,"$.third",&a)>0 && a>=0 && a<=3){x[0]=5u;x[1]=(uint8_t)a;}
                else if(mjson_get_number(sp,sl,"$.title[0]",&a)>0 && mjson_get_number(sp,sl,"$.title[1]",&b)>0 &&
                        a>=1 && a<=4 && b>=1 && b<=4){x[0]=11u;x[1]=(uint8_t)a;x[2]=(uint8_t)b;}
                else if(mjson_get_number(sp,sl,"$.half",&a)>0 && a>=1 && a<=2 && a==(uint32_t)a){x[0]=13u;x[1]=(uint8_t)a;}   /* winner of the paired half: 1 = the first tournament, 2 = this one */
                else if(mjson_get_number(sp,sl,"$.annual",&a)>0 && a>=1 && a<=48 && a==(uint32_t)a){x[0]=14u;x[1]=(uint8_t)a;
                    {double sv=-1;   /* "seat": n = relegation places excluded: the winner of the first tournament takes this place when it
                                      * finished below it in the annual table and outside the n worst of the multi-year average */
                    if(mjson_get_number(sp,sl,"$.seat",&sv)>0){if(sv<0 || sv>8){snprintf(ph->missing,sizeof ph->missing,"ties source");return 0;}x[2]=(uint8_t)(sv+1);}}}   /* k-th of the annual table of the paired halves */
                else if(mjson_get_number(sp,sl,"$.average_cut",&a)>0 && a>=1 && a<=48 && a==(uint32_t)a){
                    double sd=0;   /* clubs level on the promedios across the cut line of the `a` worst: side 1 = the worse by art. 62, 2 = the better */
                    if(mjson_get_number(sp,sl,"$.side",&sd)<=0 || (sd!=1 && sd!=2)){snprintf(ph->missing,sizeof ph->missing,"ties source");return 0;}
                    x[0]=15u;x[1]=(uint8_t)a;x[2]=(uint8_t)sd;}
                else if(mjson_get_number(sp,sl,"$.campaign",&a)>0 && a>=1 && a<=48 && a==(uint32_t)a){x[0]=12u;x[1]=(uint8_t)a;}
                else if((mjson_get_number(sp,sl,"$.best[0]",&a)>0 && mjson_get_number(sp,sl,"$.best[1]",&b)>0) &&
                        a>=1 && a<=EXP_CE_MAX_PHASES-1u && b>=1 && b<=48){x[0]=7u;x[1]=(uint8_t)a;x[2]=(uint8_t)b;}
                else if((mjson_get_number(sp,sl,"$.best_loser[0]",&a)>0 && mjson_get_number(sp,sl,"$.best_loser[1]",&b)>0) &&
                        a>=1 && a<=EXP_CE_MAX_PHASES-1u && b>=1 && b<=48){x[0]=8u;x[1]=(uint8_t)a;x[2]=(uint8_t)b;}
                else {snprintf(ph->missing,sizeof ph->missing,"ties source");return 0;}
            }
            ++ph->nties;
        }
    }
    if(mjson_find(j,l,"$.bottom",&o,&ol)==MJSON_TOK_OBJECT) {
        const char *a=NULL;int al=0,off=0,k2,kl2,v2,vl2,t2;double x=0;uint32_t g=0u;
        if(ph->kind!=EXP_CE_PHASE_TABLE || mjson_get_number(o,ol,"$.with_phase",&x)<=0 || x<1 || x>EXP_CE_MAX_PHASES ||
           mjson_find(o,ol,"$.groups",&a,&al)!=MJSON_TOK_ARRAY){snprintf(ph->missing,sizeof ph->missing,"bottom");return 0;}
        ph->bottom_with=(uint8_t)x;
        while((off=mjson_next(a,al,off,&k2,&kl2,&v2,&vl2,&t2))>0) {
            char by[12];
            if(t2!=MJSON_TOK_OBJECT || g>=4u || mjson_get_number(a+v2,vl2,"$.count",&x)<=0 || x<0 || x>32 ||
               mjson_get_string(a+v2,vl2,"$.by",by,sizeof by)<=0 || (strcmp(by,"PPG") && strcmp(by,"POINTS"))) {
                snprintf(ph->missing,sizeof ph->missing,"bottom.groups");return 0;
            }
            ph->bottom_count[g]=(uint8_t)x;ph->bottom_by[g++]=(uint8_t)(strcmp(by,"PPG")?2u:1u);
        }
        if(!g){snprintf(ph->missing,sizeof ph->missing,"bottom.groups");return 0;}
    }
    {int tt=0;if(mjson_get_bool(j,l,"$.title",&tt)>0)ph->title=(uint8_t)(tt!=0);}
    if(mjson_find(j,l,"$.compose",&o,&ol)==MJSON_TOK_OBJECT && !parse_compose(o,ol,ph)) {
        snprintf(ph->missing,sizeof ph->missing,"compose");return 0;
    }
    {int rb=0;if(mjson_get_bool(j,l,"$.rating_blocks",&rb)>0)ph->rating_blocks=(uint8_t)(rb!=0);}
    if(mjson_find(j,l,"$.seeding",&o,&ol)==MJSON_TOK_OBJECT && !parse_seeding(o,ol,ph)) {
        snprintf(ph->missing,sizeof ph->missing,"seeding");return 0;
    }
    {   /* v00.13.357 group-phase sources, best thirds, third mapping, tie days */
        double x=0;
        if(mjson_get_number(j,l,"$.source_table_phase",&x)>0 && x>=1 && x<=EXP_CE_MAX_PHASES)ph->src_tphase=(uint8_t)x;
        if(mjson_find(j,l,"$.best_thirds",&o,&ol)==MJSON_TOK_OBJECT) {
            static const char *xc[]={"","GROUP_POSITION","POINTS","GOAL_DIFF","GOALS_FOR","AWAY_GOALS_FOR",
                                     "WINS","AWAY_WINS","DISCIPLINE","ACCESS_LIST","INTERIM_RANK",
                                     "OPP_POINTS","OPP_GOAL_DIFF","OPP_GOALS_FOR","FIFA_RANK"};
            const char *a=NULL;int al=0,off=0,k2,kl2,v2,vl2,t2;
            if(mjson_get_number(o,ol,"$.count",&x)<=0 || x<1 || x>8){snprintf(ph->missing,sizeof ph->missing,"best_thirds.count");return 0;}
            ph->thirds_count=(uint8_t)x;
            if(mjson_find(o,ol,"$.cross",&a,&al)==MJSON_TOK_ARRAY)
                while((off=mjson_next(a,al,off,&k2,&kl2,&v2,&vl2,&t2))>0 && ph->nthirds_cross<12u) {
                    char nb[24];unsigned q;int f=0;
                    if(t2!=MJSON_TOK_STRING || vl2-2>=(int)sizeof nb)break;
                    memcpy(nb,a+v2+1,(size_t)(vl2-2));nb[vl2-2]=0;
                    for(q=1;q<sizeof xc/sizeof xc[0];++q)if(!strcmp(nb,xc[q])){ph->thirds_cross[ph->nthirds_cross++]=(uint8_t)q;f=1;}
                    if(!f){snprintf(ph->missing,sizeof ph->missing,"best_thirds.cross %.40s",nb);return 0;}
                }
            if(!ph->nthirds_cross){snprintf(ph->missing,sizeof ph->missing,"best_thirds.cross");return 0;}
        }
        if(mjson_find(j,l,"$.third_mapping",&o,&ol)==MJSON_TOK_ARRAY) {
            /* ["ABCD:ADBC", ...]: qualifying third groups : group per column */
            int off=0,k2,kl2,v2,vl2,t2;
            while((off=mjson_next(o,ol,off,&k2,&kl2,&v2,&vl2,&t2))>0) {
                char rw[16];unsigned q,colon=0;
                if(t2!=MJSON_TOK_STRING || vl2-2>=(int)sizeof rw || ph->nthird_rows>=15u){snprintf(ph->missing,sizeof ph->missing,"third_mapping");return 0;}
                memcpy(rw,o+v2+1,(size_t)(vl2-2));rw[vl2-2]=0;
                for(q=0;rw[q] && rw[q]!=':';++q)if(rw[q]<'A' || rw[q]>'P'){snprintf(ph->missing,sizeof ph->missing,"third_mapping row");return 0;}
                colon=q;
                if(rw[colon]!=':' || strlen(rw+colon+1u)!=4u){snprintf(ph->missing,sizeof ph->missing,"third_mapping row");return 0;}
                ph->third_key[ph->nthird_rows]=0u;
                for(q=0;q<colon;++q)ph->third_key[ph->nthird_rows]|=(uint16_t)(1u<<(rw[q]-'A'));
                for(q=0;q<4u;++q)ph->third_val[ph->nthird_rows][q]=(uint8_t)(rw[colon+1u+q]-'A');
                ++ph->nthird_rows;
            }
        }
        if(mjson_find(j,l,"$.first_edition_tie_days",&o,&ol)==MJSON_TOK_ARRAY) {
            int off=0,k2,kl2,v2,vl2,t2;
            while((off=mjson_next(o,ol,off,&k2,&kl2,&v2,&vl2,&t2))>0) {
                unsigned y,m,dd;char t3[16];int32_t idx=0;
                if(t2!=MJSON_TOK_STRING || vl2!=12 || ph->ntie_days>=EXP_CE_MAX_ENTRANTS){snprintf(ph->missing,sizeof ph->missing,"first_edition_tie_days");return 0;}
                memcpy(t3,o+v2+1,10u);t3[10]=0;
                if(sscanf(t3,"%4u-%2u-%2u",&y,&m,&dd)!=3 ||
                   !ExpandedWorld_DateToIndex((ExpandedWorldDate){(uint16_t)y,(uint8_t)m,(uint8_t)dd},&idx)){
                    snprintf(ph->missing,sizeof ph->missing,"first_edition_tie_days date");return 0;}
                ph->tie_days[ph->ntie_days++]=idx;
            }
        }
    }
    if(mjson_find(j,l,"$.pairs",&o,&ol)==MJSON_TOK_ARRAY) {
        /* "pairs": [[homeGroup,homeRank,awayGroup,awayRank], ...] (GROUP_TABLE) */
        int po2=0,pk2,pkl2,pv2,pvl2,pt2;
        while((po2=mjson_next(o,ol,po2,&pk2,&pkl2,&pv2,&pvl2,&pt2))>0) {
            double q[4];
            unsigned z;
            if(pt2!=MJSON_TOK_ARRAY || ph->ngp>=8u){snprintf(ph->missing,sizeof ph->missing,"pairs");return 0;}
            for(z=0u;z<4u;++z) {
                char path[8];
                snprintf(path,sizeof path,"$[%u]",z);
                if(mjson_get_number(o+pv2,pvl2,path,&q[z])<=0 || q[z]<1 || q[z]>16){
                    snprintf(ph->missing,sizeof ph->missing,"pairs values");return 0;}
                ph->gp[ph->ngp][z]=(uint8_t)q[z];
            }
            ++ph->ngp;
        }
    }
    if(mjson_find(j,l,"$.after_phase_end",&o,&ol)==MJSON_TOK_OBJECT) {
        /* "after_phase_end": {"phase": 0, "days": [8, 11]} */
        double av=0;const char *da=NULL;int dl=0,doff=0,dko,dkl,dvo,dvl,dvt;
        if(mjson_get_number(o,ol,"$.phase",&av)<=0 || av<0 || av>6 ||
           mjson_find(o,ol,"$.days",&da,&dl)!=MJSON_TOK_ARRAY) {
            snprintf(ph->missing,sizeof ph->missing,"after_phase_end");return 0;
        }
        ph->rel_anchor=(uint8_t)av;
        while((doff=mjson_next(da,dl,doff,&dko,&dkl,&dvo,&dvl,&dvt))>0) {
            double dv=0;char nb[16];
            if(dvt!=MJSON_TOK_NUMBER || dvl>=(int)sizeof nb || ph->nrel>=4u){
                snprintf(ph->missing,sizeof ph->missing,"after_phase_end.days");return 0;}
            memcpy(nb,da+dvo,(size_t)dvl);nb[dvl]=0;dv=atof(nb);
            if(dv<1 || dv>200 || (ph->nrel && (uint16_t)dv<=ph->rel[ph->nrel-1u])){
                snprintf(ph->missing,sizeof ph->missing,"after_phase_end.days 1..200 ascending");return 0;}
            ph->rel[ph->nrel++]=(uint16_t)dv;
        }
        if(!ph->nrel){snprintf(ph->missing,sizeof ph->missing,"after_phase_end.days empty");return 0;}
    }
    if(mjson_find(j,l,"$.first_edition_days",&o,&ol)==MJSON_TOK_ARRAY) {
        int off=0,ko,kl,vo,vl,vt;
        while((off=mjson_next(o,ol,off,&ko,&kl,&vo,&vl,&vt))>0) {
            unsigned y,m,dd;
            char t2[16];
            int32_t idx=0;
            if(vt!=MJSON_TOK_STRING || vl!=12 || ph->ndays>=40u) {
                snprintf(ph->missing,sizeof ph->missing,"first_edition_days");return 0;
            }
            memcpy(t2,o+vo+1,10u);t2[10]=0;
            if(sscanf(t2,"%4u-%2u-%2u",&y,&m,&dd)!=3 ||
               !ExpandedWorld_DateToIndex((ExpandedWorldDate){(uint16_t)y,
                   (uint8_t)m,(uint8_t)dd},&idx)) {
                snprintf(ph->missing,sizeof ph->missing,"first_edition_days date");
                return 0;
            }
            ph->days[ph->ndays++]=idx;
        }
    }
    if(mjson_find(j,l,"$.first_edition_group_days",&o,&ol)==MJSON_TOK_ARRAY) {
        /* one array of round dates per group (group order 1..groups) */
        int goff=0,gk,gkl,gvo,gvl,gvt;
        uint32_t g=0u;
        if(ph->kind!=EXP_CE_PHASE_TABLE || !ph->ndays) {
            snprintf(ph->missing,sizeof ph->missing,"first_edition_group_days needs first_edition_days");return 0;
        }
        while((goff=mjson_next(o,ol,goff,&gk,&gkl,&gvo,&gvl,&gvt))>0) {
            int roff=0,rk,rkl,rvo,rvl,rvt;
            uint32_t rr=0u;
            if(gvt!=MJSON_TOK_ARRAY || g>=EXP_CE_MAX_GROUPS){snprintf(ph->missing,sizeof ph->missing,"first_edition_group_days");return 0;}
            while((roff=mjson_next(o+gvo,gvl,roff,&rk,&rkl,&rvo,&rvl,&rvt))>0) {
                unsigned y,m,dd;
                char t2[16];
                int32_t idx=0,delta;
                if(rvt!=MJSON_TOK_STRING || rvl!=12 || rr>=ph->ndays){snprintf(ph->missing,sizeof ph->missing,"first_edition_group_days round");return 0;}
                memcpy(t2,o+gvo+rvo+1,10u);t2[10]=0;
                if(sscanf(t2,"%4u-%2u-%2u",&y,&m,&dd)!=3 ||
                   !ExpandedWorld_DateToIndex((ExpandedWorldDate){(uint16_t)y,(uint8_t)m,(uint8_t)dd},&idx)){
                    snprintf(ph->missing,sizeof ph->missing,"first_edition_group_days date");return 0;}
                delta=idx-ph->days[rr];
                if(delta<-7 || delta>7){snprintf(ph->missing,sizeof ph->missing,"first_edition_group_days offset");return 0;}
                ph->gday_off[g][rr]=(int8_t)delta;
                ++rr;
            }
            if(rr!=ph->ndays){snprintf(ph->missing,sizeof ph->missing,"first_edition_group_days rounds");return 0;}
            ++g;
        }
        if(g!=ph->groups){snprintf(ph->missing,sizeof ph->missing,"first_edition_group_days groups");return 0;}
        ph->has_gdays=1u;
    }
    return 1;
}
/* Optional finals on league_calendar.json rows. No extra competition ID,
 * no independent schedule; validate all opt-ins before changing definitions. */
int ExpCe_LoadLeagueFinals(const char *json,int len,uint16_t world)
{
    const char *arr=NULL;
    int alen=0,off=0,ko,kl,vo,vl,vt,added=0,rc=-1;
    double schema=0;
    ExpCeDef **staged=NULL;
    uint32_t i;
    if(!json || mjson_get_number(json,len,"$.schema",&schema)<=0 || schema!=1 ||
       mjson_find(json,len,"$.leagues",&arr,&alen)!=MJSON_TOK_ARRAY)return -1;
    staged=(ExpCeDef **)calloc(s_ce.ndefs?s_ce.ndefs:1u,sizeof *staged);
    if(!staged)return -1;
    while((off=mjson_next(arr,alen,off,&ko,&kl,&vo,&vl,&vt))>0) {
        const char *row=arr+vo,*o=NULL,*phases=NULL;
        int ol=0,pl=0,po=0,pk,pkl,pv,pvl,pt;
        double country=0,comp=0,div=0,qual=0,from=1;
        int pp=0;
        ExpCeDef *d,*copy;
        if(mjson_find(row,vl,"$.finals",&o,&ol)==MJSON_TOK_INVALID)continue;
        if(vt!=MJSON_TOK_OBJECT || mjson_find(row,vl,"$.finals",&o,&ol)!=MJSON_TOK_OBJECT ||
           mjson_get_number(row,vl,"$.team_number",&country)<=0 ||
           mjson_get_number(row,vl,"$.comp_id",&comp)<=0 ||
           mjson_get_number(row,vl,"$.division",&div)<=0 ||
           country<0 || country>254 || comp<0 || comp>255 || div<0 || div>15 ||
           country!=(double)(uint8_t)country || comp!=(double)(uint8_t)comp ||
           div!=(double)(uint8_t)div ||
           mjson_get_number(o,ol,"$.qualify",&qual)<=0 || qual<2 || qual>64 ||
           qual!=(double)(uint8_t)qual ||
           mjson_find(o,ol,"$.phases",&phases,&pl)!=MJSON_TOK_ARRAY)goto done;
        d=def_find(ExpCe_LeagueCompetitionId((uint8_t)country,(uint8_t)comp,(uint8_t)div));
        if(!d) {
            /* v309: a finals row of a league this world does not define (e.g. a
             * reduced test/mod league set) is not an error of the others */
            fprintf(stderr,"[ce-engine] LEAGUE_FINALS_SKIPPED country=%u comp=%u "
                "division=%u reason=league-not-defined-in-this-world\n",
                (unsigned)country,(unsigned)comp,(unsigned)div);
            continue;
        }
        if(d->world!=world || d->origin!=EXP_CE_ORIGIN_LEAGUE ||
           d->nphases!=1u || d->missing[0] || qual>d->clubs)goto done;
        i=(uint32_t)(d-s_ce.defs);
        if(staged[i])goto done;
        copy=(ExpCeDef *)malloc(sizeof *copy);
        if(!copy)goto done;
        staged[i]=copy;*copy=*d;
        if(mjson_get_number(o,ol,"$.qualify_from",&from)>0 &&
           (from<1 || from>qual-1 || from!=(double)(uint8_t)from))goto done;
        if(mjson_get_bool(o,ol,"$.promotion_playoff",&pp)>0)copy->promotion_playoff=(uint8_t)(pp!=0);
        pp=0;
        if(mjson_get_bool(o,ol,"$.title_regular",&pp)>0)copy->title_regular=(uint8_t)(pp!=0);
        {   /* v311: "skip_if_gap": {"hi_rank":3,"lo_rank":4,"points_greater_than":14} */
            const char *go=NULL;int gl=0;
            double ghi=0,glo=0,gmin=0;
            if(mjson_find(o,ol,"$.skip_if_gap",&go,&gl)==MJSON_TOK_OBJECT) {
                if(mjson_get_number(go,gl,"$.hi_rank",&ghi)<=0 || mjson_get_number(go,gl,"$.lo_rank",&glo)<=0 ||
                   mjson_get_number(go,gl,"$.points_greater_than",&gmin)<=0 ||
                   ghi<1 || glo<=ghi || glo>64 || gmin<1 || gmin>99)goto done;
                copy->fin_gap_hi=(uint8_t)ghi;copy->fin_gap_lo=(uint8_t)glo;copy->fin_gap_min=(uint8_t)gmin;
            }
        }
        copy->phases[0].qualify=(uint8_t)qual;
        copy->phases[0].qualify_from=(uint8_t)from;
        while((po=mjson_next(phases,pl,po,&pk,&pkl,&pv,&pvl,&pt))>0) {
            ExpCePhaseDef *ph;
            if(pt!=MJSON_TOK_OBJECT || copy->nphases>=EXP_CE_MAX_PHASES)goto done;
            ph=&copy->phases[copy->nphases++];
            if(!parse_phase(phases+pv,pvl,&copy->phases[0].table,
                &copy->phases[0].match,ph) || ph->kind!=EXP_CE_PHASE_KNOCKOUT)goto done;
        }
        if(po<0 || copy->nphases<2u || !def_check(copy))goto done;
        /* Check qualifier count and byes now, not halfway through the season. */
        {uint32_t p,n=(uint32_t)(qual-from+1.0);
         for(p=1u;p<copy->nphases;++p){
             const ExpCePhaseDef *ph=&copy->phases[p];
             if(ph->pairing==EXP_CE_PAIR_SOURCES) {   /* v311: bracket graph, validate references */
                 uint32_t tt,ss;
                 if(!ph->nties)goto done;
                 for(tt=0u;tt<ph->nties;++tt)
                     for(ss=0u;ss<2u;++ss) {
                         const uint8_t *x=ph->tsrc[tt][ss];
                         if(x[0]==1u){ if(x[1]<(uint8_t)(from) || x[1]>(uint8_t)qual)goto done; }
                         else if(x[0]==2u || x[0]==3u) {
                             if(x[1]<1u || x[1]>=p || copy->phases[x[1]].kind!=EXP_CE_PHASE_KNOCKOUT ||
                                x[2]<1u || x[2]>(copy->phases[x[1]].pairing==EXP_CE_PAIR_SOURCES?
                                                 copy->phases[x[1]].nties:255u))goto done;
                         } else goto done;
                     }
                 n=ph->nties; /* ties of the last SOURCES phase decide the closing arithmetic */
                 continue;
             }
             if((ph->pairing!=EXP_CE_PAIR_RESEED_TABLE &&
                 (p<2u || (ph->pairing!=EXP_CE_PAIR_SEEDED && ph->pairing!=EXP_CE_PAIR_BRACKET))) ||
                n<ph->byes+2u ||
                ((n-ph->byes)&1u))goto done;
             n=ph->byes+(n-ph->byes)/2u;
         }
         if(n!=1u)goto done;}
        copy->rules_hash=def_hash(copy);
        ++added;
    }
    if(off<0)goto done;
    for(i=0;i<s_ce.ndefs;++i)if(staged[i])s_ce.defs[i]=*staged[i];
    rc=added;
done:
    for(i=0;i<s_ce.ndefs;++i)free(staged[i]);
    free(staged);return rc;
}
/* v311: the shared pool clubs of one league division (stable keys); replaces the list. The
 * definition must be an independent regional pyramid. 1 ok. */
int ExpCe_SetPoolClubs(uint8_t country,uint8_t comp_id,uint8_t division,const uint32_t *keys,uint32_t n)
{
    ExpCeDef *d=(ExpCeDef *)def_find(ExpCe_LeagueCompetitionId(country,comp_id,division));
    uint32_t i,j;
    if(!d || d->origin!=EXP_CE_ORIGIN_LEAGUE || n>EXP_CE_MAX_POOL || (n && !keys))return 0;
    for(i=0u;i<n;++i) {
        if(!keys[i])return 0;
        for(j=0u;j<i;++j)if(keys[j]==keys[i])return 0;
    }
    memset(d->pool_clubs,0,sizeof d->pool_clubs);
    for(i=0u;i<n;++i)d->pool_clubs[i]=keys[i];
    d->pool_n=(uint8_t)n;
    d->rules_hash=def_hash(d);
    return 1;
}
/* "pool": {"direct":N,"playoff":0|1} on a league_calendar.json row; the pool clubs come from
 * ExpCe_SetPoolClubs. A play-out needs the row's "playout" (rules/days). */
/* v340: "exchange": {"champion_competition": id, "relegate_rank": N, "routing":
 * [{"division": d, "clubs": ["44:5", ...]}, ...]} on a league_calendar.json row. */
int ExpCe_LoadLeagueExchanges(const char *json,int len,uint16_t world)
{
    const char *arr=NULL;
    int alen=0,off=0,ko,kl,vo,vl,vt,applied=0;
    double schema=0;
    if(!json || mjson_get_number(json,len,"$.schema",&schema)<=0 || schema!=1 ||
       mjson_find(json,len,"$.leagues",&arr,&alen)!=MJSON_TOK_ARRAY)return -1;
    while((off=mjson_next(arr,alen,off,&ko,&kl,&vo,&vl,&vt))>0) {
        const char *row=arr+vo,*o=NULL,*rt=NULL;
        int ol=0,rl=0,roff=0,rko,rkl,rvo,rvl,rvt;
        double country=0,comp=0,div=0,champ=0,rank=0;
        ExpCeDef *d;
        uint32_t n=0u;
        double po=0,rel=0,br0=0,br1=0;
        int promo;
        if(vt!=MJSON_TOK_OBJECT || mjson_find(row,vl,"$.exchange",&o,&ol)!=MJSON_TOK_OBJECT)continue;
        promo=mjson_get_number(o,ol,"$.playoff_competition",&po)>0;
        if(promo && (po<1 || mjson_get_number(o,ol,"$.relegate_from",&rel)<=0 || rel<2 || rel>15 ||
                     mjson_get_number(o,ol,"$.bracket_a",&br0)<=0 || br0<1 ||
                     mjson_get_number(o,ol,"$.bracket_b",&br1)<=0 || br1<1))return -1;
        if(mjson_get_number(row,vl,"$.team_number",&country)<=0 ||
           mjson_get_number(row,vl,"$.comp_id",&comp)<=0 ||
           mjson_get_number(row,vl,"$.division",&div)<=0 ||
           (!promo && (mjson_get_number(o,ol,"$.champion_competition",&champ)<=0 || champ<1 ||
                       mjson_get_number(o,ol,"$.relegate_rank",&rank)<=0 || rank<2 || rank>15)) ||
           mjson_find(o,ol,"$.routing",&rt,&rl)!=MJSON_TOK_ARRAY)return -1;
        d=(ExpCeDef *)def_find(ExpCe_LeagueCompetitionId((uint8_t)country,(uint8_t)comp,(uint8_t)div));
        if(!d)continue;
        if(d->world!=world || d->origin!=EXP_CE_ORIGIN_LEAGUE || d->missing[0] || d->nphases<1u)return -1;
        while((roff=mjson_next(rt,rl,roff,&rko,&rkl,&rvo,&rvl,&rvt))>0) {
            const char *g=rt+rvo,*cl=NULL;
            int gl=rvl,cll=0,coff=0,cko,ckl,cvo,cvl,cvt;
            double dv=0;
            if(rvt!=MJSON_TOK_OBJECT || mjson_get_number(g,gl,"$.division",&dv)<=0 || dv<0 || dv>15 ||
               mjson_find(g,gl,"$.clubs",&cl,&cll)!=MJSON_TOK_ARRAY)return -1;
            while((coff=mjson_next(cl,cll,coff,&cko,&ckl,&cvo,&cvl,&cvt))>0) {
                char t[24];
                ExpandedClubKey k;
                if(cvt!=MJSON_TOK_STRING || cvl<3 || cvl>=(int)sizeof t || n>=16u)return -1;
                memcpy(t,cl+cvo+1,(size_t)cvl-2u);t[cvl-2]=0;
                if(!parse_club(t,world,&k))return -1;
                d->xch_route_club[n]=k.stable_club;d->xch_route_div[n]=(uint8_t)dv;++n;
            }
            if(coff<0)return -1;
        }
        if(roff<0 || !n)return -1;
        d->xch_on=1u;d->xch_rank=(uint8_t)rank;d->xch_nroute=(uint8_t)n;d->xch_champ=(uint32_t)champ;
        if(promo) {
            const char *pv=NULL;
            int pl=0,poff=0,pko,pkl,pvo,pvl,pvt;
            d->xch_nbr=2u;d->xch_br[0]=(uint32_t)br0;d->xch_br[1]=(uint32_t)br1;
            d->xch_po=(uint32_t)po;d->xch_rel_from=(uint8_t)rel;d->xch_nprev=0u;
            if(mjson_find(o,ol,"$.previous",&pv,&pl)==MJSON_TOK_ARRAY)
                while((poff=mjson_next(pv,pl,poff,&pko,&pkl,&pvo,&pvl,&pvt))>0) {
                    char t[24];
                    ExpandedClubKey k;
                    if(pvt!=MJSON_TOK_STRING || pvl<3 || pvl>=(int)sizeof t || d->xch_nprev>=16u)return -1;
                    memcpy(t,pv+pvo+1,(size_t)pvl-2u);t[pvl-2]=0;
                    if(!parse_club(t,world,&k))return -1;
                    d->xch_prev[d->xch_nprev++]=k.stable_club;
                }
        }
        d->rules_hash=def_hash(d);
        ++applied;
    }
    if(off<0)return -1;
    return applied;
}
/* v331: "match_override": {bench, subs, windows, halftime_free, et_extra_subs, et_extra_windows,
 * provenance} on a league_calendar.json row: the REAL substitution regulation of that league, applied
 * on top of every phase's OG-native match rules (bench/subs from leagues.json). Only the substitution
 * fields are read; a malformed or invalid override fails the whole load (no silent default). */
int ExpCe_LoadLeagueMatchOverrides(const char *json,int len,uint16_t world)
{
    const char *arr=NULL;
    int alen=0,off=0,ko,kl,vo,vl,vt,applied=0;
    double schema=0;
    if(!json || mjson_get_number(json,len,"$.schema",&schema)<=0 || schema!=1 ||
       mjson_find(json,len,"$.leagues",&arr,&alen)!=MJSON_TOK_ARRAY)return -1;
    while((off=mjson_next(arr,alen,off,&ko,&kl,&vo,&vl,&vt))>0) {
        const char *row=arr+vo,*o=NULL;
        int ol=0;
        double country=0,comp=0,div=0;
        ExpCeDef *d;
        unsigned i;
        if(vt!=MJSON_TOK_OBJECT || mjson_find(row,vl,"$.match_override",&o,&ol)!=MJSON_TOK_OBJECT)continue;
        if(mjson_get_number(row,vl,"$.team_number",&country)<=0 ||
           mjson_get_number(row,vl,"$.comp_id",&comp)<=0 ||
           mjson_get_number(row,vl,"$.division",&div)<=0)return -1;
        d=(ExpCeDef *)def_find(ExpCe_LeagueCompetitionId((uint8_t)country,(uint8_t)comp,(uint8_t)div));
        if(!d)continue;
        if(d->world!=world || d->origin!=EXP_CE_ORIGIN_LEAGUE || d->missing[0] || d->nphases<1u)return -1;
        for(i=0u;i<d->nphases;++i) {
            ExpCeMatchRules m;
            ExpCeRuleError err;
            if(!ExpCeRules_ParseMatch(o,ol,&d->phases[i].match,&m,&err))return -1;
            d->phases[i].match=m;
        }
        d->rules_hash=def_hash(d);
        ++applied;
    }
    if(off<0)return -1;
    return applied;
}
/* Squad limits are read from the data at every load: a side table, not part of ExpCeDef or the CAR. */
static struct { uint32_t def;struct ExpCeSquadLimits limits; } s_squad_limits[64];
static const char *const s_squad_minima[5]={"$.squad_min_young","$.squad_young_age",
                                            "$.squad_min_junior","$.junior_age","$.bench_young_only"};
static unsigned s_nsquad_limits;
static int ranked_number(const char *j,int len,const char *path,uint32_t min,uint32_t max,uint32_t *v);
int ExpCe_LoadLeagueSquadLimits(const char *json,int len,uint16_t world)
{
    static const char *const field[6]={"$.max_foreign","$.max_over_age","$.min_young",
                                       "$.home_nationality","$.young_age","$.over_age"};
    const char *arr=NULL;
    int alen=0,off=0,ko,kl,vo,vl,vt;
    s_nsquad_limits=0u;
    if(!json || mjson_find(json,len,"$.leagues",&arr,&alen)!=MJSON_TOK_ARRAY)return -1;
    while((off=mjson_next(arr,alen,off,&ko,&kl,&vo,&vl,&vt))>0) {
        const char *row=arr+vo,*o=NULL;
        int ol=0;
        double country=0,comp=0,div=0,v[6];
        const ExpCeDef *d;
        unsigned i;
        if(vt!=MJSON_TOK_OBJECT || mjson_find(row,vl,"$.squad_limits",&o,&ol)!=MJSON_TOK_OBJECT)continue;
        if(mjson_get_number(row,vl,"$.team_number",&country)<=0 ||
           mjson_get_number(row,vl,"$.comp_id",&comp)<=0 ||
           mjson_get_number(row,vl,"$.division",&div)<=0)return -1;
        d=def_find(ExpCe_LeagueCompetitionId((uint8_t)country,(uint8_t)comp,(uint8_t)div));
        if(!d)continue;
        for(i=0u;i<6u;++i)if(mjson_get_number(o,ol,field[i],&v[i])<=0 || v[i]<0 || v[i]>255)return -1;
        if(d->world!=world || s_nsquad_limits>=64u)return -1;
        s_squad_limits[s_nsquad_limits].def=d->id;
        s_squad_limits[s_nsquad_limits].limits=(struct ExpCeSquadLimits){(uint8_t)v[0],(uint8_t)v[1],
            (uint8_t)v[2],(uint8_t)v[3],(uint8_t)v[4],(uint8_t)v[5],0u,0u,0u,0u,0u,0u,0u,0u,0u,0u};
        {   uint32_t after=0u;const char *x=NULL;int xl=0;
            if(mjson_find(o,ol,"$.over_age_after_youth",&x,&xl)!=MJSON_TOK_INVALID &&
               !ranked_number(o,ol,"$.over_age_after_youth",0u,255u,&after))return -1;
            s_squad_limits[s_nsquad_limits].limits.veteran_after_youth=(uint8_t)after;
        }
        {   double m[5]={0,0,0,0,0};
            for(i=0u;i<5u;++i)
                if(mjson_get_number(o,ol,s_squad_minima[i],&m[i])>0 && (m[i]<0 || m[i]>255))return -1;
            s_squad_limits[s_nsquad_limits].limits.squad_min_young=(uint8_t)m[0];
            s_squad_limits[s_nsquad_limits].limits.squad_young_age=(uint8_t)m[1];
            s_squad_limits[s_nsquad_limits].limits.squad_min_junior=(uint8_t)m[2];
            s_squad_limits[s_nsquad_limits].limits.junior_age=(uint8_t)m[3];
            s_squad_limits[s_nsquad_limits].limits.bench_young_only=(uint8_t)m[4];
        }
        {   /* Opt-in, never silently applied to legacy profiles. */
            uint32_t strict=0u,from=0u,to=0u,red=0u;
            const char *x=NULL;int xl=0;
            if(mjson_find(o,ol,"$.strict_limits",&x,&xl)!=MJSON_TOK_INVALID &&
               !ranked_number(o,ol,"$.strict_limits",0u,1u,&strict))return -1;
            if(mjson_find(o,ol,"$.young_birth_from",&x,&xl)!=MJSON_TOK_INVALID &&
               !ranked_number(o,ol,"$.young_birth_from",1900u,2200u,&from))return -1;
            if(mjson_find(o,ol,"$.young_birth_to",&x,&xl)!=MJSON_TOK_INVALID &&
               !ranked_number(o,ol,"$.young_birth_to",1900u,2200u,&to))return -1;
            if(mjson_find(o,ol,"$.young_red_relief",&x,&xl)!=MJSON_TOK_INVALID &&
               !ranked_number(o,ol,"$.young_red_relief",0u,1u,&red))return -1;
            if((from && to && from>to) || ((from || to || red) && !strict))return -1;
            if(strict) {
                if(v[2]>11.0)return -1;
                for(i=0u;i<6u;++i)if(v[i]!=(double)(uint8_t)v[i])return -1;
            }
            s_squad_limits[s_nsquad_limits].limits.strict_limits=(uint8_t)strict;
            s_squad_limits[s_nsquad_limits].limits.young_birth_from=(uint16_t)from;
            s_squad_limits[s_nsquad_limits].limits.young_birth_to=(uint16_t)to;
            s_squad_limits[s_nsquad_limits].limits.young_red_relief=(uint8_t)red;
        }
        ++s_nsquad_limits;
        {   /* "also": cups and second tournaments of the same regulation use the league's limits */
            const char *also=NULL;
            int al2=0,o2=0,k2,kl2,v2,vl2,t2;
            if(mjson_find(o,ol,"$.also",&also,&al2)==MJSON_TOK_ARRAY)
                while((o2=mjson_next(also,al2,o2,&k2,&kl2,&v2,&vl2,&t2))>0) {
                    const unsigned long id=t2==MJSON_TOK_NUMBER?strtoul(also+v2,NULL,10):0ul;
                    if(!id || s_nsquad_limits>=64u)return -1;
                    s_squad_limits[s_nsquad_limits]=s_squad_limits[s_nsquad_limits-1u];
                    s_squad_limits[s_nsquad_limits++].def=(uint32_t)id;
                }
        }
    }
    return off<0?-1:(int)s_nsquad_limits;
}
int ExpCe_SquadLimits(uint32_t def_id,struct ExpCeSquadLimits *out)
{
    unsigned i;
    for(i=0u;i<s_nsquad_limits;++i)if(s_squad_limits[i].def==def_id) {
        if(out)*out=s_squad_limits[i].limits;
        return 1;
    }
    return 0;
}
int ExpCe_YouthMinutes(uint32_t def_id,uint32_t stage,ExpCeTableRules *out)
{
    const ExpCeDef *d=def_find(def_id);
    const uint32_t p=EXP_CE_STAGE_PHASE(stage);
    if(!d || p>=d->nphases || !d->phases[p].table.youth_minimum)return 0;
    if(out)*out=d->phases[p].table;
    return 1;
}
int ExpCe_YouthReached(const ExpandedUniversalRegistry *r,ExpandedEditionKey edition,
    uint32_t stage,ExpandedClubKey club)
{
    ExpCeTableRules t;
    uint32_t i,credit=0u;
    if(!r || !ExpCe_YouthMinutes(edition.competition.stable_competition,stage,&t))return 0;
    for(i=0u;i<r->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        uint32_t h=0u,a=0u;
        int home;
        if(f->key.stage!=stage || !ExpandedEditionKey_Equal(f->key.edition,edition))continue;
        home=ExpandedClubKey_Equal(f->home,club);
        if(!home && !ExpandedClubKey_Equal(f->away,club))continue;
        if(ExpCeDisc_GetYouth(f->event_id,&h,&a) && (home?h:a)==1u)credit+=t.youth_per_match;
    }
    return credit>=t.youth_minimum;
}
static int parse_pdisc(const char *o,int ol,ExpCeDef *d);
/* "player_discipline" on a league_calendar.json row (same block as the cup definitions). */
int ExpCe_LoadLeagueDisciplines(const char *json,int len,uint16_t world)
{
    const char *arr=NULL;
    int alen=0,off=0,ko,kl,vo,vl,vt,applied=0;
    double schema=0;
    if(!json || mjson_get_number(json,len,"$.schema",&schema)<=0 || schema!=1 ||
       mjson_find(json,len,"$.leagues",&arr,&alen)!=MJSON_TOK_ARRAY)return -1;
    while((off=mjson_next(arr,alen,off,&ko,&kl,&vo,&vl,&vt))>0) {
        const char *row=arr+vo,*o=NULL;
        int ol=0;
        double country=0,comp=0,div=0;
        ExpCeDef *d;
        if(vt!=MJSON_TOK_OBJECT || mjson_find(row,vl,"$.player_discipline",&o,&ol)!=MJSON_TOK_OBJECT)continue;
        if(mjson_get_number(row,vl,"$.team_number",&country)<=0 ||
           mjson_get_number(row,vl,"$.comp_id",&comp)<=0 ||
           mjson_get_number(row,vl,"$.division",&div)<=0)return -1;
        d=(ExpCeDef *)def_find(ExpCe_LeagueCompetitionId((uint8_t)country,(uint8_t)comp,(uint8_t)div));
        if(!d)continue;
        d->npd_rules=0u;d->npd_bounds=0u;
        if(d->world!=world || d->origin!=EXP_CE_ORIGIN_LEAGUE || !parse_pdisc(o,ol,d))return -1;
        ++applied;
    }
    if(off<0)return -1;
    return applied;
}
/* Optional generic initial TABLE tiebreak override. Restore gate unchanged. */
int ExpCe_LoadLeagueTableOverrides(const char *json,int len,uint16_t world)
{
    const char *arr=NULL;
    int alen=0,off=0,ko,kl,vo,vl,vt,applied=0;
    double schema=0;
    if(!json || mjson_get_number(json,len,"$.schema",&schema)<=0 || schema!=1 ||
       mjson_find(json,len,"$.leagues",&arr,&alen)!=MJSON_TOK_ARRAY)return -1;
    while((off=mjson_next(arr,alen,off,&ko,&kl,&vo,&vl,&vt))>0) {
        const char *row=arr+vo,*o=NULL,*tb=NULL;
        int ol=0,tl=0;
        double country=0,comp=0,div=0;
        ExpCeDef *d;
        ExpCeTableRules t;
        ExpCeRuleError err;
        if(vt!=MJSON_TOK_OBJECT || mjson_find(row,vl,"$.table_override",&o,&ol)!=MJSON_TOK_OBJECT)continue;
        if(mjson_get_number(row,vl,"$.team_number",&country)<=0 ||
           mjson_get_number(row,vl,"$.comp_id",&comp)<=0 ||
           mjson_get_number(row,vl,"$.division",&div)<=0 ||
           country<0 || country>255 || comp<0 || comp>255 || div<0 || div>255 ||
           country!=(uint8_t)country || comp!=(uint8_t)comp || div!=(uint8_t)div)return -1;
        d=(ExpCeDef *)def_find(ExpCe_LeagueCompetitionId((uint8_t)country,(uint8_t)comp,(uint8_t)div));
        if(!d)continue;
        if(d->world!=world || d->origin!=EXP_CE_ORIGIN_LEAGUE || d->missing[0] ||
           !d->nphases || d->phases[0].kind!=EXP_CE_PHASE_TABLE ||
           mjson_find(o,ol,"$.tiebreak",&tb,&tl)!=MJSON_TOK_ARRAY ||
           !ExpCeRules_ParseTable(o,ol,&d->phases[0].table,&t,&err))return -1;
        if(t.win!=d->phases[0].table.win || t.draw!=d->phases[0].table.draw ||
           t.loss!=d->phases[0].table.loss ||
           t.draw_penalties!=d->phases[0].table.draw_penalties ||
           t.draw_pen_win!=d->phases[0].table.draw_pen_win ||
           t.draw_pen_loss!=d->phases[0].table.draw_pen_loss)return -1;
        d->phases[0].table=t;
        d->rules_hash=def_hash(d);
        ++applied;
    }
    return off<0?-1:applied;
}

int ExpCe_LoadLeaguePools(const char *json,int len,uint16_t world)
{
    const char *arr=NULL;
    int alen=0,off=0,ko,kl,vo,vl,vt,added=0;
    double schema=0;
    if(!json || mjson_get_number(json,len,"$.schema",&schema)<=0 || schema!=1 ||
       mjson_find(json,len,"$.leagues",&arr,&alen)!=MJSON_TOK_ARRAY)return -1;
    while((off=mjson_next(arr,alen,off,&ko,&kl,&vo,&vl,&vt))>0) {
        const char *row=arr+vo,*o=NULL;
        int ol=0;
        double country=0,comp=0,div=0,dir=0,po=0;
        ExpCeDef *d;
        if(mjson_find(row,vl,"$.pool",&o,&ol)==MJSON_TOK_INVALID)continue;
        if(vt!=MJSON_TOK_OBJECT || mjson_find(row,vl,"$.pool",&o,&ol)!=MJSON_TOK_OBJECT ||
           mjson_get_number(row,vl,"$.team_number",&country)<=0 ||
           mjson_get_number(row,vl,"$.comp_id",&comp)<=0 ||
           mjson_get_number(row,vl,"$.division",&div)<=0 ||
           mjson_get_number(o,ol,"$.direct",&dir)<=0 || dir<1 || dir>15 || dir!=(double)(int)dir)return -1; /* exchange quota, not reserve capacity */
        (void)mjson_get_number(o,ol,"$.playoff",&po);
        if(po<0 || po>(double)EXP_CE_MAX_PLAYOUT_PAIRS || po!=(double)(int)po ||
           dir+po>(double)EXP_CE_MAX_POOL_EXCHANGES)return -1;
        d=(ExpCeDef *)def_find(ExpCe_LeagueCompetitionId((uint8_t)country,(uint8_t)comp,(uint8_t)div));
        if(!d)continue;
        if(d->world!=world || d->origin!=EXP_CE_ORIGIN_LEAGUE || d->missing[0] || d->nphases<1u ||
           (po && (!d->has_playout || ExpCe_PlayoutPairCount(d)!=(uint32_t)po)))return -1;
        d->pool_direct=(uint8_t)dir;d->pool_playoff=(uint8_t)po;
        {int fl=0;if(mjson_get_bool(o,ol,"$.first_listed",&fl)>0)d->pool_first_listed=(uint8_t)(fl!=0);}
        {   double reg=0;
            if(mjson_get_number(o,ol,"$.regions",&reg)>0) {
                if(reg!=2.0 || po!=0.0)return -1;
                d->pool_regions=2u;
            }
        }
        d->rules_hash=def_hash(d);
        ++added;
    }
    if(off<0)return -1;
    return added;
}
/* v311: optional parallel level below a league division (league_calendar.json row):
 *   "parallel_level": {"groups":[2,3,4],"promoted_per_group":1,"extra_promoted":1}
 * The division's relegations become groups*promoted_per_group+extra (the movement
 * the data declare); every group must exist in the same family and promote
 * `promoted_per_group`. All rows validated first. -1 malformed. */
int ExpCe_LoadParallelLevels(const char *json,int len,uint16_t world)
{
    const char *arr=NULL;
    int alen=0,off=0,ko,kl,vo,vl,vt,added=0,rc=-1;
    double schema=0;
    ExpCeDef **staged=NULL;
    uint32_t i;
    if(!json || mjson_get_number(json,len,"$.schema",&schema)<=0 || schema!=1 ||
       mjson_find(json,len,"$.leagues",&arr,&alen)!=MJSON_TOK_ARRAY)return -1;
    staged=(ExpCeDef **)calloc(s_ce.ndefs?s_ce.ndefs:1u,sizeof *staged);
    if(!staged)return -1;
    while((off=mjson_next(arr,alen,off,&ko,&kl,&vo,&vl,&vt))>0) {
        const char *row=arr+vo,*o=NULL,*ga=NULL;
        int ol=0,gl=0,goff=0,gko,gkl,gvo,gvl,gvt;
        double country=0,comp=0,div=0,per=0,extra=0;
        ExpCeDef *d,*copy;
        if(mjson_find(row,vl,"$.parallel_level",&o,&ol)==MJSON_TOK_INVALID)continue;
        if(vt!=MJSON_TOK_OBJECT || mjson_find(row,vl,"$.parallel_level",&o,&ol)!=MJSON_TOK_OBJECT ||
           mjson_get_number(row,vl,"$.team_number",&country)<=0 ||
           mjson_get_number(row,vl,"$.comp_id",&comp)<=0 ||
           mjson_get_number(row,vl,"$.division",&div)<=0 ||
           mjson_get_number(o,ol,"$.promoted_per_group",&per)<=0 || per<1 || per>4 ||
           mjson_find(o,ol,"$.groups",&ga,&gl)!=MJSON_TOK_ARRAY)goto done;
        (void)mjson_get_number(o,ol,"$.extra_promoted",&extra);
        if(extra<0 || extra>4)goto done;
        d=def_find(ExpCe_LeagueCompetitionId((uint8_t)country,(uint8_t)comp,(uint8_t)div));
        if(!d)continue;
        if(d->world!=world || d->origin!=EXP_CE_ORIGIN_LEAGUE || d->missing[0])goto done;
        i=(uint32_t)(d-s_ce.defs);
        if(staged[i])goto done;
        copy=(ExpCeDef *)malloc(sizeof *copy);
        if(!copy)goto done;
        staged[i]=copy;*copy=*d;
        copy->par_n=0u;
        while((goff=mjson_next(ga,gl,goff,&gko,&gkl,&gvo,&gvl,&gvt))>0) {
            double g=0;
            char nb[16];
            const ExpCeDef *gd;
            if(gvt!=MJSON_TOK_NUMBER || gvl>=(int)sizeof nb || copy->par_n>=8u)goto done;
            memcpy(nb,ga+gvo,(size_t)gvl);nb[gvl]=0;g=atof(nb);
            if(g<=div || g>15)goto done;
            gd=def_find(ExpCe_LeagueCompetitionId((uint8_t)country,(uint8_t)comp,(uint8_t)g));
            if(!gd || gd->missing[0] || gd->origin!=EXP_CE_ORIGIN_LEAGUE ||
               gd->promoted!=(uint8_t)per || gd->clubs<(uint16_t)(per+extra+1))goto done;
            copy->par_groups[copy->par_n++]=(uint8_t)g;
        }
        if(goff<0 || copy->par_n<1u)goto done;
        copy->par_per_group=(uint8_t)per;copy->par_extra=(uint8_t)extra;
        {   double w=0;const char *v=NULL;int vl2=0;
            int tk=mjson_find(o,ol,"$.extra_winner_competition",&v,&vl2);
            copy->par_extra_competition=0u;
            if(tk!=MJSON_TOK_INVALID){
                if(tk!=MJSON_TOK_NUMBER || mjson_get_number(o,ol,"$.extra_winner_competition",&w)<=0 ||
                   w<1 || w>UINT32_MAX || w!=(double)(uint32_t)w || extra!=1 || (uint32_t)w==d->id)goto done;
                copy->par_extra_competition=(uint32_t)w;
            }
        }
        copy->relegated=(uint8_t)((double)copy->par_n*per+extra);
        if(copy->relegated>15u || copy->relegated>=copy->clubs)goto done;
        copy->rules_hash=def_hash(copy);
        ++added;
    }
    if(off<0)goto done;
    for(i=0;i<s_ce.ndefs;++i)if(staged[i])s_ce.defs[i]=*staged[i];
    rc=added;
done:
    for(i=0;i<s_ce.ndefs;++i)free(staged[i]);
    free(staged);return rc;
}
/* Optional reviewed regional exchange on division zero. Example shape:
 * {"upper_groups":[2,3,4],"lower_groups":[5,...],
 *  "routing_policy":"UNIQUE","routing":[{"club":"20:1","upper":[2,3],"lower":[5,6]}]}
 * All definitions and all rows validated before publishing immutable routing.
 * The actual family membership and unique allocation are rechecked at rollover. */
static int regional_mask(const char *j,int len,const char *path,uint16_t *mask)
{
    const char *a=NULL;int al=0,off=0,ko,kl,vo,vl,vt;
    uint16_t m=0u;
    if(mjson_find(j,len,path,&a,&al)!=MJSON_TOK_ARRAY)return 0;
    while((off=mjson_next(a,al,off,&ko,&kl,&vo,&vl,&vt))>0){
        char b[16];double g;
        if(vt!=MJSON_TOK_NUMBER || vl<1 || vl>=(int)sizeof b)return 0;
        memcpy(b,a+vo,(size_t)vl);b[vl]=0;g=atof(b);
        if(g<0 || g>15 || g!=(double)(uint8_t)g || (m&(1u<<(unsigned)g)))return 0;
        m|=(uint16_t)(1u<<(unsigned)g);
    }
    if(off<0 || !m)return 0;
    *mask=m;return 1;
}
static uint64_t regional_hash_value(uint64_t h,uint32_t v)
{
    unsigned i;
    for(i=0u;i<4u;++i){h^=(uint8_t)(v>>(i*8u));h*=UINT64_C(1099511628211);}
    return h;
}
/* A map point: integers only (the project's JSON reader has no decimals). "y" = latitude in 1e-4 degrees,
 * "x" = longitude in 1e-4 degrees already shortened to the latitude scale by the data tool. */
static int regional_point(const char *j,int len,int32_t *x,int32_t *y)
{
    double a=0,b=0;
    if(mjson_get_number(j,len,"$.x",&a)<=0 || mjson_get_number(j,len,"$.y",&b)<=0 ||
       a<-1800000 || a>1800000 || b<-900000 || b>900000)return 0;
    *x=(int32_t)a;*y=(int32_t)b;
    return 1;
}
int ExpCe_LoadRegionalExchanges(const char *json,int len,uint16_t world)
{
    const char *arr=NULL;int al=0,off=0,ko,kl,vo,vl,vt,rc=-1;
    double schema=0;
    CeRegional *staged=NULL;uint32_t n=0u,cap=0u,i,j;
    if(s_nregional || !json || mjson_get_number(json,len,"$.schema",&schema)<=0 ||
       schema!=1 || mjson_find(json,len,"$.leagues",&arr,&al)!=MJSON_TOK_ARRAY)return -1;
    while((off=mjson_next(arr,al,off,&ko,&kl,&vo,&vl,&vt))>0){
        const char *row=arr+vo,*o=NULL,*a=NULL;
        int ol=0,rl=0,ro=0,rk,rkl,rv,rvl,rt;
        double country=0,comp=0,division=0;
        char policy[24];
        ExpCeDef *d0;CeRegional *cfg;
        uint32_t seg=0u,up=0u,down=0u,clubs=0u,below=0u;
        uint16_t um=0u,lm=0u;
        int tok=mjson_find(row,vl,"$.regional_exchange",&o,&ol);
        if(tok==MJSON_TOK_INVALID)continue;
        if(vt!=MJSON_TOK_OBJECT || tok!=MJSON_TOK_OBJECT ||
           mjson_get_number(row,vl,"$.team_number",&country)<=0 || country<0 || country>255 || country!=(double)(uint8_t)country ||
           mjson_get_number(row,vl,"$.comp_id",&comp)<=0 || comp<0 || comp>255 || comp!=(double)(uint8_t)comp ||
           mjson_get_number(row,vl,"$.division",&division)<=0 || division!=0 ||
           mjson_get_string(o,ol,"$.routing_policy",policy,sizeof policy)<=0 ||
           (strcmp(policy,"UNIQUE") && strcmp(policy,"GEOGRAPHIC")) ||
           !regional_mask(o,ol,"$.upper_groups",&um) || !regional_mask(o,ol,"$.lower_groups",&lm) || (um&lm))goto done;
        d0=def_find(ExpCe_LeagueCompetitionId((uint8_t)country,(uint8_t)comp,0u));
        if(!d0 || d0->world!=world || d0->missing[0] || !d0->divisions || d0->divisions>16u)goto done;
        for(i=0u;i<n;++i)if(staged[i].family==d0->id)goto done;
        seg=league_chain_prefix(d0);
        if(seg<2u || seg>=d0->divisions)goto done;
        {
            const ExpCeDef *a0=def_find(ExpCe_LeagueCompetitionId(d0->country,d0->comp_id,(uint8_t)(seg-1u)));
            uint16_t expected=0u,rest=0u;
            if(!a0 || !a0->par_n)goto done;
            for(i=0u;i<a0->par_n;++i)expected|=(uint16_t)(1u<<a0->par_groups[i]);
            for(i=seg;i<d0->divisions;++i)if(!(expected&(1u<<i)))rest|=(uint16_t)(1u<<i);
            if(um!=expected || lm!=rest)goto done;
        }
        for(i=0u;i<d0->divisions;++i){
            const ExpCeDef *dd=def_find(ExpCe_LeagueCompetitionId(d0->country,d0->comp_id,(uint8_t)i));
            if(!dd || dd->world!=world || dd->missing[0] || dd->origin!=EXP_CE_ORIGIN_LEAGUE ||
               dd->divisions!=d0->divisions || dd->pool_direct || dd->xch_on)goto done;
            clubs+=dd->clubs;
            if(um&(1u<<i)){if(!dd->relegated || dd->relegated>15u)goto done;down+=dd->relegated;}
            if(lm&(1u<<i)){
                if(!dd->promoted || dd->promoted>15u || dd->relegated>15u ||
                   (dd->relegated && strcmp(policy,"GEOGRAPHIC")))goto done;
                up+=dd->promoted;below+=dd->relegated;
            }
        }
        if(!up || up!=down || up>EXP_CE_ROUTE_MOVES ||
           mjson_find(o,ol,"$.routing",&a,&rl)!=MJSON_TOK_ARRAY ||
           !ce_grow((void **)&staged,&cap,n+1u,sizeof *staged))goto done;
        cfg=&staged[n++];memset(cfg,0,sizeof *cfg);
        cfg->family=d0->id;cfg->upper=um;cfg->lower=lm;
        cfg->hash=regional_hash_value(regional_hash_value(UINT64_C(14695981039346656037),um),lm);
        cfg->geo=(uint8_t)!strcmp(policy,"GEOGRAPHIC");
        if(cfg->geo) {
            const char *an=NULL;
            int al2=0,ao=0,ak,akl,av,avl,at;
            uint16_t seen=0u;
            if(mjson_find(o,ol,"$.anchors",&an,&al2)!=MJSON_TOK_ARRAY)goto done;
            while((ao=mjson_next(an,al2,ao,&ak,&akl,&av,&avl,&at))>0){
                double g=0;int32_t x,y;
                if(at!=MJSON_TOK_OBJECT || mjson_get_number(an+av,avl,"$.group",&g)<=0 || g<0 || g>15 ||
                   (seen&(1u<<(unsigned)g)) || !regional_point(an+av,avl,&x,&y))goto done;
                seen|=(uint16_t)(1u<<(unsigned)g);
                cfg->ax[(unsigned)g]=x;cfg->ay[(unsigned)g]=y;
                cfg->hash=regional_hash_value(regional_hash_value(regional_hash_value(cfg->hash,(uint32_t)g),(uint32_t)x),(uint32_t)y);
            }
            if(ao<0 || seen!=(uint16_t)(um|lm))goto done;
        }
        while((ro=mjson_next(a,rl,ro,&rk,&rkl,&rv,&rvl,&rt))>0){
            CeRegionRoute route={0};ExpandedClubKey k={0};
            char ck[24],canonical[24];
            if(rt!=MJSON_TOK_OBJECT || cfg->nroutes>=(cfg->geo?clubs+EXP_CE_ROUTE_MOVES:clubs) ||
               mjson_get_string(a+rv,rvl,"$.club",ck,sizeof ck)<=0 || !parse_club(ck,world,&k) ||
               (cfg->geo?!regional_point(a+rv,rvl,&route.x,&route.y):
                (!regional_mask(a+rv,rvl,"$.upper",&route.upper) || (route.upper&~um) ||
                 !regional_mask(a+rv,rvl,"$.lower",&route.lower) || (route.lower&~lm))))goto done;
            snprintf(canonical,sizeof canonical,"%u:%u",(unsigned)(k.stable_club>>16),(unsigned)(k.stable_club&0xffffu));
            if(strcmp(ck,canonical) || regional_route(cfg,k.stable_club) ||
               !ce_grow((void **)&cfg->routes,&cfg->caproutes,cfg->nroutes+1u,sizeof *cfg->routes))goto done;
            route.club=k.stable_club;cfg->routes[cfg->nroutes++]=route;
            cfg->hash=regional_hash_value(regional_hash_value(regional_hash_value(cfg->hash,route.club),route.upper),route.lower);
            if(cfg->geo)cfg->hash=regional_hash_value(regional_hash_value(cfg->hash,(uint32_t)route.x),(uint32_t)route.y);
        }
        if(ro<0 || (cfg->geo?cfg->nroutes<clubs+below:cfg->nroutes!=clubs))goto done;
        if(!cfg->hash)cfg->hash=1u;
    }
    if(off<0)goto done;
    for(i=0u;i<n;++i){
        ExpCeDef *base=def_find(staged[i].family);
        for(j=0u;j<base->divisions;++j){
            ExpCeDef *dd=def_find(ExpCe_LeagueCompetitionId(base->country,base->comp_id,(uint8_t)j));
            dd->regional_exchange_hash=staged[i].hash;dd->rules_hash=def_hash(dd);
        }
    }
    s_regional=staged;s_nregional=n;staged=NULL;rc=(int)n;
done:
    if(staged)regional_free(staged,n);
    return rc;
}
/* v310: optional league play-out on league_calendar.json rows:
 *   "playout": {"rank_hi":16,"rank_lo":17,"relegated_total":4,"kind":"KNOCKOUT",
 *     "pairing":"LISTED","higher_home":2,"match":{...},"after_phase_end":{...}}
 * Validated for ALL rows before any definition changes. A row whose league is not
 * defined in this world is skipped. -1 malformed, else the number applied. */
int ExpCe_LoadLeaguePlayouts(const char *json,int len,uint16_t world)
{
    const char *arr=NULL;
    int alen=0,off=0,ko,kl,vo,vl,vt,added=0,rc=-1;
    double schema=0;
    ExpCeDef **staged=NULL;
    uint32_t i;
    if(!json || mjson_get_number(json,len,"$.schema",&schema)<=0 || schema!=1 ||
       mjson_find(json,len,"$.leagues",&arr,&alen)!=MJSON_TOK_ARRAY)return -1;
    staged=(ExpCeDef **)calloc(s_ce.ndefs?s_ce.ndefs:1u,sizeof *staged);
    if(!staged)return -1;
    while((off=mjson_next(arr,alen,off,&ko,&kl,&vo,&vl,&vt))>0) {
        const char *row=arr+vo,*o=NULL;
        int ol=0;
        double country=0,comp=0,div=0,hi=0,lo=0,tot=0;
        ExpCeDef *d,*copy;
        if(mjson_find(row,vl,"$.playout",&o,&ol)==MJSON_TOK_INVALID)continue;
        if(vt!=MJSON_TOK_OBJECT || mjson_find(row,vl,"$.playout",&o,&ol)!=MJSON_TOK_OBJECT ||
           mjson_get_number(row,vl,"$.team_number",&country)<=0 ||
           mjson_get_number(row,vl,"$.comp_id",&comp)<=0 ||
           mjson_get_number(row,vl,"$.division",&div)<=0 ||
           country<0 || country>254 || comp<0 || comp>255 || div<0 || div>15 ||
           mjson_get_number(o,ol,"$.rank_hi",&hi)<=0 || mjson_get_number(o,ol,"$.rank_lo",&lo)<=0 ||
           mjson_get_number(o,ol,"$.relegated_total",&tot)<=0 ||
           hi<1 || lo<=hi || lo>64 || tot<1 || tot>15)goto done;
        d=def_find(ExpCe_LeagueCompetitionId((uint8_t)country,(uint8_t)comp,(uint8_t)div));
        if(!d)continue; /* league not defined in this world */
        if(d->world!=world || d->origin!=EXP_CE_ORIGIN_LEAGUE || d->nphases<1u ||
           d->missing[0] || lo>d->clubs)goto done;
        i=(uint32_t)(d-s_ce.defs);
        if(staged[i])goto done;
        copy=(ExpCeDef *)malloc(sizeof *copy);
        if(!copy)goto done;
        staged[i]=copy;*copy=*d;
        memset(&copy->playout,0,sizeof copy->playout);
        if(!parse_phase(o,ol,&copy->phases[0].table,&copy->phases[0].match,&copy->playout) ||
           copy->playout.kind!=EXP_CE_PHASE_KNOCKOUT ||
           copy->playout.nrel!=copy->playout.match.legs || copy->playout.rel_anchor!=0u ||
           copy->playout.higher_home<1u || copy->playout.higher_home>2u)goto done;
        {   ExpCeRuleError err;
            if(!ExpCeRules_ValidateMatch(&copy->playout.match,&err))goto done; }
        {   double pg=0;
            if(mjson_get_number(o,ol,"$.skip_if_gap_points_greater_than",&pg)>0) {
                if(pg<1 || pg>99)goto done;
                copy->playout_gap_min=(uint8_t)pg;
            }
        }
        copy->has_playout=1u;copy->playout_hi=(uint8_t)hi;copy->playout_lo=(uint8_t)lo;
        copy->playout_relegated_total=(uint8_t)tot;
        {   /* Additional disjoint rank pairs, with shared rule and dates. */
            const char *a=NULL;int al=0,ao=0,ak,akl,av,avl,at;
            int tk=mjson_find(o,ol,"$.additional_pairs",&a,&al);
            copy->playout_extra_count=0u;
            if(tk!=MJSON_TOK_INVALID){
                if(tk!=MJSON_TOK_ARRAY || hi!=(double)(uint8_t)hi || lo!=(double)(uint8_t)lo ||
                   tot!=(double)(uint8_t)tot)goto done;
                while((ao=mjson_next(a,al,ao,&ak,&akl,&av,&avl,&at))>0){
                    double x=0,y=0;uint32_t k=copy->playout_extra_count;
                    if(at!=MJSON_TOK_OBJECT || k>=EXP_CE_MAX_PLAYOUT_PAIRS-1u ||
                       mjson_get_number(a+av,avl,"$.rank_hi",&x)<=0 ||
                       mjson_get_number(a+av,avl,"$.rank_lo",&y)<=0 ||
                       x<1 || y<=x || y>64 || x!=(double)(uint8_t)x || y!=(double)(uint8_t)y)goto done;
                    copy->playout_extra_hi[k]=(uint8_t)x;copy->playout_extra_lo[k]=(uint8_t)y;
                    ++copy->playout_extra_count;
                }
                if(ao<0 || !copy->playout_extra_count || !playout_pairs_valid(copy,(uint32_t)tot))goto done;
            }
        }
        copy->rules_hash=def_hash(copy);
        ++added;
    }
    if(off<0)goto done;
    for(i=0;i<s_ce.ndefs;++i)if(staged[i])s_ce.defs[i]=*staged[i];
    rc=added;
done:
    for(i=0;i<s_ce.ndefs;++i)free(staged[i]);
    free(staged);return rc;
}
static int ranked_number(const char *j,int len,const char *path,uint32_t min,uint32_t max,uint32_t *v)
{
    double x=0;
    if(mjson_get_number(j,len,path,&x)<=0 || x<min || x>max || x!=(double)(uint32_t)x)return 0;
    *v=(uint32_t)x;return 1;
}
static int ranked_array(const char *j,int len,const char *path,uint32_t *out,uint32_t cap,
                        uint32_t max,uint32_t *n)
{
    const char *a=NULL;int al=0,off=0,ko,kl,vo,vl,vt;uint32_t k=0u;
    if(mjson_find(j,len,path,&a,&al)!=MJSON_TOK_ARRAY)return 0;
    while((off=mjson_next(a,al,off,&ko,&kl,&vo,&vl,&vt))>0){
        char b[32];double x;
        if(vt!=MJSON_TOK_NUMBER || vl<1 || vl>=(int)sizeof b || k>=cap)return 0;
        memcpy(b,a+vo,(size_t)vl);b[vl]=0;x=atof(b);
        if(x<0 || x>max || x!=(double)(uint32_t)x)return 0;
        out[k++]=(uint32_t)x;
    }
    if(off<0 || !k)return 0;
    *n=k;return 1;
}
/* {"source":"CUP_ACCESS","members":[league,..],"upper":[league,..],"prelim":68,"playout_from":13,
 *  "playout_to":16,"discipline":1,"draw_from":10}; league = {"country","comp_id","division"} */
static int parse_access(const char *j,int len,ExpCeDef *d)
{
    static const char *const key[2]={"$.members","$.upper"};
    uint32_t i;
    double v;
    for(i=0;i<2u;++i) {
        const char *a=NULL;
        int al=0,o=0,k,kl,x,xl,t;
        if(mjson_find(j,len,key[i],&a,&al)!=MJSON_TOK_ARRAY)return 0;
        while((o=mjson_next(a,al,o,&k,&kl,&x,&xl,&t))>0) {
            double cc=0,id=0,dv=0;
            if(t!=MJSON_TOK_OBJECT || mjson_get_number(a+x,xl,"$.country",&cc)<=0 ||
               mjson_get_number(a+x,xl,"$.comp_id",&id)<=0 || mjson_get_number(a+x,xl,"$.division",&dv)<=0 ||
               (i?d->access_nupper>=4u:d->access_n>=16u))return 0;
            {   const uint32_t comp=ExpCe_LeagueCompetitionId((uint8_t)cc,(uint8_t)id,(uint8_t)dv);
                if(i)d->access_upper[d->access_nupper++]=comp;else d->access_members[d->access_n++]=comp;
            }
        }
    }
#define ACCESS_NUM(name,field,lo) do{if(mjson_get_number(j,len,name,&v)<=0 || v<lo || v>EXP_CE_MAX_ENTRANTS)return 0; \
        d->field=(uint8_t)v;}while(0)
    ACCESS_NUM("$.prelim",access_prelim,2);
    ACCESS_NUM("$.playout_from",access_from,1);
    ACCESS_NUM("$.playout_to",access_to,1);
    ACCESS_NUM("$.discipline",access_disc,0);
    ACCESS_NUM("$.draw_from",access_draw_from,0);
#undef ACCESS_NUM
    return d->access_n>0u;
}
static int parse_regional_rank(const char *j,int len,ExpCeDef *d)
{
    uint32_t n,x,i,slots[EXP_CE_RP_ENTRANTS];
    char policy[32];
    if(mjson_get_string(j,len,"$.policy",policy,sizeof policy)<=0 || strcmp(policy,"RANK_GD_GF") ||
       !ranked_array(j,len,"$.leagues",d->regional_rank_leagues,EXP_CE_MAX_GROUPS,UINT32_MAX,&n))return 0;
    d->regional_rank_n=(uint8_t)n;
    if(!ranked_number(j,len,"$.per_group",1,EXP_CE_RP_ENTRANTS-1u,&x))return 0;
    d->regional_rank_each=(uint8_t)x;
    if(!ranked_number(j,len,"$.additional",0,n,&x))return 0;
    d->regional_rank_extra=(uint8_t)x;
    if(!ranked_array(j,len,"$.slots",slots,EXP_CE_RP_ENTRANTS,EXP_CE_RP_ENTRANTS,&n))return 0;
    d->regional_rank_slots_n=(uint8_t)n;
    for(i=0;i<n;++i)d->regional_rank_slots[i]=(uint8_t)slots[i];
    return 1;
}
static int parse_ranked_playoff(const char *j,int len,ExpCeDef *d)
{
    uint32_t x,n,i,entry[EXP_CE_MAX_ENTRANTS];
    const char *a=NULL,*w=NULL;int al=0,wl=0,off=0,ko,kl,vo,vl,vt;
    if(!ranked_array(j,len,"$.leagues",d->ranked_leagues,EXP_CE_MAX_GROUPS,UINT32_MAX,&n))return 0;
    d->ranked_groups=(uint8_t)n;
    if(!ranked_number(j,len,"$.rank_from",1,127,&x))return 0;
    d->ranked_first=(uint8_t)x;
    if(!ranked_number(j,len,"$.rank_to",d->ranked_first,127,&x))return 0;
    d->ranked_last=(uint8_t)x;
    if(!ranked_number(j,len,"$.start_year_offset",0,1,&x))return 0;
    d->ranked_start_offset=(uint8_t)x;
    if(!ranked_array(j,len,"$.entry_by_rank",entry,EXP_CE_MAX_ENTRANTS,EXP_CE_MAX_PHASES-1u,&n) ||
       n!=(uint32_t)d->ranked_last-d->ranked_first+1u)return 0;
    for(i=0u;i<n;++i)d->ranked_entry[d->ranked_first+i]=(uint8_t)entry[i];
    vt=mjson_find(j,len,"$.wildcard",&w,&wl);
    if(vt!=MJSON_TOK_INVALID){
        if(vt!=MJSON_TOK_OBJECT || !ranked_number(w,wl,"$.competition",1,UINT32_MAX,&d->ranked_wildcard) ||
           !ranked_number(w,wl,"$.eligible_from",1,127,&x))return 0;
        d->ranked_eligible_first=(uint8_t)x;
        if(!ranked_number(w,wl,"$.eligible_to",d->ranked_eligible_first,128,&x))return 0;
        d->ranked_eligible_last=(uint8_t)x;
        if(!ranked_number(w,wl,"$.fallback_rank",d->ranked_eligible_first,d->ranked_eligible_last,&x))return 0;
        d->ranked_fallback=(uint8_t)x;
        if(!ranked_number(w,wl,"$.join_phase",0,EXP_CE_MAX_PHASES-1u,&x))return 0;
        d->ranked_wildcard_join=(uint8_t)x;
    }
    {   const char *rl=NULL;int rll=0;
        vt=mjson_find(j,len,"$.after_leagues_end",&rl,&rll);
        if(vt!=MJSON_TOK_INVALID){
            uint32_t rd[2],rn=0u;
            if(vt!=MJSON_TOK_OBJECT || !ranked_array(rl,rll,"$.days",rd,2u,365u,&rn) || !rn)return 0;
            d->ranked_rel_n=(uint8_t)rn;
            for(i=0u;i<rn;++i)d->ranked_rel[i]=(int16_t)rd[i];
        }
    }
    if(mjson_find(j,len,"$.phase_modes",&a,&al)!=MJSON_TOK_ARRAY)return 0;
    i=0u;
    while((off=mjson_next(a,al,off,&ko,&kl,&vo,&vl,&vt))>0){
        char mode[32];
        if(vt!=MJSON_TOK_OBJECT || i>=d->nphases ||
           mjson_get_string(a+vo,vl,"$.mode",mode,sizeof mode)<=0)return 0;
        if(!strcmp(mode,"GROUP_RESEED"))d->ranked_mode[i]=CE_RANKED_GROUP;
        else if(!strcmp(mode,"JOIN_PLUS_BEST_POTS"))d->ranked_mode[i]=CE_RANKED_POTS;
        else if(!strcmp(mode,"GENERIC"))d->ranked_mode[i]=CE_RANKED_GENERIC;
        else return 0;
        if(!ranked_number(a+vo,vl,"$.best_previous",0,EXP_CE_MAX_ENTRANTS/2u,&x))return 0;
        d->ranked_best_previous[i++]=(uint8_t)x;
    }
    /* Semantic shape is checked by def_check AFTER per-phase errors. */
    return off>=0 && i==d->nphases;
}
static int load_json_definitions(const char *json,int len,uint16_t world,
                              const char *source_file,uint32_t native_id)
{
    const char *arr=NULL;
    int alen=0,off=0,ko,kl,vo,vl,vt,added=0;
    double schema=0;
    if(!json || mjson_get_number(json,len,"$.schema",&schema)<=0 || schema!=1 ||
       mjson_find(json,len,"$.competitions",&arr,&alen)!=MJSON_TOK_ARRAY)
        return -1;
    while((off=mjson_next(arr,alen,off,&ko,&kl,&vo,&vl,&vt))>0) {
        const char *c=arr+vo,*o=NULL;
        int ol=0,poff=0,pk,pl,pv,plen,pt;
        ExpCeDef *d=(ExpCeDef *)calloc(1u,sizeof *d);
        const ExpCeDef *native=NULL;
        ExpCeTableRules tbase;
        ExpCeMatchRules mbase;
        ExpCeRuleError err;
        double v=0;
        char t[256];
        if(!d)return -1;
        memset(&tbase,0,sizeof tbase);memset(&mbase,0,sizeof mbase);
        d->world=world;d->origin=EXP_CE_ORIGIN_JSON;
        snprintf(d->source_file,sizeof d->source_file,"%s",
                 source_file?source_file:"?");
        if(vt!=MJSON_TOK_OBJECT || mjson_get_number(c,vl,"$.id",&v)<=0 ||
           v<1 || v>4294967295.0) {free(d);return -1;}
        d->id=(uint32_t)v;
        if(native_id) {
            native=def_find(native_id);
            if(d->id!=native_id || !native || native->world!=world ||
               native->origin!=EXP_CE_ORIGIN_LEAGUE || native->native_graph ||
               native->type!=0u || native->par_n || native->xch_on || native->xch_nbr ||
               native->regional_exchange_hash || native->pool_playoff ||   /* a plain reserve pool is carried over below */
               native->has_playout){free(d);return -1;}
            d->native_graph=1u;
        }
        {const ExpCeDef *existing=def_find(d->id);
         if(existing && (existing->ranked_groups || mjson_find(c,vl,"$.ranked_playoff",&o,&ol)!=MJSON_TOK_INVALID)){
             free(d);return -1; /* never shadow a configured postseason */
         }}
        if(!native && (d->id&0xffu)!=2u)
            snprintf(d->missing,sizeof d->missing,
                     "id: low byte must be 2 (league ids end in 1)");
        if(json_str(c,vl,"$.name",t,sizeof t))
            snprintf(d->name,sizeof d->name,"%.39s",t);
        if(mjson_get_number(c,vl,"$.country",&v)>0 && v>=0 && v<=255)
            d->country=(uint8_t)v;
        {   /* v305: data flag - the competition has its own button in the
             * WORLD competition list of its country and in VIEW COMPETITIONS
             * of its participants (competitions with no OG slot) */
            int vb=0;
            if(mjson_get_bool(c,vl,"$.viewer_button",&vb)>0)d->viewer_button=(uint8_t)(vb!=0);
            {   double vr=0;
                if(mjson_get_number(c,vl,"$.viewer_region",&vr)>0 && vr>=80 && vr<=85)
                    d->viewer_region=(uint8_t)vr;
                if(mjson_get_number(c,vl,"$.viewer_region_slot",&vr)>0 && vr>=0 && vr<=1)
                    d->viewer_region_slot=(uint8_t)vr;
            }
            if(mjson_find(c,vl,"$.viewer_native_comp_id",&o,&ol)!=MJSON_TOK_INVALID) {
                double native_id=0;
                if(mjson_get_number(c,vl,"$.viewer_native_comp_id",&native_id)>0 &&
                   native_id>=0.0 && native_id<=255.0 &&
                   native_id==(double)(unsigned)native_id)
                    d->viewer_native_id_plus_one=(uint16_t)((unsigned)native_id+1u);
                else {
                    d->viewer_button=0u;
                    fprintf(stderr,"[ce-viewer] invalid native menu alias def=%u\n",(unsigned)d->id);
                }
            }
        }
        {   double order=0;
            if(json_str(c,vl,"$.viewer_group",t,sizeof t))
                snprintf(d->viewer_group,sizeof d->viewer_group,"%.19s",t);
            if(json_str(c,vl,"$.viewer_short",t,sizeof t))
                snprintf(d->viewer_short,sizeof d->viewer_short,"%.17s",t);
            if(mjson_get_number(c,vl,"$.viewer_order",&order)>0 && order>=0 && order<=65535)
                d->viewer_order=(uint16_t)order;
            if(mjson_get_number(c,vl,"$.viewer_parent",&order)>0 && order>0 && order<=2147483647.0)
                d->viewer_parent=(uint32_t)order;
        }
        {int od=0;if(mjson_get_bool(c,vl,"$.on_demand",&od)>0)d->on_demand=(uint8_t)(od!=0);}
        if(mjson_get_number(c,vl,"$.type",&v)>0 && v>=0 && v<=2)d->type=(uint8_t)v;
        else if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"type 0..2");
        if(json_str(c,vl,"$.missing",t,sizeof t) && !d->missing[0])
            snprintf(d->missing,sizeof d->missing,"%.95s",t);
        if(mjson_find(c,vl,"$.table",&o,&ol)==MJSON_TOK_OBJECT &&
           !ExpCeRules_ParseTable(o,ol,NULL,&tbase,&err) && !d->missing[0])
            snprintf(d->missing,sizeof d->missing,"table %.24s: %.56s",err.field,err.reason);
        if(mjson_find(c,vl,"$.match",&o,&ol)==MJSON_TOK_OBJECT) {
            /* base match rules validated per phase (knockout flag differs) */
            ExpCeMatchRules tmp;
            memset(&tmp,0,sizeof tmp);
            if(!ExpCeRules_ParseMatch(o,ol,NULL,&tmp,&err)) {
                /* the base alone may fail (e.g. penalties without knockout):
                 * re-parse leniently: copy fields, validate per phase */
                /* base rules: neutral (one leg, no knockout flags) unless
                 * the JSON says otherwise; phases override and validate */
                ExpCeMatchRules lenient;
                memset(&lenient,0,sizeof lenient);
                lenient.legs=1u;lenient.provenance=EXP_CE_PROV_JSON_TEMPLATE;
                if(ExpCeRules_ParseMatch(o,ol,&lenient,&tmp,&err))mbase=tmp;
                else if(!d->missing[0])
                    snprintf(d->missing,sizeof d->missing,"match %.24s: %.56s",
                             err.field,err.reason);
            } else mbase=tmp;
        }
        if(mjson_find(c,vl,"$.phases",&o,&ol)==MJSON_TOK_ARRAY)
            while((poff=mjson_next(o,ol,poff,&pk,&pl,&pv,&plen,&pt))>0 &&
                  d->nphases<EXP_CE_MAX_PHASES) {
                ExpCePhaseDef *ph=&d->phases[d->nphases++];
                (void)parse_phase(o+pv,plen,&tbase,&mbase,ph);
            }
        {   /* split league: the phase takes its groups from the previous single table */
            uint32_t q;
            for(q=0;q<d->nphases;++q) {
                ExpCePhaseDef *sp=&d->phases[q],*prev;
                uint32_t z,total=0u;
                if(!sp->split_n)continue;
                if(!q || sp->kind!=EXP_CE_PHASE_TABLE || d->phases[q-1u].kind!=EXP_CE_PHASE_TABLE ||
                   d->phases[q-1u].groups!=1u) {
                    if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"split: needs a previous single TABLE phase");
                    continue;
                }
                prev=&d->phases[q-1u];
                for(z=0;z<sp->split_n;++z)total+=sp->split_size[z];
                if(total>EXP_CE_MAX_ENTRANTS) {
                    if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"split: too many clubs");
                    continue;
                }
                sp->groups=sp->split_n;
                sp->pairing=EXP_CE_PAIR_LISTED;
                prev->qualify=(uint8_t)total;               /* every club goes on */
                if(sp->split_carry)sp->table.carry_stage=EXP_CE_STAGE(q-1u,1u);
            }
        }
        {   /* v00.13.430 native family pool draw of the bottom division (Ecuador Ascenso and any other). */
            const char *pd=NULL;int pdl=0;
            if(mjson_find(c,vl,"$.pool_draw",&pd,&pdl)!=MJSON_TOK_INVALID) {
                double cnt=0,ab=0;
                if(mjson_find(c,vl,"$.pool_draw",&pd,&pdl)!=MJSON_TOK_OBJECT ||
                   mjson_get_number(pd,pdl,"$.count",&cnt)<=0 || cnt<1 || cnt>EXP_CE_MAX_ENTRANTS ||
                   mjson_get_number(pd,pdl,"$.above",&ab)<=0 || ab<0 || ab>15) {
                    if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"pool_draw: count/above");
                } else {
                    const char *pa=NULL;int pal=0,off3=0,k3,kl3,v3,vl3,t3;
                    d->pool_draw=1u;d->pool_draw_count=(uint8_t)cnt;d->pool_draw_above=(uint8_t)ab;
                    if(mjson_find(pd,pdl,"$.pool",&pa,&pal)==MJSON_TOK_ARRAY) {
                        while((off3=mjson_next(pa,pal,off3,&k3,&kl3,&v3,&vl3,&t3))>0) {
                            char ck[24];ExpandedClubKey kk;uint32_t q;
                            if(d->pool_n>=EXP_CE_MAX_POOL || t3!=MJSON_TOK_STRING || vl3<5 || vl3>=26) {
                                if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"pool_draw: invalid list/capacity");
                                break;
                            }
                            memcpy(ck,pa+v3+1,(size_t)vl3-2u);ck[vl3-2]=0;
                            if(!parse_club(ck,world,&kk)) {
                                if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"pool_draw: club key");
                                break;
                            }
                            for(q=0u;q<d->pool_n && d->pool_clubs[q]!=kk.stable_club;++q){}
                            if(q<d->pool_n) {
                                if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"pool_draw: duplicate club");
                                break;
                            }
                            d->pool_clubs[d->pool_n++]=(uint32_t)kk.stable_club;
                        }
                        if(off3<0 && !d->missing[0])snprintf(d->missing,sizeof d->missing,"pool_draw: list parse");
                    } else if(mjson_find(pd,pdl,"$.pool",&pa,&pal)!=MJSON_TOK_INVALID) {
                        if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"pool_draw: list type");
                    }
                }
            }
        }
        {   /* v00.13.430 clubs that can never take a promotion place (reserve sides): skipped in ranking order. */
            const char *pe=NULL;int pel=0,off3=0,k3,kl3,v3,vl3,t3;
            if(mjson_find(c,vl,"$.promotion_exclude",&pe,&pel)!=MJSON_TOK_INVALID) {
                if(mjson_find(c,vl,"$.promotion_exclude",&pe,&pel)!=MJSON_TOK_ARRAY) {
                    if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"promotion_exclude");
                } else
                    while((off3=mjson_next(pe,pel,off3,&k3,&kl3,&v3,&vl3,&t3))>0) {
                        char ck[24],canonical[24];ExpandedClubKey kk;
                        unsigned q;
                        if(d->promo_excl_n>=sizeof d->promo_excl/sizeof d->promo_excl[0] ||
                           t3!=MJSON_TOK_STRING || vl3<5 || vl3>=26){off3=-1;break;}
                        memcpy(ck,pe+v3+1,(size_t)vl3-2u);ck[vl3-2]=0;
                        if(!parse_club(ck,world,&kk)){off3=-1;break;}
                        snprintf(canonical,sizeof canonical,"%u:%u",(unsigned)(kk.stable_club>>16),
                                 (unsigned)(kk.stable_club&65535u));
                        if(strcmp(ck,canonical)){off3=-1;break;}
                        for(q=0u;q<d->promo_excl_n;++q)if(d->promo_excl[q]==kk.stable_club)break;
                        if(q<d->promo_excl_n){off3=-1;break;}
                        d->promo_excl[d->promo_excl_n++]=(uint32_t)kk.stable_club;
                    }
                if(off3<0) {
                    d->promo_excl_n=0u;
                    if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"promotion_exclude: invalid, duplicate or capacity");
                }
            }
            {int pe2=0;if(mjson_get_bool(c,vl,"$.promotion_exclude_entry",&pe2)>0 && pe2)d->promo_excl_entry=1u;}
            {
                const char *pf=NULL;int pfl=0,off4=0,k4,kl4,v4,vl4,t4;
                if(mjson_find(c,vl,"$.promotion_exclude_family",&pf,&pfl)!=MJSON_TOK_INVALID) {
                    if(mjson_find(c,vl,"$.promotion_exclude_family",&pf,&pfl)!=MJSON_TOK_ARRAY) {
                        if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"promotion_exclude_family");
                    } else while((off4=mjson_next(pf,pfl,off4,&k4,&kl4,&v4,&vl4,&t4))>0) {
                        char ck[24],mk[24];const char *ma=NULL;int mal=0,mo=0,mk2,mkl2,mv2,mvl2,mt2;
                        ExpandedClubKey kk;unsigned q;
                        if(t4!=MJSON_TOK_OBJECT || !json_str(pf+v4,vl4,"$.club",ck,sizeof ck) ||
                           !parse_club(ck,world,&kk)){off4=-1;break;}
                        for(q=0u;q<d->promo_excl_n && d->promo_excl[q]!=kk.stable_club;++q){}
                        if(q>=d->promo_excl_n || mjson_find(pf+v4,vl4,"$.members",&ma,&mal)!=MJSON_TOK_ARRAY ||
                           d->promo_fam_n[q]>=8u){off4=-1;break;}
                        while((mo=mjson_next(ma,mal,mo,&mk2,&mkl2,&mv2,&mvl2,&mt2))>0) {
                            ExpandedClubKey mm;unsigned z;int dup=0;
                            if(mt2!=MJSON_TOK_STRING || mvl2<5 || mvl2>=26){off4=-1;break;}
                            memcpy(mk,ma+mv2+1,(size_t)mvl2-2u);mk[mvl2-2]=0;
                            if(!parse_club(mk,world,&mm)){off4=-1;break;}
                            for(z=0u;z<d->promo_fam_n[q];++z)if(d->promo_fam[q][z]==mm.stable_club)dup=1;
                            if(!dup && d->promo_fam_n[q]<8u)
                                d->promo_fam[q][d->promo_fam_n[q]++]=(uint32_t)mm.stable_club;
                        }
                        if(off4<0 || !d->promo_fam_n[q]){off4=-1;break;}
                    }
                    if(off4<0 && !d->missing[0])snprintf(d->missing,sizeof d->missing,"promotion_exclude_family: invalid club/members");
                }
            }
        }
        {   /* Canonical stable keys; reject mixed/invalid/duplicate links. */
            const char *arr2=NULL;int al2=0,off2=0,k2,kl2,v2,vl2,t2;
            if(mjson_find(c,vl,"$.affiliate_pairs",&arr2,&al2)!=MJSON_TOK_INVALID) {
                if(!native || native->division || native->divisions!=3u ||
                   mjson_find(c,vl,"$.affiliate_pairs",&arr2,&al2)!=MJSON_TOK_ARRAY){free(d);return -1;}
                while((off2=mjson_next(arr2,al2,off2,&k2,&kl2,&v2,&vl2,&t2))>0) {
                    char a[24],b[24],canonical[24];ExpandedClubKey pa={0},fi={0};unsigned z;
                    if(t2!=MJSON_TOK_OBJECT || d->affiliate_n>=8u ||
                       !json_str(arr2+v2,vl2,"$.parent",a,sizeof a) ||
                       !json_str(arr2+v2,vl2,"$.filial",b,sizeof b) ||
                       !parse_club(a,world,&pa) || !parse_club(b,world,&fi) ||
                       (pa.stable_club>>16)!=native->country || (fi.stable_club>>16)!=native->country ||
                       pa.stable_club==fi.stable_club){free(d);return -1;}
                    snprintf(canonical,sizeof canonical,"%u:%u",(unsigned)(pa.stable_club>>16),(unsigned)(pa.stable_club&65535u));
                    if(strcmp(a,canonical)){free(d);return -1;}
                    snprintf(canonical,sizeof canonical,"%u:%u",(unsigned)(fi.stable_club>>16),(unsigned)(fi.stable_club&65535u));
                    if(strcmp(b,canonical)){free(d);return -1;}
                    for(z=0;z<d->affiliate_n;++z)
                        if(d->affiliate_filial[z]==fi.stable_club ||
                           d->affiliate_parent[z]==fi.stable_club ||
                           d->affiliate_filial[z]==pa.stable_club){free(d);return -1;}
                    d->affiliate_parent[d->affiliate_n]=pa.stable_club;
                    d->affiliate_filial[d->affiliate_n++]=fi.stable_club;
                }
                if(off2<0 || !d->affiliate_n){free(d);return -1;}
            }
        }
        if(!d->nphases && !d->missing[0])
            snprintf(d->missing,sizeof d->missing,"phases");
        {   /* Explicit independent annual ranking rules (paired tournaments). */
            const char *ao=NULL;int al=0;
            const int at=mjson_find(c,vl,"$.annual_table",&ao,&al);
            if(at!=MJSON_TOK_INVALID) {
                d->annual_aggregate=1u;
                if(at!=MJSON_TOK_OBJECT || !ExpCeRules_ParseTable(ao,al,NULL,&d->annual_table,NULL))
                    if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"annual_table: invalid explicit rules");
            }
        }
        {   /* A third paired half in the annual table: "annual_mid": competition id of the intermediate tournament. */
            uint32_t mid=0u;const char *mo=NULL;int ml=0;
            if(mjson_find(c,vl,"$.annual_mid",&mo,&ml)!=MJSON_TOK_INVALID) {
                if(!d->annual_aggregate || !ranked_number(c,vl,"$.annual_mid",1u,UINT32_MAX,&mid)) {
                    if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"annual_mid: needs annual_table and a competition id");
                }else d->annual_mid=mid;
            }
        }
        {   /* Opt-in compact retention window for multi-year movement totals. */
            const char *avg=NULL;int al=0;uint32_t years=0u;
            if(mjson_find(c,vl,"$.annual_average_years",&avg,&al)!=MJSON_TOK_INVALID){
                if(!ranked_number(c,vl,"$.annual_average_years",1u,UINT8_MAX,&years)){
                    if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"annual_average_years: invalid");
                }else d->annual_average_years=(uint8_t)years;
            }
        }
        {   /* v00.13.355 "interim":{"phase":0,"tiers":[4,4,4,2],"cross":[...],"exclude_last_unequal":true} */
            const char *io=NULL;int iol=0;
            if(mjson_find(c,vl,"$.interim",&io,&iol)==MJSON_TOK_OBJECT) {
                static const char *xc[]={"","GROUP_POSITION","POINTS","GOAL_DIFF","GOALS_FOR","AWAY_GOALS_FOR",
                                         "WINS","AWAY_WINS","DISCIPLINE","ACCESS_LIST","INTERIM_RANK",
                                     "OPP_POINTS","OPP_GOAL_DIFF","OPP_GOALS_FOR","FIFA_RANK"};
                const char *a=NULL;int al=0,off=0,ko,kl,vo,vl2,vt;
                double pv=0;int eb=0;
                if(mjson_get_number(io,iol,"$.phase",&pv)>0)d->interim_phase=(uint8_t)pv;
                if(mjson_get_bool(io,iol,"$.exclude_last_unequal",&eb)>0)d->interim_exclude_last=(uint8_t)(eb!=0);
                if(mjson_get_number(io,iol,"$.after_round",&pv)>0) {
                    if(pv<1 || pv>64 || pv!=(double)(uint32_t)pv){if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"interim.after_round");}
                    else d->interim_round=(uint8_t)pv;
                }
                if(mjson_find(io,iol,"$.tiers",&a,&al)==MJSON_TOK_ARRAY)
                    while((off=mjson_next(a,al,off,&ko,&kl,&vo,&vl2,&vt))>0 && d->ninterim_tiers<8u) {
                        char nb[8];if(vl2>=(int)sizeof nb)break;memcpy(nb,a+vo,(size_t)vl2);nb[vl2]=0;
                        d->interim_tiers[d->ninterim_tiers++]=(uint8_t)atoi(nb);
                    }
                off=0;
                if(mjson_find(io,iol,"$.cross",&a,&al)==MJSON_TOK_ARRAY)
                    while((off=mjson_next(a,al,off,&ko,&kl,&vo,&vl2,&vt))>0 && d->ninterim_cross<12u) {
                        char nb[24];unsigned q;int f=0;
                        if(vt!=MJSON_TOK_STRING || vl2-2>=(int)sizeof nb)break;
                        memcpy(nb,a+vo+1,(size_t)(vl2-2));nb[vl2-2]=0;
                        for(q=1;q<sizeof xc/sizeof xc[0];++q)if(!strcmp(nb,xc[q])){d->interim_cross[d->ninterim_cross++]=(uint8_t)q;f=1;}
                        if(!f && !d->missing[0])snprintf(d->missing,sizeof d->missing,"interim.cross %.40s",nb);
                    }
                if(!d->ninterim_tiers || !d->ninterim_cross)snprintf(d->missing,sizeof d->missing,"interim");
            }
        }
        {   /* v00.13.355 "final_ranking":[{"order":"FIXED"|"INTERIM","select":[{"winner":[p,t]}|
             * {"loser":[p,t]}|{"winners":p}|{"losers":p}|{"interim":[a,b]}]}] (phases 1-based) */
            const char *fa=NULL;int fl=0,off=0,ko,kl,vo,vl2,vt;
            if(mjson_find(c,vl,"$.final_ranking",&fa,&fl)==MJSON_TOK_ARRAY)
                while((off=mjson_next(fa,fl,off,&ko,&kl,&vo,&vl2,&vt))>0) {
                    const char *sa=NULL;int sl=0,so=0,sk,skl,sv,svl,st;
                    char ord[16];
                    if(vt!=MJSON_TOK_OBJECT || d->nbuckets>=16u){snprintf(d->missing,sizeof d->missing,"final_ranking");break;}
                    {const int has=json_str(fa+vo,vl2,"$.order",ord,sizeof ord);
                     d->buckets[d->nbuckets].by_interim=(uint8_t)(has && !strcmp(ord,"CAMPAIGN")?2:has && !strcmp(ord,"INTERIM")?1:0);}
                    if(mjson_find(fa+vo,vl2,"$.select",&sa,&sl)!=MJSON_TOK_ARRAY){snprintf(d->missing,sizeof d->missing,"final_ranking.select");break;}
                    while((so=mjson_next(sa,sl,so,&sk,&skl,&sv,&svl,&st))>0) {
                        double x=0,y=0;
                        uint8_t kind=0;
                        const char *o2=sa+sv;
                        if(d->buckets[d->nbuckets].nsel>=4u)break;
                        if(mjson_get_number(o2,svl,"$.winner[0]",&x)>0 && mjson_get_number(o2,svl,"$.winner[1]",&y)>0)kind=1;
                        else if(mjson_get_number(o2,svl,"$.loser[0]",&x)>0 && mjson_get_number(o2,svl,"$.loser[1]",&y)>0)kind=2;
                        else if(mjson_get_number(o2,svl,"$.winners",&x)>0)kind=3;
                        else if(mjson_get_number(o2,svl,"$.losers",&x)>0)kind=4;
                        else if(mjson_get_number(o2,svl,"$.interim[0]",&x)>0 && mjson_get_number(o2,svl,"$.interim[1]",&y)>0)kind=5;
                        else if(mjson_get_number(o2,svl,"$.table[0]",&x)>0 && mjson_get_number(o2,svl,"$.table[1]",&y)>0)kind=8;   /* rank y of the single-group TABLE phase x */
                        else if(mjson_get_number(o2,svl,"$.overall[0]",&x)>0 && mjson_get_number(o2,svl,"$.overall[1]",&y)>0)kind=9;   /* rank y over all groups of the TABLE phase x */
                        else if(mjson_get_number(o2,svl,"$.phase_campaign_rest",&x)>0 &&
                                x>=1 && x<=EXP_CE_MAX_PHASES && x==(uint32_t)x)kind=11;
                        else if(mjson_get_number(o2,svl,"$.phase_rest",&x)>0 && x>=1 && x<=EXP_CE_MAX_PHASES)kind=10;   /* every club of TABLE phase x not placed: points per match, GD, GF */
                        else {int rb=0;if(mjson_get_bool(o2,svl,"$.rest",&rb)>0 && rb){kind=6;x=0;}   /* v00.13.357 */
                            else if(mjson_get_bool(o2,svl,"$.qualified",&rb)>0 && rb){kind=7;x=0;}}   /* v00.13.360 */
                        if(!kind){snprintf(d->missing,sizeof d->missing,"final_ranking selector");break;}
                        if(kind!=5 && kind!=6 && kind!=7 && x>=1)x-=1;   /* phases are 1-based in JSON */
                        d->buckets[d->nbuckets].sel[d->buckets[d->nbuckets].nsel].kind=kind;
                        d->buckets[d->nbuckets].sel[d->buckets[d->nbuckets].nsel].a=(uint8_t)x;
                        d->buckets[d->nbuckets].sel[d->buckets[d->nbuckets].nsel].b=(uint8_t)y;
                        ++d->buckets[d->nbuckets].nsel;
                    }
                    ++d->nbuckets;
                }
        }
        (void)json_str(c,vl,"$.next_missing",d->next_missing,sizeof d->next_missing);
        {   double cyv=0;   /* v00.13.355 biennial competitions */
            if(mjson_get_number(c,vl,"$.cycle_years",&cyv)>0 && cyv>=1 && cyv<=8)d->cycle_years=(uint8_t)cyv;
            cyv=0;   /* v00.13.360 the edition (e.g. EURO 2032) starts with its qualifying the year(s) before */
            if(mjson_get_number(c,vl,"$.start_year_offset",&cyv)>0 && cyv>=0 && cyv<=2)d->start_year_offset=(uint8_t)cyv;
        }
        if(mjson_find(c,vl,"$.expiry",&o,&ol)==MJSON_TOK_OBJECT) {
            if(json_str(o,ol,"$.date",t,sizeof t) &&
               parse_md(t,&d->expiry_m,&d->expiry_d)) {
                d->has_expiry=1u;
                if(mjson_get_number(o,ol,"$.year_offset",&v)>0 && v>=0 && v<=2)
                    d->expiry_year_offset=(uint8_t)v;
            } else if(!d->missing[0])
                snprintf(d->missing,sizeof d->missing,"expiry.date MM-DD");
        }
        /* first edition */
        if(mjson_find(c,vl,"$.first_edition",&o,&ol)==MJSON_TOK_OBJECT) {
            const char *ea=NULL;
            int el=0,eo=0,ek,ekl,ev,evl,et;
            if(mjson_get_number(o,ol,"$.year",&v)>0 && v>=1990 && v<=2199)
                d->first_year=(uint16_t)v;
            if(json_str(o,ol,"$.missing",t,sizeof t) && !d->missing[0])
                snprintf(d->missing,sizeof d->missing,"first edition: %.80s",t);
            {   int fs=0;
                if(mjson_get_bool(o,ol,"$.from_sources",&fs)>0)d->first_from_sources=(uint8_t)(fs!=0);
            }
            if(mjson_find(o,ol,"$.entrants",&ea,&el)==MJSON_TOK_ARRAY)
                while((eo=mjson_next(ea,el,eo,&ek,&ekl,&ev,&evl,&et))>0) {
                    ExpCeEntrant *x;
                    char ck[24];
                    if(d->nfirst>=EXP_CE_MAX_ENTRANTS)break;
                    x=&d->first[d->nfirst];
                    memset(x,0,sizeof *x);
                    if(et==MJSON_TOK_OBJECT &&
                       json_str(ea+ev,evl,"$.nation",ck,sizeof ck)) {
                        /* v00.13.355 national team: "file:ordinal" of the OG
                         * region files 80..85 (NATIONAL key, never a club) */
                        unsigned nf=0,no=0;
                        if(sscanf(ck,"%u:%u",&nf,&no)!=2 || nf<80u || nf>85u || no>255u) {
                            if(!d->missing[0])snprintf(d->missing,sizeof d->missing,
                                "first_edition.entrants[%lu].nation",(unsigned long)d->nfirst);
                            continue;
                        }
                        x->club=ExpandedNationalKey(world,(uint16_t)((nf<<8)|no));
                    } else if(et!=MJSON_TOK_OBJECT ||
                       !json_str(ea+ev,evl,"$.club",ck,sizeof ck) ||
                       !parse_club(ck,world,&x->club)) {
                        if(!d->missing[0])snprintf(d->missing,sizeof d->missing,
                            "first_edition.entrants[%lu].club",(unsigned long)d->nfirst);
                        continue;
                    }
                    if(!json_str(ea+ev,evl,"$.source",t,sizeof t) ||
                       strcmp(t,"VERIFIED")!=0) {
                        if(!d->missing[0])snprintf(d->missing,sizeof d->missing,
                            "first_edition.entrants[%lu]: not VERIFIED",
                            (unsigned long)d->nfirst);
                    }
                    x->source=EXP_CE_SRC_LISTED;
                    x->seed=(uint8_t)(d->nfirst+1u);
                    if(mjson_get_number(ea+ev,evl,"$.group",&v)>0 && v>=1 && v<=EXP_CE_MAX_GROUPS)
                        x->group=(uint8_t)v;
                    if(mjson_get_number(ea+ev,evl,"$.join_phase",&v)>0 && v>=0 && v<8)
                        x->join_phase=(uint8_t)v;
                    ++d->nfirst;
                }
            if(!d->nfirst && !d->first_from_sources && !d->missing[0])
                snprintf(d->missing,sizeof d->missing,"first_edition.entrants");
        }
        /* participants of the following editions */
        if(mjson_find(c,vl,"$.next_entrants",&o,&ol)==MJSON_TOK_ARRAY) {
            int so=0,sk,skl,sv,svl,st;
            while((so=mjson_next(o,ol,so,&sk,&skl,&sv,&svl,&st))>0) {
                ExpCeSourceSpec *sp;
                const char *sj=o+sv;
                if(d->nsources>=EXP_CE_MAX_SOURCES) {   /* never drop an entry rule silently */
                    snprintf(d->missing,sizeof d->missing,"next_entrants: more than %u rules",(unsigned)EXP_CE_MAX_SOURCES);
                    break;
                }
                sp=&d->sources[d->nsources];
                memset(sp,0,sizeof *sp);
                if(st!=MJSON_TOK_OBJECT || !json_str(sj,svl,"$.source",t,sizeof t))
                    continue;
                if(strcmp(t,"CUP_ACCESS")==0) {
                    if(!parse_access(sj,svl,d)) {
                        if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"invalid CUP_ACCESS");
                        continue;
                    }
                    sp->source=EXP_CE_SRC_CUP_ACCESS;sp->competition=d->access_members[0];
                    ++d->nsources;
                    continue;
                }
                if(strcmp(t,"LEAGUE_RANK")==0)sp->source=EXP_CE_SRC_LEAGUE_RANK;
                else if(strcmp(t,"CUP_WINNER")==0)sp->source=EXP_CE_SRC_CUP_WINNER;
                else if(strcmp(t,"CUP_RUNNER_UP")==0)sp->source=EXP_CE_SRC_CUP_RUNNER_UP;
                else if(strcmp(t,"LISTED")==0)sp->source=EXP_CE_SRC_LISTED;
                else if(strcmp(t,"INTERIM_RANK")==0)sp->source=EXP_CE_SRC_INTERIM_RANK;
                else if(strcmp(t,"ANNUAL_AFTER_MID")==0)sp->source=EXP_CE_SRC_ANNUAL_AFTER_MID;
                else if(strcmp(t,"LEAGUE_MEMBERS")==0)sp->source=EXP_CE_SRC_LEAGUE_MEMBERS;
                else if(strcmp(t,"LEAGUE_POOL")==0)sp->source=EXP_CE_SRC_LEAGUE_POOL;
                else if(strcmp(t,"PUBLIC_RANK")==0)sp->source=EXP_CE_SRC_PUBLIC_RANK;
                else if(strcmp(t,"SAME_ASSOCIATION_LEAGUE")==0)sp->source=EXP_CE_SRC_SAME_ASSOC;
                else continue;
                {   /* generic pool / exclusion lists ("country:slot" keys) */
                    const char *la=NULL;
                    int ll=0,lo=0,lk,lkl,lv,lvl,lt;
                    if(mjson_find(sj,svl,"$.clubs",&la,&ll)==MJSON_TOK_ARRAY)
                        while((lo=mjson_next(la,ll,lo,&lk,&lkl,&lv,&lvl,&lt))>0 &&
                              sp->nclubs<EXP_CE_MAX_POOL) {
                            char ck[24];
                            ExpandedClubKey kk;
                            if(lt!=MJSON_TOK_STRING || lvl<5 || lvl>=26)continue;
                            memcpy(ck,la+lv+1,(size_t)lvl-2u);ck[lvl-2]=0;
                            if(parse_club(ck,world,&kk))
                                sp->clubs[sp->nclubs++]=kk.stable_club;
                        }
                    lo=0;
                    if(mjson_find(sj,svl,"$.exclude",&la,&ll)==MJSON_TOK_ARRAY)
                        while((lo=mjson_next(la,ll,lo,&lk,&lkl,&lv,&lvl,&lt))>0 &&
                              sp->nexclude<EXP_CE_MAX_EXCLUDE) {
                            char ck[24];
                            ExpandedClubKey kk;
                            if(lt!=MJSON_TOK_STRING || lvl<5 || lvl>=26)continue;
                            memcpy(ck,la+lv+1,(size_t)lvl-2u);ck[lvl-2]=0;
                            if(parse_club(ck,world,&kk))
                                sp->exclude[sp->nexclude++]=kk.stable_club;
                        }
                    if(mjson_get_number(sj,svl,"$.count",&v)>0 && v>=1 && v<=64)
                        sp->count=(uint8_t)v;
                }
                if(mjson_get_number(sj,svl,"$.competition",&v)>0)sp->competition=(uint32_t)v;
                else {
                    double cc=0,cid=0,dv=0;
                    if(mjson_get_number(sj,svl,"$.league.country",&cc)>0 &&
                       mjson_get_number(sj,svl,"$.league.comp_id",&cid)>0 &&
                       mjson_get_number(sj,svl,"$.league.division",&dv)>0)
                        sp->competition=ExpCe_LeagueCompetitionId(
                            (uint8_t)cc,(uint8_t)cid,(uint8_t)dv);
                }
                if(mjson_get_number(sj,svl,"$.from",&v)>0 && v>=1 && v<=255)
                    sp->rank_from=(uint8_t)v;
                if(mjson_get_number(sj,svl,"$.to",&v)>0 && v>=1 && v<=255)
                    sp->rank_to=(uint8_t)v;
                {
                    int b=0;
                    if(mjson_get_bool(sj,svl,"$.reallocate",&b)>0)sp->reallocate=(uint8_t)(b!=0);
                    b=0;
                    if(mjson_get_bool(sj,svl,"$.reallocate_same_association",&b)>0)
                        sp->realloc_same_assoc=(uint8_t)(b!=0);
                    b=0;
                    if(mjson_get_bool(sj,svl,"$.unless_blocked",&b)>0)
                        sp->blocked_source_policy=b?1u:2u;
                }
                if(mjson_get_number(sj,svl,"$.alt_competition",&v)>0)sp->alt_competition=(uint32_t)v;
                if(mjson_get_number(sj,svl,"$.rotate.step",&v)>0 && v>=1 && v<=64)sp->rotate_step=(uint8_t)v;
                if(mjson_get_number(sj,svl,"$.rotate.offset",&v)>0 && v>=0 && v<=64)sp->rotate_offset=(uint8_t)v;
                if(mjson_get_number(sj,svl,"$.rotate.random",&v)>0 && v==1)sp->rotate_random=1u;
                {   int b3=0;
                    if(mjson_get_bool(sj,svl,"$.draw_sample",&b3)>0)sp->draw_sample=(uint8_t)(b3!=0);
                }
                {   /* v430 LISTED draw: one entry phase per drawn position (1st direct, others through the preliminary) */
                    const char *dp=NULL;int dpl=0,o3=0,k3,kl3,v3,vl3,t3;
                    if(mjson_find(sj,svl,"$.draw_phases",&dp,&dpl)==MJSON_TOK_ARRAY)
                        while((o3=mjson_next(dp,dpl,o3,&k3,&kl3,&v3,&vl3,&t3))>0 && sp->draw_phase_n<16u) {
                            const long pv=t3==MJSON_TOK_NUMBER?strtol(dp+v3,NULL,10):-1;
                            if(pv<0 || pv>7) {
                                if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"draw_phases");
                                break;
                            }
                            sp->draw_phase[sp->draw_phase_n++]=(uint8_t)pv;
                        }
                    if(o3<0 && !d->missing[0])snprintf(d->missing,sizeof d->missing,"draw_phases");
                }
                if(mjson_get_number(sj,svl,"$.join_phase",&v)>0 && v>=0 && v<8)sp->join_phase=(uint8_t)v;
                {   char sw[16];
                    if(json_str(sj,svl,"$.successor",sw,sizeof sw))
                        sp->successor_only=strcmp(sw,"FIRST")==0?1u:strcmp(sw,"LATER")==0?2u:
                            strcmp(sw,"INITIAL")==0?3u:strcmp(sw,"AFTER_INITIAL")==0?4u:0u;
                }
                {   int b2=0;
                    const char *ma=NULL;
                    int mal=0,mo=0,mk,mkl,mv,mvl,mt;
                    if(mjson_get_bool(sj,svl,"$.skip_qualified",&b2)>0)sp->skip_qualified=(uint8_t)(b2!=0);
                    if(mjson_find(sj,svl,"$.not_members_of",&ma,&mal)==MJSON_TOK_ARRAY) {
                        while((mo=mjson_next(ma,mal,mo,&mk,&mkl,&mv,&mvl,&mt))>0 && sp->nnot_members<3u)
                            if(mt==MJSON_TOK_NUMBER)sp->not_members[sp->nnot_members++]=(uint32_t)strtoul(ma+mv,NULL,10);
                        mo=0;ma=NULL;mal=0;
                    }
                    b2=0;
                    if(mjson_get_bool(sj,svl,"$.else_next",&b2)>0)sp->else_next=(uint8_t)(b2!=0);
                    b2=0;
                    if(mjson_get_bool(sj,svl,"$.else_runner_up",&b2)>0 && b2)sp->else_next=2u;
                    {double ft2=0;if(mjson_get_number(sj,svl,"$.fill_to",&ft2)>0 && ft2>=1 && ft2<=250)sp->fill_to=(uint8_t)ft2;}
                    {int lw=0;if(mjson_get_bool(sj,svl,"$.lone_wins",&lw)>0)sp->fill_lone=(uint8_t)(lw!=0);}
                    b2=0;
                    if(mjson_get_bool(sj,svl,"$.after_duplicate",&b2)>0)sp->after_duplicate=(uint8_t)(b2!=0);
                    {const char *fa=NULL;int fl=0,fo=0,fk,fkl,fv,fvl,ft;
                     if(mjson_find(sj,svl,"$.fallback",&fa,&fl)==MJSON_TOK_ARRAY)
                        while((fo=mjson_next(fa,fl,fo,&fk,&fkl,&fv,&fvl,&ft))>0 && sp->nfallback<3u) {
                            double fc=0,fr=0;
                            if(ft==MJSON_TOK_OBJECT && mjson_get_number(fa+fv,fvl,"$.competition",&fc)>0 && fc>0 &&
                               mjson_get_number(fa+fv,fvl,"$.rank",&fr)>0 && fr>=1 && fr<=255) {
                                sp->fallback[sp->nfallback]=(uint32_t)fc;
                                sp->fallback_rank[sp->nfallback++]=(uint8_t)fr;
                            }
                        }}
                    {double so=0;if(mjson_get_number(sj,svl,"$.season_offset",&so)>0 && so>=0 && so<=3 && so==(uint8_t)so)sp->season_back_p1=(uint8_t)(so+1);}
                    {char od[16];
                     if(json_str(sj,svl,"$.order",od,sizeof od) && !strcmp(od,"LAST_SEASON"))sp->order_last_season=1u;}
                    {const char *ra=NULL;int rl=0,ro=0,rk,rkl,rv,rvl,rt;
                     if(mjson_find(sj,svl,"$.only_ranks",&ra,&rl)==MJSON_TOK_ARRAY)
                        while((ro=mjson_next(ra,rl,ro,&rk,&rkl,&rv,&rvl,&rt))>0 && sp->nonly_ranks<3u) {
                            double oc=0,of=0,ot=0;
                            if(rt==MJSON_TOK_OBJECT && mjson_get_number(ra+rv,rvl,"$.competition",&oc)>0 && oc>0 &&
                               mjson_get_number(ra+rv,rvl,"$.from",&of)>0 && of>=1 && of<=255 &&
                               mjson_get_number(ra+rv,rvl,"$.to",&ot)>0 && ot>=of && ot<=255) {
                                sp->only_comp[sp->nonly_ranks]=(uint32_t)oc;
                                sp->only_from[sp->nonly_ranks]=(uint8_t)of;
                                sp->only_to[sp->nonly_ranks++]=(uint8_t)ot;
                            }
                        }}
                    if(mjson_find(sj,svl,"$.only_members_of",&ma,&mal)==MJSON_TOK_ARRAY)
                        while((mo=mjson_next(ma,mal,mo,&mk,&mkl,&mv,&mvl,&mt))>0 && sp->nmembers_of<4u) {
                            double mc=0,mid=0,mdv=0;
                            if(mt==MJSON_TOK_OBJECT &&
                               mjson_get_number(ma+mv,mvl,"$.country",&mc)>0 &&
                               mjson_get_number(ma+mv,mvl,"$.comp_id",&mid)>0 &&
                               mjson_get_number(ma+mv,mvl,"$.division",&mdv)>0)
                                sp->members_of[sp->nmembers_of++]=ExpCe_LeagueCompetitionId((uint8_t)mc,(uint8_t)mid,(uint8_t)mdv);
                        }
                }
                { const char *ec=NULL; int ecl=0;
                  if(mjson_find(sj,svl,"$.expected_count",&ec,&ecl)>0) {
                    if(sp->source!=EXP_CE_SRC_LEAGUE_MEMBERS || mjson_get_number(sj,svl,"$.expected_count",&v)<=0 || v<1 || v>EXP_CE_MAX_ENTRANTS || v!=(uint32_t)v) {
                        if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"invalid LEAGUE_MEMBERS expected_count");
                        continue;
                    }
                    sp->expected_count=(uint8_t)v;
                  }
                }
                {   /* The new flags are strict booleans, never silently ignored. */
                    const char *opt=NULL;int optlen=0,flag=0;
                    if(mjson_find(sj,svl,"$.after_closed",&opt,&optlen)!=MJSON_TOK_INVALID) {
                        if(sp->source!=EXP_CE_SRC_LEAGUE_MEMBERS ||
                           mjson_get_bool(sj,svl,"$.after_closed",&flag)<=0) {
                            if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"invalid after_closed");
                            continue;
                        }
                        sp->after_closed=(uint8_t)(flag!=0);
                    }
                    flag=0;
                    if(mjson_find(sj,svl,"$.preserve_groups",&opt,&optlen)!=MJSON_TOK_INVALID) {
                        if(sp->source!=EXP_CE_SRC_LEAGUE_MEMBERS ||
                           mjson_get_bool(sj,svl,"$.preserve_groups",&flag)<=0) {
                            if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"invalid preserve_groups");
                            continue;
                        }
                        sp->preserve_groups=(uint8_t)(flag!=0);
                    }
                    flag=0;
                    if(mjson_find(sj,svl,"$.rank_groups",&opt,&optlen)!=MJSON_TOK_INVALID) {
                        if(sp->source!=EXP_CE_SRC_LEAGUE_MEMBERS ||
                           mjson_get_bool(sj,svl,"$.rank_groups",&flag)<=0) {
                            if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"invalid rank_groups");
                            continue;
                        }
                        sp->rank_groups=(uint8_t)(flag!=0);
                    }
                    {int sn=0;if(mjson_get_bool(sj,svl,"$.rank_snake",&sn)>0 && sn && sp->rank_groups)sp->rank_snake=1u;}
                }
                if(sp->else_next==2u &&
                   (sp->source!=EXP_CE_SRC_CUP_WINNER || sp->nonly_ranks ||
                    sp->rank_from || sp->rank_to || sp->skip_qualified || sp->reallocate ||
                    sp->realloc_same_assoc || sp->nfallback)) {
                    if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"invalid cup runner-up rule");
                    continue;
                }
                if(sp->source==EXP_CE_SRC_LISTED ? (!sp->count || !sp->nclubs) : (sp->source!=EXP_CE_SRC_SAME_ASSOC && sp->source!=EXP_CE_SRC_PUBLIC_RANK && !sp->competition))continue;
                ++d->nsources;
            }
        }
        if(mjson_get_number(c,vl,"$.last_year",&v)>0 && v>=1990 && v<=2199)d->last_year=(uint16_t)v;
        if(mjson_get_number(c,vl,"$.family",&v)>0)d->family=(uint32_t)v;
        if(mjson_find(c,vl,"$.player_discipline",&o,&ol)==MJSON_TOK_OBJECT && !parse_pdisc(o,ol,d) && !d->missing[0])
            snprintf(d->missing,sizeof d->missing,"player_discipline");
        (void)json_str(c,vl,"$.rules_source",d->rules_source,sizeof d->rules_source);
        if(mjson_find(c,vl,"$.allocation",&o,&ol)==MJSON_TOK_OBJECT && !parse_alloc(o,ol,d) && !d->missing[0])
            snprintf(d->missing,sizeof d->missing,"allocation");
        {   int cg=0;if(mjson_get_bool(c,vl,"$.ct_gate",&cg)>0)d->ct_gate=(uint8_t)(cg!=0);}
        if(mjson_find(c,vl,"$.historical",&o,&ol)==MJSON_TOK_ARRAY) {
            /* v00.13.360 [{"year","phase"(1-based),"group","date","home","away","hg","ag",
             * "et","pens":[h,a],"pre_start"}] */
            int off=0,k2,kl2,v2,vl3,t2;
            while((off=mjson_next(o,ol,off,&k2,&kl2,&v2,&vl3,&t2))>0) {
                const char *x=o+v2,*ta=NULL;int tl=0;
                ExpCeHist h;double nv=0;int b2=0;
                memset(&h,0,sizeof h);h.def=d->id;
                if(mjson_find(x,vl3,"$.club_start",&ta,&tl)!=MJSON_TOK_INVALID) {
                    if(mjson_get_bool(x,vl3,"$.club_start",&b2)<=0 || !b2 || !parse_start_ko(x,vl3,d,&h)) {
                        {   double ph=0,tie=0;char day[16]="?",a[24]="?",b[24]="?";
                            (void)mjson_get_number(x,vl3,"$.phase",&ph);(void)mjson_get_number(x,vl3,"$.tie",&tie);
                            (void)mjson_get_string(x,vl3,"$.date",day,sizeof day);
                            (void)mjson_get_string(x,vl3,"$.home",a,sizeof a);(void)mjson_get_string(x,vl3,"$.away",b,sizeof b);
                            snprintf(d->missing,sizeof d->missing,"past result refused: phase %u tie %u %.10s %.12s v %.12s",
                                     (unsigned)ph,(unsigned)tie,day,a,b);
                        }break;
                    }
                } else {
                if(mjson_get_number(x,vl3,"$.year",&nv)<=0 || nv<1900 || nv>9999){snprintf(d->missing,sizeof d->missing,"historical.year");break;}
                h.year=(uint16_t)nv;
                if(mjson_get_number(x,vl3,"$.phase",&nv)<=0 || nv<1 || nv>EXP_CE_MAX_PHASES){snprintf(d->missing,sizeof d->missing,"historical.phase");break;}
                h.phase=(uint8_t)(nv-1);
                if(mjson_get_number(x,vl3,"$.group",&nv)>0 && nv>=0 && nv<=EXP_CE_MAX_GROUPS)h.group=(uint8_t)nv;
                if(!ExpCeHistory_DateOf(x,vl3,"$.date",&h.day)){snprintf(d->missing,sizeof d->missing,"historical.date");break;}
                if(mjson_find(x,vl3,"$.home",&ta,&tl)!=MJSON_TOK_STRING || !gs_nation(ta,tl,&h.home) ||
                   mjson_find(x,vl3,"$.away",&ta,&tl)!=MJSON_TOK_STRING || !gs_nation(ta,tl,&h.away)){snprintf(d->missing,sizeof d->missing,"historical.team");break;}
                if(mjson_get_number(x,vl3,"$.hg",&nv)<=0 || nv<0 || nv>99){snprintf(d->missing,sizeof d->missing,"historical.hg");break;}
                h.hg=(uint16_t)nv;
                if(mjson_get_number(x,vl3,"$.ag",&nv)<=0 || nv<0 || nv>99){snprintf(d->missing,sizeof d->missing,"historical.ag");break;}
                h.ag=(uint16_t)nv;
                if(mjson_get_bool(x,vl3,"$.et",&b2)>0 && b2)h.flags|=EXP_CE_SCORE_EXTRA_TIME;
                if(mjson_get_number(x,vl3,"$.pens[0]",&nv)>0){h.ph=(uint16_t)nv;
                    if(mjson_get_number(x,vl3,"$.pens[1]",&nv)<=0){snprintf(d->missing,sizeof d->missing,"historical.pens");break;}
                    h.pa=(uint16_t)nv;h.flags|=EXP_CE_SCORE_PENALTIES;}
                b2=0;(void)mjson_get_bool(x,vl3,"$.pre_start",&b2);
                h.flags|=(uint8_t)(EXP_CE_SCORE_HISTORICAL|(b2?EXP_CE_SCORE_HISTORICAL_PRE:0u));
                }
                if(s_nhist==s_caphist) {
                    const uint32_t nc=s_caphist?s_caphist*2u:128u;
                    ExpCeHist *nh=(ExpCeHist *)realloc(s_hist,nc*sizeof *nh);
                    if(!nh){snprintf(d->missing,sizeof d->missing,"historical: memory");break;}
                    s_hist=nh;s_caphist=nc;
                }
                s_hist[s_nhist++]=h;
            }
        }
        if(!d->missing[0]) {
            uint32_t q;
            for(q=0u;q<d->nphases;++q) {
                const uint32_t n=start_ko_count(d,q,d->first_year);
                /* a partly played round needs a date for every tie still to play */
                const ExpCePhaseDef *p=&d->phases[q];
                const uint32_t all=phase_legs_year(d,p,d->first_year)*
                    (p->pairing==EXP_CE_PAIR_DRAW?p->nfixed_pairs:p->nties);
                if(n && n!=all && d->phases[q].ntie_days!=all) {
                    snprintf(d->missing,sizeof d->missing,"historical club START KO: incomplete phase");break;
                }
            }
        }
        {int sb=0;if(mjson_get_bool(c,vl,"$.seeded_bracket",&sb)>0)d->seeded_bracket=(uint8_t)(sb!=0);}
        {double sn=0;if(mjson_get_number(c,vl,"$.seeded_phases",&sn)>0 && sn>0 && sn<100)d->seeded_n=(uint8_t)sn;}
        {const char *lo=NULL;int ll=0;
         if(mjson_find(c,vl,"$.league_bonus",&lo,&ll)==MJSON_TOK_OBJECT) {
             double w=0,f=0,id=0;char key[24];int z;
             if(mjson_get_number(lo,ll,"$.points[0]",&w)<=0 || mjson_get_number(lo,ll,"$.points[1]",&f)<=0 ||
                w<0 || w>20 || f<0 || f>20){if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"league_bonus.points");}
             else {d->lb_points[0]=(uint8_t)w;d->lb_points[1]=(uint8_t)f;}
             for(z=0;z<4;++z) {
                 snprintf(key,sizeof key,"$.table[%d]",z);
                 if(mjson_get_number(lo,ll,key,&id)>0 && id>=1)d->lb_table[d->lb_nt++]=(uint32_t)id;
                 snprintf(key,sizeof key,"$.annual[%d]",z);
                 if(mjson_get_number(lo,ll,key,&id)>0 && id>=1)d->lb_annual[d->lb_na++]=(uint32_t)id;
             }
             if(!d->lb_nt && !d->lb_na && !d->missing[0])snprintf(d->missing,sizeof d->missing,"league_bonus: no competition");
         }}
        {double sn=0;if(mjson_get_number(c,vl,"$.first_edition_phase",&sn)>0 && sn>0 && sn<100)d->first_start_phase=(uint8_t)sn;}
        if(mjson_find(c,vl,"$.entry_draw",&o,&ol)==MJSON_TOK_ARRAY) {
            int off=0,k2,kl2,v2,vl3,t2;
            while((off=mjson_next(o,ol,off,&k2,&kl2,&v2,&vl3,&t2))>0) {
                const int size=t2==MJSON_TOK_NUMBER?atoi(o+v2):0;
                if(size<2 || size>(int)EXP_CE_MAX_ENTRANTS || size>255 || d->nentry_draw>=16u) {
                    if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"entry_draw");
                    break;
                }
                d->entry_draw[d->nentry_draw++]=(uint8_t)size;
            }
        }
        {double a1=0,a2=0,a3=0;
         if(mjson_get_number(c,vl,"$.auto_split.from",&a1)>0 && mjson_get_number(c,vl,"$.auto_split.size",&a2)>0 &&
            mjson_get_number(c,vl,"$.auto_split.to",&a3)>0 && a2>=1 && a2<255 && a1>=0 && a1<8 && a3>=0 && a3<8) {
             d->auto_split_on=1u;d->auto_split_from=(uint8_t)a1;d->auto_split_size=(uint8_t)a2;d->auto_split_to=(uint8_t)a3;
             {double b2=0,b3=0;
              if(mjson_get_number(c,vl,"$.auto_split.size2",&b2)>0 && mjson_get_number(c,vl,"$.auto_split.to2",&b3)>0 &&
                 b2>=1 && b2<255 && b3>=0 && b3<8){d->auto_split_size2=(uint8_t)b2;d->auto_split_to2=(uint8_t)b3;}}
         }}
        {   /* Strict optional permutation, never infer a seed from source order. */
            const int tok=mjson_find(c,vl,"$.successor_seed_order",&o,&ol);
            if(tok!=MJSON_TOK_INVALID) {
                int off=0,k2,kl2,v2,vl3,t2;
                if(tok!=MJSON_TOK_ARRAY) {
                    if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"successor_seed_order: array required");
                } else {
                    while((off=mjson_next(o,ol,off,&k2,&kl2,&v2,&vl3,&t2))>0) {
                        const double seed=t2==MJSON_TOK_NUMBER?strtod(o+v2,NULL):0.0;
                        if(seed<1.0 || seed>(double)EXP_CE_MAX_ENTRANTS || seed!=(uint32_t)seed ||
                           d->nsuccessor_seed_order>=EXP_CE_MAX_ENTRANTS) {
                            if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"successor_seed_order: invalid seed");
                            break;
                        }
                        d->successor_seed_order[d->nsuccessor_seed_order++]=(uint8_t)seed;
                    }
                    if(!d->nsuccessor_seed_order && !d->missing[0])
                        snprintf(d->missing,sizeof d->missing,"successor_seed_order: empty array");
                }
            }
        }
        {double sn=0;if(mjson_get_number(c,vl,"$.entry_draw_from",&sn)>0 && sn>0 && sn<255)d->entry_draw_from=(uint8_t)sn;}
        if(mjson_find(c,vl,"$.entry_rating",&o,&ol)==MJSON_TOK_ARRAY) {
            int off=0,k2,kl2,v2,vl3,t2;
            while((off=mjson_next(o,ol,off,&k2,&kl2,&v2,&vl3,&t2))>0) {
                char ck[24];ExpandedClubKey kk;double pt=0;
                if(t2!=MJSON_TOK_OBJECT || d->nrating>=256u || !json_str(o+v2,vl3,"$.club",ck,sizeof ck) ||
                   !parse_club(ck,world,&kk) || mjson_get_number(o+v2,vl3,"$.points",&pt)<=0 || pt<0) {
                    if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"entry_rating");
                    break;
                }
                d->rating[d->nrating].club=kk.stable_club;d->rating[d->nrating].points=(uint32_t)pt;++d->nrating;
            }
        }
        if(mjson_find(c,vl,"$.public_ranking",&o,&ol)==MJSON_TOK_OBJECT)load_public_ranking(o,ol,d->id,d->country,world);
        if(mjson_find(c,vl,"$.federations",&o,&ol)==MJSON_TOK_ARRAY) {
            int off=0,k2,kl2,v2,vl3,t2;
            while((off=mjson_next(o,ol,off,&k2,&kl2,&v2,&vl3,&t2))>0) {
                double id=0;
                if(d->nfed>=10u || mjson_get_number(o+v2,vl3,"$[0]",&id)<=0 ||
                   mjson_get_string(o+v2,vl3,"$[1]",d->fed_uf[d->nfed],3)<=0) {
                    if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"federations");
                    break;
                }
                d->fed[d->nfed++]=(uint32_t)id;
            }
        }
        {int ro=0;if(mjson_get_bool(c,vl,"$.register_only",&ro)>0)d->register_only=(uint8_t)(ro!=0);}
        {char lt[20];
         if(json_str(c,vl,"$.layout",lt,sizeof lt)) {
             d->layout=strcmp(lt,"PLAYOFF_FINAL")==0?EXP_CE_LAYOUT_PLAYOFF_FINAL:
                       strcmp(lt,"THREE_CORNER")==0?EXP_CE_LAYOUT_THREE_CORNER:0u;
             if((!d->layout || d->nphases!=(d->layout==EXP_CE_LAYOUT_PLAYOFF_FINAL?2u:3u)) && !d->missing[0])
                 snprintf(d->missing,sizeof d->missing,"layout");
             d->phases[0].table=tbase;
         }}
        {double rp=0;if(mjson_get_number(c,vl,"$.rank_order_phase",&rp)>0 && rp>=1 && rp<=EXP_CE_MAX_PHASES)d->rank_phase=(uint8_t)rp;}
        {int ob=0;if(mjson_get_bool(c,vl,"$.order_by_regional_rank",&ob)>0)d->order_by_regional_rank=(uint8_t)(ob!=0);}
        {const int tk=mjson_find(c,vl,"$.regional_rank",&o,&ol);
         if(tk!=MJSON_TOK_INVALID && (tk!=MJSON_TOK_OBJECT || !parse_regional_rank(o,ol,d))) {
             /* A malformed opt-in must also fail the cross-definition gate. */
             if(!d->regional_rank_n)d->regional_rank_n=1u;
             if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"regional_rank: invalid definition");
         }}
        {const int tk=mjson_find(c,vl,"$.ranked_playoff",&o,&ol);
         /* v00.13.388: never overwrite a specific reason already recorded (a phase rule such as
          * match.provenance) with the generic text: the cause must reach the log */
         if(tk!=MJSON_TOK_INVALID && (tk!=MJSON_TOK_OBJECT || !parse_ranked_playoff(o,ol,d)) && !d->missing[0]) {
             uint32_t pi;
             for(pi=0u;pi<d->nphases && !d->phases[pi].missing[0];++pi){}
             if(pi<d->nphases)   /* the phase rule that failed (e.g. match.provenance) is the real cause */
                 snprintf(d->missing,sizeof d->missing,"phase %u: %.60s",
                          (unsigned)pi,d->phases[pi].missing);
             else snprintf(d->missing,sizeof d->missing,"ranked_playoff: invalid definition");
         }}
        {const int jt=mjson_find(c,vl,"$.joint_start_history",&o,&ol);
         if(jt!=MJSON_TOK_INVALID && !d->missing[0] &&
            (jt!=MJSON_TOK_OBJECT || !def_check(d) || !parse_joint_start(o,ol,d)))
             if(!d->missing[0])snprintf(d->missing,sizeof d->missing,"joint_start_history: invalid witness");}
        {const int ot=mjson_find(c,vl,"$.table_start_history",&o,&ol);
         if(ot!=MJSON_TOK_INVALID && !d->missing[0]) {
             int good=(ot==MJSON_TOK_OBJECT || ot==MJSON_TOK_ARRAY) && def_check(d);
             if(good && ot==MJSON_TOK_OBJECT)good=parse_ord_start(o,ol,d);
             else if(good) {
                 int ao=0,ak,akl,av,avl,at;
                 while(good && (ao=mjson_next(o,ol,ao,&ak,&akl,&av,&avl,&at))>0)
                     good=at==MJSON_TOK_OBJECT && parse_ord_start(o+av,avl,d);
             }
             if(!good && !d->missing[0])
                 {   static const char *const why_[]={"groups or competition shape","group entry","later-phase fixtures",
                         "later-phase club key","too many clubs","fewer than two clubs","prefix_rounds","fixtures list",
                         "too many fixtures","round number","club key","club outside its group or twice in a round",
                         "postponed flag","date before the edition","played match: date or score","away score",
                         "unplayed match with score or past date","club twice on one day"};
                     const int n=s_ord_fail_at;
                     snprintf(d->missing,sizeof d->missing,"table_start_history: check %d (%s)",n,
                              n>0 && n<=17?why_[n]:n?"other group data":why_[0]);
                 }
         }}
        if(native) {
            int pp=0,tr=0;
            /* The native graph replaces the existing definition, never
             * adds a second league. Existing advanced movement policies
             * are not silently discarded (rejected at entry above). */
            if(d->missing[0] || !def_check(d) || d->country!=native->country || d->type!=0u ||
               d->nfirst!=native->clubs || !d->first_year || d->first_from_sources ||
               d->nsources || d->last_year || d->cycle_years>1u || d->ranked_groups ||
               d->annual_aggregate || d->alloc || d->access_n || d->regional_rank_n) {
                fprintf(stderr,"[ce-engine] NATIVE_DEFINITION_ENTRY_REJECTED id=%lu missing=[%s] "
                        "country=%u/%u type=%u nfirst=%u/%u year=%u fromsrc=%u sources=%u\n",
                        (unsigned long)d->id,d->missing,d->country,native->country,d->type,
                        (unsigned)d->nfirst,(unsigned)native->clubs,(unsigned)d->first_year,
                        (unsigned)d->first_from_sources,(unsigned)d->nsources);
                free(d);return -1;
            }
            d->origin=EXP_CE_ORIGIN_LEAGUE;d->comp_id=native->comp_id;
            d->division=native->division;d->divisions=native->divisions;
            d->clubs=native->clubs;d->promoted=native->promoted;d->relegated=native->relegated;
            d->pool_direct=native->pool_direct;d->pool_regions=native->pool_regions;
            d->pool_first_listed=native->pool_first_listed;
            /* Keep explicit pool_draw universe additions. */
            if(!d->pool_draw){d->pool_n=native->pool_n;memcpy(d->pool_clubs,native->pool_clubs,sizeof d->pool_clubs);}
            if(mjson_get_bool(c,vl,"$.promotion_playoff",&pp)>0)d->promotion_playoff=(uint8_t)(pp!=0);
            { int rs=0;if(mjson_get_bool(c,vl,"$.renew_same_clubs",&rs)>0)d->renew_same=(uint8_t)(rs!=0); }
            { int rr=0;if(mjson_get_bool(c,vl,"$.renew_by_ranks",&rr)>0)d->renew_by_ranks=(uint8_t)(rr!=0); }
            if(!parse_moves(c,vl,d) && !d->missing[0])snprintf(d->missing,sizeof d->missing,"promote/relegate: invalid rule");
            {   uint32_t q;
                d->nrefill=0u;
                for(q=0u;q<=40u;++q) {
                    char path[48];double id=0,places=0;
                    snprintf(path,sizeof path,"$.refill[%u].competition",(unsigned)q);
                    if(mjson_get_number(c,vl,path,&id)<=0)break;
                    snprintf(path,sizeof path,"$.refill[%u].places",(unsigned)q);
                    if(q==40u || id<1 || mjson_get_number(c,vl,path,&places)<=0 || places<1 || places>16) {
                        free(d);return -1;
                    }
                    d->refill_competition[q]=(uint32_t)id;d->refill_places[q]=(uint8_t)places;
                    {
                        uint32_t z;
                        d->refill_nfirst[q]=0u;
                        for(z=0u;z<6u;++z) {
                            char club[24];ExpandedClubKey k={0};
                            snprintf(path,sizeof path,"$.refill[%u].first[%u]",(unsigned)q,(unsigned)z);
                            if(!json_str(c,vl,path,club,sizeof club))break;
                            if(!parse_club(club,d->world,&k)){free(d);return -1;}
                            d->refill_first[q][z]=k.stable_club;d->refill_nfirst[q]=(uint8_t)(z+1u);
                        }
                    }
                    d->nrefill=(uint8_t)(q+1u);
                }
            }
            if(mjson_get_bool(c,vl,"$.title_regular",&tr)>0)d->title_regular=(uint8_t)(tr!=0);
            if(d->promotion_playoff && (!d->promoted || d->nphases<2u || !d->title_regular)) {
                free(d);return -1;
            }
            if(!def_check(d)){
                fprintf(stderr,"[ce-engine] NATIVE_DEFINITION_REJECTED id=%lu: %s\n",
                        (unsigned long)d->id,d->missing[0]?d->missing:"def_check");
                free(d);return -1;}
            d->rules_hash=def_hash(d);
            *(ExpCeDef *)native=*d;++added;
        } else if(ExpCe_AddDefinition(d))++added;
        free(d);
    }
    return off<0?-1:added;
}
int ExpCe_LoadJsonDefinitions(const char *json,int len,uint16_t world,const char *source_file)
{return load_json_definitions(json,len,world,source_file,0u);}

/* Movement sources are exact rank/tie selectors. The lower relegation
 * arrays are worst-first including the maximum imbalance compensation. */
/* The second tournament of a pyramid with two a year (Apertura/Clausura): the screens of the first
 * division open it once the first one is archived. 0 = the family has none. */
uint32_t ExpCe_PyramidAnnual(uint32_t family)
{
    uint32_t i;
    for(i=0u;i<s_npyramid;++i)if(s_pyramid[i].family==family)return s_pyramid[i].annual;
    return 0u;
}
static int pyramid_parse_picks(const char *j,int len,const char *path,const ExpCeDef *d,
    CePyramidPick *out,uint8_t *count)
{
    const char *a=NULL;int al=0,off=0,k,kl,v,vl,t;uint32_t n=0u;
    if(mjson_find(j,len,path,&a,&al)!=MJSON_TOK_ARRAY)return 0;
    while((off=mjson_next(a,al,off,&k,&kl,&v,&vl,&t))>0){
        char kind[20];uint32_t phase=0u,group=0u,rank=0u;uint8_t mode;
        if(t!=MJSON_TOK_OBJECT || n>=EXP_CE_MAX_ENTRANTS ||
           mjson_get_string(a+v,vl,"$.kind",kind,sizeof kind)<=0 ||
           !ranked_number(a+v,vl,"$.rank",1u,EXP_CE_MAX_ENTRANTS,&rank))return 0;
        if(!strcmp(kind,"FINAL"))mode=4u;
        else if(!strcmp(kind,"AVERAGE")){       /* rank-th worst multi-season average */
            if(!d->annual_average_years || d->nphases!=1u || d->phases[0].kind!=EXP_CE_PHASE_TABLE ||
               d->phases[0].groups!=1u)return 0;
            mode=6u;
        }else {
            if(!ranked_number(a+v,vl,"$.phase",0u,d->nphases-1u,&phase))return 0;
            if(!strcmp(kind,"TABLE")){
                if(d->phases[phase].kind!=EXP_CE_PHASE_TABLE ||
                   !ranked_number(a+v,vl,"$.group",1u,d->phases[phase].groups,&group))return 0;
                mode=1u;
            }else if(!strcmp(kind,"BOTTOM")){
                if(!d->phases[phase].bottom_with ||
                   !ranked_number(a+v,vl,"$.group",1u,d->phases[phase].groups,&group))return 0;
                mode=5u;
            }else if(d->phases[phase].kind!=EXP_CE_PHASE_KNOCKOUT)return 0;
            else if(!strcmp(kind,"WINNER"))mode=2u;
            else if(!strcmp(kind,"LOSER"))mode=3u;
            else return 0;
        }
        out[n++]=(CePyramidPick){mode,(uint8_t)phase,(uint8_t)group,(uint16_t)rank};
    }
    if(off<0)return 0;
    *count=(uint8_t)n;return 1;
}
static int area_load(const char *arr,int al,uint16_t world)
{
    int off=0,k,kl,v,vl,t;
    while((off=mjson_next(arr,al,off,&k,&kl,&v,&vl,&t))>0) {
        const char *row=arr+v,*o=NULL,*list=NULL;
        int ol=0,ll=0,ro=0,rk,rkl,rv,rvl,rt;
        uint32_t country,comp,i,j,x,pool[32]={0};
        ExpCeDef *d[2];
        CeArea *a;
        uint64_t h=UINT64_C(14695981039346656037);
        if(mjson_find(row,vl,"$.area_exchange",&o,&ol)==MJSON_TOK_INVALID)continue;
        if(t!=MJSON_TOK_OBJECT || !ranked_number(row,vl,"$.team_number",0,255,&country) ||
           !ranked_number(row,vl,"$.comp_id",0,255,&comp) || !ranked_number(row,vl,"$.division",0,0,&x))return -1;
        for(i=0u;i<2u;++i) {
            d[i]=def_find(ExpCe_LeagueCompetitionId((uint8_t)country,(uint8_t)comp,(uint8_t)i));
            if(!d[i] || !d[i]->native_graph || d[i]->world!=world || d[i]->divisions!=2u || d[i]->missing[0])return -1;
        }
        if(area_find(d[0]->id) || !ce_grow((void **)&s_area,&s_caparea,s_narea+1u,sizeof *s_area))return -1;
        a=&s_area[s_narea];memset(a,0,sizeof *a);a->family=d[0]->id;
        if(!ranked_number(o,ol,"$.playoff",1u,UINT32_MAX,&a->playoff) ||
           !ranked_number(o,ol,"$.areas",1u,EXP_CE_MAX_GROUPS/2u,&a->areas) ||
           d[1]->phases[0].groups!=2u*a->areas || d[1]->phases[0].pairing!=EXP_CE_PAIR_LISTED ||
           d[0]->phases[0].groups!=1u || mjson_find(o,ol,"$.clubs",&list,&ll)!=MJSON_TOK_ARRAY)return -1;
        while((ro=mjson_next(list,ll,ro,&rk,&rkl,&rv,&rvl,&rt))>0) {
            char key[24];ExpandedClubKey c={0};
            if(rt!=MJSON_TOK_OBJECT || a->n>=CE_AREA_CLUBS ||
               mjson_get_string(list+rv,rvl,"$.club",key,sizeof key)<=0 || !parse_club(key,world,&c) ||
               area_of(a,c.stable_club) || !ranked_number(list+rv,rvl,"$.area",1u,a->areas,&x))return -1;
            a->club[a->n]=c.stable_club;a->area[a->n++]=(uint8_t)x;
        }
        if(ro<0)return -1;
        /* every opening club has an area, the opening groups are the areas' own, the pool is even */
        for(i=0u;i<2u;++i)for(j=0u;j<d[i]->nfirst;++j) {
            const uint32_t ar=area_of(a,d[i]->first[j].club.stable_club);
            if(!ar)return -1;
            if(i && ((uint32_t)d[i]->first[j].group+1u)/2u!=ar)return -1;
        }
        for(j=0u;j<a->n;++j) {
            uint32_t in=0u,q;
            for(i=0u;i<2u;++i)for(q=0u;q<d[i]->nfirst;++q)in|=d[i]->first[q].club.stable_club==a->club[j];
            if(!in)++pool[a->area[j]];
        }
        for(i=1u;i<=a->areas;++i)if(pool[i]<2u || pool[i]!=pool[1])return -1;
        h=regional_hash_value(h,a->playoff);h=regional_hash_value(h,a->areas);
        for(j=0u;j<a->n;++j){h=regional_hash_value(h,a->club[j]);h=regional_hash_value(h,a->area[j]);}
        ++s_narea;
        for(i=0u;i<2u;++i){d[i]->regional_exchange_hash=h;d[i]->rules_hash=def_hash(d[i]);}
    }
    return off<0?-1:0;
}
static int pyramid_load(const char *arr,int al,uint16_t world)
{
    int off=0,k,kl,v,vl,t;
    uint32_t cap=0u;
    if(s_npyramid)return -1;
    while((off=mjson_next(arr,al,off,&k,&kl,&v,&vl,&t))>0){
        const char *row=arr+v,*o=NULL,*a=NULL,*x=NULL;int ol=0,rl=0,ro=0,rk,rkl,rv,rvl,rt,xl=0;
        uint32_t country,comp,division,n,i,j,sum=0u,rcap=0u,scap=0u;
        CePyramid *cfg;ExpCeDef *div[4];
        if(mjson_find(row,vl,"$.pyramid_exchange",&o,&ol)==MJSON_TOK_INVALID)continue;
        if(t!=MJSON_TOK_OBJECT || !ranked_number(row,vl,"$.team_number",0,255,&country) ||
           !ranked_number(row,vl,"$.comp_id",0,255,&comp) ||
           !ranked_number(row,vl,"$.division",0,0,&division))goto fail;
        for(i=0u;i<4u;++i){div[i]=def_find(ExpCe_LeagueCompetitionId((uint8_t)country,(uint8_t)comp,(uint8_t)i));
            if(!div[i] || !div[i]->native_graph || div[i]->world!=world || div[i]->divisions!=4u || div[i]->missing[0])goto fail;
            sum+=div[i]->clubs;
        }
        if(pyramid_find(div[0]->id) || !ce_grow((void **)&s_pyramid,&cap,s_npyramid+1u,sizeof *s_pyramid))goto fail;
        cfg=&s_pyramid[s_npyramid++];memset(cfg,0,sizeof *cfg);cfg->family=div[0]->id;
        if(!ranked_array(o,ol,"$.pool_sizes",cfg->pools,2u,128u,&n) || n!=2u || !cfg->pools[0] || !cfg->pools[1] ||
           !ranked_array(o,ol,"$.pool_direct",cfg->direct,2u,128u,&n) || n!=2u ||
           cfg->direct[0]>cfg->pools[0] || cfg->direct[1]>cfg->pools[1] ||
           mjson_find(o,ol,"$.tiers",&a,&rl)!=MJSON_TOK_ARRAY)goto fail;
        if(mjson_find(o,ol,"$.annual_competition",&x,&xl)!=MJSON_TOK_INVALID &&
           !ranked_number(o,ol,"$.annual_competition",1u,UINT32_MAX,&cfg->annual))goto fail;
        if(mjson_find(o,ol,"$.deciders",&x,&xl)!=MJSON_TOK_INVALID){
            if(!ranked_number(o,ol,"$.deciders.two",1u,UINT32_MAX,&cfg->decider_two))goto fail;
            if(mjson_find(o,ol,"$.deciders.policy",&x,&xl)!=MJSON_TOK_INVALID){
                char policy[48];
                if(mjson_get_string(o,ol,"$.deciders.policy",policy,sizeof policy)<=0 ||
                   strcmp(policy,"TABLE_THEN_TWO_NEUTRAL_ELSE_LOT") || cfg->annual ||
                   mjson_find(o,ol,"$.deciders.more",&x,&xl)!=MJSON_TOK_INVALID ||
                   mjson_find(o,ol,"$.deciders.again",&x,&xl)!=MJSON_TOK_INVALID)goto fail;
                cfg->table_boundary=1u;
            }else if(!ranked_number(o,ol,"$.deciders.more",1u,UINT32_MAX,&cfg->decider_more) ||
                     !ranked_number(o,ol,"$.deciders.again",1u,UINT32_MAX,&cfg->decider_again))goto fail;
            /* JSON competitions load after the native rows: checked when used */
            {int order=0;     /* level places are separated by the table criteria first (art. 10/11 style) */
             if(mjson_get_bool(o,ol,"$.deciders.table_criteria",&order)>0 && order)cfg->table_order=1u;}
        }
        i=0u;
        while((ro=mjson_next(a,rl,ro,&rk,&rkl,&rv,&rvl,&rt))>0){
            int keep=0;
            if(rt!=MJSON_TOK_OBJECT || i>=4u || !pyramid_parse_picks(a+rv,rvl,"$.up",div[i],cfg->up[i],&cfg->nu[i]) ||
               !pyramid_parse_picks(a+rv,rvl,"$.down",div[i],cfg->down[i],&cfg->nd[i]))goto fail;
            if(mjson_get_bool(a+rv,rvl,"$.keep_group_slots",&keep)>0 && keep)cfg->keep_groups[i]=1u;
            {int draw=0;       /* the second regional division is redrawn from its region every season */
             if(mjson_get_bool(a+rv,rvl,"$.annual_draw",&draw)>0 && draw){if(i!=3u)goto fail;cfg->annual_draw=1u;}}
            {int fixed=0;      /* always the same number goes down; the regional reserve promotes what is missing */
             if(mjson_get_bool(a+rv,rvl,"$.fixed_relegations",&fixed)>0 && fixed){
                 if(i<2u)goto fail;
                 cfg->fixed_rel|=(uint8_t)(1u<<(i-2u));}}
            if(div[i]->phases[0].groups>1u && div[i]->phases[0].pairing==EXP_CE_PAIR_LISTED && !cfg->keep_groups[i])goto fail;
            if(cfg->keep_groups[i] && (div[i]->phases[0].pairing!=EXP_CE_PAIR_LISTED || div[i]->phases[0].groups<2u))goto fail;
            if(cfg->nu[i]+cfg->nd[i]>div[i]->clubs)goto fail;
            {uint32_t q;       /* averages only relegate, need the past seasons and a decider */
             for(q=0u;q<cfg->nu[i];++q)if(cfg->up[i][q].kind==6u)goto fail;
             for(q=0u;q<cfg->nd[i];++q)if(cfg->down[i][q].kind==6u && (!i || !cfg->decider_two || cfg->table_boundary))goto fail;}
            if(cfg->table_boundary){
                uint32_t side,q;
                for(side=0u;side<2u;++side){
                    const CePyramidPick *p=side?cfg->down[i]:cfg->up[i];
                    const uint32_t count=side?cfg->nd[i]:cfg->nu[i];
                    /* The opt-in route supports one complete table per side and
                     * consecutive decisive ranks, not mixed partial selections. */
                    for(q=0u;q<count;++q){
                        const ExpCePhaseDef *ph;
                        if(p[q].kind!=1u)goto fail;
                        ph=&div[i]->phases[p[q].phase];
                        if(p[q].phase!=p[0].phase || p[q].group!=1u || ph->groups!=1u ||
                           !ph->table.ntb || ph->table.tiebreak[ph->table.ntb-1u]!=EXP_CE_TB_LOT ||
                           p[q].rank!=(side?div[i]->clubs-q:q+1u))goto fail;
                    }
                }
            }
            ++i;
        }
        if(ro<0 || i!=4u || cfg->nu[0] || !cfg->nu[1] || !cfg->nu[2] || !cfg->nu[3] ||
           cfg->nd[1]!=(uint32_t)cfg->nu[2]+cfg->nu[3] ||
           (cfg->annual?(cfg->nd[0]!=0u || cfg->nu[1]!=2u):cfg->nd[0]!=cfg->nu[1]))goto fail;
        for(i=0u;i<2u;++i){
            if(cfg->fixed_rel&(1u<<i)){
                if(!cfg->nd[i+2u] || cfg->pools[i]<(uint32_t)cfg->nd[i+2u]+cfg->nu[i+2u])goto fail;
            }else if(cfg->nd[i+2u]!=cfg->direct[i]+cfg->nd[1]-cfg->nu[i+2u])goto fail;
        }
        if(cfg->annual)cfg->nd[0]=2u;
        if(mjson_find(o,ol,"$.berth",&x,&xl)!=MJSON_TOK_INVALID){
            uint32_t yr,every,q[4];
            const char *sa=NULL;int sl=0,so=0,sk,skl,sv,svl,st;
            if(!ranked_number(o,ol,"$.berth.competition",1u,UINT32_MAX,&cfg->berth_cup) ||
               !ranked_number(o,ol,"$.berth.playoff",1u,UINT32_MAX,&cfg->berth_playoff) ||
               !ranked_number(o,ol,"$.berth.source_year",1u,65535u,&yr) ||
               !ranked_number(o,ol,"$.berth.every",1u,8u,&every) ||
               !ranked_number(o,ol,"$.berth.picks[0][0]",2u,3u,&q[0]) ||
               !ranked_number(o,ol,"$.berth.picks[0][1]",0u,7u,&q[1]) ||
               !ranked_number(o,ol,"$.berth.picks[1][0]",2u,3u,&q[2]) ||
               !ranked_number(o,ol,"$.berth.picks[1][1]",0u,7u,&q[3]) ||
               q[1]>=cfg->nu[q[0]] || q[3]>=cfg->nu[q[2]] ||
               mjson_find(o,ol,"$.berth.selections",&sa,&sl)!=MJSON_TOK_ARRAY)goto fail;
            cfg->berth_year=(uint16_t)yr;cfg->berth_every=(uint16_t)every;
            cfg->berth_pick[0][0]=(uint8_t)q[0];cfg->berth_pick[0][1]=(uint8_t)q[1];
            cfg->berth_pick[1][0]=(uint8_t)q[2];cfg->berth_pick[1][1]=(uint8_t)q[3];
            while((so=mjson_next(sa,sl,so,&sk,&skl,&sv,&svl,&st))>0){
                char key[24];ExpandedClubKey c={0};
                if(cfg->nselect>=64u || st!=MJSON_TOK_STRING || svl-2>=(int)sizeof key)goto fail;
                memcpy(key,sa+sv+1,(size_t)(svl-2));key[svl-2]=0;
                if(!parse_club(key,world,&c))goto fail;
                cfg->select[cfg->nselect++]=c.stable_club;
            }
            if(!cfg->nselect)goto fail;
        }
        if(mjson_find(o,ol,"$.routing",&a,&rl)!=MJSON_TOK_ARRAY)goto fail;
        ro=0;
        while((ro=mjson_next(a,rl,ro,&rk,&rkl,&rv,&rvl,&rt))>0){
            char key[24],canonical[24];ExpandedClubKey c={0};uint32_t home,previous;
            if(rt!=MJSON_TOK_OBJECT || cfg->nroutes>=sum+cfg->pools[0]+cfg->pools[1] ||
               mjson_get_string(a+rv,rvl,"$.club",key,sizeof key)<=0 || !parse_club(key,world,&c) ||
               (c.stable_club>>16)!=country || pyramid_home(cfg,c.stable_club,&previous) ||
               !ranked_number(a+rv,rvl,"$.home",0u,1u,&home) ||
               !ce_grow((void **)&cfg->routes,&rcap,cfg->nroutes+1u,sizeof *cfg->routes))goto fail;
            snprintf(canonical,sizeof canonical,"%u:%u",(unsigned)(c.stable_club>>16),(unsigned)(c.stable_club&0xffffu));
            if(strcmp(canonical,key))goto fail;
            cfg->routes[cfg->nroutes++]=(CePyramidRoute){c.stable_club,(uint8_t)home};
        }
        if(ro<0 || cfg->nroutes!=sum+cfg->pools[0]+cfg->pools[1])goto fail;
        {uint32_t active[4u*EXP_CE_MAX_ENTRANTS],na=0u,free_clubs[256];
        for(i=0u;i<4u;++i)for(j=0u;j<div[i]->nfirst;++j)active[na++]=div[i]->first[j].club.stable_club;
        if(na!=sum)goto fail;
        uint32_t *universe=malloc((size_t)cfg->nroutes*sizeof *universe);if(!universe)goto fail;
        for(i=0u;i<cfg->nroutes;++i)universe[i]=cfg->routes[i].club;
        int ok=ExpCePool_RecoverFixedN(universe,cfg->nroutes,active,na,cfg->pools,2u,pyramid_home,cfg,free_clubs,256u);
        free(universe);if(ok!=EXP_CE_POOL_READY)goto fail;}
        if(cfg->annual){
            if(mjson_find(o,ol,"$.annual_seed",&a,&rl)!=MJSON_TOK_ARRAY)goto fail;
            ro=0;
            while((ro=mjson_next(a,rl,ro,&rk,&rkl,&rv,&rvl,&rt))>0){
                char key[24];ExpandedClubKey c={0};uint32_t year,pts,played,home;
                if(rt!=MJSON_TOK_OBJECT || mjson_get_string(a+rv,rvl,"$.club",key,sizeof key)<=0 ||
                   !parse_club(key,world,&c) || !pyramid_home(cfg,c.stable_club,&home) ||
                   !ranked_number(a+rv,rvl,"$.year",1u,div[0]->first_year-1u,&year) ||
                   !ranked_number(a+rv,rvl,"$.points",0u,UINT32_MAX,&pts) ||
                   !ranked_number(a+rv,rvl,"$.played",0u,UINT32_MAX,&played) || (!played && pts))goto fail;
                for(i=0u;i<cfg->nseed;++i)if(cfg->seed[i].year==year && cfg->seed[i].total.club==c.stable_club)goto fail;
                if(!ce_grow((void **)&cfg->seed,&scap,cfg->nseed+1u,sizeof *cfg->seed))goto fail;
                cfg->seed[cfg->nseed++]=(ExpCeAnnualSeedRow){.year=(uint16_t)year,.total={c.stable_club,pts,played}};
            }
            if(ro<0)goto fail;
        }
        cfg->hash=regional_hash_value(UINT64_C(14695981039346656037),cfg->annual);
        for(i=0u;i<2u;++i){cfg->hash=regional_hash_value(cfg->hash,cfg->pools[i]);cfg->hash=regional_hash_value(cfg->hash,cfg->direct[i]);}
        for(i=0u;i<4u;++i){
            cfg->hash=regional_hash_value(cfg->hash,cfg->keep_groups[i]);
            cfg->hash=regional_hash_value(cfg->hash,cfg->nu[i]);cfg->hash=regional_hash_value(cfg->hash,cfg->nd[i]);
            for(j=0u;j<cfg->nu[i]+cfg->nd[i];++j){
                const CePyramidPick *s=j<cfg->nu[i]?&cfg->up[i][j]:&cfg->down[i][j-cfg->nu[i]];
                cfg->hash=regional_hash_value(cfg->hash,((uint32_t)s->kind<<16)|((uint32_t)s->phase<<8)|s->group);
                cfg->hash=regional_hash_value(cfg->hash,s->rank);
            }
        }
        if(cfg->fixed_rel)cfg->hash=regional_hash_value(cfg->hash,0xF1000u|cfg->fixed_rel);
        if(cfg->table_order)cfg->hash=regional_hash_value(cfg->hash,UINT64_C(0x0DE7));
        if(cfg->annual_draw)cfg->hash=regional_hash_value(cfg->hash,UINT64_C(0xD7A1));
        if(cfg->berth_cup){
            cfg->hash=regional_hash_value(cfg->hash,cfg->berth_cup);cfg->hash=regional_hash_value(cfg->hash,cfg->berth_playoff);
            cfg->hash=regional_hash_value(cfg->hash,((uint32_t)cfg->berth_year<<16)|cfg->berth_every);
            for(i=0u;i<cfg->nselect;++i)cfg->hash=regional_hash_value(cfg->hash,cfg->select[i]);
        }
        for(i=0u;i<cfg->nroutes;++i){cfg->hash=regional_hash_value(cfg->hash,cfg->routes[i].club);cfg->hash=regional_hash_value(cfg->hash,cfg->routes[i].home);}
        for(i=0u;i<cfg->nseed;++i){
            cfg->hash=regional_hash_value(cfg->hash,cfg->seed[i].year);cfg->hash=regional_hash_value(cfg->hash,cfg->seed[i].total.club);
            cfg->hash=regional_hash_value(cfg->hash,cfg->seed[i].total.points);cfg->hash=regional_hash_value(cfg->hash,cfg->seed[i].total.played);
        }
        if(cfg->decider_two){cfg->hash=regional_hash_value(cfg->hash,cfg->decider_two);cfg->hash=regional_hash_value(cfg->hash,cfg->decider_more);cfg->hash=regional_hash_value(cfg->hash,cfg->decider_again);}
        if(cfg->table_boundary)cfg->hash=regional_hash_value(cfg->hash,cfg->table_boundary);
        if(!cfg->hash)cfg->hash=1u;
        for(i=0u;i<4u;++i){div[i]->regional_exchange_hash=cfg->hash;div[i]->rules_hash=def_hash(div[i]);}
    }
    if(off<0)goto fail;
    return (int)s_npyramid;
fail:
    pyramid_reset();return -1;
}
/* row.semester_exchange: {"annual":[idA,idB],"grand_final":id,"playoff":id,
 * "seed":[[{"club","year","points","played"}...],[...]]} */
static int semester_load(const char *arr,int al,uint16_t world)
{
    int off=0,k,kl,v,vl,t;
    while((off=mjson_next(arr,al,off,&k,&kl,&v,&vl,&t))>0){
        const char *row=arr+v,*o=NULL,*a=NULL;
        int ol=0,l=0;
        uint32_t country,comp,division,i,hash_ids[4];
        CeSemester *s;
        ExpCeDef *div[2];
        uint64_t hash;
        if(mjson_find(row,vl,"$.semester_exchange",&o,&ol)==MJSON_TOK_INVALID)continue;
        if(t!=MJSON_TOK_OBJECT || !ranked_number(row,vl,"$.team_number",0,255,&country) ||
           !ranked_number(row,vl,"$.comp_id",0,255,&comp) ||
           !ranked_number(row,vl,"$.division",0,0,&division) || s_nsemester>=EXP_CE_MAX_SEMESTER)return -1;
        for(i=0u;i<2u;++i){div[i]=def_find(ExpCe_LeagueCompetitionId((uint8_t)country,(uint8_t)comp,(uint8_t)i));
            if(!div[i] || !div[i]->native_graph || div[i]->world!=world || div[i]->divisions!=2u ||
               !div[i]->renew_by_ranks || div[i]->missing[0])return -1;}
        s=&s_semester[s_nsemester++];memset(s,0,sizeof *s);s->family=div[0]->id;
        if(!ranked_number(o,ol,"$.annual[0]",1u,UINT32_MAX,&s->annual[0]) ||
           !ranked_number(o,ol,"$.annual[1]",1u,UINT32_MAX,&s->annual[1]) ||
           !ranked_number(o,ol,"$.grand_final",1u,UINT32_MAX,&s->grand) ||
           !ranked_number(o,ol,"$.playoff",1u,UINT32_MAX,&s->playoff))return -1;
        hash_ids[0]=s->annual[0];hash_ids[1]=s->annual[1];hash_ids[2]=s->grand;hash_ids[3]=s->playoff;
        hash=UINT64_C(14695981039346656037);
        for(i=0u;i<4u;++i)hash=regional_hash_value(hash,hash_ids[i]);
        for(i=0u;i<2u;++i){
            char path[16];
            int ro=0,rk,rkl,rv,rvl,rt;
            uint32_t cap=0u;
            snprintf(path,sizeof path,"$.seed[%u]",(unsigned)i);
            if(mjson_find(o,ol,path,&a,&l)!=MJSON_TOK_ARRAY)return -1;
            while((ro=mjson_next(a,l,ro,&rk,&rkl,&rv,&rvl,&rt))>0){
                char key[24];ExpandedClubKey c={0};uint32_t year,pts,played;
                if(rt!=MJSON_TOK_OBJECT || mjson_get_string(a+rv,rvl,"$.club",key,sizeof key)<=0 ||
                   !parse_club(key,world,&c) ||
                   !ranked_number(a+rv,rvl,"$.year",1u,div[i]->first_year-1u,&year) ||
                   !ranked_number(a+rv,rvl,"$.points",0u,UINT32_MAX,&pts) ||
                   !ranked_number(a+rv,rvl,"$.played",0u,UINT32_MAX,&played) || (!played && pts) ||
                   !ce_grow((void **)&s->seed[i],&cap,s->nseed[i]+1u,sizeof *s->seed[i]))return -1;
                s->seed[i][s->nseed[i]++]=(ExpCeAnnualSeedRow){.year=(uint16_t)year,.total={c.stable_club,pts,played}};
                hash=regional_hash_value(hash,year);hash=regional_hash_value(hash,c.stable_club);
                hash=regional_hash_value(hash,pts);hash=regional_hash_value(hash,played);
            }
            if(ro<0)return -1;
        }
        if(!hash)hash=1u;
        for(i=0u;i<2u;++i){div[i]->regional_exchange_hash=hash;div[i]->rules_hash=def_hash(div[i]);}
    }
    return off<0?-1:0;
}
/* row.average_seed: {"competition":<annual definition id>,"seed":[{"club":"71:1","year":2025,"points":N,"played":N}...]}
 * previous-season totals (before the first season of the game) for the multi-year average. */
static int avgseed_load(const char *arr,int al,uint16_t world)
{
    int off=0,k,kl,v,vl,t;
    while((off=mjson_next(arr,al,off,&k,&kl,&v,&vl,&t))>0) {
        const char *row=arr+v,*o=NULL,*a=NULL;
        int ol=0,l=0,ro=0,rk,rkl,rv,rvl,rt;
        uint32_t def=0u,cap=0u;
        CeAvgSeed *s;
        if(mjson_find(row,vl,"$.average_seed",&o,&ol)==MJSON_TOK_INVALID)continue;
        if(t!=MJSON_TOK_OBJECT || !ranked_number(o,ol,"$.competition",1u,UINT32_MAX,&def) ||
           mjson_find(o,ol,"$.seed",&a,&l)!=MJSON_TOK_ARRAY || avgseed_find(def) ||
           !ce_grow((void **)&s_avgseed,&s_cavgseed,s_navgseed+1u,sizeof *s_avgseed))return -1;
        s=&s_avgseed[s_navgseed++];memset(s,0,sizeof *s);s->def=def;
        while((ro=mjson_next(a,l,ro,&rk,&rkl,&rv,&rvl,&rt))>0) {
            char key[24];ExpandedClubKey c={0};uint32_t year,pts,played;
            if(rt!=MJSON_TOK_OBJECT || mjson_get_string(a+rv,rvl,"$.club",key,sizeof key)<=0 || !parse_club(key,world,&c) ||
               !ranked_number(a+rv,rvl,"$.year",1u,65535u,&year) ||
               !ranked_number(a+rv,rvl,"$.points",0u,UINT32_MAX,&pts) ||
               !ranked_number(a+rv,rvl,"$.played",0u,UINT32_MAX,&played) ||
               !ce_grow((void **)&s->rows,&cap,s->n+1u,sizeof *s->rows))return -1;
            s->rows[s->n]=(ExpCeAnnualSeedRow){.year=(uint16_t)year,.total={c.stable_club,pts,played}};
            {double gf=0,ga=0;   /* optional "goals_for"/"goals_against": both or none */
             const int hf=mjson_get_number(a+rv,rvl,"$.goals_for",&gf)>0,hg=mjson_get_number(a+rv,rvl,"$.goals_against",&ga)>0;
             if(hf!=hg || (hf && (gf<0 || ga<0 || gf>4294967295.0 || ga>4294967295.0)))return -1;
             if(hf){s->rows[s->n].goals_for=(uint32_t)gf;s->rows[s->n].goals_against=(uint32_t)ga;s->rows[s->n].has_goals=1u;}}
            ++s->n;
        }
        if(ro<0)return -1;
    }
    return off<0?-1:0;
}
/* Native league definitions embedded in the same row that declares
 * deferred_first_edition. Catalog does not generate a competing calendar.
 * The builder aborts START/CONTINUE on any invalid row or partial family. */
int ExpCe_LoadNativeGraphs(const char *json,int len,uint16_t world)
{
    const char *arr=NULL;
    int al=0,off=0,k,kl,v,vl,t,added=0;
    double schema=0;
    uint32_t i,j;
    if(world!=WORLD_2627 || !json || mjson_get_number(json,len,"$.schema",&schema)<=0 ||
       schema!=1 || mjson_find(json,len,"$.leagues",&arr,&al)!=MJSON_TOK_ARRAY)return -1;
    while((off=mjson_next(arr,al,off,&k,&kl,&v,&vl,&t))>0) {
        const char *row=arr+v,*g=NULL;
        int gl=0,df=0,n;
        uint32_t country,comp,division,id;
        char *wrap;
        const int tok=mjson_find(row,vl,"$.native_ce_definition",&g,&gl);
        if(tok==MJSON_TOK_INVALID)continue;
        if(t!=MJSON_TOK_OBJECT || tok!=MJSON_TOK_OBJECT || gl<=0 ||
           mjson_get_bool(row,vl,"$.deferred_first_edition",&df)<=0 || !df ||
           !ranked_number(row,vl,"$.team_number",0,255,&country) ||
           !ranked_number(row,vl,"$.comp_id",0,255,&comp) ||
           !ranked_number(row,vl,"$.division",0,15,&division) ||
           (size_t)gl>SIZE_MAX-64u)return -1;
        id=ExpCe_LeagueCompetitionId((uint8_t)country,(uint8_t)comp,(uint8_t)division);
        {   const char *it=NULL;int il=0;
            const int has_it=mjson_find(row,vl,"$.interim",&it,&il)==MJSON_TOK_OBJECT;
            if(has_it && (gl<2 || g[gl-1]!='}' || il<=0))return -1;
            wrap=(char *)malloc((size_t)gl+(has_it?(size_t)il:0u)+96u);if(!wrap)return -1;
            if(has_it)
                n=snprintf(wrap,(size_t)gl+(size_t)il+96u,"{\"schema\":1,\"competitions\":[%.*s,\"interim\":%.*s}]}",gl-1,g,il,it);
            else
                n=snprintf(wrap,(size_t)gl+96u,"{\"schema\":1,\"competitions\":[%.*s]}",gl,g);
            if(n<=0 || (size_t)n>=(size_t)gl+(has_it?(size_t)il:0u)+96u){free(wrap);return -1;}
        }
        n=load_json_definitions(wrap,n,world,"league_calendar.json",id);
        fprintf(stderr,"[ce-engine] NATIVE_GRAPH_ROW country=%u comp=%u division=%u id=%lu parsed=%d\n",
                (unsigned)country,(unsigned)comp,(unsigned)division,(unsigned long)id,n);
        free(wrap);if(n!=1)return -1;
        ++added;
    }
    if(off<0)return -1;
    for(i=0u;i<s_ce.ndefs;++i) {
        const ExpCeDef *a=&s_ce.defs[i];
        if(!a->native_graph)continue;
        for(j=0u;j<a->divisions;++j) {
            const ExpCeDef *b=def_find(ExpCe_LeagueCompetitionId(a->country,a->comp_id,(uint8_t)j));
            if(!b || !b->native_graph || b->first_year!=a->first_year || b->divisions!=a->divisions) {
                fprintf(stderr,"[ce-engine] NATIVE_GRAPH_INCOMPLETE family=%lu division=%u (%s)\n",
                        (unsigned long)a->id,(unsigned)j,!b?"missing":!b->native_graph?"not-native":
                        b->first_year!=a->first_year?"year":"divisions");
                return -1;
            }
        }
    }
    if(pyramid_load(arr,al,world)<0 || area_load(arr,al,world)<0 || semester_load(arr,al,world)<0 ||
       avgseed_load(arr,al,world)<0)return -1;
    return added;
}

/* A family postseason is stored in the SAME league_calendar row transaction
 * as the parallel winner link and regional routes. Reuse the CE JSON parser,
 * no new registry, file writer, or fixture generator. */
#define PS_FAIL(why) do{fprintf(stderr,"[ce-engine] POSTSEASON_REJECTED world=%u id=%lu why=%s" "\n",(unsigned)world,(unsigned long)id,(why));return -1;}while(0)
int ExpCe_LoadLeaguePostseasons(const char *json,int len,uint16_t world)
{
    const char *arr=NULL;int al=0,off=0,ko,kl,vo,vl,vt,added=0;
    double schema=0;
    if(!json || mjson_get_number(json,len,"$.schema",&schema)<=0 || schema!=1 ||
       mjson_find(json,len,"$.leagues",&arr,&al)!=MJSON_TOK_ARRAY)return -1;
    while((off=mjson_next(arr,al,off,&ko,&kl,&vo,&vl,&vt))>0){
        const char *row=arr+vo,*o=NULL;int ol=0;
        uint32_t country,comp,division,id,i;char *wrapper;int n,parsed;
        const ExpCeDef *base,*post;
        int tok=mjson_find(row,vl,"$.ranked_playoff_definition",&o,&ol);
        if(tok==MJSON_TOK_INVALID)continue;
        id=0u;
        if(vt!=MJSON_TOK_OBJECT || tok!=MJSON_TOK_OBJECT ||
           !ranked_number(row,vl,"$.team_number",0,255,&country) ||
           !ranked_number(row,vl,"$.comp_id",0,255,&comp) ||
           !ranked_number(row,vl,"$.division",0,0,&division) ||
           !ranked_number(o,ol,"$.id",1,UINT32_MAX,&id))PS_FAIL("row needs team_number, comp_id, division 0 and a definition id");
        if(id!=ExpCe_LeagueCompetitionId((uint8_t)country,(uint8_t)comp,0u)+1u)PS_FAIL("id must be the league id + 1");
        if(def_find(id))PS_FAIL("id already defined");
        base=def_find(id-1u);
        if(!base || base->world!=world || base->country!=country || base->comp_id!=comp)PS_FAIL("league definition not found");
        if(ol<1 || ol>INT32_MAX-40)PS_FAIL("definition size");
        wrapper=(char *)malloc((size_t)ol+40u);
        if(!wrapper)PS_FAIL("out of memory");
        n=snprintf(wrapper,(size_t)ol+40u,"{\"schema\":1,\"competitions\":[%.*s]}",ol,o);
        if(n<0 || n>=ol+40){free(wrapper);PS_FAIL("definition wrapper");}
        parsed=ExpCe_LoadJsonDefinitions(wrapper,n,world,"league_calendar.json");
        free(wrapper);
        post=def_find(id);base=def_find(id-1u); /* parser can grow definitions */
        if(parsed!=1 || !post || !base)PS_FAIL("definition not loaded (JSON or rule validation: see the previous lines)");
        if(post->missing[0]) {   /* the engine already knows exactly why; say it */
            char why[160];
            snprintf(why,sizeof why,"definition incomplete: %.120s",post->missing);
            PS_FAIL(why);
        }
        if(!post->ranked_groups)PS_FAIL("ranked_playoff block missing or invalid");
        if(post->country!=country || post->world!=world)PS_FAIL("country/world mismatch");
        {   /* The promotion source must be the exact same group set. */
            const ExpCeDef *upper=NULL;uint32_t q,j;
            for(i=0u;i<base->divisions;++i){
                const ExpCeDef *dd=def_find(ExpCe_LeagueCompetitionId((uint8_t)country,(uint8_t)comp,(uint8_t)i));
                if(dd && dd->par_extra_competition==id){if(upper)PS_FAIL("two divisions promote from this playoff");upper=dd;}
            }
            if(!upper)PS_FAIL("no division has parallel_level.extra_winner_competition = this id (the promotion link)");
            if(upper->par_extra!=1u || upper->par_n!=post->ranked_groups)PS_FAIL("promoting division: extra_promoted must be 1 and its groups the playoff groups");
            for(q=0u;q<upper->par_n;++q){
                uint32_t source=ExpCe_LeagueCompetitionId((uint8_t)country,(uint8_t)comp,upper->par_groups[q]);
                for(j=0u;j<post->ranked_groups && post->ranked_leagues[j]!=source;++j){}
                if(j==post->ranked_groups)PS_FAIL("a promoting group is not among the playoff leagues");
            }
        }
        ++added;
    }
    return off<0?-1:added;
}
/* Cross-file dependency verification after ALL definitions have been loaded.
 * A missing wildcard is a data error, not permission to invent a qualifier. */
int ExpCe_ValidatePostseasonLinks(uint16_t world)
{
    uint32_t i,j;
    for(i=0u;i<s_npyramid;++i)if(s_pyramid[i].table_boundary){
        const ExpCeDef *d=def_find(s_pyramid[i].decider_two);
        if(!d || d->world!=world || !d->on_demand || d->missing[0] ||
           d->nphases!=1u || d->phases[0].kind!=EXP_CE_PHASE_KNOCKOUT ||
           !d->phases[0].neutral || d->phases[0].match.legs!=1u ||
           !d->phases[0].match.needs_winner)return 0;
    }
    for(i=0u;i<s_npyramid;++i)if(s_pyramid[i].annual){
        const ExpCeDef *d=def_find(s_pyramid[i].annual);
        if(!d || d->world!=world || !d->annual_average_years || !d->annual_aggregate ||
           d->sources[0].competition!=s_pyramid[i].family)return 0;
    }
    for(i=0u;i<s_nsemester;++i){
        const CeSemester *s=&s_semester[i];
        const ExpCeDef *g=def_find(s->grand),*p=def_find(s->playoff),*lg=def_find(s->family);
        if(!lg || lg->world!=world)continue;
        if(!g || !g->on_demand || g->missing[0] || !p || !p->on_demand || p->missing[0])return 0;
        for(j=0u;j<2u;++j){
            const ExpCeDef *d=def_find(s->annual[j]);
            if(!d || !d->annual_average_years || !d->annual_aggregate ||
               d->sources[0].competition!=ExpCe_LeagueCompetitionId(lg->country,lg->comp_id,(uint8_t)j))return 0;
        }
    }
    for(i=0u;i<s_ce.ndefs;++i){
        const ExpCeDef *d=&s_ce.defs[i],*other;
        if(d->world!=world)continue;
        if(d->annual_aggregate && (d->missing[0] || !annual_link_valid(d,def_find(d->sources[0].competition))))return 0;
        for(j=0u;j<d->nsources;++j) {
            other=def_find(d->sources[j].competition);
            if(d->sources[j].source==EXP_CE_SRC_INTERIM_RANK && other && other->annual_aggregate &&
               !d->sources[j].season_back_p1)return 0;
        }
        if(d->par_extra_competition){
            other=def_find(d->par_extra_competition);
            if(!other || other->missing[0] || other->world!=world || other->country!=d->country ||
               other->origin!=EXP_CE_ORIGIN_JSON)return 0;
        }
        if(d->regional_rank_n){
            if(d->missing[0] || !regional_rank_valid(d))return 0;
            for(j=0;j<d->regional_rank_n;++j){
                other=def_find(d->regional_rank_leagues[j]);
                if(!other || other->missing[0] || other->origin!=EXP_CE_ORIGIN_LEAGUE ||
                   other->world!=world || other->country!=d->country ||
                   !other->nphases || other->phases[0].kind!=EXP_CE_PHASE_TABLE ||
                   other->phases[0].groups!=1u || other->phases[0].extras.rounds ||
                   other->clubs<(uint32_t)d->regional_rank_each+(d->regional_rank_extra!=0u))return 0;
            }
        }
        if(!d->ranked_groups)continue;
        if(d->missing[0]){fprintf(stderr,"[ce-engine] POSTSEASON_LINK_REJECTED id=%lu why=%.100s\n",(unsigned long)d->id,d->missing);return 0;}
        if(d->ranked_wildcard){
            other=def_find(d->ranked_wildcard);
            if(!other || other->missing[0] || other->world!=world || other->country!=d->country ||
               other->origin!=EXP_CE_ORIGIN_JSON || other->type==0u || !other->nphases ||
               other->phases[other->nphases-1u].kind!=EXP_CE_PHASE_KNOCKOUT)return 0;
        }
        for(j=0u;j<d->ranked_groups;++j){
            other=def_find(d->ranked_leagues[j]);
            if(!other || other->missing[0] || other->origin!=EXP_CE_ORIGIN_LEAGUE ||
               other->world!=world || other->country!=d->country || other->clubs<=d->ranked_last)return 0;
        }
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Binary snapshot of the definition state (world 2627)               */
/* ------------------------------------------------------------------ */
static int snap_put_opt(ExpCeSnapBuf *b,const void *p,uint32_t bytes)
{
    if(!ExpCeSnap_PutU32(b,bytes))return 0;
    return bytes?ExpCeSnap_Put(b,p,(size_t)bytes):1;
}
static int snap_get_opt(ExpCeSnapRd *r,void **out,uint32_t cap)
{
    uint32_t n=0u;
    void *p=NULL;
    *out=NULL;
    if(!ExpCeSnap_GetU32(r,&n) || n>cap)return 0;
    if(n) {
        p=malloc((size_t)n);
        if(!p)return 0;
        if(!ExpCeSnap_Get(r,p,(size_t)n)){free(p);return 0;}
    }
    *out=p;
    return 1;
}
static void joint_free_arr(CeJoint *a,uint32_t n)
{
    uint32_t i;
    for(i=0u;i<n;++i){free(a[i].pairs);free(a[i].first_pairs);free(a[i].seed);}
    free(a);
}
int ExpCe_SnapshotWrite(ExpCeSnapBuf *b)
{
    uint32_t i,j,k;
    ExpCeSnap_PutU16(b,s_ce.world);
    ExpCeSnap_PutU32(b,s_ce.ndefs);
    if(s_ce.ndefs)ExpCeSnap_Put(b,s_ce.defs,(size_t)s_ce.ndefs*sizeof *s_ce.defs);
    ExpCeSnap_PutU32(b,s_ngspec);
    ExpCeSnap_Put(b,s_gspec,sizeof s_gspec);
    ExpCeSnap_Put(b,s_gspec_later,sizeof s_gspec_later);
    ExpCeSnap_PutU32(b,s_njoint);
    for(i=0u;i<s_njoint;++i) {
        const CeJoint *x=&s_joint[i];
        uint32_t pairs_bytes=2u*x->size*x->rounds;
        int has_pairs=x->pairs!=NULL;
        int has_first=x->first_pairs!=NULL;
        uint32_t seed_n=(x->seed && x->prefix)?x->prefix*x->size:0u;
        ExpCeSnap_PutU32(b,x->size);ExpCeSnap_PutU32(b,x->meetings);
        ExpCeSnap_PutU32(b,x->cross);ExpCeSnap_PutU32(b,x->rounds);
        ExpCeSnap_PutU32(b,x->prefix);ExpCeSnap_PutU32(b,x->pending);
        ExpCeSnap_PutI32(b,x->cutoff);ExpCeSnap_PutU64(b,x->deduction_hash);
        ExpCeSnap_Put(b,x->first_keys,sizeof x->first_keys);
        snap_put_opt(b,has_pairs?x->pairs:NULL,has_pairs?pairs_bytes:0u);
        snap_put_opt(b,has_first?x->first_pairs:NULL,has_first?pairs_bytes:0u);
        ExpCeSnap_PutU32(b,seed_n);
        if(seed_n)ExpCeSnap_Put(b,x->seed,(size_t)seed_n*sizeof *x->seed);
    }
    ExpCeSnap_PutU32(b,s_nord);
    for(i=0u;i<s_nord;++i) {
        const CeOrdSeed *x=&s_ord[i];
        ExpCeSnap_PutU32(b,x->def);ExpCeSnap_PutU32(b,x->ngroups);
        ExpCeSnap_PutU16(b,x->year);ExpCeSnap_PutU8(b,x->phase);
        ExpCeSnap_PutI32(b,x->cutoff);ExpCeSnap_PutU64(b,x->deduction_hash);
        for(j=0u;j<x->ngroups && j<EXP_CE_MAX_GROUPS;++j) {
            const CeOrdGroup *g=&x->groups[j];
            uint32_t cnt=g->rounds*g->per_round;
            ExpCeSnap_PutU32(b,g->size);ExpCeSnap_PutU32(b,g->rounds);
            ExpCeSnap_PutU32(b,g->prefix);ExpCeSnap_PutU32(b,g->per_round);
            ExpCeSnap_PutU32(b,cnt);
            if(cnt && g->matches)ExpCeSnap_Put(b,g->matches,(size_t)cnt*sizeof *g->matches);
        }
    }
    ExpCeSnap_PutU32(b,s_nhist);
    if(s_nhist)ExpCeSnap_Put(b,s_hist,(size_t)s_nhist*sizeof *s_hist);
    ExpCeSnap_PutU32(b,s_nregional);
    for(i=0u;i<s_nregional;++i) {
        const CeRegional *x=&s_regional[i];
        ExpCeSnap_PutU32(b,x->family);ExpCeSnap_PutU32(b,x->nroutes);
        ExpCeSnap_PutU16(b,x->upper);ExpCeSnap_PutU16(b,x->lower);
        ExpCeSnap_PutU8(b,x->geo);
        ExpCeSnap_Put(b,x->ax,sizeof x->ax);ExpCeSnap_Put(b,x->ay,sizeof x->ay);
        ExpCeSnap_PutU64(b,x->hash);
        if(x->nroutes && x->routes)ExpCeSnap_Put(b,x->routes,(size_t)x->nroutes*sizeof *x->routes);
    }
    ExpCeSnap_PutU32(b,s_npyramid);
    for(i=0u;i<s_npyramid;++i) {
        const CePyramid *x=&s_pyramid[i];
        CePyramid tmp=*x;
        tmp.routes=NULL;tmp.seed=NULL;
        ExpCeSnap_Put(b,&tmp,sizeof tmp);
        ExpCeSnap_PutU32(b,x->nroutes);
        if(x->nroutes && x->routes)ExpCeSnap_Put(b,x->routes,(size_t)x->nroutes*sizeof *x->routes);
        ExpCeSnap_PutU32(b,x->nseed);
        if(x->nseed && x->seed)ExpCeSnap_Put(b,x->seed,(size_t)x->nseed*sizeof *x->seed);
    }
    ExpCeSnap_PutU32(b,s_nsemester);
    for(i=0u;i<s_nsemester && i<EXP_CE_MAX_SEMESTER;++i) {
        const CeSemester *x=&s_semester[i];
        ExpCeSnap_PutU32(b,x->family);
        for(j=0u;j<2u;++j)ExpCeSnap_PutU32(b,x->annual[j]);
        ExpCeSnap_PutU32(b,x->grand);ExpCeSnap_PutU32(b,x->playoff);
        for(j=0u;j<2u;++j) {
            ExpCeSnap_PutU32(b,x->nseed[j]);
            if(x->nseed[j] && x->seed[j])ExpCeSnap_Put(b,x->seed[j],(size_t)x->nseed[j]*sizeof *x->seed[j]);
        }
    }
    ExpCeSnap_PutU32(b,s_navgseed);
    for(i=0u;i<s_navgseed;++i) {
        const CeAvgSeed *x=&s_avgseed[i];
        ExpCeSnap_PutU32(b,x->def);ExpCeSnap_PutU32(b,x->n);
        if(x->n && x->rows)ExpCeSnap_Put(b,x->rows,(size_t)x->n*sizeof *x->rows);
    }
    ExpCeSnap_PutU32(b,s_narea);
    if(s_narea)ExpCeSnap_Put(b,s_area,(size_t)s_narea*sizeof *s_area);
    ExpCeSnap_PutU32(b,s_nalloc);
    for(i=0u;i<s_nalloc && i<EXP_CE_ALLOC_MAX;++i)ExpCeSnap_Put(b,&s_alloc[i],sizeof s_alloc[i]);
    (void)k;
    ExpCeSnap_PutU32(b,s_nsquad_limits);
    for(i=0u;i<s_nsquad_limits && i<64u;++i) {
        ExpCeSnap_PutU32(b,s_squad_limits[i].def);
        ExpCeSnap_Put(b,&s_squad_limits[i].limits,sizeof s_squad_limits[i].limits);
    }
    ExpCeSnap_PutU32(b,s_pubrank.def_id);
    ExpCeSnap_PutU8(b,s_pubrank.country);
    ExpCeSnap_PutU32(b,s_pubrank.nstates);
    ExpCeSnap_Put(b,s_pubrank.button,sizeof s_pubrank.button);
    ExpCeSnap_Put(b,s_pubrank.states,sizeof s_pubrank.states);
    ExpCeSnap_PutU8(b,s_rank_comp);
    ExpCeSnap_Put(b,s_rank_title,sizeof s_rank_title);
    ExpCeSnap_Put(b,s_cup_points,sizeof s_cup_points);
    ExpCeSnap_Put(b,s_places,sizeof s_places);
    ExpCeSnap_PutU32(b,s_nstatecomp);
    ExpCeSnap_Put(b,s_statecomp,(size_t)s_nstatecomp*sizeof *s_statecomp);
    ExpCeSnap_PutU32(b,s_nraw);
    ExpCeSnap_Put(b,s_rankraw,(size_t)s_nraw*sizeof *s_rankraw);
    return !b->bad;
}
int ExpCe_SnapshotRead(ExpCeSnapRd *r)
{
    uint32_t i,j,k,n;
    uint16_t world=0u;
    if(!ExpCeSnap_GetU16(r,&world) || !ExpCeSnap_GetU32(r,&n) || n>100000u)return 0;
    s_ce.world=world;
    if(n) {
        ExpCeDef *defs=(ExpCeDef *)malloc((size_t)n*sizeof *defs);
        if(!defs)return 0;
        if(!ExpCeSnap_Get(r,defs,(size_t)n*sizeof *defs)){free(defs);return 0;}
        s_ce.defs=defs;s_ce.ndefs=n;s_ce.cdefs=n;s_ce.last_def=0u;
    } else {s_ce.defs=NULL;s_ce.ndefs=0u;s_ce.cdefs=0u;s_ce.last_def=0u;}
    def_index_rebuild();
    s_tick_cache_valid=0;s_filter_day_valid=0;
    if(!ExpCeSnap_GetU32(r,&n) || n>EXP_CE_GSPEC_MAX)return 0;
    if(!ExpCeSnap_Get(r,s_gspec,sizeof s_gspec) || !ExpCeSnap_Get(r,s_gspec_later,sizeof s_gspec_later))return 0;
    s_ngspec=n;
    if(!ExpCeSnap_GetU32(r,&n) || n>1000000u)return 0;
    if(n) {
        CeJoint *arr=(CeJoint *)calloc(n,sizeof *arr);
        if(!arr)return 0;
        for(i=0u;i<n;++i) {
            CeJoint *x=&arr[i];
            uint32_t seed_n=0u;
            if(!ExpCeSnap_GetU32(r,&x->size) || !ExpCeSnap_GetU32(r,&x->meetings) ||
               !ExpCeSnap_GetU32(r,&x->cross) || !ExpCeSnap_GetU32(r,&x->rounds) ||
               !ExpCeSnap_GetU32(r,&x->prefix) || !ExpCeSnap_GetU32(r,&x->pending) ||
               !ExpCeSnap_GetI32(r,&x->cutoff) || !ExpCeSnap_GetU64(r,&x->deduction_hash) ||
               !ExpCeSnap_Get(r,x->first_keys,sizeof x->first_keys) ||
               !snap_get_opt(r,(void **)&x->pairs,1u<<22) ||
               !snap_get_opt(r,(void **)&x->first_pairs,1u<<22) ||
               !ExpCeSnap_GetU32(r,&seed_n)){joint_free_arr(arr,i+1u);return 0;}
            if(seed_n) {
                if(seed_n>1000000u || (x->size && x->prefix && seed_n!=x->prefix*x->size)) {
                    joint_free_arr(arr,i+1u);return 0;
                }
                x->seed=(CeJointSeed *)malloc((size_t)seed_n*sizeof *x->seed);
                if(!x->seed || !ExpCeSnap_Get(r,x->seed,(size_t)seed_n*sizeof *x->seed)) {
                    joint_free_arr(arr,i+1u);return 0;
                }
            }
        }
        s_joint=arr;s_njoint=n;
    } else {s_joint=NULL;s_njoint=0u;}
    if(!ExpCeSnap_GetU32(r,&n) || n>1000000u)return 0;
    if(n) {
        CeOrdSeed *arr=(CeOrdSeed *)calloc(n,sizeof *arr);
        if(!arr)return 0;
        for(i=0u;i<n;++i) {
            CeOrdSeed *x=&arr[i];
            if(!ExpCeSnap_GetU32(r,&x->def) || !ExpCeSnap_GetU32(r,&x->ngroups) ||
               x->ngroups>EXP_CE_MAX_GROUPS || !ExpCeSnap_GetU16(r,&x->year) ||
               !ExpCeSnap_GetU8(r,&x->phase) || !ExpCeSnap_GetI32(r,&x->cutoff) ||
               !ExpCeSnap_GetU64(r,&x->deduction_hash)) {
                for(j=0u;j<=i;++j)for(k=0u;k<arr[j].ngroups && k<EXP_CE_MAX_GROUPS;++k)free(arr[j].groups[k].matches);
                free(arr);return 0;
            }
            for(j=0u;j<x->ngroups;++j) {
                CeOrdGroup *g=&x->groups[j];
                uint32_t cnt=0u;
                if(!ExpCeSnap_GetU32(r,&g->size) || !ExpCeSnap_GetU32(r,&g->rounds) ||
                   !ExpCeSnap_GetU32(r,&g->prefix) || !ExpCeSnap_GetU32(r,&g->per_round) ||
                   !ExpCeSnap_GetU32(r,&cnt) || cnt>100000u) {
                    for(k=0u;k<=i;++k)for(j=0u;j<arr[k].ngroups && j<EXP_CE_MAX_GROUPS;++j)free(arr[k].groups[j].matches);
                    free(arr);return 0;
                }
                if(cnt) {
                    g->matches=(CeOrdMatch *)malloc((size_t)cnt*sizeof *g->matches);
                    if(!g->matches || !ExpCeSnap_Get(r,g->matches,(size_t)cnt*sizeof *g->matches)) {
                        for(k=0u;k<=i;++k)for(j=0u;j<arr[k].ngroups && j<EXP_CE_MAX_GROUPS;++j)free(arr[k].groups[j].matches);
                        free(arr);return 0;
                    }
                }
            }
        }
        s_ord=arr;s_nord=n;
    } else {s_ord=NULL;s_nord=0u;}
    if(!ExpCeSnap_GetU32(r,&n) || n>1000000u)return 0;
    if(n) {
        ExpCeHist *arr=(ExpCeHist *)malloc((size_t)n*sizeof *arr);
        if(!arr || !ExpCeSnap_Get(r,arr,(size_t)n*sizeof *arr)){free(arr);return 0;}
        s_hist=arr;s_nhist=n;s_caphist=n;
    } else {s_hist=NULL;s_nhist=s_caphist=0u;}
    if(!ExpCeSnap_GetU32(r,&n) || n>100000u)return 0;
    if(n) {
        CeRegional *arr=(CeRegional *)calloc(n,sizeof *arr);
        if(!arr)return 0;
        for(i=0u;i<n;++i) {
            CeRegional *x=&arr[i];
            if(!ExpCeSnap_GetU32(r,&x->family) || !ExpCeSnap_GetU32(r,&x->nroutes) ||
               !ExpCeSnap_GetU16(r,&x->upper) || !ExpCeSnap_GetU16(r,&x->lower) ||
               !ExpCeSnap_GetU8(r,&x->geo) || !ExpCeSnap_Get(r,x->ax,sizeof x->ax) ||
               !ExpCeSnap_Get(r,x->ay,sizeof x->ay) || !ExpCeSnap_GetU64(r,&x->hash) ||
               x->nroutes>1000000u){regional_free(arr,i+1u);return 0;}
            if(x->nroutes) {
                x->routes=(CeRegionRoute *)malloc((size_t)x->nroutes*sizeof *x->routes);
                if(!x->routes || !ExpCeSnap_Get(r,x->routes,(size_t)x->nroutes*sizeof *x->routes)) {
                    regional_free(arr,i+1u);return 0;
                }
                x->caproutes=x->nroutes;
            }
        }
        s_regional=arr;s_nregional=n;
    } else {s_regional=NULL;s_nregional=0u;}
    if(!ExpCeSnap_GetU32(r,&n) || n>100000u)return 0;
    if(n) {
        CePyramid *arr=(CePyramid *)calloc(n,sizeof *arr);
        if(!arr)return 0;
        for(i=0u;i<n;++i) {
            CePyramid tmp;
            uint32_t nr=0u,ns=0u;
            if(!ExpCeSnap_Get(r,&tmp,sizeof tmp) || !ExpCeSnap_GetU32(r,&nr) || nr>1000000u){
                for(j=0u;j<=i;++j){free(arr[j].routes);free(arr[j].seed);}
                free(arr);return 0;
            }
            arr[i]=tmp;arr[i].routes=NULL;arr[i].seed=NULL;arr[i].nroutes=nr;arr[i].nseed=0u;
            if(nr) {
                arr[i].routes=(CePyramidRoute *)malloc((size_t)nr*sizeof *arr[i].routes);
                if(!arr[i].routes || !ExpCeSnap_Get(r,arr[i].routes,(size_t)nr*sizeof *arr[i].routes)) {
                    for(j=0u;j<=i;++j){free(arr[j].routes);free(arr[j].seed);}
                    free(arr);return 0;
                }
            }
            if(!ExpCeSnap_GetU32(r,&ns) || ns>1000000u){
                for(j=0u;j<=i;++j){free(arr[j].routes);free(arr[j].seed);}
                free(arr);return 0;
            }
            arr[i].nseed=ns;
            if(ns) {
                arr[i].seed=(ExpCeAnnualSeedRow *)malloc((size_t)ns*sizeof *arr[i].seed);
                if(!arr[i].seed || !ExpCeSnap_Get(r,arr[i].seed,(size_t)ns*sizeof *arr[i].seed)) {
                    for(j=0u;j<=i;++j){free(arr[j].routes);free(arr[j].seed);}
                    free(arr);return 0;
                }
            }
        }
        s_pyramid=arr;s_npyramid=n;
    } else {s_pyramid=NULL;s_npyramid=0u;}
    if(!ExpCeSnap_GetU32(r,&n) || n>EXP_CE_MAX_SEMESTER)return 0;
    for(i=0u;i<n;++i) {
        CeSemester *x=&s_semester[i];
        uint32_t nn=0u;
        s_nsemester=i+1u;
        memset(x,0,sizeof *x);
        if(!ExpCeSnap_GetU32(r,&x->family) ||
           !ExpCeSnap_GetU32(r,&x->annual[0]) || !ExpCeSnap_GetU32(r,&x->annual[1]) ||
           !ExpCeSnap_GetU32(r,&x->grand) || !ExpCeSnap_GetU32(r,&x->playoff))return 0;
        for(j=0u;j<2u;++j) {
            if(!ExpCeSnap_GetU32(r,&nn) || nn>1000000u)return 0;
            x->nseed[j]=nn;
            if(nn) {
                x->seed[j]=(ExpCeAnnualSeedRow *)malloc((size_t)nn*sizeof *x->seed[j]);
                if(!x->seed[j] || !ExpCeSnap_Get(r,x->seed[j],(size_t)nn*sizeof *x->seed[j]))return 0;
            }
        }
    }
    if(!ExpCeSnap_GetU32(r,&n) || n>100000u)return 0;
    if(n) {
        CeAvgSeed *arr=(CeAvgSeed *)calloc(n,sizeof *arr);
        if(!arr)return 0;
        for(i=0u;i<n;++i) {
            uint32_t nn=0u;
            if(!ExpCeSnap_GetU32(r,&arr[i].def) || !ExpCeSnap_GetU32(r,&nn) || nn>1000000u){
                for(j=0u;j<=i;++j)free(arr[j].rows);
                free(arr);return 0;
            }
            arr[i].n=nn;
            if(nn) {
                arr[i].rows=(ExpCeAnnualSeedRow *)malloc((size_t)nn*sizeof *arr[i].rows);
                if(!arr[i].rows || !ExpCeSnap_Get(r,arr[i].rows,(size_t)nn*sizeof *arr[i].rows)) {
                    for(j=0u;j<=i;++j)free(arr[j].rows);
                    free(arr);return 0;
                }
            }
        }
        s_avgseed=arr;s_navgseed=n;s_cavgseed=n;
    } else {s_avgseed=NULL;s_navgseed=s_cavgseed=0u;}
    if(!ExpCeSnap_GetU32(r,&n) || n>100000u)return 0;
    if(n) {
        CeArea *arr=(CeArea *)malloc((size_t)n*sizeof *arr);
        if(!arr || !ExpCeSnap_Get(r,arr,(size_t)n*sizeof *arr)){free(arr);return 0;}
        s_area=arr;s_narea=n;s_caparea=n;
    } else {s_area=NULL;s_narea=s_caparea=0u;}
    if(!ExpCeSnap_GetU32(r,&n) || n>EXP_CE_ALLOC_MAX)return 0;
    for(i=0u;i<n;++i)
        if(!ExpCeSnap_Get(r,&s_alloc[i],sizeof s_alloc[i]))return 0;
    s_nalloc=n;
    if(!ExpCeSnap_GetU32(r,&n) || n>64u)return 0;
    for(i=0u;i<n;++i) {
        if(!ExpCeSnap_GetU32(r,&s_squad_limits[i].def) ||
           !ExpCeSnap_Get(r,&s_squad_limits[i].limits,sizeof s_squad_limits[i].limits))return 0;
    }
    s_nsquad_limits=n;
    memset(&s_pubrank,0,sizeof s_pubrank);
    if(!ExpCeSnap_GetU32(r,&s_pubrank.def_id) ||
       !ExpCeSnap_GetU8(r,&s_pubrank.country) ||
       !ExpCeSnap_GetU32(r,&s_pubrank.nstates) || s_pubrank.nstates>32u ||
       !ExpCeSnap_Get(r,s_pubrank.button,sizeof s_pubrank.button) ||
       !ExpCeSnap_Get(r,s_pubrank.states,sizeof s_pubrank.states) ||
       !ExpCeSnap_GetU8(r,&s_rank_comp) ||
       !ExpCeSnap_Get(r,s_rank_title,sizeof s_rank_title) ||
       !ExpCeSnap_Get(r,s_cup_points,sizeof s_cup_points) ||
       !ExpCeSnap_Get(r,s_places,sizeof s_places) ||
       !ExpCeSnap_GetU32(r,&n) || n>sizeof s_statecomp/sizeof *s_statecomp ||
       !ExpCeSnap_Get(r,s_statecomp,(size_t)n*sizeof *s_statecomp))return 0;
    s_nstatecomp=n;
    if(!ExpCeSnap_GetU32(r,&n) || n>EXP_CE_RANK_ROWS ||
       !ExpCeSnap_Get(r,s_rankraw,(size_t)n*sizeof *s_rankraw))return 0;
    s_nraw=n;
    rank_dirty();
    return !r->bad;
}

/* ------------------------------------------------------------------ */
/* UL01 persistence                                                     */
/* ------------------------------------------------------------------ */
typedef struct Wr { uint8_t *b; size_t n,cap; int ok; } Wr;
static void wr_put(Wr *w,const void *p,size_t n)
{
    if(!w->ok)return;
    if(w->n+n>w->cap) {
        size_t c=w->cap?w->cap*2u:4096u;
        uint8_t *q;
        while(c<w->n+n)c*=2u;
        q=(uint8_t *)realloc(w->b,c);
        if(!q){w->ok=0;return;}
        w->b=q;w->cap=c;
    }
    memcpy(w->b+w->n,p,n);w->n+=n;
}
#define WR(w,v) do{ switch(sizeof(v)){ \
    case 1:{uint8_t x_=(uint8_t)(v);wr_put((w),&x_,1u);break;} \
    case 2:{uint16_t x_=(uint16_t)(v);wr_put((w),&x_,2u);break;} \
    case 4:{uint32_t x_=(uint32_t)(v);wr_put((w),&x_,4u);break;} \
    default:{uint64_t x_=(uint64_t)(v);wr_put((w),&x_,8u);break;}} }while(0)
typedef struct Rd { const uint8_t *b; size_t n,pos; int ok; } Rd;
static void rd_get(Rd *r,void *p,size_t n)
{
    if(!r->ok || r->pos+n>r->n){r->ok=0;memset(p,0,n);return;}
    memcpy(p,r->b+r->pos,n);r->pos+=n;
}
struct ExpCeSnapshot {
    ExpCeEdition *eds; uint32_t neds;
    ExpCePostponement *posts; uint32_t nposts;
    CeAnnualSummary *annual; uint32_t nannual;
};
static char *encode_hex(const ExpCeEdition *eds,uint32_t neds,
                        const ExpCePostponement *posts,uint32_t nposts,
                        const CeAnnualSummary *annual,uint32_t nannual,
                        uint16_t world,size_t *len)
{
    Wr w={0};
    uint32_t i,k;
    int v3=0,v4=0,v5=0,v6=nannual!=0u;
    uint64_t h=UINT64_C(14695981039346656037);
    char *hex;
    static const char dig[]="0123456789abcdef";
    w.ok=1;
    for(i=0;i<neds;++i)if(eds[i].nregular){v3=1;break;}
    for(i=0;i<neds;++i)if(eds[i].ninterim){v4=1;v3=1;break;}
    for(i=0;i<neds;++i)if(eds[i].edraw_mode){v5=1;v4=1;v3=1;break;}
    /* UL03 adds regular ranking, UL04 the interim snapshot, UL05 the early
     * draw; written only when used, so saves without them keep the older format */
    if(v6)v5=v4=v3=1;
    wr_put(&w,v6?"UL06":v5?"UL05":v4?"UL04":v3?"UL03":"UL02",4u);
    WR(&w,(uint16_t)world);WR(&w,(uint32_t)neds);
    for(i=0;i<neds;++i) {
        const ExpCeEdition *e=&eds[i];
        uint8_t wl=0u;
        while(wl<sizeof e->why-1u && e->why[wl])++wl;
        WR(&w,e->key.competition.stable_competition);WR(&w,e->key.start_day);
        WR(&w,e->key.sequence);WR(&w,e->def_id);WR(&w,e->year);
        WR(&w,e->state);WR(&w,e->phase);WR(&w,e->block);WR(&w,e->phase_ready);
        WR(&w,e->successor);WR(&w,e->partial);WR(&w,e->participant_kind);
        WR(&w,e->rules_hash);
        WR(&w,e->expiry_day);
        WR(&w,(uint16_t)e->nentrants);
        for(k=0;k<e->nentrants;++k) {
            const ExpCeEntrant *x=&e->entrants[k];
            WR(&w,x->club.stable_club);WR(&w,x->club.kind);
            WR(&w,x->source);WR(&w,x->rank);
            WR(&w,x->group);WR(&w,x->seed);WR(&w,x->join_phase);
            WR(&w,x->from_competition);WR(&w,x->from_start_day);
        }
        WR(&w,(uint16_t)e->nfinal);
        for(k=0;k<e->nfinal;++k)WR(&w,e->final_order[k]);
        if(v3){
            WR(&w,(uint16_t)e->nregular);
            for(k=0;k<e->nregular;++k)WR(&w,e->regular_order[k]);
        }
        if(v4){
            WR(&w,(uint16_t)e->ninterim);
            for(k=0;k<e->ninterim;++k)WR(&w,e->interim_order[k]);
        }
        if(v5){
            uint32_t g2,s3;
            WR(&w,e->edraw_mode);WR(&w,e->edraw_phase);WR(&w,e->edraw_groups);WR(&w,e->edraw_slots);
            if(e->edraw_mode)for(g2=0;g2<e->edraw_groups;++g2)for(s3=0;s3<e->edraw_slots;++s3)WR(&w,e->edraw_slot[g2][s3]);
        }
        WR(&w,wl);wr_put(&w,e->why,wl);
    }
    WR(&w,(uint32_t)nposts);
    for(i=0;i<nposts;++i) {
        WR(&w,posts[i].event_id);WR(&w,posts[i].original_day);
        WR(&w,posts[i].new_day);WR(&w,posts[i].reason);
    }
    /* UL02: count of national call-up lists. Always 0 since the OG
     * national selector owns call-ups (v00.13.300); kept for format. */
    WR(&w,(uint32_t)0u);
    if(v6){
        WR(&w,nannual);
        for(i=0u;i<nannual;++i){
            const CeAnnualSummary *s=&annual[i];
            WR(&w,s->key.competition.stable_competition);WR(&w,s->key.start_day);
            WR(&w,s->key.sequence);WR(&w,(uint16_t)s->n);
            for(k=0u;k<s->n;++k){WR(&w,s->rows[k].club);WR(&w,s->rows[k].points);WR(&w,s->rows[k].played);}
        }
    }
    for(i=0;i<(uint32_t)w.n;++i){h^=w.b[i];h*=UINT64_C(1099511628211);}
    WR(&w,h);
    if(!w.ok){free(w.b);return NULL;}
    hex=(char *)malloc(w.n*2u+1u);
    if(!hex){free(w.b);return NULL;}
    for(i=0;i<(uint32_t)w.n;++i){hex[2u*i]=dig[w.b[i]>>4];hex[2u*i+1u]=dig[w.b[i]&15u];}
    hex[w.n*2u]=0;
    if(len)*len=w.n*2u;
    free(w.b);
    return hex;
}
char *ExpCe_EncodeHex(uint16_t world,size_t *len)
{
    return encode_hex(s_ce.eds,s_ce.neds,s_ce.posts,s_ce.nposts,s_ce.annual,s_ce.nannual,world,len);
}
ExpCeSnapshot *ExpCe_SnapshotCapture(void)
{
    ExpCeSnapshot *s=(ExpCeSnapshot *)calloc(1u,sizeof *s);
    if(!s)return NULL;
    if(s_ce.neds) {
        s->eds=(ExpCeEdition *)malloc((size_t)s_ce.neds*sizeof *s->eds);
        if(!s->eds){free(s);return NULL;}
        memcpy(s->eds,s_ce.eds,(size_t)s_ce.neds*sizeof *s->eds);
    }
    if(s_ce.nposts) {
        s->posts=(ExpCePostponement *)malloc((size_t)s_ce.nposts*sizeof *s->posts);
        if(!s->posts){free(s->eds);free(s);return NULL;}
        memcpy(s->posts,s_ce.posts,(size_t)s_ce.nposts*sizeof *s->posts);
    }
    if(s_ce.nannual){
        s->annual=malloc((size_t)s_ce.nannual*sizeof *s->annual);
        if(!s->annual){free(s->eds);free(s->posts);free(s);return NULL;}
        memcpy(s->annual,s_ce.annual,(size_t)s_ce.nannual*sizeof *s->annual);
    }
    s->neds=s_ce.neds;s->nposts=s_ce.nposts;s->nannual=s_ce.nannual;
    return s;
}
char *ExpCe_SnapshotEncodeHex(const ExpCeSnapshot *s,uint16_t world,size_t *len)
{
    return s?encode_hex(s->eds,s->neds,s->posts,s->nposts,s->annual,s->nannual,world,len):NULL;
}
void ExpCe_SnapshotRelease(ExpCeSnapshot *s)
{
    if(!s)return;
    free(s->eds);free(s->posts);free(s->annual);free(s);
}
static int hexval(char c)
{
    return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;
}
static int decode_hex(const char *hex,size_t len,uint16_t world,int commit);
int ExpCe_DecodeHex(const char *hex,size_t len,uint16_t world)
{return decode_hex(hex,len,world,1);}
int ExpCe_ValidateHex(const char *hex,size_t len,uint16_t world)
{return decode_hex(hex,len,world,0);}
static int decode_hex(const char *hex,size_t len,uint16_t world,int commit)
{
    uint8_t *b;
    size_t n,i;
    Rd r;
    uint16_t w16=0;
    uint32_t neds=0,nposts=0,nannual=0,k;
    uint64_t h=UINT64_C(14695981039346656037),stored=0;
    ExpCeEdition *eds=NULL;
    ExpCePostponement *posts=NULL;
    CeAnnualSummary *annual=NULL;
    uint32_t ncalls=0;
    char magic[4];
    int v2=0,v3=0,v4=0,v5=0,v6=0;
    if(!hex || (len&1u) || len<8u)return 0;
    n=len/2u;
    b=(uint8_t *)malloc(n);
    if(!b)return 0;
    for(i=0;i<n;++i) {
        const int hi=hexval(hex[2u*i]),lo=hexval(hex[2u*i+1u]);
        if(hi<0||lo<0){free(b);return 0;}
        b[i]=(uint8_t)((hi<<4)|lo);
    }
    if(n<12u){free(b);return 0;}
    for(i=0;i<n-8u;++i){h^=b[i];h*=UINT64_C(1099511628211);}
    memcpy(&stored,b+n-8u,8u);
    if(stored!=h){free(b);return 0;}
    r.b=b;r.n=n-8u;r.pos=0;r.ok=1;
    rd_get(&r,magic,4u);rd_get(&r,&w16,2u);rd_get(&r,&neds,4u);
    if(!r.ok || (memcmp(magic,"UL01",4u) && memcmp(magic,"UL02",4u) && memcmp(magic,"UL03",4u) &&
                 memcmp(magic,"UL04",4u) && memcmp(magic,"UL05",4u) && memcmp(magic,"UL06",4u)) ||
       w16!=world || neds>1000000u){free(b);return 0;}
    v6=memcmp(magic,"UL06",4u)==0;
    v5=v6 || memcmp(magic,"UL05",4u)==0;
    v4=v5 || memcmp(magic,"UL04",4u)==0;
    v3=v4 || memcmp(magic,"UL03",4u)==0;
    v2=v3 || memcmp(magic,"UL02",4u)==0;
    if(neds && !(eds=(ExpCeEdition *)calloc(neds,sizeof *eds))){free(b);return 0;}
    for(i=0;i<neds && r.ok;++i) {
        ExpCeEdition *e=&eds[i];
        uint16_t ne=0,nf=0;
        uint8_t wl=0;
        e->key.competition.world=world;
        rd_get(&r,&e->key.competition.stable_competition,4u);
        rd_get(&r,&e->key.start_day,4u);rd_get(&r,&e->key.sequence,2u);
        rd_get(&r,&e->def_id,4u);rd_get(&r,&e->year,2u);
        rd_get(&r,&e->state,1u);rd_get(&r,&e->phase,1u);rd_get(&r,&e->block,1u);
        rd_get(&r,&e->phase_ready,1u);rd_get(&r,&e->successor,1u);
        rd_get(&r,&e->partial,1u);
        if(v2)rd_get(&r,&e->participant_kind,1u);
        if(e->participant_kind>EXP_PARTICIPANT_NATIONAL)r.ok=0;
        rd_get(&r,&e->rules_hash,8u);rd_get(&r,&e->expiry_day,4u);
        rd_get(&r,&ne,2u);
        if(ne>EXP_CE_MAX_ENTRANTS){r.ok=0;break;}
        e->nentrants=ne;
        for(k=0;k<ne;++k) {
            ExpCeEntrant *x=&e->entrants[k];
            x->club.world=world;
            rd_get(&r,&x->club.stable_club,4u);
            if(v2)rd_get(&r,&x->club.kind,1u);
            if(x->club.kind!=e->participant_kind)r.ok=0; /* never mixed */
            rd_get(&r,&x->source,1u);
            rd_get(&r,&x->rank,1u);rd_get(&r,&x->group,1u);rd_get(&r,&x->seed,1u);
            rd_get(&r,&x->join_phase,1u);rd_get(&r,&x->from_competition,4u);
            rd_get(&r,&x->from_start_day,4u);
        }
        rd_get(&r,&nf,2u);
        if(nf>EXP_CE_MAX_ENTRANTS){r.ok=0;break;}
        e->nfinal=nf;
        for(k=0;k<nf;++k)rd_get(&r,&e->final_order[k],4u);
        if(v3) {
            uint16_t nr=0;
            rd_get(&r,&nr,2u);
            if(nr>EXP_CE_MAX_ENTRANTS || (nr && (nr!=ne || nf!=ne ||
               e->state<EXP_CE_ED_COMPLETED || e->partial))) {r.ok=0;break;}
            e->nregular=nr;
            for(k=0;k<nr;++k) {
                uint32_t q;
                ExpandedClubKey c={world,0u,e->participant_kind};
                rd_get(&r,&e->regular_order[k],4u);c.stable_club=e->regular_order[k];
                if(!c.stable_club || !entrant_has(e->entrants,ne,c))r.ok=0;
                for(q=0;q<k;++q)if(e->regular_order[q]==c.stable_club)r.ok=0;
            }
        }
        if(v4) {
            uint16_t ni=0;
            rd_get(&r,&ni,2u);
            if(ni>EXP_CE_MAX_ENTRANTS || ni>ne){r.ok=0;break;}
            e->ninterim=ni;
            for(k=0;k<ni;++k) {
                uint32_t q;
                ExpandedClubKey c={world,0u,e->participant_kind};
                rd_get(&r,&e->interim_order[k],4u);c.stable_club=e->interim_order[k];
                if(!c.stable_club || !entrant_has(e->entrants,ne,c))r.ok=0;
                for(q=0;q<k;++q)if(e->interim_order[q]==c.stable_club)r.ok=0;
            }
        }
        if(v5) {
            uint32_t g2,s3;
            rd_get(&r,&e->edraw_mode,1u);rd_get(&r,&e->edraw_phase,1u);
            rd_get(&r,&e->edraw_groups,1u);rd_get(&r,&e->edraw_slots,1u);
            if(e->edraw_mode>3u || e->edraw_groups>EXP_CE_MAX_GROUPS || e->edraw_slots>6u ||
               e->edraw_phase>=EXP_CE_MAX_PHASES){r.ok=0;break;}
            if(e->edraw_mode)for(g2=0;g2<e->edraw_groups;++g2)for(s3=0;s3<e->edraw_slots;++s3)
                rd_get(&r,&e->edraw_slot[g2][s3],4u);
        }
        rd_get(&r,&wl,1u);
        if(wl>=sizeof e->why){r.ok=0;break;}
        rd_get(&r,e->why,wl);e->why[wl]=0;
        if(e->state<EXP_CE_ED_CREATED || e->state>EXP_CE_ED_ARCHIVED ||
           e->block>EXP_CE_BLOCK_CAPACITY)r.ok=0;
    }
    rd_get(&r,&nposts,4u);
    if(r.ok && nposts>1000000u)r.ok=0;
    if(r.ok && nposts && !(posts=(ExpCePostponement *)calloc(nposts,sizeof *posts)))r.ok=0;
    for(i=0;r.ok && i<nposts;++i) {
        rd_get(&r,&posts[i].event_id,8u);rd_get(&r,&posts[i].original_day,4u);
        rd_get(&r,&posts[i].new_day,4u);rd_get(&r,&posts[i].reason,1u);
    }
    if(v2) {
        /* v00.13.299 wrote CE call-up lists here; the OG national selector
         * owns call-ups since v00.13.300: validate and discard them. */
        rd_get(&r,&ncalls,4u);
        if(r.ok && ncalls>65536u)r.ok=0;
        for(i=0;r.ok && i<ncalls;++i) {
            uint8_t lim=0,np=0,tmp8=0;
            uint32_t tmp32=0;
            rd_get(&r,&tmp32,4u);rd_get(&r,&tmp8,1u);rd_get(&r,&lim,1u);
            rd_get(&r,&tmp8,1u);rd_get(&r,&np,1u);rd_get(&r,&tmp32,4u);
            if(np>64u || np>lim){r.ok=0;break;}
            for(k=0;k<np;++k) {
                rd_get(&r,&tmp32,4u);rd_get(&r,&tmp8,1u);rd_get(&r,&tmp8,1u);
                rd_get(&r,&tmp8,1u);rd_get(&r,&tmp32,4u);
            }
        }
        if(ncalls)fprintf(stderr,"[ce-engine] UL02_V299_CALLUPS_DISCARDED lists=%lu "
            "owner=OG_NATIONAL_SELECTOR\n",(unsigned long)ncalls);
    }
    if(v6){
        rd_get(&r,&nannual,4u);
        if(!nannual || nannual>neds || nannual>(r.n-r.pos)/12u)r.ok=0;
        if(r.ok && !(annual=calloc(nannual,sizeof *annual)))r.ok=0;
        for(i=0u;r.ok && i<nannual;++i){
            CeAnnualSummary *s=&annual[i];const ExpCeEdition *e=NULL;
            uint16_t nr=0u;uint32_t j;
            s->key.competition.world=world;
            rd_get(&r,&s->key.competition.stable_competition,4u);rd_get(&r,&s->key.start_day,4u);
            rd_get(&r,&s->key.sequence,2u);rd_get(&r,&nr,2u);
            if(!nr || nr>EXP_CE_MAX_ENTRANTS){r.ok=0;break;}
            for(j=0u;j<neds;++j)if(ExpandedEditionKey_Equal(eds[j].key,s->key)){
                if(e){r.ok=0;break;}e=&eds[j];
            }
            for(j=0u;j<i;++j)if(ExpandedEditionKey_Equal(annual[j].key,s->key))r.ok=0;
            if(!e || e->partial || e->participant_kind!=EXP_PARTICIPANT_CLUB ||
               e->state<EXP_CE_ED_SCHEDULED || nr!=e->nentrants || nr!=e->ninterim){r.ok=0;break;}
            s->n=nr;
            for(k=0u;k<nr;++k){
                ExpCeAnnualTotal *v=&s->rows[k];
                rd_get(&r,&v->club,4u);rd_get(&r,&v->points,4u);rd_get(&r,&v->played,4u);
                if(v->club!=e->interim_order[k] || !v->played)r.ok=0;
            }
        }
    }
    if(!r.ok || r.pos!=r.n){free(b);free(eds);free(posts);free(annual);return 0;}
    free(b);
    if(!commit){free(eds);free(posts);free(annual);return 1;}
    free(s_ce.eds);free(s_ce.posts);free(s_ce.annual);
    s_ce.eds=eds;s_ce.neds=s_ce.ceds=neds;
    s_ce.posts=posts;s_ce.nposts=s_ce.cposts=nposts;
    s_ce.annual=annual;s_ce.nannual=s_ce.cannual=nannual;
    s_ce.world=world;
    s_tick_cache_valid=0;s_filter_day_valid=0;
    rank_dirty();
    return 1;
}
static void ed_remove(uint32_t i)
{
    if(i>=s_ce.neds)return;
    memmove(&s_ce.eds[i],&s_ce.eds[i+1u],(size_t)(s_ce.neds-i-1u)*sizeof *s_ce.eds);
    --s_ce.neds;
}
int ExpCe_ValidateAfterRestore(ExpandedUniversalRegistry *r,const ExpCeHost *host)
{
    uint32_t i;
    int changed=0;
    /* Re-evaluate blocked editions that never generated a fixture (CREATED,
     * data/entrant blocks): drop them and let the CURRENT rules recreate
     * them (predecessor's successor flag cleared, leagues without any
     * live edition restarted). No result, fixture or archive is touched. */
    for(i=0;i<s_ce.neds;) {
        ExpCeEdition *e=&s_ce.eds[i];
        const ExpCeDef *d=def_find(e->def_id);
        uint32_t j;
        if(!d || e->state!=EXP_CE_ED_CREATED ||
           (e->block!=EXP_CE_BLOCK_DATA_MISSING &&
            e->block!=EXP_CE_BLOCK_ENTRANTS)){++i;continue;}
        for(j=0;j<s_ce.neds;++j)
            if(s_ce.eds[j].def_id==e->def_id && s_ce.eds[j].year+1u==e->year)
                s_ce.eds[j].successor=0u;
        if(host && host->hold)(void)host->hold(host->user,e->key,0);
        fprintf(stderr,"[ce-engine] EDITION_REEVALUATED competition=%lu year=%u "
            "old-block=%s\n",(unsigned long)e->def_id,(unsigned)e->year,
            ExpCe_BlockName(e->block));
        ed_remove(i);
        ++changed;
    }
    /* v298: a league edition saved blocked DATE_PLAN before generating any
     * fixture (diagnostic 00.13.297) is released so the next tick can move
     * its family to the next legal window; nothing was played or scheduled */
    for(i=0;i<s_ce.neds;++i) {
        ExpCeEdition *e=&s_ce.eds[i];
        const ExpCeDef *d=def_find(e->def_id);
        uint32_t k,nf=0u;
        if(!d || d->origin!=EXP_CE_ORIGIN_LEAGUE || e->state!=EXP_CE_ED_PARTICIPANTS ||
           e->block!=EXP_CE_BLOCK_DATE_PLAN)continue;
        for(k=0;k<r->fixture_count;++k)
            if(ExpandedEditionKey_Equal(r->fixtures[k].key.edition,e->key))++nf;
        if(nf)continue;
        if(host && host->hold)(void)host->hold(host->user,e->key,0);
        fprintf(stderr,"[ce-engine] EDITION_REEVALUATED competition=%lu year=%u "
            "old-block=%s\n",(unsigned long)e->def_id,(unsigned)e->year,
            ExpCe_BlockName(e->block));
        e->block=0u;e->why[0]=0;
        ++changed;
    }
    for(i=0;i<s_ce.ndefs;++i) {
        const ExpCeDef *d=&s_ce.defs[i];
        uint32_t j;
        int any=0;
        if(d->origin!=EXP_CE_ORIGIN_LEAGUE || d->world!=s_ce.world)continue;
        for(j=0;j<s_ce.neds && !any;++j)any=s_ce.eds[j].def_id==d->id;
        if(!any) {
            ExpandedWorldDate today={0};
            (void)ExpandedWorld_IndexToDate(r->scheduler.clock.day_index,&today);
            (void)begin_league_without_fixtures(r,host,d,
                (uint16_t)(today.month>=7u?today.year:today.year-1u));
            ++changed;
        }
    }
    for(i=0;i<s_ce.neds;++i) {
        ExpCeEdition *e=&s_ce.eds[i];
        const ExpCeDef *d=def_find(e->def_id);
        if(e->state==EXP_CE_ED_ARCHIVED)continue;
        if(!d) {
            ed_block(r,host,e,EXP_CE_BLOCK_DATA_MISSING,"definition no longer present");
            ++changed;continue;
        }
        /* v342 (27/11/2026): an edition with NO fixture played or claimed yet adopts
         * the current rules (e.g. a bench size changed in the data): nothing has
         * been decided under the old ones. Its already generated calendar is kept.
         * A RULES_CHANGED block of such an edition is lifted and its events released. */
        if(e->state>=EXP_CE_ED_SCHEDULED && e->rules_hash!=d->rules_hash) {
            uint32_t k,decided=0u;
            for(k=0;k<r->fixture_count;++k)
                if(ExpandedEditionKey_Equal(r->fixtures[k].key.edition,e->key) &&
                   r->ledger.entries[k].state!=EXP_FIXTURE_SCHEDULED)++decided;
            if(!decided && (!e->block || e->block==EXP_CE_BLOCK_RULES_CHANGED)) {
                if(e->block==EXP_CE_BLOCK_RULES_CHANGED) {
                    /* fixtures held while the clock moved on: the whole unplayed calendar is
                     * shifted by whole weeks (same weekdays, same order) so that it starts
                     * after today, latest fixture first so no club is ever doubled. */
                    const int32_t today=r->scheduler.clock.day_index;
                    int32_t first=INT32_MAX,delta=0;
                    for(k=0;k<r->fixture_count;++k)
                        if(ExpandedEditionKey_Equal(r->fixtures[k].key.edition,e->key) &&
                           r->fixtures[k].day_index<first)first=r->fixtures[k].day_index;
                    if(first!=INT32_MAX && first<=today)delta=((today+1-first+6)/7)*7;
                    if(delta) {
                        int ok=host && host->reschedule;
                        uint32_t n=0u,q,w;
                        uint64_t *ids=(uint64_t *)malloc((size_t)r->fixture_count*sizeof *ids);
                        int32_t *days=(int32_t *)malloc((size_t)r->fixture_count*sizeof *days);
                        if(!ids || !days)ok=0;
                        for(k=0;ok && k<r->fixture_count;++k)
                            if(ExpandedEditionKey_Equal(r->fixtures[k].key.edition,e->key)) {
                                ids[n]=r->fixtures[k].event_id;days[n]=r->fixtures[k].day_index;++n;
                            }
                        for(q=0;ok && q<n;++q) {            /* latest first */
                            uint32_t m=q;
                            for(w=q+1u;w<n;++w)if(days[w]>days[m])m=w;
                            { uint64_t ti=ids[q];int32_t td=days[q];ids[q]=ids[m];days[q]=days[m];ids[m]=ti;days[m]=td; }
                            if(!host->reschedule(host->user,ids[q],days[q]+delta))ok=0;
                        }
                        free(ids);free(days);
                        fprintf(stderr,"[ce-engine] EDITION_CALENDAR_SHIFTED competition=%lu year=%u "
                                "weeks=%d fixtures=%lu ok=%d\n",(unsigned long)e->def_id,(unsigned)e->year,
                                (int)(delta/7),(unsigned long)n,ok);
                    }
                    e->block=0u;e->why[0]=0;
                    if(host && host->hold && !host->hold(host->user,e->key,0)) {
                        ed_block(r,host,e,EXP_CE_BLOCK_RULES_CHANGED,
                                 "rules changed; held fixtures could not be moved after today");
                        continue;
                    }
                }
                e->rules_hash=d->rules_hash;
                ed_log("EDITION_RULES_ADOPTED",e,"no fixture played yet");
                ++changed;
                continue;
            }
        }
        if(e->state>=EXP_CE_ED_SCHEDULED && e->phase_ready!=2u && e->rules_hash==d->rules_hash) {
            if(!ord_edition_valid(s_ord,s_nord,d->id,e->year,r,e->key)) {
                ed_block(r,host,e,EXP_CE_BLOCK_DATA_MISSING,"ordinary START history: restored ledger mismatch");
                ++changed;continue;
            }
            const CeJoint *j=joint_find(d->phases[0].joint_rounds);
            if(j && j->seed && e->year==d->first_year) {
                uint32_t k,seen=0u;
                int valid=1;
                for(k=0u;k<r->fixture_count;++k) {
                    const ExpandedUniversalFixture *f=&r->fixtures[k];
                    const ExpandedFixtureLedgerEntry *l=&r->ledger.entries[k];
                    ExpandedFixtureScore expected;
                    if(!ExpandedEditionKey_Equal(f->key.edition,e->key) ||
                       EXP_CE_STAGE_PHASE(f->key.stage)!=0u || f->day_index>=j->cutoff)continue;
                    if(!ExpCe_HistoricalResult(f,&expected) || l->state!=EXP_FIXTURE_PLAYED ||
                       !ExpandedFixtureKey_Equal(f->key,l->key) || l->score.home!=expected.home ||
                       l->score.away!=expected.away || l->score.flags!=expected.flags ||
                       l->score.penalties_home || l->score.penalties_away){valid=0;break;}
                    ++seen;
                }
                if(!valid || seen!=j->prefix*j->size-j->pending) {
                    ed_block(r,host,e,EXP_CE_BLOCK_DATA_MISSING,"joint START history: restored ledger mismatch");
                    ++changed;continue;
                }
            }
            if(e->year==d->first_year) {
                uint32_t p;
                int good=1;
                for(p=0u;p<=e->phase && p<d->nphases && good;++p) {
                    const uint32_t expected_n=start_ko_count(d,p,e->year);
                    uint32_t k,seen=0u;
                    if(!expected_n)continue;
                    for(k=0u;k<r->fixture_count;++k) {
                        const ExpandedUniversalFixture *f=&r->fixtures[k];
                        const ExpandedFixtureLedgerEntry *l=&r->ledger.entries[k];
                        ExpandedFixtureScore expected;
                        if(!ExpandedEditionKey_Equal(f->key.edition,e->key) ||
                           EXP_CE_STAGE_PHASE(f->key.stage)!=p)continue;
                        if(!ExpCe_HistoricalResult(f,&expected))continue; /* tie played in the game */
                        if(!(expected.flags&EXP_CE_SCORE_START_HISTORY) ||
                           l->state!=EXP_FIXTURE_PLAYED || !ExpandedFixtureKey_Equal(f->key,l->key) ||
                           l->score.home!=expected.home || l->score.away!=expected.away ||
                           l->score.flags!=expected.flags || l->score.penalties_home!=expected.penalties_home ||
                           l->score.penalties_away!=expected.penalties_away){good=0;break;}
                        ++seen;
                    }
                    if(seen!=expected_n)good=0;
                }
                if(!good) {
                    ed_block(r,host,e,EXP_CE_BLOCK_DATA_MISSING,"club START KO history: restored ledger mismatch");
                    ++changed;continue;
                }
            }
        }
        /* an edition keeps the rules it started with: never re-rule it
         * silently when the data changed between sessions */
        if(e->state>=EXP_CE_ED_SCHEDULED && e->rules_hash!=d->rules_hash &&
           e->block!=EXP_CE_BLOCK_RULES_CHANGED) {
            ed_block(r,host,e,EXP_CE_BLOCK_RULES_CHANGED,
                     "competition rules changed since the edition started");
            ++changed;
        }
    }
    return changed;
}
