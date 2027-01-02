#include "expanded_transfer_agreements.h"
/* JSON-first 2026/27 live path, experimental. Only original OG
 * scoring produces scores: fast view result or actual 50Hz PLAY.
 * This scheduler never ticks OG contests.
 * Missing cup entrants, historical results and invalid dates stay OPEN.
 */
#ifdef SWOS_SDL_BUILD
#include "expanded_universal_live.h"
#include "expanded_start_perf.h" /* v00.13.376 START phase timing */
#include "expanded_universal_world_catalog.h"
#include "expanded_universal_career_dispatch.h"
#include "expanded_universal_car.h"
#include "expanded_universal_native_match.h"
#include "expanded_universal_json_leagues.h"
#include "expanded_ce_engine.h" /* Fase 2: rules, lifecycle, editions */
#include "expanded_fifa_ranking.h"
#include "expanded_ce_discipline.h"
#include "expanded_ce_player_discipline.h"
#include "expanded_player_identity.h"
#include "swos_io.h"
#include "car_writer.h"
#include "expanded_world_live.h"
#include "platform_sdl.h" /* CPU batch progress + monotonic diagnostics only */
#include "play_match_menu.h"
#include "squad_extras.h"
#include "match_sim.h" /* exact OG economic rank arithmetic */
#include "world.h"
extern uint16_t _quitToDos; /* SDL close: do not durably claim another match */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif
ExpPerfProfile g_expPerf;
int g_expPerfEnabled;
static void exp_perf_env_init(void)
{
    static int done;
    if(done)return;
    done=1;
    g_expPerfEnabled=getenv("SWOS_MATCH_PROFILE")!=NULL || getenv("SWOS_DIAGNOSTIC_SESSION")!=NULL;
}
uint64_t ExpPerf_NowUs(void)   /* monotonic microseconds (diagnostics only) */
{
#ifdef _WIN32
    static LARGE_INTEGER freq;
    LARGE_INTEGER c;
    if(!freq.QuadPart)QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&c);
    return freq.QuadPart?(uint64_t)((double)c.QuadPart*1000000.0/(double)freq.QuadPart):0u;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC,&ts);
    return (uint64_t)ts.tv_sec*1000000u+(uint64_t)ts.tv_nsec/1000u;
#endif
}
extern TeamFileEx _careerTeam;
extern uint16_t _gameType,_selTeamNumber;
extern uint16_t _youreSacked; /* sacked = unemployed for every OG reader */
/* RAM-only completed quick matches since last explicit batch checkpoint.
 * Accumulates across FORWARD calls; not a persisted journal field. */
static uint32_t s_cpu_batch_pending;
/* v00.13.376 (user 30/11/2026): an UNEMPLOYED career checkpoints the RAM CPU
 * backlog every 30 civil days instead of the count threshold; an employed
 * career keeps the count threshold plus the durable CLAIMED/COMPLETED saves
 * of every manager match. INT32_MIN = start counting at the next check. */
static int32_t s_last_cpu_flush_day=INT32_MIN;
#define EXP_UNEMPLOYED_CHECKPOINT_DAYS 30
/* Main-thread, shared by ordinary and debug CE advancement; no queue. */
static int s_forward_busy;
/* v292: FNV-1a/64 chain over (event id, score) of the RAM-only quick results
 * since the last durable checkpoint. Logged at each FORWARD end so a controlled
 * crash + CONTINUE + same FORWARD can be compared line by line: identical
 * digest at the same clock day = deterministic backlog recomputation. */
static uint64_t s_backlog_digest;
static void exp_backlog_note(const ExpandedUniversalRegistry *r,
                             const ExpandedUniversalFixture *g)
{
    const ExpandedFixtureLedgerEntry *e=
        ExpandedUniversal_EntryFor((ExpandedUniversalRegistry *)r,g);
    uint64_t h=s_backlog_digest?s_backlog_digest:UINT64_C(14695981039346656037);
    uint64_t v[2];
    unsigned i;
    v[0]=g->event_id;
    v[1]=e?((uint64_t)e->score.home<<48)|((uint64_t)e->score.away<<32)|
          ((uint64_t)e->score.penalties_home<<16)|e->score.penalties_away:0u;
    for(i=0u;i<16u;++i){h^=((const uint8_t *)v)[i];h*=UINT64_C(1099511628211);}
    s_backlog_digest=h;
}
/* RAM-only completed quick results that force a full CAR at the next
 * FORWARD (see exp_universal_live_advance_impl). */
#define EXP_CPU_BATCH_SAVE_THRESHOLD 4000u
/* A DIAGNOSTIC session (AVVIA_DIAGNOSTICA.bat sets SWOS_DIAGNOSTIC_SESSION)
 * checkpoints every 1000 quick results so the short scripted runs reach the
 * automatic snapshot activation AND real mode=ASYNC writes. Same code path,
 * same results; only the checkpoint cadence differs. */
static int exp_live_quiet_match(void)   /* v00.13.376 clean FORWARD timing */
{
    static int cached=-1;
    if(cached<0)cached=getenv("SWOS_DIAGNOSTIC_QUIET_MATCH")!=NULL;
    return cached;
}
static int exp_live_diagnostic(void)
{
    static int cached=-1;
    if(cached<0)cached=getenv("SWOS_DIAGNOSTIC_SESSION")!=NULL;
    return cached;
}
static uint32_t exp_cpu_threshold(void)
{
    return exp_live_diagnostic()?1000u:EXP_CPU_BATCH_SAVE_THRESHOLD;
}
static int s_async_failed; /* last async CAR write failed: next flush is SYNC */

/* Fase 1: the ONLY test of "the manager owns this fixture". A sacked
 * manager keeps _selTeamNumber/_careerTeam of the old club until a new
 * contract (InitCareerClub clears _youreSacked), exactly like every other
 * OG reader treats `_selTeamNumber==0xffff || _youreSacked` as unemployed.
 * Without this check FORWARD after a dismissal stopped on the OLD club's
 * fixture (WAIT_MANAGER) and PLAY MATCH could offer it (RG FORWARD da
 * disoccupato / partita manager assente). */
static int manager_key(ExpandedClubKey *out)
{
    /* v299: a national team manager (OG _isNationalSelector, one job at a
     * time) is the NATIONAL participant of its real OG team number. Same
     * gates as a club manager; NativeTeamKey maps region files 80..85. */
    const uint16_t word=(uint16_t)(
        ((uint16_t)_careerTeam.team.countryNumber<<8) |
        (uint16_t)_careerTeam.team.teamOrdinal);
    return out && _gameType==GAME_TYPE_CAREER && !_youreSacked &&
        _selTeamNumber!=0xffffu && _selTeamNumber==word &&
        ExpandedUniversal_NativeTeamKey(&_careerTeam,out);
}
static const char *exp_live_fixture_state(ExpandedUniversalRegistry *r,
                                          const ExpandedUniversalFixture *f)
{
    const ExpandedFixtureLedgerEntry *e=r && f?ExpandedUniversal_EntryFor(r,f):NULL;
    if(!e)return "NO_LEDGER";
    return e->state==EXP_FIXTURE_SCHEDULED?"SCHEDULED":
           e->state==EXP_FIXTURE_CLAIMED?"CLAIMED":
           e->state==EXP_FIXTURE_PLAYED?"COMPLETED":"UNKNOWN";
}
/* Fase 1 diagnostics: every fault names world, country, competition,
 * edition, stage, date, fixture and clubs, the fixture state before the
 * attempt and after it, the result code and whether the cause is V/I. */
static void exp_live_fault(const char *tag,ExpandedUniversalRegistry *r,
                           const ExpandedUniversalFixture *f,
                           const char *before,int code,const char *cause)
{
    ExpandedWorldDate d={0};
    if(!f) {
        fprintf(stderr,"[universal-fault] %s world=%u fixture=NONE code=%d "
            "clock=%ld recovery=%u cause=%s\n",tag?tag:"FAULT",
            r?(unsigned)r->world:0u,code,
            r?(long)r->scheduler.clock.day_index:-1L,
            r?(unsigned)r->recovery_required:0u,cause?cause:"?");
        return;
    }
    (void)ExpandedWorld_IndexToDate(f->day_index,&d);
    fprintf(stderr,"[universal-fault] %s world=%u country=%u slot=%u "
        "type=%u competition=%lu edition=%ld/%u stage=%u tie=%u leg=%u "
        "date=%04u-%02u-%02u event=%llu home=%lu away=%lu "
        "state-before=%s state-after=%s code=%d recovery=%u cause=%s\n",
        tag?tag:"FAULT",(unsigned)f->key.edition.competition.world,
        (unsigned)f->country,(unsigned)f->slot,
        (unsigned)f->competition_type,
        (unsigned long)f->key.edition.competition.stable_competition,
        (long)f->key.edition.start_day,(unsigned)f->key.edition.sequence,
        (unsigned)f->key.stage,(unsigned)f->key.tie,(unsigned)f->key.leg,
        (unsigned)d.year,(unsigned)d.month,(unsigned)d.day,
        (unsigned long long)f->event_id,
        (unsigned long)f->home.stable_club,(unsigned long)f->away.stable_club,
        before?before:"?",exp_live_fixture_state(r,f),code,
        r?(unsigned)r->recovery_required:0u,cause?cause:"?");
}
int ExpandedUniversalLive_Active(void)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    return World_Current()==WORLD_2627 && r &&
           r->world==WORLD_2627 && r->fixture_count>0u;
}
/* v282: THE world clock. ExpandedUniversalRegistry.scheduler.clock is the
 * single authority for the civil day in WORLD2627; every reader and the
 * legacy mirror (expanded_world_live.c) take the day from here. */
int ExpandedUniversalLive_TodayIndex(int32_t *out)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    if(!out || !r || !ExpandedUniversalLive_Active())return 0;
    *out=r->scheduler.clock.day_index;
    return 1;
}
int ExpandedUniversalLive_Today(ExpandedWorldDate *out)
{
    int32_t day=0;
    return out && ExpandedUniversalLive_TodayIndex(&day) &&
           ExpandedWorld_IndexToDate(day,out);
}
static int exp_universal_clock_provider(int32_t *day)
{
    return ExpandedUniversalLive_TodayIndex(day);
}
/* Explicit registration (v283, replaces the v282 GCC constructor): called
 * from the two places that make a CE registry active, ExpandedUniversal_
 * CarBegin (new career) and ExpandedUniversal_CarRestore (CONTINUE). The
 * LWE mirror asks the CE for the day; the CE never calls LWE. Idempotent;
 * before any registry exists, and in WORLD9697, the provider answers 0. */
void ExpandedUniversalLive_RegisterClock(void)
{
    ExpandedWorldLive_SetClockProvider(exp_universal_clock_provider);
}
int ExpandedUniversalLive_CanRestoreRosters(void)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    uint32_t i;
    if(!ExpandedUniversalLive_Active())return 1;
    /* v00.13.376 (DIAGNOSTICA_SESSIONE_2 SAVE RESTORE FAILED): a future
     * national fixture may still hold a WIN/LOSE play-off placeholder; it has
     * no roster by design and is replaced by the real team when the tie is
     * decided (resolve_placeholders). Same rule the live path already uses. */
    for(i=0;i<r->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        if((!ExpCe_IsPlaceholderKey(f->home) && !ExpandedUniversalCatalog_Roster(f->home)) ||
           (!ExpCe_IsPlaceholderKey(f->away) && !ExpandedUniversalCatalog_Roster(f->away))) {
            fprintf(stderr,"[universal-car-rosters] RESTORE_MISSING_ROSTER event=%llu "
                "home=%lu/%u away=%lu/%u\n",(unsigned long long)f->event_id,
                (unsigned long)f->home.stable_club,(unsigned)f->home.kind,
                (unsigned long)f->away.stable_club,(unsigned)f->away.kind);
            return 0;
        }
    }
    return 1;
}

/* ===================== Fase 2: Competition Engine glue ===================== */
int ExpandedUniversalLive_ClubNameCompare(void *user,ExpandedClubKey a,
                                          ExpandedClubKey b)
{
    /* OG native tie-break: alphabetical club name (DIY_SortLeagueTable) */
    const TeamFileEx *ta=ExpandedUniversalCatalog_Roster(a);
    const TeamFileEx *tb=ExpandedUniversalCatalog_Roster(b);
    (void)user;
    if(ta && tb) {
        const int c=strncmp((const char *)ta->team.teamName,
                            (const char *)tb->team.teamName,
                            sizeof ta->team.teamName);
        if(c)return c;
    }
    return a.stable_club<b.stable_club?-1:a.stable_club>b.stable_club?1:0;
}
static int ce_host_insert(void *u,const ExpandedUniversalFixture *f,uint32_t n)
{(void)u;return ExpandedUniversal_CarInsertFixtures(f,n);}
static int ce_host_prune(void *u,ExpandedEditionKey e)
{(void)u;return ExpandedUniversal_CarPruneEdition(e);}
static int ce_host_hold(void *u,ExpandedEditionKey e,int h)
{(void)u;return ExpandedUniversal_CarHoldEdition(e,h);}
static int ce_host_resched(void *u,uint64_t id,int32_t day)
{(void)u;return ExpandedUniversal_CarRescheduleEvent(id,day);}
static int ce_host_archive(void *u,ExpandedEditionKey e,uint32_t c,uint32_t r,
                           int32_t day)
{(void)u;return ExpandedUniversal_ArchiveCloseEdition(e,c,r,day);}
static int ce_host_club_ok(void *u,ExpandedClubKey k)
{(void)u;return ExpandedUniversalCatalog_Roster(k)!=NULL;}
static uint32_t ce_host_division_clubs(void *u,uint8_t country,uint8_t division,
                                       ExpandedClubKey *out,uint32_t cap)
{(void)u;return ExpandedUniversalCatalog_DivisionClubs(country,division,out,cap);}
/* v00.13.358 ranking shoot-out (EURO Art 20.02) by the ORIGINAL OG QUICK
 * penalty routine; a level draw of the routine is drawn again (bounded) */
static int ce_host_pso(void *u,const ExpandedUniversalFixture *f,uint16_t *ph,uint16_t *pa)
{
    extern void PenaltyShootoutScorerPair(int16_t *outD5,uint16_t *outD6);
    unsigned k;
    (void)u;(void)f;
    for(k=0;k<16u;++k) {
        int16_t p1=0;uint16_t p2=0u;
        PenaltyShootoutScorerPair(&p1,&p2);
        if(p1>=0 && (uint16_t)p1!=p2){*ph=(uint16_t)p1;*pa=p2;return 1;}
    }
    return 0;
}
static const ExpCeHost s_ce_host={ce_host_insert,ce_host_prune,ce_host_hold,
    ce_host_resched,ce_host_archive,ce_host_club_ok,
    ExpandedUniversalLive_ClubNameCompare,NULL,ce_host_division_clubs,ce_host_pso};
const ExpCeHost *ExpandedUniversalLive_EngineHost(void){return &s_ce_host;}

/* Definitions: shared builder (expanded_ce_definitions.c), same at START
 * and CONTINUE, also used by the data validator test. */
static int exp_live_engine_definitions(void)
{
    /* CONTINUE in the same process that already preloaded the valid world:
     * the definitions (same snapshot fingerprint) need not be reloaded; the
     * CAR restore replaces only editions/postponements/annual below. */
    if(ExpCe_WorldDefinitionsActive((uint16_t)World_Current())) {
        ExpStartPerf_Mark("defs_preloaded_kept");
        return 1;
    }
    /* a malformed ce_competitions.json is logged by the builder and leaves
     * only the league definitions: leagues keep their lifecycle */
    return ExpCe_BuildWorldDefinitions((uint16_t)World_Current())!=-2;
}
/* FIFA ranking seed (2627 only): the user-approved 1 July 2026 projection. */
static int exp_live_fifa_seed(int32_t start_day)
{
    char path[1024],*buf=NULL;
    long len;
    int ok=0;
    FILE *f;
    ExpFifa_Reset();
    if(World_Current()!=WORLD_2627)return 1;
    f=fopen(swos_data_path("data_json/worlds/2627/rankings/fifa_nations.json",
                           path,(uint32_t)sizeof path),"rb");
    if(f) {
        if(fseek(f,0,SEEK_END)==0 && (len=ftell(f))>0 && len<0x7fffffffL &&
           fseek(f,0,SEEK_SET)==0 && (buf=(char *)malloc((size_t)len+1u))!=NULL &&
           fread(buf,1,(size_t)len,f)==(size_t)len) {
            buf[len]=0;ok=ExpFifa_LoadSeedJson(buf,(int)len,start_day);
        }
        free(buf);fclose(f);
    }
    fprintf(stderr,"[fifa-ranking] SEED %s nations=%lu week=%ld\n",ok?"LOADED":"MISSING",
        (unsigned long)ExpFifa_Count(),(long)ExpFifa_WeekId());
    return ok;
}
/* Old CAR without a ranking: seed + every PERSISTED eligible result, in
 * event order (no invented match, no silent seed for an advanced career). */
static uint32_t exp_live_fifa_rebuild(const ExpandedUniversalRegistry *r)
{
    uint32_t i,applied=0;
    for(i=0;i<r->scheduler.count;++i) {
        const ExpandedScheduledEvent *ev=&r->scheduler.events[i];
        uint32_t k;
        if(ev->state!=EXP_EVENT_COMPLETE)continue;
        for(k=0;k<r->fixture_count;++k)
            if(r->fixtures[k].event_id==ev->id) {
                const ExpandedFixtureLedgerEntry *e=&r->ledger.entries[k];
                if(e->state==EXP_FIXTURE_PLAYED &&
                   ExpandedUniversal_FifaRecord(&r->fixtures[k],&e->score,NULL)==1)++applied;
                break;
            }
    }
    return applied;
}
/* START: editions of the first season + JSON first editions. */
static int exp_live_engine_start(ExpandedUniversalRegistry *r)
{
    int definitions_ok;
    fprintf(stderr,"[start-phase] ENTER fifa_seed\n");
    (void)exp_live_fifa_seed(r->scheduler.clock.day_index);
    ExpStartPerf_Mark("fifa_seed_done");
    fprintf(stderr,"[start-phase] ENTER ce_definitions\n");
    definitions_ok=ExpCe_BuildWorldDefinitions((uint16_t)World_Current())!=-2;
    ExpStartPerf_Mark("ce_definitions_done");
    if(definitions_ok)fprintf(stderr,"[start-phase] ENTER ce_begin_world\n");
    if(!definitions_ok ||
       !ExpCe_BeginWorld(r,&s_ce_host,(uint16_t)World_Current(),World_FirstYear())) {
        fprintf(stderr,"[ce-engine] BEGIN_FAILED world=%s (leagues still "
            "play their first edition; lifecycle disabled)\n",World_Tag());
        return 0;
    }
    ExpStartPerf_Mark("ce_begin_world");
    fprintf(stderr,"[session] per-match-logs=%s diagnostic=%s\n",
        exp_live_quiet_match()?"OFF_CLEAN_FORWARD":"ON",exp_live_diagnostic()?"ON":"OFF");
    fprintf(stderr,"[start-phase] ENTER player_identity\n");
    ExpandedPlayerIdentity_EnsureBuilt();   /* v00.13.360 shared identity club/national */
    ExpandedPlayerIdentity_InitializeConditions(r->scheduler.clock.day_index);
    ExpStartPerf_Mark("player_identity");
    fprintf(stderr,"[start-phase] ENTER ce_first_tick\n");
    (void)ExpCe_Tick(r,&s_ce_host,r->scheduler.clock.day_index);
    ExpStartPerf_Mark("ce_first_tick");
    return 1;
}
/* v00.13.463 START preload (world 2627 only): the loading screen prepares the
 * same initial world START would build. Consumed once by ChooseTeamAndStartCareer;
 * invalidated by any restore/start/reset; every count must still match. */
static struct {
    int valid;
    uint16_t world, first_year;
    uint32_t clubs, defs, eds, fixtures, events, played;
    int32_t clock_day;
    uint32_t archive;
} s_preload;
void ExpandedStartPreload_Invalidate(void){ s_preload.valid=0; }
int ExpandedStartPreload_Ready(void){ return s_preload.valid!=0; }
void ExpandedStartPreload_Mark(void)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    uint32_t i,played=0u;
    memset(&s_preload,0,sizeof s_preload);
    if(!r)return;
    for(i=0u;i<r->ledger.count;i++)
        if(r->ledger.entries[i].state==EXP_FIXTURE_PLAYED)++played;
    s_preload.world=(uint16_t)World_Current();
    s_preload.first_year=(uint16_t)World_FirstYear();
    s_preload.clubs=ExpandedUniversalCatalog_RosterCount();
    s_preload.defs=ExpCe_DefinitionCount();
    s_preload.eds=ExpCe_EditionCount();
    s_preload.fixtures=r->fixture_count;
    s_preload.events=r->scheduler.count;
    s_preload.played=played;
    s_preload.clock_day=r->scheduler.clock.day_index;
    s_preload.archive=ExpandedUniversal_ArchiveCount();
    s_preload.valid=1;
}
int ExpandedStartPreload_Take(void)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    uint32_t i,played=0u;
    int ok;
    if(!s_preload.valid)return 0;
    s_preload.valid=0;
    if(!r || World_Current()!=WORLD_2627 || World_Current()!=s_preload.world)return 0;
    for(i=0u;i<r->ledger.count;i++)
        if(r->ledger.entries[i].state==EXP_FIXTURE_PLAYED)++played;
    ok = World_FirstYear()==(uint16_t)s_preload.first_year &&
         ExpandedUniversalCatalog_RosterCount()==s_preload.clubs &&
         ExpCe_DefinitionCount()==s_preload.defs &&
         ExpCe_EditionCount()==s_preload.eds &&
         r->fixture_count==s_preload.fixtures &&
         r->scheduler.count==s_preload.events &&
         played==s_preload.played &&
         r->scheduler.clock.day_index==s_preload.clock_day &&
         ExpandedUniversal_ArchiveCount()==s_preload.archive;
    if(!ok)fprintf(stderr,"[start-preload] DISCARDED world/state changed\n");
    return ok;
}
/* CONTINUE: called by the loader once rosters/catalog are back. */
int ExpandedUniversalLive_EngineRestore(void)
{
    ExpandedStartPreload_Invalidate();
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    char *hex;
    if(World_Current()!=WORLD_2627 || !r){ExpFifa_Reset();return 1;}
    if(!exp_live_engine_definitions()) {
        fprintf(stderr,"[ce-engine] RESTORE_FAILED step=DEFINITIONS\n");
        return 0;
    }
    hex=ExpandedUniversal_CarTakeLifecycle();
    if(hex) {
        const int ok=ExpCe_DecodeHex(hex,strlen(hex),(uint16_t)World_Current());
        free(hex);
        if(!ok){fprintf(stderr,"[ce-engine] RESTORE_FAILED step=UL01_DECODE\n");return 0;}
    } else if(!ExpCe_BeginWorld(r,&s_ce_host,(uint16_t)World_Current(),
                                World_FirstYear())) {
        fprintf(stderr,"[ce-engine] RESTORE_FAILED step=REGISTRY_REBUILD\n");
        return 0; /* pre-v296 CAR: rebuilt from the registry */
    }
    fprintf(stderr,"[ce-engine] RESTORED editions=%lu source=%s changed=%d\n",
        (unsigned long)ExpCe_EditionCount(),hex?"UL01":"REGISTRY_REBUILD",
        ExpCe_ValidateAfterRestore(r,&s_ce_host));
    {
        char *fifa=ExpandedUniversal_CarTakeFifa();
        {   /* v00.13.359 player discipline per competition (validated in the preflight) */
            char *pt=ExpandedUniversal_CarTakePlayerDiscipline();
            ExpPd_Reset();
            ExpPid_Reset();
            if(pt && !ExpPd_Decode(pt))fprintf(stderr,"[ce-player-discipline] RESTORE refused\n");
            free(pt);
            ExpandedPlayerIdentity_EnsureBuilt();   /* v00.13.360 old CAR: rebuilt from the rosters */
        }
        {   /* v00.13.355 discipline of real matches (validated in the preflight) */
            char *dt=ExpandedUniversal_CarTakeDiscipline();
            ExpCeDisc_Reset();
            if(dt && !ExpCeDisc_Decode(dt))fprintf(stderr,"[ce-discipline] RESTORE refused\n");
            free(dt);
        }
        if(!exp_live_fifa_seed(r->scheduler.clock.day_index)) {
            fprintf(stderr,"[fifa-ranking] RESTORE seed missing: ranking unavailable\n");
        } else if(fifa) {
            if(!ExpFifa_Decode(fifa)) {
                /* validated in the preflight: only an identity change of the
                 * seed (different 211 nations) can refuse it */
                fprintf(stderr,"[fifa-ranking] RESTORE refused (identity): ranking unavailable\n");
                ExpFifa_Reset();
            } else fprintf(stderr,"[fifa-ranking] RESTORED FR01 events=%lu snapshots=%lu week=%ld\n",
                (unsigned long)ExpFifa_EventCount(),(unsigned long)ExpFifa_SnapshotCount(),
                (long)ExpFifa_WeekId());
        } else {
            const uint32_t n=exp_live_fifa_rebuild(r);
            fprintf(stderr,"[fifa-ranking] OLD_CAR rebuilt from persisted results: "
                "applied=%lu (weekly references restart from the current week)\n",(unsigned long)n);
        }
        free(fifa);
    }
    return 1;
}
/* A refusal BEFORE any claim (rules/roster/tie context/lineup data): block
 * only that edition and its dependents; the rest of the world goes on. */
static int exp_live_local_fault(ExpandedUniversalRegistry *r,
                                const ExpandedUniversalFixture *f,
                                ExpandedUniversalResult res)
{
    const ExpandedFixtureLedgerEntry *e=ExpandedUniversal_EntryFor(r,f);
    if((res!=EXP_UNIVERSAL_INVALID && res!=EXP_UNIVERSAL_BLOCKED) || !e ||
       e->state!=EXP_FIXTURE_SCHEDULED || r->recovery_required)return 0;
    if(!ExpCe_BlockEdition(r,&s_ce_host,f->key.edition,
                           EXP_CE_BLOCK_MATCH_REFUSED,
                           "fixture refused before claim (rules/roster/tie)"))
        return 0;
    exp_live_fault("EDITION_BLOCKED_LOCAL",r,f,"SCHEDULED",(int)res,
        "V:pre-claim-refusal world-continues=1 no-score=1");
    return 1;
}
/* Source fixtures may be grouped by country/league. Install once with
 * indexed validation instead of O(N²) per-fixture Add/Schedule scans. */
static int exp_catalog_event_cmp(const void *aa,const void *bb)
{
    const ExpandedUniversalCatalogFixture *const a=
        *(const ExpandedUniversalCatalogFixture *const *)aa;
    const ExpandedUniversalCatalogFixture *const b=
        *(const ExpandedUniversalCatalogFixture *const *)bb;
    return a->fixture.event_id<b->fixture.event_id?-1:
           a->fixture.event_id>b->fixture.event_id?1:0;
}
static int exp_event_chrono_cmp(const void *aa,const void *bb)
{
    const ExpandedScheduledEvent *a=(const ExpandedScheduledEvent *)aa,
        *b=(const ExpandedScheduledEvent *)bb;
    return ExpandedEvent_Before(a,b)?-1:ExpandedEvent_Before(b,a)?1:0;
}
int ExpandedUniversalLive_Start(void)
{
    ExpandedStartPreload_Invalidate();
    ExpandedUniversalCatalogAudit a={0};
    ExpandedUniversalRegistry *r;
    uint32_t i,registered=0u,skipped=0u;
    const ExpandedUniversalCatalogFixture **ordered=NULL;
    const Uint64 start_ms=Platform_NowMs();
    Uint64 validated_ms;
    if(World_Current()!=WORLD_2627)return 1;
    {s_cpu_batch_pending=0u;s_backlog_digest=0u;} /* new career, never inherit another world */
    if(!ExpandedUniversalCatalog_Audit(&a) || !a.sealed ||
       !a.future_fixtures) {
        fprintf(stderr,"[universal-live] NO_JSON_FIXTURES fail-closed=1\n");
        return 0;
    }
    ExpandedUniversal_CarResetCurrent(); /* in RAM only, not an old CAR file */
    if(!ExpandedUniversal_CarBegin(
        (ExpandedWorldDate){World_FirstYear(),7u,1u},
        a.future_fixtures+a.historical_verified))return 0;
    r=ExpandedUniversal_CarRegistry();
    if(!r)return 0;
#if SIZE_MAX < UINT64_MAX
    if(a.fixtures && (size_t)a.fixtures>
       SIZE_MAX/sizeof *ordered) {
        ExpandedUniversal_CarResetCurrent();
        return 0;
    }
#endif
    ordered=(const ExpandedUniversalCatalogFixture **)malloc(
        (size_t)(a.fixtures?a.fixtures:1u)*sizeof *ordered);
    if(!ordered) {
        ExpandedUniversal_CarResetCurrent();
        return 0;
    }
    for(i=0;i<a.fixtures;++i) {
        const ExpandedUniversalCatalogFixture *f=
            ExpandedUniversalCatalog_Fixture(i);
        if(f && f->seed_continuation && f->date_collision){
            free(ordered);ExpandedUniversal_CarResetCurrent();return 0;
        }
        if(!f || (f->past_at_start && !f->historical_verified) || f->date_collision) {
            ++skipped;
            continue;
        }
        if(registered>=r->fixture_capacity) {
            free(ordered);ExpandedUniversal_CarResetCurrent();return 0;
        }
        ordered[registered++]=f;
    }
    qsort(ordered,(size_t)registered,sizeof *ordered,exp_catalog_event_cmp);
    for(i=0;i<registered;++i) {
        const ExpandedUniversalFixture *f=&ordered[i]->fixture;
        ExpandedFixtureLedgerEntry *claim=&r->ledger.entries[i];
        ExpandedScheduledEvent *event=&r->scheduler.events[i];
        r->fixtures[i]=*f;
        memset(claim,0,sizeof *claim);
        claim->key=f->key;
        claim->state=ordered[i]->historical_verified?EXP_FIXTURE_PLAYED:EXP_FIXTURE_SCHEDULED;
        if(ordered[i]->historical_verified)claim->score=ordered[i]->historical_score;
        *event=(ExpandedScheduledEvent){
            f->event_id,0u,f->day_index,10u,EXP_EVENT_FIXTURE,
            ordered[i]->historical_verified?EXP_EVENT_COMPLETE:EXP_EVENT_PENDING};
    }
    free(ordered);ordered=NULL;
    r->fixture_count=registered;
    r->ledger.count=registered;
    r->scheduler.count=registered;
    r->fixtures_sorted_by_event=1u;
    r->pending_hint=0u;
    qsort(r->scheduler.events,(size_t)registered,
          sizeof *r->scheduler.events,exp_event_chrono_cmp);
    fprintf(stderr,"[start-phase] ENTER registry_validate fixtures=%lu\n",(unsigned long)registered);
    if(!registered || !ExpandedUniversal_ValidateRestore(r)) {
        ExpandedUniversal_CarResetCurrent();
        fprintf(stderr,"[universal-live] REGISTRY_REJECTED no-CAR-write=1\n");
        return 0;
    }
    validated_ms=Platform_NowMs();
    ExpStartPerf_Mark("registry_validated");
    fprintf(stderr,"[universal-perf] START_REGISTRY register=%lu "
        "sorted-validated-ms=%llu no-old-OG=1\n",
        (unsigned long)registered,
        (unsigned long long)(validated_ms-start_ms));
    fprintf(stderr,"[universal-live] ACTIVE world=2627 "
        "owner=JSON_FIXTURE_REGISTRY OG=QUICK_CPU_AND_50HZ_PLAY "
        "registered=%lu skipped=%lu source-complete=%u "
        "cups-missing=%lu historical-unresolved=%lu "
        "day-collisions=%lu roster-restore=NOT_PROVEN\n",
        (unsigned long)registered,(unsigned long)skipped,
        (unsigned)a.source_complete,(unsigned long)a.missing_cup_fixtures,
        (unsigned long)a.prestart_unresolved,
        (unsigned long)a.day_collisions);
    if(!exp_live_engine_start(r)){ExpandedUniversal_CarResetCurrent();return 0;}
    return 1;
}
/* v311: rank_tiebreak==2 (Serie B final / play-out): when the two clubs finished the
 * REGULAR season level on points, the deciding match gets extra time and penalties.
 * Decided by the CE from the regular table BEFORE the match; OG only plays it. */
static int exp_live_equal_regular_points(const ExpandedUniversalFixture *f)
{
    ExpandedUniversalRegistry *const r=ExpandedUniversal_CarRegistry();
    ExpCeTableRules tr;
    ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
    uint32_t n=0u,i;
    int h=-1,a=-1;
    if(!r || !ExpCe_TableRules(f->key.edition,EXP_CE_STAGE(0u,1u),&tr) ||
       !ExpCeTable_Compute(r,f->key.edition,EXP_CE_STAGE(0u,1u),&tr,
           ExpandedUniversalLive_ClubNameCompare,NULL,rows,EXP_CE_MAX_ENTRANTS,&n))return 0;
    for(i=0u;i<n;++i) {
        if(ExpandedClubKey_Equal(rows[i].club,f->home))h=(int)i;
        if(ExpandedClubKey_Equal(rows[i].club,f->away))a=(int)i;
    }
    return h>=0 && a>=0 && rows[h].points==rows[a].points;
}
/* Before claim: use the same canonical CE table for ordinary fixtures,
 * and each participant's own listed table for an inter-group fixture.
 * Original OG threshold (leading row has played >=10), native 16-player
 * price and strict greater-than comparison stay unchanged. */
static int exp_live_economic_table(const ExpandedUniversalFixture *f,
    uint32_t stage,int human,ExpandedClubKey manager,int want_home,int want_away,
    int16_t *home_offset,int16_t *away_offset)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    ExpCeTableRules tr;
    ExpCeTableRow rows[EXP_CE_MAX_ENTRANTS];
    uint16_t prices[EXP_CE_MAX_ENTRANTS],hp=0u,ap=0u;
    uint32_t n=0u;
    int h=-1,a=-1,he=0,ae=0;
    extern uint16_t GetAveragePlayerPrice(TeamFileEx *);
    if(!r || !ExpCe_TableRules(f->key.edition,stage,&tr) ||
       !ExpCeTable_Compute(r,f->key.edition,stage,&tr,
           ExpandedUniversalLive_ClubNameCompare,NULL,rows,EXP_CE_MAX_ENTRANTS,&n) ||
       n<2u)return 0;
    /* Before the OG threshold the table has no economic offset. */
    if(rows[0].played<10u)return 1;
    for(uint32_t i=0;i<n;++i) {
        TeamFileEx *team=human && ExpandedClubKey_Equal(manager,rows[i].club)?
            &_careerTeam:ExpandedUniversalCatalog_Roster(rows[i].club);
        if(!team)return 0; /* no partial price population */
        prices[i]=GetAveragePlayerPrice(team);
        if(ExpandedClubKey_Equal(rows[i].club,f->home)){h=(int)i;hp=prices[i];}
        if(ExpandedClubKey_Equal(rows[i].club,f->away)){a=(int)i;ap=prices[i];}
    }
    if((want_home && h<0) || (want_away && a<0))return 0;
    for(uint32_t i=0;i<n;++i) {he+=prices[i]>hp;ae+=prices[i]>ap;}
    if(want_home)*home_offset=MatchSim_PriceRankOffset((int16_t)(he-h),(int16_t)n);
    if(want_away)*away_offset=MatchSim_PriceRankOffset((int16_t)(ae-a),(int16_t)n);
    return 1;
}
static void exp_live_economic(const ExpandedUniversalFixture *f,
    ExpandedUniversalNativeMatch *ctx,int human,ExpandedClubKey manager)
{
    uint32_t hs,as;
    int16_t h=0,a=0;
    if(!ExpCe_FixtureTableStages(f,&hs,&as))return;
    if(hs==as) {
        if(!exp_live_economic_table(f,hs,human,manager,1,1,&h,&a))return;
    } else {
        if(!exp_live_economic_table(f,hs,human,manager,1,0,&h,&a) ||
           !exp_live_economic_table(f,as,human,manager,0,1,&h,&a))return;
    }
    ctx->economic_home=h;ctx->economic_away=a;
}
static ExpandedUniversalResult run_match(
    const ExpandedUniversalFixture *f,int interactive,int cpu_batch)
{
    ExpandedUniversalNativeMatch ctx={0};
    ExpandedClubKey manager={0};
    const int human=manager_key(&manager);
    const uint16_t game_before=_gameType;
    ExpandedUniversalResult result;
    uint64_t perf_t0;
    if(!f)return EXP_UNIVERSAL_INVALID;
    perf_t0=ExpPerf_Begin();
    {
        /* Fase 2: the rules of THIS fixture (competition + phase) from the
         * CE engine: bench, substitutions, OG discipline mode, knockout
         * extra time / penalties / aggregate / away goals, windows. No
         * rules = refused BEFORE any claim (local block, never a guess). */
        ExpandedUniversalRegistry *const rr=ExpandedUniversal_CarRegistry();
        ExpCeMatchRules mr;
        ExpCeTableRules tr;
        uint8_t kind=0u,meetings=0u,decides=0u;
        uint16_t h1=0u,a1=0u;
        memset(&tr,0,sizeof tr);
        if(!ExpCe_RulesForFixture(f,&mr,&tr) ||
           !ExpCe_FixturePhase(f,&kind,&meetings)) {
            exp_live_fault("RULES_MISSING",rr,f,"SCHEDULED",
                (int)EXP_UNIVERSAL_INVALID,"V:no-valid-rules-for-competition-phase");
            return EXP_UNIVERSAL_INVALID;
        }
        if(!ExpCeTie_MatchContext(rr,f,&mr,&decides,&h1,&a1)) {
            exp_live_fault("TIE_CONTEXT_INVALID",rr,f,"SCHEDULED",
                (int)EXP_UNIVERSAL_INVALID,"V:first-leg-missing-or-not-played");
            return EXP_UNIVERSAL_INVALID;
        }
        /* v309: a TABLE phase whose drawn matches are decided on penalties
         * (table.draw_penalties): OG plays the shoot-out after a level
         * regulation score (same OG context as a single-leg knockout) */
        if(kind==EXP_CE_PHASE_TABLE && tr.draw_penalties && mr.penalties)
            decides=1u;
        ctx.minimum_substitutes=(int16_t)mr.subs;    /* OG minSubs = allowed */
        ctx.maximum_substitutes=(int16_t)mr.bench;   /* OG maxSubs = bench */
        ctx.match_parameters=(int16_t)mr.discipline; /* OG 0x3C / paramD3 */
        ctx.decides_tie=decides;ctx.extra_time=mr.extra_time;
        ctx.penalties=mr.penalties;ctx.away_goals=mr.away_goals;
        if(decides && mr.rank_tiebreak==2u && exp_live_equal_regular_points(f)) {
            ctx.extra_time=1;ctx.penalties=1;   /* level on regular points: played to the end */
        }
        ctx.second_leg=(uint8_t)(mr.legs==2u && f->key.leg==1u);
        ctx.first_leg_home=h1;ctx.first_leg_away=a1;
        ctx.sub_windows=mr.windows;ctx.halftime_free=mr.halftime_free;
        ctx.et_extra_subs=mr.et_extra_subs;ctx.et_extra_windows=mr.et_extra_windows;
        /* OG: a single-meeting league is scored without home advantage; same on neutral ground */
        ctx.og_mode_flag=(uint8_t)(((kind==EXP_CE_PHASE_TABLE && meetings==1u) ||
                                    ExpCe_FixtureNeutral(f))?0xffu:0u);
    }
    ctx.home=human && ExpandedClubKey_Equal(manager,f->home)?
        &_careerTeam:ExpandedUniversalCatalog_Roster(f->home);
    ctx.away=human && ExpandedClubKey_Equal(manager,f->away)?
        &_careerTeam:ExpandedUniversalCatalog_Roster(f->away);
    if(!ctx.home || !ctx.away) {
        exp_live_fault("ROSTER_MISSING",ExpandedUniversal_CarRegistry(),f,
            "SCHEDULED",(int)EXP_UNIVERSAL_INVALID,
            ctx.home?"V:away-roster-not-in-catalog":
                     "V:home-roster-not-in-catalog");
        return EXP_UNIVERSAL_INVALID; /* pre-claim: local block */
    }
    /* existing type0 presentation keeps the OG "LEAGUE" game name */
    ctx.competition_name=f->competition_type==0u?"LEAGUE":"CUP";
    /* The OG goalStats slot is presentation metadata, not CE phase/slot.
     * Resolve only an explicit native competition alias in the manager's
     * real OG competition pointers. Keep the existing default for cases
     * without a unique binding; exact CE scorer identity remains separate. */
    ctx.match_postprocess=0;
    if(ctx.home==&_careerTeam || ctx.away==&_careerTeam) {
        const ExpCeDef *def=ExpCe_Definition(f->key.edition.competition.stable_competition);
        extern uint8_t *_secondaryCompetitionPtr,*_tertiaryCompetitionPtr,*_quaternaryCompetitionPtr;
        const uint8_t *slots[4]={NULL,_secondaryCompetitionPtr,_tertiaryCompetitionPtr,_quaternaryCompetitionPtr};
        unsigned found=0u,matches=0u;
        if(def && def->origin!=EXP_CE_ORIGIN_LEAGUE &&
           def->viewer_native_id_plus_one &&
           def->country==World_FileCountry(_careerTeam.team.countryNumber)) {
            for(unsigned k=1u;k<4u;++k) {
                const uintptr_t a=(uintptr_t)slots[k];
                if(a<256u || a==UINTPTR_MAX || a==UINTPTR_MAX-1u)continue;
                const Competition *rec=(const Competition *)slots[k];
                if((rec->type==1 || rec->type==2) &&
                   (uint16_t)(uint8_t)rec->compId+1u==def->viewer_native_id_plus_one) {
                    found=k;++matches;
                }
            }
        }
        if(matches==1u)ctx.match_postprocess=(int16_t)found;
        else if(def && def->origin!=EXP_CE_ORIGIN_LEAGUE)
            fprintf(stderr,"[ce-og-goal-column] UNRESOLVED def=%u aliases=%u legacy-column=0\n",
                    (unsigned)def->id,matches);
    }
    ctx.interactive=(uint8_t)(interactive!=0);
    ExpPerf_Add(EXP_MPF_RULES,perf_t0);
    perf_t0=ExpPerf_Begin();
    /* Only genuine table phases have a rank; KO remains neutral.
     * The new QUICK CE 2627 model does not consume economic_home/away
     * (removed with the old CalculateViewResult reference); skip the
     * table/price scan for non-interactive 2627 quick fixtures only. */
    if(EXP_CE_STAGE_GROUP(f->key.stage)!=EXP_CE_KO_GROUP &&
       !(World_Current()==WORLD_2627 && !interactive))
        exp_live_economic(f,&ctx,human,manager);
    ExpPerf_Add(EXP_MPF_ECONOMIC,perf_t0);
    perf_t0=ExpPerf_Begin();
    _gameType=GAME_TYPE_CAREER; /* unemployed CPU still uses OG match */
    /* The original quick scorer runs identically in both modes. Only
     * unattended CPU/debug matches may defer CAR until block commit. */
    result=cpu_batch?
        ExpandedUniversal_CareerExecuteNextCpuBatch(f->day_index,&ctx):
        ExpandedUniversal_CareerExecuteNext(f->day_index,&ctx);
    _gameType=game_before;
    ExpPerf_Add(EXP_MPF_EXECUTE,perf_t0);
    /* Detailed successful unattended fixtures belong to the diagnostic log.
     * Retain every failure, manual/manager fixture, and all CAR witnesses. */
    if((exp_live_diagnostic() && !exp_live_quiet_match()) || !cpu_batch || interactive ||
       ctx.home==&_careerTeam || ctx.away==&_careerTeam || result!=EXP_UNIVERSAL_OK)
        fprintf(stderr,"[universal-live] OG_MATCH event=%llu "
            "role=%s result=%d CAR_ONE_WITNESS=1\n",
            (unsigned long long)f->event_id,
            interactive?"MANAGER":"CPU",(int)result);
    return result;
}
/* One full-world atomic CAR for a set of already-completed OG quick games.
 * Nothing in an unfinished block is durable; a process crash restarts the
 * block from the previous CAR, without duplicating a durable result. */
static int exp_live_flush_cpu(ExpandedUniversalRegistry *r)
{
    if(!r)return 0;
    if(!s_cpu_batch_pending)return 1;
    {
        /* Normal flush: the CarWriter thread writes it while the game goes
         * on. After an async failure the next flush is synchronous. */
        const int async=!s_async_failed;
        if(!ExpandedUniversal_CarSaveCpuBatchEx(s_cpu_batch_pending,async)) {
            r->recovery_required=1u;
            fprintf(stderr,"[universal-live] CPU_BATCH_COMMIT_FAILED "
                "recovery=1 previous-CAR-preserved=1\n");
            return 0;
        }
        if(!async)s_async_failed=0; /* a synchronous save is durable again */
    }
    {s_cpu_batch_pending=0u;s_backlog_digest=0u;}
    s_last_cpu_flush_day=r->scheduler.clock.day_index;
    return 1;
}
/* An ASYNC CAR write that failed left its results only in RAM: treat the
 * backlog as unsaved again and make the next flush synchronous. */
static void exp_live_check_async_failure(void)
{
    if(CarWriter_TakeFailure()) {
        s_async_failed=1;
        if(s_cpu_batch_pending<exp_cpu_threshold())
            s_cpu_batch_pending=exp_cpu_threshold();
        fprintf(stderr,"[universal-live] ASYNC_CAR_FAILED backlog-treated-as-"
            "unsaved next-flush=SYNC no-replay=1\n");
    }
}
/* A loaded CAR is already a durable snapshot: transient CPU count resets. */
void ExpandedUniversalLive_ResetCpuBatch(void)
{
    {s_cpu_batch_pending=0u;s_backlog_digest=0u;}
    s_last_cpu_flush_day=INT32_MIN;
    s_async_failed=0;
}
/* OG CAREER board round: the manager's league fixtures of the same edition
 * on the same civil day. OG shows every one of them in its own tabellone
 * (CPU ones with VIEW RESULT), so ordinary FORWARD must stop BEFORE the
 * first of them, not only before the manager's own fixture. Cups keep the
 * previous manager-fixture-only stop (no native CE bracket yet). */
static int exp_live_is_league_round(const ExpandedUniversalFixture *f)
{
    uint8_t kind=0;
    return f && f->competition_type==0u &&
           ExpCe_FixturePhase(f,&kind,NULL) && kind==EXP_CE_PHASE_TABLE;
}
static int exp_live_same_round(const ExpandedUniversalFixture *f,
                               const ExpandedUniversalFixture *mf)
{
    return exp_live_is_league_round(f) && exp_live_is_league_round(mf) &&
           f->day_index==mf->day_index &&
           ExpandedEditionKey_Equal(f->key.edition,mf->key.edition);
}
static const ExpandedUniversalFixture *exp_live_manager_fixture(
    ExpandedUniversalRegistry *r,ExpandedClubKey manager)
{
    const ExpandedUniversalFixture *mf=NULL;
    if(!r || !r->scheduler.count)return NULL;
    if(ExpandedUniversal_NextForClub(r,manager,
           r->scheduler.events[r->scheduler.count-1u].day_index,&mf)!=
       EXP_UNIVERSAL_DUE)return NULL;
    return mf;
}
/* Runs, in the ONE CE chronological order, the pending events of TODAY
 * up to stop_event (included or not). Unattended fixtures only: original
 * OG quick scorer, same RAM CPU batch as FORWARD. Never runs a manager
 * fixture and never moves the civil clock. 2 reached, 1 blocked. */
static int exp_live_drain_today(ExpandedUniversalRegistry *r,int32_t today,
                                uint64_t stop_event,int inclusive,
                                ExpandedClubKey manager)
{
    for(;;) {
        const ExpandedUniversalFixture *g=NULL;
        ExpandedUniversalResult res=ExpandedUniversal_Peek(r,today,&g);
        if(res!=EXP_UNIVERSAL_DUE || !g || g->day_index!=today)return 1;
        if(g->event_id==stop_event && !inclusive)return 2;
        if(ExpandedClubKey_Equal(manager,g->home) ||
           ExpandedClubKey_Equal(manager,g->away))return 1;
        if(_quitToDos)return 1;
        res=run_match(g,0,1);
        if(res!=EXP_UNIVERSAL_OK && exp_live_local_fault(r,g,res))continue;
        if(res!=EXP_UNIVERSAL_OK) {
            r->recovery_required=1u;
            fprintf(stderr,"[universal-live] ROUND_CPU_FAULT event=%llu "
                "CAR_CLAIMED_NO_REPLAY=1\n",(unsigned long long)g->event_id);
            exp_live_fault("ROUND_CPU_FAULT",r,g,"SCHEDULED",(int)res,
                "V:og-quick-or-dispatch-refused");
            return 1;
        }
        { if(s_cpu_batch_pending<UINT32_MAX)++s_cpu_batch_pending; exp_backlog_note(r,g); }
        if(g->event_id==stop_event)return 2;
    }
}
/* One ephemeral profile per call; no clock, RNG or durable state. */
typedef struct {
    Uint64 lifecycle_ms, lifecycle_max_ms, cpu_ms, peek_ms, flush_ms, total_ms;
    Uint64 last_pump_ms, max_pump_gap_ms, last_title_ms;
    unsigned lifecycle_calls, cpu_calls, peek_calls, pump_calls, title_updates;
} ExpForwardPerf;
static ExpandedForwardDebug s_last_fwd_debug;
static uint32_t s_fwd_comp_hash[16384];
static uint32_t s_fwd_comp_count;
static void exp_fwd_comps_reset(void){memset(s_fwd_comp_hash,0,sizeof s_fwd_comp_hash);s_fwd_comp_count=0u;}
static void exp_fwd_note_comp(const ExpandedUniversalFixture *f)
{
    uint32_t key=f?f->key.edition.competition.stable_competition:0u;
    uint32_t h;
    if(!key)return;
    h=(key*2654435761u)&16383u;
    while(s_fwd_comp_hash[h]) {
        if(s_fwd_comp_hash[h]==key)return;
        h=(h+1u)&16383u;
    }
    s_fwd_comp_hash[h]=key;++s_fwd_comp_count;
}
void ExpandedUniversalLive_LastForwardDebug(ExpandedForwardDebug *out)
{
    if(out)*out=s_last_fwd_debug;
}

static void exp_forward_service(ExpForwardPerf *p)
{
    const Uint64 now=Platform_NowMs();
    const Uint64 gap=now-p->last_pump_ms;
    if(p->pump_calls && gap<50u)return;
    if(gap>p->max_pump_gap_ms)p->max_pump_gap_ms=gap;
    Platform_UniversalCpuPump();
    p->last_pump_ms=now;
    ++p->pump_calls;
}

static int exp_forward_tick(ExpandedUniversalRegistry *r,int32_t day,
                            ExpForwardPerf *p)
{
    Uint64 started,elapsed;
    int result;
    exp_forward_service(p);
    started=Platform_NowMs();
    result=ExpCe_Tick(r,&s_ce_host,day);
    extern uint8_t _expandedFacilityLevels[8];
    ExpPid_ConditionDailyRecover(day,_selTeamNumber,
        _selTeamNumber==0xffffu ? 0u : _expandedFacilityLevels[4]);
    elapsed=Platform_NowMs()-started;
    ++p->lifecycle_calls;
    p->lifecycle_ms+=elapsed;
    if(elapsed>p->lifecycle_max_ms)p->lifecycle_max_ms=elapsed;
    if(elapsed>=100u)
        fprintf(stderr,"[universal-perf] LIFECYCLE_SLOW day=%ld elapsed_ms=%llu changes=%d\n",
                (long)day,(unsigned long long)elapsed,result);
    exp_forward_service(p);
    return result;
}

static void exp_forward_report(const ExpForwardPerf *p)
{
    uint32_t tk_seen=0u,tk_skipped=0u,tk_full=0u,tk_total=0u,tk_sleep=0u;
    ExpCe_TickFilterTake(&tk_seen,&tk_skipped,&tk_full);
    ExpCe_TickFilterLast(&tk_total,&tk_sleep);
    fprintf(stderr,"[universal-perf] FORWARD_BREAKDOWN "
        "tick_calls=%u tick_ms=%llu tick_max_ms=%llu tick_seen=%u tick_skipped=%u tick_fullscan=%u "
        "peek_calls=%u peek_ms=%llu cpu_calls=%u cpu_ms=%llu "
        "initial_flush_ms=%llu os_pumps=%u max_pump_gap_ms=%llu title_updates=%u\n",
        p->lifecycle_calls,(unsigned long long)p->lifecycle_ms,
        (unsigned long long)p->lifecycle_max_ms,tk_seen,tk_skipped,tk_full,p->peek_calls,
        (unsigned long long)p->peek_ms,p->cpu_calls,
        (unsigned long long)p->cpu_ms,(unsigned long long)p->flush_ms,
        p->pump_calls,(unsigned long long)p->max_pump_gap_ms,p->title_updates);
    {   /* v00.13.376 exclusive per-match sections (mean microseconds) */
        static const char *nm[EXP_MPF_COUNT]={"rules_tie","economic","prepare","og_run","witness_identity","commit","execute_total","og_calculate_view_result"};
        char line[512];size_t o=0;int k;
        for(k=0;k<EXP_MPF_COUNT && o<sizeof line;++k)
            o+=(size_t)snprintf(line+o,sizeof line-o," %s=%u/%.1fus",nm[k],g_expPerf.n[k],
                g_expPerf.n[k]?(double)g_expPerf.us[k]/(double)g_expPerf.n[k]:0.0);
        fprintf(stderr,"[universal-perf] MATCH_PROFILE%s\n",line);
        s_last_fwd_debug.valid=1u;
        s_last_fwd_debug.matches=(uint32_t)p->cpu_calls;
        s_last_fwd_debug.competitions=s_fwd_comp_count;
        s_last_fwd_debug.elapsed_ms=p->total_ms;
        s_last_fwd_debug.tick_ms=p->lifecycle_ms;
        s_last_fwd_debug.tick_max_ms=p->lifecycle_max_ms;
        s_last_fwd_debug.peek_ms=p->peek_ms;
        s_last_fwd_debug.cpu_ms=p->cpu_ms;
        s_last_fwd_debug.flush_ms=p->flush_ms;
        s_last_fwd_debug.tick_calls=p->lifecycle_calls;
        s_last_fwd_debug.tick_seen=tk_seen;
        s_last_fwd_debug.tick_skipped=tk_skipped;
        s_last_fwd_debug.tick_fullscan=tk_full;
        s_last_fwd_debug.editions_total=tk_total?tk_total:ExpCe_EditionCount();
        s_last_fwd_debug.editions_sleeping=tk_sleep;
        for(k=0;k<EXP_MPF_COUNT;++k) {
            s_last_fwd_debug.prof_n[k]=g_expPerf.n[k];
            s_last_fwd_debug.prof_us[k]=g_expPerf.n[k]?
                (double)g_expPerf.us[k]/(double)g_expPerf.n[k]:0.0;
        }
        memset(&g_expPerf,0,sizeof g_expPerf);
    }
}

extern int32_t Expanded_TransferArrivalDay(uint16_t buyer, int32_t today);

static int loanCompetitionResult(const ExpandedTransferAgreement *a, uint32_t *value)
{
    if (a->loan.condition != EXP_LOAN_TROPHIES && a->loan.condition != EXP_LOAN_POSITION)
        return 0;

    const TeamFileEx *team = ExpandedUniversalCatalog_RosterByRaw(a->buyer);
    ExpandedClubKey club;
    if (!team || !ExpandedUniversalCatalog_KeyOf(team, &club))
        return 0;

    const ExpCeEdition *season = NULL;
    for (uint32_t i = 0; i < ExpCe_EditionCount(); i++) {
        const ExpCeEdition *edition = ExpCe_EditionAt(i);
        if (edition->key.competition.stable_competition != a->loan.competition ||
            edition->key.competition.world != club.world ||
            edition->participant_kind != EXP_PARTICIPANT_CLUB ||
            edition->expiry_day < a->completed_day || edition->expiry_day > a->loan.end_day)
            continue;
        if (!season || edition->key.start_day > season->key.start_day)
            season = edition;
    }
    if (!season || season->state < EXP_CE_ED_COMPLETED || !season->nfinal) {
        /* A trophy must have been awarded by the end of the loan. */
        *value = 0;
        return a->loan.condition == EXP_LOAN_TROPHIES;
    }

    *value = 0;
    for (uint32_t i = 0; i < season->nfinal; i++) {
        if (season->final_order[i] == club.stable_club) {
            *value = a->loan.condition == EXP_LOAN_TROPHIES ? i == 0 : i + 1;
            break;
        }
    }
    return 1;
}

static uint32_t retireClubPlayers(uint16_t club, unsigned year, int forceStarter, uint32_t expiringLoan);

static void applyDueCpuLoans(int32_t day)
{
    if (World_Current() != WORLD_2627 || ExpTransfer_NextLoanEnd() > day)
        return;

    extern int32_t Expanded_ReturnManagedLoan(uint16_t, uint16_t, const char *, uint8_t);
    extern int32_t Expanded_ReceivePurchasedReserve(uint16_t, uint16_t, uint16_t, const PlayerFile *);
    for (size_t i = 0; i < ExpTransfer_Count(); i++) {
        const ExpandedTransferAgreement *a = ExpTransfer_At(i);
        if (!a->loan.kind || a->completed_day < 0 || a->loan.resolution || day < a->loan.end_day)
            continue;
        ExpandedWorldDate expiry;
        if (ExpandedWorld_IndexToDate(a->loan.end_day, &expiry) &&
            retireClubPlayers(a->buyer, expiry.year, 0, a->player)) {
            ExpTransfer_CompleteLoan(i, day, EXP_LOAN_RETIRED);
            continue;
        }
        uint32_t value = 0;
        const int known = ExpTransfer_LoanStatAtExpiry(i, day, &value) || loanCompetitionResult(a, &value);
        const ExpTransferLoanOutcome outcome = ExpTransfer_ResolveLoan(a, day, known, value);
        if (outcome == EXP_LOAN_WAIT)
            continue;
        const ExpPidPerson *person = ExpPid_Get(a->player);
        if (!person || person->club_team != a->buyer)
            continue;

        if (outcome == EXP_LOAN_RETURN) {
            int32_t slot;
            if (a->buyer == _selTeamNumber) {
                slot = Expanded_ReturnManagedLoan(person->club_idx, a->seller,
                                                 person->name, person->nationality);
            } else {
                if (person->club_idx < 16)
                    continue;
                const PlayerFile *p = SquadExtras_PeekCallupRecord(a->buyer, person->club_idx);
                if (!p || p->nationality != person->nationality ||
                    strncmp((const char *)p->playerName, person->name, EXP_PID_NAME))
                    continue;
                slot = a->seller == _selTeamNumber ?
                    Expanded_ReceivePurchasedReserve(a->buyer, person->club_idx, a->seller, p) :
                    SquadExtras_MoveCpuReserve(a->buyer, person->club_idx, a->seller, p);
            }
            if (slot < 0)
                continue;
            ExpPid_SetClubLocation(a->player, a->seller, (uint8_t)slot);
        } else {
            extern int Expanded_SettleLoanBuyout(uint16_t, uint16_t, uint32_t);
            if (Expanded_TransferArrivalDay(a->buyer, day) != day ||
                !Expanded_SettleLoanBuyout(a->buyer, a->seller, a->loan.buyout))
                continue;
        }
        ExpTransfer_CompleteLoan(i, day, outcome);
    }
}

void ExpandedUniversalLive_ApplyTransferArrivals(int32_t day)
{
    if (World_Current() != WORLD_2627 || ExpTransfer_NextArrival() > day)
        return;

    const Uint64 started = Platform_NowMs();
    unsigned arrived = 0;
    for (size_t i = 0; i < ExpTransfer_Count(); i++) {
        const ExpandedTransferAgreement *agreement = ExpTransfer_At(i);
        if (agreement->completed_day != -1 || agreement->arrival_day > day)
            continue;
        const ExpPidPerson *person = ExpPid_Get(agreement->player);
        if (!person || person->club_team != agreement->seller)
            continue;
        const uint8_t sourceSlot = person->club_idx;
        TeamFileEx *sellerTeam = sourceSlot < 16 ?
            ExpandedUniversalCatalog_RosterByRaw(agreement->seller) : NULL;
        const PlayerFile *record = sourceSlot < 16 ?
            (sellerTeam ? &sellerTeam->players[sourceSlot] : NULL) :
            SquadExtras_PeekCallupRecord(agreement->seller, sourceSlot);
        if (!record || record->nationality != person->nationality ||
            strncmp((const char *)record->playerName, person->name, EXP_PID_NAME))
            continue;

        extern uint16_t _selTeamNumber;
        extern int32_t Expanded_ReceivePurchasedReserve(uint16_t,uint16_t,uint16_t,const PlayerFile *);
        extern int32_t Expanded_AddPurchasedPlayerToManagedClub(uint16_t,const PlayerFile *);
        extern int32_t SquadExtras_Bought(uint16_t,uint16_t,const int8_t *);
        extern void Career_RemovePlayerFromTeamInternal(uint16_t,uint16_t);
        int32_t slot;
        if (sellerTeam) {
            if (agreement->seller == _selTeamNumber)
                continue;
            const int32_t promotion = SquadExtras_PromotionSlot(agreement->seller, record);
            if (promotion < 0)
                continue;
            const PlayerFile *reserve = SquadExtras_PeekCallupRecord(agreement->seller, (uint16_t)promotion);
            if (!reserve)
                continue;
            const PlayerFile replacement = *reserve;
            slot = agreement->buyer == _selTeamNumber ?
                Expanded_AddPurchasedPlayerToManagedClub(agreement->buyer, record) :
                SquadExtras_AddCpuArrival(agreement->buyer, record);
            if (slot >= 0) {
                const uint32_t replacementId = ExpPid_ConditionPerson(agreement->seller,
                    (uint8_t)promotion, (const char *)replacement.playerName, replacement.nationality);
                sellerTeam->players[sourceSlot] = replacement;
                sellerTeam->team.playerValuesDirty = TEAM_VALUES_DIRTY;
                ExpTransfer_MarkBaseRosterChanged(agreement->seller);
                Career_RemovePlayerFromTeamInternal(agreement->seller, sourceSlot);
                SquadExtras_Bought(agreement->seller, (uint16_t)promotion, replacement.playerName);
                ExpPid_SetClubLocation(replacementId, agreement->seller, sourceSlot);
            }
        } else {
            slot = agreement->buyer == _selTeamNumber ?
                Expanded_ReceivePurchasedReserve(agreement->seller, sourceSlot,
                                                 agreement->buyer, record) :
                SquadExtras_MoveCpuReserve(agreement->seller, sourceSlot,
                                           agreement->buyer, record);
        }
        if (slot < 0)
            continue;
        ExpPid_SetClubLocation(agreement->player, agreement->buyer, (uint8_t)slot);
        if (ExpTransfer_CompletePurchase(i, agreement->arrival_day))
            arrived++;
    }
    if (arrived || getenv("SWOS_HARNESS_MARKET_BENCH"))
        fprintf(stderr, "[cpu-market-arrivals] day=%ld arrivals=%u elapsed_ms=%llu\n",
                (long)day, arrived, (unsigned long long)(Platform_NowMs() - started));
}

PlayerFile ExpandedUniversalLive_AcademyCandidate(uint16_t club, uint8_t country,
                                   ExpAcademyBatch batch, unsigned index)
{
    uint32_t draw = batch.seed ^ ((index + 1u) * UINT32_C(2654435761));
    draw ^= draw >> 16;
    draw *= UINT32_C(2246822519);
    draw ^= draw >> 13;
    unsigned role = index ? 1u + draw % 7u : 0u;
    PlayerFile player = {0};
    player.nationality = (int8_t)country;
    player.positionAndFace = (uint8_t)(role << PF_POSITION_SHIFT);
    player.price = (int8_t)(3u + (draw >> 8) % 12u);
    player.passing = (int8_t)((draw >> 2) & 3u);
    player.velocityHeading = (int8_t)((draw >> 4) & 0x33u);
    player.tacklingControl = (int8_t)((draw >> 12) & 0x33u);
    player.speedFinishing = (int8_t)((draw >> 20) & 0x33u);
    snprintf((char *)player.playerName, sizeof player.playerName,
             "YOUTH %04X %08lX %u", (unsigned)club, (unsigned long)batch.seed, index + 1u);
    return player;
}

static void promoteCpuAcademyCandidates(const TeamFileEx *team, uint16_t club,
                                        uint8_t country, ExpAcademyBatch batch)
{
    if (club == _selTeamNumber)
        return;

    const PlayerFile *reserves[SQX_MAX];
    uint16_t slots[SQX_MAX];
    const unsigned reserveCount = SquadExtras_PeekBenchRoster(club, reserves, slots);
    unsigned occupied = reserveCount, keepers = 0;
    for (unsigned i = 0; i < reserveCount; i++)
        keepers += !(reserves[i]->positionAndFace & PF_POSITION_MASK);
    for (unsigned i = 0; i < 16; i++) {
        const PlayerFile *p = &team->players[i];
        if (p->playerName[0]) {
            occupied++;
            keepers += !(p->positionAndFace & PF_POSITION_MASK);
        }
    }

    for (unsigned i = 0; i < batch.count && ExpTransfer_HasUnreservedSlot(club, occupied); i++) {
        if ((batch.used_mask & (1u << i)) || (!i && keepers >= 2))
            continue;
        const PlayerFile candidate = ExpandedUniversalLive_AcademyCandidate(club, country, batch, i);
        const int32_t slot = SquadExtras_AddCpuArrival(club, &candidate);
        if (slot < 0)
            break;
        batch.used_mask |= (uint8_t)(1u << i);
        ExpAcademy_SetBatch(club, batch);
        occupied++;
    }
}

static void openAcademyIntakes(int32_t today)
{
    extern int Expanded_OGWorld_CountrySeasonDates(uint8_t, uint16_t,
                                                    ExpandedWorldDate *, ExpandedWorldDate *);
    extern int32_t Expanded_TransferWindowDay(uint16_t, int32_t, int32_t *);
    ExpandedWorldDate date;
    if (World_Current() != WORLD_2627 || !ExpandedWorld_IndexToDate(today, &date))
        return;

    int32_t starts[256] = {0}, closes[256] = {0};
    uint8_t checked[256] = {0};
    const uint32_t count = ExpandedUniversalCatalog_RosterCount();
    for (uint32_t i = 0; i < count; i++) {
        const TeamFileEx *team = ExpandedUniversalCatalog_RosterAt(i);
        if (!team)
            continue;
        const uint8_t file = team->team.countryNumber;
        const uint8_t country = World_FileCountry(file);
        const uint16_t club = (uint16_t)((file << 8) | team->team.teamOrdinal);
        if (!checked[country]) {
            checked[country] = 1;
            closes[country] = -1;
            for (int year = date.year; year >= (int)date.year - 1; year--) {
                ExpandedWorldDate start, expiry;
                int32_t startDay, endDay;
                if (!Expanded_OGWorld_CountrySeasonDates(country, (uint16_t)year,
                        &start, &expiry) ||
                    !ExpandedWorld_DateToIndex(start, &startDay) ||
                    !ExpandedWorld_DateToIndex(expiry, &endDay) ||
                    today < startDay || today > endDay)
                    continue;
                const int32_t first = Expanded_TransferWindowDay(club, startDay, &closes[country]);
                if (first < 0 || first > endDay)
                    closes[country] = -1;
                starts[country] = startDay;
                break;
            }
        }
        if (today > closes[country] || (file >= 80u && file <= 85u))
            continue;

        ExpAcademyBatch batch;
        if (!ExpAcademy_OpenBatch(club, today, &batch) || batch.closes != closes[country]) {
            const uint32_t seed = ((uint32_t)starts[country] * UINT32_C(2654435761) ^
                                   (uint32_t)club * UINT32_C(2246822519)) | 1u;
            batch = (ExpAcademyBatch){seed, closes[country],
                                      (uint8_t)(2u + (seed >> 16) % 3u), 0};
            if (!ExpAcademy_SetBatch(club, batch))
                continue;
        }
        promoteCpuAcademyCandidates(team, club, country, batch);
    }
}

/* Jones et al., Appendix A1 (outfield), Figure 2b All (keepers).
 * Retention in tenths of a percent. Keeper data digitized from the bars. */
static unsigned retirementRate(unsigned age, int keeper)
{
    static const uint16_t outfield[] = {
        1000,999,991,976,957,937,914,898,885,857,836,802,762,716,
        667,620,554,482,382,286,199,128,76,50,31,15,7,2
    };
    static const uint16_t goalkeepers[] = {
        1000,970,970,970,930,930,930,900,890,850,830,790,790,790,
        760,730,710,640,620,530,390,300,220,150,80,60,0
    };
    const unsigned first = keeper ? 17u : 16u;
    if (age <= first)
        return 0;
    const unsigned index = age - first;
    const uint16_t *curve = keeper ? goalkeepers : outfield;
    const size_t count = keeper ? sizeof goalkeepers / sizeof *goalkeepers :
                                  sizeof outfield / sizeof *outfield;
    if (index >= count || !curve[index - 1])
        return 10000;
    return 10000u * (curve[index - 1] - curve[index]) / curve[index - 1];
}

static int retirementDraw(const PlayerFile *p, unsigned year)
{
    extern unsigned ExpandedUniversal_NativePlayerAge(const PlayerFile *, unsigned);
    const int keeper = !(p->positionAndFace & PF_POSITION_MASK);
    const unsigned rate = retirementRate(ExpandedUniversal_NativePlayerAge(p, year), keeper);
    if (!rate)
        return 0;
    uint32_t draw = UINT32_C(2166136261) ^ year ^ (uint8_t)p->nationality;
    for (size_t j = 0; j < sizeof p->playerName && p->playerName[j]; j++)
        draw = (draw ^ (uint8_t)p->playerName[j]) * UINT32_C(16777619);
    draw ^= draw >> 16;
    return draw % 10000u < rate;
}

static int32_t nextRetirementDay(uint16_t club, ExpandedWorldDate date, int32_t today,
                                 unsigned *year)
{
    extern int Expanded_OGWorld_CountrySeasonDates(uint8_t, uint16_t,
                                                    ExpandedWorldDate *, ExpandedWorldDate *);
    const uint8_t country = World_FileCountry((uint8_t)(club >> 8));
    for (unsigned edition = date.year; edition <= (unsigned)date.year + 1u; edition++) {
        ExpandedWorldDate start, expiry;
        int32_t day;
        if (edition > World_FirstYear() &&
            Expanded_OGWorld_CountrySeasonDates(country, (uint16_t)edition, &start, &expiry) &&
            ExpandedWorld_DateToIndex(start, &day) && day > today) {
            *year = start.year;
            return day;
        }
    }
    return -1;
}

static int retirementTransferActive(uint32_t pid)
{
    for (size_t i = 0; i < ExpTransfer_Count(); i++) {
        const ExpandedTransferAgreement *a = ExpTransfer_At(i);
        if (a->player == pid && (a->completed_day < 0 ||
                               (a->loan.kind && !a->loan.resolution)))
            return 1;
    }
    return 0;
}

/* Durable native club records are already written in universal_rosters.
 * Leave a hole in the file so existing slot IDs do not change. */
static uint32_t retireClubPlayers(uint16_t club, unsigned year, int forceStarter, uint32_t expiringLoan)
{
    extern unsigned ExpandedUniversal_NativePlayerAge(const PlayerFile *, unsigned);
    extern void Career_RemovePlayerFromTeamInternal(uint16_t, uint16_t);
    extern uint16_t _careerNumPlayers;
    extern uint8_t _currentMatchPlayers[];
    extern uint8_t *GetPlayer(uint16_t, uint16_t);
    extern void RemovePlayerFromTeam(uint16_t);
    const ExpPidPerson *loanPlayer = expiringLoan ? ExpPid_Get(expiringLoan) : NULL;
    if (expiringLoan && (!loanPlayer || loanPlayer->club_team != club))
        return 0;
    const unsigned loanSlot = loanPlayer ? loanPlayer->club_idx : UINT8_MAX;
    const int managed = club == _selTeamNumber;
    TeamFileEx *team = managed ? &_careerTeam : ExpandedUniversalCatalog_RosterByRaw(club);
    if (!team)
        return 0;

    unsigned active = 0, keepers = 0;
    uint16_t slots[32];
    unsigned total;
    if (managed) {
        total = _careerNumPlayers;
        if (total > 32)
            return 0;
        for (unsigned i = 0; i < total; i++) {
            slots[i] = _currentMatchPlayers[i];
            const PlayerFile *p = (const PlayerFile *)(GetPlayer(club, slots[i]) + sizeof(TeamFile));
            keepers += !(p->positionAndFace & PF_POSITION_MASK);
        }
    } else {
        const PlayerFile *reserves[SQX_MAX];
        const unsigned n = SquadExtras_PeekBenchRoster(club, reserves, slots);
        for (unsigned i = 0; i < n; i++)
            keepers += !(reserves[i]->positionAndFace & PF_POSITION_MASK);
        for (unsigned i = 0; i < 16; i++) {
            const PlayerFile *p = &team->players[i];
            if (p->playerName[0] && (uint8_t)p->playerName[0] != 0xffu) {
                active++;
                keepers += !(p->positionAndFace & PF_POSITION_MASK);
            }
        }
        total = active + n;
    }
    const unsigned limit = managed ? total : 16 + SQX_MAX;
    for (unsigned row = 0; row < limit; row++) {
        const unsigned i = managed ? slots[row] : row;
        if (expiringLoan && i != loanSlot)
            continue;
        const PlayerFile *p = managed ?
            (const PlayerFile *)(GetPlayer(club, (uint16_t)i) + sizeof(TeamFile)) :
            i < 16 ? &team->players[i] : SquadExtras_PeekCallupRecord(club, (uint16_t)i);
        if (!p || !p->playerName[0] || (uint8_t)p->playerName[0] == 0xffu ||
            (!expiringLoan && (p->positionAndFace & PF_LOAN)))
            continue;
        const int keeper = !(p->positionAndFace & PF_POSITION_MASK);
        const unsigned age = ExpandedUniversal_NativePlayerAge(p, year);
        if (forceStarter && (!managed || row >= 11 || keeper))
            continue;
        if (!forceStarter && !retirementDraw(p, year))
            continue;
        const uint32_t pid = ExpPid_ConditionPerson(club, (uint8_t)i,
            (const char *)p->playerName, p->nationality);
        const ExpPidPerson *person = ExpPid_Get(pid);
        if (!person || (person->status != EXP_PID_CLUB_ONLY &&
                        person->status != EXP_PID_LINKED) ||
            (expiringLoan ? pid != expiringLoan : retirementTransferActive(pid)))
            continue;

        if (total <= 16 || (!managed && i < 16 && active <= 11) ||
            (keeper && keepers <= 2)) {
            if (getenv("SWOS_HARNESS_SEED") && getenv("SWOS_HARNESS_RETIREMENT_YEARS"))
                fprintf(stderr, "[retirement-test-deferred] club=%04x slot=%u players=%u keepers=%u\n",
                        club, i, total, keepers);
            continue;
        }

        if (person->status == EXP_PID_LINKED) {
            TeamFileEx *national = ExpandedUniversalCatalog_RosterByRaw(person->nat_team);
            if (!national || person->nat_idx >= 16)
                continue;
            PlayerFile *callup = &national->players[person->nat_idx];
            if (callup->nationality != person->nationality ||
                strncmp((const char *)callup->playerName, person->name, EXP_PID_NAME))
                continue;
            memset(callup, 0, sizeof *callup);
            national->team.playerValuesDirty = TEAM_VALUES_DIRTY;
            ExpTransfer_MarkBaseRosterChanged(person->nat_team);
            ExpPid_DetachNational(pid);
        }

        if (!managed)
            Career_RemovePlayerFromTeamInternal(club, (uint16_t)i);
        if (ExpTransfer_ListedPlayer(club) == pid)
            ExpTransfer_SetListedPlayer(club, 0);
        ExpPid_SetClubLocation(pid, UINT16_MAX, UINT8_MAX);
        fprintf(stderr, "[career-retirement] club=%04x slot=%u age=%u player=%.22s\n",
                club, i, age, (const char *)p->playerName);
        if (managed) {
            RemovePlayerFromTeam((uint16_t)i);
        } else if (i < 16) {
            memset(&team->players[i], 0, sizeof team->players[i]);
            ExpTransfer_MarkBaseRosterChanged(club);
            active--;
        } else {
            SquadExtras_Bought(club, (uint16_t)i, p->playerName);
        }
        team->team.playerValuesDirty = TEAM_VALUES_DIRTY;
        total--;
        keepers -= (unsigned)keeper;
        if (forceStarter || expiringLoan)
            return pid;
    }
    return 0;
}

#if SWOS_TEST_RULES
uint32_t ExpandedUniversalLive_TestManagedRetirement(void)
{
    ExpandedWorldDate date;
    int32_t today;
    if (!ExpandedUniversalLive_TodayIndex(&today) ||
        !ExpandedWorld_IndexToDate(today, &date))
        return 0;
    return retireClubPlayers(_selTeamNumber, date.year, 1, 0);
}
#endif

static void applyClubRetirements(int32_t previous, int32_t today)
{
    extern int Expanded_OGWorld_CountrySeasonDates(uint8_t, uint16_t,
                                                    ExpandedWorldDate *, ExpandedWorldDate *);
    ExpandedWorldDate date;
    if (World_Current() != WORLD_2627 || previous >= today ||
        !ExpandedWorld_IndexToDate(today, &date))
        return;

    uint8_t checked[256] = {0};
    uint16_t retirementYear[256] = {0};
    const uint32_t count = ExpandedUniversalCatalog_RosterCount();
    for (uint32_t i = 0; i < count; i++) {
        const TeamFileEx *team = ExpandedUniversalCatalog_RosterAt(i);
        if (!team)
            continue;
        const uint8_t file = team->team.countryNumber;
        if (file >= 80u && file <= 85u)
            continue;
        const uint8_t country = World_FileCountry(file);
        if (!checked[country]) {
            checked[country] = 1;
            for (int year = (int)date.year - 1; year <= date.year; year++) {
                ExpandedWorldDate start, expiry;
                int32_t startDay;
                if (year > World_FirstYear() &&
                    Expanded_OGWorld_CountrySeasonDates(country, (uint16_t)year, &start, &expiry) &&
                    ExpandedWorld_DateToIndex(start, &startDay) &&
                    previous < startDay && startDay <= today) {
                    retirementYear[country] = start.year;
                    break;
                }
            }
        }
        if (retirementYear[country])
            retireClubPlayers((uint16_t)((file << 8) | team->team.teamOrdinal),
                                 retirementYear[country], 0, 0);
    }
}

static int exp_universal_live_advance_impl(ExpandedWorldDate target,
                                           int debug_autosim_manager,
                                           ExpForwardPerf *perf)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    int32_t to=0,from=0;
    uint32_t cpu_batch_count=0u;
    exp_perf_env_init();
    exp_fwd_comps_reset();
    /* The CE clock is the only world clock (v282): no LWE state is read. */
    if(!ExpandedUniversalLive_Active() || !r || r->recovery_required ||
       !ExpandedUniversalLive_TodayIndex(&from) ||
       !ExpandedWorld_DateToIndex(target,&to) || to<from)return 0;
    /* v286 (user 23/11/2026): the weekly FORWARD no longer pays a full CAR
     * save. With ~800 CPU quick results a week the old 512 threshold fired on
     * EVERY forward (0.75 s of a 1.3 s call), although the manager's own
     * VIEW RESULT / PLAY already persists every pending result in one atomic
     * CAR. A save now happens at the manager's match, on quit/menu exit and
     * existing autosaves, and when this RAM-only backlog reaches the bound
     * below (about five weeks). A crash loses at most the backlog; CONTINUE
     * recomputes it from the previous complete CAR, never replaying a
     * durable result. */
    exp_live_check_async_failure();
    {   ExpandedClubKey mk;
        const int employed=manager_key(&mk);
        const int32_t today=r->scheduler.clock.day_index;
        int due;
        if(employed)due=s_cpu_batch_pending>=exp_cpu_threshold();
        else {
            if(s_last_cpu_flush_day==INT32_MIN)s_last_cpu_flush_day=today;
            due=s_cpu_batch_pending && (s_async_failed ||
                today-s_last_cpu_flush_day>=EXP_UNEMPLOYED_CHECKPOINT_DAYS);
        }
    if(due) {
        const Uint64 started=Platform_NowMs();
        const int flushed=exp_live_flush_cpu(r);
        perf->flush_ms+=Platform_NowMs()-started;
        if(!flushed)return 0;
    }
    }
    /* The manager fixture is never executed by ordinary FORWARD, so its
     * round anchor cannot change inside this call. DEBUG keeps old path. */
    ExpandedUniversalFixture round_anchor_copy;
    const ExpandedUniversalFixture *round_anchor=NULL;
    int day_has_results=0;
    int32_t ticked_day=r->scheduler.clock.day_index;
    openAcademyIntakes(ticked_day);
    ExpandedUniversalLive_ApplyTransferArrivals(ticked_day);
    applyDueCpuLoans(ticked_day);
    /* Fase 2 lifecycle (phases, closures, new editions) at each civil day
     * the FORWARD reaches; never plays a match. */
    (void)exp_forward_tick(r,ticked_day,perf);
    {
        ExpandedClubKey round_manager={0};
        const ExpandedUniversalFixture *mf=NULL;
        if(!debug_autosim_manager && manager_key(&round_manager))
            mf=exp_live_manager_fixture(r,round_manager);
        if(mf){round_anchor_copy=*mf;round_anchor=&round_anchor_copy;}
    }
    for(;;) {
        const ExpandedUniversalFixture *f=NULL;
        const Uint64 peek_started=Platform_NowMs();
        ExpandedUniversalResult res=ExpandedUniversal_Peek(r,to,&f);
        perf->peek_ms+=Platform_NowMs()-peek_started;
        ++perf->peek_calls;
        ExpandedWorldDate day={0};
        ExpandedClubKey manager={0};
        /* Close completed phases on the day of their last result, before
         * jumping over a narrow date window. Tick can reallocate fixtures. */
        if(day_has_results && (res==EXP_UNIVERSAL_EMPTY ||
           (res==EXP_UNIVERSAL_DUE && f && f->day_index>ticked_day))) {
            ExpandedClubKey rm={0};
            const ExpandedUniversalFixture *mf=NULL;
            day_has_results=0;
            (void)exp_forward_tick(r,ticked_day,perf);
            round_anchor=NULL;
            if(!debug_autosim_manager && manager_key(&rm))
                mf=exp_live_manager_fixture(r,rm);
            if(mf){round_anchor_copy=*mf;round_anchor=&round_anchor_copy;}
            continue;
        }
        if(res==EXP_UNIVERSAL_DUE && f && f->day_index!=ticked_day) {
            /* new civil day: lifecycle first (may add fixtures), then peek
             * again so newly generated earlier events keep CE order */
            applyClubRetirements(ticked_day, f->day_index);
            ticked_day=f->day_index;
            r->scheduler.clock.day_index=f->day_index;
            ExpandedUniversalLive_ApplyTransferArrivals(ticked_day);
            applyDueCpuLoans(ticked_day);
            if(exp_forward_tick(r,ticked_day,perf)>0) {
                ExpandedClubKey rm={0};
                const ExpandedUniversalFixture *mf=NULL;
                round_anchor=NULL;
                if(!debug_autosim_manager && manager_key(&rm))
                    mf=exp_live_manager_fixture(r,rm);
                if(mf){round_anchor_copy=*mf;round_anchor=&round_anchor_copy;}
                continue;
            }
        }
        if(res==EXP_UNIVERSAL_EMPTY) {
            r->scheduler.clock.day_index=to; /* CE clock only */
            if(ticked_day!=to) {
                applyClubRetirements(ticked_day, to);
                ticked_day=to;
                ExpandedUniversalLive_ApplyTransferArrivals(ticked_day);
                applyDueCpuLoans(ticked_day);
                if(exp_forward_tick(r,to,perf)>0) {
                    ExpandedClubKey rm={0};
                    const ExpandedUniversalFixture *mf=NULL;
                    round_anchor=NULL;
                    if(!debug_autosim_manager && manager_key(&rm))
                        mf=exp_live_manager_fixture(r,rm);
                    if(mf){round_anchor_copy=*mf;round_anchor=&round_anchor_copy;}
                    continue;
                }
            }
            /* A FORWARD stop is not an autosave. Quick CPU scores below the
             * batch limit stay in RAM until a later durable checkpoint. */
            return 1;
        }
        if(res!=EXP_UNIVERSAL_DUE || !f ||
           f->day_index<r->scheduler.clock.day_index ||
           !ExpandedWorld_IndexToDate(f->day_index,&day)) {
            r->recovery_required=1u;
            fprintf(stderr,"[universal-live] ADVANCE_BLOCKED code=%d "
                "no-old-OG-tick=1 no-replay=1\n",(int)res);
            exp_live_fault("ADVANCE_BLOCKED",r,f,f?exp_live_fixture_state(r,f):
                "NONE",(int)res,res==EXP_UNIVERSAL_RECOVERY?
                "V:registry-recovery(claimed/past-pending/mismatch)":
                "V:peek-not-due");
            return 0;
        }
        r->scheduler.clock.day_index=f->day_index; /* CE clock only */
        const int manager_due=manager_key(&manager) &&
            (ExpandedClubKey_Equal(manager,f->home) ||
             ExpandedClubKey_Equal(manager,f->away));
        if((manager_due || exp_live_same_round(f,round_anchor)) &&
           !debug_autosim_manager) {
            fprintf(stderr,"[universal-live] WAIT_MANAGER event=%llu "
                "date=%04u-%02u-%02u role=%s one-calendar=1\n",
                (unsigned long long)f->event_id,
                (unsigned)day.year,(unsigned)day.month,(unsigned)day.day,
                manager_due?"MANAGER_FIXTURE":"OG_BOARD_ROUND_CPU");
            return 1;
        }
        /* A Windows close during a long CPU batch must not start/CLAIM
         * the NEXT fixture after the quit request was already observed. */
        exp_forward_service(perf);
        if(_quitToDos) {
            if(!exp_live_flush_cpu(r))return 0;
            fprintf(stderr,"[universal-live] CPU_BATCH_EXIT_REQUESTED "
                "before-next-claim=1 preserved-CAR=1 no-replay=1\n");
            return 0;
        }
        {
            Uint64 started_ms, elapsed_ms;
            ExpandedUniversalResult match_result;
            /* Keep one title across the batch, refresh at most every 100ms.
             * Both public wrappers restore it even on an early return. */
            ++cpu_batch_count;
            started_ms=Platform_NowMs();
            if(!perf->title_updates || started_ms-perf->last_title_ms>=100u) {
                Platform_UniversalCpuProgress(cpu_batch_count);
                perf->last_title_ms=started_ms;
                ++perf->title_updates;
            }
            started_ms=Platform_NowMs();
            match_result=run_match(f,0,1); /* original OG quick, RAM batch */
            elapsed_ms=Platform_NowMs()-started_ms;
            perf->cpu_ms+=elapsed_ms;
            ++perf->cpu_calls;
            if((exp_live_diagnostic() && !exp_live_quiet_match()) || debug_autosim_manager || manager_due ||
               elapsed_ms>=100u || match_result!=EXP_UNIVERSAL_OK)
                fprintf(stderr,"[universal-live] CPU_MATCH_TIMING "
                    "ordinal=%lu event=%llu role=%s elapsed_ms=%llu "
                    "outcome=%d og-quick=1 srp-background=NOT_NEEDED\n",
                    (unsigned long)cpu_batch_count,
                    (unsigned long long)f->event_id,
                    manager_due?"DEBUG_MANAGER":"CPU",
                    (unsigned long long)elapsed_ms,
                    (int)match_result);
            if(match_result!=EXP_UNIVERSAL_OK &&
               exp_live_local_fault(r,f,match_result))continue;
            if(match_result!=EXP_UNIVERSAL_OK) {
                /* Do not persist an uncertain partial block; preceding
                 * atomic CAR is still the last valid checkpoint. */
                r->recovery_required=1u;
                fprintf(stderr,"[universal-live] CPU_FAULT "
                    "event=%llu CAR_CLAIMED_NO_REPLAY=1\n",
                    (unsigned long long)f->event_id);
                exp_live_fault("CPU_FAULT",r,f,"SCHEDULED",
                    (int)match_result,"V:og-quick-or-dispatch-refused");
                return 0;
            }
            { if(s_cpu_batch_pending<UINT32_MAX)++s_cpu_batch_pending; exp_backlog_note(r,f); }
            exp_fwd_note_comp(f);
            day_has_results=1;
        }
    }
}
/* Measure the COMPLETE civil FORWARD call, including zero-event windows,
 * OG CPU batches, all durable CAR checkpoints, and fail-closed exits. No
 * new clock or result writer: the old return paths remain inside _impl. */
static void updateCpuTransferListings(int32_t firstWeek, int32_t lastWeek,
                                      uint16_t managed)
{
    const uint32_t count = ExpandedUniversalCatalog_RosterCount();
    for (uint32_t i = 0; i < count; i++) {
        const TeamFileEx *team = ExpandedUniversalCatalog_RosterAt(i);
        if (!team)
            continue;
        const uint16_t club = (uint16_t)((team->team.countryNumber << 8) | team->team.teamOrdinal);
        const unsigned slot = ((uint32_t)club ^ (club >> 8)) & 3u;
        const unsigned elapsed = (slot - (unsigned)firstWeek) & 3u;
        if (club == managed || firstWeek + (int32_t)elapsed > lastWeek)
            continue;

        const PlayerFile *reserves[SQX_MAX];
        uint16_t indices[SQX_MAX];
        const unsigned size = SquadExtras_PeekBenchRoster(club, reserves, indices);
        unsigned regular = 0;
        for (unsigned k = 0; k < 16; k++)
            regular += team->players[k].playerName[0] != 0;
        if (ExpTransfer_HasUnreservedSlot(club, regular + size)) {
            ExpTransfer_SetListedPlayer(club, 0);
            continue;
        }

        const uint32_t listed = ExpTransfer_ListedPlayer(club);
        const ExpPidPerson *current = ExpPid_Get(listed);
        const PlayerFile *candidate = NULL;
        uint16_t candidateSlot = 0;
        for (unsigned k = 0; k < size; k++) {
            const PlayerFile *player = reserves[k];
            if (current && current->club_team == club && current->club_idx == indices[k] &&
                current->nationality == player->nationality &&
                !strncmp(current->name, (const char *)player->playerName, EXP_PID_NAME)) {
                candidate = NULL;
                break;
            }
            if ((player->positionAndFace & (PF_POSITION_MASK | PF_LOAN)) == 0 ||
                (player->positionAndFace & PF_LOAN))
                continue;
            if (!candidate || (uint8_t)player->price < (uint8_t)candidate->price) {
                candidate = player;
                candidateSlot = indices[k];
            }
        }
        if (candidate) {
            const uint32_t player = ExpPid_ConditionPerson(club, (uint8_t)candidateSlot,
                (const char *)candidate->playerName, candidate->nationality);
            if (player)
                ExpTransfer_SetListedPlayer(club, player);
        }
    }
}

typedef struct CpuTransferListing {
    uint32_t player;
    uint16_t club;
    uint8_t slot, price, young;
    uint32_t next;
} CpuTransferListing;

static int32_t cpuTransferBalance(uint16_t club)
{
    int32_t balance;
    if (ExpTransfer_GetClubBalance(club, &balance))
        return balance;
    extern uint32_t Career_StartingBalanceForRoster(TeamFileEx *, uint16_t);
    TeamFileEx *team = ExpandedUniversalCatalog_RosterByRaw(club);
    if (!team)
        return 0;
    const uint16_t seed = (uint16_t)(((uint32_t)club * 40503u) >> 3);
    const uint32_t starting = Career_StartingBalanceForRoster(team, seed & 255u);
    return starting > INT32_MAX ? INT32_MAX : (int32_t)starting;
}

static unsigned cpuTransferRole(const PlayerFile *p)
{
    return (p->positionAndFace & PF_POSITION_MASK) >> 5;
}

static uint16_t cpuTransferClub(const TeamFileEx *team)
{
    return (uint16_t)((team->team.countryNumber << 8) | team->team.teamOrdinal);
}

static void reviewCpuTransferMarket(int32_t firstWeek, int32_t lastWeek, int32_t from,
                                    int32_t today, uint16_t managed)
{
    const Uint64 started = Platform_NowMs();
    extern unsigned Expanded_ScoutCountryVisibleFor(unsigned, unsigned, unsigned);
    extern uint16_t GetTeamValueBase(uint16_t);
    const uint32_t count = ExpandedUniversalCatalog_RosterCount();
    CpuTransferListing *index = calloc(count + 1u, sizeof *index);
    if (!index)
        return;

    extern unsigned ExpandedUniversal_NativePlayerAge(const PlayerFile *, unsigned);
    ExpandedWorldDate date;
    if (!ExpandedWorld_IndexToDate(today, &date)) {
        free(index);
        return;
    }
    uint32_t buckets[256][8] = {{0}};
    uint8_t recentSeller[UINT16_MAX / 8 + 1] = {0};
    for (size_t i = 0; i < ExpTransfer_Count(); i++) {
        const ExpandedTransferAgreement *a = ExpTransfer_At(i);
        if (!a->loan.kind && a->completed_day > from && a->completed_day <= today)
            recentSeller[a->seller / 8] |= (uint8_t)(1u << (a->seller % 8));
    }
    uint32_t listed = 0, reviewed = 0, reports = 0, signedCount = 0, youthSigned = 0;
    for (uint32_t i = 0; i < count; i++) {
        const TeamFileEx *team = ExpandedUniversalCatalog_RosterAt(i);
        if (!team)
            continue;
        const uint16_t seller = cpuTransferClub(team);
        const uint32_t pid = ExpTransfer_ListedPlayer(seller);
        const ExpPidPerson *person = ExpPid_Get(pid);
        if (seller == managed || !person || person->club_team != seller || person->club_idx < 16)
            continue;
        const PlayerFile *p = SquadExtras_PeekCallupRecord(seller, person->club_idx);
        if (!p || p->nationality != person->nationality ||
            strncmp((const char *)p->playerName, person->name, EXP_PID_NAME))
            continue;

        uint32_t *head = &buckets[seller >> 8][cpuTransferRole(p)];
        const unsigned age = ExpandedUniversal_NativePlayerAge(p, date.year);
        const int young = age && age <= 21;
        index[++listed] = (CpuTransferListing){pid, seller, person->club_idx, (uint8_t)p->price,
                                                (uint8_t)young, *head};
        *head = listed;
    }

    for (uint32_t i = 0; i < count && listed; i++) {
        const TeamFileEx *team = ExpandedUniversalCatalog_RosterAt(i);
        if (!team)
            continue;
        const uint16_t buyer = cpuTransferClub(team);
        const unsigned turn = ((uint32_t)buyer ^ (buyer >> 8)) & 3u;
        const int replacing = recentSeller[buyer / 8] & (1u << (buyer % 8));
        if (buyer == managed ||
            (!replacing && firstWeek + (int32_t)((turn - (unsigned)firstWeek) & 3u) > lastWeek))
            continue;
        const PlayerFile *reserves[SQX_MAX];
        uint16_t slots[SQX_MAX];
        const unsigned reserveCount = SquadExtras_PeekBenchRoster(buyer, reserves, slots);
        unsigned occupied = reserveCount, depth[8] = {0}, quality[8] = {0};
        for (unsigned j = 0; j < 16; j++) {
            const PlayerFile *p = &team->players[j];
            if (p->playerName[0]) {
                const unsigned role = cpuTransferRole(p);
                occupied++;
                depth[role]++;
                quality[role] += (uint8_t)p->price;
            }
        }
        if (!ExpTransfer_HasUnreservedSlot(buyer, occupied))
            continue;
        for (unsigned j = 0; j < reserveCount; j++) {
            const unsigned role = cpuTransferRole(reserves[j]);
            depth[role]++;
            quality[role] += (uint8_t)reserves[j]->price;
        }
        unsigned retirementYear = 0, expected[8];
        memcpy(expected, depth, sizeof expected);
        const int32_t registration = Expanded_TransferArrivalDay(buyer, today);
        const int32_t retirementDay = nextRetirementDay(buyer, date, today, &retirementYear);
        unsigned departures = 0;
        if (retirementDay >= 0 && retirementDay - today <= 120 &&
            registration >= today && registration <= retirementDay) {
            for (unsigned j = 0; j < 16 + reserveCount; j++) {
                const PlayerFile *p = j < 16 ? &team->players[j] : reserves[j - 16];
                if (!p->playerName[0] || (uint8_t)p->playerName[0] == 0xffu)
                    continue;
                if (retirementDraw(p, retirementYear)) {
                    expected[cpuTransferRole(p)]--;
                    departures++;
                }
            }
        }
        const int shortKeepers = departures && expected[0] < 2;
        const int shortSquad = departures && occupied - departures < 16;
        unsigned role = 0;
        if (!shortKeepers)
            for (unsigned j = 1; j < 8; j++)
                if (expected[j] < expected[role] ||
                    (expected[j] == expected[role] && quality[j] < quality[role]))
                    role = j;

        const unsigned level = ExpPid_CpuFacilityLevel(buyer, 5);
        const unsigned jitter = buyer * 37u + (unsigned)lastWeek * 17u;
        const int seekingYouth = !shortKeepers && !shortSquad && !replacing && level >= 2 && ((jitter >> 4) & 3u) == 0;
        const CpuTransferListing *best = NULL;
        int bestScore = -1;
        reviewed++;
        unsigned inspected = 0;
        for (unsigned off = 0; off < 256 && inspected < 12; off++) {
            const unsigned country = ((buyer >> 8) + off * 73u) & 255u;
            if (!buckets[country][role] || !Expanded_ScoutCountryVisibleFor(buyer >> 8, country, level))
                continue;
            uint32_t candidate = buckets[country][role];
            for (unsigned skip = (jitter >> 3) & 7u; skip && index[candidate].next; skip--)
                candidate = index[candidate].next;
            for (unsigned sample = 0; candidate && sample < 3 && inspected < 12; sample++) {
                const CpuTransferListing *offer = &index[candidate];
                candidate = offer->next;
                if (offer->club == buyer || ExpTransfer_ListedPlayer(offer->club) != offer->player)
                    continue;
                inspected++;
                reports++;
                /* The same club and player keep the same estimate across reviews. */
                const unsigned error = level < 5 ? (5u - level) * 2u : 0u;
                const unsigned noise = (offer->player * UINT32_C(2654435761)) ^ (buyer * 97u);
                const int score = offer->price + (int)(noise % (error * 2u + 1u)) - (int)error;
                if (seekingYouth && !offer->young)
                    continue;
                if (score > bestScore) {
                    best = offer;
                    bestScore = score;
                }
            }
        }
        if (!best || (!shortKeepers && !shortSquad && !seekingYouth && depth[role] >= 2 && bestScore <= (int)(quality[role] / depth[role])))
            continue;

        const int32_t arrival = Expanded_TransferArrivalDay(buyer, today);
        if (arrival < today)
            continue;
        const uint32_t fee = best->price < 50 ? (uint32_t)GetTeamValueBase(best->price) * 1000u : 0;
        const int32_t buyerBalance = cpuTransferBalance(buyer);
        if (!fee || buyerBalance < 0 || fee > (uint32_t)buyerBalance / 3u)
            continue;
        const ExpandedTransferAgreement agreement = {
            best->player, best->club, buyer, fee, today, arrival, -1, {0}
        };
        if (ExpTransfer_SignPurchase(agreement, occupied, buyerBalance, cpuTransferBalance(best->club))) {
            ExpTransfer_SetListedPlayer(best->club, 0);
            signedCount++;
            youthSigned += seekingYouth && best->young;
        }
    }
    free(index);
    ExpandedUniversalLive_ApplyTransferArrivals(today);
    fprintf(stderr, "[cpu-market] day=%ld listed=%lu reviewed=%lu reports=%lu signed=%lu youth_signed=%lu elapsed_ms=%llu\n",
            (long)today, (unsigned long)listed, (unsigned long)reviewed, (unsigned long)reports,
            (unsigned long)signedCount, (unsigned long)youthSigned,
            (unsigned long long)(Platform_NowMs() - started));
}

static void cpuMarketAfterAdvance(int32_t marketFrom, int32_t marketTo)
{
    const int32_t first = (marketFrom + 1) / 7 + 1, last = (marketTo + 1) / 7;
    if (World_Current() != WORLD_2627 || first > last)
        return;
    const Uint64 started = Platform_NowMs();
    updateCpuTransferListings(first, last, _selTeamNumber);
    if (getenv("SWOS_HARNESS_MARKET_BENCH"))
        fprintf(stderr, "[cpu-market-listing] day=%ld elapsed_ms=%llu\n",
                (long)marketTo, (unsigned long long)(Platform_NowMs() - started));
    if (!(getenv("SWOS_HARNESS_SEED") && getenv("SWOS_HARNESS_MARKET_BASELINE")))
        reviewCpuTransferMarket(first, last, marketFrom, marketTo, _selTeamNumber);
}

int ExpandedUniversalLive_Advance(ExpandedWorldDate target)
{
    const Uint64 started_ms=Platform_NowMs();
    ExpForwardPerf perf={0};
    int ok;
    if(s_forward_busy)return 0;
    s_forward_busy=1;
    Platform_ResourceSample(PLATFORM_RESOURCE_FORWARD_BEGIN);
    perf.last_pump_ms=started_ms;
    int32_t marketFrom, marketTo;
    ExpandedClubKey marketClub={0};
    const int updateMarket=manager_key(&marketClub) && marketClub.kind==EXP_PARTICIPANT_CLUB &&
        ExpandedUniversalLive_TodayIndex(&marketFrom);
    ok=exp_universal_live_advance_impl(target,0,&perf);
    if(ok && World_Current()==WORLD_2627 &&
       ExpandedUniversalLive_TodayIndex(&marketTo)) {
        ExpandedWorldDate date;
        int32_t seasonStart;
        if (ExpandedWorld_IndexToDate(marketTo, &date)) {
            if (date.month < 7)
                date.year--;
            date.month = 7;
            date.day = 1;
            if (ExpandedWorld_DateToIndex(date, &seasonStart))
                ExpTransfer_PruneHistory(seasonStart);
        }
    }
    if(ok && updateMarket && ExpandedUniversalLive_TodayIndex(&marketTo)) {
        const int32_t weeks=(marketTo+1)/7-(marketFrom+1)/7; /* Sunday boundary */
        if(weeks>0) {
            extern void Expanded_TransferMarketAdvanceWeeks(unsigned);
            Expanded_TransferMarketAdvanceWeeks((unsigned)weeks);
            cpuMarketAfterAdvance(marketFrom, marketTo);
            fprintf(stderr,"[ce-transfer-market] from=%ld to=%ld weeks=%ld\n",
                    (long)marketFrom,(long)marketTo,(long)weeks);
        }
    }
    exp_forward_service(&perf);
    if(perf.title_updates)Platform_UniversalCpuProgress(0);
    perf.total_ms=Platform_NowMs()-started_ms;
    exp_forward_report(&perf);
    Platform_ResourceSample(PLATFORM_RESOURCE_FORWARD_END);
    fprintf(stderr,"[universal-perf] FORWARD_TOTAL "
        "target=%04u-%02u-%02u elapsed_ms=%llu status=%s "
        "owner=JSON_ENGINE no-old-OG-tick=1\n",
        (unsigned)target.year,(unsigned)target.month,(unsigned)target.day,
        (unsigned long long)(Platform_NowMs()-started_ms),
        ok?"ADVANCED_OR_WAIT_MANAGER":"BLOCKED");
    if(s_cpu_batch_pending)
        fprintf(stderr,"[universal-live] BACKLOG_DIGEST pending=%lu "
            "digest=%016llx\n",(unsigned long)s_cpu_batch_pending,
            (unsigned long long)s_backlog_digest);
    /* Unconditional final drain, even if the last periodic pump was <50ms ago. */
    Platform_UniversalCpuPump();
    s_forward_busy=0;
    return ok;
}
/* Next manager fixture is a readonly projection of the same CE ledger.
 * 2=ready, 1=advance (including same-day CPU events), 0=unknown, -1=error.
 * There is no independent calendar clock and no score writer here. */
int ExpandedUniversalLive_ManagerNext(ExpandedWorldDate *due)
{
    ExpandedUniversalRegistry *const r=ExpandedUniversal_CarRegistry();
    ExpandedClubKey manager={0};
    const ExpandedUniversalFixture *f=NULL,*world_due=NULL;
    int32_t today=0;
    ExpandedUniversalResult res;
    if(due)memset(due,0,sizeof *due);
    if(!due || !ExpandedUniversalLive_Active() || !r ||
       r->recovery_required || !manager_key(&manager) ||
       !ExpandedUniversalLive_TodayIndex(&today) ||
       !r->scheduler.count)return -1;
    /* Last chronological event bounds available source fixtures. */
    res=ExpandedUniversal_NextForClub(r,manager,
        r->scheduler.events[r->scheduler.count-1u].day_index,&f);
    if(res==EXP_UNIVERSAL_EMPTY)return 0;
    if(res!=EXP_UNIVERSAL_DUE || !f ||
       f->day_index<today ||
       !ExpandedWorld_IndexToDate(f->day_index,due))return -1;
    if(f->day_index>today)return 1;
    /* Earlier CPU events on the same day must complete before PLAY,
     * except the manager's own league round: OG shows those in its board. */
    res=ExpandedUniversal_Peek(r,today,&world_due);
    if(res!=EXP_UNIVERSAL_DUE || !world_due)return -1;
    return (world_due->event_id==f->event_id ||
            exp_live_same_round(world_due,f))?2:1;
}

/* Read the same pending fixture as the career calendar. */
static const ExpandedUniversalFixture *exp_live_next_manager_fixture(ExpandedClubKey *manager)
{
    ExpandedUniversalRegistry *registry = ExpandedUniversal_CarRegistry();
    const ExpandedUniversalFixture *fixture = NULL;
    if (!ExpandedUniversalLive_Active() || !registry || registry->recovery_required ||
        !registry->scheduler.count || !manager_key(manager))
        return NULL;
    int32_t limit = registry->scheduler.events[registry->scheduler.count - 1].day_index;
    if (ExpandedUniversal_NextForClub(registry, *manager, limit, &fixture) != EXP_UNIVERSAL_DUE)
        return NULL;
    return fixture;
}

int ExpandedUniversalLive_NextBenchSize(void)
{
    ExpandedClubKey manager = {0};
    const ExpandedUniversalFixture *fixture = exp_live_next_manager_fixture(&manager);
    ExpCeMatchRules rules;
    ExpCeTableRules table;
    if (!fixture || !ExpCe_RulesForFixture(fixture, &rules, &table))
        return -1;
    return rules.bench;
}
/* Fase 1: a contract/club change in WORLD2627 only rebinds the manager;
 * the CE world (fixtures, ledger, clock) is never rebuilt. 1 = the bound
 * club is a CE club with a catalog roster (replaces the OG resident
 * Expanded_OGWorld_ClubBound() test, which the CE never sets). */
int ExpandedUniversalLive_ManagerBound(void)
{
    ExpandedClubKey manager={0};
    /* v00.13.300: the OG national selector is bound to its NATIONAL key;
     * a national team has no club roster in the catalog. */
    return ExpandedUniversalLive_Active() && manager_key(&manager) &&
           (ExpandedClubKey_IsNational(manager) ||
            ExpandedUniversalCatalog_Roster(manager)!=NULL);
}
static int exp_universal_live_manager_action(int interactive)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    ExpandedClubKey manager={0};
    const ExpandedUniversalFixture *f=NULL;
    int32_t today=0;
    ExpandedUniversalResult res;
    if(!ExpandedUniversalLive_Active())return 0;
    if(!r || r->recovery_required ||
       !ExpandedUniversalLive_TodayIndex(&today) ||
       !manager_key(&manager)) {
        fprintf(stderr,"[universal-live] MANAGER_BLOCKED no-OG-TSKC=1\n");
        return 1;
    }
    {
        /* Same-day events ordered before the manager fixture (other
         * leagues, or round CPU fixtures not shown in the board) run first
         * in the one CE order, exactly like FORWARD would run them. */
        const ExpandedUniversalFixture *mf=exp_live_manager_fixture(r,manager);
        if(mf && mf->day_index==today &&
           ExpandedUniversal_Peek(r,today,&f)==EXP_UNIVERSAL_DUE &&
           f && f->event_id!=mf->event_id &&
           exp_live_drain_today(r,today,mf->event_id,0,manager)!=2) {
            /* Earlier same-day events did not all complete (CPU fault,
             * quit request): never jump over them to the manager. */
            exp_live_fault("MANAGER_PREDRAIN_STOPPED",r,mf,"SCHEDULED",
                r->recovery_required?(int)EXP_UNIVERSAL_RECOVERY:
                                     (int)EXP_UNIVERSAL_BLOCKED,
                r->recovery_required?"V:earlier-cpu-event-failed":
                                     "V:quit-requested");
            return 1;
        }
        f=NULL;
    }
    res=ExpandedUniversal_Peek(r,today,&f);
    if(res!=EXP_UNIVERSAL_DUE || !f ||
       (!ExpandedClubKey_Equal(manager,f->home) &&
        !ExpandedClubKey_Equal(manager,f->away))) {
        fprintf(stderr,"[universal-live] MANAGER_NOT_DUE code=%d\n",(int)res);
        return 1;
    }
    res=run_match(f,interactive,0);
    /* This per-fixture durable completion also commits preceding CPU
     * results from RAM; avoid a redundant threshold save on next FORWARD. */
    if(res==EXP_UNIVERSAL_OK){s_cpu_batch_pending=0u;s_backlog_digest=0u;}
    fprintf(stderr,"[universal-live] MANAGER_ACTION mode=%s "
        "event=%llu result=%d CAR_ONE_FIXTURE=1\n",
        interactive?"PLAY_50HZ":"VIEW_RESULT_QUICK",
        (unsigned long long)f->event_id,(int)res);
    if(res!=EXP_UNIVERSAL_OK && res!=EXP_UNIVERSAL_BLOCKED) {
        r->recovery_required=1u;
        exp_live_fault("MANAGER_MATCH_FAULT",r,f,"SCHEDULED",(int)res,
            interactive?"V:50hz-ended-without-valid-witness(CLAIMED kept)":
                        "V:og-quick-witness-or-CAR-completion-rejected");
    }
    return res==EXP_UNIVERSAL_OK?2:1; /* no legacy fixture */
}
/* Only the explicit career DEBUG advance is permitted to quick-sim
 * a manager's fixture. Ordinary FORWARD always stops BEFORE that fixture. */
int ExpandedUniversalLive_DebugAdvance(ExpandedWorldDate target)
{
    const Uint64 started_ms=Platform_NowMs();
    ExpForwardPerf perf={0};
    int ok;
    if(s_forward_busy)return 0;
    s_forward_busy=1;
    Platform_ResourceSample(PLATFORM_RESOURCE_FORWARD_BEGIN);
    perf.last_pump_ms=started_ms;
    int32_t marketFrom;
    const int testMarket = getenv("SWOS_HARNESS_SEED") &&
        (getenv("SWOS_HARNESS_MARKET_BENCH") || getenv("SWOS_HARNESS_RETIREMENT_YEARS")) &&
        ExpandedUniversalLive_TodayIndex(&marketFrom);
    ok=exp_universal_live_advance_impl(target,1,&perf);
    int32_t marketTo;
    if (ok && testMarket && ExpandedUniversalLive_TodayIndex(&marketTo))
        cpuMarketAfterAdvance(marketFrom, marketTo);
    exp_forward_service(&perf);
    if(perf.title_updates)Platform_UniversalCpuProgress(0);
    perf.total_ms=Platform_NowMs()-started_ms;
    exp_forward_report(&perf);
    Platform_ResourceSample(PLATFORM_RESOURCE_FORWARD_END);
    fprintf(stderr,"[universal-perf] DEBUG_ADVANCE_TOTAL "
        "target=%04u-%02u-%02u elapsed_ms=%llu status=%s "
        "manager=OG_QUICK no-legacy-writer=1\n",
        (unsigned)target.year,(unsigned)target.month,(unsigned)target.day,
        (unsigned long long)(Platform_NowMs()-started_ms),
        ok?"COMPLETED":"BLOCKED");
    Platform_UniversalCpuPump();
    s_forward_busy=0;
    return ok;
}
/* 1 when the manager's fixture due today is NOT a league round (cup, super
 * cup, multi-phase): the OG league board has no projection for it, so the
 * menu uses the original OG team screen (VIEW RESULT = OG quick, MATCH =
 * OG 50 Hz) fed by the same CE fixture. Never auto-played by FORWARD. */
int ExpandedUniversalLive_ManagerDueIsNonLeague(void)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    ExpandedClubKey manager={0};
    const ExpandedUniversalFixture *f=NULL;
    int32_t today=0;
    if(!r || r->recovery_required || !ExpandedUniversalLive_Active() ||
       !ExpandedUniversalLive_TodayIndex(&today) || !manager_key(&manager))
        return 0;
    f=exp_live_manager_fixture(r,manager);
    return f && f->day_index==today && !exp_live_is_league_round(f);
}
/* Called ONLY after the entire native league/cup/lineup modal unwinds.
 * Tick may insert/prune/reallocate fixtures, so never call from a board
 * action or from a readonly calendar renderer. No advancement or CPU run.
 * The previous per-match CAR is durable; lifecycle uses existing next
 * checkpoint policy exactly like an ordinary FORWARD tick. */
void ExpandedUniversalLive_RefreshLifecycleAfterBoard(void)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    if(!ExpandedUniversalLive_Active() || !r || r->recovery_required || _quitToDos)return;
    const int32_t day=r->scheduler.clock.day_index;
    const int changes=ExpCe_Tick(r,&s_ce_host,day);
    fprintf(stderr,"[universal-live] POST_BOARD_LIFECYCLE day=%ld changes=%d same-clock=1\n",
            (long)day,changes);
}
int ExpandedUniversalLive_PlayManager(void)
{
    return exp_universal_live_manager_action(1);
}
int ExpandedUniversalLive_ViewManagerResult(void)
{
    int rc;
    /* OG: RESULT opens the team screen; VIEW RESULT there = OG quick. */
    ExpandedUniversal_NativeSetResultPrompt(1);
    rc=exp_universal_live_manager_action(0);
    ExpandedUniversal_NativeSetResultPrompt(0);
    return rc;
}
/* OG board VIEW RESULT on a CPU fixture of the manager's round. */
int ExpandedUniversalLive_ViewRoundCpuResult(uint64_t event_id)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    ExpandedClubKey manager={0};
    const ExpandedUniversalFixture *f;
    ExpandedFixtureLedgerEntry *entry;
    int32_t today=0;
    int rc;
    if(!ExpandedUniversalLive_Active())return 0;
    if(!r || r->recovery_required ||
       !ExpandedUniversalLive_TodayIndex(&today) ||
       !manager_key(&manager) ||
       !(f=ExpandedUniversal_Find(r,event_id)) || f->day_index!=today ||
       ExpandedClubKey_Equal(manager,f->home) ||
       ExpandedClubKey_Equal(manager,f->away) ||
       !(entry=ExpandedUniversal_EntryFor(r,f)) ||
       entry->state!=EXP_FIXTURE_SCHEDULED) {
        fprintf(stderr,"[universal-live] ROUND_CPU_BLOCKED event=%llu\n",
            (unsigned long long)event_id);
        return 1;
    }
    rc=exp_live_drain_today(r,today,event_id,1,manager);
    fprintf(stderr,"[universal-live] ROUND_CPU_VIEW_RESULT event=%llu "
        "result=%d og-quick=1 batch-pending=%lu\n",
        (unsigned long long)event_id,rc,(unsigned long)s_cpu_batch_pending);
    return rc;
}
#endif
