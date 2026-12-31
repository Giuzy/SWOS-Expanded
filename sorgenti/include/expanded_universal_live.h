/* SWOS Expanded — experimental WORLD2627 single-owner career dispatch.
 * JSON fixture registry is the calendar, OG quick-scores unattended CPU\n * and the manager's VIEW RESULT; interactive PLAY remains OG 50 Hz.
 * WORLD9697 and non-career game types use their original paths.
 */
#ifndef EXPANDED_UNIVERSAL_LIVE_H
#define EXPANDED_UNIVERSAL_LIVE_H
#ifdef SWOS_SDL_BUILD
#include "expanded_world_time.h"
int ExpandedUniversalLive_Start(void);
/* Clear only transient, unsaved OG quick batch accounting on world restore. */
void ExpandedUniversalLive_ResetCpuBatch(void);
int ExpandedUniversalLive_Active(void);
/* v282: THE world clock of WORLD2627 (ExpandedUniversalRegistry.scheduler.
 * clock.day_index). 1 = CE active and date valid. All readers use this (or
 * the LWE mirror that follows it); nothing advances any other clock. */
int ExpandedUniversalLive_TodayIndex(int32_t *out);
void ExpandedUniversalLive_ApplyTransferArrivals(int32_t day);
int ExpandedUniversalLive_Today(ExpandedWorldDate *out);
/* Register the CE clock with the LWE mirror (explicit, no constructor). */
void ExpandedUniversalLive_RegisterClock(void);
int ExpandedUniversalLive_Advance(ExpandedWorldDate target); /* WAIT manager */
int ExpandedUniversalLive_DebugAdvance(ExpandedWorldDate target); /* quick-sim manager */
/* Readonly next fixture: -1 invalid, 0 none, 1 FORWARD, 2 PLAY due. */
int ExpandedUniversalLive_ManagerNext(ExpandedWorldDate *due);
/* Fase 1: 1 = WORLD2627 CE active and the bound (not sacked) manager club
 * is a CE catalog club. Club change = manager rebinding only. */
int ExpandedUniversalLive_ManagerBound(void);
/* Fase 2: Competition Engine. CONTINUE hook (after rosters restore): build
 * the definitions, decode the CAR lifecycle (or rebuild it for a pre-v296
 * CAR) and check every edition against the current rules. 1 ok. */
int ExpandedUniversalLive_EngineRestore(void);
/* OG native NAME tie-break (catalog club names). */
#include "expanded_competition_identity.h"
int ExpandedUniversalLive_ClubNameCompare(void *user,ExpandedClubKey a,
                                          ExpandedClubKey b);
/* 0 not owned, 1 handled/blocked, 2 actual OG + CAR completed. */
int ExpandedUniversalLive_ManagerDueIsNonLeague(void);
void ExpandedUniversalLive_RefreshLifecycleAfterBoard(void); /* after committed native modal exits; same civil day */
int ExpandedUniversalLive_PlayManager(void); /* only manual real OG 50 Hz */
int ExpandedUniversalLive_ViewManagerResult(void); /* OG fast, same CAR */
/* OG board VIEW RESULT of a CPU fixture in the manager's league round:
 * 0 not owned, 1 blocked, 2 OG quick result recorded (CPU RAM batch). */
int ExpandedUniversalLive_ViewRoundCpuResult(uint64_t event_id);
int ExpandedUniversalLive_CanRestoreRosters(void);
/* v00.13.376 exclusive CE match-path profile (RG-CE-FORWARD-PERF):
 * microseconds accumulated per section since the last FORWARD report;
 * aggregated, one line per FORWARD, never one line per match. */
enum { EXP_MPF_RULES, EXP_MPF_ECONOMIC, EXP_MPF_PREPARE, EXP_MPF_OG, EXP_MPF_WITNESS,
       EXP_MPF_COMMIT, EXP_MPF_EXECUTE, EXP_MPF_QUICK_CALC, EXP_MPF_COUNT };
typedef struct ExpPerfProfile { uint64_t us[EXP_MPF_COUNT]; uint32_t n[EXP_MPF_COUNT]; } ExpPerfProfile;
/* Read-only F12 debug summary of the LAST FORWARD call (RAM only). */
typedef struct ExpandedForwardDebug {
    uint32_t valid,matches,competitions;
    uint64_t elapsed_ms,tick_ms,tick_max_ms,peek_ms,cpu_ms,flush_ms;
    uint32_t tick_calls,tick_seen,tick_skipped,tick_fullscan;
    uint32_t editions_total,editions_sleeping;
    uint32_t prof_n[EXP_MPF_COUNT];
    double prof_us[EXP_MPF_COUNT];
} ExpandedForwardDebug;
void ExpandedUniversalLive_LastForwardDebug(ExpandedForwardDebug *out);
extern ExpPerfProfile g_expPerf;
extern int g_expPerfEnabled;
uint64_t ExpPerf_NowUs(void);
static inline uint64_t ExpPerf_Begin(void)
{return g_expPerfEnabled?ExpPerf_NowUs():0u;}
static inline void ExpPerf_Add(int slot,uint64_t since)
{if(!g_expPerfEnabled)return;const uint64_t now=ExpPerf_NowUs();g_expPerf.us[slot]+=now-since;++g_expPerf.n[slot];}
#endif
#endif
