/* SWOS Expanded 0.5: conservative club-infrastructure and finance extension.
 * All new money goes into SWOS's existing _newBalance, the same balance used
 * by player transfers. Existing gate receipts and competition prizes remain
 * owned by the original engine: they are DISPLAYED here, not added twice.
 * Keep the original packed SWOS pixel-art menu; no SDL widgets.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>
#include <stdlib.h> /* CE display scratch calloc/free/qsort only */
#include "menu_system.h"
#include "build_info.h"
#include "world.h"
#include "expanded_world_time.h"
#include "expanded_career_date.h"
#ifdef SWOS_SDL_BUILD
#include "expanded_world_live.h"
#include "career_status.h"
#include "bolivia_cup_sequence.h" /* shared OG stage labels + exact group identities */
#include "bolivia_cup_knockout.h" /* native KO stage from actual bracket round */
#include "expanded_country_season_baked.h" /* country-wide manager calendar cycle */
#include "expanded_og_cache_match.h" /* read-only native fixture dates, no score writer */
#include "expanded_bolivia_calendar_viewport.h" /* render-only red arrows and OG focus */
#include "expanded_universal_car.h" /* CE fixture ledger: read-only manager calendar */
#include "expanded_universal_live.h" /* active CE world, no legacy fixture fallback */
#include "expanded_ce_engine.h" /* v303: CE competition names for the calendar */
#include "expanded_player_identity.h"
#include "expanded_universal_world_catalog.h" /* roster names; never reconstruct teams */
#endif
#include "expanded_midseason_join.h"
#include "game_types.h"
#include "expanded_squad_rating.h"
#include "teams.h"
#include "expanded_facility_rules.h"
#include "expanded_team_mood.h"
#include "match_sim.h"
#include "squad_extras.h"
#include "expanded_squad_layout.h"
#include "expanded_career_job_offer_flash.h" /* native OG new-offer blink */
#include "expanded_business_rules.h"
#include "expanded_national_2627.h" /* v00.13.359 national coach calendar: nation -> domestic league */

extern int32_t _newBalance, _gateReceipts, _competitionBonuses;
extern uint16_t _selTeamNumber, _currentSeasonShowing;
extern uint16_t _gameType;
extern uint16_t _currentDivisionIndex;
extern uint8_t _expandedInfrastructureMenu[];
extern uint8_t _expandedFacilityDetailMenu[];
extern unsigned char Expanded_CurrencyGlyph(void);
extern void ShowMenu(uint8_t *packedMenu);
extern void CallDrawMenuItem(MenuEntry *entry);

uint16_t _expandedEconomyClubId = 0xFFFFu;
uint8_t _expandedStadiumLevel = 1;
uint8_t _expandedFacilityLevels[8] = {1,1,1,1,1,1,1,1};
uint8_t _expandedFacilitySelected = 0;
uint16_t _expandedScoutingYear = 0xFFFFu;
uint16_t _expandedScoutingProspects = 0;
uint16_t _expandedEconomyLastSeason = 0xFFFFu;
uint32_t _expandedShirtSponsor = 0;
uint32_t _expandedStadiumSponsor = 0;
uint32_t _expandedTvRights = 0;
/* Independent persistent 0..100 club sentiment and actual supporter count.
 * Board responds to results AND cash flow, fans to results and manager fame. */
uint8_t _expandedBoardMood = 50;
uint8_t _expandedFanMood = 50;
uint32_t _expandedSupporters = 0;
uint8_t _expandedLowConfidenceMatches = 0;
/* Persistent terms of the current contract. An accepted counteroffer costs
 * the board confidence, while the manager's fame determines initial fan
 * enthusiasm. Both ratings are the SAME scalars shown in Club Business. */
uint8_t _expandedContractPremiumPct = 0;
uint8_t _expandedSuccessfulRaises = 0;
#include "expanded_scout_near.h"
/* 0.10.19: actual business contracts, accumulated weekly cash flow and
 * team form. These scalars are persisted by save_format_json.c. */
uint8_t _expandedSponsorState=0, _expandedTvState=0; /* 0=not offered,1=signed */
uint8_t _expandedFinanceSeasonView=0;
uint32_t _expandedStaffSeason=0, _expandedSponsorPaidSeason=0, _expandedTvPaidSeason=0;
/* Category bookkeeping (not extra charges); saved for accurate YEAR history. */
uint32_t _expandedStadiumMaintSeason=0,_expandedManagerPaidSeason=0,
         _expandedAdminPaidSeason=0;
uint32_t _expandedStaffLastWeek=0, _expandedSponsorLastWeek=0, _expandedTvLastWeek=0;
uint32_t _expandedTravelLastWeek=0, _expandedTravelSeason=0;
uint8_t _expandedBusinessStaffHover=0;
/* 1=open after X, 2=closed. These popup states never auto-open on focus. */
uint8_t _expandedBusinessStaffPopupMode=2;  /* WAGES: existing STAFF / WEEK */
uint8_t _expandedBusinessMaintenancePopupMode=2; /* MAINTENANCE */
uint8_t _expandedBusinessTravelPopupMode=2; /* TRAVEL */
uint8_t _expandedResults[5]={0},_expandedResultCount=0,_expandedResultHead=0;
uint8_t _expandedTravelFatigue=0;
uint8_t _expandedCurrentForm=EXPANDED_TEAM_MOOD_NEUTRAL;
uint8_t _expandedTeamMorale=EXPANDED_TEAM_MOOD_NEUTRAL;
/* No Expanded player-specific condition: only team form and morale.
 * The original SWOS PlayerFile.form and trialist/reserve semantics remain. */
unsigned Expanded_TeamRecentForm(void) {
    /* Team physical form is not derived from recent wins/losses.
     * Keep the result ring for other readers, but freeze this metric. */
    return EXPANDED_TEAM_MOOD_NEUTRAL;
}
unsigned Expanded_TeamCurrentPerformancePct(void) {
    return Expanded_TeamPerformancePct(_expandedCurrentForm,_expandedTeamMorale);
}
/* The admin scale by club stature is deliberately postponed. */
unsigned Expanded_AdministrationAnnualCost(void) {return 45000u;}
/* Distribute the remainder so 52 charged weeks total exactly 45,000. */
extern uint16_t _seasonWeeksDeducted;
unsigned Expanded_AdministrationWeeklyCost(void) {
    return 45000u/52u + ((_seasonWeeksDeducted%52u)<(45000u%52u));
}
extern uint32_t _expandedAnnualSalary;
unsigned Expanded_ManagerWeeklyCost(void) {
    return _expandedAnnualSalary/52u +
           ((_seasonWeeksDeducted%52u)<(_expandedAnnualSalary%52u));
}

static uint8_t s_businessModalBusy=0;
extern uint8_t _lastFinancialWeekIndex, _careerJobOfferPhaseBias;
extern uint16_t _seasonWeeksDeducted;
extern volatile uint16_t _youreSacked;
extern int32_t _generalRunningCosts,_seasonRunningCostsAccum,_seasonRunningCostsAccum2;
extern uint16_t _careerNumPlayers;
extern uint8_t _playerFormModifiers[32];
extern uint8_t _careerTeam[];
extern uint8_t _currentMatchPlayers[32];
extern uint16_t Rand(void);
static uint32_t s_offerOptions[3];
static uint32_t s_tvProposed=0;
extern uint8_t _expandedSponsorOfferMenu[],_expandedTvOfferMenu[];
extern void SetExitMenuFlag(void);
static uint32_t sat_add(uint32_t a,uint32_t b) {return UINT32_MAX-a<b?UINT32_MAX:a+b;}
static unsigned clamp100(int x) {return x<0?0:x>100?100:(unsigned)x;}
unsigned Expanded_FacilityWeeklyTotal(void) {
    unsigned sum=0; /* ADMINISTRATION and MANAGER are separate weekly costs. */
    for(unsigned i=0;i<8;i++) sum+=Expanded_StaffWeekly(i,_expandedFacilityLevels[i]);
    return sum;
}
/* Staff salaries include manager, fitness, training, doctors, scouts,
 * youth, offices and transport employees. Stadium upkeep is NOT staff
 * wages; away-trip ticket/fuel costs belong only to the TRAVEL row. */
static uint64_t employee_wages_weekly(void) {
    uint64_t facility=Expanded_FacilityWeeklyTotal();
    uint64_t stadium=Expanded_StaffWeekly(0,_expandedFacilityLevels[0]);
    return (facility>=stadium?facility-stadium:0u)+Expanded_ManagerWeeklyCost();
}
static uint64_t maintenance_weekly(void) {
    return (uint64_t)Expanded_AdministrationWeeklyCost()+
           Expanded_StaffWeekly(0,_expandedFacilityLevels[0]);
}
unsigned Expanded_ScoutCountryVisible(unsigned country) {
    unsigned home=_selTeamNumber>>8;
    unsigned lv=_expandedFacilityLevels[5];
    if(lv>=5) return 1;
    if(country==home) return 1;
    if(lv<=1) return 0;
    if(lv==2) {
        if(home>=80 || country>=80) return 0;
        for(unsigned i=0;i<5;i++) if(s_nearestFive[home][i]==country) return 1;
        return 0;
    }
    if(lv==3) {
        extern const char *Expanded_RegionForCountry(uint8_t);
        return strcmp(Expanded_RegionForCountry((uint8_t)home),
                      Expanded_RegionForCountry((uint8_t)country))==0;
    }
    /* Almost worldwide: a small fraction of remote markets remains hidden. */
    return (country*17u+home*7u)%20u!=0;
}
void Expanded_BusinessWeeklyStep(void) {
    if(_youreSacked || _expandedEconomyClubId!=_selTeamNumber || _selTeamNumber==0xFFFFu) return;
    /* Recalculate native running costs from the live accepted contract. */
    extern int32_t _weeklyRunningCosts;
    unsigned admin=Expanded_AdministrationWeeklyCost();
    unsigned manager=Expanded_ManagerWeeklyCost();
    _weeklyRunningCosts=(int32_t)(admin+manager);
    unsigned staff=Expanded_FacilityWeeklyTotal();
    /* These fields classify charges that the existing engine already pays;
     * they do NOT deduct money or add to the original ledger again. */
    _expandedAdminPaidSeason=sat_add(_expandedAdminPaidSeason,admin);
    _expandedManagerPaidSeason=sat_add(_expandedManagerPaidSeason,manager);
    _expandedStadiumMaintSeason=sat_add(_expandedStadiumMaintSeason,
                                       Expanded_StaffWeekly(0,_expandedFacilityLevels[0]));
    uint32_t sponsor=_expandedSponsorState?_expandedShirtSponsor/52u:0;
    uint32_t tv=_expandedTvState?_expandedTvRights/52u:0;
    _expandedStaffLastWeek=staff;
    _expandedSponsorLastWeek=sponsor;
    _expandedTvLastWeek=tv;
    _expandedStaffSeason=sat_add(_expandedStaffSeason,staff);
    /* Reflect staff wages in the ORIGINAL SWOS running-cost ledger as well;
     * the custom dashboard separates them back out for clarity. */
    _generalRunningCosts=_generalRunningCosts>INT32_MAX-(int32_t)staff?
        INT32_MAX:_generalRunningCosts+(int32_t)staff;
    _seasonRunningCostsAccum=_seasonRunningCostsAccum>INT32_MAX-(int32_t)staff?
        INT32_MAX:_seasonRunningCostsAccum+(int32_t)staff;
    _seasonRunningCostsAccum2=_seasonRunningCostsAccum2>INT32_MAX-(int32_t)staff?
        INT32_MAX:_seasonRunningCostsAccum2+(int32_t)staff;
    _expandedSponsorPaidSeason=sat_add(_expandedSponsorPaidSeason,sponsor);
    _expandedTvPaidSeason=sat_add(_expandedTvPaidSeason,tv);
    int64_t balance=(int64_t)_newBalance-(int64_t)staff+sponsor+tv;
    _newBalance=balance>INT32_MAX?INT32_MAX:balance<INT32_MIN?INT32_MIN:(int32_t)balance;
    unsigned recover=Expanded_FitnessRecovery(_expandedFacilityLevels[4]);
    _expandedTravelFatigue=_expandedTravelFatigue>recover?
         (uint8_t)(_expandedTravelFatigue-recover):0;
    _expandedCurrentForm=EXPANDED_TEAM_MOOD_NEUTRAL;
    _expandedTeamMorale=EXPANDED_TEAM_MOOD_NEUTRAL;
    if(_newBalance<0) _expandedBoardMood=(uint8_t)clamp100((int)_expandedBoardMood-1);
}
void Expanded_TrainingComplete(void) {
    unsigned gain=Expanded_TrainingGain(_expandedFacilityLevels[1],_expandedFacilityLevels[4]);
    _expandedTravelFatigue=_expandedTravelFatigue>gain?
         (uint8_t)(_expandedTravelFatigue-gain):0;
    _expandedCurrentForm=EXPANDED_TEAM_MOOD_NEUTRAL;
    _expandedTeamMorale=EXPANDED_TEAM_MOOD_NEUTRAL;
    /* Training retains SWOS's existing built-in player form mechanics;
     * it does not create a new player-specific condition stat. */
    /* Preserve SWOS's existing form and trialist handling. */
    for(unsigned i=0;i<_careerNumPlayers && i<32;i++) {
        int v=(int8_t)_playerFormModifiers[i];
        if(v>=-16 && v<16) {
            int next=v+(int)(gain/4u);
            _playerFormModifiers[i]=(uint8_t)(int8_t)(next>16?16:next);
        }
    }
}
void Expanded_ToggleFinanceView(void) {
    _expandedFinanceSeasonView^=1;
    extern void DrawMenu(void);
    DrawMenu();
}
/* Approved Business layout has two individually selectable tabs. */
void Expanded_SelectFinanceWeek(void) {
    extern int Expanded_BusinessUsesApprovedUI(void);
    if(!Expanded_BusinessUsesApprovedUI()) {
        Expanded_ToggleFinanceView(); /* legacy single toggle */
        return;
    }
    _expandedFinanceSeasonView=0;
    extern void DrawMenu(void);
    DrawMenu();
}
void Expanded_SelectFinanceYear(void) {
    extern int Expanded_BusinessUsesApprovedUI(void);
    if(!Expanded_BusinessUsesApprovedUI()) return;
    _expandedFinanceSeasonView=1;
    extern void DrawMenu(void);
    DrawMenu();
}
void Expanded_SponsorSelect(MenuEntry *e) {
    unsigned option=e&&e->ordinal>=2&&e->ordinal<=4?e->ordinal-2:1;
    if(!_expandedSponsorState) {
        _expandedShirtSponsor=s_offerOptions[option];
        _expandedSponsorState=1;
    }
    SetExitMenuFlag();
}
void Expanded_TvAccept(void) {
    if(!_expandedTvState) {
        _expandedTvRights=s_tvProposed;
        _expandedTvState=1;
    }
    SetExitMenuFlag();
}
static void Expanded_PrepareOffers(void) {
    TeamFileEx *t=(TeamFileEx *)(void *)_careerTeam;
    unsigned quality=0;
    for(unsigned i=0;i<16;i++) quality+=(uint8_t)t->players[i].price;
    quality/=16;
    uint32_t base=22000u+quality*3200u+_expandedSupporters*3u;
    base=base*Expanded_OfficeSponsorPct(_expandedFacilityLevels[3])/100u;
    s_offerOptions[0]=base*75u/100u;
    s_offerOptions[1]=base;
    s_offerOptions[2]=base*125u/100u;
    s_tvProposed=38000u+_expandedSupporters*9u+quality*1700u;
}
void Expanded_BusinessMaybeOffer(void) {
    if(s_businessModalBusy || _youreSacked || _selTeamNumber==0xFFFFu ||
       _expandedEconomyClubId!=_selTeamNumber) return;
    unsigned week=Expanded_FinanceWeek(_lastFinancialWeekIndex,_careerJobOfferPhaseBias);
    if(week<2) return;
    s_businessModalBusy=1;
    Expanded_PrepareOffers();
    if(!_expandedSponsorState) ShowMenu(_expandedSponsorOfferMenu);
    if(week>=4 && !_expandedTvState) ShowMenu(_expandedTvOfferMenu);
    s_businessModalBusy=0;
}
void Expanded_SponsorCaption(unsigned,char *,size_t);
void Expanded_TvCaption(char *,size_t);
extern char _expandedSponsorOptionCaption[3][72],_expandedTvOfferCaption[72];
void Expanded_SponsorMenuInit(void) {
    for(unsigned i=0;i<3;i++) Expanded_SponsorCaption(i,_expandedSponsorOptionCaption[i],72);
}
void Expanded_TvMenuInit(void) {
    Expanded_TvCaption(_expandedTvOfferCaption,sizeof _expandedTvOfferCaption);
}
void Expanded_SponsorCaption(unsigned idx,char *out,size_t cap) {
    static const char *names[3]={"LOCAL", "NATIONAL", "PREMIUM"};
    if(idx>2) idx=2;
    snprintf(out,cap,"%s  %c%lu / YR",names[idx],
             Expanded_CurrencyGlyph(),(unsigned long)s_offerOptions[idx]);
}
void Expanded_TvCaption(char *out,size_t cap) {
    snprintf(out,cap,"TV RIGHTS: %c%lu / YR",Expanded_CurrencyGlyph(),
             (unsigned long)s_tvProposed);
}

static uint8_t s_expandedDismissalPending = 0;
static uint8_t s_demoDismissalArmed = 0; /* test concluded: normal gameplay */
void Expanded_TriggerFirstWelcomeSackingDemo(void) {
    if (!s_demoDismissalArmed) return;
    s_demoDismissalArmed=0;
    _expandedFanMood=19;
    _expandedBoardMood=20;
    s_expandedDismissalPending=1;
    fprintf(stderr,"[expanded17] DEMO sacking armed: FANS 19 + BOARD 20 = 39\n");
}
extern volatile uint16_t _youreSacked;
/* Original SWOS remains in charge of displaying the sacking and job offers.
 * Never invoke a modal menu from inside a match-result callback. */
extern uint8_t _expandedManagerFame;
static void ensure_club(void);
static uint8_t clamp_mood(int value) {
    return (uint8_t)(value<0?0:value>100?100:value);
}
/* The five reputation tiers start at exactly 20, 40, 60, 80, 100. */
unsigned Expanded_InitialFanLiking(unsigned fame) {
    return fame>=4 ? 100u : 20u+20u*fame;
}
/* A board usually welcomes a new manager. An ambitious contract and
 * financial trouble reduce its patience; this can be earned back by wins. */
unsigned Expanded_InitialBoardLiking(unsigned fame,unsigned premium,
                                     unsigned raises,int32_t balance) {
    int value=72+(int)(fame>4?4:fame)*2-(int)premium/2;
    value-=(int)(raises>3?3:raises)*3;
    value+=balance<0?-8:balance<100000?-2:4;
    if(value<8) value=8;
    if(value>95) value=95;
    return (unsigned)value;
}
void Expanded_SetContractPremium(unsigned premium) {
    if(premium>100) premium=100;
    _expandedContractPremiumPct=(uint8_t)premium;
    if(premium && _expandedSuccessfulRaises<255)
        _expandedSuccessfulRaises++;
}
void Expanded_DebugForceDismissalPending(void) {
    /* Diagnostic only: reuse the normal sacking flow on the next match
     * action rather than opening modal windows from an SDL key callback. */
    s_expandedDismissalPending=1;
}
int Expanded_DismissalPending(void) {return s_expandedDismissalPending!=0;}
void Expanded_DismissalAcknowledged(void) {
    s_expandedDismissalPending=0;
    _youreSacked=1;
    /* The dismissal can precede the normal end-of-season statistics pass.
     * Record it now, before InitCareer changes the current club/season. */
    extern uint8_t _seasonInformationsArray[];
    extern uint16_t _currentSeasonNumber;
    SeasonInformations *history=(SeasonInformations*)_seasonInformationsArray;
    if(_currentSeasonNumber<20) history[_currentSeasonNumber].managerStatus=-1;
}
void Expanded_EnsureClubSentiment(void) {ensure_club();}
void Expanded_SentimentMatchResult(int result,int away) {
    ensure_club();
    int money=_newBalance<0?-3:_newBalance<100000?-1:1;
    int board=result>0?5:result<0?-6:0;
    int fans=result>0?6:result<0?-7:1;
    _expandedBoardMood=clamp_mood((int)_expandedBoardMood+board+money);
    _expandedFanMood=clamp_mood((int)_expandedFanMood+fans);
    _expandedResults[_expandedResultHead]=(uint8_t)(result>0?3:result<0?0:1);
    _expandedResultHead=(uint8_t)((_expandedResultHead+1u)%5u);
    if(_expandedResultCount<5) _expandedResultCount++;
    _expandedTeamMorale=EXPANDED_TEAM_MOOD_NEUTRAL;
    /* Travel is charged per AWAY match, not every week.  Home = zero.
     * Original weeklyRunningCosts is club overhead, never mislabeled as travel.
     * All charges enter the same SWOS finance ledger and are saved. */
    _expandedTravelLastWeek=away?Expanded_TravelMatchCost(_expandedFacilityLevels[2]):0;
    if(away) {
        uint32_t cost=_expandedTravelLastWeek;
        _expandedTravelSeason=sat_add(_expandedTravelSeason,cost);
        int64_t nextBalance=(int64_t)_newBalance-(int64_t)cost;
        _newBalance=nextBalance<INT32_MIN?INT32_MIN:(int32_t)nextBalance;
        _generalRunningCosts=_generalRunningCosts>INT32_MAX-(int32_t)cost?
            INT32_MAX:_generalRunningCosts+(int32_t)cost;
        _seasonRunningCostsAccum=_seasonRunningCostsAccum>INT32_MAX-(int32_t)cost?
            INT32_MAX:_seasonRunningCostsAccum+(int32_t)cost;
        _seasonRunningCostsAccum2=_seasonRunningCostsAccum2>INT32_MAX-(int32_t)cost?
            INT32_MAX:_seasonRunningCostsAccum2+(int32_t)cost;
        unsigned fatigue=_expandedTravelFatigue+Expanded_AwayFatigue(_expandedFacilityLevels[2]);
        _expandedTravelFatigue=(uint8_t)(fatigue>60?60:fatigue);
    }
    _expandedCurrentForm=EXPANDED_TEAM_MOOD_NEUTRAL;
    /* Dismissal is requested only here. The actual modal is opened from
     * PlayMatchMenu / NextMatch, never during the result callback. */
    if((unsigned)_expandedBoardMood+(unsigned)_expandedFanMood<40u)
        s_expandedDismissalPending=1;
    int delta=result>0?125:result<0?-90:15;
    if(delta<0 && _expandedSupporters<(uint32_t)(-delta)) _expandedSupporters=0;
    else _expandedSupporters=(uint32_t)((int32_t)_expandedSupporters+delta);
    /* Better club offices make sponsor attraction and fan outreach easier. */
    if(result>0) _expandedSupporters+=(uint32_t)(_expandedFacilityLevels[3]-1)*18u;
}

char _expandedInfrastructureCaption[] = "INFRASTRUCTURE";
char _expandedInfraLines[8][72] = {{0}};
char _expandedFacilityDetailLines[4][72] = {{0}};
static const char *const s_facilityNames[8] = {
    "STADIUM", "TRAINING GROUND", "TRANSPORT", "CLUB OFFICES",
    "FITNESS CENTRE", "SCOUTING", "MEDICAL CENTRE", "YOUTH ACADEMY"
};
static const char *const s_transportNames[5] = {
    "MINIBUS", "CLUB BUS", "LUXURY COACH", "CHARTER PLANE", "CLUB AIRCRAFT"
};
static const uint32_t s_baseCost[8] = {
    250000, 75000, 60000, 90000, 80000, 100000, 120000, 95000
};
static uint32_t facility_cost(unsigned idx) {
    if (idx >= 8 || _expandedFacilityLevels[idx] >= 5) return 0;
    unsigned level = _expandedFacilityLevels[idx];
    uint32_t mult = level == 1 ? 1 : level == 2 ? 4 : level == 3 ? 16 : 64;
    return s_baseCost[idx] * mult;
}
static void sync_stadium(void) { _expandedStadiumLevel = _expandedFacilityLevels[0]; }
static void reset_facilities(unsigned stadium) {
    for (int i=0;i<8;i++) _expandedFacilityLevels[i]=1;
    _expandedFacilityLevels[0] = stadium;
    sync_stadium();
    _expandedScoutingYear = 0xFFFFu;
    _expandedScoutingProspects = 0;
}


static const char *const s_levelName[5] = {
    "SMALL GROUND", "LOCAL STADIUM", "CITY STADIUM",
    "NATIONAL ARENA", "MARACANA CLASS"
};
static const uint32_t s_capacity[5] = {2000, 15000, 35000, 65000, 90000};
/* Cost to upgrade from level N to N+1. */
static const uint32_t s_upgradeCost[5] = {250000, 1000000, 5000000, 25000000, 0};

static void ensure_club(void)
{
    if (_expandedEconomyClubId == _selTeamNumber) return;
    _expandedEconomyClubId = _selTeamNumber;
    reset_facilities(_currentDivisionIndex == 0 ? 3 :
                     _currentDivisionIndex == 1 ? 2 : 1);
    _expandedEconomyLastSeason = 0xFFFFu;
    _expandedShirtSponsor = _expandedStadiumSponsor = _expandedTvRights = 0;
    _expandedSponsorState=_expandedTvState=0;
    _expandedStaffSeason=_expandedSponsorPaidSeason=_expandedTvPaidSeason=0;
    _expandedStadiumMaintSeason=_expandedManagerPaidSeason=_expandedAdminPaidSeason=0;
    _expandedStaffLastWeek=_expandedSponsorLastWeek=_expandedTvLastWeek=0;
    _expandedTravelLastWeek=_expandedTravelSeason=0;
    _expandedBusinessStaffHover=0;
    _expandedResultCount=_expandedResultHead=_expandedTravelFatigue=0;
    memset(_expandedResults,0,sizeof _expandedResults);
    _expandedCurrentForm=EXPANDED_TEAM_MOOD_NEUTRAL;
    _expandedTeamMorale=EXPANDED_TEAM_MOOD_NEUTRAL;
    _expandedFinanceSeasonView=0;
    _expandedBoardMood=(uint8_t)Expanded_InitialBoardLiking(
        _expandedManagerFame,_expandedContractPremiumPct,
        _expandedSuccessfulRaises,_newBalance);
    _expandedFanMood=(uint8_t)Expanded_InitialFanLiking(_expandedManagerFame);
    _expandedLowConfidenceMatches=0;
    s_expandedDismissalPending=0;
    _expandedSupporters = s_capacity[_expandedFacilityLevels[0]-1] *
                          (uint32_t)_expandedFanMood / 100u;
}
void Expanded_EconomyReset(void)
{
    _expandedEconomyClubId = 0xFFFFu;
    reset_facilities(1);
    _expandedEconomyLastSeason = 0xFFFFu;
    _expandedShirtSponsor = _expandedStadiumSponsor = _expandedTvRights = 0;
    _expandedBoardMood=50; _expandedFanMood=50; _expandedSupporters=0;
    _expandedSponsorState=_expandedTvState=_expandedFinanceSeasonView=0;
    _expandedStaffSeason=_expandedSponsorPaidSeason=_expandedTvPaidSeason=0;
    _expandedStadiumMaintSeason=_expandedManagerPaidSeason=_expandedAdminPaidSeason=0;
    _expandedStaffLastWeek=_expandedSponsorLastWeek=_expandedTvLastWeek=0;
    _expandedTravelLastWeek=_expandedTravelSeason=0;
    _expandedBusinessStaffHover=0;
    _expandedResultCount=_expandedResultHead=_expandedTravelFatigue=0;
    memset(_expandedResults,0,sizeof _expandedResults);
    _expandedCurrentForm=EXPANDED_TEAM_MOOD_NEUTRAL;
    _expandedTeamMorale=EXPANDED_TEAM_MOOD_NEUTRAL;
    _expandedLowConfidenceMatches=0;
    _expandedContractPremiumPct=0;_expandedSuccessfulRaises=0;
    s_expandedDismissalPending=0;
}
static int32_t add_saturating(int32_t value, uint32_t gain)
{
    return gain > (uint32_t)(INT32_MAX - (int64_t)value) ? INT32_MAX : value + (int32_t)gain;
}
/* Called ONCE after the original new-season finance calculations. */
void Expanded_EconomyNewSeason(void)
{
    ensure_club();
    if (_expandedEconomyLastSeason == _currentSeasonShowing) return;
    for (int i=0;i<8;i++)
        if (_expandedFacilityLevels[i]<1 || _expandedFacilityLevels[i]>5) _expandedFacilityLevels[i]=1;
    sync_stadium();
    /* New contracts require the player to accept one of three real sponsor
     * proposals and the fixed television proposal. No automatic income. */
    _expandedShirtSponsor=_expandedStadiumSponsor=_expandedTvRights=0;
    _expandedSponsorState=_expandedTvState=0;
    _expandedStaffSeason=_expandedSponsorPaidSeason=_expandedTvPaidSeason=0;
    _expandedStadiumMaintSeason=_expandedManagerPaidSeason=_expandedAdminPaidSeason=0;
    _expandedStaffLastWeek=_expandedSponsorLastWeek=_expandedTvLastWeek=0;
    _expandedTravelLastWeek=_expandedTravelSeason=0;
    _expandedBusinessStaffHover=0;
    /* The annual scouting report refreshes with the season. It is a report
     * capacity metric, NOT fictitious players added to the database. */
    _expandedScoutingYear = _currentSeasonShowing;
    _expandedScoutingProspects = (uint16_t)(_expandedFacilityLevels[5] * 3);
    /* Actual cash arrives weekly via Expanded_BusinessWeeklyStep. */
    _expandedEconomyLastSeason = _currentSeasonShowing;
    /* Financial review adjusts the board mood; avoids double charging
     * or altering the original transfer-market balance. */
    _expandedBoardMood = clamp_mood((int)_expandedBoardMood +
                        (_newBalance<0 ? -10 : _newBalance>1000000 ? 5 : 1));
}
/* Facility UI: all pages use the original SWOS pixel font and menu engine. */
void Expanded_InfrastructureInit(void) {
    ensure_club();
    for (int i=0;i<8;i++) {
        const char *detail = i==2 ? s_transportNames[_expandedFacilityLevels[i]-1] : "";
        snprintf(_expandedInfraLines[i],sizeof _expandedInfraLines[i],
                 "%s  LV %u/5  %s",s_facilityNames[i],
                 (unsigned)_expandedFacilityLevels[i],detail);
    }
}
void Expanded_FacilityDetailInit(void) {
    ensure_club();
    unsigned idx = _expandedFacilitySelected;
    if (idx>=8) idx=0;
    unsigned lv = _expandedFacilityLevels[idx];
    unsigned char c = Expanded_CurrencyGlyph();
    snprintf(_expandedFacilityDetailLines[0],72,"%s  LEVEL %u/5",s_facilityNames[idx],lv);
    if (idx==0) snprintf(_expandedFacilityDetailLines[1],72,"CAPACITY %lu",(unsigned long)s_capacity[lv-1]);
    else if (idx==1) snprintf(_expandedFacilityDetailLines[1],72,"TRAINING EFFECT +%u",Expanded_TrainingGain(lv,_expandedFacilityLevels[4]));
    else if (idx==2) snprintf(_expandedFacilityDetailLines[1],72,"AWAY TRAVEL: %c%u / MATCH",c,Expanded_TravelMatchCost(lv));
    else if (idx==3) snprintf(_expandedFacilityDetailLines[1],72,"SPONSOR APPEAL %u%%",Expanded_OfficeSponsorPct(lv));
    else if (idx==4) snprintf(_expandedFacilityDetailLines[1],72,"WEEKLY RECOVERY +%u",Expanded_FitnessRecovery(lv));
    else if (idx==5) snprintf(_expandedFacilityDetailLines[1],72,"SCOUT REACH: %s",
             lv==1?"HOME":lv==2?"5 NEIGHBOURS":lv==3?"REGIONAL":lv==4?"MOST COUNTRIES":"WORLDWIDE");
    else if (idx==6) snprintf(_expandedFacilityDetailLines[1],72,"INJURY RECOVERY +%u%%",Expanded_MedicalPct(lv));
    else if (idx==7) snprintf(_expandedFacilityDetailLines[1],72,"YOUTH QUALITY +%u",Expanded_YouthPriceBonus(lv));
    else snprintf(_expandedFacilityDetailLines[1],72,"UPGRADE FOR BETTER CLUB SERVICES");
    snprintf(_expandedFacilityDetailLines[2],72,"%s: %c%u / WEEK",
             idx==0?"MAINT.":"STAFF",c,
             Expanded_StaffWeekly(idx,lv));
    if(lv==5) snprintf(_expandedFacilityDetailLines[3],72,"MAXIMUM LEVEL REACHED");
    else snprintf(_expandedFacilityDetailLines[3],72,"UPGRADE COST: %c%lu",c,(unsigned long)facility_cost(idx));
}
void Expanded_UpgradeFacility(MenuEntry *entry) {
    unsigned idx = _expandedFacilitySelected;
    if (idx>=8) return;
    uint32_t cost = facility_cost(idx);
    if (cost && _newBalance >= 0 && (uint32_t)_newBalance >= cost) {
        _newBalance -= (int32_t)cost;
        _expandedFacilityLevels[idx]++;
        sync_stadium();
    }
    Expanded_FacilityDetailInit();
    (void)entry;
    extern void DrawMenu(void);
    DrawMenu();
}
void Expanded_OpenFacility(MenuEntry *entry) {
    if (!entry || entry->ordinal < 1 || entry->ordinal > 8) return;
    _expandedFacilitySelected = (uint8_t)(entry->ordinal-1);
    ShowMenu(_expandedFacilityDetailMenu);
}
void Expanded_ShowInfrastructure(void) {
    ShowMenu(_expandedInfrastructureMenu);
}
/* Called after the original injury status decay. Medical improvements speed
 * recovery for the managed club only; card suspensions are untouched. */
void Expanded_MedicalRecovery(void *teamPtr, int playerCount, unsigned char *players,
                              size_t stride, size_t cardsOffset) {
    if (!teamPtr || !players || !stride) return;
    if (playerCount < 0 || playerCount > 32) return;
    for (int i=0;i<playerCount;i++) {
        unsigned char *ci = players + (size_t)i*stride + cardsOffset;
        unsigned injury = *ci & 0x1C;
        if ((unsigned)Rand()>=Expanded_MedicalPct(_expandedFacilityLevels[6])*256u/100u) continue;
        if (injury==0x10) *ci = (*ci & 0xE3) | 0x0C;
        else if (injury==0x0C) *ci = (*ci & 0xE3) | 0x08;
        else if (injury==0x08) *ci &= 0xE3;
    }
}

/* Expanded 0.7 club overview: hand-painted rectangles at native 320x256
 * coordinates, rendered with SWOS's own palette and bitmap font. This is
 * genuine in-engine pixel art, not a high-resolution SDL overlay. */
#include "blitter.h"
#include "text_render.h"
extern uint8_t *_charTables[];
extern int32_t _playerWagesBill, _generalRunningCosts, _playerSales;
extern int32_t _playerPurchases, _old_balance;
extern uint8_t _expandedClubOverviewMenu[];
static void rect(unsigned x,unsigned y,unsigned w,unsigned h,unsigned color) {
    FillRectangle((uint16_t)x,(uint16_t)y,(uint16_t)w,(uint16_t)h,(uint16_t)color);
}
static void label(unsigned x,unsigned y,unsigned color,const char *str) {
    DrawMenuTextCentered((uint16_t)x,(uint16_t)y,(uint16_t)color,
                         (uint8_t *)str,(uint8_t *)_charTables[0]);
}
static void draw_stadium(unsigned level) {
    /* Grandstand silhouette and pitch; larger tiers appear on higher levels. */
    rect(75,21,170,48,0);
    rect(79,25,162,42,6);
    for(unsigned tier=0;tier<level;tier++) {
        unsigned xx=83+tier*5, yy=28+tier*5;
        unsigned ww=154-tier*10;
        rect(xx,yy,ww,3,7);         /* concrete ledge */
        rect(xx+3,yy+3,ww-6,3,(tier&1)?2:9); /* supporters */
    }
    rect(91,54,138,11,1);          /* outer green pitch */
    rect(96,56,128,7,3);           /* inner pitch */
    rect(158,56,2,7,7);            /* half-way line */
    rect(98,58,13,3,7); rect(209,58,13,3,7);
    rect(106,58,4,3,3); rect(210,58,4,3,3);
    rect(75,20,170,3,7);          /* roof edge */
    if(level>=2) { rect(72,17,176,3,9); rect(76,20,3,10,7); rect(242,20,3,10,7); }
    if(level>=3) { rect(65,16,6,38,7); rect(249,16,6,38,7); rect(61,16,14,3,2); rect(245,16,14,3,2); }
    if(level>=4) { rect(76,13,168,3,7); rect(87,10,146,3,9); }
    if(level>=5) { rect(98,7,124,3,2); rect(109,5,102,2,7); }
}
static void draw_facility_icon(unsigned idx,unsigned level,unsigned x,unsigned y) {
    /* Eight recognisable tiny sprites, each grows/brights with upgrades. */
    unsigned accent=level>=4?2:level>=2?9:6;
    rect(x,y,44,17,0); rect(x+1,y+1,42,15,8);
    switch(idx) {
    case 0: /* stands */
        rect(x+7,y+4,30,3,7); rect(x+9,y+7,26,3,accent);
        rect(x+13,y+10,18,3,3); break;
    case 1: /* training field */
        rect(x+7,y+4,30,10,3); rect(x+21,y+4,2,10,7);
        rect(x+9,y+6,4,6,7); rect(x+31,y+6,4,6,7); break;
    case 2: /* bus -> plane */
        if(level>=4) {
            rect(x+7,y+8,30,3,7);rect(x+18,y+4,8,11,accent);
            rect(x+12,y+11,20,2,7);
        } else {
            rect(x+7,y+5,30,8,accent); rect(x+11,y+6,6,3,7);
            rect(x+20,y+6,6,3,7);rect(x+10,y+12,5,3,0);
            rect(x+29,y+12,5,3,0);
        } break;
    case 3: /* offices */
        rect(x+11,y+4,22,10,accent);
        for(unsigned i=0;i<3;i++) rect(x+14+i*6,y+6,3,3,7);
        break;
    case 4: /* fitness weights */
        rect(x+8,y+8,28,2,7); rect(x+11,y+5,5,8,accent);
        rect(x+28,y+5,5,8,accent); break;
    case 5: /* scouting magnifier */
        rect(x+12,y+4,12,2,7);rect(x+10,y+6,3,7,7);
        rect(x+23,y+6,3,7,7);rect(x+13,y+12,11,2,7);
        rect(x+26,y+12,10,2,accent);break;
    case 6: /* medical cross */
        rect(x+18,y+4,8,10,7);rect(x+12,y+7,20,4,7);
        rect(x+20,y+5,4,8,accent);rect(x+14,y+8,16,2,accent);break;
    default: /* youth academy */
        rect(x+11,y+5,22,8,3);rect(x+16,y+4,12,3,accent);
        rect(x+20,y+8,4,4,7);break;
    }
    if(level==5) rect(x+38,y+3,3,3,2);
}
static uint32_t nonneg(int32_t n) {return n>0?(uint32_t)n:0;}
/* The native menu engine draws the clickable icon entries after onDraw.
 * Repaint the pixel-art on top of the entry backgrounds, but BEFORE the
 * selection outline, so mouse and keyboard focus remain visible. */
extern MenuEntry _menuEntries[];
/* Reapply transient menu-entry geometry for each full DrawMenu.
 * Do NOT reset the popup here: a controller X press triggers DrawMenu,
 * and clearing popup mode during that redraw immediately hid it again. */
#ifdef SWOS_SDL_BUILD
/* Needed by the layout function below (the original declaration is later). */
extern uint8_t _currentMenu[];
static int cb_load_assets(void);
static int cb_use_approved=0;
#endif
void Expanded_ClubOverviewReapplyLayout(void) {
#ifdef SWOS_SDL_BUILD
    /* Keep original ordinals and callbacks; move only graphical hitboxes.
     * Old assets/packed layout remain a fallback if the BMPs are unavailable. */
    if(cb_load_assets() && cb_use_approved) {
        static const struct {
            uint8_t ord; int16_t x,y,w,h,left,right,up,down;
        } cells[] = {
            {5,  5, 63,90,22,10, 2,10, 7}, /* FITNESS */
            {7,  5, 87,90,22, 5, 3, 5, 4}, /* MEDICAL */
            {4,  5,111,90,22, 7, 8, 7, 6}, /* OFFICES */
            {6,  5,135,90,22, 4, 1, 4, 9}, /* SCOUTS */
            {2,226, 63,90,22, 5, 3,10, 3}, /* TRAINING */
            {3,226, 87,90,22, 7, 8, 2, 8}, /* TRAVEL */
            {8,226,111,90,22, 4, 1, 3, 1}, /* YOUTH */
            {1,226,135,90,28, 6,14, 8,14}, /* STADIUM UPGRADE */
            {9,226,170,40,15, 6,14, 6,12}, /* WEEK */
            {14,268,170,42,15, 9, 1, 1,12}, /* YEAR */
            {12,164,198,148,11, 9,14, 9,13}, /* WAGES popup */
            {13,164,209,148,11, 9,14,12,11}, /* TRAVEL popup */
            {11,164,220,148,11, 9,14,13,10}, /* MAINTENANCE popup */
            {10, 32,  6, 20,14,10, 5,11, 5} /* BACK hint */
        };
        Menu *m=(Menu *)_currentMenu;
        if(m && m->numEntries>=15) {
            _menuEntries[0].isInvisible=1;
            for(unsigned i=0;i<sizeof(cells)/sizeof(cells[0]);i++) {
                const unsigned n=cells[i].ord;
                MenuEntry *e=&_menuEntries[n];
                e->isInvisible=0;e->isDisabled=0;
                e->x=cells[i].x;e->y=cells[i].y;
                e->dwWidth=cells[i].w;e->dwHeight=cells[i].h;
                e->leftEntry=(int8_t)cells[i].left;
                e->rightEntry=(int8_t)cells[i].right;
                e->upEntry=(int8_t)cells[i].up;
                e->downEntry=(int8_t)cells[i].down;
                e->skipLeftEntry=e->skipRightEntry=-1;
                e->skipUpEntry=e->skipDownEntry=-1;
                e->directionLeft=e->directionRight=0;
                e->directionUp=e->directionDown=0;
                e->background=NO_BACKGROUND;e->content=NO_FOREGROUND;
            }
            /* X remains the only popup trigger, not FIRE. */
            _menuEntries[11].onSelect=0;
            _menuEntries[12].onSelect=0;
            _menuEntries[13].onSelect=0;
            return;
        }
    }
#endif
    /* The legacy generic upgrade row stays in the packed layout to keep
     * ordinals stable, but is not visible or selectable. */
    _menuEntries[0].isInvisible=1; /* artwork replaces stock title */
    /* The appended YEAR entry is hidden in the legacy-art fallback.
     * The compiled packed Business menu always has ordinal 14. */
    _menuEntries[14].isInvisible=1;
    /* 0.10.23: compact toggle INSIDE the finance title strip, clear of
     * its top border (y=185) and bottom divider (y=199). The joypad
     * hitbox exactly covers the visible button. */
    _menuEntries[9].isInvisible=0;
    _menuEntries[9].x=168;_menuEntries[9].y=187;
    _menuEntries[9].dwWidth=33;_menuEntries[9].dwHeight=12;
    _menuEntries[9].background=NO_BACKGROUND;
    _menuEntries[9].content=NO_FOREGROUND;
    _menuEntries[9].leftEntry=5;
    _menuEntries[9].rightEntry=8;
    _menuEntries[9].upEntry=3;
    _menuEntries[9].downEntry=12; /* Finance -> WAGES -> MAINTENANCE */
    /* Existing popup focus target is now the MAINTENANCE row (ordinal 11).
     * X opens its own popup; FIRE still has no effect. */
    _menuEntries[11].isInvisible=0;
    _menuEntries[11].isDisabled=0;
    _menuEntries[11].x=111;_menuEntries[11].y=222;
    _menuEntries[11].dwWidth=94;_menuEntries[11].dwHeight=12;
    _menuEntries[11].background=NO_BACKGROUND;
    _menuEntries[11].content=NO_FOREGROUND;
    _menuEntries[11].onSelect=0;
    _menuEntries[11].leftEntry=13;
    _menuEntries[11].rightEntry=13;
    _menuEntries[11].upEntry=13;
    _menuEntries[11].downEntry=10;
    /* New focus-only WAGES entry is appended as ordinal 12 to avoid
     * renumbering existing facilities, BACK, and MAINTENANCE. */
    _menuEntries[12].isInvisible=0;
    _menuEntries[12].isDisabled=0;
    _menuEntries[12].x=111;_menuEntries[12].y=198;
    _menuEntries[12].dwWidth=94;_menuEntries[12].dwHeight=12;
    _menuEntries[12].background=NO_BACKGROUND;
    _menuEntries[12].content=NO_FOREGROUND;
    _menuEntries[12].onSelect=0;
    _menuEntries[12].leftEntry=9;
    _menuEntries[12].rightEntry=9;
    _menuEntries[12].upEntry=9;
    _menuEntries[12].downEntry=13;
    /* New focus-only TRAVEL row, native 94x12 at y=210 (label y=213).
     * Appended to preserve all earlier ordinals and action callbacks. */
    _menuEntries[13].isInvisible=0;
    _menuEntries[13].isDisabled=0;
    _menuEntries[13].x=111;_menuEntries[13].y=210;
    _menuEntries[13].dwWidth=94;_menuEntries[13].dwHeight=12;
    _menuEntries[13].background=NO_BACKGROUND;
    _menuEntries[13].content=NO_FOREGROUND;
    _menuEntries[13].onSelect=0;
    _menuEntries[13].leftEntry=12;
    _menuEntries[13].rightEntry=12;
    _menuEntries[13].upEntry=12;
    _menuEntries[13].downEntry=11;
    /* Facility cards continue via the finance toggle to all three rows. */
    for (unsigned i=1; i<=8; ++i) {
        _menuEntries[i].background=NO_BACKGROUND;
        _menuEntries[i].content=NO_FOREGROUND;
        _menuEntries[i].downEntry=9;
    }
    /* BACK stays available by LEFT from the first card and after MAINTENANCE. */
    _menuEntries[10].upEntry=11;
    _menuEntries[10].downEntry=5;
    _menuEntries[10].rightEntry=5;
    _menuEntries[10].background=NO_BACKGROUND;
    _menuEntries[10].content=NO_FOREGROUND;
}
void Expanded_ClubOverviewInit(void) {
    ensure_club();
    /* On each visit, both popups begin closed. Redrawing does not clear
     * either state, so X toggles immediately and reliably. */
    _expandedBusinessStaffHover=0;
    _expandedBusinessStaffPopupMode=2;
    _expandedBusinessMaintenancePopupMode=2;
    _expandedBusinessTravelPopupMode=2;
    Expanded_ClubOverviewReapplyLayout();
}
static int cb_draw_selection(void); /* SDL pixel-art overlay, defined below */
void Expanded_ClubOverviewIcons(void) {
    if (cb_draw_selection()) return;
    static const char *const names[8]={"STADIUM","TRAIN","TRAVEL","OFFICE",
                                        "FITNESS","SCOUT","MEDICAL","YOUTH"};
    for(unsigned i=0;i<8;i++) {
        unsigned x=37+(i%4)*67, y=97+(i/4)*23;
        unsigned f=_expandedFacilityLevels[i]; if(f<1 || f>5) f=1;
        draw_facility_icon(i,f,x,y);
        char t[32]; snprintf(t,sizeof t,"%s %u",names[i],f);
        label(x+22,y+16,7,t);
    }
}
void Expanded_ClubFacilitySelected(MenuEntry *entry) {
    if (!entry || entry->ordinal < 1 || entry->ordinal > 8) return;
    _expandedFacilitySelected=(uint8_t)(entry->ordinal-1);
    ShowMenu(_expandedFacilityDetailMenu);
}

/* Civil date for native phase keys. The first year comes from the selected
 * world (1996 or 2026). These keys represent eighths of months, NOT weeks.
 * This is a formatter only: finance, native match state and saves stay intact. */
static const char *const s_months[]={"JAN","FEB","MAR","APR","MAY","JUN",
                                     "JUL","AUG","SEP","OCT","NOV","DEC"};
static const char *const s_days[]={"MON","TUE","WED","THU","FRI","SAT","SUN"};
/* General civil-date formatter; unemployed uses the July 1 world clock. */
void Expanded_FormatCivilDate(char *out,size_t cap,ExpandedWorldDate date) {
    int32_t index;
    if (!out || !cap) return;
    if (!ExpandedWorld_DateToIndex(date,&index)) {
        snprintf(out,cap,"DATE OUT OF RANGE"); return;
    }
    int wd=ExpandedWorld_Weekday(index);
    if (wd<0) { snprintf(out,cap,"DATE OUT OF RANGE"); return; }
    snprintf(out,cap,"%s %02u %s %u",
             s_days[wd],(unsigned)date.day,s_months[date.month-1u],
             (unsigned)date.year);
}
void Expanded_FormatDate(char *out,size_t cap,unsigned season,unsigned phase) {
    unsigned year=season>=1900u?season:(season>=90u?1900u+season:2000u+season);
    ExpandedWorldDate date;
    if (!out || !cap) return;
    out[0]=0;
    if (year<1900u || year>2200u || phase>255u ||
        !ExpandedWorld_NativePhaseToDate((uint16_t)year,(uint8_t)phase,&date)) {
        snprintf(out,cap,"DATE OUT OF RANGE"); return;
    }
    Expanded_FormatCivilDate(out,cap,date);
}
/* In CAREER, the club banner shows the SAME civil day as UNEMPLOYED
 * and the saved world. The native sortKey is the NEXT OG match date:
 * showing it as today falsely skips July on accepting an offer.
 * Display only; signing does not advance the world or alter fixtures. */
static void Expanded_FormatCurrentCareerDate(char *out,size_t cap)
{
    ExpandedWorldDate civil={0,0,0},shown;
    int hasCivil=0,isCareer=0;
    if(!out || !cap)return;
#ifdef SWOS_SDL_BUILD
    /* Original OG game type 4 is CAREER. The GAME_TYPE_CAREER macro
     * is local to menus.c; it is not exported by game_types.h. */
    isCareer=(_gameType==4u);
    if(isCareer) {
        ExpandedLiveCalendarState state;
        /* v342: in the CE world the header date and the calendar read the SAME
         * clock (the CE day), so the blue line always matches the date shown. */
        if(ExpandedUniversalLive_Active() && ExpandedUniversalLive_Today(&civil))hasCivil=1;
        else {
            hasCivil=ExpandedWorldLive_CalendarState(&state);
            if(hasCivil)civil=state.today;
        }
    }
#endif
    const uint16_t year=(uint16_t)(World_FirstYear()+
                                   (unsigned)_currentSeasonShowing);
    const uint8_t nextKey=isCareer?0u:Expanded_Career_NativeCalendarKey();
    if(!Expanded_CareerDate_Select(isCareer,hasCivil,civil,year,
                                   nextKey,&shown)) {
        snprintf(out,cap,"DATE NOT AVAILABLE");
        return;
    }
    Expanded_FormatCivilDate(out,cap,shown);
}
extern uint8_t _seasonPlaying;
extern uint8_t _lastFinancialWeekIndex;
extern uint16_t _boardConfidenceScore;
extern uint16_t _numWins, _numLost;


/* SWOS Expanded 0.10.4: game-native 320x256 pixel-art club dashboard.
 * The indexed artwork uses the game's existing 256-colour menu palette;
 * NO SDL overlay, texture, separate window or palette mutation is needed.
 * Real SWOS packed menu entries remain responsible for input/navigation.
 * The artwork and 5x8 font are written to the chunky framebuffer only on
 * the Windows/Linux SDL build. The original Amiga drawing remains below. */
#ifdef SWOS_SDL_BUILD
#include "display.h"
#include "expanded_club_font.h"
#include "expanded_business_bmp.h"
extern volatile uintptr_t _frontbufferBasePtr;
extern int _menu_draw_x_offset;
extern int _screen_width;
extern uint8_t _currentMenu[];
#define CB_W 320
#define CB_H 256
#define CB_SW 154
#define CB_SH 88
static uint8_t cb_bg[CB_W*CB_H];
static uint8_t cb_stadium[5][CB_SW*CB_SH];
static int cb_assets_state = 0; /* 0 untried, 1 loaded, -1 missing */
/* Native approved BMPs are read-only and alpha-composited in SWOS palette.
 * Do not convert or replace these archived source assets. */
extern uint16_t _menuPalette[256];
static uint8_t cb_rgba_business[CB_W*CB_H*4], cb_rgba_hint[70*14*4];
static uint8_t cb_pixels_business[CB_W*CB_H],cb_alpha_business[CB_W*CB_H];
static uint8_t cb_pixels_hint[70*14],cb_alpha_hint[70*14];
static uint8_t cb_nearest(unsigned r,unsigned g,unsigned b) {
    uint8_t best=0;
    unsigned diffBest=UINT_MAX;
    for(unsigned i=0;i<256;i++) {
        unsigned v=_menuPalette[i];
        int dr=(int)r-(int)(((v>>8)&15u)*17u);
        int dg=(int)g-(int)(((v>>4)&15u)*17u);
        int db=(int)b-(int)((v&15u)*17u);
        unsigned diff=(unsigned)(2*dr*dr+3*dg*dg+2*db*db);
        if(diff<diffBest) {best=(uint8_t)i;diffBest=diff;}
    }
    return best;
}
static void cb_index_bmp(const uint8_t *rgba,size_t n,uint8_t *indices,uint8_t *alpha) {
    for(size_t i=0;i<n;i++) {
        const uint8_t *px=&rgba[i*4u];
        alpha[i]=px[3];
        indices[i]=px[3]?cb_nearest(px[0],px[1],px[2]):0;
    }
}
static void cb_palette_components(uint8_t index,unsigned *r,unsigned *g,unsigned *b) {
    unsigned v=_menuPalette[index];
    *r=((v>>8)&15u)*17u;*g=((v>>4)&15u)*17u;*b=(v&15u)*17u;
}
static int cb_read_file(const char *path, uint8_t *dst, size_t len) {
    FILE *f=fopen(path,"rb");
    if (!f) return 0;
    size_t n=fread(dst,1,len,f);
    int extra=fgetc(f);
    fclose(f);
    return n==len && extra==EOF;
}
static int cb_load_assets(void) {
    if (cb_assets_state) return cb_assets_state>0;
    cb_use_approved=exbmp_load(
        "assets/business/business_ui_approved_2026-11-07.bmp",
        CB_W,CB_H,cb_rgba_business) &&
        exbmp_load("assets/ui/controller_abc_approved_2026-11-07.bmp",
                    70,14,cb_rgba_hint);
    if(cb_use_approved) {
        cb_index_bmp(cb_rgba_business,CB_W*CB_H,cb_pixels_business,cb_alpha_business);
        cb_index_bmp(cb_rgba_hint,70u*14u,cb_pixels_hint,cb_alpha_hint);
    } else {
        /* When missing, use exactly the old rendering and hitboxes. */
        fprintf(stderr,"[club-business] approved BMP unavailable: legacy business renderer\n");
        if (!cb_read_file("data/expanded/club_business_bg.raw",cb_bg,sizeof cb_bg))
            goto fail;
    }
    for (unsigned i=0;i<5;i++) {
        char name[80];
        snprintf(name,sizeof name,"data/expanded/club_stadium_%u.raw",i+1);
        if (!cb_read_file(name,cb_stadium[i],sizeof cb_stadium[i])) goto fail;
    }
    cb_assets_state=1;
    return 1;
fail:
    fprintf(stderr,"[club-business] missing/invalid data/expanded art; using legacy layout\n");
    cb_assets_state=-1;
    return 0;
}
static uint8_t *cb_buffer(void) {
    return (uint8_t *)(uintptr_t)_frontbufferBasePtr + _menu_draw_x_offset;
}
static void cb_blit(int x,int y,int w,int h,const uint8_t *src) {
    if (!src || x<0 || y<0 || x+w>CB_W || y+h>CB_H ||
        !_frontbufferBasePtr || _screen_width<CB_W) return;
    uint8_t *dst=cb_buffer();
    for (int row=0;row<h;row++)
        memcpy(dst+(size_t)(y+row)*FRONTBUFFER_ROW_STRIDE_BYTES+x,
               src+(size_t)row*w,(size_t)w);
}
static void cb_plot(int x,int y,uint8_t color) {
    if ((unsigned)x>=CB_W || (unsigned)y>=CB_H || !_frontbufferBasePtr) return;
    cb_buffer()[(size_t)y*FRONTBUFFER_ROW_STRIDE_BYTES+x]=color;
}
static void cb_alpha_bmp(int dstX,int dstY,int w,int h,
                         const uint8_t *indices,const uint8_t *alpha) {
    if(!_frontbufferBasePtr || _screen_width<CB_W) return;
    for(int y=0;y<h;y++) for(int x=0;x<w;x++) {
        int xx=dstX+x,yy=dstY+y;
        if(xx<0||yy<0||xx>=CB_W||yy>=CB_H) continue;
        size_t src=(size_t)y*w+x;
        unsigned a=alpha[src];
        if(!a) continue;
        uint8_t *target=&cb_buffer()[(size_t)yy*FRONTBUFFER_ROW_STRIDE_BYTES+xx];
        if(a==255) *target=indices[src];
        else {
            unsigned br,bg,bb,fr,fg,fb;
            cb_palette_components(*target,&br,&bg,&bb);
            cb_palette_components(indices[src],&fr,&fg,&fb);
            unsigned rr=(a*fr+(255u-a)*br+127u)/255u;
            unsigned gg=(a*fg+(255u-a)*bg+127u)/255u;
            unsigned bbout=(a*fb+(255u-a)*bb+127u)/255u;
            *target=cb_nearest(rr,gg,bbout);
        }
    }
}
static void cb_stadium_resize(int dx,int dy,int dw,int dh,const uint8_t *src) {
    if(!_frontbufferBasePtr || !src) return;
    for(int y=0;y<dh;y++) for(int x=0;x<dw;x++) {
        cb_plot(dx+x,dy+y,src[(size_t)(y*CB_SH/dh)*CB_SW+x*CB_SW/dw]);
    }
}
/* Compact 13x13 pixel-art faces. Five expressions are computed from the
 * real 0..100 board/fan sentiment, not from static labels. */
static void cb_mood_face(int cx,int cy,unsigned mood) {
    unsigned tier=Expanded_FaceTier(mood);
    /* Five expressions, two red tiers, one yellow tier, two green tiers. */
    /* Bright AGA menu palette indices: red 154, yellow 15, green 243.
     * Original 10/3 are too dark under the active SWOS menu palette. */
    uint8_t face=tier<2?154:tier==2?15:243,outline=8;
    for(int dy=-6;dy<=6;dy++) for(int dx=-6;dx<=6;dx++) {
        int r2=dx*dx+dy*dy;
        if(r2<=36) cb_plot(cx+dx,cy+dy,r2>=26?outline:face);
    }
    cb_plot(cx-2,cy-2,outline);cb_plot(cx+2,cy-2,outline);
    if(tier==0) { /* deep frown */
        cb_plot(cx-3,cy+4,outline);cb_plot(cx-2,cy+2,outline);
        cb_plot(cx-1,cy+1,outline);cb_plot(cx,cy+1,outline);
        cb_plot(cx+1,cy+1,outline);cb_plot(cx+2,cy+2,outline);
        cb_plot(cx+3,cy+4,outline);
    } else if(tier==1) { /* worried */
        cb_plot(cx-3,cy+3,outline);cb_plot(cx-2,cy+2,outline);
        for(int dx=-1;dx<=1;dx++) cb_plot(cx+dx,cy+2,outline);
        cb_plot(cx+2,cy+2,outline);cb_plot(cx+3,cy+3,outline);
    } else if(tier==2) { /* neutral */
        for(int dx=-3;dx<=3;dx++) cb_plot(cx+dx,cy+3,outline);
    } else if(tier==3) { /* smile */
        cb_plot(cx-3,cy+2,outline);cb_plot(cx-2,cy+3,outline);
        for(int dx=-1;dx<=1;dx++) cb_plot(cx+dx,cy+3,outline);
        cb_plot(cx+2,cy+3,outline);cb_plot(cx+3,cy+2,outline);
    } else { /* wide grin */
        cb_plot(cx-3,cy+1,outline);cb_plot(cx+3,cy+1,outline);
        cb_plot(cx-2,cy+3,outline);cb_plot(cx+2,cy+3,outline);
        for(int dx=-1;dx<=1;dx++) cb_plot(cx+dx,cy+4,outline);
    }
}
static const uint8_t cb_pound[8]={0x06,0x09,0x08,0x1C,0x08,0x1F,0,0};
static const uint8_t cb_euro[8]={0x07,0x08,0x1E,0x08,0x1E,0x08,0x07,0};
static const uint8_t *cb_glyph(unsigned char c) {
    if(c==0x9C) return cb_pound;
    if(c==0x9D) return cb_euro;
    if(c>=32 && c<=126) return cb_glyphs[c-32];
    return cb_glyphs[63-32];
}
/* 0.10.8: render the business statistics with the actual original SWOS
 * sprite font.  The previous autogenerated 5x8 bitmap font had ambiguous
 * letters and made the important finance numbers hard to read.  All seven
 * upgrade hitboxes, stadium sprites and panel coordinates are unchanged. */
/* Use only safe printable characters. Business figures intentionally omit
 * currency prefixes; transfer finances elsewhere keep the original format. */
static void cb_safe_text(char *out,size_t cap,const char *src) {
    size_t n=0;
    if(!cap) return;
    while(src && *src && n+1<cap) {
        unsigned char c=(unsigned char)*src++;
        /* This dashboard deliberately shows figures without currency
         * prefixes; the actual SWOS balance and transfer currency are not
         * modified. */
        if(c==0x9D || c==0x9C) continue;
        out[n++]=(c>=32 && c<=126)?(char)c:'?';
    }
    out[n]=0;
}
static int cb_text_width(const char *s,int step) {
    char safe[100]; cb_safe_text(safe,sizeof safe,s);
    uint8_t *font=_charTables[0];
    if(font) return (int)GetTextWidth((uint8_t *)safe,font);
    return *safe ? (int)strlen(safe)*step-1 : 0;
}
static void cb_native(int x,int y,uint8_t color,const char *s,int align,int maxWidth) {
    uint8_t *font=_charTables[0];
    if(!font || !s || maxWidth<=0) return;
    char text[100];
    cb_safe_text(text,sizeof text,s);
    size_t n=strlen(text);
    while(n && GetTextWidth((uint8_t *)text,font)>(unsigned)maxWidth)
        text[--n]=0;
    if(!n) return;
    if(align<0) DrawMenuText((uint16_t)x,(uint16_t)y,color,(uint8_t *)text,font);
    else if(align>0) DrawMenuTextRightAligned((uint16_t)x,(uint16_t)y,color,(uint8_t *)text,font);
    else DrawMenuTextCentered((uint16_t)x,(uint16_t)y,color,(uint8_t *)text,font);
}
/* WEEK/YEAR uses the SAME original SWOS font as the rest of the screen.
 * Its 33x12 focus box is unchanged: this is only a typeface correction. */
static void cb_finance_toggle_label(int centerX,int y,uint8_t color,const char *s) {
    cb_native(centerX,y,color,s,0,29); /* 2px padding inside 33px box */
}
static void cb_text_step(int x,int y,uint8_t color,const char *str,int step) {
    (void)step;
    cb_native(x,y,color,str,-1,CB_W-x-2);
}
static void cb_text(int x,int y,uint8_t color,const char *s) {
    cb_native(x,y,color,s,-1,CB_W-x-2);
}
static void cb_center(int x,int y,uint8_t color,const char *s) {
    cb_native(x,y,color,s,0,2*(x<CB_W/2?x:CB_W-x)-4);
}
static void cb_center_narrow(int x,int y,uint8_t color,const char *s) {
    int maxWidth=2*(x<CB_W/2?x:CB_W-x)-4;
    if(y==159) maxWidth=42;            /* seven upgrade cards */
    else if(x==42 || x==278) maxWidth=68; /* board, stadium, fans */
    else if(x==29) maxWidth=45;       /* BACK */
    else if(x==263) maxWidth=82;      /* balance column */
    cb_native(x,y,color,s,0,maxWidth);
}
static void cb_right(int x,int y,uint8_t color,const char *s) {
    cb_native(x,y,color,s,1,x-2);
}
static void cb_amount(char *out,size_t cap,uint64_t value,int signedValue) {
    /* Comma-grouped figures with no currency prefix, in the original font. */
    char reverse[32];unsigned n=0;
    do {
        if(n && n%4==3) reverse[n++]=',';
        reverse[n++]=(char)('0'+value%10u);value/=10u;
    } while(value && n<sizeof reverse-2);
    size_t pos=0;
    if(signedValue<0 && pos+1<cap) out[pos++]='-';
    while(n && pos+1<cap) out[pos++]=reverse[--n];
    out[pos]=0;
}
static void cb_compact(char *out,size_t cap,uint64_t value,int sign) {
    char n[24];
    if(value>=10000000u) snprintf(n,sizeof n,"%lluM",(unsigned long long)((value+500000)/1000000));
    else if(value>=1000000u) snprintf(n,sizeof n,"%llu.%01lluM",(unsigned long long)(value/1000000),
                                     (unsigned long long)((value%1000000)/100000));
    else if(value>=100000u) snprintf(n,sizeof n,"%lluK",(unsigned long long)((value+500)/1000));
    else if(value>=10000u) snprintf(n,sizeof n,"%llu.%01lluK",(unsigned long long)(value/1000),
                                    (unsigned long long)((value%1000)/100));
    else snprintf(n,sizeof n,"%llu",(unsigned long long)value);
    snprintf(out,cap,"%s%s",sign<0?"-":sign>0?"+":"",n);
}
static void cb_box_outline(int x,int y,int w,int h,uint8_t color) {
    rect(x,y,w,1,color);rect(x,y+h-1,w,1,color);
    rect(x,y,1,h,color);rect(x+w-1,y,1,h,color);
}
/* The MAINTENANCE caption is 11 characters and would overlap its amount
 * when drawn with the full-size SWOS font in the existing 94px finance box.
 * Draw it in a legible 4x5 pixel font, without moving values or changing
 * the box, so all eleven characters fit within the same panel. */
static void cb_maintenance_label(int x,int y,uint8_t color) {
    static const uint8_t glyph[11][5]={
        {9,15,15,9,9},  /* M */
        {6,9,15,9,9},   /* A */
        {15,6,6,6,15},  /* I */
        {9,13,11,9,9},  /* N */
        {15,6,6,6,6},  /* T */
        {15,8,14,8,15},/* E */
        {9,13,11,9,9}, /* N */
        {6,9,15,9,9},  /* A */
        {9,13,11,9,9}, /* N */
        {7,8,8,8,7},   /* C */
        {15,8,14,8,15}/* E */
    };
    for(int i=0;i<11;i++)
        for(int row=0;row<5;row++)
            for(int col=0;col<4;col++)
                if(glyph[i][row] & (8u>>col))
                    cb_plot(x+i*5+col,y+row+1,color);
}
static int cb_staff_hover_active(void) {
    /* The original STAFF / WEEK breakdown now belongs to WAGES (12).
     * Leaving WAGES closes it; returning never auto-opens the popup. */
    Menu *menu=(Menu *)_currentMenu;
    int focused=menu && menu->selectedEntry &&
                menu->selectedEntry->ordinal==12;
    if (!focused) {
        if (_expandedBusinessStaffPopupMode==1)
            _expandedBusinessStaffPopupMode=2;
        return 0;
    }
    return _expandedBusinessStaffPopupMode==1;
}
static int cb_maintenance_hover_active(void) {
    /* MAINTENANCE (11) has a separate, X-only popup with the same rules. */
    Menu *menu=(Menu *)_currentMenu;
    int focused=menu && menu->selectedEntry &&
                menu->selectedEntry->ordinal==11;
    if (!focused) {
        if (_expandedBusinessMaintenancePopupMode==1)
            _expandedBusinessMaintenancePopupMode=2;
        return 0;
    }
    return _expandedBusinessMaintenancePopupMode==1;
}
static int cb_travel_hover_active(void) {
    Menu *menu=(Menu *)_currentMenu;
    int focused=menu && menu->selectedEntry &&
                menu->selectedEntry->ordinal==13;
    if(!focused) {
        if(_expandedBusinessTravelPopupMode==1)
            _expandedBusinessTravelPopupMode=2;
        return 0;
    }
    return _expandedBusinessTravelPopupMode==1;
}
/* Same source for the finance TRAVEL row and its detail popup.
 * The weekly figure is zero after a home match, from the existing
 * Expanded_Economy travel charge logic. YEAR shows the season total. */
static uint64_t cb_travel_display_cost(void) {
    return _expandedFinanceSeasonView?_expandedTravelSeason:_expandedTravelLastWeek;
}
/* One authoritative amount per expense row, shared by the finance tile and
 * the matching popup TOTAL. This prevents discrepancies in WEEK/YEAR modes. */
static uint64_t cb_wages_display_cost(void) {
    extern int32_t _weeklyPlayerWages;
    if (!_expandedFinanceSeasonView)
        return (uint64_t)nonneg(_weeklyPlayerWages)+employee_wages_weekly();
    uint64_t paidEmployees =
        _expandedStaffSeason>=_expandedStadiumMaintSeason?
        _expandedStaffSeason-_expandedStadiumMaintSeason:0u;
    return (uint64_t)nonneg(_playerWagesBill)+paidEmployees+
           _expandedManagerPaidSeason;
}
static uint64_t cb_maintenance_display_cost(void) {
    return _expandedFinanceSeasonView?
        (uint64_t)_expandedAdminPaidSeason+_expandedStadiumMaintSeason:
        maintenance_weekly();
}
static void cb_staff_popup(void) {
    if(!cb_staff_hover_active()) return;
    extern int32_t _weeklyPlayerWages;
    const uint8_t white=2,gold=15;
    const int px=82,py=104,pw=151,ph=62;
    const int leftName=86,leftAmount=149,rightName=158,rightAmount=228;
    char money[48];
    rect(px,py,pw,ph,40);cb_box_outline(px,py,pw,ph,204);
    rect(px+1,py+1,pw-2,11,46);
    cb_native(px+pw/2,py+4,gold,
              _expandedFinanceSeasonView?"WAGES / YEAR":"WAGES / WEEK",0,pw-8);
    if (_expandedFinanceSeasonView) {
        /* No historic per-facility weekly ledger exists: report only paid
         * categories that ARE saved, instead of fabricating a breakdown at
         * today's facility levels. YEAR total matches the outside WAGES row. */
        uint64_t players=nonneg(_playerWagesBill);
        uint64_t employees=
            (_expandedStaffSeason>=_expandedStadiumMaintSeason?
             _expandedStaffSeason-_expandedStadiumMaintSeason:0u)+
            _expandedManagerPaidSeason;
        cb_native(leftName,py+14,white,"PLAYERS",-1,leftAmount-leftName-3);
        cb_compact(money,sizeof money,players,0);
        cb_native(leftAmount,py+14,gold,money,1,24);
        cb_native(rightName,py+14,white,"STAFF",-1,rightAmount-rightName-3);
        cb_compact(money,sizeof money,employees,0);
        cb_native(rightAmount,py+14,gold,money,1,24);
    } else {
        /* The detailed weekly breakdown includes all employee groups,
         * bus/transport staff, manager AND players. Sum of every visible
         * amount is exactly the external WAGES figure. */
        static const char *const sn[9]={
            "FITNESS","MANAGER","MEDICAL","OFFICE",
            "TRAINING","SCOUTS","YOUTH","TRAVEL","PLAYERS"};
        uint64_t amounts[9]={
            Expanded_StaffWeekly(4,_expandedFacilityLevels[4]),
            Expanded_ManagerWeeklyCost(),
            Expanded_StaffWeekly(6,_expandedFacilityLevels[6]),
            Expanded_StaffWeekly(3,_expandedFacilityLevels[3]),
            Expanded_StaffWeekly(1,_expandedFacilityLevels[1]),
            Expanded_StaffWeekly(5,_expandedFacilityLevels[5]),
            Expanded_StaffWeekly(7,_expandedFacilityLevels[7]),
            Expanded_StaffWeekly(2,_expandedFacilityLevels[2]),
            (uint64_t)nonneg(_weeklyPlayerWages)
        };
        for(unsigned i=0;i<9;i++) {
            int right=i>=4u && i<8u;
            /* The former blank row on the left now shows PLAYERS.
             * TOTAL remains in its old bottom-right position. */
            int yy=py+14+(int)(right?i-4u:i>=8u?4u:i)*8;
            int nameX=right?rightName:leftName;
            int amountX=right?rightAmount:leftAmount;
            cb_native(nameX,yy,white,sn[i],-1,amountX-nameX-3);
            cb_compact(money,sizeof money,amounts[i],0);
            cb_native(amountX,yy,gold,money,1,24);
        }
    }
    cb_native(rightName,py+54,gold,"TOTAL",-1,rightAmount-rightName-3);
    cb_compact(money,sizeof money,cb_wages_display_cost(),0);
    cb_native(rightAmount,py+54,gold,money,1,24);
}
static void cb_maintenance_popup(void) {
    if(!cb_maintenance_hover_active()) return;
    const uint8_t white=2,gold=15;
    const int px=82,py=104,pw=151,ph=38;
    const int leftName=86,leftAmount=149,rightName=158,rightAmount=228;
    const uint64_t admin=_expandedFinanceSeasonView?
                         _expandedAdminPaidSeason:Expanded_AdministrationWeeklyCost();
    const uint64_t stadium=_expandedFinanceSeasonView?
            _expandedStadiumMaintSeason:Expanded_StaffWeekly(0,_expandedFacilityLevels[0]);
    char money[48];
    rect(px,py,pw,ph,40);cb_box_outline(px,py,pw,ph,204);
    rect(px+1,py+1,pw-2,11,46);
    cb_native(px+pw/2,py+4,gold,
              _expandedFinanceSeasonView?"MAINTENANCE / YEAR":"MAINTENANCE / WEEK",
              0,pw-8);
    cb_native(leftName,py+14,white,"ADMIN",-1,leftAmount-leftName-3);
    cb_compact(money,sizeof money,admin,0);
    cb_native(leftAmount,py+14,gold,money,1,24);
    cb_native(rightName,py+14,white,"STADIUM",-1,rightAmount-rightName-3);
    cb_compact(money,sizeof money,stadium,0);
    cb_native(rightAmount,py+14,gold,money,1,24);
    cb_native(rightName,py+22,gold,"TOTAL",-1,rightAmount-rightName-3);
    cb_compact(money,sizeof money,cb_maintenance_display_cost(),0);
    cb_native(rightAmount,py+22,gold,money,1,24);
}
/* Matching blue/cyan popup and font, with the same first-column text
 * baseline and gold value color as STAFF and MAINTENANCE. */
static void cb_travel_popup(void) {
    if(!cb_travel_hover_active()) return;
    const int px=82,py=104,pw=151,ph=38;
    const int leftName=86,leftAmount=149;
    const uint8_t white=2,gold=15;
    char money[48];
    rect(px,py,pw,ph,40);cb_box_outline(px,py,pw,ph,204);
    rect(px+1,py+1,pw-2,11,46);
    cb_native(px+pw/2,py+4,gold,
              _expandedFinanceSeasonView?"TRAVEL / YEAR":"TRAVEL / WEEK",0,pw-8);
    cb_native(leftName,py+14,white,"COSTS",-1,leftAmount-leftName-3);
    cb_compact(money,sizeof money,cb_travel_display_cost(),0);
    cb_native(leftAmount,py+14,gold,money,1,24);
}
static void cb_business_popups(void) {
    cb_staff_popup();
    cb_maintenance_popup();
    cb_travel_popup();
}
/* Paint the approved static BMP, then draw every changing value in SWOS's
 * real font. The five stadium sprites, finance bookkeeping, popups and mood
 * expressions are the existing game-owned systems. */
static int cb_draw_approved(void) {
    if(!cb_use_approved) return 0;
    rect(0,0,CB_W,CB_H,0);  /* alpha outside panels = screen background */
    cb_alpha_bmp(0,0,CB_W,CB_H,cb_pixels_business,cb_alpha_business);
    cb_alpha_bmp(9,6,70,14,cb_pixels_hint,cb_alpha_hint);
    unsigned stadium=_expandedFacilityLevels[0];
    if(stadium<1 || stadium>5) stadium=1;
    cb_stadium_resize(116,66,88,50,cb_stadium[stadium-1]);
    const uint8_t white=2,gold=15;
    char t[100],money[48];
    cb_native(160,8,gold,"BUSINESS",0,110);
    Expanded_FormatCurrentCareerDate(t,sizeof t);
    cb_native(277,9,white,strlen(t)>4?t+4:t,0,74);
    cb_mood_face(18,43,_expandedBoardMood);
    cb_native(58,34,white,"BOARD",0,51);
    snprintf(t,sizeof t,"%u%%",(unsigned)_expandedBoardMood);
    cb_native(58,45,gold,t,0,51);
    cb_native(174,34,white,"SUPPORTERS",0,76);
    cb_amount(t,sizeof t,_expandedSupporters,0);
    cb_native(174,45,gold,t,0,76);
    cb_mood_face(233,43,_expandedFanMood);
    cb_native(273,34,white,"FANS",0,51);
    snprintf(t,sizeof t,"%u%%",(unsigned)_expandedFanMood);
    cb_native(273,45,gold,t,0,51);
    /* Ordinals remain tied to the same facilities after rearrangement. */
    static const struct {uint8_t facility;const char *text;int x,y;} facilities[]={
        {4,"FITNESS",37,67},{6,"MEDICAL",37,91},
        {3,"OFFICES",37,115},{5,"SCOUTS",37,139},
        {1,"TRAINING",257,67},{2,"TRAVEL",257,91},{7,"YOUTH",257,115}
    };
    for(unsigned i=0;i<sizeof(facilities)/sizeof(facilities[0]);i++) {
        unsigned level=_expandedFacilityLevels[facilities[i].facility];
        if(level<1 || level>5) level=1;
        cb_native(facilities[i].x,facilities[i].y,white,facilities[i].text,-1,54);
        snprintf(t,sizeof t,"LV %u",level);
        cb_native(facilities[i].x,facilities[i].y+9,gold,t,-1,52);
    }
    cb_native(283,142,white,"UPGRADE",0,59);
    cb_native(283,153,gold,"STADIUM",0,59);
    static const char *const stadiumNames[]={
        "SMALL GROUND","LOCAL STADIUM","CITY STADIUM",
        "NATIONAL ARENA","WORLD ARENA"};
    cb_native(161,124,white,stadiumNames[stadium-1],0,109);
    cb_amount(money,sizeof money,s_capacity[stadium-1],0);
    snprintf(t,sizeof t,"%s SEATS",money);
    cb_native(161,134,gold,t,0,109);
    snprintf(t,sizeof t,"LEVEL %u / 5",stadium);
    cb_native(161,144,white,t,0,109);
    if(stadium==5) cb_native(161,154,gold,"MAXIMUM LEVEL",0,109);
    else {
        cb_amount(money,sizeof money,facility_cost(0),0);
        snprintf(t,sizeof t,"COST %s",money);
        cb_native(161,154,gold,t,0,109);
    }
    unsigned week=Expanded_FinanceWeek(_lastFinancialWeekIndex,_careerJobOfferPhaseBias);
    snprintf(t,sizeof t,"FINANCES / %s %02u",
             _expandedFinanceSeasonView?"YEAR":"WEEK",week);
    cb_native(13,173,white,t,-1,206);
    cb_native(246,174,_expandedFinanceSeasonView?white:gold,"WEEK",0,34);
    cb_native(289,174,_expandedFinanceSeasonView?gold:white,"YEAR",0,34);
    /* Active view and focus have distinct highlights, both runtime. */
    rect(_expandedFinanceSeasonView?271:229,183,35,1,15);
    cb_native(80,190,white,"INCOME",0,143);
    cb_native(236,190,white,"EXPENSES",0,142);
    uint64_t gate=nonneg(_gateReceipts)+nonneg(_competitionBonuses);
    uint64_t sponsor=_expandedFinanceSeasonView?_expandedSponsorPaidSeason:
        (_expandedSponsorState?_expandedShirtSponsor/52u:0u);
    uint64_t tv=_expandedFinanceSeasonView?_expandedTvPaidSeason:
        (_expandedTvState?_expandedTvRights/52u:0u);
    uint64_t wages=cb_wages_display_cost();
    uint64_t travel=cb_travel_display_cost();
    uint64_t maint=cb_maintenance_display_cost();
    uint64_t gateShown=_expandedFinanceSeasonView?gate:
        gate/(_seasonWeeksDeducted?_seasonWeeksDeducted:1u);
    const uint64_t income=sponsor+tv+gateShown;
    const uint64_t expense=wages+travel+maint;
    const uint64_t amountsLeft[]={sponsor,tv,gateShown,income};
    const uint64_t amountsRight[]={wages,travel,maint,expense};
    static const char *const labelsLeft[]={"SPONSOR","TV","GATE","INCOME"};
    static const char *const labelsRight[]={"WAGES","TRAVEL","MAINTENANCE","TOTAL"};
    for(unsigned i=0;i<4;i++) {
        int y=201+(int)i*11;
        uint8_t color=i==3?gold:white;
        cb_native(12,y,color,labelsLeft[i],-1,62);
        cb_compact(money,sizeof money,amountsLeft[i],0);
        cb_native(154,y,gold,money,1,60);
        if(i==2) cb_maintenance_label(166,y,color);
        else cb_native(166,y,color,labelsRight[i],-1,73);
        cb_compact(money,sizeof money,amountsRight[i],0);
        cb_native(308,y,gold,money,1,61);
    }
    int64_t balance=_newBalance;
    cb_native(14,245,white,"BUDGET",-1,45);
    cb_compact(money,sizeof money,(uint64_t)(balance<0?-balance:balance),
               balance<0?-1:0);
    cb_native(109,245,gold,money,1,53);
    extern int32_t _weeklyPlayerWages;
    uint64_t forecast=(uint64_t)nonneg(_weeklyPlayerWages)+employee_wages_weekly()+
        maintenance_weekly()+_expandedTravelLastWeek;
    cb_native(116,245,white,"WEEK",-1,26);
    cb_compact(money,sizeof money,forecast,-1);
    cb_native(210,245,gold,money,1,57);
    cb_native(220,245,white,"YEAR",-1,28);
    cb_compact(money,sizeof money,Expanded_AnnualExpenses(forecast),-1);
    cb_native(308,245,gold,money,1,57);
    cb_business_popups();
    return 1;
}
static int cb_draw_selection(void) {
    if (!cb_load_assets()) return 0;
    Menu *menu=(Menu *)_currentMenu;
    if (!menu || !menu->selectedEntry) {cb_business_popups();return 1;}
    if(cb_use_approved) {
        MenuEntry *entry=menu->selectedEntry;
        int x=entry->x,y=entry->y,w=entry->dwWidth,h=entry->dwHeight;
        if(w>3 && h>3 && x>=0 && y>=0 && x+w<=CB_W && y+h<=CB_H) {
            cb_box_outline(x,y,w,h,15);
            cb_box_outline(x+1,y+1,w-2,h-2,6);
        }
        cb_business_popups();
        return 1;
    }
    unsigned ordinal=menu->selectedEntry->ordinal;
    int x,y,w,h;
    if(ordinal==9) {x=168;y=187;w=33;h=12;}
    else if(ordinal==11) {x=111;y=222;w=94;h=12;}
    else if(ordinal==12) {x=111;y=198;w=94;h=12;}
    else if(ordinal==13) {x=111;y=210;w=94;h=12;}
    else if(ordinal==1) {x=243;y=108;w=70;h=18;}
    else if(ordinal==10) {x=5;y=3;w=47;h=17;}
    else if(ordinal>=2 && ordinal<=8) {
        static const uint8_t cardByOrdinal[9]={0,0,1,3,5,0,2,4,6};
        x=5+44*cardByOrdinal[ordinal];y=133;w=43;h=48;
    } else {cb_business_popups();return 1;}
    cb_box_outline(x,y,w,h,15);
    cb_box_outline(x+1,y+1,w-2,h-2,6);
    cb_business_popups(); /* active popup stays above the focus outline */
    return 1;
}
static int cb_draw_full(void) {
    if (!cb_load_assets()) return 0;
    if(cb_use_approved) return cb_draw_approved();
    cb_blit(0,0,CB_W,CB_H,cb_bg);
    unsigned level=_expandedFacilityLevels[0];
    if(level<1 || level>5) level=1;
    /* Stadium artwork is selected from the club's real infrastructure level. */
    cb_blit(83,33,CB_SW,CB_SH,cb_stadium[level-1]);
    char t[100],money[48];
    const uint8_t gold=15,white=2;
    cb_center_narrow(160,8,white,"CLUB BUSINESS");
    cb_center_narrow(29,8,white,"< BACK");
    Expanded_FormatCurrentCareerDate(t,sizeof t);
    /* Short date fits the top-right plaque. */
    cb_center_narrow(278,8,gold,strlen(t)>4?t+4:t);
    /* BOARD: only the actual approval percentage and changing face. */
    cb_center(42,28,white,"BOARD");
    snprintf(t,sizeof t,"%u%%",(unsigned)_expandedBoardMood);
    cb_center_narrow(42,40,gold,t);
    cb_mood_face(42,62,_expandedBoardMood);
    /* FANS: happiness, expression and real supporter count; each occupies
     * its own line so the crowd art and values never overlap. */
    cb_center(278,28,white,"FANS");
    snprintf(t,sizeof t,"%u%%",(unsigned)_expandedFanMood);
    cb_center_narrow(278,40,gold,t);
    cb_mood_face(278,57,_expandedFanMood);
    cb_amount(t,sizeof t,_expandedSupporters,0);
    cb_center_narrow(278,71,white,t);
    cb_center(42,87,white,"STADIUM");
    static const char *const names[5]={"SMALL GROUND","LOCAL STAD.","CITY STAD.","NATL ARENA","WORLD ARENA"};
    cb_center_narrow(42,99,gold,names[level-1]);
    snprintf(t,sizeof t,"%lu SEATS",(unsigned long)s_capacity[level-1]);
    cb_center_narrow(42,109,white,t);
    for(unsigned i=0;i<level;i++) rect(11+i*13,119,9,6,15);
    cb_center_narrow(278,87,white,"COSTS");
    if(level==5) cb_center_narrow(278,99,gold,"MAX LEVEL");
    else { cb_compact(money,sizeof money,facility_cost(0),0);
           cb_center_narrow(278,99,gold,money); }
    cb_center_narrow(278,114,white,level==5?"MAXIMUM":"UPGRADE");
    static const char *const captions[7]={"FITNESS","TRAIN","SCOUT","TRAVEL","MEDICAL","OFFICE","YOUTH"};
    static const unsigned facilityIndex[7]={4,1,5,2,6,3,7};
    for(unsigned card=0;card<7;card++) {
        int x=5+(int)card*44;
        unsigned lv=_expandedFacilityLevels[facilityIndex[card]];
        if(lv>5) lv=5;
        cb_center_narrow(x+21,159,white,captions[card]);
        for(unsigned j=0;j<lv;j++) rect(x+4+j*7,171,6,6,15);
    }
    /* Week: current wages + club overhead and staff, with travel charged
     * only for the most recently played AWAY match. Season: booked totals.
     * The native weekly running cost is overhead, NOT travel. */
    uint64_t gate=nonneg(_gateReceipts)+nonneg(_competitionBonuses);
    extern int32_t _weeklyPlayerWages;
    uint64_t weeklyPlayerWages=nonneg(_weeklyPlayerWages);
    uint64_t weeklyEmployeeWages=employee_wages_weekly();
    uint64_t weeklyMaintenance=maintenance_weekly();
    uint64_t weeklyTravel=_expandedTravelLastWeek;
    uint64_t sponsor=_expandedFinanceSeasonView?_expandedSponsorPaidSeason:
                     (_expandedSponsorState?_expandedShirtSponsor/52u:0u);
    uint64_t tv=_expandedFinanceSeasonView?_expandedTvPaidSeason:
                (_expandedTvState?_expandedTvRights/52u:0u);
    /* Share the EXACT row totals with their respective popup totals.
     * WAGES includes players + employees; MAINTENANCE is admin + stadium.
     * TRAVEL is only away-match costs, not bus staff salaries. */
    uint64_t wages=cb_wages_display_cost();
    uint64_t travel=cb_travel_display_cost();
    uint64_t maintenance=cb_maintenance_display_cost();
    uint64_t gateDisplay=_expandedFinanceSeasonView?gate:
                         gate/(_seasonWeeksDeducted?_seasonWeeksDeducted:1u);
    uint64_t income=sponsor+tv+gateDisplay,expense=wages+travel+maintenance;
    unsigned week=Expanded_FinanceWeek(_lastFinancialWeekIndex,_careerJobOfferPhaseBias);
    snprintf(t,sizeof t,"FINANCES / %s %02u",_expandedFinanceSeasonView?"YEAR":"WEEK",week);
    cb_text(9,189,white,t);
    /* 33x12, 2px below the frame top and above the divider. Even when
     * focused the button never overlaps the title strip's outer border. */
    rect(168,187,33,12,42);cb_box_outline(168,187,33,12,204);
    cb_finance_toggle_label(184,189,gold,_expandedFinanceSeasonView?"WEEK":"YEAR");
    cb_center(264,189,white,"BALANCE");
    static const char *const leftLabel[4]={"SPONSOR","TV","GATE","INCOME"};
    static const char *const rightLabel[4]={"WAGES","TRAVEL","MAINTENANCE","TOTAL"};
    uint64_t lv[4]={sponsor,tv,gateDisplay,income};
    uint64_t rv[4]={wages,travel,maintenance,expense};
    /* Identical cyan-bordered, blue-filled finance focus rows. Paint
     * before the white text so the figures remain fully legible. */
    rect(113,200,90,8,42);  /* WAGES */
    rect(113,212,90,8,42);  /* TRAVEL */
    rect(113,224,90,8,42);  /* MAINTENANCE */
    for(unsigned i=0;i<4;i++) {
        int yy=201+(int)i*12;
        cb_text_step(10,yy,i==3?gold:white,leftLabel[i],5);
        cb_compact(money,sizeof money,lv[i],0);
        cb_text_step(101-cb_text_width(money,5),yy,i==3?gold:white,money,5);
        if(i==2) cb_maintenance_label(115,yy,white);
        else cb_text_step(115,yy,i==3?10:white,rightLabel[i],5);
        cb_compact(money,sizeof money,rv[i],0);
        cb_text_step(201-cb_text_width(money,5),yy,i==3?10:white,money,5);
    }
    /* Permanent outlines sit 1px inside the selected 94x12 frames. */
    cb_box_outline(112,199,92,10,204);  /* WAGES */
    cb_box_outline(112,211,92,10,204);  /* TRAVEL */
    cb_box_outline(112,223,92,10,204);  /* MAINTENANCE */
    int64_t balance=_newBalance;
    cb_amount(money,sizeof money,(uint64_t)(balance<0?-balance:balance),balance<0?-1:0);
    cb_center_narrow(263,206,gold,money);
    /* Forecast, NOT an extrapolation of an already accumulated season.
     * Each displayed figure is the current weekly expense multiplied by
     * 4 or 52.  A home match contributes zero to weekly travel. */
    uint64_t projected=weeklyPlayerWages+weeklyEmployeeWages+
                       weeklyMaintenance+weeklyTravel;
    cb_compact(money,sizeof money,projected*4u,-1);
    snprintf(t,sizeof t,"MONTH %s",money); cb_center_narrow(263,225,white,t);
    cb_compact(money,sizeof money,Expanded_AnnualExpenses(projected),-1);
    snprintf(t,sizeof t,"YEAR %s",money); cb_center_narrow(263,237,white,t);
    cb_business_popups();
    return 1;
}
#else
static int cb_draw_full(void) {return 0;}
static int cb_draw_selection(void) {return 0;}
#endif

void Expanded_ClubOverviewDraw(void) {
    ensure_club();
    if (cb_draw_full()) return;
    unsigned lv=_expandedFacilityLevels[0];
    if(lv<1 || lv>5) lv=1;
    unsigned char c=Expanded_CurrencyGlyph();
    char t[100];
    unsigned crowd=_expandedSupporters;
    rect(12,23,49,39,0); rect(14,25,45,35,8);
    label(36,29,7,"BOARD");
    snprintf(t,sizeof t,"%u%%",(unsigned)_expandedBoardMood);label(36,39,7,t);
    label(36,49,_expandedBoardMood>=50?3:2,_expandedBoardMood>=50?":-)":":-(");
    rect(259,23,51,39,0); rect(261,25,47,35,8);
    label(284,29,7,"FANS");
    snprintf(t,sizeof t,"%u",crowd);label(284,39,3,t);
    label(284,49,_expandedFanMood>=50?3:2,_expandedFanMood>=50?":-)":":-(");
    draw_stadium(lv);
    snprintf(t,sizeof t,"%s / %lu SEATS",s_levelName[lv-1],(unsigned long)s_capacity[lv-1]);
    label(160,72,7,t);
    label(160,84,7,"SELECT A FACILITY TO UPGRADE");
    uint32_t sponsors=_expandedShirtSponsor+_expandedStadiumSponsor;
    uint32_t income=sponsors+_expandedTvRights+nonneg(_gateReceipts)+nonneg(_competitionBonuses);
    uint32_t expense=nonneg(_playerWagesBill)+nonneg(_generalRunningCosts);
    /* Facility captions end near y=146. BACK is now beside the date,
     * and the horizontal separator stops before the clickable button. */
    rect(20,151,220,1,7);
    Expanded_FormatCurrentCareerDate(t,sizeof t);
    label(160,154,2,t);
    snprintf(t,sizeof t,"WEEKLY: +%c%lu / -%c%lu",c,(unsigned long)(income/52),
             c,(unsigned long)(expense/52));
    label(160,165,7,t);
    label(82,178,7,"INCOME"); label(238,178,7,"EXPENSES");
    snprintf(t,sizeof t,"SPONSOR %c%lu",c,(unsigned long)(sponsors/12)); label(84,189,7,t);
    snprintf(t,sizeof t,"WAGES %c%lu",c,(unsigned long)(nonneg(_playerWagesBill)/12)); label(237,189,7,t);
    snprintf(t,sizeof t,"TV %c%lu",c,(unsigned long)(_expandedTvRights/12)); label(84,200,7,t);
    { extern int32_t _weeklyRunningCosts;
      snprintf(t,sizeof t,"STAFF %c%lu",c,(unsigned long)(Expanded_FacilityWeeklyTotal()+nonneg(_weeklyRunningCosts)));
      label(237,200,7,t); }
    snprintf(t,sizeof t,"GATE/PRIZE %c%lu",c,(unsigned long)((nonneg(_gateReceipts)+nonneg(_competitionBonuses))/12));label(84,211,7,t);
    snprintf(t,sizeof t,"MONTHLY: +%c%lu / -%c%lu",c,(unsigned long)(income/12),c,(unsigned long)(expense/12));
    label(160,222,7,t);
    snprintf(t,sizeof t,"ANNUAL: +%c%lu / -%c%lu",c,(unsigned long)income,c,(unsigned long)expense);
    label(160,233,7,t);
    snprintf(t,sizeof t,"BALANCE %c%ld",c,(long)_newBalance);label(160,244,2,t);
}


/* SWOS Expanded 0.10.5: the other three approved pixel-art menu screens.
 * Real packed menu callbacks, navigation and editable buffers remain untouched.
 * Only screen painting and clickable geometry change. */
#ifdef SWOS_SDL_BUILD
extern uint8_t _swosMainMenu[], _careerMenu[], _contestMenu[],_expandedClubOfferMenu[];
extern int Expanded_NominalMenuMode(void);
extern void Expanded_NominalMenuPrepare(void);
extern const char *Expanded_NominalClubName(void),*Expanded_NominalCountryName(void);
extern const char *Expanded_NominalPlayerName(unsigned);
extern unsigned Expanded_NominalSquadCount(void),Expanded_NominalSquadOffset(void);
extern uint8_t _managementRecordMenu[],_squadMenu[];
extern uint8_t _seasonInformationsArray[];
extern uint16_t _currentSeasonNumber;
extern uint32_t _expandedAnnualSalary,_expandedCareerEarnings;
extern uint8_t _managerNameBuffer[];
extern void *_countriesTable[];
extern const char *Expanded_RegionForCountry(uint8_t country);
extern int Expanded_UnemployedRecordIsEmpty(void);
extern uint8_t _chairmanMemosMenu[], _expandedSackedMenu[];
extern volatile uint16_t _currentMessage;
extern uint8_t _managerSurnameBuffer[];
extern uint8_t _careerTeam[];
extern uint32_t Expanded_OfferBaseWeekly(void),Expanded_OfferDemandWeekly(void);
extern unsigned Expanded_OfferRejections(void),Expanded_OfferDivision(void);
extern const char *Expanded_OfferRegion(void),*Expanded_OfferClub(void),
                  *Expanded_OfferCountry(void),*Expanded_OfferStatus(void);
extern uintptr_t _currentMenuPtr;
extern uint8_t *Expanded_UnemployedCalendarPointer(void);
extern uint8_t _managerSexBuffer[], _managerNameBuffer[], _managerSurnameBuffer[];
extern char _expandedAgeText[], _expandedManagerFameText[];
extern uint16_t _coachOrPlayer;
static uint8_t ui_title[CB_W*CB_H],ui_career[CB_W*CB_H],
               ui_calendar[CB_W*CB_H],ui_unemployed[CB_W*CB_H],ui_offer[CB_W*CB_H],
               ui_welcome[CB_W*CB_H],ui_sacked[CB_W*CB_H],
               ui_record[CB_W*CB_H],ui_squad[CB_W*CB_H];
static int ui_state=0;
/* The contest panel is drawn to the number of available fixtures.  The
 * underlying art contains only the pitch, not a permanently tall box. */
static unsigned ui_fixture_rows_drawn=0;
static unsigned ui_fixture_count(void);
static void ui_draw_fixture_panel(unsigned requested);
static void ui_fixture_finish_panel(void);
static void ui_render_merged_calendar(void);
static int ui_load(void) {
    if(ui_state) return ui_state>0;
    if(!cb_read_file("data/expanded/expanded_title_bg.raw",ui_title,sizeof ui_title) ||
       !cb_read_file("data/expanded/expanded_career_bg.raw",ui_career,sizeof ui_career) ||
       !cb_read_file("data/expanded/expanded_calendar_bg.raw",ui_calendar,sizeof ui_calendar) ||
       !cb_read_file("data/expanded/expanded_unemployed_bg.raw",ui_unemployed,sizeof ui_unemployed) ||
       !cb_read_file("data/expanded/expanded_offer_bg.raw",ui_offer,sizeof ui_offer) ||
       !cb_read_file("data/expanded/expanded_welcome_bg.raw",ui_welcome,sizeof ui_welcome) ||
       !cb_read_file("data/expanded/expanded_sacked_popup.raw",ui_sacked,sizeof ui_sacked) ||
       !cb_read_file("data/expanded/expanded_record_bg.raw",ui_record,sizeof ui_record) ||
       !cb_read_file("data/expanded/expanded_squad_bg.raw",ui_squad,sizeof ui_squad)) {
        fprintf(stderr,"[expanded-ui] art missing: keeping original SWOS menus\n");
        ui_state=-1;return 0;
    }
    ui_state=1;return 1;
}
int Expanded_UI_EnsureArt(void){return ui_load();}
static int ui_kind(void) {
    if(_currentMenuPtr==(uintptr_t)_chairmanMemosMenu && _currentMessage==19) return 5;
    if(_currentMenuPtr==(uintptr_t)_expandedSackedMenu) return 6;
    if(_currentMenuPtr==(uintptr_t)_managementRecordMenu) return 7;
    if(_currentMenuPtr==(uintptr_t)_squadMenu) return 8;
    if(_currentMenuPtr==(uintptr_t)_expandedClubOfferMenu) return 4;
    if(_currentMenuPtr==(uintptr_t)_swosMainMenu) return 1;
    if(_currentMenuPtr==(uintptr_t)_careerMenu) return 2;
    if(_currentMenuPtr==(uintptr_t)_contestMenu ||
       _currentMenuPtr==(uintptr_t)Expanded_UnemployedCalendarPointer()) return 3;
    return 0;
}
/* 0.10.7: compact native-font menu geometry.  All packed callbacks, live
 * captions and original conditional entries remain owned by SWOS. */
static void ui_move(unsigned ordinal,int x,int y,int w,int h) {
    Menu *m=(Menu *)_currentMenu;
    if(!m || ordinal>=m->numEntries) return;
    MenuEntry *e=&_menuEntries[ordinal];
    e->x=x;e->y=y;e->dwWidth=w;e->dwHeight=h;
}
static const char *const ui_main_labels[16]={
    "TACTICS", "CUSTOM TEAM", "HIGHLIGHTS", "OPTIONS",
    "HALL OF FAME", "FRIENDLY", "DIY COMP", "PRESET COMP",
    "SEASON", "CAREER", "CONTINUE", "SAVE GAME",
    "LOAD OLD COMP", "MULTIPLAYER", "CREDITS", "HALL OF FAME"
};
static void ui_main_prepare(void) {
    Menu *m=(Menu *)_currentMenu;
    if(!m || m->numEntries<17) return;
    /* No duplicated/cropped original title sprite; approved logo is in art. */
    _menuEntries[0].background=NO_BACKGROUND;
    _menuEntries[0].content=NO_FOREGROUND;
    _menuEntries[16].isInvisible=1; /* legacy duplicate Hall of Fame */
    unsigned order[16],n=0;
    for(unsigned i=1;i<=16 && i<m->numEntries;i++)
        if(!_menuEntries[i].isInvisible) order[n++]=i;
    /* Readable 99x11 buttons, bottom-anchored even with all 15 actions.
     * All original packed callbacks and conditional visibility remain intact. */
    int top=255-(int)n*11;
    for(unsigned i=0;i<n;i++) {
        unsigned ordinal=order[i];
        MenuEntry *e=&_menuEntries[ordinal];
        ui_move(ordinal,219,top+(int)i*11,99,11);
        e->background=NO_BACKGROUND;
        e->content=NO_FOREGROUND;
        e->leftEntry=e->rightEntry=-1;
        int up=-1,down=-1;
        for(int j=(int)i-1;j>=0;j--)
            if(!_menuEntries[order[j]].isDisabled) {up=(int)order[j];break;}
        for(unsigned j=i+1;j<n;j++)
            if(!_menuEntries[order[j]].isDisabled) {down=(int)order[j];break;}
        e->upEntry=(int8_t)up;e->downEntry=(int8_t)down;
        e->directionLeft=e->directionRight=0;
        e->directionUp=e->directionDown=0;
        e->skipLeftEntry=e->skipRightEntry=-1;
        e->skipUpEntry=e->skipDownEntry=-1;
    }
}
static void ui_career_prepare(void) {
    Menu *m=(Menu *)_currentMenu;
    if(!m || m->numEntries<18) return;
    /* 0.10.6's 142x240 form hid too much of the manager and stretched him.
     * This 116x157 form uses half the area and never crosses x=320. */
    static const unsigned fields[]={3,4,5,7,9,15,13};
    /* 0.10.11: panel is flush right and with the bottom edge; no fake grey
     * button. The original packed callbacks and keyboard path are retained. */
    static const int rows[]={124,138,152,166,180,194,208};
    for(unsigned i=0;i<7;i++) ui_move(fields[i],204,rows[i],114,12);
    ui_move(10,204,223,114,16);
    ui_move(11,204,241,114,15);
    ui_move(1,204,241,114,15); /* stock LOAD LIVERPOOL remains invisible */
    /* The original form placed NAME and SURNAME on the same horizontal
     * line, so its left/right/up/down graph no longer matches our vertical
     * layout.  Rewire ONLY navigation, keeping every original onSelect,
     * InputText buffer, and nationality/fame callbacks intact. */
    static const unsigned path[]={3,4,5,7,9,15,13,10,11};
    for(unsigned i=0;i<sizeof path/sizeof path[0];i++) {
        MenuEntry *e=&_menuEntries[path[i]];
        e->leftEntry=e->rightEntry=-1;
        e->upEntry=(int8_t)(i?path[i-1]:11);
        e->downEntry=(int8_t)(i+1<sizeof path/sizeof path[0]?path[i+1]:3);
        e->skipLeftEntry=e->skipRightEntry=-1;
        e->skipUpEntry=e->skipDownEntry=-1;
        e->directionLeft=e->directionRight=0;
        e->directionUp=e->directionDown=0;
    }
    /* The packed title/field labels and the old hints must not paint over
     * the compact native-font form; their interactive fields stay live. */
    static const unsigned decoration[]={0,2,6,8,12,14,16,17};
    for(unsigned i=0;i<sizeof decoration/sizeof decoration[0];i++) {
        MenuEntry *e=&_menuEntries[decoration[i]];
        e->background=NO_BACKGROUND;e->content=NO_FOREGROUND;
    }
    for(unsigned i=0;i<7;i++) {
        MenuEntry *e=&_menuEntries[fields[i]];
        e->background=NO_BACKGROUND; /* preserve native editable text */
    }
    for(unsigned i=0;i<3;i++) {
        MenuEntry *e=&_menuEntries[i==0?10:i==1?11:1];
        e->background=NO_BACKGROUND;e->content=NO_FOREGROUND;
    }
}
static void ui_calendar_prepare(void) {
    Menu *m=(Menu *)_currentMenu;
    if(!m || m->numEntries<19) return;
    /* The huge native season bar and fixture panel caused white/blue
     * horizontal overlays. Keep the REAL fixture entries 19+ untouched. */
    _menuEntries[3].background=NO_BACKGROUND;
    _menuEntries[3].content=NO_FOREGROUND;
    _menuEntries[18].background=NO_BACKGROUND;
    _menuEntries[18].content=NO_FOREGROUND;
    /* The scroll callback copies entry 18's rectangle to the visible
     * buffer. Cover our complete 14-row panel (not the old 116px box),
     * otherwise rows at the bottom stay stale after clicking an arrow.
     * ContestMenuOnReturn has already computed its original game-list
     * data limits before this visual-only adjustment. */
    ui_move(18,9,47,305,133);
    /* Three real dynamic headers, in the three centered artwork boxes. */
    static const int xs[]={5,112,227};
    static const int ws[]={105,113,88};
    for(unsigned i=0;i<3;i++) {
        ui_move(i,xs[i],4,ws[i],13);
        _menuEntries[i].background=NO_BACKGROUND;
        /* Keep native content: manager, team, season update every redraw. */
    }
    static const unsigned ord[]={4,5,6,7,8,9,10,11,12,13,14,15};
    static const int x[]={11,11,11,115,115,115,219,219,219,115,219,115};
    static const int y[]={195,213,231,195,213,231,195,213,231,195,213,231};
    for(unsigned i=0;i<12;i++) {
        ui_move(ord[i],x[i],y[i],x[i]==219?97:90,14);
        _menuEntries[ord[i]].background=NO_BACKGROUND;
        _menuEntries[ord[i]].content=NO_FOREGROUND;
    }
    /* The original fixture template reuses entries 33..43 for EVERY row.
     * Do not relocate those ordinals here: 37 is the highlight, 38/42
     * are team names, and 39..41 are scores / V.  A separate compact
     * renderer handles all rows after CareerGameListCommon has filled them.
     * The stock scroll callbacks on entries 16/17 remain unchanged. */
    if(_currentMenuPtr==(uintptr_t)_contestMenu) {
        ui_move(16,12,49,14,14);
        ui_move(17,12,162,14,14);
        for(unsigned i=16;i<=17;i++) {
            _menuEntries[i].background=NO_BACKGROUND;
            _menuEntries[i].content=NO_FOREGROUND;
        }
    }
}
/* 0.10.15: the first approved concept's buttons are all inside the native
 * 320x256 screen. Unlike the previous version, do not rely on the packed
 * menu's byte-coordinate transforms: they shifted the bottom buttons below
 * the viewport on some displays. Hitboxes and visible pixel-art buttons now
 * use exactly the same absolute coordinates. */
static void ui_welcome_prepare(void) {
    Menu *m=(Menu *)_currentMenu;
    if(!m || m->numEntries<7) return;
    for(unsigned i=0;i<6;i++) {
        _menuEntries[i].background=NO_BACKGROUND;
        _menuEntries[i].content=NO_FOREGROUND;
    }
    ui_move(6,93,229,134,18);
    _menuEntries[6].background=NO_BACKGROUND;
    _menuEntries[6].content=NO_FOREGROUND;
}
static void ui_record_prepare(void) {
    Menu *m=(Menu *)_currentMenu;
    if(!m || m->numEntries<4) return;
    /* Native prev/next/exit callbacks are preserved, only their hitboxes
     * are aligned with the visible pixel-art controls. */
    ui_move(1,14,234,66,18);
    ui_move(2,88,234,66,18);
    ui_move(3,232,234,74,18);
    for(unsigned i=1;i<=3;i++) {
        _menuEntries[i].background=NO_BACKGROUND;
        _menuEntries[i].content=NO_FOREGROUND;
    }
}
extern uint16_t _isSquadViewMode;
static void ui_squad_prepare(void) {
    extern void Expanded_SquadClearRowCache(void);
    Expanded_SquadClearRowCache();
    Menu *m=(Menu *)_currentMenu;
    if(!m || m->numEntries<64) return;
    /* Preserve the real packed onSelect callbacks and up/down graph.
     * NO_BACKGROUND on row entries makes joypad movement request a full
     * redraw, keeping the live player tooltip in sync with focus. */
    for(unsigned i=28;i<=44;i++) {
        /* Native selection/drag rectangle matches the custom 8px row. */
        ui_move(i,10,Expanded_SquadRowY(i-28u)-2,300,EXP_SQUAD_ROW_H);
        MenuEntry *e=&_menuEntries[i];
        e->background=NO_BACKGROUND;
        e->content=NO_FOREGROUND;
        e->leftEntry=-1;
        e->rightEntry=(int8_t)(_isSquadViewMode?11:8);
        e->upEntry=(int8_t)(i==28?44:i-1);
        e->downEntry=(int8_t)(i==44?28:i+1);
        e->directionLeft=e->directionRight=e->directionUp=e->directionDown=0;
        e->skipLeftEntry=e->skipRightEntry=e->skipUpEntry=e->skipDownEntry=-1;
    }
    for(unsigned i=6;i<=11;i++) {
        _menuEntries[i].background=NO_BACKGROUND;
        _menuEntries[i].content=NO_FOREGROUND;
    }
    /* Preserve all original callbacks. The normal bottom row is
     * GOALS <-> TRAINING <-> EXIT.  In goals view, BACK <-> EXIT. */
    ui_move(8,146,236,52,18);  /* GOALS */
    ui_move(6,201,236,59,18);  /* TRAINING */
    ui_move(9,263,236,52,18);  /* EXIT (edit) */
    ui_move(10,263,236,52,18); /* EXIT (goals view) */
    ui_move(11,146,236,52,18); /* GOALS -> BACK */
    _menuEntries[10].isInvisible=_isSquadViewMode?0:1;
    _menuEntries[11].isInvisible=_isSquadViewMode?0:1;
    static const unsigned buttons[]={8,6,9,10,11};
    for(unsigned j=0;j<sizeof buttons/sizeof buttons[0];j++) {
        MenuEntry *e=&_menuEntries[buttons[j]];
        e->directionLeft=e->directionRight=e->directionUp=e->directionDown=0;
        e->skipLeftEntry=e->skipRightEntry=e->skipUpEntry=e->skipDownEntry=-1;
        e->upEntry=44;
        e->downEntry=28; /* one DOWN from EXIT returns to the roster */
    }
    _menuEntries[8].leftEntry=44;
    _menuEntries[8].rightEntry=6;
    _menuEntries[6].leftEntry=8;
    _menuEntries[6].rightEntry=9;
    _menuEntries[9].leftEntry=6;
    _menuEntries[9].rightEntry=8;
    _menuEntries[11].leftEntry=44;
    _menuEntries[11].rightEntry=10;
    _menuEntries[10].leftEntry=11;
    _menuEntries[10].rightEntry=11;
    /* The OFFERTA preview has no EXIT/CONTINUE button or navigable
     * hotspot. Restrict row movement to rows; B is handled by MenuProc. */
    { extern int Expanded_OfferSquadReadOnly(void);
      if(Expanded_OfferSquadReadOnly()) {
          for(unsigned i=6;i<=11;i++) {
              MenuEntry *e=&_menuEntries[i];
              e->isInvisible=1;e->isDisabled=1;
              e->leftEntry=e->rightEntry=e->upEntry=e->downEntry=-1;
              e->onSelect=NULL;
          }
          for(unsigned i=28;i<=44;i++) {
              MenuEntry *e=&_menuEntries[i];
              e->leftEntry=e->rightEntry=-1;
              e->upEntry=(int8_t)(i==28?44:i-1);
              e->downEntry=(int8_t)(i==44?28:i+1);
          }
          Menu *current=(Menu *)_currentMenu;
          extern int Expanded_StartSquadPreviewActive(void);
          extern void Expanded_StartSquadAccept(MenuEntry *);
          if(Expanded_StartSquadPreviewActive()) {
              MenuEntry *accept=&_menuEntries[9];
              accept->isInvisible=0;accept->isDisabled=0;
              accept->onSelect=Expanded_StartSquadAccept;accept->controlMask=0x21u;
              accept->upEntry=43;accept->downEntry=28;
              accept->leftEntry=43;accept->rightEntry=28;
              for(unsigned i=28;i<=43;i++) {
                  MenuEntry *e=&_menuEntries[i];
                  e->rightEntry=9;
                  e->upEntry=(int8_t)(i==28?9:i-1);
                  e->downEntry=(int8_t)(i==43?9:i+1);
              }
              if(current && (!current->selectedEntry ||
                 current->selectedEntry->isInvisible ||
                 current->selectedEntry->isDisabled))
                  current->selectedEntry=&_menuEntries[28];
          } else if(current && current->selectedEntry &&
             current->selectedEntry->ordinal>=6 &&
             current->selectedEntry->ordinal<=11)
              current->selectedEntry=&_menuEntries[28];
      }
    }
}
static void ui_sacked_prepare(void) {
    Menu *m=(Menu *)_currentMenu;
    if(!m || m->numEntries<1) return;
    ui_move(0,63,222,194,23);
    _menuEntries[0].background=NO_BACKGROUND;
    _menuEntries[0].content=NO_FOREGROUND;
}
static void ui_offer_prepare(void) {
    Menu *m=(Menu *)_currentMenu;
    if(!m || m->numEntries<8) return;
    static const int x[]={89,42,162,42,162,111,92,210};
    static const int y[]={3,191,191,212,212,233,166,166};
    static const int w[]={142,116,116,116,116,98,18,18};
    static const int h[]={18,17,17,17,17,17,17,17};
    for(unsigned i=0;i<8;i++) {
        ui_move(i,x[i],y[i],w[i],h[i]);
        _menuEntries[i].background=NO_BACKGROUND;
        _menuEntries[i].content=NO_FOREGROUND;
    }
}
/* The negotiation remains weekly internally (same rules, same five-refusal
 * cap), but every number on the offer screen is now annual, consistent with
 * the contract that Expanded_CommitNegotiatedSalary() stores. */
static void ui_offer_annual(char *dst,size_t cap,uint32_t weekly) {
    uint32_t amount=weekly*52u;
    unsigned char currency=Expanded_CurrencyGlyph();
    if(amount>=1000000u)
        snprintf(dst,cap,"%c%lu,%03lu,%03lu",currency,
                 (unsigned long)(amount/1000000u),
                 (unsigned long)((amount/1000u)%1000u),
                 (unsigned long)(amount%1000u));
    else if(amount>=1000u)
        snprintf(dst,cap,"%c%lu,%03lu",currency,
                 (unsigned long)(amount/1000u),
                 (unsigned long)(amount%1000u));
    else snprintf(dst,cap,"%c%lu",currency,(unsigned long)amount);
}
int Expanded_UI_Active(void) {return ui_load() && ui_kind()!=0;}
void Expanded_UI_Prepare(void) {
    if(!ui_load()) return;
    switch(ui_kind()) {
        case 1: ui_main_prepare();break;
        case 2: ui_career_prepare();break;
        case 3:
            ui_calendar_prepare();
            /* The native ContestMenuOnReturn can run before the OG July
             * resident club is finally bound. Re-apply the real callback
             * and caption NOW, immediately before rendering this menu. */
            if(_currentMenuPtr==(uintptr_t)_contestMenu && _gameType==4u &&
               Expanded_NominalMenuMode()!=1) {
                extern void Expanded_CareerJulyPrepareMenu(void);
                Expanded_CareerJulyPrepareMenu();
            }
            break;
        case 4: ui_offer_prepare();break;
        case 5: ui_welcome_prepare();break;
        case 6: ui_sacked_prepare();break;
        case 7: ui_record_prepare();break;
        case 8: ui_squad_prepare();break;
        default:break;
    }
    /* Native layout is retained; nominal mode removes unsafe callbacks
     * again after the shared layout preparation. */
    Expanded_NominalMenuPrepare();
    { extern void Expanded_StartSquadMenuPrepare(void);
      Expanded_StartSquadMenuPrepare(); }
}
void Expanded_UI_Before(void) {
    if(!ui_load()) return;
    /* All three backgrounds are blitted before native entries. Their old
     * opaque overlays are suppressed in Prepare; real fixture text survives. */
    int kind=ui_kind();
    if(kind==5) cb_blit(0,0,CB_W,CB_H,ui_welcome);
    else if(kind==6) cb_blit(0,0,CB_W,CB_H,ui_unemployed);
    else if(kind==7) cb_blit(0,0,CB_W,CB_H,ui_record);
    else if(kind==8) cb_blit(0,0,CB_W,CB_H,ui_squad);
    else if(kind==4) cb_blit(0,0,CB_W,CB_H,ui_offer);
    else if(kind==1) cb_blit(0,0,CB_W,CB_H,ui_title);
    else if(kind==2) cb_blit(0,0,CB_W,CB_H,ui_career);
    else if(kind==3) {
        cb_blit(0,0,CB_W,CB_H,
            _currentMenuPtr==(uintptr_t)Expanded_UnemployedCalendarPointer()?ui_unemployed:ui_calendar);
        if(_currentMenuPtr==(uintptr_t)_contestMenu && Expanded_NominalMenuMode()!=1) {
            ui_fixture_rows_drawn=0;
            ui_draw_fixture_panel(ui_fixture_count());
        }
    }
}
/* Restore only pixels owned by the custom art; native fixture text is
 * never erased by a partial menu redraw. */
static void ui_restore_rect(const uint8_t *art,int x,int y,int w,int h) {
    if(!art || !_frontbufferBasePtr || _screen_width<CB_W ||
       x<0 || y<0 || x+w>CB_W || y+h>CB_H) return;
    uint8_t *dst=cb_buffer();
    for(int row=0;row<h;row++)
        memcpy(dst+(size_t)(y+row)*FRONTBUFFER_ROW_STRIDE_BYTES+x,
               art+(size_t)(y+row)*CB_W+x,(size_t)w);
}
static void ui_focus(int x,int y,int w,int h) {
    cb_box_outline(x,y,w,h,15);
    if(w>3 && h>3) cb_box_outline(x+1,y+1,w-2,h-2,6);
}
/* Use the ORIGINAL SWOS menu font, not the custom 5x8 club art font.
 * GetTextWidth respects the actual sprite font; shorten text only in a
 * temporary buffer to avoid overflowing its clickable rectangle. */
static void ui_native_text(int x,int y,int maxWidth,uint8_t color,
                           const char *caption,int align) {
    uint8_t *table=_charTables[0];
    if(!table || !caption || maxWidth<=0) return;
    char tmp[64];
    snprintf(tmp,sizeof tmp,"%.62s",caption);
    /* InputText inserts 0xFF while editing; display it as a fixed-width
     * caret so the active NAME/SURNAME field visibly follows typing. */
    for(size_t i=0;tmp[i];i++) if((unsigned char)tmp[i]==0xFF) tmp[i]='|';
    size_t len=strlen(tmp);
    while(len && GetTextWidth((uint8_t *)tmp,table)>(unsigned)maxWidth)
        tmp[--len]=0;
    if(!len) return;
    if(align<0) DrawMenuText((uint16_t)x,(uint16_t)y,color,(uint8_t *)tmp,table);
    else if(align>0) DrawMenuTextRightAligned((uint16_t)x,(uint16_t)y,color,(uint8_t *)tmp,table);
    else DrawMenuTextCentered((uint16_t)x,(uint16_t)y,color,(uint8_t *)tmp,table);
}
/* 0.10.10 calendar: the packed SWOS game-list template is reused for
 * every fixture, so its text cannot be safely "fixed" by moving a handful
 * of ordinal numbers. Draw one bounded, native-font row at a time instead.
 * This is visual-only: scrolling, match data and original callbacks stay in
 * CareerGameListCommon and the packed menu. */
static int ui_prefix(const char *s,const char *prefix) {
    while(*prefix) {
        unsigned char a=(unsigned char)*s++,b=(unsigned char)*prefix++;
        if(a>='a' && a<='z') a=(unsigned char)(a-'a'+'A');
        if(b>='a' && b<='z') b=(unsigned char)(b-'a'+'A');
        if(a!=b) return 0;
    }
    return 1;
}
static void ui_short_comp(char *out,size_t cap,const char *name,
                          const char *round,unsigned cup) {
    if(!cap) return;
    if(!name) name="";
    if(ui_prefix(name,"DIVISION ")) snprintf(out,cap,"D. %s",name+9);
    else if(ui_prefix(name,"LEAGUE CUP")) snprintf(out,cap,"L. CUP");
    else if(ui_prefix(name,"FOOTBALL LEAGUE CUP")) snprintf(out,cap,"L. CUP");
    else if(ui_prefix(name,"FA CUP")) snprintf(out,cap,"FA CUP");
    else snprintf(out,cap,"%.30s",name);
    if(!cup || !round || !*round) return;
    /* A single compact label replaces the two stacked cup lines. */
    char suffix[24]="";
    const char *r=round;
    while(*r && *r!='0' && (*r<'1' || *r>'9')) ++r;
    if(*r>='0' && *r<='9') {
        size_t n=strlen(suffix);
        snprintf(suffix+n,sizeof suffix-n," R%c",*r);
    } else if(ui_prefix(r,"SEMI")) snprintf(suffix,sizeof suffix," SF");
    else if(ui_prefix(r,"QUARTER")) snprintf(suffix,sizeof suffix," QF");
    else if(ui_prefix(r,"FINAL")) snprintf(suffix,sizeof suffix," F");
    const char *leg=strstr(round,"LEG ");
    if(leg && leg[4]>='1' && leg[4]<='9') {
        size_t n=strlen(suffix);
        snprintf(suffix+n,sizeof suffix-n," L%c",leg[4]);
    } else if(strstr(round,"REPLAY")) {
        size_t n=strlen(suffix);
        snprintf(suffix+n,sizeof suffix-n," RP");
    }
    size_t used=strlen(out);
    if(used<cap-1) snprintf(out+used,cap-used,"%s",suffix);
}
static void ui_arrow(int cx,int cy,int down) {
    /* Inside the fixture panel, not outside its left border. */
    for(int j=0;j<8;j++) {
        int yy=cy+(down?j:7-j);
        cb_plot(cx,yy,10);
        cb_plot(cx+1,yy,10);
    }
    for(int j=0;j<4;j++) {
        int yy=cy+(down?5+j:2-j);
        for(int dx=-j;dx<=j+1;dx++) cb_plot(cx+dx,yy,10);
    }
}
/* The native 129px list-height check used 12-20 logical pixels per match,
 * despite this renderer needing just 9. The original logic therefore stopped
 * after ~8 fixtures even when 14 were cached. We allow the native fixture
 * decoder to prepare all 14, and make the panel follow the actual row count.
 * The schedule, scrolling and original menu actions are untouched. */
extern void *_gameListArray[];
static unsigned ui_fixture_count(void) {
    unsigned n=0;
    while(n<14 && _gameListArray[n*2]) n++;
    return n;
}
/* Visual-only objects: never reinterpret them as packed SWOS TSKC or
 * expose them as a career match callback. The original menu owns scrolling
 * and the original resident OG owns EVERY fixture/result. */
typedef struct UICompactFixture {
    uint64_t eventId; /* CE viewport identity, not game callback */
    uint32_t dayKey;
    uint8_t day,month,cup,highlight,scoreText,expandedBolivia,seasonBreak;
    char label[80],first[80],side[24],mark[24],opponent[90];
} UICompactFixture;
static UICompactFixture s_uiNativeFixtures[14];
static unsigned s_uiNativeFixtureCount=0;
/* The canonical native menu owns matches and its TSKC cursor. The Bolivia
 * full resident-calendar overlay has its OWN presentation page: changing
 * these pixels never scrolls a fixture inside OpenSWOS or modifies CAR. */
static ExpandedBoliviaCalendarViewport s_uiBoliviaCalendarView;
static ExpandedBoliviaCalendarViewport s_uiCountryCalendarView;
static uint16_t s_uiBoliviaArrowOriginal[2][4];
static int s_uiBoliviaArrowMoved;
static int ui_bolivia_calendar_active(void)
{
    return _currentMenuPtr==(uintptr_t)_contestMenu &&
           _gameType==4 && World_Current()==WORLD_2627 &&
           (uint8_t)(_selTeamNumber>>8)==45u &&
           _currentDivisionIndex==0u;
}
/* General career reader, not a Bolivia-only fixture implementation.
 * Other game modes keep their native OG row layout and scrolling. */
static int ui_country_calendar_active(void)
{
    return _currentMenuPtr==(uintptr_t)_contestMenu &&
           _gameType==4 && _selTeamNumber!=0xffffu && !_youreSacked;
}
/* The compact red arrows were moved VISUALLY, but native MenuEntry mouse
 * hitboxes stayed at their old coordinates. Keep actual input rectangles
 * over the exact rendered glyphs, including the movable bottom arrow. */
static void ui_bolivia_sync_scroll_hitboxes(int bottom)
{
    if(!s_uiBoliviaArrowMoved) {
        for(unsigned i=0u;i<2u;++i) {
            const MenuEntry *const e=&_menuEntries[16u+i];
            s_uiBoliviaArrowOriginal[i][0]=e->x;
            s_uiBoliviaArrowOriginal[i][1]=e->y;
            s_uiBoliviaArrowOriginal[i][2]=e->dwWidth;
            s_uiBoliviaArrowOriginal[i][3]=e->dwHeight;
        }
        s_uiBoliviaArrowMoved=1;
    }
    for(unsigned i=0u;i<2u;++i) {
        MenuEntry *const e=&_menuEntries[16u+i];
        e->x=14u;e->y=(uint16_t)(i?bottom-24:49);
        e->dwWidth=12u;e->dwHeight=14u;
    }
}
static void ui_bolivia_restore_scroll_hitboxes(void)
{
    if(!s_uiBoliviaArrowMoved)return;
    for(unsigned i=0u;i<2u;++i) {
        MenuEntry *const e=&_menuEntries[16u+i];
        e->x=s_uiBoliviaArrowOriginal[i][0];
        e->y=s_uiBoliviaArrowOriginal[i][1];
        e->dwWidth=s_uiBoliviaArrowOriginal[i][2];
        e->dwHeight=s_uiBoliviaArrowOriginal[i][3];
    }
    s_uiBoliviaArrowMoved=0;
}
/* Called ONLY from the stock red arrow's existing onSelect callback.
 * Return 0 for other countries/worlds so their original SWOS scroll runs. */
int Expanded_UI_BoliviaCalendarScroll(int direction)
{
    if(!ui_country_calendar_active() || !ui_load())return 0;
    if(ExpandedUniversalLive_Active()) {
        (void)ExpandedBoliviaCalendar_Scroll(&s_uiCountryCalendarView,direction);
        return 1; /* CE view never scrolls obsolete OG TSKC */
    }
    if(ui_bolivia_calendar_active()) {
        (void)ExpandedBoliviaCalendar_Scroll(
            &s_uiBoliviaCalendarView,direction);
        return 1;
    }
    /* The generic view pages inside the current genuine OG native
     * fixture window. At its edge, defer to original native scrolling
     * to fetch the preceding/following actual fixture window. */
    return ExpandedBoliviaCalendar_Scroll(
        &s_uiCountryCalendarView,direction);
}
/* Restore the centered OG fixture on re-entering CAREER. Browsing with
 * arrows meanwhile does not recenter until the actionable fixture changes. */
void Expanded_UI_BoliviaCalendarResetView(void)
{
    memset(&s_uiBoliviaCalendarView,0,sizeof s_uiBoliviaCalendarView);
    memset(&s_uiCountryCalendarView,0,sizeof s_uiCountryCalendarView);
}

static int ui_fixture_panel_bottom=0;
static int ui_fixture_bottom_for_count(unsigned n) {
    /* 17/12/2026 (user): the fixture board always has the same full size (14 rows), with only the two red scroll
     * arrows; weeks whose fixtures are not known yet stay empty. The row count no longer shortens the panel. */
    (void)n;
    return 190;
}
static void ui_draw_fixture_panel(unsigned requested) {
    int bottom=ui_fixture_bottom_for_count(requested);
    ui_fixture_panel_bottom=bottom;
    /* x=5..314: symmetric side margins in the 320px SWOS framebuffer. */
    rect(5,39,310,(unsigned)(bottom-39),42);
    for(int y=46;y<bottom-3;y+=14) {
        int h=bottom-3-y;
        if(h>12) h=12;
        if(h>0) rect(8,(unsigned)y,304,(unsigned)h,40);
    }
    cb_box_outline(5,39,310,bottom-39,7);
    rect(7,41,306,1,2);
    rect(7,(unsigned)(bottom-3),306,1,2);
    ui_move(17,12,bottom-22,14,14);
    ui_arrow(19,53,0);
    ui_arrow(19,bottom-21,1);
}
void Expanded_UI_ClearFixtureArea(void) {
    if(!ui_load() || _currentMenuPtr!=(uintptr_t)_contestMenu) return;
    /* Restore the original stadium beneath any previous, taller frame.
     * Also clear stale team names when using the red scroll arrows. */
    ui_restore_rect(ui_calendar,5,39,310,151);
    ui_fixture_rows_drawn=0;
    s_uiNativeFixtureCount=0;
    ui_draw_fixture_panel(ui_fixture_count());
}
static void ui_fixture_finish_panel(void) {
    if(_currentMenuPtr!=(uintptr_t)_contestMenu || !ui_fixture_panel_bottom)
        return;
    /* A cache slot can be skipped by native rules. Count painted rows, not
     * just non-NULL pointers, and shrink only the empty lower section. */
    int bottom=ui_fixture_bottom_for_count(ui_fixture_rows_drawn);
    int oldBottom=ui_fixture_panel_bottom;
    if(bottom>=oldBottom) return;
    ui_restore_rect(ui_calendar,5,bottom,310,oldBottom-bottom);
    /* Remove any part of the old down arrow still inside the new panel.
     * This narrow strip never touches the fixture text (starts at x=29). */
    int oldArrow=oldBottom-22;
    if(oldArrow<bottom) rect(11,(unsigned)oldArrow,17,(unsigned)(bottom-oldArrow),42);
    cb_box_outline(5,39,310,bottom-39,7);
    rect(7,(unsigned)(bottom-3),306,1,2);
    ui_move(17,12,bottom-22,14,14);
    ui_arrow(19,bottom-21,1);
    ui_fixture_panel_bottom=bottom;
}
static void ui_native_ellipsis(int x,int y,int maxWidth,uint8_t color,
                               const char *name,int align) {
    uint8_t *font=_charTables[0];
    if(!font || !name || maxWidth<=0) return;
    char text[90];
    snprintf(text,sizeof text,"%.86s",name);
    size_t n=strlen(text);
    int cut=0;
    while(n && GetTextWidth((uint8_t *)text,font)>(unsigned)maxWidth) {
        text[--n]=0;cut=1;
    }
    if(cut && n>2) {
        while(n>2) {
            text[n]='.';text[n+1]='.';text[n+2]=0;
            if(GetTextWidth((uint8_t *)text,font)<=(unsigned)maxWidth) break;
            text[--n]=0;
        }
    }
    ui_native_text(x,y,maxWidth,color,text,align);
}
/* Native game-list row decoder supplies the real league/cup labels here.
 * Copy immediately: entries[34..42] are scratch reused for the next row. */
static void ui_fixture_copy_menu(char *dst,size_t capacity,unsigned ordinal)
{
    if(!capacity)return;
    dst[0]=0;
    if(_menuEntries[ordinal].isInvisible || !_menuEntries[ordinal].fg ||
       _menuEntries[ordinal].fg==(uintptr_t)0xFFFFFFFFu)return;
    snprintf(dst,capacity,"%.78s",
             (const char *)(uintptr_t)_menuEntries[ordinal].fg);
}
static uint32_t ui_fixture_date_key(uint16_t year,unsigned month,unsigned day)
{
    if(!year || month<1u || month>12u || day<1u || day>31u)return 0u;
    return (uint32_t)year*10000u+month*100u+day;
}
/* Readonly projection of the country-owned weekly FORWARD stops.
 * Preview from the known native manager fixture dates and the approved
 * country-year expiry. Future native KO fixtures supersede break rows
 * on redraw. No new OG match/result/clock/callback is created here. */
/* Purely readonly: the existing OG keycache contains REAL manager
 * matches for every native competition phase in this calendar window.
 * If the cache cannot certify absence, do not invent a break row. */
static int ui_country_native_match_on(uint32_t key,uint16_t manager,
                                      uint16_t nativeYear,
                                      uint32_t *latestPlayed)
{
    extern uint8_t _teamSelectionKeyCache[8192];
    extern uint16_t _teamSelectionKeyCacheCount;
    size_t occupied=0u,offset=0u;
    if(!ExpandedOGCache_Measure(_teamSelectionKeyCache,
          sizeof _teamSelectionKeyCache,_teamSelectionKeyCacheCount,
          &occupied))return -1;
    for(uint16_t i=0u;i<_teamSelectionKeyCacheCount;++i) {
        const uint8_t *p=_teamSelectionKeyCache+offset;
        uint16_t stride=0u;
        memcpy(&stride,p+2u,sizeof stride);
        if(stride<10u || offset+stride>occupied)return -1;
        for(unsigned j=0u;j<p[5];++j) {
            const uint8_t *f=p+10u+j*12u;
            const uint16_t home=(uint16_t)((uint16_t)f[2]<<8|f[3]);
            const uint16_t away=(uint16_t)((uint16_t)f[4]<<8|f[5]);
            if(home!=manager && away!=manager)continue;
            ExpandedWorldDate nativeDate;
            if(!ExpandedWorld_NativePhaseToDate(
                    nativeYear,p[1],&nativeDate))return -1;
            const uint32_t date=ui_fixture_date_key(nativeDate.year,
                                 nativeDate.month,nativeDate.day);
            if(latestPlayed && (f[1]&0x80u) &&
               date<=key && date>*latestPlayed)*latestPlayed=date;
            if(date==key && !latestPlayed)return 1;
        }
        offset+=stride;
    }
    return 0;
}
static void ui_append_country_season_breaks(
    UICompactFixture *rows,unsigned *count,unsigned capacity,
    uint16_t country,uint16_t edition,ExpandedWorldDate today,
    int hasNextFixture,ExpandedWorldDate nextFixture,
    uint32_t earliestBreak,int strictNative)
{
    if(!rows || !count || !capacity || !edition ||
       edition<World_FirstYear())return;
    ExpandedCountrySeasonCycle cycle={7u,1u,6u,30u};
    ExpandedWorldDate start={edition,7u,1u},expiry={0};
    if(World_Current()==WORLD_2627) {
        /* Never predict an unverified format/edition. */
        if((country==73u && edition==2027u) ||
           !ExpandedCountrySeason_Baked2627(country,&cycle))return;
        if(country==45u && edition==World_FirstYear())
            expiry=(ExpandedWorldDate){(uint16_t)(edition+1u),1u,14u};
        else {
            ExpandedWorldDate policyStart={0};
            if(!ExpandedCountrySeason_AnnualDates(
                    edition,cycle,&policyStart,&expiry))return;
            if(edition!=World_FirstYear())start=policyStart;
        }
    } else if(!ExpandedCountrySeason_AnnualDates(
                  edition,cycle,&start,&expiry))return;
    int32_t startDay=0,todayDay=0,expiryDay=0;
    if(!ExpandedWorld_DateToIndex(start,&startDay) ||
       !ExpandedWorld_DateToIndex(today,&todayDay) ||
       !ExpandedWorld_DateToIndex(expiry,&expiryDay) ||
       todayDay<startDay || expiryDay<startDay)return;
    (void)hasNextFixture;
    (void)nextFixture;
    ExpandedWorldDate cursor=start;
    /* At most 54 Sunday stops per annual edition; the fiscal/OG cycle
     * is bounded independently of any future fixture count. */
    for(unsigned week=0u;week<54u && *count<capacity;++week) {
        ExpandedWorldDate stop;
        int32_t dayIndex=0;
        if(!ExpandedWorld_NextSundayOrFixture(
               cursor,0,(ExpandedWorldDate){0},&stop) ||
           !ExpandedWorld_DateToIndex(stop,&dayIndex) ||
           dayIndex<=startDay || dayIndex>expiryDay)break;
        const uint32_t key=ui_fixture_date_key(
            stop.year,stop.month,stop.day);
        int matchOnDay=0;
        for(unsigned i=0u;i<*count;++i)
            if(rows[i].dayKey==key && !rows[i].seasonBreak) {
                matchOnDay=1;break;
            }
        /* Never call a verified native match date a SEASON BREAK.
         * The keycache scan is cross-slot: league/cup are not treated
         * as independent manager calendars. Incomplete cache fails shut. */
        const int native=strictNative?
            ui_country_native_match_on(key,_selTeamNumber,
                edition,NULL):0;
        if(native<0)return;
        if(!matchOnDay && !native &&
           (!earliestBreak || key>=earliestBreak)) {
            UICompactFixture *row=&rows[(*count)++];
            memset(row,0,sizeof *row);
            row->dayKey=key;row->day=stop.day;row->month=stop.month;
            row->expandedBolivia=1u;row->seasonBreak=1u;
            snprintf(row->first,sizeof row->first,"SEASON BREAK");
        }
        cursor=stop;
        startDay=dayIndex;
    }
}

static void ui_paint_compact_fixture(const UICompactFixture *r,unsigned index)
{
    if(!r || index>=14u)return;
    const int y=53+(int)index*9;
    rect(28,y-1,282,8,(index&1u)?40:42);
    if(r->highlight)rect(81,y-1,229,8,11);
    char date[8]="";
    if(r->day && r->month)
        snprintf(date,sizeof date,"%02u/%02u",
                 (unsigned)r->day,(unsigned)r->month);
    if(r->seasonBreak) {
        /* Date only, followed by the status where the match would be.
         * No opponent, score, stage, action color or invented fixture. */
        ui_native_text(29,y,34,2,date,-1);
        /* v342: a cursor-only line (today, no calendar line) carries no text */
        if(r->first[0])ui_native_text(102,y,199,2,r->first,-1);   /* SEASON BREAK / SEASON IN COURSE */
        return;
    }
    if(r->expandedBolivia) {
        ui_native_text(29,y,34,2,date,-1);
        ui_native_ellipsis(65,y,36,r->cup?15:2,r->label,-1);
    } else {
        /* Original competition-name column for 9697 / other nations and
         * CLASSIC/DIY/SEASON: no forced COPPA/DPN/date truncation. */
        ui_native_text(29,y,73,r->cup?15:2,r->label,-1);
    }
    /* For CE fixtures only, the user's ellipsis permission applies to
     * COMPETITION labels, not club names. Native-font clipping is the
     * existing fallback for the fixed-width team columns. */
    if(r->first[0]) {
        if(r->eventId)ui_native_text(102,y,68,2,r->first,-1);
        else ui_native_ellipsis(102,y,68,2,r->first,-1);
    }
    if(r->side[0])ui_native_text(178,y,18,2,r->side,0);
    if(r->mark[0])ui_native_text(196,y,r->scoreText?24:12,2,r->mark,0);
    if(r->opponent[0]) {
        if(r->eventId)ui_native_text(210,y,100,2,r->opponent,-1);
        else ui_native_ellipsis(210,y,100,2,r->opponent,-1);
    }
}
int Expanded_UI_CompactFixtureRow(unsigned row,unsigned slotType)
{
    if(!ui_load() || _currentMenuPtr!=(uintptr_t)_contestMenu)return 0;
    if(ExpandedUniversalLive_Active() && _gameType==4u)
        return 1; /* the CE ledger supplies ALL visible fixture rows below */
    if(row>=14u || row>=ui_fixture_count())return 1;
    UICompactFixture *r=&s_uiNativeFixtures[row];
    memset(r,0,sizeof *r);
    r->cup=slotType==1u || slotType==2u;
    r->expandedBolivia=World_Current()==WORLD_2627 && _gameType==4 &&
                       (uint8_t)(_selTeamNumber>>8)==45u;
    r->highlight=!_menuEntries[37].isInvisible;
    const char *name=(!_menuEntries[34].isInvisible &&
                      _menuEntries[34].fg &&
                      _menuEntries[34].fg!=(uintptr_t)0xFFFFFFFFu)?
        (const char *)(uintptr_t)_menuEntries[34].fg:"";
    const char *round=(!_menuEntries[35].isInvisible &&
                       _menuEntries[35].fg &&
                       _menuEntries[35].fg!=(uintptr_t)0xFFFFFFFFu)?
        (const char *)(uintptr_t)_menuEntries[35].fg:"";
    ui_short_comp(r->label,sizeof r->label,name,round,slotType!=0);
    if(r->cup && r->expandedBolivia)
        snprintf(r->label,sizeof r->label,"COPA");
    else if(r->expandedBolivia && slotType==0u)
        snprintf(r->label,sizeof r->label,"DPN");
    ui_fixture_copy_menu(r->first,sizeof r->first,38u);
    ui_fixture_copy_menu(r->side,sizeof r->side,36u);
    ui_fixture_copy_menu(r->mark,sizeof r->mark,40u);
    /* A played OG fixture has a visible '-' separator in entry 40;
     * the real two scores are in visible entries 39 and 41. Reading
     * only the separator hid the score (RG-014, 227 screenshots).
     * Keep the historical fallback for other worlds/modes. */
    if((r->expandedBolivia || !r->mark[0]) &&
       !_menuEntries[39].isInvisible &&
       !_menuEntries[41].isInvisible) {
        const int homeScore=(int)(int16_t)_menuEntries[39].fgWord;
        const int awayScore=(int)(int16_t)_menuEntries[41].fgWord;
        if(homeScore>=0 && homeScore<=99 && awayScore>=0 && awayScore<=99) {
            snprintf(r->mark,sizeof r->mark,"%d-%d",homeScore,awayScore);
            r->scoreText=1u;
        }
    }
    ui_fixture_copy_menu(r->opponent,sizeof r->opponent,42u);
    if(_gameType==4 && _selTeamNumber!=0xffffu &&
       _gameListArray[row*2u]) {
        extern uint16_t Expanded_OGWorld_CurrentCountryEdition(uint8_t);
        const uint8_t managerCountry=World_FileCountry(
            (uint8_t)(_selTeamNumber>>8));
        const uint16_t nativeEdition=
            Expanded_OGWorld_CurrentCountryEdition(managerCountry);
        const TeamSelectionKeyCacheEntry *const entry=
            (const TeamSelectionKeyCacheEntry *)_gameListArray[row*2u];
        ExpandedWorldDate civil;
        /* Do not project a Jan-to-Jan country fixture using the old
         * July administrative SAVE year. Unavailable edition fails shut. */
        if(nativeEdition &&
           ExpandedWorld_NativePhaseToDate(nativeEdition,
                                            entry->sortKey,&civil)) {
            r->day=civil.day;r->month=civil.month;
            r->dayKey=ui_fixture_date_key(civil.year,civil.month,civil.day);
        }
    }
    /* Before the 01/07 career START, the world OG resident may already
     * hold real OG match witnesses while this manager's native TSKC still
     * has matchFlags=0. Read those witnesses for DISPLAY ONLY.
     * These are OG in-game scores, NOT certified real-life 2026 imports.
     * Fail closed on no/ambiguous witness: never fabricate an outcome. */
    if(r->expandedBolivia && slotType==0u && !r->scoreText &&
       r->mark[0]=='V' && !r->mark[1] &&
       r->dayKey>=ui_fixture_date_key(World_FirstYear(),1u,1u) &&
       r->dayKey<ui_fixture_date_key(World_FirstYear(),7u,1u) &&
       _gameListArray[row*2u]) {
        extern uint8_t _teamSelectionKeyCache[8192];
        const uintptr_t start=(uintptr_t)_teamSelectionKeyCache;
        const uintptr_t header=(uintptr_t)_gameListArray[row*2u];
        if(header>=start && header-start<=
           8192u-sizeof(TeamSelectionKeyCacheEntry)) {
            const TeamSelectionKeyCacheEntry *const entry=
                (const TeamSelectionKeyCacheEntry *)_gameListArray[row*2u];
            char realOpponent[18]={0};
            uint8_t managerHome=0u,gf=0u,ga=0u;
            const int witnessed=Expanded_OGWorld_BoliviaEarlyLeagueFixture(
                World_FirstYear(),(uint8_t)_currentDivisionIndex,
                entry->sortKey,_selTeamNumber,realOpponent,&managerHome,
                &gf,&ga);
            ExpandedWorldDate witnessedDate;
            const int dateVerified=ExpandedWorld_NativePhaseToDate(
                World_FirstYear(),entry->sortKey,&witnessedDate) &&
                witnessedDate.year==World_FirstYear() &&
                witnessedDate.month<7u;
            if(witnessed==1u && dateVerified &&
               gf<=99u && ga<=99u) {
                /* All four displayed fields identify the SAME real OG
                 * fixture; the local cached opponent/date may be stale.
                 * This is OG's canonical native phase date, not an
                 * independently verified historical FBF date. */
                r->day=witnessedDate.day;
                r->month=witnessedDate.month;
                r->dayKey=ui_fixture_date_key(witnessedDate.year,
                                 witnessedDate.month,witnessedDate.day);
                snprintf(r->opponent,sizeof r->opponent,"%.17s",realOpponent);
                snprintf(r->side,sizeof r->side,"(%c)",managerHome?'H':'A');
                snprintf(r->mark,sizeof r->mark,"%u-%u",
                         (unsigned)gf,(unsigned)ga);
                r->scoreText=1u;
            } else {
                /* Phase absent/ambiguous: report unknown, never fabricate. */
                snprintf(r->mark,sizeof r->mark,"?");
            }
        }
    }
    if(row+1u>s_uiNativeFixtureCount)s_uiNativeFixtureCount=row+1u;
    if(row+1u>ui_fixture_rows_drawn)ui_fixture_rows_drawn=row+1u;
    ui_paint_compact_fixture(r,row);
    return 1;
}
/* Universal CAREER overlay: 9697/2627 and every certified manager
 * country. Preserve every true OG native row in the current native page;
 * add only civil weekly stops that can be checked against its keycache.
 * Original OG arrows still turn native fixture pages at visual bounds. */
static void ui_render_country_calendar(void)
{
    extern uint16_t Expanded_OGWorld_CurrentCountryEdition(uint8_t);
    if(!ui_country_calendar_active())return;
    ExpandedLiveCalendarState civil;
    if(!ExpandedWorldLive_CalendarState(&civil))return;
    const uint8_t country=World_FileCountry(
        (uint8_t)(_selTeamNumber>>8));
    const uint16_t edition=
        Expanded_OGWorld_CurrentCountryEdition(country);
    if(!edition)return;
    /* Country-owned annual start, not the Bolivia January special.
     * First selectable career starts 01 July in either world. */
    ExpandedWorldDate cycleStart={edition,7u,1u};
    if(World_Current()==WORLD_2627) {
        ExpandedCountrySeasonCycle cycle;
        ExpandedWorldDate expiry;
        if((country==73u && edition==2027u) ||
           !ExpandedCountrySeason_Baked2627(country,&cycle))return;
        if(edition!=World_FirstYear() &&
           !ExpandedCountrySeason_AnnualDates(
                 edition,cycle,&cycleStart,&expiry))return;
    }
    int32_t startIndex=0,todayIndex=0;
    if(!ExpandedWorld_DateToIndex(cycleStart,&startIndex) ||
       !ExpandedWorld_DateToIndex(civil.today,&todayIndex) ||
       todayIndex<startIndex)return;
    /* Build the timeline at season entry, not only after a FORWARD stop.
     * Each SEASON BREAK remains visual, not a PLAY MATCH target. */
    UICompactFixture merged[14u+54u];
    const unsigned capacity=(unsigned)(sizeof merged/sizeof merged[0]);
    unsigned count=0u;
    const uint32_t nowKey=ui_fixture_date_key(
        civil.today.year,civil.today.month,civil.today.day);
    uint32_t lastPlayed=0u;
    for(unsigned i=0u;i<s_uiNativeFixtureCount && i<14u;++i) {
        if(!s_uiNativeFixtures[i].dayKey)return;
        merged[count++]=s_uiNativeFixtures[i];
        if(s_uiNativeFixtures[i].scoreText &&
           s_uiNativeFixtures[i].dayKey<=nowKey &&
           s_uiNativeFixtures[i].dayKey>lastPlayed)
            lastPlayed=s_uiNativeFixtures[i].dayKey;
    }
    /* All native manager slots, not only the visible page, determine
     * when the last truly played game precedes a weekly free-time stop. */
    const int scanned=ui_country_native_match_on(
        nowKey,_selTeamNumber,edition,&lastPlayed);
    if(scanned<0)return;
    /* Native keycache cross-slot scan independently gates each stop. */
    ui_append_country_season_breaks(
        merged,&count,capacity,country,edition,civil.today,
        0,(ExpandedWorldDate){0},0u,1);
    if(count<=s_uiNativeFixtureCount)return;
    for(unsigned i=1u;i<count;++i) {
        const UICompactFixture row=merged[i];
        unsigned j=i;
        while(j>0u && merged[j-1u].dayKey>row.dayKey) {
            merged[j]=merged[j-1u];--j;
        }
        merged[j]=row;
    }
    int focus=-1;
    uint64_t key=0u;
    for(unsigned i=0u;i<count;++i)
        if(merged[i].seasonBreak && merged[i].dayKey==nowKey) {
            for(unsigned j=0u;j<count;++j)merged[j].highlight=0u;
            merged[i].highlight=1u;
            focus=(int)i;
            key=((uint64_t)_selTeamNumber<<48) |
                ((uint64_t)nowKey<<16) | UINT64_C(0x4000);
            break;
        }
    if(focus<0)for(unsigned i=0u;i<count;++i)
        if(merged[i].highlight) {
            focus=(int)i;
            key=((uint64_t)_selTeamNumber<<48) |
                ((uint64_t)merged[i].dayKey<<16) | (uint64_t)i;
            break;
        }
    /* The native OG page identity is retained separately from the
     * cosmetic SEASON BREAK page, so game callbacks are untouched. */
    ExpandedBoliviaCalendar_Update(
        &s_uiCountryCalendarView,count,focus,key);
    const unsigned shown=count<BOLIVIA_CALENDAR_VIEW_ROWS?
        count:BOLIVIA_CALENDAR_VIEW_ROWS;
    ui_draw_fixture_panel(shown);
    ui_bolivia_sync_scroll_hitboxes(ui_fixture_bottom_for_count(shown));
    ui_fixture_rows_drawn=shown;
    for(unsigned row=0u;row<shown;++row) {
        const int src=s_uiCountryCalendarView.page+(int)row;
        if(src>=0 && (unsigned)src<count)
            ui_paint_compact_fixture(&merged[src],row);
    }
}
/* CE2026/27 manager timeline, READ ONLY. Unlike the older TSKC view,
 * every pairing/date/score is projected from the one persistent CE ledger.
 * Sunday stops are visual gaps only; never scheduled as match events. */
static int ui_ce_fixture_cmp(const void *aa,const void *bb)
{
    const UICompactFixture *a=(const UICompactFixture *)aa;
    const UICompactFixture *b=(const UICompactFixture *)bb;
    if(a->dayKey!=b->dayKey)return a->dayKey<b->dayKey?-1:1;
    if(a->seasonBreak!=b->seasonBreak)return a->seasonBreak?1:-1;
    return a->eventId<b->eventId?-1:a->eventId>b->eventId?1:0;
}
/* v342 (user 27/11/2026, every competition): the round of a manager fixture for the
 * calendar's right-hand column: "ROUND n" (the club's n-th match of that table phase:
 * league matchday or group round, "GROUP X Rn" in a cup/tournament group) or the
 * knockout round (FINAL / SEMI-FINAL / QUARTER-FINAL / ROUND OF n / PLAY-OUT, + L1/L2). */
static void ui_ce_round_text(const ExpandedUniversalRegistry *reg,const ExpandedUniversalFixture *f,
                             ExpandedClubKey club,char *out,size_t n)
{
    uint8_t kind=0u;
    uint32_t i,cnt=0u,ties=0u;
    const unsigned phase=(unsigned)EXP_CE_STAGE_PHASE(f->key.stage);
    out[0]=0;
    if(!ExpCe_FixturePhase(f,&kind,NULL))return;
    if(kind==EXP_CE_PHASE_TABLE) {
        for(i=0u;i<reg->fixture_count;++i) {
            const ExpandedUniversalFixture *x=&reg->fixtures[i];
            if(!ExpandedEditionKey_Equal(x->key.edition,f->key.edition) || x->key.stage!=f->key.stage ||
               (!ExpandedClubKey_Equal(x->home,club) && !ExpandedClubKey_Equal(x->away,club)))continue;
            if(x->day_index<f->day_index || (x->day_index==f->day_index && x->event_id<=f->event_id))++cnt;
        }
        if(ExpCe_FixtureRound(f))cnt=ExpCe_FixtureRound(f);   /* real programme: the official matchday */
        if(f->competition_type!=0u && (f->key.stage&0xffu)>=1u && (f->key.stage&0xffu)<=26u)
            snprintf(out,n,"GROUP %c R%u",(char)('A'+(f->key.stage&0xffu)-1u),(unsigned)cnt);
        else snprintf(out,n,"ROUND %u",(unsigned)cnt);
        return;
    }
    for(i=0u;i<reg->fixture_count;++i) {
        const ExpandedUniversalFixture *x=&reg->fixtures[i];
        if(ExpandedEditionKey_Equal(x->key.edition,f->key.edition) && x->key.stage==f->key.stage &&
           x->key.leg==f->key.leg)++ties;
    }
    const ExpCeDef *dp=ExpCe_Definition(f->key.edition.competition.stable_competition);
    const int playout=phase==EXP_CE_PLAYOUT_PHASE && dp && ExpCe_PlayoutActive(dp);   /* v00.13.357 */
    if(playout)snprintf(out,n,"PLAY-OUT");
    else if(club.kind==EXP_PARTICIPANT_NATIONAL && dp && phase<dp->nphases &&
            dp->phases[phase].name[0])
        snprintf(out,n,"%s",dp->phases[phase].name);
    else if(ties==1u)snprintf(out,n,"FINAL");
    else if(ties==2u)snprintf(out,n,"SEMI-FINAL");
    else if(ties==4u)snprintf(out,n,"QUARTER-FINAL");
    else snprintf(out,n,"ROUND OF %u",(unsigned)(ties*2u));
    {   const ExpCeDef *d=ExpCe_Definition(f->key.edition.competition.stable_competition);
        const unsigned legs=!d?1u:playout?d->playout.match.legs:
                            (phase<d->nphases?d->phases[phase].match.legs:1u);
        if(legs==2u)snprintf(out+strlen(out),n-strlen(out)," L%u",(unsigned)f->key.leg+1u);
    }
}
static void ui_render_ce_calendar(void)
{
    extern void *_competitionsTable[];
    ExpandedUniversalRegistry *const reg=ExpandedUniversal_CarRegistry();
    ExpandedLiveCalendarState civil={0};
    ExpandedClubKey manager={0};
    uint32_t selected=0u,capacity=0u,count=0u;
    int32_t today=0,finalDay=0;
    UICompactFixture *rows=NULL;
    if(!ui_country_calendar_active() || !ExpandedUniversalLive_Active() ||
       !reg || reg->recovery_required || !reg->fixtures ||
       !reg->ledger.entries || reg->fixture_count!=reg->ledger.count ||
       !ExpandedUniversalLive_Today(&civil.today) ||
       !ExpandedWorld_DateToIndex(civil.today,&today))return;
    const uint8_t file=(uint8_t)(_selTeamNumber>>8);
    /* v00.13.359 (user 28/11/2026): a national-team coach (OG files 80..85) has
     * the calendar of his NATIONAL team; weeks without its matches read
     * SEASON IN COURSE while the domestic league of that nation is being
     * played, SEASON BREAK otherwise. */
    int national=0;
    uint8_t league_country=0xFFu;
    if(file>=80u && file<=85u) {
        unsigned q;
        national=1;
        manager=ExpandedNationalKey((uint16_t)WORLD_2627,_selTeamNumber);
        for(q=0;q<EXP_NATIONAL_COUNT;++q)
            if(kExpandedNational2627[q].og.countryNumber==file &&
               kExpandedNational2627[q].og.teamOrdinal==(uint8_t)_selTeamNumber &&
               kExpandedNational2627[q].og.teamFileId!=255u)
                league_country=World_FileCountry(kExpandedNational2627[q].og.teamFileId);
    } else {
        const uint8_t country=World_FileCountry(file);
        const uint16_t slot=World_Slot(file,(uint8_t)_selTeamNumber);
        if(slot>=WORLD_SLOTS || World_SlotTeam(country,slot)!=_selTeamNumber)
            return;
        manager=(ExpandedClubKey){(uint16_t)WORLD_2627,
            ((uint32_t)country<<16)|((uint32_t)slot+1u),EXP_PARTICIPANT_CLUB};
    }
    for(uint32_t i=0u;i<reg->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&reg->fixtures[i];
        if(ExpandedClubKey_Equal(f->home,manager) ||
           ExpandedClubKey_Equal(f->away,manager)) {
            ++selected;
            if(f->day_index>finalDay)finalDay=f->day_index;
        }
    }
    if((!selected && !national) || selected>UINT32_MAX-4000u)return;
    if(national) {   /* no national match left: the weeks run until today + 1 year */
        if(finalDay<today+365)finalDay=today+365;
    }
    /* v342: one weekly stop per week of the WHOLE career span (was 54 weeks from the
     * first 1 July only: no SEASON BREAK at all from the second year on) + today. */
    {   ExpandedWorldDate fy={World_FirstYear(),7u,1u};
        int32_t f0=0;
        uint32_t wk=55u;
        if(ExpandedWorld_DateToIndex(fy,&f0) && finalDay>f0)wk=(uint32_t)((finalDay-f0)/7+3);
        if(today>finalDay && ExpandedWorld_DateToIndex(fy,&f0))wk+=(uint32_t)((today-finalDay)/7+1);
        if(wk>3800u)wk=3800u;
        capacity=selected+wk+2u;
    }
#if SIZE_MAX < UINT64_MAX
    /* 32-bit allocation only. On MSYS2 x64 the check is provably
     * false and -Werror may reject the always-false comparison. */
    if((size_t)capacity>SIZE_MAX/sizeof *rows)return;
#endif
    rows=(UICompactFixture *)calloc(capacity,sizeof *rows);
    if(!rows)return;
    const TeamFileEx *myTeam=ExpandedUniversalCatalog_Roster(manager);
    if(!myTeam)goto done;
    for(uint32_t i=0u;i<reg->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&reg->fixtures[i];
        const int home=ExpandedClubKey_Equal(f->home,manager);
        if(!home && !ExpandedClubKey_Equal(f->away,manager))continue;
        const ExpandedFixtureLedgerEntry *entry=&reg->ledger.entries[i];
        const TeamFileEx *opponent=ExpandedUniversalCatalog_Roster(
            home?f->away:f->home);
        ExpandedWorldDate d={0};
        /* v303: ANY competition type (league, cup, super cup, group+KO).
         * One unreadable fixture is skipped, never erases the calendar. */
        if(count>=capacity)goto done;
        if(!opponent || !ExpandedFixtureKey_Equal(f->key,entry->key) ||
           (entry->state!=EXP_FIXTURE_PLAYED &&
            entry->state!=EXP_FIXTURE_SCHEDULED) ||
           !ExpandedWorld_IndexToDate(f->day_index,&d)) {
            fprintf(stderr,"[ce-calendar] FIXTURE_SKIPPED event=%llu "
                "reason=%s\n",(unsigned long long)f->event_id,
                !opponent?"opponent-roster":
                !ExpandedFixtureKey_Equal(f->key,entry->key)?"ledger-key":
                "state-or-date");
            continue;
        }
        UICompactFixture *r=&rows[count++];
        r->expandedBolivia=1u; /* selects the existing dated columns */
        r->cup=0u;r->eventId=f->event_id; /* cup flag set below from the type */
        r->day=d.day;r->month=d.month;
        r->dayKey=ui_fixture_date_key(d.year,d.month,d.day);
        const unsigned compId=(unsigned)(
            (f->key.edition.competition.stable_competition>>16)&255u);
        const void *const *const tbl=
            (const void *const *)_competitionsTable[f->country];
        /* _competitionsTable entries can contain OG -1/-2 sentinels.
         * Reuse the same pointer gate as the native OG WORLD viewer:
         * checking >4096 alone would dereference a sentinel. */
        const Competition *comp=tbl && tbl[0] &&
            (uintptr_t)tbl[0]>4096u &&
            (uintptr_t)tbl[0]!=(uintptr_t)-1 &&
            (uintptr_t)tbl[0]!=(uintptr_t)-2?
            (const Competition *)tbl[0]:NULL;
        const char *name=f->competition_type==0u && comp &&
            comp->type==0 && comp->compId==compId?
            comp_name_at((Competition *)comp,(size_t)f->slot*2u+1u):NULL;
        char ceName[48]={0};
        if(!(name && *name) &&
           ExpCe_FixtureCompetitionName(f,ceName,sizeof ceName))
            name=ceName;
        r->cup=(uint8_t)(f->competition_type!=0u);
        snprintf(r->label,sizeof r->label,"%s",
                 name && *name?name:(f->competition_type?"CUP":"LEAGUE"));
        /* v342 (user 27/11/2026): the managed club is already in the header: its column
         * now shows the OPPONENT, the right-hand column the matchday / round. */
        snprintf(r->first,sizeof r->first,"%.17s",
                 (const char *)opponent->team.teamName);
        snprintf(r->side,sizeof r->side,"%s",home?"(H)":"(A)");
        ui_ce_round_text(reg,f,manager,r->opponent,sizeof r->opponent);
        if(entry->state==EXP_FIXTURE_PLAYED) {
            snprintf(r->mark,sizeof r->mark,"%u-%u",
                home?(unsigned)entry->score.home:(unsigned)entry->score.away,
                home?(unsigned)entry->score.away:(unsigned)entry->score.home);
            r->scoreText=1u;
        } else snprintf(r->mark,sizeof r->mark,"V");
    }
    /* Only genuine weekly no-match stops between 1 July and the last
     * registered manager fixture. A match on the same day suppresses BREAK. */
    ExpandedWorldDate cursor={World_FirstYear(),7u,1u};
    int32_t lastStop=0;
    if(!ExpandedWorld_DateToIndex(cursor,&lastStop))goto done;
    const int32_t firstStop=lastStop; /* 1 July of the first year */
    for(unsigned week=0u;week<3800u && count+1u<capacity;++week) {
        ExpandedWorldDate stop={0};
        int32_t idx=0;
        if(!ExpandedWorld_NextSundayOrFixture(cursor,0,
                (ExpandedWorldDate){0},&stop) ||
           !ExpandedWorld_DateToIndex(stop,&idx) ||
           idx<=lastStop || idx>finalDay)break;
        const uint32_t key=ui_fixture_date_key(
            stop.year,stop.month,stop.day);
        unsigned exists=0u;
        /* v342 (user 27/11/2026): SEASON BREAK rows are FIXED by the calendar itself:
         * one per week (Monday..Sunday) in which the club has NO fixture, dated on
         * that Sunday. They never depend on today's date (the moving 'today' row is
         * gone), so they no longer appear or disappear while the clock advances. */
        for(uint32_t j=0u;j<reg->fixture_count && !exists;++j) {
            const ExpandedUniversalFixture *x=&reg->fixtures[j];
            if((ExpandedClubKey_Equal(x->home,manager) || ExpandedClubKey_Equal(x->away,manager)) &&
               x->day_index>idx-7 && x->day_index<=idx)exists=1u;
        }
        if(!exists) {
            UICompactFixture *r=&rows[count++];
            int in_course=0;
            if(national && league_country!=0xFFu) {
                /* the nation's domestic league (any division, CE type 0) has a
                 * match within the season span around this week */
                int32_t lo=INT32_MAX,hi=INT32_MIN;
                for(uint32_t j=0u;j<reg->fixture_count;++j) {
                    const ExpandedUniversalFixture *x=&reg->fixtures[j];
                    if(x->competition_type!=0u || x->country!=league_country)continue;
                    if(x->day_index<=idx && x->day_index>idx-120 && x->day_index>hi)hi=x->day_index;
                    if(x->day_index>idx-7 && x->day_index<idx+120 && x->day_index<lo)lo=x->day_index;
                }
                in_course=hi!=INT32_MIN && lo!=INT32_MAX;   /* matches before and after: season running */
            }
            r->dayKey=key;r->day=stop.day;r->month=stop.month;
            r->seasonBreak=1u;r->expandedBolivia=1u;
            snprintf(r->first,sizeof r->first,"%s",in_course?"SEASON IN COURSE":"SEASON BREAK");
        }
        cursor=stop;lastStop=idx;
    }
    /* v281: the blue cursor is ALWAYS on the line of the date shown now
     * (civil today). If neither a match nor a weekly stop falls on today
     * (e.g. 1 July, or after a DEBUG jump) a no-match line is added for
     * today, with the existing SEASON BREAK wording. Only inside the
     * season span [1 July .. last manager fixture]. */
    const uint32_t todayKey=ui_fixture_date_key(
        civil.today.year,civil.today.month,civil.today.day);
    qsort(rows,count,sizeof *rows,ui_ce_fixture_cmp);
    int focus=-1;
    uint64_t key=0u;
    for(uint32_t i=0u;i<count;++i)
        if(rows[i].dayKey==todayKey) {
            focus=(int)i;
            key=rows[i].eventId?rows[i].eventId:
                (0x8000000000000000ull|(uint64_t)todayKey);
            break;
        }
    if(focus<0 && count) {
        /* v342 (user 27/11/2026): no empty line is ever added. Every week of the
         * calendar has its own line(s) (matches, or one SEASON BREAK on Sunday): when
         * today has no line the cursor is on the line of TODAY'S WEEK (the last one
         * dated within the 6 days before today), else on the next line. */
        uint32_t best=count-1u,next=count;
        int32_t weekStart=today-6;
        ExpandedWorldDate ws={0};
        uint32_t weekKey=0u;
        if(ExpandedWorld_IndexToDate(weekStart,&ws))weekKey=ui_fixture_date_key(ws.year,ws.month,ws.day);
        for(uint32_t i=0u;i<count;++i)
            if((uint32_t)rows[i].dayKey>=(uint32_t)todayKey){next=i;break;}
        best=next<count?next:count-1u;
        if(next>0u && weekKey && (uint32_t)rows[next-1u].dayKey>=weekKey)best=next-1u;
        focus=(int)best;
        key=rows[best].eventId?rows[best].eventId:
            (0x8000000000000000ull|(uint64_t)rows[best].dayKey);
    }
    if(focus>=0)rows[focus].highlight=1u;
    ExpandedBoliviaCalendar_Update(
        &s_uiCountryCalendarView,count,focus,key);
    const unsigned shown=count<14u?count:14u;
    ui_draw_fixture_panel(shown);
    ui_bolivia_sync_scroll_hitboxes(ui_fixture_bottom_for_count(shown));
    ui_fixture_rows_drawn=shown;
    for(unsigned i=0u;i<shown;++i) {
        const int from=s_uiCountryCalendarView.page+(int)i;
        if(from>=0 && (uint32_t)from<count)
            ui_paint_compact_fixture(&rows[from],i);
    }
    fprintf(stderr,"[ce-calendar-view] club=%08lx fixtures=%lu rows=%lu "
        "now=%04u-%02u-%02u focus=%d source=CE_LEDGER readonly=1\n",
        (unsigned long)manager.stable_club,(unsigned long)selected,
        (unsigned long)count,(unsigned)civil.today.year,
        (unsigned)civil.today.month,(unsigned)civil.today.day,focus);
done:
    free(rows);
}
/* Merge the VISUAL representation of resident DPN/Copa fixtures; actual
 * scores, dates and the PLAY MATCH target still come only from OG.
 * The native arrow callbacks now move THIS visual page, never TSKC. */
static void ui_render_merged_calendar(void)
{
    if(_currentMenuPtr!=(uintptr_t)_contestMenu)return;
    if(ExpandedUniversalLive_Active() && _gameType==4u) {
        ui_render_ce_calendar();
        return; /* no obsolete OG TSKC or old-country season break */
    }
    if(!ui_bolivia_calendar_active()) {
        if(ui_country_calendar_active())
            ui_render_country_calendar();
        else ui_bolivia_restore_scroll_hitboxes();
        return;
    }
    /* Bolivia pilot: the complete DPN/Copa view is driven by civil
     * registry dates, NOT a presentation merge over TSKC native phases.
     * OG supplies only immutable pair DATA and real witnessed results. */
    /* 30 DPN + 16 Copa rows plus up to 54 verified Sunday stops.
     * Presentation only; OG journal/save has no such cap or rows. */
    UICompactFixture merged[30u+16u+54u];
    const unsigned capacity=(unsigned)(sizeof merged/sizeof merged[0]);
    unsigned count=0u;
    ExpandedBoliviaManagerFixture liga[30];
    const unsigned ligaCount=Expanded_OGWorld_BoliviaLeagueFixtures(
        liga,30u);
    unsigned ligaPlayed=0u;
    const int haveLeagueProgress=
        Expanded_OGWorld_BoliviaLeagueWitnessProgress(&ligaPlayed);
    ExpandedBoliviaManagerFixture cup[16],next;
    const unsigned cupCount=Expanded_OGWorld_BoliviaManagerFixtures(cup,16u);
    const int haveNext=Expanded_OGWorld_BoliviaManagerNext(&next);
    ExpandedBoliviaManagerFixture actionable={0};
    /* Same registry-based scheduler chooser as PLAY/SIMULATE.
     * The legacy manager TSKC sortKey never chooses an event date. */
    const int cupPlan=Expanded_BoliviaManagerActionableCup(&actionable);
    ExpandedWorldDate due={0};
    int cupFirst=0;
    extern int Expanded_BoliviaCareerReadNext(ExpandedWorldDate *,int *);
    const int verified=Expanded_BoliviaCareerReadNext(&due,&cupFirst)==1;
    /* If the action is blocked by an overdue/colliding OG fixture, no
     * row may appear actionable in blue. One shared reader decides both
     * the button and its visual calendar target. */
    const int actionableCup=verified && cupFirst && cupPlan==1;
    const int actionableLeague=verified && !cupFirst && cupPlan==0 &&
                               haveLeagueProgress && ligaPlayed<ligaCount;
    (void)due;
    unsigned focusMatches=0u;
    for(unsigned i=0u;i<ligaCount && count<capacity;++i) {
        const ExpandedBoliviaManagerFixture *f=&liga[i];
        const uint32_t key=ui_fixture_date_key(f->year,f->month,f->day);
        if(!key)continue;
        UICompactFixture *r=&merged[count++];
        memset(r,0,sizeof *r);
        r->expandedBolivia=1u;
        r->dayKey=key;r->day=f->day;r->month=f->month;
        r->highlight=actionableLeague && i==ligaPlayed;
        focusMatches+=(unsigned)r->highlight;
        snprintf(r->label,sizeof r->label,"DPN");
        snprintf(r->first,sizeof r->first,"ROUND %u",
                 (unsigned)f->serial+1u);
        snprintf(r->side,sizeof r->side,"%s",
                 f->home==_selTeamNumber?"(H)":"(A)");
        uint8_t hg=0u,ag=0u;
        const int score=Expanded_OGWorld_BoliviaLeagueScore(
            f,&hg,&ag);
        if(score==1) {
            const int home=f->home==_selTeamNumber;
            snprintf(r->mark,sizeof r->mark,"%u-%u",
                     home?(unsigned)hg:(unsigned)ag,
                     home?(unsigned)ag:(unsigned)hg);
            r->scoreText=1u;
        } else if(score<0) {
            snprintf(r->mark,sizeof r->mark,"?");
        } else {
            snprintf(r->mark,sizeof r->mark,"V");
        }
        snprintf(r->opponent,sizeof r->opponent,"%.17s",f->opponent);
    }
    BoliviaCupFixture ordered[BOLIVIA_CUP_GROUP_FIXTURES];
    const int groupDates=BoliviaCup_ChronologicalFixtures(ordered)==
                         BOLIVIA_CUP_GROUP_FIXTURES;
    const uint32_t first=count?merged[0].dayKey:0u;
    for(unsigned i=0u;i<cupCount && i<16u && count<capacity;++i) {
        const uint32_t key=ui_fixture_date_key(cup[i].year,
                                               cup[i].month,cup[i].day);
        if(!key)continue;
        /* Do not pin old cup games above the current scrolled league page.
         * Exception: a pending Copa fixture before the next league round
         * must never disappear from the manager's calendar. */
        if(first && key<first &&
           (!haveNext || cup[i].fixtureId!=next.fixtureId))continue;
        UICompactFixture *r=&merged[count++];
        memset(r,0,sizeof *r);
        r->dayKey=key;r->day=cup[i].day;r->month=cup[i].month;
        r->cup=1u;r->expandedBolivia=1u;
        r->highlight=actionableCup &&
            cup[i].year==actionable.year &&
            cup[i].month==actionable.month && cup[i].day==actionable.day &&
            cup[i].home==actionable.home && cup[i].away==actionable.away &&
            cup[i].stage==actionable.stage &&
            cup[i].serial==actionable.serial &&
            cup[i].fixtureId==actionable.fixtureId;
        focusMatches+=(unsigned)r->highlight;
        snprintf(r->label,sizeof r->label,"COPA");
        /* Same phase dictionary used by Competition Info. The 36/68px
         * native columns cannot fit the full competition title AND a
         * long stage: show COPA + phase, while the club viewer carries
         * the full name Copa Bolivia. Derby is a group-stage class. */
        unsigned phase=BOLIVIA_CUP_PHASE_GROUP;
        if(cup[i].stage==0u && groupDates && cup[i].serial<64u &&
           ordered[cup[i].serial].fixtureId==cup[i].fixtureId &&
           ordered[cup[i].serial].isDerby)
            phase=BOLIVIA_CUP_PHASE_DERBY;
        else if(cup[i].stage==1u && cup[i].serial<BOLIVIA_KO_FIXTURES)
            phase=BOLIVIA_CUP_PHASE_QUARTER+
                  (unsigned)kBoliviaKO2026[cup[i].serial].round;
        snprintf(r->first,sizeof r->first,"%s",BoliviaCup_PhaseName(phase));
        snprintf(r->side,sizeof r->side,"%s",
                 cup[i].home==_selTeamNumber?"(H)":"(A)");
        uint8_t goalsHome=0u,goalsAway=0u;
        const int score=Expanded_OGWorld_BoliviaManagerScore(
            &cup[i],&goalsHome,&goalsAway);
        if(score==1) {
            const unsigned managerHome=cup[i].home==_selTeamNumber;
            snprintf(r->mark,sizeof r->mark,"%u-%u",
                     managerHome?(unsigned)goalsHome:(unsigned)goalsAway,
                     managerHome?(unsigned)goalsAway:(unsigned)goalsHome);
            r->scoreText=1u;
        } else if(score<0) {
            snprintf(r->mark,sizeof r->mark,"?");
        } else {
            snprintf(r->mark,sizeof r->mark,"V");
        }
        snprintf(r->opponent,sizeof r->opponent,"%.17s",cup[i].opponent);
    }
    /* Same exact Sunday step used by manager FORWARD TIME. This augments
     * the calendar visually, never the resident OG fixture programme. */
    ExpandedLiveCalendarState civilForBreak;
    const int haveCivilForBreak=
        ExpandedWorldLive_CalendarState(&civilForBreak);
    const uint32_t todayKey=haveCivilForBreak?
        ui_fixture_date_key(civilForBreak.today.year,
                            civilForBreak.today.month,
                            civilForBreak.today.day):0u;
    if(ligaCount && haveCivilForBreak)
        ui_append_country_season_breaks(
            merged,&count,capacity,45u,liga[0].year,civilForBreak.today,
            verified,due,0u,0);
    for(unsigned i=1u;i<count;++i) {
        const UICompactFixture row=merged[i];
        unsigned j=i;
        while(j>0u && merged[j-1u].dayKey>row.dayKey) {
            merged[j]=merged[j-1u];--j;
        }
        merged[j]=row;
    }
    int focusRow=-1;
    uint64_t focusKey=0u;
    if((actionableCup || actionableLeague) && focusMatches!=1u) {
        /* Missing/duplicate OG identity: fail closed. Never highlight a
         * different or invented fixture merely to centre the viewport. */
        for(unsigned i=0u;i<count;++i)merged[i].highlight=0u;
    } else {
        /* A real no-match stop is the current scroll focus, not an OG
         * PLAY highlight; otherwise retain the next native fixture. */
        for(unsigned i=0u;i<count;++i)
            if(todayKey && merged[i].seasonBreak &&
               merged[i].dayKey==todayKey) {
                for(unsigned j=0u;j<count;++j)merged[j].highlight=0u;
                merged[i].highlight=1u;
                focusRow=(int)i;
                focusKey=((uint64_t)_selTeamNumber<<48) |
                         ((uint64_t)todayKey<<16) | UINT64_C(0x4000);
                break;
            }
        for(unsigned i=0u;focusRow<0 && i<count;++i)
            if(merged[i].highlight) {
            focusRow=(int)i;
            /* World 2627, manager club, real civil date + DPN/Copa kind
             * + chronological occurrence: stable across redraws but
             * changes after an actual resident OG result/next fixture. */
            focusKey=((uint64_t)_selTeamNumber<<48) |
                     ((uint64_t)merged[i].dayKey<<16) |
                     ((uint64_t)(merged[i].cup!=0u)<<15) |
                     (uint64_t)i;
            break;
        }
    }
    ExpandedBoliviaCalendar_Update(&s_uiBoliviaCalendarView,
                                    count,focusRow,focusKey);
    /* Do not invent blank rows at either chronological end.
     * When the club has fewer than fourteen native fixtures, shrink the
     * panel and move the original red-arrow hitbox with its real glyph.
     * The presentation page never changes any OG competition cursor. */
    const unsigned visibleRows=count<BOLIVIA_CALENDAR_VIEW_ROWS?
        count:BOLIVIA_CALENDAR_VIEW_ROWS;
    ui_draw_fixture_panel(visibleRows);
    ui_bolivia_sync_scroll_hitboxes(
        ui_fixture_bottom_for_count(visibleRows));
    ui_fixture_rows_drawn=visibleRows;
    for(unsigned row=0u;row<visibleRows;++row) {
        const int src=s_uiBoliviaCalendarView.page+(int)row;
        if(src>=0 && (unsigned)src<count)
            ui_paint_compact_fixture(&merged[src],row);
    }
}
static void ui_button(unsigned ordinal,const char *caption) {
    Menu *m=(Menu *)_currentMenu;
    if(!m || ordinal>=m->numEntries) return;
    MenuEntry *e=&_menuEntries[ordinal];
    if(e->isInvisible) return;
    int x=e->x,y=e->y,w=e->dwWidth,h=e->dwHeight;
    if(x<0 || y<0 || x+w>320 || y+h>256 || w<5 || h<8) return;
    int kind=ui_kind();
    /* Native CheckJobOffers sets bit13. Its 0..31 blink counter advances
     * from UpdateBlinkingMenuText at 50Hz. The Expanded full-menu repaint
     * must reflect that SAME flag or new offers appear completely static.
     * Never alter entry data, hitbox, focus or the OG job-offer callback. */
    extern uint16_t _menuTextBlinkCounter;
    const int offerFlash=ExpandedCareer_JobOfferFlashOn(
        (unsigned)kind,ordinal,e->stringFlags,
        _menuTextBlinkCounter,e->isDisabled);
    uint8_t fill=46;
    if((kind==1 && ordinal==10) || (kind==2 && ordinal==10) ||
       (kind==3 && ordinal==7)) fill=230;
    if((kind==2 && ordinal==11) || (kind==3 && ordinal==9)) fill=72;
    if(kind==5 || kind==6) fill=14;
    if(kind==8 && ordinal==9u){extern int Expanded_StartSquadPreviewActive(void);
        if(Expanded_StartSquadPreviewActive())fill=14;}
    if(kind==4 && ordinal==3) fill=14; /* ACCEPT: green */
    if(kind==4 && ordinal==4) fill=88; /* DECLINE: red */
    if(kind==4 && ordinal==5) fill=72; /* BACK: brown */
    if(kind==4 && ordinal==6) fill=72; /* less: brown */
    if(kind==4 && ordinal==7) fill=14; /* more: green */
    if(e->isDisabled) fill=46; /* readable, muted; callback stays disabled */
    if(offerFlash) fill=230; /* yellow native 50Hz pulse, no new timer */
    rect(x+1,y+1,w-2,h-2,fill);
    cb_box_outline(x,y,w,h,e->isDisabled?7:204);
    if(m->selectedEntry==e) ui_focus(x,y,w,h);
    uint8_t *font=_charTables[0];
    int fontHeight=font?*(uint16_t *)(void *)(font+CHARTABLE_CHARHEIGHT):8;
    if(fontHeight<5 || fontHeight>14) fontHeight=8;
    /* Center on the real original font metrics, not a hard-coded 8px.
     * The selection border never changes font, size, or text position. */
    int ty=y+(h-fontHeight)/2;
    if(ty<y+1) ty=y+1;
    ui_native_text(x+w/2,ty,w-10,e->isDisabled?7:
                   offerFlash?15:2,caption,0);
}
static void ui_record_status(char *out,size_t cap,int code) {
    if(code==0) snprintf(out,cap,"-");
    else if(code==1) snprintf(out,cap,"WINNERS");
    else if(code==2) snprintf(out,cap,"RUNNER-UP");
    else if(code==-100) snprintf(out,cap,"FINALIST");
    else if(code==-101) snprintf(out,cap,"SEMI-FINAL");
    else if(code==-102) snprintf(out,cap,"QUARTER-FINAL");
    else if(code==-103) snprintf(out,cap,"THIRD PLACE");
    else if(code==-104) snprintf(out,cap,"IN COMPETITION");
    else if(code==-105) snprintf(out,cap,"FOURTH PLACE");
    else if(code==-106) snprintf(out,cap,"-");
    else if(code>0) snprintf(out,cap,"POSITION %d",code);
    else if(code<=-110) snprintf(out,cap,"OUT ROUND %d",-code-110);
    else snprintf(out,cap,"POSITION %d",-code);
}
static void ui_record_render(void) {
    cb_blit(0,0,CB_W,CB_H,ui_record);
    /* Leave the manager and touchline fully visible on the upper left.
     * Every textual datum is drawn using SWOS's original sharp font. */
    rect(5,4,310,19,40);cb_box_outline(5,4,310,19,204);
    char line[96];
    snprintf(line,sizeof line,"MANAGEMENT RECORD - %.15s %.15s",
             (const char*)_managerNameBuffer,(const char*)_managerSurnameBuffer);
    ui_native_text(160,10,296,2,line,0);
    rect(123,27,192,78,40);cb_box_outline(123,27,192,78,204);
    rect(125,29,188,13,42);
    int empty=Expanded_UnemployedRecordIsEmpty();
    const SeasonInformations *si=&((const SeasonInformations*)_seasonInformationsArray)
                                  [_currentSeasonNumber<20?_currentSeasonNumber:0];
    unsigned season=1996u+(_currentSeasonNumber<20?_currentSeasonNumber:0);
    snprintf(line,sizeof line,"%u/%02u SEASON",season,(season+1u)%100u);
    ui_native_text(218,32,175,15,line,0);
    const char *country="-",*region="-";
    unsigned countryNo=si->clubNo>>8;
    if(!empty && countryNo<80 && _countriesTable[countryNo]) {
        country=(const char*)_countriesTable[countryNo]+1;
        region=Expanded_RegionForCountry((uint8_t)countryNo);
    } else if(!empty && countryNo>=80 && countryNo<=85) {
        country="NATIONAL";
        region=Expanded_RegionForCountry((uint8_t)countryNo);
    }
    const char *club=empty?"NO CLUB YET":(const char*)si->clubName;
    if(!club || !club[0]) club="NO CLUB YET";
    ui_native_text(129,45,53,15,"CLUB",-1);
    ui_native_text(307,45,119,2,club,1);
    ui_native_text(129,56,53,15,"COUNTRY",-1);
    ui_native_text(307,56,119,2,country,1);
    ui_native_text(129,67,53,6,"REGION",-1);
    ui_native_text(307,67,119,2,region,1);
    ui_native_text(129,78,53,15,"SALARY",-1);
    snprintf(line,sizeof line,"%c%lu / YR",Expanded_CurrencyGlyph(),
             (unsigned long)_expandedAnnualSalary);
    ui_native_text(307,78,119,2,empty?"-":line,1);
    snprintf(line,sizeof line,"SEASON %u OF %u",(unsigned)_currentSeasonNumber+1,
             (unsigned)_currentSeasonShowing+1);
    ui_native_text(218,92,176,15,line,0);
    rect(13,110,294,118,40);cb_box_outline(13,110,294,118,204);
    rect(15,112,290,14,42);
    ui_native_text(160,115,280,15,"SEASON PERFORMANCE",0);
    if(empty) {
        ui_native_text(160,153,275,2,"NO PREVIOUS CLUB RECORD",0);
        ui_native_text(160,169,275,15,"ACCEPT AN OFFER TO START",0);
    } else {
        const uint8_t *comps[]={si->leagueStrPtr,si->strPtr1,si->strPtr2,si->strPtr3};
        const int results[]={si->comp1Result,si->comp2Result,si->comp3Result,si->comp4Result};
        unsigned lines=0;
        for(unsigned i=0;i<4;i++) if(comps[i] && comps[i][0] && lines<4) {
            int y=130+(int)lines*11;
            if(lines&1) rect(16,y-1,288,10,42);
            ui_native_ellipsis(21,y,150,2,(const char*)comps[i],-1);
            if(si->managerStatus<0 && results[i]==-104)
                snprintf(line,sizeof line,"SACKED");
            else ui_record_status(line,sizeof line,results[i]);
            ui_native_text(300,y,120,(si->managerStatus<0 && results[i]==-104)?10:
                           results[i]==1?15:2,line,1);
            lines++;
        }
        if(!lines) ui_native_text(160,139,280,7,"COMPETITIONS NOT STARTED",0);
        rect(16,175,288,1,204);
        snprintf(line,sizeof line,"MATCHES %u   W %u   D %u   L %u",
                 (unsigned)si->totalGames,(unsigned)si->totalWins,
                 (unsigned)si->totalDrawn,(unsigned)si->totalLost);
        ui_native_text(160,181,280,2,line,0);
        if(si->bestScorerName[0]) {
            snprintf(line,sizeof line,"TOP SCORER %.18s - %u",
                     (const char*)si->bestScorerName,(unsigned)si->bestScorerNumGoals);
            ui_native_text(160,193,280,15,line,0);
        } else ui_native_text(160,193,280,7,"TOP SCORER -",0);
        snprintf(line,sizeof line,"CAREER TOTAL  %c%lu",Expanded_CurrencyGlyph(),
                 (unsigned long)_expandedCareerEarnings);
        ui_native_text(160,208,280,15,line,0);
        if(si->managerStatus<0) ui_native_text(160,218,280,10,"SACKED",0);
    }
    ui_button(1,"PREV");ui_button(2,"NEXT");ui_button(3,"EXIT");
}
/* SWOS 0.10.18: squad UI is a live view of the same PlayerFile objects
 * used by the original SquadAfterDrawCommon. No sample attributes from the
 * generated concept art, no JSON reread after the career has begun. */
extern uintptr_t _squadTeamFilePtr;
extern uint8_t _shortCountryNames[];
extern int32_t _newBalance;
extern const PlayerFile *Expanded_SquadRowPlayer(unsigned row);
extern unsigned Expanded_SquadRowFileIndex(unsigned row);
extern uint16_t _squadPrevSelectedPlayerIndex;
static ExpandedSquadSkills ui_player_skills(const PlayerFile *p) {
    ExpandedSquadSkills s={0};
    if(!p) return s;
    s.passing=(uint8_t)p->passing & 15u;
    s.velocity=((uint8_t)p->velocityHeading >> 4) & 15u;
    s.heading=(uint8_t)p->velocityHeading & 15u;
    s.tackling=((uint8_t)p->tacklingControl >> 4) & 15u;
    s.control=(uint8_t)p->tacklingControl & 15u;
    s.speed=((uint8_t)p->speedFinishing >> 4) & 15u;
    s.finishing=(uint8_t)p->speedFinishing & 15u;
    return s;
}
static void ui_star(int x,int y,uint8_t color) {
    static const uint8_t pixels[7]={0x04,0x15,0x0E,0x1F,0x0E,0x15,0x11};
    for(int dy=0;dy<7;dy++) for(int dx=0;dx<5;dx++)
        if(pixels[dy]&(1u<<(4-dx))) cb_plot(x+dx,y+dy,color);
}
static int s_squadStatsPopupOpen=0;
int Expanded_SquadPopupOpen(void) { return s_squadStatsPopupOpen; }
void Expanded_SquadPopupToggle(void) {
    if(Expanded_NominalMenuMode()==2)return; /* no fabricated player details */
    s_squadStatsPopupOpen=!s_squadStatsPopupOpen;
}
void Expanded_SquadPopupClose(void) { s_squadStatsPopupOpen=0; }

static void ui_player_cond(const PlayerFile *p,unsigned idx,uint8_t *morale,uint8_t *stamina)
{
    const TeamFileEx *t=(const TeamFileEx *)_squadTeamFilePtr;
    *morale=65u;*stamina=65u;
    if(t && p) {
        uint16_t tn=(uint16_t)(((uint16_t)t->team.countryNumber<<8)|t->team.teamOrdinal);
        (void)ExpPid_ConditionForSlot(tn,(uint8_t)idx,(const char *)p->playerName,p->nationality,morale,stamina);
    }
}
void Expanded_DrawRosterStatsPopup(const PlayerFile *p,const TeamFileEx *team,unsigned file,int y) {
    if(!p) return;
    ExpandedSquadSkills s=ui_player_skills(p);
    static const char *const names[7]={"PASSING","VELOCITY","HEADING","TACKLING",
                                      "CONTROL","SPEED","FINISHING"};
    unsigned values[7]={s.passing,s.velocity,s.heading,s.tackling,
                        s.control,s.speed,s.finishing};
    /* Two close columns (4+4), fully opaque right up to the outline.
     * Both keyboard/joypad focus and mouse hover use this same geometry. */
    const int x=EXP_SQUAD_TOOLTIP_X,w=EXP_SQUAD_TOOLTIP_W,
              h=EXP_SQUAD_TOOLTIP_H;
    rect(x,y,w,h,40); /* opaque border: no background visible through edges */
    cb_box_outline(x,y,w,h,204);
    rect(x+1,y+1,w-2,11,46);
    ui_native_ellipsis(x+4,y+4,w-72,15,(const char*)p->playerName,-1);
    char line[32];
    {
        int f=(int)(int8_t)p->form;
        if(f==(int8_t)PLAYER_FORM_TRIALIST)snprintf(line,sizeof line,"TRIAL");
        else if(f==(int8_t)PLAYER_FORM_RESERVE)snprintf(line,sizeof line,"RESERVE");
        else snprintf(line,sizeof line,"FORM %+d",f);
        ui_native_text(x+w-4,y+4,66,15,line,1);
    }
    for(unsigned i=0;i<7;i++) {
        int col=(int)(i/4u), yy=y+16+(int)(i%4u)*9;
        int xx=x+4+col*82;
        if(i%4u & 1u) rect(xx-1,yy,w/2-2,9,42);
        ui_native_text(xx,yy,53,2,names[i],-1);
        snprintf(line,sizeof line,"%u",values[i]);
        ui_native_text(xx+57,yy,12,15,line,1);
        int perf=(int)Expanded_TeamPerformancePct(_expandedCurrentForm,_expandedTeamMorale)-100;
        int delta=(int)((values[i]*(unsigned)(perf<0?-perf:perf)+50u)/100u);
        if(perf<0) delta=-delta;
        snprintf(line,sizeof line,"%+d",delta);
        ui_native_text(xx+61,yy,21,delta>0?3:(delta<0?10:2),line,-1);
    }
    {
        uint8_t mor=65u,sta=65u;
        if (team && file < 32u) {
            uint16_t tn=(uint16_t)(((uint16_t)team->team.countryNumber<<8)|team->team.teamOrdinal);
            (void)ExpPid_ConditionForSlot(tn,(uint8_t)file,(const char *)p->playerName,
                                          p->nationality,&mor,&sta);
        }
        int f=(int)(int8_t)p->form;
        unsigned forma=50u;
        if((uint8_t)p->form!=PLAYER_FORM_TRIALIST && (uint8_t)p->form!=PLAYER_FORM_RESERVE) {
            int x2=(f+100)*99/200+1;
            if(x2<1)x2=1;if(x2>100)x2=100;forma=(unsigned)x2;
        }
        const char *nm2[3]={"FORMA","MORALE","STANCHEZZA"};
        unsigned val2[3]={forma,mor,sta};
        for(unsigned j=0;j<3;++j) {
            int col=(int)(j&1u), yy=y+52+(int)(j/2u)*9;
            int xx=x+4+col*82;
            if(j&1u) rect(xx-1,yy,w/2-2,9,42);
            ui_native_text(xx,yy,65,2,nm2[j],-1);
            snprintf(line,sizeof line,"%u",val2[j]);
            ui_native_text(xx+67,yy,12,15,line,1);
        }
    }
}

/* Expanded team strengths (menu preview): FORZA ROSA = two equal-weight
 * averages: the best 11 players of the whole roster (all 16 OG + EXTRA,
 * no role/GK weight; GK 1.25 deferred to the algorithm) and all remaining
 * players. XI uses the current starting 11, equal weight, base without
 * modifiers and actual with role knowledge/form/morale/stamina. */
static unsigned ui_force_round(double v){return (unsigned)(v+0.5);}
void ExpandedTeam_ForzaRosa(const TeamFileEx *team,unsigned *best11_out,unsigned *others_out)
{
    /* Fixed best XI: 1 GK, 2 CD, 1 RB, 1 LB, 2 MF, 1 RW, 1 LW, 2 ST.
     * If a role is short, fill the remaining places with the best
     * unselected players of any role. All players (16 OG + EXTRA) are one
     * roster; equal weights, no goalkeeper 1.25 here (algorithm later). */
    struct { unsigned v; uint8_t pos,taken; } list[40];
    static const uint8_t want[8]={1u,1u,1u,2u,1u,1u,2u,2u};
    uint8_t missing[11]; unsigned nmiss=0u,m;
    const PlayerFile *extra[SQX_MAX]; uint16_t ids[SQX_MAX];
    unsigned n=0,i,j,r,raw,ne,sel=0u;
    unsigned long top=0,rest=0;
    if(best11_out)*best11_out=0u;
    if(others_out)*others_out=0u;
    if(!team)return;
    for(i=0;i<16u;++i) {
        const PlayerFile *pf=&team->players[i];
        if(!pf->playerName[0] || (uint8_t)pf->playerName[0]==0xFFu)continue;
        list[n].v=(unsigned)ExpandedPlayerValue_Base(pf);
        list[n].pos=(uint8_t)(((uint8_t)pf->positionAndFace&PF_POSITION_MASK)>>PF_POSITION_SHIFT);
        list[n].taken=0u;++n;
    }
    raw=((unsigned)team->team.countryNumber<<8)|(unsigned)team->team.teamOrdinal;
    ne=SquadExtras_PeekBenchRoster((uint16_t)raw,extra,ids);
    for(i=0;i<ne && n<40u;++i) if(extra[i]) {
        list[n].v=(unsigned)ExpandedPlayerValue_Base(extra[i]);
        list[n].pos=(uint8_t)(((uint8_t)extra[i]->positionAndFace&PF_POSITION_MASK)>>PF_POSITION_SHIFT);
        list[n].taken=0u;++n;
    }
    if(!n)return;
    for(r=0u;r<8u;++r) {
        unsigned need=want[r];
        while(need--) {
            unsigned best=UINT_MAX,bv=0u;
            for(i=0u;i<n;++i)
                if(!list[i].taken && list[i].pos==r && (best==UINT_MAX || list[i].v>bv)) {
                    best=i;bv=list[i].v;
                }
            if(best==UINT_MAX) {
                if(nmiss<11u)missing[nmiss++]=(uint8_t)r;
                continue;
            }
            list[best].taken=1u;++sel;top+=list[best].v;
        }
    }
    /* Missing role places: first use a player of an adjacent role (same
     * adjacency as role knowledge 40%), then fall back to any remaining. */
    for(m=0u;m<nmiss && sel<11u && sel<n;++m) {
        unsigned best=UINT_MAX,bv=0u;
        for(i=0u;i<n;++i)
            if(!list[i].taken && ExpandedPlayerValue_RolesAdjacent(missing[m],list[i].pos) &&
               (best==UINT_MAX || list[i].v>bv)) {best=i;bv=list[i].v;}
        if(best!=UINT_MAX) {
            list[best].taken=1u;++sel;top+=list[best].v;
        }
    }
    while(sel<11u && sel<n) {
        unsigned best=UINT_MAX,bv=0u;
        for(i=0u;i<n;++i)
            if(!list[i].taken && (best==UINT_MAX || list[i].v>bv)) {best=i;bv=list[i].v;}
        if(best==UINT_MAX)break;
        list[best].taken=1u;++sel;top+=list[best].v;
    }
    for(i=0u;i<n;++i)if(!list[i].taken)rest+=list[i].v;
    {
        unsigned rem=n-sel;
        if(best11_out && sel)*best11_out=(unsigned)((top*2u+sel)/(2u*sel));
        if(others_out && rem)*others_out=(unsigned)((rest*2u+rem)/(2u*rem));
    }
}
void Expanded_PreMatchXiForce(const TeamFileEx *team,unsigned *actual_out,unsigned *base_out)
{
    double asum=0.0,bsum=0.0; unsigned i,n=0u;
    for(i=0;i<11u;++i) {
        const PlayerFile *p=Expanded_SquadRowPlayer(i);
        unsigned role;
        int sr;
        if(!p)continue;
        role=((uint8_t)p->positionAndFace&PF_POSITION_MASK)>>PF_POSITION_SHIFT;
        sr=ExpandedPlayerValue_SlotRole(team,i);
        if(sr>=0)role=(unsigned)sr;
        else if(i==0u)role=0u;
        { uint8_t mor=65u,sta=65u; ui_player_cond(p,(unsigned)i,&mor,&sta);
        asum+=(double)ExpandedPlayerValue_Actual(p,(uint8_t)role,(int8_t)p->form,mor,sta); }
        bsum+=(double)ExpandedPlayerValue_Base(p);
        ++n;
    }
    *actual_out=n?ui_force_round(asum/(double)n):0u;
    *base_out=n?ui_force_round(bsum/(double)n):0u;
}

/* FORZA ROSA overlay on club list buttons (World/Start/CE pool lists).
 * Layout, hitboxes and names stay untouched; only a small value is drawn
 * inside the right edge of the existing entry. */
static const TeamFileEx *s_clubOverlayTeams[64];
static unsigned s_clubOverlayCount;
void ExpandedClubList_SetOverlay(const TeamFileEx *const *teams,unsigned n)
{
    unsigned i;
    s_clubOverlayCount=0u;
    if(!teams)return;
    if(n>64u)n=64u;
    for(i=0u;i<n;++i)s_clubOverlayTeams[i]=teams[i];
    s_clubOverlayCount=n;
}
void ExpandedClubList_DrawForce(MenuEntry *entry)
{
    extern uintptr_t _currentMenuPtr;
    extern uint8_t _chooseTeamsFriendlyMenu[],_selectTeamsForTacticsMenu[];
    extern void *_teamsPtrTable[];
    extern uint8_t _teamsIndex[];
    extern uint16_t _chooseTeamsFriendly_numTeamsInLeagueList;
    extern uint16_t _chooseTeamsFriendly_leftListNumEntries,
                    _chooseTeamsFriendly_middleListNumEntries;
    extern uint8_t *_charTables[];
    const TeamFileEx *team=NULL;
    uint8_t *ct;
    char buf[8];
    if(!entry || entry->content!=ENTRY_STRING || entry->isInvisible)return;
    if(_currentMenuPtr==(uintptr_t)_chooseTeamsFriendlyMenu &&
       entry->ordinal>=7u && entry->ordinal<55u) {
        unsigned d0=entry->ordinal-7u;
        if(d0>=16u) {
            if(d0>=32u) {
                d0-=16u;d0+=_chooseTeamsFriendly_middleListNumEntries;
            }
            d0-=16u;d0+=_chooseTeamsFriendly_leftListNumEntries;
        }
        if(d0<_chooseTeamsFriendly_numTeamsInLeagueList) {
            unsigned idx=(uint16_t)(int16_t)(int8_t)_teamsIndex[d0];
            team=(const TeamFileEx*)_teamsPtrTable[idx];
        }
    } else if(_currentMenuPtr==(uintptr_t)_selectTeamsForTacticsMenu && entry->fg) {
        unsigned i;
        for(i=0u;i<s_clubOverlayCount && !team;++i) {
            const TeamFileEx *t=s_clubOverlayTeams[i];
            char nm[18];
            if(!t)continue;
            snprintf(nm,sizeof nm,"%.17s",(const char*)t->team.teamName);
            if(!strcmp((const char*)entry->fg,nm))team=t;
        }
    }
    if(!team)return;
    {
        unsigned best11=0u,others=0u;
        ExpandedTeam_ForzaRosa(team,&best11,&others);
        snprintf(buf,sizeof buf,"%u/%u",best11,others);
    }
    ct=_charTables[0];
    if(!ct)return;
    {
        const unsigned h=*(uint16_t *)(ct+CHARTABLE_CHARHEIGHT);
        const int y=(int)entry->y+(entry->dwHeight>=h?(int)((entry->dwHeight-h)/2u):0);
        const int right=(int)entry->x+(int)entry->dwWidth-2;
        if(right<2)return;
        DrawMenuTextRightAligned((uint16_t)right,(uint16_t)y,15,(uint8_t*)buf,ct);
    }
}

static void ui_squad_render(void) {
    cb_blit(0,0,CB_W,CB_H,ui_squad);
    /* Two independent layers: complete new stadium art below; SWOS-native
     * interactive UI frames, player data and popups drawn above each frame.
     * No generated lettering is baked into the playable UI. */
    rect(3,79,314,152,40);cb_box_outline(3,79,314,152,204);
    rect(5,81,310,12,46);
    for(int row=0;row<17;row++)
        rect(6,96+row*8,308,8,(row&1)?40:42);
    rect(3,234,314,20,40);cb_box_outline(3,234,314,20,204);
    const int nominal=Expanded_NominalMenuMode()==2;
    extern int Expanded_StartSquadPreviewActive(void);
    const int startPreview=Expanded_StartSquadPreviewActive();
    TeamFileEx *team=nominal?NULL:(TeamFileEx*)(uintptr_t)_squadTeamFilePtr;
    if(!nominal && !team) return;
    char line[96];
    if(!nominal && !startPreview && team) {
        unsigned xa=0u,xb=0u,fr=0u,fo=0u;
        Expanded_PreMatchXiForce(team,&xa,&xb);
        ExpandedTeam_ForzaRosa(team,&fr,&fo);
        rect(92,69,136,10,40);
        snprintf(line,sizeof line,"ROSA %u/%u  XI %u/%u",fr,fo,xa,xb);
        ui_native_text(160,70,128,15,line,0);
    }
    rect(92,3,136,18,40);cb_box_outline(92,3,136,18,204);
    ui_native_text(160,8,128,15,"VIEW SQUAD",0);
    rect(94,30,132,17,40);cb_box_outline(94,30,132,17,204);
    ui_native_text(160,35,126,15,nominal?Expanded_NominalClubName():(const char*)team->team.teamName,0);
    unsigned country=nominal?255u:team->team.countryNumber;
    if(nominal) {
        snprintf(line,sizeof line,"(%s)",Expanded_NominalCountryName());
        rect(94,49,132,19,40);cb_box_outline(94,49,132,19,204);
        ui_native_text(160,55,128,15,line,0);
    } else if(country<96) {
        extern void *_countriesTable[];
        if(_countriesTable[country]) {
            snprintf(line,sizeof line,"(%.24s)",(const char*)_countriesTable[country]+1);
            /* Country shares the same baseline and height as FORM/MORALE. */
            rect(94,49,132,19,40);cb_box_outline(94,49,132,19,204);
            ui_native_text(160,55,128,15,line,0);
        }
    }
    rect(231,3,85,18,40);cb_box_outline(231,3,85,18,204);
    /* The actual balance and chosen game currency, never a fixed mockup. */
    int64_t bank=_newBalance;
    uint64_t absBank=(uint64_t)(bank<0?-bank:bank);
    if(nominal||startPreview)snprintf(line,sizeof line,"BANK NO DATA");
    else if(absBank<1000000u)
        snprintf(line,sizeof line,"BANK %s%c%lu,%03lu",bank<0?"-":"",
                 Expanded_CurrencyGlyph(),(unsigned long)(absBank/1000u),
                 (unsigned long)(absBank%1000u));
    else snprintf(line,sizeof line,"BANK %s%c%lu.%01luM",bank<0?"-":"",
                  Expanded_CurrencyGlyph(),(unsigned long)(absBank/1000000u),
                  (unsigned long)((absBank/100000u)%10u));
    ui_native_text(273,8,79,15,line,0);
    /* Header: star column replaces the old top-skills string. */
    ui_native_text(11,81,15,15,"#",-1);
    ui_native_text(31,81,108,15,"NAME",-1);
    ui_native_text(141,81,22,15,"POS",-1);
    ui_native_text(166,81,33,15,!nominal&&_isSquadViewMode?"GOALS":"SKILL",-1);
    ui_native_text(200,81,30,15,"NAT",-1);
    ui_native_text(237,81,20,15,"G",-1);
    ui_native_text(265,81,45,15,"VALUE",-1);
    Menu *m=(Menu *)_currentMenu;
    unsigned selected=99;
    if(m && m->selectedEntry && m->selectedEntry->ordinal>=28 &&
       m->selectedEntry->ordinal<=44)
        selected=(unsigned)m->selectedEntry->ordinal-28u;
    const PlayerFile *selectedPlayer=NULL;
    static const char *const posNames[]={"G","RB","LB","D","RW","LW","M","A"};
    for(unsigned i=0;i<17;i++) {
        if(nominal){
            const char *name=Expanded_NominalPlayerName(i);
            if(!name)continue;
            const int y=Expanded_SquadRowY(i);
            if(selected==i)rect(10,y-2,300,8,11);
            /* Identical existing columns; only real nominal data. */
            ui_native_text(24,y,17,2,"-",1);
            ui_native_ellipsis(31,y,108,2,name,-1);
            ui_native_text(145,y,20,2,"-",-1);
            ui_native_text(179,y,31,2,"-",0);
            ui_native_text(201,y,30,2,"-",-1);
            ui_native_text(244,y,22,2,"-",0);
            ui_native_text(311,y,48,2,"-",1);
            continue;
        }
        extern const PlayerFile *Expanded_StartSquadPlayer(unsigned);
        const PlayerFile *p=startPreview?Expanded_StartSquadPlayer(i):Expanded_SquadRowPlayer(i);
        if(!p) continue;
        int y=Expanded_SquadRowY(i);
        /* Pending swap is orange-red, even when the cursor moves away.
         * The focused row is blue with white SIDE markers only: no white
         * horizontal line is allowed to slice through player-name glyphs. */
        unsigned fileIndex=startPreview?0xffffu:Expanded_SquadRowFileIndex(i);
        int swapping=!startPreview && _squadPrevSelectedPlayerIndex!=0xFFFFu &&
                     fileIndex==_squadPrevSelectedPlayerIndex;
        if(swapping) {
            rect(10,y-2,300,8,72);
        } else if(selected==i) {
            rect(10,y-2,300,8,11);
        } else if ((((unsigned)p->positionAndFace & PF_POSITION_MASK)>>PF_POSITION_SHIFT)==0) {
            rect(10,y-2,300,8,48); /* muted teal: goalkeeper */
        }
        if(((((unsigned)p->positionAndFace & PF_POSITION_MASK)>>PF_POSITION_SHIFT)==0)) {
            rect(11,y-1,3,6,15); /* keeper marker survives selected-row highlighting */
        }
        if(selected==i) selectedPlayer=p;
        snprintf(line,sizeof line,"%u",(unsigned)(uint8_t)p->shirtNumber);
        ui_native_text(24,y,17,2,line,1);
        ui_native_ellipsis(31,y,76,2,(const char*)p->playerName,-1);
        unsigned pos=((unsigned)p->positionAndFace & PF_POSITION_MASK)>>PF_POSITION_SHIFT;
        ui_native_text(145,y,20,2,posNames[pos<8?pos:0],-1);
        ExpandedSquadSkills skills=ui_player_skills(p);
        unsigned stars=ExpandedSquad_Stars(skills,pos,(uint8_t)p->price);
        if(_isSquadViewMode) {
            unsigned sum=0;
            for(unsigned j=0;j<4;j++) sum+=(unsigned)p->goalStats[j];
            snprintf(line,sizeof line,"%u",sum);
            ui_native_text(179,y,31,15,line,0);
        } else for(unsigned j=0;j<5;j++) ui_star(164+(int)j*6,y,j<stars?15:0);
        unsigned nat=(uint8_t)p->nationality;
        if(nat<96) {
            char shortNat[8];
            snprintf(shortNat,sizeof shortNat,"%.3s",(char*)_shortCountryNames+nat*3u);
            ui_native_text(201,y,30,2,shortNat,-1);
        }
        unsigned goals=(unsigned)p->goalStats[0]+p->goalStats[1]+
                       p->goalStats[2]+p->goalStats[3];
        snprintf(line,sizeof line,"%u",goals);
        ui_native_text(244,y,22,2,line,0);
        /* Temporary debug: forza attuale (con forma) / forza base (abilita' e ruolo). */
        {
            unsigned base=ExpandedPlayerValue_Base(p);
            unsigned actualRole=pos;
            int sr=ExpandedPlayerValue_SlotRole(team,i);
            if(sr>=0)actualRole=(unsigned)sr;
            uint8_t mor=65u,sta=65u;ui_player_cond(p,i,&mor,&sta);
            unsigned actual=ExpandedPlayerValue_Actual(p,(uint8_t)actualRole,(int8_t)p->form,mor,sta);
            snprintf(line,sizeof line,"%u/%u",actual,base);
            ui_native_text(109,y,32,15,line,-1);
        }
        /* The original formatter applies loans, reserves, trialists and
         * market prices; no hand-written replacement money calculations. */
        uint8_t value[80]={0};
        FormatPlayerValueOrStatusText((uint8_t*)p-sizeof(TeamFile),value);
        ui_native_text(311,y,48,2,(const char*)value,1);
    }
    /* Team-wide form and morale, both percentage + shared five-face scale. */
    rect(5,49,84,19,40);cb_box_outline(5,49,84,19,204);
    if(nominal||startPreview)snprintf(line,sizeof line,"FORM NO DATA");
    else snprintf(line,sizeof line,"FORM %u%%",(unsigned)_expandedCurrentForm);
    ui_native_text(37,55,65,15,line,0);
    if(!nominal&&!startPreview)cb_mood_face(80,58,_expandedCurrentForm);
    rect(231,49,85,19,40);cb_box_outline(231,49,85,19,204);
    if(nominal||startPreview)snprintf(line,sizeof line,"MORALE NO DATA");
    else snprintf(line,sizeof line,"MORALE %u%%",(unsigned)_expandedTeamMorale);
    ui_native_text(265,55,72,15,line,0);
    if(!nominal&&!startPreview)cb_mood_face(307,58,_expandedTeamMorale);
    if(nominal){
        unsigned total=Expanded_NominalSquadCount(),first=Expanded_NominalSquadOffset()+1u;
        unsigned last=first+16u;if(last>total)last=total;
        snprintf(line,sizeof line,"PLAYERS %u-%u / %u",first,last,total);
        ui_native_text(9,242,134,2,line,-1);
        ui_button(9,startPreview?"ACCEPT":"EXIT");
        return;
    }
    if(startPreview){
        extern unsigned Expanded_StartSquadCount(void),Expanded_StartSquadOffset(void);
        unsigned total=Expanded_StartSquadCount(),first=Expanded_StartSquadOffset()+1u;
        unsigned last=first+16u;if(last>total)last=total;
        snprintf(line,sizeof line,"PLAYERS %u-%u / %u",first,last,total);
        ui_native_text(9,242,134,2,line,-1);
    }else if(team->team.coachName[0]) {
        snprintf(line,sizeof line,"COACH: %.22s",(const char*)team->team.coachName);
        ui_native_ellipsis(9,242,134,2,line,-1);
    }
    if(_isSquadViewMode) ui_button(11,"BACK");
    else if(!_menuEntries[8].isInvisible) ui_button(8,"GOALS");
    if(!_menuEntries[6].isInvisible) ui_button(6,"TRAINING");
    { extern int Expanded_OfferSquadReadOnly(void);
      if(startPreview)ui_button(9,"ACCEPT");
      else if(!Expanded_OfferSquadReadOnly()) {
          if(!_menuEntries[9].isInvisible) ui_button(9,"EXIT");
          if(!_menuEntries[10].isInvisible) ui_button(10,"EXIT");
      }
    }
    if(selectedPlayer && !_isSquadViewMode && s_squadStatsPopupOpen) Expanded_DrawRosterStatsPopup(selectedPlayer,team,Expanded_SquadRowFileIndex(selected),Expanded_SquadTooltipY(selected));
}
void Expanded_UI_After(void) {
    if(!ui_load()) return;
    int kind=ui_kind();
    if(kind!=8) s_squadStatsPopupOpen=0;
    if(kind==8) {
        ui_squad_render();
    } else if(kind==7) {
        ui_record_render();
    } else if(kind==5) {
        /* Exact first approved welcome composition: full-bleed arrival
         * illustration, central message, side-by-side live approval boxes,
         * and a single centred CONTINUE button. */
        cb_blit(0,0,CB_W,CB_H,ui_welcome);
        /* Crisp original SWOS font, same approved title rectangle. */
        rect(81,4,158,18,40);
        cb_box_outline(81,4,158,18,204);
        ui_native_text(160,9,148,2,"WELCOME TO THE CLUB",0);
        rect(23,156,274,67,40);
        cb_box_outline(21,154,278,70,204);
        char line[96],name[28],club[40];
        snprintf(name,sizeof name,"%.22s",(const char *)_managerSurnameBuffer);
        /* The actual managed club, never the example club in the artwork. */
        /* TeamFileEx starts with TeamFile; use the typed name accessor. */
        extern const char *Expanded_CurrentClubName(void);
        const int nominal=Expanded_NominalMenuMode()==3;
        snprintf(club,sizeof club,"%.28s",nominal?Expanded_NominalClubName():Expanded_CurrentClubName());
        snprintf(line,sizeof line,"DEAR MR %.19s,",name);
        ui_native_text(160,160,260,6,line,0);
        ui_native_text(160,172,260,15,"WE ARE DELIGHTED TO WELCOME YOU AS",0);
        snprintf(line,sizeof line,"THE NEW MANAGER OF %.25s",club);
        ui_native_text(160,182,260,15,line,0);
        ui_native_text(160,192,260,15,"WE TRUST YOU WILL LEAD US TO SUCCESS.",0);
        rect(28,203,124,16,42);cb_box_outline(28,203,124,16,204);
        rect(168,203,124,16,42);cb_box_outline(168,203,124,16,204);
        if(nominal)snprintf(line,sizeof line,"FANS LIKING NO DATA");
        else snprintf(line,sizeof line,"FANS LIKING %u%%",(unsigned)_expandedFanMood);
        ui_native_text(90,207,116,2,line,0);
        if(nominal)snprintf(line,sizeof line,"BOARD LIKING NO DATA");
        else snprintf(line,sizeof line,"BOARD LIKING %u%%",(unsigned)_expandedBoardMood);
        ui_native_text(230,207,116,2,line,0);
        ui_button(6,nominal?"ACCEPT CONTRACT":"CONTINUE");
    } else if(kind==6) {
        /* Full-screen dismissal: no previous career/unemployed frame visible
         * behind the art, including while the menu is dismissed. */
        cb_blit(0,0,CB_W,CB_H,ui_sacked);
        ui_button(0,"RETURN UNEMPLOYED");
    } else if(kind==4) {
        /* The *first* office/contract concept now covers ALL 320x256 pixels,
         * including the desk, windows and background behind the buttons.
         * Repaint its baked-in sample values with live native-font data.
         * Preserve its top title, window, chairman, contract, crest, trophy
         * and table composition. All seven actions remain real MenuEntries. */
        cb_blit(0,0,CB_W,CB_H,ui_offer);
        rect(81,3,158,18,40);
        cb_box_outline(81,3,158,18,204);
        ui_native_text(160,8,148,2,"CLUB OFFER",0);
        rect(81,21,158,10,40);
        ui_native_text(160,22,150,15,"A CLUB WANTS TO HIRE YOU",0);
        /* Same compact top-center information card as the first concept,
         * enlarged slightly to accommodate actual long club names. */
        rect(81,31,158,53,40);
        rect(83,33,154,11,40);
        rect(83,45,154,11,42);
        rect(83,57,154,11,40);
        rect(83,69,154,12,42);
        cb_box_outline(81,31,158,53,204);
        rect(83,44,154,1,191);
        rect(83,56,154,1,191);
        rect(83,68,154,1,191);
        ui_native_text(89,35,54,15,"CLUB:",-1);
        ui_native_text(148,35,84,2,Expanded_OfferClub(),-1);
        ui_native_text(89,47,54,15,"COUNTRY:",-1);
        ui_native_text(148,47,84,2,Expanded_OfferCountry(),-1);
        ui_native_text(89,59,54,6,"REGION:",-1);
        ui_native_text(148,59,84,2,Expanded_OfferRegion(),-1);
        ui_native_text(89,71,54,15,"DIVISION:",-1);
        char info[96],base[32],ask[32];
        snprintf(info,sizeof info,"%u",Expanded_OfferDivision());
        ui_native_text(148,71,84,2,info,-1);
        /* A rejection is visible without hiding the original club offer. */
        if(Expanded_OfferStatus()[0]) {
            rect(69,136,182,11,40);
            cb_box_outline(69,136,182,11,204);
            ui_native_text(160,138,174,6,Expanded_OfferStatus(),0);
        }
        ui_offer_annual(base,sizeof base,Expanded_OfferBaseWeekly());
        ui_offer_annual(ask,sizeof ask,Expanded_OfferDemandWeekly());
        /* Match the original screenshot's salary card and +/- selector,
         * but use yearly figures. No fixed EUR/GBP label is baked in. */
        rect(56,148,206,39,40);
        cb_box_outline(56,148,206,39,204);
        rect(58,162,202,1,6);
        snprintf(info,sizeof info,"SALARY OFFER: %s / YEAR",base);
        ui_native_text(160,152,194,2,info,0);
        rect(112,166,96,17,14);
        cb_box_outline(112,166,96,17,204);
        ui_native_text(160,170,88,2,ask,0);
        /* Buttons follow the FIRST concept's two-column, two-row layout,
         * with the BACK button centered at the bottom. Native focus frames
         * and onSelect callbacks are unchanged, including keyboard +/-.
         */
        ui_button(6,"-"); ui_button(7,"+");
        ui_button(1,"VIEW SQUAD");
        ui_button(2,"VIEW COMPETITIONS");
        ui_button(3,"ACCEPT"); ui_button(4,"DECLINE");
        ui_button(5,"BACK");
    } else if(kind==1) {
        Menu *m=(Menu *)_currentMenu;
        if(!m) return;
        /* The stock menu draws an old masked panel and highlight shadow.
         * Repaint the whole approved artwork after the native menu pass,
         * then paint our actual clickable entries on top. */
        cb_blit(0,0,CB_W,CB_H,ui_title);
        for(unsigned i=1;i<=16 && i<m->numEntries;i++) {
            MenuEntry *e=&_menuEntries[i];
            if(e->isInvisible) continue;
            const char *name=ui_main_labels[i-1];
            /* Continue/Replay and Save are still conditional, not fake buttons. */
            if((i==11 || i==12) && e->fg &&
               e->fg!=(uintptr_t)0xFFFFFFFFu)
                name=(const char *)(uintptr_t)e->fg;
            ui_button(i,name);
        }
        ui_native_text(43,246,110,15,Build_DisplayVersion(),0);
    } else if(kind==2) {
        Menu *m=(Menu *)_currentMenu;
        if(!m) return;
        /* Repaint approved art to remove stock selection/font ghosts.
         * The InputText edit buffer is read below, including the caret. */
        cb_blit(0,0,CB_W,CB_H,ui_career);
        /* Compact form over undistorted manager-arrival illustration. */
        ui_native_text(261,110,108,2,"NEW CAREER",0);
        static const char *const fields[]={
            "TITLE","NAME","SURNAME","NATION","ROLE","AGE (18-70)","FAME"};
        static const unsigned ord[]={3,4,5,7,9,15,13};
        const char *values[]={
            (const char *)_managerSexBuffer,
            (_menuEntries[4].fg && _menuEntries[4].fg!=(uintptr_t)0xFFFFFFFFu)?
                (const char *)(uintptr_t)_menuEntries[4].fg:(const char *)_managerNameBuffer,
            (_menuEntries[5].fg && _menuEntries[5].fg!=(uintptr_t)0xFFFFFFFFu)?
                (const char *)(uintptr_t)_menuEntries[5].fg:(const char *)_managerSurnameBuffer,
            (_menuEntries[7].fg && _menuEntries[7].fg!=(uintptr_t)0xFFFFFFFFu)?
                (const char *)(uintptr_t)_menuEntries[7].fg:"---",
            _coachOrPlayer?"COACH":"PL/COACH",_expandedAgeText,_expandedManagerFameText
        };
        for(unsigned i=0;i<7;i++) {
            MenuEntry *e=&_menuEntries[ord[i]];
            ui_restore_rect(ui_career,e->x,e->y,e->dwWidth,e->dwHeight);
            /* Native SWOS glyphs sit a little above their nominal sprite box.
             * Use a 3px top inset in the 12px fields to visually center
             * both labels and editable values without altering the font. */
            int y=e->y+3;
            static const int labelWidth[]={38,34,49,44,34,84,32};
            static const int valueWidth[]={66,74,58,66,74,20,78};
            ui_native_text(207,y,labelWidth[i],2,fields[i],-1);
            ui_native_text(314,y,valueWidth[i],15,values[i]?values[i]:"",1);
            if(m->selectedEntry==e) ui_focus(e->x,e->y,e->dwWidth,e->dwHeight);
        }
        ui_button(10,_expandedManagerFameText[0]=='U'?"START UNEMPLOYED":"CHOOSE TEAM");
        ui_button(11,"BACK");
        ui_button(1,"LOAD LIVERPOOL");
    } else if(kind==3) {
        const int nominal=Expanded_NominalMenuMode()==1;
        if(nominal){
            char manager[64];
            snprintf(manager,sizeof manager,"%.22s %.22s",(const char*)_managerNameBuffer,(const char*)_managerSurnameBuffer);
            ui_native_text(57,8,100,15,manager,0);
            ui_native_text(168,8,110,15,Expanded_NominalClubName(),0);
            ui_native_text(271,8,84,15,"2026/27",0);
            rect(5,39,310,151,40);cb_box_outline(5,39,310,151,204);
            ui_native_text(160,107,296,15,"COMPETITIONS: NO DATA",0);
        } else if(_currentMenuPtr==(uintptr_t)_contestMenu) {
            ui_render_merged_calendar();
            ui_fixture_finish_panel();
        }
        int unemployed=_currentMenuPtr==(uintptr_t)Expanded_UnemployedCalendarPointer();
        /* Fixture rows are now rendered once per entry by the compact
         * calendar renderer, with bounded columns and no stock overpaint. */
        static const char *const defaultLabels[12]={
            "TRANSFERS","JOB OFFERS","CLUB BUSINESS","PLAY MATCH",
            "SQUAD","EXIT","NEXT MATCH","COMPETITIONS","VIEW WORLD",
            "NEXT MATCH","COMPETITIONS","EXIT"};
        for(unsigned i=4;i<=15;i++) {
            MenuEntry *e=&_menuEntries[i];
            if(e->isInvisible || (unemployed && i!=7 && i!=9 && i!=10 && i!=11 && i!=12)) continue;
            const char *name=defaultLabels[i-4];
            if(unemployed && i==7)
                name="FORWARD TIME";
            else if(unemployed && i==11)
                name="DEBUG WORLD";
            else if(unemployed && i==12)
                name="RECORD";
            /* The live game can change captions without altering the callback. */
            else if(e->fg && e->fg!=(uintptr_t)0xFFFFFFFFu)
                name=(const char *)(uintptr_t)e->fg;
            /* A NEW native job offer can arrive after the default button
             * had said NO OFFERS. The original menu sets blinking bit13,
             * but does not necessarily rewrite the foreground caption.
             * Show a short explicit label using that SAME native flag. */
            if(!unemployed && i==5u && !e->isDisabled &&
               (e->stringFlags & (uint16_t)(1u<<13)))
                name="NEW OFFERS";
            /* The full native text is too long for a 90px pixel-art key.
             * Only shorten its VISUAL label, not the original onSelect. */
            if(!unemployed && (i==11 || i==14)) name="COMPETITIONS";
            ui_button(i,name);
        }
        if(nominal)return; /* no manager calendar or synthetic date */
        char date[48];
        if(_currentMenuPtr==(uintptr_t)Expanded_UnemployedCalendarPointer()) {
            extern void Expanded_UnemployedDate(char *,size_t);
            Expanded_UnemployedDate(date,sizeof date);
        } else
            Expanded_FormatCurrentCareerDate(date,sizeof date);
        /* Native font, inside the top-right 126px date textbox, away from
         * all fixture rows (which begin below y=39). */
        ui_native_text(252,24,118,15,date,0);
        /* Copa events are interleaved as YELLOW calendar rows above;
         * no disconnected yellow banner outside the fixture list. */
    }
}


/* Called after an original SWOS partial DrawMenuItem. Without this hook,
 * LEFT/RIGHT nationality/fame changes and moving the focus would leave
 * stale pixel-art text or a ghost selection frame until a full redraw. */
void Expanded_UI_Partial(MenuEntry *entry) {
    (void)entry;
    if(!ui_load()) return;
    int kind=ui_kind();
    if(kind==1 || kind==2 || kind==4 || kind==5 || kind==6 || kind==7 || kind==8) {
        Expanded_UI_Before();
        Expanded_UI_After();
    } else if(kind==3) {
        const uint8_t *art=_currentMenuPtr==(uintptr_t)Expanded_UnemployedCalendarPointer()?ui_unemployed:ui_calendar;
        ui_restore_rect(art,5,191,310,65);
        ui_restore_rect(art,190,20,127,15);
        Expanded_UI_After();
    }
}

#else
int Expanded_UI_Active(void) {return 0;}
void Expanded_UI_Prepare(void) {}
void Expanded_UI_Before(void) {}
void Expanded_UI_After(void) {}
void Expanded_UI_Partial(MenuEntry *entry) {(void)entry;}
#endif

/* Squad popup input: only active while the Expanded squad screen is open. */
int Expanded_UI_IsSquadScreen(void) { return ui_kind()==8; }
/* Business WAGES and MAINTENANCE details: immediate X toggle, like SQUAD. */
int Expanded_UI_IsBusinessScreen(void) {
    return _currentMenuPtr==(uintptr_t)_expandedClubOverviewMenu;
}
void Expanded_BusinessPopupToggle(void) {
    if(!Expanded_UI_IsBusinessScreen()) return;
    Menu *menu=(Menu *)_currentMenu;
    unsigned focused=menu && menu->selectedEntry ?
                     menu->selectedEntry->ordinal : 0u;
    /* X only opens the selected finance detail, immediately; all other
     * popups close. Moving focus away also clears the former open state. */
    if(focused==12) {
        _expandedBusinessMaintenancePopupMode=2;
        _expandedBusinessTravelPopupMode=2;
        _expandedBusinessStaffPopupMode=
            _expandedBusinessStaffPopupMode==1?2:1;
    } else if(focused==13) {
        _expandedBusinessStaffPopupMode=2;
        _expandedBusinessMaintenancePopupMode=2;
        _expandedBusinessTravelPopupMode=
            _expandedBusinessTravelPopupMode==1?2:1;
    } else if(focused==11) {
        _expandedBusinessStaffPopupMode=2;
        _expandedBusinessTravelPopupMode=2;
        _expandedBusinessMaintenancePopupMode=
            _expandedBusinessMaintenancePopupMode==1?2:1;
    } else return;
    /* Repaint on this controller or keyboard X event, not a later tick. */
    extern void DrawMenu(void);
    DrawMenu();
}


/* This API keeps pointer hit tests and rendering in agreement. */
int Expanded_BusinessUsesApprovedUI(void) {
#ifdef SWOS_SDL_BUILD
    return cb_load_assets() && cb_use_approved;
#else
    return 0;
#endif
}
/* B closes the visible X popup first; the next B returns to the calendar. */
void Expanded_BusinessBack(void) {
    if(!Expanded_UI_IsBusinessScreen()) return;
    if(_expandedBusinessStaffPopupMode==1 ||
       _expandedBusinessMaintenancePopupMode==1 ||
       _expandedBusinessTravelPopupMode==1) {
        _expandedBusinessStaffPopupMode=2;
        _expandedBusinessMaintenancePopupMode=2;
        _expandedBusinessTravelPopupMode=2;
        extern void DrawMenu(void);
        DrawMenu();
    } else SetExitMenuFlag();
}
