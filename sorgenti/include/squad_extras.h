/*
 * squad_extras.h -- a world's squads beyond 16 in the career (src/squad_extras.c; docs/ENGINE_CODE_DISCOVERIES.md,
 * "Squads of 30 and the B-team call-ups"): the SWOS 96/97 Mod's tools/xtra.py (4.0.2), xbrowse.py and
 * xleft.py (4.0.6) -- Davide Lorigliola's, MIT.
 *
 * Expanded stores the real players 17..30 in separate, UUID/checksum-validated
 * data_json/worlds/2627/squad_extras/<COUNTRY>.json overlays. The loader merges only
 * player data; it never replaces TEAM or the world's competitions. With them:
 *   - the club you take over (a new career, a new job) starts with them in its places 17.. --
 *     the club's real players -- instead of the game's 10 invented reserves and trial players
 *     (InitializeNewSeason -> TrainingMatch_AddTrialPlayersForNewSeason); paid like the game's
 *     reserves (66 %) while they are the club's, but normal players (their form, they never leave);
 *   - the national market offers other clubs' players 17.. as well (AddCareerTeamPlayer: 16 +
 *     the club's extras equally likely), a club's second page (BUY OTHER PLAYERS: NEXT PAGE) lists
 *     them, and one bought joins you with no replacement for his club;
 *   - a player 17.. who leaves his club -- bought from it, or leaving the managed club, or left in
 *     its record at a job change -- is listed, so he is never offered or brought back again
 *     (the Mod's lists XS and XL: "squad_extras" in the career save).
 *
 * The stable CPU extra-player store preserves accessed extra records through CAR;
 * match nomination, CPU substitutions and the extended live bench are not yet enabled.
 * World careers only (never 96/97), SDL only: the
 * Amiga's team files hold 16 and it reads no JSON, so there none of this happens.
 *
 * Place numbering: a club's player `index` 0..15 is its record's, 16.. its extras' (the 17th
 * player = index 16), as the game's GetPlayer takes them.
 */
#ifndef SQUAD_EXTRAS_H
#define SQUAD_EXTRAS_H

#include "swos_types.h"
#include "game_types.h"

#define SQX_MAX       14                /* extras a club: 16 + 14 = the game's squad of 30 */
/* The supplied 2026/27 pack has 24,183 extras. Never drop an earlier departure. */
#ifdef SWOS_SDL_BUILD
#define SQX_LEFT_MAX 32768
#else
#define SQX_LEFT_MAX 256
#endif               /* the departed list (the Mod's XS 128 + XL; oldest dropped) */

typedef struct {
    uint16_t team;                      /* the club, as the game packs it (file << 8 | ordinal) */
    uint8_t  index;                     /* 16.. its place - 1 */
    int8_t   name[23];                  /* (his name: the place is checked against it) */
} SqxLeft;

typedef struct {
    uint16_t n;                         /* entries in left[] */
    uint16_t ring;                      /* the next to overwrite once full */
    SqxLeft  left[SQX_LEFT_MAX];
} SqxState;
extern SqxState g_sqx;
#ifdef SWOS_SDL_BUILD
#include "sqx_match_store.h"
/* Persistent owner of CPU extras promoted from the verified JSON cache. */
extern SqxMatchStore g_sqx_match;
#endif

int32_t SquadExtras_On(void);           /* a world career, not a national team's */
void    SquadExtras_Reset(void);        /* a new career, or a save without the item: none left */
void    SquadExtras_PreloadAll(void);   /* loading: resident extras blocks for the whole world */
void    SquadExtras_Changed(void);      /* (the list loaded: what the market sees is read again) */

/* The managed club just loaded from its record (Career_InitializeSelectedTeamAndStartingBalance):
 * its extras into places 17.. */
void    SquadExtras_ClubLoaded(void);
/* InitializeNewSeason's new-club reserves: 1 when the club's extras took their place (once). */
int32_t SquadExtras_TakeAdded(void);
/* A player of the managed club's own extras (by name): paid like a reserve. */
int32_t SquadExtras_IsOwnExtra(const PlayerFile *p);

/* Another club's extras: how many it has (gone ones counted), the one at `index` (16..) or NULL
 * when gone, GetPlayer's view of him (the player - 76, as GetPlayer returns a record's), or NULL
 * when the squads are not on. */
int32_t     SquadExtras_Count(uint16_t team);
PlayerFile *SquadExtras_Player(uint16_t team, uint16_t index);
uint8_t    *SquadExtras_GetPlayer(uint16_t team, uint16_t index);
/* The n-th extra still there (page 2 of a club): its index (16..), or -1. */
int32_t     SquadExtras_Nth(uint16_t team, int32_t n);

/* A long bench (long_bench.c): the n-th of a club's players 17.. it brings to a match, in any
 * match of a world (a friendly's, a DIY's, a career's): in a career the ones gone are left out;
 * `index` his place - 1 (16..). Career CPU records are promoted to stable storage
 * and saved in the same CAR. Non-career inspection retains its original cache. NULL: none. */
PlayerFile *SquadExtras_BenchPlayer(uint16_t team, int32_t n, uint16_t *index);
PlayerFile *SquadExtras_BenchRecord(uint16_t team, uint16_t index);
/* Same roster selection, no promotion into the persistent match-extra store. */
PlayerFile *SquadExtras_PeekBenchPlayer(uint16_t team,int32_t n,uint16_t *index);
/* Same ordered read-only prefix as repeated PeekBenchPlayer calls, one block lookup. */
unsigned SquadExtras_PeekBenchRoster(uint16_t team,const PlayerFile *out[SQX_MAX],uint16_t ids[SQX_MAX]);
PlayerFile *SquadExtras_PeekBenchRecord(uint16_t team,uint16_t index);
const PlayerFile *SquadExtras_PeekCallupRecord(uint16_t team,uint16_t index);
/* One lookup of the existing resident club block; mask uses source slots
 * 16+i. No persistent record promotion or second cache. */
uint16_t SquadExtras_CopyCallupRoster(uint16_t team,PlayerFile out[SQX_MAX]);
/* Actual match only: resolve exact explicitly called-up club record,
 * validate source identity before promoting to the persistent CPU store. */
PlayerFile *SquadExtras_CallupPhysicalRecord(uint16_t team,uint16_t index,const PlayerFile *expected);
/* The checksum of a club's players 17.. as its team file has them, in order (the team check's
 * TEAMCHECK_PROTOCOL_EXTRAS); 0: the club has none. */
int32_t     SquadExtras_Checksum(uint16_t team, uint8_t out[8]);

/* AddCareerTeamPlayer's pick for a club with extras: 16 + extras equally likely (one more
 * Rand2, as the Mod); the game's own pick stays for 0..15 or a gone one. */
uint16_t SquadExtras_MarketPick(uint16_t team, uint16_t pick);

/* Pick an internal replacement for a departing player in the first 16. */
int32_t SquadExtras_PromotionSlot(uint16_t club, const PlayerFile *departing);
int32_t SquadExtras_AddCpuArrival(uint16_t club, const PlayerFile *player);
/* Move an existing reserve between CPU clubs. Returns the new slot or -1. */
int32_t SquadExtras_MoveCpuReserve(uint16_t seller, uint16_t sourceIndex,
                                  uint16_t buyer, const PlayerFile *expected);

/* Departures. */
void SquadExtras_Left(uint16_t team, uint16_t index, const int8_t *name);
void SquadExtras_OwnLeaving(uint16_t slot);     /* the managed club's player at file slot `slot` */
void SquadExtras_JobChange(void);               /* the first 16 written back into the club's record */
/* A purchase from another club (Career_RemovePlayerAndAddAsTrialist): 1 when the player was
 * one of its extras -- listed as gone; the game makes no replacement for him. */
int32_t SquadExtras_Bought(uint16_t team, uint16_t index, const int8_t *name);

/* --squad-extras-selftest=<file>,<ordinal>; SWOS_TEST_BUY_EXTRA (the golden careers' purchase) */
int32_t SquadExtras_SelfTest(int32_t file, int32_t ordinal);
void    SquadExtras_TestRequests(void);

#endif
