/* SWOS Expanded v00.13.305 — universal Competition Engine viewer.
 * See include/expanded_ce_viewer.h. Readonly: reads CE definitions,
 * editions and the CE fixture ledger; never writes anything.
 *
 * ONE OG-style page (data_json/menus/openswos/ceViewerMenu.json, 13 rows +
 * NEXT PAGE + BACK) shows every competition. Its content is built only from
 * the JSON definition (phases: table / groups / knockout, legs) and the CE
 * state (participants, dates, results, winners): no per-competition code. */
#include "expanded_player_identity.h"
#include "expanded_ce_viewer.h"
#if !defined(EXP_CE_VIEWER_PURE) || defined(EXP_CE_VIEWER_MANIFEST_TEST)
#include "world_manifest.h"
#endif

#ifdef SWOS_SDL_BUILD
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef EXP_CE_VIEWER_PURE
#include "menu_system.h"
#include "menu_load_json.h"
#include "menu_symbols.h"
#include "text_render.h"
#include "menus.h"
#include "expanded_universal_native_match.h"
#endif
#include "game_types.h"
#include "world.h"
#include "expanded_world_time.h"
#include "expanded_ce_engine.h"
#include "expanded_universal_car.h"
#include "expanded_universal_live.h"
#include "expanded_universal_world_catalog.h"

#ifndef EXP_CE_VIEWER_PURE
extern MenuEntry _menuEntries[];
extern uint8_t _currentMenu[];
extern void *_charTables[];
extern void *_countriesTable[];
extern void *_competitionsTable[];
extern TeamFileEx _careerTeam;
extern uint16_t _gameType;
#endif

#define CV_ROWS 13u
#define CV_MAX_LINES 3000u
#define CV_FIRST_ROW 1u
#define CV_PAGE_BTN 14u
#define CV_BACK_BTN 15u
#define CV_COLOR_NORMAL 2u
#define CV_COLOR_HEAD 15u

typedef struct CvLine {
    char left[60];
    char right[44];
    char col[7][8];
    uint8_t ncol,color,sel;
    uint32_t arg;
} CvLine;

static CvLine *s_lines;
static uint32_t s_n,s_page;
static char s_title[48];
#ifndef EXP_CE_VIEWER_PURE
static uint32_t s_pages;
static char s_pageText[24];
static int s_listMode;
static uint8_t *s_cvMenu;
int ExpCeViewer_MenuActive(void)
{
    extern uintptr_t _currentMenuPtr;
    extern int ExpCeViewer_BasicRulesMenuActive(void);
    return (s_cvMenu && _currentMenuPtr==(uintptr_t)s_cvMenu) ||
           ExpCeViewer_BasicRulesMenuActive();
}
#endif
static int32_t s_pick;
static const ExpandedUniversalRegistry *s_reg;

#ifndef EXP_CE_VIEWER_PURE
int ExpCeViewer_Active(void)
{
    return _gameType==4u && World_Current()==WORLD_2627 &&
           ExpandedUniversalLive_Active() &&
           ExpandedUniversal_CarRegistry()!=NULL;
}
#endif

/* ------------------------------------------------------------------ */
/* line buffer                                                          */
/* ------------------------------------------------------------------ */
/* The WORLD map strip font has no accented capitals: UTF-8 Latin-1 letters are shown without the accent
 * (COPA AMERICA), as the font draws them as two wrong glyphs otherwise. */
__attribute__((unused)) static void cv_fold_accents(char *s)
{
    char *w=s;
    for(;*s;++s) {
        if((unsigned char)s[0]==0xC3u && s[1]) {
            const unsigned char c=(unsigned char)s[1];
            char r=0;
            if((c>=0x80u && c<=0x85u) || (c>=0xA0u && c<=0xA5u))r='A';
            else if(c==0x87u || c==0xA7u)r='C';
            else if((c>=0x88u && c<=0x8Bu) || (c>=0xA8u && c<=0xABu))r='E';
            else if((c>=0x8Cu && c<=0x8Fu) || (c>=0xACu && c<=0xAFu))r='I';
            else if(c==0x91u || c==0xB1u)r='N';
            else if((c>=0x92u && c<=0x96u) || (c>=0xB2u && c<=0xB6u))r='O';
            else if((c>=0x99u && c<=0x9Cu) || (c>=0xB9u && c<=0xBCu))r='U';
            if(r){*w++=r;++s;continue;}
        }
        *w++=*s;
    }
    *w=0;
}
static void cv_upper(char *s)
{
    for(;*s;++s)
        if(*s>='a' && *s<='z')*s=(char)(*s-'a'+'A');
}
/* Country catalogue visibility does not depend on sporting readiness. */
/* A new country's league is already its own row (the division of the manifest): no second button. */
#if defined(EXP_CE_VIEWER_PURE) && !defined(EXP_CE_VIEWER_MANIFEST_TEST)
#define CV_HAS_ROW(id) 0
#define CV_DIV_ID(country,division) 0u
#else
#define CV_HAS_ROW(id) WorldManifest_IsDivisionCompetition(id)
#define CV_DIV_ID(country,division) WorldManifest_DivisionCompetition(country,division)
#endif
/* One resolver for native rows, manifest divisions and explicit aliases.
 * No guess based on a country/name or the old career slot. */
uint32_t ExpCeViewer_ResolveNative(uint8_t country,uint8_t type,uint8_t native_id,uint16_t division)
{
    uint32_t id=0u;
    if(World_Current()!=WORLD_2627)return 0u;
    if(type==0u && division<256u) {
        id=CV_DIV_ID(country,division);
        if(!id)id=ExpCe_LeagueCompetitionId(country,native_id,(uint8_t)division);
        const ExpCeDef *d=ExpCe_Definition(id);
        return d && d->world==WORLD_2627 && d->country==country?id:0u;
    }
    if(type!=1u && type!=2u)return 0u;
    for(uint32_t i=0u;i<ExpCe_DefinitionCount();++i) {
        const ExpCeDef *d=ExpCe_DefinitionAt(i);
        if(!d || d->world!=WORLD_2627 || d->country!=country ||
           d->viewer_native_id_plus_one!=(uint16_t)native_id+1u)continue;
        if(id && id!=d->id)return 0u;
        id=d->id;
    }
    return id;
}
/* A WORLD button that stands for a whole viewer_group: any member id + flag. */
#define CV_GROUP_ID 0x80000000u
static uint32_t cv_world_buttons(uint8_t country,uint32_t *ids,
                                  char (*names)[40],uint32_t cap)
{
    uint32_t i,n=0u;
    if(!ids || !names || World_Current()!=WORLD_2627)return 0u;
    for(i=0u;i<ExpCe_DefinitionCount() && n<cap;++i) {
        const ExpCeDef *d=ExpCe_DefinitionAt(i);
        if(!d || !d->viewer_button || d->country!=country || CV_HAS_ROW(d->id) ||
           d->world!=(uint16_t)World_Current())continue;
        if(d->viewer_group[0]) {   /* one row per group, where its first member is */
            uint32_t k;
            char g[40];
            snprintf(g,sizeof g,"%s",d->viewer_group);cv_upper(g);
            for(k=0u;k<n;++k)if((ids[k]&CV_GROUP_ID) && !strcmp(names[k],g))break;
            if(k<n)continue;
            ids[n]=d->id|CV_GROUP_ID;
            snprintf(names[n],40u,"%s",g);
        } else {
            ids[n]=d->id;
            snprintf(names[n],40u,"%s",d->name);
            cv_upper(names[n]);
        }
        ++n;
    }
    {
        if(ExpCe_HasRanking(country) && n<cap) {
            ids[n]=ExpCe_RankingDefinition(country)|0x40000000u;
            snprintf(names[n],40u,"%s",ExpCe_RankingButton(country));cv_upper(names[n]);
            ++n;
        }
    }
    return n;
}
static CvLine *cv_add(const char *left,const char *right,unsigned color)
{
    CvLine *l;
    if(!s_lines || s_n>=CV_MAX_LINES)return NULL;
    l=&s_lines[s_n++];
    memset(l,0,sizeof *l);
    snprintf(l->left,sizeof l->left,"%s",left?left:"");
    snprintf(l->right,sizeof l->right,"%s",right?right:"");
    cv_upper(l->left);cv_upper(l->right);
    l->color=(uint8_t)color;
    return l;
}
static int cv_begin(const char *title)
{
    if(!s_lines)s_lines=(CvLine *)malloc(CV_MAX_LINES*sizeof *s_lines);
    if(!s_lines)return 0;
    s_n=0u;s_page=0u;s_pick=-1;
    snprintf(s_title,sizeof s_title,"%.47s",title?title:"");
    cv_upper(s_title);
    return 1;
}
static const char *cv_club(ExpandedClubKey k,char *b,size_t n)
{
    const TeamFileEx *t;
    if(ExpCe_PlaceholderLabel(k,b,n))return b;   /* v00.13.357 e.g. "WINNER QF 2" */
    t=ExpandedUniversalCatalog_Roster(k);
    if(t)snprintf(b,n,"%.17s",(const char *)t->team.teamName);
    else snprintf(b,n,"CLUB %u:%u",(unsigned)(k.stable_club>>16),
                  (unsigned)(k.stable_club&0xffffu));
    return b;
}
static const char *cv_date(int32_t day,char *b,size_t n)
{
    ExpandedWorldDate d={0};
    if(ExpandedWorld_IndexToDate(day,&d))
        snprintf(b,n,"%02u/%02u",(unsigned)d.day,(unsigned)d.month);
    else snprintf(b,n,"--/--");
    return b;
}
static void cv_def_name(const ExpCeDef *d,char *out,size_t n)
{
    snprintf(out,n,"%s",d->name);
#ifndef EXP_CE_VIEWER_PURE
    if(d->origin==EXP_CE_ORIGIN_LEAGUE && d->country<80u) {
        const void *const *tab=(const void *const *)_competitionsTable[d->country];
        const Competition *c=tab && tab[0] && (uintptr_t)tab[0]>4096u &&
            (uintptr_t)tab[0]!=(uintptr_t)-1 && (uintptr_t)tab[0]!=(uintptr_t)-2?
            (const Competition *)tab[0]:NULL;
        const char *nm=c && c->type==0 && c->compId==d->comp_id?
            comp_name_at((Competition *)c,(size_t)d->division*2u):NULL;
        if(nm && *nm)snprintf(out,n,"%.39s",nm);
        else snprintf(out,n,"LEAGUE DIVISION %u",(unsigned)d->division+1u);
    }
#endif
}
#ifndef EXP_CE_VIEWER_PURE
static const char *cv_country_name(unsigned c,char *b,size_t n)
{
    if(c<80u && _countriesTable[c])
        snprintf(b,n,"%.28s",(const char *)_countriesTable[c]+1);
    else snprintf(b,n,"COUNTRY %u",c);
    return b;
}
#endif

/* ------------------------------------------------------------------ */
/* edition selection                                                    */
/* ------------------------------------------------------------------ */
static const ExpCeEdition *cv_pick_edition(uint32_t def_id)
{
    const ExpCeEdition *best=NULL;
    uint32_t i;
    for(i=0u;i<ExpCe_EditionCount();++i) {
        const ExpCeEdition *e=ExpCe_EditionAt(i);
        if(!e || e->def_id!=def_id)continue;
        if(!best) {best=e;continue;}
        if(e->state<EXP_CE_ED_ARCHIVED && best->state==EXP_CE_ED_ARCHIVED)
            best=e;
        else if(e->state<EXP_CE_ED_ARCHIVED &&
                best->state<EXP_CE_ED_ARCHIVED && e->year<best->year)
            best=e;
        else if(e->state==EXP_CE_ED_ARCHIVED &&
                best->state==EXP_CE_ED_ARCHIVED && e->year>best->year)
            best=e;
    }
    return best;
}
static void cv_edition_label(const ExpCeEdition *e,char *b,size_t n)
{
    ExpandedWorldDate d={0};
    if(e->expiry_day && ExpandedWorld_IndexToDate(e->expiry_day,&d) &&
       d.year>e->year)
        snprintf(b,n,"%u/%02u",(unsigned)e->year,(unsigned)(d.year%100u));
    else snprintf(b,n,"%u",(unsigned)e->year);
}

/* ------------------------------------------------------------------ */
/* content of one competition                                           */
/* ------------------------------------------------------------------ */
static int cv_fixture_cmp(const void *a,const void *b)
{
    const ExpandedUniversalFixture *x=&s_reg->fixtures[*(const uint32_t *)a];
    const ExpandedUniversalFixture *y=&s_reg->fixtures[*(const uint32_t *)b];
    if(x->key.tie!=y->key.tie)return x->key.tie<y->key.tie?-1:1;
    if(x->key.leg!=y->key.leg)return x->key.leg<y->key.leg?-1:1;
    return x->event_id<y->event_id?-1:x->event_id>y->event_id;
}
void ExpCeViewer_PhaseName(uint32_t def_id,unsigned phase,unsigned ties,char *b,size_t n)
{
    const ExpCeDef *d=ExpCe_Definition(def_id);
    const ExpCePhaseDef *ph;
    unsigned i;
    int late=0;
    if(!b || !n)return;
    if(!d){snprintf(b,n,"ROUND %u",phase+1u);return;}
    if(phase==EXP_CE_PLAYOUT_PHASE && ExpCe_PlayoutActive(d)){
        snprintf(b,n,"PLAY-OUT");return;
    }
    if(phase>=d->nphases){snprintf(b,n,"ROUND %u",phase+1u);return;}
    ph=&d->phases[phase];
    if(ph->name[0]){snprintf(b,n,"%s",ph->name);return;}
    if(ph->kind==EXP_CE_PHASE_TABLE){
        snprintf(b,n,"%s",ph->groups>1u?"GROUP STAGE":"LEAGUE STAGE");return;
    }
    /* A small qualifying round with late entry is not a quarter-final. */
    for(i=0u;i<d->nfirst;++i)if(d->first[i].join_phase>phase)late=1;
    for(i=0u;i<d->nsources;++i)if(d->sources[i].join_phase>phase)late=1;
    if(!ties || late || ph->parallel || d->ranked_groups ||
       (phase+1u<d->nphases && d->phases[phase+1u].kind!=EXP_CE_PHASE_KNOCKOUT))
        snprintf(b,n,"ROUND %u",phase+1u);
    else if(ties==1u && phase+1u==d->nphases)snprintf(b,n,"FINAL");
    else if(ties==2u && phase+2u==d->nphases)snprintf(b,n,"SEMI-FINALS");
    else if(ties==4u && phase+3u==d->nphases)snprintf(b,n,"QUARTER-FINALS");
    else if(ties>=2u)snprintf(b,n,"ROUND OF %u",ties*2u);
    else snprintf(b,n,"ROUND %u",phase+1u);
}
static unsigned cv_season_week(ExpandedWorldDate x)
{
    const ExpandedWorldDate s={(uint16_t)(x.month>=7u?x.year:x.year-1u),7u,1u};
    uint32_t w=1u;
    (void)ExpandedWorld_SeasonWeek(s,x,&w);
    return (unsigned)w;
}
static void cv_current_round(const ExpandedUniversalRegistry *r,const ExpCeEdition *ed,char *b,size_t n)
{
    unsigned ties=0u;
    if(!b || !n)return;
    b[0]=0;
    if(!ed){snprintf(b,n,"NOT AVAILABLE");return;}
    if(ed->block){snprintf(b,n,"BLOCKED");return;}
    if(ed->state>=EXP_CE_ED_COMPLETED){snprintf(b,n,"COMPLETED");return;}
    if(ed->state<EXP_CE_ED_SCHEDULED){snprintf(b,n,"NOT STARTED");return;}
    if(r)for(uint32_t i=0u;i<r->fixture_count;++i){
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        if(ExpandedEditionKey_Equal(f->key.edition,ed->key) &&
           EXP_CE_STAGE_PHASE(f->key.stage)==ed->phase && !f->key.leg && !f->key.replay)++ties;
    }
    ExpCeViewer_PhaseName(ed->def_id,ed->phase,ties,b,n);
}
void ExpCeViewer_CurrentRound(ExpandedEditionKey key,char *b,size_t n)
{cv_current_round(ExpandedUniversal_CarRegistry(),ExpCe_Edition(key),b,n);}
static void cv_result_text(const ExpandedFixtureLedgerEntry *e,
                           char *b,size_t n)
{
    if(!e || e->state!=EXP_FIXTURE_PLAYED){snprintf(b,n,"-");return;}
    snprintf(b,n,"%u-%u",(unsigned)e->score.home,(unsigned)e->score.away);
    if(e->score.flags&EXP_CE_SCORE_EXTRA_TIME)
        snprintf(b+strlen(b),n-strlen(b)," ET");
    if(e->score.flags&EXP_CE_SCORE_PENALTIES)
        snprintf(b+strlen(b),n-strlen(b)," P %u-%u",
                 (unsigned)e->score.penalties_home,
                 (unsigned)e->score.penalties_away);
}
static void cv_table(const ExpCeEdition *ed,uint32_t stage,
                     const char *head)
{
    ExpCeTableRules rules;
    ExpCeTableRow *rows;
    uint32_t used=0u,i;
    char nb[24];
    if(!ExpCe_TableRules(ed->key,stage,&rules))return;
    rows=(ExpCeTableRow *)calloc(EXP_CE_MAX_ENTRANTS,sizeof *rows);
    if(!rows)return;
    if(ExpCeTable_Compute(s_reg,ed->key,stage,&rules,
           ExpandedUniversalLive_ClubNameCompare,NULL,rows,
           EXP_CE_MAX_ENTRANTS,&used) && used) {
        CvLine *h=cv_add(head,"",CV_COLOR_HEAD);
        if(h){
            static const char *k[7]={"P","W","D","L","GF","GA","PT"};
            unsigned c;
            for(c=0;c<7u;++c)snprintf(h->col[c],sizeof h->col[c],"%s",k[c]);
            h->ncol=7u;
        }
        for(i=0u;i<used;++i) {
            char left[60];
            CvLine *l;
            snprintf(left,sizeof left,"%u %s",(unsigned)rows[i].rank,
                     cv_club(rows[i].club,nb,sizeof nb));
            l=cv_add(left,"",CV_COLOR_NORMAL);
            if(l){
                snprintf(l->col[0],8,"%u",(unsigned)rows[i].played);
                snprintf(l->col[1],8,"%u",(unsigned)rows[i].wins);
                snprintf(l->col[2],8,"%u",(unsigned)rows[i].draws);
                snprintf(l->col[3],8,"%u",(unsigned)rows[i].losses);
                snprintf(l->col[4],8,"%u",(unsigned)rows[i].goals_for);
                snprintf(l->col[5],8,"%u",(unsigned)rows[i].goals_against);
                snprintf(l->col[6],8,"%u",(unsigned)rows[i].points);
                l->ncol=7u;
            }
        }
    }
    free(rows);
}
static void cv_knockout(const ExpCeDef *d,const ExpCeEdition *ed,
                        uint32_t phase)
{
    uint32_t *idx,cnt=0u,i,ties=0u;
    const uint32_t stage=EXP_CE_STAGE(phase,EXP_CE_KO_GROUP);
    char hb[40];
    idx=(uint32_t *)malloc((size_t)(s_reg->fixture_count?s_reg->fixture_count:1u)*sizeof *idx);
    if(!idx)return;
    for(i=0u;i<s_reg->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&s_reg->fixtures[i];
        if(f->key.stage==stage &&
           ExpandedEditionKey_Equal(f->key.edition,ed->key)) {
            idx[cnt++]=i;
            if(f->key.leg==0u)++ties;
        }
    }
    if(!cnt){free(idx);return;}
    qsort(idx,cnt,sizeof *idx,cv_fixture_cmp);
    ExpCeViewer_PhaseName(d->id,phase,ties,hb,sizeof hb);
    cv_add(hb,"",CV_COLOR_HEAD);
    for(i=0u;i<cnt;++i) {
        const ExpandedUniversalFixture *f=&s_reg->fixtures[idx[i]];
        const ExpandedFixtureLedgerEntry *e=&s_reg->ledger.entries[idx[i]];
        char a[24],b[24],dt[12],left[60],rs[40];
        snprintf(left,sizeof left,"%s %s - %s",
                 cv_date(f->day_index,dt,sizeof dt),
                 cv_club(f->home,a,sizeof a),cv_club(f->away,b,sizeof b));
        cv_result_text(e,rs,sizeof rs);
        cv_add(left,rs,CV_COLOR_NORMAL);
        if(d->phases[phase].match.legs==2u && f->key.leg==1u) {
            ExpandedClubKey w={0},lo={0};
            if(ExpCeTie_Resolve(s_reg,ed->key,stage,f->key.tie,
                   &d->phases[phase].match,&w,&lo)==EXP_CE_TIE_DECIDED) {
                char nb[24],t[60];
                snprintf(t,sizeof t,"  ADVANCES: %s",
                         cv_club(w,nb,sizeof nb));
                cv_add(t,"",CV_COLOR_HEAD);
            }
        }
    }
    free(idx);
}
/* v00.13.342 (user 26/11/2026): an edition whose participants are not yet
 * confirmed lists every expected slot: the name of a club already certain
 * (LISTED with as many clubs as places) and, for the others, which club it
 * will be (league winner, 2nd place, cup winner ...). Read-only. */
static const char *cv_ordinal(uint32_t r,char *b,size_t n)
{
    if(r==1u)snprintf(b,n,"WINNER");
    else snprintf(b,n,"%u%s PLACE",(unsigned)r,
                  (r%10u==2u && r%100u!=12u)?"ND":(r%10u==3u && r%100u!=13u)?"RD":"TH");
    return b;
}
static uint32_t cv_expected_slots(const ExpCeDef *d,int list,uint32_t *known)
{
    uint32_t s,r,total=0u,nk=0u;
    char nm[48],o[24],t[72];
    for(s=0u;s<d->nsources;++s) {
        const ExpCeSourceSpec *x=&d->sources[s];
        const ExpCeDef *src=x->competition?ExpCe_Definition(x->competition):NULL;
        if(src)cv_def_name(src,nm,sizeof nm);
        else if((x->competition&0xffu)==1u)   /* league id: (country+1)<<24 | comp<<16 | (division+1)<<8 | 1 */
            snprintf(nm,sizeof nm,"LEAGUE DIVISION %u",(unsigned)((x->competition>>8)&0xffu));
        else snprintf(nm,sizeof nm,"COMPETITION");
        switch(x->source) {
        case EXP_CE_SRC_LISTED:
            for(r=0u;r<x->count;++r) {
                ++total;
                if(x->nclubs==x->count)++nk;
                if(!list)continue;
                if(x->nclubs==x->count) {
                    ExpandedClubKey k={d->world,x->clubs[r],EXP_PARTICIPANT_CLUB};
                    cv_add(cv_club(k,t,sizeof t),"",CV_COLOR_NORMAL);
                } else cv_add("QUALIFIER","",CV_COLOR_NORMAL);
            }
            break;
        case EXP_CE_SRC_LEAGUE_RANK:
            for(r=x->rank_from;r>=1u && r<=x->rank_to;++r) {
                ++total;
                if(!list)continue;
                snprintf(t,sizeof t,"%s %.30s",cv_ordinal(r,o,sizeof o),nm);
                cv_add(t,"",CV_COLOR_NORMAL);
            }
            break;
        case EXP_CE_SRC_CUP_WINNER:
        case EXP_CE_SRC_CUP_RUNNER_UP:
            ++total;
            if(!list)break;
            snprintf(t,sizeof t,"%s %.30s",x->source==EXP_CE_SRC_CUP_WINNER?"WINNER":"RUNNER-UP",nm);
            cv_add(t,"",CV_COLOR_NORMAL);
            break;
        default:
            break;
        }
    }
    if(known)*known=nk;
    return total;
}
/* an edition not drawn yet: first match day, season week (from 1 July, as the
 * career calendar) and the name of the opening round */
static void cv_first_match(const ExpCeDef *d,uint16_t year)
{
    int32_t day=0;
    ExpandedWorldDate x={0};
    char t[32],round[32];
    cv_add("COMPETITION NOT STARTED","",CV_COLOR_NORMAL);
    if(ExpCe_FirstMatchDay(d,year,&day) && ExpandedWorld_IndexToDate(day,&x))
        snprintf(t,sizeof t,"%02u/%02u/%04u (WEEK %02u)",(unsigned)x.day,
                 (unsigned)x.month,(unsigned)x.year,cv_season_week(x));
    else {cv_add("START DATE UNAVAILABLE","",CV_COLOR_NORMAL);return;}
    cv_add("BEGINS ON",t,CV_COLOR_NORMAL);
    if(d->type!=0u || d->nphases>1u) {
        ExpCeViewer_PhaseName(d->id,0u,0u,round,sizeof round);
        cv_add("FIRST ROUND",round,CV_COLOR_NORMAL);
    }
}
/* 16/12/2026 (user): a round not played yet. With fixed positions (the draw is known, the clubs are not) show the
 * positional ties; with a draw still to come show "DRAWING ON": the day after the last match before it. */
static void cv_position(const uint8_t *x,char *b,size_t n)
{
    if(x[0]==1u)snprintf(b,n,"RANK %u",(unsigned)x[1]);
    else if(x[0]==2u || x[0]==3u)snprintf(b,n,"%s R%u M%u",x[0]==2u?"WINNER":"LOSER",(unsigned)x[1]+1u,(unsigned)x[2]);
    else if(x[0]==4u)snprintf(b,n,"GROUP %c %u",(char)('A'+(x[1]?x[1]-1u:0u)),(unsigned)x[2]);
    else if(x[0]==5u)snprintf(b,n,"BEST THIRD");
    else if(x[0]==6u)snprintf(b,n,"SEED %u",(unsigned)x[1]);
    else if(x[0]==9u)snprintf(b,n,"QUALIFIER %u",(unsigned)x[1]);
    else if(x[0]==10u)snprintf(b,n,"OVERALL %u",(unsigned)x[1]);
    else snprintf(b,n,"TO BE DECIDED");
}
static void cv_coming_round(const ExpCeDef *d,const ExpCeEdition *ed,uint32_t p)
{
    const ExpCePhaseDef *ph=&d->phases[p];
    char name[32];
    int32_t last=0;
    ExpandedWorldDate day={0};
    ExpCeViewer_PhaseName(d->id,p,(unsigned)ph->nties,name,sizeof name);
    if(ph->pairing==EXP_CE_PAIR_SOURCES && ph->nties) {
        cv_add(name,"",CV_COLOR_HEAD);
        {   /* user 16/12/2026: a fixed bracket has no draw; the date shown is the one its clubs are put in: the
             * day after the round before it, or the start of the edition when nothing comes before */
            int32_t in=ed->key.start_day,prev=0;
            for(uint32_t i=0u;s_reg && i<s_reg->fixture_count;++i) {
                const ExpandedUniversalFixture *f=&s_reg->fixtures[i];
                if(p && ExpandedEditionKey_Equal(f->key.edition,ed->key) &&
                   EXP_CE_STAGE_PHASE(f->key.stage)==p-1u && f->day_index>prev)prev=f->day_index;
            }
            if(prev)in=prev+1;
            if(ph->draw_day && ed->year==d->first_year)in=ph->draw_day;
            if((!p || prev || ph->draw_day) && ExpandedWorld_IndexToDate(in,&day)) {
                char when[16];
                snprintf(when,sizeof when,"%02u/%02u/%04u",(unsigned)day.day,(unsigned)day.month,(unsigned)day.year);
                cv_add("DRAWING ON",when,CV_COLOR_NORMAL);
            }
        }
        for(uint32_t t=0u;t<ph->nties;++t) {
            char a[24],b[24],line[52];
            cv_position(ph->tsrc[t][0],a,sizeof a);
            cv_position(ph->tsrc[t][1],b,sizeof b);
            snprintf(line,sizeof line,"%s V %s",a,b);
            cv_add(line,"",CV_COLOR_NORMAL);
        }
        return;
    }
    if(ph->draw_day && ed->year==d->first_year && ExpandedWorld_IndexToDate(ph->draw_day,&day)) {
        char known[16];                    /* the official draw date, where the definition has it */
        snprintf(known,sizeof known,"%02u/%02u/%04u",(unsigned)day.day,(unsigned)day.month,(unsigned)day.year);
        cv_add(name,"",CV_COLOR_HEAD);
        cv_add("DRAWING ON",known,CV_COLOR_NORMAL);
        return;
    }
    if(!p)return;                          /* the first round is announced by "BEGINS ON" */
    for(uint32_t i=0u;i<s_reg->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&s_reg->fixtures[i];
        if(ExpandedEditionKey_Equal(f->key.edition,ed->key) && EXP_CE_STAGE_PHASE(f->key.stage)<p &&
           f->day_index>last)last=f->day_index;
    }
    if(last && ExpandedWorld_IndexToDate(last+1,&day)) {
        char when[16];
        snprintf(when,sizeof when,"%02u/%02u/%04u",(unsigned)day.day,(unsigned)day.month,(unsigned)day.year);
        cv_add(name,"",CV_COLOR_HEAD);
        cv_add("DRAWING ON",when,CV_COLOR_NORMAL);
    }
}
static void cv_build_view(const ExpCeDef *d,const ExpCeEdition *ed)
{
    char nm[48],lab[16],t[64],nb[24];
    uint32_t i,p;
    int32_t first=0,last=0;
    uint32_t fixtures=0u;
    cv_def_name(d,nm,sizeof nm);
    if(ed){
        cv_edition_label(ed,lab,sizeof lab);
        snprintf(t,sizeof t,"%s %s",nm,lab);
    } else snprintf(t,sizeof t,"%s",nm);
    if(!cv_begin(t)){s_n=0u;return;}
    if(!ed){
        cv_add("COMPETITION NOT STARTED","",CV_COLOR_NORMAL);
        cv_add("START DATE UNAVAILABLE","",CV_COLOR_NORMAL);
        if(d->missing[0])cv_add("DEFINITION DATA",d->missing,CV_COLOR_NORMAL);
        return;
    }
    for(i=0u;i<s_reg->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&s_reg->fixtures[i];
        if(!ExpandedEditionKey_Equal(f->key.edition,ed->key))continue;
        if(!fixtures || f->day_index<first)first=f->day_index;
        if(!fixtures || f->day_index>last)last=f->day_index;
        ++fixtures;
    }
    {
        char s[32];
        snprintf(s,sizeof s,"%s",ed->block?"BLOCKED":ExpCe_StateName(ed->state));
        cv_add("STATUS",s,CV_COLOR_NORMAL);
        if(ed->block && ed->why[0])cv_add("BLOCK REASON",ed->why,CV_COLOR_NORMAL);
        if(d->type!=0u || d->nphases>1u){
            cv_current_round(s_reg,ed,s,sizeof s);
            cv_add(ed->state==EXP_CE_ED_SCHEDULED?"NEXT ROUND":"CURRENT ROUND",s,CV_COLOR_NORMAL);
        }
        if(!ed->nentrants && d->nsources)
        {   uint32_t nk=0u;
            const uint32_t tot=cv_expected_slots(d,0,&nk);
            snprintf(s,sizeof s,"%u OF %u",(unsigned)nk,(unsigned)tot);
        }
        else snprintf(s,sizeof s,"%u",(unsigned)ed->nentrants);
        cv_add("PARTICIPANTS",s,CV_COLOR_NORMAL);
        if(fixtures){
            char a[12],b[12];
            snprintf(s,sizeof s,"%s - %s",cv_date(first,a,sizeof a),
                     cv_date(last,b,sizeof b));
            cv_add("MATCH DATES",s,CV_COLOR_NORMAL);
        } else if(!ed->block && ed->state<EXP_CE_ED_COMPLETED)cv_first_match(d,ed->year);
    }
    if(ed->nfinal>=1u) {
        ExpandedClubKey k=ed->entrants[0].club;
        k.stable_club=ed->final_order[0];
        cv_add("WINNER",cv_club(k,nb,sizeof nb),CV_COLOR_HEAD);
        if(ed->nfinal>=2u){
            k.stable_club=ed->final_order[1];
            cv_add("RUNNER-UP",cv_club(k,nb,sizeof nb),CV_COLOR_NORMAL);
        }
    }
    for(p=0u;p<d->nphases;++p) {
        const ExpCePhaseDef *ph=&d->phases[p];
        uint32_t started=0u;
        for(i=0u;i<s_reg->fixture_count;++i)
            if(EXP_CE_STAGE_PHASE(s_reg->fixtures[i].key.stage)==p &&
               ExpandedEditionKey_Equal(s_reg->fixtures[i].key.edition,ed->key))
                {++started;break;}
        if(ph->kind==EXP_CE_PHASE_TABLE) {
            uint32_t g;
            if(!started)continue;
            for(g=1u;g<=ph->groups;++g) {
                char head[40];
                if(ph->groups>1u && ph->group_label[g-1u][0])
                    snprintf(head,sizeof head,"GROUP %s",ph->group_label[g-1u]);
                else if(ph->groups>1u)snprintf(head,sizeof head,"GROUP %u",(unsigned)g);
                else snprintf(head,sizeof head,"%s",d->nphases>1u?"TABLE":"STANDINGS");
                cv_table(ed,EXP_CE_STAGE(p,g),head);
            }
        } else if(ph->kind==EXP_CE_PHASE_KNOCKOUT) {
            if(started)cv_knockout(d,ed,p);
            else if(!ed->block && ed->state<EXP_CE_ED_COMPLETED)
                cv_coming_round(d,ed,p);
        }
    }
    /* v00.13.355 overall ranking across the groups (art. 19 type) and the
     * final ranking of the whole edition, both read from the CE */
    if(d->ninterim_tiers && ed->state<EXP_CE_ED_COMPLETED && ed->nfinal==0u) {
        ExpandedClubKey *ir=(ExpandedClubKey *)calloc(EXP_CE_MAX_ENTRANTS,sizeof *ir);
        uint32_t ni=0u;
#ifdef EXP_CE_VIEWER_PURE
        const ExpCeHost *host=NULL;
#else
        extern const ExpCeHost *ExpandedUniversalLive_EngineHost(void);
        const ExpCeHost *host=ExpandedUniversalLive_EngineHost();
#endif
        if(ir && ExpCe_InterimRanking(s_reg,host,ed->key,ir,EXP_CE_MAX_ENTRANTS,&ni) && ni) {
            cv_add("OVERALL RANKING","",CV_COLOR_HEAD);
            for(i=0u;i<ni;++i) {
                char left[60];
                snprintf(left,sizeof left,"%u %s",(unsigned)(i+1u),cv_club(ir[i],nb,sizeof nb));
                cv_add(left,"",CV_COLOR_NORMAL);
            }
        }
        free(ir);
    }
    if(d->nbuckets && ed->nfinal>2u) {
        cv_add("FINAL RANKING","",CV_COLOR_HEAD);
        for(i=0u;i<ed->nfinal;++i) {
            char left[60];
            ExpandedClubKey k=ed->entrants[0].club;
            k.stable_club=ed->final_order[i];
            snprintf(left,sizeof left,"%u %s",(unsigned)(i+1u),cv_club(k,nb,sizeof nb));
            cv_add(left,"",CV_COLOR_NORMAL);
        }
    }
    if(!fixtures && ed->nentrants) {
        cv_add("PARTICIPANTS","",CV_COLOR_HEAD);
        for(i=0u;i<ed->nentrants;++i)
            cv_add(cv_club(ed->entrants[i].club,nb,sizeof nb),"",CV_COLOR_NORMAL);
    } else if(!fixtures && d->nsources && cv_expected_slots(d,0,NULL)) {
        cv_add("EXPECTED PARTICIPANTS","",CV_COLOR_HEAD);
        (void)cv_expected_slots(d,1,NULL);
    } else if(!fixtures)
        cv_add("PARTICIPANTS NOT YET DETERMINED","",CV_COLOR_NORMAL);
    /* roll of honour: archived editions of this competition */
    {
        uint32_t ny=0u,j;
        const ExpCeEdition *arch[64];
        for(i=0u;i<ExpCe_EditionCount() && ny<64u;++i) {
            const ExpCeEdition *e=ExpCe_EditionAt(i);
            const ExpCeDef *ed2=e?ExpCe_Definition(e->def_id):NULL;
            const uint32_t fam=d->family?d->family:d->id;
            if(e && ed2 && (ed2->id==d->id || (ed2->family?ed2->family:ed2->id)==fam) &&   /* v00.13.358 profiles */
               e->state==EXP_CE_ED_ARCHIVED &&
               e->nfinal>=1u){arch[ny]=e;++ny;}
        }
        if(ny){
            cv_add("ROLL OF HONOUR","",CV_COLOR_HEAD);
            for(j=ny;j>0u;--j){
                const ExpCeEdition *e=arch[j-1u];
                char l2[60],rn[24];
                ExpandedClubKey k=e->entrants[0].club,k2=k;
                char lb[16];
                k.stable_club=e->final_order[0];
                k2.stable_club=e->nfinal>1u?e->final_order[1]:0u;
                cv_edition_label(e,lb,sizeof lb);
                snprintf(l2,sizeof l2,"%s %s",lb,cv_club(k,nb,sizeof nb));
                cv_add(l2,e->nfinal>1u?cv_club(k2,rn,sizeof rn):"",CV_COLOR_NORMAL);
            }
        }
    }
}

#ifndef EXP_CE_VIEWER_PURE
/* 04/12/2026 (user rule, every competition): the competition's own page has a button for whatever else
 * decides it: qualifying cups of a cup, promotion play-offs of a league. Read-only. */
static uint32_t cv_add_related(const ExpCeDef **out,uint32_t n,uint32_t cap,uint32_t id)
{
    const ExpCeDef *q=ExpCe_Definition(id);
    uint32_t i;
    if(!q || n>=cap)return n;
    for(i=0u;i<n;++i)if(out[i]==q)return n;
    out[n]=q;
    return n+1u;
}
static uint32_t cv_qualifiers(const ExpCeDef *d,const ExpCeDef **out,uint32_t cap)
{
    uint32_t i,j,n=0u;
    if(!d)return 0u;
    if(d->origin==EXP_CE_ORIGIN_LEAGUE) {
        const ExpCeDef *top=ExpCe_Definition(ExpCe_LeagueCompetitionId(d->country,d->comp_id,0u));
        if(!top)return 0u;
        {   /* the promotion play-off between two divisions played by area */
            extern uint32_t ExpCe_AreaPlayoff(uint32_t);
            const uint32_t po=ExpCe_AreaPlayoff(top->id);
            if(po)return cv_add_related(out,0u,cap,po);
        }
        if(!top->xch_nbr)return 0u;
        for(i=0u;i<2u;++i) {
            const ExpCeDef *b=ExpCe_Definition(top->xch_br[i]);
            int mine=d==top;
            for(j=0u;b && j<b->regional_rank_n;++j)if(b->regional_rank_leagues[j]==d->id)mine=1;
            if(mine)n=cv_add_related(out,n,cap,top->xch_br[i]);
        }
        if(n)n=cv_add_related(out,n,cap,top->xch_po);
        return n;
    }
    for(i=0u;i<d->nsources;++i) {
        const ExpCeSourceSpec *sp=&d->sources[i];
        const ExpCeDef *q;
        if(sp->source!=EXP_CE_SRC_CUP_WINNER || !sp->rank_from)continue;
        q=ExpCe_Definition(sp->competition);
        if(q && q->type==1u && !q->viewer_button)n=cv_add_related(out,n,cap,sp->competition);
    }
    return n;
}
int ExpCeViewer_HasQualifiers(uint32_t def_id)
{
    const ExpCeDef *q[1];
    return cv_qualifiers(ExpCe_Definition(def_id),q,1u)!=0u;
}
static void cv_build_qualifiers(const ExpCeDef *d)
{
    const ExpCeDef *q[EXP_CE_MAX_SOURCES];
    const uint32_t n=cv_qualifiers(d,q,EXP_CE_MAX_SOURCES);
    char t[64],nm[48];
    uint32_t i,j,p;
    cv_def_name(d,nm,sizeof nm);
    snprintf(t,sizeof t,"%.40s %s",nm,d->origin==EXP_CE_ORIGIN_LEAGUE?"PLAY-OFFS":"QUALIFYING");
    cv_begin(t);
    for(i=0u;i<n;++i) {
        const ExpCeEdition *played=NULL,*next=NULL;
        for(j=0u;j<ExpCe_EditionCount();++j) {
            const ExpCeEdition *e=ExpCe_EditionAt(j);
            uint32_t f;
            if(!e || e->def_id!=q[i]->id)continue;
            for(f=0u;f<s_reg->fixture_count;++f)
                if(ExpandedEditionKey_Equal(s_reg->fixtures[f].key.edition,e->key))break;
            if(f<s_reg->fixture_count) {
                if(!played || e->year>played->year)played=e;
            } else if(e->state<EXP_CE_ED_COMPLETED && (!next || e->year<next->year))next=e;
        }
        cv_def_name(q[i],nm,sizeof nm);
        cv_add(nm,"",CV_COLOR_HEAD);
        if(played) {
            snprintf(t,sizeof t,"%u",(unsigned)played->year);
            cv_add(t,"",CV_COLOR_NORMAL);
            for(p=0u;p<q[i]->nphases;++p)cv_knockout(q[i],played,p);
        }
        if(next && (!played || next->year>played->year))cv_first_match(q[i],next->year);
        else if(played && played->state>=EXP_CE_ED_COMPLETED)
            cv_first_match(q[i],(uint16_t)(played->year+1u));
        else if(!played)cv_first_match(q[i],q[i]->first_year);
    }
}

/* ------------------------------------------------------------------ */
/* menu                                                                 */
/* ------------------------------------------------------------------ */
static void cv_set_entry_nav(unsigned e,int l,int r,int u,int d)
{
    _menuEntries[e].leftEntry=(int8_t)l;_menuEntries[e].rightEntry=(int8_t)r;
    _menuEntries[e].upEntry=(int8_t)u;_menuEntries[e].downEntry=(int8_t)d;
}
static unsigned cv_entry_index(const MenuEntry *e)
{
    return (unsigned)(((const uint8_t *)e-(const uint8_t *)_menuEntries)/
                      MENUENTRY_STRIDE);
}
static void cv_apply_page(void)
{
    unsigned r,sel[CV_ROWS],nsel=0u;
    const uint32_t base=s_page*CV_ROWS;
    int pageVisible;
    s_pages=s_n?(s_n+CV_ROWS-1u)/CV_ROWS:1u;
    if(s_page>=s_pages)s_page=s_pages-1u;
    pageVisible=s_pages>1u;
    for(r=0u;r<CV_ROWS;++r) {
        MenuEntry *e=&_menuEntries[CV_FIRST_ROW+r];
        const uint32_t li=s_page*CV_ROWS+r;
        const int has=li<s_n;
        e->isInvisible=has?0:1;
        e->isDisabled=(has && s_listMode && s_lines[li].sel)?0:1;
        if(!e->isDisabled)sel[nsel++]=CV_FIRST_ROW+r;
        (void)base;
    }
    snprintf(s_pageText,sizeof s_pageText,"NEXT PAGE %u/%u",
             (unsigned)s_page+1u,(unsigned)s_pages);
    _menuEntries[0].fg=(uintptr_t)s_title;
    _menuEntries[CV_PAGE_BTN].fg=(uintptr_t)s_pageText;
    _menuEntries[CV_PAGE_BTN].isInvisible=pageVisible?0:1;
    _menuEntries[CV_PAGE_BTN].isDisabled=pageVisible?0:1;
    {
        static char backText[]="BACK";
        _menuEntries[CV_BACK_BTN].fg=(uintptr_t)backText;
    }
    {
        const int pg=pageVisible?(int)CV_PAGE_BTN:(int)CV_BACK_BTN;
        const int first=nsel?(int)sel[0]:pg;
        const int lastRow=nsel?(int)sel[nsel-1u]:(int)CV_BACK_BTN;
        unsigned k;
        for(k=0u;k<nsel;++k)
            cv_set_entry_nav(sel[k],(int)sel[k],(int)sel[k],
                k?(int)sel[k-1u]:(int)CV_BACK_BTN,
                k+1u<nsel?(int)sel[k+1u]:pg);
        cv_set_entry_nav(CV_PAGE_BTN,CV_BACK_BTN,CV_BACK_BTN,lastRow,first==pg?CV_BACK_BTN:first);
        cv_set_entry_nav(CV_BACK_BTN,pageVisible?(int)CV_PAGE_BTN:(int)CV_BACK_BTN,
                         pageVisible?(int)CV_PAGE_BTN:(int)CV_BACK_BTN,
                         pageVisible?(int)CV_PAGE_BTN:lastRow,first);
        SetCurrentEntry((uint16_t)(nsel?sel[0]:CV_BACK_BTN));
    }
}
static void ceViewer_OnInit(void)
{
    cv_apply_page();
}
static void ceViewer_row_AfterDraw(MenuEntry *e)
{
    const unsigned idx=cv_entry_index(e);
    const uint32_t li=s_page*CV_ROWS+(idx-CV_FIRST_ROW);
    const CvLine *l;
    uint8_t *ct=(uint8_t *)_charTables[0];
    int x,right;
    if(idx<CV_FIRST_ROW || idx>=CV_FIRST_ROW+CV_ROWS || li>=s_n)return;
    l=&s_lines[li];
    x=(int)e->x+4;right=(int)e->x+(int)e->dwWidth-4;
    if(l->ncol) {
        unsigned c;
        int cx=right;
        for(c=l->ncol;c>0u;--c){
            DrawMenuTextRightAligned((uint16_t)cx,(uint16_t)(e->y+2),l->color,
                                     (uint8_t *)l->col[c-1u],ct);
            cx-=24;
        }
        right=cx;
    }
    if(l->right[0]) {
        char fit[sizeof l->right];
        snprintf(fit,sizeof fit,"%s",l->right);
        size_t n=strlen(fit);
        while(n && (int)GetTextWidth((uint8_t *)fit,ct)>right-x)
            fit[--n]=0;
        if(n) {
            DrawMenuTextRightAligned((uint16_t)right,(uint16_t)(e->y+2),l->color,
                                     (uint8_t *)fit,ct);
            right-=(int)GetTextWidth((uint8_t *)fit,ct)+8;
        }
    }
    if(l->left[0]) {
        char fit[60];
        size_t n;
        snprintf(fit,sizeof fit,"%s",l->left);
        n=strlen(fit);
        while(n && x+(int)GetTextWidth((uint8_t *)fit,ct)>right) {
            fit[--n]=0;
        }
        if(n)DrawMenuText((uint16_t)x,(uint16_t)(e->y+2),l->color,(uint8_t *)fit,ct);
    }
}
static void ceViewer_row_OnSelect(void)
{
    const Menu *m=(const Menu *)_currentMenu;
    const unsigned idx=cv_entry_index((const MenuEntry *)m->selectedEntry);
    const uint32_t li=s_page*CV_ROWS+(idx-CV_FIRST_ROW);
    if(idx<CV_FIRST_ROW || idx>=CV_FIRST_ROW+CV_ROWS || li>=s_n ||
       !s_listMode || !s_lines[li].sel)return;
    s_pick=(int32_t)s_lines[li].arg;
    SetExitMenuFlag();
}
static void ceViewer_page_OnSelect(void)
{
    s_page=(s_page+1u>=s_pages)?0u:s_page+1u;
    cv_apply_page();
    DrawMenu();
}
static void ceViewer_back_OnSelect(void)
{
    s_pick=-1;
    SetExitMenuFlag();
}
#define CV_HANDLER(fn) { #fn, (void *)fn, SYM_FUNC }
static const MenuSymbol k_cvHandlers[]={
    CV_HANDLER(ceViewer_OnInit),CV_HANDLER(ceViewer_row_AfterDraw),
    CV_HANDLER(ceViewer_row_OnSelect),CV_HANDLER(ceViewer_page_OnSelect),
    CV_HANDLER(ceViewer_back_OnSelect),
};
static int cv_show(void)
{
    static int registered;
    uint8_t *menu;
    if(!registered){
        registered=1;
        MenuJson_RegisterSymbols(k_cvHandlers,
            (int)(sizeof k_cvHandlers/sizeof k_cvHandlers[0]));
    }
    menu=MenuJson_Load("openswos/ceViewerMenu");
    if(!menu){
        static uint8_t msg[]="CE VIEWER MENU FILE MISSING";
        fprintf(stderr,"[ce-viewer] data_json/menus/openswos/ceViewerMenu.json "
                       "cannot be loaded\n");
        ShowErrorMenu(msg);
        return 0;
    }
    uint8_t *saved=s_cvMenu;
    s_cvMenu=menu;
    ShowMenu(menu);
    s_cvMenu=saved;
    return 1;
}

int ExpCeViewer_OpenQualifiers(uint32_t def_id)
{
    const ExpCeDef *d=ExpCe_Definition(def_id);
    if(!d || !ExpCeViewer_Active() || !ExpCeViewer_HasQualifiers(def_id))return 0;
    s_reg=ExpandedUniversal_CarRegistry();
    if(!s_reg)return 0;
    cv_build_qualifiers(d);
    s_listMode=0;s_pick=-1;
    return cv_show();
}

/* ------------------------------------------------------------------ */
/* entry points (the OG menus only add ONE button, nothing else changes) */
/* ------------------------------------------------------------------ */
/* Extended RULES is a read-only projection of the selected CE edition.
 * Provisional text page: no OG rule conversion, no fixture or CAR writer.
 * Call only from a native modal; the generic viewer shares this line buffer. */
static void cv_rule_u(const char *label,unsigned value)
{
    char t[16];
    snprintf(t,sizeof t,"%u",value);
    cv_add(label,t,CV_COLOR_NORMAL);
}
static void cv_rule_bool(const char *label,unsigned value)
{
    cv_add(label,value?"YES":"NO",CV_COLOR_NORMAL);
}
static const char *cv_rule_provenance(unsigned p)
{
    switch(p) {
        case EXP_CE_PROV_OG_NATIVE:return "OG NATIVE";
        case EXP_CE_PROV_JSON_VERIFIED:return "JSON VERIFIED";
        case EXP_CE_PROV_JSON_TEMPLATE:return "GAME TEMPLATE";
        default:return "DATA UNAVAILABLE";
    }
}
static void cv_rule_date(const char *label,int32_t index)
{
    ExpandedWorldDate date={0};
    char t[24];
    if(!ExpandedWorld_IndexToDate(index,&date)) {
        cv_add(label,"DATE UNAVAILABLE",CV_COLOR_NORMAL);return;
    }
    snprintf(t,sizeof t,"%02u/%02u/%04u",(unsigned)date.day,
             (unsigned)date.month,(unsigned)date.year);
    cv_add(label,t,CV_COLOR_NORMAL);
}
static void cv_rule_weekdays(const char *label,unsigned mask)
{
    static const char *const names[]={"MON","TUE","WED","THU","FRI","SAT","SUN"};
    char t[32];size_t pos=0u;
    t[0]=0;
    for(unsigned i=0u;i<7u;++i)if(mask&(1u<<i)) {
        if(pos)t[pos++]=' ';
        memcpy(t+pos,names[i],3u);pos+=3u;t[pos]=0;
    }
    cv_add(label,pos?t:"NONE",CV_COLOR_NORMAL);
}
static void cv_rule_phase(const ExpCePhaseDef *p,const char *heading)
{
    static const char *const ties[]={
        "END","POINTS","GOAL DIFFERENCE","GOALS FOR","WINS","AWAY GOALS FOR",
        "HEAD TO HEAD POINTS","HEAD TO HEAD GOAL DIFF","HEAD TO HEAD GOALS",
        "HEAD TO HEAD AWAY GOALS","NAME","DRAW",
        "HEAD TO HEAD AGAIN","AWAY WINS","DISCIPLINE","ACCESS LIST",
        "OPPONENTS POINTS","OPPONENTS GOAL DIFF","OPPONENTS GOALS","FIFA RANKING",
        "PENALTIES","OVERALL RANKING","HEAD TO HEAD GOAL DIFF",
        "FEWEST RED CARDS","FEWEST YELLOW CARDS","FEWEST GOALS AGAINST",
        "HEAD TO HEAD (TWO CLUBS)"
    };
    char t[48],l[40];
    cv_add(heading,p->kind==EXP_CE_PHASE_TABLE?"TABLE":
           p->kind==EXP_CE_PHASE_KNOCKOUT?"KNOCKOUT":"UNKNOWN",CV_COLOR_HEAD);
    if(p->missing[0] || !p->match.provenance ||
       (p->kind==EXP_CE_PHASE_TABLE && !p->table.provenance)) {
        cv_add("PHASE RULES","NO DATA",CV_COLOR_NORMAL);return;
    }
    if(p->kind==EXP_CE_PHASE_TABLE) {
        snprintf(t,sizeof t,"%u / %u",(unsigned)p->groups,(unsigned)p->meetings);
        cv_add("GROUPS / MEETINGS",t,CV_COLOR_NORMAL);
        snprintf(t,sizeof t,"%u / %u / %u",(unsigned)p->table.win,
                 (unsigned)p->table.draw,(unsigned)p->table.loss);
        cv_add("POINTS W / D / L",t,CV_COLOR_NORMAL);
        if(p->table.draw_penalties) {
            snprintf(t,sizeof t,"%u / %u",(unsigned)p->table.draw_pen_win,
                     (unsigned)p->table.draw_pen_loss);
            cv_add("SHOOTOUT POINTS W / L",t,CV_COLOR_NORMAL);
        }
        if(p->qualify) {
            snprintf(t,sizeof t,"%u - %u",(unsigned)(p->qualify_from?p->qualify_from:1u),
                     (unsigned)p->qualify);
            cv_add("QUALIFYING RANKS PER GROUP",t,CV_COLOR_NORMAL);
        }
        cv_add("TABLE RULES SOURCE",cv_rule_provenance(p->table.provenance),CV_COLOR_NORMAL);
        for(unsigned i=0u;i<p->table.ntb && i<EXP_CE_MAX_TIEBREAK;++i) {
            const unsigned k=p->table.tiebreak[i];
            snprintf(l,sizeof l,"TIE BREAK %u",i+1u);
            cv_add(l,k<sizeof ties/sizeof ties[0]?ties[k]:"UNKNOWN",CV_COLOR_NORMAL);
        }
    } else if(p->kind==EXP_CE_PHASE_KNOCKOUT) {
        snprintf(t,sizeof t,"%u / %u / %s",(unsigned)p->match.legs,
                 (unsigned)p->byes,p->match.needs_winner?"YES":"NO");
        cv_add("LEGS / BYES / WINNER REQUIRED",t,CV_COLOR_NORMAL);
        snprintf(t,sizeof t,"%s / %s / %s",p->match.extra_time?"YES":"NO",
                 p->match.penalties?"YES":"NO",p->match.away_goals?"YES":"NO");
        cv_add("EXTRA TIME / PENS / AWAY GOALS",t,CV_COLOR_NORMAL);
        if(p->match.rank_tiebreak)
            cv_add("REGULAR RANK TIE BREAK",p->match.rank_tiebreak==2u?
                   "UNLESS LEVEL ON POINTS":p->match.rank_tiebreak==3u?"LEVEL ON POINTS":
                   p->match.rank_tiebreak==4u?"SEASON TOTAL":"YES",CV_COLOR_NORMAL);
    }
    cv_add("MATCH RULES SOURCE",cv_rule_provenance(p->match.provenance),CV_COLOR_NORMAL);
    snprintf(t,sizeof t,"%u FROM %u",(unsigned)p->match.subs,
             (unsigned)p->match.bench);
    cv_add("SUBSTITUTIONS",t,CV_COLOR_NORMAL);
    if(p->match.windows)
        snprintf(t,sizeof t,"%u / %s",(unsigned)p->match.windows,
                 p->match.halftime_free?"YES":"NO");
    else snprintf(t,sizeof t,"UNLIMITED / %s",p->match.halftime_free?"YES":"NO");
    cv_add("WINDOWS / HALF TIME FREE",t,CV_COLOR_NORMAL);
    if(p->match.extra_time || p->match.et_extra_subs || p->match.et_extra_windows) {
        snprintf(t,sizeof t,"%u / %u",(unsigned)p->match.et_extra_subs,
                 (unsigned)p->match.et_extra_windows);
        cv_add("ET EXTRA SUBS / WINDOWS",t,CV_COLOR_NORMAL);
    }
    if(p->has_window) {
        const ExpCeWindow *w=&p->window;
        snprintf(t,sizeof t,"%02u/%02u - %02u/%02u (+%uY)",
                 (unsigned)w->first_d,(unsigned)w->first_m,
                 (unsigned)w->last_d,(unsigned)w->last_m,
                 (unsigned)w->last_year_offset);
        cv_add("CALENDAR TEMPLATE",t,CV_COLOR_NORMAL);
        cv_rule_weekdays("GAME DAYS",w->weekdays);
        cv_rule_weekdays("EXTRA GAME DAYS",w->extra_weekdays);
        cv_rule_u("REST DAYS",w->rest);
        for(unsigned i=0u;i<w->nbreaks && i<EXP_CE_MAX_BREAKS;++i) {
            snprintf(t,sizeof t,"%02u/%02u - %02u/%02u",
                     (unsigned)w->breaks[i][1],(unsigned)w->breaks[i][0],
                     (unsigned)w->breaks[i][3],(unsigned)w->breaks[i][2]);
            cv_add("CALENDAR BREAK",t,CV_COLOR_NORMAL);
        }
    }
    if(p->nrel) {
        size_t used=0u;
        t[0]=0;
        for(unsigned i=0u;i<p->nrel && i<sizeof p->rel/sizeof p->rel[0];++i) {
            int n=snprintf(t+used,sizeof t-used,"%s%u",i?"/":"",(unsigned)p->rel[i]);
            if(n<0 || (size_t)n>=sizeof t-used)break;
            used+=(size_t)n;
        }
        snprintf(l,sizeof l,"DAY OFFSETS FROM PHASE INDEX %u",(unsigned)p->rel_anchor);
        cv_add(l,t,CV_COLOR_NORMAL);
    }
}
int ExpCeViewer_OpenRules(ExpandedEditionKey key)
{
    const ExpCeEdition *e;
    const ExpCeDef *d;
    char title[48],label[40],value[40];
    uint32_t count=0u;
    int32_t first=0,last=0;
    if(!ExpCeViewer_Active())return 0;
    s_reg=ExpandedUniversal_CarRegistry();
    if(!s_reg || s_reg->recovery_required || key.competition.world!=s_reg->world)return 0;
    e=ExpCe_Edition(key);
    d=ExpCe_Definition(key.competition.stable_competition);
    if(!d || d->world!=key.competition.world)return 0;
    snprintf(title,sizeof title,"RULES %.39s",d->name);
    if(!cv_begin(title))return 0;
    s_listMode=0;
    if(!e || !ExpandedEditionKey_Equal(e->key,key) || e->def_id!=d->id) {
        cv_add("EDITION RULES","NO DATA",CV_COLOR_HEAD);
        return cv_show();
    }
    cv_rule_u("EDITION YEAR",e->year);
    cv_rule_date("EDITION START",key.start_day);
    cv_add("EDITION STATE",ExpCe_StateName(e->state),CV_COLOR_NORMAL);
    if(e->block)cv_add("EDITION BLOCK",ExpCe_BlockName(e->block),CV_COLOR_NORMAL);
    snprintf(value,sizeof value,"%u / %u",(unsigned)d->clubs,(unsigned)e->nentrants);
    cv_add("TEAMS CONFIGURED / CONFIRMED",value,CV_COLOR_NORMAL);
    if(e->rules_hash!=d->rules_hash) {
        cv_add("EDITION RULES UNAVAILABLE","RULE HASH MISMATCH",CV_COLOR_HEAD);
        return cv_show();
    }
    if(d->missing[0]) {
        cv_add("DEFINITION RULES","NO DATA",CV_COLOR_NORMAL);return cv_show();
    }
    /* A second tier played by area (league_calendar.json "area_exchange"): the area
     * qualifying below it is not played (user text, 08/12/2026). */
    {
        extern uint32_t ExpCe_PickerAreas(uint8_t,uint8_t,const char **,uint32_t);
        if(d->origin==EXP_CE_ORIGIN_LEAGUE && d->division==1u &&
           ExpCe_PickerAreas(d->country,1u,NULL,0u)) {
            cv_add("DEPARTMENTAL QUALIFYING COMPETITIONS","",CV_COLOR_HEAD);
            cv_add("ARE NOT SIMULATED. QUALIFICATION IS","",CV_COLOR_HEAD);
            cv_add("REPLACED BY REGIONAL CLUB POOL","",CV_COLOR_HEAD);
            cv_add("SELECTION.","",CV_COLOR_HEAD);
        }
    }
    cv_add("DEFINITION SOURCE",d->source_file,CV_COLOR_NORMAL);
    if(e->state>=EXP_CE_ED_SCHEDULED && e->expiry_day>=key.start_day)
        cv_rule_date("EDITION EXPIRY TARGET",e->expiry_day);
    else cv_add("EDITION EXPIRY TARGET","NOT YET AVAILABLE",CV_COLOR_NORMAL);
    cv_add("ROLLOVER","AFTER EXPIRY AND COMPLETION",CV_COLOR_NORMAL);
    if(s_reg->fixtures && s_reg->fixture_count==s_reg->ledger.count) {
        for(uint32_t i=0u;i<s_reg->fixture_count;++i) {
            const ExpandedUniversalFixture *f=&s_reg->fixtures[i];
            if(!ExpandedEditionKey_Equal(f->key.edition,key))continue;
            if(!count || f->day_index<first)first=f->day_index;
            if(!count || f->day_index>last)last=f->day_index;
            ++count;
        }
        cv_rule_u("MATERIALISED FIXTURES",count);
        if(count) {
            cv_rule_date("FIRST MATERIALISED FIXTURE",first);
            cv_rule_date("LAST MATERIALISED FIXTURE",last);
        }
    }
    if(d->origin==EXP_CE_ORIGIN_LEAGUE) {
        cv_add("MOVEMENT RULES","",CV_COLOR_HEAD);
        snprintf(value,sizeof value,"%u / %u",(unsigned)d->promoted,(unsigned)d->relegated);
        cv_add("REGULAR UP / DOWN",value,CV_COLOR_NORMAL);
        if(d->xch_on) {
            const ExpCeDef *cup=ExpCe_Definition(d->xch_champ);
            cv_add("EXCHANGE CHAMPION FROM",cup && cup->world==d->world?
                   cup->name:"NO DATA",CV_COLOR_NORMAL);
            cv_rule_u("REPLACES REGULAR LEAGUE RANK",d->xch_rank);
            cv_add("CHAMPION ALREADY MEMBER","NO EXCHANGE",CV_COLOR_NORMAL);
            cv_add("RELEGATED CLUB","RETURNS TO ITS REGION",CV_COLOR_NORMAL);
            cv_add("REGIONAL BALANCE","VIA BOTTOM POOL",CV_COLOR_NORMAL);
        }
        if(d->par_n) {
            cv_rule_u("LOWER DIVISION GROUPS",d->par_n);
            cv_rule_u("PROMOTED PER GROUP",d->par_per_group);
            if(d->par_extra_competition) {
                const ExpCeDef *from=ExpCe_Definition(d->par_extra_competition);
                cv_add("EXTRA PROMOTION WINNER FROM",from && from->world==d->world?from->name:"NO DATA",CV_COLOR_NORMAL);
            } else cv_rule_u("EXTRA BEST NEXT-PLACED",d->par_extra);
        }
        if(e->partial)cv_add("PARTIAL EDITION","MOVEMENTS NOT CERTIFIED",CV_COLOR_NORMAL);
        if(d->promoted) {
            const unsigned direct=(unsigned)d->promoted-(d->promotion_playoff?1u:0u);
            if(direct) {
                snprintf(value,sizeof value,"TOP %u",direct);
                cv_add("DIRECT PROMOTION",value,CV_COLOR_NORMAL);
            }
            if(d->promotion_playoff && d->nphases>1u) {
                const ExpCePhaseDef *p=&d->phases[0];
                snprintf(value,sizeof value,"RANKS %u-%u",
                         (unsigned)(p->qualify_from?p->qualify_from:1u),(unsigned)p->qualify);
                cv_add("PLAYOFF FOR LAST PROMOTION",value,CV_COLOR_NORMAL);
            }
        }
        if(d->fin_gap_min) {
            snprintf(label,sizeof label,"RANK %u OVER %u BY MORE THAN",
                     (unsigned)d->fin_gap_hi,(unsigned)d->fin_gap_lo);
            snprintf(value,sizeof value,"%u PTS",(unsigned)d->fin_gap_min);
            cv_add(label,value,CV_COLOR_NORMAL);
            cv_add("THEN SKIP PLAYOFF",d->promotion_playoff?"NEXT RANK PROMOTED":"NO FINALS",
                   CV_COLOR_NORMAL);
        }
        if(d->relegated && !d->pool_playoff && d->clubs>=d->relegated) {
            const unsigned direct=(unsigned)d->relegated-
                (ExpCe_PlayoutActive(d)?ExpCe_PlayoutPairCount(d):0u);
            if(direct) {
                snprintf(value,sizeof value,"BOTTOM %u",direct);
                cv_add("DIRECT RELEGATION",value,CV_COLOR_NORMAL);
            }
        }
        if(d->has_playout) {
            const int active=ExpCe_PlayoutActive(d);
            cv_add("PLAYOUT RULE",active?"ENABLED":"NOT ACTIVE",CV_COLOR_NORMAL);
            if(d->pool_playoff) {
                cv_add("PLAYOUT","CLUB VS POOL CHALLENGER",CV_COLOR_NORMAL);
                if(active)cv_add("LOSER","TO POOL",CV_COLOR_NORMAL);
            } else {
                unsigned i;
                for(i=0u;i<ExpCe_PlayoutPairCount(d);++i){
                    uint8_t hi=0,lo=0;
                    if(!ExpCe_PlayoutPairRanks(d,i,&hi,&lo))continue;
                    snprintf(value,sizeof value,"RANK %u VS %u",(unsigned)hi,(unsigned)lo);
                    cv_add("PLAYOUT FOR SURVIVAL",value,CV_COLOR_NORMAL);
                    if(active)cv_add("LOSER","RELEGATED",CV_COLOR_NORMAL);
                    if(active && d->playout_gap_min) {
                        snprintf(label,sizeof label,"RANK %u OVER %u BY MORE THAN",(unsigned)hi,(unsigned)lo);
                        snprintf(value,sizeof value,"%u PTS",(unsigned)d->playout_gap_min);
                        cv_add(label,value,CV_COLOR_NORMAL);
                        cv_add("THEN SKIP PLAYOUT","LOWER RANK RELEGATED",CV_COLOR_NORMAL);
                    }
                }
            }
            cv_rule_phase(&d->playout,"PLAYOUT");
        }
        if(d->pool_n) {
            snprintf(value,sizeof value,"%u / %u / %u",(unsigned)d->pool_n,
                     (unsigned)d->pool_direct,(unsigned)d->pool_playoff);
            cv_add("POOL / DIRECT / PLAYOFF",value,CV_COLOR_NORMAL);
            if(d->pool_direct) {
                snprintf(value,sizeof value,"BOTTOM %u",(unsigned)d->pool_direct);
                cv_add("DIRECT TO POOL",value,CV_COLOR_NORMAL);
                snprintf(value,sizeof value,"%u CLUBS",(unsigned)d->pool_direct);
                cv_add("DIRECT FROM POOL",value,CV_COLOR_NORMAL);
            }
        }
    }
    for(unsigned i=0u;i<d->nphases && i<EXP_CE_MAX_PHASES;++i) {
        snprintf(label,sizeof label,"PHASE %u",i+1u);
        cv_rule_phase(&d->phases[i],label);
    }
    if(d->nsources) {
        cv_add("NEXT EDITION QUALIFICATION","",CV_COLOR_HEAD);
        for(unsigned i=0u;i<d->nsources && i<EXP_CE_MAX_SOURCES;++i) {
            const ExpCeSourceSpec *sp=&d->sources[i];
            const ExpCeDef *from=ExpCe_Definition(sp->competition);
            cv_add("SOURCE",ExpCe_SourceName(sp->source),CV_COLOR_NORMAL);
            if(sp->competition) {
                if(from && from->world==d->world)cv_add("FROM",from->name,CV_COLOR_NORMAL);
                else cv_rule_u("SOURCE COMPETITION ID",sp->competition);
            }
            if(sp->rank_from || sp->rank_to) {
                snprintf(value,sizeof value,"%u - %u",(unsigned)sp->rank_from,
                         (unsigned)sp->rank_to);
                cv_add("RANKS",value,CV_COLOR_NORMAL);
            }
            if(sp->count)cv_rule_u("SLOTS",sp->count);
            if(sp->nexclude)cv_rule_u("EXCLUDED CLUBS",sp->nexclude);
            cv_rule_bool("REALLOCATE DUPLICATES",sp->reallocate);
        }
    }
    return cv_show();
}

int ExpCeViewer_OpenManagerDefinition(uint32_t def_id)
{
    const ExpCeEdition *e;
    if(!ExpCeViewer_Active())return 0;
    e=cv_pick_edition(def_id);
    const ExpCeDef *d=ExpCe_Definition(def_id);
    if(e && d && d->type==2u && ExpCeViewer_OpenNativePhases(e->key))return 1;
    if(e && ExpCeViewer_OpenNativeManagerTable(e->key))return 1;
    return ExpCeViewer_OpenDefinition(def_id);
}
/* The cup that lives on this competition's screen (a state cup on its state
 * championship, user 10/12/2026), or NULL. */
static const ExpCeDef *cv_child(uint32_t def_id)
{
    for(uint32_t i=0u;i<ExpCe_DefinitionCount();++i) {
        const ExpCeDef *d=ExpCe_DefinitionAt(i);
        if(d && d->viewer_button && d->viewer_parent==def_id)return d;
    }
    return NULL;
}
/* Its name as one button of a list; 0: this competition has none. */
uint32_t ExpCeViewer_ChildCup(uint32_t def_id,char *name,size_t n)
{
    const ExpCeDef *c=cv_child(def_id);
    if(!c)return 0u;
    if(name && n) {
        snprintf(name,n,"%s",c->viewer_short[0]?c->viewer_short:c->name);
        cv_upper(name);
    }
    return c->id;
}
static int cv_open_edition(const ExpCeDef *d,const ExpCeEdition *e)
{
    if(!d || !ExpCeViewer_Active())return 0;
    const uint32_t def_id=d->id;
    s_reg=ExpandedUniversal_CarRegistry();
    if(!s_reg || s_reg->recovery_required)return 0;
    /* CE cup buttons and native aliases with real fixtures use the original cup menu.
     * Mixed tournaments and non-materialised/archive views retain the
     * existing CE reader; never fabricate a native bracket. */
    if(e && ExpCeViewer_OpenNativeCup(e->key))return 1;
    if(e && ExpCeViewer_OpenNativePhases(e->key))return 1;
    /* The MORE RULES child shares the row buffer: close this view before
     * opening the same OG basic page, then rebuild on return. */
    for(;;) {
        ExpandedEditionKey key={{d->world,d->id},0,0};
        CvLine *line;
        if(e)key=e->key;
        cv_build_view(d,e);
        if(s_lines && s_n<CV_MAX_LINES && ExpCeViewer_HasQualifiers(def_id)) {
            memmove(s_lines+1,s_lines,s_n*sizeof *s_lines);
            ++s_n;line=&s_lines[0];memset(line,0,sizeof *line);
            snprintf(line->left,sizeof line->left,"%s",d->origin==EXP_CE_ORIGIN_LEAGUE?"PLAY-OFFS":"QUALIFYING");
            line->color=CV_COLOR_HEAD;line->sel=1u;line->arg=2u;
        }
        if(s_lines && s_n<CV_MAX_LINES) {
            memmove(s_lines+1,s_lines,s_n*sizeof *s_lines);
            ++s_n;line=&s_lines[0];memset(line,0,sizeof *line);
            snprintf(line->left,sizeof line->left,"RULES");
            line->color=CV_COLOR_HEAD;line->sel=1u;line->arg=1u;
        }
        /* Generic views keep their existing layout. STATS opens the same
         * OG menu as the native table/cup, with the exact selected edition. */
        if(e && e->state<EXP_CE_ED_ARCHIVED && e->nentrants && s_lines && s_n<CV_MAX_LINES) {
            memmove(s_lines+1,s_lines,s_n*sizeof *s_lines);
            ++s_n;line=&s_lines[0];memset(line,0,sizeof *line);
            snprintf(line->left,sizeof line->left,"STATS");
            line->color=CV_COLOR_HEAD;line->sel=1u;line->arg=3u;
        }
        const ExpCeDef *cup=cv_child(def_id);
        if(cup && s_lines && s_n<CV_MAX_LINES) {
            memmove(s_lines+1,s_lines,s_n*sizeof *s_lines);
            ++s_n;line=&s_lines[0];memset(line,0,sizeof *line);
            snprintf(line->left,sizeof line->left,"%.39s",cup->name);
            line->color=CV_COLOR_HEAD;line->sel=1u;line->arg=4u;
        }
        extern uint32_t ExpCeViewer_ReserveCount(uint32_t,const ExpandedEditionKey *);
        extern void ExpCeViewer_OpenReserves(uint32_t,const ExpandedEditionKey *);
        if(ExpCeViewer_ReserveCount(def_id,e?&key:NULL) && s_lines && s_n<CV_MAX_LINES) {
            memmove(s_lines+1,s_lines,s_n*sizeof *s_lines);
            ++s_n;line=&s_lines[0];memset(line,0,sizeof *line);
            snprintf(line->left,sizeof line->left,"POOL");
            line->color=CV_COLOR_HEAD;line->sel=1u;line->arg=5u;
        }
        s_listMode=1;s_pick=-1;
        if(!cv_show())return 0;
        if(s_pick==5){ExpCeViewer_OpenReserves(def_id,e?&key:NULL);continue;}
        if(s_pick==4 && cup){(void)ExpCeViewer_OpenDefinition(cup->id);continue;}
        if(s_pick==3){(void)ExpCeViewer_OpenEditionStats(key);continue;}
        if(s_pick==2){(void)ExpCeViewer_OpenQualifiers(def_id);continue;}
        if(s_pick!=1)return 1;
        (void)ExpCeViewer_OpenBasicRules(key);
    }
}
#define CV_RANK_ID 0x40000000u
/* Game check harness (SWOS_HARNESS_VIEWER_AUDIT = country number): what each competition screen of that country
 * holds - played matches, matches played since the career began and how many of them have their scorers, the
 * play-off and pool buttons. One line per competition; nothing is changed. */
void Expanded_ViewerAudit(const char *when)
{
    const char *want=getenv("SWOS_HARNESS_VIEWER_AUDIT");
    extern uint32_t ExpCeViewer_ReserveCount(uint32_t,const ExpandedEditionKey *);
    const ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    int32_t start=0;
    if(!want || !r || !r->fixtures || !r->ledger.entries ||
       !ExpandedWorld_DateToIndex((ExpandedWorldDate){2026,7,1},&start))return;
    const unsigned country=(unsigned)atoi(want);
    for(uint32_t i=0u;i<ExpCe_DefinitionCount();++i) {
        const ExpCeDef *d=ExpCe_DefinitionAt(i);
        if(!d || d->country!=country)continue;
        const ExpCeEdition *e=cv_pick_edition(d->id);
        extern uint32_t ExpCeViewer_ReserveRosters(uint32_t,const ExpandedEditionKey *);
        uint32_t played=0u,fresh=0u,scorers=0u,pool=0u,ko=0u,p,total=0u,unplayed=0u,pool_ok=1u,stats=0u;
        const int32_t today=r->scheduler.clock.day_index;
        int32_t next_day=0;
        const int playout=ExpCe_PlayoutActive(d),qual=ExpCeViewer_HasQualifiers(d->id);
        for(p=0u;p<d->nphases;++p)if(d->phases[p].kind==EXP_CE_PHASE_KNOCKOUT)++ko;
        if(e) {
            for(uint32_t f=0u;f<r->fixture_count && f<r->ledger.count;++f) {
                if(!ExpandedEditionKey_Equal(r->fixtures[f].key.edition,e->key))continue;
                ++total;
                if(r->ledger.entries[f].state!=EXP_FIXTURE_PLAYED && r->fixtures[f].day_index>=today) {
                    ++unplayed;
                    if(!next_day || r->fixtures[f].day_index<next_day)next_day=r->fixtures[f].day_index;
                }
                if(r->ledger.entries[f].state!=EXP_FIXTURE_PLAYED)continue;
                ++played;
                if(r->fixtures[f].day_index>=start)++fresh;
            }
            scorers=ExpPid_EditionCoverage(e->key);
            pool=ExpCeViewer_ReserveCount(d->id,&e->key);
            if(pool)pool_ok=ExpCeViewer_ReserveRosters(d->id,&e->key)==pool;
            stats=(e->state<EXP_CE_ED_ARCHIVED && e->nentrants)?1u:0u;
        }
        fprintf(stderr,"[viewer-audit] when=%s def=%u division=%u state=%d begun=%d played=%u new=%u scorers=%u "
                       "playoff=%d qualifiers=%d pool=%u pool_ok=%u phases=%u ko=%u playout=%d stats=%u entrants=%u "
                       "fixtures=%u unplayed=%u next_day=%d start_day=%ld name=%s\n",when,(unsigned)d->id,
                (unsigned)d->division,e?(int)e->state:-1,e && e->key.start_day<start,(unsigned)played,(unsigned)fresh,
                (unsigned)scorers,(qual||ko>0u||playout)?1:0,qual,(unsigned)pool,(unsigned)pool_ok,(unsigned)d->nphases,
                (unsigned)ko,playout,(unsigned)stats,e?(unsigned)e->nentrants:0u,(unsigned)total,(unsigned)unplayed,
                (int)next_day,e?(long)e->key.start_day:0L,d->name);
    }
}
/* The competitions of one group, in the OG list screen; a pick opens it. */
static int cv_open_group(uint32_t member)
{
    const ExpCeDef *g=ExpCe_Definition(member);
    const ExpCeDef *list[64];
    char names[64][18],title[40];
    uint32_t n=0u,i,j;
    void *savedNames[64];uint8_t savedIndex[64];
    extern uintptr_t _chooseTeamMenuName;
    extern uint16_t _numTeamsCountryBuffer,_teamSelected;
    extern uint16_t _selTeamsColumn1,_selTeamsColumn2,_selTeamsColumn3;
    extern uint16_t _selTeamsListTopY,_selTeamsListBottomY;
    extern void *_dwArrayCountries[];
    extern uint8_t _indexCountries[],_selectTeamsForTacticsMenu[];
    if(!g || !g->viewer_group[0])return 0;
    for(i=0u;i<ExpCe_DefinitionCount() && n<64u;++i) {
        const ExpCeDef *d=ExpCe_DefinitionAt(i);
        if(!d || !d->viewer_button || d->country!=g->country || d->world!=g->world ||
           strcmp(d->viewer_group,g->viewer_group))continue;
        for(j=n;j && list[j-1u]->viewer_order>d->viewer_order;--j)list[j]=list[j-1u];
        list[j]=d;++n;
    }
    if(!n)return 0;
    for(i=0u;i<n;++i) {
        snprintf(names[i],sizeof names[i],"%.17s",
                 list[i]->viewer_short[0]?list[i]->viewer_short:list[i]->name);
        cv_upper(names[i]);
    }
    snprintf(title,sizeof title,"%s",g->viewer_group);cv_upper(title);
    for(;;) {
        const uintptr_t oldTitle=_chooseTeamMenuName;
        const uint16_t oldCount=_numTeamsCountryBuffer,oldSelected=_teamSelected;
        const uint16_t old1=_selTeamsColumn1,old2=_selTeamsColumn2,old3=_selTeamsColumn3;
        const uint16_t oldTop=_selTeamsListTopY,oldBottom=_selTeamsListBottomY;
        uint16_t selected;
        memcpy(savedNames,_dwArrayCountries,n*sizeof *savedNames);
        memcpy(savedIndex,_indexCountries,n*sizeof *savedIndex);
        for(i=0u;i<n;++i){_dwArrayCountries[i]=names[i];_indexCountries[i]=(uint8_t)i;}
        _chooseTeamMenuName=(uintptr_t)title;_numTeamsCountryBuffer=(uint16_t)n;
        _teamSelected=0xffffu;
        ShowMenu(_selectTeamsForTacticsMenu);
        selected=_teamSelected;
        memcpy(_dwArrayCountries,savedNames,n*sizeof *savedNames);
        memcpy(_indexCountries,savedIndex,n*sizeof *savedIndex);
        _chooseTeamMenuName=oldTitle;_numTeamsCountryBuffer=oldCount;_teamSelected=oldSelected;
        _selTeamsColumn1=old1;_selTeamsColumn2=old2;_selTeamsColumn3=old3;
        _selTeamsListTopY=oldTop;_selTeamsListBottomY=oldBottom;
        if(selected>=n)return 1;
        (void)cv_open_edition(list[selected],cv_pick_edition(list[selected]->id));
    }
}
static int cv_open_ranking(uint32_t def_id)
{
    extern void Expanded_ClubRankingOpen(uint8_t country);
    const ExpCeDef *d=ExpCe_Definition(def_id);
    if(!d || !ExpCe_HasRanking(d->country) || !ExpCeViewer_Active())return 0;
    Expanded_ClubRankingOpen(d->country);
    return 1;
}
int ExpCeViewer_OpenDefinition(uint32_t def_id)
{
    /* 16/12/2026: a real id of a country numbered 63 or more already carries these bits (Paraguay 0x41...), so a
     * flag counts only when the id is not a definition itself. */
    if(!ExpCe_Definition(def_id)) {
        if(def_id&CV_RANK_ID)return cv_open_ranking(def_id&~CV_RANK_ID);
        if(def_id&CV_GROUP_ID)return cv_open_group(def_id&~CV_GROUP_ID);
    }
    return cv_open_edition(ExpCe_Definition(def_id),cv_pick_edition(def_id));
}
static const ExpCeEdition *cv_club_edition(uint32_t def_id,ExpandedClubKey club)
{
    const ExpCeEdition *best=NULL;
    for(uint32_t i=0u;i<ExpCe_EditionCount();++i) {
        const ExpCeEdition *e=ExpCe_EditionAt(i);
        if(!e || e->def_id!=def_id || e->successor || e->state>=EXP_CE_ED_ARCHIVED)continue;
        for(uint32_t j=0u;j<e->nentrants;++j)
            if(ExpandedClubKey_Equal(e->entrants[j].club,club)) {
                if(!best || e->key.start_day>best->key.start_day ||
                   (e->key.start_day==best->key.start_day && e->key.sequence>best->key.sequence))best=e;
                break;
            }
    }
    return best;
}
/* Use the existing paginated CE viewer, not a second set of career slots. */
int ExpCeViewer_OpenClubList(void)
{
    ExpandedClubKey club={0};
    extern void Expanded_ShowOfferSquadReadOnly(TeamFileEx *);
    if(!ExpCeViewer_Active() || !ExpandedUniversalLive_ManagerBound() ||
       !ExpandedUniversal_NativeTeamKey(&_careerTeam,&club))return 0;
    for(;;) {
        if(!cv_begin("COMPETITIONS"))return 0;
        for(uint32_t i=0u;i<ExpCe_DefinitionCount();++i) {
            const ExpCeDef *d=ExpCe_DefinitionAt(i);
            const ExpCeEdition *e=d?cv_club_edition(d->id,club):NULL;
            if(!e)continue;
            char nm[48],year[16];
            cv_def_name(d,nm,sizeof nm);cv_edition_label(e,year,sizeof year);
            CvLine *line=cv_add(nm,year,CV_COLOR_NORMAL);
            if(!line)return 0;
            line->sel=1u;line->arg=i+1u;
        }
        if(!s_n)cv_add("NO CONFIRMED CURRENT COMPETITIONS","",CV_COLOR_NORMAL);
        { CvLine *line=cv_add("VIEW SQUAD","",CV_COLOR_HEAD);
          if(line){line->sel=1u;line->arg=0u;} }
        s_listMode=1;s_pick=-1;
        if(!cv_show())return 0;
        if(s_pick<0)return 1;
        if(s_pick==0){Expanded_ShowOfferSquadReadOnly(&_careerTeam);continue;}
        const ExpCeDef *d=ExpCe_DefinitionAt((uint32_t)s_pick-1u);
        const ExpCeEdition *e=d?cv_club_edition(d->id,club):NULL;
        if(e && !ExpCeViewer_OpenNativeManagerTable(e->key))(void)cv_open_edition(d,e);
    }
}
/* The OG competition list stores a pointer per row. A button row points at
 * this small read-only record (type byte 0xCE, never an OG competition) that
 * carries the CE definition id; the OG callers hand it back here. */
typedef struct CvButtonRecord {
    uint8_t bytes[32];
    uint32_t id;
    struct CvButtonRecord *next;
} CvButtonRecord;
/* The picker keeps record pointers across a child modal. Allocate one
 * stable record per distinct definition, never a reallocating array or a
 * lifetime limit of eight competitions. Reuse across menu entries. */
static CvButtonRecord *s_btnRec;
uint32_t ExpCeViewer_RecordDefinition(const void *rec)
{
    for(CvButtonRecord *b=s_btnRec;b;b=b->next)
        if(rec==(const void *)b->bytes)return b->id;
    return 0u;
}
const void *ExpCeViewer_ButtonRecord(uint32_t def_id)
{
    CvButtonRecord *b;
    if(!ExpCeViewer_Active() || (!ExpCe_Definition(def_id) && !ExpCe_Definition(def_id&~CV_GROUP_ID) &&
       !ExpCe_Definition(def_id&~CV_RANK_ID) && !ExpCe_Definition(def_id&~(CV_GROUP_ID|CV_RANK_ID))))return NULL;
    for(b=s_btnRec;b;b=b->next)if(b->id==def_id)return b->bytes;
    b=(CvButtonRecord *)calloc(1,sizeof *b);
    if(!b)return NULL;
    b->id=def_id;b->bytes[1]=0xCEu;
    memcpy(&b->bytes[4],&def_id,sizeof def_id);
    b->next=s_btnRec;s_btnRec=b;
    return b->bytes;
}
int ExpCeViewer_OpenRecord(const void *rec)
{
    const uint32_t id=ExpCeViewer_RecordDefinition(rec);
    if(!id)return 0;
    (void)ExpCeViewer_OpenDefinition(id);
    return 1;
}
/* Same read-only route for employed, CT, unemployed and offer picker. */
int ExpCeViewer_OpenWorldSelection(uint8_t country,const void *rec,uint16_t division)
{
    const Competition *c=(const Competition *)rec;
    uint32_t id;
    if(!ExpCeViewer_Active() || !rec || (uintptr_t)rec<256u ||
       rec==(const void *)(uintptr_t)-1 || rec==(const void *)(uintptr_t)-2)return 0;
    id=ExpCeViewer_RecordDefinition(rec);
    if(!id) {
        id=ExpCeViewer_ResolveNative(country,(uint8_t)c->type,(uint8_t)c->compId,division);
        if(!id)return 0;
        const ExpCeDef *d=ExpCe_Definition(id);
        extern int ExpandedUniversal_OGBoardViewLeague(uint8_t,const uint8_t *,uint16_t);
        if(d && d->type==0u && c->type==0 &&
           ExpandedUniversal_OGBoardViewLeague(country,(const uint8_t *)rec,division))return 1;
    }
    return ExpCeViewer_OpenDefinition(id);
}
/* CE/OG tags denote regulation provenance, not another sporting writer. */
const char *ExpCeViewer_DefinitionRulesTag(uint32_t id)
{
    const ExpCeDef *d=ExpCe_Definition(id);
    const ExpCeEdition *e=cv_pick_edition(id);
    if(!d && (id&(CV_GROUP_ID|CV_RANK_ID)))return "CE";
    if(!ExpCeViewer_Active() || !d || d->missing[0] || !d->nphases ||
       !e || e->block || e->state>=EXP_CE_ED_ARCHIVED)return "OG";
    for(unsigned i=0u;i<d->nphases;++i) {
        const ExpCePhaseDef *p=&d->phases[i];
        if(p->match.provenance!=EXP_CE_PROV_JSON_VERIFIED ||
           (p->kind==EXP_CE_PHASE_TABLE && p->table.provenance!=EXP_CE_PROV_JSON_VERIFIED))
            return "OG";
    }
    if(d->has_playout && d->playout.match.provenance!=EXP_CE_PROV_JSON_VERIFIED)return "OG";
    return "CE";
}
const char *ExpCeViewer_CompetitionEngine(uint8_t country,const void *rec,uint16_t division)
{
    const Competition *c=(const Competition *)rec;
    uint32_t id;
    if(!rec || (uintptr_t)rec<256u || rec==(const void *)(uintptr_t)-1 ||
       rec==(const void *)(uintptr_t)-2)return NULL;
    if(!ExpCeViewer_Active())return "OG";
    id=ExpCeViewer_RecordDefinition(rec);
    if(id)return ExpCeViewer_DefinitionRulesTag(id);
    id=ExpCeViewer_ResolveNative(country,(uint8_t)c->type,(uint8_t)c->compId,division);
    return id?ExpCeViewer_DefinitionRulesTag(id):"OG";
}
int ExpCeViewer_MatchesNative(uint32_t def_id,uint8_t country,const void *rec);
/* An OG row whose competition now sits inside a group button (Copa do Brasil
 * in CUPS): the WORLD list drops the row. */
int ExpCeViewer_GroupedNative(uint8_t country,const void *rec)
{
    for(uint32_t i=0u;i<ExpCe_DefinitionCount();++i) {
        const ExpCeDef *d=ExpCe_DefinitionAt(i);
        if(d && d->viewer_group[0] && ExpCeViewer_MatchesNative(d->id,country,rec))return 1;
    }
    return 0;
}
int ExpCeViewer_MatchesNative(uint32_t def_id,uint8_t country,const void *rec)
{
    const ExpCeDef *d=ExpCe_Definition(def_id);
    const Competition *c=(const Competition *)rec;
    if(!ExpCeViewer_Active() || !d || !d->viewer_button ||
       d->world!=(uint16_t)World_Current() || d->country!=country ||
       !d->viewer_native_id_plus_one || !rec || (uintptr_t)rec<256u ||
       rec==(const void *)(uintptr_t)-1 || rec==(const void *)(uintptr_t)-2)return 0;
    return (c->type==1 || c->type==2) &&
        ExpCeViewer_ResolveNative(country,(uint8_t)c->type,(uint8_t)c->compId,0xffffu)==def_id;
}
/* Does the CE own a competition of this country with this official name? Used
 * to drop an OG row of the same competition (OG state championship). */
int ExpCeViewer_OwnsNamed(uint8_t country,const char *name)
{
    if(!ExpCeViewer_Active() || !name || !name[0])return 0;
    for(uint32_t i=0u;i<ExpCe_DefinitionCount();++i) {
        const ExpCeDef *d=ExpCe_DefinitionAt(i);
        char a[40],b[40];
        if(!d || !d->viewer_button || d->country!=country ||
           d->world!=(uint16_t)World_Current())continue;
        snprintf(a,sizeof a,"%s",d->name);cv_upper(a);
        snprintf(b,sizeof b,"%s",name);cv_upper(b);
        if(!strcmp(a,b))return 1;
    }
    return 0;
}
/* Competitions of a country with a CE button; replace an original row if
 * the definition declares its explicit native menu alias, else append. */
uint32_t ExpCeViewer_WorldButtons(uint8_t country,uint32_t *ids,
                                  char (*names)[40],uint32_t cap)
{
    uint32_t n;
    if(!ExpCeViewer_Active()) {
        fprintf(stderr,"[ce-viewer] WORLD_BUTTONS_INACTIVE country=%u world=%u game-type=%u\n",
                (unsigned)country,(unsigned)World_Current(),(unsigned)_gameType);
        return 0u;
    }
    n=cv_world_buttons(country,ids,names,cap);
    fprintf(stderr,"[ce-viewer] WORLD_BUTTONS country=%u count=%u readonly=1\n",
            (unsigned)country,(unsigned)n);
    for(uint32_t i=0u;i<n;++i) {
        const ExpCeEdition *e=cv_pick_edition(ids[i]);
        const ExpCeDef *d=ExpCe_Definition(ids[i]);
        fprintf(stderr,"[ce-viewer] WORLD_BUTTON def=%u name=%s edition=%s missing=%s\n",
            (unsigned)ids[i],names[i],e?ExpCe_StateName(e->state):"NONE",
            d && d->missing[0]?d->missing:"-");
    }
    return n;
}
/* v00.13.355 the CE competition with a button in a region screen (80..85)
 * of the OG selector (EUROPE: UEFA Nations League); 0 = none. */
uint32_t ExpCeViewer_RegionButton(uint8_t region,uint8_t slot,char *name,size_t n)
{
    uint32_t i,best=0u,best_score=0u;
    const ExpCeDef *bd=NULL;
    if(!ExpCeViewer_Active() || region<80u || region>85u)return 0u;
    /* several definitions of one competition (format change, e.g. NL 2026/27
     * and 2028/29+): the one with a live edition, else the latest edition */
    for(i=0u;i<ExpCe_DefinitionCount();++i) {
        const ExpCeDef *d=ExpCe_DefinitionAt(i);
        uint32_t k,score=1u;
        if(!d || d->viewer_region!=region || d->viewer_region_slot!=slot ||
           d->world!=(uint16_t)World_Current())continue;
        for(k=0u;k<ExpCe_EditionCount();++k) {
            const ExpCeEdition *e=ExpCe_EditionAt(k);
            uint32_t s2;
            if(!e || e->def_id!=d->id)continue;
            s2=(uint32_t)e->year*2u+(e->state<EXP_CE_ED_ARCHIVED?100000u:0u);
            if(s2>score)score=s2;
        }
        if(score>best_score){best_score=score;best=d->id;bd=d;}
    }
    if(bd && name && n){snprintf(name,n,"%s",bd->name);cv_upper(name);cv_fold_accents(name);
        if(!strncmp(name,"UEFA ",5))memmove(name,name+5,strlen(name+5)+1u);}
    return best;
}
/* Same, only for competitions the manager's club takes part in. */
/* 16/12/2026 (user): league level of a competition in its country, 1 = top; 0 = not a league (cups). A second
 * half (Clausura) has the level of the league whose members it takes. */
unsigned ExpCeViewer_Level(uint32_t def_id)
{
    const ExpCeDef *d=ExpCe_Definition(def_id);
    if(!d || d->type!=0u)return 0u;
    if(d->origin==EXP_CE_ORIGIN_LEAGUE)return (unsigned)d->division+1u;
    for(uint32_t i=0u;i<d->nsources;++i) {
        const ExpCeDef *m=d->sources[i].competition?ExpCe_Definition(d->sources[i].competition):NULL;
        if(d->sources[i].source==EXP_CE_SRC_LEAGUE_MEMBERS && m && m->origin==EXP_CE_ORIGIN_LEAGUE)
            return (unsigned)m->division+1u;
    }
    return 0u;
}
uint32_t ExpCeViewer_ClubButtons(uint32_t *ids,char (*names)[40],uint32_t cap)
{
    ExpandedClubKey club={0};
    uint32_t i,n=0u;
    if(!ExpCeViewer_Active() ||
       !ExpandedUniversal_NativeTeamKey(&_careerTeam,&club))return 0u;
    for(i=0u;i<ExpCe_DefinitionCount() && n<cap;++i) {
        const ExpCeDef *d=ExpCe_DefinitionAt(i);
        uint32_t k;
        int in=0;
        if(!d || !d->viewer_button || CV_HAS_ROW(d->id) ||
           d->world!=(uint16_t)World_Current())continue;
        /* v342 (user 27/11/2026, every competition): listed when the club is an entrant of ANY
         * live (not archived) edition, or when the next edition's participants are not yet
         * determined but the data already name the club (a LISTED source with a fixed list,
         * e.g. a founding club of the Australian Championship). */
        for(k=0u;k<ExpCe_EditionCount() && !in;++k) {
            const ExpCeEdition *x=ExpCe_EditionAt(k);
            uint32_t q;
            if(!x || x->def_id!=d->id || x->state==EXP_CE_ED_ARCHIVED)continue;
            for(q=0u;q<x->nentrants;++q)
                if(ExpandedClubKey_Equal(x->entrants[q].club,club)){in=1;break;}
            if(!in && !x->nentrants) {
                uint32_t sidx,c;
                for(sidx=0u;sidx<d->nsources && !in;++sidx) {
                    const ExpCeSourceSpec *sp=&d->sources[sidx];
                    if(sp->source!=EXP_CE_SRC_LISTED || sp->nclubs!=sp->count)continue;
                    for(c=0u;c<sp->nclubs;++c)if(sp->clubs[c]==club.stable_club){in=1;break;}
                }
            }
        }
        if(!in)continue;
        ids[n]=d->id;
        snprintf(names[n],40u,"%s",d->name);
        cv_upper(names[n]);
        ++n;
    }
    return n;
}
/* v342: the displayed name of a CE definition (OG league name for a league). */
void ExpCeViewer_DefName(uint32_t def_id,char *out,size_t n)
{
    const ExpCeDef *d=ExpCe_Definition(def_id);
    if(!out || !n)return;
    if(!d){snprintf(out,n,"COMPETITION");return;}
    cv_def_name(d,out,n);
    cv_upper(out);
    cv_fold_accents(out);   /* the board font has no accented capitals */
}
#endif /* !EXP_CE_VIEWER_PURE */
#ifdef EXP_CE_VIEWER_PURE
/* isolated tests: the same content builder and country enumeration, no menu */
uint32_t ExpCeViewer_TestWorldButtons(uint8_t country,uint32_t *ids,
                                     char (*names)[40],uint32_t cap)
{return cv_world_buttons(country,ids,names,cap);}
uint32_t ExpCeViewer_TestBuild(uint32_t def_id,char *title,size_t n)
{
    const ExpCeDef *d=ExpCe_Definition(def_id);
    s_reg=ExpandedUniversal_CarRegistry();
    if(!d || !s_reg)return 0u;
    cv_build_view(d,cv_pick_edition(def_id));
    snprintf(title,n,"%s",s_title);
    return s_n;
}
uint32_t ExpCeViewer_TestBuildYear(uint32_t def_id,uint16_t year,char *title,size_t n)
{
    const ExpCeDef *d=ExpCe_Definition(def_id);
    uint32_t i;
    s_reg=ExpandedUniversal_CarRegistry();
    if(!d || !s_reg)return 0u;
    for(i=0u;i<ExpCe_EditionCount();++i) {
        const ExpCeEdition *e=ExpCe_EditionAt(i);
        if(e && e->def_id==def_id && e->year==year) {
            cv_build_view(d,e);
            snprintf(title,n,"%s",s_title);
            return s_n;
        }
    }
    return 0u;
}
const char *ExpCeViewer_TestLine(uint32_t i,char *b,size_t n)
{
    unsigned c;
    if(i>=s_n)return NULL;
    snprintf(b,n,"%s|%s|",s_lines[i].left,s_lines[i].right);
    for(c=0u;c<s_lines[i].ncol;++c)
        snprintf(b+strlen(b),n-strlen(b),"%s ",s_lines[i].col[c]);
    return b;
}
#endif
#endif
