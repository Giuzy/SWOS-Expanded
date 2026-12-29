#include "expanded_transfer_agreements.h"
/* SWOS Expanded 0.3 — optional career profile, deliberately isolated from
 * gameplay, Amiga audio and SWOS physics. Windows/Linux native builds only.
 * OpenSWOS remains copyright Ben Baker and contributors (GPL).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "menu_system.h"
#include "game_types.h"
#include "diy_competition.h"
#include "career_status.h"
#include "world.h"
#include "expanded_world_time.h"
#include "platform_sdl.h"   /* PlatformInitOptions: the currency in SWOS.ini */
#include "expanded_debug_month.h" /* pure target-date calculation only */
#include "expanded_debug.h"
#ifdef SWOS_SDL_BUILD
#include <SDL.h>
#endif
#include "expanded_world_live.h"
#include "expanded_ce_engine.h"
#include "expanded_competition_coordinator.h"
#ifdef SWOS_SDL_BUILD
#include "expanded_universal_live.h" /* old OG cup auto writer is not 2627 authority */
#endif
#include "expanded_midseason_join.h"
#include "swos_io.h"
#include "career_params.h"
#include "string_utils.h"
extern void Currency_Set(const char *name);

static int s_waitAccepted=0;
static int s_unemployedHadClub=0;
static int s_unemployedRecordOpen=0;
uint8_t _expandedManagerStartAge = 35;
uint32_t _expandedAnnualSalary = 30000;
uint32_t _expandedCareerEarnings = 0;
uint16_t _expandedPaidSeasons = 0;
uint8_t _expandedHallRecorded = 0;
char _expandedAgeCaption[] = "AGE (18-70)";
char _expandedAgeText[12] = "35";
char _expandedHallCaption[] = "HALL OF FAME";
char _expandedHallLines[5][64] = {{0}};

extern uint8_t _expandedManagerFame;
extern uint16_t _currentSeasonShowing;
extern uint16_t _winCupBonusCount;
extern uint16_t _minorTrophyBonusCount;
extern uint16_t _majorTrophyBonusCount;
extern uint8_t _managerNameBuffer[];
extern uint8_t _managerSurnameBuffer[];
extern int32_t _jobOfferFunds;
extern uint8_t _expandedHallMenu[];

static uint8_t s_currency = 0; /* 0=GBP, 1=EUR, 2=USD */
char _expandedCurrencyLabel[] = "CURRENCY";
char _expandedCurrencyText[16] = "POUNDS";
static const char *const s_currencyNames[] = {"POUNDS", "EUROS", "DOLLARS"};
static const char *const s_currencyCodes[] = {"pound", "euro", "dollar"};
unsigned char Expanded_CurrencyGlyph(void) {
    return s_currency == 1 ? 0x9D : (s_currency == 2 ? '$' : 0x9C);
}
/* v342 (user 27/11/2026): the currency lives in SWOS.ini ([general] currency =
 * pound | euro | dollar), the same key the base game reads; Expanded_Currency.txt
 * is no longer read or written. The CURRENCY button changes and saves the ini. */
extern PlatformInitOptions *g_arcadeOpts;
extern const char *g_arcadeIniPath;
extern void Settings_Save(const PlatformInitOptions *opts, const char *path);
static void currency_apply(void) {
    strcpy(_expandedCurrencyText, s_currencyNames[s_currency]);
    Currency_Set(s_currencyCodes[s_currency]);
}
void Expanded_CurrencyLoad(void) {
    const char *v = g_arcadeOpts ? g_arcadeOpts->currency : "";
    s_currency = 0;
    if (!strncmp(v, "euro", 4)) s_currency = 1;
    else if (!strncmp(v, "dollar", 6)) s_currency = 2;
    currency_apply();
}
void Expanded_CurrencyMenuInit(void) { currency_apply(); }
void Expanded_CurrencyChange(MenuEntry *entry) {
    s_currency = (uint8_t)((s_currency + 1) % 3);
    currency_apply();
    if (g_arcadeOpts && g_arcadeIniPath) {
        snprintf(g_arcadeOpts->currency, sizeof g_arcadeOpts->currency, "%s", s_currencyCodes[s_currency]);
        Settings_Save(g_arcadeOpts, g_arcadeIniPath);
    } else fprintf(stderr, "[expanded04] cannot save currency: settings not loaded\n");
    CallDrawMenuItem(entry);
}

void Expanded_SetAgeText(void) {
    snprintf(_expandedAgeText, sizeof _expandedAgeText, "%u",
             (unsigned)_expandedManagerStartAge);
}

void Expanded_StartCareer(void) {
    extern void Expanded_EconomyReset(void);
    extern uint8_t _expandedContractPremiumPct, _expandedSuccessfulRaises;
    uint8_t premium=_expandedContractPremiumPct,raises=_expandedSuccessfulRaises;
    Expanded_EconomyReset();
    if(s_waitAccepted) { /* pending signed offer, saved before InitCareer */
        _expandedContractPremiumPct=premium;
        _expandedSuccessfulRaises=raises;
    }
    _careerParams.num_seasons = (uint16_t)(85u - _expandedManagerStartAge);
    _expandedAnnualSalary = 30000u + (uint32_t)_expandedManagerFame * 5000u;
    _expandedCareerEarnings = 0;
    _expandedPaidSeasons = 0;
    _expandedHallRecorded = 0;
    Expanded_SetAgeText();
    fprintf(stderr,"[expanded03] career started: age=%u fame=%u salary=%lu\n",
            (unsigned)_expandedManagerStartAge,(unsigned)_expandedManagerFame,
            (unsigned long)_expandedAnnualSalary);
}

/* The original JobOffer.amountOffered is CLUB TRANSFER FUNDS, not a wage.
 * We derive a separate fixed annual salary from that budget. */
uint32_t Expanded_ComputeSalary(uint32_t clubFunds) {
    uint32_t budgetPart = clubFunds == UINT32_MAX ? 30000u : clubFunds / 500u;
    if (budgetPart > 250000u) budgetPart = 250000u;
    uint32_t result = 20000u + budgetPart + (uint32_t)_expandedManagerFame * 5000u;
    return result > 350000u ? 350000u : result;
}
void Expanded_AcceptSalary(uint32_t clubFunds) {
    _expandedAnnualSalary = Expanded_ComputeSalary(clubFunds);
    fprintf(stderr,"[expanded03] accepted job salary GBP %lu/year\n",
            (unsigned long)_expandedAnnualSalary);
}
const char *Expanded_OfferSalaryCaption(void) {
    static char b[64];
    snprintf(b,sizeof b,"SALARY %c%lu / YEAR", Expanded_CurrencyGlyph(),
             (unsigned long)Expanded_ComputeSalary((uint32_t)_jobOfferFunds));
    return b;
}
const char *Expanded_CareerProfileCaption(void) {
    static char b[80];
    unsigned age = (unsigned)_expandedManagerStartAge + (unsigned)_currentSeasonShowing;
    snprintf(b,sizeof b,"AGE %u  SALARY %c%lu/YEAR", age,
             Expanded_CurrencyGlyph(), (unsigned long)_expandedAnnualSalary);
    return b;
}
void Expanded_CompleteSeason(void) {
    /* Career Continue is the season-completion gate. Guard against double
     * payment if the same menu is revisited before the season counter moves. */
    uint16_t finished = (uint16_t)(_currentSeasonShowing + 1);
    if (_expandedPaidSeasons >= finished) return;
    uint32_t addition = _expandedAnnualSalary;
    if (UINT32_MAX - _expandedCareerEarnings < addition)
        _expandedCareerEarnings = UINT32_MAX;
    else
        _expandedCareerEarnings += addition;
    _expandedPaidSeasons = finished;
    fprintf(stderr,"[expanded03] season %u salary %lu earnings %lu\n",
            (unsigned)finished,(unsigned long)addition,
            (unsigned long)_expandedCareerEarnings);
}
int Expanded_ShouldRetire(void) {
    return (unsigned)_expandedManagerStartAge + (unsigned)_currentSeasonShowing + 1u >= 85u;
}

static void hall_path(char *buf,size_t n) {
    snprintf(buf,n,"%s/HallOfFame_Expanded.tsv",swos_user_dir());
}
static void sanitize(char *dest,size_t n,const uint8_t *src) {
    size_t j=0;
    for(size_t i=0;src && i<20 && src[i] && j+1<n;i++) {
        unsigned char c=src[i];
        if(c=='\t'||c=='\r'||c=='\n') c=' ';
        if(c<32||c>126) c='?';
        dest[j++]=(char)c;
    }
    dest[j]=0;
}
void Expanded_RecordRetirement(void) {
    if (_expandedHallRecorded) return;
    char path[1200],first[32],last[32];
    hall_path(path,sizeof path);
    sanitize(first,sizeof first,_managerNameBuffer);
    sanitize(last,sizeof last,_managerSurnameBuffer);
    FILE *f=fopen(path,"a");
    if(!f) {
        fprintf(stderr,"[expanded03] cannot open HallOfFame: %s\n",path);
        return;
    }
    unsigned trophies=(unsigned)_winCupBonusCount +
        (unsigned)_minorTrophyBonusCount + (unsigned)_majorTrophyBonusCount;
    fprintf(f,"%s %s\t%u\t%u\t%lu\t%u\n",first,last,
            (unsigned)_expandedManagerFame,
            (unsigned)_expandedManagerStartAge+(unsigned)_expandedPaidSeasons,
            (unsigned long)_expandedCareerEarnings,trophies);
    fclose(f);
    _expandedHallRecorded=1;
    fprintf(stderr,"[expanded03] hall recorded: %s %s earnings=%lu trophies=%u\n",
            first,last,(unsigned long)_expandedCareerEarnings,trophies);
}

typedef struct HallRecord {
    char name[48];
    unsigned age,trophies;
    uint32_t earnings;
} HallRecord;

void Expanded_HallInit(void) {
    HallRecord top[5]={0};
    for(int i=0;i<5;i++) strcpy(_expandedHallLines[i],"--");
    char path[1200],line[256];
    hall_path(path,sizeof path);
    FILE *f=fopen(path,"r");
    if(!f) {
        strcpy(_expandedHallLines[0],"NO COMPLETED CAREERS");
        return;
    }
    while(fgets(line,sizeof line,f)) {
        HallRecord cur={0};
        unsigned fame=255;
        unsigned long earnings=0;
        if(sscanf(line,"%47[^\t]\t%u\t%u\t%lu\t%u",
                  cur.name,&fame,&cur.age,&earnings,&cur.trophies)!=5 || fame!=0)
            continue; /* Hall only ranks careers begun at fame zero. */
        cur.earnings=(uint32_t)earnings;
        for(int i=0;i<5;i++) {
            if(cur.earnings>top[i].earnings ||
               (cur.earnings==top[i].earnings && cur.trophies>top[i].trophies)) {
                for(int j=4;j>i;j--) top[j]=top[j-1];
                top[i]=cur;break;
            }
        }
    }
    fclose(f);
    for(int i=0;i<5;i++) if(top[i].name[0])
        snprintf(_expandedHallLines[i],sizeof _expandedHallLines[i],
                 "%d %.17s %c%lu T %u",i+1,top[i].name,
                 Expanded_CurrencyGlyph(), (unsigned long)top[i].earnings,top[i].trophies);
}
void Expanded_ShowHall(void) {
    ShowMenu(_expandedHallMenu);
}

/* Expanded 0.10: the unemployed screen uses a cloned copy of the original
 * packed contest menu. No fake custom buttons or alternate panel geometry. */
#include <time.h>
extern uint8_t *Expanded_UnemployedCalendarMenu(void);
extern uint8_t _expandedClubOfferMenu[];
extern uint8_t _expandedOfferPreviewMenu[];
extern uint8_t _teamFileBuffer[];
extern uint16_t _teamsLoaded;
extern int16_t LoadTeamFile(uint16_t extNumber);
extern void DrawMenu(void);
extern void SetExitMenuFlag(void);
extern uint16_t DrawMenuTextCentered(uint16_t,uint16_t,uint16_t,uint8_t *,uint8_t *);
extern void *_charTables[];
extern void *_countriesTable[262];
extern MenuEntry _menuEntries[];
extern uint8_t _currentMenu[];
extern uint16_t _fireResetFlag;
extern int32_t Team_IsOutsideLeague(const TeamFile *team);
extern void Expanded_FormatDate(char *,size_t,unsigned,unsigned);
extern void Expanded_FormatCivilDate(char *,size_t,ExpandedWorldDate);
static unsigned s_waitWeeks=0;
static unsigned s_nextOfferWeek=0;
/* Test-only F12+7: consumed on the NEXT genuine FORWARD TIME menu action.
 * Never run DrawMenu or native OG callbacks from SDL's event pump. */
static unsigned s_debug_wait_jump_years=0;
static int s_debug_month_once; /* transient button request; never saved */
static int s_debug_june30_once; /* transient direct-to-boundary debug action */
/* F12+8: 70 native OG years in independent menu frames (one civil clock). */
static unsigned s_ogStressRemaining,s_ogStressDone;
static ExpandedWorldDate s_ogStressTarget;
void Expanded_OGStress_Reset(void)
{
    s_debug_wait_jump_years=0;
    s_debug_month_once=0;
    s_debug_june30_once=0;
    s_ogStressRemaining=0;s_ogStressDone=0;
    memset(&s_ogStressTarget,0,sizeof s_ogStressTarget);
#ifdef SWOS_SDL_BUILD
    ExpandedDebug_OfferWeekReset(); /* never inherit debug from new career */
#endif
}
unsigned Expanded_OGStress_Done(void){return s_ogStressDone;}
unsigned Expanded_OGStress_Remaining(void){return s_ogStressRemaining;}
void Expanded_DebugArmFiveYearUnemployment(void) {
    extern uintptr_t _currentMenuPtr;
    if(_currentMenuPtr!=(uintptr_t)Expanded_UnemployedCalendarMenu()) {
        fprintf(stderr,"[debug-unemployed] F12+7 requires UNEMPLOYED CALENDAR\n");
        return;
    }
    s_debug_wait_jump_years=5u;
    { const char *jy=getenv("SWOS_DEBUG_JUMP_YEARS");
      if(jy && jy[0]=='1' && !jy[1])s_debug_wait_jump_years=1u;
    }
    fprintf(stderr,"[debug-unemployed] armed +%u CALENDAR YEARS: "
                   "press FORWARD TIME once; not +260 approximate weeks; "
                   "OG cups still unverified\n",s_debug_wait_jump_years);
}
/* F12+8: actual 70-season OG progression (not the retired LWE stress).
 * Explicit user action, on a disposable unemployed career; the next
 * genuine FORWARD TIME runs the same OG world code as normal gameplay.
 * Not a headless simulation and not proof of manager/player retirements. */
void Expanded_DebugArmSeventyYearOG(void) {
    extern uintptr_t _currentMenuPtr;
    if(_currentMenuPtr!=(uintptr_t)Expanded_UnemployedCalendarMenu()) {
        fprintf(stderr,"[og-stress] ARM REFUSED: UNEMPLOYED ONLY\n");
        return;
    }
    s_debug_wait_jump_years=70u;
    fprintf(stderr,"[og-stress] ARMED years=70 press FORWARD TIME once "
                   "(LIVE CAREER TIME WILL ADVANCE; use a NEW test career)\n");
}

static uint16_t s_waitTeam=0;
static uint8_t s_waitCountry=8;
static uint8_t s_waitLeague=0;
static char s_waitTeamName[40]="";
static char s_waitCountryName[40]="";
static TeamFileEx s_offerSnapshot;
static int s_offerSnapshotValid=0;
static char s_previewPlayers[16][28];
static char s_previewTeams[16][24];
static unsigned s_previewCount=0;
static unsigned s_previewMode=0; /* 1=squad, 2=competitions; no synthetic external catalogue */
static char s_waitRegionName[24]="EUROPE";
static uint32_t s_offerBaseWeekly=0,s_offerDemandWeekly=0,s_offerAgreedWeekly=0;
static uint32_t s_offerStep=100;
static unsigned s_offerRejections=0;
static char s_offerStatus[64]="";
extern uint8_t _expandedManagerFame;
extern QualifyingGroup _europeTable,_africaTable,_southAmericaTable,
    _northAmericaTable,_asiaTable,_oceaniaTable;
const char *Expanded_RegionForCountry(uint8_t country) {
    const QualifyingGroup *groups[]={&_europeTable,&_africaTable,&_southAmericaTable,
        &_northAmericaTable,&_asiaTable,&_oceaniaTable};
    static const char *names[]={"EUROPE","AFRICA","SOUTH AMERICA",
        "NORTH AMERICA","ASIA","OCEANIA"};
    for(unsigned g=0;g<6;g++) {
        const uint8_t *countries=World_ContinentCountries((uint8_t)(80+g));
        if(!countries) countries=groups[g]->countries;
        for(unsigned i=0;i<44 && countries[i]!=255;i++)
            if(countries[i]==country) return names[g];
    }
    return "WORLD";
}
/* Weekly offer uses the real club's average player value, division and the
 * manager's reputation. It is a separate wage, NEVER the transfer budget. */
static void offer_reset_terms(void) {
    unsigned total=0;
    for(unsigned i=0;i<16;i++) total+=(uint8_t)s_offerSnapshot.players[i].price;
    unsigned quality=total/16;
    unsigned leagueBonus=s_waitLeague<5 ? (5-s_waitLeague)*350u : 0;
    uint32_t weekly=250u+quality*20u+leagueBonus+(unsigned)_expandedManagerFame*150u;
    if(weekly<250) weekly=250;
    if(weekly>12000) weekly=12000;
    weekly=((weekly+25u)/50u)*50u;
    s_offerBaseWeekly=s_offerDemandWeekly=weekly;
    s_offerStep=(weekly/10u+25u)/50u*50u;
    if(s_offerStep<50u) s_offerStep=50u;
    s_offerRejections=0;
    s_offerStatus[0]=0;
}
uint32_t Expanded_OfferBaseWeekly(void) {return s_offerBaseWeekly;}
uint32_t Expanded_OfferDemandWeekly(void) {return s_offerDemandWeekly;}
unsigned Expanded_OfferRejections(void) {return s_offerRejections;}
const char *Expanded_OfferRegion(void) {return s_waitRegionName;}
const char *Expanded_OfferClub(void) {return s_waitTeamName;}
const char *Expanded_OfferCountry(void) {return s_waitCountryName;}
unsigned Expanded_OfferDivision(void) {return (unsigned)s_waitLeague+1;}
const char *Expanded_OfferStatus(void) {return s_offerStatus;}
int Expanded_UnemployedOfferAccepted(void) {return s_waitAccepted;}
void Expanded_CommitNegotiatedSalary(void) {
    if(s_waitAccepted && s_offerAgreedWeekly) {
        _expandedAnnualSalary=s_offerAgreedWeekly*52u;
        fprintf(stderr,"[expanded14] negotiated salary %lu/year\n",
                (unsigned long)_expandedAnnualSalary);
    }
}

static unsigned s_randomState=1;
static unsigned next_random(void) {
    s_randomState ^= s_randomState << 13;
    s_randomState ^= s_randomState >> 17;
    s_randomState ^= s_randomState << 5;
    return s_randomState;
}
static unsigned next_delay(void) {return 1u + next_random()%5u;}
/* Do not reload team files from a modal menu callback. LoadTeamFile mutates
 * shared career/team buffers; the offer and its previews must be snapshots.
 * In particular, league=4 often means NON-LEAGUE, not fifth division: such a
 * club crashes InitializeNewSeason when used as a career team. */
static int offer_is_valid(void) {
    const TeamFile *t=&s_offerSnapshot.team;
    return s_offerSnapshotValid && s_waitTeam &&
           t->countryNumber==s_waitCountry &&
           t->teamOrdinal==(uint8_t)s_waitTeam &&
           ((s_waitTeam>>8)==s_waitCountry) &&
           t->league==s_waitLeague &&
           !Team_IsOutsideLeague(t);
}
/* Revalidate against the actual file only AFTER the modal stack has returned.
 * The source file can have changed since an offer was displayed. */
static int verify_offer_in_file(void) {
    if(!offer_is_valid() || LoadTeamFile(s_waitCountry)!=0) return 0;
    unsigned count=*(const uint16_t*)_teamFileBuffer;
    if(!count || count>256) return 0;
    const TeamFileEx *teams=(const TeamFileEx*)(_teamFileBuffer+2);
    for(unsigned i=0;i<count;i++) {
        const TeamFile *t=&teams[i].team;
        if(t->countryNumber==s_waitCountry &&
           t->teamOrdinal==(uint8_t)s_waitTeam &&
           t->league==s_waitLeague && !Team_IsOutsideLeague(t))
            return 1;
    }
    return 0;
}
static void cache_offer_roster(void) {
    for(unsigned i=0;i<16;i++)
        snprintf(s_previewPlayers[i],sizeof s_previewPlayers[i],"%.22s",
                 (const char*)s_offerSnapshot.players[i].playerName);
}
static void cache_offer_league(const TeamFileEx *teams,unsigned count) {
    s_previewCount=0;
    for(unsigned i=0;i<count && s_previewCount<16;i++) {
        const TeamFile *t=&teams[i].team;
        if(t->countryNumber!=s_waitCountry || t->league!=s_waitLeague ||
           Team_IsOutsideLeague(t)) continue;
        snprintf(s_previewTeams[s_previewCount++],sizeof s_previewTeams[0],
                 "%.17s",(const char*)t->teamName);
    }
}
/* After matches have been played, a mid-season vacancy is plausible
 * chiefly at a struggling club. The pilot standings are provisional:
 * this is an offer-selection guard, NOT a second competition engine.
 * Before league play, or without a valid pilot table, preserve the
 * existing small-club fallback rather than inventing standings. */
static int offer_candidate_struggling(uint16_t club,
                                     const ExpandedLiveRow *rows,
                                     uint32_t count,int ranked) {
    if (!ranked) return 1;
    for (uint32_t i=0;i<count;i++)
        if (rows[i].club==club)
            return i>=count/2u;
    return 0; /* never offer a missing club on ranked data */
}
#define EXP_OFFER_MAX_STANDINGS 32u
static unsigned unemployed_season_year(unsigned weeks);
/* 16/12/2026 (user): an unemployed manager gets contracts from the lowest level of every country whose
 * competitions are in the game, not only of countries with four divisions. A level made of parallel groups
 * is listed in offer_levels.json; otherwise it is the last division. */
static const char *offer_levels_text(void) {
    static char text[4096];
    static int loaded=0;
    if(!loaded) {
        FILE *f=fopen("data_json/worlds/2627/competitions/offer_levels.json","rb");
        size_t n=f?fread(text,1,sizeof text-1,f):0;
        if(f)fclose(f);
        text[n]='\0';loaded=1;
    }
    return World_Current()==WORLD_2627?text:"";
}
static int offer_level_listed(uint8_t country,uint8_t *out,int cap) {
    const char *text=offer_levels_text();
    char key[24];
    snprintf(key,sizeof key,"\"country\": %u,",(unsigned)country);
    const char *at=strstr(text,key);
    at=at?strchr(at,'['):NULL;
    int count=0;
    while(at && *at && *at!=']' && count<cap) {
        ++at;
        while(*at==' ')++at;
        if(*at>='0' && *at<='9') {
            out[count++]=(uint8_t)strtoul(at,NULL,10);
            while(*at>='0' && *at<='9')++at;
        }
    }
    return count;
}
static int offer_country_implemented(uint8_t country) {
    if(World_Current()!=WORLD_2627)return 0;
    for(uint32_t i=0;i<ExpCe_DefinitionCount();++i) {
        const ExpCeDef *d=ExpCe_DefinitionAt(i);
        /* every league has a CE record: only authored competitions mark an inserted country */
        if(d && d->world==(uint16_t)WORLD_2627 && d->country==country && d->origin!=EXP_CE_ORIGIN_LEAGUE)return 1;
    }
    return 0;
}
/* The division indices an unemployed manager can be hired from in `country`; 0: the country offers no jobs. */
static int offer_divisions(uint8_t country,uint8_t *out,int cap) {
    unsigned maxLeague=0,divisionCount=0;
    for(uint32_t l=0;l<ExpandedWorldLive_Leagues();++l) {
        uint8_t c=0,d=0,n=0,registered=0;
        if(ExpandedWorldLive_DivisionStatus(l,&c,&d,&n,&registered) &&
           c==country && registered && n>=2u) {
            ++divisionCount;
            if(d>maxLeague) maxLeague=d;
        }
    }
    int count=offer_level_listed(country,out,cap);
    /* no league record of its own (its leagues are competitions of the CE): the listed level is the answer */
    if(!divisionCount)return count;
    if(divisionCount<4u && !offer_country_implemented(country))return 0;
    if(!count){out[0]=(uint8_t)maxLeague;count=1;}
    return count;
}
static int offer_in_level(uint8_t league,const uint8_t *level,int n) {
    for(int i=0;i<n;++i)if(level[i]==league)return 1;
    return 0;
}
/* Team files that can offer a job: the scheduled leagues, plus the countries whose leagues exist only as
 * competitions ("ce_only" in offer_levels.json; their file number is the country number). */
static uint32_t offer_files(uint8_t *files,uint32_t cap) {
    uint32_t n=ExpandedWorldLive_OfferFiles(files,cap);
    const char *at=offer_levels_text();
    while((at=strstr(at,"\"ce_only\": "))!=NULL && n<cap) {
        const unsigned country=(unsigned)strtoul(at+11,NULL,10);
        uint32_t i=0;
        while(i<n && files[i]!=country)++i;
        if(country && country<256u && i==n)files[n++]=(uint8_t)country;
        at+=11;
    }
    return n;
}
/* Test hook (tools/data_compiler/game_check.py): which countries would offer a job to an unemployed manager. */
void Expanded_OfferAudit(void) {
    if(!getenv("SWOS_HARNESS_OFFER_AUDIT"))return;
    uint8_t files[256];
    const uint32_t numFiles=offer_files(files,256u);
    { extern void Expanded_ViewerAudit(const char *); Expanded_ViewerAudit("first-contract"); }
    fprintf(stderr,"[offers-audit] files=%u leagues=%u\n",(unsigned)numFiles,(unsigned)ExpandedWorldLive_Leagues());
    for(uint32_t f=0;f<numFiles;++f) {
        uint8_t level[16];
        const uint8_t worldCountry=World_FileCountry(files[f]);
        const int n=offer_divisions(worldCountry,level,16);
        if(!n)continue;
        _teamsLoaded=0;
        if(LoadTeamFile(files[f])!=0)continue;
        unsigned count=*(const uint16_t*)_teamFileBuffer,candidates=0;
        if(!count || count>256)continue;
        const TeamFileEx *teams=(const TeamFileEx*)(_teamFileBuffer+2);
        for(unsigned i=0;i<count;i++)
            if(teams[i].team.countryNumber==files[f] && !Team_IsOutsideLeague(&teams[i].team) &&
               offer_in_level(teams[i].team.league,level,n))++candidates;
        fprintf(stderr,"[offers-audit] country=%u file=%u levels=%d first=%u candidates=%u\n",
                (unsigned)worldCountry,(unsigned)files[f],n,(unsigned)level[0],candidates);
    }
    _teamsLoaded=0;
}
static void choose_small_club(void) {
    uint8_t files[256];
    const uint32_t numFiles=offer_files(files,256u);
    if (!numFiles) {
        fprintf(stderr,"[offers] no scheduled country file in Living World\n");
        s_waitTeam=0;s_offerSnapshotValid=0;
        return;
    }
    unsigned start=next_random()%numFiles;
    s_waitTeam=0;
    s_offerSnapshotValid=0;
    {
        const char *pilot=getenv("SWOS_HARNESS_OFFER_COUNTRY");
        const unsigned want=pilot&&*pilot?(unsigned)strtoul(pilot,NULL,10):0u;
    for(uint32_t attempt=0;attempt<numFiles;attempt++) {
        uint8_t country=files[(start+attempt)%numFiles];
        const uint8_t worldCountry=World_FileCountry(country);
        if(want && worldCountry!=want) continue;   /* test harness: offer piloted inside the inserted State */
        _teamsLoaded=0;
        if(LoadTeamFile(country)!=0) continue;
        unsigned count=*(const uint16_t*)_teamFileBuffer;
        if(!count || count>256) continue;
        const TeamFileEx *teams=(const TeamFileEx*)(_teamFileBuffer+2);
        unsigned candidates=0;
        ExpandedLiveRow standings[EXP_OFFER_MAX_STANDINGS];
        /* OG-only: inspect the imported NATIVE league descriptors,
         * not a second LWE points table. Countries may use two TEAM files;
         * World_FileCountry above resolves the original country key.
         * The first entry job remains in the lowest level of the country.
         * A results-based vacancy must wait for an OG standings reader. */
        uint8_t level[16];
        const int levels=offer_divisions(worldCountry,level,16);
        if(!levels) continue;
        /* one of the parallel groups of that level, drawn each time */
        const unsigned maxLeague=level[levels>1?next_random()%(unsigned)levels:0u];
        uint32_t rankedCount=0;
        const uint16_t year=(uint16_t)unemployed_season_year(s_waitWeeks);
        const int ranked=Expanded_OGWorld_ReadLeagueStandings(
                     worldCountry,(uint8_t)maxLeague,year,
                     standings,EXP_OFFER_MAX_STANDINGS,&rankedCount) &&
                     rankedCount>=2u && standings[0].played>=3u;
        fprintf(stderr,"[offers] OG world=%s country=%u division=%u season=%u native-ranked=%d\n",
                World_Tag(),(unsigned)worldCountry,(unsigned)maxLeague,
                (unsigned)year,ranked);
        for(unsigned i=0;i<count;i++)
            if(teams[i].team.countryNumber==country && teams[i].team.league==maxLeague &&
               !Team_IsOutsideLeague(&teams[i].team) &&
               offer_candidate_struggling(
                    (uint16_t)((country<<8)|teams[i].team.teamOrdinal),
                    standings,rankedCount,ranked))
                candidates++;
        if(!candidates) continue;
        unsigned selected=next_random()%candidates;
        for(unsigned i=0;i<count;i++) {
            const TeamFile *t=&teams[i].team;
            if(t->countryNumber!=country || t->league!=maxLeague ||
               Team_IsOutsideLeague(t) ||
               !offer_candidate_struggling(
                    (uint16_t)((country<<8)|t->teamOrdinal),
                    standings,rankedCount,ranked)) continue;
            if(selected--==0) {
                s_waitTeam=(uint16_t)((country<<8)|t->teamOrdinal);
                s_waitCountry=country;
                s_waitLeague=(uint8_t)maxLeague;
                snprintf(s_waitTeamName,sizeof s_waitTeamName,"%.17s",(const char*)t->teamName);
                if(_countriesTable[country])
                    snprintf(s_waitCountryName,sizeof s_waitCountryName,"%.28s",
                             (const char*)_countriesTable[country]+1);
                else snprintf(s_waitCountryName,sizeof s_waitCountryName,"COUNTRY %u",country);
                memcpy(&s_offerSnapshot,&teams[i],sizeof s_offerSnapshot);
                s_offerSnapshotValid=1;
                cache_offer_roster();
                cache_offer_league(teams,count);
                snprintf(s_waitRegionName,sizeof s_waitRegionName,"%s",Expanded_RegionForCountry(worldCountry));
                offer_reset_terms();
                fprintf(stderr,"[expanded11] eligible offer team=%04x division=%u country=%u\n",
                        (unsigned)s_waitTeam,(unsigned)s_waitLeague,(unsigned)s_waitCountry);
                return;
            }
        }
    }
    }
}
int Expanded_UnemployedRecordIsEmpty(void) {
    return s_unemployedRecordOpen && !s_unemployedHadClub;
}
void Expanded_UnemployedRecord(MenuEntry *unused) {
    extern uintptr_t _currentMenuPtr;
    (void)unused;
    extern uint8_t _managementRecordMenu[];
    s_unemployedRecordOpen=1;
    ShowMenu(_managementRecordMenu);
    s_unemployedRecordOpen=0;
    /* Redraw the restored unemployment panel even if the modal returns
     * without a new input event (fixes the stale team/squad background). */
    if(_currentMenuPtr==(uintptr_t)Expanded_UnemployedCalendarMenu())
        DrawMenu();
    /* The previous unemployment menu's native entries are restored by
     * ShowMenu, and its live date/offer buttons are repainted as usual. */
}
#ifdef SWOS_SDL_BUILD
extern void Expanded_UnemployedDebugWorld(MenuEntry *unused);
#endif
/* Only the menu descriptor declared these callbacks previously. The
 * explicit unemployment allowlist now also references them from this TU. */
void Expanded_UnemployedWait(void);
void Expanded_UnemployedShowOffer(void);
#ifdef SWOS_SDL_BUILD
void Expanded_UnemployedDebugMonth(MenuEntry *unused);
void Expanded_UnemployedDebugJune30(MenuEntry *unused);
#endif
void Expanded_UnemployedInit(void) {
    /* This is a clone of the club's packed contest menu, but no club is
     * assigned. Hidden does not imply non-interactive on every SDL/mouse
     * path. Revoke EVERY inherited callback and beforeDraw first, then
     * whitelist the actual unemployment actions. RestorePreviousMenu()
     * will invoke this initializer again via the clone's onReturn. */
    const int offerReady=s_waitTeam && s_waitWeeks>=s_nextOfferWeek;
    for (unsigned i=0;i<44;i++) {
        MenuEntry *e=&_menuEntries[i];
        e->isInvisible=1;
        e->isDisabled=1;
        e->onSelect=NULL;
        e->beforeDraw=NULL;
        e->afterDrawCb=NULL;
    }
    for(unsigned i=0;i<3;i++) {
        _menuEntries[i].isInvisible=0; /* name/status/season header bands */
        _menuEntries[i].content=NO_FOREGROUND;
    }
    _menuEntries[3].content=NO_FOREGROUND;
    _menuEntries[18].isInvisible=0; /* native 304x116 center panel */

    /* Legitimate actions only: FORWARD TIME, BACK, conditional OFFER,
     * DEBUG WORLD, DEBUG +1 MONTH, DEBUG 30 JUNE and RECORD. Every fixture,
     * TRANSFERS, CLUB BUSINESS and scroll-arrow callback is NULL. */
    _menuEntries[7].isInvisible=0;
    _menuEntries[7].isDisabled=0;
    _menuEntries[7].onSelect=(MenuEntryFn)Expanded_UnemployedWait;
    _menuEntries[9].isInvisible=0;
    _menuEntries[9].isDisabled=0;
    _menuEntries[9].onSelect=(MenuEntryFn)SetExitMenuFlag;
    _menuEntries[10].isInvisible=!offerReady;
    _menuEntries[10].isDisabled=!offerReady;
    _menuEntries[10].onSelect=offerReady?
        (MenuEntryFn)Expanded_UnemployedShowOffer:NULL;
    _menuEntries[10].fg=(uintptr_t)(offerReady?"VIEW CLUB OFFER":"NO JOB OFFERS");
    if(!offerReady) {
        _menuEntries[10].bgColor=0x9;
        _menuEntries[10].stringFlags=
            (_menuEntries[10].stringFlags & ~0x0fu)|6u;
    }

    /* In the actual right-hand column, directly above RECORD. Define
     * real geometry and renderer types instead of relying on the
     * inherited VIEW COMPETITIONS packed entry's stale state. */
#ifdef SWOS_SDL_BUILD
    _menuEntries[11].isInvisible=0;
    _menuEntries[11].isDisabled=0;
    _menuEntries[11].onSelect=Expanded_UnemployedDebugWorld;
    _menuEntries[11].x=_menuEntries[12].x;
    _menuEntries[11].y=(uint16_t)(_menuEntries[12].y-
                                   _menuEntries[12].dwHeight-1u);
    _menuEntries[11].dwWidth=_menuEntries[12].dwWidth;
    _menuEntries[11].dwHeight=_menuEntries[12].dwHeight;
    _menuEntries[11].background=ENTRY_FRAME_AND_BACK_COLOR;
    _menuEntries[11].content=ENTRY_STRING;
    _menuEntries[11].bgColor=0x8;
    _menuEntries[11].fg=(uintptr_t)"DEBUG WORLD";
    _menuEntries[11].stringFlags=
        (_menuEntries[12].stringFlags & ~0x0fu)|2u;
#endif
#ifdef SWOS_SDL_BUILD
    /* Native left column is visible; OG ordinals 13/14 are hidden. */
    _menuEntries[4].isInvisible=0;
    _menuEntries[4].isDisabled=0;
    _menuEntries[4].onSelect=Expanded_UnemployedDebugMonth;
    _menuEntries[4].background=ENTRY_FRAME_AND_BACK_COLOR;
    _menuEntries[4].content=ENTRY_STRING;
    _menuEntries[4].bgColor=0x8;
    _menuEntries[4].fg=(uintptr_t)"DEBUG +1 MONTH";
    _menuEntries[4].stringFlags=(_menuEntries[12].stringFlags & ~0x0fu)|2u;
    _menuEntries[4].leftEntry=12;
    _menuEntries[4].rightEntry=7;
    _menuEntries[4].upEntry=9;
    _menuEntries[4].downEntry=5;
    _menuEntries[4].skipLeftEntry=0;
    _menuEntries[4].skipRightEntry=0;
    _menuEntries[4].skipUpEntry=0;
    _menuEntries[4].skipDownEntry=0;
    _menuEntries[5].isInvisible=0;
    _menuEntries[5].isDisabled=0;
    _menuEntries[5].onSelect=Expanded_UnemployedDebugJune30;
    _menuEntries[5].background=ENTRY_FRAME_AND_BACK_COLOR;
    _menuEntries[5].content=ENTRY_STRING;
    _menuEntries[5].bgColor=0x8;
    _menuEntries[5].fg=(uintptr_t)"DEBUG 30 JUNE";
    _menuEntries[5].stringFlags=(_menuEntries[12].stringFlags & ~0x0fu)|2u;
    _menuEntries[5].leftEntry=12;
    _menuEntries[5].rightEntry=7;
    _menuEntries[5].upEntry=4;
    _menuEntries[5].downEntry=9;
    _menuEntries[5].skipLeftEntry=0;
    _menuEntries[5].skipRightEntry=0;
    _menuEntries[5].skipUpEntry=0;
    _menuEntries[5].skipDownEntry=0;
    fprintf(stderr,"[unemployed-debug-buttons] month=4 june30=5 visible=1\n");
#endif
    _menuEntries[12].isInvisible=0;
    _menuEntries[12].isDisabled=0;
    _menuEntries[12].onSelect=Expanded_UnemployedRecord;
    _menuEntries[12].bgColor=0x8;
    _menuEntries[12].fg=(uintptr_t)"RECORD";
    _menuEntries[12].stringFlags=
        (_menuEntries[12].stringFlags & ~0x0fu)|2u;
    /* Explicit links between the ONLY enabled actions. The stock
     * navigation routes through disabled fixture/club buttons, so a
     * controller could get trapped on FORWARD TIME. */
    _menuEntries[12].leftEntry=11;
    _menuEntries[12].rightEntry=9;
    _menuEntries[12].upEntry=11;
    _menuEntries[12].downEntry=9;
    _menuEntries[11].leftEntry=7;
    _menuEntries[11].rightEntry=12;
    _menuEntries[11].upEntry=offerReady?10:7;
    _menuEntries[11].downEntry=12;
    _menuEntries[7].leftEntry=4;
    _menuEntries[7].rightEntry=offerReady?10:11;
    _menuEntries[7].upEntry=4;
    _menuEntries[7].downEntry=9;
    _menuEntries[9].leftEntry=4;
    _menuEntries[9].rightEntry=12;
    _menuEntries[9].upEntry=7;
    _menuEntries[9].downEntry=5;
#ifdef SWOS_SDL_BUILD
    /* From BACK, reach 30 June with the controller in either direction. */
    _menuEntries[9].leftEntry=5;
    _menuEntries[9].downEntry=5;
#endif
    _menuEntries[10].leftEntry=7;
    _menuEntries[10].rightEntry=11;
    _menuEntries[10].upEntry=7;
    _menuEntries[10].downEntry=11;
    /* A modal return must not leave the focus on a hidden club action. */
    ((Menu*)_currentMenu)->selectedEntry=&_menuEntries[7];
}
static void contest_at(unsigned x,unsigned y,const char *line,unsigned color) {
    DrawMenuTextCentered((uint16_t)x,(uint16_t)y,(uint16_t)color,
                         (uint8_t*)line,(uint8_t*)_charTables[0]);
}
static void contest_line(unsigned y,const char *line,unsigned color) {
    contest_at(160,y,line,color);
}
/* The unemployed calendar uses the SAME top-right date box as the
 * employed calendar; its independent week clock must be used there. */
static ExpandedWorldDate unemployed_date_at(unsigned weeks) {
    ExpandedWorldDate date={(uint16_t)World_FirstYear(),7u,1u};
    ExpandedLiveCalendarState live;
    /* Keep the exact LWE civil day after calendar-anniversary jumps.
     * s_waitWeeks is a coarse elapsed-week cursor, NOT a second clock. */
    if(ExpandedWorldLive_Clubs() && ExpandedWorldLive_CalendarState(&live) &&
       weeks>=s_waitWeeks) {
        int32_t index=0;
        const uint64_t offset=(uint64_t)(weeks-s_waitWeeks)*7u;
        if(offset<=INT32_MAX &&
           ExpandedWorld_DateToIndex(live.today,&index) &&
           (uint64_t)(uint32_t)index+offset<=INT32_MAX &&
           ExpandedWorld_IndexToDate(index+(int32_t)offset,&date))
            return date;
    }
    (void)ExpandedWorld_DateAfterWeeks(date,(uint32_t)weeks,&date);
    return date;
}
static unsigned unemployed_season_year(unsigned weeks) {
    ExpandedWorldDate date=unemployed_date_at(weeks);
    return (unsigned)date.year-(date.month<7u ? 1u : 0u);
}
static unsigned unemployed_week_of_season(unsigned weeks) {
    ExpandedWorldDate date=unemployed_date_at(weeks);
    ExpandedWorldDate start={(uint16_t)unemployed_season_year(weeks),7u,1u};
    uint32_t week=1;
    (void)ExpandedWorld_SeasonWeek(start,date,&week);
    return (unsigned)week;
}
void Expanded_UnemployedDate(char *out,size_t cap) {
    Expanded_FormatCivilDate(out,cap,unemployed_date_at(s_waitWeeks));
}
unsigned Expanded_DebugUnemployedWeeks(void) {
    return s_waitWeeks;
}
/* Native debug controls are operable but their inherited OG slot
 * rendering may be masked on SDL; paint the very SAME geometry after
 * all other menu layers. The labels use the loaded SWOS charset, not
 * a new font or invisible mouse rectangle. */
void Expanded_UnemployedPaintDebugButtons(void)
{
#ifdef SWOS_SDL_BUILD
    static const char *const captions[2]={
        "DEBUG +1 MONTH","DEBUG 30 JUNE"
    };
    for(unsigned k=0;k<2u;++k) {
        MenuEntry *const e=&_menuEntries[4u+k];
        if(e->isInvisible || e->isDisabled ||
           !e->dwWidth || !e->dwHeight)continue;
        DrawMenuItemBackground(8u,e->x,e->y,e->dwWidth,e->dwHeight);
        DrawMenuItemOuterFrame(8u,e->x,e->y,e->dwWidth,e->dwHeight);
        const uint16_t y=(uint16_t)(e->y+
            (e->dwHeight>=6u?(e->dwHeight-6u)/2u:0u));
        DrawMenuTextCentered((uint16_t)(e->x+e->dwWidth/2u),
                             y,2u,(uint8_t *)captions[k],
                             (uint8_t *)_charTables[0]);
    }
    /* Respect keyboard and Switch Pro focus after the final paint. */
    Menu *const menu=(Menu *)_currentMenu;
    if(menu->selectedEntry==&_menuEntries[4] ||
       menu->selectedEntry==&_menuEntries[5])
        DrawSelectedMenuItemFrame();
#endif
}
void Expanded_UnemployedDraw(void) {
    char line[90],date[40],first[32],last[32];
    unsigned season=unemployed_season_year(s_waitWeeks);
    sanitize(first,sizeof first,_managerNameBuffer);
    sanitize(last,sizeof last,_managerSurnameBuffer);
    /* The left header is only 90px wide; abbreviate long manager names
     * instead of letting them overlap the UNEMPLOYED middle header. */
    if (strlen(first)+strlen(last)+1u>14u)
        snprintf(line,sizeof line,"%c. %.10s",first[0]?first[0]:'?',last);
    else
        snprintf(line,sizeof line,"%s %s",first,last);
    extern int Expanded_UI_Active(void);
    int compact=Expanded_UI_Active();
    contest_at(compact?57:69,compact?7:40,line,7);
    contest_at(compact?169:176,compact?7:40,"UNEMPLOYED",7);
    snprintf(line,sizeof line,"%u/%02u SEASON",season,(season+1u)%100u);
    contest_at(compact?270:282,compact?7:40,line,7);
    contest_line(70,"NO FIXTURES - NO CLUB",6);
#ifdef SWOS_SDL_BUILD
    /* An OG world tick may have failed after partially advancing a
     * resident. It must NOT be retried or saved; keep the unemployment
     * menu usable, show the recovery action and preserve the old CAR. */
    if(Expanded_CompetitionCoordinator_RecoveryRequired()) {
        contest_line(100,"OG WORLD ADVANCE FAILED",2);
        contest_line(127,"BACK - RELOAD LAST SAVE",7);
        Expanded_UnemployedDate(date,sizeof date);
        if(!compact)contest_line(171,date,2);
        return;
    }
#endif
    if (s_waitTeam && s_waitWeeks>=s_nextOfferWeek) {
        snprintf(line,sizeof line,"WEEK %02u - CLUB OFFER RECEIVED",
                 unemployed_week_of_season(s_waitWeeks));
        contest_line(101,line,2);
        contest_line(127,"SELECT VIEW CLUB OFFER",7);
    } else {
        /* The real calendar's fixture rows become weekly waiting rows.
         * Nothing is simulated by a fake match callback here. */
        /* Five well-spaced weeks instead of seven dense rows; the wait
         * counter and offer scheduling still advance normally. */
        for(unsigned i=0;i<5;i++) {
            snprintf(line,sizeof line,"WEEK %02u - WAIT FOR A CLUB OFFER",
                     unemployed_week_of_season(s_waitWeeks+i));
            contest_line(88u+i*17u,line,i==0?7:6);
        }
    }
    Expanded_UnemployedDate(date,sizeof date);
    if(!compact) contest_line(171,date,2);
}
void Expanded_UnemployedWait(void);
/* Not called from the SDL event loop; one complete native year per menu
 * frame. The real civil date is committed after each successful OG year.
 * No new scorer, fixture generator, or independent calendar is introduced. */
int Expanded_OGStress_Tick(void)
{
    if(!s_ogStressRemaining)return 0;
    extern uintptr_t _currentMenuPtr;
    if(_currentMenuPtr!=(uintptr_t)Expanded_UnemployedCalendarMenu())
        return 0;
    ExpandedLiveCalendarState before,after;
    ExpandedWorldDate expected;
    const unsigned step=s_ogStressDone+1u;
    if(!ExpandedWorldLive_CalendarState(&before) ||
       !ExpandedWorld_AddCalendarYears(before.today,1u,&expected)) {
        fprintf(stderr,"[og-stress] FAILED step=%u reason=INVALID_CLOCK\n",step);
        s_ogStressRemaining=0;s_debug_wait_jump_years=0;
        return 1;
    }
    s_debug_wait_jump_years=1u;
    Expanded_UnemployedWait();
    s_debug_wait_jump_years=0u;
    if(!ExpandedWorldLive_CalendarState(&after) ||
       after.today.year!=expected.year ||
       after.today.month!=expected.month ||
       after.today.day!=expected.day) {
        fprintf(stderr,"[og-stress] FAILED step=%u year=%u "
                       "reason=DATE_NOT_COMMITTED; DISCARD TEST CAREER\n",
                step,(unsigned)expected.year);
        s_ogStressRemaining=0u;
        return 1;
    }
    --s_ogStressRemaining;
    ++s_ogStressDone;
    fprintf(stderr,"[og-stress] STEP number=%u of=70 "
                   "date=%04u-%02u-%02u remaining=%u\n",
            s_ogStressDone,(unsigned)after.today.year,
            (unsigned)after.today.month,(unsigned)after.today.day,
            s_ogStressRemaining);
    if(!s_ogStressRemaining) {
        const int exact=after.today.year==s_ogStressTarget.year &&
            after.today.month==s_ogStressTarget.month &&
            after.today.day==s_ogStressTarget.day;
        extern void Expanded_OGWorld_LogCheckpoint(const char *);
        Expanded_OGWorld_LogCheckpoint("STRESS_AFTER");
        fprintf(stderr,"[og-stress] FINISHED years=70 "
                       "date=%04u-%02u-%02u actual-date=%04u-%02u-%02u "
                       "exact=%u\n",
                (unsigned)s_ogStressTarget.year,
                (unsigned)s_ogStressTarget.month,
                (unsigned)s_ogStressTarget.day,
                (unsigned)after.today.year,(unsigned)after.today.month,
                (unsigned)after.today.day,(unsigned)exact);
    }
    return 1;
}
void Expanded_UnemployedWait(void) {
#ifdef SWOS_SDL_BUILD
    const Uint64 forwardStart=SDL_GetPerformanceCounter();
#endif
    const unsigned jump_years=s_debug_wait_jump_years;
    ExpandedLiveCalendarState live;
    ExpandedWorldDate target;
    int32_t first_index=0,now_index=0,target_index=0;
    const ExpandedWorldDate first={(uint16_t)World_FirstYear(),7u,1u};
    if(!ExpandedWorldLive_Clubs() ||
       !ExpandedWorldLive_CalendarState(&live) ||
       !ExpandedWorld_DateToIndex(first,&first_index) ||
       !ExpandedWorld_DateToIndex(live.today,&now_index)) {
        fprintf(stderr,"[calendar] FAIL UNEMPLOYED_LIVE_CLOCK_UNAVAILABLE\n");
        return; /* Never invent an alternative date source. */
    }
    if(jump_years==70u) {
        ExpandedWorldDate end;
        int32_t endIndex=0;
        if(!ExpandedWorld_AddCalendarYears(live.today,70u,&end) ||
           !ExpandedWorld_DateToIndex(end,&endIndex) ||
           endIndex<first_index ||
           (uint32_t)(endIndex-first_index)/7u>4000u) {
            fprintf(stderr,"[og-stress] ARM FAILED reason=DATE_OUT_OF_RANGE\n");
            s_debug_wait_jump_years=0u;
            return;
        }
        s_ogStressTarget=end;
        s_ogStressDone=0u;
        s_ogStressRemaining=70u;
        s_debug_wait_jump_years=0u;
        extern void Expanded_OGWorld_LogCheckpoint(const char *);
        Expanded_OGWorld_LogCheckpoint("STRESS_BEFORE");
        fprintf(stderr,"[og-stress] START years=70 "
                       "from=%04u-%02u-%02u to=%04u-%02u-%02u "
                       "cursor-before=%ld mode=ANNUAL_COMMIT\n",
                (unsigned)live.today.year,(unsigned)live.today.month,
                (unsigned)live.today.day,(unsigned)end.year,
                (unsigned)end.month,(unsigned)end.day,(long)now_index);
        _fireResetFlag=1; /* arming click must not advance one extra week */
        return;
    }
    if(s_debug_june30_once) {
        /* Jump directly to the final day of this OG season, never into
         * the July rollover. Competitions advance in their native OG
         * order through the ordinary resident-world call below. */
        if(!ExpandedDebug_June30BeforeSeason(live.today,&target)) {
            fprintf(stderr,"[debug-june30] STOP_AT_SEASON_BOUNDARY "
                           "date=%04u-%02u-%02u "
                           "regular FORWARD TIME required\n",
                    (unsigned)live.today.year,(unsigned)live.today.month,
                    (unsigned)live.today.day);
            _fireResetFlag=1;
            return;
        }
    } else if(s_debug_month_once) {
        /* Explicit debug calendar click: use the SAME resident OG advance,
         * LWE civil clock commit, offer expiry and menu update below.
         * Stop at 30 June; only ordinary FORWARD TIME can enter 1 July. */
        if(!ExpandedDebug_NextMonthBeforeSeason(live.today,&target)) {
            fprintf(stderr,"[debug-month] STOP_BEFORE_SEASON_CHANGE "
                           "date=%04u-%02u-%02u "
                           "regular FORWARD TIME required\n",
                    (unsigned)live.today.year,(unsigned)live.today.month,
                    (unsigned)live.today.day);
            _fireResetFlag=1;
            return;
        }
    } else if(jump_years) {
        if(!ExpandedWorld_AddCalendarYears(live.today,
                                          (uint16_t)jump_years,&target)) {
            fprintf(stderr,"[calendar] FAIL FIVE_YEAR_DATE_OUT_OF_RANGE\n");
            return;
        }
    } else if(ExpandedWorld_NextSundayOrFixture(
                  live.today,0,(ExpandedWorldDate){0},&target)) {
        /* One real OG/civil week at a time. No fixture while unemployed:
         * stop on NEXT Sunday, including across the country's own
         * season boundary. July 1 is not a universal manager season. */
    } else {
        fprintf(stderr,"[calendar] FAIL WEEK_DATE_OUT_OF_RANGE\n");
        return;
    }
    if(!ExpandedWorld_DateToIndex(target,&target_index) ||
       target_index<first_index ||
       (uint32_t)(target_index-first_index)/7u>4000u) {
        fprintf(stderr,"[calendar] FAIL WAIT_LIMIT before=%ld target=%ld\n",
                (long)now_index,(long)target_index);
        return;
    }
    const unsigned target_weeks=(unsigned)(target_index-first_index)/7u;
    if(s_debug_june30_once)
        fprintf(stderr,"[debug-june30] OG_ADVANCE_BEGIN "
                       "from=%04u-%02u-%02u to=%04u-%02u-%02u\n",
                (unsigned)live.today.year,(unsigned)live.today.month,
                (unsigned)live.today.day,(unsigned)target.year,
                (unsigned)target.month,(unsigned)target.day);
    /* One live entry point: native OG result execution, followed by the
     * matching Expanded civil-time commit. Never retry partial failures. */
#ifdef SWOS_SDL_BUILD
    if(!Expanded_CompetitionCoordinator_Advance(
           target,s_debug_june30_once?"DEBUG_JUNE30":
           s_debug_month_once?"DEBUG_MONTH":"UNEMPLOYED")) {
        /* RG-001/014/027: a rejected OG tick must not leave the native
         * menu on an input-held, stale selection with no visual status.
         * Do NOT clear the coordinator recovery latch: the last valid
         * AUTO*.CAR remains the only safe resume point. */
        fprintf(stderr,"[calendar] WORLD_ADVANCE_REJECTED "
                       "source=%s date=%04u-%02u-%02u "
                       "recovery=%d action=BACK_AND_RELOAD "
                       "last-CAR=UNTOUCHED no-retry=1\n",
                s_debug_june30_once?"DEBUG_JUNE30":
                s_debug_month_once?"DEBUG_MONTH":"UNEMPLOYED",
                (unsigned)target.year,(unsigned)target.month,
                (unsigned)target.day,
                Expanded_CompetitionCoordinator_RecoveryRequired());
        _fireResetFlag=1;
        Expanded_UnemployedInit();
        ((Menu*)_currentMenu)->selectedEntry=&_menuEntries[9];
        DrawMenu();
        if(jump_years==70u) {
            s_debug_wait_jump_years=0u;
            fprintf(stderr,"[og-stress] FAILED: STOP AND DISCARD "
                           "TEST CAREER; DO NOT RETRY PARTIAL WORLD\n");
        }
        return;
    }
#else
    /* Preserve the preexisting non-SDL path byte-for-byte in behavior.
     * The SDL-only coordinator cannot own Amiga/classic execution. */
    {
        extern int Expanded_OGWorld_AdvanceToDate(ExpandedWorldDate);
        if(!Expanded_OGWorld_AdvanceToDate(target))return;
    }
    if(!ExpandedWorldLive_AdvanceToDate(target))return;
#endif
    s_debug_wait_jump_years=0u;
    if(!jump_years && !s_debug_june30_once && !s_debug_month_once &&
       live.today.month==6u && target.month==7u &&
       target.day==1u && target.year==live.today.year)
        fprintf(stderr,"[calendar] FORWARD_JULY1_COMMITTED "
                       "world=%s from=%04u-%02u-%02u to=%04u-07-01 "
                       "native=OG single-writer=1\n",
                World_Tag(),(unsigned)live.today.year,
                (unsigned)live.today.month,(unsigned)live.today.day,
                (unsigned)target.year);
    if(s_debug_june30_once)
        fprintf(stderr,"[debug-june30] OG_DATE_COMMITTED "
                       "from=%04u-%02u-%02u to=%04u-%02u-%02u "
                       "season-change=MANUAL\n",
                (unsigned)live.today.year,(unsigned)live.today.month,
                (unsigned)live.today.day,(unsigned)target.year,
                (unsigned)target.month,(unsigned)target.day);
    if(s_debug_month_once)
        fprintf(stderr,"[debug-month] OG_DATE_COMMITTED "
                       "from=%04u-%02u-%02u to=%04u-%02u-%02u "
                       "boundary=JUNE_30\n",
                (unsigned)live.today.year,(unsigned)live.today.month,
                (unsigned)live.today.day,(unsigned)target.year,
                (unsigned)target.month,(unsigned)target.day);
    /* FORWARD TIME deliberately expires an unanswered offer. */
    if (s_waitTeam && s_waitWeeks>=s_nextOfferWeek) {
        fprintf(stderr,"[offers] week %u: pending offer from %.17s expired "
                       "because manager advanced time\n",
                s_waitWeeks,s_waitTeamName);
        s_waitTeam=0;
        s_offerSnapshotValid=0;
        s_offerAgreedWeekly=0;
        s_nextOfferWeek=s_waitWeeks+next_delay();
    }
    const unsigned previous_week=s_waitWeeks;
    s_waitWeeks=target_weeks;
#ifdef SWOS_SDL_BUILD
    /* F12+O one-shot only AFTER OG and single civil date both advanced.
     * Long debug stress/year jumps are not a next-week offer event. */
    const int debugOfferDue=!s_ogStressRemaining && !jump_years &&
                            ExpandedDebug_OfferWeekTake();
#else
    const int debugOfferDue=0;
#endif
    if(jump_years==5u || jump_years==1u) {
        ExpandedWorldDate check;
        ExpandedLiveCalendarState after;
        const int ok=ExpandedWorldLive_CalendarState(&after) &&
                     after.today.year==target.year &&
                     after.today.month==target.month &&
                     after.today.day==target.day &&
                     ExpandedWorld_AddCalendarYears(live.today,
                                                   (uint16_t)jump_years,&check) &&
                     check.year==target.year &&
                     check.month==target.month &&
                     check.day==target.day;
        fprintf(stderr,"[calendar-five-year] %s initial=%04u-%02u-%02u "
                       "target=%04u-%02u-%02u absolute-week=%u "
                       "week-delta=%u civil-day-delta=%ld\n",
                ok?"PASS_EXACT_DATE_ONLY":"FAIL",
                (unsigned)live.today.year,(unsigned)live.today.month,
                (unsigned)live.today.day,(unsigned)target.year,
                (unsigned)target.month,(unsigned)target.day,
                s_waitWeeks,s_waitWeeks-previous_week,
                (long)(target_index-now_index));
    }
    /* No legacy LWE-results counter here: only the resident OG engine
     * actually scored fixtures, and its audit already logged the tick. */
    /* Diagnostic F12+8 exercises dated resident OG LEAGUES only. Do
     * not retroactively invoke 70 years of legacy cup callbacks here:
     * those have no resident dated contexts, and are not a cup test. */
    if(s_ogStressRemaining) {
        fprintf(stderr,"[og-stress] OG_CUPS_NOT_TESTED "
                       "legacy-yearend-callbacks-skipped=1\n");
    } else {
#ifdef SWOS_SDL_BUILD
        if(ExpandedUniversalLive_Active()) {
            /* Universal START installed only JSON events. On FORWARD and all
             * debug month/year jumps the OLD resident cup autoplayer must
             * never run afterward as a second scores/calendar writer.
             * Unsupported universal cups remain explicitly UNAVAILABLE. */
            fprintf(stderr,"[universal-live] LEGACY_UNEMPLOYED_CUPS_SKIPPED "
                "owner=JSON_REGISTRY no-old-OG-tick=1\n");
        } else
#endif
        {
            extern void Career_AdvanceUnemployedOGCups(uint32_t);
            Career_AdvanceUnemployedOGCups((uint32_t)s_waitWeeks);
        }
    }
    if(debugOfferDue) {
        /* The actual unemployed route: a REAL CLUB from TEAM data and
         * OG standings, with original offer_is_valid safety. Arming
         * only adjusted when it appears, never the club selection rules
         * or acceptance flow. No fabricated vacancies or OG results. */
        s_waitTeam=0;
        s_offerSnapshotValid=0;
        s_offerAgreedWeekly=0;
        s_waitAccepted=0;
        s_nextOfferWeek=s_waitWeeks;
        choose_small_club();
        if(offer_is_valid()) {
            s_nextOfferWeek=s_waitWeeks;
            fprintf(stderr,"[debug-offer-week] OFFER_READY "
                "mode=UNEMPLOYED world=%s target=%04u-%02u-%02u "
                "club=%04x source=OG_ELIGIBLE_TEAM no-world-reset=1\n",
                World_Tag(),(unsigned)target.year,(unsigned)target.month,
                (unsigned)target.day,(unsigned)s_waitTeam);
        } else {
            s_waitTeam=0;
            s_offerSnapshotValid=0;
            s_nextOfferWeek=s_waitWeeks+next_delay();
            fprintf(stderr,"[debug-offer-week] OFFER_UNAVAILABLE "
                "mode=UNEMPLOYED world=%s target=%04u-%02u-%02u "
                "reason=NO_VALID_OG_CANDIDATE no-fabricated-club=1\n",
                World_Tag(),(unsigned)target.year,(unsigned)target.month,
                (unsigned)target.day);
        }
    } else if(s_debug_june30_once && !s_ogStressRemaining) {
        /* DEBUG ONLY: a multi-month jump expires an old offer, which
         * should not be presented as a fresh 30 June vacancy. Now that
         * the original OG world and civil clock have both reached the
         * target, pick a club using the SAME native-team/OG-standings
         * eligibility check as ordinary unemployed offers. Do not
         * bypass offer_is_valid, fabricate a club, or change fixture
         * results to make a vacancy available. */
        s_waitTeam=0;
        s_offerSnapshotValid=0;
        s_offerAgreedWeekly=0;
        s_waitAccepted=0;
        s_nextOfferWeek=s_waitWeeks;
        choose_small_club();
        if(offer_is_valid()) {
            /* Make the newly selected real offer immediately visible,
             * even if the ordinary randomized delay is still pending. */
            s_nextOfferWeek=s_waitWeeks;
            fprintf(stderr,"[debug-june30] OFFER_READY "
                    "world=%s date=%04u-%02u-%02u club=%04x "
                    "country=%u div=%u source=OG_ELIGIBLE_TEAM "
                    "available=NOW\n",
                    World_Tag(),(unsigned)target.year,
                    (unsigned)target.month,(unsigned)target.day,
                    (unsigned)s_waitTeam,(unsigned)s_waitCountry,
                    (unsigned)s_waitLeague);
        } else {
            /* A missing genuine candidate is a test failure, not
             * permission to choose an invented or out-of-league team. */
            s_waitTeam=0;
            s_offerSnapshotValid=0;
            s_nextOfferWeek=s_waitWeeks+next_delay();
            fprintf(stderr,"[debug-june30] OFFER_UNAVAILABLE "
                    "world=%s date=%04u-%02u-%02u "
                    "reason=NO_VALID_OG_CANDIDATE no-fabricated-club=1\n",
                    World_Tag(),(unsigned)target.year,
                    (unsigned)target.month,(unsigned)target.day);
        }
    } else {
        if(!s_ogStressRemaining && s_waitWeeks>=s_nextOfferWeek &&
           !s_waitTeam) choose_small_club();
        if(!s_ogStressRemaining && !s_waitTeam &&
           s_waitWeeks>=s_nextOfferWeek)
            s_nextOfferWeek=s_waitWeeks+next_delay();
    }
    _fireResetFlag=1;
    Expanded_UnemployedInit();
    if(s_debug_month_once)
        ((Menu*)_currentMenu)->selectedEntry=&_menuEntries[4];
    else if(s_debug_june30_once) {
        /* Offer READY means keyboard/Switch Pro A can open the job
         * offer immediately. Otherwise leave focus on the debug
         * checkpoint for clear feedback; no invisible hitbox. */
        const int offerReady=offer_is_valid() &&
                             s_waitWeeks>=s_nextOfferWeek;
        ((Menu*)_currentMenu)->selectedEntry=
            &_menuEntries[offerReady?10:5];
    }
    DrawMenu();
#ifdef SWOS_SDL_BUILD
    {
        const Uint64 hz=SDL_GetPerformanceFrequency();
        const double ms=hz?1000.0*(double)(
            SDL_GetPerformanceCounter()-forwardStart)/(double)hz:0.0;
        Expanded_Perf_Record(EXP_PERF_FORWARD_UNEMPLOYED,ms);
        fprintf(stderr,"[f12-forward-total] world=%s mode=UNEMPLOYED "
            "years=%u elapsed-ms=%.3f includes=OG_WORLD_CIVIL_OFFERS_MENU\n",
            World_Tag(),jump_years,ms);
    }
#endif
}
#ifdef SWOS_SDL_BUILD
void Expanded_UnemployedDebugMonth(MenuEntry *unused) {
    extern uintptr_t _currentMenuPtr;
    (void)unused;
    if(_currentMenuPtr!=(uintptr_t)Expanded_UnemployedCalendarMenu() ||
       s_debug_wait_jump_years || s_ogStressRemaining) {
        fprintf(stderr,"[debug-month] BLOCKED active-stress-or-wrong-menu\n");
        _fireResetFlag=1;
        return;
    }
    s_debug_month_once=1;
    Expanded_UnemployedWait();
    s_debug_month_once=0;
    _fireResetFlag=1; /* one click = one month, no held-fire repeats */
}
void Expanded_UnemployedDebugJune30(MenuEntry *unused) {
    extern uintptr_t _currentMenuPtr;
    (void)unused;
    if(_currentMenuPtr!=(uintptr_t)Expanded_UnemployedCalendarMenu() ||
       s_debug_wait_jump_years || s_ogStressRemaining ||
       s_debug_month_once) {
        fprintf(stderr,"[debug-june30] BLOCKED active-stress-or-wrong-menu\n");
        _fireResetFlag=1;
        return;
    }
    s_debug_june30_once=1;
    Expanded_UnemployedWait();
    s_debug_june30_once=0;
    _fireResetFlag=1; /* one click = one jump, even with held-fire input */
}
#endif
void Expanded_OfferDraw(void) {
    char line[100];
    contest_line(59,"A CLUB WANTS TO HIRE YOU",7);
    snprintf(line,sizeof line,"CLUB: %.25s",s_waitTeamName); contest_line(74,line,2);
    snprintf(line,sizeof line,"COUNTRY: %.25s",s_waitCountryName);contest_line(93,line,7);
    snprintf(line,sizeof line,"REGION: %s",s_waitRegionName);contest_line(105,line,2);
    snprintf(line,sizeof line,"DIVISION: %u",(unsigned)s_waitLeague+1);contest_line(118,line,7);
    snprintf(line,sizeof line,"WAGE %lu / YEAR  REQUEST %lu",
             (unsigned long)(s_offerBaseWeekly*52u),
             (unsigned long)(s_offerDemandWeekly*52u));
    contest_line(138,line,2);
    if(s_offerStatus[0]) contest_line(153,s_offerStatus,7);
}
void Expanded_UnemployedShowOffer(void) {
    if(!s_waitTeam || s_waitWeeks<s_nextOfferWeek) return;
    ShowMenu(_expandedClubOfferMenu);
    if(s_waitAccepted) SetExitMenuFlag();
    else { Expanded_UnemployedInit(); DrawMenu(); }
}
void Expanded_OfferLess(void) {
    if(s_offerDemandWeekly>s_offerBaseWeekly) {
        uint32_t d=s_offerDemandWeekly-s_offerBaseWeekly;
        s_offerDemandWeekly-=d<s_offerStep?d:s_offerStep;
    }
    DrawMenu();
}
void Expanded_OfferMore(void) {
    /* Limit requests to 100% above the original offer; prevents overflow. */
    if(s_offerDemandWeekly+s_offerStep<=s_offerBaseWeekly*2u)
        s_offerDemandWeekly+=s_offerStep;
    DrawMenu();
}
/* Pure, testable decision rule: a zero-fame manager cannot double a
 * small club's wage budget. Better-known managers have more leverage. */
unsigned Expanded_OfferAcceptanceChance(uint32_t base,uint32_t ask,
                                        unsigned fame,unsigned rejected) {
    if(!base || ask<=base) return 100;
    unsigned premium=(unsigned)(((uint64_t)(ask-base)*100u)/base);
    int chance=72+(int)fame*8-(int)premium*3-(int)rejected*8;
    if(fame==0) chance-=18;
    if(fame==0 && premium>=50) chance=0;
    if(chance<0) chance=0;
    if(chance>95) chance=95;
    return (unsigned)chance;
}
void Expanded_UnemployedReject(void);
void Expanded_UnemployedAccept(void) {
    if(!offer_is_valid()) {
        fprintf(stderr,"[expanded14] rejected invalid team id %04x\n",s_waitTeam);
        s_waitTeam=0;
        SetExitMenuFlag();
        return;
    }
    if(s_offerDemandWeekly>s_offerBaseWeekly) {
        unsigned chance=Expanded_OfferAcceptanceChance(s_offerBaseWeekly,
            s_offerDemandWeekly,_expandedManagerFame,s_offerRejections);
        unsigned roll=next_random()%100u;
        if(roll>=chance) {
            s_offerRejections++;
            fprintf(stderr,"[expanded14] rejected counteroffer %lu vs %lu chance=%d roll=%u attempt=%u\n",
                    (unsigned long)s_offerDemandWeekly,(unsigned long)s_offerBaseWeekly,
                    chance,roll,s_offerRejections);
            if(s_offerRejections>=5) {
                Expanded_UnemployedReject();
                return;
            }
            snprintf(s_offerStatus,sizeof s_offerStatus,
                     "COUNTEROFFER REJECTED %u/5",s_offerRejections);
            DrawMenu();
            return;
        }
    }
    s_offerAgreedWeekly=s_offerDemandWeekly;
    { extern void Expanded_SetContractPremium(unsigned);
      unsigned premium=s_offerBaseWeekly?
          (unsigned)(((uint64_t)(s_offerAgreedWeekly-s_offerBaseWeekly)*100u)/s_offerBaseWeekly):0u;
      Expanded_SetContractPremium(premium); }
    s_waitAccepted=1;
    SetExitMenuFlag();
}
void Expanded_UnemployedReject(void) {
    s_waitTeam=0;
    s_offerSnapshotValid=0;
    s_offerAgreedWeekly=0;
    s_nextOfferWeek=s_waitWeeks+next_delay();
    SetExitMenuFlag();
}
void Expanded_OfferPreviewDraw(void) {
    char line[90];
    contest_line(55,s_previewMode==1?"CLUB SQUAD":"VIEW COMPETITIONS",2);
    snprintf(line,sizeof line,"%.23s - %.18s",s_waitTeamName,s_waitCountryName);
    contest_line(69,line,7);
    if(s_previewMode==1) {
        for(unsigned i=0;i<16;i++) {
            snprintf(line,sizeof line,"%02u %.25s",i+1,s_previewPlayers[i]);
            contest_line(81+i*8,line,7);
        }
    } else {
        ExpandedLiveRow rows[EXP_OFFER_MAX_STANDINGS];
        uint32_t count=0;
        /* s_waitCountry is the native TEAM-file index, whereas Living World
         * standings are indexed by the mapped country code. Offer selection
         * already uses World_FileCountry(): the preview must use the same key. */
        const uint8_t worldCountry=World_FileCountry(s_waitCountry);
        const uint16_t currentYear=(uint16_t)unemployed_season_year(s_waitWeeks);
        if (Expanded_OGWorld_ReadLeagueStandings(
                worldCountry,s_waitLeague,currentYear,
                rows,EXP_OFFER_MAX_STANDINGS,&count)) {
            snprintf(line,sizeof line,"DIVISION %u - %u/%02u",
                     (unsigned)s_waitLeague+1,
                     (unsigned)currentYear,
                     ((unsigned)currentYear+1u)%100u);
            contest_line(82,line,2);
            contest_line(93,"RANK CLUB                 PL GD PTS",7);
            unsigned offeredRank=count;
            for(unsigned i=0;i<count;i++)
                if(rows[i].club==s_waitTeam) offeredRank=i;
            for(unsigned i=0;i<count && i<10;i++) {
                int gd=(int)rows[i].scored-(int)rows[i].conceded;
                snprintf(line,sizeof line,"%2u %.15s %2u %+3d %3ld",
                         i+1,rows[i].name,(unsigned)rows[i].played,
                         gd,(long)rows[i].points);
                contest_line(105u+i*10u,line,
                             rows[i].club==s_waitTeam ? 2 : 7);
            }
            if(offeredRank>=10 && offeredRank<count) {
                const ExpandedLiveRow *r=&rows[offeredRank];
                int gd=(int)r->scored-(int)r->conceded;
                snprintf(line,sizeof line,"%2u %.15s %2u %+3d %3ld",
                         offeredRank+1,r->name,(unsigned)r->played,gd,
                         (long)r->points);
                contest_line(205,line,2);
            }
            contest_line(219,"OPEN SWOS - NATIVE RESULTS",6);
        } else {
            snprintf(line,sizeof line,"DIVISION %u - %u/%02u",
                     (unsigned)s_waitLeague+1,(unsigned)currentYear,
                     ((unsigned)currentYear+1u)%100u);
            contest_line(82,line,2);
            /* The offer selector already cached real OG TEAM-file names.
             * Display that safe read-only roster before the first OG
             * standings callback; never infer PL/PTS or play fixtures. */
            if(s_previewCount) {
                contest_line(95,"OG WORLD TABLE UNAVAILABLE",7);
                const unsigned shown=s_previewCount<10u?s_previewCount:10u;
                for(unsigned i=0;i<shown;++i) {
                    snprintf(line,sizeof line,"%2u %.23s",
                             i+1u,s_previewTeams[i]);
                    contest_line(107u+i*10u,line,7);
                }
                contest_line(215,"TEAM FILE ONLY - OG STATE MISSING",6);
            } else {
                contest_line(150,"OG WORLD LEAGUE NOT RESIDENT",7);
            }
        }
    }
}
void Expanded_OfferViewSquad(void) {
    if(!offer_is_valid()) return;
#ifdef SWOS_SDL_BUILD
    /* Use the EXACT SAME OG-backed _squadMenu and Expanded star renderer as
     * a hired club. This is a snapshot: never LoadTeamFile, alter the active
     * manager, or allow edit/training callbacks during the offer. */
    extern void Expanded_ShowOfferSquadReadOnly(TeamFileEx *);
    if(!s_offerSnapshotValid)return;
    Expanded_ShowOfferSquadReadOnly(&s_offerSnapshot);
    /* Return to the OFFER (not the manager's squad). */
    DrawMenu();
#else
    s_previewMode=1;
    ShowMenu(_expandedOfferPreviewMenu);
#endif
}
#ifdef SWOS_SDL_BUILD
uint8_t Expanded_OfferPickerDivision(void) { return s_waitLeague; }
/* Viewing a resident OG cup is independent of the offered club's
 * actual membership. The return value still distinguishes 1=member,
 * 0=not participating and -1=missing/invalid native context. */
int Expanded_OfferPickerCupEligible(uint8_t country,uint8_t slot)
{
    extern int Expanded_OGWorld_CupContainsTeam(uint8_t,uint8_t,uint16_t,uint16_t);
    if(!offer_is_valid() ||
       country!=World_FileCountry(s_waitCountry))return 0;
    const uint16_t year=(uint16_t)unemployed_season_year(s_waitWeeks);
    const int membership=Expanded_OGWorld_CupContainsTeam(
        country,slot,year,s_waitTeam);
    fprintf(stderr,"[og-offer-cup] country=%u slot=%u year=%u "
                   "club=%04x membership=%d visible=%u\n",
            (unsigned)country,(unsigned)slot,(unsigned)year,
            (unsigned)s_waitTeam,membership,(unsigned)(membership>=0));
    return membership>=0; /* resident cup, not a claim of club eligibility */
}
#endif
void Expanded_OfferViewLeague(void) {
    if(!offer_is_valid()) return;
#ifdef SWOS_SDL_BUILD
    /* The offer knows its country and division. Open the same original
     * read-only country selector used by DEBUG WORLD. The picker may show
     * resident cups even when the offered club is not enrolled.
     * BACK: native viewer -> list -> offer, one level per press. */
    extern void Expanded_OfferChooseCompetitionMenu(uint8_t);
    extern int Expanded_OGWorld_ViewLeague(const uint8_t *,uint16_t);
    extern void Expanded_OGWorld_LogCheckpoint(const char *);
    extern uint16_t _chooseTeamsResult,_contestLeagueNumber;
    extern uintptr_t _selectedContest;
    const uint8_t country=World_FileCountry(s_waitCountry);
    const uint16_t year=(uint16_t)unemployed_season_year(s_waitWeeks);
    Expanded_OGWorld_LogCheckpoint("OFFER_BEFORE");
    /* No synthetic text-only catalogue: it previously appeared before the
     * real OG selector and gave the impression of playable cup fixtures. */
    fprintf(stderr,"[og-offer-view] OPEN COUNTRY LIST country=%u "
                   "division=%u year=%u club=%04x\n",
            (unsigned)country,(unsigned)s_waitLeague,
            (unsigned)year,(unsigned)s_waitTeam);
    for(;;) {
        Expanded_OfferChooseCompetitionMenu(country);
        if(!_chooseTeamsResult)break; /* BACK from country's list -> OFFER */
        const uint8_t *selection=(const uint8_t *)_selectedContest;
        const uint16_t division=_contestLeagueNumber;
        const int ok=Expanded_OGWorld_ViewLeague(selection,division);
        fprintf(stderr,"[og-offer-view] SELECT country=%u "
                       "compId=%u div=%u ok=%d (READ ONLY)\n",
                (unsigned)country,selection?(unsigned)selection[0]:255u,
                (unsigned)division,ok);
        /* The picker is re-opened at the SAME country after the native
         * viewer returns, never at the world/continent level. */
    }
    fprintf(stderr,"[og-offer-view] CLOSE COUNTRY LIST country=%u "
                   "year=%u (OFFER STILL PENDING)\n",
            (unsigned)country,(unsigned)year);
    Expanded_OGWorld_LogCheckpoint("OFFER_AFTER");
    DrawMenu();
#else
    s_previewMode=2;
    ShowMenu(_expandedOfferPreviewMenu);
#endif
}
int Expanded_WaitForFirstOffer(uint16_t *team) {
    if(!team) return 0;
    {   const char *hseed=getenv("SWOS_HARNESS_SEED");
        s_randomState=(hseed && *hseed)?(unsigned)strtoul(hseed,NULL,10) ^ 0xA529B41Du:
                      (unsigned)time(NULL) ^ (unsigned)(uintptr_t)team ^
                      ((unsigned)_expandedManagerStartAge<<16) ^ 0xA529B41Du;
    }
    if(!s_randomState) s_randomState=1;
    s_unemployedHadClub=0;
    s_waitWeeks=0; s_waitAccepted=0; s_waitTeam=0;
    Expanded_OGStress_Reset();
    s_offerSnapshotValid=0; s_offerAgreedWeekly=0;
    s_nextOfferWeek=next_delay();
    /* NEW CAREER START initialized the one shared Living World before
     * opening any modal. Never reset/re-import it at the first contract,
     * otherwise the unemployed calendar and employed league diverge. */
    if (!ExpandedWorldLive_Clubs()) {
        fprintf(stderr,"[living-world] first offer refused: world not "
                       "initialized at NEW CAREER START\n");
        return 0;
    }
    ShowMenu(Expanded_UnemployedCalendarMenu());
    if(!s_waitAccepted || !offer_is_valid()) return 0;
    if(!verify_offer_in_file()) {
        fprintf(stderr,"[expanded11] declined stale/unplayable offer team=%04x\n",s_waitTeam);
        return 0;
    }
    *team=s_waitTeam;
    fprintf(stderr,"[expanded10] accepted club %s (%u) after %u weeks\n",
            s_waitTeamName,(unsigned)s_waitCountry,s_waitWeeks);
    return 1;
}

/* 0.10.16: after dismissal, the unemployment calendar keeps the exact
 * career week (the original first-job flow always starts at 1996 week 1).
 * The new job uses the existing safe InitCareer path; it begins a fresh
 * club season because the engine cannot transplant a mid-season fixture
 * cache into a different club without rebuilding the competition state. */
int Expanded_WaitForRehire(uint16_t *team) {
    if(!team) return 0;
    extern uint8_t _lastFinancialWeekIndex;
    s_unemployedHadClub=1;
    /* Rehire MUST resume at the exact resident LWE date. An OG finance
     * counter is not a civil clock, and rounding forward to weekly anchors
     * can create phantom days. */
    ExpandedLiveCalendarState live;
    const ExpandedWorldDate first={(uint16_t)World_FirstYear(),7u,1u};
    int32_t first_day=0,current_day=0;
    if(!ExpandedWorldLive_CalendarState(&live) ||
       !ExpandedWorld_DateToIndex(first,&first_day) ||
       !ExpandedWorld_DateToIndex(live.today,&current_day) ||
       current_day<first_day) {
        fprintf(stderr,"[calendar] FAIL REHIRE_WORLD_DATE_UNAVAILABLE\n");
        return 0;
    }
    s_waitWeeks=(unsigned)(current_day-first_day)/7u;
    fprintf(stderr,"[calendar] REHIRE_RESUME exact=%04u-%02u-%02u "
                   "elapsed-full-weeks=%u (NO WEEKLY ROUNDING)\n",
            (unsigned)live.today.year,(unsigned)live.today.month,
            (unsigned)live.today.day,s_waitWeeks);
    s_waitAccepted=0;s_waitTeam=0;s_offerSnapshotValid=0;s_offerAgreedWeekly=0;
    s_debug_wait_jump_years=0;
    {   const char *hseed=getenv("SWOS_HARNESS_SEED");
        if(hseed && *hseed)s_randomState=(unsigned)strtoul(hseed,NULL,10) ^ 0xA529B41Du;
        if(!s_randomState)s_randomState=1;
    }
    s_nextOfferWeek=s_waitWeeks+next_delay();
    ShowMenu(Expanded_UnemployedCalendarMenu());
    if(!s_waitAccepted || !offer_is_valid() || !verify_offer_in_file()) return 0;
    *team=s_waitTeam;
    return 1;
}

/* The modal is safe here: this callback runs AFTER the match update, not
 * inside the goal/finance calculation. Continue into the unemployed calendar
 * at the current week. The native SWOS season state is rebuilt if rehired. */
extern uint8_t _expandedSackedMenu[];
void Expanded_SackedReturn(void) { SetExitMenuFlag(); }
int Expanded_HandleSackingAfterMatch(void) {
    extern int Expanded_DismissalPending(void);
    extern void Expanded_DismissalAcknowledged(void);
    extern void Expanded_DebugForceDismissalPending(void);
    extern uint16_t _gameType;
    /* Pre-hire native results must not trigger a post-hire dismissal.
     * The user's F12 test overlay and controls are otherwise unchanged. */
    extern int Expanded_MidseasonJoin_Active(void);
    if (Expanded_MidseasonJoin_Active()) return 0;
    if (_gameType == 4 && ExpandedDebug_ConsumeSack())
        Expanded_DebugForceDismissalPending();
    if(!Expanded_DismissalPending()) return 0;
#ifdef SWOS_SDL_BUILD
    if (World_Current() == WORLD_2627) {
        extern uint16_t _selTeamNumber, _isNationalSelector;
        extern int32_t _newBalance;
        if (!_isNationalSelector && _selTeamNumber != UINT16_MAX)
            ExpTransfer_SetClubBalance(_selTeamNumber, _newBalance);
    }
#endif
    Expanded_DismissalAcknowledged();
    ShowMenu(_expandedSackedMenu);
    uint16_t newTeam=0;
    if(Expanded_WaitForRehire(&newTeam)) {
        extern void Career_AttachManagerToClub(uint16_t);
        extern uint8_t _contestMenu[];
        extern void ActivateMenu(uint8_t *);
#ifdef SWOS_SDL_BUILD
        Expanded_OGWorld_DebugHireCheckpoint(0u);
#endif
        Career_AttachManagerToClub(newTeam);
        { extern int Expanded_MidseasonJoin_AlignSeason(uint32_t);
          if (!Expanded_MidseasonJoin_AlignSeason(s_waitWeeks)) {
              extern uint8_t _swosMainMenu[];
              fprintf(stderr,"[midseason] rehire cannot align world season; "
                             "returning to title without publishing wrong standings\n");
              ActivateMenu(_swosMainMenu);
              return 1;
          }
        }
        Expanded_CommitNegotiatedSalary();
        extern void Expanded_MidseasonJoin_Begin(uint32_t weeks);
#ifdef SWOS_SDL_BUILD
        { extern int Expanded_OGWorld_ClubBound(void);
          if(Expanded_OGWorld_ClubBound())
              fprintf(stderr,"[og-world] REHIRE uses resident OG division "
                             "without historic replay\n");
          else
#endif
              Expanded_MidseasonJoin_Begin(s_waitWeeks);
#ifdef SWOS_SDL_BUILD
        } 
#endif
#ifdef SWOS_SDL_BUILD
        { extern int Expanded_MidseasonJoin_LastResult(void);
          if(Expanded_MidseasonJoin_LastResult()==2) {
              extern uint8_t _swosMainMenu[];
              fprintf(stderr,"[midseason] REHIRE FAILED: no synced OG table; "
                             "preserving previous autosave\n");
              ActivateMenu(_swosMainMenu);
              return 1;
          }
        }
        Expanded_OGWorld_DebugHireCheckpoint(1u);
        /* A tester save roundtrip reloads OG competition contexts.
         * Never do it in the middle of the native cup catch-up loop:
         * finish() performs native-join-complete after success. */
        { extern int Expanded_MidseasonJoin_Active(void);
          if (!Expanded_MidseasonJoin_Active()) {
              extern void Expanded_AutoCareer_Save(const char *);
              Expanded_AutoCareer_Save("new-contract");
              { extern void Expanded_ViewerAudit(const char *); Expanded_ViewerAudit("new-contract"); }
          } else {
              fprintf(stderr,"[autosave] deferred new-contract until "
                             "native-join-complete (OG catch-up active)\n");
          }
        }
#endif
        ActivateMenu(_contestMenu);
    } else {
        /* The user backed out of the unemployed screen: do not reopen the
         * dismissed club's fixtures. Return to the game's title menu. */
        extern uint8_t _swosMainMenu[];
        extern void ActivateMenu(uint8_t *);
        ActivateMenu(_swosMainMenu);
    }
    return 1;
}

const char *Expanded_CurrentClubName(void) {
    extern TeamFileEx _careerTeam;
    static char name[18];
    memcpy(name,_careerTeam.team.teamName,17);
    name[17]=0;
    return name;
}
