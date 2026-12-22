#ifndef EXPANDED_CE_GEO_H
#define EXPANDED_CE_GEO_H
/* v00.13.388 generic, deterministic geography for the Competition Engine.
 *
 * Club positions come from a data file (competitions/club_locations.json), never from code:
 *   {"schema":1,"clubs":[{"club":"20:57","lat_e6":45464200,"lon_e6":9190000,"state":"V","source":"..."}]}
 * Only state "V" entries are loaded. A club without a position is simply absent and any
 * competition that needs it is blocked by the engine with a reason (no guess, no fallback).
 * Integers only (micro-degrees: the game JSON reader has no fractions).
 * "club" is the CE stable club key text "country:slot" (the key of ce_competitions.json).
 *
 * Grouping: balanced recursive bisection along the wider axis (integer arithmetic only, no libm,
 * identical on every platform). Late entrants (seeds) are matched to the groups by minimum total
 * distance. Same input -> same output, always. */
#include <stdint.h>
#include "expanded_ce_snapshot.h"

/* lat/lon in micro-degrees. `club` below is the packed (country<<16)|slot of the text key = ExpandedClubKey.stable_club. */
int  ExpCeGeo_LoadJson(const char *json,int len);   /* replaces the table; clubs loaded, <0 on error */
void ExpCeGeo_Clear(void);
void ExpCeGeo_SnapshotWrite(ExpCeSnapBuf *b);
int ExpCeGeo_SnapshotRead(ExpCeSnapRd *r);
int  ExpCeGeo_Find(uint32_t club,int32_t *lat_e6,int32_t *lon_e6);

/* n points into `groups` balanced groups (sizes even, differing by at most 2). out[i] = 1..groups.
 * Returns 0 if n is odd, groups<1, groups>16 or n<2*groups. */
int  ExpCeGeo_Balance(const int32_t *lat,const int32_t *lon,const uint32_t *key,uint32_t n,
                      uint32_t groups,uint8_t *out);
/* late entrants (m points) to the groups of the already grouped points. out[j] = 1..groups. When
 * m==groups every group gets exactly one (minimum total distance, lexicographic tie-break). */
int  ExpCeGeo_PlaceLate(const int32_t *lat,const int32_t *lon,const uint8_t *grp,uint32_t n,
                        uint32_t groups,const int32_t *llat,const int32_t *llon,uint32_t m,
                        uint8_t *out);
#endif
