/*
 * Amiga SWOS RE Project
 * SWOS Amiga C/68000 Reversed by Ben Baker (https://github.com/benbaker76)
 * SWOS DOS Reversed by Zlatko Karakaš (https://github.com/zlatkok)
 */
/* diy_competition.c — DIY competition/tournament management, player pricing.
 *
 * Chunk 60: 16 functions ported from SWOS2.s.
 */

#include "world.h"
#include "expanded_debug.h"
#include "expanded_midseason_join.h"
#include "expanded_native_history.h"
#include "expanded_world_live.h"
#ifdef SWOS_SDL_BUILD
#include "expanded_competition_coordinator.h"
#include "expanded_universal_live.h" /* JSON 2627: original OG VIEW RESULT vs PLAY */
#include "expanded_universal_car.h"
#include "expanded_universal_world_catalog.h"
#include "expanded_universal_native_match.h"
#include "expanded_quick_match.h"
#include "expanded_universal_standings.h" /* canonical CE ledger table, no duplicate score calculation */
#include "expanded_ce_engine.h" /* Fase 2: competition rules for every CE table */
#include "expanded_ce_viewer.h"
#include "play_match_menu.h" /* canonical OG TEAM_COMPUTER, no inline magic number */
#include "platform_sdl.h" /* diagnostic overlay, no native menu writes */
#endif
#include "diy_competition.h"
#include "comp_identity.h"
#include "translations.h"
#include "auto_skip_debug.h"
#include "endian_helpers.h"
#include "game_types.h"
#include "fixture_rounds.h"
#include "world_playoff.h"
#include "world_cups.h"
#include "world_cupd.h"
#include "string_utils.h"
#include "random.h"
#include "deterministic.h"
#include "panic.h"
#include "menu_system.h"
#include "text_render.h"
#include "input_text.h"
#include "match_sim.h"
#include "career_status.h"
#include "career_season.h"
#include "game_init.h"
#include "league_split.h"
#include "league_phase.h"
#ifdef SWOS_SDL_BUILD
#include "bolivia_cup_sequence.h" /* 2026/27 type2 fixture format, OG results only */
#include "bolivia_league_2026_phases.h" /* type0 thirty-round OG date template */
#include "bolivia_manager_offset_gate.h" /* sentinel -1 only for real manager OG */
#include "expanded_cup_keycache_owner.h" /* OG resident Copa modal has NO local CAREER cup keycache */
#endif
#include "uefa_coef.h"
#include "conti_season.h"
#include "states.h"
#include <string.h>   /* memcpy — used by the tournament field-map copies */
#include <stdlib.h>   /* private, non-persistent OG board modal snapshots */

/* DIYCompetitionEx embeds a DIYCompetition base inside a packed, 2-byte
 * aligned parent. On 64-bit a DIYCompetition* would assume 8-byte alignment.
 * Always read/write its fields through the live parent (comp->base.field),
 * not through &comp->base; do not detach the OG state or alter its layout. */

/* Last ORIGINAL OpenSWOS league result, for verifying manual match
 * -> score cache -> native standings. This does not change game logic. */
static uint16_t s_auditGoals1,s_auditGoals2,s_auditRaw1,s_auditRaw2;
static uint16_t s_auditDelta1,s_auditDelta2;
static uint8_t s_auditValid,s_auditManual;
int DIY_WorldLastLeagueAudit(uint16_t *g1,uint16_t *g2,
                             uint16_t *raw1,uint16_t *raw2,
                             uint16_t *delta1,uint16_t *delta2,
                             uint8_t *manual) {
    if (!s_auditValid || !g1 || !g2 || !raw1 || !raw2 ||
        !delta1 || !delta2 || !manual) return 0;
    *g1=s_auditGoals1; *g2=s_auditGoals2;
    *raw1=s_auditRaw1; *raw2=s_auditRaw2;
    *delta1=s_auditDelta1; *delta2=s_auditDelta2;
    *manual=s_auditManual;
    return 1;
}

/* ---- Constants ---- */
#define DIY_LEAGUE                      0
#define DIY_CUP                         1

/* ---- ASM externs (globals defined in assembly) ---- */
/* diyCompetitionStart is a byte-array-backed DIYCompetitionEx. Post-untangle
 * the league standings are the trailing leagueStandings[64] field, so the
 * struct now spans the whole live image (0xA48 / 0xA50 on 64-bit) with no
 * overlay past its end. diyFileBufferCopy is the typed tournament struct
 * (step-3 untangle) — its former companion symbols diyTournamentTeamIds /
 * diyTournamentCompetition are now the named fields diyFileBufferCopy.teamIds
 * / diyFileBufferCopy.header. */
extern DIYTournamentState _diyFileBufferCopy;
extern DIYCompetitionEx _diyCompetitionStart;
#ifdef SWOS_SDL_BUILD
/* Forward declarations for the CE-only original OG modal.  Its actual
 * definitions are beside the league menu and its protected callbacks. */
static int s_ceBoardActive;
static int s_ceBoardHomeRow,s_ceBoardAwayRow;
static int s_ceBoardCommitted,s_ceBoardViewOnly;
static int s_ceBoardRoundDone;
/* An OG match/result callback is running: the original competition is
 * temporarily mounted for the CE writer. A nested OG menu (lineup) that
 * returns to the board must NOT run the legacy board logic or draw the
 * table from that original (CE-empty, all-zero) data. */
static int s_ceBoardInAction,s_ceBoardRestorePending;
static uint64_t s_ceBoardEventId,s_ceBoardManagerEvent;
static void ce_board_action(unsigned action);
static void ce_board_extra_buttons(void);
static int s_ceBasicRulesActive;
static ExpandedEditionKey s_ceBasicRulesKey;
static void ce_basic_rules_render(void);
static int ce_rules_open_board(void);
static void ce_native_cup_draw(void);
/* Defined with the native reader below, checked before any legacy cup logic. */
static int ce_native_cup_is_active(void);
static int ce_native_cup_scroll(int direction);
/* v342 OG cup board for the manager knockout fixture (CE projection). */
static int ce_cup_board_is_active(void);
static void ce_cup_board_draw(void);
static void ce_strength_publish(unsigned board,uint64_t event);
static void ce_cup_board_action(unsigned mode);
static void ce_cup_board_next(void);
#endif
/* The standalone backing buffer behind diyCompetitionStart (7136 B). The
 * current-stage copies below address it as a byte array (DIY_CFB_STANDINGS_LEN
 * == sizeof(DIYCompetitionEx)) to move the full image without a (false)
 * fortify overread/overflow. */
extern uint8_t _diyCompetitionStartBuf[];
extern uint16_t _selTeamNumber;
extern uint16_t _careerNumPlayers;
extern uint8_t _currentMatchPlayers[];
extern TeamFileEx _careerTeam;
extern uint16_t _currentTick;
extern uint16_t _randomSeed;
extern uint8_t _newRandomSeedCopy;
extern uint8_t _viewRandomPhase;
extern uint16_t _numSelectedTeams;
extern uint8_t _quadrantDistanceFactor[];

/* ---- DIY team-selection identity helpers (step-4 phase 3) ----
 * A DIY team-selection value (stored in DIYTeamStats.teamSelOffset and
 * bracketScratch.teamOffsetTable[]) is now a stable team IDENTITY, not a raw
 * byte offset: -1 == careerTeam, >= 0 == the team's index into the selTeamsPtr
 * array. diy_resolve_team / diy_resolve_team_name turn an identity into the team
 * record / team-name address; diy_team_to_identity is the inverse used at the
 * store sites. careerTeam is reached by a branch, NOT by `&selTeamsPtr +
 * (large negative)`, so it no longer has to live adjacent below selTeamsPtr and
 * can be extracted from the overlay (phase 4). The JSON save was already
 * identity-based (see save_format_json.c), so this is save-format-neutral; only
 * the in-memory representation changed. See docs/CAREERTEAM_STEP4_REWORK.md. */
uint8_t *diy_resolve_team(int32_t teamSel)
{
    if (teamSel < 0)                                          /* -1 = careerTeam */
        return (uint8_t *)&_careerTeam;
    return (uint8_t *)(_selectedTeams + teamSel); /* selTeamsPtr + index*684 */
}
uint8_t *diy_resolve_team_name(int32_t teamSel)
{
    /* the team-name field sits at the same offset within every team record;
     * selTeamNameBase - selTeamsPtr is that offset, valid for careerTeam too. */
    return diy_resolve_team(teamSel) + (&_selTeamNameBase - &_selTeamsPtr);
}
/* Inverse: team record pointer -> identity (the value stored in the standings
 * row / cup-bracket slot). careerTeam -> -1; a selected team -> its array index.
 * Also used by the save LOAD reconstruction (save_format_json.c) when it rebuilds
 * standings/brackets from VerifyTeamLoaded pointers. */
int32_t diy_team_to_identity(const uint8_t *teamPtr)
{
    if (teamPtr == (const uint8_t *)&_careerTeam)
        return -1;
    /* selected team: positive difference (above selTeamsPtr), 684-aligned */
    return (int32_t)((teamPtr - (const uint8_t *)&_selTeamsPtr) / (int32_t)sizeof(TeamFileEx));
}

/* ASM string constants */
extern uint8_t _aDiyTournament[];  /* "DIY TOURNAMENT" */
extern uint8_t _aDiyLeague[];      /* "DIY LEAGUE" */
extern uint8_t _aDiyCup[];         /* "DIY CUP" */

/* ASM globals for DIY selection menu (Chunk 108) */
extern uint16_t _diySelected;

/* ASM globals for validation */
extern volatile uint16_t _panicReasonCode;
extern uint16_t _teamsLoaded;
extern uint8_t _teamFileBuffer[];
extern void PanicHaltLoop(void) __attribute__((noreturn));
extern void FlashColor0Delay(uint32_t loopCount, uint16_t color);

/* ASM data tables */
extern void *_cupRoundStringTable[];
extern uint8_t _diyLeagueSeasonStateTable[];
extern volatile uint8_t _diyLeagueScratchBuffer[];
extern CompetitionSlotBuffer _primaryCompetitionBuf;          /* slot-0 untangle (S6): typed buffer */
extern CompetitionSlotBuffer _competitionContextBuf;          /* slot-1 untangle (S4): typed buffer */
extern CompetitionSlotBuffer _tertiaryCompetitionContextBuf;   /* slot-2 untangle (S3): typed buffer */
extern CompetitionSlotBuffer _euroCupsCompetitionContextBuf;   /* slot-3 untangle (S5): typed buffer */

/* ASM globals for cup bracket */

/* ---- C bridges to asm functions ---- */
extern TeamFileEx *VerifyTeamLoaded(uint16_t teamNum);
extern void DIY_RecomputeCompetitionDerivedProgressionTable(void);

/* ---- ASM functions still in asm (called via bridge) ---- */
/* ShowDiyLeaguesTournamentMenu now ported to C — declared in diy_competition.h */
extern void ShowDIYCupMenuWithParams(uint16_t arg0, uint16_t arg1, uint16_t arg2);
extern void Career_AutoAdvanceInternationalCompetitionFixtures(uint8_t *record, uint16_t index);

extern void SetExitMenuFlag(void);

/* ---- C functions from other modules ---- */
extern void DIY_AdvanceToNextCompetitionSlot(void);
extern void SaveSelectedTeams(void);
extern void RestoreSelectedTeams(void);
extern void Career_LoadCompetitionSlotStateFromBuffer(uint8_t *buf);
extern void Career_StoreCompetitionSlotStateToBuffer(uint8_t *buf);
extern void AppendTeamsToSelectionFromTmdOrTeamFile(uint16_t *out, uint16_t *teamIds, uint16_t count);

/* ---- ASM globals for new functions ---- */
extern uint16_t _gameType;
extern uint16_t _careerLoadedFlag;
extern uint8_t *_diyCompetitionPtr;
extern uint32_t *_diyCompetitionTablePtr;
extern CompetitionSlotBuffer _diyCompetitionContextBuf;   /* slot-4 untangle (S2): typed buffer */
extern uint8_t *_currentCompetitionPtr;
extern uint16_t _currentDivisionIndex;
extern uint16_t _internationalAutoAdvanceFlag;
extern uint16_t _competitionSlotUpdatedFlag;
/* primaryCompSlotStateA/B/C migrated to primaryCompetitionBuf.tourn.header.slotState* (slot-0 untangle, S6) */
/* diyCompSlotStateA/B/C migrated to diyCompetitionContextBuf.tourn.header.slotState* (slot-4 untangle, S2) */
extern uint8_t _teamSelectionKeyCache[];
extern uint16_t _teamSelectionKeyCacheCount;
extern uint8_t _aFriendly[];  /* string "FRIENDLY" */
extern uint8_t _worldCup[];

/* ---- Fixture data ---- */
extern uint8_t _europeanChampionships[];
extern uint8_t _europeanChampionships2[];
extern uint8_t _euroChampFixtureData[];
extern const uint8_t *_fixtureSchedulePtrTable[];

/* ---- Local data table for InitDIYTournament ---- */
static const uint16_t diyTournamentInitTable[20] = {
    0x0005, 0x0018, 0x0006, 0x0004, 0x0010, 0x0000, 0x0010, 0x0008,
    0x0000, 0x0008, 0x0004, 0x0000, 0x0004, 0x0002, 0x0000, 0x0002,
    0x0001, 0x0001, 0x0001, 0x0001
};


#ifdef SWOS_SDL_BUILD
/* Copa Bolivia's native tournament keeps OG as the ONLY match/result writer.
 * These hooks choose a pair in the existing type-2 competition buffer.
 * Never calculate scores, increment results or advance civil time here. */
extern int Expanded_OGWorld_BoliviaActive(void);
extern int Expanded_OGWorld_BoliviaTemplateOrdinal(uint8_t templateOrdinal);
static int BoliviaCup_OGCalendarOn(void)
{
    const DIYCompetitionEx *c=&_diyCompetitionStart;
    return Expanded_OGWorld_BoliviaActive() &&
           c->base.field_2E==164u && c->base.numTeams==16 &&
           c->base.matchPairsPerRound==4 &&
           c->base.totalMatchesInRound==4;
}
static int BoliviaCup_OGStageDays(uint8_t cid,uint16_t groups,
                                  uint16_t perGroup)
{
    return Expanded_OGWorld_BoliviaActive() && cid==164u &&
           groups==4u && perGroup==4u?BOLIVIA_CUP_MATCHDAYS:0;
}
int BoliviaCup_OGStageStart(void)
{
    if(!BoliviaCup_OGCalendarOn())return 0;
    DIYCompetitionEx *c=&_diyCompetitionStart;
    int8_t row[16];
    for(unsigned x=0;x<16u;++x)row[x]=-1;
    for(unsigned r=0;r<16u;++r) {
        const int32_t idx=c->leagueStandings[r].teamSelOffset;
        if(idx<0 || idx>=_numSelectedTeams)return 0;
        const TeamFileEx *t=(const TeamFileEx *)diy_resolve_team(idx);
        if(t->team.countryNumber!=45u)return 0;
        /* The dated 2026 fixture table is a stable set of SLOT IDs.
         * Current OG top-division clubs, including promoted ordinal>15,
         * map to those same 16 slots; do not reject them or invent games. */
        int templateSlot=-1;
        for(unsigned x=0u;x<16u;++x) {
            if(Expanded_OGWorld_BoliviaTemplateOrdinal((uint8_t)x)==
               (int)t->team.teamOrdinal) {
                templateSlot=(int)x;
                break;
            }
        }
        if(templateSlot<0 || row[templateSlot]>=0)return 0;
        row[templateSlot]=(int8_t)r;
    }
    for(unsigned x=0;x<16u;++x)if(row[x]<0)return 0;
    BoliviaCupFixture fx[BOLIVIA_CUP_GROUP_FIXTURES];
    if(BoliviaCup_BuildGroupFixtures(fx)!=64u ||
       !BoliviaCup_ValidateGroupFixtures(fx,64u))return 0;
    for(unsigned m=0;m<64u;++m) {
        c->leaguePhase.cal[m][0]=(uint8_t)row[fx[m].home];
        c->leaguePhase.cal[m][1]=(uint8_t)row[fx[m].away];
    }
    /* 4 groups x 4 clubs: 32 OG games in each of two sections.
     * 16 ended the whole native league after only 32 of the 64 matches. */
    c->matchData.league.totalMatchesPerSection=32u;
    c->matchData.league.totalMatchesPerSectionLive=32u;
    c->leagueTotalMatches=BOLIVIA_CUP_MATCHDAYS;
    c->leagueSectionState.phaseStartMonths[BOLIVIA_CUP_MATCHDAYS]=
        (uint8_t)c->base.endMonth; /* no phase reset after game 64 */
    return 1;
}
static int BoliviaCup_OGPair(uint8_t **home,uint8_t **away)
{
    if(!BoliviaCup_OGCalendarOn())return 0;
    const DIYCompetitionEx *c=&_diyCompetitionStart;
    const unsigned serial=(unsigned)c->matchesPlayedCount;
    if(serial>=BOLIVIA_CUP_GROUP_FIXTURES)return 0;
    BoliviaCupFixture chronological[BOLIVIA_CUP_GROUP_FIXTURES];
    if(BoliviaCup_ChronologicalFixtures(chronological)!=
       BOLIVIA_CUP_GROUP_FIXTURES)return 0;
    /* Retain the old 00.13.220 CAR stage table in its original fixture-ID
     * order; reorder the EXECUTION only (the dates include postponements). */
    const unsigned fixture=(unsigned)chronological[serial].fixtureId-1u;
    const unsigned a=c->leaguePhase.cal[fixture][0];
    const unsigned b=c->leaguePhase.cal[fixture][1];
    if(a>=16u || b>=16u || a==b)return 0;
    /* OG callers add DIY_STANDINGS_OFFSET to these record-base pointers
     * BEFORE reading teamSelOffset or updating the table. Returning a
     * leagueStandings pointer here added the offset TWICE (00.13.220).
     * Match LeaguePhase_Pair / States_Pair's actual base+18*row ABI. */
    *home=(uint8_t *)&_diyCompetitionStart+a*sizeof(DIYTeamStats);
    *away=(uint8_t *)&_diyCompetitionStart+b*sizeof(DIYTeamStats);
    return 1;
}
#endif /* SWOS_SDL_BUILD */

/* ================================================================
 * GetAveragePlayerPrice — average price of 16 players in team file
 * asm: a0=team ptr (from VerifyTeamLoaded), returns d0=avg
 * ================================================================ */
__attribute__((used, externally_visible))
uint16_t GetAveragePlayerPrice(TeamFileEx *team)
{
    uint16_t total = 0;
    for (int16_t i = 0; i < 16; i++) {
        total += (uint8_t)team->players[i].price;
    }
    /* ext.l d0; divu.w #16,d0 — returns quotient in low word */
    return total / 16;
}

/* ================================================================
 * GetLowestAndHighestPlayerPrice — find min/max price in career team
 * asm: returns d4=lowest, d5=highest
 * C: returns packed (lowest << 16) | highest
 * ================================================================ */
__attribute__((used, externally_visible))
uint32_t GetLowestAndHighestPlayerPrice(void)
{
    uint16_t lowest = 255;
    uint16_t highest = 0;

    for (int16_t i = (int16_t)_careerNumPlayers - 1; i >= 0; i--) {
        /* GetPlayerAtIndex with selTeamNumber → remaps via currentMatchPlayers,
         * then GetPlayer returns careerTeam base + remappedIndex * 38.
         * Price is at PLAYERFILE_PRICE(32) + 0x4C(76) from that base. */
        uint8_t fileIdx = _currentMatchPlayers[i];
        uint8_t price = (uint8_t)_careerTeam.players[fileIdx].price;
        if (price < (uint8_t)lowest)
            lowest = price;
        if (price > (uint8_t)highest)
            highest = price;
    }
    return ((uint32_t)lowest << 16) | highest;
}

/* ================================================================
 * CountNearnessFactor — multiply price by nearness ratio
 * asm: d3=curQuad, d6=dstQuad, d7=price, a2=curQuadDistFactor,
 *      a3=_playerPositions, a4=coordToQuad → d7=result
 * C: returns result (was d7)
 * ================================================================ */
__attribute__((used, externally_visible))
uint16_t CountNearnessFactor(uint16_t curBallQuadrant, uint16_t dstBallQuadrant,
                              uint16_t price, const uint8_t *curQuadDistFactor,
                              const uint8_t *_playerPositions, const uint8_t *coordToQuad)
{
    /* Build destination quadrant distance factor table pointer */
    const uint8_t *dstQuadTable = &_quadrantDistanceFactor[dstBallQuadrant * 35];

    uint16_t nearDstCount = 0;  /* d1: count of quadrants near destination */
    uint16_t nearCurCount = 0;  /* d2: count of quadrants near current */

    for (int16_t i = 34; i >= 0; i--) {
        if ((uint16_t)i == curBallQuadrant)
            continue;
        if (curQuadDistFactor[i] < 8)
            continue;
        nearCurCount++;
        uint8_t playerPos = _playerPositions[i];
        uint8_t quad = coordToQuad[playerPos];
        if (dstQuadTable[quad] < 4)
            continue;
        nearDstCount++;
    }

    /* mulu.w d1,d7; divu.w d2,d7 — price * nearDstCount / nearCurCount */
    uint32_t result = (uint32_t)price * nearDstCount;
    result = result / nearCurCount;
    return (uint16_t)result;
}

/* ================================================================
 * DIY_ShuffleTeams — Fisher-Yates shuffle of team indices
 * asm: a2=diy buffer, a3=competition slot pointer (slot+0x15A=&record)
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_ShuffleTeams(uint8_t *diy, uint8_t *slot)
{
    /* slot-record accessor: the threaded `slot` byte pointer equals
     * bufbase + slotIdx*0x76, and slots[] sits at struct offset 0x15A by
     * design, so `slot + 0x15A` is &diyFileBufferCopy.slots[slotIdx]. */
    DIYTournamentSlot *s = (DIYTournamentSlot *)(slot + offsetof(DIYTournamentState, slots));
    uint8_t *teamIndices = ((DIYTournamentState *)diy)->teamIndexOrder;
    uint16_t count = s->numTeams;
    int16_t i = (int16_t)count - 1;

    while (i >= 0) {
        uint16_t r = Rand2();
        uint16_t j = (uint16_t)(((uint32_t)r * count) >> 8);
        /* Swap teamIndices[i] and teamIndices[j] */
        uint8_t tmp = teamIndices[i];
        teamIndices[i] = teamIndices[j];
        teamIndices[j] = tmp;
        i--;
    }
}

/* ================================================================
 * DIY_SortAndShuffleTeamsByValue — bubble sort by avg price, then
 * shuffle within groups
 * asm: a2=diy buffer, a3=competition slot pointer (slot+0x15A=&record)
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_SortAndShuffleTeamsByValue(uint8_t *diy, uint8_t *slot)
{
    DIYTournamentSlot *s = (DIYTournamentSlot *)(slot + offsetof(DIYTournamentState, slots));
    DIYTournamentState *t = (DIYTournamentState *)diy;
    uint16_t *teamIds = t->teamIds;
    uint8_t *teamIndices = t->teamIndexOrder;
    uint16_t numTeams = s->numTeams;

    /* Bubble sort: sort teamIndices by descending average player price */
    for (int16_t outer = (int16_t)numTeams - 2; outer >= 0; outer--) {
        uint8_t *p = teamIndices;
        for (int16_t inner = outer; inner >= 0; inner--) {
            /* Get avg price for team at p[0]. teamIds (at diy+0x9A =
             * diyTournamentTeamIds) is BE-packed per the 295c9f3
             * convention; use BE_READ_U16 so the value passed to
             * VerifyTeamLoaded is the packed `(country<<8)|ordinal`. */
            int16_t idx0 = (int8_t)p[0];
            uint16_t teamNum0 = BE_READ_U16(&teamIds[idx0]);
            TeamFileEx *team0 = VerifyTeamLoaded(teamNum0);
            uint16_t price0 = GetAveragePlayerPrice(team0);

            /* Get avg price for team at p[1] */
            int16_t idx1 = (int8_t)p[1];
            uint16_t teamNum1 = BE_READ_U16(&teamIds[idx1]);
            TeamFileEx *team1 = VerifyTeamLoaded(teamNum1);
            uint16_t price1 = GetAveragePlayerPrice(team1);

            /* Swap if price0 < price1 (sort descending) */
            if (price0 < price1) {
                uint8_t tmp = p[0];
                p[0] = p[1];
                p[1] = tmp;
            }
            p++;
        }
    }

    /* Shuffle within groups */
    uint16_t groupSize, groupCount;

    if (s->isLeagueFormat) {
        groupSize = s->teamsPerGroup;
        groupCount = s->groups;
    } else {
        groupSize = 4;
        groupCount = numTeams >> 2;
        if (groupCount <= 2)
            return;
    }

    uint8_t *base = teamIndices;
    for (int16_t g = (int16_t)groupSize - 1; g >= 0; g--) {
        for (int16_t j = (int16_t)groupCount - 1; j >= 0; j--) {
            uint16_t r = Rand2();
            uint16_t k = (uint16_t)(((uint32_t)r * groupCount) >> 8);
            uint8_t tmp = base[j];
            base[j] = base[k];
            base[k] = tmp;
        }
        base += groupCount;
    }
}

/* ================================================================
 * DIY_ShuffleLeagueTeamOrder — shuffle with synchronized indices
 * asm: no params, operates on diyCompetitionStart
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_ShuffleLeagueTeamOrder(void)
{
    DIYCompetitionEx *comp = &_diyCompetitionStart;
    uint8_t *shuffleIdx = _diyCompetitionStart.matchData.league.shuffleAndPad;
    uint16_t *teamOffsets = comp->matchData.league.teamEntryOffsets;
    uint16_t count = (uint16_t)comp->base.numTeams;

#ifdef SWOS_SDL_BUILD
    /* During unemployment, the world ledger already has this league's
     * native SWOS fixture schedule. Assign the club positions to its
     * exact canonical order, instead of rolling a second random shuffle
     * when InitCareer creates a competition AFTER the offer.
     * The normal OG shuffle remains untouched for non-world leagues. */
    if (count>=2u && count<=24u) {
        uint16_t ids[24];
        for (uint16_t i=0;i<count;++i)
            ids[i]=BE_READ_U16(&comp->matchData.league.leagueTeamIds[i]);
        if (ExpandedWorldLive_NativeOrder(ids,count,shuffleIdx)) {
            for (uint16_t i=0;i<count;++i)
                teamOffsets[i]=(uint16_t)(18u*shuffleIdx[i]);
            fprintf(stderr,"[living-world] OG league order aligned: clubs=%u "
                           "total=%lu\n",
                    (unsigned)count,
                    (unsigned long)ExpandedWorldLive_NativeOrderApplied());
            return;
        }
    }
#endif

    for (int16_t i = (int16_t)count - 1; i >= 0; i--) {
        uint16_t r = Rand2();
        uint16_t j = (uint16_t)(((uint32_t)r * count) >> 8);

        /* Swap shuffle indices */
        uint8_t tmpIdx = shuffleIdx[i];
        shuffleIdx[i] = shuffleIdx[j];
        shuffleIdx[j] = tmpIdx;

        /* Swap team offsets (word-sized, use i*2 and j*2) */
        uint16_t tmpOff = teamOffsets[i];
        teamOffsets[i] = teamOffsets[j];
        teamOffsets[j] = tmpOff;
    }
#ifdef SWOS_SDL_BUILD
    /* Test (SWOS_TEST_REST_LAST=1): in a league of an odd number of clubs played in rounds
     * (fixture_rounds.h), the career club takes the place that rests on the last match day
     * -- the case the SWOS 96/97 Mod's 4.0.1 met (docs/WORLD_2026_27.md, phase 4). */
    {
        const char *t = getenv("SWOS_TEST_REST_LAST");
        if (t && t[0] == '1' && (count & 1) && count >= 5 && FixtureRounds_Real(count)) {
            const uint8_t *sched = _fixtureSchedulePtrTable[count - 2];
            const uint16_t pairs = (uint16_t)(count * (count - 1) / 2), day = (uint16_t)((count - 1) / 2);
            uint8_t plays[32] = { 0 };
            int16_t rest = -1, mine = -1;
            for (uint16_t k = (uint16_t)(pairs - day); k < pairs; k++)
                plays[sched[2 * k]] = plays[sched[2 * k + 1]] = 1;
            for (uint16_t p = 0; p < count; p++) {
                const DIYTeamStats *st = (const DIYTeamStats *)((uint8_t *)&comp->base +
                                         shuffleIdx[p] * 18u + DIY_STANDINGS_OFFSET);
                if (!plays[p])
                    rest = (int16_t)p;
                if (st->teamSelOffset == -1)
                    mine = (int16_t)p;
            }
            if (rest >= 0 && mine >= 0 && rest != mine) {
                uint8_t x = shuffleIdx[rest];
                shuffleIdx[rest] = shuffleIdx[mine];
                shuffleIdx[mine] = x;
                fprintf(stderr, "[test] the career club rests on the last match day (place %d)\n", rest);
            }
        }
    }
#endif
}

/* ================================================================
 * DIY_CountUnselectedTeams — count teams without bit 1 set
 * asm: no params, sets diyCompetitionStart+0x32E, returns Z flag
 * C: returns count (callers check != 0)
 * ================================================================ */
__attribute__((used, externally_visible))
uint16_t DIY_CountUnselectedTeams(void)
{
    DIYCompetitionEx *compEx = &_diyCompetitionStart;

    compEx->bracketScratch.secondLegCounter = 0;

    uint8_t *flags = compEx->matchData.cup.cupRoundResults;
    uint16_t numTeams = (uint16_t)compEx->base.totalMatchesInRound;

    for (int16_t i = (int16_t)numTeams - 1; i >= 0; i--) {
        if (!(flags[i] & 2)) {
            compEx->bracketScratch.secondLegCounter += 1;
        }
    }

    return compEx->bracketScratch.secondLegCounter;
}

/* Helper: clear league table stats for 64 entries.
 * Iterates DIYTeamStats rows in the relocated leagueStandings[64] field
 * (base + DIY_STANDINGS_OFFSET); teamSelOffset (the 4-byte head of each row)
 * is intentionally NOT cleared — only the 7 stats words. Post-untangle this
 * no longer overlays the cup scratch, so clearing a league slot's standings
 * can't zero a cup slot's teamGridPairings / teamOffsetTable. */
static void clearLeagueTableStats(uint8_t *base)
{
    DIYTeamStats *row = (DIYTeamStats *)(base + DIY_STANDINGS_OFFSET);
    for (int16_t i = 0x3F; i >= 0; i--) {
        row->gamesPlayed  = 0;
        row->wins         = 0;
        row->draws        = 0;
        row->losses       = 0;
        row->goalsFor     = 0;
        row->goalsAgainst = 0;
        row->points       = 0;
        row++;
    }
}

/* Helper: initialize team shuffle indices and entry offsets */
static void initTeamShuffleAndOffsets(void)
{
    uint8_t *shuffleIdx = _diyCompetitionStart.matchData.league.shuffleAndPad;
    uint16_t *entryOffsets = _diyCompetitionStart.matchData.league.teamEntryOffsets;
    uint8_t idx = 0;
    uint16_t offset = 0;
    for (int16_t i = 0x3F; i >= 0; i--) {
        *shuffleIdx++ = idx++;
        *entryOffsets++ = offset;
        offset += 0x12;
    }
}

/* ================================================================
 * DIY_InitCompetitionDefaults — initialize diyCompetitionStart
 * with league defaults
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_InitCompetitionDefaults(void)
{
    DIYCompetitionEx *comp = &_diyCompetitionStart;

    uint8_t *a2raw = (uint8_t *)(comp);

    comp->base.competitionType = 0;             /* competition type = 0 (league) */
    *(uint16_t *)&comp->base.compSlot = 0;       /* 0x2C: compId + slotId as word */
    comp->base.isActive = 0;                   /* 0x02 */
    comp->base.matchStarted = 0;              /* 0x44 */
    comp->base.careerTeamInvolved = 0;              /* 0x46 */
    comp->base.resultCode = (int16_t)0xFFFF;    /* 0x3A */
    comp->base.substitutesCount = 1;            /* 0x3C */
    comp->matchData.league.hasGroupsDiy = 0;
    comp->base.slotStateA = 3;              /* 0x3E */
    comp->base.slotStateB = 2;              /* 0x40 */
    comp->base.slotStateC = 8;              /* 0x42 */
    comp->base.field_2E = 0xFF;                 /* 0x2E */
    comp->base.hasGroups = 0;                   /* 0x48 */

    /* Copy "DIY LEAGUE" string to offset 4 */
    StringCopy(_aDiyLeague, a2raw + 4);

    comp->base.startMonth = 0x38;               /* start month */
    comp->base.endMonth = 0x20;                 /* end month */
    comp->base.pitchTypeOrSeason = 1;           /* 0x34 */
    comp->base.pitchType = (int16_t)0xFFFF;     /* 0x36 */
    comp->base.numTeams = 2;                    /* 0x32 */
    comp->base.playEachTeam = 1;               /* 0x5E */
    comp->pointsForAWin = 2;
    comp->matchData.league.leagueMinSubstitutes = 3;
    comp->matchData.league.leagueMaxSubstitutes = 5;
    comp->base.matchPairsPerRound = 1;                   /* 0x50 */
    comp->base.subRoundCounter = 0;             /* 0x5C */
    comp->base.roundComplete = 0;               /* 0x54 */
    comp->base.competitionFinished = 0;               /* 0x56 */
    comp->base.currentRoundIndex = 0;                    /* 0x58 */
    comp->base.numRounds = 0;                   /* 0x5A */

    /* Clear league table stats for 64 entries */
    clearLeagueTableStats(a2raw);

    /* Initialize team shuffle indices and entry offsets */
    initTeamShuffleAndOffsets();
}

/* ================================================================
 * DIY_ResetCompetitionProgressAndShuffle — reset progress, reseed,
 * and shuffle league team order
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_ResetCompetitionProgressAndShuffle(void)
{
    /* Reseed random from current tick */
#ifdef DETERMINISTIC_MODE
    InitDeterministicMode();
#else
    _randomSeed = _currentTick;
    _newRandomSeedCopy = (uint8_t)(_currentTick >> 8);
#endif

    DIYCompetitionEx *comp = &_diyCompetitionStart;

    uint8_t *a2raw = (uint8_t *)(comp);
    comp->base.matchStarted = 0;              /* 0x44 */
    comp->base.careerTeamInvolved = 0;              /* 0x46 */
    comp->base.resultCode = (int16_t)0xFFFF;    /* 0x3A */
    comp->matchesPlayedCount = 0;
    comp->base.subRoundCounter = 0;             /* 0x5C */
    comp->leagueSectionState.sectionMatchesProgress = 0;
    comp->leagueSectionState.halfGroupsCounter = 0;
    comp->leagueMatchProgress = 0;
    comp->leagueCurrentSlot = 0;
    /* Copy reset value to live counter (BSS_00_2DF5E totalMatchesPerSection) */
    comp->matchData.league.totalMatchesPerSectionLive = comp->matchData.league.totalMatchesPerSection;
    comp->minSubstitutes = (uint16_t)comp->base.playEachTeam;  /* repurposed as section counter */

    /* Clear league table stats for 64 entries */
    clearLeagueTableStats(a2raw);

    /* Reinitialize team shuffle indices and entry offsets */
    initTeamShuffleAndOffsets();

    /* Set random phase from start month */
    comp->base.viewRandomPhase = (uint8_t)comp->base.startMonth;
    _viewRandomPhase = (uint8_t)comp->base.startMonth;

    /* Shuffle league team order */
    DIY_ShuffleLeagueTeamOrder();
}

/* ================================================================
 * DIY_CacheSelectedTeamPointers — build pointer cache from selected
 * team indices
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_CacheSelectedTeamPointers(void)
{
    DIYCompetitionEx *comp = &_diyCompetitionStart;

    /* teamIndices is the league shuffle-indices region (first 14 bytes of
     * shuffleAndPad[64]). Access via the typed field so the address is
     * derived from the struct layout, not the historical Amiga
     * byte-offset `a2raw + 0xEE` which is wrong by +8 on 64-bit. */
    uint8_t *teamIndices = comp->matchData.league.shuffleAndPad;
    uint16_t *teamIds = comp->matchData.league.leagueTeamIds;
    uint16_t count = (uint16_t)comp->base.numTeams;

    for (int16_t i = (int16_t)count - 1; i >= 0; i--) {
        int8_t idx = (int8_t)teamIndices[i];
        /* leagueTeamIds stores BE-packed `{country, ordinal}` byte
         * pairs to match the asm-faithful layout (see 295c9f3). */
        uint16_t teamNum = BE_READ_U16(&teamIds[(uint16_t)(int16_t)idx]);
        TeamFileEx *teamPtr = VerifyTeamLoaded(teamNum);

        /* Store the team IDENTITY (step-4 phase 3): -1 for careerTeam, else the
         * selTeamsPtr array index. Standings rows are the relocated
         * leagueStandings[] field — use the typed helper (diy_standings_row)
         * instead of the original Amiga byte offset (entry + 0x2B4). */
        uint16_t entryIdx = (uint16_t)(int16_t)idx;
        int32_t off = diy_team_to_identity((uint8_t *)teamPtr);
#ifdef SWOS_DEBUG_AUTOSKIP
        SWOS_AUTOSKIP_LOG("[bug8w] CacheTeamPtrs i=%d idx=%d entryIdx=%u teamNum=0x%04X "
                          "teamPtr=%p selTeamsPtr=%p off=%d numTeams=%u",
                          (int)i, (int)idx, (unsigned)entryIdx,
                          (unsigned)teamNum, (void *)teamPtr,
                          (void *)&_selTeamsPtr, (int)off,
                          (unsigned)count);
#endif
        diy_standings_row(comp, entryIdx)->teamSelOffset = off;
    }

}

/* ================================================================
 * DIY_SortLeagueTableByStandings — multi-criteria bubble sort
 * Sort by: points > goal diff > goals scored > alphabetical name
 * ================================================================ */
__attribute__((used, externally_visible))
#ifdef SWOS_SDL_BUILD
static void capture_native_og_league_table(void);
#endif
void DIY_SortLeagueTableByStandings(void)
{
#ifdef SWOS_SDL_BUILD
    if (s_ceBoardActive) return; /* CE table already projected and sorted */
#endif
    if (LeaguePhase_Sort())     /* (a world's league phase: one table of 36, include/league_phase.h) */
        return;
    DIYCompetitionEx *comp = &_diyCompetitionStart;

    uint8_t *a4 = (uint8_t *)(comp);
    uint16_t numGroups = (uint16_t)comp->base.matchPairsPerRound;
    uint16_t teamsPerGroup = (uint16_t)comp->base.totalMatchesInRound;
    uint16_t entryBase = 0;  /* word index into teamEntryOffsets */

    for (int16_t g = (int16_t)numGroups - 1; g >= 0; g--) {
        uint16_t *p1 = comp->matchData.league.teamEntryOffsets + entryBase;

        for (int16_t pass = (int16_t)teamsPerGroup - 2; pass >= 0; pass--) {
            uint16_t *p2 = p1 + 1;

            for (int16_t j = pass; j >= 0; j--) {
                uint8_t *teamA = a4 + *p1;
                uint8_t *teamB = a4 + *p2;
                DIYTeamStats *rowA = (DIYTeamStats *)(teamA + DIY_STANDINGS_OFFSET);
                DIYTeamStats *rowB = (DIYTeamStats *)(teamB + DIY_STANDINGS_OFFSET);

                /* Compare points — higher is better */
                if (rowA->points > rowB->points) goto no_swap;
                if (rowA->points < rowB->points) goto do_swap;

                /* Points equal — compare goal difference */
                int16_t gdA = (int16_t)rowA->goalsFor - (int16_t)rowA->goalsAgainst;
                int16_t gdB = (int16_t)rowB->goalsFor - (int16_t)rowB->goalsAgainst;
                if (gdA > gdB) goto no_swap;
                if (gdA < gdB) goto do_swap;

                /* Goal diff equal — compare goals scored */
                if (rowA->goalsFor > rowB->goalsFor) goto no_swap;
                if (rowA->goalsFor < rowB->goalsFor) goto do_swap;

                /* Goals scored equal — alphabetical comparison */
                {
                    uint8_t *nameA = diy_resolve_team_name(rowA->teamSelOffset);
                    uint8_t *nameB = diy_resolve_team_name(rowB->teamSelOffset);
                    for (;;) {
                        uint8_t cA = *nameA++;
                        if (cA == 0) goto no_swap;
                        uint8_t cB = *nameB++;
                        if (cA < cB) goto no_swap;
                        if (cA > cB) goto do_swap;
                    }
                }

            do_swap:
                {
                    uint16_t tmpOff = (uint16_t)(teamB - a4);
                    *p1 = tmpOff;
                    tmpOff = (uint16_t)(teamA - a4);
                    *p2 = tmpOff;
                }
            no_swap:
                p2++;
            }
            p1++;  /* advance to next position after each pass */
        }
        entryBase += teamsPerGroup;
    }
    LeagueSplit_Sort();         /* (a world league's split: its groups, include/league_split.h) */
#ifdef SWOS_SDL_BUILD
    /* Merely inspecting the resident OG world must not rewrite the offer
     * standings cache or make a second source of world state. */
    extern int Expanded_OGWorld_ViewActive(void);
    if(!Expanded_OGWorld_ViewActive())
        capture_native_og_league_table();
#endif
}

/* A READ-ONLY offer snapshot, copied only when native OG has actual league
 * statistics. It is NOT a league simulation or an additional table writer.
 * When a season changes every row is invalidated; no previous-season result
 * may masquerade as the current standings. */
#ifdef SWOS_SDL_BUILD
#define OG_OFFER_TABLES 512u
#define OG_OFFER_ROWS 26u
typedef struct {
    uint8_t used,country,division,count;
    ExpandedLiveRow row[OG_OFFER_ROWS];
} OGOfferTable;
static OGOfferTable s_ogOfferTables[OG_OFFER_TABLES];
static uint16_t s_ogOfferYear=0xffffu;
void DIY_OGStandings_SetSeason(uint16_t year)
{
    if(s_ogOfferYear==year)return;
    memset(s_ogOfferTables,0,sizeof s_ogOfferTables);
    s_ogOfferYear=year;
    fprintf(stderr,"[og-offer-table] reset season=%u (no LWE scoring)\n",
            (unsigned)year);
}
int DIY_OGStandings_Read(uint8_t country,uint8_t division,uint16_t year,
                         ExpandedLiveRow *rows,uint32_t cap,uint32_t *total)
{
    if(total)*total=0;
    if(!rows || !total || year!=s_ogOfferYear)return 0;
    for(uint32_t i=0;i<OG_OFFER_TABLES;++i) {
        const OGOfferTable *t=&s_ogOfferTables[i];
        if(!t->used||t->country!=country||t->division!=division ||
           t->count>cap)continue;
        memcpy(rows,t->row,(size_t)t->count*sizeof(*rows));
        *total=t->count;
        return 1;
    }
    return 0;
}
static void capture_native_og_league_table(void)
{
    const DIYCompetitionEx *comp=&_diyCompetitionStart;
    const unsigned n=(unsigned)comp->base.numTeams;
    /* hasGroups=1/2 can also mark the native slot's progression
     * phase (Career_AutoAdvanceCompetitionSlots), not an invalid
     * league. Verify the ACTUAL table shape instead of rejecting it. */
    if(_gameType!=4 || s_ogOfferYear==0xffffu ||
       comp->base.competitionType!=0 ||
       n<2u || n>OG_OFFER_ROWS ||
       comp->base.matchPairsPerRound!=1u || _numSelectedTeams==0u)
        return;
    ExpandedLiveRow sample[OG_OFFER_ROWS];
    uint8_t country=0,division=0;
    unsigned played=0;
    for(unsigned i=0;i<n;++i) {
        const uint16_t off=comp->matchData.league.teamEntryOffsets[i];
        if(off%18u!=0u || off/18u>=n)return;
        /* Read-only snapshot of a packed standings entry. */
        const DIYTeamStats stat = comp->leagueStandings[off/18u];
        const int32_t sel=stat.teamSelOffset;
        if(sel< -1 || (sel>=0 && (uint32_t)sel>=_numSelectedTeams))
            return;
        const TeamFileEx *team=(const TeamFileEx *)diy_resolve_team(sel);
        if(!team)return;
        const uint8_t currentCountry=World_FileCountry(team->team.countryNumber);
        const uint8_t currentDivision=team->team.league;
        if(!i){country=currentCountry;division=currentDivision;}
        else if(country!=currentCountry || division!=currentDivision)return;
        ExpandedLiveRow *r=&sample[i];
        memset(r,0,sizeof(*r));
        r->club=PACK_BE_U16(team->team.countryNumber,team->team.teamOrdinal);
        memcpy(r->name,team->team.teamName,17u);
        r->name[17]=0;
        r->played=stat.gamesPlayed;
        r->wins=stat.wins;
        r->drawn=stat.draws;
        r->lost=stat.losses;
        r->scored=stat.goalsFor;
        r->conceded=stat.goalsAgainst;
        r->points=stat.points;
        played+=r->played;
        if(r->wins+r->drawn+r->lost!=r->played)return;
        for(unsigned j=0;j<i;++j)if(sample[j].club==r->club)return;
    }
    /* An OG table with zero matches is still a legitimate preseason
     * snapshot, not evidence that the competition failed to initialize.
     * Never synthesize points or simulate matches to fill this cache. */
    OGOfferTable *slot=NULL;
    for(uint32_t i=0;i<OG_OFFER_TABLES;++i)
        if(s_ogOfferTables[i].used &&
           s_ogOfferTables[i].country==country &&
           s_ogOfferTables[i].division==division) {
            slot=&s_ogOfferTables[i];break;
        }
    if(!slot)
        for(uint32_t i=0;i<OG_OFFER_TABLES;++i)
            if(!s_ogOfferTables[i].used) {
                slot=&s_ogOfferTables[i];break;
            }
    if(!slot)return;
    slot->used=1;slot->country=country;
    slot->division=division;slot->count=(uint8_t)n;
    memcpy(slot->row,sample,(size_t)n*sizeof(*sample));
    fprintf(stderr,"[og-offer-table] CAPTURE country=%u division=%u year=%u "
                   "teams=%u played-sum=%u native-slot-phase=%d\n",
            (unsigned)country,(unsigned)division,(unsigned)s_ogOfferYear,
            n,played,(int)comp->base.hasGroups);
}
#endif

/* ================================================================
 * DIY_ComputeAverageTeamStrengthTier
 * asm: d0=count of teams, a0=team ID table (word array)
 * returns d0=avgSkill, d1=tier (clamped 0-7)
 * C: returns packed (avgSkill << 16) | tier
 * ================================================================ */
__attribute__((used, externally_visible))
uint32_t DIY_ComputeAverageTeamStrengthTier(uint16_t count, uint8_t *table)
{
    uint16_t totalPlayers = count * 16;
    uint32_t totalSkill = 0;

    for (int16_t t = (int16_t)count - 1; t >= 0; t--) {
        /* table holds BE-packed `{country, ordinal}` byte pairs — the
         * asm-faithful format used by static dc.b competition data and
         * runtime writers that mirror m68k `move.w` semantics (16-bit
         * BE stores). Asm `move.w (a0,d0.w),d0` returns the packed
         * `(country<<8)|ordinal` id; host-native `teamIds[t]` flips the
         * bytes on LE. Use BE_READ_U16 for the m68k-compatible read.
         *
         * (Earlier revert was wrong: the LE-byte tables that surfaced
         * via Playaveli's intermediate crash were produced by a
         * separate writer-side bug; this read site needs to stay
         * asm-faithful — that's what the live data in europeanChampi
         * 2Copy.unk1 → diyTournamentTeamIds copy uses.) */
        uint16_t teamId = BE_READ_U16(table + (uint16_t)t * 2);
        TeamFileEx *tf = VerifyTeamLoaded(teamId);
        /* Read skill byte at offset 0x6C for each of 16 players, stride 0x26 (38) */
        for (int16_t p = 15; p >= 0; p--) {
            totalSkill += (uint8_t)tf->players[p].price;
        }
    }

    uint16_t avg = (uint16_t)(totalSkill / totalPlayers);
    uint16_t tier = avg >> 2;
    if (tier > 7)
        tier = 7;

    return ((uint32_t)avg << 16) | tier;
}

/* ================================================================
 * InitDIYTournament — initialize tournament data structure
 * ================================================================ */
__attribute__((used, externally_visible))
void InitDIYTournament(void)
{
    DIYCompetition *a2 = &_diyFileBufferCopy.header;

    a2->competitionType = 2;             /* competition type = 2 (tournament) */
    *(uint16_t *)&a2->compSlot = 2;       /* 0x2C: compId + slotId as word */
    a2->isActive = 0;                   /* 0x02 */
    a2->matchStarted = 0;              /* 0x44 */
    a2->careerTeamInvolved = 0;              /* 0x46 */
    a2->resultCode = (int16_t)0xFFFF;    /* 0x3A */
    a2->substitutesCount = 1;            /* 0x3C */
    a2->slotStateA = 3;              /* 0x3E */
    a2->slotStateB = 2;              /* 0x40 */
    a2->slotStateC = 8;              /* 0x42 */
    a2->field_2E = 0xFF;                 /* 0x2E */
    a2->matchPairsPerRound = 0;                   /* 0x50 */

    /* Copy "DIY TOURNAMENT" string into the competition-name field */
    StringCopy(_aDiyTournament, (uint8_t *)_diyFileBufferCopy.header.competitionName);

    a2->startMonth = 0x38;               /* start month */
    a2->endMonth = 0x20;                 /* end month */
    a2->pitchTypeOrSeason = 1;           /* 0x34 */
    a2->pitchType = (int16_t)0xFFFF;     /* 0x36 */
    a2->roundIterator = 3;            /* 0x4C */
    a2->numTeamsInStage = 5;                     /* 0x4E */
    a2->menuState = 0;                     /* 0x4A */

    /* Initialize 6 competition slots from init table.
     * The first slot's _pad_00 doubles as a "doubled cup-bracket"
     * flag during init; clear it before populating. */
    const uint16_t *initTbl = diyTournamentInitTable;
    DIYTournamentSlot *slot = _diyFileBufferCopy.slots;
    *(uint16_t *)slot->_pad_00 = 0;

    a2->totalMatchesInRound = (int16_t)*initTbl++;   /* total teams: 0x52 */
    a2->roundComplete = 0;                    /* 0x54 */
    a2->numTeams = (int16_t)*initTbl;        /* numTeams = first entry: 0x32 */

    for (int16_t s = 5; s >= 0; s--) {
        slot->numTeams      = *initTbl++;
        slot->isLeagueFormat = *initTbl;       /* peek without consuming */
        slot->seedingType   = 0;
        slot->doubleCount   = 0;
        slot->groups        = *initTbl++;
        slot->teamsPerGroup = *initTbl++;
        slot->divisionFactor = *initTbl;       /* peek next (not consumed) */
        slot->formatFlag16E = 1;
        slot->initConst170  = 1;
        slot->formatFlag172 = 1;
        slot->initConst168  = 2;
        slot->playEachTeam  = 1;
        slot++;
    }

    /* Initialize the 64 team-index / seed-order entries to identity
     * (0..63). This is the `teamIndexOrder` field — relocated off the
     * header in the step-3 untangle. It used to live at raw byte 0x5A,
     * overlapping the DIYCompetition header tail, which is what corrupted
     * it on 64-bit (the namePtr growth slid competitionFinished onto it).
     * As a named field past the slots it can't collide with the header. */
    uint8_t *indices = _diyFileBufferCopy.teamIndexOrder;
    for (int16_t i = 0; i <= 0x3F; i++) {
        indices[i] = (uint8_t)i;
    }
}

/* ================================================================
 * DIY_InitCupBracketProgressionTable — build bracket progression
 * table with month interpolation
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_InitCupBracketProgressionTable(void)
{
    DIYCompetitionEx *comp = &_diyCompetitionStart;

    uint16_t *roundFormats = comp->matchData.cup.roundLegs;       /* parent +0x66 */
    uint16_t *roundLegs = comp->matchData.cup.roundPenalties;     /* parent +0x7E */
    uint16_t numRounds = (uint16_t)comp->base.numRounds;

    uint16_t totalMatches = 0;
    uint16_t lastRoundHasExtraMatch = 0;

    for (int16_t r = (int16_t)numRounds - 1; r >= 0; r--) {
        totalMatches += 2;
        if (roundFormats[r] != 2) {
            /* Format != 2: check round legs for extra match */
            lastRoundHasExtraMatch = 1;
            if (roundLegs[r] == 1) {
                lastRoundHasExtraMatch = 0;
                totalMatches--;
            }
        }
    }

    comp->bracketScratch.totalMatches = totalMatches;
    uint16_t matchCount = totalMatches - lastRoundHasExtraMatch;

    uint8_t startMonth = (uint8_t)comp->base.startMonth;
    uint8_t endMonth = (uint8_t)comp->base.endMonth;
    uint8_t *progTable = comp->bracketScratch.progTable;

    if (matchCount == 1) {
        progTable[0] = startMonth;
    } else {
        /* Ensure endMonth > startMonth for interpolation */
        uint8_t adjEndMonth = endMonth;
        if (adjEndMonth < startMonth)
            adjEndMonth += 0x60;

        uint8_t range = adjEndMonth - startMonth;
        uint16_t steps = matchCount - 1;

        for (uint16_t i = 0; i <= steps; i++) {
            uint16_t val = (uint16_t)i * (uint16_t)range / steps;
            progTable[i] = (uint8_t)(startMonth + val);
        }
    }

    /* If last round has extra match, add entry 2 past last month */
    if (lastRoundHasExtraMatch) {
        uint8_t lastMonth = progTable[matchCount - 1];
        progTable[matchCount] = lastMonth + 2;
    }
}

/* ================================================================
 * DIYTournament_BuildMatchesPerTeamProgressionTable — build
 * matches-per-team progression table for tournament format
 * ================================================================ */
__attribute__((used, externally_visible))
void DIYTournament_BuildMatchesPerTeamProgressionTable(void)
{
    DIYTournamentState *t = &_diyFileBufferCopy;
    DIYCompetition *bufs = &t->header;
    uint16_t numSlots = (uint16_t)bufs->totalMatchesInRound;

    /* Sum total matches across all slots */
    uint16_t totalMatches = 0;
    DIYTournamentSlot *slots = t->slots;
    for (int16_t s = 0; s < (int16_t)numSlots; s++) {
        totalMatches += slots[s].matchesPerSlot;
    }

    uint8_t startMonth = (uint8_t)bufs->startMonth;
    uint8_t endMonth = (uint8_t)bufs->endMonth;

    if (totalMatches == 1) {
        slots[0].progressionTable[0] = startMonth;
        return;
    }

    /* Ensure endMonth > startMonth for interpolation */
    uint8_t adjEndMonth = endMonth;
    if (adjEndMonth < startMonth)
        adjEndMonth += 0x60;

    uint8_t range = adjEndMonth - startMonth;
    uint16_t steps = totalMatches - 1;

    /* Walk through slots, filling progression table per-slot */
    int16_t slotIdx = -1;
    uint8_t *progTable = (uint8_t *)0;
    uint16_t slotMatchesRemaining = 0;
    uint16_t matchIdx = 0;

    for (uint16_t i = 0; i <= steps; i++) {
        if (slotMatchesRemaining == 0) {
            slotIdx++;
            slotMatchesRemaining = slots[slotIdx].matchesPerSlot;
            progTable = slots[slotIdx].progressionTable;
        }
        uint16_t val = (uint16_t)matchIdx * (uint16_t)range / steps;
        *progTable++ = (uint8_t)(startMonth + val);
        slotMatchesRemaining--;
        matchIdx++;
    }

}

/* ================================================================
 * DIYTournament_RecalculateMatchesPerTeam — recalculate match counts
 * for all tournament slots, then rebuild progression tables
 * ================================================================ */
__attribute__((used, externally_visible))
void DIYTournament_RecalculateMatchesPerTeam(void)
{
    _diyFileBufferCopy.header.isActive = 1;  /* 0x02 */
    /* nullsub_12 call — no-op */
    _diyFileBufferCopy.header.currentRoundIndex = 0;              /* 0x58: FIELD_3A + 0x1E */
    _diyFileBufferCopy.header.roundComplete = 0;          /* 0x54: FIELD_3A + 0x1A */

    (&_diyCompetitionStart.base)->isActive = 0;

    /* Recalculate match counts per slot */
    DIYTournamentSlot *slots = _diyFileBufferCopy.slots;
    uint16_t numSlots = (uint16_t)_diyFileBufferCopy.header.totalMatchesInRound;

    for (int16_t s = 0; s < (int16_t)numSlots; s++) {
        DIYTournamentSlot *slot = &slots[s];
        if (slot->isLeagueFormat) {
            /* League/grouped: round-robin match count from teamsPerGroup */
            uint16_t teamsPerGroup = slot->teamsPerGroup;
            uint16_t halfTeams = teamsPerGroup >> 1;
            uint16_t matchPairs = slot->teamsPerGroup;
            uint32_t total = (uint32_t)(matchPairs - 1) * matchPairs;
            total >>= 1;
            total = total / halfTeams;
            total *= slot->playEachTeam;
            slot->matchesPerSlot = (uint16_t)total;
            /* (a world's 36-club league phase: its matchdays, include/league_phase.h) */
            const int32_t lp = LeaguePhase_StageDays((uint8_t)_diyFileBufferCopy.header.field_2E,
                                                     slot->groups, slot->teamsPerGroup);
            if (lp)
                slot->matchesPerSlot = (uint16_t)lp;
#ifdef SWOS_SDL_BUILD
            const int bdays=BoliviaCup_OGStageDays((uint8_t)_diyFileBufferCopy.header.field_2E,
                                                    slot->groups,slot->teamsPerGroup);
            if(bdays)slot->matchesPerSlot=(uint16_t)bdays;
#endif
            const int32_t sd = States_StageDays((uint8_t)_diyFileBufferCopy.header.field_2E,     /* (a state's */
                                                slot->groups, slot->teamsPerGroup);              /*  calendar) */
            if (sd)
                slot->matchesPerSlot = (uint16_t)sd;
        } else {
            /* League: default 2 matches */
            slot->matchesPerSlot = 2;
            if (slot->formatFlag16E == 2) {
                /* skip */
            } else if (slot->formatFlag172 == 1) {
                slot->matchesPerSlot = 1;
            }
        }
    }

    /* Rebuild matches-per-team progression table */
    DIYTournament_BuildMatchesPerTeamProgressionTable();

    /* Compute average team strength tier */
    uint16_t numTeams = (uint16_t)_diyFileBufferCopy.header.numTeams;
    uint32_t result = DIY_ComputeAverageTeamStrengthTier(numTeams, (uint8_t *)_diyFileBufferCopy.teamIds);
    _diyFileBufferCopy.header.avgSkill = (uint8_t)(result >> 16);      /* 0x30 */
    _diyFileBufferCopy.header.strengthTier = (uint8_t)(result & 0xFF); /* 0x31 */
}

/* ================================================================
 * GetNextCupRoundStringIndex  (SWOS2.s line 29351)
 *
 * Given current round (cur), total rounds (n), and base add value,
 * returns the string table index for the cup round name.
 * Last 3 rounds map to quarter-final(6), semi-final(7), final(8).
 *
 * Asm: d0=cur, d1=n, d2=add, returns d0=index.
 * ================================================================ */
__attribute__((used, externally_visible))
uint16_t GetNextCupRoundStringIndex(uint16_t cur, uint16_t n, uint16_t add)
{
    if (cur == (uint16_t)(n - 1))
        return 8;   /* final */
    if (cur == (uint16_t)(n - 2))
        return 7;   /* semi-final */
    if (cur == (uint16_t)(n - 3))
        return 6;   /* quarter-final */
    return cur + add - 1;
}

/* ================================================================
 * GetNextCupRoundString  (SWOS2.s line 29376)
 *
 * Returns a pointer to the cup round name string for the next round.
 * Calls GetNextCupRoundStringIndex and indexes into cupRoundStringTable.
 *
 * Asm: d0=cur, d1=n, d2=add, returns a0=string pointer.
 * ================================================================ */
__attribute__((used, externally_visible))
const char *GetNextCupRoundString(uint16_t cur, uint16_t n, uint16_t add)
{
    const char *own = WorldPlayoff_RoundName(cur, n);   /* (a world's play-off: world_playoff.c) */
    if (own)
        return own;
    const int32_t world = WorldCups_RoundStringIndex((uint8_t)_diyCompetitionStart.base.field_2E, cur, n);
    uint16_t idx = world >= 0 ? (uint16_t)world : GetNextCupRoundStringIndex(cur, n, add);
    return (const char *)_cupRoundStringTable[idx];
}

/* ================================================================
 * GetCupRoundStringIndex  (SWOS2.s line 29385)
 *
 * More complex cup round string index calculation with flag, stage,
 * and opt parameters for different tournament formats.
 *
 * Asm: d0=cur, d1=flag, d2=idx, d3=stage, d4=opt, returns d0=index.
 * ================================================================ */
__attribute__((used, externally_visible))
uint16_t GetCupRoundStringIndex(uint16_t cur, uint16_t flag, uint16_t idx,
                                  uint16_t stage, uint16_t opt)
{
    idx--;

    if (flag != 0) {
        if (cur != idx)
            return cur;
        if (flag == 1)
            return 9;   /* final group */
        return 11;      /* final groups */
    }

    /* flag == 0 path */
    if (cur == idx)
        return 8;       /* final */

    idx--;
    if (opt != 0) {
        if (cur == idx)
            return 10;  /* third place play-off */
        idx--;
    }

    if (cur == idx) {
        if (stage == 4)
            return 7;   /* semi-final */
        return cur;
    }

    idx--;
    if (cur == idx) {
        if (stage == 8)
            return 6;   /* quarter-final */
        return cur;
    }

    return cur;
}

/* ================================================================
 * GetCupRoundString  (SWOS2.s line 29437)
 *
 * Returns a pointer to the cup round name string.
 * Calls GetCupRoundStringIndex and indexes into cupRoundStringTable.
 *
 * Asm: d0=cur, d1=flag, d2=idx, d3=stage, d4=opt, returns a0=string.
 * ================================================================ */
__attribute__((used, externally_visible))
const char *GetCupRoundString(uint16_t cur, uint16_t flag, uint16_t idx,
                                uint16_t stage, uint16_t opt)
{
    uint16_t stringIdx = GetCupRoundStringIndex(cur, flag, idx, stage, opt);
    return (const char *)_cupRoundStringTable[stringIdx];
}

/* ================================================================
 * DIY_LoadLeagueScratchFromTable  (SWOS2.s line 35209)
 *
 * Copies the table (GLOBAL_TEAM_NUMBERS bytes; the original's 2000) from diyLeagueSeasonStateTable to
 * diyLeagueScratchBuffer. Uses volatile to prevent GCC from
 * optimizing the copy loop into a memcpy call (no libc available).
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_LoadLeagueScratchFromTable(void)
{
    const volatile uint8_t *src = (const volatile uint8_t *)_diyLeagueSeasonStateTable;
    volatile uint8_t *dst = (volatile uint8_t *)_diyLeagueScratchBuffer;
    int32_t i;
    for (i = (int32_t)World_GlobalEnd() - 1; i >= 0; i--)
        *dst++ = *src++;
}

/* ================================================================
 * DIY_SaveLeagueScratchToTable  (SWOS2.s line 35220)
 *
 * Copies GLOBAL_TEAM_NUMBERS bytes from diyLeagueScratchBuffer back to
 * diyLeagueSeasonStateTable.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_SaveLeagueScratchToTable(void)
{
    volatile uint8_t *dst = (volatile uint8_t *)_diyLeagueSeasonStateTable;
    const volatile uint8_t *src = (const volatile uint8_t *)_diyLeagueScratchBuffer;
    int32_t i;
    for (i = (int32_t)World_GlobalEnd() - 1; i >= 0; i--)
        *dst++ = *src++;
}

/* ================================================================
 * Helper: word-copy between two buffers.
 * Uses volatile to prevent GCC from converting to memcpy.
 * count = number of words minus 1 (matches dbf convention).
 * ================================================================ */
static void copyWords(volatile uint16_t *dst, const volatile uint16_t *src, int16_t count)
{
    int16_t i;
    for (i = count; i >= 0; i--)
        *dst++ = *src++;
}

/* ================================================================
 * Tournament-buffer <-> competitionFileBuffer field maps.
 *
 * diyFileBufferCopy is now the typed DIYTournamentState struct, but the
 * competitionFileBuffer backup keeps the legacy raw byte layout (it's an
 * overlay inside careerFileBuffer). The four copy entry points below were
 * a single flat 2900-byte word copy that relied on the two buffers being
 * byte-identical; they now field-map: the tournament fields by name, plus
 * the trailing current-stage standings region as a flat block (cfb +0x420
 * == the bytes diyCompetitionStart was adjacent to in the old layout,
 * copied to/from the now-standalone diyCompetitionStart). cfb keeps the
 * old overlap, so on the way IN the header's tail
 * (competitionFinished/currentRoundIndex/numRounds...) picks up team-list
 * bytes from cfb's 0x5A overlap — but those are reset by
 * DIY_LoadCurrentCompetitionSlot / unused for tournaments, so they self-
 * heal; teamIndexOrder (a real field past the header) always survives.
 * ================================================================ */
/* Full current-stage diyCompetitionStart image: header through the relocated
 * leagueStandings tail. sizeof() tracks the 32/64-bit struct growth AND the
 * standings untangle (was a hardcoded 0x734 = the old standings-end when they
 * overlaid the cup scratch). stageSnapshot is locked to the same size by a
 * static assert (game_types.h). */
#define DIY_CFB_STANDINGS_LEN  (sizeof(DIYCompetitionEx))

/* --- cfb<->tournament copy ---
 * Post-untangle EVERY career competition slot — competitionFileBuffer (slot 0,
 * = primaryCompetitionBuf) AND the four *Context slots — is a standalone
 * CompetitionSlotBuffer, so this is a single flat struct copy: the
 * DIYTournamentState (header tail incl. currentRoundIndex intact — teamIndexOrder
 * at its real 0x41E, no 0x5A overlay) plus the stage snapshot. No magic offsets,
 * no header collision → type-2 tournaments (WC primary, euro-cup quaternary) keep
 * currentRoundIndex and the per-stage cache fills. The legacy raw-offset field-
 * map (0x5A/0x9A/0x11A/0x15A/0x420) retired with the careerFileBuffer overlay it
 * served. */
static void diy_cfb_to_tournament_clean(const uint8_t *c)
{
    const CompetitionSlotBuffer *s = (const CompetitionSlotBuffer *)c;
    memcpy(&_diyFileBufferCopy, &s->tourn, sizeof(DIYTournamentState));
    memcpy(_diyCompetitionStartBuf, s->stageSnapshot, DIY_CFB_STANDINGS_LEN);
}

static void diy_tournament_to_cfb_clean(uint8_t *c)
{
    CompetitionSlotBuffer *s = (CompetitionSlotBuffer *)c;
    memcpy(&s->tourn, &_diyFileBufferCopy, sizeof(DIYTournamentState));
    memcpy(s->stageSnapshot, _diyCompetitionStartBuf, DIY_CFB_STANDINGS_LEN);
}

/* slot 0 (competitionFileBuffer = primaryCompetitionBuf) and the four *Context
 * slots are all CompetitionSlotBuffers — one flat copy serves every slot. */
static void diy_cfb_to_tournament(void) { diy_cfb_to_tournament_clean((const uint8_t *)&_primaryCompetitionBuf); }
static void diy_tournament_to_cfb(void) { diy_tournament_to_cfb_clean((uint8_t *)&_primaryCompetitionBuf); }

/* Exported buffer-parameterised entry points for the career slot store/load
 * (career_teams.c). A type-2 tournament slot can live in competitionFileBuffer
 * OR any *Context buffer; all are CompetitionSlotBuffers now, so one flat copy
 * serves every slot base. */
__attribute__((used, externally_visible))
void DIY_CfbBufToTournament(const uint8_t *cfb) { diy_cfb_to_tournament_clean(cfb); }

__attribute__((used, externally_visible))
void DIY_TournamentToCfbBuf(uint8_t *cfb) { diy_tournament_to_cfb_clean(cfb); }

/* SaveDIYTournament / DIY_CopyCompetitionFileBufferToDiyFileBufferCopy
 * (SWOS2.s 32343 / 32365): competitionFileBuffer -> diyFileBufferCopy. */
__attribute__((used, externally_visible))
void SaveDIYTournament(void) { diy_cfb_to_tournament(); }

__attribute__((used, externally_visible))
void DIY_CopyCompetitionFileBufferToDiyFileBufferCopy(void) { diy_cfb_to_tournament(); }

/* RestoreDIYTournament / DIY_CopyDiyFileBufferCopyToCompetitionFileBuffer
 * (SWOS2.s 32354 / 32376): diyFileBufferCopy -> competitionFileBuffer. */
__attribute__((used, externally_visible))
void RestoreDIYTournament(void) { diy_tournament_to_cfb(); }

__attribute__((used, externally_visible))
void DIY_CopyDiyFileBufferCopyToCompetitionFileBuffer(void) { diy_tournament_to_cfb(); }

/* ================================================================
 * DIY_CopyCompetitionFileBufferToCompetitionStart  (SWOS2.s line 32431)
 * Copies 546 words (0x222) from competitionFileBuffer to diyCompetitionStart.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_CopyCompetitionFileBufferToCompetitionStart(void)
{
    copyWords((volatile uint16_t *)&_diyCompetitionStart,
              (const volatile uint16_t *)&_primaryCompetitionBuf, (int16_t)(DIY_CUP_COPY_WORDS - 1));
}

/* ================================================================
 * DIY_CopyCompetitionStartToCompetitionFileBuffer  (SWOS2.s line 32442)
 * Copies 546 words from diyCompetitionStart to competitionFileBuffer.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_CopyCompetitionStartToCompetitionFileBuffer(void)
{
    copyWords((volatile uint16_t *)&_primaryCompetitionBuf,
              (const volatile uint16_t *)&_diyCompetitionStart, (int16_t)(DIY_CUP_COPY_WORDS - 1));
}

/* ================================================================
 * DIY_CopyCompetitionFileBufferToCompetitionStart_Alt  (SWOS2.s line 32453)
 * Same as DIY_CopyCompetitionFileBufferToCompetitionStart.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_CopyCompetitionFileBufferToCompetitionStart_Alt(void)
{
    copyWords((volatile uint16_t *)&_diyCompetitionStart,
              (const volatile uint16_t *)&_primaryCompetitionBuf, (int16_t)(DIY_CUP_COPY_WORDS - 1));
}

/* ================================================================
 * DIY_CopyCompetitionStartToCompetitionFileBuffer_Alt  (SWOS2.s line 32464)
 * Same as DIY_CopyCompetitionStartToCompetitionFileBuffer.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_CopyCompetitionStartToCompetitionFileBuffer_Alt(void)
{
    copyWords((volatile uint16_t *)&_primaryCompetitionBuf,
              (const volatile uint16_t *)&_diyCompetitionStart, (int16_t)(DIY_CUP_COPY_WORDS - 1));
}

/* ================================================================
 * SaveDIYLeague  (SWOS2.s line 33301)
 * Copies 922 words from competitionFileBuffer to diyCompetitionStart.
 * ================================================================ */
__attribute__((used, externally_visible))
void SaveDIYLeague(void)
{
    copyWords((volatile uint16_t *)&_diyCompetitionStart,
              (const volatile uint16_t *)&_primaryCompetitionBuf,
              (int16_t)(sizeof(DIYCompetitionEx) / 2 - 1));
}

/* ================================================================
 * RestoreDIYLeague  (SWOS2.s line 33312)
 * Copies the whole league image (sizeof(DIYCompetitionEx)/2 words, incl. the
 * relocated leagueStandings; was 922 words) diyCompetitionStart -> cfb.
 * ================================================================ */
__attribute__((used, externally_visible))
void RestoreDIYLeague(void)
{
    copyWords((volatile uint16_t *)&_primaryCompetitionBuf,
              (const volatile uint16_t *)&_diyCompetitionStart,
              (int16_t)(sizeof(DIYCompetitionEx) / 2 - 1));
}

/* ================================================================
 * DIY_SaveCompetitionFileBufferToDIYCompetition  (SWOS2.s line 33323)
 * Copies the whole league image (sizeof(DIYCompetitionEx)/2 words, incl. the
 * relocated leagueStandings; was 922 words) cfb -> diyCompetitionStart.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_SaveCompetitionFileBufferToDIYCompetition(void)
{
    copyWords((volatile uint16_t *)&_diyCompetitionStart,
              (const volatile uint16_t *)&_primaryCompetitionBuf,
              (int16_t)(sizeof(DIYCompetitionEx) / 2 - 1));
}

/* ================================================================
 * DIY_RestoreCompetitionFileBufferFromDIYCompetition  (SWOS2.s line 33334)
 * Copies the whole league image (sizeof(DIYCompetitionEx)/2 words, incl. the
 * relocated leagueStandings; was 922 words) diyCompetitionStart -> cfb.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_RestoreCompetitionFileBufferFromDIYCompetition(void)
{
    copyWords((volatile uint16_t *)&_primaryCompetitionBuf,
              (const volatile uint16_t *)&_diyCompetitionStart,
              (int16_t)(sizeof(DIYCompetitionEx) / 2 - 1));
}

/* ================================================================
 * InitDIYCup  (SWOS2.s line 32419)
 *
 * Initialize diyCompetitionStart for DIY Cup mode.
 * Sets competition type, default fields, "DIY CUP" name,
 * 6 round config slots with legs=1, and sequential team indices.
 *
 * Asm: no params, no return value.
 * ================================================================ */
__attribute__((used, externally_visible))
void InitDIYCup(void)
{
    DIYCompetitionEx *comp = &_diyCompetitionStart;

    uint8_t *a2raw = (uint8_t *)(comp);

    comp->base.competitionType = DIY_CUP;       /* competition type = cup */
    *(uint16_t *)&comp->base.compSlot = 1;       /* 0x2C: compId + slotId as word */
    comp->base.menuState = 0;                     /* 0x4A */
    comp->base.subRoundCounter = 1;             /* 0x5C */
    comp->base.isActive = 0;                   /* 0x02 */
    comp->base.matchStarted = 0;              /* 0x44 */
    comp->base.careerTeamInvolved = 0;              /* 0x46 */
    comp->base.resultCode = (int16_t)0xFFFF;    /* 0x3A */
    comp->base.substitutesCount = 1;            /* 0x3C */
    comp->base.slotStateA = 3;              /* 0x3E */
    comp->base.slotStateB = 2;              /* 0x40 */
    comp->base.slotStateC = 8;              /* 0x42 */
    comp->base.field_2E = 0xFF;                 /* 0x2E */
    comp->base.hasGroups = 0;                   /* 0x48 */

    /* Copy "DIY CUP" string to offset 4 */
    StringCopy(_aDiyCup, a2raw + 4);

    comp->base.startMonth = 0x38;               /* start month */
    comp->base.endMonth = 0x20;                 /* end month */
    comp->base.pitchTypeOrSeason = 1;           /* 0x34 */
    comp->base.pitchType = (int16_t)0xFFFF;     /* 0x36 */
    comp->base.numTeams = 0x10;                 /* numTeams = 16 */
    comp->base.numRounds = 4;                   /* 0x5A */
    comp->base.playEachTeam = 0;               /* 0x5E */
    comp->minSubstitutes = 3;
    comp->pointsForAWin = 5;
    comp->matchData.cup.currentMatchIndex = 0;

    /* Initialize 6 round config slots: legs=1 for each (roundLegs[i] /
     * roundExtraTime[i] / roundPenalties[i]) for i=0..5. */
    for (int16_t s = 0; s <= 5; s++) {
        comp->matchData.cup.roundLegs[s] = 1;
        comp->matchData.cup.roundExtraTime[s] = 1;
        comp->matchData.cup.roundPenalties[s] = 1;
    }

    /* Initialize 64 team indices (0..63) at teamGridPairings */
    uint8_t *indices = ((DIYCompetitionEx *)a2raw)->teamGridPairings;
    uint8_t idx = 0;
    for (int16_t i = 0x3F; i >= 0; i--) {
        *indices++ = idx++;
    }
}

/* ================================================================
 * DIY_ShuffleTeamOrderList  (SWOS2.s line 32626)
 *
 * Initialize sequential order list at diyCompetitionStart+0x30E,
 * then Fisher-Yates shuffle it using Rand2.
 * Count = word at offset 0x50 of diyCompetitionStart.
 *
 * Asm: no params, no return value.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_ShuffleTeamOrderList(void)
{
    DIYCompetitionEx *comp = &_diyCompetitionStart;

    uint8_t *orderList = comp->teamShuffleOrder;
    uint16_t count = (uint16_t)comp->base.matchPairsPerRound;

    /* Initialize sequential order: 0, 1, 2, ..., count-1 */
    uint8_t val = 0;
    for (int16_t i = (int16_t)count - 1; i >= 0; i--) {
        *orderList++ = val++;
    }

    /* Fisher-Yates shuffle */
    orderList = comp->teamShuffleOrder;
    for (int16_t j = (int16_t)count - 1; j >= 0; j--) {
        uint16_t r = Rand2();
        uint16_t k = (uint16_t)(((uint32_t)r * count) >> 8);
        uint8_t tmp = orderList[j];
        orderList[j] = orderList[k];
        orderList[k] = tmp;
    }
}

/* ================================================================
 * DIY_ShuffleTeamGridPairs  (SWOS2.s line 32986)
 *
 * Fisher-Yates shuffle of team grid pairs at offset 0x2CE.
 * Number of entries = count * 2, where count = word at offset 0x50.
 *
 * Asm: no params, no return value.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_ShuffleTeamGridPairs(void)
{
    DIYCompetitionEx *comp = &_diyCompetitionStart;

    uint8_t *gridPairs = comp->teamGridPairings;
    uint16_t count = (uint16_t)comp->base.matchPairsPerRound;
    uint16_t numEntries = count * 2;

    for (int16_t i = (int16_t)numEntries - 1; i >= 0; i--) {
        uint16_t r = Rand2();
        uint16_t j = (uint16_t)(((uint32_t)r * numEntries) >> 8);
        uint8_t tmp = gridPairs[i];
        gridPairs[i] = gridPairs[j];
        gridPairs[j] = tmp;
    }
}

/* ================================================================
 * DIY_SyncProgressToDiyFileBufferCopy  (SWOS2.s line 33235)
 *
 * If word at diyCompetitionStart+0x48 is non-zero, copy two
 * progress words (offsets 0x44, 0x46) from diyCompetitionStart
 * to diyFileBufferCopy.
 *
 * Also used for DIY_SyncProgressToDiyFileBufferCopy_2 (line 33694)
 * which is an identical duplicate.
 *
 * Asm: no params, no return value.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_SyncProgressToDiyFileBufferCopy(void)
{
    if ((&_diyCompetitionStart.base)->hasGroups == 0)
        return;
    _diyFileBufferCopy.header.matchStarted = (&_diyCompetitionStart.base)->matchStarted;
    _diyFileBufferCopy.header.careerTeamInvolved = (&_diyCompetitionStart.base)->careerTeamInvolved;
}

/* ================================================================
 * DIY_ValidateLeagueScratchBuffer  (SWOS2.s line 35077)
 *
 * Checksum validation of diyLeagueScratchBuffer.
 * Part 1: sum all 2000 bytes — if non-zero, panic with code 0x4444.
 * Part 2: if teamsLoaded, read count and offset from teamFileBuffer,
 *          sum that portion — if non-zero, panic with code 0x5555.
 *
 * Asm: no params, no return value. Saves/restores all registers.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_ValidateLeagueScratchBuffer(void)
{
    /* Part 1: checksum the entire scratch buffer (GLOBAL_TEAM_NUMBERS bytes).
     * Use volatile to prevent LTO from optimizing the checksum loop. */
    uint8_t checksum = 0;
    volatile uint8_t *p = _diyLeagueScratchBuffer;
    for (int32_t i = (int32_t)World_GlobalEnd() - 1; i >= 0; i--) {
        checksum += *p++;
    }
    if (checksum != 0) {
        _panicReasonCode = 0x4444;
        PanicHaltLoop();
    }

    /* Part 2: validate loaded team portion */
    if (_teamsLoaded == 0)
        return;

    volatile uint16_t *tfb = (volatile uint16_t *)_teamFileBuffer;
    uint16_t count = tfb[0];
    uint16_t offset = tfb[2];  /* word at offset 4 = index 2 */
#if SWOS_WORLDS
    /* A country over two team files (include/world.h): its moves balance over both -- a club
     * up from the second, one down from the first --, its whole range of global numbers. */
    {
        extern uint16_t _teamsCountryNumbers[256];
        const uint8_t c = World_FileCountry(_teamFileBuffer[2]);
        if (count && World_SecondFile(c)) {
            offset = World_CountryBase((uint8_t)c);
            count = World_CountryCount((uint8_t)c);
        }
    }
#endif
    /* Fail closed on an invalid OG range before walking the scratch
     * memory. A malformed range must never turn into a Windows access
     * violation or silently corrupt another country's mobility bytes. */
    if((unsigned)offset>(unsigned)World_GlobalEnd() ||
       (unsigned)count>(unsigned)World_GlobalEnd()-(unsigned)offset) {
#ifdef SWOS_SDL_BUILD
        if(_gameType==4 && EXPANDED_WORLD_OG_ONLY) {
            extern volatile uint16_t _seasonUpdateInProgress;
            fprintf(stderr,"[og-season-scratch] INVALID_RANGE "
                "world=%s file=%u offset=%u count=%u max=%u\n",
                World_Tag(),(unsigned)_teamFileBuffer[2],
                (unsigned)offset,(unsigned)count,
                (unsigned)World_GlobalEnd());
            if(_seasonUpdateInProgress) {
                extern void Expanded_YearEndReportFault(const char *);
                Expanded_YearEndReportFault("OG_MOBILITY_RANGE_INVALID");
                return;
            }
        }
#endif
        _panicReasonCode=0x5555;
        PanicHaltLoop();
    }
    volatile uint8_t *teamData = _diyLeagueScratchBuffer + offset;
#ifdef SWOS_SDL_BUILD
    volatile uint8_t *const teamStart = teamData;
#endif

    checksum = 0;
    for (int16_t i = (int16_t)(count - 1); i >= 0; i--) {
        checksum += *teamData++;
    }
    if (checksum != 0) {
#ifdef SWOS_SDL_BUILD
        /* A country-level imbalance at the native year boundary is
         * not a cosmetic failure: identify the actual nonzero team
         * movements before the original OG panic. Never cancel or
         * invent a promotion simply to make the checksum pass. */
        if (_gameType == 4) {
            unsigned reported = 0u;
            fprintf(stderr,"[og-season-scratch] FILE_BALANCE_MISMATCH "
                "world=%s file-country=%u offset=%u count=%u "
                "sum-mod256=%u reason=OG_MOBILITY_UNBALANCED\n",
                World_Tag(),(unsigned)_teamFileBuffer[2],
                (unsigned)offset,(unsigned)count,(unsigned)checksum);
            unsigned nonzero=0u;
            int32_t positive=0,negative=0;
            for(unsigned i=0;i<count;++i) {
                const int8_t delta=(int8_t)teamStart[i];
                if(!delta)continue;
                ++nonzero;
                if(delta>0)positive+=(int32_t)delta;
                else negative+=(int32_t)delta;
                if(reported<12u) {
                    fprintf(stderr,"[og-season-scratch] DELTA "
                        "global=%u value=%d\n",
                        (unsigned)offset+i,(int)delta);
                    ++reported;
                }
            }
            fprintf(stderr,"[og-season-scratch] MOBILITY_SUMMARY "
                "country=%u positive=%ld negative=%ld "
                "signed-total=%ld nonzero=%u reported=%u\n",
                (unsigned)World_FileCountry(_teamFileBuffer[2]),
                (long)positive,(long)negative,
                (long)(positive+negative),nonzero,reported);
        }
#endif
#ifdef SWOS_SDL_BUILD
        /* This is the OG validator, not a recoverable match. In
         * Expanded CAREER, stop the season transaction instead of a
         * Windows trap, and prohibit writing a new CAR. All other
         * original game modes retain the OG panic. */
        { extern volatile uint16_t _seasonUpdateInProgress;
          if(_gameType==4 && EXPANDED_WORLD_OG_ONLY &&
             _seasonUpdateInProgress) {
              extern void Expanded_YearEndReportFault(const char *);
              Expanded_YearEndReportFault("OG_MOBILITY_BALANCE_5555");
              return;
          }
        }
#endif
        _panicReasonCode = 0x5555;
        PanicHaltLoop();
    }
}

/* ================================================================
 * DIY_ApplyHomeAwaySwapFlagsToTeamGridPairs  (SWOS2.s line 32826)
 *
 * Separates team grid pairs into two halves (home/away) based on
 * flags byte bit 0, using a temporary buffer, then writes them
 * back interleaved.
 *
 * Asm: no params, no return value.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_ApplyHomeAwaySwapFlagsToTeamGridPairs(void)
{
    DIYCompetitionEx *comp = &_diyCompetitionStart;

    uint16_t count = (uint16_t)comp->base.matchPairsPerRound;
    uint8_t temp[64];
    uint8_t *lowHalf = temp;
    uint8_t *highHalf = temp + count;
    uint8_t *grid = comp->teamGridPairings;
    uint8_t *flags = comp->matchData.cup.cupRoundResults;

    SWOS_DBG("[bug23-swap] ENTER count=%u grid[0..7]="
                    "%02X %02X %02X %02X %02X %02X %02X %02X "
                    "flags[0..3]=%02X %02X %02X %02X\n",
            (unsigned)count,
            grid[0], grid[1], grid[2], grid[3],
            grid[4], grid[5], grid[6], grid[7],
            flags[0], flags[1], flags[2], flags[3]);

    for (int16_t i = (int16_t)count - 1; i >= 0; i--) {
        if (*flags++ & 1) {
            /* Swapped: team1→high, team2→low */
            *highHalf++ = *grid++;
            *lowHalf++ = *grid++;
        } else {
            /* Normal: team1→low, team2→high */
            *lowHalf++ = *grid++;
            *highHalf++ = *grid++;
        }
    }

    /* Copy temp back to grid (volatile to prevent memcpy optimization) */
    volatile uint8_t *vsrc = temp;
    volatile uint8_t *vdst = comp->teamGridPairings;
    uint16_t total = count * 2;
    for (int16_t j = (int16_t)total - 1; j >= 0; j--) {
        *vdst++ = *vsrc++;
    }

    SWOS_DBG("[bug23-swap] EXIT  grid[0..7]="
                    "%02X %02X %02X %02X %02X %02X %02X %02X\n",
            comp->teamGridPairings[0], comp->teamGridPairings[1],
            comp->teamGridPairings[2], comp->teamGridPairings[3],
            comp->teamGridPairings[4], comp->teamGridPairings[5],
            comp->teamGridPairings[6], comp->teamGridPairings[7]);
}

/* ================================================================
 * DIY_ReorderTeamGridByOrderList  (SWOS2.s line 32795)
 *
 * Apply home/away swap flags, then reorder team grid entries
 * according to the order list at offset 0x30E.
 *
 * Asm: no params, no return value.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_ReorderTeamGridByOrderList(void)
{
    DIY_ApplyHomeAwaySwapFlagsToTeamGridPairs();

    DIYCompetitionEx *comp = &_diyCompetitionStart;

    uint8_t *grid = comp->teamGridPairings;
    uint16_t count = (uint16_t)comp->base.matchPairsPerRound;

    /* Copy grid[0..count-1] to temp (volatile to prevent memcpy optimization) */
    uint8_t temp[64];
    volatile uint8_t *vsrc = grid;
    volatile uint8_t *vdst = temp;
    for (int16_t i = (int16_t)count - 1; i >= 0; i--) {
        *vdst++ = *vsrc++;
    }

    /* Reorder: grid[i] = temp[orderList[i]] */
    uint8_t *orderList = comp->teamShuffleOrder;
    uint8_t *dst = comp->teamGridPairings;
    for (int16_t j = (int16_t)count - 1; j >= 0; j--) {
        uint16_t idx = *orderList++;
        idx &= 0xFF;
        *dst++ = temp[idx];
    }
}

/* ================================================================
 * Static helper: decrement missing team count if team not loaded
 * (was DIY_DecrementMissingTeamCountIfNotLoaded, SWOS2.s line 32911)
 *
 * Reads team number from teamIds[gridByte], calls VerifyTeamLoaded,
 * decrements counter at comp+0x4C if team category byte != 1.
 * ================================================================ */
static void decrementMissingIfNotLoaded(uint8_t *comp, uint16_t *teamIds, uint16_t gridByte)
{
    DIYCompetition *compS = (DIYCompetition *)comp;
    gridByte &= 0xFF;
    /* teamIds is cupTeamIds — BE-packed per 295c9f3. */
    uint16_t teamNum = BE_READ_U16(&teamIds[gridByte]);
    TeamFileEx *teamPtr = VerifyTeamLoaded(teamNum);
    if (teamPtr->team.teamControls != 1) {
        compS->roundIterator -= 1;
    }
}

/* ================================================================
 * DIY_RecountMissingTeamsInTeamGrid  (SWOS2.s line 32864)
 *
 * Count teams that failed to load in the current cup bracket.
 * Two paths: tournament slot check (offset 0x48 != 0) or general
 * loop through all team grid pairs.
 *
 * Asm: no params, no return value.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_RecountMissingTeamsInTeamGrid(void)
{
    DIYCompetitionEx *comp = &_diyCompetitionStart;

    uint8_t *a6 = (uint8_t *)(comp);
    uint16_t *teamIds = comp->cupTeamIds;
    uint8_t *grid = comp->teamGridPairings;
    uint8_t *flags = comp->matchData.cup.cupRoundResults;  /* parent 0x8A */

    if (comp->base.hasGroups != 0) {
        /* Tournament slot path */
        uint8_t *slot = (uint8_t *)&_diyFileBufferCopy;
        uint16_t slotIdx = (uint16_t)_diyFileBufferCopy.header.roundComplete;
        slot += (uint32_t)slotIdx * 0x76;
        DIYTournamentSlot *s = (DIYTournamentSlot *)(slot + offsetof(DIYTournamentState, slots));

        if (s->doubleCount != 0) {
            /* Slot has doubled-count flag set */
            if (!(flags[0] & 2))
                return;
            decrementMissingIfNotLoaded(a6, teamIds, (uint8_t)grid[0]);
            decrementMissingIfNotLoaded(a6, teamIds, (uint8_t)grid[1]);
            return;
        }
        if (s->divisionFactor == 1)
            goto mainLoop;
        /* +0x1D2 from slot byte base = +0x78 from DIYTournamentSlot start
         * = next slot's doubleCount (0x76 stride + +0x02). */
        if (s[1].doubleCount == 0)
            goto mainLoop;
        return;
    }

mainLoop:
    {
        uint16_t count = (uint16_t)comp->base.totalMatchesInRound;
        for (int16_t i = (int16_t)count - 1; i >= 0; i--) {
            if (flags[0] & 2) {
                uint8_t d0;
                if (flags[0] & 1) {
                    d0 = grid[0];  /* home team */
                } else {
                    d0 = grid[1];  /* away team */
                }
                decrementMissingIfNotLoaded(a6, teamIds, d0);
            }
            flags++;
            grid += 2;
        }
    }
}

/* ================================================================
 * DIY_BuildTeamSelectionPointerCache  (SWOS2.s line 32544)
 *
 * Two parts:
 * 1) Build relative pointer cache (team ptr - selTeamsPtr) at
 *    offset 0x344 + idx*4 for each team in the grid.
 * 2) Count non-national teams (category byte != 1) into offset 0x4C.
 *
 * Asm: no params, no return value.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_BuildTeamSelectionPointerCache(void)
{
    DIYCompetitionEx *comp = &_diyCompetitionStart;

    uint8_t *a2 = (uint8_t *)(comp);
    uint8_t *gridPtr = comp->teamGridPairings;
    uint16_t *teamIds = comp->cupTeamIds;
    uint16_t count = (uint16_t)comp->base.numTeams;

    /* Part 1: build relative pointer cache (teamOffsetTable inside
     * bracketScratch). cupTeamIds holds BE-packed `{country, ordinal}`
     * byte pairs (295c9f3 convention) — read via BE_READ_U16. */
    for (int16_t i = (int16_t)count - 1; i >= 0; i--) {
        int16_t gridIdx = (int8_t)*gridPtr++;   /* ext.w d6: sign-extend */
        uint16_t teamNum = BE_READ_U16(&teamIds[gridIdx]);
        TeamFileEx *teamPtr = VerifyTeamLoaded(teamNum);
        /* Store the team IDENTITY (step-4 phase 3): -1 for careerTeam, else the
         * selTeamsPtr array index. Replaces the old signed byte offset — careerTeam
         * is now resolved by a branch, not `&selTeamsPtr + (negative)`, so it need
         * not live below selTeamsPtr. */
        int32_t relOff = diy_team_to_identity((uint8_t *)teamPtr);
        comp->bracketScratch.teamOffsetTable[(uint16_t)gridIdx] = relOff;
    }

    /* Part 2: count non-national teams */
    comp->base.roundIterator = 0;
    gridPtr = comp->teamGridPairings;
    teamIds = comp->cupTeamIds;
    count = (uint16_t)comp->base.numTeams;

    for (int16_t j = (int16_t)count - 1; j >= 0; j--) {
        uint16_t gridByte = (uint8_t)*gridPtr++;
        uint16_t teamNum = BE_READ_U16(&teamIds[gridByte]);
        TeamFileEx *teamPtr = VerifyTeamLoaded(teamNum);
        if (teamPtr->team.teamControls != 1) {
            comp->base.roundIterator += 1;
        }
    }
}

#ifdef SWOS_DEBUG_AUTOSKIP
/* Stage-3 shared non-writing regression check for a REMOVED teamOffsetTable
 * rebuild band-aid (TEAMOFFSETTABLE_OVERLAY_UNTANGLE.md §4). Runs the rebuild,
 * diffs its only two mutations (teamOffsetTable + roundIterator), then RESTORES
 * both so the live state is byte-identical to a production build (no rebuild),
 * and logs if either would have changed (= the selTeams-index staleness is back,
 * which Part B's overlay retirement was supposed to have killed). Used by every
 * removed rebuild site so debug builds keep catching a regression while
 * production carries no rebuild. */
void DIY_TotRebuildRegressionCheck(const char *site)
{
    int16_t ri = _diyCompetitionStart.base.roundIterator;
    int32_t tot[64];
    for (int i = 0; i < 64; i++)
        tot[i] = _diyCompetitionStart.bracketScratch.teamOffsetTable[i];
    DIY_BuildTeamSelectionPointerCache();
    int m = 0, first = -1;
    long nf = 0;
    for (int i = 0; i < 64; i++)
        if (_diyCompetitionStart.bracketScratch.teamOffsetTable[i] != tot[i]) {
            if (first < 0) { first = i; nf = (long)_diyCompetitionStart.bracketScratch.teamOffsetTable[i]; }
            m++;
        }
    int ri_new = _diyCompetitionStart.base.roundIterator;
    int ri_chg = (ri_new != ri);
    for (int i = 0; i < 64; i++)
        _diyCompetitionStart.bracketScratch.teamOffsetTable[i] = tot[i];
    _diyCompetitionStart.base.roundIterator = ri;
    if (m || ri_chg)
        SWOS_AUTOSKIP_LOG("[tot-rebuild] %s: REMOVED but rebuild WOULD CHANGE tot=%d/64 "
                          "(idx %d %ld->%ld) roundIter(%d->%d) -> STALENESS BACK, revisit",
                          site, m, first, (long)(first >= 0 ? tot[first] : 0), nf, ri, ri_new);
    else
        SWOS_AUTOSKIP_LOG("[tot-rebuild] %s: band-aid REMOVED, no-rebuild state stays correct", site);
}
#endif

/* ================================================================
 * DIY_InitCupBracketState  (SWOS2.s line 32425)
 *
 * Initialize the cup bracket state: calculate rounds from team count,
 * clear flags and counters, set random phase, compute team strength.
 *
 * Calls: DIY_BuildTeamSelectionPointerCache,
 *        DIY_InitCupBracketProgressionTable,
 *        DIY_ComputeAverageTeamStrengthTier
 *
 * Asm: no params, no return value.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_InitCupBracketState(void)
{
    DIY_BuildTeamSelectionPointerCache();

    DIYCompetitionEx *comp = &_diyCompetitionStart;

    uint8_t *a2 = (uint8_t *)(comp);
    uint16_t halfTeamsVal = (uint16_t)comp->base.numTeams >> 1;
    comp->base.matchPairsPerRound = (int16_t)halfTeamsVal;
    comp->base.totalMatchesInRound = (int16_t)halfTeamsVal;

    /* Count number of rounds (log2 of halfTeams) */
    uint16_t numRoundsVal = 0;
    uint16_t temp = (uint16_t)comp->base.numTeams >> 1;
    while (temp != 0) {
        numRoundsVal++;
        temp >>= 1;
    }
    comp->base.numRounds = (int16_t)numRoundsVal;

    comp->base.roundComplete = 0;
    comp->base.currentRoundIndex = 0;
    comp->base.isActive = 1;
    comp->base.competitionFinished = 0;
    comp->matchData.cup.competitionFormat = 0;

    /* Get round format for current round (round 0): from cup roundLegs[currentRoundIndex] */
    uint16_t roundIdx = (uint16_t)comp->base.currentRoundIndex;  /* 0 */
    comp->matchData.cup.roundFormat = comp->matchData.cup.roundLegs[roundIdx];

    /* If only 1 team pair and replay mode != 2, clear replay */
    if (comp->base.matchPairsPerRound == 1) {
        if (comp->matchData.cup.roundFormat != 2) {
            comp->matchData.cup.roundFormat = 0;
        }
    }

    /* Clear counters */
    comp->bracketScratch.groupSectionFlag = 0;
    comp->bracketScratch.secondLegCounter = 0;
    comp->bracketScratch.curMonthIdx = 0;
    comp->bracketScratch.matchCount = 0;

    /* Clear 32 bytes of flags at offset 0x8A (volatile to prevent memset optimization) */
    volatile uint8_t *flagPtr = comp->matchData.cup.cupRoundResults;
    for (int16_t i = 0x1F; i >= 0; i--) {
        *flagPtr++ = 0;
    }

    /* Set random phase from start month */
    comp->base.viewRandomPhase = (uint8_t)comp->base.startMonth;
    _viewRandomPhase = comp->base.viewRandomPhase;

    /* Build bracket progression table */
    DIY_InitCupBracketProgressionTable();

    /* Compute average team strength tier */
    uint16_t numTeams = (uint16_t)(&_diyCompetitionStart.base)->numTeams;
    uint32_t result = DIY_ComputeAverageTeamStrengthTier(numTeams, (uint8_t *)_diyCompetitionStart.cupTeamIds);
    (&_diyCompetitionStart.base)->avgSkill = (uint8_t)(result >> 16);
    (&_diyCompetitionStart.base)->strengthTier = (uint8_t)(result & 0xFF);
}

/* ================================================================
 * DIY_RecomputeCompetitionDerivedFields  (SWOS2.s line 33006)
 *
 * Computes derived fields from the competition structure: rounds,
 * fixture counts, random phase, progression table, strength tier.
 *
 * Asm: no params, no return.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_RecomputeCompetitionDerivedFields(void)
{
    DIY_CacheSelectedTeamPointers();
    DIYCompetitionEx *comp = &_diyCompetitionStart;

    uint8_t *a2 = (uint8_t *)(comp);

    /* numTeams / matchesPerFixtureRound = groupsPerRound */
    int16_t numTeams = comp->base.numTeams;
    uint16_t matchesPerRound = (uint16_t)comp->base.matchPairsPerRound;
    uint16_t groupsPerRound = (uint16_t)((uint32_t)(int32_t)numTeams / matchesPerRound);
    comp->base.totalMatchesInRound = (int16_t)groupsPerRound;

    comp->leagueSectionState.sectionMatchesProgress = 0;

    uint16_t halfGroups = groupsPerRound >> 1;
    comp->leagueSectionState.halfGroupCount = halfGroups;

    uint16_t matchesPerHalf = halfGroups * matchesPerRound;
    comp->leagueSectionState.matchesPerHalf = matchesPerHalf;

    comp->leagueSectionState.halfGroupsCounter = 0;
    comp->leagueMatchProgress = 0;
    comp->leagueCurrentSlot = 0;

    /* totalMatchesPerSection = (groupsPerRound - 1) * groupsPerRound / 2 */
    uint16_t totalMatchesPerSection = (uint16_t)(((uint16_t)(groupsPerRound - 1) * groupsPerRound) >> 1);
    comp->matchData.league.totalMatchesPerSection = totalMatchesPerSection;
    comp->matchData.league.totalMatchesPerSectionLive = totalMatchesPerSection;

    /* matchesPerSeason = totalMatchesPerSection / halfGroups * playEachTeam */
    int16_t totalSigned = (int16_t)totalMatchesPerSection;
    uint16_t matchesPerSeason = (uint16_t)((uint32_t)(int32_t)totalSigned / halfGroups);
    matchesPerSeason *= (uint16_t)comp->base.playEachTeam;
    comp->leagueTotalMatches = matchesPerSeason;

    comp->minSubstitutes = (uint16_t)comp->base.playEachTeam;  /* repurposed as section-progression counter */
    comp->matchesPlayedCount = 0;
    comp->base.isActive = 1;

    comp->base.viewRandomPhase = (uint8_t)comp->base.startMonth;
    _viewRandomPhase = comp->base.viewRandomPhase;

    DIY_RecomputeCompetitionDerivedProgressionTable();

    uint16_t teamCount = (uint16_t)comp->base.numTeams;
    uint32_t result = DIY_ComputeAverageTeamStrengthTier(teamCount, (uint8_t *)_diyCompetitionStart.matchData.league.leagueTeamIds);
    comp->base.avgSkill = (uint8_t)(result >> 16);
    comp->base.strengthTier = (uint8_t)(result & 0xFF);
}

/* ================================================================
 * getCurrentFixtureTeamPtrs  (SWOS2.s line 33148)
 *
 * Determines the two team competition record pointers for the
 * current fixture. Uses European Championship fixture data or
 * the general fixture schedule table.
 *
 * Returns pointers via output params.
 * ================================================================ */
static void getCurrentFixtureTeamPtrs(uint8_t **team1Out, uint8_t **team2Out)
{
#ifdef SWOS_SDL_BUILD
    if(s_ceBoardActive) {
        *team1Out=(uint8_t *)&_diyCompetitionStart+
            (size_t)s_ceBoardHomeRow*sizeof(DIYTeamStats);
        *team2Out=(uint8_t *)&_diyCompetitionStart+
            (size_t)s_ceBoardAwayRow*sizeof(DIYTeamStats);
        return;
    }
    if (BoliviaCup_OGPair(team1Out,team2Out))return;
#endif
    if (LeagueSplit_Pair(team1Out, team2Out))   /* (after a world league's split: its days) */
        return;
    if (LeaguePhase_Pair(team1Out, team2Out))   /* (a world's league phase: its draw) */
        return;
    if (States_Pair(team1Out, team2Out))        /* (a world's state championship: its calendar, states.c) */
        return;
    DIYCompetitionEx *compEx = &_diyCompetitionStart;

    uint8_t *a0 = (uint8_t *)(compEx);
    uint16_t d5 = (uint16_t)compEx->base.subRoundCounter;
    d5 = (uint16_t)(d5 * (uint16_t)compEx->base.totalMatchesInRound);
    /* fixturePositions = shuffleAndPad[d5..]. Original asm uses the raw
     * byte offset 0xEE (parent-relative) but on 64-bit DIYCompetition
     * grew by +8 from the namePtr pointer-width change (see size_check
     * at game_types.h:599), so the raw offset reads 8 bytes too early —
     * inside cupRoundResults[100], producing garbage like 56/74/92/110
     * for the team grid lookup. Use the typed field so the address is
     * bitness-correct on both 32 and 64-bit. */
    uint8_t *fixturePositions = compEx->matchData.league.shuffleAndPad + d5;

    /* Select fixture schedule: EC fixture data or general table */
    uint8_t *schedule;
    uint8_t compId = compEx->base.field_2E;
    if (compId == COMPID_europeanChampionships || compId == COMPID_europeanChampionships2) {
        schedule = _euroChampFixtureData;
    } else {
        uint16_t groups = (uint16_t)compEx->base.totalMatchesInRound;
        schedule = groups > 24u ? NULL :   /* past the OG tables: see below */
                   (uint8_t *)_fixtureSchedulePtrTable[groups - 2];  /* drop const for schedule += writes below */
    }

    /* Advance to current round fixture pair */
    uint16_t roundIdx = _diyCompetitionStart.leagueSectionState.sectionMatchesProgress;
    /* The OG pair tables end at 24 clubs. A larger 26/27 league is played by the
     * Competition Engine: hand back a valid neighbouring pair instead of reading
     * past the table. */
    uint8_t pair[2];
    if (!schedule) {
        const uint16_t n = (uint16_t)compEx->base.totalMatchesInRound;
        pair[0] = (uint8_t)(roundIdx % n);
        pair[1] = (uint8_t)((roundIdx + 1u) % n);
        schedule = pair;
    } else
        schedule += roundIdx * 2;

    /* Team A: position index → grid index → competition record */
    uint16_t posA = schedule[0];
    int16_t gridIdxA = (int8_t)fixturePositions[posA];
    uint32_t offsetA = (uint16_t)gridIdxA * 18u;
    uint8_t *team1 = a0 + offsetA;

    /* Team B */
    uint16_t posB = schedule[1];
    int16_t gridIdxB = (int8_t)fixturePositions[posB];
    uint32_t offsetB = (uint16_t)gridIdxB * 18u;
    uint8_t *team2 = a0 + offsetB;

    /* Home/away swap if flag bit 0 is set. Asm: btst #0,$61(a0) with
     * a0=diyCompetitionStart. On Amiga BE, byte +0x61 is the LSB of
     * `minSubstitutes` (uint16 at parent +0x60). Bit 0 of the LSB == bit
     * 0 of the uint16. Read the typed field directly so the test is
     * bitness- and endian-agnostic — `0x61` is a 32-bit raw offset and
     * lands inside DIYCompetition padding on 64-bit (same trap that broke
     * the fixturePositions read above). */
    uint8_t swapFlag = (uint8_t)(compEx->minSubstitutes & 1);
    if (swapFlag) {  /* extended */
        *team1Out = team2;
        *team2Out = team1;
    } else {
        *team1Out = team1;
        *team2Out = team2;
    }

    /* [bug20-getfx] Always-on first-N trace of grid/schedule lookup. */
    {
        static int s_gfCalls = 0;
        if (s_gfCalls < 30) {
            s_gfCalls++;
            SWOS_DBG("[bug20-getfx] #%d subRound=%d "
                            "matchesInRound=%d sectionProg=%u "
                            "d5(grid stride)=%u "
                            "fxPositionsOff=0x%lx "
                            "schedule[0..1]=%02X %02X "
                            "posA=%u posB=%u gridA=%d gridB=%d "
                            "swap=%u\n",
                            s_gfCalls,
                            (int)compEx->base.subRoundCounter,
                            (int)compEx->base.totalMatchesInRound,
                            (unsigned)roundIdx,
                            (unsigned)d5,
                            (unsigned long)(fixturePositions - a0),
                            (unsigned)schedule[0], (unsigned)schedule[1],   /* (not [2..3]: past
                                                                             * the table at its last pair) */
                            (unsigned)posA, (unsigned)posB,
                            (int)gridIdxA, (int)gridIdxB,
                            (unsigned)swapFlag);
            SWOS_DBG_FLUSH();
        }
    }

#ifdef SWOS_DEBUG_AUTOSKIP
    {
        DIYTeamStats *r1 = (DIYTeamStats *)(*team1Out + DIY_STANDINGS_OFFSET);
        DIYTeamStats *r2 = (DIYTeamStats *)(*team2Out + DIY_STANDINGS_OFFSET);
        int32_t selOff1 = (int32_t)r1->teamSelOffset;
        int32_t selOff2 = (int32_t)r2->teamSelOffset;
        uint16_t t1Id = 0, t2Id = 0;
        uint8_t t1Ctrl = 0xFF, t2Ctrl = 0xFF;
        uint8_t *sel1Ptr = diy_resolve_team(selOff1);
        uint8_t *sel2Ptr = diy_resolve_team(selOff2);
        const int32_t maxPositive = 64 * 684;
        const int32_t maxNegative = -1 * 1024 * 1024;
        int selOk1 = (selOff1 >= maxNegative && selOff1 <= maxPositive);
        int selOk2 = (selOff2 >= maxNegative && selOff2 <= maxPositive);
        if (selOk1) { t1Id = BE_READ_U16(sel1Ptr); t1Ctrl = sel1Ptr[4]; }
        if (selOk2) { t2Id = BE_READ_U16(sel2Ptr); t2Ctrl = sel2Ptr[4]; }
        SWOS_AUTOSKIP_LOG("[bug20-fixture] GetFixturePtrs compId=0x%04X subRound=%d "
                          "matchesInRound=%d sectionProgress=%u posA=%u posB=%u "
                          "gridA=%d gridB=%d swap=%u "
                          "team1Off=0x%lx team2Off=0x%lx "
                          "selOff1=%ld selOff2=%ld selOk1=%d selOk2=%d "
                          "t1Id=0x%04X t1Ctrl=%u t2Id=0x%04X t2Ctrl=%u",
                          (unsigned)*(uint16_t *)&compEx->base.compSlot,
                          (int)compEx->base.subRoundCounter,
                          (int)compEx->base.totalMatchesInRound,
                          (unsigned)roundIdx,
                          (unsigned)posA, (unsigned)posB,
                          (int)gridIdxA, (int)gridIdxB,
                          (unsigned)swapFlag,
                          (unsigned long)(*team1Out - a0),
                          (unsigned long)(*team2Out - a0),
                          (long)selOff1, (long)selOff2,
                          selOk1, selOk2,
                          (unsigned)t1Id, (unsigned)t1Ctrl,
                          (unsigned)t2Id, (unsigned)t2Ctrl);
    }
#endif
}

/* Globals for asm bridge — written by DIY_GetCurrentFixtureTeamPtrs,
 * read by the asm stub to set a1/a2 registers. */
__attribute__((used)) uint8_t *_fixtureTeam1CompPtr;
__attribute__((used)) uint8_t *_fixtureTeam2CompPtr;

__attribute__((used, externally_visible))
void DIY_GetCurrentFixtureTeamPtrs(void)
{
    getCurrentFixtureTeamPtrs(&_fixtureTeam1CompPtr, &_fixtureTeam2CompPtr);
}

/* ================================================================
 * DIY_AdvanceLeagueProgressAfterMatch  (SWOS2.s line 33193)
 *
 * Updates match counters, fixture/round progression, and random
 * phase after a league match.
 *
 * Asm: a1=team1 comp record, a2=team2 comp record.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_AdvanceLeagueProgressAfterMatch(uint8_t *team1, uint8_t *team2)
{
    DIYCompetitionEx *comp = &_diyCompetitionStart;

    uint8_t *a0 = (uint8_t *)(comp);
    DIYTeamStats *row1 = (DIYTeamStats *)(team1 + DIY_STANDINGS_OFFSET);
    DIYTeamStats *row2 = (DIYTeamStats *)(team2 + DIY_STANDINGS_OFFSET);

    /* Increment matches played for both teams */
    row1->gamesPlayed += 1;
    row2->gamesPlayed += 1;
    if (LeagueSplit_Count())    /* (after a world league's split: its days) */
        return;

    /* Reset match counter if phase-change flag set */
    if (comp->leagueCurrentSlot) {
        comp->leagueCurrentSlot = 0;
        comp->leagueSectionState.halfGroupsCounter = 0;
    }

    comp->leagueSectionState.halfGroupsCounter += 1;
    comp->base.subRoundCounter += 1;

    if ((uint16_t)comp->base.subRoundCounter != (uint16_t)comp->base.matchPairsPerRound)
        return;

    /* All fixtures in this round done */
    comp->base.subRoundCounter = 0;
    comp->leagueSectionState.sectionMatchesProgress += 1;
    comp->leagueCurrentSlot = 0;

    if (comp->leagueSectionState.halfGroupsCounter == comp->leagueSectionState.matchesPerHalf) {
        /* Phase boundary reached */
        comp->leagueCurrentSlot = 1;
        comp->leagueMatchProgress += 1;
        uint16_t phaseIdx = comp->leagueMatchProgress;
        comp->base.viewRandomPhase = comp->leagueSectionState.phaseStartMonths[phaseIdx];
        _viewRandomPhase = comp->base.viewRandomPhase;
#ifdef SWOS_DEBUG_AUTOSKIP
        SWOS_AUTOSKIP_LOG("[bug3-league]   PhaseBoundary compId=0x%04X new_leagueMatchProgress=%u "
                          "new_viewRandomPhase=%u(phaseStartMonths[%u]) "
                          "sectionsLeft(minSubs)=%u totalMatchesPerSectionLive=%d",
                          (unsigned)*(uint16_t *)&comp->base.compSlot,
                          (unsigned)comp->leagueMatchProgress,
                          (unsigned)comp->base.viewRandomPhase, (unsigned)phaseIdx,
                          (unsigned)comp->minSubstitutes,
                          (int)comp->matchData.league.totalMatchesPerSectionLive);
#endif
    }

    comp->matchData.league.totalMatchesPerSectionLive -= 1;
    if (comp->matchData.league.totalMatchesPerSectionLive != 0)
        return;

    /* minSubstitutes repurposed as section-progression counter */
    comp->minSubstitutes -= 1;
#ifdef SWOS_DEBUG_AUTOSKIP
    SWOS_AUTOSKIP_LOG("[bug3-league]   SectionEnd compId=0x%04X "
                      "sectionsLeft(minSubs)=%u (decremented from prev+1)",
                      (unsigned)*(uint16_t *)&comp->base.compSlot, (unsigned)comp->minSubstitutes);
#endif
    if (comp->minSubstitutes == 0)
        return;

    /* Reset for next section */
    comp->matchData.league.totalMatchesPerSectionLive = comp->matchData.league.totalMatchesPerSection;
    comp->leagueSectionState.sectionMatchesProgress = 0;
}

/* ================================================================
 * DIY_GetCurrentFixtureTeamClass  (SWOS2.s line 33231)
 *
 * Determines the match class for the current fixture based on
 * team classes. Class 1 defers to the other team; otherwise
 * returns the dominant class or 2 if neither is 1.
 *
 * Asm: no params, returns d0.
 * ================================================================ */
__attribute__((used, externally_visible))
uint16_t DIY_GetCurrentFixtureTeamClass(void)
{
    uint8_t *team1, *team2;
    getCurrentFixtureTeamPtrs(&team1, &team2);

    /* Follow pointer at DIYTeamStats teamSelOffset (Amiga +0x2B4, now DIY_STANDINGS_OFFSET) + selTeamsPtr base */
    uint8_t *sel1 = diy_resolve_team(((DIYTeamStats *)(team1 + DIY_STANDINGS_OFFSET))->teamSelOffset);
    uint8_t *sel2 = diy_resolve_team(((DIYTeamStats *)(team2 + DIY_STANDINGS_OFFSET))->teamSelOffset);

    int16_t class1 = (int8_t)sel1[4];
    int16_t class2 = (int8_t)sel2[4];

    if (class1 == class2)
        return (uint16_t)class1;
    if (class2 == 1)
        return (uint16_t)class1;
    /* exg d0,d1 */
    if (class1 == 1)
        return (uint16_t)class2;
    return 2;
}

/* ================================================================
 * DIY_BuildQualifiedTeamListFromSortedTable  (SWOS2.s lines 33519, 33630)
 *
 * Builds a qualified team list from the sorted league table.
 * Both EC (line 33519) and WC (line 33630) variants have
 * identical logic — they call DIY_SortLeagueTableByStandings,
 * then iterate the sorted index array at offset 0x6E, dividing
 * each entry by 0x12 (18) to get a team slot index, and looking
 * up the team ID from offset 0x12E.
 *
 * Asm: d7 = count, a5 = output buffer
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_BuildQualifiedTeamListFromSortedTable(uint16_t count, uint8_t *out)
{
    DIY_SortLeagueTableByStandings();

    DIYCompetitionEx *comp = &_diyCompetitionStart;
    uint16_t *sortedIndices = comp->matchData.league.teamEntryOffsets;
    uint16_t *teamIds = comp->matchData.league.leagueTeamIds;
    uint16_t *dst = (uint16_t *)out;

    for (int16_t i = (int16_t)(count - 1); i >= 0; i--) {
        /* ext.l d0; divu.w #$12,d0 — sign-extend word, unsigned divide by 18 */
        int16_t val = (int16_t)*sortedIndices++;
        uint16_t slotIdx = (uint16_t)((uint32_t)(int32_t)val / 18);
        *dst++ = teamIds[slotIdx];
    }
}

/* ================================================================
 * DIY_BuildQualifiedTeamListFromDiyFileBuffer  (SWOS2.s line 33654)
 *
 * Builds a qualified team list from the DIY file buffer copy.
 * First calls DIY_SyncCompetitionTeamGridOrBuildBracket, then
 * reads byte indices from offset 0x5A of diyFileBufferCopy,
 * sign-extends each to a word, doubles it, and looks up team IDs
 * from offset 0x9A.
 *
 * Asm: d7 = count, a5 = output buffer
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_BuildQualifiedTeamListFromDiyFileBuffer(uint16_t count, uint8_t *out)
{
    DIY_SyncCompetitionTeamGridOrBuildBracket();

    DIYTournamentState *t = &_diyFileBufferCopy;
    uint8_t *indices = t->teamIndexOrder;  /* 0x5A (relocated) */
    uint16_t *teamIds = t->teamIds;        /* 0x9A */
    uint16_t *dst = (uint16_t *)out;

    for (int16_t i = (int16_t)(count - 1); i >= 0; i--) {
        /* move.b (a0)+,d0; ext.w d0; lsl.w #1,d0; move.w (a1,d0.w),(a5)+ */
        int8_t idx = (int8_t)*indices++;
        int16_t wordIdx = (int16_t)idx;
        *dst++ = teamIds[wordIdx];
    }
}

/* ================================================================
 * DIY_SyncCompetitionTeamGridOrBuildBracket  (SWOS2.s line 33673)
 *
 * Conditionally builds a seeded bracket or copies the team grid.
 * Reads diyFileBufferCopy + offset 0x54 (word) to compute a
 * pointer: a3 = diyFileBufferCopy + val * 0x76.
 * If a3[0x15E] != 0, calls DIY_BuildSeededBracketAndUpdateScores;
 * otherwise calls DIY_CopyTeamGridFromCompToDIY.
 * Both asm functions take a2, a3, a4, a5 as params.
 *
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_SyncCompetitionTeamGridOrBuildBracket(void)
{
    uint8_t *a2 = (uint8_t *)&_diyFileBufferCopy;
    uint16_t offset = (uint16_t)_diyFileBufferCopy.header.roundComplete;
    uint8_t *a3 = a2 + (uint32_t)offset * 0x76;
    DIYTournamentSlot *a3Slot = (DIYTournamentSlot *)(a3 + offsetof(DIYTournamentState, slots));
    uint8_t *a4 = (uint8_t *)&_diyCompetitionStart.base;
    uint8_t *a5 = (uint8_t *)&_diyCompetitionStart.base;

    if (a3Slot->isLeagueFormat != 0) {
        LeaguePhase_GroupsEnd(a2, 0);       /* (a world's league phase: the play-off ties) */
        Conti_GroupsEnd(a2, 0);             /* (another confederation's main round: conti_season.c) */
        DIY_BuildSeededBracketAndUpdateScores(a2, a3, a4, a5);
        LeaguePhase_GroupsEnd(a2, 1);
        Conti_GroupsEnd(a2, 1);
        States_GroupsEnd(a2, 1);            /* (a world's state championship: its merit order, states.c) */
    } else {
        States_KnockoutEnd();               /* (its ties' winners: a later stage's pairs, states.c) */
        DIY_CopyTeamGridFromCompToDIY(a2, a3, a4, a5);
    }
}

/* ================================================================
 * DIY_CopyCompetitionTeamIndexTable  (SWOS2.s line 34155)
 *
 * Copies team index words from diyCompetitionStart offset 0x1AE
 * to the destination. Count is the sum of words at offsets 0x56
 * and 0x5A. If count is 0, does nothing.
 *
 * Asm: a3 = dst, advances a3 in-place via `move.w (a0)+,(a3)+`.
 * The caller (Career_ProcessPrimaryCompetitionForNextSeason) sets
 * a3 = diyQualifiedTeamIndices ONCE before its per-division loop, so
 * each call APPENDS to the cumulative buffer rather than overwriting
 * from base. Without this advancement, the qualification-entry loop
 * later only sees div N-1's promotion list (the last write), and
 * teams from earlier divisions go missing — leading to scratch
 * imbalance in DIY_ValidateLeagueScratchBuffer.
 *
 * Return the new cursor so the caller can chain calls.
 * ================================================================ */
__attribute__((used, externally_visible))
uint8_t *DIY_CopyCompetitionTeamIndexTable(uint8_t *dst)
{

    uint8_t *comp = (uint8_t *)&_diyCompetitionStart;
    uint16_t count = (uint16_t)_diyCompetitionStart.base.competitionFinished + (uint16_t)_diyCompetitionStart.base.numRounds;
    if (count == 0)
        return dst;

    /* +0x1AE is parent offset = offset 0x60 within _bss_2E0AE (which
     * starts at parent +0x14E). Use typed field so 64-bit pointer
     * growth in DIYCompetition base doesn't shift the read. See
     * project_raw_offset_64bit_shift_trap.md. */
    DIYCompetitionEx *_compEx_idx_table = &_diyCompetitionStart;
    uint16_t *src = _compEx_idx_table->qualifiedTeamsByDivision;  /* was _bss_2E0AE + 0x60 */
    uint16_t *d = (uint16_t *)dst;
    for (int16_t i = (int16_t)(count - 1); i >= 0; i--) {
        *d++ = *src++;
    }
    return (uint8_t *)d;
}

/* ================================================================
 * DIY_ApplyPromotionRelegationWeightsToScratch  (SWOS2.s line 34242)
 *
 * Applies promotion/relegation weights to the league scratch buffer.
 * First calls DIY_ApplyHomeAwaySwapFlagsToTeamGridPairs.
 * Then iterates numTeams times: reads team index byte from
 * diyCompetitionStart+0x2CE, looks up weight from weights table,
 * verifies team is loaded, and adds weight to scratch buffer at
 * the team's country index. If the team is careerTeam, sets the
 * promoted/relegated animation flag.
 *
 * Asm: a2 = weights table. The weights table is a 2D array
 * (numTeams rows × variable columns); a2 advances by numTeams
 * bytes each iteration.
 *
 * ================================================================ */
extern uint16_t _playPromotedAnimation;
extern uint16_t _playRelegatedAnimation;

__attribute__((used, externally_visible))
void DIY_ApplyPromotionRelegationWeightsToScratch(const uint8_t *weights)
{
    DIY_ApplyHomeAwaySwapFlagsToTeamGridPairs();

    volatile uint8_t *scratch = _diyLeagueScratchBuffer;

    uint8_t *comp = (uint8_t *)&_diyCompetitionStart;
    uint16_t numTeams = (uint16_t)_diyCompetitionStart.base.numTeams;
    /* +0x2CE = teamGridPairings[64]; use typed field for bitness safety. */
    uint8_t *teamData = ((DIYCompetitionEx *)comp)->teamGridPairings;
    const uint8_t *w = weights;

    for (int16_t i = (int16_t)(numTeams - 1); i >= 0; i--) {
        int8_t rawIdx = (int8_t)*teamData++;
        int16_t idx = (int16_t)rawIdx;
        int8_t weight = (int8_t)w[idx];

        if (weight != 0) {
            /* Look up team ID from cup team IDs (BE-packed per 295c9f3). */
            uint16_t teamId = BE_READ_U16(&_diyCompetitionStart.cupTeamIds[idx]);
            /* VerifyTeamLoaded returns the team pointer */
            TeamFileEx *team = VerifyTeamLoaded(teamId);
            /* Add weight to scratch at country number index */
            uint16_t countryNum = team->team.globalTeamNumber;
            scratch[countryNum] += (uint8_t)weight;
            /* Check if this is the career team */
            if (team == &_careerTeam) {
                if (weight < 0) {
                    _playPromotedAnimation = 1;
                } else {
                    _playRelegatedAnimation = 1;
                }
            }
        }

        /* Advance weights pointer by numTeams */
        w += numTeams;
    }
}

/* ================================================================
 * DIY_UpdatePromotionRelegationScratchCounts  (SWOS2.s line 34325)
 *
 * Updates the league scratch buffer with promotion/relegation
 * counts. Only processes if competition type at offset 0 is 0
 * (league). Reads promoted team count from offset 0x54 and
 * relegated count from offset 0x58.
 *
 * For promoted teams: iterates indices at offset 0x6E forwards,
 * reads competition entry, follows teamSelOffset (DIY_STANDINGS_OFFSET; was 0x2B4) to
 * get team data in selTeamsPtr, reads country number, and
 * decrements scratch count. Sets playPromotedAnimation if
 * career team.
 *
 * For relegated teams: iterates indices backwards from the end
 * of the sorted table, increments scratch count.
 * Sets playRelegatedAnimation if career team.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_UpdatePromotionRelegationScratchCounts(void)
{
    DIYCompetitionEx *compEx = &_diyCompetitionStart;

    uint8_t *comp = (uint8_t *)(compEx);
    /* Only process for league competitions (type == 0) */
    if (compEx->base.competitionType != 0)
        return;

    volatile uint8_t *scratch = _diyLeagueScratchBuffer;

    /* Process promoted teams (from top of table) */
    uint16_t promotedCount = (uint16_t)compEx->base.roundComplete;
    if (promotedCount != 0) {
        uint16_t *indices = compEx->matchData.league.teamEntryOffsets;
        for (int16_t i = (int16_t)(promotedCount - 1); i >= 0; i--) {
            uint16_t entryOff = *indices++;
            uint8_t *entry = comp + entryOff;
            /* Follow DIYTeamStats teamSelOffset (Amiga +0x2B4, now DIY_STANDINGS_OFFSET) and add selTeamsPtr base */
            /* teamSelOffset is int32_t — careerTeam's offset is negative; keep
         * signed so 64-bit pointer arithmetic sign-extends correctly
         * (see SetupCurrentFixtureTeamNames for the bug story). */
        int32_t selOff = ((DIYTeamStats *)(entry + DIY_STANDINGS_OFFSET))->teamSelOffset;
            TeamFileEx *team = (TeamFileEx *)diy_resolve_team(selOff);
            /* "countryNum" name predates the audit — the slot at byte 2
             * is TeamFile.globalTeamNumber, used as a scratch index. */
            uint16_t globalNo = (uint16_t)team->team.globalTeamNumber;
            scratch[globalNo]--;
            /* Check if career team */
            if (team == &_careerTeam) {
                _playPromotedAnimation = 1;
            }
        }
    }

    /* Process relegated teams (from bottom of table) */
    uint16_t relegatedCount = (uint16_t)compEx->base.currentRoundIndex;
    if (relegatedCount == 0)
        return;

    uint16_t numTeams = (uint16_t)compEx->base.numTeams;
    uint16_t *bottomIndices = compEx->matchData.league.teamEntryOffsets + numTeams;
    for (int16_t i = (int16_t)(relegatedCount - 1); i >= 0; i--) {
        uint16_t entryOff = *(--bottomIndices);
        uint8_t *entry = comp + entryOff;
        /* teamSelOffset is int32_t — careerTeam's offset is negative; keep
         * signed so 64-bit pointer arithmetic sign-extends correctly
         * (see SetupCurrentFixtureTeamNames for the bug story). */
        int32_t selOff = ((DIYTeamStats *)(entry + DIY_STANDINGS_OFFSET))->teamSelOffset;
        TeamFileEx *team = (TeamFileEx *)diy_resolve_team(selOff);
        uint16_t globalNo = (uint16_t)team->team.globalTeamNumber;
        scratch[globalNo]++;
        if (team == &_careerTeam) {
            _playRelegatedAnimation = 1;
        }
    }
}

/* ================================================================
 * Career_IsTeamIdNotInListOrReturnSentinel  (SWOS2.s line 98111)
 *
 * Searches diyCompetitionStart.cupTeamIds for teamId up to endPtr. If found, returns
 * the team ID (low 16 bits). If not found, returns teamId | 0x10000
 * (bit 16 set as sentinel). Asm stub uses btst #16 to set Z flag.
 * ================================================================ */
__attribute__((used, externally_visible))
uint32_t Career_IsTeamIdNotInListOrReturnSentinel(uint16_t teamId, uint16_t *endPtr)
{
    uint16_t *ptr = _diyCompetitionStart.cupTeamIds;
    while (ptr != endPtr) {
        /* diyCompetitionStart.cupTeamIds stores BE-packed byte pairs (295c9f3). */
        if (BE_READ_U16(ptr) == teamId)
            return (uint32_t)teamId;  /* found */
        ptr++;
    }
    return (uint32_t)teamId | 0x10000u;  /* not found */
}

/* ================================================================
 * Career_IsTeamIdNotInListOrReturnSentinel2  (SWOS2.s line 98202)
 *
 * Same as above but searches diyTournamentTeamIds instead.
 * ================================================================ */
__attribute__((used, externally_visible))
uint32_t Career_IsTeamIdNotInListOrReturnSentinel2(uint16_t teamId, uint16_t *endPtr)
{
    uint16_t *ptr = _diyFileBufferCopy.teamIds;
    while (ptr != endPtr) {
        /* diyFileBufferCopy.teamIds stores BE-packed byte pairs (295c9f3). */
        if (BE_READ_U16(ptr) == teamId)
            return (uint32_t)teamId;  /* found */
        ptr++;
    }
    return (uint32_t)teamId | 0x10000u;  /* not found */
}


/* ================================================================
 * Chunk 96 — DIY_EditCompetitionSlot, DIY_UpdateCompetitionProgress,
 *            DIY_ReorderTeamsBySelectionFlags, DIY_RebuildCaches,
 *            DIY_UpdateCompetitionProgressOrAdvanceSlot + sub-funcs,
 *            DIY_InitCupFromTeamGridAndValidateTeams,
 *            DIY_ResetAndLoadCurrentCompetitionSlot
 * ================================================================ */

/* Slot structure offsets (0x76 = 118 bytes per slot):
 * +0x15E: slot active flag
 * +0x160: first leg flag
 * +0x162: teams per match
 * +0x164: fixture type
 * +0x16A: groups per round
 * +0x16C: teams per group
 * +0x1D2: home/away swap
 */

/* ================================================================
 * DIY_EditCompetitionSlot (SWOS2.s line 31502)
 *
 * Takes 3 register params (d0, d1, d2) and routes to either
 * ShowDiyLeaguesTournamentMenu or ShowDIYCupMenuWithParams depending
 * on the competition type. Copies results back to diyFileBufferCopy.
 * For career/contest modes, may loop via DIY_AdvanceToNextCompetitionSlot.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_EditCompetitionSlot(uint16_t paramA, uint16_t paramB, uint16_t paramC)
{
    /* Store params into local data (asm used diyEditParamA/B/C) */
    uint16_t editA = paramA;
    uint16_t editB = paramB;
    uint16_t editC = paramC;

    DIYCompetition *bufCopy = &_diyFileBufferCopy.header;

    uint8_t *bufCopyRaw = (uint8_t *)&_diyFileBufferCopy;
    uint8_t *compRaw = (uint8_t *)&_diyCompetitionStart;

#ifdef SWOS_DEBUG_AUTOSKIP
    /* Diagnostic for the WC94TEST.PRE round-trip: dump the head of both
     * competitionFileBuffer (what the .PRE was loaded into / saved from)
     * and diyFileBufferCopy (the active runtime state), at slot 0 + slot 1
     * head + the slot-1 tournament-fields overlay region. If these
     * diverge after SaveDIYTournament has run we know the 1450-word copy
     * is the bug. */
    {
        extern CompetitionSlotBuffer _primaryCompetitionBuf;
        const uint8_t *cfb = (const uint8_t *)&_primaryCompetitionBuf;
        const uint8_t *dfb = (const uint8_t *)&_diyFileBufferCopy;
        SWOS_AUTOSKIP_LOG("EditCompSlot: paramA=%u paramB=%u paramC=%u slotIdx(buf)=%u",
                          (unsigned)paramA, (unsigned)paramB, (unsigned)paramC,
                          (unsigned)bufCopy->roundComplete);
        SWOS_AUTOSKIP_LOG("EditCompSlot: cfb[0x00..0x1F]=%02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x",
                          cfb[0x00], cfb[0x01], cfb[0x02], cfb[0x03], cfb[0x04], cfb[0x05], cfb[0x06], cfb[0x07],
                          cfb[0x08], cfb[0x09], cfb[0x0A], cfb[0x0B], cfb[0x0C], cfb[0x0D], cfb[0x0E], cfb[0x0F],
                          cfb[0x10], cfb[0x11], cfb[0x12], cfb[0x13], cfb[0x14], cfb[0x15], cfb[0x16], cfb[0x17],
                          cfb[0x18], cfb[0x19], cfb[0x1A], cfb[0x1B], cfb[0x1C], cfb[0x1D], cfb[0x1E], cfb[0x1F]);
        SWOS_AUTOSKIP_LOG("EditCompSlot: dfb[0x00..0x1F]=%02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x",
                          dfb[0x00], dfb[0x01], dfb[0x02], dfb[0x03], dfb[0x04], dfb[0x05], dfb[0x06], dfb[0x07],
                          dfb[0x08], dfb[0x09], dfb[0x0A], dfb[0x0B], dfb[0x0C], dfb[0x0D], dfb[0x0E], dfb[0x0F],
                          dfb[0x10], dfb[0x11], dfb[0x12], dfb[0x13], dfb[0x14], dfb[0x15], dfb[0x16], dfb[0x17],
                          dfb[0x18], dfb[0x19], dfb[0x1A], dfb[0x1B], dfb[0x1C], dfb[0x1D], dfb[0x1E], dfb[0x1F]);
        /* Slot 1 head (offset 0x76) and slot-1 tournament fields (offset 0x76+0x15A=0x1D0) */
        SWOS_AUTOSKIP_LOG("EditCompSlot: cfb[0x76..0x95]=%02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x",
                          cfb[0x76], cfb[0x77], cfb[0x78], cfb[0x79], cfb[0x7A], cfb[0x7B], cfb[0x7C], cfb[0x7D],
                          cfb[0x7E], cfb[0x7F], cfb[0x80], cfb[0x81], cfb[0x82], cfb[0x83], cfb[0x84], cfb[0x85],
                          cfb[0x86], cfb[0x87], cfb[0x88], cfb[0x89], cfb[0x8A], cfb[0x8B], cfb[0x8C], cfb[0x8D],
                          cfb[0x8E], cfb[0x8F], cfb[0x90], cfb[0x91], cfb[0x92], cfb[0x93], cfb[0x94], cfb[0x95]);
        SWOS_AUTOSKIP_LOG("EditCompSlot: dfb[0x76..0x95]=%02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x",
                          dfb[0x76], dfb[0x77], dfb[0x78], dfb[0x79], dfb[0x7A], dfb[0x7B], dfb[0x7C], dfb[0x7D],
                          dfb[0x7E], dfb[0x7F], dfb[0x80], dfb[0x81], dfb[0x82], dfb[0x83], dfb[0x84], dfb[0x85],
                          dfb[0x86], dfb[0x87], dfb[0x88], dfb[0x89], dfb[0x8A], dfb[0x8B], dfb[0x8C], dfb[0x8D],
                          dfb[0x8E], dfb[0x8F], dfb[0x90], dfb[0x91], dfb[0x92], dfb[0x93], dfb[0x94], dfb[0x95]);
        SWOS_AUTOSKIP_LOG("EditCompSlot: cfb[0x1D0..0x1EF]=%02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x",
                          cfb[0x1D0], cfb[0x1D1], cfb[0x1D2], cfb[0x1D3], cfb[0x1D4], cfb[0x1D5], cfb[0x1D6], cfb[0x1D7],
                          cfb[0x1D8], cfb[0x1D9], cfb[0x1DA], cfb[0x1DB], cfb[0x1DC], cfb[0x1DD], cfb[0x1DE], cfb[0x1DF],
                          cfb[0x1E0], cfb[0x1E1], cfb[0x1E2], cfb[0x1E3], cfb[0x1E4], cfb[0x1E5], cfb[0x1E6], cfb[0x1E7],
                          cfb[0x1E8], cfb[0x1E9], cfb[0x1EA], cfb[0x1EB], cfb[0x1EC], cfb[0x1ED], cfb[0x1EE], cfb[0x1EF]);
        SWOS_AUTOSKIP_LOG("EditCompSlot: dfb[0x1D0..0x1EF]=%02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x",
                          dfb[0x1D0], dfb[0x1D1], dfb[0x1D2], dfb[0x1D3], dfb[0x1D4], dfb[0x1D5], dfb[0x1D6], dfb[0x1D7],
                          dfb[0x1D8], dfb[0x1D9], dfb[0x1DA], dfb[0x1DB], dfb[0x1DC], dfb[0x1DD], dfb[0x1DE], dfb[0x1DF],
                          dfb[0x1E0], dfb[0x1E1], dfb[0x1E2], dfb[0x1E3], dfb[0x1E4], dfb[0x1E5], dfb[0x1E6], dfb[0x1E7],
                          dfb[0x1E8], dfb[0x1E9], dfb[0x1EA], dfb[0x1EB], dfb[0x1EC], dfb[0x1ED], dfb[0x1EE], dfb[0x1EF]);
    }
#endif

restart_loop:
    ;
    /* a3 = bufCopy + bufCopy[0x54] * 0x76 (current slot base) */
    uint16_t slotIdx = (uint16_t)bufCopy->roundComplete;
    uint8_t *slot = bufCopyRaw + (uint16_t)(slotIdx * 0x76);
    DIYTournamentSlot *s = (DIYTournamentSlot *)(slot + offsetof(DIYTournamentState, slots));

    /* Propagate tournament-identity fields from bufCopy (where
     * InitDIYLeagueFromRecord wrote them) to comp before showing the
     * menu. The downstream menu init (DIYLeagueTournamentOnRestore
     * for the play menu, the design-menu header) reads the title from
     * `comp + 4` (= diyCompetitionStart.base.competitionName), but
     * the PRESET / season entry points hit this function without
     * going through `DIY_LoadCurrentCompetitionSlot` first, so the
     * name lives only in bufCopy and the title bar comes up blank
     * for World Cup PRESET / similar tournament-mode menus.
     *
     * The DIY-tournament play entry point at diy_competition.c:7699
     * does call `DIY_LoadCurrentCompetitionSlot` which copies these
     * fields; doing the same copy here ensures every caller's title
     * is consistent. Bulk-copy `field_2` (offset 2..0x31, 48 bytes)
     * mirrors what LoadSlot does for the name + namePtr + compId +
     * surrounding identity bytes. */
    {
        uint8_t *bufRaw = (uint8_t *)bufCopy;
        for (uint16_t k = 2; k <= 0x31; k++)
            compRaw[k] = bufRaw[k];
    }

    /* Check if slot is cup (isLeagueFormat=0) — cup path takes this branch */
    if (s->isLeagueFormat == 0) {
        /* Cup path (slot not active / cup-type competition) */
        /* a4=comp, a5=comp */
        _diyCompetitionStart.base.hasGroups = 1;  /* DIY_COMPETITION_FIELD_3A+$E(a4) = 1 */

        /* Check if current round is last. Asm: cmp.w TOTALMATCHESINROUND(a2),d0
         * (a2 = diyFileBufferCopy) — i.e. the header's totalMatchesInRound @0x52,
         * exactly like the league branch below. The original port mistranslated
         * this as a raw read at 0x72 (a per-round array field, wrong on BOTH
         * targets: totalMatchesInRound is 0x52 on 32-bit / 0x56 on 64-bit), so at
         * the LAST slot `roundComplete+1 == totalMatchesInRound` never matched,
         * hasGroups stayed 1 instead of 2, DIYCupOnSelect10 then set it 0xFFFF and
         * DIY_AdvanceToNextCompetitionSlot (the sole isActive=2 site) was skipped —
         * so a finished grouped tournament showed CONTINUE instead of REPLAY. */
        uint16_t curRound = (uint16_t)bufCopy->roundComplete;
        if ((uint16_t)(curRound + 1) == (uint16_t)bufCopy->totalMatchesInRound) {
            _diyCompetitionStart.base.hasGroups = 2;
        }

        /* Copy fields from bufCopy to comp */
        _diyCompetitionStart.base.roundIterator = bufCopy->hasGroups;  /* field_3A+$12(a4) = field_3A+$E(a2) */
        _diyCompetitionStart.base.slotStateB = bufCopy->slotStateB;  /* field_3A+6 */
        _diyCompetitionStart.base.slotStateA = bufCopy->slotStateA;  /* field_3A+4 */
        _diyCompetitionStart.base.slotStateC = bufCopy->slotStateC;  /* field_3A+8 */

        /* Call ShowDIYCupMenuWithParams */
        ShowDIYCupMenuWithParams(editA, editB, editC);

        /* Copy results back from comp to bufCopy */
        bufCopy->hasGroups = _diyCompetitionStart.base.roundIterator;  /* field_3A+$E(a2) = field_3A+$12(a4) */
        bufCopy->resultCode = _diyCompetitionStart.base.resultCode;  /* field_3A+0 */
        bufCopy->matchStarted = _diyCompetitionStart.base.matchStarted;  /* field_3A+$A */
        bufCopy->careerTeamInvolved = _diyCompetitionStart.base.careerTeamInvolved;  /* field_3A+$C */
        bufCopy->slotStateB = _diyCompetitionStart.base.slotStateB;  /* field_3A+6 */
        bufCopy->slotStateA = _diyCompetitionStart.base.slotStateA;  /* field_3A+4 */
        bufCopy->slotStateC = _diyCompetitionStart.base.slotStateC;  /* field_3A+8 */

        /* sne — set byte if nonzero: if comp's finishedFlag != 0, set bufCopy's to 0xFF, else 0 */
        if (_diyCompetitionStart.base.competitionFinished != 0) {
            *(uint8_t *)&bufCopy->competitionFinished = 0xFF;
        } else {
            *(uint8_t *)&bufCopy->competitionFinished = 0x00;
        }

        /* Check game type */
        if (_gameType == 4 || _gameType == 3) {
            /* For career/contest: check if round is not yet started */
            if (_diyCompetitionStart.base.roundComplete != 0) {
                DIY_UpdateCompetitionProgress();
            }
            return;
        }

        /* Non-career path: check hasGroups */
        if (_diyCompetitionStart.base.hasGroups < 0)
            return;

        DIY_AdvanceToNextCompetitionSlot();

        if (bufCopy->currentRoundIndex != 0)  /* exit flag */
            return;
        goto restart_loop;
    }

    /* League/tournament path (slot IS active) */
    /* a5=comp */
    _diyCompetitionStart.base.hasGroups = 1;  /* DIY_COMPETITION_FIELD_3A+$E(a5) */

    /* Check if last round */
    uint16_t round = (uint16_t)bufCopy->roundComplete;
    if ((uint16_t)(round + 1) == (uint16_t)bufCopy->totalMatchesInRound) {
        _diyCompetitionStart.base.hasGroups = 2;
    }

    /* Copy fields from bufCopy to comp */
    _diyCompetitionStart.base.slotStateB = bufCopy->slotStateB;  /* field_3A+6 */
    _diyCompetitionStart.base.slotStateA = bufCopy->slotStateA;  /* field_3A+4 */
    _diyCompetitionStart.base.slotStateC = bufCopy->slotStateC;  /* field_3A+8 */

    /* Call ShowDiyLeaguesTournamentMenu */
    ShowDiyLeaguesTournamentMenu(editA, editB, editC);

    /* Copy results back */
    bufCopy->resultCode = _diyCompetitionStart.base.resultCode;
    bufCopy->matchStarted = _diyCompetitionStart.base.matchStarted;
    bufCopy->careerTeamInvolved = _diyCompetitionStart.base.careerTeamInvolved;
    bufCopy->slotStateB = _diyCompetitionStart.base.slotStateB;
    bufCopy->slotStateA = _diyCompetitionStart.base.slotStateA;
    bufCopy->slotStateC = _diyCompetitionStart.base.slotStateC;

    /* seq — set byte if zero: if minSubstitutes (parent +0x60) == 0, set byte to 0xFF */
    if (_diyCompetitionStart.minSubstitutes == 0) {
        *(uint8_t *)&bufCopy->competitionFinished = 0xFF;
    } else {
        *(uint8_t *)&bufCopy->competitionFinished = 0x00;
    }

    /* Check game type */
    if (_gameType == 4 || _gameType == 3) {
        return;
    }

    /* Non-career: check hasGroups */
    if (_diyCompetitionStart.base.hasGroups < 0)
        return;

    DIY_AdvanceToNextCompetitionSlot();

    if (bufCopy->currentRoundIndex != 0)
        return;
    goto restart_loop;
}

/* ================================================================
 * DIY_ReorderTeamsBySelectionFlags (SWOS2.s line 32502)
 *
 * Reorders teams in diyCompetitionStart by selection flags:
 * swaps unselected teams (bit 1 clear in selection flags) to the
 * front of the team grid, maintaining order list consistency.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_ReorderTeamsBySelectionFlags(void)
{
    DIYCompetitionEx *comp = &_diyCompetitionStart;

    uint8_t *teamGrid = comp->teamGridPairings;                    /* a3 */
    uint8_t *selFlags = comp->matchData.cup.cupRoundResults;       /* a2 */
    /* Three parallel uint16 score arrays held at:
     *   scoreTab1     (parent +0xCA): cupRoundResults+0x40 (knockout score region)
     *   aggregateBuf  (parent +0x14E): _bss_2E0AE base (second-leg agg score)
     *   penaltyBuf    (parent +0x1CE): leagueSectionState.phaseStartMonths (penalty score)
     */
    int16_t *scoreTab1    = (int16_t *)&comp->matchData.cup.cupRoundResults[0x40];
    int16_t *aggregateBuf = (int16_t *)comp->cupAggregateScores;
    int16_t *penaltyBuf   = (int16_t *)&comp->leagueSectionState.phaseStartMonths[0];
    int16_t d1 = 0;
    int16_t d2 = 0;

    while (d1 < comp->base.totalMatchesInRound) {
        /* Check bit 1 of selection flags */
        if (selFlags[d1] & 0x02) {
            /* Bit 1 set: this tie is decided. Only d1 moves on (loc_12A31E: addq.w #1,d1);
             * d2 stays on the next place at the front for an undecided one.
             *
             * This used to advance d2 as well, which made every swap below a swap of
             * an entry with itself: nothing was reordered, and the replays -- which
             * are the first `secondLegCounter` ties -- were whichever ties came first.
             * A draw behind a decided tie sent the DECIDED tie to a replay and lost the
             * drawn one (ReportBot 0034: Linfield, 11-0 winners, drawn into a Q/F
             * replay because the tie after theirs was 1-1). */
            d1++;
            continue;
        }

        /* Swap entries at d1 and d2 in all parallel arrays */
        {
            int16_t tmp;
            int16_t *teamGridW = (int16_t *)teamGrid;

            tmp              = teamGridW[d1];
            teamGridW[d1]    = teamGridW[d2];
            teamGridW[d2]    = tmp;

            /* scoreTab1 at word offsets */
            tmp = scoreTab1[d1];
            scoreTab1[d1] = scoreTab1[d2];
            scoreTab1[d2] = tmp;

            /* aggregateBuf at word offsets */
            tmp = aggregateBuf[d1];
            aggregateBuf[d1] = aggregateBuf[d2];
            aggregateBuf[d2] = tmp;

            /* penaltyBuf at word offsets */
            tmp = penaltyBuf[d1];
            penaltyBuf[d1] = penaltyBuf[d2];
            penaltyBuf[d2] = tmp;
        }

        /* Selection flags (byte entries) */
        {
            uint8_t tmp = selFlags[d1];
            selFlags[d1] = selFlags[d2];
            selFlags[d2] = tmp;
        }

        /* Update order list if not has-groups mode */
        if (comp->base.hasGroups == 0) {
            uint8_t *orderList = comp->teamShuffleOrder;  /* a4 */
            /* Find d1 in order list */
            uint8_t *p1 = orderList;
            while (*p1 != (uint8_t)d1)
                p1++;
            /* Find d2 in order list */
            uint8_t *p2 = orderList;
            while (*p2 != (uint8_t)d2)
                p2++;
            /* Swap */
            *p2 = (uint8_t)d1;
            *p1 = (uint8_t)d2;
        }

        d2++;
        d1++;
    }
}

/* ================================================================
 * DIY_UpdateCompetitionProgress (SWOS2.s line 32385)
 *
 * Advances competition progress after a round is complete:
 * - For cup rounds: reorders team grid, advances round counter
 * - For 2-leg cup rounds: swaps home/away and rotates scores
 * - For group stage with second legs: similar reorder
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_UpdateCompetitionProgress(void)
{
    DIYCompetitionEx *comp = &_diyCompetitionStart;


#ifdef SWOS_DEBUG_AUTOSKIP
    SWOS_AUTOSKIP_LOG("[bug4-cup] UpdateCompetitionProgress ENTER compId=0x%04X "
                      "currentRoundIdx=%d/%d competitionFormat=%d roundFormat=%d "
                      "secondLegCounter=%d competitionFinished=%d",
                      (unsigned)*(uint16_t *)&comp->base.compSlot,
                      (int)comp->base.currentRoundIndex, (int)comp->base.numRounds,
                      (int)comp->matchData.cup.competitionFormat,
                      (int)comp->matchData.cup.roundFormat,
                      (int)comp->bracketScratch.secondLegCounter,
                      (int)comp->base.competitionFinished);
#endif

    /* Check finished flag — field_3A+$1C = offset 0x56 */
    if (comp->base.competitionFinished != 0) {
#ifdef SWOS_DEBUG_AUTOSKIP
        SWOS_AUTOSKIP_LOG("[bug4-cup] UpdateCompetitionProgress EXIT early "
                          "(competitionFinished=1) compId=0x%04X",
                          (unsigned)*(uint16_t *)&comp->base.compSlot);
#endif
        return;
    }

    /* Check competition flow:
     * If competitionFormat == 1 → cup knock-out path
     * Else if roundFormat == 2 → 2-leg path
     */
    if (comp->matchData.cup.competitionFormat == 1) {
        /* Fall through to knockout path */
    } else if (comp->matchData.cup.roundFormat == 2) {
        /* 2-leg cup path */
        goto two_leg_path;
    }

    /* Knockout / main path */
    if (comp->bracketScratch.secondLegCounter != 0) {
        /* Second leg path */
        goto second_leg_path;
    }

    {
        /* [bug23-cup] Before advance — log grid + key state. The bug:
         * after the semi-final, winners get scheduled for BOTH the
         * final and the 3rd-place play-off. We need to see what's in
         * the team grid + slot.doubleCount at this point. */
        uint8_t *grid = comp->teamGridPairings;
        uint8_t *flags = comp->matchData.cup.cupRoundResults;
        uint16_t mppr = (uint16_t)comp->base.matchPairsPerRound;
        /* Tournament slot for current round (if any) */
        uint16_t slotIdx = (uint16_t)_diyFileBufferCopy.header.roundComplete;
        DIYTournamentSlot *cur_s = &_diyFileBufferCopy.slots[slotIdx];
        DIYTournamentSlot *nxt_s = cur_s + 1;
        SWOS_DBG("[bug23-cup] BEFORE: round=%d mppr=%u grid[0..7]="
                        "%02X %02X %02X %02X %02X %02X %02X %02X "
                        "flags[0..3]=%02X %02X %02X %02X "
                        "slot.doubleCount=cur=%u next=%u\n",
                (int)comp->base.currentRoundIndex, (unsigned)mppr,
                grid[0], grid[1], grid[2], grid[3],
                grid[4], grid[5], grid[6], grid[7],
                flags[0], flags[1], flags[2], flags[3],
                (unsigned)cur_s->doubleCount, (unsigned)nxt_s->doubleCount);
    }

    /* Reorder team grid by order list */
    DIY_ReorderTeamGridByOrderList();
    /* A world's play-off: the next round its rules' ties, not the draw (world_playoff.c). */
    WorldPlayoff_ArrangeNextRound();
    WorldCups_ArrangeNextRound();   /* a world cup's first season: the real bracket (world_cups.c) */
    CupD_ArrangeNextRound();        /* the Coppa Italia Serie D's slot-2 cup: by its table (world_cupd.c) */

    {
        uint8_t *grid = comp->teamGridPairings;
        SWOS_DBG("[bug23-cup] AFTER reorder: grid[0..7]="
                        "%02X %02X %02X %02X %02X %02X %02X %02X\n",
                grid[0], grid[1], grid[2], grid[3],
                grid[4], grid[5], grid[6], grid[7]);
    }

    /* Check if sub-round counter needs extra increment.
     * ASM: cmpi.w #2,DIY_COMPETITION_FIELD_2+$14A(a0) = offset $14C (round format type). */
    if (comp->matchData.cup.roundFormat != 2 && comp->bracketScratch.groupSectionFlag == 0) {
        int16_t roundIdx = comp->base.currentRoundIndex;
        if (comp->matchData.cup.roundPenalties[roundIdx] != 1) {
            /* Add extra match counter */
            comp->bracketScratch.curMonthIdx += 1;
        }
    }

    /* Advance counters */
    comp->bracketScratch.curMonthIdx += 1;
    comp->base.currentRoundIndex += 1;

    /* Halve round size */
    {
        int16_t half = (int16_t)((uint16_t)comp->base.matchPairsPerRound >> 1);
        comp->base.matchPairsPerRound = half;
        comp->base.totalMatchesInRound = half;
        WorldPlayoff_RoundSize();   /* a world's play-off: only the round's real ties (world_playoff.c) */
        SWOS_DBG("[bug23-cup] HALVED: new mppr=%d new round=%d\n",
                (int)half, (int)comp->base.currentRoundIndex);
    }

    /* Reset fixture index and set round type */
    comp->matchData.cup.currentMatchIndex = 0;
    {
        int16_t rndIdx = comp->base.currentRoundIndex;
        comp->matchData.cup.roundFormat = comp->matchData.cup.roundLegs[rndIdx];
    }

    /* If only 1 team left and round type != 2, clear round type */
    if (comp->base.matchPairsPerRound == 1 && comp->matchData.cup.roundFormat != 2) {
        comp->matchData.cup.roundFormat = 0;
    }

    /* Clear group/second-leg flags */
    comp->bracketScratch.groupSectionFlag = 0;
    comp->bracketScratch.secondLegCounter = 0;
    comp->base.roundComplete = 0;
    comp->matchData.cup.competitionFormat = 0;

    /* Byte-addressable packed array: clear the same 32 bytes without
     * forming an unaligned uint32_t pointer (eight longword stores). */
    memset(comp->matchData.cup.cupRoundResults, 0, 8u * sizeof(uint32_t));

    goto final_check;

two_leg_path:
    /* 2-leg round: advance sub-round and fixture, rotate scores */
    comp->bracketScratch.curMonthIdx += 1;
    comp->matchData.cup.competitionFormat += 1;
    comp->matchData.cup.currentMatchIndex = 0;
    comp->base.roundComplete = 0;

    {
        /* a1: scoreTab1 (parent +0xCA = cupRoundResults+0x40 score region)
         * a2: cup 2nd-leg aggregate-score buffer (was BSS_00_2E0AE / _bss_2E0AE) */
        uint8_t *scores  = (uint8_t *)&comp->matchData.cup.cupRoundResults[0x40];
        uint8_t *scores2 = (uint8_t *)comp->cupAggregateScores;
        uint8_t *grid    = comp->teamGridPairings;
        uint8_t *flags   = comp->matchData.cup.cupRoundResults;
        int16_t count    = comp->base.totalMatchesInRound - 1;

        uint16_t *gridW    = (uint16_t *)grid;
        uint16_t *scoresW  = (uint16_t *)scores;
        uint16_t *scores2W = (uint16_t *)scores2;
        for (int16_t i = 0; i <= count; i++) {
            flags[i] = 0x20;  /* ' ' */
            /* ror.w #8: swap high/low bytes of the team-grid word. */
            uint16_t gridVal = gridW[i];
            gridW[i] = (uint16_t)((gridVal >> 8) | (gridVal << 8));
            /* same for the score word (read source, write swapped to
             * scores2 sibling). */
            uint16_t sVal = scoresW[i];
            scores2W[i] = (uint16_t)((sVal >> 8) | (sVal << 8));
        }
    }
    goto final_check;

second_leg_path:
    /* Group stage second leg */
    DIY_ReorderTeamsBySelectionFlags();

    /* Check counters for extra match increment */
    if (comp->bracketScratch.groupSectionFlag == 0 && comp->matchData.cup.roundFormat != 2) {
        comp->bracketScratch.curMonthIdx += 1;
    }

    /* Set teams per round from second leg count */
    comp->base.totalMatchesInRound = (int16_t)comp->bracketScratch.secondLegCounter;

    /* If round type was 2, clear it */
    if (comp->matchData.cup.roundFormat == 2) {
        comp->matchData.cup.roundFormat = 0;
    }

    comp->matchData.cup.competitionFormat = 0;
    comp->bracketScratch.groupSectionFlag += 1;
    comp->matchData.cup.currentMatchIndex = 0;
    comp->base.roundComplete = 0;

    {
        uint8_t *grid = comp->teamGridPairings;
        int16_t count = comp->base.totalMatchesInRound;
        uint8_t d1val = 0;

        if (comp->bracketScratch.groupSectionFlag != 0) {
            d1val |= 0x40;  /* bset #6 */
        }

        uint8_t  *flags = comp->matchData.cup.cupRoundResults;
        uint16_t *gridW = (uint16_t *)grid;
        for (int16_t i = 0; i < count; i++) {
            flags[i] = d1val;
            /* ror.w #8 on grid */
            uint16_t gridVal = gridW[i];
            gridW[i] = (uint16_t)((gridVal >> 8) | (gridVal << 8));
        }
    }

final_check:
    /* Check if career mode and not standalone — jump to career update */
    if (_careerLoadedFlag != 0)
        return;
    if (_gameType == 4 || _gameType == 3) {
        /* These game types need additional processing via
         * DIY_UpdateCompetitionProgressOrAdvanceSlot loc_12D36A path.
         * This is handled by the caller chain in career mode. */
        DIY_RecordCupBracketProgress();
        return;
    }
    /* For non-career modes, return */
}

/* Forward declare internal helper */
static void diy_ResetCompetitionStatsAndProgress(void);

/* ================================================================
 * DIY_RecordCupBracketProgress (SWOS2.s loc_12D36A within
 *   DIY_UpdateCompetitionProgressOrAdvanceSlot)
 *
 * Processes cup bracket results: finds team selection key cache entry,
 * iterates through fixture pairs, records results for non-human teams.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_RecordCupBracketProgress(void)
{
#ifdef SWOS_SDL_BUILD
    /* RG-014 / WIN v250 0x6666: Copa Bolivia's original OG type1 KO
     * resident is NOT one of the five local CAREER cup cache slots.
     * After the native bracket advances, the legacy keycache writer
     * would search a non-existent (compSlot,roundIdx), then panic.
     * The OG resident bracket and per-fixture CAR receipts are ALREADY
     * managed by the original cup callback plus BoliviaModalAfter and
     * BoliviaModalRoundChanged; never rewrite them via a fake TSKC.
     * During save/world delegate the modal is suspended: the ORIGINAL
     * CAREER keycache path remains available and completely unchanged. */
    {
        extern int Expanded_OGWorld_BoliviaModalActive(void);
        if(ExpandedCupKeyCache_SkipNativeModal((unsigned)_gameType,
                Expanded_OGWorld_BoliviaModalActive())) {
            SWOS_DBG("[rg014-cup-cache] SKIP_NATIVE_RESIDENT local-tskc=UNOWNED\n");
            return;
        }
    }
#endif
    int16_t d7 = 0;

    /* Stage-3 band-aid removal (TEAMOFFSETTABLE_OVERLAY_UNTANGLE.md §4). The
     * 8c660f4 rebuild of bracketScratch.teamOffsetTable that ran here is REMOVED.
     * It guarded the selTeams-index staleness — "the careerFileBuffer overlay
     * reorders selTeams between a cup slot store and load, so slots 62/63 resolve
     * to selTeams[0], dragging the player into TWO grid pairs → the 22-byte
     * keycache entry overflows → walker desync → panic 0x6666 (or the milder
     * VIEW-RESULT-locked mis-placement)." But that careerFileBuffer overlay was
     * RETIRED in Part B, so the selTeams reorder — and thus the staleness — no
     * longer happens; the §4 removability probe confirmed the rebuild was a
     * no-op 6/6 across euro-cup seasons. Production therefore no longer rebuilds.
     *
     * Debug builds keep a NON-WRITING regression check (the "re-instrument the
     * 62/63 check" of §4.1): run the rebuild, see whether it WOULD have changed
     * teamOffsetTable, then RESTORE the rebuild's only two mutations
     * (teamOffsetTable + roundIterator — see DIY_BuildTeamSelectionPointerCache)
     * so the live state is byte-identical to a production build. A logged change
     * means the staleness is back and Stage 4 (stable-id) is genuinely needed. */
#ifdef SWOS_DEBUG_AUTOSKIP
    {
        int16_t savedRoundIter = _diyCompetitionStart.base.roundIterator;
        int32_t tot_before[64];
        for (int i = 0; i < 64; i++)
            tot_before[i] = _diyCompetitionStart.bracketScratch.teamOffsetTable[i];
        DIY_BuildTeamSelectionPointerCache();
        int mism = 0, first = -1;
        long new_first = 0;
        for (int i = 0; i < 64; i++)
            if (_diyCompetitionStart.bracketScratch.teamOffsetTable[i] != tot_before[i]) {
                if (first < 0) {
                    first = i;
                    new_first = (long)_diyCompetitionStart.bracketScratch.teamOffsetTable[i];
                }
                mism++;
            }
        /* Discard the rebuild: restore both mutations so debug == production. */
        for (int i = 0; i < 64; i++)
            _diyCompetitionStart.bracketScratch.teamOffsetTable[i] = tot_before[i];
        _diyCompetitionStart.base.roundIterator = savedRoundIter;
        if (mism)
            SWOS_AUTOSKIP_LOG("[tot-rebuild] band-aid REMOVED but rebuild WOULD HAVE CHANGED %d/64 "
                              "(first idx %d: %ld -> %ld) -> STALENESS BACK, Stage 4 needed",
                              mism, first, (long)tot_before[first], new_first);
        else
            SWOS_AUTOSKIP_LOG("[tot-rebuild] band-aid REMOVED, no-rebuild state stays correct");
    }
#endif

outer_loop:
    ;
    DIYCompetitionEx *comp = &_diyCompetitionStart;

    uint8_t *a2 = (uint8_t *)(comp);

    /* Check promotion count (0x56) — if nonzero, done */
    if (comp->base.competitionFinished != 0)
        return;
    /* Check sub-round counter (0x14A) */
    if (comp->matchData.cup.competitionFormat == 1)
        return;

    /* Get round index and competition ID */
    int16_t roundIdx = comp->base.currentRoundIndex;
    if (comp->base.hasGroups != 0) {
        /* Use diyFileBufferCopy round index */
        roundIdx = _diyFileBufferCopy.header.roundComplete;
    }
    /* Read low byte of (compSlot, slotId) word at +0x2C — same fix pattern
     * as DIY_RecordLeagueFixtureResultAndAdvanceProgress: comp->base.slotId
     * on SDL LE is always 0 because the slot index got written into the
     * compSlot byte instead. *(uint16_t *) gives the same value on both
     * hosts. Without this, cup-bracket progress for CL/UEFA/CWC reads
     * the wrong cache entry on SDL. */
    uint8_t compSlot = (uint8_t)*(uint16_t *)&comp->base.compSlot;

    /* Search teamSelectionKeyCache for matching entry */
    uint8_t *cacheEntry = _teamSelectionKeyCache;
    int16_t cacheCount = _teamSelectionKeyCacheCount - 1;

    while (cacheCount >= 0) {
        if (((TeamSelectionKeyCacheEntry *)cacheEntry)->compSlot == compSlot) {
            if (((TeamSelectionKeyCacheEntry *)cacheEntry)->roundIdx == (uint8_t)roundIdx)
                goto found_entry;
        }
        /* Advance by stride at offset 2 */
        cacheEntry += ((TeamSelectionKeyCacheEntry *)cacheEntry)->entryStride;
        cacheCount--;
    }
    /* Not found — panic */
    _panicReasonCode = 0x6666;
    PanicHaltLoop();
    return;  /* unreachable */

found_entry:
    ;
    /* Check d7 state for second pass */
    if (d7 != 0) {
        if (((TeamSelectionKeyCacheEntry *)cacheEntry)->legFlag != 2)
            goto try_next;
        goto process_fixtures;
    }

    /* First pass checks */
    if (((TeamSelectionKeyCacheEntry *)cacheEntry)->legFlag == 1)
        goto process_fixtures;

    if (comp->bracketScratch.groupSectionFlag == 0) {
        if (((TeamSelectionKeyCacheEntry *)cacheEntry)->legFlag == 3)
            goto try_next;
    } else {
        if (((TeamSelectionKeyCacheEntry *)cacheEntry)->legFlag != 3)
            goto try_next;
        ((TeamSelectionKeyCacheEntry *)cacheEntry)->phaseFlag = 0;
    }

process_fixtures:
    ;
    uint8_t *a5 = cacheEntry;  /* result write pointer */
    ((TeamSelectionKeyCacheEntry *)cacheEntry)->totalElements = 0;
    ((TeamSelectionKeyCacheEntry *)cacheEntry)->remainingElements = 0;

    uint8_t *teamGrid = comp->teamGridPairings;  /* a1 points here */
    int16_t numTeams = comp->base.totalMatchesInRound;

    for (int16_t i = 0; i < numTeams; i++) {
        /* Read two team indices from grid */
        int8_t idx1 = (int8_t)*teamGrid++;
        uint8_t *team1 = diy_resolve_team(comp->bracketScratch.teamOffsetTable[(int16_t)idx1]);
        uint16_t teamId1 = *(uint16_t *)team1;

        int8_t idx2 = (int8_t)*teamGrid++;
        uint8_t *team2 = diy_resolve_team(comp->bracketScratch.teamOffsetTable[(int16_t)idx2]);
        uint16_t teamId2 = *(uint16_t *)team2;

        /* If d7 > 0 (second pass), swap teams */
        if (((TeamSelectionKeyCacheEntry *)cacheEntry)->legFlag == 2) {
            uint16_t tmp16 = teamId1;
            teamId1 = teamId2;
            teamId2 = tmp16;
            uint8_t *tmpP = team1;
            team1 = team2;
            team2 = tmpP;
        }

        /* Check if team1 is human-controlled (category == 1) */
        if (0x0Au + (((TeamSelectionKeyCacheEntry *)cacheEntry)->totalElements + 1u) * 0x0Cu >
            ((TeamSelectionKeyCacheEntry *)cacheEntry)->entryStride)
            goto next_fixture;   /* the entry is full */
        if (team1[4] == 1) {
            /* team2 must also be human for pair to be skipped */
            if (team2[4] == 1)
                goto next_fixture;

            /* Check competition name for FRIENDLY or playEachTeam */
            if (comp->matchData.cup.roundFormat == 0) {
                a5[0x0A] = 0;
            } else {
                if (comp->base.namePtr == _aFriendly ||
                    comp->base.playEachTeam == 1) {
                    /* FRIENDLY or playEachTeam == 1 */
                    a5[0x0A] = 2;
                } else {
                    a5[0x0A] = 0;
                }
            }
        } else {
            /* Non-human team1 */
            if (comp->matchData.cup.roundFormat == 0) {
                a5[0x0A] = 0;
            } else {
                if (comp->base.namePtr == _aFriendly ||
                    comp->base.playEachTeam == 1) {
                    a5[0x0A] = 1;
                } else {
                    a5[0x0A] = 0;
                }
            }
        }

        ((TeamSelectionKeyCacheEntry *)cacheEntry)->totalElements++;
        ((TeamSelectionKeyCacheEntry *)cacheEntry)->remainingElements++;
        a5[0x0B] = 0;
        *(uint16_t *)(a5 + 0x0C) = teamId1;  /* asm: move.w (a3),$C(a5) = first team */
        *(uint16_t *)(a5 + 0x0E) = teamId2;  /* asm: move.w (a0),$E(a5) = second team */
        a5 += 0x0C;

next_fixture:
        ;
    }

    /* Check if any fixtures recorded */
    if (((TeamSelectionKeyCacheEntry *)cacheEntry)->totalElements == 0) {
        if (comp->base.roundIterator != 0) {
            ((TeamSelectionKeyCacheEntry *)cacheEntry)->remainingElements = 0xFF;
        }
    }

    d7 = 1;
    if (((TeamSelectionKeyCacheEntry *)cacheEntry)->legFlag == 1)
        goto outer_loop;

    return;

try_next:
    cacheEntry += ((TeamSelectionKeyCacheEntry *)cacheEntry)->entryStride;
    cacheCount--;
    if (cacheCount >= 0) {
        if (((TeamSelectionKeyCacheEntry *)cacheEntry)->compSlot == compSlot) {
            if (((TeamSelectionKeyCacheEntry *)cacheEntry)->roundIdx == (uint8_t)roundIdx)
                goto found_entry;
        }
        goto try_next;
    }
    _panicReasonCode = 0x6666;
    PanicHaltLoop();
}

/* ================================================================
 * DIY_PostLoadCompetitionDispatch (SWOS2.s loc_12D4B0)
 *
 * Career-mode post-load processing for hybrid competition slots.
 * Checks diyFileBufferCopy exitFlag, computes current slot from
 * currentRound, then dispatches to cup bracket or league+reset path.
 * ================================================================ */
void DIY_PostLoadCompetitionDispatch(void)
{
    DIYCompetition *fbCopy = &_diyFileBufferCopy.header;
    if (fbCopy->currentRoundIndex != 0)
        return;

    uint16_t currentRound = fbCopy->roundComplete;
    DIYTournamentSlot *slot = &_diyFileBufferCopy.slots[currentRound];

    if (slot->isLeagueFormat == 0) {
        /* Cup path */
        DIY_RecordCupBracketProgress();
    } else {
        /* League path then reset stats */
        DIY_RecordLeagueFixtureResultAndAdvanceProgress();
        diy_ResetCompetitionStatsAndProgress();
    }
}

/* ================================================================
 * DIY_UpdateCompetitionProgressOrAdvanceSlot (SWOS2.s line 35425)
 *
 * Dispatches by competition type:
 *   0 = league → DIY_RecordLeagueFixtureResultAndAdvanceProgress
 *   1 = cup → loc_12D36A (cup bracket progress)
 *   else → hybrid (type=2 mixed)
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_UpdateCompetitionProgressOrAdvanceSlot(uint8_t *blk)
{
    int16_t type = *(int16_t *)blk;
#ifdef SWOS_DEBUG_AUTOSKIP
    {
        DIYCompetitionEx *bex = &_diyCompetitionStart;
        SWOS_AUTOSKIP_LOG("[bug20-update] UpdateCompetitionProgressOrAdvanceSlot ENTER "
                          "blk=%p type=%d compId=0x%04X minSubstitutes=%u "
                          "leagueMatchProgress=%u leagueCurrentSlot=%u "
                          "totalMatchesPerSectionLive=%d hasGroups=%d",
                          (void *)blk, (int)type,
                          (unsigned)*(uint16_t *)&bex->base.compSlot,
                          (unsigned)bex->minSubstitutes,
                          (unsigned)bex->leagueMatchProgress,
                          (unsigned)bex->leagueCurrentSlot,
                          (int)bex->matchData.league.totalMatchesPerSectionLive,
                          (int)bex->base.hasGroups);
    }
#endif

    if (type == 0) {
        DIY_RecordLeagueFixtureResultAndAdvanceProgress();
    } else if (type == 1) {
        DIY_RecordCupBracketProgress();
    } else {
        /* type == 2: hybrid */
        DIYCompetition *fbCopyS = &_diyFileBufferCopy.header;
        uint8_t *fbCopy = (uint8_t *)&_diyFileBufferCopy;
        if (fbCopyS->currentRoundIndex != 0)
            return;
        uint16_t pitchType2 = (uint16_t)fbCopyS->roundComplete;
        uint8_t *slot = fbCopy + (uint16_t)(pitchType2 * 0x76);
        DIYTournamentSlot *s = (DIYTournamentSlot *)(slot + offsetof(DIYTournamentState, slots));
        if (s->isLeagueFormat == 0) {
            /* Cup path */
            DIY_RecordCupBracketProgress();
        } else {
            /* League path then reset */
            DIY_RecordLeagueFixtureResultAndAdvanceProgress();
            diy_ResetCompetitionStatsAndProgress();
        }
    }
}

/* ================================================================
 * DIY_RecordLeagueFixtureResultAndAdvanceProgress (SWOS2.s line 35434)
 *
 * Processes recorded league fixture results via team selection key cache.
 * Advances league progress after each match.
 * ================================================================ */
static void recordLeagueFixtures(void);

__attribute__((used, externally_visible))
void DIY_RecordLeagueFixtureResultAndAdvanceProgress(void)
{
    LeagueSplit_Walking(1);     /* (a split is not played in the calendar's walk) */
    recordLeagueFixtures();
    LeagueSplit_Walking(0);
}

static void recordLeagueFixtures(void)
{
    DIYCompetitionEx *a6Ex = &_diyCompetitionStart;

    uint8_t *a6 = (uint8_t *)(a6Ex);

    /* [bug20-record] Always-on writer entry trace during bring-up.
     * First-N limited so it doesn't flood. Pair with [bug20-fixture]
     * (getCurrentFixtureTeamPtrs) to see fixture lookup chain. */
    {
        static int s_recCalls = 0;
        if (s_recCalls < 20) {
            s_recCalls++;
            SWOS_DBG("[bug20-record] #%d ENTER compId=0x%04X "
                            "minSubs=%u playEachTeam=%u "
                            "matchPairsPerRound=%d totalMatchesInRound=%d "
                            "sectionMatchesProgress=%u halfGroupsCounter=%u "
                            "matchesPerHalf=%u leagueCurrentSlot=%u "
                            "leagueMatchProgress=%u "
                            "totalMatchesPerSectionLive=%d "
                            "subRoundCounter=%d numTeams=%d "
                            "leagueTotalMatches=%u\n",
                            s_recCalls,
                            (unsigned)*(uint16_t *)&a6Ex->base.compSlot,
                            (unsigned)a6Ex->minSubstitutes,
                            (unsigned)a6Ex->base.playEachTeam,
                            (int)a6Ex->base.matchPairsPerRound,
                            (int)a6Ex->base.totalMatchesInRound,
                            (unsigned)a6Ex->leagueSectionState.sectionMatchesProgress,
                            (unsigned)a6Ex->leagueSectionState.halfGroupsCounter,
                            (unsigned)a6Ex->leagueSectionState.matchesPerHalf,
                            (unsigned)a6Ex->leagueCurrentSlot,
                            (unsigned)a6Ex->leagueMatchProgress,
                            (int)a6Ex->matchData.league.totalMatchesPerSectionLive,
                            (int)a6Ex->base.subRoundCounter,
                            (int)a6Ex->base.numTeams,
                            (unsigned)a6Ex->leagueTotalMatches);
            SWOS_DBG_FLUSH();
        }
    }

    /* Check if there are results to process (minSubstitutes repurposed as section counter) */
    if (a6Ex->minSubstitutes == 0)
        return;

    /* Find matching cache entry */
    uint8_t *cache = _teamSelectionKeyCache;
    int16_t cacheCount = _teamSelectionKeyCacheCount - 1;
    int16_t curRound = _diyFileBufferCopy.header.roundComplete;
    /* Asm: move.w $2C(a6),d0 / cmp.b (a4),d0 — read the (compSlot, slotId)
     * word at +0x2C, then compare its low byte to the cache header's
     * teamSlot byte. On Amiga BE the word's low byte is the slotId
     * field at +0x2D (which the cache builder also reads as
     * *(uint16_t *)&compSlot via the same low-byte-of-word path). On SDL
     * LE the word's low byte is the compId field at +0x2C — different
     * memory location, but the same VALUE because *(uint16_t *) on LE
     * gives the same number that was written. The previous version
     * read `a6Ex->base.slotId` directly which on SDL LE is always zero (slot
     * value got written into compSlot byte instead), so cache lookups
     * for any slot > 0 silently matched slot 0's cache entries —
     * causing Juventus's CL fixtures to overwrite Serie A's. */
    uint8_t compSlot = (uint8_t)*(uint16_t *)&a6Ex->base.compSlot;

    while (cacheCount >= 0) {
        TeamSelectionKeyCacheEntry *e = (TeamSelectionKeyCacheEntry *)cache;
        if (e->compSlot == compSlot) {
            if (a6Ex->base.hasGroups == 0 || e->roundIdx == (uint8_t)curRound)
                goto found;
        }
        cache += e->entryStride;
        cacheCount--;
    }
    _panicReasonCode = 0x7777;
    PanicHaltLoop();
    return;

found:
    ;
    uint8_t *resultPtr = cache;  /* a3 */

process_next:
    /* Get current fixture team pointers */
    DIY_GetCurrentFixtureTeamPtrs();
    extern uint8_t *_fixtureTeam1CompPtr;
    extern uint8_t *_fixtureTeam2CompPtr;
    uint8_t *team1Comp = _fixtureTeam1CompPtr;
    uint8_t *team2Comp = _fixtureTeam2CompPtr;

    /* Advance league progress */
    DIY_AdvanceLeagueProgressAfterMatch(team1Comp, team2Comp);

    /* Get selected team pointers from DIYTeamStats teamSelOffset (Amiga +0x2B4, now DIY_STANDINGS_OFFSET) */
    uint8_t *sel1 = diy_resolve_team(((DIYTeamStats *)(team1Comp + DIY_STANDINGS_OFFSET))->teamSelOffset);
    uint8_t *sel2 = diy_resolve_team(((DIYTeamStats *)(team2Comp + DIY_STANDINGS_OFFSET))->teamSelOffset);

    /* [bug20-fixture] Always-on per-iteration trace. First-N limited. */
    {
        static int s_fxCalls = 0;
        if (s_fxCalls < 30) {
            s_fxCalls++;
            uint8_t *a0 = (uint8_t *)(a6Ex);
            SWOS_DBG("[bug20-fixture] #%d compId=0x%04X "
                            "subRound=%d sectionProgress=%u "
                            "totalMatchesInRound=%d matchPairsPerRound=%d "
                            "team1Off=0x%lx team2Off=0x%lx "
                            "t1=0x%04X ctrl1=%u t2=0x%04X ctrl2=%u "
                            "resultPtrOff=0x%lx\n",
                            s_fxCalls,
                            (unsigned)*(uint16_t *)&a6Ex->base.compSlot,
                            (int)a6Ex->base.subRoundCounter,
                            (unsigned)a6Ex->leagueSectionState.sectionMatchesProgress,
                            (int)a6Ex->base.totalMatchesInRound,
                            (int)a6Ex->base.matchPairsPerRound,
                            (unsigned long)(team1Comp - a0),
                            (unsigned long)(team2Comp - a0),
                            (unsigned)BE_READ_U16(sel1), (unsigned)sel1[4],
                            (unsigned)BE_READ_U16(sel2), (unsigned)sel2[4],
                            (unsigned long)(resultPtr - cache));
            SWOS_DBG_FLUSH();
        }
    }

    /* Check if team1 is human-controlled (category == 1) and write
     * the home/away marker to fixture[+0x0A].
     *
     * Asm (SWOS2.s line 59780-59800) logic:
     *   - FRIENDLY                   → always set marker (1 or 2)
     *   - else playEachTeam == 1     → clear marker (single-leg league:
     *                                  no H/A indicator)
     *   - else                       → set marker
     *
     * The previous SDL translation had the playEachTeam check inverted
     * (`== 1` instead of `!= 1`), which CLEARED the marker for normal
     * league competitions where playEachTeam is 2 (home + away). That's
     * why the career main screen showed (H)/(A) only on Coppa /
     * European Cup rows and never on Serie A — tester report. */
    /* A career entry holds one match. A second one (BRA Serie D: 96 clubs in
     * an OG table of 64) would overwrite the next entry and halt (0x8889). */
    if (0x0Au + (((TeamSelectionKeyCacheEntry *)cache)->totalElements + 1u) * 0x0Cu >
        ((TeamSelectionKeyCacheEntry *)cache)->entryStride)
        goto check_continue;
    if (sel1[4] == 1) {
        if (sel2[4] == 1) {
            /* Both human — skip recording */
#ifdef SWOS_DEBUG_AUTOSKIP
            SWOS_AUTOSKIP_LOG("[bug20-fixture]   SKIP both-human compId=0x%04X "
                              "t1=0x%04X t2=0x%04X",
                              (unsigned)*(uint16_t *)&a6Ex->base.compSlot,
                              (unsigned)BE_READ_U16(sel1),
                              (unsigned)BE_READ_U16(sel2));
#endif
            goto check_continue;
        }
        if (a6Ex->base.namePtr == _aFriendly || a6Ex->base.playEachTeam != 1) {
            resultPtr[0x0A] = 2;
        } else {
            resultPtr[0x0A] = 0;
        }
    } else {
        if (a6Ex->base.namePtr == _aFriendly || a6Ex->base.playEachTeam != 1) {
            resultPtr[0x0A] = 1;
        } else {
            resultPtr[0x0A] = 0;
        }
    }

    ((TeamSelectionKeyCacheEntry *)cache)->totalElements++;
    ((TeamSelectionKeyCacheEntry *)cache)->remainingElements++;
    resultPtr[0x0B] = 0;
    /* Asm: `move.w (a1),$C(a3)` / `move.w (a2),$E(a3)` — reads each
     * team's leading `{country, ordinal}` bytes as a single BE uint16
     * and stores it back to the cache. CareerGameListCommon later
     * reads these slots with BE_READ_U16. Preserve the BE byte order
     * across the host so the read decodes to the same `(country<<8)|ord`
     * the original Amiga produced. */
    BE_WRITE_U16(resultPtr + 0x0C, BE_READ_U16(sel1));
    BE_WRITE_U16(resultPtr + 0x0E, BE_READ_U16(sel2));
#ifdef SWOS_DEBUG_AUTOSKIP
    SWOS_AUTOSKIP_LOG("[bug20-fixture]   WROTE compId=0x%04X resultOff=0x%lx "
                      "t1=0x%04X t2=0x%04X marker=%u",
                      (unsigned)*(uint16_t *)&a6Ex->base.compSlot,
                      (unsigned long)(resultPtr - cache),
                      (unsigned)BE_READ_U16(sel1),
                      (unsigned)BE_READ_U16(sel2),
                      (unsigned)resultPtr[0x0A]);
#endif
    resultPtr += 0x0C;

check_continue:
    /* Check if league has more fixtures in this round */
    if (a6Ex->leagueCurrentSlot == 0)
        goto process_next;
    if (a6Ex->minSubstitutes != 0) {
        /* Asm (SWOS2.s loc_12D2AA): `adda.w 2(a4),a4; dbf d7,loc_12D29A`
         * — walks subsequent cache entries one-by-one until a matching
         * entry is found, panicking 0x7777 only if all entries are
         * exhausted with no match. Our previous SDL translation only
         * advanced ONE entry and exited silently on miss, which broke
         * multi-round processing for hasGroups (Champions Cup group
         * stage): after round 0's cache entries were exhausted, the
         * walker stopped at round 1's first entry (roundIdx != curRound)
         * and exited, leaving rounds 2+ unprocessed. Tester report:
         * only the first CL group match showed on the career main
         * screen — schedule "jumps from the match before to the match
         * after" because rounds 2-6 had team IDs zero. Loop until match
         * found or cache exhausted, matching the asm. */
        for (;;) {
            cache += ((TeamSelectionKeyCacheEntry *)cache)->entryStride;
            cacheCount--;
            if (cacheCount < 0)
                return;  /* Asm panics here; in our path the wider career
                          * flow continues, so exit silently. */
            if (((TeamSelectionKeyCacheEntry *)cache)->compSlot != compSlot)
                continue;
            if (a6Ex->base.hasGroups != 0 && ((TeamSelectionKeyCacheEntry *)cache)->roundIdx != (uint8_t)curRound)
                continue;
            resultPtr = cache;
            goto process_next;
        }
    }
}

/* ================================================================
 * diy_ResetCompetitionStatsAndProgress (static, from SWOS2.s loc_12AB5C)
 *
 * Resets all team statistics in diyCompetitionStart for a new round.
 * ================================================================ */
static void diy_ResetCompetitionStatsAndProgress(void)
{
    DIYCompetitionEx *comp = &_diyCompetitionStart;

    uint8_t *a2 = (uint8_t *)(comp);
    comp->base.viewRandomPhase = (uint8_t)comp->base.startMonth;
    comp->matchesPlayedCount = 0;
    comp->base.subRoundCounter = 0;
    comp->leagueSectionState.sectionMatchesProgress = 0;
    comp->leagueSectionState.halfGroupsCounter = 0;
    comp->leagueMatchProgress = 0;
    comp->leagueCurrentSlot = 0;
    comp->matchData.league.totalMatchesPerSectionLive = comp->matchData.league.totalMatchesPerSection;
    comp->minSubstitutes = (uint16_t)comp->base.playEachTeam;

    /* Reset per-team stats: 64 entries (DIYTeamStats rows in the relocated leagueStandings field, DIY_STANDINGS_OFFSET) */
    {
        DIYTeamStats *row = (DIYTeamStats *)(a2 + DIY_STANDINGS_OFFSET);
        for (int16_t i = 0; i <= 0x3F; i++) {
            row->gamesPlayed  = 0;
            row->wins         = 0;
            row->draws        = 0;
            row->losses       = 0;
            row->goalsFor     = 0;
            row->goalsAgainst = 0;
            row->points       = 0;
            row++;
        }
    }
}

/* ================================================================
 * DIY_RebuildCompetitionAndTeamSelectionCaches (SWOS2.s line 35046)
 *
 * Rebuilds competition team selection caches from diyCompetitionContextBuf.
 * For each competition entry, either copies from competitionFileBuffer
 * or auto-advances international fixtures. Then rebuilds key cache.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_RebuildCompetitionAndTeamSelectionCaches(void)
{
    if (_diyCompetitionPtr == 0)
        return;

    /* competitionTeamIdScratchList4 is a separate small scratch buffer (asm data label). */
    extern uint16_t _competitionTeamIdScratchList4[];
    uint16_t *a5 = _competitionTeamIdScratchList4;


    uint8_t *ctx = (uint8_t *)&_diyCompetitionContextBuf.tourn.header;
    int16_t count = _diyCompetitionContextBuf.tourn.header.numTeams - 1;

    /* diyCompetitionTablePtr points at the promotion-link record array at
     * the head of a `Leagues` struct (e.g. &englishLeagues1):
     * each record is {CompetitionLeague *league; int8_t linkParams[8]}.
     * The asm (DIY_RebuildCompetitionAndTeamSelectionCaches +
     * Career_CopyCompetitionTeamByIndex) consumes THREE longs per record:
     *   league           — POINTER width (movea.l (a6)+,a0): 4 B on Amiga,
     *                       8 B on 64-bit. The old walk read it as a uint32,
     *                       truncating the pointer on 64-bit -> the
     *                       equality test missed -> the wrong (auto-advance)
     *                       branch ran with a garbage compPtr (low half) and
     *                       garbage divIndex (high half) -> SIGSEGV.
     *   linkParams[0..3] BE -> divIndex (word-compared to currentDivisionIndex)
     *   linkParams[4..7] BE -> teamLookupIdx: the index into
     *                       qualifiedTeamsByDivision (the {0,3,1,2}
     *                       diyShuffleOrder4Teams, NOT divIndex — the old
     *                       code reused divIndex here, reading the same slot
     *                       every iteration).
     * Walk the real records at their natural stride (12 B / 16 B). */
    typedef struct {
        CompetitionLeague *league;
        int8_t             linkParams[8];
    } DIYLeagueLinkRecord;
    _Static_assert(offsetof(Leagues, league2) == sizeof(DIYLeagueLinkRecord),
                   "DIY league-link record stride must match Leagues promotion-link spacing");
    DIYLeagueLinkRecord *rec = (DIYLeagueLinkRecord *)_diyCompetitionTablePtr;

    for (int16_t i = count; i >= 0; i--) {
        CompetitionLeague *league = rec->league;
        uint32_t divIndex      = BE_READ_U32(&rec->linkParams[0]);
        uint32_t teamLookupIdx = BE_READ_U32(&rec->linkParams[4]);
        rec++;

        uint16_t teamId;
        if ((uint8_t *)league == _currentCompetitionPtr &&
            (uint16_t)divIndex == _currentDivisionIndex) {
            /* Current competition — team id from competitionFileBuffer's
             * qualifiedTeamsByDivision[teamLookupIdx] (DIYCompetitionEx
             * view of the Amiga comp+0x1AE array). */
            DIYCompetitionEx *destEx = (DIYCompetitionEx *)&_primaryCompetitionBuf;
            teamId = destEx->qualifiedTeamsByDivision[teamLookupIdx];
        } else {
            /* Not current — auto-advance international fixtures, then read
             * from diyCompetitionStart's qualifiedTeamsByDivision. */
            _internationalAutoAdvanceFlag = 1;
            SaveSelectedTeams();
            Career_AutoAdvanceInternationalCompetitionFixtures((uint8_t *)league,
                                                                (uint16_t)divIndex);
            RestoreSelectedTeams();
            _internationalAutoAdvanceFlag = 0;

            teamId = _diyCompetitionStart.qualifiedTeamsByDivision[teamLookupIdx];
        }
        *a5++ = teamId;
    }

    /* Append teams to selection */
    a5 = _competitionTeamIdScratchList4;
    uint16_t *teamIdDest = ((DIYCompetitionEx *)ctx)->cupTeamIds;
    int16_t teamCount = _diyCompetitionContextBuf.tourn.header.numTeams;
    AppendTeamsToSelectionFromTmdOrTeamFile(teamIdDest, a5, teamCount);

    /* Load competition state, build cache, advance, store */
    Career_LoadCompetitionSlotStateFromBuffer(ctx);

    extern void DIY_BuildTeamSelectionPointerCache(void);
    DIY_BuildTeamSelectionPointerCache();

    DIY_UpdateCompetitionProgressOrAdvanceSlot((uint8_t *)&_diyCompetitionStart);

    Career_StoreCompetitionSlotStateToBuffer(ctx);

    /* Set updated flag and copy state */
    _competitionSlotUpdatedFlag = 1;
    _diyCompetitionContextBuf.tourn.header.slotStateA = _primaryCompetitionBuf.tourn.header.slotStateA;
    _diyCompetitionContextBuf.tourn.header.slotStateB = _primaryCompetitionBuf.tourn.header.slotStateB;
    _diyCompetitionContextBuf.tourn.header.slotStateC = _primaryCompetitionBuf.tourn.header.slotStateC;
}

/* ================================================================
 * Chunk 97 — DIY Competition Setup Functions
 * ================================================================ */

/* ASM data tables in SWOS2.s */
extern uint8_t _diyShuffleOrder8Teams[];    /* 8 bytes: {1,4,5,0,2,7,6,3} */
extern uint8_t _diyShuffleOrder4Teams[];    /* 4 bytes: {0,3,1,2} */
extern uint8_t _diyTournamentShuffleOrder8[]; /* 8 bytes: {6,1,5,4,2,3,7,0} */
extern uint8_t _diyLeagueTeamShuffleMap[];   /* 16 bytes: signed index map */
extern uint8_t _diyGroupPatternLookup[];     /* 76 bytes: bitmask→division ordering */
extern uint8_t _diyTeamShuffleScratch[];     /* 64 bytes: scratch buffer */

/* 4-team shuffle order for the World Cup SEMI-FINAL slot (the field54==3 case of
 * buildCompSpecificTeamList). Sibling tables: diyTournamentShuffleOrder8
 * {6,1,5,4,2,3,7,0} for 8 teams and diyLeagueTeamShuffleMap for 16 — both are
 * permutations that use every index exactly once, because the source array holds
 * one qualifier per tie and the table merely re-seeds them.
 *
 * SWOS2.s reads this table from `lea (sub_129960).l,a2` — a CODE label used as
 * data, sitting immediately after diyTournamentShuffleOrder8 (0x129958+8 =
 * 0x129960). Disassembled, those bytes render as `andi.b #0,d1` = 02 01 00 00,
 * and the port transcribed {2,1,0,0} literally. SWOS-RE's reloc dump likewise
 * marks 0x129960 as [C] code, unlike the neighbouring [D] data tables, so the
 * RE has not resolved it as data either.
 *
 * {2,1,0,0} cannot work: index 0 appears twice and index 3 never, so entries 2
 * and 3 of the semi-final are always the SAME team and one quarter-final winner
 * is dropped. Measured on all-CPU World Cup preset drives, every run produced a
 * self-tie — SF grids [11,12,16,16], [14,3,13,13], [0,14,7,7]: last two entries
 * always identical, the signature of a table ending {0,0}. That is the tester's
 * "I won the semi final but still have to play the 3rd place match": a self-tie's
 * winner and loser are one team, so it lands in both the bronze match and the
 * final.
 *
 * 3 is the only value that completes the permutation, and it verifies: with
 * {2,1,0,3} a drive gives QF [7,4,12,14,0,3,8,5] -> SF [3,12,4,5], four distinct
 * teams, exactly one from each quarter-final tie, and bronze [3,4] / final [12,5]
 * disjoint. Both call sites of buildCompSpecificTeamList are gated on
 * COMPID_worldCup, so this touches nothing else. */
static const uint8_t diyCompSpecificShuffle4[4] = {0x02, 0x01, 0x00, 0x03};

/* ================================================================
 * DIY_BuildCompSpecificTeamShuffle — reorder teams for comp-specific
 * bracket seeding (shuffle variant used by BuildTeamGridAndIndexMaps)
 *
 * asm: a2=diy buffer. Writes to diyTeamShuffleScratch.
 * ================================================================ */
static void buildCompSpecificTeamShuffle(uint8_t *diy)
{
    DIYCompetition *diyS = (DIYCompetition *)diy;
    uint16_t field54 = (uint16_t)diyS->roundComplete;
    uint8_t *src = ((DIYTournamentState *)diy)->teamIndexOrder;
    uint8_t *dst = _diyTeamShuffleScratch;

    if (field54 == 0) {
        /* Case 0: copy 16 teams straight */
        for (int16_t i = 15; i >= 0; i--)
            *dst++ = *src++;
    } else if (field54 == 1) {
        /* Case 1: 8 teams, use diyShuffleOrder8Teams */
        for (int16_t i = 0; i < 8; i++) {
            uint16_t idx = (uint8_t)_diyShuffleOrder8Teams[i];
            *dst++ = src[idx];
        }
    } else if (field54 == 2) {
        /* Case 2: 4 teams, use diyShuffleOrder4Teams */
        for (int16_t i = 0; i < 4; i++) {
            uint16_t idx = (uint8_t)_diyShuffleOrder4Teams[i];
            *dst++ = src[idx];
        }
    } else {
        /* Case 3+: 2 teams, copy first word */
        *(uint16_t *)dst = *(uint16_t *)src;
    }
}

/* ================================================================
 * DIY_BuildCompSpecificTeamList — reorder teams for comp-specific
 * bracket seeding (list variant used by ShuffleTeamsAndBuildCompTeamList)
 *
 * asm: a2=diy buffer. Writes to diyTeamShuffleScratch.
 * ================================================================ */
static void buildCompSpecificTeamList(uint8_t *diy)
{
    DIYCompetition *diyS = (DIYCompetition *)diy;
    uint16_t field54 = (uint16_t)diyS->roundComplete;
    uint8_t *src = ((DIYTournamentState *)diy)->teamIndexOrder;
    uint8_t *dst = _diyTeamShuffleScratch;
#ifdef SWOS_DEBUG_AUTOSKIP
    SWOS_AUTOSKIP_LOG("buildCompSpecificTeamList: ENTER field54=%u compType=%d numTeams=%d "
                      "compId=%u slotId=%u namePtr=0x%lx",
                      (unsigned)field54, (int)diyS->competitionType,
                      (int)diyS->numTeams, (unsigned)diyS->compSlot,
                      (unsigned)diyS->slotId, (unsigned long)diyS->namePtr);
    SWOS_AUTOSKIP_LOG("buildCompSpecificTeamList: src[0..15]=%02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x",
                      src[0], src[1], src[2], src[3], src[4], src[5], src[6], src[7],
                      src[8], src[9], src[10], src[11], src[12], src[13], src[14], src[15]);
    SWOS_AUTOSKIP_LOG("buildCompSpecificTeamList: divTbl(0x66)[0..15]=%02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x",
                      diy[0x66], diy[0x67], diy[0x68], diy[0x69],
                      diy[0x6A], diy[0x6B], diy[0x6C], diy[0x6D],
                      diy[0x6E], diy[0x6F], diy[0x70], diy[0x71],
                      diy[0x72], diy[0x73], diy[0x74], diy[0x75]);
    SWOS_AUTOSKIP_LOG("buildCompSpecificTeamList: groupMap(0x11A)[0..15]=%02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x",
                      diy[0x11A], diy[0x11B], diy[0x11C], diy[0x11D],
                      diy[0x11E], diy[0x11F], diy[0x120], diy[0x121],
                      diy[0x122], diy[0x123], diy[0x124], diy[0x125],
                      diy[0x126], diy[0x127], diy[0x128], diy[0x129]);
#endif

    if (field54 == 0) {
        /* Case 0: copy 24 teams straight */
        for (int16_t i = 23; i >= 0; i--)
            *dst++ = *src++;
    } else if (field54 == 1) {
        /* Case 1: 16-team league pattern with group lookup */
        uint8_t *groupMap = ((DIYTournamentState *)diy)->groupMap;
        uint8_t *divTable = &((DIYTournamentState *)diy)->teamIndexOrder[0xC];
        uint16_t d1 = 0;
        int16_t d2 = 3;
        /* Build group bitmask from first 4 division entries */
        for (; d2 >= 0; d2--) {
            uint16_t idx = (uint8_t)(*divTable++);
            uint8_t grp = groupMap[idx];
            int16_t grpExt = (int8_t)grp;
            d1 |= (1 << grpExt);
        }
#ifdef SWOS_DEBUG_AUTOSKIP
        SWOS_AUTOSKIP_LOG("buildCompSpecificTeamList: case1 d1=0x%02x (looking up in diyGroupPatternLookup)",
                          (unsigned)d1);
#endif
        /* Search diyGroupPatternLookup for matching bitmask */
        uint8_t *lookup = _diyGroupPatternLookup;
        for (;;) {
            if ((int8_t)*lookup < 0) {
                /* End of table — panic */
#ifdef SWOS_DEBUG_AUTOSKIP
                SWOS_AUTOSKIP_LOG("buildCompSpecificTeamList: PANIC 0x8034 — d1=0x%02x not found in diyGroupPatternLookup",
                                  (unsigned)d1);
#endif
                _panicReasonCode = 0x8034;
                extern void PanicHaltLoop(void);
                PanicHaltLoop();
            }
            if (*lookup == (uint8_t)d1) {
                lookup++; /* skip matched byte */
                break;
            }
            lookup += 5; /* skip bitmask + 4 order bytes */
        }
        /* Build shuffled list using diyLeagueTeamShuffleMap + pattern lookup */
        uint8_t *teamSrc = ((DIYTournamentState *)diy)->teamIndexOrder;
        dst = _diyTeamShuffleScratch;
        uint8_t *map = _diyLeagueTeamShuffleMap;
        for (int16_t i = 15; i >= 0; i--) {
            int8_t mapVal = (int8_t)*map++;
            uint16_t idx;
            if (mapVal < 0) {
                /* Negative: read from pattern lookup, add 12 */
                idx = (uint8_t)(*lookup++) + 12;
            } else {
                idx = (uint8_t)mapVal;
            }
            *dst++ = teamSrc[(int16_t)(int8_t)idx];
        }
    } else if (field54 == 2) {
        /* Case 2: 8-team tournament shuffle */
        for (int16_t i = 0; i < 8; i++) {
            uint16_t idx = (uint8_t)_diyTournamentShuffleOrder8[i];
            *dst++ = src[idx];
        }
    } else if (field54 == 3) {
        /* Case 3: 4-team pattern using sub_129960 bytes as data */
        for (int16_t i = 0; i < 4; i++) {
            uint16_t idx = diyCompSpecificShuffle4[i];
            *dst++ = src[idx];
        }
    } else {
        /* Case 4+: 2 teams, copy first word */
        *(uint16_t *)dst = *(uint16_t *)src;
    }
}

/* ================================================================
 * DIY_AdjustWorldCupBracketScores — adjust seeding scores for
 * World Cup format
 *
 * asm: a2=diy, a3=slot, a5=comp (diyCompetitionStart)
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_AdjustWorldCupBracketScores(uint8_t *diy, uint8_t *slot, uint8_t *comp)
{
    DIYCompetition *diyS = (DIYCompetition *)diy;
    DIYCompetition *compS = (DIYCompetition *)comp;
    DIYTournamentSlot *s = (DIYTournamentSlot *)(slot + offsetof(DIYTournamentState, slots));

    if (diyS->roundComplete != 0)
        return;

    int32_t d3ext = (int16_t)s->divisionFactor;
    uint16_t quotient = (uint16_t)((uint32_t)(uint16_t)d3ext / s->groups);

    DIYCompetitionEx *compEx = (DIYCompetitionEx *)comp;
    uint16_t *tableOffsets = compEx->matchData.league.teamEntryOffsets;
    int16_t d4 = 0x2328;
    int16_t d1 = 0;

    uint16_t numGroups = (uint16_t)compS->matchPairsPerRound;
    uint16_t teamsInGroup = (uint16_t)compS->totalMatchesInRound;

    for (; d1 < (int16_t)numGroups; d1++) {
        int16_t d2 = 0;
        uint16_t *a1 = tableOffsets;
        for (; d2 < (int16_t)teamsInGroup; d2++) {
            uint16_t offset = *a1++;
            DIYTeamStats *row = (DIYTeamStats *)(comp + offset + DIY_STANDINGS_OFFSET);
            if (d2 == quotient) {
                row->points += 0x3E8;  /* exact match bonus */
            } else if (d2 < quotient) {
                row->points += (uint16_t)d4;  /* decreasing bonus */
                d4 -= 100;
            }
            /* d2 > quotient: no bonus */
        }
        tableOffsets += teamsInGroup;
    }

    /* Reset to 1 group, all teams in single group */
    compS->matchPairsPerRound = 1;
    compS->totalMatchesInRound = compS->numTeams;

    /* Sort by standings */
    DIY_SortLeagueTableByStandings();

    /* Apply group position bonuses */
    uint8_t *groupMap = ((DIYTournamentState *)diy)->groupMap;
    int16_t d2count = 3;
    /* +0x86 = sorted offsets array, past teamEntryOffsets[14]; reads 4 entries
     * walking into matchData.raw[0x22..0x29]. Original asm aliases the same
     * memory via `comp + 0x86`. */
    uint16_t *a1sorted = (uint16_t *)&compEx->matchData.raw[0x86 - 0x64];

    for (; d2count >= 0; d2count--) {
        uint16_t offset = *a1sorted++;
        DIYTeamStats *row = (DIYTeamStats *)(comp + offset + DIY_STANDINGS_OFFSET);
        int32_t offExt = (int32_t)offset;
        uint16_t entryIdx = (uint16_t)((uint32_t)(uint16_t)offExt / 0x12);
        int8_t grpVal = (int8_t)groupMap[entryIdx];
        int16_t grpExt = (int16_t)grpVal;
        int16_t bonus = (6 - grpExt) * 100;
        row->points += (uint16_t)bonus;
    }

    /* Sort again */
    DIY_SortLeagueTableByStandings();
}

/* ================================================================
 * DIY_BuildSeededBracketAndUpdateScores — build seeded bracket with
 * scoring for team strength and group position
 *
 * asm: a2=diy, a3=slot, a4=comp(unused in body), a5=comp
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_BuildSeededBracketAndUpdateScores(uint8_t *diy, uint8_t *slot,
                                             uint8_t *comp4, uint8_t *comp)
{
    (void)comp4; /* a4 not used in this function's body */
    DIYCompetition *diyS = (DIYCompetition *)diy;
    DIYCompetitionEx *compEx = (DIYCompetitionEx *)comp;

    DIYTournamentSlot *s = (DIYTournamentSlot *)(slot + offsetof(DIYTournamentState, slots));

    /* Check if world cup competition */
    uint8_t compNum = diyS->field_2E;
#ifdef SWOS_DEBUG_AUTOSKIP
    {
        const uint8_t *teamList = ((DIYTournamentState *)diy)->teamIndexOrder;
        SWOS_AUTOSKIP_LOG("BuildSeededBracket: ENTER compNum=0x%02x WC?=%d numTeams=%d roundComplete=%d",
                          (unsigned)compNum, (int)(compNum == COMPID_worldCup),
                          (int)compEx->base.numTeams, (int)diyS->roundComplete);
        SWOS_AUTOSKIP_LOG("BuildSeededBracket: teamList(0x5A)[0..15] BEFORE=%02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x",
                          teamList[0], teamList[1], teamList[2], teamList[3],
                          teamList[4], teamList[5], teamList[6], teamList[7],
                          teamList[8], teamList[9], teamList[10], teamList[11],
                          teamList[12], teamList[13], teamList[14], teamList[15]);
    }
#endif
    if (compNum == COMPID_worldCup) {
        DIY_AdjustWorldCupBracketScores(diy, slot, comp);
        goto copy_back;
    }

    {
        int32_t d3ext = (int16_t)s->divisionFactor;
        uint16_t teamsPerGroup = s->groups;
        uint16_t d3quot = (uint16_t)((uint32_t)(uint16_t)d3ext / teamsPerGroup);
        uint16_t d3rem;
        {
            int32_t fullDiv = (int32_t)(int16_t)s->divisionFactor;
            uint16_t q = (uint16_t)((uint32_t)(uint16_t)fullDiv / teamsPerGroup);
            d3rem = (uint16_t)((uint32_t)(uint16_t)fullDiv % teamsPerGroup);
            d3quot = q;
        }

        uint16_t *tableOffsets = compEx->matchData.league.teamEntryOffsets;
        int16_t d5 = 0x7D00;
        uint16_t numGroups = (uint16_t)compEx->base.matchPairsPerRound;
        uint16_t teamsInGroup = (uint16_t)compEx->base.totalMatchesInRound;

        for (int16_t d1 = (int16_t)numGroups - 1; d1 >= 0; d1--) {
            int16_t d4 = d5;
            int16_t d2 = 0;
            for (; d2 < (int16_t)teamsInGroup; d2++) {
                uint16_t offset = *tableOffsets++;
                DIYTeamStats *row = (DIYTeamStats *)(comp + offset + DIY_STANDINGS_OFFSET);
                if (d2 == d3quot) {
                    row->points += 0x7D0;  /* exact match bonus */
                } else if (d2 < d3quot) {
                    row->points += (uint16_t)d4;  /* decreasing bonus */
                    d4 -= 0x3E8;
                }
                /* Above: no bonus */
            }
            d5 -= 100;
        }

        /* Reset to 1 group, all teams */
        compEx->base.matchPairsPerRound = 1;
        compEx->base.totalMatchesInRound = compEx->base.numTeams;

        /* Sort */
        DIY_SortLeagueTableByStandings();

        /* Apply group-position bonuses if there's a remainder */
        uint8_t *groupMap = ((DIYTournamentState *)diy)->groupMap;
        if (d3rem != 0) {
            uint16_t skipEntries = d3quot * teamsPerGroup;
            uint16_t *a1 = compEx->matchData.league.teamEntryOffsets + skipEntries;
            uint16_t entryStride = 0x12 * s->teamsPerGroup;

            for (int16_t i = (int16_t)d3rem - 1; i >= 0; i--) {
                uint16_t offset = *a1++;
                DIYTeamStats *row = (DIYTeamStats *)(comp + offset + DIY_STANDINGS_OFFSET);
                int32_t offExt = (int32_t)offset;
                uint16_t entryIdx = (uint16_t)((uint32_t)(uint16_t)offExt / 0x12);
                int8_t grpVal = (int8_t)groupMap[entryIdx];
                int16_t grpExt = (int16_t)grpVal;
                int16_t bonus = (8 - grpExt) * 25;
                row->points += (uint16_t)bonus;
            }

            /* Sort again */
            DIY_SortLeagueTableByStandings();
        }
    }

copy_back:
    {
        /* Copy sorted offsets to team order, then to team list.
         * Raw `comp + 0xEE` is the 32-bit byte offset to the shuffle
         * grid; on 64-bit DIYCompetition grew by +8 so the raw offset
         * lands 8 bytes too early (inside cupRoundResults). Use the
         * typed field. See project_raw_offset_64bit_shift_trap.md. */
        uint16_t *sortedOffsets = compEx->matchData.league.teamEntryOffsets;
        uint8_t *teamOrder = compEx->matchData.league.shuffleAndPad;
        uint16_t numTeams = (uint16_t)compEx->base.numTeams;

        for (int16_t i = (int16_t)numTeams - 1; i >= 0; i--) {
            uint16_t offset = *sortedOffsets++;
            int32_t offExt = (int32_t)offset;
            uint8_t idx = (uint8_t)((uint32_t)(uint16_t)offExt / 0x12);
            *teamOrder++ = idx;
        }

        /* Copy team order to diy team list */
        uint8_t *orderSrc = compEx->matchData.league.shuffleAndPad;
        uint8_t *diyDst = ((DIYTournamentState *)diy)->teamIndexOrder;  /* `diy` is the diyFileBufferCopy tournament struct */
        for (int16_t i = (int16_t)numTeams - 1; i >= 0; i--)
            *diyDst++ = *orderSrc++;

        /* Check if pair swap needed */
        if (s->divisionFactor == 1) return;
        /* slot+0x1D2 = next-slot doubleCount (0x76 stride + +0x02 within slot) */
        if (s[1].doubleCount == 0) return;

        /* Swap first pair in diy team list */
        uint8_t *pairStart = ((DIYTournamentState *)diy)->teamIndexOrder;
        uint8_t tmp = pairStart[0];
        pairStart[0] = pairStart[1];
        pairStart[1] = tmp;
    }
#ifdef SWOS_DEBUG_AUTOSKIP
    {
        const uint8_t *teamList = ((DIYTournamentState *)diy)->teamIndexOrder;
        SWOS_AUTOSKIP_LOG("BuildSeededBracket: teamList(0x5A)[0..15] AFTER=%02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x",
                          teamList[0], teamList[1], teamList[2], teamList[3],
                          teamList[4], teamList[5], teamList[6], teamList[7],
                          teamList[8], teamList[9], teamList[10], teamList[11],
                          teamList[12], teamList[13], teamList[14], teamList[15]);
    }
#endif
}

/* ================================================================
 * DIY_CopyTeamGridFromCompToDIY — copy team grid from comp to diy
 * after applying home/away swap flags and world cup adjustments
 *
 * asm: a2=diy, a3=slot, a4=comp(diyCompetitionStart), a5=unused
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_CopyTeamGridFromCompToDIY(uint8_t *diy, uint8_t *slot,
                                     uint8_t *comp, uint8_t *comp5)
{
    (void)comp5;
    DIYCompetition *diyS = (DIYCompetition *)diy;
    DIYCompetition *compS = (DIYCompetition *)comp;
    DIYTournamentSlot *s = (DIYTournamentSlot *)(slot + offsetof(DIYTournamentState, slots));

    uint16_t legs = s->divisionFactor;                      /* slot+0x164 */
    uint16_t field58 = (uint16_t)diyS->currentRoundIndex;   /* diy+0x58   */

    /* ASM (SWOS2.s DIY_CopyTeamGridFromCompToDIY):
     *      cmpi.w #1,$164(a3)     ; legs
     *      bne.s  loc_1295EC      ; legs != 1 -> run the block
     *      tst.w  $58(a2)         ; currentRoundIndex
     *      bne.s  loc_129632      ; legs==1 AND curIdx != 0 -> skip to the COPY
     * The skip target is the copy, so it bypasses the World Cup adjust too.
     *
     * The port had `if (!(legs == 1 && field58 == 0))` — the currentRoundIndex
     * test INVERTED — and left the World Cup adjust outside the guard so it ran
     * even on the skip path. currentRoundIndex is 0 at every normal slot
     * advance, so the inverted test skipped the home/away + pair-swap block
     * exactly when the asm runs it. */
    if (legs == 1 && field58 != 0)
        goto copy_grid;

    DIY_ApplyHomeAwaySwapFlagsToTeamGridPairs();

    /* asm: tst.w $15C(a3) / cmpi.w #1,$164(a3) / tst.w $1D2(a3)
     * ($1D2 = the NEXT slot's doubleCount: 0x15A + 0x76 + 0x02) */
    if (s->doubleCount != 0)   goto do_pair_swap;
    if (legs == 1)             goto check_worldcup;
    if (s[1].doubleCount == 0) goto check_worldcup;

do_pair_swap:
    {
        /* asm:
         *      lea    $2CE(a4),a0
         *      move.w (a0),d0
         *      move.w 2(a0),(a0)
         *      move.w d0,2(a0)
         * WORD moves at +0 and +2 over a grid of one BYTE per team: this swaps
         * FIXTURE 0 with FIXTURE 1 (two teams each). It does NOT reorder the
         * teams inside a fixture. The port swapped grid[0] with grid[1], i.e.
         * flipped home/away within fixture 0 and left the fixture ORDER alone.
         *
         * That order decides which pair the next slot consumes, and the World
         * Cup's 3rd-place play-off is the only shipping stage with doubleCount
         * set. Measured on a preset drive: before this fix the bronze match and
         * the final were the SAME fixture (bronze [7,0] / final [0,7]); after,
         * they are distinct (bronze [14,13] / final [3,13]).
         *
         * Explicit byte moves: a pure 2-byte relocation, endian-neutral. */
        uint8_t *grid = ((DIYCompetitionEx *)comp)->teamGridPairings;
        uint8_t t0 = grid[0], t1 = grid[1];
        grid[0] = grid[2]; grid[1] = grid[3];
        grid[2] = t0;      grid[3] = t1;
    }

check_worldcup:
    {
        uint8_t compNum = diyS->field_2E;
        if (compNum == COMPID_worldCup) {
            DIY_AdjustWorldCupBracketScores(diy, slot, comp);
        }
    }

copy_grid:

    /* Copy team grid from comp to diy. Raw `comp + 0x2CE` is the 32-bit
     * byte offset to teamGridPairings[64]; on 64-bit DIYCompetition grew
     * by +8 so this would land in cupTeamIds. Use the typed field. */
    {
        uint8_t *gridSrc = ((DIYCompetitionEx *)comp)->teamGridPairings;
        uint8_t *gridDst = ((DIYTournamentState *)diy)->teamIndexOrder;  /* `diy` is the diyFileBufferCopy tournament struct */
        uint16_t count = (uint16_t)compS->numTeams;
        if (s->doubleCount != 0)
            count <<= 1;
        for (int16_t i = (int16_t)count - 1; i >= 0; i--)
            *gridDst++ = *gridSrc++;
    }
}

/* ================================================================
 * DIY_BuildTeamGridAndIndexMaps — build team grid with seeded ordering,
 * then build team index and group maps
 *
 * asm: a2=diy, a3=slot, a4=unused, a5=comp(diyCompetitionStart)
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_BuildTeamGridAndIndexMaps(uint8_t *diy, uint8_t *slot,
                                     uint8_t *comp4, uint8_t *comp)
{
    (void)comp4;
    DIYCompetition *diyS = (DIYCompetition *)diy;
    DIYTournamentSlot *s = (DIYTournamentSlot *)(slot + offsetof(DIYTournamentState, slots));

    uint8_t compNum = diyS->field_2E;

    /* Check for world cup — use comp-specific list directly */
    if (compNum == COMPID_worldCup) {
        buildCompSpecificTeamList(diy);
        goto copy_and_index;
    }

    /* Check for European championships — use comp-specific shuffle */
    if (compNum == COMPID_europeanChampionships ||
        compNum == COMPID_europeanChampionships2) {
        buildCompSpecificTeamShuffle(diy);
        goto copy_and_index;
    }

    /* Standard path */
    {
        uint16_t field54 = (uint16_t)diyS->roundComplete;
        uint16_t field50 = (uint16_t)diyS->matchPairsPerRound;

        if (field54 == 0 && field50 != 0)
            goto build_index_maps;

        if (s->seedingType == 0) {
            DIY_ShuffleTeams(diy, slot);
            goto build_index_maps;
        }

        /* Seeded bracket */
        int16_t d5 = -1;
        /* slot+0xE8 = previous slot's isLeagueFormat (0x76 stride peek-back) */
        if (field54 != 0 && s[-1].isLeagueFormat != 0) {
            d5 = 0;
        } else {
            DIY_SortAndShuffleTeamsByValue(diy, slot);
        }

        /* Interleave teams into groups */
        {
            uint8_t *srcTeams = ((DIYTournamentState *)diy)->teamIndexOrder;
            uint8_t *dst = _diyTeamShuffleScratch;

            if (d5 >= 0) {
                /* slot+0xF4 = previous slot's groups field */
                d5 = (int16_t)s[-1].groups;
            }

            uint16_t numGroupSlots = s->teamsPerGroup;
            uint16_t numGroups = s->groups;
            uint16_t numTeams = s->numTeams;

            int16_t d4 = 0;
            int16_t d1 = 0;

            for (int16_t g = (int16_t)numGroupSlots - 1; g >= 0; g--) {
                if (d5 >= 0 && d4 == 0) {
                    d1 += (int16_t)numGroupSlots;
                }

                for (int16_t grp = (int16_t)numGroups - 1; grp >= 0; grp--) {
                    /* Wrap d1 if it exceeds numTeams */
                    while (d1 >= (int16_t)numTeams)
                        d1 -= (int16_t)numTeams;

                    dst[d1] = *srcTeams++;
                    d4++;
                    if (d4 == d5)
                        d4 = 0;
                    d1 += (int16_t)numGroupSlots;
                }
                d1++;  /* asm: addq.w #1,d1 after inner loop */
            }
        }

    copy_and_index:
        /* Copy scratch back to diy team list */
        {
            uint8_t *src = _diyTeamShuffleScratch;
            uint8_t *dst = ((DIYTournamentState *)diy)->teamIndexOrder;
            uint16_t numTeams = s->numTeams;
            for (int16_t i = (int16_t)numTeams - 1; i >= 0; i--)
                *dst++ = *src++;
        }
    }

build_index_maps:
    {
        /* Build team order and offset maps. Same 64-bit raw-offset trap
         * as elsewhere — use the typed shuffleAndPad field instead of
         * `comp + 0xEE`. */
        DIYCompetitionEx *compEx = (DIYCompetitionEx *)comp;
        uint8_t *teamList = ((DIYTournamentState *)diy)->teamIndexOrder;
        uint8_t *teamOrder = compEx->matchData.league.shuffleAndPad;
        uint16_t *teamOffsets = compEx->matchData.league.teamEntryOffsets;
        uint16_t numTeams = s->numTeams;

        for (int16_t i = (int16_t)numTeams - 1; i >= 0; i--) {
            uint8_t idx = *teamList++;
            *teamOrder++ = idx;
            int16_t idxExt = (int8_t)idx;
            *teamOffsets++ = (uint16_t)(idxExt * 0x12);
        }

        /* Build group map: for each team, store which group slot it's in */
        teamList = ((DIYTournamentState *)diy)->teamIndexOrder;
        uint8_t *groupMap = ((DIYTournamentState *)diy)->groupMap;
        uint16_t numGroupSlots = s->teamsPerGroup;
        uint16_t numGroups = s->groups;
#ifdef SWOS_DEBUG_AUTOSKIP
        SWOS_AUTOSKIP_LOG("LoadSlot: populate groupMap: numGroups=%u teamsPerGroup=%u numTeams=%u",
                          (unsigned)numGroups, (unsigned)numGroupSlots,
                          (unsigned)s->numTeams);
        SWOS_AUTOSKIP_LOG("LoadSlot: teamList(0x5A)[0..15]=%02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x  %02x %02x %02x %02x",
                          teamList[0], teamList[1], teamList[2], teamList[3],
                          teamList[4], teamList[5], teamList[6], teamList[7],
                          teamList[8], teamList[9], teamList[10], teamList[11],
                          teamList[12], teamList[13], teamList[14], teamList[15]);
#endif

        uint8_t grpIdx = 0;
        for (uint16_t g = 0; g < numGroups; g++) {
            for (int16_t ss = (int16_t)numGroupSlots - 1; ss >= 0; ss--) {
                uint16_t teamIdx = (uint8_t)*teamList++;
                groupMap[teamIdx] = grpIdx;
            }
            grpIdx++;
        }
    }
}

/* ================================================================
 * DIY_ShuffleTeamsAndBuildCompTeamList — shuffle or seed teams, then
 * copy to competition team list and verify all loaded
 *
 * asm: a2=diy, a3=slot, a4=comp(diyCompetitionStart), a5=unused
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_ShuffleTeamsAndBuildCompTeamList(uint8_t *diy, uint8_t *slot,
                                            uint8_t *comp, uint8_t *comp5)
{
    (void)comp5;
    DIYCompetition *diyS = (DIYCompetition *)diy;
    DIYTournamentSlot *s = (DIYTournamentSlot *)(slot + offsetof(DIYTournamentState, slots));

    uint8_t compNum = diyS->field_2E;

    /* Check for world cup — use comp-specific list */
    if (compNum == COMPID_worldCup) {
        buildCompSpecificTeamList(diy);
        goto copy_to_comp;
    }

    /* Check for European championships — use comp-specific shuffle */
    if (compNum == COMPID_europeanChampionships ||
        compNum == COMPID_europeanChampionships2) {
        buildCompSpecificTeamShuffle(diy);
        goto copy_to_comp;
    }

    /* A world's league phase: its knockouts keep their order (include/league_phase.h) */
    if (LeaguePhase_KnockoutDraw(diy, s->numTeams))
        goto build_comp_list;

    /* Standard shuffle path */
    {
        uint16_t field54 = (uint16_t)diyS->roundComplete;
        uint16_t field50 = (uint16_t)diyS->matchPairsPerRound;

        if (field54 != 0 || field50 == 0) {
            if (s->seedingType == 0) {
                DIY_ShuffleTeams(diy, slot);
                goto build_comp_list;
            }

            /* Seeded: check if sort needed.
             * slot+0xE8/+0xEA = previous slot's isLeagueFormat / seedingType */
            if (field54 != 0) {
                if (s[-1].isLeagueFormat != 0 || s[-1].seedingType != 0)
                    goto after_sort;
            }
            DIY_SortAndShuffleTeamsByValue(diy, slot);

        after_sort:
            /* Random home/away swap for each pair */
            {
                uint8_t *teamList = ((DIYTournamentState *)diy)->teamIndexOrder;
                uint16_t numTeams = s->numTeams;
                uint8_t *lo = teamList;
                uint8_t *hi = teamList + numTeams;
                uint8_t *dst = _diyTeamShuffleScratch;
                int16_t pairs = (int16_t)(numTeams >> 1) - 1;

                for (; pairs >= 0; pairs--) {
                    uint16_t r = Rand2();
                    if (r & 1) {
                        *dst++ = *--hi;
                        *dst++ = *lo++;
                    } else {
                        *dst++ = *lo++;
                        *dst++ = *--hi;
                    }
                }
            }

        copy_to_comp:
            /* Copy from scratch to diy team list */
            {
                uint8_t *src = _diyTeamShuffleScratch;
                uint8_t *dst = ((DIYTournamentState *)diy)->teamIndexOrder;
                uint16_t numTeams = s->numTeams;
                for (int16_t i = (int16_t)numTeams - 1; i >= 0; i--)
                    *dst++ = *src++;
            }
        }
    }

build_comp_list:
    {
        /* Copy team list to competition order list. Raw `comp + 0x2CE`
         * needs the +8 64-bit shift compensation — use the typed field
         * (teamGridPairings[64] is at parent +0x2CE). */
        uint8_t *teamList = ((DIYTournamentState *)diy)->teamIndexOrder;
        uint8_t *compOrder = ((DIYCompetitionEx *)comp)->teamGridPairings;
        uint16_t numTeams = s->numTeams;
        uint16_t copyCount = numTeams;

        if (s->doubleCount != 0)
            copyCount <<= 1;

        for (int16_t i = (int16_t)copyCount - 1; i >= 0; i--)
            *compOrder++ = *teamList++;

        /* Verify all teams loaded and count missing */
        uint16_t *teamIds = ((DIYTournamentState *)diy)->teamIds;
        diyS->hasGroups = 0;
        teamList = ((DIYTournamentState *)diy)->teamIndexOrder;
        int16_t count = (int16_t)copyCount - 1;

        for (; count >= 0; count--) {
            uint16_t idx = (uint8_t)*teamList++;
            /* teamIds (diy+0x9A = diyTournamentTeamIds) is BE-packed. */
            uint16_t teamNum = BE_READ_U16(&teamIds[idx]);
            TeamFileEx *teamPtr = VerifyTeamLoaded(teamNum);
            if (teamPtr->team.teamControls != 1) {
                diyS->hasGroups += 1;
            }
        }
    }
}

/* ================================================================
 * DIY_LoadCurrentCompetitionSlot — load competition data from file
 * buffer slot into active competition structure
 *
 * asm: operates on diyFileBufferCopy + diyCompetitionStart
 * ================================================================ */
__attribute__((used, externally_visible, optimize("no-tree-loop-distribute-patterns")))
void DIY_LoadCurrentCompetitionSlot(void)
{
    uint8_t *a2 = (uint8_t *)&_diyFileBufferCopy;
    DIYCompetition *a2s = &_diyFileBufferCopy.header;
    uint8_t *a3 = a2;
    uint16_t slotIdx = (uint16_t)a2s->roundComplete;  /* 0x54 */
    a3 += (uint32_t)slotIdx * 118;
    DIYTournamentSlot *s = (DIYTournamentSlot *)(a3 + offsetof(DIYTournamentState, slots));
#ifdef SWOS_DEBUG_AUTOSKIP
    SWOS_AUTOSKIP_LOG("LoadSlot: ENTER slotIdx=%u isLeagueFormat=%u numTeams=%u groups=%u teamsPerGroup=%u "
                      "compType(buf)=%d numTeams(buf)=%d compId(buf)=%u",
                      (unsigned)slotIdx, (unsigned)s->isLeagueFormat,
                      (unsigned)s->numTeams, (unsigned)s->groups,
                      (unsigned)s->teamsPerGroup,
                      (int)a2s->competitionType, (int)a2s->numTeams,
                      (unsigned)a2s->compSlot);
#endif

    uint8_t *a4 = (uint8_t *)&_diyCompetitionStart;
    uint8_t *a5 = (uint8_t *)&_diyCompetitionStart;
    DIYCompetition *a4s = (DIYCompetition *)a4;
    DIYCompetition *a5s = (DIYCompetition *)a5;

    /* Clear the "done loading" flag */
    a2s->competitionFinished = 0;  /* 0x56 */

    /* Check if this is a league/grouped slot (isLeagueFormat != 0) */
    if (s->isLeagueFormat != 0) {
        /* League path — init defaults, then fill from file buffer */
        DIY_InitCompetitionDefaults();

        a5s->hasGroups = 1;  /* 0x48 */

        /* Copy match/score fields */
        a5s->matchStarted = a2s->matchStarted;  /* 0x44 */
        a5s->careerTeamInvolved = a2s->careerTeamInvolved;  /* 0x46 */

        /* Copy competition name */
        StringCopy((char *)(a2 + 2 + 2), (char *)(a5 + 2 + 2));

        a5s->menuState = a2s->roundComplete;  /* 0x4A = 0x54 */
        a5s->roundIterator = a2s->totalMatchesInRound;  /* 0x4C = 0x52 */
        *(uint16_t *)&a5s->compSlot = *(uint16_t *)&a2s->compSlot;  /* 0x2C */

        /* Num teams */
        a5s->numTeams = (int16_t)s->numTeams;

        /* League-specific size/progress */
        a5s->matchPairsPerRound = (int16_t)s->groups;
        int32_t d0ext = (int16_t)s->divisionFactor;
        uint16_t divisor = s->groups;
        /* ASM: ext.l d0 then divu.w — sign-extend to 32-bit then unsigned divide.
         * Must NOT truncate to uint16_t before dividing (loses sign extension). */
        uint16_t quotient = (uint16_t)((uint32_t)d0ext / divisor);
        uint16_t remainder = (uint16_t)((uint32_t)d0ext % divisor);

        a5s->roundComplete = (int16_t)quotient;  /* 0x54 */
        if (remainder != 0) {
            a5s->competitionFinished = 1;  /* 0x56 */
        }

        /* Copy team ID table from diyFileBufferCopy.teamIds (a2+0x9A) into
         * matchData.league.leagueTeamIds (a5+0x12E). */
        {
            uint16_t *src = _diyFileBufferCopy.teamIds;
            uint16_t *dst = ((DIYCompetitionEx *)a5)->matchData.league.leagueTeamIds;
            uint16_t count = (uint16_t)a2s->numTeams;
            for (int16_t i = (int16_t)count - 1; i >= 0; i--)
                *dst++ = *src++;
        }

        /* Build team grid and index maps */
        DIY_BuildTeamGridAndIndexMaps(a2, a3, a5, a5);

        /* Play each team & start month */
        a5s->playEachTeam = (int16_t)s->playEachTeam;
        a5s->startMonth = (int8_t)s->progressionTable[0];

        /* Recompute derived fields */
        DIY_RecomputeCompetitionDerivedFields();

        /* Copy additional config fields */
        a5s->avgSkill = a2s->avgSkill;          /* 0x30 */
        a5s->strengthTier = a2s->strengthTier;  /* 0x31 */
        a5s->pitchTypeOrSeason = a2s->pitchTypeOrSeason;  /* 0x34 */
        a5s->pitchType = a2s->pitchType;        /* 0x36 */
        a5s->startMonth = a2s->startMonth;      /* 0x38 */
        a5s->endMonth = a2s->endMonth;          /* 0x39 */
        a5s->substitutesCount = a2s->substitutesCount;  /* 0x3C */

        /* Extended fields from slot — write league.{pointsForAWin alias is
         * actually parent +0x62, but here we're at +0x62/+0x64/+0x66
         * which are pointsForAWin / league.leagueMinSubstitutes /
         * league.leagueMaxSubstitutes. */
        {
            DIYCompetitionEx *a5Ex = (DIYCompetitionEx *)a5;
            a5Ex->pointsForAWin = s->initConst168;
            /* a2+0x4C = bufCopy's roundIterator, a2+0x4E = bufCopy's numTeamsInStage */
            a5Ex->matchData.league.leagueMinSubstitutes = (uint16_t)((DIYCompetition *)a2)->roundIterator;
            a5Ex->matchData.league.leagueMaxSubstitutes = (uint16_t)((DIYCompetition *)a2)->numTeamsInStage;
        }

        /* Copy progression month bytes — a5+58+0x194 = a5+0x1CE = inside
         * leagueSectionState.phaseStartMonths. */
        {
            DIYCompetitionEx *a5Ex = (DIYCompetitionEx *)a5;
            uint8_t *src = s->progressionTable;
            /* phaseStartMonths starts at parent 0x1CE = leagueSectionState +0x08 */
            uint8_t *dst = a5Ex->leagueSectionState.phaseStartMonths;
            uint16_t count = s->matchesPerSlot;
            for (int16_t i = (int16_t)count - 1; i >= 0; i--)
                *dst++ = *src++;
        }

        a5s->field_2E = a2s->field_2E;  /* 0x2E */
        a5s->numTeamsInStage = a2s->numTeams;  /* 0x4E = numTeams from a2 */
        LeaguePhase_StageStart();       /* (a world's league phase: its draw, include/league_phase.h) */
        States_StageStart();            /* (a world's state championship: its calendar, states.c) */
    } else {
        /* Cup path — init DIY cup, then fill from file buffer */
        InitDIYCup();

        a4s->hasGroups = 1;  /* 0x48 */

        /* Copy match/score fields */
        a4s->matchStarted = a2s->matchStarted;  /* 0x44 */
        a4s->careerTeamInvolved = a2s->careerTeamInvolved;  /* 0x46 */

        /* Copy competition name */
        StringCopy((char *)(a2 + 4), (char *)(a4 + 4));

        a4s->numRounds = 1;  /* 0x5A */
        *(uint16_t *)&a4s->compSlot = *(uint16_t *)&a2s->compSlot;  /* 0x2C */

        /* Cup-specific fields from slot — write into cup roundLegs[0] (parent +0x66),
         * roundExtraTime[0] (+0x72), roundPenalties[0] (+0x7E). */
        {
            DIYCompetitionEx *a4Ex = (DIYCompetitionEx *)a4;
            a4s->numTeams = (int16_t)s->numTeams;
            a4Ex->matchData.cup.roundLegs[0]      = s->formatFlag16E;
            a4Ex->matchData.cup.roundExtraTime[0] = s->initConst170;
            a4Ex->matchData.cup.roundPenalties[0] = s->formatFlag172;
        }

        /* Copy team grid from diyFileBufferCopy.teamIds (a2+0x9A) into cupTeamIds (a4+0x24E). */
        {
            uint16_t *src = _diyFileBufferCopy.teamIds;
            uint16_t *dst = ((DIYCompetitionEx *)a4)->cupTeamIds;
            uint16_t count = (uint16_t)a2s->numTeams;
            for (int16_t i = (int16_t)count - 1; i >= 0; i--)
                *dst++ = *src++;
        }

        /* Shuffle teams and build comp team list */
        DIY_ShuffleTeamsAndBuildCompTeamList(a2, a3, a4, a5);
        States_KnockoutStart();         /* (a world's state championship: its fixed draw, states.c) */

        /* Start month */
        a4s->startMonth = (int8_t)s->progressionTable[0];

        /* Init cup bracket state */
        DIY_InitCupBracketState();

        /* Copy additional config fields */
        a4s->roundIterator = a2s->hasGroups;  /* 0x4C = 0x48 */
        a4s->avgSkill = a2s->avgSkill;          /* 0x30 */
        a4s->strengthTier = a2s->strengthTier;  /* 0x31 */
        a4s->pitchTypeOrSeason = a2s->pitchTypeOrSeason;  /* 0x34 */
        a4s->pitchType = a2s->pitchType;        /* 0x36 */
        a4s->startMonth = a2s->startMonth;      /* 0x38 */
        a4s->endMonth = a2s->endMonth;          /* 0x39 */
        a4s->substitutesCount = a2s->substitutesCount;  /* 0x3C */

        /* Cup bracket fields */
        a4s->playEachTeam = a2s->menuState;    /* 0x5E = 0x4A */
        ((DIYCompetitionEx *)a4)->minSubstitutes = (uint16_t)a2s->roundIterator;
        ((DIYCompetitionEx *)a4)->pointsForAWin = (uint16_t)a2s->numTeamsInStage;

        /* Copy progression month bytes into bracketScratch */
        {
            DIYCompetitionEx *a4Ex = (DIYCompetitionEx *)a4;
            uint8_t *src = s->progressionTable;
            uint8_t *dst = a4Ex->bracketScratch.progTable;
            uint16_t count = s->matchesPerSlot;
            a4Ex->bracketScratch.totalMatches = count;
            for (int16_t i = (int16_t)count - 1; i >= 0; i--)
                *dst++ = *src++;
        }

        a4s->field_2E = a2s->field_2E;  /* 0x2E */
        a4s->numTeamsInStage = a2s->numTeams;  /* 0x4E = numTeams from a2 */
    }
}

/* ================================================================
 * DIY_ResetAndLoadCurrentCompetitionSlot — reset competition state,
 * seed random, initialize team order, and load slot
 * ================================================================ */
__attribute__((used, externally_visible, optimize("no-tree-loop-distribute-patterns")))
void DIY_ResetAndLoadCurrentCompetitionSlot(void)
{
    /* Reseed random from current tick */
#ifdef DETERMINISTIC_MODE
    InitDeterministicMode();
#else
    _randomSeed = _currentTick;
    _newRandomSeedCopy = (uint8_t)(_currentTick >> 8);
#endif

    /* Clear flags in diyFileBufferCopy */
    {
        DIYCompetition *bufS = &_diyFileBufferCopy.header;
        bufS->currentRoundIndex = 0;         /* 0x58 */
        bufS->roundComplete = 0;     /* 0x54 */
        (&_diyCompetitionStart.base)->isActive = 0;
        (&_diyCompetitionStart.base)->isActive = 0;  /* twice in asm */
        bufS->matchStarted = 0;   /* 0x44 */
        bufS->careerTeamInvolved = 0;   /* 0x46 */
        bufS->resultCode = (int16_t)0xFFFF;  /* 0x3A */
        _diyFileBufferCopy.header.isActive = 1;
    }

    /* Initialize 64-byte sequential team order */
    {
        uint8_t *dst = _diyFileBufferCopy.teamIndexOrder;  /* 0x5A (relocated team-index list) */
        uint8_t val = 0;
        for (int16_t i = 63; i >= 0; i--)
            *dst++ = val++;
    }

    /* Load the competition slot */
    DIY_LoadCurrentCompetitionSlot();
}

/* ================================================================
 * DIY_InitCupFromTeamGridAndValidateTeams — initialize cup from
 * team grid, seed random, validate all teams loaded
 * ================================================================ */
__attribute__((used, externally_visible, optimize("no-tree-loop-distribute-patterns")))
void DIY_InitCupFromTeamGridAndValidateTeams(void)
{
    /* Reseed random from current tick */
#ifdef DETERMINISTIC_MODE
    InitDeterministicMode();
#else
    _randomSeed = _currentTick;
    _newRandomSeedCopy = (uint8_t)(_currentTick >> 8);
#endif

    DIYCompetitionEx *comp = &_diyCompetitionStart;
    uint8_t *a2 = (uint8_t *)comp;


    /* Clear various fields */
    comp->base.matchStarted = 0;    /* 0x44 */
    comp->base.careerTeamInvolved = 0;    /* 0x46 */
    comp->base.resultCode = (int16_t)0xFFFF;  /* 0x3A */
    comp->base.menuState = 0;           /* 0x4A */

    /* halfTeams = numTeams / 2 */
    uint16_t numTeams = (uint16_t)comp->base.numTeams;
    uint16_t half = numTeams >> 1;
    comp->base.matchPairsPerRound = (int16_t)half;     /* 0x50 */
    comp->base.totalMatchesInRound = (int16_t)half;   /* 0x52 */

    /* Clear more fields */
    comp->matchData.cup.currentMatchIndex = 0;
    comp->base.roundComplete = 0;     /* 0x54 */
    comp->base.currentRoundIndex = 0;         /* 0x58 */
    comp->base.competitionFinished = 0;     /* 0x56 */
    comp->matchData.cup.competitionFormat = 0;

    /* Set current round match count from table */
    uint16_t roundIdx = (uint16_t)comp->base.currentRoundIndex;
    comp->matchData.cup.roundFormat = comp->matchData.cup.roundLegs[roundIdx];

    /* Check for single-team round: if halfTeams==1 and matchCount!=2, clear matchCount */
    if (comp->base.matchPairsPerRound == 1) {
        if (comp->matchData.cup.roundFormat != 2) {
            comp->matchData.cup.roundFormat = 0;
        }
    }

    /* Clear more state */
    _diyCompetitionStart.bracketScratch.groupSectionFlag = 0;
    _diyCompetitionStart.bracketScratch.secondLegCounter = 0;
    _diyCompetitionStart.bracketScratch.curMonthIdx = 0;
    _diyCompetitionStart.bracketScratch.matchCount = 0;

    /* Initialize 64-byte sequential team order in teamGridPairings */
    {
        uint8_t *dst = comp->teamGridPairings;
        uint8_t val = 0;
        for (int16_t i = 63; i >= 0; i--)
            *dst++ = val++;
    }

    /* Initialize 32-byte zero array at 0x8A (cup result flags) */
    {
        uint8_t val = 0;
        uint8_t *dst = _diyCompetitionStart.matchData.cup.cupRoundResults;
        for (int16_t i = 31; i >= 0; i--)
            *dst++ = val;
    }

    /* Set random phase from start month */
    comp->base.viewRandomPhase = (uint8_t)comp->base.startMonth;
    _viewRandomPhase = comp->base.viewRandomPhase;

    /* Count missing teams */
    comp->base.roundIterator = 0;  /* 0x4C */
    uint8_t *orderList = comp->teamGridPairings;
    uint16_t *teamGrid = comp->cupTeamIds;

    for (int16_t i = (int16_t)numTeams - 1; i >= 0; i--) {
        uint16_t idx = (uint8_t)*orderList++;
        /* teamGrid (cupTeamIds) is BE-packed per 295c9f3. */
        uint16_t teamNum = BE_READ_U16(&teamGrid[idx]);
        TeamFileEx *teamPtr = VerifyTeamLoaded(teamNum);
        if (teamPtr->team.teamControls != 1) {
            comp->base.roundIterator += 1;
        }
    }

    /* Shuffle team grid pairs */
    DIY_ShuffleTeamGridPairs();
}

/* ================================================================
 * SelectDiy* menu callbacks (Chunk 108)
 * Set diySelected to the chosen competition type, then exit menu.
 * Asm: SelectDiyLeagueMenu, SelectDiyCupMenu, SelectDiyTournamentMenu,
 *      SelectDiyExitMenu
 * ================================================================ */
__attribute__((used, externally_visible))
void SelectDiyLeagueMenu(void)
{
    _diySelected = 0;
    SetExitMenuFlag();
}

__attribute__((used, externally_visible))
void SelectDiyCupMenu(void)
{
    _diySelected = 1;
    SetExitMenuFlag();
}

__attribute__((used, externally_visible))
void SelectDiyTournamentMenu(void)
{
    _diySelected = 2;
    SetExitMenuFlag();
}

__attribute__((used, externally_visible))
void SelectDiyExitMenu(void)
{
    _diySelected = 0xFFFF;
    SetExitMenuFlag();
}

/* ================================================================
 * Chunk 116: OpenDiy* + ShowDiyCompetitionForSource
 * ================================================================ */

/* ShowDiyCompetitionForSource — loads competition state from buffer,
 * shows the appropriate menu based on type (league=0, cup=1, tournament=else),
 * then stores state back. (SWOS2.s line 59179) */
__attribute__((used, externally_visible))
void ShowDiyCompetitionForSource(uint8_t *header)
{
    Career_LoadCompetitionSlotStateFromBuffer(header);
    uint16_t type = *(uint16_t *)header;

    if (type == 0) {
        ShowDiyLeaguesTournamentMenu(1, 1, 0);
    } else if (type == 1) {
        ShowDIYCupMenuWithParams(1, 1, 0);
    } else {
        DIY_EditCompetitionSlot(1, 1, 0);
    }

    Career_StoreCompetitionSlotStateToBuffer(header);
}

/* OpenDiyFromFile — open DIY from competitionFileBuffer (SWOS2.s line 59155) */
__attribute__((used, externally_visible))
void OpenDiyFromFile(void)
{
    ShowDiyCompetitionForSource((uint8_t *)&_primaryCompetitionBuf);
}

/* OpenDiyPreset1 — open DIY from competitionContext (SWOS2.s line 59161) */
__attribute__((used, externally_visible))
void OpenDiyPreset1(void)
{
    ShowDiyCompetitionForSource((uint8_t *)&_competitionContextBuf);
}

/* OpenDiyPreset2 — open DIY from tertiaryCompetitionContext (SWOS2.s line 59167) */
__attribute__((used, externally_visible))
void OpenDiyPreset2(void)
{
    ShowDiyCompetitionForSource((uint8_t *)&_tertiaryCompetitionContextBuf);
}

/* OpenDiyPreset3 — open DIY from euroCupsCompetitionContext (SWOS2.s line 59173) */
__attribute__((used, externally_visible))
void OpenDiyPreset3(void)
{
    ShowDiyCompetitionForSource((uint8_t *)&_euroCupsCompetitionContextBuf);
}

/* ================================================================
 * Chunk 120: DIY Design Menu functions
 * ================================================================ */

extern MenuEntry _menuEntries[];
extern uint16_t _diyLeagueLookOnly;
extern uint16_t _diyLeagueSelectTeams;
extern uint8_t _designDiyLeagueMenu[];
extern uint16_t _diyCupLookOnly;
extern uint16_t _diyCupSelectTeams;
extern uint8_t _designDiyCupMenu[];
extern uint16_t _diyTournamentLookOnly;

#ifdef SWOS_SDL_BUILD
/* Native rules templates use TEXT_NO_PTR placeholders. Read-only career
 * viewers can write their labels in onInit AND onReturn (fresh unpack).
 * Same owned buffers for league/cup/tournament; never dereference -1. */
static void native_rules_bind_text(void)
{
    extern uint8_t _currentMenu[];
    static uint8_t labels[93][256];
    const Menu *menu=(const Menu *)_currentMenu;
    unsigned fixed=0u;
    for(unsigned i=0;i<menu->numEntries && i<93u;++i) {
        MenuEntry *e=&_menuEntries[i];
        if(e->content==ENTRY_STRING &&
           (e->fg==(uintptr_t)0xffffffffu || e->fg==(uintptr_t)-1)) {
            e->fg=(uintptr_t)labels[i];
            labels[i][0]=0u;
            ++fixed;
        }
    }
    if(fixed)fprintf(stderr,"[og-rules] readonly sentinel labels rebound=%u\n",fixed);
}
#endif
extern uint16_t _diyTournamentSelectTeams;
extern uint8_t _designDiyTournamentMenu[];
extern uint8_t _aSelect0Teams[];   /* "SELECT %0 TEAMS" */

extern void PrintFormatted(const uint8_t *fmt, uint8_t *out,
                     uint16_t n0, uint16_t n1, uint16_t n2, uint16_t n3,
                     uint16_t n4, uint16_t n5, uint16_t n6,
                     const uint8_t *strA, const uint8_t *strB, const uint8_t *strC);

/* ShowDesignDIYLeagueMenu — save, init defaults, show league design menu (SWOS2.s line 40734) */
__attribute__((used, externally_visible))
void ShowDesignDIYLeagueMenu(void)
{
    SaveDIYLeague();
    DIY_InitCompetitionDefaults();
    _diyLeagueLookOnly = 0;
    _diyLeagueSelectTeams = 0;
    ShowMenu(_designDiyLeagueMenu);
}

/* ShowLeagueInfo — view-only league design menu (SWOS2.s line 40744) */
__attribute__((used, externally_visible))
void ShowLeagueInfo(void)
{
#ifdef SWOS_SDL_BUILD
    if(ce_rules_open_board())return;
#endif
    _diyLeagueLookOnly = 1;
    _diyLeagueSelectTeams = 0;
    ShowMenu(_designDiyLeagueMenu);
}

/* DesignDIYLeagueOK — set select teams flag, activate league menu (SWOS2.s line 41488) */
__attribute__((used, externally_visible))
void DesignDIYLeagueOK(void)
{
    _diyLeagueSelectTeams = 1;
    ActivateMenu(_designDiyLeagueMenu);
}

/* SetNumberOfTeamsToSelect — format "SELECT N TEAMS" for league design (SWOS2.s line 41698) */
__attribute__((used, externally_visible))
void SetNumberOfTeamsToSelect(void)
{
    uint8_t *str = (uint8_t *)_menuEntries[23].fg;
    uint16_t numTeams = *(uint16_t *)&_diyCompetitionStart.base.numTeams;
    PrintFormatted(tr_fmt(_aSelect0Teams), str, numTeams, 0, 0, 0, 0, 0, 0, 0, 0, 0);
}

/* ShowDesignDIYCupMenu — copy buffer, init cup, show cup design menu (SWOS2.s line 43355) */
__attribute__((used, externally_visible))
void ShowDesignDIYCupMenu(void)
{
    DIY_CopyCompetitionFileBufferToCompetitionStart();
    InitDIYCup();
    _diyCupLookOnly = 0;
    _diyCupSelectTeams = 0;
    ShowMenu(_designDiyCupMenu);
}

/* ShowCupInfo — view-only cup design menu (SWOS2.s line 43365) */
__attribute__((used, externally_visible))
void ShowCupInfo(void)
{
#ifdef SWOS_SDL_BUILD
    if(ce_rules_open_board())return;
#endif
    _diyCupLookOnly = 1;
    _diyCupSelectTeams = 0;
    ShowMenu(_designDiyCupMenu);
}

/* DesignDIYCupOK — set select teams flag, activate cup menu (SWOS2.s line 44818) */
__attribute__((used, externally_visible))
void DesignDIYCupOK(void)
{
    _diyCupSelectTeams = 1;
    ActivateMenu(_designDiyCupMenu);
}

/* DesignDIYCup_UpdateMinSubstitutesAndPointsStrings — format min subs + points (SWOS2.s line 44971) */
__attribute__((used, externally_visible))
void DesignDIYCup_UpdateMinSubstitutesAndPointsStrings(void)
{
    Int2Ascii(_diyCompetitionStart.minSubstitutes, (uint8_t *)_menuEntries[13].fg);
    Int2Ascii(_diyCompetitionStart.pointsForAWin, (uint8_t *)_menuEntries[15].fg);
}

/* DesignDIYCup_UpdateSelectTeamsPrompt — format "SELECT N TEAMS" for cup (SWOS2.s line 45065) */
__attribute__((used, externally_visible))
void DesignDIYCup_UpdateSelectTeamsPrompt(void)
{
    uint8_t *str = (uint8_t *)_menuEntries[51].fg;
    uint16_t numTeams = *(uint16_t *)&_diyCompetitionStart.base.numTeams;
    PrintFormatted(tr_fmt(_aSelect0Teams), str, numTeams, 0, 0, 0, 0, 0, 0, 0, 0, 0);
}

/* ShowDesignDIYTournamentMenu — save, init tournament, show menu (SWOS2.s line 47530) */
__attribute__((used, externally_visible))
void ShowDesignDIYTournamentMenu(void)
{
    SaveDIYTournament();
    InitDIYTournament();
    _diyTournamentLookOnly = 0;
    _diyTournamentSelectTeams = 0;
    ShowMenu(_designDiyTournamentMenu);
}

/* ShowTournamentInfo — view-only tournament design menu (SWOS2.s line 47540) */
__attribute__((used, externally_visible))
void ShowTournamentInfo(void)
{
#ifdef SWOS_SDL_BUILD
    if(ce_rules_open_board())return;
#endif
    _diyTournamentLookOnly = 1;
    _diyTournamentSelectTeams = 0;
    ShowMenu(_designDiyTournamentMenu);
}

/* DesignDIYTournamentOK — set select teams flag, activate tournament menu (SWOS2.s line 49923) */
__attribute__((used, externally_visible))
void DesignDIYTournamentOK(void)
{
    _diyTournamentSelectTeams = 1;
    ActivateMenu(_designDiyTournamentMenu);
}

/* DesignDIYTournament_UpdateTwoNumericFieldsText — format two fields (SWOS2.s line 50063) */
__attribute__((used, externally_visible))
void DesignDIYTournament_UpdateTwoNumericFieldsText(void)
{
    DIYCompetition *buf = &_diyFileBufferCopy.header;
    Int2Ascii((uint16_t)buf->roundIterator,    (uint8_t *)_menuEntries[11].fg);
    Int2Ascii((uint16_t)buf->numTeamsInStage,  (uint8_t *)_menuEntries[13].fg);
}

/* DesignDIYTournament_UpdateSelectTeamsPrompt — format "SELECT N TEAMS" for tournament (SWOS2.s line 50192) */
__attribute__((used, externally_visible))
void DesignDIYTournament_UpdateSelectTeamsPrompt(void)
{
    DIYCompetition *buf = &_diyFileBufferCopy.header;
    uint8_t *str = (uint8_t *)_menuEntries[92].fg;
    PrintFormatted(tr_fmt(_aSelect0Teams), str, (uint16_t)buf->numTeams, 0, 0, 0, 0, 0, 0, 0, 0, 0);
}

/* ==========================================================================
 * Chunk 126 — DesignDIYLeague Change Callbacks
 * ========================================================================== */

extern uint16_t _diyLeagueStartingMonth;
extern uint16_t _diyLeagueEndingMonth;
extern uint8_t  _aX0[];             /* "X %0" */
/* DesignDIYLeagueFinish now ported — call C version directly */

/* DesignDIYLeagueInit — init league design menu (SWOS2.s line 41323)
 * Falls through to DesignDIYLeagueFinish in original asm. */
__attribute__((used, externally_visible))
void DesignDIYLeagueInit(void)
{
#ifdef SWOS_SDL_BUILD
    if(s_ceBasicRulesActive){ce_basic_rules_render();return;}
#endif
    if (_diyLeagueSelectTeams != 0)
        SetNumberOfTeamsToSelect();
    DesignDIYLeagueFinish();
}

/* DesignDIYLeagueSetName — input text for league name (SWOS2.s line 41484) */
__attribute__((used, externally_visible))
void DesignDIYLeagueSetName(MenuEntry *entry)
{
    InputText(25, (uint8_t *)entry);
}

/* DesignDIYLeagueChangePitchType — cycle pitch type (SWOS2.s line 41557) */
__attribute__((used, externally_visible))
void DesignDIYLeagueChangePitchType(MenuEntry *entry)
{
    uint16_t *pitchTypeField = (uint16_t *)&_diyCompetitionStart.base.pitchType;
    *pitchTypeField += 1;
    if (*pitchTypeField == 7)
        *pitchTypeField = 0xFFFF;
    CallDrawMenuItem(entry);
}

/* DesignDIYLeagueChangeStartMonth — cycle start month (SWOS2.s line 41567) */
__attribute__((used, externally_visible))
void DesignDIYLeagueChangeStartMonth(MenuEntry *entry)
{
    uint8_t *monthByte = (uint8_t *)&_diyCompetitionStart.base.startMonth; /* DIYLEAGUE_STARTINGMONTH */
    *monthByte += 8;
    uint8_t val = *monthByte;
    if (val == 96) {
        *monthByte = 0;
        val = 0;
    }
    _diyLeagueStartingMonth = (uint16_t)val / 8;
    CallDrawMenuItem(entry);
}

/* DesignDIYLeagueChangeEndMonth — cycle end month (SWOS2.s line 41583) */
__attribute__((used, externally_visible))
void DesignDIYLeagueChangeEndMonth(MenuEntry *entry)
{
    uint8_t *monthByte = (uint8_t *)&_diyCompetitionStart.base.endMonth; /* DIYLEAGUE_ENDINGMONTH */
    *monthByte += 8;
    uint8_t val = *monthByte;
    if (val == 96) {
        *monthByte = 0;
        val = 0;
    }
    _diyLeagueEndingMonth = (uint16_t)val / 8;
    CallDrawMenuItem(entry);
}

/* DesignDIYLeagueChangeNumberOfTeams — cycle num teams 2-24 (SWOS2.s line 41599) */
__attribute__((used, externally_visible))
void DesignDIYLeagueChangeNumberOfTeams(MenuEntry *entry)
{
    uint16_t *numTeams = (uint16_t *)&_diyCompetitionStart.base.numTeams;
    *numTeams += 1;
    if (*numTeams >= 25)
        *numTeams = 2;
    entry->fgWord = *numTeams;  /* write number to entry's fg union */
    CallDrawMenuItem(entry);
}

/* SetPlayEachTeamString — format "X N" string into entry (SWOS2.s line 41622) */
__attribute__((used, externally_visible))
void SetPlayEachTeamString(MenuEntry *entry)
{
    uint16_t playEach = *(uint16_t *)&_diyCompetitionStart.base.playEachTeam;
    uint8_t *out = (uint8_t *)entry->fg;
    PrintFormatted(_aX0, out, playEach, 0, 0, 0, 0, 0, 0, 0, 0, 0);
}

/* DesignDIYLeagueChangePlayEachTeam — cycle play each team 1-10 (SWOS2.s line 41611) */
__attribute__((used, externally_visible))
void DesignDIYLeagueChangePlayEachTeam(MenuEntry *entry)
{
    uint16_t *playEach = (uint16_t *)&_diyCompetitionStart.base.playEachTeam;
    *playEach += 1;
    if (*playEach == 11)
        *playEach = 1;
    SetPlayEachTeamString(entry);
    CallDrawMenuItem(entry);
}

/* DesignDIYLeagueChangeNumPointsForWin — toggle 2/3 points (SWOS2.s line 41631) */
__attribute__((used, externally_visible))
void DesignDIYLeagueChangeNumPointsForWin(MenuEntry *entry)
{
    uint16_t *pts = &_diyCompetitionStart.pointsForAWin;
    *pts ^= 1;
    entry->fgWord = *pts;
    CallDrawMenuItem(entry);
}

/* ConvertMinMaxSubstitutesNumbers — format min/max substitutes into menu strings (SWOS2.s line 41638) */
__attribute__((used, externally_visible))
void ConvertMinMaxSubstitutesNumbers(void)
{
    uint8_t *minStr = (uint8_t *)_menuEntries[16].fg;
    Int2Ascii(_diyCompetitionStart.matchData.league.leagueMinSubstitutes, minStr);
    uint8_t *maxStr = (uint8_t *)_menuEntries[17].fg;
    Int2Ascii(_diyCompetitionStart.matchData.league.leagueMaxSubstitutes, maxStr);
}

/* DesignDIYLeagueChangeMinSubstitutes — cycle min subs 1..max (SWOS2.s line 41651) */
__attribute__((used, externally_visible))
void DesignDIYLeagueChangeMinSubstitutes(MenuEntry *entry)
{
    if (_diyCompetitionStart.matchData.league.leagueMaxSubstitutes == 0)
        return;
    _diyCompetitionStart.matchData.league.leagueMinSubstitutes += 1;
    if (_diyCompetitionStart.matchData.league.leagueMinSubstitutes > _diyCompetitionStart.matchData.league.leagueMaxSubstitutes)
        _diyCompetitionStart.matchData.league.leagueMinSubstitutes = 1;
    ConvertMinMaxSubstitutesNumbers();
    CallDrawMenuItem(entry);
}

/* DesignDIYLeagueChangeMaxSubstitutes — cycle max subs 0-5, adjust min (SWOS2.s line 41666) */
__attribute__((used, externally_visible))
void DesignDIYLeagueChangeMaxSubstitutes(MenuEntry *entry)
{
    _diyCompetitionStart.matchData.league.leagueMaxSubstitutes += 1;
    if (_diyCompetitionStart.matchData.league.leagueMaxSubstitutes > 5) {
        _diyCompetitionStart.matchData.league.leagueMaxSubstitutes = 0;
        _diyCompetitionStart.matchData.league.leagueMinSubstitutes = 0;
    }
    if (_diyCompetitionStart.matchData.league.leagueMaxSubstitutes == 1)
        _diyCompetitionStart.matchData.league.leagueMinSubstitutes = 1;
    ConvertMinMaxSubstitutesNumbers();
    CallDrawMenuItem(entry);
    CallDrawMenuItem(&_menuEntries[16]);  /* also redraw min substitutes entry */
}

/* ==========================================================================
 * Chunk 127 — DesignDIYCup Callbacks & Helpers (18 functions)
 * ========================================================================== */

extern uint16_t _pitchType;
extern uint16_t _diyCupPitchTypeOrSeasonSelection;
extern uint16_t _diyCupStartMonthIndex;
extern uint16_t _diyCupEndMonthIndex;
/* DesignDIYCupOnDraw now ported to C in Chunk 130 — call DesignDIYCupOnDraw directly */

/* Static helper: compute round word offset from menu entry ordinal.
 * Replaces asm DesignDIYCup_GetRoundIndexFromMenuEntry which returned d1 and a0. */
static uint16_t getCupRoundWordOffset(MenuEntry *entry)
{
    int16_t d0 = (int16_t)(entry->ordinal - 0x12);
    int32_t d0l = d0;  /* ext.l */
    uint16_t roundIdx = (uint16_t)((uint32_t)d0l / 5);
    return roundIdx * 2;  /* lsl.w #1 */
}

/* DesignDIYCup_UpdateStartEndMonthIndices — compute month indices from byte fields (SWOS2.s line 44688) */
__attribute__((used, externally_visible))
void DesignDIYCup_UpdateStartEndMonthIndices(void)
{
    uint8_t d0 = (uint8_t)_diyCompetitionStart.base.startMonth;  /* DIYCOMPETITION_STARTMONTH (0x38) */
    if (d0 >= 96)
        d0 -= 96;
    _diyCupStartMonthIndex = (uint16_t)d0 / 8;

    d0 = (uint8_t)_diyCompetitionStart.base.endMonth;  /* DIYCOMPETITION_ENDMONTH (0x39) */
    if (d0 >= 0x60)
        d0 -= 0x60;
    _diyCupEndMonthIndex = (uint16_t)d0 / 8;

    DesignDIYCup_UpdateMinSubstitutesAndPointsStrings();
}

/* DesignDIYCup_UpdatePitchTypeOrSeasonSelectionVisibility — toggle seasonal/pitch UI (SWOS2.s line 44776) */
__attribute__((used, externally_visible))
void DesignDIYCup_UpdatePitchTypeOrSeasonSelectionVisibility(void)
{
    _diyCupPitchTypeOrSeasonSelection = *(uint16_t *)&_diyCompetitionStart.base.pitchTypeOrSeason;

    if (_gameType == 2 || _gameType == 3 || _gameType == 4)
        _diyCupPitchTypeOrSeasonSelection = 1;

    if (_diyCupPitchTypeOrSeasonSelection == 0) {
        /* Not seasonal: hide entries 5,6,7, show entry 4 */
        _menuEntries[5].isInvisible = 1;
        _menuEntries[6].isInvisible = 1;
        _menuEntries[7].isInvisible = 1;
        _menuEntries[4].isInvisible = 0;
    } else {
        /* Seasonal: hide entry 4, show entries 5,6,7 */
        _menuEntries[4].isInvisible = 1;
        _menuEntries[5].isInvisible = 0;
        _menuEntries[6].isInvisible = 0;
        _menuEntries[7].isInvisible = 0;
    }
}

/* DesignDIYCup_SetupTeamsSelectionUI — grey out editable entries for teams selection (SWOS2.s line 44711) */
__attribute__((used, externally_visible))
void DesignDIYCup_SetupTeamsSelectionUI(void)
{
    MenuEntry *e = &_menuEntries[2];
    for (int16_t i = 0x2D; i >= 0; i--) {
        if (e->background == 2) {  /* ENTRY_FRAME_AND_BACK_COLOR */
            uint16_t bgColor = e->bgColor;
            if ((bgColor & 0xF) != 0) {
                e->bgColor = (bgColor & 0xFFF0) | 9;  /* PINK_TO_BROWN_9 */
                e->isDisabled = 1;
            }
        }
        e++;
    }
    _menuEntries[2].isInvisible = 1;
    _menuEntries[0].isInvisible = 1;
    _menuEntries[1].isInvisible = 0;
}

/* DesignDIYCupReinit — reinitialize cup design menu state (SWOS2.s line 44632) */
__attribute__((used, externally_visible))
void DesignDIYCupReinit(void)
{
#ifdef SWOS_SDL_BUILD
    if(_diyCupLookOnly && _gameType==4u)native_rules_bind_text();
#endif
    if (_pitchType != 0xFFFE) {  /* SEASONAL = 65534 = 0xFFFE */
        /* Non-seasonal: clear pitchTypeOrSeason, copy global pitchType */
        *(uint16_t *)&_diyCompetitionStart.base.pitchTypeOrSeason = 0;
        *(uint16_t *)&_diyCompetitionStart.base.pitchType = _pitchType;

        /* Grey out entry[3] */
        _menuEntries[3].bgColor = (_menuEntries[3].bgColor & 0xFFF0) | 9;  /* PINK_TO_BROWN_9 */
        _menuEntries[3].isDisabled = 1;

        /* Grey out entry[4] */
        _menuEntries[4].bgColor = (_menuEntries[4].bgColor & 0xFFF0) | 9;
        _menuEntries[4].isDisabled = 1;
    }

    DesignDIYCup_UpdatePitchTypeOrSeasonSelectionVisibility();
    DesignDIYCup_UpdateStartEndMonthIndices();

    if (_diyCupLookOnly != 0) {
        /* Look-only mode */
        DesignDIYCup_SetupTeamsSelectionUI();
        _menuEntries[48].isInvisible = 1;
        _menuEntries[49].isInvisible = 1;
        _menuEntries[51].isInvisible = 1;

        /* Color entries for current round */
        uint16_t val = (uint16_t)(&_diyCompetitionStart.base)->currentRoundIndex;
        uint16_t startIdx = val * 5 + 0x12;
        MenuEntry *e = CalcMenuEntryAddress(startIdx);
        for (int16_t i = 4; i >= 0; i--) {
            e->bgColor = (e->bgColor & 0xFFF0) | 0xB;
            e++;
        }
        SetCurrentEntry(0x32);
    } else if (_diyCupSelectTeams != 0) {
        /* Select teams mode */
        DesignDIYCup_SetupTeamsSelectionUI();
        _menuEntries[49].isInvisible = 1;
        SetCurrentEntry(0x30);
    } else {
        /* Normal edit mode */
        _menuEntries[48].isInvisible = 1;
        _menuEntries[49].isInvisible = 0;
        _menuEntries[51].isInvisible = 1;
    }
}

/* DesignDIYCupInit — init cup design menu (SWOS2.s line 44623)
 * Falls through to DesignDIYCupReinit in original asm. */
__attribute__((used, externally_visible))
void DesignDIYCupInit(void)
{
    if (_diyCupSelectTeams != 0)
        DesignDIYCup_UpdateSelectTeamsPrompt();
    DesignDIYCupReinit();
}

/* DesignDIYCupOnSelect2 — input text for cup name (SWOS2.s line 44741) */
__attribute__((used, externally_visible))
void DesignDIYCupOnSelect2(MenuEntry *entry)
{
    InputText(0x19, (uint8_t *)entry);
}

/* DesignDIYCupOnSelect3 — toggle pitch type / season selection (SWOS2.s line 44805) */
__attribute__((used, externally_visible))
void DesignDIYCupOnSelect3(MenuEntry *entry)
{
    (void)entry;
    *(uint16_t *)&_diyCompetitionStart.base.pitchTypeOrSeason ^= 1;
    DesignDIYCup_UpdatePitchTypeOrSeasonSelectionVisibility();
    CallDrawMultipleItems(5, &_menuEntries[3]);
}

/* DesignDIYCupOnSelect4 — cycle pitch type 0-6, wraps to 0xFFFF (SWOS2.s line 44815) */
__attribute__((used, externally_visible))
void DesignDIYCupOnSelect4(MenuEntry *entry)
{
    uint16_t *pt = (uint16_t *)&_diyCompetitionStart.base.pitchType;
    *pt += 1;
    if (*pt == 7)
        *pt = 0xFFFF;
    CallDrawMenuItem(entry);
}

/* DesignDIYCupOnSelect5 — cycle start month (SWOS2.s line 44825) */
__attribute__((used, externally_visible))
void DesignDIYCupOnSelect5(MenuEntry *entry)
{
    uint8_t *monthByte = (uint8_t *)&_diyCompetitionStart.base.startMonth;
    *monthByte += 8;
    uint8_t val = *monthByte;
    if (val == 0x60) {
        *monthByte = 0;
        val = 0;
    }
    _diyCupStartMonthIndex = (uint16_t)val / 8;
    CallDrawMenuItem(entry);
}

/* DesignDIYCupOnSelect7 — cycle end month (SWOS2.s line 44841) */
__attribute__((used, externally_visible))
void DesignDIYCupOnSelect7(MenuEntry *entry)
{
    uint8_t *monthByte = (uint8_t *)&_diyCompetitionStart.base.endMonth;
    *monthByte += 8;
    uint8_t val = *monthByte;
    if (val == 0x60) {
        *monthByte = 0;
        val = 0;
    }
    _diyCupEndMonthIndex = (uint16_t)val / 8;
    CallDrawMenuItem(entry);
}

/* DesignDIYCupOnSelect9 — cycle play-each-team count 0-2 (SWOS2.s line 44857) */
__attribute__((used, externally_visible))
void DesignDIYCupOnSelect9(MenuEntry *entry)
{

    _diyCompetitionStart.base.playEachTeam += 1;
    if ((uint16_t)_diyCompetitionStart.base.playEachTeam >= 3)
        _diyCompetitionStart.base.playEachTeam = 0;
    DesignDIYCupOnDraw();
    CallDrawMenuItem(entry);
}

/* DesignDIYCupOnSelect11 — cycle number of rounds 1-6 (SWOS2.s line 44869) */
__attribute__((used, externally_visible))
void DesignDIYCupOnSelect11(MenuEntry *entry)
{
    (void)entry;

    _diyCompetitionStart.base.numRounds += 1;
    if ((uint16_t)_diyCompetitionStart.base.numRounds >= 7)
        _diyCompetitionStart.base.numRounds = 1;
    uint16_t r = (uint16_t)_diyCompetitionStart.base.numRounds;
    _diyCompetitionStart.base.numTeams = (int16_t)(1 << r);
    DesignDIYCupOnDraw();
    DrawMenu();
}

/* DesignDIYCupOnSelect13 — cycle min substitutes (SWOS2.s line 44889) */
__attribute__((used, externally_visible))
void DesignDIYCupOnSelect13(MenuEntry *entry)
{
    uint16_t points = _diyCompetitionStart.pointsForAWin;
    if (points == 0)
        return;
    _diyCompetitionStart.minSubstitutes += 1;
    if (_diyCompetitionStart.minSubstitutes > points)
        _diyCompetitionStart.minSubstitutes = 1;
    DesignDIYCup_UpdateMinSubstitutesAndPointsStrings();
    CallDrawMenuItem(entry);
}

/* DesignDIYCupOnSelect15 — cycle points for a win 0-5 (SWOS2.s line 44904) */
__attribute__((used, externally_visible))
void DesignDIYCupOnSelect15(MenuEntry *entry)
{
    uint16_t *pts = &_diyCompetitionStart.pointsForAWin;
    *pts += 1;
    if (*pts > 5) {
        *pts = 0;
        _diyCompetitionStart.minSubstitutes = 0;
    }
    if (*pts == 1)
        _diyCompetitionStart.minSubstitutes = 1;
    DesignDIYCup_UpdateMinSubstitutesAndPointsStrings();
    CallDrawMenuItem(entry);
    CallDrawMenuItem(&_menuEntries[13]);  /* also redraw min substitutes entry */
}

/* DesignDIYCupOnSelect20 — XOR round type (SWOS2.s line 44923) */
__attribute__((used, externally_visible))
void DesignDIYCupOnSelect20(MenuEntry *entry)
{
    uint16_t wordOff = getCupRoundWordOffset(entry);
    _diyCompetitionStart.matchData.cup.roundLegs[wordOff >> 1] ^= 3;
    DesignDIYCupOnDraw();
    CallDrawMenuItem(entry);
    CallDrawMultipleItems(2, &_menuEntries[8]);
}

/* DesignDIYCupOnSelect21 — cycle qualifiers per round 0-2 (SWOS2.s line 44934) */
__attribute__((used, externally_visible))
void DesignDIYCupOnSelect21(MenuEntry *entry)
{
    uint16_t round = getCupRoundWordOffset(entry) >> 1;
    /* asm: $72(a0,d1.w), a0=diyCompetitionStart, d1=round*2 -> parent 0x72 =
     * matchData.cup.roundExtraTime[round] (DIY-cup design "qualifiers per round").
     * Typed access auto-corrects the 64-bit namePtr-growth shift. */
    uint16_t *field = &_diyCompetitionStart.matchData.cup.roundExtraTime[round];
    *field += 1;
    if (*field == 3)
        *field = 0;
    DesignDIYCupOnDraw();
    CallDrawMenuItem(entry);
}

/* DesignDIYCupOnSelect22 — cycle byes per round 0-2 (SWOS2.s line 44946) */
__attribute__((used, externally_visible))
void DesignDIYCupOnSelect22(MenuEntry *entry)
{
    uint16_t round = getCupRoundWordOffset(entry) >> 1;
    /* asm: $7E(a0,d1.w), a0=diyCompetitionStart, d1=round*2 -> parent 0x7E =
     * matchData.cup.roundPenalties[round] (DIY-cup design "byes per round").
     * Typed access auto-corrects the 64-bit namePtr-growth shift. */
    uint16_t *field = &_diyCompetitionStart.matchData.cup.roundPenalties[round];
    *field += 1;
    if (*field == 3)
        *field = 0;
    DesignDIYCupOnDraw();
    CallDrawMenuItem(entry);
}

/* ==========================================================================
 * Chunk 128 — DesignDIYTournament Callbacks & Helpers (17+1s functions)
 * ========================================================================== */

extern uint16_t _diyTournamentUseSeasonalPitchEffective;
extern uint16_t _diyTournamentStartMonthPage;
extern uint16_t _diyTournamentEndMonthPage;
/* DesignDIYTournamentOnDraw now ported to C in Chunk 129 — call DesignDIYTournamentOnDraw directly */

/* Static helper: get tournament stage block pointer from menu entry ordinal.
 * Replaces asm DesignDIYTournament_GetStageBlockFromMenuEntry (returns a3).
 * Side effect: writes stageIndex to diyFileBufferCopy[0x54]. */
static uint8_t *getTournamentStageBlock(MenuEntry *entry)
{
    int16_t d0 = (int16_t)(entry->ordinal - 0x11);
    int32_t d0l = d0;  /* ext.l */
    uint16_t stageIdx = (uint16_t)((uint32_t)d0l / 0xC);
    _diyFileBufferCopy.header.roundComplete = (int16_t)stageIdx;
    uint16_t offset = stageIdx * 0x76;
    return (uint8_t *)&_diyFileBufferCopy + offset;
}

/* Static helper: get the typed DIYTournamentSlot record for the entry's
 * stage. The stage-block byte offset has the slot record embedded at
 * +0x15A, so this just composes the two helpers. */
static DIYTournamentSlot *getTournamentSlotRecord(MenuEntry *entry)
{
    return (DIYTournamentSlot *)(getTournamentStageBlock(entry) + offsetof(DIYTournamentState, slots));
}

/* DesignDIYTournament_UpdateMonthPageIndices — compute month page indices (SWOS2.s line 49585) */
__attribute__((used, externally_visible))
void DesignDIYTournament_UpdateMonthPageIndices(void)
{
    uint8_t d0 = (uint8_t)_diyFileBufferCopy.header.startMonth;  /* DIYCOMPETITION_STARTMONTH (0x38) */
    if (d0 >= 0x60)
        d0 -= 0x60;
    _diyTournamentStartMonthPage = (uint16_t)d0 / 8;

    d0 = (uint8_t)_diyFileBufferCopy.header.endMonth;  /* DIYCOMPETITION_ENDMONTH (0x39) */
    if (d0 >= 0x60)
        d0 -= 0x60;
    _diyTournamentEndMonthPage = (uint16_t)d0 / 8;

    DesignDIYTournament_UpdateTwoNumericFieldsText();
}

/* DesignDIYTournament_ApplyInactiveMenuColors — grey out entries for teams selection (SWOS2.s line 49607) */
__attribute__((used, externally_visible))
void DesignDIYTournament_ApplyInactiveMenuColors(void)
{
    MenuEntry *e = &_menuEntries[2];
    for (int16_t i = 0x56; i >= 0; i--) {  /* 87 iterations */
        if (e->background == 2) {
            uint16_t bgColor = e->bgColor;
            if ((bgColor & 0xF) != 0) {
                e->bgColor = (bgColor & 0xFFF0) | 9;  /* PINK_TO_BROWN_9 */
                e->isDisabled = 1;
            }
        }
        e++;
    }
    _menuEntries[2].isInvisible = 1;
    _menuEntries[0].isInvisible = 1;
    _menuEntries[1].isInvisible = 0;
}

/* DesignDIYTournament_UpdatePitchTypeSeasonalUI — toggle seasonal/pitch visibility (SWOS2.s line 49675) */
__attribute__((used, externally_visible))
void DesignDIYTournament_UpdatePitchTypeSeasonalUI(void)
{
    DIYCompetition *buf = &_diyFileBufferCopy.header;
    _diyTournamentUseSeasonalPitchEffective = (uint16_t)buf->pitchTypeOrSeason;

    if (_gameType == 2 || _gameType == 3 || _gameType == 4)
        _diyTournamentUseSeasonalPitchEffective = 1;

    if (_diyTournamentUseSeasonalPitchEffective == 0) {
        /* Not seasonal: hide entries 5,6,7, show entry 4 */
        _menuEntries[5].isInvisible = 1;
        _menuEntries[6].isInvisible = 1;
        _menuEntries[7].isInvisible = 1;
        _menuEntries[4].isInvisible = 0;
    } else {
        /* Seasonal: hide entry 4, show entries 5,6,7 */
        _menuEntries[4].isInvisible = 1;
        _menuEntries[5].isInvisible = 0;
        _menuEntries[6].isInvisible = 0;
        _menuEntries[7].isInvisible = 0;
    }
}

/* DesignDIYTournamentReinit — reinitialize tournament design menu state (SWOS2.s line 49522) */
__attribute__((used, externally_visible))
void DesignDIYTournamentReinit(void)
{
#ifdef SWOS_SDL_BUILD
    if(_diyTournamentLookOnly && _gameType==4u)native_rules_bind_text();
#endif
    DIYCompetition *buf = &_diyFileBufferCopy.header;
    if (_pitchType != 0xFFFE) {  /* SEASONAL */
        buf->pitchTypeOrSeason = 0;
        buf->pitchType         = (int16_t)_pitchType;

        /* Grey out entry[3] */
        _menuEntries[3].bgColor = (_menuEntries[3].bgColor & 0xFFF0) | 9;
        _menuEntries[3].isDisabled = 1;

        /* Grey out entry[4] */
        _menuEntries[4].bgColor = (_menuEntries[4].bgColor & 0xFFF0) | 9;
        _menuEntries[4].isDisabled = 1;
    }

    DesignDIYTournament_UpdatePitchTypeSeasonalUI();
    DesignDIYTournament_UpdateMonthPageIndices();

    if (_diyTournamentLookOnly != 0) {
        /* Look-only mode */
        DesignDIYTournament_ApplyInactiveMenuColors();
        _menuEntries[89].isInvisible = 1;
        _menuEntries[90].isInvisible = 1;
        _menuEntries[92].isInvisible = 1;

        /* Color entries for current stage block */
        uint16_t val = (uint16_t)_diyFileBufferCopy.header.roundComplete;
        uint16_t startIdx = val * 0xC + 0x11;
        MenuEntry *e = CalcMenuEntryAddress(startIdx);
        for (int16_t i = 0xB; i >= 0; i--) {  /* 12 iterations */
            if (e->background == 2) {
                uint16_t bgColor = e->bgColor;
                if ((bgColor & 0xF) != 0) {
                    e->bgColor = (bgColor & 0xFFF0) | 0xB;
                }
            }
            e++;
        }
        SetCurrentEntry(0x5B);
    } else if (_diyTournamentSelectTeams != 0) {
        /* Select teams mode */
        DesignDIYTournament_ApplyInactiveMenuColors();
        _menuEntries[90].isInvisible = 1;
        SetCurrentEntry(0x59);
    } else {
        /* Normal edit mode */
        _menuEntries[89].isInvisible = 1;
        _menuEntries[90].isInvisible = 0;
        _menuEntries[92].isInvisible = 1;
        _menuEntries[91].x += 0x20;
    }
}

/* DesignDIYTournamentInit — init tournament design menu (SWOS2.s line 49513)
 * Falls through to DesignDIYTournamentReinit. */
__attribute__((used, externally_visible))
void DesignDIYTournamentInit(void)
{
    if (_diyTournamentLookOnly == 0)
        DesignDIYTournament_UpdateSelectTeamsPrompt();
    DesignDIYTournamentReinit();
}

/* DesignDIYTournamentOnSelect2 — input text for tournament name (SWOS2.s line 49637) */
__attribute__((used, externally_visible))
void DesignDIYTournamentOnSelect2(MenuEntry *entry)
{
    InputText(0x19, (uint8_t *)entry);
}

/* DesignDIYTournamentOnSelect3 — toggle pitch type / season (SWOS2.s line 49704) */
__attribute__((used, externally_visible))
void DesignDIYTournamentOnSelect3(MenuEntry *entry)
{
    DIYCompetition *buf = &_diyFileBufferCopy.header;
    (void)entry;
    buf->pitchTypeOrSeason ^= 1;
    DesignDIYTournament_UpdatePitchTypeSeasonalUI();
    CallDrawMultipleItems(5, &_menuEntries[3]);
}

/* DesignDIYTournamentOnSelect4 — cycle pitch type 0-6, wraps to 0xFFFF (SWOS2.s line 49714) */
__attribute__((used, externally_visible))
void DesignDIYTournamentOnSelect4(MenuEntry *entry)
{
    uint16_t *pt = (uint16_t *)&_diyFileBufferCopy.header.pitchType;  /* DIYCOMPETITION_PITCHTYPE (0x36) */
    *pt += 1;
    if (*pt == 7)
        *pt = 0xFFFF;
    CallDrawMenuItem(entry);
}

/* DesignDIYTournamentOnSelect5 — cycle start month (SWOS2.s line 49724) */
__attribute__((used, externally_visible))
void DesignDIYTournamentOnSelect5(MenuEntry *entry)
{
    uint8_t *monthByte = (uint8_t *)&_diyFileBufferCopy.header.startMonth;  /* DIYCOMPETITION_STARTMONTH (0x38) */
    *monthByte += 8;
    uint8_t val = *monthByte;
    if (val == 0x60) {
        *monthByte = 0;
        val = 0;
    }
    _diyTournamentStartMonthPage = (uint16_t)val / 8;
    CallDrawMenuItem(entry);
}

/* DesignDIYTournamentOnSelect7 — cycle end month (SWOS2.s line 49740) */
__attribute__((used, externally_visible))
void DesignDIYTournamentOnSelect7(MenuEntry *entry)
{
    uint8_t *monthByte = (uint8_t *)&_diyFileBufferCopy.header.endMonth;  /* DIYCOMPETITION_ENDMONTH (0x39) */
    *monthByte += 8;
    uint8_t val = *monthByte;
    if (val == 0x60) {
        *monthByte = 0;
        val = 0;
    }
    _diyTournamentEndMonthPage = (uint16_t)val / 8;
    CallDrawMenuItem(entry);
}

/* DesignDIYTournamentOnSelect9 — cycle field at base+0x4A (SWOS2.s line 49756) */
__attribute__((used, externally_visible))
void DesignDIYTournamentOnSelect9(MenuEntry *entry)
{
    getTournamentStageBlock(entry);  /* side effect: sets stageIndex at 0x54 */
    DIYCompetition *bufCopyS = &_diyFileBufferCopy.header;
    bufCopyS->menuState += 1;
    if ((uint16_t)bufCopyS->menuState >= 3)
        bufCopyS->menuState = 0;
    DesignDIYTournamentOnDraw();
    CallDrawMenuItem(entry);
}

/* DesignDIYTournamentOnSelect11 — cycle min substitutes per team (SWOS2.s line 49772) */
__attribute__((used, externally_visible))
void DesignDIYTournamentOnSelect11(MenuEntry *entry)
{
    DIYCompetition *buf = &_diyFileBufferCopy.header;
    uint16_t maxVal = (uint16_t)buf->numTeamsInStage;
    if (maxVal == 0)
        return;
    buf->roundIterator += 1;
    if ((uint16_t)buf->roundIterator > maxVal)
        buf->roundIterator = 1;
    DesignDIYTournament_UpdateTwoNumericFieldsText();
    CallDrawMenuItem(entry);
}

/* DesignDIYTournamentOnSelect13 — cycle num games per team 0-5 (SWOS2.s line 49787) */
__attribute__((used, externally_visible))
void DesignDIYTournamentOnSelect13(MenuEntry *entry)
{
    uint16_t *field14 = (uint16_t *)&_diyFileBufferCopy.header.numTeamsInStage;  /* DIYCOMPETITION_NUMTEAMSINSTAGE (0x4E) */
    uint16_t *field12 = (uint16_t *)&_diyFileBufferCopy.header.roundIterator;     /* DIYCOMPETITION_ROUNDITERATOR (0x4C) */
    *field14 += 1;
    if (*field14 > 5) {
        *field14 = 0;
        *field12 = 0;
    }
    if (*field14 == 1)
        *field12 = 1;
    DesignDIYTournament_UpdateTwoNumericFieldsText();
    CallDrawMenuItem(entry);
    CallDrawMenuItem(&_menuEntries[11]);  /* redraw companion entry */
}

/* DesignDIYTournamentOnSelect21 — toggle slot.seedingType (SWOS2.s line 49806) */
__attribute__((used, externally_visible))
void DesignDIYTournamentOnSelect21(MenuEntry *entry)
{
    DIYTournamentSlot *slot = getTournamentSlotRecord(entry);
    slot->seedingType ^= 1;
    DesignDIYTournamentOnDraw();
    CallDrawMenuItem(entry);
}

/* DesignDIYTournamentOnSelect24 — cycle slot.initConst170 0-2 (SWOS2.s line 49829) */
__attribute__((used, externally_visible))
void DesignDIYTournamentOnSelect24(MenuEntry *entry)
{
    DIYTournamentSlot *slot = getTournamentSlotRecord(entry);
    slot->initConst170 += 1;
    if (slot->initConst170 == 3)
        slot->initConst170 = 0;
    DesignDIYTournamentOnDraw();
    CallDrawMenuItem(entry);
}

/* DesignDIYTournamentOnSelect25 — cycle slot.formatFlag172 0-2 (SWOS2.s line 49841) */
__attribute__((used, externally_visible))
void DesignDIYTournamentOnSelect25(MenuEntry *entry)
{
    DIYTournamentSlot *slot = getTournamentSlotRecord(entry);
    slot->formatFlag172 += 1;
    if (slot->formatFlag172 == 3)
        slot->formatFlag172 = 0;
    DesignDIYTournamentOnDraw();
    CallDrawMenuItem(entry);
}

/* DesignDIYTournamentOnSelect26 — toggle slot.initConst168 (SWOS2.s line 49853) */
__attribute__((used, externally_visible))
void DesignDIYTournamentOnSelect26(MenuEntry *entry)
{
    DIYTournamentSlot *slot = getTournamentSlotRecord(entry);
    slot->initConst168 ^= 1;
    DesignDIYTournamentOnDraw();
    CallDrawMenuItem(entry);
}

/* DesignDIYTournamentOnSelect28 — cycle slot.playEachTeam 1-4 (SWOS2.s line 49861) */
__attribute__((used, externally_visible))
void DesignDIYTournamentOnSelect28(MenuEntry *entry)
{
    DIYTournamentSlot *slot = getTournamentSlotRecord(entry);
    slot->playEachTeam += 1;
    if (slot->playEachTeam == 5)
        slot->playEachTeam = 1;
    DesignDIYTournamentOnDraw();
    CallDrawMenuItem(entry);
}

/* ==========================================================================
 * Chunk 129 — DesignDIYTournament Remaining Functions (8+2s functions)
 *   OnDraw, OnSelect23, OnSelect20, AdjustStageQualifiers,
 *   CacheStageSelection, RedrawStageItemsFromBlock,
 *   RecalculateNumStages, +2 static math helpers
 * ========================================================================== */

/* Externs for Chunk 129 */
extern uint16_t _diyTournamentSelectedStageIndex1Based;
extern uint8_t *_diyTournamentSelectedStagePtr;
extern uint16_t _diyTournamentPrevValueBackup;
extern uint16_t _controlMask;

/* String constants used by OnDraw */
extern const uint8_t _a3rdPlayOff[];      /* "3RD PLAY-OFF" */
extern const uint8_t _aFinal_4[];         /* "FINAL" */
extern const uint8_t _aSemiFinal[];       /* "SEMI-FINAL" */
extern const uint8_t _aQuarterFinal[];    /* "QUARTER-FINAL" */
extern const uint8_t _aKnockout[];        /* "KNOCKOUT" */
extern const uint8_t _a0GroupsOf1[];      /* "%0 GROUPS OF %1" */
extern const uint8_t _a1GroupOf1[];       /* "1 GROUP OF %1" */
extern const uint8_t _aStar[];            /* "*" */
extern const uint8_t _asc_135D9A[];       /* "-" */
extern const uint8_t _aMatchWinnersQu[];  /* "(MATCH WINNERS QUALIFY)" */
extern const uint8_t _aMatchWinnerWin[];  /* "(MATCH WINNER WINS TOURNAMENT)" */
extern const uint8_t _aMatchWinnersOn[];  /* "(MATCH WINNERS ON AGGREGATE QUALIFY)" */
extern const uint8_t _aMatchWinnerOnA[];  /* "(MATCH WINNER ON AGGREGATE WINS TOURNAM..." */
extern const uint8_t _aGroupWinnerWin[];  /* "(GROUP WINNER WINS TOURNAMENT)" */
extern const uint8_t _aTop0InGroupQua[];  /* "(TOP %0 IN GROUP QUALIFY)" */
extern const uint8_t _aWinnersOfEachG[];  /* "(WINNERS OF EACH GROUP QUALIFY)" */
extern const uint8_t _aWinnersOfEachG_0[];/* "(WINNERS OF EACH GROUP AND BEST RUNNER-..." */
extern const uint8_t _aWinnersOfEachG_1[];/* "(WINNERS OF EACH GROUP AND BEST %1 RUNN..." */
extern const uint8_t _aTop0InEachGrou[];  /* "(TOP %0 IN EACH GROUP QUALIFY)" */
extern const uint8_t _aTop0InEachGrou_0[];/* "(TOP %0 IN EACH GROUP AND BEST RUNNER-U..." */
extern const uint8_t _aTop0InEachGrou_1[];/* "(TOP %0 IN EACH GROUP AND BEST %1 RUNNE..." */

/* --- Static helper: computeGroupLayoutForTeams (SWOS2.s line 50168) ---
 * Asm: DIYTournament_ComputeGroupLayoutForTeams
 * Input: candidate (d0), current (d6), stage (d7)
 * Output: numGroups (d1), groupSize (d2), valid (d3 = 1 success, 0 fail) */
typedef struct { uint16_t numGroups; uint16_t groupSize; int16_t valid; } GroupLayoutResult;

static GroupLayoutResult computeGroupLayoutForTeams(uint16_t candidate, uint16_t current, uint16_t stage)
{
    GroupLayoutResult r;
    r.numGroups = 0;
    r.groupSize = 0;
    r.valid = 0;

    if (candidate == 0x3A || candidate == 0x3E)
        return r; /* invalid */

    if (current == 1 && candidate == 1) {
        r.numGroups = 1;
        r.groupSize = 1;
        r.valid = 1;
        return r;
    }

    if (candidate <= current)
        return r; /* invalid: candidate must be > current */

    uint16_t d2 = candidate;
    uint16_t d1 = 0;
    int32_t d3 = (int16_t)candidate; /* ext.l */

    /* Check if candidate is even and current*2 == candidate */
    if (!(d3 & 1)) {
        uint16_t doubled = current << 1;
        if (doubled == (uint16_t)d3) {
            if (stage == 6) {
                if ((uint16_t)d3 == 2) {
                    r.numGroups = 0;
                    r.groupSize = d2;
                    r.valid = 1;
                    return r;
                }
                /* fall through to search loop */
            } else {
                if (stage == 5 && (uint16_t)d3 > 0x30) {
                    /* fall through to search loop */
                } else {
                    r.numGroups = 0;
                    r.groupSize = d2;
                    r.valid = 1;
                    return r;
                }
            }
        }
    }

    /* Search loop: find valid numGroups d1 that divides d3 evenly */
    for (;;) {
        d1++;
        if (d1 == 9) return r; /* invalid */
        if (d1 > current) return r; /* invalid */
        if (stage == 6 && d1 == 2) return r; /* invalid */
        if (d1 == (uint16_t)d3) return r; /* invalid: numGroups == total */
        {
            uint32_t divResult = (uint32_t)d3 / (uint32_t)d1;
            uint32_t remainder = (uint32_t)d3 % (uint32_t)d1;
            if (remainder != 0) continue; /* doesn't divide evenly */
            if (divResult > 0x18) continue; /* group size > 24 */
            d2 = (uint16_t)divResult;
        }
        break;
    }

    r.numGroups = d1;
    r.groupSize = d2;
    r.valid = 1;
    return r;
}

/* --- Static helper: adjustGroupLayoutForMaxTeams (SWOS2.s line 50234) ---
 * Asm: DIYTournament_AdjustGroupLayoutForMaxTeams
 * Input: numGroups (d1), groupSize (d2), maxAllowed (d6), stage (d7)
 * Output: adjusted numGroups (d1), groupSize (d2) */
typedef struct { uint16_t numGroups; uint16_t groupSize; } GroupLayoutValues;

static GroupLayoutValues adjustGroupLayoutForMaxTeams(uint16_t numGroups, uint16_t groupSize,
                                                       uint16_t maxAllowed, uint16_t stage)
{
    GroupLayoutValues v;
    int32_t d3;

    d3 = (int32_t)(uint32_t)numGroups * (uint32_t)groupSize; /* mulu */

    if (numGroups == 0) {
        numGroups = 1;
        d3 = (int16_t)groupSize; /* ext.l of d2 (word) */
    } else {
        numGroups++;
    }

    /* Search loop */
    for (;;) {
        if (numGroups == 9) goto fallback;
        if (numGroups > maxAllowed) goto fallback;
        if (stage == 6 && numGroups == 2) goto fallback;
        if (numGroups == (uint16_t)d3) goto fallback;
        {
            uint32_t divResult = (uint32_t)d3 / (uint32_t)numGroups;
            uint32_t remainder = (uint32_t)d3 % (uint32_t)numGroups;
            if (remainder != 0) { numGroups++; continue; }
            if (divResult > 0x18) { numGroups++; continue; }
            groupSize = (uint16_t)divResult;
            v.numGroups = numGroups;
            v.groupSize = groupSize;
            return v;
        }
    }

fallback:
    /* Check if d3 is even and current*2 == d3 */
    if (!(d3 & 1)) {
        uint16_t doubled = maxAllowed << 1;
        if (doubled == (uint16_t)d3) {
            /* Special cases for stage 6 and 5 */
            if (stage == 6) {
                if ((uint16_t)d3 != 2) {
                    /* Reset: numGroups=1, groupSize=d3, restart */
                    numGroups = 1;
                    groupSize = (uint16_t)d3;
                    goto restart_search;
                }
            } else if (stage == 5) {
                if ((uint16_t)d3 > 0x30) {
                    numGroups = 1;
                    groupSize = (uint16_t)d3;
                    goto restart_search;
                }
            }
            /* d1=0 (no groups), d2=d3 (all in one) */
            v.numGroups = 0;
            v.groupSize = (uint16_t)d3;
            return v;
        }
    }
    /* Default fallback: reset to 1 group, try again */
    numGroups = 1;
    groupSize = (uint16_t)d3;
restart_search:
    /* Re-enter the search loop from the increment step */
    for (;;) {
        numGroups++;
        if (numGroups == 9) break;
        if (numGroups > maxAllowed) break;
        if (stage == 6 && numGroups == 2) break;
        if (numGroups == (uint16_t)d3) break;
        {
            uint32_t divResult = (uint32_t)d3 / (uint32_t)numGroups;
            uint32_t remainder = (uint32_t)d3 % (uint32_t)numGroups;
            if (remainder != 0) continue;
            if (divResult > 0x18) continue;
            groupSize = (uint16_t)divResult;
            v.numGroups = numGroups;
            v.groupSize = groupSize;
            return v;
        }
    }
    /* Should not reach here in normal operation, but safety: */
    v.numGroups = numGroups;
    v.groupSize = groupSize;
    return v;
}

/* --- DIYTournament_RecalculateNumStages (SWOS2.s line 50128) ---
 * Counts stages until one has slot.divisionFactor == 1 (terminal stage), max 6 */
__attribute__((used, externally_visible))
void DIYTournament_RecalculateNumStages(void)
{
    DIYTournamentSlot *slot = _diyFileBufferCopy.slots;
    uint16_t d0 = 1;
    while (d0 < 6) {
        if (slot->divisionFactor == 1)
            break;
        slot += 1;   /* next tournament slot (sizeof == stride 0x76, both arches) */
        d0++;
    }
    _diyFileBufferCopy.header.totalMatchesInRound = (int16_t)d0;
}

/* --- DesignDIYTournament_CacheStageSelection (SWOS2.s line 49978) ---
 * Computes stage index from menu entry ordinal and caches pointer+index */
__attribute__((used, externally_visible))
void DesignDIYTournament_CacheStageSelection(MenuEntry *entry)
{
    int16_t d0 = (int16_t)(entry->ordinal - 0x11);
    int32_t d0l = d0; /* ext.l */
    uint16_t stageIdx = (uint16_t)((uint32_t)d0l / 0xC);
    _diyTournamentSelectedStageIndex1Based = stageIdx + 1;
    _diyTournamentSelectedStagePtr = (uint8_t *)&_diyFileBufferCopy + (uint32_t)stageIdx * 0x76;
}

/* --- DesignDIYTournament_RedrawStageItemsFromBlock (SWOS2.s line 50114) ---
 * Converts block pointer to menu entry ordinal and redraws items.
 * blk=a0, count=d1 in asm. Computes: ordinal = ((blk-diyFileBufferCopy)/0x76)*0xC + 0x11 */
__attribute__((used, externally_visible))
void DesignDIYTournament_RedrawStageItemsFromBlock(uint8_t *blk, uint16_t count)
{
    uint32_t offset = (uint32_t)(blk - (uint8_t *)&_diyFileBufferCopy);
    uint16_t d0 = (uint16_t)(offset / 0x76);
    d0 = d0 * 0xC;
    d0 += 0x11;
    MenuEntry *a0 = CalcMenuEntryAddress(d0);
    uint16_t numItems = count * 0xC;
    CallDrawMultipleItems(numItems, a0);
}

/* --- DesignDIYTournamentOnDraw (SWOS2.s line 49699) ---
 * Main draw callback for the tournament design menu.
 * Iterates 6 stages, configures visibility/content of menu entries.
 * IDA bug: ($2A26).w is menuEntries[9] (hardcoded absolute address). */
__attribute__((used, externally_visible))
void DesignDIYTournamentOnDraw(void)
{
    DIYTournamentSlot *slot = _diyFileBufferCopy.slots;
#ifdef SWOS_SDL_BUILD
    /* MENU_CMD_TEXT_NO_PTR is an explicit 0xffffffff sentinel on Windows.
     * The original tournament-info callback below writes text through fg.
     * For the new national type-2 rules page, supply OWNED writable
     * buffers before StringCopy/PrintFormatted; never dereference -1.
     * Other (classic/DIY/UEFA) rules/menu paths are left unchanged. */
    static uint8_t s_boliviaRulesStageName[6][96];
    static uint8_t s_boliviaRulesStageQual[6][192];
    static uint8_t s_boliviaRulesOptions[6][5][48];
    /* Both career Bolivia stages have the same read-only RULES menu:
     * the type-2 group stage AND the type-1 KO after qualification.
     * Do not rely on _diyTournamentLookOnly, which is not guaranteed
     * to be set before this original OG draw callback runs. */
    const int boliviaRules=_gameType==4 &&
        World_Current()==WORLD_2627 &&
        (uint8_t)_diyFileBufferCopy.header.field_2E==164u &&
        (_diyFileBufferCopy.header.competitionType==2 ||
         _diyFileBufferCopy.header.competitionType==1);
    const int boliviaGroupRules=boliviaRules &&
        _diyFileBufferCopy.header.competitionType==2;
#endif
    uint16_t numStages = (uint16_t)_diyFileBufferCopy.header.totalMatchesInRound;
    int16_t scanCount = (int16_t)numStages - 1;
    int16_t found3rdPlayoff = 0;

    /* Pre-scan: find knockout stage (isLeagueFormat==0) with formatFlag16E==2 */
    for (int16_t i = scanCount; i >= 0; i--) {
        if (slot->isLeagueFormat == 0) {
            if (slot->formatFlag16E == 2) {
                found3rdPlayoff = 1;
                break;
            }
        }
        slot += 1;   /* next tournament slot (sizeof == stride 0x76, both arches) */
    }

    if (!found3rdPlayoff) {
        /* Hide entries 9 and 8 */
        _menuEntries[9].isInvisible = 1;
        _menuEntries[8].isInvisible = 1;
    } else {
        /* Show entries 9 and 8. Note: asm used ($2A26).w which is menuEntries[9] */
        _menuEntries[9].isInvisible = 0;
        _menuEntries[8].isInvisible = 0;
    }

    /* Main loop: configure entries for each of 6 stage slots */
    MenuEntry *a4 = &_menuEntries[17]; /* menuEntries+$3B8 */
    slot = _diyFileBufferCopy.slots;
    int16_t d7 = 0;

    /* A world's league phase (include/league_phase.h): its first stage is one table of 36
     * (the Mod's lp36 INFO strings), each club meeting 8 opponents (the Conference League 6). */
    extern void DIY_SetFirstStagePlayOnceText(const char *text);
    const int32_t lpDays = LeaguePhase_StageDays((uint8_t)_diyFileBufferCopy.header.field_2E,
                                                 slot->groups, slot->teamsPerGroup);
#ifdef SWOS_SDL_BUILD
    DIY_SetFirstStagePlayOnceText(boliviaGroupRules ?
        "6 GROUP + 2 DERBIES" :
        (lpDays == 8 ? "8 OPPONENTS, ONCE" :
         lpDays ? "6 OPPONENTS, ONCE" : 0));
#else
    DIY_SetFirstStagePlayOnceText(lpDays == 8 ? "8 OPPONENTS, ONCE" : lpDays ? "6 OPPONENTS, ONCE" : 0);
#endif

    for (d7 = 0; d7 < 6; d7++) {
        /* Check if this slot is past the last active stage */
        if (d7 == (int16_t)numStages) {
            /* +0xEC peeks back at previous slot's numTeams field
             * (slot[d7-1].numTeams = current_slot - 0x76 + 0x162 = current_slot + 0xEC). */
            DIYTournamentSlot *prevSlot = (DIYTournamentSlot *)((uint8_t *)slot - 0x76);
            if (prevSlot->numTeams == 2)
                goto fill_remaining_invisible_1;
        }

        /* Entry pair: show both */
        a4->isInvisible = 0;
        a4++;
        a4->isInvisible = 0;

        /* Conditionally hide based on stage 5 or elimination type */
        if (d7 == 5) {
            a4->isInvisible = 1;
        } else if (slot->numTeams == 2) {
            if (slot->doubleCount == 0)
                a4->isInvisible = 1;
        }

        /* Next entry: show, set content to numTeamsInGroup */
        a4++;
        a4->isInvisible = 0;
        a4->fgWord = slot->numTeams;

        /* Next entry: advance */
        a4++;

        /* Check if d7 == numStages (past active stages) */
        if (d7 == (int16_t)numStages)
            goto fill_remaining_hidden;

        /* Show entry and set stage name string */
        a4->isInvisible = 0;
#ifdef SWOS_SDL_BUILD
        if(boliviaRules)a4->fg=(uintptr_t)s_boliviaRulesStageName[d7];
#endif
        {
            uint8_t *dst = (uint8_t *)a4->fg;
            if (slot->isLeagueFormat == 0) {
                /* Knockout stage: determine round name */
                const uint8_t *name;
                if (slot->doubleCount != 0) {
                    name = _a3rdPlayOff; /* "3RD PLAY-OFF" */
                } else if (slot->numTeams == 2) {
                    name = _aFinal_4; /* "FINAL" */
                } else if (slot->numTeams == 4) {
                    name = _aSemiFinal; /* "SEMI-FINAL" */
                } else if (slot->numTeams == 8) {
                    name = _aQuarterFinal; /* "QUARTER-FINAL" */
                } else {
                    name = _aKnockout; /* "KNOCKOUT" */
                }
                StringCopy(name, dst);
            } else {
                /* Group stage: "%0 GROUPS OF %1" or "1 GROUP OF %1" */
                uint16_t numGrp = slot->groups;
                uint16_t grpSize = slot->teamsPerGroup;
                const uint8_t *fmt;
                if (d7 == 0 && lpDays) {        /* (the league phase: one table) */
                    numGrp = 1;
                    grpSize = (uint16_t)(slot->groups * slot->teamsPerGroup);
                }
                if (numGrp == 1) {
                    fmt = _a1GroupOf1; /* "1 GROUP OF %1" */
                } else {
                    fmt = _a0GroupsOf1; /* "%0 GROUPS OF %1" */
                }
                PrintFormatted(fmt, dst, numGrp, grpSize, 0, 0, 0, 0, 0, 0, 0, 0);
            }
        }

        /* Next entry: home/away star indicator */
        a4++;
        a4->isInvisible = 0;
        if (slot->seedingType != 0) {
            a4->fg = (uintptr_t)(uintptr_t)_aStar;  /* "*" */
        } else {
            a4->fg = (uintptr_t)(uintptr_t)_asc_135D9A; /* "-" */
        }

        /* Next entry: qualification description */
        a4++;
        a4->isInvisible = 0;
#ifdef SWOS_SDL_BUILD
        if(boliviaRules)a4->fg=(uintptr_t)s_boliviaRulesStageQual[d7];
#endif
        {
            uint8_t *dst = (uint8_t *)a4->fg;
            if (slot->isLeagueFormat == 0) {
                /* Knockout qualification text */
                if (slot->formatFlag16E != 2) {
                    if (slot->divisionFactor == 1) {
                        StringCopy(_aMatchWinnerWin, dst); /* "(MATCH WINNER WINS TOURNAMENT)" */
                    } else {
                        StringCopy(_aMatchWinnersQu, dst); /* "(MATCH WINNERS QUALIFY)" */
                    }
                } else {
                    if (slot->divisionFactor == 1) {
                        StringCopy(_aMatchWinnerOnA, dst); /* "(MATCH WINNER ON AGGREGATE WINS TOURNAM..." */
                    } else {
                        StringCopy(_aMatchWinnersOn, dst); /* "(MATCH WINNERS ON AGGREGATE QUALIFY)" */
                    }
                }
            } else {
                /* Group qualification text */
                uint16_t d2 = slot->groups;
                uint16_t d0 = slot->divisionFactor;
                const uint8_t *fmt;

                if (d7 == 0 && lpDays) {
                    StringCopy((const uint8_t *)"(TOP 8 TO THE LAST 16, 9-24 PLAY-OFFS)", dst);
                    goto after_qual_text;
                }
                if (d0 == 1) {
                    StringCopy(_aGroupWinnerWin, dst); /* "(GROUP WINNER WINS TOURNAMENT)" */
                    goto after_qual_text;
                }

                if (d2 == 1) {
                    fmt = _aTop0InGroupQua; /* "(TOP %0 IN GROUP QUALIFY)" */
                    goto print_qual;
                }

                if (d0 == d2) {
                    StringCopy(_aWinnersOfEachG, dst); /* "(WINNERS OF EACH GROUP QUALIFY)" */
                    goto after_qual_text;
                }

                {
                    int32_t d0ext = (int16_t)d0; /* ext.l */
                    uint16_t quotient = (uint16_t)((uint32_t)d0ext / (uint32_t)d2);
                    uint16_t remainder;
                    { uint32_t div = (uint32_t)d0ext; remainder = (uint16_t)(div % d2); }
                    uint16_t d1 = remainder; /* swap d0 gives remainder in low word */

                    /* asm `divu.w d2,d0` OVERWRITES d0 with the quotient (per-group
                     * qualifiers) and hands the remainder to %1 — those become the
                     * %0/%1 filled by PrintFormatted at print_qual. The C port left
                     * d0/d2 as the raw divisionFactor (TOTAL qualifiers) / group count,
                     * so a grouped stage's qualifier line printed the total, e.g. the
                     * Copa's "5 GROUPS OF 4" round showed "(TOP 16 IN EACH GROUP AND
                     * BEST RUNNER-UP QUALIFY)" instead of "(TOP 3 …)" (16 = round-2 team
                     * count). Also broke the World Cup / European Championships info.
                     * Restore the asm's register values so %0 = per-group qualifiers,
                     * %1 = extra ("runners-up") count. */
                    d0 = quotient;
                    d2 = remainder;

                    if (quotient == 1) {
                        if (d1 == 1) {
                            StringCopy(_aWinnersOfEachG_0, dst);
                            goto after_qual_text;
                        }
                        fmt = _aWinnersOfEachG_1;
                        goto print_qual;
                    }

                    if (d1 == 0) {
                        fmt = _aTop0InEachGrou;
                        goto print_qual;
                    }

                    if (d1 == 1) {
                        fmt = _aTop0InEachGrou_0;
                        goto print_qual;
                    }

                    fmt = _aTop0InEachGrou_1;
                }
print_qual:
                PrintFormatted(fmt, dst, d0, d2, 0, 0, 0, 0, 0, 0, 0, 0);
after_qual_text: ;
            }
        }

        /* Next entry: knockout-specific fields (legs/scoring) */
        a4++;
        if (slot->isLeagueFormat == 0) {
            /* Knockout path: show 4 entries for legs/play/goals config */
            a4->isInvisible = 0;
            {
                /* Set number value via double-indirection: fg → ptr → write */
#ifdef SWOS_SDL_BUILD
                if(boliviaRules) {
                    a4->content=ENTRY_STRING;
                    a4->fg=(uintptr_t)s_boliviaRulesOptions[d7][0];
                    snprintf((char *)a4->fg,48,"%u LEGS",
                        slot->formatFlag16E==2?2u:1u);
                } else
#endif
                {
                    uint16_t **pp = (uint16_t **)(uintptr_t)a4->fg;
                    **pp = slot->formatFlag16E;
                }
            }
            a4++;
            a4->isInvisible = 0;
            {
#ifdef SWOS_SDL_BUILD
                if(boliviaRules) {
                    a4->content=ENTRY_STRING;
                    a4->fg=(uintptr_t)s_boliviaRulesOptions[d7][1];
                    snprintf((char *)a4->fg,48,"%s",
                        slot->initConst170?"EXTRA TIME":"NO EXTRA TIME");
                } else
#endif
                {
                    uint16_t **pp = (uint16_t **)(uintptr_t)a4->fg;
                    **pp = slot->initConst170;
                }
            }
            a4++;
            a4->isInvisible = 0;
            {
#ifdef SWOS_SDL_BUILD
                if(boliviaRules) {
                    a4->content=ENTRY_STRING;
                    a4->fg=(uintptr_t)s_boliviaRulesOptions[d7][2];
                    snprintf((char *)a4->fg,48,"%s",
                        slot->formatFlag172?"PENALTIES":"NO PENALTIES");
                } else
#endif
                {
                    uint16_t **pp = (uint16_t **)(uintptr_t)a4->fg;
                    **pp = slot->formatFlag172;
                }
            }
            a4++;
            a4->isInvisible = 1; /* hide separator */
            a4++;
            /* Set navigation links based on ordinal */
            {
                uint8_t low = (uint8_t)a4->ordinal;
                a4->upEntry = (int8_t)(low - 3);
                if (a4->ordinal < 0x4D)
                    a4->downEntry = (int8_t)(low + 9);
            }
            a4++;
            a4->isInvisible = 1; /* hide */
            a4++;
        } else {
            /* Group path: hide 3 knockout entries, show group config */
            a4->isInvisible = 1;
            a4++;
            a4->isInvisible = 1;
            a4++;
            a4->isInvisible = 1;
            a4++;
            /* Show group toggle entry */
            a4->isInvisible = 0;
            {
#ifdef SWOS_SDL_BUILD
                if(boliviaRules) {
                    a4->content=ENTRY_STRING;
                    a4->fg=(uintptr_t)s_boliviaRulesOptions[d7][3];
                    snprintf((char *)a4->fg,48,"%u PTS FOR A WIN",
                        (unsigned)slot->initConst168);
                } else
#endif
                {
                    uint16_t **pp = (uint16_t **)(uintptr_t)a4->fg;
                    **pp = slot->initConst168;
                }
            }
            a4++;
            /* Set navigation links */
            {
                uint8_t low = (uint8_t)a4->ordinal;
                a4->upEntry = (int8_t)(low - 1);
                a4->downEntry = (int8_t)(low - 1);
            }
            a4++;
            /* Show group count entry */
            a4->isInvisible = 0;
            {
#ifdef SWOS_SDL_BUILD
                if(boliviaRules) {
                    a4->content=ENTRY_STRING;
                    a4->fg=(uintptr_t)s_boliviaRulesOptions[d7][4];
                    /* The OG group calendar contains 48 within-group games
                     * plus 16 cross-group derbies, not merely two circuits. */
                    if(boliviaGroupRules && d7==0)
                        snprintf((char *)a4->fg,48,"6 GROUP + 2 DERBIES");
                    else
                        snprintf((char *)a4->fg,48,"PLAY %u TIMES",
                            (unsigned)slot->playEachTeam);
                } else
#endif
                {
                    uint16_t **pp = (uint16_t **)(uintptr_t)a4->fg;
                    **pp = slot->playEachTeam;
                }
            }
            a4++;
        }

        /* Advance to next stage block */
        slot += 1;   /* next tournament slot (sizeof == stride 0x76, both arches) */
        continue;

fill_remaining_hidden:
        /* Past active stages: hide remaining 11 entries in this slot */
        a4 -= 3; /* back up 3 entries (lea -$38 * 3) */
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4++; /* skip one (already advanced past) */
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        goto fill_remaining_loop;
    }
    return;

fill_remaining_invisible_1:
    /* All entries from here until ordinal 0x59 ('Y') are hidden */
    {
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
    }

fill_remaining_loop:
    /* Continue hiding entries until ordinal reaches 0x59 */
    while (a4->ordinal != 0x59) {
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
        a4->isInvisible = 1;
        a4++;
    }
    return;
}

/* --- DesignDIYTournamentOnSelect23 (SWOS2.s line 49637) ---
 * Toggle aggregate flag slot.formatFlag16E ^= 3, then redraw stage */
__attribute__((used, externally_visible))
void DesignDIYTournamentOnSelect23(MenuEntry *entry)
{
    uint8_t *stageBlock = getTournamentStageBlock(entry);
    DIYTournamentSlot *slot = (DIYTournamentSlot *)(stageBlock + offsetof(DIYTournamentState, slots));
    slot->formatFlag16E ^= 3;
    DesignDIYTournamentOnDraw();
    DesignDIYTournament_RedrawStageItemsFromBlock(stageBlock, 1);
    CallDrawMultipleItems(2, &_menuEntries[8]); /* menuEntries+$1C0 = entry 8 */
}

/* --- DesignDIYTournamentOnSelect20 (SWOS2.s line 50144) ---
 * Adjust group layout and redraw */
__attribute__((used, externally_visible))
void DesignDIYTournamentOnSelect20(MenuEntry *entry)
{
    DesignDIYTournament_CacheStageSelection(entry);
    uint8_t *a3 = _diyTournamentSelectedStagePtr;
    DIYTournamentSlot *slot = (DIYTournamentSlot *)(a3 + offsetof(DIYTournamentState, slots));

    uint16_t d1 = slot->groups;
    uint16_t d2 = slot->teamsPerGroup;
    uint16_t d6 = slot->divisionFactor;

    /* Adjust group layout for max teams */
    uint16_t d7 = _diyTournamentSelectedStageIndex1Based;
    GroupLayoutValues v = adjustGroupLayoutForMaxTeams(d1, d2, d6, d7);
    slot->isLeagueFormat = v.numGroups;
    slot->groups = v.numGroups;
    slot->teamsPerGroup = v.groupSize;

    DesignDIYTournamentOnDraw();
    DesignDIYTournament_RedrawStageItemsFromBlock(a3, 1);
    CallDrawMultipleItems(2, &_menuEntries[8]); /* menuEntries+$1C0 */
}

/* --- DesignDIYTournament_AdjustStageQualifiers (SWOS2.s line 49992) ---
 * Interactive callback: adjusts qualifier count for current stage via control input.
 * Handles both first stage (numTeams) and subsequent stages (pass-through count). */
__attribute__((used, externally_visible))
void DesignDIYTournament_AdjustStageQualifiers(MenuEntry *entry)
{
    DesignDIYTournament_CacheStageSelection(entry);
    uint16_t d7 = _diyTournamentSelectedStageIndex1Based;
    uint8_t *a3 = _diyTournamentSelectedStagePtr;
    uint8_t *a2 = a3 - 0x76; /* previous stage */
    DIYTournamentSlot *slotA3 = (DIYTournamentSlot *)(a3 + offsetof(DIYTournamentState, slots));
    DIYTournamentSlot *slotA2 = (DIYTournamentSlot *)(a2 + offsetof(DIYTournamentState, slots));

    if (d7 == 1) {
        /* First stage: adjust numTeams at a3+0x32 */
        DIYCompetition *a3s = (DIYCompetition *)a3;
        _diyTournamentPrevValueBackup = (uint16_t)a3s->numTeams;

        for (;;) {
            uint16_t ctrl = _controlMask;
            if (ctrl == 0x81 || ctrl == 0x101) {
                /* Right/down: increment */
                a3s->numTeams += 1;
                if ((uint16_t)a3s->numTeams >= 0x41)
                    goto restore_first;
            } else if (ctrl == 0x41 || ctrl == 0x201) {
                /* Left/up: decrement */
                a3s->numTeams -= 1;
                if ((uint16_t)a3s->numTeams == 1)
                    goto restore_first;
            } else {
                return; /* no recognized input */
            }

            /* Check if value actually changed */
            if ((uint16_t)a3s->numTeams == _diyTournamentPrevValueBackup)
                return;

            /* Compute new group layout */
            {
                uint16_t candidate = (uint16_t)a3s->numTeams;
                uint16_t current = slotA3->divisionFactor;
                GroupLayoutResult r = computeGroupLayoutForTeams(candidate, current, d7);
                if (!r.valid)
                    continue; /* try again */

                a3s->numTeams = (int16_t)candidate;
                slotA3->numTeams = (uint16_t)a3s->numTeams;
                slotA3->isLeagueFormat = r.numGroups;
                slotA3->groups = r.numGroups;
                slotA3->teamsPerGroup = r.groupSize;
            }

            DIYTournament_RecalculateNumStages();
            DesignDIYTournamentOnDraw();

            {
                uint16_t redrawCount = 1;
                DesignDIYTournament_RedrawStageItemsFromBlock(a3, redrawCount);
            }
            CallDrawMultipleItems(2, &_menuEntries[8]);
            return;

restore_first:
            a3s->numTeams = (int16_t)_diyTournamentPrevValueBackup;
            return;
        }
    }

    /* Subsequent stages (d7 > 1): adjust pass-through count at slotA2->divisionFactor */
    _diyTournamentPrevValueBackup = slotA2->divisionFactor;

    for (;;) {
        uint16_t ctrl = _controlMask;
        if (ctrl == 0x81 || ctrl == 0x101) {
            /* Right/down: increment */
            slotA2->divisionFactor += 1;
            if (slotA2->divisionFactor == slotA2->numTeams)
                goto restore_prev;
        } else if (ctrl == 0x41 || ctrl == 0x201) {
            /* Left/up: decrement */
            slotA2->divisionFactor -= 1;
            if ((int16_t)slotA2->divisionFactor < 0)
                goto restore_prev;
            if (slotA2->divisionFactor < slotA2->groups)
                goto restore_prev;
        } else {
            return; /* no recognized input */
        }

        /* Check if value actually changed */
        if (slotA2->divisionFactor == _diyTournamentPrevValueBackup)
            return;

        /* Compute new group layout for next stage */
        {
            uint16_t candidate = slotA2->divisionFactor;
            uint16_t current = slotA3->divisionFactor;
            GroupLayoutResult r = computeGroupLayoutForTeams(candidate, current, d7);
            if (!r.valid)
                continue; /* try again */

            slotA3->isLeagueFormat = r.numGroups;
            slotA3->groups = r.numGroups;
            slotA3->teamsPerGroup = r.groupSize;

            /* Adjust previous stage's group layout if it was knockout */
            if (slotA2->isLeagueFormat == 0) {
                uint16_t d1a = slotA2->groups;
                uint16_t d2a = slotA2->teamsPerGroup;
                uint16_t d6a = slotA2->divisionFactor;
                GroupLayoutValues v = adjustGroupLayoutForMaxTeams(d1a, d2a, d6a, d7);
                slotA2->isLeagueFormat = v.numGroups;
                slotA2->groups = v.numGroups;
                slotA2->teamsPerGroup = v.groupSize;
            }

            slotA2->numTeams = slotA2->divisionFactor;
        }
        /* asm line 50046: move.w $164(a2),$162(a3) */
        slotA3->numTeams = slotA2->divisionFactor;

        DIYTournament_RecalculateNumStages();
        DesignDIYTournamentOnDraw();

        {
            uint16_t redrawCount = 2;
            if (d7 != 6 && slotA3->divisionFactor == 1)
                redrawCount = 3;
            DesignDIYTournament_RedrawStageItemsFromBlock(a2, redrawCount);
        }
        CallDrawMultipleItems(2, &_menuEntries[8]);
        return;

restore_prev:
        slotA2->divisionFactor = _diyTournamentPrevValueBackup;
        return;
    }
}

/* ==========================================================================
 * Chunk 130 — DesignDIYCup Draw & Cup Menu Helpers (10 functions)
 * ========================================================================== */

/* ASM externs for Chunk 130 */
extern uint16_t _diyCupMatchListScrollIndex;
extern uint16_t _diyCupMenuArg0Copy;
extern uint16_t _diyCupMenuArg1;
extern uint16_t _diyCupMenuArg0;
extern uint16_t _diyCupMenuArg2;
extern uint8_t *_diyCupMatchTeamNamePtr1;
extern uint8_t *_diyCupMatchTeamNamePtr2;
extern uint16_t _diyCupMatchListDrawModeFlag;
extern TeamFileEx *_diyCupLastMatchTeam1Ptr;
extern TeamFileEx *_diyCupLastMatchTeam2Ptr;
extern uint16_t _diyCupLastMatchScoreTeam1;
extern uint16_t _diyCupLastMatchScoreTeam2;
extern uint16_t _chooseTeamsResult;
extern volatile uint16_t _seasonUpdateInProgress;
extern volatile uint16_t _fire;

/* ASM string constants for Chunk 130 */
extern uint8_t _aV[];       /* "V" */
extern uint8_t _aMinus[];   /* "-" */
extern uint8_t _aOr[];      /* "OR " */
extern uint8_t _aDraw[];    /* "DRAW" */
extern uint8_t _aReplay[];  /* "REPLAY" */
extern uint8_t _aReplays[]; /* "REPLAYS" */
extern uint8_t _a1stLeg[];  /* "1ST LEG" */
extern uint8_t _a2ndLeg[];  /* "2ND LEG" */
extern uint8_t _aPlayCup[]; /* "PLAY CUP" */
extern const char *_rndStringTable[];     /* const char *[15] */
extern void *_replayStringTable[];  /* const char *[3] */

extern void MenuCheckControls(void);

/* C functions from other modules */
extern void InitCareerVariables(uint16_t gameType);
extern void CopySelectedTeamNumbers(uint16_t count, uint8_t *dest);
extern void InitTeams(void);
extern void GoGetTeamsForPlay(uint8_t *_gameTypeStr, uint8_t *_playWhatStr,
                               uint16_t numTeams, uint16_t showClub,
                               uint16_t showNational, uint16_t showOrigCustom);

/* ---- Chunk 228: DesignDIYCup_BuildMatchListEntryStrings ---- */

/* Helper: resolve team name pointer from competition team table.
 * d0 = byte index, a4 = diyCompetitionStart base.
 * teamOffsetTable[idx] is signed byte offset from selTeamsPtr; the team
 * name field sits at +5 inside each team record, exactly where the
 * `selTeamNameBase` label aliases the buffer (see swos_globals.c) — so
 * `&selTeamNameBase + offset` is the team-name address. The Amiga
 * shorthand `(uint32_t)&selTeamNameBase + offset` truncates the pointer
 * on 64-bit. */
static uint8_t *getTeamNameFromIndex(int8_t idx, uint8_t *comp)
{
    DIYCompetitionEx *compEx = (DIYCompetitionEx *)comp;
    return diy_resolve_team_name(compEx->bracketScratch.teamOffsetTable[(uint16_t)(int16_t)idx]);
}

/* Helper: advance menu entry pointer and set isInvisible = 1 */
static MenuEntry *hideAndAdvance(MenuEntry *e)
{
    e->isInvisible = 1;
    return e + 1;
}

__attribute__((used, externally_visible))
void DesignDIYCup_BuildMatchListEntryStrings(void)
{
    if (_diyCupMatchListDrawModeFlag != 0) {
        /* Draw mode path */
        uint8_t *a4 = (uint8_t *)&_diyCompetitionStart;
    
        MenuEntry *a3 = &_menuEntries[18]; /* +$3F0 */
        uint16_t d7 = (uint16_t)_diyCompetitionStart.base.totalMatchesInRound;
        d7 >>= 1;
        uint8_t *a2 = _diyCompetitionStart.teamGridPairings;
        uint8_t *a5 = _diyCompetitionStart.teamShuffleOrder;
        uint16_t scrollIdx = _diyCupMatchListScrollIndex;
        a5 += scrollIdx * 2;
        uint8_t *a6 = _diyCompetitionStart.matchData.cup.cupRoundResults;
        uint16_t d6 = scrollIdx;
        int16_t d5 = 5;

        for (; d5 >= 0; d5--) {
            if (d6 >= d7) {
                /* Past end — hide 8 entries */
                for (int i = 0; i < 8; i++)
                    a3 = hideAndAdvance(a3);
            } else {
                /* "V" label */
                a3->fg = (uintptr_t)_aV;
                a3->isInvisible = 0;
                a3++;

                int16_t d3 = 1;
                for (; d3 >= 0; d3--) {
                    int8_t d4 = (int8_t)*a5++;
                    int16_t d4w = d4;
                    uint8_t flagByte = a6[(uint16_t)d4w];
                    d4w = (int16_t)(d4w * 2);

                    if (flagByte & 2) {
                        /* Has result */
                        if (!(flagByte & 1)) {
                            /* Team A won */
                            int8_t teamIdx = a2[(uint16_t)d4w];
                            uint8_t *name = getTeamNameFromIndex(teamIdx, a4);
                            uint8_t *dst = (uint8_t *)a3->fg;
                            StringCopy(name, dst);
                            a3->isInvisible = 0;
                            a3++;
                            a3->isInvisible = 1;
                            a3++;
                        } else {
                            /* Team B won */
                            int8_t teamIdx = a2[(uint16_t)d4w + 1];
                            uint8_t *name = getTeamNameFromIndex(teamIdx, a4);
                            uint8_t *dst = (uint8_t *)a3->fg;
                            StringCopy(name, dst);
                            a3->isInvisible = 0;
                            a3++;
                            a3->isInvisible = 1;
                            a3++;
                        }
                    } else {
                        /* No result — show both teams */
                        int8_t teamIdx1 = a2[(uint16_t)d4w];
                        uint8_t *name1 = getTeamNameFromIndex(teamIdx1, a4);
                        uint8_t *dst = (uint8_t *)a3->fg;
                        StringCopy(name1, dst);
                        a3->isInvisible = 0;
                        a3++;

                        /* "OR teamName2" */
                        int8_t teamIdx2 = a2[(uint16_t)d4w + 1];
                        uint8_t *name2 = getTeamNameFromIndex(teamIdx2, a4);
                        dst = (uint8_t *)a3->fg;
                        dst = StringCopy((uint8_t *)_aOr, dst);
                        StringCopy(name2, dst);
                        a3->isInvisible = 0;
                        a3++;
                    }
                }

                /* Hide remaining 3 entries per row + 2 spacers */
                a3->isInvisible = 1; a3++;
                a3->isInvisible = 1; a3++;
                a3->isInvisible = 1; a3++;
            }
            d6++;
        }
        return;
    }

    /* Normal (non-draw) mode */
    uint8_t *a4 = (uint8_t *)&_diyCompetitionStart;

    MenuEntry *a3 = &_menuEntries[18]; /* +$3F0 */
    uint16_t d7 = (uint16_t)_diyCompetitionStart.base.totalMatchesInRound;
    uint8_t *a5 = _diyCompetitionStart.matchData.cup.cupRoundResults;
    uint8_t *a6 = _diyCompetitionStart.teamGridPairings;
    uint16_t scrollIdx = _diyCupMatchListScrollIndex;
    a5 += scrollIdx;
    a6 += scrollIdx * 2;
    uint16_t d6 = scrollIdx;
    int16_t d5 = 5;

    for (; d5 >= 0; d5--) {
        if (d6 >= d7) {
            /* Past end — hide 8 entries */
            for (int i = 0; i < 8; i++)
                a3 = hideAndAdvance(a3);
        } else {
            uint16_t d4 = d6 * 2;

            /* "V" or "-" label */
            a3->fg = (uintptr_t)_aV;
            if (*a5 & 0x80)
                a3->fg = (uintptr_t)_aMinus;
            a3->isInvisible = 0;
            a3++;

            /* Team 1 name */
            int8_t teamIdx1 = (int8_t)a6[0];
            uint8_t *name1 = getTeamNameFromIndex(teamIdx1, a4);
            _diyCupMatchTeamNamePtr1 = name1;
            uint8_t *dst = (uint8_t *)a3->fg;
            StringCopy(name1, dst);
            a3->isInvisible = 0;
            a3++;

            /* Spacer */
            a3->isInvisible = 1;
            a3++;

            /* Team 2 name */
            int8_t teamIdx2 = (int8_t)a6[1];
            uint8_t *name2 = getTeamNameFromIndex(teamIdx2, a4);
            _diyCupMatchTeamNamePtr2 = name2;
            dst = (uint8_t *)a3->fg;
            StringCopy(name2, dst);
            a3->isInvisible = 0;
            a3++;

            /* Spacer */
            a3->isInvisible = 1;
            a3++;

            if (*a5 & 0x80) {
                /* Has result — show scores: cupRoundResults+0x40 (second-half score region).
                 * packedGoals was written here host-native via *(uint16_t *)&...=packedGoals
                 * (diy_competition.c:10257), so (packed>>8)=team1Score, (packed&0xFF)=team2Score.
                 * The previous byte access (scoreBase[d4], scoreBase[d4+1]) assumed Amiga BE
                 * byte order — on LE x86 that returned the scores swapped, so the cup match
                 * list showed "LAZIO 1-4 AC MILAN" when reality was LAZIO 4-1 AC MILAN. */
                uint8_t *scoreBase = (uint8_t *)&_diyCompetitionStart.matchData.cup.cupRoundResults[0x40];
                uint16_t packed = *(uint16_t *)&scoreBase[d4];
                int16_t score1 = (int8_t)(packed >> 8);
                *(int16_t *)&a3->fg = score1;
                a3->isInvisible = 0;
                a3++;

                int16_t score2 = (int8_t)(packed & 0xFF);
                *(int16_t *)&a3->fg = score2;
                a3->isInvisible = 0;
                a3++;
            } else {
                /* No result — hide score entries */
                a3->isInvisible = 1;
                a3++;
                a3->isInvisible = 1;
                a3++;
            }

            /* Match result string.
             * ASM loads: d4 = goals (0xCA = cupRoundResults+0x40), d5 = aggregate (0x14E = _bss_2E0AE),
             * d6 = penalty (0x1CE = leagueSectionState.phaseStartMonths). All three are score halves of
             * the cup bracket result region. BuildMatchResultString expects: d4=leg2(goals), d5=leg1(agg),
             * d6=pens(penalty). Typed field access keeps the 64-bit struct shift correct (was
             * `a4 + 0x14E` / `+ 0x1CE` previously, which underflow 4 bytes on 64-bit due to
             * DIYCompetition.namePtr growth). */
            {
                uint16_t *goalsPtr = (uint16_t *)&_diyCompetitionStart.matchData.cup.cupRoundResults[0x40];
                uint16_t goals = goalsPtr[d4 / 2];
                uint16_t *aggPtr = _diyCompetitionStart.cupAggregateScores;
                uint16_t agg = aggPtr[d4 / 2];
                uint16_t *penPtr = (uint16_t *)_diyCompetitionStart.leagueSectionState.phaseStartMonths;
                uint16_t pen = penPtr[d4 / 2];
                uint8_t flags = *a5;

                uint8_t *resultStr = BuildMatchResultString(
                    0, goals, agg, pen,
                    _diyCupMatchTeamNamePtr1,
                    _diyCupMatchTeamNamePtr2,
                    (uint16_t)flags);

                a3->isInvisible = 0;
                dst = (uint8_t *)a3->fg;
                StringCopy(resultStr, dst);
                a3++;
            }
        }

        a6 += 2;
        a5++;
        d6++;
    }
}

/* DesignDIYCupOnDraw — draw callback for cup design menu (SWOS2.s line 44793)
 * Iterates cup rounds, configures menu entries with round names and values. */
__attribute__((used, externally_visible))
void DesignDIYCupOnDraw(void)
{
    DIYCompetitionEx *comp = &_diyCompetitionStart;
#ifdef SWOS_SDL_BUILD
    extern int Expanded_OGWorld_BoliviaKOViewing(void);
    const int boliviaStages=Expanded_OGWorld_BoliviaKOViewing();
#else
    const int boliviaStages=0;
#endif

    MenuEntry *entry9 = &_menuEntries[9];   /* menuEntries+$1F8 */

    /* Entry 9: show and write play-each-team value via double indirection */
    entry9->isInvisible = 0;
    uint16_t *numericPtr = *(uint16_t **)(uintptr_t)entry9->fg;
    *numericPtr = (uint16_t)comp->base.playEachTeam;

    /* Entry 11: show and write numRounds */
    MenuEntry *entry11 = &_menuEntries[11]; /* menuEntries+$268 */
    entry11->isInvisible = 0;
    entry11->fgWord = (uint16_t)(comp->base.numRounds +
                                  (boliviaStages?1:0));

    /* Entries 18+ : loop over 6 round slots (d7 = 0,2,4,6,8,10) */
    MenuEntry *a4 = &_menuEntries[18];      /* menuEntries+$3F0 */
    uint16_t d7 = 0;
    uint16_t d6 = boliviaStages?16u:(uint16_t)comp->base.numTeams;
    uint16_t d5 = 0;

    while (d7 < 0x0C) {
        uint16_t roundIdx = d7 >> 1;
#ifdef SWOS_SDL_BUILD
        if (boliviaStages && roundIdx==0u) {
            /* Viewer-only reconstruction of the REAL 2026 first stage.
             * 64 native OG games: 48 within the four groups plus 16
             * cross-group derbies. The following three visible rows
             * remain the original 8/4/2-club OG knockout stage.
             * Never add a synthetic round to the game state. */
            static const char *const labels[4]={
                "4 GROUPS OF 4", "3 PTS",
                "6+2 DERBIES", "TOP 2 QUALIFY"
            };
            a4->isInvisible=0;
            a4->content=ENTRY_STRING;
            a4->fg=(uintptr_t)labels[0];
            ++a4;
            a4->isInvisible=0;
            a4->fgWord=16u;
            ++a4;
            for(unsigned i=1u;i<4u;++i) {
                a4->isInvisible=0;
                a4->content=ENTRY_STRING;
                a4->fg=(uintptr_t)labels[i];
                ++a4;
            }
            d6>>=1;
            d7+=2;
            continue;
        }
#endif
        if(boliviaStages) --roundIdx;
        if (roundIdx < (uint16_t)comp->base.numRounds) {
            /* Active round: show entries */
            a4->isInvisible = 0;
            uint16_t d1 = *(uint16_t *)&_diyCompetitionStart.base.numRounds; /* DIY_COMPETITION_FIELD_3A+$20 */
            uint16_t d2 = *(uint16_t *)&_diyCompetitionStart.base.subRoundCounter; /* DIY_COMPETITION_FIELD_3A+$22 */
            const char *roundStr = GetNextCupRoundString(roundIdx, d1, d2);
#ifdef SWOS_SDL_BUILD
            /* The career calendar uses this SAME phase name table;
             * bracket stage remains the original OG round index. */
            if(boliviaStages)
                roundStr=BoliviaCup_PhaseName(
                    BOLIVIA_CUP_PHASE_QUARTER+(unsigned)roundIdx);
#endif
            a4->fg = (uintptr_t)roundStr;
            a4++;

            /* Number of teams in this round */
            a4->isInvisible = 0;
            a4->fgWord = d6;
            a4++;

            /* Knockout type: double indirection write */
            a4->isInvisible = 0;
            numericPtr = *(uint16_t **)(uintptr_t)a4->fg;
            *numericPtr = comp->matchData.cup.roundLegs[roundIdx];
            a4++;

            /* Check if knockout type == 2 (aggregate) */
            if (comp->matchData.cup.roundLegs[roundIdx] == 2)
                d5 = 1;

            /* Qualifiers: double indirection write */
            a4->isInvisible = 0;
            numericPtr = *(uint16_t **)(uintptr_t)a4->fg;
            *numericPtr = comp->matchData.cup.roundExtraTime[roundIdx];
            a4++;

            /* Byes: double indirection write */
            a4->isInvisible = 0;
            numericPtr = *(uint16_t **)(uintptr_t)a4->fg;
            *numericPtr = comp->matchData.cup.roundPenalties[roundIdx];
            a4++;
        } else {
            /* Inactive round: hide all 5 entries */
            a4->isInvisible = 1; a4++;
            a4->isInvisible = 1; a4++;
            a4->isInvisible = 1; a4++;
            a4->isInvisible = 1; a4++;
            a4->isInvisible = 1; a4++;
        }

        d6 >>= 1;
        d7 += 2;
    }

    /* If no aggregate round found, hide entry 9 */
    if (d5 == 0)
        _menuEntries[9].isInvisible = 1;
}

/* DesignDIYCupOnSelect48 — play cup callback (SWOS2.s line 44659) */
__attribute__((used, externally_visible))
void DesignDIYCupOnSelect48(void)
{
    uint16_t numTeams = *(uint16_t *)&_diyCompetitionStart.base.numTeams; /* DIY_COMPETITION_NUMTEAMS */
    uint8_t *teamListPtr = (uint8_t *)_diyCompetitionStart.base.competitionName; /* DIY_COMPETITION_FIELD_2 + 2 */

    GoGetTeamsForPlay(teamListPtr, _aPlayCup, numTeams, 1, 1, 1);

    if (_chooseTeamsResult == 0) {
        SetExitMenuFlag();
        return;
    }

    InitCareerVariables(1);
    CopySelectedTeamNumbers(numTeams, (uint8_t *)_diyCompetitionStart.cupTeamIds);
    DIY_InitCupBracketState();
    DIY_ShuffleTeamGridPairs();
    InitTeams();
    ShowDIYCupMenuWithParams(0, 0, 0);
    DIY_CopyCompetitionStartToCompetitionFileBuffer();
    SetExitMenuFlag();
}

/* DesignDIYCup_UpdateRoundOptionsVisibility — toggle scroll button visibility (SWOS2.s line 45931) */
__attribute__((used, externally_visible))
void DesignDIYCup_UpdateRoundOptionsVisibility(void)
{
    uint16_t d0 = *(uint16_t *)&_diyCompetitionStart.base.totalMatchesInRound; /* DIY_COMPETITION_FIELD_3A+$18 */

    if (_diyCupMatchListDrawModeFlag != 0)
        d0 >>= 1;

    if (d0 <= 6) {
        _menuEntries[16].isInvisible = 1; /* menuEntries+$380 */
        _menuEntries[17].isInvisible = 1; /* menuEntries+$3B8 */
    } else {
        _menuEntries[16].isInvisible = 0;
        _menuEntries[17].isInvisible = 0;
    }
}

/* DesignDIYCup_BuildMenuTitleString — build cup menu title (SWOS2.s line 45949)
 * Concatenates: competition name + round name + optional replay/leg suffix */
__attribute__((used, externally_visible))
void DesignDIYCup_BuildMenuTitleString(void)
{

    uint8_t *a2 = (uint8_t *)&_diyCompetitionStart;
    uint8_t *dst = (uint8_t *)_menuEntries[0].fg;

    /* Copy competition name (at offset 4) */
    dst = StringCopy(a2 + 4, dst);
    *dst++ = ' ';

    if (_diyCompetitionStart.base.hasGroups != 0) {
        /* Tournament continuation path: use GetCupRoundString with diyFileBufferCopy */
        DIYCompetition *bufS = &_diyFileBufferCopy.header;
        uint16_t d0 = (uint16_t)bufS->roundComplete;  /* 0x54 */
        uint16_t d1 = 0;
        uint16_t d2 = (uint16_t)bufS->totalMatchesInRound;  /* 0x52 */
        uint16_t d3 = (uint16_t)_diyCompetitionStart.base.totalMatchesInRound * 2;
        /* +0x15A = first slot record's _pad_00 word */
        uint16_t d4 = *(uint16_t *)_diyFileBufferCopy.slots->_pad_00;
        const char *roundStr = GetCupRoundString(d0, d1, d2, d3, d4);
        dst = StringCopy((const uint8_t *)roundStr, dst);
        /* Fall through to replay/leg check */
    } else {
        /* Direct cup path */
        uint16_t d0 = (uint16_t)_diyCompetitionStart.base.currentRoundIndex;  /* 0x58 */

        if (_diyCupMatchListDrawModeFlag != 0) {
            /* Draw mode */
            d0 += 1;
            uint16_t d1 = (uint16_t)_diyCompetitionStart.base.numRounds;  /* 0x5A */
            uint16_t d2 = (uint16_t)_diyCompetitionStart.base.subRoundCounter;  /* 0x5C */
            const char *roundStr = GetNextCupRoundString(d0, d1, d2);
            dst = StringCopy((const uint8_t *)roundStr, dst);
            *dst++ = ' ';
            dst = StringCopy(_aDraw, dst);
            *dst = 0;
            return;
        }

        /* Normal mode */
        uint16_t d1 = (uint16_t)_diyCompetitionStart.base.numRounds;  /* 0x5A */
        uint16_t d2 = (uint16_t)_diyCompetitionStart.base.subRoundCounter;  /* 0x5C */
        const char *roundStr = GetNextCupRoundString(d0, d1, d2);
        dst = StringCopy((const uint8_t *)roundStr, dst);
        if (!roundStr[0])
            dst--;              /* (no round name -- a world's single-round play-off: no space) */
        /* Fall through to replay/leg check */
    }

    /* Check for replay suffix (groupSectionFlag doubles as replay counter here) */
    uint16_t replayCount = ((DIYCompetitionEx *)a2)->bracketScratch.groupSectionFlag;
    if (replayCount != 0) {
        const uint8_t *replayStr;

        if (replayCount > 3) {
            /* Many replays */
            if (_diyCompetitionStart.base.totalMatchesInRound == 1)
                replayStr = _aReplay;  /* "REPLAY" */
            else
                replayStr = _aReplays; /* "REPLAYS" */
        } else {
            /* Table lookup: 1-3 replays */
            const char **table;
            if (_diyCompetitionStart.base.totalMatchesInRound == 1)
                table = &_rndStringTable[12]; /* rndStringTable+$30 = element 12 */
            else
                table = (const char **)_replayStringTable;
            replayStr = (const uint8_t *)table[replayCount - 1];
        }

        *dst++ = ' ';
        dst = StringCopy(replayStr, dst);
        *dst = 0;
        return;
    }

    /* Check for leg suffix */
    if (((DIYCompetitionEx *)a2)->matchData.cup.competitionFormat == 1) {
        *dst++ = ' ';
        dst = StringCopy(_a2ndLeg, dst); /* "2ND LEG" */
    } else if (((DIYCompetitionEx *)a2)->matchData.cup.roundFormat == 2) {
        *dst++ = ' ';
        dst = StringCopy(_a1stLeg, dst); /* "1ST LEG" */
    }

    *dst = 0;
}

/* DesignDIYCup_UpdateCurrentMatchTeamEntryStrings — update team name entries (SWOS2.s line 46158)
 * Inlines DIY_GetCurrentMatchTeamSlots logic to get team slot pointers. */
__attribute__((used, externally_visible))
void DesignDIYCup_UpdateCurrentMatchTeamEntryStrings(void)
{
    /* Inline DIY_GetCurrentMatchTeamSlots: compute two team slot pointers */
    DIYCompetitionEx *baseEx = &_diyCompetitionStart;
    uint8_t *base = (uint8_t *)baseEx;
    uint16_t idx = baseEx->matchData.cup.currentMatchIndex;
    uint16_t idx2 = idx * 2;
    int8_t slot1 = (int8_t)baseEx->teamGridPairings[idx2];
    int8_t slot2 = (int8_t)baseEx->teamGridPairings[idx2 + 1];

    MenuEntry *e = &_menuEntries[11]; /* menuEntries+$268 */

    /* Entry 11: "V" separator, visible */
    e->isInvisible = 0;
    e->fg = (uintptr_t)_aV;
    e++;

    /* Entry 12: team 1 name, visible. See getTeamNameFromIndex for the
     * `&selTeamNameBase + offset` rationale (Amiga shorthand truncates
     * the pointer on 64-bit). */
    e->isInvisible = 0;
    uint8_t *teamName1 = diy_resolve_team_name(baseEx->bracketScratch.teamOffsetTable[(int16_t)slot1]);
    e->fg = (uintptr_t)teamName1;
    e++;

    /* Entry 13: team 2 name, visible */
    e->isInvisible = 0;
    uint8_t *teamName2 = diy_resolve_team_name(baseEx->bracketScratch.teamOffsetTable[(int16_t)slot2]);
    e->fg = (uintptr_t)teamName2;
    e++;

    /* Entry 14: hidden */
    e->isInvisible = 1;
    e++;

    /* Entry 15: hidden */
    e->isInvisible = 1;
}

/* DesignDIYCup_DrawCurrentMatchTeamEntries — update strings and draw (SWOS2.s line 46148) */
__attribute__((used, externally_visible))
void DesignDIYCup_DrawCurrentMatchTeamEntries(void)
{
    DesignDIYCup_UpdateCurrentMatchTeamEntryStrings();
    CallDrawMenuItem(&_menuEntries[1]);   /* menuEntries+$38 = entry 1 */
    CallDrawMultipleItems(5, &_menuEntries[11]); /* menuEntries+$268 = entry 11 */
}

/* DesignDIYCup_HideCurrentMatchTeamEntries — hide team entries 11-15 (SWOS2.s line 46243) */
__attribute__((used, externally_visible))
void DesignDIYCup_HideCurrentMatchTeamEntries(void)
{
    MenuEntry *e = &_menuEntries[11]; /* menuEntries+$268 */
    e->isInvisible = 1; e++;
    e->isInvisible = 1; e++;
    e->isInvisible = 1; e++;
    e->isInvisible = 1; e++;
    e->isInvisible = 1;
}

/* DesignDIYCup_UpdateMatchListScrollAndRebuildStrings — adjust scroll and rebuild (SWOS2.s line 46190)
 * Returns non-zero if strings were rebuilt (caller should redraw). */
__attribute__((used, externally_visible))
int16_t DesignDIYCup_UpdateMatchListScrollAndRebuildStrings(void)
{
    if (_diyCupMatchListDrawModeFlag != 0) {
        _diyCupMatchListScrollIndex = 0;
        DesignDIYCup_BuildMatchListEntryStrings();
        return 1;
    }

    /* Calculate target scroll position */
    uint16_t d0 = 0;
    if (_diyCupMenuArg0Copy != 0) {
        uint16_t totalMatches = *(uint16_t *)&_diyCompetitionStart.base.totalMatchesInRound; /* DIY_COMPETITION_FIELD_3A+$18 */
        if (totalMatches > 6) {
            d0 = _diyCompetitionStart.matchData.league.leagueMinSubstitutes;
            if (_diyCupMenuArg0Copy != 1) {
                d0 -= 1;
                if ((int16_t)d0 < 0) {
                    d0 = totalMatches - 1;
                }
            }
        }
    }

    /* Adjust scroll index to keep target visible in window of 3 */
    uint16_t changed = 0;

    /* Shrink loop: scroll down if target is above window */
    for (;;) {
        uint16_t windowEnd = _diyCupMatchListScrollIndex + 3;
        if (d0 >= windowEnd)
            break;
        if (_diyCupMatchListScrollIndex == 0)
            break;
        _diyCupMatchListScrollIndex -= 1;
        changed = 1;
    }

    /* Grow loop: scroll up if target is below window */
    for (;;) {
        uint16_t windowEnd = _diyCupMatchListScrollIndex + 3;
        if (d0 <= windowEnd)
            break;
        uint16_t maxScroll = *(uint16_t *)&_diyCompetitionStart.base.totalMatchesInRound - 6;
        if (_diyCupMatchListScrollIndex == maxScroll)
            break;
        _diyCupMatchListScrollIndex += 1;
        changed = 1;
    }

    if (changed != 0) {
        DesignDIYCup_BuildMatchListEntryStrings();
        return 1;
    }
    return 0;
}

/* DesignDIYCup_UpdateMatchListAndRedrawIfNeeded — scroll + conditional redraw (SWOS2.s line 46181) */
__attribute__((used, externally_visible))
void DesignDIYCup_UpdateMatchListAndRedrawIfNeeded(void)
{
    if (DesignDIYCup_UpdateMatchListScrollAndRebuildStrings() != 0)
        DrawMenu();
}

/* DesignDIYCup_UpdateCurrentMatchResultHeaderEntries — show result header (SWOS2.s line 46737)
 * IDA bug: ($2A96).w = menuEntries[11] (absolute short address, should be symbolic). */
__attribute__((used, externally_visible))
void DesignDIYCup_UpdateCurrentMatchResultHeaderEntries(void)
{
    TeamFileEx *team1 = _diyCupLastMatchTeam1Ptr;
    TeamFileEx *team2 = _diyCupLastMatchTeam2Ptr;
    uint16_t score1 = _diyCupLastMatchScoreTeam1;
    uint16_t score2 = _diyCupLastMatchScoreTeam2;

    MenuEntry *e = &_menuEntries[11]; /* ($2A96).w = menuEntries+$268 = entry 11 */

    /* Entry 11: "-" separator */
    e->isInvisible = 0;
    e->fg = (uintptr_t)_aMinus;
    e++;

    /* Entry 12: team 1 name */
    e->fg = (uintptr_t)team1->team.teamName;
    e->isInvisible = 0;
    e++;

    /* Entry 13: team 2 name */
    e->fg = (uintptr_t)team2->team.teamName;
    e->isInvisible = 0;
    e++;

    /* Entry 14: team 1 score */
    e->fgWord = score1;
    e->isInvisible = 0;
    e++;

    /* Entry 15: team 2 score */
    e->fgWord = score2;
    e->isInvisible = 0;
}

/* ==========================================================================
 * Chunk 131 — DesignDIYLeague remaining + DIYCup menu helpers (12 functions)
 * ========================================================================== */

extern uint16_t _diyPitchTypeOrSeason_1;
extern uint8_t _diyCupMenu[];
extern uint16_t _writeOnlyVar01;
extern uint8_t _aPlayLeague[];       /* "PLAY LEAGUE" */
extern uint8_t _aWinnerQualifie[];   /* "WINNER QUALIFIES" */
extern uint8_t _aTop0Qualify[];      /* "TOP %0 QUALIFY" */
extern uint8_t _aTeamsPromoted0[];   /* "TEAMS PROMOTED  %0" */
extern uint8_t _aTeamsPromoted0_0[]; /* "TEAMS PROMOTED  %0   TEAMS IN PLAYOFFS ..." */
extern uint8_t _aTeamsRelegated[];   /* "TEAMS RELEGATED  %0" */
extern uint8_t _aTeamsRelegated_0[]; /* "TEAMS RELEGATED  %0   TEAMS IN PLAYOFFS..." */
/* ---- Chunk 228: DesignDIYCup_UpdateMenuEntriesVisibilityAndSelection ---- */
extern uint8_t _aNextRoundDraw[];   /* "NEXT ROUND DRAW" */
extern uint8_t _aPlayReplays[];     /* "PLAY REPLAYS" */
extern uint8_t _a2ndLegRound[];     /* "2ND LEG ROUND" */
extern uint8_t _aNextRound[];       /* "NEXT ROUND" */
extern uint8_t _aNextMatch[];       /* "NEXT MATCH" */
extern uint16_t _fireResetFlag;

__attribute__((used, externally_visible))
void DesignDIYCup_UpdateMenuEntriesVisibilityAndSelection(void)
{
    if (_diyCupMenuArg1 != 0) {
        /* Hide entries 1-8 (offsets $38..$1C8 from menuEntries+$38) */
        MenuEntry *a0 = &_menuEntries[1];
        a0->isInvisible = 1;
        a0[1].isInvisible = 1;
        a0[2].isInvisible = 1;
        a0[3].isInvisible = 1;
        a0[4].isInvisible = 1;
        a0[5].isInvisible = 1;
        a0[6].isInvisible = 1;
        a0[7].isInvisible = 1;
        return;
    }


    uint16_t field4A = (uint16_t)_diyCompetitionStart.base.menuState;  /* 0x4A */

    if (field4A == 6) {
        /* Competition complete */
        if (_diyCupMenuArg0 == 0)
            _fireResetFlag = 1;

        _menuEntries[1].isInvisible = 1;
        MenuEntry *e3 = &_menuEntries[3];
        e3->isInvisible = 1;
        e3[1].isInvisible = 1;
        e3[2].isInvisible = 1;
        MenuEntry *e6 = &_menuEntries[6];
        e6->isInvisible = 1;
        e6[1].isInvisible = 1;
        e6[2].isInvisible = 1;
        SetCurrentEntry(10);
        goto check_arg2;
    }

    if (field4A == 0) {
        if ((int16_t)_diyCupMenuArg0Copy <= 0) {
            _menuEntries[1].fg = (uintptr_t)_aNextMatch;
            goto show_entry1_hide_rest;
        }
        goto show_match_entries;
    }

    if (field4A == 1) {
        _fireResetFlag = 1;
        _menuEntries[1].fg = (uintptr_t)_a2ndLegRound;
        goto show_entry1_hide_rest;
    }

    if (field4A == 2) {
        _fireResetFlag = 1;
        _menuEntries[1].fg = (uintptr_t)_aNextRoundDraw;
        goto show_entry1_hide_rest;
    }

    if (field4A == 3) {
        _fireResetFlag = 1;
        _menuEntries[1].fg = (uintptr_t)_aPlayReplays;
        goto show_entry1_hide_rest;
    }

    if (field4A == 4) {
        _fireResetFlag = 1;
        _menuEntries[1].fg = (uintptr_t)_aNextRound;
        goto show_entry1_hide_rest;
    }

    /* Default: field4A >= 5 (but != 6) */
    _fireResetFlag = 1;
    _menuEntries[1].fg = (uintptr_t)_aNextRound;

show_entry1_hide_rest:
    _menuEntries[1].isInvisible = 0;
    {
        MenuEntry *e3 = &_menuEntries[3];
        e3->isInvisible = 1;
        e3[1].isInvisible = 1;
        e3[2].isInvisible = 1;
        MenuEntry *e6 = &_menuEntries[6];
        e6->isInvisible = 1;
        e6[1].isInvisible = 1;
        e6[2].isInvisible = 1;
    }
    SetCurrentEntry(1);
    goto check_arg2;

show_match_entries:
    _menuEntries[1].isInvisible = 1;
    {
        uint16_t cmpResult = DIY_CompareCurrentMatchTeamCategories();
        if (cmpResult == 0 || cmpResult == 1) {
            /* Show entries 6-8, hide entries 3-5 */
            MenuEntry *e6 = &_menuEntries[6];
            e6->isInvisible = 0;
            e6[1].isInvisible = 0;
            e6[2].isInvisible = 0;
            _menuEntries[7].isInvisible = 1;
            MenuEntry *e3 = &_menuEntries[3];
            e3->isInvisible = 1;
            e3[1].isInvisible = 1;
            e3[2].isInvisible = 1;

            if (_careerLoadedFlag != 0) {
                _menuEntries[6].isInvisible = 1;
                _menuEntries[7].isInvisible = 1;
                /* Copy x coordinate from entry 6 to entry 8 */
                _menuEntries[8].x = _menuEntries[6].x;
                _menuEntries[8].dwHeight = 0xCA;
            }
            SetCurrentEntry((uint16_t)_diyCompetitionStart.base.slotStateC);  /* 0x42 */
        } else {
            /* Show entries 3-5, hide entries 6-8 */
            MenuEntry *e3 = &_menuEntries[3];
            e3->isInvisible = 0;
            e3[1].isInvisible = 0;
            e3[2].isInvisible = 0;
            _menuEntries[4].isInvisible = 1;
            MenuEntry *e6 = &_menuEntries[6];
            e6->isInvisible = 1;
            e6[1].isInvisible = 1;
            e6[2].isInvisible = 1;
            SetCurrentEntry((uint16_t)_diyCompetitionStart.base.slotStateA);  /* 0x3E */
        }
        goto check_arg2;
    }

check_arg2:
    if (_diyCupMenuArg2 != 0) {
        _diyCupMenuArg2 = 0;
        _fireResetFlag = 0;
        /* arg2=1 is set by Career_PlayMatchMenuLoop (via d2=1 → arg2=1
         * in ShowDIYCupMenuWithParams). The original asm slams the
         * cursor to entry 10 (aExit) here. For the modern user the
         * expected behaviour is "PLAY MATCH brings up the cup fixture
         * menu with the cursor on MATCH so a second fire press starts
         * the game" — landing on EXIT means the user has to navigate
         * to MATCH manually, defeating the point of PLAY MATCH being
         * a shortcut. In career mode put the cursor on slotStateA
         * (= 3 = aMatch); outside career stay asm-faithful.
         *
         * Use gameType == GAME_TYPE_CAREER (4), NOT careerLoadedFlag
         * — that flag is only set by the season auto-advance helpers
         * and is 0 during the user's own match. */
        extern uint16_t _gameType;
        if (_gameType == 4 /* GAME_TYPE_CAREER */)
            SetCurrentEntry((uint16_t)_diyCompetitionStart.base.slotStateA);
        else
            SetCurrentEntry(10);
    }
}

/* ================================================================
 * Chunk 229 — DIYLeagueTournamentOnRestore + DIYLeagueTournament16BeforeDraw
 * ================================================================ */

extern uint16_t _diyLeagueTournament_fixtureRowHeight;
extern uint16_t _diyLeagueTournament_fixtureRowYStep;
extern void *_groupStringTable[];
extern uint16_t _diyFixtureViewMode;
extern uint16_t _numDiyResults;
extern uint16_t _currentDiyLine;
extern uint16_t _diyLeagueTournament_viewOptionsAvailable;
extern uint16_t _highlightedLeagueTeamId;

/* DIYLeagueTournamentOnRestore — menu onReturn callback for DIY league/tournament menu */
/* Rebuilds title string, adjusts entry heights for >22 teams, computes fixture row count */
/* The table screen's shape: the league's groups and clubs a group, or a split league's pages
 * (more than 22 clubs: its zones, league_split.c). */
static uint16_t table_groups(void)
{
    uint16_t g, n;
    return LeagueSplit_Pages(&g, &n) ? g : (uint16_t)_diyCompetitionStart.base.matchPairsPerRound;
}

static uint16_t table_per_group(void)
{
    uint16_t g, n;
    return LeagueSplit_Pages(&g, &n) ? n : (uint16_t)_diyCompetitionStart.base.totalMatchesInRound;
}

__attribute__((used, externally_visible))
void DIYLeagueTournamentOnRestore(void)
{
#ifdef SWOS_SDL_BUILD
    if(s_ceBoardInAction) {
        /* Re-run by ce_board_action once the CE board image is back. */
        s_ceBoardRestorePending=1;
        return;
    }
#endif

    uint8_t *comp = (uint8_t *)&_diyCompetitionStart;  /* raw pointer for name data access */

    /* If halfTeams == 1, adjust bg color of entry 16 */
    if (table_groups() == 1) {
        MenuEntry *a0 = &_menuEntries[16];
        a0->bgColor = (a0->bgColor & 0xFFF0) | 0; /* PINK_TO_BROWN_0 = 0 */
    }

    /* Branch on diyFixtureViewMode */
    if (_diyFixtureViewMode != 0) {
        if ((int16_t)_diyFixtureViewMode < 0) {
            DIYSetTeamNamesAndResults();
        } else {
            DIYLeagueTournament_SetupCurrentFixtureTeamNames();
        }
    } else {
        /* Hide entries 11-15 */
        _menuEntries[11].isInvisible = 1;
        _menuEntries[12].isInvisible = 1;
        _menuEntries[13].isInvisible = 1;
        _menuEntries[14].isInvisible = 1;
        _menuEntries[15].isInvisible = 1;
    }

    /* Build title string */
    {
        uint8_t *a1 = (uint8_t *)_menuEntries[0].fg;
        uint8_t *titleSrc = comp + 4;
        a1 = StringCopy(titleSrc, a1);

        if (_diyCompetitionStart.base.hasGroups != 0) {
            *a1++ = ' ';
            uint16_t d0 = (uint16_t)_diyCompetitionStart.base.menuState;
            uint16_t d1 = (uint16_t)_diyCompetitionStart.base.matchPairsPerRound;
            uint16_t d2 = (uint16_t)_diyCompetitionStart.base.roundIterator;
            uint16_t d3 = (uint16_t)_diyCompetitionStart.base.numTeams;
            const char *roundStr = GetCupRoundString(d0, d1, d2, d3, 0);
            a1 = StringCopy((const uint8_t *)roundStr, a1);
        }
    }

    /* Hide entries 16-23 */
    {
        MenuEntry *a0 = &_menuEntries[16];
        int16_t d0;
        for (d0 = 7; d0 >= 0; d0--) {
            a0->isInvisible = 1;
            a0++;
        }
    }

    /* Set default fixture row dimensions */
    _diyLeagueTournament_fixtureRowHeight = 6;
    _diyLeagueTournament_fixtureRowYStep = 7;

    uint16_t numTeamsPerGroup = table_per_group();

    /* If numTeamsPerGroup > 22, adjust menu entry dimensions */
    if (numTeamsPerGroup > 22) {
        _menuEntries[0].dwHeight = 9;

        /* Add 5 to y, subtract 5 from dwHeight for entries 1-8 */
        {
            MenuEntry *a0 = &_menuEntries[1];
            int16_t d0;
            for (d0 = 7; d0 >= 0; d0--) {
                a0->y += 5;
                a0->dwHeight -= 5;
                a0++;
            }
        }

        /* Adjust entries 9 and 10 */
        _menuEntries[9].y += 5;
        _menuEntries[9].dwHeight -= 5;
        _menuEntries[10].y += 5;
        _menuEntries[10].dwHeight -= 5;

        /* Add 6 to y for entries 11-15 */
        {
            MenuEntry *a0 = &_menuEntries[11];
            int16_t d0;
            for (d0 = 4; d0 >= 0; d0--) {
                a0->y += 6;
                a0++;
            }
        }

        /* Set dwHeight=7 for entries 24-30 */
        {
            MenuEntry *a0 = &_menuEntries[24];
            int16_t d0;
            for (d0 = 6; d0 >= 0; d0--) {
                a0->dwHeight = 7;
                a0++;
            }
        }

        /* Set dwHeight=7 for entries 16-23 */
        {
            MenuEntry *a0 = &_menuEntries[16];
            int16_t d0;
            for (d0 = 7; d0 >= 0; d0--) {
                a0->dwHeight = 7;
                a0++;
            }
        }
    }

    /* Compute number of fixture rows that fit */
    {
        int16_t d1 = _menuEntries[11].y;
        int16_t d2 = _menuEntries[0].y + _menuEntries[0].dwHeight;
        d1 -= d2;

        uint16_t d3 = numTeamsPerGroup;
        d3 *= _diyLeagueTournament_fixtureRowYStep;
        d3 += _menuEntries[16].dwHeight + 1;

        uint16_t d0 = (uint16_t)((uint32_t)(uint16_t)d1 / d3);
        if (d0 > table_groups())
            d0 = table_groups();
        _numDiyResults = d0;

        uint16_t d4 = d3 * _numDiyResults;
        int16_t d5 = d1 - d4;
        int32_t d5ext = (int16_t)d5;
        d5 = (uint16_t)((uint32_t)d5ext / (uint16_t)(_numDiyResults + 1));

        MenuEntry *a0 = &_menuEntries[16];
        int16_t i;
        for (i = _numDiyResults - 1; i >= 0; i--) {
            a0->isInvisible = 0;
            d2 += d5;
            a0->y = d2;
            d2 += d3;
            a0++;
        }

        /* If halfTeams == numDiyResults, hide scroll buttons */
        if (table_groups() == _numDiyResults) {
            _menuEntries[40].isInvisible = 1;
            _menuEntries[41].isInvisible = 1;
        }
    }

    /* If diyCompetitionStart.matchData.league.hasGroupsDiy, adjust some entries */
    if (_diyCompetitionStart.matchData.league.hasGroupsDiy != 0) {
        {
            MenuEntry *a0 = &_menuEntries[11];
            int16_t d0;
            for (d0 = 4; d0 >= 0; d0--) {
                a0->y -= 80;
                a0++;
            }
        }

        /* Hide entries 31-39 */
        {
            MenuEntry *a0 = &_menuEntries[31];
            a0[0].isInvisible = 1;
            a0[1].isInvisible = 1;
            a0[2].isInvisible = 1;
            a0[3].isInvisible = 1;
            a0[4].isInvisible = 1;
            a0[5].isInvisible = 1;
            a0[6].isInvisible = 1;
            a0[7].isInvisible = 1;
            a0[8].isInvisible = 1;
        }
        _menuEntries[9].isInvisible = 1;

        /* Widen entries 3 and 5 */
        _menuEntries[3].dwWidth += 25;
        _menuEntries[5].x += 25;
        _menuEntries[5].dwWidth += 25;
    }

    DIYLeagueTournament_UpdateMenuEntryVisibilityAndFocus();
    /* nullsub_15 — does nothing */
    DIYLeagueTournament_EnsureCurrentFixtureVisible();
}

/* DIYLeagueTournament16BeforeDraw — beforeDraw callback for fixture display entries 16-23 */
/* Draws league table rows and fixture rows for the current group */
__attribute__((used, externally_visible))
void DIYLeagueTournament16BeforeDraw(MenuEntry *entry)
{
#ifdef SWOS_SDL_BUILD
    if(s_ceBoardInAction)return; /* never draw the original zero table */
#endif

    uint8_t *comp = (uint8_t *)&_diyCompetitionStart;  /* raw pointer for extended buffer access */
    int16_t d7 = entry->ordinal - 16 + _currentDiyLine;
    uint16_t numTeamsPerGroup = table_per_group();

    /* Set group string if halfTeams != 1 */
    if (table_groups() != 1) {
        entry->fg = (uintptr_t)_groupStringTable[d7];
    }
    const int32_t lpTable = LeaguePhase_Showing();     /* (a world's league phase: one table of 36) */
    if (lpTable)
        entry->fg = (uintptr_t)LeaguePhase_PageHeader(d7);

    int16_t d2 = entry->y;

    /* Setup entries 24-30: set isInvisible and y */
    {
        MenuEntry *a0 = &_menuEntries[24];
        int16_t d0;
        for (d0 = 6; d0 >= 0; d0--) {
            a0->isInvisible = 0;
            if (_diyCompetitionStart.matchData.league.hasGroupsDiy)
                a0->isInvisible = 1;
            a0->y = d2;
            a0++;
        }
    }

    /* Draw entries 24-30 (7 items) */
    DrawMultipleItems(7, &_menuEntries[24]);

    /* Advance d2 past the header row */
    d2 += _menuEntries[24].dwHeight + 1;

    uint16_t d4 = _diyLeagueTournament_fixtureRowHeight;
    int16_t rowIdx = d7;
    uint16_t teamIdx = (uint16_t)rowIdx * numTeamsPerGroup;
    teamIdx <<= 1; /* byte offset into fixture table */

    MenuEntry *a5 = &_menuEntries[31];
    uint16_t d5 = 1; /* team number, 1-based */

    do {
        /* Standings row for the team at rank (teamIdx>>1). teamEntryOffsets
         * holds 18 * team_index per the sorted-by-standings layout, so
         * the row index is fixtureOff / 18. Use diy_standings_row() so
         * the standings base (DIY_STANDINGS_OFFSET) is derived from the struct
         * layout (handles the relocated leagueStandings + 64-bit width growth). */
        uint16_t fixtureOff = _diyCompetitionStart.matchData.league.teamEntryOffsets[teamIdx >> 1];
        DIYTeamStats *a4row = diy_standings_row(&_diyCompetitionStart, fixtureOff / 18);

        /* Entry for team number */
        a5->y = d2;
        a5->fgWord = lpTable ? (uint16_t)(d5 + d7 * numTeamsPerGroup) : d5; /* ENTRYTYPE2UNION_NUMBER */
        a5++;

        /* Entry for team name */
        a5->y = d2;
        a5->dwHeight = d4;

        /* Get team pointer: row->teamSelOffset (signed) + selTeamsPtr base.
         * The Amiga shorthand `(uint32_t)&selTeamsPtr + offset` truncates
         * the pointer on 64-bit; full-width pointer arithmetic via
         * `&selTeamsPtr + offset` sign-extends the offset and reaches the
         * right team record whether it lives above or below selTeamsPtr. */
        TeamFileEx *teamPtr = (TeamFileEx *)diy_resolve_team(a4row->teamSelOffset);

        /* DEBUG: validate team name bytes are printable ASCII. If
         * corruption detected, flash color and halt so the debugger
         * can inspect. */
        {
            uint8_t *nameCheck = (uint8_t *)teamPtr->team.teamName;
            uint16_t ci;
            for (ci = 0; ci < 19; ci++) {
                uint8_t b = nameCheck[ci];
                if (b == 0) break;  /* null terminator is OK */
                if (b < 0x20) {
                    /* Non-printable byte found — corruption!
                     * panicReasonCode encodes: 0xCC00 | team d5 in high nibble, byte index in low byte.
                     * Set breakpoint on PanicHaltLoop to inspect teamPtr, nameCheck, the buffer. */
                    fprintf(stderr,"[league-table] BAD_TEAM_NAME row=%u sel=%ld ptr=%p team=%02x:%02x "
                            "numSel=%u ceBoard=%d bytes=%02x %02x %02x %02x\n",(unsigned)d5,
                            (long)a4row->teamSelOffset,(void *)teamPtr,(unsigned)teamPtr->team.countryNumber,
                            (unsigned)teamPtr->team.teamOrdinal,(unsigned)_numSelectedTeams,
                            s_ceBoardActive,nameCheck[0],nameCheck[1],nameCheck[2],nameCheck[3]);
                    _panicReasonCode = (uint16_t)(0xCC00u | ((d5 & 0xF) << 4) | ci);
                    FlashColor0Delay(500000, 0x0F00);  /* flash RED */
                    PanicHaltLoop();
                }
            }
        }

        /* Set color based on team controls */
        uint8_t teamControls = teamPtr->team.teamControls;
        if (teamControls == 1)
            a5->bgColor = 10; /* COLOR_RED */
        else if (teamControls == 2)
            a5->bgColor = 11; /* COLOR_PURPLISH */
        else if (teamControls == 3)
            a5->bgColor = 13; /* COLOR_LIGHT_BLUE */
        else
            a5->bgColor = 14; /* COLOR_ORANGE */

        /* Set team name string */
        a5->fg = (uintptr_t)teamPtr->team.teamName;

        /* Determine row color (d3) based on view options and promotion/relegation zones */
        uint16_t d3;
        int16_t zoneHandled = 0;
        if (_diyLeagueTournament_viewOptionsAvailable != 0) {
            uint16_t totalZones = (uint16_t)_diyCompetitionStart.base.roundComplete + (uint16_t)_diyCompetitionStart.base.competitionFinished +
                                  (uint16_t)_diyCompetitionStart.base.currentRoundIndex + (uint16_t)_diyCompetitionStart.base.numRounds;
            if (totalZones != 0) {
                uint16_t promoted = (uint16_t)_diyCompetitionStart.base.roundComplete;  /* 0x54 */
                int16_t applyToPlayer = 1; /* whether to apply d3 to bgColor if player-controlled */
                if (d5 <= promoted) {
                    /* In promotion zone */
                    if (_diyCompetitionStart.base.competitionFinished == 0)  /* 0x56 */
                        d3 = 9; /* PINK_TO_BROWN_9 */
                    else
                        d3 = 7; /* PINK_TO_BROWN_7 */
                } else {
                    uint16_t d0 = promoted + (uint16_t)_diyCompetitionStart.base.competitionFinished;
                    if (d5 <= d0) {
                        /* In promotion playoff zone */
                        d3 = 9; /* PINK_TO_BROWN_9 */
                    } else {
                        d0 = numTeamsPerGroup - (uint16_t)_diyCompetitionStart.base.currentRoundIndex;  /* 0x58 */
                        if (d5 > d0) {
                            /* In relegation zone */
                            if (_diyCompetitionStart.base.numRounds == 0)  /* 0x5A */
                                d3 = 9; /* PINK_TO_BROWN_9 */
                            else
                                d3 = 7; /* PINK_TO_BROWN_7 */
                        } else {
                            d0 -= (uint16_t)_diyCompetitionStart.base.numRounds;  /* 0x5A */
                            if (d5 > d0) {
                                /* In relegation playoff zone */
                                d3 = 9; /* PINK_TO_BROWN_9 */
                            } else {
                                /* Safe zone — d3=7, skip player-controlled check */
                                d3 = 7; /* PINK_TO_BROWN_7 */
                                applyToPlayer = 0;
                            }
                        }
                    }
                }

                /* If team is player-controlled, apply zone color */
                if (applyToPlayer && teamPtr->team.teamControls == 1)
                    a5->bgColor = d3;
                zoneHandled = 1;
            }
        }

        if (!zoneHandled) {
            /* Default row colors: odd/even alternation */
            d3 = 7;
            if (d5 & 1)
                d3 = 9;
        }
        if (lpTable) {                  /* (its zones; a computer club's name in the zone's colour) */
            const uint16_t zone = LeaguePhase_RowColour(d5 + d7 * numTeamsPerGroup);
            d3 = zone ? zone : 7;
            if (teamPtr->team.teamControls == 1)
                a5->bgColor = zone ? zone : 10;
        }
        /* Highlight player's team */
        if (_highlightedLeagueTeamId == BE_READ_U16(teamPtr))
            a5->bgColor = 12; /* ORANGE_TO_BROWN_12 */

        a5++;

        /* Stats columns (7 entries): played, won, drawn, lost, GF, GA, points */
        a5->y = d2;
        a5->dwHeight = d4;
        a5->bgColor = d3;
        a5->fgWord = a4row->gamesPlayed;
        a5++;

        a5->y = d2;
        a5->dwHeight = d4;
        a5->bgColor = d3;
        a5->fgWord = a4row->wins;
        a5++;

        a5->y = d2;
        a5->dwHeight = d4;
        a5->bgColor = d3;
        a5->fgWord = a4row->draws;
        a5++;

        a5->y = d2;
        a5->dwHeight = d4;
        a5->bgColor = d3;
        a5->fgWord = a4row->losses;
        a5++;

        a5->y = d2;
        a5->dwHeight = d4;
        a5->bgColor = d3;
        a5->fgWord = a4row->goalsFor;
        a5++;

        a5->y = d2;
        a5->dwHeight = d4;
        a5->bgColor = d3;
        a5->fgWord = a4row->goalsAgainst;
        a5++;

        a5->y = d2;
        a5->dwHeight = d4;
        a5->bgColor = d3;
        a5->fgWord = a4row->points;

        /* Reset a5 back to entry 31 before drawing (asm reloads a5 here) */
        a5 = &_menuEntries[31];

        /* Draw fixture rows (9 items starting at entry 31) */
        DrawMultipleItems(9, &_menuEntries[31]);

        d2 += _diyLeagueTournament_fixtureRowYStep;
        teamIdx += 2;
        d5++;
    } while (d5 <= numTeamsPerGroup);
}

/* DIYSetMonthsOrPitchTypeEntries — toggle pitch type / month entry visibility (SWOS2.s line 41515) */
__attribute__((used, externally_visible))
void DIYSetMonthsOrPitchTypeEntries(void)
{
    _diyPitchTypeOrSeason_1 = (uint16_t)_diyCompetitionStart.base.pitchTypeOrSeason;

    if (_gameType == 2 || _gameType == 3 || _gameType == 4) /* PRESET_COMP, SEASON, CAREER */
        _diyPitchTypeOrSeason_1 = 1;

    if (_diyPitchTypeOrSeason_1 == 0) {
        /* Hide month entries 10-12, show pitch type entry 9 */
        _menuEntries[10].isInvisible = 1;
        _menuEntries[11].isInvisible = 1;
        _menuEntries[12].isInvisible = 1;
        _menuEntries[9].isInvisible = 0;
    } else {
        /* Show month entries 10-12, hide pitch type entry 9 */
        _menuEntries[9].isInvisible = 1;
        _menuEntries[10].isInvisible = 0;
        _menuEntries[11].isInvisible = 0;
        _menuEntries[12].isInvisible = 0;
    }
}

/* DIYLeagueSetVariousFields — compute month indices, set numeric menu fields (SWOS2.s line 41422) */
__attribute__((used, externally_visible))
void DIYLeagueSetVariousFields(void)
{
    /* Start month: byte at offset 56, wrap at 96, divide by 8 */
    uint8_t startVal = (uint8_t)_diyCompetitionStart.base.startMonth;  /* DIYCOMPETITION_STARTMONTH (0x38) */
    if (startVal >= 96)
        startVal -= 96;
    _diyLeagueStartingMonth = (uint16_t)startVal / 8;

    /* End month: byte at offset 57 */
    uint8_t endVal = (uint8_t)_diyCompetitionStart.base.endMonth;  /* DIYCOMPETITION_ENDMONTH (0x39) */
    if (endVal >= 96)
        endVal -= 96;
    _diyLeagueEndingMonth = (uint16_t)endVal / 8;

    /* Entry 13: number of teams */
    _menuEntries[13].fgWord = *(uint16_t *)&_diyCompetitionStart.base.numTeams;

    /* Entry 14: play-each-team string */
    SetPlayEachTeamString(&_menuEntries[14]);

    /* Entry 15: points for a win */
    _menuEntries[15].fgWord = _diyCompetitionStart.pointsForAWin;

    ConvertMinMaxSubstitutesNumbers();
}

/* DIYLeagueOKSelected — gray out entries 3-19, hide/show OK/cancel (SWOS2.s line 41450) */
__attribute__((used, externally_visible))
void DIYLeagueOKSelected(void)
{
    MenuEntry *e = &_menuEntries[3];
    for (int16_t i = 0x10; i >= 0; i--) { /* 17 iterations: entries 3..19 */
        if (e->background == 2) {
            uint16_t bgVal = e->bgColor;
            if ((bgVal & 0xF) != 0) {
                bgVal = (bgVal & 0xFFF0) + 9; /* PINK_TO_BROWN_9 */
                e->bgColor = bgVal;
                e->isDisabled = 1;
            }
        }
        e++;
    }
    _menuEntries[2].isInvisible = 1;
    _menuEntries[0].isInvisible = 1;
    _menuEntries[1].isInvisible = 0;
}

/* DesignDIYLeagueUpdatePromotionRelegationText — format promotion/relegation text (SWOS2.s line 41373) */
__attribute__((used, externally_visible))
void DesignDIYLeagueUpdatePromotionRelegationText(void)
{
    uint8_t *a6 = (uint8_t *)&_diyCompetitionStart;
    DIYCompetition *a6s = (DIYCompetition *)a6;
    MenuEntry *e18 = &_menuEntries[18];
    uint8_t *outBuf18 = (uint8_t *)e18->fg;

    uint8_t compType = a6[302]; /* offset $12E, extended buffer */

    if (compType >= 80 && compType <= 85) {
        /* Winner/qualifier format */
        uint16_t numQualify = (uint16_t)a6s->roundComplete;  /* 0x54 (league: num qualifiers) */
        if (numQualify == 1)
            PrintFormatted(tr_fmt(_aWinnerQualifie), outBuf18, numQualify, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        else
            PrintFormatted(tr_fmt(_aTop0Qualify), outBuf18, numQualify, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        e18->isInvisible = 0;
    } else {
        /* Promoted format */
        uint16_t numPromoted = (uint16_t)a6s->roundComplete;    /* 0x54 (league: num promoted) */
        uint16_t numPlayoffs = (uint16_t)a6s->competitionFinished;    /* 0x56 (league: num playoff spots) */
        if (numPlayoffs != 0) {
            PrintFormatted(tr_fmt(_aTeamsPromoted0_0), outBuf18, numPromoted, numPlayoffs, 0, 0, 0, 0, 0, 0, 0, 0);
            e18->isInvisible = 0;
        } else if (numPromoted != 0) {
            PrintFormatted(tr_fmt(_aTeamsPromoted0), outBuf18, numPromoted, 0, 0, 0, 0, 0, 0, 0, 0, 0);
            e18->isInvisible = 0;
        } else {
            /* Both 0: move relegated text up to promoted position */
            _menuEntries[19].y = e18->y;
        }
    }

    /* Relegated section */
    MenuEntry *e19 = &_menuEntries[19];
    uint8_t *outBuf19 = (uint8_t *)e19->fg;
    uint16_t numRelegated = (uint16_t)a6s->currentRoundIndex;    /* 0x58 (league: num relegated) */
    uint16_t numRelPlayoffs = (uint16_t)a6s->numRounds;  /* 0x5A (league: num relegation playoffs) */

    if (numRelPlayoffs != 0) {
        PrintFormatted(tr_fmt(_aTeamsRelegated_0), outBuf19, numRelegated, numRelPlayoffs, 0, 0, 0, 0, 0, 0, 0, 0);
        e19->isInvisible = 0;
    } else if (numRelegated != 0) {
        PrintFormatted(tr_fmt(_aTeamsRelegated), outBuf19, numRelegated, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        e19->isInvisible = 0;
    }
    /* else: both 0, entry stays hidden */
}

/* DesignDIYLeagueFinish — menu onReturn for league design (SWOS2.s line 41328) */
__attribute__((used, externally_visible))
void DesignDIYLeagueFinish(void)
{
#ifdef SWOS_SDL_BUILD
    if(s_ceBasicRulesActive){ce_basic_rules_render();return;}
    if(_diyLeagueLookOnly && _gameType==4u)native_rules_bind_text();
#endif
    if (_pitchType != 0xFFFE) { /* not SEASONAL */
        *(uint16_t *)&_diyCompetitionStart.base.pitchTypeOrSeason = 0; /* pitchTypeOrSeason = 0 */
        *(uint16_t *)&_diyCompetitionStart.base.pitchType = _pitchType; /* pitchType */

        /* Disable and gray out entry 8 */
        MenuEntry *e8 = &_menuEntries[8];
        uint16_t bg8 = e8->bgColor;
        bg8 = (bg8 & 0xFFF0) + 9; /* PINK_TO_BROWN_9 */
        e8->bgColor = bg8;
        e8->isDisabled = 1;

        /* Disable and gray out entry 9 */
        MenuEntry *e9 = &_menuEntries[9];
        uint16_t bg9 = e9->bgColor;
        bg9 = (bg9 & 0xFFF0) + 9;
        e9->bgColor = bg9;
        e9->isDisabled = 1;
    }

    DIYSetMonthsOrPitchTypeEntries();
    DIYLeagueSetVariousFields();

    if (_diyLeagueLookOnly != 0) {
        DesignDIYLeagueUpdatePromotionRelegationText();
        DIYLeagueOKSelected();
        _menuEntries[20].isInvisible = 1;
        _menuEntries[21].isInvisible = 1;
        _menuEntries[23].isInvisible = 1;
        SetCurrentEntry(0x16); /* 22 */
        return;
    }

    if (_diyLeagueSelectTeams != 0) {
        DIYLeagueOKSelected();
        _menuEntries[21].isInvisible = 1;
        SetCurrentEntry(20);
        return;
    }

    /* Default view */
    _menuEntries[20].isInvisible = 1;
    _menuEntries[21].isInvisible = 0;
    _menuEntries[23].isInvisible = 1;
}

/* DesignDIYLeagueChooseTeams — choose teams, start league play (SWOS2.s line 41488) */
__attribute__((used, externally_visible))
void DesignDIYLeagueChooseTeams(void)
{
    uint16_t numTeams = *(uint16_t *)&_diyCompetitionStart.base.numTeams;
    uint8_t *teamListPtr = (uint8_t *)_diyCompetitionStart.base.competitionName; /* FIELD_2 + 2 */

    GoGetTeamsForPlay(teamListPtr, _aPlayLeague, numTeams, 1, 1, 1);

    if (_chooseTeamsResult == 0) {
        SetExitMenuFlag();
        return;
    }

    InitCareerVariables(1);
    CopySelectedTeamNumbers(numTeams, (uint8_t *)_diyCompetitionStart.matchData.league.leagueTeamIds);
    DIY_RecomputeCompetitionDerivedFields();
    DIY_ShuffleLeagueTeamOrder();
    InitTeams();
    ShowDiyLeaguesTournamentMenu(0, 0, 0);
    RestoreDIYLeague();
    SetExitMenuFlag();
}

extern volatile uint16_t _shortFire; /* for debug logging */
/* ShowDIYCupMenuWithParams — store params, show cup menu (SWOS2.s line 43290) */
__attribute__((used, externally_visible))
void ShowDIYCupMenuWithParams(uint16_t arg0, uint16_t arg1, uint16_t arg2)
{
    SWOS_AUTOSKIP_LOG("ShowDIYCupMenuWithParams: ENTER arg0=%u arg1=%u arg2=%u seasonUpdate=%u",
                      (unsigned)arg0, (unsigned)arg1, (unsigned)arg2,
                      (unsigned)_seasonUpdateInProgress);
    _writeOnlyVar01 = 1;
    _diyCupMenuArg0 = arg0;
    _diyCupMenuArg0Copy = arg0;
    _diyCupMenuArg1 = arg1;
    _diyCupMenuArg2 = arg2;

    if (_seasonUpdateInProgress != 0) {
#ifdef SWOS_DEBUG_AUTOSKIP
        unsigned debounce_iters = 0;
#endif
        do {
            MenuCheckControls();
#ifdef SWOS_SDL_BUILD
            /* Pace at 50 Hz AND pump SDL events. MenuCheckControls
             * reads pl1Fire from `ciaa_pra` which is only updated by
             * `InputSDL_PostFrame` on the SDL event-pump path; without
             * driving Platform_VBlank here the loop spins reading the
             * cached "fire pressed" state forever. On Linux the
             * SDL_Timer thread incidentally rescues us by full-pumping
             * events when the main thread looks idle, but on Windows
             * that backstop doesn't fire and the loop hangs. */
            extern int Platform_VBlank(void);
            Platform_VBlank();
#endif
#ifdef SWOS_DEBUG_AUTOSKIP
            debounce_iters++;
            if (debounce_iters <= 3 || debounce_iters == 100 || debounce_iters % 100 == 0) {
                SWOS_AUTOSKIP_LOG("  debounce iter=%u fire=%u shortFire=%u",
                                  debounce_iters, (unsigned)_fire, (unsigned)_shortFire);
            }
#endif
        } while (_fire != 0);
        SWOS_AUTOSKIP_LOG("ShowDIYCupMenuWithParams: debounce exited fire=%u", (unsigned)_fire);
    }

    SWOS_AUTOSKIP_LOG("ShowDIYCupMenuWithParams: -> ShowMenu(diyCupMenu)");
    ShowMenu(_diyCupMenu);
    SWOS_AUTOSKIP_LOG("ShowDIYCupMenuWithParams: <- ShowMenu returned");
    _writeOnlyVar01 = 0;
}

/* DIYCupFinish — finalize cup menu display (SWOS2.s line 45807) */
__attribute__((used, externally_visible))
void DIYCupFinish(void)
{
#ifdef SWOS_SDL_BUILD
    if(ce_cup_board_is_active()){ce_cup_board_draw();return;}
    if(ce_native_cup_is_active()){ce_native_cup_draw();return;}
#endif
    uint16_t off74 = *(uint16_t *)&_diyCompetitionStart.base.menuState; /* FIELD_3A+$10 */

    /* KEPT — Stage-3 re-test found this rebuild STILL LOAD-BEARING
     * (TEAMOFFSETTABLE_OVERLAY_UNTANGLE.md §4). The cup result / match-list strings
     * below resolve team NAMES via diyCompetitionStart.bracketScratch.teamOffsetTable.
     * Unlike the other rebuild band-aids (8c660f4 / d16ad5b / cup-menu — all removed
     * once Part B's overlay retirement killed the selTeams-index staleness), the
     * 2026-06-16 non-writing-check re-test caught THIS site genuinely needing it:
     * at DIYCupFinish (e.g. a secondary cup finishing during next-season
     * processing) the live teamOffsetTable does NOT match the current
     * diyCompetitionStart cup (observed: 31/64 entries differ, idx 1: 14->0), so
     * without the re-derive the names resolve via a stale/foreign table (slots
     * 62/63 -> wild pointer -> StringCopy SIGSEGV). This is a real re-sync, not a
     * staleness artefact, so it stays. grid + cupTeamIds are intact, so re-derive
     * from them. roundIterator (0x4C, overloaded) is saved/restored so only
     * teamOffsetTable changes. */
    {
        int16_t savedRoundIter = _diyCompetitionStart.base.roundIterator;
        DIY_BuildTeamSelectionPointerCache();
        _diyCompetitionStart.base.roundIterator = savedRoundIter;
    }

    if (off74 == 6 || _diyCupMenuArg0Copy == 0) {
        DesignDIYCup_HideCurrentMatchTeamEntries();
    } else if ((int16_t)_diyCupMenuArg0Copy < 0) {
        DesignDIYCup_UpdateCurrentMatchResultHeaderEntries();
    } else {
        DesignDIYCup_UpdateCurrentMatchTeamEntryStrings();
    }

    DesignDIYCup_UpdateRoundOptionsVisibility();
    DesignDIYCup_UpdateMenuEntriesVisibilityAndSelection();
    DesignDIYCup_BuildMatchListEntryStrings();
    DesignDIYCup_UpdateMatchListScrollAndRebuildStrings();
    DesignDIYCup_BuildMenuTitleString();
}

/* DIYCupInit — init cup menu state, then fall through to finish (SWOS2.s line 45770) */
extern uint8_t _currentMenu[]; /* needed by SWOS_AUTOSKIP_LOG sites */
__attribute__((used, externally_visible))
void DIYCupInit(void)
{
#ifdef SWOS_SDL_BUILD
    if(ce_cup_board_is_active()){ce_cup_board_draw();return;}
    if(ce_native_cup_is_active()){ce_native_cup_draw();SetCurrentEntry(10u);return;}
#endif
    SWOS_AUTOSKIP_LOG("DIYCupInit: ENTER seasonUpdate=%u arg0=%u arg1=%u arg2=%u "
                      "menuState=%u roundComplete=%u competitionFinished=%u hasGroups=%u",
                      (unsigned)_seasonUpdateInProgress,
                      (unsigned)_diyCupMenuArg0, (unsigned)_diyCupMenuArg1,
                      (unsigned)_diyCupMenuArg2,
                      (unsigned)*(uint16_t *)&_diyCompetitionStart.base.menuState,
                      (unsigned)*(uint16_t *)&_diyCompetitionStart.base.roundComplete,
                      (unsigned)*(uint16_t *)&_diyCompetitionStart.base.competitionFinished,
                      (unsigned)*(uint16_t *)&_diyCompetitionStart.base.hasGroups);

    _diyCupMatchListScrollIndex = 0;

    if (_diyCupMenuArg0 != 0) {
        *(uint16_t *)&_diyCompetitionStart.base.menuState = 0; /* FIELD_3A+$10 */
        if (*(uint16_t *)&_diyCompetitionStart.base.roundComplete != 0) { /* FIELD_3A+$1A */
            *(uint16_t *)&_diyCompetitionStart.base.menuState = 6;
            _diyCupMenuArg0Copy = 0;
        }
    }

    if (*(uint16_t *)&_diyCompetitionStart.base.competitionFinished != 0) { /* FIELD_3A+$1C */
        if (*(uint16_t *)&_diyCompetitionStart.base.hasGroups == 0) { /* FIELD_3A+$E */
            _diyCupMenuArg0Copy = 0;
            *(uint16_t *)&_diyCompetitionStart.base.menuState = 6;
        }
    }

    if (_diyCupMenuArg1 != 0) {
        SWOS_AUTOSKIP_LOG("DIYCupInit: arg1!=0 branch -> SetCurrentEntry(10)");
        _diyCupMenuArg0Copy = 0;
        SetCurrentEntry(10);
    }

    *(uint16_t *)&_diyCompetitionStart.base.isActive = 1; /* FIELD_2 */
    _diyCupMatchListDrawModeFlag = 0;

    if (_seasonUpdateInProgress != 0) {
        SWOS_AUTOSKIP_LOG("DIYCupInit: seasonUpdate!=0 branch -> SetCurrentEntry(0x42=66)");
        _diyCupMenuArg0Copy = 0;
        SetCurrentEntry(0x42); /* 66 */
        _menuEntries[9].isInvisible = 1;
        _menuEntries[10].isInvisible = 1;
    }

    {
        Menu *m = (Menu *)_currentMenu;
        SWOS_AUTOSKIP_LOG("DIYCupInit: pre-Finish selectedEntry=%d",
                          swos_autoskip_entry_ordinal((void *)m->selectedEntry, _menuEntries));
    }

    /* Original asm falls through to DIYCupFinish via bra.w *+4 */
    DIYCupFinish();

    {
        Menu *m = (Menu *)_currentMenu;
        MenuEntry *sel = (MenuEntry *)m->selectedEntry;
        int ord = swos_autoskip_entry_ordinal((void *)m->selectedEntry, _menuEntries);
        SWOS_AUTOSKIP_LOG("DIYCupInit: EXIT selectedEntry=%d controlMask=0x%04x onSelect=%p",
                          ord,
                          sel ? (unsigned)sel->controlMask : 0u,
                          sel ? (void *)(uintptr_t)sel->onSelect : (void *)0);
    }
}

/* DIYCupOnSelect10 — cup select/play callback (SWOS2.s line 45845) */
__attribute__((used, externally_visible))
void DIYCupOnSelect10(void)
{
#ifdef SWOS_SDL_BUILD
    if(ce_native_cup_is_active()){SetExitMenuFlag();return;}
#endif

    int16_t hasGroups        = _diyCompetitionStart.base.hasGroups;
    int16_t competitionFinished = _diyCompetitionStart.base.competitionFinished;

    if (hasGroups != 0) {
        if (!(hasGroups == 2 && competitionFinished != 0)) {
            /* hasGroups != 0 and not the (==2 && has replays) exit-only case */
            _diyCompetitionStart.base.hasGroups = (int16_t)0xFFFF;
        }
    } else {
        /* hasGroups == 0 */
        if (competitionFinished != 0)
            _diyCompetitionStart.base.isActive = 2;
        /* else: both 0, just exit */
    }
    SetExitMenuFlag();
}

/* DIYCupOnSelect16 — scroll match list up (SWOS2.s line 45878) */
__attribute__((used, externally_visible))
void DIYCupOnSelect16(void)
{
#ifdef SWOS_SDL_BUILD
    if(ce_native_cup_scroll(-1))return;
#endif
    if (_diyCupMatchListScrollIndex == 0)
        return;
    _diyCupMatchListScrollIndex--;
    DesignDIYCup_BuildMatchListEntryStrings();
    DrawMenu();
}

/* DIYCupOnSelect17 — scroll match list down (SWOS2.s line 45889) */
__attribute__((used, externally_visible))
void DIYCupOnSelect17(void)
{
#ifdef SWOS_SDL_BUILD
    if(ce_native_cup_scroll(1))return;
#endif
    uint16_t d0 = _diyCupMatchListScrollIndex + 6;
    uint16_t d1 = *(uint16_t *)&_diyCompetitionStart.base.totalMatchesInRound; /* FIELD_3A+$18 */

    if (_diyCupMatchListDrawModeFlag != 0)
        d1 >>= 1;

    if (d0 >= d1)
        return;

    _diyCupMatchListScrollIndex++;
    DesignDIYCup_BuildMatchListEntryStrings();
    DrawMenu();
}

/* ==========================================================================
 * Chunk 132 — DIYLeagueChangePitchTypeOrSeason, DIYCupOnSelect1/3-8/Common,
 *             DesignDIYTournamentOnSelect89 (10 functions)
 * ========================================================================== */

extern uint16_t DIY_PlayCupMatchAndAdvance(int16_t allowSquadChanges, int16_t mode);
extern uint8_t _aPlayTournament[]; /* "PLAY TOURNAMENT" */
extern uint16_t _diyTournamentType;  /* 1 = career (squad changes allowed), 0 = standalone DIY */

/* DIYLeagueChangePitchTypeOrSeason — toggle pitchTypeOrSeason, redraw (SWOS2.s line 41373) */
__attribute__((used, externally_visible))
void DIYLeagueChangePitchTypeOrSeason(void)
{
    (&_diyCompetitionStart.base)->pitchTypeOrSeason ^= 1; /* eori.w #1 */
    DIYSetMonthsOrPitchTypeEntries();
    CallDrawMultipleItems(5, &_menuEntries[8]); /* entries 8-12 */
}

/* DIYCupOnSelectCommon — play cup match and update state (SWOS2.s line 46119)
 * Called from DIYCupOnSelect3-8 with mode parameter. */
static void DIYCupOnSelectCommonC(uint16_t mode)
{
    /* allowSquadChanges (asm d6) is INHERITED from the menu dispatch here — the
     * asm DIYCupOnSelect3-8 set only d7 (mode) and fall into DIYCupOnSelectCommon,
     * which `jsr DIY_PlayCupMatchAndAdvance` without touching d6 (SWOS2.s
     * DIYCupOnSelect3 @73325 / DIYCupOnSelectCommon). That inherited value is the
     * DIY tournament type: 1 = career (squad changes allowed -> "PLAY MATCH"),
     * 0 = standalone DIY. The league sibling DIYLeagueTournamentMatchCommon passes
     * _diyTournamentType the same way. Passing a hardcoded 0 made every career cup
     * match's squad screen show "VIEW RESULT" instead of "PLAY MATCH"
     * (SetGameStartButtonText early-returns when !_squadChangesAllowed).
     *
     * We pass _diyTournamentType as the base value here for modes 0/1/3 (RESULT /
     * VIEW MATCH / VIEW HIGHLIGHTS), which matches the league siblings. BUT the
     * interactive MATCH button (mode 2) must always allow squad changes — the asm
     * relied on an inherited d6=1 there rather than an explicit move, so
     * _diyTournamentType (0 for a standalone/preset) is the wrong value for it.
     * DIY_PlayCupMatchAndAdvance overrides mode 2 to a forced 1 internally,
     * mirroring the league MATCH path's `move.w #1,d6`. See the mode==2 branch
     * there for the full rationale (preset World Cup KO "VIEW RESULT" bug). */
#ifdef SWOS_SDL_BUILD
    if(ce_cup_board_is_active()){ce_cup_board_action(mode);return;}
#endif
    /* A pre-hire cup fixture must never enter match physics. */
    if (Expanded_MidseasonJoin_Active() && mode != 0) {
        mode=0;
        Expanded_MidseasonJoin_RecordForcedSimulation();
    }
    uint16_t result = DIY_PlayCupMatchAndAdvance(_diyTournamentType, mode);
    if (result != 0) {
#ifdef SWOS_SDL_BUILD
        extern void Expanded_OGWorld_BoliviaModalCancel(void);
        Expanded_OGWorld_BoliviaModalCancel();
#endif
        return;
    }

    /* Match results stored in globals by internal match code */
    _diyCupMenuArg0Copy = 0xFFFF;


    uint8_t *a0 = (uint8_t *)&_diyCompetitionStart;

    if (_diyCompetitionStart.base.roundComplete == 0)  /* 0x54 */
        goto state_check;

    if (_diyCompetitionStart.base.hasGroups != 0) {  /* 0x48 */
        if (_diyCupMenuArg0 != 0)
            goto state6;
        goto state_check_replays;
    }

state_check_replays:
    if (((DIYCompetitionEx *)a0)->matchData.cup.competitionFormat != 0)
        goto check_32E;
    if (((DIYCompetitionEx *)a0)->matchData.cup.roundFormat != 2)
        goto check_32E;
    if (_diyCupMenuArg0 != 0)
        goto state6;
    _diyCompetitionStart.base.menuState = 1;  /* 0x4A */
    goto state_check;

check_32E:
    if (((DIYCompetitionEx *)a0)->bracketScratch.secondLegCounter != 0)
        goto check_32E_nonzero;

    if (_diyCompetitionStart.base.hasGroups != 0) {  /* 0x48 */
        /* state 5 */
        _diyCompetitionStart.base.menuState = 5;
        /* asm DIYCupOnSelectCommon loc_13501A: `cmpi.w #2,hasGroups; bne.s
         * loc_135034` — only the LAST grouped stage (hasGroups==2) falls into
         * state_check (which can force menuState=6 "competition complete" when
         * competitionFinished is set); an intermediate finished stage
         * (hasGroups==1) SKIPS state_check and keeps menuState=5 ("NEXT ROUND"),
         * so DIY_EditCompetitionSlot advances to the next slot. The original C
         * port inverted this test (`== 2`), which sent a finished non-last stage
         * into state_check → menuState=6 → EXIT-only → DIYCupOnSelect10 set
         * hasGroups=0xFFFF → no slot-advance. That stranded the World Cup 3rd-place
         * play-off (slot 4: numTeams=2 → numRounds=1 → competitionFinished=1 on its
         * single match, but NOT the last slot) before the FINAL (slot 5) could
         * load. R16/QF/SF are unaffected (numRounds>1 → competitionFinished=0). */
        if (_diyCompetitionStart.base.hasGroups != 2)
            goto final_draw;
        goto state_check;
    }

    if (((DIYCompetitionEx *)a0)->bracketScratch.groupSectionFlag != 0)
        goto state_check_finished;

    {
        uint16_t roundIdx = (uint16_t)_diyCompetitionStart.base.currentRoundIndex;  /* 0x58 */
        if (roundIdx + 1 == (uint16_t)_diyCompetitionStart.base.numRounds)  /* 0x5A */
            goto state_check_finished;
    }
    goto state2;

check_32E_nonzero:
    if (((DIYCompetitionEx *)a0)->bracketScratch.groupSectionFlag != 0)
        goto state3;
    if (_diyCompetitionStart.base.hasGroups != 0)  /* 0x48 */
        goto state3;
    {
        uint16_t roundIdx = (uint16_t)_diyCompetitionStart.base.currentRoundIndex;  /* 0x58 */
        if (roundIdx + 1 != (uint16_t)_diyCompetitionStart.base.numRounds)  /* 0x5A */
            goto state2;
    }
    if (_diyCupMenuArg0 != 0)
        goto state6;

state3:
    _diyCompetitionStart.base.menuState = 3;  /* 0x4A */
    goto state_check;

state2:
    _diyCompetitionStart.base.menuState = 2;
    goto state_check;

state_check_finished:
    if (_diyCupMenuArg0 != 0)
        goto state6;
    _diyCompetitionStart.base.menuState = 4;
    goto state_check;

state6:
    _diyCompetitionStart.base.menuState = 6;
    goto state_check;

state_check:
    if (_diyCompetitionStart.base.competitionFinished != 0)  /* 0x56 */
        _diyCompetitionStart.base.menuState = 6;

final_draw:
    DesignDIYCup_UpdateCurrentMatchResultHeaderEntries();
    DesignDIYCup_UpdateMatchListScrollAndRebuildStrings();
    DesignDIYCup_UpdateMenuEntriesVisibilityAndSelection();
    DesignDIYCup_BuildMatchListEntryStrings();
#ifdef SWOS_SDL_BUILD
    /* AFTER the entire ORIGINAL OG cup result, bracket and menu state are
     * settled, serialize the exact KO resident + one native witness.
     * Do not call a second scorer or save from the 50Hz match loop. */
    { extern int Expanded_OGWorld_BoliviaModalActive(void);
      extern int Expanded_OGWorld_BoliviaModalAfter(void);
      if(Expanded_OGWorld_BoliviaModalActive() &&
         !Expanded_OGWorld_BoliviaModalAfter()) {
          SetExitMenuFlag();return;
      }
    }
#endif
    DrawMenu();
}

/* DIYCupOnSelect3 — cup round select callback (SWOS2.s line 46078) */
__attribute__((used, externally_visible))
void DIYCupOnSelect3(MenuEntry *entry)
{
    *(uint16_t *)&_diyCompetitionStart.base.slotStateA = entry->ordinal; /* FIELD_3A+4 */
    DIYCupOnSelectCommonC(2);
}

/* DIYCupOnSelect4 — cup round select callback (SWOS2.s line 46085) */
__attribute__((used, externally_visible))
void DIYCupOnSelect4(MenuEntry *entry)
{
    *(uint16_t *)&_diyCompetitionStart.base.slotStateA = entry->ordinal;
    DIYCupOnSelectCommonC(3);
}

/* DIYCupOnSelect5 — cup round select callback (SWOS2.s line 46092) */
__attribute__((used, externally_visible))
void DIYCupOnSelect5(MenuEntry *entry)
{
    *(uint16_t *)&_diyCompetitionStart.base.slotStateA = entry->ordinal;
    DIYCupOnSelectCommonC(0);
}

/* DIYCupOnSelect6 — cup round select callback (SWOS2.s line 46099) */
__attribute__((used, externally_visible))
void DIYCupOnSelect6(MenuEntry *entry)
{
    *(uint16_t *)&_diyCompetitionStart.base.slotStateC = entry->ordinal; /* FIELD_3A+8 */
    DIYCupOnSelectCommonC(1);
}

/* DIYCupOnSelect7 — cup round select callback (SWOS2.s line 46106) */
__attribute__((used, externally_visible))
void DIYCupOnSelect7(MenuEntry *entry)
{
    *(uint16_t *)&_diyCompetitionStart.base.slotStateC = entry->ordinal;
    DIYCupOnSelectCommonC(3);
}

/* DIYCupOnSelect8 — cup round select callback (SWOS2.s line 46113) */
__attribute__((used, externally_visible))
void DIYCupOnSelect8(MenuEntry *entry)
{
    *(uint16_t *)&_diyCompetitionStart.base.slotStateC = entry->ordinal;
    DIYCupOnSelectCommonC(0);
}

/* DIYCupOnSelect1 — cup state dispatch (SWOS2.s line 45634) */
__attribute__((used, externally_visible))
void DIYCupOnSelect1(void)
{
#ifdef SWOS_SDL_BUILD
    if(ce_cup_board_is_active()){ce_cup_board_next();return;}
#endif
    DIYCompetitionEx *a0 = &_diyCompetitionStart;


    _diyCupMatchListDrawModeFlag = 0;
    uint16_t state = (uint16_t)a0->base.menuState;  /* 0x4A */

    switch (state) {
    case 1:
        a0->base.menuState = 0;
        DIY_UpdateCompetitionProgress();
        break;

    case 2:
        _diyCupMatchListDrawModeFlag = 1;
        DesignDIYCup_UpdateRoundOptionsVisibility();
        if (_diyCupMenuArg0 != 0) {
            a0->base.menuState = 6;
        } else if (a0->bracketScratch.secondLegCounter != 0) {
            a0->base.menuState = 3;
        } else {
            a0->base.menuState = 4;
        }
        break;

    case 3:
        a0->base.menuState = 0;
        DIY_UpdateCompetitionProgress();
        break;

    case 4:
        a0->base.menuState = 0;
        DIY_UpdateCompetitionProgress();
        break;

    case 5:
        a0->base.isActive = 2;
        SetExitMenuFlag();
        return;

    default:
        /* State >= 6 or 0: loc_134806 path */
        _diyCupMenuArg0Copy = 1;
        DesignDIYCup_UpdateMatchListAndRedrawIfNeeded();
        DesignDIYCup_DrawCurrentMatchTeamEntries();
        /* loc_134C96 */
        DesignDIYCup_UpdateMenuEntriesVisibilityAndSelection();
        CallDrawMultipleItems(8, &_menuEntries[1]);
        return;
    }

    /* Common path for cases 1-4: loc_13481A */
    DesignDIYCup_BuildMenuTitleString();
    DesignDIYCup_HideCurrentMatchTeamEntries();
    _diyCupMatchListScrollIndex = 0;
    DesignDIYCup_BuildMatchListEntryStrings();
    DesignDIYCup_UpdateMenuEntriesVisibilityAndSelection();
#ifdef SWOS_SDL_BUILD
    /* The genuine native NEXT ROUND/LEG button changes OG bracket state.
     * Persist that cursor without fabricating another fixture or score. */
    if(state==1u || state==3u || state==4u) {
        extern int Expanded_OGWorld_BoliviaModalRoundChanged(void);
        if(!Expanded_OGWorld_BoliviaModalRoundChanged()) {
            SetExitMenuFlag();return;
        }
    }
#endif
    DrawMenu();
}

/* DesignDIYTournamentOnSelect89 — choose teams & play tournament (SWOS2.s line 48984) */
__attribute__((used, externally_visible))
void DesignDIYTournamentOnSelect89(void)
{
    DIYCompetition *buf = &_diyFileBufferCopy.header;
    uint16_t numTeams      = (uint16_t)buf->numTeams;
    uint8_t *teamListPtr   = (uint8_t *)buf->competitionName;

    GoGetTeamsForPlay(teamListPtr, _aPlayTournament, numTeams, 1, 1, 1);

    if (_chooseTeamsResult == 0) {
        SetExitMenuFlag();
        return;
    }

    InitCareerVariables(1);
    CopySelectedTeamNumbers(numTeams, (uint8_t *)_diyFileBufferCopy.teamIds);
    /* nullsub_12 — no-op */
    DIYTournament_RecalculateMatchesPerTeam();
    DIY_LoadCurrentCompetitionSlot();
    InitTeams();
    DIY_EditCompetitionSlot(0, 0, 0);
    RestoreDIYTournament();
    SetExitMenuFlag();
}

/* ---- Chunk 141: SetupDIYCompetitionStatsMenu ---- */
extern uint16_t _diyUnknownWord_2C;
extern uint16_t _diyNumberOfTeams;
extern uint8_t *_diyNameOfCompetitionPtr;
extern uint8_t *_diyTeamsBufferPtr;
extern uint16_t _diyCompetitionType;
extern uint8_t _competitionStatsMenu[];

__attribute__((used, externally_visible))
void SetupDIYCompetitionStatsMenu(void) {
    DIYCompetitionEx *a0 = &_diyCompetitionStart;

    uint16_t isCup = ((uint16_t)a0->base.competitionType == DIY_CUP);

    /* a0+44 = 0x2C = compSlot/slotId word (DIYCompetition fields compSlot/slotId
     * read as a uint16; we want the same packed value). */
    _diyUnknownWord_2C = *(uint16_t *)&a0->base.compSlot;
    _diyNumberOfTeams  = (uint16_t)a0->base.numTeams;
    if ((uint16_t)a0->base.hasGroups)
        _diyNumberOfTeams = (uint16_t)a0->base.numTeamsInStage;

    _diyNameOfCompetitionPtr = (uint8_t *)a0->base.competitionName;
    /* a0+302 = league teamIds region; a0+590 = cup teamIds region.
     * Match the existing struct layout: leagueTeamIds is at parent 0x12E
     * (= a0+0x12E = a0+302), cupTeamIds at parent 0x24E (= a0+0x24E = a0+590). */
    _diyTeamsBufferPtr = isCup
        ? (uint8_t *)a0->cupTeamIds
        : (uint8_t *)a0->matchData.league.leagueTeamIds;
    _diyCompetitionType = isCup ? 1 : 0;

    if ((uint16_t)a0->base.hasGroups)
        _diyCompetitionType = 2;

    ShowMenu(_competitionStatsMenu);
}

/* ================================================================
 * Chunk 148: ChooseTeamsSetHeader, CheckNumTeamsAllowed, Bureaucracy
 * ================================================================ */

extern uintptr_t _chooseTeamsHeader1stPart;  /* pointer to header prefix string (or 0) */
extern uintptr_t _gameTypeStr;               /* pointer to game type string (or 0) */
extern uint8_t *_curCountryStr;
extern uint16_t _selectTeamsNoLimit;
extern uint16_t _numNeededTeams;
extern uintptr_t _playWhatStr;               /* pointer to "play what" string */
extern uint8_t _aChooseTeamsFor[];          /* "CHOOSE TEAMS FOR " */
extern uint8_t _aChangeTeamsFor[];          /* "CHANGE TEAMS FOR " */
extern uint8_t _aSelect1MoreTea[];          /* "SELECT 1 MORE TEAM" */
extern uint8_t _aSelect0MoreTea[];          /* "SELECT %0 MORE TEAMS" */
extern uint8_t _aSelect1LessTea[];          /* "SELECT 1 LESS TEAM" */
extern uint8_t _aSelect0LessTea[];          /* "SELECT %0 LESS TEAMS" */
extern uint8_t _aError[];                   /* "ERROR" */
extern int16_t _bureaucracyMenuItems[];     /* {58, 57, 55, 0, -1} */

extern MenuEntry _menuEntries[];
extern void PrintFormatted(const uint8_t *fmt, uint8_t *out,
                            uint16_t n0, uint16_t n1, uint16_t n2, uint16_t n3,
                            uint16_t n4, uint16_t n5, uint16_t n6,
                            const uint8_t *strA, const uint8_t *strB, const uint8_t *strC);
extern uint16_t GetStringLength(const uint8_t *str);
extern uint8_t *StringCopy(const uint8_t *src, uint8_t *dst);
extern void DrawMenuItemsWaitForVSync(const int16_t *items);

/* ChooseTeamsSetHeader: build "CHOOSE/CHANGE TEAMS FOR <type> - <country>"
 * header string in menuEntries[0].fg. */
__attribute__((used, externally_visible))
void ChooseTeamsSetHeader(void)
{
    uint8_t *dst = (uint8_t *)_menuEntries[0].fg;
    uint8_t *headerPrefix = (uint8_t *)_chooseTeamsHeader1stPart;

    if (headerPrefix == 0) {
        headerPrefix = _aChooseTeamsFor;
        if (_numSelectedTeams == _numNeededTeams) {
            headerPrefix = _aChangeTeamsFor;
        }
    }
    dst = StringCopy(headerPrefix, dst);

    uint8_t *gameType = (uint8_t *)_gameTypeStr;
    if (gameType != 0) {
        dst = StringCopy(gameType, dst);
    }

    /* Append " - <country>" if total length <= 47 (0x2F) */
    uint16_t headerLen = GetStringLength((uint8_t *)_menuEntries[0].fg);
    uint16_t countryLen = GetStringLength(_curCountryStr);
    if ((uint16_t)(headerLen + countryLen) <= 0x2F) {
        *dst++ = ' ';
        *dst++ = '-';
        *dst++ = ' ';
        StringCopy(_curCountryStr, dst);
    }
}

/* CheckNumTeamsAllowed: update menu entry visibility and status text
 * based on numSelectedTeams vs numNeededTeams. */
__attribute__((used, externally_visible))
void CheckNumTeamsAllowed(void)
{
    if (_selectTeamsNoLimit != 0) {
        /* No limit mode: hide play, status, and info entries */
        _menuEntries[57].isInvisible = 1;
        _menuEntries[58].isInvisible = 1;
        _menuEntries[55].isInvisible = 1;
        return;
    }

    if (_numSelectedTeams == _numNeededTeams) {
        /* Exact match: show play button, hide status text */
        _menuEntries[57].isInvisible = 0;
        _menuEntries[58].isInvisible = 1;
        _menuEntries[57].content = 2;
        _menuEntries[57].fg = _playWhatStr;
    } else {
        /* Mismatch: hide play button, show status text */
        _menuEntries[57].isInvisible = 1;
        _menuEntries[58].isInvisible = 0;
    }

    /* Show entry 55 (unless no teams selected at all) */
    _menuEntries[55].isInvisible = 0;
    if (_numSelectedTeams == 0)
        _menuEntries[55].isInvisible = 1;

    /* Build status text in entry 58's fg buffer */
    uint8_t *statusDst = (uint8_t *)_menuEntries[58].fg;
    int16_t diff = (int16_t)_numSelectedTeams - (int16_t)_numNeededTeams;

    if (diff == 0) {
        /* Equal — write "ERROR" (entry is hidden anyway) */
        StringCopy(_aError, statusDst);
    } else if (diff < 0) {
        /* Need more teams */
        uint16_t needed = (uint16_t)(-diff);
        if (needed == 1) {
            StringCopy(_aSelect1MoreTea, statusDst);
        } else {
            PrintFormatted(tr_fmt(_aSelect0MoreTea), statusDst,
                            needed, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        }
    } else {
        /* Too many teams */
        uint16_t excess = (uint16_t)diff;
        if (excess == 1) {
            StringCopy(_aSelect1LessTea, statusDst);
        } else {
            PrintFormatted(tr_fmt(_aSelect0LessTea), statusDst,
                            excess, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        }
    }
}

/* Bureaucracy: update header and team count status, then redraw items.
 * Saves/restores a5 (menu entry pointer) around calls. */
__attribute__((used, externally_visible))
void Bureaucracy(void)
{
    ChooseTeamsSetHeader();
    CheckNumTeamsAllowed();
    DrawMenuItemsWaitForVSync(_bureaucracyMenuItems);
}


/* ================================================================
 * Chunk 150 — DIY League/Tournament Menu Helpers (13 functions)
 * ================================================================ */

extern uint16_t _currentDiyLine;
extern uint16_t _diyAllMatchesPlayed;
extern uint16_t _diyFixtureViewMode;
extern uint16_t _diyTournamentViewOnly;
extern uint16_t _diyLeagueTournament_viewOptionsAvailable;
extern volatile uint16_t _seasonUpdateInProgress;
extern TeamFileEx *_diyLeftTeamPtr;
extern TeamFileEx *_diyRightTeamPtr;
extern uint16_t _diyLeftTeamResult;
extern uint16_t _diyRightTeamResult;
extern uint16_t _numDiyResults;
/* diyLeagueTeamIds is now diyCompetitionStart.matchData.league.leagueTeamIds */
extern uint16_t _diyInitFocusOverride;

extern uint8_t _aPlayMatch[];       /* "PLAY MATCH" */
extern uint8_t _aV[];               /* "V" */
extern uint8_t _aMinus[];           /* "-" */
extern uint8_t _aNextRound[];       /* "NEXT ROUND" */
extern uint8_t _aNextMatch[];       /* "NEXT MATCH" */

extern void SetupDIYCompetitionStatsMenu(void);
extern void DrawMenu(void);
extern void CallDrawMultipleItems(uint16_t maxItems, MenuEntry *firstEntry);

/* Forward declarations for Chunk 152 functions */
void DIYLeagueTournamentMatchCommon(uint16_t action);
void DIYLeagueTournament_UpdateMenuEntryVisibilityAndFocus(void);


/* ================================================================
 * DIYLeagueTournamentStats  (SWOS2.s line 42419)
 * ================================================================ */
__attribute__((used, externally_visible))
void DIYLeagueTournamentStats(void)
{
    SetupDIYCompetitionStatsMenu();
}

/* ================================================================
 * DIYLeagueTournamentExit  (SWOS2.s line 42424)
 *
 * Handles exit from DIY league/tournament menu with various guards.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIYLeagueTournamentExit(void)
{
#ifdef SWOS_SDL_BUILD
    if(s_ceBoardActive) {SetExitMenuFlag();return;}
#endif
    DIYCompetitionEx *compEx = &_diyCompetitionStart;
    uint8_t *a0 = (uint8_t *)compEx;
    int16_t field48 = (int16_t)compEx->base.hasGroups;
    /* +0x60 is minSubstitutes on 32-bit; on 64-bit the raw offset reads
     * 8 bytes too early due to DIYCompetition pointer-width growth.
     * Use the typed field. See project_raw_offset_64bit_shift_trap.md. */
    int16_t field60 = (int16_t)compEx->minSubstitutes;

    extern uint16_t _youreSacked;
    extern uint16_t _gameType;
    SWOS_AUTOSKIP_LOG("[bug1] DIYLeagueTournamentExit CALLED: field48=0x%04X field60=0x%04X "
                      "youreSacked=%u gameType=%u diyTournamentViewOnly=%u",
                      (unsigned)(uint16_t)field48, (unsigned)(uint16_t)field60,
                      (unsigned)_youreSacked, (unsigned)_gameType,
                      (unsigned)_diyTournamentViewOnly);

    if (field48 == 0) {
        /* field48 == 0 path */
        if (field60 != 0)
            goto set_ff_and_exit;
        *(int16_t *)&a0[2] = 2;    /* competitionType area */
        if (_diyTournamentViewOnly != 0) {
            /* fall through to exit */
        }
        SWOS_AUTOSKIP_LOG("[bug1] DIYLeagueTournamentExit: path A — SetExitMenuFlag");
        SetExitMenuFlag();
        return;
    }

    if (field48 == 2 && field60 == 0) {
        if (_diyTournamentViewOnly != 0) {
            /* fall through */
        }
        SWOS_AUTOSKIP_LOG("[bug1] DIYLeagueTournamentExit: path B — SetExitMenuFlag");
        SetExitMenuFlag();
        return;
    }

set_ff_and_exit:
    if (field48 != 0) {
        /* Mark the in-progress stage "don't advance": DIY_EditCompetitionSlot
         * skips DIY_AdvanceToNextCompetitionSlot when hasGroups < 0 (diy_competition.c:2589).
         * hasGroups is at 0x48 on 32-bit but shifts to 0x4C on 64-bit (DIYCompetition
         * pointer-width growth past namePtr@0x28), so the raw `a0[0x48] = 0xFFFF` wrote
         * matchStarted on the SDL build and left hasGroups=1 — the group stage then
         * advanced to the knockout on EXIT (World Cup "jumps to SECOND ROUND after 1
         * match"). Use the typed field; identical bytes on Amiga, correct on 64-bit.
         * Same fix class as field60 above. See project_raw_offset_64bit_shift_trap.md. */
        compEx->base.hasGroups = (int16_t)0xFFFF;
    }
    SWOS_AUTOSKIP_LOG("[bug1] DIYLeagueTournamentExit: path C — set hasGroups=0xFFFF, SetExitMenuFlag");
    SetExitMenuFlag();
}

/* ================================================================
 * DIYLeagueTournament_UpdateViewOptionsAvailability  (SWOS2.s line 42452)
 *
 * Sets diyLeagueTournament_viewOptionsAvailable to 1 if
 * enough matches played (>=75% or group stage) and gameType==4.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIYLeagueTournament_UpdateViewOptionsAvailability(void)
{
    _diyLeagueTournament_viewOptionsAvailable = 0;

    /* Check if in group stage (hasGroups field at $3A+$E = $48) */
    if ((&_diyCompetitionStart.base)->hasGroups != 0) {
        _diyLeagueTournament_viewOptionsAvailable = 1;
        return;
    }

    if (_gameType != 4)
        return;

    uint8_t teamIdByte = _diyCompetitionStart.matchData.league.leagueTeamIds[0];
    if (teamIdByte >= 0x50 && teamIdByte <= 0x55) {
        /* Group stage range ('P'..'U') → view available */
        _diyLeagueTournament_viewOptionsAvailable = 1;
        return;
    }

    /* Check if 75% of matches played */
    uint16_t threshold = (uint16_t)((uint16_t)(_diyCompetitionStart.leagueTotalMatches * 3) >> 2);
    if (_diyCompetitionStart.leagueMatchProgress >= threshold) {
        _diyLeagueTournament_viewOptionsAvailable = 1;
    }
}

/* ================================================================
 * DIYSetTeamNamesAndResults  (SWOS2.s line 42560)
 *
 * Populates 5 consecutive menu entries (starting at 11, 0x268/56)
 * with separator, left team name, right team name, left score, right score.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIYSetTeamNamesAndResults(void)
{
#ifdef SWOS_SDL_BUILD
    Platform_DebugStrengthPublish(0u,0,0,-1,0,0,-1); /* result header is not a preview */
#endif
    TeamFileEx *a1 = _diyLeftTeamPtr;
    TeamFileEx *a2 = _diyRightTeamPtr;
    uint16_t d1 = _diyLeftTeamResult;
    uint16_t d2 = _diyRightTeamResult;

    MenuEntry *e = &_menuEntries[11];  /* 0x268/56=11 */
    e->isInvisible = 0;
    e->fg = (uintptr_t)_aMinus;         /* "-" */

    e++;  /* entry 12 */
    e->isInvisible = 0;
    e->fg = (uintptr_t)a1->team.teamName;

    e++;  /* entry 13 */
    e->isInvisible = 0;
    e->fg = (uintptr_t)a2->team.teamName;

    e++;  /* entry 14 */
    e->isInvisible = 0;
    e->fgWord = d1;         /* left score as 16-bit value in fg field */

    e++;  /* entry 15 */
    e->isInvisible = 0;
    e->fgWord = d2;         /* right score */
}

/* ================================================================
 * DIYLeagueTournament_EnsureCurrentFixtureVisible  (SWOS2.s line 42960)
 *
 * Adjusts currentDiyLine so the current fixture index is within
 * the visible scroll window. Returns nonzero if scroll changed.
 * ================================================================ */
__attribute__((used, externally_visible))
uint16_t DIYLeagueTournament_EnsureCurrentFixtureVisible(void)
{
    uint16_t targetLine = 0;

    if (_diyFixtureViewMode != 0) {
        /* field_3A + $22 = offset 0x5C = subRoundCounter */
        targetLine = (&_diyCompetitionStart.base)->subRoundCounter;
        if (_diyFixtureViewMode != 1) {
            if ((int16_t)(targetLine - 1) >= 0) {
                targetLine--;
            } else {
                /* Wrap: use totalRounds-1 from field_3A+$16 = offset 0x50 */
                targetLine = (uint16_t)(&_diyCompetitionStart.base)->matchPairsPerRound - 1;
            }
        }
    }

    uint16_t changed = 0;

    /* Scroll up while target is above visible area */
    while (targetLine < _currentDiyLine) {
        _currentDiyLine--;
        changed = 1;
    }

    /* Scroll down while target is below visible area */
    for (;;) {
        uint16_t visibleEnd = _currentDiyLine + _numDiyResults;
        if (targetLine < visibleEnd)
            break;
        _currentDiyLine++;
        changed = 1;
    }

    return changed;
}

/* ================================================================
 * DIYLeagueTournament_ScrollFixtureListToCurrentFixture  (SWOS2.s line 42951)
 * ================================================================ */
__attribute__((used, externally_visible))
void DIYLeagueTournament_ScrollFixtureListToCurrentFixture(void)
{
    if (DIYLeagueTournament_EnsureCurrentFixtureVisible() != 0) {
        DrawMenu();
    }
}

/* ================================================================
 * DIYLeagueTournamentScrollUp  (SWOS2.s line 42922)
 * ================================================================ */
__attribute__((used, externally_visible))
void DIYLeagueTournamentScrollUp(void)
{
    if (_currentDiyLine == 0) return;
    _currentDiyLine--;
    /* nullsub_15 omitted (no-op) */
    DrawMenu();
}

/* ================================================================
 * DIYLeagueTournamentScrollDown  (SWOS2.s line 42933)
 * ================================================================ */
__attribute__((used, externally_visible))
void DIYLeagueTournamentScrollDown(void)
{
    uint16_t bottom = _currentDiyLine + _numDiyResults;
    /* field_3A + $16 = offset 0x50 = halfTeams (total fixture lines) */
    if (bottom >= table_groups())
        return;
    _currentDiyLine++;
    /* nullsub_15 omitted (no-op) */
    DrawMenu();
}

/* ================================================================
 * DIYLeagueTournament_SetupCurrentFixtureTeamNames  (SWOS2.s line 42615)
 *
 * Gets current fixture team pointers and fills 5 menu entries:
 * "V" separator, left team name, right team name, 2 invisible entries.
 * ================================================================ */

__attribute__((used, externally_visible))
void DIYLeagueTournament_SetupCurrentFixtureTeamNames(void)
{
    DIY_GetCurrentFixtureTeamPtrs();

    /* DIY_GetCurrentFixtureTeamPtrs stores results in fixtureTeam1CompPtr/fixtureTeam2CompPtr */
    uint8_t *team1 = _fixtureTeam1CompPtr;
    uint8_t *team2 = _fixtureTeam2CompPtr;

    MenuEntry *e = &_menuEntries[11];  /* 0x268/56=11 */
    e->isInvisible = 0;
    e->fg = (uintptr_t)_aV;             /* "V" */

    e++;  /* entry 12 */
    e->isInvisible = 0;
    /* DIYTeamStats teamSelOffset (Amiga +0x2B4, now DIY_STANDINGS_OFFSET) → name offset, add selTeamNameBase.
     * teamSelOffset is int32_t (signed) — careerTeam lives BELOW
     * selTeamsPtr in BSS so its offset is negative. Reading into
     * uint32_t and then adding to a pointer on 64-bit zero-extends the
     * value to a huge positive number (~4 GB), and the pointer add
     * carries past the 32-bit boundary, leaving fg with upper-32-bits=2
     * and a low-half that looks almost-valid — exactly the corruption
     * pattern that left the bottom fixture row's left-team-name blank.
     * Keep signed so the 64-bit sign-extension handles negative offsets
     * correctly. */
    {
        int32_t nameOff = ((DIYTeamStats *)(team1 + DIY_STANDINGS_OFFSET))->teamSelOffset;
        e->fg = (uintptr_t)diy_resolve_team_name(nameOff);
    }

    e++;  /* entry 13 */
    e->isInvisible = 0;
    {
        int32_t nameOff = ((DIYTeamStats *)(team2 + DIY_STANDINGS_OFFSET))->teamSelOffset;
        e->fg = (uintptr_t)diy_resolve_team_name(nameOff);
    }

    e++;  /* entry 14 — invisible */
    e->isInvisible = 1;

    e++;  /* entry 15 — invisible */
    e->isInvisible = 1;
#ifdef SWOS_SDL_BUILD
    if(s_ceBoardActive && !s_ceBoardViewOnly)ce_strength_publish(1u,s_ceBoardEventId);
    else Platform_DebugStrengthPublish(0u,0,0,-1,0,0,-1);
#endif
}

/* ================================================================
 * DIYLeagueTournament_DrawPlayMatchAndFixtureHeader  (SWOS2.s line 42604)
 * ================================================================ */
__attribute__((used, externally_visible))
void DIYLeagueTournament_DrawPlayMatchAndFixtureHeader(void)
{
    DIYLeagueTournament_SetupCurrentFixtureTeamNames();

    MenuEntry *e1 = &_menuEntries[1];  /* 0x38/56=1 */
    e1->fg = (uintptr_t)_aPlayMatch;    /* "PLAY MATCH" */
    CallDrawMenuItem(e1);

    CallDrawMultipleItems(5, &_menuEntries[11]);  /* 0x268/56=11, draw 5 entries */
}

/* ================================================================
 * DIYLeagueTournamentNextMatch  (SWOS2.s line 42586)
 * ================================================================ */
__attribute__((used, externally_visible))
void DIYLeagueTournamentNextMatch(void)
{
#ifdef SWOS_SDL_BUILD
    if(s_ceBoardActive && s_ceBoardRoundDone) {
        /* OG: NEXT MATCH after the last fixture of the day returns to
         * the career menu. */
        SetExitMenuFlag();
        return;
    }
#endif
    DIYCompetitionEx *compEx = &_diyCompetitionStart;
    uint8_t *a0 = (uint8_t *)compEx;
    /* +0x60 = minSubstitutes; raw offset wrong on 64-bit, use typed
     * field. See project_raw_offset_64bit_shift_trap.md. */
    int16_t field60 = (int16_t)compEx->minSubstitutes;

    if (field60 == 0) {
        *(int16_t *)&a0[2] = 2;
        SetExitMenuFlag();
        return;
    }

    if (_diyFixtureViewMode == 1) return;

    _diyFixtureViewMode = 1;
    DIYLeagueTournament_ScrollFixtureListToCurrentFixture();
    DIYLeagueTournament_DrawPlayMatchAndFixtureHeader();

    /* loc_132E24 tail: update visibility and draw entries */
    DIYLeagueTournament_UpdateMenuEntryVisibilityAndFocus();
    CallDrawMultipleItems(8, &_menuEntries[1]);  /* 0x38/56=1, draw 8 entries */
}

/* Read-only comparison of the actual OG menu standings with the one
 * canonical world ledger. Pair rows by immutable team ID, not ranking. */
#ifdef SWOS_SDL_BUILD
static uint32_t s_worldTableAuditChecks,s_worldTableAuditFailures;
uint32_t DIY_WorldStandingsAuditChecks(void){return s_worldTableAuditChecks;}
uint32_t DIY_WorldStandingsAuditFailures(void){return s_worldTableAuditFailures;}
void DIY_WorldAuditStandingsAtMenu(void)
{
    /* In OG-only careers the old LWE table is deliberately disabled.
     * Do not report its absence as a missing native OG standing. The
     * resident OG standings are inspected by Expanded_OGWorld_Dashboard. */
    if (_gameType!=4 || EXPANDED_WORLD_OG_ONLY ||
        !ExpandedWorldLive_Clubs())return;
    const DIYCompetitionEx *c=&_diyCompetitionStart;
    unsigned n=(unsigned)c->base.numTeams;
    if(n<2u || n>32u || c->base.hasGroups ||
       c->base.matchPairsPerRound!=1u) {
        fprintf(stderr,"[join-standings] SKIP unsupported OG table n=%u groups=%u phases=%u\n",
                n,(unsigned)c->base.hasGroups,
                (unsigned)c->base.matchPairsPerRound);
        return;
    }
    const DIYTeamStats *first=diy_standings_row(
        (DIYCompetitionEx *)&_diyCompetitionStart,0);
    if(first->teamSelOffset < -1 ||
       (first->teamSelOffset>=0 &&
        (uint32_t)first->teamSelOffset >=(uint32_t)_numSelectedTeams))
        return;
    const TeamFileEx *seed=(const TeamFileEx *)
        diy_resolve_team(first->teamSelOffset);
    const uint16_t seedId=PACK_BE_U16(seed->team.countryNumber,
                                      seed->team.teamOrdinal);
    const uint8_t country=World_FileCountry(seed->team.countryNumber);
    const uint8_t division=ExpandedWorldLive_ClubDivision(seedId);
    ExpandedLiveRow world[32];
    uint32_t found=0;
    if(division==255u ||
       !ExpandedWorldLive_Table(country,division,world,32u,&found)) {
        fprintf(stderr,"[join-standings] SKIP world table missing country=%u div=%u club=%04x\n",
                (unsigned)country,(unsigned)division,(unsigned)seedId);
        return;
    }
    unsigned missing=0,different=0,duplicates=0;
    uint8_t matched[32]={0};
    if(found!=n)++different;
    for(unsigned i=0;i<n;++i) {
        const DIYTeamStats *og=diy_standings_row(
            (DIYCompetitionEx *)&_diyCompetitionStart,(int)i);
        if(og->teamSelOffset < -1 ||
           (og->teamSelOffset>=0 &&
            (uint32_t)og->teamSelOffset >=(uint32_t)_numSelectedTeams)) {
            ++different;
            fprintf(stderr,"[join-standings] BAD IDENTITY row=%u id=%ld\n",
                    i,(long)og->teamSelOffset);
            continue;
        }
        const TeamFileEx *team=(const TeamFileEx *)
            diy_resolve_team(og->teamSelOffset);
        const uint16_t id=PACK_BE_U16(team->team.countryNumber,
                                      team->team.teamOrdinal);
        unsigned j=0;
        for(;j<found;++j)if(world[j].club==id)break;
        if(j==found){++missing;fprintf(stderr,
            "[join-standings] MISSING LWE CLUB=%04x OG PL=%u PTS=%u\n",
            id,(unsigned)og->gamesPlayed,(unsigned)og->points);continue;}
        if(matched[j]){++duplicates;continue;}
        matched[j]=1;
        const ExpandedLiveRow *lw=&world[j];
        if(og->gamesPlayed!=lw->played ||
           og->wins!=lw->wins || og->draws!=lw->drawn ||
           og->losses!=lw->lost || og->goalsFor!=lw->scored ||
           og->goalsAgainst!=lw->conceded ||
           (int32_t)og->points!=lw->points) {
            ++different;
            fprintf(stderr,"[join-standings] DIFF club=%04x OG PL=%u W=%u D=%u L=%u GF=%u GA=%u PTS=%u LWE PL=%u W=%u D=%u L=%u GF=%u GA=%u PTS=%ld\n",
                id,(unsigned)og->gamesPlayed,(unsigned)og->wins,
                (unsigned)og->draws,(unsigned)og->losses,
                (unsigned)og->goalsFor,(unsigned)og->goalsAgainst,
                (unsigned)og->points,(unsigned)lw->played,
                (unsigned)lw->wins,(unsigned)lw->drawn,(unsigned)lw->lost,
                (unsigned)lw->scored,(unsigned)lw->conceded,(long)lw->points);
        }
    }
    for(unsigned j=0;j<found;++j)if(!matched[j])++missing;
    ++s_worldTableAuditChecks;
    if(missing||different||duplicates)++s_worldTableAuditFailures;
    fprintf(stderr,"[join-standings] %s country=%u division=%u OG=%u LWE=%lu differences=%u missing=%u duplicated=%u season=%u checks=%lu failures=%lu\n",
        missing||different||duplicates?"FAIL":"PASS",
        (unsigned)country,(unsigned)division,n,(unsigned long)found,
        different,missing,duplicates,
        (unsigned)ExpandedWorldLive_SeasonYear(),
        (unsigned long)s_worldTableAuditChecks,
        (unsigned long)s_worldTableAuditFailures);
}
#endif

/* ================================================================
 * DIYLeagueTournamentInit  (SWOS2.s line 42219)
 *
 * Initialize DIY league/tournament menu state.
 * ================================================================ */
extern uint16_t _diyTournamentType; /* used by SWOS_AUTOSKIP_LOG */
__attribute__((used, externally_visible))
void DIYLeagueTournamentInit(void)
{
    SWOS_AUTOSKIP_LOG("DIYLeagueInit: ENTER seasonUpdate=%u type=%u viewOnly=%u focusOverride=%u "
                      "minSubs=%u hasGroups=%u",
                      (unsigned)_seasonUpdateInProgress,
                      (unsigned)_diyTournamentType,
                      (unsigned)_diyTournamentViewOnly,
                      (unsigned)_diyInitFocusOverride,
                      (unsigned)_diyCompetitionStart.minSubstitutes,
                      (unsigned)(&_diyCompetitionStart.base)->hasGroups);

    _currentDiyLine = 0;
    _diyAllMatchesPlayed = 0;
    DIYLeagueTournament_UpdateViewOptionsAvailability();

    if (_diyCompetitionStart.minSubstitutes == 0) {
        /* Check hasGroups (field_3A+$E = 0x48) */
        if ((&_diyCompetitionStart.base)->hasGroups == 0) {
            _diyAllMatchesPlayed = 1;
            _diyFixtureViewMode = 0;
        }
    }
#ifdef SWOS_SDL_BUILD
    /* A new manager can join an already running league, and its old local
     * TSKC may still have a stale playable row when the ONE resident OG
     * league has truly completed. Decide menu ACTION visibility BEFORE
     * presenting it; never wait for an illegal extra-fixture callback.
     * This is a read-only projection, not a new season or result writer. */
    if(_gameType==4 && _diyTournamentType!=0u &&
       Expanded_OGWorld_ManagerLeagueFinished(&_diyCompetitionStart)) {
        _diyAllMatchesPlayed=1;
        _diyFixtureViewMode=0;
        fprintf(stderr,"[og-manager-bridge] MODAL_NATIVE_COMPLETE "
                "matches=%u action=READ_ONLY_NO_EXTRA_MATCH\n",
                (unsigned)_diyCompetitionStart.matchesPlayedCount);
    }
#endif

    if (_diyTournamentViewOnly != 0) {
        SWOS_AUTOSKIP_LOG("DIYLeagueInit: viewOnly!=0 -> SetCurrentEntry(10)");
        _diyFixtureViewMode = 0;
        SetCurrentEntry(10);
    }

    /* diyCompetitionStart+DIY_COMPETITION_FIELD_2 = offset 2 */
    *(uint16_t *)&_diyCompetitionStart.base.isActive = 1;

    if (_seasonUpdateInProgress != 0) {
        SWOS_AUTOSKIP_LOG("DIYLeagueInit: seasonUpdate!=0 -> SetCurrentEntry(42)");
        _diyFixtureViewMode = 0;
        SetCurrentEntry(42);
        _menuEntries[9].isInvisible = 1;    /* 0x1F8/56=9 */
        _menuEntries[10].isInvisible = 1;   /* 0x230/56=10 */
    }

    {
        Menu *m = (Menu *)_currentMenu;
        SWOS_AUTOSKIP_LOG("DIYLeagueInit: pre-OnRestore selectedEntry=%d",
                          swos_autoskip_entry_ordinal((void *)m->selectedEntry, _menuEntries));
    }

    /* bra.w *+4 falls through to DIYLeagueTournamentOnRestore */
    DIYLeagueTournamentOnRestore();
#ifdef SWOS_SDL_BUILD
    DIY_WorldAuditStandingsAtMenu();
#endif

    {
        Menu *m = (Menu *)_currentMenu;
        MenuEntry *sel = (MenuEntry *)m->selectedEntry;
        int ord = swos_autoskip_entry_ordinal((void *)m->selectedEntry, _menuEntries);
        SWOS_AUTOSKIP_LOG("DIYLeagueInit: EXIT selectedEntry=%d controlMask=0x%04x onSelect=%p",
                          ord,
                          sel ? (unsigned)sel->controlMask : 0u,
                          sel ? (void *)(uintptr_t)sel->onSelect : (void *)0);
    }
}

/* ================================================================
 * Chunk 151: IsNationalTeamCompetitionOrQualification
 *
 * Scans nationalTeamCompetitionsAndQualifications1 list for a match.
 * Returns 0 if found (is national), 1 if not found.
 *
 * In asm, returns via Z flag: Z=set if found, Z=clear if not found.
 * ================================================================ */
extern void *_nationalTeamCompetitionsAndQualifications1[];

__attribute__((used, externally_visible))
uint16_t IsNationalTeamCompetitionOrQualification(uint32_t key)
{
    uint32_t *p = (uint32_t *)_nationalTeamCompetitionsAndQualifications1;
    while (*p != 0xFFFFFFFF) {
        if (*p == key)
            return 0;  /* found — is national */
        p++;
    }
    return 1;  /* not found — not national */
}

/* ================================================================
 * Chunk 151: InitCompetitionFromRecord
 *
 * Dispatcher: checks record type byte at offset 1 and calls the
 * appropriate init function.
 *   type 0 → InitDIYCompetitionFromTableEntry
 *   type 1 → InitDIYCupFromRecord
 *   else   → InitDIYLeagueFromRecord
 * ================================================================ */
extern void *_europeanCupsandNationalTeamCompetitionsAndQualifications[];
extern void *_countriesTable[];
extern const char *_divisionStringTable[];
extern const char _aCup_0[];
extern const char _aLeague_1[];

/* Helper: check if record pointer is in the european cups / national team list.
 * If found, clear the field at offset 0x3C in the competition buffer. */
static void checkEuropeanCupsAndClear3C(uint8_t *record, uint8_t *comp)
{
    uint32_t *p = (uint32_t *)_europeanCupsandNationalTeamCompetitionsAndQualifications;
    while (*p != 0xFFFFFFFF) {
        if (*p == (uintptr_t)record) {
            ((DIYCompetition *)comp)->substitutesCount = 0;  /* 0x3C */
            return;
        }
        p++;
    }
}

/* Helper: if not a national team competition, prepend country name + space to dst.
 * Returns updated dst pointer.
 *
 * Records like euroCup/cupWinnersCup/uefaCup carry teamNumber = -1 (= 0xFF) at
 * record[2], meaning "no specific country". countriesTable[255] is NULL (the
 * Amiga binary leaves that slot as `dc.l 0`). The original 68k code dereferenced
 * NULL+1 anyway and got back zero bytes from the system vector area, so the
 * empty walk terminated immediately and StringCopy copied an empty string — a
 * latent bug that doesn't fault on Amiga because low memory is mapped there.
 * On SDL low memory is unmapped and the read SIGSEGVs, so we have to bail out
 * explicitly when there's no valid country slot. */
static uint8_t *prependCountryNameIfClub(uint8_t *record, uint8_t *dst)
{
    if (IsNationalTeamCompetitionOrQualification((uintptr_t)record) != 0) {
        uint16_t countryIdx = (uint8_t)((Competition *)record)->teamNumber;
        uint8_t *countryEntry = (uint8_t *)_countriesTable[countryIdx];
        if (countryEntry == 0)
            return dst;
        uint8_t *namePtr = countryEntry + 1;
        while (*namePtr) namePtr++;
        namePtr++; /* past null — points to second string */
        dst = StringCopy(namePtr, dst);
        *dst++ = ' ';
    }
    return dst;
}

/* The competition's name into its 36-byte field (the country first for a club competition),
 * at most 35 characters: a longer one (a world's "EL SALVADOR SEGUNDA DIVISION ORIENTE", 36)
 * ran into namePtr after the field -- the season record's league name was then another
 * string's tail, and which one depended on the build's layout (2026-10-29). 96/97's names all
 * fit, unchanged. */
static void copyCompetitionName(uint8_t *record, uint8_t *field, const uint8_t *name)
{
    uint8_t tmp[96];
    uint8_t *t = prependCountryNameIfClub(record, tmp);
    uint32_t n = 0, room = (uint32_t)(sizeof tmp - (uint32_t)(t - tmp)) - 1;
    while (name && name[n] && n < room) {
        t[n] = name[n];
        n++;
    }
    t[n] = 0;
    const uint32_t cap = (uint32_t)sizeof(((DIYCompetition *)0)->competitionName) - 1;
    uint32_t i = 0;
    for (; i < cap && tmp[i]; i++)
        field[i] = tmp[i];
    field[i] = 0;
}

/* Helper: set pitch type fields at offsets 0x34/0x36 in competition buffer. */
static void setPitchTypeFields(uint8_t *comp)
{
    DIYCompetition *compS = (DIYCompetition *)comp;
    compS->pitchTypeOrSeason = 1;  /* 0x34 */
    if ((int16_t)_pitchType != (int16_t)0xFFFE) {
        compS->pitchTypeOrSeason = 0;
        compS->pitchType = (int16_t)_pitchType;  /* 0x36 */
    }
}

/* ================================================================
 * Chunk 227: InitDIYCompetitionFromTableEntry, InitDIYCupFromRecord,
 *            InitDIYLeagueFromRecord
 * ================================================================ */

__attribute__((used, externally_visible))
void InitDIYCompetitionFromTableEntry(uint16_t idx, uint8_t *table)
{
    /* `table` points at a CompetitionLeague_* record whose
     * `divisions[]` starts at byte 13. The Division struct is
     * 6 bytes per entry. The original asm tested byte
     * (idx*6 + 13) = divisions[idx].teams (field at Division
     * offset 0). */
    Division *divisions = (Division *)(table + 13);
    /* An odd division only where its pair table is real rounds (a world's,
     * include/fixture_rounds.h): the original's odd tables give the career
     * club two matches on some days, which its calendar cannot hold. */
    /* A 26/27 division past the OG pair tables (24 clubs), e.g. the 37 of the
     * Torneo Federal A: its fixtures and calendar are the Competition Engine's. */
    if (!FixtureRounds_Real(divisions[idx].teams) &&
        !(World_Current() == WORLD_2627 && divisions[idx].teams > 24u)) {
        _panicReasonCode = 0x1313;
        PanicHaltLoop();
    }

    Competition       *compHdr = (Competition *)table;
    CompLeagueHeader *league  = (CompLeagueHeader *)table;
    uint16_t d7 = idx;

    DIY_InitCompetitionDefaults();

    uint8_t *a6 = (uint8_t *)&_diyCompetitionStart;
    DIYCompetition *a6s = (DIYCompetition *)a6;
    a6s->substitutesCount = 1;  /* 0x3C */
    checkEuropeanCupsAndClear3C(table, a6);

    a6s->field_2E   = (uint8_t)compHdr->compId;  /* 0x2E */
    a6s->startMonth = compHdr->beginMonth;           /* 0x38 */
    a6s->endMonth   = compHdr->endMonth;             /* 0x39 */

    /* a5+0xA reads a word starting at CompetitionLeague.rounds; the
     * `rounds < 0` sign test asks the original asm whether the
     * MSBit of that combined word is set. */
    if ((int16_t)*(uint16_t *)&league->rounds < 0)
        ((DIYCompetitionEx *)a6)->matchData.league.hasGroupsDiy = 1;

    setPitchTypeFields(a6);

    /* Per-division fields from divisions[idx]. */
    Division *div = &divisions[idx];
    uint16_t d1;

    d1 = (uint8_t)div->promoted;
    a6s->roundComplete = (int16_t)d1;   /* 0x54 */

    d1 = (uint8_t)div->promotedPo;
    if ((int8_t)d1 < 0) {
        d1 = (uint8_t)(-(int8_t)d1);
        d1 >>= 1;
    }
    a6s->competitionFinished = (int16_t)d1;   /* 0x56 */

    d1 = (uint8_t)div->relegated;
    a6s->currentRoundIndex = (int16_t)d1;       /* 0x58 */

    d1 = (uint8_t)div->relegatedPo;
    if ((int8_t)d1 < 0) {
        d1 = (uint8_t)(-(int8_t)d1);
        d1 >>= 1;
    }
    a6s->numRounds = (int16_t)d1;      /* 0x5A */

    int16_t numTeams = (int8_t)div->teams;
    /* The OG league record holds 64 rows. A 26/27 division past that (the 69 of the
     * Copa Simon Bolivar) keeps 64 in this OG shell, the career club among them: the
     * whole field, its fixtures and tables are the Competition Engine's. */
    if (World_Current() == WORLD_2627 && numTeams > 64) {
        extern uint16_t _selTeamNumber;
        uint16_t *ids = ((DIYCompetitionEx *)a6)->matchData.league.leagueTeamIds;
        for (int16_t i = 64; i < numTeams; i++) {
            if (BE_READ_U16(&ids[i]) == _selTeamNumber) {
                const uint16_t swapped = ids[63];
                ids[63] = ids[i];
                ids[i] = swapped;
                break;
            }
        }
        numTeams = 64;
    }
    a6s->numTeams = numTeams;           /* 0x32 */

    a6s->matchPairsPerRound = 1;                /* 0x50 */

    /* Build competition name at offset 4 */
    uint8_t *a1 = a6 + 4;

    /* Division/competition name.
     *
     * The embedded name[] table holds TWO pointers per division — {full name,
     * abbreviation} — so division d7's full name is nameTbl[d7*2] (stride 2),
     * exactly as SelectTeamsFinalMenu (teams.c) and the game-list header
     * (menus.c) index it. The Amiga stride was d7*8 bytes = 2×4-byte slots.
     * Reading nameTbl[d7] instead walked the pairs consecutively, so a
     * multi-division league with custom division names showed the wrong
     * headers during the end-of-season scroll — Australia "1ST DIVISION / 1ST
     * DIVISION / SOUTH DIVISION / SOUTH DIVISION" (NSW + Queensland lost) and
     * New Zealand "NORTHERN REGION / NORTHERN / CENTRAL REGION". The
     * _divisionStringTable fallback is one name per division, so it stays d7. */
    uint8_t *nameSource;
    {
        nameSource = comp_name_at(compHdr, 0) ?
                     (uint8_t *)comp_name_at(compHdr, (size_t)d7 * 2u) :
                     (uint8_t *)_divisionStringTable[d7];
    }
    a6s->namePtr = nameSource;  /* 0x28 */
    copyCompetitionName(table, a1, nameSource);   /* (bounded: the field holds 35) */

    ((DIYCompetitionEx *)a6)->pointsForAWin = (int16_t)league->pointsForWin;

    int8_t typeVal = league->rounds;
    if (typeVal < 0)
        typeVal = 1;
    a6s->playEachTeam = (int16_t)typeVal;  /* 0x5E */

    uint16_t c = (uint8_t)league->subsAndMaxSubs;
    ((DIYCompetitionEx *)a6)->matchData.league.leagueMinSubstitutes = (c & 0xF0) >> 4;
    ((DIYCompetitionEx *)a6)->matchData.league.leagueMaxSubstitutes = c & 0x0F;

    /* A world division's own meetings and mid-season split (include/league_split.h). */
    LeagueSplit_Init((uint8_t)compHdr->teamNumber, d7, 0);
    DIY_RecomputeCompetitionDerivedFields();
    LeagueSplit_Init((uint8_t)compHdr->teamNumber, d7, 1);
    DIY_ShuffleLeagueTeamOrder();
}

__attribute__((used, externally_visible))
void InitDIYCupFromRecord(uint8_t *cupRec)
{
    Competition    *compHdr = (Competition *)cupRec;
    CompCupHeader *cup     = (CompCupHeader *)cupRec;

    if (cup->teams & 1) {
        _panicReasonCode = 0x1313;
        PanicHaltLoop();
    }

    InitDIYCup();

    uint8_t *a6 = (uint8_t *)&_diyCompetitionStart;
    DIYCompetition *a6s = (DIYCompetition *)a6;
    a6s->substitutesCount = 1;  /* 0x3C */
    checkEuropeanCupsAndClear3C(cupRec, a6);

    a6s->field_2E        = (uint8_t)compHdr->compId;  /* 0x2E */
    a6s->subRoundCounter = (int8_t)cup->roundStringBase;  /* 0x5C */
    a6s->startMonth      = compHdr->beginMonth;           /* 0x38 */
    a6s->endMonth        = compHdr->endMonth;             /* 0x39 */

    setPitchTypeFields(a6);

    a6s->numTeams = (int8_t)cup->teams; /* 0x32 */

    /* Build competition name at offset 4 */
    uint8_t *a1 = a6 + 4;

    /* Cup name */
    uint8_t *nameSource = (uint8_t *)_aCup_0; /* "CUP" default */
    {
        char *savedName = comp_name_at(compHdr, 0);
        if (savedName) nameSource = (uint8_t *)savedName;
    }
    a6s->namePtr = nameSource;  /* 0x28 */
    copyCompetitionName(cupRec, a1, nameSource);   /* (bounded: the field holds 35) */

    a6s->playEachTeam = (int8_t)cup->awayGoalsMode;  /* 0x5E */

    uint16_t c = (uint8_t)cup->subsAndPointsForWin;
    ((DIYCompetitionEx *)a6)->minSubstitutes = (c & 0xF0) >> 4;
    ((DIYCompetitionEx *)a6)->pointsForAWin = c & 0x0F;

    /* Count number of rounds: log2(numTeams/2) */
    uint16_t d2 = 0;
    uint16_t d0 = (uint16_t)a6s->numTeams >> 1;   /* 0x32 */
    while (d0) {
        d2++;
        d0 >>= 1;
    }
    d2--;

    /* Unpack round flags from variant tail at &cupRec[0xE].
     * Variants differ past offset 0xE (CompetitionCup_6_2_12 has
     * rounds[6] starting there, CompetitionCup_6_2_64 same), so
     * read as raw bytes — the encoding is the same per-round-byte
     * regardless of variant tail. */
    uint8_t *recPtr = cupRec;
    DIYCompetitionEx *compEx = (DIYCompetitionEx *)a6;
    for (int16_t i = 0; i <= (int16_t)d2; i++) {
        uint8_t flags = recPtr[0xE];
        compEx->matchData.cup.roundLegs[i]      = (flags >> 6) & 3;
        compEx->matchData.cup.roundExtraTime[i] = (flags >> 4) & 3;
        compEx->matchData.cup.roundPenalties[i] = (flags >> 2) & 3;
        recPtr++;
    }

    DIY_InitCupBracketState();

    /* Third-place match — byte 9 = CompetitionCup.numRoundsOverride holds the
     * third-place team count. */
    if (cup->numRoundsOverride != 0) {
        int16_t val = cup->numRoundsOverride;
    
        _diyCompetitionStart.base.numRounds = val;  /* 0x5A (= 0x3A + 0x20) */
    }

    /* Competition.seedReorderFlag == 0 → shuffle. */
    if (compHdr->seedReorderFlag == 0)
        DIY_ShuffleTeamGridPairs();
    WorldCups_CupMade(cupRec);   /* a world cup: its byes, a later season's draw (world_cups.c) */
}

__attribute__((used, externally_visible))
void InitDIYLeagueFromRecord(uint8_t *leagueRec)
{
    uint8_t *a5 = leagueRec;
    Competition *compHdr = (Competition *)leagueRec;

    InitDIYTournament();

    uint8_t *a6 = (uint8_t *)&_diyFileBufferCopy;
    DIYCompetition *a6s = (DIYCompetition *)a6;
    a6s->substitutesCount = 1;  /* 0x3C */
    checkEuropeanCupsAndClear3C(a5, a6);

    a6s->field_2E = (uint8_t)compHdr->compId;  /* 0x2E */
    a6s->matchPairsPerRound = 0;        /* 0x50 */

    if (compHdr->seedReorderFlag != 0) {
        a6s->matchPairsPerRound = 1;  /* 0x50 */

        /* Seed list = the static competition's embedded teamSeedList[] of
         * {country,ordinal} pairs. comp_team_seed_list() handles base+7+offset
         * and the 64-bit name[2] pointer-growth delta; NULL == no list (the asm
         * `beq` sanity check). TeamId is endian-neutral so field access needs no
         * swap; TEAMID_PACK rebuilds the BE key to compare against the BE-packed
         * teamIds below (m68k read this via `move.w (an)+,d0`). Reading raw
         * `*(uint16_t *)` on the LE host would byte-swap and the reorder would
         * no-op — the historical "preset WC wrong groups" bug. */
        const TeamId *seedTable = comp_team_seed_list(compHdr);
        if (seedTable == NULL) {
            _panicReasonCode = 0x5295;
            PanicHaltLoop();
        }
        uint8_t *a3 = ((DIYTournamentState *)a6)->teamIndexOrder;
        int16_t count = (int8_t)a5[0xF] - 1;
        /* Find-loop bound: search ONLY the teams just loaded into
         * diyFileBufferCopy.teamIds — the record's team count (a5[0xF] ==
         * count + 1), NOT a6s->numTeams. At this point numTeams still holds
         * InitDIYTournament's generic init-table default (diyTournamentInit-
         * Table[1] == 24); the real count isn't written until ~40 lines below.
         * With the 24 bound the loop reads past the loaded teams into stale
         * teamIds slots [count..23]; on a season-end auto-advance those carry
         * a previous competition's ids, so a stale entry can falsely match a
         * seed and return an out-of-range index (e.g. 16 for a 16-team euro
         * cup). That index gets swapped into teamIndexOrder and later panics
         * VerifyTeamLoaded(0) in DIY_CacheSelectedTeamPointers. (The original
         * relied on those slots being zero so no false match occurred.) */
        uint16_t numTeams16 = (uint16_t)(count + 1);  /* = a5[0xF], loaded team count */

        for (int16_t i = count; i >= 0; i--) {
            uint16_t seedId = TEAMID_PACK(*seedTable);
            seedTable++;
            uint16_t *teamIds = ((DIYTournamentState *)a6)->teamIds;
            uint16_t d1 = 0;

            /* Find seedId in team list. teamIds (a6+0x9A =
             * diyTournamentTeamIds) is BE-packed; compare against the
             * BE_READ_U16 seedId so both sides are in the same
             * packed-value space on either host endian. */
            while (d1 < numTeams16) {
                if (BE_READ_U16(teamIds) == seedId)
                    break;
                teamIds++;
                d1++;
            }

            if (d1 < numTeams16) {
                /* Check if d1 is already at position a3 */
                if ((uint8_t)d1 != *a3) {
                    /* Swap: find d1 in the shuffle indices and swap with a3 position */
                    uint8_t *scan = ((DIYTournamentState *)a6)->teamIndexOrder;
                    while (*scan != (uint8_t)d1)
                        scan++;
                    uint8_t tmp = *scan;
                    *scan = *a3;
                    *a3 = tmp;
                }
            }

            a3++;
        }
    }

    a6s->startMonth = compHdr->beginMonth;   /* 0x38 */
    a6s->endMonth   = compHdr->endMonth;     /* 0x39 */

    setPitchTypeFields(a6);

    a6s->numTeams = (int8_t)a5[0xF];  /* 0x32 — variant-tail byte */

    /* Build competition name at offset 4 */
    uint8_t *a1 = a6 + 4;

    /* League name */
    uint8_t *nameSource = (uint8_t *)_aLeague_1; /* "LEAGUE" default */
    {
        char *savedName = comp_name_at(compHdr, 0);
        if (savedName) nameSource = (uint8_t *)savedName;
    }
    a6s->namePtr = nameSource;  /* 0x28 */
    copyCompetitionName(a5, a1, nameSource);   /* (bounded: the field holds 35) */

    a6s->menuState = (int8_t)a5[0xA];              /* 0x4A */

    uint16_t dc = a5[0xD];
    a6s->roundIterator = (dc & 0xF0) >> 4;    /* 0x4C */
    a6s->numTeamsInStage = dc & 0x0F;                     /* 0x4E */

    DIYTournamentSlot *firstSlot = ((DIYTournamentState *)a6)->slots;
    firstSlot->_pad_00[0] = 0;
    firstSlot->_pad_00[1] = 0;

    int16_t d7 = (int8_t)a5[0xC];
    int16_t d6 = (int8_t)a5[0xB];

    uint8_t *a2 = a5 + 0x22;
    uint8_t *stageRec = a5 + 0xE;
    DIYTournamentSlot *slot = firstSlot;

    /* First stage header — a0 == a6 here, so within struct */
    int8_t numStages = (int8_t)*stageRec++;
    a6s->totalMatchesInRound = (int16_t)numStages;  /* 0x52 */

    int8_t numTeamsPerStage = (int8_t)*stageRec;
    a6s->numTeams = (int16_t)numTeamsPerStage;  /* 0x32 */

    int16_t d2 = a6s->totalMatchesInRound - 1;  /* 0x52 */

    for (; d2 >= 0; d2--) {
        slot->seedingType  = (int8_t)a5[9];
        slot->initConst168 = d7;
        slot->playEachTeam = d6;

        uint16_t groupTeams = *stageRec++;
        slot->numTeams = groupTeams;

        slot->doubleCount = 0;
        uint8_t cupFlag = *stageRec;
        if ((int8_t)cupFlag < 0) {
            /* High bit signals "doubled cup-bracket count" — also flagged
             * on the first slot's _pad_00 word. */
            *(uint16_t *)firstSlot->_pad_00 = 1;
            slot->doubleCount = 1;
            cupFlag = 0;
        }
        slot->isLeagueFormat = cupFlag;

        uint8_t matchesVal = *stageRec++;
        slot->groups = matchesVal;

        uint8_t groupCount = *stageRec++;
        slot->teamsPerGroup = groupCount;

        /* Validate: if cup mode and group count is odd, panic -- not in a world: the SWOS 96/97
         * Mod's exe allows odd groups (historic.py odd_groups: the groups are DIY leagues, which
         * rest a club each day; the Poule Scudetto's groups of 3) */
        if (slot->isLeagueFormat != 0 && World_Current() == WORLD_9697) {
            if (groupCount & 1) {
                _panicReasonCode = 0x1313;
                PanicHaltLoop();
            }
        }

        uint8_t qualifiers = *stageRec;
        slot->divisionFactor = qualifiers;

        /* Unpack round flags from a2 */
        uint8_t flags = *a2++;
        slot->formatFlag16E = (flags >> 6) & 3;
        slot->initConst170  = (flags >> 4) & 3;
        slot->formatFlag172 = (flags >> 2) & 3;

        slot += 1;   /* next tournament slot (sizeof == stride 0x76, both arches) */
    }

    /* The trailing slot carries the number of teams left when the competition
     * ends, and the info screen prints it under the last round's arrow
     * (DesignDIYTournamentOnDraw). That is the QUALIFIER count of the last
     * stage, not its team count.
     *
     * The asm is `move.w $EE(a0),$162(a0)` with a0 = the slot after the last
     * initialised one. The slot stride is 0x76 and numTeams sits at 0x162, so
     * the SOURCE $EE is 0x164 - 0x76 = slot[-1].DIVISIONFACTOR; slot[-1].numTeams
     * would be $EC. This port read $EC — one 16-bit field too early — so a
     * World Cup qualification whose last stage is "1 GROUP OF 6, TOP 2 QUALIFY"
     * printed 6 where it should print 2 (Asia), 6 where it should print 3
     * (North America), 8 where it should print 5 (Africa). Reported by a player
     * with a screenshot of both. */
    if (a6s->totalMatchesInRound != 6) {  /* 0x52 (= 0x3A + 0x18) */
        slot->numTeams = slot[-1].divisionFactor;
    }

    DIYTournament_RecalculateMatchesPerTeam();
    DIY_LoadCurrentCompetitionSlot();
}

__attribute__((used, externally_visible))
void InitCompetitionFromRecord(uint16_t index, uint8_t *record)
{
    int8_t type = ((Competition *)record)->type;
    if (type == 0)
        InitDIYCompetitionFromTableEntry(index, record);
    else if (type == 1)
        InitDIYCupFromRecord(record);
    else
        InitDIYLeagueFromRecord(record);
}

/* ================================================================
 * Chunk 152 — DIY League/Tournament Match Callbacks & Visibility
 * ================================================================ */

extern uint16_t _diyTournamentType;
extern uint16_t _careerLoadedFlag;
extern uint16_t _fireResetFlag;
extern uint16_t _highlightedLeagueTeamId;

extern uint16_t DIY_PlayOrSimulateLeagueFixture(int16_t allowSquadChanges, int16_t selector);

extern void SetCurrentEntry(uint16_t index);

/* ================================================================
 * DIYLeagueTournamentMatch  (SWOS2.s line 42381)
 *
 * Menu callback (a5=entry). Stores ordinal to field3A+4, calls
 * MatchCommon with action=2 (play match).
 * ================================================================ */
__attribute__((used, externally_visible))
void DIYLeagueTournamentMatch(MenuEntry *entry)
{
    *(uint16_t *)&_diyCompetitionStart.base.slotStateA = entry->ordinal;
    DIYLeagueTournamentMatchCommon(2);
}

/* ================================================================
 * DIYLeagueTournamentOnSelect4  (SWOS2.s line 42388)
 *
 * Menu callback. Stores ordinal to field3A+4, calls MatchCommon
 * with action=3 (view highlights from match list).
 * ================================================================ */
__attribute__((used, externally_visible))
void DIYLeagueTournamentOnSelect4(MenuEntry *entry)
{
    *(uint16_t *)&_diyCompetitionStart.base.slotStateA = entry->ordinal;
    DIYLeagueTournamentMatchCommon(3);
}

/* ================================================================
 * DIYLeagueTournamentResult  (SWOS2.s line 42395)
 *
 * Menu callback. Stores ordinal to field3A+4, calls MatchCommon
 * with action=0 (show result/simulate).
 * ================================================================ */
__attribute__((used, externally_visible))
void DIYLeagueTournamentResult(MenuEntry *entry)
{
    *(uint16_t *)&_diyCompetitionStart.base.slotStateA = entry->ordinal;
    DIYLeagueTournamentMatchCommon(0);
}

/* ================================================================
 * DIYLeagueTournamentViewMatch  (SWOS2.s line 42402)
 *
 * Menu callback. Stores ordinal to field3A+8, calls MatchCommon
 * with action=1 (view match replay).
 * ================================================================ */
__attribute__((used, externally_visible))
void DIYLeagueTournamentViewMatch(MenuEntry *entry)
{
    *(uint16_t *)&_diyCompetitionStart.base.slotStateC = entry->ordinal;
    DIYLeagueTournamentMatchCommon(1);
}

/* ================================================================
 * DIYLeagueTournamentViewHighlights  (SWOS2.s line 42409)
 *
 * Menu callback. Stores ordinal to field3A+8, calls MatchCommon
 * with action=3 (view highlights).
 * ================================================================ */
__attribute__((used, externally_visible))
void DIYLeagueTournamentViewHighlights(MenuEntry *entry)
{
    *(uint16_t *)&_diyCompetitionStart.base.slotStateC = entry->ordinal;
    DIYLeagueTournamentMatchCommon(3);
}

/* ================================================================
 * DIYLeagueTournamentViewResult  (SWOS2.s line 42416)
 *
 * Menu callback. Stores ordinal to field3A+8, calls MatchCommon
 * with action=0 (view result).
 * ================================================================ */
__attribute__((used, externally_visible))
void DIYLeagueTournamentViewResult(MenuEntry *entry)
{
    extern uint16_t _youreSacked;
    extern uint16_t _gameType;
    SWOS_AUTOSKIP_LOG("[bug1] DIYLeagueTournamentViewResult CALLED: ordinal=%u "
                      "youreSacked=%u gameType=%u",
                      (unsigned)entry->ordinal,
                      (unsigned)_youreSacked, (unsigned)_gameType);
    *(uint16_t *)&_diyCompetitionStart.base.slotStateC = entry->ordinal;
    DIYLeagueTournamentMatchCommon(0);
}

/* ================================================================
 * DIYLeagueTournamentMatchCommon  (SWOS2.s line 42422)
 *
 * Common match handler. Calls DIY_PlayOrSimulateLeagueFixture,
 * updates view state, sorts league table, redraws menu.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIYLeagueTournamentMatchCommon(uint16_t action)
{
#ifdef SWOS_SDL_BUILD
    if(s_ceBoardActive) {
        if(action==0u || action==2u)ce_board_action(action);
        else {fprintf(stderr,"[universal-og-board] UNSUPPORTED_ACTION=%u\n",(unsigned)action);SetExitMenuFlag();}
        return;
    }
    /* The 2026/27 universal career must NEVER mutate its results through
     * the old DIY standings/fixture writer. If the original OG tournament
     * VIEW RESULT callback reaches here, use the SAME JSON manager fixture
     * and original fast OG scorer; MATCH remains full original 50 Hz.
     * The full historical OG board UI itself is a separate adapter:
     * do not synthesize a table or re-enter the old DIY competition. */
    if(_gameType==4 && ExpandedUniversalLive_Active()) {
        if(action==0u)
            (void)ExpandedUniversalLive_ViewManagerResult();
        else if(action==2u)
            (void)ExpandedUniversalLive_PlayManager();
        else
            fprintf(stderr,"[universal-live] OG_BOARD_UNSUPPORTED_ACTION "
                "action=%u no-legacy-writer=1\n",(unsigned)action);
        return;
    }
#endif
    /* ASM passes d6 (allowSquadChanges) implicitly via register preservation
     * from the outer caller. diyTournamentType==1 for career (squad changes allowed),
     * 0 for standalone DIY (no squad changes). */
    /* PLAY MATCH may be the only visible button for a human club.
     * Before the hiring date use the regular result simulator instead. */
    if (Expanded_MidseasonJoin_Active() && action != 0) {
        action=0;
        Expanded_MidseasonJoin_RecordForcedSimulation();
    }
#ifdef SWOS_SDL_BUILD
    /* A button event queued before the completed menu was redrawn must
     * never invoke a 241st OG fixture. The same native proof decides the
     * modal action and this callback; preserve original EXIT/results. */
    if(_gameType==4 && _diyTournamentType!=0u &&
       Expanded_OGWorld_ManagerLeagueFinished(&_diyCompetitionStart)) {
        _diyAllMatchesPlayed=1;
        _diyFixtureViewMode=0;
        DIYLeagueTournament_UpdateMenuEntryVisibilityAndFocus();
        DrawMenu();
        fprintf(stderr,"[og-manager-bridge] STALE_MODAL_ACTION_BLOCKED "
                "matches=%u native-OG=COMPLETE no-replay=1\n",
                (unsigned)_diyCompetitionStart.matchesPlayedCount);
        return;
    }
#endif
    uint16_t result = DIY_PlayOrSimulateLeagueFixture(_diyTournamentType, action);
    if (result != 0) {
#ifdef SWOS_SDL_BUILD
        /* The native resident modal owns a transaction per REAL OG
         * fixture. A canceled manual match is not a score or CAR event. */
        extern void Expanded_OGWorld_BoliviaModalCancel(void);
        Expanded_OGWorld_BoliviaModalCancel();
        if(_gameType==4 && Expanded_OGWorld_ManagerLeagueFinished(
                               &_diyCompetitionStart)) {
            /* Rejected fixture must not leave an actionable PLAY button
             * selected; OG native callbacks handle the season transition. */
            _diyAllMatchesPlayed=1;
            _diyFixtureViewMode=0xffffu;
            DIYLeagueTournament_UpdateMenuEntryVisibilityAndFocus();
            DrawMenu();
        }
#endif
        return;
    }

    DIYLeagueTournament_UpdateViewOptionsAvailability();
    _diyFixtureViewMode = 0xFFFF;   /* -1 = show results */
    /* nullsub_15 omitted (no-op) */

    /* diyLeftTeamPtr/diyRightTeamPtr/diyLeftTeamResult/diyRightTeamResult
     * populated by internal match/sim code */

    uint16_t setAllPlayed = 0;

    if (_diyCompetitionStart.matchData.league.hasGroupsDiy != 0) {
        /* With groups: move separator entry x to 0x97 */
        _menuEntries[10].x = 0x97;  /* entry at $230/56 = 10 */
        setAllPlayed = 1;
    } else {
        DIYCompetitionEx *a0Ex = &_diyCompetitionStart;
        if (_diyTournamentType != 0) {
            /* Tournament: check leagueCurrentSlot (a0+0x1C0, used as phase-boundary flag) */
            if ((int16_t)a0Ex->leagueCurrentSlot != 0)
                setAllPlayed = 1;
            /* else fall through to league check */
        }
        if (!setAllPlayed) {
            /* League check: minSubstitutes (=section counter) == 0 AND base.hasGroups != 1 */
            if ((int16_t)a0Ex->minSubstitutes == 0 && a0Ex->base.hasGroups != 1)
                setAllPlayed = 1;
        }
    }

    if (setAllPlayed)
        _diyAllMatchesPlayed = 1;

    DIY_SortLeagueTableByStandings();
    DIYSetTeamNamesAndResults();
    DIYLeagueTournament_EnsureCurrentFixtureVisible();
    DIYLeagueTournament_UpdateMenuEntryVisibilityAndFocus();
    DrawMenu();
}

/* ================================================================
 * DIYLeagueTournament_UpdateMenuEntryVisibilityAndFocus
 * (SWOS2.s line 42486)
 *
 * Controls which menu entries are visible/hidden and sets the
 * current selected entry based on view mode and game state.
 * ================================================================ */
__attribute__((used, externally_visible))
void DIYLeagueTournament_UpdateMenuEntryVisibilityAndFocus(void)
{
#ifdef SWOS_SDL_BUILD
    if(s_ceBoardActive) {
        /* Same visible entries/focus as the ORIGINAL OG career branches
         * below (show_next_match / show_match_view / all played), applied
         * to the CE round: no extra button, page or label. */
        unsigned i;
        for(i=1u;i<=8u;++i)_menuEntries[i].isInvisible=1;
        if(s_ceBoardViewOnly) {
            ce_board_extra_buttons();
            SetCurrentEntry(10u); /* view-only => EXIT */
            return;
        }
        if((int16_t)_diyFixtureViewMode<=0 || s_ceBoardRoundDone) {
            /* OG after a result: NEXT MATCH to the following fixture,
             * or back to the career menu after the last one. */
            _menuEntries[1].fg=(uintptr_t)_aNextMatch;
            _menuEntries[1].isInvisible=0;
            SetCurrentEntry(1u);
            return;
        }
        if(s_ceBoardEventId!=s_ceBoardManagerEvent) {
            /* OG career CPU v CPU: VIEW RESULT only, in VIEW MATCH place */
            _menuEntries[8].isInvisible=0;
            _menuEntries[8].x=_menuEntries[6].x;
            _menuEntries[8].dwWidth=0xCA;
            SetCurrentEntry(8u);
        } else {
            /* OG human fixture: MATCH (OG 50 Hz) + RESULT (OG quick) */
            _menuEntries[3].isInvisible=0;
            _menuEntries[5].isInvisible=0;
            SetCurrentEntry(3u);
        }
        return;
    }
#endif
    /* If view-only mode, hide entries 1-8 (action buttons) */
    if (_diyTournamentViewOnly != 0) {
        _menuEntries[1].isInvisible = 1;
        _menuEntries[2].isInvisible = 1;
        _menuEntries[3].isInvisible = 1;
        _menuEntries[4].isInvisible = 1;
        _menuEntries[5].isInvisible = 1;
        _menuEntries[6].isInvisible = 1;
        _menuEntries[7].isInvisible = 1;
        _menuEntries[8].isInvisible = 1;
        return;
    }

    DIYCompetitionEx *compEx = &_diyCompetitionStart;

    if (_diyAllMatchesPlayed != 0) {
        /* All matches played */
        if (_diyTournamentType == 0)
            _fireResetFlag = 1;

        /* Hide entries 1, 3-8 */
        _menuEntries[1].isInvisible = 1;
        _menuEntries[3].isInvisible = 1;
        _menuEntries[4].isInvisible = 1;
        _menuEntries[5].isInvisible = 1;
        _menuEntries[6].isInvisible = 1;
        _menuEntries[7].isInvisible = 1;
        _menuEntries[8].isInvisible = 1;

        SetCurrentEntry(10);
        return;
    }

    /* Not all played — check minSubstitutes (parent +0x60). Asm reads
     * `*(int16_t *)&a1[0x60]` — that's the 32-bit raw offset to
     * `minSubstitutes`. On 64-bit `DIYCompetition` grew from 0x60 to
     * 0x68 (namePtr pointer-width change), so the raw offset lands
     * inside the base struct's padding (reads as 0) and the menu always
     * takes the "NEXT ROUND" branch instead of showing MATCH/RESULT
     * for the player's pending fixture. Use the typed field.
     * See memory project_raw_offset_64bit_shift_trap.md. */
    if ((int16_t)compEx->minSubstitutes != 0) {
        /* minSubstitutes != 0 — check fixture view mode */
        if ((int16_t)_diyFixtureViewMode <= 0)
            goto show_next_match;
        /* diyFixtureViewMode > 0 — show match view options */
        goto show_match_view;
    }

    /* field $60 == 0 — show "NEXT ROUND" */
    _fireResetFlag = 1;
    _menuEntries[1].fg = (uintptr_t)_aNextRound;
    goto show_next_button;

show_next_match:
    _menuEntries[1].fg = (uintptr_t)_aNextMatch;

show_next_button:
    /* Show entry 1, hide entries 3-8 */
    _menuEntries[1].isInvisible = 0;
    _menuEntries[3].isInvisible = 1;
    _menuEntries[4].isInvisible = 1;
    _menuEntries[5].isInvisible = 1;
    _menuEntries[6].isInvisible = 1;
    _menuEntries[7].isInvisible = 1;
    _menuEntries[8].isInvisible = 1;

    if (_diyInitFocusOverride != 0) {
        _diyInitFocusOverride = 0;
        SetCurrentEntry(10);
        return;
    }
    SetCurrentEntry(1);
    return;

show_match_view:
    /* Hide entry 1 */
    _menuEntries[1].isInvisible = 1;

    {
        uint16_t teamClass = DIY_GetCurrentFixtureTeamClass();
        if (teamClass == 0 || teamClass == 1) {
            /* Both teams computer-controlled — show VIEW options (6,8), hide 7 */
            _menuEntries[6].isInvisible = 0;
            _menuEntries[7].isInvisible = 0;  /* cleared then re-set below */
            _menuEntries[8].isInvisible = 0;
            _menuEntries[7].isInvisible = 1;  /* net: entry 7 hidden */

            /* Hide entries 3-5 (MATCH options) */
            _menuEntries[3].isInvisible = 1;
            _menuEntries[4].isInvisible = 1;
            _menuEntries[5].isInvisible = 1;

            /* Career mode check: hide entry 6 if career */
            if (_careerLoadedFlag != 0) {
                _menuEntries[6].isInvisible = 1;
                /* Copy x from entry 6 to entry 8, set entry 8 width */
                _menuEntries[8].x = _menuEntries[6].x;
                _menuEntries[8].dwWidth = 0xCA;
            }

            SetCurrentEntry(*(uint16_t *)&_diyCompetitionStart.base.slotStateC);
            return;
        }

        /* Human team involved — show PLAY options (entries 3,5), hide entry 4 */
        _menuEntries[3].isInvisible = 0;
        _menuEntries[4].isInvisible = 0;  /* cleared then re-set below */
        _menuEntries[5].isInvisible = 0;
        _menuEntries[4].isInvisible = 1;  /* net: entry 4 hidden */

        /* Hide entries 6-8 (VIEW options) */
        _menuEntries[6].isInvisible = 1;
        _menuEntries[7].isInvisible = 1;
        _menuEntries[8].isInvisible = 1;

        SetCurrentEntry(*(uint16_t *)&_diyCompetitionStart.base.slotStateA);
        return;
    }
}


#ifdef SWOS_SDL_BUILD
/* JSON CE -> ORIGINAL OG TABLE SCREEN, modeled after the Bolivia resident
 * pilot. Unlike Bolivia, CE owns the real fixtures and standings: this
 * image is disposable and must NEVER reach the old competition writer or
 * a CAR checkpoint. All manager actions still use the one CE event. */
static int s_ceBoardActive;
static int s_ceBoardHomeRow,s_ceBoardAwayRow,s_ceBoardCommitted;
static uint64_t s_ceBoardEventId; /* current board fixture (OG current fixture) */
static uint64_t s_ceBoardDetailEvent; /* last played fixture shown on this board */
static int s_ceBoardViewOnly; /* no action can write a CE match from WORLD */
/* OG round of the manager's league: same edition, same civil day, CE order.
 * Only event ids are kept; every state is re-read from the CE ledger. */
static uint64_t s_ceBoardRound[32];
static unsigned s_ceBoardRoundCount;
static ExpandedClubKey s_ceBoardClubs[64];
static unsigned s_ceBoardClubCount;
static DIYCompetitionEx s_ceBoardSavedCompetition;
static DIYTournamentState s_ceBoardSavedTournament;
static TeamFileEx *s_ceBoardSavedTeams;
static TeamFileEx *s_ceBoardWorkingTeams;
static uint16_t s_ceBoardSavedCount,s_ceBoardSavedType;
static uint16_t s_ceBoardSavedView,s_ceBoardSavedOnly;
static uint16_t s_ceBoardSavedAll,s_ceBoardSavedFocus;
static uint16_t s_ceBoardSavedLine,s_ceBoardSavedRows;
static uint16_t s_ceBoardSavedLoaded;
static uint16_t s_ceBoardSavedViewAvailable,s_ceBoardSavedHighlight;
static uint16_t s_ceBoardSavedFireReset,s_ceBoardSavedWriteOnly;
static uint8_t s_ceBoardSavedPhase;

static void ce_board_restore_original(void)
{
    memcpy(&_diyCompetitionStart,&s_ceBoardSavedCompetition,
           sizeof _diyCompetitionStart);
    memcpy(&_diyFileBufferCopy,&s_ceBoardSavedTournament,
           sizeof _diyFileBufferCopy);
    memcpy(_selectedTeams,s_ceBoardSavedTeams,sizeof _selectedTeams);
    _numSelectedTeams=s_ceBoardSavedCount;
    _diyTournamentType=s_ceBoardSavedType;
    _diyFixtureViewMode=s_ceBoardSavedView;
    _diyTournamentViewOnly=s_ceBoardSavedOnly;
    _diyAllMatchesPlayed=s_ceBoardSavedAll;
    _diyInitFocusOverride=s_ceBoardSavedFocus;
    _currentDiyLine=s_ceBoardSavedLine;
    _numDiyResults=s_ceBoardSavedRows;
    _careerLoadedFlag=s_ceBoardSavedLoaded;
    _diyLeagueTournament_viewOptionsAvailable=s_ceBoardSavedViewAvailable;
    _highlightedLeagueTeamId=s_ceBoardSavedHighlight;
    _fireResetFlag=s_ceBoardSavedFireReset;
    _writeOnlyVar01=s_ceBoardSavedWriteOnly;
    _viewRandomPhase=s_ceBoardSavedPhase;
}
/* CE RULES uses the original OG league info layout for every format.
 * Only visual slots are written; never initialise a fake OG competition. */
static char s_ceBasicText[6][48];
static void ce_basic_rules_text(unsigned i,const char *str)
{
    MenuEntry *e=&_menuEntries[i];
    e->content=ENTRY_STRING;e->fg=(uintptr_t)str;e->stringFlags=0;
    e->onSelect=NULL;e->beforeDraw=NULL;e->afterDrawCb=NULL;
    e->isInvisible=0;e->isDisabled=1;
    if(e->background==2)e->bgColor=(e->bgColor&0xfff0u)|9u;
}
static void ce_basic_rules_more(MenuEntry *e)
{
    (void)e;
    (void)ExpCeViewer_OpenRules(s_ceBasicRulesKey);
    DrawMenu();
}
static void ce_basic_rules_render(void)
{
    const ExpCeDef *d=ExpCe_Definition(s_ceBasicRulesKey.competition.stable_competition);
    const ExpCeEdition *ed=ExpCe_Edition(s_ceBasicRulesKey);
    const ExpCePhaseDef *p,*last;
    MenuEntry *more,*back;
    static const char *const months[]={"","JAN","FEB","MAR","APR","MAY","JUN",
        "JUL","AUG","SEP","OCT","NOV","DEC"};
    unsigned i;
    for(i=0;i<6u;++i)snprintf(s_ceBasicText[i],sizeof s_ceBasicText[i],"NO DATA");
    if(d && d->world==s_ceBasicRulesKey.competition.world) {
        snprintf(s_ceBasicText[0],sizeof s_ceBasicText[0],"%.39s",d->name);
        if(ed && ExpandedEditionKey_Equal(ed->key,s_ceBasicRulesKey) &&
           ed->def_id==d->id && ed->rules_hash==d->rules_hash && !d->missing[0]) {
            if(d->clubs)snprintf(s_ceBasicText[2],sizeof s_ceBasicText[2],"%u",(unsigned)d->clubs);
            if(d->nphases && d->nphases<=EXP_CE_MAX_PHASES) {
                p=&d->phases[0];last=&d->phases[d->nphases-1u];
                if(!p->missing[0] && !last->missing[0] && p->has_window && last->has_window &&
                   p->window.first_m>=1u && p->window.first_m<=12u &&
                   last->window.last_m>=1u && last->window.last_m<=12u)
                    snprintf(s_ceBasicText[1],sizeof s_ceBasicText[1],"%s - %s",
                             months[p->window.first_m],months[last->window.last_m]);
                if(!p->missing[0] && p->kind==EXP_CE_PHASE_TABLE && p->meetings)
                    snprintf(s_ceBasicText[3],sizeof s_ceBasicText[3],"X %u",(unsigned)p->meetings);
                if(!p->missing[0] && p->kind==EXP_CE_PHASE_TABLE && p->table.provenance)
                    snprintf(s_ceBasicText[4],sizeof s_ceBasicText[4],"%u",(unsigned)p->table.win);
                if(!p->missing[0] && p->match.provenance)
                    snprintf(s_ceBasicText[5],sizeof s_ceBasicText[5],"%u FROM %u",
                             (unsigned)p->match.subs,(unsigned)p->match.bench);
            }
        }
    }
    for(i=0u;i<24u;++i){_menuEntries[i].isInvisible=1;_menuEntries[i].isDisabled=1;}
    ce_basic_rules_text(1,s_ceBasicText[0]);_menuEntries[1].bgColor=0x17;
    ce_basic_rules_text(3,"NUMBER OF TEAMS");ce_basic_rules_text(4,"PLAY EACH TEAM");
    ce_basic_rules_text(5,"POINTS FOR A WIN");ce_basic_rules_text(6,"SUBSTITUTES");
    ce_basic_rules_text(8,"SEASON");
    ce_basic_rules_text(10,s_ceBasicText[1]);
    _menuEntries[10].dwWidth=_menuEntries[13].dwWidth;
    ce_basic_rules_text(13,s_ceBasicText[2]);
    ce_basic_rules_text(14,s_ceBasicText[3]);
    ce_basic_rules_text(15,s_ceBasicText[4]);
    ce_basic_rules_text(16,s_ceBasicText[5]);
    _menuEntries[16].dwWidth=_menuEntries[13].dwWidth;
    back=&_menuEntries[22];back->isInvisible=back->isDisabled=0;
    back->leftEntry=20;back->rightEntry=-1;back->upEntry=back->downEntry=-1;
    back->skipLeftEntry=back->skipRightEntry=-1;
    more=&_menuEntries[20];more->isInvisible=more->isDisabled=0;
    more->content=ENTRY_STRING;more->fg=(uintptr_t)"MORE RULES";
    more->onSelect=ce_basic_rules_more;more->beforeDraw=NULL;more->afterDrawCb=NULL;
    more->leftEntry=-1;more->rightEntry=22;more->upEntry=more->downEntry=-1;
    more->skipLeftEntry=more->skipRightEntry=-1;
    SetCurrentEntry(22u);
}
int ExpCeViewer_BasicRulesMenuActive(void)
{
    extern uintptr_t _currentMenuPtr;
    return s_ceBasicRulesActive && _currentMenuPtr==(uintptr_t)_designDiyLeagueMenu;
}
int ExpCeViewer_OpenBasicRules(ExpandedEditionKey key)
{
    const ExpCeDef *d=ExpCe_Definition(key.competition.stable_competition);
    if(s_ceBasicRulesActive || !ExpCeViewer_Active() || !d ||
       d->world!=key.competition.world || key.competition.world!=(uint16_t)World_Current())
        return 0;
    s_ceBasicRulesKey=key;s_ceBasicRulesActive=1;
    ShowMenu(_designDiyLeagueMenu);
    s_ceBasicRulesActive=0;memset(&s_ceBasicRulesKey,0,sizeof s_ceBasicRulesKey);
    return 1;
}
static int ce_rules_open_board(void)
{
    ExpandedUniversalRegistry *r;
    const ExpandedUniversalFixture *f;
    if(!s_ceBoardActive || !ExpCeViewer_Active())return 0;
    r=ExpandedUniversal_CarRegistry();
    f=r?ExpandedUniversal_Find(r,s_ceBoardEventId):NULL;
    if(f)(void)ExpCeViewer_OpenBasicRules(f->key.edition);
    return 1;
}
/* Actual CE fixture identity, same resident roster mapping as run_match.
 * Preview values are derived by the OG skill routine, not a CE rating.
 * Name coordinates are taken from the already unpacked OG header entries. */
static void ce_strength_publish(unsigned board,uint64_t event)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    const ExpandedUniversalFixture *f=r?ExpandedUniversal_Find(r,event):NULL;
    ExpCeMatchRules mr;
    ExpCeTableRules tr;
    ExpandedClubKey manager={0};
    extern uint16_t _youreSacked;
    extern void *_charTables[];
    int valid[2]={-1,-1},x[2]={0,0},y[2]={0,0};
    const uint16_t raw=(uint16_t)(((uint16_t)_careerTeam.team.countryNumber<<8)|_careerTeam.team.teamOrdinal);
    const int hasManager=!_youreSacked && _selTeamNumber==raw &&
        ExpandedUniversal_NativeTeamKey(&_careerTeam,&manager);
    if(!f || !ExpCe_RulesForFixture(f,&mr,&tr)){
        Platform_DebugStrengthPublish(0u,0,0,-1,0,0,-1);return;
    }
    for(unsigned i=0;i<2u;++i) {
        const ExpandedClubKey key=i?f->away:f->home;
        const int own=hasManager && ExpandedClubKey_Equal(manager,key);
        TeamFileEx *team=own?&_careerTeam:ExpandedUniversalCatalog_Roster(key);
        const MenuEntry *e=&_menuEntries[12u+i];
        uint16_t xact=0u,xbase=0u;
        uint8_t *chars=(uint8_t *)_charTables[(e->stringFlags&STR_FLAGS_MASK)>>4];
        if(e->isInvisible || !e->fg || !chars || e->y<8u)continue;
        {
            uint8_t name[18];
            unsigned w;
            snprintf((char *)name,sizeof name,"%.17s",(const char *)e->fg);
            w=GetTextWidth(name,chars);
            if(e->stringFlags&0x8000u)x[i]=(int)e->x+(int)w/2;
            else if(e->stringFlags&0x4000u)x[i]=(int)e->x+(int)e->dwWidth-1-(int)w/2;
            else x[i]=(int)e->x+(int)e->dwWidth/2;
            y[i]=(int)e->y-8;
        }
        if(ExpandedUniversal_NativeQuickXIStrength(f,team,i,mr.bench,&xact,&xbase))
            valid[i]=1000+(int)((xact&255u)<<8)+(int)(xbase&255u);
    }
    Platform_DebugStrengthPublish(board,x[0],y[0],valid[0],x[1],y[1],valid[1]);
}
#include "world_manifest.h"
#include "expanded_ce_native_view_links.h"
/* Exact competition scope while its original native board is mounted.
 * Do not consult stat columns, selected roster or the previous viewer. */
static int s_ceExplicitStats;
static ExpandedEditionKey s_ceExplicitStatsKey;
int ExpCeViewer_OpenEditionStats(ExpandedEditionKey key)
{
    int ok;
    const ExpCeEdition *ed=ExpCe_Edition(key);
    if(!ExpCeViewer_Active() || s_ceExplicitStats || !ed || ed->state>=EXP_CE_ED_ARCHIVED)return 0;
    s_ceExplicitStats=1;s_ceExplicitStatsKey=key;
    ok=ce_stats_for_edition(key);
    s_ceExplicitStats=0;memset(&s_ceExplicitStatsKey,0,sizeof s_ceExplicitStatsKey);
    return ok;
}
int ExpandedUniversal_StatsEdition(ExpandedEditionKey *out)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    const ExpandedUniversalFixture *f;
    if(!out || !r || r->recovery_required || World_Current()!=WORLD_2627)return 0;
    if(s_ceExplicitStats){*out=s_ceExplicitStatsKey;return ExpCe_Edition(*out)!=NULL;}
    if(s_ceNativeCup.active) {
        *out=s_ceNativeCup.edition;
        return ExpCe_Edition(*out)!=NULL;
    }
    if(!s_ceBoardActive)return 0;
    f=ExpandedUniversal_Find(r,s_ceBoardEventId);
    if(!f || !ExpCe_Edition(f->key.edition))return 0;
    *out=f->key.edition;return 1;
}
static int ce_native_cup_is_active(void){return s_ceNativeCup.active;}
static int ce_native_cup_scroll(int direction)
{
    if(!s_ceNativeCup.active)return 0;
    if(direction<0 && s_ceNativeCup.scroll)--s_ceNativeCup.scroll;
    if(direction>0 && s_ceNativeCup.scroll+6u<s_ceNativeCup.n)++s_ceNativeCup.scroll;
    ce_native_cup_draw();DrawMenu();return 1;
}
static int ce_board_slot(const ExpandedClubKey *clubs,unsigned n,
                         ExpandedClubKey key)
{
    unsigned i;
    for(i=0;i<n;++i)
        if(ExpandedClubKey_Equal(clubs[i],key))return (int)i;
    return -1;
}
static int ce_board_same_edition(const ExpandedUniversalFixture *a,
                                 const ExpandedUniversalFixture *b)
{
    return ExpandedEditionKey_Equal(a->key.edition,b->key.edition);
}
static int ce_board_add(ExpandedClubKey *clubs,unsigned *n,
                        ExpandedClubKey key)
{
    int i=ce_board_slot(clubs,*n,key);
    if(i>=0)return i;
    if(*n>=64u)return -1; /* real OG table has exactly 64 rows */
    clubs[*n]=key;
    return (int)(*n)++;
}
/* Fase 2: ONE table calculator for every CE view, under the competition's
 * own rules (points, tie-breakers) from the CE engine. Rows come back in
 * CE rank order; the OG table renderer is fed that order unchanged (no
 * layout/row-count/UI change). Missing rules = fail closed. */
static int ce_board_standings(ExpandedUniversalRegistry *r,
    ExpandedEditionKey edition,uint32_t stage,
    ExpandedUniversalStanding *out,uint32_t cap,uint32_t *used)
{
    ExpCeTableRules rules;
    ExpCeTableRow rows[64];
    uint32_t i,n=0u;
    *used=0u;
    if(cap>64u)cap=64u;
    if(!ExpCe_TableRules(edition,stage,&rules) ||
       !ExpCeTable_Compute(r,edition,stage,&rules,
            ExpandedUniversalLive_ClubNameCompare,NULL,rows,cap,&n))
        return 0;
    for(i=0u;i<n;++i) {
        out[i].club=rows[i].club;out[i].played=rows[i].played;
        out[i].wins=rows[i].wins;out[i].draws=rows[i].draws;
        out[i].losses=rows[i].losses;out[i].goals_for=rows[i].goals_for;
        out[i].goals_against=rows[i].goals_against;out[i].points=rows[i].points;
    }
    *used=n;
    return 1;
}
/* Rebuild ONLY the disposable native OG table from the POST-COMMIT CE ledger.
 * Original OG match + CAR were already completed; there is no second result
 * writer and no standings stored into a local career competition slot.
 * Validate every identity and count before changing the displayed table. */
/* v302: precise reason of the last refresh refusal (diagnostics only). */
static const char *s_ceBoardWhy="?";
static int ce_board_refresh_completed(void)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    const ExpandedUniversalFixture *f;
    ExpandedFixtureLedgerEntry *played;
    ExpandedUniversalStanding values[64];
    ExpandedClubKey clubs[64];
    uint8_t matched[64]={0};
    uint32_t count=0u,total=0u;
    const unsigned n=(unsigned)_numSelectedTeams;
    unsigned i,j;
    if(!s_ceBoardActive || s_ceBoardViewOnly || !r || r->recovery_required) {
        s_ceBoardWhy="state(active/viewonly/registry/recovery)";return 0;
    }
    if(!r->fixtures || !r->ledger.entries || n<2u || n>64u ||
       s_ceBoardHomeRow<0 || s_ceBoardAwayRow<0 ||
       (unsigned)s_ceBoardHomeRow>=n || (unsigned)s_ceBoardAwayRow>=n) {
        s_ceBoardWhy="board-size-or-rows";return 0;
    }
    f=ExpandedUniversal_Find(r,s_ceBoardEventId);
    played=f?ExpandedUniversal_EntryFor(r,f):NULL;
    if(!played || played->state!=EXP_FIXTURE_PLAYED) {
        s_ceBoardWhy="fixture-not-played-in-ledger";return 0;
    }
    if(!ce_board_standings(r,f->key.edition,f->key.stage,values,64u,&count)) {
        s_ceBoardWhy="standings-rules-or-table";return 0;
    }
    if(count!=n) {
        s_ceBoardWhy="standings-count-differs-from-board-clubs";return 0;
    }
    /* v305: the board identities are the CE club keys stored when the
     * board was projected. Re-deriving them from the mutable OG team
     * buffers failed after the OG team/lineup screen (reason
     * board-team-has-no-ce-key) although the CE result was valid. */
    if(s_ceBoardClubCount!=n) {
        s_ceBoardWhy="board-club-count-changed";return 0;
    }
    for(i=0u;i<n;++i)clubs[i]=s_ceBoardClubs[i];
    if(!ExpandedClubKey_Equal(clubs[s_ceBoardHomeRow],f->home) ||
       !ExpandedClubKey_Equal(clubs[s_ceBoardAwayRow],f->away)) {
        s_ceBoardWhy="home-away-row-identity";return 0;
    }
    for(i=0u;i<n;++i) {
        const ExpandedUniversalStanding *v=&values[i];
        for(j=0u;j<n;++j)
            if(ExpandedClubKey_Equal(clubs[j],v->club))break;
        if(j==n) {s_ceBoardWhy="standing-club-not-on-board";return 0;}
        if(matched[j] || v->played>UINT16_MAX ||
           v->wins>UINT16_MAX || v->draws>UINT16_MAX ||
           v->losses>UINT16_MAX || v->goals_for>UINT16_MAX ||
           v->goals_against>UINT16_MAX || v->points>UINT16_MAX ||
           UINT32_MAX-total<v->played) {
            s_ceBoardWhy="standing-duplicate-or-out-of-range";return 0;
        }
        matched[j]=1u;
        total+=v->played;
    }
    if((total&1u) || total/2u>UINT16_MAX) {
        s_ceBoardWhy="played-total-odd-or-out-of-range";return 0;
    }
    for(i=0u;i<n;++i) {
        const ExpandedUniversalStanding *v=&values[i];
        for(j=0u;j<n;++j)
            if(ExpandedClubKey_Equal(clubs[j],v->club))break;
        DIYTeamStats *row=diy_standings_row(&_diyCompetitionStart,(int)j);
        row->gamesPlayed=(uint16_t)v->played;
        row->wins=(uint16_t)v->wins;
        row->draws=(uint16_t)v->draws;
        row->losses=(uint16_t)v->losses;
        row->goalsFor=(uint16_t)v->goals_for;
        row->goalsAgainst=(uint16_t)v->goals_against;
        row->points=(uint16_t)v->points;
    }
    _diyCompetitionStart.matchesPlayedCount=(uint16_t)(total/2u);
    /* rows in CE rank order (competition tie-break rules) */
    for(i=0u;i<n;++i) {
        for(j=0u;j<n;++j)
            if(ExpandedClubKey_Equal(clubs[j],values[i].club))break;
        _diyCompetitionStart.matchData.league.teamEntryOffsets[i]=
            (uint16_t)(j*sizeof(DIYTeamStats));
    }
    _diyLeftTeamPtr=&_selectedTeams[s_ceBoardHomeRow];
    _diyRightTeamPtr=&_selectedTeams[s_ceBoardAwayRow];
    _diyLeftTeamResult=played->score.home;
    _diyRightTeamResult=played->score.away;
    _diyFixtureViewMode=0xffffu; /* original OG result header, NOT a new UI */
    DIYSetTeamNamesAndResults();
    fprintf(stderr,"[universal-og-board] CE_RESULT_VISIBLE event=%llu "
        "score=%u:%u table-clubs=%u played=%u source=CE_LEDGER "
        "CAR=UNCHANGED refresh=1\n",
        (unsigned long long)f->event_id,(unsigned)played->score.home,
        (unsigned)played->score.away,n,(unsigned)(total/2u));
    return 1;
}
/* Make the first not-yet-played fixture of the round the OG current
 * fixture. 1 selected, 0 round complete, -1 identity error. */
static int ce_board_select_current(void)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    unsigned i;
    if(!r)return -1;
    for(i=0u;i<s_ceBoardRoundCount;++i) {
        const ExpandedUniversalFixture *x=
            ExpandedUniversal_Find(r,s_ceBoardRound[i]);
        ExpandedFixtureLedgerEntry *e=x?ExpandedUniversal_EntryFor(r,x):NULL;
        int home,away;
        if(!e)return -1;
        if(e->state==EXP_FIXTURE_PLAYED)continue;
        home=ce_board_slot(s_ceBoardClubs,s_ceBoardClubCount,x->home);
        away=ce_board_slot(s_ceBoardClubs,s_ceBoardClubCount,x->away);
        if(home<0 || away<0)return -1;
        s_ceBoardHomeRow=home;s_ceBoardAwayRow=away;
        s_ceBoardEventId=x->event_id;
        return 1;
    }
    return 0;
}
/* Called only by ORIGINAL OG menu match callbacks. The old DIY table is
 * restored BEFORE the CE CLAIMED write, so transient rows/rosters can
 * never contaminate the atomic CAR. Re-mount only until ShowMenu exits. */
static void ce_board_action(unsigned action)
{
    DIYCompetitionEx working;
    DIYTournamentState tournament;
    int result;
    if(!s_ceBoardActive || s_ceBoardViewOnly || !s_ceBoardSavedTeams ||
       !s_ceBoardWorkingTeams)return;
    memcpy(&working,&_diyCompetitionStart,sizeof working);
    memcpy(&tournament,&_diyFileBufferCopy,sizeof tournament);
    memcpy(s_ceBoardWorkingTeams,_selectedTeams,sizeof _selectedTeams);
    const int cpuFixture=s_ceBoardEventId!=s_ceBoardManagerEvent;
    if(cpuFixture && action!=0u)return; /* OG: CPU fixture is VIEW RESULT only */
    /* Board view state: the original one is mounted for the CE writer. */
    const uint16_t boardView=_diyFixtureViewMode,boardLine=_currentDiyLine;
    const uint16_t boardRows=_numDiyResults,boardLoaded=_careerLoadedFlag;
    const uint16_t boardAll=_diyAllMatchesPlayed;
    const uint16_t boardOnly=_diyTournamentViewOnly;
    const uint16_t boardType=_diyTournamentType;
    s_ceBoardActive=0;
    s_ceBoardInAction=1;s_ceBoardRestorePending=0;
    ce_board_restore_original();
    result=cpuFixture?
        ExpandedUniversalLive_ViewRoundCpuResult(s_ceBoardEventId):
        action==0u?ExpandedUniversalLive_ViewManagerResult():
                   ExpandedUniversalLive_PlayManager();
    /* Preserve any genuine OG/CE side effects, never restore a stale
     * pregame snapshot over a real match or over mutable career data. */
    memcpy(&s_ceBoardSavedCompetition,&_diyCompetitionStart,
           sizeof _diyCompetitionStart);
    memcpy(&s_ceBoardSavedTournament,&_diyFileBufferCopy,
           sizeof _diyFileBufferCopy);
    memcpy(s_ceBoardSavedTeams,_selectedTeams,sizeof _selectedTeams);
    s_ceBoardSavedCount=_numSelectedTeams;
    s_ceBoardSavedViewAvailable=_diyLeagueTournament_viewOptionsAvailable;
    s_ceBoardSavedHighlight=_highlightedLeagueTeamId;
    s_ceBoardSavedFireReset=_fireResetFlag;
    s_ceBoardSavedWriteOnly=_writeOnlyVar01;
    s_ceBoardSavedPhase=_viewRandomPhase;
    memcpy(&_diyCompetitionStart,&working,sizeof working);
    memcpy(&_diyFileBufferCopy,&tournament,sizeof tournament);
    memcpy(_selectedTeams,s_ceBoardWorkingTeams,sizeof _selectedTeams);
    _numSelectedTeams=(uint16_t)working.base.numTeams;
    _diyFixtureViewMode=boardView;_currentDiyLine=boardLine;
    _numDiyResults=boardRows;_careerLoadedFlag=boardLoaded;
    _diyAllMatchesPlayed=boardAll;_diyTournamentViewOnly=boardOnly;
    _diyTournamentType=boardType;
    s_ceBoardInAction=0;
    s_ceBoardActive=1;
    if(s_ceBoardRestorePending) {
        /* A nested OG menu (lineup) re-unpacked the board: rebuild its
         * layout now, from the CE board image. */
        s_ceBoardRestorePending=0;
        DIYLeagueTournamentOnRestore();
    }
    if(result==2 && !cpuFixture)s_ceBoardCommitted=1;
    fprintf(stderr,"[universal-og-board] ORIGINAL_ACTION "
        "action=%s role=%s result=%d manager-committed=%d CE_ONE_WRITER=1\n",
        action==0u?"VIEW_RESULT":"PLAY_50HZ",cpuFixture?"CPU":"MANAGER",
        result,s_ceBoardCommitted);
    /* The fire press that started this action (or the one that closed the
     * nested OG team/lineup screen) may still be held when the board is
     * live again. The original menu loop ignores a held fire only while
     * _fireResetFlag is set: without it the held press fires the entry now
     * under the cursor (NEXT MATCH skipped, or EXIT closing the board at
     * once, as seen in the 23/11/2026 diagnostic: OG_MENU_EXIT right after
     * CE_RESULT_VISIBLE). Same original mechanism used by the OG menus. */
    _fireResetFlag=1;
    if(result!=2) {
        /* Cancelled lineup / blocked: same fixture stays current. */
        DIYLeagueTournament_UpdateMenuEntryVisibilityAndFocus();
        DrawMenu();
        return;
    }
    if(!ce_board_refresh_completed()) {
        /* The CE result may already be durably saved. Never display stale
         * standings or retry its OG match after a failed projection. */
        fprintf(stderr,"[universal-og-board] CE_RESULT_PROJECTION_FAILED "
            "event=%llu reason=%s no-replay=1\n",
            (unsigned long long)s_ceBoardEventId,s_ceBoardWhy);
        SetExitMenuFlag();
        return;
    }
    /* Stay in the ORIGINAL OG result/table menu. The same read-only
     * projected standings and fixture score are visible immediately;
     * NEXT MATCH then moves to the following fixture of the round. */
    s_ceBoardDetailEvent=s_ceBoardEventId;
    {
        const int next=ce_board_select_current();
        if(next<0) {
            fprintf(stderr,"[universal-og-board] ROUND_IDENTITY_FAILED "
                "no-replay=1\n");
            SetExitMenuFlag();
            return;
        }
        s_ceBoardRoundDone=next==0;
    }
    DIYLeagueTournament_UpdateMenuEntryVisibilityAndFocus();
    /* User request (v279): after the manager's own VIEW RESULT the board
     * opens with the cursor on EXIT; NEXT MATCH stays available. */
    if(!cpuFixture)SetCurrentEntry(10u);
    DrawMenu();
}
/* One entry for EVERY managed 2627 club. The fixture/ledger is authoritative;
 * display rows are reconstructed from immutable CE match identities. */
/* One immutable CE league projection, shared by manager PLAY preview and
 * country WORLD viewer. No old OG competition/TSKC score writer is involved. */
static int ce_board_project_once(const ExpandedUniversalFixture *f,
                            ExpandedClubKey manager,int viewOnly,
                            const char *label)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    ExpandedClubKey clubs[64];
    ExpandedUniversalStanding standings[64];
    uint32_t usedStandings=0u,totalGames=0u;
    unsigned n=0u,i,j;
    int home=-1,away=-1,hasManager=0;
    int result=0;
    uint8_t fkind=0u;
    if(s_ceBoardActive || !r || r->recovery_required || !f ||
       _gameType!=4 || !ExpandedUniversalLive_Active() ||
       !ExpCe_FixturePhase(f,&fkind,NULL) || fkind!=EXP_CE_PHASE_TABLE)return 0;
    /* v342 (user 27/11/2026): a TABLE phase of a cup/tournament (groups) uses the
     * same OG league board, restricted to the fixture's own group (stage). */
    /* A league phase played in zones is the same case: the board is the zone's
     * (the whole field of the Copa Simon Bolivar is past its 64 rows). */
    const ExpCeDef *def=ExpCe_Definition(f->key.edition.competition.stable_competition);
    const unsigned stagePhase=EXP_CE_STAGE_PHASE(f->key.stage);
    const int zoned=def && stagePhase<def->nphases && def->phases[stagePhase].groups>1u &&
                    (f->key.stage&0xffu)!=EXP_CE_CROSS_GROUP;
    const int grouped=f->competition_type!=0u || zoned;
    /* Do not fabricate a native cup/tournament bracket. Those are gated
     * pending verified generic CE bracket phase and action projection. */
    for(i=0u;i<r->fixture_count;++i) {
        const ExpandedUniversalFixture *x=&r->fixtures[i];
        if(!ce_board_same_edition(x,f) || ((viewOnly || grouped) && x->key.stage!=f->key.stage))continue;
        if((!grouped && x->competition_type!=0u) ||
           ce_board_add(clubs,&n,x->home)<0 ||
           ce_board_add(clubs,&n,x->away)<0)return 0;
    }
    if(n<2u || n>64u ||
       (home=ce_board_slot(clubs,n,f->home))<0 ||
       (away=ce_board_slot(clubs,n,f->away))<0 ||
       (!viewOnly && ce_board_slot(clubs,n,manager)<0))return 0;
    if(!viewOnly) {
        /* OG opens the board on the MANAGER fixture: the fixtures of the
         * round ordered before it are already played and only visible in
         * the table. Complete them now (same OG quick scorer, same RAM
         * CPU batch, once) BEFORE the table is projected. The ones after
         * it are presented by NEXT MATCH / VIEW RESULT one by one. */
        uint64_t stop=0u;
        for(i=0u;i<r->fixture_count;++i) {
            const ExpandedUniversalFixture *x=&r->fixtures[i];
            ExpandedFixtureLedgerEntry *e;
            if(!ce_board_same_edition(x,f) || x->day_index!=f->day_index ||
               (grouped && x->key.stage!=f->key.stage) ||
               x->event_id>=f->event_id ||
               ExpandedClubKey_Equal(x->home,manager) ||
               ExpandedClubKey_Equal(x->away,manager))continue;
            e=ExpandedUniversal_EntryFor(r,x);
            if(!e)return 0;
            if(e->state==EXP_FIXTURE_SCHEDULED && x->event_id>stop)
                stop=x->event_id;
        }
        if(stop && ExpandedUniversalLive_ViewRoundCpuResult(stop)!=2) {
            fprintf(stderr,"[universal-og-board] PRE_MANAGER_ROUND_BLOCKED "
                "stop=%llu\n",(unsigned long long)stop);
            return 0;
        }
        if(stop)
            fprintf(stderr,"[universal-og-board] PRE_MANAGER_ROUND_DONE "
                "through=%llu og-quick=1 once=1\n",(unsigned long long)stop);
    }
    if(!(s_ceBoardSavedTeams=(TeamFileEx *)malloc(sizeof _selectedTeams)))
        return 0;
    if(!(s_ceBoardWorkingTeams=(TeamFileEx *)malloc(sizeof _selectedTeams))) {
        free(s_ceBoardSavedTeams);s_ceBoardSavedTeams=NULL;return 0;
    }
    memcpy(&s_ceBoardSavedCompetition,&_diyCompetitionStart,
           sizeof _diyCompetitionStart);
    memcpy(&s_ceBoardSavedTournament,&_diyFileBufferCopy,
           sizeof _diyFileBufferCopy);
    memcpy(s_ceBoardSavedTeams,_selectedTeams,sizeof _selectedTeams);
    s_ceBoardSavedCount=_numSelectedTeams;
    s_ceBoardSavedType=_diyTournamentType;
    s_ceBoardSavedView=_diyFixtureViewMode;
    s_ceBoardSavedOnly=_diyTournamentViewOnly;
    s_ceBoardSavedAll=_diyAllMatchesPlayed;
    s_ceBoardSavedFocus=_diyInitFocusOverride;
    s_ceBoardSavedLine=_currentDiyLine;
    s_ceBoardSavedRows=_numDiyResults;
    s_ceBoardSavedLoaded=_careerLoadedFlag;
    s_ceBoardSavedViewAvailable=_diyLeagueTournament_viewOptionsAvailable;
    s_ceBoardSavedHighlight=_highlightedLeagueTeamId;
    s_ceBoardSavedFireReset=_fireResetFlag;
    s_ceBoardSavedWriteOnly=_writeOnlyVar01;
    s_ceBoardSavedPhase=_viewRandomPhase;
    memset(&_diyCompetitionStart,0,sizeof _diyCompetitionStart);
    DIY_InitCompetitionDefaults();
    _diyCompetitionStart.base.numTeams=(int16_t)n;
    snprintf((char *)_diyCompetitionStart.base.competitionName,
         sizeof _diyCompetitionStart.base.competitionName,
         "%.30s",label && *label?label:"LEAGUE");
    _diyCompetitionStart.base.totalMatchesInRound=(int16_t)n;
    _diyCompetitionStart.base.matchPairsPerRound=1;
    _diyCompetitionStart.base.hasGroups=0;
    _diyCompetitionStart.base.field_2E=0xffu; /* OG league, not national cup */
    _diyCompetitionStart.base.namePtr=
        (uint8_t *)_diyCompetitionStart.base.competitionName;
    _diyCompetitionStart.base.slotStateA=3;
    _diyCompetitionStart.base.slotStateC=8;
    _diyCompetitionStart.minSubstitutes=1;
    _diyCompetitionStart.pointsForAWin=3;
    _diyCompetitionStart.leagueSectionState.sectionMatchesProgress=0;
    _diyCompetitionStart.base.subRoundCounter=0;
    _diyCompetitionStart.base.playEachTeam=1;
    _diyCompetitionStart.matchesPlayedCount=0;
    _numSelectedTeams=(uint16_t)n;
    for(i=0u;i<n;++i) {
        TeamFileEx *src=ExpandedUniversalCatalog_Roster(clubs[i]);
        DIYTeamStats *row=diy_standings_row(&_diyCompetitionStart,(int)i);
        if(!src)goto restore;
        memcpy(&_selectedTeams[i],src,sizeof(TeamFileEx));
        if(!viewOnly && ExpandedClubKey_Equal(clubs[i],manager)) {
            row->teamSelOffset=-1;
            hasManager=1;
        } else {
            _selectedTeams[i].team.teamControls=TEAM_COMPUTER;
            row->teamSelOffset=(int32_t)i;
        }
        _diyCompetitionStart.matchData.league.teamEntryOffsets[i]=
            (uint16_t)(i*sizeof(DIYTeamStats));
        /* OG league team-id list (BE {country,ordinal}), read by the
         * original STATS -> VIEW SQUADS. Written through a pointer: a
         * league of more than 14 runs past the declared array exactly
         * as the original overlay does. Empty ids => VerifyTeamLoaded(0)
         * PANIC. */
        BE_WRITE_U16((uint8_t *)_diyCompetitionStart.matchData.league.
                         leagueTeamIds+(size_t)i*2u,
                     PACK_BE_U16(_selectedTeams[i].team.countryNumber,
                                 _selectedTeams[i].team.teamOrdinal));
    }
    if(!viewOnly && !hasManager)goto restore;
    /* One table calculator for all CE views; never duplicate the points
     * formula or read mutable OG legacy league rankings. */
    if(!ce_board_standings(r,f->key.edition,f->key.stage,
            standings,64u,&usedStandings) || usedStandings!=n)
        goto restore;
    for(i=0u;i<usedStandings;++i) {
        const ExpandedUniversalStanding *st=&standings[i];
        const int index=ce_board_slot(clubs,n,st->club);
        if(index<0 || st->played>UINT16_MAX || st->wins>UINT16_MAX ||
           st->draws>UINT16_MAX || st->losses>UINT16_MAX ||
           st->goals_for>UINT16_MAX || st->goals_against>UINT16_MAX ||
           st->points>UINT16_MAX || UINT32_MAX-totalGames<st->played)
            goto restore;
        DIYTeamStats *row=diy_standings_row(
            &_diyCompetitionStart,index);
        row->gamesPlayed=(uint16_t)st->played;
        row->wins=(uint16_t)st->wins;
        row->draws=(uint16_t)st->draws;
        row->losses=(uint16_t)st->losses;
        row->goalsFor=(uint16_t)st->goals_for;
        row->goalsAgainst=(uint16_t)st->goals_against;
        row->points=(uint16_t)st->points;
        totalGames+=st->played;
    }
    /* 22/12/2026: a group with empty places (Copa America: each real club beats the missing opponent 3-0) has games
     * with no second row in this table, so the total of played games is odd; the board still shows the right rows */
    if(((totalGames&1u) && !(def && stagePhase<def->nphases && def->phases[stagePhase].empty_slots)) ||
       totalGames/2u>UINT16_MAX)goto restore;
    _diyCompetitionStart.matchesPlayedCount=(uint16_t)(totalGames/2u);
    /* Original table renderer consumes offset rows in rank order: the CE
     * rank order (competition rules), into a COPY, never the CE ledger. */
    for(i=0u;i<n;++i) {
        const int index=ce_board_slot(clubs,n,standings[i].club);
        if(index<0)goto restore;
        _diyCompetitionStart.matchData.league.teamEntryOffsets[i]=
            (uint16_t)((unsigned)index*sizeof(DIYTeamStats));
    }
    s_ceBoardHomeRow=home;s_ceBoardAwayRow=away;
    s_ceBoardEventId=f->event_id;
    s_ceBoardManagerEvent=viewOnly?0u:f->event_id;
    s_ceBoardRoundCount=0u;s_ceBoardRoundDone=0;
    memcpy(s_ceBoardClubs,clubs,sizeof clubs);
    s_ceBoardClubCount=n;
    if(!viewOnly) {
        /* OG round: every fixture of this edition on the manager's day,
         * in the one CE order (event id within the same day). */
        for(i=0u;i<r->fixture_count;++i) {
            const ExpandedUniversalFixture *x=&r->fixtures[i];
            if(!ce_board_same_edition(x,f) || x->day_index!=f->day_index ||
               (grouped && x->key.stage!=f->key.stage))
                continue;
            if(s_ceBoardRoundCount>=32u)goto restore;
            s_ceBoardRound[s_ceBoardRoundCount++]=x->event_id;
        }
        for(i=1u;i<s_ceBoardRoundCount;++i) {
            const uint64_t id=s_ceBoardRound[i];
            j=i;
            while(j>0u && s_ceBoardRound[j-1u]>id) {
                s_ceBoardRound[j]=s_ceBoardRound[j-1u];--j;
            }
            s_ceBoardRound[j]=id;
        }
        if(ce_board_select_current()!=1)goto restore;
    }
    s_ceBoardCommitted=0;s_ceBoardViewOnly=viewOnly;s_ceBoardActive=1;
    s_ceBoardDetailEvent=0u;
    if(viewOnly)ce_board_extra_load(f->key.edition,label);
    _careerLoadedFlag=0;
    _diyFixtureViewMode=1;
    _diyAllMatchesPlayed=0;
    fprintf(stderr,"[universal-og-board] OG_MENU_OPEN event=%llu "
        "clubs=%u home=%u away=%u source=CE_LEDGER "
        "mode=%s fixture-date=%d round=%u temporary=1 CAR=UNCHANGED\n",
        (unsigned long long)s_ceBoardEventId,n,(unsigned)s_ceBoardHomeRow,
        (unsigned)s_ceBoardAwayRow,viewOnly?"READ_ONLY_WORLD":"MANAGER_MATCH",
        (int)r->scheduler.clock.day_index,s_ceBoardRoundCount);
    ShowDiyLeaguesTournamentMenu(1,viewOnly?1u:0u,0);
    result=viewOnly?1:(s_ceBoardCommitted?2:1);
restore:
    memset(&s_ceExtra,0,sizeof s_ceExtra);
    s_ceBoardActive=0;s_ceBoardViewOnly=0;s_ceBoardRoundDone=0;s_ceBoardDetailEvent=0u;
    Platform_DebugStrengthPublish(0u,0,0,-1,0,0,-1);
    s_ceBoardRoundCount=0u;
    ce_board_restore_original();
    free(s_ceBoardWorkingTeams);s_ceBoardWorkingTeams=NULL;
    free(s_ceBoardSavedTeams);s_ceBoardSavedTeams=NULL;
    fprintf(stderr,"[universal-og-board] OG_MENU_EXIT result=%d "
        "temp-restored=1 no-legacy-writer=1\n",result);
    return result;
}

/* A league in zones: ZONE closes the table and reopens it on the next one. */
static int ce_board_project(const ExpandedUniversalFixture *f,
                            ExpandedClubKey manager,int viewOnly,const char *label)
{
    ExpandedEditionKey key;
    const ExpCeDef *d;
    char base[40],title[48];
    if(!f)return 0;
    key=f->key.edition;
    d=ExpCe_Definition(key.competition.stable_competition);
    if(!viewOnly || f->competition_type!=0u || !d || !d->nphases ||
       d->phases[0].kind!=EXP_CE_PHASE_TABLE || d->phases[0].groups<2u)
        return ce_board_project_once(f,manager,viewOnly,label);
    snprintf(base,sizeof base,"%.39s",label && *label?label:d->name);
    for(;;) {
        const unsigned phase=EXP_CE_STAGE_PHASE(f->key.stage);
        const unsigned group=(unsigned)(f->key.stage&0xffu);
        char round[32]="";
        uint32_t next;
        int result;
        if(phase)ExpCeViewer_PhaseName(d->id,phase,0u,round,sizeof round);
        if(group>=1u && group<=26u)
            snprintf(title,sizeof title,"%.22s ZONE %c",phase?round:base,(char)('A'+group-1u));
        else snprintf(title,sizeof title,"%.30s",phase?round:base);
        s_ceZoneStage=f->key.stage;s_ceZoneNext=0u;
        snprintf(s_ceZoneBase,sizeof s_ceZoneBase,"%s",base);
        result=ce_board_project_once(f,manager,viewOnly,title);
        next=s_ceZoneNext;
        s_ceZoneStage=0u;s_ceZoneNext=0u;s_ceZoneBase[0]=0;
        if(!result || !next)return result;
        {
            const ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
            const ExpandedUniversalFixture *g=NULL;
            for(uint32_t i=0u;r && i<r->fixture_count;++i)
                if(ExpandedEditionKey_Equal(r->fixtures[i].key.edition,key) &&
                   r->fixtures[i].key.stage==next){g=&r->fixtures[i];break;}
            if(!g)return result;
            f=g;
        }
    }
}


/* Provisional MATCH DETAIL strip under the RESULT/NEXT MATCH row of the
 * native OG league/cup board. Reads only the RAM ring written by the new
 * QUICK CE 2627 (same venue for manager and CPU fixtures). */
uint64_t ExpandedUniversal_BoardDetailEvent(void)
{
    return s_ceBoardActive?s_ceBoardDetailEvent:0u;
}
static uint32_t s_ceBoardStatsScroll;
static uint64_t s_ceBoardStatsLastId;
static int ce_board_stats_order(const ExpandedQuickMatchRecord *rec,uint8_t side,
                                unsigned *order,unsigned cap)
{
    unsigned n=0u,i;
    for(i=0u;i<rec->nevents && i<EXP_QM_MAX_EVENTS && n<cap;++i)
        if(rec->ev[i].side==side)order[n++]=i;
    for(i=1u;i<n;++i) {
        unsigned v=order[i],j=i;
        while(j>0u && rec->ev[order[j-1u]].minute>rec->ev[v].minute) {
            order[j]=order[j-1u];--j;
        }
        order[j]=v;
    }
    return n;
}
static void ce_board_stats_column(int x,int y,uint8_t side,
                                  const ExpandedQuickMatchRecord *rec,
                                  unsigned offset,unsigned visible)
{
    unsigned order[EXP_QM_MAX_EVENTS],n,i;
    extern void *_charTables[];
    uint8_t *ct=(uint8_t *)_charTables[0];
    n=ce_board_stats_order(rec,side,order,EXP_QM_MAX_EVENTS);
    for(i=offset;i<n && i<offset+visible;++i) {
        const ExpQuickEvent *e=&rec->ev[order[i]];
        char line[64];
        switch(e->type) {
        case EXP_QM_EV_GOAL:
            if(e->level)snprintf(line,sizeof line,"%u' %.13s (OG)",
                (unsigned)e->minute,e->name);
            else snprintf(line,sizeof line,"%u' %.13s G",
                (unsigned)e->minute,e->name);
            break;
        case EXP_QM_EV_YELLOW:
            snprintf(line,sizeof line,"%u' %.13s (Y)",
                (unsigned)e->minute,e->name);break;
        case EXP_QM_EV_RED:
            snprintf(line,sizeof line,"%u' %.13s (R)",
                (unsigned)e->minute,e->name);break;
        case EXP_QM_EV_RED2:
            snprintf(line,sizeof line,"%u' %.13s (R2)",
                (unsigned)e->minute,e->name);break;
        case EXP_QM_EV_INJURY:
            snprintf(line,sizeof line,"%u' %.13s (INJ)",
                (unsigned)e->minute,e->name);break;
        default:
            snprintf(line,sizeof line,"%u' %.8s>%.8s",
                (unsigned)e->minute,e->name,e->sub_name);break;
        }
        DrawMenuText((uint16_t)x,(uint16_t)(y+(int)(i-offset)*8),
                     (uint16_t)(e->type==EXP_QM_EV_GOAL?7u:2u),
                     (uint8_t *)line,ct);
    }
}
static int ce_board_stats_context(uint64_t *id_out,const ExpandedQuickMatchRecord **rec_out,
                                  int *bottom_out,int *visible_out)
{
    extern uint8_t _diyLeagueTournamentMenu[],_diyCupMenu[];
    extern uintptr_t _currentMenuPtr;
    extern uint8_t _aNextMatch[];
    Menu *menu=(Menu *)_currentMenu;
    int bottom=0;
    unsigned i;
    uint64_t id=0u;
    if(!menu || menu->numEntries<2u)return 0;
    if(_menuEntries[1].isInvisible || _menuEntries[1].isDisabled ||
       _menuEntries[1].fg!=(uintptr_t)_aNextMatch)return 0;
    if(_currentMenuPtr==(uintptr_t)_diyLeagueTournamentMenu)
        id=ExpandedUniversal_BoardDetailEvent();
    else if(_currentMenuPtr==(uintptr_t)_diyCupMenu)
        id=ce_cup_board_detail_event();
    if(!id)return 0;
    {
        const ExpandedQuickMatchRecord *rec=ExpandedQuickCE_Find(id);
        if(!rec || !rec->valid)return 0;
        if(id!=s_ceBoardStatsLastId){s_ceBoardStatsLastId=id;s_ceBoardStatsScroll=0u;}
        for(i=0u;i<menu->numEntries && i<64u;++i) {
            MenuEntry *e=&_menuEntries[i];
            if(e->isInvisible||e->isDisabled)continue;
            if(e->content==NO_FOREGROUND||e->content==NO_BACKGROUND)continue;
            if(e->y+(int)e->dwHeight>bottom)bottom=e->y+(int)e->dwHeight;
        }
        if(bottom<200)bottom=228;
        { int vis=(272-(bottom+2))/8; if(vis<1)vis=1;
          if(id_out)*id_out=id;if(rec_out)*rec_out=rec;
          if(bottom_out)*bottom_out=bottom;if(visible_out)*visible_out=vis; }
        return 1;
    }
}
int ExpandedUniversal_BoardStatsScroll(int delta)
{
    uint64_t id=0u;
    const ExpandedQuickMatchRecord *rec=NULL;
    int bottom=0,vis=0;
    unsigned oh[EXP_QM_MAX_EVENTS],oa[EXP_QM_MAX_EVENTS];
    unsigned nh,na,total,maxoff;
    if(!delta || !ce_board_stats_context(&id,&rec,&bottom,&vis))return 0;
    (void)bottom;
    nh=ce_board_stats_order(rec,0u,oh,EXP_QM_MAX_EVENTS);
    na=ce_board_stats_order(rec,1u,oa,EXP_QM_MAX_EVENTS);
    total=nh>na?nh:na;
    if(total<=(unsigned)vis)return 0;
    maxoff=total-(unsigned)vis;
    if(delta<0) {
        unsigned d=(unsigned)(-delta);
        s_ceBoardStatsScroll=s_ceBoardStatsScroll>d?s_ceBoardStatsScroll-d:0u;
    } else {
        s_ceBoardStatsScroll+=(unsigned)delta;
        if(s_ceBoardStatsScroll>maxoff)s_ceBoardStatsScroll=maxoff;
    }
    return 1;
}
void ExpandedUniversal_DrawBoardMatchStats(void)
{
    uint64_t id=0u;
    const ExpandedQuickMatchRecord *rec=NULL;
    int bottom=0,vis=0;
    unsigned oh[EXP_QM_MAX_EVENTS],oa[EXP_QM_MAX_EVENTS];
    unsigned nh,na,total,maxoff;
    if(!ce_board_stats_context(&id,&rec,&bottom,&vis))return;
    (void)id;
    nh=ce_board_stats_order(rec,0u,oh,EXP_QM_MAX_EVENTS);
    na=ce_board_stats_order(rec,1u,oa,EXP_QM_MAX_EVENTS);
    total=nh>na?nh:na;
    maxoff=total>(unsigned)vis?total-(unsigned)vis:0u;
    if(s_ceBoardStatsScroll>maxoff)s_ceBoardStatsScroll=maxoff;
    ce_board_stats_column(4,bottom+2,0u,rec,s_ceBoardStatsScroll,(unsigned)vis);
    ce_board_stats_column(172,bottom+2,1u,rec,s_ceBoardStatsScroll,(unsigned)vis);
}

/* Native group/phase selector: exact materialised CE stage keys.
 * Reuses the existing OG list picker and the existing league/cup boards.
 * No generated bracket, no extra clock, no simulation from a viewer. */
int ExpCeViewer_OpenNativePhases(ExpandedEditionKey key)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    const ExpCeDef *d=ExpCe_Definition(key.competition.stable_competition);
    const ExpCeEdition *ed=ExpCe_Edition(key);
    uint32_t stages[64],n=0u,i,j;
    char names[64][18],title[48],label[48],defName[40];
    extern uintptr_t _chooseTeamMenuName;
    extern uint16_t _numTeamsCountryBuffer,_teamSelected;
    extern uint16_t _selTeamsColumn1,_selTeamsColumn2,_selTeamsColumn3;
    extern uint16_t _selTeamsListTopY,_selTeamsListBottomY;
    extern void *_dwArrayCountries[];
    extern uint8_t _indexCountries[],_selectTeamsForTacticsMenu[];
    if(!ExpCeViewer_Active() || !r || r->recovery_required ||
       !d || !ed || ed->state>=EXP_CE_ED_ARCHIVED || s_ceBoardActive ||
       s_ceNativeCup.active || !r->fixtures || !r->ledger.entries ||
       r->fixture_count!=r->ledger.count)return 0;
    for(i=0u;i<r->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        uint8_t kind=0u;
        if(!ExpandedEditionKey_Equal(f->key.edition,key))continue;
        if(!ExpandedFixtureKey_Equal(f->key,r->ledger.entries[i].key) ||
           !ExpCe_FixturePhase(f,&kind,NULL) ||
           (kind!=EXP_CE_PHASE_TABLE && kind!=EXP_CE_PHASE_KNOCKOUT))return 0;
        /* Cross-group matches (derbies, interzone) have no table of their own:
         * their points already count in the group tables. */
        if(kind==EXP_CE_PHASE_TABLE && (f->key.stage&0xffu)==EXP_CE_CROSS_GROUP)continue;
        for(j=0u;j<n;++j)if(stages[j]==f->key.stage)break;
        if(j<n)continue;
        if(n>=64u)return 0; /* OG picker has finite capacity: never silently truncate. */
        stages[n++]=f->key.stage;
    }
    if(!n)return 0;
    /* The competition's own cup is the last button of this screen. */
    extern uint32_t ExpCeViewer_ChildCup(uint32_t,char *,size_t);
    char cupName[18];
    const uint32_t cup=n<64u?ExpCeViewer_ChildCup(d->id,cupName,sizeof cupName):0u;
    extern uint32_t ExpCeViewer_ReserveCount(uint32_t,const ExpandedEditionKey *);
    extern void ExpCeViewer_OpenReserves(uint32_t,const ExpandedEditionKey *);
    static char poolName[]="POOL";
    const uint32_t extra=n+(cup?1u:0u);
    const int pool=extra<64u && ExpCeViewer_ReserveCount(d->id,&key)>0u;
    const uint32_t shown=extra+(pool?1u:0u);
    for(i=1u;i<n;++i) {
        const uint32_t x=stages[i];j=i;
        while(j && stages[j-1u]>x){stages[j]=stages[j-1u];--j;}stages[j]=x;
    }
    ExpCeViewer_DefName(d->id,defName,sizeof defName);
    snprintf(title,sizeof title,"%.35s %u",defName,(unsigned)ed->year);
    for(i=0u;i<n;++i) {
        const unsigned phase=EXP_CE_STAGE_PHASE(stages[i]),group=stages[i]&0xffu;
        const ExpCePhaseDef *p=ce_x_phase(d,phase);
        if(!p)return 0;
        if(p->kind==EXP_CE_PHASE_TABLE && p->groups>1u)
            snprintf(names[i],sizeof names[i],"P%u GROUP %u",phase+1u,group);
        else if(p->kind==EXP_CE_PHASE_TABLE)
            snprintf(names[i],sizeof names[i],"PHASE %u TABLE",phase+1u);
        else {
            char round[32];unsigned ties=0u;
            for(j=0u;j<r->fixture_count;++j) {
                const ExpandedUniversalFixture *f=&r->fixtures[j];
                if(ExpandedEditionKey_Equal(f->key.edition,key) &&
                   f->key.stage==stages[i] && !f->key.leg && !f->key.replay)++ties;
            }
            ExpCeViewer_PhaseName(d->id,phase,ties,round,sizeof round);
            snprintf(names[i],sizeof names[i],"P%u %.10s",phase+1u,round);
        }
    }
    for(;;) {
        uint16_t selected=0u;
        if(shown>1u) {
            void *savedNames[64];uint8_t savedIndex[64];
            const uintptr_t oldTitle=_chooseTeamMenuName;
            const uint16_t oldCount=_numTeamsCountryBuffer,oldSelected=_teamSelected;
            const uint16_t old1=_selTeamsColumn1,old2=_selTeamsColumn2,old3=_selTeamsColumn3;
            const uint16_t oldTop=_selTeamsListTopY,oldBottom=_selTeamsListBottomY;
            memcpy(savedNames,_dwArrayCountries,shown*sizeof *savedNames);
            memcpy(savedIndex,_indexCountries,shown*sizeof *savedIndex);
            for(i=0u;i<shown;++i){_dwArrayCountries[i]=i<n?names[i]:(i<extra?cupName:poolName);_indexCountries[i]=(uint8_t)i;}
            _chooseTeamMenuName=(uintptr_t)title;_numTeamsCountryBuffer=(uint16_t)shown;
            _teamSelected=0xffffu;
            ShowMenu(_selectTeamsForTacticsMenu);
            selected=_teamSelected;
            memcpy(_dwArrayCountries,savedNames,shown*sizeof *savedNames);
            memcpy(_indexCountries,savedIndex,shown*sizeof *savedIndex);
            _chooseTeamMenuName=oldTitle;_numTeamsCountryBuffer=oldCount;_teamSelected=oldSelected;
            _selTeamsColumn1=old1;_selTeamsColumn2=old2;_selTeamsColumn3=old3;
            _selTeamsListTopY=oldTop;_selTeamsListBottomY=oldBottom;
            if(selected>=shown)return 1;
            if(selected>=extra){ExpCeViewer_OpenReserves(d->id,&key);continue;}
            if(selected>=n) {
                extern int ExpCeViewer_OpenDefinition(uint32_t);
                (void)ExpCeViewer_OpenDefinition(cup);
                continue;
            }
        }
        const uint32_t stage=stages[selected];
        const unsigned phase=EXP_CE_STAGE_PHASE(stage);
        const ExpCePhaseDef *p=ce_x_phase(d,phase);
        const ExpandedUniversalFixture *f=NULL;
        for(i=0u;i<r->fixture_count;++i)
            if(ExpandedEditionKey_Equal(r->fixtures[i].key.edition,key) &&
               r->fixtures[i].key.stage==stage){f=&r->fixtures[i];break;}
        snprintf(label,sizeof label,"%.20s %.17s",defName,names[selected]);
        if(!p || !f)ce_x_error("FIXTURE DATA UNAVAILABLE");
        else if(p->kind==EXP_CE_PHASE_TABLE) {
            if(!ce_board_project(f,(ExpandedClubKey){0},1,label))
                ce_x_error("TABLE DATA UNAVAILABLE");
        } else if(phase<16u)ce_native_cup_open(key,(uint16_t)(1u<<phase),label,NULL);
        else ce_x_error("PHASE DATA UNAVAILABLE");
        if(shown==1u)return 1;
    }
}

/* The same read-only native table projection used by WORLD leagues and
 * the manager's fixture screen. In VIEW COMPETITIONS select the manager's
 * exact materialised TABLE stage, never a group guessed from the country.
 * Prefer the nearest scheduled match, otherwise the latest played one.
 * WORLD's all-group/multi-phase reader remains available separately. */
int ExpCeViewer_OpenNativeManagerTable(ExpandedEditionKey key)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    ExpandedClubKey manager={0};
    const ExpCeEdition *ed=ExpCe_Edition(key);
    const ExpCeDef *def=ExpCe_Definition(key.competition.stable_competition);
    const ExpandedUniversalFixture *future=NULL,*past=NULL,*best;
    int32_t today=0;
    if(!ExpCeViewer_Active() || !r || r->recovery_required ||
       !ed || !def || ed->state>=EXP_CE_ED_ARCHIVED ||
       !ExpandedUniversalLive_ManagerBound() ||
       !ExpandedUniversal_NativeTeamKey(&_careerTeam,&manager) ||
       !ExpandedUniversalLive_TodayIndex(&today) ||
       !r->fixtures || r->fixture_count!=r->ledger.count)return 0;
    for(uint32_t i=0;i<r->fixture_count;++i){
        const ExpandedUniversalFixture *x=&r->fixtures[i];
        const ExpandedFixtureLedgerEntry *e;
        if(!ExpandedEditionKey_Equal(x->key.edition,key) ||
           (!ExpandedClubKey_Equal(x->home,manager) &&
            !ExpandedClubKey_Equal(x->away,manager)))continue;
        e=ExpandedUniversal_EntryFor(r,x);
        if(!e)continue;
        if(e->state==EXP_FIXTURE_SCHEDULED && x->day_index>=today){
            if(!future || x->day_index<future->day_index ||
               (x->day_index==future->day_index && x->event_id<future->event_id))future=x;
        }else if(e->state==EXP_FIXTURE_PLAYED && x->day_index<=today){
            if(!past || x->day_index>past->day_index ||
               (x->day_index==past->day_index && x->event_id>past->event_id))past=x;
        }
    }
    best=future?future:past;
    uint8_t kind=0;
    if(!best || !ExpCe_FixturePhase(best,&kind,NULL) || kind!=EXP_CE_PHASE_TABLE)return 0;
    char name[48],label[48];
    ExpCeViewer_DefName(def->id,name,sizeof name);
    const unsigned group=(unsigned)(best->key.stage&0xffu);
    if(best->competition_type!=0u && group>=1u && group<=26u)
        snprintf(label,sizeof label,"%.20s GROUP %c",name,(char)('A'+group-1u));
    else snprintf(label,sizeof label,"%.30s",name);
    fprintf(stderr,"[ce-viewer] MANAGER_NATIVE_TABLE def=%u stage=%u event=%llu readonly=1\n",
        (unsigned)def->id,(unsigned)best->key.stage,(unsigned long long)best->event_id);
    return ce_board_project(best,(ExpandedClubKey){0},1,label);
}

int ExpandedUniversal_OGBoardPresent(void)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    ExpandedLiveCalendarState clock={0};
    ExpandedWorldDate due={0};
    ExpandedClubKey manager={0};
    const ExpandedUniversalFixture *f=NULL;
    int32_t today=0;
    if(!r || r->recovery_required ||
       _gameType!=4 || !ExpandedUniversalLive_Active() ||
       ExpandedUniversalLive_ManagerNext(&due)!=2 ||
       !ExpandedUniversalLive_Today(&clock.today) ||
       !ExpandedWorld_DateToIndex(clock.today,&today) ||
       !ExpandedUniversal_NativeTeamKey(&_careerTeam,&manager) ||
       !r->scheduler.count ||
       ExpandedUniversal_NextForClub(r,manager,
           r->scheduler.events[r->scheduler.count-1u].day_index,&f)!=
           EXP_UNIVERSAL_DUE ||
       !f || f->day_index!=today)
        return 0;
    {
        /* The next world event must belong to this OG round (earlier
         * fixtures of other competitions are completed by FORWARD).
         * v342: a cup/tournament GROUP (TABLE phase) is a round too. */
        const ExpandedUniversalFixture *g=NULL;
        uint8_t kind=0u;
        if(!ExpCe_FixturePhase(f,&kind,NULL) || kind!=EXP_CE_PHASE_TABLE)return 0;
        if(ExpandedUniversal_Peek(r,today,&g)!=EXP_UNIVERSAL_DUE || !g ||
           g->day_index!=today || g->competition_type!=f->competition_type ||
           !ce_board_same_edition(g,f))
            return 0;
    }
    if(f->competition_type!=0u) {
        static char label[48];
        const ExpCeDef *d=ExpCe_Definition(f->key.edition.competition.stable_competition);
        const unsigned group=(unsigned)(f->key.stage&0xffu);
        extern void ExpCeViewer_DefName(uint32_t,char *,size_t);
        char nm[48];
        ExpCeViewer_DefName(d?d->id:0u,nm,sizeof nm);
        if(group>0u && group<=26u)
            snprintf(label,sizeof label,"%.36s GROUP %c",nm,(char)('A'+group-1u));
        else snprintf(label,sizeof label,"%.40s",nm);
        return ce_board_project(f,manager,0,label);
    }
    {   extern void ExpCeViewer_DefName(uint32_t,char *,size_t);
        static char lname[48];
        ExpCeViewer_DefName(f->key.edition.competition.stable_competition,lname,sizeof lname);
        return ce_board_project(f,manager,0,lname);
    }
}
/* Generic WORLD country/division reader; no manager employment needed.
 * Select an already-registered edition, never invent fixtures or dates.
 * Original OG pixels/controls are preserved by the view-only modal. */
int ExpandedUniversal_OGBoardViewLeague(uint8_t country,
                                        const uint8_t *record,
                                        uint16_t division)
{
    ExpandedUniversalRegistry *r=ExpandedUniversal_CarRegistry();
    const ExpandedUniversalFixture *best=NULL;
    const Competition *comp=(const Competition *)record;
    if(!r || r->recovery_required || !ExpandedUniversalLive_Active() ||
       _gameType!=4 || !comp || comp->type!=0 || division>255u ||
       !r->fixtures || r->fixture_count!=r->ledger.count)return 0;
    /* A new country's division (team-file manifest) is a CE definition: same board, so the same calendar,
     * statistics and rules; its latest phase (a split second phase) wins. */
    const uint32_t listed=WorldManifest_DivisionCompetition(country,division);
    for(uint32_t i=0u;i<r->fixture_count;++i) {
        const ExpandedUniversalFixture *f=&r->fixtures[i];
        if(f->competition_type!=0u || f->country!=country ||
           f->key.edition.competition.world!=r->world ||
           (listed?f->key.edition.competition.stable_competition!=listed:
             (EXP_CE_STAGE_PHASE(f->key.stage)!=0u || f->slot!=division ||
              f->key.edition.competition.stable_competition!=
                ExpCe_LeagueCompetitionId(country,comp->compId,(uint8_t)division))))
            continue;
        /* View known participants before kickoff, without selecting an
         * unrelated phase or an archived/pruned ledger. */
        const ExpCeEdition *ed=ExpCe_Edition(f->key.edition);
        if(!ed || !ed->nentrants || ed->state>=EXP_CE_ED_ARCHIVED)continue;
        if(!best || f->key.edition.start_day>best->key.edition.start_day ||
           (f->key.edition.start_day==best->key.edition.start_day &&
            (f->key.edition.sequence>best->key.edition.sequence ||
             (listed && f->key.edition.sequence==best->key.edition.sequence &&
              EXP_CE_STAGE_PHASE(f->key.stage)>EXP_CE_STAGE_PHASE(best->key.stage) &&
              f->day_index<=r->scheduler.clock.day_index))))best=f;
    }
    if(!best) {
        fprintf(stderr,"[ce-world-view] UNAVAILABLE country=%u comp=%u "
             "division=%u readonly=1\n",(unsigned)country,
             (unsigned)comp->compId,(unsigned)division);
        return 0;
    }
    const char *label=comp_name_at((Competition *)comp,
                                   (size_t)division*2u);
    /* A league in zones opens on the career club's own zone and current phase. */
    {
        const ExpCeDef *zones=ExpCe_Definition(best->key.edition.competition.stable_competition);
        if(zones && zones->nphases && zones->phases[0].kind==EXP_CE_PHASE_TABLE &&
           zones->phases[0].groups>1u && ExpCeViewer_OpenNativeManagerTable(best->key.edition))
            return 1;
    }
    fprintf(stderr,"[ce-world-view] OPEN country=%u comp=%u div=%u "
        "year-start-day=%d matches-source=CE_LEDGER readonly=1\n",
        (unsigned)country,(unsigned)comp->compId,(unsigned)division,
        (int)best->key.edition.start_day);
    const int ok=ce_board_project(best,(ExpandedClubKey){0},1,label);
    fprintf(stderr,"[ce-world-view] RETURN country=%u div=%u ok=%d "
        "no-simulation=1 no-CAR-write=1\n",
        (unsigned)country,(unsigned)division,ok);
    return ok;
}
#endif /* SWOS_SDL_BUILD */

/* ================================================================
 * Chunk 153: ShowDiyLeaguesTournamentMenu  (SWOS2.s line 40652)
 *
 * Sets up DIY league/tournament globals, sorts league table,
 * waits for fire release if season update in progress, then
 * displays the diyLeagueTournamentMenu.
 * ================================================================ */

extern uint8_t _diyLeagueTournamentMenu[];

__attribute__((used, externally_visible))
void ShowDiyLeaguesTournamentMenu(uint16_t type, uint16_t viewOnly, uint16_t focusOverride)
{
    SWOS_AUTOSKIP_LOG("ShowDiyLeaguesTournamentMenu: ENTER type=%u viewOnly=%u focus=%u seasonUpdate=%u",
                      (unsigned)type, (unsigned)viewOnly, (unsigned)focusOverride,
                      (unsigned)_seasonUpdateInProgress);
    _writeOnlyVar01 = 1;
    _diyTournamentType = type;
    _diyFixtureViewMode = type;
    _diyTournamentViewOnly = viewOnly;
    _diyInitFocusOverride = focusOverride;
    DIY_SortLeagueTableByStandings();

    if (_seasonUpdateInProgress != 0) {
#ifdef SWOS_DEBUG_AUTOSKIP
        unsigned debounce_iters = 0;
#endif
        do {
            MenuCheckControls();
#ifdef SWOS_SDL_BUILD
            /* See ShowDIYCupMenuWithParams: Platform_VBlank both
             * paces at 50 Hz and pumps SDL events so KEYUP for the
             * just-pressed CONTINUE actually reaches ciaa_pra. */
            extern int Platform_VBlank(void);
            Platform_VBlank();
#endif
#ifdef SWOS_DEBUG_AUTOSKIP
            debounce_iters++;
            if (debounce_iters <= 3 || debounce_iters == 100 || debounce_iters % 100 == 0) {
                SWOS_AUTOSKIP_LOG("  debounce iter=%u fire=%u shortFire=%u",
                                  debounce_iters, (unsigned)_fire, (unsigned)_shortFire);
            }
#endif
        } while (_fire != 0);
        SWOS_AUTOSKIP_LOG("ShowDiyLeaguesTournamentMenu: debounce exited fire=%u", (unsigned)_fire);
    }

    SWOS_AUTOSKIP_LOG("ShowDiyLeaguesTournamentMenu: -> ShowMenu(diyLeagueTournamentMenu)");
    ShowMenu((uint8_t *)&_diyLeagueTournamentMenu);
    SWOS_AUTOSKIP_LOG("ShowDiyLeaguesTournamentMenu: <- ShowMenu returned");
    _writeOnlyVar01 = 0;
}

/* ================================================================
 * FindTeamInDIY  (SWOS2.s line 35451)
 *
 * Finds a team in a DIY competition, returning its position/rank
 * index. Handles leagues, cups, and tournaments (including group
 * stage sub-competitions for cups/tournaments).
 *
 * The function modifies globals diyFoundTeamIndex and
 * diyCompHasGroupStage. For tournaments with a group stage, it can
 * recurse into a secondary competition (comp + 0x420) and search
 * there using either the cup or league path.
 *
 * Uses seq/sne on big-endian word globals: writes 0xFF to high byte
 * of diyCompHasGroupStage, modeled as 0xFF00 in C for correctness.
 *
 * Asm: in d0 = teamNo, a6 = comp; out d1 = index (or 0xFFFF)
 * ================================================================ */
extern uint16_t _diyFoundTeamIndex;
extern uint16_t _diyCompHasGroupStage;
extern uint16_t _findTeamInDIY_SuppressSideEffectsFlag;
extern uint16_t _isNationalSelector;

__attribute__((used, externally_visible))
uint16_t FindTeamInDIY(uint16_t teamNo, DIYCompetition *comp)
{
    /* Retain the ORIGINAL queried slot even when a tournament lookup
     * descends into its embedded group stage (the comp pointer changes).
     * A manager eliminated from an optional cup is not necessarily in
     * its CURRENT stage; original code otherwise trips panic 0x6006. */
    const DIYCompetition *const originalComp=comp;
    const uint16_t originalType=(uint16_t)comp->competitionType;
    /* Extended area raw pointer — offsets beyond 0x60 are not in DIYCompetition struct */
    uint8_t *raw = (uint8_t *)comp;
    DIYCompetitionEx *compEx = (DIYCompetitionEx *)comp;

    _diyFoundTeamIndex = 0;
    _diyCompHasGroupStage = 0;

    uint16_t numTeams = (uint16_t)comp->numTeams;
    uint16_t compType = (uint16_t)comp->competitionType;

    if (compType == 1)    /* DIY_CUP */
        goto cup_entry;
    if (compType == 2)    /* DIY_TOURNAMENT */
        goto tournament_entry;

    /* --- LEAGUE path ---
     * seq: set high byte to 0xFF if minSubstitutes == 0 (Amiga read at
     * +96 = struct field minSubstitutes). */
    _diyCompHasGroupStage = (compEx->minSubstitutes == 0) ? 0xFF00 : 0;

league_search:
    {
        uint16_t *leagueTeamIds = compEx->matchData.league.leagueTeamIds;
        uint16_t *entryOffs     = compEx->matchData.league.teamEntryOffsets;
        for (uint16_t i = 0; i < numTeams; i++) {
            int16_t rawIdx = (int16_t)entryOffs[i];
            uint16_t teamIdx = (uint16_t)((uint32_t)(int32_t)rawIdx / 18u);
            /* leagueTeamIds is BE-packed (295c9f3) — compare against
             * host-native teamNo via BE_READ_U16. */
            if (BE_READ_U16(&leagueTeamIds[teamIdx]) == teamNo)
                return i;
        }
        goto not_found;
    }

cup_entry:
    /* sne: set high byte to 0xFF if finishedFlag != 0 */
    _diyCompHasGroupStage = (comp->competitionFinished != 0) ? 0xFF00 : 0;

cup_search:
    {
        /* cupTeamIds and teamGridPairings are typed members of
         * DIYCompetitionEx (at struct offsets 0x24E / 0x2CE on 32-bit,
         * shifted to 0x252 / 0x2D2 on 64-bit due to namePtr growth).
         * The original `raw + 590` / `raw + 718` hardcoded offsets
         * pointed 4 bytes before the intended field on 64-bit, so cup
         * lookups never matched and the function fell through to the
         * not-found panic at end-of-season chairman opinion. Same fix
         * as career_eurocups.c::copyTitleHolderGrid. */
        uint16_t *cupTeamIds = compEx->cupTeamIds;
        int8_t *cupIndexTable = (int8_t *)compEx->teamGridPairings;
        int16_t d1 = -1;
        uint16_t rem = numTeams;
        while (rem-- > 0) {
            d1++;
            int16_t idx = (int16_t)(int8_t)cupIndexTable[d1];
            /* cupTeamIds is BE-packed (295c9f3). */
            if (BE_READ_U16(&cupTeamIds[idx]) == teamNo) {
                /* Found in cup — post-processing */
                if (comp->competitionFinished != 0 && (uint16_t)d1 < 2) {
                    /* Group stage, position 0 or 1 */
                    if (teamNo == (uint16_t)comp->resultCode)
                        return 0;
                    return 1;
                }
                goto cup_bracket;
            }
        }
        goto not_found;

    cup_bracket:
        {
            uint16_t roundVal = (uint16_t)comp->matchPairsPerRound;
            uint16_t doubled = roundVal << 1;
            if ((uint16_t)d1 < doubled) {
                /* Before knockout rounds: return roundVal - 1 */
                return roundVal - 1;
            }
            /* In knockout rounds */
            _diyFoundTeamIndex = 1;
            uint16_t pos = (uint16_t)d1;
            uint16_t bracket = 32;
            while (pos < bracket)
                bracket >>= 1;
            /* bracket is largest power of 2 <= pos */
            return bracket + (bracket >> 1) - 1;
        }
    }

tournament_entry:
    {
        /* sne: set high byte to 0xFF if exitFlag != 0 */
        _diyCompHasGroupStage = (comp->currentRoundIndex != 0) ? 0xFF00 : 0;

        /* SWOS2.s FindTeamInDIY (line 61903) tournament path:
         *   lea $9A(a6),a0   ; tournTeamIds at raw byte 0x9A of comp
         *   lea $5A(a6),a1   ; tournIndexTable at raw byte 0x5A of comp
         * For DIY_TOURNAMENT comps, comp is diyFileBufferCopy or an
         * overlay alias of it. The writer InitDIYTournament writes the
         * 64-byte shuffle index table at `a2raw + 0x5A` (raw byte
         * offset). On 64-bit, `&comp->numRounds` evaluates to
         * `comp + 0x5E` (struct field shifted by namePtr growth) — 4
         * bytes past the actual data position. Use the raw byte
         * offset to match both the asm semantic and the writer. */
        uint16_t *tournTeamIds = ((DIYTournamentState *)raw)->teamIds;
        int8_t *tournIndexTable = (int8_t *)((DIYTournamentState *)raw)->teamIndexOrder;
        int16_t d1 = -1;
        uint16_t rem = numTeams;
        while (rem-- > 0) {
            d1++;
            int16_t idx = (int16_t)(int8_t)tournIndexTable[d1];
            /* tournTeamIds is BE-packed (295c9f3). */
            if (BE_READ_U16(&tournTeamIds[idx]) == teamNo) {
                /* Found in tournament */
                uint16_t stageConfig = (uint16_t)comp->roundComplete;
                uint16_t stageOffset = stageConfig * 118;
                uint8_t *stagePtr = raw + stageOffset;
                DIYTournamentSlot *stageSlot = (DIYTournamentSlot *)(stagePtr + offsetof(DIYTournamentState, slots));

                if (comp->currentRoundIndex != 0) {
                    /* Has group stage */
                    uint16_t threshold = stageSlot->numTeams;
                    if ((uint16_t)d1 < threshold) {
                        /* Team is in group stage — switch to the current-stage
                         * competition. This used to be `raw += 0x420` because
                         * diyCompetitionStart sat 0x420 after diyFileBufferCopy
                         * in one BSS run; they are now separate buffers, so step
                         * to it by symbol. */
                        /* BUG-D FIX (layer 2): switch to the QUERIED context's own
                         * current-stage image — the legacy `raw += 0x420` read
                         * comp+0x420 (the context's embedded stage). Post-untangle,
                         * each *Context / slot-0 CompetitionSlotBuffer carries its
                         * stage in `stageSnapshot`; only the master working buffer
                         * diyFileBufferCopy has its live stage in the SEPARATE
                         * diyCompetitionStart global. Phase A wrongly used
                         * diyCompetitionStart for ALL, so a *Context query read
                         * whatever competition was last loaded (e.g. the player's
                         * league at season-end chairman time) instead of the euro
                         * cup's stage → finalist not found → 0x6006. (layer 1: also
                         * repoint compEx, which the original group-switch left at the
                         * stale master — the asm uses one base reg a6, the C split it
                         * into comp/raw AND compEx.) */
                        if ((uint8_t *)comp == (uint8_t *)&_diyFileBufferCopy)
                            raw = (uint8_t *)&_diyCompetitionStart;
                        else
                            raw = (uint8_t *)comp + offsetof(CompetitionSlotBuffer, stageSnapshot);
                        comp = (DIYCompetition *)raw;
                        compEx = (DIYCompetitionEx *)raw;
                        numTeams = (uint16_t)comp->numTeams;
                        if (stageSlot->isLeagueFormat == 0)
                            goto cup_search;
                        else
                            goto league_search;
                    }
                }

                goto tournament_post;

            tournament_post:
                {
                    uint16_t threshold = stageSlot->numTeams;
                    if ((uint16_t)d1 < threshold) {
                        return threshold / 2 - 1;
                    }

                    _diyFoundTeamIndex = 1;

                    /* raw+0x15A = first slot record's _pad_00 word — flag set
                     * during InitDIYTournament when any stage is doubled. */
                    if (*(uint16_t *)(((DIYTournamentState *)raw)->slots[0]._pad_00) != 0) {
                        if ((uint16_t)d1 == 3 || (uint16_t)d1 == 4)
                            return (uint16_t)d1;
                    }

                    /* Walk through stage blocks to find which stage the team is in */
                    uint16_t pos = (uint16_t)d1;
                    DIYTournamentSlot *spSlot = ((DIYTournamentState *)raw)->slots;
                    uint16_t stageThreshold;
                    do {
                        spSlot += 1;   /* next tournament slot (sizeof == stride 0x76) */
                        stageThreshold = spSlot->numTeams;
                    } while (pos < stageThreshold);

                    /* sp+0xEC = previous slot's numTeams (looking back one stride);
                     * spSlot[-1].numTeams. */
                    uint16_t stageNumTeams = spSlot[-1].numTeams;

                    if (_findTeamInDIY_SuppressSideEffectsFlag != 0) {
                        uint16_t rank = GetMoreExpensiveTeamsCount(teamNo, (DIYCompetition *)raw);
                        if (rank >= stageThreshold && rank < stageNumTeams) {
                            return rank;
                        }
                    }

                    /* Default: midpoint between stageThreshold and stageNumTeams */
                    return stageThreshold + (stageNumTeams - stageThreshold) / 2 - 1;
                }
            }
        }
        goto not_found;
    }

not_found:
    if (_isNationalSelector != 0)
        return 0xFFFF;
#ifdef SWOS_SDL_BUILD
    /* The season-review logic explicitly handles -1 for optional cups
     * (career_season.c::computeCategoryForCompetition and the chairman's
     * top-two bonus checks). But the original failure path panicked for
     * ANY club manager, even one legitimately eliminated before the
     * current group/knockout stage. Never invent a cup placement. This
     * precise branch covers only existing OPTIONAL slot contexts in
     * an Expanded career, not the PRIMARY league or other game modes. */
    if(_gameType==4u && (originalType==1u || originalType==2u) &&
       (originalComp==(const DIYCompetition *)&_competitionContextBuf ||
        originalComp==(const DIYCompetition *)&_tertiaryCompetitionContextBuf ||
        originalComp==(const DIYCompetition *)&_euroCupsCompetitionContextBuf)) {
        fprintf(stderr,"[career-optional-cup] TEAM_ABSENT_FROM_CURRENT_STAGE "
                       "club=%04x type=%u slot=%u "
                       "placement=NOT_ELIGIBLE native-results=UNCHANGED "
                       "no-panic=1\n",
                (unsigned)teamNo,(unsigned)originalType,
                originalComp==(const DIYCompetition *)&_competitionContextBuf?1u:
                originalComp==(const DIYCompetition *)&_tertiaryCompetitionContextBuf?2u:3u);
        return 0xFFFF; /* real absence; NEVER synthesize a rank */
    }
    fprintf(stderr,"[find-team-in-diy] PANIC_PREFLIGHT "
                   "club=%04x gameType=%u originalType=%u currentType=%u "
                   "numTeams=%u orig=%p current=%p "
                   "primary=%d secondary=%d tertiary=%d quaternary=%d\n",
            (unsigned)teamNo,(unsigned)_gameType,(unsigned)originalType,
            (unsigned)compType,(unsigned)numTeams,
            (const void *)originalComp,(const void *)comp,
            originalComp==(const DIYCompetition *)&_primaryCompetitionBuf,
            originalComp==(const DIYCompetition *)&_competitionContextBuf,
            originalComp==(const DIYCompetition *)&_tertiaryCompetitionContextBuf,
            originalComp==(const DIYCompetition *)&_euroCupsCompetitionContextBuf);
    fflush(stderr);
#endif
    _panicReasonCode = 0x6006;
    PanicHaltLoop();
    /* not reached */
}

/* ================================================================
 * InitializeNewSeason_BuildTeamBudgetRankTable  (SWOS2.s line 35655)
 *
 * Builds a per-team "budget rank" table for the current competition.
 * For each team in the competition, looks up the team ID via an
 * index table, then counts how many teams have higher average player
 * prices. Stores the result in teamBudgetRankTable[].
 *
 * Selects team ID array and index table based on competition type:
 *   league:     teamIds=302, indexTable=238
 *   cup:        teamIds=590, indexTable=718
 *   tournament: teamIds=154, indexTable=90
 *
 * Asm: no params (uses competitionFileBuffer global)
 * ================================================================ */
extern uint8_t _teamBudgetRankTable[];

__attribute__((used, externally_visible))
void InitializeNewSeason_BuildTeamBudgetRankTable(void)
{
    DIYCompetitionEx *compEx = (DIYCompetitionEx *)&_primaryCompetitionBuf;
    uint8_t *raw = (uint8_t *)&_primaryCompetitionBuf;
    /* Read the base header from the slot image without forming an unaligned
     * DIYCompetition* to an embedded packed member. */
    DIYCompetition header;
    memcpy(&header, raw, sizeof header);
    uint16_t numTeams = (uint16_t)header.numTeams;
    uint16_t compType = (uint16_t)header.competitionType;
    uint16_t *teamIdArray;
    int8_t *indexTable;

    if (compType == 0) {        /* DIY_LEAGUE — Amiga +302/+238 = leagueTeamIds / shuffleAndPad */
        teamIdArray = compEx->matchData.league.leagueTeamIds;
        indexTable  = (int8_t *)compEx->matchData.league.shuffleAndPad;
    } else if (compType == 1) { /* DIY_CUP — Amiga +590/+718 = cupTeamIds / teamGridPairings */
        teamIdArray = compEx->cupTeamIds;
        indexTable  = (int8_t *)compEx->teamGridPairings;
    } else {                    /* DIY_TOURNAMENT */
        /* SWOS2.s InitializeNewSeason_BuildTeamBudgetRankTable
         * (line 62128) tournament branch:
         *   lea $9A(a6),a5  ; teamIds at raw byte 0x9A
         *   lea $5A(a6),a4  ; indexTable at raw byte 0x5A
         * Same conventions as FindTeamInDIY tournament path: the
         * writer (InitDIYTournament) parks the shuffle indices at
         * raw byte 0x5A of diyFileBufferCopy, and the team IDs live
         * at raw byte 0x9A (= diyTournamentTeamIds in the overlay).
         * `&comp->numRounds` shifts to byte 0x5E on 64-bit and would
         * miss the data; use raw byte offsets to stay correct. */
        teamIdArray = (uint16_t *)(raw + 0x9A);
        indexTable = (int8_t *)(raw + 0x5A);
    }

    for (uint16_t i = 0; i < numTeams; i++) {
        int16_t idx = (int16_t)(int8_t)indexTable[i];  /* sign-extend byte to word */
        /* teamIdArray entries are BE-packed `{country, ordinal}` per the
         * 295c9f3 convention; read via BE_READ_U16 so we pass the
         * (country<<8)|ordinal id everything downstream expects. */
        uint16_t teamNo = BE_READ_U16(&teamIdArray[idx]);
        uint16_t rank = GetMoreExpensiveTeamsCount(teamNo, raw);
        _teamBudgetRankTable[idx] = (uint8_t)rank;
    }
}

/* ================================================================
 * GetMoreExpensiveTeamsCount  (SWOS2.s line 35620)
 *
 * Counts how many teams in a DIY competition have a higher average
 * player price than the given team. Selects the appropriate team ID
 * array based on competition type: league (offset 302), cup (offset
 * 590), or tournament (offset 154).
 *
 * Asm: in d0 = teamNo, a6 = competition pointer; out d2 = count
 * ================================================================ */
extern uint16_t GetAveragePlayerPrice(TeamFileEx *team);

__attribute__((used, externally_visible))
uint16_t GetMoreExpensiveTeamsCount(uint16_t teamNo, const void *compRaw)
{
    /* The input may be an aligned DIYCompetition or an embedded packed
     * header in a saved contest slot. Treat it as raw bytes, and use an
     * aligned local header for all scalar reads. */
    const uint8_t *raw = (const uint8_t *)compRaw;
    DIYCompetition header;
    memcpy(&header, raw, sizeof header);
    uint16_t numTeams = (uint16_t)header.numTeams;
    uint16_t compType = (uint16_t)header.competitionType;
    const uint8_t *teamIds;

    if (compType == 0) {        /* DIY_LEAGUE */
        teamIds = raw + offsetof(DIYCompetitionEx, matchData.league.leagueTeamIds);
    } else if (compType == 1) { /* DIY_CUP */
        teamIds = raw + offsetof(DIYCompetitionEx, cupTeamIds);
    } else {                    /* DIY_TOURNAMENT */
        /* See InitializeNewSeason_BuildTeamBudgetRankTable note —
         * +154 here refers to diyFileBufferCopy +0x9A, a sibling
         * buffer with its own (untyped) layout. */
        teamIds = raw + 154;
    }

    /* Get our team's average player price */
    TeamFileEx *myTeam = VerifyTeamLoaded(teamNo);
    uint16_t myPrice = GetAveragePlayerPrice(myTeam);

    /* Count teams with higher average price.
     * teamIds points at competitionFileBuffer +0x12E/+0x24E/+0x9A — all
     * BE-packed `{country, ordinal}` per the 295c9f3 convention. Use
     * BE_READ_U16 so the comparison and VerifyTeamLoaded lookup see
     * the same id format as the rest of the call chain. */
    uint16_t count = 0;
    for (uint16_t i = 0; i < numTeams; i++) {
        uint16_t otherId = BE_READ_U16(teamIds + (size_t)i * sizeof(uint16_t));
        if (otherId == teamNo)
            continue;
        TeamFileEx *otherTeam = VerifyTeamLoaded(otherId);
        uint16_t otherPrice = GetAveragePlayerPrice(otherTeam);
        if (otherPrice > myPrice)
            count++;
    }
    return count;
}

/* ================================================================
 * DIY_RecomputeCompetitionDerivedProgressionTable  (SWOS2.s line 35327)
 *
 * Computes an interpolated progression table in diyCompetitionStart.
 * count = *(uint16_t *)(diyCompetitionStart + 0x1C4)
 * start = diyCompetitionStart[0x38]
 * end   = diyCompetitionStart[0x39]
 * output = diyCompetitionStart + 0x1CE
 *
 * If count==1, stores just the start value.
 * Otherwise for i=0..count: output[i] = start + i*(end-start)/(count-1)
 * If end < start, adds 0x60 to end (wraps around month range).
 * ================================================================ */
__attribute__((used, externally_visible))
void DIY_RecomputeCompetitionDerivedProgressionTable(void)
{
    DIYCompetitionEx *comp = &_diyCompetitionStart;

    uint16_t count = comp->leagueTotalMatches;
    uint8_t startVal = (uint8_t)comp->base.startMonth;
    uint8_t endVal = (uint8_t)comp->base.endMonth;
    uint8_t *out = comp->leagueSectionState.phaseStartMonths;

    if (count == 1) {
        out[0] = startVal;
        return;
    }

    /* If end < start, wrap by adding 0x60 */
    if (endVal < startVal)
        endVal += 0x60;

    uint16_t range = (uint16_t)(endVal - startVal) & 0xFF;  /* andi.w #$FF,d3 */
    uint16_t divisor = count - 1;

    for (uint16_t i = 0; i <= divisor; i++) {
        uint16_t val = (i * range) / divisor;
        out[i] = (uint8_t)(val + startVal);
    }
#ifdef SWOS_SDL_BUILD
    /* Type0 Bolivia uses THIS original OG progression writer, not the
     * type2 DIYTournament builder. Change ONLY the 30 existing phase bytes
     * for the current national top league, no extra fixtures or result path.
     * For later in-game editions this is GAME_TEMPLATE_2026, not a claim
     * about future official dates. Existing CAR records are not rewritten. */
    if(World_Current()==WORLD_2627 &&
       (uint8_t)comp->base.field_2E==89u &&
       (uint8_t)comp->base.competitionType==0u &&
       comp->base.numTeams==16 && count==BOLIVIA_LEAGUE_ROUNDS &&
       (uint8_t)comp->base.startMonth==24u &&
       (uint8_t)comp->base.endMonth==92u &&
       BoliviaLeague2026_ValidatePhases()) {
        memcpy(out,kBoliviaLeague2026NativePhases,BOLIVIA_LEAGUE_ROUNDS);
    }
#endif
}

/* ===================================================================
 * Chunk 190: GetCachedOrCalculateViewResult,
 *            GetCachedOrCalculateExtraTimeResult,
 *            GetCachedOrCalculatePenaltyShootoutResult,
 *            ProcessDIYLeagueMatchResultAndCareerUpdates,
 *            ProcessDIYKnockoutMatchResultAndCareerUpdates
 *
 * Match result processing for DIY competitions: cache-checked result
 * calculation, career stat updates, and loss flag determination.
 * =================================================================== */
extern int16_t _cachedViewResultTeam1Goals;
extern int16_t _cachedViewResultTeam2Goals;
extern int16_t _cachedExtraTimeTeam1Goals;
extern int16_t _cachedExtraTimeTeam2Goals;
extern int16_t _cachedPenaltyShootoutTeam1Score;
extern int16_t _cachedPenaltyShootoutTeam2Score;
extern uint16_t _careerTeamLostMatch;
extern uint16_t _careerAutoAdvanceInProgress;
extern TeamFileEx _careerTeam;

/* Cache-checked result functions — static, called only from Process* below */
static void getCachedOrCalcViewResult(TeamFileEx *team1, TeamFileEx *team2,
    uint8_t *comp, uint16_t modeFlag, uint16_t goalsIn1, uint16_t goalsIn2, uint16_t statCol,
    uint16_t *outGoals1, uint16_t *outGoals2)
{
    team1->team.andWith0xFE &= ~1;  /* bclr #0,$17(a1) */
    team2->team.andWith0xFE &= ~1;  /* bclr #0,$17(a2) */
    if (_cachedViewResultTeam1Goals >= 0) {
        *outGoals1 = (uint16_t)_cachedViewResultTeam1Goals;
        *outGoals2 = (uint16_t)_cachedViewResultTeam2Goals;
        _cachedViewResultTeam1Goals = -1;
    } else {
        CalculateViewResult((DIYCompetition *)comp, modeFlag, goalsIn1, goalsIn2, statCol,
                             team1, team2, outGoals1, outGoals2);
    }
    /* Debug-only result override. It acts BEFORE regular league/cup flags,
     * standings, career stats and record caches. No change to match physics,
     * input, or result generation for other teams. Disabled by default. */
    if (_gameType == 4 && !_careerAutoAdvanceInProgress &&
        !Expanded_MidseasonJoin_Active() &&
        (team1 == &_careerTeam || team2 == &_careerTeam))
        ExpandedDebug_ForceScore(team1 == &_careerTeam, outGoals1, outGoals2);
}

static void getCachedOrCalcExtraTimeResult(uint16_t *outD3, uint16_t *outD4)
{
    if (_cachedExtraTimeTeam1Goals >= 0) {
        *outD3 = (uint16_t)_cachedExtraTimeTeam1Goals;
        *outD4 = (uint16_t)_cachedExtraTimeTeam2Goals;
        _cachedExtraTimeTeam1Goals = -1;
        return;
    }
    ExtraTimeSecondPhaseScoring(outD3, outD4);
}

static void getCachedOrCalcPenaltyResult(int16_t *outD5, uint16_t *outD6)
{
    if (_cachedPenaltyShootoutTeam1Score >= 0) {
        *outD5 = _cachedPenaltyShootoutTeam1Score;
        *outD6 = (uint16_t)_cachedPenaltyShootoutTeam2Score;
        _cachedPenaltyShootoutTeam1Score = -1;
        return;
    }
    PenaltyShootoutScorerPair(outD5, outD6);
}

/* Determine d7 flags and careerTeamLostMatch from match result.
 * Shared logic between league and knockout process functions. */
static void updateCareerAfterResult(TeamFileEx *team1, TeamFileEx *team2,
    uint16_t d1, uint16_t d2, uint16_t d7)
{
    if (_careerAutoAdvanceInProgress)
        return;
    if (team1 != &_careerTeam && team2 != &_careerTeam)
        return;

    /* Update player form: a0=diyCompetitionStart, a1=team1, a2=team2, d1=goals1, d2=goals2 */
    UpdateCareerPlayersFormAfterMatch(&_diyCompetitionStart, team1, team2, d1, d2);

    /* Begin contract negotiation: a0=diyCompetitionStart, a1=team1, a2=team2 */
    BeginContractNegotiationSequence(&_diyCompetitionStart, team1, team2);

    _careerTeamLostMatch = 0;

    /* Check if result was decisive (bit 1 set = not a draw) */
    if (!(d7 & 2))
        return;

    /* Determine if career team lost (faithfully reproduces asm logic) */
    if (team1 == &_careerTeam) {
        /* Career is team1: bit 0 set (team2 higher) → return, else set flag */
        if (d7 & 1)
            return;
    } else {
        /* Career is team2: bit 0 set (team2 higher) → set flag, else return */
        if (!(d7 & 1))
            return;
    }
    _careerTeamLostMatch = 1;
}

__attribute__((used, externally_visible))
void ProcessDIYLeagueMatchResultAndCareerUpdates(TeamFileEx *team1, TeamFileEx *team2,
    uint16_t *outGoals1, uint16_t *outGoals2, uint16_t *outFlags)
{
    DIYCompetitionEx *compEx = &_diyCompetitionStart;

    uint8_t *comp = (uint8_t *)compEx;

    /* d0: seq from playEachTeam comparison — 0xFF if playEachTeam==1, else 0x00 */
    uint16_t modeFlag = 0;
    if (compEx->base.playEachTeam == 1)
        modeFlag = 0x00FF;  /* seq sets byte to 0xFF, high byte stays 0 */

    uint16_t goalsIn1 = compEx->matchData.league.leagueMinSubstitutes;
    uint16_t goalsIn2 = compEx->matchData.league.leagueMaxSubstitutes;
    uint16_t statCol  = *(uint16_t *)&compEx->base.compSlot;  /* word read of compId+slotId at 0x2C */

    uint16_t d1=0, d2=0;
    int replayed=0;
    /* [0.13.13] Use the pre-hire ledger score rather than rolling a second
     * result IF this very same league home/away pairing was actually played
     * in the pilot before this native phase. A match must never be matched
     * by rank, team-name or league position: calendars differ.
     *
     * Cached scores from an actual match (or another caller) still win.
     * Cups and post-hire interactive fixtures never call this bridge. */
    if (!EXPANDED_WORLD_OG_ONLY &&
        Expanded_MidseasonJoin_Active() && _cachedViewResultTeam1Goals<0) {
        uint8_t gh=0, ga=0;
        const uint16_t home=((uint16_t)team1->team.countryNumber<<8) |
                            (uint8_t)team1->team.teamOrdinal;
        const uint16_t away=((uint16_t)team2->team.countryNumber<<8) |
                            (uint8_t)team2->team.teamOrdinal;
        if (ExpandedWorldLive_TakeNativeLeagueResult(
                home,away,Expanded_Career_NativeCalendarKey(),&gh,&ga)) {
            d1=gh; d2=ga;
            team1->team.andWith0xFE &= (uint8_t)~1u;
            team2->team.andWith0xFE &= (uint8_t)~1u;
            replayed=1;
        }
    }
    if (!replayed)
        getCachedOrCalcViewResult(team1, team2, comp, modeFlag,
                                  goalsIn1, goalsIn2, statCol, &d1, &d2);

    /* One result ledger also for a historical OG fallback: if a special
     * native league could not map the fixture to the world on replay, its
     * actual score MUST be reconciled instead of silently creating a
     * second points table. Normal manual games remain authoritative. */
    /* OG-only: no parallel LWE ledger exists to mirror the score.
     * Native match calculation above is already authoritative. */
    if (!EXPANDED_WORLD_OG_ONLY && _gameType==4 &&
        ExpandedWorldLive_Fixtures()>0u && d1<=31u && d2<=31u &&
        (!Expanded_MidseasonJoin_Active() || !replayed)) {
        const uint16_t home=((uint16_t)team1->team.countryNumber<<8) |
                            (uint8_t)team1->team.teamOrdinal;
        const uint16_t away=((uint16_t)team2->team.countryNumber<<8) |
                            (uint8_t)team2->team.teamOrdinal;
        if(!ExpandedWorldLive_RecordNativeLeagueResult(
             home,away,Expanded_Career_NativeCalendarKey(),
             (uint8_t)d1,(uint8_t)d2))
            fprintf(stderr,"[living-world] UNMATCHED OG LEAGUE SCORE "
                    "%04x-%04x %u:%u, native/world tables may differ\\n",
                    (unsigned)home,(unsigned)away,(unsigned)d1,(unsigned)d2);
    }

    /* Build flags byte d7 */
    uint16_t d7 = 0;
    if (d1 == d2) {
        /* Draw: bit 7 set, bit 1 clear */
        d7 = 0x80;
    } else {
        /* cmp.b d1,d2: compare low bytes — for small goal counts this is same as word */
        if ((uint8_t)d2 > (uint8_t)d1)
            d7 |= 1;   /* bit 0: team2 scored more */
        d7 |= 0x82;    /* bits 7 and 1 set */
    }

    /* Career updates (form, contract negotiation, loss flag) */
    updateCareerAfterResult(team1, team2, d1, d2, d7);

    *outGoals1 = d1;
    *outGoals2 = d2;
    *outFlags = d7;
}

__attribute__((used, externally_visible))
void ProcessDIYKnockoutMatchResultAndCareerUpdates(TeamFileEx *team1, TeamFileEx *team2,
    uint16_t inFirstLegTeam1, uint16_t inFirstLegTeam2,
    uint16_t *outPackedGoals, uint16_t *outPackedAggregate,
    uint16_t *outPackedPenalty, uint16_t *outFlags)
{
    DIYCompetitionEx *compEx = &_diyCompetitionStart;

    uint8_t *raw = (uint8_t *)compEx;
    uint16_t slotIdx = (uint16_t)compEx->base.currentRoundIndex;

    uint16_t d7 = 0;
    uint16_t d1 = 0, d2 = 0;   /* this match goals */
    uint16_t d3 = 0, d4 = 0;   /* aggregate or temp */
    uint16_t d5 = inFirstLegTeam1, d6 = inFirstLegTeam2;  /* first-leg or penalty */

    if (compEx->bracketScratch.groupSectionFlag != 0)
        goto singleLegWithBit6;

    if (compEx->matchData.cup.roundFormat != 2)
        goto singleLeg;

    if (compEx->matchData.cup.competitionFormat != 0)
        goto returnLeg;

    /* === First leg of two (competitionFormat==0) === */
    {
        uint8_t *comp = (uint8_t *)compEx;
        getCachedOrCalcViewResult(team1, team2, comp, 0,
            compEx->minSubstitutes, compEx->pointsForAWin,
            *(uint16_t *)&compEx->base.compSlot, &d1, &d2);  /* word read of compId+slotId at 0x2C */
    }
    if (d1 == d2)
        goto drawResult;
    goto finalizeResult;

returnLeg:
    /* === Return leg (competitionFormat != 0) === */
    d7 |= 0x20;  /* bset #5 */
    {
        uint8_t *comp = (uint8_t *)compEx;
        getCachedOrCalcViewResult(team1, team2, comp, 0,
            compEx->minSubstitutes, compEx->pointsForAWin,
            *(uint16_t *)&compEx->base.compSlot, &d1, &d2);  /* word read of compId+slotId at 0x2C */
    }
    d3 = d1 + d5;  /* aggregate team1 */
    d4 = d2 + d6;  /* aggregate team2 */
    if (d3 != d4)
        goto aggregateNotEqual;

    /* Aggregate tied — check away goals rule */
    if ((uint16_t)compEx->base.playEachTeam != 1)
        goto returnLegExtraTime;
    if (d2 == d5)
        goto returnLegExtraTime;
    d7 |= 0x10;  /* bset #4: decided by away goals */
    if (d2 > d5)
        goto team2WinsReturnLeg;
    goto team1WinsReturnLeg;

returnLegExtraTime:
    /* Check if extra time is enabled — roundExtraTime[slotIdx] */
    if (compEx->matchData.cup.roundExtraTime[slotIdx] == 0)
        goto returnLegCheckPenalties;
    if (compEx->matchData.cup.roundExtraTime[slotIdx] != 1)
        goto returnLegCheckPenalties;

    d7 |= 4;  /* bset #2: went to extra time */
    {
        uint16_t et1, et2;
        getCachedOrCalcExtraTimeResult(&et1, &et2);
        d1 += et1;  /* total this-leg team1 */
        d2 += et2;  /* total this-leg team2 */
    }
    d3 = d1 + d5;  /* new aggregate team1 */
    d4 = d2 + d6;  /* new aggregate team2 */
    if (d3 != d4)
        goto aggregateNotEqual;

    /* Still tied — check away goals in extra time */
    if ((uint16_t)compEx->base.playEachTeam == 0)
        goto returnLegExtraTimeTied;
    if (d2 == d5)
        goto returnLegExtraTimeTied;
    d7 |= 0x10;
    if (d2 > d5)
        goto team2WinsReturnLeg;
    goto team1WinsReturnLeg;

returnLegExtraTimeTied:
    d3 = d5;
    d4 = d6;
    goto returnLegCheckPenalties;

aggregateNotEqual:
    /* cmp.b d3,d4 — compare low bytes of aggregate */
    if ((uint8_t)d4 > (uint8_t)d3)
        goto team2WinsReturnLeg;
team1WinsReturnLeg:
    d3 = d5; d4 = d6;
    goto team1WinsFinal;
team2WinsReturnLeg:
    d3 = d5; d4 = d6;
    goto team2WinsFinal;

singleLegWithBit6:
    d7 |= 0x40;  /* bset #6 */
singleLeg:
    d7 &= ~0x20;  /* bclr #5 */
    {
        uint16_t mode = 0;
        if (compEx->matchData.cup.roundFormat == 0)
            mode = 0x00FF;  /* seq d0 */
        uint8_t *comp = (uint8_t *)compEx;
        getCachedOrCalcViewResult(team1, team2, comp, mode,
            compEx->minSubstitutes, compEx->pointsForAWin,
            *(uint16_t *)&compEx->base.compSlot, &d1, &d2);  /* word read of compId+slotId at 0x2C */
    }
    if (d1 != d2)
        goto finalizeResult;

    d3 = d1;
    d4 = d2;

    /* Check extra time — roundExtraTime[slotIdx] */
    if (compEx->matchData.cup.roundExtraTime[slotIdx] == 0)
        goto checkPenalties;
    if (compEx->matchData.cup.roundExtraTime[slotIdx] == 1)
        goto singleExtraTime;
    if (compEx->bracketScratch.groupSectionFlag == 0)
        goto checkPenalties;

singleExtraTime:
    d7 |= 4;  /* bset #2 */
    {
        uint16_t et1, et2;
        getCachedOrCalcExtraTimeResult(&et1, &et2);
        /* ASM: exg d1,d3; exg d2,d4; add d3,d1; add d4,d2
         * Effect: d1 = et1 + view1, d2 = et2 + view2 */
        d1 += et1;
        d2 += et2;
    }
    if (d1 != d2)
        goto finalizeResult;

checkPenalties:
    /* roundPenalties[slotIdx] */
    if (compEx->matchData.cup.roundPenalties[slotIdx] == 0) {
        /* A world's play-off: level, no replay -- its rule's club (world_playoff.c). */
        const int32_t lw = WorldPlayoff_LevelWinner(
            PACK_BE_U16(team1->team.countryNumber, team1->team.teamOrdinal),
            PACK_BE_U16(team2->team.countryNumber, team2->team.teamOrdinal));
        if (lw == 1) goto team1WinsFinal;
        if (lw == 2) goto team2WinsFinal;
        goto drawResult;
    }
    if (compEx->matchData.cup.roundPenalties[slotIdx] == 1)
        goto doPenalties;
    if (compEx->bracketScratch.groupSectionFlag == 0)
        goto drawResult;

doPenalties:
    d7 |= 8;  /* bset #3 */
    {
        int16_t pen1;
        uint16_t pen2;
        getCachedOrCalcPenaltyResult(&pen1, &pen2);
        d5 = (uint16_t)pen1;
        d6 = pen2;
    }
    if ((uint8_t)d6 > (uint8_t)d5)
        goto team2WinsFinal;
    goto team1WinsFinal;

returnLegCheckPenalties:
    /* roundPenalties[slotIdx] */
    if (compEx->matchData.cup.roundPenalties[slotIdx] == 0) {
        const int32_t lw = WorldPlayoff_LevelWinner(
            PACK_BE_U16(team1->team.countryNumber, team1->team.teamOrdinal),
            PACK_BE_U16(team2->team.countryNumber, team2->team.teamOrdinal));
        if (lw == 1) goto team1WinsReturnLeg;
        if (lw == 2) goto team2WinsReturnLeg;
        goto drawResult;
    }
    if (compEx->matchData.cup.roundPenalties[slotIdx] == 1)
        goto doPenaltiesReturnLeg;
    if (compEx->bracketScratch.groupSectionFlag == 0)
        goto drawResult;

doPenaltiesReturnLeg:
    d7 |= 8;
    {
        int16_t pen1;
        uint16_t pen2;
        getCachedOrCalcPenaltyResult(&pen1, &pen2);
        d5 = (uint16_t)pen1;
        d6 = pen2;
    }
    if ((uint8_t)d6 > (uint8_t)d5)
        goto team2WinsFinal;
    goto team1WinsFinal;

drawResult:
    d7 |= 0x80;
    d7 &= ~2;
    goto careerUpdate;

finalizeResult:
    if ((uint8_t)d2 > (uint8_t)d1)
        goto team2WinsFinal;
team1WinsFinal:
    d7 &= ~1;
    goto setDecisive;
team2WinsFinal:
    d7 |= 1;
setDecisive:
    d7 |= 0x82;
    /* (a two-legged tie is decided by its return leg, not its first) */
    if (compEx->matchData.cup.roundFormat != 2 || compEx->matchData.cup.competitionFormat != 0)
    {
        WorldPlayoff_TieDecided(PACK_BE_U16(team1->team.countryNumber, team1->team.teamOrdinal),
                                PACK_BE_U16(team2->team.countryNumber, team2->team.teamOrdinal),
                                d7 & 1);
        WorldCups_TieDecided(PACK_BE_U16(team1->team.countryNumber, team1->team.teamOrdinal),
                             PACK_BE_U16(team2->team.countryNumber, team2->team.teamOrdinal),
                             d7 & 1);
        CupD_TieDecided(PACK_BE_U16(team1->team.countryNumber, team1->team.teamOrdinal),
                        PACK_BE_U16(team2->team.countryNumber, team2->team.teamOrdinal),
                        d7 & 1);
        UefaQual_TieDecided(PACK_BE_U16(team1->team.countryNumber, team1->team.teamOrdinal),
                            PACK_BE_U16(team2->team.countryNumber, team2->team.teamOrdinal),
                            d7 & 1);
        Conti_TieDecided(PACK_BE_U16(team1->team.countryNumber, team1->team.teamOrdinal),
                         PACK_BE_U16(team2->team.countryNumber, team2->team.teamOrdinal),
                         d7 & 1);
    }

careerUpdate:
    updateCareerAfterResult(team1, team2, d1, d2, d7);

    /* Pack results: d6=(d5<<8)+d6, d4=(d3<<8)+d4, d5=d4, d4=(d1<<8)+d2 */
    *outPackedPenalty = (d5 << 8) + d6;
    *outPackedAggregate = (d3 << 8) + d4;
    *outPackedGoals = (d1 << 8) + d2;
    *outFlags = d7;
}

/* ========================================================================
 * Chunk 191 — DIY_GetCurrentMatchTeamSlots, DIY_CompareCurrentMatchTeamCategories
 * ======================================================================== */

/* DIY_GetCurrentMatchTeamSlots
 *
 * Reads the current match index from diyCompetitionStart + 0x64, looks up two
 * team slot indices in the team grid pairs table at offset 0x2CE, and returns
 * two pointers: base + slotIdx * 4 for each slot.
 *
 * Original asm returns a1, a2 as the two slot pointers.
 */
/* Internal helper: return the two team slot indices (signed bytes) for
 * the current match. Used by the C-side callers — converts the
 * "fake pointer" `base + slotIdx*4` returned by the externally-visible
 * `DIY_GetCurrentMatchTeamSlots` into a clean (slotIdx1, slotIdx2)
 * pair so that callers can use `bracketScratch.teamOffsetTable[slotIdx]`
 * directly. */
static void getCurrentMatchTeamSlotIndices(int16_t *outSlot1, int16_t *outSlot2)
{
    DIYCompetitionEx *baseEx = &_diyCompetitionStart;
    uint16_t matchIdx = baseEx->matchData.cup.currentMatchIndex;
    uint8_t *grid = baseEx->teamGridPairings;
    *outSlot1 = (int16_t)(int8_t)grid[matchIdx * 2];
    *outSlot2 = (int16_t)(int8_t)grid[matchIdx * 2 + 1];
}

__attribute__((used, externally_visible))
void DIY_GetCurrentMatchTeamSlots(uint8_t **outSlot1, uint8_t **outSlot2) {
    DIYCompetitionEx *baseEx = &_diyCompetitionStart;
    uint8_t *base = (uint8_t *)baseEx;
    uint16_t matchIdx = baseEx->matchData.cup.currentMatchIndex;
    uint8_t *grid = baseEx->teamGridPairings;

    int8_t slot1 = (int8_t)grid[matchIdx * 2];
    int8_t slot2 = (int8_t)grid[matchIdx * 2 + 1];

    *outSlot1 = base + (int16_t)slot1 * 4;
    *outSlot2 = base + (int16_t)slot2 * 4;
}

/* DIY_CompareCurrentMatchTeamCategories
 *
 * Calls DIY_GetCurrentMatchTeamSlots, then loads the team pointer from each
 * slot (offset 0x344, selTeamsPtr-relative), and compares teamControls (offset 4).
 *
 * Returns:
 *   - If both teams have the same control type → return that type
 *   - If one is TEAM_COMPUTER (1) → return the other's type
 *   - Otherwise → return 2
 */
__attribute__((used, externally_visible))
uint16_t DIY_CompareCurrentMatchTeamCategories(void) {
    int16_t slot1Idx, slot2Idx;
    getCurrentMatchTeamSlotIndices(&slot1Idx, &slot2Idx);

    /* Load team pointer from bracketScratch.teamOffsetTable[slotIdx] (selTeamsPtr-relative) */
    DIYCompetitionEx *baseEx = &_diyCompetitionStart;
    TeamFileEx *team1 = (TeamFileEx *)diy_resolve_team(baseEx->bracketScratch.teamOffsetTable[slot1Idx]);
    TeamFileEx *team2 = (TeamFileEx *)diy_resolve_team(baseEx->bracketScratch.teamOffsetTable[slot2Idx]);

    int16_t ctrl1 = (int16_t)(int8_t)team1->team.teamControls;
    int16_t ctrl2 = (int16_t)(int8_t)team2->team.teamControls;

    if (ctrl1 == ctrl2)
        return (uint16_t)ctrl1;
    if (ctrl2 == 1) /* TEAM_COMPUTER */
        return (uint16_t)ctrl1;
    if (ctrl1 == 1) /* TEAM_COMPUTER */
        return (uint16_t)ctrl2;
    return 2;
}

/* ========================================================================
 * Chunk 192 — PlayDIYLeagueMatchAndCacheResult, PlayDIYCupFixtureAndCacheResult
 * ======================================================================== */

/* Externs for Chunk 192 */
extern uint16_t _isCareer;
extern uint16_t _exitGameFlag;
extern uint16_t _gameCanceled;
extern uint8_t  _gameName[];
extern uint8_t  _gameRound;
extern uint16_t _gamePitchTypeOrSeason;
extern uint16_t _gameSeason;
extern uint16_t _gamePitchType;
extern uint16_t _team1GoalsFirstLeg;
extern uint16_t _team2GoalsFirstLeg;
extern int16_t  _extraTimeState;
extern int16_t  _penaltiesState;
extern uint16_t _secondLeg;
extern uint16_t _playing2ndGame;
extern uint16_t _isGameFriendly;
extern uint16_t _statsTeam1GoalsCopy;
extern uint16_t _statsTeam2GoalsCopy;
extern uint16_t _statsTeam1Goals;
extern uint16_t _statsTeam2Goals;
extern uint16_t _team1PenaltyGoals;
extern uint16_t _team2PenaltyGoals;

extern uint8_t *StringCopy(const uint8_t *src, uint8_t *dst);
/* InitializeInGameTeamsAndStartGame declared in game_init.h */

/* Helper: compute gameSeason from viewRandomPhase byte */
static uint16_t computeGameSeason(uint8_t phase) {
    uint8_t d0 = phase;
    if (d0 >= 0x60)
        d0 -= 0x60;
    return (uint16_t)((uint32_t)d0 / 8);
}

/* PlayDIYLeagueMatchAndCacheResult
 *
 * Plays a DIY league match: shows SetupPlayers menu, sets up game name/round,
 * game parameters, then calls InitializeInGameTeamsAndStartGame. Caches the
 * view result goals on success.
 *
 * Returns 0 on success (Z=1), nonzero on cancel (Z=0).
 * Caller checks Z flag via bridge.
 */
__attribute__((used, externally_visible))
uint16_t PlayDIYLeagueMatchAndCacheResult(TeamFileEx *team1, TeamFileEx *team2,
                                            int16_t allowSquadChanges, int16_t mode) {


    /* Call SetupPlayers: d1=diyCompetitionStart.matchData.league.leagueMaxSubstitutes, d2=substitutesCount */
    SetupPlayers(team1, team2, (int16_t)_diyCompetitionStart.matchData.league.leagueMaxSubstitutes,
                  _diyCompetitionStart.base.substitutesCount, allowSquadChanges, mode);

    if (_exitGameFlag != 0)
        return 1;

    /* Set isCareer if one team is careerTeam */
    _isCareer = 0;
    if (team1 == &_careerTeam || team2 == &_careerTeam)
        _isCareer = 1;

    /* Copy competition name to gameName */
    StringCopy((const uint8_t *)(uint8_t *)_diyCompetitionStart.base.competitionName, _gameName);
    _gameRound = 0;

    /* If hasGroups, build round string */
    if (_diyCompetitionStart.base.hasGroups != 0) {
        const char *roundStr = GetCupRoundString(
            (uint16_t)_diyCompetitionStart.base.menuState, (uint16_t)_diyCompetitionStart.base.matchPairsPerRound,
            (uint16_t)_diyCompetitionStart.base.roundIterator, (uint16_t)_diyCompetitionStart.base.numTeams, 0);
        StringCopy((const uint8_t *)roundStr, &_gameRound);
    }

    /* Set game parameters from competition */
    _gamePitchTypeOrSeason = _diyCompetitionStart.base.pitchTypeOrSeason;
    _gameSeason = computeGameSeason(_diyCompetitionStart.base.viewRandomPhase);
    _gamePitchType = _diyCompetitionStart.base.pitchType;
    _team1GoalsFirstLeg = 0;
    _team2GoalsFirstLeg = 0;
    _extraTimeState = 0;
    _penaltiesState = 0;
    _secondLeg = 0;
    _playing2ndGame = 0;
    _isGameFriendly = 0;

    /* d7 = word at offset 0x2C (compSlot|slotId) */
    /* Read (compSlot, slotId) word at +0x2C. Don't use PACK_BE_U16 here:
     * the word was written via *(uint16_t *)&compSlot = slot, so on
     * SDL LE the compSlot byte holds `slot` and slotId holds 0 (Amiga BE
     * is the reverse). Reading via *(uint16_t *) preserves the value
     * across hosts; PACK_BE_U16(compSlot, slotId) gives `slot << 8` on
     * SDL instead of `slot`. */
    int16_t d7val = (int16_t)*(uint16_t *)&_diyCompetitionStart.base.compSlot;

    /* d0 = (playEachTeam == 1) ? 0xFF : 0 */
    int16_t d0val = (_diyCompetitionStart.base.playEachTeam == 1) ? 0xFF : 0;

    InitializeInGameTeamsAndStartGame(d0val,
        (int16_t)_diyCompetitionStart.matchData.league.leagueMinSubstitutes, (int16_t)_diyCompetitionStart.matchData.league.leagueMaxSubstitutes,
        _diyCompetitionStart.base.substitutesCount, d7val,
        (TeamFile *)team1, (TeamFile *)team2);

    if (_gameCanceled != 0)
        return 1;

    /* Cache view result */
    _cachedViewResultTeam1Goals = _statsTeam1GoalsCopy;
    _cachedViewResultTeam2Goals = _statsTeam2GoalsCopy;

    _isCareer = 0;
    return 0;
}

/* PlayDIYCupFixtureAndCacheResult
 *
 * Plays a DIY cup fixture: shows SetupPlayers menu, builds game name/round
 * with replay/leg suffix, sets game parameters, then routes to one of three
 * match paths (first leg, second leg, auto/sim) depending on competition state.
 * Caches view result goals, extra time goals, and penalty scores on success.
 *
 * Returns 0 on success (Z=1), nonzero on cancel (Z=0).
 * Implicit params from caller: allowSquadChanges (d6), mode (d7).
 */
__attribute__((used, externally_visible))
uint16_t PlayDIYCupFixtureAndCacheResult(TeamFileEx *team1, TeamFileEx *team2,
                                           int16_t allowSquadChanges, int16_t mode) {
    /* d1 = diyCompetitionStart.pointsForAWin (word), d2 = substitutesCount → SetupPlayers */

    SetupPlayers(team1, team2, (int16_t)_diyCompetitionStart.pointsForAWin,
                  _diyCompetitionStart.base.substitutesCount, allowSquadChanges, mode);  /* 0x3C */

    if (_exitGameFlag != 0)
        return 1;

    /* Set isCareer if one team is careerTeam */
    _isCareer = 0;
    if (team1 == &_careerTeam || team2 == &_careerTeam)
        _isCareer = 1;

    /* a6 = diyCompetitionStart */
    DIYCompetitionEx *compEx = &_diyCompetitionStart;
    uint8_t *a6 = (uint8_t *)compEx;


    /* a5 = a6 + exitFlag * 2 — exitFlagVal indexes into the cup
     * roundLegs/roundExtraTime/roundPenalties arrays. */
    int16_t exitFlagVal = compEx->base.currentRoundIndex;
    uint8_t *a5 = a6 + exitFlagVal * 2;
    uint16_t cupRoundIdx = (uint16_t)exitFlagVal;

    /* --- String building section --- */
    int16_t d2; /* tracks d2 through string building for later caching */

    /* Copy competition name to gameName */
    StringCopy(a6 + 4, _gameName);

    /* Build game round string */
    uint8_t *strDst = (uint8_t *)&_gameRound;

    if (compEx->base.hasGroups != 0) {
        /* Groups path: use diyFileBufferCopy fields */
        DIYCompetition *bufCopyS = &_diyFileBufferCopy.header;
        uint16_t d0 = (uint16_t)bufCopyS->roundComplete;  /* 0x54 */
        uint16_t d1 = 0;
        d2 = bufCopyS->totalMatchesInRound;                       /* 0x52 */
        uint16_t d3 = (uint16_t)compEx->base.totalMatchesInRound;         /* 0x52 from main */
        d3 <<= 1;
        /* +0x15A = first slot record's _pad_00 (read as uint16). */
        uint16_t d4 = *(uint16_t *)_diyFileBufferCopy.slots->_pad_00;
        const char *roundStr = GetCupRoundString(d0, d1, (uint16_t)d2, d3, d4);
        strDst = StringCopy((const uint8_t *)roundStr, strDst);
    } else {
        /* Non-groups path */
        uint16_t d0 = (uint16_t)compEx->base.currentRoundIndex;
        uint16_t d1 = (uint16_t)compEx->base.numRounds;
        d2 = compEx->base.subRoundCounter;
        const char *roundStr = GetNextCupRoundString(d0, d1, (uint16_t)d2);
        strDst = StringCopy((const uint8_t *)roundStr, strDst);
    }

    /* Append replay/leg suffix to round string */
    uint16_t replayField = ((DIYCompetitionEx *)a6)->bracketScratch.groupSectionFlag;

    if (replayField != 0) {
        /* Replay suffix: rndStringTable[12+replay-1] for replay <= 3, else "REPLAY" */
        const uint8_t *suffixStr = _aReplay; /* "REPLAY" default */
        if (replayField <= 3) {
            suffixStr = (const uint8_t *)_rndStringTable[11 + replayField];
        }
        *strDst++ = ' ';
        strDst = StringCopy(suffixStr, strDst);
    } else {
        /* Check two-leg conditions */
        uint16_t field14A = compEx->matchData.cup.competitionFormat;
        uint16_t field14C = compEx->matchData.cup.roundFormat;
        if (field14A == 1) {
            *strDst++ = ' ';
            strDst = StringCopy(_a2ndLeg, strDst);
        } else if (field14C == 2) {
            *strDst++ = ' ';
            strDst = StringCopy(_a1stLeg, strDst);
        }
    }
    *strDst = 0; /* null terminate */
    /* --- End string building --- */

    /* Set game parameters from competition */
    _gamePitchTypeOrSeason = compEx->base.pitchTypeOrSeason;
    _gameSeason = computeGameSeason(compEx->base.viewRandomPhase);
    _gamePitchType = compEx->base.pitchType;
    _team1GoalsFirstLeg = 0;
    _team2GoalsFirstLeg = 0;
    _extraTimeState = 0;
    _penaltiesState = 0;
    _secondLeg = 0;
    _playing2ndGame = 0;
    _isGameFriendly = 0;

    /* Cache d2 (side effect from string building) into cachedViewResultTeam2Goals */
    _cachedViewResultTeam2Goals = (int16_t)d2;

    /* Common values for InitializeInGameTeamsAndStartGame */
    /* Read (compSlot, slotId) word at +0x2C. Don't use PACK_BE_U16 here:
     * the word was written via *(uint16_t *)&compSlot = slot, so on
     * SDL LE the compSlot byte holds `slot` and slotId holds 0 (Amiga BE
     * is the reverse). Reading via *(uint16_t *) preserves the value
     * across hosts; PACK_BE_U16(compSlot, slotId) gives `slot << 8` on
     * SDL instead of `slot`. */
    int16_t d7val = (int16_t)*(uint16_t *)&compEx->base.compSlot;

    /* Determine play path based on roundLegs[cupRoundIdx], replayField, competitionFormat */
    int16_t a5_66 = (int16_t)compEx->matchData.cup.roundLegs[cupRoundIdx];

    if (a5_66 == 0 || a5_66 == 1)
        goto path_C;
    if (replayField != 0)
        goto path_C;

    if (compEx->matchData.cup.competitionFormat != 0)
        goto path_B;

    /* === Path A: first leg (a5_66 > 1, replayField == 0, field14A == 0) === */
    {
        InitializeInGameTeamsAndStartGame(0,
            (int16_t)_diyCompetitionStart.minSubstitutes, (int16_t)_diyCompetitionStart.pointsForAWin,
            _diyCompetitionStart.base.substitutesCount, d7val,  /* 0x3C */
            (TeamFile *)team1, (TeamFile *)team2);
        if (_gameCanceled != 0)
            return 1;
        _cachedViewResultTeam1Goals = _statsTeam1GoalsCopy;
        _cachedViewResultTeam2Goals = _statsTeam2GoalsCopy;
        goto done;
    }

path_B: /* === Second leg === */
    {
        _secondLeg = 1;

        /* Extra time condition: roundExtraTime[cupRoundIdx] */
        int16_t a5_72 = (int16_t)compEx->matchData.cup.roundExtraTime[cupRoundIdx];
        if (a5_72 == 1 || (a5_72 > 1 && replayField != 0))
            _extraTimeState = 1;

        /* Penalties condition: roundPenalties[cupRoundIdx] */
        int16_t a5_7E = (int16_t)compEx->matchData.cup.roundPenalties[cupRoundIdx];
        if (a5_7E == 1 || (a5_7E > 1 && replayField != 0))
            _penaltiesState = 1;

        /* Load first-leg goals from BSS_00_2E0AE region (_bss_2E0AE, at
         * parent 0x14E). Host-native uint16 + byte-extract: see the
         * matching read in DIY_PlayCupMatchAndAdvance for why a
         * byte-pair load gives swapped scores on LE x86. */
        uint16_t matchIdx = compEx->matchData.cup.currentMatchIndex;
        uint16_t packedLeg1 = compEx->cupAggregateScores[matchIdx];
        _team1GoalsFirstLeg = (packedLeg1 >> 8) & 0xFF;
        _team2GoalsFirstLeg = packedLeg1 & 0xFF;

        /* playing2ndGame = playEachTeam */
        _playing2ndGame = (uint16_t)compEx->base.playEachTeam;

        /* Play the match */
        InitializeInGameTeamsAndStartGame(0,
            (int16_t)_diyCompetitionStart.minSubstitutes, (int16_t)_diyCompetitionStart.pointsForAWin,
            _diyCompetitionStart.base.substitutesCount, d7val,  /* 0x3C */
            (TeamFile *)team1, (TeamFile *)team2);
        if (_gameCanceled != 0)
            return 1;

        _cachedViewResultTeam1Goals = _statsTeam1GoalsCopy;
        _cachedViewResultTeam2Goals = _statsTeam2GoalsCopy;

        /* Cache extra time goals if extra time was actually played (state < 0) */
        if (_extraTimeState < 0) {
            _cachedExtraTimeTeam1Goals = _statsTeam1Goals - _statsTeam1GoalsCopy;
            _cachedExtraTimeTeam2Goals = _statsTeam2Goals - _statsTeam2GoalsCopy;
        }

        /* Cache penalty scores if penalties were actually played (state < 0) */
        if (_penaltiesState < 0) {
            _cachedPenaltyShootoutTeam1Score = _team1PenaltyGoals;
            _cachedPenaltyShootoutTeam2Score = _team2PenaltyGoals;
        }
        goto done;
    }

path_C: /* === Auto-play/sim path === */
    {
        /* Extra time condition: roundExtraTime[cupRoundIdx] */
        int16_t a5_72 = (int16_t)compEx->matchData.cup.roundExtraTime[cupRoundIdx];
        if (a5_72 == 1 || (a5_72 > 1 && replayField != 0))
            _extraTimeState = 1;

        /* Penalties condition: roundPenalties[cupRoundIdx] */
        int16_t a5_7E = (int16_t)compEx->matchData.cup.roundPenalties[cupRoundIdx];
        if (a5_7E == 1 || (a5_7E > 1 && replayField != 0))
            _penaltiesState = 1;

        /* seq d0: clr.w d0; tst.w cup.roundFormat; seq d0 → 0x00FF if roundFormat==0 */
        uint16_t field14C = compEx->matchData.cup.roundFormat;
        int16_t randomizePitch = (field14C == 0) ? 0xFF : 0;

        /* Play the match */
        InitializeInGameTeamsAndStartGame(randomizePitch,
            (int16_t)_diyCompetitionStart.minSubstitutes, (int16_t)_diyCompetitionStart.pointsForAWin,
            _diyCompetitionStart.base.substitutesCount, d7val,  /* 0x3C */
            (TeamFile *)team1, (TeamFile *)team2);
        if (_gameCanceled != 0)
            return 1;

        _cachedViewResultTeam1Goals = _statsTeam1GoalsCopy;
        _cachedViewResultTeam2Goals = _statsTeam2GoalsCopy;

        /* Cache extra time goals if extra time was actually played (state < 0) */
        if (_extraTimeState < 0) {
            _cachedExtraTimeTeam1Goals = _statsTeam1Goals - _statsTeam1GoalsCopy;
            _cachedExtraTimeTeam2Goals = _statsTeam2Goals - _statsTeam2GoalsCopy;
        }

        /* Cache penalty scores if penalties were actually played (state < 0) */
        if (_penaltiesState < 0) {
            _cachedPenaltyShootoutTeam1Score = _team1PenaltyGoals;
            _cachedPenaltyShootoutTeam2Score = _team2PenaltyGoals;
        }
        goto done;
    }

done:
    _isCareer = 0;
    return 0;
}

/* ========================================================================
 * Chunk 193 — DIY_PlayCupMatchAndAdvance, DIY_PlayOrSimulateLeagueFixture
 * ======================================================================== */

/* Externs for Chunk 193 */
extern uint16_t _careerMatchSimulatedFlag;
extern TeamFileEx *_diyCupLastMatchTeam1Ptr;
extern TeamFileEx *_diyCupLastMatchTeam2Ptr;
extern uint16_t _diyCupLastMatchScoreTeam1;
extern uint16_t _diyCupLastMatchScoreTeam2;

/* DIY_PlayCupMatchAndAdvance
 *
 * Orchestrates a complete DIY cup match: routes to play/sim path based on mode,
 * calls ProcessDIYKnockoutMatchResultAndCareerUpdates for result processing,
 * updates competition state (match results, goals, penalties, indices),
 * advances to next round when all matches complete, handles two-leg logic,
 * and updates career stats if applicable.
 *
 * Params: allowSquadChanges (d6 — implicit), mode (d7)
 * Returns 0 on success (Z=1), nonzero on cancel (Z=0).
 */
__attribute__((used, externally_visible))
uint16_t DIY_PlayCupMatchAndAdvance(int16_t allowSquadChanges, int16_t mode) {
#ifdef SWOS_SDL_BUILD
    extern int Expanded_OGWorld_ViewActive(void);
    if(Expanded_OGWorld_ViewActive()) {
        /* DEBUG WORLD is read-only; even a menu callback cannot simulate
         * on the disposable OG cup viewer scratch image. */
        fprintf(stderr,"[og-cup-view] BLOCK PLAY/RESULT IN READ ONLY MENU\n");
        return 1;
    }
#endif
#ifdef SWOS_SDL_BUILD
    /* Exact KO event/manager vs CPU owner is certified BEFORE the original
     * type1 writer; the same modal hook suspends/resumes the civil world.
     * Never run this on standalone DIY or a read-only viewer. */
    { extern int Expanded_OGWorld_BoliviaModalActive(void);
      extern int Expanded_OGWorld_BoliviaModalBefore(int);
      if(Expanded_OGWorld_BoliviaModalActive() &&
         !Expanded_OGWorld_BoliviaModalBefore(mode))return 1;
    }
#endif
    if (Expanded_MidseasonJoin_Active() && mode != 0) {
        mode=0;
        Expanded_MidseasonJoin_RecordForcedSimulation();
    }
    uint8_t *base = (uint8_t *)&_diyCompetitionStart;
    DIYCompetition *baseS = (DIYCompetition *)base;

#ifdef SWOS_DEBUG_AUTOSKIP
    {
        DIYCompetitionEx *bex = &_diyCompetitionStart;
        SWOS_AUTOSKIP_LOG("[bug4-cup] PlayCupMatch ENTER compId=0x%04X "
                          "roundIdx=%d/%d matchIdx=%d/%d roundFormat=%d "
                          "competitionFormat=%d roundComplete=%d "
                          "competitionFinished=%d careerTeamInvolved=%d mode=%d",
                          (unsigned)*(uint16_t *)&baseS->compSlot,
                          (int)baseS->currentRoundIndex, (int)baseS->numRounds,
                          (int)bex->matchData.cup.currentMatchIndex,
                          (int)baseS->totalMatchesInRound,
                          (int)bex->matchData.cup.roundFormat,
                          (int)bex->matchData.cup.competitionFormat,
                          (int)baseS->roundComplete,
                          (int)baseS->competitionFinished,
                          (int)baseS->careerTeamInvolved,
                          (int)mode);
    }
#endif

#ifdef SWOS_SDL_BUILD
    /* A local career cup MUST use the same civil/resident contract as
     * unemployed progression. Resident OG cup ticks remain OG-owned.
     * Leave legacy manual FINISH SEASON untouched in this phase. */
    if(_gameType==4 && !_seasonUpdateInProgress &&
       !Expanded_OGWorld_IsSimulating() &&
       !Expanded_CompetitionCoordinator_PreflightFixture("LOCAL_CUP"))
        return 1;
#endif
    /* Set progressFieldA = 1 */
    baseS->matchStarted = 1;  /* 0x44 */

    DIY_SyncProgressToDiyFileBufferCopy();

    /* Get current match team slot indices → team pointers via
     * bracketScratch.teamOffsetTable[slotIdx]. */
    int16_t slot1Idx, slot2Idx;
    getCurrentMatchTeamSlotIndices(&slot1Idx, &slot2Idx);

    DIYCompetitionEx *baseExForSlot = &_diyCompetitionStart;
    TeamFileEx *team1 = (TeamFileEx *)diy_resolve_team(baseExForSlot->bracketScratch.teamOffsetTable[slot1Idx]);
    TeamFileEx *team2 = (TeamFileEx *)diy_resolve_team(baseExForSlot->bracketScratch.teamOffsetTable[slot2Idx]);

    /* Route match based on mode */
    if (mode == 0) {
        /* Sim path: check if any team is human/coach (teamControls == 2 or 3).
         *
         * DEVIATION FROM ASM: skip SetupPlayers entirely during a season
         * transition (seasonUpdateInProgress != 0). The asm `SetupPlayers`
         * has no such guard and would show playMatchMenu here — but on the
         * Amiga the team data loaded for non-player cups via
         * Career_AutoAdvanceCupCompetitionFromRecord apparently has
         * teamControls == TEAM_COMPUTER for every slot, so this branch is
         * never taken. On our C build the player's careerTeam (with
         * teamControls=2 or 3) lingers in selTeamsPtr from the previous
         * competition's load, so the auto-advance trips SetupPlayers and
         * the season-transition chain stalls on playMatchMenu. Suppressing
         * the menu here matches the observable Amiga behaviour and lets
         * the cup/league result chain auto-skip uninterrupted. */
        uint8_t ctrl1 = *((uint8_t *)team1 + 4); /* teamControls byte */
        uint8_t ctrl2 = *((uint8_t *)team2 + 4);
        if ((ctrl1 == 2 || ctrl2 == 2 || ctrl1 == 3 || ctrl2 == 3) &&
            _seasonUpdateInProgress == 0 &&
            _careerAutoAdvanceInProgress == 0 &&
            !Expanded_MidseasonJoin_Active()
#ifdef SWOS_SDL_BUILD
            && !Expanded_OGWorld_IsSimulating()
            /* Explicit hired Copa SIMULATE MATCH must never open the
             * player-coach manual lineup before OG produces a score. */
            && !Expanded_OGWorld_BoliviaManagerAutoSim()
#endif
            ) {
            /* At least one human/coach team — show SetupPlayers with no squad changes.
             * careerAutoAdvanceInProgress guard added for the same reason as the
             * matching deviation in DIY_PlayOrSimulateLeagueFixture: a stale ctrl=2
             * in selTeamsPtr from a previous interactive load would otherwise stall
             * Career_PostMatchUpdate's auto-advance on a playMatchMenu for a cup
             * the user isn't even participating in. */
            SetupPlayers(team1, team2, (int16_t)_diyCompetitionStart.pointsForAWin,
                          baseS->substitutesCount, 0, 0);  /* 0x3C */
            if (_exitGameFlag != 0)
                return 1;
        }
        /* Play sim match */
        InitInGameTeams_WithMatchParam(team1, team2);
    } else if (mode == 1) {
        if (PlayDIYCupFixtureAndCacheResult(team1, team2, allowSquadChanges, 0) != 0)
            return 1;
    } else if (mode == 3) {
        if (PlayDIYCupFixtureAndCacheResult(team1, team2, allowSquadChanges, 1) != 0)
            return 1;
    } else {
        /* mode==2: the interactive "MATCH" button (DIYCupOnSelect3). Force
         * allowSquadChanges=1, exactly mirroring the league sibling
         * DIY_PlayOrSimulateLeagueFixture selector==2 (which does move.w #1,d6).
         *
         * The asm cup path (loc_12A630 fall-through) relies on an INHERITED d6
         * here — unlike the league MATCH path it has NO explicit `move.w #1,d6` —
         * and that register happened to be 1 in context. The C port can't inherit
         * a register, so DIYCupOnSelectCommonC passes _diyTournamentType instead.
         * That is 1 for a career (career KO MATCH was correct) but 0 for a
         * standalone/preset competition, so a preset World Cup KO match wrongly
         * showed the green "VIEW RESULT" button instead of a playable
         * "PLAY/VIEW MATCH". Group-stage matches were unaffected because their
         * league selector==2 already forces 1. (Bug reported 2026-07-10: preset
         * WC group stage OK, KO stage "VIEW RESULT".)
         *
         * mode 0/1/3 (RESULT / VIEW MATCH / VIEW HIGHLIGHTS) keep the passed
         * value, matching their league siblings which also inherit d6. */
        if (PlayDIYCupFixtureAndCacheResult(team1, team2, 1, 0) != 0)
            return 1;
    }

    /* === Post-match processing === */

    /* Load first-leg goals (d5/d6) if two-leg enabled.
     *
     * two_leg_path rotates first-leg packedGoals into _bss_2E0AE via a
     * host-native read + ror#8 + host-native write. On LE x86 the
     * physical byte layout of the stored value is therefore inverted vs
     * the Amiga BE layout, so the Amiga's byte-pair load (byte0/byte1)
     * returns the scores swapped for the second-leg perspective. Read
     * host-native and split high/low byte instead — that yields the
     * same logical value on either endian. */
    uint16_t firstLeg1 = 0, firstLeg2 = 0;
    DIYCompetitionEx *baseEx = (DIYCompetitionEx *)base;
    if (baseEx->matchData.cup.competitionFormat != 0) {
        uint16_t mIdx = baseEx->matchData.cup.currentMatchIndex;
        uint16_t packed = baseEx->cupAggregateScores[mIdx];
        firstLeg1 = (packed >> 8) & 0xFF;
        firstLeg2 = packed & 0xFF;
    }

    /* Process knockout match result → d4/d5/d6/d7 */
    uint16_t packedGoals, packedAggregate, packedPenalty, resultFlags;
    ProcessDIYKnockoutMatchResultAndCareerUpdates(team1, team2, firstLeg1, firstLeg2,
        &packedGoals, &packedAggregate, &packedPenalty, &resultFlags);

    /* Asm returns team ptrs in a1/a2 and scores in d1/d2 for caller
     * (DIYCupOnSelectCommon stores them into diyCupLastMatch* globals).
     * Since C doesn't preserve register side effects, store them here. */
    _diyCupLastMatchTeam1Ptr = team1;
    _diyCupLastMatchTeam2Ptr = team2;
    _diyCupLastMatchScoreTeam1 = packedGoals >> 8;
    _diyCupLastMatchScoreTeam2 = packedGoals & 0xFF;

    uint8_t *a3 = base;
    DIYCompetitionEx *a3Ex = baseEx;

    /* Store result flags byte in cupRoundResults[matchIndex] */
    uint16_t matchIdx = a3Ex->matchData.cup.currentMatchIndex;
    a3Ex->matchData.cup.cupRoundResults[matchIdx] = (uint8_t)resultFlags;

    /* Store packed goals at cupRoundResults+0x40 + matchIndex*2 (score region) */
    uint16_t mIdx2 = matchIdx * 2;
    *(uint16_t *)&a3Ex->matchData.cup.cupRoundResults[0x40 + mIdx2] = packedGoals;

    /* If competitionFormat == 0, store aggregate at +0x14E (BSS_00_2E0AE)
     * + matchIndex*2 — second-leg aggregate score buffer. */
    if (a3Ex->matchData.cup.competitionFormat == 0) {
        a3Ex->cupAggregateScores[matchIdx] = packedAggregate;
    }

    /* Store penalty at +0x1CE + matchIndex*2 — uses
     * leagueSectionState.phaseStartMonths memory as a penalty score
     * buffer (this region is repurposed depending on competition mode). */
    *(uint16_t *)&a3Ex->leagueSectionState.phaseStartMonths[mIdx2] = packedPenalty;

#ifdef SWOS_SDL_BUILD
    /* Cup bracket remains OG-authored. Persist the REAL completed result
     * into the same world clock/save, before the round changes its phase. */
    /* This DIY finalization is shared with the standalone/preset modes.
     * Its SWOS bracket, replay and match logic must remain unchanged.
     * Only CAREER (gameType=4) may publish outcomes into the Living World
     * career journal: the auto-advance flag alone is NOT a mode guard. */
    /* The resident native OG cup already owns this result. The old
     * capacity-limited legacy cup journal is not a valid second authority,
     * especially across 70 career years or repeated competition IDs.
     * Complete save/history of resident states remains a separate task. */
    extern uint16_t Expanded_OGWorld_CurrentCupYear(void);
    if (_gameType == 4 && !EXPANDED_WORLD_OG_ONLY &&
        !Expanded_OGWorld_CurrentCupYear() &&
        ExpandedWorldLive_Clubs()) {
        extern uint16_t _currentSeasonShowing;
        const uint16_t home=(uint16_t)(
            ((uint16_t)team1->team.countryNumber<<8)|team1->team.teamOrdinal);
        const uint16_t away=(uint16_t)(
            ((uint16_t)team2->team.countryNumber<<8)|team2->team.teamOrdinal);
        if(!ExpandedWorldLive_RecordNativeCupMatch(
                 (uint16_t)(World_FirstYear()+_currentSeasonShowing),
                 (const char *)baseS->competitionName,
                 baseS->compSlot,baseS->viewRandomPhase,
                 (uint8_t)baseS->currentRoundIndex,(uint8_t)matchIdx,
                 (uint8_t)(
                     ((unsigned)a3Ex->matchData.cup.competitionFormat&3u) |
                     (((unsigned)a3Ex->bracketScratch.groupSectionFlag&7u)<<2)),
                 home,away,
                 (uint8_t)(packedGoals>>8),(uint8_t)packedGoals,
                 (uint8_t)resultFlags))
            fprintf(stderr,"[living-world] OG cup result not recorded\n");
    }
#endif

#ifdef SWOS_SDL_BUILD
    /* Record the final OG cup score before the bracket changes its
     * round/match cursor. No second writer or simulated result. */
    if(_gameType==4) {
        const uint8_t leg=(uint8_t)(
            (((unsigned)baseS->currentRoundIndex&31u)<<3) |
             ((unsigned)a3Ex->matchData.cup.competitionFormat&7u));
        const int witnessed=Expanded_OGWorld_ObserveFixture(
            1,team1,team2,baseEx,
            (uint16_t)(packedGoals>>8),(uint16_t)(packedGoals&255u),
            (uint16_t)a3Ex->bracketScratch.matchCount,
            baseS->viewRandomPhase,leg);
        /* A human career cup score was already produced by ORIGINAL OG.
         * Missing witness is a SAVE/REPLAY integrity failure. CPU-only
         * local cups may not have a manager-bound identity, so never
         * misclassify those unsupported contexts as manager matches. */
        if(!witnessed && !_seasonUpdateInProgress &&
           !Expanded_OGWorld_IsSimulating() &&
           _selTeamNumber!=0xffffu &&
           (PACK_BE_U16(team1->team.countryNumber,
                        team1->team.teamOrdinal)==_selTeamNumber ||
            PACK_BE_U16(team2->team.countryNumber,
                        team2->team.teamOrdinal)==_selTeamNumber))
            Expanded_CompetitionCoordinator_ReportFixtureFault(
                "LOCAL_MANAGER_CUP_WITNESS_REJECTED");
    }
#endif

    /* Increment match counter */
    a3Ex->bracketScratch.matchCount += 1;

    /* Check if career team was in this match */
    if (team1 == &_careerTeam || team2 == &_careerTeam) {
        baseS->careerTeamInvolved = 1;  /* 0x46 */
        _careerMatchSimulatedFlag = 1;
    }

    DIY_SyncProgressToDiyFileBufferCopy();

    /* Advance match index */
    a3Ex->matchData.cup.currentMatchIndex += 1;
    baseS->roundComplete = 0;  /* 0x54: clear currentRound flag */

    uint16_t newMatchIdx = a3Ex->matchData.cup.currentMatchIndex;
    uint16_t totalRounds = (uint16_t)baseS->totalMatchesInRound;  /* 0x52 */

    if (newMatchIdx == totalRounds) {
        /* All matches in this round completed */
        baseS->roundComplete = 1;  /* 0x54 */
        a3Ex->matchData.cup.currentMatchIndex = 0;

        /* Update viewRandomPhase for next round from month table */
        uint8_t *monthTable = a3Ex->bracketScratch.progTable;
        uint16_t curMonthIdx = a3Ex->bracketScratch.curMonthIdx;
        uint16_t totalMonths = a3Ex->bracketScratch.totalMatches;
        if (curMonthIdx + 1 != totalMonths) {
            baseS->viewRandomPhase = monthTable[curMonthIdx + 1];  /* 0x2F */
            _viewRandomPhase = baseS->viewRandomPhase;
        }
    }

    /* Career stat updates if applicable */
    if (_careerLoadedFlag == 0 && (_gameType == 4 || _gameType == 3)) {
        Career_UpdateStatsAfterMatch(team1, team2,
            1, packedGoals, packedAggregate, packedPenalty, resultFlags);
    }

#ifdef SWOS_DEBUG_AUTOSKIP
    {
        int careerInvolved = (team1 == &_careerTeam || team2 == &_careerTeam);
        SWOS_AUTOSKIP_LOG("[bug4-cup]   PlayCupMatch played compId=0x%04X "
                          "newMatchIdx=%d roundComplete=%d competitionFinished=%d "
                          "packedGoals=0x%04X flags=0x%02X careerInvolved=%d",
                          (unsigned)*(uint16_t *)&baseS->compSlot,
                          (int)newMatchIdx, (int)baseS->roundComplete,
                          (int)baseS->competitionFinished,
                          (unsigned)packedGoals, (unsigned)(resultFlags & 0xFF),
                          careerInvolved);
    }
#endif

    /* Check if round is complete */
    if (baseS->roundComplete == 0)  /* 0x54 */
        return 0;

    /* Two-leg check: if 2-leg format and first leg wasn't played yet, stop */
    if (a3Ex->matchData.cup.roundFormat == 2) {
        if (a3Ex->matchData.cup.competitionFormat != 1)
            return 0;
    }

    /* Round complete — determine next action.
     *
     * ASM-FAITHFUL (SWOS2.s loc_12A7A2):
     *      tst.w  $48(a3)      ; hasGroups
     *      bne.s  loc_12A7E0   ; grouped tournament -> ALWAYS finalise the stage
     *      move.w $58(a3),d0   ; currentRoundIndex
     *      addq.w #1,d0
     *      cmp.w  $5A(a3),d0   ; numRounds
     *      beq.s  loc_12A7E0
     *
     * For a GROUPED tournament (Copa Libertadores, World Cup) every knockout
     * stage is its OWN competition slot in diyFileBufferCopy — SECOND ROUND, QF,
     * SF, FINAL are slots 1..4. `competitionFinished` there does NOT mean "the
     * trophy is decided", it means "this SLOT's stage is over"; the slot
     * machinery is what carries the bracket forward:
     *   - preset/interactive: DIYCupOnSelectCommonC leaves menuState=5 for a
     *     finished non-last stage (hasGroups==1) -> NEXT ROUND ->
     *     DIY_EditCompetitionSlot -> DIY_AdvanceToNextCompetitionSlot
     *   - career: Career_UpdateHybridCompetitionProgressAndMaybeAdvanceSlot
     *     calls DIY_AdvanceToNextCompetitionSlot on competitionFinished != 0
     * The "trophy is decided" test is the one INSIDE the finalise block below
     * (diyFileBufferCopy.roundComplete + 1 == totalMatchesInRound, i.e. last
     * slot), which is why the stage-level finalise is safe.
     *
     * A slot's `numRounds` is log2(numTeams) (DIY_InitCupBracketState), so the
     * 16-team SECOND ROUND slot reports numRounds=4 even though it only plays
     * ONE round. fc6fe83 dropped the hasGroups short-circuit and let that count
     * gate the finalise, so a grouped stage never set competitionFinished and
     * the bracket advanced INSIDE slot 1 instead of moving to slot 2:
     *   - career: the slot never advanced, so DIY_RecordCupBracketProgress
     *     (keyed on diyFileBufferCopy.roundComplete, still 1) rewrote the
     *     SECOND ROUND keycache entry with the QUARTER-FINAL pairings — the
     *     tester's "R2 rows show the QF opponent, results vanish, COMPETITION
     *     INFO lists the QF ties under a SECOND ROUND header", and the
     *     competition then stopped progressing.
     *   - the preset symptom fc6fe83 was chasing ("no NEXT ROUND after R16")
     *     was really the inverted hasGroups test in DIYCupOnSelectCommonC,
     *     root-caused and fixed 3 days later in 46322c5. */
    if (baseS->hasGroups != 0)  /* 0x48 */
        goto final_or_groups;   /* grouped tournament -> finalise this stage */

    /* Non-grouped cup: more bracket rounds remain? */
    {
        uint16_t curExit = (uint16_t)baseS->currentRoundIndex;  /* 0x58 */
        if (curExit + 1 != (uint16_t)baseS->numRounds) {  /* 0x5A */
            /* More rounds: recount, check unselected, shuffle */
            DIY_RecountMissingTeamsInTeamGrid();
            DIY_CountUnselectedTeams();
            if (a3Ex->bracketScratch.groupSectionFlag == 0)
                DIY_ShuffleTeamOrderList();
            return 0;
        }
    }

final_or_groups:
    /* Final round or group-stage completion handler */
    DIY_RecountMissingTeamsInTeamGrid();
    if (DIY_CountUnselectedTeams() != 0)
        return 0;

#ifdef SWOS_DEBUG_AUTOSKIP
    SWOS_AUTOSKIP_LOG("[bug4-cup]   PlayCupMatch SETS competitionFinished=1 "
                      "compId=0x%04X currentRoundIdx=%d/numRounds=%d hasGroups=%d",
                      (unsigned)*(uint16_t *)&baseS->compSlot,
                      (int)baseS->currentRoundIndex, (int)baseS->numRounds,
                      (int)baseS->hasGroups);
#endif
    /* All teams accounted for — competition/stage finished */
    baseS->competitionFinished = 1;  /* 0x56 */

    if (baseS->hasGroups != 0) {  /* 0x48 */
        /* Has groups: check if this groups stage is done */
        DIYCompetition *bufCopyS2 = &_diyFileBufferCopy.header;
        uint16_t bufCopyCurRound = (uint16_t)bufCopyS2->roundComplete;   /* 0x54 */
        uint16_t bufCopyTotalRounds = (uint16_t)bufCopyS2->totalMatchesInRound; /* 0x52 */
        if (bufCopyCurRound + 1 != bufCopyTotalRounds)
            return 0; /* groups stage not done yet */
    }

    /* Determine competition winner from grid bracket */
    {
        int8_t slotIdx = (int8_t)a3Ex->teamGridPairings[0];  /* first grid slot */
        if (a3Ex->matchData.cup.cupRoundResults[0] & 0x01)
            slotIdx = (int8_t)a3Ex->teamGridPairings[1]; /* second grid slot */
        int16_t slotWord = (int16_t)slotIdx;
        /* cupTeamIds is BE-packed (295c9f3) — read the winner's id
         * with BE_READ_U16 so resultCode holds the packed value
         * downstream comparisons expect. */
        baseS->resultCode = (int16_t)BE_READ_U16(&a3Ex->cupTeamIds[slotWord]);
#ifdef SWOS_SDL_BUILD
        /* Same career-only guard for the champion. Standalone DIY cups
         * continue through their original SWOS code, without journal I/O. */
        if (_gameType==4 && !EXPANDED_WORLD_OG_ONLY &&
            ExpandedWorldLive_Clubs()) {
            extern uint16_t _currentSeasonShowing;
            if(!ExpandedWorldLive_RecordNativeCupChampion(
                   (uint16_t)(World_FirstYear()+_currentSeasonShowing),
                   (const char *)baseS->competitionName,baseS->compSlot,
                   baseS->viewRandomPhase,(uint16_t)baseS->resultCode))
                fprintf(stderr,"[living-world] native OG cup winner not journaled "
                       "slot=%u season=%u\n",
                       (unsigned)baseS->compSlot,
                       (unsigned)(World_FirstYear()+_currentSeasonShowing));
        }
#endif
    }

    return 0;
}

/* DIY_PlayOrSimulateLeagueFixture
 *
 * Orchestrates a complete DIY league match: routes to play/sim path based on
 * selector, calls ProcessDIYLeagueMatchResultAndCareerUpdates, advances league
 * progress, updates league table (wins/draws/losses/goals/points), sorts
 * standings, and processes promotions/relegations.
 *
 * Params: allowSquadChanges (d6 — implicit), selector (d7)
 * Returns 0 on success (Z=1), nonzero on cancel (Z=0).
 */
__attribute__((used, externally_visible))
uint16_t DIY_PlayOrSimulateLeagueFixture(int16_t allowSquadChanges, int16_t selector) {
#ifdef SWOS_SDL_BUILD
    /* The original OG tournament menu remains responsible for MATCH,
     * RESULT and CPU callbacks. The one resident Copa session stamps
     * this fixture's civil date and verifies the witness before write. */
    extern int Expanded_OGWorld_BoliviaModalActive(void);
    extern int Expanded_OGWorld_BoliviaModalBefore(int);
    if(Expanded_OGWorld_BoliviaModalActive() &&
       !Expanded_OGWorld_BoliviaModalBefore(selector))return 1;
#endif
    if (Expanded_MidseasonJoin_Active() && selector != 0) {
        selector=0;
        Expanded_MidseasonJoin_RecordForcedSimulation();
    }
    DIYCompetitionEx *baseEx = &_diyCompetitionStart;
    uint8_t *base = (uint8_t *)baseEx;
#ifdef SWOS_SDL_BUILD
    /* Guard the direct fixture entry as well as auto-advance. A finished,
     * reconciled resident season has no legal extra fixture to resolve,
     * play, journal, or commit (including a same-team phantom fixture). */
    if(_gameType==4 && Expanded_OGWorld_ManagerLeagueFinished(baseEx)) {
        /* The native league already owns its final score. A rejected
         * extra match is NOT a replayable menu action: mark the OG DIY
         * screen complete so it exposes EXIT/FINISH instead of retaining
         * the stale active MATCH/RESULT button. Log once per club/season,
         * not 161k times in a hot loop. */
        static uint16_t lastClub=0xffffu,lastYear=0xffffu;
        extern uint16_t _selTeamNumber;
        extern uint16_t Expanded_OGWorld_SaveYear(void);
        const uint16_t year=Expanded_OGWorld_SaveYear();
        _diyAllMatchesPlayed=1;
        if(lastClub!=_selTeamNumber || lastYear!=year) {
            lastClub=_selTeamNumber;lastYear=year;
            fprintf(stderr,"[og-manager-bridge] EXTRA_FIXTURE_BLOCKED_ONCE "
                           "club=%04x year=%u played=%u "
                           "exit=FINISH_SEASON no-replay=1\n",
                    (unsigned)_selTeamNumber,(unsigned)year,
                    (unsigned)baseEx->matchesPlayedCount);
        }
        return 1;
    }
#endif

#ifdef SWOS_SDL_BUILD
    /* Local career manager + CPU league fixtures share one preflight:
     * never mutate OG while civil/native state needs CAR recovery. */
    if(_gameType==4 && !_seasonUpdateInProgress &&
       !Expanded_OGWorld_IsSimulating() &&
       !Expanded_CompetitionCoordinator_PreflightFixture("LOCAL_LEAGUE"))
        return 1;
#endif
#ifdef SWOS_SDL_BUILD
    /* Verify resident league identity and history BEFORE matchStarted,
     * cache writes or dereferencing native fixture team pointers. */
    if(_gameType==4 && !Expanded_OGWorld_PreflightLocalLeague(baseEx))
        return 1;
#endif
    /* Set progressFieldA = 1 */
    baseEx->base.matchStarted = 1;  /* 0x44 */

    DIY_SyncProgressToDiyFileBufferCopy();

    /* Get current fixture team comp pointers */
    DIY_GetCurrentFixtureTeamPtrs();
    uint8_t *compPtr1 = _fixtureTeam1CompPtr;
    uint8_t *compPtr2 = _fixtureTeam2CompPtr;

    /* Build team file pointers from DIYTeamStats teamSelOffset (Amiga +0x2B4, now DIY_STANDINGS_OFFSET).
     * teamSelOffset is a SIGNED byte-offset into selTeamsPtr — positive
     * values index forward (other teams), negative values index back
     * (careerTeam lives below selTeamsPtr in memory). */
    int32_t teamSelOff1 = (int32_t)((DIYTeamStats *)(compPtr1 + DIY_STANDINGS_OFFSET))->teamSelOffset;
    int32_t teamSelOff2 = (int32_t)((DIYTeamStats *)(compPtr2 + DIY_STANDINGS_OFFSET))->teamSelOffset;
#ifdef SWOS_SDL_BUILD
    /* The field is a team INDEX, not a 684-byte offset (see the
     * implemented CAREERTEAM_STEP4_REWORK). No human club exists while
     * advancing the resident world: valid IDs are 0..count-1 only. */
    extern int Expanded_OGWorld_IsSimulating(void);
    extern void Expanded_OGWorld_InvalidFixture(int32_t,int32_t,uint16_t);
    extern uint16_t _numSelectedTeams;
    /* During the sole resident Copa manager match, the original DIY
     * resolver deliberately uses -1 for _careerTeam. CPU fixtures remain
     * strictly index-only; allow precisely one transient -1 identity. */
    extern int Expanded_OGWorld_BoliviaManagerInteractive(void);
    const int copaManager=Expanded_OGWorld_BoliviaManagerInteractive();
    if(Expanded_OGWorld_IsSimulating() &&
       !BoliviaManagerFixture_ValidOffsets(teamSelOff1,teamSelOff2,
                                           _numSelectedTeams,copaManager)) {
        Expanded_OGWorld_InvalidFixture(teamSelOff1,teamSelOff2,
                                         _numSelectedTeams);
        return 1;
    }
#endif
    TeamFileEx *team1 = (TeamFileEx *)diy_resolve_team(teamSelOff1);
    TeamFileEx *team2 = (TeamFileEx *)diy_resolve_team(teamSelOff2);

    /* [bug23-fix] Log fixture details when both sides resolve to the
     * same TeamFileEx — that's how the qualifier auto-play loop got
     * into VerifyTeamLoaded(0) on NATIONAL.CAR. Capture which row in
     * the standings table the duplicate came from + the current
     * fixture index so we can trace back to the broken bracket bytes. */
    if (team1 == team2) {
        DIYCompetitionEx *bx = &_diyCompetitionStart;
    
        uint8_t *cb = (uint8_t *)bx;
        SWOS_DBG("[bug23-fix] duplicate team fixture: "
                        "compPtr1=%p compPtr2=%p teamSelOff1=%d teamSelOff2=%d "
                        "team1=team2=%p selTeamsPtr=%p "
                        "leagueCurrentSlot=%u matchesPlayedCount=%u "
                        "roundComplete=%u currentRoundIndex=%d "
                        "numTeams=%d compType=%u\n",
                (void *)compPtr1, (void *)compPtr2,
                (int)teamSelOff1, (int)teamSelOff2,
                (void *)team1, (void *)&_selTeamsPtr,
                (unsigned)bx->leagueCurrentSlot,
                (unsigned)bx->matchesPlayedCount,
                (unsigned)bx->base.roundComplete,
                (int)bx->base.currentRoundIndex,
                (int)bx->base.numTeams, (unsigned)bx->base.competitionType);
        /* Dump first fixture row from each likely fixture-list offset.
         * The fixture-team-pair table on a league lives somewhere we
         * haven't fully nailed down — show 32 bytes from the row that
         * compPtr1 points into so we can see what byte-pair generated
         * the offsets. */
        const uint8_t *r1 = compPtr1;
        SWOS_DBG("[bug23-fix]   compPtr1 row[0..31]:");
        for (int i = 0; i < 32; i++) SWOS_DBG(" %02X", r1[i]);
        SWOS_DBG("\n");
        SWOS_DBG_FLUSH();
    }

    /* Safety guard ONLY for auto-advance paths. If either teamSelOffset
     * offset is genuinely out of range for selTeamsPtr during
     * careerAutoAdvanceInProgress / seasonUpdateInProgress, the
     * standings table (diyCompetitionStart's leagueStandings field) is garbage
     * (uninit competition context for a slot the user isn't really in).
     *
     * The previous unsigned `>= maxOff` test misclassified legitimate
     * negative offsets (careerTeam, e.g. -42288 = 0xFFFF5AD0) as
     * corruption — the bail then prevented the player's competitions
     * from auto-advancing and froze the post-sack chairman-memo flow
     * (Playaveli's first-season AC Milan repro). Use a sign-aware
     * range that still catches the 17 MB-class positive corruption but
     * accepts plausible negative careerTeam offsets up to ~1 MB
     * backward.
     *
     * On bail we must:
     *   1. NOT dereference the garbage TeamFileEx pointer.
     *   2. Force the caller's `while (leagueCurrentSlot == 0)` loop in
     *      `Career_AutoAdvanceLeagueFixtures` to exit — otherwise it
     *      re-calls us forever.
     *   3. Log only on the first bail per process (a static flag);
     *      the auto-advance can call us hundreds of times per match
     *      and we don't want to overrun the log writer.
     *
     * IMPORTANT: do NOT apply this guard during interactive play —
     * bailing silently there makes the MATCH / VIEW RESULT buttons
     * appear dead. */
    extern uint16_t _numSelectedTeams;
    if (_careerAutoAdvanceInProgress != 0 || _seasonUpdateInProgress != 0) {
        int32_t maxPositive = (int32_t)_numSelectedTeams * (int32_t)sizeof(TeamFileEx);
        const int32_t maxNegative = -1 * 1024 * 1024;
        if (teamSelOff1 > maxPositive || teamSelOff1 < maxNegative ||
            teamSelOff2 > maxPositive || teamSelOff2 < maxNegative) {
#ifdef SWOS_DEBUG_AUTOSKIP
            static int s_bug1_bail_logged = 0;
            if (!s_bug1_bail_logged) {
                s_bug1_bail_logged = 1;
                SWOS_AUTOSKIP_LOG("[bug1] PlayOrSimLeague: bail (first occurrence) — "
                                  "bogus teamSelOffset (team1off=%d team2off=%d maxPositive=%d "
                                  "numSelTeams=%u careerAutoAdv=%u seasonUpd=%u selector=%d)",
                                  (int)teamSelOff1, (int)teamSelOff2,
                                  (int)maxPositive, (unsigned)_numSelectedTeams,
                                  (unsigned)_careerAutoAdvanceInProgress,
                                  (unsigned)_seasonUpdateInProgress,
                                  (int)selector);
            }
#endif
            /* Force the outer auto-advance loop to exit instead of
             * retrying the same bogus fixture. Setting
             * leagueCurrentSlot != 0 makes
             * `while (leagueCurrentSlot == 0)` in
             * Career_AutoAdvanceLeagueFixtures break. */
            baseEx->leagueCurrentSlot = 1;
            return 1;
        }
    }

    /* Route match based on selector */
    if (selector == 0) {
        /* Sim path: check if any team is human/coach (teamControls == 2 or 3).
         *
         * DEVIATION FROM ASM: skip SetupPlayers during seasonUpdateInProgress
         * AND during careerAutoAdvanceInProgress. The asm has NO guard here
         * because it relies on the team data feeding into the auto-advance
         * always having teamControls=1 (computer-only) — both
         * `Career_PostMatchUpdate` and the season-transition path
         * temporarily set careerTeam.teamControls=1 around their
         * auto-advance calls. On our SDL build the player's team can still
         * land in selTeamsPtr with teamControls=2 from a previous
         * interactive load (preset competition / DIY), and the auto-advance
         * pulls that ctrl=2 in, tripping SetupPlayers and stalling the
         * career post-match flow on a playMatchMenu the user can't exit
         * (team1==team2 because the fixture being auto-advanced is for a
         * competition the user isn't even in — Spanish Cup in the
         * tester's repro). Both guards collapse the menu pop-up to its
         * intended Amiga behaviour: "auto-advance is silent". */
        uint8_t ctrl1 = *((uint8_t *)team1 + 4);
        uint8_t ctrl2 = *((uint8_t *)team2 + 4);
        if ((ctrl1 == 2 || ctrl2 == 2 || ctrl1 == 3 || ctrl2 == 3) &&
            _seasonUpdateInProgress == 0 &&
            _careerAutoAdvanceInProgress == 0 &&
            !Expanded_MidseasonJoin_Active()
#ifdef SWOS_SDL_BUILD
            && !Expanded_OGWorld_BoliviaManagerAutoSim()
#endif
            ) {
            /* Only this original interactive career league RESULT prompt
             * may prepare the manager's OWN lineup. No alternate result,
             * simulator or cup routing; never enable world/CPU auto paths. */
#ifdef SWOS_SDL_BUILD
            extern uint16_t _selTeamNumber;
            extern void Expanded_CareerNativeOGResultPromptSet(int);
            const int managerPrompt=_gameType==4 &&
                !Expanded_OGWorld_IsSimulating() &&
                !_seasonUpdateInProgress && !_careerAutoAdvanceInProgress &&
                !Expanded_MidseasonJoin_Active() &&
                ((PACK_BE_U16(team1->team.countryNumber,
                             team1->team.teamOrdinal)==_selTeamNumber &&
                  (ctrl1==2 || ctrl1==3)) ||
                 (PACK_BE_U16(team2->team.countryNumber,
                             team2->team.teamOrdinal)==_selTeamNumber &&
                  (ctrl2==2 || ctrl2==3)));
            Expanded_CareerNativeOGResultPromptSet(managerPrompt);
#endif
            SetupPlayers(team1, team2, (int16_t)_diyCompetitionStart.matchData.league.leagueMaxSubstitutes,
                          baseEx->base.substitutesCount, 0, 0);  /* 0x3C */
#ifdef SWOS_SDL_BUILD
            /* Clear before any cancellation, score callback or next CPU
             * fixture; the flag is UI-only and never persisted in CAR. */
            Expanded_CareerNativeOGResultPromptSet(0);
#endif
            if (_exitGameFlag != 0)
                return 1;
        }
        /* Sim match */
        InitInGameTeams_WithMatchParam(team1, team2);
    } else if (selector == 1) {
        if (PlayDIYLeagueMatchAndCacheResult(team1, team2, allowSquadChanges, 0) != 0)
            return 1;
    } else if (selector == 3) {
        if (PlayDIYLeagueMatchAndCacheResult(team1, team2, allowSquadChanges, 1) != 0)
            return 1;
    } else {
        /* selector==2: explicitly set allowSquadChanges=1, mode=0 */
        if (PlayDIYLeagueMatchAndCacheResult(team1, team2, 1, 0) != 0)
            return 1;
    }

    /* === Post-match processing === */

    /* Get match results */
    uint16_t goals1, goals2, flags;
    ProcessDIYLeagueMatchResultAndCareerUpdates(team1, team2, &goals1, &goals2, &flags);
#ifdef SWOS_SDL_BUILD
    /* The OG callback may advance viewRandomPhase at a round boundary:
     * keep the phase of THIS match, not the next scheduled match. */
    const uint8_t observedLeaguePhase=baseEx->base.viewRandomPhase;
#endif

    /* Advance league progress using comp pointers */
    DIY_AdvanceLeagueProgressAfterMatch(compPtr1, compPtr2);

    /* Check if career team was in this match */
    if (team1 == &_careerTeam || team2 == &_careerTeam) {
        baseEx->base.careerTeamInvolved = 1;  /* 0x46 */
        _careerMatchSimulatedFlag = 1;
    }

    DIY_SyncProgressToDiyFileBufferCopy();

    /* Career stat updates if applicable */
    if (_careerLoadedFlag == 0 && (_gameType == 4 || _gameType == 3)) {
        uint16_t packedGoals = (goals1 << 8) + goals2;
        Career_UpdateStatsAfterMatch(team1, team2,
            0, packedGoals, 0, 0, flags);
    }

    /* Increment total match counter (matchesPlayedCount) */
    baseEx->matchesPlayedCount += 1;

    /* League table updates */
    DIYTeamStats *r1 = (DIYTeamStats *)(compPtr1 + DIY_STANDINGS_OFFSET);
    DIYTeamStats *r2 = (DIYTeamStats *)(compPtr2 + DIY_STANDINGS_OFFSET);
    const uint16_t oldPts1=r1->points, oldPts2=r2->points;
    uint16_t d1 = goals1, d2 = goals2;
    if (d1 != d2) {
        if (d1 > d2) {
            /* Team 1 wins */
            r1->wins   += 1;
            r2->losses += 1;
            r1->points += baseEx->pointsForAWin;
        } else {
            /* Team 2 wins */
            r1->losses += 1;
            r2->wins   += 1;
            r2->points += baseEx->pointsForAWin;
        }
    } else {
        /* Draw */
        r1->draws  += 1;
        r2->draws  += 1;
        r1->points += 1;
        r2->points += 1;
    }

    /* Compare the actual final-score snapshot against the result that
     * the OG points table is applying. A draw must always add +1/+1;
     * forcing a result in F12 is also visible as a cache mismatch. */
    if (_gameType==4 && !Expanded_MidseasonJoin_Active() &&
        (team1==&_careerTeam || team2==&_careerTeam)) {
        s_auditValid=1;
        s_auditManual=(selector!=0);
        s_auditGoals1=d1; s_auditGoals2=d2;
        s_auditRaw1=s_auditManual?(uint16_t)_statsTeam1GoalsCopy:d1;
        s_auditRaw2=s_auditManual?(uint16_t)_statsTeam2GoalsCopy:d2;
        s_auditDelta1=(uint16_t)(r1->points-oldPts1);
        s_auditDelta2=(uint16_t)(r2->points-oldPts2);
        fprintf(stderr,"[living-world] OG league result: %u-%u "
                       "points +%u/+%u raw %u-%u source=%s%s\n",
                (unsigned)d1,(unsigned)d2,
                (unsigned)s_auditDelta1,(unsigned)s_auditDelta2,
                (unsigned)s_auditRaw1,(unsigned)s_auditRaw2,
                s_auditManual?"manual cache":"simulation",
                (s_auditManual && (s_auditRaw1!=d1 || s_auditRaw2!=d2))
                    ?" SCORE DIFF":"");
        Expanded_ClockTrace_Sample("OG_LEAGUE_RESULT");
    }

    /* Goals always update */
    r1->goalsFor     += d1;
    r1->goalsAgainst += d2;
    r2->goalsFor     += d2;
    r2->goalsAgainst += d1;
    LeagueSplit_AfterResult(compPtr1, compPtr2, d1, d2);   /* (a world league's split) */
    LeaguePhase_Result(compPtr1, compPtr2, d1, d2);       /* (a world's league phase) */

    /* Sort standings and process promotions/relegations if diyCompetitionStart.minSubstitutes == 0 */
    if (_diyCompetitionStart.minSubstitutes == 0) {
        DIY_SortLeagueTableByStandings();

        DIYCompetitionEx *compEx = &_diyCompetitionStart;
    
        uint16_t *standingsLookup = compEx->matchData.league.leagueTeamIds;
        /* Promotions/relegations output buffer: byte offset 0x60 into
         * _bss_2E0AE (parent struct offset 0x1AE on 32-bit, 0x1B2 on
         * 64-bit due to namePtr growth). Typed field access keeps the
         * 64-bit shift correct — was `a5 + 0x1AE` previously, which
         * underflowed 4 bytes on 64-bit. */
        uint16_t *promRelOutput = compEx->qualifiedTeamsByDivision;
        int16_t *rankings = (int16_t *)compEx->matchData.league.teamEntryOffsets;

        /* Determine winner */
        int16_t doWinner = 1;
        if (compEx->base.hasGroups != 0) {  /* 0x48 */
            /* Has groups — only determine winner if all group rounds done */
            DIYCompetition *bufCopyS3 = &_diyFileBufferCopy.header;
            uint16_t bufCopyCurRound = (uint16_t)bufCopyS3->roundComplete;   /* 0x54 */
            if (bufCopyCurRound + 1 != (uint16_t)bufCopyS3->totalMatchesInRound)    /* 0x52 */
                doWinner = 0;
        }
        if (doWinner) {
            int16_t ranking = rankings[0];
            uint16_t idx = (uint16_t)((uint32_t)(uint16_t)ranking / 18);
            /* standingsLookup (leagueTeamIds) is BE-packed per 295c9f3.
             * resultCode is compared host-native elsewhere (e.g. cup
             * result-flip detection) so unpack into the host-native
             * packed value here. */
            compEx->base.resultCode = (int16_t)BE_READ_U16(&standingsLookup[idx]);  /* 0x3A */
        }

        /* Process promotions */
        {
            uint16_t numPromotions = (uint16_t)compEx->base.competitionFinished;  /* 0x56 */
            if (numPromotions != 0) {
                uint16_t promOffset = (uint16_t)compEx->base.roundComplete;  /* 0x54 */
                int16_t *src = rankings + promOffset;
                for (uint16_t i = 0; i < numPromotions; i++) {
                    int16_t rank = *src++;
                    uint16_t lookupIdx = (uint16_t)((uint32_t)(uint16_t)rank / 18);
                    /* Preserve BE byte order from standingsLookup into the
                     * promotion output region. diyQualifiedTeamIndices —
                     * the eventual consumer via
                     * DIY_CopyCompetitionTeamIndexTable — expects BE
                     * bytes per 295c9f3. */
                    uint16_t teamId = BE_READ_U16(&standingsLookup[lookupIdx]);
                    BE_WRITE_U16(promRelOutput, teamId);
                    promRelOutput++;
                }
            }
        }

        /* Process relegations */
        {
            uint16_t numRelegations = (uint16_t)compEx->base.numRounds;  /* 0x5A */
            if (numRelegations != 0) {
                uint16_t totalEntries = (uint16_t)compEx->base.numTeams;  /* 0x32 */
                uint16_t field58 = (uint16_t)compEx->base.currentRoundIndex;  /* 0x58 */
                uint16_t relOffset = totalEntries - field58 - numRelegations;
                int16_t *src = rankings + relOffset;
                for (uint16_t i = 0; i < numRelegations; i++) {
                    int16_t rank = *src++;
                    uint16_t lookupIdx = (uint16_t)((uint32_t)(uint16_t)rank / 18);
                    /* BE-preserving copy — see promotion loop above. */
                    uint16_t teamId = BE_READ_U16(&standingsLookup[lookupIdx]);
                    BE_WRITE_U16(promRelOutput, teamId);
                    promRelOutput++;
                }
            }
        }
    }

    /* Store team pointers and results for DIYSetTeamNamesAndResults.
     * In asm, a1/a2/d1/d2 survive as register outputs and are stored
     * by the caller (DIYLeagueTournamentMatchCommon). In C we must
     * store them here since register values don't persist. */
    _diyLeftTeamPtr = team1;
    _diyRightTeamPtr = team2;
    _diyLeftTeamResult = goals1;
    _diyRightTeamResult = goals2;
#ifdef SWOS_SDL_BUILD
    if(_gameType==4) {
        const int witnessed=Expanded_OGWorld_ObserveFixture(
            0,team1,team2,baseEx,goals1,goals2,
            baseEx->matchesPlayedCount?
               (uint16_t)(baseEx->matchesPlayedCount-1u):0u,
            observedLeaguePhase,0u);
        /* A successful ORIGINAL OG result is copied into the resident
         * native context, never played again. This includes local CPU
         * games in the manager's national league, not just human ones. */
        if(!Expanded_OGWorld_IsSimulating()) {
            const int expectedOwner=
                Expanded_OGWorld_LocalLeagueBridgeActive(baseEx);
            int committed=1;
            if(witnessed)
                committed=Expanded_OGWorld_CommitLocalLeagueFixture(
                    team1,team2,baseEx,goals1,goals2,observedLeaguePhase);
            /* The OG match is ALREADY over at this point. A missing
             * witness or rejected resident transfer must not be followed
             * by an autosave or another local match on this damaged
             * timeline. Never pretend the mutation was rolled back. */
            if(expectedOwner && (!witnessed || !committed))
                Expanded_CompetitionCoordinator_ReportFixtureFault(
                    !witnessed?"LOCAL_OG_WITNESS_REJECTED":
                               "LOCAL_OG_RESIDENT_COMMIT_REJECTED");
        }
    }
    if(_gameType==4 && !Expanded_OGWorld_IsSimulating() &&
       (team1==&_careerTeam || team2==&_careerTeam))
        Expanded_OGWorld_AuditManagerLeagueResult(team1,team2,baseEx,
                                       goals1,goals2,observedLeaguePhase);
    /* The original OG result is already committed to its standings and
     * append-only journal. Publish THAT native image (not a second sim),
     * obtain an actual CAR write receipt, then return to the same menu. */
    extern int Expanded_OGWorld_BoliviaModalAfter(void);
    if(Expanded_OGWorld_BoliviaModalActive() &&
       !Expanded_OGWorld_BoliviaModalAfter())return 1;
#endif
    return 0;
}


#ifdef SWOS_SDL_BUILD
/* 0.13.16: import a completed prefix of an OG domestic league directly
 * from the canonical world results, without calling any menu callback.
 * All original SWOS fixture index/section/half/phase fields progress
 * via DIY_GetCurrentFixtureTeamPtrs + DIY_AdvanceLeagueProgressAfterMatch.
 * This deliberately DOES NOT invent cup progress or model cups as leagues.
 *
 * On any mismatch (including a missing result), the entire active league
 * image is restored and the old, already-proven native catch-up is used.
 * The slot and original key cache are modified ONLY after validation. */
static uint32_t s_direct_imported_matches,s_direct_imported_rounds;
static const char *s_direct_import_status="NOT ATTEMPTED";
static uint8_t s_last_native_cycles,s_last_native_grouped;
const char *DIY_WorldDirectImportStatus(void) {return s_direct_import_status;}
unsigned DIY_WorldDirectImportCycles(void){return s_last_native_cycles;}
unsigned DIY_WorldDirectImportGrouped(void){return s_last_native_grouped;}
uint32_t DIY_WorldDirectImportedMatches(void) {return s_direct_imported_matches;}
uint32_t DIY_WorldDirectImportedRounds(void) {return s_direct_imported_rounds;}

int DIY_WorldDirectImportLeagueChecked(uint8_t cutoff,int require_exact_table) {
    s_direct_import_status="UNSUPPORTED NATIVE LEAGUE";
    extern uint8_t *_careerCompetitionSlotPtrTable[];
    extern uint8_t _teamSelectionKeyCache[];
    extern uint16_t _teamSelectionKeyCacheCount;
    extern void Career_LoadCompetitionSlotStateFromBuffer(uint8_t *);
    extern void Career_StoreCompetitionSlotStateToBuffer(uint8_t *);

    typedef struct History {
        uint16_t home,away;
        uint8_t phase,gh,ga;
    } History;
    History history[96];
    /* Pair occurrence is essential when the league plays 3/4 cycles:
     * the same HOME/AWAY orientation can recur in a later round. */
    struct PairOccurrence {
        uint16_t home,away;
        uint8_t count;
    } pair_occurrences[24u*24u];
    unsigned pair_types=0;
    unsigned history_count=0,found=0;
    uint8_t historyPhases[96]={0};
    uint8_t cacheHistory[256]={0};
    size_t cacheOffset=0;
    uint8_t *slot=_careerCompetitionSlotPtrTable[0];
    if (!cutoff || !slot || *(uint16_t *)slot!=0u ||
        _teamSelectionKeyCacheCount>256u ||
        !ExpandedWorldLive_Leagues()) return 0;

    DIYCompetitionEx saved;
    memcpy(&saved,&_diyCompetitionStart,sizeof(saved));
    const uint8_t oldPhase=_viewRandomPhase;
    Career_LoadCompetitionSlotStateFromBuffer(slot);
    DIYCompetitionEx *comp=&_diyCompetitionStart;
    const unsigned teams=(unsigned)comp->base.numTeams;
    s_last_native_cycles=(uint8_t)comp->base.playEachTeam;
    s_last_native_grouped=(uint8_t)comp->base.hasGroups;
    const uint16_t managed=PACK_BE_U16(_careerTeam.team.countryNumber,
                                       _careerTeam.team.teamOrdinal);
    fprintf(stderr,"[competition-format-runtime] category=LEAGUE "
                   "country=%u division=%u teams=%u cycles=%u groups=%u "
                   "pairs-per-round=%u points-per-win=%u cutoff=%u\n",
            (unsigned)World_FileCountry(_careerTeam.team.countryNumber),
            (unsigned)_currentDivisionIndex,teams,
            (unsigned)comp->base.playEachTeam,
            (unsigned)comp->base.hasGroups,
            (unsigned)comp->base.matchPairsPerRound,
            (unsigned)comp->pointsForAWin,(unsigned)cutoff);
    /* Split/group paths must remain OG until they have a tested bridge. */
    /* Exact diagnosis for every unsupported native import format.
     * A rejected OG state must not be silently turned into an empty table
     * or a fabricated world result. */
    if(comp->base.hasGroups) {
        s_direct_import_status="OG GROUPS/SPLIT UNSUPPORTED";goto fail;
    }
    if(comp->base.playEachTeam<2 || comp->base.playEachTeam>4) {
        s_direct_import_status="OG LEAGUE CYCLES NOT 2-4";goto fail;
    }
    if(teams<4u || teams>24u || (teams&1u)) {
        s_direct_import_status="OG TEAM COUNT UNSUPPORTED";goto fail;
    }
    if(comp->base.matchPairsPerRound!=1) {
        s_direct_import_status="OG MATCH PAIRS DIFFER";goto fail;
    }
    if(comp->matchesPlayedCount!=0 || comp->leagueTotalMatches==0) {
        s_direct_import_status="OG LEAGUE STATE NOT FRESH";goto fail;
    }
    /* Initial native number of meeting sections must agree with the
     * source competition, rather than always assuming two sections. */
    if(comp->minSubstitutes!=comp->base.playEachTeam ||
       comp->base.subRoundCounter!=0) {
        s_direct_import_status="OG LEAGUE ROUND STATE";
        fprintf(stderr,"[world-native-league] initial-rounds mismatch "
                       "remaining=%u expected-cycles=%u sub-round=%u\n",
                (unsigned)comp->minSubstitutes,
                (unsigned)comp->base.playEachTeam,
                (unsigned)comp->base.subRoundCounter);
        goto fail;
    }

    const unsigned maxGames=(teams*(teams-1u)/2u)*
                            (unsigned)comp->base.playEachTeam;
    unsigned completed=0;
    while (comp->minSubstitutes && completed<maxGames &&
           comp->base.viewRandomPhase<cutoff) {
        const uint8_t phase=comp->base.viewRandomPhase;
        DIY_GetCurrentFixtureTeamPtrs();
        uint8_t *first=_fixtureTeam1CompPtr,*second=_fixtureTeam2CompPtr;
        if (!first || !second || first==second) goto fail;
        DIYTeamStats *r1=(DIYTeamStats *)(first+DIY_STANDINGS_OFFSET);
        DIYTeamStats *r2=(DIYTeamStats *)(second+DIY_STANDINGS_OFFSET);
        TeamFileEx *t1=(TeamFileEx *)diy_resolve_team(r1->teamSelOffset);
        TeamFileEx *t2=(TeamFileEx *)diy_resolve_team(r2->teamSelOffset);
        if (!t1 || !t2 || t1==t2) goto fail;
        const uint16_t home=PACK_BE_U16(t1->team.countryNumber,
                                         t1->team.teamOrdinal);
        const uint16_t away=PACK_BE_U16(t2->team.countryNumber,
                                         t2->team.teamOrdinal);
        uint8_t gh=0,ga=0;
        unsigned k=0;
        for(;k<pair_types;++k)
            if(pair_occurrences[k].home==home &&
               pair_occurrences[k].away==away)break;
        if(k==pair_types) {
            if(pair_types>=sizeof(pair_occurrences)/sizeof(pair_occurrences[0])) {
                s_direct_import_status="TOO MANY PAIR IDENTITIES";
                goto fail;
            }
            pair_occurrences[k].home=home;
            pair_occurrences[k].away=away;
            pair_occurrences[k].count=0u;
            ++pair_types;
        }
        const uint8_t occurrence=pair_occurrences[k].count++;
        if(!ExpandedWorldLive_PeekNativeLeagueResultOccurrence(
                    home,away,occurrence,&gh,&ga)) {
            s_direct_import_status="WORLD FIXTURE/OCCURRENCE NOT AVAILABLE";
            fprintf(stderr,"[world-native-league] missing fixture "
                           "home=%04X away=%04X occurrence=%u phase=%u "
                           "cycles=%u match-index=%u\n",
                    (unsigned)home,(unsigned)away,(unsigned)occurrence,
                    (unsigned)phase,(unsigned)comp->base.playEachTeam,completed);
            goto fail;
        }
        if (home==managed || away==managed) {
            if (history_count>=sizeof(history)/sizeof(history[0]))
                goto fail;
            history[history_count]=(History){home,away,phase,gh,ga};
            historyPhases[history_count]=phase;
            ++history_count;
        }
        /* Same OG state transitions as the original result handler.
         * Use the world's EXISTING score, never CalculateViewResult. */
        DIY_AdvanceLeagueProgressAfterMatch(first,second);
        ++comp->matchesPlayedCount;
        if (gh>ga) {++r1->wins; ++r2->losses;
                    r1->points+=comp->pointsForAWin;}
        else if (gh<ga) {++r1->losses; ++r2->wins;
                         r2->points+=comp->pointsForAWin;}
        else {++r1->draws; ++r2->draws;
              ++r1->points; ++r2->points;}
        r1->goalsFor+=gh; r1->goalsAgainst+=ga;
        r2->goalsFor+=ga; r2->goalsAgainst+=gh;
        ++completed;
    }
    /* If all games are finished yet hire date is still after the last
     * phase, let the old season-end path run: promotions/transition
     * must not be synthesized from a partial state image. */
    if (!completed) {
        s_direct_import_status="NO PLAYED WORLD LEAGUE FIXTURES";
        goto fail;
    }
    /* A contract may be accepted AFTER the last native league fixture.
     * The former guard rejected a complete, correctly imported final
     * standings table merely because OG has no future league fixture.
     * Accept only an actually COMPLETE table (all n*(n-1) original
     * home/away fixtures), never a partial ended state. The original
     * season-end and cup callbacks still run through the native cursor. */
    if (comp->base.viewRandomPhase<cutoff &&
        completed!=maxGames) {
        s_direct_import_status="PARTIAL LEAGUE AFTER NATIVE END";
        goto fail;
    }

    /* A native career key cache has one 22-byte player-match slot per
     * ordinary league round. Pre-validate the ENTIRE prefix before writing
     * even a byte: a bad schedule must fall back to the old recovery. */
    for (uint16_t i=0;i<_teamSelectionKeyCacheCount;++i) {
        if (cacheOffset>8192u-sizeof(TeamSelectionKeyCacheEntry))
            goto fail;
        const TeamSelectionKeyCacheEntry *e=
            (const TeamSelectionKeyCacheEntry *)
                (_teamSelectionKeyCache+cacheOffset);
        if (e->entryStride<sizeof(*e) ||
            e->entryStride>256u || e->entryStride>8192u-cacheOffset)
            goto fail;
        if (e->compSlot==0u && e->phaseFlag==0 &&
            e->sortKey<cutoff) {
            if (e->entryStride<sizeof(*e)+sizeof(TeamSelectionKeyCacheMatchSlot))
                goto fail;
            /* Match by ORIGINAL fixture occurrence, not phase alone:
             * 3/4-cycle leagues can have multiple matches in one phase. */
            uint8_t j=0;
            if(!ExpandedNativeHistory_ClaimNext(
                   historyPhases,history_count,&found,e->sortKey,&j)) {
                s_direct_import_status="NATIVE KEYCACHE PHASE/OCCURRENCE MISMATCH";
                fprintf(stderr,"[world-native-league] keycache mismatch "
                       "entry=%u phase=%u expected-phase=%u next=%u/%u\n",
                       (unsigned)i,(unsigned)e->sortKey,
                       found<history_count?(unsigned)historyPhases[found]:255u,
                       found,history_count);
                goto fail;
            }
            cacheHistory[i]=j;
        }
        cacheOffset+=e->entryStride;
    }
    if (found!=history_count) {
        s_direct_import_status="NATIVE KEYCACHE MISMATCH";
        goto fail;
    }

    DIY_SortLeagueTableByStandings();
    /* For end-of-season hires, the entire world division MUST match OG
     * club-by-club before the result is published. A 70-season aggregate
     * PASS cannot certify this contract handoff. During an incomplete
     * season the two native calendar phase grids may differ, so only
     * compare when every original league fixture is already complete. */
    /* Multi-cycle formats cannot be treated as implicitly compatible.
     * Demand a full club-by-club comparison even for a partial season;
     * a mismatch is an explicit FAIL, never a synthetic replay. */
    if (completed==maxGames || require_exact_table ||
        comp->base.playEachTeam>2) {
        ExpandedLiveRow world_rows[32];
        uint32_t n=0;
        const uint8_t country=World_FileCountry(_careerTeam.team.countryNumber);
        if (!ExpandedWorldLive_Table(country,(uint8_t)_currentDivisionIndex,
                                     world_rows,32u,&n) || n!=teams) {
            s_direct_import_status="WORLD DIVISION NOT RECONCILED";
            goto fail;
        }
        for(unsigned i=0;i<teams;++i) {
            const DIYTeamStats *native=diy_standings_row(comp,(int)i);
            TeamFileEx *team=(TeamFileEx *)diy_resolve_team(native->teamSelOffset);
            if(!team) {s_direct_import_status="NULL NATIVE TEAM";goto fail;}
            const uint16_t id=PACK_BE_U16(team->team.countryNumber,
                                          team->team.teamOrdinal);
            unsigned j=0;
            while(j<n && world_rows[j].club!=id) ++j;
            if(j==n || native->wins!=world_rows[j].wins ||
               native->draws!=world_rows[j].drawn ||
               native->losses!=world_rows[j].lost ||
               native->goalsFor!=world_rows[j].scored ||
               native->goalsAgainst!=world_rows[j].conceded ||
               (int32_t)native->points!=world_rows[j].points) {
                s_direct_import_status="WORLD/OG TABLE MISMATCH";
                fprintf(stderr,"[world-native-league] exact audit failed "
                               "club=%04x world_row=%u cycles=%u "
                               "OG=w%u d%u l%u gf%u ga%u pts%d "
                               "LWE=w%u d%u l%u gf%u ga%u pts%d\n",
                        (unsigned)id,j,(unsigned)comp->base.playEachTeam,
                        (unsigned)native->wins,(unsigned)native->draws,
                        (unsigned)native->losses,(unsigned)native->goalsFor,
                        (unsigned)native->goalsAgainst,(int)native->points,
                        j<n?(unsigned)world_rows[j].wins:0,
                        j<n?(unsigned)world_rows[j].drawn:0,
                        j<n?(unsigned)world_rows[j].lost:0,
                        j<n?(unsigned)world_rows[j].scored:0,
                        j<n?(unsigned)world_rows[j].conceded:0,
                        j<n?(int)world_rows[j].points:0);
                goto fail;
            }
        }
        fprintf(stderr,"[world-native-league] %s standings audited: "
                       "%u clubs, exact W/D/L GF/GA PTS from current world\n",
                completed==maxGames?"final":"strict partial",teams);
    }
    Career_StoreCompetitionSlotStateToBuffer(slot);
    cacheOffset=0;
    for (uint16_t i=0;i<_teamSelectionKeyCacheCount;++i) {
        TeamSelectionKeyCacheEntry *e=
            (TeamSelectionKeyCacheEntry *)
                (_teamSelectionKeyCache+cacheOffset);
        if (e->compSlot==0u && e->phaseFlag==0 &&
            e->sortKey<cutoff) {
            /* This unique index was prevalidated BEFORE modifying OG state. */
            History *h=&history[cacheHistory[i]];
            TeamSelectionKeyCacheMatchSlot *m=
                (TeamSelectionKeyCacheMatchSlot *)((uint8_t *)e+sizeof(*e));
            memset(m,0,sizeof *m);
            m->pairType=(h->home==managed)?2u:1u;
            m->matchFlags=(h->gh==h->ga)?0x80u:
                          (uint8_t)(0x82u | (h->ga>h->gh?1u:0u));
            BE_WRITE_U16(&m->teamId1,h->home);
            BE_WRITE_U16(&m->teamId2,h->away);
            m->packedGoals=(uint16_t)(((uint16_t)h->gh<<8)|h->ga);
            e->totalElements=1;
            e->remainingElements=0;
            e->phaseFlag=1;
        }
        cacheOffset+=e->entryStride;
    }
    s_direct_import_status="DIRECT IMPORT OK";
    s_direct_imported_matches+=completed;
    s_direct_imported_rounds+=history_count;
    fprintf(stderr,"[living-world] direct OG league import: matches=%u "
                   "managed=%u cutoff=%u cycles=%u exact-audit=%s "
                   "cup-events=kept-native\n",
            completed,history_count,(unsigned)cutoff,
            (unsigned)comp->base.playEachTeam,
            completed==maxGames || require_exact_table ||
            comp->base.playEachTeam>2?"CONFIRMED":"PARTIAL_NOT_TESTED");
    memcpy(&_diyCompetitionStart,&saved,sizeof saved);
    _viewRandomPhase=oldPhase;
    return 1;

fail:
    fprintf(stderr,"[world-native-league] IMPORT_REJECTED cutoff=%u "
                   "strict=%d reason=%s\n",
            (unsigned)cutoff,require_exact_table,s_direct_import_status);
    memcpy(&_diyCompetitionStart,&saved,sizeof saved);
    _viewRandomPhase=oldPhase;
    return 0;
}
int DIY_WorldDirectImportLeague(uint8_t cutoff) {
    return DIY_WorldDirectImportLeagueChecked(cutoff,0);
}
#else
uint32_t DIY_WorldDirectImportedMatches(void) {return 0;}
uint32_t DIY_WorldDirectImportedRounds(void) {return 0;}
const char *DIY_WorldDirectImportStatus(void) {return "NOT SUPPORTED";}
unsigned DIY_WorldDirectImportCycles(void){return 0;}
unsigned DIY_WorldDirectImportGrouped(void){return 0;}
int DIY_WorldDirectImportLeague(uint8_t cutoff) {(void)cutoff;return 0;}
int DIY_WorldDirectImportLeagueChecked(uint8_t cutoff,int strict)
{(void)cutoff;(void)strict;return 0;}
#endif
