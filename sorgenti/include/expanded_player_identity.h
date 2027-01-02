/* v00.13.360 shared player identity between club and national team (user
 * 28/11/2026). PURE module: no OG state, no I/O.
 *
 * OG already ties a national squad to club players for the manager's own
 * national team (careerUnavailablePlayerLookupTable {team, player} written by
 * Career_CopyUnavailablePlayerToCareerTeamSlot, injury hand-back through
 * careerUnavailablePlayerList). This module extends the SAME idea to every
 * national team of the CE world: one person id per player of the national
 * team files (80..85), linked to ONE club record when the roster data agree.
 *
 *  - fingerprint = full name (23 bytes) + nationality, i.e. what OG copies
 *    unchanged on a transfer or a loan: the link follows the person, not
 *    the club (the club location is a cache, re-found when it moves);
 *  - exactly one club candidate -> LINKED; none -> NATIONAL_ONLY; two or more
 *    (homonyms) or a club record claimed by two national entries -> TO_VERIFY
 *    (never linked, listed for review);
 *  - per-person statistics (appearances, goals) per competition and per
 *    team kind (club / national), recorded once per fixture event
 *    (idempotent, undone if the durable save fails);
 *  - persistence: "PI01;" text, carried inside the CAR player-discipline
 *    section (same atomic CAR).
 * Injury sharing itself is done by the OG adapter (OG card/injury bits) with
 * the links of this module; suspensions stay per competition (PD module). */
#ifndef EXPANDED_PLAYER_IDENTITY_H
#define EXPANDED_PLAYER_IDENTITY_H
#include <stdint.h>
#include <stddef.h>
#include "expanded_competition_identity.h"

#define EXP_PID_NAME 23u
enum { EXP_PID_LINKED = 1, EXP_PID_NATIONAL_ONLY = 2, EXP_PID_TO_VERIFY = 3, EXP_PID_CLUB_ONLY = 4 };
enum { EXP_PID_KIND_CLUB = 0, EXP_PID_KIND_NATIONAL = 1, EXP_PID_KIND_ANY = 0xFF };

typedef struct ExpPidPerson {
    uint32_t pid;                 /* 1.. stable (deterministic build order) */
    uint16_t nat_team;            /* national team number (file<<8 | ordinal) */
    uint8_t nat_idx;              /* player index in the national team file */
    uint8_t status;               /* EXP_PID_* */
    uint8_t candidates;           /* club records with the same fingerprint */
    int8_t nationality;
    uint16_t club_team;           /* cached club location (0xFFFF none) */
    uint8_t club_idx;
    char name[EXP_PID_NAME];
} ExpPidPerson;

void ExpPid_Reset(void);
uint32_t ExpPid_Count(void);
int ExpPid_HasData(void); /* includes edition coverage even without persons */
int ExpPid_Ready(void);
/* build: every national player, then every club player of the world */
void ExpPid_BuildBegin(void);
int ExpPid_AddNational(uint16_t team,uint8_t idx,const char *name,int8_t nationality);
void ExpPid_AddClub(uint16_t team,uint8_t idx,const char *name,int8_t nationality);
void ExpPid_BuildEnd(void);   /* links, logs TO_VERIFY persons */
const ExpPidPerson *ExpPid_At(uint32_t i);
const ExpPidPerson *ExpPid_Get(uint32_t pid);
uint32_t ExpPid_ForNational(uint16_t team,uint8_t idx);
uint32_t ExpPid_ForClub(uint16_t team,uint8_t idx,const char *name,int8_t nationality);
/* Exact OG club-scorer record, distinct from national/discipline linkage.
 * Created for a player without a verified shared-person identity; the same
 * stable record also holds the player's per-match physical condition. */
uint32_t ExpPid_ForClubScorer(uint16_t team,uint8_t idx,const char *name,int8_t nationality);
/* the club record moved (transfer/loan): new cached location */
void ExpPid_SetClubLocation(uint32_t pid,uint16_t team,uint8_t idx);
void ExpPid_DetachNational(uint32_t pid);
uint32_t ExpPid_CountStatus(uint8_t status);
/* statistics of one fixture (idempotent per event): pids[i] 0 = untracked */
int ExpPid_RecordMatch(uint64_t event_id,uint32_t competition,uint32_t n,const uint32_t *pids,
                       const uint8_t *kind,const uint8_t *apps,const uint8_t *goals);
/* Exact CE edition, not the legacy cumulative bucket. Same event journal. */
int ExpPid_RecordEditionMatch(uint64_t event_id,ExpandedEditionKey edition,uint32_t n,
                              const uint32_t *pids,const uint8_t *kind,
                              const uint8_t *apps,const uint8_t *goals);
/* Store complete OG witness counts with edition aggregates, in the same event transaction. */
int ExpPid_RecordEditionWitness(uint64_t event_id,ExpandedEditionKey edition,uint32_t n,
                                const uint32_t *pids,const uint8_t *kind,
                                const uint8_t *apps,const uint8_t *goals,int complete);
uint32_t ExpPid_EditionCoverage(ExpandedEditionKey edition);
void ExpPid_PruneEdition(ExpandedEditionKey edition);
int ExpPid_EditionStats(uint32_t pid,ExpandedEditionKey edition,uint8_t kind,
                       uint32_t *apps,uint32_t *goals);
/* Read-only top-k, exact edition and participant kind. Does not certify coverage. */
typedef struct ExpPidScorer { uint32_t pid,goals; } ExpPidScorer;
uint32_t ExpPid_EditionTopScorers(ExpandedEditionKey edition,uint8_t kind,
                                ExpPidScorer *out,uint32_t cap);
void ExpPid_UndoEvent(uint64_t event_id);
/* totals: competition 0 = all, kind EXP_PID_KIND_ANY = club + national */
void ExpPid_Stats(uint32_t pid,uint32_t competition,uint8_t kind,uint32_t *apps,uint32_t *goals);
char *ExpPid_Encode(void);              /* malloc'd PI01 (legacy) or PI02 */
/* Dynamic per-person condition sidecar (morale/stamina 0..100, default 65). */
uint8_t ExpPid_GetMorale(uint32_t pid);
uint8_t ExpPid_GetStamina(uint32_t pid);
void ExpPid_SetCondition(uint32_t pid,uint8_t morale,uint8_t stamina);
int32_t ExpPid_GetLastDay(uint32_t pid);
void ExpPid_SetConditionDay(uint32_t pid,uint8_t morale,uint8_t stamina,int32_t day);
void ExpPid_ConditionDailyRecover(int32_t today,uint16_t club,unsigned fitness);
void ExpPid_TrainingUsage(int32_t day,unsigned *daily,unsigned *weekly,uint32_t *rest);
void ExpPid_RecordTraining(int32_t day,unsigned cost,uint32_t rest);
int ExpPid_ConditionForSlot(uint16_t team,uint8_t idx,const char *name,int8_t nat,
                            uint8_t *morale,uint8_t *stamina);
uint32_t ExpPid_ConditionPerson(uint16_t team,uint8_t idx,const char *name,int8_t nat);
uint8_t ExpPid_TrainingValue(uint32_t pid,int role,unsigned index);
void ExpPid_SetTrainingValue(uint32_t pid,int role,unsigned index,uint8_t value);
struct ExpandedCpuTraining;
struct ExpandedCpuTraining *ExpPid_CpuTraining(uint16_t club);
int ExpPid_CpuFacilitiesNeedSeed(void);
unsigned ExpPid_CpuFacilityLevel(uint16_t club,unsigned facility);
int ExpPid_TrainAfterMatch(void);
void ExpPid_ToggleTrainAfterMatch(void);
char *ExpPid_ConditionEncode(void);
int ExpPid_ConditionValidate(const char *text);
int ExpPid_ConditionDecode(const char *text);
int ExpPid_Validate(const char *text);
int ExpPid_Decode(const char *text);    /* transactional */
#endif
