#include "expanded_cpu_training.h"
/* SWOS Expanded universal career: ORIGINAL OG score functions only.
 * CPU/VIEW RESULT uses OG CalculateViewResult; actual PLAY uses OG 50 Hz.
 * No old TSKC, no DIY league/cup writer, no standings or CAR writes here.
 * A caller must provide persistent live rosters and durable fixture claim.
 */
#ifdef SWOS_SDL_BUILD
#include "expanded_universal_native_match.h"
#include "tackle_foul.h"
#include "expanded_universal_live.h" /* v00.13.376 exclusive profile */
#include "expanded_ce_admin.h"
#include "expanded_ce_engine.h"
#include "expanded_universal_car.h"
#include "game_init.h"
#include "match_sim.h" /* the original OG fast VIEW RESULT scorer */
#include "expanded_quick_match.h"
#include "expanded_world_live.h" /* fixture date -> OG view-random phase */
#include "platform_sdl.h" /* real monotonic OG 50 Hz match duration */
#include "play_match_menu.h" /* GAME_TYPE_CAREER from existing OG header */
#include "world.h"
#include "bench_subs.h" /* v00.13.359 PlayerInfo records of a played match */
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <SDL.h> /* timer/main thread scope published atomically */
#include <dirent.h>
#include "mjson.h"
#include "swos_io.h"
#include "expanded_matchday.h"
static uint64_t s_md_prepared_event;   /* v00.13.376 matchday order kept from NativePrepare */

extern uint16_t _gameType, _exitGameFlag, _gameCanceled, _isCareer;
extern uint16_t _quitToDos; /* SDL close/crash/quit request, never clear here */
extern uint16_t _gamePitchTypeOrSeason, _gameSeason, _gamePitchType;
extern uint16_t _team1GoalsFirstLeg, _team2GoalsFirstLeg;
extern int16_t _extraTimeState, _penaltiesState;
extern uint16_t _secondLeg, _playing2ndGame, _isGameFriendly;
extern uint16_t _statsTeam1GoalsCopy, _statsTeam2GoalsCopy;
extern uint16_t _statsTeam1Goals, _statsTeam2Goals;
extern uint16_t _team1PenaltyGoals, _team2PenaltyGoals;
extern uint8_t _gameName[], _gameRound;
extern TeamFileEx _careerTeam;
extern uint8_t _viewRandomPhase, _currentMatchPlayers[];
extern uint16_t _inEditTactics; /* scorer writes this transient OG mode */
extern uint16_t _maxSubsPerTeam, _gameState, _gameStatePl;
extern uint16_t _team1PenaltyGoals, _team2PenaltyGoals;

/* ---- Fase 2: substitution-window adapter (CE 50 Hz only) ----
 * OG limits only the NUMBER of substitutions (_maxSubsPerTeam). Modern
 * rules also limit the number of interruptions ("windows"). A window is
 * one bench session in which at least one substitution was confirmed; a
 * half-time session is free when the rules say so; extra time may add
 * substitutions and windows. Inactive (OG behaviour) unless a CE match
 * with windows>0 is running: CLASSIC/DIY/SEASON/friendlies untouched. */
static struct {
    uint8_t active, windows, halftime_free, et_extra_windows, et_extra_subs;
    uint8_t used[2], session_counted[2], et_applied;
} s_subw;
static int subw_halftime(void)
{
    return _gameStatePl!=ST_GAME_IN_PROGRESS &&
        (_gameState==ST_GOING_TO_HALFTIME || _gameState==ST_PLAYERS_GOING_TO_SHOWER ||
         _gameState==ST_RESULT_ON_HALFTIME || _gameState==ST_FIRST_HALF_ENDED ||
         _gameState==ST_FIRST_EXTRA_ENDED);
}
static unsigned subw_limit(void)
{
    return (unsigned)s_subw.windows+(s_subw.et_applied?s_subw.et_extra_windows:0u);
}
int ExpandedUniversal_SubWindowAllows(int team_number)
{
    const int t=team_number==1?0:1;
    if(!s_subw.active || !s_subw.windows)return 1;
    if(s_subw.session_counted[t])return 1; /* same interruption */
    if(s_subw.halftime_free && subw_halftime())return 1;
    return s_subw.used[t]<subw_limit();
}
void ExpandedUniversal_SubWindowSessionBegin(int team_number)
{
    if(s_subw.active)s_subw.session_counted[team_number==1?0:1]=0u;
}
void ExpandedUniversal_SubWindowCommitted(int team_number)
{
    const int t=team_number==1?0:1;
    if(!s_subw.active || !s_subw.windows || s_subw.session_counted[t])return;
    if(s_subw.halftime_free && subw_halftime())return;
    s_subw.session_counted[t]=1u;
    ++s_subw.used[t];
    fprintf(stderr,"[universal-native] SUB_WINDOW team=%d used=%u limit=%u\n",
        team_number,(unsigned)s_subw.used[t],subw_limit());
}
void ExpandedUniversal_SubWindowExtraTime(void)
{
    if(!s_subw.active || s_subw.et_applied)return;
    s_subw.et_applied=1u;
    if(s_subw.et_extra_subs)_maxSubsPerTeam=(uint16_t)(_maxSubsPerTeam+s_subw.et_extra_subs);
}
extern uint8_t *StringCopy(const uint8_t *,uint8_t *);

/* Only the universal dispatcher sets this scope, around its original
 * OG 50 Hz game. Legacy match/replay/other worlds never use it. */
static SDL_atomic_t s_universal_cpu_match;
static SDL_atomic_t s_universal_match_active;
static SDL_atomic_t s_universal_match_completed;
void ExpandedUniversal_NativeMarkMatchCompleted(void)
{
    if(SDL_AtomicGet(&s_universal_match_active))
        SDL_AtomicSet(&s_universal_match_completed,1);
}
int ExpandedUniversal_NativeCpuSilent(void)
{
    return SDL_AtomicGet(&s_universal_cpu_match)!=0;
}
int ExpandedUniversal_NativeTeamKey(const TeamFileEx *team,
                                    ExpandedClubKey *club)
{
    uint8_t file,country,ordinal;
    uint16_t slot,packed;
    if(!team || !club || World_Current()>=WORLD_COUNT)return 0;
    file=team->team.countryNumber;
    ordinal=team->team.teamOrdinal;
    /* v299: OG national teams live in the region files 80..85 (CN_EUROPE..
     * CN_OCEANIA, career_init.c): their real team number is the identity,
     * with an explicit NATIONAL kind (never a club slot). */
    if(file>=80u && file<=85u) {
        *club=ExpandedNationalKey((uint16_t)World_Current(),
                                  (uint16_t)(((uint16_t)file<<8)|ordinal));
        return ExpandedClubKey_Valid(*club);
    }
    country=World_FileCountry(file);
    slot=World_Slot(file,ordinal);
    packed=(uint16_t)(((uint16_t)file<<8)|ordinal);
    if(slot>=WORLD_SLOTS || World_SlotTeam(country,slot)!=packed)
        return 0;
    club->world=(uint16_t)World_Current();
    club->stable_club=((uint32_t)country<<16)|((uint32_t)slot+1u);
    return ExpandedClubKey_Valid(*club);
}
static int exp_universal_native_match_valid(
    const ExpandedUniversalNativeMatch *c,
    const ExpandedUniversalFixture *f)
{
    ExpandedClubKey h={0},a={0};
    if(!c || !c->home || !c->away || c->home==c->away ||
       !ExpandedUniversal_FixtureValid(f) ||
       f->key.edition.competition.world!=(uint16_t)World_Current() ||
       !ExpandedUniversal_NativeTeamKey(c->home,&h) ||
       !ExpandedUniversal_NativeTeamKey(c->away,&a) ||
       !ExpandedClubKey_Equal(h,f->home) ||
       !ExpandedClubKey_Equal(a,f->away) ||
       _gameType!=GAME_TYPE_CAREER ||
       c->minimum_substitutes<0 ||
       c->maximum_substitutes<c->minimum_substitutes ||
       c->maximum_substitutes>15 ||
       c->interactive>1u)return 0;
    /* The contract follows the PHASE of the fixture, not a competition
     * type. A TYPE 0 league's repeated meetings are independent matches
     * (leg 0..3). For TYPE 1/2 the CE definition decides: a TABLE phase
     * allows leg < meetings, a KNOCKOUT phase leg 0..1 (single match or
     * two-leg tie; aggregate, extra time and penalties are resolved by the
     * original OG algorithms from the context the CE prepared). Replays are
     * not supported by the engine. Identity, leg, phase and roster checks
     * stay mandatory: an unknown or inconsistent phase is refused BEFORE
     * the claim. */
    if(f->key.replay!=0u || f->competition_type>2u)return 0;
    if(f->competition_type==0u)return f->key.leg<=3u;
    {
        uint8_t kind=0u,meetings=0u;
        if(!ExpCe_FixturePhase(f,&kind,&meetings))return 0;
        if(kind==EXP_CE_PHASE_KNOCKOUT)return f->key.leg<=1u;
        if(kind==EXP_CE_PHASE_TABLE)return f->key.leg<meetings && f->key.leg<=3u;
    }
    return 0;
}
static int s_result_prompt;
void ExpandedUniversal_NativeSetResultPrompt(int on)
{
    s_result_prompt=on!=0;
}
extern uint16_t g_pmRealBench;   /* v332: the squad screen has OG rows for 5 seats; the real bench only drives its colours */
static int exp_native_prepare_inner(ExpandedUniversalNativeMatch *context,
                                    const ExpandedUniversalFixture *fixture);
static void pd_restore(void);
static void pd_mark(const ExpandedUniversalFixture *f,TeamFileEx *home,TeamFileEx *away);
/* v00.13.410 squad limits of the fixture (data: "squad_limits" of its league). The game's player
 * records carry no birth date: an optional "birth_year" in teams/ and squad_extras/ JSON gives it,
 * keyed by name and nationality. An unknown age counts neither as young nor as over age. */
typedef struct { uint32_t key;uint16_t year; } ExpBirth;
static ExpBirth *s_births;
static unsigned s_nbirths,s_birth_cap;
static uint32_t *s_birth_hash;
static unsigned s_birth_hcap;
static ExpMdLimits s_squad_limits;
static uint8_t s_live_youth[2][32];
static uint16_t s_squad_season;
static uint32_t birth_key(const char *name,uint8_t nationality)
{
    uint32_t h=2166136261u^nationality;
    for(unsigned i=0;i<23u && name[i];++i)h=(h^(uint8_t)name[i])*16777619u;
    return h;
}
static void birth_scan_file(const char *path)
{
    FILE *f=fopen(path,"rb");
    long size;
    char *text,*p;
    if(!f)return;
    if(fseek(f,0,SEEK_END) || (size=ftell(f))<=0 || fseek(f,0,SEEK_SET) ||
       !(text=(char *)malloc((size_t)size+1u))){fclose(f);return;}
    if(fread(text,1,(size_t)size,f)!=(size_t)size)size=0;
    fclose(f);
    text[size]=0;
    /* one player = the innermost object holding "birth_year" */
    for(p=text;(p=strstr(p,"\"birth_year\""))!=NULL;++p) {
        char *a=p,*z=p,name[24];
        double year=0,nationality=0;
        while(a>text && *a!='{')--a;
        while(*z && *z!='}')++z;
        if(*a!='{' || !*z ||
           mjson_get_string(a,(int)(z-a+1),"$.player_name",name,sizeof name)<=0 ||
           mjson_get_number(a,(int)(z-a+1),"$.nationality",&nationality)<=0 ||
           mjson_get_number(a,(int)(z-a+1),"$.birth_year",&year)<=0 || year<1900 || year>2200)continue;
        if(s_nbirths==s_birth_cap) {
            const unsigned cap=s_birth_cap?s_birth_cap*2u:1024u;
            ExpBirth *grown=(ExpBirth *)realloc(s_births,cap*sizeof *grown);
            if(!grown)break;
            s_births=grown;s_birth_cap=cap;
        }
        s_births[s_nbirths].key=birth_key(name,(uint8_t)nationality);
        s_births[s_nbirths++].year=(uint16_t)year;
    }
    free(text);
}
static const ExpBirth *birth_find(uint32_t key)
{
    uint32_t h;
    if(!s_birth_hash || !s_birth_hcap)return NULL;
    h=key&(s_birth_hcap-1u);
    while(s_birth_hash[h]) {
        const ExpBirth *b=&s_births[s_birth_hash[h]-1u];
        if(b->key==key)return b;
        h=(h+1u)&(s_birth_hcap-1u);
    }
    return NULL;
}
unsigned ExpandedUniversal_NativePlayerAge(const PlayerFile *p, unsigned civilYear)
{
    if (!p || !p->playerName[0] || !strncmp((const char *)p->playerName, "TEST", 5))
        return 0;
    const ExpBirth *birth = birth_find(birth_key((const char *)p->playerName, (uint8_t)p->nationality));
    if (birth)
        return civilYear >= birth->year ? civilYear - birth->year : 0;

    /* Unknown ages are stable from the start of the world, even after a load or transfer. */
    const unsigned start = World_FirstYear();
    return civilYear >= start ? 25u + civilYear - start : 25u;
}

static void birth_hash_build(void)
{
    unsigned cap=1024u,i;
    while(cap<(unsigned)(s_nbirths*2u+2u))cap<<=1;
    free(s_birth_hash);s_birth_hash=NULL;s_birth_hcap=0u;
    s_birth_hash=(uint32_t *)calloc(cap,sizeof *s_birth_hash);
    if(!s_birth_hash)return;
    s_birth_hcap=cap;
    for(i=0u;i<s_nbirths;++i) {
        uint32_t h=s_births[i].key&(cap-1u);
        while(s_birth_hash[h])h=(h+1u)&(cap-1u);
        s_birth_hash[h]=i+1u;   /* first duplicate stays first, like the old scan */
    }
}
static void birth_load(void)
{
    static const char *const folder[2]={"data_json/worlds/2627/teams","data_json/worlds/2627/squad_extras"};
    static int loaded;
    if(loaded)return;
    loaded=1;
    for(unsigned k=0;k<2u;++k) {
        char dir[512],path[800];
        DIR *d=opendir(swos_data_path(folder[k],dir,(uint32_t)sizeof dir));
        if(!d)continue;
        for(struct dirent *e=readdir(d);e;e=readdir(d)) {
            if(!strstr(e->d_name,".json"))continue;
            snprintf(path,sizeof path,"%s/%s",swos_data_path(folder[k],dir,(uint32_t)sizeof dir),e->d_name);
            birth_scan_file(path);
        }
        closedir(d);
    }
    birth_hash_build();
    fprintf(stderr,"[matchday] BIRTH_YEARS players=%u\n",s_nbirths);
}
void ExpandedUniversal_NativePreloadAll(void)
{
    if(World_Current()!=WORLD_2627)return;
    ExpandedPlayerIdentity_EnsureBuilt();
    birth_load();
}

static ExpCeTableRules s_youth_rule;   /* youth-minutes bag of the prepared fixture */
static uint8_t s_youth_state[2];       /* 1 eligible youth started, 2 none, 0 unproven */
/* 1 eligible, 2 provably not, 0 unproven (TEST or no verified birth year) */
static unsigned youth_of(const PlayerFile *pf)
{
    const uint8_t nationality=(uint8_t)pf->nationality;
    uint32_t key;
    if(!strncmp((const char *)pf->playerName,"TEST",5))return 0u;
    if(nationality!=s_youth_rule.youth_nationality)return 2u;
    key=birth_key((const char *)pf->playerName,nationality);
    {   const ExpBirth *b=birth_find(key);
        if(b)return b->year>s_squad_season?0u:b->year>=s_youth_rule.youth_birth_from?1u:2u;
    }
    return 0u;
}
/* Starting eleven of the matchday order: only starters count (90), never substitutes. */
static uint8_t youth_start_state(TeamFileEx *team)
{
    unsigned unproven=0u;
    if(!s_youth_rule.youth_minimum)return 0u;
    for(unsigned j=0;j<11u;++j) {
        uint16_t id=0;
        const PlayerFile *p=MatchSim_RosterSlot(team,j,&id);
        const unsigned s=p?youth_of(p):0u;
        if(s==1u)return 1u;
        if(!s)unproven=1u;
    }
    return unproven?0u:2u;
}
static uint8_t squad_flags(const PlayerFile *pf)
{
    const uint8_t nationality=(uint8_t)pf->nationality;
    uint8_t flags=0u;
    uint32_t key;
    /* a TEST player is not a person: never a foreigner, never an age */
    if(!strncmp((const char *)pf->playerName,"TEST",5))return s_squad_limits.strict_limits?
        (EXP_MD_FOREIGN_UNKNOWN|EXP_MD_AGE_UNKNOWN):0u;
    if(nationality!=s_squad_limits.home_nationality)flags|=EXP_MD_FOREIGN;
    /* youth-minutes competitions: the young flag is the eligible cohort */
    if(s_youth_rule.youth_minimum && !s_squad_limits.strict_limits && youth_of(pf)==1u)flags|=EXP_MD_YOUNG;
    key=birth_key((const char *)pf->playerName,nationality);
    {   const ExpBirth *b=birth_find(key);
        if(b) {
            const unsigned age=s_squad_season>b->year?(unsigned)(s_squad_season-b->year):0u;
            if(s_squad_limits.strict_limits && b->year>s_squad_season)return flags|EXP_MD_AGE_UNKNOWN;
            if(s_squad_limits.strict_limits?ExpMd_YouthEligible(&s_squad_limits,b->year,s_squad_season):
               !s_youth_rule.youth_minimum && age<=s_squad_limits.young_age)flags|=EXP_MD_YOUNG;
            if(age<=s_squad_limits.squad_young_age)flags|=EXP_MD_SQUAD_YOUNG;
            if(age<=s_squad_limits.junior_age)flags|=EXP_MD_JUNIOR;
            if(age>s_squad_limits.veteran_age)flags|=EXP_MD_VETERAN;
            return flags;
        }
    }
    return flags|(s_squad_limits.strict_limits?EXP_MD_AGE_UNKNOWN:0u);
}
static int begin_matchday(const ExpandedUniversalFixture *fixture,TeamFileEx *home,TeamFileEx *away,
                          unsigned bench,int16_t mode)
{
    struct ExpCeSquadLimits l;
    ExpandedWorldDate start={0};
    int ok;
    ExpMdLimits own[2];
    int limited;
    memset(&s_squad_limits,0,sizeof s_squad_limits);
    memset(&s_youth_rule,0,sizeof s_youth_rule);
    if(fixture && ExpCe_YouthMinutes(fixture->key.edition.competition.stable_competition,
                                     fixture->key.stage,&s_youth_rule) &&
       ExpandedWorld_IndexToDate(fixture->key.edition.start_day,&start)) {
        birth_load();
        s_squad_season=start.year;
    } else memset(&s_youth_rule,0,sizeof s_youth_rule);
    limited=fixture && ExpCe_SquadLimits(fixture->key.edition.competition.stable_competition,&l) &&
       ExpandedWorld_IndexToDate(fixture->key.edition.start_day,&start);
    if(limited) {
        birth_load();
        s_squad_limits=(ExpMdLimits){l.max_foreign,l.max_veteran,l.min_young,l.home_nationality,
                                     l.young_age,l.veteran_age,l.squad_min_young,l.squad_young_age,
                                     l.squad_min_junior,l.junior_age,l.bench_young_only,l.strict_limits,
                                     l.young_birth_from,l.young_birth_to,l.young_red_relief};
        s_squad_season=start.year;
    } else if(s_youth_rule.youth_minimum) {
        s_squad_limits.max_foreign=s_squad_limits.max_veteran=EXP_MD_NO_MAX;
        s_squad_limits.home_nationality=s_youth_rule.youth_nationality;
    }
    if(limited || s_youth_rule.youth_minimum) {
        MatchSim_SetSquadLimits(&s_squad_limits,squad_flags);
        for(unsigned side=0u;side<2u;++side) {
            TeamFileEx *t=side?away:home;
            const ExpandedClubKey club=side?fixture->away:fixture->home;
            own[side]=s_squad_limits;
            /* CPU clubs field an eligible youth when they have one; the manager chooses */
            if(s_youth_rule.youth_minimum && !own[side].strict_limits && !own[side].min_young &&
               t!=&_careerTeam)own[side].min_young=1u;
            /* one more over-age player once this campaign's youth minutes are reached */
            if(limited && l.veteran_after_youth>own[side].max_veteran &&
               ExpCe_YouthReached(ExpandedUniversal_CarRegistry(),fixture->key.edition,
                                  fixture->key.stage,club))own[side].max_veteran=l.veteran_after_youth;
            MatchSim_SetTeamSquadLimits(side,t,&own[side]);
        }
    }
    ok=MatchSim_BeginMatchday(home,away,bench,mode);
    MatchSim_SetSquadLimits(NULL,NULL);
    MatchSim_SetTeamSquadLimits(0u,NULL,NULL);
    MatchSim_SetTeamSquadLimits(1u,NULL,NULL);
    return ok;
}
/* v00.13.359: a cancelled preparation never leaves a temporary suspension mark */
int ExpandedUniversal_NativePrepare(
    ExpandedUniversalNativeMatch *context,
    const ExpandedUniversalFixture *fixture)
{
    const uint64_t perf_t0=ExpPerf_Begin();
    const int r=exp_native_prepare_inner(context,fixture);
    if(!r)pd_restore();
    ExpPerf_Add(EXP_MPF_PREPARE,perf_t0);
    return r;
}
static int exp_native_prepare_inner(
    ExpandedUniversalNativeMatch *context,
    const ExpandedUniversalFixture *fixture)
{
    if(!context)return 0;
    context->lineup_ready=0u;context->abandoned=0u;
    if(!exp_universal_native_match_valid(context,fixture))return 0;
    pd_mark(fixture,context->home,context->away);   /* v00.13.359 */
    if(!context->interactive && s_result_prompt &&
       (context->home==&_careerTeam || context->away==&_careerTeam)) {
        /* OG career RESULT on the manager's fixture: the original team
         * screen with VIEW RESULT (same SetupPlayers prompt as the OG DIY
         * RESULT path). EXIT there cancels BEFORE CAR CLAIMED. */
        extern void Expanded_CareerNativeOGResultPromptSet(int);
        const uint16_t savedHome=context->home->team.teamControls;
        const uint16_t savedAway=context->away->team.teamControls;
        if(context->home!=&_careerTeam)
            context->home->team.teamControls=TEAM_COMPUTER;
        if(context->away!=&_careerTeam)
            context->away->team.teamControls=TEAM_COMPUTER;
        _exitGameFlag=0;
        Expanded_CareerNativeOGResultPromptSet(1);
        g_pmRealBench=(uint16_t)context->maximum_substitutes;
        SetupPlayers(context->home,context->away,
                     (int16_t)(context->maximum_substitutes>5?5:context->maximum_substitutes),
                     context->match_parameters,
                     0,0);
        g_pmRealBench=0u;
        Expanded_CareerNativeOGResultPromptSet(0);
        if(context->home!=&_careerTeam)
            context->home->team.teamControls=savedHome;
        if(context->away!=&_careerTeam)
            context->away->team.teamControls=savedAway;
        if(_exitGameFlag)return 0;
    }
    if(!context->interactive) {
        /* Universal OG quick scoring is only certified for league 0/5
         * inputs. A malformed params/manager lineup is INVALID BEFORE
         * CAR CLAIMED, never an unreplayable poisoned claim. Runtime scorer
         * checks the same values again after the durable claim. */
        unsigned i;
        if(context->maximum_substitutes<0 ||
           context->maximum_substitutes>15 ||
           context->minimum_substitutes<0 ||
           context->minimum_substitutes>context->maximum_substitutes)
            return 0;
        if(context->home==&_careerTeam || context->away==&_careerTeam)
            for(i=0u;i<11u;++i)
                if(_currentMatchPlayers[i]>=32u)return 0;
    }
    if(context->interactive) {
        /* The JSON rosters default teamControls to 0 (human).  The original
         * OG SetupPlayers must see exactly ONE human side, otherwise it
         * offers a second controller/tactics screen for the CPU opponent.
         * Keep the manager's Player/Coach selection; this is temporary and
         * is restored even when the original OG UI is cancelled. */
        const uint16_t savedHome=context->home->team.teamControls;
        const uint16_t savedAway=context->away->team.teamControls;
        if(context->home!=&_careerTeam)
            context->home->team.teamControls=TEAM_COMPUTER;
        if(context->away!=&_careerTeam)
            context->away->team.teamControls=TEAM_COMPUTER;
        _exitGameFlag=0;
        g_pmRealBench=(uint16_t)context->maximum_substitutes;
        SetupPlayers(context->home,context->away,
                     (int16_t)(context->maximum_substitutes>5?5:context->maximum_substitutes),
                     context->match_parameters,
                     1,0);
        g_pmRealBench=0u;
        if(context->home!=&_careerTeam)
            context->home->team.teamControls=savedHome;
        if(context->away!=&_careerTeam)
            context->away->team.teamControls=savedAway;
        if(_exitGameFlag)return 0;
    }
    /* Reject a truly unavailable XI before any durable claim. Only a verified
     * historical fixture can bypass OG lineup planning. */
    {
        ExpandedFixtureScore historical;
        if(!ExpCe_HistoricalResult(fixture,&historical)) {
            int ok=begin_matchday(fixture,context->home,context->away,
                (unsigned)context->maximum_substitutes,(int16_t)context->match_parameters);
            /* v00.13.376: an unattended match runs right after this preparation with
             * the same rosters, marks and rules: keep the proven matchday order for
             * it (one planning per fixture); a manager match may still be edited */
            if(ok && !context->interactive)s_md_prepared_event=fixture->event_id;
            else {MatchSim_EndMatchday();s_md_prepared_event=0u;}
            if(!ok){fprintf(stderr,"[matchday] INVALID_XI before claim event=%llu\n",(unsigned long long)fixture->event_id);return 0;}
        }
    }
    context->lineup_ready=1u;
    return 1;
}
/* OG's historical CPU auto-fixture mode never ran the match GameLoop.
 * Its original view-result scorer is the sole result producer here.
 * We pass a zeroed LEAGUE scoring context (no second OG table/fixture);
 * league placement-price adjustments requiring resident DIY standings
 * remain unavailable in JSON-first mode and must not be invented.
 * This call updates authentic OG scorer, injury/card and RNG fields on
 * the persistent team records; those effects are saved by the SAME CAR.
 * VIEW RESULT for an employed manager uses this same boundary, whereas
 * the separate PLAY callback still invokes the original 50 Hz engine. */
/* v342 (user 27/11/2026): F12+1 WIN / F12+2 LOSE ALWAYS act on the manager's CE result
 * record (same rule as the OG ExpandedDebug_ForceScore: the match itself is unchanged).
 * A forced result is decided in regulation: no extra time / shoot-out flags. */
static unsigned s_pid_own_goals;
static int s_pid_debug;
static void exp_native_debug_result(const ExpandedUniversalNativeMatch *c,ExpandedFixtureScore *s)
{
    extern int ExpandedDebug_ResultMode(void);
    extern void ExpandedDebug_ForceScore(int,uint16_t *,uint16_t *);
    uint16_t h,a;
    if(!c || !s || !ExpandedDebug_ResultMode() ||
       (c->home!=&_careerTeam && c->away!=&_careerTeam))return;
    s_pid_debug=1;
    h=s->home;a=s->away;
    ExpandedDebug_ForceScore(c->home==&_careerTeam,&h,&a);
    s->home=h;s->away=a;s->penalties_home=0;s->penalties_away=0;s->flags=0;
    fprintf(stderr,"[universal-native] DEBUG_RESULT_FORCED mode=%d score=%u:%u\n",
            ExpandedDebug_ResultMode(),(unsigned)h,(unsigned)a);
}
static uint8_t s_quick_flags;
static uint16_t s_quick_pen_home,s_quick_pen_away;
/* ---- v00.13.359 player discipline per competition (Art 64 type) ----
 * Before a CE match: players suspended in THIS edition are made unavailable
 * through the ORIGINAL OG card bits (cardsInjuries bits 0-1, the OG
 * suspension the selection and CPU line-up already respect); restored after
 * the match, so other competitions and the OG career are untouched. After
 * the match the per-player cards go into the witness. */
#include "expanded_ce_player_discipline.h"
#include "expanded_ce_engine.h"
#include "expanded_player_identity.h"
#include "expanded_ct_roster.h"
#include "expanded_universal_world_catalog.h"
#include "team_db.h"
#include "squad_extras.h"
/* ---- v00.13.360 shared identity club/national (OG-first) ----
 * OG ties the manager's national squad to club players through
 * careerUnavailablePlayerLookupTable {team, player} (Career_CopyUnavailable-
 * PlayerToCareerTeamSlot) and hands injuries back through
 * careerUnavailablePlayerList. The same tie is extended to every national
 * team of the CE world with the identity registry (expanded_player_identity):
 * before a CE match the physical state of a linked national player (OG
 * cardsInjuries bits 2-7: injury and match-status bits, never the bits 0-1
 * suspension) is copied FROM his club record, after the match it is copied
 * BACK (assignment: idempotent, never a double update). Suspensions stay per
 * competition (PD module, keyed by person id when known). */
extern uint8_t _careerUnavailablePlayerLookupTable[];
#define PID_PHYS_BITS 0xFCu
static uint16_t pid_team_no(const TeamFileEx *t)
{return (uint16_t)(((uint16_t)t->team.countryNumber<<8)|t->team.teamOrdinal);}
static int pid_is_national(const TeamFileEx *t){return t && t->team.countryNumber>=80u && t->team.countryNumber<=85u;}
static int pid_same(const PlayerFile *pf,const ExpPidPerson *p)
{return pf->nationality==p->nationality && strncmp((const char *)pf->playerName,p->name,EXP_PID_NAME-1u)==0;}
void ExpandedPlayerIdentity_EnsureBuilt(void)
{
    uint32_t i;
    int32_t c,t;
    if(ExpPid_Ready() || World_Current()!=WORLD_2627 || !ExpandedUniversalCatalog_RosterCount())return;
    ExpPid_BuildBegin();
    /* v00.13.376 (DIAGNOSTICA_SESSIONE_5: 3.9 s of START): the national team
     * records come from the world catalog, already loaded at START (the same
     * TeamFileEx the CE matches use), not from a second, lazily parsed TeamDb
     * bank. Deterministic person order: by national team number. */
    {
        uint16_t nat[512];
        uint32_t nn=0u,a2,b2;
        for(i=0;i<ExpandedUniversalCatalog_RosterCount() && nn<512u;++i) {
            const TeamFileEx *r=ExpandedUniversalCatalog_RosterAt(i);
            if(r && pid_is_national(r))nat[nn++]=pid_team_no(r);
        }
        for(a2=1u;a2<nn;++a2){const uint16_t x=nat[a2];b2=a2;while(b2 && nat[b2-1u]>x){nat[b2]=nat[b2-1u];--b2;}nat[b2]=x;}
        for(a2=0u;a2<nn;++a2) {
            const TeamFileEx *r=ExpandedUniversalCatalog_RosterByRaw(nat[a2]);
            unsigned k;
            if(a2 && nat[a2]==nat[a2-1u])continue;
            if(!r)continue;
            for(k=0;k<16u;++k)
                (void)ExpPid_AddNational(nat[a2],(uint8_t)k,(const char *)r->players[k].playerName,
                                         r->players[k].nationality);
        }
    }
    (void)c;(void)t;
    for(i=0;i<ExpandedUniversalCatalog_RosterCount();++i) {   /* every club of the world */
        const TeamFileEx *r=ExpandedUniversalCatalog_RosterAt(i);
        unsigned k;
        if(!r || pid_is_national(r))continue;
        for(k=0;k<16u;++k)
            ExpPid_AddClub(pid_team_no(r),(uint8_t)k,(const char *)r->players[k].playerName,r->players[k].nationality);
        {
            const PlayerFile *extra[SQX_MAX];
            uint16_t ids[SQX_MAX];
            const unsigned n=SquadExtras_PeekBenchRoster(pid_team_no(r),extra,ids);
            for(k=0;k<n;++k)if(ids[k]<32u)
                ExpPid_AddClub(pid_team_no(r),(uint8_t)ids[k],(const char *)extra[k]->playerName,extra[k]->nationality);
        }
    }
    ExpPid_BuildEnd();
}

static void pid_initial_track_slot(uint16_t team,uint8_t idx,PlayerFile *pf,
                                   unsigned *players)
{
    uint32_t pid;
    if(!pf || !pf->playerName[0] || (uint8_t)pf->playerName[0]==0xFFu)return;
    /* Trialist/reserve markers are original SWOS selection states, not form. */
    if((uint8_t)pf->form!=PLAYER_FORM_TRIALIST && (uint8_t)pf->form!=PLAYER_FORM_RESERVE)
        pf->form=0;
    ++*players;
    pid=ExpPid_ConditionPerson(team,idx,(const char *)pf->playerName,pf->nationality);
    (void)pid;
}
/* NEW career only. Every club player, including CPU clubs and the extended
 * bench, starts with the same neutral values; from this point the existing
 * match and daily-recovery code evolves form, morale and stamina per person.
 * Existing CARs are not reinitialised: their saved condition values win. */
void ExpandedPlayerIdentity_InitializeConditions(int32_t start_day)
{
    uint32_t i;
    unsigned clubs=0u,players=0u,tracked=0u;
    if(World_Current()!=WORLD_2627 || !ExpPid_Ready())return;
    /* Pass 1: create every stable club-slot identity. Pass 2 allocates the
     * condition arrays once and writes the initial value. */
    for(i=0u;i<ExpandedUniversalCatalog_RosterCount();++i) {
        TeamFileEx *r;
        uint16_t team;
        unsigned k;
        r=(TeamFileEx *)ExpandedUniversalCatalog_RosterAt(i);
        if(!r || pid_is_national(r))continue;
        ++clubs;
        team=pid_team_no(r);
        for(k=0u;k<16u;++k)
            pid_initial_track_slot(team,(uint8_t)k,&r->players[k],&players);
        {
            const PlayerFile *extra[SQX_MAX];
            uint16_t ids[SQX_MAX];
            const unsigned n=SquadExtras_PeekBenchRoster(team,extra,ids);
            for(k=0u;k<n;++k)if(ids[k]<32u && extra[k]) {
                const uint32_t pid=ExpPid_ConditionPerson(team,ids[k],
                    (const char *)extra[k]->playerName,extra[k]->nationality);
                if(!pid)continue;
                ++players;
            }
        }
    }
    for(i=0u;i<ExpandedUniversalCatalog_RosterCount();++i) {
        TeamFileEx *r;
        uint16_t team;
        unsigned k;
        r=(TeamFileEx *)ExpandedUniversalCatalog_RosterAt(i);
        if(!r || pid_is_national(r))continue;
        team=pid_team_no(r);
        for(k=0u;k<16u;++k) {
            PlayerFile *pf=&r->players[k];
            uint32_t pid;
            if(!pf->playerName[0] || (uint8_t)pf->playerName[0]==0xFFu)continue;
            pid=ExpPid_ConditionPerson(team,(uint8_t)k,(const char *)pf->playerName,pf->nationality);
            if(!pid)continue;
            ExpPid_SetConditionDay(pid,65u,65u,start_day);
            ++tracked;
        }
        {
            const PlayerFile *extra[SQX_MAX];
            uint16_t ids[SQX_MAX];
            const unsigned n=SquadExtras_PeekBenchRoster(team,extra,ids);
            for(k=0u;k<n;++k)if(ids[k]<32u && extra[k]) {
                const uint32_t pid=ExpPid_ConditionPerson(team,ids[k],
                    (const char *)extra[k]->playerName,extra[k]->nationality);
                if(!pid)continue;
                ExpPid_SetConditionDay(pid,65u,65u,start_day);
                ++tracked;
            }
        }
    }
    fprintf(stderr,"[player-condition] INITIALIZED clubs=%lu players=%u tracked=%u "
            "form=0 morale=65 stamina=65\n",
            (unsigned long)clubs,players,tracked);
}
static PlayerFile *pd_player(TeamFileEx *t,uint16_t idx);
/* the club record of a linked person (cached location, re-found after a transfer) */
static PlayerFile *pid_club_record(uint32_t pid)
{
    const ExpPidPerson *p=ExpPid_Get(pid);
    uint32_t i;
    if(!p || p->status!=EXP_PID_LINKED)return NULL;
    if(p->club_team!=0xFFFFu && p->club_idx<32u) {
        TeamFileEx *r=ExpandedUniversalCatalog_RosterByRaw(p->club_team);
        if(pid_team_no(&_careerTeam)==p->club_team && !pid_is_national(&_careerTeam))r=&_careerTeam;
        PlayerFile *pf=pd_player(r,p->club_idx);
        if(pf && pid_same(pf,p))return pf;
    }
    for(i=0;i<ExpandedUniversalCatalog_RosterCount();++i) {
        const TeamFileEx *r=ExpandedUniversalCatalog_RosterAt(i);
        unsigned k;
        if(!r || pid_is_national(r))continue;
        for(k=0;k<16u;++k)
            if(pid_same(&r->players[k],p)) {
                TeamFileEx *w=ExpandedUniversalCatalog_RosterByRaw(pid_team_no(r));
                if(!w)return NULL;
                ExpPid_SetClubLocation(pid,pid_team_no(r),(uint8_t)k);
                return &w->players[k];
            }
    }
    /* A transferred linked player can now occupy a managed/EXTRA slot.
     * Search the current roster first, then other live club extras only
     * when the cached location and native search both failed. */
    if(!pid_is_national(&_careerTeam)) {
        extern uint16_t _careerNumPlayers;
        for(unsigned k=0;k<_careerNumPlayers && k<32u;++k) {
            PlayerFile *pf=pd_player(&_careerTeam,(uint16_t)k);
            if(pf && pid_same(pf,p)) {
                ExpPid_SetClubLocation(pid,pid_team_no(&_careerTeam),(uint8_t)k);return pf;
            }
        }
    }
    for(i=0;i<ExpandedUniversalCatalog_RosterCount();++i) {
        const TeamFileEx *r=ExpandedUniversalCatalog_RosterAt(i);
        if(!r || pid_is_national(r))continue;
        for(unsigned k=0;k<16u;++k) {
            uint16_t id;
            const PlayerFile *pf=SquadExtras_PeekBenchPlayer(pid_team_no(r),(int32_t)k,&id);
            if(!pf)break;
            if(id<32u && pid_same(pf,p)) {
                TeamFileEx *w=ExpandedUniversalCatalog_RosterByRaw(pid_team_no(r));
                PlayerFile *live=pd_player(w,id);
                if(live && pid_same(live,p)) {
                    ExpPid_SetClubLocation(pid,pid_team_no(r),(uint8_t)id);return live;
                }
            }
        }
    }
    return NULL;   /* no club now (released / retired): national record only */
}
/* person id of a slot of a team record taking part in a CE match (0 = untracked) */
static uint32_t pid_of_slot(TeamFileEx *t,unsigned idx)
{
    const PlayerFile *pf;
    if(!t || !ExpPid_Ready())return 0u;
    if(t==&_careerTeam && pid_is_national(t)) {   /* manager's national squad: OG lookup table */
        const uint16_t *lk=(const uint16_t *)_careerUnavailablePlayerLookupTable;
        if(idx>=EXP_CT_CAPACITY)return 0u;
        pf=(const PlayerFile *)((const uint8_t *)t+sizeof(TeamFile)+idx*sizeof(PlayerFile));
        if((uint8_t)pf->playerName[0]==0xffu || !pf->playerName[0])return 0u;
        if(lk[idx*2u]!=0xFFFFu)return ExpPid_ForClub(lk[idx*2u],(uint8_t)lk[idx*2u+1u],(const char *)pf->playerName,pf->nationality);
        {   uint32_t i;   /* OG 'no club' entry: the person of the national database */
            for(i=0;i<ExpPid_Count();++i){const ExpPidPerson *p=ExpPid_At(i);
                if(p->status==EXP_PID_NATIONAL_ONLY && pid_same(pf,p))return p->pid;}
        }
        return 0u;
    }
    if(idx>=32u || (pid_is_national(t) && idx>=16u))return 0u;
    pf=pd_player(t,(uint16_t)idx);
    if(!pf || !pf->playerName[0] || (uint8_t)pf->playerName[0]==0xffu)return 0u;
    if(pid_is_national(t))return ExpPid_ForNational(pid_team_no(t),(uint8_t)idx);
    return ExpPid_ConditionPerson(pid_team_no(t),(uint8_t)idx,(const char *)pf->playerName,pf->nationality);
}
/* Compact per-person condition update after a played match (all clubs). */
static void cond_update_team(TeamFileEx *t,int side,uint64_t event_id,int32_t day,int gf,int ga)
{
    unsigned i;
    const uint8_t *nums;
    uint32_t starter_mask=0u,sub_mask=0u;
    int sub_min[32],goal_b[32],red_b[32],inj_lvl[32];
    const ExpandedQuickMatchRecord *rec=NULL;
    if(!t)return;
    for(i=0;i<32u;++i){sub_min[i]=-1;goal_b[i]=0;red_b[i]=0;inj_lvl[i]=0;}
    nums=t==&_careerTeam?_currentMatchPlayers:t->team.playerNumbers;
    for(i=0;i<11u;++i)if(nums[i]<32u)starter_mask|=UINT32_C(1)<<nums[i];
    rec=ExpandedQuickCE_Last();
    if(rec && rec->valid && rec->event_id==event_id) {
        for(i=0;i<rec->nevents;++i) {
            const ExpQuickEvent *e=&rec->ev[i];
            if(e->side!=side)continue;
            if(e->type==EXP_QM_EV_SUB && e->sub_idx<32u){sub_mask|=UINT32_C(1)<<e->sub_idx;sub_min[e->sub_idx]=(int)e->minute;}
            else if(e->type==EXP_QM_EV_GOAL && e->player_idx<32u)goal_b[e->player_idx]++;
            else if((e->type==EXP_QM_EV_RED || e->type==EXP_QM_EV_RED2) && e->player_idx<32u)red_b[e->player_idx]++;
            else if(e->type==EXP_QM_EV_INJURY && e->player_idx<32u && (int)e->level>inj_lvl[e->player_idx])inj_lvl[e->player_idx]=(int)e->level;
        }
    }
    for(i=0;i<32u;++i) {
        const uint32_t pid=pid_of_slot(t,i);
        PlayerFile *pf=pd_player(t,(uint16_t)i);
        uint8_t m=65u,st=65u;
        int starter=(starter_mask>>i)&1u,sub=(sub_mask>>i)&1u;
        int natural=(pf?(((uint8_t)pf->positionAndFace&PF_POSITION_MASK)>>PF_POSITION_SHIFT):-1);
        int32_t old_last=INT32_MIN;int train_week=0;
        if(pid){m=ExpPid_GetMorale(pid);st=ExpPid_GetStamina(pid);old_last=ExpPid_GetLastDay(pid);}
        if(t!=&_careerTeam && old_last!=INT32_MIN && day-old_last>=5)train_week=1;
        if(pid) {
            int bonus=3*goal_b[i]-3*red_b[i]+((natural==0&&ga==0)?3:0)+train_week;
            int nm=(int)m+(gf>ga?5:gf==ga?1:-5)+bonus;
            int ns=(int)st+(starter?-3:sub?-2:4);
            if(nm<10)nm=10;if(nm>100)nm=100;
            if(ns<1)ns=1;if(ns>100)ns=100;
            ExpPid_SetConditionDay(pid,(uint8_t)nm,(uint8_t)ns,day);
        }
        if(!pf||!ExpPid_Ready())continue;
        if((uint8_t)pf->form==PLAYER_FORM_TRIALIST || (uint8_t)pf->form==PLAYER_FORM_RESERVE)continue;
        if(!starter && !sub) {
            if(train_week) {
                int fv=(int)(int8_t)pf->form+1;
                if(fv>50)fv=50;if(fv<-50)fv=-50;
                pf->form=(int8_t)fv;
            }
            continue;
        }
        {   /* Dynamic form: performance vs expected, end of match only. */
            const int oldform=(int)(int8_t)pf->form;
            int role=ExpandedPlayerValue_SlotRole(t,i);
            double p,e,frac;
            int delta,fv;
            if(role<0)role=natural>=0?natural:0;
            p=(double)ExpandedPlayerValue_ActualForPerson(pf,(uint8_t)role,(int8_t)pf->form,m,st,pid);
            p+=3.0*(double)goal_b[i]-4.0*(double)red_b[i];
            if(natural==0) {
                p+=(ga==0)?3.0:-3.0*(double)ga;
                if(rec && rec->valid && rec->event_id==event_id && (rec->flags&0x02u))
                    p-=1.0*(double)(side?rec->penalties_home:rec->penalties_away);
            }
            e=(double)ExpandedPlayerValue_Base(pf)*(100.0+(double)oldform/4.0)/100.0;
            frac=starter?1.0:(sub?(double)(90-(sub_min[i]>90?90:(sub_min[i]<0?0:sub_min[i])))/90.0:0.0);
            if(frac<0.0)frac=0.0;if(frac>1.0)frac=1.0;
            delta=0;
            { double d=(p-e)/4.0*frac;
              if(inj_lvl[i]>=1) {
                  double k=inj_lvl[i]<=1?0.9375:inj_lvl[i]==2?0.875:inj_lvl[i]==3?0.75:inj_lvl[i]==4?0.625:0.5;
                  d*=k;
              }
              delta=(int)(d>=0.0?d+0.5:d-0.5);
            }
            fv=oldform+delta+train_week;
            if(fv>50)fv=50;
            if(fv<-50)fv=-50;
            pf->form=(int8_t)fv;
        }
    }
    { static int cenv=-1;
      if(cenv<0)cenv=getenv("SWOS_QUICK_NEW_LOG")?1:0;
      if(cenv && (event_id%16u)==0u) {
          unsigned n=0;double sm=0,ss=0,sf=0;
          for(i=0;i<32u;++i) {
              const uint32_t pid=pid_of_slot(t,i);
              PlayerFile *pf=pd_player(t,(uint16_t)i);
              if(!pid||!pf)continue;
              if((uint8_t)pf->form==PLAYER_FORM_TRIALIST || (uint8_t)pf->form==PLAYER_FORM_RESERVE)continue;
              sm+=ExpPid_GetMorale(pid);ss+=ExpPid_GetStamina(pid);sf+=(double)(int8_t)pf->form;++n;
          }
          if(n)fprintf(stderr,"[cond] day=%d team=%u mor=%.1f sta=%.1f form=%.2f n=%u\n",
              (int)day,(unsigned)(((unsigned)t->team.countryNumber<<8)|t->team.teamOrdinal),
              sm/(double)n,ss/(double)n,sf/(double)n,n);
      }
    }
}
/* national sides: physical state club -> national record (before) / back (after) */
static void pid_sync(TeamFileEx *home,TeamFileEx *away,int after)
{
    unsigned side,k,n=0u;
    ExpandedPlayerIdentity_EnsureBuilt();
    if(!ExpPid_Ready())return;
    for(side=0;side<2u;++side) {
        TeamFileEx *t=side?away:home;
        const unsigned cap=t==&_careerTeam?EXP_CT_CAPACITY:16u;
        if(!pid_is_national(t))continue;
        for(k=0;k<cap;++k) {
            PlayerFile *nat=(PlayerFile *)((uint8_t *)t+sizeof(TeamFile)+k*sizeof(PlayerFile)),*club;
            if(!nat->playerName[0] || (uint8_t)nat->playerName[0]==0xFFu)continue;
            /* Explicit CT call-up: use the existing exact club/slot lookup
             * even when the person is not in the initial national PID list.
             * No global search and no inferred identity from name alone. */
            const uint16_t *lk=(const uint16_t *)_careerUnavailablePlayerLookupTable;
            if(t==&_careerTeam && lk[2u*k]!=0xffffu &&
               lk[2u*k+1u]>=16u && lk[2u*k+1u]<16u+SQX_MAX){
                const uint16_t raw=lk[2u*k],idx=lk[2u*k+1u];
                TeamFileEx *source=ExpandedUniversalCatalog_RosterByRaw(raw);
                if(!source || pid_is_national(source))continue;
                club=SquadExtras_CallupPhysicalRecord(raw,idx,nat);
                if(!club || club==nat)continue;
            }else{
                const uint32_t pid=pid_of_slot(t,k);
                if(!pid || !(club=pid_club_record(pid)) || club==nat)continue;
            }
            if(after)club->cardsInjuries=(uint8_t)((club->cardsInjuries&~PID_PHYS_BITS)|(nat->cardsInjuries&PID_PHYS_BITS));
            else nat->cardsInjuries=(uint8_t)((nat->cardsInjuries&~PID_PHYS_BITS)|(club->cardsInjuries&PID_PHYS_BITS));
            ++n;
        }
    }
    if(n)fprintf(stderr,"[player-identity] %s linked=%u\n",after?"PHYSICAL_BACK_TO_CLUB":"PHYSICAL_FROM_CLUB",n);
}
static TeamFileEx *s_pid_home,*s_pid_away;

static struct {
    ExpandedCpuTraining next;
    ExpandedCpuTrainingWork work;
    TeamFileEx *team;
    uint16_t club;
    unsigned strength;
    int32_t gap;
} s_cpuMatch[2];

static unsigned cpuTeamStrength(TeamFileEx *team)
{
    unsigned total=0,count=0;
    for(unsigned i=0;i<11;++i) {
        uint16_t file;
        const PlayerFile *p=MatchSim_RosterSlot(team,i,&file);
        if(p){total+=ExpandedPlayerValue_Base(p);++count;}
    }
    return count ? total/count : 45;
}

static uint8_t cpuFacilityBand(unsigned strength)
{
    return (uint8_t)(1+(strength>=45)+(strength>=55)+(strength>=65)+(strength>=75));
}

static void cpuSeedFacilities(void)
{
    const uint32_t count=ExpandedUniversalCatalog_RosterCount();
    if(!count || !ExpPid_CpuFacilitiesNeedSeed())return;
    unsigned seeded=0;
    for(uint32_t i=0;i<count;++i) {
        const TeamFileEx *team=ExpandedUniversalCatalog_RosterAt(i);
        if(!team || pid_is_national(team))continue;
        ExpandedCpuTraining *entry=ExpPid_CpuTraining(pid_team_no(team));
        if(entry->active)continue;
        *entry=ExpandedCpuTraining_Start(1);
        entry->training=entry->fitness=cpuFacilityBand(cpuTeamStrength((TeamFileEx *)team));
        ++seeded;
    }
    if(getenv("SWOS_CPU_TRAINING_LOG"))
        fprintf(stderr,"[cpu-training] facilities_catalog=%lu seeded=%u\n",(unsigned long)count,seeded);
}

static void cpuTrainingPrepare(const ExpandedUniversalFixture *f,TeamFileEx *home,TeamFileEx *away)
{
    if(World_Current()!=WORLD_2627 || !ExpPid_Ready())return;
    cpuSeedFacilities();
    TeamFileEx *teams[]={home,away};
    for(unsigned side=0;side<2;++side) {
        TeamFileEx *team=teams[side];
        if(!team || pid_is_national(team))continue;
        const unsigned strength=cpuTeamStrength(team);
        s_cpuMatch[side].strength=strength;
        if(team==&_careerTeam)continue;
        const uint16_t club=pid_team_no(team);
        const ExpandedCpuTraining *saved=ExpPid_CpuTraining(club);
        ExpandedCpuTraining next=*saved;
        if(!next.active || !next.day) {
            next=ExpandedCpuTraining_Start(f->day_index);
            next.training=saved->active ? (uint8_t)ExpPid_CpuFacilityLevel(club,1) : cpuFacilityBand(strength);
            next.fitness=saved->active ? (uint8_t)ExpPid_CpuFacilityLevel(club,4) : next.training;
        }
        if(f->day_index<next.day)continue;
        s_cpuMatch[side].gap=f->day_index-next.lastMatch;
        s_cpuMatch[side].team=team;
        s_cpuMatch[side].club=club;
        s_cpuMatch[side].work=ExpandedCpuTraining_Advance(&next,f->day_index,club,next.training,next.fitness);
        s_cpuMatch[side].next=next;
    }
}

int ExpandedCpuTraining_MatchInputs(uint16_t club,int8_t *form,uint8_t *morale,uint8_t *stamina)
{
    for(unsigned side=0;side<2;++side) {
        if(!s_cpuMatch[side].team || s_cpuMatch[side].club!=club)continue;
        ExpandedCpuTraining_Inputs(&s_cpuMatch[side].next,form,morale,stamina);
        return 1;
    }
    return 0;
}

static void cpuTrainingTechnique(TeamFileEx *team,uint16_t club,const ExpandedCpuTraining *c,
                                 unsigned sessions,uint64_t event)
{
    static const uint8_t offset[]={0,1,1,2,2,3,3},shift[]={0,4,0,4,0,4,0};
    static const uint8_t required[]={10,20,30,50,80,110,160};
    for(unsigned i=0;i<sessions;++i) {
        const uint32_t key=ExpandedCpuTraining_WeekKey((uint32_t)event^(club+i),c->day/7);
        if((key&3u)==0)continue;
        const unsigned focus=(key>>8)%5u;
        uint16_t file;
        PlayerFile *p=MatchSim_RosterSlot(team,1u+focus*2u,&file);
        if(!p || file>=32)continue;
        const unsigned skill=(club+focus)%7u;
        uint8_t *value=(uint8_t *)&p->passing+offset[skill];
        const unsigned level=(*value>>shift[skill])&7u;
        if(level==7)continue;
        const uint32_t pid=ExpPid_ConditionPerson(club,(uint8_t)file,(const char*)p->playerName,p->nationality);
        if(!pid)continue;
        unsigned progress=ExpPid_TrainingValue(pid,0,skill)+4u+c->training;
        if(progress>=required[level]){
            *value=(uint8_t)((*value&~(7u<<shift[skill]))|((level+1u)<<shift[skill]));
            team->team.playerValuesDirty=TEAM_VALUES_DIRTY;
            progress-=required[level];
        }
        ExpPid_SetTrainingValue(pid,0,skill,(uint8_t)progress);
    }
}

static void cpuTrainingFinish(const ExpandedUniversalFixture *f,const ExpandedUniversalMatchWitness *w,unsigned path)
{
    static int log=-1;
    if(log<0)log=getenv("SWOS_CPU_TRAINING_LOG")!=NULL;
    for(unsigned side=0;side<2;++side) {
        TeamFileEx *team=s_cpuMatch[side].team;
        if(!team)continue;
        ExpandedCpuTraining c=s_cpuMatch[side].next;
        const int difference=(int)w->score.home-(int)w->score.away;
        const float outcome=difference==0 ? 0.5f : ((difference>0)==(side==0) ? 1.0f : 0.0f);
        const float strength=(float)s_cpuMatch[side].strength-(float)s_cpuMatch[1u-side].strength;
        const float expected=1.0f/(1.0f+expf(-(strength/8.0f+(side==0 ? 0.25f : -0.25f))));
        const float fatigue=c.fatigue;
        const float effect=ExpandedCpuTraining_Effect(&c);
        ExpandedCpuTraining_Result(&c,f->day_index,outcome,expected);
        c.form=roundf(c.form*100)/100;
        c.morale=roundf(c.morale*100)/100;
        c.fatigue=roundf(c.fatigue*100)/100;
        const uint16_t club=s_cpuMatch[side].club;
        *ExpPid_CpuTraining(club)=c;
        cpuTrainingTechnique(team,club,&c,s_cpuMatch[side].work.technicalSessions,f->event_id);
        if(log)fprintf(stderr,"[cpu-training] event=%llu path=%u club=%u gap=%ld pre=%.2f post=%.2f form=%.2f morale=%.2f effect=%+.3f facilities=%u/%u sessions=%u\n",
            (unsigned long long)f->event_id,path,club,(long)s_cpuMatch[side].gap,
            fatigue,c.fatigue,c.form,c.morale,effect,c.training,c.fitness,s_cpuMatch[side].work.technicalSessions);
    }
}
static struct { TeamFileEx *team; uint16_t idx; uint8_t saved; } s_pd_mark[64];
static unsigned s_pd_nmark;
/* Board-only scope: no real suspension marks or EXTRA promotions. */
static TeamFileEx *s_preview_team;
static uint32_t s_preview_suspended;
int ExpandedUniversal_MatchdaySuspended(const TeamFileEx *team,unsigned idx)
{
    if(team && team==s_preview_team && idx<32u &&
       (s_preview_suspended & (UINT32_C(1)<<idx)))return 1;
    for(unsigned i=0;i<s_pd_nmark;++i)
        if(s_pd_mark[i].team==team && s_pd_mark[i].idx==idx)return 1;
    return 0;
}
static PlayerFile *pd_player(TeamFileEx *t,uint16_t idx)
{
    if(!t || idx>=32u)return NULL;
    if(t==&_careerTeam || idx<16u)return (PlayerFile *)((uint8_t *)t+sizeof(TeamFile)+(size_t)idx*sizeof(PlayerFile));
    if(pid_is_national(t))return NULL;
    return s_preview_team?SquadExtras_PeekBenchRecord(pid_team_no(t),idx):
        SquadExtras_BenchRecord(pid_team_no(t),idx);
}
/* Capture original player IDs once, before the live game. No identity
 * lookups, allocations or RNG in the per-substitution 50 Hz check. */
static void youth_capture(TeamFileEx *home,TeamFileEx *away)
{
    TeamFileEx *teams[2]={home,away};
    memset(s_live_youth,0,sizeof s_live_youth);
    if(!s_squad_limits.strict_limits || !s_squad_limits.min_young)return;
    for(unsigned s=0;s<2u;++s)
        for(unsigned j=0;j<32u;++j) {
            uint16_t id=0;
            const PlayerFile *p=MatchSim_RosterSlot(teams[s],j,&id);
            if(p && id<32u)s_live_youth[s][id]=(uint8_t)((squad_flags(p)&EXP_MD_YOUNG)!=0u);
        }
}
int ExpandedUniversal_YouthChangeAllows(const TeamGeneralInfo *team,unsigned outgoing,unsigned incoming)
{
    unsigned on_pitch=0,dismissed=0,side;
    const PlayerInfo *out,*in;
    if(!s_subw.active || !s_squad_limits.strict_limits || !s_squad_limits.min_young)return 1;
    if(!team || !team->inGameTeamPtr || !team->spritesTable || outgoing>=11u || incoming<11u ||
       incoming>=ExpBench_RecordCount(team->inGameTeamPtr) ||
       (team->teamNumber!=1 && team->teamNumber!=2))return 0;
    side=(unsigned)team->teamNumber-1u;
    out=ExpBench_RecordAt(team->inGameTeamPtr,outgoing);
    in=ExpBench_RecordAt(team->inGameTeamPtr,incoming);
    if(!out || !in || (uint8_t)out->playerIndex>=32u || (uint8_t)in->playerIndex>=32u)return 0;
    for(unsigned j=0;j<11u;++j) {
        const PlayerInfo *p=ExpBench_RecordAt(team->inGameTeamPtr,j);
        const Sprite *sp=team->spritesTable[j];
        if(!p || !sp || (uint8_t)p->playerIndex>=32u)return 0;
        if(!s_live_youth[side][(uint8_t)p->playerIndex])continue;
        if(sp->sentAway || sp->cards<0)++dismissed;else ++on_pitch;
    }
    if(team->spritesTable[outgoing]->sentAway || team->spritesTable[outgoing]->cards<0)return 0;
    /* Only the explicitly configured exception reduces the minimum.
     * Injury flags and suspensions after the game are not dismissals. */
    return ExpMd_YouthChangeAllowed(ExpMd_YouthRequired(&s_squad_limits,dismissed),on_pitch,
        s_live_youth[side][(uint8_t)out->playerIndex],s_live_youth[side][(uint8_t)in->playerIndex],0u);
}
static void pd_restore(void)
{
    memset(s_cpuMatch,0,sizeof s_cpuMatch);
    unsigned i;
    for(i=0;i<s_pd_nmark;++i) {
        PlayerFile *pf=pd_player(s_pd_mark[i].team,s_pd_mark[i].idx);
        if(pf)pf->cardsInjuries=(uint8_t)((pf->cardsInjuries&~0x03u)|(s_pd_mark[i].saved&0x03u));
    }
    s_pd_nmark=0u;
}
/* Resolve CE person/slot identifiers once, identically for preview and match. */
static uint32_t pd_suspended_mask(const ExpandedUniversalFixture *f,TeamFileEx *t,ExpandedClubKey key)
{
    struct ExpPdRules rules;
    uint32_t pl[32],mask=0u;
    if(!f || !t || !ExpCe_PlayerDisciplineRules(f->key.edition.competition.stable_competition,
                    EXP_CE_STAGE_PHASE(f->key.stage),&rules))return 0u;
    uint32_t n=ExpPd_Suspended(f->key.edition.competition.stable_competition,
        f->key.edition.start_day,f->key.edition.sequence,key.stable_club,pl,32u);
    if(rules.pool && n<32u)n+=ExpPd_Suspended(rules.pool,0,0u,key.stable_club,pl+n,32u-n);
    for(uint32_t i=0;i<n && i<32u;++i) {
        uint32_t k=pl[i];
        if(k&UINT32_C(0x80000000)) {
            for(k=0;k<32u;++k)
                if(pid_of_slot(t,k)==(pl[i]&UINT32_C(0x7fffffff)))break;
        }
        if(k<32u)mask|=UINT32_C(1)<<k;
    }
    return mask;
}
/* OG base preview for a specific CE fixture before SetupPlayers.
 * Only temporary national physical bits are touched and restored.
 * The planner reads competition suspension through the same mask resolver. */
int ExpandedUniversal_NativePreviewStrength(const ExpandedUniversalFixture *f,
    TeamFileEx *team,unsigned side,uint16_t bench,uint16_t discipline,int computer,uint16_t *out)
{
    ExpandedClubKey key={0};
    uint8_t saved[32];
    unsigned cap=0u;
    int ok;
    if(!f || !team || !out || side>1u || s_preview_team ||
       !ExpandedUniversal_NativeTeamKey(team,&key) ||
       !ExpandedClubKey_Equal(key,side?f->away:f->home))return 0;
    s_preview_team=team;
    if(pid_is_national(team)) {
        cap=team==&_careerTeam?EXP_CT_CAPACITY:16u;
        if(cap>32u)cap=32u;
        for(unsigned k=0;k<cap;++k)saved[k]=pd_player(team,(uint16_t)k)->cardsInjuries;
        pid_sync(team,NULL,0);
    } else ExpandedPlayerIdentity_EnsureBuilt();
    s_preview_suspended=pd_suspended_mask(f,team,key);
    ok=MatchSim_DebugPreviewStrength(team,bench,discipline,computer,out);
    for(unsigned k=0;k<cap;++k)pd_player(team,(uint16_t)k)->cardsInjuries=saved[k];
    s_preview_suspended=0u;s_preview_team=NULL;
    return ok;
}
static void pd_mark(const ExpandedUniversalFixture *f,TeamFileEx *home,TeamFileEx *away)
{
    pd_restore();
    ExpCards_ResetDirectRed();
    s_pid_home=home;s_pid_away=away;
    pid_sync(home,away,0);
    if(!f)return;
    cpuTrainingPrepare(f,home,away);
    for(unsigned side=0;side<2u;++side) {
        TeamFileEx *t=side?away:home;
        const uint32_t mask=pd_suspended_mask(f,t,side?f->away:f->home);
        unsigned n=0u;
        for(unsigned i=0;i<32u && s_pd_nmark<64u;++i) {
            PlayerFile *pf;
            if(!(mask&(UINT32_C(1)<<i)))continue;
            pf=pd_player(t,(uint16_t)i);
            if(!pf)continue;
            s_pd_mark[s_pd_nmark].team=t;s_pd_mark[s_pd_nmark].idx=(uint16_t)i;s_pd_mark[s_pd_nmark].saved=pf->cardsInjuries;
            ++s_pd_nmark;++n;
            if(!(pf->cardsInjuries&0x03u))pf->cardsInjuries=(uint8_t)(pf->cardsInjuries|0x01u);
        }
        if(n)fprintf(stderr,"[ce-player-discipline] SUSPENDED event=%llu side=%u players=%u\n",
                     (unsigned long long)f->event_id,side,n);
    }
}
static uint8_t s_pd_path;   /* 0 no OG match, 1 QUICK, 2 50 Hz (cards source) */
static void pd_witness_quick(ExpandedUniversalMatchWitness *w)
{
    /* New QUICK CE 2627 fills cards from its own event record; legacy QUICK
     * still has no certified card event log. */
    unsigned i;
    w->npcards=0u;
    if(World_Current()!=WORLD_2627)return;
    {
        const ExpandedQuickMatchRecord *rec=ExpandedQuickCE_Last();
        if(!rec || !rec->valid)return;
        for(i=0u;i<rec->nevents && w->npcards<EXP_WITNESS_MAX_PCARDS;++i) {
            const ExpQuickEvent *e=&rec->ev[i];
            if(e->type!=EXP_QM_EV_YELLOW && e->type!=EXP_QM_EV_RED && e->type!=EXP_QM_EV_RED2)continue;
            w->pc_side[w->npcards]=e->side;
            w->pc_player[w->npcards]=(uint16_t)e->player_idx;
            w->pc_yellow[w->npcards]=(uint8_t)(e->type==EXP_QM_EV_YELLOW?1u:0u);
            w->pc_red[w->npcards]=(uint8_t)(e->type==EXP_QM_EV_RED?2u:e->type==EXP_QM_EV_RED2?1u:0u);
            ++w->npcards;
        }
    }
}
static void pd_witness_50hz(ExpandedUniversalMatchWitness *w)
{
    extern TeamGame _topTeamInGame,_bottomTeamInGame;
    unsigned side,i;
    w->npcards=0u;
    for(side=0;side<2u;++side) {
        TeamGame *tg=side?&_bottomTeamInGame:&_topTeamInGame;
        const unsigned n=ExpBench_RecordCount(tg);
        for(i=0;i<n && w->npcards<EXP_WITNESS_MAX_PCARDS;++i) {
            const PlayerInfo *pi=ExpBench_RecordAt(tg,i);
            /* OG card states: 1/2 booked, 3/4 sent off; previousCards = state at kick-off */
            if((uint8_t)pi->playerIndex>=32u)continue;
            const int red=pi->numYellowCards>=3,yel=!red && pi->numYellowCards>pi->previousCards;
            if(!red && !yel)continue;
            w->pc_side[w->npcards]=(uint8_t)side;w->pc_player[w->npcards]=(uint16_t)(uint8_t)pi->playerIndex;
            w->pc_yellow[w->npcards]=(uint8_t)yel;
            w->pc_red[w->npcards]=(uint8_t)(red?(ExpCards_WasDirectRed(tg,(uint8_t)pi->playerIndex)?2:1):0);
            ++w->npcards;
        }
    }
}
/* =========================================================================
 * NEW QUICK CE 2627 model (user-approved design, dry-tested values).
 * Pure deterministic simulation on the nominated roster; writes the same
 * PlayerFile counters/status + witness facts as the old quick path.
 * ========================================================================= */
#include "expanded_quick_match.h"
#include "random.h"
#include <math.h>

static ExpandedQuickMatchRecord s_qm_ring[EXP_QM_RING];
static unsigned s_qm_next;
static uint64_t s_new_quick_event;
void ExpandedQuickCE_Reset(void){ memset(s_qm_ring,0,sizeof s_qm_ring);s_qm_next=0u;s_new_quick_event=0u; }
void ExpandedQuickCE_Store(const ExpandedQuickMatchRecord *rec)
{
    if(!rec || !rec->valid)return;
    s_qm_ring[s_qm_next%EXP_QM_RING]=*rec;
    s_qm_next=(s_qm_next+1u)%EXP_QM_RING;
    s_new_quick_event=rec->event_id;
}
const ExpandedQuickMatchRecord *ExpandedQuickCE_Last(void)
{
    unsigned i;
    for(i=0u;i<EXP_QM_RING;++i) {
        unsigned k=(s_qm_next+EXP_QM_RING-1u-i)%EXP_QM_RING;
        if(s_qm_ring[k].valid)return &s_qm_ring[k];
    }
    return NULL;
}
const ExpandedQuickMatchRecord *ExpandedQuickCE_Find(uint64_t event_id)
{
    unsigned i;
    if(!event_id)return NULL;
    for(i=0u;i<EXP_QM_RING;++i) {
        unsigned k=(s_qm_next+EXP_QM_RING-1u-i)%EXP_QM_RING;
        if(s_qm_ring[k].valid && s_qm_ring[k].event_id==event_id)return &s_qm_ring[k];
    }
    return NULL;
}
char *ExpandedQuickCE_EventsEncode(void)
{
    const ExpandedQuickMatchRecord *r=ExpandedQuickCE_Last();
    size_t n,cap,i,o;
    char *t;
    static const char hx[]="0123456789abcdef";
    if(!r || !r->valid) {
        t=(char *)malloc(6u);if(t)memcpy(t,"PE01;",6u);return t;
    }
    n=sizeof *r;cap=5u+n*2u+1u;
    t=(char *)malloc(cap);if(!t)return NULL;
    memcpy(t,"PE01;",5u);o=5u;
    { const uint8_t *b=(const uint8_t *)r;
      for(i=0;i<n;++i){t[o++]=hx[b[i]>>4];t[o++]=hx[b[i]&15u];}
    }
    t[o]=0;return t;
}
int ExpandedQuickCE_EventsValidate(const char *text)
{
    size_t n;
    if(!text || strncmp(text,"PE01;",5))return 0;
    n=strlen(text+5);
    if(!n)return 1;
    if(n!=2u*sizeof(ExpandedQuickMatchRecord))return 0;
    for(size_t i=0;i<n;++i){char c=text[5+i];if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return 0;}
    { ExpandedQuickMatchRecord r;const char *p=text+5;
      for(size_t i=0;i<sizeof r;++i){unsigned v=(unsigned)(p[i*2]-'0');if(p[i*2]>='a')v=(unsigned)(p[i*2]-'a'+10);v<<=4;{unsigned w=(unsigned)(p[i*2+1]-'0');if(p[i*2+1]>='a')w=(unsigned)(p[i*2+1]-'a'+10);v|=w;}((uint8_t *)&r)[i]=(uint8_t)v;}
      if(!r.valid || r.nevents>EXP_QM_MAX_EVENTS)return 0;
    }
    return 1;
}
int ExpandedQuickCE_EventsDecode(const char *text)
{
    ExpandedQuickMatchRecord r;const char *p;
    if(!ExpandedQuickCE_EventsValidate(text))return 0;
    if(!text[5])return 1;
    memset(&r,0,sizeof r);p=text+5;
    for(size_t i=0;i<sizeof r;++i){unsigned v=(unsigned)(p[i*2]-'0');if(p[i*2]>='a')v=(unsigned)(p[i*2]-'a'+10);v<<=4;{unsigned w=(unsigned)(p[i*2+1]-'0');if(p[i*2+1]>='a')w=(unsigned)(p[i*2+1]-'a'+10);v|=w;}((uint8_t *)&r)[i]=(uint8_t)v;}
    ExpandedQuickCE_Store(&r);
    return 1;
}
static uint64_t qm_mix(uint64_t x)
{
    x^=x>>33;x*=UINT64_C(0xFF51AFD7ED558CCD);x^=x>>33;
    x*=UINT64_C(0xC4CEB9FE1A85EC53);x^=x>>33;return x;
}
static uint32_t qm_hash32(uint64_t x){return (uint32_t)qm_mix(x);}
static uint32_t qm_skill(const PlayerFile *pf,unsigned which)
{
    unsigned b;
    switch(which){
    case 0:b=(uint8_t)pf->passing;return b&7u;
    case 1:b=(uint8_t)pf->velocityHeading;return (b>>4)&7u;
    case 2:b=(uint8_t)pf->velocityHeading;return b&7u;
    case 3:b=(uint8_t)pf->tacklingControl;return (b>>4)&7u;
    case 4:b=(uint8_t)pf->tacklingControl;return b&7u;
    case 5:b=(uint8_t)pf->speedFinishing;return (b>>4)&7u;
    default:b=(uint8_t)pf->speedFinishing;return b&7u;
    }
}
typedef struct QP {
    TeamFileEx *team;PlayerFile *pf;uint16_t idx;uint8_t nat_role,role;
    uint8_t on,starter,yellow,sent_off,inj;uint16_t enter_min;
    uint8_t cond_mor,cond_sta;
    int8_t cond_form;
    uint32_t condition_pid;
    uint16_t base_val[8];uint8_t base_mask;
} QP;
typedef struct QS {
    TeamFileEx *team;QP p[32];unsigned np,subs_used,bench_slots;double factor;
} QS;
typedef struct QMatch {
    QS s[2];ExpandedUniversalFixture fixture;ExpandedUniversalNativeMatch ctx;
    int score[2];int minute;int stat_col;
    double initial_att[2],initial_def[2],initial_lam[2];
    uint8_t ref_profile;double ref_mult;
    int8_t mol_side;double boost_pct[2];
    ExpandedQuickMatchRecord rec;
} QMatch;
static const double q_attw[8]={0.0,0.30,0.30,0.30,1.10,1.10,0.90,1.40};
static const double q_defw[8]={1.50,1.00,1.00,1.30,0.50,0.50,0.80,0.20};
static double qm_role_card(int role)
{
    static const double m[8]={0.15,1.10,1.10,1.10,0.95,0.95,1.15,0.85};
    return m[role>=0&&role<8?role:6];
}
static double qm_base_value(QP *q,uint8_t role)
{
    uint8_t r=role<8u?role:0u;
    if(!(q->base_mask&(1u<<r))) {
        q->base_val[r]=(uint16_t)ExpandedPlayerValue_ActualForPerson(q->pf,r,q->cond_form,
            q->cond_mor,q->cond_sta,q->condition_pid);
        q->base_mask|=(uint8_t)(1u<<r);
    }
    return (double)q->base_val[r];
}
static double qm_actual(QP *q,int minute)
{
    int mins=minute-(int)q->enter_min;
    double stam,inj=1.0;
    if(mins<0)mins=0;
    stam=1.0-0.005*(double)mins;
    if(stam<0.60)stam=0.60;
    if(q->inj==1)inj=0.80;
    else if(q->inj==2)inj=0.50;
    else if(q->inj==3)inj=0.20;
    return qm_base_value(q,q->role)*stam*inj;
}
static void qm_strength(QS *s,int minute,double *att,double *def)
{
    double a=0.0,da=0.0,d=0.0,dd=0.0;
    unsigned i;
    for(i=0u;i<s->np;++i) {
        QP *q=&s->p[i];
        double v;
        int r;
        if(!q->on || q->sent_off || q->inj>=4)continue;
        v=qm_actual(q,minute);
        r=q->role;
        if(r<0||r>7)r=6;
        a+=v*q_attw[r];da+=q_attw[r];
        d+=v*q_defw[r];dd+=q_defw[r];
    }
    *att=da>0.0?a/da:0.0;
    *def=dd>0.0?d/dd:0.0;
}
static double qm_clamp_lambda(double x)
{
    if(x<0.15)x=0.15;
    if(x>4.5)x=4.5;
    return x;
}
static uint8_t s_qm_pois[91][256];
static int s_qm_pois_ready;
static void qm_pois_init(void)
{
    int bi,u,k;
    if(s_qm_pois_ready)return;
    for(bi=0;bi<91;++bi) {
        const double lam=bi*0.05;
        double cdf[11],term=exp(-lam),sum=term;
        for(k=0;k<=10;++k) {
            if(k==0){term=exp(-lam);sum=term;}
            else {term*=lam/(double)k;sum+=term;}
            cdf[k]=sum;
        }
        for(u=0;u<256;++u) {
            const double q=((double)u+0.5)/256.0;
            int pick=10;
            for(k=0;k<=10;++k)if(q<=cdf[k]){pick=k;break;}
            s_qm_pois[bi][u]=(uint8_t)pick;
        }
    }
    s_qm_pois_ready=1;
}
static int qm_sample_goals(double lam)
{
    int bi;
    if(lam<0.0)lam=0.0;
    bi=(int)(lam/0.05+0.5);
    if(bi<0)bi=0;
    if(bi>90)bi=90;
    return (int)s_qm_pois[bi][Rand2()&255u];
}
static void qm_copy_name(char dst[EXP_QM_NAME],const PlayerFile *pf)
{
    unsigned i=0u;
    if(!pf){dst[0]=0;return;}
    while(i+1u<EXP_QM_NAME && pf->playerName[i]) {
        char c=(char)pf->playerName[i];
        dst[i]=(c>='a'&&c<='z')?(char)(c-32):c;
        ++i;
    }
    dst[i]=0;
}
static void qm_add_event(QMatch *m,uint8_t type,uint8_t side,uint8_t minute,
                         uint16_t pidx,uint16_t subidx,uint8_t level,
                         const PlayerFile *pf,const PlayerFile *subpf)
{
    ExpandedQuickMatchRecord *r=&m->rec;
    if(r->nevents>=EXP_QM_MAX_EVENTS)return;
    {
        ExpQuickEvent *e=&r->ev[r->nevents++];
        memset(e,0,sizeof *e);
        e->type=type;e->side=side;e->minute=minute;e->level=level;
        e->player_idx=pidx;e->sub_idx=subidx;
        qm_copy_name(e->name,pf);
        qm_copy_name(e->sub_name,subpf);
    }
}
typedef struct QmBoostCache {
    uint64_t key;int8_t lo,hi;uint8_t valid;
} QmBoostCache;
static QmBoostCache s_qm_boost_cache[1024];
static void qm_boost_range(const ExpCeEdition *ed,const ExpandedUniversalFixture *f,
                           const ExpandedClubKey *club,int8_t *lo,int8_t *hi)
{
    unsigned n,k,rank=0u,i;
    uint64_t base,ck;
    uint32_t mine,h;
    QmBoostCache *slot;
    *lo=0;*hi=0;
    if(!ed || ed->nentrants<2u)return;
    ck=qm_mix(((uint64_t)f->key.edition.competition.world<<48)^
        ((uint64_t)f->key.edition.competition.stable_competition<<16)^
        ((uint64_t)(uint32_t)f->key.edition.start_day<<8)^f->key.edition.sequence^
        ((uint64_t)club->stable_club<<1)^0x9E3779B97F4A7C15ULL);
    slot=&s_qm_boost_cache[ck&1023u];
    if(slot->valid && slot->key==ck) { *lo=slot->lo;*hi=slot->hi;return; }
    n=ed->nentrants;
    /* User 21/12/2026: double the frequency of black seasons/surprises
     * by doubling the boosted clubs per edition (was 1/2/3). */
    k=n<8u?2u:n<=15u?4u:6u;
    if(k>n)k=n;
    base=qm_mix(((uint64_t)f->key.edition.competition.world<<48)^
        ((uint64_t)f->key.edition.competition.stable_competition<<16)^
        ((uint64_t)(uint32_t)f->key.edition.start_day<<8)^f->key.edition.sequence);
    mine=qm_hash32(base ^ ((uint64_t)club->stable_club*UINT64_C(0x9E3779B97F4A7C15)));
    for(i=0u;i<n;++i) {
        const ExpandedClubKey *ec=&ed->entrants[i].club;
        if(ec->stable_club==club->stable_club)continue;
        h=qm_hash32(base ^ ((uint64_t)ec->stable_club*UINT64_C(0x9E3779B97F4A7C15)));
        if(h<mine || (h==mine && ec->stable_club<club->stable_club))++rank;
    }
    if(rank>=k){
        slot->key=ck;slot->lo=0;slot->hi=0;slot->valid=1u;
        return;
    }
    {
        int sign=((qm_hash32(base^((uint64_t)club->stable_club*31u^0x5bd1e995u))&0xffu)>=115u)?1:-1; /* 55% positive: balance black seasons/surprises */
        unsigned a=20u+qm_hash32(base^((uint64_t)club->stable_club*17u^0x12345u))%41u;
        unsigned b=20u+qm_hash32(base^((uint64_t)club->stable_club*29u^0x6789au))%41u;
        if(a>b){unsigned t=a;a=b;b=t;}
        *lo=(int8_t)(sign*(int)a);
        *hi=(int8_t)(sign*(int)b);
    }
    slot->key=ck;slot->lo=*lo;slot->hi=*hi;slot->valid=1u;
}
static double qm_sample_boost(int8_t lo,int8_t hi,uint64_t fid,uint32_t stable,double *pct_out)
{
    double u,pct;
    if(!lo && !hi){if(pct_out)*pct_out=0.0;return 1.0;}
    u=(double)(qm_hash32(fid*31u+(uint64_t)stable)&0xffffu)/65535.0;
    pct=(double)lo+((double)hi-(double)lo)*u;
    if(pct_out)*pct_out=pct;
    return 1.0+pct/100.0;
}
static void qm_init_side(QS *s,TeamFileEx *team,unsigned bench)
{
    unsigned slot,n;
    memset(s,0,sizeof *s);
    s->team=team;
    for(slot=0u;slot<11u && s->np<32u;++slot) {
        uint16_t id=0xffffu;
        PlayerFile *pf=MatchSim_RosterSlot(team,slot,&id);
        QP *q;
        int role;
        if(!pf)continue;
        q=&s->p[s->np++];
        memset(q,0,sizeof *q);
        q->team=team;q->pf=pf;q->idx=id;
        q->nat_role=(uint8_t)(((uint8_t)pf->positionAndFace&PF_POSITION_MASK)>>PF_POSITION_SHIFT);
        role=ExpandedPlayerValue_SlotRole(team,slot);
        q->role=(uint8_t)(role>=0&&role<=7?role:q->nat_role);
        q->cond_mor=65u;q->cond_sta=65u;
        { uint8_t cm=65u,cs=65u;
          q->condition_pid=ExpPid_ConditionPerson(pid_team_no(team),(uint8_t)id,
              (const char*)pf->playerName,pf->nationality);
          if(q->condition_pid){cm=ExpPid_GetMorale(q->condition_pid);cs=ExpPid_GetStamina(q->condition_pid);q->cond_mor=cm;q->cond_sta=cs;}
        }
        q->cond_form=(int8_t)pf->form;
        ExpandedCpuTraining_MatchInputs(pid_team_no(team),&q->cond_form,&q->cond_mor,&q->cond_sta);
        q->on=1u;q->starter=1u;q->enter_min=0u;
    }
    n=bench>15u?15u:bench;
    if(n>15u)n=15u;
    for(slot=11u;slot<11u+n && s->np<32u;++slot) {
        uint16_t id=0xffffu;
        PlayerFile *pf=MatchSim_RosterSlot(team,slot,&id);
        QP *q;
        if(!pf)break;
        q=&s->p[s->np++];
        memset(q,0,sizeof *q);
        q->team=team;q->pf=pf;q->idx=id;
        q->nat_role=(uint8_t)(((uint8_t)pf->positionAndFace&PF_POSITION_MASK)>>PF_POSITION_SHIFT);
        q->role=q->nat_role;
        q->cond_form=(int8_t)pf->form;
        ExpandedCpuTraining_MatchInputs(pid_team_no(team),&q->cond_form,&q->cond_mor,&q->cond_sta);
        q->on=0u;q->starter=0u;q->enter_min=0u;
    }
    s->bench_slots=s->np>11u?(unsigned)(s->np-11u):0u;
}
static int qm_sub_one(QS *s,QMatch *m,unsigned out_i,unsigned in_i,int minute)
{
    QP *out=&s->p[out_i],*in=&s->p[in_i];
    if(!out->on || in->on || in->sent_off)return 0;
    if(out->role==0u && in->nat_role!=0u)return 0;
    out->on=0u;
    in->on=1u;in->role=out->role;in->enter_min=(uint16_t)minute;
    ++s->subs_used;
    qm_add_event(m,EXP_QM_EV_SUB,(uint8_t)(s==&m->s[1]), (uint8_t)minute,
                 out->idx,in->idx,0u,out->pf,in->pf);
    return 1;
}
static int qm_immediate_sub(QS *s,QMatch *m,unsigned out_i,int minute)
{
    unsigned i,best=0u,found=0u;
    double bestv=-1.0;
    if(s->subs_used>=5u || !s->p[out_i].on)return 0;
    if(s->p[out_i].role==0u) {
        for(i=0u;i<s->np;++i)if(!s->p[i].on&&s->p[i].starter==0u&&s->p[i].nat_role==0u) {
            best=i;found=1u;break;
        }
        if(!found)return 0;
    } else {
        for(i=0u;i<s->np;++i) {
            QP *q=&s->p[i];
            double v;
            if(q->on||q->starter||q->sent_off||q->nat_role==0u)continue;
            v=qm_base_value(q,s->p[out_i].role);
            if(!found || v>bestv){bestv=v;best=i;found=1u;}
        }
        if(!found)return 0;
    }
    return qm_sub_one(s,m,out_i,best,minute);
}
int ExpandedUniversal_NativeQuickXIStrength(const ExpandedUniversalFixture *f,
    TeamFileEx *team,unsigned side,uint16_t bench,uint16_t *actual_out,uint16_t *base_out)
{
    ExpandedClubKey key={0};
    double asum=0.0,bsum=0.0;
    unsigned slot,n=0u;
    (void)bench;
    if(!f || !team || side>1u || !actual_out || !base_out)return 0;
    if(!ExpandedUniversal_NativeTeamKey(team,&key) ||
       !ExpandedClubKey_Equal(key,side?f->away:f->home))return 0;
    for(slot=0u;slot<11u;++slot) {
        uint16_t id=0xffffu;
        PlayerFile *pf=MatchSim_RosterSlot(team,slot,&id);
        unsigned role;
        int sr;
        if(!pf)continue;
        role=((uint8_t)pf->positionAndFace & PF_POSITION_MASK)>>PF_POSITION_SHIFT;
        sr=ExpandedPlayerValue_SlotRole(team,slot);
        if(sr>=0)role=(unsigned)sr;
        else if(slot==0u)role=0u;
        asum+=(double)ExpandedPlayerValue_Actual(pf,(uint8_t)role,(int8_t)pf->form,
                (uint8_t)EXPANDED_PLAYER_MORALE_NEUTRAL,
                (uint8_t)EXPANDED_PLAYER_STAMINA_NEUTRAL);
        bsum+=(double)ExpandedPlayerValue_Base(pf);
        ++n;
    }
    if(!n)return 0;
    *actual_out=(uint16_t)(asum/(double)n+0.5);
    *base_out=(uint16_t)(bsum/(double)n+0.5);
    return 1;
}
static void qm_sub_window(QS *s,QMatch *m,uint8_t side,int minute,int diff)
{
    int limit=0;
    unsigned i,j,used=0u;
    struct {double gain;unsigned out_i,in_i;} cand[11*15];
    unsigned nc=0u;
    if(minute==45) {
        if(diff!=-2 && diff!=-1)return;
        limit=2;
    } else if(minute==68) {
        limit=5;
    } else return;
    if(s->subs_used>=5u)return;
    for(i=0u;i<s->np;++i) {
        QP *out=&s->p[i];
        double cur,v;
        if(!out->on || out->sent_off || out->inj>=4 || out->role==0u)continue;
        cur=qm_actual(out,minute);
        for(j=0u;j<s->np;++j) {
            QP *in=&s->p[j];
            double gain;
            if(in->on || in->starter || in->sent_off || in->nat_role==0u)continue;
            v=qm_base_value(in,out->role);
            gain=v-cur;
            if(gain<=-5.75)continue;
            if(nc<(sizeof cand/sizeof cand[0])) {
                cand[nc].gain=gain;cand[nc].out_i=i;cand[nc].in_i=j;++nc;
            }
        }
    }
    while(used<(unsigned)limit && s->subs_used<5u) {
        unsigned best=UINT_MAX,bi;
        unsigned used_out[32]={0},used_in[32]={0};
        for(i=0u;i<nc;++i) {
            if(cand[i].gain<-1e9)continue;
            if(!s->p[cand[i].out_i].on || s->p[cand[i].in_i].on)continue;
            if(best==UINT_MAX || cand[i].gain>cand[best].gain)best=i;
        }
        if(best==UINT_MAX)break;
        bi=best;
        if(cand[bi].gain<-1e9)break;
        qm_sub_one(s,m,cand[bi].out_i,cand[bi].in_i,minute);
        used++;
        cand[bi].gain=-1e9;
        (void)used_out;(void)used_in;
    }
}
static int qm_pick_scorer(QS *s,int minute)
{
    unsigned i,n=0u;
    unsigned act[32];
    double w[32],tot=0.0,u,acc=0.0;
    for(i=0u;i<s->np;++i) {
        QP *q=&s->p[i];
        double ww;
        if(!q->on || q->sent_off || q->inj>=4)continue;
        ww=0.0;
        switch(q->role) {
        case 0:ww=0.01;break;case 1:case 2:case 3:ww=0.25;break;
        case 4:case 5:ww=0.55;break;case 6:ww=0.75;break;default:ww=1.30;break;
        }
        ww*=1.0+0.08*(double)qm_skill(q->pf,6)+0.03*(double)qm_skill(q->pf,4);
        act[n]=(unsigned)q->idx;w[n]=ww;tot+=ww;++n;
    }
    if(!n || tot<=0.0)return -1;
    u=(double)(GetRandomWord()&0xffffu)/65536.0*tot;
    for(i=0u;i<n;++i) {
        acc+=w[i];
        if(u<=acc)return (int)act[i];
    }
    return (int)act[n-1u];
}
static void qm_apply_goal(QMatch *m,uint8_t side,int minute)
{
    QS *s=&m->s[side];
    const QS *os=&m->s[1-side];
    unsigned i;
    if((GetRandomWord()&0xffffu)<0x0780u) { /* ~3% own goal */
        int pick=-1;
        unsigned n=0u;
        for(i=0u;i<os->np;++i) if(os->p[i].on&&!os->p[i].sent_off&&os->p[i].inj<4)++n;
        if(n){
            unsigned k=(GetRandomWord()%n);
            for(i=0u;i<os->np;++i) if(os->p[i].on&&!os->p[i].sent_off&&os->p[i].inj<4) {
                if(k--==0u){pick=(int)i;break;}
            }
        }
        if(pick>=0) {
            QP *q=&os->p[pick];
            m->score[side]++;
            s->team->team.writesZeroHere++;
            qm_add_event(m,EXP_QM_EV_GOAL,side,(uint8_t)minute,q->idx,0xffffu,1u,q->pf,NULL);
            return;
        }
    }
    {
        int pi=qm_pick_scorer(s,minute);
        if(pi<0){m->score[side]++;return;}
        m->score[side]++;
        for(i=0u;i<s->np;++i)if((int)s->p[i].idx==pi)break;
        if(i<s->np) {
            QP *q=&s->p[i];
            MatchSim_QuickRecordGoal(side,s->team,(unsigned)q->idx,(unsigned)m->stat_col);
            qm_add_event(m,EXP_QM_EV_GOAL,side,(uint8_t)minute,q->idx,0xffffu,0u,q->pf,NULL);
        }
    }
}
static void qm_sample_segment(QMatch *m,int m0,int m1)
{
    double dt=(double)(m1-m0);
    double att[2],def[2];
    int side;
    if(dt<=0.0)return;
    qm_strength(&m->s[0],m0,&att[0],&def[0]);
    qm_strength(&m->s[1],m0,&att[1],&def[1]);
    for(side=0;side<2;++side) {
        double lam;
        int goals,k;
        lam=1.05*(att[side]/(def[1-side]>0.0?def[1-side]:1.0))*(side==0?1.50:1.0)*m->s[side].factor;
        lam=qm_clamp_lambda(lam)*dt/90.0;
        goals=qm_sample_goals(lam);
        for(k=0;k<goals;++k) {
            int gmin=m0+(int)((GetRandomWord()*(uint32_t)(m1-m0))>>16);
            if(gmin>=m1)gmin=m1-1;
            if(gmin<m0)gmin=m0;
            qm_apply_goal(m,(uint8_t)side,gmin);
        }
    }
}
typedef struct QEv {uint8_t side,p,type;uint16_t minute;} QEv;
static void qm_play_interval(QMatch *m,int m0,int m1)
{
    QEv evs[96];unsigned nev=0u;
    unsigned side,p,i;
    double dt=(double)(m1-m0);
    if(dt<=0.0)return;
    for(side=0;side<2u;++side) {
        QS *s=&m->s[side];
        for(p=0u;p<s->np && nev<96u;++p) {
            QP *q=&s->p[p];
            double py,pr,pinj,stam;
            uint16_t wy,wr,wi;
            uint8_t typ=0u;
            if(!q->on || q->sent_off || q->inj>=4)continue;
            stam=1.0-0.005*(double)(m0-(int)q->enter_min);
            if(stam<0.60)stam=0.60;
            py=0.127*(dt/90.0)*qm_role_card(q->role)*(0.80+0.07*(double)qm_skill(q->pf,3))*m->ref_mult;
            pr=0.004*(dt/90.0)*qm_role_card(q->role)*(0.80+0.07*(double)qm_skill(q->pf,3))*m->ref_mult;
            pinj=(0.13/11.0)*(dt/90.0)*(q->role==0u?0.6:1.0)*(1.0+0.5*(1.0-stam));
            wy=GetRandomWord();wr=GetRandomWord();wi=GetRandomWord();
            if((double)wr/65536.0<pr)typ=EXP_QM_EV_RED;
            else if((double)wy/65536.0<py)typ=EXP_QM_EV_YELLOW;
            else if((double)wi/65536.0<pinj)typ=EXP_QM_EV_INJURY;
            if(typ) {
                QEv *e=&evs[nev++];
                e->side=(uint8_t)side;e->p=(uint8_t)p;e->type=typ;
                e->minute=(uint16_t)(m0+(int)((GetRandomWord()*(uint32_t)(m1-m0))>>16));
                if(e->minute<(uint16_t)m0)e->minute=(uint16_t)m0;
                if(e->minute>=(uint16_t)m1)e->minute=(uint16_t)(m1-1);
            }
        }
    }
    for(i=1u;i<nev;++i) {
        QEv x=evs[i];unsigned j=i;
        while(j>0u && evs[j-1u].minute>x.minute){evs[j]=evs[j-1u];--j;}
        evs[j]=x;
    }
    {
        int pos=m0;
        for(i=0u;i<nev;++i) {
            QEv *e=&evs[i];
            QS *s=&m->s[e->side];
            QP *q=&s->p[e->p];
            int em=e->minute;
            if(em>pos)qm_sample_segment(m,pos,em);
            pos=em;
            if(!q->on || q->sent_off)continue;
            if(e->type==EXP_QM_EV_YELLOW) {
                if(q->yellow) {
                    unsigned qi=(unsigned)(q-s->p);
                    q->yellow=1u;q->sent_off=1u;
                    qm_add_event(m,EXP_QM_EV_RED2,e->side,(uint8_t)em,q->idx,0xffffu,0u,q->pf,NULL);
                    (void)qm_immediate_sub(s,m,qi,em);
                    q->on=0u;
                } else {
                    q->yellow=1u;
                    qm_add_event(m,EXP_QM_EV_YELLOW,e->side,(uint8_t)em,q->idx,0xffffu,0u,q->pf,NULL);
                }
            } else if(e->type==EXP_QM_EV_RED) {
                unsigned qi=(unsigned)(q-s->p);
                q->sent_off=1u;
                qm_add_event(m,EXP_QM_EV_RED,e->side,(uint8_t)em,q->idx,0xffffu,0u,q->pf,NULL);
                (void)qm_immediate_sub(s,m,qi,em);
                q->on=0u;
            } else if(e->type==EXP_QM_EV_INJURY) {
                uint16_t r=GetRandomWord()&0xffffu;
                double x=(double)r/65536.0;
                uint8_t lvl=x<0.35?1:x<0.65?2:x<0.80?3:x<0.92?4:5;
                unsigned qi=(unsigned)(q-s->p);
                q->inj=lvl;
                qm_add_event(m,EXP_QM_EV_INJURY,e->side,(uint8_t)em,q->idx,0xffffu,lvl,q->pf,NULL);
                if(lvl>=4) {
                    (void)qm_immediate_sub(s,m,qi,em);
                    q->on=0u;
                }
            }
        }
        if(m1>pos)qm_sample_segment(m,pos,m1);
    }
    m->minute=m1;
    if(m1==45) {
        for(side=0u;side<2u;++side) {
            int diff=m->score[side]-m->score[1-side];
            qm_sub_window(&m->s[side],m,(uint8_t)side,45,diff);
        }
    } else if(m1==68) {
        for(side=0u;side<2u;++side) {
            int diff=m->score[side]-m->score[1-side];
            qm_sub_window(&m->s[side],m,(uint8_t)side,68,diff);
        }
    }
}
static int qm_shootout(QMatch *m,uint16_t *ph,uint16_t *pa)
{
    int sh[2][8],nh[2]={0,0},side,i,round;
    int score[2]={0,0};
    for(side=0;side<2;++side) {
        QS *s=&m->s[side];
        int best[8];
        for(i=0;i<8;++i)best[i]=-1;
        /* pick up to 5 best active outfield kickers by finishing+control */
        for(unsigned k=0;k<s->np && nh[side]<5;++k) {
            QP *q=&s->p[k];
            double val;
            int j,pos;
            if(!q->on||q->sent_off||q->inj>=4||q->role==0)continue;
            val=(double)qm_skill(q->pf,6)*2.0+(double)qm_skill(q->pf,4);
            for(pos=0;pos<nh[side];++pos)if(val>(double)qm_skill(s->p[best[pos]].pf,6)*2.0+(double)qm_skill(s->p[best[pos]].pf,4))break;
            if(pos<5) {
                for(j=nh[side];j>pos;--j)if(j<5)best[j]=best[j-1];
                best[pos]=(int)k;
                if(nh[side]<5)++nh[side];
            }
        }
        for(i=0;i<5;++i)sh[side][i]=nh[side]?best[i%nh[side]]:-1;
    }
    for(round=0;round<5;++round) {
        for(side=0;side<2;++side) {
            QP *q=sh[side][round]>=0?&m->s[side].p[sh[side][round]]:NULL;
            double p=0.75;
            if(q) p=0.55+0.25*((double)qm_skill(q->pf,6)/7.0)+0.10*((double)qm_skill(q->pf,4)/7.0);
            if((double)(GetRandomWord()&0xffffu)/65536.0<p)score[side]++;
        }
    }
    for(round=0;round<20 && score[0]==score[1];++round) {
        for(side=0;side<2 && score[0]==score[1];++side) {
            QP *q=sh[side][round%5]>=0?&m->s[side].p[sh[side][round%5]]:NULL;
            double p=0.75;
            if(q) p=0.55+0.25*((double)qm_skill(q->pf,6)/7.0)+0.10*((double)qm_skill(q->pf,4)/7.0);
            if((double)(GetRandomWord()&0xffffu)/65536.0<p)score[side]++;
        }
        if(score[0]!=score[1])break;
        /* after each pair, if one scored and other missed loop condition exits */
        if(round==19) { if(score[0]==score[1]) score[1]++; }
    }
    if(score[0]==score[1])score[0]++;
    *ph=(uint16_t)score[0];*pa=(uint16_t)score[1];
    return 1;
}
static void qm_finalize_status(QMatch *m)
{
    int side;
    unsigned i;
    for(side=0;side<2;++side) {
        QS *s=&m->s[side];
        for(i=0u;i<s->np;++i) {
            QP *q=&s->p[i];
            uint8_t ci=(uint8_t)q->pf->cardsInjuries;
            if(q->sent_off)ci=(uint8_t)((ci&~0x03u)|0x02u);
            else if(q->yellow)ci=(uint8_t)((ci&~0x03u)|0x01u);
            if(q->inj) {
                uint8_t b=q->inj==1?0x04u:q->inj==2?0x08u:q->inj==3?0x0Cu:0x10u;
                ci=(uint8_t)((ci&~0x1Cu)|b);
            }
            q->pf->cardsInjuries=(int8_t)ci;
        }
    }
}

static int s_50hz_active;
static double s_50hz_boost[2]={1.0,1.0};
static ExpandedQuickMatchRecord s_50hz_rec;
static void qm_50_copy(char dst[EXP_QM_NAME],const char *src)
{
    unsigned i=0u;
    if(!src){dst[0]=0;return;}
    while(i+1u<EXP_QM_NAME && src[i]) {
        char c=src[i++];
        dst[i-1]=(c>='a'&&c<='z')?(char)(c-32):c;
    }
    dst[i]=0;
}
static uint8_t qm_50_minute(void)
{
    extern uint8_t _gameTime[];
    unsigned m=(unsigned)_gameTime[1]*100u+(unsigned)_gameTime[2]*10u+(unsigned)_gameTime[3];
    if(m>200u)m=200u;
    return (uint8_t)m;
}
void ExpandedQuickCE_50HzBegin(uint64_t event_id,uint16_t comp,uint32_t home,uint32_t away,
                               int32_t day,const char *home_name,const char *away_name)
{
    memset(&s_50hz_rec,0,sizeof s_50hz_rec);
    s_50hz_rec.valid=1u;s_50hz_rec.event_id=event_id;
    s_50hz_rec.stable_comp=comp;s_50hz_rec.stable_home=home;s_50hz_rec.stable_away=away;
    s_50hz_rec.day_index=day;
    snprintf(s_50hz_rec.home_name,sizeof s_50hz_rec.home_name,"%.16s",home_name?home_name:"");
    snprintf(s_50hz_rec.away_name,sizeof s_50hz_rec.away_name,"%.16s",away_name?away_name:"");
    s_50hz_rec.mol_side=-1;
    s_50hz_boost[0]=s_50hz_boost[1]=1.0;
    s_50hz_active=1;
}
/* Runtime physical boost for the 50 Hz match, derived from the same
 * fixture/club hash, sampled boost range and MOL roll as the quick model.
 * PlayerFile attributes are never modified. */
double ExpandedQuickCE_50HzBoostFactor(unsigned side)
{
    if(!s_50hz_active || side>1u)return 1.0;
    return s_50hz_boost[side];
}
static void qm_50hz_set_boost(const ExpandedUniversalNativeMatch *c,
                              const ExpandedUniversalFixture *fixture)
{
    QMatch m;
    const ExpCeEdition *bed=ExpCe_Edition(fixture->key.edition);
    int8_t lo[2],hi[2];
    double pct=0.0,att[2],def[2];
    int side;
    s_50hz_boost[0]=s_50hz_boost[1]=1.0;
    if(!c || !fixture)return;
    memset(&m,0,(size_t)((uint8_t *)&m.rec-(uint8_t *)&m));
    qm_init_side(&m.s[0],c->home,(unsigned)(c->maximum_substitutes<0?0:c->maximum_substitutes));
    qm_init_side(&m.s[1],c->away,(unsigned)(c->maximum_substitutes<0?0:c->maximum_substitutes));
    if(!m.s[0].np || !m.s[1].np)return;
    qm_boost_range(bed,fixture,&fixture->home,&lo[0],&hi[0]);
    qm_boost_range(bed,fixture,&fixture->away,&lo[1],&hi[1]);
    s_50hz_boost[0]=qm_sample_boost(lo[0],hi[0],fixture->event_id,fixture->home.stable_club,&pct);
    s_50hz_boost[1]=qm_sample_boost(lo[1],hi[1],fixture->event_id,fixture->away.stable_club,&pct);
    for(side=0;side<2;++side)qm_strength(&m.s[side],0,&att[side],&def[side]);
    if(qm_hash32((uint64_t)fixture->event_id*97u+13u)%15u==0u) {
        unsigned sh=(unsigned)(qm_hash32((uint64_t)fixture->event_id*131u+7u)&0xffffu);
        int weak=(att[0]+def[0])<=(att[1]+def[1])?0:1;
        int mol=(double)sh/65535.0<0.60?weak:1-weak;
        s_50hz_boost[mol]*=1.25;
    }
    fprintf(stderr,"[universal-native] PHYSICAL_BOOST event=%llu home=%.3f away=%.3f\n",
        (unsigned long long)fixture->event_id,s_50hz_boost[0],s_50hz_boost[1]);
}
int ExpandedQuickCE_50HzActive(void){return s_50hz_active;}
const ExpandedQuickMatchRecord *ExpandedQuickCE_50HzCurrent(void)
{
    if(s_50hz_active && s_50hz_rec.valid)return &s_50hz_rec;
    return ExpandedQuickCE_Last();
}
void ExpandedQuickCE_50HzCancel(void){s_50hz_active=0;memset(&s_50hz_rec,0,sizeof s_50hz_rec);}
void ExpandedQuickCE_50HzCard(uint8_t side,uint16_t player_idx,uint8_t yellow,uint8_t red,const char *name)
{
    ExpQuickEvent *e;
    if(!s_50hz_active || s_50hz_rec.nevents>=EXP_QM_MAX_EVENTS)return;
    e=&s_50hz_rec.ev[s_50hz_rec.nevents++];
    memset(e,0,sizeof *e);
    e->type=(uint8_t)(red?(red>=2?EXP_QM_EV_RED:EXP_QM_EV_RED2):EXP_QM_EV_YELLOW);
    e->side=side;e->minute=qm_50_minute();e->player_idx=player_idx;e->sub_idx=0xffffu;
    qm_50_copy(e->name,name);
}
void ExpandedQuickCE_50HzInjury(uint8_t side,uint16_t player_idx,uint8_t level,const char *name)
{
    ExpQuickEvent *e;
    if(!s_50hz_active || s_50hz_rec.nevents>=EXP_QM_MAX_EVENTS)return;
    e=&s_50hz_rec.ev[s_50hz_rec.nevents++];
    memset(e,0,sizeof *e);
    e->type=EXP_QM_EV_INJURY;e->side=side;e->minute=qm_50_minute();
    e->player_idx=player_idx;e->sub_idx=0xffffu;e->level=level;
    qm_50_copy(e->name,name);
}
void ExpandedQuickCE_50HzSub(uint8_t side,uint16_t out_idx,uint16_t in_idx,
                             const char *out_name,const char *in_name)
{
    ExpQuickEvent *e;
    if(!s_50hz_active || s_50hz_rec.nevents>=EXP_QM_MAX_EVENTS)return;
    e=&s_50hz_rec.ev[s_50hz_rec.nevents++];
    memset(e,0,sizeof *e);
    e->type=EXP_QM_EV_SUB;e->side=side;e->minute=qm_50_minute();
    e->player_idx=out_idx;e->sub_idx=in_idx;
    qm_50_copy(e->name,out_name);qm_50_copy(e->sub_name,in_name);
}
void ExpandedQuickCE_50HzEnd(uint8_t score_home,uint8_t score_away,
                             uint8_t pen_home,uint8_t pen_away,uint8_t flags)
{
    extern TeamGame _topTeamInGame,_bottomTeamInGame;
    extern ScorerInfo _team1Scorers[],_team2Scorers[];
    unsigned side,k,g,eidx;
    if(!s_50hz_active){return;}
    s_50hz_rec.score_home=score_home;s_50hz_rec.score_away=score_away;
    s_50hz_rec.penalties_home=pen_home;s_50hz_rec.penalties_away=pen_away;
    s_50hz_rec.flags=flags;
    /* goals: reconstruct from the original 50 Hz scorer records with time */
    for(side=0u;side<2u;++side) {
        const ScorerInfo *list=side?_team2Scorers:_team1Scorers;
        const TeamGame *tg=side?&_bottomTeamInGame:&_topTeamInGame;
        const TeamGame *opp=side?&_topTeamInGame:&_bottomTeamInGame;
        for(k=0u;k<8u;++k) {
            const ScorerInfo *sc=&list[k];
            int own=sc->shirtNum>=100;
            int shirt=own?sc->shirtNum-100:sc->shirtNum;
            if(!sc->shirtNum || !sc->numGoals)continue;
            for(g=0u;g<(unsigned)sc->numGoals && g<10u;++g) {
                const GoalInfo *gi=&sc->goals[g];
                unsigned minute=(unsigned)((gi->time[1]-'0')*100+(gi->time[2]-'0')*10+(gi->time[3]-'0'));
                const TeamGame *ptg=own?opp:tg;
                const char *nm="";uint16_t pidx=0xffffu;
                for(eidx=0u;eidx<16u;++eidx) {
                    const PlayerInfo *pi=&ptg->players[eidx];
                    if(pi->shirtNumber==shirt) {
                        nm=(const char *)pi->fullName;
                        pidx=(uint8_t)pi->playerIndex;
                        if(pidx==0xffu)pidx=0xffffu;
                        break;
                    }
                }
                if(s_50hz_rec.nevents<EXP_QM_MAX_EVENTS) {
                    ExpQuickEvent *e=&s_50hz_rec.ev[s_50hz_rec.nevents++];
                    memset(e,0,sizeof *e);
                    e->type=EXP_QM_EV_GOAL;e->side=(uint8_t)side;
                    e->minute=(uint8_t)(minute>120?120:minute);
                    e->player_idx=pidx;e->sub_idx=0xffffu;
                    e->level=(uint8_t)(own?1u:0u);
                    qm_50_copy(e->name,nm);
                }
            }
        }
    }
    s_50hz_rec.valid=1u;
    ExpandedQuickCE_Store(&s_50hz_rec);
    s_50hz_active=0;
}

static int qm_simulate_new_quick(const ExpandedUniversalNativeMatch *ctx,
    const ExpandedUniversalFixture *fixture,ExpandedUniversalMatchWitness *witness)
{
    QMatch m;
    int32_t fid=(int32_t)(fixture->event_id&0x7fffffffu);
    double initial_att[2],initial_def[2];
    /* Do not zero the 96-event array per match: qm_add_event zeroes each
     * event it writes and readers only inspect < nevents. */
    memset(&m,0,(size_t)((uint8_t *)&m.rec-(uint8_t *)&m));
    memset(&m.rec,0,offsetof(ExpandedQuickMatchRecord,ev));
    m.fixture=*fixture;m.ctx=*ctx;
    m.stat_col=(ctx->match_postprocess>=0 && ctx->match_postprocess<4)?(int)ctx->match_postprocess:0;
    qm_pois_init();
    qm_init_side(&m.s[0],ctx->home,(unsigned)(ctx->maximum_substitutes<0?0:ctx->maximum_substitutes));
    qm_init_side(&m.s[1],ctx->away,(unsigned)(ctx->maximum_substitutes<0?0:ctx->maximum_substitutes));
    if(!m.s[0].np || !m.s[1].np)return 0;
    /* boosts: deterministic per edition/club, sampled inside range per match */
    {
        int8_t lo[2],hi[2];
        double pct=0.0;
        const ExpCeEdition *bed=ExpCe_Edition(fixture->key.edition);
        qm_boost_range(bed,fixture,&fixture->home,&lo[0],&hi[0]);
        qm_boost_range(bed,fixture,&fixture->away,&lo[1],&hi[1]);
        m.s[0].factor=qm_sample_boost(lo[0],hi[0],fixture->event_id,fixture->home.stable_club,&pct);
        m.boost_pct[0]=(int8_t)pct;
        m.rec.boost_lo[0]=lo[0];m.rec.boost_hi[0]=hi[0];m.rec.boost_active[0]=(uint8_t)(lo[0]||hi[0]);
        m.rec.boost_pct[0]=(uint8_t)(pct<0?(-(int)pct):(int)pct);
        if(pct<0)m.rec.boost_pct[0]=(uint8_t)(256-(int)(-pct));
        pct=0.0;
        m.s[1].factor=qm_sample_boost(lo[1],hi[1],fixture->event_id,fixture->away.stable_club,&pct);
        m.boost_pct[1]=(int8_t)pct;
        m.rec.boost_lo[1]=lo[1];m.rec.boost_hi[1]=hi[1];m.rec.boost_active[1]=(uint8_t)(lo[1]||hi[1]);
        m.rec.boost_pct[1]=(uint8_t)(pct<0?(-(int)pct):(int)pct);
        if(pct<0)m.rec.boost_pct[1]=(uint8_t)(256-(int)(-pct));
    }
    /* referee profile 1.0/1.5/2.0 (25/50/25) deterministic by fixture */
    {
        uint32_t rh=qm_hash32((uint64_t)fid*17u+5u)%100u;
        m.ref_profile=(uint8_t)(rh<25u?0u:rh<75u?1u:2u);
        m.ref_mult=m.ref_profile==0u?1.0:m.ref_profile==1u?1.5:2.0;
        m.rec.ref_profile=m.ref_profile;m.rec.ref_mult_x100=(uint16_t)(m.ref_mult*100.0+0.5);
    }
    /* initial strength/lambda debug + MOL weaker 60/40 */
    {
        double att[2],def[2],lam[2];int side;
        for(side=0;side<2;++side)qm_strength(&m.s[side],0,&att[side],&def[side]);
        for(side=0;side<2;++side) {
            lam[side]=1.05*(att[side]/(def[1-side]>0.0?def[1-side]:1.0))*(side==0?1.50:1.0);
            lam[side]=qm_clamp_lambda(lam[side]);
        }
        m.initial_att[0]=att[0];m.initial_att[1]=att[1];
        m.initial_def[0]=def[0];m.initial_def[1]=def[1];
        m.initial_lam[0]=lam[0];m.initial_lam[1]=lam[1];
        m.rec.att_home=(float)att[0];m.rec.att_away=(float)att[1];
        m.rec.def_home=(float)def[0];m.rec.def_away=(float)def[1];
        m.rec.lam_home=(float)(lam[0]*m.s[0].factor);
        m.rec.lam_away=(float)(lam[1]*m.s[1].factor);
        m.mol_side=-1;m.rec.mol_side=-1;
        if(qm_hash32((uint64_t)fid*97u+13u)%15u==0u) {
            unsigned sh=(unsigned)(qm_hash32((uint64_t)fid*131u+7u)&0xffffu);
            int weak=(att[0]+def[0])<=(att[1]+def[1])?0:1;
            int mol=(double)sh/65535.0<0.60?weak:1-weak;
            m.s[mol].factor*=1.25;
            m.mol_side=(int8_t)mol;m.rec.mol_side=(int8_t)mol;
            m.rec.lam_home=(float)(lam[0]*m.s[0].factor);
            m.rec.lam_away=(float)(lam[1]*m.s[1].factor);
        }
    }
    MatchSim_QuickResetGoals();
    {
        uint64_t t0=ExpPerf_NowUs();
        qm_play_interval(&m,0,23);
        qm_play_interval(&m,23,45);
        qm_play_interval(&m,45,68);
        qm_play_interval(&m,68,90);
        m.rec.flags=0u;m.rec.penalties_home=0u;m.rec.penalties_away=0u;
        /* 22/12/2026 (user): two teams without any strength data (att = def = 0 on both sides, rosters not populated)
         * cannot be told apart: for now the FIRST team (lower stable club key) always wins, by at least one goal, so that tie-break
         * groups and tables never loop on repeated 0-0. Replaced when real rosters exist. */
        if(m.initial_att[0]==0.0 && m.initial_def[0]==0.0 && m.initial_att[1]==0.0 && m.initial_def[1]==0.0) {
            /* the "first" team is the one with the lower stable club key (a total order, so a round robin of
             * such teams is never cyclic: three teams beating one another in a circle would tie again and again) */
            const uint8_t win=fixture->home.stable_club<=fixture->away.stable_club?0u:1u;
            while(m.score[win]<=m.score[1-win])qm_apply_goal(&m,win,89);
        }
        if(ctx->decides_tie) {
            uint32_t ah=(uint32_t)m.score[0]+ctx->first_leg_home;
            uint32_t aa=(uint32_t)m.score[1]+ctx->first_leg_away;
            int level=ah==aa;
            if(level && ctx->second_leg && ctx->away_goals &&
               ctx->first_leg_home!=m.score[1])level=0;
            if(level && ctx->extra_time) {
                qm_play_interval(&m,90,105);
                qm_play_interval(&m,105,120);
                m.rec.flags|=0x01u;
                ah=(uint32_t)m.score[0]+ctx->first_leg_home;
                aa=(uint32_t)m.score[1]+ctx->first_leg_away;
                level=ah==aa;
                if(level && ctx->second_leg && ctx->away_goals &&
                   ctx->first_leg_home!=m.score[1])level=0;
            }
            if(level && ctx->penalties) {
                uint16_t ph=0u,pa=0u;
                qm_shootout(&m,&ph,&pa);
                m.rec.penalties_home=(uint8_t)ph;
                m.rec.penalties_away=(uint8_t)pa;
                m.rec.flags|=0x02u;
            }
        }
        qm_finalize_status(&m);
        m.rec.sim_us=(uint32_t)(ExpPerf_NowUs()-t0);
    }
    m.rec.valid=1u;m.rec.event_id=fixture->event_id;
    m.rec.stable_comp=(uint16_t)fixture->key.edition.competition.stable_competition;
    m.rec.stable_home=(uint32_t)fixture->home.stable_club;
    m.rec.stable_away=(uint32_t)fixture->away.stable_club;
    m.rec.day_index=fixture->day_index;
    snprintf(m.rec.home_name,sizeof m.rec.home_name,"%.16s",(const char*)ctx->home->team.teamName);
    snprintf(m.rec.away_name,sizeof m.rec.away_name,"%.16s",(const char*)ctx->away->team.teamName);
    m.rec.score_home=(uint8_t)(m.score[0]>255?255:m.score[0]);
    m.rec.score_away=(uint8_t)(m.score[1]>255?255:m.score[1]);
    m.rec.flags=m.rec.flags;
    ExpandedQuickCE_Store(&m.rec);
    { static int qenv=-1;
      if(qenv<0) qenv=(getenv("SWOS_QUICK_NEW_DEBUG")||getenv("SWOS_QUICK_NEW_LOG"))?1:0;
      if(ctx->home==&_careerTeam || ctx->away==&_careerTeam || qenv) {
        fprintf(stderr,"[quick-new] event=%llu comp=%u ctype=%u start=%d stage=%u tie=%u leg=%u "
            "day=%d hid=%u aid=%u %s %u-%u %s att=%.1f/%.1f def=%.1f/%.1f "
            "lam=%.2f/%.2f eff=%.2f/%.2f boost=%d/%d rng=%d/%d..%d/%d mol=%d ref=%u rm=%.2f "
            "ev=%u sim_us=%u pen=%u/%u flags=%u | %s | %s\n",
            (unsigned long long)fixture->event_id,
            (unsigned)fixture->key.edition.competition.stable_competition,
            (unsigned)fixture->competition_type,(int)fixture->key.edition.start_day,
            (unsigned)fixture->key.stage,(unsigned)fixture->key.tie,
            (unsigned)fixture->key.leg,(int)fixture->day_index,
            (unsigned)fixture->home.stable_club,(unsigned)fixture->away.stable_club,
            (const char*)ctx->home->team.teamName,(unsigned)m.score[0],
            (unsigned)m.score[1],(const char*)ctx->away->team.teamName,
            m.initial_att[0],m.initial_att[1],m.initial_def[0],m.initial_def[1],
            m.initial_lam[0],m.initial_lam[1],
            (double)m.rec.lam_home,(double)m.rec.lam_away,
            (int)m.boost_pct[0],(int)m.boost_pct[1],
            (int)m.rec.boost_lo[0],(int)m.rec.boost_hi[0],
            (int)m.rec.boost_lo[1],(int)m.rec.boost_hi[1],(int)m.mol_side,
            (unsigned)m.ref_profile,(double)m.ref_mult,
            (unsigned)m.rec.nevents,(unsigned)m.rec.sim_us,
            (unsigned)m.rec.penalties_home,(unsigned)m.rec.penalties_away,
            (unsigned)m.rec.flags,
            (const char*)ctx->home->team.teamName,(const char*)ctx->away->team.teamName);
        if(qenv) {
            unsigned yv=0,rd=0,r2=0,iv=0,ei;
            for(ei=0;ei<m.rec.nevents;++ei) {
                const ExpQuickEvent *e=&m.rec.ev[ei];
                if(e->type==EXP_QM_EV_YELLOW)++yv;
                else if(e->type==EXP_QM_EV_RED)++rd;
                else if(e->type==EXP_QM_EV_RED2)++r2;
                else if(e->type==EXP_QM_EV_INJURY)++iv;
            }
            fprintf(stderr,"[quick-cards] event=%llu y=%u rd=%u r2=%u inj=%u\n",
                (unsigned long long)fixture->event_id,yv,rd,r2,iv);
        }
      }
    }
    witness->score=(ExpandedFixtureScore){(uint16_t)m.score[0],(uint16_t)m.score[1],
        m.rec.penalties_home,m.rec.penalties_away,m.rec.flags};
    return 1;
}

static int exp_universal_native_quick_result(
    const ExpandedUniversalNativeMatch *c,
    const ExpandedUniversalFixture *fixture,
    ExpandedUniversalMatchWitness *witness)
{
    /* Original CalculateViewResult holds ctx in a module-static pointer.
     * Give it a suitably aligned, persistent context backed by the FULL
     * DIYCompetitionEx size; a temporary packed local could leave a
     * dangling pointer or too-short standings tail for OG price logic. */
    static union {
        DIYCompetition base;
        unsigned char bytes[sizeof(DIYCompetitionEx)];
    } scoring;
    ExpandedWorldDate day={0};
    uint16_t home=0u,away=0u;
    const uint8_t previous_phase=_viewRandomPhase;
    const uint16_t previous_in_edit=_inEditTactics;
    s_quick_flags=0u;s_quick_pen_home=0u;s_quick_pen_away=0u;
    const Uint64 started=Platform_NowMs();
    /* The original scorer indexes candidate player tables by
     * (maximum_substitutes-1). A zero here underflows before the table.
     * Universal league config currently uses exactly 0/5. */
    if(!ExpandedWorld_IndexToDate(fixture->day_index,&day) ||
       _quitToDos || c->maximum_substitutes<0 ||
       c->maximum_substitutes>15 ||
       c->minimum_substitutes<0 ||
       c->minimum_substitutes>c->maximum_substitutes)
        return 0;
    /* The manager's original VIEW RESULT scorer reads the shared XI.
     * Do not index an unverified player slot in the 32-man career roster. */
    if(c->home==&_careerTeam || c->away==&_careerTeam) {
        unsigned i;
        for(i=0;i<11u;++i)
            if(_currentMatchPlayers[i]>=32u)return 0;
    }
    _exitGameFlag=0u;
    _gameCanceled=0u;
    if(World_Current()!=WORLD_2627) {
        memset(&scoring,0,sizeof scoring);
        scoring.base.competitionType=0;
        scoring.base.numTeams=2;
        scoring.base.substitutesCount=c->match_parameters;
        scoring.base.viewRandomPhase=day.month;
        _viewRandomPhase=day.month;
    }
    /* v322 QUICK with a bench above the OG 5 (RG-MATCH-BENCH-EXT): the candidate table has rows
     * for 6..15 seats (ascending/descending/rotated orders of lineup slots 11..), seats >= 16 are the
     * club's extra players (match_sim.c quickSlotFile/quickRec). The pick-count table is indexed by
     * the ALLOWED substitutions (rows 0..5 only), so that one is capped at 5. */
    {   /* v00.13.355 (user 28/11/2026): the OG DIY QUICK path decays injuries
         * and suspensions (InitInGameTeams_WithMatchParam) BEFORE scoring;
         * the universal path skipped it, so the manager's injuries never
         * healed in VIEW RESULT. Same original decay, and both sides (CPU
         * included) go through the same status routines. */
        extern uint8_t g_expQuickStatusComputer;
        extern void InitInGameTeams_PlayerControlled(TeamFileEx *,TeamFileEx *,uint16_t);
        g_expQuickStatusComputer=1u;
        InitInGameTeams_PlayerControlled(c->home,c->away,(uint16_t)c->match_parameters);
    }
    /* CE resident rosters can arrive CLEAN with an empty derived cache.
     * Fixture-specific availability may also have changed since last match.
     * Recompute both sides through the original OG scorer; skills and RNG
     * are not modified by this invalidation (RG-QUICK-STATUS-SYMMETRY). */
    c->home->team.playerValuesDirty=TEAM_VALUES_DIRTY;
    c->away->team.playerValuesDirty=TEAM_VALUES_DIRTY;
    const uint8_t own_h=(uint8_t)c->home->team.writesZeroHere,own_a=(uint8_t)c->away->team.writesZeroHere;
    if(World_Current()==WORLD_2627) {
        const uint64_t perf_q=ExpPerf_Begin();
        int qok=qm_simulate_new_quick(c,fixture,witness);
        ExpPerf_Add(EXP_MPF_QUICK_CALC,perf_q);
        { extern uint8_t g_expQuickStatusComputer; g_expQuickStatusComputer=0u; }
        if(!qok) {
            _viewRandomPhase=previous_phase;_inEditTactics=previous_in_edit;
            return 0;
        }
        home=witness->score.home;away=witness->score.away;
        s_quick_flags=witness->score.flags;
        s_quick_pen_home=witness->score.penalties_home;
        s_quick_pen_away=witness->score.penalties_away;
    } else {
    {   const uint64_t perf_q=ExpPerf_Begin();   /* v00.13.376 inner OG scorer only */
    CalculateViewResult(&scoring.base,(uint16_t)c->og_mode_flag,
        (uint16_t)(c->minimum_substitutes>5?5:c->minimum_substitutes),
        (uint16_t)c->maximum_substitutes,
        (uint16_t)(c->match_postprocess>=0 && c->match_postprocess<4?c->match_postprocess:0),
        c->home,c->away,&home,&away);
        ExpPerf_Add(EXP_MPF_QUICK_CALC,perf_q);
    }
    {   extern uint8_t g_expQuickStatusComputer; g_expQuickStatusComputer=0u; }
    {
        /* Fase 2: deciding match of a knockout tie, OG quick resolvers in
         * the ORIGINAL order of ProcessDIYKnockoutMatchResultAndCareerUpdates:
         * aggregate -> away goals (only if the rules enable it) -> extra
         * time (ExtraTimeSecondPhaseScoring) -> penalties
         * (PenaltyShootoutScorerPair). Same module state as the scorer. */
        if(c->decides_tie && home<=31u && away<=31u) {
            uint32_t ah=(uint32_t)home+c->first_leg_home,
                     aa=(uint32_t)away+c->first_leg_away;
            int level=ah==aa;
            if(level && c->second_leg && c->away_goals &&
               c->first_leg_home!=away)level=0; /* decided on away goals */
            if(level && c->extra_time) {
                uint16_t et1=0u,et2=0u;
                ExtraTimeSecondPhaseScoring(&et1,&et2);
                home=(uint16_t)(home+et1);away=(uint16_t)(away+et2);
                s_quick_flags|=0x01u; /* EXP_CE_SCORE_EXTRA_TIME */
                ah=(uint32_t)home+c->first_leg_home;
                aa=(uint32_t)away+c->first_leg_away;
                level=ah==aa;
            }
            if(level && c->penalties) {
                int16_t p1=0;uint16_t p2=0u;
                PenaltyShootoutScorerPair(&p1,&p2);
                if(p1<0 || (uint16_t)p1==p2) {
                    fprintf(stderr,"[universal-native] OG_QUICK_PENALTIES_LEVEL "
                        "event=%llu %d:%u no-result\n",
                        (unsigned long long)fixture->event_id,(int)p1,(unsigned)p2);
                    _viewRandomPhase=previous_phase;_inEditTactics=previous_in_edit;
                    return 0;
                }
                s_quick_pen_home=(uint16_t)p1;s_quick_pen_away=p2;
                s_quick_flags|=0x02u; /* EXP_CE_SCORE_PENALTIES */
            }
        }
    }
    }
    _viewRandomPhase=previous_phase;
    _inEditTactics=previous_in_edit;
    if(_quitToDos || home>31u || away>31u) {
        fprintf(stderr,"[universal-native] OG_QUICK_REJECTED "
            "event=%llu score=%u:%u quit=%u CAR_CLAIMED_NO_REPLAY=1\n",
            (unsigned long long)fixture->event_id,(unsigned)home,
            (unsigned)away,(unsigned)_quitToDos);
        return 0;
    }
    witness->key=fixture->key;
    witness->home=fixture->home;
    witness->away=fixture->away;
    witness->day_index=fixture->day_index;
    witness->score=(ExpandedFixtureScore){home,away,s_quick_pen_home,
                                          s_quick_pen_away,s_quick_flags};
    s_pid_own_goals=(uint8_t)(c->home->team.writesZeroHere-own_h)+
                    (uint8_t)(c->away->team.writesZeroHere-own_a);
    {   /* v00.13.355 cards of the ORIGINAL QUICK status pass, same routine for
         * both sides (no CPU advantage); unknown when a side was skipped */
        uint16_t dh=0u,da=0u;
        witness->disc_known=0u;
        if(MatchSim_QuickDiscipline(&dh,&da)) {
            witness->disc_home=dh;witness->disc_away=da;witness->disc_known=1u;
            MatchSim_QuickReds(&witness->red_home,&witness->red_away);
        }
    }
    exp_native_debug_result(c,&witness->score);
    s_pd_path=1u;
    witness->valid=1u;
    {
        static int diagnostic=-1;
        const Uint64 elapsed=Platform_NowMs()-started;
        if(diagnostic<0)diagnostic=getenv("SWOS_DIAGNOSTIC_SESSION")!=NULL &&
                                  !getenv("SWOS_DIAGNOSTIC_QUIET_MATCH");   /* v00.13.376 */
        if(diagnostic || c->home==&_careerTeam || c->away==&_careerTeam ||
           elapsed>=100u)
            fprintf(stderr,"[universal-native] OG_QUICK_RESULT "
                "event=%llu score=%u:%u elapsed_ms=%llu "
                "original=CalculateViewResult game-loop=NO CAR_ONE_WITNESS=1\n",
                (unsigned long long)fixture->event_id,(unsigned)home,
                (unsigned)away,(unsigned long long)elapsed);
    }
    return 1;
}
/* Only OG-authored goals; unknown identity is a coverage gap, not an
 * invented player or a second score writer. Preserve national/PD linkage. */
static void pid_witness_slot(ExpandedUniversalMatchWitness *w,TeamFileEx *t,
                             unsigned side,unsigned idx,unsigned goals,
                             uint32_t recorded[2],int *known)
{
    uint32_t pid=0u;
    if(idx<32u)pid=pid_of_slot(t,idx);
    if(!pid && goals && idx<32u && t && !pid_is_national(t)) {
        const PlayerFile *p=pd_player(t,(uint16_t)idx);
        if(p)pid=ExpPid_ForClubScorer(pid_team_no(t),(uint8_t)idx,
                                      (const char *)p->playerName,p->nationality);
    }
    if(!pid || goals>UINT8_MAX || w->nps>=EXP_WITNESS_MAX_PSTATS) {
        if(goals)*known=0;
        return;
    }
    w->ps_pid[w->nps]=pid;w->ps_side[w->nps]=(uint8_t)side;
    w->ps_app[w->nps]=1u;w->ps_goals[w->nps]=(uint8_t)goals;
    ++w->nps;recorded[side]+=goals;
}
static int exp_native_run_inner(
    void *user,const ExpandedUniversalFixture *fixture,
    ExpandedUniversalMatchWitness *witness);
/* v00.13.359: same OG run; then the per-player cards of the match go into the
 * witness and the temporary suspension marks are restored */
int ExpandedUniversal_NativeRunOriginal(
    void *user,const ExpandedUniversalFixture *fixture,
    ExpandedUniversalMatchWitness *witness)
{
    int r;
    uint64_t perf_t0=ExpPerf_Begin();
    s_pd_path=0u;s_pid_own_goals=0u;s_pid_debug=0;
    r=exp_native_run_inner(user,fixture,witness);
    ExpPerf_Add(EXP_MPF_OG,perf_t0);
    perf_t0=ExpPerf_Begin();
    if(r && witness && witness->valid) {
        witness->youth_home=s_pd_path?s_youth_state[0]:0u;
        witness->youth_away=s_pd_path?s_youth_state[1]:0u;
        if(s_pd_path==1u)pd_witness_quick(witness);
        else if(s_pd_path==2u)pd_witness_50hz(witness);
        if(s_pd_path && s_pid_home && s_pid_away) {   /* v00.13.360 shared identity */
            unsigned i,side;
            for(i=0;i<witness->npcards;++i) {    /* cards keyed by person when known */
                const uint32_t pid=pid_of_slot(witness->pc_side[i]?s_pid_away:s_pid_home,witness->pc_player[i]);
                if(pid)witness->pc_player[i]=0x80000000u|pid;
            }
            uint32_t recorded[2]={0u,0u};
            int known=ExpPid_Ready() && !s_pid_debug;
            witness->nps=0u;
            if(s_pd_path==2u) {
                extern TeamGame _topTeamInGame,_bottomTeamInGame;
                s_pid_own_goals=(unsigned)(uint8_t)_topTeamInGame.numOwnGoals+
                                (unsigned)(uint8_t)_bottomTeamInGame.numOwnGoals;
                for(side=0;side<2u;++side) {
                    TeamGame *tg=side?&_bottomTeamInGame:&_topTeamInGame;
                    const unsigned n=ExpBench_RecordCount(tg);
                    for(i=0;i<n;++i) {
                        const PlayerInfo *pi=ExpBench_RecordAt(tg,i);
                        if(!pi){known=0;continue;}
                        if(pi->goalsScored<0){known=0;continue;}
                        if(i>=11u && !pi->halfPlayed && !pi->goalsScored)continue;
                        pid_witness_slot(witness,side?s_pid_away:s_pid_home,side,
                                         (uint8_t)pi->playerIndex,(unsigned)pi->goalsScored,
                                         recorded,&known);
                    }
                }
            } else {
                for(side=0;side<2u;++side) {
                    TeamFileEx *t=side?s_pid_away:s_pid_home;
                    const uint8_t *nums=MatchSim_MatchdayOrder(t);
                    uint32_t played=0u;
                    if(!nums)nums=t==&_careerTeam?_currentMatchPlayers:t->team.playerNumbers;
                    for(i=0;i<11u;++i)if(nums[i]<32u)played|=UINT32_C(1)<<nums[i];
                    for(i=0;i<32u;++i) {
                        const unsigned goals=MatchSim_QuickGoalCount(side,i);
                        if(!goals && !(played&(UINT32_C(1)<<i)))continue;
                        /* OG's own per-slot counters include scoring substitutes
                         * and extra time without the former 32-goal event cap. */
                        pid_witness_slot(witness,t,side,i,goals,recorded,&known);
                    }
                }
            }
            witness->ps_complete=(uint8_t)(known &&
                recorded[0]<=witness->score.home && recorded[1]<=witness->score.away &&
                recorded[0]+recorded[1]+s_pid_own_goals==
                    (uint32_t)witness->score.home+witness->score.away);
        }
        if(s_pid_home && s_pid_away && witness->valid) {
            cond_update_team(s_pid_home,0,fixture->event_id,fixture->day_index,(int)witness->score.home,(int)witness->score.away);
            cond_update_team(s_pid_away,1,fixture->event_id,fixture->day_index,(int)witness->score.away,(int)witness->score.home);
            cpuTrainingFinish(fixture,witness,s_pd_path);
            pid_sync(s_pid_home,s_pid_away,1);
        }
    }
    MatchSim_EndMatchday();
    pd_restore();
    s_pid_home=s_pid_away=NULL;
    ExpPerf_Add(EXP_MPF_WITNESS,perf_t0);
    return r;
}
static int exp_native_run_inner(
    void *user,const ExpandedUniversalFixture *fixture,
    ExpandedUniversalMatchWitness *witness)
{
    ExpandedUniversalNativeMatch *const c=(ExpandedUniversalNativeMatch *)user;
    uint16_t oldCareer;
    uint16_t homeControls,awayControls;
    Uint64 og_started_ms;
    int bad;
    if(witness)memset(witness,0,sizeof *witness);
    if(!witness || !c || !c->lineup_ready ||
       !exp_universal_native_match_valid(c,fixture))return 0;
    /* A prepared session is one-shot, even on cancel / match fault. */
    c->lineup_ready=0u;
    oldCareer=_isCareer;
    homeControls=c->home->team.teamControls;
    awayControls=c->away->team.teamControls;
    {   /* Verified historical results only. Every future match uses OG,
         * including clubs with partial or all-TEST rosters. */
        ExpandedFixtureScore historical;
        /* v00.13.360 approved historical edition (World Cup 2026): the
         * verified result is revealed on its date, OG is not asked */
        if(ExpCe_HistoricalResult(fixture,&historical)) {
            witness->key=fixture->key;witness->home=fixture->home;
            witness->away=fixture->away;witness->day_index=fixture->day_index;
            witness->score=historical;witness->valid=1u;
            fprintf(stderr,"[universal-native] HISTORICAL_RESULT event=%llu score=%u:%u "
                "pen=%u:%u pre_start=%u og-played=NO\n",(unsigned long long)fixture->event_id,
                (unsigned)historical.home,(unsigned)historical.away,(unsigned)historical.penalties_home,
                (unsigned)historical.penalties_away,(unsigned)((historical.flags&EXP_CE_SCORE_HISTORICAL_PRE)!=0u));
            return 1;
        }
    }
    {   const int reuse=!c->interactive && s_md_prepared_event && s_md_prepared_event==fixture->event_id &&
                        MatchSim_MatchdayOrder(c->home) && MatchSim_MatchdayOrder(c->away);
        s_md_prepared_event=0u;
        if(!reuse && !begin_matchday(fixture,c->home,c->away,(unsigned)c->maximum_substitutes,(int16_t)c->match_parameters))return 0;
    }
    s_youth_state[0]=youth_start_state(c->home);
    s_youth_state[1]=youth_start_state(c->away);
    if(!(World_Current()==WORLD_2627 && !c->interactive))
        MatchSim_SetMatchdayEconomic(c->economic_home,c->economic_away);
    if(!c->interactive) {
        int quick_ok;
        /* CPU and manager VIEW RESULT use the ORIGINAL OG quick scorer.
         * Never open a field or invoke the old DIY competition writer. */
        if(c->home!=&_careerTeam)
            c->home->team.teamControls=TEAM_COMPUTER;
        if(c->away!=&_careerTeam)
            c->away->team.teamControls=TEAM_COMPUTER;
        _isCareer=(uint16_t)(c->home==&_careerTeam || c->away==&_careerTeam);
        quick_ok=exp_universal_native_quick_result(c,fixture,witness);
        c->home->team.teamControls=homeControls;
        c->away->team.teamControls=awayControls;
        _isCareer=oldCareer;
        return quick_ok;
    }
    /* Keep the CPU side computer-controlled THROUGH the original 50 Hz
     * GameLoop.  NativePrepare restored roster metadata after the menu;
     * here we restore it after the actual match (including abort). */
    if(c->home!=&_careerTeam)
        c->home->team.teamControls=TEAM_COMPUTER;
    if(c->away!=&_careerTeam)
        c->away->team.teamControls=TEAM_COMPUTER;
    _isCareer=(uint16_t)(c->home==&_careerTeam || c->away==&_careerTeam);
    if(c->competition_name && c->competition_name[0]) {
        uint8_t name[31];
        size_t n=0;
        while(n<sizeof name-1u && c->competition_name[n]) {
            name[n]=(uint8_t)c->competition_name[n];++n;
        }
        name[n]=0;
        StringCopy(name,_gameName);
    }
    _gameRound=0u;
    _gamePitchTypeOrSeason=c->pitch_type_or_season;
    _gameSeason=c->season;
    _gamePitchType=c->pitch_type;
    _team1GoalsFirstLeg=0u;_team2GoalsFirstLeg=0u;
    _extraTimeState=0;_penaltiesState=0;
    _secondLeg=0u;_playing2ndGame=0u;_isGameFriendly=0u;
    _exitGameFlag=0u;_gameCanceled=0u;
    /* Fase 2: knockout rules through the ORIGINAL OG globals, exactly as
     * PlayDIYCupFixtureAndCacheResult sets them (second leg + first-leg
     * goals, extra time / penalties only on the deciding match, away goals
     * only when the competition has that rule: _playing2ndGame==1). */
    if(c->decides_tie) {
        if(c->extra_time)_extraTimeState=1;
        if(c->penalties)_penaltiesState=1;
        if(c->second_leg) {
            _secondLeg=1u;
            _team1GoalsFirstLeg=c->first_leg_home;
            _team2GoalsFirstLeg=c->first_leg_away;
            _playing2ndGame=c->away_goals?1u:0u;
        }
    }
    youth_capture(c->home,c->away);
    memset(&s_subw,0,sizeof s_subw);
    s_subw.active=1u;
    s_subw.windows=c->sub_windows;s_subw.halftime_free=c->halftime_free;
    s_subw.et_extra_subs=c->et_extra_subs;s_subw.et_extra_windows=c->et_extra_windows;
    /* A new original match needs a NEW completion witness. Cached score
     * values left by a prior match are NOT proof of this game's completion. */
    SDL_AtomicSet(&s_universal_match_completed,0);
    SDL_AtomicSet(&s_universal_match_active,1);
    /* True OpenSWOS 50Hz/AI input and post-match player effects.
     * No old DIY competition progression callback is called. */
    fprintf(stderr,"[universal-native] OG_50HZ_BEGIN event=%llu manager_controls=%u\n",
        (unsigned long long)fixture->event_id,
        (unsigned)(c->home==&_careerTeam?c->home->team.teamControls:
                   c->away==&_careerTeam?c->away->team.teamControls:0u));
    {
        ExpandedClubKey hk={0},ak={0};
        uint16_t comp=(uint16_t)fixture->key.edition.competition.stable_competition;
        ExpandedUniversal_NativeTeamKey(c->home,&hk);
        ExpandedUniversal_NativeTeamKey(c->away,&ak);
        ExpandedQuickCE_50HzBegin(fixture->event_id,comp,hk.stable_club,ak.stable_club,
            fixture->day_index,(const char*)c->home->team.teamName,(const char*)c->away->team.teamName);
        qm_50hz_set_boost(c,fixture);
    }
    og_started_ms=Platform_NowMs();
    InitializeInGameTeamsAndStartGame(0,c->minimum_substitutes,
        c->maximum_substitutes,c->match_parameters,c->match_postprocess,
        (TeamFile *)c->home,(TeamFile *)c->away);
    SDL_AtomicSet(&s_universal_match_active,0);
    s_subw.active=0u;
    /* Restore the caller's original controls even after an OG failure;
     * every claimed match still remains non-replayable on uncertain score. */
    c->home->team.teamControls=homeControls;
    c->away->team.teamControls=awayControls;
    _isCareer=oldCareer;
    bad=!SDL_AtomicGet(&s_universal_match_completed) || _quitToDos ||
        _gameCanceled || _exitGameFlag ||
        /* extra time / penalties are legal ONLY on a deciding KO match */
        (!c->decides_tie && (_extraTimeState<0 || _penaltiesState<0)) ||
        (_extraTimeState>=0 &&
         (_statsTeam1Goals!=_statsTeam1GoalsCopy ||
          _statsTeam2Goals!=_statsTeam2GoalsCopy)) ||
        (_penaltiesState<0 && _team1PenaltyGoals==_team2PenaltyGoals);
    fprintf(stderr,"[universal-perf] OG_NATIVE_TIMING "
        "event=%llu cpu=%u og_elapsed_ms=%llu natural_end=%u valid=%u\n",
        (unsigned long long)fixture->event_id,(unsigned)!c->interactive,
        (unsigned long long)(Platform_NowMs()-og_started_ms),
        (unsigned)SDL_AtomicGet(&s_universal_match_completed),
        (unsigned)!bad);
    /* Manual ESC abort (not a window close/crash): a clean "not played". */
    c->abandoned=(uint8_t)(bad && c->interactive && _gameCanceled &&
                           !_quitToDos);
    if(bad) {
        fprintf(stderr,"[universal-native] OG_RESULT_REJECTED "
            "cpu=%u completed=%u quit=%u canceled=%u exit=%u "
            "extra=%d penalty=%d live=%u:%u cached=%u:%u "
            "CAR_CLAIMED_NO_REPLAY=1\n",
            (unsigned)!c->interactive,
            (unsigned)SDL_AtomicGet(&s_universal_match_completed),
            (unsigned)_quitToDos,(unsigned)_gameCanceled,
            (unsigned)_exitGameFlag,(int)_extraTimeState,
            (int)_penaltiesState,(unsigned)_statsTeam1Goals,
            (unsigned)_statsTeam2Goals,(unsigned)_statsTeam1GoalsCopy,
            (unsigned)_statsTeam2GoalsCopy);
        ExpandedQuickCE_50HzCancel();
        if(c->abandoned) {
            fprintf(stderr,"[universal-native] MATCH_ABANDONED event=%llu "
                "OG=BACK_TO_PRE_MATCH_STATE replay-allowed=1\n",
                (unsigned long long)fixture->event_id);
            _gameCanceled=0u; /* do not leak the abort into the menu */
        }
        return 0;
    }
    witness->key=fixture->key;
    witness->home=fixture->home;
    witness->away=fixture->away;
    witness->day_index=fixture->day_index;
    /* total goals incl. extra time; shoot-out separately (OG fields) */
    witness->score=(ExpandedFixtureScore){
        _extraTimeState<0?_statsTeam1Goals:_statsTeam1GoalsCopy,
        _extraTimeState<0?_statsTeam2Goals:_statsTeam2GoalsCopy,
        _penaltiesState<0?_team1PenaltyGoals:0u,
        _penaltiesState<0?_team2PenaltyGoals:0u,
        (uint8_t)((_extraTimeState<0?0x01u:0u)|(_penaltiesState<0?0x02u:0u))};
    ExpandedQuickCE_50HzEnd((uint8_t)(witness->score.home>255u?255u:witness->score.home),
        (uint8_t)(witness->score.away>255u?255u:witness->score.away),
        (uint8_t)(witness->score.penalties_home>255u?255u:witness->score.penalties_home),
        (uint8_t)(witness->score.penalties_away>255u?255u:witness->score.penalties_away),
        witness->score.flags);
    {   /* v00.13.355 discipline of a real match: bookings + 3 x sendings-off
         * (OG removes the first yellow of a second-yellow dismissal) */
        extern TeamStatisticsData _team1StatsData,_team2StatsData;
        const int h=_team1StatsData.bookings+3*_team1StatsData.sendingsOff;
        const int a=_team2StatsData.bookings+3*_team2StatsData.sendingsOff;
        if(h>=0 && a>=0){witness->disc_home=(uint16_t)h;witness->disc_away=(uint16_t)a;witness->disc_known=1u;
            witness->red_home=(uint16_t)_team1StatsData.sendingsOff;
            witness->red_away=(uint16_t)_team2StatsData.sendingsOff;}
    }
    exp_native_debug_result(c,&witness->score);
    s_pd_path=2u;
    witness->valid=1u;
    return 1;
}
#endif
