/* SWOS Expanded v00.13.305 — universal Competition Engine viewer.
 *
 * ONE enumeration + ONE OG-style page (data_json/menus/openswos/
 * ceViewerMenu.json) for every CE competition of WORLD2627: leagues,
 * groups, knockouts, single finals, multi-phase competitions and the roll
 * of honour. The page is generated from the CE definition (phases), the CE
 * edition (participants, state, winners) and the CE ledger (dates, results).
 * Strictly readonly: it never writes a result, a fixture, the CAR, the RNG
 * or the clock, and uses no OG competition slot.
 */
#ifndef EXPANDED_CE_VIEWER_H
#define EXPANDED_CE_VIEWER_H
#ifdef SWOS_SDL_BUILD
#include <stdint.h>
#include <stddef.h>
#include "expanded_competition_identity.h"
/* 1 = the CE owns the competition viewers (WORLD2627 career, CE active). */
int ExpCeViewer_Active(void);
/* Actual CE viewer or basic RULES child owns BACK, not its parent picker. */
int ExpCeViewer_MenuActive(void);
/* Competitions with the JSON flag "viewer_button" (no OG slot): a country's
 * (WORLD competition list) and the manager's club's (VIEW COMPETITIONS).
 * Fill ids/names, return the count. */
uint32_t ExpCeViewer_WorldButtons(uint8_t country,uint32_t *ids,
                                  char (*names)[40],uint32_t cap);
uint32_t ExpCeViewer_ClubButtons(uint32_t *ids,char (*names)[40],uint32_t cap);
/* OG list rows: record to store in the competition list for a button, and the
 * reverse (1 = it was a button record and the viewer has been shown). */
const void *ExpCeViewer_ButtonRecord(uint32_t def_id);
int ExpCeViewer_OpenRecord(const void *rec);
uint32_t ExpCeViewer_RecordDefinition(const void *rec);
/* Same native identity resolver for all runtime WORLD paths and tests. */
uint32_t ExpCeViewer_ResolveNative(uint8_t country,uint8_t type,uint8_t native_id,uint16_t division);
int ExpCeViewer_OpenWorldSelection(uint8_t country,const void *rec,uint16_t division);
int ExpCeViewer_OpenClubList(void);
/* Read-only label of the actual selection route; NULL for non-competition rows. */
const char *ExpCeViewer_DefinitionRulesTag(uint32_t def_id);
const char *ExpCeViewer_CompetitionEngine(uint8_t country,const void *rec,uint16_t division);
void ExpCeViewer_PhaseName(uint32_t def_id,unsigned phase,unsigned ties,char *out,size_t n);
void ExpCeViewer_CurrentRound(ExpandedEditionKey key,char *out,size_t n);
int ExpCeViewer_HasQualifiers(uint32_t def_id);
int ExpCeViewer_OpenQualifiers(uint32_t def_id);
/* Does a visible original cup row identify this CE button? Readonly. */
int ExpCeViewer_MatchesNative(uint32_t def_id,uint8_t country,const void *rec);
/* Opens the viewer of a competition definition (edition chosen by the CE). */
int ExpCeViewer_OpenDefinition(uint32_t def_id);
int ExpCeViewer_OpenManagerDefinition(uint32_t def_id);
/* Native OG STATS for a materialised edition, including generic WORLD views. */
int ExpCeViewer_OpenEditionStats(ExpandedEditionKey key);
int ExpCeViewer_OpenNativeManagerTable(ExpandedEditionKey key);
int ExpCeViewer_OpenNativePhases(ExpandedEditionKey key);
void ExpCeViewer_DefName(uint32_t def_id,char *out,size_t n);
/* Extended rules for an exact CE edition; call from a native modal only. */
int ExpCeViewer_OpenRules(ExpandedEditionKey key);
/* Same readonly OG rules page for CE leagues, cups and mixed competitions. */
int ExpCeViewer_OpenBasicRules(ExpandedEditionKey key);
/* Actual native OG cup renderer for a materialised, all-KO CE button or native alias. */
int ExpCeViewer_OpenNativeCup(ExpandedEditionKey key);
#endif
#endif
