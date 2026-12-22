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
#include "world_manifest.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

extern void *_competitionsTable[], *_teamNames[], *_countryNames[];
extern uint8_t _selectTeamsMenu[],_chooseTeamsFriendlyMenu[];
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
typedef struct { char code[4]; uintptr_t fg; unsigned x,y,region; } NativeShinyRow;
static NativeShinyRow native_shiny[66];
static int native_region(void)
{
    return scope&&_currentMenuPtr==(uintptr_t)_selectTeamsMenu&&_teamDepthLevel==1u&&
        g_expSelectTeamsCountry>=80u&&g_expSelectTeamsCountry<=85u;
}
void Expanded_RegionMap_SetNativeFlag(unsigned ord,const char *code,unsigned x,unsigned y)
{
    if(!native_region()||ord<21u||ord>=87u)return;
    NativeShinyRow *v=&native_shiny[ord-21u];
    memset(v,0,sizeof *v);
    if(!code||strlen(code)!=3u)return;
    memcpy(v->code,code,3);v->fg=_menuEntries[ord].fg;
    v->x=x;v->y=y;v->region=g_expSelectTeamsCountry;
}
void Expanded_RegionMap_DrawNativeFlags(SDL_Renderer *r,float sx,float sy)
{
    if(!native_region())return;
    extern const char *Expanded_RegionCountryFlagCode(unsigned);
    for(unsigned ord=21;ord<87;++ord){
        const NativeShinyRow *v=&native_shiny[ord-21u];
        const MenuEntry *e=&_menuEntries[ord];
        if(!v->code[0]||v->region!=g_expSelectTeamsCountry||v->fg!=e->fg||e->isInvisible||
           v->y!=e->y||v->x+14u!=e->x+e->dwWidth)continue;
        const char *code=Expanded_RegionCountryFlagCode(ord);
        if(code&&!strcmp(code,v->code))
            Expanded_ShinyFlag_Draw(r,code,v->x*sx,v->y*sy,12.f*sx,8.f*sy,1);
    }
}
/* Temporarily hide international competition entry points from WORLD
 * and all geographic regions; no change to the tournaments themselves. */
enum { MAP_INTERNATIONAL_OPTIONS_ENABLED=1 };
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

/* Geographic UI projection. Never change confederation, TEAM identity or
 * the OG country's row index. Art IDs are 1-based, 0 is region competition. */
static const ExpRegionMapArt *rm_art;
static int16_t rm_rows[EXP_REGION_MAP_MAX];
static unsigned rm_region,rm_focus,rm_previous,rm_choice,rm_global_n,rm_opt,rm_nopt;
static unsigned rm_saved[6]; /* indexed by actual region 80..85 */
static unsigned rm_options[12]; /* 10 native league rows + two native CE region callbacks */
static int rm_armed,rm_ready,rm_release,rm_cooldown;
static ExpRegionMapInfo rm_info,rm_cached[EXP_REGION_MAP_MAX];
static uint8_t rm_cached_valid[EXP_REGION_MAP_MAX];
extern void *_countriesTable[];
extern int Expanded_StartNationalPickerActive(void);
extern int Expanded_StartClubPickerActive(void);
extern int Expanded_NationalWorldButtonInactive(unsigned);
extern uint32_t ExpCeViewer_RegionButton(uint8_t,uint8_t,char *,size_t);
const char *Expanded_RegionMap_Name(unsigned region,unsigned id)
{
    const ExpRegionMapArt *a=Expanded_RegionMap_Art(region);
    if(!a||id<1u||id>a->n)return NULL;
    const ExpRegionMapEntry *e=&a->entries[id-1u];
    if(World_Current()!=WORLD_2627){
        if(region==80u&&!strcmp(e->code,"SRB"))return "YUGOSLAVIA";
        if(region==80u&&!strcmp(e->code,"CZE"))return "CZECH REPUBLIC";
        if(region==80u&&!strcmp(e->code,"MKD"))return "MACEDONIA";
        if(region==81u&&!strcmp(e->code,"SWZ"))return "SWAZILAND";
        if(region==84u&&!strcmp(e->code,"TPE"))return "TAIWAN";
    }
    return e->name;
}
static unsigned rm_find_name(const ExpRegionMapArt *a,const char *s)
{
    if(!a||!s)return 0;
    for(unsigned i=0;i<a->n;++i){
        const ExpRegionMapEntry *e=&a->entries[i];
        if(!strcmp(s,e->name)||(e->alias&&!strcmp(s,e->alias)))return i+1u;
        /* Exact existing OG labels, not fuzzy country-name inference. */
        if(a->region==80u){
            if(!strcmp(e->code,"CZE")&&!strcmp(s,"CZECH REPUBLIC"))return i+1u;
            if(!strcmp(e->code,"MKD")&&!strcmp(s,"MACEDONIA"))return i+1u;
            if(!strcmp(e->code,"IRL")&&!strcmp(s,"IRELAND"))return i+1u;
        }
        if(!strcmp(e->code,"USA")&&!strcmp(s,"U.S.A."))return i+1u;
        if(!strcmp(e->code,"VIN")&&!strcmp(s,"ST. VINCENT"))return i+1u;
    }
    return 0;
}
/* Native club rows point at the authoritative country table, whose
 * packed display names may be truncated. Resolve a missing exact label
 * through its actual FIFA identity, never fuzzy name matching. */
static unsigned rm_find_native_row(const ExpRegionMapArt *a,const char *s)
{
    unsigned id=rm_find_name(a,s);
    if(id||!a||!s||World_Current()!=WORLD_2627)return id;
    const char *code=NULL;
    for(uint32_t j=0;j<WorldManifest_CountryCount();++j){
        const WorldManifestCountry *m=WorldManifest_Country(j);
        if(m&&m->number!=255u&&_countriesTable[m->number]&&
           s==(const char *)_countriesTable[m->number]+1){
            code=m->fifa;break;
        }
    }
    if(!code)for(unsigned j=0;j<EXP_NATIONAL_COUNT;++j){
        const ExpandedNationalRow *r=&kExpandedNational2627[j];
        unsigned home=r->og.teamFileId;
        if(home!=255u&&_countriesTable[home]&&s==(const char *)_countriesTable[home]+1){
            code=r->fifa;break;
        }
    }
    if(!code)return 0;
    for(unsigned j=0;j<a->n;++j)
        if(!strcmp(code,a->entries[j].code))return j+1u;
    return 0;
}
uint8_t Expanded_RegionMap_Home(unsigned region,unsigned id)
{
    const ExpRegionMapArt *a=Expanded_RegionMap_Art(region);
    if(!a||!Expanded_RegionMap_Name(region,id))return 255u;
    unsigned home=255u;
    for(unsigned r=80u;r<=85u;++r){
        const uint8_t *ids=region_countries(r);
        unsigned cap=World_ContinentCountries((uint8_t)r)?64u:44u;
        if(!ids)continue;
        for(unsigned j=0;j<cap&&ids[j]!=255u;++j){
            unsigned c=ids[j];
            if(!_countriesTable[c]||!_competitionsTable[c]||
               rm_find_name(a,(const char *)_countriesTable[c]+1)!=id)continue;
            if(home!=255u&&home!=c)return 255u;
            home=c;
        }
    }
    for(uint32_t j=0;j<WorldManifest_CountryCount();++j){
        const WorldManifestCountry *m=WorldManifest_Country(j);
        if(!m||m->number==255u||strcmp(m->fifa,a->entries[id-1u].code)||
           !_countriesTable[m->number]||!_competitionsTable[m->number])continue;
        if(home!=255u&&home!=m->number)return 255u;
        home=m->number;
    }
    return (uint8_t)home;
}
uint16_t Expanded_RegionMap_NationalRaw(unsigned region,unsigned id)
{
    const ExpRegionMapArt *a=Expanded_RegionMap_Art(region);
    if(!a||!Expanded_RegionMap_Name(region,id)||!ExpandedNational_Active())return 0xffffu;
    for(unsigned i=0;i<EXP_NATIONAL_COUNT;++i)
        if(!strcmp(kExpandedNational2627[i].fifa,a->entries[id-1u].code))
            return ExpandedNational_Raw(&kExpandedNational2627[i]);
    return 0xffffu;
}
/* Paired annual tournaments use their certified previous tournament as the
 * same display family; ordinary versioned profiles already have family. */
static uint32_t rm_family(const ExpCeDef *d)
{
    if(d->annual_aggregate&&d->nsources==1u){
        const ExpCeDef *first=ExpCe_Definition(d->sources[0].competition);
        if(first&&first->world==d->world&&first->country==d->country)
            return first->family?first->family:first->id;
    }
    return d->family?d->family:d->id;
}
/* League/cup are sporting categories, not simply TABLE/KO phases.
 * -1 unknown category; -2 internal/qualification/decider, not a competition
 * in the domestic published list. No inference from display name. */
static int rm_role(const ExpCeDef *d)
{
    if(d->register_only||d->on_demand)return -2;
    if(d->origin==EXP_CE_ORIGIN_LEAGUE||
       WorldManifest_IsDivisionCompetition(d->id)||
       d->annual_aggregate||!strcmp(d->viewer_group,"STATE LEAGUES"))return 0;
    if(!strcmp(d->viewer_group,"CUPS"))return 1;
    if(d->viewer_native_id_plus_one){
        if(d->type!=0u||comp_is_type0_cup((uint8_t)(d->viewer_native_id_plus_one-1u)))return 1;
        return 0;
    }
    if(!d->viewer_button)return -2;
    if(d->type==1u)return 1;
    /* A type-0/2 JSON graph can be a cup OR a league. Require identity
     * metadata rather than inventing the category when a new one appears. */
    return -1;
}
static int rm_live(const ExpCeEdition *e,const ExpCeDef *d,uint16_t world)
{
    return e&&d&&d->world==world&&!d->missing[0]&&d->nphases&&
        e->key.competition.world==world&&!e->block&&!e->successor&&
        e->state>=EXP_CE_ED_PARTICIPANTS&&e->state<EXP_CE_ED_ARCHIVED&&
        e->participant_kind==EXP_PARTICIPANT_CLUB&&!d->register_only;
}
/* Low 16 bits are the existing stable slot+1 domain, not an arbitrary
 * new roster cap. Aliases identify the real club before deduplication. */
static void rm_club(uint8_t *seen,uint8_t country,uint32_t key,int *n)
{
    uint32_t real=WorldManifest_AliasOf(key);
    if(real)key=real;
    unsigned slot=key&0xffffu;
    if((key>>16)!=country||!slot)return;
    unsigned bit=1u<<(slot&7u);
    if(!(seen[slot>>3]&bit)){seen[slot>>3]|=(uint8_t)bit;++*n;}
}
static void rm_legacy_counts(uint8_t home)
{
    void *const *list=(void *const *)_competitionsTable[home];
    uint8_t seen[256]={0};
    if(!list)return;
    rm_info.leagues=rm_info.cups=0;
    int ended=0;
    for(unsigned i=0;i<256u;++i){
        uintptr_t v=(uintptr_t)list[i];
        if(v==(uintptr_t)-1){ended=1;break;}
        if(v==(uintptr_t)-2)continue;
        if(v<256u)break;
        const Competition *d=(const Competition *)v;
        unsigned id=(uint8_t)d->compId;
        if(seen[id]||comp_is_tour_or_friendly(d->compId)||!IsClubTeamsContest(v))continue;
        seen[id]=1;
        if(d->type==0u&&!comp_is_type0_cup(d->compId))
            rm_info.leagues+=((const CompLeagueHeader *)d)->divisionsCount;
        else ++rm_info.cups;
    }
    if(!ended){rm_info.leagues=rm_info.cups=-1;return;}
    /* Historical OG's native home range is the real installed club list. */
    rm_info.clubs=World_CountryCount(home);
}
static void rm_modern_counts(uint8_t home)
{
    uint16_t world=(uint16_t)World_Current();
    const uint32_t nd=ExpCe_DefinitionCount(),ne=ExpCe_EditionCount();
    uint32_t *families=NULL,*pool=NULL,nfamily=0;
    uint8_t seen[8192]={0};
    int leagues=0,cups=0,clubs=0,category_known=1,pool_known=1,loaded=0;
    if(!nd||!ne)return;
    families=(uint32_t*)calloc(nd,sizeof *families);
    /* Reader uses existing 16-bit slot domain; no new hard cap on clubs. */
    pool=(uint32_t*)malloc((size_t)WORLD_CE_SLOTS*sizeof *pool);
    if(!families||!pool)goto done;
    for(uint32_t i=0;i<ne;++i){
        const ExpCeEdition *e=ExpCe_EditionAt(i);
        if(!e||e->state>=EXP_CE_ED_ARCHIVED||e->successor||
           e->key.competition.world!=world||e->block)continue;
        const ExpCeDef *d=ExpCe_Definition(e->def_id);
        if(!d||d->world!=world||d->missing[0]||!d->nphases||d->register_only)continue;
        const int live=rm_live(e,d,world);
        /* A working cup does not disappear in its season break when the
         * CE has created the next edition but has not resolved entrants.
         * Require previous proof of this same profile; no future fixtures
         * or entrants are synthesized, and an expired profile is excluded. */
        const int waiting=e->state==EXP_CE_ED_CREATED&&
            !(d->next_missing[0]&&e->year!=d->first_year)&&
            d->country==home&&ce_kind(d,0)==EXP_PARTICIPANT_CLUB&&ce_profile_active(d);
        if(!live&&!waiting)continue;
        loaded=1;
        for(uint32_t k=0;live&&k<e->nentrants;++k){
            const ExpandedClubKey key=e->entrants[k].club;
            if(key.world==world&&key.kind==EXP_PARTICIPANT_CLUB&&!ExpCe_IsPlaceholderKey(key))
                rm_club(seen,home,key.stable_club,&clubs);
        }
        if(d->country!=home)continue;
        const int role=rm_role(d);
        if(role>=0){
            uint32_t f=rm_family(d),j;
            for(j=0;j<nfamily&&families[j]!=f;++j){}
            if(j==nfamily&&nfamily<nd){
                families[nfamily++]=f;
                if(role==0)++leagues;else ++cups;
            }
        }else if(role==-1)category_known=0;
        if(live&&ExpCe_PoolConfigured(d->id)){
            uint32_t used=0;
            if(ExpCe_CurrentPool(e->key,pool,WORLD_CE_SLOTS,&used)){
                for(uint32_t k=0;k<used;++k)rm_club(seen,home,pool[k],&clubs);
            }else pool_known=0;
        }else if(waiting&&ExpCe_PoolConfigured(d->id))pool_known=0;
    }
    if(loaded){
        rm_info.leagues=category_known?leagues:-1;
        rm_info.cups=category_known?cups:-1;
        rm_info.clubs=pool_known?clubs:-1;
    }
done:
    free(families);free(pool);
}
static void rm_refresh(void)
{
    unsigned f=rm_focus;
    rm_info=(ExpRegionMapInfo){Expanded_RegionMap_Name(rm_region,f),
        rm_region==82u&&f>=3u&&f<=5u?"IN CONCACAF":
        rm_region==85u&&World_Current()==WORLD_2627&&f&&
          !strcmp(rm_art->entries[f-1u].code,"AUS")?"IN AFC":NULL,-1,-1,-1};
    if(!f)return;
    if(rm_cached_valid[f-1u]){rm_info=rm_cached[f-1u];return;}
    uint8_t home=Expanded_RegionMap_Home(rm_region,f);
    if(home!=255u){
        if(World_Current()==WORLD_2627)rm_modern_counts(home);
        else rm_legacy_counts(home);
    }
    rm_cached[f-1u]=rm_info;rm_cached_valid[f-1u]=1u;
}
static int rm_active(void)
{
    return scope&&_currentMenuPtr==(uintptr_t)_selectTeamsMenu&&rm_armed&&
           _teamDepthLevel==1u&&g_expSelectTeamsCountry==rm_region;
}
static void rm_end(void);
/* Automated game check (tools/data_compiler/game_check.py): SWOS_HARNESS_COUNTRY names the country the
 * maps start on, so the check needs no country-specific key sequence. Never set in normal play. */
static unsigned harness_country(unsigned *region)
{
    const char *want=getenv("SWOS_HARNESS_COUNTRY");
    if(!want||!*want)return 0;
    for(unsigned r=80u;r<=85u;++r){
        const ExpRegionMapArt *a=Expanded_RegionMap_Art(r);
        for(unsigned id=1u;a&&id<=a->n;++id)
            if(!strcmp(Expanded_RegionMap_Name(r,id),want)){*region=r;return id;}
    }
    return 0;
}
int Expanded_RegionMap_Begin(unsigned region,unsigned n,unsigned globals)
{
    /* Every visit is a new binding to the current native rows. Never carry
     * a previous armed/ready/selection state through a failed rebind. */
    rm_end();
    const ExpRegionMapArt *a=Expanded_RegionMap_Art(region);
    if(!scope||!a||n>64u||globals>10u){
        fprintf(stderr,"[region-map] BEGIN_REJECT region=%u scope=%d rows=%u globals=%u\n",region,scope,n,globals);
        return 0;
    }
    for(unsigned i=0;i<a->n;++i)rm_rows[i]=-1;
    for(unsigned i=0;i<n;++i){
        unsigned id=rm_find_native_row(a,(const char *)_countryNames[i]);
        /* Never hide an unmatched real native row or map it to another
         * nation. Leave existing OG screen intact on a catalogue mismatch. */
        if(!id||rm_rows[id-1u]>=0||
           ((region==80u||region==81u||region==84u||region==85u)&&!Expanded_RegionMap_IsSelectable(region,id))){
            fprintf(stderr,"[region-map] native row mismatch region=%u row=%u name=%s id=%u\n",
                    region,i,_countryNames[i]?(const char *)_countryNames[i]:"(null)",id);
            return 0;
        }
        rm_rows[id-1u]=(int16_t)i;
    }
    rm_art=a;rm_region=region;
    {unsigned at=0u,id=harness_country(&at);if(id&&at==region)rm_saved[region-80u]=id;}
    rm_focus=rm_previous=rm_saved[region-80u];
    if(!Expanded_RegionMap_IsSelectable(region,rm_focus)){
        rm_focus=rm_previous=a->initial;
        if(!Expanded_RegionMap_IsSelectable(region,rm_focus)){
            /* Initial modern AFG does not exist in original ASIA. Pick
             * the first selectable alphabetically, never a foreign row. */
            rm_focus=0;
            for(unsigned id=1;id<=a->n;++id)
                if(Expanded_RegionMap_IsSelectable(region,id)&&(!rm_focus||
                   strcmp(Expanded_RegionMap_Name(region,id),Expanded_RegionMap_Name(region,rm_focus))<0))rm_focus=id;
            rm_previous=rm_focus;
        }
    }
    rm_global_n=globals;rm_nopt=rm_opt=rm_choice=0;
    rm_armed=1;rm_ready=0;rm_release=1;rm_cooldown=0;
    memset(rm_cached_valid,0,sizeof rm_cached_valid);
    rm_refresh();InputSDL_ClearDebugWorldPickerBack();
    fprintf(stderr,"[region-map] BEGIN region=%u rows=%u globals=%u focus=%u\n",region,n,globals,rm_focus);
    return 1;
}
unsigned Expanded_RegionMap_TakeSelection(void)
{
    unsigned result=rm_choice;rm_choice=0;return result;
}
static void rm_end(void)
{
    if(rm_armed&&Expanded_RegionMap_Art(rm_region))
        rm_saved[rm_region-80u]=rm_focus?rm_focus:rm_previous;
    rm_armed=rm_ready=0;rm_choice=0;
}
static void rm_collect_options(void)
{
    rm_nopt=0;
    if(!MAP_INTERNATIONAL_OPTIONS_ENABLED){
        rm_opt=0;
        if(!rm_focus){rm_focus=rm_previous;rm_refresh();}
        return;
    }
    for(unsigned i=0;i<rm_global_n;++i)if(_teamNames[i])rm_options[rm_nopt++]=i;
    /* Preserve already existing region competition callbacks 87/89;
     * never create another competition, new ID or viewer. */
    if(!Expanded_StartNationalPickerActive()){
        const unsigned ord[2]={87u,89u},slot[2]={1u,0u};
        for(unsigned j=0;j<2u;++j){
            MenuEntry *e=&_menuEntries[ord[j]];
            if(ExpCeViewer_RegionButton((uint8_t)rm_region,(uint8_t)slot[j],NULL,0)&&
               !e->isInvisible&&!e->isDisabled&&e->onSelect&&e->fg)
                rm_options[rm_nopt++]=ord[j];
        }
    }
    if(rm_opt>=rm_nopt)rm_opt=0;
    if(!rm_nopt&&!rm_focus){rm_focus=rm_previous;rm_refresh();}
}
static int rm_draw(SDL_Renderer *r,float w,float h)
{
    if(!Expanded_RegionMap_Draw(r,w,h,rm_region,rm_focus,&rm_info,
                                NULL,
                                Expanded_NewCareer_WorldMapText)){
        fprintf(stderr,"[region-map] region %u render failed (ready=%d focus=%u SDL=%s); native picker retained\n",rm_region,rm_ready,rm_focus,SDL_GetError());
        rm_end();return 0;
    }
    if(!rm_ready){
        rm_collect_options();
        fprintf(stderr,"[region-map] READY region=%u focus=%u options=%u\n",rm_region,rm_focus,rm_nopt);
    }
    rm_ready=1;
    /* Same existing WORLD bottom strip, only for actual OG region choices. */
    const unsigned cols=rm_region==83u?(rm_nopt>2u?2u:rm_nopt):(rm_nopt>5u?6u:rm_nopt);
    for(unsigned i=0;i<rm_nopt;++i){
        const unsigned row=i/cols,col=i%cols;
        unsigned rn=rm_nopt-row*cols;if(rn>cols)rn=cols;
        const float step=rm_region==83u?220.f:rn>4u?242.f:310.f;
        const float centre=rm_region==83u?432.f:832.f;
        const float x=centre+((float)col-((float)rn-1.f)*.5f)*step;
        /* North: keep region choices clear of the Caribbean frame, flags
         * and mirrored A/B legend. Same native options/focus and controls. */
        const float y=rm_region==83u?908.f-(float)(((rm_nopt+cols-1u)/cols)-1u-row)*26.f:
                                      882.f+row*26.f;
        const unsigned opt=rm_options[i];
        const char *name=opt<10u?(const char *)_teamNames[opt]:(const char *)_menuEntries[opt].fg;
        if(name)Expanded_NewCareer_WorldMapText(r,name,x,y,
            step*.88f,w/1664.f,h/936.f,!rm_focus&&rm_opt==i?1:0);
    }
    return 1;
}
/* Horizontal alphabetical UI cycle only; stable art/native IDs. */
static unsigned rm_move(unsigned f,int d)
{
    if(!Expanded_RegionMap_IsSelectable(rm_region,f)||(d!=2&&d!=6))return f;
    const char *name=Expanded_RegionMap_Name(rm_region,f);
    unsigned next=0,wrap=f;
    for(unsigned i=1u;i<=rm_art->n;++i){
        if(!Expanded_RegionMap_IsSelectable(rm_region,i))continue;
        const char *candidate=Expanded_RegionMap_Name(rm_region,i);
        int cmp=strcmp(candidate,name);
        int edge=strcmp(candidate,Expanded_RegionMap_Name(rm_region,wrap));
        if((d==2&&edge<0)||(d==6&&edge>0))wrap=i;
        if((d==2&&cmp>0)||(d==6&&cmp<0)){
            int order=next?strcmp(candidate,Expanded_RegionMap_Name(rm_region,next)):0;
            if(!next||(d==2?order<0:order>0))next=i;
        }
    }
    return next?next:wrap;
}
static void rm_select(void)
{
    if(rm_focus){
        rm_choice=rm_focus;
        _selectedTeamIndex=rm_rows[rm_focus-1u];_selectedLeagueIndex=-1;
        _selectedTeamText=(uintptr_t)(_selectedTeamIndex>=0?_countryNames[_selectedTeamIndex]:
                                       Expanded_RegionMap_Name(rm_region,rm_focus));
    }else if(rm_nopt){
        unsigned opt=rm_options[rm_opt];
        if(opt>=87u){
            /* Existing read-only region competition child owns its own BACK.
             * The parent map is not active while its packed menu is absent. */
            MenuEntry *e=&_menuEntries[opt];
            if(!e->isInvisible&&!e->isDisabled&&e->onSelect){
                _fire=_shortFire=0;_pl1Fire=0;_fireResetFlag=1;
                e->onSelect(e);
                rm_release=1;rm_ready=0;memset(rm_cached_valid,0,sizeof rm_cached_valid);rm_refresh();
                InputSDL_ClearDebugWorldPickerBack();
            }
            return;
        }
        {   /* 22/12/2026: the CE owns the continental club cup (the OG global record is not resident in the
             * CE world and ended in "fixtures unavailable"): open its CE definition by name */
            const char *nm=(const char *)_teamNames[opt];
            extern int ExpCeViewer_OpenDefinition(uint32_t);
            if(nm && !strcmp(nm,"COPA LIBERTADORES")){
                for(uint32_t k=0u;k<ExpCe_DefinitionCount();++k){
                    const ExpCeDef *d=ExpCe_DefinitionAt(k);
                    if(d && d->country==200u && !strcmp(d->name,"COPA LIBERTADORES") &&
                       ExpCeViewer_OpenDefinition(d->id)){
                        _fire=_shortFire=0;_pl1Fire=0;_fireResetFlag=1;
                        rm_release=1;rm_ready=0;memset(rm_cached_valid,0,sizeof rm_cached_valid);rm_refresh();
                        InputSDL_ClearDebugWorldPickerBack();
                        return;
                    }
                }
            }
        }
        _selectedTeamIndex=-1;_selectedLeagueIndex=(int16_t)opt;
        _selectedTeamText=(uintptr_t)_teamNames[opt];
    }else return;
    _lastSelectedTeam=0xffffu;
    for(unsigned j=1u;j<87u;++j){
        MenuEntry *e=&_menuEntries[j];
        if(!e->isInvisible&&!e->isDisabled&&e->fg==_selectedTeamText){
            _lastSelectedTeam=e->ordinal;break;
        }
    }
    _chooseTeamsResult=_viewSelectedTeams=_changeTeams=_abortSelectTeams=_exitSelectTeams=0;
    _fireResetFlag=1;SetExitMenuFlag();
}
static int rm_proc(void)
{
    if(InputSDL_ConsumeDebugWorldPickerBack()||_currentKey==27u||_currentKey==127u||_currentKey==8u){
        rm_choice=0;ExitSelectTeams();_fire=_shortFire=0;_pl1Fire=0;_currentKey=0;
        _fireResetFlag=1;return 1;
    }
    if(!rm_ready)return 1;
    int fire=(_fire||_shortFire)!=0;
    if(!fire)rm_release=0;
    if(fire&&!rm_release){rm_release=1;rm_select();return 1;}
    if(rm_cooldown>0)--rm_cooldown;
    if(!fire&&_menuControlsDirection>=0&&!rm_cooldown){
        int d=_menuControlsDirection&6;
        unsigned before=rm_focus;
        if(!rm_focus){
            if(d==0)rm_focus=rm_previous;
            else if(d==2&&rm_nopt)rm_opt=(rm_opt+1u)%rm_nopt;
            else if(d==6&&rm_nopt)rm_opt=(rm_opt+rm_nopt-1u)%rm_nopt;
        }else{
            /* Vertical input never changes countries; the existing
             * continent competition strip remains separately accessible. */
            if(d==4&&rm_nopt){rm_previous=rm_focus;rm_focus=0;}
            else if(d==2||d==6)rm_focus=rm_move(rm_focus,d);
        }
        if(rm_focus!=before)rm_refresh();
        rm_cooldown=6;
    }
    return 1;
}

void Expanded_WorldMap_SetScope(int enabled)
{
    memset(native_shiny,0,sizeof native_shiny);
    scope=!!enabled;armed=ready=0;focus=previous_region=80;global_index=global_count=0;
    rm_end();rm_art=NULL;rm_region=0u;memset(rm_saved,0,sizeof rm_saved);
    rm_focus=rm_previous=rm_opt=rm_nopt=rm_global_n=0;
    InputSDL_ClearDebugWorldPickerBack();
}
int Expanded_WorldMap_PickerScope(void)
{
    /* START's native club list is part of the same modal for BACK input,
     * but must never activate the WORLD artwork renderer. */
    return scope&&(_currentMenuPtr==(uintptr_t)_selectTeamsMenu||
        (Expanded_StartClubPickerActive()&&_currentMenuPtr==(uintptr_t)_chooseTeamsFriendlyMenu));
}
int Expanded_WorldMap_RootActive(void)
{
    return scope&&_currentMenuPtr==(uintptr_t)_selectTeamsMenu&&armed&&
        _teamDepthLevel==0u&&g_expSelectTeamsCountry==254u;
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
    global_count=MAP_INTERNATIONAL_OPTIONS_ENABLED?globals:0u;
    {unsigned region=0u;if(harness_country(&region))focus=previous_region=region;}
    if(!option_count()&&!focus)focus=previous_region;
    if(global_index>=option_count())global_index=0;
    refresh_counts();armed=1;ready=0;release_fire=1;cooldown=0;
    InputSDL_ClearDebugWorldPickerBack();
    return 1;
}
void Expanded_WorldMap_EndRoot(void){armed=ready=0;rm_end();}
int Expanded_WorldMap_DrawRoot(SDL_Renderer *r,float w,float h)
{
    if(rm_active())return rm_draw(r,w,h);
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
    if(rm_active())return rm_proc();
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
