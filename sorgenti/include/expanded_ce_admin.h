/* 08/12/2026: real clubs only, TEST players are roster coverage metadata.
 * Administrative TEST score production is retired. Old score flag and
 * entry points are retained solely for historical ledger/reader and source
 * compatibility. They cannot select a winner or write a new result. */
#ifndef EXPANDED_CE_ADMIN_H
#define EXPANDED_CE_ADMIN_H
#include <stdint.h>
#include "expanded_universal_fixture_registry.h"
#include "expanded_ce_snapshot.h"

#define EXP_CE_SCORE_ADMIN_TEST 0x04u   /* historical result flag; never newly emitted for TEST */

void ExpCeAdmin_Reset(void);
void ExpCeAdmin_SnapshotWrite(ExpCeSnapBuf *b);
int ExpCeAdmin_SnapshotRead(ExpCeSnapRd *r);
/* Reads real-club coverage metadata (runtime). Idempotent. */
int ExpCe_LoadTestClubs(uint16_t world);
int ExpCe_LoadClubLocations(uint16_t world);
 /* Returns 0 on valid schema, -1 if malformed. Old policy/list cannot activate. */
int ExpCeAdmin_LoadJson(const char *json,int len,uint16_t world);
uint32_t ExpCeAdmin_Count(void);             /* always 0 */
int ExpCeAdmin_IsTest(ExpandedClubKey club); /* always 0 */
void ExpCeAdmin_PoolTestSet(uint16_t world,const uint32_t *keys,uint32_t n); /* retired */
int ExpCeAdmin_IsListedTest(ExpandedClubKey club); /* always 0 */
/* A real club with incomplete player coverage, eligible for genuine OG play. */
int ExpCeAdmin_IsRealWithTestPlayers(ExpandedClubKey club);
/* Retired: always returns 0, leaves score and reason unchanged. */
int ExpCeAdmin_Decide(const ExpandedUniversalFixture *fixture,
                      ExpandedFixtureScore *score,const char **reason);
#endif
