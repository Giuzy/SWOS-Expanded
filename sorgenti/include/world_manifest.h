#ifndef WORLD_MANIFEST_H
#define WORLD_MANIFEST_H
/* Capacity plan phases 2-3: the world's team-file manifest (data_json/worlds/<tag>/competitions/team_files.json).
 * It tells the loaders which team files exist beyond the baked ones (a country new to the game, a country's
 * further segments) and which club identities are ALIASES of another club (a guest record that is really a
 * club of its real country). Pure: parses a JSON text and calls World_ExtRegister / World_SegRegister. */
#include <stdint.h>

typedef struct WorldManifestReport {
    uint16_t files, segments, refused;     /* files registered as a country's own / as a further segment / refused */
    uint16_t aliases, alias_refused;
} WorldManifestReport;

/* {"files":[{"number":99,"name":"CAMBODIA","file":"teams/CAMBODIA.json","teams":8,"country":99}, ...],
 *  "aliases":[{"from":"187:3","to":"99:1"}, ...]}
 * number: the team file's number (its raw ids' high byte); country: the logical country (default: number);
 * from/to: CE club keys "country:ordinal+1". Returns 1 when everything applied, 0 when anything was refused
 * (the rest still applies: a refused entry never moves another). */
int WorldManifest_Apply(const char *json, int len, WorldManifestReport *report);
void WorldManifest_Reset(void);
const char *WorldManifest_TeamFile(uint8_t number);          /* "teams/X.json" or NULL */
/* A country new to the game that can be picked in the menus: its name, FIFA code, continent list (80..85),
 * confederation byte of the OG country table and its divisions (team.league of the records = division index). */
#define WORLD_MANIFEST_COUNTRIES 256   /* every country number (one byte) */
#define WORLD_MANIFEST_DIVISIONS 8
typedef struct WorldManifestCountry {
    uint8_t number, region, confed, ndivisions;
    char name[17], fifa[4];
    char division[WORLD_MANIFEST_DIVISIONS][24];
    uint8_t clubs[WORLD_MANIFEST_DIVISIONS];
    uint32_t competition[WORLD_MANIFEST_DIVISIONS];  /* CE definition of the division, 0: none */
} WorldManifestCountry;
uint32_t WorldManifest_CountryCount(void);
const WorldManifestCountry *WorldManifest_Country(uint32_t i);
int WorldManifest_HasFifa(const char *fifa);
/* The CE definition of a new country's division (its calendar, scorers and rules screen), 0: none. */
uint32_t WorldManifest_DivisionCompetition(uint8_t country, uint16_t division);
int WorldManifest_IsDivisionCompetition(uint32_t def_id);

/* An alias target: stable_club key of the real club for a club's own key, 0: none. */
uint32_t WorldManifest_AliasOf(uint32_t stable_club);
uint32_t WorldManifest_AliasCount(void);
#endif
