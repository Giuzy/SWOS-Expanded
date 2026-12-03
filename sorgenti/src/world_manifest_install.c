/* The menus read a country from the OG tables _countriesTable / _competitionsTable. A country new to the game that
 * the world's manifest describes (name, continent, divisions) gets the same two entries the baked countries have:
 * its name and a league record with its divisions, so it is picked and its clubs chosen like any other country.
 * The league record is a menu/identity record only: the CE stays the sole author of fixtures and results. */
#ifdef SWOS_SDL_BUILD
#include "swos_types.h"
#include "game_types.h"
#include "world.h"
#include "world_manifest.h"
#include "competition_data.h"
#include <stdio.h>
#include <string.h>

extern void *_competitionsTable[];
extern void *_countriesTable[];

/* One shared id for every new country's menu record, and no entry in the by-id registry: the record is reached
 * through its country only, so the number of countries is not limited by the one-byte competition ids. */
#define MENU_RECORD_COMP_ID 254

static CompetitionLeague s_league[WORLD_MANIFEST_COUNTRIES];
static Competition *s_table[WORLD_MANIFEST_COUNTRIES][3];
static char s_entry[WORLD_MANIFEST_COUNTRIES][40];
static char s_div[WORLD_MANIFEST_COUNTRIES][WORLD_MANIFEST_DIVISIONS][24];

void WorldManifest_InstallCountries(void)
{
    for (uint32_t i = 0; i < WorldManifest_CountryCount(); ++i) {
        const WorldManifestCountry *c = WorldManifest_Country(i);
        CompetitionLeague *l = &s_league[i];
        if (!World_RegionAdd(c->region, c->number)) {
            fprintf(stderr, "[world-manifest] COUNTRY_NOT_INSTALLED %s\n", c->name);
            continue;
        }
        memset(l, 0, sizeof *l);
        l->header.comp.compId = MENU_RECORD_COMP_ID;
        l->header.comp.type = 0;
        l->header.comp.teamNumber = (int8_t)c->number;
        l->header.comp.beginMonth = 64;             /* the values every baked league of the world carries */
        l->header.comp.endMonth = 32;
        l->header.comp.reserved1 = 33;
        l->header.divisionsCount = (int8_t)c->ndivisions;
        l->header.rounds = 3;
        l->header.pointsForWin = 3;
        l->header.subsAndMaxSubs = 53;
        for (uint32_t d = 0; d < c->ndivisions; ++d) {
            l->divisions[d].teams = (int8_t)c->clubs[d];
            snprintf(s_div[i][d], sizeof s_div[i][d], "%s", c->division[d]);
            l->name[2 * d] = l->name[2 * d + 1] = s_div[i][d];
        }
        s_table[i][0] = (Competition *)l;
        s_table[i][1] = (Competition *)(uintptr_t)-2;
        s_table[i][2] = (Competition *)(uintptr_t)-1;
        memset(s_entry[i], 0, sizeof s_entry[i]);    /* confederation byte, name, name */
        s_entry[i][0] = (char)c->confed;
        snprintf(s_entry[i] + 1, 17, "%s", c->name);
        snprintf(s_entry[i] + 2 + strlen(c->name), 17, "%s", c->name);
        _competitionsTable[c->number] = s_table[i];
        _countriesTable[c->number] = s_entry[i];
        fprintf(stderr, "[world-manifest] COUNTRY %s number=%u region=%u divisions=%u compId=%d\n",
                c->name, (unsigned)c->number, (unsigned)c->region, (unsigned)c->ndivisions,
                MENU_RECORD_COMP_ID);
    }
}
#endif
