/* WORLD root adapter v361: read-only counts, native selector indices.
 * Ranking is deliberately absent from this WORLD root for now. */
#ifdef SWOS_SDL_BUILD
#include "expanded_world_map.h"
#include "expanded_world_map_totals.h"
#include "expanded_national_2627.h"
#include "expanded_ce_engine.h"
#include "comp_identity.h"
#include "game_types.h"
#include "menu_system.h"
#include "world.h"
#include <stdio.h>
#include <string.h>

extern void *_competitionsTable[], *_teamNames[], *_countryNames[];
extern uint8_t _selectTeamsMenu[];
extern uintptr_t _currentMenuPtr,_selectedTeamText;
extern uint16_t _gameType,_teamDepthLevel,g_expSelectTeamsCountry;
extern uint16_t _chooseTeamsResult,_viewSelectedTeams,_changeTeams,_abortSelectTeams,_exitSelectTeams;
extern int16_t _selectedTeamIndex,_selectedLeagueIndex;
extern uint16_t _lastSelectedTeam,_fireResetFlag;
extern volatile uint16_t _fire,_shortFire,_currentKey;
extern uint8_t _pl1Fire;
extern int16_t _menuControlsDirection;
extern void SetExitMenuFlag(void),ExitSelectTeams(void);
extern MenuEntry _menuEntries[];
extern int InputSDL_ConsumeDebugWorldPickerBack(void);
extern void InputSDL_ClearDebugWorldPickerBack(void);
extern uint16_t IsClubTeamsContest(uintptr_t);
extern void Expanded_NewCareer_WorldMapText(SDL_Renderer *,const char *,float,float,float,float,float,int);

static ExpWorldMapCounts counts[6];
static uint8_t home_region[256];
static unsigned focus=80,global_index,previous_region=80,global_count;
static uint8_t region_indices[6];
static int scope,armed,ready,release_fire,cooldown;
static unsigned option_count(void){return global_count;}

static const uint8_t *region_countries(unsigned region)
{
    const uint8_t *p=World_ContinentCountries((uint8_t)region);
    if(p)return p;
    const QualifyingGroup *g=(const QualifyingGroup *)_competitionsTable[region];
    return g?(const uint8_t *)g->countries:NULL;
}
static void init_counts(void)
{
    memset(home_region,0,sizeof home_region);
    for(unsigned k=0;k<6;++k){
        const unsigned w=World_Current()==WORLD_2627?1u:0u;
        counts[k]=(ExpWorldMapCounts){0,kExpWorldFederationTotal[w][k],0,0,
            kExpWorldClubTotal[w][k],kExpWorldNationalTotal[w][k]};
        const uint8_t *p=region_countries(k+80u);
        if(!p){counts[k].federations=-1;continue;}
        for(unsigned i=0;i<(World_ContinentCountries((uint8_t)(k+80u))?64u:44u)&&p[i]!=255u;++i)
            home_region[p[i]]=(uint8_t)(k+80u);
    }
    if(World_Current()==WORLD_2627){
        for(unsigned k=0;k<6;++k)counts[k].official=0;
        for(unsigned i=0;i<EXP_NATIONAL_COUNT;++i){
            const ExpandedNationalRow *r=&kExpandedNational2627[i];
            if(r->confederationRegion<80u||r->confederationRegion>85u)continue;
            ++counts[r->confederationRegion-80u].official;
            if(r->og.teamFileId!=255u && home_region[r->og.teamFileId])
                home_region[r->og.teamFileId]=r->confederationRegion;
        }
    }
    /* Numerator: represented domestic competition federations, not merely
     * a national roster or a nominal club preview. One home country once. */
    for(unsigned c=0;c<255u;++c){
        if(home_region[c]<80u||home_region[c]>85u||!_competitionsTable[c])continue;
        ExpWorldMapCounts *n=&counts[home_region[c]-80u];
        if(n->federations>=0)++n->federations;
    }
}
static int ce_kind(const ExpCeDef *d,unsigned depth)
{
    if(!d||depth>8u)return -1;
    if((d->family?d->family:d->id)==13116930u)return EXP_PARTICIPANT_NATIONAL;
    if(d->origin==EXP_CE_ORIGIN_LEAGUE)return EXP_PARTICIPANT_CLUB;
    if(d->nfirst)return d->first[0].club.kind;
    for(uint32_t i=0;i<ExpCe_EditionCount();++i){
        const ExpCeEdition *e=ExpCe_EditionAt(i);
        if(e&&e->def_id==d->id&&e->nentrants)return e->entrants[0].club.kind;
    }
    if(home_region[d->country])return EXP_PARTICIPANT_CLUB;
    /* Country 201 is reserved by the loaded catalogue for UEFA national definitions. */
    if(d->country==201u)return EXP_PARTICIPANT_NATIONAL;
    for(unsigned i=0;i<d->nsources;++i){
        const ExpCeSourceSpec *s=&d->sources[i];
        uint32_t id=s->competition==d->id?s->alt_competition:s->competition;
        if(id&&id!=d->id){int k=ce_kind(ExpCe_Definition(id),depth+1u);if(k>=0)return k;}
        if(s->source==EXP_CE_SRC_LISTED && s->nclubs)return EXP_PARTICIPANT_CLUB;
    }
    /* Existing certified blocked Libertadores definition has no entrants. */
    if(d->country==200u&&!strcmp(d->name,"COPA LIBERTADORES"))return EXP_PARTICIPANT_CLUB;
    return -1;
}
static unsigned ce_region(const ExpCeDef *d)
{
    if(d->viewer_region>=80u&&d->viewer_region<=85u)return d->viewer_region;
    if(home_region[d->country])return home_region[d->country];
    if(d->country==201u)return 80u;
    if(d->country==200u&&!strcmp(d->name,"COPA LIBERTADORES"))return 82u;
    /* Global finals are not a confederation's competition. Unspecified scope
     * is audited at integration, never inferred from participants alone. */
    return 0;
}
/* Only the sporting authority of the active world contributes to ACTIVE.
 * A modern native-only viewer/record is not an OG match running alongside CE.
 * A loaded blocked definition is not an active competition. The family is
 * counted once across dated profiles, even during its season break. */
static int ce_profile_active(const ExpCeDef *d)
{
    if(!d || d->missing[0] || !d->nphases)return 0;
    for(uint32_t i=0;i<ExpCe_EditionCount();++i){
        const ExpCeEdition *e=ExpCe_EditionAt(i);
        if(e && e->def_id==d->id && e->block==EXP_CE_BLOCK_NONE &&
           e->state>=EXP_CE_ED_PARTICIPANTS)return 1;
    }
    return 0;
}
static int previous_active_profile(const ExpCeDef *d,uint32_t i)
{
    const uint32_t family=d->family?d->family:d->id;
    for(uint32_t j=0;j<i;++j){
        const ExpCeDef *p=ExpCe_DefinitionAt(j);
        if(p && p->world==d->world && (p->family?p->family:p->id)==family &&
           ce_profile_active(p))return 1;
    }
    return 0;
}
static void modern_counts(void)
{
    const uint32_t n=ExpCe_DefinitionCount();
    uint8_t represented[256]={0};
    for(unsigned k=0;k<6;++k)counts[k].federations=n?0:-1;
    if(!n){
        for(unsigned k=0;k<6;++k)counts[k].clubs=counts[k].nationals=-1;
        return;
    }
    for(uint32_t i=0;i<n;++i){
        const ExpCeDef *d=ExpCe_DefinitionAt(i);
        if(!d || d->world!=(uint16_t)World_Current() ||
           !ce_profile_active(d) || previous_active_profile(d,i))continue;
        const uint32_t family=d->family?d->family:d->id;
        /* FIFA World Cup is global; one family in each region, not six
         * instances of the tournament or separate counts of its groups. */
        if(family==13116930u){
            for(unsigned k=0;k<6;++k)
                if(counts[k].nationals>=0)++counts[k].nationals;
            continue;
        }
        const unsigned r=ce_region(d);
        if(!r){
            fprintf(stderr,"[world-map] active CE family without scope %u %s\n",(unsigned)family,d->name);
            for(unsigned k=0;k<6;++k)counts[k].clubs=counts[k].nationals=-1;
            continue;
        }
        const int kind=ce_kind(d,0);
        ExpWorldMapCounts *c=&counts[r-80u];
        if(home_region[d->country]==r && !represented[d->country] &&
           kind==EXP_PARTICIPANT_CLUB){
            represented[d->country]=1;++c->federations;
        }
        if(kind<0){c->clubs=c->nationals=-1;continue;}
        if(kind==EXP_PARTICIPANT_CLUB && c->clubs>=0)++c->clubs;
        if(kind==EXP_PARTICIPANT_NATIONAL && c->nationals>=0)++c->nationals;
    }
}
/* Legacy catalogue: only native competition records, not the active draw.
 * Region and country tables are already installed by the selected world.
 * -2 separates cups, -1 terminates; 252 is the European WCQ group link. */
static void og_count_table(unsigned slot,ExpWorldMapCounts *c,int region,uint8_t seen[256])
{
    void *const *list=(void *const *)_competitionsTable[slot];
    if(!list)return;
    for(unsigned i=0;i<(region?9u:256u);++i){
        uintptr_t v=(uintptr_t)list[i];
        if(v==(uintptr_t)-1||!v)return;
        if(v==(uintptr_t)-2)continue;
        if(v<256u){
            if(region&&v==252u&&_competitionsTable[252]&&!seen[COMPID_worldCupQualifyingGroup1]){
                seen[COMPID_worldCupQualifyingGroup1]=1;++c->nationals;
            }
            continue;
        }
        const Competition *d=(const Competition *)v;
        const unsigned id=(uint8_t)d->compId;
        if(comp_is_tour_or_friendly(d->compId) || seen[id])continue;
        seen[id]=1;
        if(!IsClubTeamsContest(v)){++c->nationals;continue;}
        if(d->type==0&&!comp_is_type0_cup(d->compId)){
            int divisions=((const CompLeagueHeader *)d)->divisionsCount;
            if(divisions>0)c->clubs+=divisions;
        }else ++c->clubs;
    }
}
static void refresh_counts(void)
{
    init_counts();
    if(World_Current()==WORLD_2627){modern_counts();return;}
    uint8_t seen[6][256]={{0}};
    for(unsigned k=0;k<6;++k)og_count_table(k+80u,&counts[k],1,seen[k]);
    for(unsigned c=0;c<255u;++c)
        if(home_region[c]>=80u&&home_region[c]<=85u)
            og_count_table(c,&counts[home_region[c]-80u],0,seen[home_region[c]-80u]);
    /* The original global selector owns the WC final tournament; it is not
     * listed under each continent. Count the one actual record everywhere. */
    const QualifyingGroup *world=(const QualifyingGroup *)_competitionsTable[254];
    if(world){
        const uintptr_t p=(uintptr_t)((void *const *)world)[0];
        if(p>256u && p!=(uintptr_t)-1 && p!=(uintptr_t)-2){
            const unsigned id=(uint8_t)((const Competition *)p)->compId;
            if(id==COMPID_worldCup || id==COMPID_worldCup2)
                for(unsigned k=0;k<6;++k)
                    if(!seen[k][COMPID_worldCup]&&!seen[k][COMPID_worldCup2])++counts[k].nationals;
        }
    }
}
void Expanded_WorldMap_SetScope(int enabled)
{
    scope=!!enabled;armed=ready=0;focus=previous_region=80;global_index=global_count=0;
    InputSDL_ClearDebugWorldPickerBack();
}
int Expanded_WorldMap_PickerScope(void)
{
    return scope&&_currentMenuPtr==(uintptr_t)_selectTeamsMenu;
}
int Expanded_WorldMap_RootActive(void)
{
    return Expanded_WorldMap_PickerScope()&&armed&&_teamDepthLevel==0u&&g_expSelectTeamsCountry==254u;
}
int Expanded_WorldMap_BeginRoot(const uint8_t *ids,unsigned n,unsigned globals)
{
    uint8_t seen=0;
    if(!scope||!ids||n!=6u||globals>10u)return 0;
    for(unsigned i=0;i<n;++i){
        unsigned r=ids[i];
        if(r<80u||r>85u||(seen&(1u<<(r-80u))))return 0;
        seen|=(uint8_t)(1u<<(r-80u));region_indices[r-80u]=(uint8_t)i;
    }
    global_count=globals;
    if(!option_count()&&!focus)focus=previous_region;
    if(global_index>=option_count())global_index=0;
    refresh_counts();armed=1;ready=0;release_fire=1;cooldown=0;
    InputSDL_ClearDebugWorldPickerBack();
    return 1;
}
void Expanded_WorldMap_EndRoot(void){armed=ready=0;}
int Expanded_WorldMap_DrawRoot(SDL_Renderer *r,float w,float h)
{
    if(!Expanded_WorldMap_RootActive())return 0;
    if(!Expanded_WorldMap_Load(r)||
       !Expanded_WorldMap_Draw(r,w,h,focus,focus?&counts[focus-80u]:NULL,
                               Expanded_NewCareer_WorldMapText)){
        fprintf(stderr,"[world-map] root render failed; native picker retained\n");
        armed=ready=0;return 0;
    }
    ready=1;
    /* Original global choices only, outside crest/legend rectangles. */
    const unsigned n=option_count();
    const unsigned cols=n>5u?6u:n;
    const float sx=w/1664.f,sy=h/936.f;
    for(unsigned i=0;i<n;++i){
        unsigned col=i%cols,row=i/cols;
        unsigned rown=n-row*cols;if(rown>cols)rown=cols;
        const float step=rown>4u?242.f:310.f;
        const float x=832.f+((float)col-((float)rown-1.f)*.5f)*step;
        const float y=882.f+row*26.f;
        const char *name=(const char *)_teamNames[i];
        if(name)Expanded_NewCareer_WorldMapText(r,name,x,y,step*.88f,sx,sy,
            (!focus&&global_index==i)?1:0);
    }
    return 1;
}
int Expanded_WorldMap_Proc(void)
{
    if(!Expanded_WorldMap_RootActive())return 0;
    if(InputSDL_ConsumeDebugWorldPickerBack()||
       _currentKey==27u||_currentKey==127u||_currentKey==8u){
        ExitSelectTeams();_fire=_shortFire=0;_pl1Fire=0;_currentKey=0;
        _fireResetFlag=1;return 1;
    }
    if(!ready)return 1;
    int fire=(_fire||_shortFire)!=0;
    if(!fire)release_fire=0;
    if(fire&&!release_fire){
        release_fire=1;
        if(focus){
            _selectedTeamIndex=(int16_t)region_indices[focus-80u];
            _selectedLeagueIndex=-1;
            _selectedTeamText=(uintptr_t)_countryNames[_selectedTeamIndex];
        }else if(global_count){
            _selectedTeamIndex=-1;_selectedLeagueIndex=(int16_t)global_index;
            _selectedTeamText=(uintptr_t)_teamNames[global_index];
        }else return 1;
        for(unsigned j=1;j<87u;++j){
            MenuEntry *e=&_menuEntries[j];
            if(!e->isInvisible&&!e->isDisabled&&e->fg==_selectedTeamText){_lastSelectedTeam=e->ordinal;break;}
        }
        _chooseTeamsResult=_viewSelectedTeams=_changeTeams=_abortSelectTeams=_exitSelectTeams=0;
        _fireResetFlag=1;SetExitMenuFlag();return 1;
    }
    if(cooldown>0)--cooldown;
    if(!fire&&_menuControlsDirection>=0&&cooldown==0){
        int d=_menuControlsDirection&6;
        if(!focus){
            if(d==0)focus=previous_region;
            else if(d==2&&option_count())global_index=(global_index+1u)%option_count();
            else if(d==6&&option_count())global_index=(global_index+option_count()-1u)%option_count();
        }else if(d==4&&option_count()&&(focus==81u||focus==82u||focus==85u)){
            previous_region=focus;focus=0;
        }else {
            unsigned direction=d==6?0u:d==2?1u:d==0?2u:3u;
            focus=Expanded_WorldMap_Move(focus,direction);
        }
        cooldown=6;
    }
    return 1;
}
#endif
