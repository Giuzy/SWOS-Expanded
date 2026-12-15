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
#include "expanded_world_live.h" /* fixture date -> OG view-random phase */
#include "platform_sdl.h" /* real monotonic OG 50 Hz match duration */
#include "play_match_menu.h" /* GAME_TYPE_CAREER from existing OG header */
#include "world.h"
#include "bench_subs.h" /* v00.13.359 PlayerInfo records of a played match */
#include <stdint.h>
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
    fprintf(stderr,"[matchday] BIRTH_YEARS players=%u\n",s_nbirths);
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
    for(unsigned i=0;i<s_nbirths;++i)if(s_births[i].key==key)
        return s_births[i].year>s_squad_season?0u:s_births[i].year>=s_youth_rule.youth_birth_from?1u:2u;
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
    for(unsigned i=0;i<s_nbirths;++i)if(s_births[i].key==key) {
        const unsigned age=s_squad_season>s_births[i].year?(unsigned)(s_squad_season-s_births[i].year):0u;
        if(s_squad_limits.strict_limits && s_births[i].year>s_squad_season)return flags|EXP_MD_AGE_UNKNOWN;
        if(s_squad_limits.strict_limits?ExpMd_YouthEligible(&s_squad_limits,s_births[i].year,s_squad_season):
           !s_youth_rule.youth_minimum && age<=s_squad_limits.young_age)flags|=EXP_MD_YOUNG;
        if(age<=s_squad_limits.squad_young_age)flags|=EXP_MD_SQUAD_YOUNG;
        if(age<=s_squad_limits.junior_age)flags|=EXP_MD_JUNIOR;
        if(age>s_squad_limits.veteran_age)flags|=EXP_MD_VETERAN;
        return flags;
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
    const uint64_t perf_t0=ExpPerf_NowUs();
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
    return ExpPid_ForClub(pid_team_no(t),(uint8_t)idx,(const char *)pf->playerName,pf->nationality);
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
    /* The original QUICK status pass does not certify individual cards or
     * dismissal type. OG status changes still take place in match_sim.c. */
    w->npcards=0u;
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
    memset(&scoring,0,sizeof scoring);
    scoring.base.competitionType=0;
    scoring.base.numTeams=2;
    scoring.base.substitutesCount=c->match_parameters;
    scoring.base.viewRandomPhase=day.month;
    _viewRandomPhase=day.month;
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
    {   const uint64_t perf_q=ExpPerf_NowUs();   /* v00.13.376 inner OG scorer only */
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
    uint64_t perf_t0=ExpPerf_NowUs();
    s_pd_path=0u;s_pid_own_goals=0u;s_pid_debug=0;
    r=exp_native_run_inner(user,fixture,witness);
    ExpPerf_Add(EXP_MPF_OG,perf_t0);
    perf_t0=ExpPerf_NowUs();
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
        if(s_pid_home && s_pid_away)pid_sync(s_pid_home,s_pid_away,1);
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
