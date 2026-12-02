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
/* An alias target: stable_club key of the real club for a club's own key, 0: none. */
uint32_t WorldManifest_AliasOf(uint32_t stable_club);
uint32_t WorldManifest_AliasCount(void);
#endif
