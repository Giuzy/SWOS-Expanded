/*
 * world.c -- which football world the game plays (include/world.h).
 */
#include "world.h"
#include "swos_types.h"

static const char *const kTags[WORLD_COUNT] = {
    "9697",
    "2627",
};

static WorldId s_world = WORLD_9697;

static const uint16_t kFirstYear[WORLD_COUNT] = { 1996, 2026 };   /* (its first season's start) */

uint16_t World_FirstYear(void)
{
    return kFirstYear[World_Current()];
}

uint16_t World_SeasonYear(uint8_t seasonPlaying)
{
    uint16_t year = (uint16_t)(1900u + seasonPlaying);
    if (year < 1996)
        year += 100;
    return (uint16_t)(year + World_FirstYear() - 1996);
}

WorldId (World_Current)(void)       /* (parenthesised: SWOS_WORLDS=0 makes it a macro) */
{
    return s_world;
}

const char *World_TagOf(WorldId w)
{
    return (uint32_t)w < WORLD_COUNT ? kTags[w] : NULL;
}

const char *World_Tag(void)
{
    return kTags[s_world];
}

/* By hand: the Amiga build has no C library (-nostdlib). */
static int32_t same(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

int32_t World_FromTag(const char *tag)
{
    if (tag)
        for (int32_t i = 0; i < WORLD_COUNT; i++)
            if (same(tag, kTags[i]))
                return i;
    return -1;
}

#ifndef SWOS_SDL_BUILD
extern uint32_t Resload_ReadSmallFile(const char *name, uint8_t *dest, uint32_t cap);

void World_ReadFromData(void)
{
    char tag[16];
    uint32_t n = Resload_ReadSmallFile("data/WORLD", (uint8_t *)tag, sizeof tag - 1);
    while (n > 0 && (tag[n - 1] == '\n' || tag[n - 1] == '\r' || tag[n - 1] == ' '))
        n--;
    tag[n] = '\0';
    if (n > 0)
        World_Set(tag);
}
#endif

int32_t World_Set(const char *tag)
{
    const int32_t w = World_FromTag(tag);
    if (w < 0 || (!SWOS_WORLDS && w != WORLD_9697))    /* (SWOS_WORLDS=0: 96/97 alone) */
        return -1;
    s_world = (WorldId)w;
    return 0;
}

#if SWOS_WORLDS
/* ---- a country over two team files (include/world.h) ---- */

extern uint16_t _teamsCountryNumbers[256];
extern void *_competitionsTable[];
extern void *_countriesTable[];

/* ---- a country over N team files (capacity plan phase 2) ----
 * The baked second file (world_data.c) stays segment 1; further segments are registered at world install
 * (World_SegRegister), each a team file of its own with its own extension range. A slot is 256*segment + ordinal,
 * so a country is one logical country in the data and the loader walks its segments in order. */
extern uint8_t World_BakedSecondFile(uint8_t country);
extern uint8_t World_BakedFileCountry(uint8_t file);
static uint8_t s_segOwner[256];             /* file -> its country + 1 (a registered segment); 0: none */
static uint8_t s_segList[256][255];         /* country -> its registered segment files, in order */
static uint16_t s_segN[256];

/* the extension ranges, segments and manifest belong to World 2026-27: 9697 never sees them, whatever was registered */
static int ext_active(void)
{
    return World_Current() == WORLD_2627;
}

uint8_t World_FileCountry(uint8_t file)
{
    return s_segOwner[file] && ext_active() ? (uint8_t)(s_segOwner[file] - 1) : World_BakedFileCountry(file);
}

uint16_t World_Segments(uint8_t country)    /* its segments past the first file (baked second + registered) */
{
    return (uint16_t)((World_BakedSecondFile(country) ? 1 : 0) + (ext_active() ? s_segN[country] : 0));
}

uint8_t World_SegFile(uint8_t country, uint16_t k)   /* segment k's file (0: the country's own); 0 with k > 0: none */
{
    const uint8_t baked = World_BakedSecondFile(country);
    if (!k)
        return country;
    if (baked && k == 1)
        return baked;
    k = (uint16_t)(k - (baked ? 2 : 1));
    return k < s_segN[country] && ext_active() ? s_segList[country][k] : 0;
}

uint8_t World_SecondFile(uint8_t country)
{
    return World_SegFile(country, 1);
}

static uint16_t seg_index(uint8_t file)     /* 0: the country's own file */
{
    const uint8_t country = World_FileCountry(file);
    uint16_t k, n;
    if (country == file)
        return 0;
    for (k = 1, n = World_Segments(country); k <= n; k++)
        if (World_SegFile(country, k) == file)
            return k;
    return 0;
}

int World_SegRegister(uint8_t country, uint8_t file, uint16_t teams)
{
    if (file == country || s_segOwner[file] || World_BakedFileCountry(file) != file ||
        World_Segments(country) >= 255 || !World_ExtRegister(file, teams))
        return 0;
    s_segOwner[file] = (uint8_t)(country + 1);
    s_segList[country][s_segN[country]++] = file;
    return 1;
}

uint16_t World_Slot(uint8_t file, uint8_t ordinal)
{
    return (uint16_t)(256 * seg_index(file) + ordinal);
}

uint16_t World_SlotTeam(uint8_t country, uint16_t slot)
{
    const uint8_t seg = slot >= 256 ? World_SegFile(country, (uint16_t)(slot >> 8)) : 0;
    return seg ? (uint16_t)(seg << 8 | (slot & 0xFF)) : (uint16_t)(country << 8 | (slot & 0xFF));
}

/* ---- extension region (include/world.h, capacity plan phase 1) ----
 * Files whose country has no range in the native table get one here, from GLOBAL_TEAM_NUMBERS upward, in
 * registration order. No native, pool or national number moves; the ceiling is TeamFile.globalTeamNumber's int16. */
static uint16_t s_extBase[256], s_extCount[256];
static uint32_t s_extNext = GLOBAL_TEAM_NUMBERS;

/* countries a world's manifest adds to a continent's list (a country new to the game that has its own leagues) */
extern const uint8_t *World_BakedContinentCountries(uint8_t region);
static uint8_t s_regionAdd[6][256];
static uint16_t s_regionN[6];
static uint8_t s_regionList[6][256];

int World_RegionAdd(uint8_t region, uint8_t country)
{
    if (region < 80 || region > 85 || country == 255 || s_regionN[region - 80] >= 255)
        return 0;
    for (int i = 0; i < s_regionN[region - 80]; i++)
        if (s_regionAdd[region - 80][i] == country)
            return 1;
    s_regionAdd[region - 80][s_regionN[region - 80]++] = country;
    return 1;
}

const uint8_t *World_ContinentCountries(uint8_t region)
{
    const uint8_t *baked = World_BakedContinentCountries(region);
    if (!baked || region < 80 || region > 85 || !ext_active() || !s_regionN[region - 80])
        return baked;
    {
        uint8_t *out = s_regionList[region - 80];
        int n = 0;
        while (n < 255 && baked[n] != 255) {
            out[n] = baked[n];
            n++;
        }
        for (int i = 0; i < s_regionN[region - 80] && n < 255; i++)
            out[n++] = s_regionAdd[region - 80][i];
        out[n] = 255;
        return out;
    }
}

void World_ExtReset(void)
{
    for (int i = 0; i < 6; i++)
        s_regionN[i] = 0;
    for (int i = 0; i < 256; i++) {
        s_extBase[i] = s_extCount[i] = 0;
        s_segOwner[i] = 0;
        s_segN[i] = 0;
    }
    s_extNext = GLOBAL_TEAM_NUMBERS;
}

int World_ExtRegister(uint8_t file, uint16_t teams)
{
    if (!teams)
        return 0;
    if (s_extBase[file])                              /* once per world: the same size again is fine, another is not */
        return s_extCount[file] == teams;
    if (s_extNext + teams > WORLD_GLOBAL_CEILING)     /* would not fit TeamFile.globalTeamNumber */
        return 0;
    s_extBase[file] = (uint16_t)s_extNext;
    s_extCount[file] = teams;
    s_extNext += teams;
    return 1;
}

uint16_t World_ExtBase(uint8_t file)  { return s_extBase[file]; }
uint16_t World_ExtCount(uint8_t file) { return s_extCount[file]; }
uint32_t World_GlobalEnd(void)        { return s_extNext; }

uint16_t World_GlobalBase(uint8_t file)
{
    const uint8_t country = World_FileCountry(file);
    if (s_extBase[file] && ext_active())              /* a file with an extension range (no native range) */
        return s_extBase[file];
    return country != file ? (uint16_t)(_teamsCountryNumbers[country] + 256) : _teamsCountryNumbers[file];
}

void World_SyncSecondFiles(void)
{
    for (int32_t c = 0; c < 256; c++) {
        const uint16_t n = World_Segments((uint8_t)c);
        for (uint16_t k = 1; k <= n; k++) {          /* every segment file plays for its country */
            const uint8_t second = World_SegFile((uint8_t)c, k);
            if (second) {
                _competitionsTable[second] = _competitionsTable[c];
                _countriesTable[second] = _countriesTable[c];
            }
        }
    }
}
#endif
