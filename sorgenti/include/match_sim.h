/*
 * Amiga SWOS RE Project
 * SWOS Amiga C/68000 Reversed by Ben Baker (https://github.com/benbaker76)
 * SWOS DOS Reversed by Zlatko Karakaš (https://github.com/zlatkok)
 */
/* match_sim.h — Match simulation / "view result" calculation
 *
 * Ported from SWOS2.s: CalculateViewResult, CalcTeamViewOffset,
 * ScaleViewIndexByTeamPriceRank, AssignSimulatedGoalsToScorers,
 * ApplyRandomPlayerStatusAfterSim, InitPlayerRemapTableForTeam,
 * BuildAvailablePlayersRemapAndMask, ComputeOldPlayerSkillForViewResult,
 * ExtraTimeSecondPhaseScoring (loc_121E56), PenaltyShootoutScorerPair (loc_121FCE).
 */
#pragma once
#include "game_types.h"

/* Main entry point — called from asm bridge with register params.
 * Returns team1Goals in *outTeam1Goals, team2Goals in *outTeam2Goals. */
/* QUICK disciplinary evidence: returns 0 (UNKNOWN, not a clean record)
 * when OG exposes only status changes rather than actual cards. */
int MatchSim_QuickDiscipline(uint16_t *home, uint16_t *away);
/* outputs valid only when QuickDiscipline returns 1 */
void MatchSim_QuickReds(uint16_t *home, uint16_t *away);
/* Certified per-player cards only; no events are inferred from status bits. */
int MatchSim_QuickPlayerCards(uint8_t *side,uint16_t *player,uint8_t *yellow,uint8_t *red,unsigned cap);
/* v00.13.360 scorers of the last QUICK result (team record, player index) */
struct TeamFileEx;
int MatchSim_QuickScorers(struct TeamFileEx **team,uint8_t *idx,unsigned cap);
/* Read original OG 32-slot goal counters, accumulated through extra time. */
uint8_t MatchSim_QuickGoalCount(unsigned side,unsigned file_slot);
void MatchSim_QuickResetGoals(void);
void MatchSim_QuickRecordGoal(unsigned side,TeamFileEx *team,unsigned file_slot,unsigned stat_column);
void CalculateViewResult(DIYCompetition *ctx, uint16_t modeFlag,
                          uint16_t team1GoalsIn, uint16_t team2GoalsIn,
                          uint16_t statColumnIndex,
                          TeamFileEx *team1, TeamFileEx *team2,
                          uint16_t *outTeam1Goals, uint16_t *outTeam2Goals);

/* Second phase scoring — called from GetCachedOrCalculateExtraTimeResult */
void ExtraTimeSecondPhaseScoring(uint16_t *outD3, uint16_t *outD4);

/* Penalty shootout scorer pair — called from GetCachedOrCalculatePenaltyShootoutResult */
void PenaltyShootoutScorerPair(int16_t *outD5, uint16_t *outD6);

/* --- Team init & play (Chunk 102) --- */
void InitTeams(void);
void PlayFriendly(void);
int16_t CheckContinueAbortPrompt(uint8_t *header);

/* --- Skill adjustment & team tactics (Chunk 105) --- */
uint16_t ScaleSkill(uint16_t skill, int16_t factor, TeamGame *teamGame);
int16_t GetPlayerPricePercentageChange(int16_t factor, TeamFile *teamFile,
                                        uint16_t callerD0);
void AdjustPlayerSkills(uint16_t playerIdx, TeamFile *teamFile,
                         TeamFile *oppTeamFile, TeamGame *teamGame,
                         uint8_t *playerBase, PlayerInfo *pi,
                         uint16_t callerD0);
void ApplyTeamTactics(TeamGame *teamGame);

/* --- CalcTeamPriceRankPercentOffset (Chunk 180) --- */
int16_t CalcTeamPriceRankPercentOffset(const void *compRaw, TeamFile *team);

/* --- GetPlayerPrice + UpdatePlayerPositionAndReturnRole (Chunk 187) --- */
int16_t GetPlayerPrice(TeamFile *teamFile, PlayerFile *playerFile, uint16_t playerNumber);
#ifdef SWOS_SDL_BUILD
int MatchSim_DebugPreviewStrength(TeamFileEx *team,uint16_t bench,uint16_t discipline,int computer,uint16_t *out);
#endif
#include "expanded_matchday.h"
void MatchSim_SetSquadLimits(const ExpMdLimits *limits,uint8_t (*flags)(const PlayerFile *));
void MatchSim_SetTeamSquadLimits(unsigned side,const TeamFileEx *team,const ExpMdLimits *limits);
int MatchSim_BeginMatchday(TeamFileEx *a,TeamFileEx *b,unsigned bench,int16_t mode);
void MatchSim_EndMatchday(void);
void MatchSim_SetMatchdayEconomic(int16_t home,int16_t away);
int16_t MatchSim_PriceRankOffset(int16_t diff,int16_t totalTeams);
const uint8_t *MatchSim_MatchdayOrder(const TeamFileEx *team);
PlayerFile *MatchSim_RosterSlot(TeamFileEx *team,unsigned slot,uint16_t *id);
PlayerFile *MatchSim_BenchSlot(TeamFileEx *team,unsigned slot,int16_t mode,uint16_t *id);
uint32_t UpdatePlayerPositionAndReturnRole(TeamFileEx *team, uint16_t playerIdx);

/* --- BuildMatchResultString (Chunk 106) --- */
uint8_t *BuildMatchResultString(uint16_t control, uint16_t leg2, uint16_t leg1,
                                  uint16_t pens, uint8_t *teamA, uint8_t *teamB,
                                  uint16_t flags);

/* Expanded CE 2627 player value (pure helpers; classic/50Hz unaffected). */
#define EXPANDED_PLAYER_MORALE_NEUTRAL 65u
#define EXPANDED_PLAYER_STAMINA_NEUTRAL 65u
uint8_t ExpandedPlayerValue_Base(const PlayerFile *pf);
uint8_t ExpandedPlayerValue_ActualForPerson(const PlayerFile *pf,uint8_t role,int8_t form,
                                            uint8_t morale,uint8_t stamina,uint32_t pid);
uint8_t ExpandedPlayerValue_RoleKnowledge(const PlayerFile *pf,uint8_t role);
uint8_t ExpandedPlayerValue_RoleEffect(uint8_t knowledge_pct);
int ExpandedPlayerValue_RolesAdjacent(uint8_t role_a,uint8_t role_b);
/* Required role of a lineup slot (0 GK, 1..10 outfield) from the team's
 * formation coordinates; -1 when tactics/coordinates are unavailable. */
int ExpandedPlayerValue_SlotRole(const TeamFileEx *team,unsigned slot);
uint8_t ExpandedPlayerValue_Actual(const PlayerFile *pf,uint8_t role,int8_t form,
                                   uint8_t morale,uint8_t stamina);
uint8_t ExpandedPlayerValue_Match(const PlayerFile *pf,uint8_t role,int8_t form);
