/* SWOS Expanded — Fase 2: Competition Engine definitions of a world.
 * League divisions from leagues.json + league_calendar.json (OG native
 * rules) and cups / multi-phase competitions from ce_competitions.json.
 * Shared by the runtime (START/CONTINUE) and the data validator test.
 */
#ifdef SWOS_SDL_BUILD
#include "expanded_ce_engine.h"
#include "expanded_ce_admin.h"
#include "expanded_ce_start_history.h"
#include "expanded_ce_shared_pool_data.h"
#include "expanded_universal_json_leagues.h"
#include "swos_io.h"
#include "world.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "expanded_ce_geo.h"
#include "mjson.h"
#include "expanded_start_perf.h"

/* Real-club roster coverage metadata (optional test_clubs.json). Called
 * before roster import for real cup clubs outside every league. Idempotent.
 * Returns 0 on success/absence, -1 malformed. No administrative results. */
int ExpCe_LoadTestClubs(uint16_t world)
{
    int n=0;
        char path[1024];
        const char *rel="data_json/worlds/2627/competitions/test_clubs.json";
        FILE *file=fopen(swos_data_path(rel,path,(uint32_t)sizeof path),"rb");
        ExpCeAdmin_Reset();
        if(file) {
            long size=0;
            char *bytes=NULL;
            n=-1;
            if(fseek(file,0,SEEK_END)==0 && (size=ftell(file))>0 &&
               size<1L*1024L*1024L && fseek(file,0,SEEK_SET)==0 &&
               (bytes=(char *)malloc((size_t)size+1u))!=NULL &&
               fread(bytes,1,(size_t)size,file)==(size_t)size) {
                bytes[size]=0;
                n=ExpCeAdmin_LoadJson(bytes,(int)size,world);
            }
            free(bytes);fclose(file);
            fprintf(stderr,"[ce-engine] TEST_CLUBS world=%s clubs=%d %s\n",
                world==WORLD_2627?"2627":"9697",n,
                n<0?"MALFORMED_NO_ADMIN_RESULTS":"metadata-only administrative-results=OFF");
        }
    return n;
}

/* v00.13.388: verified club positions (optional club_locations.json of the world), the ONLY
 * geographic input of the engine. Returns clubs loaded, -1 malformed, 0 no file. */
int ExpCe_LoadClubLocations(uint16_t world)
{
    char path[1024],rel[96];
    FILE *file;
    int n=0;
    snprintf(rel,sizeof rel,"data_json/worlds/%s/competitions/club_locations.json",world==WORLD_2627?"2627":"9697");
    ExpCeGeo_Clear();
    file=fopen(swos_data_path(rel,path,(uint32_t)sizeof path),"rb");
    if(file) {
        long size=0;
        char *bytes=NULL;
        n=-1;
        if(fseek(file,0,SEEK_END)==0 && (size=ftell(file))>0 && size<16L*1024L*1024L &&
           fseek(file,0,SEEK_SET)==0 && (bytes=(char *)malloc((size_t)size+1u))!=NULL &&
           fread(bytes,1,(size_t)size,file)==(size_t)size) {
            bytes[size]=0;
            n=ExpCeGeo_LoadJson(bytes,(int)size);
        }
        free(bytes);fclose(file);
        fprintf(stderr,"[ce-engine] CLUB_LOCATIONS world=%s verified=%d\n",world==WORLD_2627?"2627":"9697",n);
    }
    return n;
}

/* Definitions: one per league division (leagues.json + league_calendar.json,
 * OG native rules) + data_json/worlds/2627/competitions/ce_competitions.json
 * (cups / multi-phase). Same builder at START and at CONTINUE. */
/* The areas of a country's second tier ("area_exchange" of its league_calendar row), for the club picker that
 * runs before any career exists. Reads the same file the engine loads; no second source of truth. */
static struct { int country; uint32_t areas,n; char name[16][17]; uint16_t slot[256]; uint8_t area[256]; } s_pick={-1,0,0,{{0}},{0},{0}};
static void picker_load(uint8_t country)
{
    char path[1024],*buf=NULL,key[96];
    const char *arr=NULL;
    int al=0,off=0,k,kl,v,vl,t;
    long len=0;
    double x;
    FILE *f;
    if(s_pick.country==(int)country)return;
    s_pick.country=country;s_pick.areas=s_pick.n=0u;
    f=fopen(swos_data_path("data_json/worlds/2627/competitions/league_calendar.json",path,(uint32_t)sizeof path),"rb");
    if(!f)return;
    if(!fseek(f,0,SEEK_END) && (len=ftell(f))>0 && len<0x7fffffffL && !fseek(f,0,SEEK_SET) &&
       (buf=(char *)malloc((size_t)len+1u))!=NULL && fread(buf,1,(size_t)len,f)==(size_t)len &&
       mjson_find(buf,(int)len,"$.leagues",&arr,&al)==MJSON_TOK_ARRAY) {
        while((off=mjson_next(arr,al,off,&k,&kl,&v,&vl,&t))>0) {
            const char *o=NULL,*list=NULL;
            int ol=0,ll=0,ro=0,rk,rkl,rv,rvl,rt;
            if(mjson_find(arr+v,vl,"$.area_exchange",&o,&ol)!=MJSON_TOK_OBJECT ||
               mjson_get_number(arr+v,vl,"$.team_number",&x)<=0 || (int)x!=(int)country)continue;
            while(s_pick.areas<16u) {
                snprintf(key,sizeof key,"$.names[%u]",(unsigned)s_pick.areas);
                if(mjson_get_string(o,ol,key,s_pick.name[s_pick.areas],(int)sizeof s_pick.name[0])<=0)break;
                ++s_pick.areas;
            }
            if(mjson_find(o,ol,"$.clubs",&list,&ll)!=MJSON_TOK_ARRAY)break;
            while((ro=mjson_next(list,ll,ro,&rk,&rkl,&rv,&rvl,&rt))>0 && s_pick.n<256u) {
                char club[24];
                unsigned c=0u,slot=0u;
                if(mjson_get_string(list+rv,rvl,"$.club",club,(int)sizeof club)<=0 ||
                   sscanf(club,"%u:%u",&c,&slot)!=2 || !slot ||
                   mjson_get_number(list+rv,rvl,"$.area",&x)<=0)continue;
                s_pick.slot[s_pick.n]=(uint16_t)(slot-1u);s_pick.area[s_pick.n++]=(uint8_t)x;
            }
            break;
        }
    }
    free(buf);fclose(f);
}
uint32_t ExpCe_PickerAreas(uint8_t country,uint8_t division,const char **names,uint32_t cap)
{
    uint32_t i;
    if(World_Current()!=WORLD_2627 || division!=1u)return 0u;
    picker_load(country);
    for(i=0u;names && i<s_pick.areas && i<cap;++i)names[i]=s_pick.name[i];
    return s_pick.areas;
}
uint32_t ExpCe_PickerClubArea(uint8_t country,uint16_t slot)
{
    uint32_t i;
    picker_load(country);
    for(i=0u;i<s_pick.n;++i)if(s_pick.slot[i]==slot)return s_pick.area[i];
    return 0u;
}
/* START: the regional leagues of a country ("start_league" competitions of
 * ce_competitions.json, user 10/12/2026: STATE LEAGUES; cups never), for the
 * club picker that runs before any career exists. */
#define EXP_START_LEAGUES 40u
static struct { int country; uint32_t n; char title[20];
    struct { char name[18]; unsigned order,nclubs; uint16_t slot[64]; } l[EXP_START_LEAGUES]; } s_start={-1,0,{0},{{{0},0,0,{0}}}};
/* The next {...} of a JSON array, in one pass: mjson_next restarts from the top
 * each time, seconds on a file this size. */
static const char *start_object(const char *p,const char *end,int *len)
{
    const char *from;
    int depth=0,quoted=0;
    while(p<end && *p!='{') { if(*p==']')return NULL;++p; }
    for(from=p;p<end;++p) {
        if(quoted) { if(*p=='\\')++p;else if(*p=='"')quoted=0; }
        else if(*p=='"')quoted=1;
        else if(*p=='{')++depth;
        else if(*p=='}' && !--depth) { *len=(int)(p-from)+1;return from; }
    }
    return NULL;
}
static void start_load(uint8_t country)
{
    char path[1024],*buf=NULL;
    const char *p,*end,*c;
    int vl=0,flag;
    long len=0;
    double x;
    FILE *f;
    if(s_start.country==(int)country)return;
    s_start.country=country;s_start.n=0u;s_start.title[0]=0;
    f=fopen(swos_data_path("data_json/worlds/2627/competitions/ce_competitions.json",path,(uint32_t)sizeof path),"rb");
    if(!f)return;
    if(!fseek(f,0,SEEK_END) && (len=ftell(f))>0 && len<0x7fffffffL && !fseek(f,0,SEEK_SET) &&
       (buf=(char *)malloc((size_t)len+1u))!=NULL && fread(buf,1,(size_t)len,f)==(size_t)len &&
       (buf[len]=0,(p=strstr(buf,"\"competitions\""))!=NULL) && (p=strchr(p,'['))!=NULL) {
        for(end=buf+len,++p;s_start.n<EXP_START_LEAGUES && (c=start_object(p,end,&vl))!=NULL;p=c+vl) {
            const char *list=NULL;
            int ll=0,ro=0,rk,rkl,rv,rvl,rt;
            unsigned order=0u,at;
            flag=0;
            if(mjson_get_bool(c,vl,"$.start_league",&flag)<=0 || !flag ||
               mjson_get_number(c,vl,"$.country",&x)<=0 || (int)x!=(int)country)continue;
            if(mjson_get_number(c,vl,"$.viewer_order",&x)>0)order=(unsigned)x;
            for(at=s_start.n;at && s_start.l[at-1u].order>order;--at)s_start.l[at]=s_start.l[at-1u];
            memset(&s_start.l[at],0,sizeof s_start.l[at]);
            s_start.l[at].order=order;++s_start.n;
            (void)mjson_get_string(c,vl,"$.viewer_short",s_start.l[at].name,(int)sizeof s_start.l[at].name);
            (void)mjson_get_string(c,vl,"$.viewer_group",s_start.title,(int)sizeof s_start.title);
            if(mjson_find(c,vl,"$.first_edition.entrants",&list,&ll)!=MJSON_TOK_ARRAY)continue;
            while((ro=mjson_next(list,ll,ro,&rk,&rkl,&rv,&rvl,&rt))>0 && s_start.l[at].nclubs<64u) {
                char club[24];
                unsigned cc=0u,slot=0u;
                if(mjson_get_string(list+rv,rvl,"$.club",club,(int)sizeof club)<=0 ||
                   sscanf(club,"%u:%u",&cc,&slot)!=2 || cc!=country || !slot)continue;
                s_start.l[at].slot[s_start.l[at].nclubs++]=(uint16_t)(slot-1u);
            }
        }
    }
    free(buf);fclose(f);
}
uint32_t ExpCe_StartLeagues(uint8_t country,const char **names,uint32_t cap,const char **title)
{
    uint32_t i;
    if(World_Current()!=WORLD_2627)return 0u;
    start_load(country);
    for(i=0u;names && i<s_start.n && i<cap;++i)names[i]=s_start.l[i].name;
    if(title)*title=s_start.title;
    return s_start.n;
}
int ExpCe_StartLeagueHas(uint8_t country,uint32_t league,uint16_t slot)
{
    start_load(country);
    if(league>=s_start.n)return 0;
    for(unsigned i=0u;i<s_start.l[league].nclubs;++i)
        if(s_start.l[league].slot[i]==slot)return 1;
    return 0;
}
/* Drop the whitespace that is outside strings, in place (v00.13.462 START speed): league_calendar.json is read by about
 * fifteen loaders that each scan the whole text, and the indented file is three times the size of its data. The result is
 * the same JSON; the loaders only get fewer bytes to walk. Returns the new length. */
static long ce_defs_compact(char *b,long n)
{
    long i,o=0;
    int in=0,esc=0;
    for(i=0;i<n;++i) {
        const char c=b[i];
        if(in) {
            b[o++]=c;
            if(esc)esc=0;
            else if(c=='\\')esc=1;
            else if(c=='"')in=0;
        } else if(c=='"') {
            b[o++]=c;in=1;
        } else if(c!=' ' && c!='\n' && c!='\r' && c!='\t')b[o++]=c;
    }
    b[o]=0;
    return o;
}
int ExpCe_BuildWorldDefinitions(uint16_t world)
{
    uint32_t i,leagues=0u;
    int json=0;
    ExpandedUniversalJsonLeague row;
    ExpCe_Reset();
    for(i=0;ExpandedUniversalJsonLeagues_At(i,&row);++i) {
        ExpCeDef *d=(ExpCeDef *)calloc(1u,sizeof *d);
        ExpCeWindow w;
        uint32_t b;
        if(!d)return 0;
        memset(&w,0,sizeof w);
        if(row.has_calendar) {
            w.first_m=row.first_month;w.first_d=row.first_day;
            w.last_m=row.last_month;w.last_d=row.last_day;
            w.last_year_offset=row.last_year_offset;
            w.weekdays=row.match_weekdays;w.extra_weekdays=row.extra_weekdays;
            w.rest=row.min_rest_days;
            for(b=0;b<row.break_count && b<EXP_CE_MAX_BREAKS;++b) {
                w.breaks[b][0]=row.breaks[b].from_month;w.breaks[b][1]=row.breaks[b].from_day;
                w.breaks[b][2]=row.breaks[b].to_month;w.breaks[b][3]=row.breaks[b].to_day;
                w.break_season[b]=row.breaks[b].season;
            }
            w.nbreaks=(uint8_t)b;
            w.intl=row.intl_breaks;
        }
        (void)ExpCe_LeagueDefinition(world,row.country,
            row.comp_id,row.division,row.divisions,row.declared_clubs,
            row.meetings,row.has_rules?row.points_for_win:0u,row.subs,
            row.bench,row.promoted,row.relegated,row.promoted_po,
            row.relegated_po,row.has_calendar?&w:NULL,d);
        d->phases[0].extras=row.extras;
        d->phases[0].cal=row.cal;   /* v00.13.354, same rules as the START catalog */
        if(row.cal_invalid[0])
            snprintf(d->phases[0].missing,sizeof d->phases[0].missing,"%.79s",row.cal_invalid);
        d->rules_hash=0u;           /* recomputed by ExpCe_AddDefinition */
        if(!row.has_rules)
            snprintf(d->missing,sizeof d->missing,
                     "leagues.json: points_for_win/substitutes/max_subs");
        if(ExpCe_AddDefinition(d))++leagues;
        free(d);
    }
    ExpStartPerf_Mark("defs_leagues_added");
    if(world==WORLD_2627) {
        char path[1024],*bytes=NULL;
        long size=0;
        int finals=-1;
        FILE *file=fopen(swos_data_path("data_json/worlds/2627/competitions/league_calendar.json",
                     path,(uint32_t)sizeof path),"rb");
        if(file) {
            if(fseek(file,0,SEEK_END)==0 && (size=ftell(file))>0 &&
               size<16L*1024L*1024L && fseek(file,0,SEEK_SET)==0 &&
               (bytes=(char *)malloc((size_t)size+1u))!=NULL &&
               fread(bytes,1,(size_t)size,file)==(size_t)size) {
                bytes[size]=0;
                size=ce_defs_compact(bytes,size);
                finals=ExpCe_LoadLeagueFinals(bytes,(int)size,world);
                if(finals>=0) { /* v311: parallel levels, then v310 play-outs (same file) */
                    const int pl=ExpCe_LoadParallelLevels(bytes,(int)size,world);
                    int po=pl<0?-1:ExpCe_LoadLeaguePlayouts(bytes,(int)size,world);
                    ExpStartPerf_Mark("defs_finals_parallel_playouts");
                    if(po>=0) {  /* v311: bottom pools of independent pyramids (config + shared pool clubs) */
                        const int pp=ExpCe_LoadLeaguePools(bytes,(int)size,world);
                        ExpCeSharedPoolData sp={0};
                        fprintf(stderr,"[ce-engine] LEAGUE_POOLS definitions=%d\n",pp);
                        if(pp<0 || !ExpCeSharedPool_Load(&sp))po=-1;
                        else {
                            uint32_t di;
                            for(di=0u;di<ExpCe_DefinitionCount();++di) {
                                const ExpCeDef *dd=ExpCe_DefinitionAt(di);
                                uint32_t keys[EXP_CE_MAX_POOL],kn=0u,ri;
                                if(!dd || !dd->pool_direct)continue;
                                for(ri=0u;ri<sp.n;++ri)
                                    if(sp.rows[ri].country==dd->country && sp.rows[ri].division==dd->division) {
                                        if(kn>=EXP_CE_MAX_POOL){po=-1;break;}
                                        keys[kn++]=sp.rows[ri].key;
                                    }
                                if(po<0)break;
                                if(!ExpCeSharedPool_NativeKeys(dd->country,dd->comp_id,dd->division,keys,&kn,EXP_CE_MAX_POOL) ||
                                   !ExpCe_SetPoolClubs(dd->country,dd->comp_id,dd->division,keys,kn))po=-1;
                            }
                        }
                        ExpCeSharedPool_Free(&sp);
                    }
                    ExpStartPerf_Mark("defs_pools");
                    if(po>=0) {  /* v340: league exchange (top league <-> regional pyramids) */
                        const int xc=ExpCe_LoadLeagueExchanges(bytes,(int)size,world);
                        fprintf(stderr,"[ce-engine] LEAGUE_EXCHANGES definitions=%d\n",xc);
                        if(xc<0)po=-1;
                    }
                    if(po>=0) {  /* v331: real substitution rules per league */
                        const int mo=ExpCe_LoadLeagueMatchOverrides(bytes,(int)size,world);
                        fprintf(stderr,"[ce-engine] LEAGUE_MATCH_OVERRIDES definitions=%d\n",mo);
                        if(mo<0)po=-1;
                    }
                    if(po>=0) {  /* v00.13.410: squad limits of a league (foreigners / ages) */
                        const int sl=ExpCe_LoadLeagueSquadLimits(bytes,(int)size,world);
                        fprintf(stderr,"[ce-engine] LEAGUE_SQUAD_LIMITS definitions=%d\n",sl);
                        if(sl<0)po=-1;
                    }
                    if(po>=0) {
                        const int tb=ExpCe_LoadLeagueTableOverrides(bytes,(int)size,world);
                        fprintf(stderr,"[ce-engine] LEAGUE_TABLE_OVERRIDES definitions=%d\n",tb);
                        if(tb<0)po=-1;
                    }
                    if(po>=0 && ExpCe_LoadLeagueDisciplines(bytes,(int)size,world)<0)po=-1;
                    if(po>=0) {
                        const int regional=ExpCe_LoadRegionalExchanges(bytes,(int)size,world);
                        fprintf(stderr,"[ce-engine] REGIONAL_EXCHANGES definitions=%d\n",regional);
                        if(regional<0)po=-1;
                    }
                    if(po>=0) {
                        const int post=ExpCe_LoadLeaguePostseasons(bytes,(int)size,world);
                        fprintf(stderr,"[ce-engine] LEAGUE_POSTSEASONS definitions=%d\n",post);
                        if(post<0)po=-1;
                    }
                    ExpStartPerf_Mark("defs_overrides_limits_tables");
                    if(po>=0) {
                        const int graphs=ExpCe_LoadNativeGraphs(bytes,(int)size,world);
                        fprintf(stderr,"[ce-engine] NATIVE_GRAPHS definitions=%d\n",graphs);
                        if(graphs<0)po=-1;
                    }
                    fprintf(stderr,"[ce-engine] LEAGUE_PLAYOUTS definitions=%d",po);
                    fputc(10,stderr);
                    if(po<0)finals=-1;
                }
            }
            free(bytes);fclose(file);
        } else finals=0; /* no file: no optional finals (isolated tests, reduced data) */
        fprintf(stderr,"[ce-engine] LEAGUE_FINALS definitions=%d\n",finals);
        if(finals<0){ExpCe_Reset();return -2;}
    }
    {
        char path[1024];
        const char *rel="data_json/worlds/2627/competitions/ce_competitions.json";
        FILE *file=fopen(swos_data_path(rel,path,(uint32_t)sizeof path),"rb");
        if(file) {
            long size=0;
            char *bytes=NULL;
            if(fseek(file,0,SEEK_END)==0 && (size=ftell(file))>0 &&
               size<16L*1024L*1024L && fseek(file,0,SEEK_SET)==0 &&
               (bytes=(char *)malloc((size_t)size+1u))!=NULL &&
               fread(bytes,1,(size_t)size,file)==(size_t)size) {
                bytes[size]=0;
                size=ce_defs_compact(bytes,size);
                json=ExpCe_LoadJsonDefinitions(bytes,(int)size,
                    world,"ce_competitions.json");
            } else json=-1;
            free(bytes);fclose(file);
        }
    }
    ExpStartPerf_Mark("defs_ce_competitions");
    if(world==WORLD_2627 && !ExpCe_ValidatePostseasonLinks(world))return -2;
    ExpStartPerf_Mark("defs_postseason_links");
    if(world==WORLD_2627){
        ExpCeHistoryData h={0};
        if(!ExpCeHistory_Load(&h))return -2;
        for(i=0;i<h.n;++i){
            const ExpCeHistorySeed *s=&h.rows[i];ExpandedEditionKey k={0};
            k.competition.world=world;k.competition.stable_competition=
                ExpCe_LeagueCompetitionId((uint8_t)s->country,(uint8_t)s->comp,(uint8_t)s->div);
            k.start_day=s->start;
            if(!ExpCeTable_HistoryAdd(k,s->played,s->deductions,s->nd)){
                ExpCeHistory_Free(&h);ExpCeTable_HistoryReset();return -2;
            }
        }
        ExpCeHistory_Free(&h);
    }
    (void)ExpCe_LoadTestClubs(world);
    (void)ExpCe_LoadClubLocations(world);
    fprintf(stderr,"[ce-engine] DEFINITIONS world=%s leagues=%lu json=%d "
        "source=leagues.json+league_calendar.json+ce_competitions.json\n",
        world==WORLD_2627?"2627":"9697",(unsigned long)leagues,json);
    if(json<0)fprintf(stderr,"[ce-engine] CE_COMPETITIONS_JSON_MALFORMED "
        "cups/multiphase=NOT_LOADED leagues-unaffected=1\n");
    return json<0?json:(int)leagues;
}
#endif
